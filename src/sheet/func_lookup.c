#include "func.h"

typedef struct { const Src *s; gboolean vert; int k, n, used; } Vec;

static Vec vec(const Src *s, gboolean vert, int k) {
  return (Vec){s, vert, k, vert ? s->rows : s->cols, vert ? s->urows : s->ucols};
}
static V vec_at(const Vec *v, int i) { return v->vert ? src_at(v->s, i, v->k) : src_at(v->s, v->k, i); }

static int find_exact(Ctx *x, const Vec *v, const V *key, gboolean wild, gboolean backwards) {
  if (wild) wild = key->t == SH_STR && has_wild(key->s);
  if (!wild && !backwards && v->vert && !v->s->arr && key->t != SH_EMPTY) {
    ColIx *ix = x_col(x, v->s->sh, v->s->g.c1 + v->k, v->s->g.r1, v->s->g.r1 + v->used - 1);
    if (ix) {
      int i = col_first(ix, key);
      return i < v->used ? i : -1;
    }
  }
  for (int i = 0; i < v->used && !x->abort; i++) {
    int p = backwards ? v->used - 1 - i : i;
    V k = vec_at(v, p);
    if (wild ? k.t == SH_STR && wild_match(key->s, k.s) : v_same(&k, key)) return p;
  }
  return -1;
}

static int find_sorted(Ctx *x, const Vec *v, const V *key, gboolean desc) {
  int lo = 0, hi = v->used - 1, res = -1;
  while (lo <= hi && !x->abort) {
    int mid = (lo + hi) / 2, m = mid;
    V k = {0};
    while (m <= hi && (k = vec_at(v, m)).t != key->t && !x->abort) m++;
    if (m > hi) { hi = mid - 1; continue; }
    int c = v_cmp(&k, key);
    if (desc ? c >= 0 : c <= 0) { res = m; lo = m + 1; }
    else hi = mid - 1;
  }
  return res;
}

static int find_desc(Ctx *x, const Vec *v, const V *key) {
  int i = find_sorted(x, v, key, TRUE);
  while (i > 0) {
    V p = vec_at(v, i - 1), q = vec_at(v, i);
    if (!v_same(&p, &q)) break;
    i--;
  }
  return i;
}

static gboolean lookup_key(V *key, V *o) {
  if (key->t == SH_EMPTY || key->t == V_MISS) *key = v_n(0);
  if (key->t == SH_ERR) { *o = *key; return FALSE; }
  return TRUE;
}

static void table_lookup(Ctx *x, int n, V *a, V *o, gboolean vert) {
  V key = a[0];
  Src s;
  if (!lookup_key(&key, o) || !src_init(x, &a[1], &s, o)) return;
  NUM(2, idx);
  FLAG(3, approx, n < 4);
  FAIL_IF(idx < 1, E_VALUE);
  FAIL_IF(idx >= (vert ? s.cols : s.rows) + 1, E_REF);
  Vec v = vec(&s, vert, 0);
  int i = approx ? find_sorted(x, &v, &key, FALSE) : find_exact(x, &v, &key, TRUE, FALSE);
  FAIL_IF(i < 0, E_NA);
  *o = vert ? src_at(&s, i, (int)idx - 1) : src_at(&s, (int)idx - 1, i);
}
FN(f_vlookup) { table_lookup(x, n, a, o, TRUE); }
FN(f_hlookup) { table_lookup(x, n, a, o, FALSE); }

FN(f_match) {
  V key = a[0];
  Src s;
  if (!lookup_key(&key, o)) return;
  if (!src_init(x, &a[1], &s, o)) return;
  OPT(2, type, 1);
  FAIL_IF(s.rows > 1 && s.cols > 1, E_NA);
  Vec v = vec(&s, s.cols == 1, 0);
  int i = type == 0 ? find_exact(x, &v, &key, TRUE, FALSE) : type > 0 ? find_sorted(x, &v, &key, FALSE) : find_desc(x, &v, &key);
  *o = i < 0 ? v_e(E_NA) : v_n(i + 1);
}

FN(f_lookup) {
  V key = a[0];
  Src s, r;
  if (!lookup_key(&key, o) || !src_init(x, &a[1], &s, o)) return;
  gboolean vert = s.cols <= s.rows;
  Vec v = vec(&s, vert, 0);
  int i = find_sorted(x, &v, &key, FALSE);
  if (GIVEN(2)) {
    if (!src_init(x, &a[2], &r, o)) return;
    FAIL_IF(r.rows > 1 && r.cols > 1, E_REF);
    FAIL_IF(i < 0 || i >= MAX(r.rows, r.cols), E_NA);
    RET(r.cols == 1 ? src_at(&r, i, 0) : src_at(&r, 0, i));
  }
  FAIL_IF(i < 0, E_NA);
  *o = vert ? src_at(&s, i, s.cols - 1) : src_at(&s, s.rows - 1, i);
}

static int xfind(Ctx *x, const V *key, const Vec *v, int mode, int search, V *o) {
  if (key->t == SH_ERR) { *o = *key; return -2; }
  if (mode < -1 || mode > 2 || !search || abs(search) > 2) { *o = v_e(E_VALUE); return -2; }
  V k = *key;
  if (k.t == V_MISS) k.t = SH_EMPTY;
  gboolean back = search == -1;
  if (mode == 2) return find_exact(x, v, &k, TRUE, back);
  int i = find_exact(x, v, &k, FALSE, back);
  if (k.t == SH_EMPTY && i < 0) { if (v->used < v->n) return v->used; k = v_n(0); i = find_exact(x, v, &k, FALSE, back); }
  if (i >= 0 || !mode) return i;
  V best = {0};
  for (int j = 0; j < v->used && !x->abort; j++) {
    int p = back ? v->used - 1 - j : j;
    V c = vec_at(v, p);
    if (c.t != k.t || v_cmp(&c, &k) * mode <= 0) continue;
    if (i < 0 || v_cmp(&c, &best) * mode < 0) { i = p; best = c; }
  }
  return i;
}

static V slice(Ctx *x, const V *v, const Src *s, gboolean row, int i) {
  if (!s->arr) {
    ShRange g = s->g;
    if (row) g.r1 = g.r2 = g.r1 + i;
    else g.c1 = g.c2 = g.c1 + i;
    return x_ref(x, s->sh, g);
  }
  Arr *m = x_arr(x, row ? 1 : s->rows, row ? s->cols : 1);
  for (int k = 0; k < (row ? s->cols : s->rows); k++) m->v[k] = row ? src_at(s, i, k) : src_at(s, k, i);
  return v_arr(m);
}

FN(f_xlookup) {
  Src s, r;
  if (!src_init(x, &a[1], &s, o) || !src_init(x, &a[2], &r, o)) return;
  OPT(4, mode, 0);
  OPT(5, search, 1);
  FAIL_IF(s.rows > 1 && s.cols > 1, E_VALUE);
  gboolean vert = s.cols == 1 && (s.rows > 1 || r.rows == 1);
  FAIL_IF(vert ? r.rows != s.rows : r.cols != s.cols, E_VALUE);
  Vec v = vec(&s, vert, 0);
  int i = xfind(x, &a[0], &v, (int)mode, (int)search, o);
  if (i == -2) return;
  if (i < 0) RET(GIVEN(3) ? a[3] : v_e(E_NA));
  *o = slice(x, &a[2], &r, vert, i);
}

FN(f_xmatch) {
  Src s;
  if (!src_init(x, &a[1], &s, o)) return;
  OPT(2, mode, 0);
  OPT(3, search, 1);
  FAIL_IF(s.rows > 1 && s.cols > 1, E_VALUE);
  Vec v = vec(&s, s.cols == 1, 0);
  int i = xfind(x, &a[0], &v, (int)mode, (int)search, o);
  if (i != -2) *o = i < 0 ? v_e(E_NA) : v_n(i + 1);
}

FN(f_index) {
  V src = a[0];
  OPT(1, r, 0);
  OPT(2, c, 0);
  OPT(3, area, 1);
  if (src.t == V_REF && src.r->n > 1) {
    FAIL_IF(area < 1 || area >= src.r->n + 1, E_REF);
    src = x_ref(x, src.r->a[(int)area - 1].sheet, src.r->a[(int)area - 1].range);
  } else FAIL_IF(area < 1 || area >= 2, E_REF);
  Src s;
  if (!src_init(x, &src, &s, o)) return;
  if (n == 2 && s.rows == 1) { c = r; r = s.cols > 1 ? 1 : 0; }
  FAIL_IF(r < 0 || c < 0, E_VALUE);
  int ri = (int)MIN(r, 2e9), ci = (int)MIN(c, 2e9);
  FAIL_IF(ri > s.rows || ci > s.cols, E_REF);
  if (ri && ci) {
    if (s.arr) RET(src_at(&s, ri - 1, ci - 1));
    int rr = s.g.r1 + ri - 1, cc = s.g.c1 + ci - 1;
    RET(x_ref(x, s.sh, (ShRange){rr, cc, rr, cc}));
  }
  *o = ri ? slice(x, &src, &s, TRUE, ri - 1) : ci ? slice(x, &src, &s, FALSE, ci - 1) : src;
}

FN(f_offset) {
  FAIL_IF(a[0].t != V_REF || a[0].r->n != 1, a[0].t == SH_ERR ? a[0].s : E_VALUE);
  ShRange g = a[0].r->a[0].range;
  OPT(1, dr, 0);
  OPT(2, dc, 0);
  OPT(3, h, g.r2 - g.r1 + 1);
  OPT(4, w, g.c2 - g.c1 + 1);
  h = trunc(h); w = trunc(w);
  double r1 = g.r1 + floor(dr), c1 = g.c1 + floor(dc);
  FAIL_IF(!h || !w, E_REF);
  if (h < 0) { r1 += h + 1; h = -h; }
  if (w < 0) { c1 += w + 1; w = -w; }
  FAIL_IF(r1 < 0 || c1 < 0 || r1 + h > SH_MAX_ROWS || c1 + w > SH_MAX_COLS, E_REF);
  *o = x_ref(x, a[0].r->a[0].sheet, (ShRange){(int)r1, (int)c1, (int)(r1 + h) - 1, (int)(c1 + w) - 1});
}

FN(f_indirect) {
  STR(0, s);
  FLAG(1, a1, TRUE);
  x_parse_ref(x, s, a1, o);
}

static void row_col(Ctx *x, int n, V *a, V *o, gboolean row) {
  if (!GIVEN(0)) RET(v_n((row ? x->r : x->c) + 1));
  FAIL_IF(a[0].t != V_REF || a[0].r->n != 1, a[0].t == SH_ERR ? a[0].s : E_VALUE);
  Src s;
  src_init(x, &a[0], &s, o);
  int first = row ? s.g.r1 : s.g.c1, cnt = row ? s.rows : s.cols;
  if (cnt == 1 || !x->arr) RET(v_n(first + 1));
  if (!x->old) x->needed = TRUE;
  if (cnt == (row ? SH_MAX_ROWS : SH_MAX_COLS)) cnt = MAX(1, row ? s.urows : s.ucols);
  Arr *m = x_arr(x, row ? cnt : 1, row ? 1 : cnt);
  for (int i = 0; i < cnt; i++) m->v[i] = v_n(first + i + 1);
  *o = v_arr(m);
}
FN(f_row) { row_col(x, n, a, o, TRUE); }
FN(f_column) { row_col(x, n, a, o, FALSE); }

static void rows_cols(Ctx *x, V *a, V *o, gboolean row) {
  Src s;
  if (a[0].t == SH_ERR) RET(a[0]);
  if (a[0].t == V_REF ? !src_init(x, &a[0], &s, o) : a[0].t != V_ARR) RET(v_n(1));
  if (a[0].t == V_ARR) RET(v_n(row ? a[0].a->rows : a[0].a->cols));
  *o = v_n(row ? s.rows : s.cols);
}
FN(f_rows) { rows_cols(x, a, o, TRUE); }
FN(f_columns) { rows_cols(x, a, o, FALSE); }

FN(f_areas) {
  FAIL_IF(a[0].t != V_REF, a[0].t == SH_ERR ? a[0].s : E_VALUE);
  *o = v_n(a[0].r->n);
}

FN(f_address) {
  NUM(0, r);
  NUM(1, c);
  OPT(2, abs, 1);
  FLAG(3, a1, TRUE);
  OPTS(4, sheet, "");
  int k = (int)abs;
  FAIL_IF(r < 1 || c < 1 || r >= SH_MAX_ROWS + 1 || c >= SH_MAX_COLS + 1 || k < 1 || k > 4, E_VALUE);
  gboolean ar = k <= 2, ac = k == 1 || k == 3;
  GString *g = g_string_new(NULL);
  if (*sheet) {
    const char *b = strrchr(sheet, ']');
    if (b || fx_sheet_needs_quotes(sheet)) {
      g_string_append_c(g, '\'');
      for (const char *p = sheet; *p; p++) { if (*p == '\'') g_string_append_c(g, '\''); g_string_append_c(g, *p); }
      g_string_append_c(g, '\'');
    } else g_string_append(g, sheet);
  }
  if (GIVEN(4)) g_string_append_c(g, '!');
  char b[8];
  sh_col_name((int)c - 1, b);
  if (a1) g_string_append_printf(g, "%s%s%s%d", ac ? "$" : "", b, ar ? "$" : "", (int)r);
  else {
    g_string_append_printf(g, ar ? "R%d" : "R[%d]", (int)r);
    g_string_append_printf(g, ac ? "C%d" : "C[%d]", (int)c);
  }
  *o = v_s(x_take(x, g));
}

FN(f_transpose) {
  Arr *m = x_matrix(x, &a[0], o);
  if (!m) return;
  Arr *t = x_arr(x, m->cols, m->rows);
  for (int r = 0; r < m->rows; r++)
    for (int c = 0; c < m->cols; c++) t->v[(gsize)c * t->cols + r] = m->v[(gsize)r * m->cols + c];
  *o = v_arr(t);
}

FN(f_hyperlink) { *o = GIVEN(1) ? a[1] : a[0]; }

FN(f_formulatext) {
  FAIL_IF(a[0].t != V_REF, a[0].t == SH_ERR ? a[0].s : E_VALUE);
  const ShArea *r = &a[0].r->a[0];
  const ShCell *c = sh_cell(r->sheet, r->range.r1, r->range.c1);
  const char *f = c && (c->flags & SH_CELL_FORMULA) ? sh_formula(r->sheet, r->range.r1, r->range.c1) : NULL;
  FAIL_IF(!f, E_NA);
  char *t = sh_formula_to_input(f);
  *o = v_s(x_printf(x, "=%s", t));
  g_free(t);
}

const FnDef fx_lookup[] = {
  {"VLOOKUP", f_vlookup, 3, 4, "srss", 0}, {"HLOOKUP", f_hlookup, 3, 4, "srss", 0}, {"LOOKUP", f_lookup, 2, 3, "saa", 0},
  {"XLOOKUP", f_xlookup, 3, 6, "srrrss", FX_XLFN}, {"XMATCH", f_xmatch, 2, 4, "srss", FX_XLFN},
  {"MATCH", f_match, 2, 3, "srs", 0}, {"INDEX", f_index, 2, 4, "asss", 0}, {"OFFSET", f_offset, 3, 5, "rssss", 0},
  {"INDIRECT", f_indirect, 1, 2, "ss", 0}, {"ROW", f_row, 0, 1, "r", 0}, {"COLUMN", f_column, 0, 1, "r", 0},
  {"ROWS", f_rows, 1, 1, "a", 0}, {"COLUMNS", f_columns, 1, 1, "a", 0}, {"AREAS", f_areas, 1, 1, "r", 0},
  {"ADDRESS", f_address, 2, 5, "s", 0}, {"TRANSPOSE", f_transpose, 1, 1, "a", 0},
  {"HYPERLINK", f_hyperlink, 1, 2, "s", 0}, {"FORMULATEXT", f_formulatext, 1, 1, "r", FX_XLFN},
  {NULL}};

enum { AG_COUNT, AG_SUM, AG_AVG, AG_MAX, AG_MIN };
typedef struct { Src s; Crit k; ColIx *ix; } Cond;

static V line_at(const Src *s, const ColIx *ix, int r, int c) {
  if (ix) return r < ix->n ? ix->v[r] : (V){0};
  return src_at(s, r, c);
}

static gboolean indexable(const Cond *k, V *key) {
  if (!k->ix || k->k.op != '=') return FALSE;
  if (k->k.kind == 's') *key = v_s(k->k.s);
  else if (k->k.kind == 'n' && !k->ix->numtext) *key = v_n(k->k.num);
  else return FALSE;
  return TRUE;
}

static void cond_agg(Ctx *x, int nc, Cond *k, Src *val, int mode, V *o) {
  int rows = k[0].s.rows, cols = k[0].s.cols, ur = 0, uc = 0;
  for (int i = 0; i <= nc; i++) {
    const Src *s = i < nc ? &k[i].s : val;
    if (!s) continue;
    ur = MAX(ur, s->urows);
    uc = MAX(uc, s->ucols);
  }
  ur = MIN(ur, rows);
  uc = MIN(uc, cols);
  double cnt = 0, best = 0;
  long double sum = 0;
  for (int c = 0; c < uc && !x->abort; c++) {
    V key = {0};
    int drive = -1;
    for (int i = 0; i < nc; i++) {
      k[i].ix = x_col(x, k[i].s.sh, k[i].s.g.c1 + c, k[i].s.g.r1, k[i].s.g.r1 + ur - 1);
      if (drive < 0 && indexable(&k[i], &key)) drive = i;
    }
    ColIx *vix = val ? x_col(x, val->sh, val->g.c1 + c, val->g.r1, val->g.r1 + ur - 1) : NULL;
    int r = drive < 0 ? 0 : col_first(k[drive].ix, &key);
    while (r >= 0 && r < ur && !x->abort) {
      gboolean ok = TRUE;
      for (int i = 0; i < nc && ok; i++) {
        if (i == drive) continue;
        V v = line_at(&k[i].s, k[i].ix, r, c);
        ok = crit_match(&k[i].k, &v);
      }
      if (ok) {
        V v = val ? line_at(val, vix, r, c) : v_n(1);
        if (v.t == SH_ERR) RET(v);
        if (v.t == SH_NUM) {
          if (!cnt || (mode == AG_MAX ? v.n > best : v.n < best)) best = v.n;
          sum += v.n;
          cnt++;
        }
      }
      r = drive < 0 ? r + 1 : col_next(k[drive].ix, &key, r);
    }
  }
  if (mode == AG_COUNT) {
    V blank = {0};
    gboolean ok = TRUE;
    for (int i = 0; i < nc; i++) ok = ok && crit_match(&k[i].k, &blank);
    if (ok) cnt += (double)rows * cols - (double)ur * uc;
  }
  switch (mode) {
  case AG_COUNT: *o = v_n(cnt); break;
  case AG_SUM: *o = v_n((double)sum); break;
  case AG_AVG: *o = cnt ? v_n((double)(sum / cnt)) : v_e(E_DIV0); break;
  default: *o = v_n(cnt ? best : 0);
  }
}

static gboolean cond_init(Ctx *x, Cond *k, const V *range, const V *crit, V *o) {
  if (range->t != V_REF) { *o = v_e(range->t == SH_ERR ? range->s : E_VALUE); return FALSE; }
  crit_init(x, &k->k, crit);
  return src_init(x, range, &k->s, o);
}

static void agg_if(Ctx *x, int n, V *a, V *o, int mode) {
  Cond k;
  Src val;
  if (!cond_init(x, &k, &a[0], &a[1], o)) return;
  val = k.s;
  if (GIVEN(2)) {
    FAIL_IF(a[2].t != V_REF, a[2].t == SH_ERR ? a[2].s : E_VALUE);
    ShRange g = a[2].r->a[0].range;
    g.r2 = MIN(g.r1 + k.s.rows, SH_MAX_ROWS) - 1;
    g.c2 = MIN(g.c1 + k.s.cols, SH_MAX_COLS) - 1;
    V v = x_ref(x, a[2].r->a[0].sheet, g);
    if (!src_init(x, &v, &val, o)) return;
  }
  cond_agg(x, 1, &k, mode == AG_COUNT ? NULL : &val, mode, o);
}
FN(f_countif) { agg_if(x, n, a, o, AG_COUNT); }
FN(f_sumif) { agg_if(x, n, a, o, AG_SUM); }
FN(f_averageif) { agg_if(x, n, a, o, AG_AVG); }

static void agg_ifs(Ctx *x, int n, V *a, V *o, int mode) {
  Src val;
  int first = mode != AG_COUNT, nc = (n - first) / 2;
  if ((n - first) % 2) { x->unsupported = TRUE; return; }
  if (first) {
    FAIL_IF(a[0].t != V_REF, a[0].t == SH_ERR ? a[0].s : E_VALUE);
    if (!src_init(x, &a[0], &val, o)) return;
  }
  Cond *k = X_NEW(x, Cond, nc);
  for (int i = 0; i < nc; i++) {
    if (!cond_init(x, &k[i], &a[first + 2 * i], &a[first + 2 * i + 1], o)) return;
    const Src *s = first ? &val : &k[0].s;
    FAIL_IF(k[i].s.rows != s->rows || k[i].s.cols != s->cols, E_VALUE);
  }
  cond_agg(x, nc, k, first ? &val : NULL, mode, o);
}
FN(f_countifs) { agg_ifs(x, n, a, o, AG_COUNT); }
FN(f_sumifs) { agg_ifs(x, n, a, o, AG_SUM); }
FN(f_averageifs) { agg_ifs(x, n, a, o, AG_AVG); }
FN(f_maxifs) { agg_ifs(x, n, a, o, AG_MAX); }
FN(f_minifs) { agg_ifs(x, n, a, o, AG_MIN); }

FN(f_sumproduct) {
  Arr **m = X_NEW(x, Arr *, n);
  for (int i = 0; i < n; i++) {
    if (!(m[i] = x_matrix(x, &a[i], o))) return;
    FAIL_IF(m[i]->rows != m[0]->rows || m[i]->cols != m[0]->cols, E_VALUE);
  }
  if (x->abort) return;
  long double sum = 0;
  for (gsize k = 0, cnt = (gsize)m[0]->rows * m[0]->cols; k < cnt; k++) {
    double p = 1;
    for (int i = 0; i < n; i++) {
      const V *v = &m[i]->v[k];
      if (v->t == SH_ERR) RET(*v);
      p *= v->t == SH_NUM ? v->n : 0;
    }
    sum += p;
  }
  *o = v_n((double)sum);
}

typedef struct { gboolean skip_hidden, skip_filtered, skip_nested, skip_err; Nums l; double filled; const char *err; } Sub;

static void sub_area(Ctx *x, const ShArea *ar, Sub *s) {
  ShSheet *sh = ar->sheet;
  const ShRange *g = &ar->range;
  for (int r = g->r1; r <= MIN(g->r2, (int)sh->rows->len - 1) && !x->abort; r++) {
    const ShRow *row = sh_row(sh, r);
    if ((row->hidden && s->skip_hidden) || (row->filtered && s->skip_filtered)) continue;
    for (guint i = 0; i < sh_row(sh, r)->n; i++) {
      const ShCell *cell = &sh_row(sh, r)->cells[i];
      int c = cell->col;
      if (c < g->c1) continue;
      if (c > g->c2) break;
      if (s->skip_nested && (cell->flags & SH_CELL_FORMULA)) {
        const char *f = sh_formula(sh, r, c);
        if (f && (strstr(f, "SUBTOTAL(") || strstr(f, "AGGREGATE("))) continue;
      }
      V v = x_cell(x, sh, r, c);
      if (x->abort) return;
      if (v.t == SH_ERR && !s->skip_err && !s->err) s->err = v.s;
      if (v.t == SH_ERR || v.t == SH_EMPTY) continue;
      s->filled++;
      if (v.t == SH_NUM) nums_add(x, &s->l, v.n);
    }
  }
}

static gboolean sub_run(Ctx *x, int n, const V *a, Sub *s, V *o) {
  for (int i = 0; i < n; i++) {
    if (a[i].t == SH_ERR) { *o = a[i]; return FALSE; }
    if (a[i].t != V_REF) { x->unsupported = TRUE; return FALSE; }
    for (int k = 0; k < a[i].r->n; k++) sub_area(x, &a[i].r->a[k], s);
  }
  return !x->abort;
}

FN(f_subtotal) {
  NUM(0, f);
  int k = (int)f;
  Sub s = {.skip_hidden = k > 100, .skip_filtered = TRUE, .skip_nested = TRUE};
  if (k > 100) k -= 100;
  FAIL_IF(k < 1 || k > 11, E_VALUE);
  if (!sub_run(x, n - 1, a + 1, &s, o)) return;
  if (k == 3) RET(v_n(s.filled));
  FAIL_IF(s.err && k != 2, s.err);
  fx_agg(x, k, &s.l, 0, o);
}

static gboolean agg_array(Ctx *x, const V *v, int from, gpointer data) {
  Sub *s = data;
  if (v->t == SH_ERR) { if (!s->skip_err && !s->err) s->err = v->s; }
  else if (v->t == SH_NUM) nums_add(x, &s->l, v->n);
  return TRUE;
}

FN(f_aggregate) {
  NUM(0, f);
  OPT(1, opt, 0);
  int k = (int)f, p = (int)opt;
  FAIL_IF(k < 1 || k > 19 || p < 0 || p > 7, E_VALUE);
  Sub s = {.skip_hidden = p & 1, .skip_filtered = p & 1, .skip_nested = p < 4, .skip_err = p == 2 || p == 3 || p == 6 || p == 7};
  double extra = 0;
  if (k >= 14) {
    FAIL_IF(n < 4, E_VALUE);
    V q = x_scalar(x, a[3]);
    if (!fx_num(x, &q, &extra, o)) return;
    if (a[2].t == V_REF) { if (!sub_run(x, 1, a + 2, &s, o)) return; }
    else x_each(x, &a[2], agg_array, &s);
  } else {
    for (int i = 2; i < n; i++) FAIL_IF(a[i].t != V_REF, a[i].t == SH_ERR ? a[i].s : E_VALUE);
    if (!sub_run(x, n - 2, a + 2, &s, o)) return;
  }
  if (k == 3) RET(v_n(s.filled));
  FAIL_IF(s.err && k != 2, s.err);
  fx_agg(x, k, &s.l, extra, o);
}

static int db_column(Ctx *x, const Src *db, const V *f) {
  if (f->t == SH_NUM) return f->n >= 1 && f->n < db->cols + 1 ? (int)f->n - 1 : -1;
  for (int c = 0; c < db->cols && f->t == SH_STR; c++) {
    V h = src_at(db, 0, c);
    if (h.t == SH_STR && text_eq(h.s, f->s)) return c;
  }
  return -1;
}

static void database(Ctx *x, V *a, V *o, char what) {
  Src db, cr;
  if (!src_init(x, &a[0], &db, o) || !src_init(x, &a[2], &cr, o)) return;
  V f = a[1].t == V_MISS ? a[1] : x_scalar(x, a[1]);
  int col = db_column(x, &db, &f);
  gboolean any = f.t == V_MISS || f.t == SH_EMPTY;
  FAIL_IF(col < 0 && !(any && (what == 'c' || what == 'C')), E_VALUE);
  int *map = X_NEW(x, int, cr.cols);
  for (int c = 0; c < cr.cols; c++) { V h = src_at(&cr, 0, c); map[c] = db_column(x, &db, &h); }
  Nums l = {0};
  double cnt = 0;
  V got = {0};
  for (int r = 1; r < db.urows && !x->abort; r++) {
    gboolean hit = cr.rows < 2;
    for (int k = 1; k < cr.rows && !hit; k++) {
      hit = TRUE;
      for (int c = 0; c < cr.cols && hit; c++) {
        V q = k < cr.urows ? src_at(&cr, k, c) : (V){0};
        if (q.t == SH_EMPTY) continue;
        if (map[c] < 0) { x->unsupported = TRUE; return; }
        Crit t;
        crit_init(x, &t, &q);
        if (q.t == SH_STR && *q.s && t.s == q.s && (t.kind == 's' || t.kind == 'w')) {
          t.kind = 'w';
          t.s = x_printf(x, "%s*", q.s);
        }
        V v = src_at(&db, r, map[c]);
        hit = crit_match(&t, &v);
      }
    }
    if (!hit) continue;
    V v = col < 0 ? v_n(1) : src_at(&db, r, col);
    if (what == 'G') { FAIL_IF(cnt > 0, E_NUM); got = v; cnt++; continue; }
    if (what == 'C') { cnt += v.t != SH_EMPTY; continue; }
    if (v.t == SH_ERR && what != 'c') RET(v);
    if (v.t == SH_NUM) nums_add(x, &l, v.n);
  }
  if (what == 'G') RET(cnt ? got : v_e(E_VALUE));
  if (what == 'C') RET(v_n(cnt));
  static const char code[] = " ac-xnpsStvV";
  fx_agg(x, (int)(strchr(code, what) - code), &l, 0, o);
}
FN(f_dsum) { database(x, a, o, 't'); }
FN(f_dcount) { database(x, a, o, 'c'); }
FN(f_dcounta) { database(x, a, o, 'C'); }
FN(f_daverage) { database(x, a, o, 'a'); }
FN(f_dmax) { database(x, a, o, 'x'); }
FN(f_dmin) { database(x, a, o, 'n'); }
FN(f_dget) { database(x, a, o, 'G'); }
FN(f_dproduct) { database(x, a, o, 'p'); }
FN(f_dstdev) { database(x, a, o, 's'); }
FN(f_dstdevp) { database(x, a, o, 'S'); }
FN(f_dvar) { database(x, a, o, 'v'); }
FN(f_dvarp) { database(x, a, o, 'V'); }

const FnDef fx_cond[] = {
  {"COUNTIF", f_countif, 2, 2, "rs", 0}, {"SUMIF", f_sumif, 2, 3, "rsr", 0}, {"AVERAGEIF", f_averageif, 2, 3, "rsr", 0},
  {"COUNTIFS", f_countifs, 2, 254, "(rs)", 0}, {"SUMIFS", f_sumifs, 3, 255, "r(rs)", 0},
  {"AVERAGEIFS", f_averageifs, 3, 255, "r(rs)", 0}, {"MAXIFS", f_maxifs, 3, 255, "r(rs)", FX_XLFN},
  {"MINIFS", f_minifs, 3, 255, "r(rs)", FX_XLFN}, {"SUMPRODUCT", f_sumproduct, 1, 255, "a", 0},
  {"SUBTOTAL", f_subtotal, 2, 255, "sr", 0}, {"AGGREGATE", f_aggregate, 3, 255, "ssa", FX_XLFN},
  {"DSUM", f_dsum, 3, 3, "r", 0}, {"DCOUNT", f_dcount, 3, 3, "r", 0}, {"DCOUNTA", f_dcounta, 3, 3, "r", 0},
  {"DAVERAGE", f_daverage, 3, 3, "r", 0}, {"DMAX", f_dmax, 3, 3, "r", 0}, {"DMIN", f_dmin, 3, 3, "r", 0},
  {"DGET", f_dget, 3, 3, "r", 0}, {"DPRODUCT", f_dproduct, 3, 3, "r", 0}, {"DSTDEV", f_dstdev, 3, 3, "r", 0},
  {"DSTDEVP", f_dstdevp, 3, 3, "r", 0}, {"DVAR", f_dvar, 3, 3, "r", 0}, {"DVARP", f_dvarp, 3, 3, "r", 0},
  {NULL}};
