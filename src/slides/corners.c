#include "corners.h"
#include "geom.h"
#include <math.h>
#include <string.h>

#define MAX_PTS 64

static const char *const rect_like[] = {"rect", "roundRect", "round1Rect", "round2SameRect", "round2DiagRect", NULL};
static const char *const polygons[] = {"triangle", "rtTriangle", "diamond", "parallelogram", "trapezoid", "pentagon", "hexagon",
                                       "heptagon", "octagon", "decagon", "dodecagon", "star4", "star5", "star6", "star7", "star8",
                                       "star10", "star12", NULL};

static gboolean listed(const char *const *l, const char *s) {
  for (; *l; l++) if (!strcmp(*l, s)) return TRUE;
  return FALSE;
}

gboolean sl_corners_preset(const char *prst) { return prst && strcmp(prst, "rect") && listed(rect_like, prst); }

static gboolean rect_base(const SlShape *sh) { return !sh->prst || listed(rect_like, sh->prst); }

static gboolean base_ok(const SlShape *sh) {
  if ((sh->kind != SL_SHAPE_SP && sh->kind != SL_SHAPE_PIC) || sh->is_line || sh->geom || sh->geom_src || sh->smart || sh->table || sh->chart)
    return FALSE;
  return rect_base(sh) || listed(polygons, sh->prst);
}

gboolean sl_corners_own(const SlShape *sh) {
  for (int i = 0; i < SL_CORNERS_MAX; i++) if (sh->corner[i] > 0.01f) return TRUE;
  return FALSE;
}

static int outline(const SlShape *sh, const SlGeom *g, double w, double h, double *pts, int *path) {
  *path = -1;
  if (rect_base(sh) || !g) {
    double r[8] = {0, 0, w, 0, w, h, 0, h};
    memcpy(pts, r, sizeof r);
    for (int i = 0; g && i < g->n_paths; i++) if (g->paths[i].fill) { *path = i; break; }
    return 4;
  }
  int k = -1;
  for (int i = 0; i < g->n_paths && k < 0; i++) if (g->paths[i].fill) k = i;
  if (k < 0) return 0;
  const SlPath *p = &g->paths[k];
  int n = 0;
  for (int i = 0; i < p->n_cmds; i++) {
    const SlPathCmd *c = &p->cmds[i];
    if (c->op == SL_PATH_CLOSE) { if (i != p->n_cmds - 1) return 0; break; }
    if ((c->op == SL_PATH_MOVE) != (i == 0) || (c->op != SL_PATH_MOVE && c->op != SL_PATH_LINE) || n >= MAX_PTS) return 0;
    pts[n * 2] = c->p[0];
    pts[n * 2 + 1] = c->p[1];
    n++;
  }
  if (n > 2 && fabs(pts[0] - pts[n * 2 - 2]) < 1e-3 && fabs(pts[1] - pts[n * 2 - 1]) < 1e-3) n--;
  *path = k;
  return n;
}

static int corner_points(const double *pts, int n, int *idx) {
  double area = 0;
  for (int i = 0; i < n; i++) {
    int j = (i + 1) % n;
    area += pts[i * 2] * pts[j * 2 + 1] - pts[j * 2] * pts[i * 2 + 1];
  }
  if (fabs(area) < 1e-6) return 0;
  int m = 0;
  for (int i = 0; i < n; i++) {
    const double *p = &pts[((i + n - 1) % n) * 2], *v = &pts[i * 2], *q = &pts[((i + 1) % n) * 2];
    double ax = v[0] - p[0], ay = v[1] - p[1], bx = q[0] - v[0], by = q[1] - v[1], cr = ax * by - ay * bx;
    if (cr * area <= 1e-6 * hypot(ax, ay) * hypot(bx, by)) continue;
    if (m == SL_CORNERS_MAX) return -1;
    idx[m++] = i;
  }
  return m;
}

static void radii(const SlShape *sh, float *r) {
  memset(r, 0, sizeof(float) * SL_CORNERS_MAX);
  if (sl_corners_own(sh) || !sh->prst) { memcpy(r, sh->corner, sizeof sh->corner); return; }
  double m = MIN(sh->w, sh->h) / 100000.0;
#define ADJ(i, d) (float)(CLAMP(isnan(sh->adj[i]) ? (d) : sh->adj[i], 0, 50000) * m)
  if (!strcmp(sh->prst, "roundRect")) r[0] = r[1] = r[2] = r[3] = ADJ(0, 16667);
  else if (!strcmp(sh->prst, "round1Rect")) r[1] = ADJ(0, 16667);
  else if (!strcmp(sh->prst, "round2SameRect")) { r[0] = r[1] = ADJ(0, 16667); r[2] = r[3] = ADJ(1, 0); }
  else if (!strcmp(sh->prst, "round2DiagRect")) { r[0] = r[2] = ADJ(0, 16667); r[1] = r[3] = ADJ(1, 0); }
#undef ADJ
}

typedef struct {
  double pts[MAX_PTS * 2];
  int n, path, m, idx[SL_CORNERS_MAX];
  SlCorner c[SL_CORNERS_MAX];
} Shape;

static gboolean measure(const SlShape *sh, const SlGeom *g, double w, double h, Shape *s) {
  memset(s, 0, sizeof *s);
  if (!base_ok(sh) || w <= 0 || h <= 0) return FALSE;
  SlGeom *own = g || rect_base(sh) ? NULL : sl_geom_eval_plain(sh, w, h, NULL);
  s->n = outline(sh, g ? g : own, w, h, s->pts, &s->path);
  sl_geom_free(own);
  s->m = s->n >= 3 ? corner_points(s->pts, s->n, s->idx) : 0;
  if (s->m <= 0) { s->m = 0; return FALSE; }
  float r[SL_CORNERS_MAX];
  radii(sh, r);
  gboolean at[MAX_PTS] = {0};
  for (int k = 0; k < s->m; k++) at[s->idx[k]] = r[k] > 0.01f;
  for (int k = 0; k < s->m; k++) {
    int i = s->idx[k], a = (i + s->n - 1) % s->n, b = (i + 1) % s->n;
    const double *v = &s->pts[i * 2], *p = &s->pts[a * 2], *q = &s->pts[b * 2];
    double l1 = hypot(p[0] - v[0], p[1] - v[1]), l2 = hypot(q[0] - v[0], q[1] - v[1]);
    SlCorner *c = &s->c[k];
    c->x = v[0];
    c->y = v[1];
    if (l1 < 1e-6 || l2 < 1e-6) continue;
    double ux = (p[0] - v[0]) / l1, uy = (p[1] - v[1]) / l1, wx = (q[0] - v[0]) / l2, wy = (q[1] - v[1]) / l2;
    double half = acos(CLAMP(ux * wx + uy * wy, -1, 1)) / 2, bl = hypot(ux + wx, uy + wy);
    c->bx = bl > 1e-9 ? (ux + wx) / bl : -uy;
    c->by = bl > 1e-9 ? (uy + wy) / bl : ux;
    c->sin_half = sin(half);
    double t = MIN(l1 * (at[a] ? .5 : 1), l2 * (at[b] ? .5 : 1));
    c->rmax = half > 1e-6 ? t * tan(half) : 0;
    c->r = MIN(r[k], c->rmax);
  }
  return TRUE;
}

int sl_corners_count(const SlShape *sh) {
  Shape s;
  measure(sh, NULL, sh->w, sh->h, &s);
  return s.m;
}

int sl_corners_get(const SlShape *sh, SlCorner c[SL_CORNERS_MAX]) {
  Shape s;
  measure(sh, NULL, sh->w, sh->h, &s);
  memcpy(c, s.c, sizeof s.c);
  return s.m;
}

void sl_corners_set(SlShape *sh, const float in[SL_CORNERS_MAX]) {
  int n = sl_corners_count(sh);
  if (!n) return;
  float r[SL_CORNERS_MAX] = {0};
  for (int i = 0; i < n; i++) r[i] = isfinite(in[i]) ? CLAMP(in[i], 0, 10000) : 0;
  memset(sh->corner, 0, sizeof sh->corner);
  sh->dirty |= SL_DIRTY_GEOM;
  if (!rect_base(sh)) { memcpy(sh->corner, r, sizeof(float) * n); return; }
  double m = MIN(sh->w, sh->h);
  const char *prst = NULL;
  double a1 = 0, a2 = 0;
#define EQ(a, b) (fabsf((a) - (b)) < 0.05f)
  if (EQ(r[0], 0) && EQ(r[1], 0) && EQ(r[2], 0) && EQ(r[3], 0)) prst = "rect";
  else if (r[0] > m / 2 + .05 || r[1] > m / 2 + .05 || r[2] > m / 2 + .05 || r[3] > m / 2 + .05) prst = NULL;
  else if (EQ(r[0], r[1]) && EQ(r[1], r[2]) && EQ(r[2], r[3])) { prst = "roundRect"; a1 = r[0]; }
  else if (EQ(r[0], 0) && EQ(r[2], 0) && EQ(r[3], 0)) { prst = "round1Rect"; a1 = r[1]; }
  else if (EQ(r[0], r[1]) && EQ(r[2], r[3])) { prst = "round2SameRect"; a1 = r[0]; a2 = r[2]; }
  else if (EQ(r[0], r[2]) && EQ(r[1], r[3])) { prst = "round2DiagRect"; a1 = r[0]; a2 = r[1]; }
#undef EQ
  for (int i = 0; i < 8; i++) sh->adj[i] = NAN;
  if (!prst || m <= 0) {
    g_free(sh->prst);
    sh->prst = g_strdup("rect");
    memcpy(sh->corner, r, sizeof(float) * 4);
    return;
  }
  g_free(sh->prst);
  sh->prst = g_strdup(prst);
  if (strcmp(prst, "rect")) {
    sh->adj[0] = (float)round(MIN(50000, a1 / m * 100000));
    if (strcmp(prst, "roundRect") && strcmp(prst, "round1Rect")) sh->adj[1] = (float)round(MIN(50000, a2 / m * 100000));
  }
}

gboolean sl_corners_each;

#define DOT_INSET 16

gboolean sl_corners_shown(const SlShape *sh, double sc) { return MIN(sh->w, sh->h) * sc >= 56 && sl_corners_count(sh) > 0; }

static void unflip(const SlShape *sh, double *x, double *y) {
  if (sh->flip_h) *x = sh->w - *x;
  if (sh->flip_v) *y = sh->h - *y;
}

void sl_corner_dot(const SlShape *sh, const SlCorner *c, double sc, double *x, double *y) {
  double d = MAX(c->sin_half > 1e-6 ? c->r / c->sin_half : 0, DOT_INSET / sc);
  d = MIN(d, .9 * hypot(sh->w / 2 - c->x, sh->h / 2 - c->y));
  *x = c->x + c->bx * d;
  *y = c->y + c->by * d;
  unflip(sh, x, y);
}

double sl_corner_along(const SlShape *sh, const SlCorner *c, double x, double y) {
  unflip(sh, &x, &y);
  return (x - c->x) * c->bx + (y - c->y) * c->by;
}

void sl_corners_put(SlShape *sh, int k, double r) {
  SlCorner c[SL_CORNERS_MAX];
  int n = sl_corners_get(sh, c);
  if (!n || k >= n) return;
  float v[SL_CORNERS_MAX] = {0};
  for (int i = 0; i < n; i++) v[i] = (float)(k < 0 || i == k ? MAX(r, 0) : c[i].r);
  sl_corners_set(sh, v);
  n = sl_corners_get(sh, c);
  gboolean over = FALSE;
  for (int i = 0; i < n; i++) if (v[i] > c[i].r + .01) { over = TRUE; v[i] = (float)c[i].r; }
  if (over) sl_corners_set(sh, v);
}

SlGeom *sl_corners_apply(const SlShape *sh, SlGeom *g, double w, double h) {
  if (!sl_corners_own(sh)) return g;
  Shape s;
  if (!measure(sh, g, w, h, &s)) return g;
  int pos[MAX_PTS];
  for (int i = 0; i < s.n; i++) pos[i] = -1;
  for (int k = 0; k < s.m; k++) pos[s.idx[k]] = k;
  GArray *cmds = g_array_new(FALSE, TRUE, sizeof(SlPathCmd));
  for (int i = 0; i < s.n; i++) {
    const SlCorner *c = pos[i] >= 0 ? &s.c[pos[i]] : NULL;
    SlPathCmd l = {.op = i ? SL_PATH_LINE : SL_PATH_MOVE, .p = {s.pts[i * 2], s.pts[i * 2 + 1]}};
    if (!c || c->r < 0.01 || c->sin_half < 1e-6) { g_array_append_val(cmds, l); continue; }
    int a = (i + s.n - 1) % s.n, b = (i + 1) % s.n;
    double vx = s.pts[i * 2], vy = s.pts[i * 2 + 1];
    double l1 = hypot(s.pts[a * 2] - vx, s.pts[a * 2 + 1] - vy), l2 = hypot(s.pts[b * 2] - vx, s.pts[b * 2 + 1] - vy);
    double ux = (s.pts[a * 2] - vx) / l1, uy = (s.pts[a * 2 + 1] - vy) / l1, wx = (s.pts[b * 2] - vx) / l2, wy = (s.pts[b * 2 + 1] - vy) / l2;
    double half = asin(CLAMP(c->sin_half, 0, 1)), t = c->r / tan(half), k = 4.0 / 3 * tan((G_PI - 2 * half) / 4) * c->r;
    l.p[0] = (float)(vx + ux * t);
    l.p[1] = (float)(vy + uy * t);
    g_array_append_val(cmds, l);
    SlPathCmd cu = {.op = SL_PATH_CUBIC, .p = {(float)(l.p[0] - ux * k), (float)(l.p[1] - uy * k), (float)(vx + wx * (t - k)),
                                              (float)(vy + wy * (t - k)), (float)(vx + wx * t), (float)(vy + wy * t)}};
    g_array_append_val(cmds, cu);
  }
  SlPathCmd z = {.op = SL_PATH_CLOSE};
  g_array_append_val(cmds, z);
  if (!g) g = g_new0(SlGeom, 1);
  if (s.path < 0) {
    g->paths = g_renew(SlPath, g->paths, g->n_paths + 1);
    memmove(g->paths + 1, g->paths, sizeof(SlPath) * g->n_paths);
    g->n_paths++;
    g->paths[0] = (SlPath){.fill = TRUE, .stroke = TRUE};
    s.path = 0;
  }
  SlPath *p = &g->paths[s.path];
  g_free(p->cmds);
  p->w = p->h = 0;
  p->n_cmds = cmds->len;
  p->cmds = (SlPathCmd *)g_array_free(cmds, FALSE);
  return g;
}
