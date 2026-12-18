#pragma once
#include "smart.h"

typedef enum { D_LAYOUT, D_FOREACH, D_CHOOSE, D_IF, D_ELSE, D_ALG, D_SHAPE, D_PRESOF, D_VARS, D_CONSTR, D_RULE } DKind;

typedef enum {
  C_NONE, C_W, C_H, C_L, C_T, C_R, C_B, C_CX, C_CY, C_WO, C_HO, C_LO, C_TO, C_RO, C_BO, C_CXO, C_CYO,
  C_SP, C_SIB, C_SEC, C_PRIM, C_SECF, C_ML, C_MT, C_MR, C_MB, C_BEGP, C_ENDP, C_CONND, C_BEND, C_DIAM, C_STEM, C_WARH, C_HARH,
  C_ALIGN, C_RATIO, C_USER, C_N = C_USER + 26,
} CType;

typedef enum { AX_NONE, AX_SELF, AX_CH, AX_DES, AX_DESSELF, AX_PAR, AX_ANC, AX_ANCSELF, AX_FSIB, AX_PSIB, AX_FOLLOW, AX_PRECED, AX_ROOT } Axis;
typedef enum { PT_ALL, PT_DOC, PT_NODE, PT_NORM, PT_NONNORM, PT_ASST, PT_NONASST, PT_PAR, PT_PRES, PT_SIB } PType;
typedef enum { ALG_COMP, ALG_CONN, ALG_CYCLE, ALG_CHILD, ALG_ROOT, ALG_LIN, ALG_PYRA, ALG_SNAKE, ALG_SP, ALG_TX } Alg;

#define D_STEPS 4
typedef struct { Axis axis; PType type; int st, cnt, step; gboolean hide_last; } Step;

typedef struct { Alg type; GHashTable *par; } DAlg;
typedef struct { const char *type; double rot; int z; gboolean hide, blip; double adj[8]; } DShape;
typedef struct {
  CType type, ref;
  int who, ref_who;
  const char *name, *ref_name;
  PType pt, ref_pt;
  int op;
  gboolean has_ref;
  double fact, val;
} DConstr;
typedef struct { CType type; int who; const char *name; PType pt; double val, fact, max; } DRule;

typedef struct DNode DNode;
struct DNode {
  DKind kind;
  const char *name, *style, *ref;
  gboolean ch_top;
  const char *move_with;
  Step steps[D_STEPS]; int n_steps;
  int func, op; const char *arg, *val;
  const char *branch, *dir, *vars;
  union { DAlg alg; DShape shape; DConstr c; DRule r; };
  DNode **ch; int n_ch;
};

struct SmDef {
  int ref;
  char *id;
  GStringChunk *str;
  GHashTable *named;
  DNode *root;
};
