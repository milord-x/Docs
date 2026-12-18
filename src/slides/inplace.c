#include "show.h"
#include "media.h"
#include "ui.h"
#include <math.h>
#include <string.h>

struct SlInplace {
  SlPlayer *pl;
  int shape;
  SlBarPart part, drag;
  int hover;
  gboolean on_button;
  double mx, my;
};

static SlInplace *state(Sl *sl) {
  if (!sl->inplace) { sl->inplace = g_new0(SlInplace, 1); sl->inplace->hover = -1; }
  return sl->inplace;
}

static gboolean any_media(const SlSlide *s) {
  for (int i = 0; s && i < s->n_shapes; i++) if (s->shapes[i]->media && !s->shapes[i]->hidden) return TRUE;
  return FALSE;
}

typedef struct { double x, y, w, h; } Box;

static Box box_of(const SlShape *s, double ox, double oy, double k) { return (Box){ox + s->x * k, oy + s->y * k, s->w * k, s->h * k}; }
static double radius(Box b) { return CLAMP(MIN(b.w, b.h) * .16, MIN(b.w, b.h) < 60 ? 11 : 16, 34); }

static void button_at(Box b, double *cx, double *cy) {
  *cx = b.x + b.w / 2;
  *cy = b.y + b.h / 2;
  if (MIN(b.w, b.h) < 90) { *cx = b.x + b.w; *cy = b.y + b.h; }
}

static Box bar_box(Sl *sl, Box b) {
  double W = gtk_widget_get_allocated_width(sl->canvas), H = gtk_widget_get_allocated_height(sl->canvas);
  if (b.w < 300) { b.x -= (300 - b.w) / 2; b.w = 300; }
  b.x = CLAMP(b.x, 0, MAX(W - b.w, 0));
  if (b.h < 110 && b.y + b.h + 54 > H) b.y = H - 54 - b.h;
  return b;
}

void sl_inplace_stop(Sl *sl) {
  SlInplace *p = sl->inplace;
  if (!p || !p->pl) return;
  g_clear_pointer(&p->pl, sl_player_free);
  p->part = p->drag = SL_BAR_NONE;
  gtk_widget_queue_draw(sl->canvas);
}

static SlShape *playing(Sl *sl) {
  SlInplace *p = sl->inplace;
  SlSlide *s = sl_cur_slide(sl);
  if (!p || !p->pl || !s) return NULL;
  if (p->shape >= s->n_shapes || s->shapes[p->shape]->media != p->pl->media) return NULL;
  return s->shapes[p->shape];
}

static gboolean stop_idle(gpointer d) { sl_inplace_stop(d); return G_SOURCE_REMOVE; }

static void event(SlPlayer *pl, SlPlayerEvent ev, gpointer d) {
  Sl *sl = d;
  SlShape *s = playing(sl);
  if (!s) return;
  double ox, oy, k;
  sl_view_geometry(sl, &ox, &oy, &k);
  Box b = box_of(s, ox, oy, k), c = bar_box(sl, b);
  double r = s->rot != 0 ? hypot(b.w, b.h) : 0;
  gtk_widget_queue_draw_area(sl->canvas, (int)(MIN(b.x, c.x) - r) - 2, (int)(MIN(b.y, c.y) - r) - 2, (int)(MAX(b.w, c.w) + 2 * r) + 4, (int)(MAX(b.h, c.h) + 2 * r) + 66);
}

void sl_inplace_draw(Sl *sl, cairo_t *cr, double ox, double oy, double k) {
  SlSlide *s = sl_cur_slide(sl);
  if (!any_media(s)) return;
  SlInplace *p = state(sl);
  SlShape *now = playing(sl);
  if (p->pl && !now) g_idle_add(stop_idle, sl);
  if (now && p->pl->frame) {
    cairo_save(cr);
    cairo_translate(cr, ox, oy);
    sl_film_paint(cr, p->pl->frame, now, k);
    cairo_restore(cr);
  }
}

void sl_inplace_draw_bar(Sl *sl, cairo_t *cr, double ox, double oy, double k) {
  SlSlide *s = sl_cur_slide(sl);
  if (!any_media(s)) return;
  SlInplace *p = state(sl);
  SlShape *now = playing(sl);
  for (int i = 0; i < s->n_shapes; i++) {
    const SlShape *sh = s->shapes[i];
    if (!sh->media || sh->hidden || sh == now) continue;
    Box b = box_of(sh, ox, oy, k);
    double cx, cy;
    button_at(b, &cx, &cy);
    sl_play_button(cr, cx, cy, radius(b), p->hover == i && p->on_button, p->hover == i ? 1 : .9);
  }
  if (now && (!p->pl->playing || p->hover == p->shape || p->drag || !p->pl->media->video)) {
    Box b = bar_box(sl, box_of(now, ox, oy, k));
    sl_bar_draw(cr, p->pl, b.x, b.y, b.w, b.h, p->drag ? p->drag : p->part, 1);
  }
}

static gboolean over(Box b, const SlShape *s, double x, double y) {
  double a = -s->rot * G_PI / 180, dx = x - b.x - b.w / 2, dy = y - b.y - b.h / 2;
  return fabs(dx * cos(a) - dy * sin(a)) <= b.w / 2 && fabs(dx * sin(a) + dy * cos(a)) <= b.h / 2;
}

static void track(Sl *sl, double x, double y) {
  SlInplace *p = state(sl);
  SlSlide *s = sl_cur_slide(sl);
  double ox, oy, k, f;
  sl_view_geometry(sl, &ox, &oy, &k);
  p->mx = x;
  p->my = y;
  p->part = SL_BAR_NONE;
  p->on_button = FALSE;
  p->hover = -1;
  SlShape *now = playing(sl);
  if (now) {
    Box b = bar_box(sl, box_of(now, ox, oy, k));
    p->part = sl_bar_hit(p->pl, b.x, b.y, b.w, b.h, x, y, &f);
    if (p->part) { p->hover = p->shape; return; }
  }
  for (int i = s->n_shapes; i-- > 0;) {
    const SlShape *sh = s->shapes[i];
    if (!sh->media || sh->hidden) continue;
    Box b = box_of(sh, ox, oy, k);
    double cx, cy;
    button_at(b, &cx, &cy);
    gboolean on = sh != now && hypot(x - cx, y - cy) <= radius(b) + 3;
    if (on || over(b, sh, x, y)) { p->hover = i; p->on_button = on; return; }
  }
}

static void drag_to(Sl *sl, double x) {
  SlInplace *p = sl->inplace;
  SlShape *now = playing(sl);
  if (!now) return;
  double ox, oy, k, f, lo = -1, hi = -1;
  sl_view_geometry(sl, &ox, &oy, &k);
  Box b = bar_box(sl, box_of(now, ox, oy, k));
  double y = b.h >= 110 ? b.y + b.h - 28 : b.y + b.h + 28;
  for (double q = b.x; q <= b.x + b.w; q += 2) if (sl_bar_hit(p->pl, b.x, b.y, b.w, b.h, q, y, &f) == p->drag) { if (lo < 0) lo = q; hi = q; }
  if (lo < 0 || sl_bar_hit(p->pl, b.x, b.y, b.w, b.h, CLAMP(x, lo, hi), y, &f) != p->drag) return;
  if (p->drag == SL_BAR_VOLUME) sl_player_volume(p->pl, f, FALSE);
  else if (p->pl->dur > 0) sl_player_seek(p->pl, f * p->pl->dur);
  gtk_widget_queue_draw(sl->canvas);
}

static void start(Sl *sl, int i) {
  SlInplace *p = state(sl);
  SlShape *sh = sl_cur_slide(sl)->shapes[i];
  if (sl_media_remote(sh->media)) { od_open_link(sl->canvas, sh->media->url); return; }
  sl_inplace_stop(sl);
  double ox, oy, k;
  sl_view_geometry(sl, &ox, &oy, &k);
  k *= gtk_widget_get_scale_factor(sl->canvas);
  char *dir = sl->doc->path ? g_path_get_dirname(sl->doc->path) : NULL;
  p->shape = i;
  p->pl = sl_player_new(sl->src_path, dir, sh->media, (int)round(sh->w * k / MAX(1 - sh->crop_l - sh->crop_r, .05)), (int)round(sh->h * k / MAX(1 - sh->crop_t - sh->crop_b, .05)), event, sl);
  g_free(dir);
  sl_player_play(p->pl, TRUE);
  gtk_widget_queue_draw(sl->canvas);
}

gboolean sl_inplace_press(Sl *sl, GdkEventButton *e) {
  if (e->button != 1 || !any_media(sl_cur_slide(sl))) return FALSE;
  SlInplace *p = state(sl);
  track(sl, e->x, e->y);
  if (p->part) {
    if (e->type != GDK_BUTTON_PRESS) return TRUE;
    if (p->part == SL_BAR_PLAY) sl_player_play(p->pl, !p->pl->playing);
    else if (p->part == SL_BAR_MUTE) sl_player_volume(p->pl, p->pl->volume > 0 ? p->pl->volume : 1, !p->pl->muted);
    else { p->drag = p->part; drag_to(sl, e->x); }
    gtk_widget_queue_draw(sl->canvas);
    return TRUE;
  }
  if (p->on_button) { if (e->type == GDK_BUTTON_PRESS) { sl_editor_commit_text(sl); start(sl, p->hover); } return TRUE; }
  if (playing(sl) && p->hover == p->shape && !sl->doc->editing) {
    if (e->type == GDK_BUTTON_PRESS) sl_player_play(p->pl, !p->pl->playing);
    gtk_widget_queue_draw(sl->canvas);
    return TRUE;
  }
  return FALSE;
}

gboolean sl_inplace_motion(Sl *sl, GdkEventMotion *e) {
  if (!any_media(sl_cur_slide(sl))) return FALSE;
  SlInplace *p = state(sl);
  if (p->drag) { drag_to(sl, e->x); return TRUE; }
  if (e->state & GDK_BUTTON1_MASK) return FALSE;
  int h = p->hover;
  SlBarPart part = p->part;
  gboolean btn = p->on_button, was = p->part || p->on_button;
  track(sl, e->x, e->y);
  if (h != p->hover || part != p->part || btn != p->on_button) gtk_widget_queue_draw(sl->canvas);
  gboolean on = p->part || p->on_button;
  if (on != was || on) {
    GdkWindow *win = gtk_widget_get_window(sl->canvas);
    GdkCursor *c = on ? gdk_cursor_new_from_name(gdk_window_get_display(win), "pointer") : NULL;
    gdk_window_set_cursor(win, c);
    if (c) g_object_unref(c);
  }
  return on;
}

gboolean sl_inplace_release(Sl *sl, GdkEventButton *e) {
  SlInplace *p = sl->inplace;
  if (!p || (!p->drag && !p->part && !p->on_button)) return FALSE;
  p->drag = SL_BAR_NONE;
  gtk_widget_queue_draw(sl->canvas);
  return sl->drag_mode == 0;
}

gboolean sl_inplace_key(Sl *sl, GdkEventKey *e) {
  if (!playing(sl) || sl->text_view || e->keyval != GDK_KEY_Escape) return FALSE;
  sl_inplace_stop(sl);
  return TRUE;
}
