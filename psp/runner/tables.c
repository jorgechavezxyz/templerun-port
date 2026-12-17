/* Game tables (death screens, objectives, path regions) loaded at start-up from data/tables.bin, written by
 * pipeline/tables2bin.py from the APKs. Keeping them out of the EBOOT lets one prebuilt EBOOT serve every build.
 *
 * tables.bin (little endian, may be zlib-packed by zpack): char[4] "PTBL", u32 version (1), then three sections:
 *   deaths:  u32 n; n x { str type; i32 character; str image; u32 ncap; ncap x str }
 *   path:    u32 n; n x { str name; u32 nreg; nreg x { u32 npts; f32 pts[2*npts]; f32 height; u8 obst, jump, slide, kill } }
 *   objdefs: u32 n; n x { str id; str name; str pre; str post; i32 hidden }
 * str = u16 length + bytes (no terminator). Everything is copied into one heap block that lives for the whole run. */
#include <stdlib.h>
#include <string.h>
#include "../engine/engine.h"
#include "deathdata.h"
#include "pathdata.h"
#include "objdata.h"

const DeathEntry *death_entries; int death_entry_count;
const PathPiece *path_pieces; int path_piece_count;
const ObjDef *obj_defs;

static const unsigned char *rp, *rend; static int rbad;
static unsigned int ru32(void) { if (rp + 4 > rend) { rbad = 1; return 0; } unsigned int v = rp[0] | rp[1] << 8 | rp[2] << 16 | (unsigned)rp[3] << 24; rp += 4; return v; }
static unsigned int ru16(void) { if (rp + 2 > rend) { rbad = 1; return 0; } unsigned int v = rp[0] | rp[1] << 8; rp += 2; return v; }
static unsigned int ru8(void) { if (rp + 1 > rend) { rbad = 1; return 0; } return *rp++; }
static float rf32(void) { unsigned int u = ru32(); float f; memcpy(&f, &u, 4); return f; }
static const char *rstr(void) {
    unsigned int n = ru16(); if (rbad || rp + n > rend) { rbad = 1; return ""; }
    char *s = malloc(n + 1); if (!s) { rbad = 1; return ""; }
    memcpy(s, rp, n); s[n] = 0; rp += n; return s;
}

int tables_load(const char *path) {
    int size = 0; unsigned char *buf = res_load_file(path, &size);
    if (!buf) return -1;
    rp = buf; rend = buf + size; rbad = 0;
    if (size < 8 || memcmp(buf, "PTBL", 4)) { free(buf); return -2; }
    rp += 4; if (ru32() != 1) { free(buf); return -3; }

    unsigned int nd = ru32(); DeathEntry *de = calloc(nd ? nd : 1, sizeof *de);
    for (unsigned int i = 0; i < nd && !rbad && de; i++) {
        de[i].type = rstr(); de[i].character = (int)ru32(); de[i].image = rstr(); de[i].ncap = (int)ru32();
        const char **caps = calloc(de[i].ncap ? de[i].ncap : 1, sizeof *caps); if (!caps) { rbad = 1; break; }
        for (int k = 0; k < de[i].ncap; k++) caps[k] = rstr();
        de[i].caps = caps;
    }
    unsigned int np = ru32(); PathPiece *pp = calloc(np ? np : 1, sizeof *pp);
    for (unsigned int i = 0; i < np && !rbad && pp; i++) {
        pp[i].name = rstr(); pp[i].nreg = (int)ru32();
        PathRegion *rg = calloc(pp[i].nreg ? pp[i].nreg : 1, sizeof *rg); if (!rg) { rbad = 1; break; }
        for (int r = 0; r < pp[i].nreg && !rbad; r++) {
            rg[r].n = (int)ru32();
            float *pts = malloc(sizeof(float) * 2 * (rg[r].n ? rg[r].n : 1)); if (!pts) { rbad = 1; break; }
            for (int k = 0; k < 2 * rg[r].n; k++) pts[k] = rf32();
            rg[r].pts = pts; rg[r].height = rf32();
            rg[r].obst = ru8(); rg[r].jump = ru8(); rg[r].slide = ru8(); rg[r].kill = ru8();
        }
        pp[i].reg = rg;
    }
    unsigned int no = ru32(); ObjDef *od = calloc(no ? no : 1, sizeof *od);
    for (unsigned int i = 0; i < no && !rbad && od; i++) {
        od[i].id = rstr(); od[i].name = rstr(); od[i].pre = rstr(); od[i].post = rstr(); od[i].hidden = (int)ru32();
    }
    free(buf);
    if (rbad || !de || !pp || !od) return -4;
    if (no != OBJ_COUNT) return -5;                           /* the save layout depends on the objective count */
    death_entries = de; death_entry_count = (int)nd;
    path_pieces = pp; path_piece_count = (int)np;
    obj_defs = od;
    return 0;
}
