#include "func.h"

enum { N_VALUE, N_REF, N_NAME, N_TABLE, N_FUNC, N_BIN, N_AT, N_SPILL, N_CALL, N_RANGE, N_ISECT, N_UNION };

typedef struct Node Node;
struct Node {
  guint8 kind;
  char op;
  int n;
  Node **a;
  const FxTok *t;
  const FnDef *fn;
  V val;
  TableSpec spec;
};

typedef struct {
  Arena *ar;
  FxTok *t;
  int depth;
  gboolean err;
  gboolean unknown;
} Parser;

#define MAX_NEST 200

static Node *node(Parser *p, int kind, int n) {
  Node *d = ar_alloc(p->ar, sizeof *d);
  d->kind = kind;
  d->n = n;
  d->t = p->t;
  if (n) d->a = ar_alloc(p->ar, n * sizeof *d->a);
  return d;
}

static gboolean op_at(const Parser *p, char op) { return p->t->type == T_OP && p->t->op == op; }

static Node *bin(Parser *p, int kind, char op, Node *l, Node *r) {
  Node *d = node(p, kind, r ? 2 : 1);
  d->op = op;
  d->a[0] = l;
  if (r) d->a[1] = r;
  return d;
}

static Node *p_expr(Parser *p);

static Node *p_array(Parser *p) {
  GArray *v = g_array_new(FALSE, FALSE, sizeof(V));
  int cols = 0, col = 0, rows = 1;
  for (p->t++;; p->t++) {
    gboolean neg = FALSE;
    while (op_at(p, '-') || op_at(p, '+')) { if (p->t->op == '-') neg = !neg; p->t++; }
    V k = {0};
    switch (p->t->type) {
    case T_NUM: k = v_n(neg ? -p->t->num : p->t->num); break;
    case T_STR: k = v_s(p->t->str); break;
    case T_BOOL: k = v_b(p->t->num != 0); break;
    case T_ERR: k = v_e(p->t->str); break;
    default: p->err = TRUE; goto done;
    }
    g_array_append_val(v, k);
    col++;
    p->t++;
    if (p->t->type == T_COMMA) continue;
    if (cols && col != cols) { p->err = TRUE; goto done; }
    cols = col;
    col = 0;
    if (p->t->type == T_SEMI) { rows++; continue; }
    if (p->t->type != T_RB) p->err = TRUE;
    else p->t++;
    break;
  }
done:;
  Node *d = node(p, N_VALUE, 0);
  if (!p->err) {
    Arr *a = ar_alloc(p->ar, sizeof *a);
    a->rows = rows;
    a->cols = cols;
    a->v = ar_alloc(p->ar, v->len * sizeof(V));
    memcpy(a->v, v->data, v->len * sizeof(V));
    d->val.t = V_ARR;
    d->val.a = a;
  }
  g_array_free(v, TRUE);
  return d;
}

static GPtrArray *p_args(Parser *p) {
  GPtrArray *args = g_ptr_array_new();
  if (p->t->type != T_RP)
    for (;;) {
      Node *k;
      if (p->t->type == T_COMMA || p->t->type == T_SEMI || p->t->type == T_RP) {
        k = node(p, N_VALUE, 0);
        k->val.t = V_MISS;
      } else k = p_expr(p);
      g_ptr_array_add(args, k);
      if (p->err || (p->t->type != T_COMMA && p->t->type != T_SEMI)) break;
      p->t++;
    }
  if (p->t->type != T_RP) p->err = TRUE;
  else p->t++;
  return args;
}

static Node *p_call(Parser *p) {
  Node *d = node(p, N_FUNC, 0);
  d->fn = fx_find(p->t->str);
  gboolean known = fx_en_name(p->t->str) != NULL;
  p->t += 2;
  GPtrArray *args = p_args(p);
  d->n = args->len;
  d->a = ar_alloc(p->ar, (d->n + 1) * sizeof *d->a);
  if (d->n) memcpy(d->a, args->pdata, d->n * sizeof *d->a);
  g_ptr_array_free(args, TRUE);
  if (!d->fn || d->n < d->fn->min || d->n > d->fn->max) { d->fn = NULL; p->unknown |= known; }
  return d;
}

static Node *p_primary(Parser *p) {
  const FxTok *t = p->t;
  Node *d;
  switch (t->type) {
  case T_NUM: d = node(p, N_VALUE, 0); d->val = v_n(t->num); break;
  case T_STR: d = node(p, N_VALUE, 0); d->val = v_s(t->str); break;
  case T_BOOL: d = node(p, N_VALUE, 0); d->val = v_b(t->num != 0); break;
  case T_ERR: d = node(p, N_VALUE, 0); d->val = v_e(t->str); break;
  case T_REF: d = node(p, N_REF, 0); if (t->ref.ext) p->unknown = TRUE; break;
  case T_NAME: d = node(p, N_NAME, 0); if (t->ref.ext) p->unknown = TRUE; break;
  case T_TABLE:
    d = node(p, N_TABLE, 0);
    if (!fx_table_spec(p->ar, t->spec, &d->spec)) p->err = TRUE;
    break;
  case T_FUNC: return p_call(p);
  case T_LB: return p_array(p);
  case T_LP:
    p->t++;
    d = p_expr(p);
    if (p->t->type == T_COMMA && !p->err) {
      Node *first = d;
      GPtrArray *l = g_ptr_array_new();
      g_ptr_array_add(l, first);
      while (p->t->type == T_COMMA && !p->err) { p->t++; g_ptr_array_add(l, p_expr(p)); }
      d = node(p, N_UNION, l->len);
      memcpy(d->a, l->pdata, l->len * sizeof *d->a);
      g_ptr_array_free(l, TRUE);
    }
    if (p->t->type != T_RP) { p->err = TRUE; return d; }
    break;
  default:
    p->err = TRUE;
    return node(p, N_VALUE, 0);
  }
  p->t++;
  return d;
}

static Node *p_hash(Parser *p) {
  Node *d = p_primary(p);
  while (!p->err && p->t->type == T_LP && !p->t->ws) {
    if (++p->depth > MAX_NEST) { p->err = TRUE; break; }
    p->t++;
    Node *f = d;
    GPtrArray *args = p_args(p);
    d = node(p, N_CALL, args->len + 1);
    d->a[0] = f;
    if (args->len) memcpy(d->a + 1, args->pdata, args->len * sizeof *d->a);
    g_ptr_array_free(args, TRUE);
    p->depth--;
  }
  while (!p->err && op_at(p, '#')) { p->t++; d = bin(p, N_SPILL, 0, d, NULL); }
  return d;
}

static Node *p_range(Parser *p) {
  Node *d = p_hash(p);
  while (!p->err && op_at(p, ':')) { p->t++; d = bin(p, N_RANGE, 0, d, p_hash(p)); }
  return d;
}

static Node *p_isect(Parser *p) {
  Node *d = p_range(p);
  while (!p->err && p->t->ws && (p->t->type == T_REF || p->t->type == T_NAME || p->t->type == T_FUNC ||
                                 p->t->type == T_LP || p->t->type == T_TABLE))
    d = bin(p, N_ISECT, 0, d, p_range(p));
  return d;
}

static Node *p_unary(Parser *p) {
  Node *d;
  if (++p->depth > MAX_NEST) { p->err = TRUE; return node(p, N_VALUE, 0); }
  if (op_at(p, '-')) { p->t++; d = p_unary(p); d = bin(p, N_BIN, 'm', d, NULL); }
  else if (op_at(p, '+')) { p->t++; d = p_unary(p); }
  else if (op_at(p, '@')) { p->t++; d = p_unary(p); d = bin(p, N_AT, 0, d, NULL); }
  else {
    d = p_isect(p);
    while (!p->err && op_at(p, '%')) { p->t++; d = bin(p, N_BIN, '%', d, NULL); }
  }
  p->depth--;
  return d;
}

static Node *p_binary(Parser *p, int level) {
  static const char *const ops[] = {"=<>lgn", "&", "+-", "*/", "^"};
  if (level == G_N_ELEMENTS(ops)) return p_unary(p);
  Node *d = p_binary(p, level + 1);
  while (!p->err && p->t->type == T_OP && strchr(ops[level], p->t->op)) {
    char op = p->t->op;
    p->t++;
    d = bin(p, N_BIN, op, d, p_binary(p, level + 1));
  }
  return d;
}

static Node *p_expr(Parser *p) { return p_binary(p, 0); }

static Node *parse(Arena *ar, const char *f, gboolean *unknown) {
  if (*f == '=') f++;
  if (!g_utf8_validate(f, -1, NULL)) return NULL;
  int n;
  Parser p = {.ar = ar, .t = fx_tokens(ar, f, &n)};
  Node *d = p_expr(&p);
  if (!p.err && p.t->type == T_COMMA) {
    GPtrArray *l = g_ptr_array_new();
    g_ptr_array_add(l, d);
    while (!p.err && p.t->type == T_COMMA) { p.t++; g_ptr_array_add(l, p_expr(&p)); }
    d = node(&p, N_UNION, l->len);
    memcpy(d->a, l->pdata, l->len * sizeof *d->a);
    g_ptr_array_free(l, TRUE);
  }
  if (unknown) *unknown = p.unknown;
  return p.err || p.t->type != T_END ? NULL : d;
}

typedef struct { guint64 *k, *v; guint cap, n; } KMap;

static guint kmap_slot(const KMap *m, guint64 key) {
  guint i = (guint)((key * 0x9E3779B97F4A7C15ull) >> 32) & (m->cap - 1);
  while (m->k[i] && m->k[i] != key + 1) i = (i + 1) & (m->cap - 1);
  return i;
}

static gboolean kmap_get(const KMap *m, guint64 key, guint64 *v) {
  if (!m->n) return FALSE;
  guint i = kmap_slot(m, key);
  if (!m->k[i]) return FALSE;
  *v = m->v[i];
  return TRUE;
}

static void kmap_put(KMap *m, guint64 key, guint64 v) {
  if ((m->n + 1) * 2 > m->cap) {
    KMap o = *m;
    m->cap = MAX(64, o.cap * 2);
    m->k = g_new0(guint64, m->cap);
    m->v = g_new(guint64, m->cap);
    for (guint i = 0; i < o.cap; i++) if (o.k[i]) {
      guint s = kmap_slot(m, o.k[i] - 1);
      m->k[s] = o.k[i];
      m->v[s] = o.v[i];
    }
    g_free(o.k); g_free(o.v);
  }
  guint i = kmap_slot(m, key);
  if (!m->k[i]) { m->k[i] = key + 1; m->n++; }
  m->v[i] = v;
}

static void kmap_free(KMap *m) { g_free(m->k); g_free(m->v); memset(m, 0, sizeof *m); }

enum { ST_NEW, ST_BUSY, ST_DONE };
typedef struct { ShSheet *sh; int r, c; } Pos;
typedef struct {
  ShSheet *sh;
  int idx;
  KMap state;
  KMap owner;
  gboolean done;
} SheetSt;

struct Eng {
  ShBook *book;
  gboolean recalc;
  Arena tmp;
  Arena perm;
  int depth;
  int nest;
  int name_depth;
  int foreign;
  int fn_depth;
  guint calls;
  double now;
  Pos blocked;
  GHashTable *sheets;
  SheetSt *last;
  guint moved;
  guint cycles;
  gboolean changed;
  KMap cyclic;
  GHashTable *names;
  GHashTable *colix;
  gsize colix_cells;
};

#define MAX_DEPTH 64
#define MAX_EVAL_NEST 4000
#define MAX_CALLS 10000000
#define MAX_FN_DEPTH 1000
#define MAX_ARRAY 12e6

static void sheetst_free(gpointer p) {
  SheetSt *s = p;
  kmap_free(&s->state);
  kmap_free(&s->owner);
  g_free(s);
}

static void colix_free(gpointer p) {
  ColIx *ix = p;
  g_free(ix->v); g_free(ix->hash); g_free(ix->next); g_free(ix->head); g_free(ix->tail);
  g_free(ix);
}

static void eng_init(Eng *e, ShBook *book, gboolean recalc) {
  memset(e, 0, sizeof *e);
  e->book = book;
  e->recalc = recalc;
  if (!recalc) return;
  e->sheets = g_hash_table_new_full(NULL, NULL, NULL, sheetst_free);
  e->names = g_hash_table_new(NULL, NULL);
  e->colix = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, colix_free);
}

static void eng_reset(Eng *e) {
  g_hash_table_remove_all(e->sheets);
  g_hash_table_remove_all(e->colix);
  e->colix_cells = 0;
  e->last = NULL;
}

static void eng_free(Eng *e) {
  if (e->recalc) {
    g_hash_table_destroy(e->sheets);
    g_hash_table_destroy(e->names);
    g_hash_table_destroy(e->colix);
    kmap_free(&e->cyclic);
  }
  ar_free(&e->tmp);
  ar_free(&e->perm);
}

void *x_alloc(Ctx *x, gsize n) { return ar_alloc(&x->e->tmp, n); }

double x_now(Ctx *x) {
  if (!x->e->now) {
    GDateTime *dt = g_date_time_new_now_local();
    x->e->now = (double)g_date_time_to_unix(dt) + g_date_time_get_utc_offset(dt) / 1e6;
    g_date_time_unref(dt);
  }
  return x->e->now / 86400.0 + 25569 - (x->book->date1904 ? 1462 : 0);
}

static int cmp_key(gconstpointer a, gconstpointer b) {
  guint64 p = *(const guint64 *)a, q = *(const guint64 *)b;
  return (p > q) - (p < q);
}

#define KEY_R(k) ((int)((k) >> 16))
#define KEY_C(k) ((int)((k) & 0xFFFF))

static SheetSt *sheet_st(Eng *e, ShSheet *sh) {
  if (e->last && e->last->sh == sh) return e->last;
  SheetSt *s = g_hash_table_lookup(e->sheets, sh);
  if (s) return e->last = s;
  s = g_new0(SheetSt, 1);
  s->sh = sh;
  while (s->idx < (int)e->book->sheets->len && e->book->sheets->pdata[s->idx] != sh) s->idx++;
  if (s->idx == (int)e->book->sheets->len) s->idx += e->foreign++;
  g_hash_table_insert(e->sheets, sh, s);
  if (g_hash_table_size(sh->arrays)) {
    GArray *anchors = g_array_new(FALSE, FALSE, sizeof(guint64));
    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, sh->arrays);
    while (g_hash_table_iter_next(&it, &key, NULL)) g_array_append_vals(anchors, key, 1);
    g_array_sort(anchors, cmp_key);
    for (guint i = 0; i < anchors->len; i++) {
      guint64 k = g_array_index(anchors, guint64, i), o;
      ShCell *cell = sh_cell(sh, KEY_R(k), KEY_C(k));
      const ShRange *g = sh_array_ref(sh, KEY_R(k), KEY_C(k));
      if (!g || !(cell->flags & SH_CELL_FORMULA)) continue;
      for (int r = g->r1; r <= MIN(g->r2, (int)sh->rows->len - 1); r++) {
        ShRow *row = sh_row(sh, r);
        for (guint j = 0; j < row->n; j++) {
          ShCell *q = &row->cells[j];
          if (q->col < g->c1 || q->col > g->c2 || (q->flags & (SH_CELL_SPILL | SH_CELL_FORMULA)) != SH_CELL_SPILL) continue;
          if (!kmap_get(&s->owner, sh_key(r, q->col), &o)) kmap_put(&s->owner, sh_key(r, q->col), k);
        }
      }
    }
    g_array_free(anchors, TRUE);
  }
  for (guint r = 0; r < sh->rows->len; r++) {
    ShRow *row = &g_array_index(sh->rows, ShRow, r);
    for (guint j = 0; j < row->n; j++) {
      ShCell *q = &row->cells[j];
      guint64 o;
      if (!(q->flags & SH_CELL_SPILL)) continue;
      if (q->flags & SH_CELL_FORMULA) q->flags &= ~SH_CELL_SPILL;
      else if (!kmap_get(&s->owner, sh_key(r, q->col), &o)) { q->type = SH_EMPTY; q->v.num = 0; q->flags &= ~SH_CELL_SPILL; }
    }
  }
  return e->last = s;
}

static int get_state(Eng *e, ShSheet *sh, int r, int c) {
  guint64 v;
  return kmap_get(&sheet_st(e, sh)->state, sh_key(r, c), &v) ? (int)v : ST_NEW;
}

static void set_state(Eng *e, ShSheet *sh, int r, int c, int st) {
  kmap_put(&sheet_st(e, sh)->state, sh_key(r, c), st);
}

static gboolean eval_formula_cell(Eng *e, ShSheet *sh, int r, int c);

static inline V plain(const ShCell *cell) {
  V v = {0};
  switch (cell->type) {
  case SH_NUM: case SH_BOOL: v.t = cell->type; v.n = cell->v.num; break;
  case SH_STR: case SH_ERR: v.t = cell->type; v.s = cell->v.str ? cell->v.str : ""; break;
  default: break;
  }
  return v;
}

static gboolean ensure_done(Ctx *x, ShSheet *sh, int r, int c) {
  Eng *e = x->e;
  int st = get_state(e, sh, r, c);
  if (st == ST_DONE) return TRUE;
  if (st == ST_BUSY) {
    e->cycles++;
    if (sh == x->sheet && r == x->r && c == x->c) kmap_put(&e->cyclic, (guint64)sheet_st(e, sh)->idx << 40 | sh_key(r, c), 1);
    return FALSE;
  }
  if (e->depth >= MAX_DEPTH || e->nest > MAX_EVAL_NEST / 2) { e->blocked = (Pos){sh, r, c}; x->abort = TRUE; return FALSE; }
  if (!eval_formula_cell(e, sh, r, c)) { x->abort = TRUE; return FALSE; }
  return TRUE;
}

static V cell_value(Ctx *x, ShSheet *sh, int r, int c, const ShCell *cell) {
  if (x->e->recalc && (cell->flags & (SH_CELL_FORMULA | SH_CELL_SPILL))) {
    guint64 a = sh_key(r, c);
    if ((cell->flags & SH_CELL_FORMULA) || kmap_get(&sheet_st(x->e, sh)->owner, a, &a)) {
      if (!ensure_done(x, sh, KEY_R(a), KEY_C(a))) return x->abort ? (V){0} : v_e(E_REF);
      if (!(cell = sh_cell(sh, r, c))) return (V){0};
    }
  }
  return plain(cell);
}

V x_cell(Ctx *x, ShSheet *sh, int r, int c) {
  const ShCell *cell = x->abort ? NULL : sh_cell(sh, r, c);
  return cell ? cell_value(x, sh, r, c, cell) : (V){0};
}

static guint row_lower(const ShRow *row, int c) {
  guint lo = 0, hi = row->n;
  while (lo < hi) {
    guint mid = (lo + hi) / 2;
    if (row->cells[mid].col < c) lo = mid + 1;
    else hi = mid;
  }
  return lo;
}

static gboolean area_each(Ctx *x, ShSheet *sh, const ShRange *g, EachFn fn, gpointer data) {
  for (int r = g->r1; r <= g->r2 && r < (int)sh->rows->len; r++) {
    const ShRow *row = &g_array_index(sh->rows, ShRow, r);
    if (!row->n) continue;
    for (guint i = row_lower(row, g->c1); i < row->n && row->cells[i].col <= g->c2; i++) {
      const ShCell *cell = &row->cells[i];
      V v;
      if (cell->flags & (SH_CELL_FORMULA | SH_CELL_SPILL)) {
        int c = cell->col;
        guint moved = x->e->moved;
        v = cell_value(x, sh, r, c, cell);
        if (x->abort) return FALSE;
        if (moved != x->e->moved) {
          row = &g_array_index(sh->rows, ShRow, r);
          i = row_lower(row, c);
        }
      } else v = plain(cell);
      if (v.t != SH_EMPTY && !fn(x, &v, FROM_REF, data)) return FALSE;
    }
  }
  return TRUE;
}

void x_each(Ctx *x, const V *v, EachFn fn, gpointer data) {
  if (v->t == V_REF) {
    for (int i = 0; i < v->r->n && !x->abort; i++)
      if (!area_each(x, v->r->a[i].sheet, &v->r->a[i].range, fn, data)) return;
  } else if (v->t == V_ARR) {
    for (gsize i = 0, n = (gsize)v->a->rows * v->a->cols; i < n; i++)
      if (v->a->v[i].t != SH_EMPTY && !fn(x, &v->a->v[i], FROM_ARR, data)) return;
  } else if (v->t != V_MISS) fn(x, v, FROM_ARG, data);
}

double v_count(const V *v) {
  if (v->t == V_ARR) return (double)v->a->rows * v->a->cols;
  if (v->t != V_REF) return 1;
  double n = 0;
  for (int i = 0; i < v->r->n; i++) {
    const ShRange *g = &v->r->a[i].range;
    n += (double)(g->r2 - g->r1 + 1) * (g->c2 - g->c1 + 1);
  }
  return n;
}

static ShRange clamp_whole(Ctx *x, ShRange g) {
  if (g.r2 == SH_MAX_ROWS - 1 || g.c2 == SH_MAX_COLS - 1) {
    int rows = 1, cols = 1;
    for (guint i = 0; i < x->book->sheets->len; i++) {
      ShSheet *sh = x->book->sheets->pdata[i];
      rows = MAX(rows, (int)sh->rows->len);
      if (g.c2 == SH_MAX_COLS - 1)
        for (guint r = 0; r < sh->rows->len; r++) {
          const ShRow *row = &g_array_index(sh->rows, ShRow, r);
          if (row->n) cols = MAX(cols, row->cells[row->n - 1].col + 1);
        }
    }
    if (g.r2 == SH_MAX_ROWS - 1) g.r2 = MAX(g.r1, rows - 1);
    if (g.c2 == SH_MAX_COLS - 1) g.c2 = MAX(g.c1, cols - 1);
  }
  return g;
}

static Arr *area_matrix(Ctx *x, const ShArea *a) {
  ShSheet *sh = a->sheet;
  ShRange g = clamp_whole(x, a->range);
  int rows = g.r2 - g.r1 + 1, cols = g.c2 - g.c1 + 1;
  if ((double)rows * cols > MAX_ARRAY) { x->unsupported = TRUE; return x_arr(x, 1, 1); }
  Arr *m = x_arr(x, rows, cols);
  if (cols <= 4) {
    for (int c = 0; c < cols; c++) {
      ColIx *ix = x_col(x, sh, g.c1 + c, g.r1, g.r2);
      if (ix) for (int r = 0; r < MIN(rows, ix->n); r++) m->v[r * cols + c] = ix->v[r];
      else for (int r = 0; r < rows && g.r1 + r < (int)sh->rows->len; r++) m->v[r * cols + c] = x_cell(x, sh, g.r1 + r, g.c1 + c);
    }
    return m;
  }
  for (int r = 0; r < rows && g.r1 + r < (int)sh->rows->len && !x->abort; r++) {
    const ShRow *row = sh_row(sh, g.r1 + r);
    for (guint i = row_lower(row, g.c1); i < row->n && row->cells[i].col <= g.c2; i++) {
      int c = row->cells[i].col;
      guint moved = x->e->moved;
      m->v[(gsize)r * cols + c - g.c1] = cell_value(x, sh, g.r1 + r, c, &row->cells[i]);
      if (moved != x->e->moved) { row = sh_row(sh, g.r1 + r); i = row_lower(row, c); }
    }
  }
  return m;
}

Arr *x_matrix(Ctx *x, const V *v, V *o) {
  if (v->t == V_ARR) return v->a;
  if (v->t == V_REF) {
    if (v->r->n != 1) { *o = v_e(E_VALUE); return NULL; }
    return area_matrix(x, &v->r->a[0]);
  }
  if (v->t == SH_ERR) { *o = *v; return NULL; }
  Arr *a = x_arr(x, 1, 1);
  if (v->t != V_MISS) a->v[0] = *v;
  return a;
}

gboolean src_init(Ctx *x, const V *v, Src *s, V *o) {
  memset(s, 0, sizeof *s);
  s->x = x;
  if (v->t == V_REF && v->r->n == 1) {
    s->sh = v->r->a[0].sheet;
    s->g = v->r->a[0].range;
    s->rows = s->g.r2 - s->g.r1 + 1;
    s->cols = s->g.c2 - s->g.c1 + 1;
    ShRange g = clamp_whole(x, s->g);
    s->urows = CLAMP((int)s->sh->rows->len - g.r1, 0, s->rows);
    s->ucols = g.c2 - g.c1 + 1;
    return TRUE;
  }
  Arr *a = x_matrix(x, v, o);
  if (!a) return FALSE;
  s->arr = a;
  s->rows = s->urows = a->rows;
  s->cols = s->ucols = a->cols;
  return TRUE;
}

V src_at(const Src *s, int r, int c) {
  return s->arr ? s->arr->v[(gsize)r * s->cols + c] : x_cell(s->x, s->sh, s->g.r1 + r, s->g.c1 + c);
}

guint v_hash(const V *v) {
  if (v->t == SH_STR || v->t == SH_ERR) return text_hash(v->s) * 31 + v->t;
  double d = v->n == 0 ? 0 : v->n;
  guint64 b;
  memcpy(&b, &d, sizeof b);
  return (guint)((b * 0x9E3779B97F4A7C15ull) >> 32) + v->t;
}

gboolean v_same(const V *a, const V *b) {
  if (a->t != b->t) return FALSE;
  return a->t == SH_STR || a->t == SH_ERR ? text_eq(a->s, b->s) : a->n == b->n;
}

ColIx *x_col(Ctx *x, ShSheet *sh, int c, int r1, int r2) {
  Eng *e = x->e;
  r2 = MIN(r2, (int)sh->rows->len - 1);
  if (!e->recalc || r2 - r1 < 32 || x->abort) return NULL;
  guint64 key = (guint64)sheet_st(e, sh)->idx << 34 | (guint64)c << 20 | (guint64)r1;
  ColIx *ix = g_hash_table_lookup(e->colix, &key);
  if (!ix) {
    if (e->colix_cells > 20000000) return NULL;
    ix = g_new0(ColIx, 1);
    *ix = (ColIx){.sh = sh, .c = c, .r1 = r1};
    g_hash_table_insert(e->colix, g_memdup2(&key, sizeof key), ix);
  }
  if (ix->uses++ == 0) return NULL;
  for (int r = r1 + ix->n; r <= r2; r++) {
    guint cyc = e->cycles;
    V v = x_cell(x, sh, r, c);
    if (x->abort || cyc != e->cycles) return NULL;
    if (r < r1 + ix->n) continue;
    if (ix->n == ix->cap) {
      int cap = MAX(64, ix->cap * 2);
      e->colix_cells += cap - ix->cap;
      ix->cap = cap;
      ix->v = g_renew(V, ix->v, ix->cap);
    }
    double d;
    if (v.t == SH_STR && !ix->numtext && str_to_num(v.s, x->book->date1904, &d)) ix->numtext = TRUE;
    ix->v[ix->n++] = v;
  }
  return ix;
}

static void col_link(ColIx *ix, int i) {
  int b = ix->hash[i] & (ix->buckets - 1);
  ix->next[i] = -1;
  if (ix->head[b] < 0) ix->head[b] = i;
  else ix->next[ix->tail[b]] = i;
  ix->tail[b] = i;
}

int col_first(ColIx *ix, const V *key) {
  if (ix->hashed < ix->n) {
    ix->hash = g_renew(guint32, ix->hash, ix->cap);
    ix->next = g_renew(int, ix->next, ix->cap);
    gboolean grow = ix->buckets < ix->n;
    if (grow) {
      ix->buckets = MAX(64, ix->buckets);
      while (ix->buckets < ix->n * 2) ix->buckets *= 2;
      ix->head = g_renew(int, ix->head, ix->buckets);
      ix->tail = g_renew(int, ix->tail, ix->buckets);
      for (int i = 0; i < ix->buckets; i++) ix->head[i] = -1;
    }
    for (int i = ix->hashed; i < ix->n; i++) ix->hash[i] = v_hash(&ix->v[i]);
    for (int i = grow ? 0 : ix->hashed; i < ix->n; i++) col_link(ix, i);
    ix->hashed = ix->n;
  }
  if (!ix->n) return -1;
  guint32 h = v_hash(key);
  for (int i = ix->head[h & (ix->buckets - 1)]; i >= 0; i = ix->next[i])
    if (ix->hash[i] == h && v_same(&ix->v[i], key)) return i;
  return -1;
}

int col_next(ColIx *ix, const V *key, int i) {
  guint32 h = ix->hash[i];
  for (i = ix->next[i]; i >= 0; i = ix->next[i])
    if (ix->hash[i] == h && v_same(&ix->v[i], key)) return i;
  return -1;
}

V x_ref(Ctx *x, ShSheet *sh, ShRange g) {
  Refs *r = x_alloc(x, sizeof(Refs) + sizeof(ShArea));
  r->n = 1;
  r->a[0].sheet = sh;
  r->a[0].range = g;
  V v = {.t = V_REF, .r = r};
  return v;
}

static ShSheet *find_sheet(Ctx *x, const char *name, int *index) {
  for (guint i = 0; i < x->book->sheets->len; i++) {
    ShSheet *sh = x->book->sheets->pdata[i];
    if (!text_eq(sh->name, name)) continue;
    if (!sh->loaded) sh_book_ensure_loaded(x->book, sh, NULL);
    if (index) *index = i;
    return sh;
  }
  return NULL;
}

static int wrap(int v, int max) { v %= max; return v < 0 ? v + max : v; }

static V ref_value(Ctx *x, const FxRef *f) {
  ShRange g = {f->r1, f->c1, f->r2, f->c2};
  if (x->dr || x->dc) {
    if (!(f->abs & A_R1)) g.r1 = wrap(g.r1 + x->dr, SH_MAX_ROWS);
    if (!(f->abs & A_R2)) g.r2 = wrap(g.r2 + x->dr, SH_MAX_ROWS);
    if (!(f->abs & A_C1)) g.c1 = wrap(g.c1 + x->dc, SH_MAX_COLS);
    if (!(f->abs & A_C2)) g.c2 = wrap(g.c2 + x->dc, SH_MAX_COLS);
    if (g.r1 > g.r2) { int t = g.r1; g.r1 = g.r2; g.r2 = t; }
    if (g.c1 > g.c2) { int t = g.c1; g.c1 = g.c2; g.c2 = t; }
  }
  if (!f->sheet) return x_ref(x, x->sheet, g);
  int i, j;
  ShSheet *sh = find_sheet(x, f->sheet, &i);
  if (!sh) return v_e(E_REF);
  if (!f->sheet2) return x_ref(x, sh, g);
  if (!find_sheet(x, f->sheet2, &j)) return v_e(E_REF);
  if (i > j) { int t = i; i = j; j = t; }
  Refs *r = x_alloc(x, sizeof(Refs) + (j - i + 1) * sizeof(ShArea));
  for (; i <= j; i++) {
    sh = x->book->sheets->pdata[i];
    sh_book_ensure_loaded(x->book, sh, NULL);
    r->a[r->n++] = (ShArea){sh, g};
  }
  V v = {.t = V_REF, .r = r};
  return v;
}

static V ext_value(Ctx *x, const FxTok *t) {
  ShArea a;
  if (t->type == T_REF) {
    FxRef f = t->ref;
    f.sheet = NULL;
    V v = ref_value(x, &f);
    a = v.r->a[0];
    if ((a.sheet = sh_ext_sheet(x->book, t->ref.sheet, NULL))) return x_ref(x, a.sheet, a.range);
  } else if (sh_ext_name(x->book, t->ref.sheet, t->str, &a)) return x_ref(x, a.sheet, a.range);
  x->unsupported = TRUE;
  return (V){0};
}

static ShTable *find_table(Ctx *x, const char *name, ShSheet **sheet) {
  for (int load = 0; load < 2; load++)
    for (guint i = 0; i < x->book->sheets->len; i++) {
      ShSheet *sh = x->book->sheets->pdata[i];
      if (name && load && !sh->loaded) sh_book_ensure_loaded(x->book, sh, NULL);
      if (!name && sh != x->sheet) continue;
      for (guint k = 0; k < sh->x->tables->len; k++) {
        ShTable *t = sh->x->tables->pdata[k];
        const ShRange *g = &t->range;
        if (name ? t->name && text_eq(t->name, name) : x->r >= g->r1 && x->r <= g->r2 && x->c >= g->c1 && x->c <= g->c2) {
          *sheet = sh;
          return t;
        }
      }
    }
  return NULL;
}

static V table_value(Ctx *x, const char *name, const TableSpec *s) {
  ShSheet *sh;
  ShTable *t = find_table(x, name, &sh);
  if (!t) return v_e(name ? E_NAME : E_REF);
  ShRange g = t->range;
  const char *want[2] = {s->c1, s->c2};
  int col[2] = {g.c1, g.c2};
  for (int k = 0; k < 2; k++) {
    if (!want[k]) continue;
    guint i = 0;
    while (i < t->cols->len && !text_eq(t->cols->pdata[i], want[k])) i++;
    if (i == t->cols->len || g.c1 + (int)i > g.c2) return v_e(E_REF);
    col[k] = g.c1 + i;
  }
  g.c1 = MIN(col[0], col[1]);
  g.c2 = MAX(col[0], col[1]);
  int d1 = g.r1 + t->header_rows, d2 = g.r2 - t->totals_rows, items = s->items ? s->items : TB_DATA;
  if (items & TB_THIS) {
    if (sh != x->sheet || x->r < d1 || x->r > d2) return v_e(E_VALUE);
    g.r1 = g.r2 = x->r;
    return x_ref(x, sh, g);
  }
  if (items & TB_ALL) return x_ref(x, sh, g);
  if ((items == TB_HEAD && !t->header_rows) || (items == TB_TOTALS && !t->totals_rows)) return v_e(E_REF);
  if (!(items & TB_HEAD)) g.r1 = items & TB_DATA ? d1 : d2 + 1;
  if (!(items & TB_TOTALS)) g.r2 = items & TB_DATA ? d2 : d1 - 1;
  return g.r1 > g.r2 ? v_e(E_REF) : x_ref(x, sh, g);
}

static V eval_node(Ctx *x, const Node *n);

struct FnVal {
  const FnDef *def;
  const Node *node;
  Scope *scope;
  int dr, dc;
  gboolean base, base_old;
};

static V fn_by_name(Ctx *x, const char *name) {
  char up[40];
  g_strlcpy(up, name, sizeof up);
  for (char *s = up; *s; s++) *s = g_ascii_toupper(*s);
  const FnDef *d = strlen(name) < sizeof up ? fx_find(up) : NULL;
  if (!d) return v_e(E_NAME);
  FnVal *f = X_NEW(x, FnVal, 1);
  f->def = d;
  return (V){.t = V_FN, .f = f};
}

static V name_value(Ctx *x, const char *name, const char *sheet) {
  if (!sheet) for (const Scope *s = x->scope; s; s = s->up) if (text_eq(s->name, name)) return s->val;
  int home = -2;
  if (sheet) { if (!find_sheet(x, sheet, &home)) return v_e(E_REF); }
  else for (guint i = 0; i < x->book->sheets->len; i++) if (x->book->sheets->pdata[i] == x->sheet) home = i;
  const ShName *best = NULL;
  for (guint i = 0; i < x->book->names->len; i++) {
    const ShName *k = x->book->names->pdata[i];
    if ((k->sheet == -1 || k->sheet == home) && (!best || k->sheet != -1) && k->name && text_eq(k->name, name)) best = k;
  }
  if (!best) {
    static const TableSpec data = {0};
    ShSheet *sh;
    if (!sheet && find_table(x, name, &sh)) return table_value(x, name, &data);
    return sheet ? v_e(E_NAME) : fn_by_name(x, name);
  }
  Node *d = x->e->names ? g_hash_table_lookup(x->e->names, best) : NULL;
  if (!d) {
    d = parse(&x->e->perm, best->formula ? best->formula : "", NULL);
    if (d && x->e->names) g_hash_table_insert(x->e->names, (gpointer)best, d);
  }
  if (!d || x->e->name_depth > 40) { x->unsupported = TRUE; return (V){0}; }
  Ctx y = *x;
  y.dr = x->r; y.dc = x->c;
  y.scope = NULL;
  y.base = y.base_old = y.arr = y.old = TRUE;
  x->e->name_depth++;
  V v = eval_node(&y, d);
  x->e->name_depth--;
  x->abort = y.abort;
  x->unsupported = y.unsupported;
  x->needed |= y.needed;
  return v;
}

static gboolean one_area(const V *v) { return v->t == V_REF && v->r->n == 1; }

gboolean x_parse_ref(Ctx *x, const char *s, gboolean a1, V *o) {
  if (!a1) {
    const char *bang = strrchr(s, '!');
    GString *g = g_string_new(NULL);
    if (bang) g_string_append_len(g, s, bang + 1 - s);
    const char *p = bang ? bang + 1 : s;
    gboolean ok = TRUE;
    for (int part = 0; part < 2 && ok; part++) {
      int rc[2] = {-1, -1};
      for (int k = 0; k < 2 && ok; k++) {
        if (g_ascii_toupper(*p) != "RC"[k]) continue;
        p++;
        char *end;
        if (*p == '[') {
          long d = strtol(p + 1, &end, 10);
          if (end == p + 1 || *end != ']' || labs(d) > SH_MAX_ROWS) { ok = FALSE; break; }
          rc[k] = (k ? x->c : x->r) + (int)d;
          p = end + 1;
        } else if (g_ascii_isdigit(*p)) {
          long d = strtol(p, &end, 10);
          rc[k] = (int)CLAMP(d, 0, SH_MAX_ROWS + 1) - 1;
          p = end;
        } else rc[k] = k ? x->c : x->r;
        if (rc[k] < 0 || rc[k] >= (k ? SH_MAX_COLS : SH_MAX_ROWS)) ok = FALSE;
      }
      if (rc[0] < 0 && rc[1] < 0) ok = FALSE;
      if (!ok) break;
      char cn[8] = "";
      if (rc[1] >= 0) sh_col_name(rc[1], cn);
      if (rc[0] < 0) g_string_append_printf(g, part ? "$%s" : "$%s:$%s", cn, cn);
      else if (rc[1] < 0) g_string_append_printf(g, part ? "$%d" : "$%d:$%d", rc[0] + 1, rc[0] + 1);
      else g_string_append_printf(g, "$%s$%d", cn, rc[0] + 1);
      if (*p != ':' || part) break;
      p++;
      char *colon = strchr(g->str + (bang ? bang + 1 - s : 0), ':');
      if (colon) g_string_truncate(g, colon - g->str);
      g_string_append_c(g, ':');
    }
    ok = ok && !*p;
    s = x_take(x, g);
    if (!ok) { *o = v_e(E_REF); return FALSE; }
  }
  gboolean unknown = FALSE;
  Node *d = parse(&x->e->tmp, s, &unknown);
  if (d && unknown) { x->unsupported = TRUE; return FALSE; }
  if (d && (d->kind == N_REF || d->kind == N_NAME || d->kind == N_TABLE || d->kind == N_SPILL || d->kind == N_RANGE)) {
    int dr = x->dr, dc = x->dc;
    Scope *sc = x->scope;
    x->dr = x->dc = 0;
    x->scope = NULL;
    V v = eval_node(x, d);
    x->dr = dr; x->dc = dc;
    x->scope = sc;
    if (one_area(&v)) { *o = v; return TRUE; }
  }
  *o = v_e(E_REF);
  return FALSE;
}

V x_scalar(Ctx *x, V v) {
  if (v.t == V_MISS) return (V){0};
  if (v.t == V_FN) return v_e(E_CALC);
  if (v.t == V_ARR) return v.a->v[0];
  if (v.t != V_REF) return v;
  if (v.r->n != 1) return v_e(E_VALUE);
  const ShRange *g = &v.r->a[0].range;
  int r, c;
  if (g->r1 == g->r2) r = g->r1;
  else if (x->r >= g->r1 && x->r <= g->r2) r = x->r;
  else return v_e(E_VALUE);
  if (g->c1 == g->c2) c = g->c1;
  else if (x->c >= g->c1 && x->c <= g->c2) c = x->c;
  else return v_e(E_VALUE);
  return x_cell(x, v.r->a[0].sheet, r, c);
}

static V elements(Ctx *x, V v) {
  if (v.t == V_FN || v.t == V_MISS) return x_scalar(x, v);
  if (v.t == V_REF) {
    const ShRange *g = &v.r->a[0].range;
    if (v.r->n != 1) return v_e(E_VALUE);
    if ((g->r1 == g->r2 && g->c1 == g->c2) || !x->arr) return x_scalar(x, v);
    if (!x->old) x->needed = TRUE;
    v = v_arr(area_matrix(x, &v.r->a[0]));
  }
  return v;
}

static V at_broadcast(const V *v, int r, int c) {
  if (v->t != V_ARR) return *v;
  if (v->a->rows == 1) r = 0;
  if (v->a->cols == 1) c = 0;
  return r < v->a->rows && c < v->a->cols ? v->a->v[(gsize)r * v->a->cols + c] : v_e(E_NA);
}

static V bin_op(Ctx *x, char op, const V *a, const V *b) {
  if (a->t == SH_NUM && b->t == SH_NUM) {
    double p = a->n, q = b->n;
    switch (op) {
    case '+': return v_n(p + q);
    case '-': return v_n(p - q);
    case '*': return v_n(p * q);
    default: break;
    }
  }
  if (a->t == SH_ERR) return *a;
  if (b->t == SH_ERR) return *b;
  if (op == '&') {
    const char *e, *p = to_str(x, a, &e), *q = to_str(x, b, &e);
    gsize np = strlen(p), nq = strlen(q);
    char *s = x_alloc(x, np + nq + 1);
    memcpy(s, p, np);
    memcpy(s + np, q, nq);
    return v_s(s);
  }
  if (strchr("=n<>lg", op)) {
    int c = v_cmp(a, b);
    return v_b(op == '=' ? c == 0 : op == 'n' ? c != 0 : op == '<' ? c < 0 : op == '>' ? c > 0 : op == 'l' ? c <= 0 : c >= 0);
  }
  double p = 0, q = 0;
  const char *e = to_num(a, x->book->date1904, &p);
  if (!e && op != 'm' && op != '%') e = to_num(b, x->book->date1904, &q);
  if (e) return v_e(e);
  switch (op) {
  case '+': return v_n(p + q);
  case '-': return v_n(p - q);
  case '*': return v_n(p * q);
  case '/': return q == 0 ? v_e(E_DIV0) : v_n(p / q);
  case '^': return p == 0 && q <= 0 ? v_e(q == 0 ? E_NUM : E_DIV0) : v_n(pow(p, q));
  case 'm': return v_n(-p);
  default: return v_n(p / 100);
  }
}

static V eval_bin(Ctx *x, const Node *n) {
  V a = elements(x, eval_node(x, n->a[0])), b = {0};
  if (n->n > 1) b = elements(x, eval_node(x, n->a[1]));
  if (x->abort || x->unsupported) return (V){0};
  if (a.t != V_ARR && b.t != V_ARR) return bin_op(x, n->op, &a, &b);
  int rows = MAX(a.t == V_ARR ? a.a->rows : 1, b.t == V_ARR ? b.a->rows : 1);
  int cols = MAX(a.t == V_ARR ? a.a->cols : 1, b.t == V_ARR ? b.a->cols : 1);
  if ((double)rows * cols > MAX_ARRAY) { x->unsupported = TRUE; return (V){0}; }
  Arr *o = x_arr(x, rows, cols);
  for (int r = 0; r < rows; r++)
    for (int c = 0; c < cols; c++) {
      V p = at_broadcast(&a, r, c), q = at_broadcast(&b, r, c);
      o->v[(gsize)r * cols + c] = bin_op(x, n->op, &p, &q);
    }
  return v_arr(o);
}

static char spec_at(const FnDef *f, int i) {
  const char *group = strchr(f->spec, '(');
  int len = group ? (int)(group - f->spec) : (int)strlen(f->spec);
  if (i < len) return f->spec[i];
  if (!group) return len ? f->spec[len - 1] : 'r';
  return group[1 + (i - len) % (strlen(group) - 2)];
}

static V first_value(Ctx *x, V v) {
  if (v.t == V_REF) return x_cell(x, v.r->a[0].sheet, v.r->a[0].range.r1, v.r->a[0].range.c1);
  return x_scalar(x, v);
}

void fx_call(Ctx *x, const FnDef *f, int n, V *a, V *o) {
  int rows = 1, cols = 1;
  gboolean lift = FALSE;
  for (int i = 0; i < n && !(f->flags & FX_HOF); i++) if (a[i].t == V_FN) { *o = v_e(E_VALUE); return; }
  for (int i = 0; i < n; i++) {
    if (spec_at(f, i) != 's' || a[i].t < V_ARR || a[i].t == V_FN) continue;
    a[i] = elements(x, a[i]);
    if (a[i].t != V_ARR) continue;
    lift = TRUE;
    rows = MAX(rows, a[i].a->rows);
    cols = MAX(cols, a[i].a->cols);
  }
  if (x->abort || x->unsupported) return;
  if (!lift) { f->fn(x, n, a, o); return; }
  if ((double)rows * cols > MAX_ARRAY) { x->unsupported = TRUE; return; }
  Arr *m = x_arr(x, rows, cols);
  V *k = X_NEW(x, V, n);
  for (int r = 0; r < rows; r++)
    for (int c = 0; c < cols && !x->abort && !x->unsupported; c++) {
      for (int i = 0; i < n; i++) k[i] = spec_at(f, i) == 's' ? at_broadcast(&a[i], r, c) : a[i];
      V v = {0};
      f->fn(x, n, k, &v);
      m->v[(gsize)r * cols + c] = first_value(x, v);
    }
  *o = v_arr(m);
}

static V eval_arg(Ctx *x, const Node *n, char cls) {
  gboolean arr = x->arr, old = x->old;
  if (cls == 'a') x->arr = x->old = TRUE;
  V v = eval_node(x, n);
  x->arr = arr; x->old = old;
  return v;
}

static V eval_let(Ctx *x, const Node *n) {
  Scope *save = x->scope;
  if (n->n % 2 == 0) { x->unsupported = TRUE; return (V){0}; }
  for (int i = 0; i + 1 < n->n; i += 2) {
    if (n->a[i]->kind != N_NAME) { x->unsupported = TRUE; break; }
    Scope *s = X_NEW(x, Scope, 1);
    s->name = n->a[i]->t->str;
    s->val = eval_node(x, n->a[i + 1]);
    s->up = x->scope;
    x->scope = s;
  }
  V v = eval_node(x, n->a[n->n - 1]);
  x->scope = save;
  return v;
}

static const char *param_name(const Node *n, gboolean *optional) {
  *optional = n->kind == N_TABLE && !n->t->str;
  return n->kind == N_NAME && !n->t->ref.sheet ? n->t->str : *optional ? n->t->spec : NULL;
}

static V eval_lambda(Ctx *x, const Node *n) {
  gboolean opt;
  for (int i = 0; i + 1 < n->n; i++) if (!param_name(n->a[i], &opt)) { x->unsupported = TRUE; return (V){0}; }
  FnVal *f = X_NEW(x, FnVal, 1);
  *f = (FnVal){NULL, n, x->scope, x->dr, x->dc, x->base, x->base_old};
  return (V){.t = V_FN, .f = f};
}

int x_arity(const V *f) { return f->t != V_FN ? 0 : f->f->def ? f->f->def->min : f->f->node->n - 1; }

V x_single(Ctx *x, V v) {
  if (v.t == V_REF && one_area(&v) && v.r->a[0].range.r1 == v.r->a[0].range.r2 && v.r->a[0].range.c1 == v.r->a[0].range.c2) return x_scalar(x, v);
  return v.t >= V_ARR ? v_e(E_CALC) : x_scalar(x, v);
}

V x_call(Ctx *x, const V *fv, int n, V *a) {
  if (fv->t != V_FN) return fv->t == SH_ERR ? *fv : v_e(E_VALUE);
  const FnVal *f = fv->f;
  V v = {0};
  if (f->def) {
    if (n < f->def->min || n > f->def->max) return v_e(E_VALUE);
    fx_call(x, f->def, n, a, &v);
    return v;
  }
  int np = f->node->n - 1;
  if (n > np) return v_e(E_VALUE);
  Eng *e = x->e;
  if (++e->calls > MAX_CALLS || e->fn_depth >= MAX_FN_DEPTH || e->nest > MAX_EVAL_NEST - 100) return v_e(E_NUM);
  ArMark m = ar_mark(&e->tmp);
  Ctx y = *x;
  y.scope = f->scope;
  y.dr = f->dr; y.dc = f->dc;
  y.base = y.arr = f->base;
  y.base_old = y.old = f->base_old;
  for (int i = 0; i < np; i++) {
    gboolean opt;
    Scope *s = X_NEW(x, Scope, 1);
    s->name = param_name(f->node->a[i], &opt);
    s->val = i < n ? a[i] : (V){.t = V_MISS};
    if (i >= n && !opt) return v_e(E_VALUE);
    s->up = y.scope;
    y.scope = s;
  }
  e->fn_depth++;
  v = eval_node(&y, f->node->a[np]);
  e->fn_depth--;
  x->abort = y.abort;
  x->unsupported = y.unsupported;
  x->needed |= y.needed;
  if (x->abort || x->unsupported) return (V){0};
  if (v.t == SH_NUM || v.t == SH_BOOL || v.t == SH_EMPTY) ar_release(&e->tmp, m);
  else if (v.t == SH_STR) {
    char *keep = g_strdup(v.s);
    ar_release(&e->tmp, m);
    v = v_s(ar_strndup(&e->tmp, keep, strlen(keep)));
    g_free(keep);
  }
  return v;
}

static V call_args(Ctx *x, const V *f, int n, Node *const *args) {
  V *a = X_NEW(x, V, n + 1);
  for (int i = 0; i < n; i++) {
    a[i] = eval_node(x, args[i]);
    if (x->abort || x->unsupported) return (V){0};
  }
  return x_call(x, f, n, a);
}

static V eval_lazy(Ctx *x, const Node *n) {
  const char *f = n->fn->name;
  if (!strcmp(f, "LET")) return eval_let(x, n);
  if (!strcmp(f, "LAMBDA")) return eval_lambda(x, n);
  gboolean arr = x->arr, old = x->old;
  x->arr = x->base; x->old = x->base_old;
  V o = {0}, first = {0};
  int i = 0;
  gboolean b = FALSE, lift = FALSE;
  const char *e = NULL;
#define SCALAR(var, k) \
    V var = elements(x, eval_node(x, n->a[k])); \
    if (x->abort || x->unsupported) goto out; \
    if (var.t == V_ARR) { lift = TRUE; goto out; }
  if (!strcmp(f, "IF")) {
    SCALAR(c, 0);
    if ((e = to_bool(&c, &b))) o = v_e(e);
    else if (b || n->n > 2) o = eval_node(x, n->a[b ? 1 : 2]);
    else o = v_b(FALSE);
  } else if (!strcmp(f, "IFERROR") || !strcmp(f, "IFNA")) {
    SCALAR(c, 0);
    o = c;
    if (c.t == SH_ERR && (f[2] == 'E' || !strcmp(c.s, E_NA))) o = eval_node(x, n->a[1]);
  } else if (!strcmp(f, "IFS")) {
    if (n->n % 2) { x->unsupported = TRUE; goto out; }
    for (o = v_e(E_NA); i + 1 < n->n; i += 2) {
      SCALAR(c, i);
      if ((e = to_bool(&c, &b))) { o = v_e(e); break; }
      if (b) { o = eval_node(x, n->a[i + 1]); break; }
    }
  } else if (!strcmp(f, "SWITCH")) {
    SCALAR(k, 0);
    first = k;
    if (first.t == SH_ERR) { o = first; goto out; }
    for (i = 1; i + 1 < n->n; i += 2) {
      SCALAR(c, i);
      if (c.t == SH_ERR) { o = c; goto out; }
      if (c.t != SH_EMPTY && first.t != SH_EMPTY && c.t != first.t) continue;
      if (!v_cmp(&c, &first)) { o = eval_node(x, n->a[i + 1]); goto out; }
    }
    o = i < n->n ? eval_node(x, n->a[i]) : v_e(E_NA);
  } else {
    SCALAR(c, 0);
    double d = 0;
    if ((e = to_num(&c, x->book->date1904, &d))) o = v_e(e);
    else if (d < 1 || d >= n->n) o = v_e(E_VALUE);
    else o = eval_node(x, n->a[(int)d]);
  }
#undef SCALAR
out:
  if (lift && !x->abort && !x->unsupported) {
    if (!x->arr) x->arr = x->old = TRUE;
    V *a = X_NEW(x, V, n->n);
    for (i = 0; i < n->n; i++) a[i] = eval_node(x, n->a[i]);
    if (!x->abort && !x->unsupported) fx_call(x, n->fn, n->n, a, &o);
  }
  if (o.t == V_MISS) o = v_n(0);
  x->arr = arr; x->old = old;
  return o;
}

static V eval_func(Ctx *x, const Node *n) {
  const FnDef *f = n->fn;
  if (!f) {
    V v = name_value(x, n->t->str, NULL);
    if (x->abort || x->unsupported) return v;
    if (v.t != V_FN || v.f->def) { x->unsupported = TRUE; return (V){0}; }
    return call_args(x, &v, n->n, n->a);
  }
  if (f->flags & FX_DYN) x->needed = TRUE;
  if (f->flags & FX_LAZY) return eval_lazy(x, n);
  V local[8], *a = n->n <= 8 ? local : X_NEW(x, V, n->n), o = {0};
  for (int i = 0; i < n->n; i++) {
    a[i] = eval_arg(x, n->a[i], spec_at(f, i));
    if (x->abort || x->unsupported) return o;
  }
  fx_call(x, f, n->n, a, &o);
  return o;
}

static V isect(Ctx *x, const V *a, const V *b) {
  Refs *r = x_alloc(x, sizeof(Refs) + (gsize)a->r->n * b->r->n * sizeof(ShArea));
  for (int i = 0; i < a->r->n; i++)
    for (int j = 0; j < b->r->n; j++) {
      const ShArea *p = &a->r->a[i], *q = &b->r->a[j];
      ShRange g = {MAX(p->range.r1, q->range.r1), MAX(p->range.c1, q->range.c1),
                   MIN(p->range.r2, q->range.r2), MIN(p->range.c2, q->range.c2)};
      if (p->sheet == q->sheet && g.r1 <= g.r2 && g.c1 <= g.c2) r->a[r->n++] = (ShArea){p->sheet, g};
    }
  V v = {.t = V_REF, .r = r};
  return r->n ? v : v_e(E_NULL);
}

static V spill_ref(Ctx *x, const V *v) {
  if (v->t != V_REF) return v->t == SH_ERR ? *v : v_e(E_REF);
  ShSheet *sh = v->r->a[0].sheet;
  int r = v->r->a[0].range.r1, c = v->r->a[0].range.c1;
  ShCell *cell = sh_cell(sh, r, c);
  if (!one_area(v) || !cell || !(cell->flags & SH_CELL_FORMULA)) return v_e(E_REF);
  if (x->e->recalc && !ensure_done(x, sh, r, c)) return v_e(E_REF);
  if (!(cell = sh_cell(sh, r, c))) return v_e(E_REF);
  if (cell->type == SH_ERR && !strcmp(cell->v.str, E_SPILL)) return v_e(E_REF);
  const ShRange *g = sh_array_ref(sh, r, c);
  if (!g && !(cell->flags & SH_CELL_DYN)) return v_e(E_REF);
  return x_ref(x, sh, g ? *g : (ShRange){r, c, r, c});
}

static V eval_node(Ctx *x, const Node *n) {
  V v = {0};
  if (x->abort || x->unsupported) return v;
  if (n->kind == N_VALUE) return n->val;
  if (x->e->nest > MAX_EVAL_NEST) { x->unsupported = TRUE; return v; }
  x->e->nest++;
  switch (n->kind) {
  case N_REF:
    v = n->t->ref.ext ? ext_value(x, n->t) : ref_value(x, &n->t->ref);
    break;
  case N_NAME:
    v = n->t->ref.ext ? ext_value(x, n->t) : name_value(x, n->t->str, n->t->ref.sheet);
    break;
  case N_TABLE: v = table_value(x, n->t->str, &n->spec); break;
  case N_FUNC: v = eval_func(x, n); break;
  case N_CALL: {
    V f = eval_node(x, n->a[0]);
    if (!x->abort && !x->unsupported) v = call_args(x, &f, n->n - 1, n->a + 1);
    break;
  }
  case N_BIN: v = eval_bin(x, n); break;
  case N_AT: v = x_scalar(x, eval_node(x, n->a[0])); break;
  case N_SPILL: v = eval_node(x, n->a[0]); v = spill_ref(x, &v); break;
  case N_UNION: {
    int cnt = 0;
    V *a = X_NEW(x, V, n->n);
    for (int i = 0; i < n->n; i++) {
      a[i] = eval_node(x, n->a[i]);
      if (x->abort || x->unsupported) goto out;
      if (a[i].t != V_REF) { v = a[i].t == SH_ERR ? a[i] : v_e(E_VALUE); goto out; }
      cnt += a[i].r->n;
    }
    Refs *r = x_alloc(x, sizeof(Refs) + cnt * sizeof(ShArea));
    for (int i = 0; i < n->n; i++)
      for (int k = 0; k < a[i].r->n; k++) r->a[r->n++] = a[i].r->a[k];
    v.t = V_REF;
    v.r = r;
    break;
  }
  default: {
    V a = eval_node(x, n->a[0]), b = eval_node(x, n->a[1]);
    if (x->abort || x->unsupported) break;
    if (a.t == SH_ERR) v = a;
    else if (b.t == SH_ERR) v = b;
    else if (a.t != V_REF || b.t != V_REF) v = v_e(E_VALUE);
    else if (n->kind == N_ISECT) v = isect(x, &a, &b);
    else {
      const ShArea *p = &a.r->a[0], *q = &b.r->a[0];
      const ShRange *g = &p->range, *h = &q->range;
      gboolean same = p->sheet == q->sheet || (n->a[1]->kind == N_REF && !n->a[1]->t->ref.sheet);
      if (!one_area(&a) || !one_area(&b) || !same) v = v_e(E_VALUE);
      else v = x_ref(x, p->sheet, (ShRange){MIN(g->r1, h->r1), MIN(g->c1, h->c1), MAX(g->r2, h->r2), MAX(g->c2, h->c2)});
    }
  }
  }
out:
  x->e->nest--;
  return v;
}

static V eval_root(Ctx *x, const Node *n) {
  V v = eval_node(x, n);
  if (n->kind == N_BIN && (n->op == '-' || n->op == '+') && v.t == SH_NUM && v.n != 0 && fabs(v.n) < 1e-14) {
    const Node *r = n->a[1];
    V b = r->kind == N_VALUE || r->kind == N_REF ? x_scalar(x, eval_node(x, r)) : (V){0};
    if (b.t == SH_NUM && fabs(v.n) < fabs(b.n) * 1e-15) v.n = 0;
  }
  return v;
}

static void store(Eng *e, ShCell *cell, V v) {
  if (v.t == SH_STR || v.t == SH_ERR) {
    cell->v.str = sh_intern(e->book, v.s);
    cell->type = v.t;
  } else {
    cell->type = v.t == SH_BOOL ? SH_BOOL : SH_NUM;
    cell->v.num = v.t == SH_BOOL || v.t == SH_NUM ? v.n : 0;
  }
}

static void store_at(Eng *e, ShSheet *sh, int r, int c, V v) {
  ShCell *cell = sh_cell(sh, r, c);
  if (cell) store(e, cell, v);
}

static void unspill(Eng *e, ShSheet *sh, int r, int c, const ShRange *old, const ShRange *now) {
  SheetSt *s = sheet_st(e, sh);
  for (int i = old->r1; i <= MIN(old->r2, (int)sh->rows->len - 1); i++) {
    ShRow *row = sh_row(sh, i);
    for (guint j = row_lower(row, old->c1); j < row->n && row->cells[j].col <= old->c2; j++) {
      ShCell *q = &row->cells[j];
      guint64 o;
      if (now && i >= now->r1 && i <= now->r2 && q->col >= now->c1 && q->col <= now->c2) continue;
      if (!(q->flags & SH_CELL_SPILL) || !kmap_get(&s->owner, sh_key(i, q->col), &o) || o != sh_key(r, c)) continue;
      q->type = SH_EMPTY;
      q->v.num = 0;
      q->flags &= ~SH_CELL_SPILL;
      e->changed = TRUE;
    }
  }
}

static gboolean can_spill(Eng *e, ShSheet *sh, int r, int c, const ShRange *g) {
  if (g->r2 >= SH_MAX_ROWS || g->c2 >= SH_MAX_COLS) return FALSE;
  SheetSt *s = sheet_st(e, sh);
  for (int i = g->r1; i <= MIN(g->r2, (int)sh->rows->len - 1); i++) {
    const ShRow *row = sh_row(sh, i);
    for (guint j = row_lower(row, g->c1); j < row->n && row->cells[j].col <= g->c2; j++) {
      const ShCell *q = &row->cells[j];
      guint64 o;
      if (i == r && q->col == c) continue;
      if (q->flags & SH_CELL_FORMULA) return FALSE;
      if (q->flags & SH_CELL_SPILL) {
        if (kmap_get(&s->owner, sh_key(i, q->col), &o) && o != sh_key(r, c)) return FALSE;
      } else if (q->type != SH_EMPTY) return FALSE;
    }
  }
#define HITS(m) ((m)->r1 <= g->r2 && (m)->r2 >= g->r1 && (m)->c1 <= g->c2 && (m)->c2 >= g->c1)
  for (guint i = 0; i < sh->merges->len; i++) if (HITS(&g_array_index(sh->merges, ShRange, i))) return FALSE;
  for (guint i = 0; i < sh->x->tables->len; i++) if (HITS(&((ShTable *)sh->x->tables->pdata[i])->range)) return FALSE;
#undef HITS
  return TRUE;
}

static void fill(Eng *e, ShSheet *sh, int r, int c, const ShRange *g, const V *v, gboolean fixed) {
  SheetSt *s = sheet_st(e, sh);
  e->moved++;
  for (int i = g->r1; i <= g->r2; i++)
    for (int j = g->c1; j <= g->c2; j++) {
      V k = fixed ? at_broadcast(v, i - r, j - c) : v->a->v[(gsize)(i - r) * v->a->cols + j - c];
      if (i == r && j == c) { store_at(e, sh, r, c, k); continue; }
      ShCell *cell = sh_cell_ensure(sh, i, j);
      if (cell->flags & SH_CELL_FORMULA) continue;
      if (!(cell->flags & SH_CELL_SPILL)) { cell->flags |= SH_CELL_SPILL; e->changed = TRUE; }
      kmap_put(&s->owner, sh_key(i, j), sh_key(r, c));
      store(e, cell, k);
    }
}

static void store_result(Ctx *x, V v) {
  Eng *e = x->e;
  ShSheet *sh = x->sheet;
  int r = x->r, c = x->c;
  guint8 flags = sh_cell(sh, r, c)->flags;
  const ShRange *ref = sh_array_ref(sh, r, c);
  ShRange own = {r, c, r, c}, old = ref ? *ref : own;
  if (!(flags & (SH_CELL_ARRAY | SH_CELL_DYN))) { store_at(e, sh, r, c, x_scalar(x, v)); return; }
  v = elements(x, v);
  if (x->abort || x->unsupported) return;
  if (!(flags & SH_CELL_DYN)) {
    if (old.r1 != r || old.c1 != c || old.r2 < r || old.c2 < c || old.r2 >= SH_MAX_ROWS || old.c2 >= SH_MAX_COLS) old = own;
    if (!ref) sh_set_array(sh, r, c, own);
    fill(e, sh, r, c, &old, &v, TRUE);
    return;
  }
  ShRange now = own;
  if (v.t == V_ARR) {
    now.r2 = r + v.a->rows - 1;
    now.c2 = c + v.a->cols - 1;
    if (!can_spill(e, sh, r, c, &now)) { v = v_e(E_SPILL); now = own; x->needed = TRUE; }
  }
  if (ref) unspill(e, sh, r, c, &old, &now);
  if (v.t == V_ARR || x->needed) sh_set_array(sh, r, c, now);
  else if (flags & SH_CELL_ARRAY) {
    guint64 k = sh_key(r, c);
    sh_cell(sh, r, c)->flags &= ~SH_CELL_ARRAY;
    g_hash_table_remove(sh->arrays, &k);
  }
  if (v.t == V_ARR) fill(e, sh, r, c, &now, &v, FALSE);
  else store_at(e, sh, r, c, v);
}

static gboolean eval_formula_cell(Eng *e, ShSheet *sh, int r, int c) {
  const char *f = sh_formula(sh, r, c);
  const ShCell *cell = sh_cell(sh, r, c);
  guint64 hit;
  if (!f || !cell) { set_state(e, sh, r, c, ST_DONE); return TRUE; }
  set_state(e, sh, r, c, ST_BUSY);
  guint8 fl = cell->flags;
  gboolean arr = (fl & (SH_CELL_ARRAY | SH_CELL_DYN)) != 0, old = arr && !(fl & SH_CELL_DYN);
  Ctx x = {.e = e, .book = e->book, .sheet = sh, .r = r, .c = c, .base = arr, .base_old = old, .arr = arr, .old = old};
  ArMark m = ar_mark(&e->tmp);
  int nest = e->nest;
  if ((fl & SH_CELL_DYN) && kmap_get(&e->cyclic, (guint64)sheet_st(e, sh)->idx << 40 | sh_key(r, c), &hit)) {
    x.needed = TRUE;
    store_result(&x, v_e(E_REF));
  } else {
    e->depth++;
    Node *root = parse(&e->tmp, f, NULL);
    V v = root ? eval_root(&x, root) : (V){0};
    if (root && !x.abort && !x.unsupported) store_result(&x, v);
    e->depth--;
  }
  e->nest = nest;
  ar_release(&e->tmp, m);
  set_state(e, sh, r, c, x.abort ? ST_NEW : ST_DONE);
  return !x.abort;
}

static void compute(Eng *e, Pos start, GArray *stack) {
  if (get_state(e, start.sh, start.r, start.c) == ST_DONE) return;
  g_array_append_val(stack, start);
  while (stack->len) {
    Pos top = g_array_index(stack, Pos, stack->len - 1);
    if (get_state(e, top.sh, top.r, top.c) == ST_DONE || eval_formula_cell(e, top.sh, top.r, top.c)) {
      g_array_set_size(stack, stack->len - 1);
      continue;
    }
    set_state(e, top.sh, top.r, top.c, ST_BUSY);
    g_array_append_val(stack, e->blocked);
  }
}

static void recalc_sheet(Eng *e, ShSheet *sh, GArray *stack) {
  GHashTableIter it;
  gpointer key;
  g_hash_table_iter_init(&it, sh->formulas);
  while (g_hash_table_iter_next(&it, &key, NULL)) {
    guint64 k = *(guint64 *)key;
    compute(e, (Pos){sh, KEY_R(k), KEY_C(k)}, stack);
  }
}

static void recalc(ShBook *book) {
  Eng e;
  eng_init(&e, book, TRUE);
  GArray *stack = g_array_new(FALSE, FALSE, sizeof(Pos));
  for (int pass = 0; pass < 8; pass++) {
    e.changed = FALSE;
    gboolean more = TRUE;
    while (more) {
      more = FALSE;
      for (guint i = 0; i < book->sheets->len; i++) {
        ShSheet *sh = book->sheets->pdata[i];
        if (!sh->loaded) continue;
        SheetSt *s = sheet_st(&e, sh);
        if (s->done) continue;
        s->done = more = TRUE;
        recalc_sheet(&e, sh, stack);
      }
    }
    if (!e.changed) break;
    eng_reset(&e);
  }
  g_array_free(stack, TRUE);
  eng_free(&e);
}

static gboolean table_cell(Eng *e, ShSheet *sh, const ShDataTable *t, int r, int c, GArray *stack, gboolean *changed) {
  struct { int r, c, from_r, from_c; ShCell was; gboolean had; } in[2];
  int n = 0, fr = t->ref.r1 - 1, fc = t->ref.c1 - 1;
  if (t->two) {
    in[n].r = t->r1; in[n].c = t->c1; in[n].from_r = t->ref.r1 - 1; in[n++].from_c = c;
    in[n].r = t->r2; in[n].c = t->c2; in[n].from_r = r; in[n++].from_c = t->ref.c1 - 1;
  } else if (t->row) { in[0].r = t->r1; in[0].c = t->c1; in[0].from_r = t->ref.r1 - 1; in[0].from_c = c; n = 1; fr = r; }
  else { in[0].r = t->r1; in[0].c = t->c1; in[0].from_r = r; in[0].from_c = t->ref.c1 - 1; n = 1; fc = c; }
  if (fr < 0 || fc < 0) return FALSE;
  V val[2];
  for (int i = 0; i < n; i++) {
    const ShCell *v = sh_cell(sh, in[i].from_r, in[i].from_c);
    val[i] = v ? plain(v) : (V){0};
  }
  for (int i = 0; i < n; i++) {
    in[i].had = sh_cell(sh, in[i].r, in[i].c) != NULL;
    ShCell *cell = sh_cell_ensure(sh, in[i].r, in[i].c);
    in[i].was = *cell;
    cell->flags = 0;
    cell->type = val[i].t;
    if (val[i].t == SH_STR || val[i].t == SH_ERR) cell->v.str = val[i].s; else cell->v.num = val[i].n;
  }
  eng_reset(e);
  compute(e, (Pos){sh, fr, fc}, stack);
  const ShCell *f = sh_cell(sh, fr, fc);
  V res = f ? plain(f) : (V){0};
  for (int i = n; i > 0; i--) {
    if (in[i - 1].had) *sh_cell(sh, in[i - 1].r, in[i - 1].c) = in[i - 1].was;
    else sh_cell_remove(sh, in[i - 1].r, in[i - 1].c);
  }
  ShCell *out = sh_cell_ensure(sh, r, c);
  V old = plain(out);
  if (old.t != res.t || (res.t == SH_STR || res.t == SH_ERR ? strcmp(old.s, res.s) != 0 : old.n != res.n)) { store(e, out, res); *changed = TRUE; }
  return TRUE;
}

void sh_recalc(ShBook *book) {
  if (!book) return;
  recalc(book);
  gboolean changed = FALSE, any = FALSE;
  gint64 until = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
  Eng e;
  GArray *stack = NULL;
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    if (!sh->loaded || !sh->x->dtables) continue;
    if (!any) { eng_init(&e, book, TRUE); stack = g_array_new(FALSE, FALSE, sizeof(Pos)); any = TRUE; }
    for (guint k = 0; k < sh->x->dtables->len; k++) {
      const ShDataTable t = g_array_index(sh->x->dtables, ShDataTable, k);
      if (t.del1 || (t.two && (t.del2 || t.r2 < 0))) continue;
      for (int r = t.ref.r1; r <= t.ref.r2; r++)
        for (int c = t.ref.c1; c <= t.ref.c2; c++)
          if (g_get_monotonic_time() > until || !table_cell(&e, sh, &t, r, c, stack, &changed)) goto done;
    }
  }
done:
  if (!any) return;
  g_array_free(stack, TRUE);
  eng_free(&e);
  recalc(book);
}

void sh_value_clear(ShValue *v) {
  g_free(v->str);
  memset(v, 0, sizeof *v);
}

static gboolean take_result(Ctx *x, V v, ShValue *out) {
  v = x_scalar(x, v);
  if (x->unsupported || x->abort) return FALSE;
  memset(out, 0, sizeof *out);
  if (v.t == SH_EMPTY) v = v_n(0);
  out->type = v.t;
  if (v.t == SH_STR || v.t == SH_ERR) out->str = g_strdup(v.s);
  else out->num = v.n;
  return TRUE;
}

gboolean sh_eval(ShBook *book, ShSheet *sheet, int r, int c, const char *formula, ShValue *out) {
  if (!book || !sheet || !formula) return FALSE;
  Eng e;
  eng_init(&e, book, FALSE);
  const ShCell *cell = sh_cell(sheet, r, c);
  gboolean arr = cell && (cell->flags & (SH_CELL_ARRAY | SH_CELL_DYN));
  Ctx x = {.e = &e, .book = book, .sheet = sheet, .r = r, .c = c, .base = arr, .base_old = arr, .arr = arr, .old = arr};
  Node *d = parse(&e.tmp, formula, NULL);
  gboolean ok = d && take_result(&x, eval_root(&x, d), out);
  eng_free(&e);
  return ok;
}

struct ShExpr { Arena ar; Node *root; };

ShExpr *sh_expr_new(const char *formula) {
  if (!formula) return NULL;
  ShExpr *e = g_new0(ShExpr, 1);
  gboolean unknown = FALSE;
  char *own = ar_strndup(&e->ar, formula, strlen(formula));
  e->root = parse(&e->ar, own, &unknown);
  if (!e->root || unknown) { sh_expr_free(e); return NULL; }
  return e;
}

void sh_expr_free(ShExpr *e) {
  if (!e) return;
  ar_free(&e->ar);
  g_free(e);
}

gboolean sh_expr_eval(ShExpr *ex, ShBook *book, ShSheet *sheet, int r, int c, int dr, int dc, ShValue *out) {
  if (!ex || !book || !sheet) return FALSE;
  Eng e;
  eng_init(&e, book, FALSE);
  Ctx x = {.e = &e, .book = book, .sheet = sheet, .r = r, .c = c, .dr = dr, .dc = dc,
           .base = TRUE, .base_old = TRUE, .arr = TRUE, .old = TRUE};
  gboolean ok = take_result(&x, eval_root(&x, ex->root), out);
  eng_free(&e);
  return ok;
}

gboolean sh_ref_areas(ShBook *book, ShSheet *home, const char *ref, GArray *out) {
  if (!book || !ref || !*ref) return FALSE;
  if (!home) home = sh_book_sheet(book, 0);
  if (!home) return FALSE;
  Eng e;
  eng_init(&e, book, FALSE);
  Ctx x = {.e = &e, .book = book, .sheet = home, .base = TRUE, .base_old = TRUE, .arr = TRUE, .old = TRUE};
  Node *d = parse(&e.tmp, ref, NULL);
  V v = d ? eval_node(&x, d) : (V){0};
  gboolean ok = d && !x.unsupported && v.t == V_REF;
  if (ok) g_array_append_vals(out, v.r->a, v.r->n);
  eng_free(&e);
  return ok;
}

static int edit_distance(const char *a, const char *b) {
  int n = strlen(a), m = strlen(b), prev[40], cur[40];
  if (n > 30 || m > 30) return 99;
  for (int j = 0; j <= m; j++) prev[j] = j;
  for (int i = 1; i <= n; i++) {
    cur[0] = i;
    for (int j = 1; j <= m; j++) cur[j] = MIN(MIN(prev[j], cur[j - 1]) + 1, prev[j - 1] + (a[i - 1] != b[j - 1]));
    memcpy(prev, cur, sizeof cur);
  }
  return prev[m];
}

static char *bad_func(const char *name) {
  int n, best = 3;
  const ShFuncInfo *l = sh_func_list(&n);
  const char *near = NULL;
  for (int i = 0; i < n; i++) {
    int d = edit_distance(name, l[i].name);
    if (d < best && d * 3 <= (int)strlen(name)) { best = d; near = l[i].name; }
  }
  return near ? g_strdup_printf("unknown function %s, did you mean %s?", name, near) : g_strdup_printf("unknown function %s", name);
}

static gboolean has_name(ShBook *book, const char *s) {
  for (guint i = 0; i < book->names->len; i++) if (text_eq(((ShName *)book->names->pdata[i])->name, s)) return TRUE;
  return FALSE;
}

static char *bad_node(ShBook *book, ShSheet *home, int r, int c, gboolean value, const Node *n, const char *const *params) {
  const FxTok *t = n->t;
  if (n->kind == N_REF && value && !t->ref.ext && !t->ref.sheet2 && r >= t->ref.r1 && r <= t->ref.r2 && c >= t->ref.c1 && c <= t->ref.c2 &&
      (t->ref.sheet ? text_eq(t->ref.sheet, home->name) : TRUE)) {
    char *cell = sh_ref_name(r, c), *res = g_strdup_printf("the formula in %s refers to its own cell", cell);
    g_free(cell);
    return res;
  }
  if (n->kind == N_REF || n->kind == N_NAME) {
    if (t->ref.ext) return !t->ref.sheet || sh_ext_linked(book, t->ref.sheet) ? NULL : g_strdup_printf("the document has no link to the workbook in \"%s\"", t->ref.sheet);
    for (int k = 0; k < 2; k++) {
      const char *s = k ? t->ref.sheet2 : t->ref.sheet;
      if (s && sh_book_sheet_index(book, s) < 0) return g_strdup_printf("there is no sheet \"%s\"", s);
    }
  }
  if (n->kind == N_NAME && !t->ref.sheet) {
    for (int i = 0; params && params[i]; i++) if (text_eq(params[i], t->str)) return NULL;
    if (has_name(book, t->str)) return NULL;
    for (guint i = 0; i < book->sheets->len; i++) {
      GPtrArray *tb = ((ShSheet *)book->sheets->pdata[i])->x->tables;
      for (guint k = 0; k < tb->len; k++) if (text_eq(((ShTable *)tb->pdata[k])->name, t->str)) return NULL;
    }
    return g_strdup_printf("unknown name %s (text must be in double quotes)", t->str);
  }
  if (n->kind == N_FUNC && !n->fn) {
    const FnDef *f = fx_find(t->str);
    for (int i = 0; params && params[i]; i++) if (text_eq(params[i], t->str)) return NULL;
    if (!f && has_name(book, t->str)) return NULL;
    if (!f) return bad_func(t->str);
    if (f->max >= 250) return g_strdup_printf("%s needs at least %d arguments, not %d", f->name, f->min, n->n);
    if (f->min == f->max) return g_strdup_printf("%s needs %d arguments, not %d", f->name, f->min, n->n);
    return g_strdup_printf("%s needs %d to %d arguments, not %d", f->name, f->min, f->max, n->n);
  }
  static const char *const place[] = {"ROW", "COLUMN", "ROWS", "COLUMNS", "CELL", "OFFSET", "SHEET", "FORMULATEXT", "ISFORMULA", "ADDRESS", NULL};
  if (n->kind == N_FUNC && g_strv_contains(place, t->str)) value = FALSE;
  for (int i = 0; i < n->n; i++) {
    if (n->kind == N_FUNC && n->fn->flags & FX_HOF && n->a[i]->kind == N_NAME && fx_en_name(n->a[i]->t->str)) continue;
    gboolean opt;
    if (n->kind == N_FUNC && !strcmp(n->fn->name, "LAMBDA") && i + 1 < n->n && param_name(n->a[i], &opt)) continue;
    char *res = bad_node(book, home, r, c, value, n->a[i], params);
    if (res) return res;
  }
  return NULL;
}

char *sh_formula_problem(ShBook *book, ShSheet *sheet, int r, int c, const char *f) {
  if (!f || !*f || !g_utf8_validate(f, -1, NULL)) return g_strdup("the formula is empty");
  Arena ar = {0};
  int n;
  char *res = NULL;
  FxTok *t = fx_tokens(&ar, f, &n);
  Parser p = {.ar = &ar, .t = t};
  Node *d = p_expr(&p);
  if (p.err || p.t->type != T_END) {
    if (p.t->type == T_END) res = g_strdup("the formula is not complete");
    else res = g_strdup_printf("syntax error at \"%.*s\"", (int)MIN(strlen(f + p.t->start), 20), f + p.t->start);
    if (!g_utf8_validate(res, -1, NULL)) { char *v = g_utf8_make_valid(res, -1); g_free(res); res = v; }
  } else res = bad_node(book, sheet, r, c, TRUE, d, fx_params(&ar, t, n));
  ar_free(&ar);
  return res;
}

static void f_if(Ctx *x, int n, V *a, V *o) {
  gboolean b;
  if (!fx_bool(x, &a[0], &b, o)) return;
  *o = b ? a[1] : n > 2 ? a[2] : v_b(FALSE);
}
static void f_iferror(Ctx *x, int n, V *a, V *o) { *o = a[0].t == SH_ERR ? a[1] : a[0]; }
static void f_ifna(Ctx *x, int n, V *a, V *o) { *o = a[0].t == SH_ERR && !strcmp(a[0].s, E_NA) ? a[1] : a[0]; }
static void f_ifs(Ctx *x, int n, V *a, V *o) {
  for (int i = 0; i + 1 < n; i += 2) {
    gboolean b;
    if (!fx_bool(x, &a[i], &b, o)) return;
    if (b) RET(a[i + 1]);
  }
  *o = v_e(E_NA);
}
static void f_switch(Ctx *x, int n, V *a, V *o) {
  if (a[0].t == SH_ERR) RET(a[0]);
  int i = 1;
  for (; i + 1 < n; i += 2)
    if ((a[i].t == a[0].t || a[i].t == SH_EMPTY || a[0].t == SH_EMPTY) && !v_cmp(&a[i], &a[0])) RET(a[i + 1]);
  *o = i < n ? a[i] : v_e(E_NA);
}
static void f_choose(Ctx *x, int n, V *a, V *o) {
  NUM(0, d);
  *o = d >= 1 && d < n ? a[(int)d] : v_e(E_VALUE);
}

static const FnDef fx_lazy[] = {
  {"IF", f_if, 2, 3, "s", FX_LAZY}, {"IFERROR", f_iferror, 2, 2, "s", FX_LAZY}, {"IFNA", f_ifna, 2, 2, "s", FX_LAZY | FX_XLFN},
  {"IFS", f_ifs, 2, 254, "s", FX_LAZY | FX_XLFN}, {"SWITCH", f_switch, 3, 255, "s", FX_LAZY | FX_XLFN},
  {"CHOOSE", f_choose, 2, 255, "s", FX_LAZY}, {"LET", f_if, 3, 255, "r", FX_LAZY | FX_XLFN},
  {"LAMBDA", f_if, 1, 254, "r", FX_LAZY | FX_XLFN},
  {NULL}};

const FnDef *fx_find(const char *name) {
  static GHashTable *t;
  static gsize once;
  if (g_once_init_enter(&once)) {
    static const FnDef *const all[] = {fx_lazy, fx_logic, fx_lookup, fx_cond, fx_math, fx_stat, fx_text, fx_date, fx_fin, fx_array,
                                        fx_lambda, fx_complex, fx_bond, fx_text2, fx_ets};
    t = g_hash_table_new(g_str_hash, g_str_equal);
    for (guint i = 0; i < G_N_ELEMENTS(all); i++)
      for (const FnDef *f = all[i]; f->name; f++) g_hash_table_insert(t, (gpointer)f->name, (gpointer)f);
    g_once_init_leave(&once, 1);
  }
  return g_hash_table_lookup(t, name);
}
