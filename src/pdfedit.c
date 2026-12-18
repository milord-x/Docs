#include "i18n.h"
#include "pageview.h"
#include "slides/pdf-edit.h"
#include "pdf-out.h"
#include "pdf-pages.h"
#include "pdf-sign.h"
#include "settings.h"
#include "shell.h"
#include "theme.h"
#include "ui.h"
#include <glib/gstdio.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef enum { T_SELECT, T_MARKER, T_PEN, T_TEXT, T_NOTE, T_ERASER, T_COUNT } Tool;
typedef enum { MS_HIGHLIGHT, MS_UNDERLINE, MS_STRIKE, MS_COUNT } MarkStyle;
typedef struct { PRect r; char *text; } Tip;

struct PdfEdit {
  PageView *pv;
  PSrc *src;
  MuSrc *mu;
  GtkWidget *bar, *tools[T_COUNT], *color, *width, *undo, *redo, *mstyle;
  Tool tool;
  GdkRGBA colors[T_COUNT];
  MarkStyle mark_style;
  GdkRGBA mark_colors[MS_COUNT];
  GArray *tips;
  int tips_page;
  int tip_page;
  PRect tip;
  char *tip_text;
  int pen_width;
  gboolean active, dragging, setting_tool;
  int page;
  GArray *stroke;
  double ax, ay, bx, by;
  PRect hover;
  GtkWidget *entry, *size;
  GtkCssProvider *entry_css;
  double text_size;
  int entry_page, entry_annot;
  double entry_x, entry_y;
  int hover_page;
  GdkPixbuf *ghost;
  double gx, gy, gw, gh;
  int gpage;
  int st_page, st_num;
  PRect st, st0;
  int st_drag;
  cairo_surface_t *st_look;
  PdfObjects *objs;
  GtkWidget *drop_on;
};

static const char *tool_icons[T_COUNT] = {"cursor-text", "highlight", "writing", "letter-t", "note", "eraser"};
static const char *tool_labels[T_COUNT] = {N_("Править"), N_("Маркер"), N_("Перо"), N_("Текст"), N_("Заметка"), N_("Ластик")};

static void sync_history(PdfEdit *e) {
  int u = 0, r = 0;
  fz_var(u); fz_var(r);
  g_mutex_lock(&e->src->lock);
  fz_try(e->mu->ctx) {
    u = pdf_can_undo(e->mu->ctx, e->mu->pdf);
    r = pdf_can_redo(e->mu->ctx, e->mu->pdf);
  }
  fz_catch(e->mu->ctx) {}
  g_mutex_unlock(&e->src->lock);
  gtk_widget_set_sensitive(e->undo, u);
  gtk_widget_set_sensitive(e->redo, r);
}

static void changed(PdfEdit *e, int page) {
  e->tips_page = e->tip_page = -1;
  pdfobj_doc_changed(e->objs);
  if (page >= 0) pv_invalidate_page(e->pv, page);
  od_doc_set_modified(pv_doc(e->pv), TRUE);
  sync_history(e);
}

static fz_point page_origin(PdfEdit *e, pdf_page *page) {
  fz_rect b = pdf_bound_page(e->mu->ctx, page, FZ_CROP_BOX);
  return (fz_point){b.x0, b.y0};
}

static void color3(const GdkRGBA *c, float out[3]) {
  out[0] = c->red; out[1] = c->green; out[2] = c->blue;
}

void pdfedit_changed(PdfEdit *e, int page, gboolean pages) {
  if (!pages) { changed(e, page); return; }
  OdDoc *doc = pv_doc(e->pv);
  int at = doc->ops->get_page(doc);
  g_mutex_lock(&e->src->lock);
  mu_refresh_pages(e->src);
  g_mutex_unlock(&e->src->lock);
  pv_reload(e->pv);
  doc->ops->goto_page(doc, MIN(at, e->src->n - 1));
  changed(e, -1);
}

static void stamp_drop(PdfEdit *e) {
  if (e->st_num) pv_redraw(e->pv);
  e->st_num = e->st_drag = 0;
  g_clear_pointer(&e->st_look, cairo_surface_destroy);
}

static void add_highlight(PdfEdit *e, int page, PRect *rects, int n) {
  if (n <= 0) return;
  fz_context *ctx = e->mu->ctx;
  g_mutex_lock(&e->src->lock);
  pdf_page *pp = NULL;
  pdf_annot *a = NULL;
  fz_var(pp); fz_var(a);
  fz_try(ctx) {
    pdf_begin_operation(ctx, e->mu->pdf, _("Маркер"));
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp);
    a = pdf_create_annot(ctx, pp, e->mark_style == MS_UNDERLINE ? PDF_ANNOT_UNDERLINE : e->mark_style == MS_STRIKE ? PDF_ANNOT_STRIKE_OUT : PDF_ANNOT_HIGHLIGHT);
    float c[3];
    color3(&e->colors[T_MARKER], c);
    pdf_set_annot_color(ctx, a, 3, c);
    for (int i = 0; i < n; i++) {
      fz_rect r = {rects[i].x0 + o.x, rects[i].y0 + o.y, rects[i].x1 + o.x, rects[i].y1 + o.y};
      pdf_add_annot_quad_point(ctx, a, fz_quad_from_rect(r));
    }
    pdf_update_annot(ctx, a);
    pdf_end_operation(ctx, e->mu->pdf);
  }
  fz_always(ctx) {
    pdf_drop_annot(ctx, a);
    fz_drop_page(ctx, (fz_page *)pp);
  }
  fz_catch(ctx) pdf_abandon_operation(ctx, e->mu->pdf);
  mu_invalidate(e->src, page);
  g_mutex_unlock(&e->src->lock);
  changed(e, page);
}

static void add_ink(PdfEdit *e, int page, GArray *pts) {
  if (pts->len < 2) return;
  fz_context *ctx = e->mu->ctx;
  g_mutex_lock(&e->src->lock);
  pdf_page *pp = NULL;
  pdf_annot *a = NULL;
  fz_var(pp); fz_var(a);
  fz_try(ctx) {
    pdf_begin_operation(ctx, e->mu->pdf, _("Перо"));
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp);
    a = pdf_create_annot(ctx, pp, PDF_ANNOT_INK);
    float c[3];
    color3(&e->colors[T_PEN], c);
    pdf_set_annot_color(ctx, a, 3, c);
    pdf_set_annot_border_width(ctx, a, e->pen_width);
    fz_point *p = g_new(fz_point, pts->len);
    for (guint i = 0; i < pts->len; i++) {
      fz_point q = g_array_index(pts, fz_point, i);
      p[i] = (fz_point){q.x + o.x, q.y + o.y};
    }
    pdf_add_annot_ink_list(ctx, a, pts->len, p);
    g_free(p);
    pdf_update_annot(ctx, a);
    pdf_end_operation(ctx, e->mu->pdf);
  }
  fz_always(ctx) {
    pdf_drop_annot(ctx, a);
    fz_drop_page(ctx, (fz_page *)pp);
  }
  fz_catch(ctx) pdf_abandon_operation(ctx, e->mu->pdf);
  g_mutex_unlock(&e->src->lock);
  changed(e, page);
}

static pdf_annot *nth_annot(fz_context *ctx, pdf_page *pp, int n) {
  pdf_annot *a = pdf_first_annot(ctx, pp);
  while (a && n-- > 0) a = pdf_next_annot(ctx, a);
  return a;
}

static void put_text(PdfEdit *e, int page, double x, double y, const char *text, int index, int width_px, int height_px) {
  fz_context *ctx = e->mu->ctx;
  double size = e->text_size, s = pv_scale(e->pv);
  g_mutex_lock(&e->src->lock);
  pdf_page *pp = NULL;
  pdf_annot *a = NULL;
  fz_var(pp); fz_var(a);
  fz_try(ctx) {
    pdf_begin_operation(ctx, e->mu->pdf, _("Текст"));
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp);
    if (index >= 0) a = pdf_keep_annot(ctx, nth_annot(ctx, pp, index));
    if (!*text) {
      if (a) pdf_delete_annot(ctx, pp, a);
    } else {
      if (!a) a = pdf_create_annot(ctx, pp, PDF_ANNOT_FREE_TEXT);
      fz_rect r = {x + o.x, y + o.y, x + o.x + width_px / s * 1.12 + size, y + o.y + height_px / s + size * .5};
      pdf_set_annot_rect(ctx, a, r);
      pdf_set_annot_contents(ctx, a, text);
      float c[3];
      color3(&e->colors[T_TEXT], c);
      pdf_set_annot_default_appearance(ctx, a, "Helv", size, 3, c);
      pdf_set_annot_border_width(ctx, a, 0);
      pdf_update_annot(ctx, a);
    }
    pdf_end_operation(ctx, e->mu->pdf);
  }
  fz_always(ctx) {
    pdf_drop_annot(ctx, a);
    fz_drop_page(ctx, (fz_page *)pp);
  }
  fz_catch(ctx) pdf_abandon_operation(ctx, e->mu->pdf);
  mu_invalidate(e->src, page);
  g_mutex_unlock(&e->src->lock);
  changed(e, page);
}

static void entry_style(PdfEdit *e) {
  if (!e->entry) return;
  GdkRGBA *c = &e->colors[T_TEXT];
  char size[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(size, sizeof size, "%.2f", MAX(4, e->text_size * pv_scale(e->pv)));
  char *css = g_strdup_printf("textview, textview text { font-family: Arimo, \"Liberation Sans\", sans-serif; font-weight: 400;"
                              " font-size: %spx; background: rgba(255,255,255,.93); color: rgb(%d,%d,%d);"
                              " caret-color: #007aff; } textview { border: 1px solid #007aff; border-radius: 3px; padding: 1px; }",
                              size, (int)(c->red * 255), (int)(c->green * 255), (int)(c->blue * 255));
  gtk_css_provider_load_from_data(e->entry_css, css, -1, NULL);
  g_free(css);
}

static void entry_close(PdfEdit *e, gboolean keep) {
  pdfobj_commit(e->objs);
  if (!e->entry) return;
  GtkWidget *w = e->entry;
  e->entry = NULL;
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
  GtkTextIter i, j;
  gtk_text_buffer_get_bounds(b, &i, &j);
  char *text = gtk_text_buffer_get_text(b, &i, &j, FALSE);
  const char *before = g_object_get_data(G_OBJECT(b), "od-before");
  int wd = gtk_widget_get_allocated_width(w), ht = gtk_widget_get_allocated_height(w);
  g_strchomp(text);
  gboolean restyled = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-restyled"));
  if (keep && (restyled || g_strcmp0(text, before ? before : "")))
    put_text(e, e->entry_page, e->entry_x, e->entry_y, text, e->entry_annot, wd, ht);
  g_free(text);
  gtk_widget_destroy(w);
  gtk_widget_grab_focus(pv_canvas(e->pv));
}

static gboolean entry_key(GtkWidget *w, GdkEventKey *ev, PdfEdit *e) {
  if (ev->keyval == GDK_KEY_Escape ||
      ((ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter) && (ev->state & GDK_CONTROL_MASK))) {
    entry_close(e, TRUE);
    return TRUE;
  }
  return FALSE;
}

static void entry_changed(GtkTextBuffer *b, PdfEdit *e) { od_doc_set_modified(pv_doc(e->pv), TRUE); }

static void entry_open(PdfEdit *e, int page, double x, double y) {
  fz_context *ctx = e->mu->ctx;
  char *old = NULL;
  int index = -1;
  if (e->text_size <= 0) {
    e->text_size = CLAMP(round(MIN(e->src->w[page], e->src->h[page]) / 50.0), 8, 72);
    od_stepper_set_value(e->size, e->text_size);
  }
  y -= e->text_size * .6;
  g_mutex_lock(&e->src->lock);
  pdf_page *pp = NULL;
  fz_var(pp); fz_var(old); fz_var(index);
  fz_try(ctx) {
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp);
    int n = 0;
    for (pdf_annot *a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a), n++) {
      if (pdf_annot_type(ctx, a) != PDF_ANNOT_FREE_TEXT) continue;
      fz_rect r = pdf_annot_rect(ctx, a);
      fz_point pt = {x + o.x, y + e->text_size * .6 + o.y};
      if (!fz_is_point_inside_rect(pt, r)) continue;
      const char *font;
      float size, c[4];
      int nc;
      pdf_annot_default_appearance(ctx, a, &font, &size, &nc, c);
      if (size > 0) e->text_size = size;
      if (nc == 3) e->colors[T_TEXT] = (GdkRGBA){c[0], c[1], c[2], 1};
      g_free(old);
      old = g_strdup(pdf_annot_contents(ctx, a));
      index = n;
      x = r.x0 - o.x;
      y = r.y0 - o.y;
    }
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) {}
  g_mutex_unlock(&e->src->lock);
  od_stepper_set_value(e->size, e->text_size);
  od_color_button_set(e->color, &e->colors[T_TEXT]);

  e->entry_page = page;
  e->entry_annot = index;
  e->entry_x = x;
  e->entry_y = y;
  GtkWidget *w = e->entry = gtk_text_view_new();
  g_object_set_data(G_OBJECT(w), "od-text-input", w);
  e->entry_css = gtk_css_provider_new();
  gtk_style_context_add_provider(gtk_widget_get_style_context(w), GTK_STYLE_PROVIDER(e->entry_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 5);
  g_object_set_data_full(G_OBJECT(w), "od-css", e->entry_css, g_object_unref);
  entry_style(e);
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
  if (old) {
    gtk_text_buffer_set_text(b, old, -1);
    g_object_set_data_full(G_OBJECT(b), "od-before", old, g_free);
  }
  g_signal_connect(b, "changed", G_CALLBACK(entry_changed), e);
  gtk_widget_set_size_request(w, 60, -1);
  g_signal_connect(w, "key-press-event", G_CALLBACK(entry_key), e);
  double cx, cy;
  pv_to_canvas(e->pv, page, x, y, &cx, &cy);
  gtk_layout_put(GTK_LAYOUT(pv_canvas(e->pv)), w, (int)cx, (int)cy);
  gtk_widget_show(w);
  gtk_widget_grab_focus(w);
}

static void size_picked(GtkWidget *st, double v, gpointer data) {
  PdfEdit *e = data;
  e->text_size = v;
  if (e->entry) {
    g_object_set_data(G_OBJECT(gtk_text_view_get_buffer(GTK_TEXT_VIEW(e->entry))), "od-restyled", GINT_TO_POINTER(1));
    entry_style(e);
    gtk_widget_grab_focus(e->entry);
  }
}

static gboolean annot_at(PdfEdit *e, int page, double x, double y, gboolean remove, PRect *rect) {
  fz_context *ctx = e->mu->ctx;
  gboolean found = FALSE;
  g_mutex_lock(&e->src->lock);
  pdf_page *pp = NULL;
  fz_var(pp); fz_var(found);
  fz_try(ctx) {
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp);
    fz_point pt = {x + o.x, y + o.y};
    pdf_annot *hit = NULL;
    for (pdf_annot *a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a)) {
      enum pdf_annot_type t = pdf_annot_type(ctx, a);
      if (t == PDF_ANNOT_POPUP || t == PDF_ANNOT_LINK || t == PDF_ANNOT_WIDGET) continue;
      fz_rect b = pdf_bound_annot(ctx, a);
      if (fz_is_point_inside_rect(pt, fz_expand_rect(b, 2))) hit = a;
    }
    if (hit) {
      found = TRUE;
      fz_rect b = pdf_bound_annot(ctx, hit);
      if (rect) *rect = (PRect){b.x0 - o.x, b.y0 - o.y, b.x1 - o.x, b.y1 - o.y};
      if (remove) {
        pdf_begin_operation(ctx, e->mu->pdf, _("Удалить"));
        pdf_delete_annot(ctx, pp, hit);
        pdf_end_operation(ctx, e->mu->pdf);
      }
    }
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) found = FALSE;
  if (remove && found) mu_invalidate(e->src, page);
  g_mutex_unlock(&e->src->lock);
  if (remove && found) changed(e, page);
  return found;
}

static int turn_pages(PdfEdit *e, int from, int to, int by, int orient) {
  entry_close(e, TRUE);
  stamp_drop(e);
  OdDoc *doc = pv_doc(e->pv);
  int page = doc->ops->get_page(doc), n = 0;
  if (e->src->measure && e->src->measured < e->src->n) e->src->measure(e->src, 0, e->src->n);
  fz_context *ctx = e->mu->ctx;
  g_mutex_lock(&e->src->lock);
  to = MIN(to, e->src->n - 1);
  int *turn = g_new0(int, MAX(1, to - from + 1));
  for (int i = from; i <= to; i++) {
    if (!orient) { turn[i - from] = by; n++; continue; }
    double w = e->src->w[i], h = e->src->h[i];
    if (fabs(w - h) < 1 || (orient == 2) == (w > h)) continue;
    turn[i - from] = 90;
    n++;
  }
  if (n) {
    fz_try(ctx) {
      pdf_begin_operation(ctx, e->mu->pdf, _("Поворот"));
      for (int i = from; i <= to; i++) {
        if (!turn[i - from]) continue;
        pdf_obj *obj = pdf_lookup_page_obj(ctx, e->mu->pdf, i);
        int rot = pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, obj, PDF_NAME(Rotate)));
        pdf_dict_put_int(ctx, obj, PDF_NAME(Rotate), ((rot + turn[i - from]) % 360 + 360) % 360);
      }
      pdf_end_operation(ctx, e->mu->pdf);
    }
    fz_catch(ctx) { pdf_abandon_operation(ctx, e->mu->pdf); n = 0; }
    mu_invalidate(e->src, -1);
    mu_refresh_pages(e->src);
  }
  g_mutex_unlock(&e->src->lock);
  g_free(turn);
  if (!n) return 0;
  pv_reload(e->pv);
  doc->ops->goto_page(doc, MIN(page, e->src->n - 1));
  changed(e, -1);
  return n;
}

static int this_page(PdfEdit *e) { OdDoc *doc = pv_doc(e->pv); return CLAMP(doc->ops->get_page(doc), 0, e->src->n - 1); }
static void rotate_right(GtkWidget *b, PdfEdit *e) { int p = this_page(e); turn_pages(e, p, p, 90, 0); }
static void rotate_left(GtkWidget *b, PdfEdit *e) { int p = this_page(e); turn_pages(e, p, p, -90, 0); }
static void rotate_half(GtkWidget *b, PdfEdit *e) { int p = this_page(e); turn_pages(e, p, p, 180, 0); }
static void all_right(GtkWidget *b, PdfEdit *e) { turn_pages(e, 0, e->src->n - 1, 90, 0); }
static void all_left(GtkWidget *b, PdfEdit *e) { turn_pages(e, 0, e->src->n - 1, -90, 0); }
static void all_orient(PdfEdit *e, GtkWidget *b, int orient) {
  int n = turn_pages(e, 0, e->src->n - 1, 0, orient);
  char *say = !n ? g_strdup(orient == 2 ? _("Все страницы уже альбомные") : _("Все страницы уже книжные"))
                 : g_strdup_printf(_("Повёрнуто страниц: %d"), n);
  od_toast(pv_canvas(e->pv), say);
  g_free(say);
}
static void all_portrait(GtkWidget *b, PdfEdit *e) { all_orient(e, b, 1); }
static void all_landscape(GtkWidget *b, PdfEdit *e) { all_orient(e, b, 2); }

static void tip_clear(gpointer p) { g_free(((Tip *)p)->text); }

static void tips_load(PdfEdit *e, int page) {
  g_array_set_size(e->tips, 0);
  e->tips_page = page;
  fz_context *ctx = e->mu->ctx;
  pdf_page *pp = NULL;
  fz_var(pp);
  g_mutex_lock(&e->src->lock);
  fz_try(ctx) {
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp);
    for (pdf_annot *a = pdf_first_annot(ctx, pp); a && e->tips->len < 500; a = pdf_next_annot(ctx, a)) {
      enum pdf_annot_type t = pdf_annot_type(ctx, a);
      if (t == PDF_ANNOT_POPUP || t == PDF_ANNOT_LINK || t == PDF_ANNOT_WIDGET || t == PDF_ANNOT_FREE_TEXT) continue;
      const char *c = pdf_annot_contents(ctx, a);
      if (!c || !*c) continue;
      fz_rect b = pdf_bound_annot(ctx, a);
      Tip tip = {{b.x0 - o.x, b.y0 - o.y, b.x1 - o.x, b.y1 - o.y}, g_utf8_make_valid(c, MIN(strlen(c), 2000))};
      g_array_append_val(e->tips, tip);
    }
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) {}
  g_mutex_unlock(&e->src->lock);
}

static gboolean tip_hover(PdfEdit *e, int page, double x, double y) {
  const Tip *now = NULL;
  if (page >= 0) {
    if (page != e->tips_page) tips_load(e, page);
    for (guint i = 0; i < e->tips->len; i++) {
      const Tip *t = &g_array_index(e->tips, Tip, i);
      if (x >= t->r.x0 - 2 && x <= t->r.x1 + 2 && y >= t->r.y0 - 2 && y <= t->r.y1 + 2) now = t;
    }
  }
  if (!now && e->tip_page < 0) return FALSE;
  if (now && e->tip_page == page && !memcmp(&now->r, &e->tip, sizeof e->tip)) return TRUE;
  e->tip_page = now ? page : -1;
  if (now) e->tip = now->r;
  g_free(e->tip_text);
  e->tip_text = now ? g_strdup(now->text) : NULL;
  pv_redraw(e->pv);
  return now != NULL;
}

static void tip_draw(PdfEdit *e, cairo_t *cr) {
  if (e->tip_page < 0 || !e->tip_text) return;
  double x, y, s = pv_scale(e->pv), u = od_ui(1);
  pv_to_canvas(e->pv, e->tip_page, e->tip.x1, e->tip.y0, &x, &y);
  PangoLayout *l = pango_cairo_create_layout(cr);
  PangoFontDescription *f = pango_font_description_from_string("Sans 10");
  pango_font_description_set_absolute_size(f, 13 * u * PANGO_SCALE);
  pango_layout_set_font_description(l, f);
  pango_font_description_free(f);
  pango_layout_set_width(l, (int)(300 * u * PANGO_SCALE));
  pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_text(l, e->tip_text, -1);
  pango_layout_set_height(l, (int)(-14));
  pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
  int tw, th;
  pango_layout_get_pixel_size(l, &tw, &th);
  double pad = 10 * u, w = tw + 2 * pad, h = th + 2 * pad;
  x += 6 * u;
  GtkWidget *c = pv_canvas(e->pv);
  GtkAdjustment *ha = gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(c));
  double right = ha ? gtk_adjustment_get_value(ha) + gtk_adjustment_get_page_size(ha) : x + w;
  if (x + w > right - 4) { double lx, ly; pv_to_canvas(e->pv, e->tip_page, e->tip.x0, e->tip.y0, &lx, &ly); x = MAX(4, lx - w - 6 * u); }
  (void)s;
  double r = 8 * u;
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
  od_src(cr, .1, .97);
  cairo_fill_preserve(cr);
  od_src(cr, .3, 1);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  od_src(cr, .93, 1);
  cairo_move_to(cr, x + pad, y + pad);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

static int note_at(PdfEdit *e, int page, double x, double y, char **text) {
  fz_context *ctx = e->mu->ctx;
  int found = -1, i = 0;
  pdf_page *pp = NULL;
  fz_var(pp); fz_var(found); fz_var(i);
  *text = NULL;
  g_mutex_lock(&e->src->lock);
  fz_try(ctx) {
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp), pt = {x + o.x, y + o.y};
    for (pdf_annot *a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a), i++) {
      if (pdf_annot_type(ctx, a) != PDF_ANNOT_TEXT || !fz_is_point_inside_rect(pt, fz_expand_rect(pdf_bound_annot(ctx, a), 3))) continue;
      found = i;
      g_free(*text);
      *text = g_strdup(pdf_annot_contents(ctx, a));
    }
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) found = -1;
  g_mutex_unlock(&e->src->lock);
  return found;
}

static void put_note(PdfEdit *e, int page, double x, double y, const char *text, int index) {
  fz_context *ctx = e->mu->ctx;
  pdf_page *pp = NULL;
  pdf_annot *a = NULL;
  fz_var(pp); fz_var(a);
  g_mutex_lock(&e->src->lock);
  fz_try(ctx) {
    pdf_begin_operation(ctx, e->mu->pdf, _("Заметка"));
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp);
    if (index >= 0) a = pdf_keep_annot(ctx, nth_annot(ctx, pp, index));
    if (!*text) { if (a) pdf_delete_annot(ctx, pp, a); }
    else {
      if (!a) {
        a = pdf_create_annot(ctx, pp, PDF_ANNOT_TEXT);
        pdf_set_annot_rect(ctx, a, fz_make_rect(x + o.x - 10, y + o.y - 10, x + o.x + 10, y + o.y + 10));
        float c[3];
        color3(&e->colors[T_NOTE], c);
        pdf_set_annot_color(ctx, a, 3, c);
      }
      pdf_set_annot_contents(ctx, a, text);
      pdf_update_annot(ctx, a);
    }
    pdf_end_operation(ctx, e->mu->pdf);
  }
  fz_always(ctx) { pdf_drop_annot(ctx, a); fz_drop_page(ctx, (fz_page *)pp); }
  fz_catch(ctx) pdf_abandon_operation(ctx, e->mu->pdf);
  mu_invalidate(e->src, page);
  g_mutex_unlock(&e->src->lock);
  changed(e, page);
}

typedef struct { PdfEdit *e; int page; double x, y; } NoteAsk;
static gboolean note_ask(gpointer data) {
  NoteAsk *q = data;
  PdfEdit *e = q->e;
  char *old = NULL;
  int index = note_at(e, q->page, q->x, q->y, &old);
  char *text = od_prompt(pv_canvas(e->pv), index >= 0 ? _("Заметка") : _("Новая заметка"), old ? old : "");
  if (text) {
    g_strstrip(text);
    if (index >= 0 || *text) {
      if (g_strcmp0(text, old ? old : "")) put_note(e, q->page, q->x, q->y, text, index);
      if (index >= 0 && !*text) od_toast(pv_canvas(e->pv), _("Заметка удалена"));
    }
  }
  g_free(text);
  g_free(old);
  g_free(q);
  return G_SOURCE_REMOVE;
}

char *pdfedit_notes(PdfEdit *e, int page) {
  if (!e || page < 0 || page >= e->src->n) return NULL;
  fz_context *ctx = e->mu->ctx;
  GString *s = g_string_new(NULL);
  int marks = 0;
  pdf_page *pp = NULL;
  fz_var(pp); fz_var(marks);
  g_mutex_lock(&e->src->lock);
  fz_try(ctx) {
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    for (pdf_annot *a = pdf_first_annot(ctx, pp); a && s->len < 3000; a = pdf_next_annot(ctx, a)) {
      enum pdf_annot_type t = pdf_annot_type(ctx, a);
      if (t == PDF_ANNOT_POPUP || t == PDF_ANNOT_LINK || t == PDF_ANNOT_WIDGET) continue;
      const char *c = pdf_annot_contents(ctx, a);
      if (c && *c) g_string_append_printf(s, "%s: %.400s\n", t == PDF_ANNOT_TEXT ? "note" : t == PDF_ANNOT_FREE_TEXT ? "text box" : pdf_string_from_annot_type(ctx, t), c);
      else marks++;
    }
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) {}
  g_mutex_unlock(&e->src->lock);
  if (marks) g_string_append_printf(s, "%d mark%s without text (highlights, drawings, stamps)\n", marks, marks == 1 ? "" : "s");
  if (!s->len) { g_string_free(s, TRUE); return NULL; }
  char *r = g_utf8_make_valid(s->str, -1);
  g_string_free(s, TRUE);
  return r;
}

enum { PO_NEW, PO_DUP, PO_UP, PO_DOWN, PO_DEL };

static pdf_obj *page_copy(fz_context *ctx, pdf_document *doc, pdf_obj *obj) {
  pdf_obj *now = NULL, *to = NULL, *res = NULL;
  fz_buffer *b = NULL;
  fz_var(now); fz_var(to); fz_var(res); fz_var(b);
  fz_try(ctx) {
    pdf_flatten_inheritable_page_items(ctx, obj);
    to = pdf_copy_dict(ctx, pdf_resolve_indirect(ctx, obj));
    static const char *const drop[] = {"Parent", "StructParents", "B", "AA", "ID"};
    for (guint i = 0; i < G_N_ELEMENTS(drop); i++) pdf_dict_dels(ctx, to, drop[i]);
    pdf_obj *c = pdf_dict_get(ctx, obj, PDF_NAME(Contents));
    int many = pdf_is_array(ctx, c), n = many ? pdf_array_len(ctx, c) : pdf_is_stream(ctx, c);
    pdf_obj *list = pdf_dict_put_array(ctx, to, PDF_NAME(Contents), n + 1);
    for (int i = 0; i < n; i++) {
      pdf_obj *s = many ? pdf_array_get(ctx, c, i) : c;
      if (!pdf_is_stream(ctx, s)) continue;
      b = pdf_load_raw_stream(ctx, s);
      now = pdf_add_object_drop(ctx, doc, pdf_copy_dict(ctx, pdf_resolve_indirect(ctx, s)));
      pdf_update_stream(ctx, doc, now, b, 1);
      fz_drop_buffer(ctx, b);
      b = NULL;
      pdf_array_push(ctx, list, now);
      pdf_drop_obj(ctx, now);
      now = NULL;
    }
    pdf_obj *r = pdf_dict_get(ctx, obj, PDF_NAME(Resources));
    if (pdf_is_dict(ctx, r)) {
      res = pdf_copy_dict(ctx, pdf_resolve_indirect(ctx, r));
      pdf_obj *x = pdf_dict_get(ctx, res, PDF_NAME(XObject));
      if (pdf_is_dict(ctx, x)) pdf_dict_put_drop(ctx, res, PDF_NAME(XObject), pdf_copy_dict(ctx, pdf_resolve_indirect(ctx, x)));
      pdf_dict_put(ctx, to, PDF_NAME(Resources), res);
    }
    now = pdf_add_object(ctx, doc, to);
    pdf_obj *an = pdf_dict_get(ctx, obj, PDF_NAME(Annots));
    pdf_dict_del(ctx, now, PDF_NAME(Annots));
    pdf_obj *al = pdf_is_array(ctx, an) ? pdf_dict_put_array(ctx, now, PDF_NAME(Annots), 4) : NULL;
    for (int i = 0; al && i < pdf_array_len(ctx, an); i++) {
      pdf_obj *a = pdf_array_get(ctx, an, i), *type = pdf_dict_get(ctx, a, PDF_NAME(Subtype));
      if (!pdf_is_dict(ctx, a) || pdf_name_eq(ctx, type, PDF_NAME(Widget)) || pdf_name_eq(ctx, type, PDF_NAME(Popup))) continue;
      pdf_obj *c2 = pdf_add_object_drop(ctx, doc, pdf_copy_dict(ctx, pdf_resolve_indirect(ctx, a)));
      pdf_dict_dels(ctx, c2, "Popup");
      pdf_dict_dels(ctx, c2, "IRT");
      pdf_dict_dels(ctx, c2, "StructParent");
      pdf_dict_dels(ctx, c2, "NM");
      pdf_dict_put(ctx, c2, PDF_NAME(P), now);
      pdf_array_push_drop(ctx, al, c2);
    }
  } fz_always(ctx) {
    pdf_drop_obj(ctx, to);
    pdf_drop_obj(ctx, res);
    fz_drop_buffer(ctx, b);
  } fz_catch(ctx) {
    pdf_drop_obj(ctx, now);
    fz_rethrow(ctx);
  }
  return now;
}

static void page_op(PdfEdit *e, int what) {
  entry_close(e, TRUE);
  stamp_drop(e);
  pdfobj_commit(e->objs);
  OdDoc *doc = pv_doc(e->pv);
  GtkWidget *canvas = pv_canvas(e->pv);
  int page = this_page(e), to = what == PO_UP ? page - 1 : what == PO_DEL ? page : page + 1;
  if (what == PO_DEL && e->src->n <= 1) { od_toast(canvas, _("Нельзя удалить единственную страницу")); return; }
  if (to < 0 || ((what == PO_DOWN || what == PO_DEL) && to >= e->src->n && what != PO_DEL)) return;
  static const char *const titles[] = {N_("Новая страница"), N_("Дублировать страницу"), N_("Переместить страницу"), N_("Переместить страницу"), N_("Удалить страницу")};
  fz_context *ctx = e->mu->ctx;
  pdf_obj *obj = NULL, *res = NULL;
  fz_buffer *body = NULL;
  gboolean ok = FALSE;
  fz_var(obj); fz_var(res); fz_var(body); fz_var(ok);
  g_mutex_lock(&e->src->lock);
  fz_try(ctx) {
    pdf_begin_operation(ctx, e->mu->pdf, _(titles[what]));
    if (what == PO_NEW) {
      res = pdf_new_dict(ctx, e->mu->pdf, 1);
      body = fz_new_buffer(ctx, 1);
      obj = pdf_add_page(ctx, e->mu->pdf, fz_make_rect(0, 0, e->src->w[page], e->src->h[page]), 0, res, body);
      pdf_insert_page(ctx, e->mu->pdf, to, obj);
    } else if (what == PO_DUP) {
      obj = page_copy(ctx, e->mu->pdf, pdf_lookup_page_obj(ctx, e->mu->pdf, page));
      pdf_insert_page(ctx, e->mu->pdf, to, obj);
    } else if (what == PO_DEL) {
      pdf_delete_page(ctx, e->mu->pdf, page);
      e->mu->cut = TRUE;
    } else {
      obj = pdf_keep_obj(ctx, pdf_lookup_page_obj(ctx, e->mu->pdf, page));
      pdf_flatten_inheritable_page_items(ctx, obj);
      pdf_delete_page(ctx, e->mu->pdf, page);
      pdf_insert_page(ctx, e->mu->pdf, to, obj);
    }
    pdf_end_operation(ctx, e->mu->pdf);
    ok = TRUE;
  }
  fz_always(ctx) { pdf_drop_obj(ctx, obj); pdf_drop_obj(ctx, res); fz_drop_buffer(ctx, body); }
  fz_catch(ctx) pdf_abandon_operation(ctx, e->mu->pdf);
  mu_refresh_pages(e->src);
  g_mutex_unlock(&e->src->lock);
  pv_reload(e->pv);
  doc->ops->goto_page(doc, CLAMP(ok ? to : page, 0, e->src->n - 1));
  changed(e, -1);
  static const char *const done[] = {N_("Страница добавлена"), N_("Страница скопирована"), N_("Страница перемещена"), N_("Страница перемещена"), N_("Страница удалена")};
  od_toast(canvas, ok ? _(done[what]) : _("Не получилось"));
}

static void page_op_row(GtkWidget *b, PdfEdit *e) {
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  page_op(e, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pe-v")));
}

static GtkWidget *page_op_add(GtkWidget *pop, PdfEdit *e, const char *icon, const char *label, int what) {
  GtkWidget *row = od_menu_row_new(icon, label, NULL);
  g_object_set_data(G_OBJECT(row), "pe-v", GINT_TO_POINTER(what));
  od_popover_add_row(pop, row, G_CALLBACK(page_op_row), e);
  return row;
}

static void pages_shown(GtkWidget *pop, PdfEdit *e) {
  int page = this_page(e);
  gtk_widget_set_sensitive(g_object_get_data(G_OBJECT(pop), "pe-up"), page > 0);
  gtk_widget_set_sensitive(g_object_get_data(G_OBJECT(pop), "pe-down"), page < e->src->n - 1);
  gtk_widget_set_sensitive(g_object_get_data(G_OBJECT(pop), "pe-del"), e->src->n > 1);
}

static void pages_rows(GtkWidget *pop, PdfEdit *e) {
  page_op_add(pop, e, "file-plus", _("Новая страница"), PO_NEW);
  page_op_add(pop, e, "copy-plus", _("Дублировать страницу"), PO_DUP);
  g_object_set_data(G_OBJECT(pop), "pe-up", page_op_add(pop, e, "arrow-up", _("Переместить выше"), PO_UP));
  g_object_set_data(G_OBJECT(pop), "pe-down", page_op_add(pop, e, "arrow-down", _("Переместить ниже"), PO_DOWN));
  g_object_set_data(G_OBJECT(pop), "pe-del", page_op_add(pop, e, "trash", _("Удалить страницу"), PO_DEL));
  g_signal_connect(pop, "show", G_CALLBACK(pages_shown), e);
}

static void history(PdfEdit *e, gboolean redo) {
  entry_close(e, TRUE);
  stamp_drop(e);
  fz_context *ctx = e->mu->ctx;
  gboolean done = FALSE;
  int n = e->src->n;
  fz_var(done);
  g_mutex_lock(&e->src->lock);
  double *w = g_memdup2(e->src->w, sizeof(double) * n), *h = g_memdup2(e->src->h, sizeof(double) * n);
  fz_try(ctx) {
    if (redo ? pdf_can_redo(ctx, e->mu->pdf) : pdf_can_undo(ctx, e->mu->pdf)) {
      if (redo) pdf_redo(ctx, e->mu->pdf); else pdf_undo(ctx, e->mu->pdf);
      pdf_drop_page_tree(ctx, e->mu->pdf);
      done = TRUE;
    }
  }
  fz_catch(ctx) {}
  if (done) mu_refresh_pages(e->src);
  gboolean same = n == e->src->n && !memcmp(w, e->src->w, sizeof(double) * n) && !memcmp(h, e->src->h, sizeof(double) * n);
  g_mutex_unlock(&e->src->lock);
  g_free(w);
  g_free(h);
  if (!done) return;
  OdDoc *doc = pv_doc(e->pv);
  pdfobj_doc_changed(e->objs);
  if (same) pv_stale(e->pv);
  else {
    int page = doc->ops->get_page(doc);
    pv_reload(e->pv);
    doc->ops->goto_page(doc, MIN(page, e->src->n - 1));
  }
  e->tips_page = e->tip_page = -1;
  od_doc_set_modified(doc, TRUE);
  sync_history(e);
}

int pdfedit_steps(PdfEdit *e) {
  int n = 0, at = 0;
  fz_var(at);
  g_mutex_lock(&e->src->lock);
  fz_try(e->mu->ctx) at = pdf_undoredo_state(e->mu->ctx, e->mu->pdf, &n);
  fz_catch(e->mu->ctx) {}
  g_mutex_unlock(&e->src->lock);
  return at;
}

void pdfedit_undo(PdfEdit *e) { history(e, FALSE); }

static int by_page_down(gconstpointer a, gconstpointer b) {
  const PdfMark *x = a, *y = b;
  if (x->page != y->page) return y->page - x->page;
  return (x->kind == PM_DELETE) - (y->kind == PM_DELETE);
}

gboolean pdfedit_apply(PdfEdit *e, GArray *marks, GError **error) {
  entry_close(e, TRUE);
  stamp_drop(e);
  fz_context *ctx = e->mu->ctx;
  gboolean pages = FALSE, ok = TRUE;
  pdf_page *pp = NULL;
  pdf_annot *a = NULL;
  fz_var(pp); fz_var(a); fz_var(ok); fz_var(pages);
  g_array_sort(marks, by_page_down);
  g_mutex_lock(&e->src->lock);
  fz_try(ctx) {
    pdf_begin_operation(ctx, e->mu->pdf, "Assistant");
    for (int pass = 0; pass < 2; pass++)
      for (guint i = 0; i < marks->len; i++) {
        PdfMark *m = &g_array_index(marks, PdfMark, i);
        if ((m->kind == PM_DELETE || m->kind == PM_BLANK) != pass) continue;
        if (m->kind == PM_DELETE) { pdf_delete_page(ctx, e->mu->pdf, m->page); pages = e->mu->cut = TRUE; continue; }
        if (m->kind == PM_BLANK) {
          pdf_obj *res = pdf_new_dict(ctx, e->mu->pdf, 1), *obj = NULL;
          fz_buffer *body = NULL;
          fz_var(obj); fz_var(body);
          fz_try(ctx) {
            body = fz_new_buffer(ctx, 1);
            obj = pdf_add_page(ctx, e->mu->pdf, fz_make_rect(0, 0, m->rects[0].x1, m->rects[0].y1), 0, res, body);
            pdf_insert_page(ctx, e->mu->pdf, m->page + 1, obj);
          }
          fz_always(ctx) { pdf_drop_obj(ctx, obj); pdf_drop_obj(ctx, res); fz_drop_buffer(ctx, body); }
          fz_catch(ctx) fz_rethrow(ctx);
          pages = TRUE;
          continue;
        }
        if (m->kind == PM_ROTATE) {
          pdf_obj *obj = pdf_lookup_page_obj(ctx, e->mu->pdf, m->page);
          int rot = pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, obj, PDF_NAME(Rotate)));
          pdf_dict_put_int(ctx, obj, PDF_NAME(Rotate), ((rot + m->angle) % 360 + 360) % 360);
          pages = TRUE;
          continue;
        }
        pp = pdf_load_page(ctx, e->mu->pdf, m->page);
        fz_point o = page_origin(e, pp);
        a = pdf_create_annot(ctx, pp, m->kind == PM_HIGHLIGHT ? PDF_ANNOT_HIGHLIGHT : m->kind == PM_UNDERLINE ? PDF_ANNOT_UNDERLINE : m->kind == PM_STRIKE ? PDF_ANNOT_STRIKE_OUT : PDF_ANNOT_TEXT);
        pdf_set_annot_color(ctx, a, 3, m->color);
        if (m->kind == PM_NOTE) {
          fz_rect r = {m->rects[0].x0 + o.x, m->rects[0].y0 + o.y, m->rects[0].x0 + o.x + 20, m->rects[0].y0 + o.y + 20};
          pdf_set_annot_rect(ctx, a, r);
        } else for (int k = 0; k < m->n; k++) {
          fz_rect r = {m->rects[k].x0 + o.x, m->rects[k].y0 + o.y, m->rects[k].x1 + o.x, m->rects[k].y1 + o.y};
          pdf_add_annot_quad_point(ctx, a, fz_quad_from_rect(r));
        }
        if (m->text) pdf_set_annot_contents(ctx, a, m->text);
        pdf_update_annot(ctx, a);
        pdf_drop_annot(ctx, a); a = NULL;
        fz_drop_page(ctx, (fz_page *)pp); pp = NULL;
      }
    pdf_end_operation(ctx, e->mu->pdf);
  }
  fz_always(ctx) {
    pdf_drop_annot(ctx, a);
    fz_drop_page(ctx, (fz_page *)pp);
  }
  fz_catch(ctx) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", fz_caught_message(ctx));
    pdf_abandon_operation(ctx, e->mu->pdf);
    ok = FALSE;
  }
  mu_invalidate(e->src, -1);
  if (pages) mu_refresh_pages(e->src);
  g_mutex_unlock(&e->src->lock);
  if (pages) {
    OdDoc *doc = pv_doc(e->pv);
    int page = doc->ops->get_page(doc);
    pv_reload(e->pv);
    doc->ops->goto_page(doc, MIN(page, e->src->n - 1));
  } else if (ok) for (guint i = 0; i < marks->len; i++) pv_invalidate_page(e->pv, g_array_index(marks, PdfMark, i).page);
  if (ok) changed(e, -1);
  return ok;
}

static void on_undo(GtkWidget *b, PdfEdit *e) { history(e, FALSE); }
static void on_redo(GtkWidget *b, PdfEdit *e) { history(e, TRUE); }

static void set_tool(PdfEdit *e, Tool t) {
  entry_close(e, TRUE);
  pdfobj_drop(e->objs);
  e->tool = t;
  e->setting_tool = TRUE;
  for (int i = 0; i < T_COUNT; i++)
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(e->tools[i]), i == (int)t);
  e->setting_tool = FALSE;
  gboolean colored = t == T_MARKER || t == T_PEN || t == T_TEXT || t == T_NOTE;
  gtk_widget_set_sensitive(e->color, colored);
  if (colored) od_color_button_set(e->color, &e->colors[t]);
  gtk_widget_set_visible(e->width, t == T_PEN);
  gtk_widget_set_visible(e->mstyle, t == T_MARKER);
  gtk_widget_set_visible(e->size, t == T_TEXT);
  pv_clear_selection(e->pv);
  e->hover_page = -1;
  pv_redraw(e->pv);
}

static void tool_toggled(GtkWidget *b, PdfEdit *e) {
  if (e->setting_tool) return;
  for (int i = 0; i < T_COUNT; i++)
    if (e->tools[i] == b) {
      if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)) && e->tool == (Tool)i) {
        e->setting_tool = TRUE;
        gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
        e->setting_tool = FALSE;
      } else if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b))) set_tool(e, i);
    }
}

static void color_picked(GtkWidget *b, const GdkRGBA *c, gpointer data) {
  PdfEdit *e = data;
  if (c && (e->tool == T_MARKER || e->tool == T_PEN || e->tool == T_TEXT || e->tool == T_NOTE)) e->colors[e->tool] = *c;
  if (c && e->tool == T_MARKER) e->mark_colors[e->mark_style] = *c;
  if (e->entry) {
    g_object_set_data(G_OBJECT(gtk_text_view_get_buffer(GTK_TEXT_VIEW(e->entry))), "od-restyled", GINT_TO_POINTER(1));
    entry_style(e);
    gtk_widget_grab_focus(e->entry);
  }
}

static void mstyle_picked(GtkWidget *d, int index, gpointer data) {
  PdfEdit *e = data;
  e->mark_colors[e->mark_style] = e->colors[T_MARKER];
  e->mark_style = CLAMP(index, 0, MS_COUNT - 1);
  e->colors[T_MARKER] = e->mark_colors[e->mark_style];
  if (e->tool == T_MARKER) od_color_button_set(e->color, &e->colors[T_MARKER]);
}

static void width_picked(GtkWidget *d, int index, gpointer data) {
  static const int widths[] = {1, 3, 6};
  ((PdfEdit *)data)->pen_width = widths[CLAMP(index, 0, 2)];
}

static fz_image *picture_image(fz_context *ctx, GdkPixbuf *p) {
  char *d = NULL;
  gsize n = 0;
  if (!gdk_pixbuf_save_to_buffer(p, &d, &n, "png", NULL, "compression", "9", NULL)) fz_throw(ctx, FZ_ERROR_GENERIC, "png");
  fz_buffer *b = NULL;
  fz_image *im = NULL;
  fz_var(b); fz_var(im);
  fz_try(ctx) {
    b = fz_new_buffer_from_copied_data(ctx, (guint8 *)d, n);
    im = fz_new_image_from_buffer(ctx, b);
  }
  fz_always(ctx) { fz_drop_buffer(ctx, b); g_free(d); }
  fz_catch(ctx) fz_rethrow(ctx);
  return im;
}

static void add_stamp(PdfEdit *e, GdkPixbuf *picture, int page, PRect r) {
  fz_context *ctx = e->mu->ctx;
  pdf_page *pp = NULL;
  pdf_annot *a = NULL;
  fz_image *im = NULL;
  GdkPixbuf *turned = NULL;
  int num = 0;
  fz_var(pp); fz_var(a); fz_var(im); fz_var(num); fz_var(turned);
  g_mutex_lock(&e->src->lock);
  fz_try(ctx) {
    pdf_begin_operation(ctx, e->mu->pdf, _("Подпись"));
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp);
    int rot = pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, pp->obj, PDF_NAME(Rotate)));
    rot = ((rot % 360) + 360) % 360 / 90 * 90;
    turned = rot ? gdk_pixbuf_rotate_simple(picture, rot) : g_object_ref(picture);
    im = picture_image(ctx, turned);
    a = pdf_create_annot(ctx, pp, PDF_ANNOT_STAMP);
    pdf_set_annot_rect(ctx, a, (fz_rect){r.x0 + o.x, r.y0 + o.y, r.x1 + o.x, r.y1 + o.y});
    pdf_set_annot_stamp_image(ctx, a, im);
    pdf_set_annot_flags(ctx, a, PDF_ANNOT_IS_PRINT);
    pdf_update_annot(ctx, a);
    num = pdf_to_num(ctx, pdf_annot_obj(ctx, a));
    pdf_end_operation(ctx, e->mu->pdf);
  }
  fz_always(ctx) {
    fz_drop_image(ctx, im);
    pdf_drop_annot(ctx, a);
    fz_drop_page(ctx, (fz_page *)pp);
    g_clear_object(&turned);
  }
  fz_catch(ctx) { pdf_abandon_operation(ctx, e->mu->pdf); num = 0; }
  g_mutex_unlock(&e->src->lock);
  if (!num) { od_toast(pv_canvas(e->pv), _("Не удалось поставить подпись")); return; }
  stamp_drop(e);
  e->st_page = page;
  e->st_num = num;
  e->st = r;
  changed(e, page);
}

static pdf_annot *annot_by_num(fz_context *ctx, pdf_page *pp, int num) {
  for (pdf_annot *a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a))
    if (pdf_to_num(ctx, pdf_annot_obj(ctx, a)) == num) return a;
  return NULL;
}

static gboolean stamp_at(PdfEdit *e, int page, double x, double y) {
  fz_context *ctx = e->mu->ctx;
  pdf_page *pp = NULL;
  int num = 0;
  fz_rect r = {0};
  fz_point o = {0};
  fz_var(pp); fz_var(num); fz_var(r); fz_var(o);
  g_mutex_lock(&e->src->lock);
  fz_try(ctx) {
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    o = page_origin(e, pp);
    for (pdf_annot *a = pdf_first_annot(ctx, pp); a; a = pdf_next_annot(ctx, a)) {
      if (pdf_annot_type(ctx, a) != PDF_ANNOT_STAMP || !pdf_annot_stamp_image_obj(ctx, a)) continue;
      fz_rect b = pdf_annot_rect(ctx, a);
      if (!fz_is_point_inside_rect((fz_point){x + o.x, y + o.y}, b)) continue;
      num = pdf_to_num(ctx, pdf_annot_obj(ctx, a));
      r = b;
    }
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) num = 0;
  g_mutex_unlock(&e->src->lock);
  if (!num) return FALSE;
  stamp_drop(e);
  e->st_page = page;
  e->st_num = num;
  e->st = (PRect){r.x0 - o.x, r.y0 - o.y, r.x1 - o.x, r.y1 - o.y};
  pv_redraw(e->pv);
  return TRUE;
}

static void stamp_put(PdfEdit *e, gboolean remove) {
  fz_context *ctx = e->mu->ctx;
  pdf_page *pp = NULL;
  int page = e->st_page;
  g_mutex_lock(&e->src->lock);
  fz_var(pp);
  fz_try(ctx) {
    pdf_begin_operation(ctx, e->mu->pdf, remove ? _("Удалить") : _("Переместить"));
    pp = pdf_load_page(ctx, e->mu->pdf, page);
    fz_point o = page_origin(e, pp);
    pdf_annot *a = annot_by_num(ctx, pp, e->st_num);
    if (a && remove) pdf_delete_annot(ctx, pp, a);
    else if (a) {
      pdf_set_annot_rect(ctx, a, (fz_rect){e->st.x0 + o.x, e->st.y0 + o.y, e->st.x1 + o.x, e->st.y1 + o.y});
      pdf_update_annot(ctx, a);
    }
    pdf_end_operation(ctx, e->mu->pdf);
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) pdf_abandon_operation(ctx, e->mu->pdf);
  g_mutex_unlock(&e->src->lock);
  if (remove) stamp_drop(e);
  changed(e, page);
}

void pdfedit_place(PdfEdit *e, GdkPixbuf *picture, int page, const PRect *rect) {
  if (!picture) return;
  entry_close(e, TRUE);
  stamp_drop(e);
  double k = gdk_pixbuf_get_height(picture) / (double)gdk_pixbuf_get_width(picture);
  if (rect) {
    double w = rect->x1 - rect->x0, h = rect->y1 - rect->y0, pw = MIN(w, h / k), x = (rect->x0 + rect->x1 - pw) / 2, y = (rect->y0 + rect->y1 - pw * k) / 2;
    add_stamp(e, picture, page, (PRect){x, y, x + pw, y + pw * k});
    return;
  }
  g_set_object(&e->ghost, picture);
  OdDoc *doc = pv_doc(e->pv);
  int p = doc->ops->get_page(doc);
  e->gw = MIN(e->src->w[p] * .3, e->src->h[p] * .18 / k);
  e->gh = e->gw * k;
  e->gpage = -1;
  set_tool(e, T_SELECT);
  pv_set_cursor(e->pv, "crosshair");
  od_toast(pv_canvas(e->pv), _("Щёлкните там, где нужна подпись"));
  gtk_widget_grab_focus(pv_canvas(e->pv));
}

static void sign_clicked(GtkWidget *b, PdfEdit *e) {
  GdkPixbuf *p = pdfsign_pick(b);
  if (p) {
    pdfedit_place(e, p, -1, NULL);
    g_object_unref(p);
  }
}

static void ghost_end(PdfEdit *e) {
  g_clear_object(&e->ghost);
  pv_set_cursor(e->pv, NULL);
  pv_redraw(e->pv);
}

static int stamp_part(PdfEdit *e, double x, double y) {
  if (!e->st_num) return 0;
  double x0, y0, x1, y1, m = od_ui(9);
  pv_to_canvas(e->pv, e->st_page, e->st.x0, e->st.y0, &x0, &y0);
  pv_to_canvas(e->pv, e->st_page, e->st.x1, e->st.y1, &x1, &y1);
  const double cx[] = {x0, x1, x1, x0}, cy[] = {y0, y0, y1, y1};
  for (int i = 0; i < 4; i++) if (fabs(x - cx[i]) < m && fabs(y - cy[i]) < m) return i + 2;
  if (hypot(x - (x0 + x1) / 2, y - (y0 - od_ui(24))) < od_ui(14)) return 6;
  return x >= x0 && x <= x1 && y >= y0 && y <= y1 ? 1 : 0;
}

static void stamp_motion(PdfEdit *e, double x, double y) {
  double s = pv_scale(e->pv), dx = (x - e->ax) / s, dy = (y - e->ay) / s, w = e->st0.x1 - e->st0.x0, h = e->st0.y1 - e->st0.y0;
  double pw = e->src->w[e->st_page], ph = e->src->h[e->st_page];
  if (e->st_drag == 1) {
    dx = CLAMP(dx, MIN(0, -e->st0.x0), MAX(0, pw - e->st0.x1));
    dy = CLAMP(dy, MIN(0, -e->st0.y0), MAX(0, ph - e->st0.y1));
    e->st = (PRect){e->st0.x0 + dx, e->st0.y0 + dy, e->st0.x1 + dx, e->st0.y1 + dy};
  } else {
    gboolean left = e->st_drag == 2 || e->st_drag == 5, top = e->st_drag == 2 || e->st_drag == 3;
    double k = MAX((w + (left ? -dx : dx)) / w, (h + (top ? -dy : dy)) / h);
    k = CLAMP(k, 12 / w, MIN((left ? e->st0.x1 : pw - e->st0.x0) / w, (top ? e->st0.y1 : ph - e->st0.y0) / h));
    e->st = e->st0;
    if (left) e->st.x0 = e->st0.x1 - w * k; else e->st.x1 = e->st0.x0 + w * k;
    if (top) e->st.y0 = e->st0.y1 - h * k; else e->st.y1 = e->st0.y0 + h * k;
  }
  pv_redraw(e->pv);
}

static void stamp_draw(PdfEdit *e, cairo_t *cr) {
  double x0, y0, x1, y1, r = od_ui(4.5);
  pv_to_canvas(e->pv, e->st_page, e->st.x0, e->st.y0, &x0, &y0);
  pv_to_canvas(e->pv, e->st_page, e->st.x1, e->st.y1, &x1, &y1);
  cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
  cairo_set_source_rgb(cr, 0, .48, 1);
  cairo_set_line_width(cr, 1.5);
  if (e->st_drag) { cairo_set_source_rgba(cr, 0, .48, 1, .10); cairo_fill_preserve(cr); cairo_set_source_rgb(cr, 0, .48, 1); }
  cairo_stroke(cr);
  const double cx[] = {x0, x1, x1, x0}, cy[] = {y0, y0, y1, y1};
  for (int i = 0; i < 4; i++) {
    cairo_arc(cr, cx[i], cy[i], r, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0, .48, 1);
    cairo_stroke(cr);
  }
  if (e->st_drag) return;
  double bx = (x0 + x1) / 2, by = y0 - od_ui(24), u = od_ui(1);
  cairo_arc(cr, bx, by, 13 * u, 0, 2 * G_PI);
  cairo_set_source_rgb(cr, .1, .1, .1);
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, 1, 1, 1, .35);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_set_line_width(cr, 1.5 * u);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_move_to(cr, bx - 5.5 * u, by - 3.5 * u); cairo_rel_line_to(cr, 11 * u, 0);
  cairo_move_to(cr, bx - 2 * u, by - 3.5 * u); cairo_rel_line_to(cr, 0, -2 * u); cairo_rel_line_to(cr, 4 * u, 0); cairo_rel_line_to(cr, 0, 2 * u);
  cairo_move_to(cr, bx - 4.2 * u, by - 3.5 * u); cairo_rel_line_to(cr, .7 * u, 9 * u); cairo_rel_line_to(cr, 7 * u, 0); cairo_rel_line_to(cr, .7 * u, -9 * u);
  cairo_stroke(cr);
}

static void on_sheet(PdfEdit *e, int page, double *x, double *y) {
  *x = CLAMP(*x - e->gw / 2, 0, MAX(0, e->src->w[page] - e->gw));
  *y = CLAMP(*y - e->gh / 2, 0, MAX(0, e->src->h[page] - e->gh));
}

static void page_menu(PdfEdit *e, GdkEventButton *ev);

gboolean pdfedit_press(PdfEdit *e, GdkEventButton *ev) {
  double px, py;
  int page = pv_page_at(e->pv, ev->x, ev->y, &px, &py);
  if (e->ghost) {
    GdkPixbuf *g = g_object_ref(e->ghost);
    ghost_end(e);
    if (ev->button == 1 && page >= 0) {
      on_sheet(e, page, &px, &py);
      add_stamp(e, g, page, (PRect){px, py, px + e->gw, py + e->gh});
    }
    g_object_unref(g);
    return TRUE;
  }
  if (ev->button == 3 && ev->type == GDK_BUTTON_PRESS && e->active && e->tool == T_SELECT && page >= 0 && e->objs) { page_menu(e, ev); return TRUE; }
  if (ev->button != 1) return FALSE;
  int part = stamp_part(e, ev->x, ev->y);
  if (part == 6) { stamp_put(e, TRUE); return TRUE; }
  if (!part && (!e->active || e->tool == T_SELECT)) {
    stamp_drop(e);
    if (e->active && page >= 0 && stamp_at(e, page, px, py)) { pdfobj_drop(e->objs); part = 1; }
    else return e->active && pdfobj_press(e->objs, ev);
  }
  if (part) {
    e->st_drag = part;
    e->st0 = e->st;
    e->ax = ev->x;
    e->ay = ev->y;
    return TRUE;
  }
  if (page < 0) return TRUE;
  e->page = page;
  e->ax = e->bx = px;
  e->ay = e->by = py;
  switch (e->tool) {
  case T_MARKER:
  case T_PEN:
    e->dragging = TRUE;
    g_array_set_size(e->stroke, 0);
    g_array_append_val(e->stroke, ((fz_point){px, py}));
    return TRUE;
  case T_TEXT:
    if (e->entry) entry_close(e, TRUE);
    else entry_open(e, page, px, py);
    return TRUE;
  case T_NOTE: {
    NoteAsk *q = g_new(NoteAsk, 1);
    *q = (NoteAsk){e, page, px, py};
    g_idle_add(note_ask, q);
    return TRUE;
  }
  case T_ERASER:
    if (!annot_at(e, page, px, py, TRUE, NULL)) od_toast(pv_canvas(e->pv), _("Здесь нет пометок"));
    e->hover_page = -1;
    return TRUE;
  default:
    return FALSE;
  }
}

gboolean pdfedit_motion(PdfEdit *e, GdkEventMotion *ev) {
  if (e->ghost) {
    e->gpage = pv_page_at(e->pv, ev->x, ev->y, &e->gx, &e->gy);
    if (e->gpage >= 0) on_sheet(e, e->gpage, &e->gx, &e->gy);
    pv_set_cursor(e->pv, "crosshair");
    pv_redraw(e->pv);
    return TRUE;
  }
  if (e->st_drag) { stamp_motion(e, ev->x, ev->y); return TRUE; }
  if (e->active && e->tool == T_SELECT && pdfobj_busy(e->objs)) return pdfobj_motion(e->objs, ev);
  int part = stamp_part(e, ev->x, ev->y);
  if (part) {
    static const char *const cursors[] = {"move", "nw-resize", "ne-resize", "se-resize", "sw-resize", "pointer"};
    pv_set_cursor(e->pv, cursors[part - 1]);
    return TRUE;
  }
  if (!e->dragging) {
    double tx, ty;
    int tp = pv_page_at(e->pv, ev->x, ev->y, &tx, &ty);
    if (tip_hover(e, tp, tx, ty) && (!e->active || e->tool == T_SELECT)) { pv_set_cursor(e->pv, "default"); return FALSE; }
  }
  if (!e->active) return FALSE;
  if (e->tool == T_SELECT) return pdfobj_motion(e->objs, ev);
  double s = pv_scale(e->pv);
  if (e->dragging) {
    PageView *pv = e->pv;
    double ox, oy;
    pv_to_canvas(pv, e->page, 0, 0, &ox, &oy);
    double px = (ev->x - ox) / s, py = (ev->y - oy) / s;
    e->bx = px;
    e->by = py;
    if (e->tool == T_PEN) {
      fz_point last = g_array_index(e->stroke, fz_point, e->stroke->len - 1);
      if (hypot(px - last.x, py - last.y) * s > 1.5) g_array_append_val(e->stroke, ((fz_point){px, py}));
    }
    pv_redraw(pv);
    return TRUE;
  }
  double px, py;
  int page = pv_page_at(e->pv, ev->x, ev->y, &px, &py);
  const char *cursor = NULL;
  switch (e->tool) {
  case T_MARKER: cursor = "text"; break;
  case T_PEN: cursor = "crosshair"; break;
  case T_TEXT: cursor = "text"; break;
  case T_NOTE: cursor = "crosshair"; break;
  case T_ERASER: {
    PRect r;
    int old = e->hover_page;
    if (page >= 0 && annot_at(e, page, px, py, FALSE, &r)) { e->hover = r; e->hover_page = page; cursor = "pointer"; }
    else e->hover_page = -1;
    if (old != e->hover_page || e->hover_page >= 0) pv_redraw(e->pv);
    break;
  }
  default: break;
  }
  pv_set_cursor(e->pv, page >= 0 ? cursor : NULL);
  return TRUE;
}

gboolean pdfedit_release(PdfEdit *e, GdkEventButton *ev) {
  if (e->st_drag) {
    e->st_drag = 0;
    if (fabs(e->st.x0 - e->st0.x0) + fabs(e->st.y0 - e->st0.y0) + fabs(e->st.x1 - e->st0.x1) > .2) stamp_put(e, FALSE);
    else pv_redraw(e->pv);
    return TRUE;
  }
  if (e->active && e->tool == T_SELECT && pdfobj_release(e->objs, ev)) return TRUE;
  if (!e->active || !e->dragging) return FALSE;
  e->dragging = FALSE;
  if (e->tool == T_PEN) {
    if (e->stroke->len == 1) {
      fz_point p = g_array_index(e->stroke, fz_point, 0);
      g_array_append_val(e->stroke, ((fz_point){p.x + 0.5, p.y + 0.5}));
    }
    add_ink(e, e->page, e->stroke);
  } else if (e->tool == T_MARKER) {
    PSrc *src = e->src;
    PRect rects[256];
    int n = src->select(src, e->page, e->ax, e->ay, e->bx, e->by, PSEL_CHARS, rects, 256);
    if (n) add_highlight(e, e->page, rects, n);
    else od_toast(pv_canvas(e->pv), _("Проведите по тексту"));
  }
  g_array_set_size(e->stroke, 0);
  pv_redraw(e->pv);
  return TRUE;
}

void pdfedit_draw(PdfEdit *e, cairo_t *cr) {
  if (e->ghost && e->gpage >= 0) {
    double x, y, k = e->gw * pv_scale(e->pv) / gdk_pixbuf_get_width(e->ghost);
    pv_to_canvas(e->pv, e->gpage, e->gx, e->gy, &x, &y);
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, k, k);
    gdk_cairo_set_source_pixbuf(cr, e->ghost, 0, 0);
    cairo_paint_with_alpha(cr, .75);
    cairo_restore(cr);
  }
  if (e->st_num) stamp_draw(e, cr);
  if (!e->active) { tip_draw(e, cr); return; }
  double s = pv_scale(e->pv);
  if (e->dragging && e->tool == T_PEN && e->stroke->len) {
    double ox, oy;
    pv_to_canvas(e->pv, e->page, 0, 0, &ox, &oy);
    gdk_cairo_set_source_rgba(cr, &e->colors[T_PEN]);
    cairo_set_line_width(cr, e->pen_width * s);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    for (guint i = 0; i < e->stroke->len; i++) {
      fz_point p = g_array_index(e->stroke, fz_point, i);
      if (i) cairo_line_to(cr, ox + p.x * s, oy + p.y * s); else cairo_move_to(cr, ox + p.x * s, oy + p.y * s);
    }
    cairo_stroke(cr);
  }
  if (e->dragging && e->tool == T_MARKER) {
    PRect rects[256];
    int n = e->src->select(e->src, e->page, e->ax, e->ay, e->bx, e->by, PSEL_CHARS, rects, 256);
    double ox, oy;
    pv_to_canvas(e->pv, e->page, 0, 0, &ox, &oy);
    GdkRGBA c = e->colors[T_MARKER];
    if (e->mark_style == MS_HIGHLIGHT) {
      cairo_set_source_rgba(cr, c.red, c.green, c.blue, 0.45);
      for (int i = 0; i < n; i++)
        cairo_rectangle(cr, ox + rects[i].x0 * s, oy + rects[i].y0 * s, (rects[i].x1 - rects[i].x0) * s, (rects[i].y1 - rects[i].y0) * s);
      cairo_fill(cr);
    } else {
      cairo_set_source_rgba(cr, c.red, c.green, c.blue, 0.9);
      cairo_set_line_width(cr, MAX(1, 1.2 * s));
      for (int i = 0; i < n; i++) {
        double h = rects[i].y1 - rects[i].y0, y = oy + (rects[i].y0 + h * (e->mark_style == MS_UNDERLINE ? .92 : .55)) * s;
        cairo_move_to(cr, ox + rects[i].x0 * s, y);
        cairo_line_to(cr, ox + rects[i].x1 * s, y);
      }
      cairo_stroke(cr);
    }
  }
  if (e->tool == T_ERASER && e->hover_page >= 0) {
    double x, y;
    pv_to_canvas(e->pv, e->hover_page, e->hover.x0, e->hover.y0, &x, &y);
    cairo_rectangle(cr, x - 3, y - 3, (e->hover.x1 - e->hover.x0) * s + 6, (e->hover.y1 - e->hover.y0) * s + 6);
    cairo_set_source_rgba(cr, 1, 0.08, 0.2, 0.12);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 0.08, 0.2, 0.9);
    cairo_set_line_width(cr, 1.5);
    double dash[] = {4, 3};
    cairo_set_dash(cr, dash, 2, 0);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);
  }
  if (e->tool == T_SELECT) pdfobj_draw(e->objs, cr);
  if (!e->dragging) tip_draw(e, cr);
}

gboolean pdfedit_typing(PdfEdit *e) { return e && (e->entry != NULL || pdfobj_typing(e->objs)); }

void pdfedit_moved(PdfEdit *e) {
  pdfobj_moved(e->objs);
  if (!e->entry) return;
  double x, y;
  pv_to_canvas(e->pv, e->entry_page, e->entry_x, e->entry_y, &x, &y);
  gtk_layout_move(GTK_LAYOUT(pv_canvas(e->pv)), e->entry, (int)x, (int)y);
  entry_style(e);
}

gboolean pdfedit_selecting(PdfEdit *e) { return !e->active || e->tool == T_SELECT; }
void pdfedit_commit(PdfEdit *e) { entry_close(e, TRUE); }

gboolean pdfedit_history_key(PdfEdit *e, GdkEventKey *ev) {
  guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
  guint k = gdk_keyval_to_lower(ev->keyval);
  if (k == GDK_KEY_Escape && e->ghost) { ghost_end(e); return TRUE; }
  if (e->st_num && !mods) {
    if (k == GDK_KEY_Escape) { stamp_drop(e); return TRUE; }
    if (k == GDK_KEY_Delete || k == GDK_KEY_BackSpace) { stamp_put(e, TRUE); return TRUE; }
  }
  if (mods == GDK_CONTROL_MASK && k == GDK_KEY_z) { history(e, FALSE); return TRUE; }
  if ((mods == GDK_CONTROL_MASK && k == GDK_KEY_y) || (mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && k == GDK_KEY_z)) {
    history(e, TRUE);
    return TRUE;
  }
  return FALSE;
}

gboolean pdfedit_key(PdfEdit *e, GdkEventKey *ev) {
  guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
  guint k = gdk_keyval_to_lower(ev->keyval);
  if (e->tool == T_SELECT && pdfobj_key(e->objs, ev)) return TRUE;
  if (!mods) {
    switch (k) {
    case GDK_KEY_v: set_tool(e, T_SELECT); return TRUE;
    case GDK_KEY_m: set_tool(e, T_MARKER); return TRUE;
    case GDK_KEY_p: set_tool(e, T_PEN); return TRUE;
    case GDK_KEY_t: set_tool(e, T_TEXT); return TRUE;
    case GDK_KEY_n: set_tool(e, T_NOTE); return TRUE;
    case GDK_KEY_x: set_tool(e, T_ERASER); return TRUE;
    case GDK_KEY_Escape:
      if (e->tool != T_SELECT) { set_tool(e, T_SELECT); return TRUE; }
      return FALSE;
    default: break;
    }
  }
  return FALSE;
}

gboolean pdfedit_save(PdfEdit *e, const char *path, GError **error) {
  entry_close(e, TRUE);
  char *tmp = g_strdup_printf("%s.od-tmp-%d", path, (int)getpid());
  struct stat st;
  gboolean known = !stat(path, &st) || !stat(pv_doc(e->pv)->path, &st);
  gboolean ok = pdfout_write(e->src, tmp, known ? st.st_mode & 0777 : 0666, error);
  if (ok && known) chmod(tmp, st.st_mode & 0777);
  if (ok && g_rename(tmp, path)) {
    ok = FALSE;
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Нельзя заменить файл"));
  }
  if (!ok) g_unlink(tmp);
  g_free(tmp);
  if (ok) od_doc_set_modified(pv_doc(e->pv), FALSE);
  return ok;
}

static void canvas_drop(GtkWidget *w, GdkDragContext *ctx, int x, int y, GtkSelectionData *data, guint info, guint time, PdfEdit *e) {
  char **uris = gtk_selection_data_get_uris(data);
  char *path = uris && uris[0] ? g_filename_from_uri(uris[0], NULL, NULL) : NULL;
  gboolean done = FALSE;
  if (path && e->active && e->objs && gdk_pixbuf_get_file_info(path, NULL, NULL)) {
    double bx = x + gtk_adjustment_get_value(gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(w)));
    double by = y + gtk_adjustment_get_value(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(w)));
    double px, py;
    int page = pv_page_at(e->pv, bx, by, &px, &py);
    if (page < 0) page = this_page(e), px = py = -1;
    entry_close(e, TRUE);
    stamp_drop(e);
    if (e->tool != T_SELECT) set_tool(e, T_SELECT);
    done = pdfobj_insert_picture(e->objs, page, path, px, py);
    gtk_widget_grab_focus(w);
  } else if (path) {
    od_shell_open(gtk_widget_get_toplevel(w), path);
    done = TRUE;
  }
  g_free(path);
  g_strfreev(uris);
  gtk_drag_finish(ctx, done, FALSE, time);
}

void pdfedit_set_active(PdfEdit *e, gboolean active) {
  if (!active) entry_close(e, TRUE);
  if (active != e->active && e->objs) {
    GtkWidget *c = pv_canvas(e->pv);
    if (active) {
      gtk_drag_dest_set(c, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY);
      gtk_drag_dest_add_uri_targets(c);
      if (!e->drop_on) {
        e->drop_on = c;
        g_object_add_weak_pointer(G_OBJECT(c), (gpointer *)&e->drop_on);
        g_signal_connect(c, "drag-data-received", G_CALLBACK(canvas_drop), e);
      }
    } else gtk_drag_dest_unset(c);
  }
  e->active = active;
  if (!active) {
    e->dragging = FALSE;
    g_clear_object(&e->ghost);
    stamp_drop(e);
    pdfobj_drop(e->objs);
    pv_set_cursor(e->pv, NULL);
  }
  set_tool(e, active ? e->tool : T_SELECT);
  if (active) sync_history(e);
}

static void pages_clicked(GtkWidget *b, PdfEdit *e) {
  entry_close(e, TRUE);
  stamp_drop(e);
  pdfpages_show(e->pv);
}

static void ocr_clicked(GtkWidget *b, PdfEdit *e) {
  entry_close(e, TRUE);
  pv_ocr(e->pv);
}

GtkWidget *pdfedit_bar(PdfEdit *e) { return e->bar; }

static void insert_what(PdfEdit *e, const char *what) {
  entry_close(e, TRUE);
  stamp_drop(e);
  if (e->tool != T_SELECT) set_tool(e, T_SELECT);
  pdfobj_insert(e->objs, this_page(e), what);
}

static void insert_row(GtkWidget *row, PdfEdit *e) { insert_what(e, g_object_get_data(G_OBJECT(row), "pe-what")); }

static gboolean hollow;

static void insert_shape_clicked(GtkWidget *b, PdfEdit *e) {
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  const char *what = g_object_get_data(G_OBJECT(b), "pe-what");
  char *w = hollow && strcmp(what, "line") && strcmp(what, "arrow") ? g_strconcat("outline:", what, NULL) : g_strdup(what);
  insert_what(e, w);
  g_free(w);
}

static void hollow_picked(int i, gpointer data) { hollow = i == 1; }

static void label_class(GtkWidget *w, gpointer cls) {
  if (GTK_IS_LABEL(w)) gtk_style_context_add_class(gtk_widget_get_style_context(w), cls);
  else if (GTK_IS_CONTAINER(w)) gtk_container_foreach(GTK_CONTAINER(w), label_class, cls);
}

static GtkWidget *side_popover(GtkWidget *row) {
  GtkWidget *pop = gtk_widget_get_ancestor(row, GTK_TYPE_POPOVER);
  GtkWidget *b = pop ? gtk_popover_get_relative_to(GTK_POPOVER(pop)) : NULL;
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  if (!b) return NULL;
  GtkWidget *side = od_popover_new(b);
  GdkRectangle at;
  if (gtk_popover_get_pointing_to(GTK_POPOVER(pop), &at)) gtk_popover_set_pointing_to(GTK_POPOVER(side), &at);
  od_popover_once(side);
  return side;
}

static GtkWidget *caption(const char *text) {
  GtkWidget *cap = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(cap), 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(cap), "od-ins-cap");
  return cap;
}

#define TB_COLS 8
#define TB_ROWS 8
typedef struct { PdfEdit *e; int r, c; GtkWidget *label; } TableAsk;

static gboolean table_draw(GtkWidget *da, cairo_t *cr, TableAsk *t) {
  double u = od_ui(1), cell = 18 * u, gap = 3 * u;
  for (int r = 0; r < TB_ROWS; r++)
    for (int c = 0; c < TB_COLS; c++) {
      double x = c * (cell + gap) + .5, y = r * (cell + gap) + .5, rad = 3 * u;
      cairo_new_sub_path(cr);
      cairo_arc(cr, x + cell - 1 - rad, y + rad, rad, -G_PI / 2, 0);
      cairo_arc(cr, x + cell - 1 - rad, y + cell - 1 - rad, rad, 0, G_PI / 2);
      cairo_arc(cr, x + rad, y + cell - 1 - rad, rad, G_PI / 2, G_PI);
      cairo_arc(cr, x + rad, y + rad, rad, G_PI, 3 * G_PI / 2);
      cairo_close_path(cr);
      gboolean on = r < t->r && c < t->c;
      if (on) {
        guint32 a = od_accent() ? od_accent() : 0x007aff;
        cairo_set_source_rgba(cr, (a >> 16 & 255) / 255.0, (a >> 8 & 255) / 255.0, (a & 255) / 255.0, .28);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, (a >> 16 & 255) / 255.0, (a >> 8 & 255) / 255.0, (a & 255) / 255.0, .9);
      } else od_src(cr, .55, .45);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
    }
  return FALSE;
}

static gboolean table_motion(GtkWidget *da, GdkEventMotion *ev, TableAsk *t) {
  double step = 21 * od_ui(1);
  int c = CLAMP((int)(ev->x / step) + 1, 1, TB_COLS), r = CLAMP((int)(ev->y / step) + 1, 1, TB_ROWS);
  if (r != t->r || c != t->c) {
    t->r = r;
    t->c = c;
    char *s = g_strdup_printf("%d × %d", c, r);
    gtk_label_set_text(GTK_LABEL(t->label), s);
    g_free(s);
    gtk_widget_queue_draw(da);
  }
  return TRUE;
}

static gboolean table_release(GtkWidget *da, GdkEventButton *ev, TableAsk *t) {
  if (ev->button != 1 || t->r < 1) return FALSE;
  char what[32];
  g_snprintf(what, sizeof what, "table:%d:%d", t->r, t->c);
  GtkWidget *pop = gtk_widget_get_ancestor(da, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  insert_what(t->e, what);
  return TRUE;
}

static void table_row(GtkWidget *row, PdfEdit *e) {
  GtkWidget *side = side_popover(row);
  if (!side) return;
  GtkWidget *box = od_popover_box(side);
  TableAsk *t = g_new0(TableAsk, 1);
  t->e = e;
  t->r = 3;
  t->c = 3;
  gtk_box_pack_start(GTK_BOX(box), caption(_("Таблица")), FALSE, FALSE, 0);
  GtkWidget *da = gtk_drawing_area_new();
  double u = od_ui(1);
  gtk_widget_set_size_request(da, (int)(TB_COLS * 21 * u - 3 * u + 1), (int)(TB_ROWS * 21 * u - 3 * u + 1));
  gtk_widget_set_margin_start(da, 10);
  gtk_widget_set_margin_end(da, 10);
  gtk_widget_add_events(da, GDK_POINTER_MOTION_MASK | GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK);
  t->label = gtk_label_new("3 × 3");
  gtk_style_context_add_class(gtk_widget_get_style_context(t->label), "od-ins-cap");
  g_signal_connect(da, "draw", G_CALLBACK(table_draw), t);
  g_signal_connect(da, "motion-notify-event", G_CALLBACK(table_motion), t);
  g_signal_connect(da, "button-release-event", G_CALLBACK(table_release), t);
  g_object_set_data_full(G_OBJECT(da), "pe-table", t, g_free);
  gtk_box_pack_start(GTK_BOX(box), da, FALSE, FALSE, 4);
  gtk_box_pack_start(GTK_BOX(box), t->label, FALSE, FALSE, 0);
  gtk_widget_show_all(box);
  gtk_popover_popup(GTK_POPOVER(side));
}

static void icon_clicked(GtkWidget *b, PdfEdit *e) {
  char what[96];
  g_snprintf(what, sizeof what, "icon:%s", (const char *)g_object_get_data(G_OBJECT(b), "pe-icon"));
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  insert_what(e, what);
}

static gboolean element_draw(GtkWidget *da, cairo_t *cr, RsvgHandle *h) {
  GdkRGBA c;
  gtk_style_context_get_color(gtk_widget_get_style_context(da), gtk_widget_get_state_flags(da), &c);
  char css[64];
  g_snprintf(css, sizeof css, "svg{color:#%02x%02x%02x}", (int)(c.red * 255), (int)(c.green * 255), (int)(c.blue * 255));
  rsvg_handle_set_stylesheet(h, (const guint8 *)css, strlen(css), NULL);
  RsvgRectangle vp = {0, 0, gtk_widget_get_allocated_width(da), gtk_widget_get_allocated_height(da)};
  rsvg_handle_render_document(h, cr, &vp, NULL);
  return FALSE;
}

typedef struct { char *name, *words; GtkWidget *bt; } IconWord;
typedef struct { GArray *icons; GtkWidget *grid, *none; } IconFind;

static void icon_word_clear(gpointer p) { g_free(((IconWord *)p)->name); g_free(((IconWord *)p)->words); g_object_unref(((IconWord *)p)->bt); }
static void icon_find_free(gpointer p) { g_array_unref(((IconFind *)p)->icons); g_free(p); }

static char *icon_words(const char *table, const char *name) {
  char *base = g_str_has_suffix(name, "-filled") ? g_strndup(name, strlen(name) - 7) : g_strdup(name), *key = g_strconcat("\n", base, "\t", NULL);
  GString *s = g_string_new(" ");
  const char *at = strstr(table, key);
  if (at) {
    const char *from = at + strlen(key), *end = strchr(from, '\n');
    char *line = end ? g_strndup(from, end - from) : g_strdup(from), **v = g_strsplit(line, "\t", -1);
    int n = g_strv_length(v), lang = od_lang();
    if (n) g_string_append_printf(s, "%s ", v[0]);
    if (lang > 0 && lang < n) g_string_append_printf(s, "%s ", v[lang]);
    g_strfreev(v);
    g_free(line);
  }
  g_string_append(s, base);
  g_strdelimit(s->str, "-", ' ');
  char *fold = g_utf8_casefold(s->str, -1);
  g_string_free(s, TRUE);
  g_free(key);
  g_free(base);
  return fold;
}

static void icons_filter(GtkSearchEntry *en, IconFind *f) {
  char *q = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(en)), -1), **w = g_strsplit_set(g_strstrip(q), " ,-", -1);
  GList *l = gtk_container_get_children(GTK_CONTAINER(f->grid));
  for (GList *i = l; i; i = i->next) gtk_container_remove(GTK_CONTAINER(f->grid), i->data);
  g_list_free(l);
  int n = 0;
  for (guint i = 0; i < f->icons->len; i++) {
    IconWord *ic = &g_array_index(f->icons, IconWord, i);
    gboolean ok = TRUE;
    for (int k = 0; w[k] && ok; k++) {
      if (!*w[k]) continue;
      char *begin = g_strconcat(" ", w[k], NULL);
      ok = strstr(ic->words, begin) || (g_utf8_get_char(w[k]) >= 0x2e80 && strstr(ic->words, w[k]));
      g_free(begin);
    }
    if (!ok) continue;
    gtk_grid_attach(GTK_GRID(f->grid), ic->bt, n % 8, n / 8, 1, 1);
    n++;
  }
  gtk_widget_set_visible(f->none, !n);
  g_strfreev(w);
  g_free(q);
}

static void icons_enter(GtkEntry *en, IconFind *f) {
  GtkWidget *b = gtk_grid_get_child_at(GTK_GRID(f->grid), 0, 0);
  if (b && *gtk_entry_get_text(en)) gtk_button_clicked(GTK_BUTTON(b));
}

static void icons_row(GtkWidget *row, PdfEdit *e) {
  GtkWidget *side = side_popover(row);
  if (!side) return;
  GtkWidget *box = od_popover_box(side);
  GtkWidget *find = gtk_search_entry_new(), *none = caption(_("Ничего не найдено"));
  gtk_entry_set_placeholder_text(GTK_ENTRY(find), _("Найти значок"));
  gtk_widget_set_margin_start(find, 4);
  gtk_widget_set_margin_end(find, 4);
  gtk_widget_set_margin_bottom(find, 4);
  gtk_box_pack_start(GTK_BOX(box), find, FALSE, FALSE, 0);
  IconFind *f = g_new0(IconFind, 1);
  f->icons = g_array_new(FALSE, FALSE, sizeof(IconWord));
  g_array_set_clear_func(f->icons, icon_word_clear);
  f->none = none;
  g_object_set_data_full(G_OBJECT(side), "pe-find", f, icon_find_free);
  GBytes *tb = g_resources_lookup_data("/docs/elements/names.tsv", 0, NULL);
  char *table = tb ? g_strdup_printf("\n%.*s", (int)g_bytes_get_size(tb), (const char *)g_bytes_get_data(tb, NULL)) : g_strdup("");
  if (tb) g_bytes_unref(tb);
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL), *grid = gtk_grid_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(sw, -1, (int)(300 * od_ui(1)));
  gtk_style_context_add_class(gtk_widget_get_style_context(grid), "od-ins-shapes");
  gtk_grid_set_column_spacing(GTK_GRID(grid), 2);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
  gtk_widget_set_margin_start(grid, 4);
  gtk_widget_set_margin_end(grid, 12);
  GBytes *list = g_resources_lookup_data("/docs/elements/order.txt", 0, NULL);
  char *text = list ? g_strndup(g_bytes_get_data(list, NULL), g_bytes_get_size(list)) : g_strdup("");
  char **names = g_strsplit(text, "\n", -1);
  int px = (int)(22 * od_ui(1));
  for (int i = 0, n = 0; names[i]; i++) {
    char *path = g_strdup_printf("/docs/elements/%s.svg", names[i]);
    GBytes *b = *names[i] ? g_resources_lookup_data(path, 0, NULL) : NULL;
    RsvgHandle *h = b ? rsvg_handle_new_from_data(g_bytes_get_data(b, NULL), g_bytes_get_size(b), NULL) : NULL;
    if (b) g_bytes_unref(b);
    g_free(path);
    if (!h) continue;
    GtkWidget *bt = gtk_button_new(), *da = gtk_drawing_area_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(bt), "od-btn");
    gtk_widget_set_can_focus(bt, FALSE);
    gtk_widget_set_size_request(da, px, px);
    gtk_widget_set_halign(da, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(da, GTK_ALIGN_CENTER);
    g_signal_connect_data(da, "draw", G_CALLBACK(element_draw), h, (GClosureNotify)(void (*)(void))g_object_unref, 0);
    gtk_container_add(GTK_CONTAINER(bt), da);
    g_object_set_data_full(G_OBJECT(bt), "pe-icon", g_strdup(names[i]), g_free);
    g_signal_connect(bt, "clicked", G_CALLBACK(icon_clicked), e);
    gtk_grid_attach(GTK_GRID(grid), bt, n % 8, n / 8, 1, 1);
    IconWord w = {g_strdup(names[i]), icon_words(table, names[i]), g_object_ref(bt)};
    g_array_append_val(f->icons, w);
    n++;
  }
  f->grid = grid;
  g_free(table);
  g_strfreev(names);
  g_free(text);
  if (list) g_bytes_unref(list);
  gtk_container_add(GTK_CONTAINER(sw), grid);
  gtk_box_pack_start(GTK_BOX(box), sw, FALSE, FALSE, 2);
  gtk_widget_set_valign(grid, GTK_ALIGN_START);
  gtk_widget_set_halign(grid, GTK_ALIGN_START);
  gtk_widget_show_all(box);
  gtk_widget_set_no_show_all(none, TRUE);
  gtk_box_pack_start(GTK_BOX(box), none, FALSE, FALSE, 0);
  gtk_box_reorder_child(GTK_BOX(box), none, 1);
  g_signal_connect(find, "search-changed", G_CALLBACK(icons_filter), f);
  g_signal_connect(find, "activate", G_CALLBACK(icons_enter), f);
  int all;
  gtk_widget_get_preferred_width(sw, NULL, &all);
  gtk_widget_set_size_request(sw, all, (int)(300 * od_ui(1)));
  gtk_popover_popup(GTK_POPOVER(side));
  gtk_widget_grab_focus(find);
}

static gboolean bg_all(GtkWidget *w) { return gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(g_object_get_data(G_OBJECT(w), "pe-all"))); }

static void bg_set(GtkWidget *w, PdfEdit *e, const GdkRGBA *c, const char *path) {
  gboolean all = bg_all(w);
  GtkWidget *pop = gtk_widget_get_ancestor(w, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  entry_close(e, TRUE);
  pdfobj_set_background(e->objs, all ? -1 : this_page(e), c, path);
}

static void bg_swatch(GtkWidget *b, PdfEdit *e) {
  GdkRGBA c;
  gdk_rgba_parse(&c, g_object_get_data(G_OBJECT(b), "pe-color"));
  bg_set(b, e, &c, NULL);
}

static void bg_other(GtkWidget *row, PdfEdit *e) {
  gboolean all = bg_all(row);
  GtkWidget *canvas = g_object_ref(pv_canvas(e->pv)), *top = gtk_widget_get_toplevel(canvas);
  GtkWidget *d = gtk_color_chooser_dialog_new(_("Другой цвет"), GTK_WINDOW(top));
  gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(d), FALSE);
  gtk_button_set_label(GTK_BUTTON(gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_OK)), _("Выбрать"));
  gtk_button_set_label(GTK_BUTTON(gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL)), _("Отмена"));
  if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK && gtk_widget_is_toplevel(gtk_widget_get_toplevel(canvas))) {
    GdkRGBA c;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(d), &c);
    gtk_widget_destroy(d);
    entry_close(e, TRUE);
    pdfobj_set_background(e->objs, all ? -1 : this_page(e), &c, NULL);
  } else gtk_widget_destroy(d);
  g_object_unref(canvas);
}

static void bg_picture(GtkWidget *row, PdfEdit *e) {
  gboolean all = bg_all(row);
  GtkWidget *top = gtk_widget_get_toplevel(pv_canvas(e->pv));
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Картинка для фона"), GTK_WINDOW(top), GTK_FILE_CHOOSER_ACTION_OPEN, _("Открыть"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Изображение"));
  gtk_file_filter_add_pixbuf_formats(f);
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) {
    char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
    entry_close(e, TRUE);
    if (path) pdfobj_set_background(e->objs, all ? -1 : this_page(e), NULL, path);
    g_free(path);
  }
  g_object_unref(n);
}

static void bg_none(GtkWidget *row, PdfEdit *e) { bg_set(row, e, NULL, NULL); }

static gboolean swatch_draw(GtkWidget *da, cairo_t *cr, gpointer data) {
  GdkRGBA c;
  gdk_rgba_parse(&c, data);
  double W = gtk_widget_get_allocated_width(da), H = gtk_widget_get_allocated_height(da), r = MIN(W, H) / 2 - 1;
  cairo_arc(cr, W / 2, H / 2, r, 0, 2 * G_PI);
  gdk_cairo_set_source_rgba(cr, &c);
  cairo_fill_preserve(cr);
  od_src(cr, .55, .5);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  return FALSE;
}

static void background_row(GtkWidget *row, PdfEdit *e) {
  GtkWidget *side = side_popover(row);
  if (!side) return;
  GtkWidget *box = od_popover_box(side);
  gtk_box_pack_start(GTK_BOX(box), caption(_("Фон страницы")), FALSE, FALSE, 0);
  static const char *colors[] = {"#ffffff", "#f3f4f6", "#fdf6e3", "#fde2e4", "#e2f0cb", "#dbeafe", "#ede9fe", "#fff1c1",
                                 "#1f2a44", "#2b211c", "#0f172a", "#111111", "#ff6b4a", "#4f6bed", "#16a34a", "#c9a227"};
  GtkWidget *all = gtk_check_button_new_with_label(_("Для всех страниц"));
  od_css_add("checkbutton.od-tick { color: #ececec; }"
             "checkbutton.od-tick check { background: transparent; background-image: none; border: 2px solid #6a6a6a; border-radius: 5px; box-shadow: none;"
             " min-width: 14px; min-height: 14px; margin: 0 8px 0 0; color: transparent; }"
             "checkbutton.od-tick:hover check { border-color: #a0a0a0; }"
             "checkbutton.od-tick check:checked { background: #f2f2f2; border-color: #f2f2f2; color: #000; }");
  gtk_style_context_add_class(gtk_widget_get_style_context(all), "od-tick");
  GtkWidget *grid = gtk_grid_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(grid), "od-ins-shapes");
  gtk_grid_set_column_spacing(GTK_GRID(grid), 2);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
  gtk_widget_set_margin_start(grid, 4);
  gtk_widget_set_margin_end(grid, 4);
  for (guint i = 0; i < G_N_ELEMENTS(colors); i++) {
    GtkWidget *b = gtk_button_new(), *da = gtk_drawing_area_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-btn");
    gtk_widget_set_can_focus(b, FALSE);
    gtk_widget_set_size_request(da, (int)(20 * od_ui(1)), (int)(20 * od_ui(1)));
    g_signal_connect(da, "draw", G_CALLBACK(swatch_draw), (gpointer)colors[i]);
    gtk_container_add(GTK_CONTAINER(b), da);
    g_object_set_data(G_OBJECT(b), "pe-color", (gpointer)colors[i]);
    g_object_set_data(G_OBJECT(b), "pe-all", all);
    g_signal_connect(b, "clicked", G_CALLBACK(bg_swatch), e);
    gtk_grid_attach(GTK_GRID(grid), b, i % 8, i / 8, 1, 1);
  }
  gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
  od_popover_add_separator(side);
  struct { const char *icon, *label; GCallback cb; } rows[] = {
    {"palette", N_("Другой цвет…"), G_CALLBACK(bg_other)}, {"photo", N_("Картинка…"), G_CALLBACK(bg_picture)}, {"x", N_("Без фона"), G_CALLBACK(bg_none)}};
  for (guint i = 0; i < G_N_ELEMENTS(rows); i++) {
    GtkWidget *r = od_menu_row_new(rows[i].icon, _(rows[i].label), NULL);
    g_object_set_data(G_OBJECT(r), "pe-all", all);
    od_popover_add_row(side, r, rows[i].cb, e);
  }
  od_popover_add_separator(side);
  gtk_widget_set_margin_start(all, 10);
  gtk_widget_set_margin_end(all, 10);
  gtk_box_pack_start(GTK_BOX(box), all, FALSE, FALSE, 4);
  gtk_widget_show_all(box);
  gtk_popover_popup(GTK_POPOVER(side));
}

static GtkWidget *insert_button(PdfEdit *e) {
  od_css_add("popover.od-popover button.od-row label.od-ins-h1 { font-size: 18px; font-weight: 700; }"
             "popover.od-popover button.od-row label.od-ins-h2 { font-size: 15px; font-weight: 600; }"
             "popover.od-popover label.od-ins-cap { font-size: 12px; font-weight: 600; color: #8a8a8a; margin: 2px 10px 4px 10px; }"
             "popover.od-popover .od-ins-shapes button.od-btn { min-height: 34px; min-width: 34px; border-radius: 7px; }");
  GtkWidget *pop, *b = od_menu_button_new("square-plus", _("Вставить"), &pop);
  GtkWidget *icon = od_button_get_icon(b);
  if (icon) gtk_style_context_add_class(gtk_widget_get_style_context(icon), "od-blue");
  static const struct { const char *what, *icon, *label, *cls; } texts[] = {
    {"title", "h-1", N_("Заголовок"), "od-ins-h1"}, {"subtitle", "h-2", N_("Подзаголовок"), "od-ins-h2"}, {"body", "letter-t", N_("Текст"), NULL}};
  for (guint i = 0; i < G_N_ELEMENTS(texts); i++) {
    GtkWidget *row = od_menu_row_new(texts[i].icon, _(texts[i].label), NULL);
    if (texts[i].cls) label_class(row, (gpointer)texts[i].cls);
    g_object_set_data(G_OBJECT(row), "pe-what", (gpointer)texts[i].what);
    od_popover_add_row(pop, row, G_CALLBACK(insert_row), e);
  }
  static const struct { const char *what, *icon, *label; } pics[] = {
    {"picture", "photo-plus", N_("Картинка…")}, {"frame-round", "frame", N_("Фото в рамке…")}, {"frame-circle", "circle-dashed", N_("Фото в круге…")}};
  for (guint i = 0; i < G_N_ELEMENTS(pics); i++) {
    GtkWidget *row = od_menu_row_new(pics[i].icon, _(pics[i].label), NULL);
    g_object_set_data(G_OBJECT(row), "pe-what", (gpointer)pics[i].what);
    od_popover_add_row(pop, row, G_CALLBACK(insert_row), e);
  }
  od_popover_add_separator(pop);
  struct { const char *icon, *label; GCallback cb; } more[] = {
    {"table", N_("Таблица…"), G_CALLBACK(table_row)}, {"icons", N_("Значок…"), G_CALLBACK(icons_row)},
    {"layout-board", N_("Фон страницы…"), G_CALLBACK(background_row)}};
  for (guint i = 0; i < G_N_ELEMENTS(more); i++) od_popover_add_row(pop, od_menu_row_new(more[i].icon, _(more[i].label), NULL), more[i].cb, e);
  od_popover_add_separator(pop);
  GtkWidget *box = od_popover_box(pop), *cap = gtk_label_new(_("Фигуры"));
  gtk_label_set_xalign(GTK_LABEL(cap), 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(cap), "od-ins-cap");
  gtk_box_pack_start(GTK_BOX(box), cap, FALSE, FALSE, 0);
  static const struct { const char *what, *icon; } shapes[] = {
    {"rect", "square"}, {"roundRect", "square-rounded"}, {"ellipse", "circle"}, {"triangle", "triangle"}, {"diamond", "rhombus"},
    {"star5", "star"}, {"rightArrow", "arrow-big-right"}, {"line", "line"}, {"arrow", "arrow-narrow-right"}};
  GtkWidget *grid = gtk_grid_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(grid), "od-ins-shapes");
  gtk_grid_set_column_spacing(GTK_GRID(grid), 2);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
  gtk_widget_set_margin_start(grid, 4);
  gtk_widget_set_margin_end(grid, 4);
  const char *const kinds[] = {_("С заливкой"), _("Только контур")};
  GtkWidget *seg = od_segment_new(kinds, 2, hollow, hollow_picked, NULL);
  gtk_widget_set_halign(seg, GTK_ALIGN_START);
  gtk_widget_set_margin_start(seg, 4);
  gtk_widget_set_margin_bottom(seg, 4);
  gtk_box_pack_start(GTK_BOX(box), seg, FALSE, FALSE, 0);
  for (guint i = 0; i < G_N_ELEMENTS(shapes); i++) {
    GtkWidget *sb = od_button_new(shapes[i].icon, OD_ICON_EDIT);
    g_object_set_data(G_OBJECT(sb), "pe-what", (gpointer)shapes[i].what);
    g_signal_connect(sb, "clicked", G_CALLBACK(insert_shape_clicked), e);
    gtk_grid_attach(GTK_GRID(grid), sb, i % 5, i / 5, 1, 1);
  }
  gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
  gtk_widget_show_all(box);
  return b;
}

static void page_menu(PdfEdit *e, GdkEventButton *ev) {
  stamp_drop(e);
  if (pdfobj_menu(e->objs, ev)) return;
  GtkWidget *canvas = pv_canvas(e->pv), *pop = od_popover_new(canvas);
  double x = ev->x - gtk_adjustment_get_value(gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(canvas)));
  double y = ev->y - gtk_adjustment_get_value(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(canvas)));
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &(GdkRectangle){(int)x, (int)y, 1, 1});
  pdfobj_page_rows(e->objs, pop);
  od_popover_add_row(pop, od_menu_row_new("layout-board", _("Фон страницы…"), NULL), G_CALLBACK(background_row), e);
  od_popover_add_separator(pop);
  pages_rows(pop, e);
  gtk_widget_show_all(od_popover_box(pop));
  od_popover_once(pop);
  gtk_popover_popup(GTK_POPOVER(pop));
}

PdfEdit *pdfedit_new(PageView *pv) {
  PdfEdit *e = g_new0(PdfEdit, 1);
  e->pv = pv;
  e->src = pv_src(pv);
  e->mu = mu_impl(e->src);
  e->stroke = g_array_new(FALSE, FALSE, sizeof(fz_point));
  e->pen_width = 3;
  e->hover_page = -1;
  gdk_rgba_parse(&e->colors[T_MARKER], "#ffe100");
  gdk_rgba_parse(&e->colors[T_PEN], "#007aff");
  gdk_rgba_parse(&e->colors[T_TEXT], "#202124");
  gdk_rgba_parse(&e->colors[T_NOTE], "#ffc800");
  e->mark_colors[MS_HIGHLIGHT] = e->colors[T_MARKER];
  gdk_rgba_parse(&e->mark_colors[MS_UNDERLINE], "#1a73e8");
  gdk_rgba_parse(&e->mark_colors[MS_STRIKE], "#e53935");
  e->tips = g_array_new(FALSE, FALSE, sizeof(Tip));
  g_array_set_clear_func(e->tips, tip_clear);
  e->tips_page = e->tip_page = -1;
  e->objs = pdfobj_new(pv);
  g_mutex_lock(&e->src->lock);
  fz_try(e->mu->ctx) pdf_enable_journal(e->mu->ctx, e->mu->pdf);
  fz_catch(e->mu->ctx) {}
  g_mutex_unlock(&e->src->lock);

  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  e->bar = bar;
  e->undo = od_button_new("arrow-back-up", OD_ICON_EDIT);
  e->redo = od_button_new("arrow-forward-up", OD_ICON_EDIT);
  g_signal_connect(e->undo, "clicked", G_CALLBACK(on_undo), e);
  g_signal_connect(e->redo, "clicked", G_CALLBACK(on_redo), e);
  gtk_box_pack_start(GTK_BOX(bar), e->undo, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(bar), e->redo, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
  if (e->objs) {
    gtk_box_pack_start(GTK_BOX(bar), insert_button(e), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
  }
  for (int i = 0; i < T_COUNT; i++) {
    e->tools[i] = od_toggle_new_with_label(tool_icons[i], _(tool_labels[i]));
    g_signal_connect(e->tools[i], "toggled", G_CALLBACK(tool_toggled), e);
    gtk_box_pack_start(GTK_BOX(bar), e->tools[i], FALSE, FALSE, 0);
  }
  GtkWidget *sign = od_button_new_with_label("signature", _("Подпись"));
  g_signal_connect(sign, "clicked", G_CALLBACK(sign_clicked), e);
  gtk_box_pack_start(GTK_BOX(bar), sign, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
  e->color = od_color_button_new("palette", &e->colors[T_PEN], FALSE, color_picked, e);
  gtk_box_pack_start(GTK_BOX(bar), e->color, FALSE, FALSE, 0);
  const char *widths[] = {_("Тонкое"), _("Среднее"), _("Толстое")};
  e->width = od_dropdown_new(widths, 3, 1, width_picked, e);
  gtk_box_pack_start(GTK_BOX(bar), e->width, FALSE, FALSE, 0);
  const char *styles[] = {_("Выделение"), _("Подчёркивание"), _("Зачёркивание")};
  e->mstyle = od_dropdown_new(styles, MS_COUNT, MS_HIGHLIGHT, mstyle_picked, e);
  gtk_widget_set_size_request(e->mstyle, od_ui(140), -1);
  gtk_box_pack_start(GTK_BOX(bar), e->mstyle, FALSE, FALSE, 0);
  e->size = od_stepper_new(12, 4, 144, size_picked, e);
  gtk_widget_set_margin_start(e->size, 4);
  gtk_widget_set_valign(e->size, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(bar), e->size, FALSE, FALSE, 0);
  GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_pack_start(GTK_BOX(bar), spacer, TRUE, TRUE, 0);
  GtkWidget *ocr = od_button_new_with_label("text-recognition", _("Распознать текст"));
  g_signal_connect(ocr, "clicked", G_CALLBACK(ocr_clicked), e);
  gtk_box_pack_start(GTK_BOX(bar), ocr, FALSE, FALSE, 0);
  GtkWidget *pop, *pages = od_menu_button_new("files", _("Страницы"), &pop);
  pages_rows(pop, e);
  od_popover_add_separator(pop);
  od_popover_add_row(pop, od_menu_row_new("layout-grid", _("Все страницы…"), NULL), G_CALLBACK(pages_clicked), e);
  gtk_box_pack_start(GTK_BOX(bar), pages, FALSE, FALSE, 0);
  GtkWidget *rot = od_menu_button_new("rotate-clockwise", _("Повернуть"), &pop);
  od_popover_add_row(pop, od_menu_row_new("rotate-clockwise", _("Повернуть вправо"), NULL), G_CALLBACK(rotate_right), e);
  od_popover_add_row(pop, od_menu_row_new("rotate", _("Повернуть влево"), NULL), G_CALLBACK(rotate_left), e);
  od_popover_add_row(pop, od_menu_row_new("refresh", _("Перевернуть на 180°"), NULL), G_CALLBACK(rotate_half), e);
  od_popover_add_separator(pop);
  od_popover_add_row(pop, od_menu_row_new("rotate-clockwise", _("Все страницы вправо"), NULL), G_CALLBACK(all_right), e);
  od_popover_add_row(pop, od_menu_row_new("rotate", _("Все страницы влево"), NULL), G_CALLBACK(all_left), e);
  od_popover_add_row(pop, od_menu_row_new("rectangle-vertical", _("Все страницы книжные"), NULL), G_CALLBACK(all_portrait), e);
  od_popover_add_row(pop, od_menu_row_new("rectangle", _("Все страницы альбомные"), NULL), G_CALLBACK(all_landscape), e);
  gtk_box_pack_start(GTK_BOX(bar), rot, FALSE, FALSE, 0);
  gtk_widget_show_all(bar);
  set_tool(e, T_SELECT);
  return e;
}

void pdfedit_free(PdfEdit *e) {
  if (!e) return;
  if (e->drop_on) {
    g_signal_handlers_disconnect_by_func(e->drop_on, canvas_drop, e);
    g_object_remove_weak_pointer(G_OBJECT(e->drop_on), (gpointer *)&e->drop_on);
  }
  pdfobj_free(e->objs);
  g_array_free(e->stroke, TRUE);
  g_array_unref(e->tips);
  g_free(e->tip_text);
  g_clear_object(&e->ghost);
  g_clear_pointer(&e->st_look, cairo_surface_destroy);
  g_free(e);
}
