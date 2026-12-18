static gboolean draw_in(In d, cairo_t *cr, double x, double y, double w, double h, int depth);

typedef struct {
  int type;
  Obj *obj;
  GArray *path;
  In raw;
  cairo_surface_t *img;
  guint align, line_align, flags;
  guint8 *own;
} PObj;

struct Plus {
  PObj *obj[256];
  GByteArray *part;
  guint part_id, part_type, part_size;
  gboolean gdi;
  Dc other;
  GArray *other_stack;
  double dpi;
  struct { guint id; int depth; } saved[256];
  int n_saved;
};

static void pobj_free(PObj *o) {
  if (!o) return;
  obj_unref(o->obj);
  if (o->path) g_array_free(o->path, TRUE);
  if (o->img) cairo_surface_destroy(o->img);
  g_free(o->own);
  g_free(o);
}

static void plus_side(Pl *p, gboolean gdi) {
  Plus *q = p->plus;
  if (q->gdi == gdi) return;
  Dc t = p->dc; p->dc = q->other; q->other = t;
  GArray *s = p->stack; p->stack = q->other_stack; q->other_stack = s;
  q->gdi = gdi;
}

static gboolean plus_gdi(Pl *p) { return !p->plus || p->plus->gdi; }
static void plus_free(Pl *p) {
  if (!p->plus) return;
  for (int i = 0; i < 256; i++) pobj_free(p->plus->obj[i]);
  if (p->plus->part) g_byte_array_free(p->plus->part, TRUE);
  plus_side(p, TRUE);
  Dc t = p->dc; GArray *ts = p->stack;
  p->dc = p->plus->other; p->stack = p->plus->other_stack;
  restore_dc(p, 1);
  dc_drop(&p->dc);
  g_array_free(p->stack, TRUE);
  p->dc = t; p->stack = ts;
  g_free(p->plus);
  p->plus = NULL;
}

static gboolean plus_any(In d) {
  for (gsize at = 0, n = 0; at + 8 <= d.n && n < 64; n++) {
    guint size = u32at(d, at + 4);
    if (size < 8 || size > d.n - at) return FALSE;
    if (u32at(d, at) == 70 && u32at(d, at + 12) == 0x2B464D45 && u16at(d, at + 16) == 0x4001) return TRUE;
    at += size;
  }
  return FALSE;
}

static Col argb(guint32 v) { return (Col){(v >> 16 & 255) | (v & 0xFF00) | (v & 255) << 16, (v >> 24) / 255.0}; }

static cairo_matrix_t mat_at(In d, gsize o) {
  cairo_matrix_t m;
  cairo_matrix_init(&m, f32at(d, o), f32at(d, o + 4), f32at(d, o + 8), f32at(d, o + 12), f32at(d, o + 16), f32at(d, o + 20));
  if (!usable(&m)) cairo_matrix_init_identity(&m);
  return m;
}

static void stop(cairo_pattern_t *pt, double at, Col c) {
  cairo_pattern_add_color_stop_rgba(pt, CLAMP(at, 0, 1), (c.rgb & 255) / 255.0, (c.rgb >> 8 & 255) / 255.0, (c.rgb >> 16 & 255) / 255.0, c.a);
}
static Col mix(Col a, Col b, double t) {
  guint v = 0;
  t = CLAMP(t, 0, 1);
  for (int i = 0; i < 24; i += 8) v |= (guint)((a.rgb >> i & 255) * (1 - t) + (b.rgb >> i & 255) * t + .5) << i;
  return (Col){v, a.a * (1 - t) + b.a * t};
}
static void stops(cairo_pattern_t *pt, In d, gsize o, guint flags, Col a, Col b) {
  guint n = flags & 12 ? u32at(d, o) : 0;
  if (n > 1 && n <= 4096 && o + 4 + (gsize)n * 8 <= d.n)
    for (guint i = 0; i < n; i++) {
      double at = f32at(d, o + 4 + i * 4);
      Col c = flags & 4 ? argb(u32at(d, o + 4 + (gsize)n * 4 + i * 4)) : mix(a, b, f32at(d, o + 4 + (gsize)n * 4 + i * 4));
      stop(pt, at, c);
    }
  else { stop(pt, 0, a); stop(pt, 1, b); }
}

static PObj *plus_image(In d);
static GArray *plus_path(In d);

static cairo_pattern_t *path_gradient(In d, gsize at, guint flags, guint n_cols, const GArray *edge) {
  Pt c = {f32at(d, 20), f32at(d, 24)};
  Col mid = argb(u32at(d, 16));
  cairo_matrix_t t;
  if (edge->len < 3 || !n_cols) return NULL;
  if (flags & 2) { t = mat_at(d, at); at += 24; }
  guint n = flags & 12 ? u32at(d, at) : 0;
  if (n < 2 || n > 512 || at + 4 + (gsize)n * 8 > d.n) n = 0;
  cairo_pattern_t *pt = cairo_pattern_create_mesh();
  guint rings = n ? n - 1 : 1;
  for (guint i = 0; i < edge->len; i++) {
    Pt a = g_array_index(edge, Pt, i), b = g_array_index(edge, Pt, (i + 1) % edge->len);
    if (a.x == b.x && a.y == b.y) continue;
    Col ca = argb(u32at(d, 32 + MIN(i, n_cols - 1) * 4)), cb = argb(u32at(d, 32 + MIN((i + 1) % edge->len, n_cols - 1) * 4));
    for (guint k = 0; k < rings; k++) {
      double p[2] = {0, 1};
      Col q[4] = {ca, cb, mid, mid};
      for (int z = 0; z < 2 && n; z++) {
        p[z] = CLAMP(f32at(d, at + 4 + (k + z) * 4), 0, 1);
        guint32 raw = u32at(d, at + 4 + (n + k + z) * 4);
        double m = flags & 4 ? 0 : f32at(d, at + 4 + (n + k + z) * 4);
        Col x = flags & 4 ? argb(raw) : mix(ca, mid, m), y = flags & 4 ? x : mix(cb, mid, m);
        if (z) { q[2] = y; q[3] = x; } else { q[0] = x; q[1] = y; }
      }
      Pt v[4] = {{a.x + (c.x - a.x) * p[0], a.y + (c.y - a.y) * p[0]}, {b.x + (c.x - b.x) * p[0], b.y + (c.y - b.y) * p[0]},
        {b.x + (c.x - b.x) * p[1], b.y + (c.y - b.y) * p[1]}, {a.x + (c.x - a.x) * p[1], a.y + (c.y - a.y) * p[1]}};
      cairo_mesh_pattern_begin_patch(pt);
      for (int z = 0; z < 4; z++) {
        if (flags & 2) cairo_matrix_transform_point(&t, &v[z].x, &v[z].y);
        if (z) cairo_mesh_pattern_line_to(pt, v[z].x, v[z].y); else cairo_mesh_pattern_move_to(pt, v[z].x, v[z].y);
      }
      for (int z = 0; z < 4; z++) cairo_mesh_pattern_set_corner_color_rgba(pt, z, (q[z].rgb & 255) / 255.0, (q[z].rgb >> 8 & 255) / 255.0, (q[z].rgb >> 16 & 255) / 255.0, q[z].a);
      cairo_mesh_pattern_end_patch(pt);
    }
  }
  return pt;
}

static Obj *plus_brush(In d) {
  Obj *o = obj_new(O_BRUSH);
  guint type = u32at(d, 4);
  if (type == 0) o->col = argb(u32at(d, 8));
  else if (type == 1) {
    guint h = u32at(d, 8);
    o->hatch = h <= 5 ? (int)h : (h >= 6 && h <= 17) || h > 40 ? -1 : h % 6;
    o->col = argb(u32at(d, 12)); o->back = argb(u32at(d, 16));
    static const guint8 pc[] = {5, 10, 20, 25, 30, 40, 50, 60, 70, 75, 80, 90};
    if (h >= 6 && h <= 17) o->col = mix(o->back, o->col, pc[h - 6] / 100.0);
  } else if (type == 4) {
    guint f = u32at(d, 8);
    double x = f32at(d, 16), y = f32at(d, 20), w = f32at(d, 24), h = f32at(d, 28);
    cairo_pattern_t *pt = cairo_pattern_create_linear(x, y, x + (w ? w : 1), y);
    (void)h;
    gsize at = 48;
    if (f & 2) {
      cairo_matrix_t m = mat_at(d, at);
      at += 24;
      if (cairo_matrix_invert(&m) == CAIRO_STATUS_SUCCESS) cairo_pattern_set_matrix(pt, &m);
    }
    stops(pt, d, at, f, argb(u32at(d, 32)), argb(u32at(d, 36)));
    cairo_pattern_set_extend(pt, u32at(d, 12) == 4 ? CAIRO_EXTEND_PAD : u32at(d, 12) ? CAIRO_EXTEND_REFLECT : CAIRO_EXTEND_REPEAT);
    o->fill = pt;
  } else if (type == 3) {
    guint f = u32at(d, 8), n = u32at(d, 28);
    gsize at = 32 + (gsize)MIN(n, 65536) * 4;
    GArray *edge = g_array_new(FALSE, FALSE, sizeof(Pt));
    if (f & 1) {
      guint size = u32at(d, at);
      GArray *a = plus_path(sub(d, at + 4, size));
      for (guint i = 0; i < a->len && edge->len < 2000; i++) {
        const Seg *s = &g_array_index(a, Seg, i);
        if (s->op == 'Z' || (s->op == 'M' && edge->len)) break;
        if (s->op == 'C') {
          Pt z = edge->len ? g_array_index(edge, Pt, edge->len - 1) : s->p[0];
          for (int k = 1; k <= 12; k++) {
            double t = k / 12.0, m = 1 - t, c0 = m * m * m, c1 = 3 * m * m * t, c2 = 3 * m * t * t, c3 = t * t * t;
            Pt v = {c0 * z.x + c1 * s->p[0].x + c2 * s->p[1].x + c3 * s->p[2].x, c0 * z.y + c1 * s->p[0].y + c2 * s->p[1].y + c3 * s->p[2].y};
            g_array_append_val(edge, v);
          }
        } else g_array_append_val(edge, s->p[0]);
      }
      g_array_free(a, TRUE);
      at += 4 + (gsize)size;
    } else {
      guint k = u32at(d, at);
      for (guint i = 0; i < k && i < 2000 && at + 12 + (gsize)i * 8 <= d.n; i++) {
        Pt v = {f32at(d, at + 4 + (gsize)i * 8), f32at(d, at + 8 + (gsize)i * 8)};
        g_array_append_val(edge, v);
      }
      at += 4 + (gsize)k * 8;
    }
    o->fill = path_gradient(d, at, f, MIN(n, 65536), edge);
    if (!o->fill) o->col = argb(u32at(d, 16));
    g_array_free(edge, TRUE);
  } else if (type == 2) {
    guint f = u32at(d, 8);
    gsize at = 16 + (f & 2 ? 24 : 0);
    PObj *im = plus_image(sub(d, at, d.n));
    if (im && im->img) {
      o->fill = cairo_pattern_create_for_surface(im->img);
      cairo_pattern_set_extend(o->fill, CAIRO_EXTEND_REPEAT);
      if (f & 2) { cairo_matrix_t m = mat_at(d, 16); if (cairo_matrix_invert(&m) == CAIRO_STATUS_SUCCESS) cairo_pattern_set_matrix(o->fill, &m); }
    } else o->col = (Col){0x808080, .5};
    pobj_free(im);
  }
  return o;
}

static Obj *plus_pen(In d) {
  Obj *o = obj_new(O_PEN);
  guint f = u32at(d, 8), unit = u32at(d, 12);
  static const double in_px[] = {1, 1, 1, 96 / 72.0, 96, 96 / 300.0, 96 / 25.4};
  o->width = f32at(d, 16) * (unit < 7 ? in_px[unit] : 1);
  o->cosmetic = unit == 2;
  gsize at = 20;
  guint cap = 0, join = 0;
  if (f & 1) at += 24;
  if (f & 2) { cap = u32at(d, at); at += 4; }
  if (f & 4) at += 4;
  if (f & 8) { join = u32at(d, at); at += 4; }
  if (f & 0x10) at += 4;
  if (f & 0x20) { guint s = u32at(d, at); at += 4; o->dash = s <= 4 ? (int)s : 0; }
  if (f & 0x40) at += 4;
  if (f & 0x80) at += 4;
  if (f & 0x100) {
    guint n = u32at(d, at);
    for (guint i = 0; i < MIN(n, 16); i++) o->pat[o->npat++] = f32at(d, at + 4 + i * 4) * MAX(o->width, 1);
    if (o->npat) o->dash = 7;
    at += 4 + (gsize)MIN(n, 1 << 20) * 4;
  }
  if (f & 0x200) at += 4;
  if (f & 0x400) at += 4 + (gsize)MIN(u32at(d, at), 1 << 20) * 4;
  if (f & 0x800) at += 4 + (gsize)u32at(d, at);
  if (f & 0x1000) at += 4 + (gsize)u32at(d, at);
  o->cap = cap == 2 ? 0 : cap == 1 ? 1 : 2;
  o->join = join == 1 ? 1 : join == 2 ? 0 : 2;
  Obj *b = plus_brush(sub(d, at, d.n));
  o->col = b->col;
  if (b->fill) o->fill = cairo_pattern_reference(b->fill);
  obj_unref(b);
  return o;
}

typedef struct { In d; gsize at; int kind; Pt last; } PtIn;
static double rel(PtIn *s) {
  guint a = u8at(s->d, s->at++);
  if (!(a & 0x80)) return a & 0x40 ? (int)a - 128 : (int)a;
  guint v = (a & 0x7F) << 8 | u8at(s->d, s->at++);
  return v & 0x4000 ? (int)v - 32768 : (int)v;
}
static Pt next_pt(PtIn *s) {
  Pt a;
  if (s->kind == 2) { double x = rel(s), y = rel(s); a = s->last = (Pt){s->last.x + x, s->last.y + y}; }
  else if (s->kind == 1) { a = (Pt){s16at(s->d, s->at), s16at(s->d, s->at + 2)}; s->at += 4; }
  else { a = (Pt){f32at(s->d, s->at), f32at(s->d, s->at + 4)}; s->at += 8; }
  return a;
}
static int pt_kind(guint flags) { return flags & 0x800 ? 2 : flags & 0x4000 ? 1 : 0; }

static GArray *plus_path(In d) {
  guint n = u32at(d, 4), f = u32at(d, 8);
  GArray *a = g_array_new(FALSE, TRUE, sizeof(Seg));
  if (n > d.n) return a;
  PtIn in = {d, 12, pt_kind(f), {0, 0}};
  Pt *pt = g_new(Pt, n + 1);
  guint8 *ty = g_malloc(n + 1);
  for (guint i = 0; i < n; i++) pt[i] = next_pt(&in);
  gsize at = in.at;
  for (guint i = 0; i < n;) {
    if (f & 0x1000) { guint c = u8at(d, at) & 0x3F, t = u8at(d, at + 1) | (u8at(d, at) & 0x80 ? 3 : 0); at += 2; if (!c) break; while (c-- && i < n) ty[i++] = t; if (at > d.n) { while (i < n) ty[i++] = 1; } }
    else ty[i++] = u8at(d, at++);
  }
  for (guint i = 0; i < n; i++) {
    Seg s = {'L', {pt[i]}};
    if ((ty[i] & 7) == 0) s.op = 'M';
    else if ((ty[i] & 7) == 3 && i + 2 < n) { s.op = 'C'; s.p[1] = pt[i + 1]; s.p[2] = pt[i + 2]; i += 2; }
    g_array_append_val(a, s);
    if (ty[i] & 0x80) { Seg z = {'Z', {{0, 0}}}; g_array_append_val(a, z); }
  }
  g_free(pt); g_free(ty);
  return a;
}

static PObj *plus_image(In d) {
  PObj *o = g_new0(PObj, 1);
  o->type = 5;
  guint type = u32at(d, 4);
  if (type == 2) {
    In m = sub(d, 16, (gsize)u32at(d, 12) + 24);
    gsize n = m.n;
    if (!(o->own = wrapped_emf(m, &n))) { n = m.n; o->own = g_memdup2(m.p, n); }
    o->raw = (In){o->own, o->own ? n : 0};
    return o;
  }
  if (type != 1) return o;
  int w = s32at(d, 8), h = s32at(d, 12), st = s32at(d, 16);
  guint fmt = u32at(d, 20);
  In b = sub(d, 28, d.n);
  if (u32at(d, 24) == 1) { o->img = from_pixbuf(b); return o; }
  if (w <= 0 || h <= 0 || w > 32767 || h > 32767 || (gint64)w * h > MAX_IMAGE || !st || st == G_MININT) return o;
  int bpp = fmt >> 8 & 255;
  guint32 pal[256] = {0};
  if (bpp <= 8) {
    guint n = MIN(u32at(b, 4), 256);
    for (guint i = 0; i < n; i++) pal[i] = u32at(b, 8 + i * 4);
    b = sub(b, 8 + (gsize)u32at(b, 4) * 4, b.n);
  }
  gsize row = ABS(st);
  if (row * 8 < (gsize)w * bpp || b.n < row || (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)) return o;
  o->img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
  if (cairo_surface_status(o->img)) { cairo_surface_destroy(o->img); o->img = NULL; return o; }
  guint8 *out = cairo_image_surface_get_data(o->img);
  int os = cairo_image_surface_get_stride(o->img);
  for (int y = 0; y < h; y++) {
    In r = sub(b, (gsize)y * row, row);
    guint32 *q = (guint32 *)(out + (gsize)y * os);
    if (r.n < row) break;
    for (int x = 0; x < w; x++) {
      guint32 v;
      if (bpp == 1) v = pal[r.p[x >> 3] >> (7 - (x & 7)) & 1];
      else if (bpp == 4) v = pal[x & 1 ? r.p[x >> 1] & 15 : r.p[x >> 1] >> 4];
      else if (bpp == 8) v = pal[r.p[x]];
      else if (bpp == 16) {
        guint32 k = r.p[x * 2] | r.p[x * 2 + 1] << 8;
        gboolean six = (fmt & 255) == 6;
        v = 0xFF000000u | scale8(k, six ? 0xF800 : 0x7C00) << 16 | scale8(k, six ? 0x7E0 : 0x3E0) << 8 | scale8(k, 0x1F);
      } else if (bpp == 24) v = 0xFF000000u | r.p[x * 3] | r.p[x * 3 + 1] << 8 | r.p[x * 3 + 2] << 16;
      else { v = r.p[x * 4] | r.p[x * 4 + 1] << 8 | r.p[x * 4 + 2] << 16 | (guint32)r.p[x * 4 + 3] << 24; if (!(fmt & 0x40000)) v |= 0xFF000000u; }
      guint a = v >> 24;
      if (a < 255 && !(fmt & 0x80000)) v = a << 24 | ((v >> 16 & 255) * a / 255) << 16 | ((v >> 8 & 255) * a / 255) << 8 | (v & 255) * a / 255;
      q[x] = v;
    }
  }
  cairo_surface_mark_dirty(o->img);
  return o;
}

static void plus_object(Pl *p, guint id, guint type, In d) {
  PObj *o;
  if (type == 5) o = plus_image(d);
  else {
    o = g_new0(PObj, 1);
    o->type = type;
    if (type == 1) o->obj = plus_brush(d);
    else if (type == 2) o->obj = plus_pen(d);
    else if (type == 3) o->path = plus_path(d);
    else if (type == 4) { o->own = g_memdup2(d.p, d.n); o->raw = (In){o->own, o->own ? d.n : 0}; }
    else if (type == 6) {
      guint unit = u32at(d, 8), st = u32at(d, 12);
      static const double in_px[] = {1, 1, 1, 96 / 72.0, 96, 96 / 300.0, 96 / 25.4};
      o->obj = font_new(-f32at(d, 4) * (unit < 7 ? in_px[unit] : 1), 0, st & 1 ? 700 : 400, st & 2, st & 4, st & 8, 0, from16(sub(d, 24, d.n), u32at(d, 20)));
    } else if (type == 7) { o->flags = u32at(d, 4); o->align = u32at(d, 12); o->line_align = u32at(d, 16); }
  }
  pobj_free(p->plus->obj[id]);
  p->plus->obj[id] = o;
}

static cairo_matrix_t plus_matrix(Pl *p) {
  cairo_matrix_t r;
  cairo_matrix_multiply(&r, &p->dc.world, &p->dc.page);
  return r;
}

static void add_path(Pl *p, const cairo_matrix_t *m, const GArray *a) {
  for (guint i = 0; a && i < a->len; i++) {
    Seg s = g_array_index(a, Seg, i);
    for (int k = 0; k < 3; k++) s.p[k] = map(m, s.p[k].x, s.p[k].y);
    g_array_append_val(p->path, s);
  }
}

static Obj *plus_fill_of(Pl *p, guint flags, guint32 v) {
  if (flags & 0x8000) { Obj *o = obj_new(O_BRUSH); o->col = argb(v); return o; }
  PObj *o = v < 256 ? p->plus->obj[v] : NULL;
  return o && o->type == 1 ? obj_ref(o->obj) : NULL;
}

static void plus_draw(Pl *p, Obj *fill, gboolean evenodd, const Obj *pen) {
  cairo_matrix_t m = plus_matrix(p), was;
  if (p->path->len && (fill || pen)) {
    cairo_t *cr = ready(p);
    emit(cr, p->path);
    cairo_pattern_t *pt = fill ? fill->fill : pen->fill;
    cairo_get_matrix(cr, &was);
    if (fill && fill->hatch >= 0) { cairo_set_fill_rule(cr, evenodd ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING); hatch_fill(p, fill, TRUE, fill->back); }
    else if (fill) {
      if (pt) { if (usable(&m)) cairo_transform(cr, &m); cairo_set_source(cr, pt); cairo_set_matrix(cr, &was); }
      else set_col(cr, fill->col);
      cairo_set_fill_rule(cr, evenodd ? CAIRO_FILL_RULE_EVEN_ODD : CAIRO_FILL_RULE_WINDING);
      cairo_fill(cr);
    } else {
      stroke_with(p, pen, scale_of(&m));
    }
    cairo_new_path(cr);
  }
  g_array_set_size(p->path, 0);
}

static void plus_rect(Pl *p, const cairo_matrix_t *m, double x, double y, double w, double h) {
  GArray *a = rect_path(m, x, y, x + w, y + h, FALSE);
  g_array_append_vals(p->path, a->data, a->len);
  g_array_free(a, TRUE);
}

static void plus_curve(Pl *p, const cairo_matrix_t *m, const Pt *a, guint n, double t, gboolean closed, guint from, guint segs) {
  guint last = closed ? n : n - 1;
  if (from >= last) return;
  Pt s = map(m, a[from].x, a[from].y);
  MOVE(s);
  #define AT(i) a[closed ? ((i) + n) % n : CLAMP(i, 0, (int)n - 1)]
  for (guint i = from; i < last && i - from < segs; i++) {
    Pt p0 = AT((int)i - 1), p1 = AT((int)i), p2 = AT((int)i + 1), p3 = AT((int)i + 2);
    double k = t * .3;
    seg(p, 'C', map(m, p1.x + (p2.x - p0.x) * k, p1.y + (p2.y - p0.y) * k), map(m, p2.x - (p3.x - p1.x) * k, p2.y - (p3.y - p1.y) * k), map(m, p2.x, p2.y));
  }
  #undef AT
  if (closed) SHUT();
}

static void rect_in(In d, gsize o, gboolean small, double *r) {
  for (int i = 0; i < 4; i++) r[i] = small ? s16at(d, o + i * 2) : f32at(d, o + i * 4);
}

static void plus_clip(Pl *p, GArray *path, gboolean evenodd, guint mode) {
  static const int gdi[] = {5, 1, 2, 3, 4, 5};
  clip_mode(p, path, evenodd, gdi[MIN(mode, 5)]);
}

static GArray *region_node(const cairo_matrix_t *m, In d, gsize *at, int depth, gboolean *evenodd) {
  guint t = u32at(d, *at);
  *at += 4;
  if (t == 0x10000000) {
    double r[4];
    rect_in(d, *at, FALSE, r);
    *at += 16;
    return rect_path(m, r[0], r[1], r[0] + r[2], r[1] + r[3], FALSE);
  }
  if (t == 0x10000001) {
    guint n = u32at(d, *at);
    GArray *a = plus_path(sub(d, *at + 4, n));
    for (guint i = 0; i < a->len; i++) { Seg *s = &g_array_index(a, Seg, i); for (int k = 0; k < 3; k++) s->p[k] = map(m, s->p[k].x, s->p[k].y); }
    *at += 4 + (gsize)n;
    *evenodd = TRUE;
    return a;
  }
  if (t == 0x10000002) return g_array_new(FALSE, FALSE, sizeof(Seg));
  if (t < 1 || t > 5 || depth > 60 || *at >= d.n) return NULL;
  GArray *a = region_node(m, d, at, depth + 1, evenodd), *b = region_node(m, d, at, depth + 1, evenodd);
  if (!a || !b) {
    if (t == 1) return a ? a : b;
    if (a) g_array_free(a, TRUE);
    if (b) g_array_free(b, TRUE);
    return NULL;
  }
  if (t == 1) { g_array_free(a, TRUE); return b; }
  g_array_append_vals(a, b->data, b->len);
  if (t != 2) *evenodd = TRUE;
  g_array_free(b, TRUE);
  return a;
}

static void plus_page(Pl *p, guint unit, double scale) {
  static const double per_inch[] = {0, 0, 0, 72, 1, 300, 25.4};
  double k = unit >= 3 && unit <= 6 ? p->plus->dpi / per_inch[unit] : 1;
  k *= scale > 0 ? scale : 1;
  cairo_matrix_init_scale(&p->dc.page, k, k);
}

static void world_by(Pl *p, cairo_matrix_t m, gboolean append) {
  if (!usable(&m)) return;
  if (append) cairo_matrix_multiply(&p->dc.world, &p->dc.world, &m);
  else cairo_matrix_multiply(&p->dc.world, &m, &p->dc.world);
  if (!usable(&p->dc.world)) cairo_matrix_init_identity(&p->dc.world);
}

static void plus_string(Pl *p, guint flags, In d) {
  PObj *f = p->plus->obj[flags & 255], *sf = u32at(d, 4) < 256 ? p->plus->obj[u32at(d, 4)] : NULL;
  if (!f || f->type != 6) return;
  if (sf && sf->type != 7) sf = NULL;
  double r[4];
  rect_in(d, 12, FALSE, r);
  Obj *b = plus_fill_of(p, flags, u32at(d, 0));
  char *t = from16(sub(d, 28, d.n), u32at(d, 8));
  cairo_matrix_t m = plus_matrix(p);
  double size = fabs(f->obj->height), line = size * 1.17;
  char **ls = g_strsplit(t, "\n", 1000);
  GPtrArray *out = g_ptr_array_new_with_free_func(g_free);
  PangoLayout *l = pango_cairo_create_layout(p->cr);
  PangoFontDescription *fd = pango_font_description_new();
  pango_font_description_set_family(fd, f->obj->face && *f->obj->face ? f->obj->face : "Liberation Sans");
  pango_font_description_set_absolute_size(fd, 100 * PANGO_SCALE);
  if (f->obj->weight > 400) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  if (r[2] > 0 && size > 0 && !(sf && sf->flags & 0x1000)) pango_layout_set_width(l, (int)MIN(r[2] / size * 100 * 1.02 * PANGO_SCALE, 1e9));
  pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  for (int i = 0; ls[i]; i++) {
    pango_layout_set_text(l, g_strchomp(ls[i]), -1);
    for (GSList *k = pango_layout_get_lines_readonly(l); k && out->len < 1000; k = k->next) {
      PangoLayoutLine *pl = k->data;
      g_ptr_array_add(out, g_strndup(ls[i] + pl->start_index, pl->length));
    }
  }
  g_object_unref(l);
  g_strfreev(ls);
  int al = sf ? sf->align : 0, la = sf ? sf->line_align : 0;
  double x = r[0] + (al == 1 ? r[2] / 2 : al == 2 ? r[2] : al == 0 ? size / 6 : 0), y = r[1] + (la == 1 ? (r[3] - line * out->len) / 2 : la == 2 ? r[3] - line * out->len : 0);
  if (al == 0 && sf && sf->flags & 0x1) { al = 2; x = r[0] + r[2]; }
  Col c = b ? b->fill ? (Col){0, 1} : b->col : (Col){0, 1};
  gboolean opaque = p->dc.opaque;
  p->dc.opaque = FALSE;
  for (guint i = 0; i < out->len; i++, y += line) {
    cairo_matrix_t q, o;
    cairo_matrix_init_translate(&q, x, y);
    cairo_matrix_multiply(&o, &q, &m);
    draw_text(p, f->obj, out->pdata[i], o, al == 1 ? 6 : al == 2 ? 2 : 0, 0, NULL, c);
  }
  p->dc.opaque = opaque;
  g_ptr_array_free(out, TRUE);
  obj_unref(b);
  g_free(t);
}

static void plus_driver_string(Pl *p, guint flags, In d) {
  PObj *f = p->plus->obj[flags & 255];
  guint opt = u32at(d, 4), n = u32at(d, 12);
  if (!f || f->type != 6 || n > d.n / 10 || !n) return;
  Obj *b = plus_fill_of(p, flags, u32at(d, 0));
  cairo_matrix_t m = plus_matrix(p);
  gsize pos = 16 + (gsize)n * 2;
  if (u32at(d, 8)) { cairo_matrix_t x = mat_at(d, pos + (gsize)n * 8); cairo_matrix_multiply(&m, &x, &m); }
  Col c = b ? b->fill ? (Col){0, 1} : b->col : (Col){0, 1};
  gboolean opaque = p->dc.opaque;
  p->dc.opaque = FALSE;
  GString *s = g_string_new(NULL);
  for (guint i = 0; i < n;) {
    Pt a = {f32at(d, pos + (gsize)i * 8), f32at(d, pos + (gsize)i * 8 + 4)};
    guint k = i;
    g_string_truncate(s, 0);
    for (; k < n && (k == i || (!(opt & 4) && f32at(d, pos + (gsize)k * 8 + 4) == a.y)); k++) {
      guint ch = u16at(d, 16 + (gsize)k * 2);
      if (!(opt & 1)) ch = ch + 29 >= 32 && ch + 29 < 127 ? ch + 29 : ' ';
      g_string_append_unichar(s, ch >= 32 && (ch < 0xD800 || ch > 0xDFFF) ? ch : ' ');
    }
    double want = 0;
    if (k - i > 1) {
      double upto = f32at(d, pos + (gsize)(k - 1) * 8) - a.x;
      want = upto * (k - i) / (k - i - 1);
    }
    cairo_matrix_t q, o;
    cairo_matrix_init_translate(&q, a.x, a.y);
    cairo_matrix_multiply(&o, &q, &m);
    draw_text(p, f->obj, s->str, o, 24, want, NULL, c);
    i = k;
  }
  g_string_free(s, TRUE);
  p->dc.opaque = opaque;
  obj_unref(b);
}

static void plus_img(Pl *p, guint id, In d, gboolean pts, gboolean small, guint flags) {
  PObj *o = p->plus->obj[id];
  if (!o || o->type != 5) return;
  double s[4], r[4];
  rect_in(d, 8, FALSE, s);
  cairo_matrix_t m = plus_matrix(p), u;
  if (pts) {
    PtIn in = {d, 28, pt_kind(flags), {0, 0}};
    Pt a = next_pt(&in), b = next_pt(&in), c = next_pt(&in);
    a = map(&m, a.x, a.y); b = map(&m, b.x, b.y); c = map(&m, c.x, c.y);
    cairo_matrix_init(&u, b.x - a.x, b.y - a.y, c.x - a.x, c.y - a.y, a.x, a.y);
  } else { rect_in(d, 24, small, r); u = unit_rect(&m, r[0], r[1], r[2], r[3]); }
  if (o->img) { blit(p, o->img, &u, s[0], s[1], s[2], s[3], 0xCC0020, 1); return; }
  if (!o->raw.n || p->depth > 2 || !usable(&u)) return;
  cairo_t *cr = ready(p);
  cairo_save(cr);
  cairo_transform(cr, &u);
  draw_in(o->raw, cr, 0, 0, 1, 1, p->depth + 1);
  cairo_restore(cr);
}

static void plus_save(Pl *p, guint id) {
  Plus *q = p->plus;
  if (q->n_saved == 256) return;
  save_dc(p);
  q->saved[q->n_saved].id = id;
  q->saved[q->n_saved++].depth = p->stack->len;
}
static void plus_restore(Pl *p, guint id) {
  Plus *q = p->plus;
  for (int i = q->n_saved - 1; i >= 0; i--) if (q->saved[i].id == id) { restore_dc(p, q->saved[i].depth); q->n_saved = i; return; }
}

static void plus_record(Pl *p, guint type, guint flags, In d) {
  guint id = flags & 255;
  gboolean small = flags & 0x4000;
  cairo_matrix_t m = plus_matrix(p), w;
  PObj *self = p->plus->obj[id];
  const Obj *pen = self && self->type == 2 ? self->obj : NULL;
  Obj *b = NULL;
  double r[4];
  switch (type) {
  case 0x4001: p->plus->dpi = CLAMP(u32at(d, 8) ? u32at(d, 8) : 96, 10, 10000); break;
  case 0x4004: plus_side(p, TRUE); return;
  case 0x4009: {
    Col c = argb(u32at(d, 0));
    cairo_t *cr = ready(p);
    set_col(cr, c);
    if (c.a > 0) cairo_paint(cr);
    break;
  }
  case 0x400A: case 0x400B: {
    gsize at = type == 0x400A ? 8 : 4, z = small ? 8 : 16;
    guint n = u32at(d, at - 4);
    if (type == 0x400A) b = plus_fill_of(p, flags, u32at(d, 0));
    for (guint i = 0; i < n && at + (i + 1) * z <= d.n; i++) { rect_in(d, at + i * z, small, r); plus_rect(p, &m, r[0], r[1], r[2], r[3]); }
    plus_draw(p, b, FALSE, b ? NULL : pen);
    break;
  }
  case 0x400C: case 0x400D: case 0x4019: {
    gsize at = type == 0x400C ? 8 : 4;
    guint n = u32at(d, at - 4);
    PtIn in = {d, at, pt_kind(flags), {0, 0}};
    if (n > d.n) break;
    for (guint i = 0; i < n; i++) {
      Pt a = next_pt(&in);
      if (!i) MOVE(map(&m, a.x, a.y));
      else if (type != 0x4019) LINE(map(&m, a.x, a.y));
      else if (i + 2 < n) { Pt e = next_pt(&in), c = next_pt(&in); seg(p, 'C', map(&m, a.x, a.y), map(&m, e.x, e.y), map(&m, c.x, c.y)); i += 2; }
    }
    if (type == 0x400C) { SHUT(); b = plus_fill_of(p, flags, u32at(d, 0)); plus_draw(p, b, TRUE, NULL); }
    else { if (type == 0x400D && flags & 0x2000) SHUT(); plus_draw(p, NULL, FALSE, pen); }
    break;
  }
  case 0x400E: case 0x400F:
    rect_in(d, type == 0x400E ? 4 : 0, small, r);
    arc_path(p, &m, r[0], r[1], r[0] + r[2], r[1] + r[3], 0, 2 * G_PI, 0);
    SHUT();
    if (type == 0x400E) b = plus_fill_of(p, flags, u32at(d, 0));
    plus_draw(p, b, FALSE, b ? NULL : pen);
    break;
  case 0x4010: case 0x4011: case 0x4012: {
    gsize at = type == 0x4010 ? 4 : 0;
    double a = f32at(d, at) * G_PI / 180, s = CLAMP(f32at(d, at + 4), -360, 360) * G_PI / 180;
    rect_in(d, at + 8, small, r);
    if (type != 0x4012) MOVE(map(&m, r[0] + r[2] / 2, r[1] + r[3] / 2));
    arc_path(p, &m, r[0], r[1], r[0] + r[2], r[1] + r[3], a, s, type != 0x4012);
    if (type != 0x4012) SHUT();
    if (type == 0x4010) b = plus_fill_of(p, flags, u32at(d, 0));
    plus_draw(p, b, FALSE, b ? NULL : pen);
    break;
  }
  case 0x4013: {
    gboolean eo = FALSE;
    gsize at = 8;
    b = plus_fill_of(p, flags, u32at(d, 0));
    GArray *a = self && self->type == 4 ? region_node(&m, self->raw, &at, 0, &eo) : NULL;
    if (a) { g_array_append_vals(p->path, a->data, a->len); g_array_free(a, TRUE); plus_draw(p, b, eo, NULL); }
    break;
  }
  case 0x4014: case 0x4015:
    if (!self || self->type != 3) break;
    add_path(p, &m, self->path);
    if (type == 0x4014) { b = plus_fill_of(p, flags, u32at(d, 0)); plus_draw(p, b, TRUE, NULL); }
    else { PObj *q = u32at(d, 0) < 256 ? p->plus->obj[u32at(d, 0)] : NULL; plus_draw(p, NULL, FALSE, q && q->type == 2 ? q->obj : NULL); }
    break;
  case 0x4016: case 0x4017: case 0x4018: {
    gsize at = type == 0x4016 ? 12 : type == 0x4017 ? 8 : 16;
    guint n = u32at(d, at - 4);
    if (n < 2 || n > d.n) break;
    Pt *a = g_new(Pt, n);
    PtIn in = {d, at, pt_kind(flags), {0, 0}};
    for (guint i = 0; i < n; i++) a[i] = next_pt(&in);
    plus_curve(p, &m, a, n, f32at(d, type == 0x4016 ? 4 : 0), type != 0x4018, type == 0x4018 ? u32at(d, 4) : 0, type == 0x4018 ? u32at(d, 8) : n);
    g_free(a);
    if (type == 0x4016) b = plus_fill_of(p, flags, u32at(d, 0));
    plus_draw(p, b, !(flags & 0x2000), b ? NULL : pen);
    break;
  }
  case 0x401A: case 0x401B: plus_img(p, id, d, type == 0x401B, small, flags); break;
  case 0x401C: plus_string(p, flags, d); break;
  case 0x4036: plus_driver_string(p, flags, d); break;
  case 0x4025: plus_save(p, u32at(d, 0)); break;
  case 0x4026: case 0x4029: plus_restore(p, u32at(d, 0)); break;
  case 0x4027: {
    double s[4];
    rect_in(d, 0, FALSE, r); rect_in(d, 16, FALSE, s);
    plus_save(p, u32at(d, 32));
    if (!s[2] || !s[3]) break;
    cairo_matrix_init(&w, r[2] / s[2], 0, 0, r[3] / s[3], r[0] - s[0] * r[2] / s[2], r[1] - s[1] * r[3] / s[3]);
    world_by(p, w, FALSE);
    break;
  }
  case 0x4028: plus_save(p, u32at(d, 0)); break;
  case 0x402A: p->dc.world = mat_at(d, 0); break;
  case 0x402B: cairo_matrix_init_identity(&p->dc.world); break;
  case 0x402C: world_by(p, mat_at(d, 0), flags & 0x2000); break;
  case 0x402D: cairo_matrix_init_translate(&w, f32at(d, 0), f32at(d, 4)); world_by(p, w, flags & 0x2000); break;
  case 0x402E: cairo_matrix_init_scale(&w, f32at(d, 0), f32at(d, 4)); world_by(p, w, flags & 0x2000); break;
  case 0x402F: cairo_matrix_init_rotate(&w, f32at(d, 0) * G_PI / 180); world_by(p, w, flags & 0x2000); break;
  case 0x4030: plus_page(p, id, f32at(d, 0)); break;
  case 0x4031: clip_reset(p); break;
  case 0x4032: rect_in(d, 0, FALSE, r); plus_clip(p, rect_path(&m, r[0], r[1], r[0] + r[2], r[1] + r[3], FALSE), FALSE, flags >> 8 & 15); break;
  case 0x4033: {
    if (!self || self->type != 3) break;
    g_array_set_size(p->path, 0);
    add_path(p, &m, self->path);
    GArray *a = g_array_new(FALSE, FALSE, sizeof(Seg));
    g_array_append_vals(a, p->path->data, p->path->len);
    g_array_set_size(p->path, 0);
    plus_clip(p, a, TRUE, flags >> 8 & 15);
    break;
  }
  case 0x4034: {
    gboolean eo = FALSE;
    gsize at = 8;
    if (!self || self->type != 4) break;
    GArray *a = region_node(&m, self->raw, &at, 0, &eo);
    if (a) plus_clip(p, a, eo, flags >> 8 & 15);
    else if (!(flags >> 8 & 15)) clip_reset(p);
    break;
  }
  default: break;
  }
  obj_unref(b);
  g_array_set_size(p->path, 0);
}

static void plus_comment(Pl *p, In d) {
  if (!p->plus) {
    p->plus = g_new0(Plus, 1);
    p->plus->dpi = 96;
    p->plus->gdi = TRUE;
    p->plus->other = p->dc;
    dc_hold(&p->plus->other);
    clip_unref(p->plus->other.clip);
    p->plus->other.clip = NULL;
    cairo_matrix_init_identity(&p->plus->other.world);
    p->plus->other_stack = g_array_new(FALSE, FALSE, sizeof(Dc));
  }
  Plus *q = p->plus;
  for (gsize at = 0; at + 12 <= d.n;) {
    guint type = u16at(d, at), flags = u16at(d, at + 2), size = u32at(d, at + 4), n = u32at(d, at + 8);
    if (size < 12 || size > d.n - at || late(p)) break;
    In r = sub(d, at + 12, MIN(n, size - 12));
    at += size;
    if (p->in_path && type != 0x4002) { p->in_path = FALSE; g_array_set_size(p->path, 0); }
    plus_side(p, FALSE);
    if (type != 0x4008) { plus_record(p, type, flags, r); continue; }
    guint id = flags & 255, ty = flags >> 8 & 127;
    if (flags & 0x8000 || q->part) {
      if (!q->part) { q->part = g_byte_array_new(); q->part_id = id; q->part_type = ty; q->part_size = u32at(r, 0); }
      if (id != q->part_id || ty != q->part_type) { g_byte_array_free(q->part, TRUE); q->part = NULL; continue; }
      if (flags & 0x8000) r = sub(r, 4, r.n);
      if (q->part->len + r.n <= MAX_RAW && r.n) g_byte_array_append(q->part, r.p, r.n);
      if (q->part->len < q->part_size && flags & 0x8000) continue;
      plus_object(p, id, ty, (In){q->part->data, q->part->len});
      g_byte_array_free(q->part, TRUE);
      q->part = NULL;
    } else plus_object(p, id, ty, r);
  }
}
