/* World effect sprites (shadow, dust, boost, magnet, pickup, wings) from fx.ptex + fx.pfx (pipeline/fx2psp.py). */
#include "engine.h"
#include <pspgu.h>
#include <pspgum.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define MAX_FX 96
typedef struct { char name[24]; unsigned short x, y, w, h, sw, sh, ox, oy; } FxFrame;
#define NBANK 2                                            /* bank 0 = fx.ptex, bank 1 = pk.ptex (power-up pickup sprites); frame id = bank * 1000 + index */
static Texture *btex[NBANK]; static FxFrame bfr[NBANK][MAX_FX]; static int bnfr[NBANK], baw[NBANK], bah[NBANK];
typedef struct { float u, v; unsigned int c; float x, y, z; } FxVert;
static unsigned short rd16(const unsigned char *p) { return (unsigned short)(p[0] | (p[1] << 8)); }

int fx_init_bank(const char *dir, const char *base, int bank) {
    char path[96]; int size = 0;
    Texture *tex; FxFrame *fr = bfr[bank]; int nfr;
    snprintf(path, sizeof path, "%s/%s.ptex", dir, base); tex = res_texture(path);
    snprintf(path, sizeof path, "%s/%s.pfx", dir, base);
    unsigned char *b = res_load_file(path, &size);
    if (!tex || !tex->ok || !b || size < 10 || memcmp(b, "PFXT", 4)) { free(b); btex[bank] = NULL; return 0; }
    nfr = rd16(b + 4); baw[bank] = rd16(b + 6); bah[bank] = rd16(b + 8); if (nfr > MAX_FX) nfr = MAX_FX; if (nfr > (size - 10) / 40) nfr = (size - 10) / 40;   /* cut-short table */
    btex[bank] = tex; bnfr[bank] = nfr;
    const unsigned char *p = b + 10;
    for (int i = 0; i < nfr; i++, p += 40) {
        memcpy(fr[i].name, p, 24); fr[i].name[23] = 0;
        fr[i].x = rd16(p + 24); fr[i].y = rd16(p + 26); fr[i].w = rd16(p + 28); fr[i].h = rd16(p + 30);
        fr[i].sw = rd16(p + 32); fr[i].sh = rd16(p + 34); fr[i].ox = rd16(p + 36); fr[i].oy = rd16(p + 38);
    }
    free(b);
    return 1;
}
int fx_init(const char *dir) { fx_init_bank(dir, "pk", 1); return fx_init_bank(dir, "fx", 0); }
float fx_tilt; int fx_fixed;
static ScePspFVector3 eye; static int have_eye;
void fx_set_eye(const ScePspFVector3 *e) { eye = *e; have_eye = 1; }
int fx_ready(void) { return btex[0] != NULL; }
int fx_find(const char *name) {
    for (int b = 0; b < NBANK; b++) for (int i = 0; i < bnfr[b]; i++) if (btex[b] && !strcmp(bfr[b][i].name, name)) return b * 1000 + i;
    return -1;
}

/* One quad of frame f, centred (in its source rectangle) on pos; k = world units per original 2x pixel (kx, ky may differ).
 * flat = 0: stands up facing along yaw (a billboard for a camera behind the runner); flat = 1: lies on the ground, image top toward +yaw forward. */
void fx_draw(int f, const ScePspFVector3 *pos, float yaw, float kx, float ky, int flat, unsigned int color) {
    int bank = f / 1000; f %= 1000;
    if (bank < 0 || bank >= NBANK || f < 0) return;
    Texture *tex = btex[bank]; int nfr = bnfr[bank], aw = baw[bank], ah = bah[bank];
    if (!tex || f >= nfr) return;
    const FxFrame *a = &bfr[bank][f];
    float tw = a->w * 2.0f, th = a->h * 2.0f;                 /* trimmed size in original px */
    float l = (a->ox - a->sw * 0.5f) * kx, r = (a->ox + tw - a->sw * 0.5f) * kx;
    float t = (a->sh * 0.5f - a->oy) * ky, bt = (a->sh * 0.5f - a->oy - th) * ky;
    float u0 = (float)a->x / aw, u1 = (float)(a->x + a->w) / aw, v0 = (float)a->y / ah, v1 = (float)(a->y + a->h) / ah;
    FxVert *v = sceGuGetMemory(4 * sizeof(FxVert));
    if (flat) {
        v[0] = (FxVert){ u0, v0, color, l, 0, t };  v[1] = (FxVert){ u1, v0, color, r, 0, t };
        v[2] = (FxVert){ u0, v1, color, l, 0, bt }; v[3] = (FxVert){ u1, v1, color, r, 0, bt };
    } else {
        v[0] = (FxVert){ u0, v0, color, l, t, 0 };  v[1] = (FxVert){ u1, v0, color, r, t, 0 };
        v[2] = (FxVert){ u0, v1, color, l, bt, 0 }; v[3] = (FxVert){ u1, v1, color, r, bt, 0 };
    }
    sceGumMatrixMode(GU_MODEL); sceGumLoadIdentity(); sceGumTranslate(pos);
    if (!flat && have_eye && !fx_fixed) {                     /* FaceCamera: transform.LookAt(camera, camera.up) */
        float bx = eye.x - pos->x, by = eye.y - pos->y, bz = eye.z - pos->z, bl = sqrtf(bx * bx + by * by + bz * bz);
        if (bl > 0.001f) {
            bx /= bl; by /= bl; bz /= bl;
            float rx = by * 0.0f - bz * 1.0f, ry = bz * 0.0f - bx * 0.0f, rz = bx * 1.0f - by * 0.0f;   /* up(0,1,0) x back */
            float rl = sqrtf(rx * rx + ry * ry + rz * rz);
            if (rl > 0.0001f) {
                rx /= rl; ry /= rl; rz /= rl;
                ScePspFMatrix4 m; memset(&m, 0, sizeof m);
                m.x.x = rx; m.x.y = ry; m.x.z = rz;
                /* up = right x back. The world is x-mirrored (to_eng), so right = back x (0,1,0) is the on-screen right and the
                 * basis is a mirror like the world; back x right pointed down and drew every camera-facing sprite upside down */
                m.y.x = ry * bz - rz * by; m.y.y = rz * bx - rx * bz; m.y.z = rx * by - ry * bx;
                m.z.x = bx; m.z.y = by; m.z.z = bz; m.w.w = 1.0f;
                sceGumMultMatrix(&m);
            }
        }
    } else {
        if (yaw != 0.0f) sceGumRotateY(yaw);
        if (flat && fx_tilt != 0.0f) sceGumRotateX(fx_tilt);   /* ramped safety nets */
    }
    gfx_bind_texture(tex);
    sceGuDepthMask(GU_TRUE);
    sceGumDrawArray(GU_TRIANGLE_STRIP, GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_3D, 4, NULL, v);
    sceGuDepthMask(GU_FALSE);
}
