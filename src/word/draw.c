#include "word.h"
#include "emf.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

static void size_prepared(GdkPixbufLoader *l, int w, int h, gpointer data) {
  int *want = data;
  if (want[0] > 0 && want[1] > 0 && (w > want[0] * 1.05 || h > want[1] * 1.05)) gdk_pixbuf_loader_set_size(l, want[0], want[1]);
}

GdkPixbuf *wv_load_image(GBytes *bytes, int w, int h) {
  if (!bytes) return NULL;
  gsize len;
  const void *raw = g_bytes_get_data(bytes, &len);
  if (od_emf_is(raw, len)) return od_emf_pixbuf(bytes, w, h);
  GdkPixbufLoader *l = gdk_pixbuf_loader_new();
  int want[2] = {w, h};
  g_signal_connect(l, "size-prepared", G_CALLBACK(size_prepared), want);
  gsize n;
  const guchar *data = g_bytes_get_data(bytes, &n);
  gboolean ok = gdk_pixbuf_loader_write(l, data, n, NULL);
  ok = gdk_pixbuf_loader_close(l, NULL) && ok;
  GdkPixbuf *pb = ok ? gdk_pixbuf_loader_get_pixbuf(l) : NULL;
  if (pb) g_object_ref(pb);
  g_object_unref(l);
  return pb;
}

const char *wo_img_ext(GBytes *b) {
  gsize n = 0;
  const guchar *p = b ? g_bytes_get_data(b, &n) : NULL;
  if (n < 12) return NULL;
  if (!memcmp(p, "\x89PNG", 4)) return "png";
  if (p[0] == 0xFF && p[1] == 0xD8) return "jpeg";
  if (!memcmp(p, "GIF8", 4)) return "gif";
  if (!memcmp(p, "BM", 2)) return "bmp";
  if (!memcmp(p, "II*", 4) || !memcmp(p, "MM\0*", 4)) return "tiff";
  if (od_emf_is(p, n) && p[0] != 0x1F) return p[0] == 1 && !p[1] && n > 44 && !memcmp(p + 40, " EMF", 4) ? "emf" : "wmf";
  return NULL;
}

GBytes *wo_wmf(const guint8 *p, gsize n, int tw, int th) {
  if (n < 18 || (p[0] == 0xD7 && p[1] == 0xCD)) return g_bytes_new(p, n);
  guint16 h[11] = {0xCDD7, 0x9AC6, 0, 0, 0, CLAMP(tw, 1, 32767), CLAMP(th, 1, 32767), 1440};
  for (int i = 0; i < 10; i++) h[10] ^= h[i];
  guint8 *r = g_malloc(n + 22);
  for (int i = 0; i < 11; i++) { r[2 * i] = h[i] & 255; r[2 * i + 1] = h[i] >> 8; }
  memcpy(r + 22, p, n);
  return g_bytes_new_take(r, n + 22);
}

typedef struct { cairo_surface_t *s; int w, h; guint stamp; gsize size; } Img;

static void img_free(gpointer p) {
  Img *i = p;
  if (i->s) cairo_surface_destroy(i->s);
  g_free(i);
}

static void img_trim(WDoc *d) {
  GHashTableIter it;
  gpointer v;
  gsize sum = 0;
  g_hash_table_iter_init(&it, d->imgs);
  while (g_hash_table_iter_next(&it, NULL, &v)) sum += ((Img *)v)->size;
  if (sum < 24 << 20) return;
  g_hash_table_iter_init(&it, d->imgs);
  while (g_hash_table_iter_next(&it, NULL, &v)) if (((Img *)v)->stamp + 3 < d->lay_stamp) g_hash_table_iter_remove(&it);
}

static gboolean plain_jpeg(const guchar *p, gsize n) {
  if (n < 4 || p[0] != 0xFF || p[1] != 0xD8) return FALSE;
  for (gsize i = 2; i + 9 < n && p[i] == 0xFF; ) {
    guchar m = p[i + 1];
    if (m == 0xFF) { i++; continue; }
    if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) return (m == 0xC0 || m == 0xC1 || m == 0xC2) && p[i + 4] == 8 && (p[i + 9] == 1 || p[i + 9] == 3);
    if (m == 0xDA) break;
    i += 2 + (p[i + 2] << 8 | p[i + 3]);
  }
  return FALSE;
}

static void draw_picture(WDoc *d, cairo_t *cr, GBytes *bytes, const float crop[4], double x, double y, double w, double h) {
  double fw = w, fh = h, fx = x, fy = y;
  if (crop && (crop[0] || crop[1] || crop[2] || crop[3]) && crop[0] + crop[2] < 0.98 && crop[1] + crop[3] < 0.98) {
    fw = w / (1 - crop[0] - crop[2]);
    fh = h / (1 - crop[1] - crop[3]);
    fx = x - fw * crop[0];
    fy = y - fh * crop[1];
  }
  int pw = CLAMP((int)round(fw / d->px), 1, 8000), ph = CLAMP((int)round(fh / d->px), 1, 8000);
  if (!d->imgs) d->imgs = g_hash_table_new_full(NULL, NULL, (GDestroyNotify)g_bytes_unref, img_free);
  Img *im = g_hash_table_lookup(d->imgs, bytes);
  if (!im || im->w != pw || im->h != ph) {
    GdkPixbuf *pb = wv_load_image(bytes, pw, ph);
    im = g_new0(Img, 1);
    im->w = pw; im->h = ph;
    if (pb) {
      im->s = gdk_cairo_surface_create_from_pixbuf(pb, 1, NULL);
      gsize n = 0;
      const guchar *raw = d->printing ? g_bytes_get_data(bytes, &n) : NULL;
      if (raw && plain_jpeg(raw, n))
        cairo_surface_set_mime_data(im->s, CAIRO_MIME_TYPE_JPEG, raw, n, (cairo_destroy_func_t)g_bytes_unref, g_bytes_ref(bytes));
      im->size = (gsize)cairo_image_surface_get_stride(im->s) * cairo_image_surface_get_height(im->s);
      g_object_unref(pb);
    }
    g_hash_table_insert(d->imgs, g_bytes_ref(bytes), im);
    im->stamp = d->lay_stamp;
    img_trim(d);
  }
  im->stamp = d->lay_stamp;
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  if (im->s) {
    cairo_translate(cr, fx, fy);
    cairo_scale(cr, fw / cairo_image_surface_get_width(im->s), fh / cairo_image_surface_get_height(im->s));
    cairo_set_source_surface(cr, im->s, 0, 0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
    cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
    cairo_paint(cr);
  } else {
    cairo_set_source_rgb(cr, 0.95, 0.95, 0.95);
    cairo_paint(cr);
    cairo_set_source_rgb(cr, 0.8, 0.8, 0.8);
    cairo_set_line_width(cr, 1);
    cairo_rectangle(cr, x + .5, y + .5, w - 1, h - 1);
    cairo_stroke(cr);
  }
  cairo_restore(cr);
}

static void set_hex(cairo_t *cr, const char *hex) {
  unsigned v = strtoul(hex, NULL, 16);
  cairo_set_source_rgb(cr, ((v >> 16) & 255) / 255.0, ((v >> 8) & 255) / 255.0, (v & 255) / 255.0);
}

static void shape_path(cairo_t *cr, WShape *s, double x, double y, double w, double h) {
  cairo_new_path(cr);
  switch (s->kind) {
  case SH_ELLIPSE:
    if (w <= 0 || h <= 0) return;
    cairo_save(cr);
    cairo_translate(cr, x + w / 2, y + h / 2);
    cairo_scale(cr, w / 2, h / 2);
    cairo_arc(cr, 0, 0, 1, 0, 2 * G_PI);
    cairo_restore(cr);
    break;
  case SH_ROUND: {
    double r = MIN(w, h) * 0.1667;
    cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 1.5 * G_PI);
    cairo_close_path(cr);
    break;
  }
  case SH_TRI:
    cairo_move_to(cr, x + w / 2, y); cairo_line_to(cr, x + w, y + h); cairo_line_to(cr, x, y + h);
    cairo_close_path(cr);
    break;
  case SH_DIAMOND:
    cairo_move_to(cr, x + w / 2, y); cairo_line_to(cr, x + w, y + h / 2); cairo_line_to(cr, x + w / 2, y + h); cairo_line_to(cr, x, y + h / 2);
    cairo_close_path(cr);
    break;
  case SH_ARROW: {
    double hd = MIN(w, h * 0.5);
    cairo_move_to(cr, x, y + h * .25); cairo_line_to(cr, x + w - hd, y + h * .25); cairo_line_to(cr, x + w - hd, y);
    cairo_line_to(cr, x + w, y + h / 2);
    cairo_line_to(cr, x + w - hd, y + h); cairo_line_to(cr, x + w - hd, y + h * .75); cairo_line_to(cr, x, y + h * .75);
    cairo_close_path(cr);
    break;
  }
  case SH_LINE: cairo_move_to(cr, x, y); cairo_line_to(cr, x + w, y + h); break;
  default: cairo_rectangle(cr, x, y, w, h);
  }
}

void wv_draw_obj(WDoc *d, cairo_t *cr, WObj *o, double x, double y, double w, double h) {
  if (o->img) { draw_picture(d, cr, o->img, o->crop, x, y, w, h); return; }
  if (o->chart) {
    cairo_save(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, 96 / 72.0, 96 / 72.0);
    od_chart_render(o->chart, cr, 0, 0, w * .75, h * .75);
    cairo_restore(cr);
    return;
  }
  for (guint i = 0; o->shapes && i < o->shapes->len; i++) {
    WShape *s = o->shapes->pdata[i];
    double sx = x + s->x * w, sy = y + s->y * h, sw = s->w * w, sh = s->h * h;
    cairo_save(cr);
    if (s->fliph || s->flipv || s->rot) {
      cairo_translate(cr, sx + sw / 2, sy + sh / 2);
      cairo_rotate(cr, s->rot * G_PI / 180);
      cairo_scale(cr, s->fliph ? -1 : 1, s->flipv ? -1 : 1);
      cairo_translate(cr, -sx - sw / 2, -sy - sh / 2);
    }
    if (s->kind == SH_PIC) draw_picture(d, cr, s->img, NULL, sx, sy, sw, sh);
    else {
      shape_path(cr, s, sx, sy, sw, sh);
      if (s->fill && s->kind != SH_LINE) { set_hex(cr, s->fill); cairo_fill_preserve(cr); }
      if (s->line) { set_hex(cr, s->line); cairo_set_line_width(cr, MAX(d->px, s->lw)); cairo_stroke(cr); }
      cairo_new_path(cr);
    }
    cairo_restore(cr);
  }
}

typedef struct {
  WDoc *d;
  OdZip *zip;
  const char *dir;
  GHashTable *rels;
  void (*text)(gpointer ctx, WFlow *f, xmlNodePtr txbx);
  gpointer ctx;
  WObj *o;
} DC;

static double num(xmlNodePtr n, const char *a, double def) {
  char *v = n ? od_xml_attr(n, a) : NULL;
  double r = v && *v ? g_ascii_strtod(v, NULL) : def;
  g_free(v);
  return r;
}

static gboolean attr_is(xmlNodePtr n, const char *a, const char *want) {
  char *v = n ? od_xml_attr(n, a) : NULL;
  gboolean r = v && !strcmp(v, want);
  g_free(v);
  return r;
}

static GBytes *part(DC *c, xmlNodePtr n, const char *attr) {
  char *rid = n ? od_xml_attr(n, attr) : NULL;
  const char *t = rid ? g_hash_table_lookup(c->rels, rid) : NULL;
  g_free(rid);
  if (!t) return NULL;
  char *p = t[0] == '/' ? g_strdup(t + 1) : g_build_filename(c->dir, t, NULL), *q;
  while ((q = strstr(p, "/../"))) {
    char *s = q - 1;
    while (s > p && *s != '/') s--;
    if (*s == '/') s++;
    memmove(s, q + 4, strlen(q + 4) + 1);
  }
  GBytes *b = od_zip_get(c->zip, p);
  g_free(p);
  return b;
}

static const char *color(DC *c, xmlNodePtr fill) {
  OD_XML_FOREACH(k, fill) {
    char *v = od_xml_attr(k, "val");
    const char *hex = NULL;
    if (od_xml_is(k, "srgbClr")) hex = v;
    else if (od_xml_is(k, "sysClr")) { g_free(v); v = od_xml_attr(k, "lastClr"); hex = v; }
    else if (od_xml_is(k, "prstClr")) hex = !g_strcmp0(v, "white") ? "FFFFFF" : !g_strcmp0(v, "red") ? "FF0000" : "000000";
    else if (od_xml_is(k, "schemeClr") && v) {
      static const struct { const char *n; int i; const char *def; } m[] = {
        {"dk1", 0, "000000"}, {"tx1", 0, "000000"}, {"lt1", 1, "FFFFFF"}, {"bg1", 1, "FFFFFF"}, {"dk2", 2, "44546A"}, {"tx2", 2, "44546A"},
        {"lt2", 3, "E7E6E6"}, {"bg2", 3, "E7E6E6"}, {"accent1", 4, "4472C4"}, {"accent2", 5, "ED7D31"}, {"accent3", 6, "A5A5A5"},
        {"accent4", 7, "FFC000"}, {"accent5", 8, "5B9BD5"}, {"accent6", 9, "70AD47"}, {"hlink", 10, "0563C1"}, {"folHlink", 11, "954F72"},
      };
      for (guint i = 0; i < G_N_ELEMENTS(m); i++)
        if (!strcmp(v, m[i].n)) hex = c->d->theme_col[m[i].i] ? c->d->theme_col[m[i].i] : m[i].def;
    }
    if (!hex || strlen(hex) != 6) { g_free(v); continue; }
    unsigned x = strtoul(hex, NULL, 16);
    double rgb[3] = {((x >> 16) & 255) / 255.0, ((x >> 8) & 255) / 255.0, (x & 255) / 255.0};
    gboolean clear = FALSE;
    OD_XML_FOREACH(md, k) {
      double a = num(md, "val", 100000) / 100000;
      for (int i = 0; i < 3; i++) {
        if (od_xml_is(md, "lumMod") || od_xml_is(md, "shade")) rgb[i] *= a;
        else if (od_xml_is(md, "lumOff")) rgb[i] += a;
        else if (od_xml_is(md, "tint")) rgb[i] = 1 - (1 - rgb[i]) * a;
      }
      if (od_xml_is(md, "alpha") && a < 0.02) clear = TRUE;
    }
    g_free(v);
    if (clear) return NULL;
    char out[8];
    g_snprintf(out, sizeof out, "%02X%02X%02X", (int)(CLAMP(rgb[0], 0, 1) * 255 + .5), (int)(CLAMP(rgb[1], 0, 1) * 255 + .5), (int)(CLAMP(rgb[2], 0, 1) * 255 + .5));
    return g_intern_string(out);
  }
  return NULL;
}

static int prst_kind(const char *p) {
  static const struct { const char *n; int k; } m[] = {
    {"rect", SH_RECT}, {"roundRect", SH_ROUND}, {"ellipse", SH_ELLIPSE}, {"line", SH_LINE}, {"straightConnector1", SH_LINE},
    {"triangle", SH_TRI}, {"rightArrow", SH_ARROW}, {"diamond", SH_DIAMOND}, {"flowChartDecision", SH_DIAMOND},
    {"flowChartAlternateProcess", SH_ROUND}, {"flowChartConnector", SH_ELLIPSE}, {"flowChartTerminator", SH_ROUND},
  };
  for (guint i = 0; p && i < G_N_ELEMENTS(m); i++) if (!strcmp(p, m[i].n)) return m[i].k;
  return SH_RECT;
}

static WFlow *shape_text(DC *c, xmlNodePtr txbx) {
  WFlow *f = wf_new(c->d, c->d->build_part);
  f->shape_obj = c->o;
  c->text(c->ctx, f, txbx);
  wf_seal(f);
  return f;
}

static void walk_shapes(DC *c, xmlNodePtr n, double fx, double fy, double sx, double sy, gboolean top) {
  if (od_xml_is(n, "wgp") || od_xml_is(n, "grpSp")) {
    xmlNodePtr xf = od_xml_child(od_xml_child(n, "grpSpPr"), "xfrm");
    xmlNodePtr off = od_xml_child(xf, "off"), ext = od_xml_child(xf, "ext"), co = od_xml_child(xf, "chOff"), ce = od_xml_child(xf, "chExt");
    double ew = MAX(1, num(ext, "cx", 1)), eh = MAX(1, num(ext, "cy", 1)), cw = MAX(1, num(ce, "cx", ew)), ch = MAX(1, num(ce, "cy", eh));
    double x0 = top ? 0 : fx + num(off, "x", 0) * sx, y0 = top ? 0 : fy + num(off, "y", 0) * sy;
    double kx = (top ? 1 : ew * sx) / cw, ky = (top ? 1 : eh * sy) / ch;
    double cx = num(co, "x", 0), cy = num(co, "y", 0);
    OD_XML_FOREACH(k, n) walk_shapes(c, k, x0 - cx * kx, y0 - cy * ky, kx, ky, FALSE);
    return;
  }
  gboolean pic = od_xml_is(n, "pic"), sp = od_xml_is(n, "wsp");
  if (!pic && !sp) return;
  xmlNodePtr pr = od_xml_child(n, "spPr"), xf = od_xml_child(pr, "xfrm");
  WShape *s = g_new0(WShape, 1);
  if (top) { s->w = s->h = 1; }
  else {
    xmlNodePtr off = od_xml_child(xf, "off"), ext = od_xml_child(xf, "ext");
    s->x = fx + num(off, "x", 0) * sx;
    s->y = fy + num(off, "y", 0) * sy;
    s->w = num(ext, "cx", 0) * sx;
    s->h = num(ext, "cy", 0) * sy;
  }
  s->rot = num(xf, "rot", 0) / 60000;
  s->fliph = attr_is(xf, "flipH", "1");
  s->flipv = attr_is(xf, "flipV", "1");
  if (pic) {
    s->kind = SH_PIC;
    s->img = part(c, od_xml_find(n, "blip"), "embed");
    if (!s->img) { g_free(s); return; }
    g_ptr_array_add(wo_shapes(c->o), s);
    return;
  }
  char *prst = od_xml_attr(od_xml_child(pr, "prstGeom"), "prst");
  s->kind = prst_kind(prst);
  g_free(prst);
  xmlNodePtr style = od_xml_child(n, "style"), f = od_xml_child(pr, "solidFill"), ln = od_xml_child(pr, "ln");
  if (f) s->fill = color(c, f);
  else if (od_xml_child(pr, "gradFill")) s->fill = color(c, od_xml_find(od_xml_child(pr, "gradFill"), "gs"));
  else if (!od_xml_child(pr, "noFill") && num(od_xml_child(style, "fillRef"), "idx", 0) > 0) s->fill = color(c, od_xml_child(style, "fillRef"));
  s->lw = ln ? EMU(num(ln, "w", 9525)) : 1;
  if (ln && od_xml_child(ln, "solidFill")) s->line = color(c, od_xml_child(ln, "solidFill"));
  else if (!(ln && od_xml_child(ln, "noFill")) && num(od_xml_child(style, "lnRef"), "idx", 0) > 0) s->line = color(c, od_xml_child(style, "lnRef"));
  xmlNodePtr body = od_xml_child(n, "bodyPr"), tx = od_xml_child(od_xml_child(n, "txbx"), "txbxContent");
  s->ins[0] = EMU(num(body, "lIns", 91440));
  s->ins[1] = EMU(num(body, "tIns", 45720));
  s->ins[2] = EMU(num(body, "rIns", 91440));
  s->ins[3] = EMU(num(body, "bIns", 45720));
  s->valign = attr_is(body, "anchor", "ctr") ? 1 : attr_is(body, "anchor", "b") ? 2 : 0;
  if (tx && c->text) s->flow = shape_text(c, tx);
  g_ptr_array_add(wo_shapes(c->o), s);
}

static void parse_pos(xmlNodePtr n, gint8 *rel, gint8 *al, int *off, gboolean horiz) {
  if (!n) return;
  char *r = od_xml_attr(n, "relativeFrom");
  if (r) {
    if (!strcmp(r, "page") || g_str_has_suffix(r, "Margin")) *rel = WREL_PAGE;
    else if (!strcmp(r, "margin")) *rel = WREL_MARGIN;
    else if (horiz) *rel = WREL_COLUMN;
    else *rel = !strcmp(r, "line") ? WREL_LINE : WREL_PARA;
  }
  g_free(r);
  xmlNodePtr a = od_xml_child(n, "align"), o = od_xml_child(n, "posOffset");
  if (a) {
    char *t = od_xml_text(a);
    *al = !strcmp(t, "center") ? 2 : !strcmp(t, "right") || !strcmp(t, "bottom") || !strcmp(t, "outside") ? 3 : 1;
    g_free(t);
  } else if (o) {
    char *t = od_xml_text(o);
    *off = atoi(t);
    g_free(t);
  }
}

WObj *wo_parse_drawing(WDoc *d, OdZip *zip, const char *dir, GHashTable *rels, xmlNodePtr raw, xmlNodePtr dr,
                       void (*text)(gpointer ctx, WFlow *f, xmlNodePtr txbx), gpointer ctx) {
  xmlNodePtr box = od_xml_child(dr, "inline");
  gboolean anchor = FALSE;
  if (!box) { box = od_xml_child(dr, "anchor"); anchor = box != NULL; }
  xmlNodePtr gd = od_xml_child(od_xml_child(box, "graphic"), "graphicData");
  if (!gd) return NULL;
  WObj *o = wo_new(WO_IMAGE);
  DC c = {d, zip, dir, rels, text, ctx, o};
  OD_XML_FOREACH(k, gd) {
    if (od_xml_is(k, "pic")) {
      o->img = part(&c, od_xml_find(k, "blip"), "embed");
      xmlNodePtr sr = od_xml_find(k, "srcRect");
      static const char *sd[] = {"l", "t", "r", "b"};
      for (int i = 0; sr && i < 4; i++) o->crop[i] = num(sr, sd[i], 0) / 100000;
    } else if (od_xml_is(k, "chart")) {
      o->chart_xml = part(&c, k, "id");
      if (o->chart_xml) o->chart = wo_chart(d, o->chart_xml);
    } else walk_shapes(&c, k, 0, 0, 1, 1, TRUE);
    break;
  }
  if (!wo_drawn(o)) { wo_unref(o); return NULL; }
  o->in_run = TRUE;
  o->xml = wx_dump(raw);
  xmlNodePtr ext = od_xml_child(box, "extent");
  o->g.cx = (int)num(ext, "cx", 914400);
  o->g.cy = (int)num(ext, "cy", 914400);
  if (!anchor) return o;
  o->floating = TRUE;
  o->behind = attr_is(box, "behindDoc", "1") || attr_is(box, "behindDoc", "true");
  o->g.rel_v = WREL_PARA;
  parse_pos(od_xml_child(box, "positionH"), &o->g.rel_h, &o->g.al_h, &o->g.fx, TRUE);
  parse_pos(od_xml_child(box, "positionV"), &o->g.rel_v, &o->g.al_v, &o->g.fy, FALSE);
  o->g.wrap = od_xml_child(box, "wrapTopAndBottom") ? WWRAP_TOPBOTTOM
            : od_xml_child(box, "wrapSquare") || od_xml_child(box, "wrapTight") || od_xml_child(box, "wrapThrough") ? WWRAP_SQUARE : WWRAP_NONE;
  static const char *da[] = {"distL", "distT", "distR", "distB"};
  for (int i = 0; i < 4; i++) o->dist[i] = (int)num(box, da[i], 0);
  return o;
}

static double css_px(const char *v) {
  char *e;
  double x = g_ascii_strtod(v, &e);
  if (g_str_has_prefix(e, "in")) return x * 96;
  if (g_str_has_prefix(e, "cm")) return x * 96 / 2.54;
  if (g_str_has_prefix(e, "mm")) return x * 96 / 25.4;
  if (g_str_has_prefix(e, "px")) return x;
  return x * 96 / 72;
}

static const char *vml_color(xmlNodePtr n, const char *attr) {
  char *v = od_xml_attr(n, attr);
  const char *r = NULL;
  if (v && v[0] == '#') {
    char hex[8] = "";
    int len = strcspn(v + 1, " [");
    if (len == 6) { g_strlcpy(hex, v + 1, 7); r = g_intern_string(hex); }
    else if (len == 3) { for (int i = 0; i < 3; i++) hex[2 * i] = hex[2 * i + 1] = v[1 + i]; r = g_intern_string(hex); }
  } else if (v) {
    char name[32];
    g_strlcpy(name, v, MIN(sizeof name, strcspn(v, " [") + 1));
    GdkRGBA c;
    if (gdk_rgba_parse(&c, name)) {
      char hex[8];
      g_snprintf(hex, sizeof hex, "%02X%02X%02X", (int)(c.red * 255), (int)(c.green * 255), (int)(c.blue * 255));
      r = g_intern_string(hex);
    }
  }
  g_free(v);
  return r;
}

WObj *wo_parse_vml(WDoc *d, OdZip *zip, const char *dir, GHashTable *rels, xmlNodePtr raw,
                   void (*text)(gpointer ctx, WFlow *f, xmlNodePtr txbx), gpointer ctx) {
  xmlNodePtr sh = NULL, im = od_xml_find(raw, "imagedata");
  static const char *els[] = {"shape", "rect", "roundrect", "oval", "line"};
  int which = 0;
  if (od_xml_find(raw, "group") && !im) return NULL;
  for (guint i = 0; i < G_N_ELEMENTS(els) && !sh; i++) if ((sh = od_xml_find(raw, els[i]))) which = i;
  if (!sh) return NULL;
  WObj *o = wo_new(WO_IMAGE);
  DC c = {d, zip, dir, rels, text, ctx, o};
  o->g.cx = o->g.cy = 914400;
  o->g.rel_v = WREL_PARA;
  char *style = od_xml_attr(sh, "style");
  char **ps = g_strsplit(style ? style : "", ";", -1);
  for (char **p = ps; *p; p++) {
    char *v = strchr(*p, ':');
    if (!v) continue;
    *v++ = 0;
    char *k = g_strstrip(*p);
    v = g_strstrip(v);
    if (!strcmp(k, "width")) o->g.cx = (int)(css_px(v) * 9525);
    else if (!strcmp(k, "height")) o->g.cy = (int)(css_px(v) * 9525);
    else if (!strcmp(k, "margin-left")) o->g.fx = (int)(css_px(v) * 9525);
    else if (!strcmp(k, "margin-top")) o->g.fy = (int)(css_px(v) * 9525);
    else if (!strcmp(k, "position")) o->floating = !strcmp(v, "absolute");
    else if (!strcmp(k, "z-index")) o->behind = v[0] == '-';
    else if (!strcmp(k, "mso-position-horizontal-relative")) o->g.rel_h = !strcmp(v, "page") ? WREL_PAGE : !strcmp(v, "margin") ? WREL_MARGIN : WREL_COLUMN;
    else if (!strcmp(k, "mso-position-vertical-relative")) o->g.rel_v = !strcmp(v, "page") ? WREL_PAGE : !strcmp(v, "margin") ? WREL_MARGIN : WREL_PARA;
    else if (!strcmp(k, "mso-position-horizontal")) o->g.al_h = !strcmp(v, "center") ? 2 : !strcmp(v, "right") ? 3 : !strcmp(v, "left") ? 1 : 0;
    else if (!strcmp(k, "mso-position-vertical")) o->g.al_v = !strcmp(v, "center") ? 2 : !strcmp(v, "bottom") ? 3 : !strcmp(v, "top") ? 1 : 0;
  }
  g_strfreev(ps);
  g_free(style);
  xmlNodePtr wrap = od_xml_find(raw, "wrap");
  if (wrap) o->g.wrap = attr_is(wrap, "type", "topAndBottom") ? WWRAP_TOPBOTTOM : attr_is(wrap, "type", "none") ? WWRAP_NONE : WWRAP_SQUARE;
  if (im) o->img = part(&c, im, "id");
  else if (od_xml_find(sh, "textpath")) ;
  else {
    WShape *s = g_new0(WShape, 1);
    s->w = s->h = 1;
    s->kind = which == 2 ? SH_ROUND : which == 3 ? SH_ELLIPSE : which == 4 ? SH_LINE : SH_RECT;
    if (!attr_is(sh, "filled", "f") && !attr_is(sh, "filled", "false")) { s->fill = vml_color(sh, "fillcolor"); if (!s->fill) s->fill = "FFFFFF"; }
    if (!attr_is(sh, "stroked", "f") && !attr_is(sh, "stroked", "false")) { s->line = vml_color(sh, "strokecolor"); if (!s->line) s->line = "000000"; }
    char *lw = od_xml_attr(sh, "strokeweight");
    s->lw = lw ? css_px(lw) : 1;
    g_free(lw);
    s->ins[0] = s->ins[2] = 9.6;
    s->ins[1] = s->ins[3] = 4.8;
    xmlNodePtr tx = od_xml_find(sh, "txbxContent");
    if (tx && text) s->flow = shape_text(&c, tx);
    g_ptr_array_add(wo_shapes(o), s);
  }
  if (!wo_drawn(o)) { wo_unref(o); return NULL; }
  o->in_run = TRUE;
  o->xml = wx_dump(raw);
  return o;
}
