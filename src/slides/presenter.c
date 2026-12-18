#include "../pixel/figure.h"
#include "shell.h"
#include "../theme.h"
#include "../mode.h"
#include "../pixel/px.h"
#include "presenter.h"
#include "scene.h"
#include "show.h"
#include "ui.h"
#include "i18n.h"
#include <math.h>
#include <string.h>

#define GRID_W 208
#define GRID_GAP 18
#define SETTLE_MS 500
#define TRACK_H ((PM_H + 4) * OD_PX)

struct SlPresenter {
  Sl *sl;
  GtkWidget *main, *win;
  GdkDisplay *display;
  GdkMonitor *home;
  int home_x, home_y;
  gboolean dual;
  gboolean swapped, full;
  int monitors;
  guint settle, check, idle, second, walk, thumb;
  gint64 keep_until;
  gboolean quitting, kept;
  struct Awake *awake;
  GtkWidget *offer;
  guint offer_timer;

  gint64 since, past;

  GtkWidget *over, *cols, *side, *track, *now, *next, *next_box, *now_label, *steps, *next_label, *notes, *notes_scroll, *no_notes, *elapsed, *clock, *page;
  GtkWidget *b_pause, *b_laser, *b_pen, *b_marker, *b_black, *b_white, *b_grid, *b_swap, *grid_box, *grid, *inks[SL_INKS];
  GtkCssProvider *note_css;
  gboolean syncing;
  guint note_stamp;

  SlScene *ahead;
  int ahead_slide, ahead_done;
  gboolean ahead_drawn;

  GHashTable *thumbs;
  int grid_at;
  double pos;
  gint64 walked;
  gboolean inside;
};

static void sync_all(SlPresenter *p);
static void window_close(SlPresenter *p);
static void window_open(SlPresenter *p);
static void arrange(SlPresenter *p);
static void offer_hide(SlPresenter *p);
static gboolean offer_old(gpointer d);

static SlSlide *slide_of(SlPresenter *p, int i) {
  GPtrArray *a = p->sl->pres->slides;
  return i >= 0 && i < (int)a->len ? a->pdata[i] : NULL;
}

static void css_class(GtkWidget *w, const char *c) { gtk_style_context_add_class(gtk_widget_get_style_context(w), c); }

static gboolean on_x11(SlPresenter *p) { return !strcmp(G_OBJECT_TYPE_NAME(p->display), "GdkX11Display"); }

static int monitor_number(SlPresenter *p, GdkMonitor *m) {
  for (int i = 0; i < gdk_display_get_n_monitors(p->display); i++) if (gdk_display_get_monitor(p->display, i) == m) return i;
  return -1;
}

static GdkMonitor *other_monitor(SlPresenter *p, GdkMonitor *here) {
  GdkRectangle h, r;
  GdkMonitor *best = NULL;
  double area = 0;
  if (!here) return NULL;
  gdk_monitor_get_geometry(here, &h);
  for (int i = 0; i < gdk_display_get_n_monitors(p->display); i++) {
    GdkMonitor *m = gdk_display_get_monitor(p->display, i);
    if (m == here) continue;
    gdk_monitor_get_geometry(m, &r);
    if (gdk_rectangle_intersect(&h, &r, NULL) || r.width < 2 || r.height < 2) continue;
    double a = (double)r.width * r.height * (gdk_monitor_is_primary(m) ? .5 : 1);
    if (a > area) { area = a; best = m; }
  }
  return best;
}

static GdkMonitor *monitor_of(SlPresenter *p, GtkWidget *win) {
  GdkWindow *w = win ? gtk_widget_get_window(win) : NULL;
  return w ? gdk_display_get_monitor_at_window(p->display, w) : NULL;
}

static GdkMonitor *home(SlPresenter *p) {
  if (monitor_number(p, p->home) >= 0) return p->home;
  GdkMonitor *m = gdk_display_get_primary_monitor(p->display);
  return p->home = m ? m : gdk_display_get_monitor(p->display, 0);
}

static gboolean is_full(GtkWidget *w) {
  GdkWindow *g = gtk_widget_get_window(w);
  return g && (gdk_window_get_state(g) & GDK_WINDOW_STATE_FULLSCREEN);
}

static void keep(SlPresenter *p, int ms) { p->keep_until = MAX(p->keep_until, g_get_monotonic_time() + ms * (gint64)1000); }

static gboolean check(gpointer d);

static void check_later(SlPresenter *p) {
  if (p->check) g_source_remove(p->check);
  p->check = g_timeout_add(1600, check, p);
}

static void fill_screen(SlPresenter *p, GtkWidget *w, GdkMonitor *m) {
  int n = monitor_number(p, m);
  if (n < 0) return;
  keep(p, 1500);
  if (is_full(w) && monitor_of(p, w) == m) return;
  if (w == p->main) check_later(p);
  if (on_x11(p)) {
    GdkRectangle r;
    gdk_monitor_get_geometry(m, &r);
    gtk_window_unfullscreen(GTK_WINDOW(w));
    int ww, wh;
    gtk_window_get_size(GTK_WINDOW(w), &ww, &wh);
    gtk_window_move(GTK_WINDOW(w), r.x + MAX((r.width - ww) / 2, 0), r.y + MAX((r.height - wh) / 2, 0));
  }
  gtk_window_fullscreen_on_monitor(GTK_WINDOW(w), gdk_display_get_default_screen(p->display), n);
}

static char *monitor_name(GdkMonitor *m) {
  const char *a = m ? gdk_monitor_get_model(m) : NULL, *b = m ? gdk_monitor_get_manufacturer(m) : NULL;
  if (a && *a && b && *b && !strstr(a, b)) return g_strdup_printf("%s %s", b, a);
  return g_strdup(a && *a ? a : b && *b ? b : "");
}

static void arrange(SlPresenter *p) {
  GdkMonitor *h = home(p), *o = other_monitor(p, h);
  p->monitors = gdk_display_get_n_monitors(p->display);
  if (p->dual && !o) p->dual = FALSE;
  if (!p->dual) return;
  if (!p->sl->doc->fullscreen) od_shell_fullscreen(p->main, TRUE);
  fill_screen(p, p->main, p->swapped ? h : o);
  if (p->win && p->full) fill_screen(p, p->win, p->swapped ? o : h);
}

static gboolean settled(gpointer d) {
  SlPresenter *p = d;
  p->settle = 0;
  int was = p->monitors;
  GdkMonitor *h = home(p), *o = other_monitor(p, h);
  p->monitors = gdk_display_get_n_monitors(p->display);
  if (p->dual && !o) {
    p->dual = p->swapped = FALSE;
    window_close(p);
    fill_screen(p, p->main, h);
    gtk_window_present(GTK_WINDOW(p->main));
    od_toast(p->main, _("Второй экран отключён, показ продолжается здесь"));
  } else if (p->dual) arrange(p);
  else if (o && p->monitors > was) {
    char *name = monitor_name(o), *t = *name ? g_strdup_printf(_("Подключён экран %s"), name) : g_strdup(_("Подключён второй экран"));
    offer_hide(p);
    p->offer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    css_class(p->offer, "sl-offer");
    GtkWidget *l = gtk_label_new(t), *yes = od_primary_button_new(_("Показать на нём")), *no = od_button_new("x", OD_ICON_EDIT);
    g_signal_connect_swapped(yes, "clicked", G_CALLBACK(sl_presenter_toggle), p->sl);
    g_signal_connect_swapped(no, "clicked", G_CALLBACK(offer_hide), p);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    GtkWidget *all[] = {l, yes, no};
    for (int i = 0; i < 3; i++) { gtk_widget_set_can_focus(all[i], FALSE); gtk_box_pack_start(GTK_BOX(p->offer), all[i], FALSE, FALSE, 0); }
    gtk_widget_set_halign(p->offer, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(p->offer, GTK_ALIGN_START);
    gtk_widget_set_margin_top(p->offer, 24);
    gtk_overlay_add_overlay(GTK_OVERLAY(p->win ? p->over : p->sl->overlay), p->offer);
    g_signal_connect(p->offer, "destroy", G_CALLBACK(gtk_widget_destroyed), &p->offer);
    gtk_widget_show_all(p->offer);
    p->offer_timer = g_timeout_add_seconds(20, offer_old, p);
    g_free(name);
    g_free(t);
  } else if (!o) offer_hide(p);
  if (!p->dual && p->sl->doc->fullscreen && !is_full(p->main)) fill_screen(p, p->main, h);
  if (p->win) sync_all(p);
  return G_SOURCE_REMOVE;
}

static void offer_hide(SlPresenter *p) {
  if (p->offer_timer) g_source_remove(p->offer_timer);
  p->offer_timer = 0;
  if (p->offer) gtk_widget_destroy(p->offer);
}

static gboolean offer_old(gpointer d) { SlPresenter *p = d; p->offer_timer = 0; offer_hide(p); return G_SOURCE_REMOVE; }

static void monitors_changed(GdkDisplay *d, GdkMonitor *m, SlPresenter *p) {
  keep(p, 2500);
  if (p->settle) g_source_remove(p->settle);
  p->settle = g_timeout_add(SETTLE_MS, settled, p);
}

static gboolean main_event(GtkWidget *w, GdkEvent *e, SlPresenter *p) {
  if (e->type != GDK_WINDOW_STATE || !(e->window_state.changed_mask & GDK_WINDOW_STATE_FULLSCREEN)) return FALSE;
  if (e->window_state.new_window_state & GDK_WINDOW_STATE_FULLSCREEN || !p->sl->doc->fullscreen || p->quitting) return FALSE;
  if (!p->dual && !p->settle && g_get_monotonic_time() > p->keep_until) return FALSE;
  p->kept = TRUE;
  if (!p->check) p->check = g_timeout_add(900, check, p);
  return TRUE;
}

static gboolean check(gpointer d) {
  SlPresenter *p = d;
  p->check = 0;
  if (p->settle || is_full(p->main)) { if (!p->settle) p->kept = FALSE; return G_SOURCE_REMOVE; }
  if (!p->kept) return G_SOURCE_REMOVE;
  GtkWidget *w = g_object_ref(p->main);
  GdkEvent *e = gdk_event_new(GDK_WINDOW_STATE);
  e->window_state.window = g_object_ref(gtk_widget_get_window(w));
  e->window_state.changed_mask = GDK_WINDOW_STATE_FULLSCREEN;
  e->window_state.new_window_state = gdk_window_get_state(e->window_state.window);
  p->quitting = TRUE;
  gtk_widget_event(w, e);
  gdk_event_free(e);
  g_object_unref(w);
  return G_SOURCE_REMOVE;
}

void sl_presenter_quit(Sl *sl) {
  if (sl->presenter) sl->presenter->quitting = TRUE;
  if (!sl->doc->fullscreen) { sl_view_set_presenting(sl, FALSE); return; }
  GtkWidget *w = gtk_widget_get_toplevel(sl->canvas);
  if (GTK_IS_WINDOW(w)) od_shell_fullscreen(w, FALSE);
}

static gint64 elapsed(SlPresenter *p) { return p->past + (p->since ? g_get_monotonic_time() - p->since : 0); }

static gboolean on_second(gpointer d) {
  SlPresenter *p = d;
  p->second = 0;
  if (!p->win) return G_SOURCE_REMOVE;
  gint64 e = elapsed(p), s = e / G_USEC_PER_SEC;
  char b[32];
  if (s >= 3600) g_snprintf(b, sizeof b, "%d:%02d:%02d", (int)(s / 3600), (int)(s / 60 % 60), (int)(s % 60));
  else g_snprintf(b, sizeof b, "%02d:%02d", (int)(s / 60), (int)(s % 60));
  gtk_label_set_text(GTK_LABEL(p->elapsed), b);
  GDateTime *now = g_date_time_new_now_local();
  char *c = od_format_clock(now);
  if (strcmp(c, gtk_label_get_text(GTK_LABEL(p->clock)))) gtk_label_set_text(GTK_LABEL(p->clock), c);
  g_free(c);
  gint64 wait = p->since ? G_USEC_PER_SEC - e % G_USEC_PER_SEC : G_USEC_PER_SEC - g_date_time_get_microsecond(now);
  g_date_time_unref(now);
  p->second = g_timeout_add((guint)(wait / 1000) + 4, on_second, p);
  return G_SOURCE_REMOVE;
}

static void clock_now(SlPresenter *p) {
  if (p->second) g_source_remove(p->second);
  on_second(p);
  od_icon_set_name(od_button_get_icon(p->b_pause), p->since ? "player-pause" : "player-play");
  GtkStyleContext *c = gtk_widget_get_style_context(p->elapsed);
  if (p->since) gtk_style_context_remove_class(c, "sl-paused"); else gtk_style_context_add_class(c, "sl-paused");
}

static void on_pause(GtkWidget *b, SlPresenter *p) {
  if (p->since) { p->past = elapsed(p); p->since = 0; }
  else p->since = g_get_monotonic_time();
  clock_now(p);
}

static void on_reset(GtkWidget *b, SlPresenter *p) {
  p->past = 0;
  if (p->since) p->since = g_get_monotonic_time();
  clock_now(p);
}

static void box_of(SlPresenter *p, GtkWidget *w, double *x, double *y, double *bw, double *bh) {
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), k = MIN(W / p->sl->pres->width, H / p->sl->pres->height);
  *bw = floor(p->sl->pres->width * k);
  *bh = floor(p->sl->pres->height * k);
  *x = floor((W - *bw) / 2);
  *y = floor((H - *bh) / 2);
}

static void note_text(cairo_t *cr, GtkWidget *w, const char *text, double size, double cx, double cy, double grey) {
  PangoLayout *l = gtk_widget_create_pango_layout(w, text);
  PangoFontDescription *fd = pango_font_description_from_string("sans 600");
  pango_font_description_set_absolute_size(fd, od_ui(size) * PANGO_SCALE);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  int tw, th;
  pango_layout_get_pixel_size(l, &tw, &th);
  od_src(cr, grey, 1);
  cairo_move_to(cr, round(cx - tw / 2.0), round(cy - th / 2.0));
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

static void frame(cairo_t *cr, double x, double y, double w, double h, double alpha) {
  cairo_rectangle(cr, x - .5, y - .5, w + 1, h + 1);
  od_src(cr, 1, alpha);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
}

static gboolean now_draw(GtkWidget *w, cairo_t *cr, SlPresenter *p) {
  if (!p->sl->show) return TRUE;
  double x, y, bw, bh;
  SlShowState s;
  sl_show_state(p->sl->show, &s);
  box_of(p, w, &x, &y, &bw, &bh);
  if (s.over || !s.alive) {
    od_src(cr, .04, 1);
    cairo_rectangle(cr, x, y, bw, bh);
    cairo_fill(cr);
    if (s.over) note_text(cr, w, _("Конец показа"), 20, x + bw / 2, y + bh / 2, .75);
  } else {
    cairo_save(cr);
    cairo_translate(cr, x, y);
    sl_show_paint(p->sl->show, cr, bw);
    cairo_restore(cr);
    if (s.blank) {
      cairo_set_source_rgba(cr, 0, 0, 0, .72);
      cairo_rectangle(cr, x, y, bw, bh);
      cairo_fill(cr);
      PangoLayout *l = gtk_widget_create_pango_layout(w, s.blank == 1 ? _("У зрителей чёрный экран") : _("У зрителей белый экран"));
      PangoFontDescription *fd = pango_font_description_from_string("sans 600");
      pango_font_description_set_absolute_size(fd, od_ui(18) * PANGO_SCALE);
      pango_layout_set_font_description(l, fd);
      pango_font_description_free(fd);
      int tw, th;
      pango_layout_get_pixel_size(l, &tw, &th);
      cairo_set_source_rgb(cr, 1, 1, 1);
      cairo_move_to(cr, round(x + (bw - tw) / 2), round(y + (bh - th) / 2));
      pango_cairo_show_layout(cr, l);
      g_object_unref(l);
    }
  }
  frame(cr, x, y, bw, bh, .22);
  return TRUE;
}

static gboolean ahead_work(gpointer d) {
  SlPresenter *p = d;
  p->idle = 0;
  if (!p->win || !p->sl->show) return G_SOURCE_REMOVE;
  SlShowState s;
  sl_show_state(p->sl->show, &s);
  int slide = s.over ? -1 : s.done < s.steps ? s.slide : s.next, done = s.done < s.steps ? s.done + 1 : -1;
  SlSlide *sd = slide_of(p, slide);
  double x, y, w, h;
  box_of(p, p->next, &x, &y, &w, &h);
  int f = gtk_widget_get_scale_factor(p->next), W = (int)w * f, H = (int)h * f;
  p->ahead_slide = slide;
  if (!sd || W < 8 || H < 8) { g_clear_pointer(&p->ahead, sl_scene_free); gtk_widget_queue_draw(p->next); return G_SOURCE_REMOVE; }
  if (!p->ahead || p->ahead->slide->stamp != sd->stamp || p->ahead->num != slide + 1 || p->ahead->W != W || p->ahead->H != H) {
    sl_scene_free(p->ahead);
    p->ahead = sl_scene_new(p->sl->pres, sd, slide + 1, W, H);
    p->ahead_drawn = FALSE;
  }
  GPtrArray *st = p->ahead->tl->steps;
  if (done < 0) for (done = 0; done < (int)st->len && ((SlTn *)st->pdata[done])->at_begin; ) done++;
  done = MIN(done, (int)st->len);
  if (!p->ahead_drawn || p->ahead_done != done) {
    GArray *runs = g_array_new(FALSE, FALSE, sizeof(SlRun2));
    double now = 1e7;
    for (int i = 0; i < done; i++) {
      SlRun2 r = {st->pdata[i], now - 1e5 * (done - i), 0};
      g_array_append_val(runs, r);
    }
    cairo_rectangle_int_t dirty;
    sl_scene_update(p->ahead, (SlRun2 *)runs->data, (int)runs->len, now, &dirty);
    g_array_unref(runs);
    p->ahead_drawn = TRUE;
    p->ahead_done = done;
  }
  gtk_widget_queue_draw(p->next);
  return G_SOURCE_REMOVE;
}

static void ahead_later(SlPresenter *p) { if (!p->idle) p->idle = g_timeout_add_full(G_PRIORITY_LOW, 40, ahead_work, p, NULL); }

static gboolean next_draw(GtkWidget *w, cairo_t *cr, SlPresenter *p) {
  double x, y, bw, bh;
  box_of(p, w, &x, &y, &bw, &bh);
  if (p->ahead && p->ahead->stage) {
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, bw / p->ahead->W, bw / p->ahead->W);
    cairo_set_source_surface(cr, p->ahead->stage, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
  } else {
    od_src(cr, .04, 1);
    cairo_rectangle(cr, x, y, bw, bh);
    cairo_fill(cr);
    if (p->ahead_slide < 0) note_text(cr, w, _("Конец показа"), 14, x + bw / 2, y + bh / 2, .6);
  }
  frame(cr, x, y, bw, bh, .16);
  return TRUE;
}

static void next_size(GtkWidget *w, GdkRectangle *a, SlPresenter *p) { ahead_later(p); }

static double track_goal(SlPresenter *p, const SlShowState *s) { return s->over ? 1 : s->count > 1 ? (double)s->slide / (s->count - 1) : 0; }

static void track_span(GtkWidget *w, double *x0, double *x1) {
  double pad = od_pixels_on() ? PM_W * OD_PX / 2 + OD_PX : 8;
  *x0 = pad;
  *x1 = MAX(gtk_widget_get_allocated_width(w) - pad, pad + 1);
}

static gboolean track_draw(GtkWidget *w, cairo_t *cr, SlPresenter *p) {
  SlShowState s;
  if (!p->sl->show) return TRUE;
  sl_show_state(p->sl->show, &s);
  double x0, x1, H = gtk_widget_get_allocated_height(w);
  track_span(w, &x0, &x1);
  if (x1 - x0 < 60) return TRUE;
  if (!od_pixels_on()) {
    double y = round(H / 2), at = x0 + (x1 - x0) * p->pos;
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 4);
    od_src(cr, .16, 1);
    cairo_move_to(cr, x0, y); cairo_line_to(cr, x1, y); cairo_stroke(cr);
    od_src(cr, .9, 1);
    cairo_move_to(cr, x0, y); cairo_line_to(cr, at, y); cairo_stroke(cr);
    cairo_arc(cr, at, y, 7, 0, 2 * G_PI);
    cairo_fill(cr);
    return TRUE;
  }
  int W = gtk_widget_get_allocated_width(w) / OD_PX, HH = TRACK_H / OD_PX, floor_ = HH - 2;
  Px *px = px_new(W, HH);
  px_clear(px, 0);
  int a = (int)(x0 / OD_PX), b = (int)(x1 / OD_PX), at = a + (int)lround((b - a) * p->pos);
  gboolean moving = p->walk != 0, back = moving && track_goal(p, &s) < p->pos;
  px_mascot(px, at - PM_W / 2, floor_ - PM_H, moving ? PM_WALK : s.over ? PM_JOY : PM_STAND, moving ? (back ? 80000 - at : at) / 8. + .001 : s.over ? .3 : 0, 0, 0,
            back, NULL, NULL);
  if (od_theme_light()) px_outline(px);
  px_rect(px, a, floor_, b - a + 1, 1, HEX(od_theme_hex(0x2c2c2c)));
  px_rect(px, a, floor_, at - a + 1, 1, HEX(od_theme_hex(0xe8e8e8)));
  if (s.count > 1 && (b - a) / (s.count - 1) >= 3)
    for (int i = 0; i < s.count; i++) {
      int x = a + (int)lround((double)(b - a) * i / (s.count - 1));
      px_set(px, x, floor_ + 1, HEX(od_theme_hex(x <= at ? 0xe8e8e8 : 0x2c2c2c)));
    }
  px_paint(cr, px, 0, floor((H - TRACK_H) / 2));
  px_free(px);
  return TRUE;
}

static gboolean walk_tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
  SlPresenter *p = d;
  SlShowState s;
  if (!p->sl->show) { p->walk = 0; return G_SOURCE_REMOVE; }
  sl_show_state(p->sl->show, &s);
  gint64 now = g_get_monotonic_time();
  double goal = track_goal(p, &s), far = fabs(goal - p->pos), dt = MIN((now - p->walked) / 1e6, .1);
  double go = dt * MAX(.12, far * 2.2);
  p->walked = now;
  gboolean there = far <= go;
  p->pos = there ? goal : p->pos + (goal > p->pos ? go : -go);
  gtk_widget_queue_draw(w);
  if (there) { p->walk = 0; return G_SOURCE_REMOVE; }
  return G_SOURCE_CONTINUE;
}

static void walk(SlPresenter *p, const SlShowState *s) {
  double goal = track_goal(p, s);
  if (p->walk || fabs(goal - p->pos) < 1e-6) return;
  if (!od_animations_enabled(p->track)) { p->pos = goal; gtk_widget_queue_draw(p->track); return; }
  p->walked = g_get_monotonic_time();
  p->walk = gtk_widget_add_tick_callback(p->track, walk_tick, p, NULL);
}

static gboolean track_press(GtkWidget *w, GdkEventButton *e, SlPresenter *p) {
  SlShowState s;
  double x0, x1;
  if (e->type != GDK_BUTTON_PRESS || e->button != 1 || !p->sl->show) return TRUE;
  sl_show_state(p->sl->show, &s);
  track_span(w, &x0, &x1);
  sl_show_goto(p->sl->show, (int)lround(CLAMP((e->x - x0) / (x1 - x0), 0, 1) * (s.count - 1)));
  return TRUE;
}

static gboolean steps_draw(GtkWidget *w, cairo_t *cr, SlPresenter *p) {
  SlShowState s;
  if (!p->sl->show) return TRUE;
  sl_show_state(p->sl->show, &s);
  if (!s.steps) return TRUE;
  gboolean px = od_pixels_on();
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), one = 2 * OD_PX, gap = OD_PX, y = floor((H - one) / 2);
  if (s.steps * (one + gap) > W) {
    double bw = floor(W / OD_PX) * OD_PX;
    cairo_rectangle(cr, 0, y + 2, bw, OD_PX); od_src(cr, .18, 1); cairo_fill(cr);
    cairo_rectangle(cr, 0, y + 2, floor(bw * s.done / s.steps / OD_PX) * OD_PX, OD_PX); od_src(cr, .9, 1); cairo_fill(cr);
    return TRUE;
  }
  double x = W - s.steps * (one + gap) + gap;
  for (int i = 0; i < s.steps; i++, x += one + gap) {
    if (px) cairo_rectangle(cr, x, y, one, one);
    else { cairo_new_sub_path(cr); cairo_arc(cr, x + one / 2, y + one / 2, one / 2, 0, 2 * G_PI); }
    od_src(cr, i < s.done ? .92 : .2, 1);
    cairo_fill(cr);
  }
  return TRUE;
}

static void grid_size(SlPresenter *p, int *cols, double *cw, double *tw, double *th) {
  int W = MAX(gtk_widget_get_allocated_width(p->grid), GRID_W);
  *cols = MAX(1, (W - GRID_GAP) / (GRID_W + GRID_GAP));
  *cw = (double)(W - GRID_GAP) / *cols;
  *tw = floor(*cw - GRID_GAP);
  *th = floor(*tw * p->sl->pres->height / p->sl->pres->width);
}

#define GRID_LINE 22

static gboolean thumb_work(gpointer d) {
  SlPresenter *p = d;
  int cols, n = (int)p->sl->pres->slides->len;
  double cw, tw, th;
  grid_size(p, &cols, &cw, &tw, &th);
  GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(p->grid, GTK_TYPE_SCROLLED_WINDOW)));
  double top = gtk_adjustment_get_value(adj), page = gtk_adjustment_get_page_size(adj), row = th + GRID_LINE + GRID_GAP;
  for (int i = MAX(0, (int)(top / row) * cols); i < n && i / cols * row <= top + page; i++) {
    SlSlide *s = slide_of(p, i);
    if (g_hash_table_contains(p->thumbs, GUINT_TO_POINTER(s->stamp))) continue;
    SlRenderOpts o = {.slide_number = i + 1};
    g_hash_table_insert(p->thumbs, GUINT_TO_POINTER(s->stamp), sl_render_surface(p->sl->pres, s, (int)(GRID_W * 1.35 * gtk_widget_get_scale_factor(p->grid)), &o));
    gtk_widget_queue_draw(p->grid);
    return G_SOURCE_CONTINUE;
  }
  p->thumb = 0;
  return G_SOURCE_REMOVE;
}

static void thumbs_later(SlPresenter *p) { if (!p->thumb) p->thumb = g_idle_add_full(G_PRIORITY_LOW, thumb_work, p, NULL); }

static gboolean grid_draw(GtkWidget *w, cairo_t *cr, SlPresenter *p) {
  int cols, n = (int)p->sl->pres->slides->len;
  double cw, tw, th, cx0, cy0, cx1, cy1;
  grid_size(p, &cols, &cw, &tw, &th);
  cairo_clip_extents(cr, &cx0, &cy0, &cx1, &cy1);
  for (int i = 0; i < n; i++) {
    double x = floor(GRID_GAP + i % cols * cw), y = GRID_GAP + i / cols * (th + GRID_LINE + GRID_GAP);
    if (y > cy1 || y + th + GRID_LINE < cy0) continue;
    SlSlide *s = slide_of(p, i);
    cairo_surface_t *t = g_hash_table_lookup(p->thumbs, GUINT_TO_POINTER(s->stamp));
    cairo_save(cr);
    cairo_rectangle(cr, x, y, tw, th);
    if (t) {
      double k = tw / cairo_image_surface_get_width(t);
      cairo_clip(cr);
      cairo_translate(cr, x, y);
      cairo_scale(cr, k, k);
      cairo_set_source_surface(cr, t, 0, 0);
      cairo_paint_with_alpha(cr, s->skip ? .35 : 1);
    } else { od_src(cr, .08, 1); cairo_fill(cr); thumbs_later(p); }
    cairo_restore(cr);
    gboolean cur = i == p->sl->cur, at = i == p->grid_at;
    if (cur || at) {
      cairo_rectangle(cr, x - 3, y - 3, tw + 6, th + 6);
      cairo_set_line_width(cr, 2);
      od_src(cr, at ? 1 : .5, 1);
      cairo_stroke(cr);
    } else frame(cr, x, y, tw, th, .16);
    char b[16];
    g_snprintf(b, sizeof b, "%d", i + 1);
    note_text(cr, w, b, 12, x + tw / 2, y + th + GRID_LINE / 2 + 3, cur || at ? 1 : s->skip ? .35 : .62);
  }
  return TRUE;
}

static void grid_fit(GtkWidget *w, GdkRectangle *a, SlPresenter *p) {
  int cols, n = (int)p->sl->pres->slides->len, had;
  double cw, tw, th;
  grid_size(p, &cols, &cw, &tw, &th);
  int h = (int)((n + cols - 1) / cols * (th + GRID_LINE + GRID_GAP) + GRID_GAP);
  gtk_widget_get_size_request(w, NULL, &had);
  if (had != h) { gtk_widget_set_size_request(w, -1, h); g_idle_add_full(G_PRIORITY_HIGH_IDLE, od_resize_once, g_object_ref(w), g_object_unref); }
}

static void grid_show(SlPresenter *p, gboolean on) {
  if (on == gtk_revealer_get_reveal_child(GTK_REVEALER(p->grid_box))) return;
  if (on) { p->grid_at = p->sl->cur; gtk_widget_show(p->grid_box); thumbs_later(p); }
  gtk_revealer_set_transition_duration(GTK_REVEALER(p->grid_box), od_animations_enabled(p->win) ? 140 : 0);
  gtk_revealer_set_reveal_child(GTK_REVEALER(p->grid_box), on);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(gtk_widget_get_parent(p->grid_box)), p->grid_box, !on);
  if (!on) gtk_widget_hide(p->grid_box);
  p->syncing = TRUE;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(p->b_grid), on);
  p->syncing = FALSE;
}

static gboolean grid_on(SlPresenter *p) { return p->win && gtk_revealer_get_reveal_child(GTK_REVEALER(p->grid_box)); }

static int grid_index(SlPresenter *p, double x, double y) {
  int cols;
  double cw, tw, th;
  grid_size(p, &cols, &cw, &tw, &th);
  int c = (int)((x - GRID_GAP / 2.) / cw), r = (int)((y - GRID_GAP / 2.) / (th + GRID_LINE + GRID_GAP)), i = r * cols + c;
  return x < 0 || y < 0 || c >= cols || i >= (int)p->sl->pres->slides->len ? -1 : i;
}

static gboolean grid_press(GtkWidget *w, GdkEventButton *e, SlPresenter *p) {
  int i = e->type == GDK_BUTTON_PRESS && e->button == 1 ? grid_index(p, e->x, e->y) : -1;
  if (i >= 0) { sl_show_goto(p->sl->show, i); grid_show(p, FALSE); }
  return TRUE;
}

static gboolean grid_motion(GtkWidget *w, GdkEventMotion *e, SlPresenter *p) {
  int i = grid_index(p, e->x, e->y);
  if (i >= 0 && i != p->grid_at) { p->grid_at = i; gtk_widget_queue_draw(w); }
  return TRUE;
}

static void grid_move(SlPresenter *p, int dx, int dy) {
  int cols, n = (int)p->sl->pres->slides->len;
  double cw, tw, th;
  grid_size(p, &cols, &cw, &tw, &th);
  int i = p->grid_at + dx + dy * cols;
  if (i >= 0 && i < n) p->grid_at = i;
  double row = th + GRID_LINE + GRID_GAP, y = p->grid_at / cols * row;
  gtk_adjustment_clamp_page(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(gtk_widget_get_ancestor(p->grid, GTK_TYPE_SCROLLED_WINDOW))), y, y + row + GRID_GAP);
  thumbs_later(p);
  gtk_widget_queue_draw(p->grid);
}

static void note_size(SlPresenter *p, int by) {
  int n = CLAMP(od_setting_int("presenter_notes", 20) + by, 12, 64);
  if (by) od_setting_set_int("presenter_notes", n);
  char *css = g_strdup_printf("textview.sl-say, textview.sl-say text { font-size: %dpx; }", n);
  gtk_css_provider_load_from_data(p->note_css, css, -1, NULL);
  g_free(css);
}

static void on_smaller(GtkWidget *b, SlPresenter *p) { note_size(p, -2); }
static void on_larger(GtkWidget *b, SlPresenter *p) { note_size(p, 2); }

static void notes_sync(SlPresenter *p, const SlShowState *s) {
  SlSlide *sd = slide_of(p, s->slide);
  if (!sd || (p->note_stamp && p->note_stamp == sd->stamp)) return;
  p->note_stamp = sd->stamp;
  char *t = g_strdup(sd->notes ? sd->notes : "");
  for (char *c = t; *c; c++) if (*c == '\v') *c = '\n';
  g_strchomp(t);
  gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(p->notes)), t, -1);
  gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(p->notes_scroll)), 0);
  gtk_widget_set_visible(p->no_notes, !*t);
  g_free(t);
}

static void toggle(GtkWidget *b, gboolean on) { if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)) != on) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), on); }

static void sync_all(SlPresenter *p) {
  SlShowState s;
  if (!p->win || !p->sl->show) return;
  sl_show_state(p->sl->show, &s);
  char b[96];
  g_snprintf(b, sizeof b, "%d / %d", s.slide + 1, s.count);
  gtk_label_set_text(GTK_LABEL(p->page), b);
  if (s.steps) g_snprintf(b, sizeof b, _("Шаг %d из %d"), s.done, s.steps); else g_snprintf(b, sizeof b, "%s", _("Сейчас"));
  gtk_label_set_text(GTK_LABEL(p->now_label), b);
  if (s.over) g_snprintf(b, sizeof b, "%s", _("Далее"));
  else if (s.done < s.steps) g_snprintf(b, sizeof b, _("Далее: шаг %d"), s.done + 1);
  else if (s.next >= 0) g_snprintf(b, sizeof b, _("Далее: слайд %d"), s.next + 1);
  else g_snprintf(b, sizeof b, "%s", _("Далее"));
  gtk_label_set_text(GTK_LABEL(p->next_label), b);
  p->syncing = TRUE;
  toggle(p->b_laser, s.tool == SL_TOOL_LASER);
  toggle(p->b_pen, s.tool == SL_TOOL_PEN);
  toggle(p->b_marker, s.tool == SL_TOOL_MARKER);
  toggle(p->b_black, s.blank == 1);
  toggle(p->b_white, s.blank == 2);
  for (int i = 0; i < SL_INKS; i++) {
    gtk_widget_set_visible(p->inks[i], s.tool == SL_TOOL_PEN || s.tool == SL_TOOL_MARKER);
    GtkStyleContext *c = gtk_widget_get_style_context(p->inks[i]);
    if (i == s.ink) gtk_style_context_add_class(c, "sl-on"); else gtk_style_context_remove_class(c, "sl-on");
  }
  p->syncing = FALSE;
  gtk_widget_set_visible(p->b_swap, p->dual);
  notes_sync(p, &s);
  walk(p, &s);
  gtk_widget_queue_draw(p->steps);
  gtk_widget_queue_draw(p->now);
  if (grid_on(p)) gtk_widget_queue_draw(p->grid);
  GdkWindow *g = gtk_widget_get_window(p->now);
  if (g) {
    GdkCursor *c = gdk_cursor_new_from_name(p->display, s.tool == SL_TOOL_LASER ? "none" : s.tool ? "crosshair" : "default");
    gdk_window_set_cursor(g, c);
    if (c) g_object_unref(c);
  }
  ahead_later(p);
}

static void on_show(const cairo_rectangle_int_t *px, gpointer d) {
  SlPresenter *p = d;
  if (!px) { sync_all(p); return; }
  SlShowState s;
  sl_show_state(p->sl->show, &s);
  if (!s.px) return;
  double x, y, w, h, k;
  box_of(p, p->now, &x, &y, &w, &h);
  k = w / s.px;
  gtk_widget_queue_draw_area(p->now, (int)(x + px->x * k) - 2, (int)(y + px->y * k) - 2, (int)(px->width * k) + 5, (int)(px->height * k) + 5);
}

static void relay(SlPresenter *p, GdkEventType t, double ex, double ey, guint button, guint state) {
  double x, y, w, h;
  if (!p->sl->show) return;
  box_of(p, p->now, &x, &y, &w, &h);
  if (t == GDK_LEAVE_NOTIFY) { if (p->inside) sl_show_remote(p->sl->show, t, 0, 0, 0, 0); p->inside = FALSE; return; }
  p->inside = TRUE;
  sl_show_remote(p->sl->show, t, CLAMP((ex - x) / w, 0, 1), CLAMP((ey - y) / h, 0, 1), button, state);
}

static gboolean now_press(GtkWidget *w, GdkEventButton *e, SlPresenter *p) { if (e->type == GDK_BUTTON_PRESS) relay(p, e->type, e->x, e->y, e->button, e->state); return TRUE; }
static gboolean now_release(GtkWidget *w, GdkEventButton *e, SlPresenter *p) { relay(p, e->type, e->x, e->y, e->button, e->state); return TRUE; }
static gboolean now_motion(GtkWidget *w, GdkEventMotion *e, SlPresenter *p) { relay(p, e->type, e->x, e->y, 0, e->state); return TRUE; }
static gboolean now_leave(GtkWidget *w, GdkEventCrossing *e, SlPresenter *p) { relay(p, GDK_LEAVE_NOTIFY, 0, 0, 0, 0); return TRUE; }

static gboolean now_scroll(GtkWidget *w, GdkEventScroll *e, SlPresenter *p) {
  static double acc;
  double dx, dy = e->direction == GDK_SCROLL_DOWN ? 1 : e->direction == GDK_SCROLL_UP ? -1 : 0;
  if (e->direction == GDK_SCROLL_SMOOTH) gdk_event_get_scroll_deltas((GdkEvent *)e, &dx, &dy);
  acc += dy;
  if (fabs(acc) >= 1) { int d = acc > 0 ? 1 : -1; acc = 0; sl_show_step(p->sl->show, d); }
  return TRUE;
}

static void on_prev(GtkWidget *b, SlPresenter *p) { sl_show_step(p->sl->show, -1); }
static void on_next(GtkWidget *b, SlPresenter *p) { sl_show_step(p->sl->show, 1); }
static void on_erase(GtkWidget *b, SlPresenter *p) { sl_show_erase(p->sl->show); }
static void on_end(GtkWidget *b, SlPresenter *p) { sl_presenter_quit(p->sl); }
static void on_grid(GtkWidget *b, SlPresenter *p) { if (!p->syncing) grid_show(p, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b))); }

static void on_tool(GtkWidget *b, SlPresenter *p) {
  if (p->syncing) return;
  SlTool t = b == p->b_laser ? SL_TOOL_LASER : b == p->b_pen ? SL_TOOL_PEN : SL_TOOL_MARKER;
  sl_show_set_tool(p->sl->show, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)) ? t : SL_TOOL_NONE);
}

static void on_blank(GtkWidget *b, SlPresenter *p) {
  if (p->syncing) return;
  sl_show_set_blank(p->sl->show, b == p->b_black ? 1 : 2);
  sync_all(p);
}

static void on_ink(GtkWidget *b, SlPresenter *p) { for (int i = 0; i < SL_INKS; i++) if (p->inks[i] == b) sl_show_set_ink(p->sl->show, i); }

static void on_swap(GtkWidget *b, SlPresenter *p) {
  p->swapped = !p->swapped;
  arrange(p);
  gtk_window_present(GTK_WINDOW(p->win));
}

static gboolean ink_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
  int i = GPOINTER_TO_INT(d), s = 4 * OD_PX, x = (gtk_widget_get_allocated_width(w) - s) / 2, y = (gtk_widget_get_allocated_height(w) - s) / 2;
  guint32 c = sl_ink_rgb(i);
  gboolean on = gtk_style_context_has_class(gtk_widget_get_style_context(gtk_widget_get_parent(w)), "sl-on");
  if (od_pixels_on()) cairo_rectangle(cr, x, y, s, s); else cairo_arc(cr, x + s / 2., y + s / 2., s / 2., 0, 2 * G_PI);
  cairo_set_source_rgb(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255.);
  cairo_fill_preserve(cr);
  od_src(cr, 1, .35);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  if (on) { od_src(cr, .95, 1); cairo_rectangle(cr, x, y + s + 4, s, 2); cairo_fill(cr); }
  return TRUE;
}

gboolean sl_presenter_key(Sl *sl, GdkEventKey *e) {
  SlPresenter *p = sl->presenter;
  guint mods = e->state & gtk_accelerator_get_default_mod_mask(), k = gdk_keyval_to_lower(e->keyval);
  if (!p) return FALSE;
  gboolean plus = k == GDK_KEY_plus || k == GDK_KEY_equal || k == GDK_KEY_KP_Add, minus = k == GDK_KEY_minus || k == GDK_KEY_KP_Subtract;
  if (p->win && !(mods & GDK_MOD1_MASK) && (plus || minus)) { note_size(p, plus ? 2 : -2); return TRUE; }
  if (mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return FALSE;
  if (k == GDK_KEY_p) { sl_presenter_toggle(sl); return TRUE; }
  if (!p->win) return FALSE;
  if (k == GDK_KEY_g) { grid_show(p, !grid_on(p)); return TRUE; }
  if (!grid_on(p)) return FALSE;
  switch (k) {
    case GDK_KEY_Escape: grid_show(p, FALSE); return TRUE;
    case GDK_KEY_Left: grid_move(p, -1, 0); return TRUE;
    case GDK_KEY_Right: grid_move(p, 1, 0); return TRUE;
    case GDK_KEY_Up: grid_move(p, 0, -1); return TRUE;
    case GDK_KEY_Down: grid_move(p, 0, 1); return TRUE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: case GDK_KEY_space: { int i = p->grid_at; grid_show(p, FALSE); sl_show_goto(sl->show, i); return TRUE; }
  }
  return FALSE;
}

static gboolean win_key(GtkWidget *w, GdkEventKey *e, SlPresenter *p) {
  if (!p->sl->show) return FALSE;
  if (e->keyval == GDK_KEY_F11) {
    p->full = !is_full(w);
    if (!p->full) gtk_window_unfullscreen(GTK_WINDOW(w));
    else if (p->dual) arrange(p);
    else gtk_window_fullscreen(GTK_WINDOW(w));
    return TRUE;
  }
  if (sl_show_key(p->sl->show, e)) return TRUE;
  if (e->keyval == GDK_KEY_Escape) { sl_presenter_quit(p->sl); return TRUE; }
  return FALSE;
}

static const char *css =
  "window.sl-presenter { background: #000000; }"
  ".sl-presenter label { color: #d6d6d6; }"
  ".sl-presenter label.sl-elapsed { font-size: 40px; font-weight: 700; color: #ffffff; font-feature-settings: \"tnum\"; }"
  ".sl-presenter label.sl-elapsed.sl-paused { color: #7a7a7a; }"
  ".sl-presenter label.sl-clock { font-size: 22px; font-weight: 600; color: #a8a8a8; font-feature-settings: \"tnum\"; }"
  ".sl-presenter label.sl-cap { font-size: 13px; font-weight: 600; color: #a8a8a8; }"
  ".sl-presenter label.sl-page { font-size: 18px; font-weight: 700; color: #ffffff; font-feature-settings: \"tnum\"; }"
  ".sl-presenter .sl-panel { background: #0a0a0a; border: 1px solid #1c1c1c; border-radius: 12px; }"
  ".sl-presenter .sl-tools { background: #0a0a0a; border: 1px solid #1c1c1c; border-radius: 14px; padding: 5px 8px; }"
  ".sl-presenter textview.sl-say, .sl-presenter textview.sl-say text { background: transparent; color: #f0f0f0; }"
  ".sl-presenter .sl-panel scrolledwindow { background: transparent; margin-bottom: 1px; border-radius: 0 0 12px 12px; }"
  ".sl-presenter .sl-grid, .sl-presenter .sl-grid viewport { background: #000000; }"
  ".sl-presenter button.sl-ink, .sl-presenter button.sl-ink:hover, .sl-presenter button.sl-ink:active { background: none; border: none; box-shadow: none; padding: 2px 5px; min-width: 0; min-height: 0; }"
  ".sl-offer { background: #0a0a0a; border: 1px solid #2a2a2a; border-radius: 14px; padding: 8px 8px 8px 16px; }"
  ".sl-offer label { color: #e8e8e8; font-weight: 600; font-size: 14px; }"
  ".sl-offer button.od-primary label { color: #090909; }";

static GtkWidget *label(const char *text, const char *cls) {
  GtkWidget *l = gtk_label_new(text);
  css_class(l, cls);
  return l;
}

static GtkWidget *add_button(GtkWidget *box, GtkWidget *b, GCallback cb, SlPresenter *p) {
  gtk_widget_set_can_focus(b, FALSE);
  gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
  g_signal_connect(b, GTK_IS_TOGGLE_BUTTON(b) ? "toggled" : "clicked", cb, p);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  return b;
}

static void gap(GtkWidget *box) {
  GtkWidget *s = od_separator_new();
  gtk_widget_set_margin_start(s, 6);
  gtk_widget_set_margin_end(s, 6);
  gtk_box_pack_start(GTK_BOX(box), s, FALSE, FALSE, 0);
}

static GtkWidget *picture(GCallback draw, SlPresenter *p) {
  GtkWidget *w = gtk_drawing_area_new();
  g_signal_connect(w, "draw", draw, p);
  return w;
}

static gboolean lay_out(gpointer d) {
  SlPresenter *p = d;
  if (!p->win) return G_SOURCE_REMOVE;
  int W = gtk_widget_get_allocated_width(p->win), H = gtk_widget_get_allocated_height(p->win);
  gboolean tall = W < 760 || W < H * 1.1;
  double a = p->sl->pres->height / p->sl->pres->width;
  int side = tall ? -1 : (int)(W * .34);
  gtk_orientable_set_orientation(GTK_ORIENTABLE(p->cols), tall ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL);
  gtk_orientable_set_orientation(GTK_ORIENTABLE(p->side), tall ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL);
  gtk_box_set_child_packing(GTK_BOX(p->cols), p->side, FALSE, TRUE, 0, GTK_PACK_START);
  if (tall) { gtk_widget_set_size_request(p->next, (int)(W * .34), (int)(W * .34 * a)); gtk_widget_set_size_request(p->side, -1, (int)MAX(H * .3, 130)); }
  else { gtk_widget_set_size_request(p->next, -1, (int)MIN(side * a, H * .36)); gtk_widget_set_size_request(p->side, side, -1); }
  gboolean roomy = W >= 700;
  gtk_widget_set_visible(p->track, TRUE);
  gtk_widget_set_size_request(p->track, roomy ? 200 : 60, od_pixels_on() ? TRACK_H : 24);
  return G_SOURCE_REMOVE;
}

static void win_size(GtkWidget *w, GdkRectangle *a, SlPresenter *p) {
  int *last = g_object_get_data(G_OBJECT(w), "sl-size");
  if (last && last[0] == a->width && last[1] == a->height) return;
  if (!last) g_object_set_data_full(G_OBJECT(w), "sl-size", last = g_new0(int, 2), g_free);
  last[0] = a->width;
  last[1] = a->height;
  g_idle_add_full(G_PRIORITY_HIGH_IDLE, lay_out, p, NULL);
}

static gboolean win_delete(GtkWidget *w, GdkEvent *e, SlPresenter *p) { window_close(p); return TRUE; }

static gboolean notes_look(GtkWidget *w, GdkEventButton *e, SlPresenter *p) { return TRUE; }

static void window_build(SlPresenter *p) {
  static gboolean once;
  if (!once) { once = TRUE; od_css_add(css); }
  p->win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
  css_class(p->win, "sl-presenter");
  gtk_window_set_decorated(GTK_WINDOW(p->win), FALSE);
  gtk_window_set_title(GTK_WINDOW(p->win), _("Экран докладчика"));
  gtk_window_set_icon_name(GTK_WINDOW(p->win), gtk_window_get_icon_name(GTK_WINDOW(p->main)));
  gtk_widget_set_size_request(p->win, 560, 420);
  gtk_window_set_default_size(GTK_WINDOW(p->win), 1120, 700);
  gtk_widget_add_events(p->win, GDK_KEY_PRESS_MASK);
  g_signal_connect(p->win, "key-press-event", G_CALLBACK(win_key), p);
  g_signal_connect(p->win, "delete-event", G_CALLBACK(win_delete), p);
  g_signal_connect(p->win, "size-allocate", G_CALLBACK(win_size), p);

  GtkWidget *all = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
  g_object_set(all, "margin", 18, NULL);

  GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  p->elapsed = label("00:00", "sl-elapsed");
  gtk_box_pack_start(GTK_BOX(head), p->elapsed, FALSE, FALSE, 0);
  p->b_pause = add_button(head, od_button_new("player-pause", OD_ICON_EDIT), G_CALLBACK(on_pause), p);
  gtk_widget_set_margin_start(p->b_pause, 8);
  add_button(head, od_button_new("refresh", OD_ICON_EDIT), G_CALLBACK(on_reset), p);
  p->track = picture(G_CALLBACK(track_draw), p);
  gtk_widget_add_events(p->track, GDK_BUTTON_PRESS_MASK);
  g_signal_connect(p->track, "button-press-event", G_CALLBACK(track_press), p);
  gtk_widget_set_margin_start(p->track, 18);
  gtk_widget_set_margin_end(p->track, 18);
  gtk_box_pack_start(GTK_BOX(head), p->track, TRUE, TRUE, 0);
  p->clock = label("", "sl-clock");
  gtk_box_pack_start(GTK_BOX(head), p->clock, FALSE, FALSE, 0);
  p->b_swap = add_button(head, od_button_new("switch-horizontal", OD_ICON_EDIT), G_CALLBACK(on_swap), p);
  gtk_widget_set_margin_start(p->b_swap, 10);
  GtkWidget *end = add_button(head, od_button_new_with_label("x", _("Завершить показ")), G_CALLBACK(on_end), p);
  gtk_widget_set_margin_start(end, 6);
  gtk_box_pack_start(GTK_BOX(all), head, FALSE, FALSE, 0);

  p->cols = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 18);
  GtkWidget *left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *lh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  p->now_label = label("", "sl-cap");
  p->steps = picture(G_CALLBACK(steps_draw), p);
  gtk_widget_set_size_request(p->steps, 60, 14);
  gtk_box_pack_start(GTK_BOX(lh), p->now_label, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(lh), p->steps, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(left), lh, FALSE, FALSE, 0);
  p->now = picture(G_CALLBACK(now_draw), p);
  gtk_widget_add_events(p->now, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
  g_signal_connect(p->now, "button-press-event", G_CALLBACK(now_press), p);
  g_signal_connect(p->now, "button-release-event", G_CALLBACK(now_release), p);
  g_signal_connect(p->now, "motion-notify-event", G_CALLBACK(now_motion), p);
  g_signal_connect(p->now, "leave-notify-event", G_CALLBACK(now_leave), p);
  g_signal_connect(p->now, "scroll-event", G_CALLBACK(now_scroll), p);
  gtk_box_pack_start(GTK_BOX(left), p->now, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(p->cols), left, TRUE, TRUE, 0);

  p->side = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
  p->next_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  p->next_label = label("", "sl-cap");
  gtk_widget_set_halign(p->next_label, GTK_ALIGN_START);
  p->next = picture(G_CALLBACK(next_draw), p);
  g_signal_connect(p->next, "size-allocate", G_CALLBACK(next_size), p);
  gtk_box_pack_start(GTK_BOX(p->next_box), p->next_label, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(p->next_box), p->next, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(p->side), p->next_box, FALSE, FALSE, 0);
  GtkWidget *say = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *sh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  css_class(say, "sl-panel");
  gtk_widget_set_margin_start(sh, 14);
  gtk_widget_set_margin_end(sh, 4);
  gtk_widget_set_margin_top(sh, 4);
  gtk_box_pack_start(GTK_BOX(sh), label(_("Заметки"), "sl-cap"), FALSE, FALSE, 0);
  GtkWidget *sp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_pack_start(GTK_BOX(sh), sp, TRUE, TRUE, 0);
  add_button(sh, od_button_new("minus", OD_ICON_SMALL), G_CALLBACK(on_smaller), p);
  GtkWidget *size = od_icon_new("text-size", OD_ICON_SMALL);
  gtk_box_pack_start(GTK_BOX(sh), size, FALSE, FALSE, 2);
  add_button(sh, od_button_new("plus", OD_ICON_SMALL), G_CALLBACK(on_larger), p);
  gtk_box_pack_start(GTK_BOX(say), sh, FALSE, FALSE, 0);
  GtkWidget *so = gtk_overlay_new();
  p->notes_scroll = gtk_scrolled_window_new(NULL, NULL);
  css_class(p->notes_scroll, "od-scroll");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(p->notes_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  p->notes = gtk_text_view_new();
  css_class(p->notes, "sl-say");
  GtkTextView *v = GTK_TEXT_VIEW(p->notes);
  gtk_text_view_set_editable(v, FALSE);
  gtk_text_view_set_cursor_visible(v, FALSE);
  gtk_widget_set_can_focus(p->notes, FALSE);
  gtk_text_view_set_wrap_mode(v, GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_left_margin(v, 14);
  gtk_text_view_set_right_margin(v, 14);
  gtk_text_view_set_top_margin(v, 4);
  gtk_text_view_set_bottom_margin(v, 14);
  gtk_text_view_set_pixels_below_lines(v, 4);
  gtk_text_view_set_pixels_inside_wrap(v, 2);
  g_signal_connect(v, "button-press-event", G_CALLBACK(notes_look), p);
  p->note_css = gtk_css_provider_new();
  gtk_style_context_add_provider(gtk_widget_get_style_context(p->notes), GTK_STYLE_PROVIDER(p->note_css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
  note_size(p, 0);
  gtk_container_add(GTK_CONTAINER(p->notes_scroll), p->notes);
  gtk_container_add(GTK_CONTAINER(so), p->notes_scroll);
  p->no_notes = label(_("У этого слайда нет заметок"), "sl-cap");
  gtk_widget_set_halign(p->no_notes, GTK_ALIGN_START);
  gtk_widget_set_valign(p->no_notes, GTK_ALIGN_START);
  gtk_widget_set_margin_start(p->no_notes, 14);
  gtk_widget_set_margin_top(p->no_notes, 6);
  gtk_widget_set_no_show_all(p->no_notes, TRUE);
  gtk_overlay_add_overlay(GTK_OVERLAY(so), p->no_notes);
  gtk_box_pack_start(GTK_BOX(say), so, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(p->side), say, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(p->cols), p->side, FALSE, TRUE, 0);

  GtkWidget *mid = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(mid), p->cols);
  p->grid_box = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(p->grid_box), GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
  GtkWidget *gs = gtk_scrolled_window_new(NULL, NULL);
  css_class(gs, "od-scroll");
  css_class(gs, "sl-grid");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(gs), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  p->grid = picture(G_CALLBACK(grid_draw), p);
  gtk_widget_add_events(p->grid, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK);
  g_signal_connect(p->grid, "button-press-event", G_CALLBACK(grid_press), p);
  g_signal_connect(p->grid, "motion-notify-event", G_CALLBACK(grid_motion), p);
  g_signal_connect(p->grid, "size-allocate", G_CALLBACK(grid_fit), p);
  gtk_container_add(GTK_CONTAINER(gs), p->grid);
  gtk_container_add(GTK_CONTAINER(p->grid_box), gs);
  gtk_overlay_add_overlay(GTK_OVERLAY(mid), p->grid_box);
  gtk_box_pack_start(GTK_BOX(all), mid, TRUE, TRUE, 0);

  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  css_class(bar, "sl-tools");
  gtk_widget_set_halign(bar, GTK_ALIGN_CENTER);
  add_button(bar, od_button_new("arrow-left", OD_ICON_TOOLBAR), G_CALLBACK(on_prev), p);
  p->page = label("", "sl-page");
  gtk_label_set_width_chars(GTK_LABEL(p->page), 8);
  gtk_box_pack_start(GTK_BOX(bar), p->page, FALSE, FALSE, 0);
  add_button(bar, od_button_new("arrow-right", OD_ICON_TOOLBAR), G_CALLBACK(on_next), p);
  gap(bar);
  p->b_grid = add_button(bar, od_toggle_new("layout-grid", OD_ICON_TOOLBAR), G_CALLBACK(on_grid), p);
  gap(bar);
  p->b_laser = add_button(bar, od_toggle_new("pointer", OD_ICON_TOOLBAR), G_CALLBACK(on_tool), p);
  p->b_pen = add_button(bar, od_toggle_new("ballpen", OD_ICON_TOOLBAR), G_CALLBACK(on_tool), p);
  p->b_marker = add_button(bar, od_toggle_new("highlight", OD_ICON_TOOLBAR), G_CALLBACK(on_tool), p);
  for (int i = 0; i < SL_INKS; i++) {
    GtkWidget *b = gtk_button_new(), *dot = gtk_drawing_area_new();
    css_class(b, "sl-ink");
    gtk_widget_set_size_request(dot, 20, 28);
    g_signal_connect(dot, "draw", G_CALLBACK(ink_draw), GINT_TO_POINTER(i));
    gtk_container_add(GTK_CONTAINER(b), dot);
    gtk_widget_show(dot);
    gtk_widget_set_no_show_all(b, TRUE);
    p->inks[i] = add_button(bar, b, G_CALLBACK(on_ink), p);
  }
  add_button(bar, od_button_new("eraser", OD_ICON_TOOLBAR), G_CALLBACK(on_erase), p);
  gap(bar);
  p->b_black = add_button(bar, od_toggle_new("moon", OD_ICON_TOOLBAR), G_CALLBACK(on_blank), p);
  p->b_white = add_button(bar, od_toggle_new("sun", OD_ICON_TOOLBAR), G_CALLBACK(on_blank), p);
  gtk_box_pack_start(GTK_BOX(all), bar, FALSE, FALSE, 0);

  p->over = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(p->over), all);
  gtk_container_add(GTK_CONTAINER(p->win), p->over);
  g_object_set_data(G_OBJECT(p->win), "od-overlay", p->over);
  gtk_widget_show_all(p->over);
  gtk_widget_hide(p->grid_box);
}

static void window_open(SlPresenter *p) {
  if (p->win) return;
  SlShowState s;
  offer_hide(p);
  window_build(p);
  sl_show_state(p->sl->show, &s);
  p->pos = track_goal(p, &s);
  p->note_stamp = 0;
  p->ahead_slide = -2;
  p->thumbs = g_hash_table_new_full(NULL, NULL, NULL, (GDestroyNotify)cairo_surface_destroy);
  keep(p, 1500);
  GdkMonitor *h = home(p);
  GdkRectangle r;
  gdk_monitor_get_workarea(h, &r);
  p->full = p->dual;
  if (!p->dual) {
    gtk_window_set_transient_for(GTK_WINDOW(p->win), GTK_WINDOW(p->main));
    gtk_window_set_default_size(GTK_WINDOW(p->win), MIN(1120, r.width * 8 / 10), MIN(700, r.height * 8 / 10));
    gtk_window_set_position(GTK_WINDOW(p->win), GTK_WIN_POS_CENTER);
  } else gtk_window_move(GTK_WINDOW(p->win), r.x + r.width / 8, r.y + r.height / 8);
  gtk_widget_realize(p->win);
  sl_show_watch(p->sl->show, p->now, on_show, p);
  if (p->dual) arrange(p);
  gtk_window_present(GTK_WINDOW(p->win));
  clock_now(p);
  sync_all(p);
}

static void drop(guint *id) { if (*id) g_source_remove(*id); *id = 0; }

static void window_close(SlPresenter *p) {
  if (!p->win) return;
  keep(p, 1500);
  if (p->sl->show) { sl_show_watch(p->sl->show, NULL, NULL, NULL); if (p->inside) sl_show_remote(p->sl->show, GDK_LEAVE_NOTIFY, 0, 0, 0, 0); }
  p->inside = FALSE;
  drop(&p->idle);
  drop(&p->second);
  drop(&p->thumb);
  if (p->walk) gtk_widget_remove_tick_callback(p->track, p->walk);
  p->walk = 0;
  while (g_idle_remove_by_data(p)) ;
  offer_hide(p);
  GtkWidget *w = p->win;
  p->win = NULL;
  gtk_widget_destroy(w);
  g_clear_object(&p->note_css);
  g_clear_pointer(&p->ahead, sl_scene_free);
  g_clear_pointer(&p->thumbs, g_hash_table_unref);
}

void sl_presenter_toggle(Sl *sl) {
  SlPresenter *p = sl->presenter;
  if (!p || !sl->show) return;
  gboolean could = other_monitor(p, home(p)) != NULL;
  if (p->win && (p->dual || !could)) {
    p->dual = FALSE;
    window_close(p);
    gtk_window_present(GTK_WINDOW(p->main));
    return;
  }
  if (p->win) window_close(p);
  p->dual = could;
  window_open(p);
}

typedef struct Awake {
  GDBusConnection *bus;
  guint cookie;
  char *request;
  gboolean over, asking;
} Awake;

static void awake_free(Awake *a) {
  if (a->cookie) g_dbus_connection_call(a->bus, "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver", "UnInhibit", g_variant_new("(u)", a->cookie), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
  if (a->request) g_dbus_connection_call(a->bus, "org.freedesktop.portal.Desktop", a->request, "org.freedesktop.portal.Request", "Close", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
  g_object_unref(a->bus);
  g_free(a->request);
  g_free(a);
}

static void awake_done(Awake *a) { a->asking = FALSE; if (a->over) awake_free(a); }

static void portal_answer(GObject *bus, GAsyncResult *res, gpointer d) {
  Awake *a = d;
  GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), res, NULL);
  if (v) { g_variant_get(v, "(o)", &a->request); g_variant_unref(v); }
  awake_done(a);
}

static void saver_answer(GObject *bus, GAsyncResult *res, gpointer d) {
  Awake *a = d;
  GVariant *v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(bus), res, NULL);
  if (v) { g_variant_get(v, "(u)", &a->cookie); g_variant_unref(v); awake_done(a); return; }
  if (a->over) { awake_done(a); return; }
  GVariantBuilder o;
  g_variant_builder_init(&o, G_VARIANT_TYPE("a{sv}"));
  g_variant_builder_add(&o, "{sv}", "reason", g_variant_new_string(_("Идёт показ слайдов")));
  g_dbus_connection_call(a->bus, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Inhibit", "Inhibit",
                         g_variant_new("(su@a{sv})", "", 8u, g_variant_builder_end(&o)), G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, portal_answer, a);
}

static Awake *awake_begin(GtkWidget *w) {
  GtkApplication *app = gtk_window_get_application(GTK_WINDOW(w));
  GDBusConnection *bus = app ? g_application_get_dbus_connection(G_APPLICATION(app)) : NULL;
  if (!bus) return NULL;
  Awake *a = g_new0(Awake, 1);
  a->bus = g_object_ref(bus);
  a->asking = TRUE;
  g_dbus_connection_call(bus, "org.freedesktop.ScreenSaver", "/org/freedesktop/ScreenSaver", "org.freedesktop.ScreenSaver", "Inhibit", g_variant_new("(ss)", "Docs", _("Идёт показ слайдов")),
                         G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, 5000, NULL, saver_answer, a);
  return a;
}

static void awake_end(Awake *a) {
  if (!a) return;
  a->over = TRUE;
  if (!a->asking) awake_free(a);
}

void sl_presenter_begin(Sl *sl) {
  GtkWidget *w = gtk_widget_get_toplevel(sl->canvas);
  if (sl->presenter || !GTK_IS_WINDOW(w)) return;
  SlPresenter *p = sl->presenter = g_new0(SlPresenter, 1);
  p->sl = sl;
  p->main = w;
  p->display = gtk_widget_get_display(w);
  p->since = g_get_monotonic_time();
  p->home = monitor_of(p, w);
  gtk_window_get_position(GTK_WINDOW(w), &p->home_x, &p->home_y);
  p->monitors = gdk_display_get_n_monitors(p->display);
  g_signal_connect(w, "event", G_CALLBACK(main_event), p);
  g_signal_connect(p->display, "monitor-added", G_CALLBACK(monitors_changed), p);
  g_signal_connect(p->display, "monitor-removed", G_CALLBACK(monitors_changed), p);
  p->awake = awake_begin(w);
  if (od_setting_bool("presenter", TRUE) && other_monitor(p, home(p))) { p->dual = TRUE; window_open(p); }
}

typedef struct { GtkWidget *w; int x, y, tries; } Back;

static gboolean go_back(gpointer d) {
  Back *b = d;
  int x, y;
  if (!gtk_widget_get_mapped(b->w)) return G_SOURCE_REMOVE;
  if (is_full(b->w)) return ++b->tries < 10;
  gtk_window_get_position(GTK_WINDOW(b->w), &x, &y);
  if (x != b->x || y != b->y) gtk_window_move(GTK_WINDOW(b->w), b->x, b->y);
  return G_SOURCE_REMOVE;
}

static void back_free(gpointer d) { g_object_unref(((Back *)d)->w); g_free(d); }

void sl_presenter_end(Sl *sl) {
  SlPresenter *p = sl->presenter;
  g_clear_pointer(&sl->ink, g_ptr_array_unref);
  if (!p) return;
  gboolean moved = p->dual && on_x11(p) && monitor_number(p, p->home) >= 0;
  offer_hide(p);
  window_close(p);
  sl->presenter = NULL;
  drop(&p->settle);
  drop(&p->check);
  g_signal_handlers_disconnect_by_data(p->display, p);
  g_signal_handlers_disconnect_by_func(p->main, main_event, p);
  awake_end(p->awake);
  if (moved) {
    Back *b = g_new(Back, 1);
    *b = (Back){g_object_ref(p->main), p->home_x, p->home_y, 0};
    g_timeout_add_full(G_PRIORITY_DEFAULT, 250, go_back, b, back_free);
  }
  g_free(p);
}
