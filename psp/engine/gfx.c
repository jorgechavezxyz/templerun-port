#include "engine.h"
#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspdebug.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

#define BUF_W 512
#define FB0 0x000000
#define FB1 0x088000
static unsigned int __attribute__((aligned(16))) list[262144];
static const Texture *bound;
static int draw_calls, culled;
static int gb_ni, gb_nvb, gb_nlb;   /* clipping-path buffers used this frame */                   /* clipping-path buffers used this frame (see draw_mesh_clipped) */
static int lmq_n;                          /* queued lightmap passes (see gfx_flush_lightmap) */
static unsigned int draw_off = FB0;        /* VRAM offset of the buffer being drawn */

/* ---------- debug text: queued, then blitted into the finished frame ---------- */
#define MAX_TEXT 64
static struct { int col, row; unsigned int color; char s[61]; } text_q[MAX_TEXT];
static int text_n;

void gfx_text(int col, int row, unsigned int color, const char *fmt, ...) {
    if (text_n >= MAX_TEXT) return;
    va_list ap; va_start(ap, fmt);
    vsnprintf(text_q[text_n].s, sizeof text_q[text_n].s, fmt, ap);
    va_end(ap);
    text_q[text_n].col = col; text_q[text_n].row = row; text_q[text_n].color = color;
    text_n++;
}

/* Font texture: the SDK debug font (ASCII 32..127) rendered once into RAM as
 * a 128x64 RGBA texture (16x6 glyphs of 8x8), stored with a 512-pixel stride. */
static unsigned int __attribute__((aligned(16))) font_px[512 * 64];
static int font_ready;

static void font_build(void) {
    memset(font_px, 0, sizeof font_px);
    pspDebugScreenInitEx(font_px, PSP_DISPLAY_PIXEL_FORMAT_8888, 0);
    pspDebugScreenEnableBackColor(0);
    pspDebugScreenSetTextColor(0xffffffff);
    for (int ch = 32; ch < 128; ch++) {
        char s[2] = { (char)ch, 0 };
        pspDebugScreenSetXY((ch - 32) % 16, (ch - 32) / 16);
        pspDebugScreenPuts(s);
    }
    sceKernelDcacheWritebackRange(font_px, sizeof font_px);
    font_ready = 1;
}

typedef struct { short u, v; unsigned int c; short x, y, z; } TextVert;   /* 16-bit sprite verts */

static void flush_text(void) {
    if (!text_n) return;
    if (!font_ready) font_build();
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_FOG);
    sceGuEnable(GU_TEXTURE_2D);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexImage(0, 128, 64, 512, font_px);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexScale(1.0f, 1.0f);
    sceGuTexOffset(0.0f, 0.0f);
    bound = NULL;
    for (int i = 0; i < text_n; i++) {
        int len = strlen(text_q[i].s);
        if (!len) continue;
        TextVert *v = sceGuGetMemory(len * 2 * sizeof(TextVert));
        int n = 0;
        for (int k = 0; k < len; k++) {
            int ch = (unsigned char)text_q[i].s[k];
            if (ch < 32 || ch > 127) ch = '?';
            /* the debug font lays glyphs out on a 7x8 cell grid */
            short gu = ((ch - 32) % 16) * 7, gv = ((ch - 32) / 16) * 8;
            short x = (text_q[i].col + k) * 7, y = text_q[i].row * 8;
            v[n++] = (TextVert){ gu, gv, text_q[i].color, x, y, 0 };
            v[n++] = (TextVert){ gu + 7, gv + 8, text_q[i].color, x + 7, y + 8, 0 };
        }
        sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D,
                       n, NULL, v);
    }
    sceGuEnable(GU_DEPTH_TEST);
    text_n = 0;
}

/* ---------- frustum culling (sphere vs 6 planes, planes in world space) ---------- */
static float planes[6][4];
static int have_frustum;

int gfx_sphere_visible(const ScePspFVector3 *c, float r) {
    if (!have_frustum) return 1;
    for (int i = 0; i < 6; i++)
        if (planes[i][0] * c->x + planes[i][1] * c->y + planes[i][2] * c->z + planes[i][3] < -r)
            return 0;
    return 1;
}

int gfx_culled(void) { return culled; }

void gfx_init(void) {
    sceGuInit();
    sceGuStart(GU_DIRECT, list);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, BUF_W);
    sceGuDispBuffer(SCR_W, SCR_H, (void *)0x88000, BUF_W);
    sceGuDepthBuffer((void *)0x110000, BUF_W);
    sceGuOffset(2048 - SCR_W / 2, 2048 - SCR_H / 2);
    sceGuViewport(2048, 2048, SCR_W, SCR_H);
    sceGuDepthRange(65535, 0);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuEnable(GU_CLIP_PLANES);                              /* real hardware drops, rather than clips, triangles crossing the near plane without this */
    sceGuDepthFunc(GU_GEQUAL);
    sceGuEnable(GU_DEPTH_TEST);
    sceGuFrontFace(GU_CW);
    sceGuDisable(GU_CULL_FACE);
    sceGuShadeModel(GU_SMOOTH);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
    sceGuAlphaFunc(GU_GREATER, 0x20, 0xff);
    sceGuEnable(GU_ALPHA_TEST);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);
}

void gfx_term(void) { sceGuTerm(); }

/* The previous frame's display list is finished in gfx_end but only waited for here, so the game update between two
 * frames runs on the CPU while the GPU is still drawing (the list buffer and the skinned vertices are only rewritten
 * after this point). */
static int list_pending;
unsigned gfx_wait_us;                                        /* debug: time spent waiting in the last gfx_wait */
void gfx_wait(void) {
    if (!list_pending) return;
    list_pending = 0;
    unsigned t0 = sceKernelGetSystemTimeLow();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
    gfx_wait_us = sceKernelGetSystemTimeLow() - t0;
    draw_off = (draw_off == FB0) ? FB1 : FB0;
}
void gfx_begin(unsigned int clear_color) {
    gfx_wait();
    sceGuStart(GU_DIRECT, list);
    sceGuClearColor(clear_color);
    sceGuClearDepth(0);
    sceGuClear(GU_COLOR_BUFFER_BIT | GU_DEPTH_BUFFER_BIT);
    bound = NULL; lmq_n = 0; gb_ni = gb_nvb = gb_nlb = 0; gfx_gb_clipped = gfx_gb_meshes = gfx_gb_verts = 0;
    draw_calls = culled = 0;
}

void gfx_end(void) {
    flush_text();
    sceGuFinish();
    list_pending = 1;                                         /* shown by the next gfx_begin / gfx_wait */
}

static float fog_n, fog_f; static unsigned int fog_c; static int fog_on;
Texture *gfx_lightmap; int gfx_lm_double; float gfx_lod_bias;   /* lm x1: the shader is a plain "previous * texture" (measured: matches the reference) */
void gfx_fog(float near, float far, unsigned int color) {
    fog_n = near; fog_f = far; fog_c = color; fog_on = far > near;
    if (far <= near) { sceGuDisable(GU_FOG); return; }
    sceGuFog(near, far, color);
    sceGuEnable(GU_FOG);
}

typedef struct { unsigned int c; short x, y, z; } RectVert;
void gfx_rect(int x, int y, int w, int h, unsigned int color) {   /* alpha-blended fill, 480x272 screen space */
    RectVert *v = sceGuGetMemory(2 * sizeof(RectVert));
    v[0] = (RectVert){ color, (short)x, (short)y, 0 };
    v[1] = (RectVert){ color, (short)(x + w), (short)(y + h), 0 };
    sceGuDisable(GU_TEXTURE_2D); bound = NULL;
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDrawArray(GU_SPRITES, GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, NULL, v);
    sceGuEnable(GU_DEPTH_TEST);
}

int gfx_uv_dirty;                                           /* the bound texture's scale / offset was changed (packed UVs, skin scroll) */
void gfx_bind_texture(const Texture *t) {
    if (t == bound) {
        if (gfx_uv_dirty && t && t->ok) { sceGuTexScale((float)t->sw / t->w, (float)t->sh / t->h); sceGuTexOffset(0.0f, 0.0f); }
        gfx_uv_dirty = 0; return;
    }
    bound = t; gfx_uv_dirty = 0;
    if (!t || !t->ok) { sceGuDisable(GU_TEXTURE_2D); return; }
    sceGuEnable(GU_TEXTURE_2D);
    sceGuClutMode(GU_PSM_8888, 0, 0xff, 0);
    sceGuClutLoad(t->ncl / 8, t->clut);
    sceGuTexMode(t->fmt == 4 ? GU_PSM_T4 : GU_PSM_T8, t->nmip, 0, t->swz);
    sceGuTexImage(0, t->w, t->h, t->w, t->data);
    if (t->nmip) {                                            /* levels follow level 0 back to back */
        const unsigned char *lp = t->data + (size_t)t->w * t->h; int lw = t->w, lh = t->h;
        for (int l = 1; l <= t->nmip; l++) { lw /= 2; lh /= 2; sceGuTexImage(l, lw, lh, lw, lp); lp += (size_t)lw * lh; }
        sceGuTexLevelMode(GU_TEXTURE_AUTO, gfx_lod_bias);     /* negative = sharper: the track is seen at a grazing angle */
        sceGuTexFilter(GU_LINEAR_MIPMAP_LINEAR, GU_LINEAR);
    } else
    sceGuTexFilter(GU_LINEAR, GU_LINEAR);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    if (t->clamp) sceGuTexWrap(GU_CLAMP, GU_CLAMP); else sceGuTexWrap(GU_REPEAT, GU_REPEAT);
    /* the image fills only (sw,sh) of the padded power-of-two texture */
    sceGuTexScale((float)t->sw / t->w, (float)t->sh / t->h);
    sceGuTexOffset(0.0f, 0.0f);
}

/* Lightmap passes are queued and drawn together by gfx_flush_lightmap (one lightmap bind and blend setup per frame instead of
 * a texture switch per mesh). Same result: the pass is depth-tested GEQUAL without depth writes, so a mesh drawn later in
 * front of an earlier one keeps it from being darkened, exactly as when the pass ran right after each mesh. */
#define LMQ 160
static struct { const Mesh *m; ScePspFMatrix4 mat; int cull; } lmq[LMQ];

/* Debug (gfx_gb_check): count triangles the real GE would drop. With clip planes on, it clips against the near plane and then
 * rejects any triangle with a vertex outside the 4096x4096 drawing area (screen offset 2048 - 240/136). PPSSPP's hardware renderers
 * draw them anyway, so these holes only show on a real PSP. */
int gfx_gb_off, gfx_gb_check, gfx_gb_drops, gfx_gb_tris; const Mesh *gfx_gb_worst; int gfx_gb_worst_n;
static ScePspFMatrix4 gb_vp;
static void gb_xf(const ScePspFMatrix4 *m, const float *p, float *o) {
    o[0] = m->x.x * p[0] + m->y.x * p[1] + m->z.x * p[2] + m->w.x; o[1] = m->x.y * p[0] + m->y.y * p[1] + m->z.y * p[2] + m->w.y;
    o[2] = m->x.z * p[0] + m->y.z * p[1] + m->z.z * p[2] + m->w.z; o[3] = m->x.w * p[0] + m->y.w * p[1] + m->z.w * p[2] + m->w.w;
}
static int gb_out(const float *c) {                          /* clip-space point -> outside the 4096 drawing area? */
    float sx = 2048.0f + c[0] / c[3] * 240.0f, sy = 2048.0f - c[1] / c[3] * 136.0f;
    return sx < 0 || sx >= 4096.0f || sy < 0 || sy >= 4096.0f;
}

/* ---------- guard-band safe drawing of meshes near the camera ----------
 * The real GE drops a whole triangle when, after near-plane clipping, any vertex lands outside its 4096x4096 drawing area
 * (about 7x the view distance off the view axis). A mesh whose bounding box could reach that far is drawn here instead: each
 * triangle is classified on the CPU against the near plane and planes at GBK x the screen edges; triangles inside are drawn with
 * a fresh index list (same vertices), triangles fully off screen are skipped, and the rest are clipped into new vertices.
 * Far meshes (almost all of them) take the plain path untouched. */
#define GBX 6.5f                                            /* clip planes at 6.5x / 12x the screen half-size: 1560 / 1632 px off centre, */
#define GBY 12.0f                                           /* inside the 2048 limit with margin, so few triangles need clipping */
#define GB_IDX 16384                                        /* per frame: indices of the kept triangles of meshes near the camera */
#define GB_VB (48 * 1024)                                   /* per frame: bytes of clipped vertices (base / lightmap pass) */
#define GB_LB (32 * 1024)
static unsigned short __attribute__((aligned(64))) gb_idx[GB_IDX];
static unsigned char __attribute__((aligned(64))) gb_vb[GB_VB], gb_lb[GB_LB];

static unsigned short gb_code_[4096];
int gfx_gb_meshes, gfx_gb_verts;                            /* debug: meshes / vertices classified by the clipping path this frame */
int gfx_gb_clipped;                                         /* debug: triangles made by clipping this frame */
static unsigned gb_code(const float *c) {
    float w = c[3], kx = GBX * w, ky = GBY * w; unsigned k = 0;
    if (c[2] < -w) k |= 1;
    if (c[0] > kx) k |= 2; if (c[0] < -kx) k |= 4; if (c[1] > ky) k |= 8; if (c[1] < -ky) k |= 16;
    if (c[0] > w) k |= 32; if (c[0] < -w) k |= 64; if (c[1] > w) k |= 128; if (c[1] < -w) k |= 256;
    return k;
}
/* a vertex being clipped: clip-space position, model-space position, uv / lightmap uv (raw: floats, or packed s/32768), colour */
typedef struct { float c[4]; float p[3], uv[2], lv[2]; unsigned col; } ClipV;
static float gb_plane(const float *c, int p) {
    switch (p) { case 0: return c[2] + c[3]; case 1: return GBX * c[3] - c[0]; case 2: return GBX * c[3] + c[0];
                 case 3: return GBY * c[3] - c[1]; default: return GBY * c[3] + c[1]; }
}
static unsigned lerp_col(unsigned a, unsigned b, float t) {
    unsigned o = 0;
    for (int sh = 0; sh < 32; sh += 8) { float x = (float)((a >> sh) & 255), y = (float)((b >> sh) & 255); o |= ((unsigned)(x + (y - x) * t + 0.5f) & 255) << sh; }
    return o;
}
static void clipv_lerp(ClipV *o, const ClipV *a, const ClipV *b, float t) {
    for (int j = 0; j < 4; j++) o->c[j] = a->c[j] + (b->c[j] - a->c[j]) * t;
    for (int j = 0; j < 3; j++) o->p[j] = a->p[j] + (b->p[j] - a->p[j]) * t;
    for (int j = 0; j < 2; j++) { o->uv[j] = a->uv[j] + (b->uv[j] - a->uv[j]) * t; o->lv[j] = a->lv[j] + (b->lv[j] - a->lv[j]) * t; }
    o->col = a->col == b->col ? a->col : lerp_col(a->col, b->col, t);
}
static ScePspFMatrix4 cam_vp;                               /* projection * view of the last cam_apply */
static int cam_vp_ok;
static float cam_e[3], cam_f[3], cam_zn;                    /* eye, unit forward, near distance */
#define GB_RATIO 5.0f                                       /* off-axis distance / depth below which a point is inside both guard planes */
static int sphere_gb_safe(const ScePspFVector3 *c, float r) {   /* whole sphere in front of the near plane and inside the guard planes? */
    float dx = c->x - cam_e[0], dy = c->y - cam_e[1], dz = c->z - cam_e[2];
    float d = dx * cam_f[0] + dy * cam_f[1] + dz * cam_f[2], dmin = d - r;
    if (dmin <= cam_zn) return 0;
    float lx = dx - d * cam_f[0], ly = dy - d * cam_f[1], lz = dz - d * cam_f[2];
    float l = lx * lx + ly * ly + lz * lz, lim = GB_RATIO * dmin - r;
    return lim > 0 && l < lim * lim;
}
#define VF_FLOAT (GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D)
#define VF_PV (GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_3D)
#define VF_PLV (GU_TEXTURE_16BIT | GU_VERTEX_16BIT | GU_TRANSFORM_3D)
#define PV_DEC (PV_SCALE / 32768.0f)
static void xf4(const ScePspFMatrix4 *m, const float *p, float *o) {
    o[0] = m->x.x * p[0] + m->y.x * p[1] + m->z.x * p[2] + m->w.x; o[1] = m->x.y * p[0] + m->y.y * p[1] + m->z.y * p[2] + m->w.y;
    o[2] = m->x.z * p[0] + m->y.z * p[1] + m->z.z * p[2] + m->w.z; o[3] = m->x.w * p[0] + m->y.w * p[1] + m->z.w * p[2] + m->w.w;
}
static inline void mesh_pos(const Mesh *m, unsigned i, float *p) {
    if (m->pv) { p[0] = m->pv[i].x * PV_DEC; p[1] = m->pv[i].y * PV_DEC; p[2] = m->pv[i].z * PV_DEC; }
    else { p[0] = m->verts[i].x; p[1] = m->verts[i].y; p[2] = m->verts[i].z; }
}
static void set_uv(const Texture *t, const float *k) {     /* packed UVs: scale / offset back to the texture's own space */
    if (!t || !t->ok) return;
    float sx = (float)t->sw / t->w, sy = (float)t->sh / t->h;
    sceGuTexScale(k[0] * sx, k[1] * sy); sceGuTexOffset(k[2] * sx, k[3] * sy); gfx_uv_dirty = 1;
}
static void lm_begin(void) {
    gfx_bind_texture(gfx_lightmap);
    sceGuEnable(GU_BLEND);
    if (gfx_lm_double) sceGuBlendFunc(GU_ADD, GU_DST_COLOR, GU_SRC_COLOR, 0, 0);
    else sceGuBlendFunc(GU_ADD, GU_DST_COLOR, GU_FIX, 0, 0);
    sceGuDepthMask(GU_TRUE);
    sceGuColor(0xffffffff);                                 /* packed lightmap vertices carry no colour: the material colour (white) is used */
    if (fog_on) sceGuFog(fog_n, fog_f, gfx_lm_double ? 0xff808080 : 0xffffffff);
}
static void lm_end(void) {
    if (fog_on) sceGuFog(fog_n, fog_f, fog_c);
    sceGuDepthMask(GU_FALSE);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
}
static void gb_check(const Mesh *m) {
    ScePspFMatrix4 mm, mvp; sceGumMatrixMode(GU_MODEL); sceGumStoreMatrix(&mm);
    gumMultMatrix(&mvp, &gb_vp, &mm);
    int drops = 0;
    for (unsigned t = 0; t + 2 < m->nidx; t += 3) {
        float c[3][4]; int behind = 0;
        for (int k = 0; k < 3; k++) { float p[3]; mesh_pos(m, m->idx[t + k], p); xf4(&mvp, p, c[k]); if (c[k][2] < -c[k][3]) behind++; }
        if (behind == 3) continue;
        float q[6][4]; int nq = 0;                            /* near-plane clipped polygon */
        for (int k = 0; k < 3; k++) {
            float *a = c[k], *b = c[(k + 1) % 3]; float da = a[2] + a[3], db = b[2] + b[3];
            if (da >= 0) { memcpy(q[nq++], a, sizeof q[0]); }
            if ((da >= 0) != (db >= 0)) { float f = da / (da - db); for (int j = 0; j < 4; j++) q[nq][j] = a[j] + (b[j] - a[j]) * f; nq++; }
        }
        int out = 0; for (int k = 0; k < nq; k++) if (q[k][3] <= 0 || gb_out(q[k])) out = 1;
        if (out) drops++;
        gfx_gb_tris++;
    }
    gfx_gb_drops += drops;
    if (drops > gfx_gb_worst_n) { gfx_gb_worst_n = drops; gfx_gb_worst = m; }
}
static void *gb_alloc_v(unsigned char *buf, int *used, int cap, int bytes) {
    int at = (*used + 63) & ~63;                            /* each block on its own cache line */
    if (at + bytes > cap) return NULL;
    *used = at + bytes; return buf + at;
}
/* Returns 0 when the mesh needs no clipping (plain path), 1 when it was drawn here (or found fully off screen).
 * The model matrix is set (without the packed-position scale) on entry. */
static int draw_mesh_clipped(const Mesh *m) {
    if (!cam_vp_ok || m->nsub > 32) return 0;
    ScePspFMatrix4 mm, mvp; sceGumMatrixMode(GU_MODEL); sceGumStoreMatrix(&mm);
    gumMultMatrix(&mvp, &cam_vp, &mm);
    unsigned any = 0, all = 0x1ff;                          /* bounding box corners: is a guard-band problem possible at all? */
    for (int k = 0; k < 8; k++) {
        float p[3] = { (k & 1) ? m->bmax[0] : m->bmin[0], (k & 2) ? m->bmax[1] : m->bmin[1], (k & 4) ? m->bmax[2] : m->bmin[2] }, c[4];
        xf4(&mvp, p, c); unsigned cd = gb_code(c); any |= cd; all &= cd;
    }
    if (!(any & 1) && (all & 0x1e0)) return 1;              /* box entirely off one screen edge: nothing to draw */
    if (!(any & 0x1f)) return 0;                            /* box inside the guard planes: plain path is safe */
    if (m->nvert > 4096 || gb_ni + (int)m->nidx > GB_IDX) return 0;
    gfx_gb_meshes++; gfx_gb_verts += m->nvert;
    for (unsigned i = 0; i < m->nvert; i++) { float p[3], c[4]; mesh_pos(m, i, p); xf4(&mvp, p, c); gb_code_[i] = (unsigned short)gb_code(c); }
    const int packed = m->pv != NULL, has_lm = packed ? m->plv != NULL : m->lmverts != NULL;
    const int vsz = packed ? sizeof(PVert) : sizeof(Vertex), lsz = packed ? sizeof(PLVert) : sizeof(Vertex);
    const void *vbase = packed ? (const void *)m->pv : (const void *)m->verts, *lbase = packed ? (const void *)m->plv : (const void *)m->lmverts;
    if (packed) { ScePspFVector3 s = { PV_SCALE, PV_SCALE, PV_SCALE }; sceGumScale(&s); }   /* draws below use the packed grid */
    static ClipV tri[3 * 1024];                             /* clipped polygons of one submesh, as triangles (before encoding) */
    for (int si = 0; si < m->nsub; si++) {
        const unsigned short *ix = m->idx + m->subs[si].start; unsigned cnt = m->subs[si].count;
        int i0 = gb_ni, nt = 0;
        for (unsigned t = 0; t + 2 < cnt; t += 3) {
            unsigned a = ix[t], b = ix[t + 1], d = ix[t + 2];
            unsigned ca = gb_code_[a], cb = gb_code_[b], cd = gb_code_[d], and_ = ca & cb & cd, or_ = ca | cb | cd;
            if (and_ & 1) continue;                         /* behind the near plane */
            if (!(or_ & 1) && (and_ & 0x1e0)) continue;     /* off screen */
            if (!(or_ & 0x1f)) { gb_idx[gb_ni++] = a; gb_idx[gb_ni++] = b; gb_idx[gb_ni++] = d; continue; }
            ClipV buf[2][10]; int n = 3, cur = 0; unsigned vi[3] = { a, b, d };   /* clip against the near and guard planes */
            for (int k = 0; k < 3; k++) {
                ClipV *o = &buf[0][k]; unsigned i = vi[k];
                mesh_pos(m, i, o->p); xf4(&mvp, o->p, o->c);
                if (packed) { o->uv[0] = m->pv[i].u; o->uv[1] = m->pv[i].v; o->col = m->pv[i].color;
                              if (m->plv) { o->lv[0] = m->plv[i].u; o->lv[1] = m->plv[i].v; } else o->lv[0] = o->lv[1] = 0; }
                else { o->uv[0] = m->verts[i].u; o->uv[1] = m->verts[i].v; o->col = m->verts[i].color;
                       if (m->lmverts) { o->lv[0] = m->lmverts[i].u; o->lv[1] = m->lmverts[i].v; } else o->lv[0] = o->lv[1] = 0; }
            }
            for (int pl = 0; pl < 5 && n >= 3; pl++) {
                if (!(or_ & (1u << pl))) continue;
                ClipV *in = buf[cur], *out = buf[cur ^ 1]; int no = 0;
                for (int k = 0; k < n; k++) {
                    ClipV *p = &in[k], *q = &in[(k + 1) % n]; float dp = gb_plane(p->c, pl), dq = gb_plane(q->c, pl);
                    if (dp >= 0 && no < 10) out[no++] = *p;
                    if ((dp >= 0) != (dq >= 0) && no < 10) clipv_lerp(&out[no++], p, q, dp / (dp - dq));
                }
                n = no; cur ^= 1;
            }
            for (int k = 1; k + 1 < n && nt + 3 <= (int)(sizeof tri / sizeof tri[0]); k++) { tri[nt++] = buf[cur][0]; tri[nt++] = buf[cur][k]; tri[nt++] = buf[cur][k + 1]; }
        }
        int ni = gb_ni - i0;
        void *cv = NULL, *cl = NULL;
        if (nt) {                                           /* encode the clipped triangles in the mesh's own vertex format */
            cv = gb_alloc_v(gb_vb, &gb_nvb, GB_VB, nt * vsz);
            if (cv && has_lm && m->lit && m->lit[si]) cl = gb_alloc_v(gb_lb, &gb_nlb, GB_LB, nt * lsz);
            if (!cv) nt = 0;
            for (int k = 0; k < nt; k++) {
                const ClipV *q = &tri[k];
                if (packed) {
                    PVert *o = (PVert *)cv + k;
                    o->u = q->uv[0] < 0 ? 0 : q->uv[0] > 65535.0f ? 65535 : (unsigned short)(q->uv[0] + 0.5f);
                    o->v = q->uv[1] < 0 ? 0 : q->uv[1] > 65535.0f ? 65535 : (unsigned short)(q->uv[1] + 0.5f);
                    o->color = q->col; o->x = (short)lrintf(q->p[0] / PV_DEC); o->y = (short)lrintf(q->p[1] / PV_DEC); o->z = (short)lrintf(q->p[2] / PV_DEC); o->pad = 0;
                    if (cl) { PLVert *l = (PLVert *)cl + k; l->u = q->lv[0] < 0 ? 0 : q->lv[0] > 65535.0f ? 65535 : (unsigned short)(q->lv[0] + 0.5f);
                              l->v = q->lv[1] < 0 ? 0 : q->lv[1] > 65535.0f ? 65535 : (unsigned short)(q->lv[1] + 0.5f); l->x = o->x; l->y = o->y; l->z = o->z; }
                } else {
                    Vertex *o = (Vertex *)cv + k;
                    o->u = q->uv[0]; o->v = q->uv[1]; o->color = q->col; o->x = q->p[0]; o->y = q->p[1]; o->z = q->p[2];
                    if (cl) { Vertex *l = (Vertex *)cl + k; *l = *o; l->u = q->lv[0]; l->v = q->lv[1]; l->color = 0xffffffff; }
                }
            }
            if (nt) sceKernelDcacheWritebackRange(cv, nt * vsz);
            if (cl) sceKernelDcacheWritebackRange(cl, nt * lsz);
        }
        gfx_gb_clipped += nt / 3;
        if (!ni && !nt) continue;
        if (ni) sceKernelDcacheWritebackRange(gb_idx + i0, ni * 2);
        gfx_bind_texture(m->tex[si]);
        if (packed) set_uv(m->tex[si], m->uvk);
        int vf = packed ? VF_PV : VF_FLOAT, lf = packed ? VF_PLV : VF_FLOAT;
        if (ni) { sceGumDrawArray(GU_TRIANGLES, vf | GU_INDEX_16BIT, ni, gb_idx + i0, vbase); draw_calls++; }
        if (nt) { sceGumDrawArray(GU_TRIANGLES, vf, nt, NULL, cv); draw_calls++; }
        if (has_lm && m->lit && m->lit[si] && gfx_lightmap && gfx_lightmap->ok) {   /* lightmap pass right away */
            lm_begin();
            if (packed) set_uv(gfx_lightmap, m->lmk);
            if (ni) { sceGumDrawArray(GU_TRIANGLES, lf | GU_INDEX_16BIT, ni, gb_idx + i0, lbase); draw_calls++; }
            if (nt && cl) { sceGumDrawArray(GU_TRIANGLES, lf, nt, NULL, cl); draw_calls++; }
            lm_end();
        }
        gb_ni = (gb_ni + 31) & ~31;                         /* next block starts on a fresh cache line (64 bytes) */
        if (gb_ni > GB_IDX) gb_ni = GB_IDX;
    }
    return 1;
}

int gfx_cull = 2;                                           /* 0 = no back-face culling, 1 / 2 = cull with front face CW / CCW (world meshes only) */
void gfx_draw_mesh(const Mesh *m, const ScePspFVector3 *pos, float yaw, float scale) {
    if (!m || !m->ok) return;
    /* bounding sphere in world space (yaw keeps the radius, so centre offset is rotated loosely by radius) */
    float hx = (m->bmax[0] - m->bmin[0]) * 0.5f, hy = (m->bmax[1] - m->bmin[1]) * 0.5f, hz = (m->bmax[2] - m->bmin[2]) * 0.5f;
    float r = sqrtf(hx * hx + hy * hy + hz * hz) * scale;
    float ox = (m->bmin[0] + m->bmax[0]) * 0.5f * scale, oy = (m->bmin[1] + m->bmax[1]) * 0.5f * scale,
          oz = (m->bmin[2] + m->bmax[2]) * 0.5f * scale;
    float off = sqrtf(ox * ox + oz * oz);
    ScePspFVector3 c = { pos->x + (yaw == 0.0f ? ox : 0), pos->y + oy, pos->z + (yaw == 0.0f ? oz : 0) };
    float rr = r + (yaw == 0.0f ? 0 : off);
    if (!gfx_sphere_visible(&c, rr)) { culled++; return; }
    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    sceGumTranslate(pos);
    if (yaw != 0.0f) sceGumRotateY(yaw);
    if (scale != 1.0f) { ScePspFVector3 s = { scale, scale, scale }; sceGumScale(&s); }
    if (gfx_cull) { sceGuFrontFace(gfx_cull == 1 ? GU_CW : GU_CCW); sceGuEnable(GU_CULL_FACE); }
    if (!gfx_gb_off && !sphere_gb_safe(&c, rr) && draw_mesh_clipped(m)) { if (gfx_cull) sceGuDisable(GU_CULL_FACE); return; }
    if (gfx_gb_check) gb_check(m);
    const int packed = m->pv != NULL;
    if (packed) { ScePspFVector3 s = { PV_SCALE, PV_SCALE, PV_SCALE }; sceGumScale(&s); }
    int lm_any = 0;
    for (int i = 0; i < m->nsub; i++) {
        gfx_bind_texture(m->tex[i]);
        if (packed) { set_uv(m->tex[i], m->uvk); sceGumDrawArray(GU_TRIANGLES, VF_PV | GU_INDEX_16BIT, m->subs[i].count, m->idx + m->subs[i].start, m->pv); }
        else sceGumDrawArray(GU_TRIANGLES, VF_FLOAT | GU_INDEX_16BIT, m->subs[i].count, m->idx + m->subs[i].start, m->verts);
        draw_calls++;
        if (m->lit && m->lit[i]) lm_any = 1;
    }
    if (packed ? !m->plv : !m->lmverts) lm_any = 0;
    /* "Temple Run/Terrain (Opaque)": albedo(UV0) * _Lightmap(UV1). One texture unit, so the lit submeshes are drawn again
     * with the lightmap UVs, blended as dst * src (or 2 * dst * src) at equal depth, without depth writes. The fog of this
     * pass fades to the colour that leaves dst unchanged, so the fogged first pass is kept in the distance. */
    if (lm_any && gfx_lightmap && gfx_lightmap->ok && lmq_n < LMQ) {
        lmq[lmq_n].m = m; lmq[lmq_n].cull = gfx_cull; sceGumStoreMatrix(&lmq[lmq_n].mat); lmq_n++;
    } else if (lm_any && gfx_lightmap && gfx_lightmap->ok) {    /* queue full: draw it now */
        lm_begin();
        if (packed) set_uv(gfx_lightmap, m->lmk);
        for (int i = 0; i < m->nsub; i++) {
            if (!m->lit[i]) continue;
            if (packed) sceGumDrawArray(GU_TRIANGLES, VF_PLV | GU_INDEX_16BIT, m->subs[i].count, m->idx + m->subs[i].start, m->plv);
            else sceGumDrawArray(GU_TRIANGLES, VF_FLOAT | GU_INDEX_16BIT, m->subs[i].count, m->idx + m->subs[i].start, m->lmverts);
            draw_calls++;
        }
        lm_end();
    }
    if (gfx_cull) sceGuDisable(GU_CULL_FACE);
}

void gfx_flush_lightmap(void) {
    if (!lmq_n) return;
    lm_begin();
    sceGumMatrixMode(GU_MODEL);
    int cull = -1;
    for (int q = 0; q < lmq_n; q++) {
        const Mesh *m = lmq[q].m;
        if (lmq[q].cull != cull) { cull = lmq[q].cull; if (cull) { sceGuFrontFace(cull == 1 ? GU_CW : GU_CCW); sceGuEnable(GU_CULL_FACE); } else sceGuDisable(GU_CULL_FACE); }
        sceGumLoadMatrix(&lmq[q].mat);
        if (m->pv) set_uv(gfx_lightmap, m->lmk); else if (gfx_uv_dirty) { gfx_uv_dirty = 1; bound = NULL; gfx_bind_texture(gfx_lightmap); }
        for (int i = 0; i < m->nsub; i++) {
            if (!m->lit[i]) continue;
            if (m->pv) sceGumDrawArray(GU_TRIANGLES, VF_PLV | GU_INDEX_16BIT, m->subs[i].count, m->idx + m->subs[i].start, m->plv);
            else sceGumDrawArray(GU_TRIANGLES, VF_FLOAT | GU_INDEX_16BIT, m->subs[i].count, m->idx + m->subs[i].start, m->lmverts);
            draw_calls++;
        }
    }
    sceGuDisable(GU_CULL_FACE);
    lm_end();
    lmq_n = 0;
}
int gfx_draw_calls(void) { return draw_calls; }

void cam_apply(const Camera *c) {
    sceGumMatrixMode(GU_PROJECTION);
    sceGumLoadIdentity();
    sceGumPerspective(c->fov, (float)SCR_W / SCR_H, c->znear, c->zfar);
    sceGumMatrixMode(GU_VIEW);
    sceGumLoadIdentity();
    ScePspFVector3 up = { 0, 1, 0 };
    sceGumLookAt((ScePspFVector3 *)&c->eye, (ScePspFVector3 *)&c->target, &up);
    { ScePspFMatrix4 pm, vm; sceGumMatrixMode(GU_PROJECTION); sceGumStoreMatrix(&pm); sceGumMatrixMode(GU_VIEW); sceGumStoreMatrix(&vm); gumMultMatrix(&cam_vp, &pm, &vm); cam_vp_ok = 1; gb_vp = cam_vp; }
    { float fx = c->target.x - c->eye.x, fy = c->target.y - c->eye.y, fz = c->target.z - c->eye.z, l = sqrtf(fx * fx + fy * fy + fz * fz);
      if (l > 1e-5f) { cam_f[0] = fx / l; cam_f[1] = fy / l; cam_f[2] = fz / l; } cam_e[0] = c->eye.x; cam_e[1] = c->eye.y; cam_e[2] = c->eye.z; cam_zn = c->znear; }

    /* build world-space frustum planes from the camera basis (normals point inward) */
    float fx = c->target.x - c->eye.x, fy = c->target.y - c->eye.y, fz = c->target.z - c->eye.z;
    float fl = sqrtf(fx * fx + fy * fy + fz * fz); fx /= fl; fy /= fl; fz /= fl;
    float rx = fz, ry = 0, rz = -fx;                          /* right = forward x up */
    float rl = sqrtf(rx * rx + rz * rz); if (rl < 1e-5f) { have_frustum = 0; return; }
    rx /= rl; rz /= rl;
    float ux = ry * fz - rz * fy, uy = rz * fx - rx * fz, uz = rx * fy - ry * fx;  /* up = right x forward */
    float tv = tanf(c->fov * 0.5f * (GU_PI / 180.0f)), th = tv * ((float)SCR_W / SCR_H);
    float n[6][3] = {
        { fx, fy, fz },                                         /* near */
        { -fx, -fy, -fz },                                      /* far */
        { fx * th + rx, fy * th + ry, fz * th + rz },           /* left  */
        { fx * th - rx, fy * th - ry, fz * th - rz },           /* right */
        { fx * tv + ux, fy * tv + uy, fz * tv + uz },           /* bottom */
        { fx * tv - ux, fy * tv - uy, fz * tv - uz },           /* top */
    };
    for (int i = 0; i < 6; i++) {
        float l = sqrtf(n[i][0] * n[i][0] + n[i][1] * n[i][1] + n[i][2] * n[i][2]);
        planes[i][0] = n[i][0] / l; planes[i][1] = n[i][1] / l; planes[i][2] = n[i][2] / l;
        planes[i][3] = -(planes[i][0] * c->eye.x + planes[i][1] * c->eye.y + planes[i][2] * c->eye.z);
    }
    planes[0][3] -= c->znear;                                   /* near plane sits znear ahead */
    planes[1][3] += c->cull_far > 0 && c->cull_far < c->zfar ? c->cull_far : c->zfar;   /* far plane: zfar, or the fog end (fully fogged = invisible) */
    have_frustum = 1;
}

/* Flat coloured disc (alpha blended, no texture, depth-tested but not written): ground shadow when vertical == 0,
 * otherwise a puff standing up and facing along yaw (dust). pos is in engine units. */
typedef struct { unsigned int color; float x, y, z; } DiscVert;
void gfx_disc(const ScePspFVector3 *pos, float r, unsigned int color, float yaw, int vertical) {
    DiscVert *v = sceGuGetMemory(14 * sizeof(DiscVert));
    v[0] = (DiscVert){ color, 0, 0, 0 };
    for (int i = 0; i <= 12; i++) {
        float a = i * (6.2831853f / 12.0f), c = cosf(a) * r, sn = sinf(a) * r;
        v[1 + i] = vertical ? (DiscVert){ color, c, sn, 0 } : (DiscVert){ color, c, 0, sn };
    }
    sceGumMatrixMode(GU_MODEL); sceGumLoadIdentity(); sceGumTranslate(pos);
    if (yaw != 0.0f) sceGumRotateY(yaw);
    sceGuDisable(GU_TEXTURE_2D); bound = NULL;
    sceGuDepthMask(GU_TRUE);
    sceGumDrawArray(GU_TRIANGLE_FAN, GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 14, NULL, v);
    sceGuDepthMask(GU_FALSE);
}
