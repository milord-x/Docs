#include "func.h"

#define MATRIX(i, var) Arr *var = x_matrix(x, &a[i], o); if (!var || x->abort || x->unsupported) return
#define AT(m, r, c) ((m)->v[(gsize)(r) * (m)->cols + (c)])

static Arr *pick(Ctx *x, const Arr *m, gboolean cols, const int *ix, int n) {
  Arr *t = cols ? x_arr(x, m->rows, n) : x_arr(x, n, m->cols);
  for (int r = 0; r < t->rows; r++)
    for (int c = 0; c < t->cols; c++) AT(t, r, c) = cols ? AT(m, r, ix[c]) : AT(m, ix[r], c);
  return t;
}

typedef struct { const Arr *m; gboolean cols; int at, dir; } Key;
typedef struct { const Key *k; int n; } Keys;

static int cmp_rank(const V *v) { return v->t == SH_EMPTY ? 9 : v->t == SH_ERR ? 8 : 0; }
static int cmp_lines(gconstpointer pa, gconstpointer pb, gpointer data) {
  int i = *(const int *)pa, j = *(const int *)pb;
  const Keys *s = data;
  for (int q = 0; q < s->n; q++) {
    const Key *k = &s->k[q];
    const V *u = k->cols ? &AT(k->m, k->at, i) : &AT(k->m, i, k->at), *v = k->cols ? &AT(k->m, k->at, j) : &AT(k->m, j, k->at);
    if (u->t == SH_EMPTY || v->t == SH_EMPTY) {
      if (u->t != v->t) return cmp_rank(u) - cmp_rank(v);
      continue;
    }
    int c = v_cmp(u, v);
    if (c) return k->dir < 0 ? -c : c;
  }
  return i - j;
}
static Arr *sorted(Ctx *x, const Arr *m, gboolean cols, const Key *k, int nk) {
  int n = cols ? m->cols : m->rows, *ix = X_NEW(x, int, n);
  for (int i = 0; i < n; i++) ix[i] = i;
  Keys s = {k, nk};
  g_sort_array(ix, n, sizeof(int), cmp_lines, &s);
  return pick(x, m, cols, ix, n);
}
FN(f_sort) {
  MATRIX(0, m);
  FLAG(3, cols, FALSE);
  int nk = 1;
  V one = v_n(1);
  Arr *ix = x_matrix(x, GIVEN(1) ? &a[1] : &one, o), *ord = ix ? x_matrix(x, GIVEN(2) ? &a[2] : &one, o) : NULL;
  if (!ord) return;
  nk = ix->rows * ix->cols;
  int no = ord->rows * ord->cols;
  FAIL_IF(no != 1 && no != nk, E_VALUE);
  Key *k = X_NEW(x, Key, nk);
  for (int i = 0; i < nk; i++) {
    double p, d;
    if (!fx_num(x, &ix->v[i], &p, o) || !fx_num(x, &ord->v[no == 1 ? 0 : i], &d, o)) return;
    FAIL_IF(p < 1 || p >= (cols ? m->rows : m->cols) + 1 || (d != 1 && d != -1), E_VALUE);
    k[i] = (Key){m, cols, (int)p - 1, (int)d};
  }
  *o = v_arr(sorted(x, m, cols, k, nk));
}
FN(f_sortby) {
  MATRIX(0, m);
  Key *k = X_NEW(x, Key, n);
  int nk = 0;
  gboolean cols = FALSE;
  for (int i = 1; i < n; i += 2, nk++) {
    MATRIX(i, b);
    OPT(i + 1, d, 1);
    FAIL_IF((d != 1 && d != -1) || (b->rows > 1 && b->cols > 1), E_VALUE);
    gboolean by_col = b->rows == 1 && b->cols > 1;
    if (!nk) cols = by_col;
    FAIL_IF(by_col != cols || (cols ? b->cols != m->cols : b->rows != m->rows), E_VALUE);
    k[nk] = (Key){b, cols, 0, (int)d};
  }
  *o = v_arr(sorted(x, m, cols, k, nk));
}

FN(f_unique) {
  MATRIX(0, m);
  FLAG(1, cols, FALSE); FLAG(2, once, FALSE);
  int cnt = cols ? m->cols : m->rows, len = cols ? m->rows : m->cols, size = 16, k = 0;
  while (size < cnt * 2) size *= 2;
  int *slot = X_NEW(x, int, size), *ix = X_NEW(x, int, cnt), *times = X_NEW(x, int, cnt);
  for (int i = 0; i < cnt; i++) {
    guint h = 0;
    for (int j = 0; j < len; j++) h = h * 31 + v_hash(cols ? &AT(m, j, i) : &AT(m, i, j));
    guint s = h & (size - 1);
    for (; slot[s]; s = (s + 1) & (size - 1)) {
      int q = ix[slot[s] - 1], j = 0;
      while (j < len && v_same(cols ? &AT(m, j, i) : &AT(m, i, j), cols ? &AT(m, j, q) : &AT(m, q, j))) j++;
      if (j == len) break;
    }
    if (!slot[s]) { ix[k] = i; slot[s] = ++k; }
    times[slot[s] - 1]++;
  }
  if (once) {
    int w = 0;
    for (int i = 0; i < k; i++) if (times[i] == 1) ix[w++] = ix[i];
    k = w;
  }
  *o = v_arr(pick(x, m, cols, ix, k));
}

FN(f_filter) {
  MATRIX(0, m);
  if (a[1].t == SH_ERR) RET(a[1]);
  MATRIX(1, f);
  gboolean cols = !(f->cols == 1 && f->rows == m->rows);
  FAIL_IF(cols && !(f->rows == 1 && f->cols == m->cols), E_VALUE);
  int cnt = cols ? m->cols : m->rows, k = 0, *ix = X_NEW(x, int, cnt);
  for (int i = 0; i < cnt; i++) {
    gboolean b;
    if (!fx_bool(x, &f->v[i], &b, o)) return;
    if (b) ix[k++] = i;
  }
  if (!k && GIVEN(2)) RET(a[2]);
  *o = v_arr(pick(x, m, cols, ix, k));
}

static gboolean size_ok(Ctx *x, double r, double c, V *o) {
  if (r < 0 || c < 0) *o = v_e(E_VALUE);
  else if (r < 1 || c < 1) *o = v_e(E_CALC);
  else if (r * c > 1.2e7) *o = v_e(E_NUM);
  else return TRUE;
  return FALSE;
}
FN(f_sequence) {
  NUM(0, r); OPT(1, c, 1); OPT(2, s, 1); OPT(3, d, 1);
  r = trunc(r); c = trunc(c);
  if (!size_ok(x, r, c, o)) return;
  Arr *m = x_arr(x, (int)r, (int)c);
  for (int i = 0; i < m->rows * m->cols; i++) m->v[i] = v_n(s + i * d);
  *o = v_arr(m);
}
FN(f_randarray) {
  OPT(0, r, 1); OPT(1, c, 1); OPT(2, lo, 0); OPT(3, hi, 1); FLAG(4, whole, FALSE);
  r = trunc(r); c = trunc(c);
  if (!size_ok(x, r, c, o)) return;
  if (whole) { lo = ceil(lo); hi = floor(hi); }
  FAIL_IF(lo > hi, E_VALUE);
  Arr *m = x_arr(x, (int)r, (int)c);
  for (int i = 0; i < m->rows * m->cols; i++)
    m->v[i] = v_n(whole ? MIN(hi, lo + floor(g_random_double() * (hi - lo + 1))) : lo + g_random_double() * (hi - lo));
  *o = v_arr(m);
}

static void take_drop(Ctx *x, int n, V *a, V *o, gboolean drop) {
  MATRIX(0, m);
  int from[2] = {0, 0}, cnt[2] = {m->rows, m->cols};
  for (int i = 0; i < 2; i++) {
    if (!GIVEN(i + 1)) continue;
    NUM(i + 1, k);
    int q = (int)CLAMP(trunc(k), -cnt[i], cnt[i]);
    if (drop) { if (q > 0) from[i] = q; cnt[i] -= abs(q); }
    else { if (q < 0) from[i] = cnt[i] + q; cnt[i] = abs(q); }
    FAIL_IF(!cnt[i], E_CALC);
  }
  Arr *t = x_arr(x, cnt[0], cnt[1]);
  for (int r = 0; r < t->rows; r++) for (int c = 0; c < t->cols; c++) AT(t, r, c) = AT(m, r + from[0], c + from[1]);
  *o = v_arr(t);
}
FN(f_take) { take_drop(x, n, a, o, FALSE); }
FN(f_drop) { take_drop(x, n, a, o, TRUE); }

static void choose(Ctx *x, int n, V *a, V *o, gboolean cols) {
  MATRIX(0, m);
  Nums l = {0};
  if (!x_nums(x, n - 1, a + 1, &l, o)) return;
  int *ix = X_NEW(x, int, l.n), max = cols ? m->cols : m->rows;
  for (int i = 0; i < l.n; i++) {
    double k = trunc(l.v[i]);
    FAIL_IF(k == 0 || fabs(k) > max, E_VALUE);
    ix[i] = (int)(k > 0 ? k - 1 : max + k);
  }
  *o = v_arr(pick(x, m, cols, ix, l.n));
}
FN(f_choosecols) { choose(x, n, a, o, TRUE); }
FN(f_chooserows) { choose(x, n, a, o, FALSE); }

static void stack(Ctx *x, int n, V *a, V *o, gboolean horiz) {
  Arr **m = X_NEW(x, Arr *, n);
  double along = 0;
  int across = 0;
  for (int i = 0; i < n; i++) {
    if (a[i].t == SH_ERR) { m[i] = x_arr(x, 1, 1); m[i]->v[0] = a[i]; }
    else if (!(m[i] = x_matrix(x, &a[i], o))) return;
    along += horiz ? m[i]->cols : m[i]->rows;
    across = MAX(across, horiz ? m[i]->rows : m[i]->cols);
  }
  if (x->abort || !size_ok(x, along, across, o)) return;
  Arr *t = horiz ? x_arr(x, across, (int)along) : x_arr(x, (int)along, across);
  for (gsize i = 0; i < (gsize)t->rows * t->cols; i++) t->v[i] = v_e(E_NA);
  int at = 0;
  for (int i = 0; i < n; i++) {
    for (int r = 0; r < m[i]->rows; r++)
      for (int c = 0; c < m[i]->cols; c++) AT(t, horiz ? r : at + r, horiz ? at + c : c) = AT(m[i], r, c);
    at += horiz ? m[i]->cols : m[i]->rows;
  }
  *o = v_arr(t);
}
FN(f_vstack) { stack(x, n, a, o, FALSE); }
FN(f_hstack) { stack(x, n, a, o, TRUE); }

static void flatten(Ctx *x, int n, V *a, V *o, gboolean row) {
  MATRIX(0, m);
  OPT(1, ignore, 0); FLAG(2, by_col, FALSE);
  int ig = (int)ignore, k = 0, cnt = m->rows * m->cols;
  FAIL_IF(ig < 0 || ig > 3, E_VALUE);
  Arr *t = x_arr(x, cnt, 1);
  for (int i = 0; i < cnt; i++) {
    V v = by_col ? AT(m, i % m->rows, i / m->rows) : m->v[i];
    if (((ig & 1) && v.t == SH_EMPTY) || ((ig & 2) && v.t == SH_ERR)) continue;
    t->v[k++] = v;
  }
  t->rows = row ? 1 : k;
  t->cols = row ? k : 1;
  *o = v_arr(t);
}
FN(f_tocol) { flatten(x, n, a, o, FALSE); }
FN(f_torow) { flatten(x, n, a, o, TRUE); }

static void wrap(Ctx *x, int n, V *a, V *o, gboolean rows) {
  MATRIX(0, m);
  NUM(1, w);
  V pad = GIVEN(2) ? x_scalar(x, a[2]) : v_e(E_NA);
  FAIL_IF(m->rows > 1 && m->cols > 1, E_VALUE);
  FAIL_IF(w < 1, E_NUM);
  int cnt = m->rows * m->cols, k = (int)MIN(trunc(w), cnt), lines = (cnt + k - 1) / k;
  Arr *t = rows ? x_arr(x, lines, k) : x_arr(x, k, lines);
  for (int i = 0; i < lines * k; i++) AT(t, rows ? i / k : i % k, rows ? i % k : i / k) = i < cnt ? m->v[i] : pad;
  *o = v_arr(t);
}
FN(f_wraprows) { wrap(x, n, a, o, TRUE); }
FN(f_wrapcols) { wrap(x, n, a, o, FALSE); }

FN(f_expand) {
  MATRIX(0, m);
  OPT(1, r, m->rows); OPT(2, c, m->cols);
  V pad = GIVEN(3) ? x_scalar(x, a[3]) : v_e(E_NA);
  r = trunc(r); c = trunc(c);
  FAIL_IF(r < m->rows || c < m->cols, E_VALUE);
  if (!size_ok(x, r, c, o)) return;
  Arr *t = x_arr(x, (int)r, (int)c);
  for (int i = 0; i < t->rows; i++) for (int j = 0; j < t->cols; j++) AT(t, i, j) = i < m->rows && j < m->cols ? AT(m, i, j) : pad;
  *o = v_arr(t);
}

#define A(name, fn, lo, hi, spec) {name, fn, lo, hi, spec, FX_XLFN | FX_DYN}
const FnDef fx_array[] = {
  {"SORT", f_sort, 1, 4, "aaas", FX_XLWS | FX_DYN}, {"FILTER", f_filter, 2, 3, "aar", FX_XLWS | FX_DYN},
  A("SORTBY", f_sortby, 2, 255, "a(as)"), A("UNIQUE", f_unique, 1, 3, "ass"), A("SEQUENCE", f_sequence, 1, 4, "s"),
  A("RANDARRAY", f_randarray, 0, 5, "s"), A("TAKE", f_take, 2, 3, "ass"), A("DROP", f_drop, 2, 3, "ass"),
  A("CHOOSECOLS", f_choosecols, 2, 254, "a"), A("CHOOSEROWS", f_chooserows, 2, 254, "a"), A("VSTACK", f_vstack, 1, 254, "a"),
  A("HSTACK", f_hstack, 1, 254, "a"), A("TOCOL", f_tocol, 1, 3, "ass"), A("TOROW", f_torow, 1, 3, "ass"),
  A("WRAPROWS", f_wraprows, 2, 3, "ass"), A("WRAPCOLS", f_wrapcols, 2, 3, "ass"), A("EXPAND", f_expand, 2, 4, "asss"),
  {NULL}};
