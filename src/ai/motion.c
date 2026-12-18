#include "theme.h"
#include "ai/chat.h"
#include "ui.h"
#include <math.h>

typedef struct { PangoLayout *l; gboolean on; gint64 start; guint tick; } Shim;
static void shim_free(gpointer p) { Shim *s = p; g_object_unref(s->l); g_free(s); }

static gboolean shim_draw(GtkWidget *w, cairo_t *cr, Shim *s) {
  int tw, th;
  pango_layout_set_width(s->l, gtk_widget_get_allocated_width(w) * PANGO_SCALE);
  pango_layout_get_pixel_size(s->l, &tw, &th);
  double t = (g_get_monotonic_time() - s->start) / 1e6, x = fmod(t * .62, 1.0) * (tw + 160) - 80;
  if (s->on && od_animations_enabled(w)) {
    cairo_pattern_t *g = cairo_pattern_create_linear(x - 60, 0, x + 60, 12);
    GdkRGBA q = od_theme_rgba(0x8a8a8a), h = od_theme_rgba(0xffffff);
    cairo_pattern_add_color_stop_rgb(g, 0, q.red, q.green, q.blue);
    cairo_pattern_add_color_stop_rgb(g, .5, h.red, h.green, h.blue);
    cairo_pattern_add_color_stop_rgb(g, 1, q.red, q.green, q.blue);
    cairo_set_source(cr, g);
    cairo_pattern_destroy(g);
  } else od_src(cr, .6, 1);
  cairo_move_to(cr, 0, (gtk_widget_get_allocated_height(w) - th) / 2);
  pango_cairo_show_layout(cr, s->l);
  return FALSE;
}

static gboolean shim_tick(GtkWidget *w, GdkFrameClock *c, gpointer data) {
  Shim *s = data;
  gtk_widget_queue_draw(w);
  if (s->on) return G_SOURCE_CONTINUE;
  s->tick = 0;
  return G_SOURCE_REMOVE;
}
static void shim_run(GtkWidget *w, gpointer d) {
  Shim *s = g_object_get_data(G_OBJECT(w), "od-shim");
  if (s->on && !s->tick && gtk_widget_get_mapped(w) && od_animations_enabled(w)) s->tick = gtk_widget_add_tick_callback(w, shim_tick, s, NULL);
}
static void shim_unmap(GtkWidget *w, Shim *s) { if (s->tick) gtk_widget_remove_tick_callback(w, s->tick); s->tick = 0; }

void od_shimmer_set(GtkWidget *w, const char *text, gboolean on) {
  Shim *s = g_object_get_data(G_OBJECT(w), "od-shim");
  int tw, th;
  if (text) pango_layout_set_text(s->l, text, -1);
  pango_layout_set_width(s->l, -1);
  pango_layout_get_pixel_size(s->l, &tw, &th);
  gtk_widget_set_size_request(w, MIN(tw + 2, 280), th + 2);
  s->on = on;
  shim_run(w, NULL);
  gtk_widget_queue_draw(w);
}

static void shim_style(GtkWidget *w, Shim *s) { pango_layout_context_changed(s->l); }

GtkWidget *od_shimmer_new(const char *text) {
  GtkWidget *w = gtk_drawing_area_new();
  Shim *s = g_new0(Shim, 1);
  gtk_style_context_add_class(gtk_widget_get_style_context(w), "od-ai-shimmer");
  s->l = gtk_widget_create_pango_layout(w, "");
  pango_layout_set_ellipsize(s->l, PANGO_ELLIPSIZE_END);
  s->start = g_get_monotonic_time();
  g_object_set_data_full(G_OBJECT(w), "od-shim", s, shim_free);
  g_signal_connect(w, "draw", G_CALLBACK(shim_draw), s);
  g_signal_connect(w, "style-updated", G_CALLBACK(shim_style), s);
  g_signal_connect_after(w, "map", G_CALLBACK(shim_run), NULL);
  g_signal_connect(w, "unmap", G_CALLBACK(shim_unmap), s);
  od_shimmer_set(w, text, TRUE);
  return w;
}

static gboolean appear_tick(GtkWidget *w, GdkFrameClock *c, gpointer data) {
  gint64 *start = data;
  double t = (g_get_monotonic_time() - *start) / 260000.0;
  gtk_widget_set_opacity(w, od_ease_out_cubic(t));
  return t < 1 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

void od_appear(GtkWidget *w) {
  gtk_widget_show(w);
  if (!od_animations_enabled(w)) return;
  gint64 *s = g_new(gint64, 1);
  *s = g_get_monotonic_time();
  gtk_widget_set_opacity(w, 0);
  gtk_widget_add_tick_callback(w, appear_tick, s, g_free);
}
