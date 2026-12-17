/* runner: faithful port of the original Temple Run 1.0.8 gameplay logic (Temple level only).
 * Logic runs in the original's Unity coordinates (x east, z north, heading 0 = north = +z) and is mirrored
 * at render time (engine x = -unity x, engine yaw = -unity yaw), because the converted meshes are x-mirrored.
 * Ported from the decompiled scripts: PathElement (path graph, piece rules, coins), GameController
 * (pacing, turning, ground and obstacle tests, enemies, scoring), CharacterPlayer (physics, jump, slide,
 * stumble, kill), GameCamera (chase camera), GameInput (input buffering, lean).
 * Controls: nub = lean, L/LEFT = turn left, R/RIGHT = turn right, X/UP = jump, SQUARE/DOWN = slide, CIRCLE = angel wings,
 *           START = pause. Start of a run (25-100 m): TRIANGLE = Head Start, SELECT = Mega Head Start, CIRCLE = Perma-Wings.
 *           Death card: X = run again, CIRCLE = main menu. */
#include <pspkernel.h>
#include <pspctrl.h>
#include <stdio.h>
#include <malloc.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <stdint.h>
#include <stddef.h>
#include <psputility.h>
#include <pspdisplay.h>
#include <zlib.h>
#include "../engine/engine.h"
#include "pathdata.h"
#include "deathdata.h"
#include "objdata.h"

/* Bot-run debug readout (positions, gap counters, last death). Keep 0 for release builds. */
#ifndef DEBUG_HUD
/* TEST_HOOKS 1: the bot modes and test files (auto.txt, statsview.txt, wings.txt) are read at start.
 * Set 0 for a release build: those files are then ignored and the bot code is compiled out of play. */
#ifndef TEST_HOOKS
#define TEST_HOOKS 1
#endif
#define DEBUG_HUD 0
#endif

PSP_MODULE_INFO("runner", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);
PSP_HEAP_SIZE_KB(-2048);                                   /* leave 2 MB for the system (save utility, threads, file buffers) */

/* ------------------------------------------------------------------ path graph (PathElement.cs) */
enum { N_ = 1, E_ = 2, S_ = 3, W_ = 4 };                      /* PathDirection */
enum { PT_NONE, PT_SVERT, PT_SHORZ, PT_TA, PT_TB, PT_TC, PT_TD, PT_TLEFT, PT_TRIGHT, PT_TUP, PT_TDOWN,
       PT_HOLEV, PT_HOLELAV, PT_HOLELBV, PT_HOLEH, PT_HOLELAH, PT_HOLELBH,
       PT_NSV, PT_NSH, PT_NLLV, PT_NLLAV, PT_NLLBV, PT_NLRV, PT_NLRAV, PT_NLRBV,
       PT_NLUH, PT_NLUAH, PT_NLUBH, PT_NLDH, PT_NLDAH, PT_NLDBH, PT_FLAMEH, PT_FLAMEV,
       PT_STEPAH, PT_STEPBH, PT_STEPAV, PT_STEPBV, PT_TEMPLE, PT_MAX };
enum { OB_NONE, OB_HOLE, OB_NARROW, OB_STUMBLE, OB_JUMP, OB_SLIDE, OB_FLAME, OB_LEVEL };
enum { CR_NONE, CR_CENTER, CR_LEFT, CR_RIGHT };

#define B(x) (1ULL << (x))
#define MAXNODES 200
#define PATH_AHEAD 13      /* AddRandomPath depth while running: the original's 10 reached ~300 units, short of the port's fog end (450),                               so the path's unbuilt end could show in the distance; 13 keeps it in full fog */
#define NCOIN 5

typedef struct Node {
    int used, type, piece, obst, has_obst, has_coins;
    float x, z;
    struct Node *nb[5];
    int s_turn, s_obst, b2b, s_coin, coin_run, coin_start, coin_end, coin_air;
    float lx[NCOIN], ly[NCOIN], lz[NCOIN], cv[NCOIN][3]; unsigned char taken[NCOIN], cm[NCOIN], mag[NCOIN];   /* cv/mag: a coin pulled by the magnet (BonusItem.isMagnetized + velocity) */
    int bonus, bonus_taken, sp_bonus; float by;               /* power-up pickup (PathElement.AddBonusItems); by = its world height */
    int cleared;                                              /* flame tower removed by invincibility */
    int tut_end;                                              /* last piece of a tutorial section (PathElement.IsTutorialEnd) */
    int net, net_dir; float net_y, net_tilt;                  /* safety net under this piece (PathElement.AddSafteyNet) */
    int behind;                                               /* the old root kept behind the runner after a prune */
    int tut_obst;                                             /* PathElement.IsTutorialObstacle: hint arrows not shown yet */
    int level, cap, cap_dir;                                           /* PathLevel (LV_*), step-cap piece joining two levels */
} Node;

enum { BON_NONE, BON_COIN, BON_INVINC, BON_MAGNET, BON_BOOST };

enum { LV_TEMPLE, LV_PLANK, LV_CLIFF };
static float lvl_need_test;                                   /* test hook: lvl.txt shortens the level-change distance */
static int path_level;                                        /* PathElement.sPathLevel: level new pieces are generated on */
static float lvl_h(int l) { return l == LV_PLANK ? -15.0f : l == LV_CLIFF ? 15.0f : 0.0f; }   /* GetPathHeight */
static Node nodes[MAXNODES];
static Node *root; static int root_origin;

static struct {                                              /* PathElement statics, set by GameStart/HandlePacing */
    int allow_variations, allow_turns, allow_holes, allow_narrows, allow_flames, allow_stumble, allow_jump, allow_slide;
    int allow_turn_after_obst, allow_side_paths, allow_coins, allow_center, allow_side, allow_jump_coins, allow_slant;
    int allow_double, allow_triple, fast_turn;
    int min_turn, min_obst, max_b2b, min_coin_run, max_coin_run;
    float double_obst;
} S;

static unsigned int rng = 1;
static unsigned int rnd(void) { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }
static int range(int lo, int hi) { return lo + (int)(rnd() % (unsigned)(hi - lo)); }   /* Random.Range(int) */
static int half(void) { return range(0, 2) == 0; }

static int is_vert(int t) { return t == PT_SVERT || (t >= PT_HOLEV && t <= PT_HOLELBV) || t == PT_NSV || (t >= PT_NLLV && t <= PT_NLRBV) || t == PT_FLAMEV || t == PT_STEPAV || t == PT_STEPBV || t == PT_TEMPLE; }
static int is_horz(int t) { return t == PT_SHORZ || (t >= PT_HOLEH && t <= PT_HOLELBH) || t == PT_NSH || (t >= PT_NLUH && t <= PT_NLDBH) || t == PT_FLAMEH || t == PT_STEPAH || t == PT_STEPBH; }
static int is_turn_t(int t) { return t >= PT_TA && t <= PT_TDOWN; }
static int is_hole_t(int t) { return t >= PT_HOLEV && t <= PT_HOLELBH; }
static int is_narrow_t(int t) { return t >= PT_NSV && t <= PT_NLDBH; }
static int is_obst_t(int t) { return is_hole_t(t) || is_narrow_t(t) || t == PT_FLAMEH || t == PT_FLAMEV || (t >= PT_STEPAH && t <= PT_STEPBV); }
static int opposite(int d) { return d == N_ ? S_ : d == S_ ? N_ : d == E_ ? W_ : d == W_ ? E_ : 0; }
static const int DX[5] = { 0, 0, 1, 0, -1 }, DZ[5] = { 0, 1, 0, -1, 0 };
static const int FX[4] = { 0, 1, 0, -1 }, FZ[4] = { 1, 0, -1, 0 };      /* forward by heading 0..3 (N,E,S,W) */

static int can_extend(const Node *n, int d) {
    int t = n->type;
    if (n->tut_end) return 0;                                 /* the tutorial track stops here until the next section is added */
    if (is_vert(t)) return d == N_ || d == S_;
    if (is_horz(t)) return d == E_ || d == W_;
    switch (t) {
    case PT_TA: return d == W_ || d == S_;
    case PT_TB: return d == E_ || d == S_;
    case PT_TC: return d == W_ || d == N_;
    case PT_TD: return d == E_ || d == N_;
    case PT_TRIGHT: return d == N_ || d == E_ || d == S_;
    case PT_TLEFT: return d == N_ || d == S_ || d == W_;
    case PT_TUP: return d == N_ || d == E_ || d == W_;
    case PT_TDOWN: return d == E_ || d == S_ || d == W_;
    }
    return 0;
}

/* WillPieceTypeConnectOnSide */
static int will_connect(int pt, int type, int d) {
    unsigned long long gen = 0, only = 0; int special = 0;
    switch (d) {
    case N_:
        if (pt == PT_NLLAV || pt == PT_NLLV) { special = 1; only = B(PT_NLLV) | B(PT_NLLBV); }
        else if (pt == PT_NLLBV) { special = 1; only = B(PT_SVERT); }
        else if (pt == PT_NLRAV || pt == PT_NLRV) { special = 1; only = B(PT_NLRV) | B(PT_NLRBV); }
        else if (pt == PT_NLRBV) { special = 1; only = B(PT_SVERT); }
        else if (pt == PT_NSV) { special = 1; only = B(PT_SVERT); }
        else if (pt == PT_HOLELAV) { special = 1; only = B(PT_SVERT) | B(PT_HOLELBV); }
        gen = B(PT_SVERT) | B(PT_TA) | B(PT_TB) | B(PT_TRIGHT) | B(PT_TLEFT) | B(PT_TDOWN) | B(PT_HOLEV) | B(PT_HOLELAV) | B(PT_NSV) | B(PT_NLLAV) | B(PT_NLRAV) | B(PT_FLAMEV) | B(PT_STEPAV) | B(PT_STEPBV) | B(PT_TEMPLE);
        break;
    case E_:
        if (pt == PT_NLUAH || pt == PT_NLUH) { special = 1; only = B(PT_NLUH) | B(PT_NLUBH); }
        else if (pt == PT_NLUBH) { special = 1; only = B(PT_SHORZ); }
        else if (pt == PT_NLDAH || pt == PT_NLDH) { special = 1; only = B(PT_NLDH) | B(PT_NLDBH); }
        else if (pt == PT_NLDBH) { special = 1; only = B(PT_SHORZ); }
        else if (pt == PT_HOLELAH) { special = 1; only = B(PT_SHORZ) | B(PT_HOLELBH); }
        else if (pt == PT_NSH) { special = 1; only = B(PT_SHORZ); }
        gen = B(PT_SHORZ) | B(PT_TA) | B(PT_TC) | B(PT_TLEFT) | B(PT_TUP) | B(PT_TDOWN) | B(PT_HOLEH) | B(PT_HOLELAH) | B(PT_NSH) | B(PT_NLUAH) | B(PT_NLDAH) | B(PT_FLAMEH) | B(PT_STEPAH) | B(PT_STEPBH);
        break;
    case S_:
        if (pt == PT_NLLBV || pt == PT_NLLV) { special = 1; only = B(PT_NLLV) | B(PT_NLLAV); }
        else if (pt == PT_NLLAV) { special = 1; only = B(PT_SVERT); }
        else if (pt == PT_NLRBV || pt == PT_NLRV) { special = 1; only = B(PT_NLRV) | B(PT_NLRAV); }
        else if (pt == PT_NLRAV) { special = 1; only = B(PT_SVERT); }
        else if (pt == PT_NSV) { special = 1; only = B(PT_SVERT); }
        else if (pt == PT_HOLELBV) { special = 1; only = B(PT_SVERT) | B(PT_HOLELAV); }
        gen = B(PT_SVERT) | B(PT_TC) | B(PT_TD) | B(PT_TRIGHT) | B(PT_TLEFT) | B(PT_TUP) | B(PT_HOLEV) | B(PT_HOLELBV) | B(PT_NSV) | B(PT_NLLBV) | B(PT_NLRBV) | B(PT_FLAMEV) | B(PT_STEPAV) | B(PT_STEPBV) | B(PT_TEMPLE);
        break;
    case W_:
        if (pt == PT_NLUBH || pt == PT_NLUH) { special = 1; only = B(PT_NLUH) | B(PT_NLUAH); }
        else if (pt == PT_NLUAH) { special = 1; only = B(PT_SHORZ); }
        else if (pt == PT_NLDBH || pt == PT_NLDH) { special = 1; only = B(PT_NLDH) | B(PT_NLDAH); }
        else if (pt == PT_NLDAH) { special = 1; only = B(PT_SHORZ); }
        else if (pt == PT_HOLELBH) { special = 1; only = B(PT_SHORZ) | B(PT_HOLELAH); }
        else if (pt == PT_NSH) { special = 1; only = B(PT_SHORZ); }
        gen = B(PT_SHORZ) | B(PT_TB) | B(PT_TD) | B(PT_TRIGHT) | B(PT_TUP) | B(PT_TDOWN) | B(PT_HOLEH) | B(PT_HOLELBH) | B(PT_NSH) | B(PT_NLUBH) | B(PT_NLDBH) | B(PT_FLAMEH) | B(PT_STEPAH) | B(PT_STEPBH);
        break;
    default: return 0;
    }
    return (int)(((special ? only : gen) >> type) & 1);
}

static int family(int t) {
    if (t >= PT_NLLV && t <= PT_NLLBV) return 1;
    if (t >= PT_NLRV && t <= PT_NLRBV) return 2;
    if (t >= PT_NLUH && t <= PT_NLUBH) return 3;
    if (t >= PT_NLDH && t <= PT_NLDBH) return 4;
    return 0;
}
static int a_certain(int cur, int parent) { int f = family(parent); return f && family(cur) == f; }

/* ---- piece / mesh bookkeeping ---- */
static Mesh *piece_mesh[128];                                  /* parallel to path_pieces, loaded on first use */
static unsigned char piece_tried[128];                         /* a load during play failed: don't hit the Memory Stick every frame */
static int find_piece(const char *name) {
    for (int i = 0; i < path_piece_count; i++) if (!strcmp(path_pieces[i].name, name)) return i;
    return 0;
}

static void set_piece_for_type(Node *n) {
    const char *nm = "templeStraightVert"; char tmp[48];
    switch (n->type) {
    case PT_SVERT: {
        if (range(0, 20) == 0 && S.allow_variations) { nm = "templeStraightTowerVert"; break; }
        int k = range(0, 10);
        if (k <= 5 || !S.allow_variations) nm = "templeStraightVert";
        else { snprintf(tmp, sizeof tmp, "templeStraightVert%d", k - 4); nm = tmp; }
        break; }
    case PT_SHORZ: {
        if (range(0, 20) == 0 && S.allow_variations) { nm = "templeStraightTowerHorz"; break; }
        int k = range(0, 10);
        if (k <= 5 || !S.allow_variations) nm = "templeStraightHorz";
        else { snprintf(tmp, sizeof tmp, "templeStraightHorz%d", k - 4); nm = tmp; }
        break; }
    case PT_TA: nm = "templeTurnA"; break;   case PT_TB: nm = "templeTurnB"; break;
    case PT_TC: nm = "templeTurnC"; break;   case PT_TD: nm = "templeTurnD"; break;
    case PT_TLEFT: nm = "templeTLeft"; break;   case PT_TRIGHT: nm = "templeTRight"; break;
    case PT_TUP: nm = "templeTUp"; break;       case PT_TDOWN: nm = "templeTDown"; break;
    case PT_HOLEV: nm = "templeStraightHoleVert"; break;  case PT_HOLELAV: nm = "templeStraightHoleLongAVert"; break;
    case PT_HOLELBV: nm = "templeStraightHoleLongBVert"; break;  case PT_HOLEH: nm = "templeStraightHoleHorz"; break;
    case PT_HOLELAH: nm = "templeStraightHoleLongAHorz"; break;  case PT_HOLELBH: nm = "templeStraightHoleLongBHorz"; break;
    case PT_NSV: nm = half() ? "templeStraightNarrowSmallRightVert" : "templeStraightNarrowSmallLeftVert"; break;
    case PT_NSH: nm = "templeStraightNarrowSmallDownHorz"; break;
    case PT_NLLV: nm = "templeStraightNarrowLongLeftVert"; break;   case PT_NLLAV: nm = "templeStraightNarrowLongLeftAVert"; break;
    case PT_NLLBV: nm = "templeStraightNarrowLongLeftBVert"; break; case PT_NLRV: nm = "templeStraightNarrowLongRightVert"; break;
    case PT_NLRAV: nm = "templeStraightNarrowLongRightAVert"; break; case PT_NLRBV: nm = "templeStraightNarrowLongRightBVert"; break;
    case PT_NLUH: nm = "templeStraightNarrowLongUpHorz"; break;     case PT_NLUAH: nm = "templeStraightNarrowLongUpAHorz"; break;
    case PT_NLUBH: nm = "templeStraightNarrowLongUpBHorz"; break;   case PT_NLDH: nm = "templeStraightNarrowLongDownHorz"; break;
    case PT_NLDAH: nm = "templeStraightNarrowLongDownAHorz"; break; case PT_NLDBH: nm = "templeStraightNarrowLongDownBHorz"; break;
    case PT_FLAMEH: nm = "templeStraightFlameTowerHighHorz"; break; case PT_FLAMEV: nm = "templeStraightFlameTowerHighVert"; break;
    case PT_TEMPLE: nm = "temple"; break;
    }
    if (n->level != LV_TEMPLE) {                              /* same piece types, other model set (GetPrefabName) */
        const char *pre = n->level == LV_PLANK ? "plank" : "cliff", *suf = NULL;
        switch (n->type) {
        case PT_SVERT: suf = "StraightVert"; break; case PT_SHORZ: suf = "StraightHorz"; break;
        case PT_TA: suf = "TurnA"; break; case PT_TB: suf = "TurnB"; break; case PT_TC: suf = "TurnC"; break; case PT_TD: suf = "TurnD"; break;
        case PT_TLEFT: suf = "TLeft"; break; case PT_TRIGHT: suf = "TRight"; break; case PT_TUP: suf = "TUp"; break; case PT_TDOWN: suf = "TDown"; break;
        }
        if (suf) { snprintf(tmp, sizeof tmp, "%s%s", pre, suf); nm = tmp; }
    }
    if (n->cap) {                                             /* cap: 1 = templeToPlankCap, 2 = cliffToTempleCap; A/B by travel direction */
        const char *pre = n->cap == 1 ? "templeToPlankCap" : "cliffToTempleCap";
        const char *ab = n->cap_dir == E_ ? "AHorz" : n->cap_dir == W_ ? "BHorz" : n->cap_dir == N_ ? "AVert" : "BVert";
        snprintf(tmp, sizeof tmp, "%s%s", pre, ab); nm = tmp;
    }
    n->piece = find_piece(nm);
}

static void setup_terrain(Node *n) {                          /* SetupTerrain: piece + implied obstacle */
    set_piece_for_type(n);
    n->has_obst = 0; n->obst = OB_NONE;
    if (is_obst_t(n->type) || is_turn_t(n->type)) n->tut_obst = 1;   /* SetupTerrain: IsTutorialObstacle */
    if (is_obst_t(n->type)) {
        n->has_obst = 1;
        n->obst = is_hole_t(n->type) ? OB_HOLE : is_narrow_t(n->type) ? OB_NARROW : (n->type == PT_FLAMEH || n->type == PT_FLAMEV) ? OB_FLAME : OB_LEVEL;
    }
}

static void add_obstacle(Node *n, int type) {                 /* AddObstacle: tree walls on plain straights */
    if (n->has_obst || type == OB_NONE || type == OB_HOLE || type == OB_NARROW || type == OB_LEVEL || type == OB_FLAME) return;
    if (n->type != PT_SVERT && n->type != PT_SHORZ) return;
    int v = n->type == PT_SVERT; const char *nm = "templeStraightVert";
    if (type == OB_STUMBLE) nm = v ? (half() ? "templeStraightTreeTripLeftVert" : "templeStraightTreeTripRightVert") : (half() ? "templeStraightTreeTripUpHorz" : "templeStraightTreeTripDownHorz");
    else if (type == OB_JUMP) nm = v ? (half() ? "templeStraightTreeJumpLeftVert" : "templeStraightTreeJumpRightVert") : (half() ? "templeStraightTreeJumpUpHorz" : "templeStraightTreeJumpDownHorz");
    else if (type == OB_SLIDE) nm = v ? "templeStraightTreeSlideVert" : "templeStraightTreeSlideHorz";
    n->piece = find_piece(nm); n->obst = type; n->has_obst = 1; n->tut_obst = 1;
}

static Node *alloc_node(int type) {
    for (int i = 0; i < MAXNODES; i++) if (!nodes[i].used) {
        Node *n = &nodes[i]; memset(n, 0, sizeof *n); n->used = 1; n->type = type; n->level = path_level; setup_terrain(n); return n;
    }
    return NULL;
}

static void set_path(Node *p, Node *c, int d) {
    p->nb[d] = c; c->nb[opposite(d)] = p; c->x = p->x + DX[d] * 60.0f; c->z = p->z + DZ[d] * 60.0f;
}

/* AddSafteyNet: a net under a piece with a hole / narrow / level change, or before a level change from a non-cliff piece;
 * ramped 14.4 degrees toward a higher or lower next piece. Only drawn while invincible. The last piece added wins. */
static int net_test;                                          /* test hook (net.txt): every piece gets a net */
static int inv_hook, inv_net_frames;                          /* test hook (inv.txt): always invincible, bot never jumps or slides */
static void add_net(Node *p, Node *c, int dir) {
    p->net = 0;
    int pl = p->obst == OB_HOLE || p->obst == OB_NARROW || p->obst == OB_LEVEL || p->cap;
    int cl = c->obst == OB_LEVEL || c->cap;
    if (!net_test && !pl && (!cl || p->level == LV_CLIFF)) return;
    float ph = lvl_h(p->level), ch = lvl_h(c->level);
    p->net = 1; p->net_dir = dir; p->net_y = ph - 1.0f; p->net_tilt = 0;
    if (ph < ch) { p->net_y = ph + 6.5f; p->net_tilt = -0.2513f; }
    else if (ph > ch) { p->net_y = ph - 8.5f; p->net_tilt = 0.2513f; }
    if (net_test) p->net_y += 3.0f;                             /* test: lift it above the track so it can be seen */
}

static int side_has_obst(const Node *n) {
    for (int d = 1; d <= 4; d++) if (n->nb[d] && n->nb[d]->has_obst) return 1;
    return 0;
}

/* AddCoins: five coins per run in the patterns of the original */
static int coin_dbl, coin_tri;                                /* PathElement.sAllowDoubleCoins / sAllowTripleCoins */
static void add_coins(Node *n, int dir, Node *par) {
    if (!par || n->has_coins || !S.allow_coins || par->coin_run >= S.max_coin_run || par->s_coin <= S.min_coin_run) return;
    if ((n->has_obst && n->obst != OB_SLIDE && n->obst != OB_NARROW && !S.allow_jump_coins) || n->obst == OB_LEVEL) return;
    if (n->type >= PT_TLEFT && n->type <= PT_TDOWN) return;
    float lx[5] = {0}, lz[5] = {0}, ly[5];
    if (is_vert(n->type)) { for (int i = 0; i < 5; i++) lz[i] = -25.0f + 12.5f * i; }
    else if (is_horz(n->type)) { for (int i = 0; i < 5; i++) lx[i] = 25.0f - 12.5f * i; }
    else if (n->type == PT_TA) { lz[0] = -25; lz[1] = -12.5f; lx[3] = -12.5f; lx[4] = -25; }
    else if (n->type == PT_TB) { lz[0] = -25; lz[1] = -12.5f; lx[3] = 12.5f; lx[4] = 25; }
    else if (n->type == PT_TC) { lz[0] = 25; lz[1] = 12.5f; lx[3] = -12.5f; lx[4] = -25; }
    else if (n->type == PT_TD) { lz[0] = 25; lz[1] = 12.5f; lx[3] = 12.5f; lx[4] = 25; }
    float ly0[5] = { 3, 3, 3, 3, 3 }; for (int i = 0; i < 5; i++) ly[i] = ly0[i];
    int air = 0;
    if (n->has_obst && n->obst != OB_SLIDE && n->obst != OB_NARROW && ((n->obst == OB_FLAME && range(0, 2) == 0 && S.allow_jump_coins) || n->obst != OB_FLAME)) {
        ly[0] = 18; ly[1] = 20; ly[2] = 20; ly[3] = 20; ly[4] = 18; air = 1;
    }
    int f[7] = { S.allow_center, S.allow_side, S.allow_side, S.allow_slant, S.allow_slant, S.allow_slant, S.allow_slant };
    if (n->obst == OB_NARROW) {
        int t = n->type;
        if (t == PT_NSH || t == PT_NSV) { f[1] = 0; f[2] = 0; }
        else if (t >= PT_NLUH && t <= PT_NLUBH) { if (dir == E_) f[2] = 0; else if (dir == W_) f[1] = 0; }
        else if (t >= PT_NLDH && t <= PT_NLDBH) { if (dir == E_) f[1] = 0; else if (dir == W_) f[2] = 0; }
        else if (t >= PT_NLLV && t <= PT_NLLBV) { if (dir == N_) f[2] = 0; else if (dir == S_) f[1] = 0; }
        else if (t >= PT_NLRV && t <= PT_NLRBV) { if (dir == N_) f[1] = 0; else if (dir == S_) f[2] = 0; }
        f[0] = f[3] = f[4] = f[5] = f[6] = 0;
    }
    if (par->coin_end == CR_LEFT) { f[0] = f[2] = f[4] = f[3] = f[5] = 0; }
    else if (par->coin_end == CR_CENTER) { f[1] = f[2] = f[4] = f[6] = 0; }
    else if (par->coin_end == CR_RIGHT) { f[0] = f[1] = f[6] = f[3] = f[5] = 0; }
    if (is_turn_t(n->type)) {
        if (par->coin_end != CR_CENTER) return;
        f[1] = f[2] = f[4] = f[3] = f[6] = f[5] = 0;
    }
    if (par->coin_air && !air) { ly[0] = 15; ly[1] = 11; ly[2] = 6; ly[3] = 1; ly[4] = 0; }
    int cand[7], nc = 0;
    for (int i = 0; i < 7; i++) if (f[i]) cand[nc++] = i;
    if (!nc) return;
    int pat = cand[range(0, nc)];
    static const float off[7][5] = { {0,0,0,0,0}, {7,7,7,7,7}, {-7,-7,-7,-7,-7}, {0,1.4f,2.8f,4.2f,6.6f},
                                     {-6.6f,-4.2f,-2.8f,-1.4f,0}, {0,-1.4f,-2.8f,-4.2f,-6.6f}, {6.6f,4.2f,2.8f,1.4f,0} };
    static const int cs[7] = { CR_CENTER, CR_LEFT, CR_RIGHT, CR_CENTER, CR_RIGHT, CR_CENTER, CR_LEFT };
    static const int ce[7] = { CR_CENTER, CR_LEFT, CR_RIGHT, CR_LEFT, CR_CENTER, CR_RIGHT, CR_CENTER };
    n->coin_start = cs[pat]; n->coin_end = ce[pat];
    float o[5]; for (int i = 0; i < 5; i++) o[i] = off[pat][i] * (n->level == LV_CLIFF ? 0.8f : 1.0f);   /* num3..num7; cliff paths are narrower */
    if (is_vert(n->type)) {
        if (dir == N_) for (int i = 0; i < 5; i++) { lx[i] = -o[i]; }
        else            for (int i = 0; i < 5; i++) { lx[i] = o[4 - i]; ly[i] = ly[i]; }
        if (dir == S_) { float t[5]; for (int i = 0; i < 5; i++) t[i] = ly[4 - i]; for (int i = 0; i < 5; i++) ly[i] = t[i]; }
    } else if (is_horz(n->type)) {
        if (dir == E_) { for (int i = 0; i < 5; i++) lz[i] = o[i]; { float t[5]; for (int i = 0; i < 5; i++) t[i] = ly[4 - i]; for (int i = 0; i < 5; i++) ly[i] = t[i]; } }
        else           for (int i = 0; i < 5; i++) lz[i] = -o[4 - i];
    }
    for (int i = 0; i < 5; i++) { n->lx[i] = lx[i]; n->ly[i] = ly[i]; n->lz[i] = lz[i]; n->taken[i] = 0; n->mag[i] = 0; n->cv[i][0] = n->cv[i][1] = n->cv[i][2] = 0; }
    { int a = 1, b = 1, c = 1;                                /* AddCoins: pickup types by Coin Value distance */
      if (coin_dbl && !coin_tri) { b = 2; } else if (coin_dbl && coin_tri) { a = 2; b = 3; } else if (!coin_dbl && coin_tri) { a = 3; b = 3; }
      for (int i = 0; i < 5; i++) n->cm[i] = i < 2 ? a : i < 4 ? b : c; }
    n->has_coins = 1; n->coin_air = air;
}

/* Store upgrade levels (RecordManager.GetPlayerLevelForUpgradeType): 0 = power-up not unlocked, 1..5 bought, 6 fully upgraded
 * and enabled, 7 = switched off by the player. Index: 0 Coin Magnet, 1 Invisibility, 2 Mega Coin, 3 Boost. */
static int store_lv[5];                                       /* [4] = Coin Value (max 5, no disable) */
static int store_util[3];                                     /* single-use stock: Head Start, Mega Head Start, Perma-Wings */
static int hs_test, hs_show;                                           /* test hook: hs.txt presses the intro buttons by itself */
static Texture *store_tex;                                    /* ui/store.ptex: 8 icons, 40 px cells (pipeline/store2psp.py) */
static int store_top;
static int char_owned = 1, char_active;                       /* bit mask of unlocked characters (0 = Guy Dangerous), the one playing */
static int in_store, store_sel, store_msg_t; static const char *store_msg;
static int lv_on(int i) { return store_lv[i] >= 1 && store_lv[i] <= 6; }
static int lv_idx(int l) { return (l < 1 ? 1 : l > 5 ? 5 : l) - 1; }
static float st_inv_dur(void)   { static const float d[5] = { 15, 17.5f, 20, 22.5f, 25 }; return d[lv_idx(store_lv[1])]; }
static float st_vac_dur(void)   { static const float d[5] = { 15, 20, 20, 25, 25 }; return d[lv_idx(store_lv[0])]; }
static int   st_vac_mult(void)  { static const int d[5] = { 1, 1, 2, 2, 3 }; return d[lv_idx(store_lv[0])]; }
static int   st_coin_bonus(void){ static const int d[5] = { 50, 75, 100, 125, 150 }; return d[lv_idx(store_lv[2])]; }
static float st_boost_d(void)   { static const float d[5] = { 250, 375, 500, 625, 750 }; return d[lv_idx(store_lv[3])]; }

/* AddBonusItems: once more than 50 spaces have passed without one, a piece gets a power-up with 50% chance.
 * A skipped roll resets the count (SkippedBonusItems), a placed one resets it too; otherwise it keeps counting.
 * All four are enabled (store level 1 values) since this port has no store progress yet.
 * bonus_min is lowered only by the bot test mode, so captures can reach a pickup. */
static int bonus_min = 50;
static int pk_hook, pk_cnt;                                   /* test hook (pkview.txt): put a pickup on every 4th plain straight, cycling through the four kinds */
static float since_power = 0.0f;                              /* CharacterPlayer.TimeSinceLastPowerup: no new power-up is placed within 15 s of the last one */
static void add_bonus(Node *n, Node *par) {
    n->bonus = 0; n->by = 0;
    if (!par) { n->sp_bonus = 0; return; }
#if TEST_HOOKS
    if (pk_hook && !is_turn_t(n->type) && !n->has_coins && n->obst == OB_NONE && par->s_turn > 2 && (++pk_cnt % 4) == 0) {
        n->bonus = BON_COIN + (pk_cnt / 4) % 4; n->by = lvl_h(n->level) + 20.0f; n->sp_bonus = 0; return;
    }
#endif
    int eligible = (since_power >= 15.0f || bonus_min < 50) && par->sp_bonus > bonus_min && !n->has_coins && !n->bonus &&
                   par->obst != OB_SLIDE && n->obst != OB_SLIDE && par->s_turn > 2 && !is_turn_t(n->type) && !(lvl_h(par->level) < lvl_h(n->level));
    if (!eligible) { n->sp_bonus = par->sp_bonus + 1; return; }
    static const int lvi[4] = { 2, 1, 0, 3 };                 /* BON_COIN..BON_BOOST -> store_lv index */
    int en[4], ne = 0;
    for (int t = 0; t < 4; t++) if (lv_on(lvi[t])) en[ne++] = BON_COIN + t;
    n->sp_bonus = 0;                                          /* placed or skipped: the count restarts */
    if (ne > 0 && rnd() % 2 == 0) {
        n->bonus = en[rnd() % ne];
        float h = lvl_h(n->level) + 20.0f;
        if (lvl_h(par->level) > lvl_h(n->level)) h = lvl_h(par->level) + 20.0f;
        if (n->obst == OB_FLAME) h += 5.0f;
        n->by = h;
    }
}

static void update_description(Node *n, const Node *par) {   /* UpdatePathDescription */
    if (!par) return;
    n->s_turn = is_turn_t(n->type) ? 0 : par->s_turn + 1;
    if (n->has_obst) {
        n->s_obst = 0;
        if (side_has_obst(n)) n->b2b = par->b2b + 1;
        if (n->obst == OB_SLIDE || n->obst == OB_FLAME) n->s_turn = 0;
    } else { n->s_obst = par->s_obst + 1; n->b2b = 0; }
    if (n->bonus) { n->s_turn = 0; n->s_obst = 0; }            /* HasBonusItems resets the turn / obstacle spacing */
    if (n->cap || par->cap) { n->s_obst = 0; n->s_turn = 0; }   /* next to a step-down cap */
    if (n->has_coins) {
        n->coin_run = par->coin_run + 1;
        n->s_coin = (n->coin_run >= S.max_coin_run) ? 0 : par->s_coin;
    } else { n->s_coin = par->s_coin + 1; n->coin_run = 0; }
}

/* GetRandomPathElementForSide (Temple level only: no level changes, so the level flags never trigger) */
static Node *random_piece_for_side(Node *par, int dir) {
    int turns_ok = S.allow_turns && par->s_turn >= S.min_turn;
    int f3 = 1, f4 = 0, f5 = 1;                               /* obstacles allowed, side-path parent, can slide */
    if (par->s_turn == 1) f3 = 0;
    if (par->b2b >= S.max_b2b) f3 = 0;
    if (par->s_obst < S.min_obst && (float)range(0, 1000) >= 1000.0f * S.double_obst) f3 = 0;
    int pt = par->type;
    if (pt >= PT_TA && pt <= PT_TD) f3 = 0;
    else if (pt >= PT_TLEFT && pt <= PT_TDOWN) { if (side_has_obst(par)) f3 = 0; else f4 = 1; }
    int lvl_change = path_level != par->level;                /* a level switch is pending: only plain straights until the cap fits */
    if (par->level != LV_TEMPLE) f3 = 0;                      /* plank and cliff stretches carry no obstacles */
    if (lvl_change || par->cap) { turns_ok = 0; f3 = 0; f4 = 0; f5 = 0; }   /* also after a kObstacleLevelChange piece */
    if (par->has_obst) {
        if (!S.allow_turn_after_obst) turns_ok = 0;
        f5 = 0;
        if (par->obst == OB_SLIDE || par->obst == OB_FLAME) f3 = 0;
    }
    if (S.fast_turn) { f5 = 0; f3 = 0; f4 = 0; }
    int list[40], num = 0;
    for (int t = 1; t < 38; t++) {
        int ok = !par->nb[dir] && can_extend(par, dir) && will_connect(pt, t, dir);
        if (!turns_ok && (is_turn_t(t))) ok = 0;
        if (!S.allow_side_paths) {
            if (pt == PT_SVERT && (t == PT_TLEFT || t == PT_TRIGHT)) ok = 0;
            else if (pt == PT_SHORZ && (t == PT_TUP || t == PT_TDOWN)) ok = 0;
        }
        if (!f3) { if (!a_certain(t, pt) && is_obst_t(t)) ok = 0; }
        else {
            if (t == PT_HOLEV || t == PT_HOLEH) { if (!S.allow_holes || half()) ok = 0; }
            else if (t == PT_FLAMEH || t == PT_FLAMEV) { if (!S.allow_flames || !f5 || f4 || half()) ok = 0; }
            else if (is_narrow_t(t) && (!S.allow_narrows || par->s_turn < 2 || f4 || half()) && !a_certain(t, pt)) ok = 0;
        }
        if ((t >= 12 && t <= 13) || (t >= 15 && t <= 16) || (t >= 33 && t <= 37)) ok = 0;
        if ((par->level != LV_TEMPLE || lvl_change) && t != PT_SVERT && t != PT_SHORZ && !is_turn_t(t) && !(t >= PT_TLEFT && t <= PT_TDOWN)) ok = 0;
        if (lvl_change && t != PT_SVERT && t != PT_SHORZ) ok = 0;
        if (ok) list[num++] = t;
    }
    if (!num) return NULL;
    int type = list[range(0, num)];
    int ob = OB_NONE;
    if (type == PT_HOLEV || type == PT_HOLEH) ob = OB_HOLE; else if (is_narrow_t(type)) ob = OB_NARROW;
    if (f3 && (S.allow_stumble || S.allow_jump || S.allow_slide) && !f4 && (type == PT_SHORZ || type == PT_SVERT) && half()) {
        int c[3], nc = 0;
        if (S.allow_stumble) c[nc++] = 0;
        if (S.allow_jump) c[nc++] = 1;
        if (S.allow_slide && f5) c[nc++] = 2;
        if (nc) { int k = c[range(0, nc)]; ob = k == 0 ? OB_STUMBLE : k == 1 ? OB_JUMP : OB_SLIDE; }
    }
    if (par->obst == OB_HOLE && (pt == PT_HOLEV || pt == PT_HOLEH) && (type == PT_HOLEV || type == PT_HOLEH)) {   /* two holes in a row become one long hole */
        if (type == PT_HOLEH) { if (dir == E_) { par->type = PT_HOLELAH; type = PT_HOLELBH; } else { par->type = PT_HOLELBH; type = PT_HOLELAH; } }
        else { if (dir == N_) { par->type = PT_HOLELAV; type = PT_HOLELBV; } else { par->type = PT_HOLELBV; type = PT_HOLELAV; } }
        set_piece_for_type(par);
    }
    /* Level change (GetRandomPathElementForSide): a step-down cap "A" at the old level (floor on its near half only) for every
     * change except one leaving a plank bridge: temple -> plank or cliff, cliff -> temple or plank. Then for temple <-> cliff and
     * plank -> temple the first piece of the new level is a cap "B" (floor on its far half only, kSingleLevelStepDownCapB*), so
     * the change is a gap to jump (step up) or fall across (step down). Both caps are kObstacleLevelChange obstacles.
     * (The LV_ numbers are not heights: plank is the lowest level, so this must not compare them.) */
    int old_pl = path_level, cl = par->level, make_cap = 0, make_capb = 0;
    int plain = (type == PT_SVERT || type == PT_SHORZ);
    if (par->cap) {
        cl = old_pl;
        if (par->level != cl && ((par->level == LV_TEMPLE && cl == LV_CLIFF) || (par->level == LV_CLIFF && cl == LV_TEMPLE))) make_capb = 1;
    } else if (lvl_change && plain && !par->has_obst && par->s_turn + 1 > 2 && par->s_obst + 1 > 2) {
        if (par->level == LV_PLANK) { cl = old_pl; if (cl == LV_TEMPLE) make_capb = 1; }   /* from a plank bridge: no cap A */
        else make_cap = par->level == LV_TEMPLE ? 1 : 2;                   /* templeToPlankCap / cliffToTempleCap */
    }
    path_level = cl;
    Node *c = alloc_node(type);
    path_level = old_pl;
    if (!c) return NULL;
    if (make_cap) { c->cap = make_cap; c->cap_dir = dir; set_piece_for_type(c); }
    if (make_capb) { c->cap = c->level == LV_TEMPLE ? 1 : 2; c->cap_dir = opposite(dir); set_piece_for_type(c); }   /* B: mirrored model */
    if (c->cap) { c->has_obst = 1; c->obst = OB_LEVEL; ob = OB_NONE; }   /* IsPathTypeObstacle: HasObstacles, kObstacleLevelChange */
    if (ob == OB_HOLE || ob == OB_NARROW) c->obst = ob; else add_obstacle(c, ob);
    if (!f4) { add_coins(c, dir, par); add_bonus(c, par); }
    add_net(par, c, dir);
    update_description(c, par);
    return c;
}

static int dbg_fallback;                                      /* how often the straight safety net was used (bot HUD) */
static int dbg_gaps; static char dbg_gap_first[120];          /* frames with no element under the player; first one's details */
/* Gap guard: an open side of an element near the player with no neighbour ahead means the depth-limited
 * AddRandomPath stopped short there. Fill it (random piece, else a straight) so the player never runs off. */
static void fill_gaps(float px, float pz, int trav) {
    int back = opposite(trav);
    for (int i = 0; i < MAXNODES; i++) {
        Node *n = &nodes[i];
        if (!n->used || n->behind) continue;                   /* the kept piece behind the runner never grows */
        float dx = n->x - px, dz = n->z - pz;
        if (dx * dx + dz * dz > 200.0f * 200.0f) continue;
        for (int d = N_; d <= W_; d++) {
            if (!can_extend(n, d) || n->nb[d]) continue;
            if (d == back) continue;                       /* behind the player: never grow backwards */
            Node *c = random_piece_for_side(n, d);
            if (!c) { c = alloc_node((d == E_ || d == W_) ? PT_SHORZ : PT_SVERT); if (c) { update_description(c, n); dbg_fallback++; } }
            if (c) set_path(n, c, d);
        }
    }
}
static void add_random_path(Node *n, int depth, int origin) {
    if (depth == 0) return;
    for (int d = N_; d <= W_; d++) {
        if (d == origin || !can_extend(n, d)) continue;
        if (n->nb[d]) { add_random_path(n->nb[d], depth - 1, opposite(d)); continue; }
        Node *c = random_piece_for_side(n, d);
        if (c) { set_path(n, c, d); add_random_path(c, depth - 1, opposite(d)); }
    }
}

static void mark_keep(Node *n, int origin, unsigned char *keep) {
    keep[n - nodes] = 1;
    for (int d = N_; d <= W_; d++) if (d != origin && n->nb[d] && !keep[n->nb[d] - nodes]) mark_keep(n->nb[d], opposite(d), keep);
}

/* Prune + AddRandomPath(10) once the nearest element changes. The original calls Prune on the OLD root: that drops the old
 * root's other branches but keeps the old root itself (until the next prune), so the piece just left stays on screen
 * behind the runner, where the trailing camera still sees it. */
static void prune_to(Node *newroot, int new_origin) {
    unsigned char keep[MAXNODES]; memset(keep, 0, sizeof keep);
    mark_keep(newroot, new_origin, keep);
    Node *old = newroot->nb[new_origin];
    if (old) { keep[old - nodes] = 1; old->behind = 1; }
    for (int i = 0; i < MAXNODES; i++) if (nodes[i].used && !keep[i]) nodes[i].used = 0;
    for (int i = 0; i < MAXNODES; i++) {                       /* no links left pointing at freed elements */
        if (!nodes[i].used) continue;
        for (int d = 0; d < 5; d++) if (nodes[i].nb[d] && !nodes[i].nb[d]->used) nodes[i].nb[d] = NULL;
    }
    newroot->behind = 0;
    root = newroot; root_origin = new_origin;
    add_random_path(root, PATH_AHEAD, root_origin);
}

static int turn_left_ok(const Node *n, int o) {               /* CanTurnLeft(origin) */
    if (!is_turn_t(n->type)) return 0; int t = n->type;
    switch (o) {
    case N_: return t == PT_TRIGHT || t == PT_TUP || t == PT_TD;
    case E_: return t == PT_TDOWN || t == PT_TRIGHT || t == PT_TB;
    case S_: return t == PT_TDOWN || t == PT_TLEFT || t == PT_TA;
    case W_: return t == PT_TLEFT || t == PT_TUP || t == PT_TC;
    }
    return 0;
}
static int turn_right_ok(const Node *n, int o) {              /* CanTurnRight(origin) */
    if (!is_turn_t(n->type)) return 0; int t = n->type;
    switch (o) {
    case N_: return t == PT_TLEFT || t == PT_TUP || t == PT_TC;
    case E_: return t == PT_TRIGHT || t == PT_TUP || t == PT_TD;
    case S_: return t == PT_TDOWN || t == PT_TRIGHT || t == PT_TB;
    case W_: return t == PT_TDOWN || t == PT_TLEFT || t == PT_TA;
    }
    return 0;
}

/* turn window: the original's 10 units (6.5 on the high cliff path), widened for buttons */
#define TURN_R() (ground_height > 7.5f ? 9.0f : 14.0f)
static Node *turn_near(Node *n, float px, float pz, float r, int origin, int root_node, int bail) {   /* GetPathElementIfPointOverTurn2D */
    if (is_turn_t(n->type)) { float dx = px - n->x, dz = pz - n->z; if (sqrtf(dx * dx + dz * dz) <= r) return n; }
    if (--bail <= 0) return NULL;
    for (int d = N_; d <= W_; d++) {
        if (d == origin && !root_node) continue;
        if (!n->nb[d]) continue;
        Node *f = turn_near(n->nb[d], px, pz, r, opposite(d), 0, bail);
        if (f) return f;
    }
    return NULL;
}
static int over_turn_area(const Node *n, float px, float pz, float r) {    /* IsPointOverTurnArea (a square) */
    if (!is_turn_t(n->type)) return 0;
    return px >= n->x - r && px < n->x + r && pz >= n->z - r && pz < n->z + r;
}

static Node *nearest_node(float px, float pz) {
    for (int i = 0; i < MAXNODES; i++) {
        Node *n = &nodes[i];
        if (n->used && px >= n->x - 30 && px < n->x + 30 && pz >= n->z - 30 && pz < n->z + 30) return n;
    }
    return NULL;
}

/* ------------------------------------------------------------------ Region2D (Region2D.cs) */
static int region_inside(const PathRegion *r, float x, float z) {
    int n = r->n, j = n - 1, in = 0;
    if (n - 1 < 2) return 0;
    for (int i = 0; i < n; i++) {
        float vx = r->pts[2 * i], vy = r->pts[2 * i + 1], wx = r->pts[2 * j], wy = r->pts[2 * j + 1];
        if (((vy < z && wy >= z) || (wy < z && vy >= z)) && (vx <= x || wx < x) && vx + (z - vy) / (wy - vy) * (wx - vx) < x) in = !in;
        j = i;
    }
    return in;
}
static int seg_seg(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy) {
    float d1x = bx - ax, d1y = by - ay, d2x = dx - cx, d2y = dy - cy;
    float den = d1x * d2y - d1y * d2x;
    if (fabsf(den) < 1e-9f) return 0;
    float t = ((cx - ax) * d2y - (cy - ay) * d2x) / den, u = ((cx - ax) * d1y - (cy - ay) * d1x) / den;
    return t >= 0 && t <= 1 && u >= 0 && u <= 1;
}
static int region_hits_segment(const PathRegion *r, float ax, float az, float bx, float bz) {
    int j = r->n - 1;
    if (region_inside(r, bx, bz) && region_inside(r, ax, az)) return 1;
    for (int i = 0; i < r->n; i++) {
        if (seg_seg(ax, az, bx, bz, r->pts[2 * j], r->pts[2 * j + 1], r->pts[2 * i], r->pts[2 * i + 1])) return 1;
        j = i;
    }
    return 0;
}
static int over_any_region(const Node *n, float px, float pz) {
    const PathPiece *pp = &path_pieces[n->piece];
    for (int i = 0; i < pp->nreg; i++) if (region_inside(&pp->reg[i], px - n->x, pz - n->z)) return 1;
    return 0;
}

/* ------------------------------------------------------------------ game state */
enum { A_RUN, A_JUMP, A_SLIDE0, A_SLIDE1, A_STUMBLE, NANIM };
enum { S_COIN, S_JUMP, S_LAND, S_SLIDE, S_TRIP, S_SPLAT, S_SCREAM, S_ROAR, S_WINGS, S_RECHARGED,
       S_FOOT_T, S_FOOT_P, S_FOOT_C, S_FOOT_TURN, S_SHIMMER, S_MAGNET, S_BOOST, S_BONUS, S_METER, S_BLAST, S_SWISH, S_WOOHOO,
       S_SIZZLE, S_SPLASH, S_MONKEYS, S_CYMBAL, S_CASH, S_CLICK, S_JUMP_F, S_LAND_F, S_TRIP_F, S_SPLAT_F, S_SCREAM_F, S_WOOHOO_F, NSND };
static void say(int s, float vol);
enum { D_NONE, D_FALL, D_TREE, D_SLIDE, D_LEDGE, D_BURNT, D_EATEN, D_TANGLE, D_SCN_ROCK };
static const char *death_name[] = { "", "FELL", "HIT A TREE", "HIT A BRANCH", "MISSED THE LEDGE", "BURNT", "EATEN", "TANGLED", "HIT A ROCK" };

static Mesh *coin_mesh, *bonus_red_mesh, *bonus_blue_mesh;   /* pickups use the coin meshes as stand-ins */
static SkinMesh *skin, *monster;
static SkinMesh *skins[7];                                    /* all playable characters, loaded once (see chars2psp.py) */
static Anim *anims[NANIM], *monster_run;
static Anim *char_anims[7][NANIM];
static Sound *snd[NSND];
static AnimPlayer ap, mp;

#define STEP (1.0f / 60.0f)
#define MAXRUN 210.0f
typedef struct {
    float x, y, z, vx, vy, vz, px, py, pz;                    /* position, velocity, previous position */
    int heading;                                              /* 0..3 = N,E,S,W */
    int dead, death, falling, jumping, sliding, stumbling, over_ground, ground_higher;
    int hidden;                                               /* SetVisibility(false): ledge and scenery deaths */
    float t_slide, slide_dur, t_stumble, stumble_dur, stumble_kill, t_fall, t_dead, offset;
    int has_boost; float boost_before;
    float inv_t, vac_t, boost_dist;                           /* power-ups: invincibility, magnet, boost distance left */
} Player;
static Player P;
static float ground_height;                                   /* temple level: always 0 */
static float game_time;                                       /* TimeSinceGameStart */
static float freeze_at = -1.0f;                                /* test hook freeze.txt: stop the simulation at this game time */
static int intro;                                             /* IsIntroScene: the first 3 s */
static float ach_prog[OBJ_COUNT];                             /* objective progress 0..100 (saved: SaveData.prog) */
static int in_objectives, obj_top, in_stats;                 /* ObjectivesGUI scroll; StatsGUI open */
static int title_sel = 1;                                    /* title choice: 0 objectives, 1 play, 2 stats, 3 options */
static int in_options, opt_sel;                              /* OptionsGUI; values are saved (SaveData) */
static int opt_sfx = 75, opt_music = 50, opt_tutorial = 1, opt_bar = 1;   /* opt_bar: the controls bar during runs (PSP option) */  /* PlayerPrefs defaults: sound 0.75, music 0.5, tutorial On */
static int st_best_score, st_best_coins; static float st_best_dist, st_life_dist; static int st_life_coins, st_bank, st_life_games;

#define OBJ_PAGE 6                                            /* rows per page of the objectives list (original-art layout) */
static int obj_visible(int i) {                               /* hidden ones show once done; wallpaper objectives need the phone-only wallpapers: dropped */
    if (!strncmp(obj_defs[i].id, "wallpaper", 9)) return 0;
    return !obj_defs[i].hidden || ach_prog[i] >= 100.0f; }
static int obj_count_visible(void) { int n = 0; for (int i = 0; i < OBJ_COUNT; i++) if (obj_visible(i)) n++; return n; }
static int paused, pause_sel, pause_confirm;                  /* pause menu (PauseMenu.cs): 0 resume, 1 new game, 2 main menu */
static Texture *title_tex; static int in_title;               /* title screen state (see title_render) */
static const int title_order[5];                              /* main menu list order (defined with the title art) */
static float title_t = 8.0f, title_menu_t = 1.0f;           /* GameCamera.SetMainMenuAniatmion: 8 s camera sweep, then the menu fades in over 0.25 s */
static int scn_gx = -99999, scn_gz = -99999;                  /* last scenery grid cell (SceneryManager.LastGridX/Y) */
static float stumble_delay;                                   /* Stumble(delay): a pending stumble */
static int should_left, should_right, should_jump, should_slide; static float t_turn, t_jump, t_slide_in, t_just_turned; static int just_turned;
static Node *last_turn;
static Node *snap_node; static float turn_snap;              /* PSP: after a turn, ease quickly onto the new lane (see HandleControls) */
static float dist_total, dist_remainder, dist_turn_section, dist_level;
static int score, coins, coins_for_bonus, turns_made;
/* Bonus meter (CharacterPlayer.AddCoins): every 100 coins is +500 and one totem level; a stumble resets it.
 * score_mult (RecordManager score multiplier) grows with each objective completed and scales every score gain. */
static int bonus_level = 1, bonus_level_max = 1, score_mult = 1;
static int tut_mode, tut_id, tut_force, tut_start_id; static float tut_t, tut_extra;   /* tutorial mode state (see add_tutorial_path) */
static int bonus_test;                                        /* test hook: bonus.txt starts the meter part-way */
typedef struct { float x, y, vx, vy, age, life, delay; } Spark;   /* GameGUITotem.SetupStar: 25 sparkles burst from the banner's end point */
static Spark sparks[25]; static int sparks_on;
static unsigned int spk_rng = 2463534242u;                       /* own generator: the effect must not disturb the gameplay RNG */
static unsigned int spk_rnd(void) { spk_rng ^= spk_rng << 13; spk_rng ^= spk_rng >> 17; spk_rng ^= spk_rng << 5; return spk_rng; }
static void spawn_sparks(void) {
    for (int i = 0; i < 25; i++) {
        float mx = -200.0f + (float)(spk_rnd() % 300), my = -400.0f + (float)(spk_rnd() % 500);
        float len = sqrtf(mx * mx + my * my), sp = 400.0f + (float)(spk_rnd() % 100);
        if (len < 1.0f) { my = -1.0f; len = 1.0f; }                /* both offsets 0 (1 in 150000): straight up, not NaN */
        sparks[i].x = 570.0f * 0.2833f; sparks[i].y = 60.0f * 0.2833f;
        sparks[i].vx = mx / len * sp * 0.2833f; sparks[i].vy = -my / len * sp * 0.2833f;
        sparks[i].age = 0; sparks[i].life = 0.5f * ((float)(spk_rnd() % 1000) / 1000.0f * 1.5f + 0.75f); sparks[i].delay = (float)(spk_rnd() % 125) / 1000.0f;
    }
    sparks_on = 1;
}
static int bonus_ban_lv, bonus_acc; static float bonus_ban_t;            /* bonus banner (GameGUITotem.AnimateBonus): level reached, seconds left */
static int n_boost, n_magnet, n_invis, n_mega, res_count, used_headstart, used_powers, did_stumble; static float max_nocoin_dist;   /* per-run objective counters */
static void add_score(int v) { if (v > 0) score += v * score_mult; }
static void add_coin_count(int n) {
    coins += n; coins_for_bonus += n;
    while (coins_for_bonus >= 100) {
        add_score(500); bonus_level++; if (bonus_level > bonus_level_max) bonus_level_max = bonus_level;
        bonus_ban_lv = bonus_level > 4 ? 4 : bonus_level; bonus_ban_t = 1.0f;       /* GameGUITotem: Min(level, 4), so +100 / +250 / +500 (the 1000 banner is never reached) */
        bonus_acc += bonus_ban_lv == 2 ? 100 : bonus_ban_lv == 3 ? 250 : 500;
        say(S_METER, 0.5f);
        coins_for_bonus -= 100;
    }
}
static void ach_update_run(void) {                            /* GameController.UpdateAchievementRecords from this run's totals */
    int ups1 = 0, ups5 = 0, owned = 0;
    for (int i = 0; i < 5; i++) { if (store_lv[i] >= 1) ups1++; if (store_lv[i] >= 5) ups5++; }
    for (int c = 1; c < 7; c++) if (char_owned >> c & 1) owned++;
    float nocoin = coins == 0 ? dist_total : max_nocoin_dist;
    for (int i = 0; i < OBJ_COUNT; i++) {
        const char *id = obj_defs[i].id; float have = -1, need = 0; char *end;
        #define PFX(p) (!strncmp(id, p, strlen(p)))
        #define NUMAFTER(p) strtol(id + strlen(p), &end, 10)
        if (!strcmp(id, "totemFull")) { have = (float)bonus_level_max; need = 5; }
        else if (!strcmp(id, "resurrection")) { have = (float)res_count; need = 1; }
        else if (!strcmp(id, "resurrection2")) { have = (float)res_count; need = 2; }
        else if (!strcmp(id, "headstart")) { have = used_headstart ? 1.0f : 0.0f; need = 1; }
        else if (!strcmp(id, "upgrade1")) { have = (float)ups1; need = 5; }
        else if (!strcmp(id, "upgrade5")) { have = (float)ups5; need = 5; }
        else if (PFX("character")) { have = (float)owned; need = (float)NUMAFTER("character"); }
        else if (PFX("lifetimeGames")) { have = (float)st_life_games; need = (float)NUMAFTER("lifetimeGames"); }
        else if (PFX("lifetimeCoins")) { have = (float)st_life_coins; need = (float)NUMAFTER("lifetimeCoins"); }
        else if (PFX("lifetimeMeters")) { have = st_life_dist; need = (float)NUMAFTER("lifetimeMeters"); }
        else if (PFX("magnets")) { have = (float)n_magnet; need = (float)NUMAFTER("magnets"); }
        else if (PFX("boosts")) { have = (float)n_boost; need = (float)NUMAFTER("boosts"); }
        else if (PFX("invisibilityBonuses")) { have = (float)n_invis; need = (float)NUMAFTER("invisibilityBonuses"); }
        else if (PFX("coinBonuses")) { have = (float)n_mega; need = (float)NUMAFTER("coinBonuses"); }
        else if (PFX("notrip")) { if (!did_stumble) { have = dist_total; need = (float)NUMAFTER("notrip"); } }
        else if (PFX("distance")) {
            need = (float)NUMAFTER("distance"); have = !strcmp(end, "NoCoins") ? nocoin : dist_total;
        } else if (PFX("coins")) { have = (float)coins; need = (float)NUMAFTER("coins"); }
        else if (PFX("score")) {
            need = (float)NUMAFTER("score"); have = (float)score;
            if (!strcmp(end, "nopowers") && used_powers) have = -1;
        }
        if (have < 0 || need <= 0) continue;                  /* untracked (tutorial, wallpaper, glitch) */
        float pct = have * 100.0f / need; if (pct > 100.0f) pct = 100.0f;
        if (pct > ach_prog[i]) { if (pct >= 100.0f && ach_prog[i] < 100.0f) score_mult++; ach_prog[i] = pct; }   /* newly awarded objective: multiplier +1 */
    }
}
static int pickups_taken;                                     /* power-up pickups collected this run (bot HUD) */
static float dbg_along = 9999.0f, dbg_lat;                    /* nearest uncollected pickup, relative to the player (bot HUD) */
static int dbg_count;
static int dbg_ne2, dbg_used;                                 /* bot HUD: is a path element under the player; live nodes */
static char last_death[120] = "no death yet";                 /* bot HUD: the last death, with where it happened */
/* world effect sprites (EffectsTexture2x): ids resolved once, animation clocks run in update() */
static int H_CD[3] = { -1, -1, -1 };                                /* countdown digits (fontCountdown.png) */
static int H_ARR[4] = { -1, -1, -1, -1 }, H_TILT[9];                 /* tutorial hint arrows (left, right, up, down); TutorialTiltSprite frames */
/* GameController.HintSprite: a GUIParticle that moves at `motion` UI units/s and fades out over 0.75 s (UI units from the screen centre, y up) */
typedef struct { int fr; float x, y, vx, vy, age; } Hint;
static Hint hints[4];
static void hint_add(int fr, float x, float y, float vx, float vy) {
    if (fr < 0) return;
    for (int i = 0; i < 4; i++) if (hints[i].fr < 0 || hints[i].age >= 0.75f) { hints[i] = (Hint){ fr, x, y, vx, vy, 0 }; return; }
}
static int pop_fr = -1; static float pop_t;                       /* "Nice job" GUIParticle at a tutorial section end (grows 0.5 -> 3x, 2 s) */
static void hints_clear(void) { for (int i = 0; i < 4; i++) hints[i].fr = -1; pop_t = 0; }
static int H_TUT[6] = { -1, -1, -1, -1, -1, -1 };               /* tutorial instruction pictures (Tutorial.png) */
static int FXF[10];
static Texture *glow_tex;                                      /* playerGlowTexture: the invincibility look */
static int FXPK[4], FXSP[11], FXNET[5]; static float net_a = 1.0f;   /* safety net frames; net_a = sSafteyNetColor.a */                                  /* power-up pickup icons (boost, coin bonus, invincibility, vacuum) and their sparkle loop */
static int FXS = -1, FXB[9], FXM[7], FXD[9], FXP[7], FXW[5], FXPW[5];
static float fx_clock, dust_t = -1.0f, pk_t = -1.0f;          /* dust_t: landing/slide dust animation, pk_t: pickup burst (-1 = off) */
static void fx_load(void) {
    glow_tex = res_texture("tex/playerGlowTexture.ptex");
    if (!fx_init("ui")) return;
    char n[32]; FXS = fx_find("shadowSpot");
    for (int i = 0; i < 9; i++) { snprintf(n, sizeof n, "boost%d", i + 1); FXB[i] = fx_find(n); snprintf(n, sizeof n, "dustLand%d", i + 1); FXD[i] = fx_find(n); }
    for (int i = 0; i < 7; i++) { snprintf(n, sizeof n, "magnet%d", i + 1); FXM[i] = fx_find(n); snprintf(n, sizeof n, "pickupEffect%d", i + 1); FXP[i] = fx_find(n); }
    for (int i = 0; i < 10; i++) { snprintf(n, sizeof n, "fire%d", i + 1); FXF[i] = fx_find(n); }
    static const char *pkn[4] = { "pickupBoost", "pickupCoinBonus", "pickupInvincibility", "pickupVacuum" };
    for (int i = 0; i < 4; i++) FXPK[i] = fx_find(pkn[i]);
    for (int i = 0; i < 11; i++) { snprintf(n, sizeof n, "sparkle%d", i + 1); FXSP[i] = fx_find(n); }
    for (int i = 0; i < 5; i++) { snprintf(n, sizeof n, "safetyNet%d", i + 1); FXNET[i] = fx_find(n); }
    for (int i = 0; i < 5; i++) { snprintf(n, sizeof n, "pickupAngelWings%d", i + 1); FXW[i] = fx_find(n); snprintf(n, sizeof n, "permaWings%d", i + 1); FXPW[i] = fx_find(n); }
}
/* GUIParticle: coin sprites thrown from the coins plank (GameGUI.SpawnSpriteParticleForCoin / SpawnMegaCoinParticle).
 * Units are the original 960-unit UI space, positions relative to the GameGUI root object, which is the screen centre. */
typedef struct { float x, y, vx, vy, age, life, delay, s0, s1; int kind, grav, fade_out; } GPart;
static GPart gp[48]; static int gp_n; static unsigned gp_rnd = 12345;
static int gp_rand(int lo, int hi) { gp_rnd = gp_rnd * 1664525u + 1013904223u; return lo + (int)((gp_rnd >> 8) % (unsigned)(hi - lo + 1)); }
static void gp_coin(int kind) {
    GPart *g = &gp[gp_n++ % 48];
    *g = (GPart){ (float)gp_rand(-20, 20), -(75.0f + gp_rand(-20, 20)), -700.0f, 700.0f, 0, 0.6f, 0, 0.2f, 0.6f, kind, 1, 0 };
}
static void gp_mega(void) {
    for (int i = 0; i < 25; i++) {
        float dx = (float)gp_rand(-700, 700), dy = (float)gp_rand(-700, 700), l = sqrtf(dx * dx + dy * dy); if (l < 1) { dx = 700; l = 700; }
        GPart *g = &gp[gp_n++ % 48];
        *g = (GPart){ 0, 15.0f, dx / l * 700.0f, dy / l * 700.0f, 0, 0.5f + gp_rand(0, 500) / 1000.0f, gp_rand(0, 125) / 1000.0f, 0.2f, 0.7f, gp_rand(0, 3), 0, 1 };
    }
}
static float spin, shake, shake_dur, shake_damp, shake_freq = 1.0f, shake_t;
/* GameCamera.Shake: magnitude falls linearly to 0 over the duration, sine offsets at 35 / 50 Hz-ish x freq */
static void cam_shake(float mag, float dur, float freq) { if (mag <= 0 || dur <= 0) return; shake = mag; shake_dur = dur; shake_damp = mag / dur; shake_freq = freq; shake_t = 0; }
static float enemy_follow;
static float ey_hist[128]; static int ey_i;
static float mon_x[8], mon_z[8], mon_y[8];                    /* last monkey positions (held while the player falls) */
/* Enemy: each monkey has its own height. HandleDelayedJumping makes every monkey jump after (its distance / run speed) s with the
 * runner's jump speed (clamped 80..100); Enemy.Update applies gravity 250 and lands on the runner's ground height. */
static float ej_y[8], ej_vy[8], ej_delay[8], ej_jv[8]; static int ej_jump[8], ej_pending[8];
static void enemies_jump(void);                               /* defined after the enemy spread tables */
static void enemies_step(float dt);
static int autopilot; static float bt;

/* camera (GameCamera) */
static float cam_x, cam_y, cam_z, cam_ground; static int duck;
static int sim_steps;                                         /* update() ticks since the last render (camera / monkey follow rate) */

static float scream_t, coin_since = 9.0f; static int coin_seq;
static int hs_pop_done; static float hs_pop_t;                /* in-run "new high score" popup */
/* MessageBoard: a board drops in from the top at 250, 500, 750, 1000 m, then every 500 m (swish, 0.25 s down, 2 s, 0.25 s up) */
static int mb_last; static float mb_t = -1.0f; static char mb_txt[16];
static float res_dur, res_cam[3], res_focus[3], last_focus[3];   /* res_focus: look-at point when the resurrect began */
static float ease_io(float w) { return w < 0.5f ? 4 * w * w * w : 0.5f * ((2 * w - 2) * (2 * w - 2) * (2 * w - 2) + 2); }   /* MovingObject: both nodes eased */                             /* resurrect: the camera holds for 1 s, then eases to the new spot; 2 s in all (3 s when a turn was skipped) */
static int in_countdown, cd_resurrect; static float cd_t; static int cd_sound;   /* 3-2-1 after un-pausing / resurrecting (GameController.HandleCountDown) */
static void say(int s, float vol) {                           /* AudioManager.PlayFX scaled by the sound volume option */
    if (char_active == 1 || char_active == 3) {              /* Scarlett Fox and Karma Lee use the female voice clips */
        switch (s) { case S_JUMP: s = S_JUMP_F; break; case S_LAND: s = S_LAND_F; break; case S_TRIP: s = S_TRIP_F; break;
                     case S_SPLAT: s = S_SPLAT_F; break; case S_SCREAM: s = S_SCREAM_F; break; case S_WOOHOO: s = S_WOOHOO_F; break; }
    }
    if ((s == S_SCREAM || s == S_SCREAM_F) && snd[s]) { if (scream_t > 0) return; scream_t = (float)snd[s]->frames / (float)snd[s]->rate; }   /* AllowScreamIn */
    float g = vol * opt_sfx / 75.0f; if (g > 1.0f) g = 1.0f;
    if (snd[s] && opt_sfx > 0) audio_play(snd[s], g, 0);
}
/* AudioManager.PlayCoin: consecutive coins within 0.25 s climb in pitch (the original sets pitch = n/10 + 0.1, which would start ten times
 * slower than the recording; this starts at the recorded pitch and climbs 0.1 per coin up to double) */
static void play_coin(float vol) {
    if (coin_since > 0.25f) coin_seq = 0; else coin_seq++;
    coin_since = 0;
    float g = vol * opt_sfx / 75.0f; if (g > 1.0f) g = 1.0f;
    if (snd[S_COIN] && opt_sfx > 0) audio_play_ex(snd[S_COIN], g, 0, 1.0f + (coin_seq > 10 ? 10 : coin_seq) * 0.1f);
}
static void play(int a, int loop, float fade) { if (anims[a]) anim_play(&ap, anims[a], loop, fade); }

static void statics_start(void) {                             /* GameStart, non tutorial */
    memset(&S, 0, sizeof S);
    S.allow_variations = 1; S.min_turn = 6; S.min_obst = 6; S.max_b2b = 2;
    S.allow_center = 1; S.allow_side = 1; S.allow_jump_coins = 1; S.min_coin_run = 15; S.max_coin_run = 5;
}

static int new_best;                                          /* this run beat the best score (end-of-run banner) */
static void stats_update_run(void) {                         /* RecordManager.cPlayerRecord (saved) */
    new_best = score > st_best_score;
    if (score > st_best_score) st_best_score = score;
    if (coins > st_best_coins) st_best_coins = coins;
    if (dist_total > st_best_dist) st_best_dist = dist_total;
    st_life_dist += dist_total; st_life_coins += coins; st_bank += coins; st_life_games++;
}
static const char *mus[2] = { "snd/music_menu.mp3", "snd/music_game.mp3" };   /* 0 menu (MainMenuMusic = nightMusic), 1 game (GameMusic = BackgroundMusic): the original MP3s, streamed */
static int mus_cur = -1;
/* AudioManager.StartMainMenuMusic / StartGameMusic / StopMusic: a looping voice at the music volume option */
static void music_set(int t) {
    if (t == mus_cur) return;
    mus_cur = t;
    audio_music(t >= 0 && opt_music > 0 ? mus[t] : NULL, opt_music / 100.0f);   /* streamed (engine/audio.c) */
}
/* AudioManager.Update: looping footsteps (clip and volume by path level, pitch up while boosting), magnet, invincibility shimmer and boost loops */
static int lp_foot = -1, lp_mag = -1, lp_inv = -1, lp_boost = -1, foot_clip = -1, cur_level;
static void loop_set(int *v, int si, int on, float vol, float pitch) {
    float g = vol * opt_sfx / 75.0f; if (g > 1.0f) g = 1.0f;
    if (!on || opt_sfx <= 0 || !snd[si]) { if (*v >= 0) { audio_stop(*v); *v = -1; } return; }
    if (*v >= 0 && !audio_voice_is(*v, snd[si])) *v = -1;
    if (*v < 0) *v = audio_play_ex(snd[si], g, 1, pitch);
    else { audio_set_volume(*v, g); audio_set_pitch(*v, pitch); }
}
static void audio_loops(float dt) {
    coin_since += dt; if (scream_t > 0) scream_t -= dt;
    int menus = in_title || in_objectives || in_stats || in_options || in_store;
    int quiet = menus || paused || in_countdown || P.dead || (intro && game_time <= 1.0f);
    int want = cur_level == LV_PLANK ? S_FOOT_P : cur_level == LV_CLIFF ? S_FOOT_C : S_FOOT_T;
    if (foot_clip != want && lp_foot >= 0) { audio_stop(lp_foot); lp_foot = -1; }
    foot_clip = want;
    loop_set(&lp_foot, want, !quiet && !P.jumping && !P.sliding && P.over_ground, want == S_FOOT_P ? 0.1f : want == S_FOOT_C ? 0.3f : 0.15f, P.has_boost ? 2.0f : 1.25f);
    loop_set(&lp_mag, S_MAGNET, !quiet && P.vac_t > 0, 0.4f, 1.0f);
    loop_set(&lp_inv, S_SHIMMER, !quiet && P.inv_t > 0, 0.4f, 1.0f);
    float bv = P.has_boost && P.boost_dist < 50.0f ? 0.3f * (P.boost_dist / 50.0f) + 0.1f : 0.4f;
    loop_set(&lp_boost, S_BOOST, !quiet && P.has_boost, bv, 1.0f);
    if (!menus && !paused && P.falling && P.t_fall > 0.25f) say(S_SCREAM, 0.9f);   /* the fall scream starts a quarter second in */
}
/* Angel wings (GameController.UseAngelWings): 30 s, one wing per use, 45 s recharge. Wings come from the store
 * (Angel Wings row); wing_count is saved. Test hook: wings.txt gives some. */
static int wing_count, wing_on; static float wing_t, wing_recharge;
static void wings_use(void) {
    if (paused || intro || in_title || tut_mode || P.dead || P.falling || wing_on || wing_recharge > 0 || wing_count <= 0) return;
    wing_count--; wing_on = 1; wing_t = 30.0f; wing_recharge = 45.0f; used_powers = 1;
    say(S_WINGS, 0.75f);
}
/* ResurrectPlayer: walk ahead from the root to the first element with no obstacles and no turn, put the player
 * on it, and make it the new root (the element behind is pruned as usual). A few seconds of invincibility keep the
 * same obstacle from killing again at once. */
static void wings_resurrect(void) {
    audio_stop_oneshots();                                    /* ResurrectPlayer: Audio.StopFX() */
    P.falling = 0; P.stumbling = 0; P.jumping = 0; P.sliding = 0; P.t_fall = 0;
    P.vx = P.vy = P.vz = 0;
    Node *n = root; int origin = root_origin, dir = 0, steps = 0;
    Node *clear = NULL; int turned = 0;
    while (n && steps < 10) {
        if (is_turn_t(n->type)) turned = 1;
        if (!n->has_obst && !is_turn_t(n->type)) { clear = n; break; }
        int nd = 0;
        for (int d = N_; d <= W_; d++) if (d != origin && n->nb[d]) { nd = d; break; }
        if (!nd) break;
        dir = nd; origin = opposite(nd); n = n->nb[nd]; steps++;
    }
    if (clear) {
        if (dir) P.heading = dir - 1;                         /* heading 0..3 = N,E,S,W */
        P.x = clear->x; P.z = clear->z;
        if (clear != root) prune_to(clear, origin);
    }
    P.y = ground_height; P.py = P.y; P.px = P.x; P.pz = P.z;
    res_count++; used_powers = 1;
    P.inv_t = 6.0f; since_power = 0;                          /* StartInvcibility(6) */
    bonus_level = 1; coins_for_bonus = 0; P.stumble_kill = 10.0f;   /* CharacterPlayer.Resurrect */
    cd_resurrect = 1; res_dur = turned ? 3.0f : 2.0f; res_cam[0] = cam_x; res_cam[1] = cam_y; res_cam[2] = cam_z;
    memcpy(res_focus, last_focus, sizeof res_focus);
    in_countdown = 1; cd_t = -res_dur; cd_sound = 0;          /* HandleResurrecting: camera glide first, then Unpause() starts the 3-2-1 */
}
/* ---- tutorial mode (GameController.IsTutorialMode / PathElement.AddTutorialPath) ----
 * Five short guided sections (turns, jumps, slides, leaning, bonus meter) then a finish; each ends on a piece
 * flagged tut_end. The hint texts are this port's own wording. */
static Node *tut_add(Node *p, int type, int dir, int ob) {
    Node *c = alloc_node(type);
    if (!c) return p;
    set_path(p, c, dir);
    if (ob != OB_NONE) add_obstacle(c, ob);
    return c;
}
static void add_tutorial_path(int id) {
    Node *p = root;
    while (p->nb[N_] && p->nb[N_]->type == PT_SVERT) p = p->nb[N_];
    if (p->nb[N_]) return;                                    /* not a straight run: cannot extend (the original logs an error) */
    switch (id) {
    case 0:
        for (int i = 0; i < 6; i++) p = tut_add(p, PT_SVERT, N_, OB_NONE);
        p = tut_add(p, PT_TB, N_, OB_NONE);
        for (int i = 0; i < 6; i++) p = tut_add(p, PT_SHORZ, E_, OB_NONE);
        p = tut_add(p, PT_TA, E_, OB_NONE);
        for (int i = 0; i < 4; i++) p = tut_add(p, PT_SVERT, S_, OB_NONE);
        p = tut_add(p, PT_TD, S_, OB_NONE);
        for (int i = 0; i < 2; i++) p = tut_add(p, PT_SHORZ, E_, OB_NONE);
        p = tut_add(p, PT_TC, E_, OB_NONE);
        p = tut_add(p, PT_SVERT, N_, OB_NONE);
        break;
    case 1:
        p = tut_add(p, PT_SVERT, N_, OB_STUMBLE);
        for (int i = 0; i < 4; i++) p = tut_add(p, PT_SVERT, N_, OB_NONE);
        p = tut_add(p, PT_SVERT, N_, OB_JUMP);
        for (int i = 0; i < 4; i++) p = tut_add(p, PT_SVERT, N_, OB_NONE);
        p = tut_add(p, PT_HOLEV, N_, OB_NONE);
        p = tut_add(p, PT_SVERT, N_, OB_NONE);
        break;
    case 2:
        p = tut_add(p, PT_SVERT, N_, OB_SLIDE);
        for (int i = 0; i < 5; i++) p = tut_add(p, PT_SVERT, N_, OB_NONE);
        p = tut_add(p, PT_SVERT, N_, OB_SLIDE);
        for (int i = 0; i < 5; i++) p = tut_add(p, PT_SVERT, N_, OB_NONE);
        p = tut_add(p, PT_FLAMEV, N_, OB_NONE);
        p = tut_add(p, PT_SVERT, N_, OB_NONE);
        break;
    case 3: {
        for (int i = 0; i < 6; i++) p = tut_add(p, PT_SVERT, N_, OB_NONE);
        static const int run[3][4] = { { PT_NLLAV, PT_NLLV, PT_NLLV, PT_NLLBV }, { PT_NLRAV, PT_NLRV, PT_NLRV, PT_NLRBV }, { PT_NLLAV, PT_NLLV, PT_NLLBV, PT_NONE } };
        for (int r = 0; r < 3; r++) {
            for (int k = 0; k < 4 && run[r][k]; k++) p = tut_add(p, run[r][k], N_, OB_NONE);
            for (int i = 0; i < (r == 1 ? 1 : 2); i++) p = tut_add(p, PT_SVERT, N_, OB_NONE);
        }
        break; }
    default:
        p = tut_add(p, PT_SVERT, N_, OB_NONE);
        break;
    }
    p->tut_end = 1;
}
static const char *tut_text(int id) {
    static const char *t[6] = { "TURN  press {L} or {R} at each corner", "JUMP  press {X} to hop over trees and gaps",
        "SLIDE  press {S} to duck under branches and flames", "LEAN  use {NUB} to stay on the narrow beams",
        "COINS  collect 100 to fill the bonus meter", "READY  you are on your own now" };
    return t[id < 0 ? 0 : id > 5 ? 5 : id];
}
static void tut_begin(void) { tut_mode = (opt_tutorial && !autopilot) || tut_force; tut_id = tut_start_id; tut_t = 0; tut_extra = 0; }

static void apply_char(void) {                                /* the character picked in the Store plays from the next run on */
    int c = skins[char_active] ? char_active : 0;
    skin = skins[c];
    for (int i = 0; i < NANIM; i++) anims[i] = char_anims[c][i];
}

static void death_preload(int ch);
static void reset_game(void) {
    apply_char();
    death_preload(char_active);
    paused = 0; pause_confirm = 0; wing_on = 0; wing_recharge = 0; bonus_ban_t = 0; bonus_acc = 0; n_boost = n_magnet = n_invis = n_mega = res_count = used_headstart = used_powers = did_stumble = 0; max_nocoin_dist = 0; hs_pop_done = 0; hs_pop_t = 0; in_countdown = 0;
    hints_clear();
    memset(ej_y, 0, sizeof ej_y); memset(ej_vy, 0, sizeof ej_vy); memset(ej_jump, 0, sizeof ej_jump); memset(ej_pending, 0, sizeof ej_pending);   /* Enemy.Reset */
    pickups_taken = 0; dbg_gaps = 0; dbg_gap_first[0] = 0; last_death[0] = 0;
    /* run state first: the new path is generated on path_level (it used to keep the level the last run died on, so a run that
     * ended on the cliffs started the next one on cliffs right after the start temple) */
    ground_height = 0; path_level = LV_TEMPLE; game_time = 0; intro = tut_mode && tut_id > 0 ? 0 : 1; tut_t = 0;
    dist_total = dist_remainder = dist_turn_section = dist_level = 0;
    mb_last = 0; mb_t = -1.0f;                                /* MessageBoard.OnEnable */
    since_power = 0; score = 0; coins = 0; coins_for_bonus = 0; bonus_level = 1; bonus_level_max = 1; coins_for_bonus = bonus_test; turns_made = 0; enemy_follow = 7.5f; ey_i = 0; memset(ey_hist, 0, sizeof ey_hist);
    memset(nodes, 0, sizeof nodes);
    statics_start();
    S.allow_variations = 0;
    if (tut_mode) {                                           /* GameStart in tutorial mode: plain pieces only, no pacing */
        memset(&S, 0, sizeof S);
        S.allow_coins = 1; S.allow_center = 1; S.allow_side = 1; S.min_coin_run = 6; S.max_coin_run = 5;
    }
    Node *r = alloc_node(tut_mode && tut_id > 0 ? PT_SVERT : PT_TEMPLE); r->x = 0; r->z = 0; root = r; root_origin = S_;
    add_random_path(root, 6, root_origin);
    S.allow_variations = 1;
    add_random_path(root, 8, root_origin);
    if (tut_mode) add_tutorial_path(tut_id);
    memset(&P, 0, sizeof P);
    P.z = -10; P.pz = -10; P.heading = 0; P.vz = 100.0f; P.stumble_kill = 7.0f; P.over_ground = 1;
    scn_gx = -99999; scn_gz = -99999;                       /* SceneryManager.Reset: re-simulate on the next frame */
    should_left = should_right = should_jump = should_slide = 0; stumble_delay = 0; just_turned = 0; last_turn = NULL; snap_node = NULL; turn_snap = 0;
    cam_x = 0; cam_y = 10; cam_z = 86; cam_ground = 0; duck = 0; bt = 0;
    play(A_RUN, 1, 0.0f);
}

static void scenery_load(void);                               /* defined with the scenery code below */
static int run_load(void);                                    /* run save (HOME > quit), at the end of the file */
static void run_save(void);
/* Path piece meshes are loaded on first use; on a real Memory Stick that read stalls the game for a moment. Preload them at
 * start-up, most common first (pieces are listed temple, plank, cliff), while the heap keeps a 3 MB reserve (PSP-1000s have
 * far less memory than the emulator). */
static int heap_largest_free(void) {
    int lo = 0, hi = 60 << 20;
    while (hi - lo > 65536) { int m = (lo + hi) / 2; void *q = malloc(m); if (q) { free(q); lo = m; } else hi = m; }
    return lo;
}
static void preload_pieces(void) {
    for (int i = 0; i < path_piece_count && i < 128; i++) {
        if (piece_mesh[i]) continue;
        if (heap_largest_free() < (3 << 20)) break;
        char pth[96]; snprintf(pth, sizeof pth, "mesh/%s_prefab.pmsh", path_pieces[i].name);
        piece_mesh[i] = res_mesh(pth, "tex");
    }
}

static void load_all(void) {
    scenery_load();
    for (int i = 0; i < path_piece_count && i < 128; i++) piece_mesh[i] = NULL;
    gfx_lightmap = res_texture("tex/lightMapTexture.ptex");  /* per-pixel lightmap pass over the temple atlases (see gfx_draw_mesh) */
    coin_mesh   = res_mesh("mesh/coinYellow_prefab.pmsh", "tex");
    bonus_red_mesh  = res_mesh("mesh/coinRed_prefab.pmsh", "tex");
    bonus_blue_mesh = res_mesh("mesh/coinBlue_prefab.pmsh", "tex");
    monster     = res_skin("monster/monster_prefab.pskn", "monster");
    monster_run = res_anim("monster/monster_prefab_Run.panm");
    if (monster_run) anim_play(&mp, monster_run, 1, 0.0f);
    static const char *an[NANIM] = { "Run", "Jump", "Slide_Start", "Slide_Loop", "Stumble" };
    static const char *cid[7] = { "guy", "girl", "bigb", "china", "indi", "conq", "football" };
    static const char *cbase[7] = { "Player", "girl_Export1_prefab", "bb_Export1_prefab", "china_Export1_prefab", "indi_Export1_prefab", "conquis_Export1_prefab", "football_Export1_prefab" };
    for (int c = 0; c < 7; c++) {                             /* original characters, each with its own rig, texture and clips */
        char p[112], d[48]; snprintf(d, sizeof d, "chars/%s", cid[c]);
        snprintf(p, sizeof p, "%s/%s.pskn", d, cbase[c]); skins[c] = res_skin(p, d);
        for (int i = 0; i < NANIM; i++) { snprintf(p, sizeof p, "%s/%s_%s.panm", d, cbase[c], an[i]); char_anims[c][i] = res_anim(p); }
    }
    skin = skins[0];
    static const char *sn[NSND] = { "coin", "gruntJump", "gruntJumpLand", "slide", "gruntTrip", "splat", "scream", "monkeyRoar", "angelWings", "recharged",
        "footstepsTemple", "footstepsPlank", "footstepsCliff", "footstepsTurn", "shimmer", "magnet", "boostLoop", "bonusPickup", "bonusMeterFull", "scoreBlast", "swish", "woohoo",
        "sizzle", "splash", "monkeys", "cymbalCrash", "cashRegister", "buttonClick", "gruntJumpFemale", "gruntJumpLandFemale", "gruntTripFemale", "splatFemale", "screamFemale", "woohooFemale" };
    for (int i = 0; i < NSND; i++) { char p[64]; snprintf(p, sizeof p, "snd/%s.psnd", sn[i]); snd[i] = res_sound(p); }
    /* AudioManager (GamePlay scene): MainMenuMusic = nightMusic (a very quiet ambience), GameMusic = BackgroundMusic. */
    /* (music is streamed by music_set, not loaded) */
}

/* Save data (stands in for PlayerPrefs and RecordManager's files). Relative path like auto.txt: the EBOOT folder. */
#define SAVE_MAGIC 0x54525337u                                /* 'TRS7' */
typedef struct {
    unsigned int magic; int nobj; int store_lv[5]; int store_util[3]; int char_owned, char_active;
    int opt_sfx, opt_music, opt_tutorial;
    int st_best_score, st_best_coins, st_life_coins, st_bank, st_life_games;
    int wing_count, score_mult;
    float st_best_dist, st_life_dist;
    float prog[OBJ_COUNT];
    int opt_bar;                                              /* added after the first release: older saves stop before it */
} SaveData;
#define SAVE_V1 ((int)offsetof(SaveData, opt_bar))            /* size of a save written before opt_bar existed */
/* Save data goes through the PSP's own save utility (sceUtilitySavedata AUTOSAVE / AUTOLOAD), so it is listed in the XMB
 * Saved Data screen with the game icon. Saving runs in the background (save_pump, once per update) so a run never stalls.
 *
 * Hardening (nothing may lose progress):
 *  - two slots, TEMPLERUNSAVE and TEMPLERUNSAVEB (DATA.BIN each), written alternately: a write never touches the newest
 *    good copy, so a power cut or a pulled card mid-save can at worst damage the older one;
 *  - each copy is a SaveFile: magic "TRS8", a sequence number and a CRC32 of the SaveData; loading takes the valid copy with
 *    the highest sequence;
 *  - a slot that could not be READ (no card, card pulled, access error, timeout; not "no data", "damaged" or unknown) locks saving for
 *    the session (save_locked): defaults must never overwrite real progress that was merely unreadable;
 *  - a failed write is retried every few seconds instead of dropped;
 *  - older saves are still read: a bare TRS7 SaveData in TEMPLERUNSAVE (2026-12 builds) and the plain save.dat of earlier
 *    builds; both are rewritten as TRS8 on the next save, and save.dat is removed only after that save succeeded. */
#define SAVEF_MAGIC 0x38535254u                               /* "TRS8": SaveFile */
typedef struct { unsigned int magic, seq, size, crc; SaveData d; } SaveFile;
#define SAVE_LEGACY_DIR  "ms0:/PSP/SAVEDATA/TEMPLERUN00"
#define SAVE_LEGACY_FILE SAVE_LEGACY_DIR "/save.dat"
/* load errors that mean the card could not be read (no card, card pulled, access error); any other error (no data,
 * damaged, unknown) is treated as "nothing here", so a firmware quirk can never lock saving */
#define SD_ERR_NO_MS   0x80110301u
#define SD_ERR_EJECTED 0x80110302u
#define SD_ERR_ACCESS  0x80110303u
static SceUtilitySavedataParam sd_param;
static SaveFile sd_io;                                        /* the utility's data buffer (one transfer at a time) */
static int sd_busy, sd_pending, sd_legacy, sd_force;          /* sd_force: save_flush (quitting) saves even mid-run */
static int save_locked;                                       /* a save could not be read: never write this session */
static unsigned int sd_seq;                                   /* sequence of the newest copy loaded or written */
static int sd_slot;                                           /* slot the next write goes to (the one NOT holding the newest) */
static int sd_retry;                                          /* frames to wait before retrying a failed write */
static unsigned char *sd_icon; static int sd_icon_size;
static const char *sd_slot_name[2] = { "SAVE", "SAVEB" };
static char sd_names[3][20] = { "SAVE", "SAVEB", "" };

static void save_fill(SaveData *d) {
    memset(d, 0, sizeof *d);
    memcpy(d->store_lv, store_lv, sizeof store_lv); memcpy(d->store_util, store_util, sizeof store_util); d->char_owned = char_owned; d->char_active = char_active;
    d->magic = SAVE_MAGIC; d->nobj = OBJ_COUNT; d->wing_count = wing_count; d->score_mult = score_mult;
    d->opt_sfx = opt_sfx; d->opt_music = opt_music; d->opt_tutorial = opt_tutorial;
    d->st_best_score = st_best_score; d->st_best_coins = st_best_coins; d->st_life_coins = st_life_coins;
    d->st_bank = st_bank; d->st_life_games = st_life_games; d->st_best_dist = st_best_dist; d->st_life_dist = st_life_dist;
    memcpy(d->prog, ach_prog, sizeof d->prog);
    d->opt_bar = opt_bar;
}
static int save_valid(const SaveData *d) { return d->magic == SAVE_MAGIC && d->nobj == OBJ_COUNT; }
static int save_apply(const SaveData *d) {
    if (!save_valid(d)) return 0;                             /* other build or damaged: start fresh */
    memcpy(store_lv, d->store_lv, sizeof store_lv); memcpy(store_util, d->store_util, sizeof store_util);
    char_owned = d->char_owned | 1; char_active = (d->char_active >= 0 && d->char_active < 7 && (char_owned >> d->char_active & 1)) ? d->char_active : 0;
    opt_sfx = d->opt_sfx; opt_music = d->opt_music; opt_tutorial = d->opt_tutorial;
    st_best_score = d->st_best_score; st_best_coins = d->st_best_coins; st_life_coins = d->st_life_coins;
    st_bank = d->st_bank; st_life_games = d->st_life_games; st_best_dist = d->st_best_dist; st_life_dist = d->st_life_dist;
    memcpy(ach_prog, d->prog, sizeof ach_prog);
    opt_bar = d->opt_bar != 0;
    wing_count = d->wing_count; score_mult = d->score_mult > 0 ? d->score_mult : 1;
    for (int i = 0; i < 5; i++) { int mx = i == 4 ? 5 : 7; if (store_lv[i] < 0) store_lv[i] = 0; if (store_lv[i] > mx) store_lv[i] = mx; }   /* a damaged save never indexes past the store tables */
    for (int i = 0; i < 3; i++) if (store_util[i] < 0) store_util[i] = 0;
    if (wing_count < 0) wing_count = 0;
    if (opt_sfx < 0 || opt_sfx > 100) opt_sfx = 75;
    if (opt_music < 0 || opt_music > 100) opt_music = 50;
    for (int i = 0; i < OBJ_COUNT; i++) if (!(ach_prog[i] >= 0.0f && ach_prog[i] <= 100.0f)) ach_prog[i] = ach_prog[i] > 100.0f ? 100.0f : 0.0f;   /* NaN too */
    return 1;
}
static unsigned int save_crc(const SaveData *d, unsigned int size) { return (unsigned int)crc32(0L, (const Bytef *)d, size); }
static void sd_setup(int mode, int slot) {
    memset(&sd_param, 0, sizeof sd_param);
    sd_param.base.size = 1480;                                /* the original (firmware 1.x) request: no encryption key fields, readable everywhere */
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &sd_param.base.language);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_UNKNOWN, &sd_param.base.buttonSwap);
    sd_param.base.graphicsThread = 0x11; sd_param.base.accessThread = 0x13; sd_param.base.fontThread = 0x12; sd_param.base.soundThread = 0x10;
    sd_param.mode = mode; sd_param.overwrite = 1;
    strcpy(sd_param.gameName, "TEMPLERUN"); strcpy(sd_param.saveName, sd_slot_name[slot]); sd_param.saveNameList = sd_names;
    strcpy(sd_param.fileName, "DATA.BIN");
    sd_param.dataBuf = &sd_io; sd_param.dataBufSize = sizeof sd_io; sd_param.dataSize = sizeof sd_io;
    strcpy(sd_param.sfoParam.title, "Temple Run");
    strcpy(sd_param.sfoParam.savedataTitle, slot ? "Game Progress (copy B)" : "Game Progress");
    snprintf(sd_param.sfoParam.detail, sizeof sd_param.sfoParam.detail, "Best score %d\nBest distance %.0fm\nCoins %d\nGames played %d",
             sd_io.d.st_best_score, sd_io.d.st_best_dist, sd_io.d.st_bank, sd_io.d.st_life_games);
    sd_param.sfoParam.parentalLevel = 1;
    if (sd_icon) { sd_param.icon0FileData.buf = sd_icon; sd_param.icon0FileData.bufSize = sd_icon_size; sd_param.icon0FileData.size = sd_icon_size; }
    sd_param.focus = PSP_UTILITY_SAVEDATA_FOCUS_LATEST;
}
static void save_pump(void) {                                 /* drives a background save; called every update */
    if (sd_busy) {
        int st = sceUtilitySavedataGetStatus();
        if (st == PSP_UTILITY_DIALOG_VISIBLE) sceUtilitySavedataUpdate(1);
        else if (st == PSP_UTILITY_DIALOG_QUIT) sceUtilitySavedataShutdownStart();
        else if (st == PSP_UTILITY_DIALOG_NONE) {
            sd_busy = 0;
            if (sd_param.base.result == 0) {                  /* written: this slot now holds the newest copy */
                sd_seq = sd_io.seq; sd_slot ^= 1;
                if (sd_legacy) { sceIoRemove(SAVE_LEGACY_FILE); sceIoRmdir(SAVE_LEGACY_DIR); sceIoRemove("save.dat"); sd_legacy = 0; }
            } else { sd_pending = 1; sd_retry = 300; }        /* card busy / full / pulled: try again in ~5 s (the other slot is untouched) */
        }
        return;
    }
    if (!sd_pending || save_locked) return;
    if (sd_retry > 0 && !sd_force) { sd_retry--; return; }
    if (!sd_force && in_title && title_t < 8.0f) return;     /* not during the opening camera sweep (an old save converted
                                                                * at first start used to hitch it): it goes when the menu shows */
    if (!sd_force && !P.dead && !paused && !in_title && !in_store && !in_options && !in_stats && !in_objectives && root) return;   /* PSP: never save mid-run (the save utility's threads outrank the game's and can hitch it); it goes at death / pause / menus */
    sd_pending = 0; sd_retry = 0;
    memset(&sd_io, 0, sizeof sd_io);
    save_fill(&sd_io.d);
    sd_io.magic = SAVEF_MAGIC; sd_io.seq = sd_seq + 1; sd_io.size = sizeof sd_io.d; sd_io.crc = save_crc(&sd_io.d, sizeof sd_io.d);
    sd_setup(PSP_UTILITY_SAVEDATA_AUTOSAVE, sd_slot);
    if (sceUtilitySavedataInitStart(&sd_param) == 0) sd_busy = 1;
    else { sd_pending = 1; sd_retry = 300; }
}
static void save_write(void) {
    if (autopilot) return;                                    /* bot test runs must not overwrite the real save */
    sd_pending = 1;
}
static void save_flush(void) {                                /* blocking: finish any save (used before quitting) */
    sd_force = 1;   /* quitting: a save held back during the run (Head Start, Perma-Wings, tutorial done) goes out now */
    for (int i = 0; i < 600 && (sd_busy || (sd_pending && !save_locked)); i++) { save_pump(); sceDisplayWaitVblankStart(); }
    sd_force = 0;
}
/* Read one slot. 1 = TRS8 copy (seq set), 2 = older bare TRS7 SaveData, 0 = nothing usable. *transient: the slot could not be
 * read at all (as opposed to empty or damaged), so its contents are unknown. */
static int save_load_slot(int slot, SaveData *out, unsigned int *seq, int *transient) {
    memset(&sd_io, 0, sizeof sd_io); *transient = 0;
    sd_setup(PSP_UTILITY_SAVEDATA_AUTOLOAD, slot);
    if (sceUtilitySavedataInitStart(&sd_param) != 0) { *transient = 1; return 0; }
    int done = 0;
    for (int i = 0; i < 600; i++) {                           /* at most ~10 s; AUTOLOAD shows no dialog */
        int st = sceUtilitySavedataGetStatus();
        if (st == PSP_UTILITY_DIALOG_VISIBLE) sceUtilitySavedataUpdate(1);
        else if (st == PSP_UTILITY_DIALOG_QUIT) sceUtilitySavedataShutdownStart();
        else if (st == PSP_UTILITY_DIALOG_NONE) { done = 1; break; }
        sceDisplayWaitVblankStart();
    }
    if (!done) { *transient = 1; return 0; }
    unsigned int r = (unsigned int)sd_param.base.result;
    if (r != 0) { *transient = r == SD_ERR_NO_MS || r == SD_ERR_EJECTED || r == SD_ERR_ACCESS; return 0; }
    if (sd_io.magic == SAVEF_MAGIC && (sd_io.size == sizeof sd_io.d || sd_io.size == (unsigned)SAVE_V1)
        && sd_io.crc == save_crc(&sd_io.d, sd_io.size) && save_valid(&sd_io.d)) {
        *out = sd_io.d; if (sd_io.size == (unsigned)SAVE_V1) out->opt_bar = 1;   /* saved before the option existed: on */
        *seq = sd_io.seq; return 1;
    }
    const SaveData *old = (const SaveData *)&sd_io;           /* 2026-12 builds stored the bare SaveData (SAVE_V1 bytes) */
    if (save_valid(old)) { memset(out, 0, sizeof *out); memcpy(out, old, SAVE_V1); out->opt_bar = 1; *seq = 0; return 2; }
    return 0;                                                 /* damaged: the other slot (or a fresh start) takes over */
}
static void save_read(void) {
    if (!sd_icon) sd_icon = res_load_file("ui/icon0.png", &sd_icon_size);
    SaveData d[2]; unsigned int sq[2] = { 0, 0 }; int got[2], tr[2];
    for (int s = 0; s < 2; s++) {
        got[s] = save_load_slot(s, &d[s], &sq[s], &tr[s]);
        if (!got[s] && tr[s]) got[s] = save_load_slot(s, &d[s], &sq[s], &tr[s]);   /* one retry for a busy card */
    }
    int best = -1;
    for (int s = 0; s < 2; s++) if (got[s] && (best < 0 || sq[s] > sq[best])) best = s;
    if (best >= 0) {
        save_apply(&d[best]); sd_seq = sq[best]; sd_slot = best ^ 1;
        if (got[best] == 2) save_write();                     /* rewrite the old format as TRS8 (into the other slot) */
    }
    if ((tr[0] && !(best == 0)) || (tr[1] && !(best == 1))) {
        /* a slot could not be read: it may hold newer progress than what loaded (or all of it). Never write this session. */
        if (best < 0 || (tr[0] && tr[1])) save_locked = 1;
        else if (tr[best ^ 1]) save_locked = 1;               /* the unreadable slot might be the newer one */
    }
    if (best >= 0 || save_locked) return;
    SaveData old; FILE *f = fopen(SAVE_LEGACY_FILE, "rb");   /* no utility save at all: an older plain save.dat */
    if (!f) f = fopen("save.dat", "rb");
    if (!f) return;
    memset(&old, 0, sizeof old); old.opt_bar = 1;
    int ok = fread(&old, SAVE_V1, 1, f) == 1;
    fclose(f);
    if (ok && save_apply(&old)) { sd_legacy = 1; save_write(); }   /* migrate it; the file goes once the new save is written */
}

/* ---- original UI art: psp/runner/ui/ui.ptex + ui.tbl, built by pipeline/ui2psp.py from the 1.0.8 atlases ---- */
static int F_ARTY = -1, F_WHITE = -1;                         /* gold font, tintable white font (Cheboygan) */
static int U_PAUSED, U_RESUME, U_NEWGAME, U_MAINMENU, U_STATS_H, U_OPT_H, U_OBJ_H, U_CHK0, U_CHK1,
           U_COIN, U_COINR, U_COINB, U_COINSMALL, U_PSCORE, U_PCOINS, U_PWINGS, U_HIGH, U_NICE, U_TRY, U_IDOL, U_PAUSEI;
static int H_TOTEM, H_PROG, H_CAP, H_EMB[4], H_BOARD, H_JA, H_JB, H_JC, H_PLS, H_PLC, H_PLW, H_PAUSE, H_IDOLH, H_SPARK, H_BONUS[4], H_HS, H_MHS, H_PW, H_MSGB = -1;   /* HUD atlas (hud.ptex) */
#define COL_W     0xffffffffu
#define COL_CREAM 0xffd8f0ffu                                 /* tinted white-font text */
#define COL_DIM   0xffa0a0a0u
#define COL_GOLD  0xff40e0ffu
#define BG_SCREEN 0xff0a121au                                 /* dark temple brown behind the menu screens */
static void ui_setup(void) {
    if (!ui_init("ui")) return;
    F_ARTY = ui_font("arty"); F_WHITE = ui_font("white");
    U_PAUSED = ui_frame("pausedHeader"); U_RESUME = ui_frame("resumeButton"); U_NEWGAME = ui_frame("newGameButton");
    U_MAINMENU = ui_frame("mainMenuButton"); U_STATS_H = ui_frame("statsHeader"); U_OPT_H = ui_frame("optionsHeader");
    U_OBJ_H = ui_frame("objectivesHeader"); U_CHK0 = ui_frame("checkEmpty"); U_CHK1 = ui_frame("checkFull");
    U_COIN = ui_frame("coin"); U_COINR = ui_frame("coinRed"); U_COINB = ui_frame("coinBlue"); U_COINSMALL = ui_frame("coinSmall"); U_PSCORE = ui_frame("panelScore");
    U_PCOINS = ui_frame("panelCoins"); U_PWINGS = ui_frame("panelWings"); U_HIGH = ui_frame("msgHighScore");
    U_NICE = ui_frame("msgNiceJob"); U_TRY = ui_frame("msgTryAgain"); U_IDOL = ui_frame("idol"); U_PAUSEI = ui_frame("pauseIcon");
    fx_load();
    H_TOTEM = H_BOARD = H_HS = -1;
    if (ui_init_extra("ui", "hud")) {
        H_TOTEM = ui_frame("totem"); H_PROG = ui_frame("totemProgress"); H_CAP = ui_frame("totemProgressCap");
        H_EMB[0] = ui_frame("totemEmblem1"); H_EMB[1] = ui_frame("totemEmblem2"); H_EMB[2] = ui_frame("totemEmblem3"); H_EMB[3] = ui_frame("totemEmblem4");
        { static const char *tn[6] = { "instructionsTurn", "instructionsJump", "instructionsSlide", "instructionsTilt", "instructionsMeter", "instructionsFinished" };
          for (int i = 0; i < 6; i++) H_TUT[i] = ui_frame(tn[i]); }
        H_CD[0] = ui_frame("countdown1"); H_CD[1] = ui_frame("countdown2"); H_CD[2] = ui_frame("countdown3");
        H_ARR[0] = ui_frame("arrowLeft"); H_ARR[1] = ui_frame("arrowRight"); H_ARR[2] = ui_frame("arrowUp"); H_ARR[3] = ui_frame("arrowDown");
        for (int i = 0; i < 9; i++) { char tn[8]; snprintf(tn, sizeof tn, "tilt%d", i + 1); H_TILT[i] = ui_frame(tn); }
        H_BOARD = ui_frame("scoreboard"); H_JA = ui_frame("jungleA"); H_JB = ui_frame("jungleB"); H_JC = ui_frame("jungleC");
        H_PLS = ui_frame("scoreboardPanelScore"); H_PLC = ui_frame("scoreboardPanelCoins"); H_PLW = ui_frame("scoreboardPanelAngelWings"); H_PAUSE = ui_frame("pause"); H_MSGB = ui_frame("messageBoard"); H_IDOLH = ui_frame("idol"); H_SPARK = ui_frame("sparkleParticle");
        H_BONUS[0] = ui_frame("bonus100"); H_BONUS[1] = ui_frame("bonus250"); H_BONUS[2] = ui_frame("bonus500"); H_BONUS[3] = ui_frame("bonus1000");
        H_HS = ui_frame("headstartButton"); H_MHS = ui_frame("headstartMegaButton"); H_PW = ui_frame("permaWingsButton");
    }
}
/* ---- button prompts: text with PlayStation-style glyphs (pipeline/glyphs.py, in hud.ptex). Tokens in braces:
 * {X} {O} {S} {T} face buttons, {L} {R} shoulders, {START} {SELECT}, {DPAD} {UD} {LR} {UP} {DOWN} {LEFT} {RIGHT} D-pad, {NUB} analog. */
static int glyph_id(const char *name, int n) {
    static const char *al[16][2] = { {"X","cross"}, {"O","circle"}, {"S","square"}, {"T","triangle"}, {"L","l"}, {"R","r"},
        {"START","start"}, {"SELECT","select"}, {"DPAD","dpad"}, {"UD","dpad_ud"}, {"LR","dpad_lr"}, {"UP","dpad_u"},
        {"DOWN","dpad_d"}, {"LEFT","dpad_l"}, {"RIGHT","dpad_r"}, {"NUB","nub"} };
    static int cache[16], ready;
    if (!ready) { for (int i = 0; i < 16; i++) { char b[24]; snprintf(b, sizeof b, "g_%s", al[i][1]); cache[i] = ui_frame(b); } ready = cache[0] >= 0; }
    for (int i = 0; i < 16; i++) if ((int)strlen(al[i][0]) == n && !strncmp(al[i][0], name, n)) return cache[i];
    return -1;
}
/* lays out (draw = 0: measures) a prompt string; cy is the line's vertical centre; returns the width */
static int prompt_walk(int draw, int font, int x, int cy, float sc, float gs, unsigned int col, const char *s) {
    char seg[128]; int sl = 0, px = x, fh = (int)(ui_font_height(font) * sc);
    for (const char *p = s; ; p++) {
        if (*p == '{' || !*p) {
            if (sl) {
                seg[sl] = 0; int w = ui_text_width_s(font, sc, seg);
                if (draw) { ui_text_ex(font, 0, px + 1, cy - fh / 2 + 1, sc, (col & 0xff000000) & 0xc0000000, "%s", seg);   /* drop shadow */
                            ui_text_ex(font, 0, px, cy - fh / 2, sc, col, "%s", seg); }
                px += w; sl = 0;
            }
            if (!*p) break;
            const char *e = strchr(p, '}'); if (!e) break;
            int g = glyph_id(p + 1, (int)(e - p - 1));
            if (g >= 0) { int w, h; ui_frame_size(g, &w, &h); int gw = (int)(w * gs + 0.5f);
                          if (draw) ui_sprite_scaled(g, px + gw / 2, cy, gs, (col & 0xff000000) | 0xffffff); px += gw + 2; }
            p = e;
        } else if (sl < 127) seg[sl++] = *p;
    }
    return px - x;
}
static int ui_prompt(int align, int x, int cy, float sc, unsigned int col, const char *s) {   /* align 0 left, 1 centre, 2 right */
    int w = prompt_walk(0, F_WHITE, 0, 0, sc, 1.0f, col, s);
    int x0 = align == 1 ? x - w / 2 : align == 2 ? x - w : x;
    prompt_walk(1, F_WHITE, x0, cy, sc, 1.0f, col, s);
    return w;
}
static void ui_hint_w(const char *s, int w) {                /* bottom prompt bar, PlayStation style: dark band, prompts on the right */
    gfx_rect(0, 251, w, 21, 0xa0000000); gfx_rect(0, 251, w, 1, 0x30ffffff);
    ui_prompt(1, w / 2, 262, 0.42f, COL_CREAM, s);                   /* centred */
}
static void ui_hint(const char *s) { ui_hint_w(s, 480); }

static void fatal_screen(const char *what, int err) {      /* a missing or damaged game file: show it for 10 s, then exit */
    for (int f = 0; f < 600; f++) { gfx_begin(0xff000000);
        gfx_text(2, 13, 0xffffffff, "%s", what);
        if (err) gfx_text(2, 14, 0xffffffff, "(error %d)", err);
        gfx_text(2, 16, 0xffffffff, "The game folder is incomplete: copy it again"); gfx_text(2, 17, 0xffffffff, "from the rebuild kit's output."); gfx_end(); }
    gfx_wait(); sceKernelExitGame();
}
static void init(void) {
    int terr = tables_load("data/tables.bin");                /* death screens, objectives, path regions (tables.c) */
    if (terr) fatal_screen("data/tables.bin could not be loaded", terr);   /* the data folder is incomplete: say so instead of crashing */
#if TEST_HOOKS
    { FILE *pf = fopen("nopack.txt", "r"); if (pf) { res_no_pack = 1; fclose(pf); } }   /* test hook: keep float mesh vertices */
    { FILE *pf = fopen("packcheck.txt", "r"); if (pf) { fclose(pf);   /* test hook: every mesh/X.pmsh (v3) against meshv2/X.pmsh packed at load */
        char cwd[96], dp[128]; if (!getcwd(cwd, sizeof cwd)) cwd[0] = 0; snprintf(dp, sizeof dp, "%s/mesh", cwd);
        FILE *lf = fopen("packcheck.log", "w"); int n = 0, bad = 0;
        SceUID d = sceIoDopen(dp); SceIoDirent e;
        while (d >= 0 && lf) { memset(&e, 0, sizeof e); if (sceIoDread(d, &e) <= 0) break;
            if (!strstr(e.d_name, ".pmsh")) continue;
            char a[96], b[96]; snprintf(a, sizeof a, "mesh/%s", e.d_name); snprintf(b, sizeof b, "meshv2/%s", e.d_name);
            int r = res_mesh_compare(a, b); n++; if (r) { bad++; fprintf(lf, "%s differs %d\n", e.d_name, r); } }
        if (d >= 0) sceIoDclose(d);
        if (lf) { fprintf(lf, "checked %d meshes, %d differ\n", n, bad); fclose(lf); } } }
#endif
    load_all();
    ui_setup();
    preload_pieces();                                          /* after every other asset, so it only uses what is left */
#if TEST_HOOKS
    FILE *af = fopen("auto.txt", "r"); if (af) { int ch = fgetc(af); autopilot = (ch >= '1' && ch <= '9') ? ch - '0' : ch == 'a' ? 10 : ch == 'b' ? 11 : 1; fclose(af); }
#endif
    if (autopilot == 6) bonus_min = 4;                        /* bot test: power-ups within a few pieces */
    int view_stats = 0, view = 0;
#if TEST_HOOKS
    FILE *sv = fopen("statsview.txt", "r"); view_stats = sv != NULL; if (sv) fclose(sv);   /* test hook: open STATS at start */
    FILE *vw = fopen("view.txt", "r"); if (vw) { view = fgetc(vw); fclose(vw); view_stats = 1; }   /* test hook: s stats, o options, b objectives, p pause */
#endif
    if (!autopilot || view_stats) save_read();
#if TEST_HOOKS
    { FILE *sf = fopen("saveinfo.txt", "w");                  /* what the save load found (save hardening tests) */
      if (sf) { fprintf(sf, "seq %u next_slot %d locked %d legacy %d pending %d bank %d games %d best %d bar %d tut %d\n", sd_seq, sd_slot, save_locked, sd_legacy, sd_pending, st_bank, st_life_games, st_best_score, opt_bar, opt_tutorial); fclose(sf); } }
#endif
#if TEST_HOOKS
    { FILE *tf = fopen("savetest.txt", "r"); if (tf) { fclose(tf); int ap = autopilot; autopilot = 0; st_bank += 111; save_write(); autopilot = ap; } }   /* test hook: write the save at start-up */                /* bot captures start from a fresh record */
#endif
    rng = autopilot ? 12345u : (unsigned)time(NULL) | 1u;
    title_tex = res_texture("title/title.ptex");
    store_tex = res_texture("ui/store.ptex");
    in_title = (autopilot && autopilot != 8) ? 0 : 1;             /* bot captures skip the title; 8 starts on it */
    title_t = 0.0f; title_menu_t = 0.0f;                            /* first launch: SetMainMenuAnimation (StartLocation -> EndLocation sweep) */
    if (view_stats) {
        in_title = 0;
        if (view == 'o') in_options = 1; else if (view == 'b') in_objectives = 1; else if (view == 't') { in_store = 1; st_bank = 12000; store_lv[0] = 2; store_lv[1] = 6; store_lv[3] = 7; store_util[0] = 2; store_lv[4] = 2; store_sel = 13; store_top = 9; char_owned = 3; char_active = 1; }
        else if (view != 'p') in_stats = 1;
    }
#if TEST_HOOKS
    { FILE *cf = fopen("chr.txt", "r"); if (cf) { int c = fgetc(cf) - '0'; fclose(cf); if (c >= 0 && c < 7) { char_owned = 127; char_active = c; } } }   /* test hook: play as character n */
    { FILE *hf = fopen("hs.txt", "r"); if (hf) { int hc = fgetc(hf); fclose(hf); if (hc == 'v') { hs_show = 1; store_util[0] = store_util[1] = store_util[2] = 1; } else if (hc == 'M') { hs_test = 2; store_util[1] = 1; } else { hs_test = 1; store_util[0] = 1; store_util[2] = 1; store_lv[4] = 5; } } }   /* 'v': just show the start buttons */
#endif
    if (autopilot && !view_stats) for (int i = 0; i < 4; i++) store_lv[i] = 1;   /* bot runs: every power-up unlocked at level 1 */
#if TEST_HOOKS
    FILE *lf = fopen("lvl.txt", "r"); if (lf) { int v = 0; if (fscanf(lf, "%d", &v) == 1 && v > 0) lvl_need_test = (float)v; fclose(lf); }
    { FILE *cf2 = fopen("cull.txt", "r"); if (cf2) { int ch = fgetc(cf2); gfx_cull = ch == '1' ? 1 : ch == '0' ? 0 : 2; fclose(cf2); } }   /* test hook: 0 off, 1 CW, 2 CCW */
    { FILE *gf = fopen("gb.txt", "r"); if (gf) { int ch = fgetc(gf); gfx_gb_check = ch != 'x'; if (ch == '0' || ch == 'x') gfx_gb_off = 1; fclose(gf); } }   /* gb.txt: log GE drops ("0": with the clipping path off; "x": path off, no log) */   /* gb.txt: log GE drops; "0" also turns the clipping path off */
    { FILE *zf = fopen("freeze.txt", "r"); if (zf) { float v; if (fscanf(zf, "%f", &v) == 1) freeze_at = v; fclose(zf); } }
    { FILE *bf2 = fopen("lod.txt", "r"); if (bf2) { float v; if (fscanf(bf2, "%f", &v) == 1) gfx_lod_bias = v; fclose(bf2); } }   /* test hook: mip bias */
    { FILE *lf2 = fopen("lm.txt", "r"); if (lf2) { int ch = fgetc(lf2); if (ch == '0') gfx_lightmap = NULL; gfx_lm_double = ch == '2'; fclose(lf2); } }   /* test hook: 0 off, 1 x1 (default), 2 x2 */
    { FILE *nf = fopen("net.txt", "r"); if (nf) { net_test = 1; fclose(nf); } }
    { FILE *nf = fopen("inv.txt", "r"); if (nf) { inv_hook = 1; fclose(nf); } }
    { FILE *af2 = fopen("audiotest.txt", "r"); if (af2) { fclose(af2);   /* test hook: write mixer renders of a few effects */
        static const int ids[4] = { S_SHIMMER, S_COIN, S_SCREAM, S_SPLASH }; static short buf[200000];
        for (int k = 0; k < 4; k++) { int n = audio_render_test(snd[ids[k]], 1.0f, buf, 200000); char nm[32]; snprintf(nm, sizeof nm, "mix%d.raw", k);
            FILE *o2 = fopen(nm, "wb"); if (o2) { fwrite(buf, 2, n, o2); fclose(o2); } } } }
    { FILE *pf = fopen("pkview.txt", "r"); if (pf) { pk_hook = 1; fclose(pf); } }
    FILE *bf = fopen("bonus.txt", "r"); if (bf) { int v = 0; if (fscanf(bf, "%d", &v) == 1) bonus_test = v; fclose(bf); }
    FILE *tf = fopen("tut.txt", "r"); if (tf) { int v = 0; tut_force = 1; if (fscanf(tf, "%d", &v) == 1 && v >= 0 && v <= 5) tut_start_id = v; fclose(tf); }
    FILE *wf = fopen("wings.txt", "r"); if (wf) { wing_count = 3; fclose(wf); }   /* test hook */
#endif
    if (!skin) fatal_screen("chars/guy (the runner) could not be loaded", 0);
    tut_begin();
    reset_game();
    if (view == 'p') { paused = 1; pause_sel = 0; pause_confirm = 0; }
    int rl = autopilot ? 0 : run_load();
#if TEST_HOOKS
    { FILE *f = fopen("runload.log", "w"); if (f) { fprintf(f, "rl %d", rl); fclose(f); } }
#endif
    if (rl > 0) {                                             /* SavedGame.LoadGame: back into the quit run, paused */
        tut_mode = 0; in_title = 0; intro = 0; apply_char(); death_preload(char_active);   /* the run's own character */
        paused = 1; pause_sel = 0; pause_confirm = 0; play(A_RUN, 1, 0.0f);
    } else if (rl < 0) reset_game();                         /* a damaged run.sav may have been partly read: start clean */
#if TEST_HOOKS
    { FILE *f = fopen("rsplay.txt", "r"); if (f) { fclose(f); if (rl > 0) paused = 0; } }   /* resume test: skip the pause menu */
#endif
}

static float run_speed(void) { return sqrtf(P.vx * P.vx + P.vz * P.vz); }
/* CharacterPlayer.StartBoost: boost for `distance` more units plus the 50-unit slowdown; the first boost grants 4 s of invincibility
 * (which does not tick while the boost is above 50 units left) and delays the monsters by 10 s */
static void start_boost(float distance) {
    int had = P.has_boost; since_power = 0;
    P.has_boost = 1;
    if (!had) { P.boost_before = run_speed(); P.inv_t = 4.0f; }   /* StartInvcibility(4): sets it, even over a longer one */
    P.boost_dist = distance + 50.0f; P.stumble_kill += 10.0f;
    cam_shake(0.75f, distance > 1500.0f ? distance / 175.0f : distance / 100.0f, 2.0f);   /* BoostPlayer */
}

/* EndGameUI.AssignDeathDetails: pick an illustration for the death type (default character first, then Girl's list)
 * and one of its captions. Runner death types map to the original DeathTypes names. */
static int death_pick_idx = -1, death_cap_idx;
static Texture *death_img; static int death_img_for = -1;   /* fallback: illustration loaded at death (only if the preload failed) */
/* The death pictures pick_death can choose for a character, loaded (texture cache) when a run starts, so the death frame only
 * binds one instead of reading the Memory Stick (that read was a 15-30 ms hitch as the runner died). Shared pictures load once. */
static int death_type_has(const char *type, int ch) {
    for (int i = 0; i < death_entry_count; i++) if (death_entries[i].character == ch && !strcmp(death_entries[i].type, type)) return 1;
    return 0;
}
static int death_pickable(int i, int ch) {                    /* the same passes as pick_death: the character, then Guy (0), then Girl (1) */
    const DeathEntry *e = &death_entries[i];
    if (e->character == ch) return 1;
    if (e->character == 0) return !death_type_has(e->type, ch);
    if (e->character == 1) return !death_type_has(e->type, ch) && !death_type_has(e->type, 0);
    return 0;
}
static void death_preload(int ch) {
    static int done_for = -1;
    if (done_for == ch) return;
    done_for = ch;
    for (int i = 0; i < death_entry_count; i++) if (death_pickable(i, ch)) res_texture(death_entries[i].image);
}
static const char *orig_death_type(int d) {
    switch (d) {
    case D_FALL: return "kDeathTypeFall"; case D_TREE: return "kDeathTypeTree"; case D_SLIDE: return "kDeathTypeSlide";
    case D_LEDGE: return "kDeathTypeLedge"; case D_BURNT: return "kDeathTypeBurnt"; case D_EATEN: return "kDeathTypeEaten";
    case D_TANGLE: return "kDeathTypeTangle"; case D_SCN_ROCK: return "kDeathTypeSceneryRock";
    }
    return "kDeathTypeNone";
}
static void pick_death(int type) {
    const char *want = orig_death_type(type);
    for (int pass = 0; pass < 3; pass++) {
        int cands[64], n = 0;
        int ch = pass == 0 ? char_active : pass == 1 ? 0 : 1;   /* the playing character's list, then Guy's (0), then Girl's */
        for (int i = 0; i < death_entry_count && n < 64; i++)
            if (!strcmp(death_entries[i].type, want) && death_entries[i].character == ch) cands[n++] = i;
        if (n) {
            death_pick_idx = cands[rnd() % n];
            int nc = death_entries[death_pick_idx].ncap;
            death_cap_idx = nc > 0 ? (int)(rnd() % (unsigned)nc) : 0;
            return;
        }
    }
    death_pick_idx = -1;
    if (type == D_SCN_ROCK) pick_death(D_LEDGE);             /* only Football has a SceneryRock card (the original throws for the others): use the
                                                                ledge cards, the runner against a stone face */
}

static int scenery_hit(float ux, float y, float uz);
static void kill_player(int type) {
    if (P.dead) return;                                       /* CharacterPlayer.Kill has no invincibility check: callers test it where the original does */
    if (wing_on) { wings_resurrect(); return; }               /* GameController: HasAngelWings -> ResurrectPlayer */
    P.dead = 1; P.death = type; P.t_dead = 0; P.vx = P.vy = P.vz = 0;
    audio_stop_oneshots();                                   /* CharacterPlayer.Kill: Audio.StopFX() first */
    cam_shake(1.0f, 1.0f, 1.0f);
    pick_death(type);
    stats_update_run();
    ach_update_run();
    save_write();
#if TEST_HOOKS
    if (autopilot) { FILE *lf = fopen("deaths.txt", "a"); if (lf) { Node *dn = nearest_node(P.x, P.z); fprintf(lf, "death %d net%d d%.0f node lvl%d cap%d type%d gh%.1f y%.1f\n", type, inv_net_frames, dist_total, dn ? dn->level : -1, dn ? dn->cap : -1, dn ? dn->type : -1, ground_height, P.y); fclose(lf); } }
#endif
    if (autopilot) {                                          /* bot runs keep the last death on the HUD for debugging */
        Node *cl = NULL; float cd = 1e9f;                     /* closest live element to the death point */
        for (int q = 0; q < MAXNODES; q++) {
            Node *c = &nodes[q]; if (!c->used) continue;
            float dx = c->x - P.x, dz = c->z - P.z, d2 = dx * dx + dz * dz;
            if (d2 < cd) { cd = d2; cl = c; }
        }
        int mask = 0, dang = 0;
        if (cl) for (int d = 0; d < 5; d++) if (cl->nb[d]) mask |= 1 << d;
        for (int q = 0; q < MAXNODES; q++) {                  /* links left pointing at freed elements */
            Node *c = &nodes[q]; if (!c->used) continue;
            for (int d = 0; d < 5; d++) if (c->nb[d] && !c->nb[d]->used) dang++;
        }
        Node *w = cl ? cl->nb[W_] : NULL;
#if DEBUG_HUD
        snprintf(last_death, sizeof last_death, "d%.0f h%d x%.0f z%.0f t%d at%.0f,%.0f W t%d at%.0f,%.0f nb%02x dang%d",
                 dist_total, P.heading, P.x, P.z, cl ? cl->type : -1, cl ? cl->x : 0.0f, cl ? cl->z : 0.0f,
                 w ? w->type : -1, w ? w->x : 0.0f, w ? w->z : 0.0f, mask, dang);
#endif
    }
    if (type == D_BURNT) say(S_SIZZLE, 0.9f); else if (type == D_FALL) say(S_SPLASH, 0.9f);   /* Kill: sizzle / splash / splat; the fall scream plays while falling */
    else if (type == D_EATEN) say(S_ROAR, 0.8f); else say(S_SPLAT, 0.9f);
}

static void do_stumble(void) {                                /* CharacterPlayer.Stumble */
    stumble_delay = 0;
    bonus_level = 1; coins_for_bonus = 0;
    if (P.dead) return;
    if (P.stumble_kill < 10.0f) { kill_player(D_EATEN); return; }
    P.vx *= 0.85f; P.vz *= 0.85f;
    P.stumbling = 1; P.t_stumble = 0;
    P.stumble_dur = run_speed() * 0.005f; if (P.stumble_dur > 0.5f) P.stumble_dur = 0.5f;
    P.stumble_kill = 0;
    cam_shake(1.0f, 1.5f, 1.0f);
    say(S_TRIP, 0.9f); say(S_MONKEYS, 0.8f); play(A_STUMBLE, 0, 0.1f);
}

static int do_jump(void) {
    if (P.jumping || P.stumbling || P.falling) return 0;
    float v = run_speed(); if (v < 80) v = 80; else if (v > 100) v = 100;
    P.jumping = 1; P.sliding = 0; P.vy = v;
    say(S_JUMP, 0.7f); play(A_JUMP, 0, 0.1f); return 1;
}
static int do_slide(void) {
    if (P.sliding || P.jumping || P.falling) return 0;
    P.sliding = 1; P.t_slide = 0; P.slide_dur = run_speed() * 0.007f; if (P.slide_dur > 0.75f) P.slide_dur = 0.75f;
    say(S_SLIDE, 0.7f); play(A_SLIDE0, 0, 0.1f); return 1;
}
static void turn_player(int left) {                           /* TurnLeft / TurnRight */
    float vx = P.vx, vz = P.vz;
    if (!P.jumping) say(S_FOOT_TURN, 0.7f);
    if (left) { P.heading = (P.heading + 3) & 3; P.vx = -vz; P.vz = vx; }
    else      { P.heading = (P.heading + 1) & 3; P.vx = vz; P.vz = -vx; }
}

static void handle_pacing(void) {                             /* GameController.HandlePacing, Temple level */
    float d = dist_total;
    if (d < 250.0f) {
        S.allow_coins = 1; S.min_coin_run = 12; S.max_coin_run = 5; S.allow_turns = 1; S.min_turn = 12;
        S.allow_holes = 1; S.allow_stumble = 1; S.allow_jump = 1; S.min_obst = 6;
    } else if (d < 500.0f) { S.min_coin_run = 10; S.min_turn = 10; S.min_obst = 5; }
    else if (d < 1000.0f) { S.min_coin_run = 9; S.min_turn = 8; S.allow_slide = 1; S.allow_flames = 1; S.min_obst = 4; S.double_obst = 0.05f; }
    else if (d < 1500.0f) { S.min_coin_run = 8; S.min_turn = 6; }
    else if (d < 2000.0f) { S.min_coin_run = 7; S.allow_narrows = 1; S.double_obst = 0.1f; S.min_turn = 5; S.min_obst = 3; }
    else if (d < 3250.0f) { S.min_coin_run = 6; S.double_obst = 0.15f; S.min_turn = 4; }
    else if (d < 4500.0f) { S.min_coin_run = 6; S.double_obst = 0.175f; S.min_turn = 3; }
    else { S.min_coin_run = 6; S.double_obst = 0.2f; S.min_turn = 2; S.min_obst = 2; }
    {                                                         /* ChangeLevel every DistanceToChange* metres */
        float need = path_level != LV_TEMPLE ? 250.0f : 450.0f;
        if (lvl_need_test > 0) need = lvl_need_test;
        if (dist_level > need) {
            dist_level = 0;
            if (range(0, 4) <= 2) {
                if (path_level == LV_PLANK) path_level = LV_TEMPLE;
                else if (path_level == LV_TEMPLE) path_level = range(0, 2) == 0 ? LV_PLANK : LV_CLIFF;
                else path_level = range(0, 2) != 0 ? LV_PLANK : LV_TEMPLE;
            }
        }
    }
    float to_section = d >= 4500 ? 750.0f : d >= 1000 && d < 1500 ? 850.0f : 1000.0f;
    if ((!S.fast_turn && dist_turn_section > to_section) || (S.fast_turn && dist_turn_section > 100.0f)) {
        dist_turn_section = 0;
        if (range(0, 4) <= 2) S.fast_turn = !S.fast_turn;
    }
    if (S.fast_turn) { S.min_turn = (int)(S.min_turn * 0.65f); if (S.min_turn < 2) S.min_turn = 2; S.min_coin_run = 0; }
}

/* PathElement.GetPathElementIfPointOverTutorialObstacle: the first piece with an obstacle or a turn whose centre is within a
 * 120-unit square of the player, searching the path from the root (the root also looks back past its origin) */
static Node *tut_find(Node *n, float px, float pz, int origin, int is_root, int depth) {
    if ((n->has_obst || is_turn_t(n->type)) && fabsf(px - n->x) <= 120.0f && fabsf(pz - n->z) <= 120.0f) return n;
    if (depth <= 0) return NULL;
    for (int d = N_; d <= W_; d++) {
        if ((d == origin && !is_root) || !n->nb[d]) continue;
        Node *f = tut_find(n->nb[d], px, pz, opposite(d), 0, depth - 1);
        if (f) return f;
    }
    return NULL;
}
/* GameController.HandleTutorialHints: once per obstacle / turn, arrows slide toward the move to make, with a swish each */
static void tut_hints(void) {
    if (!root) return;
    Node *t = tut_find(root, P.x, P.z, root_origin, 1, 12);
    if (!t || !t->tut_obst) return;
    t->tut_obst = 0;
    static const int ldir[5] = { 0, E_, S_, W_, N_ }, rdir[5] = { 0, W_, N_, E_, S_ };   /* GetPathLeft / GetPathRight by origin */
    Node *l = turn_left_ok(t, root_origin) ? t->nb[ldir[root_origin]] : NULL;
    Node *r = turn_right_ok(t, root_origin) ? t->nb[rdir[root_origin]] : NULL;
    if (l && !l->has_obst) { hint_add(H_ARR[0], 20, 0, -300, 0); say(S_SWISH, 1.0f); }
    if (r && !r->has_obst) { hint_add(H_ARR[1], -20, 0, 300, 0); say(S_SWISH, 1.0f); }
    if (t->has_obst && t->obst != OB_NARROW) {
        if (t->obst == OB_SLIDE || t->obst == OB_FLAME) hint_add(H_ARR[3], 0, 40, 0, -300);
        else hint_add(H_ARR[2], 0, -40, 0, 300);
        say(S_SWISH, 1.0f);
    }
}

static void unpause(void) { paused = 0; in_countdown = 1; cd_t = 0.1f; cd_sound = 0; play_coin(0.5f); }   /* GameController.Unpause: 3-2-1 first */
static void pause_update(const Input *in) {                   /* PauseMenu: UP/DOWN choose, X select, START/O resume */
    if (pause_confirm) {
        if (in->pressed & PSP_CTRL_CROSS) {
            paused = 0;
            if (pause_confirm == 1) { tut_begin(); reset_game(); } else { tut_begin(); reset_game(); in_title = 1; title_t = 8.0f; title_menu_t = 0.0f; }   /* NewGameClicked / MainMenuClicked (SnapMainMenu: no sweep) */
            pause_confirm = 0;
        } else if (in->pressed & PSP_CTRL_CIRCLE) pause_confirm = 0;
        return;
    }
    if (in->pressed & PSP_CTRL_UP) pause_sel = (pause_sel + 2) % 3;
    if (in->pressed & PSP_CTRL_DOWN) pause_sel = (pause_sel + 1) % 3;
    if (in->pressed & (PSP_CTRL_START | PSP_CTRL_CIRCLE)) { unpause(); return; }
    if (in->pressed & PSP_CTRL_CROSS) {
        if (pause_sel == 0) unpause(); else pause_confirm = pause_sel;
    }
}

/* ---- Store (StoreGUI / StoreItem): power-ups with upgrade levels, single-use items and characters. Prices and texts are
 * the original ones (RecordManager.GetPriceForUpgradeType, Strings.txt). Wallpapers and ad removal are not ported. ---- */
enum { K_PU, K_UTIL, K_CHAR };                                /* row kinds; arg = store_lv index / util index / character index */
typedef struct { int kind, arg, icon; const char *name; } StoreRow;
static const StoreRow store_rows[] = {
    { K_PU, 0, 0, "Coin Magnet" }, { K_PU, 1, 1, "Invisibility" }, { K_PU, 2, 2, "Mega Coin" }, { K_PU, 3, 3, "Boost" }, { K_PU, 4, 8, "Coin Value" },
    { K_UTIL, 0, 4, "Angel Wings" }, { K_UTIL, 1, 5, "Head Start" }, { K_UTIL, 2, 6, "Mega Head Start" }, { K_UTIL, 3, 7, "Perma-Wings" },
    { K_CHAR, 0, 9, "Guy Dangerous" }, { K_CHAR, 1, 10, "Scarlett Fox" }, { K_CHAR, 2, 11, "Barry Bones" }, { K_CHAR, 3, 12, "Karma Lee" },
    { K_CHAR, 4, 13, "Montana Smith" }, { K_CHAR, 5, 14, "Francisco Montoya" }, { K_CHAR, 6, 15, "Zack Wonder" },
};
#define STORE_ROWS ((int)(sizeof store_rows / sizeof store_rows[0]))
#define STORE_VIS 5
static const int store_price[6] = { 250, 1000, 2500, 5000, 7500, 25000 };
static const char *store_desc[5][8] = {
    { "Enable the Coin Magnet powerup.", "Make Coin Magnet last longer.", "Coin Magnet doubles coin value.", "Make Coin Magnet last longer.",
      "Coin Magnet triples coin value.", "Allow disabling Coin Magnet.", "Coin Magnet fully upgraded!", "Coin Magnet is disabled." },
    { "Enable the Invisibility powerup.", "Make Invisibility last longer.", "Make Invisibility last longer.", "Make Invisibility last longer.",
      "Make Invisibility last longer.", "Allow disabling Invisibility.", "Invisibility fully upgraded!", "Invisibility is disabled." },
    { "Enable the 50 Coin powerup.", "Increase Mega Coin to 75 coins.", "Increase Mega Coin to 100 coins.", "Increase Mega Coin to 125 coins.",
      "Increase Mega Coin to 150 coins.", "Allow disabling Mega Coin.", "Mega Coin fully upgraded!", "Mega Coin is disabled." },
    { "Enable the 250m Boost powerup.", "Increase Boost to 375m.", "Increase Boost to 500m.", "Increase Boost to 625m.",
      "Increase Boost to 750m.", "Allow disabling Boost.", "Boost fully upgraded!", "Boost is disabled." },
    { "Double Value coins after 1500m.", "Double Value coins after 1000m.", "Triple Value coins after 3000m.", "Triple Value coins after 2500m.",
      "Triple Value coins after 2000m.", "Coin Values fully upgraded!" },
};
static const int util_price[4] = { 500, 2500, 10000, 10000 };   /* Angel Wings, Head Start, Mega Head Start, Perma-Wings */
static const char *util_desc[4] = { "When active you resurrect immediately after death.", "Boost ahead 1000m at the start of the game.",
                                    "Mega Boost ahead 2500m at the start.", "Wings on from the start; last until you die." };
static const int char_price[7] = { 0, 10000, 10000, 25000, 25000, 25000, 25000 };
static const char *char_desc[7][2] = {
    { "Unlock Guy Dangerous, just your average explorer.", "Guy Dangerous, just your average explorer." },
    { "Unlock Scarlett Fox, the cunning escape artist.", "Scarlett Fox, the cunning escape artist." },
    { "Unlock Barry Bones, a city cop with an attitude.", "Barry Bones, a city cop with an attitude." },
    { "Unlock Karma Lee, fastest legs in the East.", "Karma Lee, the fastest legs in the Far East." },
    { "Unlock Montana Smith, 2nd greatest explorer.", "Montana Smith, 2nd greatest explorer ever." },
    { "Unlock Francisco Montoya, the conquistador.", "Francisco Montoya, the conquistador." },
    { "Unlock Zack Wonder, football star.", "Zack Wonder, football star." },
};
static void store_icon(int cell, int x, int y, unsigned int col) {
    if (!store_tex || !store_tex->ok) return;
    typedef struct { short u, v; unsigned int c; short x, y, z; } IconVert;
    gfx_bind_texture(store_tex);
    sceGuDisable(GU_DEPTH_TEST); sceGuDisable(GU_FOG);
    IconVert *v = sceGuGetMemory(2 * sizeof(IconVert));
    int u0 = (cell % 8) * 40 + 2, v0 = (cell / 8) * 64 + 2;
    v[0] = (IconVert){ (short)u0, (short)v0, col, (short)x, (short)y, 0 };
    v[1] = (IconVert){ (short)(u0 + 36), (short)(v0 + 36), col, (short)(x + 36), (short)(y + 36), 0 };
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, NULL, v);
}
static void store_flash(const char *m) { store_msg = m; store_msg_t = 120; }
static void store_buy_inner(int r) {
    const StoreRow *w = &store_rows[r];
    if (w->kind == K_UTIL) {                                  /* single use: Angel Wings, Head Start, Mega Head Start, Perma-Wings */
        if (st_bank < util_price[w->arg]) { store_flash("Not Enough Coins!"); return; }
        st_bank -= util_price[w->arg];
        if (w->arg == 0) wing_count++; else store_util[w->arg - 1]++;
        save_write(); return;
    }
    if (w->kind == K_CHAR) {                                  /* unlock, then ACTIVATE */
        int c = w->arg;
        if (!(char_owned & (1 << c))) {
            if (st_bank < char_price[c]) { store_flash("Not Enough Coins!"); return; }
            st_bank -= char_price[c]; char_owned |= 1 << c;
        }
        char_active = c; death_preload(c); save_write(); return;   /* its death pictures load here, not at the next run's start */
    }
    int i = w->arg, l = store_lv[i];                          /* power-up levels */
    if (i == 4 && l >= 5) return;                             /* Coin Value has no disable step */
    if (l >= 6) { store_lv[i] = l == 6 ? 7 : 6; save_write(); return; }   /* ENABLE / DISABLE once fully upgraded */
    if (st_bank < store_price[l]) { store_flash("Not Enough Coins!"); return; }
    st_bank -= store_price[l]; store_lv[i]++; save_write();
}
static void store_buy(int r) { int b0 = st_bank; store_buy_inner(r); if (st_bank < b0) say(S_CASH, 0.8f); }   /* cash register on a purchase */
/* Menu lists: a held UP / DOWN repeats (after 0.35 s, then every 0.08 s). Called once per update tick. */
static int nav_repeat(const Input *in, unsigned int mask) {
    static unsigned int held; static float t;
    if (in->pressed & mask) { held = in->pressed & mask; t = 0.0f; return 1; }
    if (!(in->held & held)) { held = 0; return 0; }
    t += STEP;
    if (t >= 0.35f) { t -= 0.08f; return 1; }
    return 0;
}
static void store_update(const Input *in) {
    if (store_msg_t > 0) store_msg_t--;
    int nav = nav_repeat(in, PSP_CTRL_UP | PSP_CTRL_DOWN);
    if (nav && (in->held & PSP_CTRL_UP) && store_sel > 0) store_sel--;
    if (nav && (in->held & PSP_CTRL_DOWN) && store_sel < STORE_ROWS - 1) store_sel++;
    if (in->pressed & PSP_CTRL_LTRIGGER) store_sel = store_sel > STORE_VIS ? store_sel - STORE_VIS : 0;
    if (in->pressed & PSP_CTRL_RTRIGGER) store_sel = store_sel + STORE_VIS < STORE_ROWS ? store_sel + STORE_VIS : STORE_ROWS - 1;
    if (store_sel < store_top) store_top = store_sel;
    if (store_sel >= store_top + STORE_VIS) store_top = store_sel - STORE_VIS + 1;
    if (in->pressed & PSP_CTRL_CROSS) store_buy(store_sel);
    if (in->pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_START)) { in_store = 0; save_write(); }
}
static void store_render(void) {
    gfx_begin(BG_SCREEN);
    static const char *sect[3] = { "POWERUPS", "UTILITIES", "CHARACTERS" };
    ui_text_ex(F_ARTY, 1, 240, 4, 1.0f, COL_GOLD, "Store");
    ui_text_ex(F_WHITE, 0, 14, 20, 0.45f, COL_DIM, "%s", sect[store_rows[store_sel].kind]);
    ui_sprite(U_COIN, 330, 8, COL_W);
    ui_text_ex(F_ARTY, 2, 472, 10, 0.7f, COL_W, "%d", st_bank);
    for (int i = store_top; i < STORE_ROWS && i < store_top + STORE_VIS; i++) {
        const StoreRow *w = &store_rows[i];
        int y = 46 + (i - store_top) * 41, sel = i == store_sel;
        gfx_rect(8, y, 464, 37, sel ? 0xff3a2a14 : 0xff1c160c);
        if (sel) ui_text_ex(F_ARTY, 0, 12, y + 2, 0.8f, COL_W, ">");
        unsigned icol = (w->kind == K_PU && w->arg < 4 && store_lv[w->arg] == 7) ? 0x80ffffff :
                        (w->kind == K_CHAR && !(char_owned & (1 << w->arg))) ? 0xff808080 : 0xffffffff;
        store_icon(w->icon, 32, y, icol);
        ui_text_ex(F_ARTY, 0, 76, y + 1, 0.6f, COL_GOLD, "%s", w->name);
        const char *btn = ""; int price = 0;
        if (w->kind == K_UTIL) {
            ui_text_ex(F_WHITE, 0, 76, y + 21, 0.4f, COL_CREAM, "%s", util_desc[w->arg]);
            btn = "SINGLE USE"; price = util_price[w->arg];
            ui_text_ex(F_WHITE, 2, 340, y + 2, 0.45f, COL_DIM, "Owned: %d", w->arg == 0 ? wing_count : store_util[w->arg - 1]);
        } else if (w->kind == K_CHAR) {
            int own = (char_owned >> w->arg) & 1;
            ui_text_ex(F_WHITE, 0, 76, y + 21, 0.4f, COL_CREAM, "%s", char_desc[w->arg][own]);
            if (!own) { btn = "UNLOCK"; price = char_price[w->arg]; }
            else btn = char_active == w->arg ? "CURRENTLY ACTIVE" : "ACTIVATE";
        } else {
            int l = store_lv[w->arg];
            ui_text_ex(F_WHITE, 0, 76, y + 21, 0.4f, COL_CREAM, "%s", store_desc[w->arg][l]);
            for (int k = 0; k < 5; k++)                       /* progress pips */
                gfx_rect(232 + k * 22, y + 6, 18, 8, k < (l > 5 ? 5 : l) ? (l == 7 ? 0xff606060 : 0xff40c0ff) : 0xff2c3c4c);
            if (w->arg == 4 && l >= 5) btn = "MAXED";
            else if (l < 6) { btn = l == 0 ? (w->arg == 4 ? "UPGRADE" : "UNLOCK") : "UPGRADE"; price = store_price[l]; }
            else btn = l == 6 ? "DISABLE" : "ENABLE";
        }
        ui_text_ex(F_ARTY, 2, 468, y + 1, 0.5f, sel ? COL_W : 0xffb0b0b0, "%s", btn);
        if (price) ui_text_ex(F_WHITE, 2, 468, y + 21, 0.42f, st_bank >= price ? COL_GOLD : 0xff8080ff, "%d coins", price);
    }
    if (store_top > 0) ui_text_ex(F_ARTY, 2, 472, 24, 0.5f, COL_DIM, "^");
    if (store_top + STORE_VIS < STORE_ROWS) ui_text_ex(F_ARTY, 2, 472, 250, 0.5f, COL_DIM, "v");
    if (store_msg_t > 0) ui_text_ex(F_ARTY, 1, 240, 252, 0.6f, 0xff8080ff, "%s", store_msg);
    else ui_hint("{UD} Choose    {L}{R} Page    {X} Buy    {O} Back");
    gfx_end();
}

static unsigned prof_gen_us;   /* perf: path pruning + generation in the latest update */
static void update(float dt, const Input *in) {
#if TEST_HOOKS
    { static int md = -1; static float mt; if (md < 0) { FILE *f = fopen("musdump.txt", "r"); md = f ? 1 : 0; if (f) fclose(f); }
      if (md == 1 && (mt += dt) > 8.0f) { md = 2; static short b[65536]; int n = audio_music_peek(b, 32768);
          FILE *o = fopen("musdump.raw", "wb"); if (o) { fwrite(b, 4, n, o); fclose(o); } } }   /* musdump.txt: 8 s in, save the newest music */
#endif
    save_pump();
    int woke_now = engine_take_wake();                        /* taken every update, so a wake on a menu does not pause the next run */
    if (freeze_at >= 0 && game_time >= freeze_at && !in_title && !in_store) return;
    sim_steps++;
    music_set((in_title || in_objectives || in_stats || in_options || in_store) ? 0 : paused ? -1 : 1);
    audio_loops(dt);
    if (!paused && !in_countdown) {
        fx_clock += dt; since_power += dt;
        if (P.inv_t > 0 && P.inv_t <= 2.5f) { net_a -= dt * 2.0f; if (net_a <= 0) net_a = 1.0f; } else net_a = 1.0f;   /* GameController.HandleInvincibility */
        if (dust_t >= 0) { dust_t += dt; if (dust_t >= 0.3f) dust_t = P.sliding ? 0.0f : -1.0f; }
        else if (P.sliding) dust_t = 0;                       /* DustSprite is enabled for as long as the slide lasts */
        if (pk_t >= 0) { pk_t += dt; if (pk_t >= 7.0f / 15.0f) pk_t = -1.0f; }
    }
    if (!paused && !in_countdown) for (int i = 0; i < 48; i++) {
        GPart *g = &gp[i]; if (g->age >= g->life) continue;
        if (g->delay > 0) { g->delay -= dt; continue; }
        g->age += dt; g->x += g->vx * dt; g->y += g->vy * dt; if (g->grav) g->vy -= 1500.0f * dt;
    }
    static int script_frame; static Input script;             /* bot mode 7: scripted START / DOWN / X presses to test the pause menu */
    if (autopilot == 8) {                                    /* title, options (changes), back, then play */
        script_frame++; script = *in; script.pressed = 0;
        if (script_frame == 10) script.pressed |= PSP_CTRL_START;          /* skip the opening camera sweep */
        if (script_frame == 30 || script_frame == 45 || script_frame == 60) script.pressed |= PSP_CTRL_DOWN;
        if (script_frame == 90) script.pressed |= PSP_CTRL_CROSS;          /* open OPTIONS */
        if (script_frame == 300) script.pressed |= PSP_CTRL_RIGHT;         /* sound 75 -> 80 */
        if (script_frame == 360) script.pressed |= PSP_CTRL_DOWN;
        if (script_frame == 420) script.pressed |= PSP_CTRL_LEFT;          /* music 50 -> 45 */
        if (script_frame == 480) script.pressed |= PSP_CTRL_DOWN;
        if (script_frame == 540) script.pressed |= PSP_CTRL_RIGHT;         /* tutorial OFF */
        if (script_frame == 2400) script.pressed |= PSP_CTRL_CIRCLE;       /* back to the title */
        if (script_frame == 2460) script.pressed |= PSP_CTRL_UP;
        if (script_frame == 2520) script.pressed |= PSP_CTRL_UP;
        if (script_frame == 2580) script.pressed |= PSP_CTRL_CROSS;        /* play */
        in = &script;
    }
    if ((autopilot == 7 || autopilot == 10 || autopilot == 11) && !in_title) {
        script_frame++; script = *in; script.pressed = 0;
        if (autopilot == 7) {
            if (script_frame == 300) script.pressed |= PSP_CTRL_START;      /* pause at about 5 s */
            if (script_frame == 900) script.pressed |= PSP_CTRL_DOWN;       /* select NEW GAME */
            if (script_frame == 960) script.pressed |= PSP_CTRL_CROSS;      /* ask to confirm */
            if (script_frame == 1020) script.pressed |= PSP_CTRL_CROSS;     /* confirm: new run */
        } else if (autopilot == 10) {                                       /* RESUME: pause, X on RESUME, run on */
            if (script_frame == 300) script.pressed |= PSP_CTRL_START;
            if (script_frame == 360) script.pressed |= PSP_CTRL_CROSS;
        } else {                                                            /* MAIN MENU: pause, DOWN twice, X, X confirms */
            if (script_frame == 300) script.pressed |= PSP_CTRL_START;
            if (script_frame == 360) script.pressed |= PSP_CTRL_DOWN;
            if (script_frame == 420) script.pressed |= PSP_CTRL_DOWN;
            if (script_frame == 480) script.pressed |= PSP_CTRL_CROSS;
            if (script_frame == 540) script.pressed |= PSP_CTRL_CROSS;
        }
        in = &script;
    }
    if (in_options) {                                         /* OptionsGUI: UP/DOWN choose, LEFT/RIGHT change, O back */
        if ((in->pressed & PSP_CTRL_UP) && opt_sel > 0) opt_sel--;
        if ((in->pressed & PSP_CTRL_DOWN) && opt_sel < 3) opt_sel++;
        int d = (in->pressed & PSP_CTRL_RIGHT) ? 1 : (in->pressed & PSP_CTRL_LEFT) ? -1 : 0;
        if (d && opt_sel == 0) { opt_sfx += 5 * d; if (opt_sfx < 0) opt_sfx = 0; if (opt_sfx > 100) opt_sfx = 100; }
        if (d && opt_sel == 1) { opt_music += 5 * d; if (opt_music < 0) opt_music = 0; if (opt_music > 100) opt_music = 100; }
        if (d && opt_sel == 2) opt_tutorial = !opt_tutorial;
        if (d && opt_sel == 3) opt_bar = !opt_bar;
        if (in->pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_START)) { in_options = 0; save_write(); mus_cur = -1; }   /* restart the track at the new volume */
        return;
    }
    if (in_store) { store_update(in); return; }
    if (in_stats) {                                           /* StatsGUI: O back to the title */
        if (in->pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_START)) in_stats = 0;
        return;
    }
    if (in_objectives) {                                      /* ObjectivesGUI: UP/DOWN scroll, O back to the title */
        int maxtop = obj_count_visible() - OBJ_PAGE; if (maxtop < 0) maxtop = 0;
        int nav = nav_repeat(in, PSP_CTRL_UP | PSP_CTRL_DOWN);
        if (nav && (in->held & PSP_CTRL_UP)) obj_top--;
        if (nav && (in->held & PSP_CTRL_DOWN)) obj_top++;
        if (in->pressed & PSP_CTRL_LTRIGGER) obj_top -= OBJ_PAGE;   /* L / R: a page at a time */
        if (in->pressed & PSP_CTRL_RTRIGGER) obj_top += OBJ_PAGE;
        if (obj_top < 0) obj_top = 0;
        if (obj_top > maxtop) obj_top = maxtop;
        if (in->pressed & (PSP_CTRL_CIRCLE | PSP_CTRL_START)) in_objectives = 0;
        return;
    }
    if (in_title) {                                           /* title screen: UP/DOWN choose, X opens the choice */
        anim_update(&ap, dt * 0.65f);                         /* the held runner plays Run in place behind the menu */
        if (title_t < 8.0f) {                                 /* sweep: any button snaps to the end (SetMainMenuAniatmion(true)) */
            title_t += dt;
            if (in->pressed) title_t = 8.0f;
            return;
        }
        if (title_menu_t < 1.0f) { title_menu_t += dt; if (title_menu_t < 0.25f) return; }   /* MainMenuGUI.FadeIn(0, 0.25) */
        int tp = 0; while (title_order[tp] != title_sel) tp++;   /* vertical list (title_order), wraps around */
        if (in->pressed & PSP_CTRL_UP) { title_sel = title_order[(tp + 4) % 5]; say(S_SWISH, 0.35f); }
        if (in->pressed & PSP_CTRL_DOWN) { title_sel = title_order[(tp + 1) % 5]; say(S_SWISH, 0.35f); }
        if (in->pressed & PSP_CTRL_START) title_sel = 1;     /* START always plays */
        if (in->pressed & (PSP_CTRL_CROSS | PSP_CTRL_START)) {
            if (title_sel == 4) { in_store = 1; store_sel = 0; return; }
            if (title_sel == 1) { in_title = 0; title_sel = 1; tut_begin(); reset_game(); }
            else if (title_sel == 0) { in_objectives = 1; obj_top = 0; }
            else if (title_sel == 2) in_stats = 1;
            else { in_options = 1; opt_sel = 0; }
        }
        return;
    }
    if (woke_now && !P.dead && !paused) { paused = 1; pause_sel = 0; pause_confirm = 0; }   /* woke from sleep: the run waits on the pause menu */
    if (paused) { pause_update(in); return; }
    if (in_countdown) {                                       /* HandleCountDown: the world stays frozen for ~3 s, a coin tick at 3, 2 and 1 */
        if (cd_t < 0) { cd_t += dt; if (cd_t >= 0) { cd_t = 0.1f; play_coin(0.5f); } return; }   /* resurrect glide still running */
        cd_t += dt;
        if (cd_t > 1.0f && cd_sound < 1) { cd_sound = 1; play_coin(0.5f); }
        else if (cd_t > 2.0f && cd_sound < 2) { cd_sound = 2; play_coin(0.5f); }
        if (cd_t > 3.0f) { in_countdown = 0; cd_resurrect = 0; }
        return;
    }
    if ((in->pressed & PSP_CTRL_START) && !P.dead) { paused = 1; pause_sel = 0; pause_confirm = 0; return; }
    if (autopilot && (in->pressed & PSP_CTRL_SELECT)) { reset_game(); return; }   /* dev aid for bot captures */
#if TEST_HOOKS
    if (autopilot == 3 && wing_count > 0 && !wing_on && game_time > 1.5f) wings_use();   /* test: bot 3 never dodges, so the wings get used up on the first obstacle */
#endif
    spin += dt * 4.0f; if (shake > 0) { shake -= dt * shake_damp; shake_t += dt; if (shake_t > shake_dur) shake = 0; }
    game_time += dt;
    if (!hs_pop_done && !tut_mode && st_best_score > 0 && score > st_best_score) { hs_pop_done = 1; hs_pop_t = 2.0f; say(S_WOOHOO, 1.0f); }   /* beat the best score during the run */
    if (hs_pop_t > 0) hs_pop_t -= dt;
    if (pop_t > 0) pop_t -= dt;
    if (mb_t >= 0) { mb_t += dt; if (mb_t > 2.25f) mb_t = -1.0f; }
#if TEST_HOOKS
    { static float qa = -2; static int qp; if (qa < -1) { FILE *f = fopen("quitat.txt", "r"); qa = -1; if (f) { if (fscanf(f, "%f %d", &qa, &qp) < 1) qa = -1; fclose(f); } }
      if (qa > 0 && game_time >= qa) { qa = -1; if (qp) sd_pending = 1;   /* "T 1": a save is waiting (as after a mid-run Head Start) */
          int a = autopilot; autopilot = 0; run_save(); autopilot = a; engine_quit(); return; } }   /* quitat.txt: HOME > quit at this time */
#endif
    if (!P.dead && !intro) {                                  /* MessageBoard.Update */
        int d = (int)dist_total, step = 0;
        if (d < 1249 && d >= mb_last + 250) step = 250; else if (d >= mb_last + 500) step = 500;
        if (step) { mb_last += step; snprintf(mb_txt, sizeof mb_txt, "%dm", mb_last); mb_t = 0.0f; say(S_SWISH, 1.0f); }
#if TEST_HOOKS
        { static int mbv = -1; if (mbv < 0) { FILE *f = fopen("mbview.txt", "r"); mbv = f ? 1 : 0; if (f) fclose(f); }
          if (mbv && step) freeze_at = game_time + 0.6f; }   /* mbview.txt: freeze with each new board on screen */
#endif
    }
    for (int i = 0; i < 4; i++) if (hints[i].fr >= 0 && hints[i].age < 0.75f) { Hint *h = &hints[i]; h->age += dt; h->x += h->vx * dt; h->y += h->vy * dt; }
    if (bonus_ban_t > 0) { bonus_ban_t -= dt; if (bonus_ban_t <= 0 && bonus_ban_lv >= 2) { spawn_sparks(); add_score(bonus_acc); bonus_acc = 0; say(S_SWISH, 1.0f); say(S_BLAST, 1.0f); } }
    if (sparks_on) { int live = 0; for (int i = 0; i < 25; i++) { Spark *k = &sparks[i]; if (k->age < k->life + k->delay) { k->age += dt; live = 1; } } if (!live) sparks_on = 0; }
#if TEST_HOOKS
    {   /* pose.txt: 's' holds the slide, 'j' keeps jumping, so captures can show each character's clips */
        static int pose = -1;
        if (pose < 0) { FILE *pf = fopen("pose.txt", "r"); pose = pf ? fgetc(pf) : 0; if (pf) fclose(pf); }
        if (pose && !intro && !P.dead && game_time > 3.0f) {
            if (pose == 's') { if (!P.sliding) do_slide(); P.t_slide = 0.2f; }
            else if (pose == 'j') do_jump();
            else if (pose == 'u') unpause();                          /* the 3-2-1 countdown, over and over */
            else if (pose == 'd') { if (dust_t < 0) dust_t = 0; }   /* landing dust on repeat */
            else if (pose == 'c') { static float ct; static int cn; ct += dt; if (ct > 0.25f) { ct = 0; if (++cn % 8 == 0) gp_mega(); else gp_coin(1 + cn % 3); } }   /* GUI coin particles */
            else if (pose == 'm') { P.vac_t = 20.0f; static float mt; mt += dt; if (mt > 1.0f) { mt = 0; pk_t = 0; } }   /* magnet ring + pickup burst */
            else if (pose == 'h') { static float ht; ht += dt; if (ht > 0.5f) { ht = 0; hint_add(H_ARR[0], 20, 0, -300, 0); hint_add(H_ARR[1], -20, 0, 300, 0); hint_add(H_ARR[2], 0, -40, 0, 300); hint_add(H_ARR[3], 0, 40, 0, -300); } }   /* hint arrows on repeat */
            else if (pose == 't') { if (tut_mode) { tut_id = 3; tut_t = 2.0f + fmodf(game_time, 0.9f); } }   /* hold the tilt instructions on screen */
            else if (pose == 'n') { if (pop_t <= 0) { pop_fr = U_NICE; pop_t = 2.0f; } }   /* "Nice job" on repeat */
            else if (pose == 'k') { static float kt; kt += dt; if (kt > 1.2f) { kt = 0; spawn_sparks(); } }   /* sparkle burst every 1.2 s */
        }
    }
#endif
    { static const float dd[6] = { 1e9f, 1500, 1000, 1000, 1000, 1000 }, tt[6] = { 1e9f, 1e9f, 1e9f, 3000, 2500, 2000 };   /* Coin Value levels */
      int cl = store_lv[4] > 5 ? 5 : store_lv[4]; coin_dbl = dist_total >= dd[cl]; coin_tri = dist_total >= tt[cl]; }
    if (wing_on) { wing_t -= dt; if (wing_t <= 0) wing_on = 0; }
    if (autopilot == 9 && game_time > 3.2f && game_time < 3.3f) wings_use();   /* test hook: wings are on before the first death */
    if (autopilot == 9 && game_time > 3.6f && game_time < 3.7f) kill_player(D_FALL);   /* test hook: a death while the wings are on must be absorbed */
    if (wing_recharge > 0 && !(wing_on && wing_t > 1000.0f)) { wing_recharge -= dt;   /* no recharge while Perma-Wings are on */ if (wing_recharge <= 0) { wing_recharge = 0; if (wing_count > 0) say(S_RECHARGED, 0.75f); } }
    if (intro && game_time > 3.0f && !(hs_show && game_time < 40.0f)) intro = 0;   /* hs_show: test hook holds the intro so the start buttons can be captured */
    if ((!autopilot || hs_test) && !tut_mode && !intro && !P.dead && !P.falling && dist_total > 25.0f && dist_total < 100.0f) {   /* GameController.UseHeadStart/UseHeadStartMega/UsePermaWings: only between 25 and 100 units */
        static Input hin; hin = *in; if (hs_test == 1) hin.pressed |= PSP_CTRL_TRIANGLE | PSP_CTRL_CIRCLE; else if (hs_test == 2) hin.pressed |= PSP_CTRL_SELECT;   /* test hook: hs.txt */
        in = &hin;
        if ((in->pressed & PSP_CTRL_TRIANGLE) && store_util[0] > 0 && !P.has_boost) { store_util[0]--; used_headstart = 1; used_powers = 1; say(S_BONUS, 0.9f); start_boost(950.0f - dist_total); save_write(); }
        if ((in->pressed & PSP_CTRL_SELECT) && store_util[1] > 0 && !P.has_boost) { store_util[1]--; used_headstart = 1; used_powers = 1; say(S_BONUS, 0.9f); start_boost(2350.0f - dist_total); save_write(); }
        if ((in->pressed & PSP_CTRL_CIRCLE) && store_util[2] > 0 && !wing_on) { hin.pressed &= ~PSP_CTRL_CIRCLE;   /* not also an angel-wings press */ store_util[2]--; used_powers = 1; wing_on = 1; wing_t = 9999.0f; say(S_BONUS, 0.9f); say(S_WINGS, 0.75f); save_write(); }
    }
    if (tut_mode && !intro) {
        tut_t += dt;
        if (tut_id >= 5 && tut_t >= 3.0f + tut_extra) {       /* finished: the tutorial turns itself off and the run goes on normally */
            tut_mode = 0; opt_tutorial = 0; save_write();
            statics_start(); dist_total = dist_level = dist_turn_section = 0; path_level = LV_TEMPLE;
        }
    }
#if TEST_HOOKS
    {   static int capv = -1; if (capv < 0) { FILE *cf = fopen("capview.txt", "r"); capv = cf ? fgetc(cf) - '0' : 0; if (cf) fclose(cf); }
        if (capv > 0 && root && !P.dead) {                    /* capview.txt n: freeze about 70 units before the n-th cap (1 = first) */
            int fd = P.heading == 0 ? N_ : P.heading == 1 ? E_ : P.heading == 2 ? S_ : W_;
            Node *a = root->nb[fd]; Node *b = a ? a->nb[fd] : NULL;
            static Node *seen; static int count;
            Node *cp = (a && (a->cap || a->level != root->level)) ? a : (b && a && (b->cap || b->level != a->level)) ? b : NULL;   /* a cap or a level change ahead */
            if (cp && cp != seen) { seen = cp; count++; FILE *lf = fopen("caps.txt", "a"); if (lf) { Node *nx = cp->nb[fd]; fprintf(lf, "cap%d kind%d level%d -> %d d%.0f\n", count, cp->cap, cp->level, nx ? nx->level : -1, dist_total); fclose(lf); } if (count == capv) freeze_at = game_time + (cp == a ? 0.05f : 0.35f); }
        }
    }
#endif
    if (P.dead) {                                             /* death: bot restarts itself, player presses X */
        P.t_dead += dt;
        if (autopilot == 9 && P.t_dead > 2.0f) { in_objectives = 1; obj_top = 0; return; }   /* test hook: look at the objectives after a death */
        if (autopilot != 3) {
            if (tut_mode && P.t_dead > 2.0f) reset_game();               /* EndGame(2, autoRestart): the section starts again */
            else if (autopilot && autopilot != 5 && P.t_dead > 2.5f) reset_game();   /* 5 holds the death screen for review */
            else if (!autopilot && P.t_dead > 1.5f && (in->pressed & (PSP_CTRL_CROSS | PSP_CTRL_START))) reset_game();
            else if (!autopilot && P.t_dead > 1.5f && (in->pressed & PSP_CTRL_CIRCLE)) { tut_begin(); reset_game(); in_title = 1; title_t = 8.0f; title_menu_t = 0.0f; }   /* back to the main menu */
        }
        return;
    }
    int hold = intro && game_time <= 1.0f;

    /* ---- raw input -> buffered intents (GameInput) ---- */
    Input bot = *in; bt += dt;
    Node *nn = nearest_node(P.x, P.z);
    dbg_along = 9999.0f;
    if (autopilot && !hold && nn) {                           /* test bot; modes: 1 clear all, 2 ignore trip roots, 3 stumble twice, 4 never turn, 5 do nothing */
        if (autopilot == 3 && ((bt > 4.0f && bt < 4.03f) || (bt > 6.0f && bt < 6.03f))) bot.pressed |= PSP_CTRL_TRIANGLE;
        if (autopilot <= 4 || (autopilot >= 6 && autopilot <= 8) || autopilot == 10 || autopilot == 11) {                  /* 6 = clear obstacles and jump for power-ups; 7 = same, plus a scripted pause; 8 = title and objectives script */
            Node *n = nn; int o = opposite(P.heading == 0 ? N_ : P.heading == 1 ? E_ : P.heading == 2 ? S_ : W_);
            int fdir = P.heading == 0 ? N_ : P.heading == 1 ? E_ : P.heading == 2 ? S_ : W_;
            float sp = run_speed();
            for (int k = 0; k < 4 && n; k++) {
                float along = (n->x - P.x) * FX[P.heading] + (n->z - P.z) * FZ[P.heading];
                if (is_turn_t(n->type) && autopilot != 4) {
                    static float bot_turn_at = -1; if (bot_turn_at < 0) { FILE *tf = fopen("turnearly.txt", "r"); bot_turn_at = tf ? 30.0f : 8.0f; if (tf) fclose(tf); }   /* test hook: press turns early */
                    if (along < bot_turn_at && along > -8.0f && n != last_turn) {
                        int ro = opposite(fdir);
                        if (turn_left_ok(n, ro)) bot.pressed |= PSP_CTRL_LEFT; else if (turn_right_ok(n, ro)) bot.pressed |= PSP_CTRL_RIGHT;
                    }
                } else if (n->nb[fdir] && (lvl_h(n->nb[fdir]->level) > lvl_h(n->level) || (n->cap && n->nb[fdir]->cap)) && autopilot != 5) {   /* step up, or a cap A -> cap B gap: jump */
                    float edge = n->cap ? along : along + 30.0f;       /* a cap drops away from its middle; otherwise the wall is at the far edge */
                    float win = n->cap && n->nb[fdir]->cap ? 8.0f : sp * 0.15f;   /* the 60-unit gap needs a jump from the very edge */
                    if (edge > -3.0f && edge < win) bot.pressed |= PSP_CTRL_CROSS;
                } else if (n->has_obst && along > -5.0f) {
                    if (n->obst == OB_HOLE && along - 25.0f < sp * 0.12f) bot.pressed |= PSP_CTRL_CROSS;
                    else if (n->obst == OB_JUMP && along < sp * 0.36f) bot.pressed |= PSP_CTRL_CROSS;
                    else if (n->obst == OB_STUMBLE && autopilot == 1 && along < sp * 0.36f) bot.pressed |= PSP_CTRL_CROSS;
                    else if (n->obst == OB_SLIDE && along < sp * 0.25f) bot.pressed |= PSP_CTRL_SQUARE;
                    else if (n->obst == OB_FLAME && along < sp * 0.36f) bot.pressed |= PSP_CTRL_CROSS;
                    else if (n->obst == OB_HOLE && is_hole_t(n->type) && n->type != PT_HOLEV && n->type != PT_HOLEH && along < sp * 0.5f) bot.pressed |= PSP_CTRL_CROSS;
                }
                n = n->nb[fdir]; (void)o;
            }
            if (inv_hook) bot.pressed &= ~(PSP_CTRL_CROSS | PSP_CTRL_SQUARE);   /* inv.txt: turns only, the nets must carry the runner */
            if (autopilot == 6) {                             /* look up to 60 pieces ahead for the next power-up */
                float best = 9999.0f;                         /* nearest uncollected power-up in front, any branch */
                dbg_count = 0;
                for (int i = 0; i < MAXNODES; i++) {
                    Node *bn = &nodes[i];
                    if (bn->used && bn->bonus) dbg_count++;
                    if (!bn->used || !bn->bonus || bn->bonus_taken) continue;
                    float along = (bn->x - P.x) * FX[P.heading] + (bn->z - P.z) * FZ[P.heading];
                    float lat = (bn->x - P.x) * -FZ[P.heading] + (bn->z - P.z) * FX[P.heading];
                    if (along > -5.0f && along < best) { best = along; dbg_along = along; dbg_lat = lat; }
                }
                if (best < 9000.0f && best < sp * 0.3f) bot.pressed |= PSP_CTRL_CROSS;
            }
        }
        in = &bot;
    }
    if ((in->pressed & (PSP_CTRL_LEFT | PSP_CTRL_LTRIGGER | PSP_CTRL_RIGHT | PSP_CTRL_RTRIGGER)) && !intro && !P.dead && root) {
        /* turning where there is no turn (TouchInput/PCInput): the runner stumbles, after a delay, and is shoved sideways; on plank and cliff
         * paths the shove is bigger and the stumble comes a second later, usually off the edge */
        int left = (in->pressed & (PSP_CTRL_LEFT | PSP_CTRL_LTRIGGER)) != 0;
        float r = TURN_R();
        /* PSP: a button press usually comes earlier than a phone swipe. A press up to 40 units before a corner that turns that way
         * is simply held (should_left / should_right, 1 s) until the runner reaches it, instead of counting as a wrong turn. */
        Node *ahead = turn_near(root, P.x, P.z, 40.0f, root_origin, 1, 3);
        int early_ok = 0;
        if (ahead && ahead != last_turn) {
            float along = (ahead->x - P.x) * FX[P.heading] + (ahead->z - P.z) * FZ[P.heading];
            early_ok = along > -r && (left ? turn_left_ok(ahead, root_origin) : turn_right_ok(ahead, root_origin));
        }
        if (!early_ok && !turn_near(root, P.x, P.z, r, root_origin, 1, 3) && !P.jumping && !P.sliding && !P.has_boost) {
            if (ground_height <= -7.5f || ground_height >= 7.5f) { stumble_delay = 1.0f; P.offset = left ? 15.0f : -15.0f; }
            else { stumble_delay = 0.25f; P.offset = left ? 9.5f : -9.5f; }
        }
    }
    if (in->pressed & (PSP_CTRL_LEFT | PSP_CTRL_LTRIGGER)) { should_left = 1; should_right = 0; t_turn = 0; }
    if (in->pressed & (PSP_CTRL_RIGHT | PSP_CTRL_RTRIGGER)) { should_right = 1; should_left = 0; t_turn = 0; }
    if (in->pressed & (PSP_CTRL_CROSS | PSP_CTRL_UP)) { should_jump = 1; t_jump = 0; }
    if (in->pressed & (PSP_CTRL_SQUARE | PSP_CTRL_DOWN)) { should_slide = 1; t_slide_in = 0; }
    if (autopilot && (in->pressed & PSP_CTRL_TRIANGLE)) do_stumble();   /* bot mode 3 only (was a debug key) */
    if (in->pressed & PSP_CTRL_CIRCLE) wings_use();
    if (should_left || should_right) { t_turn += dt; if (t_turn > 1.0f) { should_left = should_right = 0; t_turn = 0; } }
    if (should_jump) { t_jump += dt; if (t_jump > 0.5f) should_jump = 0; }
    if (should_slide) { t_slide_in += dt; if (t_slide_in > 0.5f) should_slide = 0; }
    if (just_turned) { t_just_turned += dt; if (t_just_turned > 0.25f) just_turned = 0; }

    /* lean: GameInput.HandleAccelerometerForce (not during the intro); the nub stands in for the accelerometer */
    if (!intro && !P.stumbling) {
        float f = in->ax * 0.3f, s = f < 0 ? -1.0f : f > 0 ? 1.0f : 0.0f, a = fabsf(f) * (0.25f + 19.75f * 0.5f);
        if (a > 1.0f) a = 1.0f;
        P.offset = -(a * 7.0f * s);                           /* PlayerXOffset, positive = left */
    }

    float forces_x = 0, forces_y = 0, forces_z = 0;

    if (!hold) {
        if (stumble_delay > 0) { stumble_delay -= dt; if (stumble_delay <= 0) do_stumble(); }
        /* power-up timers (CharacterPlayer.Update) */
        if (inv_hook && !P.dead && !intro && P.inv_t < 3.0f) P.inv_t = 3.0f;
        if (P.inv_t > 0 && !(P.has_boost && P.boost_dist >= 50.0f)) P.inv_t -= dt;   /* invincibility holds while a boost has more than 50 units left */
        if (P.vac_t > 0) P.vac_t -= dt;
        if (P.inv_t < 0) P.inv_t = 0;
        if (P.vac_t < 0) P.vac_t = 0;
        if (P.boost_dist < 0) P.boost_dist = 0;
        if (P.has_boost && P.inv_t <= 0) { P.has_boost = 0; P.boost_dist = 0; }   /* the boost ends with its invincibility */

        /* ---- CharacterPlayer.Update: gravity + simulate ---- */
        P.px = P.x; P.py = P.y; P.pz = P.z;
        forces_y -= 250.0f;
        P.vx += forces_x * dt; P.vy += forces_y * dt; P.vz += forces_z * dt;
        float sdt = dt > 1.0f / 15.0f ? 1.0f / 15.0f : dt;
        P.x += P.vx * sdt; P.y += P.vy * sdt; P.z += P.vz * sdt;
        float y = P.y;
        if (P.over_ground) {
            if ((!P.falling && y <= ground_height) || (P.falling && y <= ground_height && y >= ground_height - 6.0f)) {
                if (P.jumping) { P.jumping = 0; say(S_LAND, 0.7f); dust_t = 0; }
                if (P.falling && y < ground_height - 2.0f && P.inv_t <= 0) do_stumble();
                if (P.ground_higher && y >= ground_height - 6.0f && y < ground_height - 2.0f && P.inv_t <= 0) do_stumble();
                P.y = ground_height; y = ground_height; P.vy = 0; P.ground_higher = 0;
                if (!P.stumbling && !P.sliding && ap.cur != anims[A_RUN] && !P.dead) play(A_RUN, 1, 0.1f);
            }
        }
        if (y < ground_height) {
            if (!P.falling) { P.t_fall = 0; P.falling = 1; } else P.t_fall += dt;
        } else P.falling = 0;
        if (P.sliding) { P.t_slide += dt; if (P.t_slide > P.slide_dur) { P.sliding = 0; say(S_SLIDE, 0.7f); play(A_RUN, 1, 0.15f); } }
        if (P.stumbling) { P.t_stumble += dt; if (P.t_stumble > P.stumble_dur) P.stumbling = 0; }
        P.stumble_kill += dt;
        if (P.y < -35.0f) {
            kill_player(D_FALL); return;                      /* also while invincible: only the safety nets catch the runner */
        }
    }

    /* ---- GameController.Update ---- */
    if (hold) { dist_total += 0; }
    else {
        /* HandleControls: lateral ease toward the lane centre + offset, and forward acceleration */
        Node *ne = nearest_node(P.x, P.z);
        float kq = -1.0f;                                     /* PSP turn window is wider than the original: right after a turn the */
        if (turn_snap > 0) {                                  /* runner is pulled onto the corner's lane fast, so an early turn is safe */
            turn_snap -= dt;
            if (snap_node && snap_node->used) { ne = snap_node; kq = 0.35f; }
        }
        if (ne) {
            float n2 = dt > 1.0f / 15.0f ? 1.0f / 15.0f : dt; n2 *= 50.0f; n2 *= (0.5f * 1.75f + 0.25f);
            if (kq > 0) n2 = kq / 0.1f;
            int fz = P.heading & 1 ? 0 : 1;                   /* moving along z: lateral axis is x */
            float fwdx = (float)FX[P.heading], fwdz = (float)FZ[P.heading];
            if (!P.falling) {
                if (fz) { float tgt = ne->x + (-P.offset) * fwdz, d = tgt - P.x; P.x += d * 0.1f * n2; }
                else    { float tgt = ne->z + P.offset * fwdx, d = tgt - P.z; P.z += d * 0.1f * n2; }
            }
        }
        float rv = run_speed(), cap = P.has_boost ? MAXRUN * 2.0f : MAXRUN, ratio = rv / cap;   /* GetMaxRunVelocity: boost doubles it */
        int slow = P.has_boost && P.boost_dist <= 50.0f;
        if ((rv < cap || slow) && !P.jumping && !P.sliding) {
            float acc = ratio < 0.5f ? 30.0f : ratio <= 0.65f ? 10.0f : ratio <= 0.85f ? 1.5f : 0.5f;
            if (P.has_boost) { if (!slow) acc = 150.0f; else if (rv > P.boost_before) acc = -150.0f; }   /* boost: strong push, then brake to the old speed over the last 50 */
            P.vx += FX[P.heading] * acc * dt; P.vz += FZ[P.heading] * acc * dt;   /* force applied this frame; integrated next */
        }

        /* delayed jump / slide / turn */
        if (should_jump && !P.dead && do_jump()) { should_jump = 0; t_jump = 0; enemies_jump(); }
        if (should_slide && !P.dead && do_slide()) { should_slide = 0; t_slide_in = 0; }
        if (!P.dead && root) {
            float r = TURN_R();
            Node *tn = turn_near(root, P.x, P.z, r, root_origin, 1, 3);
            if (tn && P.has_boost && tn != last_turn) {            /* a boosting runner turns by itself at every corner (random when both ways are open) */
                int lo = turn_left_ok(tn, root_origin), ro = turn_right_ok(tn, root_origin);
                if (lo && ro) { if (!should_left && !should_right) { if (rnd() & 1) should_left = 1; else should_right = 1; } }
                else if (lo) { should_left = 1; should_right = 0; }
                else if (ro) { should_right = 1; should_left = 0; }
            }
            if (tn) {
                if (should_left && turn_left_ok(tn, root_origin)) {
                    turn_player(1); just_turned = 1; t_just_turned = 0; should_left = should_right = 0; last_turn = tn; turns_made++; snap_node = tn; turn_snap = 0.2f;
                } else if (should_right && turn_right_ok(tn, root_origin)) {
                    turn_player(0); just_turned = 1; t_just_turned = 0; should_left = should_right = 0; last_turn = tn; turns_made++; snap_node = tn; turn_snap = 0.2f;
                }
            }
        }
        /* MakeSureDidntRunPastTurn: step back to where the player was last over the turn square */
        if (root) {
            float r = TURN_R();
            if (!over_turn_area(root, P.px, P.pz, r)) {
                Node *tn = turn_near(root, P.px, P.pz, 50.0f, root_origin, 1, 3);
                if (tn && over_turn_area(root, P.x, P.z, r)) {
                    float sx = (P.x - P.px) * 0.2f, sy = (P.y - P.py) * 0.2f, sz = (P.z - P.pz) * 0.2f;
                    for (int i = 1; i < 4; i++) {
                        float qx = P.px + sx * i, qz = P.pz + sz * i;
                        if (over_turn_area(tn, qx, qz, r)) { P.x = qx; P.y = P.py + sy * i; P.z = qz; break; }
                    }
                }
            }
        }

        if (!P.dead) {
            /* ComputeDistanceTraveled */
            if (!P.falling) {
                float dx = P.x - P.px, dz = P.z - P.pz, mv = sqrtf(dx * dx + dz * dz);
                float v60 = mv / dt * (1.0f / 60.0f), inc = v60 * v60 * (dt / (1.0f / 60.0f)) / 20.0f;
                dist_total += inc; dist_level += inc; dist_turn_section += inc; dist_remainder += inc;
                if (P.has_boost) P.boost_dist -= inc;                  /* ComputeDistanceTraveled: BoostDistanceLeft -= distance moved */
                int whole = (int)dist_remainder; dist_remainder -= whole; add_score(whole);
                if (max_nocoin_dist == 0.0f && coins > 0) max_nocoin_dist = dist_total;   /* GameController.MaxDistanceWithoutCoins */
            }
            if (!tut_mode) handle_pacing();
            if (tut_mode && !P.falling) tut_hints();              /* ComputeDistanceTraveled: HandleTutorialHints in tutorial mode */
            Node *ne2 = nearest_node(P.x, P.z);
            if (ne2) cur_level = ne2->level;                  /* LastLevel: picks the footstep clip */
            if (tut_mode && ne2 && ne2->tut_end && !intro) {  /* section finished: queue the next one, or finish the tutorial */
                ne2->tut_end = 0;
                if (tut_id < 4) { pop_fr = U_NICE; pop_t = 2.0f; say(S_BLAST, 0.3f); }   /* messageNiceJob GUIParticle + scoreBlast */
                if (tut_id < 5) tut_id++;
                tut_t = 0; tut_extra = tut_id == 4 ? 1.0f : 0.0f;
                if (tut_id < 5) { Node *keep = root; root = ne2; add_tutorial_path(tut_id); root = keep; }
            }
            dbg_ne2 = ne2 != NULL; dbg_used = 0; for (int q = 0; q < MAXNODES; q++) dbg_used += nodes[q].used;
            if (!ne2) {                                       /* record the first moment no element is under the player */
                dbg_gaps++;
                if (!dbg_gap_first[0]) snprintf(dbg_gap_first, sizeof dbg_gap_first, "gap1 d%.0f h%d x%.0f z%.0f root x%.0f z%.0f ro%d",
                                                dist_total, P.heading, P.x, P.z, root ? root->x : 0.0f, root ? root->z : 0.0f, root_origin);
            }
            fill_gaps(P.x, P.z, P.heading == 0 ? N_ : P.heading == 1 ? E_ : P.heading == 2 ? S_ : W_);
            int over = 0, in_net = 0;
            if (ne2) {
                int was_over = P.over_ground;
                int trav0 = P.heading == 0 ? N_ : P.heading == 1 ? E_ : P.heading == 2 ? S_ : W_;
                Node *fwd = ne2->nb[trav0];                   /* GetPathForward(PathRootOrigin) */
                if (ne2->net) {                               /* SafetyNetRegion: 20 x 60 box on the piece, long side along its run */
                    float ax = fabsf(P.x - ne2->x), az = fabsf(P.z - ne2->z);
                    in_net = is_horz(ne2->type) ? ax <= 30.0f && az <= 10.0f : ax <= 10.0f && az <= 30.0f;
                }
                over = (in_net && P.inv_t > 0) || over_any_region(ne2, P.x, P.z);   /* invincible: the net counts as ground */
                if (in_net && P.inv_t > 0 && !over_any_region(ne2, P.x, P.z)) inv_net_frames++;
                float old_gh = ground_height;
                if (over) {                                   /* SetGroundHeight: the ground takes the new level at once; a step up must be */
                    float tg = lvl_h(ne2->level);             /* jumped (the port used to ramp it, which hid the missing ledge caps) */
                    if (P.inv_t > 0 && in_net && fwd) {       /* invincible on the net: the ground ramps from this piece's height to the next one's */
                        float along = is_horz(ne2->type) ? (P.x - ne2->x) / (fwd->x - ne2->x) : (P.z - ne2->z) / (fwd->z - ne2->z);
                        if (fwd->x == ne2->x && fwd->z == ne2->z) along = 0.0f;
                        tg += (along + 0.5f) * (lvl_h(fwd->level) - tg);
                    }
                    if (tg > ground_height) P.ground_higher = 1;
                    ground_height = tg;
                }
                if ((old_gh < ground_height || (!was_over && over)) && P.y < ground_height - 6.0f) {
                    if (P.inv_t <= 0) { kill_player(D_LEDGE); P.hidden = P.dead; cam_shake(1.0f, 1.0f, 1.0f); return; }   /* "Missed the ledge" (SetVisibility false) */
                    P.y = P.py = ground_height; P.vy = 0; P.falling = 0;   /* invincible: carried up onto the ledge (the original's safety net) */
                }
                if (ne2 != root) {                            /* Prune: the nearest element becomes the root */
                    int trav = P.heading == 0 ? N_ : P.heading == 1 ? E_ : P.heading == 2 ? S_ : W_;
                    last_turn = NULL;
                    unsigned pt0 = sceKernelGetSystemTimeLow();
                    if (!intro) prune_to(ne2, opposite(trav));
                    else { root = ne2; root_origin = opposite(trav); add_random_path(root, PATH_AHEAD, root_origin); }
                    prof_gen_us = sceKernelGetSystemTimeLow() - pt0;
                }
                /* magnetized coins fly at the player: velocity += dir * 1e7 / d^2 * dt (BonusItem force), speed capped at 500 */
                {   float sdt = dt > 1.0f / 15.0f ? 1.0f / 15.0f : dt;
                    for (int q = 0; q < MAXNODES; q++) {
                        Node *mn = &nodes[q]; if (!mn->used || !mn->has_coins) continue;
                        for (int i = 0; i < NCOIN; i++) {
                            if (!mn->mag[i] || mn->taken[i]) continue;
                            float *v = mn->cv[i], sp = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
                            if (sp > 500.0f) { v[0] *= 500.0f / sp; v[1] *= 500.0f / sp; v[2] *= 500.0f / sp; }
                            mn->lx[i] += v[0] * sdt; mn->ly[i] += v[1] * sdt; mn->lz[i] += v[2] * sdt;
                        }
                    }
                }
                /* coins (HandleBonusItemPickup over the nearby elements) */
                for (int d = 0; d <= 4; d++) {
                    Node *cn = d == 0 ? ne2 : ne2->nb[d];
                    if (!cn || !cn->has_coins) continue;
                    for (int i = 0; i < NCOIN; i++) {
                        if (cn->taken[i]) continue;
                        float cx = cn->x + cn->lx[i], cy = lvl_h(cn->level) + cn->ly[i], cz = cn->z + cn->lz[i];
                        float reach2 = 9.0f;                  /* pickup radius 3; 12 while the magnet pulls the coin */
                        if (P.vac_t > 0 || cn->mag[i]) {
                            float ex = P.x - cx, ey = P.y - cy, ez = P.z - cz, d2 = ex * ex + ey * ey + ez * ez;
                            if (d2 > 0.0f && d2 <= 8100.0f) {
                                float f = 1.0e7f / (d2 * sqrtf(d2)) * dt;
                                cn->cv[i][0] += ex * f; cn->cv[i][1] += ey * f; cn->cv[i][2] += ez * f;
                                cn->mag[i] = 1; reach2 = 144.0f;
                            }
                        }
                        float ddx = fabsf(cx - P.x) - 1.75f; if (ddx < 0) ddx = 0;
                        float ddz = fabsf(cz - P.z) - 1.75f; if (ddz < 0) ddz = 0;
                        float ylo = P.y - 0.16f, yhi = P.y + 9.59f, ddy = cy < ylo ? ylo - cy : cy > yhi ? cy - yhi : 0;
                        if (ddx * ddx + ddy * ddy + ddz * ddz <= reach2) {
                            int cmv = cn->cm[i] ? cn->cm[i] : 1;
                            cn->taken[i] = 1; add_score(5 * cmv);   /* BonusItem.Value: 5 / 10 / 15 */
                            add_coin_count((P.vac_t > 0 ? st_vac_mult() : 1) * cmv); play_coin(0.45f); gp_coin(cmv);
                        }
                    }
                }
                /* power-up pickups (HandleBonusItemPickup) */
                for (int d = 0; d <= 4; d++) {
                    Node *bn = d == 0 ? ne2 : ne2->nb[d];
                    if (!bn || !bn->bonus || bn->bonus_taken) continue;
                    float by = bn->by;
                    float ddx = fabsf(bn->x - P.x) - 1.75f; if (ddx < 0) ddx = 0;
                    float ddz = fabsf(bn->z - P.z) - 1.75f; if (ddz < 0) ddz = 0;
                    float ylo = P.y - 0.16f, yhi = P.y + 9.59f, ddy = by < ylo ? ylo - by : by > yhi ? by - yhi : 0;
                    if (ddx * ddx + ddy * ddy + ddz * ddz > 9.0f) continue;
                    bn->bonus_taken = 1; pickups_taken++; since_power = 0;
                    add_score(25);                            /* every bonus item is worth 25 */
                    say(bn->bonus == BON_COIN ? S_CYMBAL : S_BONUS, 0.9f);
                    if (bn->bonus == BON_COIN) n_mega++; else if (bn->bonus == BON_INVINC) { n_invis++; used_powers = 1; } else if (bn->bonus == BON_MAGNET) { n_magnet++; used_powers = 1; }
                    if (bn->bonus != BON_BOOST) pk_t = 0;      /* PickupEffect.enabled */ else if (bn->bonus == BON_BOOST) n_boost++;
                    if (bn->bonus == BON_COIN) {
                        add_coin_count(st_coin_bonus()); gp_mega();
                    } else if (bn->bonus == BON_INVINC) {
                        P.inv_t = st_inv_dur();
                    } else if (bn->bonus == BON_MAGNET) {
                        P.vac_t = st_vac_dur();
                    } else if (bn->bonus == BON_BOOST) {
                        start_boost(st_boost_d());
                    }
                }
                /* HandleCollisionWithObstacles */
                const PathPiece *pp = &path_pieces[ne2->piece];
                for (int i = 0; i < pp->nreg && !ne2->cleared; i++) {
                    const PathRegion *r = &pp->reg[i];
                    if (!r->obst) continue;
                    if (r->slide && P.sliding) duck = 1;
                    if (r->slide && !r->jump && P.inv_t > 0) duck = 1;   /* NeedsToDuckCamera while invincible */
                    if (region_inside(r, P.px - ne2->x, P.pz - ne2->z)) continue;
                    int blocks = 1;
                    if (r->jump && P.y >= r->height) blocks = 0;
                    if (r->slide && P.sliding) blocks = 0;
                    if (!blocks || !region_hits_segment(r, P.px - ne2->x, P.pz - ne2->z, P.x - ne2->x, P.z - ne2->z)) continue;
                    if (P.inv_t > 0) {                        /* HasInvincibility: nothing hurts; flame towers are removed */
                        if (ne2->obst == OB_FLAME) ne2->cleared = 1;
                        continue;
                    }
                    if (r->kill) {
                        kill_player(r->jump && r->slide ? (ne2->level == LV_PLANK ? D_TANGLE : D_BURNT) : r->jump ? D_TREE : D_SLIDE);
                        P.hidden = P.dead; cam_shake(1.0f, 1.0f, 1.0f); return;
                    } else { do_stumble(); did_stumble = 1; }
                }
            }
            if (!P.sliding) duck = 0;
            if (!over && !in_net && !P.dead) {   /* CheckHittingScenery: off the path and not inside a safety-net region */
                int t = scenery_hit(P.x, P.y + 3.0f, P.z);
                if (t >= 0) { kill_player(t); P.hidden = P.dead; cam_shake(1.0f, 1.0f, 1.0f); if (P.dead) return; }
            }
            P.over_ground = over;
        }
    }

    /* animation */
    anim_update(&ap, dt * 0.65f * (run_speed() / 100.0f));
    if (monster_run) anim_update(&mp, dt * 0.65f * (run_speed() / 100.0f + 0.01f));
    ey_hist[ey_i & 127] = P.y; ey_i++;
    if (!P.falling) enemies_step(dt);                         /* SimulateEnemies does not move them while the runner falls */
}

/* SimulateEnemies: follow distance from StumbleKillTimer; offsets per monkey from the original table */
static const float EFB[8] = { 0, 465.0f / 1023.0f, 651.0f / 1023.0f, 4.5454545f, 5.818182f, 7.309091f, 9.599999f, 12.818182f };
static const float ELR[8] = { 0, -0.28888887f, 19.0f / 45.0f, -1.0f / 6.0f, 16.0f / 45.0f, -0.46666664f, 1.0f / 45.0f, 8.0f / 15.0f };

static void enemies_jump(void) {                              /* HandleDelayedJumping, after the runner's jump succeeded */
    float v = run_speed(), jv = v < 80 ? 80 : v > 100 ? 100 : v;
    for (int i = 0; i < 8; i++) {
        float fb = enemy_follow + 6.0f * EFB[i], lr = 12.0f * ELR[i];
        if (ej_jump[i]) continue;                             /* Enemy.Jump: ignored while already in the air */
        ej_delay[i] = sqrtf(fb * fb + lr * lr) / (v > 1.0f ? v : 1.0f); ej_jv[i] = jv; ej_pending[i] = 1;
    }
}
static void enemies_step(float dt) {                          /* Enemy.Update */
    for (int i = 0; i < 8; i++) {
        if (ej_pending[i]) { ej_delay[i] -= dt; if (ej_delay[i] <= 0) { ej_pending[i] = 0; if (!ej_jump[i]) { ej_jump[i] = 1; ej_vy[i] = ej_jv[i]; } } }
        ej_vy[i] -= 250.0f * dt; ej_y[i] += ej_vy[i] * dt;
        if (ej_y[i] < ground_height) { ej_y[i] = ground_height; ej_vy[i] = 0; ej_jump[i] = 0; }
    }
}
static void step_enemy_follow(float dt) {
    float num = P.stumble_kill / 10.0f, t = 46.0f * num - 23.0f;
    if (t < 11.5f) t = 11.5f; else if (t > 25.0f) t = 75.0f;
    float rate = 100.0f;
    if (P.sliding && duck) { t += 75.0f; rate = 1000.0f; } else if (just_turned) t += 10.0f;
    if (P.dead && P.death == D_EATEN) t = 0;
    float d = t - enemy_follow, dir = 1.0f;
    if (d < 0) { dir = -1.0f; rate = 100.0f; }
    float step = dir * dt * rate; if (fabsf(step) > fabsf(d)) step = d;
    enemy_follow += step;
}

/* ------------------------------------------------------------------ rendering */
static void to_eng(float ux, float y, float uz, ScePspFVector3 *o) { o->x = -ux; o->y = y; o->z = uz; }

/* ------------------------------------------------------------------ scenery (SceneryManager.cs, 1.0.8)
 * 361 slots placed on a 19x19 grid of 60-unit cells centred on the camera. Each slot keeps one
 * random scenery variant from Start(). Simulate() drops slots that are off the grid or under the
 * track, then fills empty cells outside the start corridor, each with a random jitter of +-10 and
 * a 25% chance of being visible. */
#define NSCN 361
#define SCN_GRID 19
#define SCN_CELL 60
enum { SV_TREE0 = 0, SV_ROCK0 = 4, SV_CLIFF0 = 7, SV_OVERGROWTH = 10, SV_HEAD = 11, SV_GROUND = 12, SV_COUNT = 13 };
static const char *scn_names[SV_COUNT] = {
    "treeAlone_prefab", "treeAlone2_prefab", "treeAlone3_prefab", "treeAlone4_prefab",
    "rock_prefab", "rock2_prefab", "rock3_prefab",
    "cliff_prefab", "cliff2_prefab", "cliff3_prefab",
    "overgrowthTrees_prefab", "templeHead_prefab", "groundPatchTemple_prefab" };
static Mesh *scn_mesh[SV_COUNT];
static float frame_smooth = 1.0f / 60.0f;                      /* smoothed real frame time (render_) */
typedef struct { int variant, active, visible; float qx, qz, x, z; } Scn;
static Scn scn[NSCN];
static int scn_minx, scn_minz;
static int scn_mask[SCN_GRID][SCN_GRID];
static unsigned int scn_rng = 777u;
static unsigned int srnd(void) { scn_rng ^= scn_rng << 13; scn_rng ^= scn_rng >> 17; scn_rng ^= scn_rng << 5; return scn_rng; }
static int srange(int lo, int hi) { return lo + (int)(srnd() % (unsigned)(hi - lo)); }

static int scn_pick(void) {                                    /* SceneryManager.Start weights (21 buckets) */
    int num = srange(0, 21);
    if (num <= 10) return SV_TREE0 + srange(0, 4);
    if (num <= 14) return SV_ROCK0 + srange(0, 3);
    if (num <= 16) return SV_CLIFF0 + srange(0, 3);
    if (num <= 18) return SV_OVERGROWTH;
    if (num == 19) return SV_HEAD;
    return SV_GROUND;
}

static Mesh *water_mesh;                                       /* mesh/water.pmsh: the original Water Plane, baked (see notes) */

static void scenery_load(void) {
    water_mesh = res_mesh("mesh/water.pmsh", "tex");
    for (int i = 0; i < SV_COUNT; i++) {
        char pth[96]; snprintf(pth, sizeof pth, "mesh/%s.pmsh", scn_names[i]);
        scn_mesh[i] = res_mesh(pth, "tex");
    }
    for (int i = 0; i < NSCN; i++) { scn[i].variant = scn_pick(); scn[i].active = 0; scn[i].visible = 0; }
}

static int scn_mask_index(float x, float z, int *cx, int *cz) {
    *cx = (int)(x / SCN_CELL) - scn_minx / SCN_CELL;
    *cz = (int)(z / SCN_CELL) - scn_minz / SCN_CELL;
    return *cx >= 0 && *cz >= 0 && *cx < SCN_GRID && *cz < SCN_GRID;
}

static void scenery_simulate(float camx, float camz) {
    int gx = (int)(camx / SCN_CELL) * SCN_CELL, gz = (int)(camz / SCN_CELL) * SCN_CELL;
    if (gx == scn_gx && gz == scn_gz) return;
    scn_gx = gx; scn_gz = gz;
    scn_minx = gx - 540; scn_minz = gz - 540;
    memset(scn_mask, 0, sizeof scn_mask);
    for (int i = 0; i < MAXNODES; i++) {                       /* FillMask: cells under the track */
        if (!nodes[i].used) continue;
        int cx, cz; if (scn_mask_index(nodes[i].x, nodes[i].z, &cx, &cz)) scn_mask[cx][cz] = 1;
    }
    for (int i = 0; i < NSCN; i++) {                           /* drop slots that left the grid or sit under the track */
        Scn *s = &scn[i];
        if (!s->active) continue;
        int cx, cz;
        if (s->qx < scn_minx || s->qx > gx + 540 || s->qz < scn_minz || s->qz > gz + 540) { s->active = 0; s->visible = 0; }
        else if (scn_mask_index(s->qx, s->qz, &cx, &cz) && scn_mask[cx][cz]) { s->active = 0; s->visible = 0; }
    }
    static unsigned char occ[SCN_GRID][SCN_GRID]; memset(occ, 0, sizeof occ);   /* cells that already hold a slot (was a 361 x 361 search) */
    for (int l = 0; l < NSCN; l++) {
        if (!scn[l].active) continue;
        int j = (int)(scn[l].qx - scn_minx) / SCN_CELL, k = (int)(scn[l].qz - scn_minz) / SCN_CELL;
        if (j >= 0 && k >= 0 && j < SCN_GRID && k < SCN_GRID) occ[j][k] = 1;
    }
    int free_m = 0;
    for (int j = 0; j < SCN_GRID; j++)
        for (int k = 0; k < SCN_GRID; k++) {
            float qx = (float)(scn_minx + j * SCN_CELL), qz = (float)(scn_minz + k * SCN_CELL);
            int cx, cz;
            if (occ[j][k]) continue;
            if (scn_mask_index(qx, qz, &cx, &cz) && scn_mask[cx][cz]) continue;
            if (qx >= -60.0f && qx <= 60.0f && qz >= 0.0f && qz <= 240.0f) continue;   /* start corridor */
            for (int m = free_m; m < NSCN; m++) {                    /* slots before free_m are all taken */
                Scn *s = &scn[m]; free_m = m + 1;
                if (s->active) continue;
                s->active = 1; s->qx = qx; s->qz = qz;
                s->x = qx + (float)(srange(0, 21) - 10);
                s->z = qz + (float)(srange(0, 21) - 10);
                s->visible = (float)srange(0, 1000) / 1000.0f < (frame_smooth > 0.02f ? 0.1f : 0.25f);   /* ObjectDensity: thinner while frames are slow */
                break;
            }
        }
}

/* SceneryManager.GetSceneryElementIntersectingSphere: the first active, visible element whose mesh bounds are within 1 unit
 * of the point. Returns the death type (trees -> Tree, as GameController.CheckHittingScenery does; rocks / cliffs -> SceneryRock, others -> SceneryRock in place of
 * the original's Unknown, which has no death card), or -1. */
static int scenery_hit(float ux, float y, float uz) {
    float ex = -ux;                                           /* engine space: x mirrored (to_eng) */
    for (int i = 0; i < NSCN; i++) {
        const Scn *s = &scn[i]; const Mesh *m = scn_mesh[s->variant];
        if (!s->active || !s->visible || !m) continue;
        float ox = -s->x, oz = s->z;
        float dx = ex < ox + m->bmin[0] ? ox + m->bmin[0] - ex : ex > ox + m->bmax[0] ? ex - ox - m->bmax[0] : 0;
        float dy = y < m->bmin[1] ? m->bmin[1] - y : y > m->bmax[1] ? y - m->bmax[1] : 0;
        float dz = uz < oz + m->bmin[2] ? oz + m->bmin[2] - uz : uz > oz + m->bmax[2] ? uz - oz - m->bmax[2] : 0;
        if (dx * dx + dy * dy + dz * dz > 1.0f) continue;
#if TEST_HOOKS
        if (autopilot) { FILE *lf = fopen("deaths.txt", "a"); if (lf) { fprintf(lf, "  scenery t%.2f p(%.1f,%.1f,%.1f) h%d v%d at(%.1f,%.1f) b[%.1f %.1f / %.1f %.1f]\n", game_time, P.x, P.y, P.z, P.heading, s->variant, s->x, s->z, m->bmin[0], m->bmax[0], m->bmin[2], m->bmax[2]); fclose(lf); } }
#endif
        return s->variant < SV_ROCK0 || s->variant == SV_OVERGROWTH ? D_TREE : D_SCN_ROCK;
    }
    return -1;
}

static void scenery_draw(void) {
    for (int i = 0; i < NSCN; i++) {
        Scn *s = &scn[i];
        if (!s->active || !s->visible || !scn_mesh[s->variant]) continue;
        ScePspFVector3 sp; to_eng(s->x, 0.0f, s->z, &sp);
        gfx_draw_mesh(scn_mesh[s->variant], &sp, 0, 1.0f);
    }
}

/* ------------------------------------------------------------------ title screen
 * Art from the original main menu atlas (MainMenu2x), cropped and packed into
 * psp/runner/title/title.ptex by the tool steps in the handoff. Positions below are
 * atlas rectangles (x, y, w, h) in texels. */
typedef struct { short u, v; unsigned int c; short x, y, z; } TitleVert;
static const struct { int ax, ay, w, h; } title_art[] = {   /* atlas rectangles */
    { 0,   0,   256, 136 },   /* 0 TEMPLE RUN logo */
    { 117, 197, 120, 92  },   /* 1 idol + "Take the idol if you dare" */
    { 239, 197, 102, 41  },   /* 2 Play! */
    { 0,   197, 115, 36  },   /* 3 Store */
    { 258, 1,   179, 30  },   /* 4 Objectives */
    { 343, 197, 112, 40  },   /* 5 Stats */
    { 260, 155, 128, 38  },   /* 6 Options   (More Games / Free Coins / More Coins rows of this block are phone-store links: not drawn) */
};
/* PSP main menu: one vertical list on the right, top to bottom Play, Store, Objectives, Stats, Options (title_sel codes) */
static const int title_order[5] = { 1, 4, 0, 2, 3 };
static const int title_art_of[5] = { 4, 2, 5, 6, 3 };         /* title_sel -> title_art index */
#define TITLE_MX 370                                          /* list centre x */
static int title_item_y(int k) { static const int y[5] = { 30, 80, 124, 162, 210 }; return y[k]; }   /* item centre y */

static void title_sprite(int i, float cx, float cy, float sc, unsigned int col) {
    TitleVert *v = sceGuGetMemory(2 * sizeof(TitleVert));
    short ax = title_art[i].ax, ay = title_art[i].ay, w = title_art[i].w, h = title_art[i].h;
    float hw = w * sc * 0.5f, hh = h * sc * 0.5f;
    v[0] = (TitleVert){ ax, ay, col, (short)(cx - hw), (short)(cy - hh), 0 };
    v[1] = (TitleVert){ ax + w, ay + h, col, (short)(cx + hw), (short)(cy + hh), 0 };
    sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, NULL, v);
}

static void title_overlay(void) {                            /* main menu art over the 3D scene (see render) */
    if (title_t < 8.0f) return;                               /* ShowMainMenuAfterFollow: the menu appears when the sweep ends */
    float fa = title_menu_t / 0.25f; if (fa > 1) fa = 1;
    unsigned a8 = (unsigned)(fa * 255.0f);
    gfx_rect(262, 0, 218, 252, (unsigned)(fa * 0x70) << 24);  /* soft dark band so the list reads over any scenery */
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_FOG);
    if (title_tex) {
        gfx_bind_texture(title_tex);
        unsigned int col = (a8 << 24) | 0xffffff;
        title_sprite(0, 132, 74, 0.98f, col);                 /* logo */
        title_sprite(1, 112, 200, 0.9f, col);                 /* idol */
        float pulse = 1.08f + 0.03f * sinf(fx_clock * 5.0f);
        for (int k = 0; k < 5; k++) {
            int sel = title_order[k], on = sel == title_sel;
            unsigned c = on ? col : (a8 << 24) | 0x9a9a9a;    /* the chosen item is full bright and gently pulses */
            title_sprite(title_art_of[sel], TITLE_MX, title_item_y(k), on ? pulse : 0.86f, c);
        }
    }
    sceGuEnable(GU_DEPTH_TEST);
    if (ui_ready()) {
        if (fa >= 1) {
            int k = 0; while (title_order[k] != title_sel) k++;
            float w = title_art[title_art_of[title_sel]].w * 0.55f + 14.0f + 3.0f * sinf(fx_clock * 5.0f);
            ui_text_ex(F_ARTY, 0, TITLE_MX - (int)w, title_item_y(k) - 14, 0.9f, COL_W, ">");
        }
        ui_hint("{UD} Choose    {X} Select");
    } else {
        gfx_text(1, 31, 0xffc0c0c0, "UP/DOWN choose");
        static const char *title_lab[5] = { "> X OBJECTIVES", "> PRESS X TO PLAY", "> X STATS", "> X OPTIONS", "> X STORE" };
        gfx_text(1, 33, 0xffffffff, title_lab[title_sel]);
    }
}

static void pause_draw_dbg(void) {
    gfx_rect(0, 0, 480, 272, 0xb8000000);
    gfx_text(29, 4, 0xffffffff, "PAUSED");
    gfx_text(14, 8, 0xffffffff, "SCORE");    gfx_text(24, 8, 0xffffffff, "%d", score);
    gfx_text(14, 9, 0xffffffff, "DISTANCE"); gfx_text(24, 9, 0xffffffff, "%.0fm", dist_total);
    gfx_text(14, 10, 0xffffffff, "COINS");   gfx_text(24, 10, 0xffffffff, "%d", coins);
    static const char *opts[3] = { "RESUME", "NEW GAME", "MAIN MENU" };
    for (int i = 0; i < 3; i++)
        gfx_text(26, 14 + i * 2, i == pause_sel ? 0xff40ffff : 0xffc0c0c0, "%s %s", i == pause_sel ? ">" : " ", opts[i]);
    if (pause_confirm) {
        gfx_text(14, 22, 0xff4040ff, pause_confirm == 1 ? "START A NEW RUN?" : "LEAVE TO TITLE?");
        gfx_text(14, 23, 0xffffffff, "X YES    O NO");
    }
    gfx_text(4, 32, 0xffc0c0c0, "UP/DOWN choose  X select  START resume");
}

/* PauseMenu: original header and banner buttons (Resume / New Game / Main Menu), run totals on the left. The
 * confirm box is drawn here; its texts are the original NewGame* / ExitGame* strings. */
static void pause_draw(void) {
    if (!ui_ready()) { pause_draw_dbg(); return; }
    gfx_rect(0, 0, 480, 272, 0xc8000000);
    ui_sprite_c(U_PAUSED, 240, 6, COL_W);
    const int fr[3] = { U_RESUME, U_NEWGAME, U_MAINMENU };
    for (int i = 0; i < 3; i++) ui_sprite(fr[i], 200, 56 + i * 66, i == pause_sel ? COL_W : 0xff707070);
    ui_text_ex(F_ARTY, 0, 176, 56 + pause_sel * 66 + 14, 0.9f, COL_W, ">");
    ui_text_ex(F_WHITE, 0, 14, 60, 0.5f, COL_DIM, "Score");     ui_text_ex(F_ARTY, 0, 14, 76, 0.75f, COL_W, "%d", score);
    ui_text_ex(F_WHITE, 0, 14, 116, 0.5f, COL_DIM, "Distance"); ui_text_ex(F_ARTY, 0, 14, 132, 0.75f, COL_W, "%.0fm", dist_total);
    ui_text_ex(F_WHITE, 0, 14, 172, 0.5f, COL_DIM, "Coins");    ui_text_ex(F_ARTY, 0, 14, 188, 0.75f, COL_W, "%d", coins);
    if (pause_confirm) {
        gfx_rect(56, 78, 368, 118, 0xf0102030); gfx_rect(56, 78, 368, 2, 0xff40a0e0); gfx_rect(56, 194, 368, 2, 0xff40a0e0);
        ui_text_ex(F_ARTY, 1, 240, 84, 0.8f, COL_W, pause_confirm == 1 ? "New Game" : "Exit Game");
        ui_text_wrap(F_WHITE, 76, 122, 328, 17, 0.5f, COL_CREAM, pause_confirm == 1 ?
            "Your progress will be lost! Are you sure you want to start a new game?" :
            "Your progress will be lost! Are you sure you want to exit?");
        ui_prompt(1, 240, 174, 0.55f, COL_GOLD, "{X} Yes          {O} No");
    }
    ui_hint("{UD} Choose    {X} Select    {O}{START} Resume");
}

static void objectives_render_dbg(void) {
    gfx_begin(0xff000000);
    gfx_text(26, 1, 0xff40ffff, "OBJECTIVES");
    int seen = 0, shown = 0;
    for (int i = 0; i < OBJ_COUNT && shown < OBJ_PAGE; i++) {
        if (!obj_visible(i)) continue;
        if (seen++ < obj_top) continue;
        int row = 4 + shown * 3; float p = ach_prog[i]; int done = p >= 100.0f;
        gfx_text(2, row, done ? 0xff40ff40 : 0xffffffff, "%s", obj_defs[i].name);
        gfx_text(2, row + 1, 0xffc0c0c0, "%s", done ? obj_defs[i].post : obj_defs[i].pre);
        gfx_rect(340, row * 8 + 2, 120, 6, 0x80303030);
        gfx_rect(340, row * 8 + 2, (int)(p * 1.2f), 6, done ? 0xff40ff40 : 0xff40c0ff);
        shown++;
    }
    gfx_text(2, 32, 0xffc0c0c0, "UP/DOWN scroll   O back");
    gfx_end();
}

/* ObjectivesGUI: header, a check box per objective, name in the gold font, text in the white one, progress bar */
static void objectives_render(void) {
    if (!ui_ready()) { objectives_render_dbg(); return; }
    gfx_begin(BG_SCREEN);
    ui_sprite_c(U_OBJ_H, 240, 2, COL_W);
    int seen = 0, shown = 0, total = obj_count_visible();
    for (int i = 0; i < OBJ_COUNT && shown < OBJ_PAGE; i++) {
        if (!obj_visible(i)) continue;
        if (seen++ < obj_top) continue;
        int y = 48 + shown * 34; float p = ach_prog[i]; int done = p >= 100.0f;
        ui_sprite(done ? U_CHK1 : U_CHK0, 8, y - 4, COL_W);
        ui_text_ex(F_ARTY, 0, 56, y - 4, 0.55f, COL_W, "%s", obj_defs[i].name);
        ui_text_ex(F_WHITE, 0, 56, y + 14, 0.4f, done ? COL_CREAM : COL_DIM, "%s", done ? obj_defs[i].post : obj_defs[i].pre);
        gfx_rect(388, y + 8, 84, 8, 0xff2c3c4c);
        gfx_rect(388, y + 8, (int)(p * 0.84f), 8, done ? 0xff40d040 : 0xff40c0ff);
        shown++;
    }
    ui_text_ex(F_WHITE, 2, 472, 255, 0.4f, COL_DIM, "%d-%d of %d", obj_top + 1, obj_top + shown, total);
    ui_hint("{UD} Scroll    {L}{R} Page    {O} Back");
    gfx_end();
}

static void stats_render_dbg(void) {
    gfx_begin(0xff000000);
    gfx_text(31, 1, 0xff40ffff, "STATS");
    static const char *lab[8] = { "HIGHEST SCORE", "LONGEST RUN", "MOST COINS IN A RUN", "MULTIPLIER",
                                  "COINS", "TOTAL COINS", "TOTAL DISTANCE", "TOTAL GAMES" };
    char val[8][24];
    snprintf(val[0], sizeof val[0], "%d", st_best_score);
    snprintf(val[1], sizeof val[1], "%.0fm", st_best_dist);
    snprintf(val[2], sizeof val[2], "%d", st_best_coins);
    snprintf(val[3], sizeof val[3], "1x");                    /* no store upgrades yet */
    snprintf(val[4], sizeof val[4], "%d", st_bank);
    snprintf(val[5], sizeof val[5], "%d", st_life_coins);
    snprintf(val[6], sizeof val[6], "%.0fm", st_life_dist);
    snprintf(val[7], sizeof val[7], "%d", st_life_games);
    for (int i = 0; i < 8; i++) {
        int row = 6 + i * 2;
        gfx_text(4, row, 0xffffffff, "%s", lab[i]);
        gfx_text(40, row, 0xffffffff, "%s", val[i]);
    }
    gfx_text(2, 32, 0xffc0c0c0, "O back");
    gfx_end();
}

/* ToString("##,0"): digits grouped by thousands, plus a suffix */
static void fmt_group(char *o, int sz, long long v, const char *suf) {
    char d[24]; int n = snprintf(d, sizeof d, "%lld", v < 0 ? -v : v), k = 0;
    if (v < 0 && k < sz - 1) o[k++] = '-';
    for (int i = 0; i < n && k < sz - 1; i++) { if (i && (n - i) % 3 == 0 && k < sz - 1) o[k++] = ','; o[k++] = d[i]; }
    o[k] = 0; strncat(o, suf, sz - 1 - k);
}
/* StatsGUI: header and the eight records, label in the white font, value in the gold one */
static void stats_render(void) {
    if (!ui_ready()) { stats_render_dbg(); return; }
    gfx_begin(BG_SCREEN);
    ui_sprite_c(U_STATS_H, 240, 2, COL_W);
    static const char *lab[8] = { "Highest Score", "Longest Run", "Most Coins In A Run", "Multiplier",
                                  "Coins", "Total Coins", "Total Distance", "Total Games" };
    char val[8][24];
    fmt_group(val[0], sizeof val[0], st_best_score, "");
    fmt_group(val[1], sizeof val[1], (long long)(st_best_dist + 0.5f), "m");
    fmt_group(val[2], sizeof val[2], st_best_coins, "");
    fmt_group(val[3], sizeof val[3], score_mult, "x");
    fmt_group(val[4], sizeof val[4], st_bank, "");
    fmt_group(val[5], sizeof val[5], st_life_coins, "");
    fmt_group(val[6], sizeof val[6], (long long)(st_life_dist + 0.5f), "m");
    fmt_group(val[7], sizeof val[7], st_life_games, "");
    for (int i = 0; i < 8; i++) {
        int y = 50 + i * 25;
        ui_text_ex(F_WHITE, 0, 48, y + 2, 0.55f, COL_CREAM, "%s", lab[i]);
        ui_text_ex(F_ARTY, 2, 432, y, 0.62f, COL_W, "%s", val[i]);
        gfx_rect(44, y + 22, 392, 1, 0x60406080);
    }
    ui_hint("{O} Back");
    gfx_end();
}

static void options_render_dbg(void) {
    gfx_begin(0xff000000);
    gfx_text(29, 1, 0xff40ffff, "OPTIONS");
    static const char *lab[4] = { "SOUND VOLUME", "MUSIC VOLUME", "TUTORIAL", "CONTROLS BAR" };
    for (int i = 0; i < 4; i++) {
        int row = 8 + i * 3; unsigned int c = i == opt_sel ? 0xff40ffff : 0xffffffff;
        char v[16];
        if (i == 0) snprintf(v, sizeof v, "< %3d >", opt_sfx);
        else if (i == 1) snprintf(v, sizeof v, "< %3d >", opt_music);
        else snprintf(v, sizeof v, "< %s >", (i == 2 ? opt_tutorial : opt_bar) ? "ON" : "OFF");
        gfx_text(4, row, c, "%s%s", i == opt_sel ? "> " : "  ", lab[i]);
        gfx_text(40, row, c, "%s", v);
    }
    gfx_text(2, 32, 0xffc0c0c0, "UP/DOWN choose  LEFT/RIGHT change  O back");
    gfx_end();
}

/* OptionsGUI: Sound and Music as volume bars, Tutorial as On/Off. Texts are the original option labels. */
static void options_render(void) {
    if (!ui_ready()) { options_render_dbg(); return; }
    gfx_begin(BG_SCREEN);
    ui_sprite_c(U_OPT_H, 240, 2, COL_W);
    static const char *lab[4] = { "Sound", "Music", "Tutorial", "Controls Bar" };
    for (int i = 0; i < 4; i++) {
        int y = 62 + i * 44; int sel = i == opt_sel; unsigned c = sel ? COL_W : 0xffb0b0b0;
        if (sel) ui_text_ex(F_ARTY, 0, 20, y, 0.9f, COL_W, ">");
        ui_text_ex(F_ARTY, 0, 48, y, 0.8f, c, "%s", lab[i]);
        if (i < 2) {
            int v = i == 0 ? opt_sfx : opt_music;
            gfx_rect(238, y + 8, 164, 14, 0xff102030);
            gfx_rect(240, y + 10, 160 * v / 100, 10, sel ? 0xff40c0ff : 0xff3080b0);
            ui_text_ex(F_WHITE, 2, 456, y + 6, 0.5f, COL_CREAM, "%d", v);
        } else {
            int on = i == 2 ? opt_tutorial : opt_bar;
            ui_text_ex(F_ARTY, 0, 300, y, 0.8f, on ? COL_GOLD : COL_DIM, on ? "On" : "Off");
        }
    }
    ui_hint("{UD} Choose    {LR} Change    {O} Back");
    gfx_end();
}

/* PSP: the fog reaches a little further than the original's 100..400 (more path visible ahead; the path is generated about 600
 * units out and the scenery grid reaches 480 from the camera, so nothing appears out of the fog's edge). */
#define FOG_START 110.0f
#define FOG_END 450.0f
static void render_(float alpha);
#if TEST_HOOKS
static void render(float alpha) {                             /* perf.txt: log the CPU time spent building each frame (5 s averages) */
    static int on = -1; static unsigned acc, mx, n; static float t0;
    if (on < 0) { FILE *f = fopen("perf.txt", "r"); on = f != NULL; if (f) fclose(f); }
    if (!on) { render_(alpha); return; }
    static unsigned prev, busy_acc, busy_mx;
    unsigned a = sceKernelGetSystemTimeLow(); gfx_wait_us = 0; render_(alpha); unsigned d = sceKernelGetSystemTimeLow() - a - gfx_wait_us;
    static unsigned wait_before;   /* the GE wait measured inside the previous render_ belongs to that frame */
    if (prev) { unsigned other = a - prev, b = other + d; (void)wait_before;   /* whole frame: update etc. since the last render ended, + this render; perf logging excluded */
        if (b < 1000000) { busy_acc += b; if (b > busy_mx) busy_mx = b; }
        if (b > 12000 && b < 1000000) { FILE *f = fopen("spikes.txt", "a"); if (f) { fprintf(f, "t%.2f frame %u us: outside render %u (path gen %u), render %u\n", game_time, b, other, prof_gen_us, d); fclose(f); } } }
    if (game_time - t0 >= 5.0f) { FILE *f = fopen("perflog.txt", "a"); if (f) { fprintf(f, "  frame cpu avg %u max %u\n", busy_acc / (n + 1), busy_mx); fclose(f); } busy_acc = busy_mx = 0; }
    acc += d; if (d > mx) mx = d; n++;
    { static int nmax; int u = 0; for (int i = 0; i < MAXNODES; i++) u += nodes[i].used; if (u > nmax) nmax = u;
      if (game_time - t0 >= 5.0f) { FILE *f = fopen("perflog.txt", "a"); if (f) { fprintf(f, "  nodes max %d\n", nmax); fclose(f); } } } { static unsigned gm, gv; gm += gfx_gb_meshes; gv += gfx_gb_verts; if (game_time - t0 >= 5.0f) { FILE *f = fopen("perflog.txt", "a"); if (f) { fprintf(f, "  gb meshes %u verts %u per frame\n", gm / n, gv / n); fclose(f); } gm = gv = 0; } }
    if (game_time - t0 >= 5.0f) { FILE *f = fopen("perflog.txt", "a"); if (f) { fprintf(f, "t%.0f render avg %u us max %u us clipped %d heap used %d KB inflated %u KB in %llu ms\n", game_time, acc / (n ? n : 1), mx, gfx_gb_clipped, mallinfo().uordblks / 1024, res_inflate_bytes / 1024, res_inflate_us / 1000); fclose(f); } acc = mx = n = 0; t0 = game_time; }
    prof_gen_us = 0;
    prev = sceKernelGetSystemTimeLow();
}
#else
static void render(float alpha) { render_(alpha); }
#endif
static void render_(float alpha) {
    {   static unsigned last; unsigned now = sceKernelGetSystemTimeLow();   /* Time.smoothDeltaTime: frame to frame, smoothed */
        if (last && !paused && !in_title) { float d = (float)(now - last) * 1e-6f; if (d < 0.25f) frame_smooth += (d - frame_smooth) * 0.1f; }
        last = now; }
    if (in_store && ui_ready()) { store_render(); return; }
    if (in_options) { options_render(); return; }
    if (in_stats) { stats_render(); return; }
    if (in_objectives) { objectives_render(); return; }
    int nsteps = sim_steps > 4 ? 4 : sim_steps; sim_steps = 0;   /* camera and monkeys advance once per simulation tick, not per drawn frame */
    if (!paused) for (int s = 0; s < nsteps; s++) step_enemy_follow(STEP);
    float px = P.px + (P.x - P.px) * alpha, py = P.py + (P.y - P.py) * alpha, pz = P.pz + (P.z - P.pz) * alpha;
    if (P.dead || game_time <= 1.0f && intro) { px = P.x; py = P.y; pz = P.z; }
    float hx = (float)FX[P.heading], hz = (float)FZ[P.heading];

    /* GameCamera.Update */
    if (!P.dead) {
        float fh, fd, fo;
        if (duck) { fh = 6; fd = 60; fo = 14; }
        else if (P.jumping) { float dy = py - cam_ground; fh = 35 + dy * 0.5f; fd = 50 + dy * 0.5f; fo = 20 + dy * 0.25f; }
        else { fh = 35; fd = 50; fo = 20; }
        float dg = ground_height - cam_ground, gstep = 50 * STEP * nsteps;
        if (dg < 0) { cam_ground -= gstep; if (cam_ground < ground_height) cam_ground = ground_height; }
        else if (dg > 0) { cam_ground += gstep; if (cam_ground > ground_height) cam_ground = ground_height; }
        if (in_title) {
            /* MainMenu: camera path StartLocation (90,110,150) -> EndLocation (0,10,86) over IntroDuration 8 s, both nodes eased
             * (cubic in-out), always looking at the runner */
            float w = (title_t + (title_t < 8.0f ? alpha * STEP : 0.0f)) / 8.0f; if (w > 1) w = 1;
            w = w < 0.5f ? 4 * w * w * w : 0.5f * ((2 * w - 2) * (2 * w - 2) * (2 * w - 2) + 2);
            cam_x = 90.0f - 90.0f * w; cam_y = 110.0f - 100.0f * w; cam_z = 150.0f - 64.0f * w;
        } else if (!intro) {
            float tx = px - hx * fd, ty = cam_ground + fh, tz = pz - hz * fd;
            float vx = tx - cam_x, vy = ty - cam_y, vz = tz - cam_z, mag = sqrtf(vx * vx + vy * vy + vz * vz);
            float step = run_speed() * 1.25f * STEP * nsteps;
            if (in_countdown && cd_resurrect && cd_t < 0) {          /* resurrect: hold 1 s, then ease (cubic in-out) to the target */
                float el = res_dur + cd_t, w = el < 1.0f ? 0.0f : (el - 1.0f) / (res_dur - 1.0f); if (w > 1) w = 1; w = ease_io(w);
                cam_x = res_cam[0] + (tx - res_cam[0]) * w; cam_y = res_cam[1] + (ty - res_cam[1]) * w; cam_z = res_cam[2] + (tz - res_cam[2]) * w;
            } else if (mag > 0) { if (step >= mag) { cam_x = tx; cam_y = ty; cam_z = tz; } else { cam_x += vx / mag * step; cam_y += vy / mag * step; cam_z += vz / mag * step; } }
        } else {
            /* GameController.GameStart (intro): camera path EndLocation (0,10,86) held 0.25 s, then eased in-out (cubic,
             * MovingObject.Update) to (-20,45,210) at 2.75 s, looking back at the runner, the monkeys and the start temple */
            float t = game_time + (paused ? 0.0f : alpha * STEP), w = (t - 0.25f) / 2.5f;
            if (w < 0) w = 0; if (w > 1) w = 1;
            w = w < 0.5f ? 4 * w * w * w : 0.5f * ((2 * w - 2) * (2 * w - 2) * (2 * w - 2) + 2);
            cam_x = -20.0f * w; cam_y = 10.0f + 35.0f * w; cam_z = 86.0f + 124.0f * w;
        }
        P.t_fall = P.t_fall;                                   /* (focus point below) */
        static float fy; fy = cam_ground + fo; (void)fy;
    }
    float focus_off = duck ? 14.0f : (P.jumping ? 20.0f + (py - cam_ground) * 0.25f : 20.0f);
    Camera c = { .fov = 50.0f, .znear = 5.0f, .zfar = 550.0f, .cull_far = FOG_END };   /* past the fog end objects are the clear colour: not drawn */
    to_eng(cam_x, cam_y, cam_z, &c.eye);
    fx_set_eye(&c.eye);
    float fx = px, fy2 = cam_ground + focus_off, fz = pz;
    if (in_countdown && cd_resurrect && cd_t < 0 && res_dur > 2.5f) {   /* past a turn: the focus point eases from the old spot over 2 s */
        float w = (res_dur + cd_t) / 2.0f; if (w > 1) w = 1; w = ease_io(w);
        fx = res_focus[0] + (fx - res_focus[0]) * w; fy2 = res_focus[1] + (fy2 - res_focus[1]) * w; fz = res_focus[2] + (fz - res_focus[2]) * w;
    }
    if (!(in_countdown && cd_resurrect)) { last_focus[0] = fx; last_focus[1] = fy2; last_focus[2] = fz; }
    to_eng(fx, fy2, fz, &c.target);
    if (shake > 0) { c.eye.x += sinf((shake_dur - shake_t) * 35.0f * shake_freq) * shake; c.eye.y += sinf((shake_dur - shake_t) * 50.0f * shake_freq) * shake; }

    gfx_begin(0xff565232);
    gfx_fog(FOG_START, FOG_END, 0xff565232);
    cam_apply(&c);
    scenery_simulate(cam_x, cam_z);
    if (water_mesh && game_time > 0) {                        /* GameCamera.UpdateWater: the 200-unit Water Plane follows the camera on a 200 grid */
        /* original Water Plane is at y=-30.5, which sits inside the plank bottoms (bbox min about -31) and
         * shows through the walking surface; -35 keeps it just under the planks.
         * One plane ends inside the fog range, so 5x5 planes on the same lattice (centred on the grid point nearest the
         * camera) cover at least 400 units in every direction: the fog hides the far edge. */
        float wx = floorf(cam_x / 200.0f + 0.5f) * 200.0f, wz = floorf(cam_z / 200.0f + 0.5f) * 200.0f;
        for (int i = -3; i <= 3; i++)                         /* 7 x 7 (the fog ends past the 5 x 5's reach); frustum culling drops those behind */
            for (int j = -3; j <= 3; j++) {
                ScePspFVector3 wp; to_eng(wx + i * 200.0f, -35.0f, wz + j * 200.0f, &wp);
                gfx_draw_mesh(water_mesh, &wp, 0, 1.0f);
            }
    }
    scenery_draw();

    for (int i = 0; i < MAXNODES; i++) {
        Node *n = &nodes[i]; if (!n->used) continue;
        if (!piece_mesh[n->piece] && !piece_tried[n->piece]) {     /* not preloaded (low memory): one try; a failure is not
                                                                  * retried every frame (each try reads the Memory Stick) */
            char pth[96]; snprintf(pth, sizeof pth, "mesh/%s_prefab.pmsh", path_pieces[n->piece].name);
            piece_mesh[n->piece] = res_mesh(pth, "tex"); piece_tried[n->piece] = 1;
        }
        ScePspFVector3 p; to_eng(n->x, 0, n->z, &p);
        if (piece_mesh[n->piece]) gfx_draw_mesh(piece_mesh[n->piece], &p, 0, 1.0f);
        if (n->has_coins && coin_mesh)
            for (int k = 0; k < NCOIN; k++) {
                if (n->taken[k]) continue;
                ScePspFVector3 cp; to_eng(n->x + n->lx[k], lvl_h(n->level) + n->ly[k], n->z + n->lz[k], &cp);
                /* BonusItem.Instantiate: x2 = coinRed, x3 = coinBlue (same size as coinYellow) */
                Mesh *cmsh = n->cm[k] == 3 && bonus_blue_mesh ? bonus_blue_mesh : n->cm[k] == 2 && bonus_red_mesh ? bonus_red_mesh : coin_mesh;
                gfx_draw_mesh(cmsh, &cp, spin + k, 1.0f);
            }
    }

    gfx_flush_lightmap();                                     /* the world's queued lightmap passes, before any effect or character */

    /* power-up pickups (Pickups/pickup*_prefab): a camera-facing icon at scale 0.1 with the 11-frame sparkle loop (15 fps) on top;
     * falls back to the coin meshes if pk.ptex is missing */
    {   float pyaw = -(float)P.heading * 1.57079633f;
        int sf = (int)(fx_clock * 15.0f) % 11;
        for (int i = 0; i < MAXNODES; i++) {
            Node *n = &nodes[i];
            if (!n->used || !n->bonus || n->bonus_taken) continue;
            ScePspFVector3 bp; to_eng(n->x, n->by, n->z, &bp);
            int icon = n->bonus == BON_BOOST ? FXPK[0] : n->bonus == BON_COIN ? FXPK[1] : n->bonus == BON_INVINC ? FXPK[2] : FXPK[3];
            if (icon >= 0) {
                if (!gfx_sphere_visible(&bp, 12.0f)) continue;
                fx_draw(icon, &bp, pyaw, 0.1f, 0.1f, 0, 0xffffffff);
                fx_draw(FXSP[sf], &bp, pyaw, 0.1f, 0.1f, 0, 0xffffffff);
            } else {
                Mesh *bm = n->bonus == BON_MAGNET ? bonus_blue_mesh : n->bonus == BON_COIN ? coin_mesh : bonus_red_mesh;
                if (bm) gfx_draw_mesh(bm, &bp, spin, n->bonus == BON_COIN ? 1.5f : 1.0f);
            }
        }
    }

    if (P.inv_t > 0 && !P.dead && FXNET[0] >= 0) {            /* safety nets show while invincible: 5 frames at 15 fps, 20 x 60 units lying under the piece */
        int nf = (int)(fx_clock * 15.0f) % 5; unsigned a8 = (unsigned)(net_a * 255.0f);
        for (int i = 0; i < MAXNODES; i++) {
            Node *n = &nodes[i]; if (!n->used || !n->net) continue;
            float dx = n->x - P.x, dz = n->z - P.z; if (dx * dx + dz * dz > 300.0f * 300.0f) continue;
            ScePspFVector3 np; to_eng(n->x, n->net_y, n->z, &np);
            fx_tilt = n->net_tilt; fx_draw(FXNET[nf], &np, -(float)(n->net_dir - 1) * 1.57079633f, 0.25f, 0.25f, 1, (a8 << 24) | (a8 << 16) | (a8 << 8) | a8); fx_tilt = 0;
        }
    }

    float yaw = -(float)P.heading * 1.57079633f;
    if ((!P.dead || P.falling) && !P.hidden) {
        skin_tint = 0xffffffff;
        if (P.inv_t > 0 && !P.dead) {                         /* HasInvincibility: half transparent; the last 2.5 s the alpha saw-tooths 0.5 -> 0 every quarter second */
            float al = 0.5f;
            if (P.inv_t <= 2.5f && !(P.has_boost && P.boost_dist >= 50.0f)) al = 0.5f * (1.0f - fmodf(P.inv_t, 0.25f) / 0.25f);
            if (cd_resurrect && in_countdown) { float r = cd_t * 0.5f; if (r < 0) r = 0; if (r < al) al = r; }   /* fades in from nothing after a resurrect */
            skin_tint = ((unsigned)(al * 255.0f) << 24) | 0xffffff;
        }
        anim_apply(&ap, skin);
        skin_tint = 0xffffffff;
        ScePspFVector3 pp; to_eng(px, py, pz, &pp);
        if (P.inv_t > 0 && !P.dead && glow_tex && glow_tex->ok) { skin_override = glow_tex; skin_uoff = fmodf(fx_clock * 2.0f, 1.0f); }   /* SetInvincibilityTexture: the glow texture scrolls 2 uv/s */
        gfx_draw_skin(skin, &pp, yaw, 1.0f);
        skin_override = NULL;
        if (fx_ready()) {
            ScePspFVector3 ep; float back = 1.0f;
            #define FXPOS(dx, dy, dz) (to_eng(px - hx * (dx), (dy), pz - hz * (dx), &ep))
            if (P.over_ground && FXS >= 0) {                  /* ShadowSpot: always at the ground height, 1.86 behind the runner */
                FXPOS(1.86f, ground_height + 0.1f, 0); fx_draw(FXS, &ep, yaw, 0.084f, 0.1f, 1, 0xffffffff);
            }
            if (dust_t >= 0) {                                /* Dust: 9 frames at 30 fps lying on the track behind the feet */
                int fi = (int)(dust_t * 30.0f); if (fi > 8) fi = 8;
                FXPOS(1.3f, ground_height + 0.2f, 0); fx_draw(FXD[fi], &ep, yaw, 0.2f, 0.2f, 1, 0xffffffff);
            }
            if (P.has_boost) {   /* BoostEffect: 12 units toward the camera, 5 above the feet */
                float a = 0.8f; if (P.boost_dist < 50.0f) a = 0.8f - fmodf(fx_clock * 2.0f, 0.8f);
                int fi = (int)(fx_clock * 30.0f) % 9;
                FXPOS(12.0f, py + (P.sliding ? 0.0f : 5.0f), 0); fx_draw(FXB[fi], &ep, yaw, 0.2f, 0.2f, 0, ((unsigned)(a * 255.0f) << 24) | 0xffffff);
            }
            if (P.vac_t > 0) {                                /* MagnetEffect: 12 toward the camera at chest height */
                float a = 0.8f; if (P.vac_t < 2.5f) a = 0.8f - fmodf(fx_clock * 2.0f, 0.8f);
                int fi = (int)(fx_clock * 10.0f) % 7;
                FXPOS(12.0f, py + (P.sliding ? 2.0f : 6.0f), 0); fx_draw(FXM[fi], &ep, yaw, 0.1f, 0.1f, 0, ((unsigned)(a * 255.0f) << 24) | 0xffffff);
            }
            if (pk_t >= 0) {                                  /* PickupEffect: 7 frames at 15 fps above and behind the runner */
                int fi = (int)(pk_t * 15.0f); if (fi > 6) fi = 6;
                FXPOS(2.46f, py + 6.8f, 0); fx_draw(FXP[fi], &ep, yaw, 0.2f, 0.2f, 0, ((unsigned)(0.8f * 255.0f) << 24) | 0xffffff);
            }
            if (wing_on && !P.sliding) {                      /* AngelWings: pickupAngelWings (30 s) or the flaming permaWings */
                int perma = wing_t > 1000.0f, cid = char_active;
                float num = 10.0f;
                if (cid == 0 && P.jumping) num = 9.5f;
                if (cid >= 1 && cid <= 4) num = P.jumping ? 8.5f : 9.5f;
                else if (cid == 5 || cid == 6) num = P.jumping ? 9.0f : 10.0f;
                if (perma) num -= P.jumping ? (cid != 0 ? 1.5f : 2.5f) : (cid != 0 ? 2.0f : 1.5f);
                back = P.jumping ? 3.0f : 1.0f;
                float a = 0.8f; if (!perma && wing_t < 2.5f) a = 0.8f - fmodf(fx_clock * 2.0f, 0.8f);
                int fi = (int)(fx_clock * 30.0f) % 5;
                FXPOS(back, py + num + 2.0f - 1.26f, 0); fx_draw(perma ? FXPW[fi] : FXW[fi], &ep, yaw, 0.075f, 0.07f, 0, ((unsigned)(a * 255.0f) << 24) | 0xffffff);
            }
            #undef FXPOS
            {   int ff = (int)(fx_clock * 15.0f) % 10;        /* flame towers: "Flame Position" scale 0.15, fire1-10 at 15 fps */
                for (int q = 0; q < MAXNODES; q++) {
                    Node *fn = &nodes[q]; if (!fn->used || fn->obst != OB_FLAME || fn->cleared) continue;
                    float dx = fn->x - P.x, dz = fn->z - P.z; if (dx * dx + dz * dz > 400.0f * 400.0f) continue;
                    int hz = is_horz(fn->type);               /* Flame Position: Vert (0, 20.83, 1.11), Horz (-1.08, 21.33, 0) */
                    ScePspFVector3 fp; to_eng(fn->x + (hz ? -1.0776f : 0.0f), lvl_h(fn->level) + (hz ? 21.3325f : 20.835f), fn->z + (hz ? 0.0f : 1.1063f), &fp);
                    /* the Flame is a fixed NGUI quad across the path (no FaceCamera): upright, facing along the piece */
                    if (gfx_sphere_visible(&fp, 14.0f)) { fx_fixed = 1; fx_draw(FXF[ff], &fp, hz ? 1.57079633f : 0.0f, 0.15f, 0.15f, 0, 0xffffffff); fx_fixed = 0; }
                }
            }
        }
    }


    if (monster && monster_run && !in_title) {                /* enemies: 8 during the intro, then 3 (none behind the main menu) */
        int count = intro ? 8 : 3, posed = 0;                 /* one shared pose, skinned only if a monkey is on screen */
        for (int i = 0; i < count; i++) {
            float fb = 6.0f * EFB[i], lr = 12.0f * ELR[i];
            if (P.dead && P.death == D_EATEN) lr *= 0.25f;
            float bx = px, bz = pz;
            if (!P.falling && !(P.dead && P.death == D_EATEN)) {      /* drift toward the lane centre */
                if (!(P.heading & 1)) { float sg = px > 0 ? 1.0f : -1.0f; float ln = (float)((int)(px + sg * 30.0f) / 60) * 60.0f; bx = px + (ln - px) * 0.5f; }
                else { float sg = pz > 0 ? 1.0f : -1.0f; float ln = (float)((int)(pz + sg * 30.0f) / 60) * 60.0f; bz = pz + (ln - pz) * 0.5f; }
            }
            float rx = (float)FZ[P.heading], rz = (float)-FX[P.heading];   /* transform.right */
            float ex = bx - hx * (enemy_follow + fb) + rx * lr, ez = bz - hz * (enemy_follow + fb) + rz * lr;
            float ey = ej_y[i];                                       /* own jump (HandleDelayedJumping / Enemy.Update) */
            /* GameController.SimulateEnemies skips repositioning while the player falls: the monkeys hold still */
            if (P.falling) { ex = mon_x[i]; ez = mon_z[i]; ey = mon_y[i]; }
            else { mon_x[i] = ex; mon_z[i] = ez; mon_y[i] = ey; }
            ScePspFVector3 ep; to_eng(ex, ey, ez, &ep);
            if (gfx_sphere_visible(&ep, 14.0f)) { if (!posed) { anim_apply(&mp, monster); posed = 1; } gfx_draw_skin(monster, &ep, yaw, 0.7f); }
        }
    }

    if (!paused && !in_title) {                               /* HUD is hidden behind the pause menu and the main menu (GameInterface.HideAll) */
    if (ui_ready()) {
        /* original HUD (GamePlay scene). The UI camera is orthographic size 480, so one UI unit = 272/960 px; every position below
         * is the scene's unit value (sprite trim offsets applied) times HU. Top-right sprites are placed from the right edge. */
#define HU 0.2833f
#define HUN(v) ((int)((v) * HU + 0.5f))
#define HK 1.2f                                    /* PSP: corner HUD 20% larger (hud2psp.py HUD_K renders those frames at this size) */
#define HC(v) ((int)((v) * HU * HK + 0.5f))
        int hud_ok = H_TOTEM >= 0 && H_BOARD >= 0;
        if (hud_ok && P.dead) { }                                                         /* the end-of-run card replaces the HUD */
        else if (hud_ok) {
            ui_sprite(H_JA, 480 - HC(768), 0, COL_W);                                   /* vines hanging along the top right */
            ui_sprite(H_JB, 480 - HC(172), 0, COL_W);
            ui_sprite(H_JC, 480 - HC(110), HC(209), COL_W);
            ui_sprite(H_PLS, 480 - HC(270), HC(22), COL_W);                            /* score plank */
            ui_sprite(H_PLC, 480 - HC(258), HC(76), COL_W);                            /* coin plank */
            ui_sprite(H_BOARD, 480 - HC(98), 0, COL_W);                                 /* scoreboard stone */
            {   /* PSP: numbers a little larger than the original (56 / 36 units) with a drop shadow, for the small screen */
                float sc = 64.0f * HU * HK / ui_font_height(F_WHITE); int ty = HC(55) - (int)(ui_font_height(F_WHITE) * sc / 2);
                ui_text_ex(F_WHITE, 2, 480 - HC(30) + 1, ty + 1, sc, 0xc0000000, "%d", score);
                ui_text_ex(F_WHITE, 2, 480 - HC(30), ty, sc, COL_W, "%d", score);
                sc = 48.0f * HU * HK / ui_font_height(F_WHITE); ty = HC(104) - (int)(ui_font_height(F_WHITE) * sc / 2);
                ui_text_ex(F_WHITE, 2, 480 - HC(34) + 1, ty + 1, sc, 0xc0000000, "%d", coins);
                ui_text_ex(F_WHITE, 2, 480 - HC(34), ty, sc, 0xff00d6f6, "%d", coins); }
            ui_sprite(H_TOTEM, 0, 0, COL_W);                                             /* totem + bonus meter (progress sprite drains from the top) */
            float fr = (float)coins_for_bonus / 100.0f; if (fr > 1) fr = 1;
            int bh = HC(352), fh = (int)(bh * fr + 0.5f);
            if (fh > 0) { int pw, ph0; ui_frame_size(H_PROG, &pw, &ph0); if (bh > ph0) bh = ph0; if (fh > bh) fh = bh; ui_sprite_part(H_PROG, 0, bh - fh, pw, fh, 0, HC(107) + bh - fh, COL_W); }
            ui_sprite(H_CAP, 0, HC(101), COL_W);
            static const int ex[4] = { 0, 18, 10, 12 }, ey[4] = { 40, 40, 66, 58 };       /* emblem trim offsets: pieces appear at bonus levels 2..5 */
            for (int e = 0; e < 4; e++) if (bonus_level > e + 1) ui_sprite(H_EMB[e], HC(ex[e]), HC(ey[e]), COL_W);
            if (bonus_ban_t > 0 && bonus_ban_lv >= 2) {                                   /* bonus100/250/500/1000 flies right and fades */
                float k = 1.0f - bonus_ban_t; int bi = bonus_ban_lv - 2; if (bi > 2) bi = 2;
                int bw, bhh; ui_frame_size(H_BONUS[bi], &bw, &bhh);
                unsigned al = (unsigned)(200.0f * bonus_ban_t); ui_sprite(H_BONUS[bi], HUN(100 + 430 * k) - bw / 2, HUN(80) - bhh / 2, (al << 24) | 0xffffff);
            }
            if (sparks_on && H_SPARK >= 0) for (int i = 0; i < 25; i++) {
                const Spark *k = &sparks[i]; float t = k->age - k->delay; if (t < 0 || t > k->life) continue;
                float f = t / k->life; unsigned al = (unsigned)(255.0f * (1.0f - f));
                ui_sprite_scaled(H_SPARK, (int)(k->x + k->vx * t), (int)(k->y + k->vy * t), 0.3f + 1.2f * f, (al << 24) | 0xffffff);
            }
            for (int i = 0; i < 48; i++) {                    /* GUI coin particles */
                GPart *g = &gp[i]; if (g->age >= g->life || g->delay > 0) continue;
                float f = g->age / g->life, sc = g->s0 + (g->s1 - g->s0) * f, al = g->fade_out ? 1.0f - f : (0.5f + 0.5f * f);
                int fr = g->kind == 2 ? U_COINR : g->kind == 3 ? U_COINB : U_COIN; if (fr < 0) fr = U_COIN;
                int fw, fh; ui_frame_size(fr, &fw, &fh); if (fw < 1) continue;
                ui_sprite_scaled(fr, 240 + (int)(g->x * HU), 136 - (int)(g->y * HU), 80.0f * sc * HU / fw, ((unsigned)(al * 255.0f) << 24) | 0xffffff);   /* relative to the GameGUI root = screen centre */
            }
            if (mb_t >= 0 && H_MSGB >= 0) {                                               /* MessageBoard: pivot top, local y 270 (up) <-> 80 (down) under the top edge */
                float y = mb_t < 0.25f ? 270.0f - 190.0f * mb_t / 0.25f : mb_t < 2.0f ? 80.0f : 80.0f + 190.0f * (mb_t - 2.0f) / 0.25f;
                ui_sprite_c(H_MSGB, 240, -(int)(y * HU + 0.5f), COL_W);   /* not a corner frame: plain HU scale */
                ui_text_ex(F_ARTY, 1, 240, (int)((219.88f - y) * HU) - 9, 0.62f, COL_W, "%s", mb_txt);   /* label: centre 219.88 below the board top */
            }
            if (hs_pop_t > 0 && U_HIGH >= 0) {                                            /* "New high score" message: grows 0.5 -> 3 x and fades over 2 s */
                float f = 1.0f - hs_pop_t / 2.0f, k = (0.5f + 2.5f * f) * 0.5666f;
                unsigned al = (unsigned)(255.0f * (1.0f - f));
                ui_sprite_scaled(U_HIGH, 240, 23 + (int)(50.0f * f * f * 2.0f), k, (al << 24) | 0xffffff);
            }
            for (int i = 0; i < 4; i++) {                                                 /* tutorial hint arrows (HintSprite): alpha 1 -> 0 over 0.75 s */
                const Hint *h = &hints[i]; if (h->fr < 0 || h->age >= 0.75f) continue;
                unsigned al = (unsigned)(255.0f * (1.0f - h->age / 0.75f));
                ui_sprite_scaled(h->fr, 240 + (int)(h->x * HU), 136 - (int)(h->y * HU), 1.0f, (al << 24) | (al << 16) | (al << 8) | al);
            }
            if (pop_t > 0 && pop_fr >= 0) {                                               /* "Nice job": from y 400, grows 0.5 -> 3 x, falls, fades over 2 s */
                float f = 1.0f - pop_t / 2.0f, k = (0.5f + 2.5f * f) * 0.5666f;
                unsigned al = (unsigned)(255.0f * (1.0f - f));
                ui_sprite_scaled(pop_fr, 240, 23 + (int)(50.0f * f * f * 2.0f), k, (al << 24) | 0xffffff);
            }
            if (!P.dead) {                                                                /* "Lower Right": Idol Sprite 116x190 and Pause Sprite 38x42 at (-31.5,-2), both pivot bottom-right */
                int iw = 0, ih = 0; ui_frame_size(H_IDOLH, &iw, &ih);
                if (iw > 0) ui_sprite(H_IDOLH, 480 - iw, 272 - ih, COL_W);              /* the idol on its pedestal, bottom-right corner */
                if (!(opt_bar || autopilot)) {                                        /* (while the controls bar is up it shows "START Pause" itself) */
                    int g = glyph_id("START", 5);                                       /* PSP: the touch pause button becomes a START prompt, set into the */
                    if (g >= 0 && iw > 0) {                                             /* pedestal's stone plaque (47% across, 84% down the idol picture) */
                        int gx = 480 - iw + (int)(iw * 0.47f), gy = 272 - ih + (int)(ih * 0.84f);
                        ui_sprite_scaled(g, gx, gy, (float)iw * 0.8f / 34.0f, 0xf0ffffff);
                        int th = (int)(ui_font_height(F_WHITE) * 0.42f);              /* labelled, like the prompts in the bar */
                        ui_text_ex(F_WHITE, 2, 480 - iw - 2 + 1, gy - th / 2 + 1, 0.42f, 0xc0000000, "Pause");
                        ui_text_ex(F_WHITE, 2, 480 - iw - 2, gy - th / 2, 0.42f, COL_CREAM, "Pause");
                    } else ui_sprite(H_PAUSE, 480 - HUN(31.5f + 38), 272 - HUN(42 - 2), COL_W);
                }
            }
        } else {                                                                          /* HUD atlas missing: simple plaques */
            ui_sprite(U_PSCORE, 6, 4, COL_W);
            ui_text_ex(F_ARTY, 2, 6 + 128, 4 + 3, 0.62f, COL_W, "%d", score);
            ui_sprite(U_PCOINS, 480 - 6 - 129, 4, COL_W);
            ui_text_ex(F_ARTY, 2, 480 - 12, 4 + 2, 0.55f, COL_W, "%d", coins);
            if (U_PAUSEI >= 0 && !P.dead) ui_sprite(U_PAUSEI, 480 - 16 - 19, 272 - 1 - 21, COL_W);
        }
        /* (no power-up timer lines: the original HUD shows power-ups only through their effects) */
        if ((dist_total < 100.0f || hs_show) && !tut_mode && !P.dead && H_HS >= 0) {                /* BonusStartButtons: owned single-use items at the start of a run */
            int by = 136 - HUN(295), bw0, bh0; ui_frame_size(H_HS, &bw0, &bh0);          /* Bonus Start Buttons at (+-127, 295) / (0, 186) from the screen centre */
            /* PSP: each named, with its button and how many are owned; the two top ones are spread wider so the names fit */
            static const char *hs_txt[3] = { "{T} Head Start x%d", "{SELECT} Mega Head Start x%d", "{O} Perma-Wings x%d" };
            static const int hs_dx[3] = { -92, 92, 0 };
            int hs_fr[3] = { H_HS, H_MHS, H_PW };
            for (int k = 0; k < 3; k++) {
                if (store_util[k] <= 0) continue;
                int cx = 240 + hs_dx[k], ty = k == 2 ? by + bh0 + 22 : by;          /* (Perma-Wings a row lower than the original, under the labels) */
                char b[48]; snprintf(b, sizeof b, hs_txt[k], store_util[k]);
                int tw = prompt_walk(0, F_WHITE, 0, 0, 0.38f, 1.0f, COL_GOLD, b);
                ui_sprite_c(hs_fr[k], cx, ty - bh0 / 2, COL_W);
                gfx_rect(cx - tw / 2 - 5, ty + bh0 / 2 + 1, tw + 10, 16, 0x90000000);
                ui_prompt(1, cx, ty + bh0 / 2 + 9, 0.38f, COL_GOLD, b);
            }
        }
        {   /* AngelWingIndicator: slides in from the right edge while wings are ready (count > 0, no recharge, not permanent, not the
             * tutorial) and back out otherwise. The port also keeps the active wings' time left on screen while they run. */
            static float wslide = 1.0f;                      /* 0 = in, 1 = off screen */
            int ready = !tut_mode && wing_count > 0 && wing_recharge <= 0 && !wing_on;
            float tgt = ready || wing_on ? 0.0f : 1.0f, st = 1.0f / 60.0f / 0.2f;
            wslide = wslide < tgt ? (wslide + st > tgt ? tgt : wslide + st) : (wslide - st < tgt ? tgt : wslide - st);
            if (wslide < 1.0f) {
                int wx = hud_ok ? 480 - HC(126) : 470 - 63, wy = hud_ok ? HC(120) : 80, wr = hud_ok ? 480 - 5 : 470 - 4;
                int off = (int)(wslide * (480 - wx) + 0.5f); wx += off; wr += off;
                ui_sprite(hud_ok ? H_PLW : U_PWINGS, wx, wy, COL_W);
                if (wing_on) { if (wing_t > 1000.0f) ui_text_ex(F_WHITE, 2, wr, wy + (hud_ok ? -1 : 1), hud_ok ? 0.36f : 0.3f, COL_W, "Perma"); else ui_text_ex(F_WHITE, 2, wr, wy + (hud_ok ? -1 : 1), hud_ok ? 0.36f : 0.3f, COL_W, "%2.0f", wing_t); }
                else ui_text_ex(F_WHITE, 2, wr, wy + (hud_ok ? -1 : 1), hud_ok ? 0.36f : 0.3f, COL_W, "x%d", wing_count);
            }
        }
    } else {
    gfx_text(1, 1, 0xff00ffff, "SCORE %6d", score);
    gfx_text(55, 1, 0xff00ffff, "COINS %3d", coins);
    gfx_text(24, 1, 0xff40c0ff, "LV%d %3d/100 x%d", bonus_level, coins_for_bonus, score_mult);
    if (tut_mode) gfx_text(24, 3, 0xff40ffff, "TUTORIAL %d/5", tut_id < 5 ? tut_id + 1 : 5);
    if (P.inv_t > 0) gfx_text(1, 4, 0xffffa040, "INVINCIBLE %2.0f", P.inv_t);
    if (P.vac_t > 0) gfx_text(24, 4, 0xffffff40, "MAGNET %2.0f", P.vac_t);
    if (P.boost_dist > 0) gfx_text(40, 4, 0xff40ff40, "BOOST");
    if (wing_on) gfx_text(56, 4, 0xffffffff, "WINGS %2.0fs", wing_t);
    else if (wing_recharge > 0) gfx_text(56, 4, 0xff8080ff, "WINGS %2.0fs", wing_recharge);
    else if (wing_count > 0) gfx_text(56, 4, 0xffffffff, "WINGS x%d", wing_count);
    }
    if (in_countdown && cd_t > 0 && ui_ready()) {                          /* Count Down Timer sprite (128 units) at (0, 172): 3, 2, 1 */
        int n = (int)(4.0f - cd_t); if (n < 1) n = 1; if (n > 3) n = 3;
        if (H_CD[n - 1] >= 0) ui_sprite_scaled(H_CD[n - 1], 240, 136 - (int)(172 * 0.2833f), 1.0f, 0xffffffff);
        else {
        float sc = 128.0f * 0.2833f / ui_font_height(F_ARTY) * 1.6f;
        ui_text_ex(F_ARTY, 1, 240, 136 - (int)(172 * 0.2833f) - (int)(ui_font_height(F_ARTY) * sc / 2), sc, COL_W, "%d", n);
        }
    }
#if DEBUG_HUD
    if (autopilot) {                                          /* debug lines only for bot captures */
        gfx_text(1, 2, 0xffffffff, "FPS %4.1f  draws %d  culled %d", engine_fps(), gfx_draw_calls(), gfx_culled());
        gfx_text(1, 3, 0xffc0ffc0, "dist %5.0f  turns %d  heading %d  stumble %3.1f", dist_total, turns_made, P.heading, P.stumble_kill);
        gfx_text(1, 5, 0xff40ffff, "pickups %d  inv %2.0f  magnet %2.0f  boost %3.0f  speed %3.0f", pickups_taken, P.inv_t, P.vac_t, P.boost_dist, run_speed());
        gfx_text(1, 6, 0xff40ffff, "py %5.1f  x %6.1f z %6.1f  ne2 %d  live %d  og %d", P.y, P.x, P.z, dbg_ne2, dbg_used, P.over_ground);
        gfx_text(1, 7, 0xff8080ff, "%s", last_death);
        gfx_text(1, 8, 0xff80ff80, "safety-net straights %d  gap frames %d", dbg_fallback, dbg_gaps);
        gfx_text(1, 9, 0xff80ff80, "%s", dbg_gap_first);
    }
#endif
    if (P.dead) {
        if (ui_ready()) {                                     /* end-of-run card: cause, score, banner, retry prompt */
            gfx_rect(0, 54, 480, 178, 0x80000000);
            ui_text_ex(F_ARTY, 0, 14, 56, 0.75f, 0xff6060ff, "%s", death_name[P.death]);
            ui_text_ex(F_WHITE, 0, 14, 90, 0.5f, COL_DIM, "Score");
            ui_text_ex(F_ARTY, 0, 14, 104, 0.95f, COL_W, "%d", score);
            ui_sprite(U_COINSMALL, 14, 138, COL_W);
            ui_text_ex(F_ARTY, 0, 58, 138, 0.6f, COL_W, "%d", coins);
            if (new_best) ui_sprite(U_HIGH, 170, 112, COL_W);
            else if (score > 0) ui_sprite(U_NICE, 170, 112, COL_W);
            if (!autopilot && P.t_dead > 1.5f) {
                ui_hint("{X} Run Again    {O} Main Menu");
            }
        } else {
        gfx_text(22, 13, 0xff4040ff, "%s", death_name[P.death]);
        gfx_text(22, 14, 0xffffffff, "SCORE %d  COINS %d", score, coins);
        if (!autopilot && P.t_dead > 1.5f) gfx_text(19, 16, 0xffc0ffc0, "PRESS X TO RETRY");
        }
        if (death_pick_idx >= 0) {                            /* illustration (128x128) at the right, caption wrapped on the left */
            const DeathEntry *de = &death_entries[death_pick_idx];
            Texture *dt = res_texture_cached_only(de->image);   /* preloaded at run start (death_preload) */
            if (!dt) { if (death_img_for != death_pick_idx) { res_texture_free(death_img); death_img = res_texture_uncached(de->image); death_img_for = death_pick_idx; } dt = death_img; }
            if (dt) {
                gfx_bind_texture(dt);
                sceGuDisable(GU_DEPTH_TEST);
                TitleVert *v = sceGuGetMemory(2 * sizeof(TitleVert));
                v[0] = (TitleVert){ 0, 0, 0xffffffff, 340, 60, 0 };         /* TitleVert: u, v, colour, x, y, z */
                v[1] = (TitleVert){ 128, 128, 0xffffffff, 468, 188, 0 };
                sceGuDrawArray(GU_SPRITES, GU_TEXTURE_16BIT | GU_COLOR_8888 | GU_VERTEX_16BIT | GU_TRANSFORM_2D, 2, NULL, v);
                sceGuEnable(GU_DEPTH_TEST);
            }
            /* wrap the caption to 26 characters per line, at most 4 lines */
            const char *cap = de->ncap > 0 ? de->caps[death_cap_idx] : "";
            if (ui_ready()) ui_text_wrap(F_WHITE, 14, 180, 450, 14, 0.42f, COL_CREAM, cap);   /* below the score block */
            else {
            char line[40] = "", word[40]; int ll = 0, row = 19, lines = 0;
            const char *p = cap;
            while (*p) {
                int wl = 0;                                   /* next word */
                while (*p == ' ') p++;
                while (*p && *p != ' ' && wl < 26) word[wl++] = *p++;
                while (*p && *p != ' ') p++;                  /* over-long word: rest dropped */
                word[wl] = 0;
                if (!wl) break;
                if (ll > 0 && ll + 1 + wl > 26) {             /* line full: print it */
                    if (lines < 4) gfx_text(2, row++, 0xffffffff, "%s", line);
                    lines++; ll = 0; line[0] = 0;
                }
                if (ll > 0) line[ll++] = ' ';
                memcpy(line + ll, word, wl); ll += wl; line[ll] = 0;
            }
            if (ll > 0 && lines < 4) gfx_text(2, row, 0xffffffff, "%s", line);
            }
        }
    }
    if (tut_mode && !intro && tut_t > 1.0f && tut_t < 3.5f + tut_extra) {
        int ti = tut_id < 0 ? 0 : tut_id > 5 ? 5 : tut_id;
        if (ui_ready() && H_TUT[ti] >= 0) {                   /* GameController tutorial sprite: fades in at 4/s after 1 s, out at 2/s after 3 s */
            float al = (tut_t - 1.0f) * 4.0f; if (al > 1.0f) al = 1.0f;
            if (tut_t > 3.0f + tut_extra) al = 1.0f - (tut_t - 3.0f - tut_extra) * 2.0f;
            if (al < 0) al = 0;
            int ty = 136 - HUN(94.5f);                       /* both tutorial sprites sit, centred, on the same anchor (scene: 94.5 units above centre) */
            /* the atlas frames are trimmed out of larger canvases and NGUI keeps the canvas centred on the anchor, so each picture
             * is shifted by its trim offset (Tutorial.json spriteSourceSize vs sourceSize, in screen px): the tilt text sits
             * below the phone animation */
            static const int toff[6] = { -1, -1, -6, 28, -4, -3 };
            unsigned int ac = ((unsigned)(al * 255.0f) << 24) | 0xffffff;
            if (ti >= 4) ui_sprite_scaled(H_TUT[ti], 240, ty + toff[ti], 1.0f, ac);   /* meter / good luck: no phone wording, as drawn */
            else {                                            /* swipe / tilt pictures: the original arrows with PSP button wording */
                unsigned int tc = ((unsigned)(al * 255.0f) << 24) | 0xa0e8f8;   /* the tutorial lettering's cream */
                int aw, ah;
                if (ti == 0) {
                    ui_frame_size(H_ARR[0], &aw, &ah);
                    ui_sprite_scaled(H_ARR[0], 240 - 92, ty, 1.0f, ac); ui_sprite_scaled(H_ARR[1], 240 + 92, ty, 1.0f, ac);
                    prompt_walk(1, F_WHITE, 240 - prompt_walk(0, F_WHITE, 0, 0, 0.62f, 1.25f, tc, "{L} {R}") / 2, ty - 12, 0.62f, 1.25f, tc, "{L} {R}");
                    ui_text_ex(F_WHITE, 1, 240, ty + 2, 0.62f, tc, "to Turn");
                } else if (ti == 1 || ti == 2) {
                    const char *t = ti == 1 ? "{X} to Jump" : "{S} to Slide";
                    int w = prompt_walk(0, F_WHITE, 0, 0, 0.7f, 1.3f, tc, t);
                    ui_sprite_scaled(H_ARR[ti == 1 ? 2 : 3], 240, ty + (ti == 1 ? -26 : 30), 1.0f, ac);
                    prompt_walk(1, F_WHITE, 240 - w / 2, ty + (ti == 1 ? 14 : -10), 0.7f, 1.3f, tc, t);
                } else {
                    const char *t = "{NUB} Lean to Collect Coins";
                    int w = prompt_walk(0, F_WHITE, 0, 0, 0.6f, 1.25f, tc, t);
                    prompt_walk(1, F_WHITE, 240 - w / 2, ty, 0.6f, 1.25f, tc, t);
                }
            }
        } else if (ui_ready()) {                              /* hint on a dark band so it reads over any scenery */
            const char *tt = tut_text(tut_id);
            int tw = prompt_walk(0, F_WHITE, 0, 0, 0.55f, 1.0f, COL_GOLD, tt);
            gfx_rect(240 - tw / 2 - 12, 92, tw + 24, 26, 0xa0000000);
            ui_prompt(1, 240, 105, 0.55f, COL_GOLD, tt);
        } else gfx_text(3, 10, 0xff40ffff, "%s", tut_text(tut_id));
    }
    if (!P.dead && (opt_bar || autopilot)) {                      /* the controls bar during runs (Options > Controls Bar turns it off) */
        if (ui_ready()) ui_hint("{LR}{L}{R} Turn   {X} Jump   {S} Slide   {NUB} Lean   {START} Pause");
        else gfx_text(1, 32, 0xffc0c0c0, "nub lean  L/R turn  X jump  [] slide  START pause");
    }
    }
    if (paused) pause_draw();
    if (in_title) title_overlay();
#if TEST_HOOKS
    if (gfx_gb_check && gfx_gb_drops) {                       /* gb.txt: log frames where the real GE would drop triangles */
        FILE *lf = fopen("gbdrops.txt", "a");
        if (lf) { const Mesh *w = gfx_gb_worst; fprintf(lf, "t%.2f d%.0f drops %d/%d worst %d nv%u bb %.0f %.0f %.0f %.0f %.0f %.0f\n", game_time, dist_total, gfx_gb_drops, gfx_gb_tris, gfx_gb_worst_n, w ? w->nvert : 0, w ? w->bmin[0] : 0, w ? w->bmin[1] : 0, w ? w->bmin[2] : 0, w ? w->bmax[0] : 0, w ? w->bmax[1] : 0, w ? w->bmax[2] : 0); fclose(lf); }
    }
    gfx_gb_drops = gfx_gb_tris = gfx_gb_worst_n = 0; gfx_gb_worst = NULL;
#endif
    gfx_end();
}

/* ---- Run save (GameController.OnApplicationQuit / SavedGame): HOME > quit in the middle of a run writes run.sav next to the
 * EBOOT; the next launch puts that run back, paused (OnApplicationPause: PauseGameGUI.Show), and deletes the file. The run is the
 * variables below plus the path graph, whose pointers are stored as node indices. Animation and effect timers start fresh. ---- */
#define RUN_MAGIC 0x32535552u                                 /* "RUS2" */
typedef struct { void *p; int n; } RunVar;
#define RV(x) { (void *)&(x), (int)sizeof(x) }
static const RunVar run_vars[] = {
    RV(root_origin), RV(path_level), RV(rng), RV(coin_dbl), RV(coin_tri), RV(S), RV(since_power), RV(P), RV(ground_height),
    RV(game_time), RV(intro), RV(stumble_delay), RV(turn_snap), RV(dist_total), RV(dist_remainder), RV(dist_turn_section),
    RV(dist_level), RV(score), RV(coins), RV(coins_for_bonus), RV(turns_made), RV(bonus_level), RV(bonus_level_max),
    RV(n_boost), RV(n_magnet), RV(n_invis), RV(n_mega), RV(res_count), RV(used_headstart), RV(used_powers), RV(did_stumble),
    RV(max_nocoin_dist), RV(pickups_taken), RV(enemy_follow), RV(ey_hist), RV(ey_i), RV(mon_x), RV(mon_z), RV(mon_y),
    RV(ej_y), RV(ej_vy), RV(ej_delay), RV(ej_jv), RV(ej_jump), RV(ej_pending), RV(cam_x), RV(cam_y), RV(cam_z), RV(cam_ground),
    RV(hs_pop_done), RV(mb_last), RV(wing_on), RV(wing_t), RV(wing_recharge), RV(cur_level), RV(scn), RV(scn_gx), RV(scn_gz),
    RV(scn_minx), RV(scn_minz), RV(scn_mask), RV(scn_rng), RV(coin_since), RV(coin_seq), RV(char_active), RV(shake),
};
static int run_idx(const Node *n) { return n ? (int)(n - nodes) + 1 : 0; }
static Node *run_ptr(int i) { return i > 0 && i <= MAXNODES ? &nodes[i - 1] : NULL; }
static void run_save(void) {
    if (!root || P.dead || in_title || tut_mode || autopilot || in_store || in_options || in_stats || in_objectives) return;
    char cwd[96], tmpp[128], finp[128]; if (!getcwd(cwd, sizeof cwd)) return;
    snprintf(tmpp, sizeof tmpp, "%s/run.tmp", cwd); snprintf(finp, sizeof finp, "%s/run.sav", cwd);
    FILE *f = fopen(tmpp, "wb"); if (!f) return;              /* written to run.tmp, renamed when complete: never a half run.sav */
    unsigned magic = RUN_MAGIC; int nv = sizeof run_vars / sizeof run_vars[0], sz = sizeof(Node);
    fwrite(&magic, 4, 1, f); fwrite(&nv, 4, 1, f); fwrite(&sz, 4, 1, f);
    for (int i = 0; i < nv; i++) { fwrite(&run_vars[i].n, 4, 1, f); fwrite(run_vars[i].p, run_vars[i].n, 1, f); }
    int ix[3] = { run_idx(root), run_idx(last_turn), run_idx(snap_node) }; fwrite(ix, sizeof ix, 1, f);
    for (int i = 0; i < MAXNODES; i++) {
        Node n = nodes[i];
        for (int d = 0; d < 5; d++) n.nb[d] = (Node *)(intptr_t)run_idx(nodes[i].nb[d]);
        fwrite(&n, sizeof n, 1, f);
    }
    int bad = ferror(f); if (fclose(f) != 0) bad = 1;
    if (bad) { sceIoRemove(tmpp); return; }
    sceIoRemove(finp); sceIoRename(tmpp, finp);
}
static int run_load(void) {
    FILE *f = fopen("run.sav", "rb"); if (!f) return 0;         /* 1 resumed, 0 no saved run, -1 unusable file */
    unsigned magic = 0; int nv = 0, sz = 0, ok = 1, keep_char = char_active;
    static unsigned char tmp[sizeof scn > sizeof(Node) * MAXNODES ? sizeof scn : sizeof(Node) * MAXNODES];
    const int want = sizeof run_vars / sizeof run_vars[0];
    if (fread(&magic, 4, 1, f) != 1 || fread(&nv, 4, 1, f) != 1 || fread(&sz, 4, 1, f) != 1 || magic != RUN_MAGIC || nv != want || sz != (int)sizeof(Node)) ok = 0;
    long start = ftell(f);
    for (int i = 0; ok && i < nv; i++) {                      /* first pass: check every size before touching the game */
        int n = 0; if (fread(&n, 4, 1, f) != 1 || n != run_vars[i].n || fread(tmp, n, 1, f) != 1) ok = 0;
    }
    int ix[3]; if (ok && fread(ix, sizeof ix, 1, f) != 1) ok = 0;
    if (ok && fread(tmp, sizeof(Node), MAXNODES, f) != MAXNODES) ok = 0;
    if (ok) {
        fseek(f, start, SEEK_SET);
        for (int i = 0; i < nv; i++) { int n; fread(&n, 4, 1, f); fread(run_vars[i].p, n, 1, f); }
        fread(ix, sizeof ix, 1, f); fread(nodes, sizeof(Node), MAXNODES, f);
        for (int i = 0; i < MAXNODES; i++) for (int d = 0; d < 5; d++) nodes[i].nb[d] = run_ptr((int)(intptr_t)nodes[i].nb[d]);
        root = run_ptr(ix[0]); last_turn = run_ptr(ix[1]); snap_node = run_ptr(ix[2]);
        if (!root) ok = 0;
        /* a file with the right sizes can still hold bad values (damaged card, older build): check every value that indexes a
         * table, so a bad run.sav starts a fresh run instead of reading past the arrays */
        if (char_active < 0 || char_active > 6 || !(char_owned >> char_active & 1)) ok = 0;
        if (P.heading < 0 || P.heading > 3 || root_origin < 0 || root_origin > 4 || P.dead) ok = 0;
        for (int i = 0; ok && i < MAXNODES; i++)
            if (nodes[i].used && (nodes[i].piece < 0 || nodes[i].piece >= path_piece_count || nodes[i].piece >= 128)) ok = 0;
        for (int i = 0; ok && i < NSCN; i++) if (scn[i].variant < 0 || scn[i].variant >= SV_COUNT) ok = 0;
    }
    if (!ok) char_active = keep_char;                         /* reset_game (the caller) rebuilds the rest */
    fclose(f);
    { char cwd[96]; if (getcwd(cwd, sizeof cwd)) { char pth[128]; snprintf(pth, sizeof pth, "%s/run.sav", cwd); sceIoRemove(pth); } }   /* SavedGame.DeleteSavedGame: one resume only */
    return ok ? 1 : -1;
}
static void app_quit(void) {
#if TEST_HOOKS
    unsigned t0 = sceKernelGetSystemTimeLow(); int pend = sd_pending;
#endif
    run_save(); save_flush();
#if TEST_HOOKS
    FILE *f = fopen("quitlog.txt", "w");   /* how long quitting took, and whether a waiting save went out */
    if (f) { fprintf(f, "pending %d flush %u ms, still pending %d busy %d result %d seq %u next_slot %d bank %d\n", pend, (sceKernelGetSystemTimeLow() - t0) / 1000, sd_pending, sd_busy, (int)sd_param.base.result, sd_seq, sd_slot, st_bank); fclose(f); }
#endif
}

int main(void) {
    App app = { init, update, render, app_quit, STEP };      /* HOME > quit: keep the run, finish a pending save */
    return engine_run(&app);
}
