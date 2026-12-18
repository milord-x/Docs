#include "shell.h"
#include "show.h"
#include "fx.h"
#include "media.h"
#include "presenter.h"
#include "morph.h"
#include "scene.h"
#include "ui.h"
#include "i18n.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define BACK_MS 200

typedef struct {
  SlPlayer *pl;
  int shape;
  SlMedia *media;
  int left;
  gboolean effect;
  gboolean shown;
  gboolean hide;
} Active;

typedef struct { SlShow *s; const SlTn *tn; guint id; gboolean unasked; } Event;

struct SlShow {
  Sl *sl;
  SlScene *scene, *next;
  guint stamp;
  GArray *runs;
  int done;
  GArray *seq_at;
  GPtrArray *events;
  GPtrArray *media;
  GArray *history;

  SlTransition tr;
  cairo_surface_t *from;
  SlMorph *morph;
  gint64 tr_start;
  gboolean alive;
  gboolean begun;
  gboolean unasked;
  gboolean back;
  gboolean over;
  int blank;

  guint tick, idle, advance, cursor_timer;
  gint64 advance_at;
  gboolean cursor_hidden, hand;
  double mx, my;
  gboolean laser, laser_drag;
  int hover;
  SlBarPart part, drag;
  int drag_shape;
  int number;
  guint number_timer;
  SlTool tool;
  int ink_colour;
  SlStroke *stroke;
  gboolean remote, relayed;
  int resume;
  GtkWidget *watcher;
  SlShowWatch watch;
  gpointer watch_data;
  guint tick2;
  gint64 ticked;
  GtkWidget *strip, *strip_label, *b_laser, *b_pen, *b_blank;
  gboolean strip_over;
  int frames;
  gint64 frames_at;
};

static double secs(void) { return g_get_monotonic_time() / 1e6; }
static int count(SlShow *s) { return s->sl->pres->slides->len; }
static SlSlide *slide_at(SlShow *s, int i) { return i >= 0 && i < count(s) ? s->sl->pres->slides->pdata[i] : NULL; }

static void told(SlShow *s, const cairo_rectangle_int_t *px) { if (s->watch) s->watch(px, s->watch_data); }
static void queue_all(SlShow *s) { gtk_widget_queue_draw(s->sl->canvas); told(s, NULL); }
static void start_tick(SlShow *s);
static void arm_advance(SlShow *s);
static void set_laser(SlShow *s, gboolean on);
static void set_blank(SlShow *s, int how);

static void place(SlShow *s, double *ox, double *oy, double *scale, int *W, int *H) {
  sl_view_geometry(s->sl, ox, oy, scale);
  int f = gtk_widget_get_scale_factor(s->sl->canvas);
  *W = MAX(1, (int)round(s->sl->pres->width * *scale * f));
  *H = MAX(1, (int)round(s->sl->pres->height * *scale * f));
}

static void to_stage(SlShow *s, double x, double y, double *px, double *py) {
  double ox, oy, k;
  sl_view_geometry(s->sl, &ox, &oy, &k);
  int f = gtk_widget_get_scale_factor(s->sl->canvas);
  *px = (x - ox) * f;
  *py = (y - oy) * f;
}

static void queue_stage(SlShow *s, const cairo_rectangle_int_t *r) {
  double ox, oy, k;
  sl_view_geometry(s->sl, &ox, &oy, &k);
  double f = gtk_widget_get_scale_factor(s->sl->canvas);
  int x0 = (int)floor(ox + r->x / f), y0 = (int)floor(oy + r->y / f), x1 = (int)ceil(ox + (r->x + r->width) / f), y1 = (int)ceil(oy + (r->y + r->height) / f);
  gtk_widget_queue_draw_area(s->sl->canvas, x0 - 1, y0 - 1, x1 - x0 + 2, y1 - y0 + 2);
  told(s, r);
}

static gboolean media_box(SlShow *s, int shape, SlBox *b) {
  if (!s->scene || shape < 0 || shape >= s->scene->slide->n_shapes) return FALSE;
  double ox, oy, k, f = gtk_widget_get_scale_factor(s->sl->canvas);
  sl_view_geometry(s->sl, &ox, &oy, &k);
  sl_scene_box(s->scene, shape, b);
  *b = (SlBox){ox + b->x / f, oy + b->y / f, b->w / f, b->h / f};
  return TRUE;
}

static SlBox bar_box(SlShow *s, SlBox b) {
  double W = gtk_widget_get_allocated_width(s->sl->canvas), H = gtk_widget_get_allocated_height(s->sl->canvas);
  if (b.w < 320) { b.x -= (320 - b.w) / 2; b.w = 320; }
  b.x = CLAMP(b.x, 0, MAX(W - b.w, 0));
  if (b.y + b.h + 56 > H && b.h < 110) b.h = MAX(H - 56 - b.y, 0);
  if (b.y + b.h > H) b.h = MAX(H - b.y, 110);
  return b;
}

static void queue_media(SlShow *s, int shape) {
  SlBox b;
  if (!media_box(s, shape, &b)) return;
  SlBox c = bar_box(s, b);
  double x0 = MIN(b.x, c.x), y0 = MIN(b.y, c.y), x1 = MAX(b.x + b.w, c.x + c.w), y1 = MAX(b.y + b.h, c.y + c.h) + 60;
  gtk_widget_queue_draw_area(s->sl->canvas, (int)x0 - 2, (int)y0 - 2, (int)(x1 - x0) + 4, (int)(y1 - y0) + 4);
}

static void run_tick(SlShow *s);

static Active *active_of(SlShow *s, int shape) {
  for (guint i = 0; i < s->media->len; i++) { Active *a = s->media->pdata[i]; if (!a->effect && a->shape == shape && shape >= 0) return a; }
  return NULL;
}

static void active_free(gpointer p) {
  Active *a = p;
  sl_player_free(a->pl);
  sl_media_unref(a->media);
  g_free(a);
}

static SlStageLayer *film_layer(SlShow *s, const Active *a) { return s->scene && a->shape >= 0 ? sl_scene_layer(s->scene, a->shape) : NULL; }

static void player_event(SlPlayer *p, SlPlayerEvent ev, gpointer data) {
  SlShow *s = data;
  Active *a = NULL;
  for (guint i = 0; i < s->media->len && !a; i++) if (((Active *)s->media->pdata[i])->pl == p) a = s->media->pdata[i];
  if (!a) return;
  if (ev == SL_PLE_END || ev == SL_PLE_ERROR) {
    if (g_getenv("OD_DEBUG_MEDIA")) g_printerr("media end: shown %d dropped %d lag %.3f\n", p->shown, p->dropped, p->lag);
    if (a->effect || a->shape < 0) { g_ptr_array_remove(s->media, a); return; }
    arm_advance(s);
  }
  SlStageLayer *l = film_layer(s, a);
  if (l && ev == SL_PLE_FRAME && a->shown && l->player == p) {
    l->touched = TRUE;
    run_tick(s);
  }
  if (l && a->hide && l->off == p->playing) { l->off = !p->playing; l->touched = TRUE; run_tick(s); }
  if (a->shape == s->hover || ev == SL_PLE_ERROR) queue_media(s, a->shape);
}

static const SlTn *media_node(const SlTn *n, int id) {
  for (; n; n = n->next) {
    if (n->type == SL_TN_MEDIA && n->tgt.kind == SL_TGT_SHAPE && n->tgt.shape == id) return n;
    const SlTn *r = media_node(n->first, id);
    if (r) return r;
  }
  return NULL;
}

static const SlTn *node_of(SlShow *s, int shape) {
  SlTiming *t = s->scene->tl->timing;
  int id = s->scene->slide->shapes[shape]->id;
  return t && t->root && id ? media_node(t->root, id) : NULL;
}

static char *doc_dir(SlShow *s) { return s->sl->doc->path ? g_path_get_dirname(s->sl->doc->path) : NULL; }

static Active *play_sound(SlShow *s, const char *part, gboolean loop) {
  SlMedia *m = sl_media_new(FALSE);
  m->part = g_strdup(part);
  Active *a = g_new0(Active, 1);
  a->media = m;
  a->shape = -1;
  a->effect = TRUE;
  a->pl = sl_player_new(s->sl->src_path, NULL, m, 0, 0, player_event, s);
  if (loop) sl_player_loop(a->pl, TRUE);
  g_ptr_array_add(s->media, a);
  sl_player_play(a->pl, TRUE);
  return a;
}

static void stop_sounds(SlShow *s) {
  for (guint i = s->media->len; i-- > 0;) if (((Active *)s->media->pdata[i])->effect) g_ptr_array_remove_index(s->media, i);
}

static Active *open_media(SlShow *s, int shape) {
  Active *a = active_of(s, shape);
  if (a) return a;
  const SlShape *sh = s->scene->slide->shapes[shape];
  if (!sh->media || sl_media_remote(sh->media)) return NULL;
  a = g_new0(Active, 1);
  a->media = sl_media_ref(sh->media);
  a->shape = shape;
  double w = sh->w * s->scene->k / MAX(1 - sh->crop_l - sh->crop_r, .05), h = sh->h * s->scene->k / MAX(1 - sh->crop_t - sh->crop_b, .05);
  char *dir = doc_dir(s);
  a->pl = sl_player_new(s->sl->src_path, dir, sh->media, (int)round(w), (int)round(h), player_event, s);
  g_free(dir);
  const SlTn *n = node_of(s, shape);
  a->left = n && n->slides > 1 ? n->slides : 1;
  if (n) {
    a->hide = n->hide_stopped;
    sl_player_volume(a->pl, n->volume, n->mute);
    if (n->loop) sl_player_loop(a->pl, TRUE);
  }
  g_ptr_array_add(s->media, a);
  return a;
}

static void play_media(SlShow *s, int shape, gboolean on) {
  const SlShape *sh = s->scene->slide->shapes[shape];
  if (sl_media_remote(sh->media)) { if (on) od_open_link(s->sl->canvas, sh->media->url); return; }
  Active *a = open_media(s, shape);
  if (!a) return;
  if (on) {
    SlStageLayer *l = film_layer(s, a);
    if (!a->shown && a->media->video && l) { l->player = a->pl; l->touched = TRUE; }
    a->shown = TRUE;
  }
  sl_player_play(a->pl, on);
  queue_media(s, shape);
}

static void stop_media(SlShow *s, int shape) {
  Active *a = active_of(s, shape);
  if (!a) return;
  SlStageLayer *l = film_layer(s, a);
  if (l) { l->player = NULL; l->touched = TRUE; l->off = a->hide; }
  g_ptr_array_remove(s->media, a);
  run_tick(s);
}

static int shape_of_id(SlShow *s, int id) {
  for (int i = 0; id && i < s->scene->slide->n_shapes; i++) if (s->scene->slide->shapes[i]->id == id) return i;
  return -1;
}

static gboolean may_play(SlShow *s, const SlMedia *m) { return m && (m->part || (!s->unasked && !sl_media_remote(m))); }

static void command(SlShow *s, const SlTn *tn) {
  if (tn->type == SL_TN_MEDIA) {
    if (tn->tgt.kind == SL_TGT_SOUND && tn->tgt.part) play_sound(s, tn->tgt.part, tn->loop);
    else if (tn->tgt.kind == SL_TGT_SHAPE && s->scene->tl->timing->odf) {
      int i = shape_of_id(s, tn->tgt.shape);
      if (i >= 0 && may_play(s, s->scene->slide->shapes[i]->media)) play_media(s, i, TRUE);
    }
    return;
  }
  const char *c = tn->cmd ? tn->cmd : "";
  if (tn->tgt.kind == SL_TGT_SOUND || g_str_has_prefix(c, "onstopaudio")) { stop_sounds(s); return; }
  int i = shape_of_id(s, tn->tgt.shape);
  if (i < 0 || !s->scene->slide->shapes[i]->media) return;
  Active *a = active_of(s, i);
  if (!a && !may_play(s, s->scene->slide->shapes[i]->media)) return;
  if (g_str_has_prefix(c, "playFrom")) {
    const char *p = strchr(c, '(');
    double at = p ? g_ascii_strtod(p + 1, NULL) : 0;
    if (a && a->pl->state == SL_PL_READY && sl_player_pos(a->pl) > at + .05) sl_player_seek(a->pl, at);
    else if (at > 0 && (a = open_media(s, i))) sl_player_seek(a->pl, at);
    play_media(s, i, TRUE);
  } else if (g_str_has_prefix(c, "toggle")) play_media(s, i, !(a && a->pl->playing));
  else if (g_str_has_prefix(c, "play") || g_str_has_prefix(c, "resume")) play_media(s, i, TRUE);
  else if (g_str_has_prefix(c, "pause")) { if (a) play_media(s, i, FALSE); }
  else if (g_str_has_prefix(c, "stop")) stop_media(s, i);
}

static gboolean event_due(gpointer d) {
  Event *e = d;
  SlShow *s = e->s;
  const SlTn *tn = e->tn;
  e->id = 0;
  s->unasked = e->unasked;
  g_ptr_array_remove(s->events, e);
  command(s, tn);
  s->unasked = FALSE;
  return G_SOURCE_REMOVE;
}

static void event_free(gpointer p) {
  Event *e = p;
  if (e->id) g_source_remove(e->id);
  g_free(e);
}

static void on_event(double at, const SlTn *tn, gpointer d) {
  SlShow *s = d;
  if (at < .02) { command(s, tn); return; }
  if (s->events->len > 500 || at > 86400) return;
  Event *e = g_new0(Event, 1);
  e->s = s;
  e->tn = tn;
  e->unasked = s->unasked;
  e->id = g_timeout_add((guint)(at * 1000), event_due, e);
  g_ptr_array_add(s->events, e);
}

static void add_run(SlShow *s, const SlTn *step, int seq) {
  SlRun2 r = {step, secs(), seq};
  g_array_append_val(s->runs, r);
  sl_step_events(step, on_event, s);
}

static gboolean finish(SlShow *s) {
  gboolean any = FALSE;
  double now = secs();
  while (s->events->len) {
    Event *e = s->events->pdata[0];
    const SlTn *tn = e->tn;
    g_ptr_array_remove_index(s->events, 0);
    command(s, tn);
    any = TRUE;
  }
  for (guint i = 0; i < s->runs->len; i++) {
    SlRun2 *r = &g_array_index(s->runs, SlRun2, i);
    double end = sl_step_end(r->step);
    if (now - r->began < end) { if (end > .06 && now - r->began < end - .03) any = TRUE; r->began = now - end; }
  }
  return any;
}

static gboolean moving(SlShow *s) {
  double now = secs();
  for (guint i = 0; i < s->runs->len; i++) {
    SlRun2 *r = &g_array_index(s->runs, SlRun2, i);
    if (now - r->began < sl_step_end(r->step) + .05 || sl_step_forever(r->step)) return TRUE;
    if (i + 1 < s->runs->len && now - g_array_index(s->runs, SlRun2, i + 1).began < 2) return TRUE;
  }
  return FALSE;
}

static gboolean finite_left(SlShow *s) {
  double now = secs();
  for (guint i = 0; i < s->runs->len; i++) {
    SlRun2 *r = &g_array_index(s->runs, SlRun2, i);
    if (now - r->began < sl_step_end(r->step)) return TRUE;
  }
  return FALSE;
}

static gboolean first_frame(gpointer d);

static void main_step(SlShow *s) {
  const SlTn *step = s->scene->tl->steps->pdata[s->done++];
  add_run(s, step, 0);
  told(s, NULL);
}

static int auto_steps(SlShow *s) {
  int n = 0;
  while (n < (int)s->scene->tl->steps->len && ((SlTn *)s->scene->tl->steps->pdata[n])->at_begin) n++;
  return n;
}

static void all_done(SlShow *s) {
  GPtrArray *st = s->scene->tl->steps;
  double now = secs();
  g_array_set_size(s->runs, 0);
  for (guint i = 0; i < st->len; i++) {
    SlRun2 r = {st->pdata[i], now - 1e5 * (st->len - i), 0};
    g_array_append_val(s->runs, r);
  }
  s->done = (int)st->len;
}

static void root_media(SlShow *s, const SlTn *n, int depth) {
  for (; n; n = n->next) {
    if (n->type == SL_TN_PAR && !depth) root_media(s, n->first, 1);
    if (n->type != SL_TN_MEDIA || !isfinite(n->delay) || n->trigger) continue;
    if (n->tgt.kind == SL_TGT_SOUND && n->tgt.part) {
      Active *a = play_sound(s, n->tgt.part, n->loop);
      a->effect = FALSE;
      a->left = MAX(n->slides, 1);
      sl_player_volume(a->pl, n->volume, n->mute);
    } else if (n->tgt.kind == SL_TGT_SHAPE) {
      int i = shape_of_id(s, n->tgt.shape);
      if (i >= 0 && may_play(s, s->scene->slide->shapes[i]->media)) play_media(s, i, TRUE);
    }
  }
}

static void begin_slide(SlShow *s) {
  if (s->begun) return;
  s->begun = TRUE;
  SlScene *sc = s->scene;
  s->unasked = TRUE;
  if (!s->back) while (s->done < (int)sc->tl->steps->len && ((SlTn *)sc->tl->steps->pdata[s->done])->at_begin) main_step(s);
  if (!s->back && sc->tl->timing && !sc->tl->timing->odf && sc->tl->timing->root) root_media(s, sc->tl->timing->root->first, 0);
  s->unasked = FALSE;
  SlTiming *t = sc->tl->timing;
  if (!s->back && s->sl->pres->format == SL_FORMAT_ODP)
    for (int i = 0; i < sc->slide->n_shapes; i++) {
      const SlShape *sh = sc->slide->shapes[i];
      if (sh->media && !sh->hidden && !sl_media_remote(sh->media) && sh->media->part && !(t && t->root && sh->id && media_node(t->root, sh->id))) {
        gboolean told = FALSE;
        for (guint k = 0; k < sc->tl->seqs->len && !told; k++) told = ((SlTn *)sc->tl->seqs->pdata[k])->trigger == sh->id;
        if (!told) play_media(s, i, TRUE);
      }
    }
  s->back = FALSE;
  arm_advance(s);
  start_tick(s);
}

static SlScene *scene_for(SlShow *s, int idx, int W, int H) {
  SlSlide *sl = slide_at(s, idx);
  if (s->next && s->next->slide->stamp == sl->stamp && s->next->num == idx + 1 && s->next->W == W && s->next->H == H) {
    SlScene *r = s->next;
    s->next = NULL;
    return r;
  }
  return sl_scene_new(s->sl->pres, sl, idx + 1, W, H);
}

static void bind_media(SlShow *s) {
  SlScene *sc = s->scene;
  for (guint i = 0; i < s->media->len; i++) {
    Active *a = s->media->pdata[i];
    SlStageLayer *l = film_layer(s, a);
    if (l && a->shown && a->media->video) l->player = a->pl;
  }
  for (guint i = 0; i < sc->layers->len; i++) {
    SlStageLayer *l = &g_array_index(sc->layers, SlStageLayer, i);
    if (l->shape < 0 || !sc->slide->shapes[l->shape]->media) continue;
    const SlTn *n = node_of(s, l->shape);
    Active *a = active_of(s, l->shape);
    if (n && n->hide_stopped) l->off = !(a && a->pl->playing);
  }
}

static void ensure_scene(SlShow *s) {
  double ox, oy, k;
  int W, H;
  place(s, &ox, &oy, &k, &W, &H);
  SlSlide *sl = slide_at(s, s->sl->cur);
  if (!sl) return;
  if (s->scene && s->scene->slide->stamp == sl->stamp && s->scene->W == W && s->scene->H == H) return;
  SlScene *old = s->scene;
  gboolean same = old && old->slide->stamp == sl->stamp;
  s->scene = scene_for(s, s->sl->cur, W, H);
  if (old && !same) { g_array_set_size(s->runs, 0); s->done = 0; }
  if (same) {
    bind_media(s);
  }
  if (old) sl_scene_free(old);
  g_array_set_size(s->seq_at, s->scene->tl->seqs->len);
}

static gboolean idle_work(gpointer d) {
  SlShow *s = d;
  if (s->tick || s->from) { s->idle = 0; return G_SOURCE_REMOVE; }
  int i = s->sl->cur + 1;
  while (i < count(s) && slide_at(s, i)->skip) i++;
  SlSlide *n = slide_at(s, i);
  if (!s->scene || !n) { s->idle = 0; return G_SOURCE_REMOVE; }
  if (!s->next || s->next->slide->stamp != n->stamp || s->next->W != s->scene->W || s->next->H != s->scene->H || s->next->num != i + 1) {
    sl_scene_free(s->next);
    s->next = sl_scene_new(s->sl->pres, n, i + 1, s->scene->W, s->scene->H);
    return G_SOURCE_CONTINUE;
  }
  if (sl_scene_build(s->next)) return G_SOURCE_CONTINUE;
  s->idle = 0;
  return G_SOURCE_REMOVE;
}

static void want_next(SlShow *s) { if (!s->idle && s->alive) s->idle = g_timeout_add_full(G_PRIORITY_LOW, 30, idle_work, s, NULL); }

static void end_transition(SlShow *s) {
  g_clear_pointer(&s->from, cairo_surface_destroy);
  g_clear_pointer(&s->morph, sl_morph_free);
  queue_all(s);
}

static void run_tick(SlShow *s) {
  if (!s->scene || !s->scene->stage || s->from || s->over) return;
  cairo_rectangle_int_t d;
  if (sl_scene_update(s->scene, (SlRun2 *)s->runs->data, s->runs->len, secs(), &d) && !s->blank) queue_stage(s, &d);
}

static gboolean on_tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
  SlShow *s = d;
  gint64 now = g_get_monotonic_time();
  if (w == s->sl->canvas) s->ticked = now;
  else if (now - s->ticked < 100000) return G_SOURCE_CONTINUE;
  s->frames++;
  if (s->from) {
    double t = (g_get_monotonic_time() - s->tr_start) / (s->tr.ms * 1000.0);
    if (t < 1) { queue_all(s); return G_SOURCE_CONTINUE; }
    end_transition(s);
  }
  if (!s->begun) begin_slide(s);
  run_tick(s);
  if (moving(s)) return G_SOURCE_CONTINUE;
  guint other = w == s->sl->canvas ? s->tick2 : s->tick;
  if (other) gtk_widget_remove_tick_callback(w == s->sl->canvas ? s->watcher : s->sl->canvas, other);
  s->tick = s->tick2 = 0;
  if (g_getenv("OD_DEBUG_SHOW")) g_printerr("show: %d frames in %.2f s\n", s->frames, secs() - s->frames_at / 1e6);
  want_next(s);
  return G_SOURCE_REMOVE;
}

static void start_tick(SlShow *s) {
  if (s->tick) return;
  s->frames = 0;
  s->frames_at = g_get_monotonic_time();
  s->ticked = g_get_monotonic_time();
  s->tick = gtk_widget_add_tick_callback(s->sl->canvas, on_tick, s, NULL);
  if (s->watcher) s->tick2 = gtk_widget_add_tick_callback(s->watcher, on_tick, s, NULL);
}

static gboolean on_advance(gpointer d) {
  SlShow *s = d;
  s->advance = 0;
  if (finite_left(s) || s->from || s->blank || s->events->len) { s->advance = g_timeout_add(100, on_advance, s); return G_SOURCE_REMOVE; }
  for (guint i = 0; i < s->media->len; i++) {
    Active *a = s->media->pdata[i];
    if (!a->effect && a->shape >= 0 && a->pl->playing && !a->pl->loop && a->left <= 1) return G_SOURCE_REMOVE;
  }
  sl_show_step(s, 1);
  return G_SOURCE_REMOVE;
}

static void arm_advance(SlShow *s) {
  SlSlide *sl = slide_at(s, s->sl->cur);
  if (s->advance) { g_source_remove(s->advance); s->advance = 0; }
  if (!sl || !s->begun || s->over || !sl->trans.advance || s->sl->pres->show_manual) return;
  gint64 left = s->advance_at + (gint64)(sl->trans.advance - 1) * 1000 - g_get_monotonic_time();
  s->advance = g_timeout_add((guint)CLAMP(left / 1000, 20, 86400000), on_advance, s);
}

static void update_strip(SlShow *s) {
  char b[40];
  g_snprintf(b, sizeof b, "%d / %d", s->sl->cur + 1, count(s));
  gtk_label_set_text(GTK_LABEL(s->strip_label), b);
}

static void leave(SlShow *s) {
  g_ptr_array_set_size(s->events, 0);
  for (guint i = s->media->len; i-- > 0;) {
    Active *a = s->media->pdata[i];
    if (a->effect) { if (!a->pl->loop) continue; }
    else if (--a->left > 0 && a->pl->playing) a->shape = -1;
    else g_ptr_array_remove_index(s->media, i);
  }
  s->hover = -1;
  s->part = s->drag = SL_BAR_NONE;
  if (s->advance) { g_source_remove(s->advance); s->advance = 0; }
}

void sl_show_arrive(SlShow *s, int from, gboolean animate) {
  if (!s->alive) { update_strip(s); return; }
  gboolean back = s->back;
  cairo_surface_t *old = NULL;
  SlScene *os = s->scene;
  if (os && os->stage) old = cairo_surface_reference(os->stage);
  if (s->over && old) { cairo_surface_destroy(old); old = NULL; }
  if (s->from) { end_transition(s); }
  leave(s);
  SlSlide *was = os ? sl_slide_ref(os->slide) : NULL;
  int was_num = os ? os->num : 0;
  s->over = FALSE;
  s->blank = 0;
  if (os) { s->scene = NULL; sl_scene_free(os); }
  g_array_set_size(s->runs, 0);
  g_array_set_size(s->seq_at, 0);
  s->done = 0;
  ensure_scene(s);
  for (guint i = 0; i < s->seq_at->len; i++) g_array_index(s->seq_at, int, i) = 0;
  s->begun = FALSE;
  s->advance_at = g_get_monotonic_time();
  SlSlide *sl = slide_at(s, s->sl->cur);
  if (!s->scene || !sl) { if (old) cairo_surface_destroy(old); if (was) sl_slide_unref(was); return; }
  if (back) all_done(s);
  bind_media(s);
  cairo_rectangle_int_t d;
  sl_scene_update(s->scene, (SlRun2 *)s->runs->data, s->runs->len, secs(), &d);
  SlTransition tr = back ? (SlTransition){.type = od_animations_enabled(s->sl->canvas) ? SL_TR_FADE : SL_TR_NONE, .ms = BACK_MS} : sl->trans;
  if (!back) {
    if (tr.sound_stop) stop_sounds(s);
    if (sl->trans_sound) { stop_sounds(s); play_sound(s, sl->trans_sound, tr.sound_loop); }
  }
  if (tr.type == SL_TR_RANDOM) tr.ms = CLAMP(tr.ms + (int)(g_random_int() % 8), 100, 30000);
  if (animate && tr.type != SL_TR_NONE && tr.type != SL_TR_CUT && tr.ms > 0) {
    int W = s->scene->W, H = s->scene->H;
    if (!old || cairo_image_surface_get_width(old) != W || cairo_image_surface_get_height(old) != H) {
      if (old) cairo_surface_destroy(old);
      old = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    }
    s->from = old;
    old = NULL;
    s->tr = tr;
    if (tr.type == SL_TR_MORPH) {
      if (was && from >= 0) s->morph = sl_morph_new(s->sl->pres, was, sl, was_num, s->scene->num, W, H);
      if (!s->morph) s->tr.type = SL_TR_FADE;
    }
    s->tr_start = g_get_monotonic_time();
    start_tick(s);
  } else begin_slide(s);
  s->advance_at = g_get_monotonic_time() + (s->from ? s->tr.ms * 1000 : 0);
  if (s->from && s->begun) arm_advance(s);
  if (old) cairo_surface_destroy(old);
  if (was) sl_slide_unref(was);
  update_strip(s);
  queue_all(s);
  start_tick(s);
}

static void go(SlShow *s, int idx, gboolean back) {
  if (idx < 0 || idx >= count(s)) return;
  int from = s->sl->cur;
  if (idx == from && !s->over) return;
  if (!back) g_array_append_val(s->history, from);
  if (s->history->len > 1000) g_array_remove_index(s->history, 0);
  s->back = back;
  if (idx == from) sl_show_arrive(s, from, TRUE);
  else sl_view_goto(s->sl, idx, TRUE);
}

static int neighbour(SlShow *s, int from, int dir) {
  for (int i = from + dir; i >= 0 && i < count(s); i += dir) if (!slide_at(s, i)->skip) return i;
  return -1;
}

static void quit(SlShow *s) {
  sl_presenter_quit(s->sl);
}

static void forward_slide(SlShow *s) {
  int n = neighbour(s, s->sl->cur, 1);
  if (n < 0 && s->sl->pres->show_loop && (n = neighbour(s, -1, 1)) == s->sl->cur) { s->back = FALSE; sl_show_arrive(s, n, TRUE); return; }
  if (n >= 0) { go(s, n, FALSE); return; }
  if (s->over) { quit(s); return; }
  finish(s);
  leave(s);
  for (guint i = s->media->len; i-- > 0;) g_ptr_array_remove_index(s->media, i);
  s->over = TRUE;
  queue_all(s);
}

void sl_show_step(SlShow *s, int dir) {
  if (!s->alive) { if (s->idle) g_source_remove(s->idle); first_frame(s); return; }
  if (!s->scene) return;
  if (s->blank) { set_blank(s, s->blank); return; }
  if (dir > 0) {
    if (s->from) {
      end_transition(s);
      begin_slide(s);
      return;
    }
    if (!s->over) {
      gboolean more = s->done < (int)s->scene->tl->steps->len;
      gboolean cut = finish(s);
      if (more) { main_step(s); arm_advance(s); start_tick(s); return; }
      if (cut) { run_tick(s); start_tick(s); return; }
    }
    forward_slide(s);
    return;
  }
  if (s->over) { s->over = FALSE; s->begun = TRUE; all_done(s); queue_all(s); start_tick(s); return; }
  if (s->from) { end_transition(s); s->begun = TRUE; }
  if (s->begun && s->done > auto_steps(s)) {
    finish(s);
    for (guint i = s->runs->len; i-- > 0;) if (g_array_index(s->runs, SlRun2, i).seq == 0) { g_array_remove_index(s->runs, i); break; }
    s->done--;
    told(s, NULL);
    start_tick(s);
    return;
  }
  int p = neighbour(s, s->sl->cur, -1);
  if (p >= 0) go(s, p, TRUE);
}

static void jump(SlShow *s, int done) {
  double now = secs();
  done = MIN(done, (int)s->scene->tl->steps->len);
  if (s->from) end_transition(s);
  g_array_set_size(s->runs, 0);
  for (int i = 0; i < done; i++) {
    SlRun2 r = {s->scene->tl->steps->pdata[i], now - 1e5 * (done - i), 0};
    g_array_append_val(s->runs, r);
  }
  s->done = done;
  s->begun = TRUE;
  arm_advance(s);
  run_tick(s);
  queue_all(s);
  start_tick(s);
}

static void go_to(SlShow *s, int idx) {
  if (idx < 0 || idx >= count(s)) return;
  if (idx == s->sl->cur && !s->over) { s->back = FALSE; sl_show_arrive(s, idx, FALSE); return; }
  go(s, idx, FALSE);
}

static void do_action(SlShow *s, const char *a) {
  if (*a != '#') { od_open_link(s->sl->canvas, a); return; }
  if (!strcmp(a, "#next")) forward_slide(s);
  else if (!strcmp(a, "#prev")) { int p = neighbour(s, s->sl->cur, -1); if (p >= 0) go_to(s, p); }
  else if (!strcmp(a, "#first")) go_to(s, neighbour(s, -1, 1));
  else if (!strcmp(a, "#last")) go_to(s, neighbour(s, count(s), -1));
  else if (!strcmp(a, "#end")) quit(s);
  else if (!strcmp(a, "#back")) {
    if (s->history->len) {
      int i = g_array_index(s->history, int, s->history->len - 1);
      g_array_set_size(s->history, s->history->len - 1);
      go(s, i, TRUE);
    }
  } else if (g_str_has_prefix(a, "#slide=") || g_str_has_prefix(a, "#page=")) {
    const char *part = strchr(a, '=') + 1;
    for (int i = 0; i < count(s); i++) if (!g_strcmp0(slide_at(s, i)->part, part)) { go_to(s, i); return; }
  }
}

typedef struct { int media, seq; const char *action; } Hit;

static gboolean hit(SlShow *s, double x, double y, Hit *h) {
  *h = (Hit){-1, -1, NULL};
  SlScene *sc = s->scene;
  if (!sc || s->over || s->blank || s->from) return FALSE;
  double px, py;
  to_stage(s, x, y, &px, &py);
  for (int i = sc->slide->n_shapes; i-- > -1;) {
    for (guint k = sc->spots->len; k-- > 0;) {
      const SlSpot *q = &g_array_index(sc->spots, SlSpot, k);
      if (q->shape != i || !sl_scene_visible(sc, i)) continue;
      double a = -q->rot * G_PI / 180, dx = px / sc->k - q->box.x - q->box.w / 2, dy = py / sc->k - q->box.y - q->box.h / 2;
      if (i >= 0) {
        SlBox b;
        sl_scene_box(sc, i, &b);
        const SlShape *sh = sc->slide->shapes[i];
        dx -= (b.x + b.w / 2) / sc->k - (sh->x + sh->w / 2);
        dy -= (b.y + b.h / 2) / sc->k - (sh->y + sh->h / 2);
      }
      if (fabs(dx * cos(a) - dy * sin(a)) <= q->box.w / 2 + 2 && fabs(dx * sin(a) + dy * cos(a)) <= q->box.h / 2 + 2) { h->action = q->action; return TRUE; }
    }
    if (i < 0) break;
    const SlShape *sh = sc->slide->shapes[i];
    if (sh->hidden) continue;
    for (guint k = 0; k < sc->tl->seqs->len; k++)
      if (sh->id && ((SlTn *)sc->tl->seqs->pdata[k])->trigger == sh->id && sl_scene_hit(sc, i, px, py)) { h->seq = (int)k; h->media = sh->media ? i : -1; return TRUE; }
    if (sh->media && sl_scene_hit(sc, i, px, py)) { h->media = i; return TRUE; }
  }
  return FALSE;
}

static void run_seq(SlShow *s, int k) {
  const SlTn *q = s->scene->tl->seqs->pdata[k];
  int at = g_array_index(s->seq_at, int, k), n = 0;
  const SlTn *c = q->first;
  for (const SlTn *i = q->first; i; i = i->next) n++;
  if (!n) return;
  finish(s);
  if (at >= n) {
    at = 0;
    for (guint i = s->runs->len; i-- > 0;) if (g_array_index(s->runs, SlRun2, i).seq == k + 1) g_array_remove_index(s->runs, i);
  }
  for (int i = 0; i < at && c; i++) c = c->next;
  g_array_index(s->seq_at, int, k) = at + 1;
  add_run(s, c, k + 1);
  arm_advance(s);
  start_tick(s);
}

static void set_cursor(SlShow *s, const char *name) {
  GdkWindow *win = gtk_widget_get_window(s->sl->canvas);
  if (!win) return;
  GdkCursor *c = name ? gdk_cursor_new_from_name(gdk_window_get_display(win), name) : NULL;
  gdk_window_set_cursor(win, c);
  if (c) g_object_unref(c);
}

static gboolean hide_cursor(gpointer d) {
  SlShow *s = d;
  s->cursor_timer = 0;
  if (s->tool && !s->remote) { gtk_revealer_set_reveal_child(GTK_REVEALER(s->strip), s->strip_over); if (s->strip_over) s->cursor_timer = g_timeout_add(1200, hide_cursor, s); return G_SOURCE_REMOVE; }
  if (s->strip_over || s->drag) { s->cursor_timer = g_timeout_add(1200, hide_cursor, s); return G_SOURCE_REMOVE; }
  gtk_revealer_set_reveal_child(GTK_REVEALER(s->strip), FALSE);
  s->cursor_hidden = TRUE;
  set_cursor(s, "none");
  if (s->hover >= 0) { queue_media(s, s->hover); s->hover = -1; }
  return G_SOURCE_REMOVE;
}

static void update_pointer(SlShow *s) {
  Hit h;
  gboolean on = hit(s, s->mx, s->my, &h);
  int media = h.media;
  if (media < 0 && s->hover >= 0) {
    SlBox b;
    double f;
    Active *a = active_of(s, s->hover);
    if (a && media_box(s, s->hover, &b)) {
      b = bar_box(s, b);
      if (sl_bar_hit(a->pl, b.x, b.y, b.w, b.h, s->mx, s->my, &f)) { media = s->hover; on = TRUE; }
      else if (b.h < 110 && s->mx >= b.x && s->mx <= b.x + b.w && s->my >= b.y && s->my <= b.y + b.h + 12) media = s->hover;
    }
  }
  if (media != s->hover) {
    if (s->hover >= 0) queue_media(s, s->hover);
    s->hover = media;
    if (media >= 0) queue_media(s, media);
  }
  SlBarPart p = SL_BAR_NONE;
  Active *a = active_of(s, s->hover);
  if (a) {
    SlBox b;
    double f;
    media_box(s, s->hover, &b);
    b = bar_box(s, b);
    p = sl_bar_hit(a->pl, b.x, b.y, b.w, b.h, s->mx, s->my, &f);
  }
  if (p != s->part) { s->part = p; if (s->hover >= 0) queue_media(s, s->hover); }
  if (s->laser || s->laser_drag) set_cursor(s, "none");
  else if (s->tool) set_cursor(s, "crosshair");
  else if (s->cursor_hidden || on != s->hand) set_cursor(s, on ? "pointer" : NULL);
  s->hand = on;
}

static void queue_spot(SlShow *s, double x, double y, double r) {
  double ox, oy, k, f = gtk_widget_get_scale_factor(s->sl->canvas);
  gtk_widget_queue_draw_area(s->sl->canvas, (int)(x - r) - 1, (int)(y - r) - 1, (int)(2 * r) + 3, (int)(2 * r) + 3);
  sl_view_geometry(s->sl, &ox, &oy, &k);
  cairo_rectangle_int_t px = {(int)((x - r - ox) * f), (int)((y - r - oy) * f), (int)(2 * r * f), (int)(2 * r * f)};
  told(s, &px);
}

static void queue_laser(SlShow *s) { queue_spot(s, s->mx, s->my, 22); }

static const guint32 inks[SL_INKS] = {0xff3b30, 0xffcc00, 0x34c759, 0x0a84ff, 0xffffff, 0x101010};

guint32 sl_ink_rgb(int i) { return inks[CLAMP(i, 0, SL_INKS - 1)]; }

void sl_stroke_free(gpointer p) { SlStroke *k = p; g_array_unref(k->pt); g_free(k); }

static double stroke_width(const SlStroke *k) { return k->marker ? 16 : 2.6; }

static void ink_point(SlShow *s, double x, double y) {
  double ox, oy, k;
  sl_view_geometry(s->sl, &ox, &oy, &k);
  float p[2] = {(float)((x - ox) / k), (float)((y - oy) / k)};
  GArray *a = s->stroke->pt;
  if (a->len >= 2) {
    float *l = &g_array_index(a, float, a->len - 2);
    if (hypot(l[0] - p[0], l[1] - p[1]) * k < 1.2) return;
    double lx = ox + l[0] * k, ly = oy + l[1] * k;
    queue_spot(s, (lx + x) / 2, (ly + y) / 2, MAX(fabs(lx - x), fabs(ly - y)) + stroke_width(s->stroke) * k + 2);
  } else queue_spot(s, x, y, stroke_width(s->stroke) * k);
  g_array_append_vals(a, p, 2);
}

static void ink_begin(SlShow *s, double x, double y) {
  if (!s->sl->ink) s->sl->ink = g_ptr_array_new_with_free_func(sl_stroke_free);
  SlStroke *k = s->stroke = g_new0(SlStroke, 1);
  k->slide = s->sl->cur;
  k->rgb = inks[s->ink_colour];
  k->marker = s->tool == SL_TOOL_MARKER;
  k->pt = g_array_new(FALSE, FALSE, sizeof(float));
  g_ptr_array_add(s->sl->ink, k);
  ink_point(s, x, y);
}

static void ink_erase(SlShow *s, gboolean all) {
  GPtrArray *a = s->sl->ink;
  s->stroke = NULL;
  for (guint i = a ? a->len : 0; i-- > 0;) {
    if (((SlStroke *)a->pdata[i])->slide != s->sl->cur) continue;
    g_ptr_array_remove_index(a, i);
    if (!all) break;
  }
  queue_all(s);
}

static void ink_draw(SlShow *s, cairo_t *cr) {
  GPtrArray *a = s->sl->ink;
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  for (guint i = 0; a && i < a->len; i++) {
    const SlStroke *k = a->pdata[i];
    if (k->slide != s->sl->cur) continue;
    const float *p = (const float *)k->pt->data;
    int n = (int)k->pt->len / 2;
    cairo_set_line_width(cr, stroke_width(k));
    cairo_set_source_rgba(cr, (k->rgb >> 16 & 255) / 255., (k->rgb >> 8 & 255) / 255., (k->rgb & 255) / 255., k->marker ? .42 : 1);
    cairo_move_to(cr, p[0], p[1]);
    if (n == 1) cairo_line_to(cr, p[0], p[1]);
    for (int q = 1; q < n; q++) {
      double mx = q + 1 < n ? (p[q * 2] + p[q * 2 + 2]) / 2 : p[q * 2], my = q + 1 < n ? (p[q * 2 + 1] + p[q * 2 + 3]) / 2 : p[q * 2 + 1], x0, y0;
      cairo_get_current_point(cr, &x0, &y0);
      cairo_curve_to(cr, x0 + (p[q * 2] - x0) * 2 / 3, y0 + (p[q * 2 + 1] - y0) * 2 / 3, mx + (p[q * 2] - mx) * 2 / 3, my + (p[q * 2 + 1] - my) * 2 / 3, mx, my);
    }
    cairo_stroke(cr);
  }
}

static void wake(SlShow *s) {
  if (s->remote) return;
  if (s->cursor_timer) g_source_remove(s->cursor_timer);
  s->cursor_timer = g_timeout_add(1800, hide_cursor, s);
  gtk_revealer_set_reveal_child(GTK_REVEALER(s->strip), TRUE);
  update_pointer(s);
  s->cursor_hidden = FALSE;
}

static void bar_drag(SlShow *s, double x) {
  Active *a = active_of(s, s->drag_shape);
  SlBox b;
  double f, f2;
  if (!a || !media_box(s, s->drag_shape, &b)) return;
  b = bar_box(s, b);
  double y = b.h >= 110 ? b.y + b.h - 28 : b.y + b.h + 28;
  if (s->drag == SL_BAR_SEEK) {
    double lo = -1, hi = -1;
    for (double q = b.x; q <= b.x + b.w; q += 2) if (sl_bar_hit(a->pl, b.x, b.y, b.w, b.h, q, y, &f2) == SL_BAR_SEEK) { if (lo < 0) lo = q; hi = q; }
    if (sl_bar_hit(a->pl, b.x, b.y, b.w, b.h, CLAMP(x, lo, hi), y, &f) == SL_BAR_SEEK && a->pl->dur > 0) sl_player_seek(a->pl, f * a->pl->dur);
  } else {
    double lo = -1, hi = -1;
    for (double q = b.x; q <= b.x + b.w; q += 2) if (sl_bar_hit(a->pl, b.x, b.y, b.w, b.h, q, y, &f2) == SL_BAR_VOLUME) { if (lo < 0) lo = q; hi = q; }
    if (sl_bar_hit(a->pl, b.x, b.y, b.w, b.h, CLAMP(x, lo, hi), y, &f) == SL_BAR_VOLUME) sl_player_volume(a->pl, f, FALSE);
  }
  queue_media(s, s->drag_shape);
}

gboolean sl_show_press(SlShow *s, GdkEventButton *e) {
  if (!s->relayed) s->remote = FALSE;
  s->mx = e->x;
  s->my = e->y;
  wake(s);
  if (e->type != GDK_BUTTON_PRESS) return TRUE;
  if (e->button == 3) { sl_show_step(s, -1); return TRUE; }
  if (e->button != 1) return TRUE;
  if (s->blank) { set_blank(s, s->blank); return TRUE; }
  if (s->tool && !s->over && !s->from && s->scene) { ink_begin(s, e->x, e->y); return TRUE; }
  if (e->state & GDK_CONTROL_MASK) { s->laser_drag = TRUE; set_cursor(s, "none"); queue_laser(s); return TRUE; }
  Active *a = active_of(s, s->hover);
  if (a && s->part) {
    switch (s->part) {
      case SL_BAR_PLAY: play_media(s, s->hover, !a->pl->playing); break;
      case SL_BAR_MUTE: sl_player_volume(a->pl, a->pl->volume > 0 ? a->pl->volume : 1, !a->pl->muted); queue_media(s, s->hover); break;
      default: s->drag = s->part; s->drag_shape = s->hover; bar_drag(s, e->x);
    }
    return TRUE;
  }
  Hit h;
  if (hit(s, e->x, e->y, &h)) {
    if (h.action) { char *act = g_strdup(h.action); do_action(s, act); g_free(act); }
    else if (h.seq >= 0) run_seq(s, h.seq);
    else { Active *m = active_of(s, h.media); play_media(s, h.media, !(m && m->pl->playing)); }
    if (s->scene) update_pointer(s);
    return TRUE;
  }
  SlSlide *sl = slide_at(s, s->sl->cur);
  if (sl && sl->trans.no_click && !s->over && !s->from && s->done >= (int)s->scene->tl->steps->len && sl->trans.advance && !s->sl->pres->show_manual) return TRUE;
  sl_show_step(s, 1);
  return TRUE;
}

gboolean sl_show_release(SlShow *s, GdkEventButton *e) {
  if (s->laser_drag) { s->laser_drag = FALSE; queue_laser(s); set_cursor(s, s->laser ? "none" : NULL); }
  s->drag = SL_BAR_NONE;
  s->stroke = NULL;
  return TRUE;
}

gboolean sl_show_motion(SlShow *s, GdkEventMotion *e) {
  if (e->x == s->mx && e->y == s->my) return TRUE;
  if (!s->relayed && s->remote) { s->remote = FALSE; s->stroke = NULL; }
  if (s->laser || s->laser_drag) queue_laser(s);
  s->mx = e->x;
  s->my = e->y;
  if (s->laser || s->laser_drag) queue_laser(s);
  if (s->stroke) { ink_point(s, e->x, e->y); return TRUE; }
  if (s->drag) { bar_drag(s, e->x); return TRUE; }
  wake(s);
  return TRUE;
}

static gboolean number_gone(gpointer d) {
  SlShow *s = d;
  s->number_timer = 0;
  s->number = 0;
  queue_all(s);
  return G_SOURCE_REMOVE;
}

static void sync_tools(SlShow *s) {
  GtkWidget *b[] = {s->b_laser, s->b_pen};
  gboolean on[] = {s->laser, s->tool != SL_TOOL_NONE};
  for (int i = 0; i < 2; i++) if (gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b[i])) != on[i]) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b[i]), on[i]);
  if (!s->remote) set_cursor(s, s->laser ? "none" : s->tool ? "crosshair" : NULL);
  s->hand = FALSE;
  told(s, NULL);
}

static void set_laser(SlShow *s, gboolean on) {
  s->laser = on;
  if (on) s->tool = SL_TOOL_NONE;
  queue_laser(s);
  sync_tools(s);
}

void sl_show_set_tool(SlShow *s, SlTool t) {
  s->stroke = NULL;
  s->tool = t == SL_TOOL_LASER ? SL_TOOL_NONE : t;
  set_laser(s, t == SL_TOOL_LASER);
}

static void set_blank(SlShow *s, int how) {
  if (s->over) return;
  s->blank = s->blank == how ? 0 : how;
  for (guint i = 0; i < s->media->len; i++) {
    Active *a = s->media->pdata[i];
    if (a->shape >= 0 && a->media->video) sl_player_play(a->pl, !s->blank && a->shown && a->pl->state == SL_PL_READY);
  }
  queue_all(s);
}

gboolean sl_show_key(SlShow *s, GdkEventKey *e) {
  guint mods = e->state & gtk_accelerator_get_default_mod_mask(), k = gdk_keyval_to_lower(e->keyval);
  if (sl_presenter_key(s->sl, e)) return TRUE;
  if (e->keyval == GDK_KEY_F5) { if (!(mods & GDK_SHIFT_MASK)) go_to(s, neighbour(s, -1, 1)); return TRUE; }
  if (mods == GDK_CONTROL_MASK && k == GDK_KEY_z) { ink_erase(s, FALSE); return TRUE; }
  if (mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return FALSE;
  if (k == GDK_KEY_Escape && !s->blank && (s->laser || s->tool)) { sl_show_set_tool(s, SL_TOOL_NONE); return TRUE; }
  if (k == GDK_KEY_Escape && !s->sl->doc->fullscreen) { quit(s); return TRUE; }
  int digit = k >= GDK_KEY_0 && k <= GDK_KEY_9 ? (int)(k - GDK_KEY_0) : k >= GDK_KEY_KP_0 && k <= GDK_KEY_KP_9 ? (int)(k - GDK_KEY_KP_0) : -1;
  if (digit >= 0) {
    if (s->number < 10000) s->number = s->number * 10 + digit;
    if (s->number_timer) g_source_remove(s->number_timer);
    s->number_timer = g_timeout_add(3000, number_gone, s);
    queue_all(s);
    return TRUE;
  }
  if ((k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) && s->number) {
    int n = s->number;
    if (s->number_timer) g_source_remove(s->number_timer);
    number_gone(s);
    s->number_timer = 0;
    go_to(s, CLAMP(n, 1, count(s)) - 1);
    return TRUE;
  }
  if (s->blank && k != GDK_KEY_Escape && k != GDK_KEY_F11 && k != GDK_KEY_b && k != GDK_KEY_w && k != GDK_KEY_period && k != GDK_KEY_comma) { set_blank(s, s->blank); return TRUE; }
  switch (k) {
    case GDK_KEY_Right: case GDK_KEY_Down: case GDK_KEY_Page_Down: case GDK_KEY_space: case GDK_KEY_KP_Page_Down: case GDK_KEY_KP_Right: case GDK_KEY_KP_Down:
    case GDK_KEY_n: case GDK_KEY_Return: case GDK_KEY_KP_Enter: sl_show_step(s, 1); return TRUE;
    case GDK_KEY_Left: case GDK_KEY_Up: case GDK_KEY_Page_Up: case GDK_KEY_KP_Page_Up: case GDK_KEY_KP_Left: case GDK_KEY_KP_Up: case GDK_KEY_BackSpace: sl_show_step(s, -1); return TRUE;
    case GDK_KEY_Home: case GDK_KEY_KP_Home: go_to(s, neighbour(s, -1, 1)); return TRUE;
    case GDK_KEY_End: case GDK_KEY_KP_End: go_to(s, neighbour(s, count(s), -1)); return TRUE;
    case GDK_KEY_b: case GDK_KEY_period: set_blank(s, 1); return TRUE;
    case GDK_KEY_w: case GDK_KEY_comma: set_blank(s, 2); return TRUE;
    case GDK_KEY_l: set_laser(s, !s->laser); return TRUE;
    case GDK_KEY_d: sl_show_set_tool(s, s->tool == SL_TOOL_PEN ? SL_TOOL_NONE : SL_TOOL_PEN); return TRUE;
    case GDK_KEY_h: sl_show_set_tool(s, s->tool == SL_TOOL_MARKER ? SL_TOOL_NONE : SL_TOOL_MARKER); return TRUE;
    case GDK_KEY_m:
      for (guint i = 0; i < s->media->len; i++) { Active *a = s->media->pdata[i]; sl_player_volume(a->pl, a->pl->volume, !a->pl->muted); }
      if (s->hover >= 0) queue_media(s, s->hover);
      return TRUE;
    case GDK_KEY_e: ink_erase(s, TRUE); return TRUE;
  }
  return FALSE;
}

static void centred(cairo_t *cr, GtkWidget *w, const char *text, const char *font, double cx, double cy, gboolean box) {
  PangoLayout *l = gtk_widget_create_pango_layout(w, text);
  PangoFontDescription *fd = pango_font_description_from_string(font);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  int lw, lh;
  pango_layout_get_pixel_size(l, &lw, &lh);
  if (box) {
    double r = 12, x = cx - lw / 2.0 - 20, y = cy - lh / 2.0 - 10, bw = lw + 40, bh = lh + 20;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + bw - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + bw - r, y + bh - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + bh - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, .9);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, .2);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
  }
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_move_to(cr, cx - lw / 2.0, cy - lh / 2.0);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

static void laser_spot(cairo_t *cr, double x, double y, double k) {
  cairo_pattern_t *g = cairo_pattern_create_radial(x, y, 3 * k, x, y, 18 * k);
  cairo_pattern_add_color_stop_rgba(g, 0, 1, .18, .25, .9);
  cairo_pattern_add_color_stop_rgba(g, .25, 1, .18, .25, .45);
  cairo_pattern_add_color_stop_rgba(g, 1, 1, .18, .25, 0);
  cairo_set_source(cr, g);
  cairo_arc(cr, x, y, 18 * k, 0, 2 * G_PI);
  cairo_fill(cr);
  cairo_pattern_destroy(g);
  cairo_set_source_rgb(cr, 1, .85, .87);
  cairo_arc(cr, x, y, 3 * k, 0, 2 * G_PI);
  cairo_fill(cr);
}

void sl_show_draw(SlShow *s, cairo_t *cr) {
  GtkWidget *w = s->sl->canvas;
  double W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w);
  cairo_set_source_rgb(cr, 0, 0, 0);
  cairo_paint(cr);
  if (!s->alive) return;
  ensure_scene(s);
  if (!s->scene) return;
  if (s->blank) {
    if (s->blank == 2) { cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr); }
  } else if (s->over) {
    centred(cr, w, _("Конец показа"), "sans 600 22px", W / 2, H / 2 - 16, FALSE);
    cairo_push_group(cr);
    centred(cr, w, _("Щёлкните, чтобы выйти"), "sans 14px", W / 2, H / 2 + 18, FALSE);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, .6);
  } else {
    double ox, oy, k, f = gtk_widget_get_scale_factor(w);
    int pw, ph;
    place(s, &ox, &oy, &k, &pw, &ph);
    if (!s->scene->stage) { cairo_rectangle_int_t d; sl_scene_update(s->scene, (SlRun2 *)s->runs->data, s->runs->len, secs(), &d); }
    cairo_save(cr);
    cairo_translate(cr, ox, oy);
    cairo_scale(cr, 1 / f, 1 / f);
    if (s->from) {
      double t = CLAMP((g_get_monotonic_time() - s->tr_start) / (s->tr.ms * 1000.0), 0, 1), e = od_ease_in_out(t);
      if (s->morph) { cairo_rectangle(cr, 0, 0, pw, ph); cairo_clip(cr); sl_morph_draw(s->morph, cr, e); }
      else sl_transition_draw(cr, &s->tr, s->from, s->scene->stage, 0, 0, pw, ph, e);
    } else {
      cairo_set_source_surface(cr, s->scene->stage, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
      cairo_paint(cr);
    }
    cairo_restore(cr);
    if (!s->from && s->sl->ink) {
      cairo_save(cr);
      cairo_translate(cr, ox, oy);
      cairo_scale(cr, k, k);
      cairo_rectangle(cr, 0, 0, s->sl->pres->width, s->sl->pres->height);
      cairo_clip(cr);
      ink_draw(s, cr);
      cairo_restore(cr);
    }
    if (!s->from) sl_ai_draw(s->sl, cr, s->scene->stage, ox, oy, k);
    SlBox b;
    if (!s->from && s->hover >= 0 && media_box(s, s->hover, &b)) {
      Active *a = active_of(s, s->hover);
      if (!a || (!a->shown && a->media->video)) sl_play_button(cr, b.x + b.w / 2, b.y + b.h / 2, CLAMP(MIN(b.w, b.h) * .16, 16, 36), TRUE, 1);
      if (a) { SlBox c = bar_box(s, b); sl_bar_draw(cr, a->pl, c.x, c.y, c.w, c.h, s->drag ? s->drag : s->part, 1); }
    }
  }
  if (s->number) { char b[16]; g_snprintf(b, sizeof b, "%d", s->number); centred(cr, w, b, "sans 700 28px", W / 2, H - 60, TRUE); }
  if ((s->laser || s->laser_drag) && (s->remote || !s->cursor_hidden)) laser_spot(cr, s->mx, s->my, 1);
}

void sl_show_paint(SlShow *s, cairo_t *cr, double w) {
  if (!s->scene || !s->scene->stage) return;
  double k = w / s->scene->W, pt = w / s->sl->pres->width;
  cairo_save(cr);
  cairo_rectangle(cr, 0, 0, w, s->scene->H * k);
  cairo_clip(cr);
  double t = s->from ? CLAMP((g_get_monotonic_time() - s->tr_start) / (s->tr.ms * 1000.0), 0, 1) : 1;
  cairo_save(cr);
  cairo_scale(cr, k, k);
  for (int i = s->from ? 0 : 1; i < 2; i++) {
    cairo_set_source_surface(cr, i ? s->scene->stage : s->from, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), moving(s) || s->from ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_GOOD);
    cairo_paint_with_alpha(cr, i ? t : 1);
  }
  cairo_restore(cr);
  if (!s->from) { cairo_save(cr); cairo_scale(cr, pt, pt); ink_draw(s, cr); cairo_restore(cr); }
  if (s->laser || s->laser_drag) {
    double ox, oy, q;
    sl_view_geometry(s->sl, &ox, &oy, &q);
    if (s->remote || !s->cursor_hidden) laser_spot(cr, (s->mx - ox) / q * pt, (s->my - oy) / q * pt, .8);
  }
  cairo_restore(cr);
}

void sl_show_state(SlShow *s, SlShowState *o) {
  *o = (SlShowState){.slide = s->sl->cur, .count = count(s), .done = s->done, .steps = s->scene ? (int)s->scene->tl->steps->len : 0, .blank = s->blank,
                     .over = s->over, .alive = s->alive && s->scene, .tool = s->laser ? SL_TOOL_LASER : s->tool, .ink = s->ink_colour, .next = neighbour(s, s->sl->cur, 1)};
  if (o->next < 0 && s->sl->pres->show_loop) o->next = neighbour(s, -1, 1);
  if (s->scene) o->px = s->scene->W;
}

void sl_show_watch(SlShow *s, GtkWidget *ticker, SlShowWatch f, gpointer data) {
  if (s->tick2) gtk_widget_remove_tick_callback(s->watcher, s->tick2);
  s->tick2 = 0;
  s->watcher = ticker;
  s->watch = f;
  s->watch_data = data;
  if (ticker && s->tick) s->tick2 = gtk_widget_add_tick_callback(ticker, on_tick, s, NULL);
}

void sl_show_goto(SlShow *s, int slide) { if (s->alive) go_to(s, slide); }
void sl_show_set_blank(SlShow *s, int how) { set_blank(s, how); }
void sl_show_set_ink(SlShow *s, int colour) { s->ink_colour = CLAMP(colour, 0, SL_INKS - 1); told(s, NULL); }
void sl_show_erase(SlShow *s) { ink_erase(s, TRUE); }
void sl_show_resume(SlShow *s, int done) { s->resume = done; }

void sl_show_remote(SlShow *s, GdkEventType type, double fx, double fy, guint button, guint state) {
  double ox, oy, k;
  if (type == GDK_LEAVE_NOTIFY) {
    if (s->remote && s->laser) queue_laser(s);
    s->remote = FALSE;
    s->cursor_hidden = TRUE;
    s->stroke = NULL;
    s->laser_drag = FALSE;
    return;
  }
  sl_view_geometry(s->sl, &ox, &oy, &k);
  double x = ox + fx * s->sl->pres->width * k, y = oy + fy * s->sl->pres->height * k;
  if (!s->remote && s->laser) queue_laser(s);
  s->remote = s->relayed = TRUE;
  if (type == GDK_BUTTON_RELEASE) { GdkEventButton e = {.type = type, .x = x, .y = y, .button = button}; sl_show_release(s, &e); }
  else if (type == GDK_BUTTON_PRESS) { GdkEventButton e = {.type = type, .x = x, .y = y, .button = button, .state = state}; s->hover = -1; s->part = SL_BAR_NONE; sl_show_press(s, &e); }
  else { GdkEventMotion e = {.type = type, .x = x, .y = y, .state = state}; sl_show_motion(s, &e); }
  s->relayed = FALSE;
}

static void strip_prev(GtkWidget *b, SlShow *s) { sl_show_step(s, -1); gtk_widget_grab_focus(s->sl->canvas); }
static void strip_next(GtkWidget *b, SlShow *s) { sl_show_step(s, 1); gtk_widget_grab_focus(s->sl->canvas); }
static void strip_exit(GtkWidget *b, SlShow *s) { quit(s); }
static void strip_blank(GtkWidget *b, SlShow *s) { set_blank(s, 1); gtk_widget_grab_focus(s->sl->canvas); }
static void strip_laser(GtkWidget *b, SlShow *s) {
  gboolean on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b));
  if (on != s->laser) set_laser(s, on);
  gtk_widget_grab_focus(s->sl->canvas);
}
static void strip_pen(GtkWidget *b, SlShow *s) {
  gboolean on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b));
  if (on != (s->tool != SL_TOOL_NONE)) sl_show_set_tool(s, on ? SL_TOOL_PEN : SL_TOOL_NONE);
  gtk_widget_grab_focus(s->sl->canvas);
}
static void strip_screens(GtkWidget *b, SlShow *s) { gtk_widget_grab_focus(s->sl->canvas); sl_presenter_toggle(s->sl); }
static gboolean strip_cross(GtkWidget *w, GdkEventCrossing *e, SlShow *s) {
  if (e->detail != GDK_NOTIFY_INFERIOR) s->strip_over = e->type == GDK_ENTER_NOTIFY;
  return FALSE;
}

static void build_strip(SlShow *s) {
  s->strip = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(s->strip), GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
  gtk_revealer_set_transition_duration(GTK_REVEALER(s->strip), 160);
  gtk_widget_set_halign(s->strip, GTK_ALIGN_START);
  gtk_widget_set_valign(s->strip, GTK_ALIGN_END);
  gtk_widget_set_margin_start(s->strip, 16);
  gtk_widget_set_margin_bottom(s->strip, 16);
  GtkWidget *ev = gtk_event_box_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_style_context_add_class(gtk_widget_get_style_context(box), "sl-strip");
  gtk_widget_add_events(ev, GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_BUTTON_PRESS_MASK);
  g_signal_connect(ev, "enter-notify-event", G_CALLBACK(strip_cross), s);
  g_signal_connect(ev, "leave-notify-event", G_CALLBACK(strip_cross), s);
  g_signal_connect(ev, "button-press-event", G_CALLBACK(gtk_true), NULL);
  GtkWidget *p = od_button_new("arrow-left", OD_ICON_EDIT), *n = od_button_new("arrow-right", OD_ICON_EDIT), *x = od_button_new("x", OD_ICON_EDIT);
  s->strip_label = gtk_label_new("");
  gtk_label_set_width_chars(GTK_LABEL(s->strip_label), 7);
  s->b_laser = od_toggle_new("pointer", OD_ICON_EDIT);
  s->b_pen = od_toggle_new("ballpen", OD_ICON_EDIT);
  s->b_blank = od_button_new("eye-off", OD_ICON_EDIT);
  GtkWidget *two = od_button_new("presentation", OD_ICON_EDIT);
  GtkWidget *all[] = {p, s->strip_label, n, s->b_laser, s->b_pen, s->b_blank, two, x};
  for (guint i = 0; i < G_N_ELEMENTS(all); i++) {
    gtk_widget_set_can_focus(all[i], FALSE);
    gtk_box_pack_start(GTK_BOX(box), all[i], FALSE, FALSE, 0);
  }
  g_signal_connect(p, "clicked", G_CALLBACK(strip_prev), s);
  g_signal_connect(n, "clicked", G_CALLBACK(strip_next), s);
  g_signal_connect(s->b_laser, "toggled", G_CALLBACK(strip_laser), s);
  g_signal_connect(s->b_pen, "toggled", G_CALLBACK(strip_pen), s);
  g_signal_connect(two, "clicked", G_CALLBACK(strip_screens), s);
  g_signal_connect(s->b_blank, "clicked", G_CALLBACK(strip_blank), s);
  g_signal_connect(x, "clicked", G_CALLBACK(strip_exit), s);
  gtk_container_add(GTK_CONTAINER(ev), box);
  gtk_container_add(GTK_CONTAINER(s->strip), ev);
  gtk_overlay_add_overlay(GTK_OVERLAY(s->sl->overlay), s->strip);
  gtk_widget_show_all(s->strip);
}

static gboolean first_frame(gpointer d) {
  SlShow *s = d;
  s->idle = 0;
  if (!s->alive) {
    int done = s->resume;
    s->alive = TRUE;
    s->back = FALSE;
    sl_show_arrive(s, -1, done < 0);
    if (done >= 0 && s->scene) jump(s, done);
  }
  return G_SOURCE_REMOVE;
}

SlShow *sl_show_new(Sl *sl) {
  SlShow *s = g_new0(SlShow, 1);
  s->sl = sl;
  s->hover = s->drag_shape = s->resume = -1;
  s->mx = s->my = -1;
  s->runs = g_array_new(FALSE, FALSE, sizeof(SlRun2));
  s->seq_at = g_array_new(FALSE, TRUE, sizeof(int));
  s->history = g_array_new(FALSE, FALSE, sizeof(int));
  s->events = g_ptr_array_new_with_free_func(event_free);
  s->media = g_ptr_array_new_with_free_func(active_free);
  build_strip(s);
  update_strip(s);
  s->cursor_timer = g_timeout_add(1200, hide_cursor, s);
  s->begun = FALSE;
  s->idle = g_timeout_add(120, first_frame, s);
  return s;
}

void sl_show_free(SlShow *s) {
  if (!s) return;
  if (s->tick) gtk_widget_remove_tick_callback(s->sl->canvas, s->tick);
  if (s->tick2) gtk_widget_remove_tick_callback(s->watcher, s->tick2);
  s->watch = NULL;
  if (s->idle) g_source_remove(s->idle);
  if (s->advance) g_source_remove(s->advance);
  if (s->cursor_timer) g_source_remove(s->cursor_timer);
  if (s->number_timer) g_source_remove(s->number_timer);
  g_ptr_array_unref(s->events);
  g_ptr_array_unref(s->media);
  g_clear_pointer(&s->from, cairo_surface_destroy);
  sl_morph_free(s->morph);
  sl_scene_free(s->scene);
  sl_scene_free(s->next);
  g_array_unref(s->runs);
  g_array_unref(s->seq_at);
  g_array_unref(s->history);
  if (gtk_widget_get_parent(s->strip)) gtk_widget_destroy(s->strip);
  set_cursor(s, NULL);
  g_free(s);
}

void sl_show_changed(SlShow *s) {
  SlSlide *sl = slide_at(s, s->sl->cur);
  if (s->next) { sl_scene_free(s->next); s->next = NULL; }
  if (!s->scene || !sl || s->scene->slide->stamp == sl->stamp) return;
  if (s->from) end_transition(s);
  leave(s);
  int done = s->done;
  ensure_scene(s);
  bind_media(s);
  all_done(s);
  (void)done;
  s->begun = TRUE;
  update_strip(s);
  queue_all(s);
}
