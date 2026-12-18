#include "func.h"

#define AT(m, r, c) ((m)->v[(gsize)(r) * (m)->cols + (c)])
#define STOP (x->abort || x->unsupported)

typedef struct { const Arr *m; ShSheet *sh; ShRange g; int rows, cols; } In;

static gboolean in_init(Ctx *x, const V *v, In *s, V *o) {
  memset(s, 0, sizeof *s);
  if (v->t == SH_ERR) { *o = *v; return FALSE; }
  if (v->t == V_FN) { *o = v_e(E_VALUE); return FALSE; }
  if (!(s->m = x_matrix(x, v, o)) || STOP) return FALSE;
  s->rows = s->m->rows;
  s->cols = s->m->cols;
  if (v->t == V_REF && v->r->n == 1) { s->sh = v->r->a[0].sheet; s->g = v->r->a[0].range; }
  return TRUE;
}
static V in_at(Ctx *x, const In *s, int r, int c) {
  if (s->sh) { int a = s->g.r1 + r, b = s->g.c1 + c; return x_ref(x, s->sh, (ShRange){a, b, a, b}); }
  return AT(s->m, r, c);
}

FN(f_map) {
  int k = n - 1, rows = 0, cols = 0;
  In *s = X_NEW(x, In, k);
  V *p = X_NEW(x, V, k);
  for (int i = 0; i < k; i++) {
    if (!in_init(x, &a[i], &s[i], o)) return;
    rows = MAX(rows, s[i].rows);
    cols = MAX(cols, s[i].cols);
  }
  Arr *t = x_arr(x, rows, cols);
  for (int r = 0; r < rows; r++)
    for (int c = 0; c < cols; c++) {
      gboolean in = TRUE;
      for (int i = 0; i < k; i++) {
        if (r >= s[i].rows || c >= s[i].cols) in = FALSE;
        else p[i] = in_at(x, &s[i], r, c);
      }
      V v = in ? x_single(x, x_call(x, &a[k], k, p)) : v_e(E_NA);
      if (STOP) return;
      AT(t, r, c) = v;
    }
  *o = v_arr(t);
}

static void fold(Ctx *x, int n, V *a, V *o, gboolean scan) {
  const V *arr = &a[n - 2], *f = &a[n - 1];
  In s;
  if (!in_init(x, arr, &s, o)) return;
  V acc = n > 2 && a[0].t != V_MISS ? a[0] : (V){.t = V_MISS};
  Arr *t = scan ? x_arr(x, s.rows, s.cols) : NULL;
  for (int r = 0; r < s.rows; r++)
    for (int c = 0; c < s.cols; c++) {
      V p[2] = {acc, in_at(x, &s, r, c)};
      if (!r && !c && acc.t == V_MISS) acc = p[1];
      else acc = x_call(x, f, 2, p);
      if (STOP) return;
      if (scan) { acc = x_single(x, acc); AT(t, r, c) = acc; }
    }
  *o = scan ? v_arr(t) : acc;
}
FN(f_reduce) { fold(x, n, a, o, FALSE); }
FN(f_scan) { fold(x, n, a, o, TRUE); }

static void by_line(Ctx *x, V *a, V *o, gboolean rows) {
  In s;
  if (!in_init(x, &a[0], &s, o)) return;
  int cnt = rows ? s.rows : s.cols, len = rows ? s.cols : s.rows;
  Arr *t = rows ? x_arr(x, cnt, 1) : x_arr(x, 1, cnt);
  for (int i = 0; i < cnt; i++) {
    V p;
    if (s.sh) {
      ShRange g = s.g;
      if (rows) g.r1 = g.r2 = s.g.r1 + i; else g.c1 = g.c2 = s.g.c1 + i;
      p = x_ref(x, s.sh, g);
    } else {
      Arr *l = rows ? x_arr(x, 1, len) : x_arr(x, len, 1);
      for (int j = 0; j < len; j++) l->v[j] = rows ? AT(s.m, i, j) : AT(s.m, j, i);
      p = v_arr(l);
    }
    t->v[i] = x_single(x, x_call(x, &a[1], 1, &p));
    if (STOP) return;
  }
  *o = v_arr(t);
}
FN(f_byrow) { by_line(x, a, o, TRUE); }
FN(f_bycol) { by_line(x, a, o, FALSE); }

FN(f_makearray) {
  NUM(0, r); NUM(1, c);
  r = trunc(r); c = trunc(c);
  FAIL_IF(r < 1 || c < 1, E_VALUE);
  FAIL_IF(r * c > 1.2e7, E_NUM);
  Arr *t = x_arr(x, (int)r, (int)c);
  for (int i = 0; i < t->rows; i++)
    for (int j = 0; j < t->cols; j++) {
      V p[2] = {v_n(i + 1), v_n(j + 1)};
      AT(t, i, j) = x_single(x, x_call(x, &a[2], 2, p));
      if (STOP) return;
    }
  *o = v_arr(t);
}

FN(f_isomitted) { *o = v_b(a[0].t == V_MISS); }

typedef struct {
  const Arr *m;
  int n, *first, *of;
} Groups;

static int cmp_groups(gconstpointer pa, gconstpointer pb, gpointer data) {
  int i = *(const int *)pa, j = *(const int *)pb;
  const Arr *m = data;
  for (int c = 0; c < m->cols; c++) {
    const V *u = &AT(m, i, c), *v = &AT(m, j, c);
    if (u->t == SH_EMPTY || v->t == SH_EMPTY) { if (u->t != v->t) return u->t == SH_EMPTY ? 1 : -1; continue; }
    int k = v_cmp(u, v);
    if (k) return k;
  }
  return 0;
}

static void groups_init(Ctx *x, Groups *g, const Arr *m, int first, const gboolean *use) {
  int *ix = X_NEW(x, int, m->rows), cnt = 0;
  g->m = m;
  g->of = X_NEW(x, int, m->rows);
  g->first = X_NEW(x, int, m->rows);
  g->n = 0;
  for (int r = 0; r < m->rows; r++) { g->of[r] = -1; if (r >= first && use[r]) ix[cnt++] = r; }
  g_sort_array(ix, cnt, sizeof(int), cmp_groups, (gpointer)m);
  for (int i = 0; i < cnt; i++) {
    if (!i || cmp_groups(&ix[i - 1], &ix[i], (gpointer)m)) g->first[g->n++] = ix[i];
    g->of[ix[i]] = g->n - 1;
  }
}

typedef struct { const Groups *g, *h; int gi, hi, level; } Want;
static gboolean wanted(const Want *w, int r) {
  if (w->g->of[r] < 0) return FALSE;
  if (w->gi >= 0) {
    if (w->level < 0) { if (w->g->of[r] != w->gi) return FALSE; }
    else for (int c = 0; c <= w->level; c++) if (!v_same(&AT(w->g->m, r, c), &AT(w->g->m, w->g->first[w->gi], c))) return FALSE;
  }
  return w->hi < 0 || w->h->of[r] == w->hi;
}
static V aggregate(Ctx *x, const V *f, const Arr *val, int c, const Want *w, const Want *rel) {
  int cnt = 0, all = 0;
  for (int r = 0; r < val->rows; r++) { cnt += wanted(w, r); if (rel) all += wanted(rel, r); }
  if (!cnt) return v_s("");
  V p[2];
  for (int k = 0; k < 2; k++) {
    Arr *l = x_arr(x, k ? MAX(all, 1) : cnt, 1);
    int q = 0;
    for (int r = 0; r < val->rows; r++) if (k ? rel && wanted(rel, r) : wanted(w, r)) l->v[q++] = AT(val, r, c);
    p[k] = v_arr(l);
  }
  gboolean two = rel != NULL;
  return x_single(x, x_call(x, f, two ? 2 : 1, p));
}

static gboolean headers(Ctx *x, const V *a, const Arr *val, int *first, gboolean *show, gboolean *make, V *o, gboolean multi) {
  double h = -1;
  *first = 0;
  *show = *make = FALSE;
  if (a && a->t != V_MISS && !fx_num(x, a, &h, o)) return FALSE;
  if (h == -1) {
    if (val->rows > 1 && val->v[0].t == SH_STR && AT(val, 1, 0).t == SH_NUM) { *first = 1; *show = multi; }
    return TRUE;
  }
  if (h != 0 && h != 1 && h != 2 && h != 3) { *o = v_e(E_VALUE); return FALSE; }
  *first = h == 1 || h == 3;
  *show = h == 3;
  *make = h == 2;
  return TRUE;
}

static gboolean row_filter(Ctx *x, const V *a, int rows, gboolean *use, V *o) {
  for (int r = 0; r < rows; r++) use[r] = TRUE;
  if (!a || a->t == V_MISS) return TRUE;
  Arr *m = x_matrix(x, a, o);
  if (!m || STOP) return FALSE;
  if (m->rows != rows || m->cols != 1) { *o = v_e(E_VALUE); return FALSE; }
  for (int r = 0; r < rows; r++) if (!fx_bool(x, &m->v[r], &use[r], o)) return FALSE;
  return TRUE;
}

static gboolean reorder(Ctx *x, const V *a, Groups *g, const V *f, const Arr *val, gboolean two, int *ord, V *o) {
  for (int i = 0; i < g->n; i++) ord[i] = i;
  if (!a || a->t == V_MISS) return TRUE;
  Arr *m = x_matrix(x, a, o);
  if (!m || STOP) return FALSE;
  int nk = m->rows * m->cols, keys = g->m->cols;
  for (int k = nk - 1; k >= 0; k--) {
    double d;
    if (!fx_num(x, &m->v[k], &d, o)) return FALSE;
    int c = (int)fabs(d) - 1;
    if (c < 0 || c >= keys + val->cols) { *o = v_e(E_VALUE); return FALSE; }
    V *by = X_NEW(x, V, g->n);
    Want rel = {g, g, -1, -1, -1};
    for (int i = 0; i < g->n; i++) {
      Want w = {g, g, i, -1, -1};
      by[i] = c < keys ? AT(g->m, g->first[i], c) : aggregate(x, f, val, c - keys, &w, two ? &rel : NULL);
      if (STOP) return FALSE;
    }
    for (int i = 1; i < g->n; i++) {
      int t = ord[i], j = i;
      while (j > 0) { int q = v_cmp(&by[ord[j - 1]], &by[t]); if ((d < 0 ? -q : q) <= 0) break; ord[j] = ord[j - 1]; j--; }
      ord[j] = t;
    }
  }
  return TRUE;
}

static gboolean depth(Ctx *x, const V *a, int def, int max, int *d, V *o) {
  double v = def;
  if (a && a->t != V_MISS && !fx_num(x, a, &v, o)) return FALSE;
  *d = (int)v;
  if (fabs(v) > max) { *o = v_e(E_VALUE); return FALSE; }
  return TRUE;
}

FN(f_groupby) {
  Arr *key = x_matrix(x, &a[0], o), *val = key ? x_matrix(x, &a[1], o) : NULL;
  if (!val || STOP) return;
  FAIL_IF(key->rows != val->rows, E_VALUE);
  FAIL_IF(a[2].t != V_FN, E_VALUE);
  int first, total;
  gboolean show, make, two, *use = X_NEW(x, gboolean, key->rows);
  if (!headers(x, n > 3 ? &a[3] : NULL, val, &first, &show, &make, o, key->cols > 1) || !depth(x, n > 4 ? &a[4] : NULL, 1, 2, &total, o) ||
      !row_filter(x, n > 6 ? &a[6] : NULL, key->rows, use, o)) return;
  two = x_arity(&a[2]) == 2;
  Groups g;
  groups_init(x, &g, key, first, use);
  FAIL_IF(!g.n, E_CALC);
  int *ord = X_NEW(x, int, g.n), nk = key->cols, nv = val->cols;
  if (!reorder(x, n > 5 ? &a[5] : NULL, &g, &a[2], val, two, ord, o)) return;
  gboolean subs = abs(total) == 2 && nk > 1, top = total < 0;
  Arr *t = x_arr(x, g.n * 2 + 2, nk + nv);
  for (gsize i = 0; i < (gsize)t->rows * t->cols; i++) t->v[i] = v_s("");
  int w = 0;
  Want rel = {&g, &g, -1, -1, -1};
  if (show || make) {
    for (int c = 0; c < nk; c++) AT(t, w, c) = make ? v_s(x_printf(x, "Row Field %d", c + 1)) : AT(key, 0, c);
    for (int c = 0; c < nv; c++) AT(t, w, nk + c) = make ? v_s(x_printf(x, "Value %d", c + 1)) : AT(val, 0, c);
    w++;
  }
#define LINE(gi, lev) do { Want q_ = {&g, &g, (gi), -1, (lev)}; \
    for (int c_ = 0; c_ < nv; c_++) { AT(t, w, nk + c_) = aggregate(x, &a[2], val, c_, &q_, two ? &rel : NULL); if (STOP) return; } w++; } while (0)
  if (total && top) { AT(t, w, 0) = v_s(subs ? "Grand Total" : "Total"); LINE(-1, -1); }
  for (int i = 0; i < g.n; i++) {
    int r = g.first[ord[i]];
    gboolean begins = !i || !v_same(&AT(key, r, 0), &AT(key, g.first[ord[i - 1]], 0));
    gboolean ends = i == g.n - 1 || !v_same(&AT(key, r, 0), &AT(key, g.first[ord[i + 1]], 0));
    if (subs && top && begins) { AT(t, w, 0) = AT(key, r, 0); LINE(ord[i], 0); }
    for (int c = 0; c < nk; c++) AT(t, w, c) = AT(key, r, c);
    LINE(ord[i], -1);
    if (subs && !top && ends) { AT(t, w, 0) = AT(key, r, 0); LINE(ord[i], 0); }
  }
  if (total && !top) { AT(t, w, 0) = v_s(subs ? "Grand Total" : "Total"); LINE(-1, -1); }
#undef LINE
  t->rows = w;
  *o = v_arr(t);
}

FN(f_pivotby) {
  Arr *rk = x_matrix(x, &a[0], o), *ck = rk ? x_matrix(x, &a[1], o) : NULL, *val = ck ? x_matrix(x, &a[2], o) : NULL;
  if (!val || STOP) return;
  FAIL_IF(rk->rows != val->rows || ck->rows != val->rows || a[3].t != V_FN, E_VALUE);
  int first, rt, ct;
  gboolean show, make, two, *use = X_NEW(x, gboolean, rk->rows);
  if (!headers(x, n > 4 ? &a[4] : NULL, val, &first, &show, &make, o, FALSE) || !depth(x, n > 5 ? &a[5] : NULL, 1, 2, &rt, o) ||
      !depth(x, n > 7 ? &a[7] : NULL, 1, 2, &ct, o) || !row_filter(x, n > 9 ? &a[9] : NULL, rk->rows, use, o)) return;
  two = x_arity(&a[3]) == 2;
  double relto = 0;
  if (n > 10 && a[10].t != V_MISS && !fx_num(x, &a[10], &relto, o)) return;
  Groups g, h;
  groups_init(x, &g, rk, first, use);
  groups_init(x, &h, ck, first, use);
  FAIL_IF(!g.n || !h.n, E_CALC);
  FAIL_IF((double)(g.n + 1) * (h.n + 1) * val->cols > 1e6, E_NUM);
  int *ro = X_NEW(x, int, g.n), *co = X_NEW(x, int, h.n), nk = rk->cols, nv = val->cols, nh = ck->cols + (nv > 1);
  if (!reorder(x, n > 6 ? &a[6] : NULL, &g, &a[3], val, two, ro, o) || !reorder(x, n > 8 ? &a[8] : NULL, &h, &a[3], val, two, co, o)) return;
  int rows = g.n + (rt != 0), cols = h.n + (ct != 0);
  Arr *t = x_arr(x, nh + rows, nk + cols * nv);
  for (gsize i = 0; i < (gsize)t->rows * t->cols; i++) t->v[i] = v_s("");
  for (int j = 0; j < cols; j++) {
    int hi = ct < 0 ? j - 1 : j;
    gboolean sum = hi < 0 || hi >= h.n;
    for (int k = 0; k < nv; k++) {
      for (int c = 0; c < ck->cols; c++) AT(t, c, nk + j * nv + k) = !sum ? AT(ck, h.first[co[hi]], c) : v_s(c ? "" : "Total");
      if (nv > 1) AT(t, nh - 1, nk + j * nv + k) = first ? AT(val, 0, k) : v_s(x_printf(x, "Value %d", k + 1));
    }
  }
  if (show) for (int c = 0; c < nk; c++) AT(t, nh - 1, c) = AT(rk, 0, c);
  for (int i = 0; i < rows; i++) {
    int gi = rt < 0 ? i - 1 : i;
    gboolean sum = gi < 0 || gi >= g.n;
    for (int c = 0; c < nk; c++) AT(t, nh + i, c) = !sum ? AT(rk, g.first[ro[gi]], c) : v_s(c ? "" : "Total");
    for (int j = 0; j < cols; j++) {
      int hi = ct < 0 ? j - 1 : j;
      Want w = {&g, &h, sum ? -1 : ro[gi], hi < 0 || hi >= h.n ? -1 : co[hi], -1};
      Want rel = {&g, &h, relto == 1 ? w.gi : -1, relto == 0 ? w.hi : -1, -1};
      for (int k = 0; k < nv; k++) {
        AT(t, nh + i, nk + j * nv + k) = aggregate(x, &a[3], val, k, &w, two ? &rel : NULL);
        if (STOP) return;
      }
    }
  }
  *o = v_arr(t);
}

FN(f_percentof) {
  Nums p = {0}, q = {0};
  if (!x_nums(x, 1, a, &p, o) || !x_nums(x, 1, a + 1, &q, o)) return;
  double s = 0, t = 0;
  for (int i = 0; i < p.n; i++) s += p.v[i];
  for (int i = 0; i < q.n; i++) t += q.v[i];
  FAIL_IF(t == 0, E_DIV0);
  *o = v_n(s / t);
}

#define H(name, fn, lo, hi, spec) {name, fn, lo, hi, spec, FX_XLFN | FX_DYN | FX_HOF}
const FnDef fx_lambda[] = {
  H("MAP", f_map, 2, 254, "r"), H("REDUCE", f_reduce, 2, 3, "r"), H("SCAN", f_scan, 2, 3, "r"), H("BYROW", f_byrow, 2, 2, "r"),
  H("BYCOL", f_bycol, 2, 2, "r"), H("MAKEARRAY", f_makearray, 3, 3, "ssr"), H("GROUPBY", f_groupby, 3, 8, "aarssaas"),
  H("PIVOTBY", f_pivotby, 4, 11, "aaarssasaas"), {"ISOMITTED", f_isomitted, 1, 1, "r", FX_XLFN},
  {"PERCENTOF", f_percentof, 2, 2, "r", FX_XLFN}, {NULL}};
