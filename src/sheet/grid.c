#include "../theme.h"
#include "grid.h"
#include "cond.h"
#include "objects.h"
#include "edit.h"
#include "ai/aidoc.h"
#include <math.h>
#include <string.h>

#define HDR_BG      0x0d0d0d
#define HDR_LINE    0x262626
#define HDR_TEXT    0x8c8c8c
#define HDR_SEL_BG  0x1d1d1d
#define HDR_ALL_BG  0x2b2b2b
#define SHEET_BG    0xffffff
#define GRID_LINE   0xe1e3e6
#define FREEZE_LINE 0xa9aeb5
#define PRINT_LINE  0xc4c8cd
#define SEL_BLUE    0x007aff
#define FOUND_BG    0xfbe7a1

#define PAD 3.0
#define MIN_ROWS 1000
#define MIN_COLS 26

enum { SIG_SELECTION, SIG_ACTIVATE, SIG_ZOOM, SIG_RESIZE_BEGIN, SIG_RESIZE_END, SIG_CONTEXT, SIG_FILTER, SIG_DROPDOWN, SIG_LINK, SIG_FILL, SIG_OBJECT, N_SIGNALS };
static guint signals[N_SIGNALS];

enum { PROP_0, PROP_HADJ, PROP_VADJ, PROP_HPOL, PROP_VPOL };

enum { DRAG_NONE, DRAG_CELLS, DRAG_COLS, DRAG_ROWS, DRAG_COL_SIZE, DRAG_ROW_SIZE,
       DRAG_FILL, DRAG_OBJ_MOVE, DRAG_OBJ_SIZE };

struct _ShGrid {
  GtkWidget parent;
  GdkWindow *win;
  GtkAdjustment *hadj, *vadj;
  guint hpol, vpol;
  ShBook *book;
  ShSheet *sheet;
  double zoom;
  int inset;
  int pend_r, pend_c;
  int nrows, ncols;
  double *rowpos, *colpos;
  int fr, fc;
  int ar, ac;
  int cr, cc;
  gboolean full_r, full_c;
  ShRange sel;
  int drag, drag_index;
  double drag_origin, drag_orig_size;
  PangoLayout *layout;
  GHashTable *fonts;
  ShCondEval *cond;
  ShObjects *objs;
  guint32 theme[12];
  gboolean editable;
  double press_x, press_y;
  PangoFontDescription *hdr_font;
  double hx, hy;
  int edit_r, edit_c;
  int found_r, found_c;
  guint autoscroll;
  guint fit;
  double last_x, last_y;
  gboolean last_shift;
  ShRange fill;
  int obj;
  int obj_handle;
  gboolean obj_moved;
  double obj_from[4], obj_box[4];
  double obj_px, obj_py;
  OdAiMark *mark;
  gboolean print;
  gboolean print_grid, print_objects;
  ShSheet *mark_sheet;
  GArray *marks;
};

static void scrollable_init(GtkScrollableInterface *i) {}
G_DEFINE_TYPE_WITH_CODE(ShGrid, sh_grid, GTK_TYPE_WIDGET, G_IMPLEMENT_INTERFACE(GTK_TYPE_SCROLLABLE, scrollable_init))

static int shown(const char *t, gboolean wrap) {
  const int most = wrap ? 40000 : 1500;
  const char *e = memchr(t, 0, most + 1);
  return e ? (int)(e - t) : (int)(g_utf8_find_prev_char(t, t + most) - t);
}

static void set_rgb(cairo_t *cr, guint32 c) {
  cairo_set_source_rgb(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0);
}

typedef struct { const char *fam; float size; guint8 bold, italic; float zoom; } FontKey;

static guint font_hash(gconstpointer p) {
  const FontKey *k = p;
  return g_direct_hash(k->fam) ^ (guint)(k->size * 64) * 31 ^ (guint)(k->zoom * 1000) * 131 ^ (k->bold << 30) ^ (k->italic << 29);
}
static gboolean font_equal(gconstpointer a, gconstpointer b) {
  const FontKey *x = a, *y = b;
  return x->fam == y->fam && x->size == y->size && x->bold == y->bold && x->italic == y->italic && x->zoom == y->zoom;
}

static PangoFontDescription *font_get(ShGrid *g, const char *fam, double pt, gboolean bold, gboolean italic, double zoom) {
  FontKey k = {fam ? fam : g->book->def_font, pt > 0 ? pt : g->book->def_size, !!bold, !!italic, zoom};
  PangoFontDescription *fd = g_hash_table_lookup(g->fonts, &k);
  if (fd) return fd;
  char *families = g_strdup_printf("%s,Carlito,Liberation Sans,Noto Sans,sans-serif", k.fam ? k.fam : "Calibri");
  fd = pango_font_description_new();
  pango_font_description_set_family(fd, families);
  g_free(families);
  pango_font_description_set_absolute_size(fd, k.size * 96.0 / 72.0 * zoom * PANGO_SCALE);
  if (bold) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
  if (italic) pango_font_description_set_style(fd, PANGO_STYLE_ITALIC);
  g_hash_table_insert(g->fonts, g_memdup2(&k, sizeof k), fd);
  return fd;
}

static PangoFontDescription *font_for(ShGrid *g, const ShStyle *st, double zoom) {
  return font_get(g, st->font, st->size, st->bold, st->italic, zoom);
}

static PangoLayout *layout_of(ShGrid *g) {
  if (!g->layout) g->layout = gtk_widget_create_pango_layout(GTK_WIDGET(g), NULL);
  return g->layout;
}

static void add_attr(PangoAttrList *l, PangoAttribute *a, const ShRun *r) {
  a->start_index = r->start;
  a->end_index = r->start + r->len;
  pango_attr_list_insert(l, a);
}

static void set_attrs(ShGrid *g, PangoLayout *l, const ShStyle *st, const ShCell *cell, const char *text, double zoom) {
  PangoAttrList *a = NULL;
  const ShRich *rich = cell && cell->type == SH_STR ? sh_rich(g->book, cell->v.str) : NULL;
  if (rich && strcmp(text, cell->v.str)) rich = NULL;
  if (st->underline || st->strike || rich) a = pango_attr_list_new();
  if (rich) {
    for (guint i = 0; i < rich->n; i++) {
      const ShRun *r = &rich->runs[i];
      if (r->plain) {
        if (st->underline) add_attr(a, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), r);
        if (st->strike) add_attr(a, pango_attr_strikethrough_new(TRUE), r);
        continue;
      }
      double pt = r->size > 0 ? r->size : st->size > 0 ? st->size : g->book->def_size;
      add_attr(a, pango_attr_font_desc_new(font_get(g, r->font ? r->font : st->font, r->script ? pt * .67 : pt, r->bold, r->italic, zoom)), r);
      if (r->underline) add_attr(a, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE), r);
      if (r->strike) add_attr(a, pango_attr_strikethrough_new(TRUE), r);
      if (r->color) add_attr(a, pango_attr_foreground_new(((r->color >> 16) & 255) * 257, ((r->color >> 8) & 255) * 257, (r->color & 255) * 257), r);
      if (r->script) add_attr(a, pango_attr_rise_new((int)((r->script > 0 ? .33 : -.15) * pt * 96 / 72 * zoom * PANGO_SCALE)), r);
    }
  } else if (a) {
    if (st->underline) pango_attr_list_insert(a, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE));
    if (st->strike) pango_attr_list_insert(a, pango_attr_strikethrough_new(TRUE));
  }
  pango_layout_set_attributes(l, a);
  if (a) pango_attr_list_unref(a);
}

static float measure_row(ShGrid *g, int r, const ShRow *row, float def, float base_pt, int *budget) {
  float h = def;
  for (guint i = 0; i < row->n; i++) {
    const ShCell *cell = &row->cells[i];
    if (cell->type == SH_EMPTY) continue;
    const ShStyle *st = sh_book_get_style(g->book, cell->style);
    if (st->size > base_pt) h = MAX(h, def * st->size / base_pt);
    if (cell->type != SH_STR) continue;
    const ShRich *rich = sh_rich(g->book, cell->v.str);
    double w = sh_col_width(g->sheet, cell->col) - 2 * PAD;
    gboolean wrap = st->wrap && (strchr(cell->v.str, '\n') || strlen(cell->v.str) * 5.0 > w);
    if ((!wrap && !rich) || w < 8 || *budget <= 0 || (g->sheet->merges->len && sh_merge_at(g->sheet, r, cell->col))) continue;
    (*budget)--;
    PangoLayout *l = layout_of(g);
    pango_layout_set_font_description(l, font_for(g, st, 1));
    set_attrs(g, l, st, cell, cell->v.str, 1);
    pango_layout_set_width(l, st->wrap ? (int)(w * PANGO_SCALE) : -1);
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_text(l, cell->v.str, shown(cell->v.str, st->wrap));
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    h = MAX(h, MIN(lh + 3, 546));
  }
  return h;
}

static void fonts_clear(ShGrid *g) { g_hash_table_remove_all(g->fonts); }

static void fit_frozen(ShGrid *g) {
  g->fr = CLAMP(g->sheet->freeze_rows, 0, g->nrows - 1);
  g->fc = CLAMP(g->sheet->freeze_cols, 0, g->ncols - 1);
  if (g->print) { g->fr = g->fc = 0; return; }
  int W = gtk_widget_get_allocated_width(GTK_WIDGET(g)) - g->inset, H = gtk_widget_get_allocated_height(GTK_WIDGET(g));
  if (W < 50 || H < 50) return;
  while (g->fr > 0 && g->rowpos[g->fr] * g->zoom > .8 * (H - g->hy)) g->fr--;
  while (g->fc > 0 && g->colpos[g->fc] * g->zoom > .8 * (W - g->hx)) g->fc--;
}

static void recompute(ShGrid *g) {
  if (!g->sheet) return;
  int ur, uc;
  sh_sheet_used(g->sheet, &ur, &uc);
  int want_r = MAX(MAX(ur + 100, MIN_ROWS), (g->full_r ? g->ar : MAX(g->cr, g->ar)) + 50);
  int want_c = MAX(MAX(uc + 4, MIN_COLS), (g->full_c ? g->ac : MAX(g->cc, g->ac)) + 5);
  for (guint i = 0; i < g->sheet->x->objects->len; i++) {
    const ShObject *o = g->sheet->x->objects->pdata[i];
    want_r = MAX(want_r, MAX(o->r1, o->r2) + 20);
    want_c = MAX(want_c, MAX(o->c1, o->c2) + 3);
  }
  want_r = MIN(MAX(want_r, g->nrows), SH_MAX_ROWS);
  want_c = MIN(MAX(want_c, g->ncols), SH_MAX_COLS);
  if (want_r != g->nrows || !g->rowpos) {
    g->nrows = want_r;
    g->rowpos = g_renew(double, g->rowpos, g->nrows + 1);
  }
  if (want_c != g->ncols || !g->colpos) {
    g->ncols = want_c;
    g->colpos = g_renew(double, g->colpos, g->ncols + 1);
  }
  double y = 0;
  int alloc = g->sheet->rows->len;
  float def = g->sheet->def_row_h;
  float base_pt = g->book->def_size > 0 ? g->book->def_size : SH_DEF_SIZE;
  int budget = 20000;
  for (int r = 0; r < g->nrows; r++) {
    g->rowpos[r] = y;
    if (r >= alloc) { y += def; continue; }
    ShRow *row = &g_array_index(g->sheet->rows, ShRow, r);
    float h = sh_row_height(g->sheet, r);
    if (!row->custom && !row->hidden) {
      if (row->height > 0) {
        float pt = 0;
        for (guint i = 0; i < row->n; i++) {
          if (row->cells[i].type == SH_EMPTY) continue;
          const ShStyle *st = sh_book_get_style(g->book, row->cells[i].style);
          if (st->size > pt) pt = st->size;
        }
        if (pt > base_pt) h = MAX(h, def * pt / base_pt);
      } else {
        if (row->auto_h <= 0) row->auto_h = measure_row(g, r, row, def, base_pt, &budget);
        h = row->auto_h;
      }
    }
    y += h;
  }
  g->rowpos[g->nrows] = y;
  double x = 0;
  for (int c = 0; c < g->ncols; c++) {
    g->colpos[c] = x;
    x += sh_col_width(g->sheet, c);
  }
  g->colpos[g->ncols] = x;
  if (g->full_r) g->cr = g->nrows - 1;
  if (g->full_c) g->cc = g->ncols - 1;
  char buf[16];
  g_snprintf(buf, sizeof buf, "%d", g->nrows);
  g->hx = MAX(46, 14 + 8 * strlen(buf));
  g->hy = 24;
  if (g->print) g->hx = g->hy = 0;
  fit_frozen(g);
}

static double rowh(ShGrid *g, int r) { return r >= 0 && r < g->nrows ? g->rowpos[r + 1] - g->rowpos[r] : 0; }
static double colw(ShGrid *g, int c) { return c >= 0 && c < g->ncols ? g->colpos[c + 1] - g->colpos[c] : 0; }

static double frozen_w(ShGrid *g) { return g->colpos[g->fc] * g->zoom; }
static double frozen_h(ShGrid *g) { return g->rowpos[g->fr] * g->zoom; }
static double hval(ShGrid *g) { return g->hadj ? gtk_adjustment_get_value(g->hadj) : 0; }
static double vval(ShGrid *g) { return g->vadj ? gtk_adjustment_get_value(g->vadj) : 0; }

static double col_x(ShGrid *g, int c) {
  c = CLAMP(c, 0, g->ncols);
  if (c < g->fc) return g->hx + g->colpos[c] * g->zoom;
  return g->hx + frozen_w(g) + (g->colpos[c] - g->colpos[g->fc]) * g->zoom - hval(g);
}

static double row_y(ShGrid *g, int r) {
  r = CLAMP(r, 0, g->nrows);
  if (r < g->fr) return g->hy + g->rowpos[r] * g->zoom;
  return g->hy + frozen_h(g) + (g->rowpos[r] - g->rowpos[g->fr]) * g->zoom - vval(g);
}

static int bsearch_pos(const double *pos, int n, double v) {
  if (v <= 0) return 0;
  if (v >= pos[n]) return n - 1;
  int lo = 0, hi = n - 1;
  while (lo < hi) {
    int mid = (lo + hi + 1) / 2;
    if (pos[mid] <= v) lo = mid;
    else hi = mid - 1;
  }
  return lo;
}

static int col_at(ShGrid *g, double x) {
  double fx = x - g->hx;
  if (fx < frozen_w(g)) return bsearch_pos(g->colpos, g->ncols, fx / g->zoom);
  double v = g->colpos[g->fc] + (fx - frozen_w(g) + hval(g)) / g->zoom;
  return bsearch_pos(g->colpos, g->ncols, v);
}

static int row_at(ShGrid *g, double y) {
  double fy = y - g->hy;
  if (fy < frozen_h(g)) return bsearch_pos(g->rowpos, g->nrows, fy / g->zoom);
  double v = g->rowpos[g->fr] + (fy - frozen_h(g) + vval(g)) / g->zoom;
  return bsearch_pos(g->rowpos, g->nrows, v);
}

static int seen_w(ShGrid *g) { return MAX(1, gtk_widget_get_allocated_width(GTK_WIDGET(g)) - g->inset); }

static void update_adjustments(ShGrid *g) {
  if (!g->sheet || !g->rowpos) return;
  fit_frozen(g);
  int w = seen_w(g), h = gtk_widget_get_allocated_height(GTK_WIDGET(g));
  double page_w = MAX(1, w - g->hx - frozen_w(g)), page_h = MAX(1, h - g->hy - frozen_h(g));
  double total_w = (g->colpos[g->ncols] - g->colpos[g->fc]) * g->zoom;
  double total_h = (g->rowpos[g->nrows] - g->rowpos[g->fr]) * g->zoom;
  if (g->hadj) {
    double v = CLAMP(gtk_adjustment_get_value(g->hadj), 0, MAX(0, total_w - page_w));
    gtk_adjustment_configure(g->hadj, v, 0, MAX(total_w, page_w), 40, page_w * 0.9, page_w);
  }
  if (g->vadj) {
    double v = CLAMP(gtk_adjustment_get_value(g->vadj), 0, MAX(0, total_h - page_h));
    gtk_adjustment_configure(g->vadj, v, 0, MAX(total_h, page_h), 40, page_h * 0.9, page_h);
  }
}

static void adj_changed(GtkAdjustment *a, ShGrid *g) {
  if (g->vadj && a == g->vadj && g->nrows < SH_MAX_ROWS) {
    double v = gtk_adjustment_get_value(a), up = gtk_adjustment_get_upper(a), pg = gtk_adjustment_get_page_size(a);
    if (v + pg > up - pg * 0.5 && up > pg) {
      int before = g->nrows;
      g->nrows = MIN(g->nrows + 500, SH_MAX_ROWS);
      g->rowpos = g_renew(double, g->rowpos, g->nrows + 1);
      double y = g->rowpos[before];
      for (int r = before; r < g->nrows; r++) {
        g->rowpos[r] = y;
        y += sh_row_height(g->sheet, r);
      }
      g->rowpos[g->nrows] = y;
      if (g->full_r) g->cr = g->sel.r2 = g->nrows - 1;
      char buf[16];
      g_snprintf(buf, sizeof buf, "%d", g->nrows);
      g->hx = MAX(46, 14 + 8 * strlen(buf));
      update_adjustments(g);
    }
  }
  gtk_widget_queue_draw(GTK_WIDGET(g));
}

static void set_adj(ShGrid *g, GtkAdjustment **slot, GtkAdjustment *a) {
  if (*slot == a) return;
  if (*slot) {
    g_signal_handlers_disconnect_by_data(*slot, g);
    g_object_unref(*slot);
  }
  if (!a) a = gtk_adjustment_new(0, 0, 0, 0, 0, 0);
  *slot = g_object_ref_sink(a);
  g_signal_connect(a, "value-changed", G_CALLBACK(adj_changed), g);
  update_adjustments(g);
}

typedef struct { int r0, r1, c0, c1; double x, y, w, h; } Pane;

static gboolean in_merge_list(GPtrArray *merges, int r, int c, const ShRange **out) {
  for (guint i = 0; i < merges->len; i++) {
    const ShRange *m = merges->pdata[i];
    if (r >= m->r1 && r <= m->r2 && c >= m->c1 && c <= m->c2) { if (out) *out = m; return TRUE; }
  }
  return FALSE;
}

static gboolean cell_blank(ShSheet *sh, int r, int c) {
  ShCell *cell = sh_cell(sh, r, c);
  return !cell || cell->type == SH_EMPTY;
}

static void draw_border_line(cairo_t *cr, int style, guint32 color, double x1, double y1, double x2, double y2, double z) {
  double w = 1;
  double dash[2];
  cairo_set_dash(cr, NULL, 0, 0);
  switch (style) {
  case SH_B_MEDIUM: w = 2; break;
  case SH_B_THICK: w = 3; break;
  case SH_B_DASHED: dash[0] = 3; dash[1] = 2; cairo_set_dash(cr, dash, 2, 0); break;
  case SH_B_DOTTED: dash[0] = 1; dash[1] = 1; cairo_set_dash(cr, dash, 2, 0); break;
  case SH_B_HAIR: dash[0] = 1; dash[1] = 1; cairo_set_dash(cr, dash, 2, 0); break;
  case SH_B_DOUBLE: w = 3; break;
  default: break;
  }
  w = MAX(1, round(w * MIN(z, 1.5)));
  set_rgb(cr, color ? color & 0xFFFFFF : 0x000000);
  cairo_set_line_width(cr, w);
  double off = ((int)w % 2) ? 0.5 : 0;
  if (y1 == y2) { y1 = floor(y1) + off; y2 = y1; }
  else { x1 = floor(x1) + off; x2 = x1; }
  cairo_move_to(cr, x1, y1);
  cairo_line_to(cr, x2, y2);
  cairo_stroke(cr);
  if (style == SH_B_DOUBLE) {
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_set_line_width(cr, 1);
    cairo_move_to(cr, x1, y1);
    cairo_line_to(cr, x2, y2);
    cairo_stroke(cr);
  }
  cairo_set_dash(cr, NULL, 0, 0);
}

static void draw_borders(ShGrid *g, cairo_t *cr, const ShStyle *st, double x, double y, double w, double h) {
  if (!(st->border[0] | st->border[1] | st->border[2] | st->border[3])) return;
  double x2 = x + w, y2 = y + h;
  if (st->border[SH_SIDE_T]) draw_border_line(cr, st->border[SH_SIDE_T], st->bcolor[SH_SIDE_T], x - 1, y - 0.5, x2, y - 0.5, g->zoom);
  if (st->border[SH_SIDE_B]) draw_border_line(cr, st->border[SH_SIDE_B], st->bcolor[SH_SIDE_B], x - 1, y2 - 0.5, x2, y2 - 0.5, g->zoom);
  if (st->border[SH_SIDE_L]) draw_border_line(cr, st->border[SH_SIDE_L], st->bcolor[SH_SIDE_L], x - 0.5, y - 1, x - 0.5, y2, g->zoom);
  if (st->border[SH_SIDE_R]) draw_border_line(cr, st->border[SH_SIDE_R], st->bcolor[SH_SIDE_R], x2 - 0.5, y - 1, x2 - 0.5, y2, g->zoom);
}

typedef struct { const ShStyle *st; ShStyle tmp; const ShCondFx *fx; } Look;

static void look_at(ShGrid *g, int r, int c, const ShCell *cell, Look *o) {
  o->fx = g->cond ? sh_cond_at(g->cond, r, c) : NULL;
  o->st = sh_book_get_style(g->book, cell ? cell->style : sh_style_at(g->sheet, r, c));
  ShTableLook t;
  if (g->sheet->x->tables->len && sh_table_look(g->sheet, g->theme, r, c, &t)) {
    o->tmp = *o->st;
    o->st = &o->tmp;
    if (!o->tmp.fill) o->tmp.fill = t.fill;
    if (!o->tmp.color || (t.color && (o->tmp.color & 0xFFFFFF) == 0)) o->tmp.color = t.color;
    if (t.bold) o->tmp.bold = 1;
    if (t.line_t && !o->tmp.border[SH_SIDE_T]) { o->tmp.border[SH_SIDE_T] = SH_B_THIN; o->tmp.bcolor[SH_SIDE_T] = t.line_t; }
    if (t.line_b && !o->tmp.border[SH_SIDE_B]) { o->tmp.border[SH_SIDE_B] = SH_B_THIN; o->tmp.bcolor[SH_SIDE_B] = t.line_b; }
  }
  if (!o->fx || !o->fx->dxf.mask) return;
  const ShDxf *d = &o->fx->dxf;
  if (o->st != &o->tmp) { o->tmp = *o->st; o->st = &o->tmp; }
  if (d->mask & SH_DX_FILL) o->tmp.fill = d->fill;
  if (d->mask & SH_DX_COLOR) o->tmp.color = d->color;
  if (d->mask & SH_DX_BOLD) o->tmp.bold = d->bold;
  if (d->mask & SH_DX_ITALIC) o->tmp.italic = d->italic;
  if (d->mask & SH_DX_UNDERLINE) o->tmp.underline = d->underline;
  if (d->mask & SH_DX_STRIKE) o->tmp.strike = d->strike;
  if (d->mask & SH_DX_NUMFMT) o->tmp.numfmt = d->numfmt;
  if (d->mask & SH_DX_BORDER)
    for (int i = 0; i < 4; i++) if (d->border[i]) { o->tmp.border[i] = d->border[i]; o->tmp.bcolor[i] = d->bcolor[i]; }
}

static char *look_text(ShGrid *g, const Look *k, const ShCell *cell, guint32 *color) {
  if (k->fx && (k->fx->dxf.mask & SH_DX_NUMFMT) && cell->type == SH_NUM) {
    *color = 0;
    return sh_format_number(k->fx->dxf.numfmt, cell->v.num, g->book->date1904, color);
  }
  return sh_cell_display(g->book, cell, color);
}

static gboolean has_button(ShGrid *g, int r, int c) {
  return !g->print && (g->sheet->x->filter || g->sheet->x->tables->len) && sh_filter_at(g->sheet, r, c, NULL);
}

static void button_rect(ShGrid *g, const GdkRectangle *cell, GdkRectangle *out) {
  int sz = (int)round(CLAMP(17 * g->zoom, 10, 24));
  sz = MIN(sz, MIN(cell->height - 1, cell->width - 1));
  *out = (GdkRectangle){cell->x + cell->width - sz - 2, cell->y + cell->height - sz - 1, sz, sz};
}

static gboolean draw_cell_picture(ShGrid *g, cairo_t *cr, const ShCell *cell, double x, double y, double w, double h) {
  const ShRichValue *v = cell->type == SH_ERR || cell->type == SH_STR ? sh_rich_value(g->book, cell->v.str) : NULL;
  return v && v->image && sh_media_draw_fit(cr, v->image, x + 1, y + 1, w - 3, h - 3);
}

static void draw_text(ShGrid *g, cairo_t *cr, const ShCell *cell, const ShStyle *st, const char *text, guint32 fmt_color,
                      double x, double y, double w, double h, double clip_x1, double clip_x2) {
  if (!*text) return;
  PangoLayout *l = g->layout;
  pango_layout_set_font_description(l, font_for(g, st, g->zoom));
  set_attrs(g, l, st, cell, text, g->zoom);
  double pad = PAD * g->zoom + st->indent * 9 * g->zoom;
  if (st->wrap) {
    pango_layout_set_width(l, MAX(1, (int)((w - 2 * PAD * g->zoom) * PANGO_SCALE)));
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  } else pango_layout_set_width(l, -1);
  if (!st->wrap && strchr(text, '\n')) {
    char *t = g_strndup(text, shown(text, FALSE));
    for (char *p = t; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
    pango_layout_set_text(l, t, -1);
    g_free(t);
  } else pango_layout_set_text(l, text, shown(text, st->wrap));
  int lw, lh;
  pango_layout_get_pixel_size(l, &lw, &lh);
  int ha = st->halign;
  if (ha == SH_HA_GENERAL || ha == SH_HA_FILL)
    ha = cell->type == SH_NUM ? SH_HA_RIGHT : (cell->type == SH_BOOL || cell->type == SH_ERR) ? SH_HA_CENTER : SH_HA_LEFT;
  if (ha == SH_HA_JUSTIFY) ha = SH_HA_LEFT;
  if (ha == SH_HA_CENTER_SEL) ha = SH_HA_CENTER;
  if (cell->type == SH_NUM && !st->wrap && !st->rotation && lw > w - 2 * PAD * g->zoom && w > 4 && !st->numfmt && isfinite(cell->v.num)) {
    double v = cell->v.num, a = fabs(v);
    int intd = a >= 1 ? (int)floor(log10(a)) + 1 : 1;
    gboolean fit = FALSE;
    if (intd <= 11)
      for (int d = MAX(0, 10 - intd); d >= 0 && !fit; d--) {
        char *t = sh_format_general(v, d, FALSE);
        pango_layout_set_text(l, t, -1);
        g_free(t);
        pango_layout_get_pixel_size(l, &lw, &lh);
        fit = lw <= w - 2 * PAD * g->zoom;
        if (a < 1 && a > 0 && d < 2) break;
      }
    for (int d = 5; d >= 0 && !fit; d--) {
      char *t = sh_format_general(v, d, TRUE);
      pango_layout_set_text(l, t, -1);
      g_free(t);
      pango_layout_get_pixel_size(l, &lw, &lh);
      fit = lw <= w - 2 * PAD * g->zoom;
    }
  }
  if (cell->type == SH_NUM && !st->wrap && !st->rotation && lw > (g->print ? w * 1.04 : w - 2) && w > 4) {
    int n = MAX(1, (int)((w - 4) / (7 * g->zoom)));
    char *hashes = g_strnfill(MIN(n, 60), '#');
    pango_layout_set_text(l, hashes, -1);
    g_free(hashes);
    pango_layout_get_pixel_size(l, &lw, &lh);
    ha = SH_HA_CENTER;
  }
  double tx;
  if (st->wrap) {
    pango_layout_set_alignment(l, ha == SH_HA_RIGHT ? PANGO_ALIGN_RIGHT : ha == SH_HA_CENTER ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
    tx = x + PAD * g->zoom;
  } else {
    pango_layout_set_alignment(l, PANGO_ALIGN_LEFT);
    if (ha == SH_HA_RIGHT) tx = x + w - pad - lw;
    else if (ha == SH_HA_CENTER) tx = x + (w - lw) / 2;
    else tx = x + pad;
  }
  double ty;
  if (st->valign == SH_VA_TOP) ty = y + 2 * g->zoom;
  else if (st->valign == SH_VA_CENTER) ty = y + (h - lh) / 2;
  else ty = y + h - lh - 2 * g->zoom;
  if (lh > h && st->valign != SH_VA_BOTTOM) ty = y + 1;
  guint32 color = fmt_color ? fmt_color : st->color;
  if (st->rotation && st->rotation != 255) {
    double deg = st->rotation <= 90 ? -st->rotation : st->rotation - 90, a = deg * G_PI / 180;
    double bh = fabs(lw * sin(a)) + fabs(lh * cos(a)), bw = fabs(lw * cos(a)) + fabs(lh * sin(a));
    double cx = ha == SH_HA_LEFT && st->halign != SH_HA_GENERAL ? x + pad + bw / 2 : ha == SH_HA_RIGHT && st->halign != SH_HA_GENERAL ? x + w - pad - bw / 2 : x + w / 2;
    double cy = st->valign == SH_VA_TOP ? y + 2 + bh / 2 : st->valign == SH_VA_CENTER ? y + h / 2 : y + h - 3 - bh / 2;
    cairo_save(cr);
    cairo_rectangle(cr, fabs(deg) == 90 ? x : x - h, y, fabs(deg) == 90 ? w : w + 2 * h, h);
    cairo_clip(cr);
    set_rgb(cr, color ? color & 0xFFFFFF : 0);
    cairo_translate(cr, cx, cy);
    cairo_rotate(cr, a);
    cairo_move_to(cr, -lw / 2.0, -lh / 2.0);
    pango_cairo_show_layout(cr, l);
    cairo_restore(cr);
    return;
  }
  cairo_save(cr);
  cairo_rectangle(cr, clip_x1, y, clip_x2 - clip_x1, h);
  cairo_clip(cr);
  set_rgb(cr, color ? color & 0xFFFFFF : 0x000000);
  cairo_move_to(cr, round(tx), round(ty));
  pango_cairo_show_layout(cr, l);
  cairo_restore(cr);
}

static gboolean same_object(const ShObject *a, const ShObject *b) {
  return a == b || (a->index >= 0 && a->index == b->index && a->sub[2] > 0 && b->sub[2] > 0);
}

static void object_box(ShGrid *g, const ShObject *o, double *x1, double *y1, double *x2, double *y2) {
  if (g->drag >= DRAG_OBJ_MOVE && g->obj_moved && g->obj >= 0 && same_object(o, g->sheet->x->objects->pdata[g->obj])) {
    *x1 = g->obj_box[0]; *y1 = g->obj_box[1]; *x2 = g->obj_box[2]; *y2 = g->obj_box[3];
    return;
  }
  if (o->anchor == SH_ANCHOR_ABS) { *x1 = o->dx1; *y1 = o->dy1; }
  else {
    *x1 = g->colpos[MIN(o->c1, g->ncols)] + MIN(o->dx1, colw(g, o->c1));
    *y1 = g->rowpos[MIN(o->r1, g->nrows)] + MIN(o->dy1, rowh(g, o->r1));
  }
  if (o->anchor == SH_ANCHOR_TWO) {
    *x2 = g->colpos[MIN(o->c2, g->ncols)] + MIN(o->dx2, colw(g, o->c2));
    *y2 = g->rowpos[MIN(o->r2, g->nrows)] + MIN(o->dy2, rowh(g, o->r2));
  } else { *x2 = *x1 + o->w; *y2 = *y1 + o->h; }
}

static void draw_filter_buttons(ShGrid *g, cairo_t *cr, const Pane *p) {
  const ShExtras *x = g->sheet->x;
  for (guint i = 0; i <= x->tables->len; i++) {
    const ShFilter *f = i ? ((ShTable *)x->tables->pdata[i - 1])->filter : x->filter;
    if (!f || f->range.r1 < p->r0 || f->range.r1 > p->r1) continue;
    for (int c = MAX(f->range.c1, p->c0); c <= MIN(f->range.c2, p->c1); c++) {
      GdkRectangle a, b;
      if (!sh_grid_cell_rect(g, f->range.r1, c, &a) || a.width < 12) continue;
      button_rect(g, &a, &b);
      gboolean on = sh_filter_active(f, c);
      set_rgb(cr, on ? 0x188038 : 0xFFFFFF);
      cairo_rectangle(cr, b.x, b.y, b.width, b.height);
      cairo_fill_preserve(cr);
      set_rgb(cr, on ? 0x188038 : 0xD0D4D9);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
      set_rgb(cr, on ? 0xFFFFFF : 0x3C4043);
      double u = b.width / 17.0, cx = b.x + b.width / 2.0, cy = b.y + b.height / 2.0;
      for (int k = 0; k < 3; k++) cairo_rectangle(cr, cx - (5 - 2 * k) * u, cy + (k - 1) * 3.5 * u - .8 * u, 2 * (5 - 2 * k) * u, 1.6 * u);
      cairo_fill(cr);
    }
  }
}

static void draw_pane(ShGrid *g, cairo_t *cr, Pane *p, GPtrArray *merges) {
  ShSheet *sh = g->sheet;
  ShBook *b = g->book;
  cairo_save(cr);
  if (g->print) cairo_rectangle(cr, p->x - 2, p->y - 2, p->w + 3, p->h + 3);
  else cairo_rectangle(cr, p->x, p->y, p->w, p->h);
  cairo_clip(cr);
  if (!g->print) {
    set_rgb(cr, SHEET_BG);
    cairo_paint(cr);
  }

  if (g->print ? g->print_grid : sh->show_grid) {
    set_rgb(cr, g->print ? PRINT_LINE : GRID_LINE);
    cairo_set_line_width(cr, g->print ? .7 : 1);
    double ytop = row_y(g, p->r0), ybot = row_y(g, p->r1) + rowh(g, p->r1) * g->zoom;
    double xl = col_x(g, p->c0), xr = col_x(g, p->c1) + colw(g, p->c1) * g->zoom;
    for (int c = p->c0; c <= p->c1; c++) {
      if (colw(g, c) <= 0) continue;
      double x = floor(col_x(g, c) + colw(g, c) * g->zoom) - 0.5;
      cairo_move_to(cr, x, ytop);
      cairo_line_to(cr, x, ybot);
    }
    for (int r = p->r0; r <= p->r1; r++) {
      if (rowh(g, r) <= 0) continue;
      double y = floor(row_y(g, r) + rowh(g, r) * g->zoom) - 0.5;
      cairo_move_to(cr, xl, y);
      cairo_line_to(cr, xr, y);
    }
    if (g->print) {
      cairo_move_to(cr, xl - .5, ytop); cairo_line_to(cr, xl - .5, ybot);
      cairo_move_to(cr, xl, ytop - .5); cairo_line_to(cr, xr, ytop - .5);
    }
    cairo_stroke(cr);
  }

  gboolean extra = g->cond || sh->x->tables->len;
  for (int r = p->r0; r <= p->r1; r++) {
    if (rowh(g, r) <= 0) continue;
    const ShRow *row = sh_row(sh, r);
    double y = row_y(g, r), h = rowh(g, r) * g->zoom;
    guint i = 0;
    for (int c = p->c0; c <= p->c1; c++) {
      while (row && i < row->n && row->cells[i].col < c) i++;
      const ShCell *cell = row && i < row->n && row->cells[i].col == c ? &row->cells[i] : NULL;
      if (colw(g, c) <= 0) continue;
      Look k = {0};
      if (extra) look_at(g, r, c, cell, &k);
      else {
        guint32 id = cell ? cell->style : row && row->style ? row->style : c < (int)sh->cols->len ? g_array_index(sh->cols, ShCol, c).style : 0;
        if (!id) continue;
        k.st = sh_book_get_style(b, id);
      }
      double x = col_x(g, c), w = colw(g, c) * g->zoom;
      if (k.st->fill) {
        set_rgb(cr, k.st->fill);
        cairo_rectangle(cr, floor(x) - 1, floor(y) - 1, ceil(w) + 1, ceil(h) + 1);
        cairo_fill(cr);
      }
      if (k.fx && k.fx->bar) sh_cond_draw_bar(cr, k.fx, x, y, w, h);
    }
  }

  for (guint i = 0; i < merges->len; i++) {
    const ShRange *m = merges->pdata[i];
    ShCell *cell = sh_cell(sh, m->r1, m->c1);
    Look k;
    look_at(g, m->r1, m->c1, cell, &k);
    const ShStyle *st = k.st;
    double x = col_x(g, m->c1), y = row_y(g, m->r1);
    double w = col_x(g, m->c2) + colw(g, m->c2) * g->zoom - x, h = row_y(g, m->r2) + rowh(g, m->r2) * g->zoom - y;
    set_rgb(cr, st->fill ? st->fill : SHEET_BG);
    cairo_rectangle(cr, floor(x), floor(y), ceil(w) - 1, ceil(h) - 1);
    cairo_fill(cr);
  }

  if (g->found_r >= p->r0 && g->found_r <= p->r1 && g->found_c >= p->c0 && g->found_c <= p->c1) {
    set_rgb(cr, FOUND_BG);
    cairo_rectangle(cr, col_x(g, g->found_c), row_y(g, g->found_r), colw(g, g->found_c) * g->zoom - 1, rowh(g, g->found_r) * g->zoom - 1);
    cairo_fill(cr);
  }

  for (int r = p->r0; r <= p->r1; r++) {
    ShRow *row = sh_row(sh, r);
    if (!row || !row->n || rowh(g, r) <= 0) continue;
    double y = row_y(g, r), h = rowh(g, r) * g->zoom;
    guint start = 0;
    for (guint i = 0; i < row->n; i++) {
      if (row->cells[i].col >= p->c0) break;
      if (row->cells[i].type != SH_EMPTY) start = i;
    }
    for (guint i = start; i < row->n; i++) {
      ShCell *cell = &row->cells[i];
      int c = cell->col;
      if (cell->type == SH_EMPTY) continue;
      if (c > p->c1) {
        const ShStyle *st = sh_book_get_style(b, cell->style);
        if (cell->type != SH_STR || st->wrap || (st->halign != SH_HA_RIGHT && st->halign != SH_HA_CENTER)) break;
        if (c > p->c1 + 8) break;
      }
      if (c >= g->ncols) break;
      if (r == g->edit_r && c == g->edit_c) continue;
      const ShRange *m = NULL;
      if (merges->len && in_merge_list(merges, r, c, &m)) continue;
      if (colw(g, c) <= 0) continue;
      Look k;
      look_at(g, r, c, cell, &k);
      const ShStyle *st = k.st;
      double x = col_x(g, c), w = colw(g, c) * g->zoom;
      if (k.fx && k.fx->icons) {
        double sz = MIN(13 * g->zoom, h - 3);
        sh_cond_draw_icon(cr, k.fx, x + 2 * g->zoom, y + (h - sz) / 2, sz);
        if (st->halign == SH_HA_LEFT) { x += sz + 3 * g->zoom; w -= sz + 3 * g->zoom; }
      }
      if (k.fx && k.fx->hide_value) continue;
      guint32 fc;
      char *text = look_text(g, &k, cell, &fc);
      gboolean btn = has_button(g, r, c);
      if (btn) {
        GdkRectangle br, cr_ = {(int)x, (int)y, (int)w, (int)h};
        button_rect(g, &cr_, &br);
        w -= br.width;
      }
      double cx1 = x, cx2 = x + w;
      if (cell->type == SH_STR && !st->wrap && !btn) {
        int ha = st->halign == SH_HA_GENERAL ? SH_HA_LEFT : st->halign;
        int lim = MIN(p->c1 + 1, g->ncols - 1);
        if (ha == SH_HA_LEFT || ha == SH_HA_CENTER || ha == SH_HA_CENTER_SEL || ha == SH_HA_JUSTIFY) {
          for (int k = c + 1; k <= lim + 20 && k < g->ncols && cell_blank(sh, r, k) && !(merges->len && in_merge_list(merges, r, k, NULL)); k++)
            cx2 = col_x(g, k) + colw(g, k) * g->zoom;
        }
        if (ha == SH_HA_RIGHT || ha == SH_HA_CENTER || ha == SH_HA_CENTER_SEL) {
          for (int k = c - 1; k >= 0 && k >= c - 40 && cell_blank(sh, r, k) && !(merges->len && in_merge_list(merges, r, k, NULL)); k--)
            cx1 = col_x(g, k);
        }
        if (ha == SH_HA_CENTER_SEL) {
          x = cx1; w = cx2 - cx1;
        }
      }
      if (!draw_cell_picture(g, cr, cell, x, y, w, h)) draw_text(g, cr, cell, st, text, fc, x, y, w, h, cx1, cx2 - 1);
      g_free(text);
    }
  }

  for (guint i = 0; i < merges->len; i++) {
    const ShRange *m = merges->pdata[i];
    if (m->r1 == g->edit_r && m->c1 == g->edit_c) continue;
    ShCell *cell = sh_cell(sh, m->r1, m->c1);
    if (!cell || cell->type == SH_EMPTY) continue;
    Look k;
    look_at(g, m->r1, m->c1, cell, &k);
    const ShStyle *st = k.st;
    double x = col_x(g, m->c1), y = row_y(g, m->r1);
    double w = col_x(g, m->c2) + colw(g, m->c2) * g->zoom - x, h = row_y(g, m->r2) + rowh(g, m->r2) * g->zoom - y;
    guint32 fc;
    char *text = look_text(g, &k, cell, &fc);
    if (!draw_cell_picture(g, cr, cell, x, y, w, h)) draw_text(g, cr, cell, st, text, fc, x, y, w, h, x, x + w - 1);
    g_free(text);
  }

  for (int r = MAX(p->r0 - 1, 0); r <= p->r1; r++) {
    const ShRow *row = sh_row(sh, r);
    if (rowh(g, r) <= 0) continue;
    double y = row_y(g, r), h = rowh(g, r) * g->zoom;
    guint i = 0;
    for (int c = MAX(p->c0 - 1, 0); c <= p->c1; c++) {
      while (row && i < row->n && row->cells[i].col < c) i++;
      const ShCell *cell = row && i < row->n && row->cells[i].col == c ? &row->cells[i] : NULL;
      Look k = {0};
      if (extra) look_at(g, r, c, cell, &k);
      else {
        guint32 id = cell ? cell->style : row && row->style ? row->style : c < (int)sh->cols->len ? g_array_index(sh->cols, ShCol, c).style : 0;
        if (!id) continue;
        k.st = sh_book_get_style(b, id);
      }
      const ShStyle *st = k.st;
      if (!(st->border[0] | st->border[1] | st->border[2] | st->border[3])) continue;
      const ShRange *m = NULL;
      if (merges->len && in_merge_list(merges, r, c, &m) && (m->r1 != r || m->c1 != c)) {
        ShStyle tmp = *st;
        if (r != m->r1) tmp.border[SH_SIDE_T] = 0;
        if (r != m->r2) tmp.border[SH_SIDE_B] = 0;
        if (c != m->c1) tmp.border[SH_SIDE_L] = 0;
        if (c != m->c2) tmp.border[SH_SIDE_R] = 0;
        draw_borders(g, cr, &tmp, col_x(g, c), y, colw(g, c) * g->zoom, h);
        continue;
      }
      if (m) {
        double x = col_x(g, m->c1), yy = row_y(g, m->r1);
        double w = col_x(g, m->c2) + colw(g, m->c2) * g->zoom - x, hh = row_y(g, m->r2) + rowh(g, m->r2) * g->zoom - yy;
        draw_borders(g, cr, st, x, yy, w, hh);
      } else draw_borders(g, cr, st, col_x(g, c), y, colw(g, c) * g->zoom, h);
    }
  }

  if (!g->print) draw_filter_buttons(g, cr, p);

  for (guint i = 0; !g->print && i < sh->x->notes->len; i++) {
    const ShNote *n = sh->x->notes->pdata[i];
    GdkRectangle a;
    if (n->r < p->r0 || n->r > p->r1 || n->c < p->c0 || n->c > p->c1 || !sh_grid_cell_rect(g, n->r, n->c, &a)) continue;
    double t = MIN(7 * g->zoom, a.height / 2.0);
    set_rgb(cr, 0xF29900);
    cairo_move_to(cr, a.x + a.width - t, a.y);
    cairo_line_to(cr, a.x + a.width, a.y);
    cairo_line_to(cr, a.x + a.width, a.y + t);
    cairo_close_path(cr);
    cairo_fill(cr);
  }

  for (guint i = 0; (!g->print || g->print_objects) && i < sh->x->objects->len; i++) {
    const ShObject *o = sh->x->objects->pdata[i];
    double x1, y1, x2, y2;
    object_box(g, o, &x1, &y1, &x2, &y2);
    double ox = p->c0 < g->fc ? g->hx : g->hx + frozen_w(g) - g->colpos[g->fc] * g->zoom - hval(g);
    double oy = p->r0 < g->fr ? g->hy : g->hy + frozen_h(g) - g->rowpos[g->fr] * g->zoom - vval(g);
    double x = ox + x1 * g->zoom, y = oy + y1 * g->zoom, w = (x2 - x1) * g->zoom, h = (y2 - y1) * g->zoom;
    double slack = o->rotation ? MAX(w, h) : g->print ? -1.5 : 4;
    if (x - slack > p->x + p->w || y - slack > p->y + p->h || x + w + slack < p->x || y + h + slack < p->y) continue;
    sh_object_draw(g->objs, cr, sh, o, x, y, w, h, g->zoom);
  }

  cairo_restore(cr);
}

static gboolean dropdown_rect(ShGrid *g, GdkRectangle *out) {
  if (!g->editable) return FALSE;
  const ShValid *v = sh_valid_at(g->sheet->x, g->ar, g->ac);
  GdkRectangle a;
  if (!v || v->type != SH_DV_LIST || v->no_dropdown || !sh_grid_cell_rect(g, g->ar, g->ac, &a) || a.width < 14) return FALSE;
  button_rect(g, &a, out);
  return TRUE;
}

static gboolean fill_handle(ShGrid *g, double *x, double *y) {
  if (!g->editable || g->edit_r >= 0 || g->obj >= 0 || (g->full_r && g->full_c)) return FALSE;
  ShRange s = g->sel;
  *x = g->full_c ? g->hx : floor(col_x(g, s.c2) + colw(g, s.c2) * g->zoom) - 0.5;
  *y = g->full_r ? g->hy : floor(row_y(g, s.r2) + rowh(g, s.r2) * g->zoom) - 0.5;
  if (!g->full_c && s.c2 >= g->fc && *x < g->hx + frozen_w(g) - 1) return FALSE;
  if (!g->full_r && s.r2 >= g->fr && *y < g->hy + frozen_h(g) - 1) return FALSE;
  if (g->full_r) *y += 5;
  if (g->full_c) *x += 5;
  return TRUE;
}

static gboolean on_fill_handle(ShGrid *g, double x, double y) {
  double hx, hy;
  return fill_handle(g, &hx, &hy) && fabs(x - hx) <= 6 && fabs(y - hy) <= 6;
}

static void draw_fill(ShGrid *g, cairo_t *cr, double W, double H) {
  double x, y;
  cairo_save(cr);
  cairo_rectangle(cr, g->hx - 1, g->hy - 1, W, H);
  cairo_clip(cr);
  if (g->drag == DRAG_FILL && g->fill.r1 >= 0) {
    ShRange s = g->sel, f = g->fill;
    f.r1 = MIN(f.r1, s.r1); f.c1 = MIN(f.c1, s.c1); f.r2 = MAX(f.r2, s.r2); f.c2 = MAX(f.c2, s.c2);
    double x1 = floor(col_x(g, f.c1)) - 0.5, y1 = floor(row_y(g, f.r1)) - 0.5;
    double x2 = floor(col_x(g, f.c2) + colw(g, f.c2) * g->zoom) - 0.5, y2 = floor(row_y(g, f.r2) + rowh(g, f.r2) * g->zoom) - 0.5;
    static const double dash[] = {4, 3};
    set_rgb(cr, 0xFFFFFF);
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, x1, y1, x2 - x1, y2 - y1);
    cairo_stroke_preserve(cr);
    set_rgb(cr, SEL_BLUE);
    cairo_set_dash(cr, dash, 2, 0);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);
  }
  if (fill_handle(g, &x, &y) && x < W + 5 && y < H + 5) {
    cairo_arc(cr, x, y, 5, 0, 2 * G_PI);
    set_rgb(cr, 0xFFFFFF);
    cairo_fill(cr);
    cairo_arc(cr, x, y, 4, 0, 2 * G_PI);
    set_rgb(cr, SEL_BLUE);
    cairo_fill(cr);
  }
  cairo_restore(cr);
}

#define OBJ_HANDLE 4.5
static const signed char handle_dir[8][2] = {{-1, -1}, {0, -1}, {1, -1}, {1, 0}, {1, 1}, {0, 1}, {-1, 1}, {-1, 0}};

static double obj_wx(ShGrid *g, double x) {
  double f = g->colpos[g->fc];
  return x < f ? g->hx + x * g->zoom : g->hx + frozen_w(g) + (x - f) * g->zoom - hval(g);
}
static double obj_wy(ShGrid *g, double y) {
  double f = g->rowpos[g->fr];
  return y < f ? g->hy + y * g->zoom : g->hy + frozen_h(g) + (y - f) * g->zoom - vval(g);
}
static double obj_sx(ShGrid *g, double wx) {
  return wx < g->hx + frozen_w(g) ? (wx - g->hx) / g->zoom : g->colpos[g->fc] + (wx - g->hx - frozen_w(g) + hval(g)) / g->zoom;
}
static double obj_sy(ShGrid *g, double wy) {
  return wy < g->hy + frozen_h(g) ? (wy - g->hy) / g->zoom : g->rowpos[g->fr] + (wy - g->hy - frozen_h(g) + vval(g)) / g->zoom;
}

static const ShObject *selected(ShGrid *g) {
  return g->sheet && g->obj >= 0 && g->obj < (int)g->sheet->x->objects->len ? g->sheet->x->objects->pdata[g->obj] : NULL;
}

static int object_handle_at(ShGrid *g, double x, double y) {
  const ShObject *o = selected(g);
  if (!o || x < g->hx || y < g->hy) return -1;
  double x1, y1, x2, y2;
  object_box(g, o, &x1, &y1, &x2, &y2);
  double a = obj_wx(g, x1), b = obj_wy(g, y1), c = obj_wx(g, x2), d = obj_wy(g, y2);
  for (int pass = 0; pass < 2; pass++)
    for (int i = pass; i < 8; i += 2) {
      double hx = (a + c) / 2 + handle_dir[i][0] * (c - a) / 2, hy = (b + d) / 2 + handle_dir[i][1] * (d - b) / 2;
      if (pass && (handle_dir[i][0] ? d - b : c - a) < 24) continue;
      if (fabs(x - hx) <= OBJ_HANDLE + 2.5 && fabs(y - hy) <= OBJ_HANDLE + 2.5) return i;
    }
  return -1;
}

static int object_at(ShGrid *g, double wx, double wy) {
  if (!g->sheet || wx < g->hx || wy < g->hy) return -1;
  double x = obj_sx(g, wx), y = obj_sy(g, wy), slack = 4 / g->zoom;
  for (guint i = g->sheet->x->objects->len; i > 0; i--) {
    const ShObject *o = g->sheet->x->objects->pdata[i - 1];
    double x1, y1, x2, y2;
    object_box(g, o, &x1, &y1, &x2, &y2);
    if (o->sub[2] > 0) {
      double w = x2 - x1, h = y2 - y1;
      x1 += o->sub[0] * w; y1 += o->sub[1] * h;
      x2 = x1 + o->sub[2] * w; y2 = y1 + o->sub[3] * h;
    }
    if (x2 - x1 < 2 * slack) { x1 -= slack; x2 += slack; }
    if (y2 - y1 < 2 * slack) { y1 -= slack; y2 += slack; }
    if (x >= x1 && x <= x2 && y >= y1 && y <= y2) return i - 1;
  }
  return -1;
}

static void draw_object_frame(ShGrid *g, cairo_t *cr, double W, double H) {
  const ShObject *o = selected(g);
  if (!o || !g->editable) return;
  double x1, y1, x2, y2;
  object_box(g, o, &x1, &y1, &x2, &y2);
  double a = floor(obj_wx(g, x1)) + 0.5, b = floor(obj_wy(g, y1)) + 0.5, c = floor(obj_wx(g, x2)) + 0.5, d = floor(obj_wy(g, y2)) + 0.5;
  cairo_save(cr);
  cairo_rectangle(cr, g->hx, g->hy, W - g->hx, H - g->hy);
  cairo_clip(cr);
  set_rgb(cr, SEL_BLUE);
  cairo_set_line_width(cr, 1);
  cairo_rectangle(cr, a, b, c - a, d - b);
  cairo_stroke(cr);
  for (int i = 0; i < 8; i++) {
    double hx = floor((a + c) / 2 + handle_dir[i][0] * (c - a) / 2) + 0.5, hy = floor((b + d) / 2 + handle_dir[i][1] * (d - b) / 2) + 0.5;
    if ((i & 1) && (handle_dir[i][0] ? d - b : c - a) < 24) continue;
    cairo_rectangle(cr, hx - OBJ_HANDLE + 0.5, hy - OBJ_HANDLE + 0.5, 2 * OBJ_HANDLE - 1, 2 * OBJ_HANDLE - 1);
    set_rgb(cr, 0xFFFFFF);
    cairo_fill_preserve(cr);
    set_rgb(cr, SEL_BLUE);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
}

void sh_grid_select_object(ShGrid *g, int index) {
  if (index == g->obj) return;
  g->obj = index;
  gtk_widget_queue_draw(GTK_WIDGET(g));
}

int sh_grid_object(ShGrid *g) { return selected(g) ? g->obj : -1; }

void sh_grid_object_box(ShGrid *g, int index, double box[4]) {
  object_box(g, g->sheet->x->objects->pdata[index], &box[0], &box[1], &box[2], &box[3]);
}

static void place(const double *pos, int n, double v, int *index, double *off) {
  int lo = 0, hi = n - 1;
  while (lo < hi) { int mid = (lo + hi + 1) / 2; if (pos[mid] <= v) lo = mid; else hi = mid - 1; }
  *index = lo;
  *off = CLAMP(v - pos[lo], 0, pos[lo + 1] - pos[lo]);
}

void sh_grid_object_place(ShGrid *g, int index, const double box[4]) {
  const ShObject *sel = g->sheet->x->objects->pdata[index];
  for (guint i = 0; i < g->sheet->x->objects->len; i++) {
    ShObject *o = g->sheet->x->objects->pdata[i];
    if (!same_object(o, sel)) continue;
    if (o->anchor == SH_ANCHOR_ABS) { o->dx1 = box[0]; o->dy1 = box[1]; }
    else {
      place(g->colpos, g->ncols, box[0], &o->c1, &o->dx1);
      place(g->rowpos, g->nrows, box[1], &o->r1, &o->dy1);
    }
    if (o->anchor == SH_ANCHOR_TWO) {
      place(g->colpos, g->ncols, box[2], &o->c2, &o->dx2);
      place(g->rowpos, g->nrows, box[3], &o->r2, &o->dy2);
    } else { o->w = box[2] - box[0]; o->h = box[3] - box[1]; }
    o->moved = TRUE;
    memcpy(o->box, box, sizeof o->box);
  }
}

static const char *handle_cursor(int i) {
  static const char *const n[] = {"nwse-resize", "ns-resize", "nesw-resize", "ew-resize"};
  return n[i % 4];
}

static void drag_object(ShGrid *g, double wx, double wy, gboolean shift) {
  double x = obj_sx(g, wx), y = obj_sy(g, wy), dx = x - g->obj_px, dy = y - g->obj_py;
  const double *f = g->obj_from;
  if (!g->obj_moved && fabs(dx) * g->zoom < 3 && fabs(dy) * g->zoom < 3) return;
  double b[4] = {f[0], f[1], f[2], f[3]}, w = f[2] - f[0], h = f[3] - f[1], W = g->colpos[g->ncols], H = g->rowpos[g->nrows];
  if (g->drag == DRAG_OBJ_MOVE) {
    if (shift) { if (fabs(dx) > fabs(dy)) dy = 0; else dx = 0; }
    dx = CLAMP(dx, -f[0], MAX(W - f[2], -f[0]));
    dy = CLAMP(dy, -f[1], MAX(H - f[3], -f[1]));
    b[0] += dx; b[2] += dx; b[1] += dy; b[3] += dy;
  } else {
    int sx = handle_dir[g->obj_handle][0], sy = handle_dir[g->obj_handle][1];
    const ShObject *o = selected(g);
    double nw = MAX(w + sx * dx, 8), nh = MAX(h + sy * dy, 8);
    if (sx && sy && o && (o->kind == SH_OBJ_IMAGE) != shift && w > 0 && h > 0) {
      double k = MAX(nw / w, nh / h), kw = (sx > 0 ? W - f[0] : f[2]) / w, kh = (sy > 0 ? H - f[1] : f[3]) / h;
      k = MIN(k, MIN(kw, kh));
      nw = w * k; nh = h * k;
    }
    if (sx > 0) b[2] = MIN(f[0] + nw, W); else if (sx < 0) b[0] = MAX(f[2] - nw, 0);
    if (sy > 0) b[3] = MIN(f[1] + nh, H); else if (sy < 0) b[1] = MAX(f[3] - nh, 0);
  }
  memcpy(g->obj_box, b, sizeof b);
  g->obj_moved = TRUE;
  gtk_widget_queue_draw(GTK_WIDGET(g));
}

gboolean sh_grid_cancel_drag(ShGrid *g) {
  if (g->drag != DRAG_FILL && g->drag != DRAG_OBJ_MOVE && g->drag != DRAG_OBJ_SIZE) return FALSE;
  g->drag = DRAG_NONE;
  g->obj_moved = FALSE;
  gtk_widget_queue_draw(GTK_WIDGET(g));
  return TRUE;
}

static void draw_selection(ShGrid *g, cairo_t *cr, Pane *p, double W, double H) {
  ShSheet *sh = g->sheet;
  cairo_save(cr);
  double x0 = MAX(p->x - 2, g->hx), y0 = MAX(p->y - 2, g->hy);
  cairo_rectangle(cr, x0, y0, MIN(p->x + p->w + 2, W) - x0, MIN(p->y + p->h + 2, H) - y0);
  cairo_clip(cr);
  ShRange s = g->sel;
  {
    double x1 = col_x(g, s.c1), y1 = row_y(g, s.r1);
    double x2 = col_x(g, s.c2) + colw(g, s.c2) * g->zoom, y2 = row_y(g, s.r2) + rowh(g, s.r2) * g->zoom;
    gboolean multi = s.r1 != s.r2 || s.c1 != s.c2;
    const ShRange *cm = sh_merge_at(sh, g->ar, g->ac);
    gboolean single_merge = cm && cm->r1 == s.r1 && cm->r2 == s.r2 && cm->c1 == s.c1 && cm->c2 == s.c2;
    if (multi && !single_merge) {
      cairo_save(cr);
      cairo_reset_clip(cr);
      cairo_rectangle(cr, p->x, p->y, p->w, p->h);
      cairo_clip(cr);
      cairo_set_source_rgba(cr, 0, 0x7a / 255.0, 1, 0.13);
      cairo_rectangle(cr, x1, y1, x2 - x1, y2 - y1);
      GdkRectangle ac;
      if (sh_grid_cell_rect(g, g->ar, g->ac, &ac)) {
        cairo_rectangle(cr, ac.x + ac.width, ac.y, -ac.width, ac.height);
      }
      cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
      cairo_fill(cr);
      cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
      cairo_restore(cr);
      set_rgb(cr, SEL_BLUE);
      cairo_set_line_width(cr, 1);
      cairo_rectangle(cr, floor(x1) - 0.5, floor(y1) - 0.5, floor(x2) - floor(x1), floor(y2) - floor(y1));
      cairo_stroke(cr);
    }
    GdkRectangle ac;
    if (sh_grid_cell_rect(g, g->ar, g->ac, &ac)) {
      set_rgb(cr, SEL_BLUE);
      cairo_set_line_width(cr, 2);
      cairo_rectangle(cr, ac.x - 1, ac.y - 1, ac.width + 1, ac.height + 1);
      cairo_stroke(cr);
    }
    if (dropdown_rect(g, &ac)) {
      set_rgb(cr, 0xFFFFFF);
      cairo_rectangle(cr, ac.x, ac.y, ac.width, ac.height);
      cairo_fill(cr);
      set_rgb(cr, 0x5F6368);
      double mx = ac.x + ac.width / 2.0, my = ac.y + ac.height / 2.0, u = ac.width / 17.0;
      cairo_move_to(cr, mx - 4 * u, my - 2 * u); cairo_line_to(cr, mx + 4 * u, my - 2 * u); cairo_line_to(cr, mx, my + 3 * u);
      cairo_close_path(cr);
      cairo_fill(cr);
    }
  }
  cairo_restore(cr);
}

static void header_label(ShGrid *g, cairo_t *cr, const char *text, double x, double y, double w, double h, gboolean sel) {
  PangoLayout *l = g->layout;
  pango_layout_set_text(l, text, -1);
  int lw, lh;
  pango_layout_get_pixel_size(l, &lw, &lh);
  if (lw > w - 2 || lh > h + 2) return;
  od_src_hex(cr, sel ? 0xffffff : HDR_TEXT, 1);
  cairo_move_to(cr, round(x + (w - lw) / 2), round(y + (h - lh) / 2));
  pango_cairo_show_layout(cr, l);
}

static void draw_headers(ShGrid *g, cairo_t *cr, int W, int H, Pane *cp, int ncp, Pane *rp, int nrp) {
  PangoLayout *l = g->layout;
  pango_layout_set_font_description(l, g->hdr_font);
  pango_layout_set_attributes(l, NULL);
  pango_layout_set_width(l, -1);
  pango_layout_set_alignment(l, PANGO_ALIGN_LEFT);
  ShRange s = g->sel;
  gboolean all_rows = s.r1 == 0 && s.r2 >= g->nrows - 1, all_cols = s.c1 == 0 && s.c2 >= g->ncols - 1;

  od_src_hex(cr, HDR_BG, 1);
  cairo_rectangle(cr, 0, 0, W, g->hy);
  cairo_rectangle(cr, 0, g->hy, g->hx, H - g->hy);
  cairo_fill(cr);
  for (int i = 0; i < ncp; i++) {
    Pane *p = &cp[i];
    cairo_save(cr);
    cairo_rectangle(cr, p->x, 0, p->w, g->hy);
    cairo_clip(cr);
    for (int c = p->c0; c <= p->c1; c++) {
      double cw = colw(g, c) * g->zoom;
      if (cw <= 0) continue;
      double x = col_x(g, c);
      gboolean sel = c >= s.c1 && c <= s.c2;
      if (sel) {
        od_src_hex(cr, all_rows ? HDR_ALL_BG : HDR_SEL_BG, 1);
        cairo_rectangle(cr, x, 0, cw, g->hy);
        cairo_fill(cr);
        set_rgb(cr, SEL_BLUE);
        cairo_rectangle(cr, x, g->hy - 2, cw, 2);
        cairo_fill(cr);
      }
      od_src_hex(cr, HDR_LINE, 1);
      cairo_rectangle(cr, floor(x + cw) - 1, 5, 1, g->hy - 10);
      cairo_fill(cr);
      char name[8];
      sh_col_name(c, name);
      header_label(g, cr, name, x, 0, cw, g->hy, sel);
    }
    cairo_restore(cr);
  }
  for (int i = 0; i < nrp; i++) {
    Pane *p = &rp[i];
    cairo_save(cr);
    cairo_rectangle(cr, 0, p->y, g->hx, p->h);
    cairo_clip(cr);
    for (int r = p->r0; r <= p->r1; r++) {
      double rh = rowh(g, r) * g->zoom;
      if (rh <= 0) continue;
      double y = row_y(g, r);
      gboolean sel = r >= s.r1 && r <= s.r2;
      if (sel) {
        od_src_hex(cr, all_cols ? HDR_ALL_BG : HDR_SEL_BG, 1);
        cairo_rectangle(cr, 0, y, g->hx, rh);
        cairo_fill(cr);
        set_rgb(cr, SEL_BLUE);
        cairo_rectangle(cr, g->hx - 2, y, 2, rh);
        cairo_fill(cr);
      }
      od_src_hex(cr, HDR_LINE, 1);
      cairo_rectangle(cr, 5, floor(y + rh) - 1, g->hx - 10, 1);
      cairo_fill(cr);
      char num[16];
      g_snprintf(num, sizeof num, "%d", r + 1);
      header_label(g, cr, num, 0, y, g->hx, rh, sel);
    }
    cairo_restore(cr);
  }
  od_src_hex(cr, HDR_BG, 1);
  cairo_rectangle(cr, 0, 0, g->hx, g->hy);
  cairo_fill(cr);
  od_src_hex(cr, all_rows && all_cols ? 0x8c8c8c : 0x3a3a3a, 1);
  cairo_move_to(cr, g->hx - 6, g->hy - 15);
  cairo_line_to(cr, g->hx - 6, g->hy - 6);
  cairo_line_to(cr, g->hx - 15, g->hy - 6);
  cairo_close_path(cr);
  cairo_fill(cr);
  od_src_hex(cr, HDR_LINE, 1);
  cairo_rectangle(cr, 0, g->hy - 1, W, 1);
  cairo_rectangle(cr, g->hx - 1, 0, 1, H);
  cairo_fill(cr);
}

static void visible_range(ShGrid *g, double x0, double x1, double y0, double y1, gboolean frozen_c, gboolean frozen_r, Pane *p) {
  p->x = x0; p->w = x1 - x0; p->y = y0; p->h = y1 - y0;
  if (frozen_c) { p->c0 = 0; p->c1 = g->fc - 1; }
  else {
    p->c0 = MAX(col_at(g, x0 + 0.5), g->fc);
    p->c1 = MAX(col_at(g, x1 - 0.5), p->c0);
  }
  if (frozen_r) { p->r0 = 0; p->r1 = g->fr - 1; }
  else {
    p->r0 = MAX(row_at(g, y0 + 0.5), g->fr);
    p->r1 = MAX(row_at(g, y1 - 0.5), p->r0);
  }
}

static void draw_marks(ShGrid *g, cairo_t *cr, const Pane *p) {
  GdkRectangle rects[256];
  int n = 0;
  for (guint i = 0; i < g->marks->len && n < (int)G_N_ELEMENTS(rects); i++) {
    const ShRange *m = &g_array_index(g->marks, ShRange, i);
    if (m->r2 < p->r0 || m->r1 > p->r1 || m->c2 < p->c0 || m->c1 > p->c1) continue;
    double x1 = m->c1 < p->c0 ? p->x - 12 : col_x(g, m->c1), x2 = m->c2 > p->c1 ? p->x + p->w + 12 : col_x(g, m->c2) + colw(g, m->c2) * g->zoom;
    double y1 = m->r1 < p->r0 ? p->y - 12 : row_y(g, m->r1), y2 = m->r2 > p->r1 ? p->y + p->h + 12 : row_y(g, m->r2) + rowh(g, m->r2) * g->zoom;
    rects[n++] = (GdkRectangle){(int)floor(x1), (int)floor(y1), (int)ceil(x2 - x1), (int)ceil(y2 - y1)};
  }
  if (!n) return;
  cairo_save(cr);
  cairo_rectangle(cr, p->x, p->y, p->w, p->h);
  cairo_clip(cr);
  od_ai_mark_draw(g->mark, cr, rects, n, FALSE, 1);
  cairo_restore(cr);
}

static gint64 range_area(const ShRange *r) { return (gint64)(r->r2 - r->r1 + 1) * (r->c2 - r->c1 + 1); }
static int larger_first(gconstpointer a, gconstpointer b) { gint64 x = range_area(a), y = range_area(b); return x < y ? 1 : x > y ? -1 : 0; }

static void add_mark(GArray *marks, ShRange r, guint from) {
  if (r.r1 > r.r2 || r.c1 > r.c2 || marks->len >= 400) return;
  for (guint i = from; i < marks->len; i++) {
    const ShRange m = g_array_index(marks, ShRange, i);
    if (m.r2 < r.r1 || m.r1 > r.r2 || m.c2 < r.c1 || m.c1 > r.c2) continue;
    int a = MAX(r.r1, m.r1), z = MIN(r.r2, m.r2);
    add_mark(marks, (ShRange){r.r1, r.c1, a - 1, r.c2}, i + 1);
    add_mark(marks, (ShRange){z + 1, r.c1, r.r2, r.c2}, i + 1);
    add_mark(marks, (ShRange){a, r.c1, z, m.c1 - 1}, i + 1);
    add_mark(marks, (ShRange){a, m.c2 + 1, z, r.c2}, i + 1);
    return;
  }
  for (guint i = 0; i < marks->len; i++) {
    ShRange *m = &g_array_index(marks, ShRange, i);
    gboolean v = m->c1 == r.c1 && m->c2 == r.c2 && (m->r2 + 1 == r.r1 || r.r2 + 1 == m->r1);
    gboolean h = m->r1 == r.r1 && m->r2 == r.r2 && (m->c2 + 1 == r.c1 || r.c2 + 1 == m->c1);
    if (!v && !h) continue;
    *m = (ShRange){MIN(m->r1, r.r1), MIN(m->c1, r.c1), MAX(m->r2, r.r2), MAX(m->c2, r.c2)};
    return;
  }
  g_array_append_val(marks, r);
}

void sh_grid_ai_mark(ShGrid *g, ShSheet *sheet, const ShRange *ranges, int n) {
  if (!n) { if (g->mark) od_ai_mark_clear(g->mark); return; }
  if (!g->mark) { g->mark = od_ai_mark_new(GTK_WIDGET(g)); g->marks = g_array_new(FALSE, FALSE, sizeof(ShRange)); }
  g->mark_sheet = sheet;
  g_array_set_size(g->marks, 0);
  GArray *all = g_array_new(FALSE, FALSE, sizeof(ShRange));
  g_array_append_vals(all, ranges, n);
  g_array_sort(all, larger_first);
  for (guint i = 0; i < all->len; i++) add_mark(g->marks, g_array_index(all, ShRange, i), 0);
  g_array_free(all, TRUE);
  od_ai_mark_start(g->mark);
}

static gboolean grid_draw(GtkWidget *w, cairo_t *cr) {
  ShGrid *g = SH_GRID(w);
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  od_src_hex(cr, HDR_BG, 1);
  cairo_paint(cr);
  if (!g->sheet || !g->rowpos) return FALSE;
  layout_of(g);
  double fx = g->hx + frozen_w(g), fy = g->hy + frozen_h(g);
  Pane panes[4];
  int n = 0;
  visible_range(g, fx, W, fy, H, FALSE, FALSE, &panes[n++]);
  if (g->fr) visible_range(g, fx, W, g->hy, fy, FALSE, TRUE, &panes[n++]);
  if (g->fc) visible_range(g, g->hx, fx, fy, H, TRUE, FALSE, &panes[n++]);
  if (g->fr && g->fc) visible_range(g, g->hx, fx, g->hy, fy, TRUE, TRUE, &panes[n++]);
  GPtrArray *merges = g_ptr_array_new();
  for (int i = 0; i < n; i++) {
    Pane *p = &panes[i];
    if (p->w <= 0 || p->h <= 0) continue;
    g_ptr_array_set_size(merges, 0);
    for (guint k = 0; k < g->sheet->merges->len; k++) {
      ShRange *m = &g_array_index(g->sheet->merges, ShRange, k);
      if (m->r2 < p->r0 || m->r1 > p->r1 || m->c2 < p->c0 || m->c1 > p->c1) continue;
      g_ptr_array_add(merges, m);
    }
    draw_pane(g, cr, p, merges);
  }
  g_ptr_array_free(merges, TRUE);
  set_rgb(cr, FREEZE_LINE);
  if (g->fr) { cairo_rectangle(cr, g->hx, fy - 1, W - g->hx, 2); cairo_fill(cr); }
  if (g->fc) { cairo_rectangle(cr, fx - 1, g->hy, 2, H - g->hy); cairo_fill(cr); }
  for (int i = 0; i < n; i++)
    if (panes[i].w > 0 && panes[i].h > 0) draw_selection(g, cr, &panes[i], W, H);
  if (g->mark_sheet == g->sheet && od_ai_mark_visible(g->mark))
    for (int i = 0; i < n; i++) if (panes[i].w > 0 && panes[i].h > 0) draw_marks(g, cr, &panes[i]);
  draw_fill(g, cr, W, H);
  draw_object_frame(g, cr, W, H);
  Pane cp[2], rp[2];
  int ncp = 0, nrp = 0;
  if (g->fc) visible_range(g, g->hx, fx, g->hy, H, TRUE, FALSE, &cp[ncp++]);
  visible_range(g, fx, W, g->hy, H, FALSE, FALSE, &cp[ncp++]);
  if (g->fr) visible_range(g, g->hx, W, g->hy, fy, FALSE, TRUE, &rp[nrp++]);
  visible_range(g, g->hx, W, fy, H, FALSE, FALSE, &rp[nrp++]);
  draw_headers(g, cr, W, H, cp, ncp, rp, nrp);
  return FALSE;
}

static void sh_grid_init(ShGrid *g) {
  gtk_widget_set_has_window(GTK_WIDGET(g), TRUE);
  gtk_widget_set_can_focus(GTK_WIDGET(g), TRUE);
  g->zoom = 1.0;
  g->pend_r = g->pend_c = -1;
  g->fonts = g_hash_table_new_full(font_hash, font_equal, g_free, (GDestroyNotify)pango_font_description_free);
  g->hdr_font = pango_font_description_from_string("Noto Sans");
  pango_font_description_set_absolute_size(g->hdr_font, 12 * PANGO_SCALE);
  pango_font_description_set_weight(g->hdr_font, PANGO_WEIGHT_SEMIBOLD);
  g->edit_r = g->edit_c = -1;
  g->found_r = g->found_c = -1;
  g->obj = -1;
}

static void grid_realize(GtkWidget *w) {
  ShGrid *g = SH_GRID(w);
  GtkAllocation a;
  gtk_widget_get_allocation(w, &a);
  gtk_widget_set_realized(w, TRUE);
  GdkWindowAttr attr = {0};
  attr.window_type = GDK_WINDOW_CHILD;
  attr.x = a.x; attr.y = a.y; attr.width = a.width; attr.height = a.height;
  attr.wclass = GDK_INPUT_OUTPUT;
  attr.visual = gtk_widget_get_visual(w);
  attr.event_mask = gtk_widget_get_events(w) | GDK_EXPOSURE_MASK | GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                    GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_KEY_PRESS_MASK |
                    GDK_LEAVE_NOTIFY_MASK;
  g->win = gdk_window_new(gtk_widget_get_parent_window(w), &attr, GDK_WA_X | GDK_WA_Y | GDK_WA_VISUAL);
  gtk_widget_register_window(w, g->win);
  gtk_widget_set_window(w, g->win);
  layout_of(g);
}

static void grid_unrealize(GtkWidget *w) {
  ShGrid *g = SH_GRID(w);
  g_clear_object(&g->layout);
  GTK_WIDGET_CLASS(sh_grid_parent_class)->unrealize(w);
  g->win = NULL;
}

static void fit_scroll(ShGrid *g) {
  update_adjustments(g);
  if (g->pend_r >= 0 && gtk_widget_get_allocated_width(GTK_WIDGET(g)) > 1 && gtk_widget_get_allocated_height(GTK_WIDGET(g)) > 1) {
    int r = g->pend_r, c = g->pend_c;
    g->pend_r = g->pend_c = -1;
    sh_grid_scroll_to(g, r, c);
  }
}
static gboolean fit_later(gpointer d) { SH_GRID(d)->fit = 0; fit_scroll(d); return G_SOURCE_REMOVE; }

static void grid_size_allocate(GtkWidget *w, GtkAllocation *a) {
  ShGrid *g = SH_GRID(w);
  gboolean same = a->width == gtk_widget_get_allocated_width(w) && a->height == gtk_widget_get_allocated_height(w);
  gtk_widget_set_allocation(w, a);
  if (gtk_widget_get_realized(w)) gdk_window_move_resize(gtk_widget_get_window(w), a->x, a->y, a->width, a->height);
  if (!same) fit_scroll(g);
  else if (!g->fit) g->fit = g_idle_add_full(GTK_PRIORITY_RESIZE - 1, fit_later, g, NULL);
}

static void grid_pref_w(GtkWidget *w, int *min, int *nat) { *min = 100; *nat = 600; }
static void grid_pref_h(GtkWidget *w, int *min, int *nat) { *min = 80; *nat = 400; }

static void emit_sel(ShGrid *g) { g_signal_emit(g, signals[SIG_SELECTION], 0); }

static void normalise_sel(ShGrid *g) {
  ShRange s = {MIN(g->ar, g->cr), MIN(g->ac, g->cc), MAX(g->ar, g->cr), MAX(g->ac, g->cc)};
  if (g->sheet && g->sheet->merges->len) {
    gboolean grown = TRUE;
    while (grown) {
      grown = FALSE;
      for (guint i = 0; i < g->sheet->merges->len; i++) {
        ShRange *m = &g_array_index(g->sheet->merges, ShRange, i);
        if (m->r2 < s.r1 || m->r1 > s.r2 || m->c2 < s.c1 || m->c1 > s.c2) continue;
        if (m->r1 < s.r1) { s.r1 = m->r1; grown = TRUE; }
        if (m->c1 < s.c1) { s.c1 = m->c1; grown = TRUE; }
        if (m->r2 > s.r2) { s.r2 = m->r2; grown = TRUE; }
        if (m->c2 > s.c2) { s.c2 = m->c2; grown = TRUE; }
      }
    }
  }
  g->sel = s;
}

static void ensure_extent(ShGrid *g, int r, int c) {
  if (r + 50 > g->nrows || c + 5 > g->ncols) {
    int sr = g->ar, sc = g->ac;
    g->ar = MAX(g->ar, r); g->ac = MAX(g->ac, c);
    recompute(g);
    g->ar = sr; g->ac = sc;
    update_adjustments(g);
  }
}

void sh_grid_set_inset(ShGrid *g, int end) {
  if (g->inset == end) return;
  g->inset = end;
  update_adjustments(g);
  gtk_widget_queue_draw(GTK_WIDGET(g));
}

void sh_grid_scroll_to(ShGrid *g, int r, int c) {
  if (!g->sheet || !g->rowpos) return;
  r = CLAMP(r, 0, g->nrows - 1);
  c = CLAMP(c, 0, g->ncols - 1);
  int W = seen_w(g), H = gtk_widget_get_allocated_height(GTK_WIDGET(g));
  double page_w = W - g->hx - frozen_w(g), page_h = H - g->hy - frozen_h(g);
  if (page_w <= 1 || page_h <= 1) { g->pend_r = r; g->pend_c = c; return; }
  g->pend_r = g->pend_c = -1;
  if (r >= g->fr && g->vadj) {
    double top = (g->rowpos[r] - g->rowpos[g->fr]) * g->zoom, bot = top + rowh(g, r) * g->zoom;
    double v = vval(g);
    if (top < v) gtk_adjustment_set_value(g->vadj, top);
    else if (bot > v + page_h) gtk_adjustment_set_value(g->vadj, MIN(top, bot - page_h));
  }
  if (c >= g->fc && g->hadj) {
    double left = (g->colpos[c] - g->colpos[g->fc]) * g->zoom, right = left + colw(g, c) * g->zoom;
    double v = hval(g);
    if (left < v) gtk_adjustment_set_value(g->hadj, left);
    else if (right > v + page_w) gtk_adjustment_set_value(g->hadj, MIN(left, right - page_w));
  }
}

static double ai_target(double v, double page, double a, double b) {
  double margin = MIN(48, page / 8);
  if (a >= v + MIN(margin, a) - 1 && b <= v + page - margin) return v;
  if (b - a <= page - 2 * margin) return (a + b - page) / 2;
  return a >= v && a <= v + page * 0.4 ? v : a - margin;
}

void sh_grid_ai_scroll(ShGrid *g, ShRange r) {
  if (!g->sheet || !g->rowpos) return;
  ensure_extent(g, MIN(r.r2, MAX(r.r1, (int)g->sheet->rows->len)), MIN(r.c2, r.c1 + 100));
  r.r2 = MIN(r.r2, g->nrows - 1);
  r.c2 = MIN(r.c2, g->ncols - 1);
  int W = seen_w(g), H = gtk_widget_get_allocated_height(GTK_WIDGET(g));
  double page_w = W - g->hx - frozen_w(g), page_h = H - g->hy - frozen_h(g), z = g->zoom;
  if (page_w <= 1 || page_h <= 1 || !g->hadj || !g->vadj) { sh_grid_scroll_to(g, r.r1, r.c1); return; }
  if (r.r2 >= g->fr) {
    int a = MAX(r.r1, g->fr);
    double off = g->rowpos[g->fr];
    od_ai_scroll(GTK_WIDGET(g), g->vadj, ai_target(vval(g), page_h, (g->rowpos[a] - off) * z, (g->rowpos[r.r2 + 1] - off) * z));
  }
  if (r.c2 >= g->fc) {
    int a = MAX(r.c1, g->fc);
    double off = g->colpos[g->fc];
    od_ai_scroll(GTK_WIDGET(g), g->hadj, ai_target(hval(g), page_w, (g->colpos[a] - off) * z, (g->colpos[r.c2 + 1] - off) * z));
  }
}

gboolean sh_grid_object_hit(ShGrid *g, double x, double y) { return selected(g) && object_at(g, x, y) == g->obj; }

void sh_grid_object_rect(ShGrid *g, int index, GdkRectangle *r) {
  double b[4];
  sh_grid_object_box(g, index, b);
  r->x = obj_wx(g, b[0]); r->y = obj_wy(g, b[1]);
  r->width = MAX(1, obj_wx(g, b[2]) - r->x); r->height = MAX(1, obj_wy(g, b[3]) - r->y);
}

void sh_grid_view_box(ShGrid *g, double b[4]) {
  double w = seen_w(g) - g->hx - frozen_w(g), h = gtk_widget_get_allocated_height(GTK_WIDGET(g)) - g->hy - frozen_h(g);
  b[0] = g->colpos[g->fc] + hval(g) / g->zoom; b[1] = g->rowpos[g->fr] + vval(g) / g->zoom;
  b[2] = b[0] + MAX(w, 1) / g->zoom; b[3] = b[1] + MAX(h, 1) / g->zoom;
}

void sh_grid_cell_pos(ShGrid *g, int r, int c, double at[2]) {
  at[0] = g->colpos[CLAMP(c, 0, g->ncols)];
  at[1] = g->rowpos[CLAMP(r, 0, g->nrows)];
}

void sh_grid_show_box(ShGrid *g, const double b[4]) {
  double v[4], z = g->zoom;
  sh_grid_view_box(g, v);
  update_adjustments(g);
  if (b[3] > v[3] || b[1] < v[1]) gtk_adjustment_set_value(g->vadj, (MIN(b[1], b[3] + 16 - (v[3] - v[1])) < b[1] && b[3] - b[1] < v[3] - v[1] ? b[3] + 16 - (v[3] - v[1]) : b[1]) * z - g->rowpos[g->fr] * z);
  if (b[2] > v[2] || b[0] < v[0]) gtk_adjustment_set_value(g->hadj, (b[2] - b[0] < v[2] - v[0] ? b[2] + 16 - (v[2] - v[0]) : b[0]) * z - g->colpos[g->fc] * z);
}

void sh_grid_select(ShGrid *g, int r, int c, gboolean extend) {
  r = CLAMP(r, 0, SH_MAX_ROWS - 1);
  c = CLAMP(c, 0, SH_MAX_COLS - 1);
  if (!extend) g->full_r = g->full_c = FALSE;
  g->obj = -1;
  ensure_extent(g, g->full_r ? 0 : r, g->full_c ? 0 : c);
  if (!extend && g->sheet) {
    const ShRange *m = sh_merge_at(g->sheet, r, c);
    if (m) { r = m->r1; c = m->c1; }
  }
  g->cr = g->full_r ? g->nrows - 1 : r;
  g->cc = g->full_c ? g->ncols - 1 : c;
  if (!extend) { g->ar = r; g->ac = c; }
  normalise_sel(g);
  sh_grid_scroll_to(g, g->full_r ? (int)row_at(g, g->hy + frozen_h(g) + 1) : r, g->full_c ? (int)col_at(g, g->hx + frozen_w(g) + 1) : c);
  gtk_widget_queue_draw(GTK_WIDGET(g));
  emit_sel(g);
}

static void select_span(ShGrid *g, int r1, int c1, int r2, int c2) {
  g->obj = -1;
  g->full_r = r1 == 0 && r2 >= g->nrows - 1;
  g->full_c = c1 == 0 && c2 >= g->ncols - 1;
  ensure_extent(g, g->full_r ? r1 : MAX(r1, r2), g->full_c ? c1 : MAX(c1, c2));
  g->ar = r1; g->ac = c1;
  g->cr = g->full_r ? g->nrows - 1 : r2;
  g->cc = g->full_c ? g->ncols - 1 : c2;
  normalise_sel(g);
  gtk_widget_queue_draw(GTK_WIDGET(g));
  emit_sel(g);
}

void sh_grid_select_range(ShGrid *g, int r1, int c1, int r2, int c2) {
  select_span(g, r1, c1, r2, c2);
  sh_grid_scroll_to(g, r1, c1);
}

void sh_grid_mark_range(ShGrid *g, ShRange r) { select_span(g, r.r1, r.c1, r.r2, r.c2); }

void sh_grid_get_cursor(ShGrid *g, int *r, int *c) { if (r) *r = g->ar; if (c) *c = g->ac; }
void sh_grid_get_corner(ShGrid *g, int *r, int *c) { if (r) *r = g->cr; if (c) *c = g->cc; }
ShRange sh_grid_get_range(ShGrid *g) { return g->sel; }
gboolean sh_grid_whole_cols(ShGrid *g) { return g->full_r && !g->full_c; }
gboolean sh_grid_whole_rows(ShGrid *g) { return g->full_c && !g->full_r; }
void sh_grid_set_editable(ShGrid *g, gboolean on) { g->editable = on; g->obj = -1; gtk_widget_queue_draw(GTK_WIDGET(g)); }

void sh_grid_remeasure(ShGrid *g) {
  for (guint r = 0; r < g->sheet->rows->len; r++) g_array_index(g->sheet->rows, ShRow, r).auto_h = 0;
}

gboolean sh_grid_cell_at(ShGrid *g, double x, double y, int *r, int *c) {
  if (!g->sheet || x < g->hx || y < g->hy) return FALSE;
  *r = row_at(g, y); *c = col_at(g, x);
  return TRUE;
}

static void reload(ShGrid *g) {
  g_clear_pointer(&g->cond, sh_cond_eval_free);
  sh_objects_stale(g->objs);
  if (g->sheet && g->sheet->x->conds->len) g->cond = sh_cond_eval_new(g->book, g->sheet);
}

int sh_grid_n_rows(ShGrid *g) { return g->nrows; }
int sh_grid_n_cols(ShGrid *g) { return g->ncols; }

int sh_grid_page_rows(ShGrid *g) {
  int H = gtk_widget_get_allocated_height(GTK_WIDGET(g));
  double page = (H - g->hy - frozen_h(g)) / g->zoom;
  return MAX(1, (int)(page / g->sheet->def_row_h) - 1);
}

gboolean sh_grid_cell_rect(ShGrid *g, int r, int c, GdkRectangle *out) {
  if (!g->sheet || !g->rowpos || r >= g->nrows || c >= g->ncols) return FALSE;
  int r2 = r, c2 = c;
  const ShRange *m = sh_merge_at(g->sheet, r, c);
  if (m) { r = m->r1; c = m->c1; r2 = MIN(m->r2, g->nrows - 1); c2 = MIN(m->c2, g->ncols - 1); }
  double x = col_x(g, c), y = row_y(g, r);
  double x2 = col_x(g, c2) + colw(g, c2) * g->zoom, y2 = row_y(g, r2) + rowh(g, r2) * g->zoom;
  out->x = (int)floor(x);
  out->y = (int)floor(y);
  out->width = (int)floor(x2) - out->x;
  out->height = (int)floor(y2) - out->y;
  return out->width > 0 && out->height > 0;
}

void sh_grid_set_editing_cell(ShGrid *g, int r, int c) {
  g->edit_r = r; g->edit_c = c;
  gtk_widget_queue_draw(GTK_WIDGET(g));
}

gboolean sh_grid_get_found(ShGrid *g, ShRange *cell) {
  *cell = (ShRange){g->found_r, g->found_c, g->found_r, g->found_c};
  return g->found_r >= 0;
}

void sh_grid_set_found(ShGrid *g, int r, int c) {
  g->found_r = r; g->found_c = c;
  gtk_widget_queue_draw(GTK_WIDGET(g));
}

double sh_grid_get_zoom(ShGrid *g) { return g->zoom; }

void sh_grid_set_zoom(ShGrid *g, double zoom) {
  zoom = CLAMP(zoom, 0.25, 4.0);
  if (fabs(zoom - g->zoom) < 1e-6) return;
  double vy = g->vadj ? gtk_adjustment_get_value(g->vadj) / g->zoom : 0;
  double hx = g->hadj ? gtk_adjustment_get_value(g->hadj) / g->zoom : 0;
  g->zoom = zoom;
  fonts_clear(g);
  update_adjustments(g);
  if (g->vadj) gtk_adjustment_set_value(g->vadj, vy * zoom);
  if (g->hadj) gtk_adjustment_set_value(g->hadj, hx * zoom);
  gtk_widget_queue_draw(GTK_WIDGET(g));
  g_signal_emit(g, signals[SIG_ZOOM], 0);
}

void sh_grid_invalidate(ShGrid *g) {
  if (!g->sheet) return;
  reload(g);
  fonts_clear(g);
  recompute(g);
  normalise_sel(g);
  update_adjustments(g);
  gtk_widget_queue_draw(GTK_WIDGET(g));
}

void sh_grid_redraw(ShGrid *g) { gtk_widget_queue_draw(GTK_WIDGET(g)); }

ShSheet *sh_grid_get_sheet(ShGrid *g) { return g->sheet; }

void sh_grid_set_sheet(ShGrid *g, ShSheet *sheet) {
  g->sheet = sheet;
  g->nrows = g->ncols = 0;
  g->found_r = g->found_c = -1;
  g->edit_r = g->edit_c = -1;
  g->obj = -1;
  g->drag = DRAG_NONE;
  int r = sheet ? sheet->sel_r : 0, c = sheet ? sheet->sel_c : 0;
  g->ar = g->cr = r; g->ac = g->cc = c;
  g->full_r = g->full_c = FALSE;
  reload(g);
  recompute(g);
  normalise_sel(g);
  if (sheet && g->vadj) gtk_adjustment_set_value(g->vadj, 0);
  if (sheet && g->hadj) gtk_adjustment_set_value(g->hadj, 0);
  update_adjustments(g);
  sh_grid_scroll_to(g, r, c);
  gtk_widget_queue_draw(GTK_WIDGET(g));
  emit_sel(g);
}

static int resize_hit(ShGrid *g, double x, double y, gboolean *is_col) {
  if (y < g->hy && x > g->hx) {
    int c = col_at(g, x);
    double edge = col_x(g, c) + colw(g, c) * g->zoom;
    if (fabs(x - edge) <= 4) { *is_col = TRUE; return c; }
    double left = col_x(g, c);
    if (fabs(x - left) <= 4 && c > 0) {
      int k = c - 1;
      while (k > 0 && colw(g, k) <= 0) k--;
      *is_col = TRUE;
      return k;
    }
  }
  if (x < g->hx && y > g->hy) {
    int r = row_at(g, y);
    double edge = row_y(g, r) + rowh(g, r) * g->zoom;
    if (fabs(y - edge) <= 3) { *is_col = FALSE; return r; }
    double top = row_y(g, r);
    if (fabs(y - top) <= 3 && r > 0) {
      int k = r - 1;
      while (k > 0 && rowh(g, k) <= 0) k--;
      *is_col = FALSE;
      return k;
    }
  }
  return -1;
}

static void set_cursor_name(ShGrid *g, const char *name) {
  if (!g->win) return;
  GdkCursor *cur = name ? gdk_cursor_new_from_name(gdk_window_get_display(g->win), name) : NULL;
  gdk_window_set_cursor(g->win, cur);
  if (cur) g_object_unref(cur);
}

static gboolean is_link(ShGrid *g, int r, int c) {
  const ShRange *m = g->sheet->merges->len ? sh_merge_at(g->sheet, r, c) : NULL;
  if (m) { r = m->r1; c = m->c1; }
  if (sh_link_at(g->sheet->x, r, c)) return TRUE;
  const char *f = sh_formula(g->sheet, r, c);
  return f && g_ascii_strncasecmp(f, "HYPERLINK(", 10) == 0;
}

static gboolean grid_press(GtkWidget *w, GdkEventButton *e) {
  ShGrid *g = SH_GRID(w);
  if (!g->sheet) return FALSE;
  gtk_widget_grab_focus(w);
  if (e->type == GDK_2BUTTON_PRESS && e->button == 1) {
    gboolean is_col;
    if (sh_grid_object(g) >= 0 && object_at(g, e->x, e->y) >= 0) return TRUE;
    if (on_fill_handle(g, e->x, e->y)) {
      g->drag = DRAG_NONE;
      if (!g->full_r && !g->full_c) g_signal_emit(g, signals[SIG_FILL], 0, NULL, FALSE);
      return TRUE;
    }
    int idx = resize_hit(g, e->x, e->y, &is_col);
    if (idx >= 0) return TRUE;
    if (e->x > g->hx && e->y > g->hy) g_signal_emit(g, signals[SIG_ACTIVATE], 0);
    return TRUE;
  }
  if (e->type != GDK_BUTTON_PRESS) return FALSE;
  gboolean shift = (e->state & GDK_SHIFT_MASK) != 0;
  int obj = g->editable ? object_at(g, e->x, e->y) : -1, handle = g->editable ? object_handle_at(g, e->x, e->y) : -1;
  if (e->button == 1 && (handle >= 0 || obj >= 0)) {
    if (handle < 0) sh_grid_select_object(g, obj);
    g->drag = handle >= 0 ? DRAG_OBJ_SIZE : DRAG_OBJ_MOVE;
    g->obj_handle = handle;
    g->obj_moved = FALSE;
    sh_grid_object_box(g, g->obj, g->obj_from);
    g->obj_px = obj_sx(g, e->x); g->obj_py = obj_sy(g, e->y);
    return TRUE;
  }
  if (e->button == 1 && on_fill_handle(g, e->x, e->y)) {
    g->drag = DRAG_FILL;
    g->fill.r1 = -1;
    return TRUE;
  }
  if (e->button == 1 || e->button == 3) sh_grid_select_object(g, e->button == 3 ? obj : -1);
  if (e->button == 3) {
    if (obj >= 0) ;
    else if (e->x > g->hx && e->y > g->hy) {
      int r = row_at(g, e->y), c = col_at(g, e->x);
      if (r < g->sel.r1 || r > g->sel.r2 || c < g->sel.c1 || c > g->sel.c2) sh_grid_select(g, r, c, FALSE);
    } else if (e->x > g->hx) {
      int c = col_at(g, e->x);
      if (!g->full_r || c < g->sel.c1 || c > g->sel.c2) select_span(g, 0, c, g->nrows - 1, c);
    } else if (e->y > g->hy) {
      int r = row_at(g, e->y);
      if (!g->full_c || r < g->sel.r1 || r > g->sel.r2) select_span(g, r, 0, r, g->ncols - 1);
    }
    g_signal_emit(g, signals[SIG_CONTEXT], 0, (GdkEvent *)e);
    return TRUE;
  }
  if (e->button != 1) return FALSE;
  gboolean is_col;
  int idx = resize_hit(g, e->x, e->y, &is_col);
  if (idx >= 0) {
    g->drag = is_col ? DRAG_COL_SIZE : DRAG_ROW_SIZE;
    g->drag_index = idx;
    g->drag_origin = is_col ? e->x : e->y;
    g->drag_orig_size = is_col ? colw(g, idx) : rowh(g, idx);
    g_signal_emit(g, signals[SIG_RESIZE_BEGIN], 0, is_col, idx);
    return TRUE;
  }
  if (e->x < g->hx && e->y < g->hy) {
    sh_grid_select_range(g, 0, 0, g->nrows - 1, g->ncols - 1);
    return TRUE;
  }
  if (e->y < g->hy) {
    int c = col_at(g, e->x);
    select_span(g, 0, shift ? g->ac : c, g->nrows - 1, c);
    g->drag = DRAG_COLS;
    return TRUE;
  }
  if (e->x < g->hx) {
    int r = row_at(g, e->y);
    select_span(g, shift ? g->ar : r, 0, r, g->ncols - 1);
    g->drag = DRAG_ROWS;
    return TRUE;
  }
  int r = row_at(g, e->y), c = col_at(g, e->x);
  GdkRectangle a, b;
  #define IN(q) (e->x >= (q).x && e->x < (q).x + (q).width && e->y >= (q).y && e->y < (q).y + (q).height)
  if (dropdown_rect(g, &b) && IN(b)) { g_signal_emit(g, signals[SIG_DROPDOWN], 0); return TRUE; }
  if (has_button(g, r, c) && sh_grid_cell_rect(g, r, c, &a)) {
    button_rect(g, &a, &b);
    if (IN(b)) { g_signal_emit(g, signals[SIG_FILTER], 0, r, c); return TRUE; }
  }
  g->press_x = e->x; g->press_y = e->y;
  sh_grid_select(g, r, c, shift);
  g->drag = DRAG_CELLS;
  return TRUE;
}

static void drag_to(ShGrid *g, double x, double y) {
  if (g->drag == DRAG_CELLS) {
    int r = row_at(g, MAX(y, g->hy + 1)), c = col_at(g, MAX(x, g->hx + 1));
    if (r != g->cr || c != g->cc) {
      g->cr = r; g->cc = c;
      normalise_sel(g);
      sh_grid_scroll_to(g, r, c);
      gtk_widget_queue_draw(GTK_WIDGET(g));
      emit_sel(g);
    }
  } else if (g->drag == DRAG_COLS) {
    int c = col_at(g, MAX(x, g->hx + 1));
    if (c != g->cc) select_span(g, 0, g->ac, g->nrows - 1, c);
  } else if (g->drag == DRAG_ROWS) {
    int r = row_at(g, MAX(y, g->hy + 1));
    if (r != g->cr) select_span(g, g->ar, 0, r, g->ncols - 1);
  } else if (g->drag == DRAG_FILL) {
    ShRange s = g->sel, f = {-1, -1, -1, -1};
    int r = row_at(g, MAX(y, g->hy + 1)), c = col_at(g, MAX(x, g->hx + 1));
    double up = row_y(g, s.r1) - y, down = y - (row_y(g, s.r2) + rowh(g, s.r2) * g->zoom);
    double left = col_x(g, s.c1) - x, right = x - (col_x(g, s.c2) + colw(g, s.c2) * g->zoom);
    double v = !g->full_r && (r < s.r1 || r > s.r2) ? MAX(up, down) : -1, h = !g->full_c && (c < s.c1 || c > s.c2) ? MAX(left, right) : -1;
    if (v >= 0 || h >= 0) {
      f = s;
      if (v >= h) { if (r < s.r1) { f.r1 = r; f.r2 = s.r1 - 1; } else { f.r1 = s.r2 + 1; f.r2 = r; } }
      else if (c < s.c1) { f.c1 = c; f.c2 = s.c1 - 1; } else { f.c1 = s.c2 + 1; f.c2 = c; }
      ensure_extent(g, g->full_r ? 0 : f.r2, g->full_c ? 0 : f.c2);
    }
    if (memcmp(&f, &g->fill, sizeof f)) { g->fill = f; gtk_widget_queue_draw(GTK_WIDGET(g)); }
  } else if (g->drag == DRAG_OBJ_MOVE || g->drag == DRAG_OBJ_SIZE) {
    drag_object(g, x, y, g->last_shift);
  }
}

static gboolean autoscroll_tick(gpointer data) {
  ShGrid *g = data;
  int W = seen_w(g), H = gtk_widget_get_allocated_height(GTK_WIDGET(g));
  double dx = 0, dy = 0;
  if (g->last_x > W) dx = g->last_x - W;
  else if (g->last_x < g->hx + frozen_w(g) && g->drag != DRAG_ROWS) dx = g->last_x - g->hx - frozen_w(g);
  if (g->last_y > H) dy = g->last_y - H;
  else if (g->last_y < g->hy + frozen_h(g) && g->drag != DRAG_COLS) dy = g->last_y - g->hy - frozen_h(g);
  if (!g->drag || (dx == 0 && dy == 0)) { g->autoscroll = 0; return G_SOURCE_REMOVE; }
  if (dx && g->hadj) gtk_adjustment_set_value(g->hadj, hval(g) + dx * 0.5);
  if (dy && g->vadj) gtk_adjustment_set_value(g->vadj, vval(g) + dy * 0.5);
  drag_to(g, CLAMP(g->last_x, g->hx + 1, W - 1), CLAMP(g->last_y, g->hy + 1, H - 1));
  return G_SOURCE_CONTINUE;
}

static gboolean grid_motion(GtkWidget *w, GdkEventMotion *e) {
  ShGrid *g = SH_GRID(w);
  if (!g->sheet) return FALSE;
  g->last_x = e->x; g->last_y = e->y;
  g->last_shift = (e->state & GDK_SHIFT_MASK) != 0;
  if (g->drag == DRAG_COL_SIZE || g->drag == DRAG_ROW_SIZE) {
    gboolean col = g->drag == DRAG_COL_SIZE;
    double d = ((col ? e->x : e->y) - g->drag_origin) / g->zoom;
    double size = MAX(col ? 8 : 6, g->drag_orig_size + d);
    if (col) sh_set_col_width(g->sheet, g->drag_index, size);
    else sh_set_row_height(g->sheet, g->drag_index, size, TRUE);
    recompute(g);
    update_adjustments(g);
    gtk_widget_queue_draw(w);
    return TRUE;
  }
  if (g->drag) {
    drag_to(g, e->x, e->y);
    int W = seen_w(g), H = gtk_widget_get_allocated_height(w);
    gboolean outside = e->x > W || e->y > H || e->x < g->hx + frozen_w(g) || e->y < g->hy + frozen_h(g);
    if (outside && !g->autoscroll) g->autoscroll = g_timeout_add(30, autoscroll_tick, g);
    return TRUE;
  }
  gboolean is_col;
  int idx = resize_hit(g, e->x, e->y, &is_col);
  const char *cur = idx >= 0 ? (is_col ? "col-resize" : "row-resize") : NULL;
  int r, c, handle;
  if (!cur && g->editable) {
    if ((handle = object_handle_at(g, e->x, e->y)) >= 0) cur = handle_cursor(handle);
    else if (object_at(g, e->x, e->y) >= 0) cur = "move";
    else if (on_fill_handle(g, e->x, e->y)) cur = "crosshair";
  }
  if (!cur && sh_grid_cell_at(g, e->x, e->y, &r, &c)) {
    GdkRectangle a, b;
    if (dropdown_rect(g, &b) && IN(b)) cur = "pointer";
    else if (has_button(g, r, c) && sh_grid_cell_rect(g, r, c, &a)) { button_rect(g, &a, &b); if (IN(b)) cur = "pointer"; }
    if (!cur && (!g->editable || (e->state & GDK_CONTROL_MASK)) && is_link(g, r, c)) cur = "pointer";
  }
  set_cursor_name(g, cur);
  return FALSE;
}

static gboolean grid_release(GtkWidget *w, GdkEventButton *e) {
  ShGrid *g = SH_GRID(w);
  if (g->drag == DRAG_COL_SIZE || g->drag == DRAG_ROW_SIZE)
    g_signal_emit(g, signals[SIG_RESIZE_END], 0, g->drag == DRAG_COL_SIZE, g->drag_index);
  int was = g->drag;
  gboolean click = g->drag == DRAG_CELLS && fabs(e->x - g->press_x) < 4 && fabs(e->y - g->press_y) < 4;
  g->drag = DRAG_NONE;
  int r, c;
  if (was == DRAG_FILL) {
    gtk_widget_queue_draw(w);
    if (g->fill.r1 >= 0) { ShRange f = g->fill; g_signal_emit(g, signals[SIG_FILL], 0, &f, (e->state & GDK_CONTROL_MASK) != 0); }
  } else if ((was == DRAG_OBJ_MOVE || was == DRAG_OBJ_SIZE) && g->obj_moved) {
    g->obj_moved = FALSE;
    if (selected(g)) g_signal_emit(g, signals[SIG_OBJECT], 0, g->obj, g->obj_box);
  }
  if (click && e->button == 1 && !(e->state & GDK_SHIFT_MASK) && (!g->editable || (e->state & GDK_CONTROL_MASK)) &&
      sh_grid_cell_at(g, e->x, e->y, &r, &c) && is_link(g, r, c))
    g_signal_emit(g, signals[SIG_LINK], 0, g->ar, g->ac);
  if (g->autoscroll) { g_source_remove(g->autoscroll); g->autoscroll = 0; }
  return TRUE;
}

static gboolean grid_scroll(GtkWidget *w, GdkEventScroll *e) {
  ShGrid *g = SH_GRID(w);
  if (e->state & GDK_CONTROL_MASK) {
    double dy = 0;
    if (e->direction == GDK_SCROLL_UP) dy = -1;
    else if (e->direction == GDK_SCROLL_DOWN) dy = 1;
    else if (e->direction == GDK_SCROLL_SMOOTH) dy = e->delta_y;
    if (dy != 0) sh_grid_set_zoom(g, g->zoom * pow(1.1, -dy));
    return TRUE;
  }
  return FALSE;
}

static void grid_set_property(GObject *o, guint id, const GValue *v, GParamSpec *ps) {
  ShGrid *g = SH_GRID(o);
  switch (id) {
  case PROP_HADJ: set_adj(g, &g->hadj, g_value_get_object(v)); break;
  case PROP_VADJ: set_adj(g, &g->vadj, g_value_get_object(v)); break;
  case PROP_HPOL: g->hpol = g_value_get_enum(v); break;
  case PROP_VPOL: g->vpol = g_value_get_enum(v); break;
  default: G_OBJECT_WARN_INVALID_PROPERTY_ID(o, id, ps);
  }
}

static void grid_get_property(GObject *o, guint id, GValue *v, GParamSpec *ps) {
  ShGrid *g = SH_GRID(o);
  switch (id) {
  case PROP_HADJ: g_value_set_object(v, g->hadj); break;
  case PROP_VADJ: g_value_set_object(v, g->vadj); break;
  case PROP_HPOL: g_value_set_enum(v, g->hpol); break;
  case PROP_VPOL: g_value_set_enum(v, g->vpol); break;
  default: G_OBJECT_WARN_INVALID_PROPERTY_ID(o, id, ps);
  }
}

static void grid_dispose(GObject *o) {
  ShGrid *g = SH_GRID(o);
  if (g->autoscroll) { g_source_remove(g->autoscroll); g->autoscroll = 0; }
  if (g->fit) { g_source_remove(g->fit); g->fit = 0; }
  if (g->hadj) { g_signal_handlers_disconnect_by_data(g->hadj, g); g_clear_object(&g->hadj); }
  if (g->vadj) { g_signal_handlers_disconnect_by_data(g->vadj, g); g_clear_object(&g->vadj); }
  g_clear_object(&g->layout);
  G_OBJECT_CLASS(sh_grid_parent_class)->dispose(o);
}

static void grid_finalize(GObject *o) {
  ShGrid *g = SH_GRID(o);
  sh_cond_eval_free(g->cond);
  sh_objects_free(g->objs);
  od_ai_mark_free(g->mark);
  if (g->marks) g_array_free(g->marks, TRUE);
  g_free(g->rowpos);
  g_free(g->colpos);
  g_hash_table_destroy(g->fonts);
  pango_font_description_free(g->hdr_font);
  G_OBJECT_CLASS(sh_grid_parent_class)->finalize(o);
}

static void sh_grid_class_init(ShGridClass *k) {
  GObjectClass *oc = G_OBJECT_CLASS(k);
  GtkWidgetClass *wc = GTK_WIDGET_CLASS(k);
  oc->set_property = grid_set_property;
  oc->get_property = grid_get_property;
  oc->dispose = grid_dispose;
  oc->finalize = grid_finalize;
  wc->realize = grid_realize;
  wc->unrealize = grid_unrealize;
  wc->size_allocate = grid_size_allocate;
  wc->get_preferred_width = grid_pref_w;
  wc->get_preferred_height = grid_pref_h;
  wc->draw = grid_draw;
  wc->button_press_event = grid_press;
  wc->button_release_event = grid_release;
  wc->motion_notify_event = grid_motion;
  wc->scroll_event = grid_scroll;
  g_object_class_override_property(oc, PROP_HADJ, "hadjustment");
  g_object_class_override_property(oc, PROP_VADJ, "vadjustment");
  g_object_class_override_property(oc, PROP_HPOL, "hscroll-policy");
  g_object_class_override_property(oc, PROP_VPOL, "vscroll-policy");
  GType t = G_TYPE_FROM_CLASS(k);
  signals[SIG_SELECTION] = g_signal_new("selection-changed", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SIG_ACTIVATE] = g_signal_new("cell-activated", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SIG_ZOOM] = g_signal_new("zoom-changed", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SIG_RESIZE_BEGIN] = g_signal_new("resize-begin", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_BOOLEAN, G_TYPE_INT);
  signals[SIG_RESIZE_END] = g_signal_new("resize-end", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_BOOLEAN, G_TYPE_INT);
  signals[SIG_CONTEXT] = g_signal_new("context-menu", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, GDK_TYPE_EVENT);
  signals[SIG_FILTER] = g_signal_new("filter-clicked", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_INT);
  signals[SIG_DROPDOWN] = g_signal_new("dropdown-clicked", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[SIG_FILL] = g_signal_new("fill", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_POINTER, G_TYPE_BOOLEAN);
  signals[SIG_OBJECT] = g_signal_new("object-placed", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_POINTER);
  signals[SIG_LINK] = g_signal_new("link-clicked", t, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_INT, G_TYPE_INT);
}

GtkWidget *sh_grid_new(ShBook *book) {
  ShGrid *g = g_object_new(SH_TYPE_GRID, NULL);
  g->book = book;
  g->objs = sh_objects_new(book);
  sh_xlsx_theme(book, g->theme, NULL, NULL);
  return GTK_WIDGET(g);
}

ShGrid *sh_grid_new_print(ShBook *book, ShSheet *sheet) {
  ShGrid *g = SH_GRID(g_object_ref_sink(sh_grid_new(book)));
  g->print = TRUE;
  PangoContext *pc = pango_font_map_create_context(pango_cairo_font_map_get_default());
  cairo_font_options_t *fo = cairo_font_options_create();
  cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
  cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
  pango_cairo_context_set_font_options(pc, fo);
  pango_context_set_round_glyph_positions(pc, FALSE);
  cairo_font_options_destroy(fo);
  g->layout = pango_layout_new(pc);
  g_object_unref(pc);
  sh_objects_for_print(g->objs);
  g->sheet = sheet;
  reload(g);
  recompute(g);
  return g;
}

const double *sh_grid_print_pos(ShGrid *g, gboolean rows, int *n) {
  if (n) *n = rows ? g->nrows : g->ncols;
  return rows ? g->rowpos : g->colpos;
}

void sh_grid_print(ShGrid *g, cairo_t *cr, ShRange r, double y0, double y1, double x0, double x1, gboolean lines, gboolean objects) {
  ShSheet *sh = g->sheet;
  Pane p = {r.r1, r.r2, r.c1, r.c2, x0, y0, x1 - x0, y1 - y0};
  GPtrArray *merges = g_ptr_array_new();
  for (guint k = 0; k < sh->merges->len; k++) {
    ShRange *m = &g_array_index(sh->merges, ShRange, k);
    if (m->r2 >= p.r0 && m->r1 <= p.r1 && m->c2 >= p.c0 && m->c1 <= p.c1) g_ptr_array_add(merges, m);
  }
  g->print_grid = lines;
  g->print_objects = objects;
  draw_pane(g, cr, &p, merges);
  g_ptr_array_free(merges, TRUE);
}

double sh_grid_print_spill(ShGrid *g, int r, const ShCell *cell) {
  const ShStyle *st = sh_book_get_style(g->book, cell->style);
  if (cell->type != SH_STR || st->wrap || st->rotation || (st->halign != SH_HA_GENERAL && st->halign != SH_HA_LEFT) || sh_merge_at(g->sheet, r, cell->col)) return 0;
  pango_layout_set_font_description(g->layout, font_for(g, st, 1));
  set_attrs(g, g->layout, st, cell, cell->v.str, 1);
  pango_layout_set_width(g->layout, -1);
  pango_layout_set_text(g->layout, cell->v.str, shown(cell->v.str, FALSE));
  int w;
  pango_layout_get_pixel_size(g->layout, &w, NULL);
  return g->colpos[cell->col] + PAD + st->indent * 9 + w;
}

void sh_grid_cells_area(ShGrid *g, GdkRectangle *a) {
  int x = ceil(g->hx) + 1, y = ceil(g->hy) + 1;
  *a = (GdkRectangle){x, y, MAX(1, gtk_widget_get_allocated_width(GTK_WIDGET(g)) - x), MAX(1, gtk_widget_get_allocated_height(GTK_WIDGET(g)) - y)};
}
