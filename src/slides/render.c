#include "render.h"
#include "geom.h"
#include "corners.h"
#include "../emf.h"
#include "util.h"
#include "i18n.h"
#include "mathtex.h"
#include "crypt/crypt.h"
#include <librsvg/rsvg.h>
#include <pango/pangocairo.h>
#include <math.h>
#include <string.h>

#define DEG (G_PI / 180.0)

const char *sl_font_family(const char *name) { return name && *name ? name : "Calibri"; }

static guint32 le32(const guint8 *d) { return d[0] | d[1] << 8 | d[2] << 16 | (guint32)d[3] << 24; }

static gboolean is_sfnt(const guint8 *d, gsize n) {
  return n > 64 && (!memcmp(d, "\0\1\0\0", 4) || !memcmp(d, "OTTO", 4) || !memcmp(d, "true", 4));
}

void sl_font_embed(GBytes *font) {
  gsize n;
  const guint8 *d = g_bytes_get_data(font, &n);
  if (!is_sfnt(d, n)) {
    if (n < 100 || d[34] != 0x4c || d[35] != 0x50) return;
    guint32 size = le32(d + 4), flags = le32(d + 12);
    if ((flags & 0x10000004) || size > n - 82) return;
    d += n - size;
    n = size;
    if (!is_sfnt(d, n)) return;
  }
  char *sum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, d, n);
  char *dir = g_build_filename(g_get_user_cache_dir(), "docs", "fonts", NULL);
  char *name = g_strconcat(sum, ".ttf", NULL), *path = g_build_filename(dir, name, NULL);
  static GHashTable *loaded;
  if (!loaded) loaded = g_hash_table_new(g_str_hash, g_str_equal);
  char *mem = g_hash_table_contains(loaded, path) ? NULL : od_safe_font(d, n);
  if (mem) {
    if (pango_font_map_add_font_file(pango_cairo_font_map_get_default(), mem, NULL)) g_hash_table_add(loaded, g_strdup(path));
    g_free(mem);
  } else if (!g_hash_table_contains(loaded, path) && g_mkdir_with_parents(dir, 0700) == 0 &&
      (g_file_test(path, G_FILE_TEST_EXISTS) || od_write_file_atomic(path, d, n, NULL)) &&
      pango_font_map_add_font_file(pango_cairo_font_map_get_default(), path, NULL))
    g_hash_table_add(loaded, g_strdup(path));
  g_free(path);
  g_free(name);
  g_free(dir);
  g_free(sum);
}

typedef struct {
  cairo_surface_t *surface;
  int w, h;
  int native_w, native_h;
  double pt_w, pt_h;
  gsize bytes;
  guint64 used;
  gboolean failed;
} ImgEntry;

typedef struct {
  GHashTable *entries;
  gsize total;
  guint64 clock;
} ImgCache;

#define CACHE_BUDGET (96u << 20)

static void img_entry_free(gpointer p) {
  ImgEntry *e = p;
  if (e->surface) cairo_surface_destroy(e->surface);
  g_free(e);
}

void sl_render_cache_free(gpointer cache) {
  ImgCache *c = cache;
  if (!c) return;
  g_hash_table_unref(c->entries);
  g_free(c);
}

static ImgCache *cache_of(SlPres *p) {
  if (!p->img_cache) {
    ImgCache *c = g_new0(ImgCache, 1);
    c->entries = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, img_entry_free);
    p->img_cache = c;
  }
  return p->img_cache;
}

static void cache_evict(ImgCache *c, gsize budget) {
  while (c->total > budget) {
    GHashTableIter it;
    gpointer k, v;
    char *oldest = NULL;
    guint64 best = G_MAXUINT64;
    g_hash_table_iter_init(&it, c->entries);
    while (g_hash_table_iter_next(&it, &k, &v)) {
      ImgEntry *e = v;
      if (e->surface && e->used < best && e->used != c->clock) { best = e->used; oldest = k; }
    }
    if (!oldest) break;
    ImgEntry *e = g_hash_table_lookup(c->entries, oldest);
    c->total -= e->bytes;
    g_hash_table_remove(c->entries, oldest);
  }
}

void sl_render_cache_trim(SlPres *p) {
  if (p->img_cache) cache_evict(p->img_cache, 0);
}

typedef struct { int max_w, max_h, w, h; } SizeReq;

static void on_size_prepared(GdkPixbufLoader *l, int w, int h, SizeReq *r) {
  r->w = w;
  r->h = h;
  if (w <= r->max_w && h <= r->max_h) return;
  double s = MIN((double)r->max_w / w, (double)r->max_h / h);
  if (s < 1) gdk_pixbuf_loader_set_size(l, MAX(1, (int)(w * s + 0.5)), MAX(1, (int)(h * s + 0.5)));
}

static cairo_surface_t *decode_raster(GBytes *b, int max_w, int max_h, ImgEntry *e) {
  GdkPixbufLoader *l = gdk_pixbuf_loader_new();
  SizeReq req = {max_w, max_h, 0, 0};
  g_signal_connect(l, "size-prepared", G_CALLBACK(on_size_prepared), &req);
  gsize n;
  const guchar *d = g_bytes_get_data(b, &n);
  gboolean ok = gdk_pixbuf_loader_write(l, d, n, NULL);
  ok = gdk_pixbuf_loader_close(l, NULL) && ok;
  GdkPixbuf *pb = ok ? gdk_pixbuf_loader_get_pixbuf(l) : NULL;
  cairo_surface_t *s = NULL;
  if (pb) {
    GdkPixbufFormat *f = gdk_pixbuf_loader_get_format(l);
    (void)f;
    GdkPixbuf *o = gdk_pixbuf_apply_embedded_orientation(pb);
    s = gdk_cairo_surface_create_from_pixbuf(o, 1, NULL);
    g_object_unref(o);
  }
  if (s) {
    e->native_w = req.w;
    e->native_h = req.h;
    const char *dx = gdk_pixbuf_get_option(pb, "x-dpi"), *dy = gdk_pixbuf_get_option(pb, "y-dpi");
    double rx = dx ? atof(dx) : 0, ry = dy ? atof(dy) : 0;
    e->pt_w = req.w * 72.0 / (rx >= 10 ? rx : 96);
    e->pt_h = req.h * 72.0 / (ry >= 10 ? ry : 96);
  }
  g_object_unref(l);
  return s;
}

static cairo_surface_t *decode_svg(GBytes *b, int max_w, int max_h, ImgEntry *e) {
  gsize n;
  const guint8 *d = g_bytes_get_data(b, &n);
  RsvgHandle *h = rsvg_handle_new_from_data(d, n, NULL);
  if (!h) return NULL;
  double w = 0, ht = 0;
  if (!rsvg_handle_get_intrinsic_size_in_pixels(h, &w, &ht) || w <= 0 || ht <= 0) {
    RsvgRectangle vb;
    gboolean has_vb;
    rsvg_handle_get_intrinsic_dimensions(h, NULL, NULL, NULL, NULL, &has_vb, &vb);
    w = has_vb ? vb.width : 256;
    ht = has_vb ? vb.height : 256;
  }
  double s = MIN(max_w / w, max_h / ht);
  int pw = MAX(1, (int)(w * s + 0.5)), ph = MAX(1, (int)(ht * s + 0.5));
  cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
  cairo_t *cr = cairo_create(surf);
  RsvgRectangle vp = {0, 0, pw, ph};
  rsvg_handle_render_document(h, cr, &vp, NULL);
  cairo_destroy(cr);
  g_object_unref(h);
  e->pt_w = w * 0.75;
  e->pt_h = ht * 0.75;
  return surf;
}

static cairo_surface_t *decode_emf(GBytes *b, int max_w, int max_h, ImgEntry *e) {
  double w, h;
  if (!od_emf_size(b, &w, &h) || !(w > 0 && h > 0)) return NULL;
  double s = MIN(max_w / w, max_h / h);
  int pw = MAX(1, (int)(w * s + 0.5)), ph = MAX(1, (int)(h * s + 0.5));
  cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw, ph);
  cairo_t *cr = cairo_create(surf);
  gboolean ok = od_emf_draw(b, cr, 0, 0, pw, ph);
  cairo_destroy(cr);
  if (!ok) { cairo_surface_destroy(surf); return NULL; }
  e->pt_w = w;
  e->pt_h = h;
  return surf;
}

static gboolean is_svg(GBytes *b) {
  gsize n;
  const char *d = g_bytes_get_data(b, &n);
  for (gsize i = 0; i < MIN(n, 512); i++)
    if (d[i] == '<' && (i + 4 < n) && (!strncmp(d + i, "<svg", 4))) return TRUE;
  return FALSE;
}

static guint fx_hex(char **w) { return *w ? (guint)strtoul(*w, NULL, 16) : 0; }

static void apply_fx(cairo_surface_t *s, const char *fx) {
  char **v = g_strsplit(fx, " ", -1);
  int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s);
  gboolean alpha = cairo_image_surface_get_format(s) == CAIRO_FORMAT_ARGB32;
  cairo_surface_flush(s);
  guchar *d = cairo_image_surface_get_data(s);
  for (char **p = v; d && *p; p++) {
    int op = !strcmp(*p, "gray") ? 1 : !strcmp(*p, "bi") ? 2 : !strcmp(*p, "lum") ? 3 : !strcmp(*p, "duo") ? 4 : !strcmp(*p, "clr") ? 5 : 0;
    if (!op) continue;
    int args = op == 1 ? 0 : op == 2 ? 1 : op == 5 ? 3 : 2;
    char *a[3] = {0};
    for (int i = 0; i < args && p[1]; i++) a[i] = *++p;
    int n1 = a[0] ? atoi(a[0]) : 0, n2 = a[1] ? atoi(a[1]) : 0, n3 = a[2] ? atoi(a[2]) : 0;
    guint c1 = fx_hex(&a[0]), c2 = fx_hex(&a[1]);
    guchar lut[256];
    double k = n2 > 0 ? 1 / MAX(1 - n2 / 100.0, 0.01) : 1 + n2 / 100.0;
    for (int i = 0; i < 256; i++) lut[i] = (guchar)CLAMP((i - 127.5) * k + 127.5 + n1 * 2.55, 0, 255);
    for (int y = 0; y < h; y++)
      for (int x = 0; x < w; x++) {
        guint32 *px = (guint32 *)(d + (gsize)y * st) + x;
        int al = alpha ? *px >> 24 : 255;
        if (!al) continue;
        int r = (*px >> 16 & 255) * 255 / al, g = (*px >> 8 & 255) * 255 / al, b = (*px & 255) * 255 / al;
        int l = (r * 54 + g * 183 + b * 19) >> 8;
        if (op == 1) r = g = b = l;
        else if (op == 2) r = g = b = l * 100 >= n1 * 255 ? 255 : 0;
        else if (op == 3) { r = lut[MIN(r, 255)]; g = lut[MIN(g, 255)]; b = lut[MIN(b, 255)]; }
        else if (op == 4) {
#define MIX(sh) ((int)(c1 >> sh & 255) * (255 - l) + (int)(c2 >> sh & 255) * l) / 255
          r = MIX(16); g = MIX(8); b = MIX(0);
#undef MIX
        } else if (ABS(r - (int)(c1 >> 16 & 255)) < 6 && ABS(g - (int)(c1 >> 8 & 255)) < 6 && ABS(b - (int)(c1 & 255)) < 6) {
          r = c2 >> 16 & 255; g = c2 >> 8 & 255; b = c2 & 255;
          al = alpha ? al * CLAMP(n3, 0, 100) / 100 : 255;
        }
        *px = (guint32)al << 24 | (guint32)(r * al / 255) << 16 | (guint32)(g * al / 255) << 8 | (guint32)(b * al / 255);
      }
  }
  cairo_surface_mark_dirty(s);
  g_strfreev(v);
}

static ImgEntry *get_entry(SlPres *p, const char *part, const char *fx, int want_w, int want_h) {
  if (!part) return NULL;
  ImgCache *c = cache_of(p);
  g_autofree char *with_fx = fx ? g_strconcat(part, "\n", fx, NULL) : NULL;
  const char *key = fx ? with_fx : part;
  ImgEntry *e = g_hash_table_lookup(c->entries, key);
  want_w = CLAMP(want_w, 16, 4096);
  want_h = CLAMP(want_h, 16, 4096);
  if (e && (e->failed || (e->w >= want_w * 0.9 || e->h >= want_h * 0.9) ||
            (e->native_w && e->w >= e->native_w))) {
    e->used = c->clock;
    return e;
  }
  GBytes *b = sl_pres_media(p, part);
  if (!b) return NULL;
  int mw = want_w * 5 / 4, mh = want_h * 5 / 4;
  gboolean svg = g_str_has_suffix(part, ".svg") || is_svg(b);
  ImgEntry *n = g_new0(ImgEntry, 1);
  n->used = c->clock;
  gsize len;
  const void *d = g_bytes_get_data(b, &len);
  cairo_surface_t *s = !len ? NULL : svg ? decode_svg(b, mw, mh, n) : od_emf_is(d, len) ? decode_emf(b, mw, mh, n) : decode_raster(b, mw, mh, n);
  if (e) {
    c->total -= e->bytes;
    g_hash_table_remove(c->entries, key);
  }
  if (!s || cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
    if (s) cairo_surface_destroy(s);
    n->failed = TRUE;
  } else {
    if (fx) {
      if (cairo_image_surface_get_format(s) != CAIRO_FORMAT_ARGB32 && strstr(fx, "clr")) {
        cairo_surface_t *a = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, cairo_image_surface_get_width(s), cairo_image_surface_get_height(s));
        cairo_t *cr = cairo_create(a);
        cairo_set_source_surface(cr, s, 0, 0);
        cairo_paint(cr);
        cairo_destroy(cr);
        cairo_surface_destroy(s);
        s = a;
      }
      apply_fx(s, fx);
    }
    n->surface = s;
    n->w = cairo_image_surface_get_width(s);
    n->h = cairo_image_surface_get_height(s);
    n->bytes = (gsize)n->w * n->h * 4;
    c->total += n->bytes;
  }
  g_hash_table_insert(c->entries, g_strdup(key), n);
  cache_evict(c, CACHE_BUDGET);
  return n;
}

gboolean sl_media_size(SlPres *p, const char *part, double *w, double *h) {
  ImgEntry *e = get_entry(p, part, NULL, 16, 16);
  if (!e || e->failed || e->pt_w <= 0 || e->pt_h <= 0) return FALSE;
  *w = e->pt_w;
  *h = e->pt_h;
  return TRUE;
}

static cairo_surface_t *get_image(SlPres *p, const char *part, const char *fx, int want_w, int want_h) {
  ImgEntry *e = get_entry(p, part, fx, want_w, want_h);
  return e ? e->surface : NULL;
}

static void poly(cairo_t *cr, const double *pts, int n) {
  for (int i = 0; i < n; i++) cairo_line_to(cr, pts[i * 2], pts[i * 2 + 1]);
  cairo_close_path(cr);
}

static void round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
  r = MIN(r, MIN(w, h) / 2);
  if (r <= 0) { cairo_rectangle(cr, x, y, w, h); return; }
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

static void arc_to(cairo_t *cr, double wr, double hr, double st, double sw) {
  double cx, cy;
  cairo_get_current_point(cr, &cx, &cy);
  if (wr <= 0 || hr <= 0) return;
  double s = atan2(sin(st * DEG) * wr, cos(st * DEG) * hr);
  double e = atan2(sin((st + sw) * DEG) * wr, cos((st + sw) * DEG) * hr);
  if (sw > 0) while (e < s) e += 2 * G_PI;
  if (sw < 0) while (e > s) e -= 2 * G_PI;
  if (fabs(sw) >= 360) e = s + (sw > 0 ? 2 * G_PI : -2 * G_PI);
  double ox = cx - wr * cos(s), oy = cy - hr * sin(s);
  cairo_save(cr);
  cairo_translate(cr, ox, oy);
  cairo_scale(cr, wr, hr);
  if (sw > 0) cairo_arc(cr, 0, 0, 1, s, e);
  else cairo_arc_negative(cr, 0, 0, 1, s, e);
  cairo_restore(cr);
}

static void custom_path(cairo_t *cr, const SlPath *p, double w, double h) {
  double sx = p->w > 0 ? w / p->w : 1, sy = p->h > 0 ? h / p->h : 1;
  for (int i = 0; i < p->n_cmds; i++) {
    const SlPathCmd *c = &p->cmds[i];
    switch (c->op) {
      case SL_PATH_MOVE: cairo_move_to(cr, c->p[0] * sx, c->p[1] * sy); break;
      case SL_PATH_LINE: cairo_line_to(cr, c->p[0] * sx, c->p[1] * sy); break;
      case SL_PATH_CUBIC:
        cairo_curve_to(cr, c->p[0] * sx, c->p[1] * sy, c->p[2] * sx, c->p[3] * sy, c->p[4] * sx, c->p[5] * sy);
        break;
      case SL_PATH_QUAD: {
        double x0, y0;
        if (!cairo_has_current_point(cr)) cairo_move_to(cr, c->p[0] * sx, c->p[1] * sy);
        cairo_get_current_point(cr, &x0, &y0);
        double qx = c->p[0] * sx, qy = c->p[1] * sy, x = c->p[2] * sx, y = c->p[3] * sy;
        cairo_curve_to(cr, x0 + 2.0 / 3 * (qx - x0), y0 + 2.0 / 3 * (qy - y0), x + 2.0 / 3 * (qx - x), y + 2.0 / 3 * (qy - y), x, y);
        break;
      }
      case SL_PATH_ARC:
        if (!cairo_has_current_point(cr)) cairo_move_to(cr, 0, 0);
        arc_to(cr, c->p[0] * sx, c->p[1] * sy, c->p[2], c->p[3]);
        break;
      case SL_PATH_CLOSE: cairo_close_path(cr); break;
    }
  }
}

void sl_shape_path(cairo_t *cr, const SlShape *sh, double w, double h) {
  SlGeom *own = sh->geom ? NULL : sl_geom_eval(sh, w, h, NULL);
  const SlGeom *g = sh->geom ? sh->geom : own;
  if (g && g->n_paths) {
    gboolean any = FALSE;
    for (int i = 0; i < g->n_paths; i++) if (g->paths[i].fill && (!any || sh->geom || sh->geom_src)) { custom_path(cr, &g->paths[i], w, h); any = TRUE; }
    for (int i = 0; i < g->n_paths && !any; i++) custom_path(cr, &g->paths[i], w, h);
  } else cairo_rectangle(cr, 0, 0, w, h);
  sl_geom_free(own);
}

static void set_color(cairo_t *cr, SlColor c) { cairo_set_source_rgba(cr, c.r, c.g, c.b, c.a); }

static void draw_image_in(cairo_t *cr, SlPres *p, const char *part, const char *fx, double x, double y, double w, double h,
                          double cl, double ct, double cr_, double cb, double alpha, double scale) {
  if (w <= 0 || h <= 0) return;
  double vis_w = 1 - cl - cr_, vis_h = 1 - ct - cb;
  if (vis_w <= 0.001 || vis_h <= 0.001) return;
  double ux = 1, uy = 1;
  cairo_user_to_device_distance(cr, &ux, &uy);
  double dev = MAX(fabs(ux), 0.01) / scale;
  (void)dev;
  double xx = 1, xy = 0, yx = 0, yy = 1;
  cairo_user_to_device_distance(cr, &xx, &xy);
  cairo_user_to_device_distance(cr, &yx, &yy);
  double sx = hypot(xx, xy), sy = hypot(yx, yy);
  int want_w = (int)(w / vis_w * sx + 1), want_h = (int)(h / vis_h * sy + 1);
  cairo_surface_t *img = get_image(p, part, fx, want_w, want_h);
  if (!img) return;
  int iw = cairo_image_surface_get_width(img), ih = cairo_image_surface_get_height(img);
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  double fw = w / vis_w, fh = h / vis_h;
  cairo_translate(cr, x - cl * fw, y - ct * fh);
  cairo_scale(cr, fw / iw, fh / ih);
  cairo_set_source_surface(cr, img, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
  cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
  if (alpha < 0.999) cairo_paint_with_alpha(cr, alpha);
  else cairo_paint(cr);
  cairo_restore(cr);
}

static void draw_tiled(cairo_t *cr, SlPres *p, const SlFill *f, double x, double y, double w, double h) {
  ImgEntry *e = get_entry(p, f->image, f->fx, 2048, 2048);
  if (!e || !e->surface) return;
  double tw = (f->tile_w > 0 ? f->tile_w : f->tile_w < 0 ? -f->tile_w * w : e->pt_w) * (f->tile_sx > 0 ? f->tile_sx : 1);
  double th = (f->tile_h > 0 ? f->tile_h : f->tile_h < 0 ? -f->tile_h * h : e->pt_h) * (f->tile_sy > 0 ? f->tile_sy : 1);
  if (!(tw > 0.5 && th > 0.5)) return;
  double ox = x + f->tile_tx + (f->tile_ax == 1 ? (w - tw) / 2 : f->tile_ax == 2 ? w - tw : 0);
  double oy = y + f->tile_ty + (f->tile_ay == 1 ? (h - th) / 2 : f->tile_ay == 2 ? h - th : 0);
  double xx = 1, xy = 0, yx = 0, yy = 1;
  cairo_user_to_device_distance(cr, &xx, &xy);
  cairo_user_to_device_distance(cr, &yx, &yy);
  int nx = f->tile_fx ? 2 : 1, ny = f->tile_fy ? 2 : 1;
  int pw = CLAMP((int)lround(tw * hypot(xx, xy)), 1, 4096), ph = CLAMP((int)lround(th * hypot(yx, yy)), 1, 4096);
  cairo_surface_t *cell = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw * nx, ph * ny);
  cairo_t *c = cairo_create(cell);
  for (int i = 0; i < nx; i++)
    for (int k = 0; k < ny; k++) {
      cairo_save(c);
      cairo_translate(c, i ? 2 * pw : 0, k ? 2 * ph : 0);
      cairo_scale(c, (i ? -1.0 : 1.0) * pw / e->w, (k ? -1.0 : 1.0) * ph / e->h);
      cairo_rectangle(c, 0, 0, e->w, e->h);
      cairo_clip(c);
      cairo_set_source_surface(c, e->surface, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(c), CAIRO_FILTER_GOOD);
      cairo_pattern_set_extend(cairo_get_source(c), CAIRO_EXTEND_PAD);
      cairo_paint(c);
      cairo_restore(c);
    }
  cairo_destroy(c);
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  cairo_translate(cr, ox, oy);
  if (f->tile_once) {
    cairo_rectangle(cr, 0, 0, tw, th);
    cairo_clip(cr);
  }
  cairo_scale(cr, tw / pw, th / ph);
  cairo_set_source_surface(cr, cell, 0, 0);
  cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_REPEAT);
  cairo_paint_with_alpha(cr, f->image_alpha);
  cairo_restore(cr);
  cairo_surface_destroy(cell);
}

static void add_stops(cairo_pattern_t *pat, const SlFill *f) {
  for (int i = 0; i < f->n_stops; i++)
    cairo_pattern_add_color_stop_rgba(pat, f->stops[i].pos, f->stops[i].c.r, f->stops[i].c.g, f->stops[i].c.b, f->stops[i].c.a);
}

static void fill_boxed(cairo_t *cr, const SlFill *f, double x, double y, double w, double h) {
  double fx0 = x + w * CLAMP(f->focus[0], 0, 1), fy0 = y + h * CLAMP(f->focus[1], 0, 1);
  double fx1 = MAX(x + w * (1 - CLAMP(f->focus[2], 0, 1)), fx0), fy1 = MAX(y + h * (1 - CLAMP(f->focus[3], 0, 1)), fy0);
  double x1 = x + w, y1 = y + h;
  cairo_path_t *keep = cairo_copy_path(cr);
  cairo_save(cr);
  cairo_clip(cr);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
  set_color(cr, f->stops[0].c);
  cairo_rectangle(cr, fx0, fy0, fx1 - fx0, fy1 - fy0);
  cairo_fill(cr);
  const double side[4][8] = {{x, y, x1, y, fx1, fy0, fx0, fy0}, {x1, y, x1, y1, fx1, fy1, fx1, fy0},
                             {x1, y1, x, y1, fx0, fy1, fx1, fy1}, {x, y1, x, y, fx0, fy0, fx0, fy1}};
  const double line[4][4] = {{0, fy0, 0, y}, {fx1, 0, x1, 0}, {0, fy1, 0, y1}, {fx0, 0, x, 0}};
  for (int i = 0; i < 4; i++) {
    if (fabs(line[i][0] - line[i][2]) + fabs(line[i][1] - line[i][3]) < 0.01) continue;
    cairo_pattern_t *pat = cairo_pattern_create_linear(line[i][0], line[i][1], line[i][2], line[i][3]);
    add_stops(pat, f);
    cairo_set_source(cr, pat);
    poly(cr, side[i], 4);
    cairo_fill(cr);
    cairo_pattern_destroy(pat);
  }
  cairo_restore(cr);
  cairo_new_path(cr);
  cairo_append_path(cr, keep);
  cairo_path_destroy(keep);
}

static void fill_path(cairo_t *cr, SlPres *p, const SlFill *f, double x, double y, double w, double h, double scale) {
  switch (f->type) {
    case SL_FILL_NONE: return;
    case SL_FILL_SOLID:
      set_color(cr, f->color);
      cairo_fill_preserve(cr);
      return;
    case SL_FILL_GRAD: {
      if (f->boxed && f->radial) { fill_boxed(cr, f, x, y, w, h); return; }
      cairo_pattern_t *pat;
      if (f->radial) {
        double gx = x + w * (0.5 + f->off_x), gy = y + h * (0.5 + f->off_y);
        double r = f->radius > 0 ? f->radius * hypot(w, h) / 2
                                 : hypot(MAX(gx - x, x + w - gx), MAX(gy - y, y + h - gy));
        pat = cairo_pattern_create_radial(gx, gy, 0, gx, gy, MAX(r, 0.01));
      } else {
        double a = f->angle * DEG, dx = cos(a), dy = sin(a);
        double half = fabs(w / 2 * dx) + fabs(h / 2 * dy);
        double cx = x + w / 2, cy = y + h / 2;
        pat = cairo_pattern_create_linear(cx - dx * half, cy - dy * half, cx + dx * half, cy + dy * half);
      }
      add_stops(pat, f);
      cairo_set_source(cr, pat);
      cairo_fill_preserve(cr);
      cairo_pattern_destroy(pat);
      return;
    }
    case SL_FILL_IMAGE: {
      cairo_path_t *keep = cairo_copy_path(cr);
      cairo_save(cr);
      cairo_clip(cr);
      if (f->tile) draw_tiled(cr, p, f, x, y, w, h);
      else draw_image_in(cr, p, f->image, f->fx, x + w * f->rect[0], y + h * f->rect[1], w * (1 - f->rect[0] - f->rect[2]),
                         h * (1 - f->rect[1] - f->rect[3]), f->crop[0], f->crop[1], f->crop[2], f->crop[3], f->image_alpha, scale);
      cairo_restore(cr);
      cairo_new_path(cr);
      cairo_append_path(cr, keep);
      cairo_path_destroy(keep);
      return;
    }
  }
}

static void stroke_path(cairo_t *cr, const SlLine *l) {
  if (l->fill.type == SL_FILL_NONE || l->width <= 0) return;
  SlColor c = l->fill.type == SL_FILL_GRAD && l->fill.n_stops ? l->fill.stops[0].c : l->fill.color;
  set_color(cr, c);
  cairo_set_line_width(cr, l->width);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
  double w = MAX(l->width, 0.5);
  switch (l->dash) {
    case 1: { double d[] = {w * 4, w * 3}; cairo_set_dash(cr, d, 2, 0); break; }
    case 2: { double d[] = {w, w}; cairo_set_dash(cr, d, 2, 0); break; }
    case 3: { double d[] = {w * 4, w * 3, w, w * 3}; cairo_set_dash(cr, d, 4, 0); break; }
    case 4: { double d[] = {w * 8, w * 3}; cairo_set_dash(cr, d, 2, 0); break; }
    default: cairo_set_dash(cr, NULL, 0, 0);
  }
  cairo_stroke_preserve(cr);
  cairo_set_dash(cr, NULL, 0, 0);
}

static void draw_arrow(cairo_t *cr, SlArrow a, int size, double x, double y, double dx, double dy, double lw, SlColor c) {
  if (a == SL_ARROW_NONE) return;
  double len = hypot(dx, dy);
  if (len < 1e-6) return;
  dx /= len;
  dy /= len;
  double k = (size == 0 ? 2 : size == 2 ? 5 : 3) * MAX(lw, 1);
  double px = -dy, py = dx;
  set_color(cr, c);
  cairo_new_path(cr);
  if (a == SL_ARROW_OVAL) {
    cairo_arc(cr, x, y, k / 2, 0, 2 * G_PI);
    cairo_fill(cr);
    return;
  }
  if (a == SL_ARROW_DIAMOND) {
    cairo_move_to(cr, x + dx * k / 2, y + dy * k / 2);
    cairo_line_to(cr, x + px * k / 2, y + py * k / 2);
    cairo_line_to(cr, x - dx * k / 2, y - dy * k / 2);
    cairo_line_to(cr, x - px * k / 2, y - py * k / 2);
    cairo_close_path(cr);
    cairo_fill(cr);
    return;
  }
  double bx = x - dx * k, by = y - dy * k;
  cairo_move_to(cr, x, y);
  cairo_line_to(cr, bx + px * k / 2, by + py * k / 2);
  if (a == SL_ARROW_STEALTH) cairo_line_to(cr, x - dx * k * 0.6, y - dy * k * 0.6);
  cairo_line_to(cr, bx - px * k / 2, by - py * k / 2);
  if (a == SL_ARROW_OPEN) {
    cairo_set_line_width(cr, lw);
    cairo_stroke(cr);
  } else {
    cairo_close_path(cr);
    cairo_fill(cr);
  }
}

typedef struct {
  PangoContext *ctx;
  SlPres *pres;
  const SlRenderOpts *opts;
  double scale;
  const SlFill *bg;
  cairo_matrix_t base;
  const SlText *probe;
  int probe_para, probe_start, probe_len;
  GArray *probe_out;
} RCtx;

static void roman(GString *s, int n, gboolean upper) {
  static const int vals[] = {1000, 900, 500, 400, 100, 90, 50, 40, 10, 9, 5, 4, 1};
  static const char *syms[] = {"m", "cm", "d", "cd", "c", "xc", "l", "xl", "x", "ix", "v", "iv", "i"};
  for (int i = 0; i < 13; i++)
    while (n >= vals[i]) {
      for (const char *c = syms[i]; *c; c++) g_string_append_c(s, upper ? g_ascii_toupper(*c) : *c);
      n -= vals[i];
    }
}

static char *autonum_text(int scheme, int n) {
  GString *s = g_string_new(NULL);
  gboolean alpha = scheme >= SL_NUM_ALPHA_LC_PERIOD && scheme <= SL_NUM_ALPHA_UC_PAREN_R;
  gboolean rom = scheme >= SL_NUM_ROMAN_LC_PERIOD;
  gboolean upper = scheme == SL_NUM_ALPHA_UC_PERIOD || scheme == SL_NUM_ALPHA_UC_PAREN_R || scheme == SL_NUM_ROMAN_UC_PERIOD;
  if (scheme == SL_NUM_ARABIC_PARENS) g_string_append_c(s, '(');
  if (alpha) {
    int k = MAX(n, 1) - 1;
    char c = (upper ? 'A' : 'a') + k % 26;
    for (int i = 0; i <= k / 26; i++) g_string_append_c(s, c);
  } else if (rom) roman(s, MAX(n, 1), upper);
  else g_string_append_printf(s, "%d", n);
  if (scheme == SL_NUM_ARABIC_PAREN_R || scheme == SL_NUM_ARABIC_PARENS || scheme == SL_NUM_ALPHA_LC_PAREN_R ||
      scheme == SL_NUM_ALPHA_UC_PAREN_R)
    g_string_append_c(s, ')');
  else if (scheme != SL_NUM_ARABIC_PLAIN) g_string_append_c(s, '.');
  return g_string_free(s, FALSE);
}

static PangoFontDescription *font_desc(const char *font, double size_pt, gboolean bold, gboolean italic) {
  PangoFontDescription *d = pango_font_description_new();
  pango_font_description_set_family(d, sl_font_family(font));
  pango_font_description_set_absolute_size(d, MAX(size_pt, 0.5) * PANGO_SCALE);
  if (bold) pango_font_description_set_weight(d, PANGO_WEIGHT_BOLD);
  if (italic) pango_font_description_set_style(d, PANGO_STYLE_ITALIC);
  return d;
}

typedef struct {
  PangoLayout *layout;
  PangoLayout *bullet;
  double x, width;
  double bullet_x;
  double before, after, height;
  double dy;
} ParaLayout;

static guint16 c16(float v) { return (guint16)(CLAMP(v, 0, 1) * 65535); }

typedef struct { gatomicrefcount rc; OdMath *m; SlColor c; } MathBox;
static gpointer math_ref(gconstpointer p) { MathBox *b = (MathBox *)p; g_atomic_ref_count_inc(&b->rc); return b; }
static void math_unref(gpointer p) { MathBox *b = p; if (g_atomic_ref_count_dec(&b->rc)) { od_math_free(b->m); g_free(b); } }
static void math_shape(cairo_t *cr, PangoAttrShape *a, gboolean path, gpointer data) {
  MathBox *b = a->data;
  if (path || !b || !b->m || a->copy_func != math_ref) return;
  double x, y;
  cairo_get_current_point(cr, &x, &y);
  cairo_save(cr);
  cairo_set_source_rgba(cr, b->c.r, b->c.g, b->c.b, b->c.a);
  od_math_draw(b->m, cr, x, y);
  cairo_restore(cr);
}

static gboolean math_run(const SlRun *r, double size, GString *text, PangoAttrList *attrs) {
  if (!r->math || !*r->math || r->kind != SL_RUN_TEXT) return FALSE;
  OdMath *m = od_math_new(r->math, -1, r->math_display, size);
  if (od_math_failed(m)) { od_math_free(m); return FALSE; }
  double w, asc, desc;
  od_math_extents(m, &w, &asc, &desc);
  MathBox *b = g_new0(MathBox, 1);
  g_atomic_ref_count_init(&b->rc);
  b->m = m;
  b->c = r->color;
  PangoRectangle box = {0, (int)(-asc * PANGO_SCALE), (int)(w * PANGO_SCALE), (int)((asc + desc) * PANGO_SCALE)};
  guint start = text->len;
  g_string_append(text, "\xEF\xBF\xBC");
  PangoAttribute *a = pango_attr_shape_new_with_data(&box, &box, b, math_ref, math_unref);
  a->start_index = start;
  a->end_index = text->len;
  pango_attr_list_insert(attrs, a);
  return TRUE;
}

static void layout_para(RCtx *rc, const SlPara *pa, double inner_w, gboolean wrap, double fscale, double spc_red,
                        int number, ParaLayout *pl, gboolean first) {
  memset(pl, 0, sizeof *pl);
  PangoLayout *lay = pango_layout_new(rc->ctx);
  GString *text = g_string_new(NULL);
  PangoAttrList *attrs = pango_attr_list_new();
  pango_attr_list_insert(attrs, pango_attr_insert_hyphens_new(FALSE));
  double first_size = 0;
  const SlRun *first_run = NULL;
  for (int i = 0; i < pa->n_runs; i++) {
    const SlRun *r = &pa->runs[i];
    guint start = text->len;
    if (math_run(r, r->size * fscale, text, attrs)) {
      if (!first_run) { first_run = r; first_size = r->size; }
      continue;
    }
    if (r->kind == SL_RUN_BREAK) g_string_append(text, " ");
    else if (r->kind == SL_RUN_FIELD_SLIDENUM && rc->opts && rc->opts->slide_number > 0)
      g_string_append_printf(text, "%d", rc->opts->slide_number);
    else g_string_append(text, r->text ? r->text : "");
    guint end = text->len;
    if (end == start) continue;
    if (!first_run && r->kind != SL_RUN_BREAK) { first_run = r; first_size = r->size; }
    double size = r->size * fscale;
    if (r->kind == SL_RUN_BREAK && i && pa->runs[i - 1].kind != SL_RUN_BREAK && pa->runs[i - 1].text && *pa->runs[i - 1].text)
      size = pa->runs[i - 1].size * fscale;
    if (r->baseline) size *= 0.66;
    PangoFontDescription *fd = font_desc(r->font, size, r->bold, r->italic);
    PangoAttribute *a = pango_attr_font_desc_new(fd);
    pango_font_description_free(fd);
    a->start_index = start; a->end_index = end;
    pango_attr_list_insert(attrs, a);
    a = pango_attr_foreground_new(c16(r->color.r), c16(r->color.g), c16(r->color.b));
    a->start_index = start; a->end_index = end;
    pango_attr_list_insert(attrs, a);
    if (r->color.a < 0.999f) {
      a = pango_attr_foreground_alpha_new(MAX(c16(r->color.a), 1));
      a->start_index = start; a->end_index = end;
      pango_attr_list_insert(attrs, a);
    }
    if (r->underline) {
      a = pango_attr_underline_new(r->underline == 2 ? PANGO_UNDERLINE_DOUBLE : PANGO_UNDERLINE_SINGLE);
      a->start_index = start; a->end_index = end;
      pango_attr_list_insert(attrs, a);
    }
    if (r->caps) {
      a = r->caps == 2 ? pango_attr_text_transform_new(PANGO_TEXT_TRANSFORM_UPPERCASE) : pango_attr_variant_new(PANGO_VARIANT_SMALL_CAPS);
      a->start_index = start; a->end_index = end;
      pango_attr_list_insert(attrs, a);
    }
    if (r->spacing) {
      a = pango_attr_letter_spacing_new((int)(r->spacing * fscale * PANGO_SCALE));
      a->start_index = start; a->end_index = end;
      pango_attr_list_insert(attrs, a);
    }
    if (r->has_mark) {
      a = pango_attr_background_new(c16(r->mark.r), c16(r->mark.g), c16(r->mark.b));
      a->start_index = start; a->end_index = end;
      pango_attr_list_insert(attrs, a);
    }
    if (r->strike) {
      a = pango_attr_strikethrough_new(TRUE);
      a->start_index = start; a->end_index = end;
      pango_attr_list_insert(attrs, a);
    }
    if (r->baseline) {
      a = pango_attr_rise_new((int)(r->size * fscale * r->baseline / 100.0 * PANGO_SCALE));
      a->start_index = start; a->end_index = end;
      pango_attr_list_insert(attrs, a);
    }
  }
  if (!first_run) first_size = pa->end_size;
  PangoFontDescription *base = font_desc(first_run ? first_run->font : (pa->n_runs ? pa->runs[0].font : NULL),
                                         (first_size > 0 ? first_size : 18) * fscale, FALSE, FALSE);
  pango_layout_set_font_description(lay, base);
  pango_font_description_free(base);
  double pct = 1;
  if (pa->line_pts > 0) {
    PangoAttribute *a = pango_attr_line_height_new_absolute((int)(pa->line_pts * fscale * PANGO_SCALE));
    pango_attr_list_insert(attrs, a);
  } else {
    pct = MAX((pa->line_pct > 0 ? pa->line_pct : 1.0) - spc_red, 0.2);
    if (fabs(pct - 1) > 0.01) {
      PangoAttribute *a = pango_attr_line_height_new(pct);
      pango_attr_list_insert(attrs, a);
    }
  }
  pango_layout_set_text(lay, text->str, text->len);
  pango_layout_set_attributes(lay, attrs);
  pango_attr_list_unref(attrs);
  g_string_free(text, TRUE);

  double indent = pa->indent, mar = pa->mar_l;
  if (pa->bullet != SL_BULLET_NONE) {
    pl->x = mar;
    pl->bullet_x = mar + indent;
    if (indent >= 0) pl->bullet_x = mar;
    if (indent >= 0) pl->x = mar + indent;
  } else if (indent < 0) {
    pl->x = mar + indent;
    pango_layout_set_indent(lay, (int)(indent * PANGO_SCALE));
  } else {
    pl->x = mar;
    if (indent > 0) pango_layout_set_indent(lay, (int)(indent * PANGO_SCALE));
  }
  pl->x = MAX(pl->x, 0);
  PangoTabArray *tabs = pango_tab_array_new(pa->n_tabs + 24, FALSE);
  int nt = 0;
  double pos = 0, step = pa->tab_size > 1 ? pa->tab_size : 72;
  for (int i = 0; i < pa->n_tabs; i++) {
    pos = pa->tabs[i];
    if (pos > pl->x)
      pango_tab_array_set_tab(tabs, nt++, pa->tab_align[i] == 'r' ? PANGO_TAB_RIGHT : pa->tab_align[i] == 'c' ? PANGO_TAB_CENTER :
                              pa->tab_align[i] == 'd' ? PANGO_TAB_DECIMAL : PANGO_TAB_LEFT, (int)((pos - pl->x) * PANGO_SCALE));
  }
  for (double p = (floor(MAX(pos, pl->x) / step + 0.001) + 1) * step; nt < pa->n_tabs + 24; p += step)
    pango_tab_array_set_tab(tabs, nt++, PANGO_TAB_LEFT, (int)((p - pl->x) * PANGO_SCALE));
  pango_layout_set_tabs(lay, tabs);
  pango_tab_array_free(tabs);
  pl->width = MAX(inner_w - pl->x, 1);
  if (wrap) {
    pango_layout_set_width(lay, (int)(pl->width * PANGO_SCALE));
    pango_layout_set_wrap(lay, PANGO_WRAP_WORD_CHAR);
  }
  PangoAlignment al = pa->align == SL_ALIGN_CENTER ? PANGO_ALIGN_CENTER : pa->align == SL_ALIGN_RIGHT ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT;
  pango_layout_set_alignment(lay, al);
  if (pa->align == SL_ALIGN_JUSTIFY) pango_layout_set_justify(lay, TRUE);
  if (!wrap) pango_layout_set_width(lay, -1);
  pl->layout = lay;

  if (pa->bullet != SL_BULLET_NONE && first_run) {
    char *bt = pa->bullet == SL_BULLET_NUM ? autonum_text(pa->bu_scheme, number) : g_strdup(pa->bu_char ? pa->bu_char : "•");
    PangoLayout *bl = pango_layout_new(rc->ctx);
    PangoFontDescription *fd = font_desc(pa->bu_font ? pa->bu_font : first_run->font,
                                         first_size * fscale * (pa->bu_size > 0 ? pa->bu_size : 1),
                                         pa->bullet == SL_BULLET_NUM && first_run->bold, FALSE);
    pango_layout_set_font_description(bl, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(bl, bt, -1);
    SlColor c = pa->bu_has_color ? pa->bu_color : first_run->color;
    PangoAttrList *ba = pango_attr_list_new();
    pango_attr_list_insert(ba, pango_attr_foreground_new(c16(c.r), c16(c.g), c16(c.b)));
    pango_layout_set_attributes(bl, ba);
    pango_attr_list_unref(ba);
    g_free(bt);
    pl->bullet = bl;
  }
  if (pl->bullet) {
    PangoRectangle b, l;
    pango_layout_get_extents(pl->bullet, NULL, &b);
    double over = pl->bullet_x + b.width / (double)PANGO_SCALE - pl->x;
    if (over > 0) pango_layout_set_indent(lay, (int)(over * PANGO_SCALE));
    if (al != PANGO_ALIGN_LEFT && wrap) {
      PangoLayoutIter *it = pango_layout_get_iter(lay);
      pango_layout_iter_get_line_extents(it, NULL, &l);
      pango_layout_iter_free(it);
      pl->bullet_x += l.x / (double)PANGO_SCALE - MAX(over, 0);
    }
  }
  PangoRectangle log;
  pango_layout_get_extents(lay, NULL, &log);
  pl->height = log.height / (double)PANGO_SCALE;
  if (pa->line_pts > 0 || fabs(pct - 1) > 0.01) {
    PangoRectangle ll;
    PangoLayoutLine *line = pango_layout_get_line_readonly(lay, 0);
    int plain = 0;
    pango_layout_line_get_extents(line, NULL, &ll);
    if (pa->line_pts <= 0) plain = (int)(ll.height / pct);
    else for (GSList *l = line->runs; l; l = l->next) {
      PangoGlyphItem *gi = l->data;
      PangoFontMetrics *m = pango_font_get_metrics(gi->item->analysis.font, NULL);
      plain = MAX(plain, pango_font_metrics_get_height(m));
      pango_font_metrics_unref(m);
    }
    if (plain) pl->dy = (ll.height - plain) / 2.0 / PANGO_SCALE;
  }
  pl->before = first ? 0 : pa->spc_bef * fscale;
  pl->after = pa->spc_aft * fscale;
}

static void para_layout_free(ParaLayout *pl) {
  if (pl->layout) g_object_unref(pl->layout);
  if (pl->bullet) g_object_unref(pl->bullet);
}

typedef struct {
  ParaLayout *paras;
  int n;
  double height;
} TextLayout;

static gboolean para_has_text(const SlPara *pa) {
  for (int i = 0; i < pa->n_runs; i++) if (pa->runs[i].kind != SL_RUN_BREAK && pa->runs[i].text && pa->runs[i].text[0]) return TRUE;
  return FALSE;
}

static void text_layout(RCtx *rc, const SlText *t, double inner_w, double fscale, TextLayout *tl) {
  tl->n = t->n_paras;
  tl->paras = g_new0(ParaLayout, MAX(t->n_paras, 1));
  tl->height = 0;
  int counters[10] = {0};
  int prev_level = -1;
  for (int i = 0; i < t->n_paras; i++) {
    const SlPara *pa = &t->paras[i];
    int lv = CLAMP(pa->level, 0, 9);
    if (lv < prev_level) for (int k = lv + 1; k < 10; k++) counters[k] = 0;
    int number = 0;
    if (pa->bullet == SL_BULLET_NUM && para_has_text(pa)) {
      if (!counters[lv]) counters[lv] = pa->bu_start;
      else counters[lv]++;
      number = counters[lv];
    } else if (para_has_text(pa)) counters[lv] = 0;
    prev_level = lv;
    double red = t->spc_reduction;
    layout_para(rc, pa, inner_w, t->wrap, fscale, red, number, &tl->paras[i], i == 0);
    ParaLayout *pl = &tl->paras[i];
    tl->height += pl->before + pl->height + pl->after;
  }
  if (t->n_paras) tl->height -= tl->paras[t->n_paras - 1].after;
}

static void text_layout_free(TextLayout *tl) {
  for (int i = 0; i < tl->n; i++) para_layout_free(&tl->paras[i]);
  g_free(tl->paras);
}

static gboolean text_empty(const SlText *t) {
  for (int i = 0; t && i < t->n_paras; i++)
    for (int k = 0; k < t->paras[i].n_runs; k++)
      if (t->paras[i].runs[k].text && t->paras[i].runs[k].text[0]) return FALSE;
  return TRUE;
}

static const char *ph_prompt(SlPhType t) {
  switch (t) {
    case SL_PH_TITLE: case SL_PH_CTR_TITLE: return _("Нажмите, чтобы добавить заголовок");
    case SL_PH_SUBTITLE: return _("Нажмите, чтобы добавить подзаголовок");
    case SL_PH_DATE: case SL_PH_FOOTER: case SL_PH_SLIDENUM: return NULL;
    default: return _("Нажмите, чтобы добавить текст");
  }
}

static void picture_hint(RCtx *rc, cairo_t *cr, double w, double h) {
  double k = CLAMP(MIN(w, h) / 160, .5, 1.4), iw = 40 * k, ih = 32 * k;
  PangoLayout *l = pango_layout_new(rc->ctx);
  PangoFontDescription *d = pango_font_description_new();
  pango_font_description_set_family(d, sl_font_family(NULL));
  pango_font_description_set_absolute_size(d, CLAMP(13 * k, 9, 16) * PANGO_SCALE);
  pango_layout_set_font_description(l, d);
  pango_font_description_free(d);
  pango_layout_set_text(l, _("Нажмите, чтобы добавить картинку"), -1);
  pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
  pango_layout_set_width(l, (int)(MAX(w - 16, 10) * PANGO_SCALE));
  int lh;
  pango_layout_get_size(l, NULL, &lh);
  double th = (double)lh / PANGO_SCALE, top = (h - ih - 10 * k - th) / 2, x = (w - iw) / 2;
  if (top < 4) { top = (h - ih) / 2; th = 0; }
  cairo_set_source_rgba(cr, .5, .5, .5, 1);
  cairo_set_line_width(cr, 2 * k);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_new_path(cr);
  cairo_rectangle(cr, x, top, iw, ih);
  cairo_stroke(cr);
  cairo_arc(cr, x + iw * .3, top + ih * .32, 3.4 * k, 0, 2 * G_PI);
  cairo_fill(cr);
  cairo_move_to(cr, x + iw * .08, top + ih * .86);
  cairo_line_to(cr, x + iw * .36, top + ih * .56);
  cairo_line_to(cr, x + iw * .5, top + ih * .7);
  cairo_line_to(cr, x + iw * .7, top + ih * .4);
  cairo_line_to(cr, x + iw * .92, top + ih * .86);
  cairo_stroke(cr);
  if (th > 0) {
    cairo_move_to(cr, 8, top + ih + 10 * k);
    pango_cairo_show_layout(cr, l);
    cairo_new_path(cr);
  }
  g_object_unref(l);
}

static gboolean layout_ink(PangoLayout *l, SlRect *r) {
  PangoRectangle log;
  if (!*pango_layout_get_text(l)) return FALSE;
  pango_layout_get_extents(l, NULL, &log);
  *r = (SlRect){log.x / (double)PANGO_SCALE, log.y / (double)PANGO_SCALE, log.width / (double)PANGO_SCALE, log.height / (double)PANGO_SCALE};
  return TRUE;
}

static void emit_rect(RCtx *rc, cairo_t *cr, double x, double y, double w, double h, double base) {
  double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  for (int i = 0; i < 4; i++) {
    double px = x + (i & 1 ? w : 0), py = y + (i & 2 ? h : 0);
    cairo_user_to_device(cr, &px, &py);
    x0 = MIN(x0, px); y0 = MIN(y0, py); x1 = MAX(x1, px); y1 = MAX(y1, py);
  }
  cairo_matrix_t m;
  cairo_get_matrix(cr, &m);
  cairo_user_to_device(cr, &x, &base);
  SlRect r = {x0, y0, x1 - x0, y1 - y0, fabs(m.xy) < 1e-6 && m.yy > 0 ? base : y1};
  g_array_append_val(rc->probe_out, r);
}

static void line_rects(RCtx *rc, cairo_t *cr, PangoLayout *layout, int start, int len, double x, double y) {
  PangoLayoutIter *it = pango_layout_get_iter(layout);
  do {
    PangoLayoutLine *line = pango_layout_iter_get_line_readonly(it);
    if (line->start_index + line->length <= start || line->start_index >= start + len) continue;
    int *ranges = NULL, n = 0;
    pango_layout_line_get_x_ranges(line, MAX(start, line->start_index), MIN(start + len, line->start_index + line->length), &ranges, &n);
    PangoRectangle lr;
    pango_layout_iter_get_line_extents(it, NULL, &lr);
    for (int k = 0; k < n; k++) {
      double x0 = ranges[k * 2] / (double)PANGO_SCALE, x1 = ranges[k * 2 + 1] / (double)PANGO_SCALE;
      double ry = y + lr.y / (double)PANGO_SCALE, rh = lr.height / (double)PANGO_SCALE;
      if (rc->probe) emit_rect(rc, cr, x + x0, ry, x1 - x0, rh, y + pango_layout_iter_get_baseline(it) / (double)PANGO_SCALE);
      else cairo_rectangle(cr, x + x0 - 1, ry, x1 - x0 + 2, rh);
    }
    g_free(ranges);
  } while (pango_layout_iter_next_line(it));
  pango_layout_iter_free(it);
}

static int text_columns(cairo_t *cr, const TextLayout *tl, double x0, double y0, double step, double inner_h, const guint8 *skip) {
  double y = 0;
  int col = 0;
  for (int i = 0; i < tl->n; i++) {
    const ParaLayout *pl = &tl->paras[i];
    if (y > 0) y += pl->before;
    PangoLayoutIter *it = pango_layout_get_iter(pl->layout);
    gboolean first = TRUE;
    do {
      PangoRectangle r;
      pango_layout_iter_get_line_extents(it, NULL, &r);
      double lh = r.height / (double)PANGO_SCALE, base = (pango_layout_iter_get_baseline(it) - r.y) / (double)PANGO_SCALE + pl->dy;
      if (y > 0 && y + lh > inner_h + 0.5) { col++; y = 0; }
      if (cr && !(skip && skip[i])) {
        double x = x0 + col * step;
        if (first && pl->bullet) {
          cairo_move_to(cr, x + pl->bullet_x, y0 + y + base - pango_layout_get_baseline(pl->bullet) / (double)PANGO_SCALE);
          pango_cairo_show_layout(cr, pl->bullet);
        }
        cairo_move_to(cr, x + pl->x + r.x / (double)PANGO_SCALE, y0 + y + base);
        pango_cairo_show_layout_line(cr, pango_layout_iter_get_line_readonly(it));
      }
      y += lh;
      first = FALSE;
    } while (pango_layout_iter_next_line(it));
    pango_layout_iter_free(it);
    y += pl->after;
  }
  return col + 1;
}

static void draw_text(RCtx *rc, cairo_t *cr, const SlShape *sh, const SlText *t, double w, double h) {
  if (!t) return;
  gboolean empty = text_empty(t);
  if (empty && !(rc->opts && rc->opts->edit_hints && sh && sh->ph != SL_PH_NONE)) return;
  cairo_save(cr);
  double bw = w, bh = h;
  if (t->rot) {
    cairo_translate(cr, w / 2, h / 2);
    cairo_rotate(cr, t->rot * DEG);
    cairo_translate(cr, -w / 2, -h / 2);
  }
  if (t->vert == 1 || t->vert == 2) {
    cairo_translate(cr, w / 2, h / 2);
    cairo_rotate(cr, t->vert == 1 ? G_PI / 2 : -G_PI / 2);
    cairo_translate(cr, -h / 2, -w / 2);
    bw = h;
    bh = w;
  }
  double inner_w = t->vert == 3 ? 1 : MAX(bw - t->ins_l - t->ins_r, 1), inner_h = bh - t->ins_t - t->ins_b;
  pango_cairo_update_context(cr, rc->ctx);
  if (empty) {
    const char *prompt = ph_prompt(sh->ph);
    if (prompt) {
      SlText tmp = *t;
      SlPara para = t->n_paras ? t->paras[0] : (SlPara){0};
      SlRun run = {0};
      run.text = (char *)prompt;
      run.size = para.end_size > 0 ? para.end_size : 18;
      run.color = sl_rgba(0.55f, 0.55f, 0.55f, 1);
      run.font = para.n_runs ? para.runs[0].font : NULL;
      run.bold = para.n_runs && para.runs[0].bold;
      para.runs = &run;
      para.n_runs = 1;
      para.bullet = SL_BULLET_NONE;
      tmp.paras = &para;
      tmp.n_paras = 1;
      TextLayout tl;
      text_layout(rc, &tmp, inner_w, tmp.font_scale > 0 ? tmp.font_scale : 1, &tl);
      double y = t->ins_t;
      if (t->anchor == SL_ANCHOR_MIDDLE) y += (inner_h - tl.height) / 2;
      else if (t->anchor == SL_ANCHOR_BOTTOM) y += inner_h - tl.height;
      cairo_move_to(cr, t->ins_l + tl.paras[0].x, y);
      pango_cairo_show_layout(cr, tl.paras[0].layout);
      text_layout_free(&tl);
    }
    cairo_restore(cr);
    return;
  }
  double fscale = t->font_scale > 0 ? t->font_scale : 1;
  TextLayout tl;
  if (t->cols > 1 && inner_h > 4) {
    double cw = MAX((inner_w - (t->cols - 1) * t->col_gap) / t->cols, 1);
    text_layout(rc, t, cw, fscale, &tl);
    if (!rc->probe) {
      text_columns(cr, &tl, t->ins_l, t->ins_t, cw + t->col_gap, inner_h, rc->opts && rc->opts->part_text == t ? rc->opts->part_skip : NULL);
      text_layout_free(&tl);
      cairo_restore(cr);
      return;
    }
  } else text_layout(rc, t, inner_w, fscale, &tl);
  if (t->autofit == SL_AUTOFIT_SHRINK && tl.height > inner_h + 1 && inner_h > 4) {
    for (int i = 0; i < 8 && tl.height > inner_h + 1; i++) {
      fscale *= 0.9;
      text_layout_free(&tl);
      text_layout(rc, t, inner_w, fscale, &tl);
    }
  }
  double y = t->ins_t;
  if (t->anchor == SL_ANCHOR_MIDDLE) y += (inner_h - tl.height) / 2;
  else if (t->anchor == SL_ANCHOR_BOTTOM) y += inner_h - tl.height;
  double xoff = t->ins_l;
  if (t->anchor_ctr || !t->wrap) {
    double maxw = 0;
    for (int i = 0; i < tl.n; i++) {
      PangoRectangle log;
      pango_layout_get_extents(tl.paras[i].layout, NULL, &log);
      maxw = MAX(maxw, log.width / (double)PANGO_SCALE + tl.paras[i].x);
    }
    if (t->anchor_ctr) xoff += (inner_w - maxw) / 2;
    else if (!t->wrap && t->n_paras) {
      SlAlign al = t->paras[0].align;
      if (al == SL_ALIGN_CENTER) xoff += (inner_w - maxw) / 2;
      else if (al == SL_ALIGN_RIGHT) xoff += inner_w - maxw;
    }
  }
  for (int i = 0; i < tl.n; i++) {
    ParaLayout *pl = &tl.paras[i];
    y += pl->before;
    if (rc->probe == t) {
      if (rc->probe_len < 0) {
        SlRect r;
        if (layout_ink(pl->layout, &r)) emit_rect(rc, cr, xoff + pl->x + r.x, y + pl->dy + r.y, r.w, r.h, y + pl->dy + r.y + r.h);
      } else if (rc->probe_para == i) line_rects(rc, cr, pl->layout, rc->probe_start, rc->probe_len, xoff + pl->x, y + pl->dy);
    }
    if (rc->probe || (rc->opts && rc->opts->part_text == t && rc->opts->part_skip[i])) { y += pl->height + pl->after; continue; }
    if (rc->opts && rc->opts->hl_text == t && rc->opts->hl_para == i && rc->opts->hl_len > 0) {
      line_rects(rc, cr, pl->layout, rc->opts->hl_start, rc->opts->hl_len, xoff + pl->x, y + pl->dy);
      cairo_set_source_rgba(cr, 1, 0.82, 0.15, 0.55);
      cairo_fill(cr);
    }
    if (pl->bullet) {
      int base_text = pango_layout_get_baseline(pl->layout), base_bul = pango_layout_get_baseline(pl->bullet);
      cairo_move_to(cr, xoff + pl->bullet_x, y + pl->dy + (base_text - base_bul) / (double)PANGO_SCALE);
      pango_cairo_show_layout(cr, pl->bullet);
    }
    cairo_move_to(cr, xoff + pl->x, y + pl->dy);
    pango_cairo_show_layout(cr, pl->layout);
    y += pl->height + pl->after;
  }
  text_layout_free(&tl);
  cairo_restore(cr);
}

static PangoContext *make_context(cairo_t *cr) {
  PangoContext *ctx = pango_cairo_create_context(cr);
  cairo_font_options_t *fo = cairo_font_options_create();
  cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
  cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
  cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
  pango_cairo_context_set_font_options(ctx, fo);
  cairo_font_options_destroy(fo);
  pango_context_set_round_glyph_positions(ctx, FALSE);
  pango_cairo_context_set_shape_renderer(ctx, math_shape, NULL, NULL);
  return ctx;
}

static void shape_text(RCtx *rc, cairo_t *cr, const SlShape *sh, double w, double h) {
  double b[4];
  sl_shape_text_box(sh, w, h, b);
  cairo_save(cr);
  cairo_translate(cr, b[0], b[1]);
  if (sh->flip_v) {
    cairo_translate(cr, b[2] / 2, b[3] / 2);
    cairo_rotate(cr, G_PI);
    cairo_translate(cr, -b[2] / 2, -b[3] / 2);
  }
  draw_text(rc, cr, sh, sh->text, b[2], b[3]);
  cairo_restore(cr);
}

static void probe_shape(RCtx *rc, cairo_t *cr, const SlShape *sh, double x, double y, double w, double h) {
  cairo_save(cr);
  cairo_translate(cr, x + w / 2, y + h / 2);
  if (sh->rot != 0) cairo_rotate(cr, sh->rot * DEG);
  cairo_translate(cr, -w / 2, -h / 2);
  if (sh->kind == SL_SHAPE_GROUP) {
    if (sh->flip_h || sh->flip_v) {
      cairo_translate(cr, w / 2, h / 2);
      cairo_scale(cr, sh->flip_h ? -1 : 1, sh->flip_v ? -1 : 1);
      cairo_translate(cr, -w / 2, -h / 2);
    }
    double sx = sh->ch_w > 0 ? w / sh->ch_w : 1, sy = sh->ch_h > 0 ? h / sh->ch_h : 1;
    for (int i = 0; i < sh->n_children; i++) {
      const SlShape *c = sh->children[i];
      probe_shape(rc, cr, c, (c->x - sh->ch_x) * sx, (c->y - sh->ch_y) * sy, c->w * sx, c->h * sy);
    }
  } else if (sh->table) {
    const SlTable *t = sh->table;
    double *cx = g_new0(double, t->cols + 1), *ry = g_new0(double, t->rows + 1);
    sl_table_layout(rc->pres, t, cx, ry);
    for (int i = 0; i < t->rows * t->cols; i++) {
      const SlCell *c = &t->cells[i];
      int r = i / t->cols, k = i % t->cols;
      if (c->text != rc->probe) continue;
      cairo_translate(cr, cx[k], ry[r]);
      draw_text(rc, cr, NULL, c->text, cx[MIN(k + c->grid_span, t->cols)] - cx[k], ry[MIN(r + c->row_span, t->rows)] - ry[r]);
      break;
    }
    g_free(cx);
    g_free(ry);
  } else if (sh->text == rc->probe) shape_text(rc, cr, sh, w, h);
  cairo_restore(cr);
}

void sl_text_rects(SlPres *p, const SlShape *top, const SlText *t, int para, int start, int len, GArray *out) {
  if (!t || !top) return;
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
  cairo_t *cr = cairo_create(s);
  RCtx rc = {.ctx = make_context(cr), .pres = p, .scale = 1, .probe = t, .probe_para = para, .probe_start = start, .probe_len = len, .probe_out = out};
  probe_shape(&rc, cr, top, top->x, top->y, top->w, top->h);
  g_object_unref(rc.ctx);
  cairo_destroy(cr);
  cairo_surface_destroy(s);
}

double sl_text_height(SlPres *p, const SlText *t, double width) {
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
  cairo_t *cr = cairo_create(s);
  RCtx rc = {make_context(cr), p, NULL, 1};
  TextLayout tl;
  double inner = MAX(width - t->ins_l - t->ins_r, 1);
  text_layout(&rc, t, inner, t->font_scale > 0 ? t->font_scale : 1, &tl);
  double h = tl.height + t->ins_t + t->ins_b;
  text_layout_free(&tl);
  g_object_unref(rc.ctx);
  cairo_destroy(cr);
  cairo_surface_destroy(s);
  return h;
}

double sl_text_min_width(SlPres *p, const SlText *t) {
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
  cairo_t *cr = cairo_create(s);
  RCtx rc = {make_context(cr), p, NULL, 1};
  TextLayout tl;
  double w = 0;
  text_layout(&rc, t, 1, t->font_scale > 0 ? t->font_scale : 1, &tl);
  for (int i = 0; i < tl.n; i++) {
    PangoRectangle l;
    pango_layout_set_wrap(tl.paras[i].layout, PANGO_WRAP_WORD);
    pango_layout_set_width(tl.paras[i].layout, 0);
    pango_layout_get_extents(tl.paras[i].layout, NULL, &l);
    w = MAX(w, l.width / (double)PANGO_SCALE + tl.paras[i].x);
  }
  text_layout_free(&tl);
  g_object_unref(rc.ctx);
  cairo_destroy(cr);
  cairo_surface_destroy(s);
  return w;
}

void sl_text_fit(SlPres *p, SlText *t, double w, double h) {
  static const float steps[][2] = {{1, 0}, {.925f, .1f}, {.85f, .2f}, {.775f, .2f}, {.7f, .2f}, {.625f, .2f}, {.55f, .2f}, {.475f, .2f},
                                   {.4f, .2f}, {.325f, .2f}, {.25f, .2f}};
  if (t->vert) { double x = w; w = h; h = x; }
  for (guint i = 0; i < G_N_ELEMENTS(steps); i++) {
    t->font_scale = steps[i][0];
    t->spc_reduction = steps[i][1];
    if (sl_text_height(p, t, w) <= h + 1) return;
  }
}

void sl_table_layout(SlPres *p, const SlTable *t, double *cx, double *ry) {
  cx[0] = ry[0] = 0;
  for (int c = 0; c < t->cols; c++) cx[c + 1] = cx[c] + t->col_w[c];
  for (int r = 0; r < t->rows; r++) {
    double need = t->row_h[r];
    for (int c = 0; c < t->cols; c++) {
      const SlCell *cell = &t->cells[r * t->cols + c];
      if (cell->merged || !cell->text || cell->row_span > 1) continue;
      double cw = cx[MIN(c + cell->grid_span, t->cols)] - cx[c];
      if (cell->text->vert) continue;
      need = MAX(need, sl_text_height(p, cell->text, cw));
    }
    ry[r + 1] = ry[r] + need;
  }
}

static void draw_table(RCtx *rc, cairo_t *cr, const SlShape *sh) {
  const SlTable *t = sh->table;
  if (!t) return;
  double *cx = g_new0(double, t->cols + 1), *ry = g_new0(double, t->rows + 1);
  sl_table_layout(rc->pres, t, cx, ry);
  for (int pass = 0; pass < 3; pass++)
    for (int r = 0; r < t->rows; r++)
      for (int c = 0; c < t->cols; c++) {
        const SlCell *cell = &t->cells[r * t->cols + c];
        if (cell->merged) continue;
        double x0 = cx[c], y0 = ry[r];
        double x1 = cx[MIN(c + cell->grid_span, t->cols)], y1 = ry[MIN(r + cell->row_span, t->rows)];
        if (pass == 0) {
          cairo_matrix_t m;
          cairo_get_matrix(cr, &m);
          if (m.xy == 0 && m.yx == 0) cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
          cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
          fill_path(cr, rc->pres, &cell->fill, x0, y0, x1 - x0, y1 - y0, rc->scale);
          cairo_new_path(cr);
          cairo_set_antialias(cr, CAIRO_ANTIALIAS_DEFAULT);
        } else if (pass == 1 && cell->text && !(rc->opts && rc->opts->hide_text == cell->text)) {
          cairo_save(cr);
          cairo_translate(cr, x0, y0);
          draw_text(rc, cr, NULL, cell->text, x1 - x0, y1 - y0);
          cairo_restore(cr);
        } else if (pass == 2) {
          double seg[4][4] = {{x0, y0, x0, y1}, {x0, y0, x1, y0}, {x1, y0, x1, y1}, {x0, y1, x1, y1}};
          for (int b = 0; b < 4; b++) {
            const SlLine *l = &cell->border[b];
            if (l->fill.type == SL_FILL_NONE || l->width <= 0) continue;
            cairo_move_to(cr, seg[b][0], seg[b][1]);
            cairo_line_to(cr, seg[b][2], seg[b][3]);
            stroke_path(cr, l);
            cairo_new_path(cr);
          }
        }
      }
  g_free(cx);
  g_free(ry);
}

static void draw_shape(RCtx *rc, cairo_t *cr, const SlShape *sh, double x, double y, double w, double h);

static void draw_chart_placeholder(cairo_t *cr, double w, double h) {
  cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.08);
  round_rect(cr, 0, 0, w, h, MIN(w, h) * 0.04);
  cairo_fill(cr);
  double bw = w / 9, base = h * 0.85;
  double hs[] = {0.35, 0.6, 0.45, 0.75};
  cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.22);
  for (int i = 0; i < 4; i++) cairo_rectangle(cr, w * 0.18 + i * bw * 1.6, base - h * 0.7 * hs[i], bw, h * 0.7 * hs[i]);
  cairo_fill(cr);
}

static void blur_a8(guchar *d, int w, int h, int stride, int r) {
  int n = MAX(w, h);
  guchar *tmp = g_malloc(n);
  for (int pass = 0; pass < 3 && r > 0; pass++)
    for (int dir = 0; dir < 2; dir++) {
      int len = dir ? h : w, lines = dir ? w : h, step = dir ? stride : 1, line = dir ? 1 : stride;
      for (int l = 0; l < lines; l++) {
        guchar *p = d + (gsize)l * line;
        int sum = 0;
        for (int i = 0; i < len; i++) tmp[i] = p[(gsize)i * step];
        for (int i = 0; i <= r && i < len; i++) sum += tmp[i];
        for (int i = 0; i < len; i++) {
          p[(gsize)i * step] = sum / (2 * r + 1);
          if (i + r + 1 < len) sum += tmp[i + r + 1];
          if (i - r >= 0) sum -= tmp[i - r];
        }
      }
    }
  g_free(tmp);
}

static cairo_surface_t *silhouette(cairo_t *cr, const SlShape *sh, const SlGeom *g, double w, double h, double grow, double blur,
                                   double *x0, double *y0, double *px) {
  gboolean filled = sh->kind == SL_SHAPE_PIC ? sh->image != NULL : (sh->fill.type != SL_FILL_NONE || sh->bg_fill) && !sh->is_line;
  gboolean lined = sh->line.fill.type != SL_FILL_NONE && sh->line.width > 0;
  if (!filled && !lined) return NULL;
  cairo_matrix_t m, shift;
  cairo_get_matrix(cr, &m);
  double k = sqrt(fabs(m.xx * m.yy - m.xy * m.yx)), lw = (lined ? sh->line.width : 0) + 2 * MAX(grow, 0);
  if (k <= 0) return NULL;
  double ax = 1e9, ay = 1e9, bx = -1e9, by = -1e9;
  for (int i = 0; i < 4; i++) {
    double x = i & 1 ? w + lw : -lw, y = i & 2 ? h + lw : -lw;
    cairo_matrix_transform_point(&m, &x, &y);
    ax = MIN(ax, x); ay = MIN(ay, y); bx = MAX(bx, x); by = MAX(by, y);
  }
  double fine = cairo_surface_get_type(cairo_get_target(cr)) == CAIRO_SURFACE_TYPE_IMAGE ? 1 : 3;
  double q = MIN(fine, 900 * fine / MAX(MAX(bx - ax, by - ay), 1));
  int r = (int)round(CLAMP(blur * k * q / 4, 0, 120)), pad = r * 3 + 2;
  int iw = (int)ceil((bx - ax) * q) + 2 * pad, ih = (int)ceil((by - ay) * q) + 2 * pad;
  if (iw < 1 || ih < 1 || iw > 4000 || ih > 4000) return NULL;
  cairo_surface_t *a = cairo_image_surface_create(CAIRO_FORMAT_A8, iw, ih);
  cairo_t *c = cairo_create(a);
  cairo_matrix_init(&shift, q, 0, 0, q, pad - ax * q, pad - ay * q);
  cairo_matrix_multiply(&m, &m, &shift);
  cairo_set_matrix(c, &m);
  cairo_set_source_rgba(c, 0, 0, 0, 1);
  if (filled) {
    for (int i = 0; g && i < g->n_paths; i++) if (g->paths[i].fill) { custom_path(c, &g->paths[i], w, h); cairo_fill(c); }
    if (!g) { sl_shape_path(c, sh, w, h); cairo_fill(c); }
  }
  if (lw > 0 || grow < 0) {
    if (grow < 0) cairo_set_operator(c, CAIRO_OPERATOR_CLEAR);
    cairo_set_line_width(c, grow < 0 ? -2 * grow : lw);
    cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
    for (int i = 0; g && i < g->n_paths; i++) if (g->paths[i].stroke) custom_path(c, &g->paths[i], w, h);
    if (!g) sl_shape_path(c, sh, w, h);
    cairo_stroke(c);
  }
  cairo_destroy(c);
  cairo_surface_flush(a);
  blur_a8(cairo_image_surface_get_data(a), iw, ih, cairo_image_surface_get_stride(a), r);
  cairo_surface_mark_dirty(a);
  *px = 1 / q;
  *x0 = ax - pad / q;
  *y0 = ay - pad / q;
  return a;
}

static void paint_silhouette(cairo_t *cr, cairo_surface_t *a, double x, double y, double px, const SlColor *c) {
  cairo_save(cr);
  cairo_identity_matrix(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, px, px);
  if (c) set_color(cr, *c);
  cairo_mask_surface(cr, a, 0, 0);
  cairo_restore(cr);
  cairo_surface_destroy(a);
}

static void draw_shadow(RCtx *rc, cairo_t *cr, const SlShape *sh, const SlGeom *g, double w, double h) {
  const SlShadow *s = &sh->shadow;
  double x, y, px;
  cairo_surface_t *a;
  if (sh->glow > 0 && sh->glow_color.a > 0 && (a = silhouette(cr, sh, g, w, h, sh->glow / 2, sh->glow, &x, &y, &px)))
    paint_silhouette(cr, a, x, y, px, &sh->glow_color);
  if (!s->on || s->color.a <= 0 || !(a = silhouette(cr, sh, g, w, h, 0, s->blur, &x, &y, &px))) return;
  double dx = s->dist * cos(s->dir * DEG), dy = s->dist * sin(s->dir * DEG);
  if (s->turns) {
    double ang = sh->rot * DEG, tx = dx * cos(ang) - dy * sin(ang);
    dy = dx * sin(ang) + dy * cos(ang);
    dx = tx;
  }
  cairo_matrix_transform_distance(&rc->base, &dx, &dy);
  paint_silhouette(cr, a, x + dx, y + dy, px, &s->color);
}

static void draw_background(RCtx *rc, cairo_t *cr, const SlFill *bg, double w, double h);

static gboolean soft_begin(cairo_t *cr, const SlShape *sh) {
  if (sh->soft <= 0) return FALSE;
  cairo_push_group(cr);
  return TRUE;
}

static void soft_end(cairo_t *cr, const SlShape *sh, const SlGeom *g, double w, double h) {
  double x, y, px;
  cairo_surface_t *a = silhouette(cr, sh, g, w, h, -MIN(sh->soft / 2, MIN(w, h) / 4), sh->soft, &x, &y, &px);
  cairo_pop_group_to_source(cr);
  if (!a) { cairo_paint(cr); return; }
  cairo_pattern_t *mask = cairo_pattern_create_for_surface(a);
  cairo_matrix_t m;
  cairo_matrix_init(&m, 1 / px, 0, 0, 1 / px, -x / px, -y / px);
  cairo_pattern_set_matrix(mask, &m);
  cairo_save(cr);
  cairo_identity_matrix(cr);
  cairo_mask(cr, mask);
  cairo_restore(cr);
  cairo_pattern_destroy(mask);
  cairo_surface_destroy(a);
}

static void draw_group(RCtx *rc, cairo_t *cr, const SlShape *g, double w, double h) {
  double sx = g->ch_w > 0 ? w / g->ch_w : 1, sy = g->ch_h > 0 ? h / g->ch_h : 1;
  for (int i = 0; i < g->n_children; i++) {
    const SlShape *c = g->children[i];
    if (c->hidden) continue;
    draw_shape(rc, cr, c, (c->x - g->ch_x) * sx, (c->y - g->ch_y) * sy, c->w * sx, c->h * sy);
  }
}

static void draw_shape(RCtx *rc, cairo_t *cr, const SlShape *sh, double x, double y, double w, double h) {
  if (sh->hidden) return;
  cairo_save(cr);
  cairo_translate(cr, x + w / 2, y + h / 2);
  if (sh->rot != 0) cairo_rotate(cr, sh->rot * DEG);
  cairo_translate(cr, -w / 2, -h / 2);
  cairo_matrix_t unflipped;
  cairo_get_matrix(cr, &unflipped);
  if (sh->flip_h || sh->flip_v) {
    cairo_translate(cr, w / 2, h / 2);
    cairo_scale(cr, sh->flip_h ? -1 : 1, sh->flip_v ? -1 : 1);
    cairo_translate(cr, -w / 2, -h / 2);
  }
  switch (sh->kind) {
    case SL_SHAPE_GROUP:
      draw_group(rc, cr, sh, w, h);
      break;
    case SL_SHAPE_TABLE:
      cairo_set_matrix(cr, &unflipped);
      draw_table(rc, cr, sh);
      break;
    case SL_SHAPE_CHART:
      cairo_set_matrix(cr, &unflipped);
      if (sh->chart) {
        if (w > 4 && h > 4) od_chart_render(sh->chart->chart, cr, 0, 0, w, h);
      } else draw_chart_placeholder(cr, w, h);
      break;
    case SL_SHAPE_PIC: {
      cairo_new_path(cr);
      draw_shadow(rc, cr, sh, NULL, w, h);
      gboolean soft = soft_begin(cr, sh);
      if (sh->fill.type != SL_FILL_NONE) {
        sl_shape_path(cr, sh, w, h);
        fill_path(cr, rc->pres, &sh->fill, 0, 0, w, h, rc->scale);
        cairo_new_path(cr);
      }
      cairo_save(cr);
      gboolean clip = (sh->prst && strcmp(sh->prst, "rect")) || sh->geom || sh->geom_src || sl_corners_own(sh);
      if (clip) {
        sl_shape_path(cr, sh, w, h);
        cairo_clip(cr);
      }
      const char *img = sh->image_svg ? sh->image_svg : sh->image;
      if (img) draw_image_in(cr, rc->pres, img, sh->image_fx, 0, 0, w, h, sh->crop_l, sh->crop_t, sh->crop_r, sh->crop_b, sh->image_alpha, rc->scale);
      if (sh->image_svg && !sl_pres_media(rc->pres, sh->image_svg) && sh->image)
        draw_image_in(cr, rc->pres, sh->image, sh->image_fx, 0, 0, w, h, sh->crop_l, sh->crop_t, sh->crop_r, sh->crop_b, sh->image_alpha, rc->scale);
      cairo_restore(cr);
      if (rc->opts && rc->opts->edit_hints && !img && sh->ph == SL_PH_PIC) {
        cairo_rectangle(cr, 0, 0, w, h);
        cairo_set_source_rgba(cr, 0.5, 0.5, 0.5, 0.12);
        cairo_fill(cr);
      }
      if (sh->line.fill.type != SL_FILL_NONE) {
        cairo_new_path(cr);
        sl_shape_path(cr, sh, w, h);
        stroke_path(cr, &sh->line);
        cairo_new_path(cr);
      }
      if (soft) soft_end(cr, sh, NULL, w, h);
      break;
    }
    case SL_SHAPE_SP: {
      cairo_new_path(cr);
      SlGeom *own = sh->geom ? NULL : sl_geom_eval(sh, w, h, NULL);
      const SlGeom *g = sh->geom ? sh->geom : own;
      draw_shadow(rc, cr, sh, g, w, h);
      if (sh->bg_fill && !(sh->dirty & SL_DIRTY_FILL) && rc->bg && !sh->is_line) {
        cairo_save(cr);
        sl_shape_path(cr, sh, w, h);
        cairo_clip(cr);
        cairo_set_matrix(cr, &rc->base);
        draw_background(rc, cr, rc->bg, rc->pres->width, rc->pres->height);
        cairo_restore(cr);
      }
      gboolean soft = soft_begin(cr, sh);
      for (int i = 0; g && i < g->n_paths; i++) {
        const SlPath *p = &g->paths[i];
        custom_path(cr, p, w, h);
        if (p->fill && !sh->is_line) {
          fill_path(cr, rc->pres, &sh->fill, 0, 0, w, h, rc->scale);
          if (p->shade && sh->fill.type != SL_FILL_NONE) {
            double v = p->shade > 0 ? 1 : 0;
            cairo_set_source_rgba(cr, v, v, v, ABS(p->shade) / 100.0);
            cairo_fill_preserve(cr);
          }
        }
        if (p->stroke) stroke_path(cr, &sh->line);
        cairo_new_path(cr);
      }
      if (!g) {
        cairo_rectangle(cr, 0, 0, w, h);
        fill_path(cr, rc->pres, &sh->fill, 0, 0, w, h, rc->scale);
        stroke_path(cr, &sh->line);
        cairo_new_path(cr);
      }
      if (soft) soft_end(cr, sh, g, w, h);
      sl_geom_free(own);
      if (sh->is_line && (sh->line.head || sh->line.tail) && sh->line.fill.type != SL_FILL_NONE) {
        SlColor c = sh->line.fill.type == SL_FILL_GRAD && sh->line.fill.n_stops ? sh->line.fill.stops[0].c : sh->line.fill.color;
        const char *p = sh->prst ? sh->prst : "line";
        double hx = 0, hy = 0, hdx = -1, hdy = 0, tx = w, ty = h, tdx = 1, tdy = 0;
        if (g_str_has_prefix(p, "bentConnector3") || g_str_has_prefix(p, "bentConnector4") || g_str_has_prefix(p, "bentConnector5")) {
          hdx = -1; hdy = 0; tdx = 1; tdy = 0;
        } else if (!strcmp(p, "bentConnector2")) {
          hdx = -1; hdy = 0; tdx = 0; tdy = 1;
        } else if (g_str_has_prefix(p, "curvedConnector")) {
          hdx = -1; hdy = 0; tdx = 1; tdy = 0;
        } else {
          hdx = -w; hdy = -h; tdx = w; tdy = h;
        }
        draw_arrow(cr, sh->line.head, sh->line.head_size, hx, hy, hdx, hdy, sh->line.width, c);
        draw_arrow(cr, sh->line.tail, sh->line.tail_size, tx, ty, tdx, tdy, sh->line.width, c);
      }
      if (sh->fill.type == SL_FILL_NONE && sh->line.fill.type == SL_FILL_NONE && rc->opts && rc->opts->edit_hints &&
          sh->ph != SL_PH_NONE && text_empty(sh->text)) {
        cairo_set_matrix(cr, &unflipped);
        cairo_rectangle(cr, 0, 0, w, h);
        double one = 1, zero = 0;
        cairo_device_to_user_distance(cr, &one, &zero);
        double d[] = {4 * one, 3 * one};
        cairo_set_dash(cr, d, 2, 0);
        cairo_set_line_width(cr, one);
        cairo_set_source_rgba(cr, 0.55, 0.55, 0.55, 0.9);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0);
      }
      if (sh->text && !(rc->opts && rc->opts->hide_text == sh->text)) {
        cairo_set_matrix(cr, &unflipped);
        if (sh->ph == SL_PH_PIC && text_empty(sh->text)) { if (rc->opts && rc->opts->edit_hints) picture_hint(rc, cr, w, h); }
        else shape_text(rc, cr, sh, w, h);
      }
      break;
    }
    default:
      break;
  }
  cairo_restore(cr);
}

static void draw_background(RCtx *rc, cairo_t *cr, const SlFill *bg, double w, double h) {
  cairo_rectangle(cr, 0, 0, w, h);
  if (bg->type == SL_FILL_NONE) cairo_set_source_rgb(cr, 1, 1, 1), cairo_fill_preserve(cr);
  else {
    if (bg->type == SL_FILL_IMAGE || (bg->type == SL_FILL_SOLID && bg->color.a < 1)) {
      cairo_set_source_rgb(cr, 1, 1, 1);
      cairo_fill_preserve(cr);
    }
    fill_path(cr, rc->pres, bg, 0, 0, w, h, rc->scale);
  }
  cairo_new_path(cr);
}

void sl_render_shape(cairo_t *cr, SlPres *p, SlSlide *s, const SlShape *sh, double scale, const SlRenderOpts *opts) {
  cairo_save(cr);
  cairo_scale(cr, scale, scale);
  RCtx rc = {.ctx = make_context(cr), .pres = p, .opts = opts, .scale = scale, .bg = &s->bg};
  cairo_get_matrix(cr, &rc.base);
  cache_of(p)->clock++;
  draw_shape(&rc, cr, sh, sh->x, sh->y, sh->w, sh->h);
  g_object_unref(rc.ctx);
  cairo_restore(cr);
}

void sl_render_slide(cairo_t *cr, SlPres *p, SlSlide *s, double scale, const SlRenderOpts *opts) {
  cairo_save(cr);
  cairo_scale(cr, scale, scale);
  cairo_rectangle(cr, 0, 0, p->width, p->height);
  cairo_clip(cr);
  RCtx rc = {.ctx = make_context(cr), .pres = p, .opts = opts, .scale = scale, .bg = &s->bg};
  cairo_get_matrix(cr, &rc.base);
  ImgCache *c = cache_of(p);
  c->clock++;
  draw_background(&rc, cr, &s->bg, p->width, p->height);
  if (s->layer)
    for (int i = 0; i < s->layer->n_shapes; i++) {
      const SlShape *sh = s->layer->shapes[i];
      draw_shape(&rc, cr, sh, sh->x, sh->y, sh->w, sh->h);
    }
  for (int i = 0; i < s->n_shapes; i++) {
    const SlShape *sh = s->shapes[i];
    draw_shape(&rc, cr, sh, sh->x, sh->y, sh->w, sh->h);
  }
  g_object_unref(rc.ctx);
  cairo_restore(cr);
}

cairo_surface_t *sl_render_surface(SlPres *p, SlSlide *s, int width_px, const SlRenderOpts *opts) {
  double scale = width_px / p->width;
  int h = MAX(1, (int)(p->height * scale + 0.5));
  cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, MAX(width_px, 1), h);
  cairo_t *cr = cairo_create(surf);
  cairo_set_source_rgb(cr, 1, 1, 1);
  cairo_paint(cr);
  sl_render_slide(cr, p, s, scale, opts);
  cairo_destroy(cr);
  return surf;
}
