/* Region data extracted from the original Unity path prefabs (see pipeline/path2psp.py). */
#ifndef PATHDATA_H
#define PATHDATA_H
typedef struct {
    int n;                         /* polygon point count */
    const float *pts;              /* x,z pairs in the piece's own space (Unity axes: x east, z north) */
    float height;                  /* Region2D.Height: jump clearance for obstacle regions */
    unsigned char obst, jump, slide, kill;   /* Obstacle component flags (obst = has one) */
} PathRegion;
typedef struct { const char *name; int nreg; const PathRegion *reg; } PathPiece;
extern const PathPiece *path_pieces;         /* loaded from data/tables.bin (tables.c) */
extern int path_piece_count;
int tables_load(const char *path);           /* 0 = ok */
#endif
