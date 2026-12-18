#include "func.h"

typedef struct { int yes, no; const char *err; } Logic;

static gboolean logic_each(Ctx *x, const V *v, int from, gpointer data) {
  Logic *l = data;
  gboolean b = FALSE;
  if (v->t == SH_EMPTY || (from != FROM_ARG && v->t == SH_STR)) return TRUE;
  if ((l->err = to_bool(v, &b))) return FALSE;
  if (b) l->yes++;
  else l->no++;
  return TRUE;
}

static gboolean logic(Ctx *x, int n, V *a, V *o, Logic *l) {
  *l = (Logic){0};
  for (int i = 0; i < n && !l->err; i++) x_each(x, &a[i], logic_each, l);
  if (l->err) *o = v_e(l->err);
  else if (!l->yes && !l->no) *o = v_e(E_VALUE);
  else return TRUE;
  return FALSE;
}

FN(f_and) { Logic l; if (logic(x, n, a, o, &l)) *o = v_b(!l.no); }
FN(f_or) { Logic l; if (logic(x, n, a, o, &l)) *o = v_b(l.yes > 0); }
FN(f_xor) { Logic l; if (logic(x, n, a, o, &l)) *o = v_b(l.yes & 1); }
FN(f_not) { FLAG(0, b, FALSE); *o = v_b(!b); }
FN(f_true) { *o = v_b(TRUE); }
FN(f_false) { *o = v_b(FALSE); }

FN(f_isblank) { *o = v_b(a[0].t == SH_EMPTY); }
FN(f_iserror) { *o = v_b(a[0].t == SH_ERR); }
FN(f_iserr) { *o = v_b(a[0].t == SH_ERR && strcmp(a[0].s, E_NA)); }
FN(f_isna) { *o = v_b(a[0].t == SH_ERR && !strcmp(a[0].s, E_NA)); }
FN(f_isnumber) { *o = v_b(a[0].t == SH_NUM); }
FN(f_istext) { *o = v_b(a[0].t == SH_STR); }
FN(f_isnontext) { *o = v_b(a[0].t != SH_STR); }
FN(f_islogical) { *o = v_b(a[0].t == SH_BOOL); }
FN(f_iseven) { FAIL_IF(a[0].t == SH_BOOL, E_VALUE); NUM(0, d); *o = v_b(fmod(trunc(d), 2) == 0); }
FN(f_isodd) { FAIL_IF(a[0].t == SH_BOOL, E_VALUE); NUM(0, d); *o = v_b(fmod(trunc(d), 2) != 0); }
FN(f_isref) { *o = v_b(a[0].t == V_REF); }
FN(f_na) { *o = v_e(E_NA); }

static V first(Ctx *x, const V *v) {
  if (v->t != V_REF) return x_scalar(x, *v);
  const ShArea *r = &v->r->a[0];
  return x_cell(x, r->sheet, r->range.r1, r->range.c1);
}

FN(f_n) {
  V v = first(x, &a[0]);
  *o = v.t == SH_ERR ? v : v_n(v.t == SH_NUM || v.t == SH_BOOL ? v.n : 0);
}
FN(f_t) {
  V v = first(x, &a[0]);
  *o = v.t == SH_ERR || v.t == SH_STR ? v : v_s("");
}

FN(f_type) {
  V v = a[0];
  if (v.t == V_REF) {
    if (v_count(&v) > 1) RET(v_n(v.r->n > 1 ? 16 : 64));
    v = first(x, &v);
  }
  *o = v_n(v.t == V_ARR ? 64 : v.t == SH_STR ? 2 : v.t == SH_BOOL ? 4 : v.t == SH_ERR ? 16 : 1);
}

FN(f_errtype) {
  static const char *const order[] = {E_NULL, E_DIV0, E_VALUE, E_REF, E_NAME, E_NUM, E_NA, "#GETTING_DATA", E_SPILL,
                                      "#CONNECT!", "#BLOCKED!", "#UNKNOWN!", "#FIELD!", E_CALC};
  *o = v_e(E_NA);
  if (a[0].t != SH_ERR) return;
  for (guint i = 0; i < G_N_ELEMENTS(order); i++) if (!strcmp(order[i], a[0].s)) *o = v_n(i + 1);
}

FN(f_isformula) {
  FAIL_IF(a[0].t != V_REF, a[0].t == SH_ERR ? a[0].s : E_VALUE);
  const ShArea *r = &a[0].r->a[0];
  const ShCell *c = sh_cell(r->sheet, r->range.r1, r->range.c1);
  *o = v_b(c && (c->flags & SH_CELL_FORMULA));
}

static int sheet_no(Ctx *x, const ShSheet *sh) {
  for (guint i = 0; i < x->book->sheets->len; i++) if (x->book->sheets->pdata[i] == sh) return i + 1;
  return 0;
}

FN(f_sheet) {
  if (!GIVEN(0)) RET(v_n(sheet_no(x, x->sheet)));
  if (a[0].t == V_REF) RET(v_n(sheet_no(x, a[0].r->a[0].sheet)));
  STR(0, s);
  int i = sh_book_sheet_index(x->book, s);
  *o = i < 0 ? v_e(E_NA) : v_n(i + 1);
}
FN(f_sheets) {
  if (!GIVEN(0)) RET(v_n(x->book->sheets->len));
  FAIL_IF(a[0].t != V_REF, a[0].t == SH_ERR ? a[0].s : E_VALUE);
  *o = v_n(a[0].r->n);
}

FN(f_cell) {
  STR(0, what);
  ShSheet *sh = x->sheet;
  int r = x->r, c = x->c;
  if (GIVEN(1)) {
    FAIL_IF(a[1].t != V_REF, a[1].t == SH_ERR ? a[1].s : E_VALUE);
    sh = a[1].r->a[0].sheet;
    r = a[1].r->a[0].range.r1;
    c = a[1].r->a[0].range.c1;
  }
  if (text_eq(what, "row")) RET(v_n(r + 1));
  if (text_eq(what, "col")) RET(v_n(c + 1));
  if (text_eq(what, "address")) {
    char b[8];
    sh_col_name(c, b);
    if (sh == x->sheet) RET(v_s(x_printf(x, "$%s$%d", b, r + 1)));
    const char *q = fx_sheet_needs_quotes(sh->name) ? "'" : "";
    RET(v_s(x_printf(x, "%s%s%s!$%s$%d", q, sh->name, q, b, r + 1)));
  }
  V v = x_cell(x, sh, r, c);
  if (text_eq(what, "contents")) RET(v);
  if (text_eq(what, "type")) RET(v_s(v.t == SH_EMPTY ? "b" : v.t == SH_STR ? "l" : "v"));
  if (text_eq(what, "width")) RET(v_n(fx_round((sh_col_width(sh, c) - 5) / 7, 0, 0)));
  x->unsupported = TRUE;
}

const FnDef fx_logic[] = {
  {"AND", f_and, 1, 255, "r", 0}, {"OR", f_or, 1, 255, "r", 0}, {"XOR", f_xor, 1, 254, "r", FX_XLFN},
  {"NOT", f_not, 1, 1, "s", 0}, {"TRUE", f_true, 0, 0, "", 0}, {"FALSE", f_false, 0, 0, "", 0},
  {"ISBLANK", f_isblank, 1, 1, "s", 0}, {"ISERROR", f_iserror, 1, 1, "s", 0}, {"ISERR", f_iserr, 1, 1, "s", 0},
  {"ISNA", f_isna, 1, 1, "s", 0}, {"ISNUMBER", f_isnumber, 1, 1, "s", 0}, {"ISTEXT", f_istext, 1, 1, "s", 0},
  {"ISNONTEXT", f_isnontext, 1, 1, "s", 0}, {"ISLOGICAL", f_islogical, 1, 1, "s", 0},
  {"ISEVEN", f_iseven, 1, 1, "s", 0}, {"ISODD", f_isodd, 1, 1, "s", 0}, {"ISREF", f_isref, 1, 1, "r", 0},
  {"ISFORMULA", f_isformula, 1, 1, "r", FX_XLFN}, {"NA", f_na, 0, 0, "", 0}, {"N", f_n, 1, 1, "r", 0}, {"T", f_t, 1, 1, "r", 0},
  {"TYPE", f_type, 1, 1, "r", 0}, {"ERROR.TYPE", f_errtype, 1, 1, "s", 0},
  {"SHEET", f_sheet, 0, 1, "r", FX_XLFN}, {"SHEETS", f_sheets, 0, 1, "r", FX_XLFN}, {"CELL", f_cell, 1, 2, "sr", 0},
  {NULL}};
