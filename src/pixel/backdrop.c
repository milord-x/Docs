#include "theme.h"
#include "pixel/backdrop.h"
#include "pixel/scene.h"
#include "pixel/words.h"
#include "settings.h"
#include "outside.h"
#include "mode.h"
#include "i18n.h"
#include "ui.h"
#include <math.h>
#include <string.h>

struct Backdrop {
  GtkWidget *w;
  Scene *scene;
  guint32 *last;
  size_t cells;
  cairo_surface_t *blur;
  guint timer;
  int middle;
  guint look;
  SkyDress dress;
  double shown, from, lit;
  gint64 glide;
  gint64 t0;
  int pause;
  guint place, told;
  double since;
  double hx, hy;
  GdkCursor *palm;
  guint palm_off;
  Px *was, *mix;
  cairo_surface_t *was_blur;
  gint64 turn0;
  double ox, oy;
  gboolean grows;
  guint turn_tick;
};

#define TURN_US 1000000

int od_backdrop_hero(GtkWidget *w, int h) { if (!od_pixels_on()) return CLAMP(h / 12, 18, 72); return CLAMP((int)(h * .43), 148, 620) / OD_PX * OD_PX; }

static double clock_now(void) { return sky_clock(); }

static Backdrop *front;
static gboolean away;

static double life(Backdrop *b) { return od_animations_enabled(b->w) ? (g_get_monotonic_time() - b->t0) / 1e6 : 1.5; }
static double scroll_of(Backdrop *b) { return gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(b->w))); }

#define VEIL .45

static void soften(Backdrop *b) {
  Px *s = scene_still(b->scene);
  if (b->blur) cairo_surface_destroy(b->blur);
  b->blur = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, s->w, s->h);
  guint32 *d = (guint32 *)cairo_image_surface_get_data(b->blur), *tmp = g_new(guint32, (gsize)s->w * s->h);
  memcpy(d, s->d, (size_t)s->w * s->h * 4);
  for (int i = 0; i < 2; i++) px_soften(d, s->w, s->h, 3, tmp);
  g_free(tmp);
  cairo_surface_mark_dirty(b->blur);
  gtk_widget_queue_draw(b->w);
}

static void paint_blur(Backdrop *b, cairo_t *cr, double x, double y, double alpha) {
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, OD_PX, OD_PX);
  cairo_set_source_surface(cr, b->blur, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
  cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
  cairo_paint_with_alpha(cr, alpha);
  cairo_restore(cr);
}

static double radius(Backdrop *b, double *u_) {
  double u = CLAMP((g_get_monotonic_time() - b->turn0) / (double)TURN_US, 0, 1), W = b->mix ? b->mix->w : 0, H = b->mix ? b->mix->h : 0;
  double far = MAX(MAX(hypot(b->ox, b->oy), hypot(W - b->ox, b->oy)), MAX(hypot(b->ox, H - b->oy), hypot(W - b->ox, H - b->oy))) + 3;
  if (u_) *u_ = u;
  return b->grows ? far * od_ease_out_cubic(u) : far * (1 - od_ease_out_cubic(u));
}

static Px *turning(Backdrop *b, Px *f) {
  if (!b->turn0 || !b->was || b->was->w != f->w || b->was->h != f->h) return f;
  if (!b->mix || b->mix->w != f->w || b->mix->h != f->h) { px_free(b->mix); b->mix = px_new(f->w, f->h); }
  double r = radius(b, NULL);
  int spark = (int)(g_get_monotonic_time() / 60000);
  for (int y = 0; y < f->h; y++) for (int x = 0; x < f->w; x++) {
    double d = hypot(x + .5 - b->ox, y + .5 - b->oy);
    gboolean in = d < r;
    guint32 c = in == b->grows ? f->d[y * f->w + x] : b->was->d[y * f->w + x];
    if (r > 1.5 && d > r - 2 && d < r + 1) {
      guint32 h = px_hash(x * 7 + y, (int)(atan2(y - b->oy, x - b->ox) * 40));
      c = d < r - 1 ? (h % 5 == 0 ? HEX(0x1497e0) : HEX(0xfff2b0)) : h % 3 == 0 ? HEX(0xffffff) : HEX(0xffc800);
    } else if (r > 3 && d >= r + 1 && d < r + 5 && px_hash(x * 13 + y * 7, spark) % 97 < 3) c = HEX(0xffe680);
    b->mix->d[y * f->w + x] = c;
  }
  return b->mix;
}

static void turn_end(Backdrop *b) {
  if (b->turn_tick) gtk_widget_remove_tick_callback(b->w, b->turn_tick);
  b->turn_tick = 0; b->turn0 = 0;
  g_clear_pointer(&b->was, px_free);
  if (b->was_blur) cairo_surface_destroy(b->was_blur);
  b->was_blur = NULL;
}

static void paint_soft(Backdrop *b, cairo_t *cr, double x, double y, double alpha) {
  paint_blur(b, cr, x, y, alpha);
  if (!b->turn0 || !b->was_blur) return;
  double r = radius(b, NULL) * OD_PX;
  cairo_save(cr);
  cairo_new_path(cr);
  if (b->grows) { cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD); cairo_rectangle(cr, -1e5, -1e5, 2e5, 2e5); }
  cairo_arc(cr, x + b->ox * OD_PX, y + b->oy * OD_PX, MAX(r, 0), 0, 2 * G_PI);
  cairo_clip(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, OD_PX, OD_PX);
  cairo_set_source_surface(cr, b->was_blur, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
  cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
  cairo_paint_with_alpha(cr, alpha);
  cairo_restore(cr);
}

static gboolean turn_step(GtkWidget *w, GdkFrameClock *c, gpointer data) {
  Backdrop *b = data;
  double u;
  radius(b, &u);
  gtk_widget_queue_draw(w);
  if (u < 1) return G_SOURCE_CONTINUE;
  b->turn_tick = 0;
  turn_end(b);
  return G_SOURCE_REMOVE;
}

static void light(Backdrop *b) {
  Sky k;
  sky_at(&k, b->shown, od_outside_place());
  b->place = od_outside_age();
  scene_light(b->scene, &k);
  b->lit = b->shown;
  b->dress = k.feast ? SKY_NEW_YEAR : k.spook ? SKY_HALLOWEEN : k.nauryz == 2 ? SKY_NAURYZ : SKY_PLAIN;
  b->look = od_theme_age();
  soften(b);
}

static gboolean fit(Backdrop *b) {
  int w = gtk_widget_get_allocated_width(b->w), h = gtk_widget_get_allocated_height(b->w);
  if (w < 20 || h < 20) return FALSE;
  if (!b->shown) b->shown = clock_now();
  int cw = (w + OD_PX - 1) / OD_PX, ch = (h + OD_PX - 1) / OD_PX;
  if (!scene_resize(b->scene, cw, ch, od_backdrop_hero(b->w, h) / OD_PX, (b->middle ? b->middle : w / 2) / OD_PX) && b->last && b->look == od_theme_age()) return TRUE;
  light(b);
  Px *f = scene_frame(b->scene, life(b));
  b->cells = (size_t)f->w * f->h;
  g_free(b->last);
  b->last = g_memdup2(f->d, b->cells * 4);
  return TRUE;
}

static void sized(GtkWidget *w, GdkRectangle *a, Backdrop *b) { fit(b); }
static void restyled(GtkWidget *w, Backdrop *b) { if (b->last && b->look != od_theme_age()) light(b); }

static void weather(Backdrop *b) {
  double t = life(b);
  gboolean soft = od_animations_enabled(b->w);
  od_outside_want();
  gboolean first = !b->told && od_outside_remembered();
  if (b->told == od_outside_age() || (soft && !first && (away || t - b->since < 1.2))) return;
  if (first) soft = FALSE;
  b->told = od_outside_age();
  const OdWeather *w = od_outside_weather();
  int deg = 0;
  gboolean show = od_outside_degrees(&deg);
  if (w) {
    Wx x = wx_make(w->code, w->cloud, w->degrees, w->wind, w->from, w->depth);
    scene_weather(b->scene, &x, t, soft);
  } else scene_weather(b->scene, NULL, t, soft);
  scene_degrees(b->scene, show, deg, t);
}

static void step(Backdrop *b) {
  if (!fit(b)) return;
  weather(b);
  gint64 mono = g_get_monotonic_time();
  double now = clock_now();
  if (!b->glide && fabs(now - b->shown) > 90 && od_animations_enabled(b->w)) { b->glide = mono; b->from = b->shown; }
  if (b->glide) {
    double u = (mono - b->glide) / 3.5e6, gap = fmod(now - b->from, 86400);
    if (fabs(now - b->from) > 86400) b->from = now - gap;
    b->shown = b->from + (now - b->from) * od_ease_in_out(u);
    if (u >= 1) { b->glide = 0; b->shown = now; }
  } else b->shown = now;
  gboolean all = scene_turns(b->scene, life(b)) || fabs(b->shown - b->lit) > 15;
  if (all) light(b);
  int x = -1, y = -1;
  GdkWindow *g = gtk_widget_get_window(b->w);
  GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(b->w));
  if (g && seat && gdk_seat_get_pointer(seat)) {
    GtkAllocation a;
    gtk_widget_get_allocation(b->w, &a);
    gdk_window_get_device_position(g, gdk_seat_get_pointer(seat), &x, &y, NULL);
    if (x < a.x || y < a.y || x >= a.x + a.width || y >= a.y + a.height) x = y = -1; else { x = (x - a.x) / OD_PX; y = (y - a.y) / OD_PX; }
  }
  scene_look(b->scene, x, y);
  Px *f = scene_frame(b->scene, life(b));
  if (all) { gtk_widget_queue_draw(b->w); memcpy(b->last, f->d, b->cells * 4); return; }
  if (scroll_of(b) >= od_backdrop_hero(b->w, gtk_widget_get_allocated_height(b->w)) * .7) { memcpy(b->last, f->d, b->cells * 4); return; }
  enum { T = 8 };
  cairo_region_t *r = cairo_region_create();
  for (int ty = 0; ty < f->h; ty += T) for (int tx = 0; tx < f->w; tx += T) {
    int tw = MIN(T, f->w - tx);
    for (int j = ty; j < MIN(ty + T, f->h); j++)
      if (memcmp(f->d + j * f->w + tx, b->last + j * f->w + tx, tw * 4)) { cairo_rectangle_int_t q = {tx * OD_PX, ty * OD_PX, T * OD_PX, T * OD_PX}; cairo_region_union_rectangle(r, &q); break; }
  }
  if (!cairo_region_is_empty(r)) {
    memcpy(b->last, f->d, b->cells * 4);
    GtkAllocation a;
    gtk_widget_get_allocation(b->w, &a);
    cairo_region_translate(r, a.x, a.y);
    gtk_widget_queue_draw_region(b->w, r);
  }
  cairo_region_destroy(r);
}

static int pause_of(Backdrop *b) {
  if (od_animations_enabled(b->w)) return 1000 / scene_pace(b->scene);
  return od_outside_on() && !od_outside_weather() ? 2000 : 20000;
}

static gboolean tick(gpointer data) {
  Backdrop *b = data;
  step(b);
  int pause = pause_of(b);
  if (pause == b->pause) return G_SOURCE_CONTINUE;
  b->pause = pause;
  b->timer = g_timeout_add(pause, tick, b);
  return G_SOURCE_REMOVE;
}

static gboolean draw(GtkWidget *w, cairo_t *cr, Backdrop *b) {
  if (!b->last) return FALSE;
  Px *f = turning(b, scene_frame(b->scene, life(b)));
  double s = CLAMP(scroll_of(b) / (od_backdrop_hero(w, gtk_widget_get_allocated_height(w)) * .7), 0, 1);
  if (s < 1) px_paint(cr, f, 0, 0);
  if (s > 0) {
    paint_soft(b, cr, 0, 0, s);
    od_src(cr, 0, VEIL * s);
    cairo_paint(cr);
  }
  return FALSE;
}

static void greet(Backdrop *b) {
  static gboolean done;
  if (done || !od_animations_enabled(b->w) || (g_getenv("OD_SNAPSHOT") && !g_getenv("OD_SPLASH"))) return;
  done = TRUE;
  GDateTime *now = g_date_time_new_now_local();
  char *day = g_date_time_format(now, "%Y-%m-%d"), *was = od_setting_string("greeted", ""), *who = g_strstrip(od_setting_string("author", ""));
  for (char *c = who; *c; c++) if ((guchar)*c < 32) *c = ' ';
  if (!od_setting_bool("met", FALSE)) {
    scene_say(b->scene, _("Привет, я Листик, я буду помогать вам с документами"));
    od_setting_set_bool("met", TRUE);
    od_setting_set_string("greeted", day);
  } else if (*who && strcmp(day, was)) {
    char *name = px_text_fit(who, 110), *bright = g_strdup_printf("\x02%s\x03", name), *all = g_strdup_printf(_("Привет, %s!"), bright);
    scene_say(b->scene, all);
    od_setting_set_string("greeted", day);
    g_free(name); g_free(bright); g_free(all);
  }
  g_free(day); g_free(was); g_free(who);
  g_date_time_unref(now);
}

static gboolean order_act(gpointer d) { Backdrop *b = d; if (front == b) scene_order(b->scene, (int)g_ascii_strtoll(g_getenv("OD_ACT"), NULL, 10), -1, life(b)); return G_SOURCE_REMOVE; }

static void mapped(GtkWidget *w, Backdrop *b) {
  front = b;
  scene_habits(b->scene, od_setting_bool("passing", TRUE), od_setting_int("listik", 1));
  scene_hello(b->scene, life(b), away);
  b->shown = clock_now();
  b->glide = 0;
  if (b->last && (fabs(b->shown - b->lit) > 15 || b->dress != sky_dress() || b->place != od_outside_age())) light(b);
  b->since = life(b);
  if (!b->timer) b->timer = g_timeout_add(b->pause = pause_of(b), tick, b);
  if (!away) greet(b);
  static gboolean ordered;
  if (!ordered && g_getenv("OD_ACT")) { ordered = TRUE; g_timeout_add_seconds(3, order_act, b); }
}
static void unmapped(GtkWidget *w, Backdrop *b) { turn_end(b); if (b->palm_off) { g_source_remove(b->palm_off); b->palm_off = 0; b->hx = -1; } if (front == b) front = NULL; if (b->timer) g_source_remove(b->timer); b->timer = 0; }

static SceneSpot spot(Backdrop *b, GdkWindow *g, double x, double y) {
  GtkWidget *v = gtk_bin_get_child(GTK_BIN(b->w));
  if (!GTK_IS_VIEWPORT(v)) return SCENE_NOTHING;
  if (g == gtk_viewport_get_bin_window(GTK_VIEWPORT(v))) y -= scroll_of(b);
  else if (g != gtk_viewport_get_view_window(GTK_VIEWPORT(v))) return SCENE_NOTHING;
  return scroll_of(b) > 40 || !b->last ? SCENE_NOTHING : scene_hit(b->scene, x / OD_PX, y / OD_PX);
}

static gboolean press(GtkWidget *v, GdkEventButton *e, Backdrop *b) {
  SceneSpot s = e->type == GDK_BUTTON_PRESS && e->button == 1 ? spot(b, e->window, e->x, e->y) : SCENE_NOTHING;
  if (!s || s == SCENE_SEAT) return FALSE;
  scene_poke(b->scene, s, life(b));
  if (s != SCENE_MASCOT && s != SCENE_CAT) soften(b);
  else gtk_widget_queue_draw(b->w);
  return TRUE;
}

static GdkCursor *palm(GtkWidget *w) {
  static const char a[] = "....kk.....\n..kkwwkk...\n.kwkwwkwkk.\n.kwkwwkwkwk\n.kwkwwkwkwk\nkkwwwwwwwwk\nkwkwwwwwwwk\nkwwwwwwwwwk\n.kwwwwwwwwk\n..kwwwwwwk.\n...kkkkkk..";
  static const PxPal pal[] = {{'k', HEX(0x15171c)}, {'w', HEX(0xffffff)}, {0}};
  int k = gtk_widget_get_scale_factor(w);
  Px *p = px_new(11, 11);
  px_clear(p, 0);
  px_art(p, 0, 0, a, pal, FALSE, NULL, NULL);
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 11 * OD_PX * k, 11 * OD_PX * k);
  cairo_surface_set_device_scale(s, k, k);
  cairo_t *cr = cairo_create(s);
  px_paint(cr, p, 0, 0);
  cairo_destroy(cr);
  GdkCursor *c = gdk_cursor_new_from_surface(gtk_widget_get_display(w), s, 5 * OD_PX, 5 * OD_PX);
  cairo_surface_destroy(s);
  px_free(p);
  return c;
}

static gboolean palm_away(gpointer d) {
  Backdrop *b = d;
  GtkWidget *v = gtk_bin_get_child(GTK_BIN(b->w));
  b->palm_off = 0; b->hx = -1;
  if (GTK_IS_VIEWPORT(v)) gdk_window_set_cursor(gtk_viewport_get_view_window(GTK_VIEWPORT(v)), NULL);
  return G_SOURCE_REMOVE;
}

static gboolean near_cat(Backdrop *b, GdkWindow *g, double x, double y) {
  GtkWidget *v = gtk_bin_get_child(GTK_BIN(b->w));
  if (g == gtk_viewport_get_bin_window(GTK_VIEWPORT(v))) y -= scroll_of(b);
  return scene_near_cat(b->scene, x / OD_PX, y / OD_PX);
}

static gboolean motion(GtkWidget *v, GdkEventMotion *e, Backdrop *b) {
  SceneSpot s = spot(b, e->window, e->x, e->y);
  GdkWindow *g = gtk_viewport_get_view_window(GTK_VIEWPORT(v));
  scene_seat_label(b->scene, _("Домик Листика"), s == SCENE_SEAT, life(b));
  gboolean near = b->palm_off || s == SCENE_CAT ? near_cat(b, e->window, e->x, e->y) : FALSE;
  if (s == SCENE_CAT || (b->hx >= 0 && near)) {
    if (b->hx >= 0) scene_stroke(b->scene, hypot(e->x_root - b->hx, e->y_root - b->hy) / OD_PX, life(b));
    b->hx = e->x_root; b->hy = e->y_root;
    if (!b->palm) b->palm = palm(v);
    gdk_window_set_cursor(g, b->palm);
    if (b->palm_off) { g_source_remove(b->palm_off); b->palm_off = 0; }
    if (s != SCENE_CAT) b->palm_off = g_timeout_add(650, palm_away, b);
    return FALSE;
  }
  if (b->hx >= 0 && !b->palm_off) b->palm_off = g_timeout_add(500, palm_away, b);
  if (b->palm_off) return FALSE;
  b->hx = -1;
  GdkCursor *c = s && s != SCENE_SEAT ? gdk_cursor_new_from_name(gtk_widget_get_display(v), "pointer") : NULL;
  gdk_window_set_cursor(g, c);
  g_clear_object(&c);
  return FALSE;
}

static gboolean left_room(GtkWidget *v, GdkEventCrossing *e, Backdrop *b) { scene_seat_label(b->scene, _("Домик Листика"), FALSE, life(b)); gtk_widget_queue_draw(b->w); return FALSE; }

static void scrolled(GtkAdjustment *a, GtkWidget *w) { gtk_widget_queue_draw(w); }

static void backdrop_free(gpointer p) {
  Backdrop *b = p;
  if (front == b) front = NULL;
  if (b->timer) g_source_remove(b->timer);
  if (b->blur) cairo_surface_destroy(b->blur);
  g_clear_object(&b->palm);
  if (b->palm_off) g_source_remove(b->palm_off);
  g_clear_pointer(&b->was, px_free);
  px_free(b->mix);
  if (b->was_blur) cairo_surface_destroy(b->was_blur);
  scene_free(b->scene);
  g_free(b->last);
  g_free(b);
}

Backdrop *od_backdrop_new(GtkWidget *w) {
  if (!od_pixels_on()) return NULL;
  Backdrop *b = g_new0(Backdrop, 1);
  b->w = w;
  b->scene = scene_new();
  b->hx = -1;
  b->t0 = g_get_monotonic_time() - (gint64)(5 + g_random_int_range(0, 4000)) * G_USEC_PER_SEC;
  g_object_set_data_full(G_OBJECT(w), "od-backdrop", b, backdrop_free);
  g_signal_connect(w, "draw", G_CALLBACK(draw), b);
  g_signal_connect(w, "size-allocate", G_CALLBACK(sized), b);
  g_signal_connect(w, "style-updated", G_CALLBACK(restyled), b);
  g_signal_connect(w, "map", G_CALLBACK(mapped), b);
  g_signal_connect(w, "unmap", G_CALLBACK(unmapped), b);
  g_signal_connect_object(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(w)), "value-changed", G_CALLBACK(scrolled), w, 0);
  GtkWidget *v = gtk_bin_get_child(GTK_BIN(w));
  gtk_widget_add_events(v, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
  g_signal_connect(v, "leave-notify-event", G_CALLBACK(left_room), b);
  g_signal_connect(v, "button-press-event", G_CALLBACK(press), b);
  g_signal_connect(v, "motion-notify-event", G_CALLBACK(motion), b);
  return b;
}

gboolean od_backdrop_seat(GtkWidget *rel, int *x, int *y) {
  int cx, cy;
  if (!front || !fit(front) || scroll_of(front) > 0 || !scene_seat(front->scene, &cx, &cy)) return FALSE;
  return gtk_widget_translate_coordinates(front->w, rel, cx * OD_PX, cy * OD_PX, x, y);
}

void od_backdrop_landed(GtkWidget *rel, int x, int y) {
  int bx, by;
  if (front && gtk_widget_translate_coordinates(rel, front->w, x, y, &bx, &by)) scene_landed(front->scene, (int)lround((double)bx / OD_PX));
}

void od_backdrop_away(gboolean on) {
  away = on;
  if (front) { scene_hello(front->scene, life(front), on); if (!on) greet(front); gtk_widget_queue_draw(front->w); }
}

void od_backdrop_middle(Backdrop *b, int x) { if (b && b->middle != x) { b->middle = x; gtk_widget_queue_draw(b->w); } }

static gboolean glass(GtkWidget *c, cairo_t *cr, Backdrop *b) {
  int x, y, w = gtk_widget_get_allocated_width(c), h = gtk_widget_get_allocated_height(c), r = 0;
  if (!b->blur || !gtk_widget_translate_coordinates(c, b->w, 0, 0, &x, &y)) return FALSE;
  GtkStyleContext *sc = gtk_widget_get_style_context(c);
  gtk_style_context_get(sc, gtk_style_context_get_state(sc), GTK_STYLE_PROPERTY_BORDER_RADIUS, &r, NULL);
  r = CLAMP(r, 0, MIN(w, h) / 2);
  cairo_save(cr);
  cairo_new_sub_path(cr);
  cairo_arc(cr, w - r, r, r, -G_PI / 2, 0);
  cairo_arc(cr, w - r, h - r, r, 0, G_PI / 2);
  cairo_arc(cr, r, h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, r, r, r, G_PI, G_PI * 1.5);
  cairo_close_path(cr);
  cairo_clip(cr);
  paint_soft(b, cr, -x, -y, 1);
  double k = CLAMP(scroll_of(b) / (od_backdrop_hero(b->w, gtk_widget_get_allocated_height(b->w)) * .7), 0, 1);
  if (k > 0) { od_src(cr, 0, VEIL * k); cairo_paint(cr); }
  cairo_pattern_t *sheen = cairo_pattern_create_linear(0, 0, 0, h);
  cairo_pattern_add_color_stop_rgba(sheen, 0, 1, 1, 1, .10);
  cairo_pattern_add_color_stop_rgba(sheen, .45, 1, 1, 1, .03);
  cairo_pattern_add_color_stop_rgba(sheen, 1, 1, 1, 1, 0);
  cairo_set_source(cr, sheen);
  cairo_paint(cr);
  cairo_pattern_destroy(sheen);
  cairo_restore(cr);
  return FALSE;
}

void od_backdrop_glass(Backdrop *b, GtkWidget *c) {
  if (b) g_signal_connect(c, "draw", G_CALLBACK(glass), b);
}

void od_backdrop_nauryz(Backdrop *b, int x, int y, gboolean on) {
  sky_nauryz_welcome(on);
  px_hat = (int)sky_dress();
  if (!b) return;
  turn_end(b);
  if (b->last && b->cells && od_animations_enabled(b->w) && gtk_widget_get_mapped(b->w)) {
    Px *f = scene_frame(b->scene, life(b));
    b->was = px_new(f->w, f->h);
    memcpy(b->was->d, b->last, MIN(b->cells, (size_t)f->w * f->h) * 4);
    b->was_blur = b->blur; b->blur = NULL;
    b->ox = (double)x / OD_PX; b->oy = (double)y / OD_PX; b->grows = on;
    b->turn0 = g_get_monotonic_time();
    b->turn_tick = gtk_widget_add_tick_callback(b->w, turn_step, b, NULL);
  }
  light(b);
  scene_say(b->scene, on && od_animations_enabled(b->w) ? _("С праздником Наурыз!") : NULL);
  gtk_widget_queue_draw(b->w);
}
