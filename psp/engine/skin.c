/* Skinned meshes (.pskn) and clips (.panm) from pipeline/skin2psp.py, CPU-skinned each frame. */
#include "engine.h"
#include <pspkernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <math.h>
Texture *skin_override = NULL; float skin_uoff = 0.0f;   /* replaces the skin texture for the next gfx_draw_skin, scrolled by skin_uoff on both axes (invincibility glow) */
unsigned int skin_tint = 0xffffffff;   /* vertex colour for the next anim_apply (alpha < 255 makes the model translucent) */

typedef struct { short parent; unsigned short pad; float pos[3], rot[4], scale[3], bind[16]; char name[32]; } SkinBone; /* 140 B */
typedef struct { float u, v, x, y, z; unsigned char bone[4]; float w[4]; } SkinVert;                                   /* 40 B */

/* ---- 4x4 row-major matrices, column vectors (M * v) ---- */
static void m_mul(float *o, const float *a, const float *b) {
    float r[16];
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++)
            r[i * 4 + j] = a[i * 4] * b[j] + a[i * 4 + 1] * b[4 + j] + a[i * 4 + 2] * b[8 + j] + a[i * 4 + 3] * b[12 + j];
    memcpy(o, r, sizeof r);
}

static void m_trs(float *m, const float *p, const float *q, const float *s) {
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float r[9] = { 1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w),
                   2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w),
                   2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y) };
    for (int i = 0; i < 3; i++) {
        m[i * 4 + 0] = r[i * 3 + 0] * s[0];
        m[i * 4 + 1] = r[i * 3 + 1] * s[1];
        m[i * 4 + 2] = r[i * 3 + 2] * s[2];
        m[i * 4 + 3] = p[i];
    }
    m[12] = m[13] = m[14] = 0; m[15] = 1;
}

SkinMesh *res_skin(const char *path, const char *texdir) {
    int size = 0;
    unsigned char *b = res_load_file(path, &size);
    if (!b || size < 112 || memcmp(b, "PSKN", 4) != 0) { free(b); return NULL; }
    SkinMesh *m = calloc(1, sizeof *m);
    m->nbones = *(unsigned short *)(b + 6);
    m->nverts = *(unsigned int *)(b + 8);
    m->nidx = *(unsigned int *)(b + 12);
    char tex[33] = {0}; memcpy(tex, b + 16, 32);
    memcpy(m->mesh_from_root, b + 48, 64);
    m->bones = b + 112;
    m->verts = (unsigned char *)m->bones + m->nbones * sizeof(SkinBone);
    m->idx = (unsigned short *)((unsigned char *)m->verts + m->nverts * sizeof(SkinVert));
    if (m->nverts > (unsigned)size || m->nidx > (unsigned)size || m->nbones > 255 ||
        (size_t)((unsigned char *)(m->idx + m->nidx) - b) > (size_t)size) { free(m); free(b); return NULL; }   /* cut-short or damaged file */
    m->out = memalign(16, m->nverts * sizeof(Vertex));
    m->world = malloc(m->nbones * 16 * sizeof(float));
    m->skin = malloc(m->nbones * 16 * sizeof(float));
    if (tex[0]) {
        char tp[96]; snprintf(tp, sizeof tp, "%s/%s.ptex", texdir, tex);
        m->tex = res_texture(tp);
    }
    m->blob = b; m->ok = 1;
    skin_pose(m, NULL, 0.0f);          /* rest pose */
    return m;
}

Anim *res_anim(const char *path) {
    int size = 0;
    unsigned char *b = res_load_file(path, &size);
    if (!b || size < 44 || memcmp(b, "PANM", 4) != 0) { free(b); return NULL; }
    Anim *a = calloc(1, sizeof *a);
    a->nbones = *(unsigned short *)(b + 4);
    a->nframes = *(unsigned short *)(b + 6);
    a->fps = *(float *)(b + 8);
    memcpy(a->name, b + 12, 31);
    a->frames = (float *)(b + 44);
    if (!a->nframes || !(a->fps > 0) || 44 + (size_t)a->nframes * a->nbones * 7 * sizeof(float) > (size_t)size) { free(a); free(b); return NULL; }   /* cut-short or damaged */
    a->length = (a->nframes - 1) / a->fps;
    a->blob = b; a->ok = 1;
    return a;
}

/* blend two (pos, quat) pairs: o = a + (b - a) * k, quats by nlerp along the short arc */
static void blend(float *op, float *oq, const float *ap, const float *aq, const float *bp, const float *bq, float k) {
    float d = aq[0] * bq[0] + aq[1] * bq[1] + aq[2] * bq[2] + aq[3] * bq[3], sgn = d < 0 ? -1.0f : 1.0f, n = 0;
    for (int c = 0; c < 3; c++) op[c] = ap[c] + (bp[c] - ap[c]) * k;
    for (int c = 0; c < 4; c++) { oq[c] = aq[c] + (sgn * bq[c] - aq[c]) * k; n += oq[c] * oq[c]; }
    n = 1.0f / sqrtf(n);
    for (int c = 0; c < 4; c++) oq[c] *= n;
}

/* sample bone i of clip a at time t (falls back to the rest pose) */
static void sample(const SkinMesh *m, const Anim *a, float t, int i, float *p, float *q) {
    const SkinBone *bn = &((const SkinBone *)m->bones)[i];
    if (!a || !a->ok || a->nbones != m->nbones) {
        memcpy(p, bn->pos, 3 * sizeof(float)); memcpy(q, bn->rot, 4 * sizeof(float));
        return;
    }
    float fr = t * a->fps;
    if (fr < 0) fr = 0;
    if (fr > a->nframes - 1) fr = a->nframes - 1;
    int f0 = (int)fr, f1 = f0 + 1 < a->nframes ? f0 + 1 : f0;
    const float *A = a->frames + (f0 * a->nbones + i) * 7, *B = a->frames + (f1 * a->nbones + i) * 7;
    blend(p, q, A, A + 3, B, B + 3, fr - f0);
}

void skin_pose(SkinMesh *m, const Anim *a, float t) { skin_pose_blend(m, a, t, NULL, 0, 0); }

void skin_pose_blend(SkinMesh *m, const Anim *a, float ta, const Anim *b, float tb, float w) {
    const SkinBone *bones = m->bones;
    for (int i = 0; i < m->nbones; i++) {
        const SkinBone *bn = &bones[i];
        float p[3], q[4], local[16];
        sample(m, a, ta, i, p, q);
        if (w > 0.0f) {                           /* crossfade toward clip b */
            float pb[3], qb[4];
            sample(m, b, tb, i, pb, qb);
            blend(p, q, p, q, pb, qb, w > 1.0f ? 1.0f : w);
        }
        m_trs(local, p, q, bn->scale);
        float *w = m->world + i * 16;
        if (bn->parent >= 0) m_mul(w, m->world + bn->parent * 16, local); else memcpy(w, local, sizeof local);
        float tmp[16];
        m_mul(tmp, m->mesh_from_root, w);
        m_mul(m->skin + i * 16, tmp, bn->bind);
    }

    const SkinVert *sv = m->verts;
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    for (unsigned int v = 0; v < m->nverts; v++) {
        float x = 0, y = 0, z = 0;
        for (int j = 0; j < 4; j++) {
            float wt = sv[v].w[j];
            if (wt <= 0.0f) continue;
            const float *M = m->skin + sv[v].bone[j] * 16;
            x += wt * (M[0] * sv[v].x + M[1] * sv[v].y + M[2] * sv[v].z + M[3]);
            y += wt * (M[4] * sv[v].x + M[5] * sv[v].y + M[6] * sv[v].z + M[7]);
            z += wt * (M[8] * sv[v].x + M[9] * sv[v].y + M[10] * sv[v].z + M[11]);
        }
        Vertex *o = &m->out[v];
        o->u = sv[v].u; o->v = sv[v].v; o->color = skin_tint; o->x = x; o->y = y; o->z = z;
        if (x < lo[0]) lo[0] = x; if (y < lo[1]) lo[1] = y; if (z < lo[2]) lo[2] = z;
        if (x > hi[0]) hi[0] = x; if (y > hi[1]) hi[1] = y; if (z > hi[2]) hi[2] = z;
    }
    memcpy(m->bmin, lo, sizeof lo); memcpy(m->bmax, hi, sizeof hi);
    sceKernelDcacheWritebackRange(m->out, m->nverts * sizeof(Vertex));
}

/* ---- playback with crossfades ---- */
static float advance(const Anim *a, float t, float dt, int loop) {
    if (!a) return 0;
    t += dt;
    if (t > a->length) t = (loop && a->length > 0) ? fmodf(t, a->length) : a->length;
    return t;
}

void anim_play(AnimPlayer *p, const Anim *a, int loop, float fade) {
    if (!p->cur || fade <= 0.0f) {                  /* hard switch */
        p->cur = a; p->t = 0; p->loop = loop; p->next = NULL; p->fade = 0;
        return;
    }
    if (p->next) { p->cur = p->next; p->t = p->tn; p->loop = p->loop_next; }   /* finish any fade in progress */
    p->next = a; p->tn = 0; p->loop_next = loop; p->fade = 0; p->fade_len = fade;
}

void anim_update(AnimPlayer *p, float dt) {
    p->t = advance(p->cur, p->t, dt, p->loop);
    if (!p->next) return;
    p->tn = advance(p->next, p->tn, dt, p->loop_next);
    p->fade += dt;
    if (p->fade >= p->fade_len) {                   /* fade done: next becomes current */
        p->cur = p->next; p->t = p->tn; p->loop = p->loop_next;
        p->next = NULL; p->fade = 0;
    }
}

void anim_apply(const AnimPlayer *p, SkinMesh *m) {
    if (p->next) skin_pose_blend(m, p->cur, p->t, p->next, p->tn, p->fade / p->fade_len);
    else skin_pose(m, p->cur, p->t);
}

int anim_finished(const AnimPlayer *p) {
    return p->cur && !p->loop && !p->next && p->t >= p->cur->length;
}

void gfx_draw_skin(const SkinMesh *m, const ScePspFVector3 *pos, float yaw, float scale) {
    if (!m || !m->ok) return;
    sceGumMatrixMode(GU_MODEL);
    sceGumLoadIdentity();
    sceGumTranslate(pos);
    if (yaw != 0.0f) sceGumRotateY(yaw);
    if (scale != 1.0f) { ScePspFVector3 s = { scale, scale, scale }; sceGumScale(&s); }
    gfx_bind_texture(skin_override ? skin_override : m->tex);
    if (skin_override) { sceGuTexOffset(skin_uoff, skin_uoff); gfx_uv_dirty = 1; }
    sceGumDrawArray(GU_TRIANGLES,
        GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_INDEX_16BIT | GU_TRANSFORM_3D,
        m->nidx, m->idx, m->out);
}
