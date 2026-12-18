#include "cutout.h"
#include "../i18n.h"
#include "../settings.h"
#include "../theme.h"
#include "../ui.h"
#include <math.h>
#include <string.h>

#define LOOK 1024

typedef struct { float l, a, b; } Lab;

static float lin_table[256];

static void lin_init(void) {
  static gsize once;
  if (!g_once_init_enter(&once)) return;
  for (int i = 0; i < 256; i++) {
    double c = i / 255.0;
    lin_table[i] = c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
  }
  g_once_init_leave(&once, 1);
}

static double lab_f(double t) { return t > 0.008856 ? cbrt(t) : 7.787 * t + 16.0 / 116; }

static Lab to_lab(double r, double g, double b) {
  double x = (0.4124 * r + 0.3576 * g + 0.1805 * b) / 0.95047, y = 0.2126 * r + 0.7152 * g + 0.0722 * b,
         z = (0.0193 * r + 0.1192 * g + 0.9505 * b) / 1.08883;
  double fx = lab_f(x), fy = lab_f(y), fz = lab_f(z);
  return (Lab){116 * fy - 16, 500 * (fx - fy), 200 * (fy - fz)};
}

static float dist(Lab p, Lab q) { return sqrtf((p.l - q.l) * (p.l - q.l) + (p.a - q.a) * (p.a - q.a) + (p.b - q.b) * (p.b - q.b)); }

static Lab *shrink(const guint8 *rgba, int w, int h, int stride, int sw, int sh, guint8 **clear) {
  Lab *out = g_new(Lab, (gsize)sw * sh);
  *clear = g_new0(guint8, (gsize)sw * sh);
  for (int y = 0; y < sh; y++) {
    int y0 = (int)((gint64)y * h / sh), y1 = MAX(y0 + 1, (int)((gint64)(y + 1) * h / sh));
    for (int x = 0; x < sw; x++) {
      int x0 = (int)((gint64)x * w / sw), x1 = MAX(x0 + 1, (int)((gint64)(x + 1) * w / sw));
      double r = 0, g = 0, b = 0, a = 0;
      int n = 0, step = MAX(1, (x1 - x0) / 4), stepy = MAX(1, (y1 - y0) / 4);
      for (int yy = y0; yy < y1; yy += stepy)
        for (int xx = x0; xx < x1; xx += step) {
          const guint8 *p = rgba + (gsize)yy * stride + (gsize)xx * 4;
          double al = p[3] / 255.0;
          r += lin_table[p[0]] * al + (1 - al);
          g += lin_table[p[1]] * al + (1 - al);
          b += lin_table[p[2]] * al + (1 - al);
          a += al;
          n++;
        }
      out[(gsize)y * sw + x] = to_lab(r / n, g / n, b / n);
      (*clear)[(gsize)y * sw + x] = a / n < 0.1;
    }
  }
  return out;
}

static int border_palette(const Lab *im, int w, int h, Lab *pal) {
  GArray *b = g_array_new(FALSE, FALSE, sizeof(Lab));
  GArray *side = g_array_new(FALSE, FALSE, sizeof(guint8));
  for (int x = 0; x < w; x++) {
    guint8 t = 0, bt = 1;
    g_array_append_val(b, im[x]); g_array_append_val(side, t);
    g_array_append_val(b, im[(gsize)(h - 1) * w + x]); g_array_append_val(side, bt);
  }
  for (int y = 1; y < h - 1; y++) {
    guint8 l = 2, rt = 3;
    g_array_append_val(b, im[(gsize)y * w]); g_array_append_val(side, l);
    g_array_append_val(b, im[(gsize)y * w + w - 1]); g_array_append_val(side, rt);
  }
  enum { K = 6 };
  Lab c[K];
  int n = b->len, cnt[K], on[K][4];
  for (int k = 0; k < K; k++) c[k] = g_array_index(b, Lab, (gsize)k * (n - 1) / (K - 1));
  for (int it = 0; it < 10; it++) {
    double s[K][3] = {{0}};
    memset(cnt, 0, sizeof cnt);
    memset(on, 0, sizeof on);
    for (int i = 0; i < n; i++) {
      Lab p = g_array_index(b, Lab, i);
      int best = 0;
      for (int k = 1; k < K; k++) if (dist(p, c[k]) < dist(p, c[best])) best = k;
      s[best][0] += p.l; s[best][1] += p.a; s[best][2] += p.b;
      cnt[best]++;
      on[best][g_array_index(side, guint8, i)]++;
    }
    for (int k = 0; k < K; k++) if (cnt[k]) c[k] = (Lab){s[k][0] / cnt[k], s[k][1] / cnt[k], s[k][2] / cnt[k]};
  }
  g_array_unref(b);
  g_array_unref(side);
  int m = 0, top = 0, sides[K];
  for (int k = 0; k < K; k++) {
    sides[k] = 0;
    for (int e = 0; e < 4; e++) sides[k] += on[k][e] >= (e < 2 ? w : h) * 0.03;
  }
  for (int k = 0; k < K; k++) if (sides[k] > sides[top] || (sides[k] == sides[top] && cnt[k] > cnt[top])) top = k;
  for (int k = 0; k < K; k++) if (k == top || (cnt[k] >= n * 0.08 && sides[k] >= 2)) pal[m++] = c[k];
  return m;
}

static float near_pal(Lab p, const Lab *pal, int n) {
  float d = 1e9f;
  for (int k = 0; k < n; k++) d = MIN(d, dist(p, pal[k]));
  return d;
}

typedef gboolean (*Join)(const Lab *im, gsize from, gsize to, gpointer data);

static void flood(const Lab *im, int w, int h, guint8 *in, guint8 set, int *queue, int n, Join ok, gpointer data) {
  static const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
  for (int head = 0; head < n; head++) {
    int p = queue[head], x = p % w, y = p / w;
    for (int k = 0; k < 4; k++) {
      int nx = x + dx[k], ny = y + dy[k];
      if (nx < 0 || ny < 0 || nx >= w || ny >= h) continue;
      int q = ny * w + nx;
      if (in[q] == set || !ok(im, p, q, data)) continue;
      in[q] = set;
      queue[n++] = q;
    }
  }
}

typedef struct { const Lab *pal; int n; float t; const guint8 *clear; } Bg;

static gboolean bg_join(const Lab *im, gsize from, gsize to, gpointer data) {
  const Bg *b = data;
  if (b->clear[to]) return TRUE;
  float d = near_pal(im[to], b->pal, b->n);
  return d < b->t || (d < b->t * 2 && dist(im[from], im[to]) < b->t * 0.22f);
}

typedef struct { Lab seed; float t; } Region;

static gboolean region_join(const Lab *im, gsize from, gsize to, gpointer data) {
  const Region *r = data;
  return dist(im[to], r->seed) < r->t && dist(im[from], im[to]) < r->t * 0.5f;
}

static void drop_specks(guint8 *bg, int w, int h, int min, int *queue) {
  guint8 *seen = g_new0(guint8, (gsize)w * h);
  static const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
  for (int s = 0; s < w * h; s++) {
    if (bg[s] || seen[s]) continue;
    int n = 1;
    queue[0] = s;
    seen[s] = 1;
    for (int head = 0; head < n; head++) {
      int p = queue[head], x = p % w, y = p / w;
      for (int k = 0; k < 4; k++) {
        int nx = x + dx[k], ny = y + dy[k], q = ny * w + nx;
        if (nx < 0 || ny < 0 || nx >= w || ny >= h || bg[q] || seen[q]) continue;
        seen[q] = 1;
        queue[n++] = q;
      }
    }
    if (n < min) for (int i = 0; i < n; i++) bg[queue[i]] = 1;
  }
  g_free(seen);
}

static void box_blur(float *v, int w, int h) {
  float *t = g_new(float, (gsize)w * h);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      float s = 0;
      for (int k = -1; k <= 1; k++) s += v[(gsize)y * w + CLAMP(x + k, 0, w - 1)];
      t[(gsize)y * w + x] = s / 3;
    }
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      float s = 0;
      for (int k = -1; k <= 1; k++) s += t[(gsize)CLAMP(y + k, 0, h - 1) * w + x];
      v[(gsize)y * w + x] = s / 3;
    }
  g_free(t);
}

guint8 *sl_cutout_mask(const guint8 *rgba, int w, int h, int stride, double tol, const SlCutMark *marks, int n_marks,
                       GCancellable *cancel) {
  if (!rgba || w < 2 || h < 2) return NULL;
  lin_init();
  double k = MIN(1.0, (double)LOOK / MAX(w, h));
  int sw = MAX(2, (int)round(w * k)), sh = MAX(2, (int)round(h * k));
  guint8 *clear;
  Lab *im = shrink(rgba, w, h, stride, sw, sh, &clear);
  gsize N = (gsize)sw * sh;
  guint8 *bg = g_new0(guint8, N);
  int *queue = g_new(int, N);
  Lab pal[8];
  Bg b = {pal, border_palette(im, sw, sh, pal), 4 + CLAMP(tol, 0, 100) * 0.6f, clear};
  int n = 0;
  n = 0;
  for (gsize i = 0; i < N; i++) {
    int x = i % sw, y = i / sw;
    bg[i] = 0;
    if ((x == 0 || y == 0 || x == sw - 1 || y == sh - 1) && (clear[i] || near_pal(im[i], pal, b.n) < b.t)) { bg[i] = 1; queue[n++] = (int)i; }
  }
  if (!g_cancellable_is_cancelled(cancel)) flood(im, sw, sh, bg, 1, queue, n, bg_join, &b);
  if (!g_cancellable_is_cancelled(cancel)) {
    guint8 *seen = g_new0(guint8, N);
    float strict = b.t * 0.22f;
    static const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
    for (gsize s0 = 0; s0 < N; s0++) {
      if (bg[s0] || seen[s0] || near_pal(im[s0], pal, b.n) >= strict) continue;
      int q = 1;
      queue[0] = (int)s0;
      seen[s0] = 1;
      for (int head = 0; head < q; head++) {
        int c = queue[head], cx = c % sw, cy = c / sw;
        for (int d = 0; d < 4; d++) {
          int nx = cx + dx[d], ny = cy + dy[d], t = ny * sw + nx;
          if (nx < 0 || ny < 0 || nx >= sw || ny >= sh || bg[t] || seen[t] || near_pal(im[t], pal, b.n) >= strict) continue;
          seen[t] = 1;
          queue[q++] = t;
        }
      }
      if (q >= (int)(N * 0.0008) + 8) for (int i = 0; i < q; i++) bg[queue[i]] = 1;
    }
    g_free(seen);
  }
  for (int m = 0; m < n_marks && !g_cancellable_is_cancelled(cancel); m++) {
    int x = CLAMP((int)(marks[m].x * sw), 0, sw - 1), y = CLAMP((int)(marks[m].y * sh), 0, sh - 1), p = y * sw + x;
    Region r = {im[p], b.t};
    guint8 set = marks[m].keep ? 0 : 1, *in = g_new0(guint8, N);
    in[p] = 1;
    queue[0] = p;
    static const int dx[] = {1, -1, 0, 0}, dy[] = {0, 0, 1, -1};
    int q = 1;
    for (int head = 0; head < q; head++) {
      int c = queue[head], cx = c % sw, cy = c / sw;
      for (int d = 0; d < 4; d++) {
        int nx = cx + dx[d], ny = cy + dy[d], t = ny * sw + nx;
        if (nx < 0 || ny < 0 || nx >= sw || ny >= sh || in[t] || !region_join(im, c, t, &r)) continue;
        in[t] = 1;
        queue[q++] = t;
      }
    }
    for (int i = 0; i < q; i++) bg[queue[i]] = set;
    g_free(in);
  }
  if (!g_cancellable_is_cancelled(cancel)) drop_specks(bg, sw, sh, MAX(12, (int)(N * 0.0015)), queue);
  g_free(queue);
  g_free(im);
  g_free(clear);
  if (g_cancellable_is_cancelled(cancel)) { g_free(bg); return NULL; }
  float *v = g_new(float, N);
  for (gsize i = 0; i < N; i++) v[i] = bg[i] ? 0 : 255;
  g_free(bg);
  box_blur(v, sw, sh);
  guint8 *out = g_new(guint8, (gsize)w * h);
  double sharp = MAX(1.0, 1 / k / 1.5);
  for (int y = 0; y < h && !g_cancellable_is_cancelled(cancel); y++) {
    double fy = CLAMP((y + .5) * k - .5, 0, sh - 1);
    int y0 = (int)fy, y1 = MIN(y0 + 1, sh - 1);
    double ty = fy - y0;
    for (int x = 0; x < w; x++) {
      double fx = CLAMP((x + .5) * k - .5, 0, sw - 1);
      int x0 = (int)fx, x1 = MIN(x0 + 1, sw - 1);
      double tx = fx - x0;
      double a = v[(gsize)y0 * sw + x0] * (1 - tx) * (1 - ty) + v[(gsize)y0 * sw + x1] * tx * (1 - ty) + v[(gsize)y1 * sw + x0] * (1 - tx) * ty +
                 v[(gsize)y1 * sw + x1] * tx * ty;
      out[(gsize)y * w + x] = (guint8)CLAMP(round((a - 127.5) * sharp + 127.5), 0, 255);
    }
  }
  g_free(v);
  if (g_cancellable_is_cancelled(cancel)) { g_free(out); return NULL; }
  return out;
}

static cairo_status_t to_array(void *a, const unsigned char *d, unsigned n) { g_byte_array_append(a, d, n); return CAIRO_STATUS_SUCCESS; }

GBytes *sl_cutout_png(const guint8 *rgba, int w, int h, int stride, const guint8 *mask) {
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
  if (cairo_surface_status(s)) { cairo_surface_destroy(s); return NULL; }
  cairo_surface_flush(s);
  guint8 *d = cairo_image_surface_get_data(s);
  int ds = cairo_image_surface_get_stride(s);
  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++) {
      const guint8 *p = rgba + (gsize)y * stride + (gsize)x * 4;
      unsigned a = p[3] * (mask ? mask[(gsize)y * w + x] : 255) / 255;
      guint32 px = a << 24 | (p[0] * a / 255) << 16 | (p[1] * a / 255) << 8 | p[2] * a / 255;
      memcpy(d + (gsize)y * ds + (gsize)x * 4, &px, 4);
    }
  cairo_surface_mark_dirty(s);
  GByteArray *a = g_byte_array_new();
  cairo_status_t st = cairo_surface_write_to_png_stream(s, to_array, a);
  cairo_surface_destroy(s);
  if (st) { g_byte_array_unref(a); return NULL; }
  return g_byte_array_free_to_bytes(a);
}

guint8 *sl_cutout_decode(GBytes *data, int max_side, int *w, int *h, int *stride) {
  GdkPixbufLoader *l = gdk_pixbuf_loader_new();
  gsize n = 0;
  const guint8 *d = data ? g_bytes_get_data(data, &n) : NULL;
  gboolean ok = d && n && gdk_pixbuf_loader_write(l, d, n, NULL);
  ok = gdk_pixbuf_loader_close(l, NULL) && ok;
  GdkPixbuf *p = ok ? gdk_pixbuf_loader_get_pixbuf(l) : NULL;
  guint8 *out = NULL;
  if (p && gdk_pixbuf_get_width(p) > 1 && gdk_pixbuf_get_height(p) > 1 && gdk_pixbuf_get_bits_per_sample(p) == 8) {
    GdkPixbuf *a = gdk_pixbuf_get_has_alpha(p) ? g_object_ref(p) : gdk_pixbuf_add_alpha(p, FALSE, 0, 0, 0);
    int pw = gdk_pixbuf_get_width(a), ph = gdk_pixbuf_get_height(a);
    if (max_side > 0 && MAX(pw, ph) > max_side) {
      double k = (double)max_side / MAX(pw, ph);
      GdkPixbuf *s = gdk_pixbuf_scale_simple(a, MAX(1, (int)round(pw * k)), MAX(1, (int)round(ph * k)), GDK_INTERP_BILINEAR);
      g_object_unref(a);
      a = s;
    }
    if (a) {
      *w = gdk_pixbuf_get_width(a);
      *h = gdk_pixbuf_get_height(a);
      *stride = *w * 4;
      out = g_new(guint8, (gsize)*stride * *h);
      const guint8 *px = gdk_pixbuf_read_pixels(a);
      int rs = gdk_pixbuf_get_rowstride(a);
      for (int y = 0; y < *h; y++) memcpy(out + (gsize)y * *stride, px + (gsize)y * rs, (gsize)*w * 4);
      g_object_unref(a);
    }
  }
  g_object_unref(l);
  return out;
}

#define PREVIEW 1024

struct SlCut {
  GtkWidget *pop, *scale, *keep, *erase, *spin, *ok, *cancel_btn, *body;
  guint8 *rgba, *small;
  int w, h, stride, sw, sh, sstride;
  double tol;
  GArray *marks;
  GCancellable *job;
  int jobs;
  guint timer;
  cairo_surface_t *look;
  SlCutHooks hooks;
  gpointer data;
  gboolean finishing, dead;
};

typedef struct {
  SlCut *c;
  GCancellable *cancel;
  double tol;
  SlCutMark *marks;
  int n_marks;
  gboolean final;
  guint8 *mask;
  GBytes *png;
} Work;

static void cut_free(SlCut *c) {
  if (c->jobs) return;
  if (c->timer) g_source_remove(c->timer);
  if (c->look) cairo_surface_destroy(c->look);
  g_clear_object(&c->job);
  g_array_unref(c->marks);
  g_free(c->rgba);
  if (c->small != c->rgba) g_free(c->small);
  g_free(c);
}

static void work_free(Work *w) {
  g_object_unref(w->cancel);
  g_free(w->marks);
  g_free(w->mask);
  if (w->png) g_bytes_unref(w->png);
  g_free(w);
}

static void work_run(GTask *task, gpointer src, gpointer data, GCancellable *cancel) {
  Work *w = data;
  SlCut *c = w->c;
  if (w->final) {
    guint8 *m = sl_cutout_mask(c->rgba, c->w, c->h, c->stride, w->tol, w->marks, w->n_marks, cancel);
    if (m && !g_cancellable_is_cancelled(cancel)) w->png = sl_cutout_png(c->rgba, c->w, c->h, c->stride, m);
    g_free(m);
  } else w->mask = sl_cutout_mask(c->small, c->sw, c->sh, c->sstride, w->tol, w->marks, w->n_marks, cancel);
  g_task_return_boolean(task, TRUE);
}

static void busy(SlCut *c, gboolean on) {
  if (on) { gtk_widget_show(c->spin); gtk_spinner_start(GTK_SPINNER(c->spin)); }
  else { gtk_spinner_stop(GTK_SPINNER(c->spin)); gtk_widget_hide(c->spin); }
}

static void finish_now(SlCut *c, GBytes *png) {
  c->dead = TRUE;
  if (c->pop) {
    GtkWidget *p = c->pop;
    c->pop = NULL;
    gtk_widget_destroy(p);
  }
  c->hooks.done(c, png, c->data);
  cut_free(c);
}

static void work_done(GObject *src, GAsyncResult *res, gpointer data) {
  Work *w = g_task_get_task_data(G_TASK(res));
  SlCut *c = w->c;
  c->jobs--;
  gboolean current = !g_cancellable_is_cancelled(w->cancel) && w->cancel == c->job;
  if (c->dead) { cut_free(c); return; }
  if (!current) return;
  busy(c, FALSE);
  if (w->final) { finish_now(c, w->png); return; }
  if (!w->mask) return;
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, c->sw, c->sh);
  guint8 *d = cairo_image_surface_get_data(s);
  int ds = cairo_image_surface_get_stride(s);
  cairo_surface_flush(s);
  for (int y = 0; y < c->sh; y++)
    for (int x = 0; x < c->sw; x++) {
      const guint8 *p = c->small + (gsize)y * c->sstride + (gsize)x * 4;
      unsigned a = p[3] * w->mask[(gsize)y * c->sw + x] / 255;
      guint32 px = a << 24 | (p[0] * a / 255) << 16 | (p[1] * a / 255) << 8 | p[2] * a / 255;
      memcpy(d + (gsize)y * ds + (gsize)x * 4, &px, 4);
    }
  cairo_surface_mark_dirty(s);
  if (c->look) cairo_surface_destroy(c->look);
  c->look = s;
  c->hooks.preview(c, c->look, c->data);
}

static void start(SlCut *c, gboolean final) {
  if (c->job) g_cancellable_cancel(c->job);
  g_clear_object(&c->job);
  c->job = g_cancellable_new();
  Work *w = g_new0(Work, 1);
  w->c = c;
  w->cancel = g_object_ref(c->job);
  w->tol = c->tol;
  w->n_marks = c->marks->len;
  w->marks = w->n_marks ? g_memdup2(c->marks->data, sizeof(SlCutMark) * w->n_marks) : NULL;
  w->final = final;
  c->jobs++;
  busy(c, TRUE);
  GTask *t = g_task_new(NULL, w->cancel, work_done, NULL);
  g_task_set_task_data(t, w, (GDestroyNotify)work_free);
  g_task_run_in_thread(t, work_run);
  g_object_unref(t);
}

static gboolean later(gpointer data) {
  SlCut *c = data;
  c->timer = 0;
  start(c, FALSE);
  return G_SOURCE_REMOVE;
}

static void tol_changed(GtkRange *r, SlCut *c) {
  c->tol = gtk_range_get_value(r);
  if (c->timer) g_source_remove(c->timer);
  c->timer = g_timeout_add(120, later, c);
}

static void mode_toggled(GtkToggleButton *t, SlCut *c) {
  if (!gtk_toggle_button_get_active(t)) {
    GtkWidget *other = GTK_WIDGET(t) == c->keep ? c->erase : c->keep;
    if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(other))) gtk_toggle_button_set_active(t, TRUE);
    return;
  }
  GtkWidget *other = GTK_WIDGET(t) == c->keep ? c->erase : c->keep;
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(other), FALSE);
}

void sl_cut_click(SlCut *c, double x, double y) {
  if (!c || c->finishing || x < 0 || y < 0 || x > 1 || y > 1) return;
  SlCutMark m = {x, y, gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(c->keep))};
  g_array_append_val(c->marks, m);
  start(c, FALSE);
}

void sl_cut_finish(SlCut *c, gboolean apply) {
  if (!c || c->dead) return;
  if (c->finishing && apply) return;
  if (!apply) {
    if (c->job) g_cancellable_cancel(c->job);
    finish_now(c, NULL);
    return;
  }
  c->finishing = TRUE;
  if (c->timer) { g_source_remove(c->timer); c->timer = 0; }
  gtk_widget_set_sensitive(c->body, FALSE);
  gtk_widget_set_sensitive(c->ok, FALSE);
  start(c, TRUE);
}

static void ok_clicked(GtkWidget *b, SlCut *c) { sl_cut_finish(c, TRUE); }
static void cancel_clicked(GtkWidget *b, SlCut *c) { sl_cut_finish(c, FALSE); }
static void pop_closed(GtkPopover *p, SlCut *c) { if (c->pop) sl_cut_finish(c, FALSE); }
static void pop_gone(SlCut *c) { c->pop = NULL; }

SlCut *sl_cut_open(GtkWidget *relative_to, const GdkRectangle *at, guint8 *rgba, int w, int h, int stride,
                   const SlCutHooks *hooks, gpointer data) {
  if (!rgba || w < 2 || h < 2) { g_free(rgba); return NULL; }
  od_css_add(".sl-cut scale trough { min-height: 4px; border-radius: 2px; background: #3a3a3a; border: 0; }"
             ".sl-cut scale highlight { border-radius: 2px; background: #e6e6e6; border: 0; }"
             ".sl-cut scale slider { min-width: 14px; min-height: 14px; margin: -6px; border-radius: 7px; background: #e6e6e6; border: 0; box-shadow: none; }"
             ".sl-cut label.sl-cut-cap { font-size: 12px; font-weight: 600; color: #8a8a8a; }"
             ".sl-cut label.sl-cut-note { font-size: 12px; color: #8a8a8a; }");
  SlCut *c = g_new0(SlCut, 1);
  c->rgba = rgba;
  c->w = w;
  c->h = h;
  c->stride = stride;
  c->tol = SL_CUTOUT_TOL;
  c->marks = g_array_new(FALSE, FALSE, sizeof(SlCutMark));
  c->hooks = *hooks;
  c->data = data;
  double k = MIN(1.0, (double)PREVIEW / MAX(w, h));
  if (k < 1) {
    GdkPixbuf *p = gdk_pixbuf_new_from_data(rgba, GDK_COLORSPACE_RGB, TRUE, 8, w, h, stride, NULL, NULL);
    GdkPixbuf *s = gdk_pixbuf_scale_simple(p, MAX(2, (int)(w * k)), MAX(2, (int)(h * k)), GDK_INTERP_BILINEAR);
    g_object_unref(p);
    c->sw = gdk_pixbuf_get_width(s);
    c->sh = gdk_pixbuf_get_height(s);
    c->sstride = c->sw * 4;
    c->small = g_new(guint8, (gsize)c->sstride * c->sh);
    for (int y = 0; y < c->sh; y++) memcpy(c->small + (gsize)y * c->sstride, gdk_pixbuf_read_pixels(s) + (gsize)y * gdk_pixbuf_get_rowstride(s), (gsize)c->sw * 4);
    g_object_unref(s);
  } else { c->small = rgba; c->sw = w; c->sh = h; c->sstride = stride; }

  c->pop = od_popover_new(relative_to);
  gtk_popover_set_modal(GTK_POPOVER(c->pop), FALSE);
  if (at) gtk_popover_set_pointing_to(GTK_POPOVER(c->pop), at);
  od_css(c->pop, "sl-cut");
  GtkWidget *box = od_popover_box(c->pop);
  c->body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  g_object_set(c->body, "margin-start", 10, "margin-end", 10, "margin-top", 6, NULL);
  GtkWidget *cap = gtk_label_new(_("Допуск цвета"));
  gtk_label_set_xalign(GTK_LABEL(cap), 0);
  od_css(cap, "sl-cut-cap");
  gtk_box_pack_start(GTK_BOX(c->body), cap, FALSE, FALSE, 0);
  c->scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
  gtk_scale_set_draw_value(GTK_SCALE(c->scale), FALSE);
  gtk_range_set_value(GTK_RANGE(c->scale), c->tol);
  gtk_widget_set_size_request(c->scale, (int)od_ui(220), -1);
  g_signal_connect(c->scale, "value-changed", G_CALLBACK(tol_changed), c);
  gtk_box_pack_start(GTK_BOX(c->body), c->scale, FALSE, FALSE, 0);
  GtkWidget *modes = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  c->keep = od_toggle_new_with_label("plus", _("Оставить"));
  c->erase = od_toggle_new_with_label("eraser", _("Стереть"));
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c->erase), TRUE);
  g_signal_connect(c->keep, "toggled", G_CALLBACK(mode_toggled), c);
  g_signal_connect(c->erase, "toggled", G_CALLBACK(mode_toggled), c);
  gtk_box_pack_start(GTK_BOX(modes), c->keep, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(modes), c->erase, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(c->body), modes, FALSE, FALSE, 0);
  GtkWidget *note = gtk_label_new(_("Щёлкните по месту на картинке, чтобы оставить или стереть его"));
  gtk_label_set_xalign(GTK_LABEL(note), 0);
  gtk_label_set_line_wrap(GTK_LABEL(note), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(note), 30);
  od_css(note, "sl-cut-note");
  gtk_box_pack_start(GTK_BOX(c->body), note, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), c->body, FALSE, FALSE, 0);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  g_object_set(row, "margin", 8, NULL);
  c->spin = gtk_spinner_new();
  gtk_box_pack_start(GTK_BOX(row), c->spin, FALSE, FALSE, 0);
  c->ok = od_primary_button_new(_("Готово"));
  c->cancel_btn = od_button_new_with_label(NULL, _("Отмена"));
  g_signal_connect(c->ok, "clicked", G_CALLBACK(ok_clicked), c);
  g_signal_connect(c->cancel_btn, "clicked", G_CALLBACK(cancel_clicked), c);
  gtk_box_pack_end(GTK_BOX(row), c->ok, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(row), c->cancel_btn, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
  gtk_widget_show_all(box);
  gtk_widget_hide(c->spin);
  g_signal_connect(c->pop, "closed", G_CALLBACK(pop_closed), c);
  g_signal_connect_swapped(c->pop, "destroy", G_CALLBACK(pop_gone), c);
  gtk_popover_popup(GTK_POPOVER(c->pop));
  start(c, FALSE);
  return c;
}
