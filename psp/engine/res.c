#include "engine.h"
#include <pspkernel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <malloc.h>
#include <math.h>
#include <zlib.h>

#define MAX_TEX 192                                           /* ~75 textures ship (49 death pictures, preloaded per character); an uncached load is never freed */
static struct { char path[64]; Texture *t; } tex_cache[MAX_TEX];
static int tex_count;
static Mesh *meshes[64];
static int mesh_count;

/* pipeline/zpack.py: 'PZ1' + NUL, u32 raw size, then a zlib stream. Inflated here, so every loader sees the raw file. */
unsigned long long res_inflate_us; unsigned int res_inflate_bytes;   /* time spent inflating, raw bytes produced (perf log) */
static void *unz(void *buf, int *size) {
    unsigned char *b = buf;
    if (*size < 8 || memcmp(b, "PZ1", 4) != 0) return buf;
    uLongf raw = *(unsigned int *)(b + 4);
    unsigned char *o = memalign(16, raw ? raw : 16);
    unsigned long long t0 = sceKernelGetSystemTimeWide();
    if (!o || uncompress(o, &raw, b + 8, *size - 8) != Z_OK || raw != *(unsigned int *)(b + 4)) { free(o); free(buf); return NULL; }
    res_inflate_us += sceKernelGetSystemTimeWide() - t0; res_inflate_bytes += raw;
    free(buf); *size = (int)raw;
    return o;
}
void *res_load_file(const char *path, int *size) {
    for (int tries = 0; ; tries++) {                          /* right after a wake from sleep the Memory Stick needs a moment: retry */
        FILE *f = fopen(path, "rb");
        void *buf = NULL;
        if (f) {
            fseek(f, 0, SEEK_END); *size = ftell(f); fseek(f, 0, SEEK_SET);
            buf = *size > 0 ? memalign(16, *size) : NULL;
            if (buf && fread(buf, 1, *size, f) != (size_t)*size) { free(buf); buf = NULL; }
            fclose(f);
            if (buf) return unz(buf, size);
        }
        if (tries >= 40 || !engine_io_settling()) return NULL;
        sceKernelDelayThread(100000);
    }
}

static Texture *tex_load(const char *path, int cache);
Texture *res_texture(const char *path) {
    for (int i = 0; i < tex_count; i++)
        if (strcmp(tex_cache[i].path, path) == 0) return tex_cache[i].t;
    return tex_load(path, 1);
}
Texture *res_texture_cached_only(const char *path) {          /* NULL unless already loaded: never touches the Memory Stick */
    for (int i = 0; i < tex_count; i++) if (strcmp(tex_cache[i].path, path) == 0) return tex_cache[i].t;
    return NULL;
}
Texture *res_texture_uncached(const char *path) { return tex_load(path, 0); }   /* caller frees it with res_texture_free */
void res_texture_free(Texture *t) { if (t) { free(t->blob); free(t); } }
static Texture *tex_load(const char *path, int cache) {
    int size = 0;
    unsigned char *b = res_load_file(path, &size);
    if (!b || size < 16 || memcmp(b, "PTEX", 4) != 0 || 16 + *(unsigned short *)(b + 14) * 4 >= size) { free(b); return NULL; }   /* no pixels after the palette: cut short */
    Texture *t = calloc(1, sizeof *t);
    t->w = *(unsigned short *)(b + 4);  t->h = *(unsigned short *)(b + 6);
    t->sw = *(unsigned short *)(b + 8); t->sh = *(unsigned short *)(b + 10);
    t->fmt = b[12]; t->swz = b[13] & 1; t->clamp = (b[13] & 4) != 0; t->ncl = *(unsigned short *)(b + 14);
    t->clut = (unsigned int *)(b + 16);
    t->data = b + 16 + t->ncl * 4;
    if ((b[13] & 2) && t->fmt == 8) {                         /* mip chain: halve until 16 wide / 8 tall, at most 4 extra levels */
        int lw = t->w, lh = t->h;
        while (t->nmip < 4 && lw / 2 >= 16 && lh / 2 >= 8) { lw /= 2; lh /= 2; t->nmip++; }
    }
    t->blob = b; t->ok = 1;
    sceKernelDcacheWritebackRange(b, size);
    if (cache && tex_count < MAX_TEX) {
        strncpy(tex_cache[tex_count].path, path, 63);
        tex_cache[tex_count++].t = t;
    }
    return t;
}

/* Pack a loaded mesh into the 16-bit vertex formats (PVert / PLVert): 16 + 10 bytes a vertex instead of 24 + 24, so less RAM
 * and less vertex data for the GE to fetch. Kept as floats if any position is off the +-256 grid. */
int res_no_pack;
static void mesh_pack(Mesh *m) {
    if (res_no_pack) return;
    const Vertex *v = m->verts, *l = m->lmverts; unsigned n = m->nvert;
    for (unsigned i = 0; i < n; i++)
        if (fabsf(v[i].x) >= 255.9f || fabsf(v[i].y) >= 255.9f || fabsf(v[i].z) >= 255.9f) return;
    float lo[2][2] = { { 1e30f, 1e30f }, { 1e30f, 1e30f } }, hi[2][2] = { { -1e30f, -1e30f }, { -1e30f, -1e30f } };
    for (unsigned i = 0; i < n; i++) for (int s = 0; s < (l ? 2 : 1); s++) {
        const Vertex *p = s ? &l[i] : &v[i];
        if (p->u < lo[s][0]) lo[s][0] = p->u; if (p->u > hi[s][0]) hi[s][0] = p->u;
        if (p->v < lo[s][1]) lo[s][1] = p->v; if (p->v > hi[s][1]) hi[s][1] = p->v;
    }
    float k[2][4];
    for (int s = 0; s < 2; s++) for (int a = 0; a < 2; a++) {
        float r = (hi[s][a] - lo[s][a]) * 0.5f; if (!(r > 1e-6f)) r = 1.0f;
        k[s][a] = r * (65536.0f / 65535.0f); k[s][2 + a] = lo[s][a] < 1e29f ? lo[s][a] : 0.0f;
    }
    size_t sub_b = m->nsub * sizeof(Submesh), idx_b = (m->nidx * 2 + 15) & ~(size_t)15;
    size_t pv_b = n * sizeof(PVert), plv_b = l ? (n * sizeof(PLVert) + 15) & ~(size_t)15 : 0;
    unsigned char *nb = memalign(16, idx_b + pv_b + plv_b + sub_b);
    if (!nb) return;
    unsigned short *idx = (unsigned short *)nb; PVert *pv = (PVert *)(nb + idx_b); PLVert *plv = l ? (PLVert *)(nb + idx_b + pv_b) : NULL;
    Submesh *subs = (Submesh *)(nb + idx_b + pv_b + plv_b);
    memcpy(idx, m->idx, m->nidx * 2); memcpy(subs, m->subs, sub_b);
    #define PK_POS(f) ((short)(lrintf((f) * (32768.0f / PV_SCALE))))
    #define PK_UV(f, lo_, k_) ({ float q_ = ((f) - (lo_)) / (k_) * 32768.0f; q_ < 0 ? 0 : q_ > 65535.0f ? 65535 : (unsigned short)lrintf(q_); })
    for (unsigned i = 0; i < n; i++) {
        pv[i].u = PK_UV(v[i].u, k[0][2], k[0][0]); pv[i].v = PK_UV(v[i].v, k[0][3], k[0][1]);
        pv[i].color = v[i].color; pv[i].x = PK_POS(v[i].x); pv[i].y = PK_POS(v[i].y); pv[i].z = PK_POS(v[i].z); pv[i].pad = 0;
        if (plv) { plv[i].u = PK_UV(l[i].u, k[1][2], k[1][0]); plv[i].v = PK_UV(l[i].v, k[1][3], k[1][1]); plv[i].x = pv[i].x; plv[i].y = pv[i].y; plv[i].z = pv[i].z; }
    }
    #undef PK_POS
    #undef PK_UV
    memcpy(m->uvk, k[0], sizeof m->uvk); memcpy(m->lmk, k[1], sizeof m->lmk);
    free(m->blob);
    m->blob = nb; m->subs = subs; m->idx = idx; m->pv = pv; m->plv = plv; m->verts = NULL; m->lmverts = NULL;
}

/* PMSH v3 (pipeline/pmsh_pack.py): the packed vertices on disk, bit-identical to what mesh_pack builds, used in place. */
static Mesh *mesh_v3(unsigned char *b, int size) {
    Mesh *m = calloc(1, sizeof *m);
    m->nsub = *(unsigned short *)(b + 6);
    m->nvert = *(unsigned int *)(b + 8);
    m->nidx = *(unsigned int *)(b + 12);
    if (m->nvert > (unsigned)size || m->nidx > (unsigned)size) { free(m); return NULL; }   /* damaged: the sums below could wrap */
    memcpy(m->bmin, b + 16, 12); memcpy(m->bmax, b + 28, 12);
    unsigned int flags = *(unsigned int *)(b + 40);
    memcpy(m->uvk, b + 44, 16); memcpy(m->lmk, b + 60, 16);
    size_t o = 76;
    m->subs = (Submesh *)(b + o); o += m->nsub * sizeof(Submesh); o = (o + 15) & ~(size_t)15;
    m->idx = (unsigned short *)(b + o); o += m->nidx * 2; o = (o + 15) & ~(size_t)15;
    m->pv = (PVert *)(b + o); o += m->nvert * sizeof(PVert);
    if (flags & 1) { m->plv = (PLVert *)(b + o); o += m->nvert * sizeof(PLVert); }
    if (o > (size_t)size) { free(m); return NULL; }
    m->blob = b;
    return m;
}
static Mesh *mesh_load(const char *path, const char *texdir, int reg) {
    int size = 0;
    unsigned char *b = res_load_file(path, &size);
    if (!b || size < 40 || memcmp(b, "PMSH", 4) != 0) { free(b); return NULL; }
    if (*(unsigned short *)(b + 4) >= 3) {
        Mesh *m = size >= 76 ? mesh_v3(b, size) : NULL;
        if (!m) { free(b); return NULL; }
        m->tex = calloc(m->nsub, sizeof(Texture *));
        m->lit = calloc(m->nsub, 1);
        for (int i = 0; i < m->nsub; i++) {
            m->lit[i] = m->plv && !strncmp(m->subs[i].tex, "Temple_Run_", 11);
            if (!m->subs[i].tex[0] || !texdir) continue;
            char tp[96];
            snprintf(tp, sizeof tp, "%s/%.31s.ptex", texdir, m->subs[i].tex);
            m->tex[i] = res_texture(tp);
        }
        m->ok = 1;
        sceKernelDcacheWritebackRange(b, size);
        if (reg && mesh_count < 64) meshes[mesh_count++] = m;
        return m;
    }
    unsigned int nv = *(unsigned int *)(b + 8), ni = *(unsigned int *)(b + 12);
    if (nv > (unsigned)size || ni > (unsigned)size ||
        40 + *(unsigned short *)(b + 6) * sizeof(Submesh) + nv * sizeof(Vertex) + ni * 2 > (size_t)size) { free(b); return NULL; }   /* cut short */
    Mesh *m = calloc(1, sizeof *m);
    m->nsub = *(unsigned short *)(b + 6);
    m->nvert = nv;
    m->nidx = ni;
    memcpy(m->bmin, b + 16, 12); memcpy(m->bmax, b + 28, 12);
    m->subs = (Submesh *)(b + 40);
    m->verts = (Vertex *)(b + 40 + m->nsub * sizeof(Submesh));
    m->idx = (unsigned short *)(m->verts + m->nvert);
    m->tex = calloc(m->nsub, sizeof(Texture *));
    m->lit = calloc(m->nsub, 1);
    if (*(unsigned short *)(b + 4) >= 2) {                    /* v2: lightmap-UV vertex copy after the indices, 4-byte aligned */
        size_t off = 40 + m->nsub * sizeof(Submesh) + m->nvert * sizeof(Vertex) + m->nidx * 2;
        off = (off + 3) & ~(size_t)3;
        if (off + m->nvert * sizeof(Vertex) <= (size_t)size) m->lmverts = (Vertex *)(b + off);
    }
    for (int i = 0; i < m->nsub; i++) {
        m->lit[i] = m->lmverts && !strncmp(m->subs[i].tex, "Temple_Run_", 11);   /* the two temple atlases and their _qN quarters */
        if (!m->subs[i].tex[0] || !texdir) continue;
        char tp[96];
        snprintf(tp, sizeof tp, "%s/%.31s.ptex", texdir, m->subs[i].tex);
        m->tex[i] = res_texture(tp);
    }
    m->blob = b; m->ok = 1;
    mesh_pack(m);
    if (m->pv) sceKernelDcacheWritebackRange(m->blob, (unsigned char *)(m->subs + m->nsub) - (unsigned char *)m->blob);
    else sceKernelDcacheWritebackRange(b, size);
    if (reg && mesh_count < 64) meshes[mesh_count++] = m;
    return m;
}
Mesh *res_mesh(const char *path, const char *texdir) { return mesh_load(path, texdir, 1); }
static void mesh_drop(Mesh *m) { if (m) { free(m->tex); free(m->lit); free(m->blob); free(m); } }
/* Test: a v3 file against its v2 source packed at load. 0 identical, else a bit mask of what differs (-1: a load failed). */
int res_mesh_compare(const char *v3path, const char *v2path) {
    Mesh *a = mesh_load(v3path, NULL, 0), *b = mesh_load(v2path, NULL, 0);
    int r = 0;
    if (!a || !b || !a->pv || !b->pv) r = -1;
    else {
        if (a->nsub != b->nsub || a->nvert != b->nvert || a->nidx != b->nidx) r |= 1;
        else {
            if (memcmp(a->bmin, b->bmin, 12) || memcmp(a->bmax, b->bmax, 12)) r |= 2;
            if (memcmp(a->subs, b->subs, a->nsub * sizeof(Submesh))) r |= 4;
            if (memcmp(a->idx, b->idx, a->nidx * 2)) r |= 8;
            if (memcmp(a->uvk, b->uvk, 16)) r |= 16;
            if (memcmp(a->pv, b->pv, a->nvert * sizeof(PVert))) r |= 32;
            if (!a->plv != !b->plv) r |= 64;
            else if (a->plv) { if (memcmp(a->lmk, b->lmk, 16)) r |= 128; if (memcmp(a->plv, b->plv, a->nvert * sizeof(PLVert))) r |= 256; }
            for (int i = 0; i < a->nsub; i++) if (a->lit[i] != b->lit[i]) r |= 512;
        }
    }
    mesh_drop(a); mesh_drop(b);
    return r;
}

void res_free_all(void) {
    for (int i = 0; i < tex_count; i++) { free(tex_cache[i].t->blob); free(tex_cache[i].t); }
    for (int i = 0; i < mesh_count; i++) { free(meshes[i]->tex); free(meshes[i]->lit); free(meshes[i]->blob); free(meshes[i]); }
    tex_count = mesh_count = 0;
}
