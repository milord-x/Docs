#include "pdf-new.h"
#include "i18n.h"
#include "pdf-sign.h"
#include "slides/pdf-edit.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include <math.h>
#include <mupdf/fitz.h>
#include <mupdf/pdf.h>

#define MM (72 / 25.4)

typedef struct { const char *name, *dims; double w, h; } Size;

static const Size sizes[] = {
  {"A4", "210 × 297 mm", 210 * MM, 297 * MM},
  {"A5", "148 × 210 mm", 148 * MM, 210 * MM},
  {"Letter", "8.5 × 11 in", 612, 792},
  {N_("Плакат A3"), "297 × 420 mm", 297 * MM, 420 * MM},
  {N_("Пост 1:1"), "1080 × 1080 px", 810, 810},
  {N_("История 9:16"), "1080 × 1920 px", 810, 1440},
  {N_("Слайд 16:9"), "1920 × 1080 px", 960, 540},
  {N_("Свой размер"), NULL, 0, 0},
};
#define N_SIZES ((int)G_N_ELEMENTS(sizes))
#define CUSTOM (N_SIZES - 1)

typedef struct {
  GtkWidget *dialog, *cards[G_N_ELEMENTS(sizes)], *turn, *custom, *cw, *ch;
  GPtrArray *looks;
  int chosen, landscape;
  gboolean low;
  int pattern;
  gboolean busy;
} Ask;

static void page_size(Ask *a, double *w, double *h) {
  if (a->chosen == CUSTOM) {
    *w = od_stepper_get_value(a->cw) * MM;
    *h = od_stepper_get_value(a->ch) * MM;
    return;
  }
  *w = sizes[a->chosen].w;
  *h = sizes[a->chosen].h;
  if (a->landscape >= 0 && fabs(*w - *h) > 0.5 && (a->landscape == 1) != (*w > *h)) { double t = *w; *w = *h; *h = t; }
}

static gboolean card_draw(GtkWidget *da, cairo_t *cr, Ask *a) {
  int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "pn-index"));
  double W = gtk_widget_get_allocated_width(da), H = gtk_widget_get_allocated_height(da), w, h;
  if (i == CUSTOM) { w = 3; h = 2; }
  else {
    w = sizes[i].w;
    h = sizes[i].h;
    if (i == a->chosen) { double cw, chh; page_size(a, &cw, &chh); w = cw; h = chh; }
  }
  double k = MIN((W - 4) / w, (H - 4) / h), pw = round(w * k), ph = round(h * k), x = round((W - pw) / 2) + .5, y = round((H - ph) / 2) + .5;
  if (i == CUSTOM) {
    cairo_rectangle(cr, x, y, pw - 1, ph - 1);
    od_src(cr, 1, .06);
    cairo_fill_preserve(cr);
    double d[] = {3, 3};
    cairo_set_dash(cr, d, 2, 0);
    od_src(cr, .55, 1);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    return FALSE;
  }
  cairo_rectangle(cr, x, y, pw - 1, ph - 1);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  od_src(cr, .55, od_theme_light() ? .9 : .5);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  cairo_set_source_rgb(cr, .82, .84, .88);
  double m = MAX(3, pw * .14), lh = MAX(2, ph * .06);
  for (int l = 0; l < 4 && y + m + l * lh * 2 + lh < y + ph - m; l++) {
    cairo_rectangle(cr, x + m, y + m + l * lh * 2, (pw - 2 * m) * (l == 0 ? .6 : l == 3 ? .7 : 1), lh * .8);
    cairo_fill(cr);
  }
  return FALSE;
}

static gboolean look_draw(GtkWidget *da, cairo_t *cr, Ask *a) {
  int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(da), "pn-index"));
  double W = gtk_widget_get_allocated_width(da), H = gtk_widget_get_allocated_height(da), w, h;
  page_size(a, &w, &h);
  if (!(w >= 20 && h >= 20)) { w = 595; h = 842; }
  double k = MIN((W - 4) / w, (H - 4) / h), pw = round(w * k), ph = round(h * k), x = round((W - pw) / 2), y = round((H - ph) / 2);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, pw / w, ph / h);
  sl_pdf_template_draw(cr, i, w, h);
  cairo_restore(cr);
  cairo_rectangle(cr, x + .5, y + .5, pw - 1, ph - 1);
  od_src(cr, .55, od_theme_light() ? .9 : .5);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  return FALSE;
}

static void look_toggled(GtkToggleButton *b, Ask *a) {
  if (!gtk_toggle_button_get_active(b)) {
    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pn-index")) == a->pattern) gtk_toggle_button_set_active(b, TRUE);
    return;
  }
  a->pattern = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pn-index"));
  for (guint i = 0; i < a->looks->len; i++)
    if ((int)i != a->pattern) gtk_toggle_button_set_active(a->looks->pdata[i], FALSE);
}

static void pn_sync(Ask *a) {
  for (guint i = 0; a->looks && i < a->looks->len; i++) gtk_widget_queue_draw(a->looks->pdata[i]);
  for (int i = 0; i < N_SIZES; i++) {
    g_signal_handlers_block_matched(a->cards[i], G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, a);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(a->cards[i]), i == a->chosen);
    g_signal_handlers_unblock_matched(a->cards[i], G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, a);
    gtk_widget_queue_draw(a->cards[i]);
  }
  double w, h;
  page_size(a, &w, &h);
  GList *kids = gtk_container_get_children(GTK_CONTAINER(a->turn));
  a->busy = TRUE;
  for (GList *l = kids; l; l = l->next)
    if (GPOINTER_TO_INT(g_object_get_data(l->data, "od-i")) == (w > h + 0.5)) gtk_toggle_button_set_active(l->data, TRUE);
  a->busy = FALSE;
  g_list_free(kids);
  gboolean square = a->chosen != CUSTOM && fabs(sizes[a->chosen].w - sizes[a->chosen].h) < 0.5;
  gtk_widget_set_sensitive(a->turn, a->chosen != CUSTOM && !square);
  gtk_widget_set_visible(a->custom, a->chosen == CUSTOM);
}

static void card_toggled(GtkToggleButton *b, Ask *a) {
  a->chosen = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pn-index"));
  a->landscape = -1;
  pn_sync(a);
}

static void turn_picked(int i, gpointer data) {
  Ask *a = data;
  if (a->busy) return;
  a->landscape = i;
  pn_sync(a);
}

static GtkWidget *label(const char *text, const char *cls) {
  GtkWidget *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  if (cls) gtk_style_context_add_class(gtk_widget_get_style_context(l), cls);
  return l;
}

static GtkWidget *card(Ask *a, int i) {
  GtkWidget *b = gtk_toggle_button_new();
  gtk_widget_set_can_focus(b, FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-size-card");
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4), *da = gtk_drawing_area_new();
  gtk_widget_set_size_request(da, 76, a->low ? 34 : 58);
  g_object_set_data(G_OBJECT(da), "pn-index", GINT_TO_POINTER(i));
  g_signal_connect(da, "draw", G_CALLBACK(card_draw), a);
  gtk_box_pack_start(GTK_BOX(v), da, FALSE, FALSE, 0);
  GtkWidget *n = label(_(sizes[i].name), "od-size-name"), *d = label(sizes[i].dims ? sizes[i].dims : _("в миллиметрах"), "od-size-dims");
  gtk_label_set_xalign(GTK_LABEL(n), .5);
  gtk_label_set_xalign(GTK_LABEL(d), .5);
  gtk_box_pack_start(GTK_BOX(v), n, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), d, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(b), v);
  g_object_set_data(G_OBJECT(b), "pn-index", GINT_TO_POINTER(i));
  g_signal_connect(b, "toggled", G_CALLBACK(card_toggled), a);
  return b;
}

static void custom_changed(GtkWidget *st, double v, gpointer data) {
  Ask *a = data;
  gtk_widget_queue_draw(a->cards[CUSTOM]);
  for (guint i = 0; a->looks && i < a->looks->len; i++) gtk_widget_queue_draw(a->looks->pdata[i]);
}

static GtkWidget *look(Ask *a, int i) {
  GtkWidget *b = gtk_toggle_button_new();
  gtk_widget_set_can_focus(b, FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-size-card");
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4), *da = gtk_drawing_area_new();
  gtk_widget_set_size_request(da, 76, a->low ? 42 : 62);
  g_object_set_data(G_OBJECT(da), "pn-index", GINT_TO_POINTER(i));
  g_signal_connect(da, "draw", G_CALLBACK(look_draw), a);
  gtk_box_pack_start(GTK_BOX(v), da, FALSE, FALSE, 0);
  GtkWidget *n = label(sl_pdf_template_name(i), "od-size-name");
  gtk_label_set_xalign(GTK_LABEL(n), .5);
  gtk_label_set_ellipsize(GTK_LABEL(n), PANGO_ELLIPSIZE_END);
  gtk_box_pack_start(GTK_BOX(v), n, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(b), v);
  g_object_set_data(G_OBJECT(b), "pn-index", GINT_TO_POINTER(i));
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), i == 0);
  g_signal_connect(b, "toggled", G_CALLBACK(look_toggled), a);
  return b;
}

GBytes *pdfnew_ask(GtkWidget *parent) {
  od_css_add("dialog.od-dialog button.od-size-card { background: #141414; background-image: none; border: 1px solid #2a2a2a; border-radius: 12px;"
             " padding: 9px 7px 8px 7px; box-shadow: none; min-width: 104px; }"
             "dialog.od-dialog button.od-size-card:hover { background: #1b1b1b; border-color: #3a3a3a; }"
             "dialog.od-dialog button.od-size-card:checked { background: rgba(30,144,255,.14); border-color: #2e9bff; }"
             "dialog.od-dialog button.od-size-card label.od-size-name { font-size: 13px; font-weight: 700; }"
             "dialog.od-dialog button.od-size-card label.od-size-dims { font-size: 11px; color: #8f8f8f; }"
             "dialog.od-dialog label.od-pn-cap { font-size: 13px; font-weight: 700; color: #bdbdbd; }");
  Ask a = {.chosen = 0, .landscape = -1};
  GdkWindow *pw = parent ? gtk_widget_get_window(gtk_widget_get_toplevel(parent)) : NULL;
  if (pw) {
    GdkRectangle area;
    gdk_monitor_get_workarea(gdk_display_get_monitor_at_window(gdk_window_get_display(pw), pw), &area);
    a.low = area.height < 860;
  }
  const char *labels[] = {_("Создать"), _("Отмена")};
  GtkWidget *v;
  a.dialog = od_dialog_open(parent, _("Новый PDF"), _("Выберите размер страницы и шаблон. Всё на странице можно менять в самом документе."), &v, labels, 2);
  gtk_box_pack_start(GTK_BOX(v), label(_("Размер страницы"), "od-pn-cap"), FALSE, FALSE, 6);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
  gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
  for (int i = 0; i < N_SIZES; i++) {
    a.cards[i] = card(&a, i);
    gtk_grid_attach(GTK_GRID(grid), a.cards[i], i % 4, i / 4, 1, 1);
  }
  gtk_box_pack_start(GTK_BOX(v), grid, FALSE, FALSE, 2);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  const char *turns[] = {_("Книжная"), _("Альбомная")};
  a.turn = od_segment_new(turns, 2, 0, turn_picked, &a);
  gtk_box_pack_start(GTK_BOX(row), a.turn, FALSE, FALSE, 0);
  a.custom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  a.cw = od_stepper_new(210, 20, 5000, custom_changed, &a);
  a.ch = od_stepper_new(297, 20, 5000, custom_changed, &a);
  gtk_box_pack_start(GTK_BOX(a.custom), label(_("Ширина, мм"), "od-dialog-body"), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(a.custom), a.cw, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(a.custom), label(_("Высота, мм"), "od-dialog-body"), FALSE, FALSE, 6);
  gtk_box_pack_start(GTK_BOX(a.custom), a.ch, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(row), a.custom, FALSE, FALSE, 0);
  gtk_widget_set_no_show_all(a.custom, TRUE);
  gtk_widget_show_all(a.custom);
  gtk_box_pack_start(GTK_BOX(v), row, FALSE, FALSE, 10);
  int nt = sl_pdf_template_count();
  if (nt > 1) {
    a.looks = g_ptr_array_new();
    gtk_box_pack_start(GTK_BOX(v), label(_("Шаблон"), "od-pn-cap"), FALSE, FALSE, 6);
    GtkWidget *tg = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(tg), 10);
    gtk_grid_set_row_spacing(GTK_GRID(tg), 10);
    gtk_grid_set_column_homogeneous(GTK_GRID(tg), TRUE);
    for (int i = 0; i < nt; i++) {
      GtkWidget *c = look(&a, i);
      g_ptr_array_add(a.looks, c);
      gtk_grid_attach(GTK_GRID(tg), c, i % 4, i / 4, 1, 1);
    }
    gtk_box_pack_start(GTK_BOX(v), tg, FALSE, FALSE, 2);
  }
  gtk_widget_show_all(a.dialog);
  pn_sync(&a);
  GBytes *out = NULL;
  if (pdf_dialog_run(a.dialog) == 0) {
    double w, h;
    page_size(&a, &w, &h);
    if (a.pattern > 0) out = sl_pdf_template_new(a.pattern, w, h);
    if (!out) out = pdfnew_blank(w, h, 1);
  }
  gtk_widget_destroy(a.dialog);
  if (a.looks) g_ptr_array_unref(a.looks);
  return out;
}

GBytes *pdfnew_blank(double w, double h, int pages) {
  if (!(w >= 20 && h >= 20 && w <= 14400 && h <= 14400) || pages < 1 || pages > 1000) return NULL;
  fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_UNLIMITED);
  if (!ctx) return NULL;
  pdf_document *doc = NULL;
  fz_buffer *buf = NULL, *empty = NULL;
  fz_output *out = NULL;
  pdf_obj *res = NULL, *page = NULL;
  GBytes *r = NULL;
  fz_var(doc); fz_var(buf); fz_var(empty); fz_var(out); fz_var(res); fz_var(page); fz_var(r);
  fz_try(ctx) {
    doc = pdf_create_document(ctx);
    empty = fz_new_buffer(ctx, 1);
    for (int i = 0; i < pages; i++) {
      res = pdf_new_dict(ctx, doc, 1);
      page = pdf_add_page(ctx, doc, fz_make_rect(0, 0, (float)w, (float)h), 0, res, empty);
      pdf_insert_page(ctx, doc, -1, page);
      pdf_drop_obj(ctx, page);
      page = NULL;
      pdf_drop_obj(ctx, res);
      res = NULL;
    }
    pdf_obj *info = pdf_dict_put_dict(ctx, pdf_trailer(ctx, doc), PDF_NAME(Info), 2);
    pdf_dict_put_text_string(ctx, info, PDF_NAME(Producer), "Docs");
    buf = fz_new_buffer(ctx, 4096);
    out = fz_new_output_with_buffer(ctx, buf);
    pdf_write_options opts = pdf_default_write_options;
    opts.do_compress = 1;
    pdf_write_document(ctx, doc, out, &opts);
    fz_close_output(ctx, out);
    unsigned char *d;
    size_t n = fz_buffer_storage(ctx, buf, &d);
    r = g_bytes_new(d, n);
  } fz_always(ctx) {
    fz_drop_output(ctx, out);
    fz_drop_buffer(ctx, buf);
    fz_drop_buffer(ctx, empty);
    pdf_drop_obj(ctx, page);
    pdf_drop_obj(ctx, res);
    pdf_drop_document(ctx, doc);
  } fz_catch(ctx) r = NULL;
  fz_drop_context(ctx);
  return r;
}
