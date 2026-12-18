#include "theme.h"
#include "i18n.h"
#include "crypt/crypt.h"
#include "ocr.h"
#include "pageview.h"
#include "pdf-slides.h"
#include "pdf-form.h"
#include "pdf-out.h"
#include "ai/aidoc.h"
#include "ai/find.h"
#include "ui.h"
#include "util.h"
#include <errno.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

#define MARGIN 22
#define GAP 14
#define THUMB_W 124
#define SIDEBAR_W 184
#define MAIN_BUDGET (80u << 20)
#define THUMB_BUDGET (12u << 20)
#define MAX_RECTS 512
#define PX_PER_PT (96.0 / 72.0)

typedef enum { Z_AUTO, Z_WIDTH, Z_PAGE, Z_MANUAL } ZoomMode;

typedef struct {
  cairo_surface_t *surf;
  double scale;
  gint64 born;
  double want;
  gint64 forced;
} Slot;

typedef struct {
  int page;
  double scale;
  gboolean thumb;
  guint gen;
} Job;

typedef struct {
  int page;
  double scale;
  gboolean thumb, skipped;
  cairo_surface_t *surf;
  gint64 t0;
} Result;

struct PageView {
  OdDoc *doc;
  PSrc *src;
  GtkWidget *note, *note_label;
  char *note_owner;
  guint note_idle;
  GtkWidget *root, *paned, *scroll, *canvas, *revealer, *side_stack, *thumb_scroll, *thumbs, *outline_list,
      *tab_pages, *tab_outline, *tabs;
  double zoom;
  ZoomMode mode, mode_before_fs;
  double zoom_before_fs;
  double *top;
  double *left;
  int doc_w, doc_h, n;
  int page;
  Slot *main, *thumb;
  gsize main_bytes, thumb_bytes;
  GThread *thread;
  GAsyncQueue *jobs, *results;
  gint alive, drain_pending;
  guint drain_id, measure_id;
  volatile gint gen;
  volatile gint vis0, vis1, tvis0, tvis1;
  guint request_timer;
  guint fade_tick;
  guint anim_tick;
  gint64 anim_start;
  double z_from, z_to, ax, ay, adx, ady;
  int anchor_page;
  double anchor_px, anchor_py;
  double s_from, s_to;
  gboolean scrolling_anim;
  double smooth_acc;
  gboolean selecting, dragged, panning;
  int sel_page, sel_mode;
  double sax, say, sbx, sby, press_x, press_y, pan_h, pan_v;
  PRect *sel;
  int n_sel;
  char *find;
  int find_flags, find_page, find_idx, n_hits;
  PRect *hits;
  int *hit_marks;
  int *counts;
  char *count_for;
  int counted;
  guint count_idle;
  GHashTable *links;
  gboolean sidebar;
  GPtrArray *outline;
  gboolean fullscreen;
  PdfEdit *edit;
  PdfForm *form;
  OdOcr *ocr;
  gboolean editing;
  int last_w, last_h;
  int inset;
  double *ttop;
  OdAiMark *mark;
  int mark_page, n_mark;
  PRect *marks;
  char **texts;
  int ai_steps;
};

static void pv_layout(PageView *pv);
static void request_visible(PageView *pv);
static void thumbs_layout(PageView *pv);
static void schedule_request(PageView *pv, int delay);

PSrc *pv_src(PageView *pv) { return pv->src; }
OdDoc *pv_doc(PageView *pv) { return pv->doc; }
GtkWidget *pv_canvas(PageView *pv) { return pv->canvas; }
PdfEdit *pv_edit(PageView *pv) { return pv->edit; }
gboolean pv_fullscreen(PageView *pv) { return pv->fullscreen; }

static int dev_scale(PageView *pv) { return MAX(1, gtk_widget_get_scale_factor(pv->canvas)); }
double pv_scale(PageView *pv) { return pv->zoom * PX_PER_PT; }
static double page_w(PageView *pv, int i) { return round(pv->src->w[i] * pv_scale(pv)); }
static double page_h(PageView *pv, int i) { return round(pv->src->h[i] * pv_scale(pv)); }

static GtkAdjustment *vadj(PageView *pv) { return gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(pv->canvas)); }
static GtkAdjustment *hadj(PageView *pv) { return gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(pv->canvas)); }

static gint job_cmp(gconstpointer a, gconstpointer b, gpointer data) {
  const Job *x = a, *y = b;
  return (x->thumb - y->thumb);
}

static gboolean drain(gpointer data);

static gpointer worker(gpointer data) {
  PageView *pv = data;
  for (;;) {
    Job *job = g_async_queue_pop(pv->jobs);
    if (job->page < 0) { g_free(job); break; }
    gboolean wanted;
    if (job->thumb) wanted = job->page >= g_atomic_int_get(&pv->tvis0) - 2 && job->page <= g_atomic_int_get(&pv->tvis1) + 2;
    else wanted = job->gen == (guint)g_atomic_int_get(&pv->gen) && job->page >= g_atomic_int_get(&pv->vis0) - 1 &&
                  job->page <= g_atomic_int_get(&pv->vis1) + 1;
    Result *r = g_new0(Result, 1);
    r->page = job->page;
    r->scale = job->scale;
    r->thumb = job->thumb;
    r->t0 = g_get_monotonic_time();
    if (wanted && g_atomic_int_get(&pv->alive)) r->surf = pv->src->render(pv->src, job->page, job->scale);
    else r->skipped = TRUE;
    g_free(job);
    g_async_queue_push(pv->results, r);
    if (g_atomic_int_compare_and_exchange(&pv->drain_pending, 0, 1))
      pv->drain_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE - 10, drain, pv, NULL);
  }
  return NULL;
}

static void evict(PageView *pv, gboolean thumbs) {
  Slot *slots = thumbs ? pv->thumb : pv->main;
  gsize *bytes = thumbs ? &pv->thumb_bytes : &pv->main_bytes;
  gsize budget = thumbs ? THUMB_BUDGET : MAIN_BUDGET;
  int v0 = thumbs ? pv->tvis0 : pv->vis0, v1 = thumbs ? pv->tvis1 : pv->vis1;
  while (*bytes > budget) {
    int far = -1, dist = -1;
    for (int i = 0; i < pv->n; i++) {
      if (!slots[i].surf) continue;
      int d = i < v0 ? v0 - i : i > v1 ? i - v1 : 0;
      if (d > dist) { dist = d; far = i; }
    }
    if (far < 0 || dist <= 0) break;
    *bytes -= (gsize)cairo_image_surface_get_stride(slots[far].surf) * cairo_image_surface_get_height(slots[far].surf);
    cairo_surface_destroy(slots[far].surf);
    slots[far].surf = NULL;
    slots[far].scale = 0;
  }
}

static gboolean fade_tick(GtkWidget *w, GdkFrameClock *clock, gpointer data) {
  PageView *pv = data;
  gint64 now = g_get_monotonic_time();
  gboolean busy = FALSE;
  for (int i = pv->vis0; i <= pv->vis1 && i < pv->n; i++)
    if (i >= 0 && pv->main[i].surf && now - pv->main[i].born < 160000) busy = TRUE;
  gtk_widget_queue_draw(pv->canvas);
  if (!busy) { pv->fade_tick = 0; return G_SOURCE_REMOVE; }
  return G_SOURCE_CONTINUE;
}

static gboolean drain(gpointer data) {
  PageView *pv = data;
  g_atomic_int_set(&pv->drain_pending, 0);
  pv->drain_id = 0;
  Result *r;
  gboolean main_changed = FALSE, thumb_changed = FALSE, rerequest = FALSE;
  while ((r = g_async_queue_try_pop(pv->results))) {
    if (r->page < pv->n) {
      Slot *s = r->thumb ? &pv->thumb[r->page] : &pv->main[r->page];
      if (s->want == r->scale) s->want = 0;
      if (r->skipped && !r->thumb && r->page >= pv->vis0 - 1 && r->page <= pv->vis1 + 1) rerequest = TRUE;
      if (r->skipped && r->thumb) thumb_changed = TRUE;
      if (r->surf && !r->thumb && r->t0 < s->forced) { cairo_surface_destroy(r->surf); r->surf = NULL; }
      if (r->surf) {
        gsize *bytes = r->thumb ? &pv->thumb_bytes : &pv->main_bytes;
        gboolean had = s->surf != NULL;
        if (s->surf) {
          *bytes -= (gsize)cairo_image_surface_get_stride(s->surf) * cairo_image_surface_get_height(s->surf);
          cairo_surface_destroy(s->surf);
        }
        cairo_surface_set_device_scale(r->surf, 1, 1);
        s->surf = r->surf;
        s->scale = r->scale;
        s->born = had || !od_animations_enabled(pv->canvas) ? 0 : g_get_monotonic_time();
        *bytes += (gsize)cairo_image_surface_get_stride(s->surf) * cairo_image_surface_get_height(s->surf);
        r->surf = NULL;
        if (r->thumb) thumb_changed = TRUE; else main_changed = TRUE;
      }
    }
    if (r->surf) cairo_surface_destroy(r->surf);
    g_free(r);
  }
  if (main_changed) {
    evict(pv, FALSE);
    if (!pv->fade_tick) pv->fade_tick = gtk_widget_add_tick_callback(pv->canvas, fade_tick, pv, NULL);
    gtk_widget_queue_draw(pv->canvas);
  }
  if (thumb_changed) {
    evict(pv, TRUE);
    gtk_widget_queue_draw(pv->thumbs);
  }
  if (rerequest) schedule_request(pv, 30);
  return G_SOURCE_REMOVE;
}

static void push_job(PageView *pv, int page, double scale, gboolean thumb) {
  Slot *s = thumb ? &pv->thumb[page] : &pv->main[page];
  if (s->want == scale || (s->surf && fabs(s->scale - scale) < 1e-6)) return;
  s->want = scale;
  Job *j = g_new0(Job, 1);
  j->page = page;
  j->scale = scale;
  j->thumb = thumb;
  j->gen = g_atomic_int_get(&pv->gen);
  g_async_queue_push_sorted(pv->jobs, j, job_cmp, NULL);
}

static void drop_slot(PageView *pv, Slot *s, gboolean thumb) {
  if (s->surf) {
    gsize b = (gsize)cairo_image_surface_get_stride(s->surf) * cairo_image_surface_get_height(s->surf);
    if (thumb) pv->thumb_bytes -= b; else pv->main_bytes -= b;
    cairo_surface_destroy(s->surf);
  }
  s->surf = NULL;
  s->scale = 0;
  s->want = 0;
}

static int viewport_w(PageView *pv) { return MAX(1, gtk_widget_get_allocated_width(pv->scroll) - (pv->fullscreen ? 0 : pv->inset)); }
static int viewport_h(PageView *pv) { return MAX(1, gtk_widget_get_allocated_height(pv->scroll)); }

static double fit_zoom(PageView *pv, gboolean page_fit) {
  double maxw = 1, maxh = 1;
  int ref = CLAMP(pv->page, 0, pv->n - 1);
  for (int i = 0; i < MIN(pv->n, 64); i++) maxw = MAX(maxw, pv->src->w[i]);
  maxh = pv->src->h[ref];
  double ref_w = pv->src->w[ref];
  int margin = pv->fullscreen ? 0 : MARGIN;
  double zw = (viewport_w(pv) - 2 * margin) / (maxw * PX_PER_PT);
  if (!page_fit) return CLAMP(zw, 0.1, 8);
  double zh = (viewport_h(pv) - (pv->fullscreen ? 0 : 2 * margin)) / (maxh * PX_PER_PT);
  double zw1 = (viewport_w(pv) - 2 * margin) / (ref_w * PX_PER_PT);
  return CLAMP(MIN(zw1, zh), 0.1, 8);
}

static double auto_zoom(PageView *pv) {
  if (pv->mode == Z_WIDTH) return fit_zoom(pv, FALSE);
  if (pv->mode == Z_PAGE) return fit_zoom(pv, TRUE);
  if (pv->src->reflowable) return fit_zoom(pv, TRUE);
  return MIN(fit_zoom(pv, FALSE), 1.25);
}

static void pv_layout(PageView *pv) {
  int n = pv->n;
  double y = pv->fullscreen ? 0 : MARGIN, maxw = 0;
  int gap = pv->fullscreen ? 0 : GAP;
  for (int i = 0; i < n; i++) maxw = MAX(maxw, page_w(pv, i));
  int vw = viewport_w(pv);
  int margin = pv->fullscreen ? 0 : MARGIN;
  pv->doc_w = MAX(vw, (int)maxw + 2 * margin);
  for (int i = 0; i < n; i++) {
    pv->top[i] = y;
    pv->left[i] = floor((pv->doc_w - page_w(pv, i)) / 2);
    double ph = page_h(pv, i);
    if (pv->fullscreen) {
      double slot = MAX(viewport_h(pv), ph);
      pv->top[i] = y + floor((slot - ph) / 2);
      y += slot;
    } else y += ph + gap;
  }
  pv->top[n] = y;
  pv->doc_h = (int)(y - gap + margin);
  if (pv->fullscreen) pv->doc_h = (int)y;
  gtk_layout_set_size(GTK_LAYOUT(pv->canvas), pv->doc_w + (pv->fullscreen ? 0 : pv->inset), pv->doc_h);
  if (pv->edit) pdfedit_moved(pv->edit);
  pdfform_moved(pv->form);
}

static int page_at_y(PageView *pv, double y) {
  int lo = 0, hi = pv->n - 1;
  while (lo < hi) {
    int mid = (lo + hi + 1) / 2;
    if (pv->top[mid] <= y) lo = mid; else hi = mid - 1;
  }
  return lo;
}

int pv_page_at(PageView *pv, double x, double y, double *px, double *py) {
  int i = page_at_y(pv, y);
  double s = pv_scale(pv);
  if (px) *px = (x - pv->left[i]) / s;
  if (py) *py = (y - pv->top[i]) / s;
  if (y < pv->top[i] || y > pv->top[i] + page_h(pv, i) || x < pv->left[i] || x > pv->left[i] + page_w(pv, i)) return -1 - i;
  return i;
}

void pv_to_canvas(PageView *pv, int page, double px, double py, double *x, double *y) {
  double s = pv_scale(pv);
  *x = pv->left[page] + px * s;
  *y = pv->top[page] + py * s;
}

static void update_current_page(PageView *pv) {
  double v = gtk_adjustment_get_value(vadj(pv));
  double probe = v + viewport_h(pv) * 0.35;
  int p = page_at_y(pv, probe);
  if (v <= 1) p = 0;
  if (v + viewport_h(pv) >= pv->doc_h - 1) p = MAX(p, page_at_y(pv, pv->doc_h - 1));
  if (p != pv->page) {
    pv->page = p;
    od_doc_changed(pv->doc);
    gtk_widget_queue_draw(pv->thumbs);
  }
}

static gboolean request_now(gpointer data) {
  PageView *pv = data;
  pv->request_timer = 0;
  request_visible(pv);
  return G_SOURCE_REMOVE;
}

static void request_visible(PageView *pv) {
  if (!pv->n || !gtk_widget_get_realized(pv->canvas)) return;
  double v = gtk_adjustment_get_value(vadj(pv));
  int a = page_at_y(pv, v), b = page_at_y(pv, v + viewport_h(pv));
  g_atomic_int_set(&pv->vis0, a);
  g_atomic_int_set(&pv->vis1, b);
  double scale = pv_scale(pv) * dev_scale(pv);
  for (int i = a; i <= b; i++) push_job(pv, i, scale, FALSE);
  if (b + 1 < pv->n) push_job(pv, b + 1, scale, FALSE);
  if (a > 0) push_job(pv, a - 1, scale, FALSE);
}

static void schedule_request(PageView *pv, int delay) {
  if (pv->request_timer) g_source_remove(pv->request_timer);
  pv->request_timer = g_timeout_add(delay, request_now, pv);
}

static void zoom_changed(PageView *pv) {
  g_atomic_int_inc(&pv->gen);
  for (int i = 0; i < pv->n; i++) pv->main[i].want = 0;
  od_doc_changed(pv->doc);
}

static void set_zoom_at(PageView *pv, double z, double vx, double vy) {
  z = CLAMP(z, 0.1, 8);
  GtkAdjustment *va = vadj(pv), *ha = hadj(pv);
  double cx = gtk_adjustment_get_value(ha) + vx, cy = gtk_adjustment_get_value(va) + vy;
  double px, py;
  int page = pv_page_at(pv, cx, cy, &px, &py);
  if (page < 0) page = -page - 1;
  pv->zoom = z;
  pv_layout(pv);
  double nx, ny;
  pv_to_canvas(pv, page, px, py, &nx, &ny);
  gtk_adjustment_set_upper(ha, pv->doc_w);
  gtk_adjustment_set_upper(va, pv->doc_h);
  gtk_adjustment_set_value(ha, nx - vx);
  gtk_adjustment_set_value(va, ny - vy);
  zoom_changed(pv);
  gtk_widget_queue_draw(pv->canvas);
  schedule_request(pv, 90);
}

static gboolean anim_tick(GtkWidget *w, GdkFrameClock *clock, gpointer data) {
  PageView *pv = data;
  double t = (g_get_monotonic_time() - pv->anim_start) / 190000.0;
  double e = od_ease_out_cubic(t);
  if (pv->scrolling_anim) {
    gtk_adjustment_set_value(vadj(pv), pv->s_from + (pv->s_to - pv->s_from) * e);
  } else {
    set_zoom_at(pv, pv->z_from * pow(pv->z_to / pv->z_from, e), pv->ax, pv->ay);
  }
  if (t >= 1) {
    pv->anim_tick = 0;
    schedule_request(pv, 0);
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static void stop_anim(PageView *pv) {
  if (pv->anim_tick) gtk_widget_remove_tick_callback(pv->canvas, pv->anim_tick);
  pv->anim_tick = 0;
}

static void animate_zoom(PageView *pv, double z) {
  stop_anim(pv);
  z = CLAMP(z, 0.1, 8);
  if (!od_animations_enabled(pv->canvas) || !gtk_widget_get_mapped(pv->canvas)) {
    set_zoom_at(pv, z, viewport_w(pv) / 2.0, viewport_h(pv) / 2.0);
    return;
  }
  pv->scrolling_anim = FALSE;
  pv->z_from = pv->zoom;
  pv->z_to = z;
  pv->ax = viewport_w(pv) / 2.0;
  pv->ay = viewport_h(pv) / 2.0;
  pv->anim_start = g_get_monotonic_time();
  pv->anim_tick = gtk_widget_add_tick_callback(pv->canvas, anim_tick, pv, NULL);
}

static void scroll_to(PageView *pv, double y, gboolean animate) {
  stop_anim(pv);
  GtkAdjustment *va = vadj(pv);
  y = CLAMP(y, 0, MAX(0, gtk_adjustment_get_upper(va) - gtk_adjustment_get_page_size(va)));
  if (!animate || !od_animations_enabled(pv->canvas) || fabs(y - gtk_adjustment_get_value(va)) > viewport_h(pv) * 6) {
    gtk_adjustment_set_value(va, y);
    return;
  }
  pv->scrolling_anim = TRUE;
  pv->s_from = gtk_adjustment_get_value(va);
  pv->s_to = y;
  pv->anim_start = g_get_monotonic_time();
  pv->anim_tick = gtk_widget_add_tick_callback(pv->canvas, anim_tick, pv, NULL);
}

static void goto_page_y(PageView *pv, int page, double y_pt, gboolean animate) {
  page = CLAMP(page, 0, pv->n - 1);
  double y = pv->top[page] + y_pt * pv_scale(pv) - (pv->fullscreen ? 0 : MARGIN);
  if (pv->fullscreen && y_pt == 0) y = page == 0 ? 0 : pv->top[page] - floor((MAX(viewport_h(pv), page_h(pv, page)) - page_h(pv, page)) / 2);
  scroll_to(pv, y, animate);
  if (!animate || !od_animations_enabled(pv->canvas)) {
    pv->page = page;
    od_doc_changed(pv->doc);
  }
}

static void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

static void paint_rects(PageView *pv, cairo_t *cr, int page, PRect *r, int n, double R, double G, double B, double A) {
  double s = pv_scale(pv);
  cairo_set_source_rgba(cr, R, G, B, A);
  for (int i = 0; i < n; i++) {
    double x = pv->left[page] + r[i].x0 * s, y = pv->top[page] + r[i].y0 * s;
    cairo_rectangle(cr, x, y, (r[i].x1 - r[i].x0) * s, (r[i].y1 - r[i].y0) * s);
  }
  cairo_fill(cr);
}

static gboolean match_rects(PageView *pv, int match, int *from, int *n) {
  *n = 0;
  for (int i = 0; match >= 0 && i < pv->n_hits; i++)
    if (pv->hit_marks[i] == match && !(*n)++) *from = i;
  return *n > 0;
}

static void draw_mark(PageView *pv, cairo_t *cr, gboolean dark) {
  GdkRectangle r[64];
  double s = pv_scale(pv), x = pv->left[pv->mark_page], y = pv->top[pv->mark_page];
  int n = MIN(pv->n_mark, 64);
  for (int i = 0; i < n; i++)
    r[i] = (GdkRectangle){x + pv->marks[i].x0 * s, y + pv->marks[i].y0 * s, (pv->marks[i].x1 - pv->marks[i].x0) * s, (pv->marks[i].y1 - pv->marks[i].y0) * s};
  if (!n) r[n++] = (GdkRectangle){x + 6, y + 6, page_w(pv, pv->mark_page) - 12, page_h(pv, pv->mark_page) - 12};
  od_ai_mark_draw(pv->mark, cr, r, n, dark, 1);
}

static gboolean canvas_draw(GtkWidget *w, cairo_t *cr, PageView *pv) {
  GdkWindow *bin = gtk_layout_get_bin_window(GTK_LAYOUT(w));
  if (!gtk_cairo_should_draw_window(cr, bin)) return FALSE;
  gtk_cairo_transform_to_window(cr, w, bin);
  od_src_canvas(cr);
  cairo_paint(cr);
  double x1, y1, x2, y2;
  cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
  if (!pv->n) return FALSE;
  int a = page_at_y(pv, y1), b = page_at_y(pv, y2);
  gint64 now = g_get_monotonic_time();
  int ds = dev_scale(pv), mode = od_setting_int("night", 0), tint = pv->src->has_text ? od_setting_int("page_tint", 0) : 0;
  gboolean night = pv->src->has_text && (mode == 2 || (mode == 1 && pv->src->reflowable));
  for (int i = a; i <= b; i++) {
    double x = pv->left[i], y = pv->top[i], pw = page_w(pv, i), ph = page_h(pv, i);
    cairo_save(cr);
    cairo_rectangle(cr, x, y, pw, ph);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill(cr);
    Slot *s = &pv->main[i];
    cairo_surface_t *surf = s->surf;
    double k = 0;
    if (surf) k = pw / cairo_image_surface_get_width(surf);
    else if (pv->thumb[i].surf) surf = pv->thumb[i].surf, k = pw / cairo_image_surface_get_width(surf);
    if (surf) {
      cairo_rectangle(cr, x, y, pw, ph);
      cairo_clip(cr);
      cairo_translate(cr, x, y);
      cairo_scale(cr, k, k);
      cairo_set_source_surface(cr, surf, 0, 0);
      cairo_pattern_set_filter(cairo_get_source(cr), fabs(k * ds - 1) < 0.01 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
      double alpha = s->surf && s->born ? CLAMP((now - s->born) / 160000.0, 0, 1) : 1;
      cairo_paint_with_alpha(cr, alpha);
    }
    cairo_restore(cr);
    if (tint && !night) {
      cairo_save(cr);
      cairo_rectangle(cr, x, y, pw, ph);
      cairo_set_operator(cr, CAIRO_OPERATOR_MULTIPLY);
      if (tint == 1) cairo_set_source_rgb(cr, .984, .953, .886); else cairo_set_source_rgb(cr, .937, .866, .737);
      cairo_fill(cr);
      cairo_restore(cr);
    }
    if (night) {
      cairo_save(cr);
      cairo_rectangle(cr, x, y, pw, ph);
      cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
      cairo_set_source_rgb(cr, 1, 1, 1);
      cairo_fill(cr);
      if (!od_theme_light()) {
        cairo_rectangle(cr, x, y, pw, ph);
        cairo_set_operator(cr, CAIRO_OPERATOR_SCREEN);
        od_src(cr, .05, 1);
        cairo_fill(cr);
      }
      cairo_restore(cr);
    }
    if (od_ai_mark_visible(pv->mark) && pv->mark_page == i) draw_mark(pv, cr, night);
    if (pv->n_hits && pv->find_page == i) {
      paint_rects(pv, cr, i, pv->hits, pv->n_hits, 1.0, 0.82, 0.0, 0.38);
      int a0, n0;
      if (match_rects(pv, pv->find_idx, &a0, &n0)) paint_rects(pv, cr, i, &pv->hits[a0], n0, 1.0, 0.45, 0.0, 0.45);
    }
    if (pv->n_sel && pv->sel_page == i) paint_rects(pv, cr, i, pv->sel, pv->n_sel, 0, 0.48, 1, 0.32);
  }
  if (pv->form) pdfform_draw(pv->form, cr, a, b);
  if (pv->edit && !pv->fullscreen) pdfedit_draw(pv->edit, cr);
  if (a != g_atomic_int_get(&pv->vis0) || b != g_atomic_int_get(&pv->vis1)) schedule_request(pv, 0);
  return FALSE;
}

#define THUMB_GAP 22

static double thumb_h(PageView *pv, int i) { return round(pv->src->h[i] * THUMB_W / pv->src->w[i]); }

static void thumbs_layout(PageView *pv) {
  pv->ttop = g_renew(double, pv->ttop, pv->n + 1);
  double y = 14;
  for (int i = 0; i < pv->n; i++) {
    pv->ttop[i] = y;
    y += thumb_h(pv, i) + THUMB_GAP + 6;
  }
  pv->ttop[pv->n] = y;
  gtk_layout_set_size(GTK_LAYOUT(pv->thumbs), SIDEBAR_W - 2, (int)y);
}

static int thumb_at(PageView *pv, double y) {
  int lo = 0, hi = pv->n - 1;
  while (lo < hi) {
    int mid = (lo + hi + 1) / 2;
    if (pv->ttop[mid] <= y) lo = mid; else hi = mid - 1;
  }
  return lo;
}

static gboolean thumbs_draw(GtkWidget *w, cairo_t *cr, PageView *pv) {
  GdkWindow *bin = gtk_layout_get_bin_window(GTK_LAYOUT(w));
  if (!gtk_cairo_should_draw_window(cr, bin)) return FALSE;
  gtk_cairo_transform_to_window(cr, w, bin);
  double x1, y1, x2, y2;
  cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
  if (!pv->ttop) return FALSE;
  int a = thumb_at(pv, y1), b = thumb_at(pv, y2);
  g_atomic_int_set(&pv->tvis0, a);
  g_atomic_int_set(&pv->tvis1, b);
  int ds = dev_scale(pv);
  int width = gtk_widget_get_allocated_width(w);
  PangoLayout *pl = gtk_widget_create_pango_layout(w, NULL);
  PangoFontDescription *fd = pango_font_description_from_string("Sans 9");
  pango_font_description_set_weight(fd, PANGO_WEIGHT_SEMIBOLD);
  pango_layout_set_font_description(pl, fd);
  for (int i = a; i <= b; i++) {
    double th = thumb_h(pv, i), x = floor((width - THUMB_W) / 2.0), y = pv->ttop[i];
    gboolean cur = i == pv->page;
    if (cur) {
      od_src(cr, 1, 1);
      rounded(cr, x - 4, y - 4, THUMB_W + 8, th + 8, 4);
      cairo_set_line_width(cr, 2);
      cairo_stroke(cr);
    }
    cairo_rectangle(cr, x, y, THUMB_W, th);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_fill(cr);
    Slot *s = &pv->thumb[i];
    if (s->surf) {
      double k = THUMB_W / (double)cairo_image_surface_get_width(s->surf);
      cairo_save(cr);
      cairo_rectangle(cr, x, y, THUMB_W, th);
      cairo_clip(cr);
      cairo_translate(cr, x, y);
      cairo_scale(cr, k, k);
      cairo_set_source_surface(cr, s->surf, 0, 0);
      cairo_paint(cr);
      cairo_restore(cr);
    }
    if (!s->surf || s->scale < 0) push_job(pv, i, THUMB_W / pv->src->w[i] * ds, TRUE);
    if (!cur) {
      cairo_rectangle(cr, x - .5, y - .5, THUMB_W + 1, th + 1);
      od_src(cr, 1, .16);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
    }
    char num[16];
    g_snprintf(num, sizeof num, "%d", i + 1);
    pango_layout_set_text(pl, num, -1);
    int lw, lh;
    pango_layout_get_pixel_size(pl, &lw, &lh);
    cairo_move_to(cr, (width - lw) / 2.0, y + th + 6);
    od_src(cr, cur ? 1 : .55, 1);
    pango_cairo_show_layout(cr, pl);
  }
  pango_font_description_free(fd);
  g_object_unref(pl);
  return FALSE;
}

static gboolean thumbs_press(GtkWidget *w, GdkEventButton *e, PageView *pv) {
  if (e->button != 1 || !pv->ttop) return FALSE;
  int i = thumb_at(pv, e->y);
  goto_page_y(pv, i, 0, TRUE);
  pv->page = i;
  od_doc_changed(pv->doc);
  gtk_widget_queue_draw(w);
  return TRUE;
}

static void thumbs_follow(PageView *pv) {
  if (!pv->sidebar || !pv->ttop) return;
  GtkAdjustment *a = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(pv->thumbs));
  double top = pv->ttop[pv->page], bottom = pv->ttop[pv->page + 1];
  double v = gtk_adjustment_get_value(a), ps = gtk_adjustment_get_page_size(a);
  if (ps <= 1) return;
  if (top < v + 8) gtk_adjustment_set_value(a, top - 12);
  else if (bottom > v + ps) gtk_adjustment_set_value(a, bottom - ps + 4);
}

static void outline_row_activated(GtkListBox *box, GtkListBoxRow *row, PageView *pv) {
  int page = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "od-page"));
  if (page >= 0) goto_page_y(pv, page, 0, TRUE);
}

static void build_outline(PageView *pv) {
  if (pv->outline) return;
  pv->outline = pv->src->outline ? pv->src->outline(pv->src) : g_ptr_array_new();
  for (guint i = 0; i < pv->outline->len; i++) {
    POutline *o = pv->outline->pdata[i];
    GtkWidget *row = gtk_list_box_row_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *l = gtk_label_new(o->title);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_widget_set_margin_start(box, 8 + MIN(o->depth, 5) * 12);
    gtk_style_context_add_class(gtk_widget_get_style_context(l), o->depth ? "od-outline-sub" : "od-outline-top");
    gtk_box_pack_start(GTK_BOX(box), l, TRUE, TRUE, 0);
    if (o->page >= 0) {
      char num[16];
      g_snprintf(num, sizeof num, "%d", o->page + 1);
      GtkWidget *pn = gtk_label_new(num);
      gtk_style_context_add_class(gtk_widget_get_style_context(pn), "od-outline-page");
      gtk_box_pack_end(GTK_BOX(box), pn, FALSE, FALSE, 0);
    }
    gtk_container_add(GTK_CONTAINER(row), box);
    g_object_set_data(G_OBJECT(row), "od-page", GINT_TO_POINTER(o->page));
    gtk_container_add(GTK_CONTAINER(pv->outline_list), row);
  }
  gtk_widget_show_all(pv->outline_list);
  gtk_widget_set_visible(pv->tabs, pv->outline->len > 0);
}

static void side_tab(GtkWidget *b, PageView *pv) {
  gboolean outline = b == pv->tab_outline;
  if (!gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b))) {
    if ((outline && !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(pv->tab_pages))) ||
        (!outline && !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(pv->tab_outline))))
      gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), TRUE);
    return;
  }
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(outline ? pv->tab_pages : pv->tab_outline), FALSE);
  gtk_stack_set_visible_child_name(GTK_STACK(pv->side_stack), outline ? "outline" : "pages");
}

static GArray *links_for(PageView *pv, int page) {
  GArray *l = g_hash_table_lookup(pv->links, GINT_TO_POINTER(page));
  if (!l && pv->src->links) {
    l = pv->src->links(pv->src, page);
    g_hash_table_insert(pv->links, GINT_TO_POINTER(page), l);
  }
  return l;
}

static PLink *link_at(PageView *pv, double x, double y) {
  double px, py;
  int page = pv_page_at(pv, x, y, &px, &py);
  if (page < 0) return NULL;
  GArray *links = links_for(pv, page);
  for (guint i = 0; links && i < links->len; i++) {
    PLink *l = &g_array_index(links, PLink, i);
    if (px >= l->rect.x0 && px <= l->rect.x1 && py >= l->rect.y0 && py <= l->rect.y1) return l;
  }
  return NULL;
}

void pv_set_cursor(PageView *pv, const char *name) {
  GdkWindow *bin = gtk_layout_get_bin_window(GTK_LAYOUT(pv->canvas));
  if (!bin) return;
  GdkCursor *c = name ? gdk_cursor_new_from_name(gtk_widget_get_display(pv->canvas), name) : NULL;
  gdk_window_set_cursor(bin, c);
  if (c) g_object_unref(c);
}

void pv_clear_selection(PageView *pv) {
  pv->n_sel = 0;
  gtk_widget_queue_draw(pv->canvas);
}

static void update_selection(PageView *pv) {
  if (!pv->src->select) return;
  pv->n_sel = pv->src->select(pv->src, pv->sel_page, pv->sax, pv->say, pv->sbx, pv->sby, pv->sel_mode, pv->sel, MAX_RECTS);
  gtk_widget_queue_draw(pv->canvas);
}

static void copy_selection(PageView *pv) {
  if (!pv->n_sel || !pv->src->copy) return;
  char *t = pv->src->copy(pv->src, pv->sel_page, pv->sax, pv->say, pv->sbx, pv->sby, pv->sel_mode);
  if (t && *t) {
    gtk_clipboard_set_text(gtk_widget_get_clipboard(pv->canvas, GDK_SELECTION_CLIPBOARD), t, -1);
    od_toast(pv->canvas, _("Скопировано"));
  }
  g_free(t);
}

static gboolean canvas_press(GtkWidget *w, GdkEventButton *e, PageView *pv) {
  if (e->window != gtk_layout_get_bin_window(GTK_LAYOUT(w))) return FALSE;
  gtk_widget_grab_focus(w);
  if (pv->edit && !pv->fullscreen && pdfedit_press(pv->edit, e)) return TRUE;
  if (pv->form && pdfform_press(pv->form, e)) return TRUE;
  if (e->button == 2 || (e->button == 1 && !psrc_readable(pv->src))) {
    pv->panning = TRUE;
    pv->press_x = e->x_root; pv->press_y = e->y_root;
    pv->pan_h = gtk_adjustment_get_value(hadj(pv));
    pv->pan_v = gtk_adjustment_get_value(vadj(pv));
    pv_set_cursor(pv, "grabbing");
    return TRUE;
  }
  if (e->button != 1) return FALSE;
  if (pv->fullscreen && !pv->editing) {
    pv->press_x = e->x; pv->press_y = e->y;
    pv->dragged = FALSE;
    pv->selecting = FALSE;
    return TRUE;
  }
  double px, py;
  int page = pv_page_at(pv, e->x, e->y, &px, &py);
  pv->dragged = FALSE;
  pv->press_x = e->x; pv->press_y = e->y;
  if (page < 0) { pv_clear_selection(pv); return TRUE; }
  pv->selecting = TRUE;
  pv->sel_page = page;
  pv->sax = pv->sbx = px;
  pv->say = pv->sby = py;
  pv->sel_mode = e->type == GDK_3BUTTON_PRESS ? PSEL_LINES : e->type == GDK_2BUTTON_PRESS ? PSEL_WORDS : PSEL_CHARS;
  if (pv->sel_mode != PSEL_CHARS) { pv->dragged = TRUE; update_selection(pv); }
  else pv_clear_selection(pv);
  return TRUE;
}

static gboolean canvas_motion(GtkWidget *w, GdkEventMotion *e, PageView *pv) {
  if (pv->edit && !pv->fullscreen && !pv->panning && !pv->selecting && pdfedit_motion(pv->edit, e)) return TRUE;
  if (pv->panning) {
    gtk_adjustment_set_value(hadj(pv), pv->pan_h - (e->x_root - pv->press_x));
    gtk_adjustment_set_value(vadj(pv), pv->pan_v - (e->y_root - pv->press_y));
    return TRUE;
  }
  if (pv->selecting) {
    if (fabs(e->x - pv->press_x) + fabs(e->y - pv->press_y) > 3) pv->dragged = TRUE;
    if (!pv->dragged) return TRUE;
    double s = pv_scale(pv);
    pv->sbx = (e->x - pv->left[pv->sel_page]) / s;
    pv->sby = (e->y - pv->top[pv->sel_page]) / s;
    update_selection(pv);
    double v = gtk_adjustment_get_value(vadj(pv)), vy = e->y - v;
    if (vy < 20) gtk_adjustment_set_value(vadj(pv), v - 18);
    else if (vy > viewport_h(pv) - 20) gtk_adjustment_set_value(vadj(pv), v + 18);
    return TRUE;
  }
  const char *over = pv->form ? pdfform_hover(pv->form, e->x, e->y) : NULL;
  if (over) { pv_set_cursor(pv, over); return FALSE; }
  PLink *l = link_at(pv, e->x, e->y);
  double px, py;
  int page = pv_page_at(pv, e->x, e->y, &px, &py);
  pv_set_cursor(pv, l ? "pointer" : (page >= 0 && psrc_readable(pv->src) && !pv->fullscreen) ? "text" : NULL);
  return FALSE;
}

static gboolean canvas_release(GtkWidget *w, GdkEventButton *e, PageView *pv) {
  if (pv->edit && pdfedit_release(pv->edit, e)) return TRUE;
  if (pv->panning) {
    pv->panning = FALSE;
    pv_set_cursor(pv, NULL);
    return TRUE;
  }
  if (e->button != 1) return FALSE;
  gboolean was_selecting = pv->selecting;
  pv->selecting = FALSE;
  if (pv->dragged) return TRUE;
  PLink *l = link_at(pv, e->x, e->y);
  if (l) {
    if (l->uri) od_open_link(w, l->uri);
    else if (l->page >= 0) goto_page_y(pv, l->page, l->y, TRUE);
    return TRUE;
  }
  if (pv->fullscreen && !was_selecting) {
    int next = pv->page + (e->x < viewport_w(pv) * 0.25 ? -1 : 1);
    goto_page_y(pv, next, 0, TRUE);
  }
  return TRUE;
}

static gboolean canvas_scroll(GtkWidget *w, GdkEventScroll *e, PageView *pv) {
  if (!(e->state & GDK_CONTROL_MASK)) {
    if (pv->fullscreen && e->direction != GDK_SCROLL_SMOOTH) {
      goto_page_y(pv, pv->page + (e->direction == GDK_SCROLL_DOWN ? 1 : -1), 0, TRUE);
      return TRUE;
    }
    stop_anim(pv);
    return FALSE;
  }
  double factor = 1;
  if (e->direction == GDK_SCROLL_UP) factor = 1.12;
  else if (e->direction == GDK_SCROLL_DOWN) factor = 1 / 1.12;
  else if (e->direction == GDK_SCROLL_SMOOTH) factor = pow(1.12, -e->delta_y);
  stop_anim(pv);
  pv->mode = Z_MANUAL;
  set_zoom_at(pv, pv->zoom * factor, e->x - gtk_adjustment_get_value(hadj(pv)), e->y - gtk_adjustment_get_value(vadj(pv)));
  return TRUE;
}

static void canvas_size(GtkWidget *w, GdkRectangle *a, PageView *pv) {
  if (a->width == pv->last_w && a->height == pv->last_h) return;
  pv->last_w = a->width;
  pv->last_h = a->height;
  if (pv->mode != Z_MANUAL) {
    double z = auto_zoom(pv);
    double v = gtk_adjustment_get_value(vadj(pv));
    int page = page_at_y(pv, v);
    double rel = (v - pv->top[page]) / MAX(1, page_h(pv, page));
    pv->zoom = z;
    pv_layout(pv);
    gtk_adjustment_set_value(vadj(pv), pv->top[page] + rel * page_h(pv, page));
    zoom_changed(pv);
  } else pv_layout(pv);
  schedule_request(pv, 60);
}

static void op_set_inset(OdDoc *doc, int end) {
  PageView *pv = doc->priv;
  if (pv->inset == end) return;
  pv->inset = end;
  pv->last_w = 0;
  GtkAllocation a;
  gtk_widget_get_allocation(pv->canvas, &a);
  if (a.width > 1) canvas_size(pv->canvas, &a, pv);
  gtk_widget_queue_draw(pv->canvas);
}

static void vadj_changed(GtkAdjustment *a, PageView *pv) {
  update_current_page(pv);
  thumbs_follow(pv);
}

static const double steps[] = {0.25, 0.33, 0.5, 0.67, 0.75, 0.8, 0.9, 1.0, 1.1, 1.25, 1.5, 1.75, 2.0, 2.5, 3.0, 4.0, 5.0, 6.0, 8.0};

static void op_zoom(OdDoc *doc, OdZoom how) {
  PageView *pv = doc->priv;
  double z = pv->zoom;
  if (how == OD_ZOOM_IN) {
    for (guint i = 0; i < G_N_ELEMENTS(steps); i++) if (steps[i] > z + 0.01) { z = steps[i]; break; }
    pv->mode = Z_MANUAL;
  } else if (how == OD_ZOOM_OUT) {
    for (int i = G_N_ELEMENTS(steps) - 1; i >= 0; i--) if (steps[i] < z - 0.01) { z = steps[i]; break; }
    pv->mode = Z_MANUAL;
  } else if (how == OD_ZOOM_RESET) {
    z = 1.0;
    pv->mode = Z_MANUAL;
  } else {
    pv->mode = pv->mode == Z_WIDTH ? Z_PAGE : Z_WIDTH;
    z = auto_zoom(pv);
  }
  animate_zoom(pv, z);
}

static double op_get_zoom(OdDoc *doc) { return ((PageView *)doc->priv)->zoom; }
static int op_get_page(OdDoc *doc) { return ((PageView *)doc->priv)->page; }
static int op_get_n_pages(OdDoc *doc) { return ((PageView *)doc->priv)->n; }
static void op_goto_page(OdDoc *doc, int page) {
  PageView *pv = doc->priv;
  goto_page_y(pv, page, 0, TRUE);
  pv->page = CLAMP(page, 0, pv->n - 1);
  od_doc_changed(doc);
}

static int find_on(PageView *pv, int page, const char *text, int flags) {
  return pv->src->find(pv->src, page, text, flags, pv->hits, pv->hit_marks, MAX_RECTS);
}

static int matches(const int *marks, int n) { return n ? marks[n - 1] + 1 : 0; }

static int find_flags(OdDoc *doc) { return (doc->find_case ? PFIND_CASE : 0) | (doc->find_word ? PFIND_WORD : 0); }

static gboolean op_find(OdDoc *doc, const char *text, gboolean back) {
  PageView *pv = doc->priv;
  if (!text || !*text || !pv->src->find) {
    g_clear_pointer(&pv->find, g_free);
    pv->n_hits = 0;
    gtk_widget_queue_draw(pv->canvas);
    return FALSE;
  }
  int flags = find_flags(doc), m = matches(pv->hit_marks, pv->n_hits);
  gboolean fresh = g_strcmp0(text, pv->find) != 0 || flags != pv->find_flags;
  if (fresh) {
    g_free(pv->find);
    pv->find = g_strdup(text);
    pv->find_flags = flags;
    pv->find_page = pv->page;
    pv->n_hits = find_on(pv, pv->find_page, text, flags);
    pv->find_idx = back ? matches(pv->hit_marks, pv->n_hits) - 1 : 0;
  } else if (m && (back ? pv->find_idx > 0 : pv->find_idx + 1 < m)) {
    pv->find_idx += back ? -1 : 1;
  } else pv->n_hits = 0;
  if (!pv->n_hits) {
    int start = CLAMP(pv->find_page, 0, pv->n - 1);
    for (int k = 1; k <= pv->n; k++) {
      int p = ((start + (back ? -k : k)) % pv->n + pv->n) % pv->n;
      int n = find_on(pv, p, text, flags);
      if (n) {
        pv->find_page = p;
        pv->n_hits = n;
        pv->find_idx = back ? matches(pv->hit_marks, n) - 1 : 0;
        break;
      }
    }
  }
  if (!pv->n_hits) {
    gtk_widget_queue_draw(pv->canvas);
    od_ocr_searched(pv->ocr);
    return FALSE;
  }
  int at = 0, cnt;
  match_rects(pv, pv->find_idx, &at, &cnt);
  PRect r = pv->hits[at];
  double x, y;
  pv_to_canvas(pv, pv->find_page, r.x0, r.y0, &x, &y);
  double v = gtk_adjustment_get_value(vadj(pv));
  if (y < v + 40 || y > v + viewport_h(pv) - 60) scroll_to(pv, y - viewport_h(pv) * 0.35, TRUE);
  double h = gtk_adjustment_get_value(hadj(pv));
  if (x < h || x > h + viewport_w(pv) - 40) gtk_adjustment_set_value(hadj(pv), x - viewport_w(pv) / 2.0);
  gtk_widget_queue_draw(pv->canvas);
  return TRUE;
}

static void counts_drop(PageView *pv) {
  if (pv->count_idle) g_source_remove(pv->count_idle);
  pv->count_idle = 0;
  g_clear_pointer(&pv->counts, g_free);
  g_clear_pointer(&pv->count_for, g_free);
  pv->counted = 0;
}

static void count_more(PageView *pv, gint64 budget) {
  PRect *hits = g_new(PRect, MAX_RECTS);
  int *marks = g_new(int, MAX_RECTS);
  gint64 until = g_get_monotonic_time() + budget;
  do {
    int p = pv->counted++;
    pv->counts[p] = matches(marks, pv->src->find(pv->src, p, pv->count_for + 1, pv->count_for[0] - '0', hits, marks, MAX_RECTS));
  } while (pv->counted < pv->n && g_get_monotonic_time() < until);
  g_free(hits);
  g_free(marks);
}

static gboolean count_idle(gpointer data) {
  PageView *pv = data;
  count_more(pv, 12000);
  if (pv->counted < pv->n) return G_SOURCE_CONTINUE;
  pv->count_idle = 0;
  od_doc_changed(pv->doc);
  return G_SOURCE_REMOVE;
}

static int op_find_count(OdDoc *doc, const char *text, int *current) {
  PageView *pv = doc->priv;
  if (current) *current = 0;
  if (!text || !*text || !pv->src->find) { counts_drop(pv); return 0; }
  char *key = g_strdup_printf("%d%s", find_flags(doc), text);
  if (g_strcmp0(key, pv->count_for)) {
    counts_drop(pv);
    pv->count_for = key;
    pv->counts = g_new0(int, pv->n);
    count_more(pv, 80000);
    if (pv->counted < pv->n) pv->count_idle = g_idle_add_full(G_PRIORITY_LOW, count_idle, pv, NULL);
  } else g_free(key);
  int all = 0;
  for (int i = 0; i < pv->counted; i++) {
    if (current && pv->n_hits && i == pv->find_page && !g_strcmp0(pv->find, text)) *current = all + pv->find_idx + 1;
    all += pv->counts[i];
  }
  return all;
}

static int op_print_begin(OdDoc *doc, OdPrintJob *job, GError **error) {
  PageView *pv = doc->priv;
  pdfform_commit(pv->form);
  if (pv->edit) pdfedit_commit(pv->edit);
  return pv->n;
}

static void op_print_size(OdDoc *doc, OdPrintJob *job, int page, double *w, double *h) {
  PSrc *s = ((PageView *)doc->priv)->src;
  if (page >= s->measured && s->measure) s->measure(s, s->measured, page + 1);
  page = CLAMP(page, 0, s->n - 1);
  *w = s->w[page];
  *h = s->h[page];
}

static void op_print_page(OdDoc *doc, OdPrintJob *job, int page, cairo_t *cr) { psrc_print_page(((PageView *)doc->priv)->src, page, cr); }
static void op_print_end(OdDoc *doc, OdPrintJob *job) {}

static gboolean op_print_pdf(OdDoc *doc, OdPrintJob *job, const int *pages, int n, const char *path, GError **error) {
  PdfCopy *c = pdfcopy_new(((PageView *)doc->priv)->src, pages, n, NULL, NULL, error);
  gboolean ok = c && pdfcopy_save(c, path, error);
  pdfcopy_free(c);
  return ok;
}

static gboolean op_draft(OdDoc *doc, const char *path, GError **error) {
  PageView *pv = doc->priv;
  if (!psrc_is_pdf(pv->src)) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Этот формат нельзя сохранить"));
    return FALSE;
  }
  char *tmp = g_strdup_printf("%s.tmp", path);
  gboolean ok = pdfout_write(pv->src, tmp, 0600, error);
  if (ok && g_rename(tmp, path)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", g_strerror(errno));
    ok = FALSE;
  }
  if (!ok) g_unlink(tmp);
  g_free(tmp);
  return ok;
}

static void op_cover_area(OdDoc *doc, GdkRectangle *area) {
  PageView *pv = doc->priv;
  if (!pv->note || !gtk_widget_get_visible(pv->note)) return;
  int h = gtk_widget_get_allocated_height(pv->note);
  area->y += h;
  area->height = MAX(1, area->height - h);
}

static void op_set_sidebar(OdDoc *doc, gboolean shown) {
  PageView *pv = doc->priv;
  pv->sidebar = shown;
  if (shown) {
    if (!pv->ttop) thumbs_layout(pv);
    build_outline(pv);
  }
  gtk_revealer_set_reveal_child(GTK_REVEALER(pv->revealer), shown && !pv->fullscreen);
  if (shown) thumbs_follow(pv);
}

static void op_set_fullscreen(OdDoc *doc, gboolean fs) {
  PageView *pv = doc->priv;
  if (pv->fullscreen == fs) return;
  int page = pv->page;
  pdfform_commit(pv->form);
  pv->fullscreen = fs;
  if (pv->note && pv->note_owner) gtk_widget_set_visible(pv->note, !fs);
  if (fs) {
    pv->mode_before_fs = pv->mode;
    pv->zoom_before_fs = pv->zoom;
    pv->mode = Z_PAGE;
    gtk_revealer_set_reveal_child(GTK_REVEALER(pv->revealer), FALSE);
  } else {
    pv->mode = pv->mode_before_fs;
    gtk_revealer_set_reveal_child(GTK_REVEALER(pv->revealer), pv->sidebar);
  }
  pv->last_w = pv->last_h = 0;
  pv->zoom = fs ? fit_zoom(pv, TRUE) : (pv->mode == Z_MANUAL ? pv->zoom_before_fs : auto_zoom(pv));
  pv_layout(pv);
  zoom_changed(pv);
  goto_page_y(pv, page, 0, FALSE);
  schedule_request(pv, 30);
}

static void page_size_status(PageView *pv) {
  double w = pv->src->w[0], h = pv->src->h[0];
  double a = MIN(w, h), b = MAX(w, h);
  const char *name = NULL;
  if (fabs(a - 595) < 4 && fabs(b - 842) < 4) name = "A4";
  else if (fabs(a - 420) < 4 && fabs(b - 595) < 4) name = "A5";
  else if (fabs(a - 842) < 4 && fabs(b - 1191) < 4) name = "A3";
  else if (fabs(a - 612) < 4 && fabs(b - 792) < 4) name = "Letter";
  else if (fabs(a - 612) < 4 && fabs(b - 1008) < 4) name = "Legal";
  char *size = name ? g_strdup(name) : od_setting_int("inches", 0) ? g_strdup_printf(_("%.2f × %.2f дюйма"), w / 72, h / 72) : g_strdup_printf(_("%.0f × %.0f мм"), w / 72 * 25.4, h / 72 * 25.4);
  if (pv->src->reflowable) od_doc_set_status(pv->doc, "%s", pv->src->info ? pv->src->info : "");
  else if (pv->src->info) od_doc_set_status(pv->doc, "%s  ·  %s", pv->src->info, size);
  else od_doc_set_status(pv->doc, "%s", size);
  g_free(size);
}

static const OdDocOps paged_ops;
void od_paged_setting(OdDoc *doc, const char *key) {
  if (!doc || doc->ops != &paged_ops) return;
  PageView *pv = doc->priv;
  if (!strcmp(key, "inches")) page_size_status(pv);
  else if (!strcmp(key, "page_zoom") && !pv->fullscreen) {
    static const ZoomMode modes[] = {Z_AUTO, Z_WIDTH, Z_PAGE, Z_MANUAL};
    pv->mode = modes[CLAMP(od_setting_int("page_zoom", 0), 0, 3)];
    animate_zoom(pv, pv->mode == Z_MANUAL ? 1.0 : auto_zoom(pv));
  }
}

static void op_set_editing(OdDoc *doc, gboolean editing) {
  PageView *pv = doc->priv;
  pv->editing = editing;
  pdfform_commit(pv->form);
  pv_clear_selection(pv);
  if (pv->edit) pdfedit_set_active(pv->edit, editing);
  gtk_widget_queue_draw(pv->canvas);
}

static gboolean op_save(OdDoc *doc, const char *path, GError **error) {
  PageView *pv = doc->priv;
  if (pv->edit) {
    pdfform_commit(pv->form);
    return pdfedit_save(pv->edit, path, error);
  }
  if (pv->src->ocr) {
    PdfCopy *c = pdfcopy_new(pv->src, NULL, 0, NULL, NULL, error);
    gboolean ok = c && pdfcopy_save(c, path, error);
    pdfcopy_free(c);
    if (ok) od_doc_set_modified(doc, FALSE);
    return ok;
  }
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Этот формат нельзя сохранить"));
  return FALSE;
}

static gboolean op_key(OdDoc *doc, GdkEventKey *e) {
  PageView *pv = doc->priv;
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(gtk_widget_get_toplevel(pv->canvas)));
  if (focus && (GTK_IS_ENTRY(focus) || gtk_widget_get_ancestor(focus, GTK_TYPE_POPOVER))) return FALSE;
  if (pdfedit_typing(pv->edit) || pdfform_typing(pv->form)) return FALSE;
  if (pv->edit && pdfedit_history_key(pv->edit, e)) return TRUE;
  if (pv->editing && pv->edit && pdfedit_key(pv->edit, e)) return TRUE;
  if (pv->form && !pv->fullscreen && pdfform_key(pv->form, e)) return TRUE;
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  if (mods == GDK_CONTROL_MASK && (e->keyval == GDK_KEY_c || e->keyval == GDK_KEY_C)) { copy_selection(pv); return TRUE; }
  if (mods & (GDK_CONTROL_MASK | GDK_MOD1_MASK)) return FALSE;
  GtkAdjustment *va = vadj(pv);
  double v = gtk_adjustment_get_value(va);
  gboolean shift = (mods & GDK_SHIFT_MASK) != 0;
  switch (e->keyval) {
  case GDK_KEY_Down: case GDK_KEY_j:
    if (pv->fullscreen) { goto_page_y(pv, pv->page + 1, 0, TRUE); return TRUE; }
    scroll_to(pv, v + 70, TRUE); return TRUE;
  case GDK_KEY_Up: case GDK_KEY_k:
    if (pv->fullscreen) { goto_page_y(pv, pv->page - 1, 0, TRUE); return TRUE; }
    scroll_to(pv, v - 70, TRUE); return TRUE;
  case GDK_KEY_Right: case GDK_KEY_l:
    if (pv->fullscreen || pv->doc_w <= viewport_w(pv)) { goto_page_y(pv, pv->page + 1, 0, TRUE); return TRUE; }
    gtk_adjustment_set_value(hadj(pv), gtk_adjustment_get_value(hadj(pv)) + 60); return TRUE;
  case GDK_KEY_Left: case GDK_KEY_h:
    if (pv->fullscreen || pv->doc_w <= viewport_w(pv)) { goto_page_y(pv, pv->page - 1, 0, TRUE); return TRUE; }
    gtk_adjustment_set_value(hadj(pv), gtk_adjustment_get_value(hadj(pv)) - 60); return TRUE;
  case GDK_KEY_Page_Down: case GDK_KEY_space:
    if (pv->fullscreen || (shift && e->keyval == GDK_KEY_space)) {
      goto_page_y(pv, pv->page + (shift ? -1 : 1), 0, TRUE); return TRUE;
    }
    scroll_to(pv, v + viewport_h(pv) - 50, TRUE); return TRUE;
  case GDK_KEY_Page_Up: case GDK_KEY_BackSpace:
    if (pv->fullscreen) { goto_page_y(pv, pv->page - 1, 0, TRUE); return TRUE; }
    scroll_to(pv, v - viewport_h(pv) + 50, TRUE); return TRUE;
  case GDK_KEY_Home: goto_page_y(pv, 0, 0, TRUE); return TRUE;
  case GDK_KEY_End: case GDK_KEY_G: goto_page_y(pv, pv->n - 1, 0, TRUE); return TRUE;
  case GDK_KEY_w: pv->mode = Z_WIDTH; animate_zoom(pv, auto_zoom(pv)); return TRUE;
  case GDK_KEY_z: pv->mode = Z_PAGE; animate_zoom(pv, auto_zoom(pv)); return TRUE;
  default: return FALSE;
  }
}

static gboolean measure_rest(gpointer data) {
  PageView *pv = data;
  if (pv->src->measured >= pv->n) { pv->measure_id = 0; return G_SOURCE_REMOVE; }
  int from = pv->src->measured;
  pv->src->measure(pv->src, from, MIN(pv->n, from + 48));
  double v = gtk_adjustment_get_value(vadj(pv));
  int page = page_at_y(pv, v);
  double off = v - pv->top[page];
  pv_layout(pv);
  if (pv->ttop) thumbs_layout(pv);
  gtk_adjustment_set_value(vadj(pv), pv->top[page] + off);
  gtk_widget_queue_draw(pv->canvas);
  if (pv->src->measured < pv->n) return G_SOURCE_CONTINUE;
  pv->measure_id = 0;
  return G_SOURCE_REMOVE;
}

static void texts_drop(PageView *pv) {
  counts_drop(pv);
  for (int i = 0; pv->texts && i < pv->n; i++) g_free(pv->texts[i]);
  g_clear_pointer(&pv->texts, g_free);
}

static void pv_alloc(PageView *pv) {
  pv->n = pv->src->n;
  pv->top = g_renew(double, pv->top, pv->n + 1);
  pv->left = g_renew(double, pv->left, pv->n + 1);
  pv->main = g_renew(Slot, pv->main, pv->n);
  pv->thumb = g_renew(Slot, pv->thumb, pv->n);
  memset(pv->main, 0, sizeof(Slot) * pv->n);
  memset(pv->thumb, 0, sizeof(Slot) * pv->n);
}

static void clear_slots(PageView *pv) {
  texts_drop(pv);
  for (int i = 0; i < pv->n; i++) {
    drop_slot(pv, &pv->main[i], FALSE);
    drop_slot(pv, &pv->thumb[i], TRUE);
  }
}

static void clear_links(PageView *pv) { g_hash_table_remove_all(pv->links); }

void pv_invalidate_page(PageView *pv, int page) {
  if (page < 0 || page >= pv->n) return;
  pdfform_changed(pv->form, page);
  pv->main[page].scale = -1;
  pv->main[page].want = 0;
  pv->main[page].born = 0;
  pv->thumb[page].scale = -1;
  pv->thumb[page].want = 0;
  g_hash_table_remove(pv->links, GINT_TO_POINTER(page));
  g_atomic_int_inc(&pv->gen);
  request_visible(pv);
  gtk_widget_queue_draw(pv->thumbs);
}

void pv_page_now(PageView *pv, int page) {
  if (page < 0 || page >= pv->n || !gtk_widget_get_realized(pv->canvas)) return;
  double scale = pv_scale(pv) * dev_scale(pv);
  Slot *s = &pv->main[page];
  s->forced = g_get_monotonic_time();
  cairo_surface_t *surf = pv->src->render(pv->src, page, scale);
  if (!surf) { pv_invalidate_page(pv, page); return; }
  if (s->surf) {
    pv->main_bytes -= (gsize)cairo_image_surface_get_stride(s->surf) * cairo_image_surface_get_height(s->surf);
    cairo_surface_destroy(s->surf);
  }
  cairo_surface_set_device_scale(surf, 1, 1);
  s->surf = surf;
  s->scale = scale;
  s->want = 0;
  s->born = 0;
  pv->main_bytes += (gsize)cairo_image_surface_get_stride(surf) * cairo_image_surface_get_height(surf);
  g_hash_table_remove(pv->links, GINT_TO_POINTER(page));
  gtk_widget_queue_draw(pv->canvas);
}

static void outline_again(PageView *pv) {
  if (!pv->outline) return;
  gtk_container_foreach(GTK_CONTAINER(pv->outline_list), (GtkCallback)gtk_widget_destroy, NULL);
  g_clear_pointer(&pv->outline, psrc_outline_free);
  if (pv->sidebar) build_outline(pv);
}

void pv_stale(PageView *pv) {
  texts_drop(pv);
  clear_links(pv);
  pv->n_hits = 0;
  g_clear_pointer(&pv->find, g_free);
  pdfform_changed(pv->form, -1);
  for (int i = 0; i < pv->n; i++) {
    pv->main[i].scale = pv->thumb[i].scale = -1;
    pv->main[i].want = pv->thumb[i].want = 0;
    pv->main[i].born = 0;
  }
  outline_again(pv);
  g_atomic_int_inc(&pv->gen);
  request_visible(pv);
  gtk_widget_queue_draw(pv->canvas);
  gtk_widget_queue_draw(pv->thumbs);
}

void pv_reload(PageView *pv) {
  g_atomic_int_inc(&pv->gen);
  clear_slots(pv);
  clear_links(pv);
  pv->n_hits = 0;
  g_clear_pointer(&pv->find, g_free);
  pv->n_sel = 0;
  pv_alloc(pv);
  pdfform_changed(pv->form, -1);
  outline_again(pv);
  pv->page = CLAMP(pv->page, 0, pv->n - 1);
  pv_layout(pv);
  if (pv->ttop) thumbs_layout(pv);
  gtk_widget_queue_draw(pv->canvas);
  gtk_widget_queue_draw(pv->thumbs);
  request_visible(pv);
  od_doc_changed(pv->doc);
}

void pv_text_changed(PageView *pv) {
  texts_drop(pv);
  g_clear_pointer(&pv->find, g_free);
  pv->n_hits = 0;
  if (psrc_readable(pv->src)) pv->doc->caps |= OD_CAP_FIND;
  if (pv->src->ocr && !pv->edit) pv->doc->save_ext = "pdf";
  od_doc_changed(pv->doc);
  gtk_widget_queue_draw(pv->canvas);
}

void pv_ocr(PageView *pv) { od_ocr_show(pv->ocr); }

void pv_goto(PageView *pv, int page, double y_pt) {
  double y = pv->top[CLAMP(page, 0, pv->n - 1)] + y_pt * pv_scale(pv), v = gtk_adjustment_get_value(vadj(pv));
  if (y < v + 30 || y > v + viewport_h(pv) - 60) scroll_to(pv, y - viewport_h(pv) * .35, TRUE);
}

static void note_fit(GtkWidget *w, GdkRectangle *a, PageView *pv) {
  GtkOrientation o = a->width < od_ui(560) ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL;
  GtkWidget *box = g_object_get_data(G_OBJECT(w), "od-box");
  if (gtk_orientable_get_orientation(GTK_ORIENTABLE(box)) == o) return;
  gtk_orientable_set_orientation(GTK_ORIENTABLE(box), o);
  g_idle_add_full(G_PRIORITY_HIGH_IDLE, od_resize_once, g_object_ref(w), g_object_unref);
}

GtkWidget *pv_note(PageView *pv, const char *owner, const char *icon, const char *text) {
  gtk_container_foreach(GTK_CONTAINER(pv->note), (GtkCallback)gtk_widget_destroy, NULL);
  g_free(pv->note_owner);
  pv->note_owner = g_strdup(owner);
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  g_object_set_data(G_OBJECT(pv->note), "od-box", box);
  gtk_box_pack_start(GTK_BOX(line), od_icon_new(icon, OD_ICON_EDIT), FALSE, FALSE, 0);
  pv->note_label = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(pv->note_label), 0);
  gtk_label_set_line_wrap(GTK_LABEL(pv->note_label), TRUE);
  gtk_label_set_width_chars(GTK_LABEL(pv->note_label), 12);
  gtk_box_pack_start(GTK_BOX(line), pv->note_label, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(box), line, TRUE, TRUE, 0);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  gtk_widget_set_valign(buttons, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(box), buttons, FALSE, FALSE, 0);
  gtk_widget_set_margin_start(box, 14);
  gtk_widget_set_margin_end(box, 8);
  gtk_widget_set_margin_top(box, 5);
  gtk_widget_set_margin_bottom(box, 5);
  gtk_container_add(GTK_CONTAINER(pv->note), box);
  gtk_widget_show_all(box);
  gtk_widget_set_visible(pv->note, !pv->fullscreen);
  return buttons;
}

void pv_note_text(PageView *pv, const char *owner, const char *text) {
  if (pv_note_shown(pv, owner)) gtk_label_set_text(GTK_LABEL(pv->note_label), text);
}

gboolean pv_note_shown(PageView *pv, const char *owner) { return pv->note_owner && (!owner || !strcmp(owner, pv->note_owner)); }

static gboolean note_gone(gpointer data) {
  PageView *pv = data;
  pv->note_idle = 0;
  if (!pv->note_owner) {
    gtk_widget_hide(pv->note);
    gtk_container_foreach(GTK_CONTAINER(pv->note), (GtkCallback)gtk_widget_destroy, NULL);
  }
  return G_SOURCE_REMOVE;
}

void pv_note_drop(PageView *pv, const char *owner) {
  if (!pv_note_shown(pv, owner)) return;
  g_clear_pointer(&pv->note_owner, g_free);
  if (!pv->note_idle) pv->note_idle = g_idle_add(note_gone, pv);
}

char *pv_ask_new_file(PageView *pv, GtkWidget *over, const char *title, const char *name) {
  GtkWidget *top = over ? over : gtk_widget_get_toplevel(pv->canvas);
  GtkFileChooserNative *c = gtk_file_chooser_native_new(title, GTK_WINDOW(top), GTK_FILE_CHOOSER_ACTION_SAVE, _("Сохранить"), _("Отмена"));
  char *dir = g_path_get_dirname(pv->doc->path), *file = g_strdup_printf("%s.pdf", name), *path = NULL;
  gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(c), dir);
  gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(c), file);
  gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(c), TRUE);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(c)) == GTK_RESPONSE_ACCEPT) path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(c));
  g_object_unref(c);
  g_free(dir);
  g_free(file);
  if (path && !g_str_has_suffix(path, ".pdf") && !g_str_has_suffix(path, ".PDF")) {
    char *p = g_strconcat(path, ".pdf", NULL);
    g_free(path);
    path = p;
    const char *yes[] = {_("Заменить"), _("Отмена")};
    if (g_file_test(path, G_FILE_TEST_EXISTS) && od_confirm(top, _("Заменить файл?"), path, yes, 2) != 0) g_clear_pointer(&path, g_free);
  }
  return path;
}

void pv_redraw(PageView *pv) { gtk_widget_queue_draw(pv->canvas); }

static void op_free(OdDoc *doc) {
  PageView *pv = doc->priv;
  g_atomic_int_set(&pv->alive, 0);
  Job *quit = g_new0(Job, 1);
  quit->page = -1;
  g_async_queue_push_front(pv->jobs, quit);
  g_thread_join(pv->thread);
  if (pv->note_idle) g_source_remove(pv->note_idle);
  if (pv->drain_id) g_source_remove(pv->drain_id);
  if (pv->measure_id) g_source_remove(pv->measure_id);
  Result *r;
  while ((r = g_async_queue_try_pop(pv->results))) {
    if (r->surf) cairo_surface_destroy(r->surf);
    g_free(r);
  }
  Job *j;
  while ((j = g_async_queue_try_pop(pv->jobs))) g_free(j);
  g_async_queue_unref(pv->jobs);
  g_async_queue_unref(pv->results);
  if (pv->request_timer) g_source_remove(pv->request_timer);
  while (g_source_remove_by_user_data(pv)) {}
  od_ocr_free(pv->ocr);
  pdfform_free(pv->form);
  if (pv->edit) pdfedit_free(pv->edit);
  clear_slots(pv);
  g_free(pv->note_owner);
  g_free(pv->hit_marks);
  g_hash_table_unref(pv->links);
  if (pv->outline) psrc_outline_free(pv->outline);
  pv->src->free(pv->src);
  g_free(pv->main);
  g_free(pv->thumb);
  g_free(pv->top);
  g_free(pv->left);
  g_free(pv->sel);
  g_free(pv->hits);
  g_free(pv->find);
  g_free(pv->ttop);
  od_ai_mark_free(pv->mark);
  g_free(pv->marks);
  texts_drop(pv);
  g_free(pv);
}

static const OdDocOps paged_ops;
gboolean od_paged_slides_can(OdDoc *doc) { return doc && doc->ops == &paged_ops && ((PageView *)doc->priv)->edit != NULL; }
void od_paged_to_slides(OdDoc *doc, const char *pptx) { if (od_paged_slides_can(doc)) pv_slides_export(doc->priv, pptx); }

static const OdDocOps paged_ops = {
  .set_inset = op_set_inset,
  .zoom = op_zoom,
  .get_zoom = op_get_zoom,
  .get_page = op_get_page,
  .get_n_pages = op_get_n_pages,
  .goto_page = op_goto_page,
  .set_editing = op_set_editing,
  .save = op_save,
  .find = op_find,
  .set_sidebar = op_set_sidebar,
  .set_fullscreen = op_set_fullscreen,
  .cover_area = op_cover_area,
  .print_begin = op_print_begin,
  .print_size = op_print_size,
  .print_page = op_print_page,
  .print_end = op_print_end,
  .print_pdf = op_print_pdf,
  .find_count = op_find_count,
  .draft = op_draft,
  .key_press = op_key,
  .free = op_free,
};

static void canvas_realize(GtkWidget *w, PageView *pv) {
  if (pv->mode != Z_MANUAL) pv->zoom = auto_zoom(pv);
  pv_layout(pv);
  schedule_request(pv, 0);
}

static const char *pv_css =
  ".od-pv-note { background: #0c0c0c; border-bottom: 1px solid #202020; }"
  ".od-pv-note label { font-size: 13px; }"
  ".od-pv-side { background: #0c0c0c; border-right: 1px solid #202020; }"
  ".od-pv-side .od-tabs { background: transparent; border: 0; padding: 8px 8px 4px; }"
  ".od-pv-side list, .od-pv-side list row { background: transparent; }"
  ".od-pv-side list row { border-radius: 7px; margin: 0 6px; padding: 5px 6px; min-height: 24px; }"
  ".od-pv-side list row:hover { background: #191919; }"
  ".od-pv-side list row:selected { background: #292929; }"
  ".od-pv-side .od-outline-top { font-weight: 600; color: #ededed; font-size: 13px; }"
  ".od-pv-side .od-outline-sub { color: #bdbdbd; font-size: 13px; }"
  ".od-pv-side .od-outline-page { color: #777; font-size: 12px; font-weight: 600; }";

static GtkWidget *build_sidebar(PageView *pv) {
  static gboolean css;
  if (!css) {
    css = TRUE;
    od_css_add(pv_css);
  }
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_widget_set_size_request(box, SIDEBAR_W, -1);
  gtk_style_context_add_class(gtk_widget_get_style_context(box), "od-pv-side");
  pv->tabs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  gtk_style_context_add_class(gtk_widget_get_style_context(pv->tabs), "od-tabs");
  pv->tab_pages = gtk_toggle_button_new_with_label(_("Страницы"));
  pv->tab_outline = gtk_toggle_button_new_with_label(_("Содержание"));
  GtkWidget *tabs[] = {pv->tab_pages, pv->tab_outline};
  for (int i = 0; i < 2; i++) {
    gtk_widget_set_can_focus(tabs[i], FALSE);
    gtk_style_context_add_class(gtk_widget_get_style_context(tabs[i]), "od-tab");
    gtk_box_pack_start(GTK_BOX(pv->tabs), tabs[i], TRUE, TRUE, 0);
    g_signal_connect(tabs[i], "toggled", G_CALLBACK(side_tab), pv);
  }
  gtk_box_pack_start(GTK_BOX(box), pv->tabs, FALSE, FALSE, 0);
  pv->side_stack = gtk_stack_new();
  gtk_stack_set_transition_type(GTK_STACK(pv->side_stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration(GTK_STACK(pv->side_stack), 140);
  pv->thumbs = gtk_layout_new(NULL, NULL);
  gtk_widget_add_events(pv->thumbs, GDK_BUTTON_PRESS_MASK);
  g_signal_connect(pv->thumbs, "draw", G_CALLBACK(thumbs_draw), pv);
  g_signal_connect(pv->thumbs, "button-press-event", G_CALLBACK(thumbs_press), pv);
  pv->thumb_scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(pv->thumb_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(pv->thumb_scroll), pv->thumbs);
  gtk_stack_add_named(GTK_STACK(pv->side_stack), od_fog_wrap(pv->thumb_scroll, 0x000000, OD_FOG_TOP | OD_FOG_BOTTOM), "pages");
  pv->outline_list = gtk_list_box_new();
  gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(pv->outline_list), TRUE);
  g_signal_connect(pv->outline_list, "row-activated", G_CALLBACK(outline_row_activated), pv);
  GtkWidget *os = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(os), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_container_add(GTK_CONTAINER(os), pv->outline_list);
  gtk_stack_add_named(GTK_STACK(pv->side_stack), od_fog_wrap(os, 0x000000, OD_FOG_TOP | OD_FOG_BOTTOM), "outline");
  gtk_box_pack_start(GTK_BOX(box), pv->side_stack, TRUE, TRUE, 0);
  gtk_widget_show_all(box);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(pv->tab_pages), TRUE);
  gtk_widget_hide(pv->tabs);
  return box;
}

static const char *page_text(PageView *pv, int i) {
  if (!pv->texts) pv->texts = g_new0(char *, pv->n);
  if (!pv->texts[i]) pv->texts[i] = psrc_readable(pv->src) && pv->src->text ? pv->src->text(pv->src, i) : g_strdup("");
  return pv->texts[i];
}

static gboolean ai_pages(PageView *pv, const char *at, int *a, int *b, GError **error) {
  const char *p = at;
  char *e;
  while (*p == ' ') p++;
  if (!g_ascii_strncasecmp(p, "all", 3) && pv->n > 0) { *a = 0; *b = pv->n - 1; return TRUE; }
  if (*p == 'P' || *p == 'p') p++;
  long x = strtol(p, &e, 10), y = x;
  if (e != p) {
    while (*e == ' ') e++;
    if (*e == '-' || g_str_has_prefix(e, "–")) {
      p = *e == '-' ? e + 1 : e + 3;
      while (*p == ' ') p++;
      if (*p == 'P' || *p == 'p') p++;
      char *f;
      y = strtol(p, &f, 10);
      if (f == p) y = x;
    }
  }
  if (x < 1 || x > pv->n || y < x) {
    g_set_error(error, OD_AI_ERROR, 0, "No page \"%s\". Pages are P1 to P%d.", at, pv->n);
    return FALSE;
  }
  *a = x - 1;
  *b = MIN(y, pv->n) - 1;
  return TRUE;
}

static char *page_setup(double w, double h) {
  static const struct { const char *name; double a, b; } sizes[] = {{"A3", 842, 1191}, {"A4", 595, 842}, {"A5", 420, 595}, {"A6", 298, 420},
    {"B5", 499, 709}, {"Letter", 612, 792}, {"Legal", 612, 1008}, {"Tabloid", 792, 1224}, {"16:9 slide", 720, 405}, {"4:3 slide", 720, 540}};
  const char *name = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(sizes) && !name; i++)
    if ((fabs(w - sizes[i].a) < 4 && fabs(h - sizes[i].b) < 4) || (fabs(h - sizes[i].a) < 4 && fabs(w - sizes[i].b) < 4)) name = sizes[i].name;
  const char *o = fabs(w - h) < 1 ? "square" : w > h ? "landscape" : "portrait";
  return g_strdup_printf("%s%s%s (%.0fx%.0f mm)", name ? name : "", name ? " " : "", o, w * 25.4 / 72, h * 25.4 / 72);
}

static char *ai_overview(OdDoc *doc) {
  PageView *pv = doc->priv;
  GString *s = g_string_new(NULL);
  g_string_append_printf(s, "Kind: %s. %d pages (P1-P%d). The user looks at P%d.\n", pv->src->reflowable ? "e-book (page numbers depend on this program)" : psrc_is_pdf(pv->src) ? "PDF" : "paged document", pv->n, pv->n, pv->page + 1);
  if (!pv->src->reflowable && pv->n > 0) {
    if (pv->src->measure && pv->src->measured < pv->n && pv->n <= 3000) pv->src->measure(pv->src, 0, pv->n);
    g_string_append(s, "Pages:");
    int runs = 0, i = 0;
    while (i < pv->n && runs < 8) {
      char *a = page_setup(pv->src->w[i], pv->src->h[i]);
      int j = i + 1;
      while (j < pv->n) { char *b = page_setup(pv->src->w[j], pv->src->h[j]); gboolean same = !strcmp(a, b); g_free(b); if (!same) break; j++; }
      if (j - i == pv->n) g_string_append_printf(s, " all %s", a);
      else if (j - i == 1) g_string_append_printf(s, "%s P%d %s", runs ? ";" : "", i + 1, a);
      else g_string_append_printf(s, "%s P%d-P%d %s", runs ? ";" : "", i + 1, j, a);
      g_free(a);
      runs++;
      i = j;
    }
    g_string_append(s, i < pv->n ? "; … (more sizes)\n" : "\n");
  }
  if (!psrc_readable(pv->src)) g_string_append(s, "Pages are pictures without text: you cannot read them.\n");
  build_outline(pv);
  int shown = 0;
  for (guint i = 0; i < pv->outline->len && s->len < OD_AI_OVERVIEW_MAX - 900; i++) {
    POutline *o = pv->outline->pdata[i];
    if (o->depth > 2 || o->page < 0) continue;
    if (!shown++) g_string_append(s, "Table of contents:\n");
    g_string_append_printf(s, "%*sP%d %s\n", o->depth * 2, "", o->page + 1, o->title);
  }
  if (!shown && psrc_readable(pv->src)) {
    char *t = od_find_context(page_text(pv, 0), 0, 400);
    g_string_append_printf(s, *t ? "No table of contents. P1 begins: %s\n" : "No table of contents%s; P1 has no text (a scan or a cover).\n", t);
    g_free(t);
  }
  return g_string_free(s, FALSE);
}

static char *ai_read(OdDoc *doc, const char *at, int max, GError **error) {
  PageView *pv = doc->priv;
  int a = 0, b = pv->n - 1;
  if (at && *at && !ai_pages(pv, at, &a, &b, error)) return NULL;
  GString *s = g_string_new(NULL);
  int i;
  for (i = a; i <= b; i++) {
    const char *t = page_text(pv, i);
    int room = max - (int)s->len - 200;
    if (i > a && (int)strlen(t) > room) break;
    g_string_append_printf(s, "[P%d]\n", i + 1);
    char *notes = pv->edit ? pdfedit_notes(pv->edit, i) : NULL;
    if (notes) { g_string_append_printf(s, "(marks on this page:\n%s)\n", notes); g_free(notes); }
    if (!*t) g_string_append(s, "(no text on this page: it is a picture or a scan)\n");
    else if ((int)strlen(t) > room && room > 0) {
      const char *end = g_utf8_find_prev_char(t, t + room);
      g_string_append_len(s, t, end ? end - t : 0);
      g_string_append(s, "\n… (the rest of this page is too long to show)");
    } else g_string_append(s, t);
    g_string_append_c(s, '\n');
  }
  if (i <= b) g_string_append_printf(s, "… not shown: read \"P%d-P%d\" for more.", i + 1, b + 1);
  return g_string_free(s, FALSE);
}

static char *ai_search(OdDoc *doc, const char *q, GError **error) {
  PageView *pv = doc->priv;
  if (!psrc_readable(pv->src)) { g_set_error(error, OD_AI_ERROR, 0, "The pages are pictures without text; searching is impossible."); return NULL; }
  GString *s = g_string_new(NULL);
  OdFind *f = od_find_new(q);
  int hits = 0, i = 0;
  gint64 until = g_get_monotonic_time() + 2500000;
  for (int level = 0; level < 2 && !hits; level++) {
    for (i = 0; i < pv->n && hits < OD_AI_HITS_MAX; i++) {
      const char *t = page_text(pv, i);
      for (int at = od_find_in(f, t, 0, level), k = 0; at >= 0 && hits < OD_AI_HITS_MAX && k < 6; k++) {
        char *c = od_find_context(t, at, 70);
        g_string_append_printf(s, "P%d\t%s\n", i + 1, c);
        g_free(c);
        hits++;
        if (level) break;
        at = od_find_in(f, t, at + 1 + (int)strlen(q) / 2, level);
      }
      if (g_get_monotonic_time() > until) { i++; break; }
    }
    if (hits && level) g_string_prepend(s, "The exact phrase is not there; pages with all these words (other endings allowed):\n");
    if (i < pv->n) break;
  }
  od_find_free(f);
  if (hits >= OD_AI_HITS_MAX) g_string_append(s, "… more places exist; search for something more specific.\n");
  else if (i < pv->n) g_string_append_printf(s, "Only P1-P%d were searched so far (long document). Repeat the search to go on.\n", i);
  else if (!hits) g_string_append(s, "Nothing found. Try other words, or read the pages.");
  return g_string_free(s, FALSE);
}

static int quote_rects(PageView *pv, int page, const char *quote, PRect *r, int max) {
  if (!quote || !*quote || !pv->src->search) return 0;
  int n = pv->src->search(pv->src, page, quote, r, max);
  if (n) return n;
  char **w = g_strsplit_set(quote, " \n\t", -1);
  int len = g_strv_length(w);
  for (int i = 0; i + 1 < len && n < max; i += 4) {
    GString *s = g_string_new(NULL);
    for (int k = i; k < MIN(len, i + 4); k++) if (*w[k]) g_string_append_printf(s, "%s%s", s->len ? " " : "", w[k]);
    if (g_utf8_strlen(s->str, -1) >= 8) {
      PRect h[4];
      int m = pv->src->search(pv->src, page, s->str, h, 4);
      for (int k = 0; k < MIN(m, 2) && n < max; k++) r[n++] = h[k];
    }
    g_string_free(s, TRUE);
  }
  g_strfreev(w);
  return n;
}

static void ai_reveal(PageView *pv, int page) {
  double s = pv_scale(pv), y = pv->top[page], vh = viewport_h(pv);
  stop_anim(pv);
  if (pv->fullscreen) { goto_page_y(pv, page, 0, TRUE); od_ai_mark_start(pv->mark); return; }
  if (pv->n_mark) {
    double y0 = 1e9, y1 = 0, x0 = 1e9;
    for (int i = 0; i < pv->n_mark; i++) { y0 = MIN(y0, pv->marks[i].y0); y1 = MAX(y1, pv->marks[i].y1); x0 = MIN(x0, pv->marks[i].x0); }
    y = pv->top[page] + (y0 + y1) / 2 * s - MIN(vh * .4, vh / 2);
    if ((y1 - y0) * s > vh * .8) y = pv->top[page] + y0 * s - 40;
    double hv = gtk_adjustment_get_value(hadj(pv)), x = pv->left[page] + x0 * s;
    if (x < hv || x > hv + viewport_w(pv) - 60) od_ai_scroll(pv->canvas, hadj(pv), x - 60);
  } else y -= MARGIN;
  od_ai_scroll(pv->canvas, vadj(pv), y);
  od_ai_mark_start(pv->mark);
}

static gboolean ai_show(OdDoc *doc, const char *at, const char *quote, GError **error) {
  PageView *pv = doc->priv;
  int a, b;
  if (!ai_pages(pv, at, &a, &b, error)) return FALSE;
  if (!pv->marks) pv->marks = g_new(PRect, 64);
  pv->mark_page = a;
  pv->n_mark = quote_rects(pv, a, quote, pv->marks, 64);
  ai_reveal(pv, a);
  return TRUE;
}

static void ai_clear(OdDoc *doc) { od_ai_mark_clear(((PageView *)doc->priv)->mark); }

static char *ai_selection(OdDoc *doc) {
  PageView *pv = doc->priv;
  if (!pv->n_sel || !pv->src->copy) return NULL;
  char *t = pv->src->copy(pv->src, pv->sel_page, pv->sax, pv->say, pv->sbx, pv->sby, pv->sel_mode), *r = NULL;
  if (t && *g_strstrip(t)) r = g_strdup_printf("P%d\n%.*s", pv->sel_page + 1, OD_AI_READ_MAX / 2, t);
  g_free(t);
  if (r && !g_utf8_validate(r, -1, NULL)) { char *v = g_utf8_make_valid(r, -1); g_free(r); r = v; }
  return r;
}

static void mark_free(gpointer p) { PdfMark *m = p; g_free(m->rects); g_free(m->text); }

static GArray *ai_marks(PageView *pv, JsonArray *ops, JsonArray *changes, GError **error) {
  static const struct { const char *name; PdfMarkKind kind; const char *what; } kinds[] = {
    {"highlight", PM_HIGHLIGHT, N_("Выделить маркером")}, {"underline", PM_UNDERLINE, N_("Подчеркнуть")}, {"strikeout", PM_STRIKE, N_("Зачеркнуть")},
    {"note", PM_NOTE, N_("Заметка")}, {"rotate", PM_ROTATE, N_("Повернуть страницу")}, {"delete_page", PM_DELETE, N_("Удалить страницу")},
    {"orientation", PM_ROTATE, N_("Повернуть страницу")}, {"insert_page", PM_BLANK, N_("Пустая страница")}};
  static const struct { const char *name; float c[3]; } colors[] = {
    {"yellow", {1, .88, .2}}, {"green", {.55, .9, .45}}, {"blue", {.5, .78, 1}}, {"pink", {1, .6, .8}}, {"orange", {1, .7, .3}}, {"red", {.95, .25, .2}}};
  GArray *out = g_array_new(FALSE, TRUE, sizeof(PdfMark));
  g_array_set_clear_func(out, mark_free);
  int removed = 0, added = 0;
  if (pv->src->measure && pv->src->measured < pv->n) pv->src->measure(pv->src, 0, pv->n);
  for (guint i = 0; i < json_array_get_length(ops); i++) {
    JsonObject *o = od_js_at(ops, i);
    const char *op = od_js_str(o, "op", ""), *quote = od_js_str(o, "quote", NULL), *at = od_js_str(o, "at", ""), *col = od_js_str(o, "color", "yellow"), *text = od_js_str(o, "text", NULL);
    int k = -1, a, b;
    GError *e = NULL;
    for (guint j = 0; j < G_N_ELEMENTS(kinds); j++) if (!strcmp(op, kinds[j].name)) k = j;
    if (k < 0) { g_set_error(error, OD_AI_ERROR, 0, "op %u: unknown op \"%s\"; use highlight, underline, strikeout, note, rotate, orientation, insert_page or delete_page", i + 1, op); goto bad; }
    PdfMarkKind kind = kinds[k].kind;
    if (kind == PM_BLANK) {
      const char *where = od_js_str(o, "after", *at ? at : "end"), *orient = od_js_str(o, "orientation", NULL);
      int after;
      if (!g_ascii_strcasecmp(where, "end")) after = pv->n - 1;
      else if (!g_ascii_strcasecmp(where, "P0") || !strcmp(where, "0")) after = -1;
      else if (ai_pages(pv, where, &a, &b, &e)) after = b;
      else { g_set_error(error, OD_AI_ERROR, 0, "op %u: %s \"after\":\"P0\" = before the first page, \"end\" = after the last.", i + 1, e->message); g_error_free(e); goto bad; }
      int like = MAX(after, 0);
      double w = pv->src->w[like], h = pv->src->h[like];
      if (orient && (!g_ascii_strcasecmp(orient, "landscape") ? w < h : !g_ascii_strcasecmp(orient, "portrait") ? w > h : FALSE)) { double x = w; w = h; h = x; }
      PdfMark m = {.kind = PM_BLANK, .page = after, .n = 1};
      m.rects = g_new0(PRect, 1);
      m.rects[0] = (PRect){0, 0, w, h};
      g_array_append_val(out, m);
      added++;
      if (changes) {
        char anchor[16], *size = page_setup(w, h), *what = g_strdup_printf("%s: %s", _(kinds[k].what), size);
        g_snprintf(anchor, sizeof anchor, "P%d", after + 2);
        od_ai_change(changes, anchor, NULL, what);
        g_free(what); g_free(size);
      }
      continue;
    }
    if (!strcmp(op, "orientation")) {
      const char *to = od_js_str(o, "to", od_js_str(o, "orientation", ""));
      gboolean wide = !g_ascii_strcasecmp(to, "landscape");
      if (!wide && g_ascii_strcasecmp(to, "portrait")) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"to\" must be \"portrait\" or \"landscape\"", i + 1); goto bad; }
      if (!*at) { a = 0; b = pv->n - 1; }
      else if (!ai_pages(pv, at, &a, &b, &e)) { g_set_error(error, OD_AI_ERROR, 0, "op %u: %s", i + 1, e->message); g_error_free(e); goto bad; }
      guint before = out->len;
      for (int p = a; p <= b; p++) {
        double w = pv->src->w[p], h = pv->src->h[p];
        if (fabs(w - h) < 1 || wide == (w > h)) continue;
        PdfMark m = {.kind = PM_ROTATE, .page = p, .angle = 90};
        g_array_append_val(out, m);
      }
      if (out->len == before) { g_set_error(error, OD_AI_ERROR, 0, "op %u: these pages are already %s; nothing to do", i + 1, wide ? "landscape" : "portrait"); goto bad; }
      if (changes) {
        char anchor[32], *what = g_strdup_printf("%s: %s (%u)", _(kinds[k].what), wide ? _("альбомная") : _("книжная"), out->len - before);
        g_snprintf(anchor, sizeof anchor, a == b ? "P%d" : "P%d-P%d", a + 1, b + 1);
        od_ai_change(changes, anchor, NULL, what);
        g_free(what);
      }
      continue;
    }
    if (kind == PM_ROTATE && od_js_int(o, "angle", 90) % 90 != 0) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"angle\" must be 90, -90 or 180", i + 1); goto bad; }
    if (kind == PM_ROTATE && od_js_int(o, "angle", 90) % 360 == 0) { g_set_error(error, OD_AI_ERROR, 0, "op %u: an angle of 0 or 360 changes nothing; use 90 (clockwise), -90 or 180", i + 1); goto bad; }
    gboolean all = !*at && quote && kind <= PM_STRIKE;
    if (all) { a = 0; b = pv->n - 1; }
    else if (!ai_pages(pv, at, &a, &b, &e)) { g_set_error(error, OD_AI_ERROR, 0, "op %u: %s", i + 1, e->message); g_error_free(e); goto bad; }
    if (kind <= PM_STRIKE && (!quote || g_utf8_strlen(quote, -1) < 2)) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"quote\" with the exact words is needed", i + 1); goto bad; }
    if (kind == PM_NOTE && (!text || !*text)) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"text\" of the note is needed", i + 1); goto bad; }
    guint before = out->len;
    for (int p = a; p <= b && out->len < 400; p++) {
      PdfMark m = {.kind = kind, .page = p, .angle = od_js_int(o, "angle", 90) / 90 * 90};
      memcpy(m.color, colors[0].c, sizeof m.color);
      for (guint j = 0; j < G_N_ELEMENTS(colors); j++) if (!g_ascii_strcasecmp(col, colors[j].name)) memcpy(m.color, colors[j].c, sizeof m.color);
      if ((kind == PM_UNDERLINE || kind == PM_STRIKE) && !od_js_str(o, "color", NULL)) memcpy(m.color, colors[5].c, sizeof m.color);
      if (kind <= PM_NOTE) {
        PRect r[64];
        m.n = kind == PM_NOTE && !quote ? 0 : all ? pv->src->search(pv->src, p, quote, r, 64) : quote_rects(pv, p, quote, r, 64);
        if (!m.n && kind <= PM_STRIKE) continue;
        if (!m.n) { r[0] = (PRect){pv->src->w[p] - 44, 24, pv->src->w[p] - 24, 44}; m.n = 1; }
        else if (kind == PM_NOTE) { r[0].x0 = MAX(2, r[0].x0 - 24); m.n = 1; }
        m.rects = g_memdup2(r, sizeof(PRect) * m.n);
        m.text = kind == PM_NOTE ? g_strdup(text) : NULL;
      }
      if (kind == PM_DELETE) {
        gboolean twice = FALSE;
        for (guint j = 0; j < out->len; j++) { PdfMark *x = &g_array_index(out, PdfMark, j); twice |= x->kind == PM_DELETE && x->page == p; }
        if (twice) continue;
        removed++;
      }
      g_array_append_val(out, m);
      if (changes) {
        char anchor[16], *what = kind == PM_NOTE ? g_strdup_printf("%s: %s", _(kinds[k].what), text) : kind <= PM_STRIKE ? g_strdup_printf("%s: %s", _(kinds[k].what), quote)
                                 : kind == PM_ROTATE ? g_strdup_printf("%s: %d°", _(kinds[k].what), m.angle) : g_strdup(_(kinds[k].what));
        g_snprintf(anchor, sizeof anchor, "P%d", p + 1);
        od_ai_change(changes, anchor, NULL, what);
        g_free(what);
      }
    }
    if (out->len == before && kind != PM_DELETE) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"%s\" is not on %s; copy the words exactly from the page", i + 1, quote ? quote : "", all ? "any page" : at); goto bad; }
  }
  if (removed >= pv->n + added) { g_set_error(error, OD_AI_ERROR, 0, "all pages would be deleted; at least one must stay"); goto bad; }
  return out;
bad:
  g_array_unref(out);
  return NULL;
}

static JsonArray *ai_preview(OdDoc *doc, JsonArray *ops, GError **error) {
  JsonArray *c = json_array_new();
  GArray *m = ai_marks(doc->priv, ops, c, error);
  if (!m) { json_array_unref(c); return NULL; }
  g_array_unref(m);
  return c;
}

static gboolean ai_apply(OdDoc *doc, JsonArray *ops, GError **error) {
  PageView *pv = doc->priv;
  GArray *m = ai_marks(pv, ops, NULL, error);
  if (!m) return FALSE;
  int page = m->len ? g_array_index(m, PdfMark, 0).page : 0;
  gboolean stays = TRUE;
  for (guint i = 0; i < m->len; i++) if (g_array_index(m, PdfMark, i).kind == PM_DELETE) stays = FALSE;
  if (!pv->marks) pv->marks = g_new(PRect, 64);
  PdfMark *first = m->len ? &g_array_index(m, PdfMark, 0) : NULL;
  pv->n_mark = first && first->rects ? MIN(first->n, 64) : 0;
  if (pv->n_mark) memcpy(pv->marks, first->rects, sizeof(PRect) * pv->n_mark);
  gboolean ok = pdfedit_apply(pv->edit, m, error);
  g_array_unref(m);
  texts_drop(pv);
  if (!ok) return FALSE;
  pv->ai_steps = pdfedit_steps(pv->edit);
  if (stays) { pv->mark_page = page; ai_reveal(pv, page); }
  return TRUE;
}

static gboolean ai_undo(OdDoc *doc) {
  PageView *pv = doc->priv;
  if (!pv->ai_steps || pdfedit_steps(pv->edit) != pv->ai_steps) return FALSE;
  pdfedit_undo(pv->edit);
  pv->ai_steps = 0;
  texts_drop(pv);
  od_ai_mark_clear(pv->mark);
  return TRUE;
}

static const OdAiOps pages_ai = {ai_overview, ai_read, ai_search, ai_show, ai_clear, ai_selection};
static const OdAiOps pdf_ai = {ai_overview, ai_read, ai_search, ai_show, ai_clear, ai_selection,
  "The text of a PDF cannot be rewritten, only marked:\n"
  "{\"op\":\"highlight\",\"at\":\"P3\",\"quote\":\"exact words\",\"color\":\"yellow\"} (yellow green blue pink orange; without \"at\" every occurrence in the document)\n"
  "{\"op\":\"underline\",\"at\":\"P3\",\"quote\":\"exact words\"}\n{\"op\":\"strikeout\",\"at\":\"P3\",\"quote\":\"exact words\"}\n"
  "{\"op\":\"note\",\"at\":\"P3\",\"quote\":\"words the note belongs to (optional)\",\"text\":\"the note\"}\n"
  "Pages (\"at\" may also be \"all\"; page numbers always refer to the document before this call):\n"
  "{\"op\":\"rotate\",\"at\":\"P3-P5\",\"angle\":90} (90 = clockwise, -90 = counter-clockwise, 180; saved into the PDF)\n"
  "{\"op\":\"orientation\",\"at\":\"all\",\"to\":\"landscape\"} (\"portrait\" or \"landscape\": turns by 90° only the pages that are not so yet; the overview lists sizes and orientation)\n"
  "{\"op\":\"insert_page\",\"after\":\"P3\"} (an empty page of the size of P3; \"after\":\"P0\" = at the start, \"end\" = at the end; optional \"orientation\":\"landscape\")\n"
  "{\"op\":\"delete_page\",\"at\":\"P7\"}\n"
  "Reading a page also lists its notes and text boxes.",
  ai_preview, ai_apply, ai_undo};

typedef struct { const char *path; PSrc *src; } PwTry;
static gboolean try_password(const char *password, gpointer data) {
  PwTry *t = data;
  t->src = psrc_mupdf_open(t->path, password, NULL);
  return t->src != NULL;
}

OdDoc *od_paged_open(const char *path, GError **error) {
  char *ext = od_ext(path);
  gboolean djvu = !strcmp(ext, "djvu") || !strcmp(ext, "djv");
  g_free(ext);
  GError *err = NULL;
  PSrc *src = djvu ? psrc_djvu_open(path, &err) : psrc_mupdf_open(path, NULL, &err);
  if (!src && g_error_matches(err, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED)) {
    g_clear_error(&err);
    PwTry t = {path, NULL};
    char *pw = od_ask_password(NULL, path, try_password, &t);
    src = t.src;
    od_secret_free(pw);
    if (!src) {
      g_set_error(error, G_IO_ERROR, od_quiet ? G_IO_ERROR_PERMISSION_DENIED : G_IO_ERROR_CANCELLED, _("Без пароля документ не открыть."));
      return NULL;
    }
  }
  if (!src) {
    g_propagate_error(error, err);
    return NULL;
  }
  gboolean pdf = psrc_is_pdf(src);
  guint caps = OD_CAP_ZOOM | OD_CAP_PAGES | OD_CAP_SIDEBAR | (src->has_text || src->scan ? OD_CAP_FIND : 0 ) | (pdf ? OD_CAP_EDIT : 0);
  OdDoc *doc = od_doc_new(&paged_ops, path, src->kind, caps);
  PageView *pv = g_new0(PageView, 1);
  doc->priv = pv;
  pv->doc = doc;
  pv->src = src;
  static const ZoomMode modes[] = {Z_AUTO, Z_WIDTH, Z_PAGE, Z_MANUAL};
  pv->mode = modes[CLAMP(od_setting_int("page_zoom", 0), 0, 3)];
  if (!strcmp(src->kind, _("Изображение")) || !strcmp(src->kind, _("Комикс"))) pv->mode = Z_PAGE;
  char *fresh = g_build_filename(g_get_user_cache_dir(), "docs", "new", "", NULL);
  if (doc->path && g_str_has_prefix(doc->path, fresh)) pv->mode = Z_PAGE;
  g_free(fresh);
  pv->zoom = 1;
  pv->sel = g_new(PRect, MAX_RECTS);
  pv->hits = g_new(PRect, MAX_RECTS);
  pv->hit_marks = g_new(int, MAX_RECTS);
  pv->links = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)psrc_links_free);
  pv_alloc(pv);

  pv->canvas = gtk_layout_new(NULL, NULL);
  gtk_widget_set_can_focus(pv->canvas, TRUE);
  gtk_widget_add_events(pv->canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK |
                                        GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
  g_signal_connect(pv->canvas, "draw", G_CALLBACK(canvas_draw), pv);
  g_signal_connect(pv->canvas, "button-press-event", G_CALLBACK(canvas_press), pv);
  g_signal_connect(pv->canvas, "motion-notify-event", G_CALLBACK(canvas_motion), pv);
  g_signal_connect(pv->canvas, "button-release-event", G_CALLBACK(canvas_release), pv);
  g_signal_connect(pv->canvas, "scroll-event", G_CALLBACK(canvas_scroll), pv);
  g_signal_connect(pv->canvas, "realize", G_CALLBACK(canvas_realize), pv);
  pv->scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_style_context_add_class(gtk_widget_get_style_context(pv->scroll), "od-scroll");
  gtk_container_add(GTK_CONTAINER(pv->scroll), pv->canvas);
  g_signal_connect(pv->scroll, "size-allocate", G_CALLBACK(canvas_size), pv);
  g_signal_connect(vadj(pv), "value-changed", G_CALLBACK(vadj_changed), pv);

  pv->revealer = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(pv->revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_RIGHT);
  gtk_revealer_set_transition_duration(GTK_REVEALER(pv->revealer), 200);
  gtk_container_add(GTK_CONTAINER(pv->revealer), build_sidebar(pv));
  pv->mark = od_ai_mark_new(pv->canvas);
  doc->ai = pdf ? &pdf_ai : &pages_ai;
  pv->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  pv->note = gtk_event_box_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(pv->note), "od-pv-note");
  g_signal_connect(pv->note, "size-allocate", G_CALLBACK(note_fit), pv);
  gtk_box_pack_start(GTK_BOX(pv->root), pv->note, FALSE, FALSE, 0);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_box_pack_start(GTK_BOX(row), pv->revealer, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(row), pv->scroll, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(pv->root), row, TRUE, TRUE, 0);
  gtk_widget_show_all(pv->root);
  gtk_widget_hide(pv->note);
  gtk_widget_set_no_show_all(pv->note, TRUE);
  doc->view = g_object_ref_sink(pv->root);

  g_atomic_int_set(&pv->alive, 1);
  pv->jobs = g_async_queue_new();
  pv->results = g_async_queue_new();
  pv->thread = g_thread_new("od-render", worker, pv);
  if (src->measured < src->n) pv->measure_id = g_timeout_add_full(G_PRIORITY_LOW, 40, measure_rest, pv, NULL);

  if (pdf) {
    pv->edit = pdfedit_new(pv);
    doc->edit_bar = g_object_ref_sink(pdfedit_bar(pv->edit));
    pv->form = pdfform_new(pv);
  }
  pv->ocr = od_ocr_new(pv);
  page_size_status(pv);
  g_signal_connect_swapped(pv->canvas, "map", G_CALLBACK(gtk_widget_grab_focus), pv->canvas);
  return doc;
}
