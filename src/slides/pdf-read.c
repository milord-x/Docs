#include "pdf-read.h"
#include "pdf-edit.h"
#include "pptx.h"
#include "render.h"
#include "i18n.h"
#include "util.h"
#include <fontconfig/fontconfig.h>
#include <glib/gstdio.h>
#include <math.h>
#include <mupdf/fitz.h>
#include <string.h>
#include <unistd.h>

#define MAX_PAGES 300
#define MAX_OPS 15000
#define MAX_GLYPHS 40000
#define MAX_PICS 60
#define MAX_SHAPES 40
#define BG_PX 2000
#define PIC_PX 4096

typedef enum { K_FILL, K_STROKE, K_TEXT, K_STEXT, K_SHADE, K_IMAGE, K_IMASK } Kind;
enum { F_BG, F_SKIP, F_PIC, F_SHAPE, F_TEXT };
enum { G_NONE, G_RECT, G_ROUND, G_ELLIPSE, G_LINE };

typedef struct {
  Kind kind;
  int fate;
  fz_rect box;
  gboolean forced;
  gboolean in_mask;
  gboolean odd_clip;
  fz_rect clip;
  int g0, ng;
  int geo;
  fz_rect r;
  fz_point a, b;
  float radius, lw;
  SlColor color;
  int partner;
  int tied;
  fz_image *img;
  fz_matrix ctm;
  float alpha;
  int pic;
} Op;

typedef struct {
  int op;
  gunichar c;
  double x, y, adv, size;
  double dx, dy;
  int font;
  SlColor color;
  fz_rect box;
  gboolean ok;
  gboolean keep;
  gboolean under, strike;
  gboolean cont;
  int line;
} Glyph;

typedef struct {
  GArray *g;
  double dx, dy;
  double base, u0, u1, size;
  int first;
  gboolean keep;
  gboolean bullet;
  double text_u;
  int seq;
} Line;

typedef struct {
  char *family;
  gboolean bold, italic;
} Font;

typedef struct {
  fz_rect cum;
  int type;
} Clip;

typedef struct Page Page;
struct Page {
  fz_context *ctx;
  GArray *ops;
  GArray *glyphs;
  GPtrArray *lines;
  GArray *fonts;
  GHashTable *font_of;
  GHashTable *missing;
  GHashTable *seen;
  double W, H;
  gboolean too_much;
  GArray *clips;
  int masks, odd_groups, tiles, mask_def;
  GArray *mask_areas;
  GArray *groups;
  SlColor bg;
  gboolean has_bg;
  gboolean edit;
};

static double area(fz_rect r) { return fz_is_empty_rect(r) ? 0 : (double)(r.x1 - r.x0) * (r.y1 - r.y0); }
static double overlap(fz_rect a, fz_rect b) { return area(fz_intersect_rect(a, b)); }

static fz_rect cur_clip(Page *pg) {
  if (!pg->clips->len) return fz_infinite_rect;
  return g_array_index(pg->clips, Clip, pg->clips->len - 1).cum;
}

static int odd_clips(Page *pg) {
  int n = 0;
  for (guint i = 0; i < pg->clips->len; i++) n += g_array_index(pg->clips, Clip, i).type != 0;
  return n;
}

static void push_clip(Page *pg, fz_rect r, int type) {
  Clip c = {fz_intersect_rect(cur_clip(pg), r), type};
  g_array_append_val(pg->clips, c);
}

static SlColor to_rgb(fz_context *ctx, fz_colorspace *cs, const float *color, float alpha, gboolean *ok) {
  float rgb[3] = {0, 0, 0};
  *ok = cs != NULL;
  if (cs) {
    fz_try(ctx) fz_convert_color(ctx, cs, color, fz_device_rgb(ctx), rgb, NULL, fz_default_color_params);
    fz_catch(ctx) *ok = FALSE;
  }
  return sl_rgba(CLAMP(rgb[0], 0, 1), CLAMP(rgb[1], 0, 1), CLAMP(rgb[2], 0, 1), CLAMP(alpha, 0, 1));
}

typedef struct {
  fz_matrix m;
  int n, moves, closes, curves, lines;
  fz_point p[12];
  char k[12];
  fz_point c1[12], c2[12];
  gboolean over;
} Walk;

static void w_add(Walk *w, char k, fz_point p) {
  if (w->n >= 12) { w->over = TRUE; return; }
  w->k[w->n] = k;
  w->p[w->n++] = fz_transform_point(p, w->m);
}
static void w_move(fz_context *ctx, void *a, float x, float y) { Walk *w = a; w->moves++; w_add(w, 'M', fz_make_point(x, y)); }
static void w_line(fz_context *ctx, void *a, float x, float y) { Walk *w = a; w->lines++; w_add(w, 'L', fz_make_point(x, y)); }
static void w_curve(fz_context *ctx, void *a, float x1, float y1, float x2, float y2, float x3, float y3) {
  Walk *w = a;
  w->curves++;
  if (w->n < 12) { w->c1[w->n] = fz_transform_point(fz_make_point(x1, y1), w->m); w->c2[w->n] = fz_transform_point(fz_make_point(x2, y2), w->m); }
  w_add(w, 'C', fz_make_point(x3, y3));
}
static void w_close(fz_context *ctx, void *a) { ((Walk *)a)->closes++; }
static void w_rect(fz_context *ctx, void *a, float x0, float y0, float x1, float y1) {
  Walk *w = a;
  w->moves++; w->lines += 3; w->closes++;
  w_add(w, 'M', fz_make_point(x0, y0)); w_add(w, 'L', fz_make_point(x1, y0));
  w_add(w, 'L', fz_make_point(x1, y1)); w_add(w, 'L', fz_make_point(x0, y1));
}

static gboolean near(double a, double b, double tol) { return fabs(a - b) <= tol; }

static fz_rect bbox_of(const Walk *w) {
  fz_rect r = fz_empty_rect;
  for (int i = 0; i < w->n; i++) r = fz_include_point_in_rect(r, w->p[i]);
  return r;
}

static gboolean axis_line(fz_point a, fz_point b) { return near(a.x, b.x, 0.05) || near(a.y, b.y, 0.05); }

static int shape_of(fz_context *ctx, const fz_path *path, fz_matrix ctm, gboolean stroke, Op *o) {
  static const fz_path_walker walker = {w_move, w_line, w_curve, w_close, NULL, NULL, NULL, w_rect};
  Walk w = {.m = ctm};
  fz_try(ctx) fz_walk_path(ctx, path, &walker, &w);
  fz_catch(ctx) return G_NONE;
  if (w.over || w.moves != 1 || !w.n) return G_NONE;
  fz_rect r = bbox_of(&w);
  double bw = r.x1 - r.x0, bh = r.y1 - r.y0;
  if (stroke && w.n == 2 && w.lines == 1 && !w.closes) {
    o->a = w.p[0];
    o->b = w.p[1];
    o->r = r;
    return hypot(bw, bh) > 1 ? G_LINE : G_NONE;
  }
  if (bw < 0.5 || bh < 0.5) return G_NONE;
  int n = w.n;
  if (n == 5 && near(w.p[4].x, w.p[0].x, 0.05) && near(w.p[4].y, w.p[0].y, 0.05)) n = 4;
  if (!w.curves && n == 4 && (w.closes || !stroke)) {
    gboolean ok = TRUE;
    for (int i = 0; i < 4; i++) ok &= axis_line(w.p[i], w.p[(i + 1) % 4]);
    if (ok) { o->r = r; return G_RECT; }
    return G_NONE;
  }
  if (w.curves == 4 && !w.lines && w.n == 5) {
    double cx = (r.x0 + r.x1) / 2, cy = (r.y0 + r.y1) / 2, tx = bw * 0.02 + 0.2, ty = bh * 0.02 + 0.2;
    gboolean ok = TRUE;
    for (int i = 0; i < 4; i++) {
      fz_point p = w.p[i];
      ok &= (near(p.x, cx, tx) && (near(p.y, r.y0, ty) || near(p.y, r.y1, ty))) || (near(p.y, cy, ty) && (near(p.x, r.x0, tx) || near(p.x, r.x1, tx)));
    }
    if (ok) { o->r = r; return G_ELLIPSE; }
    return G_NONE;
  }
  if (w.curves == 4 && (w.lines == 4 || w.lines == 3) && w.n >= 8) {
    double rad = -1;
    gboolean ok = TRUE;
    for (int i = 1; i < w.n && ok; i++) {
      fz_point a = w.p[i - 1], b = w.p[i];
      if (w.k[i] == 'L') ok &= axis_line(a, b);
      else if (w.k[i] == 'C') {
        double rx = fabs(b.x - a.x), ry = fabs(b.y - a.y);
        ok &= near(rx, ry, MAX(rx, ry) * 0.08 + 0.1);
        if (rad < 0) rad = rx;
        ok &= near(rx, rad, rad * 0.08 + 0.1);
        ok &= (near(a.x, r.x0, 0.2) || near(a.x, r.x1, 0.2) || near(b.x, r.x0, 0.2) || near(b.x, r.x1, 0.2)) &&
              (near(a.y, r.y0, 0.2) || near(a.y, r.y1, 0.2) || near(b.y, r.y0, 0.2) || near(b.y, r.y1, 0.2));
      }
    }
    if (ok && rad > 0.3 && rad <= MIN(bw, bh) / 2 + 0.2) { o->r = r; o->radius = rad; return G_ROUND; }
  }
  return G_NONE;
}

typedef struct {
  fz_device super;
  Page *pg;
  int seq;
  fz_device *out;
  int want;
} Dev;

static gboolean pass2_wants(Dev *d, int seq) {
  Page *pg = d->pg;
  if (seq >= (int)pg->ops->len) return FALSE;
  Op *o = &g_array_index(pg->ops, Op, seq);
  if (o->in_mask) return TRUE;
  if (d->want < 0) return o->fate == F_BG;
  return o->fate == F_PIC && o->pic == d->want;
}

static Op *new_op(Dev *d, Kind k, fz_rect box) {
  Page *pg = d->pg;
  Op o = {.kind = k, .fate = F_BG, .partner = -1, .tied = -1, .pic = -1};
  o.clip = cur_clip(pg);
  o.box = fz_intersect_rect(box, o.clip);
  o.box = fz_intersect_rect(o.box, fz_make_rect(-1, -1, pg->W + 1, pg->H + 1));
  o.in_mask = pg->mask_def > 0;
  o.forced = pg->odd_groups > 0 || pg->tiles > 0;
  o.odd_clip = odd_clips(pg) > 0;
  g_array_append_val(pg->ops, o);
  if (pg->ops->len > MAX_OPS) pg->too_much = TRUE;
  return &g_array_index(pg->ops, Op, pg->ops->len - 1);
}

#define SEQ(d) ((d)->seq++)

static void d_fill_path(fz_context *ctx, fz_device *dev, const fz_path *path, int eo, fz_matrix ctm, fz_colorspace *cs,
                        const float *color, float alpha, fz_color_params cp) {
  Dev *d = (Dev *)dev;
  int seq = SEQ(d);
  if (d->out) { if (pass2_wants(d, seq)) fz_fill_path(ctx, d->out, path, eo, ctm, cs, color, alpha, cp); return; }
  if (d->pg->too_much) return;
  Op *o = new_op(d, K_FILL, fz_bound_path(ctx, path, NULL, ctm));
  gboolean ok;
  o->color = to_rgb(ctx, cs, color, alpha, &ok);
  if (ok && !o->in_mask) o->geo = shape_of(ctx, path, ctm, FALSE, o);
}

static void d_stroke_path(fz_context *ctx, fz_device *dev, const fz_path *path, const fz_stroke_state *st, fz_matrix ctm,
                          fz_colorspace *cs, const float *color, float alpha, fz_color_params cp) {
  Dev *d = (Dev *)dev;
  int seq = SEQ(d);
  if (d->out) { if (pass2_wants(d, seq)) fz_stroke_path(ctx, d->out, path, st, ctm, cs, color, alpha, cp); return; }
  if (d->pg->too_much) return;
  Op *o = new_op(d, K_STROKE, fz_bound_path(ctx, path, st, ctm));
  gboolean ok;
  o->color = to_rgb(ctx, cs, color, alpha, &ok);
  o->lw = st->linewidth * fz_matrix_expansion(ctm);
  if (ok && !o->in_mask && !st->dash_len && o->lw > 0.05 && o->lw < 60) o->geo = shape_of(ctx, path, ctm, TRUE, o);
}

static int font_index(Page *pg, fz_font *f);

static gboolean bad_char(int c) { return c <= 0 || c == 0xfffd || (c < 32 && c != 9) || (c >= 0xd800 && c < 0xe000); }

static void text_glyphs(Dev *d, const fz_text *text, fz_matrix ctm, fz_colorspace *cs, const float *color, float alpha, Op *o) {
  Page *pg = d->pg;
  fz_context *ctx = pg->ctx;
  gboolean ok;
  SlColor col = to_rgb(ctx, cs, color, alpha, &ok);
  if (!ok || alpha < 0.02f) o->forced = TRUE;
  o->g0 = pg->glyphs->len;
  int bad = 0, all = 0;
  fz_rect clip = o->clip;
  for (fz_text_span *sp = text->head; sp; sp = sp->next) {
    int font = font_index(pg, sp->font);
    for (int i = 0; i < sp->len; i++) {
      const fz_text_item *it = &sp->items[i];
      fz_matrix trm = sp->trm;
      trm.e = it->x;
      trm.f = it->y;
      fz_matrix m = fz_concat(trm, ctm);
      double xs = hypot(m.a, m.b), ys = hypot(m.c, m.d);
      Glyph g = {.op = pg->ops->len - 1, .c = it->ucs > 0 ? (gunichar)it->ucs : 0, .font = font, .color = col, .line = -1};
      g.cont = it->gid < 0;
      g.x = m.e;
      g.y = m.f;
      g.size = ys;
      g.dx = xs > 0 ? m.a / xs : 1;
      g.dy = xs > 0 ? m.b / xs : 0;
      double adv = it->gid >= 0 ? fz_advance_glyph(ctx, sp->font, it->gid, sp->wmode) : 0;
      g.adv = adv * xs;
      double ux = -m.c / MAX(ys, 1e-6), uy = -m.d / MAX(ys, 1e-6);
      fz_point q[4] = {{g.x - ux * 0.25 * ys, g.y - uy * 0.25 * ys}, {g.x + ux * 0.92 * ys, g.y + uy * 0.92 * ys}, {0, 0}, {0, 0}};
      q[2] = fz_make_point(q[0].x + g.dx * MAX(g.adv, ys * 0.3), q[0].y + g.dy * MAX(g.adv, ys * 0.3));
      q[3] = fz_make_point(q[1].x + g.dx * MAX(g.adv, ys * 0.3), q[1].y + g.dy * MAX(g.adv, ys * 0.3));
      g.box = fz_empty_rect;
      for (int k = 0; k < 4; k++) g.box = fz_include_point_in_rect(g.box, q[k]);
      double det = m.a * m.d - m.b * m.c, skew = fabs(g.dx * m.c + g.dy * m.d) / MAX(ys, 1e-6);
      g.ok = !o->forced && !o->in_mask && !sp->wmode && det < 0 && skew < 0.45 && ys > 0.8 && ys < 800 && xs / MAX(ys, 1e-6) > 0.3 &&
             xs / MAX(ys, 1e-6) < 3;
      if (g.ok && (g.box.x0 < clip.x0 - 1 || g.box.y0 < clip.y0 - 1 || g.box.x1 > clip.x1 + 1 || g.box.y1 > clip.y1 + 1)) g.ok = FALSE;
      if (g.ok && o->odd_clip) g.ok = FALSE;
      if (it->ucs >= 0) {
        all++;
        bad += bad_char(it->ucs);
      }
      if (bad_char(g.c) && g.c != 0) g.c = 0;
      g_array_append_val(pg->glyphs, g);
    }
  }
  o->ng = pg->glyphs->len - o->g0;
  if (all && bad * 5 > all)
    for (int i = 0; i < o->ng; i++) g_array_index(pg->glyphs, Glyph, o->g0 + i).ok = FALSE;
  for (int i = 0; i < o->ng; i++) {
    Glyph *g = &g_array_index(pg->glyphs, Glyph, o->g0 + i);
    o->box = fz_union_rect(o->box, g->box);
  }
  o->box = fz_intersect_rect(o->box, o->clip);
  if (pg->glyphs->len > MAX_GLYPHS) pg->too_much = TRUE;
}

static void text_rest(Dev *d, const fz_text *text, int seq, fz_text **rest, gboolean *all) {
  Page *pg = d->pg;
  fz_context *ctx = pg->ctx;
  Op *o = &g_array_index(pg->ops, Op, seq);
  *rest = NULL;
  *all = TRUE;
  int k = 0, kept = 0;
  for (fz_text_span *sp = text->head; sp; sp = sp->next) for (int i = 0; i < sp->len; i++, k++) kept += k < o->ng && g_array_index(pg->glyphs, Glyph, o->g0 + k).keep;
  if (!kept) return;
  *all = FALSE;
  if (kept == k) return;
  fz_text *t = fz_new_text(ctx);
  k = 0;
  fz_try(ctx) {
    for (fz_text_span *sp = text->head; sp; sp = sp->next)
      for (int i = 0; i < sp->len; i++, k++) {
        if (k < o->ng && g_array_index(pg->glyphs, Glyph, o->g0 + k).keep) continue;
        const fz_text_item *it = &sp->items[i];
        fz_matrix trm = sp->trm;
        trm.e = it->x;
        trm.f = it->y;
        fz_show_glyph(ctx, t, sp->font, trm, it->gid, it->ucs, sp->wmode, sp->bidi_level, sp->markup_dir, sp->language);
      }
  } fz_catch(ctx) {}
  *rest = t;
}

static void d_fill_text(fz_context *ctx, fz_device *dev, const fz_text *text, fz_matrix ctm, fz_colorspace *cs,
                        const float *color, float alpha, fz_color_params cp) {
  Dev *d = (Dev *)dev;
  int seq = SEQ(d);
  if (d->out) {
    if (!pass2_wants(d, seq)) return;
    fz_text *rest;
    gboolean all;
    text_rest(d, text, seq, &rest, &all);
    if (all) fz_fill_text(ctx, d->out, text, ctm, cs, color, alpha, cp);
    else if (rest) {
      fz_try(ctx) fz_fill_text(ctx, d->out, rest, ctm, cs, color, alpha, cp);
      fz_always(ctx) fz_drop_text(ctx, rest);
      fz_catch(ctx) fz_rethrow(ctx);
    }
    return;
  }
  if (d->pg->too_much) return;
  Op *o = new_op(d, K_TEXT, fz_empty_rect);
  o->box = fz_empty_rect;
  text_glyphs(d, text, ctm, cs, color, alpha, o);
}

static void d_stroke_text(fz_context *ctx, fz_device *dev, const fz_text *text, const fz_stroke_state *st, fz_matrix ctm,
                          fz_colorspace *cs, const float *color, float alpha, fz_color_params cp) {
  Dev *d = (Dev *)dev;
  int seq = SEQ(d);
  if (d->out) { if (pass2_wants(d, seq)) fz_stroke_text(ctx, d->out, text, st, ctm, cs, color, alpha, cp); return; }
  if (d->pg->too_much) return;
  new_op(d, K_STEXT, fz_bound_text(ctx, text, st, ctm));
}

static void d_fill_shade(fz_context *ctx, fz_device *dev, fz_shade *shd, fz_matrix ctm, float alpha, fz_color_params cp) {
  Dev *d = (Dev *)dev;
  int seq = SEQ(d);
  if (d->out) { if (pass2_wants(d, seq)) fz_fill_shade(ctx, d->out, shd, ctm, alpha, cp); return; }
  if (d->pg->too_much) return;
  new_op(d, K_SHADE, fz_bound_shade(ctx, shd, ctm));
}

static void d_fill_image(fz_context *ctx, fz_device *dev, fz_image *img, fz_matrix ctm, float alpha, fz_color_params cp) {
  Dev *d = (Dev *)dev;
  int seq = SEQ(d);
  if (d->out) { if (pass2_wants(d, seq)) fz_fill_image(ctx, d->out, img, ctm, alpha, cp); return; }
  if (d->pg->too_much) return;
  Op *o = new_op(d, K_IMAGE, fz_transform_rect(fz_unit_rect, ctm));
  o->img = fz_keep_image(ctx, img);
  o->ctm = ctm;
  o->alpha = alpha;
}

static void d_fill_image_mask(fz_context *ctx, fz_device *dev, fz_image *img, fz_matrix ctm, fz_colorspace *cs, const float *color,
                              float alpha, fz_color_params cp) {
  Dev *d = (Dev *)dev;
  int seq = SEQ(d);
  if (d->out) { if (pass2_wants(d, seq)) fz_fill_image_mask(ctx, d->out, img, ctm, cs, color, alpha, cp); return; }
  if (d->pg->too_much) return;
  new_op(d, K_IMASK, fz_transform_rect(fz_unit_rect, ctm));
}

static void d_clip_path(fz_context *ctx, fz_device *dev, const fz_path *path, int eo, fz_matrix ctm, fz_rect sc) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_clip_path(ctx, d->out, path, eo, ctm, sc); return; }
  Op tmp = {0};
  int g = shape_of(ctx, path, ctm, FALSE, &tmp);
  push_clip(d->pg, fz_bound_path(ctx, path, NULL, ctm), g == G_RECT ? 0 : 1);
}
static void d_clip_stroke_path(fz_context *ctx, fz_device *dev, const fz_path *path, const fz_stroke_state *st, fz_matrix ctm, fz_rect sc) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_clip_stroke_path(ctx, d->out, path, st, ctm, sc); return; }
  push_clip(d->pg, fz_bound_path(ctx, path, st, ctm), 1);
}
static void d_clip_text(fz_context *ctx, fz_device *dev, const fz_text *text, fz_matrix ctm, fz_rect sc) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_clip_text(ctx, d->out, text, ctm, sc); return; }
  push_clip(d->pg, fz_bound_text(ctx, text, NULL, ctm), 1);
}
static void d_clip_stroke_text(fz_context *ctx, fz_device *dev, const fz_text *text, const fz_stroke_state *st, fz_matrix ctm, fz_rect sc) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_clip_stroke_text(ctx, d->out, text, st, ctm, sc); return; }
  push_clip(d->pg, fz_bound_text(ctx, text, st, ctm), 1);
}
static void d_ignore_text(fz_context *ctx, fz_device *dev, const fz_text *text, fz_matrix ctm) {
  Dev *d = (Dev *)dev;
  if (d->out) fz_ignore_text(ctx, d->out, text, ctm);
}
static void d_clip_image_mask(fz_context *ctx, fz_device *dev, fz_image *img, fz_matrix ctm, fz_rect sc) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_clip_image_mask(ctx, d->out, img, ctm, sc); return; }
  push_clip(d->pg, fz_transform_rect(fz_unit_rect, ctm), 1);
}
static void d_pop_clip(fz_context *ctx, fz_device *dev) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_pop_clip(ctx, d->out); return; }
  Page *pg = d->pg;
  if (pg->clips->len) {
    if (g_array_index(pg->clips, Clip, pg->clips->len - 1).type == 2) pg->masks--;
    g_array_set_size(pg->clips, pg->clips->len - 1);
  }
}
static void d_begin_mask(fz_context *ctx, fz_device *dev, fz_rect area, int lum, fz_colorspace *cs, const float *bc, fz_color_params cp) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_begin_mask(ctx, d->out, area, lum, cs, bc, cp); return; }
  d->pg->mask_def++;
  g_array_append_val(d->pg->mask_areas, area);
}
static void d_end_mask(fz_context *ctx, fz_device *dev, fz_function *fn) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_end_mask_tr(ctx, d->out, fn); return; }
  Page *pg = d->pg;
  fz_rect area = fz_infinite_rect;
  if (pg->mask_areas->len) {
    area = g_array_index(pg->mask_areas, fz_rect, pg->mask_areas->len - 1);
    g_array_set_size(pg->mask_areas, pg->mask_areas->len - 1);
  }
  if (pg->mask_def > 0) pg->mask_def--;
  pg->masks++;
  push_clip(pg, area, 2);
}
static void d_begin_group(fz_context *ctx, fz_device *dev, fz_rect area, fz_colorspace *cs, int isolated, int knockout, int blend, float alpha) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_begin_group(ctx, d->out, area, cs, isolated, knockout, blend, alpha); return; }
  gboolean odd = knockout || blend != FZ_BLEND_NORMAL;
  g_array_append_val(d->pg->groups, odd);
  d->pg->odd_groups += odd;
}
static void d_end_group(fz_context *ctx, fz_device *dev) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_end_group(ctx, d->out); return; }
  Page *pg = d->pg;
  if (pg->groups->len) {
    pg->odd_groups -= g_array_index(pg->groups, gboolean, pg->groups->len - 1);
    g_array_set_size(pg->groups, pg->groups->len - 1);
  }
}
static int d_begin_tile(fz_context *ctx, fz_device *dev, fz_rect area, fz_rect view, float xs, float ys, fz_matrix ctm, int id, int doc_id) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_begin_tile_tid(ctx, d->out, area, view, xs, ys, ctm, 0, 0); return 0; }
  d->pg->tiles++;
  return 0;
}
static void d_end_tile(fz_context *ctx, fz_device *dev) {
  Dev *d = (Dev *)dev;
  if (d->out) { fz_end_tile(ctx, d->out); return; }
  if (d->pg->tiles > 0) d->pg->tiles--;
}
static void d_default_cs(fz_context *ctx, fz_device *dev, fz_default_colorspaces *dcs) {
  Dev *d = (Dev *)dev;
  if (d->out) fz_set_default_colorspaces(ctx, d->out, dcs);
}

static fz_device *dev_new(fz_context *ctx, Page *pg, fz_device *out, int want) {
  Dev *d = fz_new_derived_device(ctx, Dev);
  d->pg = pg;
  d->out = out;
  d->want = want;
  d->super.fill_path = d_fill_path;
  d->super.stroke_path = d_stroke_path;
  d->super.clip_path = d_clip_path;
  d->super.clip_stroke_path = d_clip_stroke_path;
  d->super.fill_text = d_fill_text;
  d->super.stroke_text = d_stroke_text;
  d->super.clip_text = d_clip_text;
  d->super.clip_stroke_text = d_clip_stroke_text;
  d->super.ignore_text = d_ignore_text;
  d->super.fill_shade = d_fill_shade;
  d->super.fill_image = d_fill_image;
  d->super.fill_image_mask = d_fill_image_mask;
  d->super.clip_image_mask = d_clip_image_mask;
  d->super.pop_clip = d_pop_clip;
  d->super.begin_mask = d_begin_mask;
  d->super.end_mask = d_end_mask;
  d->super.begin_group = d_begin_group;
  d->super.end_group = d_end_group;
  d->super.begin_tile = d_begin_tile;
  d->super.end_tile = d_end_tile;
  d->super.set_default_colorspaces = d_default_cs;
  return &d->super;
}

static GHashTable *installed;
static char *fallback_family;
static GMutex font_lock;

static char *font_key(const char *s) {
  GString *k = g_string_new(NULL);
  for (const char *p = s; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (g_unichar_isalnum(c)) g_string_append_unichar(k, g_unichar_tolower(c));
  }
  return g_string_free(k, FALSE);
}

static char *fc_family(const char *name) {
  FcPattern *p = FcPatternCreate();
  FcPatternAddString(p, FC_FAMILY, (const FcChar8 *)name);
  FcConfigSubstitute(NULL, p, FcMatchPattern);
  FcDefaultSubstitute(p);
  FcResult r;
  FcPattern *m = FcFontMatch(NULL, p, &r);
  FcChar8 *fam = NULL;
  char *out = m && FcPatternGetString(m, FC_FAMILY, 0, &fam) == FcResultMatch ? g_strdup((const char *)fam) : NULL;
  if (m) FcPatternDestroy(m);
  FcPatternDestroy(p);
  return out;
}

static void fonts_load(void) {
  if (installed) return;
  installed = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  FcPattern *p = FcPatternCreate();
  FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, NULL);
  FcFontSet *fs = FcFontList(NULL, p, os);
  for (int i = 0; fs && i < fs->nfont; i++) {
    FcChar8 *fam;
    for (int k = 0; FcPatternGetString(fs->fonts[i], FC_FAMILY, k, &fam) == FcResultMatch; k++) {
      char *key = font_key((const char *)fam);
      if (*key && !g_hash_table_contains(installed, key)) g_hash_table_insert(installed, key, g_strdup((const char *)fam));
      else g_free(key);
    }
  }
  if (fs) FcFontSetDestroy(fs);
  FcObjectSetDestroy(os);
  FcPatternDestroy(p);
  fallback_family = fc_family("od-no-such-font-7f3a");
}

static void font_parse(const char *raw, char **family, char **style) {
  const char *s = raw ? raw : "";
  const char *plus = strchr(s, '+');
  if (plus && plus - s == 6) s = plus + 1;
  char *base = g_strdup(s);
  char *under = strchr(base, '_');
  if (under && under > base) *under = 0;
  char *cut = strpbrk(base, "-,");
  *style = g_strdup(cut ? cut + 1 : "");
  if (cut) *cut = 0;
  static const char *const tails[] = {"PSMT", "MT", "PS", "Std", "LT"};
  for (guint i = 0; i < G_N_ELEMENTS(tails); i++) {
    gsize n = strlen(base), t = strlen(tails[i]);
    if (n > t + 2 && !strcmp(base + n - t, tails[i])) { base[n - t] = 0; break; }
  }
  GString *f = g_string_new(NULL);
  for (char *p = base; *p; p++) {
    if (!strchr(base, ' ') && p > base && g_ascii_isupper(*p) && g_ascii_islower(p[-1])) g_string_append_c(f, ' ');
    g_string_append_c(f, *p);
  }
  g_free(base);
  *family = g_string_free(f, FALSE);
}

static gboolean has_word(const char *s, const char *w) {
  char *l = g_ascii_strdown(s, -1), *lw = g_ascii_strdown(w, -1);
  gboolean r = strstr(l, lw) != NULL;
  g_free(l);
  g_free(lw);
  return r;
}

static int font_index(Page *pg, fz_font *f) {
  gpointer v = g_hash_table_lookup(pg->font_of, f);
  if (v) return GPOINTER_TO_INT(v) - 1;
  fz_context *ctx = pg->ctx;
  const char *raw = fz_font_name(ctx, f);
  char *family, *style;
  font_parse(raw, &family, &style);
  Font out = {0};
  out.bold = fz_font_is_bold(ctx, f) || has_word(style, "bold") || has_word(style, "black") || has_word(style, "heavy") ||
             has_word(style, "semibold") || has_word(style, "demi") || has_word(family, " bold");
  out.italic = fz_font_is_italic(ctx, f) || has_word(style, "italic") || has_word(style, "oblique") || !g_ascii_strcasecmp(style, "it");
  g_mutex_lock(&font_lock);
  fonts_load();
  char *with = *style ? g_strdup_printf("%s %s", family, style) : NULL, *k1 = with ? font_key(with) : NULL, *k2 = font_key(family);
  const char *hit = k1 && !out.bold && !out.italic ? g_hash_table_lookup(installed, k1) : NULL;
  if (!hit) hit = g_hash_table_lookup(installed, k2);
  if (hit) out.family = g_strdup(hit);
  else if (*k2) {
    char *sub = fc_family(family);
    if (sub && fallback_family && g_ascii_strcasecmp(sub, fallback_family)) out.family = g_strdup(family);
    else {
      gboolean mono = fz_font_is_monospaced(ctx, f) || has_word(family, "mono") || has_word(family, "courier");
      gboolean serif = !mono && (fz_font_is_serif(ctx, f) || has_word(family, "serif") || has_word(family, "times") ||
                                 has_word(family, "georgia") || has_word(family, "garamond") || has_word(family, "roman")) && !has_word(family, "sans");
      char *gen = fc_family(mono ? "monospace" : serif ? "serif" : "sans-serif");
      out.family = gen ? gen : g_strdup(family);
      if (pg->missing && !has_word(family, "symbol") && !has_word(family, "wingding") && !has_word(family, "dingbat"))
        g_hash_table_add(pg->missing, g_strdup(family));
    }
    g_free(sub);
  }
  g_mutex_unlock(&font_lock);
  g_free(with); g_free(k1); g_free(k2);
  g_free(family);
  g_free(style);
  g_array_append_val(pg->fonts, out);
  g_hash_table_insert(pg->font_of, f, GINT_TO_POINTER(pg->fonts->len));
  return pg->fonts->len - 1;
}

static Glyph *GL(Page *pg, int i) { return &g_array_index(pg->glyphs, Glyph, i); }
static double gu(const Glyph *g, double dx, double dy) { return g->x * dx + g->y * dy; }
static double gv(const Glyph *g, double dx, double dy) { return -g->x * dy + g->y * dx; }

static gboolean is_space(gunichar c) { return c == ' ' || c == 0xa0 || c == '\t' || c == 0x2002 || c == 0x2003 || c == 0x2009; }

static void line_free(gpointer p) {
  Line *l = p;
  g_array_unref(l->g);
  g_free(l);
}

static Line *line_new(Page *pg, int gi) {
  Line *l = g_new0(Line, 1);
  Glyph *g = GL(pg, gi);
  l->g = g_array_new(FALSE, FALSE, sizeof(int));
  l->dx = g->dx;
  l->dy = g->dy;
  l->base = gv(g, l->dx, l->dy);
  l->u0 = gu(g, l->dx, l->dy);
  l->u1 = l->u0 + g->adv;
  l->size = g->size;
  l->first = gi;
  l->keep = TRUE;
  g_array_append_val(l->g, gi);
  return l;
}

static void line_add(Page *pg, Line *l, int gi) {
  Glyph *g = GL(pg, gi);
  double u = gu(g, l->dx, l->dy);
  l->u0 = MIN(l->u0, u);
  l->u1 = MAX(l->u1, u + g->adv);
  l->size = MAX(l->size, g->size);
  l->first = MIN(l->first, gi);
  g_array_append_val(l->g, gi);
}

static gboolean fits(Page *pg, Line *l, int gi, double max_gap) {
  Glyph *g = GL(pg, gi);
  if (fabs(g->dx - l->dx) + fabs(g->dy - l->dy) > 0.02) return FALSE;
  double s = MAX(g->size, l->size), u = gu(g, l->dx, l->dy);
  if (fabs(gv(g, l->dx, l->dy) - l->base) > 0.25 * s) return FALSE;
  return u >= l->u1 - 0.6 * s && u <= l->u1 + max_gap * s;
}

static double median(double *v, int n) {
  for (int i = 1; i < n; i++) for (int k = i; k > 0 && v[k] < v[k - 1]; k--) { double t = v[k]; v[k] = v[k - 1]; v[k - 1] = t; }
  return n ? v[n / 2] : 0;
}

static Page *sort_page;
static int by_u(gconstpointer a, gconstpointer b) {
  const Glyph *x = GL(sort_page, *(const int *)a), *y = GL(sort_page, *(const int *)b);
  double ux = gu(x, x->dx, x->dy), uy = gu(y, x->dx, x->dy);
  if (fabs(ux - uy) > 1e-3) return ux < uy ? -1 : 1;
  return *(const int *)a - *(const int *)b;
}
static int by_first(gconstpointer a, gconstpointer b) { return (*(Line *const *)a)->first - (*(Line *const *)b)->first; }

static void build_lines(Page *pg) {
  pg->lines = g_ptr_array_new_with_free_func(line_free);
  Line *cur = NULL;
  for (guint i = 0; i < pg->glyphs->len; i++) {
    Glyph *g = GL(pg, i);
    if (!g->c || pg->too_much) continue;
    Op *o = &g_array_index(pg->ops, Op, g->op);
    if (o->in_mask) continue;
    if (cur && fits(pg, cur, i, 2.5)) line_add(pg, cur, i);
    else {
      cur = line_new(pg, i);
      g_ptr_array_add(pg->lines, cur);
    }
  }
  for (guint i = 0; i < pg->lines->len; i++) {
    Line *a = pg->lines->pdata[i];
    for (guint k = i + 1; k < pg->lines->len; k++) {
      Line *b = pg->lines->pdata[k];
      double s = MAX(a->size, b->size);
      if (fabs(a->dx - b->dx) + fabs(a->dy - b->dy) > 0.02 || fabs(a->base - b->base) > 0.25 * s) continue;
      if (b->u0 > a->u1 + 2.5 * s || a->u0 > b->u1 + 2.5 * s) continue;
      for (guint m = 0; m < b->g->len; m++) line_add(pg, a, g_array_index(b->g, int, m));
      g_ptr_array_remove_index(pg->lines, k);
      k = i;
    }
  }
  for (guint i = 0; i < pg->lines->len; i++) {
    Line *l = pg->lines->pdata[i];
    sort_page = pg;
    g_array_sort(l->g, by_u);
    l->seq = G_MAXINT;
    double *vs = g_new(double, l->g->len);
    int nv = 0;
    for (guint k = 0; k < l->g->len; k++) {
      Glyph *g = GL(pg, g_array_index(l->g, int, k));
      g->line = i;
      l->seq = MIN(l->seq, g->op);
      if (g->c && !is_space(g->c) && !(k == 0 && l->g->len > 1)) vs[nv++] = gv(g, l->dx, l->dy);
    }
    if (nv) l->base = median(vs, nv);
    g_free(vs);
  }
  g_ptr_array_sort(pg->lines, by_first);
  for (guint i = 0; i < pg->lines->len; i++) {
    Line *l = pg->lines->pdata[i];
    for (guint k = 0; k < l->g->len; k++) GL(pg, g_array_index(l->g, int, k))->line = i;
  }
}

static char *line_text(Page *pg, Line *l) {
  GString *s = g_string_new(NULL);
  for (guint k = 0; k < l->g->len; k++) g_string_append_unichar(s, GL(pg, g_array_index(l->g, int, k))->c);
  return g_string_free(s, FALSE);
}

static gboolean settle_lines(Page *pg) {
  gboolean changed = FALSE;
  for (guint i = 0; i < pg->lines->len; i++) {
    Line *l = pg->lines->pdata[i];
    if (!l->keep) continue;
    gboolean ok = TRUE;
    for (guint k = 0; k < l->g->len && ok; k++) {
      Glyph *g = GL(pg, g_array_index(l->g, int, k));
      ok = g->ok || is_space(g->c);
    }
    if (!ok) { l->keep = FALSE; changed = TRUE; }
  }
  return changed;
}

static void drop_doubles(Page *pg) {
  for (guint i = 0; i < pg->lines->len; i++) {
    Line *a = pg->lines->pdata[i];
    if (!a->keep) continue;
    char *ta = NULL;
    for (guint k = i + 1; k < pg->lines->len; k++) {
      Line *b = pg->lines->pdata[k];
      if (!b->keep || fabs(a->base - b->base) > 0.2 * a->size || fabs(a->u0 - b->u0) > 0.2 * a->size || fabs(a->size - b->size) > 0.1 * a->size) continue;
      if (!ta) ta = line_text(pg, a);
      char *tb = line_text(pg, b);
      if (!strcmp(ta, tb)) (a->seq < b->seq ? a : b)->keep = FALSE;
      g_free(tb);
      if (!a->keep) break;
    }
    g_free(ta);
  }
}

typedef struct { int seq; fz_rect box; Kind kind; int op; } Piece;

static int by_seq(gconstpointer a, gconstpointer b) { return ((const Piece *)a)->seq - ((const Piece *)b)->seq; }

static GArray *pieces(Page *pg) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Piece));
  for (guint i = 0; i < pg->ops->len; i++) {
    Op *o = &g_array_index(pg->ops, Op, i);
    if (o->in_mask || o->fate != F_BG || fz_is_empty_rect(o->box)) continue;
    if (o->kind == K_TEXT) {
      fz_rect r = fz_empty_rect;
      int last_line = -2;
      for (int k = 0; k < o->ng; k++) {
        Glyph *g = GL(pg, o->g0 + k);
        if (g->keep || !g->c || is_space(g->c)) continue;
        if (g->line != last_line && !fz_is_empty_rect(r)) {
          Piece p = {i, r, K_TEXT, i};
          g_array_append_val(a, p);
          r = fz_empty_rect;
        }
        last_line = g->line;
        r = fz_union_rect(r, fz_intersect_rect(g->box, o->clip));
      }
      if (!fz_is_empty_rect(r)) { Piece p = {i, r, K_TEXT, i}; g_array_append_val(a, p); }
      continue;
    }
    Piece p = {i, o->box, o->kind, i};
    g_array_append_val(a, p);
  }
  g_array_sort(a, by_seq);
  return a;
}

static int first_after(GArray *p, int seq) {
  int lo = 0, hi = p->len;
  while (lo < hi) {
    int m = (lo + hi) / 2;
    if (g_array_index(p, Piece, m).seq <= seq) lo = m + 1; else hi = m;
  }
  return lo;
}

static gboolean covered(Page *pg, GArray *p, int seq, fz_rect box, int self) {
  double a = area(box), need = MAX(1.5, a * 0.002);
  for (guint i = first_after(p, seq); i < p->len; i++) {
    Piece *q = &g_array_index(p, Piece, i);
    if (q->op == self) continue;
    if (overlap(q->box, box) > need) return TRUE;
  }
  return FALSE;
}

static gboolean glyph_covered(Page *pg, GArray *p, Glyph *g) {
  double need = area(g->box) * 0.3;
  for (guint i = first_after(p, g->op); i < p->len; i++) {
    Piece *q = &g_array_index(p, Piece, i);
    if (q->kind == K_TEXT || q->kind == K_STROKE) continue;
    if (overlap(q->box, g->box) > need) return TRUE;
  }
  return FALSE;
}

static gboolean same_color(SlColor a, SlColor b) { return fabs(a.r - b.r) + fabs(a.g - b.g) + fabs(a.b - b.b) < 0.12; }

static void find_rules(Page *pg) {
  for (guint i = 0; i < pg->ops->len; i++) {
    Op *o = &g_array_index(pg->ops, Op, i);
    if (o->fate != F_BG || o->in_mask || o->forced) continue;
    double y0, y1, x0, x1;
    if (o->kind == K_FILL && o->geo == G_RECT && o->r.y1 - o->r.y0 < 3.5) { y0 = o->r.y0; y1 = o->r.y1; x0 = o->r.x0; x1 = o->r.x1; }
    else if (o->kind == K_STROKE && o->geo == G_LINE && near(o->a.y, o->b.y, 0.05) && o->lw < 3.5) {
      y0 = o->a.y - o->lw / 2; y1 = o->a.y + o->lw / 2; x0 = MIN(o->a.x, o->b.x); x1 = MAX(o->a.x, o->b.x);
    } else continue;
    double yc = (y0 + y1) / 2;
    for (guint k = 0; k < pg->lines->len; k++) {
      Line *l = pg->lines->pdata[k];
      if (!l->keep || fabs(l->dy) > 0.001 || l->dx < 0) continue;
      double s = l->size;
      if (y1 - y0 > MAX(0.16 * s, 0.6)) continue;
      if (x0 < l->u0 - 0.5 * s || x1 > l->u1 + 0.5 * s || x1 - x0 < 0.3 * s) continue;
      gboolean under = yc > l->base - 0.02 * s && yc < l->base + 0.3 * s, strike = yc > l->base - 0.45 * s && yc < l->base - 0.12 * s;
      if (!under && !strike) continue;
      int hits = 0;
      for (guint m = 0; m < l->g->len; m++) {
        Glyph *g = GL(pg, g_array_index(l->g, int, m));
        double cx = g->x + g->adv / 2;
        if (cx < x0 || cx > x1 || !same_color(g->color, o->color)) continue;
        if (under) g->under = TRUE; else g->strike = TRUE;
        hits++;
      }
      if (hits) { o->fate = F_SKIP; o->tied = k; break; }
    }
  }
}

static gboolean full_page(Page *pg, fz_rect r) { return r.x0 <= 0.5 && r.y0 <= 0.5 && r.x1 >= pg->W - 0.5 && r.y1 >= pg->H - 0.5; }

static void decide(Page *pg) {
  for (guint i = 0; i < pg->ops->len; i++) {
    Op *o = &g_array_index(pg->ops, Op, i);
    if (o->in_mask) continue;
    if (o->kind == K_FILL && o->geo == G_RECT && !o->forced && !o->odd_clip && o->color.a > 0.999f && full_page(pg, fz_intersect_rect(o->r, o->clip))) {
      pg->bg = o->color;
      pg->has_bg = TRUE;
      o->fate = F_SKIP;
      continue;
    }
    if (o->kind == K_FILL && o->color.a < 0.002f) { o->fate = F_SKIP; continue; }
    break;
  }
  build_lines(pg);
  for (guint i = 0; i < pg->glyphs->len; i++) GL(pg, i)->keep = FALSE;
  settle_lines(pg);
  drop_doubles(pg);
  find_rules(pg);
  int shapes = 0, pics = 0;
  for (guint i = 0; i < pg->ops->len; i++) {
    Op *o = &g_array_index(pg->ops, Op, i);
    if (o->in_mask || o->forced || o->fate != F_BG) continue;
    if (o->kind == K_IMAGE) {
      double a = area(o->box);
      if (a < 64 || a > pg->W * pg->H * 0.85 || pics >= MAX_PICS) continue;
      o->fate = F_PIC;
      o->pic = pics++;
    } else if (!pg->edit && (o->kind == K_FILL || o->kind == K_STROKE) && o->geo != G_NONE && !o->odd_clip) {
      fz_rect vis = fz_intersect_rect(o->r, o->clip);
      if (o->kind == K_FILL && (vis.x0 > o->r.x0 + 0.2 || vis.y0 > o->r.y0 + 0.2 || vis.x1 < o->r.x1 - 0.2 || vis.y1 < o->r.y1 - 0.2)) {
        if (o->geo != G_RECT) continue;
        o->r = vis;
      } else if (o->kind == K_STROKE && !fz_contains_rect(o->clip, o->box)) continue;
      if (o->kind == K_FILL && o->geo == G_LINE) continue;
      if (o->color.a < 0.02f) continue;
      if (o->kind == K_STROKE && i > 0) {
        Op *f = &g_array_index(pg->ops, Op, i - 1);
        if (f->fate == F_SHAPE && f->kind == K_FILL && f->geo == o->geo && f->partner < 0 && near(f->r.x0, o->r.x0, 0.3) && near(f->r.y0, o->r.y0, 0.3) &&
            near(f->r.x1, o->r.x1, 0.3) && near(f->r.y1, o->r.y1, 0.3)) {
          f->partner = i;
          o->partner = i - 1;
          o->fate = F_SKIP;
          continue;
        }
      }
      o->fate = F_SHAPE;
      shapes++;
    }
  }
  if (shapes > MAX_SHAPES)
    for (guint i = 0; i < pg->ops->len; i++) {
      Op *o = &g_array_index(pg->ops, Op, i);
      if (o->fate == F_SHAPE || (o->fate == F_SKIP && o->partner >= 0)) { o->fate = F_BG; o->partner = -1; }
    }
  for (int round = 0; round < 8; round++) {
    for (guint i = 0; i < pg->lines->len; i++) {
      Line *l = pg->lines->pdata[i];
      for (guint k = 0; k < l->g->len; k++) GL(pg, g_array_index(l->g, int, k))->keep = l->keep;
    }
    for (guint i = 0; i < pg->ops->len; i++) {
      Op *o = &g_array_index(pg->ops, Op, i);
      if (o->tied >= 0) o->fate = ((Line *)pg->lines->pdata[o->tied])->keep ? F_SKIP : F_BG;
    }
    GArray *p = pieces(pg);
    gboolean changed = FALSE;
    for (int i = pg->ops->len - 1; i >= 0; i--) {
      Op *o = &g_array_index(pg->ops, Op, i);
      if (o->fate != F_PIC && o->fate != F_SHAPE) continue;
      fz_rect box = o->box;
      if (o->partner >= 0) box = fz_union_rect(box, g_array_index(pg->ops, Op, o->partner).box);
      int last = MAX(i, o->partner);
      if (covered(pg, p, last, box, o->partner)) {
        o->fate = F_BG;
        if (o->partner >= 0) g_array_index(pg->ops, Op, o->partner).fate = F_BG;
        changed = TRUE;
      }
    }
    for (guint i = 0; i < pg->lines->len; i++) {
      Line *l = pg->lines->pdata[i];
      if (!l->keep) continue;
      for (guint k = 0; k < l->g->len; k++) {
        Glyph *g = GL(pg, g_array_index(l->g, int, k));
        if (g->c && !is_space(g->c) && glyph_covered(pg, p, g)) { l->keep = FALSE; changed = TRUE; break; }
      }
    }
    g_array_unref(p);
    if (!changed) break;
  }
  for (guint i = 0; i < pg->lines->len; i++) {
    Line *l = pg->lines->pdata[i];
    for (guint k = 0; k < l->g->len; k++) GL(pg, g_array_index(l->g, int, k))->keep = l->keep;
  }
  for (guint i = 0; i < pg->ops->len; i++) {
    Op *o = &g_array_index(pg->ops, Op, i);
    if (o->kind != K_TEXT) continue;
    gboolean any = FALSE, all = o->ng > 0;
    for (int k = 0; k < o->ng; k++) {
      Glyph *g = GL(pg, o->g0 + k);
      if (!g->c && g->line < 0) { all = FALSE; continue; }
      any |= g->keep;
      all &= g->keep;
    }
    if (all) o->fate = F_TEXT;
    (void)any;
  }
  int n = 0;
  for (guint i = 0; i < pg->ops->len; i++) {
    Op *o = &g_array_index(pg->ops, Op, i);
    if (o->fate == F_PIC) o->pic = n++;
  }
}

typedef struct {
  fz_context *ctx;
  fz_display_list *list;
  fz_matrix ctm;
  fz_cookie *cookie;
} Play;

static fz_pixmap *draw_part(Play *pl, Page *pg, int want, fz_rect r, int w, int h, gboolean alpha, SlColor under) {
  fz_context *ctx = pl->ctx;
  fz_pixmap *pix = NULL;
  fz_device *draw = NULL, *dev = NULL;
  fz_var(pix);
  fz_var(draw);
  fz_var(dev);
  fz_try(ctx) {
    pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, NULL, alpha);
    if (alpha) fz_clear_pixmap(ctx, pix);
    else {
      unsigned char *s = fz_pixmap_samples(ctx, pix);
      int st = fz_pixmap_stride(ctx, pix);
      guint8 c[3] = {(guint8)lround(under.r * 255), (guint8)lround(under.g * 255), (guint8)lround(under.b * 255)};
      for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) memcpy(s + (gsize)y * st + x * 3, c, 3);
    }
    fz_matrix to = fz_concat(fz_translate(-r.x0, -r.y0), fz_scale(w / (r.x1 - r.x0), h / (r.y1 - r.y0)));
    draw = fz_new_draw_device(ctx, fz_identity, pix);
    dev = dev_new(ctx, pg, draw, want);
    fz_run_display_list(ctx, pl->list, dev, fz_concat(pl->ctm, to), fz_infinite_rect, pl->cookie);
    fz_close_device(ctx, dev);
    fz_close_device(ctx, draw);
  } fz_always(ctx) {
    fz_drop_device(ctx, dev);
    fz_drop_device(ctx, draw);
  } fz_catch(ctx) {
    fz_drop_pixmap(ctx, pix);
    pix = NULL;
  }
  return pix;
}

static gboolean opaque(fz_context *ctx, fz_pixmap *p) {
  if (!fz_pixmap_alpha(ctx, p)) return TRUE;
  int w = fz_pixmap_width(ctx, p), h = fz_pixmap_height(ctx, p), n = fz_pixmap_components(ctx, p) , st = fz_pixmap_stride(ctx, p);
  unsigned char *s = fz_pixmap_samples(ctx, p);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) if (s[(gsize)y * st + x * n + n - 1] != 255) return FALSE;
  return TRUE;
}

static GBytes *encode(fz_context *ctx, fz_pixmap *p, const char **ext) {
  GBytes *out = NULL;
  fz_buffer *png = NULL, *jpg = NULL;
  fz_var(png);
  fz_var(jpg);
  fz_try(ctx) {
    png = fz_new_buffer_from_pixmap_as_png(ctx, p, fz_default_color_params);
    unsigned char *d;
    size_t n = fz_buffer_storage(ctx, png, &d);
    *ext = "png";
    if (n > 400000 && opaque(ctx, p)) {
      fz_pixmap *rgb = fz_pixmap_alpha(ctx, p) ? fz_convert_pixmap(ctx, p, fz_device_rgb(ctx), NULL, NULL, fz_default_color_params, 0) : fz_keep_pixmap(ctx, p);
      fz_try(ctx) jpg = fz_new_buffer_from_pixmap_as_jpeg(ctx, rgb, fz_default_color_params, 90, 0);
      fz_always(ctx) fz_drop_pixmap(ctx, rgb);
      fz_catch(ctx) jpg = NULL;
      unsigned char *jd;
      size_t jn = jpg ? fz_buffer_storage(ctx, jpg, &jd) : 0;
      if (jpg && jn < n * 0.6) { d = jd; n = jn; *ext = "jpeg"; }
    }
    out = g_bytes_new(d, n);
  } fz_always(ctx) {
    fz_drop_buffer(ctx, png);
    fz_drop_buffer(ctx, jpg);
  } fz_catch(ctx) out = NULL;
  return out;
}

static char *add_media(SlPres *p, GBytes *b, const char *ext) {
  char *part = NULL;
  while (!part || sl_pres_media(p, part)) {
    g_free(part);
    part = g_strdup_printf("ppt/media/pdf%08x.%s", g_random_int(), ext);
  }
  sl_pres_add_media(p, part, b);
  return part;
}

static char *pix_sum(fz_context *ctx, fz_pixmap *pix) {
  GChecksum *c = g_checksum_new(G_CHECKSUM_MD5);
  int w = fz_pixmap_width(ctx, pix), h = fz_pixmap_height(ctx, pix), n = fz_pixmap_components(ctx, pix);
  int st = fz_pixmap_stride(ctx, pix);
  char head[64];
  g_snprintf(head, sizeof head, "%dx%dx%d", w, h, n);
  g_checksum_update(c, (const guchar *)head, -1);
  unsigned char *d = fz_pixmap_samples(ctx, pix);
  for (int y = 0; y < h; y++) g_checksum_update(c, d + (gsize)y * st, (gssize)w * n);
  char *r = g_strdup(g_checksum_get_string(c));
  g_checksum_free(c);
  return r;
}

static char *pix_media(fz_context *ctx, fz_pixmap *pix, SlPres *p, GHashTable *seen) {
  char *sum = pix_sum(ctx, pix);
  const char *old = seen ? g_hash_table_lookup(seen, sum) : NULL;
  if (old) { g_free(sum); return g_strdup(old); }
  const char *ext = "png";
  GBytes *b = encode(ctx, pix, &ext);
  char *part = b ? add_media(p, b, ext) : NULL;
  if (b) g_bytes_unref(b);
  if (part && seen) g_hash_table_insert(seen, sum, g_strdup(part));
  else g_free(sum);
  return part;
}

static GBytes *jpeg_as_is(fz_context *ctx, Op *o) {
  fz_image *img = o->img;
  fz_compressed_buffer *cb = fz_compressed_image_buffer(ctx, img);
  if (!cb || cb->params.type != FZ_IMAGE_JPEG || !cb->buffer || img->mask || img->use_decode || img->use_colorkey || img->orientation > 1) return NULL;
  if (!img->colorspace || !(fz_colorspace_is_rgb(ctx, img->colorspace) || fz_colorspace_is_gray(ctx, img->colorspace))) return NULL;
  if (o->alpha < 0.999f || o->odd_clip || o->forced) return NULL;
  fz_rect full = fz_transform_rect(fz_unit_rect, o->ctm);
  if (!fz_contains_rect(fz_expand_rect(o->clip, 0.5), full)) return NULL;
  if (fabs(o->ctm.b) > 1e-3 * fabs(o->ctm.a) || fabs(o->ctm.c) > 1e-3 * fabs(o->ctm.d)) return NULL;
  unsigned char *d;
  size_t n = fz_buffer_storage(ctx, cb->buffer, &d);
  return n ? g_bytes_new(d, n) : NULL;
}

static void add_picture(Play *pl, Page *pg, Op *o, SlPres *p, SlSlide *s) {
  fz_context *ctx = pl->ctx;
  SlShape *sh = sl_shape_new(SL_SHAPE_PIC);
  sh->prst = g_strdup("rect");
  sh->name = g_strdup(_("Изображение"));
  const char *ext = "png";
  GBytes *b = jpeg_as_is(ctx, o);
  fz_rect r = o->box;
  if (b) {
    ext = "jpeg";
    fz_rect full = fz_transform_rect(fz_unit_rect, o->ctm);
    r = full;
    sh->flip_h = o->ctm.a < 0;
    sh->flip_v = o->ctm.d < 0;
  } else {
    double rw = r.x1 - r.x0, rh = r.y1 - r.y0;
    double sx = hypot(o->ctm.a, o->ctm.b), sy = hypot(o->ctm.c, o->ctm.d);
    double native = MAX(o->img->w / MAX(sx, 0.01), o->img->h / MAX(sy, 0.01));
    double k = CLAMP(native, 2, 6);
    k = MIN(k, PIC_PX / MAX(rw, rh));
    k = MIN(k, sqrt(16e6 / MAX(rw * rh, 1)));
    int w = MAX(1, (int)lround(rw * k)), h = MAX(1, (int)lround(rh * k));
    fz_pixmap *pix = draw_part(pl, pg, o->pic, r, w, h, TRUE, sl_rgb(0xffffff));
    if (pix) {
      sh->image = pix_media(ctx, pix, p, pg->seen);
      fz_drop_pixmap(ctx, pix);
    }
  }
  if (b) {
    char *sum = g_compute_checksum_for_bytes(G_CHECKSUM_MD5, b);
    const char *old = g_hash_table_lookup(pg->seen, sum);
    sh->image = old ? g_strdup(old) : add_media(p, b, ext);
    if (!old) g_hash_table_insert(pg->seen, sum, g_strdup(sh->image));
    else g_free(sum);
    g_bytes_unref(b);
  }
  if (!sh->image) { sl_shape_free(sh); o->fate = F_BG; return; }
  sh->x = r.x0;
  sh->y = r.y0;
  sh->w = r.x1 - r.x0;
  sh->h = r.y1 - r.y0;
  sh->dirty = SL_DIRTY_XFRM;
  sh->id = s->next_id++;
  sl_slide_add(s, sh);
}

static void add_shape(Page *pg, Op *o, SlSlide *s) {
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  Op *line = o->kind == K_STROKE ? o : o->partner >= 0 ? &g_array_index(pg->ops, Op, o->partner) : NULL;
  if (o->geo == G_LINE) {
    sh->prst = g_strdup("line");
    sh->is_line = TRUE;
    sh->name = g_strdup(_("Линия"));
    sh->x = MIN(o->a.x, o->b.x);
    sh->y = MIN(o->a.y, o->b.y);
    sh->w = fabs(o->b.x - o->a.x);
    sh->h = fabs(o->b.y - o->a.y);
    gboolean down = (o->b.x - o->a.x) * (o->b.y - o->a.y) >= 0;
    sh->flip_v = !down;
  } else {
    sh->prst = g_strdup(o->geo == G_ROUND ? "roundRect" : o->geo == G_ELLIPSE ? "ellipse" : "rect");
    sh->name = g_strdup(_("Фигура"));
    fz_rect r = o->r;
    if (o->kind == K_STROKE) r = o->r;
    sh->x = r.x0;
    sh->y = r.y0;
    sh->w = r.x1 - r.x0;
    sh->h = r.y1 - r.y0;
    if (o->geo == G_ROUND) sh->adj[0] = CLAMP(o->radius / MAX(MIN(sh->w, sh->h), 0.01) * 100000, 0, 50000);
    if (o->kind == K_FILL) sl_fill_solid(&sh->fill, o->color);
  }
  if (line) {
    sl_fill_solid(&sh->line.fill, line->color);
    sh->line.width = line->lw;
  }
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_FILL | SL_DIRTY_LINE;
  sh->id = s->next_id++;
  sl_slide_add(s, sh);
}

typedef struct {
  GPtrArray *lines;
  double dx, dy;
  double left, right;
  SlAlign align;
  int seq;
} Block;

static gboolean bullet_char(gunichar c) {
  static const gunichar b[] = {0x2022, 0x25cf, 0x25aa, 0x25a0, 0x2013, 0x2014, 0x25e6, 0x25cb, 0x27a2, 0x25ba, 0x2713, 0x2714, 0x2605,
                               0x25c6, 0x2756, 0x00b7, 0x2219, 0x25b8, 0x25b6, 0x2043, 0x2023, '-', '*', 0xf0b7, 0xf0a7, 0xf076,
                               0xf0d8, 0xf0fc, 0xf0a8, 0xf06e, 0xf071, 0xf075, 0xf0e0, 0xf0d9};
  for (guint i = 0; i < G_N_ELEMENTS(b); i++) if (c == b[i]) return TRUE;
  return FALSE;
}

static const char *bullet_text(gunichar c) {
  switch (c) {
    case 0xf0a7: case 0x25aa: case 0x25a0: return "▪";
    case 0xf076: case 0x2756: return "❖";
    case 0xf0d8: case 0x27a2: return "➢";
    case 0xf0fc: case 0x2713: case 0x2714: return "✓";
    case 0x2013: case '-': return "–";
    case 0x2014: return "—";
    case 0x25e6: case 0x25cb: case 0xf06f: return "◦";
    case 0x25ba: case 0x25b8: case 0x25b6: case 0xf0e0: return "►";
    case 0x2605: return "★";
    case 0x25c6: case 0xf075: return "◆";
    case '*': return "*";
    default: return "•";
  }
}

static void mark_bullets(Page *pg) {
  for (guint i = 0; i < pg->lines->len; i++) {
    Line *l = pg->lines->pdata[i];
    l->text_u = l->u0;
    if (l->g->len < 2) continue;
    Glyph *b = GL(pg, g_array_index(l->g, int, 0));
    if (!bullet_char(b->c)) continue;
    for (guint k = 1; k < l->g->len; k++) {
      Glyph *g = GL(pg, g_array_index(l->g, int, k));
      if (is_space(g->c)) continue;
      double gap = gu(g, l->dx, l->dy) - (gu(b, l->dx, l->dy) + b->adv);
      if (gap > 0.2 * g->size && !(b->c == '-' && !(k > 1))) { l->bullet = TRUE; l->text_u = gu(g, l->dx, l->dy); }
      else if (b->c == '-' && k > 1) { l->bullet = TRUE; l->text_u = gu(g, l->dx, l->dy); }
      break;
    }
  }
}

static GPtrArray *build_blocks(Page *pg) {
  GPtrArray *blocks = g_ptr_array_new();
  for (guint i = 0; i < pg->lines->len; i++) {
    Line *l = pg->lines->pdata[i];
    if (!l->keep) continue;
    Block *hit = NULL;
    for (int k = (int)blocks->len - 1; k >= 0 && k >= (int)blocks->len - 8 && !hit; k--) {
      Block *b = blocks->pdata[k];
      Line *p = g_ptr_array_index(b->lines, b->lines->len - 1);
      if (fabs(b->dx - l->dx) + fabs(b->dy - l->dy) > 0.02) continue;
      double s = MAX(l->size, p->size), g = l->base - p->base;
      if (MIN(l->size, p->size) / s < 0.78 || g < 0.6 * s || g > 2.1 * s) continue;
      if (l->u0 > b->right + 0.5 * s || l->u1 < b->left - 0.5 * s) continue;
      double lc = (l->u0 + l->u1) / 2, pc = (p->u0 + p->u1) / 2, t = 0.7 * s;
      gboolean left = fabs(l->u0 - b->left) < t || fabs(l->u0 - p->text_u) < t || fabs(l->text_u - p->text_u) < t;
      gboolean centre = fabs(lc - pc) < t, right = fabs(l->u1 - p->u1) < t;
      if (left || centre || right) hit = b;
    }
    if (!hit) {
      hit = g_new0(Block, 1);
      hit->lines = g_ptr_array_new();
      hit->dx = l->dx;
      hit->dy = l->dy;
      hit->left = l->u0;
      hit->right = l->u1;
      hit->seq = l->seq;
      g_ptr_array_add(blocks, hit);
    }
    g_ptr_array_add(hit->lines, l);
    hit->left = MIN(hit->left, l->u0);
    hit->right = MAX(hit->right, l->u1);
    hit->seq = MIN(hit->seq, l->seq);
  }
  for (guint i = 0; i < blocks->len; i++) {
    Block *b = blocks->pdata[i];
    int n = b->lines->len;
    b->align = SL_ALIGN_LEFT;
    if (n == 1) {
      Line *l = b->lines->pdata[0];
      double c = (l->u0 + l->u1) / 2, mid = fabs(b->dy) < 0.001 && b->dx > 0 ? pg->W / 2 : -1;
      if (mid > 0 && fabs(c - mid) < pg->W * 0.015 && l->u0 > pg->W * 0.12) b->align = SL_ALIGN_CENTER;
      else if (mid > 0 && l->u1 > pg->W * 0.88 && l->u0 > pg->W * 0.5) b->align = SL_ALIGN_RIGHT;
      continue;
    }
    double l0 = 1e9, l1 = -1e9, c0 = 1e9, c1 = -1e9, r0 = 1e9, r1 = -1e9, s = 0;
    for (int k = 0; k < n; k++) {
      Line *l = b->lines->pdata[k];
      double lu = l->bullet ? l->u0 : l->text_u;
      gboolean cont = !l->bullet && k > 0 && ((Line *)b->lines->pdata[k - 1])->bullet;
      if (!cont) { l0 = MIN(l0, lu); l1 = MAX(l1, lu); }
      c0 = MIN(c0, (l->u0 + l->u1) / 2); c1 = MAX(c1, (l->u0 + l->u1) / 2);
      r0 = MIN(r0, l->u1); r1 = MAX(r1, l->u1);
      s = MAX(s, l->size);
    }
    gboolean any_bullet = FALSE;
    for (int k = 0; k < n; k++) any_bullet |= ((Line *)b->lines->pdata[k])->bullet;
    if (any_bullet || l1 - l0 < 0.5 * s) b->align = SL_ALIGN_LEFT;
    else if (c1 - c0 < 0.5 * s) b->align = SL_ALIGN_CENTER;
    else if (r1 - r0 < 0.5 * s) b->align = SL_ALIGN_RIGHT;
  }
  return blocks;
}

typedef struct {
  int l0, n;
  gboolean bullet;
} Para;

static GArray *paragraphs(Page *pg, Block *b) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Para));
  int n = b->lines->len;
  double gmin = 1e9, wmax = 0;
  for (int k = 1; k < n; k++) gmin = MIN(gmin, ((Line *)b->lines->pdata[k])->base - ((Line *)b->lines->pdata[k - 1])->base);
  for (int k = 0; k < n; k++) {
    Line *l = b->lines->pdata[k];
    wmax = MAX(wmax, l->u1 - (l->bullet ? l->text_u : l->u0));
  }
  Para cur = {0, 0, FALSE};
  for (int k = 0; k < n; k++) {
    Line *l = b->lines->pdata[k];
    gboolean brk = k == 0;
    if (k > 0) {
      Line *p = b->lines->pdata[k - 1];
      double gap = l->base - p->base;
      brk = l->bullet || MIN(l->size, p->size) / MAX(l->size, p->size) < 0.85 || (n > 2 && gap > gmin * 1.25 + 0.5) || (n == 2 && gap > 1.6 * l->size);
      if (!brk) {
        double fw = 0;
        for (guint m = 0; m < l->g->len; m++) {
          Glyph *g = GL(pg, g_array_index(l->g, int, m));
          if (is_space(g->c) && m) break;
          fw = gu(g, l->dx, l->dy) + g->adv - l->text_u;
        }
        double pw = p->u1 - (p->bullet ? p->text_u : p->u0);
        if (pw + fw + 0.3 * l->size < wmax - 0.5) brk = TRUE;
      }
    }
    if (brk && k > 0) { g_array_append_val(a, cur); cur = (Para){k, 0, l->bullet}; }
    if (k == 0) cur.bullet = l->bullet;
    cur.n++;
  }
  g_array_append_val(a, cur);
  return a;
}

static gboolean cjk(gunichar c) { return (c >= 0x2e80 && c <= 0x9fff) || (c >= 0xac00 && c <= 0xd7af) || (c >= 0xf900 && c <= 0xfaff) || (c >= 0x3000 && c <= 0x303f); }

typedef struct { int font; double size; SlColor color; gboolean under, strike; } Style;

static gboolean same_style(const Style *a, const Style *b) {
  return a->font == b->font && fabs(a->size - b->size) < 0.26 && fabs(a->color.r - b->color.r) < 0.004 && fabs(a->color.g - b->color.g) < 0.004 &&
         fabs(a->color.b - b->color.b) < 0.004 && fabs(a->color.a - b->color.a) < 0.004 && a->under == b->under && a->strike == b->strike;
}

static double round_size(double s) { return MAX(1, round(s * 4) / 4); }

static void run_append(Page *pg, SlPara *pa, const Style *st, const char *text, SlRunKind kind) {
  SlRun *r = sl_para_add_run(pa, kind == SL_RUN_BREAK ? "" : text);
  r->kind = kind;
  const Font *f = &g_array_index(pg->fonts, Font, CLAMP(st->font, 0, (int)pg->fonts->len - 1));
  r->size = round_size(st->size);
  r->bold = f->bold;
  r->italic = f->italic;
  r->underline = st->under;
  r->strike = st->strike;
  r->color = st->color;
  g_free(r->font);
  r->font = g_strdup(f->family);
  r->dirty = SL_RUN_SIZE | SL_RUN_BOLD | SL_RUN_ITALIC | SL_RUN_UNDERLINE | SL_RUN_STRIKE | SL_RUN_COLOR | SL_RUN_FONT;
}

static void fill_para(Page *pg, Block *b, const Para *pp, SlPara *pa, gboolean breaks) {
  for (int i = 0; i < pa->n_runs; i++) sl_run_clear(&pa->runs[i]);
  g_free(pa->runs);
  pa->runs = NULL;
  pa->n_runs = 0;
  GString *text = g_string_new(NULL);
  Style cur = {-1};
  gboolean have = FALSE, pending = FALSE;
#define FLUSH() do { if (have && text->len) run_append(pg, pa, &cur, text->str, SL_RUN_TEXT); g_string_truncate(text, 0); } while (0)
  for (int k = 0; k < pp->n; k++) {
    Line *l = b->lines->pdata[pp->l0 + k];
    guint start = k == 0 && l->bullet ? 1 : 0;
    if (k > 0) {
      Line *p = b->lines->pdata[pp->l0 + k - 1];
      gunichar last = 0, first = 0;
      for (int m = p->g->len - 1; m >= 0 && !last; m--) { gunichar c = GL(pg, g_array_index(p->g, int, m))->c; if (!is_space(c)) last = c; }
      for (guint m = 0; m < l->g->len && !first; m++) { gunichar c = GL(pg, g_array_index(l->g, int, m))->c; if (!is_space(c)) first = c; }
      if (breaks) {
        FLUSH();
        run_append(pg, pa, &cur, "", SL_RUN_BREAK);
        pending = FALSE;
      } else pending = have && !(last == '-' || last == 0x2010 || last == 0xad || (cjk(last) && cjk(first)));
    }
    Glyph *prev = NULL;
    double prev_end = 0;
    for (guint m = start; m < l->g->len; m++) {
      Glyph *g = GL(pg, g_array_index(l->g, int, m));
      double u = gu(g, l->dx, l->dy);
      if (is_space(g->c)) { pending = have; continue; }
      if (prev && !g->cont && u - prev_end > 0.18 * MAX(g->size, prev->size)) pending = have;
      if (prev && !g->cont && g->c == prev->c && fabs(u - gu(prev, l->dx, l->dy)) < 0.05 * g->size) continue;
      Style st = {g->font, g->size, g->color, g->under, g->strike};
      if (!have) { cur = st; have = TRUE; pending = FALSE; }
      if (pending) {
        Style sp = cur;
        sp.under = cur.under && st.under;
        sp.strike = cur.strike && st.strike;
        if (!same_style(&cur, &sp)) { FLUSH(); cur = sp; }
        g_string_append_c(text, ' ');
        pending = FALSE;
      }
      if (!same_style(&cur, &st)) { FLUSH(); cur = st; }
      g_string_append_unichar(text, g->c);
      prev_end = g->cont && prev ? MAX(prev_end, u + g->adv) : u + g->adv;
      prev = g;
    }
  }
  while (text->len && text->str[text->len - 1] == ' ') g_string_truncate(text, text->len - 1);
  FLUSH();
#undef FLUSH
  g_string_free(text, TRUE);
  if (!pa->n_runs) run_append(pg, pa, &cur, " ", SL_RUN_TEXT);
  pa->end_size = pa->runs[pa->n_runs - 1].size;
}

static int our_lines(SlPres *p, SlShape *sh, int i, double *base0, double *base1) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(SlRect));
  sl_text_rects(p, sh, sh->text, i, 0, G_MAXINT / 2, r);
  int n = 0;
  double last = -1e9;
  for (guint k = 0; k < r->len; k++) {
    double b = g_array_index(r, SlRect, k).base;
    if (fabs(b - last) > 0.5) {
      if (n == 0 && base0) *base0 = b;
      if (n == 1 && base1) *base1 = b;
      n++;
      last = b;
    }
  }
  g_array_unref(r);
  return n;
}

static void add_text_box(Page *pg, SlPres *p, SlSlide *s, Block *b) {
  GArray *paras = paragraphs(pg, b);
  int np = paras->len;
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup("rect");
  sh->name = g_strdup(_("Текст"));
  SlText *t = sh->text = sl_text_new();
  t->ins_l = t->ins_t = t->ins_r = t->ins_b = 0;
  t->wrap = TRUE;
  t->anchor = SL_ANCHOR_TOP;
  t->autofit = SL_AUTOFIT_RESIZE;
  t->bodypr_xml = g_strdup("<a:bodyPr xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" wrap=\"square\" lIns=\"0\" tIns=\"0\" "
                           "rIns=\"0\" bIns=\"0\" rtlCol=\"0\" anchor=\"t\"><a:spAutoFit/></a:bodyPr>");
  double left = 1e9, right = -1e9, cmax = 0;
  double c = 0;
  for (guint k = 0; k < b->lines->len; k++) {
    Line *l = b->lines->pdata[k];
    left = MIN(left, l->u0);
    right = MAX(right, l->u1);
    c += (l->u0 + l->u1) / 2;
  }
  c /= b->lines->len;
  for (guint k = 0; k < b->lines->len; k++) {
    Line *l = b->lines->pdata[k];
    cmax = MAX(cmax, MAX(c - l->u0, l->u1 - c));
  }
  double w_pdf = b->align == SL_ALIGN_CENTER ? 2 * cmax : right - left;
  Line *first = b->lines->pdata[0];
  for (int i = 0; i < np; i++) {
    Para *pp = &g_array_index(paras, Para, i);
    Line *l = b->lines->pdata[pp->l0];
    SlPara *pa = sl_text_add_para(t);
    pa->align = b->align;
    pa->align_dirty = TRUE;
    pa->spacing_dirty = TRUE;
    pa->bullet_dirty = TRUE;
    pa->line_pct = 1;
    fill_para(pg, b, pp, pa, FALSE);
    if (b->align == SL_ALIGN_LEFT || b->align == SL_ALIGN_JUSTIFY) {
      if (pp->bullet) {
        Glyph *bg = GL(pg, g_array_index(l->g, int, 0));
        pa->bullet = SL_BULLET_CHAR;
        pa->bu_char = g_strdup(bullet_text(bg->c));
        pa->bu_has_color = TRUE;
        pa->bu_color = bg->color;
        double ts = pa->runs[0].size;
        pa->bu_size = ts > 0 ? CLAMP(bg->size / ts, 0.25, 4) : 1;
        if (!(bg->c >= 0xf000 && bg->c <= 0xf0ff) && pg->fonts && bg->font >= 0 && (guint)bg->font < pg->fonts->len) {
          const char *fam = g_array_index(pg->fonts, Font, bg->font).family;
          if (fam && *fam) { g_free(pa->bu_font); pa->bu_font = g_strdup(fam); }
        }
        pa->mar_l = MAX(l->text_u - left, 0);
        pa->indent = (l->u0 - left) - pa->mar_l;
      } else {
        pa->mar_l = MAX(l->u0 - left, 0);
        if (pp->n > 1) {
          Line *l2 = b->lines->pdata[pp->l0 + 1];
          pa->mar_l = MAX(l2->u0 - left, 0);
          pa->indent = (l->u0 - left) - pa->mar_l;
        }
      }
    }
  }
  sh->x = 0;
  sh->y = 0;
  double w0 = w_pdf + MAX(1.0, w_pdf * 0.012);
  static const double tries[] = {1.0, 1.02, 1.045, 1.07, 1.1, 1.14, 1.2, 1.28, 0.99};
  int *want = g_new0(int, np);
  for (int i = 0; i < np; i++) want[i] = g_array_index(paras, Para, i).n;
  int best_miss = G_MAXINT;
  double best_w = w0;
  for (int round = 0; round < 2; round++) {
    best_miss = G_MAXINT;
    for (guint k = 0; k < G_N_ELEMENTS(tries); k++) {
      sh->w = w0 * tries[k];
      int miss = 0;
      for (int i = 0; i < np && miss < best_miss; i++) miss += abs(our_lines(p, sh, i, NULL, NULL) - want[i]);
      if (miss < best_miss) { best_miss = miss; best_w = sh->w; }
      if (!miss) break;
    }
    sh->w = best_w;
    if (!best_miss || round) break;
    for (int i = 0; i < np; i++) {
      if (want[i] < 2 || our_lines(p, sh, i, NULL, NULL) == want[i]) continue;
      fill_para(pg, b, &g_array_index(paras, Para, i), &t->paras[i], TRUE);
    }
  }
  double typical = 0;
  int have_typ = 0;
  for (int i = 0; i < np; i++) {
    Para *pp = &g_array_index(paras, Para, i);
    if (pp->n < 2) continue;
    double gaps[64];
    int ng = 0;
    for (int k = 1; k < pp->n && ng < 64; k++) gaps[ng++] = ((Line *)b->lines->pdata[pp->l0 + k])->base - ((Line *)b->lines->pdata[pp->l0 + k - 1])->base;
    double d = median(gaps, ng), b0 = 0, b1 = 0;
    SlPara *pa = &t->paras[i];
    for (int it = 0; it < 3; it++) {
      if (our_lines(p, sh, i, &b0, &b1) < 2 || b1 - b0 < 0.5) break;
      double k = d / (b1 - b0);
      if (fabs(k - 1) < 0.003) break;
      pa->line_pct = CLAMP(pa->line_pct * k, 0.3, 4);
    }
    typical += pa->line_pct;
    have_typ++;
  }
  if (have_typ) {
    typical /= have_typ;
    for (int i = 0; i < np; i++) if (g_array_index(paras, Para, i).n < 2) t->paras[i].line_pct = typical;
  }
  for (int it = 0; it < 2; it++) {
    double base0 = 0;
    our_lines(p, sh, 0, &base0, NULL);
    double pdf0 = first->base;
    for (int i = 1; i < np; i++) {
      double bi = 0;
      if (!our_lines(p, sh, i, &bi, NULL)) continue;
      double pdf = ((Line *)b->lines->pdata[g_array_index(paras, Para, i).l0])->base - pdf0, ours = bi - base0;
      double add = pdf - ours;
      if (fabs(add) < 0.05) continue;
      double nb = MAX(t->paras[i].spc_bef + add, 0);
      t->paras[i].spc_bef = nb;
    }
  }
  double base0 = 0;
  our_lines(p, sh, 0, &base0, NULL);
  double top = first->base - base0;
  double bx = b->align == SL_ALIGN_CENTER ? c - sh->w / 2 : b->align == SL_ALIGN_RIGHT ? right - sh->w : left;
  sh->h = sl_text_height(p, t, sh->w);
  double cu = bx + sh->w / 2, cv = top + sh->h / 2;
  double px = cu * b->dx - cv * b->dy, py = cu * b->dy + cv * b->dx;
  sh->x = px - sh->w / 2;
  sh->y = py - sh->h / 2;
  double rot = atan2(b->dy, b->dx) * 180 / G_PI;
  sh->rot = fabs(rot) < 0.05 ? 0 : fmod(rot + 360, 360);
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_TEXT;
  if (g_getenv("OD_PDFSL_DEBUG")) {
    double bb = 0;
    our_lines(p, sh, 0, &bb, NULL);
    char *tx = sl_text_plain(t);
    g_printerr("box %.1f,%.1f %.1fx%.1f base pdf %.2f ours %.2f pct %.3f: %.30s\n", sh->x, sh->y, sh->w, sh->h, first->base, bb, t->paras[0].line_pct, tx);
    g_free(tx);
  }
  sh->id = s->next_id++;
  sl_slide_add(s, sh);
  g_free(want);
  g_array_unref(paras);
}

typedef struct {
  int seq;
  int what;
  gpointer data;
} Item;

static int by_item_seq(gconstpointer a, gconstpointer b) { return ((const Item *)a)->seq - ((const Item *)b)->seq; }

static void page_free(Page *pg) {
  for (guint i = 0; pg->ops && i < pg->ops->len; i++) fz_drop_image(pg->ctx, g_array_index(pg->ops, Op, i).img);
  if (pg->ops) g_array_unref(pg->ops);
  if (pg->glyphs) g_array_unref(pg->glyphs);
  if (pg->lines) g_ptr_array_unref(pg->lines);
  for (guint i = 0; pg->fonts && i < pg->fonts->len; i++) g_free(g_array_index(pg->fonts, Font, i).family);
  if (pg->fonts) g_array_unref(pg->fonts);
  if (pg->font_of) g_hash_table_unref(pg->font_of);
  if (pg->clips) g_array_unref(pg->clips);
  if (pg->mask_areas) g_array_unref(pg->mask_areas);
  if (pg->groups) g_array_unref(pg->groups);
}

typedef struct {
  fz_context *ctx;
  fz_document *doc;
  SlPres *pres;
  const char *layout;
  double W, H;
  GHashTable *missing, *seen;
  SlPdfReport *rep;
  SlPdfProgress *prog;
  fz_cookie cookie;
} Job;

static void set_background(SlSlide *s, SlPres *p, fz_context *ctx, fz_pixmap *pix, SlColor bg, gboolean has_pix, GHashTable *seen) {
  sl_fill_clear(&s->bg);
  if (has_pix && pix) {
    char *part = pix_media(ctx, pix, p, seen);
    if (part) {
      s->bg.type = SL_FILL_IMAGE;
      s->bg.image = part;
      s->bg.image_alpha = 1;
    } else sl_fill_solid(&s->bg, bg);
  } else sl_fill_solid(&s->bg, bg);
  s->bg_dirty = TRUE;
}

static gboolean anything_left(Page *pg) {
  for (guint i = 0; i < pg->ops->len; i++) {
    Op *o = &g_array_index(pg->ops, Op, i);
    if (o->in_mask || o->fate != F_BG) continue;
    if (o->kind != K_TEXT) return TRUE;
    for (int k = 0; k < o->ng; k++) if (!GL(pg, o->g0 + k)->keep && GL(pg, o->g0 + k)->c && !is_space(GL(pg, o->g0 + k)->c)) return TRUE;
  }
  return FALSE;
}

static gboolean flat_page(Job *j, Play *pl, Page *pg, SlSlide *s) {
  fz_context *ctx = j->ctx;
  double k = MIN(BG_PX / j->W, BG_PX / j->H);
  int w = MAX(1, (int)lround(j->W * k)), h = MAX(1, (int)lround(j->H * k));
  fz_pixmap *pix = NULL;
  fz_device *draw = NULL;
  fz_var(pix);
  fz_var(draw);
  gboolean ok = TRUE;
  fz_try(ctx) {
    pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, NULL, 0);
    fz_clear_pixmap_with_value(ctx, pix, 255);
    draw = fz_new_draw_device(ctx, fz_identity, pix);
    fz_run_display_list(ctx, pl->list, draw, fz_concat(pl->ctm, fz_scale(k, k)), fz_infinite_rect, pl->cookie);
    fz_close_device(ctx, draw);
    set_background(s, j->pres, ctx, pix, sl_rgb(0xffffff), TRUE, j->seen);
  } fz_always(ctx) {
    fz_drop_device(ctx, draw);
    fz_drop_pixmap(ctx, pix);
  } fz_catch(ctx) ok = FALSE;
  (void)pg;
  return ok;
}

static SlSlide *new_slide(Job *j) {
  SlSlide *s = j->layout ? sl_pptx_new_slide_with(j->pres, j->layout) : NULL;
  if (!s) s = sl_pptx_new_slide(j->pres, NULL);
  int n = 0;
  for (int i = 0; i < s->n_shapes; i++) {
    if (s->shapes[i]->ph != SL_PH_NONE) sl_shape_free(s->shapes[i]);
    else s->shapes[n++] = s->shapes[i];
  }
  s->n_shapes = n;
  s->dirty = TRUE;
  return s;
}

static void do_page(Job *j, int number) {
  fz_context *ctx = j->ctx;
  SlSlide *s = new_slide(j);
  g_ptr_array_add(j->pres->slides, s);
  Page pg = {.ctx = ctx, .W = j->W, .H = j->H, .missing = j->missing, .seen = j->seen, .bg = sl_rgb(0xffffff)};
  pg.ops = g_array_new(FALSE, TRUE, sizeof(Op));
  pg.glyphs = g_array_new(FALSE, TRUE, sizeof(Glyph));
  pg.fonts = g_array_new(FALSE, TRUE, sizeof(Font));
  pg.font_of = g_hash_table_new(g_direct_hash, g_direct_equal);
  pg.clips = g_array_new(FALSE, FALSE, sizeof(Clip));
  pg.mask_areas = g_array_new(FALSE, FALSE, sizeof(fz_rect));
  pg.groups = g_array_new(FALSE, FALSE, sizeof(gboolean));
  Play pl = {.ctx = ctx, .cookie = &j->cookie};
  fz_page *page = NULL;
  fz_device *dev = NULL;
  fz_var(page);
  fz_var(dev);
  gboolean read = FALSE;
  fz_try(ctx) {
    page = fz_load_page(ctx, j->doc, number);
    fz_rect bounds = fz_bound_page(ctx, page);
    double pw = MAX(bounds.x1 - bounds.x0, 1), ph = MAX(bounds.y1 - bounds.y0, 1);
    double k = MIN(j->W / pw, j->H / ph);
    pl.ctm = fz_concat(fz_translate(-bounds.x0, -bounds.y0), fz_scale(k, k));
    pl.ctm = fz_concat(pl.ctm, fz_translate((j->W - pw * k) / 2, (j->H - ph * k) / 2));
    pl.list = fz_new_display_list_from_page(ctx, page);
    dev = dev_new(ctx, &pg, NULL, 0);
    fz_run_display_list(ctx, pl.list, dev, pl.ctm, fz_infinite_rect, &j->cookie);
    fz_close_device(ctx, dev);
    read = TRUE;
  } fz_always(ctx) {
    fz_drop_device(ctx, dev);
    dev = NULL;
    fz_drop_page(ctx, page);
  } fz_catch(ctx) {
    read = FALSE;
  }
  if (g_atomic_int_get(&j->prog->cancel)) goto out;
  if (!read || pg.too_much) {
    if (!pl.list || !flat_page(j, &pl, &pg, s)) set_background(s, j->pres, ctx, NULL, sl_rgb(0xffffff), FALSE, j->seen);
    j->rep->flat++;
    goto out;
  }
  gint64 t1 = g_get_monotonic_time();
  decide(&pg);
  gint64 t2 = g_get_monotonic_time();
  mark_bullets(&pg);
  GArray *items = g_array_new(FALSE, FALSE, sizeof(Item));
  for (guint i = 0; i < pg.ops->len; i++) {
    Op *o = &g_array_index(pg.ops, Op, i);
    if (o->fate == F_PIC || o->fate == F_SHAPE) { Item it = {i, o->fate == F_PIC ? 0 : 1, o}; g_array_append_val(items, it); }
  }
  GPtrArray *blocks = build_blocks(&pg);
  for (guint i = 0; i < blocks->len; i++) {
    Block *b = blocks->pdata[i];
    Item it = {b->seq, 2, b};
    g_array_append_val(items, it);
  }
  g_array_sort(items, by_item_seq);
  int texts = 0;
  for (guint i = 0; i < items->len && !g_atomic_int_get(&j->prog->cancel); i++) {
    Item *it = &g_array_index(items, Item, i);
    if (it->what == 0) { add_picture(&pl, &pg, it->data, j->pres, s); }
    else if (it->what == 1) add_shape(&pg, it->data, s);
    else { add_text_box(&pg, j->pres, s, it->data); texts++; }
  }
  for (guint i = 0; i < blocks->len; i++) {
    Block *b = blocks->pdata[i];
    g_ptr_array_unref(b->lines);
    g_free(b);
  }
  g_ptr_array_unref(blocks);
  g_array_unref(items);
  gint64 t3 = g_get_monotonic_time();
  if (anything_left(&pg)) {
    double k = MIN(BG_PX / j->W, BG_PX / j->H);
    int w = MAX(1, (int)lround(j->W * k)), h = MAX(1, (int)lround(j->H * k));
    fz_pixmap *pix = draw_part(&pl, &pg, -1, fz_make_rect(0, 0, j->W, j->H), w, h, FALSE, pg.bg);
    set_background(s, j->pres, ctx, pix, pg.bg, pix != NULL, j->seen);
    if (pix) fz_drop_pixmap(ctx, pix);
    else j->rep->flat++;
  } else set_background(s, j->pres, ctx, NULL, pg.bg, FALSE, j->seen);
  if (g_getenv("OD_PDFSL_DEBUG"))
    g_printerr("page %d: ops %u glyphs %u: decide %ld ms, objects %ld ms, background %ld ms\n", number + 1, pg.ops->len, pg.glyphs->len,
               (long)(t2 - t1) / 1000, (long)(t3 - t2) / 1000, (long)(g_get_monotonic_time() - t3) / 1000);
  if (!texts) {
    gboolean pictures = FALSE;
    for (guint i = 0; i < pg.ops->len && !pictures; i++) pictures = g_array_index(pg.ops, Op, i).kind == K_IMAGE && !g_array_index(pg.ops, Op, i).in_mask;
    if (pictures) j->rep->pictures++;
  }
out:
  if (pl.list) fz_drop_display_list(ctx, pl.list);
  page_free(&pg);
}

static gboolean right_to_left(gunichar c) {
  return (c >= 0x0590 && c <= 0x08ff) || (c >= 0xfb1d && c <= 0xfdff) || (c >= 0xfe70 && c <= 0xfefc) || (c >= 0x10800 && c <= 0x10fff) ||
         (c >= 0x1e800 && c <= 0x1efff);
}

static int by_obj_seq(gconstpointer a, gconstpointer b) { return (*(SlPdfObj *const *)a)->seq - (*(SlPdfObj *const *)b)->seq; }

SlPdfObj *sl_pdf_obj_copy(fz_context *ctx, const SlPdfObj *o) {
  SlPdfObj *c = g_new0(SlPdfObj, 1);
  *c = *o;
  c->shape = o->shape ? sl_shape_copy(o->shape) : NULL;
  c->marks = o->marks ? g_array_copy(o->marks) : NULL;
  c->rules = o->rules ? g_array_copy(o->rules) : NULL;
  c->image = o->image ? fz_keep_image(ctx, o->image) : NULL;
  c->orig = o->orig ? fz_keep_image(ctx, o->orig) : NULL;
  c->svg = g_strdup(o->svg);
  return c;
}

void sl_pdf_obj_free(fz_context *ctx, SlPdfObj *o) {
  if (!o) return;
  if (o->shape) sl_shape_free(o->shape);
  if (o->marks) g_array_unref(o->marks);
  if (o->rules) g_array_unref(o->rules);
  fz_drop_image(ctx, o->image);
  fz_drop_image(ctx, o->orig);
  g_free(o->svg);
  g_free(o);
}

GPtrArray *sl_pdf_objects(fz_context *ctx, fz_page *page, SlPres *pres, GHashTable *missing) {
  GPtrArray *out = g_ptr_array_new();
  fz_rect bounds = fz_bound_page(ctx, page);
  double W = MAX(bounds.x1 - bounds.x0, 1), H = MAX(bounds.y1 - bounds.y0, 1);
  Page pg = {.ctx = ctx, .W = W, .H = H, .missing = missing, .bg = sl_rgb(0xffffff), .edit = TRUE};
  pg.ops = g_array_new(FALSE, TRUE, sizeof(Op));
  pg.glyphs = g_array_new(FALSE, TRUE, sizeof(Glyph));
  pg.fonts = g_array_new(FALSE, TRUE, sizeof(Font));
  pg.font_of = g_hash_table_new(g_direct_hash, g_direct_equal);
  pg.clips = g_array_new(FALSE, FALSE, sizeof(Clip));
  pg.mask_areas = g_array_new(FALSE, FALSE, sizeof(fz_rect));
  pg.groups = g_array_new(FALSE, FALSE, sizeof(gboolean));
  fz_display_list *list = NULL;
  fz_device *dev = NULL;
  fz_var(list);
  fz_var(dev);
  fz_try(ctx) {
    list = fz_new_display_list_from_page_contents(ctx, page);
    dev = dev_new(ctx, &pg, NULL, 0);
    fz_run_display_list(ctx, list, dev, fz_translate(-bounds.x0, -bounds.y0), fz_infinite_rect, NULL);
    fz_close_device(ctx, dev);
  } fz_always(ctx) {
    fz_drop_device(ctx, dev);
    fz_drop_display_list(ctx, list);
  } fz_catch(ctx) {
    page_free(&pg);
    g_ptr_array_free(out, TRUE);
    fz_rethrow(ctx);
  }
  if (pg.too_much) { page_free(&pg); return out; }
  decide(&pg);
  mark_bullets(&pg);
  for (guint i = 0; i < pg.ops->len; i++) {
    Op *o = &g_array_index(pg.ops, Op, i);
    if (o->fate != F_PIC || o->kind != K_IMAGE || !o->img || o->forced || o->odd_clip || o->alpha < 0.99f) continue;
    double sx = MAX(fabs(o->ctm.a), fabs(o->ctm.d));
    if (fabs(o->ctm.b) > sx * 1e-3 || fabs(o->ctm.c) > sx * 1e-3) continue;
    fz_rect full = fz_transform_rect(fz_unit_rect, o->ctm);
    if (full.x0 < o->box.x0 - 0.5 || full.y0 < o->box.y0 - 0.5 || full.x1 > o->box.x1 + 0.5 || full.y1 > o->box.y1 + 0.5) continue;
    fz_rect on = fz_intersect_rect(full, fz_make_rect(0, 0, W, H));
    if (!fz_is_empty_rect(on) && (on.x1 - on.x0) * (on.y1 - on.y0) > 0.85 * W * H) continue;
    SlPdfObj *ob = g_new0(SlPdfObj, 1);
    ob->kind = SL_PDF_PICTURE;
    ob->seq = i;
    ob->box = full;
    ob->image = fz_keep_image(ctx, o->img);
    ob->ctm = o->ctm;
    g_ptr_array_add(out, ob);
  }
  SlSlide *s = sl_slide_new();
  GPtrArray *blocks = build_blocks(&pg);
  for (guint i = 0; i < blocks->len; i++) {
    Block *b = blocks->pdata[i];
    gboolean ok = fabs(b->dy) < 1e-3 && b->dx > 0.999;
    for (guint k = 0; ok && k < b->lines->len; k++) {
      Line *l = b->lines->pdata[k];
      for (guint m = 0; ok && m < l->g->len; m++) ok = !right_to_left(GL(&pg, g_array_index(l->g, int, m))->c);
    }
    if (!ok) continue;
    int before = s->n_shapes;
    add_text_box(&pg, pres, s, b);
    if (s->n_shapes <= before) continue;
    SlPdfObj *ob = g_new0(SlPdfObj, 1);
    ob->kind = SL_PDF_TEXT;
    ob->seq = b->seq;
    ob->shape = s->shapes[--s->n_shapes];
    s->shapes[s->n_shapes] = NULL;
    ob->box = fz_empty_rect;
    ob->marks = g_array_new(FALSE, FALSE, sizeof(SlPdfMark));
    ob->rules = g_array_new(FALSE, FALSE, sizeof(fz_rect));
    for (guint k = 0; k < b->lines->len; k++) {
      Line *l = b->lines->pdata[k];
      for (guint m = 0; m < l->g->len; m++) {
        Glyph *g = GL(&pg, g_array_index(l->g, int, m));
        SlPdfMark mk = {g->x, g->y, g->c};
        g_array_append_val(ob->marks, mk);
        ob->box = fz_union_rect(ob->box, fz_make_rect(g->x, g->y - g->size * 0.8, g->x + MAX(g->adv, g->size * 0.2), g->y + g->size * 0.22));
      }
      for (guint m = 0; m < pg.ops->len; m++) {
        Op *o = &g_array_index(pg.ops, Op, m);
        if (o->tied >= 0 && o->fate == F_SKIP && (guint)o->tied < pg.lines->len && pg.lines->pdata[o->tied] == l) {
          g_array_append_val(ob->rules, o->box);
          ob->box = fz_union_rect(ob->box, o->box);
        }
      }
    }
    if (fz_is_empty_rect(ob->box)) ob->box = fz_make_rect(ob->shape->x, ob->shape->y, ob->shape->x + ob->shape->w, ob->shape->y + ob->shape->h);
    g_ptr_array_add(out, ob);
  }
  for (guint i = 0; i < blocks->len; i++) {
    Block *b = blocks->pdata[i];
    g_ptr_array_unref(b->lines);
    g_free(b);
  }
  g_ptr_array_unref(blocks);
  sl_slide_unref(s);
  page_free(&pg);
  g_ptr_array_sort(out, by_obj_seq);
  return out;
}

static gboolean read_template(const char *path, GError **error) {
  GBytes *b = g_resources_lookup_data("/docs/templates/blank.pptx", 0, error);
  if (!b) return FALSE;
  gsize n;
  const char *d = g_bytes_get_data(b, &n);
  gboolean ok = g_file_set_contents_full(path, d, n, G_FILE_SET_CONTENTS_NONE, 0600, error);
  g_bytes_unref(b);
  return ok;
}

static void quiet_errors(void *user, const char *message) { (void)user; (void)message; }

gboolean sl_pdf_import(const char *pdf, const char *password, const char *pptx, SlPdfProgress *progress, SlPdfReport *report,
                       GError **error) {
  SlPdfProgress own_prog = {0};
  SlPdfReport own_rep = {0};
  if (!progress) progress = &own_prog;
  if (!report) report = &own_rep;
  memset(report, 0, sizeof *report);
  fz_context *ctx = fz_new_context(NULL, NULL, 128 << 20);
  if (!ctx) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, _("Не хватает памяти"));
    return FALSE;
  }
  fz_set_error_callback(ctx, quiet_errors, NULL);
  fz_set_warning_callback(ctx, quiet_errors, NULL);
  Job j = {.ctx = ctx, .rep = report, .prog = progress};
  j.missing = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  j.seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  char *tpl = NULL;
  gboolean ok = FALSE;
  fz_var(ok);
  fz_try(ctx) {
    fz_register_document_handlers(ctx);
    j.doc = fz_open_document(ctx, pdf);
    if (fz_needs_password(ctx, j.doc) && !fz_authenticate_password(ctx, j.doc, password ? password : ""))
      fz_throw(ctx, FZ_ERROR_ARGUMENT, "password");
    report->pages = fz_count_pages(ctx, j.doc);
  } fz_catch(ctx) {
    gboolean pw = j.doc && fz_needs_password(ctx, j.doc);
    g_set_error_literal(error, G_IO_ERROR, pw ? G_IO_ERROR_PERMISSION_DENIED : G_IO_ERROR_INVALID_DATA,
                        pw ? _("Без пароля документ не открыть.") : _("Файл повреждён или это не PDF"));
    goto out;
  }
  if (report->pages <= 0) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В документе нет страниц"));
    goto out;
  }
  int n = MIN(report->pages, MAX_PAGES);
  report->cut = report->pages > MAX_PAGES;
  g_atomic_int_set(&progress->total, n);
  fz_page *first = NULL;
  fz_var(first);
  double W = 720, H = 405;
  fz_try(ctx) {
    first = fz_load_page(ctx, j.doc, 0);
    fz_rect r = fz_bound_page(ctx, first);
    W = r.x1 - r.x0;
    H = r.y1 - r.y0;
  } fz_always(ctx) fz_drop_page(ctx, first);
  fz_catch(ctx) {}
  if (!(W > 1 && H > 1)) W = 720, H = 405;
  double k = 1;
  if (MAX(W, H) > 4032) k = 4032 / MAX(W, H);
  if (MIN(W, H) * k < 72) k = 72 / MIN(W, H);
  W = MIN(W * k, 4032);
  H = MIN(H * k, 4032);
  j.W = W;
  j.H = H;
  int fd = g_file_open_tmp("docs-slides-XXXXXX.pptx", &tpl, error);
  if (fd < 0) goto out;
  close(fd);
  if (!read_template(tpl, error) || !(j.pres = sl_pptx_read(tpl, error))) goto out;
  g_ptr_array_set_size(j.pres->slides, 0);
  double rk, rdx, rdy;
  sl_resize_params(j.pres->width, j.pres->height, W, H, TRUE, &rk, &rdx, &rdy);
  sl_pres_resized(j.pres, W, H, rk, rdx, rdy);
  for (int i = 0; i < sl_pptx_n_layouts(j.pres); i++) {
    const char *part, *type;
    sl_pptx_layout(j.pres, i, &part, NULL, &type);
    if (!strcmp(type, "blank")) j.layout = part;
  }
  for (int i = 0; i < n; i++) {
    if (g_atomic_int_get(&progress->cancel)) break;
    j.cookie.abort = 0;
    do_page(&j, i);
    report->slides++;
    g_atomic_int_set(&progress->done, i + 1);
  }
  if (g_atomic_int_get(&progress->cancel)) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, _("Остановлено"));
    goto out;
  }
  if (g_hash_table_size(j.missing)) {
    GPtrArray *names = g_ptr_array_new();
    GHashTableIter it;
    gpointer key;
    g_hash_table_iter_init(&it, j.missing);
    while (g_hash_table_iter_next(&it, &key, NULL) && names->len < 4) g_ptr_array_add(names, key);
    g_ptr_array_add(names, NULL);
    report->fonts = g_strjoinv(", ", (char **)names->pdata);
    g_ptr_array_unref(names);
  }
  ok = sl_pptx_write(j.pres, tpl, pptx, error);
out:
  if (j.pres) sl_pres_free(j.pres);
  if (tpl) { g_unlink(tpl); g_free(tpl); }
  g_hash_table_unref(j.missing);
  g_hash_table_unref(j.seen);
  fz_try(ctx) fz_drop_document(ctx, j.doc);
  fz_catch(ctx) {}
  fz_drop_context(ctx);
  if (!ok && error && !*error) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Не получилось"));
  if (report == &own_rep) sl_pdf_report_clear(report);
  return ok;
}

void sl_pdf_report_clear(SlPdfReport *r) {
  if (!r) return;
  g_free(r->fonts);
  memset(r, 0, sizeof *r);
}

char *sl_pdf_report_text(const SlPdfReport *r) {
  GString *s = g_string_new(NULL);
  g_string_append_printf(s, _("Слайды готовы (%d): текст и картинки можно править."), r->slides);
  if (r->cut) { g_string_append_c(s, ' '); g_string_append_printf(s, _("В презентацию вошли первые %d страниц."), r->slides); }
  if (r->pictures) { g_string_append_c(s, ' '); g_string_append_printf(s, _("Сканы без текста стали картинками: %d."), r->pictures); }
  if (r->fonts) { g_string_append_c(s, ' '); g_string_append_printf(s, _("Нет шрифтов %s, взяты похожие."), r->fonts); }
  return g_string_free(s, FALSE);
}

static cairo_surface_t *page_surface(fz_context *ctx, fz_document *doc, int i, double W, double H, int px) {
  cairo_surface_t *out = NULL;
  fz_page *page = NULL;
  fz_pixmap *pix = NULL;
  fz_var(page);
  fz_var(pix);
  fz_try(ctx) {
    page = fz_load_page(ctx, doc, i);
    fz_rect b = fz_bound_page(ctx, page);
    double pw = b.x1 - b.x0, ph = b.y1 - b.y0, k = MIN(W / pw, H / ph), s = px / W;
    fz_matrix m = fz_concat(fz_translate(-b.x0, -b.y0), fz_scale(k, k));
    m = fz_concat(m, fz_translate((W - pw * k) / 2, (H - ph * k) / 2));
    m = fz_concat(m, fz_scale(s, s));
    int w = px, h = (int)lround(H * s);
    pix = fz_new_pixmap(ctx, fz_device_rgb(ctx), w, h, NULL, 0);
    fz_clear_pixmap_with_value(ctx, pix, 255);
    fz_device *dev = fz_new_draw_device(ctx, fz_identity, pix);
    fz_try(ctx) { fz_run_page(ctx, page, dev, m, NULL); fz_close_device(ctx, dev); }
    fz_always(ctx) fz_drop_device(ctx, dev);
    fz_catch(ctx) fz_rethrow(ctx);
    out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_surface_flush(out);
    unsigned char *d = cairo_image_surface_get_data(out), *sp = fz_pixmap_samples(ctx, pix);
    int ds = cairo_image_surface_get_stride(out), ss = fz_pixmap_stride(ctx, pix);
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        unsigned char *q = sp + (gsize)y * ss + x * 3;
        ((guint32 *)(d + (gsize)y * ds))[x] = 0xff000000u | q[0] << 16 | q[1] << 8 | q[2];
      }
    cairo_surface_mark_dirty(out);
  } fz_always(ctx) {
    fz_drop_pixmap(ctx, pix);
    fz_drop_page(ctx, page);
  } fz_catch(ctx) {
    if (out) cairo_surface_destroy(out);
    out = NULL;
  }
  return out;
}

static void compare(cairo_surface_t *a, cairo_surface_t *b, const char *png, double *mean, double *bad) {
  int w = MIN(cairo_image_surface_get_width(a), cairo_image_surface_get_width(b));
  int h = MIN(cairo_image_surface_get_height(a), cairo_image_surface_get_height(b));
  cairo_surface_t *flat = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
  cairo_t *cr = cairo_create(flat);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  cairo_set_source_surface(cr, b, 0, 0);
  cairo_paint(cr);
  cairo_destroy(cr);
  cairo_surface_flush(a);
  cairo_surface_flush(flat);
  cairo_surface_t *out = png ? cairo_image_surface_create(CAIRO_FORMAT_RGB24, w * 3 + 8, h) : NULL;
  unsigned char *da = cairo_image_surface_get_data(a), *db = cairo_image_surface_get_data(flat), *dout = out ? cairo_image_surface_get_data(out) : NULL;
  int sa = cairo_image_surface_get_stride(a), sb = cairo_image_surface_get_stride(flat), so = out ? cairo_image_surface_get_stride(out) : 0;
  double sum = 0;
  long many = 0;
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      guint32 pa = ((guint32 *)(da + (gsize)y * sa))[x], pb = ((guint32 *)(db + (gsize)y * sb))[x];
      int d = 0;
      for (int c = 0; c < 3; c++) d = MAX(d, abs((int)((pa >> (c * 8)) & 255) - (int)((pb >> (c * 8)) & 255)));
      sum += d;
      many += d > 64;
      if (out) {
        guint32 *row = (guint32 *)(dout + (gsize)y * so);
        row[x] = pa;
        row[w + 4 + x] = pb;
        guint8 v = 255 - MIN(d * 2, 255);
        row[2 * w + 8 + x] = 0xff000000u | (d > 64 ? 0xff0000 : (v << 16 | v << 8 | v));
      }
    }
  *mean = sum / ((double)w * h) / 2.55;
  *bad = many * 100.0 / ((double)w * h);
  if (out) {
    cairo_surface_write_to_png(out, png);
    cairo_surface_destroy(out);
  }
  cairo_surface_destroy(flat);
}

int sl_pdf_cli(int argc, char **argv) {
  const char *in = NULL, *out = NULL, *pw = NULL, *dir = NULL;
  for (int i = 0; i < argc; i++) {
    if (!strcmp(argv[i], "--password") && i + 1 < argc) pw = argv[++i];
    else if (!strcmp(argv[i], "--compare") && i + 1 < argc) dir = argv[++i];
    else if (!in) in = argv[i];
    else if (!out) out = argv[i];
  }
  if (!in || !out) {
    g_printerr("docs --pdf-slides IN.pdf OUT.pptx [--password P] [--compare DIR]\n");
    return 2;
  }
  SlPdfProgress prog = {0};
  SlPdfReport rep = {0};
  GError *e = NULL;
  gint64 t0 = g_get_monotonic_time();
  gboolean ok = sl_pdf_import(in, pw, out, &prog, &rep, &e);
  g_print("import=%s pages=%d slides=%d pictures=%d flat=%d cut=%d fonts=%s ms=%ld\n", ok ? "ok" : "failed", rep.pages, rep.slides, rep.pictures, rep.flat,
          rep.cut, rep.fonts ? rep.fonts : "-", (long)((g_get_monotonic_time() - t0) / 1000));
  if (!ok) {
    g_print("error=%s\n", e ? e->message : "?");
    g_clear_error(&e);
    sl_pdf_report_clear(&rep);
    return 1;
  }
  sl_pdf_report_clear(&rep);
  SlPres *p = sl_pptx_read(out, &e);
  if (!p) {
    g_print("reread=failed %s\n", e ? e->message : "");
    g_clear_error(&e);
    return 1;
  }
  int shapes = 0, texts = 0, pics = 0;
  for (guint i = 0; i < p->slides->len; i++) {
    SlSlide *s = p->slides->pdata[i];
    for (int k = 0; k < s->n_shapes; k++) {
      shapes++;
      texts += s->shapes[k]->text != NULL;
      pics += s->shapes[k]->kind == SL_SHAPE_PIC;
    }
  }
  if (g_getenv("OD_PDFSL_DEBUG"))
    for (guint i = 0; i < p->slides->len; i++) {
      SlSlide *s = p->slides->pdata[i];
      g_printerr("reread %u: background %s\n", i + 1, s->bg.type == SL_FILL_IMAGE ? "picture" : s->bg.type == SL_FILL_SOLID ? "colour" : "none");
      for (int k = 0; k < s->n_shapes; k++) {
        SlShape *sh = s->shapes[k];
        if (!sh->text) {
          g_printerr("reread %u: %s %s %.1f,%.1f %.1fx%.1f fill=%d line=%.1f\n", i + 1, sh->kind == SL_SHAPE_PIC ? "picture" : "shape", sh->prst ? sh->prst : "-",
                     sh->x, sh->y, sh->w, sh->h, sh->fill.type, sh->line.width);
          continue;
        }
        double bb = 0;
        our_lines(p, sh, 0, &bb, NULL);
        char *tx = sl_text_plain(sh->text);
        g_printerr("reread %u: text%s rot=%.0f %.1f,%.1f %.1fx%.1f base %.2f pct %.3f: %.40s\n", i + 1, sh->fill.type ? "+fill" : "", sh->rot, sh->x, sh->y, sh->w, sh->h, bb, sh->text->paras[0].line_pct, tx);
        g_free(tx);
      }
    }
  g_print("reread=ok slides=%u shapes=%d texts=%d pictures=%d size=%.1fx%.1f\n", p->slides->len, shapes, texts, pics, p->width, p->height);
  if (dir && !gtk_init_check(NULL, NULL)) g_print("compare=needs a display\n");
  else if (dir) {
    g_mkdir_with_parents(dir, 0700);
    fz_context *ctx = fz_new_context(NULL, NULL, FZ_STORE_DEFAULT);
    fz_set_error_callback(ctx, quiet_errors, NULL);
    fz_set_warning_callback(ctx, quiet_errors, NULL);
    fz_document *doc = NULL;
    fz_var(doc);
    fz_try(ctx) {
      fz_register_document_handlers(ctx);
      doc = fz_open_document(ctx, in);
      if (fz_needs_password(ctx, doc)) fz_authenticate_password(ctx, doc, pw ? pw : "");
    } fz_catch(ctx) doc = NULL;
    double worst = 0, all = 0;
    for (guint i = 0; doc && i < p->slides->len; i++) {
      enum { PX = 960 };
      cairo_surface_t *a = page_surface(ctx, doc, i, p->width, p->height, PX);
      SlRenderOpts o = {.slide_number = i + 1};
      cairo_surface_t *b = sl_render_surface(p, p->slides->pdata[i], PX, &o);
      if (a && b) {
        char *png = g_strdup_printf("%s/cmp-%03u.png", dir, i + 1);
        double mean, bad;
        compare(a, b, png, &mean, &bad);
        g_print("page %u: diff=%.2f%% bad=%.2f%%\n", i + 1, mean, bad);
        worst = MAX(worst, bad);
        all += bad;
        g_free(png);
      }
      if (a) cairo_surface_destroy(a);
      if (b) cairo_surface_destroy(b);
    }
    if (p->slides->len) g_print("compare worst=%.2f%% mean=%.2f%%\n", worst, all / p->slides->len);
    fz_try(ctx) fz_drop_document(ctx, doc);
    fz_catch(ctx) {}
    fz_drop_context(ctx);
  }
  sl_pres_free(p);
  return 0;
}
