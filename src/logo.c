#include "theme.h"
#include "logo.h"
#include "ui.h"
#include <math.h>

enum { X0 = 78, Y0 = 112, SS = 84, RR = 144, KK = 40, STEP = 32, GAP = 13 };

static const double col[5][6] = {
  {1, 1, 1, .863, .875, .898}, {.333, .69, 1, .106, .49, .941}, {.384, .867, .494, .129, .647, .29},
  {1, .875, .322, .965, .702, 0}, {1, .49, .431, .918, .231, .184},
};

static void d_path(cairo_t *cr, double x) {
  cairo_new_path(cr);
  cairo_move_to(cr, x + KK, Y0);
  cairo_line_to(cr, x + SS, Y0);
  cairo_arc(cr, x + SS, Y0 + RR, RR, -G_PI / 2, G_PI / 2);
  cairo_line_to(cr, x + KK, Y0 + 2 * RR);
  cairo_arc(cr, x + KK, Y0 + 2 * RR - KK, KK, G_PI / 2, G_PI);
  cairo_arc(cr, x + KK, Y0 + KK, KK, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

static double back_out(double t) {
  t = CLAMP(t, 0, 1) - 1;
  return 1 + 2.1 * t * t * t + 1.1 * t * t;
}

static void mark(cairo_t *cr, double x, double y, double size, double t, double wave) {
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, size / 512, size / 512);
  gboolean light = od_theme_light(), small = size <= 48;
  double gap = small ? 7 : GAP;
  double a = CLAMP(t / .25, 0, 1), s = .82 + .18 * back_out(t / .4);
  cairo_translate(cr, 256, 256);
  cairo_scale(cr, s, s);
  cairo_translate(cr, -256, -256);
  cairo_push_group(cr);
  double center = (1 - od_ease_out_cubic((t - .25) / .6)) * 2 * STEP;
  for (int i = 4; i >= 0; i--) {
    double k = i ? back_out((t - .22 - .07 * (i - 1)) / .5) : 1;
    double px = X0 + center + STEP * i * k;
    if (i && wave >= 0) px += 9 * (1 + sin(wave * 5 - i * .75)) * i / 4.0;
    d_path(cr, px);
    cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
    cairo_set_line_width(cr, 2 * gap);
    cairo_stroke_preserve(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_pattern_t *g = cairo_pattern_create_linear(0, Y0, 0, Y0 + 2 * RR);
    if (!i && light) {
      GdkRGBA p = od_theme_rgba(0xe0e0e0), q = od_theme_rgba(0xffffff);
      cairo_pattern_add_color_stop_rgb(g, 0, p.red, p.green, p.blue);
      cairo_pattern_add_color_stop_rgb(g, 1, q.red, q.green, q.blue);
    } else {
      double k = light ? .7 : 0;
      cairo_pattern_add_color_stop_rgb(g, 0, col[i][0] + (col[i][3] - col[i][0]) * k, col[i][1] + (col[i][4] - col[i][1]) * k, col[i][2] + (col[i][5] - col[i][2]) * k);
      cairo_pattern_add_color_stop_rgb(g, 1, col[i][3], col[i][4], col[i][5]);
    }
    cairo_set_source(cr, g);
    cairo_fill(cr);
    cairo_pattern_destroy(g);
  }
  double ly[3] = {200, 256, 312}, thick = 24;
  static const int lw[3] = {112, 138, 78};
  if (small) {
    double u = 512 / size;
    int n = MAX(2, lround(size / 16)), mid = floor(size / 2);
    double c = mid + (n & 1 ? .5 : 0);
    thick = n * u;
    for (int i = 0; i < 3; i++) ly[i] = (c + (i - 1) * 2 * n) * u;
  }
  cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
  cairo_set_line_width(cr, thick);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  for (int i = 0; i < 3; i++) {
    double k = od_ease_out_cubic((t - .4 - .1 * i) / .35);
    if (k <= 0) continue;
    cairo_move_to(cr, X0 + center + 52, ly[i]);
    cairo_rel_line_to(cr, (lw[i] - 24) * k, 0);
    cairo_stroke(cr);
  }
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, a);
  cairo_restore(cr);
}

void od_logo_draw(cairo_t *cr, double x, double y, double size, double t) { mark(cr, x, y, size, t, -1); }

typedef struct { int size; double t; gint64 start, wave0; gboolean busy; guint tick; } Logo;

static Logo *logo_of(GtkWidget *w) { return g_object_get_data(G_OBJECT(w), "od-logo"); }

static gboolean logo_draw(GtkWidget *w, cairo_t *cr, Logo *l) {
  double wave = l->busy && l->t >= 1 ? (g_get_monotonic_time() - l->wave0) / 1e6 : -1;
  int aw = gtk_widget_get_allocated_width(w), ah = gtk_widget_get_allocated_height(w);
  mark(cr, (aw - l->size) / 2.0, (ah - l->size) / 2.0, l->size, l->t, wave);
  return FALSE;
}

static gboolean logo_tick(GtkWidget *w, GdkFrameClock *c, gpointer data) {
  Logo *l = data;
  gint64 now = g_get_monotonic_time();
  if (l->start) {
    l->t = (now - l->start) / 900000.0;
    if (l->t >= 1) { l->t = 1; l->start = 0; l->wave0 = now; }
  }
  gtk_widget_queue_draw(w);
  if (!l->start && !l->busy) { l->tick = 0; return G_SOURCE_REMOVE; }
  return G_SOURCE_CONTINUE;
}

static void logo_kick(GtkWidget *w, Logo *l) {
  if (!od_animations_enabled(w)) { l->t = 1; l->start = 0; gtk_widget_queue_draw(w); return; }
  if (!l->tick && gtk_widget_get_mapped(w)) l->tick = gtk_widget_add_tick_callback(w, logo_tick, l, NULL);
}

static void logo_map(GtkWidget *w, Logo *l) { if (l->start || l->busy) logo_kick(w, l); }
static void logo_unmap(GtkWidget *w, Logo *l) {
  if (l->tick) gtk_widget_remove_tick_callback(w, l->tick);
  l->tick = 0;
  l->start = 0;
  l->t = 1;
}
static gboolean logo_enter(GtkWidget *w, GdkEvent *e, Logo *l) { if (!l->start) od_logo_play(w); return FALSE; }
static gboolean logo_button_enter(GtkWidget *w, GdkEvent *e, GtkWidget *b) { Logo *l = logo_of(w); if (l && !l->start && gtk_widget_is_sensitive(b)) od_logo_play(w); return FALSE; }
static void logo_parent(GtkWidget *w, GtkWidget *old, Logo *l) {
  GtkWidget *b = gtk_widget_get_ancestor(w, GTK_TYPE_BUTTON);
  if (!b || g_object_get_data(G_OBJECT(w), "od-logo-button") == b) return;
  g_object_set_data(G_OBJECT(w), "od-logo-button", b);
  g_signal_connect_object(b, "enter-notify-event", G_CALLBACK(logo_button_enter), w, G_CONNECT_SWAPPED);
}

GtkWidget *od_logo_new(int size) {
  GtkWidget *w = gtk_drawing_area_new();
  Logo *l = g_new0(Logo, 1);
  l->size = size;
  l->t = 1;
  gtk_widget_set_size_request(w, size, size);
  gtk_widget_set_halign(w, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(w, GTK_ALIGN_CENTER);
  g_object_set_data_full(G_OBJECT(w), "od-logo", l, g_free);
  gtk_widget_add_events(w, GDK_ENTER_NOTIFY_MASK);
  g_signal_connect(w, "draw", G_CALLBACK(logo_draw), l);
  g_signal_connect(w, "map", G_CALLBACK(logo_map), l);
  g_signal_connect(w, "unmap", G_CALLBACK(logo_unmap), l);
  g_signal_connect(w, "enter-notify-event", G_CALLBACK(logo_enter), l);
  g_signal_connect(w, "hierarchy-changed", G_CALLBACK(logo_parent), l);
  return w;
}

void od_logo_play(GtkWidget *w) {
  Logo *l = logo_of(w);
  l->t = .22;
  l->start = g_get_monotonic_time() - 198000;
  logo_kick(w, l);
}

void od_logo_set_busy(GtkWidget *w, gboolean busy) {
  Logo *l = logo_of(w);
  l->busy = busy;
  l->wave0 = g_get_monotonic_time();
  if (busy) logo_kick(w, l);
}

typedef struct { gint64 start, out; GtkWidget *w; PangoLayout *word; } Splash;

#define INTRO 1.05
#define FADE .24

static gboolean splash_draw(GtkWidget *w, cairo_t *cr, Splash *s) {
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  gint64 now = g_get_monotonic_time();
  double t = (now - s->start) / 1e6, k = s->out ? CLAMP((now - s->out) / 1e6 / FADE, 0, 1) : 0;
  od_src(cr, 0, 1 - od_ease_in_out(k));
  cairo_paint(cr);
  double size = CLAMP(MIN(W, H) * .3, 96, 190);
  double grow = 1 + .06 * od_ease_in_out(k);
  cairo_push_group(cr);
  cairo_translate(cr, W / 2, H / 2 - size * .16);
  cairo_scale(cr, grow, grow);
  od_logo_draw(cr, -size / 2, -size / 2, size, t / .9);
  int lw, lh;
  if (!s->word) {
    s->word = gtk_widget_create_pango_layout(w, NULL);
    pango_layout_set_markup(s->word, "<span size='xx-large'><b>Docs</b></span>", -1);
  }
  pango_layout_get_pixel_size(s->word, &lw, &lh);
  double wt = od_ease_out_cubic((t - .45) / .4);
  cairo_move_to(cr, -lw / 2.0, size * .5 + 2 + 10 * (1 - wt));
  od_src(cr, 1, CLAMP(wt, 0, 1));
  pango_cairo_show_layout(cr, s->word);
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, 1 - od_ease_in_out(k));
  return TRUE;
}

static gboolean splash_kill(gpointer w) { gtk_widget_destroy(w); g_object_unref(w); return G_SOURCE_REMOVE; }

static gboolean splash_tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
  Splash *s = d;
  gint64 now = g_get_monotonic_time();
  if (!s->out && (now - s->start) / 1e6 > INTRO) od_logo_splash_finish(w);
  gtk_widget_queue_draw(w);
  if (s->out && (now - s->out) / 1e6 >= FADE) { g_idle_add(splash_kill, g_object_ref(w)); return G_SOURCE_REMOVE; }
  return G_SOURCE_CONTINUE;
}

static void splash_free(gpointer p) { Splash *s = p; g_clear_object(&s->word); g_free(s); }

GtkWidget *od_logo_splash_show(GtkOverlay *overlay) {
  GtkWidget *w = gtk_drawing_area_new();
  if (!od_animations_enabled(w)) { g_object_ref_sink(w); g_object_unref(w); return NULL; }
  Splash *s = g_new0(Splash, 1);
  s->w = w;
  s->start = g_get_monotonic_time();
  g_object_set_data_full(G_OBJECT(w), "od-logo-splash", s, splash_free);
  g_signal_connect(w, "draw", G_CALLBACK(splash_draw), s);
  gtk_widget_add_tick_callback(w, splash_tick, s, NULL);
  gtk_overlay_add_overlay(overlay, w);
  gtk_overlay_set_overlay_pass_through(overlay, w, TRUE);
  gtk_widget_show(w);
  return w;
}

void od_logo_splash_finish(GtkWidget *w) {
  Splash *s = g_object_get_data(G_OBJECT(w), "od-logo-splash");
  if (s && !s->out) s->out = g_get_monotonic_time();
}
