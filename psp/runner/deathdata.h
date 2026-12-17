/* Death-screen data (see pipeline/death2psp.py): illustration texture and caption text per death type. */
#ifndef DEATHDATA_H
#define DEATHDATA_H
typedef struct {
    const char *type;              /* original DeathTypes name, e.g. kDeathTypeFall */
    int character;                 /* 1..7 in ImageData order (Guy, Girl, BigB, China, Indi, Conq, Football) */
    const char *image;             /* tex/<name>@2x.ptex */
    int ncap;                      /* caption count */
    const char **caps;             /* caption texts */
} DeathEntry;
extern const DeathEntry *death_entries;       /* loaded from data/tables.bin (tables.c) */
extern int death_entry_count;
#endif
