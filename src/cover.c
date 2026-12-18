#include "cover.h"
#include "doc.h"
#include "shell.h"
#include "theme.h"
#include <math.h>
#include <string.h>

typedef struct { int w, h, st; guint32 *d; } Pic;
typedef struct { int x, y, w, h; } Area;

static Pic pic_of(cairo_surface_t *s) {
  cairo_surface_flush(s);
  return (Pic){cairo_image_surface_get_width(s), cairo_image_surface_get_height(s), cairo_image_surface_get_stride(s) / 4, (guint32 *)cairo_image_surface_get_data(s)};
}
static inline guint32 at(const Pic *p, int x, int y) { return p->d[y * p->st + x]; }
static inline int ch(guint32 c, int s) { return c >> s & 255; }

static cairo_surface_t *copy_of(cairo_surface_t *s) {
  cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, cairo_image_surface_get_width(s), cairo_image_surface_get_height(s));
  cairo_t *cr = cairo_create(o);
  cairo_set_source_surface(cr, s, 0, 0);
  cairo_paint(cr);
  cairo_destroy(cr);
  return o;
}

static void cut(Pic *p, guint32 ground) {
  GArray *todo = g_array_new(FALSE, FALSE, sizeof(int));
#define PUT(X, Y) do { int q = (Y) * p->st + (X); if (p->d[q] == ground) { p->d[q] = 0; g_array_append_val(todo, q); } } while (0)
  for (int x = 0; x < p->w; x++) { PUT(x, 0); PUT(x, p->h - 1); }
  for (int y = 0; y < p->h; y++) { PUT(0, y); PUT(p->w - 1, y); }
  while (todo->len) {
    int q = g_array_index(todo, int, todo->len - 1), x = q % p->st, y = q / p->st;
    g_array_set_size(todo, todo->len - 1);
    if (x) PUT(x - 1, y);
    if (x < p->w - 1) PUT(x + 1, y);
    if (y) PUT(x, y - 1);
    if (y < p->h - 1) PUT(x, y + 1);
  }
#undef PUT
  g_array_free(todo, TRUE);
}

static const OdTheme *theme_of(guint32 c, gboolean canvas) {
  int n;
  const OdTheme *t = od_themes(&n), *now = od_theme();
  c &= 0xffffff;
  if (c == (canvas ? now->canvas : now->ramp[0])) return now;
  for (int i = 0; i < n; i++) if (c == (canvas ? t[i].canvas : t[i].ramp[0])) return &t[i];
  return NULL;
}

static gboolean find_page(const Pic *p, Area *a) {
  int mid = p->w / 2, y0 = 0, best = 0;
  for (int y = 0, from = -1; y <= p->h; y++) {
    gboolean in = y < p->h && at(p, mid, y) >> 24 > 250;
    if (in && from < 0) from = y;
    if (!in && from >= 0) { if (y - from > best) { best = y - from; y0 = from; } from = -1; }
  }
  if (best < 24) return FALSE;
  int row = y0 + best / 2, l = mid, r = mid;
  while (l > 0 && at(p, l - 1, row) >> 24 > 250) l--;
  while (r < p->w - 1 && at(p, r + 1, row) >> 24 > 250) r++;
  *a = (Area){l, y0, r - l + 1, best};
  int in = 7;
  if (a->x > 0) { a->x += in; a->w -= in; }
  if (r < p->w - 1) a->w -= in;
  if (a->y > 0) { a->y += in; a->h -= in; }
  a->h -= y0 + best < p->h ? in : 4;
  return a->w > p->w / 5 && a->h > 16;
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

static void put(cairo_t *cr, cairo_surface_t *s, Area a, double x, double y, double w) {
  double k = w / a.w;
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, a.h * k);
  cairo_clip(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, k, k);
  cairo_set_source_surface(cr, s, -a.x, -a.y);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
  cairo_paint(cr);
  cairo_restore(cr);
}

static void set_mean(cairo_t *cr, const Pic *p, Area a) {
  double v[3] = {0}, n = 0;
  for (int y = a.y; y < a.y + a.h; y++) for (int x = a.x; x < a.x + a.w; x++) { guint32 c = at(p, x, y); for (int i = 0; i < 3; i++) v[i] += ch(c, 16 - 8 * i); n++; }
  cairo_set_source_rgb(cr, v[0] / n / 255, v[1] / n / 255, v[2] / n / 255);
}

static void page_card(cairo_t *cr, cairo_surface_t *s, const Pic *p, Area a, gboolean slide, double W, double H) {
  double ratio = (double)a.w / a.h;
  gboolean cut_off = a.y + a.h >= p->h - 10;
  if (slide || (ratio > 1.2 && !cut_off)) {
    if (ratio < W / H && slide) {
      double w = H * ratio, x = (W - w) / 2;
      set_mean(cr, p, (Area){a.x, a.y, 1, a.h});
      cairo_rectangle(cr, 0, 0, x + 1, H);
      cairo_fill(cr);
      set_mean(cr, p, (Area){a.x + a.w - 1, a.y, 1, a.h});
      cairo_rectangle(cr, x + w - 1, 0, W - x - w + 1, H);
      cairo_fill(cr);
      put(cr, s, a, x, 0, w);
      return;
    }
    double h = W / ratio, y = round((H - h) / 2);
    if (h >= H) { put(cr, s, a, 0, 0, W); return; }
    set_mean(cr, p, (Area){a.x, a.y, a.w, 1});
    cairo_rectangle(cr, 0, 0, W, y + 1);
    cairo_fill(cr);
    set_mean(cr, p, (Area){a.x, a.y + a.h - 1, a.w, 1});
    cairo_rectangle(cr, 0, y + h - 1, W, H - y - h + 1);
    cairo_fill(cr);
    put(cr, s, a, 0, y, W);
    return;
  }
  double top = 13, w = CLAMP((H - top) * ratio, W * .66, W * .86), h = H;
  double x = floor((W - w) / 2);
  for (int i = 4; i > 0; i--) {
    rounded(cr, x - i, top - i + 2, w + 2 * i, h, 3 + i);
    cairo_set_source_rgba(cr, 0, 0, 0, od_theme_light() ? .022 : .08);
    cairo_fill(cr);
  }
  cairo_save(cr);
  rounded(cr, x, top, w, h, 3);
  cairo_clip(cr);
  set_mean(cr, p, (Area){a.x, a.y + a.h - 1, MAX(1, a.w / 24), 1});
  cairo_paint(cr);
  put(cr, s, a, x, top, w);
  cairo_restore(cr);
  rounded(cr, x - .5, top - .5, w + 1, h, 3.5);
  od_src(cr, 1, .10);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
}

static gboolean paper(guint32 c) { return ch(c, 16) >= 252 && ch(c, 8) >= 252 && ch(c, 0) >= 252; }

static int papers(const Pic *p, int x0, int y0, int w, int h) { int n = 0; for (int y = y0; y < y0 + h; y++) for (int x = x0; x < x0 + w; x++) n += paper(at(p, x, y)); return n; }

static Area cells(const Pic *p) {
  int x0 = 0, y0 = 0, y1 = p->h;
  while (y1 > p->h / 2 && papers(p, p->w / 3, y1 - 1, p->w * 2 / 3, 1) < p->w / 5) y1--;
  for (int y = 0; y < p->h / 3; y++) if (papers(p, p->w / 3, y, p->w * 2 / 3, 1) > p->w / 3) { y0 = y; break; }
  for (int x = 0; x < p->w / 4; x++) if (papers(p, x, p->h / 3, 1, y1 - p->h / 3) > (y1 - p->h / 3) / 2) { x0 = x; break; }
  return (Area){x0, y0, p->w - x0, MAX(8, y1 - y0 - 2)};
}

static double light_of(guint32 c) { return (.299 * ch(c, 16) + .587 * ch(c, 8) + .114 * ch(c, 0)) / 255; }

enum { T = 8 };

static gboolean off_ground(guint32 c, guint32 g) { return ABS(ch(c, 16) - ch(g, 16)) > 26 || ABS(ch(c, 8) - ch(g, 8)) > 26 || ABS(ch(c, 0) - ch(g, 0)) > 26; }

static GArray *photos(const Pic *p, guint32 ground) {
  int cw = p->w / T, rh = p->h / T;
  guint8 *full = g_new0(guint8, cw * rh);
  GArray *out = g_array_new(FALSE, FALSE, sizeof(Area)), *todo = g_array_new(FALSE, FALSE, sizeof(int));
  for (int i = 0; i < cw * rh; i++) {
    int n = 0;
    for (int y = 0; y < T; y++) for (int x = 0; x < T; x++) n += off_ground(at(p, i % cw * T + x, i / cw * T + y), ground);
    full[i] = n > T * T * 9 / 10;
  }
  for (int i = 0; i < cw * rh; i++) if (full[i] == 1) {
    int l = cw, r = 0, t = rh, b = 0, n = 0;
    full[i] = 2;
    g_array_append_val(todo, i);
    while (todo->len) {
      int q = g_array_index(todo, int, todo->len - 1), x = q % cw, y = q / cw;
      g_array_set_size(todo, todo->len - 1);
      l = MIN(l, x); r = MAX(r, x); t = MIN(t, y); b = MAX(b, y); n++;
      int near[4] = {x ? q - 1 : q, x < cw - 1 ? q + 1 : q, y ? q - cw : q, y < rh - 1 ? q + cw : q};
      for (int k = 0; k < 4; k++) if (full[near[k]] == 1) { full[near[k]] = 2; g_array_append_val(todo, near[k]); }
    }
    if (r - l < 3 || b - t < 3 || n * 10 < (r - l + 1) * (b - t + 1) * 7) continue;
    Area a = {l * T, t * T, (r - l + 1) * T, (b - t + 1) * T};
    int mx = a.x + a.w / 2, my = a.y + a.h / 2;
    while (a.x > 0 && off_ground(at(p, a.x - 1, my), ground)) { a.x--; a.w++; }
    while (a.x + a.w < p->w && off_ground(at(p, a.x + a.w, my), ground)) a.w++;
    while (a.y > 0 && off_ground(at(p, mx, a.y - 1), ground)) { a.y--; a.h++; }
    while (a.y + a.h < p->h && off_ground(at(p, mx, a.y + a.h), ground)) a.h++;
    g_array_append_val(out, a);
  }
  g_array_free(todo, TRUE);
  g_free(full);
  return out;
}

static Area recolour(Pic *p, const OdTheme *from) {
  guint32 g = from->ramp[0], ink = from->ramp[8], ng = od_theme_hex(0x0d0d0d), ni = od_theme()->ramp[8];
  double lg = light_of(g), span = light_of(ink) - lg;
  int l = p->w, r = 0, top = p->h;
  GArray *keep = photos(p, g);
  for (int y = 0; y < p->h; y++) for (int x = 0; x < p->w; x++) {
    guint32 c = at(p, x, y), o = 0xff000000u;
    double t = CLAMP((light_of(c) - lg) / span, 0, 1);
    if (t > .12 || off_ground(c, g)) { l = MIN(l, x); r = MAX(r, x); top = MIN(top, y); }
    gboolean picture = FALSE;
    for (guint i = 0; i < keep->len && !picture; i++) { Area a = g_array_index(keep, Area, i); picture = x >= a.x && x < a.x + a.w && y >= a.y && y < a.y + a.h; }
    if (picture) continue;
    for (int s = 16; s >= 0; s -= 8) {
      double was = ch(g, s) + (ch(ink, s) - ch(g, s)) * t, now = ch(ng, s) + (ch(ni, s) - ch(ng, s)) * t;
      o |= (guint32)lround(CLAMP(now + ch(c, s) - was, 0, 255)) << s;
    }
    p->d[y * p->st + x] = o;
  }
  g_array_free(keep, TRUE);
  if (r <= l) return (Area){0, 0, p->w, p->h};
  return (Area){l, top, r - l + 1, p->h - top};
}

static void text_card(cairo_t *cr, cairo_surface_t *s, const Pic *p, Area a, double W, double H) {
  double edge = 16, k = CLAMP((W - 2 * edge) / a.w, W / p->w, 1.35 * W / p->w);
  guint32 g = od_theme_hex(0x0d0d0d);
  cairo_set_source_rgb(cr, ch(g, 16) / 255., ch(g, 8) / 255., ch(g, 0) / 255.);
  cairo_paint(cr);
  put(cr, s, a, k * a.w > W - 2 * edge ? (W - k * a.w) / 2 : edge, edge, k * a.w);
}

cairo_surface_t *od_cover_make(cairo_surface_t *raw, const char *path, int w, int h, int scale) {
  cairo_surface_t *o = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w * scale, h * scale), *s = copy_of(raw);
  cairo_surface_set_device_scale(o, scale, scale);
  cairo_t *cr = cairo_create(o);
  Pic p = pic_of(s);
  OdOpenFunc kind = od_shell_backend_for(path);
  od_src_canvas(cr);
  cairo_paint(cr);
  if (p.w < 8 || p.h < 8) goto done;
  guint32 side = at(&p, 0, p.h / 2), other = at(&p, p.w - 1, p.h / 2);
  gboolean old = p.h == 292;
  if (kind == od_sheet_open) {
    Area a = old ? cells(&p) : (Area){0, 0, p.w, p.h};
    put(cr, s, a, 0, 0, MAX(w, h * (double)a.w / a.h));
  } else if (kind == od_text_open) {
    const OdTheme *from = side == other ? theme_of(side, FALSE) : NULL;
    if (from) {
      Area a = recolour(&p, from);
      cairo_surface_mark_dirty(s);
      text_card(cr, s, &p, a, w, h);
    } else put(cr, s, (Area){0, 0, p.w, p.h}, 0, 0, w);
  } else {
    Area a, whole = {0, 0, p.w, p.h};
    if (side >> 24 && side == other && theme_of(side, TRUE)) { cut(&p, side); cairo_surface_mark_dirty(s); }
    if (old && kind != od_slides_open) {
      int h = p.h;
      while (h > p.h / 2 && at(&p, p.w / 2, h - 1) >> 24 < 250) h--;
      if (h < p.h && h > p.h * .82) p.h = h;
    }
    page_card(cr, s, &p, find_page(&p, &a) ? a : whole, kind == od_slides_open, w, h);
  }
done:
  cairo_destroy(cr);
  cairo_surface_destroy(s);
  return o;
}
