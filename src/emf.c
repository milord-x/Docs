#include "emf.h"
#include <math.h>
#include <string.h>

#define MAX_IMAGE (64 << 20)
#define MAX_RAW   (256 << 20)
#define MAX_TIME  (3 * G_USEC_PER_SEC)
#define MAX_OBJECTS 65536

typedef struct { const guint8 *p; gsize n; } In;

static inline guint u8at(In d, gsize o) { return o < d.n ? d.p[o] : 0; }
static inline guint u16at(In d, gsize o) { return o + 2 <= d.n ? d.p[o] | d.p[o + 1] << 8 : 0; }
static inline int s16at(In d, gsize o) { return (gint16)u16at(d, o); }
static inline guint32 u32at(In d, gsize o) { return o + 4 <= d.n ? d.p[o] | d.p[o + 1] << 8 | d.p[o + 2] << 16 | (guint32)d.p[o + 3] << 24 : 0; }
static inline gint32 s32at(In d, gsize o) { return (gint32)u32at(d, o); }
static double f32at(In d, gsize o) {
  guint32 v = u32at(d, o);
  float f;
  memcpy(&f, &v, 4);
  return isfinite(f) ? CLAMP(f, -1e9, 1e9) : 0;
}
static In sub(In d, gsize o, gsize n) {
  if (o > d.n) return (In){0};
  return (In){d.p + o, MIN(n, d.n - o)};
}

static gboolean is_emf(In d) { return d.n >= 88 && u32at(d, 0) == 1 && u32at(d, 40) == 0x464D4520; }
static gboolean is_wmf(In d) {
  if (d.n >= 40 && u32at(d, 0) == 0x9AC6CDD7) return TRUE;
  return d.n >= 18 && (u16at(d, 0) == 1 || u16at(d, 0) == 2) && u16at(d, 2) == 9 && (u16at(d, 4) == 0x300 || u16at(d, 4) == 0x100);
}

gboolean od_emf_is(const void *data, gsize len) {
  In d = {data, len};
  return is_emf(d) || is_wmf(d) || (len > 18 && d.p[0] == 0x1F && d.p[1] == 0x8B);
}

static guint8 *wrapped_emf(In d, gsize *len) {
  if (!is_wmf(d)) return NULL;
  gsize at = (u32at(d, 0) == 0x9AC6CDD7 ? u16at(d, 24) != 9 && u16at(d, 26) == 9 ? 24 : 22 : 0) + 18;
  GByteArray *g = NULL;
  guint total = 0;
  while (at + 6 <= d.n) {
    gsize n = (gsize)u32at(d, at) * 2;
    if (n < 6 || n > d.n - at) break;
    In r = sub(d, at, n);
    at += n;
    if (u16at(r, 4) != 0x626 || u16at(r, 6) != 15 || u32at(r, 10) != 0x43464D57) { if (g || u16at(r, 4) != 0x626) break; continue; }
    guint size = u32at(r, 32);
    if (!g) { g = g_byte_array_new(); total = u32at(r, 40); }
    In part = sub(r, 44, size);
    if (part.n) g_byte_array_append(g, part.p, part.n);
    if (!u32at(r, 36) || g->len >= total) break;
  }
  if (!g) return NULL;
  *len = g->len;
  gboolean ok = total && g->len >= total && is_emf((In){g->data, g->len});
  guint8 *out = g_byte_array_free(g, !ok);
  return ok ? out : NULL;
}

static GBytes *unwrap(GBytes *b) {
  In d;
  d.p = g_bytes_get_data(b, &d.n);
  gsize n;
  guint8 *e = wrapped_emf(d, &n);
  if (!e) return b;
  g_bytes_unref(b);
  return g_bytes_new_take(e, n);
}

static GBytes *unpack(GBytes *b) {
  In d;
  d.p = g_bytes_get_data(b, &d.n);
  if (d.n < 18) return NULL;
  if (d.p[0] != 0x1F || d.p[1] != 0x8B) return is_emf(d) || is_wmf(d) ? unwrap(g_bytes_ref(b)) : NULL;
  GInputStream *in = g_memory_input_stream_new_from_bytes(b);
  GZlibDecompressor *z = g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_GZIP);
  GInputStream *s = g_converter_input_stream_new(in, G_CONVERTER(z));
  GByteArray *out = g_byte_array_new();
  guint8 *buf = g_malloc(65536);
  for (gssize n; out->len < MAX_RAW && (n = g_input_stream_read(s, buf, 65536, NULL, NULL)) > 0;) g_byte_array_append(out, buf, n);
  g_free(buf);
  g_object_unref(s); g_object_unref(z); g_object_unref(in);
  GBytes *r = g_byte_array_free_to_bytes(out);
  d.p = g_bytes_get_data(r, &d.n);
  if (is_emf(d) || is_wmf(d)) return unwrap(r);
  g_bytes_unref(r);
  return NULL;
}

typedef struct { double x, y; } Pt;
typedef struct { guint8 op; Pt p[3]; } Seg;

typedef struct Clip {
  int ref;
  struct Clip *up;
  GArray *path;
  gboolean evenodd;
} Clip;

enum { O_NONE, O_PEN, O_BRUSH, O_FONT, O_OTHER };
typedef struct { guint rgb; double a; } Col;

typedef struct {
  int ref, kind;
  gboolean null;
  double width;
  Col col;
  int dash, cap, join;
  double pat[16];
  int npat;
  gboolean cosmetic;
  int hatch;
  Col back;
  cairo_pattern_t *fill;
  gboolean mono;
  guint32 *pal;
  char *face;
  double height, escape;
  int weight, charset;
  gboolean italic, under, strike, em;
} Obj;

typedef struct {
  Obj *pen, *brush, *font;
  Col text, bk;
  gboolean opaque;
  int align, evenodd, rop2;
  double wox, woy, wex, wey, vox, voy, vex, vey;
  int map;
  cairo_matrix_t world;
  Pt cur, brush_org;
  double miter;
  Clip *clip;
  gboolean cw;
  double spacing;
  cairo_matrix_t page;
} Dc;

typedef struct Plus Plus;

typedef struct {
  cairo_t *cr;
  cairo_matrix_t base;
  Dc dc;
  GArray *stack;
  GHashTable *objs;
  Obj *stock[20];
  GArray *path;
  gboolean in_path, wmf;
  Clip *applied;
  gboolean saved;
  double px;
  gint64 until;
  guint ops;
  int depth;
  guint32 pal[256];
  Plus *plus;
} Pl;

static Obj *obj_new(int kind) {
  Obj *o = g_new0(Obj, 1);
  o->ref = 1;
  o->kind = kind;
  o->hatch = -1;
  o->col.a = o->back.a = 1;
  return o;
}
static Obj *obj_ref(Obj *o) { if (o) o->ref++; return o; }
static void obj_unref(Obj *o) {
  if (!o || --o->ref) return;
  if (o->fill) cairo_pattern_destroy(o->fill);
  g_free(o->face);
  g_free(o->pal);
  g_free(o);
}
static void set_obj(Obj **slot, Obj *o) { obj_ref(o); obj_unref(*slot); *slot = o; }

static void clip_unref(Clip *c) {
  while (c && !--c->ref) {
    Clip *up = c->up;
    g_array_free(c->path, TRUE);
    g_free(c);
    c = up;
  }
}

static void dc_hold(Dc *d) {
  obj_ref(d->pen); obj_ref(d->brush); obj_ref(d->font);
  if (d->clip) d->clip->ref++;
}
static void dc_drop(Dc *d) { obj_unref(d->pen); obj_unref(d->brush); obj_unref(d->font); clip_unref(d->clip); }

static gboolean late(Pl *p) { return (++p->ops & 63) == 0 && g_get_monotonic_time() > p->until; }

static cairo_matrix_t matrix(const Pl *p) {
  const Dc *d = &p->dc;
  double sx = d->wex ? d->vex / d->wex : 1, sy = d->wey ? d->vey / d->wey : 1;
  if (!p->wmf) {
    double mm = p->px;
    switch (d->map) {
    case 1: sx = sy = 1; break;
    case 2: sx = mm / 10; sy = -mm / 10; break;
    case 3: sx = mm / 100; sy = -mm / 100; break;
    case 4: sx = mm * .254; sy = -mm * .254; break;
    case 5: sx = mm * .0254; sy = -mm * .0254; break;
    case 6: sx = mm * 25.4 / 1440; sy = -sx; break;
    case 7: { double k = MIN(fabs(sx), fabs(sy)); sx = sx < 0 ? -k : k; sy = sy < 0 ? -k : k; break; }
    default: break;
    }
  }
  cairo_matrix_t m, r;
  cairo_matrix_init(&m, sx, 0, 0, sy, d->vox - d->wox * sx, d->voy - d->woy * sy);
  cairo_matrix_multiply(&r, &d->world, &m);
  return r;
}

static Pt map(const cairo_matrix_t *m, double x, double y) {
  cairo_matrix_transform_point(m, &x, &y);
  if (!isfinite(x) || !isfinite(y)) x = y = 0;
  return (Pt){CLAMP(x, -1e7, 1e7), CLAMP(y, -1e7, 1e7)};
}
static double scale_of(const cairo_matrix_t *m) { return sqrt(fabs(m->xx * m->yy - m->xy * m->yx)); }

static gboolean usable(const cairo_matrix_t *m) {
  double d = m->xx * m->yy - m->xy * m->yx;
  return isfinite(d) && fabs(d) > 1e-12 && fabs(d) < 1e15 && isfinite(m->x0) && isfinite(m->y0);
}

static void seg(Pl *p, char op, Pt a, Pt b, Pt c) {
  if (p->path->len > 4000000) return;
  Seg s = {op, {a, b, c}};
  g_array_append_val(p->path, s);
}
#define MOVE(a) seg(p, 'M', a, (Pt){0}, (Pt){0})
#define LINE(a) seg(p, 'L', a, (Pt){0}, (Pt){0})
#define SHUT()  seg(p, 'Z', (Pt){0}, (Pt){0}, (Pt){0})

static void emit(cairo_t *cr, const GArray *path) {
  cairo_new_path(cr);
  for (guint i = 0; i < path->len; i++) {
    const Seg *s = &g_array_index(path, Seg, i);
    if (s->op == 'M') cairo_move_to(cr, s->p[0].x, s->p[0].y);
    else if (s->op == 'L') cairo_line_to(cr, s->p[0].x, s->p[0].y);
    else if (s->op == 'C') cairo_curve_to(cr, s->p[0].x, s->p[0].y, s->p[1].x, s->p[1].y, s->p[2].x, s->p[2].y);
    else cairo_close_path(cr);
  }
}

static void clip_chain(cairo_t *cr, const Clip *c) {
  for (int guard = 0; c && guard < 2000; c = c->up, guard++) {
    emit(cr, c->path);
    cairo_set_fill_rule(cr, c->evenodd ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
    cairo_clip(cr);
  }
}

static cairo_t *ready(Pl *p) {
  if (!p->saved || p->applied != p->dc.clip) {
    if (p->saved) cairo_restore(p->cr);
    cairo_save(p->cr);
    p->saved = TRUE;
    clip_chain(p->cr, p->dc.clip);
    if (p->dc.clip) p->dc.clip->ref++;
    clip_unref(p->applied);
    p->applied = p->dc.clip;
  }
  return p->cr;
}

static void clip_push(Pl *p, GArray *path, gboolean evenodd) {
  Clip *c = g_new0(Clip, 1);
  c->ref = 1;
  c->path = path;
  c->evenodd = evenodd;
  c->up = p->dc.clip;
  p->dc.clip = c;
}
static void clip_reset(Pl *p) { clip_unref(p->dc.clip); p->dc.clip = NULL; }

static GArray *rect_path(const cairo_matrix_t *m, double x1, double y1, double x2, double y2, gboolean outside) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Seg));
  if (outside) {
    Seg o[5] = {{'M', {{-2e7, -2e7}}}, {'L', {{2e7, -2e7}}}, {'L', {{2e7, 2e7}}}, {'L', {{-2e7, 2e7}}}, {'Z', {{0}}}};
    g_array_append_vals(a, o, 5);
  }
  Seg s[5] = {{'M', {map(m, x1, y1)}}, {'L', {map(m, x2, y1)}}, {'L', {map(m, x2, y2)}}, {'L', {map(m, x1, y2)}}, {'Z', {{0}}}};
  g_array_append_vals(a, s, 5);
  return a;
}

static void set_col(cairo_t *cr, Col c) {
  cairo_set_source_rgba(cr, (c.rgb & 255) / 255.0, (c.rgb >> 8 & 255) / 255.0, (c.rgb >> 16 & 255) / 255.0, c.a);
}

static void hatch_fill(Pl *p, const Obj *b, gboolean opaque, Col back) {
  cairo_t *cr = p->cr;
  cairo_save(cr);
  cairo_clip_preserve(cr);
  if (opaque) { set_col(cr, back); cairo_paint(cr); }
  double x1, y1, x2, y2, step = MAX(8, 2.2 * p->px);
  cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
  cairo_new_path(cr);
  double n = MAX((x2 - x1) / step, (y2 - y1) / step);
  if (n < 4000 && n > 0) {
    int h = b->hatch;
    x1 = floor(x1 / step) * step; y1 = floor(y1 / step) * step;
    double hgt = y2 - y1 + step;
    for (double y = y1; y < y2 + step; y += step) if (h == 0 || h == 4) { cairo_move_to(cr, x1, y + step / 2); cairo_line_to(cr, x2, y + step / 2); }
    for (double x = x1; x < x2 + step; x += step) if (h == 1 || h == 4) { cairo_move_to(cr, x + step / 2, y1); cairo_line_to(cr, x + step / 2, y2); }
    hgt = ceil(hgt / step) * step;
    for (double x = x1 - hgt; x < x2 + step; x += step) if (h == 2 || h == 5) { cairo_move_to(cr, x, y1); cairo_line_to(cr, x + hgt, y1 + hgt); }
    for (double x = x1; x < x2 + hgt + step; x += step) if (h == 3 || h == 5) { cairo_move_to(cr, x, y1); cairo_line_to(cr, x - hgt, y1 + hgt); }
    set_col(cr, b->col);
    cairo_set_dash(cr, NULL, 0, 0);
    cairo_set_line_width(cr, step / 8);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
  cairo_new_path(cr);
}

static void fill_with(Pl *p, const Obj *b, gboolean evenodd, gboolean keep) {
  cairo_t *cr = p->cr;
  if (!b || b->null) return;
  cairo_set_fill_rule(cr, evenodd ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
  if (b->hatch >= 0) {
    cairo_path_t *was = keep ? cairo_copy_path(cr) : NULL;
    hatch_fill(p, b, p->dc.opaque, p->dc.bk);
    if (was) { cairo_append_path(cr, was); cairo_path_destroy(was); }
    return;
  }
  if (b->mono) {
    set_col(cr, p->dc.bk);
    cairo_fill_preserve(cr);
    cairo_save(cr);
    cairo_clip_preserve(cr);
    set_col(cr, p->dc.text);
    cairo_mask(cr, b->fill);
    cairo_restore(cr);
    if (!keep) cairo_new_path(cr);
    return;
  }
  if (b->fill) cairo_set_source(cr, b->fill);
  else set_col(cr, b->col);
  if (keep) cairo_fill_preserve(cr); else cairo_fill(cr);
}

static double hairline(Pl *p) {
  double x = 1, y = 0;
  cairo_device_to_user_distance(p->cr, &x, &y);
  double w = hypot(x, y);
  return isfinite(w) && w > 0 ? w : 1;
}

static void stroke_with(Pl *p, const Obj *n, double scale) {
  cairo_t *cr = p->cr;
  if (!n || n->null) { cairo_new_path(cr); return; }
  double hair = hairline(p), w = MAX(n->cosmetic ? MAX(n->width, 1) : n->width * scale, hair * .8);
  if (!isfinite(w)) w = hair;
  cairo_set_line_width(cr, w);
  cairo_set_line_cap(cr, n->cap == 1 ? CAIRO_LINE_CAP_SQUARE : n->cap == 2 ? CAIRO_LINE_CAP_BUTT : CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, n->join == 1 ? CAIRO_LINE_JOIN_BEVEL : n->join == 2 ? CAIRO_LINE_JOIN_MITER : CAIRO_LINE_JOIN_ROUND);
  cairo_set_miter_limit(cr, MAX(p->dc.miter, 1));
  static const double std[][6] = {{0}, {3, 1}, {1, 1}, {3, 1, 1, 1}, {3, 1, 1, 1, 1, 1}};
  double u[16], unit = MAX(w, hair), sum = 0;
  int nd = 0;
  if (n->dash >= 1 && n->dash <= 4) {
    nd = n->dash == 1 || n->dash == 2 ? 2 : n->dash == 3 ? 4 : 6;
    for (int i = 0; i < nd; i++) u[i] = std[n->dash][i] * unit * (n->width <= 1 ? 3 : 1);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
  } else if (n->dash == 7) {
    nd = n->npat;
    for (int i = 0; i < nd; i++) u[i] = MAX(0, n->pat[i] * (n->cosmetic ? 1 : scale));
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
  }
  for (int i = 0; i < nd; i++) sum += u[i];
  double x1, y1, x2, y2;
  cairo_path_extents(cr, &x1, &y1, &x2, &y2);
  if (nd && sum > hair * .5 && (x2 - x1 + y2 - y1) / sum < 20000) cairo_set_dash(cr, u, nd, 0);
  else cairo_set_dash(cr, NULL, 0, 0);
  if (n->fill) cairo_set_source(cr, n->fill); else set_col(cr, n->col);
  cairo_stroke(cr);
}

static void figure(Pl *p, gboolean fill, gboolean stroke) {
  if (p->in_path) return;
  if (p->path->len && p->dc.rop2 != 11) {
    cairo_matrix_t m = matrix(p);
    gboolean f = fill && p->dc.brush && !p->dc.brush->null, s = stroke && p->dc.pen && !p->dc.pen->null;
    if (f || s) {
      ready(p);
      emit(p->cr, p->path);
      if (f) fill_with(p, p->dc.brush, p->dc.evenodd, s);
      if (s) stroke_with(p, p->dc.pen, scale_of(&m));
    }
  }
  g_array_set_size(p->path, 0);
}

typedef Pt (*GetPt)(In d, gsize i);
static Pt pt16(In d, gsize i) { return (Pt){s16at(d, i * 4), s16at(d, i * 4 + 2)}; }
static Pt pt32(In d, gsize i) { return (Pt){s32at(d, i * 8), s32at(d, i * 8 + 4)}; }

static void line_pts(Pl *p, const cairo_matrix_t *m, In d, GetPt get, gsize n, gboolean to) {
  n = MIN(n, d.n / (get == pt16 ? 4 : 8));
  for (gsize i = 0; i < n; i++) {
    Pt q = get(d, i), a = map(m, q.x, q.y);
    if (!i && !to) MOVE(a); else LINE(a);
    p->dc.cur = q;
  }
}
static void bezier_pts(Pl *p, const cairo_matrix_t *m, In d, GetPt get, gsize n, gboolean to) {
  n = MIN(n, d.n / (get == pt16 ? 4 : 8));
  gsize i = 0;
  if (!to && n) { Pt q = get(d, 0); MOVE(map(m, q.x, q.y)); i = 1; }
  for (; i + 3 <= n; i += 3) {
    Pt a = get(d, i), b = get(d, i + 1), c = get(d, i + 2);
    seg(p, 'C', map(m, a.x, a.y), map(m, b.x, b.y), map(m, c.x, c.y));
    p->dc.cur = c;
  }
}
static void start_here(Pl *p, const cairo_matrix_t *m) {
  if (!p->in_path || !p->path->len || g_array_index(p->path, Seg, p->path->len - 1).op == 'Z') MOVE(map(m, p->dc.cur.x, p->dc.cur.y));
}

static void arc_path(Pl *p, const cairo_matrix_t *m, double x1, double y1, double x2, double y2, double a, double sweep, int join) {
  double cx = (x1 + x2) / 2, cy = (y1 + y2) / 2, rx = (x2 - x1) / 2, ry = (y2 - y1) / 2;
  int n = CLAMP((int)ceil(fabs(sweep) / (G_PI / 2) - 1e-9), 1, 8);
  double st = sweep / n, k = 4.0 / 3 * tan(st / 4);
  Pt s = map(m, cx + rx * cos(a), cy + ry * sin(a));
  if (join == 1) LINE(s); else MOVE(s);
  for (int i = 0; i < n; i++, a += st) {
    double b = a + st;
    seg(p, 'C', map(m, cx + rx * (cos(a) - k * sin(a)), cy + ry * (sin(a) + k * cos(a))),
        map(m, cx + rx * (cos(b) + k * sin(b)), cy + ry * (sin(b) - k * cos(b))), map(m, cx + rx * cos(b), cy + ry * sin(b)));
  }
}

static void ellipse(Pl *p, double x1, double y1, double x2, double y2) {
  cairo_matrix_t m = matrix(p);
  arc_path(p, &m, x1, y1, x2, y2, 0, 2 * G_PI, 0);
  SHUT();
  figure(p, TRUE, TRUE);
}

static void rectangle(Pl *p, double x1, double y1, double x2, double y2) {
  cairo_matrix_t m = matrix(p);
  MOVE(map(&m, x1, y1)); LINE(map(&m, x2, y1)); LINE(map(&m, x2, y2)); LINE(map(&m, x1, y2));
  SHUT();
  figure(p, TRUE, TRUE);
}

static void round_rect(Pl *p, double x1, double y1, double x2, double y2, double ew, double eh) {
  cairo_matrix_t m = matrix(p);
  if (x1 > x2) { double t = x1; x1 = x2; x2 = t; }
  if (y1 > y2) { double t = y1; y1 = y2; y2 = t; }
  ew = MIN(fabs(ew), x2 - x1); eh = MIN(fabs(eh), y2 - y1);
  arc_path(p, &m, x2 - ew, y1, x2, y1 + eh, -G_PI / 2, G_PI / 2, 0);
  arc_path(p, &m, x2 - ew, y2 - eh, x2, y2, 0, G_PI / 2, 1);
  arc_path(p, &m, x1, y2 - eh, x1 + ew, y2, G_PI / 2, G_PI / 2, 1);
  arc_path(p, &m, x1, y1, x1 + ew, y1 + eh, G_PI, G_PI / 2, 1);
  SHUT();
  figure(p, TRUE, TRUE);
}

enum { ARC, CHORD, PIE, ARCTO };
static void arc_rec(Pl *p, int kind, double x1, double y1, double x2, double y2, Pt s, Pt e) {
  cairo_matrix_t m = matrix(p);
  double cx = (x1 + x2) / 2, cy = (y1 + y2) / 2, rx = fabs(x2 - x1) / 2, ry = fabs(y2 - y1) / 2;
  if (rx < 1e-9 || ry < 1e-9) return;
  double a = atan2((s.y - cy) / ry, (s.x - cx) / rx), b = atan2((e.y - cy) / ry, (e.x - cx) / rx);
  gboolean flip = m.xx * m.yy - m.xy * m.yx < 0;
  double sweep = b - a;
  if (p->dc.cw != flip) { while (sweep <= 1e-9) sweep += 2 * G_PI; } else while (sweep >= -1e-9) sweep -= 2 * G_PI;
  if (kind == ARCTO) start_here(p, &m);
  if (kind == PIE) MOVE(map(&m, cx, cy));
  arc_path(p, &m, cx - rx, cy - ry, cx + rx, cy + ry, a, sweep, kind == PIE || kind == ARCTO);
  if (kind == PIE || kind == CHORD) SHUT();
  if (kind == ARCTO) p->dc.cur = (Pt){cx + rx * cos(a + sweep), cy + ry * sin(a + sweep)};
  figure(p, kind == PIE || kind == CHORD, TRUE);
}

static cairo_surface_t *from_pixbuf(In bits) {
  GdkPixbufLoader *l = gdk_pixbuf_loader_new();
  gboolean ok = gdk_pixbuf_loader_write(l, bits.p, bits.n, NULL);
  ok = gdk_pixbuf_loader_close(l, NULL) && ok;
  GdkPixbuf *pb = ok ? gdk_pixbuf_loader_get_pixbuf(l) : NULL;
  cairo_surface_t *s = NULL;
  int w = pb ? gdk_pixbuf_get_width(pb) : 0, h = pb ? gdk_pixbuf_get_height(pb) : 0;
  if (w > 0 && h > 0 && w <= 32767 && h <= 32767) {
    s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    const guint8 *in = gdk_pixbuf_read_pixels(pb);
    guint8 *out = cairo_image_surface_get_data(s);
    int n = gdk_pixbuf_get_n_channels(pb), is = gdk_pixbuf_get_rowstride(pb), os = cairo_image_surface_get_stride(s);
    for (int y = 0; out && y < h; y++)
      for (int x = 0; x < w; x++) {
        const guint8 *q = in + (gsize)y * is + x * n;
        guint a = n == 4 ? q[3] : 255;
        ((guint32 *)(out + (gsize)y * os))[x] = a << 24 | (q[0] * a / 255) << 16 | (q[1] * a / 255) << 8 | q[2] * a / 255;
      }
    cairo_surface_mark_dirty(s);
  }
  g_object_unref(l);
  return s;
}

static void unrle(In src, guint8 *dst, int w, int h, int bpp) {
  gsize i = 0;
  int x = 0, y = 0;
  #define PUT(v) do { if (x < w && y < h) dst[(gsize)y * w + x] = (v); x++; } while (0)
  while (i + 2 <= src.n && y < h) {
    guint n = src.p[i], v = src.p[i + 1];
    i += 2;
    if (n) { for (guint k = 0; k < n; k++) PUT(bpp == 8 ? v : k & 1 ? v & 15 : v >> 4); continue; }
    if (v == 0) { x = 0; y++; }
    else if (v == 1) break;
    else if (v == 2) { x += u8at(src, i); y += u8at(src, i + 1); i += 2; }
    else {
      guint bytes = bpp == 8 ? v : (v + 1) / 2;
      for (guint k = 0; k < v; k++) { guint b = u8at(src, i + (bpp == 8 ? k : k / 2)); PUT(bpp == 8 ? b : k & 1 ? b & 15 : b >> 4); }
      i += (bytes + 1) & ~1u;
    }
  }
  #undef PUT
}

static int shift_of(guint32 m) { return m ? __builtin_ctz(m) : 0; }
static guint scale8(guint32 v, guint32 m) {
  if (!m) return 0;
  guint32 top = m >> shift_of(m);
  return (guint)((guint64)((v & m) >> shift_of(m)) * 255 / top);
}

static cairo_surface_t *dib(In bi, In bits, gboolean alpha, gboolean pal_idx) {
  guint hs = u32at(bi, 0);
  gboolean core = hs == 12;
  if ((!core && hs < 40) || hs > bi.n) return NULL;
  int w = core ? (int)u16at(bi, 4) : s32at(bi, 4), h = core ? (int)u16at(bi, 6) : s32at(bi, 8);
  int bpp = core ? (int)u16at(bi, 10) : (int)u16at(bi, 14);
  guint comp = core ? 0 : u32at(bi, 16), used = core ? 0 : u32at(bi, 32);
  gboolean up = h > 0;
  if (h == G_MININT || w <= 0 || !h) return NULL;
  h = ABS(h);
  if (comp == 4 || comp == 5) return from_pixbuf(bits);
  if (w > 32767 || h > 32767 || (gint64)w * h > MAX_IMAGE) return NULL;
  if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return NULL;
  guint32 mr = bpp == 16 ? 0x7C00 : 0xFF0000, mg = bpp == 16 ? 0x3E0 : 0xFF00, mb = bpp == 16 ? 0x1F : 0xFF;
  gsize at = hs;
  if (comp == 3) {
    mr = u32at(bi, 40); mg = u32at(bi, 44); mb = u32at(bi, 48);
    if (hs == 40) at += 12;
  }
  guint32 pal[256] = {0};
  if (bpp <= 8) {
    guint n = 1u << bpp, step = core ? 3 : 4;
    if (used && used < n) n = used;
    for (guint i = 0; i < n && !pal_idx; i++) pal[i] = u8at(bi, at + i * step) | u8at(bi, at + i * step + 1) << 8 | u8at(bi, at + i * step + 2) << 16;
  }
  gsize stride = (((gsize)w * bpp + 31) / 32) * 4;
  guint8 *flat = NULL;
  if (comp == 1 || comp == 2) {
    if (bpp != 8 && bpp != 4) return NULL;
    flat = g_try_malloc0((gsize)w * h);
    if (!flat) return NULL;
    unrle(bits, flat, w, h, bpp);
  } else if (bits.n < stride) return NULL;
  cairo_surface_t *s = cairo_image_surface_create(alpha ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, w, h);
  if (cairo_surface_status(s)) { cairo_surface_destroy(s); g_free(flat); return NULL; }
  guint8 *out = cairo_image_surface_get_data(s);
  int os = cairo_image_surface_get_stride(s);
  for (int y = 0; y < h; y++) {
    gsize row = (gsize)(up ? h - 1 - y : y);
    guint32 *q = (guint32 *)(out + (gsize)y * os);
    if (flat) { for (int x = 0; x < w; x++) q[x] = 0xFF000000u | pal[flat[row * w + x]]; continue; }
    In r = sub(bits, row * stride, stride);
    if (r.n < stride) continue;
    for (int x = 0; x < w; x++) {
      guint32 v;
      switch (bpp) {
      case 1: v = 0xFF000000u | pal[r.p[x >> 3] >> (7 - (x & 7)) & 1]; break;
      case 4: v = 0xFF000000u | pal[x & 1 ? r.p[x >> 1] & 15 : r.p[x >> 1] >> 4]; break;
      case 8: v = 0xFF000000u | pal[r.p[x]]; break;
      case 16: { guint32 k = r.p[x * 2] | r.p[x * 2 + 1] << 8; v = 0xFF000000u | scale8(k, mr) << 16 | scale8(k, mg) << 8 | scale8(k, mb); break; }
      case 24: v = 0xFF000000u | r.p[x * 3] | r.p[x * 3 + 1] << 8 | r.p[x * 3 + 2] << 16; break;
      default:
        memcpy(&v, r.p + x * 4, 4);
        v = GUINT32_FROM_LE(v);
        if (comp == 3 && !alpha) v = scale8(v, mr) << 16 | scale8(v, mg) << 8 | scale8(v, mb);
        if (!alpha) v |= 0xFF000000u;
      }
      q[x] = v;
    }
  }
  g_free(flat);
  cairo_surface_mark_dirty(s);
  return s;
}

static cairo_surface_t *bitmap16(In d) {
  int w = s16at(d, 2), h = s16at(d, 4);
  guint bpp = u8at(d, 9);
  guint8 hd[40] = {40};
  gsize from = u16at(d, 6), to = (((gsize)MAX(w, 0) * bpp + 31) / 32) * 4;
  if (w <= 0 || h <= 0 || !from || (bpp != 1 && bpp != 16 && bpp != 24 && bpp != 32) || (gint64)to * h > MAX_RAW || d.n < 10 + from * h) return NULL;
  guint8 *bits = g_malloc0(to * h), *bi = g_malloc0(48);
  memcpy(bi, hd, 40);
  bi[4] = w & 255; bi[5] = w >> 8; memset(bi + 8, 255, 4); bi[8] = -h & 255; bi[9] = -h >> 8 & 255; bi[12] = 1; bi[14] = bpp;
  memset(bi + 44, 255, 3);
  for (int y = 0; y < h; y++) memcpy(bits + y * to, d.p + 10 + y * from, MIN(from, to));
  cairo_surface_t *s = dib((In){bi, 48}, (In){bits, to * h}, FALSE, FALSE);
  g_free(bits); g_free(bi);
  return s;
}

static cairo_operator_t rop_op(guint32 rop, gboolean *ok) {
  *ok = TRUE;
  switch (rop & 0xFFFFFF) {
  case 0x8800C6: case 0xC000CA: return CAIRO_OPERATOR_MULTIPLY;
  case 0xEE0086: case 0xBB0226: return CAIRO_OPERATOR_SCREEN;
  case 0x660046: return CAIRO_OPERATOR_DIFFERENCE;
  case 0xAA0029: *ok = FALSE; return CAIRO_OPERATOR_OVER;
  default: return CAIRO_OPERATOR_OVER;
  }
}

static void blit(Pl *p, cairo_surface_t *s, const cairo_matrix_t *unit, double sx, double sy, double sw, double sh, guint32 rop, double alpha) {
  gboolean ok;
  cairo_operator_t op = rop_op(rop, &ok);
  if (!s) return;
  if (!ok || !usable(unit) || fabs(sw) < 1e-6 || fabs(sh) < 1e-6) return;
  cairo_t *cr = ready(p);
  cairo_save(cr);
  cairo_transform(cr, unit);
  cairo_new_path(cr);
  double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
  double u1 = CLAMP(-sx / sw, 0, 1), u2 = CLAMP((iw - sx) / sw, 0, 1), v1 = CLAMP(-sy / sh, 0, 1), v2 = CLAMP((ih - sy) / sh, 0, 1);
  cairo_rectangle(cr, MIN(u1, u2), MIN(v1, v2), fabs(u2 - u1), fabs(v2 - v1));
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
  cairo_clip(cr);
  cairo_set_operator(cr, op);
  cairo_matrix_t pm;
  cairo_matrix_init(&pm, sw, 0, 0, sh, sx, sy);
  cairo_pattern_t *pt = cairo_pattern_create_for_surface(s);
  cairo_pattern_set_matrix(pt, &pm);
  cairo_pattern_set_extend(pt, CAIRO_EXTEND_PAD);
  double ux = 1, uy = 0;
  cairo_user_to_device_distance(cr, &ux, &uy);
  cairo_pattern_set_filter(pt, hypot(ux, uy) > 3 * fabs(sw) && fabs(sw) < 64 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_GOOD);
  cairo_set_source(cr, pt);
  if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) cairo_paint_with_alpha(cr, alpha);
  cairo_pattern_destroy(pt);
  cairo_restore(cr);
}

static cairo_matrix_t unit_rect(const cairo_matrix_t *m, double x, double y, double w, double h) {
  cairo_matrix_t u, r;
  cairo_matrix_init(&u, w, 0, 0, h, x, y);
  cairo_matrix_multiply(&r, &u, m);
  return r;
}

static void pat_blt(Pl *p, double x, double y, double w, double h, guint32 rop) {
  cairo_matrix_t m = matrix(p);
  rop &= 0xFFFFFF;
  if (rop == 0xAA0029) return;
  cairo_t *cr = ready(p);
  GArray *a = rect_path(&m, x, y, x + w, y + h, FALSE);
  emit(cr, a);
  g_array_free(a, TRUE);
  if (rop == 0x000042) { set_col(cr, (Col){0, 1}); cairo_fill(cr); }
  else if (rop == 0xFF0062) { set_col(cr, (Col){0xFFFFFF, 1}); cairo_fill(cr); }
  else if (rop == 0x550009) {
    cairo_save(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_DIFFERENCE);
    set_col(cr, (Col){0xFFFFFF, 1});
    cairo_fill(cr);
    cairo_restore(cr);
  } else if (rop == 0x5A0049 || rop == 0xA000C9) {
    cairo_save(cr);
    cairo_set_operator(cr, rop == 0x5A0049 ? CAIRO_OPERATOR_DIFFERENCE : CAIRO_OPERATOR_MULTIPLY);
    fill_with(p, p->dc.brush, FALSE, FALSE);
    cairo_restore(cr);
  } else fill_with(p, p->dc.brush, FALSE, FALSE);
  cairo_new_path(cr);
}

static const char *charset_name(int cs) {
  static const struct { int cs; const char *name; } t[] = {{128, "CP932"}, {129, "CP949"}, {134, "CP936"}, {136, "CP950"}, {161, "CP1253"},
    {162, "CP1254"}, {163, "CP1258"}, {177, "CP1255"}, {178, "CP1256"}, {186, "CP1257"}, {204, "CP1251"}, {222, "CP874"}, {238, "CP1250"}};
  for (guint i = 0; i < G_N_ELEMENTS(t); i++) if (t[i].cs == cs) return t[i].name;
  return "CP1252";
}

static gboolean is_symbol(const Obj *f) {
  return f && f->face && (f->charset == 2 || !g_ascii_strcasecmp(f->face, "Symbol") || !g_ascii_strncasecmp(f->face, "Wingdings", 9));
}

static gunichar symbol_char(const Obj *f, gunichar c) {
  static const guint16 low[] = {0x2200, '#', 0x2203, '%', '&', 0x220B, '(', ')', 0x2217, '+', ',', 0x2212, '.', '/'};
  static const guint16 cap[] = {0x2245, 0x391, 0x392, 0x3A7, 0x394, 0x395, 0x3A6, 0x393, 0x397, 0x399, 0x3D1, 0x39A, 0x39B, 0x39C, 0x39D, 0x39F, 0x3A0, 0x398,
    0x3A1, 0x3A3, 0x3A4, 0x3A5, 0x3C2, 0x3A9, 0x39E, 0x3A8, 0x396, '[', 0x2234, ']', 0x22A5, '_', 0x203E, 0x3B1, 0x3B2, 0x3C7, 0x3B4, 0x3B5, 0x3C6, 0x3B3,
    0x3B7, 0x3B9, 0x3D5, 0x3BA, 0x3BB, 0x3BC, 0x3BD, 0x3BF, 0x3C0, 0x3B8, 0x3C1, 0x3C3, 0x3C4, 0x3C5, 0x3D6, 0x3C9, 0x3BE, 0x3C8, 0x3B6, '{', '|', '}', 0x223C};
  static const guint16 top[] = {0x20AC, 0x3D2, 0x2032, 0x2264, 0x2044, 0x221E, 0x192, 0x2663, 0x2666, 0x2665, 0x2660, 0x2194, 0x2190, 0x2191, 0x2192, 0x2193,
    0xB0, 0xB1, 0x2033, 0x2265, 0xD7, 0x221D, 0x2202, 0x2022, 0xF7, 0x2260, 0x2261, 0x2248, 0x2026, 0x23D0, 0x23AF, 0x21B5,
    0x2135, 0x2111, 0x211C, 0x2118, 0x2297, 0x2295, 0x2205, 0x2229, 0x222A, 0x2283, 0x2287, 0x2284, 0x2282, 0x2286, 0x2208, 0x2209,
    0x2220, 0x2207, 0xAE, 0xA9, 0x2122, 0x220F, 0x221A, 0x22C5, 0xAC, 0x2227, 0x2228, 0x21D4, 0x21D0, 0x21D1, 0x21D2, 0x21D3,
    0x25CA, 0x2329, 0xAE, 0xA9, 0x2122, 0x2211, 0x239B, 0x239C, 0x239D, 0x23A1, 0x23A2, 0x23A3, 0x23A7, 0x23A8, 0x23A9, 0x23AA,
    0xF8FF, 0x232A, 0x222B, 0x2320, 0x23AE, 0x2321, 0x239E, 0x239F, 0x23A0, 0x23A4, 0x23A5, 0x23A6, 0x23AB, 0x23AC, 0x23AD};
  if (c >= 0xF000 && c < 0xF100) c -= 0xF000;
  if (!g_ascii_strncasecmp(f->face, "Wingdings", 9)) {
    static const guint16 w[][2] = {{'l', 0x25CF}, {'n', 0x25A0}, {'q', 0x2751}, {'u', 0x25C6}, {'v', 0x2756}, {'w', 0x2B25}, {0xA7, 0x25AA}, {0xA8, 0x25FB},
      {0xD8, 0x27A2}, {0xE0, 0x2192}, {0xDF, 0x2190}, {0xE8, 0x2794}, {0xFB, 0x2717}, {0xFC, 0x2713}, {0xFD, 0x2612}, {0xFE, 0x2611}, {'o', 0x25A1}, {'J', 0x263A}};
    for (guint i = 0; i < G_N_ELEMENTS(w); i++) if (w[i][0] == c) return w[i][1];
    return c > 32 ? 0x2022 : c;
  }
  if (g_ascii_strcasecmp(f->face, "Symbol")) return c;
  if (c >= 0x22 && c <= 0x2F) return low[c - 0x22];
  if (c >= 0x40 && c <= 0x7E) return cap[c - 0x40];
  if (c >= 0xA0 && c < 0xA0 + G_N_ELEMENTS(top)) return top[c - 0xA0];
  return c;
}

static char *from16(In d, gsize n) {
  n = MIN(n, d.n / 2);
  gunichar2 *t = g_new(gunichar2, n + 1);
  gsize k = 0;
  for (gsize i = 0; i < n; i++) if ((t[k] = u16at(d, i * 2))) k++;
  GString *s = g_string_new(NULL);
  for (gsize i = 0; i < k; i++) {
    gunichar c = t[i];
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < k && t[i + 1] >= 0xDC00 && t[i + 1] < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (t[++i] - 0xDC00);
    else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
    g_string_append_unichar(s, c);
  }
  g_free(t);
  return g_string_free(s, FALSE);
}

static char *from8(const Obj *f, In d, gsize n) {
  n = MIN(n, d.n);
  if (is_symbol(f)) {
    GString *s = g_string_new(NULL);
    for (gsize i = 0; i < n; i++) if (d.p[i]) g_string_append_unichar(s, d.p[i]);
    return g_string_free(s, FALSE);
  }
  while (n && !d.p[n - 1]) n--;
  char *s = g_convert_with_fallback((const char *)d.p, n, "UTF-8", charset_name(f ? f->charset : 0), "\xEF\xBF\xBD", NULL, NULL, NULL);
  if (!s) s = g_convert((const char *)d.p, n, "UTF-8", "ISO-8859-1", NULL, NULL, NULL);
  return s ? s : g_strdup("");
}

static double draw_text(Pl *p, const Obj *f, const char *utf8, cairo_matrix_t m, int align, double want, const double *adv, Col col) {
  if (!*utf8 || !usable(&m) || late(p)) return 0;
  char *t = NULL;
  if (is_symbol(f)) {
    GString *s = g_string_new(NULL);
    for (const char *c = utf8; *c; c = g_utf8_next_char(c)) g_string_append_unichar(s, symbol_char(f, g_utf8_get_char(c)));
    t = g_string_free(s, FALSE);
  } else t = g_strdup(utf8);
  for (char *c = t; *c; c++) if ((guchar)*c < 32) *c = ' ';
  cairo_t *cr = ready(p);
  cairo_save(cr);
  cairo_transform(cr, &m);
  double h = f && f->height ? fabs(f->height) : 12, k = h / 100;
  PangoLayout *l = pango_cairo_create_layout(cr);
  cairo_font_options_t *fo = cairo_font_options_create();
  cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
  pango_cairo_context_set_font_options(pango_layout_get_context(l), fo);
  cairo_font_options_destroy(fo);
  PangoFontDescription *fd = pango_font_description_new();
  pango_font_description_set_family(fd, f && f->face && *f->face && !is_symbol(f) ? f->face : "Liberation Sans");
  pango_font_description_set_absolute_size(fd, 100 * PANGO_SCALE);
  if (f && f->weight) pango_font_description_set_weight(fd, CLAMP(f->weight, 100, 1000));
  if (f && f->italic) pango_font_description_set_style(fd, PANGO_STYLE_ITALIC);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_single_paragraph_mode(l, TRUE);
  if (f && (f->under || f->strike)) {
    PangoAttrList *al = pango_attr_list_new();
    if (f->under) pango_attr_list_insert(al, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE));
    if (f->strike) pango_attr_list_insert(al, pango_attr_strikethrough_new(TRUE));
    pango_layout_set_attributes(l, al);
    pango_attr_list_unref(al);
  }
  pango_layout_set_text(l, t, MIN((int)strlen(t), 1 << 20));
  PangoRectangle lr;
  pango_layout_get_extents(l, NULL, &lr);
  double lw = (double)lr.width / PANGO_SCALE, lh = (double)lr.height / PANGO_SCALE, base = (double)pango_layout_get_baseline(l) / PANGO_SCALE;
  if (f && !f->em && f->height > 0 && lh > 0) k = h / lh;
  double kx = k;
  gboolean apart = FALSE;
  if (want > 0 && lw > 0) {
    double q = want / (lw * k);
    if (q > .5 && q < 2) kx = k * q;
    glong n = g_utf8_strlen(t, -1);
    gboolean simple = adv && n > 1 && n < 10000 && !p->in_path;
    for (const char *c = t; *c && simple; c = g_utf8_next_char(c)) { gunichar u = g_utf8_get_char(c); if ((u >= 0x300 && u < 0x370) || (u >= 0x590 && u < 0x10A0) || u >= 0x10000) simple = FALSE; }
    double at = 0;
    const char *c = t;
    for (glong i = 0; i < n && simple && !apart; i++, c = g_utf8_next_char(c)) {
      PangoRectangle pr;
      pango_layout_index_to_pos(l, (int)(c - t), &pr);
      if (fabs((double)pr.x / PANGO_SCALE * kx - at) > .12 * h) apart = TRUE;
      at += adv[i];
    }
    if (apart) kx = k * CLAMP(q, .7, 1);
  }
  double w = apart ? want : lw * kx, x = (align & 6) == 2 ? -w : (align & 6) == 6 ? -w / 2 : 0;
  double y = (align & 24) == 24 ? -base * k : (align & 24) == 8 ? -lh * k : 0;
  cairo_translate(cr, x, y);
  if (p->dc.opaque) {
    cairo_new_path(cr);
    cairo_rectangle(cr, 0, 0, w, lh * k);
    set_col(cr, p->dc.bk);
    cairo_fill(cr);
  }
  cairo_scale(cr, kx, k);
  cairo_new_path(cr);
  cairo_move_to(cr, 0, 0);
  if (p->in_path) {
    pango_cairo_layout_path(cr, l);
    cairo_matrix_t user, inv;
    cairo_get_matrix(cr, &user);
    cairo_path_t *cp = cairo_copy_path(cr);
    cairo_restore(cr);
    cairo_get_matrix(cr, &inv);
    if (cairo_matrix_invert(&inv) == CAIRO_STATUS_SUCCESS) {
      cairo_matrix_multiply(&user, &user, &inv);
      for (int i = 0; i < cp->num_data; i += cp->data[i].header.length) {
        const cairo_path_data_t *q = &cp->data[i];
        #define Q(j) map(&user, q[j].point.x, q[j].point.y)
        if (q->header.type == CAIRO_PATH_MOVE_TO) MOVE(Q(1));
        else if (q->header.type == CAIRO_PATH_LINE_TO) LINE(Q(1));
        else if (q->header.type == CAIRO_PATH_CURVE_TO) seg(p, 'C', Q(1), Q(2), Q(3));
        else SHUT();
        #undef Q
      }
    }
    cairo_path_destroy(cp);
    cairo_new_path(cr);
  } else {
    set_col(cr, col);
    if (apart) {
      double at = 0;
      glong i = 0;
      for (const char *c = t; *c; c = g_utf8_next_char(c), i++) {
        if (*c != ' ') {
          pango_layout_set_text(l, c, (int)(g_utf8_next_char(c) - c));
          cairo_move_to(cr, at / kx, 0);
          pango_cairo_show_layout(cr, l);
        }
        at += adv[i];
      }
    } else pango_cairo_show_layout(cr, l);
    cairo_restore(cr);
    cairo_new_path(cr);
  }
  g_object_unref(l);
  g_free(t);
  return w;
}

static void text_out(Pl *p, double x, double y, char *utf8, double want, double *adv) {
  cairo_matrix_t m = matrix(p), t, r;
  Dc *d = &p->dc;
  if (d->align & 1) { x = d->cur.x; y = d->cur.y; }
  double sx = hypot(m.xx, m.yx), sy = hypot(m.xy, m.yy), turn = d->font ? -d->font->escape * G_PI / 1800 : 0;
  Pt o = map(&m, x, y);
  gboolean plain = d->world.xy == 0 && d->world.yx == 0;
  if (plain) cairo_matrix_init(&t, sx, 0, 0, sy, 0, 0);
  else {
    t = m; t.x0 = t.y0 = 0;
    if (m.xx * m.yy - m.xy * m.yx < 0) { t.xy = -t.xy; t.yy = -t.yy; }
  }
  if (turn) { cairo_matrix_init_rotate(&r, turn); cairo_matrix_multiply(&t, &t, &r); }
  t.x0 = o.x; t.y0 = o.y;
  double w = draw_text(p, d->font, utf8, t, d->align, want, adv, d->text);
  if (d->align & 1) { d->cur.x += w * cos(turn); d->cur.y += w * sin(turn) * (m.yy < 0 ? -1 : 1); }
  g_free(utf8);
}

static void put_obj(Pl *p, guint i, Obj *o) {
  if (i >= MAX_OBJECTS) { obj_unref(o); return; }
  g_hash_table_replace(p->objs, GUINT_TO_POINTER(i), o);
}
static void put_slot(Pl *p, Obj *o) {
  for (guint i = 0; i < 4096; i++) if (!g_hash_table_contains(p->objs, GUINT_TO_POINTER(i))) { put_obj(p, i, o); return; }
  obj_unref(o);
}
static void select_obj(Pl *p, Obj *o) {
  if (!o) return;
  if (o->kind == O_PEN) set_obj(&p->dc.pen, o);
  else if (o->kind == O_BRUSH) set_obj(&p->dc.brush, o);
  else if (o->kind == O_FONT) set_obj(&p->dc.font, o);
}

static Col gdi_col(guint32 v) { return (Col){v & 0xFFFFFF, 1}; }
static guint32 col_at(Pl *p, In r, gsize o) { guint32 v = u32at(r, o); return v >> 24 == 1 ? p->pal[v & 255] : v; }

static Obj *pen_new(guint style, double width, guint32 col) {
  Obj *o = obj_new(O_PEN);
  o->null = (style & 15) == 5;
  o->dash = (style & 15) <= 4 ? style & 15 : (style & 15) == 7 ? 7 : 0;
  o->cap = style >> 8 & 15;
  o->join = style >> 12 & 15;
  o->width = CLAMP(width, 0, 1e6);
  o->col = gdi_col(col);
  return o;
}
static Obj *brush_new(guint style, guint32 col, guint hatch) {
  Obj *o = obj_new(O_BRUSH);
  o->null = style == 1;
  o->hatch = style == 2 && hatch < 6 ? (int)hatch : -1;
  o->col = gdi_col(col);
  return o;
}
static Obj *pattern_new(Pl *p, cairo_surface_t *s, gboolean mono) {
  Obj *o = obj_new(O_BRUSH);
  if (!s) { o->col = gdi_col(0x808080); return o; }
  if (mono) {
    int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s);
    cairo_surface_t *a = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    const guint8 *in = cairo_image_surface_get_data(s);
    guint8 *out = cairo_image_surface_get_data(a);
    for (int y = 0; in && out && y < h; y++)
      for (int x = 0; x < w; x++) ((guint32 *)(out + (gsize)y * cairo_image_surface_get_stride(a)))[x] = (((const guint32 *)(in + (gsize)y * st))[x] & 0xFF00) < 0x8000 ? 0xFF000000u : 0;
    cairo_surface_mark_dirty(a);
    cairo_surface_destroy(s);
    s = a;
    o->mono = TRUE;
  }
  o->fill = cairo_pattern_create_for_surface(s);
  cairo_pattern_set_extend(o->fill, CAIRO_EXTEND_REPEAT);
  cairo_pattern_set_filter(o->fill, CAIRO_FILTER_NEAREST);
  cairo_surface_destroy(s);
  return o;
}
static Obj *font_new(double height, double escape, int weight, guint italic, guint under, guint strike, int charset, char *face) {
  Obj *o = obj_new(O_FONT);
  o->height = height;
  o->em = height <= 0;
  o->escape = escape;
  o->weight = weight;
  o->italic = italic; o->under = under; o->strike = strike;
  o->charset = charset;
  o->face = face;
  if (*face == '@') memmove(face, face + 1, strlen(face));
  return o;
}

static Obj *palette_new(In d) {
  Obj *o = obj_new(O_OTHER);
  o->pal = g_new0(guint32, 256);
  for (guint i = 0; i < MIN(u16at(d, 2), 256); i++) o->pal[i] = u32at(d, 4 + i * 4) & 0xFFFFFF;
  return o;
}

static void stock_init(Pl *p) {
  static const guint32 gray[] = {0xFFFFFF, 0xC0C0C0, 0x808080, 0x404040, 0};
  for (int i = 0; i < 5; i++) p->stock[i] = brush_new(0, gray[i], 0);
  p->stock[5] = brush_new(1, 0, 0);
  p->stock[6] = pen_new(0, 0, 0xFFFFFF);
  p->stock[7] = pen_new(0, 0, 0);
  p->stock[8] = pen_new(5, 0, 0);
  for (int i = 10; i <= 17; i++) if (i != 15) p->stock[i] = font_new(i == 13 || i == 10 || i == 11 ? 16 : 13, 0, i == 13 ? 700 : 400, 0, 0, 0, 0, g_strdup(i == 10 || i == 11 || i == 16 ? "Courier New" : "Arial"));
  p->stock[18] = brush_new(0, 0xFFFFFF, 0);
  p->stock[19] = pen_new(0, 0, 0);
}

static void save_dc(Pl *p) {
  if (p->stack->len > 4096) return;
  dc_hold(&p->dc);
  g_array_append_val(p->stack, p->dc);
}
static void restore_dc(Pl *p, int n) {
  int to = n < 0 ? (int)p->stack->len + n : n - 1;
  if (to < 0 || to >= (int)p->stack->len) return;
  while ((int)p->stack->len > to) {
    dc_drop(&p->dc);
    p->dc = g_array_index(p->stack, Dc, p->stack->len - 1);
    g_array_set_size(p->stack, p->stack->len - 1);
  }
}

static void pl_init(Pl *p, cairo_t *cr) {
  p->cr = cr;
  p->stack = g_array_new(FALSE, FALSE, sizeof(Dc));
  p->path = g_array_new(FALSE, FALSE, sizeof(Seg));
  p->objs = g_hash_table_new_full(NULL, NULL, NULL, (GDestroyNotify)obj_unref);
  p->until = g_get_monotonic_time() + MAX_TIME;
  stock_init(p);
  Dc *d = &p->dc;
  d->pen = obj_ref(p->stock[7]); d->brush = obj_ref(p->stock[0]); d->font = obj_ref(p->stock[13]);
  d->text = (Col){0, 1}; d->bk = (Col){0xFFFFFF, 1};
  d->opaque = TRUE;
  d->evenodd = TRUE;
  d->rop2 = 13;
  d->wex = d->wey = d->vex = d->vey = 1;
  d->map = 1;
  d->miter = 10;
  cairo_matrix_init_identity(&d->world);
  cairo_matrix_init_identity(&d->page);
}
static void pl_clear(Pl *p) {
  if (p->saved) cairo_restore(p->cr);
  clip_unref(p->applied);
  restore_dc(p, 1);
  dc_drop(&p->dc);
  g_array_free(p->stack, TRUE);
  g_array_free(p->path, TRUE);
  g_hash_table_destroy(p->objs);
  for (guint i = 0; i < G_N_ELEMENTS(p->stock); i++) obj_unref(p->stock[i]);
}

static GArray *region_path(In d) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Seg));
  cairo_matrix_t id;
  cairo_matrix_init_identity(&id);
  guint n = MIN(u32at(d, 8), (d.n > 32 ? d.n - 32 : 0) / 16);
  for (guint i = 0; i < n && i < 100000; i++) {
    gsize o = 32 + i * 16;
    GArray *r = rect_path(&id, s32at(d, o), s32at(d, o + 4), s32at(d, o + 8), s32at(d, o + 12), FALSE);
    g_array_append_vals(a, r->data, r->len);
    g_array_free(r, TRUE);
  }
  return a;
}

static void clip_mode(Pl *p, GArray *path, gboolean evenodd, int mode) {
  if (mode == 5) clip_reset(p);
  if (mode == 4) {
    Seg o[5] = {{'M', {{-2e7, -2e7}}}, {'L', {{2e7, -2e7}}}, {'L', {{2e7, 2e7}}}, {'L', {{-2e7, 2e7}}}, {'Z', {{0}}}};
    g_array_prepend_vals(path, o, 5);
    evenodd = TRUE;
  }
  if (mode == 2 || mode == 3) {
    if (!p->dc.clip) { if (mode == 2) { g_array_free(path, TRUE); return; } clip_mode(p, path, evenodd, 4); return; }
    if (!p->dc.clip->up) {
      g_array_prepend_vals(path, p->dc.clip->path->data, p->dc.clip->path->len);
      evenodd = mode == 3;
    }
    clip_reset(p);
  }
  clip_push(p, path, evenodd);
}

#include "emf-plus.h"

static void emf_text(Pl *p, In r, gboolean wide, gsize at) {
  double x = s32at(r, at), y = s32at(r, at + 4);
  guint n = u32at(r, at + 8), off = u32at(r, at + 12), opt = u32at(r, at + 16), dx = u32at(r, at + 36);
  cairo_matrix_t m = matrix(p);
  if (opt & 6 && !p->in_path) {
    GArray *a = rect_path(&m, s32at(r, at + 20), s32at(r, at + 24), s32at(r, at + 28), s32at(r, at + 32), FALSE);
    if (opt & 2) { emit(ready(p), a); set_col(p->cr, p->dc.bk); cairo_fill(p->cr); }
    if (opt & 4 && n) { save_dc(p); clip_push(p, a, FALSE); } else { opt &= ~4u; g_array_free(a, TRUE); }
  } else opt &= ~4u;
  if (n && off >= 8 && off < r.n && n <= r.n) {
    char *t;
    In s = sub(r, off, r.n);
    if (opt & 0x10) {
      GString *g = g_string_new(NULL);
      for (guint i = 0; i < n && i * 2 + 2 <= s.n; i++) { guint c = u16at(s, i * 2) + 29; g_string_append_unichar(g, c >= 32 && c < 127 ? c : ' '); }
      t = g_string_free(g, FALSE);
    } else t = wide ? from16(s, n) : from8(p->dc.font, s, n);
    double want = 0, *adv = NULL;
    if (dx >= 8 && dx < r.n && n <= (r.n - dx) / (opt & 0x2000 ? 8 : 4)) {
      adv = g_new(double, n + 1);
      for (guint i = 0; i < n; i++) want += adv[i] = s32at(r, dx + i * (opt & 0x2000 ? 8 : 4));
      if (g_utf8_strlen(t, -1) != n) { g_free(adv); adv = NULL; }
    }
    gboolean opaque = p->dc.opaque;
    if (opt & 2) p->dc.opaque = FALSE;
    text_out(p, x, y, t, want, adv);
    g_free(adv);
    p->dc.opaque = opaque;
  }
  if (opt & 4) restore_dc(p, -1);
}

static void emf_blt(Pl *p, In r, guint type) {
  double x = s32at(r, 24), y = s32at(r, 28), w = s32at(r, 32), h = s32at(r, 36), sx, sy, sw = w, sh = h, alpha = 1;
  guint32 rop = u32at(r, 40);
  cairo_matrix_t m = matrix(p), xs;
  guint bmi, nbmi, bits, nbits;
  gboolean al = FALSE;
  if (type == 81) {
    sx = s32at(r, 32); sy = s32at(r, 36); sw = s32at(r, 40); sh = s32at(r, 44);
    bmi = u32at(r, 48); nbmi = u32at(r, 52); bits = u32at(r, 56); nbits = u32at(r, 60);
    rop = u32at(r, 68); w = s32at(r, 72); h = s32at(r, 76);
    cairo_surface_t *s = nbmi ? dib(sub(r, bmi, nbmi), sub(r, bits, nbits), FALSE, u32at(r, 64) == 1) : NULL;
    if (!s) { if (!nbmi) pat_blt(p, x, y, w, h, rop); return; }
    if (s32at(sub(r, bmi, nbmi), 8) > 0) sy = cairo_image_surface_get_height(s) - sy - sh;
    cairo_matrix_t u = unit_rect(&m, x, y, w, h);
    blit(p, s, &u, sx, sy, sw, sh, rop, 1);
    cairo_surface_destroy(s);
    return;
  }
  if (type == 80) {
    sx = s32at(r, 32); sy = s32at(r, 36); w = sw = s32at(r, 40); h = sh = s32at(r, 44);
    bmi = u32at(r, 48); nbmi = u32at(r, 52); bits = u32at(r, 56); nbits = u32at(r, 60);
    cairo_surface_t *s = nbmi ? dib(sub(r, bmi, nbmi), sub(r, bits, nbits), FALSE, u32at(r, 64) == 1) : NULL;
    if (!s) return;
    if (s32at(sub(r, bmi, nbmi), 8) > 0) sy = cairo_image_surface_get_height(s) - sy - sh;
    Pt o = map(&m, x, y);
    cairo_matrix_t u;
    cairo_matrix_init(&u, w, 0, 0, h, o.x, o.y);
    blit(p, s, &u, sx, sy, sw, sh, 0xCC0020, 1);
    cairo_surface_destroy(s);
    return;
  }
  cairo_matrix_t u = unit_rect(&m, x, y, w, h);
  gsize at;
  if (type == 79) {
    Pt a = {s32at(r, 24), s32at(r, 28)}, b = {s32at(r, 32), s32at(r, 36)}, c = {s32at(r, 40), s32at(r, 44)};
    a = map(&m, a.x, a.y); b = map(&m, b.x, b.y); c = map(&m, c.x, c.y);
    cairo_matrix_init(&u, b.x - a.x, b.y - a.y, c.x - a.x, c.y - a.y, a.x, a.y);
    sx = s32at(r, 48); sy = s32at(r, 52); sw = s32at(r, 56); sh = s32at(r, 60);
    at = 64; rop = 0xCC0020;
  } else { sx = s32at(r, 44); sy = s32at(r, 48); at = 52; }
  cairo_matrix_init(&xs, f32at(r, at), f32at(r, at + 4), f32at(r, at + 8), f32at(r, at + 12), f32at(r, at + 16), f32at(r, at + 20));
  bmi = u32at(r, at + 32); nbmi = u32at(r, at + 36); bits = u32at(r, at + 40); nbits = u32at(r, at + 44);
  if (type == 77 || type == 114 || type == 116) { sw = s32at(r, 100); sh = s32at(r, 104); }
  if (type == 114) { alpha = (rop >> 16 & 255) / 255.0; al = rop >> 24 & 1; rop = 0xCC0020; }
  if (!nbmi) { if (type != 114 && type != 116 && type != 79) pat_blt(p, x, y, w, h, rop); return; }
  if (type == 78) rop = rop >> 24 == 0xAA ? 0xCC0020 : rop;
  cairo_surface_t *s = dib(sub(r, bmi, nbmi), sub(r, bits, nbits), al || type == 116, u32at(r, at + 28) == 1);
  if (!s) return;
  if (type == 116) {
    guint32 key = rop;
    key = (key & 255) << 16 | (key & 0xFF00) | (key >> 16 & 255);
    rop = 0xCC0020;
    guint8 *d = cairo_image_surface_get_data(s);
    int iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s), st = cairo_image_surface_get_stride(s);
    for (int j = 0; d && j < ih; j++) {
      guint32 *q = (guint32 *)(d + (gsize)j * st);
      for (int i = 0; i < iw; i++) q[i] = (q[i] & 0xFFFFFF) == key ? 0 : q[i] | 0xFF000000u;
    }
    cairo_surface_mark_dirty(s);
  }
  if (usable(&xs) && type != 79) { cairo_matrix_transform_point(&xs, &sx, &sy); cairo_matrix_transform_distance(&xs, &sw, &sh); }
  blit(p, s, &u, sx, sy, sw, sh, rop, alpha);
  cairo_surface_destroy(s);
}

static void gradient(Pl *p, In r) {
  guint nv = u32at(r, 24), nt = u32at(r, 28), mode = u32at(r, 32);
  gsize v0 = 36, t0 = v0 + (gsize)nv * 16;
  cairo_matrix_t m = matrix(p);
  if (nv > r.n / 16 || nt > r.n / 8) return;
  cairo_t *cr = ready(p);
  for (guint i = 0; i < nt && !late(p); i++) {
    guint ix[3], k = mode == 2 ? 3 : 2;
    Pt q[3] = {{0}};
    double c[3][3];
    gboolean ok = t0 + (i + 1) * k * 4 <= r.n;
    for (guint j = 0; j < k && ok; j++) {
      ix[j] = u32at(r, t0 + (i * k + j) * 4);
      if (ix[j] >= nv) { ok = FALSE; break; }
      gsize o = v0 + ix[j] * 16;
      q[j] = (Pt){s32at(r, o), s32at(r, o + 4)};
      for (int z = 0; z < 3; z++) c[j][z] = u16at(r, o + 8 + z * 2) / 65280.0;
    }
    if (!ok) continue;
    if (mode == 2) {
      cairo_pattern_t *pt = cairo_pattern_create_mesh();
      cairo_mesh_pattern_begin_patch(pt);
      for (int j = 0; j < 3; j++) { Pt a = map(&m, q[j].x, q[j].y); if (j) cairo_mesh_pattern_line_to(pt, a.x, a.y); else cairo_mesh_pattern_move_to(pt, a.x, a.y); }
      for (int j = 0; j < 3; j++) cairo_mesh_pattern_set_corner_color_rgb(pt, j, c[j][0], c[j][1], c[j][2]);
      cairo_mesh_pattern_end_patch(pt);
      cairo_set_source(cr, pt);
      cairo_paint(cr);
      cairo_pattern_destroy(pt);
    } else {
      Pt a = map(&m, q[0].x, q[0].y), b = map(&m, q[1].x, q[1].y);
      cairo_pattern_t *pt = cairo_pattern_create_linear(a.x, a.y, mode ? a.x : b.x, mode ? b.y : a.y);
      for (int j = 0; j < 2; j++) cairo_pattern_add_color_stop_rgb(pt, j, c[j][0], c[j][1], c[j][2]);
      cairo_set_source(cr, pt);
      cairo_rectangle(cr, MIN(a.x, b.x), MIN(a.y, b.y), fabs(b.x - a.x), fabs(b.y - a.y));
      cairo_fill(cr);
      cairo_pattern_destroy(pt);
    }
  }
}

static void path_done(Pl *p, gboolean fill, gboolean stroke) {
  p->in_path = FALSE;
  if (fill) {  }
  figure(p, fill, stroke);
}

static void poly_poly(Pl *p, In r, gboolean small, gboolean close) {
  guint n = u32at(r, 24), total = u32at(r, 28);
  gsize at = 32 + (gsize)n * 4, sz = small ? 4 : 8;
  if (n > r.n / 4 || total > r.n / sz) return;
  cairo_matrix_t m = matrix(p);
  for (guint i = 0; i < n; i++) {
    guint k = u32at(r, 32 + i * 4);
    if (k > total || at > r.n) break;
    line_pts(p, &m, sub(r, at, k * sz), small ? pt16 : pt32, k, FALSE);
    if (close) SHUT();
    at += k * sz;
  }
  figure(p, close, TRUE);
}

static void poly_draw(Pl *p, In r, gboolean small) {
  guint n = u32at(r, 24);
  gsize sz = small ? 4 : 8;
  if (n > r.n / sz) return;
  cairo_matrix_t m = matrix(p);
  In pts = sub(r, 28, n * sz), ty = sub(r, 28 + n * sz, n);
  GetPt get = small ? pt16 : pt32;
  for (guint i = 0; i < n; i++) {
    Pt a = get(pts, i);
    guint t = u8at(ty, i);
    if ((t & 6) == 6) MOVE(map(&m, a.x, a.y));
    else if ((t & 6) == 2) { if (!i) start_here(p, &m); LINE(map(&m, a.x, a.y)); }
    else if ((t & 6) == 4 && i + 2 < n) {
      if (!i) start_here(p, &m);
      Pt b = get(pts, i + 1), c = get(pts, i + 2);
      seg(p, 'C', map(&m, a.x, a.y), map(&m, b.x, b.y), map(&m, c.x, c.y));
      t = u8at(ty, i += 2);
      a = c;
    }
    if (t & 1) SHUT();
    p->dc.cur = a;
  }
  figure(p, FALSE, TRUE);
}

static void emf_record(Pl *p, guint type, In r) {
  Dc *d = &p->dc;
  cairo_matrix_t m;
  switch (type) {
  case 2: case 85: m = matrix(p); bezier_pts(p, &m, sub(r, 28, r.n), type == 2 ? pt32 : pt16, u32at(r, 24), FALSE); figure(p, FALSE, TRUE); break;
  case 3: case 86: m = matrix(p); line_pts(p, &m, sub(r, 28, r.n), type == 3 ? pt32 : pt16, u32at(r, 24), FALSE); SHUT(); figure(p, TRUE, TRUE); break;
  case 4: case 87: m = matrix(p); line_pts(p, &m, sub(r, 28, r.n), type == 4 ? pt32 : pt16, u32at(r, 24), FALSE); figure(p, FALSE, TRUE); break;
  case 5: case 88: m = matrix(p); start_here(p, &m); bezier_pts(p, &m, sub(r, 28, r.n), type == 5 ? pt32 : pt16, u32at(r, 24), TRUE); figure(p, FALSE, TRUE); break;
  case 6: case 89: m = matrix(p); start_here(p, &m); line_pts(p, &m, sub(r, 28, r.n), type == 6 ? pt32 : pt16, u32at(r, 24), TRUE); figure(p, FALSE, TRUE); break;
  case 7: case 90: poly_poly(p, r, type == 90, FALSE); break;
  case 8: case 91: poly_poly(p, r, type == 91, TRUE); break;
  case 9: d->wex = s32at(r, 8); d->wey = s32at(r, 12); break;
  case 10: d->wox = s32at(r, 8); d->woy = s32at(r, 12); break;
  case 11: d->vex = s32at(r, 8); d->vey = s32at(r, 12); break;
  case 12: d->vox = s32at(r, 8); d->voy = s32at(r, 12); break;
  case 13: d->brush_org = (Pt){s32at(r, 8), s32at(r, 12)}; break;
  case 15: {
    m = matrix(p);
    Pt a = map(&m, s32at(r, 8), s32at(r, 12));
    cairo_t *cr = ready(p);
    cairo_new_path(cr);
    cairo_rectangle(cr, a.x, a.y, 1, 1);
    set_col(cr, gdi_col(col_at(p, r, 16)));
    cairo_fill(cr);
    break;
  }
  case 17: d->map = u32at(r, 8); break;
  case 18: d->opaque = u32at(r, 8) == 2; break;
  case 19: d->evenodd = u32at(r, 8) != 2; break;
  case 20: d->rop2 = u32at(r, 8); break;
  case 22: d->align = u32at(r, 8); break;
  case 24: d->text = gdi_col(col_at(p, r, 8)); break;
  case 25: d->bk = gdi_col(col_at(p, r, 8)); break;
  case 27: d->cur = (Pt){s32at(r, 8), s32at(r, 12)}; if (p->in_path) { m = matrix(p); MOVE(map(&m, d->cur.x, d->cur.y)); } break;
  case 29: case 30:
    m = matrix(p);
    clip_mode(p, rect_path(&m, s32at(r, 8), s32at(r, 12), s32at(r, 16), s32at(r, 20), FALSE), FALSE, type == 29 ? 4 : 1);
    break;
  case 31: case 32: {
    double xn = s32at(r, 8), xd = s32at(r, 12), yn = s32at(r, 16), yd = s32at(r, 20);
    if (!xd || !yd) break;
    if (type == 31) { d->vex *= xn / xd; d->vey *= yn / yd; } else { d->wex *= xn / xd; d->wey *= yn / yd; }
    break;
  }
  case 33: save_dc(p); break;
  case 34: restore_dc(p, s32at(r, 8)); break;
  case 35: case 36: {
    cairo_matrix_t w;
    cairo_matrix_init(&w, f32at(r, 8), f32at(r, 12), f32at(r, 16), f32at(r, 20), f32at(r, 24), f32at(r, 28));
    guint mode = type == 35 ? 4 : u32at(r, 32);
    if (mode == 1) cairo_matrix_init_identity(&d->world);
    else if (mode == 2) cairo_matrix_multiply(&d->world, &w, &d->world);
    else if (mode == 3) cairo_matrix_multiply(&d->world, &d->world, &w);
    else if (mode == 4) d->world = w;
    if (!usable(&d->world)) cairo_matrix_init_identity(&d->world);
    break;
  }
  case 37: {
    guint i = u32at(r, 8);
    select_obj(p, i & 0x80000000u ? ((i &= 0x7FFFFFFF) < G_N_ELEMENTS(p->stock) ? p->stock[i] : NULL) : g_hash_table_lookup(p->objs, GUINT_TO_POINTER(i)));
    break;
  }
  case 38: put_obj(p, u32at(r, 8), pen_new(u32at(r, 12), s32at(r, 16), col_at(p, r, 24))); break;
  case 39: put_obj(p, u32at(r, 8), brush_new(u32at(r, 12), col_at(p, r, 16), u32at(r, 20))); break;
  case 40: g_hash_table_remove(p->objs, GUINT_TO_POINTER(u32at(r, 8))); break;
  case 41: {
    m = matrix(p);
    double x = s32at(r, 8), y = s32at(r, 12), rad = u32at(r, 16), a = -f32at(r, 20) * G_PI / 180, s = -CLAMP(f32at(r, 24), -360, 360) * G_PI / 180;
    start_here(p, &m);
    arc_path(p, &m, x - rad, y - rad, x + rad, y + rad, a, s, 1);
    d->cur = (Pt){x + rad * cos(a + s), y + rad * sin(a + s)};
    figure(p, FALSE, TRUE);
    break;
  }
  case 42: ellipse(p, s32at(r, 8), s32at(r, 12), s32at(r, 16), s32at(r, 20)); break;
  case 43: rectangle(p, s32at(r, 8), s32at(r, 12), s32at(r, 16), s32at(r, 20)); break;
  case 44: round_rect(p, s32at(r, 8), s32at(r, 12), s32at(r, 16), s32at(r, 20), s32at(r, 24), s32at(r, 28)); break;
  case 45: case 46: case 47: case 55:
    arc_rec(p, type == 45 ? ARC : type == 46 ? CHORD : type == 47 ? PIE : ARCTO, s32at(r, 8), s32at(r, 12), s32at(r, 16), s32at(r, 20),
            pt32(sub(r, 24, 8), 0), pt32(sub(r, 32, 8), 0));
    break;
  case 54:
    m = matrix(p);
    start_here(p, &m);
    d->cur = (Pt){s32at(r, 8), s32at(r, 12)};
    LINE(map(&m, d->cur.x, d->cur.y));
    figure(p, FALSE, TRUE);
    break;
  case 56: case 92: poly_draw(p, r, type == 92); break;
  case 48: {
    Obj *o = g_hash_table_lookup(p->objs, GUINT_TO_POINTER(u32at(r, 8)));
    if (o && o->pal) memcpy(p->pal, o->pal, sizeof p->pal);
    break;
  }
  case 49: put_obj(p, u32at(r, 8), palette_new(sub(r, 12, r.n))); break;
  case 57: d->cw = u32at(r, 8) == 2; break;
  case 58: d->miter = MAX(1, (double)u32at(r, 8)); break;
  case 59: g_array_set_size(p->path, 0); p->in_path = TRUE; break;
  case 60: p->in_path = FALSE; break;
  case 61: if (p->in_path) SHUT(); break;
  case 62: path_done(p, TRUE, FALSE); break;
  case 63: path_done(p, TRUE, TRUE); break;
  case 64: path_done(p, FALSE, TRUE); break;
  case 67: {
    GArray *a = g_array_new(FALSE, FALSE, sizeof(Seg));
    g_array_append_vals(a, p->path->data, p->path->len);
    g_array_set_size(p->path, 0);
    p->in_path = FALSE;
    clip_mode(p, a, d->evenodd, u32at(r, 8));
    break;
  }
  case 68: p->in_path = FALSE; g_array_set_size(p->path, 0); break;
  case 71: case 72: case 74: {
    gsize at = type == 71 ? 32 : type == 72 ? 40 : 28;
    GArray *a = region_path(sub(r, at, r.n));
    Obj *b = type == 74 ? d->brush : g_hash_table_lookup(p->objs, GUINT_TO_POINTER(u32at(r, 28)));
    ready(p);
    emit(p->cr, a);
    if (type == 72) { if (b && !b->null) { set_col(p->cr, b->col); cairo_set_line_width(p->cr, MAX(1, s32at(r, 32))); cairo_stroke(p->cr); } }
    else fill_with(p, b, FALSE, FALSE);
    cairo_new_path(p->cr);
    g_array_free(a, TRUE);
    break;
  }
  case 75: {
    guint n = u32at(r, 8), mode = u32at(r, 12);
    if (!n) { clip_reset(p); break; }
    clip_mode(p, region_path(sub(r, 16, n)), FALSE, mode);
    break;
  }
  case 76: case 77: case 78: case 79: case 80: case 81: case 114: case 116: emf_blt(p, r, type); break;
  case 82: {
    In f = sub(r, 12, r.n);
    put_obj(p, u32at(r, 8), font_new(s32at(f, 0), s32at(f, 8), s32at(f, 16), u8at(f, 20), u8at(f, 21), u8at(f, 22), u8at(f, 23), from16(sub(f, 28, 64), 32)));
    break;
  }
  case 83: case 84: emf_text(p, r, type == 84, 36); break;
  case 96: case 97: {
    guint n = u32at(r, 36);
    for (guint i = 0; i < n && 40 + (gsize)i * 40 + 40 <= r.n; i++) emf_text(p, r, type == 97, 40 + (gsize)i * 40);
    break;
  }
  case 108: {
    guint n = u32at(r, 16), opt = u32at(r, 20);
    In s = sub(r, opt & 0x100 ? 36 : 52, r.n);
    if (n <= s.n) text_out(p, s32at(r, 8), s32at(r, 12), opt & 0x200 ? from8(d->font, s, n) : from16(s, n), 0, NULL);
    break;
  }
  case 93: case 94: {
    guint bmi = u32at(r, 16), nbmi = u32at(r, 20), bits = u32at(r, 24), nbits = u32at(r, 28);
    Obj *o = pattern_new(p, dib(sub(r, bmi, nbmi), sub(r, bits, nbits), FALSE, FALSE), type == 93);
    if (o->fill) {
      cairo_matrix_t k;
      cairo_matrix_init_translate(&k, -d->brush_org.x, -d->brush_org.y);
      cairo_pattern_set_matrix(o->fill, &k);
    }
    put_obj(p, u32at(r, 8), o);
    break;
  }
  case 95: {
    guint style = u32at(r, 28), bs = u32at(r, 36), n = MIN(u32at(r, 48), 16);
    Obj *o = pen_new(style, u32at(r, 32), col_at(p, r, 40));
    o->cosmetic = (style & 0xF0000) == 0;
    if (bs == 1) o->null = TRUE;
    for (guint i = 0; i < n && o->dash == 7; i++) o->pat[o->npat++] = u32at(r, 52 + i * 4);
    put_obj(p, u32at(r, 8), o);
    break;
  }
  case 118: gradient(p, r); break;
  default: break;
  }
}

static gboolean draws(guint t) {
  return (t >= 2 && t <= 8) || t == 15 || (t >= 41 && t <= 47) || (t >= 54 && t <= 56) || (t >= 62 && t <= 64) || (t >= 71 && t <= 74) ||
    (t >= 76 && t <= 81) || (t >= 83 && t <= 92) || t == 96 || t == 97 || t == 108 || t == 114 || t == 116 || t == 118;
}

static void play_emf(Pl *p, In d) {
  gsize at = 0;
  p->px = u32at(d, 80) ? (double)u32at(d, 72) / u32at(d, 80) : 3.78;
  if (!(p->px > .1 && p->px < 1000)) p->px = 3.78;
  gboolean plus = plus_any(d);
  for (guint n = 0; at + 8 <= d.n && n < 20000000; n++) {
    guint type = u32at(d, at), size = u32at(d, at + 4);
    if (size < 8 || size > d.n - at || type == 14) break;
    In r = {d.p + at, size};
    at += size;
    if (late(p)) break;
    if (type == 70) {
      if (u32at(r, 12) == 0x2B464D45 && plus) plus_comment(p, sub(r, 16, u32at(r, 8) >= 4 ? u32at(r, 8) - 4 : 0));
      continue;
    }
    if (plus && !plus_gdi(p) && draws(type) && !(p->in_path && type != 62 && type != 63 && type != 64)) {
      if (type >= 62 && type <= 64) { p->in_path = FALSE; g_array_set_size(p->path, 0); }
      continue;
    }
    if (type != 1) emf_record(p, type, r);
    if (cairo_status(p->cr)) break;
  }
  plus_free(p);
}

static void wmf_blt(Pl *p, In r, guint func) {
  guint32 rop = func == 0xF43 || func == 0xB41 || func == 0x940 || func == 0x922 || func == 0xB23 ? u32at(r, 6) : 0xCC0020;
  cairo_matrix_t m = matrix(p), u;
  double sh, sw, sy, sx, h, w, y, x;
  gsize bi;
  if (func == 0xF43) { sh = s16at(r, 12); sw = s16at(r, 14); sy = s16at(r, 16); sx = s16at(r, 18); h = s16at(r, 20); w = s16at(r, 22); y = s16at(r, 24); x = s16at(r, 26); bi = 28; }
  else if (func == 0xB41) { sh = s16at(r, 10); sw = s16at(r, 12); sy = s16at(r, 14); sx = s16at(r, 16); h = s16at(r, 18); w = s16at(r, 20); y = s16at(r, 22); x = s16at(r, 24); bi = 26; }
  else if (func == 0x940) { sy = s16at(r, 10); sx = s16at(r, 12); h = sh = s16at(r, 14); w = sw = s16at(r, 16); y = s16at(r, 18); x = s16at(r, 20); bi = 22; }
  else if (func == 0x922) { sy = s16at(r, 10); sx = s16at(r, 12); h = sh = s16at(r, 14); w = sw = s16at(r, 16); y = s16at(r, 18); x = s16at(r, 20); bi = 22; }
  else { sh = s16at(r, 10); sw = s16at(r, 12); sy = s16at(r, 14); sx = s16at(r, 16); h = s16at(r, 18); w = s16at(r, 20); y = s16at(r, 22); x = s16at(r, 24); bi = 26; }
  if ((func == 0x922 || func == 0xB23) && r.n > bi + 10) {
    cairo_surface_t *s = bitmap16(sub(r, bi, r.n));
    u = unit_rect(&m, x, y, w, h);
    if (s) { blit(p, s, &u, sx, sy, sw, sh, rop, 1); cairo_surface_destroy(s); }
    return;
  }
  if (r.n <= bi + 12) {
    if (func == 0xB41) { h = s16at(r, 20); w = s16at(r, 22); y = s16at(r, 24); x = s16at(r, 26); }
    else if (func == 0x940) { h = s16at(r, 16); w = s16at(r, 18); y = s16at(r, 20); x = s16at(r, 22); }
    pat_blt(p, x, y, w, h, rop);
    return;
  }
  In b = sub(r, bi, r.n);
  guint hs = u32at(b, 0), bpp = hs == 12 ? u16at(b, 10) : u16at(b, 14), used = hs == 12 ? 0 : u32at(b, 32);
  gsize pal = bpp <= 8 ? (gsize)(used && used < 1u << bpp ? used : 1u << bpp) * (hs == 12 ? 3 : 4) : (gsize)MIN(used, 256) * 4;
  if (func == 0xF43 && u16at(r, 10) == 1) pal = bpp <= 8 ? (gsize)2 << bpp : 0;
  if (hs == 40 && u32at(b, 16) == 3) pal += 12;
  cairo_surface_t *s = hs < b.n ? dib(b, sub(b, hs + pal, b.n), FALSE, FALSE) : NULL;
  if (!s) return;
  if (s32at(b, 8) > 0 && func == 0xF43) sy = cairo_image_surface_get_height(s) - sy - sh;
  u = unit_rect(&m, x, y, w, h);
  blit(p, s, &u, sx, sy, sw, sh, rop, 1);
  cairo_surface_destroy(s);
}

static void wmf_record(Pl *p, guint func, In r) {
  Dc *d = &p->dc;
  cairo_matrix_t m;
  #define W(i) s16at(r, 6 + (i) * 2)
  switch (func) {
  case 0x20B: d->woy = W(0); d->wox = W(1); break;
  case 0x20C: d->wey = W(0); d->wex = W(1); break;
  case 0x20F: d->woy += W(0); d->wox += W(1); break;
  case 0x410: if (W(0) && W(2)) { d->wey = d->wey * W(1) / W(0); d->wex = d->wex * W(3) / W(2); } break;
  case 0x102: d->opaque = W(0) == 2; break;
  case 0x106: d->evenodd = W(0) != 2; break;
  case 0x104: d->rop2 = W(0); break;
  case 0x12E: d->align = W(0); break;
  case 0x201: d->bk = gdi_col(col_at(p, r, 6)); break;
  case 0x209: d->text = gdi_col(col_at(p, r, 6)); break;
  case 0x01E: save_dc(p); break;
  case 0x127: restore_dc(p, W(0)); break;
  case 0x12D: select_obj(p, g_hash_table_lookup(p->objs, GUINT_TO_POINTER(u16at(r, 6)))); break;
  case 0x1F0: g_hash_table_remove(p->objs, GUINT_TO_POINTER(u16at(r, 6))); break;
  case 0x2FA: put_slot(p, pen_new(u16at(r, 6), s16at(r, 8), col_at(p, r, 12))); break;
  case 0x2FC: put_slot(p, brush_new(u16at(r, 6), col_at(p, r, 8), u16at(r, 12))); break;
  case 0x2FB: {
    In f = sub(r, 24, 32);
    int cs = u8at(r, 19);
    gsize n = strnlen((const char *)f.p, f.n);
    Obj tmp = {.charset = cs == 2 ? 0 : cs};
    put_slot(p, font_new(s16at(r, 6), s16at(r, 10), s16at(r, 14), u8at(r, 16), u8at(r, 17), u8at(r, 18), cs, from8(&tmp, f, n)));
    break;
  }
  case 0x142: {
    In b = sub(r, 10, r.n);
    guint hs = u32at(b, 0), bpp = u16at(b, 14), used = u32at(b, 32);
    gsize pal = bpp <= 8 ? (gsize)(used && used < 1u << bpp ? used : 1u << bpp) * 4 : 0;
    put_slot(p, pattern_new(p, hs == 40 ? dib(b, sub(b, hs + pal, b.n), FALSE, FALSE) : NULL, u16at(r, 6) == 3 && bpp == 1));
    break;
  }
  case 0x0F7: put_slot(p, palette_new(sub(r, 6, r.n))); break;
  case 0x234: {
    Obj *o = g_hash_table_lookup(p->objs, GUINT_TO_POINTER(u16at(r, 6)));
    if (o && o->pal) memcpy(p->pal, o->pal, sizeof p->pal);
    break;
  }
  case 0x1F9: case 0x6FF: case 0x6FE: case 0x2FD: put_slot(p, obj_new(func == 0x1F9 ? O_BRUSH : O_OTHER)); break;
  case 0x214: d->cur = (Pt){W(1), W(0)}; break;
  case 0x213:
    m = matrix(p);
    MOVE(map(&m, d->cur.x, d->cur.y));
    d->cur = (Pt){W(1), W(0)};
    LINE(map(&m, d->cur.x, d->cur.y));
    figure(p, FALSE, TRUE);
    break;
  case 0x41B: rectangle(p, W(3), W(2), W(1), W(0)); break;
  case 0x418: ellipse(p, W(3), W(2), W(1), W(0)); break;
  case 0x61C: round_rect(p, W(5), W(4), W(3), W(2), W(1), W(0)); break;
  case 0x817: case 0x830: case 0x81A:
    arc_rec(p, func == 0x817 ? ARC : func == 0x830 ? CHORD : PIE, W(7), W(6), W(5), W(4), (Pt){W(3), W(2)}, (Pt){W(1), W(0)});
    break;
  case 0x324: case 0x325:
    m = matrix(p);
    line_pts(p, &m, sub(r, 8, r.n), pt16, u16at(r, 6), FALSE);
    if (func == 0x324) SHUT();
    figure(p, func == 0x324, TRUE);
    break;
  case 0x538: {
    guint n = u16at(r, 6);
    gsize at = 8 + (gsize)n * 2;
    m = matrix(p);
    for (guint i = 0; i < n && at < r.n; i++) {
      guint k = u16at(r, 8 + i * 2);
      line_pts(p, &m, sub(r, at, k * 4), pt16, k, FALSE);
      SHUT();
      at += k * 4;
    }
    figure(p, TRUE, TRUE);
    break;
  }
  case 0x521: { guint n = u16at(r, 6); gsize e = 8 + ((n + 1) & ~1u); text_out(p, s16at(r, e + 2), s16at(r, e), from8(d->font, sub(r, 8, n), n), 0, NULL); break; }
  case 0xA32: {
    double y = W(0), x = W(1);
    guint n = u16at(r, 10), opt = u16at(r, 12);
    gsize at = opt & 6 ? 22 : 14, dx = at + ((n + 1) & ~1u);
    m = matrix(p);
    if (opt & 6) {
      GArray *a = rect_path(&m, s16at(r, 14), s16at(r, 16), s16at(r, 18), s16at(r, 20), FALSE);
      if (opt & 2) { emit(ready(p), a); set_col(p->cr, d->bk); cairo_fill(p->cr); }
      g_array_free(a, TRUE);
    }
    if (!n) break;
    double want = 0, *adv = NULL;
    guint step = opt & 0x2000 ? 4 : 2;
    char *t = from8(d->font, sub(r, at, n), n);
    if (dx + n * step <= r.n) {
      adv = g_new(double, n);
      for (guint i = 0; i < n; i++) want += adv[i] = s16at(r, dx + i * step);
      if (g_utf8_strlen(t, -1) != n) { g_free(adv); adv = NULL; }
    }
    text_out(p, x, y, t, want, adv);
    g_free(adv);
    break;
  }
  case 0x416: case 0x415:
    m = matrix(p);
    clip_mode(p, rect_path(&m, W(3), W(2), W(1), W(0), FALSE), FALSE, func == 0x416 ? 1 : 4);
    break;
  case 0x12C: if (!u16at(r, 6) || g_hash_table_lookup(p->objs, GUINT_TO_POINTER(u16at(r, 6)))) clip_reset(p); break;
  case 0x41F: {
    m = matrix(p);
    Pt a = map(&m, W(3), W(2));
    cairo_t *cr = ready(p);
    cairo_new_path(cr);
    double s = MAX(hairline(p), 1);
    cairo_rectangle(cr, a.x, a.y, s, s);
    set_col(cr, gdi_col(col_at(p, r, 6)));
    cairo_fill(cr);
    break;
  }
  case 0x61D: pat_blt(p, W(5), W(4), W(3), W(2), u32at(r, 6)); break;
  case 0xF43: case 0xB41: case 0x940: case 0x922: case 0xB23: wmf_blt(p, r, func); break;
  default: break;
  }
  #undef W
}

typedef struct { double x, y, w, h, pt_w, pt_h; gsize start; } Box;

static gboolean wmf_box(In d, Box *b) {
  memset(b, 0, sizeof *b);
  gsize at = 0;
  double inch = 0;
  if (u32at(d, 0) == 0x9AC6CDD7) {
    b->x = s16at(d, 6); b->y = s16at(d, 8); b->w = s16at(d, 10) - b->x; b->h = s16at(d, 12) - b->y;
    inch = u16at(d, 14);
    at = u16at(d, 24) != 9 && u16at(d, 26) == 9 ? 24 : 22;
  }
  if (u16at(d, at + 2) != 9) return FALSE;
  at += 18;
  b->start = at;
  gboolean org = FALSE, ext = FALSE;
  double wx = 0, wy = 0, ww = 0, wh = 0;
  for (gsize o = at; o + 6 <= d.n && !(org && ext);) {
    gsize n = (gsize)u32at(d, o) * 2;
    guint f = u16at(d, o + 4);
    if (n < 6 || n > d.n - o || !f) break;
    if (f == 0x20B && !org) { org = TRUE; wy = s16at(d, o + 6); wx = s16at(d, o + 8); }
    if (f == 0x20C && !ext) { ext = TRUE; wh = s16at(d, o + 6); ww = s16at(d, o + 8); }
    o += n;
  }
  if (!b->w || !b->h) { b->x = wx; b->y = wy; b->w = ww; b->h = wh; }
  if (!b->w || !b->h) { b->w = b->h = 1000; }
  if (!inch) inch = MAX(fabs(b->w), fabs(b->h)) > 3000 ? 1440 : 96;
  b->pt_w = fabs(b->w) * 72 / inch; b->pt_h = fabs(b->h) * 72 / inch;
  return TRUE;
}

static void play_wmf(Pl *p, In d, const Box *b) {
  Dc *dc = &p->dc;
  p->wmf = TRUE;
  p->px = MAX(fabs(b->w) / MAX(b->pt_w * 25.4 / 72, 1e-3), 1e-3);
  dc->wox = b->x; dc->woy = b->y; dc->wex = b->w; dc->wey = b->h;
  dc->vex = fabs(b->w); dc->vey = fabs(b->h);
  for (gsize at = b->start; at + 6 <= d.n;) {
    gsize n = (gsize)u32at(d, at) * 2;
    guint f = u16at(d, at + 4);
    if (n < 6 || n > d.n - at || !f || late(p)) break;
    wmf_record(p, f, sub(d, at, n));
    if (cairo_status(p->cr)) break;
    at += n;
  }
}

static gboolean emf_box(In d, Box *b) {
  double l = s32at(d, 24), t = s32at(d, 28), r = s32at(d, 32), q = s32at(d, 36);
  double dw = u32at(d, 72), dh = u32at(d, 76), mw = u32at(d, 80), mh = u32at(d, 84);
  double bl = s32at(d, 8), bt = s32at(d, 12), bw = s32at(d, 16) - bl + 1, bh = s32at(d, 20) - bt + 1;
  if (!mw || !mh || !dw || !dh) { dw = 1920; dh = 1080; mw = 508; mh = 286; }
  memset(b, 0, sizeof *b);
  if (r - l > 0 && q - t > 0) {
    b->x = l / 100 * dw / mw; b->y = t / 100 * dh / mh;
    b->w = (r - l) / 100 * dw / mw; b->h = (q - t) / 100 * dh / mh;
    b->pt_w = (r - l) / 100 * 72 / 25.4; b->pt_h = (q - t) / 100 * 72 / 25.4;
  } else if (bw > 0 && bh > 0) {
    b->x = bl; b->y = bt; b->w = bw; b->h = bh;
    b->pt_w = bw * mw / dw * 72 / 25.4; b->pt_h = bh * mh / dh * 72 / 25.4;
  } else return FALSE;
  return b->w > 1e-6 && b->h > 1e-6 && b->w < 1e8 && b->h < 1e8;
}

static gboolean box_of(In d, Box *b) { return is_emf(d) ? emf_box(d, b) : wmf_box(d, b); }

static gboolean draw_in(In d, cairo_t *cr, double x, double y, double w, double h, int depth) {
  Box b;
  if (!box_of(d, &b) || !(w > 0) || !(h > 0)) return FALSE;
  gboolean emf = is_emf(d);
  Pl p = {.depth = depth};
  cairo_save(cr);
  cairo_new_path(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, w / fabs(b.w), h / fabs(b.h));
  if (emf) cairo_translate(cr, -b.x, -b.y);
  cairo_push_group(cr);
  pl_init(&p, cr);
  if (emf) play_emf(&p, d); else play_wmf(&p, d, &b);
  pl_clear(&p);
  cairo_pop_group_to_source(cr);
  cairo_paint(cr);
  cairo_restore(cr);
  return TRUE;
}

gboolean od_emf_size(GBytes *bytes, double *w, double *h) {
  GBytes *raw = bytes ? unpack(bytes) : NULL;
  if (!raw) return FALSE;
  In d;
  d.p = g_bytes_get_data(raw, &d.n);
  Box b;
  gboolean ok = box_of(d, &b);
  if (ok) { *w = b.pt_w; *h = b.pt_h; }
  g_bytes_unref(raw);
  return ok;
}

gboolean od_emf_draw(GBytes *bytes, cairo_t *cr, double x, double y, double w, double h) {
  GBytes *raw = bytes ? unpack(bytes) : NULL;
  if (!raw) return FALSE;
  In d;
  d.p = g_bytes_get_data(raw, &d.n);
  gboolean ok = draw_in(d, cr, x, y, w, h, 0);
  g_bytes_unref(raw);
  return ok;
}

GdkPixbuf *od_emf_pixbuf(GBytes *bytes, int w, int h) {
  double pw, ph;
  if (w <= 0 || h <= 0) {
    if (!od_emf_size(bytes, &pw, &ph)) return NULL;
    double k = MIN(96.0 / 72, 4096 / MAX(MAX(pw, ph), 1));
    w = MAX(1, (int)(pw * k + .5)); h = MAX(1, (int)(ph * k + .5));
  }
  if (w > 16384 || h > 16384 || (gint64)w * h > MAX_IMAGE) return NULL;
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
  cairo_t *cr = cairo_create(s);
  gboolean ok = od_emf_draw(bytes, cr, 0, 0, w, h);
  cairo_destroy(cr);
  GdkPixbuf *pb = ok ? gdk_pixbuf_get_from_surface(s, 0, 0, w, h) : NULL;
  cairo_surface_destroy(s);
  return pb;
}
