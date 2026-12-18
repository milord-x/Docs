#include "iconmotion.h"
#include <math.h>
#include <string.h>

#define VB 24.0
#define CARRY_US 120000

typedef struct { char op; double p[6]; } Cmd;

struct OdArt {
  const OdMove *m;
  const OdMoveNode *node;
  const OdMoveTrack *track;
  int ntracks;
  GArray *path[OD_ART_NODES], *path2[OD_ART_NODES];
  double len[OD_ART_NODES];
  int in_ms, out_ms;
};

static const OdMoveTrack swell[] = {
  {0, OD_CH_SX, 1, 1.08f, 0, 180, 0, 150, {.23f, 1, .32f, 1}, {.23f, 1, .32f, 1}, 0, 0},
  {0, OD_CH_SY, 1, 1.08f, 0, 180, 0, 150, {.23f, 1, .32f, 1}, {.23f, 1, .32f, 1}, 0, 0}};

static double bezier(double x1, double y1, double x2, double y2, double t) {
  double u = t;
  for (int i = 0; i < 8; i++) {
    double x = 3 * (1 - u) * (1 - u) * u * x1 + 3 * (1 - u) * u * u * x2 + u * u * u - t;
    double dx = 3 * (1 - u) * (1 - u) * x1 + 6 * (1 - u) * u * (x2 - x1) + 3 * u * u * (1 - x2);
    if (fabs(x) < 1e-5) break;
    if (fabs(dx) < 1e-6) break;
    u = CLAMP(u - x / dx, 0, 1);
  }
  return 3 * (1 - u) * (1 - u) * u * y1 + 3 * (1 - u) * u * u * y2 + u * u * u;
}

static double ease(const float *e, double t) {
  if (t <= 0) return 0;
  if (t >= 1) return 1;
  return e[0] == 0 && e[1] == 0 && e[2] == 1 && e[3] == 1 ? t : bezier(e[0], e[1], e[2], e[3], t);
}

static const char *skip_sep(const char *s) {
  while (*s == ' ' || *s == ',' || *s == '\n' || *s == '\t' || *s == '\r') s++;
  return s;
}

static gboolean num(const char **s, double *out) {
  const char *p = skip_sep(*s);
  char *e;
  double v = g_ascii_strtod(p, &e);
  if (e == p) return FALSE;
  *out = v;
  *s = e;
  return TRUE;
}

static gboolean flag(const char **s, int *out) {
  const char *p = skip_sep(*s);
  if (*p != '0' && *p != '1') return FALSE;
  *out = *p == '1';
  *s = p + 1;
  return TRUE;
}

static void push(GArray *c, char op, double a, double b, double cc, double d, double e, double f) {
  Cmd m = {op, {a, b, cc, d, e, f}};
  g_array_append_val(c, m);
}

static void arc_to(GArray *c, double x1, double y1, double rx, double ry, double phi, int fa, int fs, double x2, double y2) {
  if (x1 == x2 && y1 == y2) return;
  rx = fabs(rx); ry = fabs(ry);
  if (rx == 0 || ry == 0) { push(c, 'L', x2, y2, 0, 0, 0, 0); return; }
  double cp = cos(phi), sp = sin(phi), dx = (x1 - x2) / 2, dy = (y1 - y2) / 2;
  double xp = cp * dx + sp * dy, yp = -sp * dx + cp * dy;
  double lam = xp * xp / (rx * rx) + yp * yp / (ry * ry);
  if (lam > 1) { rx *= sqrt(lam); ry *= sqrt(lam); }
  double den = rx * rx * yp * yp + ry * ry * xp * xp;
  double co = den > 0 ? sqrt(MAX(0, (rx * rx * ry * ry - den) / den)) : 0;
  if (fa == fs) co = -co;
  double cxp = co * rx * yp / ry, cyp = -co * ry * xp / rx;
  double cx = cp * cxp - sp * cyp + (x1 + x2) / 2, cy = sp * cxp + cp * cyp + (y1 + y2) / 2;
  double t1 = atan2((yp - cyp) / ry, (xp - cxp) / rx), t2 = atan2((-yp - cyp) / ry, (-xp - cxp) / rx), dt = t2 - t1;
  if (fs && dt < 0) dt += 2 * G_PI;
  else if (!fs && dt > 0) dt -= 2 * G_PI;
  int n = (int)ceil(fabs(dt) / (G_PI / 2 + 0.001));
  double d = dt / n, k = 4.0 / 3.0 * tan(d / 4);
#define MAPX(ux, uy) (cx + rx * cp * (ux) - ry * sp * (uy))
#define MAPY(ux, uy) (cy + rx * sp * (ux) + ry * cp * (uy))
  for (int i = 0; i < n; i++) {
    double a0 = t1 + i * d, a1 = a0 + d;
    double ux0 = cos(a0) - k * sin(a0), uy0 = sin(a0) + k * cos(a0);
    double ux1 = cos(a1) + k * sin(a1), uy1 = sin(a1) - k * cos(a1);
    double ex = i == n - 1 ? x2 : MAPX(cos(a1), sin(a1)), ey = i == n - 1 ? y2 : MAPY(cos(a1), sin(a1));
    push(c, 'C', MAPX(ux0, uy0), MAPY(ux0, uy0), MAPX(ux1, uy1), MAPY(ux1, uy1), ex, ey);
  }
#undef MAPX
#undef MAPY
}

static gboolean path_data(GArray *c, const char *s) {
  double x = 0, y = 0, sx = 0, sy = 0, lcx = 0, lcy = 0;
  char op = 0, last = 0;
  for (;;) {
    s = skip_sep(s);
    if (!*s) return TRUE;
    if (g_ascii_isalpha(*s)) op = *s++;
    else if (!op) return FALSE;
    gboolean rel = g_ascii_islower(op);
    double ox = rel ? x : 0, oy = rel ? y : 0, a[7];
    int f1, f2;
    switch (g_ascii_toupper(op)) {
    case 'M':
      if (!num(&s, &a[0]) || !num(&s, &a[1])) return FALSE;
      x = sx = ox + a[0]; y = sy = oy + a[1];
      push(c, 'M', x, y, 0, 0, 0, 0);
      op = rel ? 'l' : 'L';
      break;
    case 'L':
      if (!num(&s, &a[0]) || !num(&s, &a[1])) return FALSE;
      x = ox + a[0]; y = oy + a[1];
      push(c, 'L', x, y, 0, 0, 0, 0);
      break;
    case 'H':
      if (!num(&s, &a[0])) return FALSE;
      x = ox + a[0];
      push(c, 'L', x, y, 0, 0, 0, 0);
      break;
    case 'V':
      if (!num(&s, &a[0])) return FALSE;
      y = oy + a[0];
      push(c, 'L', x, y, 0, 0, 0, 0);
      break;
    case 'C':
      for (int i = 0; i < 6; i++) if (!num(&s, &a[i])) return FALSE;
      push(c, 'C', ox + a[0], oy + a[1], ox + a[2], oy + a[3], ox + a[4], oy + a[5]);
      lcx = ox + a[2]; lcy = oy + a[3]; x = ox + a[4]; y = oy + a[5];
      break;
    case 'S': {
      for (int i = 0; i < 4; i++) if (!num(&s, &a[i])) return FALSE;
      double c1x = x, c1y = y;
      if (last == 'C') { c1x = 2 * x - lcx; c1y = 2 * y - lcy; }
      push(c, 'C', c1x, c1y, ox + a[0], oy + a[1], ox + a[2], oy + a[3]);
      lcx = ox + a[0]; lcy = oy + a[1]; x = ox + a[2]; y = oy + a[3];
      break;
    }
    case 'Q': {
      for (int i = 0; i < 4; i++) if (!num(&s, &a[i])) return FALSE;
      double qx = ox + a[0], qy = oy + a[1], ex = ox + a[2], ey = oy + a[3];
      push(c, 'C', x + (qx - x) * 2 / 3, y + (qy - y) * 2 / 3, ex + (qx - ex) * 2 / 3, ey + (qy - ey) * 2 / 3, ex, ey);
      x = ex; y = ey;
      break;
    }
    case 'A':
      if (!num(&s, &a[0]) || !num(&s, &a[1]) || !num(&s, &a[2]) || !flag(&s, &f1) || !flag(&s, &f2) ||
          !num(&s, &a[5]) || !num(&s, &a[6])) return FALSE;
      arc_to(c, x, y, a[0], a[1], a[2] * G_PI / 180, f1, f2, ox + a[5], oy + a[6]);
      x = ox + a[5]; y = oy + a[6];
      break;
    case 'Z':
      push(c, 'Z', 0, 0, 0, 0, 0, 0);
      x = sx; y = sy;
      op = 0;
      break;
    default: return FALSE;
    }
    char u = g_ascii_toupper(op);
    last = u == 'C' || u == 'S' ? 'C' : 'L';
  }
}

static void emit(cairo_t *cr, GArray *c, guint from, guint to) {
  for (guint i = from; i < to; i++) {
    Cmd *m = &g_array_index(c, Cmd, i);
    switch (m->op) {
    case 'M': cairo_move_to(cr, m->p[0], m->p[1]); break;
    case 'L': cairo_line_to(cr, m->p[0], m->p[1]); break;
    case 'C': cairo_curve_to(cr, m->p[0], m->p[1], m->p[2], m->p[3], m->p[4], m->p[5]); break;
    case 'Z': cairo_close_path(cr); break;
    }
  }
}

static double measure(GArray *c) {
  static cairo_t *cr;
  if (!cr) {
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    cr = cairo_create(s);
    cairo_surface_destroy(s);
    cairo_set_tolerance(cr, 0.005);
  }
  cairo_new_path(cr);
  emit(cr, c, 0, c->len);
  cairo_path_t *p = cairo_copy_path_flat(cr);
  double l = 0, px = 0, py = 0, mx = 0, my = 0;
  for (int j = 0; j < p->num_data; j += p->data[j].header.length) {
    cairo_path_data_t *d = &p->data[j];
    if (d->header.type == CAIRO_PATH_MOVE_TO) { px = mx = d[1].point.x; py = my = d[1].point.y; }
    else if (d->header.type == CAIRO_PATH_LINE_TO) { l += hypot(d[1].point.x - px, d[1].point.y - py); px = d[1].point.x; py = d[1].point.y; }
    else if (d->header.type == CAIRO_PATH_CLOSE_PATH) { l += hypot(mx - px, my - py); px = mx; py = my; }
  }
  cairo_path_destroy(p);
  cairo_new_path(cr);
  return l;
}

static GArray *path_new(const char *name, const char *d) {
  GArray *c = g_array_new(FALSE, FALSE, sizeof(Cmd));
  if (!path_data(c, d)) g_warning("icon %s: cannot read path %s", name, d);
  return c;
}

OdArt *od_art_get(const char *name) {
  static GHashTable *cache;
  if (!name) return NULL;
  if (!cache) cache = g_hash_table_new(g_str_hash, g_str_equal);
  OdArt *a = g_hash_table_lookup(cache, name);
  if (a) return a;
  a = g_new0(OdArt, 1);
  guint lo = 0, hi = od_n_moves;
  while (lo < hi && !a->m) {
    guint mid = (lo + hi) / 2;
    int d = strcmp(name, od_moves[mid].name);
    if (!d) a->m = &od_moves[mid];
    else if (d < 0) hi = mid;
    else lo = mid + 1;
  }
  a->track = swell;
  a->ntracks = G_N_ELEMENTS(swell);
  if (a->m) {
    a->node = od_move_nodes + a->m->node;
    a->track = od_move_tracks + a->m->track;
    a->ntracks = a->m->ntracks;
    for (int i = 0; i < a->m->nnodes; i++) {
      if (!a->node[i].d) continue;
      a->path[i] = path_new(name, a->node[i].d);
      if (a->node[i].d2) {
        a->path2[i] = path_new(name, a->node[i].d2);
        if (a->path2[i]->len != a->path[i]->len) g_warning("icon %s: shapes do not match", name);
      }
      if (a->node[i].dash > 0) a->len[i] = measure(a->path[i]);
    }
  }
  for (int i = 0; i < a->ntracks; i++) {
    a->in_ms = MAX(a->in_ms, a->track[i].delay + a->track[i].ms);
    a->out_ms = MAX(a->out_ms, a->track[i].out_delay + a->track[i].out_ms);
  }
  g_hash_table_insert(cache, g_strdup(name), a);
  return a;
}

static double key_at(const OdMoveTrack *k, double t) {
  const OdMoveKey *q = od_move_keys + k->key;
  for (int i = 1; i < k->nkeys; i++)
    if (t <= q[i].t) {
      double span = q[i].t - q[i - 1].t;
      return q[i - 1].v + (q[i].v - q[i - 1].v) * ease(k->ease, span > 0 ? (t - q[i - 1].t) / span : 1);
    }
  return q[k->nkeys - 1].v;
}

static double part(double ms, double delay, double dur) {
  return dur > 0 ? CLAMP((ms - delay) / dur, 0, 1) : ms >= delay;
}

gboolean od_art_pose(OdArt *a, const OdArtPlay *p, gint64 now, double *v) {
  gboolean rest = TRUE;
  double ms = (now - p->at) / 1000.0;
  static const float out[4] = {.23f, 1, .32f, 1};
  for (int i = 0; i < a->ntracks; i++) {
    const OdMoveTrack *k = &a->track[i];
    double x = k->rest;
    if (p->at && p->hovered) {
      double t = part(ms, k->delay, k->ms);
      if (k->nkeys) {
        x = key_at(k, t);
        if (now - p->at < CARRY_US) x += (p->from[i] - k->rest) * (1 - ease(out, (now - p->at) / (double)CARRY_US));
      } else x = p->from[i] + (k->to - p->from[i]) * ease(k->ease, t);
    } else if (p->at) x = p->from[i] + (k->rest - p->from[i]) * ease(k->out_ease, part(ms, k->out_delay, k->out_ms));
    v[i] = x;
    if (fabs(x - k->rest) > 1e-4) rest = FALSE;
  }
  return rest;
}

void od_art_reset(OdArtPlay *p) { memset(p, 0, sizeof *p); }

static void turn(OdArt *a, OdArtPlay *p, gboolean in, gint64 now) {
  double v[OD_ART_TRACKS];
  od_art_pose(a, p, now, v);
  for (int i = 0; i < a->ntracks; i++) p->from[i] = v[i];
  p->hovered = in;
  p->at = now;
}

void od_art_hover(OdArt *a, OdArtPlay *p, gboolean in, gint64 now) {
  if (in && p->hovered) { p->once = FALSE; return; }
  if (in == p->hovered || (!in && p->once)) return;
  turn(a, p, in, now);
}

void od_art_play(OdArt *a, OdArtPlay *p, gint64 now) {
  if (p->hovered) return;
  turn(a, p, TRUE, now);
  p->once = TRUE;
}

gboolean od_art_busy(OdArt *a, OdArtPlay *p, gint64 now) {
  if (!p->at) return FALSE;
  double ms = (now - p->at) / 1000.0;
  if (p->hovered && p->once && ms >= a->in_ms + 80) { p->once = FALSE; turn(a, p, FALSE, now); return TRUE; }
  return p->hovered ? p->once || ms < MAX(a->in_ms, CARRY_US / 1000) : ms < a->out_ms;
}

static void morph(cairo_t *cr, GArray *a, GArray *b, double t) {
  GArray *c = g_array_sized_new(FALSE, FALSE, sizeof(Cmd), a->len);
  for (guint i = 0; i < a->len; i++) {
    Cmd m = g_array_index(a, Cmd, i), *n = &g_array_index(b, Cmd, i);
    for (int j = 0; j < 6; j++) m.p[j] += (n->p[j] - m.p[j]) * t;
    g_array_append_val(c, m);
  }
  emit(cr, c, 0, c->len);
  g_array_free(c, TRUE);
}

void od_art_render(OdArt *a, cairo_t *cr, double size, const GdkRGBA *fg, const double *v, double squeeze,
                   RsvgHandle *fallback) {
  int n = a->m ? a->m->nnodes : 1;
  double c[OD_ART_NODES][OD_CH_N] = {{0}};
  for (int i = 0; i < n; i++) {
    c[i][OD_CH_SX] = c[i][OD_CH_SY] = 1;
    if (!a->m) continue;
    c[i][OD_CH_OPACITY] = a->node[i].opacity;
    c[i][OD_CH_FILL] = a->node[i].fill;
    c[i][OD_CH_WIDTH] = a->node[i].width;
    c[i][OD_CH_DASH] = a->node[i].dash_at;
  }
  for (int i = 0; i < a->ntracks; i++) c[a->track[i].node][a->track[i].ch] = v[i];
  cairo_save(cr);
  cairo_scale(cr, size / VB, size / VB);
  if (squeeze > 0) {
    double s = 1 - 0.04 * squeeze;
    cairo_translate(cr, VB / 2, VB / 2);
    cairo_scale(cr, s, s);
    cairo_translate(cr, -VB / 2, -VB / 2);
  }
  if (!a->m) {
    cairo_translate(cr, VB / 2, VB / 2);
    cairo_scale(cr, c[0][OD_CH_SX], c[0][OD_CH_SY]);
    cairo_translate(cr, -VB / 2, -VB / 2);
    RsvgRectangle vp = {0, 0, VB, VB};
    if (fallback) rsvg_handle_render_document(fallback, cr, &vp, NULL);
    cairo_restore(cr);
    return;
  }
  cairo_rectangle(cr, 0, 0, VB, VB);
  cairo_clip(cr);
  if (a->m->crisp) cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_matrix_t M[OD_ART_NODES], base;
  double alpha[OD_ART_NODES];
  cairo_get_matrix(cr, &base);
  for (int i = 0; i < n; i++) {
    const OdMoveNode *e = &a->node[i];
    double *q = c[i];
    M[i] = e->parent < 0 ? base : M[e->parent];
    alpha[i] = CLAMP(q[OD_CH_OPACITY], 0, 1) * (e->parent < 0 ? 1 : alpha[e->parent]);
    cairo_matrix_translate(&M[i], q[OD_CH_X] + e->ox, q[OD_CH_Y] + e->oy);
    if (q[OD_CH_R] != 0) cairo_matrix_rotate(&M[i], q[OD_CH_R] * G_PI / 180);
    if (q[OD_CH_K] != 0) {
      cairo_matrix_t sk;
      cairo_matrix_init(&sk, 1, 0, tan(q[OD_CH_K] * G_PI / 180), 1, 0, 0);
      cairo_matrix_multiply(&M[i], &sk, &M[i]);
    }
    double sx = q[OD_CH_SX], sy = q[OD_CH_SY];
    if (fabs(sx) < 1e-3 || fabs(sy) < 1e-3) { alpha[i] = 0; sx = sy = 1; }
    cairo_matrix_scale(&M[i], sx, sy);
    cairo_matrix_translate(&M[i], -e->ox, -e->oy);
    if (!e->d || alpha[i] <= 0.004) continue;
    gboolean fill = (e->flags & 1) && q[OD_CH_FILL] > 0.004, stroke = (e->flags & 2) && q[OD_CH_WIDTH] > 0.01;
    gboolean group = fill && stroke && alpha[i] * fg->alpha < 0.999;
    double f = fg->alpha * alpha[i], g = group ? 1 : f;
    cairo_save(cr);
    if (group) cairo_push_group(cr);
    cairo_set_matrix(cr, &M[i]);
    if (a->path2[i] && q[OD_CH_MORPH] != 0 && a->path2[i]->len == a->path[i]->len) morph(cr, a->path[i], a->path2[i], q[OD_CH_MORPH]);
    else emit(cr, a->path[i], 0, a->path[i]->len);
    if (fill) {
      cairo_set_fill_rule(cr, e->flags & 4 ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
      cairo_set_source_rgba(cr, fg->red, fg->green, fg->blue, g * CLAMP(q[OD_CH_FILL], 0, 1));
      if (stroke) cairo_fill_preserve(cr); else cairo_fill(cr);
    }
    if (stroke) {
      cairo_set_source_rgba(cr, fg->red, fg->green, fg->blue, g);
      cairo_set_line_width(cr, q[OD_CH_WIDTH]);
      cairo_set_line_cap(cr, e->flags & 8 ? CAIRO_LINE_CAP_ROUND : CAIRO_LINE_CAP_BUTT);
      if (e->dash > 0 && a->len[i] > 0) {
        double d[2] = {e->dash * a->len[i], e->gap * a->len[i]};
        cairo_set_dash(cr, d, 2, q[OD_CH_DASH] * a->len[i]);
      }
      cairo_stroke(cr);
    }
    cairo_new_path(cr);
    if (group) {
      cairo_set_matrix(cr, &base);
      cairo_pop_group_to_source(cr);
      cairo_paint_with_alpha(cr, f);
    }
    cairo_restore(cr);
  }
  cairo_restore(cr);
}
