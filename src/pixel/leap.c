#include "pixel/leap.h"
#include "pixel/px.h"
#include "theme.h"
#include "ui.h"
#include <math.h>

#define TIME .62
enum { PAD = 5, TRAIL = 9 };

typedef struct {
  GtkWidget *to; OdSeat in; void (*landed)(gpointer); gpointer data;
  double x0, y0, x, y;
  int tx, ty;
  gint64 asked, start;
  struct { int x, y; } trail[TRAIL];
  int steps;
  Px *p;
} Leap;

static GtkWidget *over_of(GtkWidget *any) { GtkWidget *top = gtk_widget_get_toplevel(any); return g_object_get_data(G_OBJECT(top), "od-overlay"); }
static GtkWidget *flying(GtkWidget *any) { GtkWidget *o = over_of(any); return o ? g_object_get_data(G_OBJECT(o), "od-leap") : NULL; }

static gboolean gone(gpointer w) { gtk_widget_destroy(w); return G_SOURCE_REMOVE; }

static void finish(GtkWidget *w, Leap *l, gboolean now) {
  GObject *o = G_OBJECT(gtk_widget_get_parent(w));
  if (o && g_object_get_data(o, "od-leap") == w) g_object_set_data(o, "od-leap", NULL);
  void (*f)(gpointer) = l->landed;
  l->landed = NULL;
  if (f) f(l->data);
  gtk_widget_hide(w);
  if (now) gtk_widget_destroy(w); else g_idle_add_full(G_PRIORITY_DEFAULT, gone, g_object_ref(w), g_object_unref);
}

static gboolean tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
  Leap *l = d;
  gint64 now = g_get_monotonic_time();
  if (!l->landed) return G_SOURCE_REMOVE;
  int x, y;
  gboolean known = l->to && gtk_widget_get_mapped(l->to) && l->in(l->to, w, &x, &y);
  if (!known) { if (l->start || now - l->asked > 700000) { finish(w, l, FALSE); return G_SOURCE_REMOVE; } return G_SOURCE_CONTINUE; }
  if (!l->start) l->start = now;
  l->tx = x; l->ty = y;
  double u = CLAMP((now - l->start) / 1e6 / TIME, 0, 1);
  if (u >= 1) { finish(w, l, FALSE); return G_SOURCE_REMOVE; }
  double s = u < .12 ? 0 : (u - .12) / .88, e = s * s * (3 - 2 * s), high = MIN(130, MAX(24, MIN(l->y0, y) - 10.));
  l->x = l->x0 + (x - l->x0) * (s * .6 + e * .4);
  l->y = l->y0 + (y - l->y0) * e - sin(s * G_PI) * high;
  l->x = x + lround((l->x - x) / OD_PX) * OD_PX;
  l->y = y + lround((l->y - y) / OD_PX) * OD_PX;
  if ((int)(u * 22) > l->steps) { l->steps = u * 22; l->trail[l->steps % TRAIL].x = l->x + PM_W * OD_PX / 2; l->trail[l->steps % TRAIL].y = l->y + 8 * OD_PX; }
  gtk_widget_queue_draw(w);
  return G_SOURCE_CONTINUE;
}

static gboolean draw(GtkWidget *w, cairo_t *cr, Leap *l) {
  double u = l->start ? (g_get_monotonic_time() - l->start) / 1e6 / TIME : 0;
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
  for (int k = 1; k < TRAIL && k < l->steps; k++) {
    int i = (l->steps - k + TRAIL * 4) % TRAIL, s = k < 5 ? 2 : 1;
    if (!l->trail[i].x) continue;
    Rgb c = px_rgb(px_brand[(l->steps - k) & 3]);
    cairo_set_source_rgb(cr, c.r, c.g, c.b);
    cairo_rectangle(cr, l->tx + lround((l->trail[i].x - l->tx) / (double)OD_PX) * OD_PX, l->ty + lround((l->trail[i].y - l->ty) / (double)OD_PX) * OD_PX, s * OD_PX, s * OD_PX);
    cairo_fill(cr);
  }
  px_clear(l->p, 0);
  PxRig r = px_rig(u < .12 ? PM_STAND : PM_JOY, u < .12 ? 0 : .3, 0, 0);
  if (u < .12) { r.up = -2; r.eye = PE_HAPPY; }
  else { r.up = 0; r.hand[0][0] = -3; r.hand[1][0] = 13; r.hand[0][1] = r.hand[1][1] = u < .7 ? 4 : 2; for (int k = 0; k < 2; k++) { r.foot[k][0] = k ? 1 : -1; r.foot[k][1] = u < .5 ? 1 : 0; } if (l->tx < l->x0) r.lean = -1; else r.lean = 1; }
  px_rig_draw(l->p, PAD, PAD + 2, &r, FALSE, NULL, NULL);
  if (od_theme_light()) px_outline(l->p);
  px_paint(cr, l->p, l->x - PAD * OD_PX, l->y - (PAD + 2) * OD_PX);
  return FALSE;
}

static void leap_free(gpointer p) { Leap *l = p; if (l->to) g_object_remove_weak_pointer(G_OBJECT(l->to), (gpointer *)&l->to); px_free(l->p); g_free(l); }

void od_leap(GtkWidget *from, OdSeat out, GtkWidget *to, OdSeat in, void (*landed)(gpointer), gpointer data) {
  GtkWidget *o = over_of(from), *was = flying(from);
  int x, y;
  Leap *old = was ? g_object_get_data(G_OBJECT(was), "od-leaper") : NULL;
  if (old) { x = old->x; y = old->y; old->landed = NULL; g_object_set_data(G_OBJECT(o), "od-leap", NULL); gtk_widget_destroy(was); }
  else if (!o || !out(from, o, &x, &y)) { landed(data); return; }
  Leap *l = g_new0(Leap, 1);
  *l = (Leap){.to = to, .in = in, .landed = landed, .data = data, .x0 = x, .y0 = y, .x = x, .y = y, .tx = x, .ty = y, .asked = g_get_monotonic_time()};
  g_object_add_weak_pointer(G_OBJECT(to), (gpointer *)&l->to);
  l->p = px_new(PM_W + 2 * PAD, PM_H + PAD + 5);
  GtkWidget *w = gtk_drawing_area_new();
  g_object_set_data_full(G_OBJECT(w), "od-leaper", l, leap_free);
  g_object_set_data(G_OBJECT(o), "od-leap", w);
  g_signal_connect(w, "draw", G_CALLBACK(draw), l);
  gtk_widget_add_tick_callback(w, tick, l, NULL);
  gtk_overlay_add_overlay(GTK_OVERLAY(o), w);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(o), w, TRUE);
  gtk_widget_show(w);
}

gboolean od_leaping(GtkWidget *any) { return flying(any) != NULL; }
void od_leap_stop(GtkWidget *any) { GtkWidget *w = flying(any); if (w) finish(w, g_object_get_data(G_OBJECT(w), "od-leaper"), TRUE); }
