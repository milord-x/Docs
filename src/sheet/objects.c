#include "objects.h"
#include "emf.h"
#include "formula.h"
#include "../chart/chart.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <string.h>

typedef struct { cairo_surface_t *s; double w, h, scale; } Shot;

struct ShObjects {
  ShBook *book;
  gboolean print;
  GHashTable *shots;
  GHashTable *fresh;
};

void sh_objects_for_print(ShObjects *o) { o->print = TRUE; }

static void shot_free(gpointer p) { cairo_surface_destroy(((Shot *)p)->s); g_free(p); }

ShObjects *sh_objects_new(ShBook *book) {
  ShObjects *o = g_new0(ShObjects, 1);
  o->book = book;
  o->shots = g_hash_table_new_full(g_direct_hash, g_direct_equal, (GDestroyNotify)sh_media_unref, shot_free);
  o->fresh = g_hash_table_new_full(g_direct_hash, g_direct_equal, (GDestroyNotify)sh_media_unref, NULL);
  return o;
}

void sh_objects_free(ShObjects *o) {
  if (!o) return;
  g_hash_table_destroy(o->shots);
  g_hash_table_destroy(o->fresh);
  g_free(o);
}

void sh_objects_stale(ShObjects *o) {
  g_hash_table_remove_all(o->shots);
  g_hash_table_remove_all(o->fresh);
}

static void rgb(cairo_t *cr, guint32 c) { cairo_set_source_rgb(cr, ((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0); }

static GdkRGBA rgba(guint32 c) { return (GdkRGBA){((c >> 16) & 255) / 255.0, ((c >> 8) & 255) / 255.0, (c & 255) / 255.0, 1}; }

typedef struct { ShBook *book; ShSheet *home; } Res;

static gboolean resolve(const char *ref, GPtrArray *texts, GArray *values, char **fmt, gpointer data) {
  Res *x = data;
  GArray *areas = g_array_new(FALSE, FALSE, sizeof(ShArea));
  char *f = sh_formula_from_xlsx(ref);
  gboolean ok = sh_ref_areas(x->book, x->home, f, areas);
  g_free(f);
  double cells = 0;
  for (guint i = 0; ok && i < areas->len; i++) {
    const ShRange *g = &g_array_index(areas, ShArea, i).range;
    cells += (double)(g->r2 - g->r1 + 1) * (g->c2 - g->c1 + 1);
  }
  if (cells > 200000) ok = FALSE;
  for (guint i = 0; ok && i < areas->len; i++) {
    const ShArea *a = &g_array_index(areas, ShArea, i);
    if (!sh_book_ensure_loaded(x->book, a->sheet, NULL)) { ok = FALSE; break; }
    for (int r = a->range.r1; r <= a->range.r2; r++)
      for (int c = a->range.c1; c <= a->range.c2; c++) {
        const ShRow *row = sh_row(a->sheet, r);
        if ((row && row->hidden) || (c < (int)a->sheet->cols->len && g_array_index(a->sheet->cols, ShCol, c).hidden)) continue;
        const ShCell *cell = sh_cell(a->sheet, r, c);
        gboolean empty = !cell || cell->type == SH_EMPTY;
        double v = !empty && (cell->type == SH_NUM || cell->type == SH_BOOL) ? cell->v.num : NAN;
        if (fmt && !*fmt && !isnan(v)) {
          const char *code = sh_book_get_style(x->book, cell->style)->numfmt;
          *fmt = g_strdup(code ? code : "General");
        }
        g_ptr_array_add(texts, empty ? NULL : sh_cell_display(x->book, cell, NULL));
        if (values) g_array_append_val(values, v);
      }
  }
  g_array_free(areas, TRUE);
  return ok;
}

OdChart *sh_chart_load(ShBook *book, ShSheet *home, GBytes *xml) {
  guint32 t[12];
  const char *major, *minor;
  sh_xlsx_theme(book, t, &major, &minor);
  OdChartTheme th = {.lt1 = rgba(t[0]), .dk1 = rgba(t[1]), .lt2 = rgba(t[2]), .dk2 = rgba(t[3]), .major_font = major, .minor_font = minor};
  for (int i = 0; i < 6; i++) th.accent[i] = rgba(t[4 + i]);
  OdChart *c = od_chart_parse(xml, &th, NULL);
  if (!c) return NULL;
  GdkRGBA white = {1, 1, 1, 1}, grey = rgba(0xD9D9D9);
  od_chart_set_background(c, &white, &grey);
  Res r = {book, home};
  od_chart_refresh(c, resolve, &r);
  return c;
}

static OdChart *chart_of(ShObjects *o, ShSheet *home, ShMedia *m) {
  if (m->failed || !m->bytes) return NULL;
  if (!m->chart) {
    if (!(m->chart = sh_chart_load(o->book, home, m->bytes))) { m->failed = TRUE; return NULL; }
    g_hash_table_add(o->fresh, sh_media_ref(m));
  } else if (!g_hash_table_contains(o->fresh, m)) {
    Res r = {o->book, home};
    od_chart_refresh(m->chart, resolve, &r);
    g_hash_table_add(o->fresh, sh_media_ref(m));
  }
  return m->chart;
}

static void placeholder(cairo_t *cr, const char *label, double x, double y, double w, double h) {
  rgb(cr, 0xF3F4F6);
  cairo_rectangle(cr, x, y, w, h);
  cairo_fill_preserve(cr);
  rgb(cr, 0xC5C9CF);
  cairo_set_line_width(cr, 1);
  cairo_stroke(cr);
  PangoLayout *l = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = pango_font_description_from_string("Noto Sans 9");
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_text(l, label, -1);
  pango_layout_set_width(l, (int)(MAX(w - 8, 1) * PANGO_SCALE));
  pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
  pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
  int lw, lh;
  pango_layout_get_pixel_size(l, &lw, &lh);
  if (lh < h) {
    rgb(cr, 0x70757A);
    cairo_move_to(cr, x + 4, y + (h - lh) / 2);
    pango_cairo_show_layout(cr, l);
  }
  g_object_unref(l);
}

static void draw_chart(ShObjects *o, cairo_t *cr, ShSheet *sheet, const ShObject *ob, double x, double y, double w, double h, double zoom) {
  OdChart *c = ob->media ? chart_of(o, sheet, ob->media) : NULL;
  if (!c) { placeholder(cr, _("Диаграмма этого типа не поддерживается"), x, y, w, h); return; }
  if (o->print) {
    double k = zoom * 96.0 / 72.0;
    cairo_rectangle(cr, x, y, w, h);
    cairo_clip(cr);
    cairo_translate(cr, x, y);
    cairo_scale(cr, k, k);
    od_chart_render(c, cr, 0, 0, w / k, h / k);
    return;
  }
  double sx = 1, sy = 1;
  cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
  x = round(x); y = round(y); w = round(w); h = round(h);
  Shot *s = g_hash_table_lookup(o->shots, ob->media);
  if (!s || s->w != w || s->h != h || s->scale != sx) {
    s = g_new0(Shot, 1);
    s->w = w; s->h = h; s->scale = sx;
    s->s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(1, (int)ceil(w * sx)), MAX(1, (int)ceil(h * sx)));
    cairo_surface_set_device_scale(s->s, sx, sx);
    cairo_t *c2 = cairo_create(s->s);
    double k = zoom * 96.0 / 72.0;
    cairo_scale(c2, k, k);
    od_chart_render(c, c2, 0, 0, w / k, h / k);
    cairo_destroy(c2);
    g_hash_table_replace(o->shots, sh_media_ref(ob->media), s);
  }
  cairo_set_source_surface(cr, s->s, x, y);
  cairo_rectangle(cr, x, y, w, h);
  cairo_fill(cr);
}

static cairo_surface_t *image_of(ShMedia *m, double w, double h) {
  if (m->vector && m->surface) {
    int have = cairo_image_surface_get_width(m->surface);
    if (w <= have * 1.05 || have >= 4096) { if (w > have / 3.0) return m->surface; }
    cairo_surface_destroy(m->surface);
    m->surface = NULL;
    m->failed = FALSE;
  }
  if (m->surface || m->failed || !m->bytes) return m->surface;
  m->failed = TRUE;
  gsize n;
  gconstpointer d = g_bytes_get_data(m->bytes, &n);
  if (od_emf_is(d, n)) {
    m->vector = TRUE;
    double k = MIN(1, 4096 / MAX(MAX(w, h), 1));
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(1, (int)ceil(w * k)), MAX(1, (int)ceil(h * k)));
    cairo_t *cr = cairo_create(s);
    gboolean ok = od_emf_draw(m->bytes, cr, 0, 0, cairo_image_surface_get_width(s), cairo_image_surface_get_height(s));
    cairo_destroy(cr);
    if (!ok) { cairo_surface_destroy(s); return NULL; }
    m->failed = FALSE;
    return m->surface = s;
  }
  GInputStream *in = g_memory_input_stream_new_from_bytes(m->bytes);
  GdkPixbuf *pb = gdk_pixbuf_new_from_stream(in, NULL, NULL), *up = NULL;
  g_object_unref(in);
  if (!pb) return NULL;
  up = gdk_pixbuf_apply_embedded_orientation(pb);
  m->surface = gdk_cairo_surface_create_from_pixbuf(up, 1, NULL);
  const char *turned = gdk_pixbuf_get_option(pb, "orientation");
  if (m->surface && n > 3 && !memcmp(d, "\xff\xd8\xff", 3) && gdk_pixbuf_get_n_channels(pb) == 3 && (!turned || !strcmp(turned, "1")))
    cairo_surface_set_mime_data(m->surface, CAIRO_MIME_TYPE_JPEG, d, n, (cairo_destroy_func_t)g_bytes_unref, g_bytes_ref(m->bytes));
  g_object_unref(up);
  g_object_unref(pb);
  if (m->surface) m->failed = FALSE;
  return m->surface;
}

static gboolean draw_metafile(cairo_t *cr, const ShObject *ob, double x, double y, double w, double h) {
  gsize n = 0;
  gconstpointer d = ob->media && ob->media->bytes ? g_bytes_get_data(ob->media->bytes, &n) : NULL;
  double sw = 1 - ob->crop[0] - ob->crop[2], sh = 1 - ob->crop[1] - ob->crop[3];
  if (!d || !od_emf_is(d, n) || sw < .01 || sh < .01) return FALSE;
  cairo_save(cr);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  gboolean ok = od_emf_draw(ob->media->bytes, cr, x - ob->crop[0] * w / sw, y - ob->crop[1] * h / sh, w / sw, h / sh);
  cairo_restore(cr);
  return ok;
}

static void draw_image(cairo_t *cr, const ShObject *ob, double x, double y, double w, double h) {
  double sx = 1, sy = 1, shown_w = 1 - ob->crop[0] - ob->crop[2], shown_h = 1 - ob->crop[1] - ob->crop[3];
  cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
  cairo_surface_t *s = ob->media && shown_w > .01 && shown_h > .01 ? image_of(ob->media, w * sx / shown_w, h * sy / shown_h) : NULL;
  if (!s) {
    const char *mime = ob->media ? ob->media->mime : NULL;
    placeholder(cr, mime && (strstr(mime, "emf") || strstr(mime, "wmf")) ? _("Рисунок EMF/WMF") : _("Рисунок"), x, y, w, h);
    return;
  }
  double iw = cairo_image_surface_get_width(s), ih = cairo_image_surface_get_height(s);
  double cw = iw * (1 - ob->crop[0] - ob->crop[2]), ch = ih * (1 - ob->crop[1] - ob->crop[3]);
  if (cw < 1 || ch < 1) return;
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, w / cw, h / ch);
  cairo_set_source_surface(cr, s, -ob->crop[0] * iw, -ob->crop[1] * ih);
  cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
  cairo_paint(cr);
}

gboolean sh_media_draw_fit(cairo_t *cr, ShMedia *m, double x, double y, double w, double h) {
  double iw = 0, ih = 0;
  if (!m->bytes || !od_emf_size(m->bytes, &iw, &ih)) {
    cairo_surface_t *s = image_of(m, w, h);
    iw = s ? cairo_image_surface_get_width(s) : 0; ih = s ? cairo_image_surface_get_height(s) : 0;
  }
  if (iw < 1 || ih < 1 || w < 1 || h < 1) return iw >= 1 && ih >= 1;
  double k = MIN(w / iw, h / ih);
  ShObject ob = {.kind = SH_OBJ_IMAGE, .media = m};
  cairo_save(cr);
  draw_image(cr, &ob, x + (w - iw * k) / 2, y + (h - ih * k) / 2, iw * k, ih * k);
  cairo_restore(cr);
  return TRUE;
}

static void round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
  r = MIN(r, MIN(w, h) / 2);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 1.5 * G_PI);
  cairo_close_path(cr);
}

static void poly(cairo_t *cr, double x, double y, double w, double h, const double (*p)[2], int n) {
  for (int i = 0; i < n; i++) cairo_line_to(cr, x + p[i][0] * w, y + p[i][1] * h);
  cairo_close_path(cr);
}

static void draw_shape(cairo_t *cr, const ShObject *ob, double x, double y, double w, double h, double zoom) {
  const char *g = ob->geom ? ob->geom : "rect";
  gboolean line = !strcmp(g, "line") || strstr(g, "Connector");
  static const double right[][2] = {{0, .25}, {.65, .25}, {.65, 0}, {1, .5}, {.65, 1}, {.65, .75}, {0, .75}},
    left[][2] = {{1, .25}, {.35, .25}, {.35, 0}, {0, .5}, {.35, 1}, {.35, .75}, {1, .75}},
    up[][2] = {{.25, 1}, {.25, .35}, {0, .35}, {.5, 0}, {1, .35}, {.75, .35}, {.75, 1}},
    down[][2] = {{.25, 0}, {.25, .65}, {0, .65}, {.5, 1}, {1, .65}, {.75, .65}, {.75, 0}},
    tri[][2] = {{.5, 0}, {1, 1}, {0, 1}}, rtri[][2] = {{0, 0}, {1, 1}, {0, 1}}, dia[][2] = {{.5, 0}, {1, .5}, {.5, 1}, {0, .5}},
    para[][2] = {{.25, 0}, {1, 0}, {.75, 1}, {0, 1}}, penta[][2] = {{0, 0}, {.75, 0}, {1, .5}, {.75, 1}, {0, 1}},
    chev[][2] = {{0, 0}, {.7, 0}, {1, .5}, {.7, 1}, {0, 1}, {.3, .5}}, hexa[][2] = {{.22, 0}, {.78, 0}, {1, .5}, {.78, 1}, {.22, 1}, {0, .5}};
  #define P(a) poly(cr, x, y, w, h, a, G_N_ELEMENTS(a))
  cairo_new_path(cr);
  if (line) { cairo_move_to(cr, x, y); cairo_line_to(cr, x + w, y + h); }
  else if (!strcmp(g, "ellipse")) { cairo_save(cr); cairo_translate(cr, x + w / 2, y + h / 2); cairo_scale(cr, MAX(w, 1) / 2, MAX(h, 1) / 2); cairo_arc(cr, 0, 0, 1, 0, 2 * G_PI); cairo_restore(cr); }
  else if (g_str_has_prefix(g, "roundRect") || !strcmp(g, "wedgeRoundRectCallout")) round_rect(cr, x, y, w, h, MIN(w, h) * .1667);
  else if (!strcmp(g, "rightArrow")) P(right);
  else if (!strcmp(g, "leftArrow")) P(left);
  else if (!strcmp(g, "upArrow")) P(up);
  else if (!strcmp(g, "downArrow")) P(down);
  else if (!strcmp(g, "triangle")) P(tri);
  else if (!strcmp(g, "rtTriangle")) P(rtri);
  else if (!strcmp(g, "diamond") || !strcmp(g, "flowChartDecision")) P(dia);
  else if (!strcmp(g, "parallelogram")) P(para);
  else if (!strcmp(g, "homePlate")) P(penta);
  else if (!strcmp(g, "chevron")) P(chev);
  else if (!strcmp(g, "hexagon")) P(hexa);
  else cairo_rectangle(cr, x, y, w, h);
  if (ob->fill && !line) { rgb(cr, ob->fill); cairo_fill_preserve(cr); }
  if (ob->line) { rgb(cr, ob->line); cairo_set_line_width(cr, MAX(1, ob->line_w * zoom)); cairo_stroke_preserve(cr); }
  cairo_new_path(cr);
}

static void shape_text(cairo_t *cr, const ShObject *ob, double x, double y, double w, double h, double zoom) {
  if (!ob->text || !*ob->text) return;
  PangoLayout *l = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = pango_font_description_from_string("Calibri,Carlito,Liberation Sans,Noto Sans");
  pango_font_description_set_absolute_size(fd, (ob->text_size > 0 ? ob->text_size : 11) * 96 / 72 * zoom * PANGO_SCALE);
  if (ob->text_bold) pango_font_description_set_weight(fd, PANGO_WEIGHT_BOLD);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  double px = 9.6 * zoom, py = 4.8 * zoom;
  pango_layout_set_width(l, (int)(MAX(w - 2 * px, 1) * PANGO_SCALE));
  pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_alignment(l, ob->text_center ? PANGO_ALIGN_CENTER : PANGO_ALIGN_LEFT);
  pango_layout_set_text(l, ob->text, -1);
  int lw, lh;
  pango_layout_get_pixel_size(l, &lw, &lh);
  cairo_rectangle(cr, x, y, w, h);
  cairo_clip(cr);
  rgb(cr, ob->text_color ? ob->text_color : 0);
  cairo_move_to(cr, x + px, ob->text_center ? y + MAX(py, (h - lh) / 2) : y + py);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

void sh_object_draw(ShObjects *o, cairo_t *cr, ShSheet *sheet, const ShObject *ob, double x, double y, double w, double h, double zoom) {
  if (w < 1 && h < 1) return;
  if (ob->sub[2] > 0 || ob->sub[3] > 0) {
    x += ob->sub[0] * w; y += ob->sub[1] * h;
    w *= ob->sub[2]; h *= ob->sub[3];
  }
  cairo_save(cr);
  if (ob->rotation || ob->flip_h || ob->flip_v) {
    cairo_translate(cr, x + w / 2, y + h / 2);
    cairo_rotate(cr, ob->rotation * G_PI / 180);
    if (ob->kind != SH_OBJ_CHART) cairo_scale(cr, ob->flip_h ? -1 : 1, ob->flip_v ? -1 : 1);
    cairo_translate(cr, -x - w / 2, -y - h / 2);
  }
  if (ob->kind == SH_OBJ_CHART) draw_chart(o, cr, sheet, ob, x, y, w, h, zoom);
  else if (ob->kind == SH_OBJ_IMAGE && o->print && draw_metafile(cr, ob, x, y, w, h)) ;
  else if (ob->kind == SH_OBJ_IMAGE) draw_image(cr, ob, x, y, w, h);
  else {
    draw_shape(cr, ob, x, y, w, h, zoom);
    if (ob->flip_h || ob->flip_v) {
      cairo_translate(cr, x + w / 2, y + h / 2);
      cairo_scale(cr, ob->flip_h ? -1 : 1, ob->flip_v ? -1 : 1);
      cairo_translate(cr, -x - w / 2, -y - h / 2);
    }
    shape_text(cr, ob, x, y, w, h, zoom);
  }
  cairo_restore(cr);
}
