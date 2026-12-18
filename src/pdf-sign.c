#include "pixel/figure.h"
#include "pdf-sign.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>

#define BOARD_W 460
#define BOARD_H 170

typedef struct { GMainLoop *loop; int result; } Run;

void pdf_dialog_end(GtkWidget *d, int result) {
  Run *r = g_object_get_data(G_OBJECT(d), "od-run");
  if (!r) return;
  r->result = result;
  g_main_loop_quit(r->loop);
}

static void run_button(GtkWidget *b, GtkWidget *d) { pdf_dialog_end(d, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-resp"))); }
static gboolean run_delete(GtkWidget *d, GdkEvent *e, gpointer x) { pdf_dialog_end(d, -1); return TRUE; }
static void run_gone(GtkWidget *d, gpointer x) { pdf_dialog_end(d, -1); }
static gboolean run_key(GtkWidget *d, GdkEventKey *e, gpointer x) {
  if (e->keyval == GDK_KEY_Escape) { pdf_dialog_end(d, -1); return TRUE; }
  GtkWidget *f = gtk_window_get_focus(GTK_WINDOW(d)), *ok = pdf_dialog_button(d, 0);
  if ((e->keyval != GDK_KEY_Return && e->keyval != GDK_KEY_KP_Enter) || !ok || !gtk_widget_is_sensitive(ok) || !gtk_widget_get_visible(ok)) return FALSE;
  if (f && ((GTK_IS_BUTTON(f) && !GTK_IS_TOGGLE_BUTTON(f)) || GTK_IS_ENTRY(f))) return FALSE;
  pdf_dialog_end(d, 0);
  return TRUE;
}

GtkWidget *pdf_dialog_button(GtkWidget *d, int index) {
  GList *l = gtk_container_get_children(GTK_CONTAINER(g_object_get_data(G_OBJECT(d), "od-bar")));
  GtkWidget *b = NULL;
  for (GList *i = l; i; i = i->next) if (GPOINTER_TO_INT(g_object_get_data(i->data, "od-resp")) == index && GTK_IS_BUTTON(i->data)) b = i->data;
  g_list_free(l);
  return b;
}

int pdf_dialog_run(GtkWidget *d) {
  if (od_quiet) return -1;
  Run r = {g_main_loop_new(NULL, FALSE), -1};
  if (!g_object_get_data(G_OBJECT(d), "od-wired")) {
    g_object_set_data(G_OBJECT(d), "od-wired", d);
    for (int i = 0; i < 4; i++) {
      GtkWidget *b = pdf_dialog_button(d, i);
      if (!b) continue;
      g_signal_handlers_disconnect_matched(b, G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, d);
      g_signal_connect(b, "clicked", G_CALLBACK(run_button), d);
    }
    g_signal_connect(d, "delete-event", G_CALLBACK(run_delete), NULL);
    g_signal_connect(d, "key-press-event", G_CALLBACK(run_key), NULL);
    g_signal_connect(d, "destroy", G_CALLBACK(run_gone), NULL);
  }
  g_object_set_data(G_OBJECT(d), "od-run", &r);
  gtk_widget_show(d);
  g_object_ref(d);
  g_main_loop_run(r.loop);
  g_object_set_data(G_OBJECT(d), "od-run", NULL);
  g_object_unref(d);
  g_main_loop_unref(r.loop);
  return r.result;
}

static char *store_dir(void) { return g_build_filename(g_get_user_data_dir(), "docs", "signatures", NULL); }

static gboolean store(GdkPixbuf *p) {
  char *dir = store_dir(), *path = NULL, *d = NULL;
  gsize n = 0;
  gboolean ok = FALSE;
  if (g_mkdir_with_parents(dir, 0700) == 0 && g_chmod(dir, 0700) == 0 && gdk_pixbuf_save_to_buffer(p, &d, &n, "png", NULL, NULL)) {
    char *name = g_strdup_printf("%" G_GINT64_FORMAT ".png", g_get_real_time());
    path = g_build_filename(dir, name, NULL);
    ok = g_file_set_contents_full(path, d, n, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_free(name);
  }
  g_free(d); g_free(path); g_free(dir);
  return ok;
}

static int newest(gconstpointer a, gconstpointer b) { return strcmp(*(char **)b, *(char **)a); }

static GPtrArray *stored(void) {
  GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
  char *dir = store_dir();
  GDir *g = g_dir_open(dir, 0, NULL);
  const char *n;
  while (g && (n = g_dir_read_name(g))) if (g_str_has_suffix(n, ".png")) g_ptr_array_add(out, g_build_filename(dir, n, NULL));
  if (g) g_dir_close(g);
  g_free(dir);
  g_ptr_array_sort(out, newest);
  return out;
}

static GdkPixbuf *crop(cairo_surface_t *s) {
  int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s);
  cairo_surface_flush(s);
  const guint8 *d = cairo_image_surface_get_data(s);
  int x0 = w, y0 = h, x1 = -1, y1 = -1;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      if ((((const guint32 *)(d + (gsize)y * st))[x] >> 24) > 24) { x0 = MIN(x0, x); x1 = MAX(x1, x); y0 = MIN(y0, y); y1 = MAX(y1, y); }
  if (x1 - x0 < 3 || y1 < y0) return NULL;
  int m = 4;
  x0 = MAX(0, x0 - m); y0 = MAX(0, y0 - m); x1 = MIN(w - 1, x1 + m); y1 = MIN(h - 1, y1 + m);
  return gdk_pixbuf_get_from_surface(s, x0, y0, x1 - x0 + 1, y1 - y0 + 1);
}

static GdkPixbuf *from_picture(const char *path) {
  GdkPixbuf *raw = gdk_pixbuf_new_from_file_at_size(path, 1200, 1200, NULL);
  if (!raw) return NULL;
  GdkPixbuf *turned = gdk_pixbuf_apply_embedded_orientation(raw), *p = gdk_pixbuf_add_alpha(turned, FALSE, 0, 0, 0);
  g_object_unref(raw);
  g_object_unref(turned);
  int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p), st = gdk_pixbuf_get_rowstride(p);
  guint8 *d = gdk_pixbuf_get_pixels(p);
  gboolean clear = FALSE;
  for (int y = 0; y < h && !clear; y += 2) for (int x = 0; x < w; x += 2) if (d[y * st + x * 4 + 3] < 16) { clear = TRUE; break; }
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create(s);
  if (!clear) {
    int cell = MAX(8, MAX(w, h) / 16), cw = w / cell + 1, ch = h / cell + 1;
    guint8 *paper = g_new0(guint8, cw * ch), *even = g_new0(guint8, cw * ch);
    for (int cy = 0; cy < ch; cy++)
      for (int cx = 0; cx < cw; cx++) {
        int hist[256] = {0}, n = 0, v = 255;
        for (int y = cy * cell; y < MIN(h, (cy + 1) * cell); y += 2)
          for (int x = cx * cell; x < MIN(w, (cx + 1) * cell); x += 2) { const guint8 *q = d + y * st + x * 4; hist[(q[0] * 3 + q[1] * 6 + q[2]) / 10]++; n++; }
        for (int k = 0; v > 0 && (k += hist[v]) < n / 5; v--) {}
        paper[cy * cw + cx] = n ? v : 0;
      }
    for (int cy = 0; cy < ch; cy++)
      for (int cx = 0; cx < cw; cx++) {
        int v = 0;
        for (int j = MAX(0, cy - 1); j <= MIN(ch - 1, cy + 1); j++) for (int i = MAX(0, cx - 1); i <= MIN(cw - 1, cx + 1); i++) v = MAX(v, paper[j * cw + i]);
        even[cy * cw + cx] = v;
      }
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        guint8 *q = d + y * st + x * 4;
        double fx = CLAMP((double)x / cell - .5, 0, cw - 1), fy = CLAMP((double)y / cell - .5, 0, ch - 1);
        int ix = fx, iy = fy, jx = MIN(cw - 1, ix + 1), jy = MIN(ch - 1, iy + 1);
        double ux = fx - ix, uy = fy - iy;
        double bg = (even[iy * cw + ix] * (1 - ux) + even[iy * cw + jx] * ux) * (1 - uy) + (even[jy * cw + ix] * (1 - ux) + even[jy * cw + jx] * ux) * uy;
        double v = (q[0] * 3 + q[1] * 6 + q[2]) / 10.0, a = bg > 8 ? (bg * .86 - v) / (bg * .36) : 0;
        a = CLAMP(a, 0, 1);
        for (int k = 0; k < 3; k++) q[k] = a > 0 ? CLAMP((q[k] - bg * (1 - a)) / a, 0, 255) : 0;
        q[3] = a * 255;
      }
    g_free(paper);
    g_free(even);
  }
  gdk_cairo_set_source_pixbuf(cr, p, 0, 0);
  cairo_paint(cr);
  cairo_destroy(cr);
  g_object_unref(p);
  p = crop(s);
  cairo_surface_destroy(s);
  return p;
}

typedef struct { double x, y, w; } Dot;
typedef struct {
  GtkWidget *dialog, *stack, *tabs, *saved, *board, *picture, *preview, *entry, *fonts, *keep, *hint;
  GPtrArray *strokes;
  GArray *now;
  guint32 last;
  double speed;
  int color;
  GdkPixbuf *photo, *result;
  char *page, *font;
  gboolean want_keep;
} Sign;

static const guint32 inks[] = {0x15171c, 0x1438a8};

static void ready(Sign *s) {
  gboolean ok = !strcmp(s->page, "draw") ? s->strokes->len > 0 : !strcmp(s->page, "photo") ? s->photo != NULL
              : !strcmp(s->page, "type") ? *gtk_entry_get_text(GTK_ENTRY(s->entry)) && s->font : FALSE;
  GtkWidget *b = pdf_dialog_button(s->dialog, 0);
  gtk_widget_set_sensitive(b, ok);
  gtk_widget_set_visible(b, strcmp(s->page, "saved"));
  gtk_widget_set_visible(s->keep, strcmp(s->page, "saved"));
}

static void ink(cairo_t *cr, int color) { cairo_set_source_rgb(cr, (inks[color] >> 16) / 255.0, (inks[color] >> 8 & 255) / 255.0, (inks[color] & 255) / 255.0); }

static void draw_stroke(cairo_t *cr, const GArray *a) {
  const Dot *d = (const Dot *)a->data;
  int n = a->len;
  if (n == 1) { cairo_arc(cr, d[0].x, d[0].y, d[0].w * .7, 0, 2 * G_PI); cairo_fill(cr); return; }
  for (int i = 0; i + 1 < n; i++) {
    Dot p0 = d[MAX(0, i - 1)], p1 = d[i], p2 = d[i + 1], p3 = d[MIN(n - 1, i + 2)];
    int k = CLAMP(hypot(p2.x - p1.x, p2.y - p1.y) * 2.5, 1, 160);
    for (int j = 0; j <= k; j++) {
      double t = j / (double)k, t2 = t * t, t3 = t2 * t;
      double x = .5 * (2 * p1.x + (p2.x - p0.x) * t + (2 * p0.x - 5 * p1.x + 4 * p2.x - p3.x) * t2 + (3 * p1.x - p0.x - 3 * p2.x + p3.x) * t3);
      double y = .5 * (2 * p1.y + (p2.y - p0.y) * t + (2 * p0.y - 5 * p1.y + 4 * p2.y - p3.y) * t2 + (3 * p1.y - p0.y - 3 * p2.y + p3.y) * t3);
      cairo_new_sub_path(cr);
      cairo_arc(cr, x, y, (p1.w + (p2.w - p1.w) * t) / 2, 0, 2 * G_PI);
    }
    cairo_fill(cr);
  }
}

static gboolean board_draw(GtkWidget *w, cairo_t *cr, Sign *s) {
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  cairo_rectangle(cr, .5, .5, W - 1, H - 1);
  cairo_set_source_rgba(cr, 0, 0, 0, .16);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  cairo_move_to(cr, 26, H * .74); cairo_line_to(cr, W - 26, H * .74);
  cairo_set_source_rgba(cr, 0, 0, 0, .2);
  cairo_stroke(cr);
  if (!s->strokes->len) {
    PangoLayout *l = gtk_widget_create_pango_layout(w, _("Распишитесь здесь мышью или пером"));
    int lw, lh;
    pango_layout_get_pixel_size(l, &lw, &lh);
    cairo_set_source_rgba(cr, 0, 0, 0, .42);
    cairo_move_to(cr, (W - lw) / 2, H * .74 - lh - 8);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
  }
  ink(cr, s->color);
  for (guint i = 0; i < s->strokes->len; i++) draw_stroke(cr, s->strokes->pdata[i]);
  return TRUE;
}

static void add_dot(Sign *s, GdkEvent *e, double x, double y, guint32 time) {
  double pressure = 0, w;
  gboolean pen = gdk_device_get_source(gdk_event_get_source_device(e)) == GDK_SOURCE_PEN && gdk_event_get_axis(e, GDK_AXIS_PRESSURE, &pressure);
  if (s->now->len) {
    Dot *l = &g_array_index(s->now, Dot, s->now->len - 1);
    double far = hypot(x - l->x, y - l->y);
    if (far < 1.6) return;
    x = l->x + (x - l->x) * .62;
    y = l->y + (y - l->y) * .62;
    double v = far / MAX(1, time - s->last);
    s->speed = s->speed * .7 + v * .3;
    w = pen ? 1 + pressure * 4 : CLAMP(3.9 - s->speed * 1.5, 1.3, 3.9);
    w = l->w + (w - l->w) * .35;
  } else { w = pen ? 1 + pressure * 4 : 2.4; s->speed = .6; }
  s->last = time;
  Dot d = {x, y, w};
  g_array_append_val(s->now, d);
}

static gboolean board_press(GtkWidget *w, GdkEventButton *e, Sign *s) {
  if (e->button != 1 || e->type != GDK_BUTTON_PRESS) return FALSE;
  s->now = g_array_new(FALSE, FALSE, sizeof(Dot));
  g_ptr_array_add(s->strokes, s->now);
  add_dot(s, (GdkEvent *)e, e->x, e->y, e->time);
  gtk_widget_queue_draw(w);
  return TRUE;
}
static gboolean board_motion(GtkWidget *w, GdkEventMotion *e, Sign *s) {
  if (!s->now) return FALSE;
  add_dot(s, (GdkEvent *)e, CLAMP(e->x, 2, BOARD_W - 2), CLAMP(e->y, 2, BOARD_H - 2), e->time);
  gtk_widget_queue_draw(w);
  return TRUE;
}
static gboolean board_release(GtkWidget *w, GdkEventButton *e, Sign *s) {
  if (s->now && s->now->len > 1) { Dot *d = &g_array_index(s->now, Dot, s->now->len - 1); d->w *= .55; }
  s->now = NULL;
  ready(s);
  gtk_widget_queue_draw(w);
  return TRUE;
}
static void board_clear(GtkWidget *b, Sign *s) { g_ptr_array_set_size(s->strokes, 0); s->now = NULL; ready(s); gtk_widget_queue_draw(s->board); }

static void color_set(int i, gpointer data) {
  Sign *s = data;
  s->color = i;
  gtk_widget_queue_draw(s->board);
  gtk_widget_queue_draw(s->fonts);
}

static void paper(GtkWidget *w, cairo_t *cr) {
  cairo_rectangle(cr, 0, 0, gtk_widget_get_allocated_width(w), gtk_widget_get_allocated_height(w));
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, 0, 0, 0, .16);
  cairo_set_line_width(cr, 2);
  cairo_stroke(cr);
}

static gboolean picture_draw(GtkWidget *w, cairo_t *cr, GdkPixbuf *p) {
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  paper(w, cr);
  if (!p) return TRUE;
  double k = MIN(1, MIN((W - 20.0) / gdk_pixbuf_get_width(p), (H - 16.0) / gdk_pixbuf_get_height(p)));
  cairo_translate(cr, (W - gdk_pixbuf_get_width(p) * k) / 2, (H - gdk_pixbuf_get_height(p) * k) / 2);
  cairo_scale(cr, k, k);
  gdk_cairo_set_source_pixbuf(cr, p, 0, 0);
  cairo_paint(cr);
  return TRUE;
}
static gboolean photo_draw(GtkWidget *w, cairo_t *cr, Sign *s) { return picture_draw(w, cr, s->photo); }

static void photo_choose(GtkWidget *b, Sign *s) {
  GtkFileChooserNative *c = gtk_file_chooser_native_new(_("Картинка с подписью"), GTK_WINDOW(s->dialog), GTK_FILE_CHOOSER_ACTION_OPEN, _("Выбрать"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Картинки"));
  gtk_file_filter_add_pixbuf_formats(f);
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(c), f);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(c)) == GTK_RESPONSE_ACCEPT) {
    char *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(c));
    g_clear_object(&s->photo);
    s->photo = path ? from_picture(path) : NULL;
    gtk_label_set_text(GTK_LABEL(s->hint), s->photo ? _("Белый фон стал прозрачным") : _("На картинке не видно подписи"));
    gtk_widget_queue_draw(s->preview);
    ready(s);
    g_free(path);
  }
  g_object_unref(c);
}

static gboolean hand_font(const char *name) {
  static const char *const known[] = {"script", "handwrit", "caveat", "dancing", "pacifico", "marck", "brush", "cursive", "calligra", "chancery", "vibes", "allura", "sacramento", "satisfy", "cookie",
                                      "kalam", "patrick hand", "indie flower", "shadows into", "homemade apple", "amatic", "neucha", "pecita", "lobster", "zapfino", "signature", "z003", "comforter", "great vibes", "parisienne", "tangerine", "mistral", NULL};
  char *l = g_utf8_strdown(name, -1);
  gboolean r = FALSE;
  for (int i = 0; known[i]; i++) r |= strstr(l, known[i]) != NULL;
  r = r && !strstr(l, "math") && !strstr(l, "noto s") && !strstr(l, "emoji");
  g_free(l);
  return r;
}

static gboolean font_draws(GtkWidget *w, const char *family, const char *text) {
  PangoFontDescription *d = pango_font_description_new();
  pango_font_description_set_family(d, family);
  pango_font_description_set_size(d, 20 * PANGO_SCALE);
  PangoLayout *l = gtk_widget_create_pango_layout(w, text);
  PangoAttrList *a = pango_attr_list_new();
  pango_attr_list_insert(a, pango_attr_fallback_new(FALSE));
  pango_layout_set_attributes(l, a);
  pango_layout_set_font_description(l, d);
  gboolean ok = pango_layout_get_unknown_glyphs_count(l) == 0;
  pango_attr_list_unref(a);
  g_object_unref(l);
  pango_font_description_free(d);
  return ok;
}

static PangoLayout *typed_layout(GtkWidget *w, const char *family, const char *text, double size) {
  PangoLayout *l = gtk_widget_create_pango_layout(w, text);
  PangoFontDescription *d = pango_font_description_new();
  pango_font_description_set_family(d, family);
  pango_font_description_set_absolute_size(d, size * PANGO_SCALE);
  pango_layout_set_font_description(l, d);
  pango_font_description_free(d);
  return l;
}

static gboolean font_row_draw(GtkWidget *w, cairo_t *cr, Sign *s) {
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), lw, lh;
  const char *family = g_object_get_data(G_OBJECT(w), "od-font"), *t = gtk_entry_get_text(GTK_ENTRY(s->entry));
  paper(w, cr);
  PangoLayout *l = typed_layout(w, family, *t ? t : g_get_real_name(), H * .56);
  pango_layout_get_pixel_size(l, &lw, &lh);
  double k = MIN(1, (W - 24.0) / MAX(1, lw));
  ink(cr, s->color);
  if (!*t) cairo_set_source_rgba(cr, 0, 0, 0, .25);
  cairo_translate(cr, 12, (H - lh * k) / 2);
  cairo_scale(cr, k, k);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
  return TRUE;
}

static void font_chosen(GtkListBox *box, GtkListBoxRow *row, Sign *s) {
  g_free(s->font);
  s->font = row ? g_strdup(g_object_get_data(G_OBJECT(row), "od-font")) : NULL;
  ready(s);
}

static int font_filter(GtkListBoxRow *row, gpointer data) {
  Sign *s = data;
  const char *t = gtk_entry_get_text(GTK_ENTRY(s->entry));
  return !*t || font_draws(s->entry, g_object_get_data(G_OBJECT(row), "od-font"), t);
}

static void type_changed(GtkWidget *e, Sign *s) {
  gtk_list_box_invalidate_filter(GTK_LIST_BOX(s->fonts));
  GtkListBoxRow *row = gtk_list_box_get_selected_row(GTK_LIST_BOX(s->fonts));
  if (!row || !gtk_widget_get_child_visible(GTK_WIDGET(row))) {
    GtkListBoxRow *r;
    gtk_list_box_unselect_all(GTK_LIST_BOX(s->fonts));
    for (int i = 0; (r = gtk_list_box_get_row_at_index(GTK_LIST_BOX(s->fonts), i)); i++) if (font_filter(r, s)) { gtk_list_box_select_row(GTK_LIST_BOX(s->fonts), r); break; }
  }
  gtk_widget_queue_draw(s->fonts);
  ready(s);
}

static int fill_fonts(Sign *s) {
  PangoFontFamily **f;
  int n, shown = 0;
  pango_context_list_families(gtk_widget_get_pango_context(s->dialog), &f, &n);
  for (int i = 0; i < n && shown < 24; i++) {
    const char *name = pango_font_family_get_name(f[i]);
    if (!hand_font(name) || !font_draws(s->dialog, name, "Aa")) continue;
    GtkWidget *row = gtk_list_box_row_new(), *a = gtk_drawing_area_new();
    g_object_set_data_full(G_OBJECT(row), "od-font", g_strdup(name), g_free);
    g_object_set_data_full(G_OBJECT(a), "od-font", g_strdup(name), g_free);
    gtk_widget_set_size_request(a, -1, 62);
    g_signal_connect(a, "draw", G_CALLBACK(font_row_draw), s);
    gtk_container_add(GTK_CONTAINER(row), a);
    gtk_container_add(GTK_CONTAINER(s->fonts), row);
    shown++;
  }
  g_free(f);
  return shown;
}

static void go(Sign *s, const char *page) {
  s->page = (char *)page;
  gtk_stack_set_visible_child_name(GTK_STACK(s->stack), page);
  ready(s);
}

static void saved_pick(GtkWidget *b, Sign *s) {
  s->result = gdk_pixbuf_new_from_file(g_object_get_data(G_OBJECT(b), "od-path"), NULL);
  if (s->result) pdf_dialog_end(s->dialog, 0);
}

static void saved_drop(GtkWidget *b, Sign *s) {
  const char *labels[] = {_("Удалить"), _("Отмена")};
  if (od_confirm(s->dialog, _("Удалить подпись?"), _("Файл с ней исчезнет с этого компьютера. В документах, где она уже стоит, ничего не изменится."), labels, 2) != 0) return;
  g_unlink(g_object_get_data(G_OBJECT(b), "od-path"));
  GtkWidget *card = g_object_get_data(G_OBJECT(b), "od-card");
  gtk_widget_destroy(gtk_widget_get_parent(card));
}

static gboolean saved_draw(GtkWidget *w, cairo_t *cr, GdkPixbuf *p) { return picture_draw(w, cr, p); }

static int fill_saved(Sign *s) {
  GPtrArray *a = stored();
  int n = 0;
  for (guint i = 0; i < a->len && n < 30; i++) {
    GdkPixbuf *p = gdk_pixbuf_new_from_file(a->pdata[i], NULL);
    if (!p) continue;
    GtkWidget *card = gtk_overlay_new(), *b = gtk_button_new(), *d = gtk_drawing_area_new(), *x = od_button_new("trash", OD_ICON_SMALL);
    gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-bare");
    gtk_widget_set_size_request(d, 216, 92);
    g_object_set_data_full(G_OBJECT(d), "od-picture", p, g_object_unref);
    g_signal_connect(d, "draw", G_CALLBACK(saved_draw), p);
    gtk_container_add(GTK_CONTAINER(b), d);
    gtk_container_add(GTK_CONTAINER(card), b);
    gtk_widget_set_halign(x, GTK_ALIGN_END);
    gtk_widget_set_valign(x, GTK_ALIGN_START);
    gtk_style_context_add_class(gtk_widget_get_style_context(x), "od-sign-drop");
    gtk_overlay_add_overlay(GTK_OVERLAY(card), x);
    g_object_set_data_full(G_OBJECT(b), "od-path", g_strdup(a->pdata[i]), g_free);
    g_object_set_data_full(G_OBJECT(x), "od-path", g_strdup(a->pdata[i]), g_free);
    g_object_set_data(G_OBJECT(x), "od-card", card);
    g_signal_connect(b, "clicked", G_CALLBACK(saved_pick), s);
    g_signal_connect(x, "clicked", G_CALLBACK(saved_drop), s);
    gtk_container_add(GTK_CONTAINER(s->saved), card);
    n++;
  }
  g_ptr_array_unref(a);
  return n;
}

static GtkWidget *label(const char *text, const char *css) {
  GtkWidget *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(l), 52);
  gtk_style_context_add_class(gtk_widget_get_style_context(l), css);
  return l;
}

static const char *pages[4];
static void tab(int i, gpointer data) { go(data, pages[i]); if (!strcmp(pages[i], "type")) gtk_widget_grab_focus(((Sign *)data)->entry); }
static void keep_set(GtkWidget *w, gboolean on, gpointer data) { ((Sign *)data)->want_keep = on; }
static GtkWidget *colors(Sign *s) {
  const char *names[] = {_("Чёрная"), _("Синяя")};
  return od_segment_new(names, 2, s->color, color_set, s);
}

static GdkPixbuf *make(Sign *s) {
  if (!strcmp(s->page, "photo")) return s->photo ? g_object_ref(s->photo) : NULL;
  double k = 4;
  cairo_surface_t *surf;
  cairo_t *cr;
  if (!strcmp(s->page, "draw")) {
    surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, BOARD_W * k, BOARD_H * k);
    cr = cairo_create(surf);
    cairo_scale(cr, k, k);
    ink(cr, s->color);
    for (guint i = 0; i < s->strokes->len; i++) draw_stroke(cr, s->strokes->pdata[i]);
  } else {
    PangoLayout *l = typed_layout(s->entry, s->font, gtk_entry_get_text(GTK_ENTRY(s->entry)), 160);
    PangoRectangle r;
    pango_layout_get_pixel_extents(l, &r, NULL);
    surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, CLAMP(r.width + 40, 10, 8000), CLAMP(r.height + 40, 10, 1000));
    cr = cairo_create(surf);
    ink(cr, s->color);
    cairo_move_to(cr, 20 - r.x, 20 - r.y);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
  }
  cairo_destroy(cr);
  GdkPixbuf *p = crop(surf);
  cairo_surface_destroy(surf);
  return p;
}

GdkPixbuf *pdfsign_pick(GtkWidget *parent) {
  od_css_add("dialog.od-dialog .od-sign-drop { background: rgba(0,0,0,.72); margin: 5px; border-radius: 8px; }"
             "dialog.od-dialog .od-sign-fonts, dialog.od-dialog .od-sign-fonts row { background: transparent; }"
             "dialog.od-dialog .od-sign-fonts row { padding: 3px; margin: 2px 0; border-radius: 6px; border: 2px solid transparent; }"
             "dialog.od-dialog .od-sign-fonts row:selected { border-color: #fff; }"
             "dialog.od-dialog flowboxchild { padding: 0; background: transparent; border: 0; }");
  Sign s = {0};
  const char *labels[] = {_("Поставить"), _("Отмена")};
  GtkWidget *v;
  s.dialog = od_dialog_open(parent, _("Подпись"), _("Это картинка вашей подписи, а не заверенная цифровая подпись: она не доказывает, кто подписал файл."), &v, labels, 2);
  od_dialog_figure(v, OD_FIG_PEN);
  s.strokes = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
  s.stack = gtk_stack_new();
  gtk_stack_set_homogeneous(GTK_STACK(s.stack), FALSE);
  gtk_stack_set_interpolate_size(GTK_STACK(s.stack), FALSE);

  s.saved = gtk_flow_box_new();
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(s.saved), GTK_SELECTION_NONE);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(s.saved), 2);
  gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(s.saved), 1);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(s.saved), 10);
  gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(s.saved), 10);
  int kept = fill_saved(&s);
  GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sc), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sc), 310);
  gtk_container_add(GTK_CONTAINER(sc), s.saved);
  gtk_stack_add_named(GTK_STACK(s.stack), sc, "saved");

  GtkWidget *draw = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  s.board = gtk_drawing_area_new();
  gtk_widget_set_size_request(s.board, BOARD_W, BOARD_H);
  gtk_widget_add_events(s.board, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_BUTTON1_MOTION_MASK | GDK_POINTER_MOTION_MASK);
  g_signal_connect(s.board, "draw", G_CALLBACK(board_draw), &s);
  g_signal_connect(s.board, "button-press-event", G_CALLBACK(board_press), &s);
  g_signal_connect(s.board, "motion-notify-event", G_CALLBACK(board_motion), &s);
  g_signal_connect(s.board, "button-release-event", G_CALLBACK(board_release), &s);
  gtk_box_pack_start(GTK_BOX(draw), s.board, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(row), colors(&s), FALSE, FALSE, 0);
  GtkWidget *again = od_button_new_with_label("eraser", _("Стереть"));
  g_signal_connect(again, "clicked", G_CALLBACK(board_clear), &s);
  gtk_box_pack_end(GTK_BOX(row), again, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(draw), row, FALSE, FALSE, 0);
  gtk_stack_add_named(GTK_STACK(s.stack), draw, "draw");

  GtkWidget *photo = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *choose = od_button_new_with_label("photo", _("Выбрать картинку"));
  s.preview = gtk_drawing_area_new();
  gtk_widget_set_size_request(s.preview, BOARD_W, BOARD_H);
  g_signal_connect(s.preview, "draw", G_CALLBACK(photo_draw), &s);
  gtk_box_pack_start(GTK_BOX(photo), s.preview, FALSE, FALSE, 0);
  row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  g_signal_connect(choose, "clicked", G_CALLBACK(photo_choose), &s);
  gtk_box_pack_start(GTK_BOX(row), choose, FALSE, FALSE, 0);
  s.hint = label(_("Фото или скан подписи на белой бумаге"), "od-dialog-body");
  gtk_box_pack_start(GTK_BOX(row), s.hint, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(photo), row, FALSE, FALSE, 0);
  gtk_stack_add_named(GTK_STACK(s.stack), photo, "photo");

  GtkWidget *type = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
  row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
  s.entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(s.entry), _("Ваше имя"));
  gtk_entry_set_max_length(GTK_ENTRY(s.entry), 80);
  gtk_box_pack_start(GTK_BOX(row), s.entry, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(row), colors(&s), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(type), row, FALSE, FALSE, 0);
  s.fonts = gtk_list_box_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(s.fonts), "od-sign-fonts");
  int fonts = fill_fonts(&s);
  gtk_list_box_set_filter_func(GTK_LIST_BOX(s.fonts), font_filter, &s, NULL);
  g_signal_connect(s.fonts, "row-selected", G_CALLBACK(font_chosen), &s);
  g_signal_connect(s.entry, "changed", G_CALLBACK(type_changed), &s);
  GtkWidget *fs = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(fs), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_widget_set_size_request(fs, BOARD_W, 210);
  gtk_container_add(GTK_CONTAINER(fs), s.fonts);
  gtk_box_pack_start(GTK_BOX(type), fs, FALSE, FALSE, 0);
  gtk_stack_add_named(GTK_STACK(s.stack), type, "type");

  int n = 0;
  const char *names[4];
  if (kept) { pages[n] = "saved"; names[n++] = _("Сохранённые"); }
  pages[n] = "draw"; names[n++] = _("Нарисовать");
  pages[n] = "photo"; names[n++] = _("Из картинки");
  if (fonts) { pages[n] = "type"; names[n++] = _("Напечатать"); }
  s.tabs = od_segment_new(names, n, 0, tab, &s);
  gtk_widget_set_halign(s.tabs, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(v), s.tabs, FALSE, FALSE, 4);
  gtk_box_pack_start(GTK_BOX(v), s.stack, FALSE, FALSE, 4);
  s.keep = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_box_pack_start(GTK_BOX(s.keep), label(_("Сохранить для следующих документов. Только на этом компьютере, в файле, который можете прочитать лишь вы."), "od-dialog-body"), TRUE, TRUE, 0);
  GtkWidget *sw = od_switch_new(FALSE, keep_set, &s);
  gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(s.keep), sw, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), s.keep, FALSE, FALSE, 4);

  gtk_widget_show_all(s.dialog);
  go(&s, pages[0]);
  while (pdf_dialog_run(s.dialog) == 0 && !s.result) {
    s.result = make(&s);
    if (s.result && s.want_keep && !store(s.result)) od_toast(parent, _("Подпись не удалось сохранить"));
    if (s.result) break;
  }
  gtk_widget_destroy(s.dialog);
  g_ptr_array_unref(s.strokes);
  g_clear_object(&s.photo);
  g_free(s.font);
  return s.result;
}
