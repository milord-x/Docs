#include "pdf-edit.h"
#include "model.h"
#include "render.h"
#include "geom.h"
#include "corners.h"
#include "cutout.h"
#include "slides.h"
#include "../src-mupdf.h"
#include "../pdf-new.h"
#include <glib/gstdio.h>
#include <unistd.h>
#include "../hint.h"
#include "../i18n.h"
#include "../theme.h"
#include "../ui.h"
#include <cairo-pdf.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <string.h>

#define MAX_MODELS 40
#define TOL 0.3
#define MOVE_PX 4

typedef struct {
  char *key;
  GPtrArray *objs;
  char *missing;
} Model;

enum { D_NONE, D_PRESS, D_MOVE, D_SIZE, D_BAND, D_SCALE ,
       D_EDGE , D_TURN , D_CROP,
       D_CORNER  };

typedef struct { double x, y, w, h, rot; gboolean fh, fv; } Geo;

struct PdfObjects {
  PageView *pv;
  PSrc *src;
  MuSrc *mu;
  SlPres *pres;
  SlSlide *slide;
  GHashTable *models;
  GQueue lru;
  GHashTable *at;
  int hpage, hobj;
  int cpage, cobj;
  int drag, corner;
  double ax, ay;
  fz_rect live;
  Geo lg;
  Geo g0;
  gboolean shift;
  SlPdfObj *hide;
  GPtrArray *hide_more;
  int hide_page;
  SlShape *corner_live;
  int corner_k;
  gboolean corner_one;
  double corner_r0[SL_CORNERS_MAX], corner_p0, corner_now, corner_x, corner_y;
  GtkWidget *tv;
  int tpage, tobj;
  double tk;
  gboolean one_line;
  double tcenter, tright;
  GtkWidget *bar, *bar_replace, *bar_fill, *bar_line, *bar_width, *bar_tcolor, *bar_size, *bar_bold, *bar_italic, *bar_alpha;
  GtkWidget *bar_sep1, *bar_mask, *bar_dash, *bar_radius, *bar_font, *bar_under, *bar_align, *bar_list, *bar_spacing, *bar_shadow;
  GtkWidget *bar_arrange, *bar_table, *bar_crop, *bar_crop_done, *bar_crop_all, *bar_group, *bar_lock, *bar_dup, *bar_trash;
  GtkWidget *bar_cut, *bar_restore, *bar_out;
  SlCut *cut;
  int cut_page, cut_id;
  cairo_surface_t *cut_look;
  gboolean bar_sync;
  GPtrArray *clip;
  cairo_surface_t *look;
  guint reading, tv_idle, bar_idle;
  int tv_h;
  int tv_w;
  gboolean caret_pending;
  double caret_x, caret_y;
  guint caret_idle;
  GArray *sel;
  double mdx, mdy;
  struct ClipData *clip_data;
  double mk;
  int clip_page, clip_n;
  GPtrArray *mlooks;
  double guide_x, guide_y;
  int band_page;
  double bx, by;
  fz_rect band;
  int read_page;
  gboolean told;
  gboolean tv_styled;
  int was_group;
  gboolean dbl;
  double turn;
  gboolean dup;
  int dup_id, dup_page;
  double dup_dx, dup_dy;
  int at_page;
  double at_x, at_y;
  struct { int n; double a0, a1, b0, b1, at; } gap_x, gap_y;
  gboolean cropping;
  int crop_page, crop_id, crop_h;
  Geo crop_full, crop_full0;
  double crop_u[4], crop_u0[4], crop_x, crop_y;
  cairo_surface_t *crop_look;
  GtkWidget *pick;
  gboolean sampling;
  double pick_x, pick_y;
  GdkRGBA pick_c;
  int edge_c, edge_r;
};

static fz_context *CTX(PdfObjects *po) { return po->mu->ctx; }
static void doc_changed(PdfObjects *po, int page);

static gboolean mark_hit(const SlPdfObj *o, double x, double y, int c) {
  if (!o || !o->marks || x < o->box.x0 - 2 || x > o->box.x1 + 2 || y < o->box.y0 - 2 || y > o->box.y1 + 2) return FALSE;
  for (guint i = 0; i < o->marks->len; i++) {
    const SlPdfMark *m = &g_array_index(o->marks, SlPdfMark, i);
    if (fabs(m->x - x) < TOL && fabs(m->y - y) < TOL && (!m->c || c <= 0 || m->c == (gunichar)c)) return TRUE;
  }
  return FALSE;
}

static gboolean rect_near(fz_rect a, fz_rect b, double tol) {
  return fabs(a.x0 - b.x0) < tol && fabs(a.y0 - b.y0) < tol && fabs(a.x1 - b.x1) < tol && fabs(a.y1 - b.y1) < tol;
}

static gboolean rule_hit(const SlPdfObj *o, fz_rect r) {
  for (guint i = 0; o && o->rules && i < o->rules->len; i++)
    if (rect_near(g_array_index(o->rules, fz_rect, i), r, 1.0)) return TRUE;
  return FALSE;
}

static gboolean pic_hit(const SlPdfObj *o, fz_rect r) { return o && o->kind == SL_PDF_PICTURE && rect_near(o->box, r, 0.75); }

typedef struct {
  fz_device super;
  fz_device *out;
  fz_matrix inv;
  SlPdfObj *o;
  GPtrArray *more;
  fz_rect clip;
} Hide;

static gboolean h_mark(Hide *h, double x, double y, int c) {
  if (mark_hit(h->o, x, y, c)) return TRUE;
  for (guint i = 0; h->more && i < h->more->len; i++) if (mark_hit(h->more->pdata[i], x, y, c)) return TRUE;
  return FALSE;
}

static gboolean h_rule(Hide *h, fz_rect r) {
  if (rule_hit(h->o, r)) return TRUE;
  for (guint i = 0; h->more && i < h->more->len; i++) if (rule_hit(h->more->pdata[i], r)) return TRUE;
  return FALSE;
}

static gboolean h_any_rules(Hide *h) {
  if (h->o->rules && h->o->rules->len) return TRUE;
  for (guint i = 0; h->more && i < h->more->len; i++) {
    SlPdfObj *o = h->more->pdata[i];
    if (o->rules && o->rules->len) return TRUE;
  }
  return FALSE;
}

static gboolean h_pic(Hide *h, fz_rect r) {
  if (pic_hit(h->o, r)) return TRUE;
  for (guint i = 0; h->more && i < h->more->len; i++) if (pic_hit(h->more->pdata[i], r)) return TRUE;
  return FALSE;
}

static fz_text *text_without(fz_context *ctx, Hide *h, const fz_text *text, fz_matrix ctm) {
  int hits = 0;
  for (fz_text_span *sp = text->head; sp; sp = sp->next)
    for (int i = 0; i < sp->len; i++) {
      fz_matrix trm = sp->trm;
      trm.e = sp->items[i].x;
      trm.f = sp->items[i].y;
      fz_point p = fz_transform_point(fz_transform_point(fz_make_point(0, 0), fz_concat(trm, ctm)), h->inv);
      hits += h_mark(h, p.x, p.y, sp->items[i].ucs);
    }
  if (!hits) return NULL;
  fz_text *t = fz_new_text(ctx);
  fz_try(ctx) {
    for (fz_text_span *sp = text->head; sp; sp = sp->next)
      for (int i = 0; i < sp->len; i++) {
        const fz_text_item *it = &sp->items[i];
        fz_matrix trm = sp->trm;
        trm.e = it->x;
        trm.f = it->y;
        fz_point p = fz_transform_point(fz_transform_point(fz_make_point(0, 0), fz_concat(trm, ctm)), h->inv);
        if (h_mark(h, p.x, p.y, it->ucs)) continue;
        fz_show_glyph(ctx, t, sp->font, trm, it->gid, it->ucs, sp->wmode, sp->bidi_level, sp->markup_dir, sp->language);
      }
  } fz_catch(ctx) {
    fz_drop_text(ctx, t);
    fz_rethrow(ctx);
  }
  return t;
}

static void h_fill_text(fz_context *ctx, fz_device *dev, const fz_text *text, fz_matrix ctm, fz_colorspace *cs, const float *color, float alpha,
                        fz_color_params cp) {
  Hide *h = (Hide *)dev;
  fz_text *rest = text_without(ctx, h, text, ctm);
  if (!rest) { fz_fill_text(ctx, h->out, text, ctm, cs, color, alpha, cp); return; }
  fz_try(ctx) if (rest->head) fz_fill_text(ctx, h->out, rest, ctm, cs, color, alpha, cp);
  fz_always(ctx) fz_drop_text(ctx, rest);
  fz_catch(ctx) fz_rethrow(ctx);
}

static void h_stroke_text(fz_context *ctx, fz_device *dev, const fz_text *text, const fz_stroke_state *st, fz_matrix ctm, fz_colorspace *cs,
                          const float *color, float alpha, fz_color_params cp) {
  Hide *h = (Hide *)dev;
  fz_text *rest = text_without(ctx, h, text, ctm);
  if (!rest) { fz_stroke_text(ctx, h->out, text, st, ctm, cs, color, alpha, cp); return; }
  fz_try(ctx) if (rest->head) fz_stroke_text(ctx, h->out, rest, st, ctm, cs, color, alpha, cp);
  fz_always(ctx) fz_drop_text(ctx, rest);
  fz_catch(ctx) fz_rethrow(ctx);
}

static void h_fill_path(fz_context *ctx, fz_device *dev, const fz_path *path, int eo, fz_matrix ctm, fz_colorspace *cs, const float *color,
                        float alpha, fz_color_params cp) {
  Hide *h = (Hide *)dev;
  if (h_any_rules(h) && h_rule(h, fz_transform_rect(fz_bound_path(ctx, path, NULL, ctm), h->inv))) return;
  fz_fill_path(ctx, h->out, path, eo, ctm, cs, color, alpha, cp);
}

static void h_stroke_path(fz_context *ctx, fz_device *dev, const fz_path *path, const fz_stroke_state *st, fz_matrix ctm, fz_colorspace *cs,
                          const float *color, float alpha, fz_color_params cp) {
  Hide *h = (Hide *)dev;
  if (h_any_rules(h) && h_rule(h, fz_transform_rect(fz_bound_path(ctx, path, st, ctm), h->inv))) return;
  fz_stroke_path(ctx, h->out, path, st, ctm, cs, color, alpha, cp);
}

static void h_fill_image(fz_context *ctx, fz_device *dev, fz_image *img, fz_matrix ctm, float alpha, fz_color_params cp) {
  Hide *h = (Hide *)dev;
  fz_rect r = fz_transform_rect(fz_unit_rect, fz_concat(ctm, h->inv));
  if (h_pic(h, r) || (h_any_rules(h) && h_rule(h, r))) return;
  fz_fill_image(ctx, h->out, img, ctm, alpha, cp);
}

#define OUT (((Hide *)dev)->out)
static void h_clip_path(fz_context *ctx, fz_device *dev, const fz_path *p, int eo, fz_matrix m, fz_rect s) {
  ((Hide *)dev)->clip = fz_transform_rect(fz_bound_path(ctx, p, NULL, m), ((Hide *)dev)->inv);
  fz_clip_path(ctx, OUT, p, eo, m, s);
}
static void h_clip_stroke_path(fz_context *ctx, fz_device *dev, const fz_path *p, const fz_stroke_state *st, fz_matrix m, fz_rect s) {
  fz_clip_stroke_path(ctx, OUT, p, st, m, s);
}
static void h_clip_text(fz_context *ctx, fz_device *dev, const fz_text *t, fz_matrix m, fz_rect s) { fz_clip_text(ctx, OUT, t, m, s); }
static void h_clip_stroke_text(fz_context *ctx, fz_device *dev, const fz_text *t, const fz_stroke_state *st, fz_matrix m, fz_rect s) {
  fz_clip_stroke_text(ctx, OUT, t, st, m, s);
}
static void h_ignore_text(fz_context *ctx, fz_device *dev, const fz_text *t, fz_matrix m) { fz_ignore_text(ctx, OUT, t, m); }
static void h_fill_shade(fz_context *ctx, fz_device *dev, fz_shade *sh, fz_matrix m, float a, fz_color_params cp) {
  Hide *h = (Hide *)dev;
  if (h_any_rules(h) && h_rule(h, h->clip)) return;
  fz_fill_shade(ctx, OUT, sh, m, a, cp);
}
static void h_fill_image_mask(fz_context *ctx, fz_device *dev, fz_image *i, fz_matrix m, fz_colorspace *cs, const float *c, float a, fz_color_params cp) {
  Hide *h = (Hide *)dev;
  if (h_any_rules(h) && h_rule(h, fz_transform_rect(fz_unit_rect, fz_concat(m, h->inv)))) return;
  fz_fill_image_mask(ctx, OUT, i, m, cs, c, a, cp);
}
static void h_clip_image_mask(fz_context *ctx, fz_device *dev, fz_image *i, fz_matrix m, fz_rect s) { fz_clip_image_mask(ctx, OUT, i, m, s); }
static void h_pop_clip(fz_context *ctx, fz_device *dev) { fz_pop_clip(ctx, OUT); }
static void h_begin_mask(fz_context *ctx, fz_device *dev, fz_rect r, int lum, fz_colorspace *cs, const float *bc, fz_color_params cp) {
  fz_begin_mask(ctx, OUT, r, lum, cs, bc, cp);
}
static void h_end_mask(fz_context *ctx, fz_device *dev, fz_function *fn) { fz_end_mask_tr(ctx, OUT, fn); }
static void h_begin_group(fz_context *ctx, fz_device *dev, fz_rect r, fz_colorspace *cs, int iso, int ko, int blend, float a) {
  fz_begin_group(ctx, OUT, r, cs, iso, ko, blend, a);
}
static void h_end_group(fz_context *ctx, fz_device *dev) { fz_end_group(ctx, OUT); }
static int h_begin_tile(fz_context *ctx, fz_device *dev, fz_rect a, fz_rect v, float xs, float ys, fz_matrix m, int id, int doc_id) {
  return fz_begin_tile_tid(ctx, OUT, a, v, xs, ys, m, id, doc_id);
}
static void h_end_tile(fz_context *ctx, fz_device *dev) { fz_end_tile(ctx, OUT); }
static void h_render_flags(fz_context *ctx, fz_device *dev, int set, int clear) { fz_render_flags(ctx, OUT, set, clear); }
static void h_default_cs(fz_context *ctx, fz_device *dev, fz_default_colorspaces *d) { fz_set_default_colorspaces(ctx, OUT, d); }
static void h_begin_layer(fz_context *ctx, fz_device *dev, const char *n) { fz_begin_layer(ctx, OUT, n); }
static void h_end_layer(fz_context *ctx, fz_device *dev) { fz_end_layer(ctx, OUT); }
#undef OUT

static fz_device *hide_device(fz_context *ctx, fz_device *out, int page, fz_matrix ctm, void *data) {
  PdfObjects *po = data;
  if (!po->hide || page != po->hide_page) return NULL;
  Hide *h = fz_new_derived_device(ctx, Hide);
  h->out = out;
  h->inv = fz_invert_matrix(ctm);
  h->o = po->hide;
  h->more = po->hide_more;
  h->super.hints = out->hints;
  h->super.flags = out->flags;
  h->super.fill_path = h_fill_path;
  h->super.stroke_path = h_stroke_path;
  h->super.clip_path = h_clip_path;
  h->super.clip_stroke_path = h_clip_stroke_path;
  h->super.fill_text = h_fill_text;
  h->super.stroke_text = h_stroke_text;
  h->super.clip_text = h_clip_text;
  h->super.clip_stroke_text = h_clip_stroke_text;
  h->super.ignore_text = h_ignore_text;
  h->super.fill_shade = h_fill_shade;
  h->super.fill_image = h_fill_image;
  h->super.fill_image_mask = h_fill_image_mask;
  h->super.clip_image_mask = h_clip_image_mask;
  h->super.pop_clip = h_pop_clip;
  h->super.begin_mask = h_begin_mask;
  h->super.end_mask = h_end_mask;
  h->super.begin_group = h_begin_group;
  h->super.end_group = h_end_group;
  h->super.begin_tile = h_begin_tile;
  h->super.end_tile = h_end_tile;
  h->super.render_flags = h_render_flags;
  h->super.set_default_colorspaces = h_default_cs;
  h->super.begin_layer = h_begin_layer;
  h->super.end_layer = h_end_layer;
  return &h->super;
}

static void hide_clear(PdfObjects *po) {
  sl_pdf_obj_free(CTX(po), po->hide);
  po->hide = NULL;
  po->hide_page = -1;
  if (po->hide_more) {
    for (guint i = 0; i < po->hide_more->len; i++) sl_pdf_obj_free(CTX(po), po->hide_more->pdata[i]);
    g_clear_pointer(&po->hide_more, g_ptr_array_unref);
  }
}

static void hide_objects(PdfObjects *po, int page, const SlPdfObj *o, GPtrArray *more) {
  int was = po->hide ? po->hide_page : -1;
  g_mutex_lock(&po->src->lock);
  hide_clear(po);
  po->hide = o ? sl_pdf_obj_copy(CTX(po), o) : NULL;
  po->hide_page = o ? page : -1;
  if (o && more && more->len) {
    po->hide_more = g_ptr_array_new();
    for (guint i = 0; i < more->len; i++) if (more->pdata[i] != o) g_ptr_array_add(po->hide_more, sl_pdf_obj_copy(CTX(po), more->pdata[i]));
  }
  g_mutex_unlock(&po->src->lock);
  if (was >= 0) pv_page_now(po->pv, was);
  if (o && page != was) pv_page_now(po->pv, page);
}

static void hide_object(PdfObjects *po, int page, const SlPdfObj *o) { hide_objects(po, page, o, NULL); }

typedef struct {
  fz_device super;
  SlPdfObj *o;
  fz_rect clip;
} Coll;

static void collect_text(fz_context *ctx, Coll *c, const fz_text *text, const fz_stroke_state *st, fz_matrix ctm) {
  for (fz_text_span *sp = text->head; sp; sp = sp->next)
    for (int i = 0; i < sp->len; i++) {
      fz_matrix trm = sp->trm;
      trm.e = sp->items[i].x;
      trm.f = sp->items[i].y;
      fz_point p = fz_transform_point(fz_make_point(0, 0), fz_concat(trm, ctm));
      SlPdfMark m = {p.x, p.y, sp->items[i].ucs > 0 ? (gunichar)sp->items[i].ucs : 0};
      g_array_append_val(c->o->marks, m);
      c->o->box = fz_include_point_in_rect(c->o->box, p);
    }
  c->o->box = fz_union_rect(c->o->box, fz_bound_text(ctx, text, st, ctm));
}
static void c_fill_text(fz_context *ctx, fz_device *dev, const fz_text *t, fz_matrix m, fz_colorspace *cs, const float *c, float a, fz_color_params cp) {
  collect_text(ctx, (Coll *)dev, t, NULL, m);
}
static void c_stroke_text(fz_context *ctx, fz_device *dev, const fz_text *t, const fz_stroke_state *st, fz_matrix m, fz_colorspace *cs, const float *c,
                          float a, fz_color_params cp) {
  collect_text(ctx, (Coll *)dev, t, st, m);
}
static void c_fill_path(fz_context *ctx, fz_device *dev, const fz_path *p, int eo, fz_matrix m, fz_colorspace *cs, const float *c, float a, fz_color_params cp) {
  Coll *k = (Coll *)dev;
  fz_rect r = fz_bound_path(ctx, p, NULL, m);
  g_array_append_val(k->o->rules, r);
  k->o->box = fz_union_rect(k->o->box, r);
}
static void c_stroke_path(fz_context *ctx, fz_device *dev, const fz_path *p, const fz_stroke_state *st, fz_matrix m, fz_colorspace *cs, const float *c,
                          float a, fz_color_params cp) {
  Coll *k = (Coll *)dev;
  fz_rect r = fz_bound_path(ctx, p, st, m);
  g_array_append_val(k->o->rules, r);
  k->o->box = fz_union_rect(k->o->box, r);
}

#define LAYER_SEQ 1000000

static GVariant *v_color(SlColor c) { return g_variant_new("(dddd)", c.r, c.g, c.b, c.a); }

static SlColor color_in(GVariant *d, const char *key, SlColor def) {
  double r, g, b, a;
  return g_variant_lookup(d, key, "(dddd)", &r, &g, &b, &a) ? sl_rgba(CLAMP(r, 0, 1), CLAMP(g, 0, 1), CLAMP(b, 0, 1), CLAMP(a, 0, 1)) : def;
}

static double num_in(GVariant *d, const char *key, double def, double lo, double hi) {
  double v;
  return g_variant_lookup(d, key, "d", &v) && isfinite(v) ? CLAMP(v, lo, hi) : def;
}

static int int_in(GVariant *d, const char *key, int def, int lo, int hi) {
  gint32 v;
  return g_variant_lookup(d, key, "i", &v) ? CLAMP(v, lo, hi) : def;
}

static gboolean bool_in(GVariant *d, const char *key) {
  gboolean v = FALSE;
  return g_variant_lookup(d, key, "b", &v) && v;
}

static char *str_in(GVariant *d, const char *key) {
  char *s = NULL;
  return g_variant_lookup(d, key, "s", &s) ? s : NULL;
}

static GVariant *fill_save(const SlFill *f) {
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  gboolean grad = f->type == SL_FILL_GRAD && f->n_stops >= 2;
  g_variant_builder_add(&b, "{sv}", "t", g_variant_new_int32(grad ? 2 : f->type == SL_FILL_SOLID ? 1 : 0));
  if (grad) {
    GVariantBuilder st;
    g_variant_builder_init(&st, G_VARIANT_TYPE("a(ddddd)"));
    for (int i = 0; i < f->n_stops && i < 16; i++) g_variant_builder_add(&st, "(ddddd)", f->stops[i].pos, f->stops[i].c.r, f->stops[i].c.g, f->stops[i].c.b, f->stops[i].c.a);
    g_variant_builder_add(&b, "{sv}", "st", g_variant_builder_end(&st));
    g_variant_builder_add(&b, "{sv}", "an", g_variant_new_double(f->angle));
  }
  if (f->type == SL_FILL_SOLID) g_variant_builder_add(&b, "{sv}", "c", v_color(f->color));
  return g_variant_builder_end(&b);
}

static void fill_load(GVariant *d, SlFill *f) {
  sl_fill_clear(f);
  int t = d ? int_in(d, "t", 0, 0, 2) : 0;
  if (t == 1) sl_fill_solid(f, color_in(d, "c", sl_rgb(0)));
  GVariant *st = t == 2 ? g_variant_lookup_value(d, "st", G_VARIANT_TYPE("a(ddddd)")) : NULL;
  int n = st ? (int)MIN(g_variant_n_children(st), 16) : 0;
  if (n >= 2) {
    f->type = SL_FILL_GRAD;
    f->stops = g_new0(SlStop, n);
    f->n_stops = n;
    double last = 0;
    for (int i = 0; i < n; i++) {
      double p, c[4];
      g_variant_get_child(st, i, "(ddddd)", &p, &c[0], &c[1], &c[2], &c[3]);
      for (int k = 0; k < 4; k++) c[k] = isfinite(c[k]) ? CLAMP(c[k], 0, 1) : 1;
      last = isfinite(p) ? CLAMP(p, last, 1) : last;
      f->stops[i] = (SlStop){last, {c[0], c[1], c[2], c[3]}};
    }
    f->angle = num_in(d, "an", 0, -720, 720);
  }
  if (st) g_variant_unref(st);
}

static GVariant *run_save(const SlRun *r) {
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&b, "{sv}", "k", g_variant_new_int32(r->kind == SL_RUN_BREAK ? 1 : 0));
  g_variant_builder_add(&b, "{sv}", "s", g_variant_new_string(r->text && g_utf8_validate(r->text, -1, NULL) ? r->text : ""));
  g_variant_builder_add(&b, "{sv}", "z", g_variant_new_double(r->size));
  g_variant_builder_add(&b, "{sv}", "b", g_variant_new_boolean(r->bold));
  g_variant_builder_add(&b, "{sv}", "i", g_variant_new_boolean(r->italic));
  g_variant_builder_add(&b, "{sv}", "u", g_variant_new_boolean(r->underline));
  g_variant_builder_add(&b, "{sv}", "x", g_variant_new_boolean(r->strike));
  g_variant_builder_add(&b, "{sv}", "c", v_color(r->color));
  if (r->font && g_utf8_validate(r->font, -1, NULL)) g_variant_builder_add(&b, "{sv}", "f", g_variant_new_string(r->font));
  if (r->spacing) g_variant_builder_add(&b, "{sv}", "sp", g_variant_new_double(r->spacing));
  if (r->baseline) g_variant_builder_add(&b, "{sv}", "bl", g_variant_new_int32(r->baseline));
  if (r->caps) g_variant_builder_add(&b, "{sv}", "cp", g_variant_new_int32(r->caps));
  return g_variant_builder_end(&b);
}

static void run_load(GVariant *d, SlRun *r) {
  memset(r, 0, sizeof *r);
  r->kind = int_in(d, "k", 0, 0, 1) ? SL_RUN_BREAK : SL_RUN_TEXT;
  r->text = str_in(d, "s");
  if (!r->text) r->text = g_strdup("");
  r->size = num_in(d, "z", 12, 1, 4000);
  r->bold = bool_in(d, "b");
  r->italic = bool_in(d, "i");
  r->underline = bool_in(d, "u");
  r->strike = bool_in(d, "x");
  r->color = color_in(d, "c", sl_rgb(0));
  r->font = str_in(d, "f");
  r->spacing = num_in(d, "sp", 0, -100, 400);
  r->baseline = int_in(d, "bl", 0, -100, 100);
  r->caps = int_in(d, "cp", 0, 0, 2);
  r->dirty = SL_RUN_SIZE | SL_RUN_BOLD | SL_RUN_ITALIC | SL_RUN_COLOR | SL_RUN_FONT | SL_RUN_UNDERLINE | SL_RUN_STRIKE;
}

static GVariant *para_save(const SlPara *p) {
  GVariantBuilder b, runs;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_init(&runs, G_VARIANT_TYPE("av"));
  for (int i = 0; i < p->n_runs; i++)
    if (p->runs[i].kind == SL_RUN_TEXT || p->runs[i].kind == SL_RUN_BREAK) g_variant_builder_add(&runs, "v", run_save(&p->runs[i]));
  g_variant_builder_add(&b, "{sv}", "r", g_variant_builder_end(&runs));
  g_variant_builder_add(&b, "{sv}", "a", g_variant_new_int32(p->align));
  g_variant_builder_add(&b, "{sv}", "lp", g_variant_new_double(p->line_pct));
  g_variant_builder_add(&b, "{sv}", "lt", g_variant_new_double(p->line_pts));
  g_variant_builder_add(&b, "{sv}", "sb", g_variant_new_double(p->spc_bef));
  g_variant_builder_add(&b, "{sv}", "sa", g_variant_new_double(p->spc_aft));
  g_variant_builder_add(&b, "{sv}", "ml", g_variant_new_double(p->mar_l));
  g_variant_builder_add(&b, "{sv}", "in", g_variant_new_double(p->indent));
  g_variant_builder_add(&b, "{sv}", "lv", g_variant_new_int32(p->level));
  g_variant_builder_add(&b, "{sv}", "es", g_variant_new_double(p->end_size));
  g_variant_builder_add(&b, "{sv}", "bu", g_variant_new_int32(p->bullet));
  if (p->bu_char && g_utf8_validate(p->bu_char, -1, NULL)) g_variant_builder_add(&b, "{sv}", "bc", g_variant_new_string(p->bu_char));
  if (p->bu_font && g_utf8_validate(p->bu_font, -1, NULL)) g_variant_builder_add(&b, "{sv}", "bf", g_variant_new_string(p->bu_font));
  if (p->bu_has_color) g_variant_builder_add(&b, "{sv}", "bk", v_color(p->bu_color));
  g_variant_builder_add(&b, "{sv}", "bz", g_variant_new_double(p->bu_size));
  g_variant_builder_add(&b, "{sv}", "bs", g_variant_new_int32(p->bu_scheme));
  g_variant_builder_add(&b, "{sv}", "bn", g_variant_new_int32(p->bu_start));
  return g_variant_builder_end(&b);
}

static void para_load(GVariant *d, SlPara *p) {
  GVariant *runs = g_variant_lookup_value(d, "r", G_VARIANT_TYPE("av"));
  for (gsize i = 0; runs && i < g_variant_n_children(runs) && i < 4000; i++) {
    GVariant *v = g_variant_get_child_value(runs, i), *rd = g_variant_get_variant(v);
    if (g_variant_is_of_type(rd, G_VARIANT_TYPE_VARDICT)) {
      p->runs = g_renew(SlRun, p->runs, p->n_runs + 1);
      run_load(rd, &p->runs[p->n_runs++]);
    }
    g_variant_unref(rd);
    g_variant_unref(v);
  }
  if (runs) g_variant_unref(runs);
  p->align = int_in(d, "a", 0, 0, 3);
  p->line_pct = num_in(d, "lp", 0, 0, 10);
  p->line_pts = num_in(d, "lt", 0, 0, 2000);
  p->spc_bef = num_in(d, "sb", 0, 0, 2000);
  p->spc_aft = num_in(d, "sa", 0, 0, 2000);
  p->mar_l = num_in(d, "ml", 0, 0, 2000);
  p->indent = num_in(d, "in", 0, -2000, 2000);
  p->level = int_in(d, "lv", 0, 0, 8);
  p->end_size = num_in(d, "es", 12, 1, 4000);
  p->bullet = int_in(d, "bu", 0, 0, 2);
  p->bu_char = str_in(d, "bc");
  p->bu_font = str_in(d, "bf");
  GVariant *bk = g_variant_lookup_value(d, "bk", G_VARIANT_TYPE("(dddd)"));
  p->bu_has_color = bk != NULL;
  if (bk) g_variant_unref(bk);
  if (p->bu_has_color) p->bu_color = color_in(d, "bk", sl_rgb(0));
  p->bu_size = num_in(d, "bz", 1, 0.1, 10);
  p->bu_scheme = int_in(d, "bs", 0, 0, SL_NUM_ROMAN_UC_PERIOD);
  p->bu_start = int_in(d, "bn", 1, 1, 100000);
  p->align_dirty = p->bullet_dirty = p->spacing_dirty = TRUE;
}

static GVariant *text_save(const SlText *t) {
  GVariantBuilder b, paras;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_init(&paras, G_VARIANT_TYPE("av"));
  for (int i = 0; i < t->n_paras; i++) g_variant_builder_add(&paras, "v", para_save(&t->paras[i]));
  g_variant_builder_add(&b, "{sv}", "p", g_variant_builder_end(&paras));
  g_variant_builder_add(&b, "{sv}", "in", g_variant_new("(dddd)", t->ins_l, t->ins_t, t->ins_r, t->ins_b));
  g_variant_builder_add(&b, "{sv}", "an", g_variant_new_int32(t->anchor));
  g_variant_builder_add(&b, "{sv}", "wr", g_variant_new_boolean(t->wrap));
  g_variant_builder_add(&b, "{sv}", "af", g_variant_new_int32(t->autofit));
  return g_variant_builder_end(&b);
}

static SlText *text_load(GVariant *d) {
  SlText *t = sl_text_new();
  GVariant *paras = g_variant_lookup_value(d, "p", G_VARIANT_TYPE("av"));
  for (gsize i = 0; paras && i < g_variant_n_children(paras) && i < 4000; i++) {
    GVariant *v = g_variant_get_child_value(paras, i), *pd = g_variant_get_variant(v);
    if (g_variant_is_of_type(pd, G_VARIANT_TYPE_VARDICT)) para_load(pd, sl_text_add_para(t));
    g_variant_unref(pd);
    g_variant_unref(v);
  }
  if (paras) g_variant_unref(paras);
  double l, tp, r, bt;
  if (g_variant_lookup(d, "in", "(dddd)", &l, &tp, &r, &bt)) {
    t->ins_l = CLAMP(l, 0, 500); t->ins_t = CLAMP(tp, 0, 500); t->ins_r = CLAMP(r, 0, 500); t->ins_b = CLAMP(bt, 0, 500);
  }
  t->anchor = int_in(d, "an", 0, 0, 2);
  gboolean wr = TRUE;
  if (g_variant_lookup(d, "wr", "b", &wr)) t->wrap = wr;
  t->autofit = int_in(d, "af", 0, 0, 2);
  t->anchor_dirty = t->fit_dirty = TRUE;
  if (!t->n_paras) sl_text_add_para(t)->end_size = 12;
  return t;
}

static GVariant *shape_save(const SlShape *sh) {
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&b, "{sv}", "k", g_variant_new_int32(sh->kind == SL_SHAPE_PIC ? 1 : 0));
  g_variant_builder_add(&b, "{sv}", "g", g_variant_new("(ddddd)", sh->x, sh->y, sh->w, sh->h, sh->rot));
  g_variant_builder_add(&b, "{sv}", "fh", g_variant_new_boolean(sh->flip_h));
  g_variant_builder_add(&b, "{sv}", "fv", g_variant_new_boolean(sh->flip_v));
  if (sh->prst) g_variant_builder_add(&b, "{sv}", "pr", g_variant_new_string(sh->prst));
  GVariantBuilder adj;
  g_variant_builder_init(&adj, G_VARIANT_TYPE("ad"));
  for (int i = 0; i < 8; i++) g_variant_builder_add(&adj, "d", isnan(sh->adj[i]) ? -1e30 : sh->adj[i]);
  g_variant_builder_add(&b, "{sv}", "aj", g_variant_builder_end(&adj));
  if (sl_corners_own(sh)) {
    GVariantBuilder cr;
    g_variant_builder_init(&cr, G_VARIANT_TYPE("ad"));
    for (int i = 0; i < SL_CORNERS_MAX; i++) g_variant_builder_add(&cr, "d", sh->corner[i]);
    g_variant_builder_add(&b, "{sv}", "cr", g_variant_builder_end(&cr));
  }
  g_variant_builder_add(&b, "{sv}", "il", g_variant_new_boolean(sh->is_line));
  g_variant_builder_add(&b, "{sv}", "fi", fill_save(&sh->fill));
  GVariantBuilder ln;
  g_variant_builder_init(&ln, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&ln, "{sv}", "f", fill_save(&sh->line.fill));
  g_variant_builder_add(&ln, "{sv}", "w", g_variant_new_double(sh->line.width));
  g_variant_builder_add(&ln, "{sv}", "d", g_variant_new_int32(sh->line.dash));
  g_variant_builder_add(&ln, "{sv}", "h", g_variant_new_int32(sh->line.head));
  g_variant_builder_add(&ln, "{sv}", "t", g_variant_new_int32(sh->line.tail));
  g_variant_builder_add(&ln, "{sv}", "hs", g_variant_new_int32(sh->line.head_size));
  g_variant_builder_add(&ln, "{sv}", "ts", g_variant_new_int32(sh->line.tail_size));
  g_variant_builder_add(&b, "{sv}", "ln", g_variant_builder_end(&ln));
  if (sh->shadow.on) {
    GVariantBuilder sd;
    g_variant_builder_init(&sd, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&sd, "{sv}", "c", v_color(sh->shadow.color));
    g_variant_builder_add(&sd, "{sv}", "b", g_variant_new_double(sh->shadow.blur));
    g_variant_builder_add(&sd, "{sv}", "d", g_variant_new_double(sh->shadow.dist));
    g_variant_builder_add(&sd, "{sv}", "a", g_variant_new_double(sh->shadow.dir));
    g_variant_builder_add(&b, "{sv}", "sh", g_variant_builder_end(&sd));
  }
  if (sh->text) g_variant_builder_add(&b, "{sv}", "tx", text_save(sh->text));
  return g_variant_builder_end(&b);
}

static SlShape *shape_load(GVariant *d) {
  SlShape *sh = sl_shape_new(int_in(d, "k", 0, 0, 1) ? SL_SHAPE_PIC : SL_SHAPE_SP);
  double x, y, w, h, r;
  if (!g_variant_lookup(d, "g", "(ddddd)", &x, &y, &w, &h, &r) || !isfinite(x + y + w + h + r)) { sl_shape_free(sh); return NULL; }
  sh->x = CLAMP(x, -1e5, 1e5); sh->y = CLAMP(y, -1e5, 1e5);
  sh->w = CLAMP(w, 0, 1e5); sh->h = CLAMP(h, 0, 1e5);
  sh->rot = fmod(r, 360);
  sh->flip_h = bool_in(d, "fh");
  sh->flip_v = bool_in(d, "fv");
  sh->prst = str_in(d, "pr");
  GVariant *adj = g_variant_lookup_value(d, "aj", G_VARIANT_TYPE("ad"));
  for (gsize i = 0; adj && i < 8 && i < g_variant_n_children(adj); i++) {
    double v;
    g_variant_get_child(adj, i, "d", &v);
    sh->adj[i] = v < -1e29 || !isfinite(v) ? NAN : CLAMP(v, -1e7, 1e7);
  }
  if (adj) g_variant_unref(adj);
  GVariant *cr = g_variant_lookup_value(d, "cr", G_VARIANT_TYPE("ad"));
  for (gsize i = 0; cr && i < SL_CORNERS_MAX && i < g_variant_n_children(cr); i++) {
    double v;
    g_variant_get_child(cr, i, "d", &v);
    sh->corner[i] = isfinite(v) ? (float)CLAMP(v, 0, 10000) : 0;
  }
  if (cr) g_variant_unref(cr);
  sh->is_line = bool_in(d, "il");
  GVariant *f = g_variant_lookup_value(d, "fi", G_VARIANT_TYPE_VARDICT);
  fill_load(f, &sh->fill);
  if (f) g_variant_unref(f);
  GVariant *ln = g_variant_lookup_value(d, "ln", G_VARIANT_TYPE_VARDICT);
  if (ln) {
    GVariant *lf = g_variant_lookup_value(ln, "f", G_VARIANT_TYPE_VARDICT);
    fill_load(lf, &sh->line.fill);
    if (lf) g_variant_unref(lf);
    sh->line.width = num_in(ln, "w", 0, 0, 500);
    sh->line.dash = int_in(ln, "d", 0, 0, 4);
    sh->line.head = int_in(ln, "h", 0, 0, SL_ARROW_DIAMOND);
    sh->line.tail = int_in(ln, "t", 0, 0, SL_ARROW_DIAMOND);
    sh->line.head_size = int_in(ln, "hs", 1, 0, 2);
    sh->line.tail_size = int_in(ln, "ts", 1, 0, 2);
    g_variant_unref(ln);
  }
  GVariant *sd = g_variant_lookup_value(d, "sh", G_VARIANT_TYPE_VARDICT);
  if (sd) {
    sh->shadow.on = TRUE;
    sh->shadow.color = color_in(sd, "c", sl_rgba(0, 0, 0, .35));
    sh->shadow.blur = num_in(sd, "b", 8, 0, 200);
    sh->shadow.dist = num_in(sd, "d", 4, 0, 200);
    sh->shadow.dir = num_in(sd, "a", 90, -720, 720);
    sh->shadow.sx = sh->shadow.sy = 1;
    g_variant_unref(sd);
  }
  GVariant *tx = g_variant_lookup_value(d, "tx", G_VARIANT_TYPE_VARDICT);
  if (tx) {
    sh->text = text_load(tx);
    g_variant_unref(tx);
  }
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_FILL | SL_DIRTY_LINE | (sh->text ? SL_DIRTY_TEXT : 0);
  return sh;
}

static char *obj_save(const SlPdfObj *o) {
  GVariantBuilder b;
  g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
  g_variant_builder_add(&b, "{sv}", "v", g_variant_new_int32(1));
  g_variant_builder_add(&b, "{sv}", "kind", g_variant_new_int32(o->kind));
  g_variant_builder_add(&b, "{sv}", "alpha", g_variant_new_double(o->alpha > 0 ? o->alpha : 1));
  if (o->shape) g_variant_builder_add(&b, "{sv}", "shape", shape_save(o->shape));
  if (o->group) g_variant_builder_add(&b, "{sv}", "grp", g_variant_new_int32(o->group));
  if (o->lock) g_variant_builder_add(&b, "{sv}", "lk", g_variant_new_boolean(TRUE));
  if (o->mask) g_variant_builder_add(&b, "{sv}", "mask", g_variant_new_int32(o->mask));
  if (o->crop.x1 > o->crop.x0) g_variant_builder_add(&b, "{sv}", "cr", g_variant_new("(dddd)", o->crop.x0, o->crop.y0, o->crop.x1, o->crop.y1));
  if (o->svg) g_variant_builder_add(&b, "{sv}", "svg", g_variant_new_string(o->svg));
  if (o->raw)
    g_variant_builder_add(&b, "{sv}", "um", g_variant_new("(dddddd)", o->um.a, o->um.b, o->um.c, o->um.d, o->um.e, o->um.f));
  GVariant *v = g_variant_ref_sink(g_variant_builder_end(&b));
  char *s = g_variant_print(v, FALSE);
  g_variant_unref(v);
  return s;
}

static gboolean shaped(const SlShape *sh);
static void frame_set(SlPdfObj *o, const char *prst);

static SlPdfObj *obj_load(const char *text, size_t n) {
  if (!text || n > 8 * 1024 * 1024) return NULL;
  char *s = g_strndup(text, n);
  GVariant *v = g_utf8_validate(s, -1, NULL) ? g_variant_parse(G_VARIANT_TYPE_VARDICT, s, NULL, NULL, NULL) : NULL;
  g_free(s);
  if (!v) return NULL;
  g_variant_ref_sink(v);
  SlPdfObj *o = NULL;
  GVariant *sd = g_variant_lookup_value(v, "shape", G_VARIANT_TYPE_VARDICT);
  SlShape *sh = sd ? shape_load(sd) : NULL;
  if (sd) g_variant_unref(sd);
  int kind = int_in(v, "kind", -1, -1, SL_PDF_SHAPE);
  if (sh && kind >= 0 && (kind != SL_PDF_TEXT || sh->text)) {
    o = g_new0(SlPdfObj, 1);
    o->kind = kind;
    o->shape = sh;
    o->alpha = num_in(v, "alpha", 1, 0, 1);
    o->group = int_in(v, "grp", 0, 0, G_MAXINT32);
    o->lock = bool_in(v, "lk");
    o->mask = int_in(v, "mask", 0, 0, 3);
    if (kind == SL_PDF_PICTURE && o->mask && !shaped(sh)) frame_set(o, o->mask == 2 ? "ellipse" : o->mask == 1 ? "roundRect" : NULL);
    o->svg = str_in(v, "svg");
    if (o->svg && (strlen(o->svg) > 256 * 1024 || kind != SL_PDF_SHAPE)) g_clear_pointer(&o->svg, g_free);
    double m[6];
    if (kind == SL_PDF_PICTURE && g_variant_lookup(v, "cr", "(dddd)", &m[0], &m[1], &m[2], &m[3]) && isfinite(m[0] + m[1] + m[2] + m[3])) {
      fz_rect c = fz_make_rect(CLAMP(m[0], 0, 1), CLAMP(m[1], 0, 1), CLAMP(m[2], 0, 1), CLAMP(m[3], 0, 1));
      if (c.x1 - c.x0 > .002 && c.y1 - c.y0 > .002) o->crop = c;
    }
    if (kind == SL_PDF_PICTURE && g_variant_lookup(v, "um", "(dddddd)", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) &&
        isfinite(m[0] + m[1] + m[2] + m[3] + m[4] + m[5]) && fabs(m[0] * m[3] - m[1] * m[2]) > 1e-12) {
      o->raw = TRUE;
      o->um = fz_make_matrix(m[0], m[1], m[2], m[3], m[4], m[5]);
    }
    o->marks = g_array_new(FALSE, FALSE, sizeof(SlPdfMark));
    o->rules = g_array_new(FALSE, FALSE, sizeof(fz_rect));
  } else if (sh) sl_shape_free(sh);
  g_variant_unref(v);
  return o;
}

static void geo_point(const Geo *g, double lx, double ly, double *px, double *py) {
  double a = g->rot * G_PI / 180, c = cos(a), s = sin(a);
  *px = g->x + g->w / 2 + lx * c - ly * s;
  *py = g->y + g->h / 2 + lx * s + ly * c;
}

static void geo_local(const Geo *g, double px, double py, double *lx, double *ly) {
  double a = g->rot * G_PI / 180, c = cos(a), s = sin(a), dx = px - g->x - g->w / 2, dy = py - g->y - g->h / 2;
  *lx = dx * c + dy * s;
  *ly = -dx * s + dy * c;
}

static fz_rect geo_bounds(const Geo *g) {
  fz_rect r = fz_empty_rect;
  const double sx[] = {-1, 1, 1, -1}, sy[] = {-1, -1, 1, 1};
  for (int i = 0; i < 4; i++) {
    double x, y;
    geo_point(g, sx[i] * g->w / 2, sy[i] * g->h / 2, &x, &y);
    r = fz_include_point_in_rect(r, fz_make_point(x, y));
  }
  return r;
}

static Geo geo_of_shape(const SlShape *sh) { return (Geo){sh->x, sh->y, sh->w, sh->h, sh->rot, sh->flip_h, sh->flip_v}; }

static void geo_to_shape(const Geo *g, SlShape *sh) {
  sh->x = g->x; sh->y = g->y; sh->w = g->w; sh->h = g->h; sh->rot = g->rot; sh->flip_h = g->fh; sh->flip_v = g->fv;
  sh->dirty |= SL_DIRTY_XFRM;
}

static gboolean cropped(const SlPdfObj *o) { return o->kind == SL_PDF_PICTURE && !o->raw && o->image && o->crop.x1 > o->crop.x0; }

static gboolean shaped(const SlShape *sh) { return sh && ((sh->prst && strcmp(sh->prst, "rect")) || sh->geom_src || sl_corners_own(sh)); }

static gboolean framed(const SlPdfObj *o) { return o->kind == SL_PDF_PICTURE && !o->raw && o->image && (o->mask || shaped(o->shape)); }

static void frame_set(SlPdfObj *o, const char *prst) {
  if (!o->shape) return;
  g_free(o->shape->prst);
  o->shape->prst = prst && strcmp(prst, "rect") ? g_strdup(prst) : NULL;
  for (int i = 0; i < 8; i++) o->shape->adj[i] = NAN;
  if (o->shape->prst && !strcmp(o->shape->prst, "roundRect")) o->shape->adj[0] = 15000;
  g_clear_pointer(&o->shape->geom_src, g_free);
  memset(o->shape->corner, 0, sizeof o->shape->corner);
  o->shape->dirty |= SL_DIRTY_GEOM;
  o->mask = !o->shape->prst ? 0 : !strcmp(o->shape->prst, "roundRect") ? 1 : !strcmp(o->shape->prst, "ellipse") ? 2 : 3;
}

static Geo picture_geo(const SlPdfObj *o, const Geo *g) {
  if ((!framed(o) && !cropped(o)) || o->raw || !o->image || o->image->w < 1 || o->image->h < 1) return *g;
  fz_rect c = cropped(o) ? o->crop : fz_unit_rect;
  double cw = c.x1 - c.x0, ch = c.y1 - c.y0, w = g->w / cw, h = g->h / ch, x, y;
  if (framed(o)) {
    double k = MAX(g->w / (o->image->w * cw), g->h / (o->image->h * ch));
    w = o->image->w * k;
    h = o->image->h * k;
  }
  double dx = (.5 - (c.x0 + c.x1) / 2) * w, dy = (.5 - (c.y0 + c.y1) / 2) * h;
  geo_point(g, g->fh ? -dx : dx, g->fv ? -dy : dy, &x, &y);
  return (Geo){x - w / 2, y - h / 2, w, h, g->rot, g->fh, g->fv};
}

static Geo geo_of_ctm(fz_matrix m) {
  double w = hypot(m.a, m.b), h = hypot(m.c, m.d);
  gboolean mirror = m.a * m.d - m.b * m.c < 0;
  double rot = atan2(m.b, m.a) * 180 / G_PI;
  fz_point c = fz_transform_point(fz_make_point(.5, .5), m);
  Geo g = {c.x - w / 2, c.y - h / 2, w, h, rot, FALSE, mirror};
  if (mirror && fabs(rot) > 90) { g.rot = rot - 180 * (rot > 0 ? 1 : -1); g.fv = FALSE; g.fh = TRUE; }
  return g;
}

static fz_matrix ctm_of_geo(const Geo *g) {
  fz_matrix m = fz_scale(MAX(g->w, 0.01), MAX(g->h, 0.01));
  m = fz_concat(m, fz_translate(-g->w / 2, -g->h / 2));
  m = fz_concat(m, fz_scale(g->fh ? -1 : 1, g->fv ? -1 : 1));
  m = fz_concat(m, fz_rotate(g->rot));
  return fz_concat(m, fz_translate(g->x + g->w / 2, g->y + g->h / 2));
}

static Geo geo_of(const SlPdfObj *o) {
  if (o->shape && (o->kind != SL_PDF_PICTURE || o->id)) return geo_of_shape(o->shape);
  if (o->kind == SL_PDF_PICTURE) return geo_of_ctm(o->ctm);
  return (Geo){o->box.x0, o->box.y0, o->box.x1 - o->box.x0, o->box.y1 - o->box.y0, 0, FALSE, FALSE};
}

static gboolean free_form(const SlPdfObj *o) { return o && (o->kind == SL_PDF_SHAPE || o->kind == SL_PDF_PICTURE); }
static gboolean is_line(const SlPdfObj *o) { return o && o->kind == SL_PDF_SHAPE && o->shape && o->shape->is_line; }

static void line_ends(const Geo *g, double *x0, double *y0, double *x1, double *y1) {
  *x0 = g->fh ? g->x + g->w : g->x;
  *y0 = g->fv ? g->y + g->h : g->y;
  *x1 = g->fh ? g->x : g->x + g->w;
  *y1 = g->fv ? g->y : g->y + g->h;
}

static Geo geo_of_ends(double x0, double y0, double x1, double y1) {
  return (Geo){MIN(x0, x1), MIN(y0, y1), fabs(x1 - x0), fabs(y1 - y0), 0, x0 > x1, y0 > y1};
}

static gboolean flagged(fz_context *ctx, pdf_obj *o, const char *key) { return pdf_is_stream(ctx, o) && pdf_dict_gets(ctx, o, key) != NULL; }

static pdf_obj *layer_of(fz_context *ctx, pdf_page *pp) {
  pdf_obj *c = pdf_dict_get(ctx, pp->obj, PDF_NAME(Contents));
  for (int i = 0; pdf_is_array(ctx, c) && i < pdf_array_len(ctx, c); i++)
    if (flagged(ctx, pdf_array_get(ctx, c, i), "DocsLayer")) return pdf_array_get(ctx, c, i);
  return NULL;
}

static pdf_obj *own_contents(fz_context *ctx, pdf_document *doc, pdf_page *pp) {
  pdf_obj *c = pdf_dict_get(ctx, pp->obj, PDF_NAME(Contents)), *a = pdf_new_array(ctx, doc, 4);
  if (pdf_is_array(ctx, c)) {
    for (int i = 0; i < pdf_array_len(ctx, c); i++) {
      pdf_obj *s = pdf_array_get(ctx, c, i);
      if (pdf_is_stream(ctx, s) && !flagged(ctx, s, "DocsLayer") && !flagged(ctx, s, "DocsWrap") && !flagged(ctx, s, "DocsBack")) pdf_array_push(ctx, a, s);
    }
  } else if (pdf_is_stream(ctx, c)) pdf_array_push(ctx, a, c);
  return a;
}

static pdf_obj *flagged_stream(fz_context *ctx, pdf_document *doc, const char *text, const char *flag) {
  fz_buffer *b = fz_new_buffer_from_copied_data(ctx, (const unsigned char *)text, strlen(text));
  pdf_obj *d = NULL, *s = NULL;
  fz_var(d);
  fz_try(ctx) {
    d = pdf_new_dict(ctx, doc, 2);
    pdf_dict_puts(ctx, d, flag, PDF_TRUE);
    s = pdf_add_stream(ctx, doc, b, d, 0);
  } fz_always(ctx) {
    fz_drop_buffer(ctx, b);
    pdf_drop_obj(ctx, d);
  } fz_catch(ctx) fz_rethrow(ctx);
  return s;
}

static pdf_obj *back_of(fz_context *ctx, pdf_page *pp) {
  pdf_obj *c = pdf_dict_get(ctx, pp->obj, PDF_NAME(Contents));
  for (int i = 0; pdf_is_array(ctx, c) && i < pdf_array_len(ctx, c); i++)
    if (flagged(ctx, pdf_array_get(ctx, c, i), "DocsBack")) return pdf_array_get(ctx, c, i);
  return NULL;
}

static void put_back(fz_context *ctx, pdf_document *doc, pdf_page *pp, pdf_obj *back) {
  if (!back || back_of(ctx, pp)) return;
  pdf_obj *c = pdf_dict_get(ctx, pp->obj, PDF_NAME(Contents)), *a = pdf_new_array(ctx, doc, 4);
  fz_try(ctx) {
    pdf_array_push(ctx, a, back);
    if (pdf_is_array(ctx, c)) for (int i = 0; i < pdf_array_len(ctx, c); i++) pdf_array_push(ctx, a, pdf_array_get(ctx, c, i));
    else if (pdf_is_stream(ctx, c)) pdf_array_push(ctx, a, c);
    pdf_dict_put(ctx, pp->obj, PDF_NAME(Contents), a);
  } fz_always(ctx) pdf_drop_obj(ctx, a);
  fz_catch(ctx) fz_rethrow(ctx);
}

static void set_layer(fz_context *ctx, pdf_document *doc, pdf_page *pp, const char *ops) {
  pdf_obj *layer = layer_of(ctx, pp);
  if (layer) {
    fz_buffer *b = fz_new_buffer_from_copied_data(ctx, (const unsigned char *)ops, strlen(ops));
    fz_try(ctx) pdf_update_stream(ctx, doc, layer, b, 0);
    fz_always(ctx) fz_drop_buffer(ctx, b);
    fz_catch(ctx) fz_rethrow(ctx);
    return;
  }
  pdf_obj *own = own_contents(ctx, doc, pp), *a = NULL, *back = back_of(ctx, pp);
  fz_var(a);
  fz_try(ctx) {
    a = pdf_new_array(ctx, doc, pdf_array_len(ctx, own) + 4);
    if (back) pdf_array_push(ctx, a, back);
    if (pdf_array_len(ctx, own)) {
      pdf_array_push_drop(ctx, a, flagged_stream(ctx, doc, "q\n", "DocsWrap"));
      for (int i = 0; i < pdf_array_len(ctx, own); i++) pdf_array_push(ctx, a, pdf_array_get(ctx, own, i));
      pdf_array_push_drop(ctx, a, flagged_stream(ctx, doc, "\nQ\n", "DocsWrap"));
    }
    pdf_array_push_drop(ctx, a, flagged_stream(ctx, doc, ops, "DocsLayer"));
    pdf_dict_put(ctx, pp->obj, PDF_NAME(Contents), a);
  } fz_always(ctx) {
    pdf_drop_obj(ctx, a);
    pdf_drop_obj(ctx, own);
  } fz_catch(ctx) fz_rethrow(ctx);
}

static GPtrArray *layer_names(fz_context *ctx, pdf_obj *layer) {
  GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
  fz_buffer *b = pdf_load_stream(ctx, layer);
  unsigned char *d;
  size_t n = fz_buffer_storage(ctx, b, &d);
  for (size_t i = 0; i < n; i++) {
    if (d[i] != '/') continue;
    size_t k = i + 1;
    while (k < n && !strchr(" \t\r\n/[]()<>{}%", d[k])) k++;
    size_t e = k;
    while (e < n && strchr(" \t\r\n", d[e])) e++;
    if (e + 1 < n && d[e] == 'D' && d[e + 1] == 'o' && k - i - 1 < 15 && names->len < 20000) g_ptr_array_add(names, g_strndup((const char *)d + i + 1, k - i - 1));
    i = k - 1;
  }
  fz_drop_buffer(ctx, b);
  return names;
}

static int new_id(void) { return g_random_int_range(1, G_MAXINT32); }

static void c_clip_path(fz_context *ctx, fz_device *dev, const fz_path *p, int eo, fz_matrix m, fz_rect s) { ((Coll *)dev)->clip = fz_bound_path(ctx, p, NULL, m); }
static void c_fill_shade(fz_context *ctx, fz_device *dev, fz_shade *sh, fz_matrix m, float a, fz_color_params cp) {
  g_array_append_val(((Coll *)dev)->o->rules, ((Coll *)dev)->clip);
}

static void c_fill_image(fz_context *ctx, fz_device *dev, fz_image *img, fz_matrix m, float a, fz_color_params cp) {
  fz_rect r = fz_transform_rect(fz_unit_rect, m);
  g_array_append_val(((Coll *)dev)->o->rules, r);
}
static void c_fill_image_mask(fz_context *ctx, fz_device *dev, fz_image *img, fz_matrix m, fz_colorspace *cs, const float *c, float a, fz_color_params cp) {
  c_fill_image(ctx, dev, img, m, a, cp);
}

static fz_device *coll_new(fz_context *ctx, SlPdfObj *o) {
  Coll *c = fz_new_derived_device(ctx, Coll);
  c->o = o;
  c->super.fill_text = c_fill_text;
  c->super.stroke_text = c_stroke_text;
  c->super.fill_path = c_fill_path;
  c->super.stroke_path = c_stroke_path;
  c->super.clip_path = c_clip_path;
  c->super.fill_shade = c_fill_shade;
  c->super.fill_image = c_fill_image;
  c->super.fill_image_mask = c_fill_image_mask;
  return &c->super;
}

static void collect_form(fz_context *ctx, pdf_document *doc, pdf_obj *form, fz_matrix ctm, SlPdfObj *o) {
  fz_device *dev = coll_new(ctx, o);
  pdf_processor *proc = NULL;
  fz_var(proc);
  fz_try(ctx) {
    proc = pdf_new_run_processor(ctx, doc, dev, ctm, -1, "View", NULL, NULL, NULL, NULL, NULL);
    pdf_process_contents(ctx, proc, doc, pdf_dict_get(ctx, form, PDF_NAME(Resources)), form, NULL, NULL);
    pdf_close_processor(ctx, proc);
    fz_close_device(ctx, dev);
  } fz_always(ctx) {
    pdf_drop_processor(ctx, proc);
    fz_drop_device(ctx, dev);
  } fz_catch(ctx) fz_rethrow(ctx);
}

static SlPdfObj *raw_form(fz_context *ctx, pdf_obj *f, fz_matrix shown) {
  SlPdfObj *o = g_new0(SlPdfObj, 1);
  o->kind = SL_PDF_PICTURE;
  o->raw = TRUE;
  o->alpha = 1;
  o->image_num = pdf_to_num(ctx, f);
  fz_rect r = fz_transform_rect(pdf_dict_get_rect(ctx, f, PDF_NAME(BBox)), fz_concat(pdf_dict_get_matrix(ctx, f, PDF_NAME(Matrix)), shown));
  if (fz_is_empty_rect(r) || fz_is_infinite_rect(r) || !isfinite(r.x0 + r.x1 + r.y0 + r.y1) || r.x1 - r.x0 > 1e5 || r.y1 - r.y0 > 1e5)
    r = fz_make_rect(0, 0, 1, 1);
  fz_matrix ctm0 = fz_make_matrix(MAX(r.x1 - r.x0, 0.01), 0, 0, MAX(r.y1 - r.y0, 0.01), r.x0, r.y0);
  o->um = fz_concat(shown, fz_invert_matrix(ctm0));
  o->shape = sl_shape_new(SL_SHAPE_PIC);
  Geo g = geo_of_ctm(ctm0);
  geo_to_shape(&g, o->shape);
  o->marks = g_array_new(FALSE, FALSE, sizeof(SlPdfMark));
  o->rules = g_array_new(FALSE, FALSE, sizeof(fz_rect));
  return o;
}

static void read_design(fz_context *ctx, pdf_page *pp, GPtrArray *objs) {
  if (back_of(ctx, pp)) {
    fz_rect page = pdf_bound_page(ctx, pp, FZ_CROP_BOX);
    page = fz_translate_rect(page, -page.x0, -page.y0);
    for (guint i = objs->len; i-- > 0;) {
      SlPdfObj *t = objs->pdata[i];
      if (t->kind == SL_PDF_PICTURE && t->box.x0 <= page.x0 + 1 && t->box.y0 <= page.y0 + 1 && t->box.x1 >= page.x1 - 1 && t->box.y1 >= page.y1 - 1) {
        sl_pdf_obj_free(ctx, t);
        g_ptr_array_remove_index(objs, i);
      }
    }
  }
  pdf_obj *layer = layer_of(ctx, pp);
  if (!layer) return;
  pdf_document *doc = pp->doc;
  pdf_obj *res = pdf_dict_get_inheritable(ctx, pp->obj, PDF_NAME(Resources));
  pdf_obj *xd = pdf_dict_get(ctx, res, PDF_NAME(XObject));
  fz_rect mb, bb = pdf_bound_page(ctx, pp, FZ_CROP_BOX);
  fz_matrix pctm;
  pdf_page_transform(ctx, pp, &mb, &pctm);
  fz_matrix shown = fz_concat(pctm, fz_translate(-bb.x0, -bb.y0));
  GPtrArray *names = layer_names(ctx, layer), *ours = g_ptr_array_new();
  fz_try(ctx) {
    for (guint i = 0; i < names->len; i++) {
      pdf_obj *f = pdf_dict_gets(ctx, xd, names->pdata[i]), *meta = pdf_dict_gets(ctx, f, "DocsObj");
      if (!pdf_is_stream(ctx, f) || !pdf_is_indirect(ctx, f)) continue;
      SlPdfObj *o = pdf_is_string(ctx, meta) ? obj_load(pdf_to_str_buf(ctx, meta), pdf_to_str_len(ctx, meta)) : NULL;
      if (!o) o = raw_form(ctx, f, shown);
      g_ptr_array_add(ours, o);
      o->id = pdf_to_int(ctx, pdf_dict_gets(ctx, f, "DocsId"));
      if (o->id <= 0) o->id = new_id();
      g_strlcpy(o->form, names->pdata[i], sizeof o->form);
      o->seq = LAYER_SEQ + (int)ours->len;
      if (o->kind == SL_PDF_PICTURE) {
        pdf_obj *img = o->raw && o->image_num ? NULL : pdf_dict_getp(ctx, f, "Resources/XObject/I0");
        if (img && !pdf_is_stream(ctx, img)) { g_ptr_array_remove(ours, o); sl_pdf_obj_free(ctx, o); continue; }
        gboolean form = img && pdf_name_eq(ctx, pdf_dict_get(ctx, img, PDF_NAME(Subtype)), PDF_NAME(Form));
        if (o->raw != form && img) { g_ptr_array_remove(ours, o); sl_pdf_obj_free(ctx, o); continue; }
        if (img && !o->raw) o->image = pdf_load_image(ctx, doc, img);
        if (img) o->image_num = pdf_to_num(ctx, img);
        pdf_obj *was = o->raw ? NULL : pdf_dict_gets(ctx, f, "DocsOrig");
        if (pdf_is_stream(ctx, was) && pdf_name_eq(ctx, pdf_dict_get(ctx, was, PDF_NAME(Subtype)), PDF_NAME(Image))) {
          fz_try(ctx) { o->orig = pdf_load_image(ctx, doc, was); o->orig_num = pdf_to_num(ctx, was); }
          fz_catch(ctx) o->orig = NULL;
        }
        Geo g = geo_of_shape(o->shape);
        o->ctm = ctm_of_geo(&g);
        o->box = fz_transform_rect(fz_unit_rect, o->ctm);
        fz_rect keep = o->box;
        if (!o->marks) o->marks = g_array_new(FALSE, FALSE, sizeof(SlPdfMark));
        if (!o->rules) o->rules = g_array_new(FALSE, FALSE, sizeof(fz_rect));
        collect_form(ctx, doc, f, fz_concat(pdf_dict_get_matrix(ctx, f, PDF_NAME(Matrix)), shown), o);
        o->box = keep;
        continue;
      }
      o->box = fz_empty_rect;
      collect_form(ctx, doc, f, fz_concat(pdf_dict_get_matrix(ctx, f, PDF_NAME(Matrix)), shown), o);
      Geo g = geo_of_shape(o->shape);
      o->box = o->kind == SL_PDF_SHAPE || fz_is_empty_rect(o->box) ? geo_bounds(&g) : fz_union_rect(o->box, geo_bounds(&g));
    }
  } fz_always(ctx) g_ptr_array_unref(names);
  fz_catch(ctx) {
    for (guint i = 0; i < ours->len; i++) sl_pdf_obj_free(ctx, ours->pdata[i]);
    g_ptr_array_unref(ours);
    fz_rethrow(ctx);
  }
  for (guint i = objs->len; i-- > 0;) {
    SlPdfObj *t = objs->pdata[i];
    gboolean ours_too = FALSE;
    for (guint k = 0; k < ours->len && !ours_too; k++) {
      SlPdfObj *o = ours->pdata[k];
      if (t->kind == SL_PDF_PICTURE) ours_too = (o->kind == SL_PDF_PICTURE && rect_near(o->box, t->box, 0.75)) || rule_hit(o, t->box);
      else for (guint j = 0; t->marks && j < t->marks->len && !ours_too; j++) {
        const SlPdfMark *m = &g_array_index(t->marks, SlPdfMark, j);
        ours_too = mark_hit(o, m->x, m->y, m->c);
      }
    }
    if (ours_too) { sl_pdf_obj_free(ctx, t); g_ptr_array_remove_index(objs, i); }
  }
  for (guint k = 0; k < ours->len; k++) g_ptr_array_add(objs, ours->pdata[k]);
  g_ptr_array_unref(ours);
}

static void model_free(PdfObjects *po, Model *m) {
  for (guint i = 0; i < m->objs->len; i++) sl_pdf_obj_free(CTX(po), m->objs->pdata[i]);
  g_ptr_array_free(m->objs, TRUE);
  g_free(m->key);
  g_free(m->missing);
  g_free(m);
}

static void key_of(fz_context *ctx, GChecksum *ck, pdf_obj *o, int depth) {
  if (depth > 4) return;
  if (pdf_is_array(ctx, o)) {
    for (int i = 0; i < pdf_array_len(ctx, o); i++) key_of(ctx, ck, pdf_array_get(ctx, o, i), depth + 1);
    return;
  }
  if (!pdf_is_stream(ctx, o)) return;
  fz_buffer *b = pdf_load_stream(ctx, o);
  unsigned char *d;
  size_t n = fz_buffer_storage(ctx, b, &d);
  g_checksum_update(ck, d, n);
  fz_drop_buffer(ctx, b);
}

static char *page_key(fz_context *ctx, pdf_page *pp) {
  GChecksum *ck = g_checksum_new(G_CHECKSUM_SHA256);
  fz_try(ctx) {
    key_of(ctx, ck, pdf_dict_get(ctx, pp->obj, PDF_NAME(Contents)), 0);
    fz_rect b = pdf_bound_page(ctx, pp, FZ_CROP_BOX);
    char more[160];
    g_snprintf(more, sizeof more, "|%.3f %.3f %.3f %.3f %d", b.x0, b.y0, b.x1, b.y1,
               pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, pp->obj, PDF_NAME(Rotate))));
    g_checksum_update(ck, (const guchar *)more, -1);
  } fz_catch(ctx) {
    g_checksum_free(ck);
    fz_rethrow(ctx);
  }
  char *k = g_strdup(g_checksum_get_string(ck));
  g_checksum_free(ck);
  return k;
}

static gboolean model_in_use(PdfObjects *po, Model *m) {
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, po->at);
  while (g_hash_table_iter_next(&it, NULL, &v)) if (v == m) return TRUE;
  return FALSE;
}

static void model_add(PdfObjects *po, Model *m) {
  g_hash_table_insert(po->models, m->key, m);
  g_queue_push_head(&po->lru, m);
  while (g_queue_get_length(&po->lru) > MAX_MODELS) {
    Model *old = NULL;
    for (GList *l = po->lru.tail; l && !old; l = l->prev) if (!model_in_use(po, l->data)) old = l->data;
    if (!old) break;
    g_queue_remove(&po->lru, old);
    g_hash_table_remove(po->models, old->key);
    model_free(po, old);
  }
}

static char *join_missing(GHashTable *missing) {
  if (!g_hash_table_size(missing)) return NULL;
  GPtrArray *names = g_ptr_array_new();
  GHashTableIter it;
  gpointer key;
  g_hash_table_iter_init(&it, missing);
  while (g_hash_table_iter_next(&it, &key, NULL) && names->len < 3) g_ptr_array_add(names, key);
  g_ptr_array_add(names, NULL);
  char *s = g_strjoinv(", ", (char **)names->pdata);
  g_ptr_array_unref(names);
  return s;
}

static Model *model_of(PdfObjects *po, int page, gboolean read) {
  if (page < 0 || page >= po->src->n || !po->mu->pdf) return NULL;
  Model *m = g_hash_table_lookup(po->at, GINT_TO_POINTER(page + 1));
  if (m || !read) return m;
  fz_context *ctx = CTX(po);
  GHashTable *missing = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  pdf_page *pp = NULL;
  char *key = NULL;
  GPtrArray *objs = NULL;
  fz_var(pp); fz_var(key); fz_var(objs); fz_var(m);
  g_mutex_lock(&po->src->lock);
  fz_try(ctx) {
    pp = pdf_load_page(ctx, po->mu->pdf, page);
    key = page_key(ctx, pp);
    m = g_hash_table_lookup(po->models, key);
    if (!m) {
      objs = sl_pdf_objects(ctx, (fz_page *)pp, po->pres, missing);
      read_design(ctx, pp, objs);
    }
  } fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) {}
  if (m) g_free(key);
  else {
    m = g_new0(Model, 1);
    m->key = key ? key : g_strdup_printf("unread-%d-%u", page, g_random_int());
    m->objs = objs ? objs : g_ptr_array_new();
    m->missing = join_missing(missing);
    model_add(po, m);
  }
  g_mutex_unlock(&po->src->lock);
  g_hash_table_unref(missing);
  g_hash_table_insert(po->at, GINT_TO_POINTER(page + 1), m);
  return m;
}

static SlPdfObj *obj_of(PdfObjects *po, int page, int i) {
  Model *m = model_of(po, page, FALSE);
  return m && i >= 0 && i < (int)m->objs->len ? m->objs->pdata[i] : NULL;
}

static int obj_at(PdfObjects *po, int page, double x, double y, double slack) {
  Model *m = model_of(po, page, FALSE);
  for (int i = m ? (int)m->objs->len - 1 : -1; i >= 0; i--) {
    SlPdfObj *o = m->objs->pdata[i];
    if (x < o->box.x0 - slack - 6 || x > o->box.x1 + slack + 6 || y < o->box.y0 - slack - 6 || y > o->box.y1 + slack + 6) continue;
    if (is_line(o)) {
      Geo g = geo_of(o);
      double x0, y0, x1, y1;
      line_ends(&g, &x0, &y0, &x1, &y1);
      double dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy, t = l2 > 0 ? CLAMP(((x - x0) * dx + (y - y0) * dy) / l2, 0, 1) : 0;
      if (hypot(x - x0 - t * dx, y - y0 - t * dy) <= MAX(slack, 1) + 3 + o->shape->line.width / 2) return i;
      continue;
    }
    if (free_form(o)) {
      Geo g = geo_of(o);
      double lx, ly;
      geo_local(&g, x, y, &lx, &ly);
      if (fabs(lx) <= g.w / 2 + slack && fabs(ly) <= g.h / 2 + slack) return i;
      continue;
    }
    if (x >= o->box.x0 - slack && x <= o->box.x1 + slack && y >= o->box.y0 - slack && y <= o->box.y1 + slack) return i;
  }
  return -1;
}

static fz_rect shape_rect(const SlShape *sh) { return fz_make_rect(sh->x, sh->y, sh->x + sh->w, sh->y + sh->h); }

typedef struct {
  GPtrArray *gone;
  fz_matrix pctm;
  fz_point b0;
  GString *add;
} Cut;

static fz_point cut_point(Cut *c, fz_point p) {
  p = fz_transform_point(p, c->pctm);
  return fz_make_point(p.x - c->b0.x, p.y - c->b0.y);
}

static fz_rect cut_rect(Cut *c, fz_rect r) { return fz_translate_rect(fz_transform_rect(r, c->pctm), -c->b0.x, -c->b0.y); }

static int cut_text(fz_context *ctx, void *opaque, int *ucs, int n, fz_matrix trm, fz_matrix ctm, fz_rect bbox, int tr, float ca, float CA) {
  Cut *c = opaque;
  fz_point p = cut_point(c, fz_transform_point(fz_make_point(0, 0), fz_concat(trm, ctm)));
  for (guint i = 0; i < c->gone->len; i++)
    if (mark_hit(c->gone->pdata[i], p.x, p.y, n > 0 ? ucs[0] : 0)) return 1;
  return 0;
}

static fz_image *cut_image(fz_context *ctx, void *opaque, fz_matrix ctm, const char *name, fz_image *image, fz_rect scissor) {
  Cut *c = opaque;
  fz_rect r = cut_rect(c, fz_transform_rect(fz_unit_rect, ctm));
  for (guint i = 0; i < c->gone->len; i++)
    if (pic_hit(c->gone->pdata[i], r)) return NULL;
  return fz_keep_image(ctx, image);
}

static int cut_path(fz_context *ctx, void *opaque, fz_rect bbox, fz_cull_type type) {
  Cut *c = opaque;
  if (type != FZ_CULL_PATH_FILL && type != FZ_CULL_PATH_STROKE && type != FZ_CULL_PATH_FILL_STROKE) return 0;
  fz_rect r = cut_rect(c, bbox);
  for (guint i = 0; i < c->gone->len; i++)
    if (rule_hit(c->gone->pdata[i], r)) return 1;
  return 0;
}

static void cut_done(fz_context *ctx, fz_buffer *buf, void *opaque) { fz_append_string(ctx, buf, ((Cut *)opaque)->add->str); }

static void put_matrix(GString *s, fz_matrix m) {
  double v[6] = {m.a, m.b, m.c, m.d, m.e, m.f};
  for (int i = 0; i < 6; i++) {
    char b[G_ASCII_DTOSTR_BUF_SIZE];
    g_string_append(s, g_ascii_formatd(b, sizeof b, "%.5f", fabs(v[i]) < 5e-6 ? 0 : v[i]));
    g_string_append_c(s, ' ');
  }
}

static cairo_status_t to_bytes(void *data, const unsigned char *d, unsigned int n) {
  g_byte_array_append(data, d, n);
  return CAIRO_STATUS_SUCCESS;
}

static fz_buffer *contents_of(fz_context *ctx, pdf_obj *c) {
  if (pdf_is_stream(ctx, c)) return pdf_load_stream(ctx, c);
  fz_buffer *all = fz_new_buffer(ctx, 1024);
  fz_try(ctx)
    for (int i = 0; i < pdf_array_len(ctx, c); i++) {
      fz_buffer *b = pdf_load_stream(ctx, pdf_array_get(ctx, c, i));
      fz_append_buffer(ctx, all, b);
      fz_append_byte(ctx, all, '\n');
      fz_drop_buffer(ctx, b);
    }
  fz_catch(ctx) {
    fz_drop_buffer(ctx, all);
    fz_rethrow(ctx);
  }
  return all;
}

static gboolean paints(const unsigned char *d, size_t n) {
  static const char *const ops[] = {"Tj", "TJ", "'", "\"", "Do", "f", "F", "f*", "S", "s", "B", "B*", "b", "b*", "sh", "BI", NULL};
  size_t i = 0;
  while (i < n) {
    unsigned char c = d[i];
    if (c == '(') {
      int depth = 0;
      for (; i < n; i++) {
        if (d[i] == '\\') { i++; continue; }
        if (d[i] == '(') depth++;
        else if (d[i] == ')' && --depth == 0) { i++; break; }
      }
      continue;
    }
    if (c == '<' && i + 1 < n && d[i + 1] != '<') { while (i < n && d[i] != '>') i++; i++; continue; }
    if (c == '%') { while (i < n && d[i] != '\n' && d[i] != '\r') i++; continue; }
    if (g_ascii_isalpha(c) || c == '\'' || c == '"' || c == '*') {
      size_t k = i;
      while (k < n && (g_ascii_isalpha(d[k]) || d[k] == '*' || d[k] == '\'' || d[k] == '"' || d[k] == '0' || d[k] == '1')) k++;
      char op[8] = {0};
      if (k - i < sizeof op) memcpy(op, d + i, k - i);
      for (int j = 0; ops[j]; j++) if (!strcmp(op, ops[j])) return TRUE;
      i = k;
      continue;
    }
    if (c == '/') { i++; while (i < n && !strchr(" \t\r\n/[]()<>{}%", d[i])) i++; continue; }
    i++;
  }
  return FALSE;
}

static void drop_empty(fz_context *ctx, pdf_page *pp, pdf_obj *xd) {
  pdf_obj *c = pdf_dict_get(ctx, pp->obj, PDF_NAME(Contents));
  if (!xd || !pdf_is_stream(ctx, c)) return;
  GPtrArray *dead = g_ptr_array_new_with_free_func(g_free);
  for (int i = 0; i < pdf_dict_len(ctx, xd); i++) {
    const char *name = pdf_to_name(ctx, pdf_dict_get_key(ctx, xd, i));
    pdf_obj *f = pdf_dict_get_val(ctx, xd, i);
    if (!pdf_dict_gets(ctx, f, "DocsText") || !pdf_name_eq(ctx, pdf_dict_get(ctx, f, PDF_NAME(Subtype)), PDF_NAME(Form))) continue;
    fz_buffer *b = pdf_load_stream(ctx, f);
    unsigned char *d;
    size_t n = fz_buffer_storage(ctx, b, &d);
    gboolean empty = !paints(d, n);
    fz_drop_buffer(ctx, b);
    if (empty) g_ptr_array_add(dead, g_strdup(name));
  }
  if (dead->len) {
    fz_buffer *b = pdf_load_stream(ctx, c), *nb = NULL;
    fz_var(nb);
    fz_try(ctx) {
      unsigned char *d;
      size_t n = fz_buffer_storage(ctx, b, &d);
      GString *t = g_string_new_len((const char *)d, n);
      for (guint i = 0; i < dead->len; i++) {
        char *use = g_strdup_printf("/%s Do", (char *)dead->pdata[i]);
        char *at;
        while ((at = strstr(t->str, use))) memset(at, ' ', strlen(use));
        g_free(use);
        pdf_dict_dels(ctx, xd, dead->pdata[i]);
      }
      nb = fz_new_buffer_from_copied_data(ctx, (unsigned char *)t->str, t->len);
      g_string_free(t, TRUE);
      pdf_update_stream(ctx, pp->doc, c, nb, 0);
    } fz_always(ctx) {
      fz_drop_buffer(ctx, nb);
      fz_drop_buffer(ctx, b);
      g_ptr_array_unref(dead);
    } fz_catch(ctx) fz_rethrow(ctx);
  } else g_ptr_array_unref(dead);
}

typedef struct { char op; double p[6]; } PathCmd;

static GArray *frame_cmds(const Geo *g, const SlPdfObj *o) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(PathCmd));
  double w = MAX(g->w, 0.01), h = MAX(g->h, 0.01);
  cairo_surface_t *rs = cairo_recording_surface_create(CAIRO_CONTENT_ALPHA, NULL);
  cairo_t *cr = cairo_create(rs);
  if (o && o->shape && framed(o)) {
    SlShape f = *o->shape;
    f.w = w;
    f.h = h;
    if (!shaped(o->shape) && (o->mask == 1 || o->mask == 2)) {
      f.prst = o->mask == 2 ? "ellipse" : "roundRect";
      for (int i = 0; i < 8; i++) f.adj[i] = i || o->mask == 2 ? NAN : 15000;
    }
    sl_shape_path(cr, &f, w, h);
  } else cairo_rectangle(cr, 0, 0, w, h);
  cairo_path_t *p = cairo_copy_path(cr);
  double sx = g->fh ? -1 : 1, sy = g->fv ? -1 : 1;
  for (int i = 0; p->status == CAIRO_STATUS_SUCCESS && i < p->num_data; i += p->data[i].header.length) {
    cairo_path_data_t *d = &p->data[i];
    PathCmd c = {d->header.type == CAIRO_PATH_MOVE_TO ? 'm' : d->header.type == CAIRO_PATH_LINE_TO ? 'l' : d->header.type == CAIRO_PATH_CURVE_TO ? 'c' : 'h', {0}};
    int n = c.op == 'c' ? 3 : c.op == 'h' ? 0 : 1;
    for (int k = 0; k < n; k++) {
      c.p[2 * k] = (d[1 + k].point.x - w / 2) * sx;
      c.p[2 * k + 1] = (d[1 + k].point.y - h / 2) * sy;
    }
    g_array_append_val(a, c);
  }
  cairo_path_destroy(p);
  cairo_destroy(cr);
  cairo_surface_destroy(rs);
  return a;
}

static void frame_cairo(cairo_t *cr, const Geo *g, const SlPdfObj *o) {
  GArray *a = frame_cmds(g, o);
  double x[3], y[3];
  for (guint i = 0; i < a->len; i++) {
    PathCmd *c = &g_array_index(a, PathCmd, i);
    for (int k = 0; k < 3; k++) geo_point(g, c->p[2 * k], c->p[2 * k + 1], &x[k], &y[k]);
    if (c->op == 'm') cairo_move_to(cr, x[0], y[0]);
    else if (c->op == 'l') cairo_line_to(cr, x[0], y[0]);
    else if (c->op == 'c') cairo_curve_to(cr, x[0], y[0], x[1], y[1], x[2], y[2]);
    else cairo_close_path(cr);
  }
  g_array_unref(a);
}

static void frame_pdf(GString *s, const Geo *g, const SlPdfObj *o, fz_matrix to_pdf) {
  GArray *a = frame_cmds(g, o);
  for (guint i = 0; i < a->len; i++) {
    PathCmd *c = &g_array_index(a, PathCmd, i);
    int n = c->op == 'c' ? 3 : c->op == 'h' ? 0 : 1;
    for (int k = 0; k < n; k++) {
      double x, y;
      geo_point(g, c->p[2 * k], c->p[2 * k + 1], &x, &y);
      fz_point p = fz_transform_point(fz_make_point(x, y), to_pdf);
      g_string_append_printf(s, "%.3f %.3f ", p.x, p.y);
    }
    g_string_append(s, c->op == 'm' ? "m " : c->op == 'l' ? "l " : c->op == 'c' ? "c " : "h ");
  }
  g_array_unref(a);
}

static void draw_icon(cairo_t *cr, const char *svg, const SlShape *sh) {
  RsvgHandle *h = rsvg_handle_new_from_data((const guint8 *)svg, strlen(svg), NULL);
  if (!h) return;
  SlColor c = sh->line.fill.type == SL_FILL_SOLID ? sh->line.fill.color : sl_rgb(0x30353d);
  char css[64];
  g_snprintf(css, sizeof css, "svg{color:#%02x%02x%02x}", (int)(c.r * 255), (int)(c.g * 255), (int)(c.b * 255));
  rsvg_handle_set_stylesheet(h, (const guint8 *)css, strlen(css), NULL);
  cairo_save(cr);
  cairo_translate(cr, sh->x + sh->w / 2, sh->y + sh->h / 2);
  cairo_rotate(cr, sh->rot * G_PI / 180);
  cairo_scale(cr, sh->flip_h ? -1 : 1, sh->flip_v ? -1 : 1);
  RsvgRectangle vp = {-sh->w / 2, -sh->h / 2, sh->w, sh->h};
  rsvg_handle_render_document(h, cr, &vp, NULL);
  cairo_restore(cr);
  g_object_unref(h);
}

static void render_obj(cairo_t *cr, SlPres *pres, SlSlide *slide, const SlPdfObj *o, const SlShape *sh) {
  double a = o->alpha > 0 ? o->alpha : 1;
  if (a < 0.999) cairo_push_group(cr);
  if (o->svg) draw_icon(cr, o->svg, sh);
  else sl_render_shape(cr, pres, slide, sh, 1, NULL);
  if (a < 0.999) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, a); }
}

static void render_picture_shadow(cairo_t *cr, SlPres *pres, SlSlide *slide, const SlPdfObj *o) {
  Geo g = geo_of(o);
  SlShape *sh = sl_shape_copy(o->shape);
  geo_to_shape(&g, sh);
  if (!shaped(sh)) {
    g_free(sh->prst);
    sh->prst = g_strdup(o->mask == 2 ? "ellipse" : o->mask == 1 ? "roundRect" : "rect");
    sh->adj[0] = o->mask == 1 && MIN(g.w, g.h) > 0 ? 15000 : NAN;
  }
  sl_fill_solid(&sh->fill, sl_rgb(0));
  sl_fill_clear(&sh->line.fill);
  sh->line.width = 0;
  double a = o->alpha > 0 ? o->alpha : 1;
  cairo_push_group(cr);
  sl_render_shape(cr, pres, slide, sh, 1, NULL);
  cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
  frame_cairo(cr, &g, o);
  cairo_fill(cr);
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, a);
  sl_shape_free(sh);
}

static gboolean picture_shadow(const SlPdfObj *o) { return o->kind == SL_PDF_PICTURE && o->image && o->shape && o->shape->shadow.on; }

static pdf_obj *drawn_form(fz_context *ctx, pdf_document *doc, pdf_graft_map *map, pdf_page *tp, fz_matrix to_page) {
  fz_rect tmb;
  fz_matrix tctm;
  pdf_page_transform(ctx, tp, &tmb, &tctm);
  fz_buffer *buf = contents_of(ctx, pdf_dict_get(ctx, tp->obj, PDF_NAME(Contents)));
  pdf_obj *res = NULL, *xo = NULL;
  fz_var(res);
  fz_try(ctx) {
    res = pdf_graft_mapped_object(ctx, map, pdf_dict_get_inheritable(ctx, tp->obj, PDF_NAME(Resources)));
    xo = pdf_new_xobject(ctx, doc, tmb, fz_concat(tctm, to_page), res, buf);
  } fz_always(ctx) {
    pdf_drop_obj(ctx, res);
    fz_drop_buffer(ctx, buf);
  } fz_catch(ctx) fz_rethrow(ctx);
  return xo;
}

static pdf_obj *picture_form(fz_context *ctx, pdf_document *doc, SlPdfObj *o, fz_matrix to_page, fz_rect mb, pdf_obj *shadow) {
  pdf_obj *img = NULL, *res = NULL, *xo = NULL;
  fz_buffer *buf = NULL;
  fz_var(img); fz_var(res); fz_var(buf);
  fz_try(ctx) {
    if (o->image_num > 0 && o->image_num < pdf_xref_len(ctx, doc)) {
      img = pdf_new_indirect(ctx, doc, o->image_num, 0);
      if (!pdf_is_stream(ctx, img) || !pdf_name_eq(ctx, pdf_dict_get(ctx, img, PDF_NAME(Subtype)), o->raw ? PDF_NAME(Form) : PDF_NAME(Image))) {
        pdf_drop_obj(ctx, img);
        img = NULL;
      }
    }
    if (!img && !o->image) fz_throw(ctx, FZ_ERROR_ARGUMENT, "nothing to show");
    if (!img) img = pdf_add_image(ctx, doc, o->image);
    o->image_num = pdf_to_num(ctx, img);
    if (o->orig && !o->raw) {
      pdf_obj *was = o->orig_num > 0 && o->orig_num < pdf_xref_len(ctx, doc) ? pdf_new_indirect(ctx, doc, o->orig_num, 0) : NULL;
      if (was && !pdf_is_stream(ctx, was)) { pdf_drop_obj(ctx, was); was = NULL; }
      if (!was) was = pdf_add_image(ctx, doc, o->orig);
      o->orig_num = pdf_to_num(ctx, was);
      pdf_drop_obj(ctx, was);
    }
    res = pdf_new_dict(ctx, doc, 2);
    pdf_obj *xd = pdf_dict_put_dict(ctx, res, PDF_NAME(XObject), 1);
    pdf_dict_puts(ctx, xd, "I0", img);
    if (shadow) pdf_dict_puts(ctx, xd, "S0", shadow);
    buf = fz_new_buffer(ctx, 128);
    double a = o->alpha > 0 ? o->alpha : 1;
    if (a < 0.999) {
      pdf_obj *gd = pdf_dict_put_dict(ctx, res, PDF_NAME(ExtGState), 1);
      pdf_obj *g = pdf_dict_puts_dict(ctx, gd, "G0", 2);
      pdf_dict_put_real(ctx, g, PDF_NAME(ca), a);
      pdf_dict_put_real(ctx, g, PDF_NAME(CA), a);
    }
    Geo g = geo_of(o), all = picture_geo(o, &g);
    fz_matrix m = o->raw ? fz_concat(fz_concat(o->um, o->ctm), to_page) : fz_concat(fz_concat(fz_make_matrix(1, 0, 0, -1, 0, 1), ctm_of_geo(&all)), to_page);
    GString *s = g_string_new(shadow ? "q /S0 Do Q\n" : "");
    g_string_append(s, a < 0.999 ? "q /G0 gs " : "q ");
    if ((framed(o) || cropped(o)) && !o->raw) {
      frame_pdf(s, &g, o, to_page);
      g_string_append(s, "W n ");
    }
    put_matrix(s, m);
    g_string_append(s, "cm /I0 Do Q\n");
    fz_append_string(ctx, buf, s->str);
    g_string_free(s, TRUE);
    xo = pdf_new_xobject(ctx, doc, mb, fz_identity, res, buf);
  } fz_always(ctx) {
    pdf_drop_obj(ctx, img);
    pdf_drop_obj(ctx, res);
    fz_drop_buffer(ctx, buf);
  } fz_catch(ctx) fz_rethrow(ctx);
  return xo;
}

static gboolean write_page(PdfObjects *po, int page, GPtrArray *gone, GPtrArray *come, const char *title, int place) {
  fz_context *ctx = CTX(po);
  pdf_document *doc = po->mu->pdf;
  double W = po->src->w[page], H = po->src->h[page];
  Model *old = model_of(po, page, TRUE);
  if (!old) return FALSE;
  for (guint i = 0; i < come->len; i++) {
    SlPdfObj *o = come->pdata[i];
    if (!o->id) o->id = new_id();
    if (o->alpha <= 0) o->alpha = 1;
    o->form[0] = 0;
  }
  GByteArray *bytes = NULL;
  int drawn = 0;
  for (guint i = 0; i < come->len; i++) {
    SlPdfObj *o = come->pdata[i];
    drawn += o->kind != SL_PDF_PICTURE || picture_shadow(o);
  }
  if (drawn) {
    bytes = g_byte_array_new();
    cairo_surface_t *cs = cairo_pdf_surface_create_for_stream(to_bytes, bytes, W, H);
    cairo_t *cr = cairo_create(cs);
    for (guint i = 0; i < come->len; i++) {
      SlPdfObj *o = come->pdata[i];
      if (o->kind == SL_PDF_PICTURE && !picture_shadow(o)) continue;
      if (o->kind == SL_PDF_PICTURE) render_picture_shadow(cr, po->pres, po->slide, o);
      else render_obj(cr, po->pres, po->slide, o, o->shape);
      cairo_show_page(cr);
    }
    cairo_destroy(cr);
    cairo_surface_finish(cs);
    gboolean bad = cairo_surface_status(cs) != CAIRO_STATUS_SUCCESS;
    cairo_surface_destroy(cs);
    if (bad) { g_byte_array_unref(bytes); return FALSE; }
  }
  GPtrArray *order = g_ptr_array_new(), *own_gone = g_ptr_array_new();
  GHashTable *placed = g_hash_table_new(g_direct_hash, g_direct_equal);
  for (guint i = 0; i < gone->len; i++) if (!((SlPdfObj *)gone->pdata[i])->id) g_ptr_array_add(own_gone, gone->pdata[i]);
  for (guint i = 0; i < old->objs->len; i++) {
    SlPdfObj *o = old->objs->pdata[i];
    if (!o->id) continue;
    gboolean left = FALSE;
    for (guint k = 0; k < gone->len && !left; k++) left = gone->pdata[k] == o;
    if (!left) { g_ptr_array_add(order, o); continue; }
    for (guint k = 0; k < come->len; k++) {
      SlPdfObj *c = come->pdata[k];
      if (c->id == o->id && !g_hash_table_contains(placed, c)) { g_ptr_array_add(order, c); g_hash_table_add(placed, c); break; }
    }
  }
  for (guint k = 0; k < come->len; k++) if (!g_hash_table_contains(placed, come->pdata[k])) g_ptr_array_add(order, come->pdata[k]);
  g_hash_table_unref(placed);
  if (place && come->len) {
    GPtrArray *mine = g_ptr_array_new();
    for (guint i = 0; i < order->len; i++)
      for (guint k = 0; k < come->len; k++) if (order->pdata[i] == come->pdata[k]) { g_ptr_array_add(mine, order->pdata[i]); break; }
    if (place == 1 || place == -1) {
      for (guint i = 0; i < mine->len; i++) g_ptr_array_remove(order, mine->pdata[i]);
      for (guint i = 0; i < mine->len; i++) {
        if (place == 1) g_ptr_array_add(order, mine->pdata[i]);
        else g_ptr_array_insert(order, i, mine->pdata[i]);
      }
    } else for (guint j = 0; j < mine->len; j++) {
      gpointer it = mine->pdata[place > 0 ? mine->len - 1 - j : j];
      guint at = 0;
      while (at < order->len && order->pdata[at] != it) at++;
      int to = CLAMP((int)at + (place > 0 ? 1 : -1), 0, (int)order->len - 1);
      gboolean blocked = FALSE;
      for (guint k = 0; k < mine->len && to != (int)at; k++) blocked |= mine->pdata[k] == order->pdata[to];
      if (at < order->len && to != (int)at && !blocked) {
        g_ptr_array_remove_index(order, at);
        g_ptr_array_insert(order, to, it);
      }
    }
    g_ptr_array_unref(mine);
  }
  Cut cut = {.gone = own_gone, .add = g_string_new("")};
  GString *ops = g_string_new("");
  fz_stream *stm = NULL;
  pdf_document *tmp = NULL;
  pdf_page *pp = NULL, *tp = NULL;
  pdf_graft_map *map = NULL;
  pdf_obj *xo = NULL, *back = NULL, *ours = NULL;
  char *key = NULL;
  gboolean ok = FALSE;
  fz_var(stm); fz_var(tmp); fz_var(pp); fz_var(tp); fz_var(map); fz_var(xo); fz_var(ok); fz_var(key); fz_var(back); fz_var(ours);
  g_mutex_lock(&po->src->lock);
  fz_try(ctx) {
    pdf_begin_operation(ctx, doc, title);
    pp = pdf_load_page(ctx, doc, page);
    fz_rect mb, b = pdf_bound_page(ctx, pp, FZ_CROP_BOX);
    pdf_page_transform(ctx, pp, &mb, &cut.pctm);
    cut.b0 = fz_make_point(b.x0, b.y0);
    fz_matrix to_pdf = fz_invert_matrix(cut.pctm), shift = fz_translate(b.x0, b.y0), to_page = fz_concat(shift, to_pdf);
    if (own_gone->len) {
      back = pdf_keep_obj(ctx, back_of(ctx, pp));
      pdf_obj *oxd = pdf_dict_getp(ctx, pp->obj, "Resources/XObject");
      ours = pdf_new_dict(ctx, doc, 8);
      for (int i = 0; pdf_is_dict(ctx, oxd) && i < pdf_dict_len(ctx, oxd); i++) {
        const char *name = pdf_to_name(ctx, pdf_dict_get_key(ctx, oxd, i));
        if (g_str_has_prefix(name, "Dx") || !strcmp(name, "DocsBg")) pdf_dict_puts(ctx, ours, name, pdf_dict_get_val(ctx, oxd, i));
      }
      pdf_obj *own = own_contents(ctx, doc, pp);
      pdf_dict_put_drop(ctx, pp->obj, PDF_NAME(Contents), own);
      pdf_sanitize_filter_options so = {.opaque = &cut, .text_filter = cut_text, .image_filter = cut_image, .culler = cut_path};
      pdf_filter_factory ff[2] = {{pdf_new_sanitize_filter, &so}, {NULL, NULL}};
      pdf_filter_options fo = {.recurse = 1, .instance_forms = 1, .filters = ff, .opaque = &cut, .complete = cut_done};
      pdf_filter_page_contents(ctx, doc, pp, &fo);
    }
    pdf_obj *res = pdf_dict_get(ctx, pp->obj, PDF_NAME(Resources));
    if (!res) {
      pdf_obj *up = pdf_dict_get_inheritable(ctx, pp->obj, PDF_NAME(Resources));
      res = up ? pdf_copy_dict(ctx, up) : pdf_new_dict(ctx, doc, 2);
      pdf_dict_put_drop(ctx, pp->obj, PDF_NAME(Resources), res);
    }
    pdf_obj *xd = pdf_dict_get(ctx, res, PDF_NAME(XObject));
    if (!xd) xd = pdf_dict_put_dict(ctx, res, PDF_NAME(XObject), 4);
    for (int i = 0; ours && i < pdf_dict_len(ctx, ours); i++)
      if (!pdf_dict_get(ctx, xd, pdf_dict_get_key(ctx, ours, i))) pdf_dict_put(ctx, xd, pdf_dict_get_key(ctx, ours, i), pdf_dict_get_val(ctx, ours, i));
    if (own_gone->len) drop_empty(ctx, pp, xd);
    for (guint i = 0; i < gone->len; i++) {
      SlPdfObj *g = gone->pdata[i];
      if (g->id && g->form[0]) pdf_dict_dels(ctx, xd, g->form);
    }
    if (drawn) {
      stm = fz_open_memory(ctx, bytes->data, bytes->len);
      tmp = pdf_open_document_with_stream(ctx, stm);
      map = pdf_new_graft_map(ctx, doc);
    }
    int k = 0;
    for (guint i = 0; i < come->len; i++) {
      SlPdfObj *o = come->pdata[i];
      if (o->kind == SL_PDF_PICTURE) {
        Geo g = geo_of(o);
        if (!o->shape) o->shape = sl_shape_new(SL_SHAPE_PIC);
        geo_to_shape(&g, o->shape);
        o->ctm = ctm_of_geo(&g);
        o->box = fz_transform_rect(fz_unit_rect, o->ctm);
        pdf_obj *shadow = NULL;
        fz_var(shadow);
        fz_try(ctx) {
          if (picture_shadow(o)) {
            tp = pdf_load_page(ctx, tmp, k++);
            shadow = drawn_form(ctx, doc, map, tp, to_page);
            fz_drop_page(ctx, (fz_page *)tp);
            tp = NULL;
          }
          xo = picture_form(ctx, doc, o, to_page, mb, shadow);
        } fz_always(ctx) pdf_drop_obj(ctx, shadow);
        fz_catch(ctx) fz_rethrow(ctx);
        if (!o->marks) o->marks = g_array_new(FALSE, FALSE, sizeof(SlPdfMark));
        if (!o->rules) o->rules = g_array_new(FALSE, FALSE, sizeof(fz_rect));
        g_array_set_size(o->marks, 0);
        g_array_set_size(o->rules, 0);
        fz_rect keep = o->box;
        collect_form(ctx, doc, xo, fz_invert_matrix(to_page), o);
        o->box = keep;
      } else {
        tp = pdf_load_page(ctx, tmp, k++);
        xo = drawn_form(ctx, doc, map, tp, to_page);
        if (!o->marks) o->marks = g_array_new(FALSE, FALSE, sizeof(SlPdfMark));
        if (!o->rules) o->rules = g_array_new(FALSE, FALSE, sizeof(fz_rect));
        g_array_set_size(o->marks, 0);
        g_array_set_size(o->rules, 0);
        o->box = fz_empty_rect;
        fz_device *dev = coll_new(ctx, o);
        fz_try(ctx) {
          fz_run_page_contents(ctx, (fz_page *)tp, dev, fz_identity, NULL);
          fz_close_device(ctx, dev);
        } fz_always(ctx) fz_drop_device(ctx, dev);
        fz_catch(ctx) fz_rethrow(ctx);
        Geo g = geo_of_shape(o->shape);
        o->box = o->kind == SL_PDF_SHAPE || fz_is_empty_rect(o->box) ? geo_bounds(&g) : fz_union_rect(o->box, geo_bounds(&g));
        fz_drop_page(ctx, (fz_page *)tp);
        tp = NULL;
      }
      char *meta = obj_save(o);
      pdf_dict_puts_drop(ctx, xo, "DocsObj", pdf_new_string(ctx, meta, strlen(meta)));
      g_free(meta);
      pdf_dict_puts_drop(ctx, xo, "DocsId", pdf_new_int(ctx, o->id));
      if (o->orig && o->orig_num > 0) pdf_dict_puts_drop(ctx, xo, "DocsOrig", pdf_new_indirect(ctx, doc, o->orig_num, 0));
      do g_snprintf(o->form, sizeof o->form, "Dx%08x", g_random_int());
      while (pdf_dict_gets(ctx, xd, o->form));
      pdf_dict_puts(ctx, xd, o->form, xo);
      pdf_drop_obj(ctx, xo);
      xo = NULL;
    }
    for (guint i = 0; i < order->len; i++) {
      SlPdfObj *o = order->pdata[i];
      if (o->form[0]) g_string_append_printf(ops, "q /%s Do Q\n", o->form);
    }
    set_layer(ctx, doc, pp, ops->str);
    put_back(ctx, doc, pp, back);
    pdf_end_operation(ctx, doc);
    ok = TRUE;
    key = page_key(ctx, pp);
  } fz_always(ctx) {
    pdf_drop_obj(ctx, xo);
    pdf_drop_obj(ctx, back);
    pdf_drop_obj(ctx, ours);
    fz_drop_page(ctx, (fz_page *)tp);
    fz_drop_page(ctx, (fz_page *)pp);
    pdf_drop_graft_map(ctx, map);
    pdf_drop_document(ctx, tmp);
    fz_drop_stream(ctx, stm);
  } fz_catch(ctx) {
    if (!ok) pdf_abandon_operation(ctx, doc);
  }
  if (ok && key) {
    Model *m = g_hash_table_lookup(po->models, key);
    if (!m) {
      m = g_new0(Model, 1);
      m->key = key;
      key = NULL;
      m->objs = g_ptr_array_new();
      m->missing = old->missing ? g_strdup(old->missing) : NULL;
      for (guint i = 0; i < old->objs->len; i++) {
        SlPdfObj *o = old->objs->pdata[i];
        gboolean left = o->id != 0;
        for (guint k = 0; k < gone->len && !left; k++) left = gone->pdata[k] == o;
        if (!left) g_ptr_array_add(m->objs, sl_pdf_obj_copy(ctx, o));
      }
      for (guint i = 0; i < order->len; i++) {
        SlPdfObj *c = sl_pdf_obj_copy(ctx, order->pdata[i]);
        c->seq = LAYER_SEQ + (int)i;
        g_ptr_array_add(m->objs, c);
      }
      model_add(po, m);
    }
  }
  if (ok) {
    po->mu->cut = TRUE;
    mu_invalidate(po->src, page);
  }
  g_mutex_unlock(&po->src->lock);
  g_free(key);
  g_string_free(cut.add, TRUE);
  g_string_free(ops, TRUE);
  g_ptr_array_unref(order);
  g_ptr_array_unref(own_gone);
  if (bytes) g_byte_array_unref(bytes);
  if (ok) doc_changed(po, page);
  return ok;
}

static void lift_over(PdfObjects *po, Model *m, SlPdfObj *o, fz_rect r, GPtrArray *gone, GPtrArray *come) {
  if (o->id) return;
  for (guint i = 0; i < m->objs->len; i++) {
    SlPdfObj *t = m->objs->pdata[i];
    if (t == o || t->id || t->seq <= o->seq || t->kind != SL_PDF_TEXT || fz_is_empty_rect(fz_intersect_rect(t->box, r))) continue;
    g_ptr_array_add(gone, t);
    g_ptr_array_add(come, sl_pdf_obj_copy(CTX(po), t));
  }
}

static void free_come(PdfObjects *po, GPtrArray *come) {
  g_mutex_lock(&po->src->lock);
  for (guint i = 0; i < come->len; i++) sl_pdf_obj_free(CTX(po), come->pdata[i]);
  g_mutex_unlock(&po->src->lock);
  g_ptr_array_unref(come);
}

static void choose_id(PdfObjects *po, int page, int id) {
  Model *n = model_of(po, page, TRUE);
  po->cpage = po->cobj = -1;
  for (guint k = 0; id && n && k < n->objs->len; k++)
    if (((SlPdfObj *)n->objs->pdata[k])->id == id) { po->cpage = page; po->cobj = k; }
}

static gboolean change_at(PdfObjects *po, int page, int i, SlPdfObj *now, const char *title, int place) {
  Model *m = model_of(po, page, TRUE);
  SlPdfObj *o = obj_of(po, page, i);
  if (!m || !o) {
    if (now) { g_mutex_lock(&po->src->lock); sl_pdf_obj_free(CTX(po), now); g_mutex_unlock(&po->src->lock); }
    return FALSE;
  }
  GPtrArray *gone = g_ptr_array_new(), *come = g_ptr_array_new();
  g_ptr_array_add(gone, o);
  if (now) {
    now->id = o->id;
    g_strlcpy(now->form, o->form, sizeof now->form);
    g_ptr_array_add(come, now);
    if (now->kind == SL_PDF_PICTURE) { Geo ng = geo_of(now); lift_over(po, m, o, geo_bounds(&ng), gone, come); }
  }
  gboolean ok = write_page(po, page, gone, come, title, place);
  int want = ok && now ? now->id : 0;
  g_ptr_array_unref(gone);
  free_come(po, come);
  if (!ok) {
    od_toast(pv_canvas(po->pv), _("Не получилось"));
    return FALSE;
  }
  choose_id(po, page, want);
  return TRUE;
}

static gboolean change(PdfObjects *po, int page, int i, SlPdfObj *now, const char *title) { return change_at(po, page, i, now, title, 0); }

static gboolean sel_has(PdfObjects *po, int i) {
  for (guint k = 0; k < po->sel->len; k++) if (g_array_index(po->sel, int, k) == i) return TRUE;
  return FALSE;
}

static void sel_sync(PdfObjects *po) {
  Model *m = po->cpage >= 0 ? g_hash_table_lookup(po->at, GINT_TO_POINTER(po->cpage + 1)) : NULL;
  if (po->cobj < 0 || !m) { g_array_set_size(po->sel, 0); return; }
  for (guint k = po->sel->len; k-- > 0;)
    if (g_array_index(po->sel, int, k) >= (int)m->objs->len) g_array_remove_index(po->sel, k);
  if (!sel_has(po, po->cobj)) { g_array_set_size(po->sel, 0); g_array_append_val(po->sel, po->cobj); }
}

static int sel_n(PdfObjects *po) { sel_sync(po); return (int)po->sel->len; }

static GPtrArray *sel_objs(PdfObjects *po) {
  sel_sync(po);
  GPtrArray *a = g_ptr_array_new();
  Model *m = po->cpage >= 0 ? g_hash_table_lookup(po->at, GINT_TO_POINTER(po->cpage + 1)) : NULL;
  for (guint i = 0; m && i < m->objs->len; i++) if (sel_has(po, i)) g_ptr_array_add(a, m->objs->pdata[i]);
  return a;
}

static void choose(PdfObjects *po, int page, int i, gboolean whole_group) {
  po->cpage = page;
  po->cobj = i;
  g_array_set_size(po->sel, 0);
  SlPdfObj *o = obj_of(po, page, i);
  if (!o) { po->cpage = po->cobj = -1; return; }
  Model *m = g_hash_table_lookup(po->at, GINT_TO_POINTER(page + 1));
  for (guint k = 0; whole_group && o->group && m && k < m->objs->len; k++)
    if (((SlPdfObj *)m->objs->pdata[k])->group == o->group) { int v = k; g_array_append_val(po->sel, v); }
  if (!sel_has(po, i)) g_array_append_val(po->sel, i);
}

static void choose_ids(PdfObjects *po, int page, GArray *ids) {
  Model *n = model_of(po, page, TRUE);
  po->cpage = po->cobj = -1;
  g_array_set_size(po->sel, 0);
  for (guint j = 0; n && j < ids->len; j++) {
    int id = g_array_index(ids, int, j);
    for (guint k = 0; id && k < n->objs->len; k++) {
      if (((SlPdfObj *)n->objs->pdata[k])->id != id) continue;
      int v = k;
      if (po->cobj < 0) { po->cpage = page; po->cobj = v; }
      if (!sel_has(po, v)) g_array_append_val(po->sel, v);
    }
  }
}

static gboolean change_many(PdfObjects *po, int page, GPtrArray *olds, GPtrArray *nows, const char *title, int place) {
  GPtrArray *gone = g_ptr_array_new(), *come = g_ptr_array_new();
  Model *m = model_of(po, page, TRUE);
  for (guint i = 0; i < olds->len; i++) {
    SlPdfObj *o = olds->pdata[i], *now = nows->pdata[i];
    g_ptr_array_add(gone, o);
    if (!now) continue;
    now->id = o->id;
    g_strlcpy(now->form, o->form, sizeof now->form);
    g_ptr_array_add(come, now);
  }
  for (guint i = 0; m && i < olds->len; i++) {
    SlPdfObj *now = nows->pdata[i];
    if (now && now->kind == SL_PDF_PICTURE) { Geo ng = geo_of(now); lift_over(po, m, olds->pdata[i], geo_bounds(&ng), gone, come); }
  }
  gboolean ok = m && (gone->len || come->len) && write_page(po, page, gone, come, title, place);
  GArray *ids = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint i = 0; ok && i < nows->len; i++) if (nows->pdata[i]) g_array_append_val(ids, ((SlPdfObj *)nows->pdata[i])->id);
  g_ptr_array_unref(gone);
  free_come(po, come);
  if (!ok) od_toast(pv_canvas(po->pv), _("Не получилось"));
  else choose_ids(po, page, ids);
  g_array_unref(ids);
  return ok;
}

typedef gboolean (*EditFn)(PdfObjects *po, SlPdfObj *now, gpointer data);
static void table_settle(PdfObjects *po, int page, GPtrArray *olds, GPtrArray *nows);

static gboolean edit_chosen(PdfObjects *po, EditFn fn, gpointer data, const char *title) {
  GPtrArray *all = sel_objs(po), *olds = g_ptr_array_new(), *nows = g_ptr_array_new();
  int page = po->cpage;
  for (guint i = 0; i < all->len; i++) {
    SlPdfObj *o = all->pdata[i];
    if (o->lock) continue;
    g_mutex_lock(&po->src->lock);
    SlPdfObj *c = sl_pdf_obj_copy(CTX(po), o);
    g_mutex_unlock(&po->src->lock);
    if (fn(po, c, data)) { g_ptr_array_add(olds, o); g_ptr_array_add(nows, c); }
    else { g_mutex_lock(&po->src->lock); sl_pdf_obj_free(CTX(po), c); g_mutex_unlock(&po->src->lock); }
  }
  GArray *keep = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint i = 0; i < all->len; i++) if (((SlPdfObj *)all->pdata[i])->lock) g_array_append_val(keep, ((SlPdfObj *)all->pdata[i])->id);
  gboolean ok = FALSE;
  if (olds->len) {
    GArray *mine = g_array_new(FALSE, FALSE, sizeof(int));
    for (guint i = 0; i < olds->len; i++) g_array_append_val(mine, ((SlPdfObj *)olds->pdata[i])->id);
    table_settle(po, page, olds, nows);
    ok = change_many(po, page, olds, nows, title, 0);
    if (ok && mine->len < olds->len) choose_ids(po, page, mine);
    g_array_unref(mine);
    if (ok && keep->len) {
      Model *m = model_of(po, page, TRUE);
      for (guint j = 0; m && j < keep->len; j++)
        for (guint k = 0; k < m->objs->len; k++)
          if (((SlPdfObj *)m->objs->pdata[k])->id == g_array_index(keep, int, j) && !sel_has(po, k)) { int v = k; g_array_append_val(po->sel, v); }
    }
  }
  g_array_unref(keep);
  g_ptr_array_unref(all);
  g_ptr_array_unref(olds);
  g_ptr_array_unref(nows);
  return ok;
}

static gboolean add_new(PdfObjects *po, int page, SlPdfObj *o, const char *title) {
  if (!model_of(po, page, TRUE)) {
    g_mutex_lock(&po->src->lock);
    sl_pdf_obj_free(CTX(po), o);
    g_mutex_unlock(&po->src->lock);
    return FALSE;
  }
  GPtrArray *gone = g_ptr_array_new(), *come = g_ptr_array_new();
  o->id = 0;
  g_ptr_array_add(come, o);
  gboolean ok = write_page(po, page, gone, come, title, 0);
  int want = ok ? o->id : 0;
  g_ptr_array_unref(gone);
  free_come(po, come);
  if (!ok) {
    od_toast(pv_canvas(po->pv), _("Не получилось"));
    return FALSE;
  }
  choose_id(po, page, want);
  return TRUE;
}

static void bar_place(PdfObjects *po);
static gboolean can_turn(PdfObjects *po);
static void frame_picked(GtkWidget *b, PdfObjects *po);
static void frame_none(GtkWidget *b, PdfObjects *po);
static void out_clicked(GtkWidget *b, PdfObjects *po);
static void cut_clicked(GtkWidget *b, PdfObjects *po);
static void restore_clicked(GtkWidget *b, PdfObjects *po);
static void cut_press(PdfObjects *po, GdkEventButton *ev);
static int shape_for_picture(PdfObjects *po, int page, double x, double y);
static int index_of_id(PdfObjects *po, int page, int id);
static void image_drop(PdfObjects *po, fz_image *im);
static gboolean picture_into(PdfObjects *po, int page, int i, fz_image *im);
static void stepper_tune(GtkWidget *st, int chars);
static void pill(PdfObjects *po, cairo_t *cr, int page, double x, double y, double below, const char *text);
static void crop_clicked(GtkWidget *b, PdfObjects *po);
static void crop_done(GtkWidget *b, PdfObjects *po);
static void crop_all(GtkWidget *b, PdfObjects *po);
static void replace_picture(GtkWidget *b, PdfObjects *po);
static void delete_chosen(PdfObjects *po);
static int view_page(PdfObjects *po);
static void to_page(PdfObjects *po, int page, double cx, double cy, double *px, double *py);
static void after_change(PdfObjects *po);
static void reorder(PdfObjects *po, int place);
static void duplicate_chosen(PdfObjects *po);
static int text_lines(PdfObjects *po, const SlShape *sh);
static gboolean boxed(const SlPdfObj *o);
static void tv_style(PdfObjects *po, const void *te);
static double line_width(PdfObjects *po, SlShape *sh);
static void group_chosen(PdfObjects *po, gboolean on);
static void lock_chosen(PdfObjects *po);
static gboolean in_table(PdfObjects *po, int page, const SlPdfObj *o);
static gboolean cells_only(PdfObjects *po);
static gboolean e_empty(PdfObjects *po, SlPdfObj *now, gpointer data);
static void table_menu_row(GtkWidget *b, PdfObjects *po);
static void table_rows(GtkWidget *pop, PdfObjects *po, gboolean one);
static GPtrArray *moving(PdfObjects *po);
static fz_rect bounds_of(const SlPdfObj *o);
static SlPdfObj *moved_copy(PdfObjects *po, const SlPdfObj *o, double k, double dx, double dy);
static fz_rect chosen_bounds(PdfObjects *po);
static void put_geo(PdfObjects *po, SlPdfObj *now, const Geo *g);

static const double widths[] = {1, 2, 3, 4, 6, 8, 12};
static const double alphas[] = {1, .9, .75, .5, .25};
static const double spacings[] = {1, 1.15, 1.5, 2};
static const char *const dashes[] = {"———", "– – –", "· · · ·", "– · – ·", "—  —"};
static const char *const fonts[] = {"Carlito", "Caladea", "Liberation Sans", "Liberation Serif", "Liberation Mono", "DejaVu Sans", "DejaVu Serif",
                                    "Noto Sans", "Noto Serif", "Open Sans", "Roboto", "Lato", "Montserrat", "Inter", "PT Sans", "PT Serif",
                                    "Ubuntu", "Cantarell", "Source Sans 3", "Playfair Display", "Oswald", "Merriweather", "Comfortaa"};

static SlColor rgba_color(const GdkRGBA *c) { return sl_rgba(c->red, c->green, c->blue, c->alpha); }
static GdkRGBA color_rgba(SlColor c) { return (GdkRGBA){c.r, c.g, c.b, c.a > 0 ? c.a : 1}; }
static void set_icon(GtkWidget *b, const char *name) {
  GtkWidget *i = od_button_get_icon(b);
  if (i && g_strcmp0(od_icon_get_name(i), name)) od_icon_set_name(i, name);
}

static gboolean text_shape_only(const SlPdfObj *o);
static gboolean is_shape(const SlPdfObj *o) { return !text_shape_only(o) && o && o->kind == SL_PDF_SHAPE && o->shape && !o->svg; }
static gboolean is_icon(const SlPdfObj *o) { return o && o->kind == SL_PDF_SHAPE && o->shape && o->svg; }
static gboolean text_shape_only(const SlPdfObj *o) {
  return o && o->kind == SL_PDF_SHAPE && o->shape && !o->svg && !o->shape->is_line && o->shape->text && o->shape->fill.type == SL_FILL_NONE &&
         (o->shape->line.fill.type == SL_FILL_NONE || o->shape->line.width <= 0);
}
static gboolean is_text(const SlPdfObj *o) { return o && o->shape && o->shape->text && (o->kind == SL_PDF_TEXT || text_shape_only(o)); }

static gboolean is_box(const SlPdfObj *o) { return is_shape(o) || (is_text(o) && boxed(o)); }

static gboolean e_fill(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (!is_box(now) || now->shape->is_line) return FALSE;
  const GdkRGBA *c = data;
  SlShape *sh = now->shape;
  if (!c && is_shape(now) && sh->fill.type != SL_FILL_NONE && (sh->line.fill.type == SL_FILL_NONE || sh->line.width <= 0)) {
    SlColor k = sh->fill.type == SL_FILL_GRAD && sh->fill.n_stops ? sh->fill.stops[0].c : sh->fill.color;
    k.a = 1;
    sl_fill_solid(&sh->line.fill, k);
    sh->line.width = MAX(sh->line.width, 2.5);
    sh->dirty |= SL_DIRTY_LINE;
  }
  if (c) sl_fill_solid(&now->shape->fill, rgba_color(c));
  else sl_fill_clear(&now->shape->fill);
  now->shape->dirty |= SL_DIRTY_FILL;
  return TRUE;
}

static const guint32 grads[][2] = {{0x6a5cff, 0xff6fcd}, {0x1e90ff, 0x00d6c9}, {0x00a037, 0xd4ec52}, {0xff6a00, 0xffe600},
                                   {0xff1f3d, 0xff9a52}, {0x142275, 0x6f85ff}, {0x1f242b, 0x8b93a1}, {0xffd5f0, 0xd2e9ff}};

static gboolean e_grad(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (!is_box(now) || now->shape->is_line) return FALSE;
  const guint32 *g = data;
  SlFill *f = &now->shape->fill;
  sl_fill_clear(f);
  f->type = SL_FILL_GRAD;
  f->n_stops = 2;
  f->stops = g_new0(SlStop, 2);
  f->stops[0] = (SlStop){0, sl_rgb(g[0])};
  f->stops[1] = (SlStop){1, sl_rgb(g[1])};
  f->angle = 45;
  now->shape->dirty |= SL_DIRTY_FILL;
  return TRUE;
}

static gboolean e_line(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (!is_box(now) && !is_icon(now)) return FALSE;
  const GdkRGBA *c = data;
  if (c) {
    sl_fill_solid(&now->shape->line.fill, rgba_color(c));
    if (now->shape->line.width <= 0) now->shape->line.width = 2;
  } else if (!is_icon(now)) sl_fill_clear(&now->shape->line.fill);
  else return FALSE;
  now->shape->dirty |= SL_DIRTY_LINE;
  return TRUE;
}

static gboolean e_width(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (!is_box(now)) return FALSE;
  now->shape->line.width = *(const double *)data;
  if (now->shape->line.fill.type == SL_FILL_NONE) sl_fill_solid(&now->shape->line.fill, sl_rgb(0x3c4043));
  now->shape->dirty |= SL_DIRTY_LINE;
  return TRUE;
}

static gboolean e_dash(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (!is_box(now)) return FALSE;
  now->shape->line.dash = GPOINTER_TO_INT(data);
  if (now->shape->line.fill.type == SL_FILL_NONE || now->shape->line.width <= 0) {
    sl_fill_solid(&now->shape->line.fill, sl_rgb(0x3c4043));
    now->shape->line.width = MAX(now->shape->line.width, 2);
  }
  now->shape->dirty |= SL_DIRTY_LINE;
  return TRUE;
}

static gboolean e_alpha(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (!now->id && now->kind == SL_PDF_TEXT && !now->shape) return FALSE;
  now->alpha = *(const double *)data;
  return TRUE;
}

static SlShape *corner_shape(const SlPdfObj *o) {
  if (!o || !o->shape || o->svg || !free_form(o) || is_line(o) || o->lock || text_shape_only(o)) return NULL;
  if (o->kind == SL_PDF_PICTURE && (o->raw || !o->image || !o->id)) return NULL;
  SlShape *sh = sl_shape_copy(o->shape);
  Geo g = geo_of(o);
  geo_to_shape(&g, sh);
  if (sl_corners_count(sh) > 0) return sh;
  sl_shape_free(sh);
  return NULL;
}

static gboolean round_corners(const SlPdfObj *o) {
  SlShape *sh = corner_shape(o);
  if (sh) sl_shape_free(sh);
  return sh != NULL;
}

static double corner_radius(const SlShape *sh) {
  SlCorner c[SL_CORNERS_MAX];
  int n = sl_corners_get(sh, c);
  double r = 0;
  for (int i = 0; i < n; i++) r = MAX(r, c[i].r);
  return r;
}

static void corners_take(SlPdfObj *o, const SlShape *from) {
  SlShape *to = o->shape;
  g_free(to->prst);
  to->prst = g_strdup(from->prst);
  memcpy(to->adj, from->adj, sizeof to->adj);
  memcpy(to->corner, from->corner, sizeof to->corner);
  to->dirty |= SL_DIRTY_GEOM | SL_DIRTY_FILL | SL_DIRTY_LINE;
  if (o->kind == SL_PDF_PICTURE) o->mask = !shaped(to) ? 0 : to->prst && !strcmp(to->prst, "roundRect") && !sl_corners_own(to) ? 1 : 3;
}

typedef struct { int k; double r; } CornerSet;

static gboolean e_radius(PdfObjects *po, SlPdfObj *now, gpointer data) {
  const CornerSet *c = data;
  SlShape *sh = corner_shape(now);
  if (!sh) return FALSE;
  sl_corners_put(sh, c->k, c->r);
  corners_take(now, sh);
  sl_shape_free(sh);
  return TRUE;
}

static gboolean e_shadow(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (!now->shape || (now->kind == SL_PDF_TEXT && !now->id && !now->shape->text)) return FALSE;
  gboolean on = GPOINTER_TO_INT(data);
  if (now->kind == SL_PDF_PICTURE && !now->image) return FALSE;
  now->shape->shadow = (SlShadow){.on = on, .color = sl_rgba(0, 0, 0, .3), .blur = 12, .dist = 5, .dir = 90, .sx = 1, .sy = 1};
  now->shape->dirty |= SL_DIRTY_FILL;
  return TRUE;
}

static gboolean e_group(PdfObjects *po, SlPdfObj *now, gpointer data) {
  now->group = GPOINTER_TO_INT(data);
  return TRUE;
}

static gboolean e_flip(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (!free_form(now) || now->raw) return FALSE;
  Geo g = geo_of(now);
  if (GPOINTER_TO_INT(data)) g.fv = !g.fv; else g.fh = !g.fh;
  put_geo(po, now, &g);
  return TRUE;
}

static void text_shape_fit(PdfObjects *po, SlPdfObj *now) {
  Geo g = geo_of(now);
  double h = sl_text_height(po->pres, now->shape->text, g.w), x, y, a, b;
  geo_point(&g, -g.w / 2, -g.h / 2, &x, &y);
  g.h = h;
  geo_point(&g, -g.w / 2, -g.h / 2, &a, &b);
  g.x += x - a;
  g.y += y - b;
  put_geo(po, now, &g);
}

enum { T_COLOR, T_SIZE, T_BOLD, T_ITALIC, T_UNDER, T_FONT, T_ALIGN, T_LIST, T_SPACING };
typedef struct { int what; double v; SlColor c; const char *font; } TextEdit;

static gboolean run_edit(SlRun *run, const TextEdit *te) {
  switch (te->what) {
  case T_COLOR: run->color = te->c; run->dirty |= SL_RUN_COLOR; return TRUE;
  case T_SIZE: run->size = te->v; run->dirty |= SL_RUN_SIZE; return TRUE;
  case T_BOLD: run->bold = te->v > 0; run->dirty |= SL_RUN_BOLD; return TRUE;
  case T_ITALIC: run->italic = te->v > 0; run->dirty |= SL_RUN_ITALIC; return TRUE;
  case T_UNDER: run->underline = te->v > 0; run->dirty |= SL_RUN_UNDERLINE; return TRUE;
  case T_FONT: g_free(run->font); run->font = g_strdup(te->font); run->dirty |= SL_RUN_FONT; return TRUE;
  default: return FALSE;
  }
}

static void para_edit(SlPara *pa, double size, const TextEdit *te) {
  if (te->what == T_ALIGN) { pa->align = (SlAlign)CLAMP((int)te->v, 0, 3); pa->align_dirty = TRUE; }
  if (te->what == T_SPACING) { pa->line_pct = te->v; pa->line_pts = 0; pa->spacing_dirty = TRUE; }
  if (te->what == T_LIST) {
    int kind = (int)te->v;
    pa->bullet = kind == 1 ? SL_BULLET_CHAR : kind == 2 ? SL_BULLET_NUM : SL_BULLET_NONE;
    g_free(pa->bu_char);
    pa->bu_char = kind == 1 ? g_strdup("•") : NULL;
    pa->bu_scheme = SL_NUM_ARABIC_PERIOD;
    pa->bu_start = 1;
    pa->bu_size = 1;
    pa->mar_l = kind ? size * 1.3 : 0;
    pa->indent = kind ? -size * 1.3 : 0;
    pa->bullet_dirty = TRUE;
  }
}

static void text_refit(PdfObjects *po, SlPdfObj *now, gboolean one);

static gboolean e_text(PdfObjects *po, SlPdfObj *now, gpointer data) {
  const TextEdit *te = data;
  SlShape *sh = now->shape;
  if (!sh || !sh->text) return FALSE;
  gboolean one = now->kind == SL_PDF_TEXT && text_lines(po, sh) <= 1 && sh->text->n_paras == 1;
  for (int p = 0; p < sh->text->n_paras; p++) {
    SlPara *pa = &sh->text->paras[p];
    double size = pa->n_runs ? pa->runs[0].size : pa->end_size > 0 ? pa->end_size : 12;
    if (te->what == T_SIZE) pa->end_size = te->v;
    para_edit(pa, size, te);
    for (int r = 0; r < pa->n_runs; r++) run_edit(&pa->runs[r], te);
  }
  text_refit(po, now, one && te->what != T_ALIGN && te->what != T_LIST);
  return TRUE;
}

static void text_refit(PdfObjects *po, SlPdfObj *now, gboolean one) {
  SlShape *sh = now->shape;
  sh->dirty |= SL_DIRTY_TEXT;
  if (now->kind == SL_PDF_TEXT) {
    if (one) {
      SlAlign al = sh->text->n_paras ? sh->text->paras[0].align : SL_ALIGN_LEFT;
      double mid = sh->x + sh->w / 2, right = sh->x + sh->w;
      sh->w = po->src->w[po->cpage] * 4;
      sh->w = line_width(po, sh) + sh->text->ins_l + sh->text->ins_r + 1;
      if (al == SL_ALIGN_CENTER) sh->x = mid - sh->w / 2;
      else if (al == SL_ALIGN_RIGHT) sh->x = right - sh->w;
    }
    sh->h = sl_text_height(po->pres, sh->text, sh->w);
  } else if (text_shape_only(now)) text_shape_fit(po, now);
}

static struct { SlShape *sh; double alpha; gboolean box, line, pic; int mask; } style_now;

static const SlRun *first_run(const SlText *t) {
  for (int p = 0; t && p < t->n_paras; p++) if (t->paras[p].n_runs) return &t->paras[p].runs[0];
  return NULL;
}

static void style_copy(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (!o || !o->shape) return;
  if (style_now.sh) sl_shape_free(style_now.sh);
  style_now.sh = sl_shape_copy(o->shape);
  style_now.alpha = o->alpha > 0 ? o->alpha : 1;
  style_now.box = is_box(o);
  style_now.line = is_line(o) || is_icon(o);
  style_now.pic = o->kind == SL_PDF_PICTURE;
  style_now.mask = o->mask;
  od_toast(pv_canvas(po->pv), _("Стиль скопирован"));
}

static gboolean e_style(PdfObjects *po, SlPdfObj *now, gpointer data) {
  SlShape *a = style_now.sh, *b = now->shape;
  if (!b || now->raw) return FALSE;
  if (is_box(now) && (style_now.box || style_now.line)) {
    if (!b->is_line && !style_now.line) sl_fill_copy(&b->fill, &a->fill);
    sl_fill_copy(&b->line.fill, &a->line.fill);
    b->line.width = a->line.width;
    b->line.dash = a->line.dash;
    b->dirty |= SL_DIRTY_FILL | SL_DIRTY_LINE;
    if (round_corners(now) && style_now.box && !a->is_line) { CornerSet c = {-1, corner_radius(a)}; e_radius(po, now, &c); }
  } else if (is_icon(now) && (style_now.line ? a->line.fill.type : a->fill.type) == SL_FILL_SOLID)
    sl_fill_solid(&b->line.fill, style_now.line ? a->line.fill.color : a->fill.color);
  if (now->kind == SL_PDF_PICTURE && style_now.pic && !now->raw) {
    frame_set(now, a->prst);
    memcpy(b->adj, a->adj, sizeof b->adj);
    memcpy(b->corner, a->corner, sizeof b->corner);
    now->mask = style_now.mask;
  }
  if (!b->is_line) b->shadow = a->shadow;
  now->alpha = style_now.alpha;
  const SlRun *r = first_run(a->text);
  if (b->text && r) {
    const SlPara *like = &a->text->paras[0];
    gboolean one = now->kind == SL_PDF_TEXT && text_lines(po, b) <= 1 && b->text->n_paras == 1;
    for (int p = 0; p < b->text->n_paras; p++) {
      SlPara *pa = &b->text->paras[p];
      pa->end_size = r->size;
      pa->align = like->align;
      pa->line_pct = like->line_pct;
      pa->line_pts = like->line_pts;
      pa->align_dirty = pa->spacing_dirty = TRUE;
      for (int k = 0; k < pa->n_runs; k++) {
        SlRun *x = &pa->runs[k];
        x->size = r->size;
        x->bold = r->bold;
        x->italic = r->italic;
        x->underline = r->underline;
        x->strike = r->strike;
        x->color = r->color;
        x->spacing = r->spacing;
        g_free(x->font);
        x->font = g_strdup(r->font);
        x->dirty |= SL_RUN_SIZE | SL_RUN_BOLD | SL_RUN_ITALIC | SL_RUN_COLOR | SL_RUN_FONT | SL_RUN_UNDERLINE | SL_RUN_STRIKE;
      }
    }
    text_refit(po, now, one);
  }
  return TRUE;
}

static void edit_all(PdfObjects *po, EditFn fn, gpointer data, const char *title) {
  if (po->bar_sync) return;
  if (po->tv) { if (fn == e_text) tv_style(po, data); return; }
  edit_chosen(po, fn, data, title);
  after_change(po);
}

static void text_apply(PdfObjects *po, int what, double v, const SlColor *c, const char *title) {
  TextEdit te = {what, v, c ? *c : sl_rgb(0), NULL};
  edit_all(po, e_text, &te, title);
}

static char **recent_colors(void) {
  char *s = od_setting_string("pdf_colors", ""), **v = g_strsplit(s, " ", 11);
  g_free(s);
  return v;
}

static void remember_color(const GdkRGBA *c) {
  char hex[8], **v = recent_colors();
  g_snprintf(hex, sizeof hex, "#%02x%02x%02x", (int)round(c->red * 255), (int)round(c->green * 255), (int)round(c->blue * 255));
  GString *s = g_string_new(hex);
  for (int i = 0, n = 1; v[i] && n < 10; i++) if (strlen(v[i]) == 7 && strcmp(v[i], hex)) { g_string_append_printf(s, " %s", v[i]); n++; }
  od_setting_set_string("pdf_colors", s->str);
  g_string_free(s, TRUE);
  g_strfreev(v);
}

static void color_use(GtkWidget *button, const GdkRGBA *c, gboolean remember) {
  OdColorCb cb = g_object_get_data(G_OBJECT(button), "pe-cb");
  if (remember) remember_color(c);
  od_color_button_set(button, c);
  if (cb) cb(button, c, g_object_get_data(G_OBJECT(button), "pe-data"));
}

static gboolean small_swatch(GtkWidget *w, cairo_t *cr, gpointer data) {
  guint32 a = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(w), "pe-c0")), b = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(w), "pe-c1"));
  int s = gtk_widget_get_allocated_width(w);
  gboolean over = (gtk_widget_get_state_flags(w) & GTK_STATE_FLAG_PRELIGHT) != 0;
  cairo_pattern_t *p = cairo_pattern_create_linear(s * .15, s * .15, s * .85, s * .85);
  cairo_pattern_add_color_stop_rgb(p, 0, (a >> 16 & 255) / 255.0, (a >> 8 & 255) / 255.0, (a & 255) / 255.0);
  cairo_pattern_add_color_stop_rgb(p, 1, (b >> 16 & 255) / 255.0, (b >> 8 & 255) / 255.0, (b & 255) / 255.0);
  cairo_set_source(cr, p);
  cairo_pattern_destroy(p);
  cairo_arc(cr, s / 2.0, s / 2.0, s / 2.0 - 1.5, 0, 2 * G_PI);
  cairo_fill_preserve(cr);
  od_src(cr, 1, over ? .9 : .14);
  cairo_set_line_width(cr, over ? 2 : 1);
  cairo_stroke(cr);
  return TRUE;
}

static GtkWidget *swatch_new(guint32 c0, guint32 c1) {
  GtkWidget *b = gtk_button_new(), *da = gtk_drawing_area_new();
  gtk_button_set_relief(GTK_BUTTON(b), GTK_RELIEF_NONE);
  gtk_widget_set_can_focus(b, FALSE);
  gtk_style_context_add_class(gtk_widget_get_style_context(b), "od-swatch");
  gtk_widget_set_size_request(da, 25, 25);
  g_object_set_data(G_OBJECT(da), "pe-c0", GUINT_TO_POINTER(c0));
  g_object_set_data(G_OBJECT(da), "pe-c1", GUINT_TO_POINTER(c1));
  g_signal_connect(da, "draw", G_CALLBACK(small_swatch), NULL);
  g_signal_connect_swapped(b, "state-flags-changed", G_CALLBACK(gtk_widget_queue_draw), da);
  gtk_container_add(GTK_CONTAINER(b), da);
  return b;
}

static void swatch_clicked(GtkWidget *b, GtkWidget *button) {
  guint32 c = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(b), "pe-v"));
  GdkRGBA k = {(c >> 16 & 255) / 255.0, (c >> 8 & 255) / 255.0, (c & 255) / 255.0, 1};
  gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(button), "od-popover")));
  color_use(button, &k, FALSE);
}

static GtkWidget *swatch_row(GtkWidget *box, const char *caption) {
  GtkWidget *cap = gtk_label_new(caption), *grid = gtk_grid_new();
  gtk_label_set_xalign(GTK_LABEL(cap), 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(cap), "od-ins-cap");
  gtk_grid_set_column_spacing(GTK_GRID(grid), 3);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 3);
  gtk_widget_set_margin_start(grid, 4);
  gtk_widget_set_margin_end(grid, 4);
  gtk_widget_set_margin_bottom(grid, 4);
  gtk_box_pack_start(GTK_BOX(box), cap, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
  return grid;
}

static void count_color(GHashTable *t, SlColor c) {
  if (c.a < .05) return;
  guint32 k = (guint32)round(c.r * 255) << 16 | (guint32)round(c.g * 255) << 8 | (guint32)round(c.b * 255);
  g_hash_table_insert(t, GUINT_TO_POINTER(k + 1), GINT_TO_POINTER(GPOINTER_TO_INT(g_hash_table_lookup(t, GUINT_TO_POINTER(k + 1))) + 1));
}

static void count_fill(GHashTable *t, const SlFill *f) {
  if (f->type == SL_FILL_SOLID) count_color(t, f->color);
  for (int i = 0; f->type == SL_FILL_GRAD && i < f->n_stops; i++) count_color(t, f->stops[i].c);
}

static void colors_shown(GtkWidget *pop, GtkWidget *button) {
  PdfObjects *po = g_object_get_data(G_OBJECT(button), "pe-data");
  GtkWidget *box = g_object_get_data(G_OBJECT(button), "pe-more");
  gtk_container_foreach(GTK_CONTAINER(box), (GtkCallback)(void (*)(void))gtk_widget_destroy, NULL);
  char **v = recent_colors();
  GtkWidget *grid = NULL;
  for (int i = 0, n = 0; v[i] && n < 10; i++) {
    GdkRGBA c;
    if (strlen(v[i]) != 7 || !gdk_rgba_parse(&c, v[i])) continue;
    if (!grid) grid = swatch_row(box, _("Недавние"));
    guint32 k = (guint32)strtoul(v[i] + 1, NULL, 16);
    GtkWidget *b = swatch_new(k, k);
    g_object_set_data(G_OBJECT(b), "pe-v", GUINT_TO_POINTER(k));
    g_signal_connect(b, "clicked", G_CALLBACK(swatch_clicked), button);
    gtk_grid_attach(GTK_GRID(grid), b, n++, 0, 1, 1);
  }
  g_strfreev(v);
  GHashTable *t = g_hash_table_new(g_direct_hash, g_direct_equal);
  GHashTableIter it;
  gpointer key, val;
  g_hash_table_iter_init(&it, po->at);
  while (g_hash_table_iter_next(&it, &key, &val)) {
    GPtrArray *objs = ((Model *)val)->objs;
    for (guint i = 0; i < objs->len && i < 1000; i++) {
      const SlPdfObj *o = objs->pdata[i];
      if (!o->shape) continue;
      count_fill(t, &o->shape->fill);
      if (o->shape->line.width > 0 || is_icon(o)) count_fill(t, &o->shape->line.fill);
      for (int p = 0; o->shape->text && p < o->shape->text->n_paras; p++)
        for (int r = 0; r < o->shape->text->paras[p].n_runs; r++) count_color(t, o->shape->text->paras[p].runs[r].color);
    }
  }
  grid = NULL;
  for (int n = 0; n < 10; n++) {
    guint32 best = 0;
    int most = 0;
    g_hash_table_iter_init(&it, t);
    while (g_hash_table_iter_next(&it, &key, &val))
      if (GPOINTER_TO_INT(val) > most || (GPOINTER_TO_INT(val) == most && GPOINTER_TO_UINT(key) < best)) { most = GPOINTER_TO_INT(val); best = GPOINTER_TO_UINT(key); }
    if (!most) break;
    g_hash_table_remove(t, GUINT_TO_POINTER(best));
    if (!grid) grid = swatch_row(box, _("Цвета документа"));
    GtkWidget *b = swatch_new(best - 1, best - 1);
    g_object_set_data(G_OBJECT(b), "pe-v", GUINT_TO_POINTER(best - 1));
    g_signal_connect(b, "clicked", G_CALLBACK(swatch_clicked), button);
    gtk_grid_attach(GTK_GRID(grid), b, n, 0, 1, 1);
  }
  g_hash_table_unref(t);
  gtk_widget_show_all(box);
}

static GdkRGBA sample(PdfObjects *po, double x, double y) {
  GtkWidget *w = pv_canvas(po->pv);
  GtkAdjustment *ha = gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(w)), *va = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(w));
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, 1);
  cairo_t *cr = cairo_create(s);
  cairo_translate(cr, -floor(x - (ha ? gtk_adjustment_get_value(ha) : 0)), -floor(y - (va ? gtk_adjustment_get_value(va) : 0)));
  po->sampling = TRUE;
  gtk_widget_draw(w, cr);
  po->sampling = FALSE;
  cairo_destroy(cr);
  cairo_surface_flush(s);
  guint32 p = *(guint32 *)(void *)cairo_image_surface_get_data(s);
  cairo_surface_destroy(s);
  return (GdkRGBA){(p >> 16 & 255) / 255.0, (p >> 8 & 255) / 255.0, (p & 255) / 255.0, 1};
}

static void pick_end(PdfObjects *po, gboolean use) {
  GtkWidget *b = po->pick;
  if (!b) return;
  po->pick = NULL;
  pv_set_cursor(po->pv, "default");
  if (use) color_use(b, &po->pick_c, TRUE);
  bar_place(po);
  pv_redraw(po->pv);
}

static void pick_clicked(GtkWidget *row, GtkWidget *button) {
  PdfObjects *po = g_object_get_data(G_OBJECT(button), "pe-data");
  gtk_popover_popdown(GTK_POPOVER(g_object_get_data(G_OBJECT(button), "od-popover")));
  po->pick = button;
  po->pick_x = po->pick_y = NAN;
  if (po->bar) gtk_widget_hide(po->bar);
  gtk_widget_grab_focus(po->tv ? po->tv : pv_canvas(po->pv));
  pv_set_cursor(po->pv, "crosshair");
  od_toast(pv_canvas(po->pv), _("Щёлкните по нужному цвету на странице"));
}

static void grad_clicked(GtkWidget *b, PdfObjects *po) {
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  edit_all(po, e_grad, (gpointer)grads[GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pe-v"))], _("Заливка"));
}

static void custom_color(GtkWidget *row, GtkWidget *button) {
  GtkWidget *pop = g_object_get_data(G_OBJECT(button), "od-popover");
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  GtkWidget *top = gtk_widget_get_toplevel(button);
  GtkWidget *d = gtk_color_chooser_dialog_new(_("Другой цвет"), GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL);
  gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(d), FALSE);
  GdkRGBA *was = g_object_get_data(G_OBJECT(button), "pe-color");
  if (was) gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(d), was);
  gtk_button_set_label(GTK_BUTTON(gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_OK)), _("Выбрать"));
  gtk_button_set_label(GTK_BUTTON(gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL)), _("Отмена"));
  g_object_ref(button);
  if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK && gtk_widget_is_toplevel(gtk_widget_get_toplevel(button))) {
    GdkRGBA c;
    gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(d), &c);
    color_use(button, &c, TRUE);
  }
  g_object_unref(button);
  gtk_widget_destroy(d);
}

static GtkWidget *color_button(const char *icon, const GdkRGBA *initial, gboolean none, OdColorCb cb, gpointer data) {
  GtkWidget *b = od_color_button_new(icon, initial, none, cb, data);
  g_object_set_data(G_OBJECT(b), "pe-cb", cb);
  g_object_set_data(G_OBJECT(b), "pe-data", data);
  GtkWidget *pop = g_object_get_data(G_OBJECT(b), "od-popover");
  if (pop) {
    GtkWidget *more = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), more, FALSE, FALSE, 0);
    gtk_widget_show(more);
    g_object_set_data(G_OBJECT(b), "pe-more", more);
    g_signal_connect(pop, "show", G_CALLBACK(colors_shown), b);
    od_popover_add_separator(pop);
    GtkWidget *drop = od_menu_row_new("color-picker", _("Взять со страницы"), NULL);
    gtk_widget_show_all(drop);
    gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), drop, FALSE, FALSE, 0);
    g_signal_connect(drop, "clicked", G_CALLBACK(pick_clicked), b);
    GtkWidget *row = od_menu_row_new("palette", _("Другой цвет…"), NULL);
    gtk_widget_show_all(row);
    gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), row, FALSE, FALSE, 0);
    g_signal_connect(row, "clicked", G_CALLBACK(custom_color), b);
  }
  return b;
}

static void color_known(GtkWidget *b, const GdkRGBA *c) {
  od_color_button_set(b, c);
  g_object_set_data_full(G_OBJECT(b), "pe-color", c ? g_memdup2(c, sizeof *c) : NULL, g_free);
}

static void fill_picked(GtkWidget *b, const GdkRGBA *c, PdfObjects *po) { edit_all(po, e_fill, (gpointer)c, _("Заливка")); }
static void line_picked(GtkWidget *b, const GdkRGBA *c, PdfObjects *po) { edit_all(po, e_line, (gpointer)c, _("Цвет линии")); }
static void width_picked(GtkWidget *d, int i, PdfObjects *po) {
  if (i >= 0 && i < (int)G_N_ELEMENTS(widths)) edit_all(po, e_width, (gpointer)&widths[i], _("Толщина линии"));
}
static void dash_picked(GtkWidget *d, int i, PdfObjects *po) {
  if (i >= 0 && i < (int)G_N_ELEMENTS(dashes)) edit_all(po, e_dash, GINT_TO_POINTER(i), _("Штрих"));
}
static void alpha_picked(GtkWidget *d, int i, PdfObjects *po) {
  if (i >= 0 && i < (int)G_N_ELEMENTS(alphas)) edit_all(po, e_alpha, (gpointer)&alphas[i], _("Прозрачность"));
}
static void corner_picked(int k, double pt, gpointer po) {
  CornerSet c = {k, pt};
  edit_all(po, e_radius, &c, _("Скругление"));
}

static void radius_clicked(GtkWidget *b, PdfObjects *po) {
  SlShape *sh = corner_shape(obj_of(po, po->cpage, po->cobj));
  if (!sh) return;
  GtkWidget *pop = od_popover_new(b), *box = od_popover_box(pop);
  od_popover_once(pop);
  sl_corner_rows(box, sh, corner_picked, po);
  sl_shape_free(sh);
  gtk_widget_show_all(box);
  gtk_popover_popup(GTK_POPOVER(pop));
}
static void shadow_toggled(GtkToggleButton *b, PdfObjects *po) {
  edit_all(po, e_shadow, GINT_TO_POINTER(gtk_toggle_button_get_active(b)), _("Тень"));
}
static void tcolor_picked(GtkWidget *b, const GdkRGBA *c, PdfObjects *po) {
  if (po->bar_sync || !c) return;
  SlColor k = rgba_color(c);
  text_apply(po, T_COLOR, 0, &k, _("Цвет текста"));
}
static void tsize_picked(GtkWidget *st, double v, PdfObjects *po) { text_apply(po, T_SIZE, CLAMP(v, 1, 999), NULL, _("Размер шрифта")); }
static void bold_toggled(GtkToggleButton *b, PdfObjects *po) { text_apply(po, T_BOLD, gtk_toggle_button_get_active(b), NULL, _("Жирный")); }
static void italic_toggled(GtkToggleButton *b, PdfObjects *po) { text_apply(po, T_ITALIC, gtk_toggle_button_get_active(b), NULL, _("Курсив")); }
static void under_toggled(GtkToggleButton *b, PdfObjects *po) { text_apply(po, T_UNDER, gtk_toggle_button_get_active(b), NULL, _("Подчёркнутый")); }
static void list_toggled(GtkToggleButton *b, PdfObjects *po) { text_apply(po, T_LIST, gtk_toggle_button_get_active(b), NULL, _("Список")); }
static void spacing_picked(GtkWidget *d, int i, PdfObjects *po) {
  if (i >= 0 && i < (int)G_N_ELEMENTS(spacings)) text_apply(po, T_SPACING, spacings[i], NULL, _("Межстрочный интервал"));
}
static void font_picked(GtkWidget *d, int i, PdfObjects *po) {
  GPtrArray *names = g_object_get_data(G_OBJECT(d), "pe-fonts");
  if (po->bar_sync || !names || i < 0 || i >= (int)names->len) return;
  TextEdit te = {T_FONT, 0, sl_rgb(0), names->pdata[i]};
  edit_all(po, e_text, &te, _("Шрифт"));
}
static void align_clicked(GtkWidget *b, PdfObjects *po) {
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  text_apply(po, T_ALIGN, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pe-v")), NULL, _("Выравнивание"));
}

enum { A_LEFT, A_HMID, A_RIGHT, A_TOP, A_VMID, A_BOTTOM, A_DIST_H, A_DIST_V };

static void align_chosen(PdfObjects *po, int how) {
  GPtrArray *mv = moving(po);
  if (!mv->len) { g_ptr_array_unref(mv); return; }
  int page = po->cpage;
  fz_rect u = fz_empty_rect;
  for (guint i = 0; i < mv->len; i++) u = fz_union_rect(u, bounds_of(mv->pdata[i]));
  GPtrArray *units = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
  GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
  for (guint i = 0; i < mv->len; i++) {
    SlPdfObj *o = mv->pdata[i];
    if (o->group && g_hash_table_contains(seen, GINT_TO_POINTER(o->group))) continue;
    GPtrArray *unit = g_ptr_array_new();
    for (guint k = 0; k < mv->len; k++) {
      SlPdfObj *t = mv->pdata[k];
      if (t == o || (o->group && t->group == o->group)) g_ptr_array_add(unit, t);
    }
    if (o->group) g_hash_table_add(seen, GINT_TO_POINTER(o->group));
    g_ptr_array_add(units, unit);
  }
  g_hash_table_unref(seen);
  fz_rect target = units->len == 1 ? fz_make_rect(0, 0, po->src->w[page], po->src->h[page]) : u;
  GArray *ub = g_array_new(FALSE, FALSE, sizeof(fz_rect));
  for (guint i = 0; i < units->len; i++) {
    GPtrArray *unit = units->pdata[i];
    fz_rect r = fz_empty_rect;
    for (guint k = 0; k < unit->len; k++) r = fz_union_rect(r, bounds_of(unit->pdata[k]));
    g_array_append_val(ub, r);
  }
  double *dx = g_new0(double, units->len), *dy = g_new0(double, units->len);
  if (how <= A_BOTTOM) {
    for (guint i = 0; i < units->len; i++) {
      fz_rect r = g_array_index(ub, fz_rect, i);
      if (how == A_LEFT) dx[i] = target.x0 - r.x0;
      if (how == A_HMID) dx[i] = (target.x0 + target.x1) / 2 - (r.x0 + r.x1) / 2;
      if (how == A_RIGHT) dx[i] = target.x1 - r.x1;
      if (how == A_TOP) dy[i] = target.y0 - r.y0;
      if (how == A_VMID) dy[i] = (target.y0 + target.y1) / 2 - (r.y0 + r.y1) / 2;
      if (how == A_BOTTOM) dy[i] = target.y1 - r.y1;
    }
  } else if (units->len >= 3) {
    gboolean h = how == A_DIST_H;
    int *ord = g_new(int, units->len);
    for (guint i = 0; i < units->len; i++) ord[i] = i;
    for (guint i = 1; i < units->len; i++)
      for (guint k = i; k > 0; k--) {
        fz_rect a = g_array_index(ub, fz_rect, ord[k - 1]), b = g_array_index(ub, fz_rect, ord[k]);
        if ((h ? a.x0 + a.x1 : a.y0 + a.y1) <= (h ? b.x0 + b.x1 : b.y0 + b.y1)) break;
        int t = ord[k]; ord[k] = ord[k - 1]; ord[k - 1] = t;
      }
    double total = 0;
    for (guint i = 0; i < units->len; i++) { fz_rect r = g_array_index(ub, fz_rect, i); total += h ? r.x1 - r.x0 : r.y1 - r.y0; }
    fz_rect first = g_array_index(ub, fz_rect, ord[0]), last = g_array_index(ub, fz_rect, ord[units->len - 1]);
    double span = h ? last.x1 - first.x0 : last.y1 - first.y0, gap = (span - total) / (units->len - 1), at = h ? first.x0 : first.y0;
    for (guint j = 0; j < units->len; j++) {
      fz_rect r = g_array_index(ub, fz_rect, ord[j]);
      if (h) { dx[ord[j]] = at - r.x0; at += r.x1 - r.x0 + gap; }
      else { dy[ord[j]] = at - r.y0; at += r.y1 - r.y0 + gap; }
    }
    g_free(ord);
  }
  GPtrArray *olds = g_ptr_array_new(), *nows = g_ptr_array_new();
  for (guint i = 0; i < units->len; i++) {
    GPtrArray *unit = units->pdata[i];
    if (fabs(dx[i]) < 0.01 && fabs(dy[i]) < 0.01) continue;
    for (guint k = 0; k < unit->len; k++) {
      g_ptr_array_add(olds, unit->pdata[k]);
      g_ptr_array_add(nows, moved_copy(po, unit->pdata[k], 1, dx[i], dy[i]));
    }
  }
  GArray *ids = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint k = 0; k < po->sel->len; k++) { SlPdfObj *t = obj_of(po, page, g_array_index(po->sel, int, k)); if (t) g_array_append_val(ids, t->id); }
  if (olds->len && change_many(po, page, olds, nows, _("Выровнять"), 0)) choose_ids(po, page, ids);
  g_array_unref(ids);
  g_free(dx);
  g_free(dy);
  g_array_unref(ub);
  g_ptr_array_unref(units);
  g_ptr_array_unref(olds);
  g_ptr_array_unref(nows);
  g_ptr_array_unref(mv);
  after_change(po);
}

static gboolean all_one_group(PdfObjects *po) {
  GPtrArray *all = sel_objs(po);
  gboolean one = all->len > 1 && ((SlPdfObj *)all->pdata[0])->group != 0;
  for (guint i = 1; one && i < all->len; i++) one = ((SlPdfObj *)all->pdata[i])->group == ((SlPdfObj *)all->pdata[0])->group;
  g_ptr_array_unref(all);
  return one;
}

static void group_chosen(PdfObjects *po, gboolean on) {
  if (on && sel_n(po) < 2) return;
  edit_all(po, e_group, GINT_TO_POINTER(on ? new_id() : 0), on ? _("Сгруппировать") : _("Разгруппировать"));
}

static void lock_chosen(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (!o) return;
  if (cells_only(po)) choose(po, po->cpage, po->cobj, TRUE);
  gboolean on = !o->lock;
  GPtrArray *all = sel_objs(po), *nows = g_ptr_array_new();
  for (guint i = 0; i < all->len; i++) {
    g_mutex_lock(&po->src->lock);
    SlPdfObj *c = sl_pdf_obj_copy(CTX(po), all->pdata[i]);
    g_mutex_unlock(&po->src->lock);
    c->lock = on;
    g_ptr_array_add(nows, c);
  }
  if (all->len) change_many(po, po->cpage, all, nows, on ? _("Заблокировать") : _("Разблокировать"), 0);
  g_ptr_array_unref(all);
  g_ptr_array_unref(nows);
  after_change(po);
}

static void arrange_clicked(GtkWidget *b, PdfObjects *po) {
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  int v = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pe-v"));
  if (v < 100) align_chosen(po, v);
  else if (v < 104) { static const int place[] = {1, 2, -2, -1}; reorder(po, place[v - 100]); }
  else edit_all(po, e_flip, GINT_TO_POINTER(v - 104), _("Отразить"));
}

static void group_clicked(GtkWidget *b, PdfObjects *po) { group_chosen(po, !all_one_group(po)); }
static void lock_clicked(GtkWidget *b, PdfObjects *po) { lock_chosen(po); }
static void delete_clicked(GtkWidget *b, PdfObjects *po) { delete_chosen(po); }
static void dup_clicked(GtkWidget *b, PdfObjects *po) { duplicate_chosen(po); }

static GtkWidget *bar_button(PdfObjects *po, const char *icon, GCallback cb) {
  GtkWidget *b = od_button_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "clicked", cb, po);
  gtk_box_pack_start(GTK_BOX(po->bar), b, FALSE, FALSE, 0);
  return b;
}

static GtkWidget *bar_dropdown(PdfObjects *po, const char *const *items, int n, OdDropdownCb cb, int width) {
  GtkWidget *d = od_dropdown_new(items, n, 0, cb, po);
  gtk_widget_set_size_request(d, od_ui(width), -1);
  gtk_box_pack_start(GTK_BOX(po->bar), d, FALSE, FALSE, 0);
  return d;
}

static GtkWidget *bar_toggle(PdfObjects *po, const char *icon, GCallback cb) {
  GtkWidget *t = od_toggle_new(icon, OD_ICON_EDIT);
  g_signal_connect(t, "toggled", cb, po);
  gtk_box_pack_start(GTK_BOX(po->bar), t, FALSE, FALSE, 0);
  return t;
}

static void pop_grid(GtkWidget *pop, const char *caption, const char *const *icons, const int *vs, int n, GCallback cb, PdfObjects *po) {
  GtkWidget *box = od_popover_box(pop), *cap = gtk_label_new(caption);
  gtk_label_set_xalign(GTK_LABEL(cap), 0);
  gtk_style_context_add_class(gtk_widget_get_style_context(cap), "od-ins-cap");
  gtk_box_pack_start(GTK_BOX(box), cap, FALSE, FALSE, 0);
  GtkWidget *grid = gtk_grid_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(grid), "od-ins-shapes");
  gtk_grid_set_column_spacing(GTK_GRID(grid), 2);
  gtk_widget_set_margin_start(grid, 4);
  gtk_widget_set_margin_end(grid, 4);
  gtk_widget_set_margin_bottom(grid, 4);
  for (int i = 0; i < n; i++) {
    GtkWidget *b = od_button_new(icons[i], OD_ICON_EDIT);
    g_object_set_data(G_OBJECT(b), "pe-v", GINT_TO_POINTER(vs[i]));
    g_signal_connect(b, "clicked", cb, po);
    gtk_grid_attach(GTK_GRID(grid), b, i, 0, 1, 1);
  }
  gtk_box_pack_start(GTK_BOX(box), grid, FALSE, FALSE, 0);
  gtk_widget_show_all(box);
}

static void pop_row(GtkWidget *pop, const char *icon, const char *label, int v, GCallback cb, PdfObjects *po) {
  GtkWidget *row = od_menu_row_new(icon, label, NULL);
  g_object_set_data(G_OBJECT(row), "pe-v", GINT_TO_POINTER(v));
  gtk_widget_show_all(row);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), row, FALSE, FALSE, 0);
  g_signal_connect(row, "clicked", cb, po);
}

static void bar_make(PdfObjects *po) {
  if (po->bar) return;
  od_css_add(".od-objbar { background: #141414; border: 1px solid #333333; border-radius: 9px; padding: 2px; }"
             ".od-objbar button.od-btn { min-height: 28px; min-width: 28px; border-radius: 6px; padding: 0 2px; }"
             ".od-objbar button.od-dropdown { min-height: 28px; border-radius: 6px; padding: 0 6px 0 8px; min-width: 0; }"
             ".od-objbar button.od-btn.od-words { padding: 0 10px 0 6px; }"
             ".od-objbar separator.od-sep { margin: 6px 3px; }"
             ".od-objbar .od-stepper { border-radius: 6px; padding: 0; border-color: transparent; background: transparent; }"
             ".od-objbar .od-stepper button.od-btn { min-height: 28px; min-width: 22px; border-radius: 6px; }"
             ".od-objbar .od-stepper entry { min-height: 26px; }"
             "popover.od-popover label.od-ins-cap { font-size: 12px; font-weight: 600; color: #8a8a8a; margin: 2px 10px 4px 10px; }"
             "popover.od-popover .od-ins-shapes button.od-btn { min-height: 34px; min-width: 34px; border-radius: 7px; }");
  po->bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 1);
  gtk_style_context_add_class(gtk_widget_get_style_context(po->bar), "od-objbar");
  GtkWidget *pop;
  po->bar_crop_done = od_button_new_with_label("check", _("Готово"));
  po->bar_crop_all = od_button_new_with_label("refresh", _("Показать всю картинку"));
  g_signal_connect(po->bar_crop_done, "clicked", G_CALLBACK(crop_done), po);
  g_signal_connect(po->bar_crop_all, "clicked", G_CALLBACK(crop_all), po);
  gtk_style_context_add_class(gtk_widget_get_style_context(po->bar_crop_done), "od-words");
  gtk_style_context_add_class(gtk_widget_get_style_context(po->bar_crop_all), "od-words");
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_crop_done, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_crop_all, FALSE, FALSE, 0);
  po->bar_replace = bar_button(po, "replace", G_CALLBACK(replace_picture));
  po->bar_crop = bar_button(po, "crop", G_CALLBACK(crop_clicked));
  po->bar_mask = od_menu_button_new("shape", NULL, &pop);
  {
    GtkWidget *box = od_popover_box(pop), *cap = gtk_label_new(_("Рамка картинки"));
    gtk_label_set_xalign(GTK_LABEL(cap), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(cap), "od-ins-cap");
    gtk_box_pack_start(GTK_BOX(box), cap, FALSE, FALSE, 0);
    sl_shape_grid(box, G_CALLBACK(frame_picked), po);
    od_popover_add_separator(pop);
    GtkWidget *row = od_menu_row_new("square", _("Без рамки"), NULL);
    g_signal_connect(row, "clicked", G_CALLBACK(frame_none), po);
    gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
    po->bar_out = od_menu_row_new("photo", _("Вынуть картинку из фигуры"), NULL);
    g_signal_connect(po->bar_out, "clicked", G_CALLBACK(out_clicked), po);
    gtk_box_pack_start(GTK_BOX(box), po->bar_out, FALSE, FALSE, 0);
    gtk_widget_show_all(box);
  }
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_mask, FALSE, FALSE, 0);
  po->bar_cut = bar_button(po, "wand", G_CALLBACK(cut_clicked));
  po->bar_restore = bar_button(po, "arrow-back-up", G_CALLBACK(restore_clicked));
  po->bar_fill = color_button("bucket-droplet", NULL, TRUE, (OdColorCb)fill_picked, po);
  pop = g_object_get_data(G_OBJECT(po->bar_fill), "od-popover");
  GtkWidget *more = g_object_get_data(G_OBJECT(po->bar_fill), "pe-more"), *gbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  int at_more = 0;
  gtk_container_child_get(GTK_CONTAINER(od_popover_box(pop)), more, "position", &at_more, NULL);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), gbox, FALSE, FALSE, 0);
  gtk_box_reorder_child(GTK_BOX(od_popover_box(pop)), gbox, at_more);
  GtkWidget *gr = swatch_row(gbox, _("Переход цвета"));
  for (guint i = 0; i < G_N_ELEMENTS(grads); i++) {
    GtkWidget *b = swatch_new(grads[i][0], grads[i][1]);
    g_object_set_data(G_OBJECT(b), "pe-v", GINT_TO_POINTER(i));
    g_signal_connect(b, "clicked", G_CALLBACK(grad_clicked), po);
    gtk_grid_attach(GTK_GRID(gr), b, i, 0, 1, 1);
  }
  gtk_widget_show_all(od_popover_box(pop));
  po->bar_line = color_button("border-style-2", NULL, TRUE, (OdColorCb)line_picked, po);
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_fill, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_line, FALSE, FALSE, 0);
  char *wt[G_N_ELEMENTS(widths)];
  for (guint i = 0; i < G_N_ELEMENTS(widths); i++) wt[i] = g_strdup_printf("%g pt", widths[i]);
  po->bar_width = bar_dropdown(po, (const char *const *)wt, G_N_ELEMENTS(widths), (OdDropdownCb)width_picked, 74);
  for (guint i = 0; i < G_N_ELEMENTS(widths); i++) g_free(wt[i]);
  po->bar_dash = bar_dropdown(po, dashes, G_N_ELEMENTS(dashes), (OdDropdownCb)dash_picked, 84);
  po->bar_radius = gtk_button_new();
  GtkWidget *rbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4), *rlab = gtk_label_new("0 pt");
  gtk_box_pack_start(GTK_BOX(rbox), od_icon_new("border-radius", 18), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(rbox), rlab, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(po->bar_radius), rbox);
  gtk_style_context_add_class(gtk_widget_get_style_context(po->bar_radius), "od-dropdown");
  gtk_widget_set_can_focus(po->bar_radius, FALSE);
  g_object_set_data(G_OBJECT(po->bar_radius), "pe-label", rlab);
  g_signal_connect(po->bar_radius, "clicked", G_CALLBACK(radius_clicked), po);
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_radius, FALSE, FALSE, 0);
  GdkRGBA black = {0, 0, 0, 1};
  po->bar_tcolor = color_button("text-color", &black, FALSE, (OdColorCb)tcolor_picked, po);
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_tcolor, FALSE, FALSE, 0);
  GPtrArray *have = g_ptr_array_new();
  PangoFontFamily **fams = NULL;
  int nf = 0;
  pango_font_map_list_families(pango_cairo_font_map_get_default(), &fams, &nf);
  for (guint i = 0; i < G_N_ELEMENTS(fonts); i++)
    for (int k = 0; k < nf; k++)
      if (!g_ascii_strcasecmp(pango_font_family_get_name(fams[k]), fonts[i])) { g_ptr_array_add(have, (gpointer)fonts[i]); break; }
  g_free(fams);
  if (!have->len) g_ptr_array_add(have, (gpointer) "Sans");
  po->bar_font = bar_dropdown(po, (const char *const *)have->pdata, have->len, (OdDropdownCb)font_picked, 128);
  g_object_set_data_full(G_OBJECT(po->bar_font), "pe-fonts", have, (GDestroyNotify)g_ptr_array_unref);
  po->bar_size = od_stepper_new(12, 1, 400, (OdStepperCb)tsize_picked, po);
  stepper_tune(po->bar_size, 3);
  gtk_widget_set_valign(po->bar_size, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_size, FALSE, FALSE, 0);
  po->bar_bold = bar_toggle(po, "bold", G_CALLBACK(bold_toggled));
  po->bar_italic = bar_toggle(po, "italic", G_CALLBACK(italic_toggled));
  po->bar_under = bar_toggle(po, "underline", G_CALLBACK(under_toggled));
  po->bar_align = od_menu_button_new("align-left", NULL, &pop);
  static const char *const aicons[] = {"align-left", "align-center", "align-right", "align-justified"};
  static const int av[] = {SL_ALIGN_LEFT, SL_ALIGN_CENTER, SL_ALIGN_RIGHT, SL_ALIGN_JUSTIFY};
  pop_grid(pop, _("Выравнивание"), aicons, av, 4, G_CALLBACK(align_clicked), po);
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_align, FALSE, FALSE, 0);
  po->bar_list = bar_toggle(po, "list", G_CALLBACK(list_toggled));
  static const char *const sp[] = {"1", "1.15", "1.5", "2"};
  po->bar_spacing = bar_dropdown(po, sp, G_N_ELEMENTS(sp), (OdDropdownCb)spacing_picked, 64);
  po->bar_shadow = bar_toggle(po, "shadow", G_CALLBACK(shadow_toggled));
  char *at[G_N_ELEMENTS(alphas)];
  for (guint i = 0; i < G_N_ELEMENTS(alphas); i++) at[i] = g_strdup_printf("%d%%", (int)round(alphas[i] * 100));
  po->bar_alpha = bar_dropdown(po, (const char *const *)at, G_N_ELEMENTS(alphas), (OdDropdownCb)alpha_picked, 74);
  for (guint i = 0; i < G_N_ELEMENTS(alphas); i++) g_free(at[i]);
  po->bar_sep1 = od_separator_new();
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_sep1, FALSE, FALSE, 0);
  po->bar_arrange = od_menu_button_new("stack-2", NULL, &pop);
  pop_row(pop, "stack-front", _("На передний план"), 100, G_CALLBACK(arrange_clicked), po);
  pop_row(pop, "stack-forward", _("Вперёд"), 101, G_CALLBACK(arrange_clicked), po);
  pop_row(pop, "stack-backward", _("Назад"), 102, G_CALLBACK(arrange_clicked), po);
  pop_row(pop, "stack-back", _("На задний план"), 103, G_CALLBACK(arrange_clicked), po);
  od_popover_add_separator(pop);
  static const char *const al[] = {"layout-align-left", "layout-align-center", "layout-align-right", "layout-align-top", "layout-align-middle", "layout-align-bottom"};
  static const int alv[] = {A_LEFT, A_HMID, A_RIGHT, A_TOP, A_VMID, A_BOTTOM};
  pop_grid(pop, _("Выровнять"), al, alv, 6, G_CALLBACK(arrange_clicked), po);
  static const char *const di[] = {"layout-distribute-vertical", "layout-distribute-horizontal", "flip-vertical", "flip-horizontal"};
  static const int dv[] = {A_DIST_H, A_DIST_V, 104, 105};
  pop_grid(pop, _("Распределить и отразить"), di, dv, 4, G_CALLBACK(arrange_clicked), po);
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_arrange, FALSE, FALSE, 0);
  po->bar_table = od_menu_button_new("table", NULL, &pop);
  table_rows(pop, po, FALSE);
  gtk_box_pack_start(GTK_BOX(po->bar), po->bar_table, FALSE, FALSE, 0);
  po->bar_group = bar_button(po, "box-multiple", G_CALLBACK(group_clicked));
  po->bar_lock = bar_button(po, "lock-open", G_CALLBACK(lock_clicked));
  po->bar_dup = bar_button(po, "copy", G_CALLBACK(dup_clicked));
  po->bar_trash = bar_button(po, "trash", G_CALLBACK(delete_clicked));
  od_hint_set(po->bar_crop_done, _("Готово"), "Enter", NULL);
  od_hint_set(po->bar_mask, _("Рамка картинки"), NULL, _("Любая фигура. Перетащите картинку на фигуру или вставьте её, когда фигура выбрана"));
  od_hint_set(po->bar_cut, _("Убрать фон"), NULL, _("На этом компьютере, без сети. Щелчками по картинке можно поправить"));
  od_hint_set(po->bar_restore, _("Восстановить фон"), NULL, NULL);
  od_hint_set(po->bar_crop_all, _("Показать всю картинку"), NULL, NULL);
  od_hint_set(po->bar_replace, _("Заменить картинку"), NULL, _("Другая картинка встанет на место этой, в тех же границах"));
  od_hint_set(po->bar_crop, _("Обрезать"), NULL, _("Двойной щелчок по картинке. Тяните края, а саму картинку двигайте внутри рамки"));
  od_hint_set(po->bar_fill, _("Заливка"), NULL, NULL);
  od_hint_set(po->bar_line, _("Контур"), NULL, NULL);
  od_hint_set(po->bar_table, _("Строки и столбцы"), NULL, _("Границы ячеек можно тянуть мышью, Tab переходит к следующей ячейке"));
  od_hint_set(po->bar_dup, _("Дублировать"), "Ctrl+D", _("Ещё раз Ctrl+D повторит и сдвиг"));
  od_hint_set(po->bar_trash, _("Удалить"), "Delete", NULL);
  gtk_widget_show_all(po->bar);
  gtk_widget_set_no_show_all(po->bar, TRUE);
  gtk_widget_hide(po->bar);
  gtk_layout_put(GTK_LAYOUT(pv_canvas(po->pv)), po->bar, 0, 0);
}

static int nearest(const double *v, int n, double x) {
  int k = 0;
  for (int i = 0; i < n; i++) if (fabs(v[i] - x) < fabs(v[k] - x)) k = i;
  return k;
}

static void tv_look(PdfObjects *po, const SlRun **r, const SlPara **pa);

static void bar_sync(PdfObjects *po, SlPdfObj *o) {
  SlShape *sh = o->shape;
  int n = sel_n(po);
  gboolean many = n > 1, lock = o->lock, free = !lock;
  gboolean typing = po->tv != NULL;
  gboolean shape = !many && is_shape(o) && !typing, icon = !many && is_icon(o), text = TRUE, box = !many && is_box(o) && !typing;
  gboolean pic = !many && o->kind == SL_PDF_PICTURE, real_pic = pic && o->image;
  GPtrArray *all = sel_objs(po);
  gboolean any_shape = FALSE;
  for (guint i = 0; i < all->len; i++) {
    any_shape |= is_box(all->pdata[i]) && !((SlPdfObj *)all->pdata[i])->shape->is_line;
    text &= is_text(all->pdata[i]);
  }
  g_ptr_array_unref(all);
  if (typing) text = TRUE;
  gboolean table = (typing || !many || all_one_group(po)) && in_table(po, po->cpage, o);
  po->bar_sync = TRUE;
  gtk_widget_set_visible(po->bar_crop_done, po->cropping);
  gtk_widget_set_visible(po->bar_crop_all, po->cropping);
  if (po->cropping) {
    GList *l = gtk_container_get_children(GTK_CONTAINER(po->bar));
    for (GList *i = l; i; i = i->next) if (i->data != po->bar_crop_done && i->data != po->bar_crop_all) gtk_widget_hide(i->data);
    g_list_free(l);
    po->bar_sync = FALSE;
    return;
  }
  gtk_widget_set_visible(po->bar_crop, free && real_pic);
  gtk_widget_set_visible(po->bar_replace, free && pic);
  gtk_widget_set_visible(po->bar_mask, free && real_pic);
  gtk_widget_set_visible(po->bar_cut, free && real_pic && !many);
  gtk_widget_set_visible(po->bar_restore, free && real_pic && !many && o->orig);
  gtk_widget_set_visible(po->bar_fill, free && (box ? !sh->is_line : many && any_shape));
  gtk_widget_set_visible(po->bar_line, free && (box || icon || (many && any_shape)));
  gtk_widget_set_visible(po->bar_width, free && shape);
  gtk_widget_set_visible(po->bar_dash, free && shape);
  gtk_widget_set_visible(po->bar_radius, free && round_corners(o) && !many && !typing);
  gtk_widget_set_visible(po->bar_tcolor, free && text);
  gtk_widget_set_visible(po->bar_font, free && text);
  gtk_widget_set_visible(po->bar_size, free && text);
  gtk_widget_set_visible(po->bar_bold, free && text);
  gtk_widget_set_visible(po->bar_italic, free && text);
  gtk_widget_set_visible(po->bar_under, free && text);
  gtk_widget_set_visible(po->bar_align, free && text);
  gtk_widget_set_visible(po->bar_list, free && text);
  gtk_widget_set_visible(po->bar_spacing, free && text);
  gtk_widget_set_visible(po->bar_shadow, free && (shape || real_pic || (text && !many && !typing)) && !(shape && sh->is_line));
  gtk_widget_set_visible(po->bar_alpha, free && !typing);
  gtk_widget_set_visible(po->bar_sep1, free && !typing);
  gtk_widget_set_visible(po->bar_arrange, free && !typing);
  gtk_widget_set_visible(po->bar_group, free && !typing && !table && (many || o->group));
  gtk_widget_set_visible(po->bar_table, free && table);
  gtk_widget_set_visible(po->bar_lock, !typing);
  gtk_widget_set_visible(po->bar_dup, !typing);
  gtk_widget_set_visible(po->bar_trash, free && !typing);
  set_icon(po->bar_lock, lock ? "lock" : "lock-open");
  od_hint_set(po->bar_lock, lock ? _("Разблокировать") : _("Заблокировать"), "Ctrl+Shift+L", lock ? NULL : _("Объект не сдвинется и не изменится случайно"));
  gboolean together = all_one_group(po);
  od_hint_set(po->bar_group, together ? _("Разгруппировать") : _("Сгруппировать"), together ? "Ctrl+Shift+G" : "Ctrl+G", NULL);
  if (box || icon) {
    GdkRGBA f = color_rgba(sh->fill.color), l = color_rgba(sh->line.fill.color);
    if (sh->fill.type == SL_FILL_GRAD && sh->fill.n_stops) f = color_rgba(sh->fill.stops[0].c);
    color_known(po->bar_fill, sh->fill.type == SL_FILL_SOLID || sh->fill.type == SL_FILL_GRAD ? &f : NULL);
    color_known(po->bar_line, sh->line.fill.type == SL_FILL_SOLID && (sh->line.width > 0 || icon) ? &l : NULL);
    od_dropdown_set_active(po->bar_width, nearest(widths, G_N_ELEMENTS(widths), sh->line.width));
    od_dropdown_set_active(po->bar_dash, CLAMP(sh->line.dash, 0, (int)G_N_ELEMENTS(dashes) - 1));
    SlShape *rs = corner_shape(o);
    if (rs) {
      char t[32];
      g_snprintf(t, sizeof t, _("%g пт"), round(corner_radius(rs)));
      gtk_label_set_text(g_object_get_data(G_OBJECT(po->bar_radius), "pe-label"), t);
      sl_shape_free(rs);
    }
  }
  if (sh) gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(po->bar_shadow), sh->shadow.on);
  if (real_pic) gtk_widget_set_visible(po->bar_out, framed(o));
  if (text) {
    const SlRun *r = NULL;
    const SlPara *pa = NULL;
    if (typing) tv_look(po, &r, &pa);
    else {
      for (int p = 0; p < sh->text->n_paras && !r; p++) if (sh->text->paras[p].n_runs) r = &sh->text->paras[p].runs[0];
      pa = sh->text->n_paras ? &sh->text->paras[0] : NULL;
    }
    if (r) {
      GdkRGBA c = color_rgba(r->color);
      color_known(po->bar_tcolor, &c);
      od_stepper_set_value(po->bar_size, round(r->size * 10) / 10);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(po->bar_bold), r->bold);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(po->bar_italic), r->italic);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(po->bar_under), r->underline);
      GPtrArray *names = g_object_get_data(G_OBJECT(po->bar_font), "pe-fonts");
      const char *fam = sl_font_family(r->font);
      int fi = -1;
      for (guint i = 0; names && i < names->len; i++) if (fam && !g_ascii_strcasecmp(names->pdata[i], fam)) fi = i;
      if (fi >= 0) od_dropdown_set_active(po->bar_font, fi);
      else od_dropdown_set_text(po->bar_font, fam ? fam : "");
    } else {
      if (pa) od_stepper_set_value(po->bar_size, round(pa->end_size * 10) / 10);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(po->bar_bold), FALSE);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(po->bar_italic), FALSE);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(po->bar_under), FALSE);
    }
    if (pa) {
      static const char *const aicons[] = {"align-left", "align-center", "align-right", "align-justified"};
      set_icon(po->bar_align, aicons[CLAMP(pa->align, 0, 3)]);
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(po->bar_list), pa->bullet != SL_BULLET_NONE);
      od_dropdown_set_active(po->bar_spacing, nearest(spacings, G_N_ELEMENTS(spacings), pa->line_pct > 0 ? pa->line_pct : 1));
    }
  }
  od_dropdown_set_active(po->bar_alpha, nearest(alphas, G_N_ELEMENTS(alphas), o->alpha > 0 ? o->alpha : 1));
  po->bar_sync = FALSE;
}

static fz_rect chosen_bounds(PdfObjects *po) {
  GPtrArray *all = sel_objs(po);
  fz_rect u = fz_empty_rect;
  for (guint i = 0; i < all->len; i++) u = fz_union_rect(u, bounds_of(all->pdata[i]));
  g_ptr_array_unref(all);
  return u;
}

static void bar_place(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  gboolean show = o && po->drag == D_NONE && !po->pick;
  if (!show) { if (po->bar) gtk_widget_hide(po->bar); return; }
  bar_make(po);
  bar_sync(po, o);
  gtk_widget_show(po->bar);
  int bw, bh;
  gtk_widget_get_preferred_width(po->bar, NULL, &bw);
  gtk_widget_get_preferred_height(po->bar, NULL, &bh);
  fz_rect u = sel_n(po) > 1 ? chosen_bounds(po) : o->box;
  Model *m = o->group && in_table(po, po->cpage, o) ? model_of(po, po->cpage, FALSE) : NULL;
  for (guint i = 0; m && i < m->objs->len; i++)
    if (((SlPdfObj *)m->objs->pdata[i])->group == o->group) u = fz_union_rect(u, bounds_of(m->objs->pdata[i]));
  double x0, y0, x1, y1;
  pv_to_canvas(po->pv, po->cpage, u.x0, u.y0, &x0, &y0);
  pv_to_canvas(po->pv, po->cpage, u.x1, u.y1, &x1, &y1);
  if (po->tv) {
    int ty;
    gtk_container_child_get(GTK_CONTAINER(pv_canvas(po->pv)), po->tv, "y", &ty, NULL);
    y1 = MAX(y1, ty + gtk_widget_get_allocated_height(po->tv));
  }
  GtkWidget *c = pv_canvas(po->pv);
  GtkAdjustment *va = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(c)), *ha = gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(c));
  double top = va ? gtk_adjustment_get_value(va) : 0, gap = od_ui(10);
  double y = y0 - bh - gap;
  if (y < top + 4) y = y1 + gap + (!po->tv && !po->cropping && can_turn(po) ? od_ui(40) : 0);
  if (va && y + bh > top + gtk_adjustment_get_page_size(va) - 4) y = MAX(y0 > top ? y0 + gap : 0, top + gap);
  double x = (x0 + x1 - bw) / 2;
  if (ha) x = CLAMP(x, gtk_adjustment_get_value(ha) + 8, MAX(gtk_adjustment_get_value(ha) + 8, gtk_adjustment_get_value(ha) + gtk_adjustment_get_page_size(ha) - bw - 8));
  gtk_layout_move(GTK_LAYOUT(c), po->bar, (int)round(x), (int)round(y));
  gtk_widget_show(po->bar);
}

static gboolean boxed(const SlPdfObj *o) {
  return o && o->id && o->shape && (o->group || o->shape->fill.type != SL_FILL_NONE || (o->shape->line.fill.type != SL_FILL_NONE && o->shape->line.width > 0));
}

static double tv_scale(PdfObjects *po) { return pv_scale(po->pv); }

static void run_style(GtkTextTag *t, const SlRun *r, double k) {
  PangoFontDescription *fd = pango_font_description_new();
  pango_font_description_set_family(fd, sl_font_family(r->font));
  pango_font_description_set_weight(fd, r->bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
  pango_font_description_set_style(fd, r->italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
  pango_font_description_set_absolute_size(fd, MAX(1, r->size * k) * PANGO_SCALE);
  GdkRGBA c = {r->color.r, r->color.g, r->color.b, r->color.a > 0.02 ? r->color.a : 1};
  g_object_set(t, "font-desc", fd, "foreground-rgba", &c, "underline", r->underline ? PANGO_UNDERLINE_SINGLE : PANGO_UNDERLINE_NONE,
               "strikethrough", r->strike, "letter-spacing", (int)(r->spacing * k * PANGO_SCALE), NULL);
  pango_font_description_free(fd);
}

static void para_style(GtkTextTag *t, const SlPara *pa, double k, gboolean first) {
  static const GtkJustification j[] = {GTK_JUSTIFY_LEFT, GTK_JUSTIFY_CENTER, GTK_JUSTIFY_RIGHT, GTK_JUSTIFY_FILL};
  double size = pa->n_runs ? pa->runs[0].size : pa->end_size > 0 ? pa->end_size : 12;
  double extra = pa->line_pts > 0 ? MAX(0, pa->line_pts - size * 1.17) : MAX(0, ((pa->line_pct > 0 ? pa->line_pct : 1) - 1) * size * 1.17);
  gboolean bullet = pa->bullet != SL_BULLET_NONE;
  g_object_set(t, "justification", j[CLAMP(pa->align, 0, 3)], "left-margin", (int)round(MAX(0, pa->mar_l) * k),
               "indent", bullet ? 0 : (int)round(pa->indent * k), "pixels-above-lines", (int)round(((first ? 0 : pa->spc_bef) + extra) * k),
               "pixels-below-lines", (int)round(pa->spc_aft * k), "pixels-inside-wrap", (int)round(extra * k), NULL);
}

static void free_run(gpointer p) { sl_run_clear(p); g_free(p); }
static void free_para(gpointer p) { sl_para_clear(p); g_free(p); }

static GtkTextTag *run_tag(GtkTextBuffer *b, const SlRun *r, double k) {
  GtkTextTag *t = gtk_text_buffer_create_tag(b, NULL, NULL);
  SlRun *c = g_new0(SlRun, 1);
  sl_run_copy(c, r);
  g_clear_pointer(&c->text, g_free);
  c->kind = SL_RUN_TEXT;
  g_object_set_data_full(G_OBJECT(t), "pe-run", c, free_run);
  run_style(t, c, k);
  return t;
}

static GtkTextTag *para_tag(GtkTextBuffer *b, const SlPara *pa, double k, int index) {
  GtkTextTag *t = gtk_text_buffer_create_tag(b, NULL, NULL);
  SlPara *c = g_new0(SlPara, 1);
  sl_para_copy(c, pa);
  g_object_set_data_full(G_OBJECT(t), "pe-para", c, free_para);
  g_object_set_data(G_OBJECT(t), "pe-first", GINT_TO_POINTER(index == 0));
  para_style(t, c, k, index == 0);
  return t;
}

static GtkTextTag *tag_at(const GtkTextIter *it, const char *key) {
  GSList *tags = gtk_text_iter_get_tags(it);
  GtkTextTag *r = NULL;
  for (GSList *l = tags; l; l = l->next)
    if (g_object_get_data(l->data, key)) r = l->data;
  g_slist_free(tags);
  return r;
}

static void restyle_tag(GtkTextTag *t, gpointer data) {
  double k = *(double *)data;
  SlRun *r = g_object_get_data(G_OBJECT(t), "pe-run");
  SlPara *p = g_object_get_data(G_OBJECT(t), "pe-para");
  if (r) run_style(t, r, k);
  if (p) para_style(t, p, k, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(t), "pe-first")));
  if (p && g_object_get_data(G_OBJECT(t), "pe-left")) g_object_set(t, "justification", GTK_JUSTIFY_LEFT, NULL);
}

static void typed(GtkTextBuffer *b, GtkTextIter *end, char *text, int len, PdfObjects *po) {
  GtkTextIter start = *end, near;
  gtk_text_iter_backward_chars(&start, g_utf8_strlen(text, len));
  near = start;
  gboolean before = gtk_text_iter_backward_char(&near);
  if (!before) near = *end;
  GtkTextTag *rt = tag_at(&near, "pe-run"), *pt = tag_at(&near, "pe-para");
  if (!rt) rt = g_object_get_data(G_OBJECT(b), "pe-default-run");
  if (!pt) pt = g_object_get_data(G_OBJECT(b), "pe-default-para");
  if (rt && !tag_at(&start, "pe-run")) gtk_text_buffer_apply_tag(b, rt, &start, end);
  if (pt) gtk_text_buffer_apply_tag(b, pt, &start, end);
}

static void add_run(SlPara *pa, const SlRun *like, const char *text, SlRunKind kind) {
  pa->runs = g_renew(SlRun, pa->runs, pa->n_runs + 1);
  SlRun *r = &pa->runs[pa->n_runs++];
  memset(r, 0, sizeof *r);
  sl_run_copy(r, like);
  g_free(r->text);
  r->text = g_strdup(kind == SL_RUN_BREAK ? "" : text);
  r->kind = kind;
  r->dirty |= SL_RUN_SIZE | SL_RUN_BOLD | SL_RUN_ITALIC | SL_RUN_COLOR | SL_RUN_FONT;
}

static SlText *typed_text(GtkTextBuffer *b, const SlText *old) {
  SlText *t = sl_text_copy(old);
  for (int i = 0; i < t->n_paras; i++) sl_para_clear(&t->paras[i]);
  g_free(t->paras);
  t->paras = NULL;
  t->n_paras = 0;
  GtkTextTag *drt = g_object_get_data(G_OBJECT(b), "pe-default-run"), *dpt = g_object_get_data(G_OBJECT(b), "pe-default-para");
  int lines = gtk_text_buffer_get_line_count(b);
  for (int i = 0; i < lines; i++) {
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_line(b, &s, i);
    e = s;
    if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
    GtkTextTag *pt = tag_at(&s, "pe-para");
    if (!pt && i > 0) { GtkTextIter p = s; gtk_text_iter_backward_char(&p); pt = tag_at(&p, "pe-para"); }
    if (!pt) pt = dpt;
    SlPara *pa = sl_text_add_para(t);
    if (pt) {
      const SlPara *like = g_object_get_data(G_OBJECT(pt), "pe-para");
      sl_para_copy(pa, like);
      for (int k = 0; k < pa->n_runs; k++) sl_run_clear(&pa->runs[k]);
      g_free(pa->runs);
      pa->runs = NULL;
      pa->n_runs = 0;
    }
    pa->spacing_dirty = pa->align_dirty = pa->bullet_dirty = TRUE;
    GtkTextIter a = s;
    while (gtk_text_iter_compare(&a, &e) < 0) {
      GtkTextIter n = a;
      if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL) || gtk_text_iter_compare(&n, &e) > 0) n = e;
      if (gtk_text_iter_compare(&n, &a) <= 0) { n = a; gtk_text_iter_forward_char(&n); }
      GtkTextTag *rt = tag_at(&a, "pe-run");
      const SlRun *like = g_object_get_data(G_OBJECT(rt ? rt : drt), "pe-run");
      char *txt = gtk_text_buffer_get_text(b, &a, &n, FALSE);
      char **parts = g_strsplit(txt, " ", -1);
      for (int k = 0; parts[k]; k++) {
        if (k) add_run(pa, like, "", SL_RUN_BREAK);
        if (*parts[k]) {
          SlRun *last = pa->n_runs ? &pa->runs[pa->n_runs - 1] : NULL;
          if (last && last->kind == SL_RUN_TEXT && last->size == like->size && last->bold == like->bold && last->italic == like->italic &&
              last->underline == like->underline && last->strike == like->strike && !memcmp(&last->color, &like->color, sizeof(SlColor)) &&
              !g_strcmp0(last->font, like->font)) {
            char *j = g_strconcat(last->text, parts[k], NULL);
            g_free(last->text);
            last->text = j;
          } else add_run(pa, like, parts[k], SL_RUN_TEXT);
        }
      }
      g_strfreev(parts);
      g_free(txt);
      a = n;
    }
    if (!pa->n_runs) {
      GtkTextTag *rt = tag_at(&s, "pe-run");
      const SlRun *like = g_object_get_data(G_OBJECT(rt ? rt : drt), "pe-run");
      pa->end_size = like->size;
    } else pa->end_size = pa->runs[pa->n_runs - 1].size;
  }
  return t;
}

static gboolean text_empty(const SlText *t) {
  char *s = sl_text_plain(t);
  gboolean e = !*g_strstrip(s);
  g_free(s);
  return e;
}

static void text_area(const SlPdfObj *o, double *x, double *y, double *w, double *h) {
  const SlShape *sh = o->shape;
  const SlText *t = sh->text;
  double b[4] = {0, 0, sh->w, sh->h}, il = t ? t->ins_l : 0, it = t ? t->ins_t : 0, ir = t ? t->ins_r : 0, ib = t ? t->ins_b : 0;
  if (o->kind == SL_PDF_SHAPE) sl_shape_text_box(sh, sh->w, sh->h, b);
  *x = sh->x + b[0] + il;
  *y = sh->y + b[1] + it;
  *w = MAX(1, b[2] - il - ir);
  *h = MAX(1, b[3] - it - ib);
}

static void tv_place(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->tpage, po->tobj);
  if (!po->tv || !o) return;
  double k = tv_scale(po);
  if (fabs(k - po->tk) > 1e-6) {
    po->tk = k;
    gtk_text_tag_table_foreach(gtk_text_buffer_get_tag_table(gtk_text_view_get_buffer(GTK_TEXT_VIEW(po->tv))), restyle_tag, &k);
  }
  SlShape *sh = o->shape;
  double il = sh->text ? sh->text->ins_l : 0, ir = sh->text ? sh->text->ins_r : 0, ax, ay, aw, ah;
  text_area(o, &ax, &ay, &aw, &ah);
  if (!po->one_line) gtk_widget_set_size_request(po->tv, MAX(8, (int)ceil(aw * k)), -1);
  else gtk_widget_set_size_request(po->tv, -1, -1);
  int w = gtk_widget_get_allocated_width(po->tv), nat;
  gtk_widget_get_preferred_width(po->tv, NULL, &nat);
  if (po->one_line) w = MAX(nat, 8);
  double x, y;
  if (sh->text && sh->text->anchor != SL_ANCHOR_TOP) {
    int hn;
    gtk_widget_get_preferred_height_for_width(po->tv, MAX(8, (int)ceil(aw * k)), NULL, &hn);
    ay += (ah - hn / k) * (sh->text->anchor == SL_ANCHOR_MIDDLE ? .5 : 1);
  }
  pv_to_canvas(po->pv, po->tpage, ax, ay, &x, &y);
  SlAlign al = sh->text && sh->text->n_paras ? sh->text->paras[0].align : SL_ALIGN_LEFT;
  if (po->one_line && al == SL_ALIGN_CENTER) { double cx, cy; pv_to_canvas(po->pv, po->tpage, po->tcenter + (il - ir) / 2, sh->y, &cx, &cy); x = cx - w / 2.0; }
  if (po->one_line && al == SL_ALIGN_RIGHT) { double rx, ry; pv_to_canvas(po->pv, po->tpage, po->tright - ir, sh->y, &rx, &ry); x = rx - w; }
  gtk_layout_move(GTK_LAYOUT(pv_canvas(po->pv)), po->tv, (int)round(x), (int)round(y));
}

static gboolean tv_replace(gpointer data) {
  PdfObjects *po = data;
  po->tv_idle = 0;
  if (po->tv && !po->one_line) { tv_place(po); bar_place(po); }
  if (po->tv && po->one_line) {
    int x, y, w = gtk_widget_get_allocated_width(po->tv), nat = 0;
    gtk_widget_get_preferred_width(po->tv, NULL, &nat);
    w = MAX(w, nat);
    gtk_container_child_get(GTK_CONTAINER(pv_canvas(po->pv)), po->tv, "x", &x, "y", &y, NULL);
    SlPdfObj *o = obj_of(po, po->tpage, po->tobj);
    SlAlign al = o && o->shape->text && o->shape->text->n_paras ? o->shape->text->paras[0].align : SL_ALIGN_LEFT;
    double px, py, cx = x, il = o && o->shape->text ? o->shape->text->ins_l : 0, ir = o && o->shape->text ? o->shape->text->ins_r : 0;
    if (o && al == SL_ALIGN_CENTER) { pv_to_canvas(po->pv, po->tpage, po->tcenter + (il - ir) / 2, 0, &px, &py); cx = px - w / 2.0; }
    if (o && al == SL_ALIGN_RIGHT) { pv_to_canvas(po->pv, po->tpage, po->tright - ir, 0, &px, &py); cx = px - w; }
    if (fabs(cx - x) >= 1) gtk_layout_move(GTK_LAYOUT(pv_canvas(po->pv)), po->tv, (int)round(cx), y);
    if (w != po->tv_w) gtk_widget_queue_resize(po->tv);
    po->tv_w = w;
    pv_redraw(po->pv);
  }
  return G_SOURCE_REMOVE;
}

static gboolean caret_place(gpointer data) {
  PdfObjects *po = data;
  po->caret_idle = 0;
  if (!po->tv || !po->caret_pending) return G_SOURCE_REMOVE;
  po->caret_pending = FALSE;
  double cx, cy;
  int x, y, bx, by;
  pv_to_canvas(po->pv, po->tpage, po->caret_x, po->caret_y, &cx, &cy);
  gtk_container_child_get(GTK_CONTAINER(pv_canvas(po->pv)), po->tv, "x", &x, "y", &y, NULL);
  gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(po->tv), GTK_TEXT_WINDOW_WIDGET, (int)(cx - x), (int)(cy - y), &bx, &by);
  GtkTextIter at;
  int trailing = 0;
  gtk_text_view_get_iter_at_position(GTK_TEXT_VIEW(po->tv), &at, &trailing, bx, by);
  gtk_text_iter_forward_chars(&at, trailing);
  gtk_text_buffer_place_cursor(gtk_text_view_get_buffer(GTK_TEXT_VIEW(po->tv)), &at);
  return G_SOURCE_REMOVE;
}

static void tv_resized(GtkWidget *w, GdkRectangle *a, PdfObjects *po) {
  SlPdfObj *mid = obj_of(po, po->tpage, po->tobj);
  if ((po->one_line || (a->height != po->tv_h && mid && mid->shape->text && mid->shape->text->anchor != SL_ANCHOR_TOP)) && !po->tv_idle)
    po->tv_idle = g_idle_add(tv_replace, po);
  po->tv_h = a->height;
  if (po->caret_pending && !po->caret_idle) po->caret_idle = g_idle_add(caret_place, po);
  if (po->one_line) {
    int x, y;
    gtk_container_child_get(GTK_CONTAINER(pv_canvas(po->pv)), w, "x", &x, "y", &y, NULL);
    double cx = x;
    SlPdfObj *o = obj_of(po, po->tpage, po->tobj);
    SlAlign al = o && o->shape->text && o->shape->text->n_paras ? o->shape->text->paras[0].align : SL_ALIGN_LEFT;
    double px, py;
    if (o && al == SL_ALIGN_CENTER) { pv_to_canvas(po->pv, po->tpage, po->tcenter, 0, &px, &py); cx = px - a->width / 2.0; }
    if (o && al == SL_ALIGN_RIGHT) { pv_to_canvas(po->pv, po->tpage, po->tright, 0, &px, &py); cx = px - a->width; }
    if (fabs(cx - x) >= 1) gtk_layout_move(GTK_LAYOUT(pv_canvas(po->pv)), w, (int)round(cx), y);
  }
  pv_redraw(po->pv);
}

static void tv_close(PdfObjects *po, gboolean keep);

static gboolean table_tab(PdfObjects *po, gboolean back);
static void box_canvas(PdfObjects *po, int page, fz_rect r, double *x0, double *y0, double *x1, double *y1);
static SlPdfObj *cell_copy(PdfObjects *po, const SlPdfObj *o);
static int by_value(gconstpointer a, gconstpointer b);
static void duplicate_by(PdfObjects *po, double dx, double dy);
static void empty_text(SlText *t);
static void crop_begin(PdfObjects *po);
static void crop_end(PdfObjects *po, gboolean keep);
static gboolean crop_press(PdfObjects *po, double x, double y);
static void crop_motion(PdfObjects *po, double x, double y);
static void scale_shape(SlShape *sh, double k);
static gboolean edge_at(PdfObjects *po, double x, double y, int *c, int *r);
static void edge_limit(PdfObjects *po, const SlPdfObj *o);
static void edge_set(PdfObjects *po, int page, SlPdfObj *o);
static void edge_stroke(cairo_t *cr, double light, double width, double a);

static void tv_range(PdfObjects *po, GtkTextIter *s, GtkTextIter *e) {
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(po->tv));
  if (!gtk_text_buffer_get_selection_bounds(b, s, e)) gtk_text_buffer_get_bounds(b, s, e);
}

static void tv_look(PdfObjects *po, const SlRun **r, const SlPara **pa) {
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(po->tv));
  GtkTextIter s, e;
  if (!gtk_text_buffer_get_selection_bounds(b, &s, &e)) {
    gtk_text_buffer_get_iter_at_mark(b, &s, gtk_text_buffer_get_insert(b));
    if (!gtk_text_iter_starts_line(&s)) gtk_text_iter_backward_char(&s);
  }
  GtkTextTag *rt = tag_at(&s, "pe-run"), *pt = tag_at(&s, "pe-para");
  if (!rt) rt = g_object_get_data(G_OBJECT(b), "pe-default-run");
  if (!pt) pt = g_object_get_data(G_OBJECT(b), "pe-default-para");
  *r = rt ? g_object_get_data(G_OBJECT(rt), "pe-run") : NULL;
  *pa = pt ? g_object_get_data(G_OBJECT(pt), "pe-para") : NULL;
}

static void tv_style(PdfObjects *po, const void *data) {
  const TextEdit *te = data;
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(po->tv));
  GtkTextIter s, e;
  double k = po->tk;
  gboolean chosen = gtk_text_buffer_get_has_selection(b);
  tv_range(po, &s, &e);
  if (te->what == T_ALIGN || te->what == T_LIST || te->what == T_SPACING) {
    int l0 = gtk_text_iter_get_line(&s), l1 = gtk_text_iter_get_line(&e);
    if (po->one_line && te->what != T_SPACING) {
      po->one_line = FALSE;
      gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(po->tv), GTK_WRAP_WORD_CHAR);
    }
    for (int l = l0; l <= l1; l++) {
      GtkTextIter a, z;
      gtk_text_buffer_get_iter_at_line(b, &a, l);
      z = a;
      if (!gtk_text_iter_forward_line(&z)) gtk_text_buffer_get_end_iter(b, &z);
      GtkTextTag *pt = tag_at(&a, "pe-para"), *rt = tag_at(&a, "pe-run");
      if (!pt) pt = g_object_get_data(G_OBJECT(b), "pe-default-para");
      if (!rt) rt = g_object_get_data(G_OBJECT(b), "pe-default-run");
      if (!pt) continue;
      SlPara pa = {0};
      sl_para_copy(&pa, g_object_get_data(G_OBJECT(pt), "pe-para"));
      const SlRun *r0 = rt ? g_object_get_data(G_OBJECT(rt), "pe-run") : NULL;
      para_edit(&pa, r0 ? r0->size : 12, te);
      GtkTextTag *nt = para_tag(b, &pa, k, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pt), "pe-first")) ? 0 : 1);
      sl_para_clear(&pa);
      gtk_text_buffer_remove_tag(b, pt, &a, &z);
      gtk_text_buffer_apply_tag(b, nt, &a, &z);
      if (l == 0) g_object_set_data(G_OBJECT(b), "pe-default-para", nt);
    }
  } else {
    int off = gtk_text_iter_get_offset(&s), end = gtk_text_iter_get_offset(&e);
    while (off < end) {
      GtkTextIter a, z;
      gtk_text_buffer_get_iter_at_offset(b, &a, off);
      z = a;
      GtkTextTag *rt = tag_at(&a, "pe-run");
      do { if (!gtk_text_iter_forward_to_tag_toggle(&z, NULL)) { gtk_text_buffer_get_end_iter(b, &z); break; } }
      while (tag_at(&z, "pe-run") == rt && gtk_text_iter_get_offset(&z) < end);
      int to = MIN(end, gtk_text_iter_get_offset(&z));
      if (to <= off) to = off + 1;
      gtk_text_buffer_get_iter_at_offset(b, &z, to);
      SlRun run = {0};
      sl_run_copy(&run, g_object_get_data(g_object_get_data(G_OBJECT(b), "pe-default-run"), "pe-run"));
      if (rt) { sl_run_clear(&run); sl_run_copy(&run, g_object_get_data(G_OBJECT(rt), "pe-run")); }
      run_edit(&run, te);
      GtkTextTag *nt = run_tag(b, &run, k);
      sl_run_clear(&run);
      if (rt) gtk_text_buffer_remove_tag(b, rt, &a, &z);
      gtk_text_buffer_apply_tag(b, nt, &a, &z);
      off = to;
    }
    if (!chosen) {
      SlRun run = {0};
      sl_run_copy(&run, g_object_get_data(g_object_get_data(G_OBJECT(b), "pe-default-run"), "pe-run"));
      run_edit(&run, te);
      g_object_set_data(G_OBJECT(b), "pe-default-run", run_tag(b, &run, k));
      sl_run_clear(&run);
    }
  }
  po->tv_styled = TRUE;
  gtk_text_buffer_set_modified(b, TRUE);
  od_doc_set_modified(pv_doc(po->pv), TRUE);
  gtk_widget_queue_resize(po->tv);
  if (!po->tv_idle) po->tv_idle = g_idle_add(tv_replace, po);
  gtk_widget_grab_focus(po->tv);
  pv_redraw(po->pv);
}

static gboolean tv_bar_now(gpointer data) {
  PdfObjects *po = data;
  po->bar_idle = 0;
  SlPdfObj *o = po->tv ? obj_of(po, po->tpage, po->tobj) : NULL;
  if (o && po->bar) bar_sync(po, o);
  return G_SOURCE_REMOVE;
}

static void tv_marked(GtkTextBuffer *b, GtkTextIter *at, GtkTextMark *m, PdfObjects *po) {
  if (gtk_text_mark_get_name(m) && !po->bar_idle) po->bar_idle = g_idle_add(tv_bar_now, po);
}

static gboolean tv_key(GtkWidget *w, GdkEventKey *ev, PdfObjects *po) {
  guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
  if (po->pick && ev->keyval == GDK_KEY_Escape) { pick_end(po, FALSE); return TRUE; }
  if (ev->keyval == GDK_KEY_Escape) { tv_close(po, TRUE); return TRUE; }
  if (mods == GDK_CONTROL_MASK && (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter)) { tv_close(po, TRUE); return TRUE; }
  if (mods == GDK_CONTROL_MASK && (gdk_keyval_to_lower(ev->keyval) == GDK_KEY_z || gdk_keyval_to_lower(ev->keyval) == GDK_KEY_y)) {
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(w));
    gboolean typed_any = gtk_text_buffer_get_modified(b);
    tv_close(po, TRUE);
    if (!typed_any) return FALSE;
    return TRUE;
  }
  if (mods == GDK_CONTROL_MASK) {
    GtkWidget *t = NULL;
    switch (gdk_keyval_to_lower(ev->keyval)) {
    case GDK_KEY_b: t = po->bar_bold; break;
    case GDK_KEY_i: t = po->bar_italic; break;
    case GDK_KEY_u: t = po->bar_under; break;
    default: break;
    }
    if (t) { gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(t), !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(t))); return TRUE; }
  }
  if ((ev->keyval == GDK_KEY_Tab || ev->keyval == GDK_KEY_ISO_Left_Tab) && !(mods & ~GDK_SHIFT_MASK)) return table_tab(po, (mods & GDK_SHIFT_MASK) != 0);
  if (po->one_line && (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter)) {
    po->one_line = FALSE;
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(w), GTK_WRAP_WORD_CHAR);
    SlPdfObj *o = obj_of(po, po->tpage, po->tobj);
    if (o) {
      int nat;
      gtk_widget_get_preferred_width(w, NULL, &nat);
      double nw = MAX(o->shape->w, nat / MAX(po->tk, 1e-3));
      gtk_widget_set_size_request(w, (int)ceil(nw * po->tk), -1);
    }
  }
  return FALSE;
}

static void tv_changed(GtkTextBuffer *b, PdfObjects *po) {
  OdDoc *d = pv_doc(po->pv);
  if (!d->modified) od_doc_set_modified(d, TRUE);
}

static void shape_text(PdfObjects *po, int page, SlShape *sh) {
  SlColor f = sh->fill.type == SL_FILL_GRAD && sh->fill.n_stops ? sh->fill.stops[0].c : sh->fill.color;
  gboolean dark = (sh->fill.type == SL_FILL_SOLID || sh->fill.type == SL_FILL_GRAD) && .299 * f.r + .587 * f.g + .114 * f.b < .62;
  double size = MAX(8, round(16 * CLAMP(MIN(po->src->w[page], po->src->h[page]) / 595.0, .5, 3)));
  sh->text = sl_text_new();
  sh->text->anchor = SL_ANCHOR_MIDDLE;
  SlPara *p = sl_text_add_para(sh->text);
  p->align = SL_ALIGN_CENTER;
  p->align_dirty = TRUE;
  p->end_size = size;
  p->line_pct = 1.1;
  SlRun *r = sl_para_add_run(p, "");
  r->size = size;
  r->color = sl_rgb(dark ? 0xffffff : 0x1f242b);
  g_free(r->font);
  r->font = g_strdup("Carlito");
  r->dirty |= SL_RUN_SIZE | SL_RUN_COLOR | SL_RUN_FONT;
}

static void text_open(PdfObjects *po, int page, int i, double cx, double cy) {
  SlPdfObj *o = obj_of(po, page, i);
  if (!o || o->lock || !o->shape || (o->kind != SL_PDF_TEXT && (!is_shape(o) || is_line(o)) && !text_shape_only(o))) return;
  if (o->kind == SL_PDF_TEXT && !o->shape->text) return;
  if (!o->shape->text) shape_text(po, page, o->shape);
  Model *m = model_of(po, page, FALSE);
  if (m && m->missing && !po->told) {
    po->told = TRUE;
    char *say = g_strdup_printf(_("Нет шрифтов %s, взяты похожие."), m->missing);
    od_toast(pv_canvas(po->pv), say);
    g_free(say);
  }
  const SlText *text = o->shape->text;
  po->tpage = page;
  po->tobj = i;
  po->cpage = page;
  po->cobj = i;
  po->tk = tv_scale(po);
  GArray *rects = g_array_new(FALSE, FALSE, sizeof(SlRect));
  double rot = o->shape->rot;
  o->shape->rot = 0;
  sl_text_rects(po->pres, o->shape, text, 0, 0, G_MAXINT / 2, rects);
  o->shape->rot = rot;
  int lines = 0;
  double last = -1e9;
  for (guint k = 0; k < rects->len; k++) {
    double b = g_array_index(rects, SlRect, k).base;
    if (fabs(b - last) > 0.5) { lines++; last = b; }
  }
  g_array_unref(rects);
  gboolean breaks = FALSE;
  for (int p = 0; p < text->n_paras; p++)
    for (int r = 0; r < text->paras[p].n_runs; r++) breaks |= text->paras[p].runs[r].kind == SL_RUN_BREAK;
  po->one_line = (o->kind == SL_PDF_TEXT || text_shape_only(o)) && text->n_paras == 1 && lines <= 1 && !breaks && !boxed(o);
  po->tv_styled = FALSE;
  po->tv_h = 0;
  po->tcenter = o->shape->x + o->shape->w / 2;
  po->tright = o->shape->x + o->shape->w;
  GtkWidget *tv = po->tv = gtk_text_view_new();
  g_object_set_data(G_OBJECT(tv), "od-text-input", tv);
  gtk_style_context_add_class(gtk_widget_get_style_context(tv), "od-pdf-inplace");
  od_css_add("textview.od-pdf-inplace, textview.od-pdf-inplace text { background: transparent; background-color: transparent; }"
             "textview.od-pdf-inplace text selection { background-color: rgba(0, 122, 255, .28); }");
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), po->one_line ? GTK_WRAP_NONE : GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(tv), FALSE);
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
  double k = po->tk;
  GtkTextIter end;
  for (int p = 0; p < text->n_paras; p++) {
    const SlPara *pa = &text->paras[p];
    gtk_text_buffer_get_end_iter(b, &end);
    int start = gtk_text_iter_get_offset(&end);
    GtkTextTag *pt = para_tag(b, pa, k, p);
    if (po->one_line) {
      g_object_set_data(G_OBJECT(pt), "pe-left", GINT_TO_POINTER(1));
      g_object_set(pt, "justification", GTK_JUSTIFY_LEFT, NULL);
    }
    if (!p) g_object_set_data(G_OBJECT(b), "pe-default-para", pt);
    GtkTextTag *rt = NULL;
    for (int r = 0; r < pa->n_runs; r++) {
      const SlRun *run = &pa->runs[r];
      rt = run_tag(b, run, k);
      if (!g_object_get_data(G_OBJECT(b), "pe-default-run")) g_object_set_data(G_OBJECT(b), "pe-default-run", rt);
      const char *t = run->kind == SL_RUN_BREAK ? " " : run->text ? run->text : "";
      if (!*t) continue;
      gtk_text_buffer_get_end_iter(b, &end);
      gtk_text_buffer_insert_with_tags(b, &end, t, -1, rt, NULL);
    }
    if (p + 1 < text->n_paras) {
      gtk_text_buffer_get_end_iter(b, &end);
      if (rt) gtk_text_buffer_insert_with_tags(b, &end, "\n", 1, rt, NULL);
      else gtk_text_buffer_insert(b, &end, "\n", 1);
    }
    GtkTextIter s0, s1;
    gtk_text_buffer_get_iter_at_offset(b, &s0, start);
    gtk_text_buffer_get_end_iter(b, &s1);
    gtk_text_buffer_apply_tag(b, pt, &s0, &s1);
  }
  if (!g_object_get_data(G_OBJECT(b), "pe-default-run")) {
    SlRun r = {.size = text->n_paras && text->paras[0].end_size > 0 ? text->paras[0].end_size : 12, .color = sl_rgb(0)};
    g_object_set_data(G_OBJECT(b), "pe-default-run", run_tag(b, &r, k));
  }
  SlRun *dr = g_object_get_data(g_object_get_data(G_OBJECT(b), "pe-default-run"), "pe-run");
  char *css = g_strdup_printf("textview.od-pdf-inplace text { caret-color: rgb(%d,%d,%d); }", (int)(dr->color.r * 255), (int)(dr->color.g * 255),
                              (int)(dr->color.b * 255));
  GtkCssProvider *prov = gtk_css_provider_new();
  gtk_css_provider_load_from_data(prov, css, -1, NULL);
  gtk_style_context_add_provider(gtk_widget_get_style_context(tv), GTK_STYLE_PROVIDER(prov), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 5);
  g_object_unref(prov);
  g_free(css);
  gtk_text_buffer_set_modified(b, FALSE);
  g_signal_connect_after(b, "insert-text", G_CALLBACK(typed), po);
  g_signal_connect(b, "changed", G_CALLBACK(tv_changed), po);
  g_signal_connect(tv, "key-press-event", G_CALLBACK(tv_key), po);
  g_signal_connect(tv, "size-allocate", G_CALLBACK(tv_resized), po);
  g_signal_connect(b, "mark-set", G_CALLBACK(tv_marked), po);
  po->tv_w = 0;
  gtk_layout_put(GTK_LAYOUT(pv_canvas(po->pv)), tv, 0, 0);
  tv_place(po);
  hide_object(po, page, o);
  gtk_widget_show(tv);
  gtk_widget_grab_focus(tv);
  gtk_widget_realize(tv);
  int x, y;
  gtk_container_child_get(GTK_CONTAINER(pv_canvas(po->pv)), tv, "x", &x, "y", &y, NULL);
  int bx, by;
  gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(tv), GTK_TEXT_WINDOW_WIDGET, (int)(cx - x), (int)(cy - y), &bx, &by);
  GtkTextIter at;
  if (cx >= 0) {
    po->caret_pending = TRUE;
    to_page(po, page, cx, cy, &po->caret_x, &po->caret_y);
  }
  if (cx >= 0 && gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(tv), &at, bx, by)) gtk_text_buffer_place_cursor(b, &at);
  else if (cx >= 0) {
    gtk_text_view_get_iter_at_position(GTK_TEXT_VIEW(tv), &at, NULL, bx, by);
    gtk_text_buffer_place_cursor(b, &at);
  } else {
    GtkTextIter s0, s1;
    gtk_text_buffer_get_bounds(b, &s0, &s1);
    gtk_text_buffer_select_range(b, &s1, &s0);
  }
  bar_place(po);
  pv_redraw(po->pv);
}

static double line_width(PdfObjects *po, SlShape *sh) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(SlRect));
  double rot = sh->rot;
  sh->rot = 0;
  sl_text_rects(po->pres, sh, sh->text, 0, 0, G_MAXINT / 2, r);
  sh->rot = rot;
  double w = 0;
  for (guint i = 0; i < r->len; i++) w = MAX(w, g_array_index(r, SlRect, i).w);
  g_array_unref(r);
  return w;
}

static gboolean table_typed(PdfObjects *po, int page, int i, SlPdfObj *now);

static void tv_close(PdfObjects *po, gboolean keep) {
  if (!po->tv) return;
  GtkWidget *tv = po->tv;
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv));
  int page = po->tpage, i = po->tobj;
  SlPdfObj *o = obj_of(po, page, i);
  SlPdfObj *now = NULL;
  gboolean remove = FALSE;
  if (keep && o && gtk_text_buffer_get_modified(b)) {
    SlText *t = typed_text(b, o->shape->text);
    char *a = sl_text_plain(o->shape->text), *c = sl_text_plain(t);
    gboolean same = !strcmp(a, c) && !po->tv_styled;
    g_free(a);
    g_free(c);
    gboolean in_shape = o->kind == SL_PDF_SHAPE && !text_shape_only(o);
    if (text_empty(t) && !boxed(o) && !in_shape) remove = TRUE;
    else if (!same) {
      g_mutex_lock(&po->src->lock);
      now = sl_pdf_obj_copy(CTX(po), o);
      g_mutex_unlock(&po->src->lock);
      SlShape *sh = now->shape;
      sl_text_free(sh->text);
      sh->text = t;
      t = NULL;
      sh->dirty |= SL_DIRTY_TEXT;
      double W = po->src->w[page];
      if (po->one_line) {
        SlAlign al = sh->text->n_paras ? sh->text->paras[0].align : SL_ALIGN_LEFT;
        double old_w = sh->w;
        sh->w = W * 4;
        double nw = line_width(po, sh) + sh->text->ins_l + sh->text->ins_r + 1;
        sh->w = MAX(old_w, nw);
        if (o->kind == SL_PDF_SHAPE) {
          sh->w = MIN(sh->w, MAX(old_w, hypot(W, po->src->h[page])));
          double d = (sh->w - old_w) / 2 * (al == SL_ALIGN_CENTER ? 0 : al == SL_ALIGN_RIGHT ? -1 : 1), a = sh->rot * G_PI / 180;
          sh->x += d * cos(a) - (sh->w - old_w) / 2;
          sh->y += d * sin(a);
        } else if (al == SL_ALIGN_CENTER) sh->x = po->tcenter - sh->w / 2;
        else if (al == SL_ALIGN_RIGHT) sh->x = po->tright - sh->w;
        if (o->kind == SL_PDF_TEXT && sh->x < 0) sh->x = 0;
        if (o->kind == SL_PDF_TEXT && sh->x + sh->w > W) sh->w = MAX(old_w, W - sh->x);
      } else if (!boxed(o) && o->kind == SL_PDF_TEXT) {
        int nat;
        gtk_widget_get_preferred_width(tv, NULL, &nat);
        sh->w = MAX(sh->w, gtk_widget_get_allocated_width(tv) / MAX(po->tk, 1e-3) + sh->text->ins_l + sh->text->ins_r);
      }
      if (in_shape) { if (text_empty(sh->text)) g_clear_pointer(&sh->text, sl_text_free); }
      else if (o->kind == SL_PDF_SHAPE) text_shape_fit(po, now);
      else {
        double th = sl_text_height(po->pres, sh->text, sh->w);
        sh->h = boxed(o) ? MAX(sh->h, th) : th;
      }
    }
    if (t) sl_text_free(t);
  }
  po->tv = NULL;
  if (po->tv_idle) { g_source_remove(po->tv_idle); po->tv_idle = 0; }
  if (po->caret_idle) { g_source_remove(po->caret_idle); po->caret_idle = 0; }
  if (po->bar_idle) { g_source_remove(po->bar_idle); po->bar_idle = 0; }
  po->caret_pending = FALSE;
  g_signal_handlers_disconnect_by_data(b, po);
  g_signal_handlers_disconnect_by_data(tv, po);
  g_mutex_lock(&po->src->lock);
  hide_clear(po);
  g_mutex_unlock(&po->src->lock);
  if (remove) change(po, page, i, NULL, _("Удалить"));
  else if (now && !table_typed(po, page, i, now)) change(po, page, i, now, _("Текст"));
  pv_page_now(po->pv, page);
  gtk_widget_destroy(tv);
  gtk_widget_grab_focus(pv_canvas(po->pv));
  if (remove) po->cpage = po->cobj = -1;
  bar_place(po);
  pv_redraw(po->pv);
}

static void draw_bullets(PdfObjects *po, cairo_t *cr) {
  GtkTextView *v = GTK_TEXT_VIEW(po->tv);
  GtkTextBuffer *b = gtk_text_view_get_buffer(v);
  int x, y;
  gtk_container_child_get(GTK_CONTAINER(pv_canvas(po->pv)), po->tv, "x", &x, "y", &y, NULL);
  double k = po->tk;
  for (int i = 0; i < gtk_text_buffer_get_line_count(b); i++) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_line(b, &it, i);
    GtkTextTag *pt = tag_at(&it, "pe-para");
    const SlPara *pa = pt ? g_object_get_data(G_OBJECT(pt), "pe-para") : NULL;
    if (!pa || pa->bullet != SL_BULLET_CHAR || !pa->bu_char) continue;
    GtkTextTag *rt = tag_at(&it, "pe-run");
    if (!rt) rt = g_object_get_data(G_OBJECT(b), "pe-default-run");
    const SlRun *r = g_object_get_data(G_OBJECT(rt), "pe-run");
    GdkRectangle loc;
    gtk_text_view_get_iter_location(v, &it, &loc);
    int wx, wy;
    gtk_text_view_buffer_to_window_coords(v, GTK_TEXT_WINDOW_WIDGET, loc.x, loc.y, &wx, &wy);
    PangoLayout *l = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_new();
    pango_font_description_set_family(fd, sl_font_family(pa->bu_font ? pa->bu_font : r->font));
    pango_font_description_set_absolute_size(fd, MAX(1, r->size * (pa->bu_size > 0 ? pa->bu_size : 1) * k) * PANGO_SCALE);
    pango_layout_set_font_description(l, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(l, pa->bu_char, -1);
    PangoFontDescription *tf = pango_font_description_new();
    pango_font_description_set_family(tf, sl_font_family(r->font));
    pango_font_description_set_absolute_size(tf, MAX(1, r->size * k) * PANGO_SCALE);
    PangoContext *pc = pango_layout_get_context(l);
    PangoFontMetrics *tm = pango_context_get_metrics(pc, tf, NULL);
    double base = wy + loc.height - pango_font_metrics_get_descent(tm) / (double)PANGO_SCALE;
    pango_font_metrics_unref(tm);
    pango_font_description_free(tf);
    double bx = x + (pa->mar_l + MIN(pa->indent, 0)) * k;
    SlColor c = pa->bu_has_color ? pa->bu_color : r->color;
    cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a > 0.02 ? c.a : 1);
    cairo_move_to(cr, bx, y + base - pango_layout_get_baseline(l) / (double)PANGO_SCALE);
    pango_cairo_show_layout(cr, l);
    g_object_unref(l);
  }
}

static cairo_surface_t *image_surface(fz_context *ctx, fz_image *image, int w, int h) {
  cairo_surface_t *s = NULL;
  fz_pixmap *pix = NULL, *rgb = NULL, *mask = NULL;
  fz_var(pix); fz_var(rgb); fz_var(mask); fz_var(s);
  fz_try(ctx) {
    fz_matrix m = fz_scale(MAX(w, 1), MAX(h, 1));
    int iw = w, ih = h;
    pix = fz_get_pixmap_from_image(ctx, image, NULL, &m, &iw, &ih);
    rgb = fz_convert_pixmap(ctx, pix, fz_device_bgr(ctx), NULL, NULL, fz_default_color_params, 1);
    int pw = fz_pixmap_width(ctx, rgb), ph = fz_pixmap_height(ctx, rgb), n = fz_pixmap_components(ctx, rgb) ;
    s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
    unsigned char *d = cairo_image_surface_get_data(s), *src = fz_pixmap_samples(ctx, rgb);
    int ds = cairo_image_surface_get_stride(s);
    ptrdiff_t ss = fz_pixmap_stride(ctx, rgb);
    for (int y = 0; y < ph; y++)
      for (int x = 0; x < pw; x++) {
        unsigned char *q = d + (gsize)y * ds + x * 4, *p = src + (gsize)y * ss + x * n;
        q[0] = p[0]; q[1] = p[1]; q[2] = p[2]; q[3] = n > 3 ? p[3] : 255;
      }
    if (image->mask) {
      iw = w; ih = h;
      mask = fz_get_pixmap_from_image(ctx, image->mask, NULL, &m, &iw, &ih);
      int mw = fz_pixmap_width(ctx, mask), mh = fz_pixmap_height(ctx, mask), mn = fz_pixmap_components(ctx, mask);
      unsigned char *ms = fz_pixmap_samples(ctx, mask);
      ptrdiff_t mst = fz_pixmap_stride(ctx, mask);
      for (int y = 0; y < ph; y++)
        for (int x = 0; x < pw; x++) {
          unsigned char *q = d + (gsize)y * ds + x * 4;
          int a = ms[(gsize)((gint64)y * mh / ph) * mst + (gint64)x * mw / pw * mn];
          for (int k = 0; k < 4; k++) q[k] = (q[k] * a + 127) / 255;
        }
    }
    cairo_surface_mark_dirty(s);
  } fz_always(ctx) {
    fz_drop_pixmap(ctx, mask);
    fz_drop_pixmap(ctx, rgb);
    fz_drop_pixmap(ctx, pix);
  } fz_catch(ctx) {
    if (s) cairo_surface_destroy(s);
    s = NULL;
  }
  return s;
}

static cairo_surface_t *picture_look(PdfObjects *po, SlPdfObj *o, int w, int h) {
  if (!o->image) return NULL;
  g_mutex_lock(&po->src->lock);
  cairo_surface_t *s = image_surface(CTX(po), o->image, w, h);
  g_mutex_unlock(&po->src->lock);
  return s;
}

static gboolean pick_file(GtkWidget *parent, char **path) {
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Заменить картинку"), GTK_WINDOW(gtk_widget_get_toplevel(parent)),
                                                        GTK_FILE_CHOOSER_ACTION_OPEN, _("Открыть"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Изображение"));
  gtk_file_filter_add_pixbuf_formats(f);
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  *path = NULL;
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) *path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
  g_object_unref(n);
  return *path != NULL;
}

typedef struct { PdfObjects *po; int page, obj; } Ask;

static gboolean replace_now(gpointer data) {
  Ask *a = data;
  PdfObjects *po = a->po;
  char *path = NULL;
  SlPdfObj *o = obj_of(po, a->page, a->obj);
  if (!o || o->kind != SL_PDF_PICTURE || !pick_file(pv_canvas(po->pv), &path)) { g_free(a); return G_SOURCE_REMOVE; }
  o = obj_of(po, a->page, a->obj);
  char *data_ = NULL;
  gsize n = 0;
  fz_context *ctx = CTX(po);
  fz_image *im = NULL;
  if (o && g_file_get_contents(path, &data_, &n, NULL)) {
    fz_buffer *b = NULL;
    fz_var(b); fz_var(im);
    g_mutex_lock(&po->src->lock);
    fz_try(ctx) {
      b = fz_new_buffer_from_copied_data(ctx, (unsigned char *)data_, n);
      im = fz_new_image_from_buffer(ctx, b);
    } fz_always(ctx) fz_drop_buffer(ctx, b);
    fz_catch(ctx) im = NULL;
    g_mutex_unlock(&po->src->lock);
    if (!im) {
      GdkPixbuf *p = gdk_pixbuf_new_from_file(path, NULL);
      char *png = NULL;
      gsize pn = 0;
      if (p && gdk_pixbuf_save_to_buffer(p, &png, &pn, "png", NULL, NULL)) {
        g_mutex_lock(&po->src->lock);
        fz_try(ctx) {
          b = fz_new_buffer_from_copied_data(ctx, (unsigned char *)png, pn);
          im = fz_new_image_from_buffer(ctx, b);
        } fz_always(ctx) fz_drop_buffer(ctx, b);
        fz_catch(ctx) im = NULL;
        g_mutex_unlock(&po->src->lock);
      }
      g_free(png);
      if (p) g_object_unref(p);
    }
  }
  g_free(data_);
  g_free(path);
  if (!im) {
    if (o) od_toast(pv_canvas(po->pv), _("Не удалось открыть картинку"));
    g_free(a);
    return G_SOURCE_REMOVE;
  }
  Geo g = geo_of(o);
  g_mutex_lock(&po->src->lock);
  SlPdfObj *now = sl_pdf_obj_copy(ctx, o);
  fz_drop_image(ctx, now->image);
  now->image = im;
  g_mutex_unlock(&po->src->lock);
  now->image_num = 0;
  now->raw = FALSE;
  now->crop = fz_make_rect(0, 0, 0, 0);
  image_drop(po, now->orig);
  now->orig = NULL;
  now->orig_num = 0;
  if (!framed(now)) {
    double k = MIN(g.w / MAX(im->w, 1), g.h / MAX(im->h, 1)), w = im->w * k, h = im->h * k;
    g = (Geo){g.x + (g.w - w) / 2, g.y + (g.h - h) / 2, w, h, g.rot, FALSE, FALSE};
  }
  if (!now->shape) now->shape = sl_shape_new(SL_SHAPE_PIC);
  geo_to_shape(&g, now->shape);
  now->ctm = ctm_of_geo(&g);
  now->box = fz_transform_rect(fz_unit_rect, now->ctm);
  change(po, a->page, a->obj, now, _("Заменить картинку"));
  g_free(a);
  bar_place(po);
  pv_redraw(po->pv);
  return G_SOURCE_REMOVE;
}

static void replace_picture(GtkWidget *b, PdfObjects *po) {
  Ask *a = g_new(Ask, 1);
  *a = (Ask){po, po->cpage, po->cobj};
  g_idle_add(replace_now, a);
}

static void delete_chosen(PdfObjects *po) {
  if (cells_only(po)) { edit_all(po, e_empty, NULL, _("Текст")); return; }
  GPtrArray *mv = moving(po), *nows = g_ptr_array_new();
  for (guint i = 0; i < mv->len; i++) g_ptr_array_add(nows, NULL);
  int page = po->cpage;
  if (mv->len) {
    po->cpage = po->cobj = -1;
    change_many(po, page, mv, nows, _("Удалить"), 0);
    po->cpage = po->cobj = -1;
  }
  g_ptr_array_unref(mv);
  g_ptr_array_unref(nows);
  sel_sync(po);
  bar_place(po);
  pv_redraw(po->pv);
}

#define H_ROT 9
#define H_END0 10
#define H_END1 11
#define H_DOT 12

static void to_page(PdfObjects *po, int page, double cx, double cy, double *px, double *py) {
  double ox, oy, s = MAX(pv_scale(po->pv), 1e-6);
  pv_to_canvas(po->pv, page, 0, 0, &ox, &oy);
  *px = (cx - ox) / s;
  *py = (cy - oy) / s;
}

static void geo_canvas(PdfObjects *po, int page, const Geo *g, double lx, double ly, double *cx, double *cy) {
  double px, py;
  geo_point(g, lx, ly, &px, &py);
  pv_to_canvas(po->pv, page, px, py, cx, cy);
}

static void handle_pos(PdfObjects *po, int page, const Geo *g, int h, double *cx, double *cy) {
  static const double hx[] = {0, -1, 1, 1, -1, -1, 1, 0, 0}, hy[] = {0, -1, -1, 1, 1, 0, 0, -1, 1};
  if (h == H_ROT) {
    double s = MAX(pv_scale(po->pv), 1e-6);
    geo_canvas(po, page, g, 0, g->h / 2 + od_ui(26) / s, cx, cy);
    return;
  }
  geo_canvas(po, page, g, hx[h] * g->w / 2, hy[h] * g->h / 2, cx, cy);
}

static gboolean has_handle(const SlPdfObj *o, const Geo *g, int h, double s) {
  if (h >= 5 && h <= 8 && o->kind == SL_PDF_PICTURE) return FALSE;
  if ((h == 5 || h == 6) && g->h * s < od_ui(30)) return FALSE;
  if ((h == 7 || h == 8) && (g->w * s < od_ui(30) || text_shape_only(o))) return FALSE;
  return TRUE;
}

static gboolean common_corner(PdfObjects *po, int h, double *cx, double *cy) {
  GPtrArray *mv = moving(po);
  guint n = mv->len;
  g_ptr_array_unref(mv);
  if (n < 1) return FALSE;
  if (n == 1) {
    SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
    if (sel_n(po) > 1 || !o || o->kind != SL_PDF_TEXT || o->lock || in_table(po, po->cpage, o)) return FALSE;
  }
  fz_rect u = chosen_bounds(po);
  double pad = (n == 1 ? 3 : 5) * od_ui(1);
  pv_to_canvas(po->pv, po->cpage, h == 1 || h == 4 ? u.x0 : u.x1, h <= 2 ? u.y0 : u.y1, cx, cy);
  *cx += h == 1 || h == 4 ? -pad : pad;
  *cy += h <= 2 ? -pad : pad;
  return TRUE;
}

static gboolean can_turn(PdfObjects *po) {
  GPtrArray *mv = moving(po);
  SlPdfObj *one = mv->len == 1 ? mv->pdata[0] : NULL;
  gboolean ok = mv->len > 0 && !(one && is_line(one));
  int seen = 0;
  for (guint i = 0; ok && i < mv->len; i++) {
    SlPdfObj *o = mv->pdata[i];
    if (o->kind == SL_PDF_TEXT && o->group && o->group != seen) { ok = !in_table(po, po->cpage, o); seen = o->group; }
  }
  g_ptr_array_unref(mv);
  return ok;
}

static fz_point turn_middle(PdfObjects *po) {
  fz_rect u = chosen_bounds(po);
  return fz_make_point((u.x0 + u.x1) / 2, (u.y0 + u.y1) / 2);
}

static gboolean turn_place(PdfObjects *po, double *cx, double *cy) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (!o || (sel_n(po) == 1 && free_form(o)) || !can_turn(po)) return FALSE;
  fz_rect u = chosen_bounds(po);
  pv_to_canvas(po->pv, po->cpage, (u.x0 + u.x1) / 2, u.y1, cx, cy);
  *cy += od_ui(28);
  return TRUE;
}

static int corner_dots(PdfObjects *po, const SlPdfObj *o, double pts[SL_CORNERS_MAX * 2]) {
  if (!o || po->tv || po->cropping || sel_n(po) != 1 || in_table(po, po->cpage, o)) return 0;
  SlShape *sh = corner_shape(o);
  if (!sh) return 0;
  double s = pv_scale(po->pv);
  SlCorner c[SL_CORNERS_MAX];
  int n = sl_corners_shown(sh, s) ? sl_corners_get(sh, c) : 0;
  Geo g = geo_of(o);
  for (int k = 0; k < n; k++) {
    double lx, ly;
    sl_corner_dot(sh, &c[k], s, &lx, &ly);
    geo_canvas(po, po->cpage, &g, lx - g.w / 2, ly - g.h / 2, &pts[k * 2], &pts[k * 2 + 1]);
  }
  sl_shape_free(sh);
  return n;
}

static int handle_at(PdfObjects *po, double x, double y) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (!o || po->tv) return 0;
  double x0, y0, x1, y1, m = od_ui(8), s = pv_scale(po->pv);
  double tx, ty;
  if (turn_place(po, &tx, &ty) && hypot(x - tx, y - ty) < od_ui(12)) return H_ROT;
  if (sel_n(po) > 1) {
    double cx, cy;
    for (int h = 1; h <= 4; h++) if (common_corner(po, h, &cx, &cy) && fabs(x - cx) < m && fabs(y - cy) < m) return h;
    return 0;
  }
  if (o->lock || in_table(po, po->cpage, o)) return 0;
  if (is_line(o)) {
    Geo g = geo_of(o);
    double a0, b0, a1, b1, cx, cy;
    line_ends(&g, &a0, &b0, &a1, &b1);
    pv_to_canvas(po->pv, po->cpage, a0, b0, &cx, &cy);
    if (fabs(x - cx) < m && fabs(y - cy) < m) return H_END0;
    pv_to_canvas(po->pv, po->cpage, a1, b1, &cx, &cy);
    if (fabs(x - cx) < m && fabs(y - cy) < m) return H_END1;
    return 0;
  }
  if (free_form(o)) {
    Geo g = geo_of(o);
    for (int h = H_ROT; h >= 1; h--) {
      if (!has_handle(o, &g, h, s)) continue;
      double cx, cy;
      handle_pos(po, po->cpage, &g, h, &cx, &cy);
      if (fabs(x - cx) < m && fabs(y - cy) < m) return h;
    }
    double dots[SL_CORNERS_MAX * 2], best = od_ui(7);
    int n = corner_dots(po, o, dots), hit = 0;
    for (int k = 0; k < n; k++) if (hypot(x - dots[k * 2], y - dots[k * 2 + 1]) < best) { best = hypot(x - dots[k * 2], y - dots[k * 2 + 1]); hit = H_DOT + k; }
    return hit;
  }
  pv_to_canvas(po->pv, po->cpage, o->box.x0, o->box.y0, &x0, &y0);
  pv_to_canvas(po->pv, po->cpage, o->box.x1, o->box.y1, &x1, &y1);
  double pad = 3 * od_ui(1), mid = (y0 + y1) / 2, best = m * 1.3, reach = MIN(MAX(0, (y1 - y0) / 2 - m), od_ui(8));
  int hit = 0;
  for (int h = 1; h <= 6; h++) {
    double cx = h == 5 ? x0 - pad : x1 + pad, cy = mid + CLAMP(y - mid, -reach, reach);
    if (h <= 4 && !common_corner(po, h, &cx, &cy)) continue;
    if (hypot(x - cx, y - cy) < best) { best = hypot(x - cx, y - cy); hit = h; }
  }
  return hit;
}

static const char *handle_cursor(PdfObjects *po, int h) {
  if (h >= H_DOT) return "default";
  if (h == H_ROT) return "grab";
  if (h == H_END0 || h == H_END1) return "crosshair";
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  double rot = o && free_form(o) && sel_n(po) < 2 ? geo_of(o).rot : 0;
  static const double dir[] = {0, 135, 45, 135, 45, 0, 0, 90, 90};
  static const char *const names[] = {"ew-resize", "nesw-resize", "ns-resize", "nwse-resize"};
  double a = fmod(dir[h] + rot + 3600, 180);
  return names[(int)floor((a + 22.5) / 45) % 4];
}

static void text_width(const SlPdfObj *o, fz_rect live, double *x, double *w) {
  *x = o->shape->x + (live.x0 - o->box.x0);
  *w = MAX(12, o->shape->w + (live.x1 - o->box.x1) - (live.x0 - o->box.x0));
}

static gboolean read_rested(gpointer data) {
  PdfObjects *po = data;
  po->reading = 0;
  if (po->read_page >= 0 && po->read_page < po->src->n) {
    model_of(po, po->read_page, TRUE);
    po->hpage = -1;
    GtkWidget *c = pv_canvas(po->pv);
    GdkWindow *bin = gtk_layout_get_bin_window(GTK_LAYOUT(c));
    GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(c));
    int x, y;
    if (bin && seat && gdk_window_get_device_position(bin, gdk_seat_get_pointer(seat), &x, &y, NULL)) {
      double px, py;
      int page = pv_page_at(po->pv, x, y, &px, &py);
      int i = page == po->read_page ? obj_at(po, page, px, py, 2) : -1;
      if (i >= 0) {
        po->hpage = page;
        po->hobj = i;
        SlPdfObj *o = obj_of(po, page, i);
        pv_set_cursor(po->pv, o->kind == SL_PDF_TEXT ? "text" : "move");
      }
    }
    pv_redraw(po->pv);
  }
  return G_SOURCE_REMOVE;
}

gboolean pdfobj_press(PdfObjects *po, GdkEventButton *ev) {
  if (po && po->cut) { cut_press(po, ev); return TRUE; }
  if (po && po->pick) {
    if (ev->type != GDK_BUTTON_PRESS) return TRUE;
    po->pick_c = sample(po, ev->x, ev->y);
    pick_end(po, ev->button == 1);
    return TRUE;
  }
  if (po && po->cropping && ev->button == 1) {
    if (ev->type == GDK_2BUTTON_PRESS) { po->drag = D_NONE; crop_end(po, TRUE); return TRUE; }
    if (ev->type != GDK_BUTTON_PRESS) return TRUE;
    if (crop_press(po, ev->x, ev->y)) return TRUE;
    crop_end(po, TRUE);
  }
  if (po) po->at_page = -1;
  if (po && ev->button == 1 && ev->type == GDK_2BUTTON_PRESS && po->drag == D_PRESS) po->dbl = TRUE;
  if (!po || ev->button != 1 || ev->type != GDK_BUTTON_PRESS) return po && (po->tv || po->drag) && ev->button == 1;
  if (po->tv && ev->window != gtk_layout_get_bin_window(GTK_LAYOUT(pv_canvas(po->pv)))) return TRUE;
  po->dbl = FALSE;
  SlPdfObj *before = po->tv ? obj_of(po, po->tpage, po->tobj) : obj_of(po, po->cpage, po->cobj);
  int before_page = po->tv ? po->tpage : po->cpage;
  po->was_group = before && (po->tv || sel_n(po) == 1 || all_one_group(po)) && in_table(po, before_page, before) ? before->group : 0;
  if (po->tv) { tv_close(po, TRUE); }
  double px, py;
  int page = pv_page_at(po->pv, ev->x, ev->y, &px, &py);
  int corner = handle_at(po, ev->x, ev->y);
  gboolean shift = (ev->state & GDK_SHIFT_MASK) != 0;
  po->ax = ev->x;
  po->ay = ev->y;
  g_clear_pointer(&po->corner_live, sl_shape_free);
  if (corner >= H_DOT) {
    SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
    SlShape *sh = corner_shape(o);
    SlCorner c[SL_CORNERS_MAX];
    int n = sh ? sl_corners_get(sh, c) : 0;
    if (!n) { if (sh) sl_shape_free(sh); return TRUE; }
    po->corner_k = MIN(corner - H_DOT, n - 1);
    po->corner_one = sl_corners_each || (ev->state & GDK_MOD1_MASK);
    for (int k = 0; k < n; k++) po->corner_r0[k] = c[k].r;
    double px, py, lx, ly;
    Geo g = geo_of(o);
    to_page(po, po->cpage, ev->x, ev->y, &px, &py);
    geo_local(&g, px, py, &lx, &ly);
    po->corner_p0 = sl_corner_along(sh, &c[po->corner_k], lx + g.w / 2, ly + g.h / 2);
    po->corner_now = round(c[po->corner_k].r);
    po->corner_live = sh;
    po->drag = D_CORNER;
    po->corner = corner;
    po->g0 = po->lg = g;
    return TRUE;
  }
  if (corner) {
    SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
    po->drag = corner == H_ROT && (sel_n(po) > 1 || !free_form(o)) ? D_TURN : sel_n(po) > 1 || (!free_form(o) && corner <= 4) ? D_SCALE : D_SIZE;
    po->turn = 0;
    po->corner = corner;
    po->mk = 1;
    po->mdx = po->mdy = 0;
    po->live = o->box;
    po->g0 = po->lg = geo_of(o);
    return TRUE;
  }
  if (!shift && edge_at(po, ev->x, ev->y, &po->edge_c, &po->edge_r)) {
    po->drag = D_EDGE;
    po->mdx = po->mdy = 0;
    if (po->bar) gtk_widget_hide(po->bar);
    pv_redraw(po->pv);
    return TRUE;
  }
  if (page < 0) { pdfobj_drop(po); return FALSE; }
  model_of(po, page, TRUE);
  int i = obj_at(po, page, px, py, 1);
  if (i < 0) {
    if (!shift || page != po->cpage) { po->cpage = po->cobj = -1; sel_sync(po); }
    po->drag = D_BAND;
    po->band_page = page;
    po->bx = px;
    po->by = py;
    po->band = fz_make_rect(px, py, px, py);
    bar_place(po);
    pv_redraw(po->pv);
    return TRUE;
  }
  SlPdfObj *o = obj_of(po, page, i);
  if (shift && page == po->cpage && sel_n(po) && !po->tv) {
    gboolean cells = o->group && o->group == po->was_group;
    if (sel_has(po, i)) {
      for (guint k = po->sel->len; k-- > 0;) {
        SlPdfObj *t = obj_of(po, page, g_array_index(po->sel, int, k));
        if (g_array_index(po->sel, int, k) == i || (!cells && o->group && t && t->group == o->group)) g_array_remove_index(po->sel, k);
      }
      po->cobj = po->sel->len ? g_array_index(po->sel, int, 0) : -1;
      if (po->cobj < 0) po->cpage = -1;
    } else {
      Model *m = model_of(po, page, FALSE);
      for (guint k = 0; !cells && o->group && m && k < m->objs->len; k++)
        if (((SlPdfObj *)m->objs->pdata[k])->group == o->group && !sel_has(po, k)) { int v = k; g_array_append_val(po->sel, v); }
      if (!sel_has(po, i)) g_array_append_val(po->sel, i);
      po->cobj = i;
    }
    bar_place(po);
    pv_redraw(po->pv);
    return TRUE;
  }
  int n = sel_n(po);
  if (o->group && o->group == po->was_group && !o->lock) {
    if (po->cpage != page || !sel_has(po, i)) choose(po, page, i, TRUE);
    po->cobj = i;
    po->corner = 4;
  } else if (po->cpage == page && n > 1 && sel_has(po, i)) {
    gboolean group = o->group != 0;
    for (guint k = 0; k < po->sel->len && group; k++) {
      SlPdfObj *t = obj_of(po, page, g_array_index(po->sel, int, k));
      group = t && t->group == o->group;
    }
    po->cobj = i;
    po->corner = group ? 2 : 3;
  } else {
    gboolean again = po->cpage == page && po->cobj == i && n == 1;
    choose(po, page, i, !again);
    po->corner = again;
  }
  po->drag = D_PRESS;
  po->live = o->box;
  po->g0 = po->lg = geo_of(o);
  bar_place(po);
  pv_redraw(po->pv);
  return TRUE;
}

static GPtrArray *moving(PdfObjects *po) {
  GPtrArray *all = sel_objs(po);
  for (guint i = all->len; i-- > 0;) if (((SlPdfObj *)all->pdata[i])->lock) g_ptr_array_remove_index(all, i);
  return all;
}

static fz_rect bounds_of(const SlPdfObj *o) {
  if (free_form(o)) { Geo g = geo_of(o); return geo_bounds(&g); }
  return o->box;
}

static void start_drag(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (!o) { po->drag = D_NONE; return; }
  g_clear_pointer(&po->look, cairo_surface_destroy);
  if (o->kind == SL_PDF_PICTURE) {
    Geo g = geo_of(o);
    double k = pv_scale(po->pv) * gtk_widget_get_scale_factor(pv_canvas(po->pv));
    po->look = picture_look(po, o, MAX(1, (int)(g.w * k)), MAX(1, (int)(g.h * k)));
  }
  if (po->bar) gtk_widget_hide(po->bar);
  if (po->drag == D_MOVE || po->drag == D_SCALE || po->drag == D_TURN) {
    GPtrArray *mv = moving(po);
    po->mlooks = g_ptr_array_new_with_free_func((GDestroyNotify)cairo_surface_destroy);
    double k = pv_scale(po->pv) * gtk_widget_get_scale_factor(pv_canvas(po->pv));
    for (guint i = 0; i < mv->len; i++) {
      SlPdfObj *t = mv->pdata[i];
      Geo g = geo_of(t);
      cairo_surface_t *l = t->kind == SL_PDF_PICTURE && t != o ? picture_look(po, t, MAX(1, (int)(g.w * k)), MAX(1, (int)(g.h * k))) : NULL;
      g_ptr_array_add(po->mlooks, l ? l : cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1));
    }
    if (!(po->drag == D_MOVE && po->dup)) hide_objects(po, po->cpage, mv->len ? mv->pdata[0] : o, mv);
    g_ptr_array_unref(mv);
  } else hide_object(po, po->cpage, o);
}

static double snap_angle(double a, gboolean steps) {
  a = fmod(a + 720, 360);
  if (steps) return fmod(round(a / 15) * 15, 360);
  double n = round(a / 45) * 45;
  return fabs(a - n) < 4 ? fmod(n, 360) : a;
}

static void pull(PdfObjects *po, double x, double y) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  const Geo *g0 = &po->g0;
  Geo g = *g0;
  int h = po->corner;
  if (h == H_ROT) {
    double cx = g0->x + g0->w / 2, cy = g0->y + g0->h / 2;
    g.rot = snap_angle(atan2(y - cy, x - cx) * 180 / G_PI - 90, po->shift);
    if (g.rot > 180) g.rot -= 360;
    po->lg = g;
    return;
  }
  if (h == H_END0 || h == H_END1) {
    double x0, y0, x1, y1;
    line_ends(g0, &x0, &y0, &x1, &y1);
    double fx = h == H_END0 ? x1 : x0, fy = h == H_END0 ? y1 : y0;
    if (po->shift) {
      double a = round(atan2(y - fy, x - fx) / (G_PI / 4)) * (G_PI / 4), l = hypot(x - fx, y - fy);
      x = fx + l * cos(a);
      y = fy + l * sin(a);
    }
    po->lg = h == H_END0 ? geo_of_ends(x, y, fx, fy) : geo_of_ends(fx, fy, x, y);
    return;
  }
  static const double hx[] = {0, -1, 1, 1, -1, -1, 1, 0, 0}, hy[] = {0, -1, -1, 1, 1, 0, 0, -1, 1};
  double sx = hx[h], sy = hy[h], lx, ly, least = 4;
  geo_local(g0, x, y, &lx, &ly);
  double ax = -sx * g0->w / 2, ay = -sy * g0->h / 2;
  double nw = sx ? MAX(least, sx * (lx - ax)) : g0->w, nh = sy ? MAX(least, sy * (ly - ay)) : g0->h;
  gboolean keep = (o && o->kind == SL_PDF_PICTURE) || (sx && sy && (po->shift || text_shape_only(o))) || (sx && sy && o && o->shape && o->shape->is_line);
  if (keep && sx && sy && g0->w > 0 && g0->h > 0) {
    double k = MAX(nw / g0->w, nh / g0->h);
    nw = MAX(least, g0->w * k);
    nh = MAX(least, g0->h * k);
  }
  double clx = sx ? ax + sx * nw / 2 : 0, cly = sy ? ay + sy * nh / 2 : 0, cx, cy;
  geo_point(g0, clx, cly, &cx, &cy);
  g.w = nw;
  g.h = nh;
  g.x = cx - nw / 2;
  g.y = cy - nh / 2;
  po->lg = g;
}

static double even_gap(GArray *near, double lo, double hi, double side0, double side1, gboolean v, double tol, double *g, double *at) {
  typedef struct { double a, b; } Span;
  GArray *row = g_array_new(FALSE, FALSE, sizeof(Span));
  for (guint i = 0; i < near->len; i++) {
    fz_rect b = g_array_index(near, fz_rect, i);
    Span s = v ? (Span){b.y0, b.y1} : (Span){b.x0, b.x1};
    double c0 = v ? b.x0 : b.y0, c1 = v ? b.x1 : b.y1;
    if (MIN(c1, side1) - MAX(c0, side0) > 0 && (s.b <= lo + tol * 2 || s.a >= hi - tol * 2 || s.b < hi || s.a > lo)) g_array_append_val(row, s);
  }
  g_array_sort(row, by_value);
  double best = tol, step = NAN, w = hi - lo;
  #define TRY(to, a0, a1, b0, b1) do { double d = (to) - lo; if (fabs(d) < best) { best = fabs(d); step = d; g[0] = a0; g[1] = a1; g[2] = b0; g[3] = b1; } } while (0)
  for (guint i = 0; i + 1 < row->len; i++) {
    Span p = g_array_index(row, Span, i), q = g_array_index(row, Span, i + 1);
    double gap = q.a - p.b;
    if (gap < .5) continue;
    if (gap > w) { double s = (gap - w) / 2; TRY(p.b + s, p.b, p.b + s, q.a - s, q.a); }
    gboolean free_after = i + 2 >= row->len || g_array_index(row, Span, i + 2).a >= q.b + gap + w, free_before = i == 0 || g_array_index(row, Span, i - 1).b <= p.a - gap - w;
    if (free_after) TRY(q.b + gap, p.b, q.a, q.b, q.b + gap);
    if (free_before) TRY(p.a - gap - w, p.a - gap, p.a, p.b, q.a);
  }
  #undef TRY
  *at = (side0 + side1) / 2;
  g_array_unref(row);
  return step;
}

static void snap_move(PdfObjects *po, fz_rect u, double *dx, double *dy, double s) {
  Model *m = model_of(po, po->cpage, FALSE);
  double W = po->src->w[po->cpage], H = po->src->h[po->cpage], tol = 6 / MAX(s, 1e-6);
  double mine_x[3] = {u.x0 + *dx, (u.x0 + u.x1) / 2 + *dx, u.x1 + *dx}, mine_y[3] = {u.y0 + *dy, (u.y0 + u.y1) / 2 + *dy, u.y1 + *dy};
  double best_x = tol, best_y = tol, gx = NAN, gy = NAN, ax = 0, ay = 0;
  #define TRY_X(v) for (int k = 0; k < 3; k++) if (fabs((v) - mine_x[k]) < best_x) { best_x = fabs((v) - mine_x[k]); ax = (v) - mine_x[k]; gx = (v); }
  #define TRY_Y(v) for (int k = 0; k < 3; k++) if (fabs((v) - mine_y[k]) < best_y) { best_y = fabs((v) - mine_y[k]); ay = (v) - mine_y[k]; gy = (v); }
  TRY_X(0) TRY_X(W / 2) TRY_X(W)
  TRY_Y(0) TRY_Y(H / 2) TRY_Y(H)
  for (guint i = 0; m && i < m->objs->len && i < 2000; i++) {
    if (sel_has(po, i) && !po->dup) continue;
    fz_rect b = bounds_of(m->objs->pdata[i]);
    if (fz_is_empty_rect(b)) continue;
    TRY_X(b.x0) TRY_X((b.x0 + b.x1) / 2) TRY_X(b.x1)
    TRY_Y(b.y0) TRY_Y((b.y0 + b.y1) / 2) TRY_Y(b.y1)
  }
  #undef TRY_X
  #undef TRY_Y
  po->gap_x.n = po->gap_y.n = 0;
  GArray *near = g_array_new(FALSE, FALSE, sizeof(fz_rect));
  GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
  for (guint i = 0; m && i < m->objs->len && i < 400; i++) {
    SlPdfObj *o = m->objs->pdata[i];
    fz_rect b = bounds_of(o);
    if ((sel_has(po, i) && !po->dup) || fz_is_empty_rect(b) || (b.x1 - b.x0 > W * .9 && b.y1 - b.y0 > H * .9)) continue;
    if (o->group) {
      gpointer at = g_hash_table_lookup(seen, GINT_TO_POINTER(o->group));
      if (at) { fz_rect *g = &g_array_index(near, fz_rect, GPOINTER_TO_INT(at) - 1); *g = fz_union_rect(*g, b); continue; }
      g_hash_table_insert(seen, GINT_TO_POINTER(o->group), GINT_TO_POINTER((int)near->len + 1));
    }
    g_array_append_val(near, b);
  }
  g_hash_table_unref(seen);
  if (isnan(gx)) {
    double a = even_gap(near, u.x0 + *dx, u.x1 + *dx, u.y0 + *dy + ay, u.y1 + *dy + ay, FALSE, tol, &po->gap_x.a0, &po->gap_x.at);
    if (!isnan(a)) { ax = a; po->gap_x.n = 2; }
  }
  if (isnan(gy)) {
    double a = even_gap(near, u.y0 + *dy, u.y1 + *dy, u.x0 + *dx + ax, u.x1 + *dx + ax, TRUE, tol, &po->gap_y.a0, &po->gap_y.at);
    if (!isnan(a)) { ay = a; po->gap_y.n = 2; }
  }
  g_array_unref(near);
  *dx += ax;
  *dy += ay;
  po->guide_x = gx;
  po->guide_y = gy;
}

gboolean pdfobj_motion(PdfObjects *po, GdkEventMotion *ev) {
  if (!po) return FALSE;
  po->shift = (ev->state & GDK_SHIFT_MASK) != 0;
  if (po->pick) {
    po->pick_x = ev->x;
    po->pick_y = ev->y;
    po->pick_c = sample(po, ev->x, ev->y);
    pv_set_cursor(po->pv, "crosshair");
    pv_redraw(po->pv);
    return TRUE;
  }
  if (po->cropping) { crop_motion(po, ev->x, ev->y); return TRUE; }
  if (po->drag == D_CORNER && po->corner_live) {
    SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
    if (!o) return TRUE;
    if (!po->hide) start_drag(po);
    SlShape *sh = po->corner_live;
    SlCorner c[SL_CORNERS_MAX];
    int n = sl_corners_get(sh, c);
    if (po->corner_k >= n) return TRUE;
    const SlCorner *k = &c[po->corner_k];
    double px, py, lx, ly;
    to_page(po, po->cpage, ev->x, ev->y, &px, &py);
    po->corner_x = px;
    po->corner_y = py;
    geo_local(&po->g0, px, py, &lx, &ly);
    double r0 = po->corner_r0[po->corner_k];
    double r = (r0 / MAX(k->sin_half, 1e-3) + sl_corner_along(sh, k, lx + po->g0.w / 2, ly + po->g0.h / 2) - po->corner_p0) * k->sin_half;
    r = MAX(po->shift ? round(r / 5) * 5 : round(r), 0);
    if (po->corner_one) {
      float v[SL_CORNERS_MAX];
      for (int i = 0; i < n; i++) v[i] = (float)po->corner_r0[i];
      sl_corners_set(sh, v);
      sl_corners_put(sh, po->corner_k, r);
    } else sl_corners_put(sh, -1, r);
    sl_corners_get(sh, c);
    po->corner_now = round(c[po->corner_k].r);
    pv_redraw(po->pv);
    return TRUE;
  }
  if (po->drag == D_PRESS) {
    if (fabs(ev->x - po->ax) + fabs(ev->y - po->ay) < MOVE_PX) return TRUE;
    GPtrArray *mv = moving(po);
    gboolean any = mv->len > 0;
    g_ptr_array_unref(mv);
    if (!any) return TRUE;
    if (sel_n(po) == 1 && in_table(po, po->cpage, obj_of(po, po->cpage, po->cobj))) choose(po, po->cpage, po->cobj, TRUE);
    po->drag = D_MOVE;
    po->mdx = po->mdy = 0;
    po->mk = 1;
    po->guide_x = po->guide_y = NAN;
    po->gap_x.n = po->gap_y.n = 0;
    po->dup = (ev->state & (GDK_MOD1_MASK | GDK_CONTROL_MASK)) != 0;
    start_drag(po);
  }
  if (po->drag == D_BAND) {
    double px, py;
    to_page(po, po->band_page, ev->x, ev->y, &px, &py);
    po->band = fz_make_rect(MIN(px, po->bx), MIN(py, po->by), MAX(px, po->bx), MAX(py, po->by));
    pv_redraw(po->pv);
    return TRUE;
  }
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  double s = pv_scale(po->pv);
  if (po->drag == D_MOVE && o) {
    double W = po->src->w[po->cpage], H = po->src->h[po->cpage];
    double dx = (ev->x - po->ax) / s, dy = (ev->y - po->ay) / s;
    if (po->shift) { if (fabs(dx) > fabs(dy)) dy = 0; else dx = 0; }
    GPtrArray *mv = moving(po);
    fz_rect u = fz_empty_rect;
    for (guint i = 0; i < mv->len; i++) u = fz_union_rect(u, bounds_of(mv->pdata[i]));
    if (po->dup || !(ev->state & (GDK_MOD1_MASK | GDK_CONTROL_MASK))) snap_move(po, u, &dx, &dy, s);
    else { po->guide_x = po->guide_y = NAN; po->gap_x.n = po->gap_y.n = 0; }
    double cx = (u.x0 + u.x1) / 2, cy = (u.y0 + u.y1) / 2;
    dx = CLAMP(dx, -cx, W - cx);
    dy = CLAMP(dy, -cy, H - cy);
    g_ptr_array_unref(mv);
    po->mdx = dx;
    po->mdy = dy;
    po->lg = po->g0;
    po->lg.x += dx;
    po->lg.y += dy;
    po->live = fz_translate_rect(o->box, dx, dy);
    pv_set_cursor(po->pv, po->dup ? "copy" : "move");
    pv_redraw(po->pv);
    return TRUE;
  }
  if (po->drag == D_EDGE && o) {
    po->mdx = (ev->x - po->ax) / s;
    po->mdy = (ev->y - po->ay) / s;
    edge_limit(po, o);
    pv_set_cursor(po->pv, po->edge_c ? "col-resize" : "row-resize");
    pv_redraw(po->pv);
    return TRUE;
  }
  if (po->drag == D_TURN && o) {
    if (!po->hide) start_drag(po);
    fz_point c = turn_middle(po);
    double px, py;
    to_page(po, po->cpage, ev->x, ev->y, &px, &py);
    po->turn = snap_angle(atan2(py - c.y, px - c.x) * 180 / G_PI - 90, po->shift);
    if (po->turn > 180) po->turn -= 360;
    pv_set_cursor(po->pv, "grabbing");
    pv_redraw(po->pv);
    return TRUE;
  }
  if (po->drag == D_SCALE && o) {
    if (!po->hide) start_drag(po);
    fz_rect u = chosen_bounds(po);
    int h = po->corner;
    gboolean left = h == 1 || h == 4, top = h <= 2;
    double ax = left ? u.x1 : u.x0, ay = top ? u.y1 : u.y0, vx = (left ? u.x0 : u.x1) - ax, vy = (top ? u.y0 : u.y1) - ay;
    double dx = (ev->x - po->ax) / s, dy = (ev->y - po->ay) / s, l2 = MAX(vx * vx + vy * vy, 1e-6);
    double least = MIN(1, 12 / MAX(sqrt(l2), 1));
    po->mk = CLAMP(((vx + dx) * vx + (vy + dy) * vy) / l2, MAX(least, .02), 20);
    po->mdx = ax * (1 - po->mk);
    po->mdy = ay * (1 - po->mk);
    pv_set_cursor(po->pv, handle_cursor(po, h));
    pv_redraw(po->pv);
    return TRUE;
  }
  if (po->drag == D_SIZE && o) {
    if (!po->hide) start_drag(po);
    double W = po->src->w[po->cpage];
    if (free_form(o)) {
      double px, py;
      to_page(po, po->cpage, ev->x, ev->y, &px, &py);
      pull(po, px, py);
      pv_set_cursor(po->pv, po->corner == H_ROT ? "grabbing" : handle_cursor(po, po->corner));
      pv_redraw(po->pv);
      return TRUE;
    }
    fz_rect r0 = o->box;
    double w = r0.x1 - r0.x0, dx = (ev->x - po->ax) / s;
    double least = MIN(w, 24);
    po->live = r0;
    if (po->corner == 5) po->live.x0 = CLAMP(r0.x0 + dx, 0, r0.x1 - least);
    else po->live.x1 = CLAMP(r0.x1 + dx, r0.x0 + least, W);
    pv_set_cursor(po->pv, "ew-resize");
    pv_redraw(po->pv);
    return TRUE;
  }
  if (po->tv) return FALSE;
  int corner = handle_at(po, ev->x, ev->y);
  if (corner) {
    pv_set_cursor(po->pv, handle_cursor(po, corner));
    return TRUE;
  }
  int ec, er;
  if (edge_at(po, ev->x, ev->y, &ec, &er)) {
    pv_set_cursor(po->pv, ec ? "col-resize" : "row-resize");
    return TRUE;
  }
  double px, py;
  int page = pv_page_at(po->pv, ev->x, ev->y, &px, &py);
  int was_p = po->hpage, was_o = po->hobj;
  po->hpage = po->hobj = -1;
  if (page >= 0 && !model_of(po, page, FALSE)) {
    if (po->read_page != page && po->reading) { g_source_remove(po->reading); po->reading = 0; }
    po->read_page = page;
    if (!po->reading) po->reading = g_timeout_add(120, read_rested, po);
  } else if (page >= 0) {
    int i = obj_at(po, page, px, py, 2);
    if (i >= 0) { po->hpage = page; po->hobj = i; }
  }
  if (was_p != po->hpage || was_o != po->hobj) pv_redraw(po->pv);
  if (po->hobj < 0) return FALSE;
  SlPdfObj *h = obj_of(po, po->hpage, po->hobj);
  pv_set_cursor(po->pv, h->kind == SL_PDF_TEXT && (po->hpage == po->cpage && po->hobj == po->cobj) ? "text" : "move");
  return TRUE;
}

static gboolean geo_same(const Geo *a, const Geo *b) {
  return fabs(a->x - b->x) < 0.01 && fabs(a->y - b->y) < 0.01 && fabs(a->w - b->w) < 0.01 && fabs(a->h - b->h) < 0.01 && fabs(a->rot - b->rot) < 0.01 &&
         a->fh == b->fh && a->fv == b->fv;
}

static void put_geo(PdfObjects *po, SlPdfObj *now, const Geo *g) {
  if (!now->shape) now->shape = sl_shape_new(SL_SHAPE_PIC);
  geo_to_shape(g, now->shape);
  if (now->kind == SL_PDF_PICTURE) {
    now->ctm = ctm_of_geo(g);
    now->box = fz_transform_rect(fz_unit_rect, now->ctm);
  } else {
    now->box = geo_bounds(g);
    if (now->shape->text) now->shape->dirty |= SL_DIRTY_TEXT;
  }
}

static void scale_shape(SlShape *sh, double k) {
  sh->line.width *= k;
  sh->shadow.blur *= k;
  sh->shadow.dist *= k;
  SlText *t = sh->text;
  if (!t) return;
  t->ins_l *= k; t->ins_t *= k; t->ins_r *= k; t->ins_b *= k;
  for (int p = 0; p < t->n_paras; p++) {
    SlPara *a = &t->paras[p];
    a->end_size *= k; a->mar_l *= k; a->indent *= k; a->spc_bef *= k; a->spc_aft *= k; a->line_pts *= k;
    for (int r = 0; r < a->n_runs; r++) { a->runs[r].size *= k; a->runs[r].spacing *= k; a->runs[r].dirty |= SL_RUN_SIZE; }
  }
  sh->dirty |= SL_DIRTY_TEXT | SL_DIRTY_LINE;
}

static SlPdfObj *moved_copy(PdfObjects *po, const SlPdfObj *o, double k, double dx, double dy) {
  g_mutex_lock(&po->src->lock);
  SlPdfObj *now = sl_pdf_obj_copy(CTX(po), o);
  g_mutex_unlock(&po->src->lock);
  if (k != 1) {
    Geo g = geo_of(now);
    if (now->shape) {
      scale_shape(now->shape, k);
      now->shape->w *= k;
      now->shape->h *= k;
      now->shape->x *= k;
      now->shape->y *= k;
    }
    if (free_form(now)) {
      g.x *= k; g.y *= k; g.w *= k; g.h *= k;
      put_geo(po, now, &g);
    }
  }
  if (free_form(now)) {
    Geo g = geo_of(now);
    g.x += dx;
    g.y += dy;
    put_geo(po, now, &g);
  } else {
    now->shape->x += dx;
    now->shape->y += dy;
    now->shape->dirty |= SL_DIRTY_XFRM;
  }
  return now;
}

static void move_chosen(PdfObjects *po, double k, double dx, double dy, const char *title) {
  GPtrArray *mv = moving(po), *nows = g_ptr_array_new();
  for (guint i = 0; i < mv->len; i++) g_ptr_array_add(nows, moved_copy(po, mv->pdata[i], k, dx, dy));
  GArray *keep = g_array_copy(po->sel);
  int primary = po->cobj >= 0 && obj_of(po, po->cpage, po->cobj) ? obj_of(po, po->cpage, po->cobj)->id : 0;
  GArray *ids = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint k = 0; k < keep->len; k++) { SlPdfObj *t = obj_of(po, po->cpage, g_array_index(keep, int, k)); if (t) g_array_append_val(ids, t->id); }
  int page = po->cpage;
  if (mv->len && change_many(po, page, mv, nows, title, 0)) {
    GArray *want = g_array_new(FALSE, FALSE, sizeof(int));
    if (primary) g_array_append_val(want, primary);
    for (guint k = 0; k < ids->len; k++) g_array_append_val(want, g_array_index(ids, int, k));
    choose_ids(po, page, want);
    g_array_unref(want);
  }
  g_array_unref(ids);
  g_array_unref(keep);
  g_ptr_array_unref(mv);
  g_ptr_array_unref(nows);
}

static void turn_chosen(PdfObjects *po, double a) {
  GPtrArray *mv = moving(po), *nows = g_ptr_array_new();
  fz_point c = turn_middle(po);
  for (guint i = 0; i < mv->len; i++) {
    SlPdfObj *now = cell_copy(po, mv->pdata[i]);
    Geo g = geo_of(now);
    if (now->kind == SL_PDF_TEXT) {
      g = geo_of_shape(now->shape);
      if (!now->shape->prst) now->shape->prst = g_strdup("rect");
      now->kind = SL_PDF_SHAPE;
      if (!boxed(now)) g.h = MAX(1, sl_text_height(po->pres, now->shape->text, g.w));
    }
    double t = a * G_PI / 180, x = g.x + g.w / 2 - c.x, y = g.y + g.h / 2 - c.y;
    g.x = c.x + x * cos(t) - y * sin(t) - g.w / 2;
    g.y = c.y + x * sin(t) + y * cos(t) - g.h / 2;
    g.rot = fmod(g.rot + a, 360);
    if (g.rot > 180) g.rot -= 360;
    if (g.rot <= -180) g.rot += 360;
    put_geo(po, now, &g);
    g_ptr_array_add(nows, now);
  }
  if (mv->len) change_many(po, po->cpage, mv, nows, _("Повернуть"), 0);
  g_ptr_array_unref(mv);
  g_ptr_array_unref(nows);
}

gboolean pdfobj_release(PdfObjects *po, GdkEventButton *ev) {
  if (!po || ev->button != 1 || !po->drag) return FALSE;
  if (po->drag == D_CROP) { po->drag = D_NONE; bar_place(po); pv_redraw(po->pv); return TRUE; }
  int drag = po->drag;
  po->drag = D_NONE;
  if (drag == D_BAND) {
    Model *m = model_of(po, po->band_page, FALSE);
    double s = pv_scale(po->pv);
    gboolean add = (ev->state & GDK_SHIFT_MASK) && po->cpage == po->band_page;
    if (!add) { po->cpage = po->cobj = -1; sel_sync(po); }
    if (m && (po->band.x1 - po->band.x0) * s + (po->band.y1 - po->band.y0) * s > MOVE_PX) {
      for (guint i = 0; i < m->objs->len; i++) {
        fz_rect b = bounds_of(m->objs->pdata[i]);
        if (b.x0 < po->band.x0 || b.y0 < po->band.y0 || b.x1 > po->band.x1 || b.y1 > po->band.y1 || sel_has(po, i)) continue;
        int v = i;
        if (po->cobj < 0) { po->cpage = po->band_page; po->cobj = v; g_array_set_size(po->sel, 0); }
        g_array_append_val(po->sel, v);
      }
      for (guint k = 0; po->cobj >= 0 && k < po->sel->len; k++) {
        SlPdfObj *t = m->objs->pdata[g_array_index(po->sel, int, k)];
        for (guint i = 0; t->group && i < m->objs->len; i++)
          if (((SlPdfObj *)m->objs->pdata[i])->group == t->group && !sel_has(po, i)) { int v = i; g_array_append_val(po->sel, v); }
      }
    }
    po->band = fz_empty_rect;
    bar_place(po);
    pv_redraw(po->pv);
    return TRUE;
  }
  int page = po->cpage, i = po->cobj;
  SlPdfObj *o = obj_of(po, page, i);
  if (!o) { hide_object(po, -1, NULL); return TRUE; }
  if (drag == D_CORNER) {
    SlShape *live = po->corner_live;
    po->corner_live = NULL;
    SlShape *was = corner_shape(o);
    gboolean same = !live || !was || (!g_strcmp0(live->prst, was->prst) && !memcmp(live->adj, was->adj, sizeof live->adj) &&
                                      !memcmp(live->corner, was->corner, sizeof live->corner));
    if (was) sl_shape_free(was);
    if (same) { hide_object(po, -1, NULL); if (live) sl_shape_free(live); bar_place(po); pv_redraw(po->pv); return TRUE; }
    g_mutex_lock(&po->src->lock);
    SlPdfObj *now = sl_pdf_obj_copy(CTX(po), o);
    hide_clear(po);
    g_mutex_unlock(&po->src->lock);
    corners_take(now, live);
    sl_shape_free(live);
    change(po, page, i, now, _("Скругление"));
    pv_page_now(po->pv, page);
    bar_place(po);
    pv_redraw(po->pv);
    return TRUE;
  }
  if (drag == D_TURN) {
    g_mutex_lock(&po->src->lock);
    hide_clear(po);
    g_mutex_unlock(&po->src->lock);
    g_clear_pointer(&po->look, cairo_surface_destroy);
    g_clear_pointer(&po->mlooks, g_ptr_array_unref);
    if (fabs(po->turn) > .05) turn_chosen(po, po->turn);
    pv_page_now(po->pv, page);
    after_change(po);
    return TRUE;
  }
  if (drag == D_EDGE) {
    edge_set(po, page, o);
    pv_page_now(po->pv, page);
    after_change(po);
    return TRUE;
  }
  if (drag == D_PRESS && po->corner == 4) {
    choose(po, page, i, FALSE);
    text_open(po, page, i, ev->x, ev->y);
    return TRUE;
  }
  if (drag == D_PRESS && po->dbl && !o->lock) {
    po->dbl = FALSE;
    choose(po, page, i, FALSE);
    if (o->kind == SL_PDF_TEXT || (o->kind == SL_PDF_SHAPE && !is_line(o) && !is_icon(o))) { text_open(po, page, i, ev->x, ev->y); return TRUE; }
    if (o->kind == SL_PDF_PICTURE) { crop_begin(po); return TRUE; }
  }
  if (drag == D_PRESS) {
    if (po->corner >= 2) choose(po, page, i, po->corner == 3);
    else if (is_text(o) && po->corner && sel_n(po) == 1 && !o->lock) { text_open(po, page, i, ev->x, ev->y); return TRUE; }
    bar_place(po);
    pv_redraw(po->pv);
    return TRUE;
  }
  g_clear_pointer(&po->look, cairo_surface_destroy);
  g_clear_pointer(&po->mlooks, g_ptr_array_unref);
  if (drag == D_SCALE) {
    g_mutex_lock(&po->src->lock);
    hide_clear(po);
    g_mutex_unlock(&po->src->lock);
    if (fabs(po->mk - 1) > .002) move_chosen(po, po->mk, po->mdx, po->mdy, _("Размер"));
    pv_page_now(po->pv, page);
    bar_place(po);
    pv_redraw(po->pv);
    return TRUE;
  }
  if (drag == D_MOVE) {
    double dx = po->mdx, dy = po->mdy;
    po->guide_x = po->guide_y = NAN;
    g_mutex_lock(&po->src->lock);
    hide_clear(po);
    g_mutex_unlock(&po->src->lock);
    po->gap_x.n = po->gap_y.n = 0;
    if (po->dup && (fabs(dx) > 0.01 || fabs(dy) > 0.01)) duplicate_by(po, dx, dy);
    else if (fabs(dx) > 0.01 || fabs(dy) > 0.01) move_chosen(po, 1, dx, dy, _("Переместить"));
    po->dup = FALSE;
    pv_page_now(po->pv, page);
    bar_place(po);
    pv_redraw(po->pv);
    return TRUE;
  }
  fz_rect r = po->live;
  gboolean ff = free_form(o);
  if (ff ? geo_same(&po->lg, &po->g0) : rect_near(r, o->box, 0.05)) { hide_object(po, -1, NULL); bar_place(po); return TRUE; }
  g_mutex_lock(&po->src->lock);
  SlPdfObj *now = sl_pdf_obj_copy(CTX(po), o);
  hide_clear(po);
  g_mutex_unlock(&po->src->lock);
  const char *what = _("Размер");
  if (ff) {
    if (text_shape_only(now) && po->corner <= 4 && po->g0.w > 0) scale_shape(now->shape, po->lg.w / po->g0.w);
    put_geo(po, now, &po->lg);
    if (text_shape_only(now) && po->corner != H_ROT) text_shape_fit(po, now);
    if (po->corner == H_ROT) what = _("Повернуть");
  } else {
    text_width(o, r, &now->shape->x, &now->shape->w);
    now->shape->h = sl_text_height(po->pres, now->shape->text, now->shape->w);
    now->shape->dirty |= SL_DIRTY_XFRM;
  }
  change(po, page, i, now, what);
  pv_page_now(po->pv, page);
  bar_place(po);
  pv_redraw(po->pv);
  return TRUE;
}

static void after_change(PdfObjects *po) {
  bar_place(po);
  pv_redraw(po->pv);
}

static gboolean cells_only(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (!in_table(po, po->cpage, o)) return FALSE;
  Model *m = model_of(po, po->cpage, FALSE);
  for (guint i = 0; m && i < m->objs->len; i++) if (((SlPdfObj *)m->objs->pdata[i])->group == o->group && !sel_has(po, (int)i)) return TRUE;
  return FALSE;
}

static gboolean e_empty(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (!in_table(po, po->cpage, obj_of(po, po->cpage, po->cobj)) || !now->shape || !now->shape->text) return FALSE;
  empty_text(now->shape->text);
  return TRUE;
}

static void nudge(PdfObjects *po, double dx, double dy) {
  if (cells_only(po)) choose(po, po->cpage, po->cobj, TRUE);
  move_chosen(po, 1, dx, dy, _("Переместить"));
  after_change(po);
}

static void reorder(PdfObjects *po, int place) {
  GPtrArray *all = sel_objs(po), *nows = g_ptr_array_new();
  for (guint i = 0; i < all->len; i++) {
    g_mutex_lock(&po->src->lock);
    g_ptr_array_add(nows, sl_pdf_obj_copy(CTX(po), all->pdata[i]));
    g_mutex_unlock(&po->src->lock);
  }
  if (all->len) change_many(po, po->cpage, all, nows, place > 0 ? _("На передний план") : _("На задний план"), place);
  g_ptr_array_unref(all);
  g_ptr_array_unref(nows);
  after_change(po);
}

static gboolean add_many(PdfObjects *po, int page, GPtrArray *objs, const char *title) {
  if (!objs->len) return FALSE;
  if (!model_of(po, page, TRUE)) { free_come(po, g_ptr_array_ref(objs)); return FALSE; }
  GPtrArray *gone = g_ptr_array_new();
  for (guint i = 0; i < objs->len; i++) ((SlPdfObj *)objs->pdata[i])->id = 0;
  gboolean ok = write_page(po, page, gone, objs, title, 0);
  GArray *ids = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint i = 0; ok && i < objs->len; i++) g_array_append_val(ids, ((SlPdfObj *)objs->pdata[i])->id);
  g_ptr_array_unref(gone);
  free_come(po, g_ptr_array_ref(objs));
  if (ok) choose_ids(po, page, ids);
  else od_toast(pv_canvas(po->pv), _("Не получилось"));
  g_array_unref(ids);
  return ok;
}

static void paste_objs(PdfObjects *po, int page, GPtrArray *src, double dx, double dy, const char *title) {
  GPtrArray *add = g_ptr_array_new();
  GHashTable *groups = g_hash_table_new(g_direct_hash, g_direct_equal);
  double W = po->src->w[page], H = po->src->h[page];
  if (po->at_page == page) {
    fz_rect u = fz_empty_rect;
    for (guint i = 0; i < src->len; i++) u = fz_union_rect(u, bounds_of(src->pdata[i]));
    dx = po->at_x - (u.x0 + u.x1) / 2;
    dy = po->at_y - (u.y0 + u.y1) / 2;
  }
  po->at_page = -1;
  for (guint i = 0; i < src->len; i++) {
    g_mutex_lock(&po->src->lock);
    SlPdfObj *c = sl_pdf_obj_copy(CTX(po), src->pdata[i]);
    g_mutex_unlock(&po->src->lock);
    c->id = 0;
    c->form[0] = 0;
    c->lock = FALSE;
    if (c->group) {
      gpointer g = g_hash_table_lookup(groups, GINT_TO_POINTER(c->group));
      if (!g) { g = GINT_TO_POINTER(new_id()); g_hash_table_insert(groups, GINT_TO_POINTER(c->group), g); }
      c->group = GPOINTER_TO_INT(g);
    }
    if (c->kind == SL_PDF_TEXT && !free_form(c)) {
      c->shape->x = CLAMP(c->shape->x + dx, -c->shape->w / 2, MAX(0, W - c->shape->w / 2));
      c->shape->y = CLAMP(c->shape->y + dy, -c->shape->h / 2, MAX(0, H - c->shape->h / 2));
      c->shape->dirty |= SL_DIRTY_XFRM;
    } else {
      Geo g = geo_of(c);
      g.x = CLAMP(g.x + dx, -g.w / 2, W - g.w / 2);
      g.y = CLAMP(g.y + dy, -g.h / 2, H - g.h / 2);
      put_geo(po, c, &g);
    }
    if (c->marks) g_array_set_size(c->marks, 0);
    if (c->rules) g_array_set_size(c->rules, 0);
    g_ptr_array_add(add, c);
  }
  g_hash_table_unref(groups);
  add_many(po, page, add, title);
  g_ptr_array_unref(add);
  after_change(po);
}

static void duplicate_by(PdfObjects *po, double dx, double dy) {
  GPtrArray *all = sel_objs(po);
  fz_rect u = chosen_bounds(po);
  int page = po->cpage;
  po->at_page = -1;
  if (all->len) {
    paste_objs(po, page, all, dx, dy, _("Дублировать"));
    SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
    po->dup_id = o ? o->id : 0;
    po->dup_page = page;
    po->dup_dx = u.x0;
    po->dup_dy = u.y0;
  }
  g_ptr_array_unref(all);
}

static void duplicate_chosen(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  gboolean again = o && po->dup_id && po->dup_page == po->cpage;
  if (again) {
    again = FALSE;
    GPtrArray *all = sel_objs(po);
    for (guint i = 0; i < all->len; i++) again |= ((SlPdfObj *)all->pdata[i])->id == po->dup_id;
    g_ptr_array_unref(all);
  }
  fz_rect u = chosen_bounds(po);
  double dx = 12, dy = 12;
  if (again) { dx = u.x0 - po->dup_dx; dy = u.y0 - po->dup_dy; }
  if (fabs(dx) + fabs(dy) < 1) dx = dy = 12;
  duplicate_by(po, dx, dy);
}

#define CLIP_TARGET "application/x-docs-pdf-elements"

typedef struct { char *obj; cairo_surface_t *pic; } ClipPart;
struct ClipData { PdfObjects *po; char *text; GArray *parts; };
static struct ClipData *clip_now;

static void clip_part_clear(gpointer p) {
  g_free(((ClipPart *)p)->obj);
  g_clear_pointer(&((ClipPart *)p)->pic, cairo_surface_destroy);
}

static void clip_get(GtkClipboard *cb, GtkSelectionData *sd, guint info, gpointer data) {
  struct ClipData *c = data;
  if (info == 1) gtk_selection_data_set(sd, gdk_atom_intern_static_string(CLIP_TARGET), 8, (const guchar *)"1", 1);
  else gtk_selection_data_set_text(sd, c->text, -1);
}

static void clip_clear(GtkClipboard *cb, gpointer data) {
  struct ClipData *c = data;
  if (c->po) c->po->clip_data = NULL;
  if (clip_now == c) clip_now = NULL;
  g_array_unref(c->parts);
  g_free(c->text);
  g_free(c);
}

static void clip_free(PdfObjects *po) {
  if (!po->clip) return;
  for (guint i = 0; i < po->clip->len; i++) sl_pdf_obj_free(CTX(po), po->clip->pdata[i]);
  g_clear_pointer(&po->clip, g_ptr_array_unref);
}

static void copy_chosen(PdfObjects *po) {
  GPtrArray *all = sel_objs(po);
  if (!all->len) { g_ptr_array_unref(all); return; }
  g_mutex_lock(&po->src->lock);
  clip_free(po);
  po->clip = g_ptr_array_new();
  po->clip_page = po->cpage;
  po->clip_n = 1;
  for (guint i = 0; i < all->len; i++) g_ptr_array_add(po->clip, sl_pdf_obj_copy(CTX(po), all->pdata[i]));
  g_mutex_unlock(&po->src->lock);
  g_ptr_array_unref(all);
  GString *t = g_string_new("");
  for (guint i = 0; i < po->clip->len; i++) {
    SlPdfObj *c = po->clip->pdata[i];
    if (!c->shape || !c->shape->text) continue;
    char *x = sl_text_plain(c->shape->text);
    if (t->len) g_string_append_c(t, '\n');
    g_string_append(t, x);
    g_free(x);
  }
  struct ClipData *cd = g_new0(struct ClipData, 1);
  cd->po = po;
  cd->text = g_string_free(t, FALSE);
  cd->parts = g_array_new(FALSE, TRUE, sizeof(ClipPart));
  g_array_set_clear_func(cd->parts, clip_part_clear);
  g_mutex_lock(&po->src->lock);
  for (guint i = 0; i < po->clip->len; i++) {
    SlPdfObj *c = po->clip->pdata[i];
    if (c->raw || !c->shape) continue;
    ClipPart part = {0};
    if (c->kind == SL_PDF_PICTURE) {
      if (!c->image) continue;
      double k = MIN(1, 4000.0 / MAX(MAX(c->image->w, c->image->h), 1));
      part.pic = image_surface(CTX(po), c->image, MAX(1, c->image->w * k), MAX(1, c->image->h * k));
      if (!part.pic) continue;
      Geo g = geo_of(c);
      geo_to_shape(&g, c->shape);
    }
    part.obj = obj_save(c);
    g_array_append_val(cd->parts, part);
  }
  g_mutex_unlock(&po->src->lock);
  GtkTargetList *tl = gtk_target_list_new(NULL, 0);
  gtk_target_list_add(tl, gdk_atom_intern_static_string(CLIP_TARGET), GTK_TARGET_SAME_APP, 1);
  gtk_target_list_add_text_targets(tl, 2);
  int n;
  GtkTargetEntry *te = gtk_target_table_new_from_list(tl, &n);
  gtk_clipboard_set_with_data(gtk_widget_get_clipboard(pv_canvas(po->pv), GDK_SELECTION_CLIPBOARD), te, n, clip_get, clip_clear, cd);
  clip_now = cd;
  po->clip_data = cd;
  gtk_target_table_free(te, n);
  gtk_target_list_unref(tl);
}

static gboolean insert_picture_pixbuf(PdfObjects *po, int page, GdkPixbuf *pb, double x, double y);
static void insert_plain_text(PdfObjects *po, int page, const char *text);

static void paste_clip(PdfObjects *po, int page) {
  if (page != po->clip_page) { po->clip_page = page; po->clip_n = 0; }
  double d = 12 * (po->clip_n++ % 20);
  paste_objs(po, page, po->clip, d, d, _("Вставить"));
}

static gboolean paste_foreign(PdfObjects *po, int page) {
  fz_context *ctx = CTX(po);
  GPtrArray *src = g_ptr_array_new();
  for (guint i = 0; i < clip_now->parts->len; i++) {
    ClipPart *part = &g_array_index(clip_now->parts, ClipPart, i);
    SlPdfObj *o = obj_load(part->obj, strlen(part->obj));
    if (!o) continue;
    if (o->kind == SL_PDF_PICTURE) {
      GdkPixbuf *pb = gdk_pixbuf_get_from_surface(part->pic, 0, 0, cairo_image_surface_get_width(part->pic), cairo_image_surface_get_height(part->pic));
      char *png = NULL;
      gsize n = 0;
      if (pb && gdk_pixbuf_save_to_buffer(pb, &png, &n, "png", NULL, NULL)) {
        fz_buffer *b = NULL;
        fz_var(b);
        g_mutex_lock(&po->src->lock);
        fz_try(ctx) {
          b = fz_new_buffer_from_copied_data(ctx, (unsigned char *)png, n);
          o->image = fz_new_image_from_buffer(ctx, b);
        } fz_always(ctx) fz_drop_buffer(ctx, b);
        fz_catch(ctx) o->image = NULL;
        g_mutex_unlock(&po->src->lock);
      }
      g_free(png);
      if (pb) g_object_unref(pb);
      Geo g = geo_of_shape(o->shape);
      o->ctm = ctm_of_geo(&g);
      o->box = fz_transform_rect(fz_unit_rect, o->ctm);
      if (!o->image) {
        g_mutex_lock(&po->src->lock);
        sl_pdf_obj_free(ctx, o);
        g_mutex_unlock(&po->src->lock);
        continue;
      }
    }
    g_ptr_array_add(src, o);
  }
  gboolean any = src->len > 0;
  if (any) paste_objs(po, page, src, 0, 0, _("Вставить"));
  else od_toast(pv_canvas(po->pv), _("Не получилось"));
  g_mutex_lock(&po->src->lock);
  for (guint i = 0; i < src->len; i++) sl_pdf_obj_free(ctx, src->pdata[i]);
  g_mutex_unlock(&po->src->lock);
  g_ptr_array_unref(src);
  return TRUE;
}

static gboolean paste(PdfObjects *po) {
  gboolean chosen = obj_of(po, po->cpage, po->cobj) != NULL;
  int page = chosen ? po->cpage : view_page(po);
  GtkClipboard *cb = gtk_widget_get_clipboard(pv_canvas(po->pv), GDK_SELECTION_CLIPBOARD);
  if (po->clip && po->clip_data) {
    paste_clip(po, page);
    return TRUE;
  }
  if (clip_now && clip_now->parts->len) return paste_foreign(po, page);
  if (gtk_clipboard_wait_is_image_available(cb)) {
    GdkPixbuf *pb = gtk_clipboard_wait_for_image(cb);
    if (pb) {
      insert_picture_pixbuf(po, page, pb, -1, -1);
      g_object_unref(pb);
      return TRUE;
    }
  }
  if (gtk_clipboard_wait_is_text_available(cb)) {
    char *t = gtk_clipboard_wait_for_text(cb);
    if (t && *t) insert_plain_text(po, page, t);
    gboolean done = t && *t;
    g_free(t);
    return done;
  }
  if (po->clip) { paste_clip(po, page); return TRUE; }
  return FALSE;
}

typedef struct {
  int group, rows, cols;
  double *x, *y;
  SlPdfObj **at;
} Table;

static void table_free(Table *t) {
  if (!t) return;
  g_free(t->x);
  g_free(t->y);
  g_free(t->at);
  g_free(t);
}

static int by_value(gconstpointer a, gconstpointer b) { double d = *(const double *)a - *(const double *)b; return d < 0 ? -1 : d > 0; }

static void unique(GArray *a) {
  g_array_sort(a, by_value);
  for (guint i = a->len; i-- > 1;) if (g_array_index(a, double, i) - g_array_index(a, double, i - 1) < 1) g_array_remove_index(a, i);
}

static int place_in(const GArray *a, double v) {
  for (guint i = 0; i < a->len; i++) if (fabs(g_array_index(a, double, i) - v) < 1) return (int)i;
  return -1;
}

static Table *table_of(PdfObjects *po, int page, int group) {
  Model *m = group && page >= 0 ? g_hash_table_lookup(po->at, GINT_TO_POINTER(page + 1)) : NULL;
  if (!m) return NULL;
  GPtrArray *cells = g_ptr_array_new();
  GArray *xs = g_array_new(FALSE, FALSE, sizeof(double)), *ys = g_array_new(FALSE, FALSE, sizeof(double));
  gboolean ok = TRUE;
  for (guint i = 0; i < m->objs->len && ok; i++) {
    SlPdfObj *o = m->objs->pdata[i];
    if (o->group != group) continue;
    ok = o->kind == SL_PDF_TEXT && o->id && o->shape && o->shape->text && cells->len < 3000;
    if (!ok) break;
    g_ptr_array_add(cells, o);
    g_array_append_val(xs, o->shape->x);
    g_array_append_val(ys, o->shape->y);
  }
  unique(xs);
  unique(ys);
  Table *t = NULL;
  if (ok && cells->len && xs->len * ys->len == cells->len) {
    t = g_new0(Table, 1);
    t->group = group;
    t->rows = ys->len;
    t->cols = xs->len;
    t->x = g_new0(double, t->cols + 1);
    t->y = g_new0(double, t->rows + 1);
    t->at = g_new0(SlPdfObj *, t->rows * t->cols);
    memcpy(t->x, xs->data, sizeof(double) * t->cols);
    memcpy(t->y, ys->data, sizeof(double) * t->rows);
    for (guint i = 0; i < cells->len && ok; i++) {
      SlPdfObj *o = cells->pdata[i];
      int c = place_in(xs, o->shape->x), r = place_in(ys, o->shape->y);
      ok = c >= 0 && r >= 0 && !t->at[r * t->cols + c];
      if (!ok) break;
      t->at[r * t->cols + c] = o;
      t->x[t->cols] = MAX(t->x[t->cols], o->shape->x + o->shape->w);
      t->y[t->rows] = MAX(t->y[t->rows], o->shape->y + o->shape->h);
    }
    for (int i = 0; ok && i < t->rows * t->cols; i++) {
      const SlShape *sh = t->at[i]->shape;
      int c = i % t->cols, r = i / t->cols;
      ok = fabs(sh->x + sh->w - t->x[c + 1]) < 1.5 && fabs(sh->y + sh->h - t->y[r + 1]) < 1.5;
    }
    if (!ok) g_clear_pointer(&t, table_free);
  }
  g_ptr_array_unref(cells);
  g_array_unref(xs);
  g_array_unref(ys);
  return t;
}

static gboolean in_table(PdfObjects *po, int page, const SlPdfObj *o) {
  if (!o || !o->group || o->kind != SL_PDF_TEXT) return FALSE;
  Table *t = table_of(po, page, o->group);
  gboolean is = t != NULL;
  table_free(t);
  return is;
}

static int table_find(const Table *t, const SlPdfObj *o) {
  for (int i = 0; i < t->rows * t->cols; i++) if (t->at[i] == o) return i;
  return 0;
}

static SlPdfObj *cell_copy(PdfObjects *po, const SlPdfObj *o) {
  g_mutex_lock(&po->src->lock);
  SlPdfObj *c = sl_pdf_obj_copy(CTX(po), o);
  g_mutex_unlock(&po->src->lock);
  return c;
}

static SlPdfObj *cell_like(PdfObjects *po, const SlPdfObj *o) {
  SlPdfObj *c = cell_copy(po, o);
  c->id = 0;
  c->form[0] = 0;
  empty_text(c->shape->text);
  return c;
}

static void empty_text(SlText *t) {
  while (t->n_paras > 1) sl_para_clear(&t->paras[--t->n_paras]);
  if (t->n_paras) {
    SlPara *p = &t->paras[0];
    while (p->n_runs > 1) sl_run_clear(&p->runs[--p->n_runs]);
    if (p->n_runs) {
      g_free(p->runs[0].text);
      p->runs[0].text = g_strdup("");
      p->runs[0].kind = SL_RUN_TEXT;
    }
  }
}

static void cell_put(SlPdfObj *c, double x, double y, double w, double h) {
  c->shape->x = x;
  c->shape->y = y;
  c->shape->w = w;
  c->shape->h = h;
  c->shape->dirty |= SL_DIRTY_XFRM | SL_DIRTY_TEXT;
  c->box = fz_make_rect(x, y, x + w, y + h);
}

static gboolean table_write(PdfObjects *po, int page, const Table *t, SlPdfObj **cells, int rows, int cols, const double *w, double *h, int cur,
                            gboolean whole, const char *title) {
  GPtrArray *gone = g_ptr_array_new(), *come = g_ptr_array_new();
  for (int i = 0; i < t->rows * t->cols; i++) g_ptr_array_add(gone, t->at[i]);
  double y = t->y[0], total = 0;
  for (int r = 0; r < rows; r++) {
    for (int c = 0; c < cols; c++) h[r] = MAX(h[r], sl_text_height(po->pres, cells[r * cols + c]->shape->text, w[c]));
    total += h[r];
  }
  double H = po->src->h[page];
  if (y + total > H && total > t->y[t->rows] - t->y[0]) y = MAX(MIN(y, 0), H - total);
  for (int r = 0; r < rows; r++) {
    double x = t->x[0];
    for (int c = 0; c < cols; c++) {
      cell_put(cells[r * cols + c], x, y, w[c], h[r]);
      g_ptr_array_add(come, cells[r * cols + c]);
      x += w[c];
    }
    y += h[r];
  }
  gboolean ok = write_page(po, page, gone, come, title, 0);
  GArray *ids = g_array_new(FALSE, FALSE, sizeof(int));
  if (ok) {
    g_array_append_val(ids, cells[CLAMP(cur, 0, rows * cols - 1)]->id);
    for (int i = 0; whole && i < rows * cols; i++) g_array_append_val(ids, cells[i]->id);
  }
  g_ptr_array_unref(gone);
  free_come(po, come);
  if (ok) choose_ids(po, page, ids);
  else od_toast(pv_canvas(po->pv), _("Не получилось"));
  g_array_unref(ids);
  return ok;
}

static double *table_sizes(const double *edge, int n, int room) {
  double *s = g_new0(double, n + room);
  for (int i = 0; i < n; i++) s[i] = edge[i + 1] - edge[i];
  return s;
}

static gboolean table_typed(PdfObjects *po, int page, int i, SlPdfObj *now) {
  SlPdfObj *o = obj_of(po, page, i);
  Table *t = o && o->group ? table_of(po, page, o->group) : NULL;
  if (!t) return FALSE;
  int k = table_find(t, o), r = k / t->cols;
  double *w = table_sizes(t->x, t->cols, 0), *h = table_sizes(t->y, t->rows, 0);
  gboolean grows = sl_text_height(po->pres, now->shape->text, w[k % t->cols]) > h[r] + .1;
  if (!grows) cell_put(now, t->x[k % t->cols], t->y[r], w[k % t->cols], h[r]);
  else {
    SlPdfObj **cells = g_new0(SlPdfObj *, t->rows * t->cols);
    for (int j = 0; j < t->rows * t->cols; j++) cells[j] = j == k ? now : cell_copy(po, t->at[j]);
    now->id = o->id;
    table_write(po, page, t, cells, t->rows, t->cols, w, h, k, FALSE, _("Текст"));
    g_free(cells);
  }
  g_free(w);
  g_free(h);
  table_free(t);
  return grows;
}

static void table_settle(PdfObjects *po, int page, GPtrArray *olds, GPtrArray *nows) {
  GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
  guint n = olds->len;
  for (guint i = 0; i < n; i++) {
    SlPdfObj *o = olds->pdata[i], *now = nows->pdata[i];
    if (!now || !o->group || now->group != o->group || g_hash_table_contains(seen, GINT_TO_POINTER(o->group))) continue;
    g_hash_table_add(seen, GINT_TO_POINTER(o->group));
    Table *t = table_of(po, page, o->group);
    if (!t) continue;
    double *w = table_sizes(t->x, t->cols, 0), *h = table_sizes(t->y, t->rows, 0);
    SlPdfObj **cells = g_new0(SlPdfObj *, t->rows * t->cols);
    for (guint k = 0; k < n; k++) {
      SlPdfObj *a = olds->pdata[k];
      if (a->group != o->group || !nows->pdata[k]) continue;
      int at = table_find(t, a);
      cells[at] = nows->pdata[k];
      h[at / t->cols] = MAX(h[at / t->cols], sl_text_height(po->pres, cells[at]->shape->text, w[at % t->cols]));
    }
    double y = t->y[0];
    for (int r = 0; r < t->rows; y += h[r++])
      for (int c = 0; c < t->cols; c++) {
        int at = r * t->cols + c;
        gboolean moves = fabs(y - t->y[r]) > .05 || fabs(h[r] - (t->y[r + 1] - t->y[r])) > .05;
        if (!cells[at]) {
          if (!moves) continue;
          cells[at] = cell_copy(po, t->at[at]);
          g_ptr_array_add(olds, t->at[at]);
          g_ptr_array_add(nows, cells[at]);
        }
        cell_put(cells[at], t->x[c], y, w[c], h[r]);
      }
    g_free(cells);
    g_free(w);
    g_free(h);
    table_free(t);
  }
  g_hash_table_unref(seen);
}

enum { TB_ABOVE, TB_BELOW, TB_LEFT, TB_RIGHT, TB_ROW_DEL, TB_COL_DEL, TB_EVEN, TB_DEL };

static void table_change(PdfObjects *po, int what) {
  if (po->tv) tv_close(po, TRUE);
  int page = po->cpage;
  SlPdfObj *o = obj_of(po, page, po->cobj);
  Table *t = o && !o->lock ? table_of(po, page, o->group) : NULL;
  if (!t) return;
  gboolean whole = sel_n(po) > 1;
  if (what == TB_DEL || (what == TB_ROW_DEL && t->rows == 1) || (what == TB_COL_DEL && t->cols == 1)) {
    table_free(t);
    choose(po, page, po->cobj, TRUE);
    delete_chosen(po);
    return;
  }
  int k = table_find(t, o), r = k / t->cols, c = k % t->cols, rows = t->rows, cols = t->cols;
  double *w = table_sizes(t->x, t->cols, 1), *h = table_sizes(t->y, t->rows, 1);
  int row_at = what == TB_ABOVE ? r : what == TB_BELOW ? r + 1 : -1, col_at = what == TB_LEFT ? c : what == TB_RIGHT ? c + 1 : -1;
  int row_like = r == 0 && t->rows > 1 ? 1 : r;
  if (row_at >= 0) {
    rows++;
    for (int i = rows - 1; i > row_at; i--) h[i] = h[i - 1];
    double least = 0;
    for (int i = 0; i < t->cols; i++) {
      SlPdfObj *e = cell_like(po, t->at[row_like * t->cols + i]);
      least = MAX(least, sl_text_height(po->pres, e->shape->text, w[i]));
      g_mutex_lock(&po->src->lock);
      sl_pdf_obj_free(CTX(po), e);
      g_mutex_unlock(&po->src->lock);
    }
    for (int i = 0; i < t->rows; i++) if (t->y[i + 1] - t->y[i] >= least - .1) { h[row_at] = i ? MIN(h[row_at], t->y[i + 1] - t->y[i]) : t->y[1] - t->y[0]; }
    h[row_at] = MAX(h[row_at], least);
  }
  if (col_at >= 0) {
    cols++;
    for (int i = cols - 1; i > col_at; i--) w[i] = w[i - 1];
    w[col_at] = t->x[c + 1] - t->x[c];
    double sum = 0, room = po->src->w[page] - t->x[0] - 12, was = t->x[t->cols] - t->x[0];
    for (int i = 0; i < cols; i++) sum += w[i];
    if (sum > MAX(room, was)) for (int i = 0; i < cols; i++) w[i] *= MAX(room, was) / sum;
  }
  if (what == TB_ROW_DEL) { rows--; for (int i = r; i < rows; i++) h[i] = h[i + 1]; }
  if (what == TB_COL_DEL) { cols--; for (int i = c; i < cols; i++) w[i] = w[i + 1]; }
  if (what == TB_EVEN) for (int i = 0; i < cols; i++) w[i] = (t->x[t->cols] - t->x[0]) / cols;
  SlPdfObj **cells = g_new0(SlPdfObj *, rows * cols);
  for (int i = 0; i < rows; i++)
    for (int j = 0; j < cols; j++) {
      int sr = row_at >= 0 && i > row_at ? i - 1 : what == TB_ROW_DEL && i >= r ? i + 1 : i;
      int sc = col_at >= 0 && j > col_at ? j - 1 : what == TB_COL_DEL && j >= c ? j + 1 : j;
      cells[i * cols + j] = i == row_at ? cell_like(po, t->at[row_like * t->cols + j]) : j == col_at ? cell_like(po, t->at[sr * t->cols + c])
                                                                                                     : cell_copy(po, t->at[sr * t->cols + sc]);
    }
  int nr = row_at >= 0 ? row_at : MIN(r, rows - 1), nc = col_at >= 0 ? col_at : MIN(c, cols - 1);
  table_write(po, page, t, cells, rows, cols, w, h, nr * cols + nc, whole, _("Таблица"));
  g_free(cells);
  g_free(w);
  g_free(h);
  table_free(t);
  after_change(po);
}

static void table_menu_row(GtkWidget *b, PdfObjects *po) {
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  table_change(po, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pe-v")));
}

static void table_rows(GtkWidget *pop, PdfObjects *po, gboolean one) {
  pop_row(pop, "row-insert-top", _("Вставить строку выше"), TB_ABOVE, G_CALLBACK(table_menu_row), po);
  pop_row(pop, "row-insert-bottom", _("Вставить строку ниже"), TB_BELOW, G_CALLBACK(table_menu_row), po);
  pop_row(pop, "column-insert-left", _("Вставить столбец слева"), TB_LEFT, G_CALLBACK(table_menu_row), po);
  pop_row(pop, "column-insert-right", _("Вставить столбец справа"), TB_RIGHT, G_CALLBACK(table_menu_row), po);
  pop_row(pop, "layout-distribute-vertical", _("Одинаковые столбцы"), TB_EVEN, G_CALLBACK(table_menu_row), po);
  od_popover_add_separator(pop);
  pop_row(pop, "row-remove", _("Удалить строку"), TB_ROW_DEL, G_CALLBACK(table_menu_row), po);
  pop_row(pop, "column-remove", _("Удалить столбец"), TB_COL_DEL, G_CALLBACK(table_menu_row), po);
  if (!one) pop_row(pop, "trash", _("Удалить таблицу"), TB_DEL, G_CALLBACK(table_menu_row), po);
}

static gboolean table_tab(PdfObjects *po, gboolean back) {
  SlPdfObj *o = obj_of(po, po->tpage, po->tobj);
  int page = po->tpage, id = o ? o->id : 0;
  if (!in_table(po, page, o)) return FALSE;
  tv_close(po, TRUE);
  choose_id(po, page, id);
  o = obj_of(po, page, po->cobj);
  Table *t = o ? table_of(po, page, o->group) : NULL;
  if (!t) return TRUE;
  int k = table_find(t, o) + (back ? -1 : 1), want = 0;
  if (k >= 0 && k < t->rows * t->cols) want = t->at[k]->id;
  gboolean more = k >= t->rows * t->cols;
  int cols = t->cols;
  table_free(t);
  if (k < 0) return TRUE;
  if (more) {
    table_change(po, TB_BELOW);
    o = obj_of(po, page, po->cobj);
    t = o ? table_of(po, page, o->group) : NULL;
    if (t) want = t->at[(t->rows - 1) * cols]->id;
    table_free(t);
  }
  if (!want) return TRUE;
  choose_id(po, page, want);
  if (po->cobj >= 0) {
    choose(po, page, po->cobj, FALSE);
    text_open(po, page, po->cobj, -1, -1);
  }
  return TRUE;
}

static gboolean edge_at(PdfObjects *po, double x, double y, int *c, int *r) {
  *c = *r = 0;
  SlPdfObj *o = po->tv ? NULL : obj_of(po, po->cpage, po->cobj);
  if (!o || o->lock || !o->group || o->kind != SL_PDF_TEXT) return FALSE;
  double px, py, tol = od_ui(4) / MAX(pv_scale(po->pv), 1e-6);
  to_page(po, po->cpage, x, y, &px, &py);
  fz_rect u = chosen_bounds(po);
  if (sel_n(po) > 1 && (px < u.x0 - tol || px > u.x1 + tol || py < u.y0 - tol || py > u.y1 + tol)) return FALSE;
  Table *t = table_of(po, po->cpage, o->group);
  if (!t) return FALSE;
  if (py > t->y[0] && py < t->y[t->rows] + tol && px > t->x[0] && px < t->x[t->cols] + tol) {
    double best = tol;
    for (int i = 1; i <= t->cols; i++) if (py < t->y[t->rows] && fabs(px - t->x[i]) < best) { best = fabs(px - t->x[i]); *c = i; }
    for (int i = 1; i <= t->rows; i++) if (px < t->x[t->cols] && fabs(py - t->y[i]) < best) { best = fabs(py - t->y[i]); *r = i; *c = 0; }
  }
  table_free(t);
  return *c || *r;
}

static void edge_limit(PdfObjects *po, const SlPdfObj *o) {
  Table *t = table_of(po, po->cpage, o->group);
  if (!t) return;
  const double least = 16;
  if (po->edge_c) {
    int c = MIN(po->edge_c, t->cols);
    double lo = least - (t->x[c] - t->x[c - 1]), hi = c < t->cols ? t->x[c + 1] - t->x[c] - least : po->src->w[po->cpage] - t->x[c];
    po->mdx = CLAMP(po->mdx, MIN(lo, 0), MAX(hi, 0));
    po->mdy = 0;
  } else {
    int r = MIN(po->edge_r, t->rows);
    po->mdy = CLAMP(po->mdy, MIN(0, 8 - (t->y[r] - t->y[r - 1])), MAX(0, po->src->h[po->cpage] - t->y[t->rows]));
    po->mdx = 0;
  }
  table_free(t);
}

static void edge_set(PdfObjects *po, int page, SlPdfObj *o) {
  Table *t = fabs(po->mdx) > .2 || fabs(po->mdy) > .2 ? table_of(po, page, o->group) : NULL;
  if (!t) return;
  double *w = table_sizes(t->x, t->cols, 0), *h = table_sizes(t->y, t->rows, 0);
  int c = po->edge_c, r = po->edge_r;
  if (c) { w[c - 1] += po->mdx; if (c < t->cols) w[c] -= po->mdx; }
  else if (r) h[r - 1] += po->mdy;
  SlPdfObj **cells = g_new0(SlPdfObj *, t->rows * t->cols);
  for (int i = 0; i < t->rows * t->cols; i++) cells[i] = cell_copy(po, t->at[i]);
  table_write(po, page, t, cells, t->rows, t->cols, w, h, table_find(t, o), sel_n(po) > 1, _("Размер"));
  g_free(cells);
  g_free(w);
  g_free(h);
  table_free(t);
}

static void edge_draw(PdfObjects *po, cairo_t *cr, const SlPdfObj *o) {
  Table *t = table_of(po, po->cpage, o->group);
  if (!t) return;
  double x0, y0, x1, y1;
  if (po->edge_c) {
    double x = t->x[MIN(po->edge_c, t->cols)] + po->mdx;
    pv_to_canvas(po->pv, po->cpage, x, t->y[0], &x0, &y0);
    pv_to_canvas(po->pv, po->cpage, x, t->y[t->rows], &x1, &y1);
  } else {
    double y = t->y[MIN(po->edge_r, t->rows)] + po->mdy;
    pv_to_canvas(po->pv, po->cpage, t->x[0], y, &x0, &y0);
    pv_to_canvas(po->pv, po->cpage, t->x[t->cols], y, &x1, &y1);
  }
  cairo_move_to(cr, round(x0), round(y0));
  cairo_line_to(cr, round(x1), round(y1));
  edge_stroke(cr, .6, 2, 1);
  table_free(t);
}

static int view_page(PdfObjects *po) {
  OdDoc *d = pv_doc(po->pv);
  return CLAMP(d->ops->get_page(d), 0, po->src->n - 1);
}

static void select_all(PdfObjects *po) {
  int page = obj_of(po, po->cpage, po->cobj) ? po->cpage : view_page(po);
  Model *m = model_of(po, page, TRUE);
  if (!m || !m->objs->len) return;
  po->cpage = page;
  g_array_set_size(po->sel, 0);
  for (guint i = 0; i < m->objs->len; i++) {
    int v = i;
    if (!((SlPdfObj *)m->objs->pdata[i])->lock) g_array_append_val(po->sel, v);
  }
  if (!po->sel->len) { int v = 0; g_array_append_val(po->sel, v); }
  po->cobj = g_array_index(po->sel, int, 0);
  after_change(po);
}

static gboolean choose_next(PdfObjects *po, gboolean back) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  int page = o ? po->cpage : view_page(po);
  Model *m = model_of(po, page, TRUE);
  int n = m ? (int)m->objs->len : 0, group = o ? o->group : 0, i = o ? po->cobj : back ? n : -1;
  if (!n) return FALSE;
  for (int k = 0; k < n; k++) {
    i = (i + (back ? -1 : 1) + n) % n;
    SlPdfObj *t = m->objs->pdata[i];
    if (group && t->group == group) continue;
    choose(po, page, i, TRUE);
    GtkAdjustment *va = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(pv_canvas(po->pv)));
    double x0, y0, x1, y1;
    box_canvas(po, page, chosen_bounds(po), &x0, &y0, &x1, &y1);
    if (va && (y1 < gtk_adjustment_get_value(va) + 20 || y0 > gtk_adjustment_get_value(va) + gtk_adjustment_get_page_size(va) - 20))
      gtk_adjustment_set_value(va, y0 - gtk_adjustment_get_page_size(va) / 3);
    break;
  }
  after_change(po);
  return TRUE;
}

gboolean pdfobj_key(PdfObjects *po, GdkEventKey *ev) {
  if (!po || po->tv) return FALSE;
  guint mods = ev->state & gtk_accelerator_get_default_mod_mask(), k = gdk_keyval_to_lower(ev->keyval);
  if (po->pick) { if (k == GDK_KEY_Escape) pick_end(po, FALSE); return k == GDK_KEY_Escape; }
  if (po->cut) {
    if (k == GDK_KEY_Escape || k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) sl_cut_finish(po->cut, k != GDK_KEY_Escape);
    return !ev->is_modifier;
  }
  if (po->cropping) {
    if (ev->is_modifier) return FALSE;
    if (k == GDK_KEY_Escape || k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) { po->drag = D_NONE; crop_end(po, k != GDK_KEY_Escape); return TRUE; }
    crop_end(po, TRUE);
  }
  po->at_page = -1;
  gboolean chosen = obj_of(po, po->cpage, po->cobj) != NULL;
  if ((mods & ~GDK_SHIFT_MASK) == GDK_CONTROL_MASK) {
    gboolean sh = (mods & GDK_SHIFT_MASK) != 0;
    if (k == GDK_KEY_d && chosen) { duplicate_chosen(po); return TRUE; }
    if (k == GDK_KEY_c && chosen) { copy_chosen(po); return TRUE; }
    if (k == GDK_KEY_x && chosen) { copy_chosen(po); po->clip_n = 0; delete_chosen(po); return TRUE; }
    if (k == GDK_KEY_v && !sh) return paste(po);
    if (k == GDK_KEY_g && chosen) { group_chosen(po, !sh); return TRUE; }
    if (k == GDK_KEY_l && sh && chosen) { lock_chosen(po); return TRUE; }
    if (k == GDK_KEY_a && !sh) {
      select_all(po);
      return TRUE;
    }
    if ((ev->keyval == GDK_KEY_bracketright || ev->keyval == GDK_KEY_braceright) && chosen) { reorder(po, sh ? 1 : 2); return TRUE; }
    if ((ev->keyval == GDK_KEY_bracketleft || ev->keyval == GDK_KEY_braceleft) && chosen) { reorder(po, sh ? -1 : -2); return TRUE; }
    return FALSE;
  }
  if (mods == (GDK_CONTROL_MASK | GDK_MOD1_MASK) && chosen) {
    if (k == GDK_KEY_c) { style_copy(po); return TRUE; }
    if (k == GDK_KEY_v) { if (style_now.sh) edit_all(po, e_style, NULL, _("Вставить стиль")); return TRUE; }
  }
  if (!(mods & ~GDK_SHIFT_MASK) && (k == GDK_KEY_Tab || k == GDK_KEY_ISO_Left_Tab) && (chosen || !(mods & GDK_SHIFT_MASK))) return choose_next(po, (mods & GDK_SHIFT_MASK) != 0);
  if ((mods & ~GDK_SHIFT_MASK) || !chosen) return FALSE;
  double step = mods & GDK_SHIFT_MASK ? 10 : 1;
  switch (ev->keyval) {
  case GDK_KEY_Delete: case GDK_KEY_BackSpace: delete_chosen(po); return TRUE;
  case GDK_KEY_Escape: pdfobj_drop(po); return TRUE;
  case GDK_KEY_Left: nudge(po, -step, 0); return TRUE;
  case GDK_KEY_Right: nudge(po, step, 0); return TRUE;
  case GDK_KEY_Up: nudge(po, 0, -step); return TRUE;
  case GDK_KEY_Down: nudge(po, 0, step); return TRUE;
  case GDK_KEY_Return: case GDK_KEY_KP_Enter: {
    SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
    if (o->lock) return TRUE;
    if (o->kind == SL_PDF_TEXT || (o->kind == SL_PDF_SHAPE && !is_line(o) && !is_icon(o))) {
      choose(po, po->cpage, po->cobj, FALSE);
      text_open(po, po->cpage, po->cobj, -1, -1);
      return TRUE;
    }
    return FALSE;
  }
  default: return FALSE;
  }
}

static guint32 accent(void) { return od_accent() ? od_accent() : 0x007aff; }

static void set_accent(cairo_t *cr, double a) {
  guint32 c = accent();
  cairo_set_source_rgba(cr, (c >> 16 & 255) / 255.0, (c >> 8 & 255) / 255.0, (c & 255) / 255.0, a);
}

static void outline(cairo_t *cr, double x0, double y0, double x1, double y1, double pad, double r) {
  x0 -= pad; y0 -= pad; x1 += pad; y1 += pad;
  r = MIN(r, MIN(x1 - x0, y1 - y0) / 2);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x1 - r, y0 + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x1 - r, y1 - r, r, 0, G_PI / 2);
  cairo_arc(cr, x0 + r, y1 - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x0 + r, y0 + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

static void box_canvas(PdfObjects *po, int page, fz_rect r, double *x0, double *y0, double *x1, double *y1) {
  pv_to_canvas(po->pv, page, r.x0, r.y0, x0, y0);
  pv_to_canvas(po->pv, page, r.x1, r.y1, x1, y1);
}

static void geo_path(PdfObjects *po, cairo_t *cr, int page, const SlPdfObj *o, const Geo *g) {
  if (is_line(o)) {
    double x0, y0, x1, y1, a, b;
    line_ends(g, &x0, &y0, &x1, &y1);
    pv_to_canvas(po->pv, page, x0, y0, &a, &b);
    cairo_move_to(cr, a, b);
    pv_to_canvas(po->pv, page, x1, y1, &a, &b);
    cairo_line_to(cr, a, b);
    return;
  }
  const double sx[] = {-1, 1, 1, -1}, sy[] = {-1, -1, 1, 1};
  for (int i = 0; i < 4; i++) {
    double cx, cy;
    geo_canvas(po, page, g, sx[i] * g->w / 2, sy[i] * g->h / 2, &cx, &cy);
    if (i) cairo_line_to(cr, cx, cy); else cairo_move_to(cr, cx, cy);
  }
  cairo_close_path(cr);
}

static void edge_stroke(cairo_t *cr, double light, double width, double a) {
  cairo_set_source_rgba(cr, 1, 1, 1, light);
  cairo_set_line_width(cr, width + 2);
  cairo_stroke_preserve(cr);
  set_accent(cr, a);
  cairo_set_line_width(cr, width);
  cairo_stroke(cr);
}

static void round_handle(cairo_t *cr, double x, double y, double r) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, r, 0, 2 * G_PI);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  set_accent(cr, 1);
  cairo_set_line_width(cr, 1.5);
  cairo_stroke(cr);
}

static void side_handle(cairo_t *cr, double x, double y, double angle, double u) {
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_rotate(cr, angle);
  outline(cr, -7 * u, -2.5 * u, 7 * u, 2.5 * u, 0, 2.5 * u);
  cairo_restore(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  set_accent(cr, 1);
  cairo_set_line_width(cr, 1.5);
  cairo_stroke(cr);
}

static void turn_handle(cairo_t *cr, double x, double y, double u) {
  double r = 9 * u;
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, r, 0, 2 * G_PI);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, 0, 0, 0, .18);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  set_accent(cr, 1);
  cairo_set_line_width(cr, 1.6 * u);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, 4.2 * u, -G_PI * .15, G_PI * 1.45);
  cairo_stroke(cr);
  double a = -G_PI * .15, hx = x + 4.2 * u * cos(a), hy = y + 4.2 * u * sin(a);
  cairo_move_to(cr, hx + 2.6 * u, hy - 0.6 * u);
  cairo_line_to(cr, hx, hy);
  cairo_line_to(cr, hx - 0.4 * u, hy - 2.8 * u);
  cairo_stroke(cr);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
}

static void draw_live(PdfObjects *po, cairo_t *cr, const SlPdfObj *o, const Geo *g) {
  SlPdfObj rounded;
  if (po->drag == D_CORNER && po->corner_live && o == obj_of(po, po->cpage, po->cobj)) {
    rounded = *o;
    rounded.shape = po->corner_live;
    if (o->kind == SL_PDF_PICTURE) rounded.mask = shaped(po->corner_live) ? 3 : 0;
    o = &rounded;
  }
  double s = pv_scale(po->pv), ox, oy, a = o->alpha > 0 ? o->alpha : 1;
  pv_to_canvas(po->pv, po->cpage, 0, 0, &ox, &oy);
  cairo_save(cr);
  cairo_translate(cr, ox, oy);
  cairo_scale(cr, s, s);
  if (o->kind == SL_PDF_PICTURE) {
    cairo_surface_t *look = po->cut_look && o->id == po->cut_id ? po->cut_look : o == obj_of(po, po->cpage, po->cobj) ? po->look : NULL;
    if (!look && po->mlooks) {
      GPtrArray *mv = moving(po);
      for (guint i = 0; i < mv->len && i < po->mlooks->len; i++) if (mv->pdata[i] == o) look = po->mlooks->pdata[i];
      g_ptr_array_unref(mv);
    }
    if (look && cairo_image_surface_get_width(look) > 1) {
      if (picture_shadow(o)) {
        SlPdfObj t = *o;
        SlShape *sh = sl_shape_copy(o->shape);
        geo_to_shape(g, sh);
        t.shape = sh;
        render_picture_shadow(cr, po->pres, po->slide, &t);
        sl_shape_free(sh);
      }
      if (framed(o) || cropped(o)) { frame_cairo(cr, g, o); cairo_clip(cr); }
      Geo all = picture_geo(o, g);
      fz_matrix m = ctm_of_geo(&all);
      cairo_matrix_t cm;
      cairo_matrix_init(&cm, m.a, m.b, m.c, m.d, m.e, m.f);
      cairo_transform(cr, &cm);
      cairo_scale(cr, 1.0 / cairo_image_surface_get_width(look), 1.0 / cairo_image_surface_get_height(look));
      cairo_set_source_surface(cr, look, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
      cairo_paint_with_alpha(cr, a);
    }
  } else if (o->shape) {
    SlShape *sh = sl_shape_copy(o->shape);
    if (text_shape_only(o) && po->drag == D_SIZE && po->corner <= 4 && sh->w > 0) scale_shape(sh, g->w / sh->w);
    if (free_form(o)) geo_to_shape(g, sh);
    else { sh->x += g->x - o->shape->x; sh->y += g->y - o->shape->y; }
    render_obj(cr, po->pres, po->slide, o, sh);
    sl_shape_free(sh);
  }
  (void)a;
  cairo_restore(cr);
}

static void draw_gap(PdfObjects *po, cairo_t *cr, double a, double b, double at, gboolean v);

static void draw_guides(PdfObjects *po, cairo_t *cr) {
  double W = po->src->w[po->cpage], H = po->src->h[po->cpage], a, b, c, d;
  cairo_save(cr);
  cairo_set_source_rgb(cr, 1, .18, .55);
  cairo_set_line_width(cr, 1);
  if (!isnan(po->guide_x)) {
    pv_to_canvas(po->pv, po->cpage, po->guide_x, 0, &a, &b);
    pv_to_canvas(po->pv, po->cpage, po->guide_x, H, &c, &d);
    cairo_move_to(cr, round(a) + .5, b);
    cairo_line_to(cr, round(c) + .5, d);
    cairo_stroke(cr);
  }
  if (!isnan(po->guide_y)) {
    pv_to_canvas(po->pv, po->cpage, 0, po->guide_y, &a, &b);
    pv_to_canvas(po->pv, po->cpage, W, po->guide_y, &c, &d);
    cairo_move_to(cr, a, round(b) + .5);
    cairo_line_to(cr, c, round(d) + .5);
    cairo_stroke(cr);
  }
  if (po->gap_x.n) { draw_gap(po, cr, po->gap_x.a0, po->gap_x.a1, po->gap_x.at, FALSE); draw_gap(po, cr, po->gap_x.b0, po->gap_x.b1, po->gap_x.at, FALSE); }
  if (po->gap_y.n) { draw_gap(po, cr, po->gap_y.a0, po->gap_y.a1, po->gap_y.at, TRUE); draw_gap(po, cr, po->gap_y.b0, po->gap_y.b1, po->gap_y.at, TRUE); }
  cairo_restore(cr);
}

static void lock_badge(PdfObjects *po, cairo_t *cr, fz_rect r) {
  static RsvgHandle *lock;
  if (!lock) {
    GBytes *b = g_resources_lookup_data("/docs/icons/lock.svg", 0, NULL);
    if (b) {
      lock = rsvg_handle_new_from_data(g_bytes_get_data(b, NULL), g_bytes_get_size(b), NULL);
      g_bytes_unref(b);
      if (lock) rsvg_handle_set_stylesheet(lock, (const guint8 *)"svg{color:#ffffff}", 18, NULL);
    }
  }
  double x, y, u = od_ui(1), rad = 10 * u;
  pv_to_canvas(po->pv, po->cpage, r.x1, r.y0, &x, &y);
  cairo_save(cr);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, rad, 0, 2 * G_PI);
  set_accent(cr, 1);
  cairo_fill(cr);
  if (lock) {
    RsvgRectangle vp = {x - 7 * u, y - 7 * u, 14 * u, 14 * u};
    rsvg_handle_render_document(lock, cr, &vp, NULL);
  }
  cairo_restore(cr);
}

#define MM (25.4 / 72)

static void pill(PdfObjects *po, cairo_t *cr, int page, double x, double y, double below, const char *text) {
  double cx, cy, u = od_ui(1);
  pv_to_canvas(po->pv, page, x, y, &cx, &cy);
  cy += below;
  GtkWidget *c = pv_canvas(po->pv);
  PangoLayout *l = gtk_widget_create_pango_layout(c, text);
  PangoAttrList *at = pango_attr_list_new();
  pango_attr_list_insert(at, pango_attr_weight_new(PANGO_WEIGHT_SEMIBOLD));
  pango_attr_list_insert(at, pango_attr_font_features_new("tnum"));
  pango_attr_list_insert(at, pango_attr_size_new_absolute((int)(od_ui(12) * PANGO_SCALE)));
  pango_layout_set_attributes(l, at);
  pango_attr_list_unref(at);
  int w, h;
  pango_layout_get_pixel_size(l, &w, &h);
  double bw = w + 16 * u, bh = h + 8 * u;
  GtkAdjustment *ha = gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(c)), *va = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(c));
  double x0 = gtk_adjustment_get_value(ha), x1 = x0 + gtk_adjustment_get_page_size(ha), y0 = gtk_adjustment_get_value(va), y1 = y0 + gtk_adjustment_get_page_size(va);
  cx = round(CLAMP(cx - bw / 2, x0 + 4, MAX(x0 + 4, x1 - bw - 4)));
  cy = round(CLAMP(cy, y0 + 4, MAX(y0 + 4, y1 - bh - 4)));
  outline(cr, cx, cy, cx + bw, cy + bh, 0, bh / 2);
  cairo_set_source_rgba(cr, .09, .1, .12, .94);
  cairo_fill_preserve(cr);
  cairo_set_source_rgba(cr, 1, 1, 1, .18);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_move_to(cr, cx + 8 * u, cy + 4 * u);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

static void drag_pill(PdfObjects *po, cairo_t *cr, SlPdfObj *o) {
  char t[96];
  fz_rect b = chosen_bounds(po);
  double below = od_ui(14);
  gboolean one = sel_n(po) == 1;
  if (po->drag == D_MOVE) {
    b = fz_translate_rect(b, po->mdx, po->mdy);
    g_snprintf(t, sizeof t, _("X %.0f  Y %.0f мм"), b.x0 * MM, b.y0 * MM);
  } else if (po->drag == D_TURN || (po->drag == D_SIZE && po->corner == H_ROT)) {
    double a = po->drag == D_TURN ? po->turn : po->lg.rot;
    g_snprintf(t, sizeof t, "%.0f°", a);
    if (po->drag == D_SIZE) b = geo_bounds(&po->lg);
    if (fabs(a) < 50) below = od_ui(46);
  } else if (po->drag == D_SCALE) {
    b = fz_make_rect(b.x0 * po->mk + po->mdx, b.y0 * po->mk + po->mdy, b.x1 * po->mk + po->mdx, b.y1 * po->mk + po->mdy);
    const SlRun *r = one && o->shape ? first_run(o->shape->text) : NULL;
    if (r) g_snprintf(t, sizeof t, "%.0f pt", r->size * po->mk);
    else g_snprintf(t, sizeof t, _("%.0f × %.0f мм"), (b.x1 - b.x0) * MM, (b.y1 - b.y0) * MM);
  } else if (po->drag == D_CORNER) {
    g_snprintf(t, sizeof t, _("Скругление %g пт"), po->corner_now);
    b = fz_make_rect(po->corner_x, po->corner_y, po->corner_x, po->corner_y);
    below = od_ui(16);
  } else if (po->drag == D_SIZE && free_form(o)) {
    b = geo_bounds(&po->lg);
    if (is_line(o)) g_snprintf(t, sizeof t, _("%.0f мм"), hypot(po->lg.w, po->lg.h) * MM);
    else g_snprintf(t, sizeof t, _("%.0f × %.0f мм"), po->lg.w * MM, po->lg.h * MM);
  } else if (po->drag == D_SIZE) {
    b = po->live;
    g_snprintf(t, sizeof t, _("%.0f мм"), (b.x1 - b.x0) * MM);
  } else if (po->drag == D_EDGE) {
    Table *tb = table_of(po, po->cpage, o->group);
    if (!tb) return;
    int c = MIN(po->edge_c, tb->cols), r = MIN(po->edge_r, tb->rows);
    g_snprintf(t, sizeof t, _("%.0f мм"), (c ? tb->x[c] - tb->x[c - 1] + po->mdx : tb->y[r] - tb->y[r - 1] + po->mdy) * MM);
    if (c) b.x0 = b.x1 = tb->x[c] + po->mdx;
    else b.y1 = tb->y[r] + po->mdy;
    table_free(tb);
  } else return;
  pill(po, cr, po->cpage, (b.x0 + b.x1) / 2, b.y1, below, t);
}

static void draw_gap(PdfObjects *po, cairo_t *cr, double a, double b, double at, gboolean v) {
  double x0, y0, x1, y1, t = 4 * od_ui(1);
  pv_to_canvas(po->pv, po->cpage, v ? at : a, v ? a : at, &x0, &y0);
  pv_to_canvas(po->pv, po->cpage, v ? at : b, v ? b : at, &x1, &y1);
  x0 = round(x0) + .5; x1 = round(x1) + .5; y0 = round(y0) + .5; y1 = round(y1) + .5;
  cairo_move_to(cr, x0, y0);
  cairo_line_to(cr, x1, y1);
  if (v) { cairo_move_to(cr, x0 - t, y0); cairo_line_to(cr, x0 + t, y0); cairo_move_to(cr, x1 - t, y1); cairo_line_to(cr, x1 + t, y1); }
  else { cairo_move_to(cr, x0, y0 - t); cairo_line_to(cr, x0, y0 + t); cairo_move_to(cr, x1, y1 - t); cairo_line_to(cr, x1, y1 + t); }
  cairo_stroke(cr);
}

static Geo crop_geo(PdfObjects *po) {
  const Geo *f = &po->crop_full;
  const double *u = po->crop_u;
  double w = (u[2] - u[0]) * f->w, h = (u[3] - u[1]) * f->h, x, y;
  geo_point(f, ((u[0] + u[2]) / 2 - .5) * f->w, ((u[1] + u[3]) / 2 - .5) * f->h, &x, &y);
  return (Geo){x - w / 2, y - h / 2, w, h, f->rot, f->fh, f->fv};
}

static SlPdfObj *crop_obj(PdfObjects *po, int *at) {
  Model *m = po->cropping ? model_of(po, po->crop_page, TRUE) : NULL;
  for (guint i = 0; m && i < m->objs->len; i++) {
    SlPdfObj *o = m->objs->pdata[i];
    if (o->id == po->crop_id && (o->id || (int)i == po->cobj)) { *at = (int)i; return o; }
  }
  return NULL;
}

static void crop_begin(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (po->cropping || !o || o->lock || o->kind != SL_PDF_PICTURE || o->raw || !o->image) return;
  Geo g = geo_of(o), all = picture_geo(o, &g);
  if (all.w < 1 || all.h < 1) return;
  double lx, ly, k = pv_scale(po->pv) * gtk_widget_get_scale_factor(pv_canvas(po->pv));
  geo_local(&all, g.x + g.w / 2, g.y + g.h / 2, &lx, &ly);
  po->crop_u[0] = CLAMP(.5 + (lx - g.w / 2) / all.w, 0, 1);
  po->crop_u[1] = CLAMP(.5 + (ly - g.h / 2) / all.h, 0, 1);
  po->crop_u[2] = CLAMP(.5 + (lx + g.w / 2) / all.w, 0, 1);
  po->crop_u[3] = CLAMP(.5 + (ly + g.h / 2) / all.h, 0, 1);
  po->crop_full = all;
  po->crop_look = picture_look(po, o, CLAMP((int)(all.w * k), 1, 3000), CLAMP((int)(all.h * k), 1, 3000));
  if (!po->crop_look) return;
  po->crop_page = po->cpage;
  po->crop_id = o->id;
  choose(po, po->cpage, po->cobj, FALSE);
  po->cropping = TRUE;
  hide_object(po, po->cpage, o);
  gtk_widget_grab_focus(pv_canvas(po->pv));
  after_change(po);
}

static void crop_end(PdfObjects *po, gboolean keep) {
  if (!po->cropping) return;
  int i = -1, page = po->crop_page;
  SlPdfObj *o = crop_obj(po, &i);
  Geo g = crop_geo(po);
  const double *u = po->crop_u;
  po->cropping = FALSE;
  po->hpage = po->hobj = -1;
  g_clear_pointer(&po->crop_look, cairo_surface_destroy);
  if (o && keep) {
    Geo was = geo_of(o);
    keep = !geo_same(&was, &g);
  }
  if (o && keep) {
    gboolean fh = po->crop_full.fh, fv = po->crop_full.fv;
    SlPdfObj *now = cell_copy(po, o);
    now->crop = fz_make_rect(fh ? 1 - u[2] : u[0], fv ? 1 - u[3] : u[1], fh ? 1 - u[0] : u[2], fv ? 1 - u[1] : u[3]);
    if (u[0] < .001 && u[1] < .001 && u[2] > .999 && u[3] > .999) now->crop = fz_make_rect(0, 0, 0, 0);
    put_geo(po, now, &g);
    g_mutex_lock(&po->src->lock);
    hide_clear(po);
    g_mutex_unlock(&po->src->lock);
    change(po, page, i, now, _("Обрезать"));
    pv_page_now(po->pv, page);
  } else hide_object(po, -1, NULL);
  pv_set_cursor(po->pv, "default");
  after_change(po);
}

static int crop_handle(PdfObjects *po, double x, double y) {
  Geo g = crop_geo(po);
  double m = od_ui(10);
  for (int h = 1; h <= 8; h++) {
    double cx, cy;
    handle_pos(po, po->crop_page, &g, h, &cx, &cy);
    if (hypot(x - cx, y - cy) < m) return h;
  }
  double px, py, lx, ly;
  to_page(po, po->crop_page, x, y, &px, &py);
  geo_local(&g, px, py, &lx, &ly);
  return fabs(lx) <= g.w / 2 && fabs(ly) <= g.h / 2 ? 9 : 0;
}

static gboolean crop_press(PdfObjects *po, double x, double y) {
  po->crop_h = crop_handle(po, x, y);
  if (!po->crop_h) return FALSE;
  double px, py;
  to_page(po, po->crop_page, x, y, &px, &py);
  geo_local(&po->crop_full, px, py, &po->crop_x, &po->crop_y);
  memcpy(po->crop_u0, po->crop_u, sizeof po->crop_u);
  po->crop_full0 = po->crop_full;
  po->drag = D_CROP;
  if (po->bar) gtk_widget_hide(po->bar);
  pv_redraw(po->pv);
  return TRUE;
}

static void crop_motion(PdfObjects *po, double x, double y) {
  int h = po->drag == D_CROP ? po->crop_h : crop_handle(po, x, y);
  pv_set_cursor(po->pv, !h ? "default" : h == 9 ? "move" : handle_cursor(po, h));
  if (po->drag != D_CROP) return;
  double px, py, lx, ly, *u = po->crop_u;
  const double *u0 = po->crop_u0;
  to_page(po, po->crop_page, x, y, &px, &py);
  geo_local(&po->crop_full0, px, py, &lx, &ly);
  double dx = (lx - po->crop_x) / po->crop_full.w, dy = (ly - po->crop_y) / po->crop_full.h;
  double lw = MIN(u0[2] - u0[0], MAX(8 / po->crop_full.w, .01)), lh = MIN(u0[3] - u0[1], MAX(8 / po->crop_full.h, .01));
  memcpy(u, u0, sizeof po->crop_u);
  if (h == 9) {
    dx = CLAMP(-dx, -u0[0], 1 - u0[2]);
    dy = CLAMP(-dy, -u0[1], 1 - u0[3]);
    u[0] += dx; u[2] += dx; u[1] += dy; u[3] += dy;
    double mx, my;
    geo_point(&po->crop_full0, -dx * po->crop_full0.w, -dy * po->crop_full0.h, &mx, &my);
    po->crop_full.x = mx - po->crop_full.w / 2;
    po->crop_full.y = my - po->crop_full.h / 2;
  }
  if (h == 1 || h == 4 || h == 5) u[0] = CLAMP(u0[0] + dx, 0, u0[2] - lw);
  if (h == 2 || h == 3 || h == 6) u[2] = CLAMP(u0[2] + dx, u0[0] + lw, 1);
  if (h == 1 || h == 2 || h == 7) u[1] = CLAMP(u0[1] + dy, 0, u0[3] - lh);
  if (h == 3 || h == 4 || h == 8) u[3] = CLAMP(u0[3] + dy, u0[1] + lh, 1);
  GdkModifierType mods = 0;
  if (h <= 4 && gtk_get_current_event_state(&mods) && (mods & GDK_SHIFT_MASK)) {
    double w0 = u0[2] - u0[0], h0 = u0[3] - u0[1], k = MIN((u[2] - u[0]) / w0, (u[3] - u[1]) / h0);
    if (h == 1 || h == 4) u[0] = u[2] - w0 * k; else u[2] = u[0] + w0 * k;
    if (h <= 2) u[1] = u[3] - h0 * k; else u[3] = u[1] + h0 * k;
  }
  pv_redraw(po->pv);
}

static void crop_draw(PdfObjects *po, cairo_t *cr) {
  int i;
  SlPdfObj *o = crop_obj(po, &i);
  if (!o) return;
  Geo g = crop_geo(po);
  double s = pv_scale(po->pv), ox, oy, u = od_ui(1);
  pv_to_canvas(po->pv, po->crop_page, 0, 0, &ox, &oy);
  for (int pass = 0; pass < 2; pass++) {
    cairo_save(cr);
    cairo_translate(cr, ox, oy);
    cairo_scale(cr, s, s);
    if (pass) { frame_cairo(cr, &g, o); cairo_clip(cr); }
    fz_matrix m = ctm_of_geo(&po->crop_full);
    cairo_matrix_t cm;
    cairo_matrix_init(&cm, m.a, m.b, m.c, m.d, m.e, m.f);
    cairo_transform(cr, &cm);
    cairo_scale(cr, 1.0 / cairo_image_surface_get_width(po->crop_look), 1.0 / cairo_image_surface_get_height(po->crop_look));
    cairo_set_source_surface(cr, po->crop_look, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_paint_with_alpha(cr, pass ? 1 : .35);
    cairo_restore(cr);
  }
  geo_path(po, cr, po->crop_page, o, &po->crop_full);
  cairo_set_source_rgba(cr, .5, .5, .5, .6);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  for (int k = 1; k <= 2; k++) {
    double a, b, c, d;
    geo_canvas(po, po->crop_page, &g, g.w * (k / 3.0 - .5), -g.h / 2, &a, &b);
    geo_canvas(po, po->crop_page, &g, g.w * (k / 3.0 - .5), g.h / 2, &c, &d);
    cairo_move_to(cr, a, b); cairo_line_to(cr, c, d);
    geo_canvas(po, po->crop_page, &g, -g.w / 2, g.h * (k / 3.0 - .5), &a, &b);
    geo_canvas(po, po->crop_page, &g, g.w / 2, g.h * (k / 3.0 - .5), &c, &d);
    cairo_move_to(cr, a, b); cairo_line_to(cr, c, d);
  }
  cairo_set_source_rgba(cr, 1, 1, 1, .55);
  cairo_stroke(cr);
  geo_path(po, cr, po->crop_page, o, &g);
  edge_stroke(cr, .6, 2, 1);
  for (int k = 1; k <= 8; k++) {
    double cx, cy;
    handle_pos(po, po->crop_page, &g, k, &cx, &cy);
    if (k <= 4) round_handle(cr, cx, cy, 5 * u);
    else side_handle(cr, cx, cy, g.rot * G_PI / 180 + (k <= 6 ? G_PI / 2 : 0), u);
  }
  if (po->drag == D_CROP) {
    char t[64];
    g_snprintf(t, sizeof t, _("%.0f × %.0f мм"), g.w * MM, g.h * MM);
    fz_rect b = geo_bounds(&g);
    pill(po, cr, po->crop_page, (b.x0 + b.x1) / 2, b.y1, od_ui(14), t);
  }
}

static void crop_clicked(GtkWidget *b, PdfObjects *po) { crop_begin(po); }
static void crop_done(GtkWidget *b, PdfObjects *po) { crop_end(po, TRUE); }
static void crop_all(GtkWidget *b, PdfObjects *po) {
  if (!po->cropping) return;
  po->crop_u[0] = po->crop_u[1] = 0;
  po->crop_u[2] = po->crop_u[3] = 1;
  crop_end(po, TRUE);
}

void pdfobj_draw(PdfObjects *po, cairo_t *cr) {
  if (!po || po->sampling) return;
  if (po->cropping) { cairo_save(cr); crop_draw(po, cr); cairo_restore(cr); return; }
  double x0, y0, x1, y1, u = od_ui(1);
  cairo_save(cr);
  SlPdfObj *h = obj_of(po, po->hpage, po->hobj);
  if (h && !po->drag && !(po->hpage == po->cpage && po->hobj == po->cobj) && !(po->tv && po->hpage == po->tpage && po->hobj == po->tobj)) {
    if (free_form(h)) {
      Geo g = geo_of(h);
      geo_path(po, cr, po->hpage, h, &g);
      edge_stroke(cr, .75, 1.5, .95);
    } else {
      box_canvas(po, po->hpage, h->box, &x0, &y0, &x1, &y1);
      outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 3 * u, 3 * u);
      cairo_set_source_rgba(cr, 1, 1, 1, .3);
      cairo_set_line_width(cr, 3);
      cairo_stroke_preserve(cr);
      set_accent(cr, .8);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
    }
  }
  if (po->tv) {
    int x, y;
    gtk_container_child_get(GTK_CONTAINER(pv_canvas(po->pv)), po->tv, "x", &x, "y", &y, NULL);
    int w = gtk_widget_get_allocated_width(po->tv), ht = gtk_widget_get_allocated_height(po->tv);
    SlPdfObj *o = obj_of(po, po->tpage, po->tobj);
    if (o && (boxed(o) || is_shape(o))) {
      SlPdfObj t = *o;
      t.svg = NULL;
      t.shape = sl_shape_copy(o->shape);
      sl_text_free(t.shape->text);
      t.shape->text = NULL;
      Geo g = geo_of(o);
      g.rot = 0;
      draw_live(po, cr, &t, &g);
      sl_shape_free(t.shape);
    }
    if (o) {
      box_canvas(po, po->tpage, shape_rect(o->shape), &x0, &y0, &x1, &y1);
      x0 = MIN(x0, x);
      x1 = MAX(x1, x + w);
      y1 = MAX(y1, y + ht);
      y0 = MIN(y0, y);
    } else { x0 = x; y0 = y; x1 = x + w; y1 = y + ht; }
    outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 4 * u, 3 * u);
    set_accent(cr, .9);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    draw_bullets(po, cr);
  }
  if (po->cut_look) {
    SlPdfObj *c = obj_of(po, po->cut_page, index_of_id(po, po->cut_page, po->cut_id));
    if (c) {
      double ox, oy;
      Geo g = geo_of(c);
      pv_to_canvas(po->pv, po->cut_page, 0, 0, &ox, &oy);
      pv_to_canvas(po->pv, po->cpage, 0, 0, &x0, &y0);
      cairo_save(cr);
      cairo_translate(cr, ox - x0, oy - y0);
      draw_live(po, cr, c, &g);
      cairo_restore(cr);
    }
  }
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  int n = o ? sel_n(po) : 0;
  if (o && !po->tv && po->drag == D_TURN && po->hide) {
    fz_point c = turn_middle(po);
    double mx, my;
    pv_to_canvas(po->pv, po->cpage, c.x, c.y, &mx, &my);
    GPtrArray *mv = moving(po);
    cairo_save(cr);
    cairo_translate(cr, mx, my);
    cairo_rotate(cr, po->turn * G_PI / 180);
    cairo_translate(cr, -mx, -my);
    for (guint i = 0; i < mv->len; i++) { Geo g = geo_of(mv->pdata[i]); draw_live(po, cr, mv->pdata[i], &g); }
    box_canvas(po, po->cpage, chosen_bounds(po), &x0, &y0, &x1, &y1);
    outline(cr, x0, y0, x1, y1, 3 * u, 0);
    edge_stroke(cr, .5, 1.5, 1);
    turn_handle(cr, (x0 + x1) / 2, y1 + od_ui(28), u);
    cairo_restore(cr);
    g_ptr_array_unref(mv);
  } else if (o && !po->tv && po->drag == D_SCALE && po->hide) {
    double s = pv_scale(po->pv), ox, oy;
    pv_to_canvas(po->pv, po->cpage, 0, 0, &ox, &oy);
    GPtrArray *mv = moving(po);
    cairo_save(cr);
    cairo_translate(cr, ox + s * po->mdx, oy + s * po->mdy);
    cairo_scale(cr, po->mk, po->mk);
    cairo_translate(cr, -ox, -oy);
    for (guint i = 0; i < mv->len; i++) { Geo g = geo_of(mv->pdata[i]); draw_live(po, cr, mv->pdata[i], &g); }
    cairo_restore(cr);
    g_ptr_array_unref(mv);
    fz_rect b = chosen_bounds(po);
    b = fz_make_rect(b.x0 * po->mk + po->mdx, b.y0 * po->mk + po->mdy, b.x1 * po->mk + po->mdx, b.y1 * po->mk + po->mdy);
    box_canvas(po, po->cpage, b, &x0, &y0, &x1, &y1);
    outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 5 * u, 0);
    edge_stroke(cr, .5, 1.5, 1);
  } else if (o && !po->tv && po->drag == D_MOVE) {
    GPtrArray *mv = moving(po);
    for (guint i = 0; i < mv->len; i++) {
      SlPdfObj *t = mv->pdata[i];
      Geo g = geo_of(t);
      g.x += po->mdx;
      g.y += po->mdy;
      draw_live(po, cr, t, &g);
      if (mv->len > 1) continue;
      if (free_form(t)) geo_path(po, cr, po->cpage, t, &g);
      else {
        box_canvas(po, po->cpage, fz_translate_rect(t->box, po->mdx, po->mdy), &x0, &y0, &x1, &y1);
        outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 3 * u, 3 * u);
      }
      edge_stroke(cr, .5, 1.5, 1);
    }
    if (mv->len > 1) {
      fz_rect b = fz_empty_rect;
      for (guint i = 0; i < mv->len; i++) b = fz_union_rect(b, bounds_of(mv->pdata[i]));
      box_canvas(po, po->cpage, fz_translate_rect(b, po->mdx, po->mdy), &x0, &y0, &x1, &y1);
      outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 5 * u, 0);
      edge_stroke(cr, .5, 1.5, 1);
    }
    g_ptr_array_unref(mv);
    draw_guides(po, cr);
  } else if (o && !po->tv && n > 1) {
    GPtrArray *all = sel_objs(po);
    guint free_ones = 0;
    gboolean inside = all_one_group(po), table = inside && in_table(po, po->cpage, o);
    GHashTable *seen = g_hash_table_new(g_direct_hash, g_direct_equal);
    for (guint i = 0; i < all->len; i++) {
      SlPdfObj *t = all->pdata[i];
      free_ones += !t->lock;
      if (table) continue;
      if (t->group && !inside) {
        if (!g_hash_table_add(seen, GINT_TO_POINTER(t->group))) continue;
        fz_rect g = fz_empty_rect;
        for (guint k = i; k < all->len; k++) if (((SlPdfObj *)all->pdata[k])->group == t->group) g = fz_union_rect(g, bounds_of(all->pdata[k]));
        box_canvas(po, po->cpage, g, &x0, &y0, &x1, &y1);
        outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 2 * u, 2 * u);
      } else if (free_form(t)) { Geo g = geo_of(t); geo_path(po, cr, po->cpage, t, &g); }
      else {
        box_canvas(po, po->cpage, t->box, &x0, &y0, &x1, &y1);
        outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 2 * u, 2 * u);
      }
      set_accent(cr, all->len > 12 ? .28 : .42);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
    }
    g_hash_table_unref(seen);
    for (guint i = 0; free_ones && i < all->len; i++) if (((SlPdfObj *)all->pdata[i])->lock) lock_badge(po, cr, bounds_of(all->pdata[i]));
    if (!free_ones) lock_badge(po, cr, chosen_bounds(po));
    g_ptr_array_unref(all);
    box_canvas(po, po->cpage, chosen_bounds(po), &x0, &y0, &x1, &y1);
    outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 5 * u, 0);
    edge_stroke(cr, .5, 1.5, 1);
    if (po->drag == D_EDGE) edge_draw(po, cr, o);
    double hx, hy;
    for (int h = 1; h <= 4; h++) if (po->drag != D_EDGE && common_corner(po, h, &hx, &hy)) round_handle(cr, hx, hy, 5 * u);
    if (!po->drag && turn_place(po, &hx, &hy)) turn_handle(cr, hx, hy, u);
  } else if (o && !po->tv && o->lock) {
    if (free_form(o)) { Geo g = geo_of(o); geo_path(po, cr, po->cpage, o, &g); }
    else {
      box_canvas(po, po->cpage, o->box, &x0, &y0, &x1, &y1);
      outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 3 * u, 3 * u);
    }
    edge_stroke(cr, .5, 1.5, 1);
    lock_badge(po, cr, bounds_of(o));
  } else if (o && !po->tv && free_form(o)) {
    gboolean live = po->drag == D_MOVE || po->drag == D_SIZE || po->drag == D_CORNER;
    Geo g = live ? po->lg : geo_of(o);
    if (live) draw_live(po, cr, o, &g);
    geo_path(po, cr, po->cpage, o, &g);
    edge_stroke(cr, .5, 1.5, 1);
    if (is_line(o)) {
      double a0, b0, a1, b1, cx, cy;
      line_ends(&g, &a0, &b0, &a1, &b1);
      pv_to_canvas(po->pv, po->cpage, a0, b0, &cx, &cy);
      round_handle(cr, cx, cy, 5 * u);
      pv_to_canvas(po->pv, po->cpage, a1, b1, &cx, &cy);
      round_handle(cr, cx, cy, 5 * u);
    } else if (!(live && po->drag == D_MOVE)) {
      double s = pv_scale(po->pv), ang = g.rot * G_PI / 180;
      for (int k = 1; k <= 8; k++) {
        if (!has_handle(o, &g, k, s)) continue;
        double cx, cy;
        handle_pos(po, po->cpage, &g, k, &cx, &cy);
        if (k <= 4) round_handle(cr, cx, cy, 5 * u);
        else side_handle(cr, cx, cy, ang + (k <= 6 ? G_PI / 2 : 0), u);
      }
      double cx, cy;
      handle_pos(po, po->cpage, &g, H_ROT, &cx, &cy);
      turn_handle(cr, cx, cy, u);
    }
    double dots[SL_CORNERS_MAX * 2];
    int nd = live ? 0 : corner_dots(po, o, dots);
    for (int k = 0; k < nd; k++) round_handle(cr, dots[k * 2], dots[k * 2 + 1], 3.5 * u);
  } else if (o && !po->tv && in_table(po, po->cpage, o)) {
    box_canvas(po, po->cpage, shape_rect(o->shape), &x0, &y0, &x1, &y1);
    outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 0, 0);
    edge_stroke(cr, .5, 2, 1);
    if (po->drag == D_EDGE) edge_draw(po, cr, o);
  } else if (o && !po->tv) {
    double s = pv_scale(po->pv);
    fz_rect r = po->drag == D_SIZE ? po->live : o->box;
    box_canvas(po, po->cpage, r, &x0, &y0, &x1, &y1);
    if (po->drag == D_SIZE) {
      SlShape *sh = o->shape;
      double sx = sh->x, sw = sh->w, shh = sh->h, ox, oy;
      text_width(o, r, &sh->x, &sh->w);
      sh->h = sl_text_height(po->pres, sh->text, sh->w);
      y1 += (sh->h - shh) * s;
      pv_to_canvas(po->pv, po->cpage, 0, 0, &ox, &oy);
      cairo_save(cr);
      cairo_translate(cr, ox, oy);
      sl_render_shape(cr, po->pres, po->slide, sh, s, NULL);
      cairo_restore(cr);
      sh->x = sx; sh->w = sw; sh->h = shh;
    } else if (po->drag == D_MOVE) {
      double ox, oy;
      pv_to_canvas(po->pv, po->cpage, 0, 0, &ox, &oy);
      cairo_save(cr);
      cairo_translate(cr, ox + (r.x0 - o->box.x0) * s, oy + (r.y0 - o->box.y0) * s);
      sl_render_shape(cr, po->pres, po->slide, o->shape, s, NULL);
      cairo_restore(cr);
    }
    outline(cr, round(x0) + .5, round(y0) + .5, round(x1) - .5, round(y1) - .5, 3 * u, 3 * u);
    cairo_set_source_rgba(cr, 1, 1, 1, .5);
    cairo_set_line_width(cr, 3.5);
    cairo_stroke_preserve(cr);
    set_accent(cr, 1);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
    if (po->drag != D_MOVE) {
      double pad = 3 * u, mid = (y0 + y1) / 2, hh = CLAMP((y1 - y0) / 2 - 3 * u, 3 * u, od_ui(8));
      const double sx[] = {round(x0) - pad, round(x1) + pad};
      for (int i = 0; i < 2; i++) {
        outline(cr, sx[i] - 2.5 * u, mid - hh, sx[i] + 2.5 * u, mid + hh, 0, 2.5 * u);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_fill_preserve(cr);
        set_accent(cr, 1);
        cairo_set_line_width(cr, 1.5);
        cairo_stroke(cr);
      }
      double hx, hy;
      for (int h = 1; h <= 4; h++) if (!po->drag && common_corner(po, h, &hx, &hy)) round_handle(cr, hx, hy, 5 * u);
      if (!po->drag && turn_place(po, &hx, &hy)) turn_handle(cr, hx, hy, u);
    }
  }
  if (o && !po->tv && po->drag > D_PRESS && po->drag != D_BAND) drag_pill(po, cr, o);
  if (po->pick && !isnan(po->pick_x)) {
    double r0 = 17 * u, cx = po->pick_x + 30 * u, cy = po->pick_y - 30 * u;
    cairo_arc(cr, cx, cy, r0, 0, 2 * G_PI);
    cairo_set_source_rgb(cr, po->pick_c.red, po->pick_c.green, po->pick_c.blue);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0, 0, 0, .35);
    cairo_set_line_width(cr, 6 * u);
    cairo_stroke_preserve(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_set_line_width(cr, 4 * u);
    cairo_stroke(cr);
  }
  if (po->drag == D_BAND && po->band_page >= 0) {
    box_canvas(po, po->band_page, po->band, &x0, &y0, &x1, &y1);
    cairo_rectangle(cr, round(x0) + .5, round(y0) + .5, round(x1 - x0), round(y1 - y0));
    set_accent(cr, .12);
    cairo_fill_preserve(cr);
    set_accent(cr, .9);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
}

gboolean pdfobj_chosen(PdfObjects *po) { return po && obj_of(po, po->cpage, po->cobj) != NULL; }

static int text_lines(PdfObjects *po, const SlShape *sh) {
  GArray *rects = g_array_new(FALSE, FALSE, sizeof(SlRect));
  sl_text_rects(po->pres, sh, sh->text, 0, 0, G_MAXINT / 2, rects);
  int lines = 0;
  double last = -1e9;
  for (guint k = 0; k < rects->len; k++) {
    double b = g_array_index(rects, SlRect, k).base;
    if (fabs(b - last) > 0.5) { lines++; last = b; }
  }
  g_array_unref(rects);
  return lines;
}

static void view_middle(PdfObjects *po, int page, double *x, double *y) {
  if (po->at_page == page) { *x = po->at_x; *y = po->at_y; po->at_page = -1; return; }
  GtkWidget *c = pv_canvas(po->pv);
  GtkAdjustment *ha = gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(c)), *va = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(c));
  double cx = ha ? gtk_adjustment_get_value(ha) + gtk_adjustment_get_page_size(ha) / 2 : gtk_widget_get_allocated_width(c) / 2.0;
  double cy = va ? gtk_adjustment_get_value(va) + gtk_adjustment_get_page_size(va) / 2 : gtk_widget_get_allocated_height(c) / 2.0;
  double W = po->src->w[page], H = po->src->h[page];
  to_page(po, page, cx, cy, x, y);
  if (*x < 0 || *x > W || *y < 0 || *y > H) { *x = W / 2; *y = H / 2; }
  *x = CLAMP(*x, W * .15, W * .85);
  *y = CLAMP(*y, H * .15, H * .85);
}

static SlPdfObj *obj_new(SlPdfKind kind, SlShape *sh) {
  SlPdfObj *o = g_new0(SlPdfObj, 1);
  o->kind = kind;
  o->shape = sh;
  o->alpha = 1;
  o->marks = g_array_new(FALSE, FALSE, sizeof(SlPdfMark));
  o->rules = g_array_new(FALSE, FALSE, sizeof(fz_rect));
  return o;
}

static SlShape *text_shape(PdfObjects *po, double W, double H, const char *what, const char *content) {
  gboolean title = !strcmp(what, "title"), sub = !strcmp(what, "subtitle");
  double size = title ? 40 : sub ? 24 : 14;
  size = MAX(8, round(size * CLAMP(MIN(W, H) / 595.0, .5, 3)));
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup("rect");
  sh->text = sl_text_new();
  const char *text = content ? content : title ? _("Заголовок") : sub ? _("Подзаголовок") : _("Текст");
  char **lines = g_strsplit(text, "\n", 200);
  for (int i = 0; lines[i]; i++) {
    SlPara *p = sl_text_add_para(sh->text);
    p->align = title || sub ? SL_ALIGN_CENTER : SL_ALIGN_LEFT;
    p->align_dirty = TRUE;
    p->end_size = size;
    p->line_pct = title ? 1.0 : 1.15;
    g_strchomp(lines[i]);
    if (!*lines[i]) continue;
    SlRun *r = sl_para_add_run(p, lines[i]);
    r->size = size;
    r->bold = title;
    r->color = sl_rgb(title ? 0x111418 : sub ? 0x2a2f37 : 0x30353d);
    g_free(r->font);
    r->font = g_strdup("Carlito");
    r->dirty |= SL_RUN_SIZE | SL_RUN_BOLD | SL_RUN_COLOR | SL_RUN_FONT;
  }
  g_strfreev(lines);
  if (!sh->text->n_paras) sl_text_add_para(sh->text)->end_size = size;
  sh->w = W * 4;
  sh->w = line_width(po, sh) + sh->text->ins_l + sh->text->ins_r + 1;
  if (!title && !sub) sh->w = MIN(MAX(sh->w, MIN(W * .5, 360)), W * .8);
  sh->h = sl_text_height(po->pres, sh->text, sh->w);
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_TEXT;
  return sh;
}

static void insert_text(PdfObjects *po, int page, const char *what) {
  SlShape *sh = text_shape(po, po->src->w[page], po->src->h[page], what, NULL);
  double x, y;
  view_middle(po, page, &x, &y);
  sh->x = x - sh->w / 2;
  sh->y = y - sh->h / 2;
  if (!add_new(po, page, obj_new(SL_PDF_TEXT, sh), _("Текст"))) return;
  text_open(po, po->cpage, po->cobj, -1, -1);
}

static void insert_plain_text(PdfObjects *po, int page, const char *text) {
  char *t = g_utf8_make_valid(text, MIN(strlen(text), 20000));
  SlShape *sh = text_shape(po, po->src->w[page], po->src->h[page], "body", t);
  g_free(t);
  double x, y;
  view_middle(po, page, &x, &y);
  sh->x = x - sh->w / 2;
  sh->y = y - sh->h / 2;
  add_new(po, page, obj_new(SL_PDF_TEXT, sh), _("Вставить"));
  after_change(po);
}

static void insert_shape(PdfObjects *po, int page, const char *prst) {
  gboolean hollow = g_str_has_prefix(prst, "outline:");
  if (hollow) prst += 8;
  double W = po->src->w[page], H = po->src->h[page], d = MIN(W, H) * .28, w = d, h = d;
  gboolean line = !strcmp(prst, "line") || !strcmp(prst, "arrow");
  if (!strcmp(prst, "rect") || !strcmp(prst, "roundRect")) { w = d * 1.3; h = d * .85; }
  else if (!strcmp(prst, "rightArrow")) { w = d * 1.3; h = d * .62; }
  else if (!strcmp(prst, "wedgeRoundRectCallout")) { w = d * 1.3; h = d * .8; }
  else if (line) { w = d * 1.3; h = 0; }
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup(line ? "line" : prst);
  sh->is_line = line;
  if (line) {
    sl_fill_solid(&sh->line.fill, sl_rgb(0x30353d));
    sh->line.width = 3;
    if (!strcmp(prst, "arrow")) { sh->line.tail = SL_ARROW_TRIANGLE; sh->line.tail_size = 1; }
  } else if (hollow) {
    sl_fill_solid(&sh->line.fill, sl_rgb(0x4f6bed));
    sh->line.width = 3;
  } else sl_fill_solid(&sh->fill, sl_rgb(0x4f6bed));
  double x, y;
  view_middle(po, page, &x, &y);
  sh->x = x - w / 2;
  sh->y = y - h / 2;
  sh->w = w;
  sh->h = h;
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_FILL | SL_DIRTY_LINE;
  SlPdfObj *o = obj_new(SL_PDF_SHAPE, sh);
  o->box = fz_make_rect(sh->x, sh->y, sh->x + w, sh->y + h);
  add_new(po, page, o, line ? _("Линия") : _("Фигура"));
  after_change(po);
}

static void insert_icon(PdfObjects *po, int page, const char *name) {
  if (!name || strchr(name, '/') || strlen(name) > 64) return;
  char *path = g_strdup_printf("/docs/elements/%s.svg", name);
  GBytes *b = g_resources_lookup_data(path, 0, NULL);
  g_free(path);
  if (!b) return;
  double W = po->src->w[page], H = po->src->h[page], d = MIN(W, H) * .16, x, y;
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  sh->prst = g_strdup("rect");
  sl_fill_solid(&sh->line.fill, sl_rgb(0x30353d));
  sh->line.width = 0;
  view_middle(po, page, &x, &y);
  sh->x = x - d / 2;
  sh->y = y - d / 2;
  sh->w = sh->h = d;
  sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_LINE;
  SlPdfObj *o = obj_new(SL_PDF_SHAPE, sh);
  o->svg = g_strndup(g_bytes_get_data(b, NULL), g_bytes_get_size(b));
  g_bytes_unref(b);
  add_new(po, page, o, _("Значок"));
  after_change(po);
}

static void insert_table(PdfObjects *po, int page, int rows, int cols) {
  rows = CLAMP(rows, 1, 20);
  cols = CLAMP(cols, 1, 12);
  double W = po->src->w[page], H = po->src->h[page];
  double size = MAX(8, round(11 * CLAMP(MIN(W, H) / 595.0, .7, 3)));
  double cw = MIN(W * .8 / cols, 140), ch = size * 2.4, x, y;
  view_middle(po, page, &x, &y);
  double x0 = x - cw * cols / 2, y0 = MAX(0, y - ch * rows / 2);
  int group = new_id();
  GPtrArray *add = g_ptr_array_new();
  for (int r = 0; r < rows; r++)
    for (int c = 0; c < cols; c++) {
      SlShape *sh = sl_shape_new(SL_SHAPE_SP);
      sh->prst = g_strdup("rect");
      sh->text = sl_text_new();
      sh->text->ins_l = sh->text->ins_r = size * .6;
      sh->text->ins_t = sh->text->ins_b = size * .5;
      SlPara *p = sl_text_add_para(sh->text);
      p->end_size = size;
      p->line_pct = 1.1;
      SlRun *run = sl_para_add_run(p, "");
      run->size = size;
      run->bold = r == 0;
      run->color = sl_rgb(0x30353d);
      g_free(run->font);
      run->font = g_strdup("Carlito");
      run->dirty |= SL_RUN_SIZE | SL_RUN_BOLD | SL_RUN_COLOR | SL_RUN_FONT;
      if (r == 0) sl_fill_solid(&sh->fill, sl_rgb(0xe8ecf7));
      else sl_fill_solid(&sh->fill, sl_rgb(0xffffff));
      sl_fill_solid(&sh->line.fill, sl_rgb(0xb8c0cc));
      sh->line.width = .75;
      sh->x = x0 + c * cw;
      sh->y = y0 + r * ch;
      sh->w = cw;
      sh->h = ch;
      sh->dirty = SL_DIRTY_XFRM | SL_DIRTY_TEXT | SL_DIRTY_FILL | SL_DIRTY_LINE;
      SlPdfObj *o = obj_new(SL_PDF_TEXT, sh);
      o->group = group;
      o->box = fz_make_rect(sh->x, sh->y, sh->x + cw, sh->y + ch);
      g_ptr_array_add(add, o);
    }
  add_many(po, page, add, _("Таблица"));
  g_ptr_array_unref(add);
  after_change(po);
}

static fz_image *load_picture(PdfObjects *po, const char *path) {
  fz_context *ctx = CTX(po);
  char *data = NULL;
  gsize n = 0;
  fz_image *im = NULL;
  fz_buffer *b = NULL;
  fz_var(b); fz_var(im);
  if (!g_file_get_contents(path, &data, &n, NULL)) return NULL;
  g_mutex_lock(&po->src->lock);
  fz_try(ctx) {
    b = fz_new_buffer_from_copied_data(ctx, (unsigned char *)data, n);
    im = fz_new_image_from_buffer(ctx, b);
    if (im && (im->w <= 0 || im->h <= 0)) { fz_drop_image(ctx, im); im = NULL; }
  } fz_always(ctx) fz_drop_buffer(ctx, b);
  fz_catch(ctx) im = NULL;
  g_mutex_unlock(&po->src->lock);
  g_free(data);
  if (im) return im;
  GdkPixbuf *p = gdk_pixbuf_new_from_file(path, NULL);
  char *png = NULL;
  gsize pn = 0;
  if (p && gdk_pixbuf_save_to_buffer(p, &png, &pn, "png", NULL, NULL)) {
    b = NULL;
    g_mutex_lock(&po->src->lock);
    fz_try(ctx) {
      b = fz_new_buffer_from_copied_data(ctx, (unsigned char *)png, pn);
      im = fz_new_image_from_buffer(ctx, b);
    } fz_always(ctx) fz_drop_buffer(ctx, b);
    fz_catch(ctx) im = NULL;
    g_mutex_unlock(&po->src->lock);
  }
  g_free(png);
  if (p) g_object_unref(p);
  return im;
}

static gboolean insert_image(PdfObjects *po, int page, fz_image *im, double x, double y, int mask) {
  double W = po->src->w[page], H = po->src->h[page];
  int xres = 96, yres = 96;
  fz_image_resolution(im, &xres, &yres);
  double w = im->w * 72.0 / MAX(xres, 1), h = im->h * 72.0 / MAX(yres, 1);
  double k = MIN(1, MIN(W * .6 / w, H * .6 / h));
  w *= k;
  h *= k;
  if (mask == 2) w = h = MIN(w, h);
  if (x < 0) view_middle(po, page, &x, &y);
  Geo g = {CLAMP(x - w / 2, -w / 2, W - w / 2), CLAMP(y - h / 2, -h / 2, H - h / 2), w, h, 0, FALSE, FALSE};
  SlPdfObj *o = obj_new(SL_PDF_PICTURE, NULL);
  o->image = im;
  o->mask = mask;
  o->shape = sl_shape_new(SL_SHAPE_PIC);
  geo_to_shape(&g, o->shape);
  o->ctm = ctm_of_geo(&g);
  o->box = fz_transform_rect(fz_unit_rect, o->ctm);
  gboolean ok = add_new(po, page, o, _("Вставить картинку"));
  after_change(po);
  return ok;
}

static gboolean insert_picture_framed(PdfObjects *po, int page, const char *path, double x, double y, int mask) {
  if (!po || page < 0 || page >= po->src->n || !path) return FALSE;
  pdfobj_commit(po);
  fz_image *im = load_picture(po, path);
  if (!im) { od_toast(pv_canvas(po->pv), _("Не удалось открыть картинку")); return FALSE; }
  return insert_image(po, page, im, x, y, mask);
}

gboolean pdfobj_insert_picture(PdfObjects *po, int page, const char *path, double x, double y) {
  int si = po && path && x >= 0 && page >= 0 && page < po->src->n ? shape_for_picture(po, page, x, y) : -1;
  if (si >= 0) {
    pdfobj_commit(po);
    fz_image *im = load_picture(po, path);
    if (!im) { od_toast(pv_canvas(po->pv), _("Не удалось открыть картинку")); return FALSE; }
    return picture_into(po, page, si, im);
  }
  return insert_picture_framed(po, page, path, x, y, 0);
}

static gboolean insert_picture_pixbuf(PdfObjects *po, int page, GdkPixbuf *pb, double x, double y) {
  char *png = NULL;
  gsize n = 0;
  fz_image *im = NULL;
  fz_buffer *b = NULL;
  fz_context *ctx = CTX(po);
  if (!gdk_pixbuf_save_to_buffer(pb, &png, &n, "png", NULL, NULL)) return FALSE;
  fz_var(b); fz_var(im);
  g_mutex_lock(&po->src->lock);
  fz_try(ctx) {
    b = fz_new_buffer_from_copied_data(ctx, (unsigned char *)png, n);
    im = fz_new_image_from_buffer(ctx, b);
  } fz_always(ctx) fz_drop_buffer(ctx, b);
  fz_catch(ctx) im = NULL;
  g_mutex_unlock(&po->src->lock);
  g_free(png);
  int si = im ? shape_for_picture(po, page, x, y) : -1;
  if (si >= 0) return picture_into(po, page, si, im);
  return im && insert_image(po, page, im, x, y, 0);
}

typedef struct { PdfObjects *po; int page, mask; } PickAsk;

static gboolean pick_now(gpointer data) {
  PickAsk *a = data;
  char *path = NULL;
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Вставить картинку"), GTK_WINDOW(gtk_widget_get_toplevel(pv_canvas(a->po->pv))),
                                                        GTK_FILE_CHOOSER_ACTION_OPEN, _("Открыть"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Изображение"));
  gtk_file_filter_add_pixbuf_formats(f);
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
  g_object_unref(n);
  if (path && a->page < a->po->src->n) insert_picture_framed(a->po, a->page, path, -1, -1, a->mask);
  g_free(path);
  g_free(a);
  return G_SOURCE_REMOVE;
}

void pdfobj_insert(PdfObjects *po, int page, const char *what) {
  if (!po || !what || page < 0 || page >= po->src->n) return;
  pdfobj_commit(po);
  if (!model_of(po, page, TRUE)) return;
  int rows, cols;
  if (!strcmp(what, "title") || !strcmp(what, "subtitle") || !strcmp(what, "body")) insert_text(po, page, what);
  else if (!strcmp(what, "picture") || !strcmp(what, "frame-round") || !strcmp(what, "frame-circle")) {
    PickAsk *a = g_new(PickAsk, 1);
    *a = (PickAsk){po, page, !strcmp(what, "frame-round") ? 1 : !strcmp(what, "frame-circle") ? 2 : 0};
    g_idle_add(pick_now, a);
  } else if (g_str_has_prefix(what, "icon:")) insert_icon(po, page, what + 5);
  else if (sscanf(what, "table:%d:%d", &rows, &cols) == 2) insert_table(po, page, rows, cols);
  else insert_shape(po, page, what);
}

static int index_of_id(PdfObjects *po, int page, int id) {
  Model *m = id ? model_of(po, page, FALSE) : NULL;
  for (guint i = 0; m && i < m->objs->len; i++) if (((SlPdfObj *)m->objs->pdata[i])->id == id) return (int)i;
  return -1;
}

static void image_drop(PdfObjects *po, fz_image *im) {
  if (!im) return;
  g_mutex_lock(&po->src->lock);
  fz_drop_image(CTX(po), im);
  g_mutex_unlock(&po->src->lock);
}

static fz_image *image_of_bytes(PdfObjects *po, const void *data, gsize n) {
  fz_context *ctx = CTX(po);
  fz_image *im = NULL;
  fz_buffer *b = NULL;
  fz_var(b); fz_var(im);
  g_mutex_lock(&po->src->lock);
  fz_try(ctx) {
    b = fz_new_buffer_from_copied_data(ctx, data, n);
    im = fz_new_image_from_buffer(ctx, b);
    if (im->w <= 0 || im->h <= 0) { fz_drop_image(ctx, im); im = NULL; }
  } fz_always(ctx) fz_drop_buffer(ctx, b);
  fz_catch(ctx) im = NULL;
  g_mutex_unlock(&po->src->lock);
  return im;
}

static gboolean holds_picture(const SlPdfObj *o) { return is_shape(o) && !is_line(o) && !o->lock && !o->shape->text; }

static gboolean picture_into(PdfObjects *po, int page, int i, fz_image *im) {
  SlPdfObj *o = obj_of(po, page, i);
  if (!holds_picture(o) || !im) { image_drop(po, im); return FALSE; }
  Geo g = geo_of(o);
  SlShape *sh = sl_shape_new(SL_SHAPE_PIC);
  sh->prst = g_strdup(o->shape->prst);
  memcpy(sh->adj, o->shape->adj, sizeof sh->adj);
  memcpy(sh->corner, o->shape->corner, sizeof sh->corner);
  sh->geom_src = g_strdup(o->shape->geom_src);
  sh->shadow = o->shape->shadow;
  SlPdfObj *now = obj_new(SL_PDF_PICTURE, sh);
  now->image = im;
  now->alpha = o->alpha;
  now->group = o->group;
  now->mask = !shaped(sh) ? 3 : !strcmp(sh->prst ? sh->prst : "", "roundRect") ? 1 : !strcmp(sh->prst ? sh->prst : "", "ellipse") ? 2 : 3;
  geo_to_shape(&g, sh);
  now->ctm = ctm_of_geo(&g);
  now->box = fz_transform_rect(fz_unit_rect, now->ctm);
  gboolean ok = change(po, page, i, now, _("Поместить картинку в фигуру"));
  after_change(po);
  return ok;
}

static int shape_for_picture(PdfObjects *po, int page, double x, double y) {
  if (x < 0) {
    SlPdfObj *o = page == po->cpage && sel_n(po) == 1 ? obj_of(po, po->cpage, po->cobj) : NULL;
    return holds_picture(o) ? po->cobj : -1;
  }
  int i = obj_at(po, page, x, y, 0);
  return holds_picture(obj_of(po, page, i)) ? i : -1;
}

typedef struct { PdfObjects *po; int page, id; } IntoAsk;

static gboolean into_now(gpointer data) {
  IntoAsk *a = data;
  PdfObjects *po = a->po;
  char *path = NULL;
  if (pick_file(pv_canvas(po->pv), &path)) {
    int i = index_of_id(po, a->page, a->id);
    fz_image *im = i >= 0 ? load_picture(po, path) : NULL;
    if (i >= 0 && !im) od_toast(pv_canvas(po->pv), _("Не удалось открыть картинку"));
    if (im) picture_into(po, a->page, i, im);
  }
  g_free(path);
  g_free(a);
  return G_SOURCE_REMOVE;
}

static void picture_into_chosen(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (!holds_picture(o)) return;
  IntoAsk *a = g_new(IntoAsk, 1);
  *a = (IntoAsk){po, po->cpage, o->id};
  g_idle_add(into_now, a);
}

static void picture_out(PdfObjects *po) {
  int page = po->cpage;
  SlPdfObj *o = obj_of(po, page, po->cobj);
  if (!o || !framed(o) || o->lock || !o->image) return;
  pdfobj_commit(po);
  Geo g = geo_of(o);
  SlShape *fs = sl_shape_new(SL_SHAPE_SP);
  if (shaped(o->shape)) {
    fs->prst = g_strdup(o->shape->prst);
    memcpy(fs->adj, o->shape->adj, sizeof fs->adj);
    memcpy(fs->corner, o->shape->corner, sizeof fs->corner);
    fs->geom_src = g_strdup(o->shape->geom_src);
  } else {
    fs->prst = g_strdup(o->mask == 2 ? "ellipse" : o->mask == 1 ? "roundRect" : "rect");
    if (o->mask == 1) fs->adj[0] = 15000;
  }
  sl_fill_solid(&fs->fill, sl_rgb(0xdfe3e8));
  geo_to_shape(&g, fs);
  fs->dirty = SL_DIRTY_XFRM | SL_DIRTY_FILL | SL_DIRTY_LINE | SL_DIRTY_GEOM;
  SlPdfObj *frame = obj_new(SL_PDF_SHAPE, fs);
  frame->box = geo_bounds(&g);
  frame->group = o->group;
  frame->id = o->id;
  g_strlcpy(frame->form, o->form, sizeof frame->form);
  g_mutex_lock(&po->src->lock);
  SlPdfObj *pic = sl_pdf_obj_copy(CTX(po), o);
  g_mutex_unlock(&po->src->lock);
  frame_set(pic, NULL);
  pic->crop = fz_make_rect(0, 0, 0, 0);
  pic->id = 0;
  pic->form[0] = 0;
  pic->group = 0;
  double k = MIN(g.w / MAX(o->image->w, 1), g.h / MAX(o->image->h, 1)), w = o->image->w * k, h = o->image->h * k;
  Geo pg = {g.x + (g.w - w) / 2, g.y + (g.h - h) / 2, w, h, g.rot, g.fh, g.fv};
  geo_to_shape(&pg, pic->shape);
  pic->ctm = ctm_of_geo(&pg);
  pic->box = fz_transform_rect(fz_unit_rect, pic->ctm);
  GPtrArray *gone = g_ptr_array_new(), *come = g_ptr_array_new();
  g_ptr_array_add(gone, o);
  g_ptr_array_add(come, frame);
  g_ptr_array_add(come, pic);
  gboolean ok = write_page(po, page, gone, come, _("Вынуть картинку из фигуры"), 0);
  int want = ok ? pic->id : 0;
  g_ptr_array_unref(gone);
  free_come(po, come);
  if (!ok) od_toast(pv_canvas(po->pv), _("Не получилось"));
  else choose_id(po, page, want);
  after_change(po);
}

static gboolean e_frame(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (now->kind != SL_PDF_PICTURE || !now->image || now->raw) return FALSE;
  gboolean was = framed(now);
  Geo g = geo_of(now);
  frame_set(now, data);
  if (was && !framed(now) && !cropped(now)) {
    double k = MIN(g.w / MAX(now->image->w, 1), g.h / MAX(now->image->h, 1)), w = now->image->w * k, h = now->image->h * k;
    g = (Geo){g.x + (g.w - w) / 2, g.y + (g.h - h) / 2, w, h, g.rot, g.fh, g.fv};
    geo_to_shape(&g, now->shape);
    now->ctm = ctm_of_geo(&g);
    now->box = fz_transform_rect(fz_unit_rect, now->ctm);
  }
  return TRUE;
}

static void frame_picked(GtkWidget *b, PdfObjects *po) {
  const char *prst = g_object_get_data(G_OBJECT(b), "sl-prst");
  edit_all(po, e_frame, (gpointer)prst, _("Рамка"));
}

static void frame_none(GtkWidget *b, PdfObjects *po) {
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  edit_all(po, e_frame, NULL, _("Рамка"));
}

static void out_clicked(GtkWidget *b, PdfObjects *po) {
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  picture_out(po);
}

static gboolean e_restore(PdfObjects *po, SlPdfObj *now, gpointer data) {
  if (now->kind != SL_PDF_PICTURE || !now->orig) return FALSE;
  image_drop(po, now->image);
  now->image = now->orig;
  now->image_num = now->orig_num;
  now->orig = NULL;
  now->orig_num = 0;
  return TRUE;
}

static void cut_preview(SlCut *c, cairo_surface_t *look, gpointer data) {
  PdfObjects *po = data;
  po->cut_look = look;
  int i = index_of_id(po, po->cut_page, po->cut_id);
  SlPdfObj *o = obj_of(po, po->cut_page, i);
  if (look && o && (!po->hide || po->hide->id != o->id)) hide_object(po, po->cut_page, o);
  pv_redraw(po->pv);
}

static void cut_finished(SlCut *c, GBytes *png, gpointer data) {
  PdfObjects *po = data;
  po->cut = NULL;
  po->cut_look = NULL;
  int page = po->cut_page, i = index_of_id(po, page, po->cut_id);
  po->cut_id = 0;
  hide_object(po, page, NULL);
  SlPdfObj *o = obj_of(po, page, i);
  fz_image *im = png && o ? image_of_bytes(po, g_bytes_get_data(png, NULL), g_bytes_get_size(png)) : NULL;
  if (im) {
    g_mutex_lock(&po->src->lock);
    SlPdfObj *now = sl_pdf_obj_copy(CTX(po), o);
    g_mutex_unlock(&po->src->lock);
    if (!now->orig) {
      now->orig = now->image;
      now->orig_num = now->image_num;
    } else image_drop(po, now->image);
    now->image = im;
    now->image_num = 0;
    change(po, page, i, now, _("Убрать фон"));
    after_change(po);
  }
  bar_place(po);
  pv_redraw(po->pv);
}

static void cut_begin(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (po->cut || !o || o->kind != SL_PDF_PICTURE || o->raw || !o->image || o->lock) return;
  pdfobj_commit(po);
  fz_image *src = o->orig ? o->orig : o->image;
  double k = MIN(1.0, (double)SL_CUTOUT_MAX / MAX(src->w, src->h));
  int w = MAX(2, (int)(src->w * k)), h = MAX(2, (int)(src->h * k));
  g_mutex_lock(&po->src->lock);
  cairo_surface_t *s = image_surface(CTX(po), src, w, h);
  g_mutex_unlock(&po->src->lock);
  if (!s) return;
  w = cairo_image_surface_get_width(s);
  h = cairo_image_surface_get_height(s);
  int ss = cairo_image_surface_get_stride(s);
  const guint8 *d = cairo_image_surface_get_data(s);
  guint8 *rgba = g_new(guint8, (gsize)w * h * 4);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      guint32 px;
      memcpy(&px, d + (gsize)y * ss + (gsize)x * 4, 4);
      unsigned a = px >> 24, r = px >> 16 & 255, g = px >> 8 & 255, b = px & 255;
      guint8 *q = rgba + ((gsize)y * w + x) * 4;
      q[0] = a ? MIN(255, r * 255 / a) : 0;
      q[1] = a ? MIN(255, g * 255 / a) : 0;
      q[2] = a ? MIN(255, b * 255 / a) : 0;
      q[3] = a;
    }
  cairo_surface_destroy(s);
  po->cut_page = po->cpage;
  po->cut_id = o->id;
  po->cut_look = NULL;
  static const SlCutHooks hooks = {cut_preview, cut_finished};
  GtkWidget *at = po->bar_cut && gtk_widget_get_mapped(po->bar_cut) ? po->bar_cut : pv_canvas(po->pv);
  po->cut = sl_cut_open(at, NULL, rgba, w, h, w * 4, &hooks, po);
}

static void cut_press(PdfObjects *po, GdkEventButton *ev) {
  int i = index_of_id(po, po->cut_page, po->cut_id);
  SlPdfObj *o = obj_of(po, po->cut_page, i);
  if (!o || ev->button != 1 || ev->type != GDK_BUTTON_PRESS) return;
  double px, py, lx, ly;
  to_page(po, po->cut_page, ev->x, ev->y, &px, &py);
  Geo g = geo_of(o), all = picture_geo(o, &g);
  geo_local(&g, px, py, &lx, &ly);
  if (fabs(lx) > g.w / 2 || fabs(ly) > g.h / 2) return;
  geo_local(&all, px, py, &lx, &ly);
  double fx = lx / MAX(all.w, 1e-6) + .5, fy = ly / MAX(all.h, 1e-6) + .5;
  if (all.fh) fx = 1 - fx;
  if (all.fv) fy = 1 - fy;
  sl_cut_click(po->cut, fx, fy);
}

static void cut_clicked(GtkWidget *b, PdfObjects *po) { cut_begin(po); }
static void restore_clicked(GtkWidget *b, PdfObjects *po) { edit_all(po, e_restore, NULL, _("Восстановить фон")); }

typedef struct {
  fz_device super;
  fz_rect page;
  gboolean any, coat;
  float rgb[3];
} Base;

static gboolean covers(fz_rect r, fz_rect page) { return r.x0 <= page.x0 + 1.5 && r.y0 <= page.y0 + 1.5 && r.x1 >= page.x1 - 1.5 && r.y1 >= page.y1 - 1.5; }

static void b_fill_path(fz_context *ctx, fz_device *dev, const fz_path *p, int eo, fz_matrix m, fz_colorspace *cs, const float *c, float a, fz_color_params cp) {
  Base *b = (Base *)dev;
  if (!b->any && a > 0.999 && cs && covers(fz_bound_path(ctx, p, NULL, m), b->page)) {
    b->coat = TRUE;
    fz_convert_color(ctx, cs, c, fz_device_rgb(ctx), b->rgb, NULL, cp);
  }
  b->any = TRUE;
}
static void b_stroke_path(fz_context *ctx, fz_device *dev, const fz_path *p, const fz_stroke_state *st, fz_matrix m, fz_colorspace *cs, const float *c,
                          float a, fz_color_params cp) { ((Base *)dev)->any = TRUE; }
static void b_fill_text(fz_context *ctx, fz_device *dev, const fz_text *t, fz_matrix m, fz_colorspace *cs, const float *c, float a, fz_color_params cp) {
  ((Base *)dev)->any = TRUE;
}
static void b_fill_image(fz_context *ctx, fz_device *dev, fz_image *i, fz_matrix m, float a, fz_color_params cp) { ((Base *)dev)->any = TRUE; }
static void b_fill_shade(fz_context *ctx, fz_device *dev, fz_shade *i, fz_matrix m, float a, fz_color_params cp) { ((Base *)dev)->any = TRUE; }
static void b_begin_mask(fz_context *ctx, fz_device *dev, fz_rect r, int lum, fz_colorspace *cs, const float *bc, fz_color_params cp) { ((Base *)dev)->any = TRUE; }

typedef struct { fz_matrix pctm; fz_rect page; gboolean started; } Coat;

static int coat_path(fz_context *ctx, void *opaque, fz_rect bbox, fz_cull_type type) {
  Coat *c = opaque;
  if (type == FZ_CULL_PATH_FILL && !c->started && covers(fz_transform_rect(bbox, c->pctm), c->page)) return 1;
  if (type == FZ_CULL_PATH_FILL || type == FZ_CULL_PATH_STROKE || type == FZ_CULL_PATH_FILL_STROKE) c->started = TRUE;
  return 0;
}
static int coat_text(fz_context *ctx, void *opaque, int *ucs, int n, fz_matrix trm, fz_matrix ctm, fz_rect bbox, int tr, float ca, float CA) {
  ((Coat *)opaque)->started = TRUE;
  return 0;
}
static fz_image *coat_image(fz_context *ctx, void *opaque, fz_matrix ctm, const char *name, fz_image *image, fz_rect scissor) {
  ((Coat *)opaque)->started = TRUE;
  return fz_keep_image(ctx, image);
}

static pdf_obj *our_forms(fz_context *ctx, pdf_document *doc, pdf_page *pp) {
  pdf_obj *xd = pdf_dict_getp(ctx, pp->obj, "Resources/XObject"), *ours = pdf_new_dict(ctx, doc, 8);
  for (int i = 0; pdf_is_dict(ctx, xd) && i < pdf_dict_len(ctx, xd); i++) {
    const char *name = pdf_to_name(ctx, pdf_dict_get_key(ctx, xd, i));
    if (g_str_has_prefix(name, "Dx") || !strcmp(name, "DocsBg")) pdf_dict_puts(ctx, ours, name, pdf_dict_get_val(ctx, xd, i));
  }
  return ours;
}

static void drop_coat(fz_context *ctx, pdf_document *doc, pdf_page *pp) {
  Coat coat = {.page = pdf_bound_page(ctx, pp, FZ_CROP_BOX)};
  fz_rect mb;
  pdf_page_transform(ctx, pp, &mb, &coat.pctm);
  Base *b = fz_new_derived_device(ctx, Base);
  b->page = coat.page;
  b->super.fill_path = b_fill_path;
  b->super.stroke_path = b_stroke_path;
  b->super.fill_text = b_fill_text;
  b->super.fill_image = b_fill_image;
  b->super.fill_shade = b_fill_shade;
  b->super.begin_mask = b_begin_mask;
  gboolean found = FALSE;
  float rgb[3] = {1, 1, 1};
  fz_var(found);
  fz_try(ctx) {
    pdf_run_page_contents(ctx, pp, &b->super, fz_identity, NULL);
    fz_close_device(ctx, &b->super);
    found = b->coat;
    memcpy(rgb, b->rgb, sizeof rgb);
  } fz_always(ctx) fz_drop_device(ctx, &b->super);
  fz_catch(ctx) return;
  if (!found) return;
  pdf_obj *was = pdf_new_array(ctx, doc, 3);
  for (int i = 0; i < 3; i++) pdf_array_push_real(ctx, was, rgb[i]);
  pdf_dict_puts_drop(ctx, pp->obj, "DocsCoat", was);
  pdf_obj *layer = layer_of(ctx, pp), *ours = our_forms(ctx, doc, pp);
  GString *ops = g_string_new("");
  if (layer) {
    GPtrArray *names = layer_names(ctx, layer);
    for (guint i = 0; i < names->len; i++) g_string_append_printf(ops, "q /%s Do Q\n", (char *)names->pdata[i]);
    g_ptr_array_unref(names);
  }
  fz_try(ctx) {
    pdf_dict_put_drop(ctx, pp->obj, PDF_NAME(Contents), own_contents(ctx, doc, pp));
    pdf_sanitize_filter_options so = {.opaque = &coat, .text_filter = coat_text, .image_filter = coat_image, .culler = coat_path};
    pdf_filter_factory ff[2] = {{pdf_new_sanitize_filter, &so}, {NULL, NULL}};
    pdf_filter_options fo = {.recurse = 1, .instance_forms = 1, .filters = ff};
    pdf_filter_page_contents(ctx, doc, pp, &fo);
    if (layer) {
      pdf_obj *res = pdf_dict_get(ctx, pp->obj, PDF_NAME(Resources));
      if (!res) res = pdf_dict_put_dict(ctx, pp->obj, PDF_NAME(Resources), 2);
      pdf_obj *xd = pdf_dict_get(ctx, res, PDF_NAME(XObject));
      if (!xd) xd = pdf_dict_put_dict(ctx, res, PDF_NAME(XObject), 4);
      for (int i = 0; i < pdf_dict_len(ctx, ours); i++) pdf_dict_put(ctx, xd, pdf_dict_get_key(ctx, ours, i), pdf_dict_get_val(ctx, ours, i));
      set_layer(ctx, doc, pp, ops->str);
    }
  } fz_always(ctx) {
    pdf_drop_obj(ctx, ours);
    g_string_free(ops, TRUE);
  } fz_catch(ctx) fz_rethrow(ctx);
}

static void put_background(fz_context *ctx, pdf_document *doc, int page, const GdkRGBA *c, pdf_obj *img, int iw, int ih) {
  pdf_page *pp = pdf_load_page(ctx, doc, page);
  pdf_obj *xo = NULL, *res2 = NULL, *stm = NULL;
  fz_buffer *buf = NULL;
  fz_var(xo); fz_var(res2); fz_var(buf); fz_var(stm);
  fz_try(ctx) {
    if ((c || img) && !back_of(ctx, pp)) drop_coat(ctx, doc, pp);
    pdf_obj *was = pdf_dict_gets(ctx, pp->obj, "DocsCoat");
    GdkRGBA coat = {1, 1, 1, 1};
    if (!c && !img && pdf_is_array(ctx, was) && back_of(ctx, pp)) {
      coat.red = CLAMP(pdf_array_get_real(ctx, was, 0), 0, 1);
      coat.green = CLAMP(pdf_array_get_real(ctx, was, 1), 0, 1);
      coat.blue = CLAMP(pdf_array_get_real(ctx, was, 2), 0, 1);
      c = &coat;
    }
    pdf_obj *res = pdf_dict_get(ctx, pp->obj, PDF_NAME(Resources));
    if (!res) {
      pdf_obj *up = pdf_dict_get_inheritable(ctx, pp->obj, PDF_NAME(Resources));
      res = up ? pdf_copy_dict(ctx, up) : pdf_new_dict(ctx, doc, 2);
      pdf_dict_put_drop(ctx, pp->obj, PDF_NAME(Resources), res);
    }
    pdf_obj *xd = pdf_dict_get(ctx, res, PDF_NAME(XObject));
    if (!xd) xd = pdf_dict_put_dict(ctx, res, PDF_NAME(XObject), 2);
    pdf_obj *back = back_of(ctx, pp);
    if (!c && !img) {
      pdf_dict_dels(ctx, xd, "DocsBg");
      pdf_obj *cs = pdf_dict_get(ctx, pp->obj, PDF_NAME(Contents));
      for (int i = pdf_is_array(ctx, cs) ? pdf_array_len(ctx, cs) : 0; i-- > 0;)
        if (pdf_array_get(ctx, cs, i) == back || flagged(ctx, pdf_array_get(ctx, cs, i), "DocsBack")) pdf_array_delete(ctx, cs, i);
    } else {
      fz_rect mb, b = pdf_bound_page(ctx, pp, FZ_CROP_BOX);
      fz_matrix pctm;
      pdf_page_transform(ctx, pp, &mb, &pctm);
      fz_matrix to_pdf = fz_concat(fz_translate(b.x0, b.y0), fz_invert_matrix(pctm));
      double W = b.x1 - b.x0, H = b.y1 - b.y0;
      GString *s = g_string_new("q ");
      res2 = pdf_new_dict(ctx, doc, 1);
      if (img) {
        double k = MAX(W / MAX(iw, 1), H / MAX(ih, 1)), w = iw * k, h = ih * k;
        fz_matrix m = fz_concat(fz_concat(fz_make_matrix(1, 0, 0, -1, 0, 1), fz_make_matrix(w, 0, 0, h, (W - w) / 2, (H - h) / 2)), to_pdf);
        fz_rect clip = fz_transform_rect(fz_make_rect(0, 0, W, H), to_pdf);
        g_string_append_printf(s, "%.3f %.3f %.3f %.3f re W n ", clip.x0, clip.y0, clip.x1 - clip.x0, clip.y1 - clip.y0);
        put_matrix(s, m);
        g_string_append(s, "cm /I0 Do ");
        pdf_dict_puts(ctx, pdf_dict_put_dict(ctx, res2, PDF_NAME(XObject), 1), "I0", img);
      } else g_string_append_printf(s, "%.4f %.4f %.4f rg %.3f %.3f %.3f %.3f re f ", c->red, c->green, c->blue, mb.x0, mb.y0, mb.x1 - mb.x0, mb.y1 - mb.y0);
      g_string_append(s, "Q\n");
      buf = fz_new_buffer_from_copied_data(ctx, (unsigned char *)s->str, s->len);
      g_string_free(s, TRUE);
      xo = pdf_new_xobject(ctx, doc, mb, fz_identity, res2, buf);
      pdf_dict_puts(ctx, xo, "DocsBack", PDF_TRUE);
      pdf_dict_puts(ctx, xd, "DocsBg", xo);
      if (!back) {
        stm = flagged_stream(ctx, doc, "q /DocsBg Do Q\n", "DocsBack");
        put_back(ctx, doc, pp, stm);
      }
    }
  } fz_always(ctx) {
    pdf_drop_obj(ctx, xo);
    pdf_drop_obj(ctx, res2);
    pdf_drop_obj(ctx, stm);
    fz_drop_buffer(ctx, buf);
    fz_drop_page(ctx, (fz_page *)pp);
  } fz_catch(ctx) fz_rethrow(ctx);
}

gboolean pdfobj_set_background(PdfObjects *po, int page, const GdkRGBA *c, const char *path) {
  if (!po || page >= po->src->n || !po->mu->pdf) return FALSE;
  pdfobj_commit(po);
  fz_image *im = path ? load_picture(po, path) : NULL;
  if (path && !im) { od_toast(pv_canvas(po->pv), _("Не удалось открыть картинку")); return FALSE; }
  fz_context *ctx = CTX(po);
  pdf_document *doc = po->mu->pdf;
  pdf_obj *img = NULL;
  gboolean ok = FALSE;
  fz_var(img); fz_var(ok);
  g_mutex_lock(&po->src->lock);
  fz_try(ctx) {
    pdf_begin_operation(ctx, doc, _("Фон страницы"));
    if (im) img = pdf_add_image(ctx, doc, im);
    for (int p = page < 0 ? 0 : page; p < (page < 0 ? po->src->n : page + 1); p++) put_background(ctx, doc, p, c, img, im ? im->w : 0, im ? im->h : 0);
    pdf_end_operation(ctx, doc);
    ok = TRUE;
  } fz_always(ctx) {
    pdf_drop_obj(ctx, img);
    fz_drop_image(ctx, im);
  } fz_catch(ctx) {
    if (!ok) pdf_abandon_operation(ctx, doc);
  }
  if (ok) {
    po->mu->cut = TRUE;
    for (int p = page < 0 ? 0 : page; p < (page < 0 ? po->src->n : page + 1); p++) mu_invalidate(po->src, p);
  }
  g_mutex_unlock(&po->src->lock);
  if (ok) doc_changed(po, page < 0 ? 0 : page);
  else od_toast(pv_canvas(po->pv), _("Не получилось"));
  return ok;
}

GBytes *sl_pdf_design_new(double w, double h, GPtrArray *objs) {
  GBytes *blank = pdfnew_blank(w, h, 1);
  if (!blank || !objs) return blank;
  char *path = NULL;
  int fd = g_file_open_tmp("docs-design-XXXXXX.pdf", &path, NULL);
  if (fd < 0) { g_bytes_unref(blank); return NULL; }
  gboolean wrote = g_file_set_contents(path, g_bytes_get_data(blank, NULL), g_bytes_get_size(blank), NULL);
  close(fd);
  g_bytes_unref(blank);
  PSrc *src = wrote ? psrc_mupdf_open(path, NULL, NULL) : NULL;
  GBytes *r = NULL;
  if (src) {
    PdfObjects *po = g_new0(PdfObjects, 1);
    po->src = src;
    po->mu = mu_impl(src);
    po->pres = sl_pres_new(SL_FORMAT_PPTX, 720, 540);
    po->slide = sl_slide_new();
    po->models = g_hash_table_new(g_str_hash, g_str_equal);
    g_queue_init(&po->lru);
    po->at = g_hash_table_new(g_direct_hash, g_direct_equal);
    po->sel = g_array_new(FALSE, FALSE, sizeof(int));
    po->hpage = po->hobj = po->cpage = po->cobj = po->tpage = po->tobj = po->read_page = po->hide_page = po->at_page = -1;
    GPtrArray *gone = g_ptr_array_new();
    GPtrArray *come = g_ptr_array_new();
    for (guint i = 0; i < objs->len; i++) {
      SlPdfObj *o = objs->pdata[i];
      if (o->kind == SL_PDF_TEXT && o->shape && o->shape->text && o->shape->h <= 0) o->shape->h = sl_text_height(po->pres, o->shape->text, o->shape->w);
      g_ptr_array_add(come, sl_pdf_obj_copy(CTX(po), o));
    }
    if (write_page(po, 0, gone, come, "", 0)) {
      fz_context *ctx = CTX(po);
      fz_buffer *buf = NULL;
      fz_output *out = NULL;
      fz_var(buf); fz_var(out); fz_var(r);
      g_mutex_lock(&src->lock);
      fz_try(ctx) {
        buf = fz_new_buffer(ctx, 8192);
        out = fz_new_output_with_buffer(ctx, buf);
        pdf_write_options opts = pdf_default_write_options;
        opts.do_compress = 1;
        opts.do_compress_fonts = 1;
        opts.do_garbage = 1;
        pdf_write_document(ctx, po->mu->pdf, out, &opts);
        fz_close_output(ctx, out);
        unsigned char *d;
        size_t n = fz_buffer_storage(ctx, buf, &d);
        r = g_bytes_new(d, n);
      } fz_always(ctx) {
        fz_drop_output(ctx, out);
        fz_drop_buffer(ctx, buf);
      } fz_catch(ctx) r = NULL;
      g_mutex_unlock(&src->lock);
    }
    free_come(po, come);
    g_ptr_array_unref(gone);
    pdfobj_free(po);
    src->free(src);
  }
  g_unlink(path);
  g_free(path);
  return r;
}

gboolean pdfobj_typing(PdfObjects *po) { return po && po->tv; }
gboolean pdfobj_busy(PdfObjects *po) { return po && po->drag != D_NONE; }

typedef struct {
  PdfObjects *po;
  GtkWidget *pop, *st[5];
} Place;

static Geo place_geo(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (o && sel_n(po) == 1) return o->kind == SL_PDF_TEXT ? geo_of_shape(o->shape) : geo_of(o);
  fz_rect u = chosen_bounds(po);
  return (Geo){u.x0, u.y0, u.x1 - u.x0, u.y1 - u.y0, 0, FALSE, FALSE};
}

static void place_show(Place *p) {
  if (!obj_of(p->po, p->po->cpage, p->po->cobj)) { gtk_popover_popdown(GTK_POPOVER(p->pop)); return; }
  Geo g = place_geo(p->po);
  const double v[] = {g.x * MM, g.y * MM, g.w * MM, g.h * MM, g.rot};
  for (int i = 0; i < 5; i++) if (p->st[i]) od_stepper_set_value(p->st[i], round(v[i] * 10) / 10);
}

static gboolean place_again(gpointer data) {
  GtkWidget *pop = data;
  Place *p = g_object_get_data(G_OBJECT(pop), "pe-place");
  if (p && gtk_widget_get_visible(pop)) place_show(p);
  g_object_unref(pop);
  return G_SOURCE_REMOVE;
}

static void place_set(GtkWidget *st, double v, Place *p) {
  PdfObjects *po = p->po;
  int i = 0, page = po->cpage;
  while (i < 5 && p->st[i] != st) i++;
  SlPdfObj *o = obj_of(po, page, po->cobj);
  if (i == 5 || !o || o->lock || po->tv || po->drag) return;
  Geo g = place_geo(po);
  double was[] = {g.x * MM, g.y * MM, g.w * MM, g.h * MM, g.rot};
  if (fabs(round(was[i] * 10) / 10 - v) < .05) return;
  gboolean one = sel_n(po) == 1;
  if (i < 2) move_chosen(po, 1, i ? 0 : v / MM - g.x, i ? v / MM - g.y : 0, _("Переместить"));
  else if (i == 4) {
    if (one && free_form(o)) {
      SlPdfObj *now = cell_copy(po, o);
      g.rot = v;
      put_geo(po, now, &g);
      change(po, page, po->cobj, now, _("Повернуть"));
    } else turn_chosen(po, v);
  } else {
    double to = MAX(v / MM, 1), k = to / MAX(i == 2 ? g.w : g.h, .01);
    if (one && !in_table(po, page, o) && (o->kind != SL_PDF_TEXT || i == 2)) {
      SlPdfObj *now = cell_copy(po, o);
      if (o->kind == SL_PDF_TEXT) {
        now->shape->w = MAX(to, 8);
        now->shape->h = sl_text_height(po->pres, now->shape->text, now->shape->w);
        now->shape->dirty |= SL_DIRTY_XFRM | SL_DIRTY_TEXT;
      } else {
        double x, y, a, b;
        geo_point(&g, -g.w / 2, -g.h / 2, &x, &y);
        if (i == 2) g.w = to; else g.h = to;
        if (o->kind == SL_PDF_PICTURE) { if (i == 2) g.h *= k; else g.w *= k; }
        geo_point(&g, -g.w / 2, -g.h / 2, &a, &b);
        g.x += x - a;
        g.y += y - b;
        put_geo(po, now, &g);
        if (text_shape_only(now)) text_shape_fit(po, now);
      }
      change(po, page, po->cobj, now, _("Размер"));
    } else { k = CLAMP(k, .02, 50); move_chosen(po, k, g.x * (1 - k), g.y * (1 - k), _("Размер")); }
  }
  if (po->cpage >= 0) pv_page_now(po->pv, po->cpage);
  after_change(po);
  place_show(p);
  g_idle_add(place_again, g_object_ref(p->pop));
}

static gboolean entry_left(GtkWidget *e, GdkEventFocus *ev, gpointer data) { gtk_widget_activate(e); return FALSE; }

static void stepper_tune(GtkWidget *st, int chars) {
  GList *l = gtk_container_get_children(GTK_CONTAINER(st));
  for (GList *i = l; i; i = i->next)
    if (GTK_IS_ENTRY(i->data)) {
      gtk_entry_set_width_chars(GTK_ENTRY(i->data), chars);
      gtk_entry_set_max_width_chars(GTK_ENTRY(i->data), chars);
      g_signal_connect(i->data, "focus-out-event", G_CALLBACK(entry_left), NULL);
    }
  g_list_free(l);
}

static void point_at(PdfObjects *po, GtkWidget *pop, double x0, double y0, double x1, double y1) {
  GtkAdjustment *ha = gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(pv_canvas(po->pv))), *va = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(pv_canvas(po->pv)));
  double w = gtk_adjustment_get_page_size(ha), h = gtk_adjustment_get_page_size(va), ox = gtk_adjustment_get_value(ha), oy = gtk_adjustment_get_value(va);
  x0 = CLAMP(x0 - ox, 0, w - 1); x1 = CLAMP(x1 - ox, x0 + 1, w); y0 = CLAMP(y0 - oy, 0, h - 1); y1 = CLAMP(y1 - oy, y0 + 1, h);
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &(GdkRectangle){(int)x0, (int)y0, (int)(x1 - x0), (int)(y1 - y0)});
}

static void place_open(PdfObjects *po) {
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  if (!o || o->lock) return;
  static const char *const names[] = {"X", "Y", N_("Ширина"), N_("Высота"), N_("Угол")};
  gboolean line = sel_n(po) == 1 && is_line(o), turns = !line && can_turn(po);
  Place *p = g_new0(Place, 1);
  p->po = po;
  p->pop = od_popover_new(pv_canvas(po->pv));
  g_object_set_data_full(G_OBJECT(p->pop), "pe-place", p, g_free);
  double x0, y0, x1, y1;
  box_canvas(po, po->cpage, chosen_bounds(po), &x0, &y0, &x1, &y1);
  point_at(po, p->pop, x0, y0, x1, y1 + (turns ? od_ui(40) : 0));
  gtk_popover_set_position(GTK_POPOVER(p->pop), GTK_POS_RIGHT);
  GtkWidget *grid = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
  gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
  gtk_container_set_border_width(GTK_CONTAINER(grid), 8);
  for (int i = 0, row = 0; i < 5; i++) {
    if (i == 4 && !turns) continue;
    if (i == 3 && sel_n(po) == 1 && is_text(o)) continue;
    GtkWidget *l = gtk_label_new(_(names[i])), *unit = gtk_label_new(i == 4 ? "°" : _("мм"));
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_xalign(GTK_LABEL(unit), 0);
    gtk_style_context_add_class(gtk_widget_get_style_context(unit), "od-ins-cap");
    p->st[i] = od_stepper_new(0, i < 2 ? -5000 : i == 4 ? -360 : .5, i == 4 ? 360 : 5000, (OdStepperCb)place_set, p);
    stepper_tune(p->st[i], 6);
    gtk_grid_attach(GTK_GRID(grid), l, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), p->st[i], 1, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), unit, 2, row++, 1, 1);
  }
  gtk_box_pack_start(GTK_BOX(od_popover_box(p->pop)), grid, FALSE, FALSE, 0);
  gtk_widget_show_all(od_popover_box(p->pop));
  place_show(p);
  od_popover_once(p->pop);
  gtk_popover_popup(GTK_POPOVER(p->pop));
}

enum { M_TYPE, M_CUT, M_COPY, M_PASTE, M_DUP, M_STYLE_COPY, M_STYLE, M_CROP, M_REPLACE, M_FRONT, M_BACK, M_GROUP, M_LOCK, M_PLACE, M_DEL, M_ALL, M_TEXT, M_PICTURE,
       M_BG, M_BG_BACK, M_INTO, M_OUT };

static void menu_do(GtkWidget *b, PdfObjects *po) {
  GtkWidget *pop = gtk_widget_get_ancestor(b, GTK_TYPE_POPOVER);
  if (pop) gtk_popover_popdown(GTK_POPOVER(pop));
  int at = po->at_page, v = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "pe-v"));
  SlPdfObj *o = obj_of(po, po->cpage, po->cobj);
  switch (v) {
  case M_TYPE: if (o) { choose(po, po->cpage, po->cobj, FALSE); text_open(po, po->cpage, po->cobj, -1, -1); } break;
  case M_CUT: copy_chosen(po); po->clip_n = 0; delete_chosen(po); break;
  case M_COPY: copy_chosen(po); break;
  case M_PASTE: paste(po); break;
  case M_DUP: duplicate_chosen(po); break;
  case M_STYLE_COPY: style_copy(po); break;
  case M_STYLE: edit_all(po, e_style, NULL, _("Вставить стиль")); break;
  case M_CROP: crop_begin(po); break;
  case M_REPLACE: replace_picture(NULL, po); break;
  case M_BG: cut_begin(po); break;
  case M_BG_BACK: edit_all(po, e_restore, NULL, _("Восстановить фон")); break;
  case M_INTO: picture_into_chosen(po); break;
  case M_OUT: picture_out(po); break;
  case M_FRONT: reorder(po, 1); break;
  case M_BACK: reorder(po, -1); break;
  case M_GROUP: group_chosen(po, !all_one_group(po)); break;
  case M_LOCK: lock_chosen(po); break;
  case M_PLACE: place_open(po); break;
  case M_DEL: delete_chosen(po); break;
  case M_ALL: select_all(po); break;
  case M_TEXT: if (at >= 0) pdfobj_insert(po, at, "body"); break;
  case M_PICTURE: if (at >= 0) pdfobj_insert(po, at, "picture"); break;
  default: break;
  }
}

static void menu_add(GtkWidget *pop, PdfObjects *po, const char *icon, const char *label, const char *accel, int v) {
  GtkWidget *row = od_menu_row_new(icon, label, accel);
  g_object_set_data(G_OBJECT(row), "pe-v", GINT_TO_POINTER(v));
  g_signal_connect(row, "clicked", G_CALLBACK(menu_do), po);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), row, FALSE, FALSE, 0);
}

static gboolean can_paste(PdfObjects *po) {
  GtkClipboard *cb = gtk_widget_get_clipboard(pv_canvas(po->pv), GDK_SELECTION_CLIPBOARD);
  return (po->clip && po->clip_data) || (clip_now && clip_now->parts->len) || gtk_clipboard_wait_is_text_available(cb) || gtk_clipboard_wait_is_image_available(cb);
}

void pdfobj_page_rows(PdfObjects *po, GtkWidget *pop) {
  if (!po) return;
  if (can_paste(po)) menu_add(pop, po, "clipboard", _("Вставить сюда"), "Ctrl+V", M_PASTE);
  Model *m = po->at_page >= 0 ? model_of(po, po->at_page, TRUE) : NULL;
  if (m && m->objs->len) menu_add(pop, po, "cursor-text", _("Выделить всё"), "Ctrl+A", M_ALL);
  if (od_popover_box(pop) && (can_paste(po) || (m && m->objs->len))) od_popover_add_separator(pop);
  menu_add(pop, po, "typography", _("Добавить текст"), NULL, M_TEXT);
  menu_add(pop, po, "photo", _("Добавить картинку…"), NULL, M_PICTURE);
}

gboolean pdfobj_menu(PdfObjects *po, GdkEventButton *ev) {
  if (!po || po->drag || po->pick) return TRUE;
  pdfobj_commit(po);
  double px, py;
  int page = pv_page_at(po->pv, ev->x, ev->y, &px, &py);
  po->at_page = page;
  po->at_x = px;
  po->at_y = py;
  if (page < 0) return FALSE;
  model_of(po, page, TRUE);
  int i = obj_at(po, page, px, py, 1);
  if (i < 0) {
    po->cpage = po->cobj = -1;
    sel_sync(po);
    after_change(po);
    return FALSE;
  }
  if (page != po->cpage || !sel_has(po, i)) choose(po, page, i, TRUE);
  po->cobj = i;
  after_change(po);
  SlPdfObj *o = obj_of(po, page, i);
  int n = sel_n(po);
  gboolean whole = all_one_group(po), table = (n == 1 || whole) && in_table(po, page, o), free = !o->lock;
  GtkWidget *pop = od_popover_new(pv_canvas(po->pv));
  point_at(po, pop, ev->x, ev->y, ev->x + 1, ev->y + 1);
  if (free && (n == 1 || table) && (o->kind == SL_PDF_TEXT || (o->kind == SL_PDF_SHAPE && !is_line(o) && !is_icon(o))))
    menu_add(pop, po, "cursor-text", o->shape && o->shape->text && !text_empty(o->shape->text) ? _("Изменить текст") : _("Написать текст"), "Enter", M_TYPE);
  if (free && n == 1 && o->kind == SL_PDF_PICTURE) {
    if (o->image && !o->raw) menu_add(pop, po, "crop", _("Обрезать"), NULL, M_CROP);
    menu_add(pop, po, "replace", _("Заменить картинку"), NULL, M_REPLACE);
    if (o->image && !o->raw) menu_add(pop, po, "wand", _("Убрать фон"), NULL, M_BG);
    if (o->orig && !o->raw) menu_add(pop, po, "arrow-back-up", _("Восстановить фон"), NULL, M_BG_BACK);
    if (framed(o)) menu_add(pop, po, "photo", _("Вынуть картинку из фигуры"), NULL, M_OUT);
  }
  if (free && n == 1 && holds_picture(o)) menu_add(pop, po, "photo-plus", _("Поместить картинку в фигуру"), NULL, M_INTO);
  if (free) menu_add(pop, po, "cut", _("Вырезать"), "Ctrl+X", M_CUT);
  menu_add(pop, po, "copy", _("Копировать"), "Ctrl+C", M_COPY);
  if (can_paste(po)) menu_add(pop, po, "clipboard", _("Вставить"), "Ctrl+V", M_PASTE);
  menu_add(pop, po, "copy-plus", _("Дублировать"), "Ctrl+D", M_DUP);
  od_popover_add_separator(pop);
  if (free && table) table_rows(pop, po, TRUE);
  else {
    if (n == 1) menu_add(pop, po, "brush", _("Копировать стиль"), "Ctrl+Alt+C", M_STYLE_COPY);
    if (free && style_now.sh) menu_add(pop, po, "paint", _("Вставить стиль"), "Ctrl+Alt+V", M_STYLE);
    if (free) {
      menu_add(pop, po, "stack-front", _("На передний план"), "Ctrl+Shift+]", M_FRONT);
      menu_add(pop, po, "stack-back", _("На задний план"), "Ctrl+Shift+[", M_BACK);
      if (n > 1 || o->group) menu_add(pop, po, "box-multiple", whole || n == 1 ? _("Разгруппировать") : _("Сгруппировать"), whole || n == 1 ? "Ctrl+Shift+G" : "Ctrl+G", M_GROUP);
    }
  }
  if (free && table) od_popover_add_separator(pop);
  if (free) menu_add(pop, po, "ruler-2", _("Размер и положение…"), NULL, M_PLACE);
  menu_add(pop, po, free ? "lock" : "lock-open", free ? _("Заблокировать") : _("Разблокировать"), "Ctrl+Shift+L", M_LOCK);
  if (free) {
    od_popover_add_separator(pop);
    menu_add(pop, po, "trash", table ? _("Удалить таблицу") : _("Удалить"), "Delete", M_DEL);
  }
  gtk_widget_show_all(od_popover_box(pop));
  od_popover_once(pop);
  gtk_popover_popup(GTK_POPOVER(pop));
  return TRUE;
}

void pdfobj_moved(PdfObjects *po) {
  if (!po) return;
  tv_place(po);
  bar_place(po);
}

void pdfobj_commit(PdfObjects *po) {
  if (!po) return;
  if (po->pick) pick_end(po, FALSE);
  if (po->cropping) { po->drag = D_NONE; crop_end(po, TRUE); }
  if (po->tv) tv_close(po, TRUE);
  if (po->drag) {
    po->drag = D_NONE;
    g_clear_pointer(&po->look, cairo_surface_destroy);
    g_clear_pointer(&po->mlooks, g_ptr_array_unref);
    hide_object(po, -1, NULL);
  }
}

void pdfobj_drop(PdfObjects *po) {
  if (!po) return;
  pdfobj_commit(po);
  if (po->reading) { g_source_remove(po->reading); po->reading = 0; }
  gboolean had = po->hobj >= 0 || po->cobj >= 0;
  po->hpage = po->hobj = po->cpage = po->cobj = -1;
  bar_place(po);
  if (had) pv_redraw(po->pv);
}

static void doc_changed(PdfObjects *po, int page) {
  if (!po->pv) return;
  OdDoc *d = pv_doc(po->pv);
  pdfedit_changed(pv_edit(po->pv), page, FALSE);
  (void)d;
}

void pdfobj_doc_changed(PdfObjects *po) {
  if (!po) return;
  if (po->cut) sl_cut_finish(po->cut, FALSE);
  g_hash_table_remove_all(po->at);
  if (po->cropping) { po->cropping = FALSE; g_clear_pointer(&po->crop_look, cairo_surface_destroy); }
  po->hpage = po->hobj = -1;
  po->cpage = po->cobj = -1;
  if (po->bar) gtk_widget_hide(po->bar);
}

gboolean pdfobj_edited(PdfObjects *po) { return po && po->mu->cut; }

PdfObjects *pdfobj_new(PageView *pv) {
  PSrc *src = pv_src(pv);
  if (!psrc_is_pdf(src)) return NULL;
  PdfObjects *po = g_new0(PdfObjects, 1);
  po->pv = pv;
  po->src = src;
  po->mu = mu_impl(src);
  po->pres = sl_pres_new(SL_FORMAT_PPTX, 720, 540);
  po->slide = sl_slide_new();
  po->models = g_hash_table_new(g_str_hash, g_str_equal);
  g_queue_init(&po->lru);
  po->at = g_hash_table_new(g_direct_hash, g_direct_equal);
  po->sel = g_array_new(FALSE, FALSE, sizeof(int));
  po->hpage = po->hobj = po->cpage = po->cobj = po->tpage = po->tobj = po->read_page = po->hide_page = po->at_page = -1;
  g_mutex_lock(&src->lock);
  po->mu->hide = hide_device;
  po->mu->hide_data = po;
  g_mutex_unlock(&src->lock);
  return po;
}

void pdfobj_free(PdfObjects *po) {
  if (!po) return;
  if (po->cut) sl_cut_finish(po->cut, FALSE);
  if (po->reading) g_source_remove(po->reading);
  if (po->tv_idle) g_source_remove(po->tv_idle);
  if (po->caret_idle) g_source_remove(po->caret_idle);
  if (po->bar_idle) g_source_remove(po->bar_idle);
  po->tv = NULL;
  g_clear_pointer(&po->crop_look, cairo_surface_destroy);
  g_clear_pointer(&po->look, cairo_surface_destroy);
  g_clear_pointer(&po->mlooks, g_ptr_array_unref);
  g_mutex_lock(&po->src->lock);
  po->mu->hide = NULL;
  po->mu->hide_data = NULL;
  hide_clear(po);
  clip_free(po);
  if (po->clip_data) po->clip_data->po = NULL;
  for (GList *l = po->lru.head; l; l = l->next) model_free(po, l->data);
  g_mutex_unlock(&po->src->lock);
  g_queue_clear(&po->lru);
  g_hash_table_unref(po->models);
  g_hash_table_unref(po->at);
  g_array_unref(po->sel);
  sl_slide_unref(po->slide);
  sl_pres_free(po->pres);
  g_free(po);
}
