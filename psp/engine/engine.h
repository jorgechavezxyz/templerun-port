/* Small PSP engine: sceGu renderer, .pmsh/.ptex resources, input, camera, fixed-step loop.
 * Asset formats come from pipeline/mesh2psp.py and pipeline/tex2psp.py. */
#ifndef ENGINE_H
#define ENGINE_H
#include <pspgu.h>
#include <pspgum.h>

#define SCR_W 480
#define SCR_H 272

/* ---------- resources ---------- */
typedef struct {
    int ok;
    unsigned short w, h, sw, sh, ncl;
    unsigned char fmt, swz, nmip, clamp;     /* nmip: extra mip levels appended after level 0 (same CLUT) */
    unsigned int *clut;
    unsigned char *data;
    void *blob;
} Texture;

typedef struct { char tex[32]; unsigned int start, count; } Submesh;
typedef struct { float u, v; unsigned int color; float x, y, z; } Vertex;
/* Packed mesh vertices (res_mesh converts every world mesh that fits): GE 16-bit formats. Positions are s16 / 32768 scaled by
 * PV_SCALE (a fixed 1/128-unit grid, so edges shared by neighbouring pieces stay identical); UVs are u16 / 32768 in [0, 2),
 * mapped back with a per-mesh scale and offset (Mesh.uvk / lmk). The lightmap copy carries no colour (drawn white). */
typedef struct { unsigned short u, v; unsigned int color; short x, y, z, pad; } PVert;   /* 16 bytes (was 24) */
typedef struct { unsigned short u, v; short x, y, z; } PLVert;                           /* 10 bytes (was 24) */
#define PV_SCALE 256.0f

typedef struct {
    int ok;
    unsigned short nsub;
    unsigned int nvert, nidx;
    float bmin[3], bmax[3];
    Submesh *subs;
    Vertex *verts;
    unsigned short *idx;
    Texture **tex;          /* one per submesh (may be NULL) */
    void *blob;
    Vertex *lmverts;        /* PMSH v2: same vertices with the lightmap UVs (NULL if none) */
    unsigned char *lit;     /* per submesh: drawn with the lightmap pass (temple atlases) */
    PVert *pv;              /* packed vertices (verts / lmverts are then NULL) */
    PLVert *plv;            /* packed lightmap vertices, or NULL */
    float uvk[4], lmk[4];   /* packed UV decode: u = k[2] + k[0] * s / 32768, v = k[3] + k[1] * s / 32768 */
} Mesh;
extern Texture *gfx_lightmap;   /* set by the game: the lightmap pass multiplies it over lit submeshes (NULL = off) */
extern float gfx_lod_bias;    /* mip level bias for mipmapped textures (0 = hardware choice) */
extern int gfx_lm_double;       /* 1: result = 2 x albedo x lightmap, 0: albedo x lightmap (the shader's plain multiply) */

void *res_load_file(const char *path, int *size);
Texture *res_texture(const char *path);              /* cached by path */
Texture *res_texture_cached_only(const char *path);  /* cached copy or NULL, no load */
Mesh *res_mesh(const char *path, const char *texdir);   /* loads submesh textures from texdir */
int   res_mesh_compare(const char *v3path, const char *v2path);   /* test: 0 if identical */
extern unsigned long long res_inflate_us; extern unsigned int res_inflate_bytes;   /* zpack'd files: inflate time, raw bytes */
void res_free_all(void);

/* ---------- graphics ---------- */
void gfx_init(void);
void gfx_term(void);
void gfx_begin(unsigned int clear_color);
void gfx_end(void);                                  /* finish the list; the next gfx_begin (or gfx_wait) waits for it, vsyncs and swaps */
void gfx_wait(void);
void gfx_flush_lightmap(void);                         /* draw the queued lightmap passes: after the world meshes, before effects */
void gfx_bind_texture(const Texture *t);
Texture *res_texture_uncached(const char *path);             /* not cached: free with res_texture_free (one-off pictures) */
void res_texture_free(Texture *t);
int engine_take_wake(void);                                   /* 1 once after the console wakes from sleep */
int engine_io_settling(void);                                 /* asleep, or under 4 s since waking: file reads may fail */
void gfx_rect(int x, int y, int w, int h, unsigned int color);   /* filled 2D rectangle, ABGR, alpha blended */
void gfx_fog(float near, float far, unsigned int color);
extern int gfx_cull;
extern int res_no_pack;                             /* debug: keep float mesh vertices */
extern int gfx_uv_dirty;                            /* set after changing the texture scale / offset of a bound texture */
extern unsigned gfx_wait_us;
extern int gfx_gb_meshes, gfx_gb_verts;
extern int gfx_gb_off, gfx_gb_clipped, gfx_gb_check, gfx_gb_drops, gfx_gb_tris, gfx_gb_worst_n; extern const Mesh *gfx_gb_worst;   /* debug: GE guard-band drops */
void gfx_draw_mesh(const Mesh *m, const ScePspFVector3 *pos, float yaw, float scale);
int  gfx_draw_calls(void);
int  gfx_culled(void);                               /* meshes skipped by culling this frame */
int  gfx_sphere_visible(const ScePspFVector3 *c, float r);
/* debug text on a 7x8 grid (68 cols x 34 rows), color ABGR; drawn at gfx_end */
void gfx_text(int col, int row, unsigned int color, const char *fmt, ...);

/* ---------- 2D UI: atlas from pipeline/ui2psp.py (ui/ui.ptex + ui/ui.tbl), call between gfx_begin and gfx_end ---------- */
int  ui_init(const char *dir);                       /* 1 if the atlas loaded */
void ui_sprite_scaled(int f, int cx, int cy, float k, unsigned int col);   /* frame scaled about its centre */
int  ui_init_extra(const char *dir, const char *base);   /* frame-only second atlas (HUD): <base>.ptex + <base>.tbl */
int  ui_ready(void);
int  ui_frame(const char *name);                     /* frame index or -1 */
void ui_frame_size(int f, int *w, int *h);
void ui_sprite(int f, int x, int y, unsigned int col);          /* top-left at x,y; col = ABGR tint */
void ui_sprite_c(int f, int cx, int y, unsigned int col);       /* horizontally centred on cx */
void ui_sprite_part(int f, int sx, int sy, int sw, int sh, int x, int y, unsigned int col);
int  ui_font(const char *name);                      /* "arty" (gold) or "white" (tintable); -1 if missing */
int  ui_font_height(int font);
int  ui_text_width(int font, const char *s);
int  ui_text_width_s(int font, float sc, const char *s);
/* align 0 left, 1 centre, 2 right of x; sc scales the font (1 = atlas size, about 32 px lines) */
void ui_text_ex(int font, int align, int x, int y, float sc, unsigned int col, const char *fmt, ...);
int  ui_text_wrap(int font, int x, int y, int maxw, int lead, float sc, unsigned int col, const char *s);

/* ---------- skinned meshes + animation clips (pipeline/skin2psp.py), CPU skinning ---------- */
typedef struct {
    int ok;
    unsigned short nbones;
    unsigned int nverts, nidx;
    float mesh_from_root[16];
    const void *bones, *verts;
    unsigned short *idx;
    Vertex *out;                     /* skinned vertices, rebuilt by skin_pose */
    float *world, *skin;             /* per-bone matrices */
    float bmin[3], bmax[3];          /* bounds of the current pose */
    Texture *tex;
    void *blob;
} SkinMesh;
typedef struct { int ok; unsigned short nbones, nframes; float fps, length; char name[32]; float *frames; void *blob; } Anim;
SkinMesh *res_skin(const char *path, const char *texdir);
Anim     *res_anim(const char *path);
void      skin_pose(SkinMesh *m, const Anim *a, float t);   /* a = NULL: rest pose; t in seconds */
/* pose = clip a at ta, crossfaded toward clip b at tb by w (0 = all a, 1 = all b) */
void      skin_pose_blend(SkinMesh *m, const Anim *a, float ta, const Anim *b, float tb, float w);

/* Playback state with looping and crossfades; drive with anim_update, then anim_apply. */
typedef struct {
    const Anim *cur, *next;
    float t, tn, fade, fade_len;
    int loop, loop_next;
} AnimPlayer;
void anim_play(AnimPlayer *p, const Anim *a, int loop, float fade_seconds);
void anim_update(AnimPlayer *p, float dt);
void anim_apply(const AnimPlayer *p, SkinMesh *m);
int  anim_finished(const AnimPlayer *p);                   /* non-looping clip reached its end */
void      gfx_draw_skin(const SkinMesh *m, const ScePspFVector3 *pos, float yaw, float scale);

/* ---------- audio: one hardware channel, software mix of up to 8 voices ---------- */
/* Sounds are .psnd files from pipeline/snd2psp.py: 44.1 kHz, 16-bit, mono. */
typedef struct { int ok; unsigned int frames, rate; short *pcm; void *blob; } Sound;   /* rate: Hz (PSN2 files keep the source rate) */
extern Texture *skin_override; extern float skin_uoff;
extern unsigned int skin_tint;
int    fx_init(const char *dir);                     /* loads fx.ptex (required) and pk.ptex (optional) */
int    fx_init_bank(const char *dir, const char *base, int bank);
int    fx_ready(void);
int    fx_find(const char *name);
extern int fx_fixed;                                /* 1: the next non-flat fx_draw is an upright plane turned by yaw, not camera-facing */
extern float fx_tilt;                                /* pitch (radians) for the next flat fx_draw */
void   fx_set_eye(const ScePspFVector3 *eye);        /* camera position: upright sprites turn to face it (FaceCamera) */
void   fx_draw(int frame, const ScePspFVector3 *pos, float yaw, float kx, float ky, int flat, unsigned int color);
void   gfx_disc(const ScePspFVector3 *pos, float r, unsigned int color, float yaw, int vertical);
void   audio_init(void);
void   audio_term(void);
Sound *res_sound(const char *path);
void   audio_music(const char *path, float volume);       /* stream a looping .psnd from the Memory Stick; NULL stops */
unsigned int audio_music_played(void);
int    audio_play(const Sound *s, float volume, int loop);   /* returns voice id or -1 */
int    audio_play_ex(const Sound *s, float volume, int loop, float pitch);
int    audio_render_test(const Sound *s, float pitch, short *dst, int max);   /* test: one sound through the mixer */
int    audio_music_peek(short *dst, int frames);   /* test: newest decoded music frames (stereo) */   /* pitch = playback rate (1 = as recorded) */
void   audio_set_volume(int voice, float volume);
void   audio_set_pitch(int voice, float pitch);
void   audio_stop_oneshots(void);
int    audio_voice_is(int voice, const Sound *s);               /* 1 while that voice still plays s */
void   audio_stop(int voice);
int    audio_active(void);

/* ---------- camera ---------- */
typedef struct { ScePspFVector3 eye, target; float fov, znear, zfar, cull_far; } Camera;   /* cull_far > 0: nothing wholly past it is drawn (fog end) */
void cam_apply(const Camera *c);

/* ---------- input ---------- */
typedef struct {
    unsigned int held, pressed, released;
    float ax, ay;                                    /* analog -1..1 with dead zone */
} Input;
void input_init(void);
void input_update(Input *in);

/* ---------- app loop ---------- */
typedef struct {
    void (*init)(void);
    void (*update)(float dt, const Input *in);       /* fixed step */
    void (*render)(float alpha);                     /* alpha: interpolation 0..1 */
    void (*shutdown)(void);
    float step;                                      /* seconds per update, e.g. 1/60 */
} App;
int  engine_running(void);
void engine_quit(void);
int  engine_run(const App *app);
float engine_fps(void);

#endif
