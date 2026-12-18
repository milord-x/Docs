#include "extras.h"
#include "model.h"
#include "formula.h"
#include "../chart/chart.h"
#include <string.h>

static void link_free(gpointer p) { ShLink *l = p; g_free(l->url); g_free(l->location); g_free(l->tip); g_free(l); }

static void cond_free(gpointer p) {
  ShCond *c = p;
  g_array_free(c->ranges, TRUE);
  g_free(c->f[0]); g_free(c->f[1]);
  g_free(c->text);
  g_free(c->dxf.numfmt);
  g_free(c->icons);
  for (int i = 0; i < 5; i++) g_free(c->cfvo[i].val);
  g_free(c);
}

static void valid_free(gpointer p) {
  ShValid *v = p;
  g_array_free(v->ranges, TRUE);
  g_free(v->f[0]); g_free(v->f[1]);
  g_free(v->error_title); g_free(v->error); g_free(v->prompt_title); g_free(v->prompt);
  g_free(v);
}

static void note_free(gpointer p) { ShNote *n = p; g_free(n->author); g_free(n->text); g_free(n); }

static void object_free(gpointer p) {
  ShObject *o = p;
  sh_media_unref(o->media);
  g_free(o->geom); g_free(o->text);
  g_free(o);
}

static void table_free(gpointer p) {
  ShTable *t = p;
  g_free(t->name); g_free(t->style); g_free(t->part);
  g_ptr_array_unref(t->cols);
  sh_filter_free(t->filter);
  g_free(t);
}

static void filter_col_free(gpointer p) {
  ShFilterCol *c = p;
  if (c->values) g_hash_table_destroy(c->values);
  g_free(c->val[0]); g_free(c->val[1]); g_free(c->raw);
  g_free(c);
}

static void name_free(gpointer p) { ShName *n = p; g_free(n->name); g_free(n->formula); g_free(n); }

void sh_filter_free(ShFilter *f) {
  if (!f) return;
  g_ptr_array_unref(f->cols);
  g_free(f);
}

ShExtras *sh_extras_new(void) {
  ShExtras *x = g_new0(ShExtras, 1);
  x->links = g_ptr_array_new_with_free_func(link_free);
  x->conds = g_ptr_array_new_with_free_func(cond_free);
  x->valids = g_ptr_array_new_with_free_func(valid_free);
  x->notes = g_ptr_array_new_with_free_func(note_free);
  x->objects = g_ptr_array_new_with_free_func(object_free);
  x->tables = g_ptr_array_new_with_free_func(table_free);
  return x;
}

void sh_extras_free(ShExtras *x) {
  if (!x) return;
  g_ptr_array_unref(x->links);
  g_ptr_array_unref(x->conds);
  g_ptr_array_unref(x->valids);
  g_ptr_array_unref(x->notes);
  g_ptr_array_unref(x->objects);
  g_ptr_array_unref(x->tables);
  sh_filter_free(x->filter);
  if (x->gone) g_array_unref(x->gone);
  if (x->dtables) g_array_unref(x->dtables);
  g_free(x);
}

ShMedia *sh_media_new(GBytes *bytes, const char *mime) {
  ShMedia *m = g_new0(ShMedia, 1);
  m->ref = 1;
  m->bytes = bytes ? g_bytes_ref(bytes) : NULL;
  m->mime = g_strdup(mime);
  return m;
}

ShMedia *sh_media_ref(ShMedia *m) { if (m) m->ref++; return m; }

void sh_media_unref(ShMedia *m) {
  if (!m || --m->ref > 0) return;
  if (m->bytes) g_bytes_unref(m->bytes);
  if (m->chart) od_chart_free(m->chart);
  if (m->surface) cairo_surface_destroy(m->surface);
  g_free(m->mime); g_free(m->part);
  g_free(m);
}

static GArray *ranges_new(void) { return g_array_new(FALSE, FALSE, sizeof(ShRange)); }

ShLink *sh_link_new(ShExtras *x, ShRange range, const char *url, const char *location) {
  ShLink *l = g_new0(ShLink, 1);
  l->range = range;
  l->url = g_strdup(url);
  l->location = g_strdup(location);
  g_ptr_array_add(x->links, l);
  return l;
}

ShCond *sh_cond_new(ShExtras *x, ShCondType type) {
  ShCond *c = g_new0(ShCond, 1);
  c->type = type;
  c->ranges = ranges_new();
  c->bar_max_len = 100;
  g_ptr_array_add(x->conds, c);
  return c;
}

ShValid *sh_valid_new(ShExtras *x, ShValidType type) {
  ShValid *v = g_new0(ShValid, 1);
  v->type = type;
  v->ranges = ranges_new();
  g_ptr_array_add(x->valids, v);
  return v;
}

ShNote *sh_note_new(ShExtras *x, int r, int c, const char *author, const char *text) {
  ShNote *n = g_new0(ShNote, 1);
  n->r = r; n->c = c;
  n->author = g_strdup(author);
  n->text = g_strdup(text ? text : "");
  g_ptr_array_add(x->notes, n);
  return n;
}

ShObject *sh_object_new(ShExtras *x, ShObjKind kind) {
  ShObject *o = g_new0(ShObject, 1);
  o->kind = kind;
  o->index = -1;
  g_ptr_array_add(x->objects, o);
  return o;
}

ShTable *sh_table_new(ShExtras *x, const char *name, ShRange range) {
  ShTable *t = g_new0(ShTable, 1);
  t->name = g_strdup(name);
  t->range = range;
  t->header_rows = 1;
  t->cols = g_ptr_array_new_with_free_func(g_free);
  g_ptr_array_add(x->tables, t);
  return t;
}

ShFilter *sh_filter_new(ShRange range) {
  ShFilter *f = g_new0(ShFilter, 1);
  f->range = range;
  f->cols = g_ptr_array_new_with_free_func(filter_col_free);
  return f;
}

ShFilterCol *sh_filter_col(ShFilter *f, int col, gboolean create) {
  for (guint i = 0; i < f->cols->len; i++) if (((ShFilterCol *)f->cols->pdata[i])->col == col) return f->cols->pdata[i];
  if (!create) return NULL;
  ShFilterCol *c = g_new0(ShFilterCol, 1);
  c->col = col;
  g_ptr_array_add(f->cols, c);
  return c;
}

void sh_filter_col_remove(ShFilter *f, int col) {
  for (guint i = f->cols->len; i > 0; i--)
    if (((ShFilterCol *)f->cols->pdata[i - 1])->col == col) g_ptr_array_remove_index(f->cols, i - 1);
}

GPtrArray *sh_names_new(void) { return g_ptr_array_new_with_free_func(name_free); }

ShName *sh_name_add(GPtrArray *names, const char *name, const char *formula, int sheet) {
  ShName *n = g_new0(ShName, 1);
  n->name = g_strdup(name);
  n->formula = g_strdup(formula ? formula : "");
  n->sheet = sheet;
  g_ptr_array_add(names, n);
  return n;
}

static ShFilter *filter_copy(const ShFilter *f) {
  if (!f) return NULL;
  ShFilter *n = sh_filter_new(f->range);
  for (guint i = 0; i < f->cols->len; i++) {
    const ShFilterCol *s = f->cols->pdata[i];
    ShFilterCol *d = g_memdup2(s, sizeof *s);
    if (s->values) {
      d->values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      GHashTableIter it;
      gpointer k;
      g_hash_table_iter_init(&it, s->values);
      while (g_hash_table_iter_next(&it, &k, NULL)) g_hash_table_add(d->values, g_strdup(k));
    }
    d->val[0] = g_strdup(s->val[0]);
    d->val[1] = g_strdup(s->val[1]);
    d->raw = g_strdup(s->raw);
    g_ptr_array_add(n->cols, d);
  }
  return n;
}

#define DUP(T, src) T *d = g_memdup2((src), sizeof(T))

ShExtras *sh_extras_copy(const ShExtras *x) {
  ShExtras *n = sh_extras_new();
  for (guint i = 0; i < x->links->len; i++) {
    DUP(ShLink, x->links->pdata[i]);
    d->url = g_strdup(d->url); d->location = g_strdup(d->location); d->tip = g_strdup(d->tip);
    g_ptr_array_add(n->links, d);
  }
  for (guint i = 0; i < x->conds->len; i++) {
    DUP(ShCond, x->conds->pdata[i]);
    d->ranges = g_array_copy(d->ranges);
    d->f[0] = g_strdup(d->f[0]); d->f[1] = g_strdup(d->f[1]);
    d->text = g_strdup(d->text);
    d->dxf.numfmt = g_strdup(d->dxf.numfmt);
    d->icons = g_strdup(d->icons);
    for (int k = 0; k < 5; k++) d->cfvo[k].val = g_strdup(d->cfvo[k].val);
    g_ptr_array_add(n->conds, d);
  }
  for (guint i = 0; i < x->valids->len; i++) {
    DUP(ShValid, x->valids->pdata[i]);
    d->ranges = g_array_copy(d->ranges);
    d->f[0] = g_strdup(d->f[0]); d->f[1] = g_strdup(d->f[1]);
    d->error_title = g_strdup(d->error_title); d->error = g_strdup(d->error);
    d->prompt_title = g_strdup(d->prompt_title); d->prompt = g_strdup(d->prompt);
    g_ptr_array_add(n->valids, d);
  }
  for (guint i = 0; i < x->notes->len; i++) {
    DUP(ShNote, x->notes->pdata[i]);
    d->author = g_strdup(d->author); d->text = g_strdup(d->text);
    g_ptr_array_add(n->notes, d);
  }
  for (guint i = 0; i < x->objects->len; i++) {
    DUP(ShObject, x->objects->pdata[i]);
    sh_media_ref(d->media);
    d->geom = g_strdup(d->geom); d->text = g_strdup(d->text);
    g_ptr_array_add(n->objects, d);
  }
  for (guint i = 0; i < x->tables->len; i++) {
    const ShTable *s = x->tables->pdata[i];
    DUP(ShTable, s);
    d->name = g_strdup(s->name); d->style = g_strdup(s->style); d->part = g_strdup(s->part);
    d->cols = g_ptr_array_new_with_free_func(g_free);
    for (guint k = 0; k < s->cols->len; k++) g_ptr_array_add(d->cols, g_strdup(s->cols->pdata[k]));
    d->filter = filter_copy(s->filter);
    g_ptr_array_add(n->tables, d);
  }
  n->filter = filter_copy(x->filter);
  n->filter_changed = x->filter_changed;
  n->links_changed = x->links_changed;
  n->notes_changed = x->notes_changed;
  if (x->gone) n->gone = g_array_copy(x->gone);
  if (x->dtables) n->dtables = g_array_copy(x->dtables);
  return n;
}

GPtrArray *sh_names_copy(GPtrArray *names) {
  GPtrArray *n = sh_names_new();
  for (guint i = 0; i < names->len; i++) {
    const ShName *s = names->pdata[i];
    sh_name_add(n, s->name, s->formula, s->sheet)->hidden = s->hidden;
  }
  return n;
}

static gboolean inside(const ShRange *a, int r, int c) { return r >= a->r1 && r <= a->r2 && c >= a->c1 && c <= a->c2; }

gboolean sh_ranges_contain(const GArray *ranges, int r, int c) {
  for (guint i = 0; i < ranges->len; i++) if (inside(&g_array_index(ranges, ShRange, i), r, c)) return TRUE;
  return FALSE;
}

void sh_ranges_origin(const GArray *ranges, int *r, int *c) {
  *r = *c = 0;
  for (guint i = 0; i < ranges->len; i++) {
    const ShRange *a = &g_array_index(ranges, ShRange, i);
    if (!i || a->r1 < *r) *r = a->r1;
    if (!i || a->c1 < *c) *c = a->c1;
  }
}

const ShLink *sh_link_at(const ShExtras *x, int r, int c) {
  for (guint i = 0; i < x->links->len; i++) if (inside(&((ShLink *)x->links->pdata[i])->range, r, c)) return x->links->pdata[i];
  return NULL;
}

const ShNote *sh_note_at(const ShExtras *x, int r, int c) {
  for (guint i = 0; i < x->notes->len; i++) { const ShNote *n = x->notes->pdata[i]; if (n->r == r && n->c == c) return n; }
  return NULL;
}

const ShValid *sh_valid_at(const ShExtras *x, int r, int c) {
  for (guint i = 0; i < x->valids->len; i++) if (sh_ranges_contain(((ShValid *)x->valids->pdata[i])->ranges, r, c)) return x->valids->pdata[i];
  return NULL;
}

gboolean sh_range_shift(ShRange *m, gboolean rows, int at, int n) {
  int *a = rows ? &m->r1 : &m->c1, *z = rows ? &m->r2 : &m->c2, max = (rows ? SH_MAX_ROWS : SH_MAX_COLS) - 1;
  gboolean open_end = *z >= max;
  if (*a == 0 && open_end) return TRUE;
  if (n > 0) {
    if (*a >= at) *a += n;
    if (*z >= at) *z += n;
    if (*a > max) return FALSE;
  } else {
    int d = -n;
    if (*a >= at) *a = *a >= at + d ? *a - d : at;
    if (*z >= at) *z = *z >= at + d ? *z - d : at - 1;
  }
  if (open_end || *z > max) *z = max;
  return *z >= *a;
}

void sh_anchor_shift(int *index, double *offset, int at, int n) {
  if (*index < at) return;
  if (n > 0) *index += n;
  else if (*index >= at - n) *index += n;
  else { *index = at; *offset = 0; }
}

static void shift_formula(char **f, const char *name, gboolean home, gboolean rows, int at, int n) {
  if (!*f || !**f) return;
  char *nf = sh_formula_adjust(*f, name, home, rows, at, n);
  if (nf) { g_free(*f); *f = nf; }
}

gboolean sh_ranges_shift(GArray *ranges, char **f, int nf, const char *name, gboolean rows, int at, int n) {
  int r0, c0;
  sh_ranges_origin(ranges, &r0, &c0);
  if (n < 0) {
    int o = rows ? r0 : c0, best = -1;
    if (o >= at && o < at - n) {
      for (guint i = 0; i < ranges->len; i++) {
        const ShRange *a = &g_array_index(ranges, ShRange, i);
        int lo = rows ? a->r1 : a->c1, hi = rows ? a->r2 : a->c2;
        lo = MAX(lo, at - n);
        if (lo <= hi && (best < 0 || lo < best)) best = lo;
      }
      if (best > o)
        for (int k = 0; k < nf; k++) {
          if (!f[k]) continue;
          char *t = sh_formula_offset(f[k], rows ? best - o : 0, rows ? 0 : best - o);
          if (t) { g_free(f[k]); f[k] = t; }
        }
    }
  }
  for (guint i = ranges->len; i > 0; i--)
    if (!sh_range_shift(&g_array_index(ranges, ShRange, i - 1), rows, at, n)) g_array_remove_index(ranges, i - 1);
  for (int k = 0; k < nf; k++) shift_formula(&f[k], name, TRUE, rows, at, n);
  return ranges->len > 0;
}

static gboolean table_has_col(const ShTable *t, const char *name) {
  for (guint i = 0; i < t->cols->len; i++) {
    char *a = g_utf8_casefold(t->cols->pdata[i], -1), *b = g_utf8_casefold(name, -1);
    gboolean eq = !strcmp(a, b);
    g_free(a); g_free(b);
    if (eq) return TRUE;
  }
  return FALSE;
}

static gboolean shift_filter(ShFilter *f, gboolean rows, int at, int n) {
  ShRange old = f->range;
  if (!sh_range_shift(&f->range, rows, at, n)) return FALSE;
  if (rows) return !(n < 0 && at <= old.r1 && at - n > old.r1);
  for (guint i = f->cols->len; i > 0; i--) {
    ShFilterCol *c = f->cols->pdata[i - 1];
    if (c->col < at) continue;
    if (n > 0 || c->col >= at - n) c->col += n;
    else g_ptr_array_remove_index(f->cols, i - 1);
  }
  return TRUE;
}

static gboolean shift_table(ShTable *t, gboolean rows, int at, int n) {
  ShRange old = t->range;
  if (!sh_range_shift(&t->range, rows, at, n)) return FALSE;
  if (t->filter && !shift_filter(t->filter, rows, at, n)) { sh_filter_free(t->filter); t->filter = NULL; }
  if (rows) {
    if (n < 0) {
      if (t->header_rows && at <= old.r1 && at - n > old.r1) t->header_rows = 0;
      if (t->totals_rows && at <= old.r2 && at - n > old.r2) t->totals_rows = 0;
    }
    return t->range.r2 - t->range.r1 + 1 > t->header_rows + t->totals_rows;
  }
  if (n > 0 && at > old.c1 && at <= old.c2) {
    int num = 1;
    for (int i = 0; i < n; i++) {
      char *nm = NULL;
      do { g_free(nm); nm = g_strdup_printf(_("Столбец%d"), num++); } while (table_has_col(t, nm));
      g_ptr_array_insert(t->cols, MIN((guint)(at - old.c1 + i), t->cols->len), nm);
    }
  } else if (n < 0) {
    int from = MAX(at, old.c1) - old.c1, to = MIN(at - n, old.c2 + 1) - old.c1;
    for (int i = to; i > from; i--) if (i - 1 < (int)t->cols->len) g_ptr_array_remove_index(t->cols, i - 1);
  }
  return TRUE;
}

#define SWEEP(arr, T, var, keep) \
  for (guint i_ = (arr)->len; i_ > 0; i_--) { T *var = (arr)->pdata[i_ - 1]; if (!(keep)) g_ptr_array_remove_index((arr), i_ - 1); }

static gboolean shift_note(ShNote *t, gboolean rows, int at, int n) {
  int *x = rows ? &t->r : &t->c;
  if (*x < at) return TRUE;
  if (n < 0 && *x < at - n) return FALSE;
  *x += n;
  return TRUE;
}

static void shift_object(ShObject *o, gboolean rows, int at, int n) {
  if (o->anchor == SH_ANCHOR_ABS || o->edit_as == 2) return;
  int *a = rows ? &o->r1 : &o->c1, *z = rows ? &o->r2 : &o->c2;
  double *da = rows ? &o->dy1 : &o->dx1, *dz = rows ? &o->dy2 : &o->dx2;
  int before = *a;
  sh_anchor_shift(a, da, at, n);
  if (o->anchor != SH_ANCHOR_TWO) return;
  if (o->edit_as == 1) *z += *a - before;
  else sh_anchor_shift(z, dz, at, n);
}

static gboolean shift_dtable(ShDataTable *t, gboolean rows, int at, int n) {
  if (!sh_range_shift(&t->ref, rows, at, n)) return FALSE;
  int *in[] = {rows ? &t->r1 : &t->c1, rows ? &t->r2 : &t->c2};
  for (int i = 0; i < 2; i++) {
    if (t->r2 < 0 && i) break;
    if (*in[i] < at) continue;
    if (n < 0 && *in[i] < at - n) { if (i) t->del2 = TRUE; else t->del1 = TRUE; *in[i] = at; }
    else *in[i] += n;
  }
  return TRUE;
}

void sh_extras_shift(ShExtras *x, const char *name, gboolean home, gboolean rows, int at, int n) {
  if (home) {
    SWEEP(x->links, ShLink, l, sh_range_shift(&l->range, rows, at, n));
    SWEEP(x->conds, ShCond, c, sh_ranges_shift(c->ranges, c->f, 2, name, rows, at, n));
    SWEEP(x->valids, ShValid, v, sh_ranges_shift(v->ranges, v->f, 2, name, rows, at, n));
    SWEEP(x->notes, ShNote, t, shift_note(t, rows, at, n));
    SWEEP(x->tables, ShTable, t, shift_table(t, rows, at, n));
    for (guint i = x->dtables ? x->dtables->len : 0; i > 0; i--)
      if (!shift_dtable(&g_array_index(x->dtables, ShDataTable, i - 1), rows, at, n)) g_array_remove_index(x->dtables, i - 1);
    for (guint i = 0; i < x->objects->len; i++) shift_object(x->objects->pdata[i], rows, at, n);
    if (x->filter && !shift_filter(x->filter, rows, at, n)) { sh_filter_free(x->filter); x->filter = NULL; }
  } else {
    for (guint i = 0; i < x->conds->len; i++) {
      ShCond *c = x->conds->pdata[i];
      for (int k = 0; k < 2; k++) shift_formula(&c->f[k], name, FALSE, rows, at, n);
    }
    for (guint i = 0; i < x->valids->len; i++) {
      ShValid *v = x->valids->pdata[i];
      for (int k = 0; k < 2; k++) shift_formula(&v->f[k], name, FALSE, rows, at, n);
    }
  }
  for (guint i = 0; i < x->conds->len; i++) {
    ShCond *c = x->conds->pdata[i];
    for (int k = 0; k < c->n_cfvo; k++) if (c->cfvo[k].val) shift_formula(&c->cfvo[k].val, name, home, rows, at, n);
  }
  for (guint i = 0; i < x->links->len; i++) shift_formula(&((ShLink *)x->links->pdata[i])->location, name, FALSE, rows, at, n);
}

void sh_names_shift(GPtrArray *names, const char *name, gboolean rows, int at, int n) {
  for (guint i = 0; i < names->len; i++) shift_formula(&((ShName *)names->pdata[i])->formula, name, FALSE, rows, at, n);
}
