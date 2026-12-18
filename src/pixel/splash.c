#include "theme.h"
#include "pixel/splash.h"
#include "pixel/backdrop.h"
#include "pixel/px.h"
#include "logo.h"
#include "mode.h"
#include "ui.h"
#include <math.h>

#define JOIN .30
#define GROWN .52
#define INTRO 1.22
#define OPEN .46
#define FLY .52

typedef struct {
  gint64 start, out;
  Px *p, *one;
  gboolean fly, landed;
  int tx, ty;
  double seen;
  GtkWidget *w;
} Splash;

static const char word[] =
  "#####.........................\n"
  "##..##........................\n"
  "##..##..####...#####..#####...\n"
  "##..##.##..##.##.....##.......\n"
  "##..##.##..##.##......####....\n"
  "##..##.##..##.##.........##...\n"
  "#####...####...#####.#####....";
static const int letter[5] = {0, 7, 14, 21, 30};
enum { WORD_W = 26, WORD_H = 7, LINE = 31 };

static double part(double t, double a, double b) { return CLAMP((t - a) / (b - a), 0, 1); }

static void figure(Splash *s, double t, gboolean flying) {
  px_clear(s->one, 0);
  PxPose q = flying ? PM_JOY : t < GROWN + .06 ? PM_SLEEP : t < GROWN + .16 ? PM_STAND : PM_JOY;
  double jt = q == PM_JOY && !flying ? (t - GROWN - .16) * 1.25 : 0;
  px_mascot(s->one, 4, 10, q, flying ? .12 : q == PM_JOY ? jt : 1.2, 0, 0, FALSE, NULL, NULL);
  if (!flying) px_outline(s->one);
}

static void intro(Splash *s, double t, int cx, int cy) {
  Px *p = s->p;
  if (t < JOIN + .05) for (int i = 0; i < 4; i++) {
    double sx = (i & 1 ? 1 : -1) * p->w * .5, sy = (i & 2 ? 1 : -1) * p->h * .5;
    for (int k = 14; k >= 0; k--) {
      double u = part(t - k * .011, 0, JOIN), e = u * u * (3 - 2 * u), turn = (1 - e) * 1.1;
      double x = (sx * cos(turn) - sy * sin(turn)) * (1 - e), y = (sy * cos(turn) + sx * sin(turn)) * (1 - e);
      if (u <= 0 || (k && px_bayer(lround(x) + k, lround(y)) < k / 15.)) continue;
      int r = k ? (k < 6) : 1;
      px_rect(p, cx + lround(x) - r, cy + lround(y) - r, 2 * r + 1, 2 * r + 1, px_brand[i]);
    }
  }
  double w = part(t, JOIN, JOIN + .55);
  if (w > 0 && w < 1) {
    double r = od_ease_out_cubic(w) * MAX(34, p->h * .42), thick = 3.5 * (1 - w) + .6;
    int R = r + 4;
    for (int y = -R; y <= R; y++) for (int x = -R; x <= R; x++) {
      double d = hypot(x, y);
      if (fabs(d - r) > thick || px_bayer(cx + x, cy + y) < w * 1.05) continue;
      px_set(p, cx + x, cy + y, px_brand[(int)((atan2(y, x) + G_PI) / (2 * G_PI) * 16 + w * 4) & 3]);
    }
  }
  if (t >= JOIN) {
    figure(s, t, FALSE);
    Px *o = s->one;
    double u = part(t, JOIN, GROWN);
    int rows = lround(od_ease_out_cubic(u) * o->h);
    for (int y = o->h - rows; y < o->h; y++) for (int x = 0; x < o->w; x++) {
      int from = y - (o->h - rows) < 2 && u < 1 ? -1 : y;
      guint32 c = px_get(o, x, y);
      if (!c) continue;
      px_set(p, cx - 9 + x, cy - 16 + y, from < 0 ? HEX(0xffffff) : c);
    }
    px_rect(p, cx - 5, cy + 11, lround(11 * u), 1, HEX(od_theme_hex(0x262626)));
  }
  for (int l = 0; l < 4; l++) {
    double u = part(t, GROWN + .06 + l * .075, GROWN + .30 + l * .075);
    if (u <= 0) continue;
    int dy = u < .6 ? -lround((1 - u / .6) * 9) : -lround(sin((u - .6) / .4 * G_PI) * 2);
    for (int y = 0; y < WORD_H; y++) for (int x = letter[l]; x < letter[l + 1]; x++)
      if (word[y * LINE + x] == '#') px_set(p, cx - WORD_W / 2 + x, cy + 17 + y + dy, u < 1 ? px_brand[l] : HEX(od_theme_hex(0xffffff)));
  }
}

static void dissolve(Splash *s, double k, int cx, int cy) {
  Px *p = s->p;
  double all = hypot(MAX(cx, p->w - cx), MAX(cy, p->h - cy)), r = k * (all + 26) - 4;
  for (int y = 0; y < p->h; y++) for (int x = 0; x < p->w; x++) {
    double d = hypot(x - cx, y - cy) + px_bayer(x, y) * 16;
    if (d < r) p->d[y * p->w + x] = 0;
    else if (d < r + 4.5 && k > 0) p->d[y * p->w + x] = px_brand[(int)(d - r) * 4 / 5 & 3];
  }
}

static void land(Splash *s) {
  if (s->landed) return;
  s->landed = TRUE;
  if (s->fly && s->w) od_backdrop_landed(s->w, s->tx, s->ty);
  od_backdrop_away(FALSE);
}

static gboolean splash_draw(GtkWidget *w, cairo_t *cr, Splash *s) {
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  int cw = W / OD_PX + 1, ch = H / OD_PX + 1;
  if (!s->p || s->p->w != cw || s->p->h != ch) { px_free(s->p); s->p = px_new(cw, ch); }
  gint64 now = g_get_monotonic_time();
  double t = (now - s->start) / 1e6, o = s->out ? (now - s->out) / 1e6 : -1;
  int cx = cw / 2, cy = ch / 2 - 6;
  px_clear(s->p, HEX(od_theme_hex(0)));
  if (o < 0 || !s->fly) intro(s, o < 0 ? t : s->seen, cx, cy);
  if (o >= 0) dissolve(s, o / OPEN, cx, cy);
  px_paint(cr, s->p, 0, 0);
  if (o >= 0 && s->fly && !s->landed) {
    int tx, ty;
    if (od_backdrop_seat(w, &tx, &ty)) { s->tx = tx; s->ty = ty; }
    double u = CLAMP(o / FLY, 0, 1), e = od_ease_in_out(u);
    double x0 = (cx - 5) * OD_PX, y0 = (cy - 6) * OD_PX, high = MAX(60, (s->ty - y0) * .25 + 70);
    double x = x0 + (s->tx - x0) * e, y = y0 + (s->ty - y0) * e - sin(u * G_PI) * high;
    x = s->tx + lround((x - s->tx) / OD_PX) * OD_PX;
    y = s->ty + lround((y - s->ty) / OD_PX) * OD_PX;
    figure(s, 0, TRUE);
    px_paint(cr, s->one, x - 4 * OD_PX, y - 10 * OD_PX + 2 * OD_PX);
  }
  return TRUE;
}

static gboolean splash_kill(gpointer w) { gtk_widget_destroy(w); return G_SOURCE_REMOVE; }

static gboolean splash_tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
  Splash *s = d;
  gint64 now = g_get_monotonic_time();
  if (!s->out && (now - s->start) / 1e6 > INTRO) od_splash_finish(w);
  gtk_widget_queue_draw(w);
  double o = s->out ? (now - s->out) / 1e6 : 0;
  if (s->fly && o >= FLY) land(s);
  if (s->out && o >= MAX(OPEN, s->fly ? FLY : 0)) { g_idle_add_full(G_PRIORITY_DEFAULT, splash_kill, g_object_ref(w), g_object_unref); return G_SOURCE_REMOVE; }
  return G_SOURCE_CONTINUE;
}

static void splash_free(gpointer p) { Splash *s = p; s->w = NULL; land(s); px_free(s->p); px_free(s->one); g_free(s); }

GtkWidget *od_splash_show(GtkOverlay *overlay) {
  if (!od_pixels_on()) return od_logo_splash_show(overlay);
  GtkWidget *w = gtk_drawing_area_new();
  if (!od_animations_enabled(w)) { g_object_ref_sink(w); g_object_unref(w); return NULL; }
  Splash *s = g_new0(Splash, 1);
  s->start = g_get_monotonic_time();
  s->w = w;
  s->one = px_new(24, 27);
  od_backdrop_away(TRUE);
  g_object_set_data_full(G_OBJECT(w), "od-splash", s, splash_free);
  g_signal_connect(w, "draw", G_CALLBACK(splash_draw), s);
  gtk_widget_add_tick_callback(w, splash_tick, s, NULL);
  gtk_overlay_add_overlay(overlay, w);
  gtk_overlay_set_overlay_pass_through(overlay, w, TRUE);
  gtk_widget_show(w);
  return w;
}

void od_splash_finish(GtkWidget *w) {
  if (!od_pixels_on()) { od_logo_splash_finish(w); return; }
  Splash *s = g_object_get_data(G_OBJECT(w), "od-splash");
  if (!s || s->out) return;
  s->out = g_get_monotonic_time();
  s->seen = (s->out - s->start) / 1e6;
  s->fly = s->seen > GROWN && od_backdrop_seat(w, &s->tx, &s->ty);
  if (!s->fly) land(s);
}
