/* 2D UI: sprites and bitmap-font text from the atlas built by pipeline/ui2psp.py (ui.ptex + ui.tbl). */
#include "engine.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define MAX_FRAMES 128
#define MAX_FONTS 4
#define MAX_GLYPHS 128

typedef struct { char name[28]; unsigned short x, y, w, h; unsigned char atl; } Frame;   /* atl 0 = ui.ptex, 1 = the extra (HUD) atlas */
typedef struct { unsigned short id, x, y, w, h; short xo, yo, xa; } Glyph;
typedef struct { char name[28]; unsigned short n, line, base; Glyph g[MAX_GLYPHS]; short map[128]; } Font;

static Texture *tex, *tex1;
static Frame frames[MAX_FRAMES]; static int nframes;
static Font fonts[MAX_FONTS]; static int nfonts;

typedef struct { short u, v; unsigned int c; short x, y, z; } UiVert;

static unsigned short rd16(const unsigned char *p) { return (unsigned short)(p[0] | (p[1] << 8)); }
static short rds16(const unsigned char *p) { return (short)rd16(p); }

int ui_init(const char *dir) {
    char path[96]; int size = 0;
    snprintf(path, sizeof path, "%s/ui.ptex", dir); tex = res_texture(path);
    snprintf(path, sizeof path, "%s/ui.tbl", dir);
    unsigned char *b = res_load_file(path, &size);
    if (!tex || !tex->ok || !b || size < 12 || memcmp(b, "PUIT", 4)) { free(b); return 0; }
    nframes = rd16(b + 4); nfonts = rd16(b + 6);
    const unsigned char *p = b + 12, *end = b + size;
    if (nframes > MAX_FRAMES || nfonts > MAX_FONTS || 12 + nframes * 36 > size) { free(b); nframes = nfonts = 0; return 0; }
    for (int i = 0; i < nframes; i++, p += 36) {
        memcpy(frames[i].name, p, 28); frames[i].name[27] = 0;
        frames[i].x = rd16(p + 28); frames[i].y = rd16(p + 30); frames[i].w = rd16(p + 32); frames[i].h = rd16(p + 34);
    }
    for (int f = 0; f < nfonts; f++) {
        if (p + 36 > end || p + 36 + rd16(p + 28) * 16 > end) { nfonts = f; break; }   /* cut-short table: keep the fonts read so far */
        Font *ft = &fonts[f]; memset(ft->map, 0xff, sizeof ft->map);   /* -1 = no glyph */
        memcpy(ft->name, p, 28); ft->name[27] = 0;
        int ng = rd16(p + 28); ft->line = rd16(p + 30); ft->base = rd16(p + 32); p += 36;
        for (int i = 0; i < ng; i++, p += 16) {
            if (i < MAX_GLYPHS) {
                Glyph *g = &ft->g[i];
                g->id = rd16(p); g->x = rd16(p + 2); g->y = rd16(p + 4); g->w = rd16(p + 6); g->h = rd16(p + 8);
                g->xo = rds16(p + 10); g->yo = rds16(p + 12); g->xa = rds16(p + 14);
                if (g->id < 128) ft->map[g->id] = (short)i;
            }
        }
        ft->n = ng > MAX_GLYPHS ? MAX_GLYPHS : ng;
        if (ft->map[32] >= 0) {                               /* the font's own space is only ~5 px: give words a normal gap */
            Glyph *sp = &ft->g[ft->map[32]]; int want = ft->line * 8 / 25;
            if (sp->xa < want) sp->xa = (short)want;
        }
    }
    free(b);
    return 1;
}

/* a second frame-only atlas (<base>.ptex + <base>.tbl, same table format with no fonts): its frames get ids after the first atlas's */
int ui_init_extra(const char *dir, const char *base) {
    char path[96]; int size = 0;
    snprintf(path, sizeof path, "%s/%s.ptex", dir, base); tex1 = res_texture(path);
    snprintf(path, sizeof path, "%s/%s.tbl", dir, base);
    unsigned char *b = res_load_file(path, &size);
    if (!tex1 || !tex1->ok || !b || size < 12 || memcmp(b, "PUIT", 4)) { free(b); tex1 = NULL; return 0; }
    int n = rd16(b + 4); const unsigned char *p = b + 12;
    for (int i = 0; i < n && nframes < MAX_FRAMES && p + 36 <= b + size; i++, p += 36) {
        Frame *f = &frames[nframes++]; memcpy(f->name, p, 28); f->name[27] = 0; f->atl = 1;
        f->x = rd16(p + 28); f->y = rd16(p + 30); f->w = rd16(p + 32); f->h = rd16(p + 34);
    }
    free(b);
    return 1;
}

int ui_ready(void) { return tex && tex->ok; }

int ui_frame(const char *name) {
    for (int i = 0; i < nframes; i++) if (!strcmp(frames[i].name, name)) return i;
    return -1;
}
void ui_frame_size(int f, int *w, int *h) { if (f < 0 || f >= nframes) { *w = *h = 0; return; } *w = frames[f].w; *h = frames[f].h; }

static void begin(void) {
    gfx_bind_texture(tex);
    sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_FOG);
}
static void begin_f(int f) {
    gfx_bind_texture(frames[f].atl && tex1 ? tex1 : tex);
    sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_FOG);
}
static void quad(int u, int v, int w, int h, int x, int y, unsigned int col) {
    UiVert *vt = sceGuGetMemory(2 * sizeof(UiVert));
    vt[0] = (UiVert){ (short)u, (short)v, col, (short)x, (short)y, 0 };
    vt[1] = (UiVert){ (short)(u + w), (short)(v + h), col, (short)(x + w), (short)(y + h), 0 };
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, NULL, vt);
}

/* frame f with its top-left at (x, y); col tints (0xffffffff = as drawn, alpha fades) */
void ui_sprite(int f, int x, int y, unsigned int col) {
    if (!ui_ready() || f < 0 || f >= nframes) return;
    begin_f(f); quad(frames[f].x, frames[f].y, frames[f].w, frames[f].h, x, y, col);
    sceGuEnable(GU_DEPTH_TEST);
}
void ui_sprite_c(int f, int cx, int y, unsigned int col) {
    if (f < 0 || f >= nframes) return;
    ui_sprite(f, cx - frames[f].w / 2, y, col);
}
/* a slice of frame f (sx, sy, sw, sh inside the frame) drawn at (x, y): bars, meters */
void ui_sprite_part(int f, int sx, int sy, int sw, int sh, int x, int y, unsigned int col) {
    if (!ui_ready() || f < 0 || f >= nframes || sw <= 0 || sh <= 0) return;
    begin_f(f); quad(frames[f].x + sx, frames[f].y + sy, sw, sh, x, y, col);
    sceGuEnable(GU_DEPTH_TEST);
}

/* frame f scaled by k about its centre (cx, cy): particles, pulses */
void ui_sprite_scaled(int f, int cx, int cy, float k, unsigned int col) {
    if (!ui_ready() || f < 0 || f >= nframes || k <= 0) return;
    int w = (int)(frames[f].w * k + 0.5f), h = (int)(frames[f].h * k + 0.5f); if (w < 1) w = 1; if (h < 1) h = 1;
    begin_f(f);
    UiVert *vt = sceGuGetMemory(2 * sizeof(UiVert));
    vt[0] = (UiVert){ (short)frames[f].x, (short)frames[f].y, col, (short)(cx - w / 2), (short)(cy - h / 2), 0 };
    vt[1] = (UiVert){ (short)(frames[f].x + frames[f].w), (short)(frames[f].y + frames[f].h), col, (short)(cx - w / 2 + w), (short)(cy - h / 2 + h), 0 };
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, NULL, vt);
    sceGuEnable(GU_DEPTH_TEST);
}

int ui_font(const char *name) {
    for (int i = 0; i < nfonts; i++) if (!strcmp(fonts[i].name, name)) return i;
    return -1;
}
int ui_font_height(int font) { return font >= 0 && font < nfonts ? fonts[font].line : 0; }

static const Glyph *glyph(const Font *ft, int ch) {
    if (ch < 0 || ch >= 128) ch = '?';
    int i = ft->map[ch];
    if (i < 0) i = ft->map['?'];
    return i < 0 ? NULL : &ft->g[i];
}

/* width of s at scale sc, in screen pixels */
int ui_text_width_s(int font, float sc, const char *s) {
    if (font < 0 || font >= nfonts) return 0;
    float w = 0;
    for (; *s; s++) { const Glyph *g = glyph(&fonts[font], (unsigned char)*s); if (g) w += g->xa * sc; }
    return (int)(w + 0.5f);
}
int ui_text_width(int font, const char *s) { return ui_text_width_s(font, 1.0f, s); }

static void draw_text(int font, int x, int y, float sc, unsigned int col, const char *s) {
    if (!ui_ready() || font < 0 || font >= nfonts) return;
    const Font *ft = &fonts[font];
    float pen = (float)x;
    begin();
    for (; *s; s++) {
        const Glyph *g = glyph(ft, (unsigned char)*s);
        if (!g) continue;
        if (g->w && g->h) {
            UiVert *vt = sceGuGetMemory(2 * sizeof(UiVert));
            int dx = (int)(pen + g->xo * sc + 0.5f), dy = y + (int)(g->yo * sc + 0.5f);
            int dw = (int)(g->w * sc + 0.5f), dh = (int)(g->h * sc + 0.5f);
            if (dw < 1) dw = 1; if (dh < 1) dh = 1;
            vt[0] = (UiVert){ (short)g->x, (short)g->y, col, (short)dx, (short)dy, 0 };
            vt[1] = (UiVert){ (short)(g->x + g->w), (short)(g->y + g->h), col, (short)(dx + dw), (short)(dy + dh), 0 };
            sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, NULL, vt);
        }
        pen += g->xa * sc;
    }
    sceGuEnable(GU_DEPTH_TEST);
}

/* align: 0 left edge at x, 1 centred on x, 2 right edge at x; sc scales the font (1 = atlas size) */
void ui_text_ex(int font, int align, int x, int y, float sc, unsigned int col, const char *fmt, ...) {
    char buf[128];
    va_list ap; va_start(ap, fmt); vsnprintf(buf, sizeof buf, fmt, ap); va_end(ap);
    int w = align ? ui_text_width_s(font, sc, buf) : 0;
    draw_text(font, align == 1 ? x - w / 2 : align == 2 ? x - w : x, y, sc, col, buf);
}

/* word-wrap s into maxw pixels, lines `lead` pixels apart; returns the number of lines drawn */
int ui_text_wrap(int font, int x, int y, int maxw, int lead, float sc, unsigned int col, const char *s) {
    char line[128]; int n = 0, lines = 0;
    line[0] = 0;
    while (*s) {
        char word[48]; int wl = 0;
        while (*s == ' ') s++;
        while (*s && *s != ' ' && wl < 47) word[wl++] = *s++;
        word[wl] = 0;
        if (!wl) break;
        char trial[128]; snprintf(trial, sizeof trial, n ? "%s %s" : "%s%s", line, word);
        if (n && ui_text_width_s(font, sc, trial) > maxw) {
            draw_text(font, x, y + lines * lead, sc, col, line); lines++;
            snprintf(line, sizeof line, "%s", word); n = 1;
        } else { snprintf(line, sizeof line, "%s", trial); n = 1; }
    }
    if (n) { draw_text(font, x, y + lines * lead, sc, col, line); lines++; }
    return lines;
}
