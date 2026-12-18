#include "smart-def.h"
#include "geom.h"
#include "render.h"
#include "i18n.h"
#include <math.h>
#include <string.h>

#define MAX_LN 24000
#define MM (72 / 25.4)
#define FONT_MAX 65
#define FONT_MIN 5

typedef struct LN LN;
struct LN {
  const DNode *def, *alg, *shape, *vars;
  int cur;
  LN *parent, **ch;
  int n_ch, i, end;
  const DNode **con; int n_con;
  const DNode **rule; int n_rule;
  int *of, n_of;
  double v[C_N];
  guint64 set, pass, firm;
  const LN *who[2];
  double sx, sy;
  struct { double best; gboolean stuck; } by[3];
  double aw, ah;
  double cx, cy;
  const char *only_x, *only_y;
  double hfont; int hfrom;
  const DConstr *marg[4]; int marg_ref[4];
  const struct LN *under; double under_k;
  double tie;
  double wmul;
  double x, y, w, h;
  double cw, chh;
  double ax;
  double ay;
  double grow;
  double rot;
  double over;
  int old;
  double csx, csy, clx, cly, cang;
  gboolean wait, cust_t, flip_h, flip_v;
  SlText *text; int *par_node, *par_lvl; int n_par;
  gboolean bulleted, has_parent_text;
  double tx[4], tx_rot;
  double fit_w, fit_h;
  char *path; gboolean filled_path;
  const char *geo; double adj[8];
  gboolean placed, arr[2];
};

typedef struct { const DNode *c; LN *own, *ref; int first; int n; } Inst;

typedef struct {
  SmModel *m;
  SmDef *def;
  SlPres *pres;
  SmTextFn text; gpointer data;
  GPtrArray *ln;
  GArray *inst; LN **targets; int n_targets;
  SlText **pt_text;
  double W, H;
  int *uf;
  double *cap, *font;
  gboolean *fixed;
  GArray *lte;
  int steps;
  int *deep;
  gboolean over;
  gboolean wide;
  GPtrArray *made;
  gboolean *taken;
} E;

typedef struct { int to, from; double fact; } Lte;

static gboolean is_node(const SmPoint *p) { return p->type == SM_NODE || p->type == SM_ASST; }

static gboolean type_ok(const SmPoint *p, PType t) {
  switch (t) {
    case PT_ALL: return p->type != SM_PRES;
    case PT_DOC: return p->type == SM_DOC;
    case PT_NODE: return is_node(p);
    case PT_NORM: return p->type == SM_NODE;
    case PT_NONNORM: return p->type != SM_NODE && p->type != SM_PRES;
    case PT_ASST: return p->type == SM_ASST;
    case PT_NONASST: return p->type == SM_NODE;
    case PT_PAR: return p->type == SM_PAR;
    case PT_SIB: return p->type == SM_SIB;
    case PT_PRES: return FALSE;
  }
  return FALSE;
}

static void put(const SmModel *m, GArray *out, int i, PType t) {
  if (i >= 0 && out->len < 200000 && type_ok(&m->p[i], t)) g_array_append_val(out, i);
}

static void put_child(const SmModel *m, GArray *out, int parent, int k, const Step *s, gboolean des) {
  const SmPoint *p = &m->p[parent];
  int c = p->ch[k];
  put(m, out, m->p[c].par, s->type);
  put(m, out, c, s->type);
  if (des) for (int q = 0; q < m->p[c].n_ch; q++) put_child(m, out, c, q, s, TRUE);
  if (k < p->n_ch - 1 || !s->hide_last) put(m, out, m->p[c].sib, s->type);
}

static int node_of(const SmModel *m, int i) { return m->p[i].owner >= 0 ? m->p[i].owner : i; }

static int sib_index(const SmModel *m, int i, int *n) {
  i = node_of(m, i);
  int p = m->p[i].parent;
  *n = p >= 0 ? m->p[p].n_ch : 1;
  for (int k = 0; p >= 0 && k < *n; k++) if (m->p[p].ch[k] == i) return k;
  return 0;
}

static void axis(const E *e, int i, const Step *s, GArray *out) {
  const SmModel *m = e->m;
  const SmPoint *p = &m->p[i];
  int n;
  switch (s->axis) {
    case AX_NONE: break;
    case AX_SELF: put(m, out, i, s->type); break;
    case AX_DESSELF: put(m, out, i, s->type); __attribute__((fallthrough));
    case AX_CH: case AX_DES: for (int k = 0; k < p->n_ch; k++) put_child(m, out, i, k, s, s->axis != AX_CH); break;
    case AX_PAR: put(m, out, p->owner >= 0 ? m->p[p->owner].parent : p->parent, s->type); break;
    case AX_ANCSELF: put(m, out, i, s->type); __attribute__((fallthrough));
    case AX_ANC: for (int k = m->p[node_of(m, i)].parent; k >= 0; k = m->p[k].parent) put(m, out, k, s->type); break;
    case AX_ROOT: put(m, out, m->doc, s->type); break;
    case AX_FSIB: case AX_FOLLOW: case AX_PSIB: case AX_PRECED: {
      int q = node_of(m, i), k = sib_index(m, i, &n), par = m->p[q].parent;
      if (par < 0) break;
      GArray *all = g_array_new(FALSE, FALSE, sizeof(int));
      Step any = {.type = PT_ALL, .hide_last = s->hide_last};
      gboolean fwd = s->axis == AX_FSIB || s->axis == AX_FOLLOW;
      int a = fwd ? k : s->cnt == 1 && s->st == -1 ? MAX(0, k - 1) : 0, b = fwd ? s->cnt == 1 && s->st == 1 ? MIN(n, k + 2) : n : k + 1;
      for (int c = a; c < b; c++) put_child(m, all, par, c, &any, FALSE);
      int at = -1;
      for (guint c = 0; c < all->len; c++) if (g_array_index(all, int, c) == i) at = c;
      for (int c = fwd ? at + 1 : 0; c < (fwd ? (int)all->len : at); c++) put(m, out, g_array_index(all, int, c), s->type);
      g_array_free(all, TRUE);
      break;
    }
  }
}

static GArray *collect(E *e, const DNode *d, int cur) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(int));
  if (!d->n_steps) return a;
  g_array_append_val(a, cur);
  for (int k = 0; k < d->n_steps; k++) {
    const Step *s = &d->steps[k];
    GArray *b = g_array_new(FALSE, FALSE, sizeof(int)), *one = g_array_new(FALSE, FALSE, sizeof(int));
    for (guint i = 0; i < a->len && b->len < 200000; i++) {
      g_array_set_size(one, 0);
      axis(e, g_array_index(a, int, i), s, one);
      int n = one->len, step = s->step ? s->step : 1, cnt = s->cnt > 0 ? s->cnt : G_MAXINT;
      for (int q = s->st < 0 ? n + s->st : MAX(s->st, 1) - 1; q >= 0 && q < n && cnt-- > 0; q += step) g_array_append_val(b, g_array_index(one, int, q));
    }
    g_array_free(one, TRUE);
    g_array_free(a, TRUE);
    a = b;
  }
  return a;
}

static int deepest(E *e, int i) {
  if (e->deep[i]) return e->deep[i] - 1;
  const SmPoint *p = &e->m->p[i];
  int d = p->depth;
  for (int k = 0; k < p->n_ch; k++) d = MAX(d, deepest(e, p->ch[k]));
  e->deep[i] = d + 1;
  return d;
}

static const char *var_value(E *e, const LN *ln, const char *name) {
  gboolean branch = !strcmp(name, "hierBranch");
  for (const LN *l = ln; l; l = l->parent) {
    if (l->old >= 0 && e->m->p[l->old].prset) {
      const char *s = strstr(e->m->p[l->old].prset, "presLayoutVars"), *p = s ? strstr(s, branch ? "hierBranch" : "dgm:dir") : NULL, *v = p ? strstr(p, "val=\"") : NULL, *q = p ? strchr(p, '>') : NULL;
      static const char *const vals[] = {"std", "init", "l", "r", "hang", "norm", "rev"};
      if (v && q && v < q) for (guint i = 0; i < G_N_ELEMENTS(vals); i++)
        if (g_str_has_prefix(v + 5, vals[i]) && v[5 + strlen(vals[i])] == '"') return vals[i];
      if (p) return branch ? "std" : "norm";
    }
    const char *d = l->vars ? branch ? l->vars->branch : l->vars->dir : NULL;
    if (d) return d;
  }
  return branch ? "std" : !strcmp(name, "dir") ? "norm" : "";
}

static gboolean holds(E *e, const LN *ln, const DNode *d, int cur) {
  if (d->func == 5) {
    const char *v = var_value(e, ln, d->arg ? d->arg : "");
    gboolean eq = !strcmp(v, d->val ? d->val : "");
    return d->op == 1 ? !eq : eq;
  }
  int n, v = 0, k;
  const SmModel *m = e->m;
  switch (d->func) {
    case 1: v = sib_index(m, cur, &n) + 1; break;
    case 2: k = sib_index(m, cur, &n); v = m->p[cur].type == SM_SIB ? MAX(1, n - 1 - k) : n - k; break;
    case 3: v = (sib_index(m, cur, &n) + 1) % 2 == 0; break;
    case 4: v = (sib_index(m, cur, &n) + 1) % 2 == 1; break;
    case 6: v = m->p[node_of(m, cur)].depth; break;
    default: {
      GArray *a = NULL;
      if (d->func == 7) {
        DNode up = *d;
        up.n_steps = MAX(0, d->n_steps - 1);
        int from = cur;
        if (up.n_steps && (a = collect(e, &up, cur))->len) from = g_array_index(a, int, 0);
        v = deepest(e, node_of(m, from)) - m->p[node_of(m, from)].depth;
      } else {
        a = collect(e, d, cur);
        v = a->len;
      }
      if (a) g_array_free(a, TRUE);
    }
  }
  int w = 0;
  if (d->val) w = !strcmp(d->val, "true") ? 1 : atoi(d->val);
  switch (d->op) {
    case 0: return v == w;
    case 1: return v != w;
    case 2: return v > w;
    case 3: return v < w;
    case 4: return v >= w;
    default: return v <= w;
  }
}

static double cust(E *e, int old, const char *name, double def) {
  if (old < 0 || !e->m->p[old].prset || !strstr(e->m->p[old].prset, name)) return def;
  char *v = sm_attr(e->m, old, name);
  double r = def;
  if (v) {
    char *end;
    r = g_ascii_strtod(v, &end);
    if (*end == '%') r *= 1000;
    if (!isfinite(r)) r = def;
  }
  g_free(v);
  return r;
}

static LN *ln_new(E *e, LN *parent, const DNode *def, int cur) {
  if (e->ln->len >= MAX_LN) { e->over = TRUE; return NULL; }
  LN *l = g_new0(LN, 1);
  l->def = def;
  l->cur = cur;
  l->parent = parent;
  l->i = e->ln->len;
  l->sx = l->sy = 1;
  g_ptr_array_add(e->ln, l);
  if (parent) {
    if (!(parent->n_ch & (parent->n_ch - 1))) parent->ch = g_renew(LN *, parent->ch, MAX(1, parent->n_ch * 2));
    parent->ch[parent->n_ch++] = l;
  }
  l->old = sm_pres(e->m, e->m->p[cur].id, def->name ? def->name : "");
  if (l->old >= 0 && e->taken[l->old]) l->old = -1;
  if (l->old >= 0) e->taken[l->old] = TRUE;
  const char *ps = l->old >= 0 ? e->m->p[l->old].prset : NULL;
  l->csx = l->csy = 1;
  if (ps && strstr(ps, "cust")) {
    l->csx = CLAMP(cust(e, l->old, "custScaleX", 100000) / 100000, 0, 100);
    l->csy = CLAMP(cust(e, l->old, "custScaleY", 100000) / 100000, 0, 100);
    l->clx = (cust(e, l->old, "custLinFactNeighborX", 0) + cust(e, l->old, "custLinFactX", 0)) / 100000;
    l->cly = (cust(e, l->old, "custLinFactNeighborY", 0) + cust(e, l->old, "custLinFactY", 0)) / 100000;
    l->cang = cust(e, l->old, "custAng", 0) / 60000;
    l->cust_t = cust(e, l->old, "custT", 0) != 0;
    l->flip_h = cust(e, l->old, "custFlipHor", 0) != 0;
    l->flip_v = cust(e, l->old, "custFlipVert", 0) != 0;
  }
  return l;
}

static void build(E *e, LN *ln, const DNode *d, int cur, int depth) {
  if (depth > 240 || e->over) return;
  if (++e->steps > 400000) { e->over = TRUE; return; }
  for (int i = 0; i < d->n_ch && !e->over; i++) {
    const DNode *c = d->ch[i];
    switch (c->kind) {
      case D_LAYOUT: { LN *l = ln_new(e, ln, c, cur); if (l) build(e, l, c, cur, depth + 1); break; }
      case D_FOREACH: {
        const DNode *t = c->ref ? g_hash_table_lookup(e->def->named, c->ref) : c;
        if (!t) break;
        GArray *a = collect(e, t, cur);
        for (guint k = 0; k < a->len; k++) build(e, ln, t, g_array_index(a, int, k), depth + 1);
        g_array_free(a, TRUE);
        break;
      }
      case D_CHOOSE:
        for (int k = 0; k < c->n_ch; k++)
          if (c->ch[k]->kind == D_ELSE || (c->ch[k]->kind == D_IF && holds(e, ln, c->ch[k], cur))) { build(e, ln, c->ch[k], cur, depth + 1); break; }
        break;
      case D_ALG: if (!ln->alg) ln->alg = c; break;
      case D_SHAPE: if (!ln->shape) ln->shape = c; break;
      case D_VARS: if (!ln->vars) ln->vars = c; break;
      case D_PRESOF:
        if (!ln->of) {
          GArray *a = collect(e, c, cur);
          ln->n_of = a->len;
          ln->of = (int *)g_array_free(a, FALSE);
        }
        break;
      case D_CONSTR: ln->con = g_renew(const DNode *, ln->con, ln->n_con + 1); ln->con[ln->n_con++] = c; break;
      case D_RULE: ln->rule = g_renew(const DNode *, ln->rule, ln->n_rule + 1); ln->rule[ln->n_rule++] = c; break;
      default: break;
    }
  }
}

static int number(LN *l, int i) {
  l->i = i++;
  for (int k = 0; k < l->n_ch; k++) i = number(l->ch[k], i);
  return l->end = i;
}

static int by_i(gconstpointer a, gconstpointer b) { return (*(LN **)a)->i - (*(LN **)b)->i; }

static Alg alg(const LN *l) { return l->alg ? l->alg->alg.type : l->n_ch ? ALG_COMP : ALG_SP; }

static const char *par(const LN *l, const char *name, const char *def) {
  const char *v = l->alg ? g_hash_table_lookup(l->alg->alg.par, name) : NULL;
  return v ? v : def;
}

static gboolean par_is(const LN *l, const char *name, const char *val) {
  const char *v = par(l, name, NULL);
  return v && !strcmp(v, val);
}

static double par_num(const LN *l, const char *name, double def) {
  const char *v = par(l, name, NULL);
  double d = v ? g_ascii_strtod(v, NULL) : def;
  return isfinite(d) ? d : def;
}

static gboolean is_font(CType t) { return t == C_PRIM || t == C_SECF; }

static gboolean wants(const E *e, const LN *l, const char *name, PType t) {
  return (!name || l->def->name == name) && (t == PT_ALL || type_ok(&e->m->p[l->cur], t));
}

static gboolean present(const E *e, const LN *l, int who, const char *name, PType t) {
  if (who == 1) { for (int q = 0; q < l->n_ch; q++) if (wants(e, l->ch[q], name, t)) return TRUE; }
  else for (int q = l->i + 1; q < l->end; q++) if (wants(e, e->ln->pdata[q], name, t)) return TRUE;
  return FALSE;
}

static const DNode *via_absent(E *e, LN *l, int k) {
  const DNode *d = l->con[k];
  for (int hop = 0; hop < 12 && d->c.has_ref && d->c.ref_who && !is_font(d->c.ref) && !present(e, l, d->c.ref_who, d->c.ref_name, d->c.ref_pt); hop++) {
    const DConstr *c = &d->c, *u = NULL;
    for (int i = 0; i < l->n_con; i++) { const DConstr *q = &l->con[i]->c; if (q->who && q->name == c->ref_name && q->type == c->ref && q->op <= 1 && (q->has_ref || q->val)) { u = q; break; } }
    if (!u) break;
    DNode *n = g_new(DNode, 1);
    *n = *d;
    n->c.has_ref = u->has_ref;
    n->c.ref_who = u->ref_who; n->c.ref_name = u->ref_name; n->c.ref_pt = u->ref_pt; n->c.ref = u->ref;
    n->c.fact = c->fact * u->fact;
    n->c.val = u->has_ref ? 0 : u->val * c->fact;
    g_ptr_array_add(e->made, n);
    d = n;
  }
  return d;
}

static void instances(E *e) {
  GPtrArray *tg = g_ptr_array_new();
  e->inst = g_array_new(FALSE, TRUE, sizeof(Inst));
  for (guint i = 0; i < e->ln->len; i++) {
    LN *l = e->ln->pdata[i];
    for (int k = 0; k < l->n_con; k++) {
      const DNode *dn = via_absent(e, l, k);
      const DConstr *c = &dn->c;
      Inst in = {dn, l, NULL, tg->len, 0};
      if (c->has_ref) {
        if (c->ref_who == 0) in.ref = l;
        else if (c->ref_who == 1) { for (int q = 0; q < l->n_ch && !in.ref; q++) if (wants(e, l->ch[q], c->ref_name, c->ref_pt)) in.ref = l->ch[q]; }
        else for (int q = l->i + 1; q < l->end && !in.ref; q++) if (wants(e, e->ln->pdata[q], c->ref_name, c->ref_pt)) in.ref = e->ln->pdata[q];
        if (!in.ref) continue;
      }
      if (tg->len > 4000000) break;
      if (c->who == 0) g_ptr_array_add(tg, l);
      else if (c->who == 1) { for (int q = 0; q < l->n_ch; q++) if (wants(e, l->ch[q], c->name, c->pt)) g_ptr_array_add(tg, l->ch[q]); }
      else for (int q = l->i + 1; q < l->end; q++) if (wants(e, e->ln->pdata[q], c->name, c->pt)) g_ptr_array_add(tg, e->ln->pdata[q]);
      in.n = tg->len - in.first;
      if (in.n) g_array_append_val(e->inst, in);
    }
  }
  e->n_targets = tg->len;
  e->targets = (LN **)g_ptr_array_free(tg, FALSE);
}

static gboolean is_marg(CType t) { return t >= C_ML && t <= C_MB; }
static gboolean is_num(CType t) { return t == C_ALIGN || t == C_RATIO; }
static gboolean is_x(CType t) { return t == C_W || t == C_L || t == C_R || t == C_CX || t == C_WO || t == C_LO || t == C_RO || t == C_CXO; }
static gboolean is_y(CType t) { return t == C_H || t == C_T || t == C_B || t == C_CY || t == C_HO || t == C_TO || t == C_BO || t == C_CYO; }

static int find(E *e, int i) {
  while (e->uf[i] != i) i = e->uf[i] = e->uf[e->uf[i]];
  return i;
}

static double font_of(E *e, const LN *l, gboolean sec) { return e->font[find(e, l->i * 2 + sec)]; }

static double scale_of(const LN *t, const LN *ref, CType ty) {
  const LN *a = t->parent, *b = ref ? ref->parent : NULL, *in = t;
  while (a && b != a) { if (b && b->i > a->i) b = b->parent; else { in = a; a = a->parent; } }
  double tx = t->cx, ty_ = t->cy, rx = a ? in->cx : 1, ry = a ? in->cy : 1;
  double sx = rx > 0 ? tx / rx : 1, sy = ry > 0 ? ty_ / ry : 1;
  return is_x(ty) ? sx : is_y(ty) ? sy : MIN(sx, sy);
}

static void inherit(LN *l) {
  if (!l->parent) return;
  static const CType d[2] = {C_W, C_H};
  for (int k = 0; k < 2; k++) if (!(l->pass & (G_GUINT64_CONSTANT(1) << d[k]))) l->v[d[k]] = l->parent->v[d[k]];
}

static double val_of(const LN *l, CType t) {
#define GOT(q) (l->pass & (G_GUINT64_CONSTANT(1) << (q)))
  if (GOT(t)) return l->v[t];
  double w = l->v[C_W], h = l->v[C_H];
  if (t == C_L || t == C_R || t == C_CX) {
    double a = GOT(C_L) ? l->v[C_L] : GOT(C_CX) ? l->v[C_CX] - w / 2 : GOT(C_R) ? l->v[C_R] - w : 0;
    return t == C_L ? a : t == C_R ? a + w : a + w / 2;
  }
  if (t == C_T || t == C_B || t == C_CY) {
    double a = GOT(C_T) ? l->v[C_T] : GOT(C_CY) ? l->v[C_CY] - h / 2 : GOT(C_B) ? l->v[C_B] - h : 0;
    return t == C_T ? a : t == C_B ? a + h : a + h / 2;
  }
#undef GOT
  return l->v[t];
}

static void apply(E *e, const Inst *in, LN *t) {
  const DConstr *c = &in->c->c;
  guint64 bit = G_GUINT64_CONSTANT(1) << c->type;
  if (is_font(c->type) || c->type == C_NONE || (t == in->own && !t->parent && (c->type == C_W || c->type == C_H))) return;
  double v;
  if (c->has_ref) {
    v = is_font(c->ref) ? font_of(e, in->ref, c->ref == C_SECF) : val_of(in->ref, c->ref);
    double own = 1;
    if (c->op >= 2 && c->ref == C_W && in->ref->aw > v) { v = in->ref->aw; own = 0; }
    if (c->op >= 2 && c->ref == C_H && in->ref->ah > v) { v = in->ref->ah; own = 0; }
    v *= c->fact;
    if (is_font(c->ref) && !is_marg(c->type)) v *= MM;
    if (!is_font(c->ref) && !is_num(c->type) && !is_marg(c->type) && own) v *= scale_of(t, in->ref, c->type >= C_USER ? c->ref : c->type);
  } else {
    v = c->val;
    if (t == in->own && (t->pass & bit) && (c->type == C_W || c->type == C_H)) return;
    if (c->type >= C_USER && !c->val) return;
    if (!is_marg(c->type) && !is_num(c->type) && c->type < C_USER) v *= MM * scale_of(t, NULL, c->type);
    if (c->op == 1 && !c->val) {
      if (t->n_ch && (c->type == C_W || c->type == C_H) && t != in->own && !(t->pass & bit)) { t->v[c->type] = 0; t->pass |= bit; }
      return;
    }
  }
  if (!isfinite(v)) return;
  if (c->type == C_W && t->wmul > 1) v *= t->wmul;
  if (c->op == 1 && in->ref == t && ((c->type == C_W && c->ref == C_H) || (c->type == C_H && c->ref == C_W))) {
    t->tie = c->type == C_W ? c->fact : c->fact ? 1 / c->fact : 0;
    const LN *q = t->parent && alg(t->parent) == ALG_COMP ? t->parent : NULL;
    if (q && t->tie > 0 && c->type == C_H && q->v[C_H] > 0 && v > q->v[C_H]) { v = q->v[C_H]; t->v[C_W] = v * t->tie; }
    if (q && t->tie > 0 && c->type == C_W && q->v[C_W] > 0 && v > q->v[C_W]) { v = q->v[C_W]; t->v[C_H] = v / t->tie; }
  }
  if (c->op >= 2) {
    if (!(t->pass & bit) && (c->type == C_W || c->type == C_H)) inherit(t);
    else if (!(t->pass & bit)) { t->pass |= bit; t->v[c->type] = v; return; }
    v = c->op == 2 ? MIN(v, t->v[c->type]) : MAX(v, t->v[c->type]);
    if (t->tie > 0 && v != t->v[c->type]) {
      if (c->type == C_W) t->v[C_H] = v / t->tie; else if (c->type == C_H) t->v[C_W] = v * t->tie;
    }
  }
  else {
    t->firm |= bit;
    if (c->type == C_H) { t->hfont = is_font(c->ref) && c->has_ref ? c->fact * MM * scale_of(t, in->ref, C_H) * t->csy : 0; t->hfrom = in->ref ? in->ref->i * 2 + (c->ref == C_SECF) : 0; }
    if (c->type == C_W || c->type == C_H) t->who[c->type == C_H] = in->own;
  }
  if (is_marg(c->type) && c->op <= 1) {
    if (c->has_ref && !is_font(c->ref) && !is_marg(c->ref)) v /= MM;
    const LN *q = c->has_ref && is_marg(c->ref) ? in->ref : NULL;
    t->marg[c->type - C_ML] = q ? q->marg[c->ref - C_ML] : c;
    t->marg_ref[c->type - C_ML] = q ? q->marg_ref[c->ref - C_ML] : in->ref ? in->ref->i * 2 + (c->ref == C_SECF) : 0;
  }
  if (c->type == C_T) { t->under = c->has_ref && c->ref == C_H && c->op <= 1 && in->ref != t ? in->ref : NULL; t->under_k = c->fact; }
  t->v[c->type] = v;
  t->pass |= bit;
}

static void eval(E *e) {
  for (guint i = 0; i < e->ln->len; i++) {
    LN *l = e->ln->pdata[i];
    const LN *q = l->parent;
    l->cx = q ? q->cx * (q->only_x && q->only_x != l->def->name ? 1 : q->sx) : 1;
    l->cy = q ? q->cy * (q->only_y && q->only_y != l->def->name ? 1 : q->sy) : 1;
  }
  for (int p = 0; p < 2; p++) {
    guint k = 0;
    for (guint i = 0; i < e->ln->len; i++) { LN *l = e->ln->pdata[i]; l->pass = l->firm = 0; memset(l->marg, 0, sizeof l->marg); l->tie = 0; l->under = NULL; l->who[0] = l->who[1] = NULL; }
    for (guint i = 0; i < e->ln->len; i++) {
      LN *l = e->ln->pdata[i];
      if (!l->parent) { l->v[C_W] = e->W; l->v[C_H] = e->H; }
      else inherit(l);
      double ar = alg(l) == ALG_COMP ? par_num(l, "ar", 0) : 0;
      if (ar > 0 && ar < 1e4) {
        double w = l->v[C_W], h = l->v[C_H];
        if (h <= 0 || (w > 0 && w / ar <= h)) h = w / ar; else w = h * ar;
        l->v[C_W] = w;
        l->v[C_H] = h;
      }
      for (; k < e->inst->len; k++) {
        const Inst *in = &g_array_index(e->inst, Inst, k);
        if (in->own != l) break;
        for (int q = 0; q < in->n; q++) apply(e, in, e->targets[in->first + q]);
      }
      l->set = l->pass;
    }
  }
}

#define FIRM(l, t) ((l)->firm & (G_GUINT64_CONSTANT(1) << (t)))
#define HAS(l, t) ((l)->pass & (G_GUINT64_CONSTANT(1) << (t)))

static gboolean grows(const LN *l, CType t) {
  for (int i = 0; i < l->n_rule; i++) if (l->rule[i]->r.who == 0 && l->rule[i]->r.type == t && isinf(l->rule[i]->r.val)) return TRUE;
  return FALSE;
}

static void forget_content(LN *l) { l->aw = l->ah = 0; for (int i = 0; i < l->n_ch; i++) forget_content(l->ch[i]); }

static gboolean rescale(LN *l, double ratio, gboolean x, gboolean y, int way) {
  if (l->by[way].stuck || ratio <= 0) { if (ratio > 1.002) l->over = MAX(l->over, ratio); return FALSE; }
  if (l->wait) return FALSE;
  double f = 1 / ratio, *s = x ? &l->sx : &l->sy;
  if (f > 0.9995 && (*s >= 1 || f < 1.0005)) return FALSE;
  if (*s < 1 && l->by[way].best > 0 && f < 1 && ratio > l->by[way].best * 0.999) {
    l->by[way].stuck = TRUE;
    l->by[way].best = 0;
    if (x) l->sx = 1;
    if (y) l->sy = 1;
    forget_content(l);
    return TRUE;
  }
  l->by[way].best = f < 1 ? ratio : 0;
  double n = MIN(1, *s * f);
  if (n < 1e-4) return FALSE;
  if (x) l->sx = n;
  if (y) l->sy = n;
  forget_content(l);
  return TRUE;
}

static gboolean arrange(E *e, LN *l);

static gboolean skip(const LN *c) { return alg(c) == ALG_CONN; }

static void size_self(E *e, LN *l) {
  l->w = l->v[C_W] * l->csx;
  l->h = l->v[C_H] * l->csy;
  if (l->grow > 0 && l->grow > l->h) l->h = l->grow;
}

static double frac(const char *s) { return !strcmp(s, "l") || !strcmp(s, "t") ? 0 : !strcmp(s, "r") || !strcmp(s, "b") ? 1 : 0.5; }

static void bounds(const LN *l, double b[4], gboolean conns) {
  gboolean any = FALSE;
  for (int i = 0; i < l->n_ch; i++) {
    const LN *c = l->ch[i];
    if (!conns && skip(c)) continue;
    double q[4] = {MIN(c->x, c->x + c->w), MIN(c->y, c->y + c->h), MAX(c->x, c->x + c->w), MAX(c->y, c->y + c->h)};
    if (!any) memcpy(b, q, sizeof q);
    else { b[0] = MIN(b[0], q[0]); b[1] = MIN(b[1], q[1]); b[2] = MAX(b[2], q[2]); b[3] = MAX(b[3], q[3]); }
    any = TRUE;
  }
  if (!any) memset(b, 0, 4 * sizeof *b);
}

static void shift(LN *l, double dx, double dy) { for (int i = 0; i < l->n_ch; i++) { l->ch[i]->x += dx; l->ch[i]->y += dy; } }

static gboolean sized_above(const LN *l) {
  const LN *o = l->parent ? l->who[0] : NULL;
  if (!o || o == l->parent || alg(o) != ALG_LIN) return FALSE;
  for (int i = 0; i < l->n_ch; i++) if (l->ch[i]->who[0] == o && !skip(l->ch[i])) return TRUE;
  return FALSE;
}

static gboolean lin(E *e, LN *l) {
  const char *dir = par(l, "linDir", "fromL");
  gboolean hor = !strcmp(dir, "fromL") || !strcmp(dir, "fromR"), rev = !strcmp(dir, "fromR") || !strcmp(dir, "fromB"), again = FALSE;
  double W = l->w, H = l->h, sum = 0, cross = 0, must = 0;
  gboolean free_m = l->parent && grows(l, hor ? C_W : C_H), free_c = l->parent && grows(l, hor ? C_H : C_W);
  for (int i = 0; i < l->n_ch; i++) {
    LN *c = l->ch[i];
    sum += hor ? c->w : c->h;
    if (skip(c) || (alg(c) == ALG_SP && !FIRM(c, hor ? C_H : C_W))) continue;
    cross = MAX(cross, hor ? c->h : c->w);
    if (!grows(c, hor ? C_H : C_W)) must = MAX(must, hor ? c->h / MAX(c->csy, 0.01) : c->w / MAX(c->csx, 0.01));
  }
  double room = hor ? W : H, side = hor ? H : W;
  l->cw = hor ? sum : cross;
  l->chh = hor ? cross : sum;
  gboolean above = sized_above(l);
  double rm = !free_m && room > 0 && !(above && hor) ? sum / room : 0, rc = !free_c && side > 0 && !(above && !hor) ? must / side : 0;
  if (l->by[1].stuck && !l->by[2].stuck && rc > 0) again = rescale(l, MAX(rm, rc), hor, !hor, 2);
  else {
    again = rescale(l, rm, hor, !hor, 0);
    if (!again) again = rescale(l, rc, !hor, hor, 1);
  }
  if (free_m || room <= 0) { room = l->parent && free_m ? MAX(sum, 0) : sum; }
  if (l->parent || side <= 0) side = MAX(side, cross);
  if (l->parent && free_c && !(l->pass & (G_GUINT64_CONSTANT(1) << (hor ? C_H : C_W)))) side = cross;
  if (l->parent && alg(l->parent) == ALG_LIN) {
    if (!FIRM(l, C_W) && (hor ? sum : cross) > 0) { if (hor) room = MIN(room, sum); else side = MIN(side, cross); }
    if (!FIRM(l, C_H) && (hor ? cross : sum) > 0) { if (hor) side = MIN(side, cross); else room = MIN(room, sum); }
  }
  if (above && hor) room = sum;
  if (above && !hor) side = cross;
  double at = (room - sum) * frac(hor ? par(l, "horzAlign", "ctr") : par(l, "vertAlign", "mid"));
  double ca = (side - cross) * frac(hor ? par(l, "vertAlign", "mid") : par(l, "horzAlign", "ctr")), na = frac(hor ? par(l, "nodeVertAlign", "mid") : par(l, "nodeHorzAlign", "ctr"));
  for (int k = 0; k < l->n_ch; k++) {
    LN *c = l->ch[rev ? l->n_ch - 1 - k : k];
    double m = hor ? c->w : c->h, q = hor ? c->h : c->w, o = ca + (cross - q) * na, p = m < 0 ? at + m : at;
    c->x = hor ? p : o;
    c->y = hor ? o : p;
    if (m < 0) { if (hor) c->w = -m; else c->h = -m; }
    at += m;
  }
  l->w = hor ? room : side;
  l->h = hor ? side : room;
  if (above) l->w = hor ? sum : cross;
  if (grows(l, C_W) && fabs(l->aw - l->w) > 0.05) { l->aw = l->w; again = TRUE; }
  if (grows(l, C_H) && fabs(l->ah - l->h) > 0.05) { l->ah = l->h; again = TRUE; }
  return again;
}

static gboolean snake(E *e, LN *l) {
  gboolean col = par_is(l, "flowDir", "col"), revdir = par_is(l, "contDir", "revDir");
  const char *gr = par(l, "grDir", "tL");
  int n = 0;
  LN **it = g_new(LN *, l->n_ch + 1), **gap = g_new0(LN *, l->n_ch + 1);
  for (int i = 0; i < l->n_ch; i++) {
    LN *c = l->ch[i];
    if (alg(c) == ALG_CONN || (alg(c) == ALG_SP && e->m->p[c->cur].type == SM_SIB && n)) gap[n - 1] = c;
    else it[n++] = c;
  }
  double W = col ? l->h : l->w, H = col ? l->w : l->h, best = -1, sp = l->v[C_SP], bw = 0, bh = 0;
  int cols = 1, fix = !strcmp(par(l, "bkpt", "endCnv"), "fixed") ? (int)par_num(l, "bkPtFixedVal", 2) : 0;
#define MAIN(c) (col ? (c)->h : (c)->w)
#define CROSS(c) (col ? (c)->w : (c)->h)
#define GAP(i) (gap[i] ? alg(gap[i]) == ALG_CONN ? gap[i]->v[col ? C_H : C_W] : MAIN(gap[i]) : 0)
  int lim = MIN(n, 400);
  for (int c = fix > 0 ? MIN(fix, MAX(n, 1)) : 1; c <= lim; c++) {
    double w = 0, h = 0;
    for (int r = 0; r < n; r += c) {
      double rw = 0, rh = 0;
      for (int k = r; k < MIN(n, r + c); k++) { rw += MAIN(it[k]) + (k + 1 < MIN(n, r + c) ? GAP(k) : 0); rh = MAX(rh, CROSS(it[k])); }
      w = MAX(w, rw);
      h += rh + (r ? sp : 0);
    }
    double f = MIN(w > 0 ? W / w : 1e9, h > 0 ? H / h : 1e9);
    if (f > best * 0.9999) { best = MAX(f, best); cols = c; bw = w; bh = h; }
    if (fix > 0) break;
  }
  gboolean again = n && best > 0 && rescale(l, 1 / best, TRUE, TRUE, 0);
  double y = (H - bh) / 2;
  gboolean right = strchr(gr, 'R') != NULL, bottom = gr[0] == 'b', off = !par_is(l, "off", "off") && !revdir;
  for (int r = 0, row = 0; r < n; r += cols, row++) {
    int m = MIN(n, r + cols);
    double rw = 0, rh = 0;
    for (int k = r; k < m; k++) { rw += MAIN(it[k]) + (k + 1 < m ? GAP(k) : 0); rh = MAX(rh, CROSS(it[k])); }
    double x = (W - bw) / 2 + (off ? (bw - rw) / 2 : 0);
    gboolean back = revdir && row % 2;
    if (back && !off) x += bw - rw;
    for (int q = r; q < m; q++) {
      int k = back ? m - 1 - (q - r) : q;
      LN *c = it[k];
      double px = x, py = y + (rh - CROSS(c)) / 2;
      x += MAIN(c) + (q + 1 < m ? GAP(back ? k - 1 : k) : 0);
      c->x = col ? py : px;
      c->y = col ? px : py;
      if (right) c->x = l->w - c->x - c->w;
      if (bottom) c->y = l->h - c->y - c->h;
    }
    y += rh + sp;
  }
#undef MAIN
#undef CROSS
#undef GAP
  g_free(it);
  g_free(gap);
  return again;
}

static double reach(const LN *c, double dx, double dy) {
  double w = c->w / 2, h = c->h / 2;
  const char *t = c->shape ? c->shape->shape.type : NULL;
  if (t && !strcmp(t, "ellipse")) { double q = hypot(dx * h, dy * w); return q > 0 ? w * h / q : 0; }
  return MIN(fabs(dx) > 1e-9 ? w / fabs(dx) : 1e9, fabs(dy) > 1e-9 ? h / fabs(dy) : 1e9);
}

static gboolean cycle(E *e, LN *l) {
  int n = 0;
  LN **it = g_new(LN *, l->n_ch + 1), *mid = NULL;
  gboolean centre = par_is(l, "ctrShpMap", "fNode");
  double W = l->w, H = l->h, ring = 0;
  for (int i = 0; i < l->n_ch; i++) {
    LN *c = l->ch[i];
    if (alg(c) == ALG_CONN) ring = MAX(ring, c->v[C_W]);
    if (alg(c) == ALG_CONN || (alg(c) == ALG_SP && e->m->p[c->cur].type == SM_SIB)) { c->x = c->y = 0; continue; }
    if (centre && !mid) mid = c; else it[n++] = c;
  }
  double st = par_num(l, "stAng", 0) * G_PI / 180, span = CLAMP(par_num(l, "spanAng", 360), -360, 360) * G_PI / 180;
  gboolean full = fabs(fabs(span) - 2 * G_PI) < 1e-6;
  double step = n ? full ? span / n : n > 1 ? span / (n - 1) : 0 : 0, R = 0;
  gboolean along = par_is(l, "rotPath", "alongPath");
  double gap = l->set & (G_GUINT64_CONSTANT(1) << C_SIB) ? l->v[C_SIB] : 0, sp = l->v[C_SP];
  gboolean has_diam = l->set & (G_GUINT64_CONSTANT(1) << C_DIAM), diam = has_diam && fabs(l->v[C_DIAM]) > 0;
  if (n > 1 && step) {
    for (int i = 0; i < (full ? n : n - 1); i++) {
      LN *a = it[i], *b = it[(i + 1) % n];
      double t0 = st + i * step, t1 = t0 + step, dx = sin(t1) - sin(t0), dy = -cos(t1) + cos(t0), d = hypot(dx, dy);
      if (d < 1e-6) continue;
      double need = along ? (a->w + b->w) / 2 : reach(a, dx / d, dy / d) + reach(b, dx / d, dy / d);
      R = MAX(R, (need + gap) / d);
    }
  }
  if (mid) for (int i = 0; i < n; i++) {
    double t = st + i * step, dx = sin(t), dy = -cos(t);
    R = MAX(R, reach(mid, dx, dy) + sp + reach(it[i], dx, dy));
  }
  if (diam && !(mid && R > 0)) R = MAX(R, 0);
  double b[4] = {1e9, 1e9, -1e9, -1e9};
  for (int i = 0; i < n; i++) {
    LN *c = it[i];
    double t = st + i * step;
    c->x = R * sin(t) - c->w / 2;
    c->y = -R * cos(t) - c->h / 2;
    c->rot = along ? t * 180 / G_PI : 0;
    double q = along ? hypot(c->w, c->h) / 2 : 0, w = along ? MIN(q, fabs(cos(t)) * c->w / 2 + fabs(sin(t)) * c->h / 2) : c->w / 2, h = along ? fabs(sin(t)) * c->w / 2 + fabs(cos(t)) * c->h / 2 : c->h / 2,
           mx = R * sin(t), my = -R * cos(t);
    b[0] = MIN(b[0], mx - w); b[1] = MIN(b[1], my - h); b[2] = MAX(b[2], mx + w); b[3] = MAX(b[3], my + h);
  }
  if (mid) {
    mid->x = -mid->w / 2;
    mid->y = -mid->h / 2;
    b[0] = MIN(b[0], mid->x); b[1] = MIN(b[1], mid->y); b[2] = MAX(b[2], mid->x + mid->w); b[3] = MAX(b[3], mid->y + mid->h);
  }
  gboolean again = FALSE;
  if (n || mid) {
    l->cw = b[2] - b[0];
    l->chh = b[3] - b[1];
    again = rescale(l, MAX(l->cw / MAX(W, 1), l->chh / MAX(H, 1)), TRUE, TRUE, 0);
    double dx = W / 2 - (b[0] + b[2]) / 2, dy = H / 2 - (b[1] + b[3]) / 2;
    for (int i = 0; i < n; i++) { it[i]->x += dx; it[i]->y += dy; }
    if (mid) { mid->x += dx; mid->y += dy; }
    l->ax = dx;
    l->ay = dy;
  }
  g_free(it);
  return again;
}

static void hier_child(LN *l) {
  gboolean two = par(l, "secLinDir", NULL) != NULL, vert = par_is(l, "linDir", "fromT") || par_is(l, "linDir", "fromB"), rev = par_is(l, "linDir", "fromR") || par_is(l, "linDir", "fromB");
  double gap = l->v[C_SIB], sec = l->v[C_SEC], at = 0, hi = 0, first = 0, last = 0;
  int n = 0;
  LN **it = g_new(LN *, l->n_ch + 1);
  for (int i = 0; i < l->n_ch; i++) if (!skip(l->ch[i])) it[n++] = l->ch[i];
  if (rev && !two) for (int i = 0; i < n / 2; i++) { LN *t = it[i]; it[i] = it[n - 1 - i]; it[n - 1 - i] = t; }
  l->w = l->h = l->ax = l->ay = 0;
  if (two) {
    double lw = 0;
    for (int i = 0; i < n; i += 2) lw = MAX(lw, it[i]->w);
    double y = 0, w = 0;
    for (int i = 0; i < n; i += 2) {
      LN *a = it[i], *b = i + 1 < n ? it[i + 1] : NULL;
      if (rev && b) { LN *t = a; a = b; b = t; }
      a->x = lw - a->w;
      a->y = y;
      if (b) { b->x = lw + gap; b->y = y; }
      w = MAX(w, b ? b->x + b->w : lw + gap / 2);
      y += MAX(a->h, b ? b->h : 0) + sec;
    }
    l->w = n ? w : 0;
    l->h = n ? y - sec : 0;
    l->ax = lw + gap / 2;
  } else {
    double f = frac(par(l, "chAlign", vert ? "l" : "t"));
    for (int i = 0; i < n; i++) hi = MAX(hi, vert ? it[i]->w : it[i]->h);
    for (int i = 0; i < n; i++) {
      LN *c = it[i];
      if (vert) { c->y = at; c->x = (hi - c->w) * f; at += c->h + gap; }
      else { c->x = at; c->y = (hi - c->h) * f; at += c->w + gap; }
      double m = vert ? c->y + c->ay : c->x + c->ax;
      if (!i) first = m;
      last = m;
    }
    if (n) at -= gap;
    l->w = vert ? hi : at;
    l->h = vert ? at : hi;
    if (vert) l->ay = (first + last) / 2; else l->ax = (first + last) / 2;
  }
  g_free(it);
}

static gboolean hier_top(E *e, LN *l) {
  double W = l->v[C_W], H = l->v[C_H];
  hier_child(l);
  gboolean again = rescale(l, MAX(l->w / MAX(W, 1), l->h / MAX(H, 1)), TRUE, TRUE, 0);
  shift(l, (W - l->w) / 2, (H - l->h) / 2);
  l->w = W;
  l->h = H;
  return again;
}

static void hier_root(E *e, LN *l) {
  LN *r = NULL, *kids = NULL, *as = NULL;
  for (int i = 0; i < l->n_ch; i++) {
    LN *c = l->ch[i];
    if (skip(c)) continue;
    if (alg(c) != ALG_CHILD) { if (!r) r = c; continue; }
    gboolean asst = FALSE;
    for (int k = 0; k < c->n_ch; k++) if (e->m->p[c->ch[k]->cur].type == SM_ASST && alg(c->ch[k]) == ALG_ROOT) asst = TRUE;
    if (c->n_ch && asst && !as) as = c;
    else if (c->n_ch && !kids) kids = c;
    else { c->x = c->y = 0; }
  }
  if (!r) { l->w = l->h = 0; return; }
  const char *al = par(l, "hierAlign", "tCtrCh");
  double sp = l->v[C_SP], off = l->v[C_ALIGN] * r->w;
  gboolean side = al[0] == 'l' || al[0] == 'r';
  r->x = r->y = 0;
  if (side) {
    double x = r->w + sp;
    if (as) { as->x = x; as->y = 0; }
    if (kids) { kids->x = x; kids->y = as ? as->h + sp : 0; }
    LN *k = kids ? kids : as;
    if (k) r->y = k->y + (g_str_has_suffix(al, "CtrCh") ? k->ay - r->h / 2 : al[1] == 'B' ? k->h - r->h : 0);
  } else {
    double y = r->h + sp, mid = r->w / 2;
    if (as) { as->y = y; as->x = mid - as->ax; y += as->h + sp; }
    if (kids) {
      kids->y = y;
      kids->x = !strcmp(al, "tL") ? (off > 0 ? off : 0) : !strcmp(al, "tR") ? r->w - (off > 0 ? off : 0) - kids->w : mid - kids->ax;
    }
  }
  double b[4];
  LN *all[3] = {r, as, kids};
  b[0] = r->x; b[1] = r->y; b[2] = r->x + r->w; b[3] = r->y + r->h;
  for (int i = 1; i < 3; i++) if (all[i]) { b[0] = MIN(b[0], all[i]->x); b[1] = MIN(b[1], all[i]->y); b[2] = MAX(b[2], all[i]->x + all[i]->w); b[3] = MAX(b[3], all[i]->y + all[i]->h); }
  for (int i = 0; i < 3; i++) if (all[i]) { all[i]->x -= b[0]; all[i]->y -= b[1]; }
  l->w = b[2] - b[0];
  l->h = b[3] - b[1];
  if (al[0] == 'r') for (int i = 0; i < 3; i++) if (all[i]) all[i]->x = l->w - all[i]->x - all[i]->w;
  l->ax = r->x + r->w / 2;
  l->ay = r->y + r->h / 2;
}

static LN *child(const LN *l, const char *name) {
  for (int i = 0; name && i < l->n_ch; i++) if (l->ch[i]->def->name && !strcmp(l->ch[i]->def->name, name)) return l->ch[i];
  return NULL;
}

static void pyramid(E *e, LN *l) {
  int n = l->n_ch;
  if (!n) return;
  gboolean point_up = par_is(l, "linDir", "fromB"), left = par_is(l, "pyraAcctPos", "bef");
  double ratio = CLAMP(l->v[C_RATIO], 0, 0.9), pw = l->w * (1 - ratio) , aw = l->w - pw, sum = 0, at = 0, x0 = left ? aw : 0;
  const char *lv = par(l, "pyraLvlNode", "level"), *bk = par(l, "pyraAcctBkgdNode", "acctBkgd"), *at_ = par(l, "pyraAcctTxNode", "acctTx");
  if (ratio > 0) { pw = l->w / (1 + ratio) ; aw = l->w - pw; x0 = left ? aw : 0; }
  for (int i = 0; i < n; i++) sum += l->ch[i]->csy > 0 ? l->ch[i]->csy : 1;
  for (int i = 0; i < n; i++) {
    LN *c = l->ch[i], *q = child(c, lv), *b = child(c, bk), *t = child(c, at_);
    double h = l->h / sum, a = at / l->h, z = (at + h) / l->h, top = pw * (point_up ? a : 1 - a), bot = pw * (point_up ? z : 1 - z), big = MAX(top, bot);
    c->y = at;
    c->x = 0;
    c->w = l->w;
    c->h = h;
    at += h;
    if (q) {
      double in = fabs(bot - top) / 2, ss = MIN(big, h);
      q->x = x0 + (pw - big) / 2;
      q->y = 0;
      q->w = big;
      q->h = h;
      for (int k = 0; k < 8; k++) q->adj[k] = NAN;
      if (ss > 0) q->adj[0] = in / ss * 100000;
      q->rot = point_up ? 0 : 180;
      if (child(c, "levelTx")) {
        LN *x = child(c, "levelTx");
        double f = i == (point_up ? 0 : n - 1) ? 1 : 0.65;
        x->w = big * f;
        x->h = h;
        x->x = q->x + (big - x->w) / 2;
        x->y = 0;
      }
    }
    LN *ac[2] = {b, t};
    for (int k = 0; k < 2; k++) if (ac[k]) {
      double slant = (bot - top) / 2, ss;
      double in = MIN(top, bot) / 2;
      ac[k]->w = pw / 2 - in + aw;
      ac[k]->h = h;
      ac[k]->y = 0;
      ac[k]->x = left ? 0 : x0 + pw / 2 + in;
      ss = MIN(ac[k]->w, h);
      for (int j = 0; j < 8; j++) ac[k]->adj[j] = NAN;
      ac[k]->adj[0] = left ? 0 : ss > 0 ? fabs(slant) / ss * 100000 : 0;
      ac[k]->adj[1] = left ? ss > 0 ? fabs(slant) / ss * 100000 : 0 : 0;
      ac[k]->flip_v = point_up;
      if (k == 1) {
        ac[k]->w -= fabs(slant);
        if (!left) ac[k]->x += fabs(slant);
        ac[k]->adj[0] = ac[k]->adj[1] = 0;
      }
    }
  }
}

static void composite(E *e, LN *l) {
  for (int i = 0; i < l->n_ch; i++) {
    LN *c = l->ch[i];
    double w = c->w, h = c->h;
    if (c->under && c->under->parent == l && c->under->csy == 1) c->v[C_T] = c->under_k * c->under->h;
#define OFF(q) (HAS(c, q) ? c->v[q] : 0)
    if (HAS(c, C_L) && HAS(c, C_R) && !FIRM(c, C_W)) c->w = w = (c->v[C_R] + OFF(C_RO) - c->v[C_L]) * c->csx;
    if (HAS(c, C_T) && HAS(c, C_B) && !FIRM(c, C_H)) c->h = h = (c->v[C_B] + OFF(C_BO) - c->v[C_T]) * c->csy;
    if (FIRM(c, C_W)) c->w = w += OFF(C_WO) * c->csx;
    if (FIRM(c, C_H)) c->h = h += OFF(C_HO) * c->csy;
#undef OFF
    c->x = HAS(c, C_CX) ? c->v[C_CX] - w / 2 : HAS(c, C_L) ? c->v[C_L] : HAS(c, C_R) ? c->v[C_R] - w : 0;
    c->y = HAS(c, C_CY) ? c->v[C_CY] - h / 2 : HAS(c, C_T) ? c->v[C_T] : HAS(c, C_B) ? c->v[C_B] - h : 0;
    if (w < 0) { c->x += w; c->w = -w; }
    if (h < 0) { c->y += h; c->h = -h; }
    c->x += c->v[C_CXO] * !!HAS(c, C_CXO) + c->v[C_LO] * !!HAS(c, C_LO);
    c->y += c->v[C_CYO] * !!HAS(c, C_CYO) + c->v[C_TO] * !!HAS(c, C_TO);
    if (HAS(c, C_R) && !HAS(c, C_L) && !HAS(c, C_CX)) c->x += c->v[C_RO] * !!HAS(c, C_RO);
    if (HAS(c, C_B) && !HAS(c, C_T) && !HAS(c, C_CY)) c->y += c->v[C_BO] * !!HAS(c, C_BO);
  }
  double b[4];
  bounds(l, b, TRUE);
  l->cw = b[2] - b[0];
  l->chh = b[3] - b[1];
  if (!l->n_ch) return;
  gboolean gw = l->parent && (grows(l, C_W) || l->w <= 0), gh = l->parent && (grows(l, C_H) || l->h <= 0);
  for (int i = 0; i < l->n_ch && l->parent; i++) { LN *c = l->ch[i]; if (c->csy > 1 && c->h > l->h) l->h = c->h; if (c->csx > 1 && c->w > l->w) l->w = c->w; }
  if (gw) { l->w = MAX(b[2], 0); }
  if (gh) { l->h = MAX(b[3], 0); }
  if (l->parent && gh && l->v[C_H] > 0 && b[3] < l->v[C_H]) l->h = b[3];
  const char *ha = par(l, "horzAlign", "ctr"), *va = par(l, "vertAlign", "mid");
  double dx = !strcmp(ha, "none") ? 0 : !strcmp(ha, "l") ? -b[0] : !strcmp(ha, "r") ? l->w - b[2] : (l->w - b[2] - b[0]) / 2;
  double dy = !strcmp(va, "none") ? 0 : !strcmp(va, "t") ? -b[1] : !strcmp(va, "b") ? l->h - b[3] : (l->h - b[3] - b[1]) / 2;
  shift(l, dx, dy);
}

static gboolean arrange(E *e, LN *l) {
  gboolean again = FALSE;
  l->over = 0;
  for (int i = 0; i < l->n_ch; i++) again |= arrange(e, l->ch[i]);
  l->wait = again;
  size_self(e, l);
  l->cw = l->w;
  l->chh = l->h;
  l->ax = l->w / 2;
  l->ay = l->h / 2;
  switch (alg(l)) {
    case ALG_LIN: again |= lin(e, l); break;
    case ALG_SNAKE: again |= snake(e, l); break;
    case ALG_CYCLE: again |= cycle(e, l); break;
    case ALG_CHILD: if (!l->parent || alg(l->parent) != ALG_ROOT) again |= hier_top(e, l); else hier_child(l); break;
    case ALG_ROOT: hier_root(e, l); break;
    case ALG_PYRA: pyramid(e, l); break;
    case ALG_COMP: if (!(l->parent && alg(l->parent) == ALG_PYRA)) composite(e, l); break;
    default: for (int i = 0; i < l->n_ch; i++) l->ch[i]->x = l->ch[i]->y = 0; break;
  }
  return again;
}

static void connect_all(E *e);

static void place(E *e) {
  for (int k = 0; k < 24; k++) {
    eval(e);
    for (guint i = 0; i < e->ln->len; i++) ((LN *)e->ln->pdata[i])->rot = 0;
    if (!arrange(e, e->ln->pdata[0])) break;
  }
  LN *root = e->ln->pdata[0];
  root->x = (e->W - root->w) / 2;
  root->y = (e->H - root->h) / 2;
  for (guint i = 1; i < e->ln->len; i++) {
    LN *l = e->ln->pdata[i];
    l->x += l->parent->x;
    l->y += l->parent->y;
  }
  for (guint i = 1; i < e->ln->len; i++) {
    LN *l = e->ln->pdata[i];
    if (!l->clx && !l->cly) continue;
    double gx = l->w, gy = l->h;
    Alg pa = alg(l->parent);
    if (pa == ALG_LIN || pa == ALG_SNAKE) for (int k = 0; k < l->parent->n_ch; k++) {
      LN *c = l->parent->ch[k];
      if (alg(c) != ALG_SP || c->shape->shape.type || e->m->p[c->cur].type != SM_SIB) continue;
      const char *dir = par(l->parent, "linDir", "fromL");
      if (pa == ALG_SNAKE || strchr("LR", dir[4])) gx = MAX(c->w, 0.01); else gy = MAX(c->h, 0.01);
      break;
    }
    double dx = l->clx * gx, dy = l->cly * gy;
    if (l->w <= e->W) dx = CLAMP(l->x + dx, MIN(0, l->x), MAX(e->W - l->w, l->x)) - l->x;
    if (l->h <= e->H) dy = CLAMP(l->y + dy, MIN(0, l->y), MAX(e->H - l->h, l->y)) - l->y;
    for (int k = l->i; k < l->end; k++) { LN *c = e->ln->pdata[k]; c->x += dx; c->y += dy; }
    for (int k = 0; k < l->parent->n_ch; k++) {
      LN *c = l->parent->ch[k];
      if (c != l && c->def->move_with && l->def->name && c->def->move_with == l->def->name) { c->x += dx; c->y += dy; }
    }
  }
  connect_all(e);
}

static const char *geo(E *e, const LN *l) { return l->geo ? l->geo : l->shape ? l->shape->shape.type : NULL; }

static LN *solid(LN *l, int depth) {
  if (!l || depth > 8) return NULL;
  if (l->shape && l->shape->shape.type && alg(l) != ALG_CONN) return l;
  if (alg(l) == ALG_TX || alg(l) == ALG_SP) return l->w > 0 || l->h > 0 ? l : NULL;
  for (int i = 0; i < l->n_ch; i++) { LN *r = solid(l->ch[i], depth + 1); if (r) return r; }
  return NULL;
}

static LN *named(E *e, const char *name, int cur, const LN *near) {
  if (!name) return NULL;
  const LN *top = near;
  for (; top; top = top->parent) {
    for (int i = top->i + 1; i < top->end; i++) {
      LN *l = e->ln->pdata[i];
      if (l->def->name && (cur < 0 || l->cur == cur) && !strcmp(l->def->name, name)) return l;
      if (e->steps++ > 20000000) return NULL;
    }
  }
  return NULL;
}

static LN *next_item(const LN *c, int dir) {
  const LN *p = c->parent;
  int k = 0;
  while (k < p->n_ch && p->ch[k] != c) k++;
  gboolean ring = alg(p) == ALG_CYCLE, centre = par_is(p, "ctrShpMap", "fNode");
  for (int q = 1; q < p->n_ch; q++) {
    int i = k + dir * q;
    if (ring) i = (i % p->n_ch + p->n_ch) % p->n_ch;
    if (i < 0 || i >= p->n_ch) return NULL;
    LN *t = p->ch[i];
    if (alg(t) != ALG_CONN && !(alg(t) == ALG_SP && !t->shape) && !(centre && !i)) return t;
  }
  return NULL;
}

static void ends(E *e, LN *c, LN **a, LN **b) {
  const SmModel *m = e->m;
  const char *sn = par(c, "srcNode", NULL), *dn = par(c, "dstNode", NULL);
  int ty = m->p[c->cur].type, own = m->p[c->cur].owner;
  *a = *b = NULL;
  if (ty == SM_PAR && alg(c->parent) == ALG_CYCLE && par_is(c->parent, "ctrShpMap", "fNode")) {
    for (int i = 0; i < c->parent->n_ch && !*a; i++) if (!skip(c->parent->ch[i])) *a = c->parent->ch[i];
    *b = next_item(c, 1);
  } else if (alg(c->parent) == ALG_CHILD || (ty == SM_PAR && own >= 0)) {
    LN *root = alg(c->parent) == ALG_CHILD ? c->parent->parent : NULL;
    if (sn && own >= 0) *a = named(e, sn, m->p[own].parent, c);
    if (dn && own >= 0) *b = named(e, dn, own, c);
    if (root) {
      if (!*a && sn) for (int i = root->i + 1; i < root->end && !*a; i++) { LN *q = e->ln->pdata[i]; if (q->cur == root->cur && q->def->name && g_str_has_prefix(q->def->name, sn)) *a = q; }
      if (!*a) *a = root;
      if (!*b) for (int i = 0; i < c->parent->n_ch; i++) if (c->parent->ch[i]->cur == own && !skip(c->parent->ch[i])) *b = c->parent->ch[i];
    }
  } else {
    int n, k = own >= 0 ? sib_index(m, own, &n) : 0, to = own >= 0 && m->p[own].parent >= 0 ? m->p[m->p[own].parent].ch[(k + 1) % MAX(1, n)] : -1;
    if (sn) { *a = named(e, sn, own, c); if (!*a) *a = named(e, sn, -1, c); }
    if (dn) { *b = named(e, dn, to, c); if (!*b) *b = named(e, dn, -1, c); }
  }
  if (!*a) *a = next_item(c, -1);
  if (!*b) *b = next_item(c, 1);
  *a = solid(*a, 0);
  *b = solid(*b, 0);
}

static void site(const LN *l, const char *s, double *x, double *y) {
  double fx = strchr(s, 'L') ? 0 : strchr(s, 'R') ? 1 : 0.5, fy = s[0] == 't' ? 0 : s[0] == 'b' ? 1 : 0.5;
  *x = l->x + l->w * fx;
  *y = l->y + l->h * fy;
}

static void pick_site(const LN *l, const char *list, double ox, double oy, double *x, double *y) {
  char **w = g_strsplit(list, " ", 8);
  double best = 1e18;
  for (int i = 0; w[i]; i++) {
    double px, py;
    if (!*w[i]) continue;
    site(l, w[i], &px, &py);
    double d = fabs(px - ox) + fabs(py - oy);
    if (d < best - 1e-6) { best = d; *x = px; *y = py; }
  }
  if (best > 1e17) site(l, "ctr", x, y);
  g_strfreev(w);
}

static void box_path(LN *c, const double *p, int n) {
  double b[4] = {p[0], p[1], p[0], p[1]};
  for (int i = 1; i < n; i++) { b[0] = MIN(b[0], p[2 * i]); b[1] = MIN(b[1], p[2 * i + 1]); b[2] = MAX(b[2], p[2 * i]); b[3] = MAX(b[3], p[2 * i + 1]); }
  c->x = b[0]; c->y = b[1]; c->w = b[2] - b[0]; c->h = b[3] - b[1];
  GString *s = g_string_new(NULL);
  for (int i = 0; i < n; i++) {
    char u[2][G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(u[0], sizeof u[0], "%.3f", p[2 * i] - b[0]);
    g_ascii_formatd(u[1], sizeof u[1], "%.3f", p[2 * i + 1] - b[1]);
    g_string_append_printf(s, "%s%c %s %s", i ? " " : "", i ? 'L' : 'M', u[0], u[1]);
  }
  c->path = g_string_free(s, FALSE);
}

static void own_constraints(E *e, LN *c) {
  for (guint k = 0; k < e->inst->len; k++) {
    const Inst *in = &g_array_index(e->inst, Inst, k);
    if (in->own->i < c->i) continue;
    if (in->own->i >= c->end) break;
    for (int q = 0; q < in->n; q++) {
      LN *t = e->targets[in->first + q];
      if (in->c->c.type != C_CONND) apply(e, in, t);
    }
  }
}

static void curve(E *e, LN *c, double x0, double y0, double x1, double y1, double diam, gboolean lng, gboolean line) {
  double d = hypot(x1 - x0, y1 - y0), R = MAX(fabs(diam) / 2, d / 2 * 1.0001);
  if (d < 0.5) { c->placed = FALSE; return; }
  double hgt = sqrt(MAX(0, R * R - d * d / 4)), ux = (x1 - x0) / d, uy = (y1 - y0) / d, side = diam > 0 ? 1 : -1;
  if (!lng) hgt = -hgt;
  double mx = (x0 + x1) / 2 + side * hgt * uy, my = (y0 + y1) / 2 - side * hgt * ux;
  double a0 = atan2(y0 - my, x0 - mx), a1 = atan2(y1 - my, x1 - mx);
  if (diam < 0) { while (a1 < a0) a1 += 2 * G_PI; } else while (a1 > a0) a1 -= 2 * G_PI;
  double L = fabs(a1 - a0) * R, b = c->v[C_BEGP], z = c->v[C_ENDP], dir = a1 > a0 ? 1 : -1;
  a0 += dir * b / R;
  a1 -= dir * z / R;
  if (L - b - z < 1 || dir * (a1 - a0) <= 0) { c->placed = FALSE; return; }
  if (line) {
    double p[2 * 33];
    for (int i = 0; i <= 32; i++) { double a = a0 + (a1 - a0) * i / 32; p[2 * i] = mx + R * cos(a); p[2 * i + 1] = my + R * sin(a); }
    box_path(c, p, 33);
    return;
  }
  double stem = HAS(c, C_STEM) && c->v[C_STEM] ? fabs(c->v[C_STEM]) : MAX(2, c->v[C_H] * 0.6), hw = HAS(c, C_WARH) ? fabs(c->v[C_WARH]) : stem, hl = HAS(c, C_HARH) ? fabs(c->v[C_HARH]) : stem;
  hw = MAX(hw * 1.2, stem * 0.9);
  double ah = MIN(hl / R, fabs(a1 - a0) / 2), am = a1 - dir * ah, p[2 * 80];
  int n = 0;
#define P(a, r) G_STMT_START { p[2 * n] = mx + (r) * cos(a); p[2 * n + 1] = my + (r) * sin(a); n++; } G_STMT_END
  for (int i = 0; i <= 30; i++) P(a0 + (am - a0) * i / 30, R + stem / 2);
  P(am, R + hw);
  P(a1, R);
  P(am, MAX(0, R - hw));
  for (int i = 30; i >= 0; i--) P(a0 + (am - a0) * i / 30, MAX(0, R - stem / 2));
  P(a0, R + stem / 2);
#undef P
  box_path(c, p, n);
  c->filled_path = TRUE;
}

static void connect_one(E *e, LN *c, double dist) {
  LN *a, *b;
  ends(e, c, &a, &b);
  g_clear_pointer(&c->path, g_free);
  c->geo = NULL;
  c->placed = a && b && a != b;
  if (!c->placed) { c->w = c->h = 0; c->x = a ? a->x : 0; c->y = a ? a->y : 0; return; }
  const char *bp = par(c, "begPts", "auto"), *ep = par(c, "endPts", "auto"), *rt = par(c, "connRout", "stra");
  gboolean d1 = par_is(c, "dim", "1D");
  double ax = a->x + a->w / 2, ay = a->y + a->h / 2, bx = b->x + b->w / 2, by = b->y + b->h / 2, x0 = ax, y0 = ay, x1 = bx, y1 = by, dx = bx - ax, dy = by - ay, d = hypot(dx, dy);
  if (d < 1e-6) { c->placed = FALSE; return; }
  dx /= d; dy /= d;
  gboolean a0 = !strcmp(bp, "auto") || !strcmp(bp, "radial"), b0 = !strcmp(ep, "auto") || !strcmp(ep, "radial");
  if (a0) { double r = reach(a, dx, dy); x0 = ax + dx * r; y0 = ay + dy * r; }
  if (b0) { double r = reach(b, dx, dy); x1 = bx - dx * r; y1 = by - dy * r; }
  if (!a0) pick_site(a, bp, b0 ? x1 : bx, b0 ? y1 : by, &x0, &y0);
  if (!b0) pick_site(b, ep, x0, y0, &x1, &y1);
  c->arr[0] = par_is(c, "begSty", "arr");
  c->arr[1] = !par_is(c, "endSty", "noArr");
  gboolean curved = !strcmp(rt, "curve") || !strcmp(rt, "longCurve");
  double len = hypot(x1 - x0, y1 - y0);
  c->v[C_CONND] = len;
  if (curved && fabs(c->v[C_DIAM]) > 0 && HAS(c, C_DIAM)) {
    double R = MAX(fabs(c->v[C_DIAM]) / 2, len / 2), q = 2 * R * asin(CLAMP(len / 2 / R, 0, 1));
    c->v[C_CONND] = !strcmp(rt, "longCurve") ? 2 * G_PI * R - q : q;
  }
  if (dist > 0 && !curved && !d1) c->v[C_CONND] = dist;
  own_constraints(e, c);
  if (curved) {
    double dm = HAS(c, C_DIAM) && c->v[C_DIAM] ? c->v[C_DIAM] : -len * 1.4;
    curve(e, c, x0, y0, x1, y1, dm, !strcmp(rt, "longCurve"), d1);
    return;
  }
  if (d1) {
    double bpad = MIN(c->v[C_BEGP], len / 2), epad = MIN(c->v[C_ENDP], len / 2);
    if (!strcmp(rt, "bend") && fabs(x1 - x0) > 0.01 && fabs(y1 - y0) > 0.01) {
      gboolean va = strchr("tb", bp[0]) != NULL, vb = strchr("tb", ep[0]) != NULL;
      if (va && vb) {
        double bend = HAS(c, C_BEND) && c->v[C_BEND] > 0 ? c->v[C_BEND] : fabs(y1 - y0) / 2, s = y1 > y0 ? 1 : -1, m = par_is(c, "bendPt", "end") ? y1 - s * MIN(bend, fabs(y1 - y0)) : par_is(c, "bendPt", "beg") ? y0 + s * MIN(bend, fabs(y1 - y0)) : (y0 + y1) / 2;
        double p[8] = {x0, y0, x0, m, x1, m, x1, y1};
        box_path(c, p, 4);
      } else if (!va && !vb) {
        double m = (x0 + x1) / 2, bend = c->v[C_BEND], s = x1 > x0 ? 1 : -1;
        if (HAS(c, C_BEND) && bend > 0 && par_is(c, "bendPt", "end")) m = x1 - s * MIN(bend, fabs(x1 - x0));
        double p[8] = {x0, y0, m, y0, m, y1, x1, y1};
        box_path(c, p, 4);
      } else {
        double p[6] = {x0, y0, va ? x0 : x1, va ? y1 : y0, x1, y1};
        box_path(c, p, 3);
      }
    } else {
      double u = len > 0 ? 1 / len : 0, p[4] = {x0 + (x1 - x0) * u * bpad, y0 + (y1 - y0) * u * bpad, x1 - (x1 - x0) * u * epad, y1 - (y1 - y0) * u * epad};
      box_path(c, p, 2);
    }
    return;
  }
  double L = MAX(1, c->v[C_CONND] - c->v[C_BEGP] - c->v[C_ENDP]), th = fabs(c->v[C_H]), off = (c->v[C_BEGP] - c->v[C_ENDP]) / 2, ux = len > 0 ? (x1 - x0) / len : dx, uy = len > 0 ? (y1 - y0) / len : dy;
  if (a0 && b0) { ux = dx; uy = dy; }
  double mx = (x0 + x1) / 2 + ux * off, my = (y0 + y1) / 2 + uy * off;
  if (th <= 0) th = L;
  c->w = L * c->csx;
  c->h = th * c->csy;
  c->x = mx - c->w / 2;
  c->y = my - c->h / 2;
  c->rot = atan2(uy, ux) * 180 / G_PI;
  if (!c->shape || !c->shape->shape.type || strcmp(c->shape->shape.type, "conn")) return;
  if (c->arr[0] && c->arr[1]) c->geo = "leftRightArrow";
  else if (c->arr[0]) c->geo = "leftArrow";
  else c->geo = c->arr[1] ? "rightArrow" : "rect";
}

static void connect_all(E *e) {
  GHashTable *least = g_hash_table_new_full(NULL, NULL, NULL, g_free);
  for (int pass = 0; pass < 2; pass++)
    for (guint i = 1; i < e->ln->len; i++) {
      LN *c = e->ln->pdata[i];
      if (alg(c) != ALG_CONN) continue;
      double *m = g_hash_table_lookup(least, c->def);
      c->cx = 1;
      connect_one(e, c, pass && m && alg(c->parent) != ALG_CHILD ? *m : 0);
      if (!pass && c->placed && !c->path) {
        if (!m) { m = g_new(double, 1); *m = c->v[C_CONND]; g_hash_table_insert(least, (gpointer)c->def, m); }
        *m = MIN(*m, c->v[C_CONND]);
      }
      if (!pass) continue;
      for (int k = c->i + 1; k < c->end; k++) {
        LN *t = e->ln->pdata[k];
        double w = t->v[C_W], h = t->v[C_H];
        if (t->parent == c && (w <= 0 || w > c->w || !HAS(t, C_W))) w = c->w;
        if (t->parent == c && (h <= 0 || !HAS(t, C_H))) h = c->h;
        t->w = w; t->h = h;
        t->x = c->x + (c->w - w) / 2;
        t->y = c->y + (c->h - h) / 2;
        t->rot = c->rot;
        t->geo = c->geo;
        t->placed = c->placed;
      }
    }
  g_hash_table_unref(least);
}

static void text_area(E *e, LN *l) {
  SlShape s = {0};
  for (int i = 0; i < 8; i++) s.adj[i] = NAN;
  const char *g = geo(e, l);
  if (g && strcmp(g, "conn")) s.prst = (char *)g;
  double rot = l->rot + (l->shape ? l->shape->shape.rot : 0) + l->cang;
  rot = fmod(fmod(rot, 360) + 360, 360);
  gboolean turned = (l->shape && fabs(fmod(fabs(l->shape->shape.rot), 180) - 90) < 45);
  double w = turned ? l->h : l->w, h = turned ? l->w : l->h, b[4] = {0, 0, w, h}, cx = l->x + l->w / 2, cy = l->y + l->h / 2;
  if (s.prst) {
    for (int i = 0; i < 8; i++) s.adj[i] = l->adj[i];
    if (w > 0 && h > 0) sl_shape_text_box(&s, w, h, b);
  }
  double ox = b[0] + b[2] / 2 - w / 2, oy = b[1] + b[3] / 2 - h / 2;
  if (l->flip_h) ox = -ox;
  if (l->flip_v) oy = -oy;
  double r = rot * G_PI / 180, px = ox * cos(r) - oy * sin(r), py = ox * sin(r) + oy * cos(r), tw = b[2], th = b[3];
  gboolean grav = par_is(l, "autoTxRot", "grav"), none = par_is(l, "autoTxRot", "none");
  l->tx_rot = 0;
  if (none) l->tx_rot = rot;
  else if (grav) { double q = rot > 180 ? rot - 360 : rot; l->tx_rot = q > 90 ? q - 180 : q < -90 ? q + 180 : q; }
  else {
    int q = (int)floor(rot / 90 + 0.5) % 4;
    if (q & 1) { double t = tw; tw = th; th = t; }
    if (fabs(rot - 90 * floor(rot / 90 + 0.5)) > 1) l->tx_rot = rot > 90 && rot < 270 ? rot - 180 : rot > 180 ? rot - 360 : rot;
  }
  l->tx[0] = cx + px - tw / 2;
  l->tx[1] = cy + py - th / 2;
  l->tx[2] = tw;
  l->tx[3] = th;
}

#define PROMPT 0x4000

static void drop_prompts(SlText *t) {
  for (int i = 0; t && i < t->n_paras; i++) {
    SlPara *p = &t->paras[i];
    if (p->n_runs == 1 && p->runs[0].dirty == PROMPT) { sl_run_clear(&p->runs[0]); p->n_runs = 0; }
  }
}

static gboolean own_size(const SlRun *r) { return r->rpr_xml && strstr(r->rpr_xml, " sz=\""); }

static void make_text(E *e, LN *l) {
  if (l->text) return;
  if (alg(l) != ALG_TX) return;
  int base = G_MAXINT;
  for (int i = 0; i < l->n_of; i++) base = MIN(base, e->m->p[node_of(e->m, l->of[i])].depth);
  int bul = (int)par_num(l, "stBulletLvl", 2);
  SlText *t = sl_text_new();
  t->ins_l = t->ins_r = t->ins_t = t->ins_b = 0;
  for (int i = 0; i < l->n_of; i++) {
    int p = l->of[i], lv = e->m->p[node_of(e->m, p)].depth - base + 1;
    if (!e->pt_text[p]) e->pt_text[p] = e->text(e->m->p[p].t, e->data);
    SlText *s = e->pt_text[p];
    for (int k = 0; s && k < s->n_paras; k++) {
      sl_para_copy(sl_text_add_para(t), &s->paras[k]);
      SlPara *q = &t->paras[t->n_paras - 1];
      if (!q->n_runs && e->m->p[p].prset && strstr(e->m->p[p].prset, "phldr=\"1\"")) sl_para_add_run(q, _("Текст"))->dirty = PROMPT;
      gboolean b = bul > 0 && lv >= bul;
      q->level = b ? MIN(lv - bul + 1, 8) : 0;
      q->line_pct = 0.9f;
      q->bullet = b ? SL_BULLET_CHAR : SL_BULLET_NONE;
      if (b) { g_free(q->bu_char); q->bu_char = g_strdup("•"); l->bulleted = TRUE; }
      else l->has_parent_text = TRUE;
      l->par_node = g_renew(int, l->par_node, l->n_par + 1);
      l->par_lvl = g_renew(int, l->par_lvl, l->n_par + 1);
      l->par_node[l->n_par] = p;
      l->par_lvl[l->n_par++] = b;
    }
  }
  if (!t->n_paras) { sl_text_free(t); return; }
  static const struct { const char *n; SlAlign a; } al[] = {{"l", SL_ALIGN_LEFT}, {"ctr", SL_ALIGN_CENTER}, {"r", SL_ALIGN_RIGHT}};
  const char *pa = l->bulleted ? par(l, "shpTxLTRAlignCh", "l") : par(l, "parTxLTRAlign", "ctr"), *an = l->bulleted ? par(l, "txAnchorVertCh", "t") : par(l, "txAnchorVert", "mid");
  for (int i = 0; i < t->n_paras; i++) {
    t->paras[i].align = SL_ALIGN_CENTER;
    for (int k = 0; k < 3; k++) if (!strcmp(pa, al[k].n)) t->paras[i].align = al[k].a;
    if (t->paras[i].ppr_xml && strstr(t->paras[i].ppr_xml, "algn=\"")) {
      const char *v = strstr(t->paras[i].ppr_xml, "algn=\"") + 6;
      t->paras[i].align = g_str_has_prefix(v, "ctr") ? SL_ALIGN_CENTER : v[0] == 'r' ? SL_ALIGN_RIGHT : v[0] == 'j' ? SL_ALIGN_JUSTIFY : SL_ALIGN_LEFT;
    }
  }
  t->anchor = !strcmp(an, "t") ? SL_ANCHOR_TOP : !strcmp(an, "b") ? SL_ANCHOR_BOTTOM : SL_ANCHOR_MIDDLE;
  t->anchor_ctr = l->bulleted && par_is(l, "txAnchorHorzCh", "ctr");
  l->text = t;
}

static double child_size(E *e, const LN *l, double f) {
  return l->has_parent_text && l->bulleted && !HAS(l, C_SECF) ? MAX(FONT_MIN, floor(f * 0.78 + 0.5)) : f;
}

static double indent_of(double f) { return f < 11.5 ? 4.5 : f < 14.5 ? 9 : f < 20.5 ? 13.5 : f < 28.5 ? 18 : 22.5; }

static void set_size(E *e, LN *l, double f) {
  SlText *t = l->text;
  double c = child_size(e, l, f);
  for (int i = 0; i < t->n_paras; i++) {
    SlPara *p = &t->paras[i];
    double s = l->par_lvl[i] ? c : f, big = 0;
    for (int k = 0; k < p->n_runs; k++) {
      if (!l->cust_t || !own_size(&p->runs[k])) p->runs[k].size = s;
      big = MAX(big, p->runs[k].size);
    }
    p->end_size = s;
    if (!big) big = s;
    p->spc_aft = i + 1 < t->n_paras ? big * 1.2 * (l->par_lvl[i] ? 0.15 : 0.35) : 0;
    int lv = p->level;
    p->mar_l = l->par_lvl[i] ? indent_of(big) * lv : 0;
    p->indent = l->par_lvl[i] ? -indent_of(big) : 0;
  }
  double m[4];
  int g = find(e, l->i * 2);
  for (int k = 0; k < 4; k++) {
    const DConstr *d = l->marg[k];
    double v = f * 0.56;
    if (d && !d->has_ref) v = d->val;
    else if (d && is_font(d->ref)) v = (find(e, l->marg_ref[k]) == g ? f : e->font[find(e, l->marg_ref[k])]) * d->fact;
    else if (d && d->ref == C_W && !d->who && l->parent && l->parent->parent && alg(l->parent->parent) == ALG_PYRA) v = l->w * d->fact / MM;
    else if (d) v = l->v[C_ML + k];
    m[k] = CLAMP(v, 0, 2000);
  }
  t->ins_l = m[0]; t->ins_t = m[1]; t->ins_r = m[2]; t->ins_b = m[3];
}

static gboolean blank(const SlText *t) {
  for (int i = 0; i < t->n_paras; i++) for (int k = 0; k < t->paras[i].n_runs; k++) if (t->paras[i].runs[k].text && *t->paras[i].runs[k].text) return FALSE;
  return TRUE;
}

static double rule_ratio(const LN *l, CType t, double fact) {
  double f = 1;
  for (int i = 0; i < l->n_con; i++) { const DConstr *c = &l->con[i]->c; if (!c->who && c->type == t && c->op <= 1 && c->has_ref && c->fact > 0) f = c->fact; }
  return MAX(1, fact / f);
}

static double room(const LN *l, double f, double h0) {
  double h = h0;
  for (int i = 0; i < l->n_rule; i++) {
    const DRule *r = &l->rule[i]->r;
    if (r->who) continue;
    if (is_font(r->type)) { if (isfinite(r->val) && f > r->val + 0.01) break; }
    else if (r->type == C_H) {
      double v = isinf(r->val) ? 1e9 : isfinite(r->val) ? r->val * MM : isfinite(r->fact) ? h0 * rule_ratio(l, C_H, r->fact) : h0;
      if (isfinite(r->max) && r->max > 0) v = MIN(v, r->max * MM);
      h = MAX(h, v);
    }
  }
  return h;
}

static gboolean fits(E *e, LN *l, double f, double *need) {
  set_size(e, l, f);
  if (l->hfont > 0 && l->grow <= 0 && find(e, l->hfrom) == find(e, l->i * 2)) {
    double d = l->hfont * (e->font[find(e, l->hfrom)] - f);
    if (d > 0 && d < l->h) {
      double keep = l->tx[3], kh = l->h;
      l->tx[3] = MAX(0, keep - d); l->h -= d; l->hfont = -l->hfont;
      gboolean ok = fits(e, l, f, need);
      l->tx[3] = keep; l->h = kh; l->hfont = -l->hfont;
      return ok;
    }
  }
  double w = l->tx[2], h0 = l->tx[3], n = blank(l->text) ? 0 : sl_text_height(e->pres, l->text, MAX(w, 1));
  double frame = MAX(l->h - l->tx[3], 0);
  *need = n + frame;
  if (blank(l->text)) return TRUE;
  if (f > FONT_MIN && sl_text_min_width(e->pres, l->text) > w - l->text->ins_l - l->text->ins_r + 0.05) return FALSE;
  double base = MAX(0, l->h - MAX(0, l->grow - l->v[C_H] * l->csy));
  if (l->grow > 0) base = MIN(base, l->v[C_H] * l->csy);
  return n <= MAX(h0, room(l, f, base) - frame) + 0.05 || (room(l, f, base) > 1e8 && n + frame <= e->H + 0.05);
}

static void unite(E *e, int a, int b) { e->uf[find(e, a)] = find(e, b); }

static void fonts_init(E *e) {
  int n = e->ln->len * 2;
  e->uf = g_new(int, n);
  e->cap = g_new(double, n);
  e->font = g_new(double, n);
  e->fixed = g_new(gboolean, n);
  e->lte = g_array_new(FALSE, FALSE, sizeof(Lte));
  double *own = g_new(double, n);
  for (int i = 0; i < n; i++) { e->uf[i] = i; own[i] = FONT_MAX; }
  for (guint k = 0; k < e->inst->len; k++) {
    const Inst *in = &g_array_index(e->inst, Inst, k);
    const DConstr *c = &in->c->c;
    if (!is_font(c->type)) continue;
    int s = c->type == C_SECF, first = -1;
    for (int q = 0; q < in->n; q++) {
      int v = e->targets[in->first + q]->i * 2 + s;
      if (c->op == 1) { if (first >= 0) unite(e, v, first); first = v; }
      if (!c->has_ref) { if (c->val > 0 && c->op <= 1) own[v] = CLAMP(c->val, 1, 400); continue; }
      if (!is_font(c->ref)) continue;
      int r = in->ref->i * 2 + (c->ref == C_SECF);
      if (c->op <= 1 && fabs(c->fact - 1) < 1e-9) unite(e, v, r);
      else if (c->op <= 2 && e->lte->len < 2000000) {
        Lte t = {v, r, c->fact};
        if (c->ref_who) {
          for (int z = in->own->i + 1; z < in->own->end; z++) {
            LN *o = e->ln->pdata[z];
            if ((c->ref_who == 2 || o->parent == in->own) && wants(e, o, c->ref_name, c->ref_pt)) { t.from = z * 2 + (c->ref == C_SECF); if (e->lte->len < 2000000) g_array_append_val(e->lte, t); }
            if (in->n > 50 && z > in->own->i + 2000) break;
          }
        } else g_array_append_val(e->lte, t);
      }
    }
  }
  for (guint i = 0; i < e->ln->len; i++) {
    LN *l = e->ln->pdata[i];
    for (int k = 0; k < l->n_rule; k++) {
      const DRule *r = &l->rule[k]->r;
      if (!is_font(r->type) || !r->who) continue;
      int first = -1;
      for (int z = i + 1; z < l->end; z++) {
        LN *o = e->ln->pdata[z];
        if ((r->who == 2 || o->parent == l) && wants(e, o, r->name, r->pt)) { int v = z * 2 + (r->type == C_SECF); if (first >= 0) unite(e, v, first); first = v; }
      }
    }
  }
  for (int i = 0; i < n; i++) { e->cap[i] = 1e9; e->fixed[i] = FALSE; }
  for (int i = 0; i < n; i++) { int g = find(e, i); e->cap[g] = MIN(e->cap[g], own[i]); }
  for (int i = 0; i < n; i++) e->font[i] = e->cap[i] > 1e8 ? FONT_MAX : e->cap[i];
  g_free(own);
}

static void fonts_lte(E *e) {
  for (int p = 0; p < 4; p++) {
    gboolean ch = FALSE;
    for (guint i = 0; i < e->lte->len; i++) {
      const Lte *t = &g_array_index(e->lte, Lte, i);
      const LN *f = e->ln->pdata[t->from / 2];
      int a = find(e, t->to), b = find(e, t->from);
      if (a == b || (f->text && f->cust_t) || !f->text) continue;
      double v = MAX(1, floor(e->font[b] * t->fact + 0.001));
      if (e->font[a] > v) { e->font[a] = v; ch = TRUE; }
    }
    if (!ch) break;
  }
}

static int font_var(const LN *l) { return l->i * 2; }

static gboolean fit_texts(E *e) {
  gboolean changed = FALSE;
  for (guint i = 0; i < e->ln->len; i++) {
    LN *l = e->ln->pdata[i];
    if (!l->text || l->cust_t) continue;
    int g = find(e, font_var(l));
    double need;
    if (l->wmul == 0) {
      l->wmul = 1;
      for (int k = 0; k < l->n_rule; k++) {
        const DRule *r = &l->rule[k]->r;
        if (r->who || is_font(r->type)) break;
        if (r->type == C_W && isfinite(r->fact) && !fits(e, l, e->font[g], &need)) l->wmul = rule_ratio(l, C_W, r->fact);
      }
      if (l->wmul > 1) changed = TRUE;
    }
    if (l->wmul > 1 && changed && !e->wide) continue;
    if (l->w <= 0 || (l->h <= 0 && !grows(l, C_H))) continue;
    if (fits(e, l, e->font[g], &need)) continue;
    double lo = FONT_MIN, hi = e->font[g];
    while (hi - lo > 1) { double mid = floor((lo + hi) / 2); if (fits(e, l, mid, &need)) lo = mid; else hi = mid; }
    if (lo < e->font[g]) { e->font[g] = lo; changed = TRUE; }
  }
  e->wide = TRUE;
  fonts_lte(e);
  for (guint i = 0; i < e->ln->len; i++) {
    LN *l = e->ln->pdata[i];
    if (!l->text) continue;
    double need, f = e->font[find(e, font_var(l))];
    gboolean rule = FALSE;
    for (int k = 0; k < l->n_rule; k++) rule |= !l->rule[k]->r.who && l->rule[k]->r.type == C_H;
    if (!rule) continue;
    fits(e, l, f, &need);
    double h0 = l->v[C_H] * l->csy, max = room(l, f, h0), g = need > h0 + 0.05 ? MIN(need, max) : 0;
    if (fabs(g - l->grow) > 0.05) { l->grow = g; changed = TRUE; }
  }
  for (guint k = 0; k < e->inst->len; k++) {
    const Inst *in = &g_array_index(e->inst, Inst, k);
    if (in->c->c.type != C_H || in->c->c.op != 1) continue;
    double m = 0;
    for (int q = 0; q < in->n; q++) m = MAX(m, e->targets[in->first + q]->grow);
    for (int q = 0; q < in->n; q++) { LN *t = e->targets[in->first + q]; if (t->grow < m && grows(t, C_H)) t->grow = m; }
  }
  return changed;
}

static void areas(E *e) { for (guint i = 0; i < e->ln->len; i++) { LN *l = e->ln->pdata[i]; if (l->text) text_area(e, l); } }

static void unscale(E *e) { for (guint i = 0; i < e->ln->len; i++) { LN *l = e->ln->pdata[i]; l->sx = l->sy = 1; l->aw = l->ah = 0; memset(l->by, 0, sizeof l->by); } }

static int container_font(E *e, const LN *l) {
  for (int k = 0; k < l->n_rule; k++) {
    const DRule *r = &l->rule[k]->r;
    if (!is_font(r->type) || !r->who) continue;
    for (int z = l->i + 1; z < l->end; z++) {
      LN *o = e->ln->pdata[z];
      if ((r->who == 2 || o->parent == l) && wants(e, o, r->name, r->pt)) return find(e, z * 2 + (r->type == C_SECF));
    }
  }
  return -1;
}

static double overflow(const LN *l) {
  double o = l->over;
  if (l->v[C_H] > 0 && l->h > 0) o = MAX(o, l->chh / l->v[C_H]);
  return o;
}

static void settle(E *e) {
  for (int r = 0; r < 4; r++) {
    unscale(e);
    place(e);
    areas(e);
    if (!fit_texts(e)) break;
  }
}

static void fonts(E *e) {
  for (guint i = 0; i < e->ln->len; i++) make_text(e, e->ln->pdata[i]);
  settle(e);
  for (guint i = 0; i < e->ln->len && e->ln->len < 4000; i++) {
    LN *l = e->ln->pdata[i];
    int g = l->n_rule ? container_font(e, l) : -1;
    if (g < 0) continue;
    settle(e);
    double hi = e->font[g], lo = FONT_MIN - 1, need = overflow(l);
    for (int z = l->i + 1; z < l->end; z++) { LN *o = e->ln->pdata[z]; if (o->n_rule && (alg(o) == ALG_LIN || alg(o) == ALG_COMP)) need = MAX(need, o->over); }
    if (need <= 1.002) continue;
    double *keep_f = g_memdup2(e->font, sizeof(double) * e->ln->len * 2);
    while (hi - lo > 1) {
      double mid = floor((lo + hi) / 2);
      memcpy(e->font, keep_f, sizeof(double) * e->ln->len * 2);
      e->font[g] = mid;
      settle(e);
      if (overflow(l) <= 1.002 && e->font[g] >= mid) lo = mid; else hi = mid;
    }
    memcpy(e->font, keep_f, sizeof(double) * e->ln->len * 2);
    g_free(keep_f);
    e->font[g] = MAX(lo, FONT_MIN);
    settle(e);
  }
  for (guint i = 0; i < e->ln->len; i++) { LN *l = e->ln->pdata[i]; if (l->text) set_size(e, l, font_of(e, l, FALSE)); }
}

static const char *label(E *e, const LN *l) {
  static const char *const nodes[] = {"node1", "node2", "node3", "node4"}, *const p1[] = {"parChTrans1D1", "parChTrans1D2", "parChTrans1D3", "parChTrans1D4"},
      *const p2[] = {"parChTrans2D1", "parChTrans2D2", "parChTrans2D3", "parChTrans2D4"};
  if (l->def->style) return l->def->style;
  if (!l->shape || (!l->shape->shape.type && alg(l) != ALG_TX)) return NULL;
  const SmPoint *p = &e->m->p[l->cur];
  int d = CLAMP(e->m->p[node_of(e->m, l->cur)].depth, 1, 4) - 1;
  gboolean one = par_is(l, "dim", "1D");
  switch (p->type) {
    case SM_ASST: return "asst1";
    case SM_PAR: return one || alg(l) != ALG_CONN ? p1[d] : p2[d];
    case SM_SIB: return one ? "sibTrans1D1" : "sibTrans2D1";
    default: return nodes[d];
  }
}

static gboolean angle_adj(const char *g, int i) {
  return g && (!strcmp(g, "pie") || !strcmp(g, "arc") || !strcmp(g, "chord") || (!strcmp(g, "blockArc") && i < 2) || (!strcmp(g, "circularArrow") && i > 0 && i < 4)
               || (!strcmp(g, "leftCircularArrow") && i > 0 && i < 4));
}

static void shape_adj(E *e, LN *l) {
  const DShape *s = l->shape ? &l->shape->shape : NULL;
  if (alg(l->parent ? l->parent : l) == ALG_COMP && l->parent && l->parent->parent && alg(l->parent->parent) == ALG_PYRA && !isnan(l->adj[0]) && l->adj[0]) return;
  for (int i = 0; i < 8; i++) l->adj[i] = s && !isnan(s->adj[i]) ? s->adj[i] * (angle_adj(s->type, i) ? 60000 : 100000) : NAN;
}

static int z_cmp(gconstpointer a, gconstpointer b, gpointer zs) {
  const double *z = zs;
  int x = *(int *)a, y = *(int *)b;
  return z[x] < z[y] ? -1 : z[x] > z[y] ? 1 : x - y;
}

static void order(LN *l, LN **out, int *n) {
  out[(*n)++] = l;
  for (int i = 0; i < l->n_ch; i++) order(l->ch[l->def->ch_top ? l->n_ch - 1 - i : i], out, n);
}

static SmLayout *result(E *e) {
  SmLayout *r = g_new0(SmLayout, 1);
  int n = e->ln->len;
  r->n_pres = n;
  r->pres = g_new0(SmPres, n);
  GHashTable *cnt = g_hash_table_new(g_str_hash, g_str_equal);
  for (int i = 0; i < n; i++) {
    LN *l = e->ln->pdata[i];
    SmPres *p = &r->pres[i];
    p->name = l->def->name ? l->def->name : "";
    p->style = label(e, l);
    p->assoc = l->cur;
    p->parent = l->parent ? l->parent->i : -1;
    p->old = l->old;
    p->id = l->old >= 0 ? g_strdup(e->m->p[l->old].id) : NULL;
    if (l->vars && l->vars->vars) p->vars = g_strconcat("<dgm:presLayoutVars>", l->vars->vars, "</dgm:presLayoutVars>", NULL);
    p->n_of = l->n_of;
    p->of = l->n_of ? g_memdup2(l->of, sizeof(int) * l->n_of) : NULL;
    for (int k = 0; k < l->n_ch; k++) r->pres[l->ch[k]->i].order = k;
    if (p->style) {
      int c = GPOINTER_TO_INT(g_hash_table_lookup(cnt, p->style));
      p->idx = c;
      g_hash_table_replace(cnt, (gpointer)p->style, GINT_TO_POINTER(c + 1));
    }
  }
  for (int i = 0; i < n; i++) if (r->pres[i].style) r->pres[i].cnt = GPOINTER_TO_INT(g_hash_table_lookup(cnt, r->pres[i].style));
  g_hash_table_unref(cnt);
  LN **ord = g_new(LN *, n);
  int k = 0;
  order(e->ln->pdata[0], ord, &k);
  double *z = g_new(double, n);
  int *idx = g_new(int, n);
  for (int i = 0; i < n; i++) { idx[i] = i; z[i] = i + (ord[i]->shape ? ord[i]->shape->shape.z : 0); }
  g_sort_array(idx, n, sizeof(int), z_cmp, z);
  r->shapes = g_new0(SmShape, n);
  for (int i = 0; i < n; i++) {
    LN *l = ord[idx[i]];
    gboolean conn = alg(l) == ALG_CONN, hide = !l->shape || !l->shape->shape.type || l->shape->shape.hide;
    const char *g = geo(e, l);
    if (conn && !l->placed) continue;
    if (g && !strcmp(g, "conn") && !l->path) g = conn ? "rightArrow" : "rect";
    if (hide && !(l->text && !blank(l->text))) { if (hide || !g) continue; }
    if (!g) g = "rect";
    if (l->w <= 0 && l->h <= 0) continue;
    SmShape *s = &r->shapes[r->n++];
    double rot = l->rot + (l->shape ? l->shape->shape.rot : 0);
    s->type = g;
    s->x = l->x; s->y = l->y; s->w = l->w; s->h = l->h;
    if (l->shape && fabs(fmod(fabs(l->shape->shape.rot), 180) - 90) < 45) {
      s->w = l->h; s->h = l->w;
      s->x = l->x + (l->w - s->w) / 2;
      s->y = l->y + (l->h - s->h) / 2;
    }
    s->rot = fmod(fmod(rot + l->cang, 360) + 360, 360);
    if (!conn && l->parent && alg(l->parent) == ALG_CONN && hide) s->rot = 0;
    s->flip_h = l->flip_h;
    s->flip_v = l->flip_v;
    memcpy(s->adj, l->adj, sizeof s->adj);
    if (conn && g && g_str_has_suffix(g, "rrow")) { s->adj[0] = 60000; s->adj[1] = 50000; }
    s->hide = hide;
    s->blip = l->shape && l->shape->shape.blip;
    s->pres = l->i;
    s->path = g_steal_pointer(&l->path);
    s->filled = l->filled_path;
    s->arrows[0] = l->arr[0];
    s->arrows[1] = l->arr[1];
    if (l->text) {
      s->text = g_steal_pointer(&l->text);
      drop_prompts(s->text);
      memcpy(s->tx, l->tx, sizeof s->tx);
      s->tx_rot = l->tx_rot;
      s->par_node = g_steal_pointer(&l->par_node);
      s->n_par = l->n_par;
      s->cust_t = l->cust_t;
    }
  }
  for (int i = 0; i < r->n; i++) {
    SmShape *t = &r->shapes[i];
    const LN *l = e->ln->pdata[t->pres];
    if (!t->hide || !t->text || !t->n_par || !l->parent) continue;
    for (int k = 0; k < r->n; k++) {
      SmShape *s = &r->shapes[k];
      const LN *q = e->ln->pdata[s->pres];
      if (s->hide || s->text || q->parent != l->parent || !q->n_of || q->of[0] != t->par_node[0] || q->n_of < l->n_of) continue;
      s->text = g_steal_pointer(&t->text);
      s->par_node = g_steal_pointer(&t->par_node);
      s->n_par = t->n_par;
      s->cust_t = t->cust_t;
      memcpy(s->tx, t->tx, sizeof s->tx);
      s->tx_rot = t->tx_rot;
      s->tx_pres = t->pres + 1;
      t->n_par = -1;
      break;
    }
  }
  int keep = 0;
  for (int i = 0; i < r->n; i++) if (r->shapes[i].n_par >= 0) { if (keep != i) r->shapes[keep] = r->shapes[i]; keep++; }
  for (int i = keep; i < r->n; i++) memset(&r->shapes[i], 0, sizeof *r->shapes);
  r->n = keep;
  g_free(z);
  g_free(idx);
  g_free(ord);
  return r;
}

SmLayout *sm_layout(SmModel *m, SmDef *def, double w, double h, SlPres *pres, SmTextFn text, gpointer data) {
  if (!def || !def->root || !(w > 0) || !(h > 0)) return NULL;
  sm_fix(m);
  E e = {.m = m, .def = def, .pres = pres, .text = text, .data = data, .W = w, .H = h, .ln = g_ptr_array_new()};
  e.taken = g_new0(gboolean, m->n);
  e.deep = g_new0(int, m->n);
  e.made = g_ptr_array_new_with_free_func(g_free);
  LN *root = ln_new(&e, NULL, def->root, m->doc);
  build(&e, root, def->root, m->doc, 0);
  number(root, 0);
  g_ptr_array_sort(e.ln, by_i);
  for (guint i = 0; i < e.ln->len; i++) {
    LN *l = e.ln->pdata[i];
    for (int k = 0; k < l->n_rule; k++) {
      const DRule *r = &l->rule[k]->r;
      if (r->who == 1 && r->name && r->val == 0) { if (r->type == C_W && !l->only_x) l->only_x = r->name; else if (r->type == C_H && !l->only_y) l->only_y = r->name; }
    }
  }
  e.steps = 0;
  e.pt_text = g_new0(SlText *, m->n);
  instances(&e);
  fonts_init(&e);
  for (guint i = 0; i < e.ln->len; i++) { for (int k = 0; k < 8; k++) ((LN *)e.ln->pdata[i])->adj[k] = NAN; shape_adj(&e, e.ln->pdata[i]); }
  fonts(&e);
  SmLayout *r = result(&e);
  r->complete = !e.over;
  for (guint i = 0; i < e.ln->len; i++) {
    LN *l = e.ln->pdata[i];
    g_free(l->ch); g_free(l->con); g_free(l->rule); g_free(l->of); g_free(l->path); g_free(l->par_node); g_free(l->par_lvl);
    if (l->text) sl_text_free(l->text);
    g_free(l);
  }
  for (int i = 0; i < m->n; i++) if (e.pt_text[i]) sl_text_free(e.pt_text[i]);
  g_free(e.pt_text);
  g_free(e.taken);
  g_free(e.deep);
  g_ptr_array_unref(e.made);
  g_ptr_array_free(e.ln, TRUE);
  g_array_free(e.inst, TRUE);
  g_free(e.targets);
  g_free(e.uf); g_free(e.cap); g_free(e.font); g_free(e.fixed);
  g_array_free(e.lte, TRUE);
  return r;
}

void sm_layout_free(SmLayout *l) {
  if (!l) return;
  for (int i = 0; i < l->n; i++) { g_free(l->shapes[i].path); g_free(l->shapes[i].par_node); if (l->shapes[i].text) sl_text_free(l->shapes[i].text); }
  for (int i = 0; i < l->n_pres; i++) { g_free(l->pres[i].id); g_free(l->pres[i].of); g_free(l->pres[i].vars); }
  g_free(l->shapes);
  g_free(l->pres);
  g_free(l);
}
