#include "slides.h"
#include "handout.h"
#include "i18n.h"
#include <gio/gio.h>
#include <math.h>
#include <string.h>

enum { P_SLIDES, P_NOTES, P_TWO, P_THREE, P_SIX };

#define FINE 3.0
#define NOTE_PT 11.0
#define GAP 14.0

typedef struct { int n; SlSlide *s; } Item;
typedef struct { int item; PangoLayout *notes; int from, to; gboolean first; } Page;

typedef struct {
  GArray *items;
  GArray *pages;
  int per;
  double x, y, w, h;
} Job;

static Job *job_of(OdPrintJob *j) { return j->priv; }

const char *const *sl_print_choices(OdDoc *doc, int *first) {
  static const char *names[6];
  names[P_SLIDES] = _("Слайды");
  names[P_NOTES] = _("Слайды с заметками");
  names[P_TWO] = _("Раздатка: по 2 слайда");
  names[P_THREE] = _("Раздатка: по 3 с линейками");
  names[P_SIX] = _("Раздатка: по 6 слайдов");
  if (first) *first = P_SLIDES;
  return names;
}

static PangoLayout *new_layout(const char *text, double pt, double width) {
  static PangoContext *ctx;
  if (!ctx) {
    PangoFontMap *map = pango_cairo_font_map_new();
    pango_cairo_font_map_set_resolution(PANGO_CAIRO_FONT_MAP(map), 72);
    ctx = pango_font_map_create_context(map);
    cairo_font_options_t *fo = cairo_font_options_create();
    cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
    cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
    pango_cairo_context_set_font_options(ctx, fo);
    cairo_font_options_destroy(fo);
    pango_context_set_round_glyph_positions(ctx, FALSE);
    g_object_unref(map);
  }
  PangoLayout *l = pango_layout_new(ctx);
  PangoFontDescription *fd = pango_font_description_from_string("sans");
  pango_font_description_set_size(fd, (int)(pt * PANGO_SCALE));
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  if (width > 0) pango_layout_set_width(l, (int)(width * PANGO_SCALE));
  pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_text(l, text, -1);
  return l;
}

static void note_slide(const SlPres *p, const Job *j, double *w, double *h) {
  double k = MIN(j->w / p->width, j->h * .46 / p->height);
  *w = p->width * k;
  *h = p->height * k;
}

static void page_clear(gpointer p) { g_clear_object(&((Page *)p)->notes); }
static void item_clear(gpointer p) { sl_slide_unref(((Item *)p)->s); }

static void note_pages(const SlPres *p, Job *j) {
  double sw, sh;
  note_slide(p, j, &sw, &sh);
  for (guint i = 0; i < j->items->len; i++) {
    const Item *it = &g_array_index(j->items, Item, i);
    char *t = g_strdup(it->s->notes ? it->s->notes : "");
    for (char *c = t; *c; c++) if (*c == '\v') *c = '\n';
    g_strchomp(t);
    PangoLayout *l = new_layout(t, NOTE_PT, j->w);
    g_free(t);
    pango_layout_set_spacing(l, (int)(2.5 * PANGO_SCALE));
    int line = 0, n = pango_layout_get_line_count(l);
    gboolean first = TRUE;
    do {
      double room = j->h - (first ? sh + 3 * GAP : 0) - 2 * GAP, used = 0;
      Page pg = {(int)i, g_object_ref(l), line, line, first};
      PangoLayoutIter *li = pango_layout_get_iter(l);
      for (int k = 0; k < line; k++) pango_layout_iter_next_line(li);
      while (pg.to < n) {
        int y0, y1;
        pango_layout_iter_get_line_yrange(li, &y0, &y1);
        used += (y1 - y0) / (double)PANGO_SCALE;
        if (used > room && (pg.to > line || first)) break;
        pg.to++;
        if (!pango_layout_iter_next_line(li)) break;
      }
      pango_layout_iter_free(li);
      g_array_append_val(j->pages, pg);
      line = pg.to;
      first = FALSE;
    } while (line < n);
    g_object_unref(l);
  }
}

int sl_print_begin(OdDoc *doc, OdPrintJob *pj, GError **error) {
  Sl *sl = sl_of(doc);
  sl_editor_commit_text(sl);
  Job *j = g_new0(Job, 1);
  j->items = g_array_new(FALSE, FALSE, sizeof(Item));
  g_array_set_clear_func(j->items, item_clear);
  int at = 0;
  for (guint i = 0; i < sl->pres->slides->len; i++) {
    SlSlide *s = sl->pres->slides->pdata[i];
    Item it = {(int)i, s};
    if ((int)i <= sl->cur && (!s->skip || !j->items->len)) at = j->items->len;
    if (s->skip) continue;
    sl_slide_ref(s);
    g_array_append_val(j->items, it);
  }
  if (!j->items->len) {
    g_array_unref(j->items);
    g_free(j);
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Все слайды скрыты, печатать нечего"));
    return 0;
  }
  pj->priv = j;
  double m = CLAMP(pj->margin, 0, MIN(pj->paper_w, pj->paper_h) / 3);
  j->x = j->y = m;
  j->w = MAX(pj->paper_w - 2 * m, 36);
  j->h = MAX(pj->paper_h - 2 * m, 36);
  j->per = pj->choice == P_TWO ? 2 : pj->choice == P_THREE ? 3 : pj->choice == P_SIX ? 6 : 1;
  if (pj->choice == P_NOTES) {
    j->pages = g_array_new(FALSE, FALSE, sizeof(Page));
    g_array_set_clear_func(j->pages, page_clear);
    note_pages(sl->pres, j);
    for (guint i = 0; i < j->pages->len && !pj->current; i++) if (g_array_index(j->pages, Page, i).item == at) pj->current = i + 1;
    return (int)j->pages->len;
  }
  pj->current = at / j->per + 1;
  return (int)((j->items->len + j->per - 1) / j->per);
}

void sl_print_size(OdDoc *doc, OdPrintJob *pj, int page, double *w, double *h) {
  gboolean own = pj->choice == P_SLIDES;
  const SlPres *p = sl_of(doc)->pres;
  *w = own ? p->width : pj->paper_w;
  *h = own ? p->height : pj->paper_h;
}

static void slide_at(cairo_t *cr, SlPres *p, const Item *it, double x, double y, double w, gboolean frame) {
  double k = w / p->width;
  SlRenderOpts o = {.slide_number = it->n + 1};
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, 1 / FINE, 1 / FINE);
  sl_render_slide(cr, p, it->s, k * FINE, &o);
  cairo_restore(cr);
  if (!frame) return;
  cairo_rectangle(cr, x, y, w, p->height * k);
  cairo_set_source_rgb(cr, .72, .72, .72);
  cairo_set_line_width(cr, .5);
  cairo_stroke(cr);
}

static void number(cairo_t *cr, int n, double cx, double y) {
  char b[16];
  g_snprintf(b, sizeof b, "%d", n);
  PangoLayout *l = new_layout(b, 8, 0);
  PangoRectangle r;
  pango_layout_get_extents(l, NULL, &r);
  cairo_set_source_rgb(cr, .5, .5, .5);
  cairo_move_to(cr, cx - r.width / 2.0 / PANGO_SCALE, y);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

static void notes_page(cairo_t *cr, SlPres *p, const Job *j, int page) {
  const Page *pg = &g_array_index(j->pages, Page, page);
  const Item *it = &g_array_index(j->items, Item, pg->item);
  double y = j->y;
  if (pg->first) {
    double w, h;
    note_slide(p, j, &w, &h);
    slide_at(cr, p, it, j->x + (j->w - w) / 2, y, w, TRUE);
    y += h + 2 * GAP;
  }
  PangoLayoutIter *li = pango_layout_get_iter(pg->notes);
  for (int k = 0; k < pg->from; k++) pango_layout_iter_next_line(li);
  cairo_set_source_rgb(cr, .1, .1, .1);
  int top = 0;
  for (int k = pg->from; k < pg->to; k++) {
    int y0;
    PangoRectangle r;
    pango_layout_iter_get_line_yrange(li, &y0, NULL);
    pango_layout_iter_get_line_extents(li, NULL, &r);
    if (k == pg->from) top = y0;
    cairo_move_to(cr, j->x + r.x / (double)PANGO_SCALE, y + (pango_layout_iter_get_baseline(li) - top) / (double)PANGO_SCALE);
    pango_cairo_show_layout_line(cr, pango_layout_iter_get_line_readonly(li));
    if (!pango_layout_iter_next_line(li)) break;
  }
  pango_layout_iter_free(li);
  number(cr, it->n + 1, j->x + j->w / 2, j->y + j->h - 11);
}

static void ruled(cairo_t *cr, double x, double y, double w, double h) {
  cairo_set_source_rgb(cr, .74, .74, .74);
  cairo_set_line_width(cr, .5);
  for (double q = y + 20; q <= y + h + .1; q += 20) {
    cairo_move_to(cr, x, q);
    cairo_line_to(cr, x + w, q);
  }
  cairo_stroke(cr);
}

static void handout_page(cairo_t *cr, SlPres *p, const Job *j, int page) {
  const double cap = 14;
  gboolean lines = j->per == 3;
  int cols = 1, rows = j->per;
  double best = 0, a = p->height / p->width;
  for (int c = 1; c <= j->per; c++) {
    if (j->per % c) continue;
    int r = j->per / c;
    double cw = (j->w - (c - 1) * GAP * 1.5) / c, ch = (j->h - (r - 1) * GAP * 1.5) / r;
    if (lines) { if (c == 1) cw = (cw - GAP * 1.5) * .54; else ch = ch * .5; }
    double w = MIN(cw, (ch - cap) / a);
    if (w > best * 1.02) { best = w; cols = c; rows = r; }
  }
  double cw = (j->w - (cols - 1) * GAP * 1.5) / cols, ch = (j->h - (rows - 1) * GAP * 1.5) / rows, w = best, h = w * a;
  for (int i = 0; i < j->per; i++) {
    guint at = page * j->per + i;
    if (at >= j->items->len) break;
    const Item *it = &g_array_index(j->items, Item, at);
    double x = j->x + (i % cols) * (cw + GAP * 1.5), y = j->y + (i / cols) * (ch + GAP * 1.5), sx = x, sy = y;
    if (!lines) { sx += (cw - w) / 2; sy += (ch - cap - h) / 2; }
    else if (cols == 1) sy += (ch - cap - h) / 2;
    else sx += (cw - w) / 2;
    slide_at(cr, p, it, sx, sy, w, TRUE);
    number(cr, it->n + 1, sx + w / 2, sy + h + 3);
    if (lines && cols == 1) ruled(cr, sx + w + GAP * 1.5, sy - 4, cw - w - GAP * 1.5, h + 4);
    else if (lines) ruled(cr, x, sy + h + cap, cw, y + ch - sy - h - cap);
  }
}

void sl_print_page(OdDoc *doc, OdPrintJob *pj, int page, cairo_t *cr) {
  SlPres *p = sl_of(doc)->pres;
  const Job *j = job_of(pj);
  if (pj->choice == P_NOTES) notes_page(cr, p, j, page);
  else if (j->per > 1) handout_page(cr, p, j, page);
  else slide_at(cr, p, &g_array_index(j->items, Item, page), 0, 0, p->width, FALSE);
}

void sl_print_end(OdDoc *doc, OdPrintJob *pj) {
  Job *j = job_of(pj);
  if (!j) return;
  if (j->pages) g_array_unref(j->pages);
  g_array_unref(j->items);
  g_free(j);
  pj->priv = NULL;
}
