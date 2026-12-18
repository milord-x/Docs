#include "edit.h"
#include "formula.h"
#include "../chart/chart.h"
#include <math.h>
#include <string.h>

#define MAX_UNDO 200

typedef struct { ShSheet *sheet; int r, c; gboolean present; ShCell cell; char *f; float height, auto_h; } CellRec;
typedef struct { ShSheet *sheet; int c; ShCol col; } ColRec;
typedef struct { ShSheet *sheet; int r; float height; guint8 custom, hidden, filtered; } RowRec;
typedef struct { ShSheet *sheet; ShExtras *x; } ExtrasRec;
typedef struct { ShSheet *sheet; char *name, *file_name; } NameRec;
typedef struct { ShSheet *sheet; int rows, cols; } FreezeRec;
typedef struct { ShSheet *sheet; ShPaper paper; guint32 tab_color; gboolean tab_changed; } PaperRec;
typedef struct { ShSheet *sheet; GArray *merges; } MergeRec;
typedef struct {
  ShSheet *sheet;
  GArray *rows, *cols, *merges;
  GHashTable *formulas, *arrays;
  ShExtras *x;
  int freeze_rows, freeze_cols;
} Snap;

struct ShUndo {
  guint64 id;
  ShSheet *sheet;
  ShRange sel;
  GArray *cells, *cols, *rows;
  GPtrArray *snaps;
  GArray *extras;
  GPtrArray *added;
  GArray *renamed;
  GArray *frozen;
  GArray *papers;
  GArray *merges;
  ShBook *book;
  GPtrArray *names;
  GArray *ops;
  GHashTable *seen;
};

struct ShHistory {
  ShBook *book;
  GPtrArray *undo, *redo;
  ShUndo *cur;
};

static GHashTable *formulas_copy(GHashTable *src) {
  GHashTable *t = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, src);
  while (g_hash_table_iter_next(&it, &k, &v)) g_hash_table_insert(t, g_memdup2(k, sizeof(guint64)), g_strdup(v));
  return t;
}

static GHashTable *arrays_copy(GHashTable *src) {
  GHashTable *t = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, src);
  while (g_hash_table_iter_next(&it, &k, &v)) g_hash_table_insert(t, g_memdup2(k, sizeof(guint64)), g_memdup2(v, sizeof(ShRange)));
  return t;
}

static void rows_free(GArray *rows) {
  for (guint i = 0; i < rows->len; i++) g_free(g_array_index(rows, ShRow, i).cells);
  g_array_free(rows, TRUE);
}

static Snap *snap_take(ShSheet *sh) {
  Snap *s = g_new0(Snap, 1);
  s->sheet = sh;
  s->rows = g_array_sized_new(FALSE, TRUE, sizeof(ShRow), sh->rows->len);
  g_array_set_size(s->rows, sh->rows->len);
  for (guint i = 0; i < sh->rows->len; i++) {
    ShRow *src = &g_array_index(sh->rows, ShRow, i), *dst = &g_array_index(s->rows, ShRow, i);
    *dst = *src;
    dst->cap = src->n;
    dst->cells = src->n ? g_memdup2(src->cells, src->n * sizeof(ShCell)) : NULL;
  }
  s->cols = g_array_copy(sh->cols);
  s->merges = g_array_copy(sh->merges);
  s->formulas = formulas_copy(sh->formulas);
  s->arrays = arrays_copy(sh->arrays);
  s->x = sh_extras_copy(sh->x);
  s->freeze_rows = sh->freeze_rows; s->freeze_cols = sh->freeze_cols;
  return s;
}

#define SWAP(T, a, b) do { T t_ = (a); (a) = (b); (b) = t_; } while (0)

static void snap_swap(Snap *s) {
  ShSheet *sh = s->sheet;
  SWAP(GArray *, sh->rows, s->rows);
  SWAP(GArray *, sh->cols, s->cols);
  SWAP(GArray *, sh->merges, s->merges);
  SWAP(GHashTable *, sh->formulas, s->formulas);
  SWAP(GHashTable *, sh->arrays, s->arrays);
  SWAP(ShExtras *, sh->x, s->x);
  SWAP(int, sh->freeze_rows, s->freeze_rows);
  SWAP(int, sh->freeze_cols, s->freeze_cols);
  sh->dirty = TRUE;
}

static void snap_free(Snap *s) {
  rows_free(s->rows);
  g_array_free(s->cols, TRUE);
  g_array_free(s->merges, TRUE);
  g_hash_table_destroy(s->formulas);
  g_hash_table_destroy(s->arrays);
  sh_extras_free(s->x);
  g_free(s);
}

static void undo_free(ShUndo *u) {
  for (guint i = 0; i < u->cells->len; i++) g_free(g_array_index(u->cells, CellRec, i).f);
  g_array_free(u->cells, TRUE);
  g_array_free(u->cols, TRUE);
  g_array_free(u->rows, TRUE);
  g_ptr_array_free(u->snaps, TRUE);
  for (guint i = 0; i < u->extras->len; i++) sh_extras_free(g_array_index(u->extras, ExtrasRec, i).x);
  g_array_free(u->extras, TRUE);
  for (guint i = 0; i < u->renamed->len; i++) { NameRec *n = &g_array_index(u->renamed, NameRec, i); g_free(n->name); g_free(n->file_name); }
  g_array_free(u->renamed, TRUE);
  g_array_free(u->frozen, TRUE);
  g_array_free(u->papers, TRUE);
  for (guint i = 0; i < u->merges->len; i++) g_array_free(g_array_index(u->merges, MergeRec, i).merges, TRUE);
  g_array_free(u->merges, TRUE);
  for (guint i = 0; i < u->added->len; i++)
    if (!g_ptr_array_find(u->book->sheets, u->added->pdata[i], NULL)) sh_sheet_free(u->added->pdata[i]);
  g_ptr_array_free(u->added, TRUE);
  if (u->names) g_ptr_array_unref(u->names);
  if (u->ops) g_array_free(u->ops, TRUE);
  if (u->seen) g_hash_table_destroy(u->seen);
  g_free(u);
}

ShHistory *sh_history_new(ShBook *book) {
  ShHistory *h = g_new0(ShHistory, 1);
  h->book = book;
  h->undo = g_ptr_array_new_with_free_func((GDestroyNotify)undo_free);
  h->redo = g_ptr_array_new_with_free_func((GDestroyNotify)undo_free);
  return h;
}

void sh_history_free(ShHistory *h) {
  if (!h) return;
  if (h->cur) undo_free(h->cur);
  g_ptr_array_free(h->undo, TRUE);
  g_ptr_array_free(h->redo, TRUE);
  g_free(h);
}

ShBook *sh_history_book(ShHistory *h) { return h->book; }
gboolean sh_history_can_undo(ShHistory *h) { return h->undo->len > 0; }
gboolean sh_history_can_redo(ShHistory *h) { return h->redo->len > 0; }
guint64 sh_history_top(ShHistory *h) { return h->undo->len ? ((ShUndo *)h->undo->pdata[h->undo->len - 1])->id : 0; }

void sh_undo_begin(ShHistory *h, ShSheet *sheet, ShRange sel) {
  if (h->cur) sh_undo_end(h);
  ShUndo *u = g_new0(ShUndo, 1);
  u->sheet = sheet;
  u->sel = sel;
  u->cells = g_array_new(FALSE, FALSE, sizeof(CellRec));
  u->cols = g_array_new(FALSE, FALSE, sizeof(ColRec));
  u->rows = g_array_new(FALSE, FALSE, sizeof(RowRec));
  u->snaps = g_ptr_array_new_with_free_func((GDestroyNotify)snap_free);
  u->extras = g_array_new(FALSE, FALSE, sizeof(ExtrasRec));
  u->added = g_ptr_array_new();
  u->renamed = g_array_new(FALSE, FALSE, sizeof(NameRec));
  u->frozen = g_array_new(FALSE, FALSE, sizeof(FreezeRec));
  u->papers = g_array_new(FALSE, FALSE, sizeof(PaperRec));
  u->merges = g_array_new(FALSE, FALSE, sizeof(MergeRec));
  u->book = h->book;
  static guint64 ids;
  u->id = ++ids;
  u->seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  h->cur = u;
}

static gboolean first_time(ShUndo *u, char kind, ShSheet *sh, int r, int c) {
  char key[64];
  g_snprintf(key, sizeof key, "%c%p:%d:%d", kind, (void *)sh, r, c);
  if (g_hash_table_contains(u->seen, key)) return FALSE;
  g_hash_table_add(u->seen, g_strdup(key));
  return TRUE;
}

static gboolean snapped(ShUndo *u, ShSheet *sh) {
  for (guint i = 0; i < u->snaps->len; i++) if (((Snap *)u->snaps->pdata[i])->sheet == sh) return TRUE;
  return FALSE;
}

static void capture_cell(ShSheet *sh, int r, int c, CellRec *rec) {
  ShCell *cell = sh_cell(sh, r, c);
  rec->sheet = sh; rec->r = r; rec->c = c;
  rec->present = cell != NULL;
  if (cell) rec->cell = *cell;
  else memset(&rec->cell, 0, sizeof rec->cell);
  const char *f = cell && (cell->flags & SH_CELL_FORMULA) ? sh_formula(sh, r, c) : NULL;
  rec->f = g_strdup(f);
  ShRow *row = sh_row(sh, r);
  rec->height = row ? row->height : 0;
  rec->auto_h = row ? row->auto_h : 0;
}

void sh_undo_cell(ShHistory *h, ShSheet *sh, int r, int c) {
  ShUndo *u = h->cur;
  sh->dirty = TRUE;
  if (!u || snapped(u, sh) || !first_time(u, 'c', sh, r, c)) return;
  CellRec rec;
  capture_cell(sh, r, c, &rec);
  g_array_append_val(u->cells, rec);
}

void sh_undo_col(ShHistory *h, ShSheet *sh, int c) {
  ShUndo *u = h->cur;
  sh->dirty = TRUE;
  if (!u || snapped(u, sh) || !first_time(u, 'k', sh, 0, c)) return;
  ColRec rec = {sh, c, {0}};
  if (c < (int)sh->cols->len) rec.col = g_array_index(sh->cols, ShCol, c);
  g_array_append_val(u->cols, rec);
}

void sh_undo_row(ShHistory *h, ShSheet *sh, int r) {
  ShUndo *u = h->cur;
  sh->dirty = TRUE;
  if (!u || snapped(u, sh) || !first_time(u, 'r', sh, r, 0)) return;
  RowRec rec = {sh, r, 0, 0, 0, 0};
  ShRow *row = sh_row(sh, r);
  if (row) { rec.height = row->height; rec.custom = row->custom; rec.hidden = row->hidden; rec.filtered = row->filtered; }
  g_array_append_val(u->rows, rec);
}

void sh_undo_snapshot(ShHistory *h, ShSheet *sh) {
  ShUndo *u = h->cur;
  sh->dirty = TRUE;
  if (!u || snapped(u, sh)) return;
  g_ptr_array_add(u->snaps, snap_take(sh));
}

void sh_undo_extras(ShHistory *h, ShSheet *sh) {
  ShUndo *u = h->cur;
  if (!u || snapped(u, sh) || !first_time(u, 'x', sh, 0, 0)) return;
  ExtrasRec rec = {sh, sh_extras_copy(sh->x)};
  g_array_append_val(u->extras, rec);
}

void sh_edit_freeze(ShHistory *h, ShSheet *sh, int rows, int cols) {
  ShUndo *u = h->cur;
  if (sh->freeze_rows == rows && sh->freeze_cols == cols) return;
  if (u && !snapped(u, sh) && first_time(u, 'f', sh, 0, 0)) {
    FreezeRec rec = {sh, sh->freeze_rows, sh->freeze_cols};
    g_array_append_val(u->frozen, rec);
  }
  sh->freeze_rows = rows; sh->freeze_cols = cols;
  sh->dirty = TRUE;
}

static void undo_book(ShHistory *h) {
  ShUndo *u = h->cur;
  if (!u || u->names) return;
  u->names = sh_names_copy(h->book->names);
  u->ops = g_array_copy(h->book->ops);
}

static void apply(ShHistory *h, ShUndo *u, gboolean reverse);

void sh_undo_cancel(ShHistory *h) {
  ShUndo *u = h->cur;
  if (!u) return;
  h->cur = NULL;
  apply(h, u, TRUE);
  g_clear_pointer(&u->seen, g_hash_table_destroy);
  undo_free(u);
}

gboolean sh_undo_end(ShHistory *h) {
  ShUndo *u = h->cur;
  if (!u) return FALSE;
  h->cur = NULL;
  g_clear_pointer(&u->seen, g_hash_table_destroy);
  if (!u->cells->len && !u->cols->len && !u->rows->len && !u->snaps->len && !u->extras->len && !u->added->len && !u->renamed->len && !u->frozen->len &&
      !u->papers->len && !u->merges->len && !u->names) {
    undo_free(u);
    return FALSE;
  }
  g_ptr_array_add(h->undo, u);
  if (h->undo->len > MAX_UNDO) g_ptr_array_remove_index(h->undo, 0);
  g_ptr_array_set_size(h->redo, 0);
  return TRUE;
}

static void touch_row(ShSheet *sh, int r) {
  ShRow *row = sh_row(sh, r);
  if (!row) return;
  row->auto_h = 0;
  if (!row->custom) row->height = 0;
}

static void cell_swap(CellRec *rec) {
  CellRec now;
  capture_cell(rec->sheet, rec->r, rec->c, &now);
  ShSheet *sh = rec->sheet;
  guint64 k = sh_key(rec->r, rec->c);
  if (rec->present) {
    ShCell *dst = sh_cell_ensure(sh, rec->r, rec->c);
    *dst = rec->cell;
    if (rec->f) g_hash_table_replace(sh->formulas, g_memdup2(&k, sizeof k), g_strdup(rec->f));
    else g_hash_table_remove(sh->formulas, &k);
  } else {
    sh_cell_remove(sh, rec->r, rec->c);
    g_hash_table_remove(sh->formulas, &k);
  }
  sh->dirty = TRUE;
  ShRow *row = sh_row(sh, rec->r);
  if (row) { row->auto_h = rec->auto_h; if (!row->custom) row->height = rec->height; }
  g_free(rec->f);
  *rec = now;
}

static void col_swap(ColRec *rec) {
  ShCol now = {0};
  if (rec->c < (int)rec->sheet->cols->len) now = g_array_index(rec->sheet->cols, ShCol, rec->c);
  *sh_col_ensure(rec->sheet, rec->c) = rec->col;
  rec->col = now;
  rec->sheet->dirty = TRUE;
}

static void row_swap(RowRec *rec) {
  ShRow *row = sh_row_ensure(rec->sheet, rec->r);
  RowRec now = {rec->sheet, rec->r, row->height, row->custom, row->hidden, row->filtered};
  row->height = rec->height; row->custom = rec->custom; row->hidden = rec->hidden; row->filtered = rec->filtered;
  row->auto_h = 0;
  *rec = now;
  rec->sheet->dirty = TRUE;
}

static void name_swap(NameRec *n) {
  SWAP(char *, n->sheet->name, n->name);
  SWAP(char *, n->sheet->file_name, n->file_name);
}

static void apply(ShHistory *h, ShUndo *u, gboolean reverse) {
  if (!reverse) for (guint i = 0; i < u->added->len; i++) g_ptr_array_add(h->book->sheets, u->added->pdata[i]);
  for (guint i = 0; i < u->renamed->len; i++) name_swap(&g_array_index(u->renamed, NameRec, reverse ? u->renamed->len - 1 - i : i));
  if (reverse) for (guint i = u->snaps->len; i > 0; i--) snap_swap(u->snaps->pdata[i - 1]);
  guint n = u->cells->len;
  for (guint i = 0; i < n; i++) cell_swap(&g_array_index(u->cells, CellRec, reverse ? n - 1 - i : i));
  for (guint i = 0; i < u->cols->len; i++) col_swap(&g_array_index(u->cols, ColRec, i));
  for (guint i = 0; i < u->rows->len; i++) row_swap(&g_array_index(u->rows, RowRec, i));
  for (guint i = 0; i < u->extras->len; i++) {
    ExtrasRec *e = &g_array_index(u->extras, ExtrasRec, i);
    SWAP(ShExtras *, e->sheet->x, e->x);
  }
  for (guint i = 0; i < u->frozen->len; i++) {
    FreezeRec *f = &g_array_index(u->frozen, FreezeRec, i);
    SWAP(int, f->sheet->freeze_rows, f->rows);
    SWAP(int, f->sheet->freeze_cols, f->cols);
    f->sheet->dirty = TRUE;
  }
  for (guint i = 0; i < u->papers->len; i++) {
    PaperRec *p = &g_array_index(u->papers, PaperRec, i);
    GArray *b0 = p->sheet->paper.breaks[0], *b1 = p->sheet->paper.breaks[1];
    SWAP(ShPaper, p->sheet->paper, p->paper);
    p->paper.breaks[0] = p->sheet->paper.breaks[0]; p->paper.breaks[1] = p->sheet->paper.breaks[1];
    p->sheet->paper.breaks[0] = b0; p->sheet->paper.breaks[1] = b1;
    SWAP(guint32, p->sheet->tab_color, p->tab_color);
    SWAP(gboolean, p->sheet->tab_changed, p->tab_changed);
    p->sheet->dirty = TRUE;
  }
  for (guint i = 0; i < u->merges->len; i++) {
    MergeRec *m = &g_array_index(u->merges, MergeRec, i);
    SWAP(GArray *, m->sheet->merges, m->merges);
    m->sheet->dirty = TRUE;
  }
  if (u->names) {
    SWAP(GPtrArray *, h->book->names, u->names);
    SWAP(GArray *, h->book->ops, u->ops);
  }
  if (!reverse) for (guint i = 0; i < u->snaps->len; i++) snap_swap(u->snaps->pdata[i]);
  if (reverse) for (guint i = u->added->len; i > 0; i--) g_ptr_array_remove(h->book->sheets, u->added->pdata[i - 1]);
}

ShSheet *sh_history_undo(ShHistory *h, ShRange *sel) {
  if (h->cur) sh_undo_end(h);
  if (!h->undo->len) return NULL;
  ShUndo *u = g_ptr_array_steal_index(h->undo, h->undo->len - 1);
  apply(h, u, TRUE);
  g_ptr_array_add(h->redo, u);
  if (sel) *sel = u->sel;
  return u->sheet;
}

ShSheet *sh_history_redo(ShHistory *h, ShRange *sel) {
  if (h->cur) sh_undo_end(h);
  if (!h->redo->len) return NULL;
  ShUndo *u = g_ptr_array_steal_index(h->redo, h->redo->len - 1);
  apply(h, u, FALSE);
  g_ptr_array_add(h->undo, u);
  if (sel) *sel = u->sel;
  return u->sheet;
}

static guint32 derive(ShBook *b, guint32 base, ShStyleProp prop, ShStyleVal v) {
  ShStyle st;
  memcpy(&st, sh_book_get_style(b, base), sizeof st);
  switch (prop) {
  case SH_SET_BOLD: st.bold = v.ival; break;
  case SH_SET_ITALIC: st.italic = v.ival; break;
  case SH_SET_UNDERLINE: st.underline = v.ival; break;
  case SH_SET_STRIKE: st.strike = v.ival; break;
  case SH_SET_SIZE: st.size = (float)v.dval; break;
  case SH_SET_COLOR: st.color = v.uval; break;
  case SH_SET_FILL: st.fill = v.uval; break;
  case SH_SET_HALIGN: st.halign = v.ival; break;
  case SH_SET_WRAP: st.wrap = v.ival; break;
  case SH_SET_NUMFMT: st.numfmt = v.sval ? sh_intern(b, v.sval) : NULL; st.x_numfmt = -1; break;
  case SH_SET_VALIGN: st.valign = v.ival; break;
  case SH_SET_ROTATION: st.rotation = (short)v.ival; break;
  }
  return sh_book_style(b, &st);
}

static const char *restyle_rich(ShBook *b, const char *str, ShStyleProp prop, ShStyleVal v) {
  const ShRich *rich = sh_rich(b, str);
  if (!rich || prop > SH_SET_COLOR) return str;
  ShRun *runs = g_memdup2(rich->runs, rich->n * sizeof(ShRun));
  for (guint i = 0; i < rich->n; i++) {
    ShRun *r = &runs[i];
    if (r->plain) continue;
    switch (prop) {
    case SH_SET_BOLD: r->bold = v.ival; break;
    case SH_SET_ITALIC: r->italic = v.ival; break;
    case SH_SET_UNDERLINE: r->underline = v.ival; break;
    case SH_SET_STRIKE: r->strike = v.ival; break;
    case SH_SET_SIZE: r->size = (float)v.dval; break;
    default: r->color = v.uval; break;
    }
  }
  const char *res = sh_intern_rich(b, str, runs, rich->n);
  g_free(runs);
  return res;
}

static guint32 with_numfmt(ShBook *b, guint32 base, const char *code) {
  ShStyleVal v = {0};
  v.sval = code;
  return derive(b, base, SH_SET_NUMFMT, v);
}

ShRange sh_range_clamp_used(ShSheet *sh, ShRange r) {
  int ur, uc;
  sh_sheet_used(sh, &ur, &uc);
  if (r.r2 - r.r1 > 5000) r.r2 = MAX(r.r1, MIN(r.r2, ur - 1));
  if (r.c2 - r.c1 > 200) r.c2 = MAX(r.c1, MIN(r.c2, uc - 1));
  return r;
}

void sh_edit_style(ShHistory *h, ShSheet *sh, ShRange range, ShStyleProp prop, ShStyleVal val) {
  ShBook *b = h->book;
  range = sh_range_clamp_used(sh, range);
  GHashTable *memo = g_hash_table_new(g_direct_hash, g_direct_equal);
  for (int r = range.r1; r <= range.r2; r++) {
    for (int c = range.c1; c <= range.c2; c++) {
      ShCell *cell = sh_cell(sh, r, c);
      guint32 base = sh_style_at(sh, r, c);
      gpointer d;
      guint32 id;
      if (g_hash_table_lookup_extended(memo, GUINT_TO_POINTER(base), NULL, &d)) id = GPOINTER_TO_UINT(d);
      else {
        id = derive(b, base, prop, val);
        g_hash_table_insert(memo, GUINT_TO_POINTER(base), GUINT_TO_POINTER(id));
      }
      const char *str = cell && cell->type == SH_STR ? restyle_rich(b, cell->v.str, prop, val) : NULL;
      if (id == base && (!str || str == cell->v.str)) continue;
      sh_undo_cell(h, sh, r, c);
      cell = sh_cell_ensure(sh, r, c);
      cell->style = id;
      if (str) cell->v.str = str;
    }
    if (prop == SH_SET_SIZE || prop == SH_SET_WRAP || prop == SH_SET_BOLD || prop == SH_SET_ROTATION) touch_row(sh, r);
  }
  g_hash_table_destroy(memo);
}

static void clear_value(ShSheet *sh, int r, int c);

static void border_side(ShHistory *h, ShSheet *sh, GHashTable *memo, int r, int c, int side, int style, guint32 color) {
  if (r < 0 || c < 0 || r >= SH_MAX_ROWS || c >= SH_MAX_COLS) return;
  ShBook *b = h->book;
  guint32 base = sh_style_at(sh, r, c);
  const ShStyle *was = sh_book_get_style(b, base);
  if (was->border[side] == style && (style == SH_B_NONE || was->bcolor[side] == color)) return;
  if (style == SH_B_NONE && !sh_cell(sh, r, c) && !base) return;
  char key[48];
  g_snprintf(key, sizeof key, "%u:%d:%d:%x", base, side, style, color);
  guint32 id = GPOINTER_TO_UINT(g_hash_table_lookup(memo, key));
  if (!id) {
    ShStyle st;
    memcpy(&st, was, sizeof st);
    st.border[side] = (guint8)style;
    st.bcolor[side] = style == SH_B_NONE ? 0 : color;
    st.x_border = -1;
    id = sh_book_style(b, &st) + 1;
    g_hash_table_insert(memo, g_strdup(key), GUINT_TO_POINTER(id));
  }
  sh_undo_cell(h, sh, r, c);
  sh_cell_ensure(sh, r, c)->style = id - 1;
}

void sh_edit_borders(ShHistory *h, ShSheet *sh, ShRange g, ShBorderWhere where, int style, guint32 color) {
  g = sh_range_clamp_used(sh, g);
  GHashTable *memo = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  if (where == SH_BORDER_CLEAR) style = SH_B_NONE;
  for (int r = g.r1; r <= g.r2; r++)
    for (int c = g.c1; c <= g.c2; c++) {
      gboolean on[4] = {FALSE, FALSE, FALSE, FALSE};
      gboolean first_c = c == g.c1, last_c = c == g.c2, first_r = r == g.r1, last_r = r == g.r2;
      switch (where) {
      case SH_BORDER_ALL: case SH_BORDER_CLEAR: on[0] = on[1] = on[2] = on[3] = TRUE; break;
      case SH_BORDER_INNER: on[SH_SIDE_L] = !first_c; on[SH_SIDE_R] = !last_c; on[SH_SIDE_T] = !first_r; on[SH_SIDE_B] = !last_r; break;
      case SH_BORDER_HORIZONTAL: on[SH_SIDE_T] = !first_r; on[SH_SIDE_B] = !last_r; break;
      case SH_BORDER_VERTICAL: on[SH_SIDE_L] = !first_c; on[SH_SIDE_R] = !last_c; break;
      case SH_BORDER_OUTER: on[SH_SIDE_L] = first_c; on[SH_SIDE_R] = last_c; on[SH_SIDE_T] = first_r; on[SH_SIDE_B] = last_r; break;
      case SH_BORDER_LEFT: on[SH_SIDE_L] = first_c; break;
      case SH_BORDER_TOP: on[SH_SIDE_T] = first_r; break;
      case SH_BORDER_RIGHT: on[SH_SIDE_R] = last_c; break;
      case SH_BORDER_BOTTOM: on[SH_SIDE_B] = last_r; break;
      }
      for (int k = 0; k < 4; k++) if (on[k]) border_side(h, sh, memo, r, c, k, style, color);
      if (style == SH_B_NONE || where == SH_BORDER_CLEAR) {
        if (on[SH_SIDE_L] && first_c) border_side(h, sh, memo, r, c - 1, SH_SIDE_R, SH_B_NONE, 0);
        if (on[SH_SIDE_R] && last_c) border_side(h, sh, memo, r, c + 1, SH_SIDE_L, SH_B_NONE, 0);
        if (on[SH_SIDE_T] && first_r) border_side(h, sh, memo, r - 1, c, SH_SIDE_B, SH_B_NONE, 0);
        if (on[SH_SIDE_B] && last_r) border_side(h, sh, memo, r + 1, c, SH_SIDE_T, SH_B_NONE, 0);
      } else {
        if (on[SH_SIDE_L] && first_c && c > 0 && sh_book_get_style(h->book, sh_style_at(sh, r, c - 1))->border[SH_SIDE_R]) border_side(h, sh, memo, r, c - 1, SH_SIDE_R, style, color);
        if (on[SH_SIDE_R] && last_c && sh_book_get_style(h->book, sh_style_at(sh, r, c + 1))->border[SH_SIDE_L]) border_side(h, sh, memo, r, c + 1, SH_SIDE_L, style, color);
        if (on[SH_SIDE_T] && first_r && r > 0 && sh_book_get_style(h->book, sh_style_at(sh, r - 1, c))->border[SH_SIDE_B]) border_side(h, sh, memo, r - 1, c, SH_SIDE_B, style, color);
        if (on[SH_SIDE_B] && last_r && sh_book_get_style(h->book, sh_style_at(sh, r + 1, c))->border[SH_SIDE_T]) border_side(h, sh, memo, r + 1, c, SH_SIDE_T, style, color);
      }
    }
  g_hash_table_destroy(memo);
}

static void undo_merges(ShHistory *h, ShSheet *sh) {
  ShUndo *u = h->cur;
  sh->dirty = TRUE;
  if (!u || snapped(u, sh) || !first_time(u, 'm', sh, 0, 0)) return;
  MergeRec rec = {sh, g_array_copy(sh->merges)};
  g_array_append_val(u->merges, rec);
}

static gboolean overlaps(const ShRange *a, const ShRange *b) { return a->r1 <= b->r2 && a->r2 >= b->r1 && a->c1 <= b->c2 && a->c2 >= b->c1; }

gboolean sh_merge_loses(ShSheet *sh, ShRange g) {
  for (int r = g.r1; r <= MIN(g.r2, (int)sh->rows->len - 1); r++) {
    const ShRow *row = sh_row(sh, r);
    for (guint i = 0; row && i < row->n; i++) {
      const ShCell *c = &row->cells[i];
      if (c->col < g.c1 || c->col > g.c2 || (r == g.r1 && c->col == g.c1)) continue;
      if (c->type != SH_EMPTY || (c->flags & SH_CELL_FORMULA)) return TRUE;
    }
  }
  return FALSE;
}

gboolean sh_edit_merge(ShHistory *h, ShSheet *sh, ShRange g, gboolean merge) {
  gboolean any = FALSE;
  for (guint i = 0; i < sh->merges->len && !any; i++) any = overlaps(&g_array_index(sh->merges, ShRange, i), &g);
  if (!merge) {
    if (!any) return FALSE;
    undo_merges(h, sh);
    for (guint i = sh->merges->len; i > 0; i--)
      if (overlaps(&g_array_index(sh->merges, ShRange, i - 1), &g)) g_array_remove_index(sh->merges, i - 1);
    for (int r = g.r1; r <= MIN(g.r2, (int)sh->rows->len - 1); r++) touch_row(sh, r);
    return TRUE;
  }
  if (g.r1 == g.r2 && g.c1 == g.c2) return FALSE;
  if ((double)(g.r2 - g.r1 + 1) * (g.c2 - g.c1 + 1) > 1e6 || !sh_edit_allowed(sh, g)) return FALSE;
  for (guint i = 0; i < sh->x->tables->len; i++) if (overlaps(&((ShTable *)sh->x->tables->pdata[i])->range, &g)) return FALSE;
  for (guint i = 0; i < sh->merges->len; i++)
    if (!memcmp(&g_array_index(sh->merges, ShRange, i), &g, sizeof g)) return FALSE;
  undo_merges(h, sh);
  for (guint i = sh->merges->len; i > 0; i--)
    if (overlaps(&g_array_index(sh->merges, ShRange, i - 1), &g)) g_array_remove_index(sh->merges, i - 1);
  for (int r = g.r1; r <= MIN(g.r2, (int)sh->rows->len - 1); r++) {
    const ShRow *row = sh_row(sh, r);
    for (guint i = row ? row->n : 0; i > 0; i--) {
      const ShCell *c = &row->cells[i - 1];
      int col = c->col;
      if (col < g.c1 || col > g.c2 || (r == g.r1 && col == g.c1) || (c->type == SH_EMPTY && !(c->flags & SH_CELL_FORMULA))) continue;
      sh_undo_cell(h, sh, r, col);
      clear_value(sh, r, col);
      row = sh_row(sh, r);
    }
    touch_row(sh, r);
  }
  g_array_append_val(sh->merges, g);
  return TRUE;
}

void sh_edit_hide(ShHistory *h, ShSheet *sh, gboolean rows, int a, int b, gboolean hidden) {
  if (rows) {
    if (!hidden) b = MIN(b, (int)sh->rows->len - 1);
    for (int r = a; r <= b; r++) {
      ShRow *row = sh_row(sh, r);
      if (!hidden && (!row || (!row->hidden && !row->filtered))) continue;
      if (hidden && row && row->hidden) continue;
      sh_undo_row(h, sh, r);
      row = sh_row_ensure(sh, r);
      row->hidden = hidden;
      if (!hidden) row->filtered = FALSE;
    }
  } else {
    if (!hidden) b = MIN(b, (int)sh->cols->len - 1);
    for (int c = a; c <= b; c++) {
      ShCol *col = c < (int)sh->cols->len ? &g_array_index(sh->cols, ShCol, c) : NULL;
      if (!hidden ? !col || !col->hidden : col && col->hidden) continue;
      sh_undo_col(h, sh, c);
      col = sh_col_ensure(sh, c);
      col->hidden = hidden;
      if (!hidden && col->width < 2) col->width = 0;
    }
  }
}

void sh_edit_row_height(ShHistory *h, ShSheet *sh, int a, int b, float px) {
  for (int r = a; r <= b; r++) {
    ShRow *row = sh_row(sh, r);
    if (px <= 0 && (!row || !row->custom)) continue;
    if (row && row->custom && fabsf(row->height - px) < .01f) continue;
    sh_undo_row(h, sh, r);
    if (px > 0) sh_set_row_height(sh, r, px, TRUE);
    else { row = sh_row_ensure(sh, r); row->custom = FALSE; row->height = 0; row->auto_h = 0; }
  }
}

static void undo_paper(ShHistory *h, ShSheet *sh) {
  ShUndo *u = h->cur;
  sh->dirty = TRUE;
  if (!u || !first_time(u, 'p', sh, 0, 0)) return;
  PaperRec rec = {sh, sh->paper, sh->tab_color, sh->tab_changed};
  rec.paper.breaks[0] = rec.paper.breaks[1] = NULL;
  g_array_append_val(u->papers, rec);
}

void sh_edit_paper(ShHistory *h, ShSheet *sh, const ShPaper *p) {
  ShPaper n = *p;
  n.breaks[0] = sh->paper.breaks[0]; n.breaks[1] = sh->paper.breaks[1];
  n.changed = TRUE;
  n.titles_changed = sh->paper.titles_changed;
  const ShPaper *o = &sh->paper;
  gboolean same = o->scale == n.scale && o->fit == n.fit && o->fit_w == n.fit_w && o->fit_h == n.fit_h && o->grid == n.grid &&
                  o->hcenter == n.hcenter && o->vcenter == n.vcenter && o->size == n.size && o->orient == n.orient &&
                  o->has_margins == n.has_margins && (!n.has_margins || !memcmp(o->margin, n.margin, sizeof n.margin));
  if (same) return;
  undo_paper(h, sh);
  sh->paper = n;
}

void sh_edit_tab_color(ShHistory *h, ShSheet *sh, guint32 color) {
  if (sh->tab_color == color) return;
  undo_paper(h, sh);
  sh->tab_color = color;
  sh->tab_changed = TRUE;
}

void sh_edit_titles(ShHistory *h, ShSheet *sh, int r1, int r2, int c1, int c2) {
  ShBook *b = h->book;
  int ix = -1;
  for (guint i = 0; i < b->sheets->len; i++) if (b->sheets->pdata[i] == sh) ix = i;
  if (ix < 0) return;
  GString *f = g_string_new(NULL);
  char *q = sh_sheet_quoted(sh->name);
  if (c1 >= 0 && c2 >= c1) {
    char a[8], z[8];
    sh_col_name(c1, a); sh_col_name(c2, z);
    g_string_append_printf(f, "%s!$%s:$%s", q, a, z);
  }
  if (r1 >= 0 && r2 >= r1) g_string_append_printf(f, "%s%s!$%d:$%d", f->len ? "," : "", q, r1 + 1, r2 + 1);
  g_free(q);
  ShName *have = NULL;
  for (guint i = 0; i < b->names->len; i++) {
    ShName *n = b->names->pdata[i];
    if (n->sheet == ix && !g_ascii_strcasecmp(n->name, "_xlnm.Print_Titles")) have = n;
  }
  if (have ? !g_strcmp0(have->formula, f->str) : !f->len) { g_string_free(f, TRUE); return; }
  undo_book(h);
  undo_paper(h, sh);
  sh->paper.titles_changed = TRUE;
  if (have) g_ptr_array_remove(b->names, have);
  if (f->len) sh_name_add(b->names, "_xlnm.Print_Titles", f->str, ix);
  g_string_free(f, TRUE);
}

static void clear_value(ShSheet *sh, int r, int c) {
  ShCell *cell = sh_cell(sh, r, c);
  if (!cell) return;
  if (!cell->style) { sh_cell_remove(sh, r, c); return; }
  sh_set_formula(sh, r, c, NULL);
  cell = sh_cell(sh, r, c);
  cell->type = SH_EMPTY;
  cell->flags = 0;
  cell->v.num = 0;
}

static gboolean in_fixed_array(ShSheet *sh, int r, int c) {
  ShCell *cell = sh_cell(sh, r, c);
  if (!cell || !(cell->flags & SH_CELL_SPILL)) return FALSE;
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, sh->arrays);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const ShRange *a = v;
    if (r < a->r1 || r > a->r2 || c < a->c1 || c > a->c2) continue;
    ShCell *anchor = sh_cell(sh, (int)(*(guint64 *)k >> 16), (int)(*(guint64 *)k & 0xFFFF));
    if (anchor && (anchor->flags & SH_CELL_ARRAY) && !(anchor->flags & SH_CELL_DYN)) return TRUE;
  }
  return FALSE;
}

gboolean sh_edit_whole(ShSheet *sh, gboolean rows, int at, int n) {
  GArray *t = sh->x->dtables;
  for (guint i = 0; t && i < t->len; i++) {
    const ShRange *a = &g_array_index(t, ShDataTable, i).ref;
    int lo = rows ? a->r1 : a->c1, hi = rows ? a->r2 : a->c2;
    if (n > 0 ? at > lo && at <= hi : at <= hi && at - n > lo && !(at <= lo && at - n > hi)) return FALSE;
  }
  return TRUE;
}

gboolean sh_edit_allowed(ShSheet *sh, ShRange rg) {
  for (guint i = 0; sh->x->dtables && i < sh->x->dtables->len; i++) {
    const ShRange *a = &g_array_index(sh->x->dtables, ShDataTable, i).ref;
    if (rg.r1 > a->r2 || rg.r2 < a->r1 || rg.c1 > a->c2 || rg.c2 < a->c1) continue;
    if (a->r1 < rg.r1 || a->r2 > rg.r2 || a->c1 < rg.c1 || a->c2 > rg.c2) return FALSE;
  }
  if (!g_hash_table_size(sh->arrays)) return TRUE;
  rg = sh_range_clamp_used(sh, rg);
  for (int r = rg.r1; r <= rg.r2; r++)
    for (int c = rg.c1; c <= rg.c2; c++) {
      if (!in_fixed_array(sh, r, c)) continue;
      GHashTableIter it;
      gpointer v;
      gboolean covered = FALSE;
      g_hash_table_iter_init(&it, sh->arrays);
      while (g_hash_table_iter_next(&it, NULL, &v)) {
        const ShRange *a = v;
        if (r >= a->r1 && r <= a->r2 && c >= a->c1 && c <= a->c2)
          covered |= a->r1 >= rg.r1 && a->r2 <= rg.r2 && a->c1 >= rg.c1 && a->c2 <= rg.c2;
      }
      if (!covered) return FALSE;
    }
  return TRUE;
}

static void sync_table_header(ShHistory *h, ShSheet *sh, int r, int c) {
  ShBook *b = h->book;
  for (guint i = 0; i < sh->x->tables->len; i++) {
    ShTable *t = sh->x->tables->pdata[i];
    if (!t->header_rows || r != t->range.r1 || c < t->range.c1 || c > t->range.c2) continue;
    guint k = c - t->range.c1;
    if (k >= t->cols->len) return;
    sh_undo_extras(h, sh);
    t = sh->x->tables->pdata[i];
    char *old = g_strdup(t->cols->pdata[k]);
    ShCell *cell = sh_cell(sh, r, c);
    char *name = cell ? sh_cell_display(b, cell, NULL) : g_strdup("");
    char *base = *name ? g_strdup(name) : g_strdup_printf(_("Столбец%u"), k + 1);
    for (int n = 1;; n++) {
      g_free(name);
      name = n == 1 ? g_strdup(base) : g_strdup_printf("%s%d", base, n);
      gboolean dup = FALSE;
      for (guint j = 0; j < t->cols->len; j++)
        if (j != k) { char *x = g_utf8_casefold(t->cols->pdata[j], -1), *y = g_utf8_casefold(name, -1); dup |= !strcmp(x, y); g_free(x); g_free(y); }
      if (!dup) break;
    }
    if (!cell || cell->type != SH_STR || strcmp(cell->v.str, name)) {
      sh_set_formula(sh, r, c, NULL);
      sh_set_str(b, sh, r, c, name, sh_style_at(sh, r, c));
    }
    if (strcmp(old, name)) {
      g_free(t->cols->pdata[k]);
      t->cols->pdata[k] = g_strdup(name);
      char *tag = g_strdup_printf("%s[", t->name);
      for (guint si = 0; si < b->sheets->len; si++) {
        ShSheet *o = b->sheets->pdata[si];
        GArray *keys = g_array_new(FALSE, FALSE, sizeof(guint64));
        GHashTableIter it;
        gpointer key, f;
        g_hash_table_iter_init(&it, o->formulas);
        while (g_hash_table_iter_next(&it, &key, &f))
          if (strstr(f, tag) || (o == sh && strstr(f, "[@"))) g_array_append_val(keys, *(guint64 *)key);
        for (guint j = 0; j < keys->len; j++) {
          guint64 kk = g_array_index(keys, guint64, j);
          char *nf = g_strdup(g_hash_table_lookup(o->formulas, &kk));
          gboolean changed = FALSE;
          for (guint m = 0; m < 2; m++) {
            char *from = g_strdup_printf(m ? "[@%s]" : "[%s]", old), *to = g_strdup_printf(m ? "[@%s]" : "[%s]", name);
            if (strstr(nf, from)) {
              char **parts = g_strsplit(nf, from, -1);
              g_free(nf);
              nf = g_strjoinv(to, parts);
              g_strfreev(parts);
              changed = TRUE;
            }
            g_free(from); g_free(to);
          }
          if (changed) {
            int fr = (int)(kk >> 16), fc = (int)(kk & 0xFFFF);
            sh_undo_cell(h, o, fr, fc);
            g_hash_table_replace(o->formulas, g_memdup2(&kk, sizeof kk), g_strdup(nf));
          }
          g_free(nf);
        }
        g_array_free(keys, TRUE);
      }
      g_free(tag);
    }
    g_free(old); g_free(name); g_free(base);
    return;
  }
}

void sh_edit_touched(ShHistory *h, ShSheet *sh, int r, int c) {
  touch_row(sh, r);
  if (sh->x->tables->len) sync_table_header(h, sh, r, c);
}

static void edit_input(ShHistory *h, ShSheet *sh, int r, int c, const char *text, gboolean neutral);

static void input(ShHistory *h, ShSheet *sh, int r, int c, const char *text, gboolean neutral) {
  sh_undo_cell(h, sh, r, c);
  touch_row(sh, r);
  edit_input(h, sh, r, c, text, neutral);
  if (sh->x->tables->len) sync_table_header(h, sh, r, c);
}

void sh_edit_input(ShHistory *h, ShSheet *sh, int r, int c, const char *text) { input(h, sh, r, c, text, FALSE); }
void sh_edit_neutral(ShHistory *h, ShSheet *sh, int r, int c, const char *text) { input(h, sh, r, c, text, TRUE); }

void sh_edit_rich(ShHistory *h, ShSheet *sh, int r, int c, const char *text, const ShRun *runs, guint n) {
  sh_undo_cell(h, sh, r, c);
  touch_row(sh, r);
  sh_set_formula(sh, r, c, NULL);
  sh_set_str(h->book, sh, r, c, sh_intern_rich(h->book, text, runs, n), sh_style_at(sh, r, c));
  sh_cell(sh, r, c)->flags = 0;
  if (sh->x->tables->len) sync_table_header(h, sh, r, c);
}

static const char *formula_format(ShBook *b, ShSheet *sh, const char *f) {
  static const char *const day[] = {"DATE", "TODAY", "EDATE", "EOMONTH", "WORKDAY", "WORKDAY.INTL", "DATEVALUE"};
  static const char *const same[] = {"SUM", "MIN", "MAX", "AVERAGE", "MEDIAN", "LARGE", "SMALL", "IF", "ROUND", "SUMIF", "SUMIFS", "SUBTOTAL"};
  while (*f == ' ' || *f == '+' || *f == '-') f++;
  gsize n = strspn(f, "ABCDEFGHIJKLMNOPQRSTUVWXYZ.");
  const char *p = f;
  if (n && f[n] == '(') {
    char *name = g_strndup(f, n);
    const char *code = NULL;
    gboolean inherit = FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(day); i++) if (!strcmp(name, day[i])) code = sh_builtin_numfmt(14);
    if (!strcmp(name, "NOW")) code = sh_builtin_numfmt(22);
    else if (!strcmp(name, "TIME") || !strcmp(name, "TIMEVALUE")) code = "h:mm";
    for (guint i = 0; i < G_N_ELEMENTS(same); i++) inherit |= !strcmp(name, same[i]);
    g_free(name);
    if (code) return strchr(f + n, '-') && strchr(strchr(f + n, '-'), '(') ? NULL : code;
    if (!inherit) return NULL;
    p = f + n + 1;
  }
  char ref[24];
  gsize k = 0;
  while (*p && k < sizeof ref - 1 && (g_ascii_isalnum(*p) || *p == '$')) { if (*p != '$') ref[k++] = *p; p++; }
  ref[k] = 0;
  ShRange q;
  if (!k || *p == '!' || *p == '(' || !sh_parse_range(ref, &q)) return NULL;
  ShCell *cell = sh_cell(sh, q.r1, q.c1);
  const char *code = cell ? sh_book_get_style(b, cell->style)->numfmt : NULL;
  if (!code || sh_numfmt_is_text(code)) return NULL;
  if (sh_numfmt_is_date(code) && (strpbrk(p, "*/") || (*p == '-' && g_ascii_isalpha(p[1])))) return NULL;
  return code;
}

static void edit_input(ShHistory *h, ShSheet *sh, int r, int c, const char *text, gboolean neutral) {
  ShBook *b = h->book;
  if (!text || !*text) { clear_value(sh, r, c); return; }
  guint32 style = sh_style_at(sh, r, c);
  const ShStyle *st = sh_book_get_style(b, style);
  if (text[0] == '=' && text[1]) {
    char *raw = neutral ? sh_formula_from_neutral(text + 1) : sh_formula_from_input(text + 1), *in = sh_ext_spell(b, raw, FALSE), *f = sh_formula_qualify(sh, r, c, in);
    g_free(raw); g_free(in);
    sh_set_formula(sh, r, c, f);
    const char *code = st->numfmt ? NULL : formula_format(b, sh, f);
    g_free(f);
    if (code) style = with_numfmt(b, style, code);
    ShCell *cell = sh_cell(sh, r, c);
    cell->style = style;
    cell->type = SH_ERR;
    cell->flags = SH_CELL_FORMULA | SH_CELL_DYN;
    cell->v.str = sh_intern(b, "#NAME?");
    return;
  }
  sh_set_formula(sh, r, c, NULL);
  ShCell *cell = sh_cell(sh, r, c);
  if (cell) cell->flags &= SH_CELL_QUOTED | SH_CELL_BARE;
  if (text[0] == '\'' || sh_numfmt_is_text(st->numfmt)) {
    sh_set_str(b, sh, r, c, text[0] == '\'' ? text + 1 : text, style);
    return;
  }
  double v;
  ShInputKind k = neutral ? sh_parse_neutral(text, b->date1904, &v) : sh_parse_input(text, b->date1904, &v);
  switch (k) {
  case SH_IN_NUMBER: sh_set_num(sh, r, c, v, style); break;
  case SH_IN_PERCENT: {
    if (!st->numfmt || !strchr(st->numfmt, '%')) {
      double pct = v * 100;
      style = with_numfmt(b, style, fabs(pct - round(pct)) < 1e-9 ? "0%" : "0.00%");
    }
    sh_set_num(sh, r, c, v, style);
    break;
  }
  case SH_IN_DATE: {
    if (!sh_numfmt_is_date(st->numfmt)) {
      const char *code = sh_builtin_numfmt(14);
      if (v < 1) code = strchr(strchr(text, ':') + 1, ':') ? "hh:mm:ss" : "hh:mm";
      else if (v != floor(v)) code = sh_date_time_code();
      style = with_numfmt(b, style, code);
    }
    sh_set_num(sh, r, c, v, style);
    break;
  }
  case SH_IN_CURRENCY: {
    const char *code = "#,##0.00\\ \"₽\"";
    if (strchr(text, '$')) code = "\"$\"#,##0.00";
    else if (strstr(text, "€")) code = "#,##0.00\\ \"€\"";
    else if (strstr(text, "₸")) code = "#,##0.00\\ \"₸\"";
    else if (strstr(text, "£")) code = "\"£\"#,##0.00";
    if (!st->numfmt || (!strstr(st->numfmt, "₽") && !strchr(st->numfmt, '$') && !strstr(st->numfmt, "€") && !strstr(st->numfmt, "₸")))
      style = with_numfmt(b, style, code);
    sh_set_num(sh, r, c, v, style);
    break;
  }
  case SH_IN_BOOL: sh_set_bool(sh, r, c, v != 0, style); break;
  default:
    if (strchr(text, '\n') && !st->wrap) { ShStyleVal w = {.ival = 1}; style = derive(b, style, SH_SET_WRAP, w); }
    sh_set_str(b, sh, r, c, text, style);
    break;
  }
}

void sh_edit_drop_tables(ShHistory *h, ShSheet *sh, ShRange rg) {
  for (guint i = sh->x->dtables ? sh->x->dtables->len : 0; i > 0; i--) {
    const ShRange *a = &g_array_index(sh->x->dtables, ShDataTable, i - 1).ref;
    if (a->r1 < rg.r1 || a->r2 > rg.r2 || a->c1 < rg.c1 || a->c2 > rg.c2) continue;
    sh_undo_extras(h, sh);
    g_array_remove_index(sh->x->dtables, i - 1);
  }
}

static gboolean object_twin(const ShObject *a, const ShObject *b) {
  return a == b || (a->index >= 0 && a->index == b->index && a->sub[2] > 0 && b->sub[2] > 0);
}

void sh_edit_object_delete(ShHistory *h, ShSheet *sh, int index) {
  sh_undo_extras(h, sh);
  sh->dirty = TRUE;
  GPtrArray *a = sh->x->objects;
  ShObject key = *(ShObject *)a->pdata[index];
  if (key.index >= 0) {
    if (!sh->x->gone) sh->x->gone = g_array_new(FALSE, FALSE, sizeof(int));
    g_array_append_val(sh->x->gone, key.index);
  }
  const ShObject *self = a->pdata[index];
  for (guint i = a->len; i > 0; i--) {
    const ShObject *o = a->pdata[i - 1];
    if (o == self || object_twin(o, &key)) g_ptr_array_remove_index(a, i - 1);
  }
}

void sh_edit_clear(ShHistory *h, ShSheet *sh, ShRange range) {
  sh_edit_drop_tables(h, sh, range);
  range = sh_range_clamp_used(sh, range);
  for (int r = range.r1; r <= range.r2; r++) {
    ShRow *row = sh_row(sh, r);
    if (!row) continue;
    GArray *cols = g_array_new(FALSE, FALSE, sizeof(int));
    for (guint i = 0; i < row->n; i++) {
      ShCell *cell = &row->cells[i];
      if (cell->col < range.c1) continue;
      if (cell->col > range.c2) break;
      if (cell->type != SH_EMPTY || (cell->flags & SH_CELL_FORMULA)) { int c = cell->col; g_array_append_val(cols, c); }
    }
    for (guint i = 0; i < cols->len; i++) {
      int c = g_array_index(cols, int, i);
      sh_undo_cell(h, sh, r, c);
      touch_row(sh, r);
      clear_value(sh, r, c);
      if (sh->x->tables->len) sync_table_header(h, sh, r, c);
    }
    g_array_free(cols, TRUE);
  }
}

static int shift_index(int x, int at, int n) {
  if (x < at) return x;
  if (n > 0) return x + n;
  if (x < at - n) return -1;
  return x + n;
}

static void adjust_other_sheets(ShHistory *h, ShSheet *target, gboolean rows, int at, int n) {
  ShBook *b = h->book;
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *o = b->sheets->pdata[i];
    if (o == target || !g_hash_table_size(o->formulas)) continue;
    GPtrArray *keys = g_ptr_array_new();
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, o->formulas);
    while (g_hash_table_iter_next(&it, &k, &v)) g_ptr_array_add(keys, k);
    for (guint j = 0; j < keys->len; j++) {
      guint64 key = *(guint64 *)keys->pdata[j];
      const char *f = g_hash_table_lookup(o->formulas, &key);
      char *nf = sh_formula_adjust(f, target->name, FALSE, rows, at, n);
      if (nf && strcmp(nf, f)) {
        int r = (int)(key >> 16), c = (int)(key & 0xFFFF);
        sh_undo_cell(h, o, r, c);
        g_hash_table_replace(o->formulas, g_memdup2(&key, sizeof key), g_strdup(nf));
      }
      g_free(nf);
    }
    g_ptr_array_free(keys, TRUE);
  }
}

static void shift_formulas(ShSheet *sh, gboolean rows, int at, int n) {
  GHashTable *nt = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, sh->formulas);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    guint64 key = *(guint64 *)k;
    int r = (int)(key >> 16), c = (int)(key & 0xFFFF);
    if (rows) r = shift_index(r, at, n);
    else c = shift_index(c, at, n);
    if (r < 0 || c < 0 || r >= SH_MAX_ROWS || c >= SH_MAX_COLS) continue;
    guint64 nk = sh_key(r, c);
    char *nf = sh_formula_adjust(v, sh->name, TRUE, rows, at, n);
    g_hash_table_replace(nt, g_memdup2(&nk, sizeof nk), nf ? nf : g_strdup(v));
  }
  g_hash_table_destroy(sh->formulas);
  sh->formulas = nt;
}

static void shift_merges(ShSheet *sh, gboolean rows, int at, int n) {
  for (guint i = sh->merges->len; i > 0; i--) {
    ShRange *m = &g_array_index(sh->merges, ShRange, i - 1);
    int *a = rows ? &m->r1 : &m->c1, *z = rows ? &m->r2 : &m->c2;
    if (n > 0) {
      if (*a >= at) { *a += n; *z += n; }
      else if (*z >= at) *z += n;
    } else {
      int d = -n;
      int na = *a < at ? *a : (*a >= at + d ? *a - d : at);
      int nz = *z < at ? *z : (*z >= at + d ? *z - d : at - 1);
      *a = na; *z = nz;
    }
    if (*z < *a || (m->r1 == m->r2 && m->c1 == m->c2) || m->r2 >= SH_MAX_ROWS || m->c2 >= SH_MAX_COLS)
      g_array_remove_index(sh->merges, i - 1);
  }
}

static void shift_arrays(ShSheet *sh, gboolean rows, int at, int n) {
  GHashTable *nt = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, sh->arrays);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    guint64 key = *(guint64 *)k;
    ShRange ref = *(ShRange *)v;
    int r = (int)(key >> 16), c = (int)(key & 0xFFFF);
    if (rows) r = shift_index(r, at, n);
    else c = shift_index(c, at, n);
    if (r < 0 || c < 0 || r >= SH_MAX_ROWS || c >= SH_MAX_COLS || !sh_range_shift(&ref, rows, at, n)) continue;
    key = sh_key(r, c);
    g_hash_table_replace(nt, g_memdup2(&key, sizeof key), g_memdup2(&ref, sizeof ref));
  }
  g_hash_table_destroy(sh->arrays);
  sh->arrays = nt;
}

typedef struct { const char *name; gboolean rows; int at, n; } RemapCtx;

static char *remap_ref(const char *ref, gpointer data) {
  const RemapCtx *x = data;
  char *n = sh_formula_adjust(ref, x->name, FALSE, x->rows, x->at, x->n);
  if (n && !strcmp(n, ref)) g_clear_pointer(&n, g_free);
  return n;
}

static void shift_book(ShHistory *h, ShSheet *sh, gboolean rows, int at, int n) {
  ShBook *b = h->book;
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *o = b->sheets->pdata[i];
    if (o != sh && !o->x->conds->len && !o->x->valids->len && !o->x->links->len && !o->x->objects->len) continue;
    sh_undo_extras(h, o);
    sh_extras_shift(o->x, sh->name, o == sh, rows, at, n);
    for (guint k = 0; k < o->x->objects->len; k++) {
      ShObject *ob = o->x->objects->pdata[k];
      if (ob->kind != SH_OBJ_CHART || !ob->media || !ob->media->bytes) continue;
      RemapCtx ctx = {sh->name, rows, at, n};
      GBytes *nb = od_chart_remap(ob->media->bytes, remap_ref, &ctx);
      if (!nb) continue;
      ShMedia *m = sh_media_new(nb, ob->media->mime);
      g_bytes_unref(nb);
      m->part = g_strdup(ob->media->part);
      m->edited = ob->media->edited;
      sh_media_unref(ob->media);
      ob->media = m;
    }
  }
  undo_book(h);
  sh_names_shift(b->names, sh->name, rows, at, n);
  ShShift op = {sh, rows, at, n};
  g_array_append_val(b->ops, op);
}

static void inherit_format(ShSheet *sh, gboolean rows, int at, int n) {
  if (rows) {
    if (at + n >= (int)sh->rows->len) return;
    for (int i = 0; i < n; i++) {
      ShRow *src = &g_array_index(sh->rows, ShRow, at + n), *dst = &g_array_index(sh->rows, ShRow, at + i);
      dst->style = src->style;
      dst->outline = src->outline & 7;
      dst->cells = g_new0(ShCell, MAX(src->n, 1));
      dst->cap = MAX(src->n, 1);
      for (guint k = 0; k < src->n; k++)
        if (src->cells[k].style) { dst->cells[dst->n].col = src->cells[k].col; dst->cells[dst->n++].style = src->cells[k].style; }
    }
    return;
  }
  for (guint r = 0; r < sh->rows->len; r++) {
    ShCell *src = sh_cell(sh, r, at + n);
    guint32 st = src ? src->style : 0;
    for (int i = 0; st && i < n; i++) sh_cell_ensure(sh, r, at + i)->style = st;
  }
  if (at + n < (int)sh->cols->len)
    for (int i = 0; i < n; i++) {
      ShCol c = g_array_index(sh->cols, ShCol, at + n);
      c.hidden = 0;
      c.outline &= 7;
      g_array_index(sh->cols, ShCol, at + i) = c;
    }
}

static int shift_freeze(int f, int at, int n) {
  if (at >= f) return f;
  return n > 0 ? f + n : MAX(at, f + n);
}

static void structural(ShHistory *h, ShSheet *sh, gboolean rows, int at, int n) {
  for (guint i = 0; i < h->book->sheets->len; i++) sh_book_ensure_loaded(h->book, h->book->sheets->pdata[i], NULL);
  sh_undo_snapshot(h, sh);
  adjust_other_sheets(h, sh, rows, at, n);
  shift_book(h, sh, rows, at, n);
  shift_arrays(sh, rows, at, n);
  if (rows) sh->freeze_rows = shift_freeze(sh->freeze_rows, at, n);
  else sh->freeze_cols = shift_freeze(sh->freeze_cols, at, n);
  shift_formulas(sh, rows, at, n);
  shift_merges(sh, rows, at, n);
  if (rows) {
    if (n > 0) {
      if (at < (int)sh->rows->len) {
        ShRow *blank = g_new0(ShRow, n);
        g_array_insert_vals(sh->rows, at, blank, n);
        g_free(blank);
        if ((int)sh->rows->len > SH_MAX_ROWS) {
          for (guint i = SH_MAX_ROWS; i < sh->rows->len; i++) g_free(g_array_index(sh->rows, ShRow, i).cells);
          g_array_set_size(sh->rows, SH_MAX_ROWS);
        }
      }
    } else {
      int d = -n;
      if (at < (int)sh->rows->len) {
        int cnt = MIN(d, (int)sh->rows->len - at);
        for (int i = 0; i < cnt; i++) g_free(g_array_index(sh->rows, ShRow, at + i).cells);
        g_array_remove_range(sh->rows, at, cnt);
      }
    }
  } else {
    for (guint r = 0; r < sh->rows->len; r++) {
      ShRow *row = &g_array_index(sh->rows, ShRow, r);
      guint w = 0;
      for (guint i = 0; i < row->n; i++) {
        ShCell cell = row->cells[i];
        int c = shift_index(cell.col, at, n);
        if (c < 0 || c >= SH_MAX_COLS) continue;
        cell.col = c;
        row->cells[w++] = cell;
      }
      row->n = w;
    }
    if (n > 0 && at < (int)sh->cols->len) {
      ShCol *blank = g_new0(ShCol, n);
      g_array_insert_vals(sh->cols, at, blank, n);
      g_free(blank);
      if ((int)sh->cols->len > SH_MAX_COLS) g_array_set_size(sh->cols, SH_MAX_COLS);
    } else if (n < 0 && at < (int)sh->cols->len) {
      g_array_remove_range(sh->cols, at, MIN(-n, (int)sh->cols->len - at));
    }
  }
  if (n > 0) inherit_format(sh, rows, at, n);
  if (!rows && n > 0)
    for (guint i = 0; i < sh->x->tables->len; i++) {
      const ShTable *t = sh->x->tables->pdata[i];
      for (int c = MAX(at, t->range.c1); t->header_rows && c < at + n && c <= t->range.c2; c++)
        sh_set_str(h->book, sh, t->range.r1, c, t->cols->pdata[c - t->range.c1], sh_style_at(sh, t->range.r1, c));
    }
}

void sh_edit_insert(ShHistory *h, ShSheet *sh, gboolean rows, int at, int n) {
  if (n > 0) structural(h, sh, rows, at, n);
}

void sh_edit_delete(ShHistory *h, ShSheet *sh, gboolean rows, int at, int n) {
  if (n > 0) structural(h, sh, rows, at, -n);
}

gboolean sh_sheet_name_ok(ShBook *book, const char *name, const ShSheet *self) {
  long n = name && g_utf8_validate(name, -1, NULL) ? g_utf8_strlen(name, -1) : 0;
  if (n < 1 || n > 31 || strpbrk(name, "[]:*?/\\") || name[0] == '\'' || name[strlen(name) - 1] == '\'') return FALSE;
  for (const char *p = name; *p; p++) if ((guchar)*p < 32) return FALSE;
  int i = sh_book_sheet_index(book, name);
  return i < 0 || book->sheets->pdata[i] == self;
}

ShSheet *sh_edit_add_sheet(ShHistory *h, const char *name) {
  ShBook *b = h->book;
  ShSheet *sh = sh_book_add_sheet(b, name);
  const ShSheet *like = b->sheets->pdata[0];
  sh->def_row_h = like->def_row_h;
  sh->def_col_w = like->def_col_w;
  sh->dirty = TRUE;
  if (h->cur) g_ptr_array_add(h->cur->added, sh);
  return sh;
}

typedef struct { const char *from, *to; } Renames;
static char *rename_cb(const char *ref, gpointer data) {
  const Renames *x = data;
  char *n = sh_formula_rename(ref, x->from, x->to);
  if (n && !strcmp(n, ref)) g_clear_pointer(&n, g_free);
  return n;
}

static void rename_f(char **f, const Renames *x) {
  char *n = *f && strchr(*f, '!') ? rename_cb(*f, (gpointer)x) : NULL;
  if (n) { g_free(*f); *f = n; }
}

static void rename_extras(ShExtras *e, const Renames *x) {
  for (guint i = 0; i < e->conds->len; i++) {
    ShCond *c = e->conds->pdata[i];
    for (int k = 0; k < 2; k++) rename_f(&c->f[k], x);
    for (int k = 0; k < c->n_cfvo; k++) rename_f(&c->cfvo[k].val, x);
  }
  for (guint i = 0; i < e->valids->len; i++) for (int k = 0; k < 2; k++) rename_f(&((ShValid *)e->valids->pdata[i])->f[k], x);
  for (guint i = 0; i < e->links->len; i++) rename_f(&((ShLink *)e->links->pdata[i])->location, x);
  for (guint i = 0; i < e->objects->len; i++) {
    ShObject *ob = e->objects->pdata[i];
    GBytes *nb = ob->kind == SH_OBJ_CHART && ob->media && ob->media->bytes ? od_chart_remap(ob->media->bytes, rename_cb, (gpointer)x) : NULL;
    if (!nb) continue;
    ShMedia *m = sh_media_new(nb, ob->media->mime);
    g_bytes_unref(nb);
    m->part = g_strdup(ob->media->part);
    sh_media_unref(ob->media);
    ob->media = m;
  }
}

void sh_edit_rename_sheet(ShHistory *h, ShSheet *sh, const char *name) {
  ShBook *b = h->book;
  if (!strcmp(sh->name, name)) return;
  for (guint i = 0; i < b->sheets->len; i++) sh_book_ensure_loaded(b, b->sheets->pdata[i], NULL);
  char *old = g_strdup(sh->name);
  Renames x = {old, name};
  undo_book(h);
  for (guint i = 0; i < b->names->len; i++) rename_f(&((ShName *)b->names->pdata[i])->formula, &x);
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *o = b->sheets->pdata[i];
    GArray *keys = g_array_new(FALSE, FALSE, sizeof(guint64));
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, o->formulas);
    while (g_hash_table_iter_next(&it, &k, &v)) if (strchr(v, '!')) g_array_append_val(keys, *(guint64 *)k);
    for (guint j = 0; j < keys->len; j++) {
      guint64 key = g_array_index(keys, guint64, j);
      char *nf = rename_cb(g_hash_table_lookup(o->formulas, &key), &x);
      if (!nf) continue;
      sh_undo_cell(h, o, (int)(key >> 16), (int)(key & 0xFFFF));
      g_hash_table_replace(o->formulas, g_memdup2(&key, sizeof key), nf);
    }
    g_array_free(keys, TRUE);
    if (o->x->conds->len || o->x->valids->len || o->x->links->len || o->x->objects->len) {
      sh_undo_extras(h, o);
      rename_extras(o->x, &x);
    }
  }
  if (h->cur) {
    NameRec rec = {sh, g_strdup(sh->name), g_strdup(sh->file_name)};
    g_array_append_val(h->cur->renamed, rec);
  }
  if (sh->part && !sh->file_name) sh->file_name = g_strdup(sh->name);
  g_free(sh->name);
  sh->name = g_strdup(name);
  g_free(old);
}

typedef struct { int src; ShCell key; ShCell *cells; guint n; } SortRow;

static int type_rank(const ShCell *c) {
  switch (c->type) {
  case SH_NUM: return 0;
  case SH_STR: return 1;
  case SH_BOOL: return 2;
  case SH_EMPTY: return 9;
  default: return 3;
  }
}

static int sort_cmp(gconstpointer a, gconstpointer b, gpointer desc) {
  const ShCell *x = &((const SortRow *)a)->key, *y = &((const SortRow *)b)->key;
  int ra = type_rank(x), rb = type_rank(y);
  if (ra == 9 || rb == 9) return ra - rb;
  int r;
  if (ra != rb) r = ra - rb;
  else if (x->type == SH_STR) {
    char *p = g_utf8_casefold(x->v.str, -1), *q = g_utf8_casefold(y->v.str, -1);
    r = g_utf8_collate(p, q);
    g_free(p); g_free(q);
  } else if (x->type == SH_ERR) r = 0;
  else r = x->v.num < y->v.num ? -1 : x->v.num > y->v.num;
  return GPOINTER_TO_INT(desc) ? -r : r;
}

gboolean sh_edit_sort(ShHistory *h, ShSheet *sh, ShRange rg, int col, gboolean descending) {
  int ur, uc;
  sh_sheet_used(sh, &ur, &uc);
  rg.r2 = MIN(rg.r2, ur - 1);
  rg.c2 = MIN(rg.c2, uc - 1);
  if (rg.r2 <= rg.r1 || rg.c2 < rg.c1) return TRUE;
  for (guint i = 0; i < sh->merges->len; i++) {
    const ShRange *m = &g_array_index(sh->merges, ShRange, i);
    if (m->r2 >= rg.r1 && m->r1 <= rg.r2 && m->c2 >= rg.c1 && m->c1 <= rg.c2) return FALSE;
  }
  sh_undo_snapshot(h, sh);
  sh_row_ensure(sh, rg.r2);
  GArray *rows = g_array_new(FALSE, TRUE, sizeof(SortRow));
  GArray *dst = g_array_new(FALSE, FALSE, sizeof(int));
  for (int r = rg.r1; r <= rg.r2; r++) {
    ShRow *row = sh_row(sh, r);
    if (row->hidden) continue;
    SortRow sr = {r, {0}, NULL, 0};
    guint a = 0, z;
    while (a < row->n && row->cells[a].col < rg.c1) a++;
    for (z = a; z < row->n && row->cells[z].col <= rg.c2; z++) if (row->cells[z].col == col) sr.key = row->cells[z];
    sr.n = z - a;
    sr.cells = g_memdup2(&row->cells[a], sr.n * sizeof(ShCell));
    if (row->n > z) memmove(&row->cells[a], &row->cells[z], (row->n - z) * sizeof(ShCell));
    row->n -= sr.n;
    touch_row(sh, r);
    g_array_append_val(rows, sr);
    g_array_append_val(dst, r);
  }
  g_array_sort_with_data(rows, sort_cmp, GINT_TO_POINTER(descending));
  GHashTable *where = g_hash_table_new(g_direct_hash, g_direct_equal);
  GPtrArray *formulas = g_ptr_array_new();
  for (guint i = 0; i < rows->len; i++) {
    SortRow *sr = &g_array_index(rows, SortRow, i);
    int to = g_array_index(dst, int, i);
    g_hash_table_insert(where, GINT_TO_POINTER(sr->src), GINT_TO_POINTER(to + 1));
    for (guint k = 0; k < sr->n; k++) {
      if (sr->cells[k].flags & SH_CELL_FORMULA) {
        guint64 from = sh_key(sr->src, sr->cells[k].col), nk = sh_key(to, sr->cells[k].col);
        const char *f = g_hash_table_lookup(sh->formulas, &from);
        char *nf = f ? (to == sr->src ? g_strdup(f) : sh_formula_offset(f, to - sr->src, 0)) : NULL;
        g_hash_table_remove(sh->formulas, &from);
        if (nf) { g_ptr_array_add(formulas, g_memdup2(&nk, sizeof nk)); g_ptr_array_add(formulas, nf); }
        else sr->cells[k].flags &= SH_CELL_QUOTED | SH_CELL_BARE;
      }
      *sh_cell_ensure(sh, to, sr->cells[k].col) = sr->cells[k];
    }
    g_free(sr->cells);
  }
  for (guint i = 0; i + 1 < formulas->len; i += 2) g_hash_table_replace(sh->formulas, formulas->pdata[i], formulas->pdata[i + 1]);
  #define INSIDE(r, c) ((r) >= rg.r1 && (r) <= rg.r2 && (c) >= rg.c1 && (c) <= rg.c2)
  for (guint i = 0; i < sh->x->links->len; i++) {
    ShLink *l = sh->x->links->pdata[i];
    int to = INSIDE(l->range.r1, l->range.c1) && l->range.r1 == l->range.r2 ? GPOINTER_TO_INT(g_hash_table_lookup(where, GINT_TO_POINTER(l->range.r1))) : 0;
    if (to && to - 1 != l->range.r1) { l->range.r1 = l->range.r2 = to - 1; sh->x->links_changed = TRUE; }
  }
  for (guint i = 0; i < sh->x->notes->len; i++) {
    ShNote *t = sh->x->notes->pdata[i];
    int to = INSIDE(t->r, t->c) ? GPOINTER_TO_INT(g_hash_table_lookup(where, GINT_TO_POINTER(t->r))) : 0;
    if (to && to - 1 != t->r) { t->r = to - 1; sh->x->notes_changed = TRUE; }
  }
  g_hash_table_destroy(where);
  g_ptr_array_free(formulas, TRUE);
  g_array_free(rows, TRUE);
  g_array_free(dst, TRUE);
  return TRUE;
}

void sh_edit_link(ShHistory *h, ShSheet *sh, int r, int c, const char *target) {
  sh_undo_extras(h, sh);
  ShExtras *x = sh->x;
  for (guint i = x->links->len; i > 0; i--) {
    ShLink *l = x->links->pdata[i - 1];
    if (r >= l->range.r1 && r <= l->range.r2 && c >= l->range.c1 && c <= l->range.c2) g_ptr_array_remove_index(x->links, i - 1);
  }
  ShRange rg = {r, c, r, c};
  if (target && *target) {
    if (*target == '#') sh_link_new(x, rg, NULL, target + 1);
    else sh_link_new(x, rg, target, NULL);
    ShCell *cell = sh_cell(sh, r, c);
    if (!cell || cell->type == SH_EMPTY) sh_edit_input(h, sh, r, c, *target == '#' ? target + 1 : target);
    ShStyleVal v = {.uval = SH_RGB(0x0563C1)}, u = {.ival = 1};
    sh_edit_style(h, sh, rg, SH_SET_COLOR, v);
    sh_edit_style(h, sh, rg, SH_SET_UNDERLINE, u);
  }
  x->links_changed = TRUE;
  sh->dirty = TRUE;
}

static void tsv_field(GString *o, const char *s) {
  if (!strpbrk(s, "\t\n\r\"")) { g_string_append(o, s); return; }
  g_string_append_c(o, '"');
  for (const char *p = s; *p; p++) {
    if (*p == '"') g_string_append_c(o, '"');
    g_string_append_c(o, *p);
  }
  g_string_append_c(o, '"');
}

char *sh_range_to_tsv(ShBook *book, ShSheet *sh, ShRange range) {
  range = sh_range_clamp_used(sh, range);
  GString *o = g_string_new(NULL);
  for (int r = range.r1; r <= range.r2; r++) {
    for (int c = range.c1; c <= range.c2; c++) {
      if (c > range.c1) g_string_append_c(o, '\t');
      ShCell *cell = sh_cell(sh, r, c);
      if (!cell || cell->type == SH_EMPTY) continue;
      char *t = sh_cell_display(book, cell, NULL);
      tsv_field(o, t);
      g_free(t);
    }
    if (r < range.r2 || range.r1 != range.r2 || range.c1 != range.c2) g_string_append_c(o, '\n');
  }
  return g_string_free(o, FALSE);
}

typedef struct { int dr, dc; ShCell cell; char *f; } ClipCell;
struct ShClip { int r0, c0, rows, cols; GArray *cells, *merges; char *text; };

ShClip *sh_clip_new(ShBook *book, ShSheet *sh, ShRange range) {
  range = sh_range_clamp_used(sh, range);
  ShClip *cl = g_new0(ShClip, 1);
  cl->r0 = range.r1; cl->c0 = range.c1;
  cl->rows = range.r2 - range.r1 + 1;
  cl->cols = range.c2 - range.c1 + 1;
  cl->cells = g_array_new(FALSE, FALSE, sizeof(ClipCell));
  for (int r = range.r1; r <= range.r2; r++) {
    ShRow *row = sh_row(sh, r);
    if (!row) continue;
    for (guint i = 0; i < row->n; i++) {
      ShCell *c = &row->cells[i];
      if (c->col < range.c1) continue;
      if (c->col > range.c2) break;
      ClipCell cc = {r - range.r1, c->col - range.c1, *c, NULL};
      if (c->flags & SH_CELL_FORMULA) cc.f = g_strdup(sh_formula(sh, r, c->col));
      g_array_append_val(cl->cells, cc);
    }
  }
  cl->merges = g_array_new(FALSE, FALSE, sizeof(ShRange));
  for (guint i = 0; i < sh->merges->len; i++) {
    ShRange m = g_array_index(sh->merges, ShRange, i);
    if (m.r1 < range.r1 || m.r2 > range.r2 || m.c1 < range.c1 || m.c2 > range.c2) continue;
    m.r1 -= range.r1; m.r2 -= range.r1; m.c1 -= range.c1; m.c2 -= range.c1;
    g_array_append_val(cl->merges, m);
  }
  cl->text = sh_range_to_tsv(book, sh, range);
  return cl;
}

void sh_clip_free(ShClip *cl) {
  if (!cl) return;
  for (guint i = 0; i < cl->cells->len; i++) g_free(g_array_index(cl->cells, ClipCell, i).f);
  g_array_free(cl->cells, TRUE);
  g_array_free(cl->merges, TRUE);
  g_free(cl->text);
  g_free(cl);
}

const char *sh_clip_text(ShClip *cl) { return cl->text; }

static void paste_at(ShHistory *h, ShSheet *sh, int r, int c, ShClip *cl) {
  ShRange dst = {r, c, MIN(r + cl->rows - 1, SH_MAX_ROWS - 1), MIN(c + cl->cols - 1, SH_MAX_COLS - 1)};
  for (int rr = dst.r1; rr <= dst.r2; rr++) {
    ShRow *row = sh_row(sh, rr);
    if (!row) continue;
    touch_row(sh, rr);
    for (guint i = row->n; i > 0; i--) {
      int cc = row->cells[i - 1].col;
      if (cc < dst.c1 || cc > dst.c2) continue;
      sh_undo_cell(h, sh, rr, cc);
      sh_cell_remove(sh, rr, cc);
    }
  }
  for (guint i = 0; i < cl->cells->len; i++) {
    ClipCell *cc = &g_array_index(cl->cells, ClipCell, i);
    int rr = r + cc->dr, col = c + cc->dc;
    if (rr >= SH_MAX_ROWS || col >= SH_MAX_COLS) continue;
    sh_undo_cell(h, sh, rr, col);
    ShCell *dstc = sh_cell_ensure(sh, rr, col);
    *dstc = cc->cell;
    dstc->col = col;
    guint8 keep = cc->cell.flags & SH_CELL_DYN;
    dstc->flags = 0;
    if (cc->f) {
      char *nf = sh_formula_offset(cc->f, rr - (cl->r0 + cc->dr), col - (cl->c0 + cc->dc));
      sh_set_formula(sh, rr, col, nf);
      sh_cell(sh, rr, col)->flags |= keep | ((cc->cell.flags & SH_CELL_ARRAY) ? SH_CELL_DYN : 0);
      g_free(nf);
    }
    if (sh->x->tables->len) sync_table_header(h, sh, rr, col);
  }
}

ShRange sh_edit_paste_clip(ShHistory *h, ShSheet *sh, ShRange sel, ShClip *cl) {
  int sr = sel.r2 - sel.r1 + 1, sc = sel.c2 - sel.c1 + 1;
  int nr = sr % cl->rows == 0 ? sr / cl->rows : 1, nc = sc % cl->cols == 0 ? sc / cl->cols : 1;
  if ((double)nr * nc * cl->rows * cl->cols > 500000) nr = nc = 1;
  ShRange out = {sel.r1, sel.c1, MIN(sel.r1 + nr * cl->rows, SH_MAX_ROWS) - 1, MIN(sel.c1 + nc * cl->cols, SH_MAX_COLS) - 1};
  gboolean merges = cl->merges->len > 0;
  for (guint i = 0; i < sh->merges->len && !merges; i++) {
    const ShRange *m = &g_array_index(sh->merges, ShRange, i);
    merges = m->r1 >= out.r1 && m->r2 <= out.r2 && m->c1 >= out.c1 && m->c2 <= out.c2 && cl->cells->len > 0;
  }
  if (merges) {
    sh_undo_snapshot(h, sh);
    for (guint i = sh->merges->len; i > 0; i--) {
      const ShRange *m = &g_array_index(sh->merges, ShRange, i - 1);
      if (m->r2 >= out.r1 && m->r1 <= out.r2 && m->c2 >= out.c1 && m->c1 <= out.c2) g_array_remove_index(sh->merges, i - 1);
    }
  }
  for (int i = 0; i < nr; i++)
    for (int k = 0; k < nc; k++) {
      int r = sel.r1 + i * cl->rows, c = sel.c1 + k * cl->cols;
      paste_at(h, sh, r, c, cl);
      for (guint q = 0; q < cl->merges->len; q++) {
        ShRange m = g_array_index(cl->merges, ShRange, q);
        m.r1 += r; m.r2 += r; m.c1 += c; m.c2 += c;
        if (m.r2 < SH_MAX_ROWS && m.c2 < SH_MAX_COLS) g_array_append_val(sh->merges, m);
      }
    }
  return out;
}

ShRange sh_edit_paste_tsv(ShHistory *h, ShSheet *sh, int r0, int c0, const char *text) {
  ShRange out = {r0, c0, r0, c0};
  if (!text) return out;
  GString *f = g_string_new(NULL);
  int r = r0, c = c0;
  const char *p = text;
  gsize len = strlen(text);
  const char *end = text + len;
  if (len && end[-1] == '\n') { end--; if (end > text && end[-1] == '\r') end--; }
  while (p <= end) {
    g_string_truncate(f, 0);
    if (p < end && *p == '"') {
      p++;
      while (p < end) {
        if (*p == '"') {
          if (p + 1 < end && p[1] == '"') { g_string_append_c(f, '"'); p += 2; continue; }
          p++;
          break;
        }
        g_string_append_c(f, *p++);
      }
      while (p < end && *p != '\t' && *p != '\n' && *p != '\r') g_string_append_c(f, *p++);
    } else {
      while (p < end && *p != '\t' && *p != '\n' && *p != '\r') g_string_append_c(f, *p++);
    }
    if (r < SH_MAX_ROWS && c < SH_MAX_COLS) {
      sh_edit_input(h, sh, r, c, f->str);
      out.r2 = MAX(out.r2, r);
      out.c2 = MAX(out.c2, c);
    }
    if (p >= end) break;
    if (*p == '\t') { p++; c++; continue; }
    if (*p == '\r') p++;
    if (p < end && *p == '\n') p++;
    r++;
    c = c0;
  }
  g_string_free(f, TRUE);
  return out;
}
