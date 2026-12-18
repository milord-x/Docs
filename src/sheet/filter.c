#include "edit.h"
#include <math.h>
#include <string.h>

static int last_row(const ShFilter *f, const ShTable *t) { return f->range.r2 - (t && f->range.r2 == t->range.r2 ? t->totals_rows : 0); }

ShFilter *sh_filter_at(ShSheet *sh, int r, int c, ShTable **table) {
  if (table) *table = NULL;
  #define HIT(f) ((f) && (f)->range.r1 == r && c >= (f)->range.c1 && c <= (f)->range.c2)
  if (HIT(sh->x->filter)) return sh->x->filter;
  for (guint i = 0; i < sh->x->tables->len; i++) {
    ShTable *t = sh->x->tables->pdata[i];
    if (HIT(t->filter)) { if (table) *table = t; return t->filter; }
  }
  return NULL;
}

gboolean sh_filter_active(const ShFilter *f, int col) { return sh_filter_col((ShFilter *)f, col, FALSE) != NULL; }

static gboolean wild(const char *p, const char *s) {
  for (; *p; p = g_utf8_next_char(p)) {
    if (*p == '*') {
      while (*p == '*') p++;
      if (!*p) return TRUE;
      for (;; s = g_utf8_next_char(s)) {
        if (wild(p, s)) return TRUE;
        if (!*s) return FALSE;
      }
    }
    if (!*s) return FALSE;
    if (*p == '~' && p[1]) p++;
    else if (*p == '?') { s = g_utf8_next_char(s); continue; }
    if (g_utf8_get_char(p) != g_utf8_get_char(s)) return FALSE;
    s = g_utf8_next_char(s);
  }
  return !*s;
}

static gboolean custom_ok(ShBook *b, const ShCell *cell, const char *text, ShOp op, const char *val) {
  double v;
  gboolean num = val && *val && sh_parse_neutral(val, b->date1904, &v) != SH_IN_TEXT;
  if (op == SH_OP_EQ || op == SH_OP_NE) {
    gboolean eq;
    if (num && cell && cell->type == SH_NUM) eq = fabs(cell->v.num - v) <= 1e-9 * MAX(1, fabs(v));
    else {
      char *p = g_utf8_casefold(val ? val : "", -1), *s = g_utf8_casefold(text, -1);
      eq = wild(p, s);
      g_free(p); g_free(s);
    }
    return (op == SH_OP_EQ) == eq;
  }
  if (!cell || cell->type == SH_EMPTY) return FALSE;
  int cmp;
  if (num) {
    if (cell->type != SH_NUM) return FALSE;
    cmp = cell->v.num < v ? -1 : cell->v.num > v;
  } else {
    if (cell->type != SH_STR) return FALSE;
    cmp = g_utf8_collate(text, val ? val : "");
  }
  return op == SH_OP_GT ? cmp > 0 : op == SH_OP_GE ? cmp >= 0 : op == SH_OP_LT ? cmp < 0 : cmp <= 0;
}

static gboolean col_passes(ShBook *b, ShSheet *sh, int r, const ShFilterCol *c) {
  if (c->raw) return TRUE;
  const ShCell *cell = sh_cell(sh, r, c->col);
  char *t = cell && cell->type != SH_EMPTY ? sh_cell_display(b, cell, NULL) : g_strdup("");
  g_strstrip(t);
  gboolean ok;
  if (c->n_custom) {
    ok = custom_ok(b, cell, t, c->op[0], c->val[0]);
    if (c->n_custom > 1) {
      gboolean o2 = custom_ok(b, cell, t, c->op[1], c->val[1]);
      ok = c->and_ ? ok && o2 : ok || o2;
    }
  } else if (!*t) ok = c->blanks;
  else {
    ok = c->values && g_hash_table_contains(c->values, t);
    if (!ok && c->values && cell->type == SH_NUM) {
      char buf[G_ASCII_DTOSTR_BUF_SIZE];
      g_ascii_formatd(buf, sizeof buf, "%.15g", cell->v.num);
      ok = g_hash_table_contains(c->values, buf);
    }
  }
  g_free(t);
  return ok;
}

static gboolean has_raw(const ShFilter *f) {
  for (guint i = 0; i < f->cols->len; i++) if (((ShFilterCol *)f->cols->pdata[i])->raw) return TRUE;
  return FALSE;
}

static void apply_filter(ShHistory *h, ShBook *b, ShSheet *sh, const ShFilter *f, const ShTable *t, ShRange rg, int r2, gboolean was) {
  gboolean raw = f && has_raw(f);
  for (int r = rg.r1 + 1; r <= r2; r++) {
    ShRow *row = sh_row(sh, r);
    gboolean ours = row && row->hidden && (row->filtered || was);
    gboolean hide = FALSE;
    for (guint i = 0; f && i < f->cols->len && !hide; i++) hide = !col_passes(b, sh, r, f->cols->pdata[i]);
    if (raw && ours) hide = TRUE;
    if (hide && (!row || !row->hidden)) {
      sh_undo_row(h, sh, r);
      row = sh_row_ensure(sh, r);
      row->hidden = row->filtered = TRUE;
      sh->dirty = TRUE;
    } else if (!hide && ours) {
      sh_undo_row(h, sh, r);
      row->hidden = row->filtered = FALSE;
      sh->dirty = TRUE;
    }
  }
}

static gboolean filled(ShSheet *sh, int r, int c) {
  const ShCell *cell = r >= 0 && c >= 0 ? sh_cell(sh, r, c) : NULL;
  return cell && cell->type != SH_EMPTY;
}

static ShRange region(ShSheet *sh, ShRange g) {
  int ur, uc;
  sh_sheet_used(sh, &ur, &uc);
  gboolean grown = TRUE;
  while (grown) {
    grown = FALSE;
    gboolean up = FALSE, down = FALSE, left = FALSE, right = FALSE;
    for (int c = MAX(g.c1 - 1, 0); c <= MIN(g.c2 + 1, uc); c++) { up |= filled(sh, g.r1 - 1, c); down |= filled(sh, g.r2 + 1, c); }
    for (int r = MAX(g.r1 - 1, 0); r <= MIN(g.r2 + 1, ur); r++) { left |= filled(sh, r, g.c1 - 1); right |= filled(sh, r, g.c2 + 1); }
    if (up) { g.r1--; grown = TRUE; }
    if (left) { g.c1--; grown = TRUE; }
    if (right) { g.c2++; grown = TRUE; }
    if (down) { g.r2++; grown = TRUE; }
  }
  return g;
}

static gboolean overlaps(const ShRange *a, const ShRange *b) { return a->r1 <= b->r2 && a->r2 >= b->r1 && a->c1 <= b->c2 && a->c2 >= b->c1; }

void sh_edit_filter_toggle(ShHistory *h, ShBook *b, ShSheet *sh, ShRange sel) {
  ShTable *t = NULL;
  for (guint i = 0; i < sh->x->tables->len && !t; i++)
    if (overlaps(&((ShTable *)sh->x->tables->pdata[i])->range, &sel)) t = sh->x->tables->pdata[i];
  ShFilter **slot = t ? &t->filter : &sh->x->filter;
  sh_undo_extras(h, sh);
  if (*slot) {
    ShFilter *f = *slot;
    apply_filter(h, b, sh, NULL, t, f->range, last_row(f, t), f->cols->len > 0);
    *slot = NULL;
    sh_filter_free(f);
  } else {
    ShRange rg;
    if (t) { rg = t->range; rg.r2 -= t->totals_rows; }
    else {
      rg = sh_range_clamp_used(sh, sel);
      if (rg.r1 == rg.r2) rg = region(sh, rg);
    }
    *slot = sh_filter_new(rg);
  }
  if (t) t->filter_changed = TRUE;
  else sh->x->filter_changed = TRUE;
  sh->dirty = TRUE;
}

static ShFilterCol *change(ShHistory *h, ShSheet *sh, ShTable *t, int col, ShFilter **f, gboolean *was) {
  sh_undo_extras(h, sh);
  *f = t ? t->filter : sh->x->filter;
  if (!*f) return NULL;
  *was = (*f)->cols->len > 0;
  if (t) t->filter_changed = TRUE;
  else sh->x->filter_changed = TRUE;
  sh->dirty = TRUE;
  sh_filter_col_remove(*f, col);
  return sh_filter_col(*f, col, TRUE);
}

void sh_edit_filter_values(ShHistory *h, ShBook *b, ShSheet *sh, ShTable *t, int col, GHashTable *values, gboolean blanks) {
  ShFilter *f;
  gboolean was;
  ShFilterCol *c = change(h, sh, t, col, &f, &was);
  if (!c) return;
  if (values) { c->values = g_hash_table_ref(values); c->blanks = blanks; }
  else sh_filter_col_remove(f, col);
  apply_filter(h, b, sh, f, t, f->range, last_row(f, t), was);
}

void sh_edit_filter_custom(ShHistory *h, ShBook *b, ShSheet *sh, ShTable *t, int col, ShOp op, const char *val) {
  ShFilter *f;
  gboolean was;
  ShFilterCol *c = change(h, sh, t, col, &f, &was);
  if (!c) return;
  c->n_custom = 1;
  c->op[0] = op;
  double v;
  char buf[G_ASCII_DTOSTR_BUF_SIZE];
  ShInputKind k = sh_parse_input(val ? val : "", b->date1904, &v);
  c->val[0] = g_strdup(k != SH_IN_TEXT && k != SH_IN_BOOL ? g_ascii_formatd(buf, sizeof buf, "%.15g", v) : val);
  apply_filter(h, b, sh, f, t, f->range, last_row(f, t), was);
}

typedef struct { char *text; double num; gboolean is_num; } Choice;

static int choice_cmp(gconstpointer a, gconstpointer b) {
  const Choice *x = a, *y = b;
  if (x->is_num != y->is_num) return x->is_num ? -1 : 1;
  if (x->is_num) return x->num < y->num ? -1 : x->num > y->num;
  return g_utf8_collate(x->text, y->text);
}

GPtrArray *sh_filter_choices(ShBook *b, ShSheet *sh, ShFilter *f, const ShTable *t, int col, gboolean *has_blanks) {
  GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
  GArray *list = g_array_new(FALSE, FALSE, sizeof(Choice));
  *has_blanks = FALSE;
  for (int r = f->range.r1 + 1; r <= last_row(f, t); r++) {
    gboolean ok = TRUE;
    for (guint i = 0; i < f->cols->len && ok; i++) {
      const ShFilterCol *c = f->cols->pdata[i];
      if (c->col != col) ok = col_passes(b, sh, r, c);
    }
    if (!ok) continue;
    const ShCell *cell = sh_cell(sh, r, col);
    char *s = cell && cell->type != SH_EMPTY ? g_strstrip(sh_cell_display(b, cell, NULL)) : NULL;
    if (!s || !*s) { *has_blanks = TRUE; g_free(s); continue; }
    if (g_hash_table_contains(seen, s)) { g_free(s); continue; }
    Choice ch = {s, cell->type == SH_NUM ? cell->v.num : 0, cell->type == SH_NUM};
    g_hash_table_add(seen, s);
    g_array_append_val(list, ch);
  }
  g_array_sort(list, choice_cmp);
  GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
  for (guint i = 0; i < list->len; i++) g_ptr_array_add(out, g_array_index(list, Choice, i).text);
  g_array_free(list, TRUE);
  g_hash_table_destroy(seen);
  return out;
}
