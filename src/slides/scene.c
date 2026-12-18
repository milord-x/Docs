#include "scene.h"
#include "fx.h"
#include "render.h"
#include <math.h>
#include <string.h>

static void spot(SlScene *sc, int shape, const char *act, SlBox b, double rot) {
  if (!act || !*act || sc->spots->len > 2000) return;
  SlSpot s = {shape, act, b, rot};
  g_array_append_val(sc->spots, s);
}

static void text_spots(SlScene *sc, int shape, const SlShape *top, const SlText *t) {
  for (int p = 0; t && p < t->n_paras; p++) {
    int at = 0;
    for (int r = 0; r < t->paras[p].n_runs; r++) {
      const SlRun *run = &t->paras[p].runs[r];
      int len = run->kind == SL_RUN_BREAK ? 1 : run->text ? (int)strlen(run->text) : 0;
      if (run->link && len) {
        GArray *a = g_array_new(FALSE, FALSE, sizeof(SlRect));
        sl_text_rects(sc->pres, top, t, p, at, len, a);
        for (guint i = 0; i < a->len; i++) { SlRect *q = &g_array_index(a, SlRect, i); spot(sc, shape, run->link, (SlBox){q->x, q->y, q->w, q->h}, 0); }
        g_array_unref(a);
      }
      at += len;
    }
  }
}

static void shape_spots(SlScene *sc, int shape, const SlShape *top, const SlShape *s, SlBox b, double rot, int depth) {
  if (s->hidden || depth > 12) return;
  spot(sc, shape, s->action, b, rot + s->rot);
  for (int i = 0; i < s->n_children; i++) {
    const SlShape *c = s->children[i];
    double fx = s->ch_w > 0 ? b.w / s->ch_w : 1, fy = s->ch_h > 0 ? b.h / s->ch_h : 1;
    shape_spots(sc, shape, top, c, (SlBox){b.x + (c->x - s->ch_x) * fx, b.y + (c->y - s->ch_y) * fy, c->w * fx, c->h * fy}, rot + s->rot, depth + 1);
  }
  text_spots(sc, shape, top, s->text);
  for (int i = 0; s->table && i < s->table->rows * s->table->cols; i++) text_spots(sc, shape, top, s->table->cells[i].text);
}

static void layer_clear(gpointer p) {
  SlStageLayer *l = p;
  sl_sprite_clear(&l->sp);
  sl_sprite_clear(&l->big);
  sl_sprite_clear(&l->body);
  g_free(l->st);
  g_free(l->was);
  g_free(l->cut);
}

static SlStageLayer *add_layer(SlScene *sc, int shape, SlFrag *f) {
  SlStageLayer l = {.shape = shape, .frag = f, .touched = TRUE};
  int n = f ? f->pieces : 1;
  l.st = g_new0(SlAnimState, n);
  l.was = g_new0(SlAnimState, n);
  g_array_append_val(sc->layers, l);
  return &g_array_index(sc->layers, SlStageLayer, sc->layers->len - 1);
}

static void frag_boxes(SlScene *sc, SlFrag *f) {
  const SlShape *sh = sc->slide->shapes[f->shape];
  if (f->kind != 1 || !sh->text) return;
  GArray *a = g_array_new(FALSE, FALSE, sizeof(SlRect));
  double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  for (int p = f->p0; p <= f->p1 && p < sh->text->n_paras; p++) sl_text_rects(sc->pres, sh, sh->text, p, 0, 1 << 24, a);
  for (guint i = 0; i < a->len; i++) {
    SlRect *r = &g_array_index(a, SlRect, i);
    x0 = MIN(x0, r->x); y0 = MIN(y0, r->y); x1 = MAX(x1, r->x + r->w); y1 = MAX(y1, r->y + r->h);
  }
  g_array_unref(a);
  if (x1 > x0 && y1 > y0) { f->x = x0; f->y = y0; f->w = x1 - x0; f->h = y1 - y0; }
}

SlScene *sl_scene_new(SlPres *p, SlSlide *s, int num, int W, int H) {
  SlScene *sc = g_new0(SlScene, 1);
  sc->pres = p;
  sc->slide = sl_slide_ref(s);
  sc->num = num;
  sc->W = MAX(W, 1);
  sc->H = MAX(H, 1);
  sc->k = W / p->width;
  sc->tl = sl_timeline_new(p, s);
  if (p->show_still) { g_ptr_array_set_size(sc->tl->frags, 0); g_ptr_array_set_size(sc->tl->steps, 0); g_ptr_array_set_size(sc->tl->seqs, 0); }
  sc->layers = g_array_new(FALSE, TRUE, sizeof(SlStageLayer));
  g_array_set_clear_func(sc->layers, layer_clear);
  sc->spots = g_array_new(FALSE, FALSE, sizeof(SlSpot));
  guint f = 0;
  gboolean still = FALSE;
  for (int i = 0; i < s->n_shapes; i++) {
    const SlShape *sh = s->shapes[i];
    if (sh->hidden) continue;
    while (f < sc->tl->frags->len && ((SlFrag *)sc->tl->frags->pdata[f])->shape < i) f++;
    gboolean any = FALSE;
    for (; f < sc->tl->frags->len && ((SlFrag *)sc->tl->frags->pdata[f])->shape == i; f++) {
      SlFrag *q = sc->tl->frags->pdata[f];
      frag_boxes(sc, q);
      add_layer(sc, i, q);
      any = TRUE;
    }
    if (any) still = FALSE;
    else if (sh->media) { add_layer(sc, i, NULL); still = FALSE; }
    else if (!still && sc->layers->len) { add_layer(sc, -1, NULL)->cut = NULL; still = TRUE; }
    shape_spots(sc, i, sh, sh, (SlBox){sh->x, sh->y, sh->w, sh->h}, 0, 0);
  }
  for (int i = 0; s->layer && i < s->layer->n_shapes; i++) {
    const SlShape *sh = s->layer->shapes[i];
    shape_spots(sc, -1, sh, sh, (SlBox){sh->x, sh->y, sh->w, sh->h}, 0, 0);
  }
  return sc;
}

void sl_scene_free(SlScene *sc) {
  if (!sc) return;
  g_array_unref(sc->layers);
  g_array_unref(sc->spots);
  sl_timeline_free(sc->tl);
  if (sc->base) cairo_surface_destroy(sc->base);
  if (sc->stage) cairo_surface_destroy(sc->stage);
  sl_slide_unref(sc->slide);
  g_free(sc);
}

SlStageLayer *sl_scene_layer(SlScene *sc, int shape) {
  for (guint i = 0; i < sc->layers->len; i++) { SlStageLayer *l = &g_array_index(sc->layers, SlStageLayer, i); if (l->shape == shape) return l; }
  return NULL;
}

static int first_live(SlScene *sc) { return sc->layers->len ? g_array_index(sc->layers, SlStageLayer, 0).shape : sc->slide->n_shapes; }

static void paint_run(SlRun *r, const SlAnimState *st) {
  if (st->has_text) { float a = r->color.a; r->color = st->text; r->color.a = a; }
  if (st->has_bold) r->bold = st->bold;
  if (st->has_italic) r->italic = st->italic;
  if (st->has_underline) r->underline = st->underline;
  if (st->fsize != 1 && st->fsize > 0) r->size *= (float)CLAMP(st->fsize, .05, 20);
}

static void recolor(SlShape *s, const SlAnimState *st, int depth) {
  if (st->no_fill) sl_fill_clear(&s->fill);
  else if (st->has_fill && (s->fill.type != SL_FILL_NONE || s->kind == SL_SHAPE_SP)) { SlColor c = st->fill; if (s->fill.type == SL_FILL_SOLID) c.a = s->fill.color.a; sl_fill_solid(&s->fill, c); }
  if (st->no_line) sl_fill_clear(&s->line.fill);
  else if (st->has_line) { sl_fill_solid(&s->line.fill, st->line); if (s->line.width <= 0) s->line.width = .75f; }
  for (int p = 0; s->text && p < s->text->n_paras; p++) for (int r = 0; r < s->text->paras[p].n_runs; r++) paint_run(&s->text->paras[p].runs[r], st);
  for (int i = 0; i < s->n_children && depth < 12; i++) recolor(s->children[i], st, depth + 1);
}

static gboolean plain_look(const SlAnimState *s) { return !s->has_fill && !s->has_line && !s->has_text && !s->has_bold && !s->has_italic && !s->has_underline && !s->no_fill && !s->no_line && (s->fsize == 1 || s->fsize <= 0); }

static gboolean near_color(gboolean ha, SlColor a, gboolean hb, SlColor b) { return ha == hb && (!ha || fabsf(a.r - b.r) + fabsf(a.g - b.g) + fabsf(a.b - b.b) < .004f); }

static gboolean same_look(const SlAnimState *a, const SlAnimState *b) {
  return near_color(a->has_fill, a->fill, b->has_fill, b->fill) && near_color(a->has_line, a->line, b->has_line, b->line) && near_color(a->has_text, a->text, b->has_text, b->text) &&
         a->has_bold == b->has_bold && a->bold == b->bold && a->has_italic == b->has_italic && a->italic == b->italic && a->has_underline == b->has_underline && a->underline == b->underline &&
         a->no_fill == b->no_fill && a->no_line == b->no_line && fabs(a->fsize - b->fsize) < .004;
}

static void render_layer(SlScene *sc, SlStageLayer *l, SlSprite *sp, double k, const SlAnimState *look) {
  const SlShape *sh = sc->slide->shapes[l->shape];
  SlRenderOpts o = {.slide_number = sc->num};
  SlFrag *f = l->frag;
  gboolean plain = !look || plain_look(look);
  if ((!f || !f->kind) && plain) { sl_sprite_render(sp, sc->pres, sc->slide, sh, k, &o); return; }
  SlShape *c = sl_shape_copy(sh);
  if (!plain) recolor(c, look, 0);
  guint8 *skip = NULL;
  if (f && f->kind && c->text) {
    skip = g_malloc0(c->text->n_paras + 1);
    if (f->kind == 1) {
      memset(skip, 1, c->text->n_paras);
      for (int p = f->p0; p <= f->p1 && p < c->text->n_paras; p++) skip[p] = 0;
      sl_fill_clear(&c->fill);
      sl_fill_clear(&c->line.fill);
      c->shadow.on = FALSE;
      c->bg_fill = FALSE;
      c->glow = 0;
    } else
      for (guint i = 0; i < sc->tl->frags->len; i++) {
        const SlFrag *q = sc->tl->frags->pdata[i];
        if (q->shape == f->shape && q->kind == 1) for (int p = q->p0; p <= q->p1 && p < c->text->n_paras; p++) skip[p] = 1;
      }
    o.part_text = c->text;
    o.part_skip = skip;
  }
  sl_sprite_render(sp, sc->pres, sc->slide, c, k, &o);
  sl_shape_free(c);
  g_free(skip);
}

static void cut_pieces(SlScene *sc, SlStageLayer *l) {
  SlFrag *f = l->frag;
  const SlShape *sh = sc->slide->shapes[l->shape];
  if (!f || f->pieces < 2 || !sh->text) return;
  l->cut = g_new0(SlBox, f->pieces);
  int n = 0;
  GArray *a = g_array_new(FALSE, FALSE, sizeof(SlRect));
  int p1 = f->kind == 1 ? f->p1 : sh->text->n_paras - 1;
  for (int p = f->kind == 1 ? f->p0 : 0; p <= p1 && p < sh->text->n_paras; p++) {
    int at = 0, from = -1;
    for (int r = 0; r <= sh->text->paras[p].n_runs; r++) {
      gboolean stop = r == sh->text->paras[p].n_runs;
      const char *c = stop ? " " : sh->text->paras[p].runs[r].kind == SL_RUN_BREAK ? " " : sh->text->paras[p].runs[r].text;
      for (; c && *c; c = g_utf8_next_char(c)) {
        gboolean sp = g_unichar_isspace(g_utf8_get_char(c));
        int len = (int)(g_utf8_next_char(c) - c), e = -1;
        if (f->iter == 2) { if (!sp) { from = at; e = at + len; } }
        else if (!sp && from < 0) from = at;
        else if (sp && from >= 0) e = at;
        if (e >= 0 && n < f->pieces) {
          g_array_set_size(a, 0);
          sl_text_rects(sc->pres, sh, sh->text, p, from, e - from, a);
          double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
          for (guint i = 0; i < a->len; i++) { SlRect *q = &g_array_index(a, SlRect, i); x0 = MIN(x0, q->x); y0 = MIN(y0, q->y); x1 = MAX(x1, q->x + q->w); y1 = MAX(y1, q->y + q->h); }
          const SlPara *pa = &sh->text->paras[p];
          if (!at && pa->bullet != SL_BULLET_NONE && pa->indent < 0) x0 += pa->indent;
          if (x1 > x0) l->cut[n] = (SlBox){x0 * sc->k, y0 * sc->k, (x1 - x0) * sc->k, (y1 - y0) * sc->k};
          n++;
          from = -1;
        }
        at += len;
      }
    }
  }
  g_array_unref(a);
  if (f->kind) return;
  SlShape *c = sl_shape_copy(sh);
  g_clear_pointer(&c->text, sl_text_free);
  SlRenderOpts o = {.slide_number = sc->num};
  sl_sprite_render(&l->body, sc->pres, sc->slide, c, sc->k, &o);
  sl_shape_free(c);
}

gboolean sl_scene_build(SlScene *sc) {
  if (!sc->base) {
    SlSlide part = *sc->slide;
    part.n_shapes = MAX(first_live(sc), 0);
    SlRenderOpts o = {.slide_number = sc->num};
    sc->base = cairo_image_surface_create(CAIRO_FORMAT_RGB24, sc->W, sc->H);
    cairo_t *cr = cairo_create(sc->base);
    sl_render_slide(cr, sc->pres, &part, sc->k, &o);
    cairo_destroy(cr);
    return TRUE;
  }
  if (sc->built >= (int)sc->layers->len) return FALSE;
  SlStageLayer *l = &g_array_index(sc->layers, SlStageLayer, sc->built);
  if (l->shape >= 0) {
    render_layer(sc, l, &l->sp, sc->k, NULL);
    l->drawn = (SlAnimState){.fsize = 1};
    cut_pieces(sc, l);
  } else {
    int a = g_array_index(sc->layers, SlStageLayer, sc->built - 1).shape + 1, b = sc->built + 1 < (int)sc->layers->len ? g_array_index(sc->layers, SlStageLayer, sc->built + 1).shape : sc->slide->n_shapes;
    SlShape group = {.kind = SL_SHAPE_GROUP, .x = 0, .y = 0, .w = sc->pres->width, .h = sc->pres->height, .ch_w = sc->pres->width, .ch_h = sc->pres->height, .image_alpha = 1,
                     .children = sc->slide->shapes + a, .n_children = b - a};
    for (int i = 0; i < 8; i++) group.adj[i] = NAN;
    SlRenderOpts o = {.slide_number = sc->num};
    sl_sprite_render(&l->sp, sc->pres, sc->slide, &group, sc->k, &o);
  }
  sc->built++;
  return sc->built < (int)sc->layers->len;
}

static const SlAnimState REST = {.sx = 1, .sy = 1, .alpha = 1, .fsize = 1, .visible = TRUE};

static gboolean matrix_of(SlScene *sc, const SlStageLayer *l, int i, cairo_matrix_t *m) {
  const SlAnimState *s = &l->st[i];
  cairo_matrix_init_identity(m);
  if (!l->frag) return TRUE;
  const SlFrag *f = l->frag;
  double k = sc->k, cx = (f->x + f->w / 2) * k, cy = (f->y + f->h / 2) * k, dx = s->x * sc->W - cx, dy = s->y * sc->pres->height * k - cy;
  double sx = s->sx * (f->w > .01 ? s->w * sc->pres->width / f->w : 1), sy = s->sy * (f->h > .01 ? s->h * sc->pres->height / f->h : 1);
  if (!isfinite(dx) || !isfinite(dy) || !isfinite(sx) || !isfinite(sy) || !isfinite(s->rot)) return FALSE;
  if (l->cut) { const SlBox *c = &l->cut[i]; cx = c->x + c->w / 2; cy = c->y + c->h / 2; }
  gboolean moved = fabs(dx) > 1e-3 || fabs(dy) > 1e-3;
  if (fabs(sx - 1) < 1e-5 && fabs(sy - 1) < 1e-5 && fabs(fmod(s->rot, 360)) < 1e-4 && s->skew == 0) {
    if (moved) cairo_matrix_init_translate(m, fabs(dx - round(dx)) < .02 ? round(dx) : dx, fabs(dy - round(dy)) < .02 ? round(dy) : dy);
    return TRUE;
  }
  if (fabs(sx) < 1e-3 || fabs(sy) < 1e-3) return FALSE;
  sx = CLAMP(sx, -50, 50);
  sy = CLAMP(sy, -50, 50);
  cairo_matrix_init_translate(m, cx + dx, cy + dy);
  cairo_matrix_rotate(m, fmod(s->rot, 360) * G_PI / 180);
  double r = sc->slide->shapes[l->shape]->rot * G_PI / 180;
  if (l->cut || f->kind) r = 0;
  if (r) cairo_matrix_rotate(m, r);
  if (s->skew != 0) { cairo_matrix_t q = {1, 0, tan(CLAMP(s->skew, -80, 80) * G_PI / 180), 1, 0, 0}; cairo_matrix_multiply(m, &q, m); }
  cairo_matrix_scale(m, sx, sy);
  if (r) cairo_matrix_rotate(m, -r);
  cairo_matrix_translate(m, -cx, -cy);
  return TRUE;
}

static void grow(cairo_rectangle_int_t *a, const cairo_rectangle_int_t *b) {
  if (b->width <= 0 || b->height <= 0) return;
  if (a->width <= 0 || a->height <= 0) { *a = *b; return; }
  int x1 = MAX(a->x + a->width, b->x + b->width), y1 = MAX(a->y + a->height, b->y + b->height);
  a->x = MIN(a->x, b->x);
  a->y = MIN(a->y, b->y);
  a->width = x1 - a->x;
  a->height = y1 - a->y;
}

static SlBox source_box(SlScene *sc, const SlStageLayer *l, int i) {
  if (l->cut) { SlBox b = l->cut[i]; return (SlBox){b.x - 1, b.y - 1, b.w + 2, b.h + 2}; }
  SlBox b = {l->sp.x, l->sp.y, l->sp.s ? l->sp.w : 0, l->sp.s ? l->sp.h : 0};
  if (l->player && l->shape >= 0) {
    const SlShape *s = sc->slide->shapes[l->shape];
    double a = s->rot * G_PI / 180, w = (fabs(s->w * cos(a)) + fabs(s->h * sin(a))) * sc->k + 2, h = (fabs(s->w * sin(a)) + fabs(s->h * cos(a))) * sc->k + 2, cx = (s->x + s->w / 2) * sc->k, cy = (s->y + s->h / 2) * sc->k;
    double x0 = MIN(b.w ? b.x : 1e9, cx - w / 2), y0 = MIN(b.h ? b.y : 1e9, cy - h / 2), x1 = MAX(b.x + b.w, cx + w / 2), y1 = MAX(b.y + b.h, cy + h / 2);
    b = (SlBox){x0, y0, x1 - x0, y1 - y0};
  }
  return b;
}

static cairo_rectangle_int_t layer_area(SlScene *sc, const SlStageLayer *l) {
  cairo_rectangle_int_t r = {0};
  int n = l->frag ? l->frag->pieces : 1;
  if (l->off) return r;
  for (int i = 0; i < n; i++) {
    cairo_matrix_t m;
    if (!l->st[i].visible || l->st[i].alpha <= 0 || !matrix_of(sc, l, i, &m)) continue;
    SlBox b = source_box(sc, l, i);
    if (b.w <= 0 || b.h <= 0) continue;
    double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
    for (int c = 0; c < 4; c++) {
      double x = b.x + (c & 1 ? b.w : 0), y = b.y + (c & 2 ? b.h : 0);
      cairo_matrix_transform_point(&m, &x, &y);
      x0 = MIN(x0, x); y0 = MIN(y0, y); x1 = MAX(x1, x); y1 = MAX(y1, y);
    }
    x0 = MAX(x0 - 1, 0); y0 = MAX(y0 - 1, 0); x1 = MIN(x1 + 1, sc->W); y1 = MIN(y1 + 1, sc->H);
    if (x1 <= x0 || y1 <= y0) continue;
    cairo_rectangle_int_t q = {(int)floor(x0), (int)floor(y0), (int)ceil(x1) - (int)floor(x0), (int)ceil(y1) - (int)floor(y0)};
    grow(&r, &q);
  }
  return r;
}

static void paint_content(SlScene *sc, cairo_t *cr, const SlStageLayer *l, const SlSprite *sp, double alpha) {
  if (l->player && l->player->frame) {
    if (alpha < 1) cairo_push_group(cr);
    sl_film_paint(cr, l->player->frame, sc->slide->shapes[l->shape], sc->k);
    if (alpha < 1) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, alpha); }
  } else sl_sprite_paint(cr, sp, sc->k, alpha);
}

static void paint_piece(SlScene *sc, cairo_t *cr, SlStageLayer *l, int i) {
  const SlAnimState *s = &l->st[i];
  cairo_matrix_t m;
  if (!s->visible || s->alpha <= 0 || !matrix_of(sc, l, i, &m)) return;
  cairo_save(cr);
  cairo_transform(cr, &m);
  double zoom = MAX(hypot(m.xx, m.yx), hypot(m.xy, m.yy));
  const SlSprite *sp = &l->sp;
  if (zoom > 1.15 && l->shape >= 0) {
    double want = MIN(ceil(zoom * 2) / 2, 4) * sc->k, side = MAX(l->sp.w, l->sp.h) / sc->k;
    if (side * want > 5000) want = 5000 / side;
    if (want > sc->k * 1.1 && (!l->big.s || l->big.k < want * .99)) render_layer(sc, l, &l->big, want, &l->drawn);
    if (l->big.s) sp = &l->big;
  }
  if (l->cut) {
    const SlBox *c = &l->cut[i];
    cairo_rectangle(cr, c->x, c->y, c->w, c->h);
    cairo_clip(cr);
  }
  if (!s->fx.kind) paint_content(sc, cr, l, sp, s->alpha);
  else {
    SlBox b = source_box(sc, l, i);
    double sx, sy, sx2 = 0, sy2 = 0;
    cairo_pattern_t *a = sl_fx_clip(cr, &s->fx, s->fx_out, b.x, b.y, b.w, b.h, CLAMP(s->fx_t, 0, 1), &sx, &sy), *a2 = NULL;
    if (s->fx2.kind) a2 = sl_fx_clip(cr, &s->fx2, s->fx2_out, b.x, b.y, b.w, b.h, CLAMP(s->fx2_t, 0, 1), &sx2, &sy2);
    if (a || a2) {
      if (a2) cairo_push_group(cr);
      cairo_push_group(cr);
      cairo_translate(cr, sx + sx2, sy + sy2);
      paint_content(sc, cr, l, sp, s->alpha);
      cairo_pop_group_to_source(cr);
      cairo_mask(cr, a ? a : a2);
      if (a2) {
        cairo_pop_group_to_source(cr);
        if (a) cairo_mask(cr, a2); else cairo_paint(cr);
      }
    } else {
      cairo_translate(cr, sx + sx2, sy + sy2);
      paint_content(sc, cr, l, sp, s->alpha);
    }
    if (a) cairo_pattern_destroy(a);
    if (a2) cairo_pattern_destroy(a2);
  }
  cairo_restore(cr);
}

gboolean sl_scene_update(SlScene *sc, const SlRun2 *runs, int n, double now, cairo_rectangle_int_t *dirty) {
  while (sl_scene_build(sc)) {}
  cairo_rectangle_int_t d = {0};
  SlRunning *r = g_new(SlRunning, n + 1);
  for (int i = 0; i < n; i++) {
    r[i] = (SlRunning){runs[i].step, MAX(now - runs[i].began, 0), INFINITY};
    for (int j = i + 1; j < n; j++) if (runs[j].seq == runs[i].seq) { r[i].next = MAX(runs[j].began - runs[i].began, 0); break; }
  }
  if (!sc->stage) {
    sc->stage = cairo_image_surface_create(CAIRO_FORMAT_RGB24, sc->W, sc->H);
    d = (cairo_rectangle_int_t){0, 0, sc->W, sc->H};
  }
  for (guint i = 0; i < sc->layers->len; i++) {
    SlStageLayer *l = &g_array_index(sc->layers, SlStageLayer, i);
    int pieces = l->frag ? l->frag->pieces : 1;
    for (int k = 0; k < pieces; k++) {
      if (l->frag) sl_frag_state(sc->tl, l->frag, k, r, n, &l->st[k]);
      else l->st[k] = REST;
    }
    if (l->touched || memcmp(l->st, l->was, pieces * sizeof *l->st)) {
      if (l->frag && !same_look(&l->st[0], &l->drawn)) {
        SlAnimState look = l->st[0];
        sl_sprite_clear(&l->big);
        render_layer(sc, l, &l->sp, sc->k, &look);
        l->drawn = look;
      }
      cairo_rectangle_int_t now_at = layer_area(sc, l);
      grow(&d, &l->area);
      grow(&d, &now_at);
      l->area = now_at;
      l->touched = FALSE;
      memcpy(l->was, l->st, pieces * sizeof *l->st);
    }
  }
  g_free(r);
  if (d.width <= 0 || d.height <= 0) return FALSE;
  cairo_t *cr = cairo_create(sc->stage);
  cairo_rectangle(cr, d.x, d.y, d.width, d.height);
  cairo_clip(cr);
  cairo_set_source_surface(cr, sc->base, 0, 0);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_paint(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
  for (guint i = 0; i < sc->layers->len; i++) {
    SlStageLayer *l = &g_array_index(sc->layers, SlStageLayer, i);
    if (l->off || l->area.x >= d.x + d.width || l->area.y >= d.y + d.height || l->area.x + l->area.width <= d.x || l->area.y + l->area.height <= d.y) continue;
    int pieces = l->frag ? l->frag->pieces : 1;
    if (l->cut) {
      gboolean same = TRUE;
      for (int k = 1; k < pieces && same; k++) same = !memcmp(&l->st[k], &l->st[0], sizeof *l->st);
      cairo_matrix_t m;
      if (same && !l->st[0].fx.kind && matrix_of(sc, l, 0, &m) && m.xx == 1 && m.yy == 1 && m.xy == 0) {
        if (!l->st[0].visible) continue;
        cairo_save(cr);
        cairo_transform(cr, &m);
        sl_sprite_paint(cr, &l->sp, sc->k, l->st[0].alpha);
        cairo_restore(cr);
        continue;
      }
    }
    if (l->body.s) {
      SlStageLayer b = *l;
      b.sp = l->body;
      b.big = (SlSprite){0};
      b.cut = NULL;
      paint_piece(sc, cr, &b, 0);
      sl_sprite_clear(&b.big);
    }
    for (int k = 0; k < pieces; k++) paint_piece(sc, cr, l, k);
  }
  cairo_destroy(cr);
  *dirty = d;
  return TRUE;
}

gboolean sl_scene_visible(SlScene *sc, int shape) {
  if (shape < 0) return TRUE;
  gboolean any = FALSE;
  for (guint i = 0; i < sc->layers->len; i++) {
    SlStageLayer *l = &g_array_index(sc->layers, SlStageLayer, i);
    if (l->shape != shape) continue;
    any = TRUE;
    if (!l->off && l->was[0].visible && l->was[0].alpha > 0) return TRUE;
  }
  return !any;
}

void sl_scene_box(SlScene *sc, int shape, SlBox *px) {
  const SlShape *s = sc->slide->shapes[shape];
  *px = (SlBox){s->x * sc->k, s->y * sc->k, s->w * sc->k, s->h * sc->k};
  SlStageLayer *l = sl_scene_layer(sc, shape);
  cairo_matrix_t m;
  if (l && l->frag && !l->frag->kind && !l->cut && matrix_of(sc, l, 0, &m)) {
    double cx = px->x + px->w / 2, cy = px->y + px->h / 2, sx = hypot(m.xx, m.yx), sy = hypot(m.xy, m.yy);
    cairo_matrix_transform_point(&m, &cx, &cy);
    *px = (SlBox){cx - px->w * sx / 2, cy - px->h * sy / 2, px->w * sx, px->h * sy};
  }
}

gboolean sl_scene_hit(SlScene *sc, int shape, double x, double y) {
  if (!sl_scene_visible(sc, shape)) return FALSE;
  SlBox b;
  sl_scene_box(sc, shape, &b);
  SlStageLayer *l = sl_scene_layer(sc, shape);
  double r = -(sc->slide->shapes[shape]->rot + (l && l->frag && !l->frag->kind ? l->was[0].rot : 0)) * G_PI / 180, dx = x - b.x - b.w / 2, dy = y - b.y - b.h / 2;
  double u = dx * cos(r) - dy * sin(r), v = dx * sin(r) + dy * cos(r), pad = 3;
  return fabs(u) <= b.w / 2 + pad && fabs(v) <= b.h / 2 + pad;
}
