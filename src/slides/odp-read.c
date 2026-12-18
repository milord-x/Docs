#include "model.h"
#include "odf.h"
#include "pptx.h"
#include "timing.h"
#include "render.h"
#include "../util.h"
#include "i18n.h"
#include "mathtex.h"
#include "mathml.h"
#include <math.h>
#include <string.h>

#define CM 28.3464566929

typedef struct {
  OdZip *zip;
  xmlDocPtr content, styles;
  GHashTable *c_auto;
  GHashTable *s_auto;
  GHashTable *common;
  GHashTable *defaults;
  GHashTable *fonts;
  GHashTable *masters;
  GHashTable *layers;
  SlPres *pres;
  gboolean flat;
  GHashTable *inlined;
} Odp;

static double parse_len_end(const char *s, double def, const char **end) {
  if (end) *end = s;
  if (!s) return def;
  while (*s == ' ') s++;
  char *e;
  double v = g_ascii_strtod(s, &e);
  if (e == s) return def;
  double k = 1;
  if (!g_ascii_strncasecmp(e, "cm", 2)) k = CM, e += 2;
  else if (!g_ascii_strncasecmp(e, "mm", 2)) k = CM / 10, e += 2;
  else if (!g_ascii_strncasecmp(e, "in", 2)) k = 72, e += 2;
  else if (!g_ascii_strncasecmp(e, "pt", 2)) e += 2;
  else if (!g_ascii_strncasecmp(e, "pc", 2)) k = 12, e += 2;
  else if (!g_ascii_strncasecmp(e, "px", 2)) k = 0.75, e += 2;
  if (end) *end = e;
  return v * k;
}

static double parse_len(const char *s, double def) { return parse_len_end(s, def, NULL); }

static double attr_len(xmlNodePtr n, const char *name, double def) {
  char *v = od_xml_attr(n, name);
  double r = parse_len(v, def);
  g_free(v);
  return r;
}

static double parse_pct(const char *s, double def) {
  if (!s || !strchr(s, '%')) return def;
  return g_ascii_strtod(s, NULL) / 100.0;
}

static gboolean attr_is(xmlNodePtr n, const char *name, const char *val) {
  char *v = od_xml_attr(n, name);
  gboolean r = v && !strcmp(v, val);
  g_free(v);
  return r;
}

static char *strip_quotes(char *s) {
  if (!s) return NULL;
  g_strstrip(s);
  gsize n = strlen(s);
  if (n >= 2 && (s[0] == '\'' || s[0] == '"') && s[n - 1] == s[0]) {
    memmove(s, s + 1, n - 2);
    s[n - 2] = 0;
  }
  return s;
}

static char *skey(const char *family, const char *name) { return g_strdup_printf("%s/%s", family, name); }

static void index_styles(GHashTable *idx, GHashTable *defaults, xmlNodePtr parent) {
  OD_XML_FOREACH(n, parent) {
    const char *ln = (const char *)n->name;
    char *name = NULL, *family = NULL;
    if (!strcmp(ln, "style")) {
      name = od_xml_attr(n, "name");
      family = od_xml_attr(n, "family");
    } else if (!strcmp(ln, "default-style")) {
      family = od_xml_attr(n, "family");
      if (defaults && family && !g_hash_table_contains(defaults, family)) g_hash_table_insert(defaults, family, n), family = NULL;
      g_free(family);
      continue;
    } else if (!strcmp(ln, "list-style")) {
      name = od_xml_attr(n, "name");
      family = g_strdup("list");
    } else if (!strcmp(ln, "table-template")) {
      name = od_xml_attr(n, "style-name");
      if (!name) name = od_xml_attr(n, "name");
      family = g_strdup("table-template");
    } else if (!strcmp(ln, "gradient") || !strcmp(ln, "fill-image") || !strcmp(ln, "stroke-dash") ||
               !strcmp(ln, "marker") || !strcmp(ln, "hatch") || !strcmp(ln, "opacity")) {
      name = od_xml_attr(n, "name");
      family = g_strdup(ln);
    }
    if (name && family) {
      char *k = skey(family, name);
      if (!g_hash_table_contains(idx, k)) g_hash_table_insert(idx, k, n);
      else g_free(k);
    }
    g_free(name);
    g_free(family);
  }
}

static xmlNodePtr lookup_in(GHashTable *t, const char *family, const char *name) {
  if (!t || !name) return NULL;
  char *k = skey(family, name);
  xmlNodePtr n = g_hash_table_lookup(t, k);
  g_free(k);
  return n;
}

static xmlNodePtr lookup_style(Odp *o, const char *family, const char *name, gboolean master) {
  xmlNodePtr n = lookup_in(master ? o->s_auto : o->c_auto, family, name);
  if (!n) n = lookup_in(o->common, family, name);
  if (!n && !master) n = lookup_in(o->s_auto, family, name);
  return n;
}

#define CHAIN_MAX 48
typedef struct {
  xmlNodePtr n[CHAIN_MAX];
  int len;
} Chain;

static void chain_push(Chain *c, xmlNodePtr n) {
  if (n && c->len < CHAIN_MAX) c->n[c->len++] = n;
}

static void chain_append(Chain *c, const Chain *more) {
  for (int i = 0; more && i < more->len; i++) chain_push(c, more->n[i]);
}

static void chain_add(Odp *o, Chain *c, const char *family, const char *name, gboolean master) {
  xmlNodePtr n = lookup_style(o, family, name, master);
  for (int guard = 0; n && guard < 16; guard++) {
    chain_push(c, n);
    char *parent = od_xml_attr(n, "parent-style-name");
    xmlNodePtr p = parent ? lookup_in(o->common, family, parent) : NULL;
    if (!p && parent) p = lookup_style(o, family, parent, master);
    g_free(parent);
    n = p;
  }
}

static void chain_add_attr(Odp *o, Chain *c, xmlNodePtr el, const char *attr, const char *family, gboolean master) {
  char *name = od_xml_attr(el, attr);
  if (name) chain_add(o, c, family, name, master);
  g_free(name);
}

static void chain_add_default(Odp *o, Chain *c, const char *family) {
  chain_push(c, g_hash_table_lookup(o->defaults, family));
}

static char *chain_get(const Chain *c, const char *elem, const char *attr) {
  for (int i = 0; c && i < c->len; i++) {
    OD_XML_FOREACH(p, c->n[i]) {
      if (elem && !od_xml_is(p, elem)) continue;
      char *v = od_xml_attr(p, attr);
      if (v) return v;
    }
  }
  return NULL;
}

static gboolean chain_has(const Chain *c, const char *elem, const char *attr) {
  char *v = chain_get(c, elem, attr);
  g_free(v);
  return v != NULL;
}

static double chain_len(const Chain *c, const char *elem, const char *attr, double def) {
  char *v = chain_get(c, elem, attr);
  double r = parse_len(v, def);
  g_free(v);
  return r;
}

static SlColor color_or(const char *s, SlColor def) {
  SlColor c;
  return sl_color_parse(s, &c) ? c : def;
}

static SlColor chain_color(const Chain *c, const char *elem, const char *attr, SlColor def) {
  char *v = chain_get(c, elem, attr);
  SlColor r = color_or(v, def);
  g_free(v);
  return r;
}

static char *media_load(Odp *o, const char *href) {
  if (!href || !*href || strstr(href, "://") || href[0] == '#') return NULL;
  while (g_str_has_prefix(href, "./")) href += 2;
  while (*href == '/') href++;
  if (g_str_has_prefix(href, "../")) return NULL;
  char *name = g_uri_unescape_string(href, NULL);
  if (!name) name = g_strdup(href);
  if (!sl_pres_media(o->pres, name)) {
    GBytes *b = o->flat ? g_hash_table_lookup(o->inlined, name) : od_zip_get(o->zip, name);
    if (b && o->flat) g_bytes_ref(b);
    if (!b) {
      g_free(name);
      return NULL;
    }
    sl_pres_add_media(o->pres, name, b);
    g_bytes_unref(b);
  }
  return name;
}

static char *media_from_attr(Odp *o, xmlNodePtr n) {
  char *href = od_xml_attr(n, "href");
  char *r = media_load(o, href);
  g_free(href);
  return r;
}

static void apply_alpha(SlFill *f, float a) {
  if (a >= 1) return;
  f->color.a *= a;
  for (int i = 0; i < f->n_stops; i++) f->stops[i].c.a *= a;
  if (f->type == SL_FILL_IMAGE) f->image_alpha *= a;
}

static void gradient_node(xmlNodePtr g, gboolean opacity, SlFill *f) {
  sl_fill_clear(f);
  f->type = SL_FILL_GRAD;
  GArray *st = g_array_new(FALSE, FALSE, sizeof(SlStop));
  char *v;
  OD_XML_FOREACH(c, g) {
    gboolean op = od_xml_is(c, "opacity-stop");
    if (!op && !od_xml_is(c, "gradient-stop")) continue;
    char *off = od_xml_attr(c, "offset"), *cv = od_xml_attr(c, op ? "stop-opacity" : "color-value");
    SlStop s = {off ? (float)CLAMP(g_ascii_strtod(off, NULL), 0, 1) : 0, sl_rgb(0)};
    if (op) {
      float a = cv ? (float)(strchr(cv, '%') ? parse_pct(cv, 1) : g_ascii_strtod(cv, NULL)) : 1;
      s.c = sl_rgba(a, a, a, 1);
    } else s.c = color_or(cv, sl_rgb(0));
    g_array_append_val(st, s);
    g_free(off);
    g_free(cv);
  }
  if (st->len < 2) {
    g_array_set_size(st, 0);
    SlStop a = {0, sl_rgb(0)}, b = {1, sl_rgb(0xffffff)};
    static const char *const ends[2] = {"start", "end"};
    for (int i = 0; i < 2; i++) {
      SlStop *t = i ? &b : &a;
      char *key = g_strconcat(ends[i], opacity ? "" : "-color", NULL);
      v = od_xml_attr(g, key);
      g_free(key);
      if (opacity) {
        float k = (float)CLAMP(parse_pct(v, 1), 0, 1);
        t->c = sl_rgba(k, k, k, 1);
      } else {
        t->c = color_or(v, t->c);
        char *ik = g_strconcat(ends[i], "-intensity", NULL), *iv = od_xml_attr(g, ik);
        float k = (float)parse_pct(iv, 1);
        t->c.r *= k;
        t->c.g *= k;
        t->c.b *= k;
        g_free(ik);
        g_free(iv);
      }
      g_free(v);
    }
    g_array_append_val(st, a);
    g_array_append_val(st, b);
  }
  v = od_xml_attr(g, "border");
  float border = (float)CLAMP(parse_pct(v, 0), 0, 0.99);
  g_free(v);
  v = od_xml_attr(g, "angle");
  double ang = 0;
  if (v) {
    char *e;
    ang = g_ascii_strtod(v, &e);
    if (!g_ascii_strncasecmp(e, "deg", 3)) ;
    else if (!g_ascii_strncasecmp(e, "rad", 3)) ang = ang * 180 / G_PI;
    else if (!g_ascii_strncasecmp(e, "grad", 4)) ang = ang * 0.9;
    else ang /= 10;
  }
  g_free(v);
  char *style = od_xml_attr(g, "style");
  f->angle = (float)fmod(90 - ang + 7200, 360);
  int n = st->len;
  const SlStop *in = &g_array_index(st, SlStop, 0);
  if (style && (!strcmp(style, "radial") || !strcmp(style, "ellipsoid") || !strcmp(style, "square") ||
                !strcmp(style, "rectangular"))) {
    f->radial = TRUE;
    f->radius = 1;
    v = od_xml_attr(g, "cx");
    f->off_x = (float)parse_pct(v, 0.5) - 0.5f;
    g_free(v);
    v = od_xml_attr(g, "cy");
    f->off_y = (float)parse_pct(v, 0.5) - 0.5f;
    g_free(v);
    f->n_stops = n;
    f->stops = g_new(SlStop, n);
    for (int i = 0; i < n; i++) f->stops[i] = (SlStop){(1 - in[n - 1 - i].pos) * (1 - border), in[n - 1 - i].c};
  } else if (style && !strcmp(style, "axial")) {
    f->n_stops = 2 * n;
    f->stops = g_new(SlStop, 2 * n);
    for (int i = 0; i < n; i++) {
      float p = (border + in[i].pos * (1 - border)) / 2;
      f->stops[i] = (SlStop){p, in[i].c};
      f->stops[2 * n - 1 - i] = (SlStop){1 - p, in[i].c};
    }
  } else {
    f->n_stops = n;
    f->stops = g_new(SlStop, n);
    for (int i = 0; i < n; i++) f->stops[i] = (SlStop){border + in[i].pos * (1 - border), in[i].c};
  }
  g_free(style);
  g_array_free(st, TRUE);
  f->color = f->stops[0].c;
}

static SlColor stop_at(const SlFill *f, float pos) {
  if (f->type != SL_FILL_GRAD || !f->n_stops) return f->color;
  if (pos <= f->stops[0].pos) return f->stops[0].c;
  for (int i = 1; i < f->n_stops; i++) {
    const SlStop *a = &f->stops[i - 1], *b = &f->stops[i];
    if (pos > b->pos) continue;
    float k = b->pos > a->pos ? (pos - a->pos) / (b->pos - a->pos) : 1;
    return sl_rgba(a->c.r + (b->c.r - a->c.r) * k, a->c.g + (b->c.g - a->c.g) * k, a->c.b + (b->c.b - a->c.b) * k,
                   a->c.a + (b->c.a - a->c.a) * k);
  }
  return f->stops[f->n_stops - 1].c;
}

static void apply_opacity(SlFill *f, xmlNodePtr node) {
  SlFill op = {0};
  gradient_node(node, TRUE, &op);
  float mean = 0;
  for (int i = 0; i < op.n_stops; i++) mean += op.stops[i].c.r / op.n_stops;
  gboolean same = f->type == SL_FILL_GRAD && f->radial == op.radial && (f->radial || fabsf(f->angle - op.angle) < 1);
  if (f->type == SL_FILL_IMAGE || (f->type == SL_FILL_GRAD && !same)) apply_alpha(f, mean);
  else if (f->type != SL_FILL_NONE) {
    int n = op.n_stops + (f->type == SL_FILL_GRAD ? f->n_stops : 0);
    SlStop *st = g_new(SlStop, n);
    int k = 0;
    for (int i = 0; i < op.n_stops; i++) st[k++].pos = op.stops[i].pos;
    for (int i = 0; k < n; i++) st[k++].pos = f->stops[i].pos;
    for (int i = 1; i < n; i++)
      for (int m = i; m > 0 && st[m].pos < st[m - 1].pos; m--) { SlStop t = st[m]; st[m] = st[m - 1]; st[m - 1] = t; }
    for (int i = 0; i < n; i++) {
      st[i].c = stop_at(f, st[i].pos);
      st[i].c.a *= stop_at(&op, st[i].pos).r;
    }
    SlColor base = f->color;
    sl_fill_clear(f);
    *f = op;
    op.stops = NULL;
    g_free(f->stops);
    f->stops = st;
    f->n_stops = n;
    f->color = base;
  }
  sl_fill_clear(&op);
}

static gboolean parse_fill(Odp *o, const Chain *c, const char *elem, gboolean master, SlFill *f) {
  char *kind = chain_get(c, elem, "fill");
  if (!kind) return FALSE;
  sl_fill_clear(f);
  if (!strcmp(kind, "solid")) {
    sl_fill_solid(f, chain_color(c, elem, "fill-color", sl_rgb(0x729fcf)));
  } else if (!strcmp(kind, "gradient")) {
    char *name = chain_get(c, elem, "fill-gradient-name");
    xmlNodePtr g = name ? lookup_style(o, "gradient", name, master) : NULL;
    if (g) gradient_node(g, FALSE, f);
    else sl_fill_solid(f, chain_color(c, elem, "fill-color", sl_rgb(0x729fcf)));
    g_free(name);
  } else if (!strcmp(kind, "bitmap")) {
    char *name = chain_get(c, elem, "fill-image-name");
    xmlNodePtr img = lookup_style(o, "fill-image", name, master);
    char *part = img ? media_from_attr(o, img) : NULL;
    if (part) {
      f->type = SL_FILL_IMAGE;
      f->image = part;
      f->image_alpha = 1;
      char *rep = chain_get(c, elem, "repeat");
      f->tile = !rep || strcmp(rep, "stretch");
      f->tile_once = rep && !strcmp(rep, "no-repeat");
      g_free(rep);
      static const char *const dims[2] = {"fill-image-width", "fill-image-height"};
      for (int i = 0; i < 2; i++) {
        char *d = chain_get(c, elem, dims[i]);
        float v = !d ? 0 : strchr(d, '%') ? (float)-parse_pct(d, 0) : (float)parse_len(d, 0);
        if (i) f->tile_h = v;
        else f->tile_w = v;
        g_free(d);
      }
      char *ref = chain_get(c, elem, "fill-image-ref-point");
      f->tile_ax = ref && strstr(ref, "left") ? 0 : ref && strstr(ref, "right") ? 2 : 1;
      f->tile_ay = ref && strstr(ref, "top") ? 0 : ref && strstr(ref, "bottom") ? 2 : 1;
      g_free(ref);
    } else sl_fill_solid(f, chain_color(c, elem, "fill-color", sl_rgb(0xffffff)));
    g_free(name);
  } else if (!strcmp(kind, "hatch")) {
    char *solid = chain_get(c, elem, "fill-hatch-solid");
    if (solid && !strcmp(solid, "true")) sl_fill_solid(f, chain_color(c, elem, "fill-color", sl_rgb(0xffffff)));
    else {
      char *name = chain_get(c, elem, "fill-hatch-name");
      xmlNodePtr h = lookup_style(o, "hatch", name, master);
      char *col = od_xml_attr(h, "color");
      SlColor hc = color_or(col, sl_rgb(0));
      hc.a = 0.25f;
      sl_fill_solid(f, hc);
      g_free(col);
      g_free(name);
    }
    g_free(solid);
  }
  g_free(kind);
  char *on = chain_get(c, elem, "opacity-name");
  xmlNodePtr onode = on && *on ? lookup_style(o, "opacity", on, master) : NULL;
  g_free(on);
  if (onode) {
    apply_opacity(f, onode);
    return TRUE;
  }
  char *op = chain_get(c, elem, "opacity");
  if (op) apply_alpha(f, (float)CLAMP(parse_pct(op, 1), 0, 1));
  g_free(op);
  return TRUE;
}

static SlArrow marker_arrow(Odp *o, const char *name, gboolean master) {
  if (!name || !*name) return SL_ARROW_NONE;
  xmlNodePtr m = lookup_style(o, "marker", name, master);
  char *dn = m ? od_xml_attr(m, "display-name") : NULL;
  const char *s = dn ? dn : name;
  SlArrow a = SL_ARROW_TRIANGLE;
  if (strstr(s, "ircle") || strstr(s, "val")) a = SL_ARROW_OVAL;
  else if (strstr(s, "quare") || strstr(s, "iamond")) a = SL_ARROW_DIAMOND;
  else if (strstr(s, "Line") || strstr(s, "pen")) a = SL_ARROW_OPEN;
  g_free(dn);
  return a;
}

static void parse_line(Odp *o, const Chain *c, gboolean master, gboolean def_stroke, SlColor def_color,
                       gboolean is_line, SlLine *l) {
  const char *E = "graphic-properties";
  char *kind = chain_get(c, E, "stroke");
  gboolean on = kind ? strcmp(kind, "none") != 0 : def_stroke;
  sl_fill_clear(&l->fill);
  l->width = 0;
  if (on) {
    sl_fill_solid(&l->fill, chain_color(c, E, "stroke-color", def_color));
    char *op = chain_get(c, E, "stroke-opacity");
    if (op) l->fill.color.a *= (float)CLAMP(parse_pct(op, 1), 0, 1);
    g_free(op);
    l->width = (float)chain_len(c, E, "stroke-width", 0);
    if (l->width <= 0) l->width = 0.75f;
    if (kind && !strcmp(kind, "dash")) {
      l->dash = 1;
      char *dn = chain_get(c, E, "stroke-dash");
      xmlNodePtr d = lookup_style(o, "stroke-dash", dn, master);
      if (d) {
        char *d2 = od_xml_attr(d, "dots2"), *len1 = od_xml_attr(d, "dots1-length");
        gboolean short1 = !len1 || (strchr(len1, '%') ? parse_pct(len1, 1) <= 1.5 : parse_len(len1, 0) <= l->width * 1.5);
        if (d2) l->dash = 3;
        else if (short1) l->dash = 2;
        g_free(d2), g_free(len1);
      }
      g_free(dn);
    }
    if (is_line) {
      char *ms = chain_get(c, E, "marker-start"), *me = chain_get(c, E, "marker-end");
      l->head = marker_arrow(o, ms, master);
      l->tail = marker_arrow(o, me, master);
      double ws = chain_len(c, E, "marker-start-width", 0), we = chain_len(c, E, "marker-end-width", 0);
      double lw = MAX(l->width, 1);
      l->head_size = ws <= 0 ? 1 : ws < lw * 3 ? 0 : ws < lw * 5 ? 1 : 2;
      l->tail_size = we <= 0 ? 1 : we < lw * 3 ? 0 : we < lw * 5 ? 1 : 2;
      g_free(ms), g_free(me);
    }
  }
  g_free(kind);
}

typedef struct { double a, b, c, d, e, f; } Mat;

static Mat mat_mul(Mat m, Mat n) {
  return (Mat){m.a * n.a + m.c * n.b, m.b * n.a + m.d * n.b, m.a * n.c + m.c * n.d,
               m.b * n.c + m.d * n.d, m.a * n.e + m.c * n.f + m.e, m.b * n.e + m.d * n.f + m.f};
}

static void mat_apply(const Mat *m, double x, double y, double *ox, double *oy) {
  *ox = m->a * x + m->c * y + m->e;
  *oy = m->b * x + m->d * y + m->f;
}

static gboolean parse_transform(const char *s, Mat *out) {
  Mat m = {1, 0, 0, 1, 0, 0};
  if (!s) return FALSE;
  gboolean any = FALSE;
  while (*s) {
    while (*s == ' ' || *s == ',') s++;
    const char *name = s;
    while (*s && *s != '(' && *s != ' ') s++;
    gsize nlen = s - name;
    while (*s == ' ') s++;
    if (*s != '(') break;
    s++;
    double v[6] = {0};
    int n = 0;
    while (*s && *s != ')') {
      while (*s == ' ' || *s == ',') s++;
      if (*s == ')') break;
      const char *e;
      double x = parse_len_end(s, NAN, &e);
      if (e == s) { s++; continue; }
      if (n < 6) v[n++] = x;
      s = e;
    }
    if (*s == ')') s++;
    Mat op = {1, 0, 0, 1, 0, 0};
    if (nlen == 6 && !strncmp(name, "rotate", 6)) op = (Mat){cos(v[0]), -sin(v[0]), sin(v[0]), cos(v[0]), 0, 0};
    else if (nlen == 9 && !strncmp(name, "translate", 9)) op.e = v[0], op.f = n > 1 ? v[1] : 0;
    else if (nlen == 5 && !strncmp(name, "scale", 5)) op.a = v[0], op.d = n > 1 ? v[1] : v[0];
    else if (nlen == 5 && !strncmp(name, "skewX", 5)) op.c = tan(v[0]);
    else if (nlen == 5 && !strncmp(name, "skewY", 5)) op.b = tan(v[0]);
    else if (nlen == 6 && !strncmp(name, "matrix", 6) && n == 6) op = (Mat){v[0], v[1], v[2], v[3], v[4], v[5]};
    else continue;
    m = mat_mul(op, m);
    any = TRUE;
  }
  *out = m;
  return any;
}

static void read_box(xmlNodePtr n, SlShape *sh) {
  double x = attr_len(n, "x", 0), y = attr_len(n, "y", 0);
  double w = attr_len(n, "width", 0), h = attr_len(n, "height", 0);
  char *tr = od_xml_attr(n, "transform");
  Mat m;
  if (parse_transform(tr, &m)) {
    double cx, cy;
    mat_apply(&m, w / 2, h / 2, &cx, &cy);
    cx += x, cy += y;
    double sx = hypot(m.a, m.b), sy = hypot(m.c, m.d);
    w *= sx, h *= sy;
    double rot = atan2(m.b, m.a) * 180 / G_PI;
    if (m.a * m.d - m.b * m.c < 0) sh->flip_v = !sh->flip_v;
    rot = fmod(rot + 360, 360);
    if (rot > 359.99 || rot < 0.01) rot = 0;
    sh->rot = rot;
    x = cx - w / 2, y = cy - h / 2;
  }
  g_free(tr);
  sh->x = x, sh->y = y, sh->w = MAX(w, 0), sh->h = MAX(h, 0);
}

static void path_add(SlPath *p, SlPathOp op, const double *v, int n) {
  p->cmds = g_renew(SlPathCmd, p->cmds, p->n_cmds + 1);
  SlPathCmd *c = &p->cmds[p->n_cmds++];
  memset(c, 0, sizeof *c);
  c->op = op;
  for (int i = 0; i < n; i++) c->p[i] = (float)v[i];
}

static gboolean path_num(const char **s, double *v) {
  while (**s == ' ' || **s == ',' || **s == '\n' || **s == '\t' || **s == '\r') (*s)++;
  char *e;
  *v = g_ascii_strtod(*s, &e);
  if (e == *s) return FALSE;
  *s = e;
  return TRUE;
}

static gboolean parse_svg_path(const char *s, double ox, double oy, gboolean enhanced, SlPath *p) {
  double cx = 0, cy = 0, sx = 0, sy = 0, lcx = 0, lcy = 0;
  char cmd = 0, prev = 0;
  if (!s) return FALSE;
  while (*s) {
    while (*s == ' ' || *s == ',' || *s == '\n' || *s == '\t' || *s == '\r') s++;
    if (!*s) break;
    if (g_ascii_isalpha(*s)) cmd = *s++;
    else if (!cmd) return FALSE;
    if (enhanced && (*s == '?' || *s == '$')) return FALSE;
    gboolean rel = !enhanced && g_ascii_islower(cmd);
    char C = g_ascii_toupper(cmd);
    double v[7];
    double bx = rel ? cx : 0, by = rel ? cy : 0;
    if (C == 'Z') {
      path_add(p, SL_PATH_CLOSE, NULL, 0);
      cx = sx, cy = sy;
      cmd = 0;
      prev = 'Z';
      continue;
    }
    if (enhanced && (C == 'N' || C == 'F' || C == 'S')) {
      if (C == 'F') p->fill = FALSE;
      if (C == 'S') p->stroke = FALSE;
      cmd = 0;
      continue;
    }
    int need = C == 'M' || C == 'L' || C == 'T' ? 2 : C == 'H' || C == 'V' ? 1 : C == 'C' ? 6 : C == 'S' || C == 'Q' ? 4 : C == 'A' ? 7 : -1;
    if (enhanced && C != 'M' && C != 'L' && C != 'C' && C != 'Q') return FALSE;
    if (need < 0) return FALSE;
    for (int i = 0; i < need; i++)
      if (!path_num(&s, &v[i])) return i == 0 && p->n_cmds > 0 ? TRUE : FALSE;
    double pt[6];
    switch (C) {
      case 'M':
        cx = sx = v[0] + bx, cy = sy = v[1] + by;
        pt[0] = cx - ox, pt[1] = cy - oy;
        path_add(p, SL_PATH_MOVE, pt, 2);
        cmd = rel ? 'l' : 'L';
        break;
      case 'L': case 'H': case 'V': case 'T': case 'A':
        if (C == 'H') cx = v[0] + bx;
        else if (C == 'V') cy = v[0] + by;
        else if (C == 'A') cx = v[5] + bx, cy = v[6] + by;
        else cx = v[0] + bx, cy = v[1] + by;
        pt[0] = cx - ox, pt[1] = cy - oy;
        path_add(p, SL_PATH_LINE, pt, 2);
        break;
      case 'C': case 'S': {
        double x1, y1;
        int k = 0;
        if (C == 'C') x1 = v[0] + bx, y1 = v[1] + by, k = 2;
        else if (prev == 'C' || prev == 'S') x1 = 2 * cx - lcx, y1 = 2 * cy - lcy;
        else x1 = cx, y1 = cy;
        double x2 = v[k] + bx, y2 = v[k + 1] + by, x3 = v[k + 2] + bx, y3 = v[k + 3] + by;
        double q[6] = {x1 - ox, y1 - oy, x2 - ox, y2 - oy, x3 - ox, y3 - oy};
        path_add(p, SL_PATH_CUBIC, q, 6);
        lcx = x2, lcy = y2, cx = x3, cy = y3;
        break;
      }
      case 'Q': {
        double q[4] = {v[0] + bx - ox, v[1] + by - oy, v[2] + bx - ox, v[3] + by - oy};
        path_add(p, SL_PATH_QUAD, q, 4);
        cx = v[2] + bx, cy = v[3] + by;
        break;
      }
    }
    prev = C;
  }
  return p->n_cmds > 0;
}

static gboolean read_viewbox(xmlNodePtr n, double *vb) {
  char *v = od_xml_attr(n, "viewBox");
  int k = 0;
  if (v) {
    const char *s = v;
    while (k < 4 && path_num(&s, &vb[k])) k++;
  }
  g_free(v);
  return k == 4 && vb[2] > 0 && vb[3] > 0;
}

static SlGeom *geom_single(SlPath *p) {
  SlGeom *g = g_new0(SlGeom, 1);
  g->n_paths = 1;
  g->paths = g_new(SlPath, 1);
  g->paths[0] = *p;
  return g;
}

typedef enum { CLS_NONE, CLS_TITLE, CLS_SUBTITLE, CLS_OUTLINE, CLS_NOTES, CLS_OTHER } Cls;

typedef struct {
  Odp *o;
  gboolean master;
  Chain gch;
  Chain pch;
  Cls cls;
  char *outline_base;
  SlAlign def_align;
  gboolean def_align_set;
  SlText *t;
} TCtx;

typedef struct {
  float size;
  gboolean bold, italic, underline, strike;
  int baseline;
  SlColor color;
  char *font;
  const char *link;
} Rs;

static float default_size(const TCtx *c, int level) {
  switch (c->cls) {
    case CLS_TITLE: return 44;
    case CLS_SUBTITLE: return 32;
    case CLS_OUTLINE: return level == 0 ? 32 : level == 1 ? 28 : level == 2 ? 24 : 20;
    case CLS_NOTES: return 20;
    default: return 18;
  }
}

static char *font_family(Odp *o, const char *name) {
  const char *f = g_hash_table_lookup(o->fonts, name);
  return g_strdup(f ? f : name);
}

static void resolve_run(TCtx *c, const Chain *ch, int level, Rs *r) {
  const char *E = "text-properties";
  memset(r, 0, sizeof *r);
  double mult = 1, size = 0;
  for (int i = 0; i < ch->len && size <= 0; i++) {
    OD_XML_FOREACH(p, ch->n[i]) {
      if (!od_xml_is(p, E)) continue;
      char *v = od_xml_attr(p, "font-size");
      if (v) {
        if (strchr(v, '%')) mult *= parse_pct(v, 1);
        else size = parse_len(v, 0);
      }
      g_free(v);
      if (size > 0) break;
    }
  }
  if (size <= 0) size = default_size(c, level);
  r->size = (float)(size * mult);
  char *v = chain_get(ch, E, "font-weight");
  r->bold = v && (!strcmp(v, "bold") || atoi(v) >= 600);
  g_free(v);
  v = chain_get(ch, E, "font-style");
  r->italic = v && (!strcmp(v, "italic") || !strcmp(v, "oblique"));
  g_free(v);
  v = chain_get(ch, E, "text-underline-style");
  r->underline = v && strcmp(v, "none");
  g_free(v);
  v = chain_get(ch, E, "text-line-through-style");
  r->strike = v && strcmp(v, "none");
  g_free(v);
  v = chain_get(ch, E, "text-position");
  if (v) {
    if (g_str_has_prefix(v, "super")) r->baseline = 30;
    else if (g_str_has_prefix(v, "sub")) r->baseline = -25;
    else r->baseline = (int)g_ascii_strtod(v, NULL);
    if (r->baseline) r->size *= 0.66f;
  }
  g_free(v);
  r->color = chain_color(ch, E, "color", sl_rgb(0));
  for (int i = 0; i < ch->len && !r->font; i++) {
    OD_XML_FOREACH(p, ch->n[i]) {
      if (!od_xml_is(p, E)) continue;
      char *fn = od_xml_attr(p, "font-name");
      if (fn) r->font = font_family(c->o, fn);
      else r->font = strip_quotes(od_xml_attr(p, "font-family"));
      g_free(fn);
      if (r->font) break;
    }
  }
}

static gboolean rs_same(const SlRun *run, const Rs *r) {
  return run->kind == SL_RUN_TEXT && run->size == r->size && run->bold == r->bold && run->italic == r->italic &&
         run->underline == r->underline && run->strike == r->strike && run->baseline == r->baseline &&
         !memcmp(&run->color, &r->color, sizeof r->color) && !g_strcmp0(run->font, r->font) &&
         !g_strcmp0(run->link, r->link);
}

static SlRun *add_run(SlPara *p, const Rs *r, SlRunKind kind, const char *text) {
  SlRun *run = sl_para_add_run(p, text);
  run->kind = kind;
  run->size = r->size;
  run->bold = r->bold, run->italic = r->italic, run->underline = r->underline, run->strike = r->strike;
  run->baseline = r->baseline;
  run->color = r->color;
  run->font = g_strdup(r->font);
  run->link = g_strdup(r->link);
  return run;
}

static void append_text(SlPara *p, const Rs *r, const char *text) {
  if (!*text) return;
  if (p->n_runs && rs_same(&p->runs[p->n_runs - 1], r)) {
    SlRun *run = &p->runs[p->n_runs - 1];
    char *t = g_strconcat(run->text, text, NULL);
    g_free(run->text);
    run->text = t;
  } else add_run(p, r, SL_RUN_TEXT, text);
}

typedef struct {
  TCtx *c;
  SlPara *p;
  int level;
  gboolean space;
} Inline;

static char *odf_action(const char *href);

static void walk_inline(Inline *in, xmlNodePtr parent, const Chain *base, const char *link) {
  Rs rs;
  resolve_run(in->c, base, in->level, &rs);
  rs.link = link;
  for (xmlNodePtr n = parent->children; n; n = n->next) {
    if (n->type == XML_TEXT_NODE || n->type == XML_CDATA_SECTION_NODE) {
      const char *s = (const char *)n->content;
      GString *out = g_string_new(NULL);
      for (; s && *s; s++) {
        if (*s == ' ' || *s == '\n' || *s == '\t' || *s == '\r') {
          if (!in->space) g_string_append_c(out, ' ');
          in->space = TRUE;
        } else {
          g_string_append_c(out, *s);
          in->space = FALSE;
        }
      }
      append_text(in->p, &rs, out->str);
      g_string_free(out, TRUE);
      continue;
    }
    if (n->type != XML_ELEMENT_NODE) continue;
    const char *ln = (const char *)n->name;
    if (!strcmp(ln, "span")) {
      Chain ch = {0};
      chain_add_attr(in->c->o, &ch, n, "style-name", "text", in->c->master);
      chain_append(&ch, base);
      walk_inline(in, n, &ch, link);
    } else if (!strcmp(ln, "a")) {
      char *h = od_xml_attr(n, "href"), *href = odf_action(h);
      g_free(h);
      Chain ch = {0};
      chain_add_attr(in->c->o, &ch, n, "style-name", "text", in->c->master);
      chain_append(&ch, base);
      walk_inline(in, n, &ch, href ? href : link);
      g_free(href);
    } else if (!strcmp(ln, "s")) {
      char *cnt = od_xml_attr(n, "c");
      int k = cnt ? CLAMP(atoi(cnt), 1, 1000) : 1;
      g_free(cnt);
      char *sp = g_strnfill(k, ' ');
      append_text(in->p, &rs, sp);
      g_free(sp);
      in->space = FALSE;
    } else if (!strcmp(ln, "tab")) {
      append_text(in->p, &rs, "\t");
      in->space = FALSE;
    } else if (!strcmp(ln, "line-break")) {
      add_run(in->p, &rs, SL_RUN_BREAK, "");
      in->space = TRUE;
    } else if (!strcmp(ln, "page-number")) {
      char *t = od_xml_text(n);
      add_run(in->p, &rs, SL_RUN_FIELD_SLIDENUM, t && *t ? t : "#");
      g_free(t);
      in->space = FALSE;
    } else if (!strcmp(ln, "date") || !strcmp(ln, "time") || !strcmp(ln, "title") || !strcmp(ln, "page-count") ||
               !strcmp(ln, "file-name") || !strcmp(ln, "author-name") || !strcmp(ln, "sender-name") ||
               !strcmp(ln, "chapter") || !strcmp(ln, "subject")) {
      char *t = od_xml_text(n);
      if (t && *t) add_run(in->p, &rs, SL_RUN_FIELD, t);
      g_free(t);
      in->space = FALSE;
    } else if (!strcmp(ln, "note") || !strcmp(ln, "annotation") || !strcmp(ln, "bookmark") ||
               !strcmp(ln, "bookmark-start") || !strcmp(ln, "bookmark-end") || !strcmp(ln, "soft-page-break")) {
      continue;
    } else walk_inline(in, n, base, link);
  }
  g_free(rs.font);
}

static void level_pres_chain(TCtx *c, int level, Chain *out) {
  if (level > 0 && c->outline_base) {
    char *name = g_strdup_printf("%s%d", c->outline_base, MIN(level + 1, 9));
    Chain lc = {0};
    chain_add(c->o, &lc, "presentation", name, c->master);
    g_free(name);
    if (lc.len) {
      chain_append(out, &lc);
      return;
    }
  }
  chain_append(out, &c->pch);
}

static void shape_chain(TCtx *c, int level, Chain *out) {
  chain_append(out, &c->gch);
  level_pres_chain(c, level, out);
  chain_add_default(c->o, out, "graphic");
  chain_add_default(c->o, out, "presentation");
}

static xmlNodePtr list_level_node(xmlNodePtr list_style, int level) {
  xmlNodePtr best = NULL;
  OD_XML_FOREACH(l, list_style) {
    if (!g_str_has_prefix((const char *)l->name, "list-level-style")) continue;
    char *lv = od_xml_attr(l, "level");
    int k = lv ? atoi(lv) : 1;
    g_free(lv);
    if (k == level + 1) return l;
    if (k <= level + 1) best = l;
  }
  return best;
}

static xmlNodePtr find_list_level(TCtx *c, xmlNodePtr list_style, int level) {
  if (list_style) {
    xmlNodePtr l = list_level_node(list_style, level);
    if (l) return l;
  }
  Chain pc = {0};
  level_pres_chain(c, level, &pc);
  chain_append(&pc, &c->gch);
  for (int i = 0; i < pc.len; i++) {
    xmlNodePtr gp = od_xml_child(pc.n[i], "graphic-properties");
    xmlNodePtr ls = gp ? od_xml_child(gp, "list-style") : NULL;
    xmlNodePtr l = ls ? list_level_node(ls, level) : NULL;
    if (l) return l;
  }
  return NULL;
}

static int num_scheme(const char *fmt, const char *prefix, const char *suffix) {
  gboolean paren = suffix && strchr(suffix, ')');
  gboolean parens = paren && prefix && strchr(prefix, '(');
  if (!fmt || !strcmp(fmt, "1"))
    return parens ? SL_NUM_ARABIC_PARENS : paren ? SL_NUM_ARABIC_PAREN_R : suffix && *suffix == '.' ? SL_NUM_ARABIC_PERIOD : SL_NUM_ARABIC_PLAIN;
  if (!strcmp(fmt, "a")) return paren ? SL_NUM_ALPHA_LC_PAREN_R : SL_NUM_ALPHA_LC_PERIOD;
  if (!strcmp(fmt, "A")) return paren ? SL_NUM_ALPHA_UC_PAREN_R : SL_NUM_ALPHA_UC_PERIOD;
  if (!strcmp(fmt, "i")) return SL_NUM_ROMAN_LC_PERIOD;
  if (!strcmp(fmt, "I")) return SL_NUM_ROMAN_UC_PERIOD;
  return SL_NUM_ARABIC_PERIOD;
}

static gboolean apply_list_level(Odp *o, xmlNodePtr l, SlPara *p, gboolean bullet, float *mar, float *ind) {
  const char *ln = (const char *)l->name;
  if (bullet) {
    if (!strcmp(ln, "list-level-style-number")) {
      char *fmt = od_xml_attr(l, "num-format"), *pre = od_xml_attr(l, "num-prefix"), *suf = od_xml_attr(l, "num-suffix");
      char *start = od_xml_attr(l, "start-value");
      if (fmt && !*fmt) p->bullet = SL_BULLET_NONE;
      else {
        p->bullet = SL_BULLET_NUM;
        p->bu_scheme = num_scheme(fmt, pre, suf);
        p->bu_start = start ? MAX(atoi(start), 1) : 1;
      }
      g_free(fmt), g_free(pre), g_free(suf), g_free(start);
    } else {
      char *ch = od_xml_attr(l, "bullet-char");
      p->bullet = SL_BULLET_CHAR;
      p->bu_char = g_strdup(ch && *ch && strcmp(ln, "list-level-style-image") ? ch : "•");
      g_free(ch);
    }
    char *rel = od_xml_attr(l, "bullet-relative-size");
    if (rel) p->bu_size = (float)CLAMP(parse_pct(rel, 1), 0.25, 4);
    g_free(rel);
    xmlNodePtr tp = od_xml_child(l, "text-properties");
    if (tp) {
      char *col = od_xml_attr(tp, "color"), *win = od_xml_attr(tp, "use-window-font-color");
      if (col && !(win && !strcmp(win, "true")) && sl_color_parse(col, &p->bu_color)) p->bu_has_color = TRUE;
      char *fs = od_xml_attr(tp, "font-size");
      if (fs && strchr(fs, '%')) p->bu_size = (float)CLAMP(parse_pct(fs, 1), 0.25, 4);
      char *fn = od_xml_attr(tp, "font-name");
      char *ff = fn ? font_family(o, fn) : strip_quotes(od_xml_attr(tp, "font-family"));
      if (ff && !g_strrstr(ff, "Symbol") && !g_str_has_prefix(ff, "Wingdings") && p->bullet == SL_BULLET_CHAR)
        p->bu_font = g_strdup(ff);
      g_free(col), g_free(win), g_free(fs), g_free(fn), g_free(ff);
    }
  }
  xmlNodePtr lp = od_xml_child(l, "list-level-properties");
  if (!lp) return FALSE;
  xmlNodePtr la = od_xml_child(lp, "list-level-label-alignment");
  char *mode = od_xml_attr(lp, "list-level-position-and-space-mode");
  gboolean label = mode && !strcmp(mode, "label-alignment") && la;
  g_free(mode);
  if (label) {
    *mar = (float)attr_len(la, "margin-left", 0);
    *ind = (float)attr_len(la, "text-indent", 0);
    return TRUE;
  }
  char *sb = od_xml_attr(lp, "space-before"), *mw = od_xml_attr(lp, "min-label-width");
  gboolean any = sb || mw;
  double before = parse_len(sb, 0), width = parse_len(mw, 0);
  g_free(sb), g_free(mw);
  if (!any) return FALSE;
  *mar = (float)(before + width);
  *ind = (float)-width;
  return TRUE;
}

static void add_para(TCtx *c, xmlNodePtr pn, int level, xmlNodePtr list_style, gboolean in_list, gboolean bullet) {
  Odp *o = c->o;
  SlPara *p = sl_text_add_para(c->t);
  p->level = level;
  Chain sc = {0}, pc = {0};
  shape_chain(c, level, &sc);
  chain_add_attr(o, &pc, pn, "style-name", "paragraph", c->master);
  chain_add_attr(o, &pc, pn, "cond-style-name", "paragraph", c->master);
  chain_append(&pc, &sc);

  const char *E = "paragraph-properties";
  Chain ac = pc;
  while (ac.len && od_xml_is(ac.n[ac.len - 1], "default-style")) ac.len--;
  char *al = chain_get(&ac, E, "text-align");
  if (!al) p->align = c->def_align;
  else if (!strcmp(al, "center")) p->align = SL_ALIGN_CENTER;
  else if (!strcmp(al, "end") || !strcmp(al, "right")) p->align = SL_ALIGN_RIGHT;
  else if (!strcmp(al, "justify")) p->align = SL_ALIGN_JUSTIFY;
  else p->align = SL_ALIGN_LEFT;
  g_free(al);
  p->spc_bef = (float)chain_len(&pc, E, "margin-top", 0);
  p->spc_aft = (float)chain_len(&pc, E, "margin-bottom", 0);
  char *lh = chain_get(&pc, E, "line-height");
  if (lh && strchr(lh, '%')) p->line_pct = (float)parse_pct(lh, 1);
  else if (lh && strcmp(lh, "normal")) p->line_pts = (float)parse_len(lh, 0);
  g_free(lh);

  float mar = (float)chain_len(&pc, E, "margin-left", 0), ind = (float)chain_len(&pc, E, "text-indent", 0);
  gboolean para_ind = mar != 0 || ind != 0;
  if (in_list) {
    xmlNodePtr l = find_list_level(c, list_style, level);
    float lm = 0, li = 0;
    gboolean lv_ind = FALSE;
    if (l) lv_ind = apply_list_level(o, l, p, bullet, &lm, &li);
    else if (bullet) {
      p->bullet = SL_BULLET_CHAR;
      p->bu_char = g_strdup("•");
    }
    if (!para_ind) {
      if (lv_ind) mar = lm, ind = li;
      else mar = level * 27.f + 22.f, ind = -22.f;
    }
    if (!bullet && ind < 0) ind = 0;
  }
  p->mar_l = MAX(mar, 0);
  p->indent = ind;

  Inline in = {c, p, level, TRUE};
  walk_inline(&in, pn, &pc, NULL);
  if (p->n_runs) {
    SlRun *r = &p->runs[p->n_runs - 1];
    if (r->kind == SL_RUN_TEXT) {
      gsize n = strlen(r->text);
      if (n && r->text[n - 1] == ' ' && in.space) r->text[n - 1] = 0;
    }
  }
  Rs rs;
  resolve_run(c, &pc, level, &rs);
  p->end_size = rs.size;
  g_free(rs.font);
  gboolean has_text = FALSE;
  for (int i = 0; i < p->n_runs; i++) if (p->runs[i].text && p->runs[i].text[0]) has_text = TRUE;
  if (!has_text) p->bullet = SL_BULLET_NONE;
}

static void walk_list(TCtx *c, xmlNodePtr list, int level, xmlNodePtr list_style) {
  char *sn = od_xml_attr(list, "style-name");
  if (sn) {
    xmlNodePtr ls = lookup_style(c->o, "list", sn, c->master);
    if (ls) list_style = ls;
  }
  g_free(sn);
  OD_XML_FOREACH(item, list) {
    gboolean header = od_xml_is(item, "list-header");
    if (!header && !od_xml_is(item, "list-item")) continue;
    gboolean first = TRUE;
    OD_XML_FOREACH(ch, item) {
      if (od_xml_is(ch, "p") || od_xml_is(ch, "h")) {
        add_para(c, ch, level, list_style, TRUE, first && !header);
        first = FALSE;
      } else if (od_xml_is(ch, "list")) {
        walk_list(c, ch, MIN(level + 1, 8), list_style);
        first = FALSE;
      }
    }
  }
}

static void walk_body(TCtx *c, xmlNodePtr parent) {
  OD_XML_FOREACH(ch, parent) {
    if (od_xml_is(ch, "p") || od_xml_is(ch, "h")) add_para(c, ch, 0, NULL, FALSE, FALSE);
    else if (od_xml_is(ch, "list")) walk_list(c, ch, 0, NULL);
    else if (od_xml_is(ch, "section")) walk_body(c, ch);
  }
}

static Cls cls_of(const char *s) {
  if (!s) return CLS_NONE;
  if (!strcmp(s, "title")) return CLS_TITLE;
  if (!strcmp(s, "subtitle")) return CLS_SUBTITLE;
  if (!strcmp(s, "outline")) return CLS_OUTLINE;
  if (!strcmp(s, "notes")) return CLS_NOTES;
  return CLS_OTHER;
}

static char *attr_ns(xmlNodePtr n, const char *name, const char *ns) {
  for (xmlAttrPtr a = n ? n->properties : NULL; a; a = a->next) {
    if (strcmp((const char *)a->name, name) || !a->ns || !a->ns->href) continue;
    if (strstr((const char *)a->ns->href, ns)) {
      xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
      char *r = g_strdup((const char *)v);
      xmlFree(v);
      return r;
    }
  }
  return NULL;
}

static char *draw_style_name(xmlNodePtr n) { return attr_ns(n, "style-name", ":drawing:"); }

static void tctx_init(TCtx *c, Odp *o, xmlNodePtr shape, gboolean master) {
  memset(c, 0, sizeof *c);
  c->o = o;
  c->master = master;
  char *gs = draw_style_name(shape);
  if (gs) chain_add(o, &c->gch, "graphic", gs, master);
  g_free(gs);
  char *cls = od_xml_attr(shape, "class");
  c->cls = cls_of(cls);
  g_free(cls);
  char *ps = attr_ns(shape, "style-name", ":presentation:");
  if (ps) {
    chain_add(o, &c->pch, "presentation", ps, master);
    for (int i = 0; i < c->pch.len && !c->outline_base; i++) {
      char *n = od_xml_attr(c->pch.n[i], "name");
      if (n && g_str_has_suffix(n, "outline1")) c->outline_base = g_strndup(n, strlen(n) - 1);
      g_free(n);
    }
  }
  g_free(ps);
}

static SlText *read_text(TCtx *c, xmlNodePtr body, gboolean custom) {
  Chain sc = {0};
  shape_chain(c, 0, &sc);
  const char *E = "graphic-properties";
  c->t = sl_text_new();
  SlText *t = c->t;
  if (custom && !c->def_align_set) c->def_align = SL_ALIGN_CENTER;
  if (!c->def_align_set && (c->cls == CLS_SUBTITLE || c->cls == CLS_TITLE)) c->def_align = SL_ALIGN_CENTER;
  double pad = chain_len(&sc, E, "padding", -1);
  t->ins_l = (float)chain_len(&sc, E, "padding-left", pad >= 0 ? pad : 0.25 * CM);
  t->ins_r = (float)chain_len(&sc, E, "padding-right", pad >= 0 ? pad : 0.25 * CM);
  t->ins_t = (float)chain_len(&sc, E, "padding-top", pad >= 0 ? pad : 0.125 * CM);
  t->ins_b = (float)chain_len(&sc, E, "padding-bottom", pad >= 0 ? pad : 0.125 * CM);
  char *va = chain_get(&sc, E, "textarea-vertical-align");
  if (!va) t->anchor = custom ? SL_ANCHOR_MIDDLE : c->cls == CLS_TITLE ? SL_ANCHOR_MIDDLE : SL_ANCHOR_TOP;
  else if (!strcmp(va, "middle")) t->anchor = SL_ANCHOR_MIDDLE;
  else if (!strcmp(va, "bottom")) t->anchor = SL_ANCHOR_BOTTOM;
  else t->anchor = SL_ANCHOR_TOP;
  g_free(va);
  char *ha = chain_get(&sc, E, "textarea-horizontal-align");
  t->anchor_ctr = ha && !strcmp(ha, "center");
  g_free(ha);
  char *wo = chain_get(&sc, E, "wrap-option");
  t->wrap = !(wo && !strcmp(wo, "no-wrap"));
  g_free(wo);
  char *fit = chain_get(&sc, E, "fit-to-size"), *shrink = chain_get(&sc, E, "shrink-to-fit");
  if ((fit && strcmp(fit, "false")) || (shrink && !strcmp(shrink, "true"))) t->autofit = SL_AUTOFIT_SHRINK;
  g_free(fit), g_free(shrink);
  char *wm = chain_get(&sc, E, "writing-mode");
  if (wm && g_str_has_prefix(wm, "tb")) t->vert = 1;
  g_free(wm);
  walk_body(c, body);
  return t;
}

static SlShape *read_shape(Odp *o, xmlNodePtr n, gboolean master);

static SlPhType ph_of(const char *cls) {
  if (!cls) return SL_PH_NONE;
  static const struct { const char *n; SlPhType t; } map[] = {
    {"title", SL_PH_TITLE}, {"subtitle", SL_PH_SUBTITLE}, {"outline", SL_PH_BODY}, {"text", SL_PH_BODY},
    {"graphic", SL_PH_PIC}, {"object", SL_PH_OBJ}, {"chart", SL_PH_OBJ}, {"table", SL_PH_OBJ},
    {"orgchart", SL_PH_OBJ}, {"date-time", SL_PH_DATE}, {"footer", SL_PH_FOOTER}, {"page-number", SL_PH_SLIDENUM},
  };
  for (guint i = 0; i < G_N_ELEMENTS(map); i++) if (!strcmp(cls, map[i].n)) return map[i].t;
  return SL_PH_OTHER;
}

static char *odf_action(const char *href) {
  if (!href || !*href) return NULL;
  if (*href != '#') return g_strdup(href);
  static const struct { const char *n, *a; } acts[] = {{"#action?jump=nextslide", "#next"}, {"#action?jump=previousslide", "#prev"}, {"#action?jump=firstslide", "#first"},
    {"#action?jump=lastslide", "#last"}, {"#action?jump=endshow", "#end"}};
  for (guint i = 0; i < G_N_ELEMENTS(acts); i++) if (!strcmp(href, acts[i].n)) return g_strdup(acts[i].a);
  return g_strconcat("#page=", href + 1, NULL);
}

static char *read_action(xmlNodePtr n) {
  OD_XML_FOREACH(e, od_xml_child(n, "event-listeners")) {
    char *a = od_xml_attr(e, "action"), *h = od_xml_attr(e, "href"), *r = NULL;
    static const struct { const char *n, *a; } acts[] = {{"next-page", "#next"}, {"previous-page", "#prev"}, {"first-page", "#first"}, {"last-page", "#last"},
      {"last-visited-page", "#back"}, {"stop", "#end"}};
    for (guint i = 0; a && i < G_N_ELEMENTS(acts); i++) if (!strcmp(a, acts[i].n)) r = g_strdup(acts[i].a);
    if (a && !r && !strcmp(a, "show")) r = odf_action(h);
    g_free(a);
    g_free(h);
    if (r) return r;
  }
  return NULL;
}

static SlMedia *read_media(Odp *o, xmlNodePtr frame) {
  xmlNodePtr pl = od_xml_child(frame, "plugin");
  char *mime = od_xml_attr(pl, "mime-type"), *href = od_xml_attr(pl, "href");
  SlMedia *m = NULL;
  if (pl && href && *href) {
    char *l = g_ascii_strdown(href, -1);
    static const char *const snd[] = {".mp3", ".wav", ".ogg", ".oga", ".flac", ".m4a", ".aac", ".wma", ".aif", ".aiff", ".mid", ".opus"};
    gboolean sound = FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(snd); i++) sound |= g_str_has_suffix(l, snd[i]);
    g_free(l);
    m = sl_media_new(!sound);
    while (g_str_has_prefix(href, "./")) memmove(href, href + 2, strlen(href) - 1);
    if (strstr(href, "://") || g_str_has_prefix(href, "../") || *href == '/') m->url = g_strdup(g_str_has_prefix(href, "../") ? href + 3 : href);
    else if (o->zip && od_zip_has(o->zip, href)) m->part = g_strdup(href);
    else m->url = g_strdup(href);
  }
  g_free(mime);
  g_free(href);
  return m;
}

static void common_props(Odp *o, xmlNodePtr n, SlShape *sh) {
  sh->name = od_xml_attr(n, "name");
  char *id = od_xml_attr(n, "id");
  if (id) sh->id = sl_odf_id(id);
  g_free(id);
  char *cls = od_xml_attr(n, "class");
  sh->ph = ph_of(cls);
  g_free(cls);
  if (!sh->action) sh->action = read_action(n);
  (void)o;
}

static void style_props(TCtx *c, SlShape *sh, gboolean def_fill, gboolean def_stroke, gboolean is_line) {
  Chain sc = {0};
  shape_chain(c, 0, &sc);
  if (!parse_fill(c->o, &sc, "graphic-properties", c->master, &sh->fill) && def_fill)
    sl_fill_solid(&sh->fill, sl_rgb(0x729fcf));
  parse_line(c->o, &sc, c->master, def_stroke, is_line ? sl_rgb(0) : sl_rgb(0x3465a4), is_line, &sh->line);
}

static void tctx_free(TCtx *c) { g_free(c->outline_base); }

static const struct { const char *odf, *prst; } prst_map[] = {
  {"rectangle", "rect"}, {"round-rectangle", "roundRect"}, {"ellipse", "ellipse"}, {"circle", "ellipse"},
  {"isosceles-triangle", "triangle"}, {"right-triangle", "rtTriangle"}, {"diamond", "diamond"},
  {"parallelogram", "parallelogram"}, {"trapezoid", "trapezoid"}, {"hexagon", "hexagon"}, {"octagon", "octagon"},
  {"pentagon", "pentagon"}, {"star4", "star4"}, {"star5", "star5"}, {"star6", "star6"}, {"star8", "star8"},
  {"right-arrow", "rightArrow"}, {"left-arrow", "leftArrow"}, {"up-arrow", "upArrow"}, {"down-arrow", "downArrow"},
  {"left-right-arrow", "leftRightArrow"}, {"chevron", "chevron"}, {"pentagon-right", "homePlate"},
  {"cross", "plus"}, {"heart", "heart"}, {"can", "can"}, {"cloud", "cloud"}, {"frame", "frame"}, {"ring", "donut"},
  {"block-arc", "blockArc"}, {"flowchart-process", "rect"}, {"flowchart-alternate-process", "flowChartAlternateProcess"},
  {"flowchart-decision", "flowChartDecision"}, {"flowchart-terminator", "flowChartTerminator"},
  {"flowchart-data", "flowChartInputOutput"}, {"flowchart-document", "flowChartDocument"},
  {"flowchart-connector", "flowChartConnector"}, {"flowchart-extract", "flowChartExtract"},
  {"flowchart-merge", "flowChartMerge"}, {"flowchart-magnetic-disk", "flowChartMagneticDisk"},
  {"round-rectangular-callout", "wedgeRoundRectCallout"}, {"round-callout", "wedgeEllipseCallout"},
  {"left-bracket", "leftBracket"}, {"right-bracket", "rightBracket"}, {"left-brace", "leftBrace"},
  {"right-brace", "rightBrace"}, {"mso-spt100", "rect"}, {"paper", "flowChartDocument"},
};

static void read_geometry(SlShape *sh, xmlNodePtr eg, double text[4]) {
  char *type = od_xml_attr(eg, "type");
  if (attr_is(eg, "mirror-horizontal", "true")) sh->flip_h = !sh->flip_h;
  if (attr_is(eg, "mirror-vertical", "true")) sh->flip_v = !sh->flip_v;
  sh->geom = sl_odf_geometry(eg, sh->w, sh->h, text);
  if (sh->geom) {
    g_free(type);
    return;
  }
  const char *prst = NULL;
  if (type && g_str_has_prefix(type, "ooxml-")) prst = type + 6;
  for (guint i = 0; type && !prst && i < G_N_ELEMENTS(prst_map); i++)
    if (!strcmp(type, prst_map[i].odf)) prst = prst_map[i].prst;
  if (prst) {
    sh->prst = g_strdup(prst);
    if (!strcmp(type, "trapezoid")) sh->flip_v = !sh->flip_v;
    if (!strcmp(type, "round-rectangle")) {
      char *mod = od_xml_attr(eg, "modifiers");
      if (mod) {
        double v = g_ascii_strtod(mod, NULL);
        if (v > 0) sh->adj[0] = (float)(v / 21600 * 100000);
      }
      g_free(mod);
    }
  } else sh->prst = g_strdup("rect");
  g_free(type);
}

static SlShape *read_table(Odp *o, xmlNodePtr frame, xmlNodePtr tbl, gboolean master);
static xmlDocPtr load_xml(OdZip *zip, const char *name);

static SlShape *read_formula(Odp *o, xmlNodePtr obj) {
  xmlDocPtr d = NULL;
  char *href = od_xml_attr(obj, "href");
  if (o->zip && href && href[0] != '/' && !strstr(href, "..")) {
    const char *p = g_str_has_prefix(href, "./") ? href + 2 : href;
    char *name = g_strconcat(p, g_str_has_suffix(p, "/") ? "" : "/", "content.xml", NULL);
    d = load_xml(o->zip, name);
    g_free(name);
  }
  g_free(href);
  xmlNodePtr math = d ? xmlDocGetRootElement(d) : od_xml_child(obj, "math");
  gboolean display;
  char *tex = math ? od_mathml_tex_node(math, &display) : NULL;
  SlShape *sh = NULL;
  OdMath *m = tex ? od_math_new(tex, -1, TRUE, 12) : NULL;
  if (m && !od_math_failed(m)) {
    GString *flat = g_string_new(NULL);
    for (xmlNodePtr k = math; k; ) {
      if (k->type == XML_TEXT_NODE && !(k->parent && od_xml_is(k->parent, "annotation"))) g_string_append(flat, (const char *)k->content);
      if (k->children && k->type == XML_ELEMENT_NODE && !od_xml_is(k, "annotation")) { k = k->children; continue; }
      while (k && k != math && !k->next) k = k->parent;
      if (!k || k == math) break;
      k = k->next;
    }
    sh = sl_shape_new(SL_SHAPE_SP);
    sh->prst = g_strdup("rect");
    sh->locked = TRUE;
    sh->text = sl_text_new();
    sh->text->ins_l = sh->text->ins_t = sh->text->ins_r = sh->text->ins_b = 0;
    sh->text->anchor = SL_ANCHOR_MIDDLE;
    sh->text->wrap = FALSE;
    SlPara *pa = sl_text_add_para(sh->text);
    pa->align = SL_ALIGN_CENTER;
    SlRun *r = sl_para_add_run(pa, g_strstrip(flat->str)[0] ? g_strstrip(flat->str) : " ");
    r->math = tex;
    r->math_display = TRUE;
    r->italic = TRUE;
    r->size = 0;
    r->color = sl_rgb(0x000000);
    tex = NULL;
    g_string_free(flat, TRUE);
  }
  od_math_free(m);
  g_free(tex);
  if (d) xmlFreeDoc(d);
  return sh;
}

static void formula_fit(SlShape *sh) {
  SlRun *r = sh->text && sh->text->n_paras && sh->text->paras[0].n_runs ? &sh->text->paras[0].runs[0] : NULL;
  if (!r || !r->math || r->size > 0) return;
  OdMath *m = od_math_new(r->math, -1, TRUE, 12);
  double w, a, d;
  od_math_extents(m, &w, &a, &d);
  od_math_free(m);
  double k = MIN(w > 0 ? sh->w / w : 1, a + d > 0 ? sh->h / (a + d) : 1);
  r->size = (float)CLAMP(12 * k * .96, 4, 400);
  sh->text->paras[0].end_size = r->size;
}

static SlChart *read_chart(Odp *o, xmlNodePtr obj) {
  xmlDocPtr d = NULL;
  char *href = od_xml_attr(obj, "href");
  if (o->zip && href && href[0] != '/' && !strstr(href, "..")) {
    const char *p = g_str_has_prefix(href, "./") ? href + 2 : href;
    char *name = g_strconcat(p, g_str_has_suffix(p, "/") ? "" : "/", "content.xml", NULL);
    d = load_xml(o->zip, name);
    g_free(name);
  } else if (!href && od_xml_child(obj, "document")) {
    d = xmlNewDoc((const xmlChar *)"1.0");
    xmlDocSetRootElement(d, xmlDocCopyNode(od_xml_child(obj, "document"), d, 1));
  }
  g_free(href);
  GBytes *b = d ? sl_odf_chart(d) : NULL;
  if (d) xmlFreeDoc(d);
  if (!b) return NULL;
  static const guint32 pal[6] = {0x004586, 0xff420e, 0xffd320, 0x579d1c, 0x7e0021, 0x83caff};
  OdChartTheme t = {.dk1 = {0, 0, 0, 1}, .lt1 = {1, 1, 1, 1}, .dk2 = {0, 0, 0, 1}, .lt2 = {1, 1, 1, 1},
                    .major_font = "Liberation Sans", .minor_font = "Liberation Sans"};
  for (int i = 0; i < 6; i++) {
    SlColor c = sl_rgb(pal[i]);
    t.accent[i] = (GdkRGBA){c.r, c.g, c.b, 1};
  }
  OdChart *c = od_chart_parse(b, &t, NULL);
  g_bytes_unref(b);
  return c ? sl_chart_new(c) : NULL;
}

static SlShape *read_frame(Odp *o, xmlNodePtr n, gboolean master) {
  xmlNodePtr tb = od_xml_child(n, "text-box"), img = od_xml_child(n, "image");
  xmlNodePtr obj = od_xml_child(n, "object"), ole = od_xml_child(n, "object-ole");
  xmlNodePtr tbl = od_xml_child(n, "table");
  TCtx c;
  tctx_init(&c, o, n, master);
  SlShape *sh = NULL;
  SlChart *chart = !tbl && obj ? read_chart(o, obj) : NULL;
  if (tbl) {
    sh = read_table(o, n, tbl, master);
  } else if (chart) {
    sh = sl_shape_new(SL_SHAPE_CHART);
    sh->chart = chart;
  } else if (img && !tb) {
    sh = sl_shape_new(SL_SHAPE_PIC);
    for (xmlNodePtr i = img; i; i = od_xml_next(i, "image")) {
      char *part = media_from_attr(o, i);
      if (!part) continue;
      if (g_str_has_suffix(part, ".svg") && !sh->image_svg) sh->image_svg = part;
      else if (!sh->image) sh->image = part;
      else g_free(part);
    }
    if (!sh->image && sh->image_svg) sh->image = g_strdup(sh->image_svg);
    style_props(&c, sh, FALSE, FALSE, FALSE);
    Chain sc = {0};
    shape_chain(&c, 0, &sc);
    char *op = chain_get(&sc, "graphic-properties", "image-opacity");
    if (op) sh->image_alpha = (float)CLAMP(parse_pct(op, 1), 0, 1);
    g_free(op);
    char *clip = chain_get(&sc, "graphic-properties", "clip");
    const char *q = clip ? strchr(clip, '(') : NULL;
    double cl[4], nw, nh;
    int k = 0;
    while (q && k < 4) {
      q++;
      while (*q == ' ' || *q == ',') q++;
      const char *e = q;
      cl[k] = parse_len_end(q, 0, &e);
      if (e == q) break;
      q = e - 1;
      k++;
    }
    if (k == 4 && (cl[0] || cl[1] || cl[2] || cl[3]) && sl_media_size(o->pres, sh->image, &nw, &nh)) {
      sh->crop_t = (float)CLAMP(cl[0] / nh, 0, 0.99);
      sh->crop_r = (float)CLAMP(cl[1] / nw, 0, 0.99);
      sh->crop_b = (float)CLAMP(cl[2] / nh, 0, 0.99 - sh->crop_t);
      sh->crop_l = (float)CLAMP(cl[3] / nw, 0, 0.99 - sh->crop_r);
    }
    g_free(clip);
    char *mir = chain_get(&sc, "graphic-properties", "mirror");
    if (mir && strstr(mir, "horizontal")) sh->flip_h = TRUE;
    if (mir && strstr(mir, "vertical")) sh->flip_v = TRUE;
    g_free(mir);
  } else if (obj && (sh = read_formula(o, obj))) {
  } else if (obj || ole) {
    xmlNodePtr rep = od_xml_child(n, "image");
    char *part = rep ? media_from_attr(o, rep) : NULL;
    gboolean usable = part && (g_str_has_suffix(part, ".png") || g_str_has_suffix(part, ".jpg") ||
                               g_str_has_suffix(part, ".jpeg") || g_str_has_suffix(part, ".svg"));
    if (usable) {
      sh = sl_shape_new(SL_SHAPE_PIC);
      sh->image = part;
    } else {
      g_free(part);
      sh = sl_shape_new(SL_SHAPE_CHART);
    }
  } else {
    sh = sl_shape_new(SL_SHAPE_SP);
    sh->prst = g_strdup("rect");
    style_props(&c, sh, FALSE, FALSE, FALSE);
    if (tb) {
      sh->text = read_text(&c, tb, FALSE);
      if (!sh->text->n_paras && c.cls == CLS_NONE) {
        sl_text_free(sh->text);
        sh->text = NULL;
      }
    }
  }
  tctx_free(&c);
  if (!sh) return NULL;
  common_props(o, n, sh);
  read_box(n, sh);
  formula_fit(sh);
  sh->media = read_media(o, n);
  if (sh->media && !sh->image) { sh->kind = SL_SHAPE_PIC; if (img) sh->image = media_from_attr(o, img); }
  return sh;
}

static SlShape *read_custom(Odp *o, xmlNodePtr n, gboolean master, const char *prst) {
  TCtx c;
  tctx_init(&c, o, n, master);
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  common_props(o, n, sh);
  read_box(n, sh);
  xmlNodePtr eg = od_xml_child(n, "enhanced-geometry");
  double area[4] = {0};
  if (prst) sh->prst = g_strdup(prst);
  else if (eg) read_geometry(sh, eg, area);
  else sh->prst = g_strdup("rect");
  if (prst && !strcmp(prst, "roundRect")) {
    double r = attr_len(n, "corner-radius", 0), m = MIN(sh->w, sh->h);
    if (m > 0) sh->adj[0] = (float)(r / m * 100000);
  }
  style_props(&c, sh, TRUE, TRUE, FALSE);
  sh->text = read_text(&c, n, TRUE);
  sh->text->ins_l += (float)area[0];
  sh->text->ins_t += (float)area[1];
  sh->text->ins_r += (float)area[2];
  sh->text->ins_b += (float)area[3];
  if (!sh->text->n_paras) {
    sl_text_free(sh->text);
    sh->text = NULL;
  }
  tctx_free(&c);
  return sh;
}

static SlShape *read_line(Odp *o, xmlNodePtr n, gboolean master) {
  TCtx c;
  tctx_init(&c, o, n, master);
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  common_props(o, n, sh);
  double x1 = attr_len(n, "x1", 0), y1 = attr_len(n, "y1", 0), x2 = attr_len(n, "x2", 0), y2 = attr_len(n, "y2", 0);
  char *tr = od_xml_attr(n, "transform");
  Mat m;
  if (parse_transform(tr, &m)) {
    mat_apply(&m, x1, y1, &x1, &y1);
    mat_apply(&m, x2, y2, &x2, &y2);
  }
  g_free(tr);
  sh->x = MIN(x1, x2), sh->y = MIN(y1, y2), sh->w = fabs(x2 - x1), sh->h = fabs(y2 - y1);
  sh->flip_h = x2 < x1;
  sh->flip_v = y2 < y1;
  sh->prst = g_strdup("line");
  sh->is_line = TRUE;
  style_props(&c, sh, FALSE, TRUE, TRUE);
  sl_fill_clear(&sh->fill);
  sh->text = read_text(&c, n, TRUE);
  if (!sh->text->n_paras) {
    sl_text_free(sh->text);
    sh->text = NULL;
  }
  tctx_free(&c);
  return sh;
}

static SlShape *read_poly(Odp *o, xmlNodePtr n, gboolean master, gboolean closed, gboolean is_path) {
  TCtx c;
  tctx_init(&c, o, n, master);
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  common_props(o, n, sh);
  read_box(n, sh);
  double vb[4] = {0, 0, sh->w, sh->h};
  read_viewbox(n, vb);
  SlPath p = {.w = (float)vb[2], .h = (float)vb[3], .fill = closed, .stroke = TRUE};
  gboolean ok = FALSE;
  if (is_path) {
    char *d = od_xml_attr(n, "d");
    ok = parse_svg_path(d, vb[0], vb[1], FALSE, &p);
    gboolean has_close = FALSE;
    for (int i = 0; i < p.n_cmds; i++) if (p.cmds[i].op == SL_PATH_CLOSE) has_close = TRUE;
    p.fill = has_close;
    g_free(d);
  } else {
    char *pts = od_xml_attr(n, "points");
    const char *s = pts;
    double xy[2];
    while (s && path_num(&s, &xy[0]) && path_num(&s, &xy[1])) {
      xy[0] -= vb[0], xy[1] -= vb[1];
      path_add(&p, p.n_cmds ? SL_PATH_LINE : SL_PATH_MOVE, xy, 2);
      ok = TRUE;
    }
    if (ok && closed) path_add(&p, SL_PATH_CLOSE, NULL, 0);
    g_free(pts);
  }
  if (ok) sh->geom = geom_single(&p);
  else {
    g_free(p.cmds);
    sh->prst = g_strdup("rect");
  }
  style_props(&c, sh, closed || is_path, TRUE, FALSE);
  if (!closed && !is_path) sl_fill_clear(&sh->fill);
  sh->text = read_text(&c, n, TRUE);
  if (!sh->text->n_paras) {
    sl_text_free(sh->text);
    sh->text = NULL;
  }
  tctx_free(&c);
  return sh;
}

static SlShape *read_group(Odp *o, xmlNodePtr n, gboolean master) {
  SlShape *g = sl_shape_new(SL_SHAPE_GROUP);
  common_props(o, n, g);
  double x0 = G_MAXDOUBLE, y0 = G_MAXDOUBLE, x1 = -G_MAXDOUBLE, y1 = -G_MAXDOUBLE;
  OD_XML_FOREACH(ch, n) {
    SlShape *s = read_shape(o, ch, master);
    if (!s) continue;
    x0 = MIN(x0, s->x), y0 = MIN(y0, s->y);
    x1 = MAX(x1, s->x + s->w), y1 = MAX(y1, s->y + s->h);
    sl_shape_add_child(g, s);
  }
  if (!g->n_children) {
    sl_shape_free(g);
    return NULL;
  }
  g->x = g->ch_x = x0, g->y = g->ch_y = y0;
  g->w = g->ch_w = MAX(x1 - x0, 0.01), g->h = g->ch_h = MAX(y1 - y0, 0.01);
  return g;
}

static SlShape *read_shape(Odp *o, xmlNodePtr n, gboolean master) {
  const char *ln = (const char *)n->name;
  if (!strcmp(ln, "a")) {
    OD_XML_FOREACH(c, n) {
      SlShape *sh = read_shape(o, c, master);
      if (!sh) continue;
      char *h = od_xml_attr(n, "href");
      if (!sh->action) sh->action = odf_action(h);
      g_free(h);
      return sh;
    }
    return NULL;
  }
  if (!strcmp(ln, "frame")) return read_frame(o, n, master);
  if (!strcmp(ln, "custom-shape")) return read_custom(o, n, master, NULL);
  if (!strcmp(ln, "rect")) return read_custom(o, n, master, attr_len(n, "corner-radius", 0) > 0 ? "roundRect" : "rect");
  if (!strcmp(ln, "ellipse") || !strcmp(ln, "circle")) return read_custom(o, n, master, "ellipse");
  if (!strcmp(ln, "line") || !strcmp(ln, "connector")) return read_line(o, n, master);
  if (!strcmp(ln, "polygon")) return read_poly(o, n, master, TRUE, FALSE);
  if (!strcmp(ln, "polyline")) return read_poly(o, n, master, FALSE, FALSE);
  if (!strcmp(ln, "path")) return read_poly(o, n, master, FALSE, TRUE);
  if (!strcmp(ln, "g")) return read_group(o, n, master);
  return NULL;
}

static void parse_border(const char *s, SlLine *l) {
  sl_fill_clear(&l->fill);
  l->width = 0;
  if (!s || !strcmp(s, "none")) return;
  gchar **tok = g_strsplit(s, " ", -1);
  SlColor col = sl_rgb(0);
  double w = 0.75;
  gboolean none = FALSE;
  for (int i = 0; tok[i]; i++) {
    if (tok[i][0] == '#') sl_color_parse(tok[i], &col);
    else if (g_ascii_isdigit(tok[i][0]) || tok[i][0] == '.') w = parse_len(tok[i], 0.75);
    else if (!strcmp(tok[i], "none") || !strcmp(tok[i], "hidden")) none = TRUE;
  }
  g_strfreev(tok);
  if (none) return;
  sl_fill_solid(&l->fill, col);
  l->width = (float)MAX(w, 0.5);
}

static SlShape *read_table(Odp *o, xmlNodePtr frame, xmlNodePtr tbl, gboolean master) {
  GArray *cols = g_array_new(FALSE, FALSE, sizeof(float));
  GPtrArray *rows = g_ptr_array_new();
  OD_XML_FOREACH(ch, tbl) {
    if (od_xml_is(ch, "table-column")) {
      Chain cc = {0};
      chain_add_attr(o, &cc, ch, "style-name", "table-column", master);
      float w = (float)chain_len(&cc, "table-column-properties", "column-width", 72);
      char *rep = od_xml_attr(ch, "number-columns-repeated");
      int k = rep ? CLAMP(atoi(rep), 1, 64) : 1;
      g_free(rep);
      for (int i = 0; i < k; i++) g_array_append_val(cols, w);
    } else if (od_xml_is(ch, "table-row")) g_ptr_array_add(rows, ch);
    else if (od_xml_is(ch, "table-rows") || od_xml_is(ch, "table-header-rows"))
      OD_XML_FOREACH(r, ch) if (od_xml_is(r, "table-row")) g_ptr_array_add(rows, r);
  }
  int nc = cols->len, nr = rows->len;
  if (!nc || !nr) {
    g_array_free(cols, TRUE);
    g_ptr_array_free(rows, TRUE);
    return NULL;
  }
  SlShape *sh = sl_shape_new(SL_SHAPE_TABLE);
  SlTable *t = sh->table = sl_table_new(nr, nc);
  memcpy(t->col_w, cols->data, sizeof(float) * nc);
  char *tn = od_xml_attr(tbl, "template-name");
  xmlNodePtr tmpl = lookup_style(o, "table-template", tn, master);
  g_free(tn);
  gboolean first_row = attr_is(tbl, "use-first-row-styles", "true"), last_row = attr_is(tbl, "use-last-row-styles", "true");
  gboolean first_col = attr_is(tbl, "use-first-column-styles", "true"), last_col = attr_is(tbl, "use-last-column-styles", "true");
  gboolean band_rows = attr_is(tbl, "use-banding-rows-styles", "true"), band_cols = attr_is(tbl, "use-banding-columns-styles", "true");
  for (int r = 0; r < nr; r++) {
    xmlNodePtr row = rows->pdata[r];
    Chain rc = {0};
    chain_add_attr(o, &rc, row, "style-name", "table-row", master);
    t->row_h[r] = (float)chain_len(&rc, "table-row-properties", "row-height",
                                   chain_len(&rc, "table-row-properties", "min-row-height", 24));
    char *dcs = od_xml_attr(row, "default-cell-style-name");
    int col = 0;
    OD_XML_FOREACH(cell, row) {
      gboolean covered = od_xml_is(cell, "covered-table-cell");
      if (!covered && !od_xml_is(cell, "table-cell")) continue;
      char *rep = od_xml_attr(cell, "number-columns-repeated");
      int k = rep ? CLAMP(atoi(rep), 1, nc) : 1;
      g_free(rep);
      for (int q = 0; q < k && col < nc; q++, col++) {
        SlCell *sc = &t->cells[r * nc + col];
        if (covered) {
          sc->merged = TRUE;
          continue;
        }
        char *span_c = od_xml_attr(cell, "number-columns-spanned"), *span_r = od_xml_attr(cell, "number-rows-spanned");
        sc->grid_span = span_c ? MAX(atoi(span_c), 1) : 1;
        sc->row_span = span_r ? MAX(atoi(span_r), 1) : 1;
        g_free(span_c), g_free(span_r);
        TCtx c;
        memset(&c, 0, sizeof c);
        c.o = o;
        c.master = master;
        char *sn = od_xml_attr(cell, "style-name");
        chain_add(o, &c.gch, "table-cell", sn ? sn : dcs, master);
        g_free(sn);
        if (tmpl) {
          const char *role = "body";
          if (first_row && r == 0) role = "first-row";
          else if (last_row && r == nr - 1) role = "last-row";
          else if (first_col && col == 0) role = "first-column";
          else if (last_col && col == nc - 1) role = "last-column";
          else if (band_rows && (r - (first_row ? 1 : 0)) % 2 == 1) role = "odd-rows";
          else if (band_cols && (col - (first_col ? 1 : 0)) % 2 == 1) role = "odd-columns";
          xmlNodePtr rn = od_xml_child(tmpl, role);
          if (!rn) rn = od_xml_child(tmpl, "body");
          char *rsn = rn ? od_xml_attr(rn, "style-name") : NULL;
          if (rsn) chain_add(o, &c.gch, "table-cell", rsn, master);
          g_free(rsn);
        }
        chain_add_attr(o, &c.gch, frame, "style-name", "graphic", master);
        if (!parse_fill(o, &c.gch, "graphic-properties", master, &sc->fill))
          parse_fill(o, &c.gch, "table-cell-properties", master, &sc->fill);
        if (sc->fill.type == SL_FILL_NONE) {
          char *bg = chain_get(&c.gch, "table-cell-properties", "background-color");
          SlColor bc;
          if (bg && sl_color_parse(bg, &bc)) sl_fill_solid(&sc->fill, bc);
          g_free(bg);
        }
        static const char *bn[4] = {"border-left", "border-top", "border-right", "border-bottom"};
        char *all = chain_get(&c.gch, NULL, "border");
        gboolean any = all != NULL;
        for (int b = 0; b < 4; b++) {
          char *v = chain_get(&c.gch, NULL, bn[b]);
          any |= v != NULL;
          parse_border(v ? v : all, &sc->border[b]);
          g_free(v);
        }
        g_free(all);
        if (!any && !tmpl)
          for (int b = 0; b < 4; b++) sl_fill_solid(&sc->border[b].fill, sl_rgb(0x808080)), sc->border[b].width = 0.75f;
        sc->text = read_text(&c, cell, FALSE);
        double pad = chain_len(&c.gch, NULL, "padding", -1);
        if (pad >= 0) sc->text->ins_l = sc->text->ins_r = sc->text->ins_t = sc->text->ins_b = (float)pad;
        tctx_free(&c);
      }
    }
    g_free(dcs);
  }
  g_array_free(cols, TRUE);
  g_ptr_array_free(rows, TRUE);
  return sh;
}

static xmlNodePtr page_props(Odp *o, xmlNodePtr page, gboolean master, Chain *c) {
  memset(c, 0, sizeof *c);
  char *sn = draw_style_name(page);
  if (!sn) sn = od_xml_attr(page, "style-name");
  if (sn) chain_add(o, c, "drawing-page", sn, master);
  g_free(sn);
  return c->len ? c->n[0] : NULL;
}

static gboolean is_placeholder(xmlNodePtr n) {
  char *cls = od_xml_attr(n, "class");
  gboolean r = cls != NULL || attr_is(n, "placeholder", "true");
  g_free(cls);
  return r;
}

static SlLayer *master_layer(Odp *o, const char *name) {
  if (!name) return NULL;
  SlLayer *l = g_hash_table_lookup(o->layers, name);
  if (l) return l;
  xmlNodePtr mp = g_hash_table_lookup(o->masters, name);
  if (!mp) return NULL;
  l = sl_layer_new();
  l->name = od_xml_attr(mp, "display-name");
  if (!l->name) l->name = g_strdup(name);
  Chain pc;
  page_props(o, mp, TRUE, &pc);
  if (!parse_fill(o, &pc, "drawing-page-properties", TRUE, &l->bg)) sl_fill_solid(&l->bg, sl_rgb(0xffffff));
  if (l->bg.type == SL_FILL_NONE) sl_fill_solid(&l->bg, sl_rgb(0xffffff));
  OD_XML_FOREACH(ch, mp) {
    if (is_placeholder(ch)) continue;
    SlShape *s = read_shape(o, ch, TRUE);
    if (s) sl_layer_add(l, s);
  }
  g_hash_table_insert(o->layers, g_strdup(name), l);
  return l;
}

static char *read_notes(Odp *o, xmlNodePtr page) {
  xmlNodePtr notes = od_xml_child(page, "notes");
  if (!notes) return NULL;
  GString *s = g_string_new(NULL);
  OD_XML_FOREACH(f, notes) {
    if (!od_xml_is(f, "frame")) continue;
    char *cls = od_xml_attr(f, "class");
    gboolean is_notes = cls && !strcmp(cls, "notes");
    g_free(cls);
    xmlNodePtr tb = od_xml_child(f, "text-box");
    if (!is_notes || !tb) continue;
    TCtx c;
    tctx_init(&c, o, f, FALSE);
    SlText *t = read_text(&c, tb, FALSE);
    char *txt = sl_text_plain(t);
    if (*txt) {
      if (s->len) g_string_append_c(s, '\n');
      g_string_append(s, txt);
    }
    g_free(txt);
    sl_text_free(t);
    tctx_free(&c);
  }
  if (!s->len) {
    g_string_free(s, TRUE);
    return NULL;
  }
  return g_string_free(s, FALSE);
}

static void read_transition(const Chain *pc, SlTransition *t) {
  const char *E = "drawing-page-properties";
  char *type = chain_get(pc, E, "type"), *sub = chain_get(pc, E, "subtype"), *dir = chain_get(pc, E, "direction"),
       *speed = chain_get(pc, E, "transition-speed");
  if (type && *type) {
    const char *s = sub ? sub : "";
    gboolean rev = dir && !strcmp(dir, "reverse");
    t->ms = !speed || !strcmp(speed, "medium") ? 750 : !strcmp(speed, "fast") ? 400 : 1000;
    t->type = SL_TR_FADE;
    t->n = 1;
    t->out = !rev;
    t->horz = strstr(s, "horizontal") != NULL;
    if (!strcmp(type, "fade")) { if (strstr(s, "fadeOverColor")) t->type = SL_TR_FADE_BLACK; }
    else if (!strcmp(type, "pushWipe")) t->type = SL_TR_PUSH;
    else if (!strcmp(type, "slideWipe")) t->type = rev ? SL_TR_PULL : SL_TR_COVER;
    else if (!strcmp(type, "barWipe")) t->type = SL_TR_WIPE;
    else if (!strcmp(type, "barnDoorWipe")) t->type = SL_TR_SPLIT;
    else if (!strcmp(type, "irisWipe")) t->type = SL_TR_ZOOM;
    else if (!strcmp(type, "ellipseWipe")) t->type = SL_TR_CIRCLE;
    else if (!strcmp(type, "morph")) t->type = SL_TR_MORPH, t->n = 0;
    else {
      static const struct { SlFxKind k; SlTransType t; } map[] = {{SL_FX_DIAMOND, SL_TR_DIAMOND}, {SL_FX_PLUS, SL_TR_PLUS}, {SL_FX_WEDGE, SL_TR_WEDGE}, {SL_FX_WHEEL, SL_TR_WHEEL},
        {SL_FX_BLINDS, SL_TR_BLINDS}, {SL_FX_CHECKER, SL_TR_CHECKER}, {SL_FX_DISSOLVE, SL_TR_DISSOLVE}, {SL_FX_BARS, SL_TR_BARS}, {SL_FX_STRIPS, SL_TR_STRIPS}};
      SlFx fx;
      if (sl_fx_parse_smil(type, s, rev, &fx)) {
        for (guint i = 0; i < G_N_ELEMENTS(map); i++) if (map[i].k == fx.kind) t->type = map[i].t;
        t->n = fx.n;
        if (fx.kind == SL_FX_STRIPS) { t->dx = fx.dx; t->dy = fx.dy; g_free(type); g_free(sub); g_free(dir); g_free(speed); return; }
      } else if (!strcmp(type, "miscDiagonalWipe") || !strcmp(type, "zoom")) t->type = SL_TR_ZOOM;
    }
    if (strstr(s, "fromLeft") || strstr(s, "leftToRight")) t->dx = 1;
    else if (strstr(s, "fromRight")) t->dx = -1;
    else if (strstr(s, "fromBottom")) t->dy = -1;
    else t->dy = 1;
    if (rev && t->type != SL_TR_PULL) { t->dx = -t->dx; t->dy = -t->dy; }
  }
  g_free(type); g_free(sub); g_free(dir); g_free(speed);
}

static double iso_time(const char *s) {
  if (!s || !g_str_has_prefix(s, "PT")) return -1;
  double t = 0;
  for (s += 2; *s;) {
    char *e;
    double v = g_ascii_strtod(s, &e);
    if (e == s || !isfinite(v)) break;
    t += v * (*e == 'H' ? 3600 : *e == 'M' ? 60 : 1);
    s = *e ? e + 1 : e;
  }
  return t;
}

static void number_paras(xmlNodePtr n, int shape, int *at, GHashTable *out, int depth) {
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, "p") || od_xml_is(c, "h")) {
      char *id = od_xml_attr(c, "id");
      if (id && shape > 0 && shape < 1 << 19 && *at < 4096) g_hash_table_replace(out, id, GINT_TO_POINTER(shape << 12 | *at));
      else g_free(id);
      (*at)++;
    } else if (depth < 100) number_paras(c, shape, at, out, depth + 1);
  }
}

static void read_timing(Odp *o, xmlNodePtr page, const Chain *pc, SlSlide *slide) {
  const char *E = "drawing-page-properties";
  char *mode = chain_get(pc, E, "transition-type"), *dur = chain_get(pc, E, "duration"), *vis = chain_get(pc, E, "visibility");
  double d = iso_time(dur);
  if (mode && !strcmp(mode, "automatic") && d >= 0) slide->trans.advance = (int)(MIN(d, 86400) * 1000) + 1;
  slide->skip = vis && !strcmp(vis, "hidden");
  g_free(mode); g_free(dur); g_free(vis);
  for (int i = 0; i < pc->len && !slide->trans_sound; i++) {
    xmlNodePtr snd = od_xml_child(od_xml_child(pc->n[i], E), "sound");
    char *h = od_xml_attr(snd, "href");
    if (h && o->zip && od_zip_has(o->zip, h)) { slide->trans_sound = g_strdup(h); slide->trans.sound_stop = TRUE; }
    g_free(h);
  }
  xmlNodePtr par = NULL;
  OD_XML_FOREACH(c, page) if (!par && c->ns && (od_xml_is(c, "par") || od_xml_is(c, "seq"))) par = c;
  if (!par || !par->children) return;
  char *xml = sl_xml_node_string(par);
  slide->timing = sl_timing_new(xml, TRUE);
  g_free(xml);
  slide->timing->paras = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  OD_XML_FOREACH(c, page) {
    char *id = od_xml_attr(c, "id");
    int at = 0;
    if (id) number_paras(c, sl_odf_id(id), &at, slide->timing->paras, 0);
    g_free(id);
  }
}

static SlSlide *read_page(Odp *o, xmlNodePtr page) {
  SlSlide *slide = sl_slide_new();
  char *mname = od_xml_attr(page, "master-page-name");
  SlLayer *layer = master_layer(o, mname);
  g_free(mname);
  Chain pc;
  page_props(o, page, FALSE, &pc);
  gboolean bg_vis = !chain_has(&pc, "drawing-page-properties", "background-visible") ||
                    attr_is(od_xml_child(pc.n[0], "drawing-page-properties"), "background-visible", "true");
  char *ov = chain_get(&pc, "drawing-page-properties", "background-objects-visible");
  gboolean obj_vis = !ov || strcmp(ov, "false");
  g_free(ov);
  if (!parse_fill(o, &pc, "drawing-page-properties", FALSE, &slide->bg)) {
    if (layer && bg_vis) sl_fill_copy(&slide->bg, &layer->bg);
    else sl_fill_solid(&slide->bg, sl_rgb(0xffffff));
  } else if (slide->bg.type == SL_FILL_NONE) sl_fill_solid(&slide->bg, sl_rgb(0xffffff));
  if (layer && obj_vis && layer->n_shapes) slide->layer = sl_layer_ref(layer);
  OD_XML_FOREACH(ch, page) {
    SlShape *s = read_shape(o, ch, FALSE);
    if (s) sl_slide_add(slide, s);
  }
  slide->notes = read_notes(o, page);
  read_transition(&pc, &slide->trans);
  char *nm = od_xml_attr(page, "name");
  slide->part = nm;
  read_timing(o, page, &pc, slide);
  return slide;
}

static gboolean page_size(Odp *o, const char *master, double *w, double *h) {
  xmlNodePtr mp = master ? g_hash_table_lookup(o->masters, master) : NULL;
  if (!mp) return FALSE;
  char *pl = od_xml_attr(mp, "page-layout-name");
  xmlNodePtr lay = NULL;
  xmlNodePtr root = xmlDocGetRootElement(o->styles);
  xmlNodePtr as = root ? od_xml_child(root, "automatic-styles") : NULL;
  OD_XML_FOREACH(n, as) {
    if (!od_xml_is(n, "page-layout")) continue;
    char *nm = od_xml_attr(n, "name");
    gboolean hit = !g_strcmp0(nm, pl);
    g_free(nm);
    if (hit) { lay = n; break; }
  }
  g_free(pl);
  xmlNodePtr pp = lay ? od_xml_child(lay, "page-layout-properties") : NULL;
  if (!pp) return FALSE;
  *w = attr_len(pp, "page-width", 0);
  *h = attr_len(pp, "page-height", 0);
  return *w > 1 && *h > 1;
}

static void index_fonts(Odp *o, xmlDocPtr doc) {
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;
  OD_XML_FOREACH(f, root ? od_xml_child(root, "font-face-decls") : NULL) {
    char *name = od_xml_attr(f, "name"), *fam = strip_quotes(od_xml_attr(f, "font-family"));
    if (name && fam && !g_hash_table_contains(o->fonts, name)) g_hash_table_insert(o->fonts, name, fam), name = fam = NULL;
    g_free(name), g_free(fam);
  }
}

static void odp_free(Odp *o) {
  if (o->content) xmlFreeDoc(o->content);
  if (o->styles && !o->flat) xmlFreeDoc(o->styles);
  if (o->inlined) g_hash_table_destroy(o->inlined);
  if (o->zip) od_zip_free(o->zip);
  g_hash_table_destroy(o->c_auto);
  g_hash_table_destroy(o->s_auto);
  g_hash_table_destroy(o->common);
  g_hash_table_destroy(o->defaults);
  g_hash_table_destroy(o->fonts);
  g_hash_table_destroy(o->masters);
  g_hash_table_destroy(o->layers);
}

static xmlDocPtr load_xml(OdZip *zip, const char *name) {
  GBytes *b = od_zip_get(zip, name);
  if (!b) return NULL;
  xmlDocPtr d = od_xml_parse(b);
  g_bytes_unref(b);
  return d;
}

static void flat_images(Odp *o, xmlNodePtr n, int depth) {
  for (xmlNodePtr c = n->children, next; c; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    if (!od_xml_is(c, "binary-data")) { if (depth < 400) flat_images(o, c, depth + 1); continue; }
    char *t = od_xml_text(c);
    gsize len = 0;
    guchar *d = g_base64_decode_inplace(t, &len);
    xmlUnlinkNode(c);
    xmlFreeNode(c);
    if (!d || len < 8) { g_free(t); continue; }
    const char *ext = !memcmp(d, "\x89PNG", 4) ? "png" : !memcmp(d, "\xff\xd8", 2) ? "jpg" : !memcmp(d, "GIF8", 4) ? "gif" : !memcmp(d, "BM", 2) ? "bmp"
                    : !memcmp(d, "\xd7\xcd\xc6\x9a", 4) ? "wmf" : len > 44 && !memcmp(d + 40, " EMF", 4) ? "emf" : g_strstr_len(t, MIN(len, 600), "<svg") ? "svg" : "bin";
    char *name = g_strdup_printf("flat%u.%s", g_hash_table_size(o->inlined), ext);
    xmlUnsetProp(n, (const xmlChar *)"href");
    xmlNewProp(n, (const xmlChar *)"href", (const xmlChar *)name);
    g_hash_table_insert(o->inlined, name, g_bytes_new_take(t, len));
  }
}

SlPres *sl_odp_read(const char *path, GError **error) {
  Odp o = {0};
  char *ext = od_ext(path);
  o.flat = !strcmp(ext, "fodp");
  g_free(ext);
  o.c_auto = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  o.s_auto = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  o.common = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  o.defaults = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  o.fonts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  o.masters = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  o.layers = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)sl_layer_unref);

  GError *zerr = NULL;
  if (o.flat) {
    char *t = NULL;
    gsize n = 0;
    if (g_file_get_contents(path, &t, &n, &zerr)) {
      GBytes *b = g_bytes_new_take(t, n);
      if (n < G_MAXINT) o.content = od_xml_parse(b);
      g_bytes_unref(b);
    }
    o.styles = o.content;
    o.inlined = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
    if (o.content && xmlDocGetRootElement(o.content)) flat_images(&o, xmlDocGetRootElement(o.content), 0);
  } else o.zip = od_zip_open(path, &zerr);
  if (o.flat ? !o.content : !o.zip) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл повреждён или не является презентацией OpenDocument%s%s"),
                zerr ? ": " : "", zerr ? zerr->message : "");
    g_clear_error(&zerr);
    odp_free(&o);
    return NULL;
  }
  if (!o.flat) o.content = load_xml(o.zip, "content.xml");
  xmlNodePtr croot = o.content ? xmlDocGetRootElement(o.content) : NULL;
  xmlNodePtr body = croot ? od_xml_child(croot, "body") : NULL;
  xmlNodePtr prs = body ? od_xml_child(body, "presentation") : NULL;
  if (!prs) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл не является презентацией OpenDocument"));
    odp_free(&o);
    return NULL;
  }
  if (!o.flat) o.styles = load_xml(o.zip, "styles.xml");
  xmlNodePtr sroot = o.styles ? xmlDocGetRootElement(o.styles) : NULL;
  index_styles(o.c_auto, NULL, od_xml_child(croot, "automatic-styles"));
  if (sroot) {
    index_styles(o.common, o.defaults, od_xml_child(sroot, "styles"));
    index_styles(o.s_auto, NULL, od_xml_child(sroot, "automatic-styles"));
    OD_XML_FOREACH(mp, od_xml_child(sroot, "master-styles")) {
      if (!od_xml_is(mp, "master-page")) continue;
      char *name = od_xml_attr(mp, "name");
      if (name && !g_hash_table_contains(o.masters, name)) g_hash_table_insert(o.masters, name, mp);
      else g_free(name);
    }
  }
  index_styles(o.common, o.defaults, od_xml_child(croot, "styles"));
  index_fonts(&o, o.content);
  index_fonts(&o, o.styles);

  xmlNodePtr first = od_xml_child(prs, "page");
  if (!first) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В презентации нет слайдов"));
    odp_free(&o);
    return NULL;
  }
  double w = 0, h = 0;
  char *fm = od_xml_attr(first, "master-page-name");
  if (!page_size(&o, fm, &w, &h)) {
    GHashTableIter it;
    gpointer k;
    gboolean ok = FALSE;
    g_hash_table_iter_init(&it, o.masters);
    while (!ok && g_hash_table_iter_next(&it, &k, NULL)) ok = page_size(&o, k, &w, &h);
    if (!ok) w = 28 * CM, h = 15.75 * CM;
  }
  g_free(fm);
  o.pres = sl_pres_new(SL_FORMAT_ODP, w, h);
  for (xmlNodePtr pg = first; pg; pg = od_xml_next(pg, "page")) g_ptr_array_add(o.pres->slides, read_page(&o, pg));
  SlPres *p = o.pres;
  odp_free(&o);
  return p;
}
