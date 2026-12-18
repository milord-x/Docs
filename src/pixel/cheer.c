#include "pixel/cheer.h"
#include "pixel/px.h"
#include "settings.h"
#include "mode.h"
#include "ui.h"
#include <math.h>
#include <string.h>

enum { CW = 56, CH = 34, AT = 22 };
#define LIFE 1.75

typedef struct { OdCheer kind; int way; Px *p; gint64 start; } Cheer;

static void piece(Px *p, double t, int k, double from) {
  guint32 r = px_hash(k, 91);
  double a = t - from - (r & 7) * .012;
  if (a <= 0) return;
  double vx = ((r >> 4 & 255) / 255. - .5) * 92, vy = 34 + (r >> 12 & 15) * 1.1;
  double x = AT + 5 + vx * (1 - exp(-a * 2.6)) / 1.5, y = CH - 14 - vy * a + 34 * a * a;
  int w = (int)(a * 9 + k) & 1;
  if (a < 1.35) px_rect(p, lround(x), lround(y), 1 + w, 1, px_brand[k & 3]);
}

static void render(Cheer *c, double t) {
  Px *p = c->p;
  px_clear(p, 0);
  double up = od_ease_out_cubic(t / .2), down = CLAMP((t - LIFE + .25) / .2, 0, 1);
  int y = CH - PM_H + lround((1 - up) * 19 + down * down * 19);
  gboolean in = t > .2 && t < LIFE - .25;
  if (c->kind == OD_CHEER_SAD) {
    px_mascot(p, AT, y, PM_SAD, t, 0, 1, FALSE, NULL, NULL);
    px_outline(p);
    int a = (int)(t * 9) % 9;
    if (in && a < 6) px_set(p, AT + 3, y + 8 + a, px_brand[0]);
    return;
  }
  if (c->way != 2 || !in) for (int k = 0; k < 26; k++) piece(p, t, k, .22);
  Px *one = px_new(p->w, p->h);
  px_mascot(one, AT, y, in ? PM_JOY : PM_STAND, in ? t - .2 : 0, 0, 0, FALSE, NULL, NULL);
  px_outline(one);
  for (int i = 0; i < p->w * p->h; i++) if (one->d[i]) p->d[i] = one->d[i];
  px_free(one);
  if (c->way == 1 && in) {
    static const int at[7][2] = {{0, 3}, {1, 4}, {2, 5}, {3, 4}, {4, 3}, {5, 2}, {6, 1}};
    int n = CLAMP((int)((t - .25) * 26), 0, 7);
    for (int i = 0; i < n; i++) px_rect(p, AT + 19 + at[i][0], 4 + at[i][1], 1, 2, px_brand[1]);
  } else if (c->way == 2 && in) {
    static const char heart[] = "#.#\n###\n.#.";
    for (int k = 0; k < 4; k++) {
      double a = t - .25 - k * .12;
      if (a < 0 || a > .95) continue;
      const PxPal pal[] = {{'#', px_brand[(k + 3) & 3]}, {0}};
      px_art(p, AT + 5 + (k & 1 ? 12 + k : -11 - k) + lround(sin(a * 7 + k) * 1.2), CH - 14 - lround(a * 17), heart, pal, FALSE, NULL, NULL);
    }
  }
}

static gboolean draw(GtkWidget *w, cairo_t *cr, Cheer *c) {
  render(c, (g_get_monotonic_time() - c->start) / 1e6);
  px_paint(cr, c->p, 0, 0);
  return TRUE;
}

static gboolean gone(gpointer w) { gtk_widget_destroy(w); return G_SOURCE_REMOVE; }
static gboolean step(GtkWidget *w, GdkFrameClock *f, gpointer d) {
  Cheer *c = d;
  gtk_widget_queue_draw(w);
  if ((g_get_monotonic_time() - c->start) / 1e6 < LIFE) return G_SOURCE_CONTINUE;
  g_idle_add_full(G_PRIORITY_DEFAULT, gone, g_object_ref(w), g_object_unref);
  return G_SOURCE_REMOVE;
}
static void cheer_free(gpointer p) { Cheer *c = p; px_free(c->p); g_free(c); }

static void forget(GtkWidget *w, GObject *over) { if (g_object_get_data(over, "od-cheer") == w) g_object_set_data(over, "od-cheer", NULL); }

void od_cheer(GtkWidget *any, OdCheer kind, const char *message) {
  static gint64 last[2];
  static int way;
  GtkWidget *pill = od_toast_show(any, message), *over = pill ? gtk_widget_get_parent(pill) : NULL;
  gint64 now = g_get_monotonic_time();
  gboolean again = last[kind] && now - last[kind] < 12 * G_USEC_PER_SEC;
  if (!again) last[kind] = now;
  if (!over || again || !od_pixels_on() || !od_setting_bool("reactions", TRUE) || !od_animations_enabled(over)) return;
  GtkWidget *old = g_object_get_data(G_OBJECT(over), "od-cheer");
  if (old) gtk_widget_destroy(old);
  Cheer *c = g_new0(Cheer, 1);
  c->kind = kind;
  c->way = kind == OD_CHEER_SAVED ? way++ % 3 : 0;
  c->p = px_new(CW, CH);
  c->start = now;
  int h;
  GtkWidget *w = gtk_drawing_area_new();
  gtk_widget_get_preferred_height(gtk_bin_get_child(GTK_BIN(pill)), NULL, &h);
  gtk_widget_set_size_request(w, CW * OD_PX, CH * OD_PX);
  gtk_widget_set_halign(w, GTK_ALIGN_CENTER);
  gtk_widget_set_valign(w, GTK_ALIGN_END);
  gtk_widget_set_margin_bottom(w, gtk_widget_get_margin_bottom(pill) + h);
  g_object_set_data_full(G_OBJECT(w), "od-cheer", c, cheer_free);
  g_object_set_data(G_OBJECT(over), "od-cheer", w);
  g_signal_connect(w, "destroy", G_CALLBACK(forget), over);
  g_signal_connect(w, "draw", G_CALLBACK(draw), c);
  gtk_widget_add_tick_callback(w, step, c, NULL);
  gtk_overlay_add_overlay(GTK_OVERLAY(over), w);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(over), w, TRUE);
  gtk_widget_show(w);
}
