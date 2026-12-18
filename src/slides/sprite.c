#include "sprite.h"
#include <math.h>
#include <string.h>

#define MAX_SIDE 8000

void sl_sprite_clear(SlSprite *sp) {
  if (sp->s) cairo_surface_destroy(sp->s);
  memset(sp, 0, sizeof *sp);
}

static gboolean ink(cairo_surface_t *s, cairo_rectangle_int_t *r) {
  int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s) / 4;
  const guint32 *d = (const guint32 *)cairo_image_surface_get_data(s);
  int x0 = w, x1 = -1, y0 = -1, y1 = -1;
  for (int y = 0; y < h; y++) {
    const guint32 *q = d + (gsize)y * st;
    int a = 0, b = w - 1;
    while (a < w && !q[a]) a++;
    if (a == w) continue;
    while (!q[b]) b--;
    if (y0 < 0) y0 = y;
    y1 = y;
    x0 = MIN(x0, a);
    x1 = MAX(x1, b);
  }
  if (x1 < 0) return FALSE;
  *r = (cairo_rectangle_int_t){x0, y0, x1 - x0 + 1, y1 - y0 + 1};
  return TRUE;
}

static double effects(const SlShape *sh, int depth) {
  double m = MAX(sh->line.width * 4, MAX(sh->glow, sh->soft));
  m = MAX(m, sh->shadow.on ? fabs(sh->shadow.dist) + sh->shadow.blur * 1.5 : 0);
  for (int i = 0; i < sh->n_children && depth < 8; i++) m = MAX(m, effects(sh->children[i], depth + 1));
  return m;
}

void sl_sprite_render(SlSprite *sp, SlPres *p, SlSlide *s, const SlShape *sh, double k, const SlRenderOpts *opts) {
  sl_sprite_clear(sp);
  sp->k = k;
  double a = sh->rot * G_PI / 180, bw = fabs(sh->w * cos(a)) + fabs(sh->h * sin(a)), bh = fabs(sh->w * sin(a)) + fabs(sh->h * cos(a));
  double m = effects(sh, 0) + 12 + .04 * MAX(bw, bh), cx = sh->x + sh->w / 2, cy = sh->y + sh->h / 2;
  double x0 = cx - bw / 2 - m, y0 = cy - bh / 2 - m, x1 = cx + bw / 2 + m, y1 = cy + bh / 2 + m;
  for (int pass = 0; pass < 2; pass++) {
    if (pass) {
      x0 = MIN(x0 - bw, -p->width * .2); y0 = MIN(y0 - bh, -p->height * .2);
      x1 = MAX(x1 + bw, p->width * 1.2); y1 = MAX(y1 + bh, p->height * 1.2);
    }
    int px = (int)floor(x0 * k), py = (int)floor(y0 * k), w = (int)CLAMP(ceil(x1 * k) - px, 1, MAX_SIDE), h = (int)CLAMP(ceil(y1 * k) - py, 1, MAX_SIDE);
    cairo_surface_t *t = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    if (cairo_surface_status(t)) { cairo_surface_destroy(t); return; }
    cairo_surface_set_device_offset(t, 0, 0);
    cairo_t *cr = cairo_create(t);
    cairo_translate(cr, -px, -py);
    sl_render_shape(cr, p, s, sh, k, opts);
    cairo_destroy(cr);
    cairo_surface_flush(t);
    cairo_rectangle_int_t r;
    if (!ink(t, &r)) { cairo_surface_destroy(t); return; }
    if (!pass && (!r.x || !r.y || r.x + r.width >= w || r.y + r.height >= h)) { cairo_surface_destroy(t); continue; }
    sp->s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, r.width, r.height);
    const guchar *d = cairo_image_surface_get_data(t);
    guchar *o = cairo_image_surface_get_data(sp->s);
    int st = cairo_image_surface_get_stride(t), so = cairo_image_surface_get_stride(sp->s);
    if (o) for (int y = 0; y < r.height; y++) memcpy(o + (gsize)y * so, d + (gsize)(y + r.y) * st + r.x * 4, (gsize)r.width * 4);
    cairo_surface_mark_dirty(sp->s);
    cairo_surface_destroy(t);
    sp->x = px + r.x;
    sp->y = py + r.y;
    sp->w = r.width;
    sp->h = r.height;
    return;
  }
}

void sl_sprite_paint(cairo_t *cr, const SlSprite *sp, double k, double alpha) {
  if (!sp->s || alpha <= 0) return;
  cairo_save(cr);
  if (sp->k != k) cairo_scale(cr, k / sp->k, k / sp->k);
  cairo_set_source_surface(cr, sp->s, sp->x, sp->y);
  if (alpha < 1) cairo_paint_with_alpha(cr, alpha);
  else cairo_paint(cr);
  cairo_restore(cr);
}
