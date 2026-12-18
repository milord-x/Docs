#include "fx.h"
#include <math.h>
#include <string.h>

void sl_paint_surface(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, double alpha) {
  int sw = cairo_image_surface_get_width(s);
  if (alpha <= 0 || sw < 1) return;
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, w / sw, w / sw);
  cairo_set_source_surface(cr, s, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), fabs(w - sw) < 0.5 ? CAIRO_FILTER_NEAREST : w > sw * .55 ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_GOOD);
  cairo_rectangle(cr, 0, 0, sw, cairo_image_surface_get_height(s));
  cairo_clip(cr);
  if (alpha >= 1) cairo_paint(cr); else cairo_paint_with_alpha(cr, alpha);
  cairo_restore(cr);
}

static void mask_surface(cairo_t *cr, cairo_surface_t *s, double x, double y, double w, cairo_pattern_t *m) {
  double k = cairo_image_surface_get_width(s) / MAX(w, 1e-6);
  cairo_matrix_t mx;
  cairo_matrix_init(&mx, k, 0, 0, k, -x * k, -y * k);
  cairo_set_source_surface(cr, s, 0, 0);
  cairo_pattern_set_matrix(cairo_get_source(cr), &mx);
  cairo_pattern_set_filter(cairo_get_source(cr), fabs(k - 1) < 1e-3 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_BILINEAR);
  cairo_mask(cr, m);
}

static guint hash2(guint a, guint b) {
  guint h = a * 374761393u + b * 668265263u + 0x9e3779b9u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

static cairo_pattern_t *cells(int nx, int ny, double x, double y, double w, double h, double t, gboolean out, int soft) {
  nx = CLAMP(nx, 1, 400);
  ny = CLAMP(ny, 1, 400);
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, nx, ny);
  guchar *d = cairo_image_surface_get_data(s);
  int st = cairo_image_surface_get_stride(s);
  for (int j = 0; j < ny; j++)
    for (int i = 0; i < nx; i++) {
      int at = hash2(i + 1, j + 7) % 1000, v = (int)((t * (1000 + soft) - at) * 255 / MAX(soft, 1));
      v = CLAMP(v, 0, 255);
      d[j * st + i] = out ? 255 - v : v;
    }
  cairo_surface_mark_dirty(s);
  cairo_pattern_t *p = cairo_pattern_create_for_surface(s);
  cairo_surface_destroy(s);
  cairo_pattern_set_filter(p, CAIRO_FILTER_NEAREST);
  cairo_pattern_set_extend(p, CAIRO_EXTEND_PAD);
  cairo_matrix_t m;
  cairo_matrix_init(&m, nx / w, 0, 0, ny / h, -x * nx / w, -y * ny / h);
  cairo_pattern_set_matrix(p, &m);
  return p;
}

static void path_of(cairo_t *cr, const SlFx *fx, double x, double y, double w, double h, double t) {
  double cx = x + w / 2, cy = y + h / 2, k = fx->in ? 1 - t : t;
  switch (fx->kind) {
    case SL_FX_SPLIT:
      if (fx->horz) cairo_rectangle(cr, x, cy - h * k / 2, w, h * k);
      else cairo_rectangle(cr, cx - w * k / 2, y, w * k, h);
      break;
    case SL_FX_BOX: cairo_rectangle(cr, cx - w * k / 2, cy - h * k / 2, w * k, h * k); break;
    case SL_FX_CIRCLE:
      if (k <= 0) break;
      cairo_save(cr);
      cairo_translate(cr, cx, cy);
      cairo_scale(cr, w / 2 * G_SQRT2, h / 2 * G_SQRT2);
      cairo_new_sub_path(cr);
      cairo_arc(cr, 0, 0, k, 0, 2 * G_PI);
      cairo_close_path(cr);
      cairo_restore(cr);
      break;
    case SL_FX_DIAMOND:
      cairo_move_to(cr, cx, cy - h * k);
      cairo_line_to(cr, cx + w * k, cy);
      cairo_line_to(cr, cx, cy + h * k);
      cairo_line_to(cr, cx - w * k, cy);
      cairo_close_path(cr);
      break;
    case SL_FX_PLUS: {
      double a = w * k / 2, b = h * k / 2;
      if (k >= 1) { cairo_rectangle(cr, x, y, w, h); break; }
      const double p[12][2] = {{cx - a, y}, {cx + a, y}, {cx + a, cy - b}, {x + w, cy - b}, {x + w, cy + b}, {cx + a, cy + b}, {cx + a, y + h}, {cx - a, y + h},
                               {cx - a, cy + b}, {x, cy + b}, {x, cy - b}, {cx - a, cy - b}};
      if (k <= 0) break;
      for (int i = 0; i < 12; i++) cairo_line_to(cr, p[i][0], p[i][1]);
      cairo_close_path(cr);
      break;
    }
    case SL_FX_BLINDS:
      for (int i = 0; i < 6; i++)
        if (fx->horz) cairo_rectangle(cr, x, y + h * i / 6, w, h / 6 * t);
        else cairo_rectangle(cr, x + w * i / 6, y, w / 6 * t, h);
      break;
    case SL_FX_COMB:
      for (int i = 0; i < 10; i++)
        if (fx->horz) cairo_rectangle(cr, i & 1 ? x + w * (1 - t) : x, y + h * i / 10, w * t, h / 10);
        else cairo_rectangle(cr, x + w * i / 10, i & 1 ? y + h * (1 - t) : y, w / 10, h * t);
      break;
    case SL_FX_CHECKER: {
      int rows = 8, cols = 4;
      double len = fx->horz ? w : h, wide = fx->horz ? h : w, p = len / cols;
      for (int r = 0; r < rows; r++)
        for (int c = -1; c < cols; c++) {
          double a = c * p + (r & 1 ? p / 2 : 0), b = MIN(a + p * t, len);
          if (c < 0 && !(r & 1)) continue;
          a = MAX(a, 0);
          if (b <= a) continue;
          if (fx->horz) cairo_rectangle(cr, x + a, y + wide * r / rows, b - a, wide / rows);
          else cairo_rectangle(cr, x + wide * r / rows, y + a, wide / rows, b - a);
        }
      break;
    }
    case SL_FX_STRIPS: {
      int n = 16;
      for (int i = 0; i < n; i++) {
        double k2 = CLAMP(2 * t - (i + .5) / n, 0, 1), ry = fx->dy >= 0 ? y + h * i / n : y + h * (n - 1 - i) / n;
        if (t >= 1) k2 = 1;
        if (k2 > 0) cairo_rectangle(cr, fx->dx >= 0 ? x : x + w * (1 - k2), ry, w * k2, h / n);
      }
      break;
    }
    case SL_FX_WEDGE: case SL_FX_WHEEL: {
      if (t >= 1) { cairo_rectangle(cr, x, y, w, h); break; }
      if (t <= 0) break;
      double r = hypot(w, h);
      int n = fx->kind == SL_FX_WEDGE ? 1 : MAX(fx->n, 1);
      for (int i = 0; i < n; i++) {
        double a0 = -G_PI / 2 + 2 * G_PI * i / n, a1 = a0 + 2 * G_PI / n * t;
        if (fx->kind == SL_FX_WEDGE) { a0 = -G_PI / 2 - G_PI * t; a1 = -G_PI / 2 + G_PI * t; }
        else if (fx->in) { a1 = a0; a0 = a1 - 2 * G_PI / n * t; }
        cairo_move_to(cr, cx, cy);
        cairo_arc(cr, cx, cy, r, a0, a1);
        cairo_close_path(cr);
      }
      break;
    }
    default: cairo_rectangle(cr, x, y, w, h);
  }
}

cairo_pattern_t *sl_fx_clip(cairo_t *cr, const SlFx *fx, gboolean out, double x, double y, double w, double h, double t, double *sx, double *sy) {
  *sx = *sy = 0;
  if (w <= 0 || h <= 0) return NULL;
  if (!out && t >= 1) return NULL;
  switch (fx->kind) {
    case SL_FX_NONE: return NULL;
    case SL_FX_FADE: return cairo_pattern_create_rgba(0, 0, 0, out ? 1 - t : t);
    case SL_FX_SLIDE: {
      double k = out ? t : 1 - t;
      cairo_rectangle(cr, x, y, w, h);
      cairo_clip(cr);
      *sx = -fx->dx * k * w;
      *sy = -fx->dy * k * h;
      return NULL;
    }
    case SL_FX_WIPE: {
      double dx = fx->dx, dy = dx ? 0 : fx->dy ? fx->dy : 1, len = fabs(dx) * w + fabs(dy) * h, soft = len * 0.12, x0 = dx < 0 ? x + w : x, y0 = dy < 0 ? y + h : y, d = t * (len + soft);
      cairo_pattern_t *m = cairo_pattern_create_linear(x0 + dx * (d - soft), y0 + dy * (d - soft), x0 + dx * d, y0 + dy * d);
      cairo_pattern_add_color_stop_rgba(m, 0, 0, 0, 0, out ? 0 : 1);
      cairo_pattern_add_color_stop_rgba(m, 1, 0, 0, 0, out ? 1 : 0);
      return m;
    }
    case SL_FX_DISSOLVE: {
      double cell = MAX(MAX(w, h) / 72, 3);
      return cells((int)ceil(w / cell), (int)ceil(h / cell), x, y, w, h, t, out, 1);
    }
    case SL_FX_BARS: {
      int n = (int)CLAMP((fx->horz ? h : w) / 6, 12, 160);
      return cells(fx->horz ? 1 : n, fx->horz ? n : 1, x, y, w, h, t, out, 1);
    }
    default: break;
  }
  gboolean inside = fx->kind == SL_FX_SPLIT || fx->kind == SL_FX_BOX || fx->kind == SL_FX_CIRCLE || fx->kind == SL_FX_DIAMOND || fx->kind == SL_FX_PLUS;
  gboolean outer = out != (inside && fx->in);
  cairo_new_path(cr);
  if (outer) cairo_rectangle(cr, x - w * 2, y - h * 2, w * 5, h * 5);
  path_of(cr, fx, x, y, w, h, t);
  cairo_set_fill_rule(cr, outer ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
  cairo_clip(cr);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
  return NULL;
}

typedef struct { cairo_surface_t *s; guint32 *d; int w, h, stride; } Canvas;

static void turned(Canvas *c, cairo_surface_t *src, double x0, double h0, double x1, double h1, double u0, double u1, double light) {
  if (x1 - x0 < 1e-4) return;
  int sw = cairo_image_surface_get_width(src), sh = cairo_image_surface_get_height(src), sst = cairo_image_surface_get_stride(src) / 4;
  const guint32 *sd = (const guint32 *)cairo_image_surface_get_data(src);
  int a = MAX(0, (int)ceil(x0 * c->w - .5)), b = MIN(c->w, (int)ceil(x1 * c->w - .5)), n = b - a;
  if (n <= 0 || !sd) return;
  int *u = g_new(int, n);
  float *top = g_new(float, n), *vs = g_new(float, n);
  for (int i = 0; i < n; i++) {
    double s = ((a + i + .5) / c->w - x0) / (x1 - x0), hh = h0 + (h1 - h0) * s, k = (u0 * h0 * (1 - s) + u1 * h1 * s) / hh;
    u[i] = CLAMP((int)(k * sw), 0, sw - 1);
    top[i] = (float)((.5 - hh) * c->h);
    vs[i] = (float)(sh / (2 * hh * c->h));
  }
  guint l = (guint)CLAMP(light * 256, 0, 256);
  for (int y = 0; y < c->h; y++) {
    guint32 *o = c->d + (gsize)y * c->stride + a;
    for (int i = 0; i < n; i++) {
      float v = (y + .5f - top[i]) * vs[i];
      if (v < 0 || v >= sh) continue;
      guint32 p = sd[(gsize)(int)v * sst + u[i]];
      o[i] = l >= 256 ? p | 0xff000000 : 0xff000000 | (((p & 0xff00ff) * l >> 8) & 0xff00ff) | (((p & 0xff00) * l >> 8) & 0xff00);
    }
  }
  g_free(u);
  g_free(top);
  g_free(vs);
}

static void canvas_open(Canvas *c, cairo_surface_t *like) {
  c->w = cairo_image_surface_get_width(like);
  c->h = cairo_image_surface_get_height(like);
  c->s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, c->w, c->h);
  c->d = (guint32 *)cairo_image_surface_get_data(c->s);
  c->stride = cairo_image_surface_get_stride(c->s) / 4;
}

static void wall(double ang, double *x0, double *h0, double *x1, double *h1, double zoff) {
  const double eye = 1.6;
  double s = sin(ang) * .5, co = cos(ang) * .5;
  double z0 = eye + zoff - s, z1 = eye + zoff + s;
  *x0 = .5 - co * eye / z0;
  *x1 = .5 + co * eye / z1;
  *h0 = .5 * eye / z0;
  *h1 = .5 * eye / z1;
}

static void perspective(cairo_t *cr, const SlTransition *tr, cairo_surface_t *from, cairo_surface_t *to, double x, double y, double w, double t) {
  Canvas c;
  if (cairo_image_surface_get_format(from) == CAIRO_FORMAT_INVALID || cairo_image_surface_get_width(from) != cairo_image_surface_get_width(to)) {
    sl_paint_surface(cr, to, x, y, w, t);
    return;
  }
  cairo_surface_flush(from);
  cairo_surface_flush(to);
  canvas_open(&c, to);
  double x0, h0, x1, h1;
  int dir = tr->dx > 0 ? 1 : -1;
  switch (tr->type) {
    case SL_TR_FLIP: {
      double ang = t * G_PI;
      gboolean front = ang < G_PI / 2;
      wall((front ? ang : ang - G_PI) * -dir, &x0, &h0, &x1, &h1, .35 * sin(t * G_PI));
      turned(&c, front ? from : to, x0, h0, x1, h1, 0, 1, .55 + .45 * fabs(cos(ang)));
      break;
    }
    case SL_TR_CUBE: case SL_TR_BOX: {
      double ang = t * G_PI / 2, in = tr->type == SL_TR_BOX ? -1 : 1, eye = 1.6;
      for (int i = 0; i < 2; i++) {
        cairo_surface_t *s = i ? to : from;
        double a = (i ? ang - G_PI / 2 : ang) * dir, ca = cos(a), sa = sin(a), px[2], ph[2];
        for (int k = 0; k < 2; k++) {
          double lx = k ? .5 : -.5, X = lx * ca + .5 * sa * in, Z = .5 - (in * .5 * ca - lx * sa) * in;
          if (in < 0) { X = lx * ca - .5 * sa; Z = -.5 + .5 * ca + lx * sa; Z = -Z * .5; }
          double z = MAX(eye + Z, .4);
          px[k] = .5 + X * eye / z;
          ph[k] = .5 * eye / z;
        }
        turned(&c, s, px[0], ph[0], px[1], ph[1], 0, 1, .5 + .5 * fabs(ca));
      }
      break;
    }
    case SL_TR_DOORS: case SL_TR_WINDOW: {
      double k = .75 + .25 * t, ang = t * G_PI / 2, eye = 1.6;
      turned(&c, to, .5 - k / 2, k / 2, .5 + k / 2, k / 2, 0, 1, .3 + .7 * t);
      double s = tr->type == SL_TR_DOORS ? -1 : 1, z = MAX(eye + s * sin(ang) * .5, .3);
      double hx = .5 * eye / z;
      double ix = .5 * cos(ang);
      double lx = .5 + (-.5 + ix) * eye / z, rx = .5 + (.5 - ix) * eye / z;
      turned(&c, from, 0, .5, MAX(lx, 0), hx, 0, .5, 1 - .5 * t);
      turned(&c, from, MIN(rx, 1), hx, 1, .5, .5, 1, 1 - .5 * t);
      break;
    }
    default: {
      double dip = .18 * sin(t * G_PI), k = 1 - dip, step = k + .06 * sin(t * G_PI), o = t * step * dir;
      turned(&c, from, .5 - k / 2 + o, k / 2, .5 + k / 2 + o, k / 2, 0, 1, 1 - .4 * t);
      turned(&c, to, .5 - k / 2 + o - dir * step, k / 2, .5 + k / 2 + o - dir * step, k / 2, 0, 1, .6 + .4 * t);
    }
  }
  cairo_surface_mark_dirty(c.s);
  sl_paint_surface(cr, c.s, x, y, w, 1);
  cairo_surface_destroy(c.s);
}

static gboolean fx_of(const SlTransition *tr, SlFx *fx) {
  static const struct { SlTransType t; SlFxKind k; } map[] = {
    {SL_TR_WIPE, SL_FX_WIPE}, {SL_TR_SPLIT, SL_FX_SPLIT}, {SL_TR_ZOOM, SL_FX_BOX}, {SL_TR_CIRCLE, SL_FX_CIRCLE}, {SL_TR_DIAMOND, SL_FX_DIAMOND}, {SL_TR_PLUS, SL_FX_PLUS},
    {SL_TR_WEDGE, SL_FX_WEDGE}, {SL_TR_WHEEL, SL_FX_WHEEL}, {SL_TR_BLINDS, SL_FX_BLINDS}, {SL_TR_CHECKER, SL_FX_CHECKER}, {SL_TR_DISSOLVE, SL_FX_DISSOLVE},
    {SL_TR_BARS, SL_FX_BARS}, {SL_TR_STRIPS, SL_FX_STRIPS}, {SL_TR_VORTEX, SL_FX_DISSOLVE},
  };
  for (guint i = 0; i < G_N_ELEMENTS(map); i++) {
    if (map[i].t != tr->type) continue;
    *fx = (SlFx){.kind = map[i].k, .dx = tr->dx, .dy = tr->dy, .in = !tr->out, .horz = tr->horz, .n = tr->n};
    if (fx->kind == SL_FX_WIPE || fx->kind == SL_FX_STRIPS) fx->in = FALSE;
    return TRUE;
  }
  return FALSE;
}

void sl_transition_draw(cairo_t *cr, const SlTransition *tr, cairo_surface_t *from, cairo_surface_t *to, double x, double y, double w, double h, double t) {
  SlTransition r = *tr;
  SlFx fx = {0};
  if (r.type == SL_TR_RANDOM) {
    static const SlTransType pick[] = {SL_TR_PUSH, SL_TR_WIPE, SL_TR_SPLIT, SL_TR_COVER, SL_TR_WHEEL, SL_TR_BLINDS, SL_TR_STRIPS, SL_TR_CIRCLE};
    r.type = pick[(guint)r.ms % G_N_ELEMENTS(pick)];
    r.dx = -1; r.dy = r.type == SL_TR_STRIPS ? 1 : 0; r.out = TRUE; r.n = 4;
  }
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  double sx, sy;
  if (fx_of(&r, &fx)) {
    sl_paint_surface(cr, from, x, y, w, 1);
    cairo_pattern_t *m = sl_fx_clip(cr, &fx, FALSE, x, y, w, h, t, &sx, &sy);
    if (m) {
      mask_surface(cr, to, x, y, w, m);
      cairo_pattern_destroy(m);
    } else sl_paint_surface(cr, to, x, y, w, 1);
    cairo_restore(cr);
    return;
  }
  switch (r.type) {
    case SL_TR_FADE_BLACK: case SL_TR_FLASH: {
      double v = r.type == SL_TR_FLASH;
      cairo_set_source_rgb(cr, v, v, v);
      cairo_paint(cr);
      if (t < 0.5) sl_paint_surface(cr, from, x, y, w, 1 - t * 2);
      else sl_paint_surface(cr, to, x, y, w, t * 2 - 1);
      break;
    }
    case SL_TR_PUSH:
      sl_paint_surface(cr, from, x + r.dx * t * w, y + r.dy * t * h, w, 1);
      sl_paint_surface(cr, to, x + r.dx * (t - 1) * w, y + r.dy * (t - 1) * h, w, 1);
      break;
    case SL_TR_COVER: case SL_TR_PULL: {
      gboolean cover = r.type == SL_TR_COVER;
      double k = cover ? t - 1 : t, ox = x + r.dx * k * w, oy = y + r.dy * k * h;
      sl_paint_surface(cr, cover ? from : to, x, y, w, 1);
      for (int i = 4; i > 0; i--) {
        cairo_rectangle(cr, ox - i * 2, oy - i * 2, w + i * 4, h + i * 4);
        cairo_set_source_rgba(cr, 0, 0, 0, .06 * (1 - fabs(k) * .3));
        cairo_fill(cr);
      }
      sl_paint_surface(cr, cover ? to : from, ox, oy, w, 1);
      break;
    }
    case SL_TR_COMB:
      sl_paint_surface(cr, from, x, y, w, 1);
      for (int i = 0; i < 10; i++) {
        double s = i & 1 ? 1 : -1;
        cairo_save(cr);
        if (r.horz) cairo_rectangle(cr, x, y + h * i / 10, w, h / 10); else cairo_rectangle(cr, x + w * i / 10, y, w / 10, h);
        cairo_clip(cr);
        sl_paint_surface(cr, to, x + (r.horz ? s * (1 - t) * w : 0), y + (r.horz ? 0 : s * (1 - t) * h), w, 1);
        cairo_restore(cr);
      }
      break;
    case SL_TR_NEWS:
      sl_paint_surface(cr, from, x, y, w, 1);
      cairo_translate(cr, x + w / 2, y + h / 2);
      cairo_rotate(cr, (t - 1) * 4 * G_PI);
      cairo_scale(cr, MAX(t, .01), MAX(t, .01));
      sl_paint_surface(cr, to, -w / 2, -h / 2, w, 1);
      break;
    case SL_TR_ZOOM_THROUGH: {
      double a = 1 + t * 1.5, b = .6 + .4 * t;
      cairo_set_source_rgb(cr, 0, 0, 0);
      cairo_paint(cr);
      sl_paint_surface(cr, to, x + w * (1 - b) / 2, y + h * (1 - b) / 2, w * b, 1);
      sl_paint_surface(cr, from, x + w * (1 - a) / 2, y + h * (1 - a) / 2, w * a, CLAMP(1 - t * 1.6, 0, 1));
      break;
    }
    case SL_TR_REVEAL: {
      double d = r.dx ? r.dx : -1;
      cairo_set_source_rgb(cr, 0, 0, 0);
      cairo_paint(cr);
      if (t < .5) sl_paint_surface(cr, from, x + d * t * w * .08, y, w, 1 - t * 2);
      else sl_paint_surface(cr, to, x + d * (t - 1) * w * .08, y, w, t * 2 - 1);
      break;
    }
    case SL_TR_RIPPLE: {
      sl_paint_surface(cr, from, x, y, w, 1);
      double rr = hypot(w, h) / 2, d = t * rr * 1.4;
      const double q = 12;
      cairo_surface_t *ring = cairo_image_surface_create(CAIRO_FORMAT_A8, (int)(w / q) + 2, (int)(h / q) + 2);
      cairo_t *rc = cairo_create(ring);
      cairo_scale(rc, 1 / q, 1 / q);
      cairo_pattern_t *g = cairo_pattern_create_radial(w / 2, h / 2, MAX(d - rr * .4, 0), w / 2, h / 2, d + .01);
      cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, 1);
      cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, 0);
      cairo_set_source(rc, g);
      cairo_paint(rc);
      cairo_pattern_destroy(g);
      cairo_destroy(rc);
      cairo_pattern_t *m = cairo_pattern_create_for_surface(ring);
      cairo_surface_destroy(ring);
      cairo_matrix_t mx;
      cairo_matrix_init(&mx, 1 / q, 0, 0, 1 / q, -x / q, -y / q);
      cairo_pattern_set_matrix(m, &mx);
      cairo_pattern_set_extend(m, CAIRO_EXTEND_PAD);
      cairo_pattern_set_filter(m, CAIRO_FILTER_BILINEAR);
      mask_surface(cr, to, x, y, w, m);
      cairo_pattern_destroy(m);
      break;
    }
    case SL_TR_FALL: {
      sl_paint_surface(cr, to, x, y, w, 1);
      double k = t * t;
      cairo_translate(cr, x + w / 2, y + h);
      cairo_transform(cr, &(cairo_matrix_t){1 + k * .3, 0, 0, MAX(1 - k, .001), 0, 0});
      sl_paint_surface(cr, from, -w / 2, -h, w, CLAMP(2.4 - 2.4 * t, 0, 1));
      break;
    }
    case SL_TR_PEEL: {
      double e = x + w * (1 - t) * 1.12 - w * .06, b = w * .16;
      sl_paint_surface(cr, to, x, y, w, 1);
      cairo_save(cr);
      cairo_rectangle(cr, x, y, MAX(e - x, 0), h);
      cairo_clip(cr);
      sl_paint_surface(cr, from, x, y, w, 1);
      cairo_restore(cr);
      cairo_pattern_t *g = cairo_pattern_create_linear(e - b, 0, e + b * .5, 0);
      cairo_pattern_add_color_stop_rgba(g, 0, 0, 0, 0, 0);
      cairo_pattern_add_color_stop_rgba(g, .45, 1, 1, 1, .35);
      cairo_pattern_add_color_stop_rgba(g, .66, .75, .75, .75, .9);
      cairo_pattern_add_color_stop_rgba(g, .67, 0, 0, 0, .35);
      cairo_pattern_add_color_stop_rgba(g, 1, 0, 0, 0, 0);
      cairo_rectangle(cr, e - b, y, b * 1.5, h);
      cairo_set_source(cr, g);
      cairo_fill(cr);
      cairo_pattern_destroy(g);
      break;
    }
    case SL_TR_FLIP: case SL_TR_CUBE: case SL_TR_BOX: case SL_TR_DOORS: case SL_TR_WINDOW: case SL_TR_GALLERY:
      perspective(cr, &r, from, to, x, y, w, t);
      break;
    default:
      sl_paint_surface(cr, from, x, y, w, 1);
      sl_paint_surface(cr, to, x, y, w, t);
  }
  cairo_restore(cr);
}
