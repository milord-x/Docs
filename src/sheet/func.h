#pragma once
#include "formula.h"
#include "../i18n.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

extern const char E_VALUE[], E_DIV0[], E_REF[], E_NUM[], E_NA[], E_NAME[], E_NULL[], E_SPILL[], E_CALC[];

typedef struct ArChunk ArChunk;
typedef struct { ArChunk *top, *spare; } Arena;
typedef struct { ArChunk *c; gsize used; } ArMark;
void  *ar_alloc(Arena *a, gsize n);
char  *ar_strndup(Arena *a, const char *s, gsize n);
ArMark ar_mark(Arena *a);
void   ar_release(Arena *a, ArMark m);
void   ar_free(Arena *a);

enum { V_MISS = 8,  V_ARR, V_REF, V_FN  };
typedef struct V V;
typedef struct { int rows, cols; V *v; } Arr;
typedef struct { int n; ShArea a[]; } Refs;
typedef struct FnVal FnVal;
struct V { guint8 t;  union { double n; const char *s; Arr *a; Refs *r; const FnVal *f; }; };

static inline V v_s(const char *s) { V v = {.t = SH_STR, .s = s}; return v; }
static inline V v_e(const char *s) { V v = {.t = SH_ERR, .s = s}; return v; }
static inline V v_b(gboolean b) { V v = {.t = SH_BOOL, .n = b ? 1 : 0}; return v; }
static inline V v_n(double d) { if (!isfinite(d)) return v_e(E_NUM); V v = {.t = SH_NUM, .n = d}; return v; }

typedef struct Eng Eng;
typedef struct Scope { struct Scope *up; const char *name; V val; } Scope;
typedef struct {
  Eng *e;
  ShBook *book;
  ShSheet *sheet;
  int r, c;
  int dr, dc;
  Scope *scope;
  gboolean base, base_old;
  gboolean arr, old;
  gboolean needed;
  gboolean unsupported, abort;
} Ctx;

#define X_NEW(x, T, n) ((T *)x_alloc((x), sizeof(T) * (gsize)(n)))
void *x_alloc(Ctx *x, gsize n);
char *x_strndup(Ctx *x, const char *s, gsize n);
const char *x_take(Ctx *x, GString *s);
const char *x_printf(Ctx *x, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
Arr  *x_arr(Ctx *x, int rows, int cols);
V     v_arr(Arr *a);
V     x_ref(Ctx *x, ShSheet *sh, ShRange g);
V     x_cell(Ctx *x, ShSheet *sh, int r, int c);
double x_now(Ctx *x);
V     x_call(Ctx *x, const V *f, int n, V *a);
int   x_arity(const V *f);
V     x_single(Ctx *x, V v);

const char *to_num(const V *v, gboolean d1904, double *d);
const char *to_bool(const V *v, gboolean *b);
const char *to_str(Ctx *x, const V *v, const char **err);
gboolean str_to_num(const char *s, gboolean d1904, double *d);
void     num_to_str(double d, char buf[40]);
gboolean fx_parse_date(const char *s, gboolean d1904, double *out);

gboolean text_eq(const char *a, const char *b);
int      text_cmp(const char *a, const char *b);
guint    text_hash(const char *s);
gboolean has_wild(const char *s);
gboolean wild_match(const char *pat, const char *s);
const char *wild_find(const char *pat, const char *s);
const char *unwild(Ctx *x, const char *s);
int      v_cmp(const V *a, const V *b);
guint    v_hash(const V *v);
gboolean v_same(const V *a, const V *b);
gboolean num_eq(double a, double b);

typedef struct {
  char op;
  char kind;
  double num;
  const char *s;
  gboolean d1904;
} Crit;
void     crit_init(Ctx *x, Crit *k, const V *v);
gboolean crit_match(const Crit *k, const V *v);

enum { FROM_ARG, FROM_ARR, FROM_REF };
typedef gboolean (*EachFn)(Ctx *x, const V *v, int from, gpointer data);
void   x_each(Ctx *x, const V *v, EachFn fn, gpointer data);
Arr   *x_matrix(Ctx *x, const V *v, V *o);
double v_count(const V *v);

typedef struct {
  Ctx *x;
  const Arr *arr;
  ShSheet *sh; ShRange g;
  int rows, cols;
  int urows, ucols;
} Src;
gboolean src_init(Ctx *x, const V *v, Src *s, V *o);
V      src_at(const Src *s, int r, int c);

typedef struct { ShSheet *sh; int c, r1, n, cap, uses; V *v; gboolean numtext;
                 guint32 *hash; int *next, *head, *tail; int hashed, buckets; } ColIx;
ColIx *x_col(Ctx *x, ShSheet *sh, int c, int r1, int r2);
int    col_first(ColIx *ix, const V *key);
int    col_next(ColIx *ix, const V *key, int i);

typedef struct { double *v; int n, cap; } Nums;
void     nums_add(Ctx *x, Nums *l, double d);
gboolean x_nums(Ctx *x, int n, const V *a, Nums *l, V *o);

typedef void (*Fn)(Ctx *x, int n, V *a, V *o);
enum { FX_XLFN = 1, FX_XLWS = 2, FX_DYN = 4, FX_LAZY = 8, FX_HOF = 16  };
typedef struct {
  const char *name;
  Fn fn;
  short min, max;
  const char *spec;
  int flags;
} FnDef;
extern const FnDef fx_logic[], fx_lookup[], fx_cond[], fx_math[], fx_stat[], fx_text[], fx_date[], fx_fin[], fx_array[],
                   fx_lambda[], fx_complex[], fx_bond[], fx_text2[], fx_ets[];
const FnDef *fx_find(const char *upper_name);
void  fx_call(Ctx *x, const FnDef *f, int n, V *a, V *o);
V     x_scalar(Ctx *x, V v);
gboolean x_parse_ref(Ctx *x, const char *s, gboolean a1, V *o);
const char *fx_en_name(const char *any);
const char *fx_prefix(const char *en);

gboolean fx_num(Ctx *x, const V *v, double *d, V *o);
const char *fx_str(Ctx *x, const V *v, V *o);
gboolean fx_bool(Ctx *x, const V *v, gboolean *b, V *o);
#define GIVEN(i) ((i) < n && a[i].t != V_MISS)
#define NUM(i, var) double var; if (!fx_num(x, &a[i], &var, o)) return
#define OPT(i, var, def) double var = (def); if (GIVEN(i) && !fx_num(x, &a[i], &var, o)) return
#define STR(i, var) const char *var = fx_str(x, &a[i], o); if (!var) return
#define OPTS(i, var, def) const char *var = (def); if (GIVEN(i) && !(var = fx_str(x, &a[i], o))) return
#define FLAG(i, var, def) gboolean var = (def); if (GIVEN(i) && !fx_bool(x, &a[i], &var, o)) return
#define FAIL_IF(cond, err) do { if (cond) { *o = v_e(err); return; } } while (0)
#define RET(val) do { *o = (val); return; } while (0)
#define FN(name) static void name(Ctx *x, int n, V *a, V *o)

double fx_round(double v, int digits, int mode);
gboolean fx_agg(Ctx *x, int fn, Nums *l, double k, V *o);

enum { T_END, T_NUM, T_STR, T_BOOL, T_ERR, T_REF, T_FUNC, T_NAME, T_TABLE, T_OP, T_LP, T_RP, T_LB, T_RB,
       T_COMMA, T_SEMI, T_OTHER };
enum { R_CELL, R_RANGE, R_COLS, R_ROWS };
enum { A_C1 = 1, A_R1 = 2, A_C2 = 4, A_R2 = 8 };
typedef struct {
  int kind, r1, c1, r2, c2, abs;
  const char *sheet, *sheet2;
  gboolean ext;
} FxRef;
typedef struct {
  int type, start, end;
  int body;
  gboolean ws;
  char op;
  double num;
  const char *str;
  const char *spec;
  FxRef ref;
} FxTok;
FxTok *fx_tokens(Arena *ar, const char *f, int *n);
int  fx_parse_refpart(const char *s, FxRef *f);
enum { TB_ALL = 1, TB_DATA = 2, TB_HEAD = 4, TB_TOTALS = 8, TB_THIS = 16 };
typedef struct { int items; const char *c1, *c2; } TableSpec;
gboolean fx_table_spec(Arena *ar, const char *spec, TableSpec *out);
gboolean fx_sheet_needs_quotes(const char *name);
const char *const *fx_params(Arena *ar, const FxTok *t, int n);
