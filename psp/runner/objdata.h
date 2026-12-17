/* Objectives (achievements), loaded from data/tables.bin (tables.c, written by pipeline/tables2bin.py). */
#ifndef OBJDATA_H
#define OBJDATA_H
typedef struct { const char *id, *name, *pre, *post; int hidden; } ObjDef;
#define OBJ_COUNT 69                 /* 68 from 1.0.8 RecordManager + "glitch" from 1.6.x; the save layout depends on it */
extern const ObjDef *obj_defs;
#endif
