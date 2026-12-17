#include "engine.h"
#include <pspkernel.h>
#include <pspaudiolib.h>
#include <pspiofilemgr.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include <pspmp3.h>
#include <psputility.h>

/* .psnd layouts: char[4] 'PSND'; u32 frames; s16 pcm[frames] (mono, 44.1 kHz; music)
 *                char[4] 'PSN2'; u32 frames; u32 rate; s16 pcm[frames] (mono, source rate; effects, pipeline/snd_native.py) */

#define VOICES 14
#define FP 12                                      /* voice position: 20.12 fixed point (up to 1M frames) */
typedef struct { const Sound *s; unsigned int pos, step; int vol; int loop; } Voice;   /* vol: 0..256, step: frames per output sample << FP */
static volatile Voice voices[VOICES];
static int started;

/* Music is streamed from the Memory Stick instead of being held in memory. A reader thread keeps a 1.5 s stereo ring filled;
 * the mixer plays from it and is silent if it ever runs dry. Tracks are the original MP3s, decoded by the PSP's own MP3
 * decoder (sceMp3, on the Media Engine); a .psnd (mono PCM) still works. */
#define MS_RING 65536                              /* frames; a multiple of MS_CHUNK */
#define MS_CHUNK 4096
static short ms_ring[MS_RING * 2];                 /* interleaved stereo */
static volatile unsigned int ms_r, ms_w;           /* frames consumed / produced (wrap freely) */
static volatile int ms_on, ms_vol, ms_req, ms_alive;
static char ms_path[96];
static int mp3_ready = -1;                         /* av modules + sceMp3 resources */
static unsigned char mp3_buf[16384] __attribute__((aligned(64)));
static short mp3_pcm[4608] __attribute__((aligned(64)));   /* 1152 stereo frames */
static int mp3_init(void) {
    if (mp3_ready < 0) {
        int a = sceUtilityLoadModule(PSP_MODULE_AV_AVCODEC), b = sceUtilityLoadModule(PSP_MODULE_AV_MP3);
        int ok_a = a >= 0 || a == (int)0x80111102, ok_b = b >= 0 || b == (int)0x80111102;   /* 0x80111102: already loaded */
        mp3_ready = ok_a && ok_b && sceMp3InitResource() >= 0;
    }
    return mp3_ready;
}
static void ring_put(const short *src, unsigned int frames, int ch) {   /* frames of mono or stereo s16 into the ring */
    for (unsigned int i = 0; i < frames; i++) {
        unsigned int k = (ms_w + i) % MS_RING * 2;
        ms_ring[k] = src[i * ch]; ms_ring[k + 1] = src[i * ch + ch - 1];
    }
    ms_w += frames;
}
static int mp3_feed(SceInt32 h, SceUID fd) {      /* give the decoder the stream bytes it asks for; -1 if the stick failed */
    SceUChar8 *dst; SceInt32 towrite, srcpos;
    if (sceMp3GetInfoToAddStreamData(h, &dst, &towrite, &srcpos) < 0) return 0;
    if (towrite <= 0) return 0;
    if (sceIoLseek32(fd, srcpos, PSP_SEEK_SET) < 0) return -1;
    int got = sceIoRead(fd, dst, towrite);
    if (got < 0) return -1;
    sceMp3NotifyAddStreamData(h, got);
    return 0;
}
static SceUID ms_open(void) {                      /* reopen after sleep, while the stick settles */
    SceUID fd = -1;
    for (int t = 0; t < 100 && fd < 0 && ms_alive; t++) {
        sceKernelDelayThread(100000);
        if (!engine_io_settling() || t > 40) fd = sceIoOpen(ms_path, PSP_O_RDONLY, 0);
    }
    return fd;
}
static int ms_thread(SceSize args, void *argp) {
    SceUID fd = -1; unsigned int frames = 0, pos = 0; int cur = 0, is_mp3 = 0, mch = 2; SceInt32 h = -1;
    static short tmp[MS_CHUNK];
    while (ms_alive) {
        if (cur != ms_req) {                           /* new track (or stop) */
            cur = ms_req; ms_on = 0;
            if (h >= 0) { sceMp3ReleaseMp3Handle(h); h = -1; }
            if (fd >= 0) { sceIoClose(fd); fd = -1; }
            ms_r = ms_w = 0; pos = 0; frames = 0;
            int len = strlen(ms_path);
            is_mp3 = len > 4 && !strcmp(ms_path + len - 4, ".mp3");
            if (ms_path[0]) fd = sceIoOpen(ms_path, PSP_O_RDONLY, 0);
            if (fd >= 0 && is_mp3) {
                unsigned char id[10]; unsigned int start = 0;
                int size = sceIoLseek32(fd, 0, PSP_SEEK_END); sceIoLseek32(fd, 0, PSP_SEEK_SET);
                if (sceIoRead(fd, id, 10) == 10 && !memcmp(id, "ID3", 3))   /* skip an ID3v2 tag: the decoder wants frames */
                    start = 10 + ((id[6] & 127) << 21 | (id[7] & 127) << 14 | (id[8] & 127) << 7 | (id[9] & 127));
                SceMp3InitArg a = { start, size, mp3_buf, sizeof mp3_buf, (SceUChar8 *)mp3_pcm, sizeof mp3_pcm };
                if (mp3_init() && size > 0) h = sceMp3ReserveMp3Handle(&a);
                if (h >= 0 && (mp3_feed(h, fd) < 0 || sceMp3Init(h) < 0)) { sceMp3ReleaseMp3Handle(h); h = -1; }
                if (h >= 0) { sceMp3SetLoopNum(h, -1); mch = sceMp3GetMp3ChannelNum(h) == 1 ? 1 : 2; }
                else { sceIoClose(fd); fd = -1; }
            } else if (fd >= 0) {
                unsigned char hd[8];
                if (sceIoRead(fd, hd, 8) != 8 || memcmp(hd, "PSND", 4)) { sceIoClose(fd); fd = -1; }
                else memcpy(&frames, hd + 4, 4);
                if (!frames && fd >= 0) { sceIoClose(fd); fd = -1; }
            }
        }
        if (fd < 0 || ms_w - ms_r > MS_RING - MS_CHUNK) {
            if (fd >= 0 && !ms_on && ms_w - ms_r >= MS_RING / 4) ms_on = 1;   /* a quarter of the ring buffered: start */
            sceKernelDelayThread(15000); continue;
        }
        if (is_mp3) {
            if (sceMp3CheckStreamDataNeeded(h) > 0 && mp3_feed(h, fd) < 0) {   /* the stick went away (sleep): reopen, the decoder asks again */
                sceIoClose(fd); fd = ms_open();
                if (fd < 0) { sceMp3ReleaseMp3Handle(h); h = -1; }
                continue;
            }
            SceShort16 *out = NULL;
            int bytes = sceMp3Decode(h, &out);
            if (bytes > 0 && out) ring_put(out, bytes / (2 * mch), mch);
            else if (bytes <= 0) { sceMp3ResetPlayPosition(h); sceKernelDelayThread(1000); }   /* end or a bad frame: from the top */
        } else {
            unsigned int n = frames - pos; if (n > MS_CHUNK) n = MS_CHUNK;
            int got = sceIoRead(fd, tmp, n * 2);
            if (got < 0) {                             /* the stick went away (sleep): reopen where we were once it is back */
                sceIoClose(fd); fd = ms_open();
                if (fd >= 0) sceIoLseek32(fd, 8 + pos * 2, PSP_SEEK_SET);
                continue;
            }
            got /= 2;
            ring_put(tmp, got, 1); pos += got;
            if (got < (int)n || pos >= frames) { pos = 0; sceIoLseek32(fd, 8, PSP_SEEK_SET); }   /* loop */
        }
        if (!ms_on && ms_w - ms_r >= MS_RING / 4) ms_on = 1;
    }
    if (h >= 0) sceMp3ReleaseMp3Handle(h);
    if (fd >= 0) sceIoClose(fd);
    return 0;
}
void audio_music(const char *path, float volume) {     /* NULL stops; volume 0..1 */
    if (!path) ms_path[0] = 0;
    else if (strchr(path, ':')) snprintf(ms_path, sizeof ms_path, "%s", path);
    else { char cwd[64]; if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0; snprintf(ms_path, sizeof ms_path, "%s/%s", cwd, path); }   /* sceIoOpen does not resolve relative paths */
    ms_vol = (int)(volume * 256.0f);
    ms_on = 0; ms_req++;
}

/* Voice by voice into an accumulator (each voice's state is read once per callback, not per sample), in fixed point, with
 * linear interpolation between source frames (the same resampling the converter used to apply offline). */
static int acc_buf[2048];
static volatile int mix_test;                      /* audio_render_test running: the real callback stays silent */
static void mix(void *buf, unsigned int length, void *userdata) {
    short *out = buf;                              /* interleaved stereo s16 */
    if (mix_test && userdata != (void *)1) { memset(buf, 0, length * 4); return; }
    if (length > 2048) length = 2048;
    memset(acc_buf, 0, length * sizeof(int));
    for (int v = 0; v < VOICES; v++) {
        volatile Voice *vc = &voices[v];
        const Sound *sn = vc->s;
        if (!sn) continue;
        unsigned int pos = vc->pos, step = vc->step, n = sn->frames, end = n << FP;
        int vol = vc->vol, loop = vc->loop, done = 0;
        const short *pcm = sn->pcm;
        for (unsigned int i = 0; i < length; i++) {
            if (pos >= end) { if (loop) pos %= end; else { done = 1; break; } }   /* %: a sound shorter than one step never reads past its end */
            unsigned int ip = pos >> FP; int fr = pos & ((1 << FP) - 1);
            int a = pcm[ip], b = ip + 1 < n ? pcm[ip + 1] : loop ? pcm[0] : a;
            acc_buf[i] += ((a + (((b - a) * fr) >> FP)) * vol) >> 8;
            pos += step;
        }
        if (vc->s == sn) { if (done) vc->s = NULL; else vc->pos = pos; }   /* unless the game replaced or stopped it meanwhile */
    }
    for (unsigned int i = 0; i < length; i++) {
        int l = acc_buf[i], r = l;
        if (ms_on && ms_r != ms_w) { unsigned int k = ms_r % MS_RING * 2; l += (ms_ring[k] * ms_vol) >> 8; r += (ms_ring[k + 1] * ms_vol) >> 8; ms_r++; }
        if (l > 32767) l = 32767; else if (l < -32768) l = -32768;
        if (r > 32767) r = 32767; else if (r < -32768) r = -32768;
        out[i * 2] = (short)l; out[i * 2 + 1] = (short)r;
    }
}
static unsigned int voice_step(const Sound *s, float pitch) {
    if (pitch < 0.1f) pitch = 0.1f; else if (pitch > 3.0f) pitch = 3.0f;
    return (unsigned int)(pitch * (float)s->rate / 44100.0f * (float)(1 << FP) + 0.5f);
}

void audio_init(void) {
    if (started) return;
    pspAudioInit();
    pspAudioSetChannelCallback(0, mix, NULL);
    started = 1;
    ms_alive = 1;
    SceUID th = sceKernelCreateThread("music", ms_thread, 0x18, 0x2000, 0, 0);   /* above the game thread, so the ring keeps up */
    if (th >= 0) sceKernelStartThread(th, 0, 0);
}

void audio_term(void) {
    if (!started) return;
    ms_alive = 0; ms_on = 0;
    pspAudioSetChannelCallback(0, NULL, NULL);
    pspAudioEnd();
    started = 0;
}

Sound *res_sound(const char *path) {
    int size = 0;
    unsigned char *b = res_load_file(path, &size);
    int v2 = b && size >= 12 && !memcmp(b, "PSN2", 4), hdr = v2 ? 12 : 8;
    if (!b || size < 8 || (!v2 && memcmp(b, "PSND", 4) != 0)) { free(b); return NULL; }
    Sound *s = calloc(1, sizeof *s);
    s->frames = *(unsigned int *)(b + 4);
    s->rate = v2 ? *(unsigned int *)(b + 8) : 44100;
    if (s->rate < 8000 || s->rate > 48000) s->rate = 44100;
    if (s->frames > (unsigned int)(size - hdr) / 2) s->frames = (size - hdr) / 2;   /* a damaged header never reads past the file (no overflow) */
    s->pcm = (short *)(b + hdr);
    s->blob = b; s->ok = s->frames > 0;
    return s;
}

int audio_play_ex(const Sound *s, float volume, int loop, float pitch) {
    if (!s || !s->ok || !started) return -1;
    for (int v = 0; v < VOICES; v++) {
        if (voices[v].s) continue;
        voices[v].pos = 0; voices[v].step = voice_step(s, pitch);
        voices[v].vol = (int)(volume * 256.0f);
        voices[v].loop = loop;
        voices[v].s = s;                           /* set last: the mixer thread checks it */
        return v;
    }
    return -1;
}
int audio_play(const Sound *s, float volume, int loop) { return audio_play_ex(s, volume, loop, 1.0f); }
void audio_set_volume(int v, float volume) { if (v >= 0 && v < VOICES) voices[v].vol = (int)(volume * 256.0f); }
void audio_set_pitch(int v, float pitch) { if (v >= 0 && v < VOICES) { const Sound *s = voices[v].s; if (s) voices[v].step = voice_step(s, pitch); } }
void audio_stop_oneshots(void) { for (int i = 0; i < VOICES; i++) if (!voices[i].loop) voices[i].s = NULL; }   /* AudioManager.StopFX: cut every one-shot effect, loops keep going */
int audio_voice_is(int v, const Sound *s) { return v >= 0 && v < VOICES && voices[v].s == s; }   /* still playing that sound? */

void audio_stop(int v) { if (v >= 0 && v < VOICES) voices[v].s = NULL; }

int audio_active(void) {
    int n = 0;
    for (int v = 0; v < VOICES; v++) if (voices[v].s) n++;
    return n;
}
unsigned int audio_music_played(void) { return ms_r; }      /* frames of music played since the track started (tests) */

/* Test: render one sound alone through the mixer (no music) into s16 mono, for comparison with the old 44.1 kHz files. */
int audio_render_test(const Sound *s, float pitch, short *dst, int max) {
    if (!s || !s->ok) return 0;
    mix_test = 1; sceKernelDelayThread(50000);       /* let a running callback finish */
    Voice keep[VOICES]; memcpy(keep, (const void *)voices, sizeof keep);
    int on = ms_on; ms_on = 0;
    for (int v = 0; v < VOICES; v++) voices[v].s = NULL;
    voices[0].pos = 0; voices[0].step = voice_step(s, pitch); voices[0].vol = 256; voices[0].loop = 0; voices[0].s = s;
    static short st[2048]; int n = 0;
    while (n < max && voices[0].s) { mix(st, 1024, (void *)1); for (int i = 0; i < 1024 && n < max; i++) dst[n++] = st[i * 2]; }
    memcpy((void *)voices, keep, sizeof keep); ms_on = on; mix_test = 0;
    return n;
}

/* Test: the newest `frames` stereo frames written to the music ring. */
int audio_music_peek(short *dst, int frames) {
    unsigned int w = ms_w; if ((unsigned int)frames > w) frames = w; if (frames > MS_RING / 2) frames = MS_RING / 2;
    for (int i = 0; i < frames; i++) { unsigned int k = (w - frames + i) % MS_RING * 2; dst[i * 2] = ms_ring[k]; dst[i * 2 + 1] = ms_ring[k + 1]; }
    return frames;
}
