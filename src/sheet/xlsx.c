#define _GNU_SOURCE
#include "platform/platform.h"
#include "xlsx-priv.h"
#include "crypt/crypt.h"
#include <libxml/xmlreader.h>
#include <fcntl.h>
#include <unistd.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>

static void xlsx_free(gpointer p) {
  Xlsx *x = p;
  od_zip_free(x->zip);
  if (x->src_fd >= 0) od_mem_close(x->src_fd);
  if (x->sst) g_ptr_array_unref(x->sst);
  if (x->dxfs) g_array_free(x->dxfs, TRUE);
  if (x->vm) g_ptr_array_unref(x->vm);
  g_array_free(x->sheet_ix, TRUE);
  g_free(x->major_font); g_free(x->minor_font);
  g_free(x);
}

static int snapshot_file(const char *path) { return od_mem_copy(od_plain_path(path)); }

OdZip *xl_base_zip(Xlsx *x, GError **error) {
  char *path = od_mem_path(x->src_fd);
  OdZip *z = od_zip_open(path, error);
  g_free(path);
  return z;
}

gboolean xl_attr_bool(xmlNodePtr n, const char *name, gboolean def) {
  char *v = od_xml_attr(n, name);
  gboolean r = v ? !strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "on") : def;
  g_free(v);
  return r;
}

double xl_attr_num(xmlNodePtr n, const char *name, double def) {
  char *v = od_xml_attr(n, name);
  double r = v && *v ? g_ascii_strtod(v, NULL) : def;
  g_free(v);
  return r;
}

static const guint32 default_indexed[64] = {
  0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF,
  0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF,
  0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080, 0xC0C0C0, 0x808080,
  0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF, 0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF,
  0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000, 0x008080, 0x0000FF,
  0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99,
  0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696,
  0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333,
};

static const guint32 default_theme[12] = {
  0xFFFFFF, 0x000000, 0xE7E6E6, 0x44546A, 0x4472C4, 0xED7D31,
  0xA5A5A5, 0xFFC000, 0x5B9BD5, 0x70AD47, 0x0563C1, 0x954F72,
};

static void rgb_to_hsl(guint32 rgb, double *h, double *s, double *l) {
  double r = ((rgb >> 16) & 255) / 255.0, g = ((rgb >> 8) & 255) / 255.0, b = (rgb & 255) / 255.0;
  double mx = MAX(r, MAX(g, b)), mn = MIN(r, MIN(g, b));
  *l = (mx + mn) / 2;
  if (mx == mn) { *h = *s = 0; return; }
  double d = mx - mn;
  *s = *l > 0.5 ? d / (2 - mx - mn) : d / (mx + mn);
  if (mx == r) *h = (g - b) / d + (g < b ? 6 : 0);
  else if (mx == g) *h = (b - r) / d + 2;
  else *h = (r - g) / d + 4;
  *h /= 6;
}

static double hue2rgb(double p, double q, double t) {
  if (t < 0) t += 1;
  if (t > 1) t -= 1;
  if (t < 1.0 / 6) return p + (q - p) * 6 * t;
  if (t < 0.5) return q;
  if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
  return p;
}

static guint32 hsl_to_rgb(double h, double s, double l) {
  double r, g, b;
  if (s == 0) r = g = b = l;
  else {
    double q = l < 0.5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
    r = hue2rgb(p, q, h + 1.0 / 3);
    g = hue2rgb(p, q, h);
    b = hue2rgb(p, q, h - 1.0 / 3);
  }
  return ((guint32)lround(r * 255) << 16) | ((guint32)lround(g * 255) << 8) | (guint32)lround(b * 255);
}

guint32 xl_tint(guint32 rgb, double tint) {
  if (tint == 0) return rgb;
  double h, s, l;
  rgb_to_hsl(rgb, &h, &s, &l);
  if (tint < 0) l = l * (1 + tint);
  else l = l * (1 - tint) + tint;
  return hsl_to_rgb(h, s, CLAMP(l, 0, 1));
}

guint32 xl_color(Xlsx *x, xmlNodePtr n) {
  if (!n) return 0;
  char *v;
  guint32 rgb = 0;
  gboolean have = FALSE;
  if ((v = od_xml_attr(n, "rgb"))) {
    int len = strlen(v);
    rgb = (guint32)strtoul(len > 6 ? v + len - 6 : v, NULL, 16);
    have = TRUE;
    g_free(v);
  } else if ((v = od_xml_attr(n, "theme"))) {
    int t = atoi(v);
    g_free(v);
    if (t >= 0 && t < 12) { rgb = x->theme[t]; have = TRUE; }
  } else if ((v = od_xml_attr(n, "indexed"))) {
    int i = atoi(v);
    g_free(v);
    if (i >= 0 && i < 64) { rgb = x->indexed[i]; have = TRUE; }
  }
  if (!have) return 0;
  if ((v = od_xml_attr(n, "tint"))) {
    rgb = xl_tint(rgb, g_ascii_strtod(v, NULL));
    g_free(v);
  }
  return SH_RGB(rgb);
}

static guint32 blend(guint32 fg, guint32 bg, double a) {
  guint32 r = 0;
  for (int sh = 0; sh <= 16; sh += 8) {
    double c = ((fg >> sh) & 255) * a + ((bg >> sh) & 255) * (1 - a);
    r |= ((guint32)lround(c) & 255) << sh;
  }
  return SH_RGB(r);
}

char *xl_resolve(const char *base_dir, const char *target) {
  if (!target) return NULL;
  if (*target == '/') return g_strdup(target + 1);
  char *joined = g_build_filename(base_dir, target, NULL);
  char **parts = g_strsplit(joined, "/", -1);
  GPtrArray *out = g_ptr_array_new();
  for (int i = 0; parts[i]; i++) {
    if (!*parts[i] || !strcmp(parts[i], ".")) continue;
    if (!strcmp(parts[i], "..")) { if (out->len) g_ptr_array_remove_index(out, out->len - 1); continue; }
    g_ptr_array_add(out, parts[i]);
  }
  g_ptr_array_add(out, NULL);
  char *r = g_strjoinv("/", (char **)out->pdata);
  g_ptr_array_free(out, TRUE);
  g_strfreev(parts);
  g_free(joined);
  return r;
}

char *xl_rels_path(const char *part) {
  if (!*part) return g_strdup("_rels/.rels");
  char *dir = g_path_get_dirname(part), *base = g_path_get_basename(part);
  char *r = !strcmp(dir, ".") ? g_strdup_printf("_rels/%s.rels", base) : g_strdup_printf("%s/_rels/%s.rels", dir, base);
  g_free(dir); g_free(base);
  return r;
}

void xl_rels_free(Rels *r) {
  g_hash_table_destroy(r->by_id);
  g_hash_table_destroy(r->by_type);
  g_hash_table_destroy(r->external);
}

void xl_rels_load(OdZip *zip, const char *part, Rels *out) {
  out->by_id = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  out->by_type = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  out->external = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  char *rp = xl_rels_path(part);
  GBytes *b = od_zip_get(zip, rp);
  g_free(rp);
  xmlDocPtr doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  char *dir = g_path_get_dirname(part);
  if (!strcmp(dir, ".")) { g_free(dir); dir = g_strdup(""); }
  OD_XML_FOREACH(n, xmlDocGetRootElement(doc)) {
    if (!od_xml_is(n, "Relationship")) continue;
    char *id = od_xml_attr(n, "Id"), *target = od_xml_attr(n, "Target"), *type = od_xml_attr(n, "Type"),
         *mode = od_xml_attr(n, "TargetMode");
    if (id && target && g_strcmp0(mode, "External")) {
      char *full = xl_resolve(dir, target);
      if (type) {
        const char *slash = strrchr(type, '/');
        char *t = g_strdup(slash ? slash + 1 : type);
        if (!g_hash_table_contains(out->by_type, t)) g_hash_table_insert(out->by_type, t, g_strdup(full));
        else g_free(t);
      }
      g_hash_table_insert(out->by_id, id, full);
      id = NULL;
    } else if (id && target) {
      g_hash_table_insert(out->external, id, target);
      id = target = NULL;
    }
    g_free(id); g_free(target); g_free(type); g_free(mode);
  }
  g_free(dir);
  xmlFreeDoc(doc);
}

char *xl_workbook_part(OdZip *zip) {
  Rels r;
  xl_rels_load(zip, "", &r);
  char *wb = g_strdup(g_hash_table_lookup(r.by_type, "officeDocument"));
  xl_rels_free(&r);
  if (!wb && od_zip_has(zip, "xl/workbook.xml")) wb = g_strdup("xl/workbook.xml");
  return wb;
}

static void load_theme(Xlsx *x, const char *part) {
  memcpy(x->theme, default_theme, sizeof x->theme);
  if (!part) return;
  GBytes *b = od_zip_get(x->zip, part);
  xmlDocPtr doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  xmlNodePtr scheme = od_xml_find(xmlDocGetRootElement(doc), "clrScheme");
  static const char *names[] = {"lt1", "dk1", "lt2", "dk2", "accent1", "accent2", "accent3",
                                "accent4", "accent5", "accent6", "hlink", "folHlink"};
  for (int i = 0; i < 12 && scheme; i++) {
    xmlNodePtr n = od_xml_child(scheme, names[i]);
    xmlNodePtr c = n ? od_xml_child(n, NULL) : NULL;
    if (!c) continue;
    char *v = od_xml_attr(c, od_xml_is(c, "sysClr") ? "lastClr" : "val");
    if (v) x->theme[i] = (guint32)strtoul(v, NULL, 16);
    g_free(v);
  }
  xmlNodePtr fonts = od_xml_find(xmlDocGetRootElement(doc), "fontScheme");
  x->major_font = od_xml_attr(od_xml_child(od_xml_child(fonts, "majorFont"), "latin"), "typeface");
  x->minor_font = od_xml_attr(od_xml_child(od_xml_child(fonts, "minorFont"), "latin"), "typeface");
  xmlFreeDoc(doc);
}

typedef struct {
  const char *name; float size; guint32 color; guint8 b, i, u, s;
} Font;

static int elem_bool(xmlNodePtr n) {
  if (!n) return 0;
  char *v = od_xml_attr(n, "val");
  int r = !v || (strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "none"));
  g_free(v);
  return r;
}

int xl_border_style(const char *s) {
  if (!s || !*s || !strcmp(s, "none")) return SH_B_NONE;
  if (!strcmp(s, "thin")) return SH_B_THIN;
  if (!strcmp(s, "medium") || !strcmp(s, "mediumDashed") || !strcmp(s, "mediumDashDot") || !strcmp(s, "mediumDashDotDot") || !strcmp(s, "slantDashDot")) return SH_B_MEDIUM;
  if (!strcmp(s, "thick")) return SH_B_THICK;
  if (!strcmp(s, "dashed") || !strcmp(s, "dashDot") || !strcmp(s, "dashDotDot")) return SH_B_DASHED;
  if (!strcmp(s, "dotted")) return SH_B_DOTTED;
  if (!strcmp(s, "double")) return SH_B_DOUBLE;
  if (!strcmp(s, "hair")) return SH_B_HAIR;
  return SH_B_THIN;
}

void xl_parse_rpr(ShBook *book, Xlsx *x, xmlNodePtr rpr, ShRun *run) {
  memset(run, 0, sizeof *run);
  char *v = od_xml_attr(od_xml_child(rpr, "rFont"), "val");
  run->font = sh_intern(book, v);
  g_free(v);
  run->size = xl_attr_num(od_xml_child(rpr, "sz"), "val", 0);
  run->bold = elem_bool(od_xml_child(rpr, "b"));
  run->italic = elem_bool(od_xml_child(rpr, "i"));
  run->underline = elem_bool(od_xml_child(rpr, "u"));
  run->strike = elem_bool(od_xml_child(rpr, "strike"));
  run->color = xl_color(x, od_xml_child(rpr, "color"));
  if (run->color == SH_RGB(0)) run->color = 0;
  v = od_xml_attr(od_xml_child(rpr, "vertAlign"), "val");
  run->script = !g_strcmp0(v, "superscript") ? 1 : !g_strcmp0(v, "subscript") ? -1 : 0;
  g_free(v);
}

static int halign(const char *s) {
  if (!s) return SH_HA_GENERAL;
  if (!strcmp(s, "left")) return SH_HA_LEFT;
  if (!strcmp(s, "center")) return SH_HA_CENTER;
  if (!strcmp(s, "right")) return SH_HA_RIGHT;
  if (!strcmp(s, "fill")) return SH_HA_FILL;
  if (!strcmp(s, "justify") || !strcmp(s, "distributed")) return SH_HA_JUSTIFY;
  if (!strcmp(s, "centerContinuous")) return SH_HA_CENTER_SEL;
  return SH_HA_GENERAL;
}

static int valign(const char *s) {
  if (!s) return SH_VA_BOTTOM;
  if (!strcmp(s, "center")) return SH_VA_CENTER;
  if (!strcmp(s, "top")) return SH_VA_TOP;
  return SH_VA_BOTTOM;
}

static void load_styles(ShBook *book, Xlsx *x, const char *part) {
  memcpy(x->indexed, default_indexed, sizeof default_indexed);
  x->indexed[64] = 0x000000;
  x->indexed[65] = 0xFFFFFF;
  GBytes *bytes = part ? od_zip_get(x->zip, part) : NULL;
  xmlDocPtr doc = od_xml_parse(bytes);
  if (bytes) g_bytes_unref(bytes);
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;

  xmlNodePtr ic = od_xml_find(od_xml_child(root, "colors"), "indexedColors");
  int k = 0;
  OD_XML_FOREACH(n, ic) {
    char *v = od_xml_attr(n, "rgb");
    if (v && k < 64) x->indexed[k] = (guint32)strtoul(strlen(v) > 6 ? v + strlen(v) - 6 : v, NULL, 16);
    k++;
    g_free(v);
  }

  GHashTable *fmts = g_hash_table_new(g_direct_hash, g_direct_equal);
  OD_XML_FOREACH(n, od_xml_child(root, "numFmts")) {
    char *id = od_xml_attr(n, "numFmtId"), *code = od_xml_attr(n, "formatCode");
    if (id && code) g_hash_table_insert(fmts, GINT_TO_POINTER(atoi(id)), (gpointer)sh_intern(book, code));
    g_free(id); g_free(code);
  }

  GArray *fonts = g_array_new(FALSE, TRUE, sizeof(Font));
  OD_XML_FOREACH(n, od_xml_child(root, "fonts")) {
    Font f = {0};
    xmlNodePtr c;
    char *v;
    if ((c = od_xml_child(n, "name")) && (v = od_xml_attr(c, "val"))) { f.name = sh_intern(book, v); g_free(v); }
    if ((c = od_xml_child(n, "sz")) && (v = od_xml_attr(c, "val"))) { f.size = g_ascii_strtod(v, NULL); g_free(v); }
    f.b = elem_bool(od_xml_child(n, "b"));
    f.i = elem_bool(od_xml_child(n, "i"));
    f.u = elem_bool(od_xml_child(n, "u"));
    f.s = elem_bool(od_xml_child(n, "strike"));
    f.color = xl_color(x, od_xml_child(n, "color"));
    if (f.color == SH_RGB(0)) f.color = 0;
    g_array_append_val(fonts, f);
  }
  if (fonts->len) {
    Font *f0 = &g_array_index(fonts, Font, 0);
    if (f0->name) book->def_font = f0->name;
    if (f0->size > 0) book->def_size = f0->size;
  }

  GArray *fills = g_array_new(FALSE, TRUE, sizeof(guint32));
  OD_XML_FOREACH(n, od_xml_child(root, "fills")) {
    guint32 c = 0;
    xmlNodePtr pf = od_xml_child(n, "patternFill");
    if (pf) {
      char *pt = od_xml_attr(pf, "patternType");
      guint32 fg = xl_color(x, od_xml_child(pf, "fgColor")), bg = xl_color(x, od_xml_child(pf, "bgColor"));
      if (pt && !strcmp(pt, "solid")) c = fg ? fg : bg;
      else if (pt && strcmp(pt, "none") && strcmp(pt, "gray125") && strcmp(pt, "gray0625")) {
        double a = strstr(pt, "dark") ? 0.75 : strstr(pt, "medium") ? 0.5 : 0.25;
        if (fg) c = blend(fg, bg ? bg : 0xFFFFFF, a);
      } else if (pt && fg && (!strcmp(pt, "gray125") || !strcmp(pt, "gray0625")))
        c = blend(fg, bg ? bg : 0xFFFFFF, 0.125);
      g_free(pt);
    } else {
      xmlNodePtr gf = od_xml_child(n, "gradientFill");
      xmlNodePtr stop = gf ? od_xml_child(gf, "stop") : NULL;
      if (stop) c = xl_color(x, od_xml_child(stop, "color"));
    }
    g_array_append_val(fills, c);
  }

  typedef struct { guint8 s[4]; guint32 c[4]; } Border;
  GArray *borders = g_array_new(FALSE, TRUE, sizeof(Border));
  OD_XML_FOREACH(n, od_xml_child(root, "borders")) {
    Border b = {{0}, {0}};
    static const char *sides[4][2] = {{"left", "start"}, {"top", NULL}, {"right", "end"}, {"bottom", NULL}};
    for (int s = 0; s < 4; s++) {
      xmlNodePtr e = od_xml_child(n, sides[s][0]);
      if (!e && sides[s][1]) e = od_xml_child(n, sides[s][1]);
      if (!e) continue;
      char *st = od_xml_attr(e, "style");
      b.s[s] = xl_border_style(st);
      g_free(st);
      b.c[s] = xl_color(x, od_xml_child(e, "color"));
    }
    g_array_append_val(borders, b);
  }

  g_array_set_size(book->styles, 0);
  g_hash_table_remove_all(book->style_ix);
  OD_XML_FOREACH(n, od_xml_child(root, "cellXfs")) {
    ShStyle st;
    sh_style_init(&st);
    char *v;
    int fid = 0, flid = 0, bid = 0, nid = 0;
    if ((v = od_xml_attr(n, "numFmtId"))) { nid = atoi(v); g_free(v); }
    if ((v = od_xml_attr(n, "fontId"))) { fid = atoi(v); g_free(v); }
    if ((v = od_xml_attr(n, "fillId"))) { flid = atoi(v); g_free(v); }
    if ((v = od_xml_attr(n, "borderId"))) { bid = atoi(v); g_free(v); }
    st.x_xf = book->styles->len;
    st.x_numfmt = nid; st.x_font = fid; st.x_fill = flid; st.x_border = bid;
    const char *code = g_hash_table_lookup(fmts, GINT_TO_POINTER(nid));
    if (!code && nid) code = sh_intern(book, sh_builtin_numfmt(nid));
    st.numfmt = code && g_ascii_strcasecmp(code, "General") ? code : NULL;
    if (fid >= 0 && fid < (int)fonts->len) {
      Font *f = &g_array_index(fonts, Font, fid);
      st.font = f->name; st.size = f->size; st.color = f->color;
      st.bold = f->b; st.italic = f->i; st.underline = f->u; st.strike = f->s;
    }
    if (flid >= 0 && flid < (int)fills->len) st.fill = g_array_index(fills, guint32, flid);
    if (bid >= 0 && bid < (int)borders->len) {
      Border *b = &g_array_index(borders, Border, bid);
      memcpy(st.border, b->s, 4);
      memcpy(st.bcolor, b->c, sizeof st.bcolor);
    }
    xmlNodePtr al = od_xml_child(n, "alignment");
    if (al) {
      char *h = od_xml_attr(al, "horizontal"), *vv = od_xml_attr(al, "vertical"), *w = od_xml_attr(al, "wrapText"),
           *ind = od_xml_attr(al, "indent"), *rot = od_xml_attr(al, "textRotation");
      st.halign = halign(h);
      st.valign = valign(vv);
      st.wrap = w && (!strcmp(w, "1") || !strcmp(w, "true"));
      st.indent = ind ? CLAMP(atoi(ind), 0, 250) : 0;
      st.rotation = rot ? atoi(rot) : 0;
      g_free(h); g_free(vv); g_free(w); g_free(ind); g_free(rot);
    }
    sh_book_style_append(book, &st);
  }
  if (!book->styles->len) {
    ShStyle st;
    sh_style_init(&st);
    sh_book_style_append(book, &st);
  }
  book->n_file_styles = book->styles->len;
  xl_load_dxfs(book, x, od_xml_child(root, "dxfs"));
  g_hash_table_destroy(fmts);
  g_array_free(fonts, TRUE);
  g_array_free(fills, TRUE);
  g_array_free(borders, TRUE);
  if (doc) xmlFreeDoc(doc);
}

static void unescape_x(GString *s) {
  if (!strstr(s->str, "_x")) return;
  GString *o = g_string_sized_new(s->len);
  for (const char *p = s->str; *p; p++) {
    if (p[0] == '_' && p[1] == 'x' && g_ascii_isxdigit(p[2]) && g_ascii_isxdigit(p[3]) && g_ascii_isxdigit(p[4]) &&
        g_ascii_isxdigit(p[5]) && p[6] == '_') {
      gunichar u = strtoul((char[]){p[2], p[3], p[4], p[5], 0}, NULL, 16);
      if (u == 0x0D) { p += 6; continue; }
      g_string_append_unichar(o, u);
      p += 6;
    } else g_string_append_c(o, *p);
  }
  g_string_assign(s, o->str);
  g_string_free(o, TRUE);
}

typedef struct {
  GString *text;
  GArray *runs;
  gboolean in_run, in_t, in_rph;
  ShRun cur;
} RichReader;

static void rich_reset(RichReader *rr) {
  g_string_truncate(rr->text, 0);
  g_array_set_size(rr->runs, 0);
  rr->in_run = rr->in_t = rr->in_rph = FALSE;
}

static gboolean rich_feed(RichReader *rr, ShBook *book, Xlsx *x, xmlTextReaderPtr r, int type, const char *name) {
  if (type == XML_READER_TYPE_ELEMENT) {
    gboolean empty = xmlTextReaderIsEmptyElement(r);
    if (!strcmp(name, "rPh")) rr->in_rph = !empty;
    else if (rr->in_rph) return FALSE;
    else if (!strcmp(name, "t")) rr->in_t = !empty;
    else if (!strcmp(name, "r")) {
      rr->in_run = !empty;
      memset(&rr->cur, 0, sizeof rr->cur);
      rr->cur.plain = 1;
      rr->cur.start = rr->text->len;
    } else if (!strcmp(name, "rPr")) {
      xmlNodePtr n = xmlTextReaderExpand(r);
      guint32 start = rr->cur.start;
      if (n) xl_parse_rpr(book, x, n, &rr->cur);
      rr->cur.start = start;
      return TRUE;
    }
  } else if (type == XML_READER_TYPE_END_ELEMENT) {
    if (!strcmp(name, "rPh")) rr->in_rph = FALSE;
    else if (!strcmp(name, "t")) rr->in_t = FALSE;
    else if (!strcmp(name, "r") && rr->in_run) {
      rr->in_run = FALSE;
      rr->cur.len = rr->text->len - rr->cur.start;
      if (rr->cur.len) g_array_append_val(rr->runs, rr->cur);
    }
  } else if (rr->in_t && (type == XML_READER_TYPE_TEXT || type == XML_READER_TYPE_SIGNIFICANT_WHITESPACE ||
                          type == XML_READER_TYPE_WHITESPACE || type == XML_READER_TYPE_CDATA)) {
    GString *part = g_string_new((const char *)xmlTextReaderConstValue(r));
    unescape_x(part);
    g_string_append_len(rr->text, part->str, part->len);
    g_string_free(part, TRUE);
  }
  return FALSE;
}

static const char *rich_take(RichReader *rr, ShBook *book) {
  if (rr->runs->len) return sh_intern_rich(book, rr->text->str, (ShRun *)rr->runs->data, rr->runs->len);
  return sh_intern(book, rr->text->str);
}

#define READER_FLAGS (XML_PARSE_HUGE | XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING)

static void load_sst(ShBook *book, Xlsx *x, const char *part) {
  x->sst = g_ptr_array_new();
  GBytes *b = part ? od_zip_get(x->zip, part) : NULL;
  if (!b) return;
  gsize n;
  const char *d = g_bytes_get_data(b, &n);
  xmlTextReaderPtr r = xmlReaderForMemory(d, (int)n, NULL, NULL, READER_FLAGS);
  RichReader rr = {g_string_new(NULL), g_array_new(FALSE, FALSE, sizeof(ShRun)), 0};
  gboolean skip = FALSE;
  while (r && (skip ? xmlTextReaderNext(r) : xmlTextReaderRead(r)) == 1) {
    int type = xmlTextReaderNodeType(r);
    const char *name = (const char *)xmlTextReaderConstLocalName(r);
    skip = FALSE;
    if (!strcmp(name, "si")) {
      if (type == XML_READER_TYPE_ELEMENT) {
        rich_reset(&rr);
        if (xmlTextReaderIsEmptyElement(r)) g_ptr_array_add(x->sst, (gpointer)sh_intern(book, ""));
      } else if (type == XML_READER_TYPE_END_ELEMENT) g_ptr_array_add(x->sst, (gpointer)rich_take(&rr, book));
    } else skip = rich_feed(&rr, book, x, r, type, name);
  }
  if (r) xmlFreeTextReader(r);
  g_string_free(rr.text, TRUE);
  g_array_free(rr.runs, TRUE);
  g_bytes_unref(b);
}

static void read_dtable(xmlTextReaderPtr r, ShSheet *sh) {
  ShDataTable t = {.r2 = -1, .c2 = -1};
  gboolean ref = FALSE, in = FALSE;
  xmlTextReaderMoveToElement(r);
  while (xmlTextReaderMoveToNextAttribute(r) == 1) {
    const char *an = (const char *)xmlTextReaderConstLocalName(r), *av = (const char *)xmlTextReaderConstValue(r);
    gboolean on = !strcmp(av, "1") || !strcmp(av, "true");
    if (!strcmp(an, "ref")) ref = sh_parse_range(av, &t.ref);
    else if (!strcmp(an, "r1")) in = sh_parse_ref(av, &t.r1, &t.c1) > 0;
    else if (!strcmp(an, "r2")) { if (!sh_parse_ref(av, &t.r2, &t.c2)) t.r2 = -1; }
    else if (!strcmp(an, "dt2D")) t.two = on;
    else if (!strcmp(an, "dtr")) t.row = on;
    else if (!strcmp(an, "del1")) t.del1 = on;
    else if (!strcmp(an, "del2")) t.del2 = on;
  }
  if (!ref || (!in && !t.del1)) return;
  if (!sh->x->dtables) sh->x->dtables = g_array_new(FALSE, FALSE, sizeof(ShDataTable));
  g_array_append_val(sh->x->dtables, t);
}

static double iso_to_serial(const char *s, gboolean d1904) {
  int y = 0, m = 0, d = 0, hh = 0, mm = 0;
  double ss = 0;
  if (sscanf(s, "%d-%d-%dT%d:%d:%lf", &y, &m, &d, &hh, &mm, &ss) >= 3)
    return sh_ymd_to_serial(y, m, d, d1904) + (hh * 3600 + mm * 60 + ss) / 86400.0;
  if (sscanf(s, "%d:%d:%lf", &hh, &mm, &ss) >= 2) return (hh * 3600 + mm * 60 + ss) / 86400.0;
  return 0;
}

static float width_to_px(double w) { return (float)floor(w * 7 + 0.5); }
static float pt_to_px(double pt) { return (float)(pt * 96.0 / 72.0); }

typedef struct { char *f; int r, c; } Shared;

static void mark_spills(ShSheet *sh) {
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, sh->arrays);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    const ShRange *ref = v;
    int r0 = (int)(*(guint64 *)k >> 16), c0 = (int)(*(guint64 *)k & 0xFFFF);
    for (int r = ref->r1; r <= ref->r2 && r < (int)sh->rows->len; r++)
      for (int c = ref->c1; c <= ref->c2; c++) {
        ShCell *cell = r == r0 && c == c0 ? NULL : sh_cell(sh, r, c);
        if (cell && !(cell->flags & SH_CELL_FORMULA)) cell->flags |= SH_CELL_SPILL;
      }
  }
}

static int tr_int(xmlTextReaderPtr r, const char *name, int def) {
  char *v = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)name);
  int n = v ? atoi(v) : def;
  xmlFree(v);
  return n;
}

static gboolean tr_bool(xmlTextReaderPtr r, const char *name) {
  char *v = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)name);
  gboolean on = v && (!strcmp(v, "1") || !strcmp(v, "true"));
  xmlFree(v);
  return on;
}

static gboolean load_sheet(ShBook *book, ShSheet *sh, GError **error) {
  Xlsx *x = book->fmt_data;
  if (!x || !x->zip || !sh->part) return TRUE;
  GBytes *bytes = od_zip_get(x->zip, sh->part);
  if (!bytes) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Лист «%s» не найден в файле"), sh->name);
    return FALSE;
  }
  gsize n;
  const char *data = g_bytes_get_data(bytes, &n);
  xmlTextReaderPtr r = xmlReaderForMemory(data, (int)n, NULL, NULL, READER_FLAGS);
  Rels rels = {0};
  RichReader rr = {g_string_new(NULL), g_array_new(FALSE, FALSE, sizeof(ShRun)), 0};
  gboolean in_is = FALSE, skip = FALSE, dyn = FALSE;
  GHashTable *shared = g_hash_table_new(g_direct_hash, g_direct_equal);
  GString *text = g_string_new(NULL), *ftext = g_string_new(NULL);
  int row = -1, col = -1, next_col = 0;
  char ctype[16] = "";
  guint32 cstyle = 0;
  char f_t[16] = "";
  int f_si = -1;
  char *f_ref = NULL;
  enum { NONE, IN_V, IN_F } state = NONE;
  gboolean have_v = FALSE, have_f = FALSE;
  int vm = 0;
  gboolean row_brk = FALSE;

  while (r && (skip ? xmlTextReaderNext(r) : xmlTextReaderRead(r)) == 1) {
    int type = xmlTextReaderNodeType(r);
    const char *name = (const char *)xmlTextReaderConstLocalName(r);
    skip = FALSE;
    if (in_is && strcmp(name, "is") && strcmp(name, "c")) {
      skip = rich_feed(&rr, book, x, r, type, name);
      continue;
    }
    if (type == XML_READER_TYPE_ELEMENT) {
      gboolean empty = xmlTextReaderIsEmptyElement(r);
      if (xmlTextReaderDepth(r) == 1 && xl_is_extra(name)) {
        xmlNodePtr node = xmlTextReaderExpand(r);
        if (!rels.by_id) xl_rels_load(x->zip, sh->part, &rels);
        if (node) xl_parse_extra(book, x, sh, &rels, node);
        skip = TRUE;
        continue;
      }
      if (!strcmp(name, "c")) {
        col = next_col;
        ctype[0] = 0;
        cstyle = 0;
        have_v = have_f = dyn = FALSE;
        vm = 0;
        g_string_truncate(text, 0);
        g_string_truncate(ftext, 0);
        while (xmlTextReaderMoveToNextAttribute(r) == 1) {
          const char *an = (const char *)xmlTextReaderConstLocalName(r), *av = (const char *)xmlTextReaderConstValue(r);
          if (!strcmp(an, "r")) { int rr, cc; if (sh_parse_ref(av, &rr, &cc)) { col = cc; if (row < 0) row = rr; } }
          else if (!strcmp(an, "t")) g_strlcpy(ctype, av, sizeof ctype);
          else if (!strcmp(an, "s")) cstyle = (guint32)atoi(av);
          else if (!strcmp(an, "vm")) vm = atoi(av);
          else if (!strcmp(an, "cm")) dyn = x->dyn_cm && atoi(av) == x->dyn_cm;
        }
        next_col = col + 1;
        if (cstyle >= book->styles->len) cstyle = 0;
        if (empty && row >= 0 && col < SH_MAX_COLS) sh_cell_ensure(sh, row, col)->style = cstyle;
      } else if (!strcmp(name, "v")) { state = empty ? NONE : IN_V; have_v = TRUE; }
      else if (!strcmp(name, "f")) {
        have_f = TRUE;
        f_t[0] = 0; f_si = -1;
        g_clear_pointer(&f_ref, g_free);
        while (xmlTextReaderMoveToNextAttribute(r) == 1) {
          const char *an = (const char *)xmlTextReaderConstLocalName(r), *av = (const char *)xmlTextReaderConstValue(r);
          if (!strcmp(an, "t")) g_strlcpy(f_t, av, sizeof f_t);
          else if (!strcmp(an, "si")) f_si = atoi(av);
          else if (!strcmp(an, "ref")) f_ref = g_strdup(av);
        }
        if (!strcmp(f_t, "dataTable")) { read_dtable(r, sh); have_f = FALSE; }
        state = empty ? NONE : IN_F;
      } else if (!strcmp(name, "is")) { in_is = !empty; rich_reset(&rr); have_v = TRUE; }
      else if (!strcmp(name, "row")) {
        row++;
        next_col = 0;
        double ht = -1;
        gboolean hidden = FALSE, custom = FALSE, custom_fmt = FALSE;
        int outline = 0;
        guint32 rstyle = 0;
        while (xmlTextReaderMoveToNextAttribute(r) == 1) {
          const char *an = (const char *)xmlTextReaderConstLocalName(r), *av = (const char *)xmlTextReaderConstValue(r);
          if (!strcmp(an, "r")) row = atoi(av) - 1;
          else if (!strcmp(an, "ht")) ht = g_ascii_strtod(av, NULL);
          else if (!strcmp(an, "hidden")) hidden = !strcmp(av, "1") || !strcmp(av, "true");
          else if (!strcmp(an, "customHeight")) custom = !strcmp(av, "1") || !strcmp(av, "true");
          else if (!strcmp(an, "customFormat")) custom_fmt = !strcmp(av, "1") || !strcmp(av, "true");
          else if (!strcmp(an, "s")) rstyle = atoi(av);
          else if (!strcmp(an, "outlineLevel")) outline |= CLAMP(atoi(av), 0, 7);
          else if (!strcmp(an, "collapsed") && (!strcmp(av, "1") || !strcmp(av, "true"))) outline |= 0x80;
        }
        if (!custom_fmt || rstyle >= book->styles->len) rstyle = 0;
        if (row < 0 || row >= SH_MAX_ROWS) row = SH_MAX_ROWS - 1;
        if (ht >= 0 || hidden || outline || rstyle) {
          ShRow *rw = sh_row_ensure(sh, row);
          if (ht >= 0) rw->height = MAX(pt_to_px(ht), 1);
          rw->custom = custom;
          rw->hidden = hidden;
          rw->outline = outline;
          rw->style = rstyle;
        }
      } else if (!strcmp(name, "col")) {
        int mn = 0, mx = 0;
        double w = -1;
        gboolean hidden = FALSE;
        int outline = 0;
        guint32 style = 0;
        while (xmlTextReaderMoveToNextAttribute(r) == 1) {
          const char *an = (const char *)xmlTextReaderConstLocalName(r), *av = (const char *)xmlTextReaderConstValue(r);
          if (!strcmp(an, "min")) mn = atoi(av);
          else if (!strcmp(an, "max")) mx = atoi(av);
          else if (!strcmp(an, "width")) w = g_ascii_strtod(av, NULL);
          else if (!strcmp(an, "hidden")) hidden = !strcmp(av, "1") || !strcmp(av, "true");
          else if (!strcmp(an, "style")) style = atoi(av);
          else if (!strcmp(an, "outlineLevel")) outline |= CLAMP(atoi(av), 0, 7);
          else if (!strcmp(an, "collapsed") && (!strcmp(av, "1") || !strcmp(av, "true"))) outline |= 0x80;
        }
        int tail = 0;
        mn = MAX(mn, 1);
        mx = MIN(mx, SH_MAX_COLS);
        if (mx - mn > 1024) {
          if (w >= 0 && mn <= 1) sh->def_col_w = width_to_px(w);
          tail = mx;
          mx = mn + MIN(mx - mn, 255);
        }
        for (int c = mn - 1; c < mx; c++) {
          ShCol *cl = sh_col_ensure(sh, c);
          if (w >= 0) cl->width = MAX(width_to_px(w), 0);
          cl->hidden = hidden || w == 0;
          cl->outline = outline;
          cl->style = style < book->styles->len ? style : 0;
          if (tail) { sh->tail = *cl; sh->tail_max = tail; }
        }
      } else if (!strcmp(name, "mergeCell")) {
        char *ref = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"ref");
        ShRange m;
        if (ref && sh_parse_range(ref, &m) && (m.r1 != m.r2 || m.c1 != m.c2)) g_array_append_val(sh->merges, m);
        xmlFree(ref);
      } else if (!strcmp(name, "pane")) {
        char *st = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"state");
        if (st && (!strcmp(st, "frozen") || !strcmp(st, "frozenSplit"))) {
          char *xs = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"xSplit");
          char *ys = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"ySplit");
          sh->freeze_cols = xs ? (int)g_ascii_strtod(xs, NULL) : 0;
          sh->freeze_rows = ys ? (int)g_ascii_strtod(ys, NULL) : 0;
          xmlFree(xs); xmlFree(ys);
        }
        xmlFree(st);
      } else if (!strcmp(name, "sheetView")) {
        char *g = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"showGridLines");
        if (g && (!strcmp(g, "0") || !strcmp(g, "false"))) sh->show_grid = FALSE;
        xmlFree(g);
      } else if (!strcmp(name, "pageSetUpPr")) {
        sh->paper.fit = tr_bool(r, "fitToPage");
      } else if (!strcmp(name, "printOptions") && xmlTextReaderDepth(r) == 1) {
        sh->paper.grid = tr_bool(r, "gridLines");
        sh->paper.hcenter = tr_bool(r, "horizontalCentered");
        sh->paper.vcenter = tr_bool(r, "verticalCentered");
      } else if (!strcmp(name, "pageSetup") && xmlTextReaderDepth(r) == 1) {
        sh->paper.scale = CLAMP(tr_int(r, "scale", 100), 10, 400) / 100.0f;
        sh->paper.fit_w = MAX(tr_int(r, "fitToWidth", 1), 0);
        sh->paper.fit_h = MAX(tr_int(r, "fitToHeight", 1), 0);
        int size = tr_int(r, "paperSize", 0);
        sh->paper.size = size > 0 && size < 1000 ? size : 0;
        char *o = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"orientation");
        sh->paper.orient = !g_strcmp0(o, "landscape") ? SH_ORIENT_LANDSCAPE : !g_strcmp0(o, "portrait") ? SH_ORIENT_PORTRAIT : SH_ORIENT_NONE;
        xmlFree(o);
      } else if (!strcmp(name, "pageMargins") && xmlTextReaderDepth(r) == 1) {
        static const char *const side[6] = {"left", "right", "top", "bottom", "header", "footer"};
        static const double def[6] = {0.7, 0.7, 0.75, 0.75, 0.3, 0.3};
        for (int i = 0; i < 6; i++) {
          char *v = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)side[i]);
          double m = v ? g_ascii_strtod(v, NULL) : def[i];
          sh->paper.margin[i] = isfinite(m) ? CLAMP(m, 0, 20) : def[i];
          xmlFree(v);
        }
        sh->paper.has_margins = TRUE;
      } else if (!strcmp(name, "rowBreaks") || !strcmp(name, "colBreaks")) {
        row_brk = *name == 'r';
      } else if (!strcmp(name, "brk") && xmlTextReaderDepth(r) == 2) {
        sh_paper_break(sh, row_brk, tr_int(r, "id", 0));
      } else if (!strcmp(name, "selection")) {
        char *ac = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"activeCell");
        int rr, cc;
        if (ac && sh_parse_ref(ac, &rr, &cc)) { sh->sel_r = rr; sh->sel_c = cc; }
        xmlFree(ac);
      } else if (!strcmp(name, "sheetFormatPr")) {
        char *v = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"defaultRowHeight");
        if (v) sh->def_row_h = MAX(pt_to_px(g_ascii_strtod(v, NULL)), 4);
        xmlFree(v);
        v = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"defaultColWidth");
        if (v) sh->def_col_w = MAX(width_to_px(g_ascii_strtod(v, NULL)), 8);
        else {
          v = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"baseColWidth");
          if (v) sh->def_col_w = width_to_px(g_ascii_strtod(v, NULL) + 1.0) - 2 + 5;
        }
        xmlFree(v);
      } else if (!strcmp(name, "tabColor")) {
        sh->tab_color = 0;
        char *v = (char *)xmlTextReaderGetAttribute(r, (const xmlChar *)"rgb");
        if (v) sh->tab_color = SH_RGB(strtoul(strlen(v) > 6 ? v + strlen(v) - 6 : v, NULL, 16));
        xmlFree(v);
      } else if (!strcmp(name, "sheetData")) {
        row = -1;
      }
    } else if (type == XML_READER_TYPE_TEXT || type == XML_READER_TYPE_SIGNIFICANT_WHITESPACE || type == XML_READER_TYPE_CDATA) {
      const char *v = (const char *)xmlTextReaderConstValue(r);
      if (state == IN_V) g_string_append(text, v);
      else if (state == IN_F) g_string_append(ftext, v);
    } else if (type == XML_READER_TYPE_END_ELEMENT) {
      if (!strcmp(name, "v") || !strcmp(name, "f")) state = NONE;
      else if (!strcmp(name, "is")) in_is = FALSE;
      else if (!strcmp(name, "c") && row >= 0 && col >= 0 && col < SH_MAX_COLS) {
        char *formula = NULL;
        if (have_f) {
          if (ftext->len) {
            formula = sh_formula_from_xlsx(ftext->str);
            if (!strcmp(f_t, "shared") && f_si >= 0 && !g_hash_table_contains(shared, GINT_TO_POINTER(f_si))) {
              Shared *s = g_new(Shared, 1);
              s->f = g_strdup(formula); s->r = row; s->c = col;
              g_hash_table_insert(shared, GINT_TO_POINTER(f_si), s);
            }
          } else if (!strcmp(f_t, "shared") && f_si >= 0) {
            Shared *s = g_hash_table_lookup(shared, GINT_TO_POINTER(f_si));
            if (s) formula = sh_formula_offset(s->f, row - s->r, col - s->c);
          }
        }
        if (!have_v && !formula) {
          sh_cell_ensure(sh, row, col)->style = cstyle;
          continue;
        }
        if (!strcmp(ctype, "s")) {
          long idx = strtol(text->str, NULL, 10);
          const char *s = idx >= 0 && idx < (long)x->sst->len ? x->sst->pdata[idx] : "";
          ShCell *cell = sh_cell_ensure(sh, row, col);
          cell->type = SH_STR; cell->v.str = s; cell->style = cstyle;
        } else if (!strcmp(ctype, "inlineStr")) {
          sh_set_str(book, sh, row, col, rich_take(&rr, book), cstyle);
        } else if (!strcmp(ctype, "str")) {
          unescape_x(text);
          if (have_v || text->len) sh_set_str(book, sh, row, col, text->str, cstyle);
          else sh_cell_ensure(sh, row, col)->style = cstyle;
        } else if (!strcmp(ctype, "b")) sh_set_bool(sh, row, col, atoi(text->str) != 0, cstyle);
        else if (!strcmp(ctype, "e")) sh_set_err(book, sh, row, col, text->str, cstyle);
        else if (!strcmp(ctype, "d")) sh_set_num(sh, row, col, iso_to_serial(text->str, book->date1904), cstyle);
        else if (text->len) sh_set_num(sh, row, col, g_ascii_strtod(text->str, NULL), cstyle);
        else sh_cell_ensure(sh, row, col)->style = cstyle;
        if (vm > 0) {
          ShCell *cell = sh_cell(sh, row, col);
          if (cell && (cell->type == SH_STR || cell->type == SH_ERR))
            cell->v.str = sh_intern_value(book, cell->v.str, vm, x->vm && vm <= (int)x->vm->len ? x->vm->pdata[vm - 1] : NULL);
          else x->lost_meta = TRUE;
        }
        if (formula) {
          sh_set_formula(sh, row, col, formula);
          if (!strcmp(f_t, "array")) {
            ShRange ref = {row, col, row, col};
            if (f_ref) sh_parse_range(f_ref, &ref);
            ref.r1 = row; ref.c1 = col;
            sh_set_array(sh, row, col, ref);
            if (dyn) sh_cell(sh, row, col)->flags |= SH_CELL_DYN;
          }
          g_free(formula);
        }
      } else if (!strcmp(name, "row")) next_col = 0;
    }
  }
  if (r) xmlFreeTextReader(r);
  g_bytes_unref(bytes);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, shared);
  while (g_hash_table_iter_next(&it, &k, &v)) { g_free(((Shared *)v)->f); g_free(v); }
  g_hash_table_destroy(shared);
  g_string_free(text, TRUE);
  g_string_free(ftext, TRUE);
  g_free(f_ref);
  g_string_free(rr.text, TRUE);
  g_array_free(rr.runs, TRUE);
  if (rels.by_id) xl_rels_free(&rels);
  mark_spills(sh);
  sh_sheet_compact(sh);
  if (--x->n_loaded_pending <= 0) g_clear_pointer(&x->zip, od_zip_free);
  return TRUE;
}

static int dynamic_array_cm(OdZip *zip, const char *part) {
  GBytes *b = part ? od_zip_get(zip, part) : NULL;
  xmlDocPtr doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return 0;
  xmlNodePtr root = xmlDocGetRootElement(doc);
  int type = 0, i = 0, cm = 0;
  OD_XML_FOREACH(n, od_xml_child(root, "metadataTypes")) {
    char *nm = od_xml_attr(n, "name");
    i++;
    if (!g_strcmp0(nm, "XLDAPR")) type = i;
    g_free(nm);
  }
  i = 0;
  OD_XML_FOREACH(n, od_xml_child(root, "cellMetadata")) {
    i++;
    if (!cm && type && (int)xl_attr_num(od_xml_child(n, "rc"), "t", 0) == type) cm = i;
  }
  xmlFreeDoc(doc);
  return cm;
}

static GPtrArray *cell_pictures(OdZip *zip, const char *meta, const char *wbp) {
  static const char *const tail[] = {"richData/rdrichvalue.xml", "richData/rdrichvaluestructure.xml", "richData/richValueRel.xml"};
  char *dir = g_path_get_dirname(wbp);
  xmlDocPtr d[4] = {0};
  char *part[4] = {g_strdup(meta)};
  for (int i = 0; i < 4; i++) {
    if (i) part[i] = g_build_filename(dir, tail[i - 1], NULL);
    GBytes *b = part[i] ? od_zip_get(zip, part[i]) : NULL;
    d[i] = od_xml_parse(b);
    if (b) g_bytes_unref(b);
  }
  GPtrArray *res = NULL;
  if (d[0] && d[1] && d[2] && d[3]) {
    GArray *key = g_array_new(FALSE, FALSE, sizeof(int)), *rel = g_array_new(FALSE, FALSE, sizeof(int)), *fut = g_array_new(FALSE, FALSE, sizeof(int));
    OD_XML_FOREACH(s, xmlDocGetRootElement(d[2])) {
      int at = -1, i = 0;
      OD_XML_FOREACH(k, s) {
        char *n = od_xml_attr(k, "n");
        if (n && strstr(n, "LocalImageIdentifier")) at = i;
        i++;
        g_free(n);
      }
      g_array_append_val(key, at);
    }
    OD_XML_FOREACH(rv, xmlDocGetRootElement(d[1])) {
      int s = (int)xl_attr_num(rv, "s", -1), at = s >= 0 && s < (int)key->len ? g_array_index(key, int, s) : -1, i = 0, id = -1;
      OD_XML_FOREACH(v, rv) {
        if (!od_xml_is(v, "v")) continue;
        if (i++ == at) { char *t = od_xml_text(v); id = t ? atoi(t) : -1; g_free(t); }
      }
      g_array_append_val(rel, id);
    }
    GPtrArray *media = g_ptr_array_new_with_free_func((GDestroyNotify)sh_media_unref);
    Rels rels;
    xl_rels_load(zip, part[3], &rels);
    OD_XML_FOREACH(n, xmlDocGetRootElement(d[3])) {
      char *rid = od_xml_attr(n, "id"), *mime = NULL;
      const char *img = rid && rels.by_id ? g_hash_table_lookup(rels.by_id, rid) : NULL;
      GBytes *b = img ? od_zip_get(zip, img) : NULL;
      if (b) {
        char *ct = g_content_type_guess(img, g_bytes_get_data(b, NULL), g_bytes_get_size(b), NULL);
        mime = g_content_type_get_mime_type(ct);
        g_free(ct);
      }
      g_ptr_array_add(media, b ? sh_media_new(b, mime) : NULL);
      if (b) g_bytes_unref(b);
      g_free(rid); g_free(mime);
    }
    xl_rels_free(&rels);
    xmlNodePtr root = xmlDocGetRootElement(d[0]);
    int type = 0, i = 0;
    OD_XML_FOREACH(n, od_xml_child(root, "metadataTypes")) {
      char *nm = od_xml_attr(n, "name");
      i++;
      if (!g_strcmp0(nm, "XLRICHVALUE")) type = i;
      g_free(nm);
    }
    OD_XML_FOREACH(f, root) {
      char *nm = od_xml_is(f, "futureMetadata") ? od_xml_attr(f, "name") : NULL;
      if (!g_strcmp0(nm, "XLRICHVALUE"))
        OD_XML_FOREACH(bk, f) { int v = (int)xl_attr_num(od_xml_find(bk, "rvb"), "i", -1); g_array_append_val(fut, v); }
      g_free(nm);
    }
    res = g_ptr_array_new_with_free_func((GDestroyNotify)sh_media_unref);
    OD_XML_FOREACH(bk, od_xml_child(root, "valueMetadata")) {
      xmlNodePtr rc = od_xml_child(bk, "rc");
      int v = type && (int)xl_attr_num(rc, "t", 0) == type ? (int)xl_attr_num(rc, "v", -1) : -1;
      v = v >= 0 && v < (int)fut->len ? g_array_index(fut, int, v) : -1;
      v = v >= 0 && v < (int)rel->len ? g_array_index(rel, int, v) : -1;
      g_ptr_array_add(res, v >= 0 && v < (int)media->len && media->pdata[v] ? sh_media_ref(media->pdata[v]) : NULL);
    }
    g_ptr_array_unref(media);
    g_array_free(key, TRUE); g_array_free(rel, TRUE); g_array_free(fut, TRUE);
  }
  for (int i = 0; i < 4; i++) { if (d[i]) xmlFreeDoc(d[i]); g_free(part[i]); }
  g_free(dir);
  return res;
}

ShBook *sh_xlsx_load(const char *path, GError **error) {
  OdZip *zip = od_zip_open(path, error);
  if (!zip) return NULL;
  char *wbp = xl_workbook_part(zip);
  GBytes *wbb = wbp ? od_zip_get(zip, wbp) : NULL;
  xmlDocPtr wb = od_xml_parse(wbb);
  if (wbb) g_bytes_unref(wbb);
  if (!wb) {
    if (od_zip_has(zip, "EncryptedPackage") || !wbp)
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Это не таблица Excel или файл повреждён"));
    else g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл повреждён: не читается workbook.xml"));
    g_free(wbp);
    od_zip_free(zip);
    return NULL;
  }
  ShBook *book = sh_book_new(SH_FMT_XLSX);
  Xlsx *x = g_new0(Xlsx, 1);
  x->zip = zip;
  x->src_fd = snapshot_file(path);
  x->sheet_ix = g_array_new(FALSE, FALSE, sizeof(int));
  book->fmt_data = x;
  book->fmt_free = xlsx_free;
  book->load_sheet = load_sheet;

  Rels rels;
  xl_rels_load(zip, wbp, &rels);
  xmlNodePtr root = xmlDocGetRootElement(wb);
  xmlNodePtr pr = od_xml_child(root, "workbookPr");
  char *d1904 = od_xml_attr(pr, "date1904");
  book->date1904 = d1904 && (!strcmp(d1904, "1") || !strcmp(d1904, "true"));
  g_free(d1904);
  xmlNodePtr view = od_xml_find(root, "workbookView");
  char *at = od_xml_attr(view, "activeTab");
  int active = at ? atoi(at) : 0;
  g_free(at);

  load_theme(x, g_hash_table_lookup(rels.by_type, "theme"));
  load_styles(book, x, g_hash_table_lookup(rels.by_type, "styles"));
  load_sst(book, x, g_hash_table_lookup(rels.by_type, "sharedStrings"));
  if (g_hash_table_lookup(rels.by_type, "sheetMetadata")) x->vm = cell_pictures(zip, g_hash_table_lookup(rels.by_type, "sheetMetadata"), wbp);
  x->dyn_cm = dynamic_array_cm(zip, g_hash_table_lookup(rels.by_type, "sheetMetadata"));

  OD_XML_FOREACH(n, od_xml_child(root, "sheets")) {
    if (!od_xml_is(n, "sheet")) continue;
    char *name = od_xml_attr(n, "name"), *rid = od_xml_attr(n, "id"), *state = od_xml_attr(n, "state");
    const char *part = rid ? g_hash_table_lookup(rels.by_id, rid) : NULL;
    gboolean usable = part && od_zip_has(zip, part) && !strstr(part, "chartsheet");
    int model_ix = usable ? (int)book->sheets->len : -1;
    g_array_append_val(x->sheet_ix, model_ix);
    if (usable) {
      ShSheet *sh = sh_book_add_sheet(book, name);
      sh->part = g_strdup(part);
      sh->loaded = FALSE;
      sh->hidden = state && strcmp(state, "visible");
      x->n_loaded_pending++;
    }
    g_free(name); g_free(rid); g_free(state);
  }
  xl_parse_names(book, x, od_xml_child(root, "definedNames"));
  OD_XML_FOREACH(n, od_xml_child(root, "externalReferences")) {
    char *rid = od_xml_attr(n, "id");
    const char *part = rid ? g_hash_table_lookup(rels.by_id, rid) : NULL;
    GBytes *xml = part ? od_zip_get(zip, part) : NULL;
    Rels er = {0};
    const char *target = NULL;
    if (part) {
      xl_rels_load(zip, part, &er);
      GHashTableIter it;
      gpointer v;
      g_hash_table_iter_init(&it, er.external);
      while (g_hash_table_iter_next(&it, NULL, &v)) target = v;
    }
    sh_ext_add(book, target, xml);
    if (part) xl_rels_free(&er);
    if (xml) g_bytes_unref(xml);
    g_free(rid);
  }
  xl_rels_free(&rels);
  xmlFreeDoc(wb);
  g_free(wbp);
  if (!book->sheets->len) {
    sh_book_free(book);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В книге нет листов"));
    return NULL;
  }
  book->active = CLAMP(active, 0, (int)book->sheets->len - 1);
  ShSheet *first = book->sheets->pdata[book->active];
  if (first->hidden) {
    for (guint i = 0; i < book->sheets->len; i++)
      if (!((ShSheet *)book->sheets->pdata[i])->hidden) { book->active = i; first = book->sheets->pdata[i]; break; }
  }
  if (!sh_book_ensure_loaded(book, first, error)) {
    sh_book_free(book);
    return NULL;
  }
  return book;
}

gboolean sh_xlsx_theme(ShBook *book, guint32 out[12], const char **major, const char **minor) {
  Xlsx *x = book->format == SH_FMT_XLSX ? book->fmt_data : NULL;
  memcpy(out, x ? x->theme : default_theme, sizeof default_theme);
  if (major) *major = x ? x->major_font : NULL;
  if (minor) *minor = x ? x->minor_font : NULL;
  return x != NULL;
}
