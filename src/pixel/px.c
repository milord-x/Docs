#include "../theme.h"
#include "px.h"
#include <math.h>
#include <string.h>

const guint32 px_brand[4] = {HEX(0x1e90ff), HEX(0x00e05a), HEX(0xffc800), HEX(0xff2d3f)};

Px *px_new(int w, int h) {
  Px *p = g_new0(Px, 1);
  p->w = MAX(1, w);
  p->h = MAX(1, h);
  p->s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, p->w, p->h);
  p->d = (guint32 *)cairo_image_surface_get_data(p->s);
  if (!p->d) g_error("no memory for a picture of %d × %d", w, h);
  return p;
}

void px_free(Px *p) {
  if (!p) return;
  cairo_surface_destroy(p->s);
  g_free(p);
}

void px_clear(Px *p, guint32 c) {
  if (!c) memset(p->d, 0, (size_t)p->w * p->h * 4);
  else for (int i = 0; i < p->w * p->h; i++) p->d[i] = c;
}

void px_rect(Px *p, int x, int y, int w, int h, guint32 c) {
  for (int j = MAX(0, y); j < MIN(p->h, y + h); j++)
    for (int i = MAX(0, x); i < MIN(p->w, x + w); i++) p->d[j * p->w + i] = c;
}

void px_paint(cairo_t *cr, Px *p, double x, double y) {
  cairo_surface_mark_dirty(p->s);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, OD_PX, OD_PX);
  cairo_set_source_surface(cr, p->s, 0, 0);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
  cairo_rectangle(cr, 0, 0, p->w, p->h);
  cairo_fill(cr);
  cairo_restore(cr);
}

float px_bayer(int x, int y) {
  static const guint8 m[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  return (m[y & 3][x & 3] + .5f) / 16.f;
}

guint32 px_hash(int a, int b) {
  guint32 h = (guint32)a * 374761393u + (guint32)b * 668265263u;
  h = (h ^ (h >> 13)) * 1274126177u;
  return h ^ (h >> 16);
}

void px_art(Px *p, int x, int y, const char *art, const PxPal *pal, gboolean flip, PxLight light, gpointer data) {
  int w = strcspn(art, "\n"), cx = 0, cy = 0;
  for (const char *s = art; *s; s++) {
    if (*s == '\n') { cx = 0; cy++; continue; }
    if (*s != '.' && *s != ' ')
      for (const PxPal *q = pal; q->ch; q++)
        if (q->ch == *s) {
          int X = x + (flip ? w - 1 - cx : cx), Y = y + cy;
          px_set(p, X, Y, light ? light(q->c, X, Y, data) : q->c);
          break;
        }
    cx++;
  }
}

void px_soften(guint32 *d, int w, int h, int r, guint32 *tmp) {
  for (int pass = 0; pass < 2; pass++) {
    guint32 *a = pass ? tmp : d, *o = pass ? d : tmp;
    int n = pass ? h : w, m = pass ? w : h;
    for (int j = 0; j < m; j++) {
      int s[3] = {0, 0, 0}, c = 2 * r + 1;
      for (int i = -r; i <= r; i++) { guint32 p = a[j * n + CLAMP(i, 0, n - 1)]; for (int k = 0; k < 3; k++) s[k] += p >> (8 * k) & 255; }
      for (int i = 0; i < n; i++) {
        o[i * m + j] = 0xff000000u | (guint32)(s[2] / c) << 16 | (guint32)(s[1] / c) << 8 | (guint32)(s[0] / c);
        guint32 p = a[j * n + MIN(i + r + 1, n - 1)], q = a[j * n + MAX(i - r, 0)];
        for (int k = 0; k < 3; k++) s[k] += (int)(p >> (8 * k) & 255) - (int)(q >> (8 * k) & 255);
      }
    }
  }
}

void px_outline(Px *p) {
  if (!od_theme_light()) return;
  guint32 ink = HEX(od_theme_hex(0xc8c8c8)), *was = g_memdup2(p->d, sizeof(guint32) * p->w * p->h);
#define FULL(x, y) ((x) >= 0 && (y) >= 0 && (x) < p->w && (y) < p->h && was[(y) * p->w + (x)])
  for (int y = 0; y < p->h; y++) for (int x = 0; x < p->w; x++)
    if (!FULL(x, y) && (FULL(x - 1, y) || FULL(x + 1, y) || FULL(x, y - 1) || FULL(x, y + 1))) p->d[y * p->w + x] = ink;
#undef FULL
  g_free(was);
}
