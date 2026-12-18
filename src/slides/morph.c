#include "morph.h"
#include "sprite.h"
#include <math.h>
#include <string.h>

typedef enum { M_MOVE, M_SHAPE, M_CROSS, M_OUT, M_IN, M_STAY } Way;

typedef struct {
  Way way;
  const SlShape *a, *b;
  SlShape *body;
  SlSprite sa, sb;
  gboolean same_text;
} Pair;

struct SlMorph {
  SlPres *p;
  SlSlide *sa, *sb;
  int W, H;
  double k;
  cairo_surface_t *bg_a, *bg_b;
  gboolean same_bg;
  GArray *pairs;
};

static gboolean same_color(SlColor a, SlColor b) { return fabsf(a.r - b.r) + fabsf(a.g - b.g) + fabsf(a.b - b.b) + fabsf(a.a - b.a) < .01f; }

static gboolean same_fill(const SlFill *a, const SlFill *b) {
  if (a->type != b->type) return FALSE;
  if (a->type == SL_FILL_SOLID) return same_color(a->color, b->color);
  if (a->type == SL_FILL_GRAD) {
    if (a->n_stops != b->n_stops || a->angle != b->angle) return FALSE;
    for (int i = 0; i < a->n_stops; i++) if (!same_color(a->stops[i].c, b->stops[i].c)) return FALSE;
  }
  if (a->type == SL_FILL_IMAGE) return !g_strcmp0(a->image, b->image);
  return TRUE;
}

static gboolean same_text(const SlShape *a, const SlShape *b) {
  char *x = a->text ? sl_text_plain(a->text) : g_strdup(""), *y = b->text ? sl_text_plain(b->text) : g_strdup("");
  gboolean r = !strcmp(g_strstrip(x), g_strstrip(y));
  g_free(x);
  g_free(y);
  return r;
}

static const SlRun *first_run(const SlText *t) {
  for (int i = 0; t && i < t->n_paras; i++) if (t->paras[i].n_runs) return &t->paras[i].runs[0];
  return NULL;
}

static gboolean has_text(const SlShape *s) { return first_run(s->text) != NULL; }

static double score(const SlShape *a, const SlShape *b) {
  if (a->kind != b->kind || a->hidden || b->hidden) return 0;
  if (a->name && b->name && g_str_has_prefix(b->name, "!!") && !strcmp(a->name, b->name)) return 100;
  if ((a->name && g_str_has_prefix(a->name, "!!")) || (b->name && g_str_has_prefix(b->name, "!!"))) return 0;
  gboolean name = a->name && b->name && !strcmp(a->name, b->name), id = a->id && a->id == b->id;
  if (a->kind == SL_SHAPE_PIC) return !g_strcmp0(a->image, b->image) ? 50 + name * 4 + id * 4 : 0;
  gboolean prst = !g_strcmp0(a->prst, b->prst) && !a->geom == !b->geom && !a->geom_src == !b->geom_src, txt = same_text(a, b) && has_text(a);
  if (txt) return 40 + name * 4 + id * 4 + prst;
  if (has_text(a) && has_text(b)) return name && id && a->ph == SL_PH_NONE && b->ph == SL_PH_NONE ? 10 : 0;
  if (name && id) return 30 + prst;
  if (name || id) return prst ? 20 : 0;
  return 0;
}

static gboolean same_size(const SlShape *a, const SlShape *b) { return fabs(a->w - b->w) < .5 && fabs(a->h - b->h) < .5; }

static gboolean plain_body(const SlShape *s) {
  return s->kind == SL_SHAPE_SP && !s->table && !s->chart && !s->geom && !s->bg_fill && s->fill.type != SL_FILL_IMAGE && s->fill.type != SL_FILL_GRAD;
}

static gboolean same_adj(const SlShape *a, const SlShape *b) {
  for (int i = 0; i < 8; i++) if (isnan(a->adj[i]) != isnan(b->adj[i]) || (!isnan(a->adj[i]) && a->adj[i] != b->adj[i])) return FALSE;
  return TRUE;
}

static gboolean same_look(const SlShape *a, const SlShape *b) {
  if (a->kind == SL_SHAPE_PIC) return a->crop_l == b->crop_l && a->crop_r == b->crop_r && a->crop_t == b->crop_t && a->crop_b == b->crop_b && a->flip_h == b->flip_h && a->flip_v == b->flip_v;
  if (a->kind != SL_SHAPE_SP || a->flip_h != b->flip_h || a->flip_v != b->flip_v || !same_fill(&a->fill, &b->fill) || !same_fill(&a->line.fill, &b->line.fill) || a->line.width != b->line.width) return FALSE;
  if (!same_text(a, b) || !same_adj(a, b) || g_strcmp0(a->prst, b->prst) || g_strcmp0(a->geom_src, b->geom_src)) return FALSE;
  const SlRun *x = first_run(a->text), *y = first_run(b->text);
  if (x && y && (x->size * (a->text->font_scale > 0 ? a->text->font_scale : 1) != y->size * (b->text->font_scale > 0 ? b->text->font_scale : 1) || !same_color(x->color, y->color))) return FALSE;
  return same_size(a, b);
}

static cairo_surface_t *backdrop(SlPres *p, SlSlide *s, int num, int W, int H, double k) {
  SlSlide bare = *s;
  bare.n_shapes = 0;
  cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
  cairo_t *cr = cairo_create(o);
  SlRenderOpts op = {.slide_number = num};
  sl_render_slide(cr, p, &bare, k, &op);
  cairo_destroy(cr);
  return o;
}

static gboolean equal_pictures(cairo_surface_t *a, cairo_surface_t *b) {
  cairo_surface_flush(a);
  cairo_surface_flush(b);
  const guint32 *x = (const guint32 *)cairo_image_surface_get_data(a), *y = (const guint32 *)cairo_image_surface_get_data(b);
  int w = cairo_image_surface_get_width(a), h = cairo_image_surface_get_height(a), st = cairo_image_surface_get_stride(a) / 4;
  for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if ((x[(gsize)j * st + i] ^ y[(gsize)j * st + i]) & 0xffffff) return FALSE;
  return TRUE;
}

static void text_sprite(SlSprite *sp, SlMorph *m, SlSlide *s, const SlShape *sh, double k, const SlRenderOpts *o) {
  if (!has_text(sh)) return;
  SlShape *c = sl_shape_copy(sh);
  sl_fill_clear(&c->fill);
  sl_fill_clear(&c->line.fill);
  c->shadow.on = FALSE;
  c->glow = 0;
  c->bg_fill = FALSE;
  sl_sprite_render(sp, m->p, s, c, k, o);
  sl_shape_free(c);
}

SlMorph *sl_morph_new(SlPres *p, SlSlide *a, SlSlide *b, int num_a, int num_b, int W, int H) {
  int na = MIN(a->n_shapes, 300), nb = MIN(b->n_shapes, 300), common = 0;
  int *of_b = g_new(int, nb + 1), *of_a = g_new(int, na + 1);
  for (int i = 0; i < nb; i++) of_b[i] = -1;
  for (int i = 0; i < na; i++) of_a[i] = -1;
  double *sc = g_new(double, (gsize)na * nb + 1);
  for (int i = 0; i < na; i++) for (int j = 0; j < nb; j++) sc[i * nb + j] = score(a->shapes[i], b->shapes[j]);
  for (;;) {
    double best = 0;
    int bi = 0, bj = 0;
    for (int i = 0; i < na; i++) if (of_a[i] < 0) for (int j = 0; j < nb; j++) if (of_b[j] < 0 && sc[i * nb + j] > best) { best = sc[i * nb + j]; bi = i; bj = j; }
    if (best <= 0) break;
    of_a[bi] = bj;
    of_b[bj] = bi;
    common++;
  }
  g_free(sc);
  if (!common) { g_free(of_a); g_free(of_b); return NULL; }
  SlMorph *m = g_new0(SlMorph, 1);
  m->p = p;
  m->sa = sl_slide_ref(a);
  m->sb = sl_slide_ref(b);
  m->W = W;
  m->H = H;
  m->k = W / p->width;
  m->bg_a = backdrop(p, a, num_a, W, H, m->k);
  m->bg_b = backdrop(p, b, num_b, W, H, m->k);
  m->same_bg = equal_pictures(m->bg_a, m->bg_b);
  m->pairs = g_array_new(FALSE, TRUE, sizeof(Pair));
  SlRenderOpts oa = {.slide_number = num_a}, ob = {.slide_number = num_b};
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < (pass ? nb : na); i++) {
      Pair q = {0};
      if (!pass) {
        if (of_a[i] >= 0) continue;
        q.way = M_OUT;
        q.a = a->shapes[i];
        sl_sprite_render(&q.sa, p, a, q.a, m->k, &oa);
      } else if (of_b[i] < 0) {
        q.way = M_IN;
        q.b = b->shapes[i];
        sl_sprite_render(&q.sb, p, b, q.b, m->k, &ob);
      } else {
        q.a = a->shapes[of_b[i]];
        q.b = b->shapes[i];
        q.same_text = same_text(q.a, q.b);
        double grow = MAX(q.b->w / MAX(q.a->w, 1), q.b->h / MAX(q.a->h, 1));
        if (same_look(q.a, q.b)) {
          q.way = same_size(q.a, q.b) && fabs(q.a->x - q.b->x) < .01 && fabs(q.a->y - q.b->y) < .01 && q.a->rot == q.b->rot ? M_STAY : M_MOVE;
          if (q.way == M_MOVE && q.a->rot == 0 && grow < 1) sl_sprite_render(&q.sa, p, a, q.a, m->k, &oa);
          else sl_sprite_render(&q.sb, p, b, q.b, m->k, &ob);
        } else if (plain_body(q.a) && plain_body(q.b) && !g_strcmp0(q.a->prst, q.b->prst) && !g_strcmp0(q.a->geom_src, q.b->geom_src)) {
          q.way = M_SHAPE;
          q.body = sl_shape_copy(q.b);
          g_clear_pointer(&q.body->text, sl_text_free);
          text_sprite(&q.sa, m, a, q.a, m->k, &oa);
          text_sprite(&q.sb, m, b, q.b, m->k, &ob);
        } else {
          q.way = M_CROSS;
          sl_sprite_render(&q.sa, p, a, q.a, m->k, &oa);
          sl_sprite_render(&q.sb, p, b, q.b, m->k, &ob);
        }
      }
      g_array_append_val(m->pairs, q);
    }
  g_free(of_a);
  g_free(of_b);
  return m;
}

void sl_morph_free(SlMorph *m) {
  if (!m) return;
  for (guint i = 0; i < m->pairs->len; i++) {
    Pair *q = &g_array_index(m->pairs, Pair, i);
    sl_sprite_clear(&q->sa);
    sl_sprite_clear(&q->sb);
    if (q->body) sl_shape_free(q->body);
  }
  g_array_unref(m->pairs);
  cairo_surface_destroy(m->bg_a);
  cairo_surface_destroy(m->bg_b);
  sl_slide_unref(m->sa);
  sl_slide_unref(m->sb);
  g_free(m);
}

static double mix(double a, double b, double t) { return a + (b - a) * t; }
static SlColor mixc(SlColor a, SlColor b, double t) { return sl_rgba((float)mix(a.r, b.r, t), (float)mix(a.g, b.g, t), (float)mix(a.b, b.b, t), (float)mix(a.a, b.a, t)); }

static double turn(double a, double b, double t) {
  double d = fmod(b - a, 360);
  if (d > 180) d -= 360;
  if (d < -180) d += 360;
  return a + d * t;
}

static void mix_fill(SlFill *o, const SlFill *a, const SlFill *b, double t) {
  if (a->type == SL_FILL_NONE && b->type == SL_FILL_NONE) return;
  if (a->type > SL_FILL_SOLID || b->type > SL_FILL_SOLID) return;
  SlColor x = a->type ? a->color : b->color, y = b->type ? b->color : a->color;
  if (!a->type) x.a = 0;
  if (!b->type) y.a = 0;
  sl_fill_solid(o, mixc(x, y, t));
}

static void placed(cairo_t *cr, SlMorph *m, const SlSprite *sp, const SlShape *s, const double *box, double rot, double sx, double sy, double alpha) {
  if (!sp->s) return;
  double k = m->k;
  cairo_save(cr);
  cairo_translate(cr, (box[0] + box[2] / 2) * k, (box[1] + box[3] / 2) * k);
  if (fabs(rot - s->rot) > 1e-4) cairo_rotate(cr, (rot - s->rot) * G_PI / 180);
  if (s->rot != 0 && (fabs(sx - 1) > 1e-6 || fabs(sy - 1) > 1e-6)) {
    cairo_rotate(cr, s->rot * G_PI / 180);
    cairo_scale(cr, sx, sy);
    cairo_rotate(cr, -s->rot * G_PI / 180);
  } else cairo_scale(cr, sx, sy);
  cairo_translate(cr, -(s->x + s->w / 2) * k, -(s->y + s->h / 2) * k);
  sl_sprite_paint(cr, sp, k, alpha);
  cairo_restore(cr);
}

static void cross(cairo_t *cr, SlMorph *m, Pair *q, const double *box, double rot, double t, gboolean stretch) {
  const SlShape *s[2] = {q->a, q->b};
  const SlSprite *sp[2] = {&q->sa, &q->sb};
  cairo_push_group(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
  for (int i = 0; i < 2; i++) {
    double sx = stretch && s[i]->w > .1 ? box[2] / s[i]->w : 1, sy = stretch && s[i]->h > .1 ? box[3] / s[i]->h : 1;
    placed(cr, m, sp[i], s[i], box, rot, MAX(sx, .001), MAX(sy, .001), i ? t : 1 - t);
  }
  cairo_pop_group_to_source(cr);
  cairo_paint(cr);
}

static void ink_box(const SlSprite *sp, const SlShape *s, double k, double *cx, double *cy) {
  double x = (sp->x + sp->w / 2.0) / k - (s->x + s->w / 2), y = (sp->y + sp->h / 2.0) / k - (s->y + s->h / 2), r = -s->rot * G_PI / 180;
  *cx = x * cos(r) - y * sin(r);
  *cy = x * sin(r) + y * cos(r);
}

void sl_morph_draw(SlMorph *m, cairo_t *cr, double t) {
  cairo_set_source_surface(cr, m->bg_a, 0, 0);
  cairo_paint(cr);
  if (!m->same_bg) { cairo_set_source_surface(cr, m->bg_b, 0, 0); cairo_paint_with_alpha(cr, t); }
  for (guint i = 0; i < m->pairs->len; i++) {
    Pair *q = &g_array_index(m->pairs, Pair, i);
    if (q->way == M_OUT) { sl_sprite_paint(cr, &q->sa, m->k, CLAMP(1 - t * 1.6, 0, 1)); continue; }
    if (q->way == M_IN) { sl_sprite_paint(cr, &q->sb, m->k, CLAMP(t * 1.6 - .6, 0, 1)); continue; }
    if (q->way == M_STAY) { sl_sprite_paint(cr, &q->sb, m->k, 1); continue; }
    const SlShape *a = q->a, *b = q->b;
    double box[4] = {mix(a->x, b->x, t), mix(a->y, b->y, t), mix(a->w, b->w, t), mix(a->h, b->h, t)}, rot = turn(a->rot, b->rot, t);
    if (q->way == M_MOVE) {
      const SlShape *s = q->sb.s ? b : a;
      placed(cr, m, q->sb.s ? &q->sb : &q->sa, s, box, rot, s->w > .1 ? MAX(box[2] / s->w, .001) : 1, s->h > .1 ? MAX(box[3] / s->h, .001) : 1, 1);
    } else if (q->way == M_CROSS) cross(cr, m, q, box, rot, t, TRUE);
    else {
      SlShape *s = q->body;
      s->x = box[0]; s->y = box[1]; s->w = box[2]; s->h = box[3];
      s->rot = rot;
      mix_fill(&s->fill, &a->fill, &b->fill, t);
      mix_fill(&s->line.fill, &a->line.fill, &b->line.fill, t);
      s->line.width = (float)mix(a->line.width, b->line.width, t);
      for (int j = 0; j < 8; j++) if (!isnan(a->adj[j]) && !isnan(b->adj[j])) s->adj[j] = (float)mix(a->adj[j], b->adj[j], t);
      sl_render_shape(cr, m->p, m->sb, s, m->k, &(SlRenderOpts){0});
      const SlRun *x = first_run(a->text), *y = first_run(b->text);
      if (q->same_text && x && y && q->sa.s && q->sb.s) {
        double za = x->size * (a->text->font_scale > 0 ? a->text->font_scale : 1), zb = y->size * (b->text->font_scale > 0 ? b->text->font_scale : 1), z = mix(za, zb, t);
        double ax, ay, bx, by;
        ink_box(&q->sa, a, m->k, &ax, &ay);
        ink_box(&q->sb, b, m->k, &bx, &by);
        double ox = mix(ax, bx, t), oy = mix(ay, by, t);
        cairo_push_group(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
        double r = rot * G_PI / 180, mid[4] = {0, 0, box[2], box[3]}, mib[4] = {0, 0, box[2], box[3]};
        double ux = ox - ax * z / za, uy = oy - ay * z / za, vx = ox - bx * z / zb, vy = oy - by * z / zb;
        mid[0] = box[0] + ux * cos(r) - uy * sin(r); mid[1] = box[1] + ux * sin(r) + uy * cos(r);
        mib[0] = box[0] + vx * cos(r) - vy * sin(r); mib[1] = box[1] + vx * sin(r) + vy * cos(r);
        placed(cr, m, &q->sa, a, mid, rot, z / za, z / za, 1 - t);
        placed(cr, m, &q->sb, b, mib, rot, z / zb, z / zb, t);
        cairo_pop_group_to_source(cr);
        cairo_paint(cr);
      } else if (q->sa.s || q->sb.s) cross(cr, m, q, box, rot, t, FALSE);
    }
  }
}
