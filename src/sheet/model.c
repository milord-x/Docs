#include "model.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

static guint style_hash(gconstpointer p) {
  const ShStyle *s = p;
  guint h = 5381;
  const guint8 *b = (const guint8 *)s;
  for (gsize i = 0; i < sizeof *s; i++) h = h * 33 + b[i];
  return h;
}

static gboolean style_equal(gconstpointer a, gconstpointer b) { return !memcmp(a, b, sizeof(ShStyle)); }

void sh_style_init(ShStyle *st) {
  memset(st, 0, sizeof *st);
  st->x_numfmt = st->x_font = st->x_fill = st->x_border = st->x_xf = -1;
}

static void rich_free(gpointer p) {
  ShRich *r = p;
  g_free(r->runs);
  g_free(r);
}

static void value_free(gpointer p) {
  sh_media_unref(((ShRichValue *)p)->image);
  g_free(p);
}

ShBook *sh_book_new(ShFormat format) {
  ShBook *b = g_new0(ShBook, 1);
  b->format = format;
  b->sheets = g_ptr_array_new();
  b->styles = g_array_new(FALSE, FALSE, sizeof(ShStyle));
  b->style_ix = g_hash_table_new(style_hash, style_equal);
  b->pool = g_string_chunk_new(16384);
  b->rich = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, rich_free);
  b->rich_ix = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  b->vals = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, value_free);
  b->names = sh_names_new();
  b->ops = g_array_new(FALSE, FALSE, sizeof(ShShift));
  b->def_font = sh_intern(b, SH_DEF_FONT);
  b->def_size = SH_DEF_SIZE;
  b->csv_delim = ',';
  ShStyle st;
  sh_style_init(&st);
  sh_book_style_append(b, &st);
  return b;
}

void sh_sheet_free(ShSheet *sh) {
  for (guint i = 0; i < sh->rows->len; i++) g_free(g_array_index(sh->rows, ShRow, i).cells);
  g_array_free(sh->rows, TRUE);
  g_array_free(sh->cols, TRUE);
  g_array_free(sh->merges, TRUE);
  g_hash_table_destroy(sh->formulas);
  g_hash_table_destroy(sh->arrays);
  sh_extras_free(sh->x);
  for (int i = 0; i < 2; i++) if (sh->paper.breaks[i]) g_array_free(sh->paper.breaks[i], TRUE);
  g_free(sh->name);
  g_free(sh->file_name);
  g_free(sh->part);
  g_free(sh);
}

void sh_book_free(ShBook *book) {
  if (!book) return;
  for (guint i = 0; i < book->sheets->len; i++) sh_sheet_free(book->sheets->pdata[i]);
  g_ptr_array_free(book->sheets, TRUE);
  g_hash_table_destroy(book->style_ix);
  g_array_free(book->styles, TRUE);
  g_hash_table_destroy(book->rich);
  g_hash_table_destroy(book->rich_ix);
  g_hash_table_destroy(book->vals);
  g_ptr_array_unref(book->names);
  g_free(book->path);
  sh_exts_free(book->exts);
  g_array_free(book->ops, TRUE);
  g_string_chunk_free(book->pool);
  if (book->fmt_free && book->fmt_data) book->fmt_free(book->fmt_data);
  g_free(book);
}

ShSheet *sh_book_add_sheet(ShBook *book, const char *name) {
  ShSheet *sh = g_new0(ShSheet, 1);
  sh->name = g_strdup(name ? name : _("Лист1"));
  sh->rows = g_array_new(FALSE, TRUE, sizeof(ShRow));
  sh->cols = g_array_new(FALSE, TRUE, sizeof(ShCol));
  sh->merges = g_array_new(FALSE, FALSE, sizeof(ShRange));
  sh->formulas = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
  sh->arrays = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
  sh->x = sh_extras_new();
  sh->def_row_h = SH_DEF_ROW_H;
  sh->def_col_w = SH_DEF_COL_W;
  sh->show_grid = TRUE;
  sh->loaded = TRUE;
  g_ptr_array_add(book->sheets, sh);
  return sh;
}

ShSheet *sh_book_sheet(ShBook *book, int index) {
  if (!book || index < 0 || index >= (int)book->sheets->len) return NULL;
  return book->sheets->pdata[index];
}

int sh_book_sheet_index(ShBook *book, const char *name) {
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    char *a = g_utf8_casefold(sh->name, -1), *b = g_utf8_casefold(name, -1);
    gboolean eq = !strcmp(a, b);
    g_free(a); g_free(b);
    if (eq) return i;
  }
  return -1;
}

gboolean sh_book_ensure_loaded(ShBook *book, ShSheet *sheet, GError **error) {
  if (sheet->loaded) return TRUE;
  sheet->loaded = TRUE;
  return book->load_sheet ? book->load_sheet(book, sheet, error) : TRUE;
}

const char *sh_intern(ShBook *book, const char *s) {
  return s ? g_string_chunk_insert_const(book->pool, s) : NULL;
}

const char *sh_intern_len(ShBook *book, const char *s, gssize len) {
  if (!s) return NULL;
  if (len < 0) return sh_intern(book, s);
  char stack[256];
  if (len < (gssize)sizeof stack) {
    memcpy(stack, s, len);
    stack[len] = 0;
    return g_string_chunk_insert_const(book->pool, stack);
  }
  char *tmp = g_strndup(s, len);
  const char *r = g_string_chunk_insert_const(book->pool, tmp);
  g_free(tmp);
  return r;
}

const char *sh_intern_rich(ShBook *book, const char *text, const ShRun *runs, guint n) {
  gboolean plain = TRUE;
  for (guint i = 0; i < n; i++) if (!runs[i].plain) plain = FALSE;
  if (plain) return sh_intern(book, text);
  GString *key = g_string_new(NULL);
  for (guint i = 0; i < n; i++) {
    const ShRun *r = &runs[i];
    g_string_append_printf(key, "%u,%u,%d%d%d%d%d,%d,%g,%x,%s;", r->start, r->len, r->plain, r->bold, r->italic,
                           r->underline, r->strike, r->script, r->size, r->color, r->font ? r->font : "");
  }
  g_string_append_c(key, '\n');
  g_string_append(key, text);
  const char *s = g_hash_table_lookup(book->rich_ix, key->str);
  if (s) { g_string_free(key, TRUE); return s; }
  s = g_string_chunk_insert(book->pool, text);
  ShRich *rich = g_new(ShRich, 1);
  rich->n = n;
  rich->runs = g_memdup2(runs, n * sizeof(ShRun));
  for (guint i = 0; i < n; i++) rich->runs[i].font = sh_intern(book, runs[i].font);
  g_hash_table_insert(book->rich, (gpointer)s, rich);
  g_hash_table_insert(book->rich_ix, g_string_free(key, FALSE), (gpointer)s);
  return s;
}

const ShRich *sh_rich(ShBook *book, const char *str) {
  return g_hash_table_size(book->rich) ? g_hash_table_lookup(book->rich, str) : NULL;
}

const char *sh_intern_value(ShBook *book, const char *text, int vm, ShMedia *image) {
  const char *s = g_string_chunk_insert(book->pool, text);
  ShRichValue *v = g_new(ShRichValue, 1);
  v->vm = vm;
  v->image = sh_media_ref(image);
  g_hash_table_insert(book->vals, (gpointer)s, v);
  return s;
}

const ShRichValue *sh_rich_value(ShBook *book, const char *str) {
  return g_hash_table_size(book->vals) ? g_hash_table_lookup(book->vals, str) : NULL;
}

gboolean sh_book_has_cell_pictures(ShBook *book) {
  if (!g_hash_table_size(book->vals)) return FALSE;
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    for (guint r = 0; r < sh->rows->len; r++) {
      const ShRow *row = &g_array_index(sh->rows, ShRow, r);
      for (guint k = 0; k < row->n; k++) {
        const ShCell *c = &row->cells[k];
        const ShRichValue *v = c->type == SH_STR || c->type == SH_ERR ? sh_rich_value(book, c->v.str) : NULL;
        if (v && v->image) return TRUE;
      }
    }
  }
  return FALSE;
}

gboolean sh_book_has_data_tables(ShBook *book) {
  for (guint i = 0; i < book->sheets->len; i++) {
    const GArray *t = ((ShSheet *)book->sheets->pdata[i])->x->dtables;
    if (t && t->len) return TRUE;
  }
  return FALSE;
}

const ShStyle *sh_book_get_style(ShBook *book, guint32 id) {
  if (id >= book->styles->len) id = 0;
  return &g_array_index(book->styles, ShStyle, id);
}

guint32 sh_book_style_append(ShBook *book, const ShStyle *st) {
  gpointer before = book->styles->data;
  g_array_append_val(book->styles, *st);
  gboolean grow = book->styles->data != before;
  guint32 id = book->styles->len - 1;
  if (grow) {
    g_hash_table_remove_all(book->style_ix);
    for (guint i = 0; i < book->styles->len; i++) {
      ShStyle *s = &g_array_index(book->styles, ShStyle, i);
      if (!g_hash_table_contains(book->style_ix, s)) g_hash_table_insert(book->style_ix, s, GUINT_TO_POINTER(i));
    }
  } else {
    ShStyle *s = &g_array_index(book->styles, ShStyle, id);
    if (!g_hash_table_contains(book->style_ix, s)) g_hash_table_insert(book->style_ix, s, GUINT_TO_POINTER(id));
  }
  return id;
}

guint32 sh_book_style(ShBook *book, const ShStyle *st) {
  gpointer v;
  if (g_hash_table_lookup_extended(book->style_ix, st, NULL, &v)) return GPOINTER_TO_UINT(v);
  return sh_book_style_append(book, st);
}

ShRow *sh_row(ShSheet *sh, int r) {
  if (r < 0 || r >= (int)sh->rows->len) return NULL;
  return &g_array_index(sh->rows, ShRow, r);
}

ShRow *sh_row_ensure(ShSheet *sh, int r) {
  if (r >= (int)sh->rows->len) g_array_set_size(sh->rows, r + 1);
  return &g_array_index(sh->rows, ShRow, r);
}

static guint row_find(const ShRow *row, int c, gboolean *found) {
  guint lo = 0, hi = row->n;
  if (row->n && row->cells[row->n - 1].col < c) { *found = FALSE; return row->n; }
  while (lo < hi) {
    guint mid = (lo + hi) / 2;
    if (row->cells[mid].col < c) lo = mid + 1;
    else hi = mid;
  }
  *found = lo < row->n && row->cells[lo].col == c;
  return lo;
}

ShCell *sh_cell(ShSheet *sh, int r, int c) {
  ShRow *row = sh_row(sh, r);
  if (!row || !row->n) return NULL;
  gboolean found;
  guint i = row_find(row, c, &found);
  return found ? &row->cells[i] : NULL;
}

ShCell *sh_cell_ensure(ShSheet *sh, int r, int c) {
  ShRow *row = sh_row_ensure(sh, r);
  gboolean found;
  guint i = row_find(row, c, &found);
  if (found) return &row->cells[i];
  if (row->n == row->cap) {
    row->cap = row->cap ? row->cap * 2 : 4;
    row->cells = g_renew(ShCell, row->cells, row->cap);
  }
  if (i < row->n) memmove(&row->cells[i + 1], &row->cells[i], (row->n - i) * sizeof(ShCell));
  row->n++;
  ShCell *cell = &row->cells[i];
  memset(cell, 0, sizeof *cell);
  cell->col = c;
  return cell;
}

void sh_cell_remove(ShSheet *sh, int r, int c) {
  ShRow *row = sh_row(sh, r);
  if (!row) return;
  gboolean found;
  guint i = row_find(row, c, &found);
  if (!found) return;
  if (row->cells[i].flags & SH_CELL_FORMULA) {
    guint64 k = sh_key(r, c);
    g_hash_table_remove(sh->formulas, &k);
  }
  memmove(&row->cells[i], &row->cells[i + 1], (row->n - i - 1) * sizeof(ShCell));
  row->n--;
}

void sh_set_num(ShSheet *sh, int r, int c, double v, guint32 style) {
  ShCell *cell = sh_cell_ensure(sh, r, c);
  cell->type = SH_NUM;
  cell->v.num = v;
  cell->style = style;
}

void sh_set_str(ShBook *book, ShSheet *sh, int r, int c, const char *s, guint32 style) {
  ShCell *cell = sh_cell_ensure(sh, r, c);
  cell->type = SH_STR;
  cell->v.str = s && sh_rich(book, s) ? s : sh_intern(book, s ? s : "");
  cell->style = style;
}

void sh_set_bool(ShSheet *sh, int r, int c, gboolean b, guint32 style) {
  ShCell *cell = sh_cell_ensure(sh, r, c);
  cell->type = SH_BOOL;
  cell->v.num = b ? 1 : 0;
  cell->style = style;
}

void sh_set_err(ShBook *book, ShSheet *sh, int r, int c, const char *err, guint32 style) {
  ShCell *cell = sh_cell_ensure(sh, r, c);
  cell->type = SH_ERR;
  cell->v.str = sh_intern(book, err ? err : "#VALUE!");
  cell->style = style;
}

const char *sh_formula(ShSheet *sh, int r, int c) {
  guint64 k = sh_key(r, c);
  return g_hash_table_lookup(sh->formulas, &k);
}

void sh_set_formula(ShSheet *sh, int r, int c, const char *f) {
  guint64 k = sh_key(r, c);
  if (!f) {
    g_hash_table_remove(sh->formulas, &k);
    ShCell *cell = sh_cell(sh, r, c);
    if (cell) cell->flags &= ~(SH_CELL_FORMULA | SH_CELL_ARRAY | SH_CELL_DYN);
    return;
  }
  if (*f == '=') f++;
  ShCell *cell = sh_cell_ensure(sh, r, c);
  cell->flags |= SH_CELL_FORMULA;
  g_hash_table_replace(sh->formulas, g_memdup2(&k, sizeof k), g_strdup(f));
}

void sh_set_array(ShSheet *sh, int r, int c, ShRange ref) {
  guint64 k = sh_key(r, c);
  sh_cell_ensure(sh, r, c)->flags |= SH_CELL_ARRAY;
  g_hash_table_replace(sh->arrays, g_memdup2(&k, sizeof k), g_memdup2(&ref, sizeof ref));
}

const ShRange *sh_array_ref(ShSheet *sh, int r, int c) {
  ShCell *cell = sh_cell(sh, r, c);
  if (!cell || !(cell->flags & SH_CELL_ARRAY)) return NULL;
  guint64 k = sh_key(r, c);
  return g_hash_table_lookup(sh->arrays, &k);
}

guint32 sh_style_at(ShSheet *sh, int r, int c) {
  ShCell *cell = sh_cell(sh, r, c);
  if (cell) return cell->style;
  ShRow *row = sh_row(sh, r);
  if (row && row->style) return row->style;
  return c >= 0 && c < (int)sh->cols->len ? g_array_index(sh->cols, ShCol, c).style : 0;
}

void sh_paper_break(ShSheet *sh, gboolean row, int at) {
  GArray **a = &sh->paper.breaks[!!row];
  if (!*a) *a = g_array_new(FALSE, FALSE, sizeof(int));
  if (at > 0 && (*a)->len < 5000) g_array_append_val(*a, at);
}

static const struct { int size; const char *name; double w, h; } papers[] = {
  {SH_PAPER_A4, "A4", 210, 297}, {SH_PAPER_A3, "A3", 297, 420}, {SH_PAPER_A5, "A5", 148, 210}, {SH_PAPER_B5, "B5", 182, 257},
  {SH_PAPER_LETTER, "Letter", 215.9, 279.4}, {SH_PAPER_LEGAL, "Legal", 215.9, 355.6}, {SH_PAPER_TABLOID, "Tabloid", 279.4, 431.8},
  {SH_PAPER_EXECUTIVE, "Executive", 184.15, 266.7}};

gboolean sh_paper_mm(int size, double *w, double *h) {
  for (guint i = 0; i < G_N_ELEMENTS(papers); i++)
    if (papers[i].size == size) { *w = papers[i].w; *h = papers[i].h; return TRUE; }
  return FALSE;
}

int sh_paper_size(double w, double h) {
  double a = MIN(w, h), b = MAX(w, h);
  for (guint i = 0; i < G_N_ELEMENTS(papers); i++)
    if (fabs(papers[i].w - a) < 2 && fabs(papers[i].h - b) < 2) return papers[i].size;
  return 0;
}

const char *sh_paper_name(int size) {
  for (guint i = 0; i < G_N_ELEMENTS(papers); i++) if (papers[i].size == size) return papers[i].name;
  return NULL;
}

void sh_paper_margins(int preset, double m[6]) {
  static const double v[3][6] = {{0.7, 0.7, 0.75, 0.75, 0.3, 0.3}, {0.25, 0.25, 0.75, 0.75, 0.3, 0.3}, {1, 1, 1, 1, 0.5, 0.5}};
  memcpy(m, v[CLAMP(preset, 0, 2)], sizeof v[0]);
}

int sh_paper_margin_preset(const ShPaper *p) {
  if (!p->has_margins) return 0;
  for (int i = 0; i < 3; i++) {
    double m[6];
    sh_paper_margins(i, m);
    gboolean same = TRUE;
    for (int k = 0; k < 4; k++) same &= fabs(m[k] - p->margin[k]) < 0.02;
    if (same) return i;
  }
  return -1;
}

void sh_sheet_used(ShSheet *sh, int *rows, int *cols) {
  int mr = 0, mc = 0;
  for (guint r = 0; r < sh->rows->len; r++) {
    ShRow *row = &g_array_index(sh->rows, ShRow, r);
    for (guint i = row->n; i > 0; i--) {
      ShCell *cell = &row->cells[i - 1];
      if (cell->type != SH_EMPTY || cell->style) {
        mr = r + 1;
        if (cell->col + 1 > mc) mc = cell->col + 1;
        break;
      }
    }
  }
  for (guint i = 0; i < sh->merges->len; i++) {
    ShRange *m = &g_array_index(sh->merges, ShRange, i);
    mr = MAX(mr, m->r2 + 1);
    mc = MAX(mc, m->c2 + 1);
  }
  if (rows) *rows = mr;
  if (cols) *cols = mc;
}

void sh_sheet_compact(ShSheet *sh) {
  int used = sh->rows->len;
  while (used > 0) {
    ShRow *row = &g_array_index(sh->rows, ShRow, used - 1);
    if (row->n || row->height > 0 || row->hidden || row->style || row->outline || row->csv_short) break;
    g_free(row->cells);
    row->cells = NULL;
    used--;
  }
  g_array_set_size(sh->rows, used);
  for (int r = 0; r < used; r++) {
    ShRow *row = &g_array_index(sh->rows, ShRow, r);
    if (row->cap > row->n) {
      row->cap = row->n;
      if (!row->n) { g_free(row->cells); row->cells = NULL; }
      else row->cells = g_renew(ShCell, row->cells, row->n);
    }
  }
}

float sh_row_height(ShSheet *sh, int r) {
  ShRow *row = sh_row(sh, r);
  if (!row) return sh->def_row_h;
  if (row->hidden) return 0;
  return row->height > 0 ? row->height : row->auto_h > 0 ? row->auto_h : sh->def_row_h;
}

float sh_col_width(ShSheet *sh, int c) {
  if (c < 0 || (c >= (int)sh->cols->len && c >= sh->tail_max)) return sh->def_col_w;
  const ShCol *col = c < (int)sh->cols->len ? &g_array_index(sh->cols, ShCol, c) : &sh->tail;
  if (col->hidden) return 0;
  return col->width > 0 ? col->width : sh->def_col_w;
}

ShCol *sh_col_ensure(ShSheet *sh, int c) {
  guint old = sh->cols->len;
  if (c >= (int)old) g_array_set_size(sh->cols, c + 1);
  for (int i = old; i <= c && i < sh->tail_max; i++) g_array_index(sh->cols, ShCol, i) = sh->tail;
  return &g_array_index(sh->cols, ShCol, c);
}

void sh_set_col_width(ShSheet *sh, int c, float px) { sh_col_ensure(sh, c)->width = px; }

void sh_set_row_height(ShSheet *sh, int r, float px, gboolean custom) {
  ShRow *row = sh_row_ensure(sh, r);
  row->height = px;
  row->custom = custom;
}

const ShRange *sh_merge_at(ShSheet *sh, int r, int c) {
  for (guint i = 0; i < sh->merges->len; i++) {
    const ShRange *m = &g_array_index(sh->merges, ShRange, i);
    if (r >= m->r1 && r <= m->r2 && c >= m->c1 && c <= m->c2) return m;
  }
  return NULL;
}

void sh_col_name(int c, char buf[8]) {
  char tmp[8];
  int n = 0;
  c++;
  while (c > 0 && n < 7) {
    int rem = (c - 1) % 26;
    tmp[n++] = 'A' + rem;
    c = (c - 1) / 26;
  }
  for (int i = 0; i < n; i++) buf[i] = tmp[n - 1 - i];
  buf[n] = 0;
}

char *sh_ref_name(int r, int c) {
  char b[8];
  sh_col_name(c, b);
  return g_strdup_printf("%s%d", b, r + 1);
}

int sh_parse_ref(const char *s, int *r, int *c) {
  const char *p = s;
  if (*p == '$') p++;
  int col = 0, nl = 0;
  while (g_ascii_isalpha(*p) && nl < 4) { col = col * 26 + (g_ascii_toupper(*p) - 'A' + 1); p++; nl++; }
  if (!nl || g_ascii_isalpha(*p)) return 0;
  if (*p == '$') p++;
  if (!g_ascii_isdigit(*p)) return 0;
  long row = 0;
  while (g_ascii_isdigit(*p)) { row = row * 10 + (*p - '0'); p++; if (row > SH_MAX_ROWS) return 0; }
  if (row < 1 || col < 1 || col > SH_MAX_COLS) return 0;
  if (r) *r = (int)row - 1;
  if (c) *c = col - 1;
  return p - s;
}

gboolean sh_parse_range(const char *s, ShRange *out) {
  int r1, c1, r2, c2;
  int n = sh_parse_ref(s, &r1, &c1);
  if (!n) return FALSE;
  s += n;
  if (*s == ':') {
    int m = sh_parse_ref(s + 1, &r2, &c2);
    if (!m) return FALSE;
  } else { r2 = r1; c2 = c1; }
  out->r1 = MIN(r1, r2); out->r2 = MAX(r1, r2);
  out->c1 = MIN(c1, c2); out->c2 = MAX(c1, c2);
  return TRUE;
}
