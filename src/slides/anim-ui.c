#include "authoring.h"
#include "fx.h"
#include "i18n.h"
#include "media.h"
#include "morph.h"
#include "scene.h"
#include "show.h"
#include "slides.h"
#include "theme.h"
#include "ui.h"
#include "util.h"
#include <math.h>
#include <string.h>

struct SlAnimUi {
  GtkWidget *pane, *type, *type_box, *dirs, *secs, *timed, *after, *list, *add, *paras, *play, *scroll;
  int open;
  gboolean loading, by_para;
  SlScene *scene;
  SlMorph *morph;
  cairo_surface_t *from;
  SlTransition tr;
  GArray *runs;
  double began, until;
  int step;
  guint tick;
  SlPlayer *probe;
  char *probe_name, *probe_ext;
};

static double secs(void) { return g_get_monotonic_time() / 1e6; }

static SlAnimUi *state(Sl *sl) {
  if (!sl->anim) sl->anim = g_new0(SlAnimUi, 1);
  return sl->anim;
}

void sl_anim_stop(Sl *sl) {
  SlAnimUi *u = sl->anim;
  if (!u || !u->scene) return;
  if (u->tick) gtk_widget_remove_tick_callback(sl->canvas, u->tick);
  u->tick = 0;
  sl_scene_free(u->scene);
  u->scene = NULL;
  sl_morph_free(u->morph);
  u->morph = NULL;
  g_clear_pointer(&u->from, cairo_surface_destroy);
  g_clear_pointer(&u->runs, g_array_unref);
  if (u->play) od_icon_set_name(od_button_get_icon(u->play), "player-play");
  gtk_widget_queue_draw(sl->canvas);
}

static gboolean next_step(SlAnimUi *u, double now) {
  if (u->step >= (int)u->scene->tl->steps->len) return FALSE;
  const SlTn *t = u->scene->tl->steps->pdata[u->step++];
  SlRun2 r = {t, now, 0};
  g_array_append_val(u->runs, r);
  double end = sl_step_end(t);
  u->until = now + CLAMP(isfinite(end) ? end : 3, .05, 10) + .25;
  return TRUE;
}

static gboolean preview_tick(GtkWidget *w, GdkFrameClock *c, gpointer d) {
  Sl *sl = d;
  SlAnimUi *u = sl->anim;
  double now = secs();
  gtk_widget_queue_draw(w);
  if (u->from) {
    if (now - u->began < u->tr.ms / 1000.0) return G_SOURCE_CONTINUE;
    g_clear_pointer(&u->from, cairo_surface_destroy);
    u->until = now + .2;
  }
  if (now >= u->until && !next_step(u, now)) {
    u->tick = 0;
    sl_anim_stop(sl);
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static void preview(Sl *sl, gboolean with_transition) {
  SlAnimUi *u = state(sl);
  sl_editor_commit_text(sl);
  sl_inplace_stop(sl);
  sl_anim_stop(sl);
  SlSlide *s = sl_cur_slide(sl);
  if (!s) return;
  double ox, oy, k;
  sl_view_geometry(sl, &ox, &oy, &k);
  k *= gtk_widget_get_scale_factor(sl->canvas);
  int W = MAX((int)round(sl->pres->width * k), 16), H = MAX((int)round(sl->pres->height * k), 16);
  u->scene = sl_scene_new(sl->pres, s, sl->cur + 1, W, H);
  u->runs = g_array_new(FALSE, FALSE, sizeof(SlRun2));
  u->step = 0;
  u->began = secs();
  u->tr = s->trans;
  with_transition = with_transition && s->trans.type != SL_TR_NONE && s->trans.type != SL_TR_CUT && s->trans.ms > 0;
  if (!with_transition && !u->scene->tl->steps->len) {
    sl_scene_free(u->scene);
    u->scene = NULL;
    g_clear_pointer(&u->runs, g_array_unref);
    return;
  }
  if (with_transition) {
    SlSlide *p = sl->cur > 0 ? sl->pres->slides->pdata[sl->cur - 1] : NULL;
    SlRenderOpts o = {.slide_number = sl->cur};
    u->from = p ? sl_render_surface(sl->pres, p, W, &o) : cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    if (u->tr.type == SL_TR_MORPH) {
      if (p) u->morph = sl_morph_new(sl->pres, p, s, sl->cur, sl->cur + 1, W, H);
      if (!u->morph) u->tr.type = SL_TR_FADE;
    }
    u->began = secs();
  }
  u->until = u->began + (with_transition ? 1e9 : .3);
  cairo_rectangle_int_t dirty;
  sl_scene_update(u->scene, NULL, 0, u->began, &dirty);
  u->tick = gtk_widget_add_tick_callback(sl->canvas, preview_tick, sl, NULL);
  if (u->play) od_icon_set_name(od_button_get_icon(u->play), "player-stop");
  gtk_widget_queue_draw(sl->canvas);
}

gboolean sl_anim_draw(Sl *sl, cairo_t *cr, double ox, double oy, double scale) {
  SlAnimUi *u = sl->anim;
  if (!u || !u->scene) return FALSE;
  double w = sl->pres->width * scale, h = sl->pres->height * scale, now = secs();
  cairo_rectangle_int_t dirty;
  sl_scene_update(u->scene, (SlRun2 *)u->runs->data, u->runs->len, now, &dirty);
  if (u->from) {
    double t = od_ease_in_out(CLAMP((now - u->began) * 1000 / u->tr.ms, 0, 1));
    if (u->morph) {
      cairo_save(cr);
      cairo_translate(cr, ox, oy);
      cairo_scale(cr, w / u->scene->W, h / u->scene->H);
      sl_morph_draw(u->morph, cr, t);
      cairo_restore(cr);
    } else sl_transition_draw(cr, &u->tr, u->from, u->scene->stage, ox, oy, w, h, t);
  } else if (u->scene->stage) sl_paint_surface(cr, u->scene->stage, ox, oy, w, 1);
  return TRUE;
}

static void put_timing(Sl *sl, SlTiming *t) {
  if (!t) return;
  SlSlide *s = sl_editor_begin(sl, FALSE);
  sl_timing_unref(s->timing);
  s->timing = t;
  s->timing_dirty = TRUE;
  sl_editor_end(sl);
}

void sl_anim_duplicated(Sl *sl, int id, int copy) {
  SlSlide *s = sl_cur_slide(sl);
  SlTiming *t = s && s->timing && sl->pres->format == SL_FORMAT_PPTX ? sl_te_copy(s->timing, id, copy) : NULL;
  if (!t) return;
  sl_timing_unref(s->timing);
  s->timing = t;
  s->timing_dirty = TRUE;
  sl_slide_touch(s);
  sl_editor_end(sl);
}

static SlTiming *timing(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  return s ? sl_timing_get(sl->pres, s) : NULL;
}

static const SlShape *shape_by_id(const SlSlide *s, int id) {
  for (int i = 0; s && id > 0 && i < s->n_shapes; i++) if (s->shapes[i]->id == id) return s->shapes[i];
  return NULL;
}

static int data_of(gpointer w, const char *key) { return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), key)); }

static void on_add(GtkWidget *row, Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s || sl->sel < 0 || sl->sel >= s->n_shapes || sl_sel_count(sl) != 1) return;
  SlAnimUi *u = state(sl);
  int id = s->shapes[sl->sel]->id, kind = data_of(row, "sl-fx");
  gboolean by_para = u->by_para;
  sl_editor_commit_text(sl);
  s = sl_cur_slide(sl);
  const SlShape *sh = shape_by_id(s, id);
  if (!sh) return;
  SlTiming *t = sl_te_add(timing(sl), sh, kind, SL_START_CLICK, 0, by_para);
  if (!t) { od_toast(sl->root, _("К этому объекту эффект добавить нельзя")); return; }
  put_timing(sl, t);
  GArray *a = sl_timing_effects(timing(sl));
  for (guint i = 0; i < a->len; i++) if (!g_array_index(a, SlEffect, i).trigger) u->open = g_array_index(a, SlEffect, i).tn->id;
  g_array_unref(a);
}

static void on_paras(GtkWidget *b, Sl *sl) { state(sl)->by_para = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)); }

static void on_start(GtkWidget *d, int i, gpointer p) {
  Sl *sl = p;
  put_timing(sl, sl_te_start(timing(sl), state(sl)->open, i == 1 ? SL_START_WITH : i == 2 ? SL_START_AFTER : SL_START_CLICK));
}

static void on_remove(GtkWidget *b, Sl *sl) { put_timing(sl, sl_te_remove(timing(sl), state(sl)->open)); }

static void on_move(GtkWidget *b, Sl *sl) {
  int to = data_of(b, "sl-to");
  put_timing(sl, sl_te_move(timing(sl), state(sl)->open, MAX(to, 0)));
}

static void on_row(GtkWidget *b, Sl *sl) {
  SlAnimUi *u = state(sl);
  int id = data_of(b, "sl-id"), shape = data_of(b, "sl-shape");
  u->open = u->open == id ? 0 : id;
  sl_editor_commit_text(sl);
  SlSlide *s = sl_cur_slide(sl);
  for (int i = 0; i < s->n_shapes; i++) if (shape > 0 && s->shapes[i]->id == shape) sl_sel_set(sl, &i, 1, i);
  sl_editor_update(sl);
}

typedef void (*SecsFn)(Sl *sl, double v);
typedef struct { Sl *sl; GtkWidget *label; double v, min, max; SecsFn fn; } Secs;

static void secs_show(Secs *s) {
  char *n = g_strdup_printf("%.2f", s->v), *t;
  for (char *e = n + strlen(n) - 1; e > n && (*e == '0' || *e == '.' || *e == ','); e--) { gboolean dot = *e != '0'; *e = 0; if (dot) break; }
  g_strdelimit(n, ".", od_decimal_point());
  t = g_strdup_printf(_("%s с"), n);
  gtk_label_set_text(GTK_LABEL(s->label), t);
  g_free(n);
  g_free(t);
}

static void secs_by(GtkWidget *b, Secs *s) {
  int dir = data_of(b, "sl-dir");
  double at = s->v - (dir < 0 ? 1e-6 : 0), by = at < 2 ? .25 : at < 10 ? .5 : 5;
  double v = CLAMP((dir < 0 ? ceil(s->v / by - 1e-6) - 1 : floor(s->v / by + 1e-6) + 1) * by, s->min, s->max);
  if (fabs(v - s->v) < 1e-6) return;
  s->v = v;
  secs_show(s);
  s->fn(s->sl, v);
}

static GtkWidget *secs_new(Sl *sl, double v, double min, double max, SecsFn fn) {
  Secs *s = g_new0(Secs, 1);
  *s = (Secs){sl, gtk_label_new(""), v, min, max, fn};
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *b[2] = {od_button_new("minus", 16), od_button_new("plus", 16)};
  gtk_style_context_add_class(gtk_widget_get_style_context(box), "od-stepper");
  for (int i = 0; i < 2; i++) {
    g_object_set_data(G_OBJECT(b[i]), "sl-dir", GINT_TO_POINTER(i ? 1 : -1));
    g_signal_connect(b[i], "clicked", G_CALLBACK(secs_by), s);
  }
  gtk_label_set_width_chars(GTK_LABEL(s->label), 6);
  gtk_box_pack_start(GTK_BOX(box), b[0], FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), s->label, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), b[1], FALSE, FALSE, 0);
  g_object_set_data_full(G_OBJECT(box), "sl-secs", s, g_free);
  gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
  secs_show(s);
  return box;
}

static void secs_set(GtkWidget *w, double v) {
  Secs *s = g_object_get_data(G_OBJECT(w), "sl-secs");
  s->v = v;
  secs_show(s);
}

static void fx_dur(Sl *sl, double v) { put_timing(sl, sl_te_times(timing(sl), state(sl)->open, v, -1)); }
static void fx_delay(Sl *sl, double v) { put_timing(sl, sl_te_times(timing(sl), state(sl)->open, -1, v)); }

static SlTransition *trans_begin(Sl *sl) {
  SlSlide *s = sl_editor_begin(sl, FALSE);
  s->trans_dirty = TRUE;
  return &s->trans;
}

static void on_type(GtkWidget *d, int i, gpointer p) {
  Sl *sl = p;
  int n;
  const SlTransChoice *c = sl_trans_choices(&n);
  if (i < 0 || i >= n) return;
  SlTransition *t = trans_begin(sl);
  t->type = c[i].type;
  t->ms = c[i].ms;
  t->dx = c[i].dirs ? -1 : 0;
  t->dy = t->n = 0;
  t->horz = FALSE;
  t->out = TRUE;
  if (t->type == SL_TR_WHEEL) t->n = 1;
  if (t->type == SL_TR_DOORS) t->dx = -1;
  sl_editor_end(sl);
  preview(sl, TRUE);
}

static void on_dir(GtkWidget *b, Sl *sl) {
  if (state(sl)->loading) return;
  int d = data_of(b, "sl-dir");
  SlTransition *t = trans_begin(sl);
  t->dx = d == 0 ? -1 : d == 1 ? 1 : 0;
  t->dy = d == 2 ? -1 : d == 3 ? 1 : 0;
  sl_editor_end(sl);
  preview(sl, TRUE);
}

static void tr_dur(Sl *sl, double v) { trans_begin(sl)->ms = (int)lround(v * 1000); sl_editor_end(sl); }
static void tr_after(Sl *sl, double v) { trans_begin(sl)->advance = (int)lround(v * 1000) + 1; sl_editor_end(sl); }

static void on_timed(GtkWidget *b, Sl *sl) {
  if (state(sl)->loading) return;
  trans_begin(sl)->advance = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)) ? 5001 : 0;
  sl_editor_end(sl);
}

static void on_all(GtkWidget *b, Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s) return;
  SlTransition t = s->trans;
  GPtrArray *a = g_ptr_array_new_with_free_func((GDestroyNotify)sl_slide_unref);
  for (guint i = 0; i < sl->pres->slides->len; i++) {
    SlSlide *o = sl->pres->slides->pdata[i], *c = sl_slide_copy(o);
    gboolean loop = c->trans.sound_loop, stop = c->trans.sound_stop;
    if (o != s) {
      c->trans = t;
      c->trans.sound_loop = loop;
      c->trans.sound_stop = stop;
      c->trans_dirty = c->dirty = TRUE;
    }
    g_ptr_array_add(a, c);
  }
  sl_editor_swap_slides(sl, a, sl->cur);
  g_ptr_array_unref(a);
  od_toast(sl->root, _("Переход применён ко всем слайдам"));
}

static void on_play(GtkWidget *b, Sl *sl) {
  if (state(sl)->scene) sl_anim_stop(sl); else preview(sl, TRUE);
}

static GtkWidget *caption(const char *text) {
  GtkWidget *l = gtk_label_new(text);
  gtk_style_context_add_class(gtk_widget_get_style_context(l), "sl-anim-cap");
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  return l;
}

static GtkWidget *line(const char *text, GtkWidget *w) {
  GtkWidget *b = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_box_pack_start(GTK_BOX(b), l, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(b), w, FALSE, FALSE, 0);
  return b;
}

static gboolean dot_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
  static const guint32 c[] = {0x8a8a8a, 0x00e05a, 0xffc800, 0xff2d3f, 0x1e90ff, 0x1e90ff, 0x8a8a8a};
  guint32 v = c[CLAMP(GPOINTER_TO_INT(d), 0, 6)];
  cairo_arc(cr, gtk_widget_get_allocated_width(w) / 2.0, gtk_widget_get_allocated_height(w) / 2.0, 4.5, 0, 2 * G_PI);
  cairo_set_source_rgb(cr, (v >> 16) / 255.0, (v >> 8 & 255) / 255.0, (v & 255) / 255.0);
  cairo_fill(cr);
  return FALSE;
}

static char *target_name(const SlSlide *s, const SlEffect *e) {
  const SlShape *sh = shape_by_id(s, e->tgt.shape);
  char *t = NULL;
  if (sh && sh->text && sh->text->n_paras) {
    if (e->tgt.kind == SL_TGT_PARAS && e->tgt.p0 >= 0 && e->tgt.p0 < sh->text->n_paras) {
      GString *g = g_string_new(NULL);
      const SlPara *p = &sh->text->paras[e->tgt.p0];
      for (int i = 0; i < p->n_runs; i++) g_string_append(g, p->runs[i].text ? p->runs[i].text : "");
      t = g_string_free(g, FALSE);
    } else t = sl_text_plain(sh->text);
    g_strdelimit(t, "\n\v\t", ' ');
    g_strstrip(t);
    if (!*t) g_clear_pointer(&t, g_free);
  }
  if (!t) t = g_strdup(sh && sh->name && *sh->name ? sh->name : _("Объект"));
  return t;
}

static void destroy(GtkWidget *w, gpointer d) { gtk_widget_destroy(w); }

static void fill_list(Sl *sl) {
  SlAnimUi *u = sl->anim;
  SlSlide *s = sl_cur_slide(sl);
  gtk_container_foreach(GTK_CONTAINER(u->list), destroy, NULL);
  SlTiming *t = timing(sl);
  GArray *a = sl_timing_effects(t);
  for (guint i = a->len; i-- > 0;) {
    const SlEffect *e = &g_array_index(a, SlEffect, i);
    if (e->tgt.shape > 0 && !shape_by_id(s, e->tgt.shape)) g_array_remove_index(a, i);
  }
  int clicks = 0, last_trigger = 0, shown = 0;
  gboolean found = FALSE;
  for (guint i = 0; i < a->len && shown < 400; i++, shown++) {
    const SlEffect *e = &g_array_index(a, SlEffect, i);
    if (e->trigger && e->trigger != last_trigger) {
      const SlShape *by = shape_by_id(s, e->trigger);
      char *c = g_strdup_printf(_("По клику: %s"), by && by->name ? by->name : _("Объект"));
      GtkWidget *l = caption(c);
      gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
      gtk_box_pack_start(GTK_BOX(u->list), l, FALSE, FALSE, 6);
      last_trigger = e->trigger;
      g_free(c);
    }
    GtkWidget *b = gtk_button_new(), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *dot = gtk_drawing_area_new();
    char num[12] = "";
    if (e->start == SL_START_CLICK && !e->trigger) g_snprintf(num, sizeof num, "%d", ++clicks);
    GtkWidget *n = gtk_label_new(num), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_label_set_width_chars(GTK_LABEL(n), 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(n), "sl-anim-num");
    gtk_widget_set_size_request(dot, 10, 10);
    g_signal_connect(dot, "draw", G_CALLBACK(dot_draw), GINT_TO_POINTER((int)e->cls));
    char *name = sl_effect_name(e), *what = target_name(s, e);
    GtkWidget *l1 = gtk_label_new(name), *l2 = gtk_label_new(what);
    gtk_label_set_xalign(GTK_LABEL(l1), 0);
    gtk_label_set_xalign(GTK_LABEL(l2), 0);
    gtk_label_set_ellipsize(GTK_LABEL(l1), PANGO_ELLIPSIZE_END);
    gtk_label_set_ellipsize(GTK_LABEL(l2), PANGO_ELLIPSIZE_END);
    gtk_style_context_add_class(gtk_widget_get_style_context(l2), "sl-anim-sub");
    gtk_box_pack_start(GTK_BOX(v), l1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), l2, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), n, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), dot, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), v, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(b), h);
    g_free(name);
    g_free(what);
    GtkStyleContext *sc = gtk_widget_get_style_context(b);
    gtk_style_context_add_class(sc, "od-btn");
    gtk_style_context_add_class(sc, "sl-anim-row");
    gtk_widget_set_can_focus(b, FALSE);
    g_object_set_data(G_OBJECT(b), "sl-id", GINT_TO_POINTER(e->tn->id));
    g_object_set_data(G_OBJECT(b), "sl-shape", GINT_TO_POINTER(e->tgt.shape));
    g_signal_connect(b, "clicked", G_CALLBACK(on_row), sl);
    gtk_box_pack_start(GTK_BOX(u->list), b, FALSE, FALSE, 0);
    if (e->tn->id != u->open || !u->open || found) continue;
    found = TRUE;
    gtk_style_context_add_class(sc, "sl-anim-on");
    GtkWidget *set = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4), *ops = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    gtk_style_context_add_class(gtk_widget_get_style_context(set), "sl-anim-set");
    if (!e->trigger) {
      const char *starts[] = {_("По щелчку"), _("Вместе с предыдущим"), _("После предыдущего")};
      gtk_box_pack_start(GTK_BOX(set), od_dropdown_new(starts, 3, e->start == SL_START_WITH ? 1 : e->start == SL_START_AFTER ? 2 : 0, on_start, sl), FALSE, FALSE, 0);
    }
    if (e->dur > .002) gtk_box_pack_start(GTK_BOX(set), line(_("Длительность"), secs_new(sl, e->dur, .25, 60, fx_dur)), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(set), line(_("Задержка"), secs_new(sl, e->delay, 0, 60, fx_delay)), FALSE, FALSE, 0);
    GtkWidget *up = od_button_new("arrow-up", OD_ICON_EDIT), *down = od_button_new("arrow-down", OD_ICON_EDIT), *del = od_button_new("trash", OD_ICON_EDIT);
    const SlEffect *pr = i > 0 ? &g_array_index(a, SlEffect, i - 1) : NULL, *nx = i + 1 < a->len ? &g_array_index(a, SlEffect, i + 1) : NULL, *n2 = i + 2 < a->len ? &g_array_index(a, SlEffect, i + 2) : NULL;
    gtk_widget_set_sensitive(up, !e->trigger && pr);
    gtk_widget_set_sensitive(down, !e->trigger && nx && !nx->trigger);
    if (pr) g_object_set_data(G_OBJECT(up), "sl-to", GINT_TO_POINTER(pr->tn->id));
    g_object_set_data(G_OBJECT(down), "sl-to", GINT_TO_POINTER(n2 && !n2->trigger ? n2->tn->id : 0));
    g_signal_connect(up, "clicked", G_CALLBACK(on_move), sl);
    g_signal_connect(down, "clicked", G_CALLBACK(on_move), sl);
    g_signal_connect(del, "clicked", G_CALLBACK(on_remove), sl);
    gtk_box_pack_start(GTK_BOX(ops), up, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(ops), down, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(ops), del, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(set), ops, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(u->list), set, FALSE, FALSE, 0);
  }
  if (!found) u->open = 0;
  if (!a->len) {
    GtkWidget *l = gtk_label_new(_("Выберите объект на слайде и добавьте эффект"));
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 24);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), "sl-anim-sub");
    gtk_box_pack_start(GTK_BOX(u->list), l, FALSE, FALSE, 18);
  }
  g_array_unref(a);
  gtk_widget_show_all(u->list);
}

static gboolean fill_idle(gpointer d) {
  Sl *sl = d;
  if (sl->anim && sl->anim->pane) { g_object_steal_data(G_OBJECT(sl->anim->pane), "sl-fill"); sl_anim_sync(sl); }
  return G_SOURCE_REMOVE;
}

void sl_anim_changed(Sl *sl) {
  SlAnimUi *u = sl->anim;
  if (!u) return;
  if (u->scene && (!sl_cur_slide(sl) || u->scene->slide != sl_cur_slide(sl) || sl->presenting)) sl_anim_stop(sl);
  if (!u->pane) return;
  if (!sl->doc->editing) { sl_anim_pane(sl, FALSE); return; }
  gtk_widget_set_visible(u->pane, !sl->presenting);
  if (g_object_get_data(G_OBJECT(u->pane), "sl-fill")) return;
  g_object_set_data(G_OBJECT(u->pane), "sl-fill", GUINT_TO_POINTER(g_idle_add_full(G_PRIORITY_HIGH_IDLE, fill_idle, sl, NULL)));
}

static void add_menu(Sl *sl) {
  SlAnimUi *u = sl->anim;
  SlSlide *s = sl_cur_slide(sl);
  const SlShape *sh = s && sl->sel >= 0 && sl->sel < s->n_shapes && sl_sel_count(sl) == 1 ? s->shapes[sl->sel] : NULL;
  gtk_widget_set_sensitive(u->add, sh && sh->id > 0);
  GtkWidget *pop = g_object_get_data(G_OBJECT(u->add), "sl-pop"), *play = g_object_get_data(G_OBJECT(pop), "sl-play");
  gtk_widget_set_visible(play, sh && sh->media);
  gboolean paras = sh && sh->kind == SL_SHAPE_SP && sh->text && sh->text->n_paras > 1;
  gtk_widget_set_visible(u->paras, paras);
}

void sl_anim_sync(Sl *sl) {
  SlAnimUi *u = sl->anim;
  SlSlide *s = sl_cur_slide(sl);
  if (!u || !u->pane || !s) return;
  u->loading = TRUE;
  int n, at = -1;
  const SlTransChoice *c = sl_trans_choices(&n);
  for (int i = 0; i < n; i++) if (c[i].type == s->trans.type) at = i;
  od_dropdown_set_active(u->type, at);
  if (at < 0) od_dropdown_set_text(u->type, _("Другой переход"));
  gboolean on = s->trans.type != SL_TR_NONE && s->trans.type != SL_TR_CUT;
  gtk_widget_set_visible(u->type_box, on);
  gtk_widget_set_visible(u->dirs, at >= 0 && c[at].dirs);
  secs_set(u->secs, s->trans.ms / 1000.0);
  GList *l = gtk_container_get_children(GTK_CONTAINER(u->dirs));
  int dir = s->trans.dx < 0 ? 0 : s->trans.dx > 0 ? 1 : s->trans.dy < 0 ? 2 : 3;
  for (GList *i = l; i; i = i->next) gtk_toggle_button_set_active(i->data, data_of(i->data, "sl-dir") == dir);
  g_list_free(l);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u->timed), s->trans.advance > 0);
  gtk_widget_set_visible(u->after, s->trans.advance > 0);
  if (s->trans.advance) secs_set(u->after, (s->trans.advance - 1) / 1000.0);
  add_menu(sl);
  fill_list(sl);
  u->loading = FALSE;
}

static void on_close(GtkWidget *b, Sl *sl) { sl_anim_pane(sl, FALSE); }

static GtkWidget *add_button(Sl *sl) {
  GtkWidget *pop, *b = od_menu_button_new("plus", _("Добавить"), &pop);
  static const char *const heads[] = {"", N_("Вход"), N_("Выделение"), N_("Выход")};
  SlEffectClass was = SL_CLS_NONE;
  for (int i = 0; i < SL_NEW_LAST; i++) {
    SlEffectClass cls;
    const char *name;
    sl_new_effect_info(i, &cls, &name);
    if (cls != was && cls <= SL_CLS_EXIT) {
      GtkWidget *l = caption(_(heads[cls]));
      gtk_widget_set_margin_start(l, 12);
      gtk_widget_set_margin_top(l, 6);
      gtk_widget_show(l);
      gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), l, FALSE, FALSE, 2);
    }
    was = cls;
    GtkWidget *row = od_menu_row_new(cls == SL_CLS_MEDIA ? "player-play" : NULL, _(name), NULL);
    g_object_set_data(G_OBJECT(row), "sl-fx", GINT_TO_POINTER(i));
    od_popover_add_row(pop, row, G_CALLBACK(on_add), sl);
    if (i == SL_NEW_PLAY) { g_object_set_data(G_OBJECT(pop), "sl-play", row); gtk_widget_set_no_show_all(row, TRUE); }
  }
  g_object_set_data(G_OBJECT(b), "sl-pop", pop);
  return b;
}

void sl_anim_pane(Sl *sl, gboolean on) {
  SlAnimUi *u = state(sl);
  if (on == (u->pane != NULL)) return;
  if (!on) {
    sl_anim_stop(sl);
    guint id = GPOINTER_TO_UINT(g_object_steal_data(G_OBJECT(u->pane), "sl-fill"));
    if (id) g_source_remove(id);
    GtkWidget *p = u->pane;
    u->pane = u->play = NULL;
    gtk_widget_destroy(p);
    gtk_widget_grab_focus(sl->canvas);
    return;
  }
  od_css_add(".sl-anim { background: #0a0a0a; border-left: 1px solid #262626; }"
             ".sl-anim-cap { color: #8a8a8a; font-size: 12px; font-weight: 600; }"
             ".sl-anim-title { font-size: 14px; font-weight: 600; }"
             ".sl-anim-sub { color: #8a8a8a; font-size: 12px; }"
             ".sl-anim-num { color: #8a8a8a; font-size: 12px; }"
             "button.sl-anim-row { padding: 6px 8px; border-radius: 8px; }"
             "button.sl-anim-row.sl-anim-on { background: #1c1c1c; }"
             ".sl-anim-set { background: #121212; border-radius: 8px; padding: 8px; margin: 2px 0 6px 0; }");
  u->pane = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(u->pane), "sl-anim");
  GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2), *l = gtk_label_new(_("Анимация")), *x = od_button_new("x", OD_ICON_SMALL);
  gtk_style_context_add_class(gtk_widget_get_style_context(l), "sl-anim-title");
  u->play = od_button_new("player-play", OD_ICON_EDIT);
  g_signal_connect(u->play, "clicked", G_CALLBACK(on_play), sl);
  g_signal_connect(x, "clicked", G_CALLBACK(on_close), sl);
  gtk_box_pack_start(GTK_BOX(head), l, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(head), x, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(head), u->play, FALSE, FALSE, 0);
  g_object_set(head, "margin-start", 14, "margin-end", 6, "margin-top", 6, "margin-bottom", 4, NULL);
  gtk_box_pack_start(GTK_BOX(u->pane), head, FALSE, FALSE, 0);

  GtkWidget *body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  g_object_set(body, "margin-start", 14, "margin-end", 12, "margin-top", 8, "margin-bottom", 14, NULL);
  gtk_box_pack_start(GTK_BOX(body), caption(_("Переход к слайду")), FALSE, FALSE, 2);
  int n;
  const SlTransChoice *c = sl_trans_choices(&n);
  const char **names = g_new(const char *, n);
  for (int i = 0; i < n; i++) names[i] = _(c[i].name);
  u->type = od_dropdown_new(names, n, 0, on_type, sl);
  g_free(names);
  gtk_box_pack_start(GTK_BOX(body), u->type, FALSE, FALSE, 0);
  u->type_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  u->dirs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  static const char *const arrows[] = {"arrow-left", "arrow-right", "arrow-up", "arrow-down"};
  for (int i = 0; i < 4; i++) {
    GtkWidget *b = od_toggle_new(arrows[i], OD_ICON_EDIT);
    g_object_set_data(G_OBJECT(b), "sl-dir", GINT_TO_POINTER(i));
    g_signal_connect(b, "clicked", G_CALLBACK(on_dir), sl);
    gtk_box_pack_start(GTK_BOX(u->dirs), b, FALSE, FALSE, 0);
  }
  gtk_box_pack_start(GTK_BOX(u->type_box), u->dirs, FALSE, FALSE, 0);
  u->secs = secs_new(sl, .7, .25, 20, tr_dur);
  gtk_box_pack_start(GTK_BOX(u->type_box), line(_("Длительность"), u->secs), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(body), u->type_box, FALSE, FALSE, 0);
  u->timed = od_toggle_new_with_label("clock", _("Дальше сам через"));
  u->after = secs_new(sl, 5, 0, 3600, tr_after);
  g_signal_connect(u->timed, "toggled", G_CALLBACK(on_timed), sl);
  GtkWidget *tb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_box_pack_start(GTK_BOX(tb), u->timed, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(tb), u->after, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(body), tb, FALSE, FALSE, 0);
  GtkWidget *all = od_button_new_with_label("checks", _("Ко всем слайдам"));
  gtk_widget_set_halign(all, GTK_ALIGN_START);
  g_signal_connect(all, "clicked", G_CALLBACK(on_all), sl);
  gtk_box_pack_start(GTK_BOX(body), all, FALSE, FALSE, 0);

  GtkWidget *cap = caption(_("Эффекты"));
  gtk_widget_set_margin_top(cap, 12);
  gtk_box_pack_start(GTK_BOX(body), cap, FALSE, FALSE, 2);
  GtkWidget *ab = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  u->add = add_button(sl);
  u->paras = od_toggle_new_with_label("list", _("По абзацам"));
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(u->paras), u->by_para);
  g_signal_connect(u->paras, "toggled", G_CALLBACK(on_paras), sl);
  gtk_box_pack_start(GTK_BOX(ab), u->add, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(ab), u->paras, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(body), ab, FALSE, FALSE, 0);
  u->list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_pack_start(GTK_BOX(body), u->list, FALSE, FALSE, 0);

  u->scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_style_context_add_class(gtk_widget_get_style_context(u->scroll), "od-scroll");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(u->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(u->scroll), body);
  gtk_box_pack_start(GTK_BOX(u->pane), u->scroll, TRUE, TRUE, 0);
  gtk_widget_set_size_request(u->pane, 272, -1);
  gtk_widget_show_all(u->pane);
  gtk_box_pack_end(GTK_BOX(sl->root), u->pane, FALSE, FALSE, 0);
  sl_anim_sync(sl);
}

gboolean sl_anim_open(Sl *sl) { return sl->anim && sl->anim->pane; }

static const struct { const char *ext; gboolean video; } kinds[] = {
  {"mp4", 1}, {"m4v", 1}, {"mov", 1}, {"webm", 1}, {"mkv", 1}, {"wmv", 1}, {"avi", 1}, {"mpg", 1}, {"mpeg", 1},
  {"mp3", 0}, {"m4a", 0}, {"aac", 0}, {"wav", 0}, {"ogg", 0}, {"oga", 0}, {"opus", 0}, {"flac", 0}, {"wma", 0},
};

static cairo_status_t to_bytes(void *d, const unsigned char *p, unsigned int n) { g_byte_array_append(d, p, n); return CAIRO_STATUS_SUCCESS; }

static GBytes *png_of(cairo_surface_t *s) {
  GByteArray *a = g_byte_array_new();
  cairo_surface_write_to_png_stream(s, to_bytes, a);
  return g_byte_array_free_to_bytes(a);
}

static cairo_surface_t *speaker(void) {
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 256, 256);
  cairo_t *cr = cairo_create(s);
  cairo_arc(cr, 128, 128, 124, 0, 2 * G_PI);
  cairo_set_source_rgb(cr, .08, .08, .08);
  cairo_fill(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_set_line_width(cr, 13);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_move_to(cr, 66, 108); cairo_line_to(cr, 88, 108); cairo_line_to(cr, 122, 78); cairo_line_to(cr, 122, 178); cairo_line_to(cr, 88, 148); cairo_line_to(cr, 66, 148);
  cairo_close_path(cr);
  cairo_stroke_preserve(cr);
  cairo_fill(cr);
  cairo_arc(cr, 128, 128, 34, -.8, .8);
  cairo_stroke(cr);
  cairo_arc(cr, 128, 128, 62, -.8, .8);
  cairo_stroke(cr);
  cairo_destroy(cr);
  return s;
}

static char *new_part(Sl *sl, const char *ext) {
  char *part = NULL;
  do { g_free(part); part = g_strdup_printf("ppt/media/od%08x.%s", g_random_int(), ext); } while (sl_pres_media(sl->pres, part));
  return part;
}

static gboolean probe_done(gpointer d) {
  Sl *sl = d;
  SlAnimUi *u = sl->anim;
  SlPlayer *p = u->probe;
  if (!p) return G_SOURCE_REMOVE;
  u->probe = NULL;
  if (p->problem || p->state == SL_PL_ERROR) od_toast(sl->root, p->problem ? p->problem : _("Этот файл нельзя воспроизвести."));
  else if (sl->doc->editing) {
    SlMedia *m = p->media;
    m->video = p->w > 0 && p->frame;
    cairo_surface_t *s = m->video ? cairo_surface_reference(p->frame) : speaker();
    GBytes *png = png_of(s);
    cairo_surface_destroy(s);
    SlShape *sh = sl_shape_new(SL_SHAPE_PIC);
    sh->image = new_part(sl, "png");
    sl_pres_add_media(sl->pres, sh->image, png);
    g_bytes_unref(png);
    if (!m->part) m->part = new_part(sl, u->probe_ext);
    sh->media = sl_media_ref(m);
    sh->prst = g_strdup("rect");
    sh->name = g_strdup(u->probe_name);
    double W = sl->pres->width, H = sl->pres->height, k = m->video ? MIN(MIN(W * .6 / p->w, H * .6 / p->h), 1) : 0;
    sh->w = m->video ? p->w * k : MIN(W, H) * .12;
    sh->h = m->video ? p->h * k : sh->w;
    sh->x = (W - sh->w) / 2;
    sh->y = (H - sh->h) / 2;
    sh->dirty = SL_DIRTY_XFRM;
    sl_editor_insert(sl, sh, 0);
    SlSlide *c = sl_cur_slide(sl);
    SlTiming *t = sl_te_media(c->timing, sh);
    if (t) { sl_timing_unref(c->timing); c->timing = t; c->timing_dirty = TRUE; }
    sl_slide_touch(c);
    sl_editor_end(sl);
  }
  sl_player_free(p);
  g_clear_pointer(&u->probe_name, g_free);
  g_clear_pointer(&u->probe_ext, g_free);
  return G_SOURCE_REMOVE;
}

static void probe_event(SlPlayer *p, SlPlayerEvent ev, gpointer d) {
  if (ev == SL_PLE_FRAME || ev == SL_PLE_ERROR || ev == SL_PLE_END || (ev == SL_PLE_INFO && !p->w)) {
    p->fn = NULL;
    g_idle_add(probe_done, d);
  }
}

gboolean sl_media_insert(Sl *sl, const char *path) {
  SlAnimUi *u = state(sl);
  char *ext = od_ext(path);
  gboolean known = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(kinds); i++) known |= !strcmp(ext, kinds[i].ext);
  if (!known || u->probe) { g_free(ext); return FALSE; }
  GError *err = NULL;
  SlMedia *m = sl_media_from_file(path, &err);
  if (!m) {
    od_toast(sl->root, err->message);
    g_error_free(err);
    g_free(ext);
    return TRUE;
  }
  u->probe_ext = ext;
  u->probe_name = g_path_get_basename(path);
  u->probe = sl_player_new(NULL, NULL, m, 1920, 1080, probe_event, sl);
  sl_media_unref(m);
  sl_player_volume(u->probe, 0, TRUE);
  sl_player_play(u->probe, TRUE);
  return TRUE;
}

void sl_media_pick(Sl *sl) {
  sl_editor_commit_text(sl);
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Вставить видео или звук"), GTK_WINDOW(gtk_widget_get_toplevel(sl->root)), GTK_FILE_CHOOSER_ACTION_OPEN, _("Вставить"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Видео и звук"));
  for (guint i = 0; i < G_N_ELEMENTS(kinds); i++) {
    char *u = g_ascii_strup(kinds[i].ext, -1), *a = g_strdup_printf("*.%s", kinds[i].ext), *b = g_strdup_printf("*.%s", u);
    gtk_file_filter_add_pattern(f, a);
    gtk_file_filter_add_pattern(f, b);
    g_free(u);
    g_free(a);
    g_free(b);
  }
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) {
    char *file = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
    if (file && !sl_media_insert(sl, file)) od_toast(sl->root, _("Этот файл нельзя воспроизвести."));
    g_free(file);
  }
  g_object_unref(n);
}

void sl_anim_free(Sl *sl) {
  SlAnimUi *u = sl->anim;
  if (!u) return;
  sl_anim_stop(sl);
  if (u->pane) {
    guint id = GPOINTER_TO_UINT(g_object_steal_data(G_OBJECT(u->pane), "sl-fill"));
    if (id) g_source_remove(id);
  }
  if (u->probe) sl_player_free(u->probe);
  g_free(u->probe_name);
  g_free(u->probe_ext);
  g_free(u);
  sl->anim = NULL;
}

gboolean sl_anim_debug(Sl *sl, const char *cmd, const char *arg) {
  SlAnimUi *u = state(sl);
  GtkWidget *w = sl->root;
  if (!strcmp(cmd, "anim")) sl_anim_pane(sl, TRUE);
  else if (!strcmp(cmd, "fx")) { g_object_set_data(G_OBJECT(w), "sl-fx", GINT_TO_POINTER(atoi(arg))); on_add(w, sl); }
  else if (!strcmp(cmd, "fxpara")) u->by_para = atoi(arg);
  else if (!strcmp(cmd, "fxopen")) {
    GArray *a = sl_timing_effects(timing(sl));
    guint i = atoi(arg);
    if (i < a->len) u->open = g_array_index(a, SlEffect, i).tn->id;
    g_array_unref(a);
  } else if (!strcmp(cmd, "fxstart")) on_start(NULL, atoi(arg), sl);
  else if (!strcmp(cmd, "fxdur")) fx_dur(sl, g_ascii_strtod(arg, NULL));
  else if (!strcmp(cmd, "fxdel")) on_remove(NULL, sl);
  else if (!strcmp(cmd, "fxmove")) put_timing(sl, sl_te_move(timing(sl), u->open, atoi(arg)));
  else if (!strcmp(cmd, "trans")) on_type(NULL, atoi(arg), sl);
  else if (!strcmp(cmd, "transall")) on_all(NULL, sl);
  else if (!strcmp(cmd, "media")) sl_media_insert(sl, arg);
  else if (!strcmp(cmd, "preview")) preview(sl, TRUE);
  else return FALSE;
  return TRUE;
}
