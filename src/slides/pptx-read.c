#include "pptx.h"
#include "smart.h"
#include "timing.h"
#include "geom.h"
#include "tablestyles.h"
#include "render.h"
#include "util.h"
#include "i18n.h"
#include "mathtex.h"
#include "word/word.h"
#include <math.h>
#include <string.h>

enum { N_SCHEME = 12 };
static const char *scheme_names[N_SCHEME] = {"dk1", "lt1", "dk2", "lt2", "accent1", "accent2", "accent3",
                                             "accent4", "accent5", "accent6", "hlink", "folHlink"};
static const char *logical_names[N_SCHEME] = {"tx1", "bg1", "tx2", "bg2", "accent1", "accent2", "accent3",
                                              "accent4", "accent5", "accent6", "hlink", "folHlink"};

typedef struct {
  SlColor scheme[N_SCHEME];
  char *major, *minor;
  xmlDocPtr doc;
  xmlNodePtr fill_styles, line_styles, bg_styles, effects;
  GHashTable *rels;
} Theme;

typedef struct { int map[N_SCHEME]; } ClrMap;

typedef struct {
  char *part;
  xmlDocPtr doc;
  Theme *theme;
  ClrMap map;
  xmlNodePtr title_style, body_style, other_style, sptree, csld;
  GHashTable *rels;
} Master;

typedef struct {
  char *part, *name, *type;
  xmlDocPtr doc;
  Master *master;
  ClrMap map;
  gboolean show_master;
  xmlNodePtr sptree, csld;
  GHashTable *rels;
  SlLayer *layer;
  SlLayer *xlayer;
  double xk, xdx, xdy;
} Layout;

typedef struct {
  SlPres *pres;
  OdZip *zip;
  char *pres_part;
  xmlDocPtr pres_doc;
  xmlNodePtr default_style;
  GHashTable *themes, *masters, *layouts;
  GPtrArray *layout_order;
  xmlDocPtr tbl_doc;
} Pptx;

typedef struct {
  Pptx *x;
  Master *master;
  Layout *layout;
  const ClrMap *map;
  Theme *theme;
  GHashTable *rels;
  const char *part;
  gboolean is_slide;
  const SlFill *grp_fill;
} Src;

char *sl_part_resolve(const char *base, const char *target) {
  if (!target) return NULL;
  if (target[0] == '/') return g_strdup(target + 1);
  char *dir = g_path_get_dirname(base);
  char **parts = g_strsplit(target, "/", -1);
  GPtrArray *stack = g_ptr_array_new();
  char **dparts = g_strsplit(dir, "/", -1);
  for (char **p = dparts; *p; p++) if (**p && strcmp(*p, ".")) g_ptr_array_add(stack, *p);
  for (char **p = parts; *p; p++) {
    if (!**p || !strcmp(*p, ".")) continue;
    if (!strcmp(*p, "..")) { if (stack->len) g_ptr_array_remove_index(stack, stack->len - 1); }
    else g_ptr_array_add(stack, *p);
  }
  GString *s = g_string_new(NULL);
  for (guint i = 0; i < stack->len; i++) {
    if (i) g_string_append_c(s, '/');
    g_string_append(s, stack->pdata[i]);
  }
  g_ptr_array_unref(stack);
  g_strfreev(parts);
  g_strfreev(dparts);
  g_free(dir);
  char *r = g_uri_unescape_string(s->str, NULL);
  if (r) { g_string_free(s, TRUE); return r; }
  return g_string_free(s, FALSE);
}

char *sl_part_rels(const char *part) {
  if (!*part) return g_strdup("_rels/.rels");
  char *dir = g_path_get_dirname(part), *base = g_path_get_basename(part);
  char *r = !strcmp(dir, ".") ? g_strdup_printf("_rels/%s.rels", base) : g_strdup_printf("%s/_rels/%s.rels", dir, base);
  g_free(dir);
  g_free(base);
  return r;
}

char *sl_xml_node_string(xmlNodePtr node) {
  if (!node) return NULL;
  xmlBufferPtr buf = xmlBufferCreate();
  xmlNodeDump(buf, node->doc, node, 0, 0);
  char *s = g_strdup((const char *)xmlBufferContent(buf));
  xmlBufferFree(buf);
  return s;
}

typedef struct { char *target, *type; gboolean external; } Rel;

static void rel_free(gpointer p) {
  Rel *r = p;
  g_free(r->target);
  g_free(r->type);
  g_free(r);
}

static GBytes *part_get(Pptx *x, const char *part) {
  if (x->zip) return od_zip_get(x->zip, part);
  GBytes *b = sl_pres_media(x->pres, part);
  return b ? g_bytes_ref(b) : NULL;
}

static GHashTable *load_rels(Pptx *x, const char *part) {
  GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, rel_free);
  char *rp = sl_part_rels(part);
  GBytes *b = part_get(x, rp);
  xmlDocPtr doc = od_xml_parse(b);
  if (doc) {
    OD_XML_FOREACH(c, xmlDocGetRootElement(doc)) {
      if (!od_xml_is(c, "Relationship")) continue;
      char *id = od_xml_attr(c, "Id"), *t = od_xml_attr(c, "Target"), *ty = od_xml_attr(c, "Type"),
           *mode = od_xml_attr(c, "TargetMode");
      if (id && t) {
        Rel *r = g_new0(Rel, 1);
        r->external = mode && !g_ascii_strcasecmp(mode, "External");
        r->target = r->external ? g_strdup(t) : sl_part_resolve(part, t);
        r->type = g_strdup(ty ? ty : "");
        g_hash_table_replace(h, g_strdup(id), r);
      }
      g_free(id); g_free(t); g_free(ty); g_free(mode);
    }
    xmlFreeDoc(doc);
  }
  if (b) g_bytes_unref(b);
  g_free(rp);
  return h;
}

static const char *rel_target(GHashTable *rels, const char *id) {
  Rel *r = id && rels ? g_hash_table_lookup(rels, id) : NULL;
  return r && !r->external ? r->target : NULL;
}

static char *rel_attr(xmlNodePtr n) {
  for (xmlAttrPtr a = n->properties; a; a = a->next) {
    if (!a->ns || strcmp((const char *)a->name, "id")) continue;
    xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
    char *r = g_strdup((char *)v);
    xmlFree(v);
    return r;
  }
  return NULL;
}

static const char *rel_by_type(GHashTable *rels, const char *suffix) {
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, rels);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    Rel *r = v;
    if (!r->external && g_str_has_suffix(r->type, suffix)) return r->target;
  }
  return NULL;
}

static xmlDocPtr load_xml(Pptx *x, const char *part) {
  GBytes *b = part_get(x, part);
  xmlDocPtr d = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  return d;
}

static char *link_action(GHashTable *rels, xmlNodePtr h) {
  if (!h) return NULL;
  char *act = od_xml_attr(h, "action"), *id = rel_attr(h), *out = NULL;
  Rel *r = id && *id && rels ? g_hash_table_lookup(rels, id) : NULL;
  const char *jump = act ? strstr(act, "jump=") : NULL;
  if (jump) {
    static const struct { const char *n, *a; } jumps[] = {{"nextslide", "#next"}, {"previousslide", "#prev"}, {"firstslide", "#first"},
      {"lastslideviewed", "#back"}, {"lastslide", "#last"}, {"endshow", "#end"}};
    for (guint i = 0; i < G_N_ELEMENTS(jumps) && !out; i++) if (g_str_has_prefix(jump + 5, jumps[i].n)) out = g_strdup(jumps[i].a);
  } else if (r && g_str_has_suffix(r->type, "/slide")) out = g_strconcat("#slide=", r->target, NULL);
  else if (r && r->external && (!act || !*act)) out = g_strdup(r->target);
  g_free(act);
  g_free(id);
  return out;
}

static double attr_num(xmlNodePtr n, const char *name, double def) {
  char *v = od_xml_attr(n, name);
  if (!v) return def;
  char *end;
  double d = g_ascii_strtod(v, &end);
  if (end == v) d = def;
  g_free(v);
  return d;
}

static double attr_pt(xmlNodePtr n, const char *name, double def_pt) {
  char *v = od_xml_attr(n, name);
  if (!v) return def_pt;
  double d = g_ascii_strtod(v, NULL) / SL_EMU_PER_PT;
  g_free(v);
  return d;
}

static gboolean attr_bool(xmlNodePtr n, const char *name, gboolean def) {
  char *v = od_xml_attr(n, name);
  if (!v) return def;
  gboolean b = !strcmp(v, "1") || !g_ascii_strcasecmp(v, "true") || !strcmp(v, "on");
  g_free(v);
  return b;
}

static gboolean attr_is(xmlNodePtr n, const char *name, const char *value) {
  char *v = od_xml_attr(n, name);
  gboolean r = v && !strcmp(v, value);
  g_free(v);
  return r;
}

static void rgb_to_hsl(float r, float g, float b, float *h, float *s, float *l) {
  float mx = MAX(r, MAX(g, b)), mn = MIN(r, MIN(g, b));
  *l = (mx + mn) / 2;
  if (mx == mn) { *h = *s = 0; return; }
  float d = mx - mn;
  *s = *l > 0.5f ? d / (2 - mx - mn) : d / (mx + mn);
  if (mx == r) *h = (g - b) / d + (g < b ? 6 : 0);
  else if (mx == g) *h = (b - r) / d + 2;
  else *h = (r - g) / d + 4;
  *h /= 6;
}

static float hue2rgb(float p, float q, float t) {
  if (t < 0) t += 1;
  if (t > 1) t -= 1;
  if (t < 1.f / 6) return p + (q - p) * 6 * t;
  if (t < 1.f / 2) return q;
  if (t < 2.f / 3) return p + (q - p) * (2.f / 3 - t) * 6;
  return p;
}

static void hsl_to_rgb(float h, float s, float l, float *r, float *g, float *b) {
  if (s == 0) { *r = *g = *b = l; return; }
  float q = l < 0.5f ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
  *r = hue2rgb(p, q, h + 1.f / 3);
  *g = hue2rgb(p, q, h);
  *b = hue2rgb(p, q, h - 1.f / 3);
}

static float lin(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
static float unlin(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1 / 2.4f) - 0.055f; }

static void apply_transforms(SlColor *c, xmlNodePtr node) {
  OD_XML_FOREACH(t, node) {
    float v = attr_num(t, "val", 0) / 100000.f;
    const char *n = (const char *)t->name;
    if (!strcmp(n, "alpha")) c->a = v;
    else if (!strcmp(n, "alphaMod")) c->a *= v;
    else if (!strcmp(n, "alphaOff")) c->a = CLAMP(c->a + v, 0, 1);
    else if (!strcmp(n, "lumMod") || !strcmp(n, "lumOff") || !strcmp(n, "satMod") || !strcmp(n, "satOff") ||
             !strcmp(n, "hueMod") || !strcmp(n, "hueOff") || !strcmp(n, "lum") || !strcmp(n, "sat") || !strcmp(n, "hue")) {
      float h, s, l;
      rgb_to_hsl(c->r, c->g, c->b, &h, &s, &l);
      if (!strcmp(n, "lumMod")) l *= v;
      else if (!strcmp(n, "lumOff")) l += v;
      else if (!strcmp(n, "lum")) l = v;
      else if (!strcmp(n, "satMod")) s *= v;
      else if (!strcmp(n, "satOff")) s += v;
      else if (!strcmp(n, "sat")) s = v;
      else if (!strcmp(n, "hueMod")) h = fmodf(h * v, 1);
      else if (!strcmp(n, "hueOff")) h = fmodf(h + attr_num(t, "val", 0) / 21600000.f + 1, 1);
      else if (!strcmp(n, "hue")) h = attr_num(t, "val", 0) / 21600000.f;
      hsl_to_rgb(h, CLAMP(s, 0, 1), CLAMP(l, 0, 1), &c->r, &c->g, &c->b);
    } else if (!strcmp(n, "tint")) {
      c->r = unlin(lin(c->r) * v + (1 - v));
      c->g = unlin(lin(c->g) * v + (1 - v));
      c->b = unlin(lin(c->b) * v + (1 - v));
    } else if (!strcmp(n, "shade")) {
      c->r = unlin(lin(c->r) * v);
      c->g = unlin(lin(c->g) * v);
      c->b = unlin(lin(c->b) * v);
    } else if (!strcmp(n, "inv")) {
      c->r = 1 - c->r; c->g = 1 - c->g; c->b = 1 - c->b;
    } else if (!strcmp(n, "gray")) {
      float y = c->r * 0.3f + c->g * 0.59f + c->b * 0.11f;
      c->r = c->g = c->b = y;
    } else if (!strcmp(n, "comp")) {
      float h, s, l;
      rgb_to_hsl(c->r, c->g, c->b, &h, &s, &l);
      hsl_to_rgb(fmodf(h + 0.5f, 1), s, l, &c->r, &c->g, &c->b);
    }
  }
  c->r = CLAMP(c->r, 0, 1);
  c->g = CLAMP(c->g, 0, 1);
  c->b = CLAMP(c->b, 0, 1);
}

static const struct { const char *name; guint32 rgb; } preset_colors[] = {
  {"black", 0x000000}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000}, {"blue", 0x0000ff},
  {"yellow", 0xffff00}, {"gray", 0x808080}, {"grey", 0x808080}, {"silver", 0xc0c0c0}, {"orange", 0xffa500},
  {"purple", 0x800080}, {"navy", 0x000080}, {"teal", 0x008080}, {"maroon", 0x800000}, {"lime", 0x00ff00},
  {"aqua", 0x00ffff}, {"cyan", 0x00ffff}, {"magenta", 0xff00ff}, {"fuchsia", 0xff00ff}, {"olive", 0x808000},
  {"darkGray", 0xa9a9a9}, {"lightGray", 0xd3d3d3}, {"darkBlue", 0x00008b}, {"darkRed", 0x8b0000},
  {"darkGreen", 0x006400}, {"gold", 0xffd700}, {"pink", 0xffc0cb}, {"brown", 0xa52a2a},
};

static int scheme_index(const Src *s, const char *val) {
  for (int i = 0; i < N_SCHEME; i++)
    if (!strcmp(val, logical_names[i])) return s->map ? s->map->map[i] : i;
  for (int i = 0; i < N_SCHEME; i++)
    if (!strcmp(val, scheme_names[i])) return i;
  return -1;
}

static gboolean parse_color_el(const Src *s, xmlNodePtr c, const SlColor *ph, SlColor *out) {
  if (!c || c->type != XML_ELEMENT_NODE) return FALSE;
  const char *n = (const char *)c->name;
  SlColor col = sl_rgb(0);
  char *v = od_xml_attr(c, "val");
  gboolean ok = TRUE;
  if (!strcmp(n, "srgbClr")) ok = sl_color_parse(v, &col);
  else if (!strcmp(n, "schemeClr")) {
    if (v && !strcmp(v, "phClr")) {
      if (ph) col = *ph;
    } else if (v) {
      int i = scheme_index(s, v);
      if (i >= 0 && s->theme) col = s->theme->scheme[i];
      else ok = FALSE;
    } else ok = FALSE;
  } else if (!strcmp(n, "sysClr")) {
    char *last = od_xml_attr(c, "lastClr");
    if (!sl_color_parse(last, &col)) col = (v && strstr(v, "Text")) ? sl_rgb(0) : sl_rgb(0xffffff);
    if (v && !strcmp(v, "windowText")) col = last ? col : sl_rgb(0);
    g_free(last);
  } else if (!strcmp(n, "prstClr")) {
    ok = FALSE;
    for (guint i = 0; v && i < G_N_ELEMENTS(preset_colors); i++)
      if (!g_ascii_strcasecmp(v, preset_colors[i].name)) { col = sl_rgb(preset_colors[i].rgb); ok = TRUE; }
    if (!ok) { col = sl_rgb(0); ok = TRUE; }
  } else if (!strcmp(n, "scrgbClr")) {
    col.r = unlin(attr_num(c, "r", 0) / 100000.f);
    col.g = unlin(attr_num(c, "g", 0) / 100000.f);
    col.b = unlin(attr_num(c, "b", 0) / 100000.f);
  } else if (!strcmp(n, "hslClr")) {
    hsl_to_rgb(attr_num(c, "hue", 0) / 21600000.f, attr_num(c, "sat", 0) / 100000.f, attr_num(c, "lum", 0) / 100000.f,
               &col.r, &col.g, &col.b);
  } else ok = FALSE;
  g_free(v);
  if (!ok) return FALSE;
  apply_transforms(&col, c);
  *out = col;
  return TRUE;
}

static gboolean parse_color_in(const Src *s, xmlNodePtr parent, const SlColor *ph, SlColor *out) {
  OD_XML_FOREACH(c, parent) if (parse_color_el(s, c, ph, out)) return TRUE;
  return FALSE;
}

static void add_media(Pptx *x, const char *part) {
  if (!part || g_hash_table_contains(x->pres->media, part) || !x->zip) return;
  GBytes *b = od_zip_get(x->zip, part);
  if (b) {
    sl_pres_add_media(x->pres, part, b);
    g_bytes_unref(b);
  }
}

static char *blip_part(const Src *s, xmlNodePtr blip, char **svg_out) {
  if (!blip) return NULL;
  char *id = od_xml_attr(blip, "embed");
  const char *t = rel_target(s->rels, id);
  char *part = g_strdup(t);
  g_free(id);
  if (part) add_media(s->x, part);
  if (svg_out) {
    xmlNodePtr svg = od_xml_find(blip, "svgBlip");
    if (svg) {
      char *sid = od_xml_attr(svg, "embed");
      const char *st = rel_target(s->rels, sid);
      if (st) {
        *svg_out = g_strdup(st);
        add_media(s->x, st);
      }
      g_free(sid);
    }
  }
  return part;
}

static void fx_color(GString *o, const SlColor *c) {
  g_string_append_printf(o, " %02x%02x%02x", (int)(CLAMP(c->r, 0, 1) * 255 + .5f), (int)(CLAMP(c->g, 0, 1) * 255 + .5f), (int)(CLAMP(c->b, 0, 1) * 255 + .5f));
}

static char *blip_fx(const Src *s, xmlNodePtr blip, const SlColor *ph) {
  GString *o = g_string_new(NULL);
  OD_XML_FOREACH(c, blip) {
    const char *n = (const char *)c->name;
    if (!strcmp(n, "grayscl")) g_string_append(o, " gray");
    else if (!strcmp(n, "biLevel")) g_string_append_printf(o, " bi %d", (int)attr_num(c, "thresh", 50000) / 1000);
    else if (!strcmp(n, "lum")) {
      int b = (int)attr_num(c, "bright", 0) / 1000, k = (int)attr_num(c, "contrast", 0) / 1000;
      if (b || k) g_string_append_printf(o, " lum %d %d", b, k);
    } else if (!strcmp(n, "duotone")) {
      SlColor two[2] = {sl_rgb(0), sl_rgb(0xffffff)};
      int i = 0;
      OD_XML_FOREACH(k, c) if (i < 2 && parse_color_el(s, k, ph, &two[i])) i++;
      g_string_append(o, " duo");
      fx_color(o, &two[0]);
      fx_color(o, &two[1]);
    } else if (!strcmp(n, "clrChange")) {
      SlColor a = sl_rgb(0xffffff), b = a;
      parse_color_in(s, od_xml_child(c, "clrFrom"), ph, &a);
      parse_color_in(s, od_xml_child(c, "clrTo"), ph, &b);
      g_string_append(o, " clr");
      fx_color(o, &a);
      fx_color(o, &b);
      g_string_append_printf(o, " %d", (int)(b.a * 100));
    }
  }
  return o->len ? g_string_free(o, FALSE) : (g_string_free(o, TRUE), NULL);
}

static gboolean parse_fill_el(const Src *s, xmlNodePtr el, const SlColor *ph, SlFill *out) {
  if (!el || el->type != XML_ELEMENT_NODE) return FALSE;
  const char *n = (const char *)el->name;
  if (!strcmp(n, "noFill")) {
    sl_fill_clear(out);
    return TRUE;
  }
  if (!strcmp(n, "solidFill")) {
    SlColor c = sl_rgb(0);
    parse_color_in(s, el, ph, &c);
    sl_fill_solid(out, c);
    return TRUE;
  }
  if (!strcmp(n, "gradFill")) {
    sl_fill_clear(out);
    xmlNodePtr lst = od_xml_child(el, "gsLst");
    GArray *stops = g_array_new(FALSE, FALSE, sizeof(SlStop));
    OD_XML_FOREACH(gs, lst) {
      if (!od_xml_is(gs, "gs")) continue;
      SlStop st = {attr_num(gs, "pos", 0) / 100000.f, sl_rgb(0)};
      parse_color_in(s, gs, ph, &st.c);
      g_array_append_val(stops, st);
    }
    if (!stops->len) {
      g_array_free(stops, TRUE);
      return FALSE;
    }
    out->type = SL_FILL_GRAD;
    out->n_stops = stops->len;
    out->stops = (SlStop *)g_array_free(stops, FALSE);
    for (int i = 1; i < out->n_stops; i++)
      for (int k = i; k > 0 && out->stops[k].pos < out->stops[k - 1].pos; k--) {
        SlStop t = out->stops[k]; out->stops[k] = out->stops[k - 1]; out->stops[k - 1] = t;
      }
    xmlNodePtr l = od_xml_child(el, "lin");
    out->angle = l ? attr_num(l, "ang", 0) / 60000.f : 90;
    xmlNodePtr path = od_xml_child(el, "path");
    if (path) {
      out->radial = TRUE;
      xmlNodePtr ft = od_xml_child(path, "fillToRect");
      out->boxed = !attr_is(path, "path", "circle");
      for (int i = 0; i < 4; i++) out->focus[i] = attr_num(ft, (const char *[]){"l", "t", "r", "b"}[i], 0) / 100000.f;
      if (ft) {
        out->off_x = (attr_num(ft, "l", 0) - attr_num(ft, "r", 0)) / 200000.f;
        out->off_y = (attr_num(ft, "t", 0) - attr_num(ft, "b", 0)) / 200000.f;
      }
    }
    out->color = out->stops[0].c;
    return TRUE;
  }
  if (!strcmp(n, "blipFill")) {
    sl_fill_clear(out);
    xmlNodePtr blip = od_xml_child(el, "blip");
    char *part = blip_part(s, blip, NULL);
    if (!part) return TRUE;
    out->type = SL_FILL_IMAGE;
    out->image = part;
    out->image_alpha = 1;
    out->fx = blip_fx(s, blip, ph);
    xmlNodePtr am = od_xml_child(blip, "alphaModFix");
    if (am) out->image_alpha = attr_num(am, "amt", 100000) / 100000.f;
    static const char *sides[4] = {"l", "t", "r", "b"};
    xmlNodePtr sr = od_xml_child(el, "srcRect"), fr = od_xml_child(od_xml_child(el, "stretch"), "fillRect");
    for (int i = 0; i < 4; i++) {
      out->crop[i] = attr_num(sr, sides[i], 0) / 100000.f;
      out->rect[i] = attr_num(fr, sides[i], 0) / 100000.f;
    }
    xmlNodePtr tile = od_xml_child(el, "tile");
    if (tile) {
      out->tile = TRUE;
      out->tile_sx = attr_num(tile, "sx", 100000) / 100000.f;
      out->tile_sy = attr_num(tile, "sy", 100000) / 100000.f;
      out->tile_tx = attr_pt(tile, "tx", 0);
      out->tile_ty = attr_pt(tile, "ty", 0);
      char *flip = od_xml_attr(tile, "flip"), *al = od_xml_attr(tile, "algn");
      out->tile_fx = flip && strchr(flip, 'x');
      out->tile_fy = flip && strchr(flip, 'y');
      if (al) {
        gboolean ctr = !strcmp(al, "ctr");
        out->tile_ax = strchr(al, 'l') ? 0 : !ctr && strchr(al, 'r') ? 2 : 1;
        out->tile_ay = ctr ? 1 : strchr(al, 't') ? 0 : strchr(al, 'b') ? 2 : 1;
      }
      g_free(flip);
      g_free(al);
    }
    return TRUE;
  }
  if (!strcmp(n, "pattFill")) {
    SlColor fg = sl_rgb(0), bg = sl_rgb(0xffffff);
    parse_color_in(s, od_xml_child(el, "fgClr"), ph, &fg);
    parse_color_in(s, od_xml_child(el, "bgClr"), ph, &bg);
    SlColor c = {(fg.r + bg.r * 2) / 3, (fg.g + bg.g * 2) / 3, (fg.b + bg.b * 2) / 3, MAX(fg.a, bg.a)};
    sl_fill_solid(out, c);
    return TRUE;
  }
  if (!strcmp(n, "grpFill")) {
    if (s->grp_fill) sl_fill_copy(out, s->grp_fill);
    else sl_fill_clear(out);
    return TRUE;
  }
  return FALSE;
}

static gboolean parse_fill_in(const Src *s, xmlNodePtr parent, const SlColor *ph, SlFill *out) {
  OD_XML_FOREACH(c, parent) if (parse_fill_el(s, c, ph, out)) return TRUE;
  return FALSE;
}

static SlArrow arrow_type(xmlNodePtr e, int *size) {
  if (!e) return SL_ARROW_NONE;
  char *t = od_xml_attr(e, "type"), *w = od_xml_attr(e, "w");
  SlArrow a = SL_ARROW_NONE;
  if (t) {
    if (!strcmp(t, "triangle")) a = SL_ARROW_TRIANGLE;
    else if (!strcmp(t, "arrow")) a = SL_ARROW_OPEN;
    else if (!strcmp(t, "stealth")) a = SL_ARROW_STEALTH;
    else if (!strcmp(t, "oval")) a = SL_ARROW_OVAL;
    else if (!strcmp(t, "diamond")) a = SL_ARROW_DIAMOND;
  }
  *size = !w ? 1 : !strcmp(w, "sm") ? 0 : !strcmp(w, "lg") ? 2 : 1;
  g_free(t);
  g_free(w);
  return a;
}

static void parse_line(const Src *s, xmlNodePtr ln, const SlColor *ph, SlLine *line) {
  if (!ln) return;
  char *w = od_xml_attr(ln, "w");
  if (w) {
    line->width = g_ascii_strtod(w, NULL) / SL_EMU_PER_PT;
    g_free(w);
  }
  parse_fill_in(s, ln, ph, &line->fill);
  xmlNodePtr d = od_xml_child(ln, "prstDash");
  if (d) {
    char *v = od_xml_attr(d, "val");
    if (v) {
      if (!strcmp(v, "solid")) line->dash = 0;
      else if (!strcmp(v, "dot") || !strcmp(v, "sysDot")) line->dash = 2;
      else if (strstr(v, "DashDot") || strstr(v, "dashDot")) line->dash = 3;
      else if (strstr(v, "lgDash")) line->dash = 4;
      else line->dash = 1;
    }
    g_free(v);
  }
  xmlNodePtr h = od_xml_child(ln, "headEnd"), t = od_xml_child(ln, "tailEnd");
  if (h) line->head = arrow_type(h, &line->head_size);
  if (t) line->tail = arrow_type(t, &line->tail_size);
}

static xmlNodePtr style_list_item(xmlNodePtr list, int idx) {
  int i = 0;
  OD_XML_FOREACH(c, list) if (++i == idx) return c;
  return NULL;
}

static gboolean style_fill(const Src *s, xmlNodePtr style, SlFill *out) {
  xmlNodePtr ref = od_xml_child(style, "fillRef");
  if (!ref || !s->theme) return FALSE;
  int idx = (int)attr_num(ref, "idx", 0);
  SlColor ph = sl_rgb(0);
  parse_color_in(s, ref, NULL, &ph);
  if (idx == 0) { sl_fill_clear(out); return TRUE; }
  xmlNodePtr el = idx >= 1000 ? style_list_item(s->theme->bg_styles, idx - 1000) : style_list_item(s->theme->fill_styles, idx);
  if (!el) { sl_fill_solid(out, ph); return TRUE; }
  Src ts = *s;
  if (s->theme->rels) ts.rels = s->theme->rels;
  if (!parse_fill_el(&ts, el, &ph, out)) sl_fill_solid(out, ph);
  return TRUE;
}

static gboolean style_line(const Src *s, xmlNodePtr style, SlLine *out) {
  xmlNodePtr ref = od_xml_child(style, "lnRef");
  if (!ref || !s->theme) return FALSE;
  int idx = (int)attr_num(ref, "idx", 0);
  SlColor ph = sl_rgb(0);
  parse_color_in(s, ref, NULL, &ph);
  if (idx == 0) { sl_fill_clear(&out->fill); return TRUE; }
  xmlNodePtr el = style_list_item(s->theme->line_styles, idx);
  out->width = 0.75f;
  sl_fill_solid(&out->fill, ph);
  if (el) parse_line(s, el, &ph, out);
  return TRUE;
}

typedef struct {
  float size;
  gboolean b, i, u, strike;
  int baseline;
  SlColor color;
  char font[96];
  gboolean link;
  int caps;
  float spacing;
  gboolean has_mark;
  SlColor mark;
} Rs;

typedef struct {
  SlAlign align;
  float mar_l, indent;
  float line_pct, line_pts;
  float bef_pts, bef_pct, aft_pts, aft_pct;
  SlBulletType bullet;
  char bu_char[16];
  char bu_font[64];
  gboolean bu_has_color;
  SlColor bu_color;
  float bu_size, bu_size_pts;
  int bu_scheme, bu_start;
  float tab_size, tabs[SL_MAX_TABS];
  char tab_align[SL_MAX_TABS];
  int n_tabs;
  Rs r;
} Ps;

typedef struct {
  xmlNodePtr lists[6];
  int n;
  int fontref_after;
  gboolean has_fontref;
  SlColor fontref_color;
  char fontref_font[96];
  xmlNodePtr bodies[4];
  int n_bodies;
} TxChain;

static void resolve_font(const Src *s, const char *tf, char *out, gsize n) {
  if (!tf || !*tf) return;
  if (tf[0] == '+' && s->theme) {
    const char *f = g_str_has_prefix(tf, "+mj") ? s->theme->major : s->theme->minor;
    if (f && *f) g_strlcpy(out, f, n);
    return;
  }
  g_strlcpy(out, tf, n);
}

static void apply_rpr(const Src *s, Rs *r, xmlNodePtr rpr) {
  if (!rpr) return;
  char *v;
  if ((v = od_xml_attr(rpr, "sz"))) { r->size = g_ascii_strtod(v, NULL) / 100.f; g_free(v); }
  if ((v = od_xml_attr(rpr, "b"))) { r->b = !strcmp(v, "1") || !strcmp(v, "true"); g_free(v); }
  if ((v = od_xml_attr(rpr, "i"))) { r->i = !strcmp(v, "1") || !strcmp(v, "true"); g_free(v); }
  if ((v = od_xml_attr(rpr, "u"))) { r->u = !strcmp(v, "none") ? 0 : g_str_has_prefix(v, "dbl") || !strcmp(v, "wavyDbl") ? 2 : 1; g_free(v); }
  if ((v = od_xml_attr(rpr, "cap"))) { r->caps = !strcmp(v, "all") ? 2 : !strcmp(v, "small") ? 1 : 0; g_free(v); }
  if ((v = od_xml_attr(rpr, "spc"))) { r->spacing = CLAMP(g_ascii_strtod(v, NULL) / 100, -50, 500); g_free(v); }
  if ((v = od_xml_attr(rpr, "strike"))) { r->strike = strcmp(v, "noStrike") != 0; g_free(v); }
  if ((v = od_xml_attr(rpr, "baseline"))) { r->baseline = (int)(g_ascii_strtod(v, NULL) / 1000); g_free(v); }
  OD_XML_FOREACH(c, rpr) {
    if (od_xml_is(c, "solidFill")) parse_color_in(s, c, NULL, &r->color);
    else if (od_xml_is(c, "gradFill")) {
      SlFill f = {0};
      if (parse_fill_el(s, c, NULL, &f) && f.n_stops) {
        SlColor m = {0};
        for (int i = 0; i < f.n_stops; i++) {
          const SlColor *k = &f.stops[i].c;
          m.r += k->r / f.n_stops; m.g += k->g / f.n_stops; m.b += k->b / f.n_stops; m.a += k->a / f.n_stops;
        }
        r->color = m;
      }
      sl_fill_clear(&f);
    } else if (od_xml_is(c, "latin")) {
      char *tf = od_xml_attr(c, "typeface");
      resolve_font(s, tf, r->font, sizeof r->font);
      g_free(tf);
    } else if (od_xml_is(c, "highlight")) r->has_mark = parse_color_in(s, c, NULL, &r->mark);
    else if (od_xml_is(c, "hlinkClick")) {
      r->link = TRUE;
      if (s->theme) r->color = s->theme->scheme[10];
      r->u = TRUE;
    }
  }
}

static void apply_ppr(const Src *s, Ps *p, xmlNodePtr ppr) {
  if (!ppr) return;
  char *v;
  if ((v = od_xml_attr(ppr, "algn"))) {
    p->align = !strcmp(v, "ctr") ? SL_ALIGN_CENTER : !strcmp(v, "r") ? SL_ALIGN_RIGHT
             : (!strcmp(v, "just") || !strcmp(v, "dist")) ? SL_ALIGN_JUSTIFY : SL_ALIGN_LEFT;
    g_free(v);
  }
  if ((v = od_xml_attr(ppr, "marL"))) { p->mar_l = g_ascii_strtod(v, NULL) / SL_EMU_PER_PT; g_free(v); }
  p->tab_size = attr_pt(ppr, "defTabSz", p->tab_size);
  if ((v = od_xml_attr(ppr, "indent"))) { p->indent = g_ascii_strtod(v, NULL) / SL_EMU_PER_PT; g_free(v); }
  OD_XML_FOREACH(c, ppr) {
    const char *n = (const char *)c->name;
    if (!strcmp(n, "lnSpc")) {
      xmlNodePtr pc = od_xml_child(c, "spcPct"), pt = od_xml_child(c, "spcPts");
      if (pc) { p->line_pct = attr_num(pc, "val", 100000) / 100000.f; p->line_pts = 0; }
      if (pt) { p->line_pts = attr_num(pt, "val", 0) / 100.f; p->line_pct = 0; }
    } else if (!strcmp(n, "spcBef") || !strcmp(n, "spcAft")) {
      gboolean bef = n[3] == 'B';
      xmlNodePtr pc = od_xml_child(c, "spcPct"), pt = od_xml_child(c, "spcPts");
      float *pts = bef ? &p->bef_pts : &p->aft_pts, *pct = bef ? &p->bef_pct : &p->aft_pct;
      if (pt) { *pts = attr_num(pt, "val", 0) / 100.f; *pct = 0; }
      if (pc) { *pct = attr_num(pc, "val", 0) / 100000.f; *pts = 0; }
    } else if (!strcmp(n, "buNone")) p->bullet = SL_BULLET_NONE;
    else if (!strcmp(n, "buChar")) {
      char *ch = od_xml_attr(c, "char");
      p->bullet = SL_BULLET_CHAR;
      g_strlcpy(p->bu_char, ch && *ch ? ch : "•", sizeof p->bu_char);
      *g_utf8_next_char(p->bu_char) = 0;
      g_free(ch);
    } else if (!strcmp(n, "buBlip")) {
      p->bullet = SL_BULLET_CHAR;
      g_strlcpy(p->bu_char, "•", sizeof p->bu_char);
    } else if (!strcmp(n, "buAutoNum")) {
      p->bullet = SL_BULLET_NUM;
      char *t = od_xml_attr(c, "type");
      static const char *names[] = {"arabicPeriod", "arabicParenR", "arabicParenBoth", "arabicPlain",
                                    "alphaLcPeriod", "alphaUcPeriod", "alphaLcParenR", "alphaUcParenR",
                                    "romanLcPeriod", "romanUcPeriod"};
      p->bu_scheme = 0;
      for (guint i = 0; t && i < G_N_ELEMENTS(names); i++) if (!strcmp(t, names[i])) p->bu_scheme = i;
      p->bu_start = (int)attr_num(c, "startAt", 1);
      g_free(t);
    } else if (!strcmp(n, "buFont")) {
      char *tf = od_xml_attr(c, "typeface");
      p->bu_font[0] = 0;
      resolve_font(s, tf, p->bu_font, sizeof p->bu_font);
      g_free(tf);
    } else if (!strcmp(n, "buFontTx")) p->bu_font[0] = 0;
    else if (!strcmp(n, "buClr")) p->bu_has_color = parse_color_in(s, c, NULL, &p->bu_color);
    else if (!strcmp(n, "buClrTx")) p->bu_has_color = FALSE;
    else if (!strcmp(n, "buSzPct")) { p->bu_size = attr_num(c, "val", 100000) / 100000.f; p->bu_size_pts = 0; }
    else if (!strcmp(n, "buSzPts")) { p->bu_size_pts = attr_num(c, "val", 0) / 100.f; }
    else if (!strcmp(n, "buSzTx")) { p->bu_size = 1; p->bu_size_pts = 0; }
    else if (!strcmp(n, "tabLst")) {
      p->n_tabs = 0;
      OD_XML_FOREACH(tab, c) {
        if (!od_xml_is(tab, "tab") || p->n_tabs == SL_MAX_TABS) continue;
        char *al = od_xml_attr(tab, "algn");
        p->tabs[p->n_tabs] = attr_pt(tab, "pos", 0);
        p->tab_align[p->n_tabs++] = al && *al ? (!strcmp(al, "ctr") ? 'c' : *al) : 'l';
        g_free(al);
      }
    } else if (!strcmp(n, "defRPr")) apply_rpr(s, &p->r, c);
  }
}

static void apply_list(const Src *s, Ps *p, xmlNodePtr list, int level) {
  if (!list) return;
  apply_ppr(s, p, od_xml_child(list, "defPPr"));
  char name[16];
  g_snprintf(name, sizeof name, "lvl%dpPr", CLAMP(level, 0, 8) + 1);
  apply_ppr(s, p, od_xml_child(list, name));
}

static void ps_defaults(const Src *s, Ps *p) {
  memset(p, 0, sizeof *p);
  p->r.size = 18;
  p->r.color = s->theme ? s->theme->scheme[s->map ? s->map->map[0] : 0] : sl_rgb(0);
  if (s->theme && s->theme->minor) g_strlcpy(p->r.font, s->theme->minor, sizeof p->r.font);
  else g_strlcpy(p->r.font, "Calibri", sizeof p->r.font);
  p->bu_size = 1;
  p->bu_start = 1;
}

static void ps_resolve(const Src *s, const TxChain *ch, int level, Ps *p) {
  ps_defaults(s, p);
  for (int i = 0; i < ch->n; i++) {
    if (ch->has_fontref && i == ch->fontref_after) {
      p->r.color = ch->fontref_color;
      if (ch->fontref_font[0]) g_strlcpy(p->r.font, ch->fontref_font, sizeof p->r.font);
    }
    apply_list(s, p, ch->lists[i], level);
  }
  if (ch->has_fontref && ch->fontref_after >= ch->n) {
    p->r.color = ch->fontref_color;
    if (ch->fontref_font[0]) g_strlcpy(p->r.font, ch->fontref_font, sizeof p->r.font);
  }
}

static void fix_bullet(char *ch, gsize n, const char *font) {
  if (!font || !*font) return;
  gunichar c = g_utf8_get_char(ch);
  const char *r = NULL;
  if (!g_ascii_strncasecmp(font, "Wingdings", 9)) {
    switch (c) {
      case 0xA7: r = "▪"; break;
      case 'n': r = "■"; break;
      case 0xD8: r = "➢"; break;
      case 0xFC: r = "✓"; break;
      case 'q': r = "❑"; break;
      case 'v': r = "❖"; break;
      case 'l': r = "●"; break;
      case 'o': r = "○"; break;
      case 0x9F: r = "•"; break;
      case 0xE0: r = "→"; break;
      case 0xE8: r = "➔"; break;
      case 0xF0: r = "⇨"; break;
      case 'w': r = "◆"; break;
      case 'u': r = "◆"; break;
      case 's': r = "◆"; break;
      default: if (c < 0x100 && c > 0x20) r = "•";
    }
  } else if (!g_ascii_strcasecmp(font, "Symbol")) {
    if (c == 0xB7) r = "•";
    else if (c == 0xAE) r = "→";
    else if (c < 0x100 && c > 0x20 && !g_ascii_isalnum(c)) r = "•";
  } else if (c >= 0xF000 && c <= 0xF0FF) r = "•";
  if (r) g_strlcpy(ch, r, n);
}

static void finish_para(SlPara *para, const Ps *p) {
  para->align = p->align;
  para->mar_l = p->mar_l;
  para->indent = p->indent;
  para->line_pct = p->line_pct;
  para->line_pts = p->line_pts;
  float size = para->n_runs ? para->runs[0].size : para->end_size;
  para->spc_bef = p->bef_pts + p->bef_pct * size * 1.2f;
  para->spc_aft = p->aft_pts + p->aft_pct * size * 1.2f;
  para->bullet = p->bullet;
  if (p->bullet == SL_BULLET_CHAR) {
    char ch[16];
    g_strlcpy(ch, p->bu_char, sizeof ch);
    fix_bullet(ch, sizeof ch, p->bu_font);
    para->bu_char = g_strdup(ch);
    gboolean symbol = !g_ascii_strncasecmp(p->bu_font, "Wingdings", 9) || !g_ascii_strcasecmp(p->bu_font, "Symbol");
    para->bu_font = p->bu_font[0] && !symbol ? g_strdup(p->bu_font) : NULL;
  }
  para->bu_has_color = p->bu_has_color;
  para->bu_color = p->bu_color;
  para->bu_size = p->bu_size_pts > 0 && size > 0 ? p->bu_size_pts / size : p->bu_size;
  para->bu_scheme = p->bu_scheme;
  para->bu_start = p->bu_start;
  para->tab_size = p->tab_size;
  para->n_tabs = p->n_tabs;
  memcpy(para->tabs, p->tabs, sizeof para->tabs);
  memcpy(para->tab_align, p->tab_align, sizeof para->tab_align);
}

static void run_from(SlRun *r, const Rs *rs) {
  r->size = rs->size;
  r->bold = rs->b;
  r->italic = rs->i;
  r->underline = rs->u;
  r->strike = rs->strike;
  r->baseline = rs->baseline;
  r->color = rs->color;
  r->caps = rs->caps;
  r->spacing = rs->spacing;
  r->has_mark = rs->has_mark;
  r->mark = rs->mark;
  g_free(r->font);
  r->font = g_strdup(rs->font);
}

static void parse_body_pr(const Src *s, SlText *t, xmlNodePtr bp) {
  if (!bp) return;
  t->ins_l = attr_pt(bp, "lIns", t->ins_l);
  t->ins_t = attr_pt(bp, "tIns", t->ins_t);
  t->ins_r = attr_pt(bp, "rIns", t->ins_r);
  t->ins_b = attr_pt(bp, "bIns", t->ins_b);
  char *v;
  if ((v = od_xml_attr(bp, "anchor"))) {
    t->anchor = !strcmp(v, "ctr") ? SL_ANCHOR_MIDDLE : !strcmp(v, "b") ? SL_ANCHOR_BOTTOM : SL_ANCHOR_TOP;
    g_free(v);
  }
  t->anchor_ctr = attr_bool(bp, "anchorCtr", t->anchor_ctr);
  t->rot = attr_num(bp, "rot", t->rot * 60000) / 60000;
  t->cols = CLAMP((int)attr_num(bp, "numCol", t->cols), 0, 16);
  t->col_gap = attr_pt(bp, "spcCol", t->col_gap);
  if ((v = od_xml_attr(bp, "wrap"))) { t->wrap = strcmp(v, "none") != 0; g_free(v); }
  if ((v = od_xml_attr(bp, "vert"))) {
    t->vert = (!strcmp(v, "vert") || !strcmp(v, "eaVert") || !strcmp(v, "wordArtVertRtl")) ? 1 : !strcmp(v, "vert270") ? 2 : !strcmp(v, "wordArtVert") ? 3 : 0;
    g_free(v);
  }
  xmlNodePtr n;
  if ((n = od_xml_child(bp, "normAutofit"))) {
    t->autofit = SL_AUTOFIT_SHRINK;
    t->font_scale = attr_num(n, "fontScale", 100000) / 100000.f;
    t->spc_reduction = attr_num(n, "lnSpcReduction", 0) / 100000.f;
  } else if (od_xml_child(bp, "spAutoFit")) {
    t->autofit = SL_AUTOFIT_RESIZE;
    t->font_scale = 1;
  } else if (od_xml_child(bp, "noAutofit")) {
    t->autofit = SL_AUTOFIT_NONE;
    t->font_scale = 1;
  }
}

static xmlNodePtr drawing_rpr(xmlNodePtr n, int depth) {
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, "rPr") && c->ns && c->ns->href && strstr((const char *)c->ns->href, "drawingml")) return c;
    xmlNodePtr r = depth < 40 ? drawing_rpr(c, depth + 1) : NULL;
    if (r) return r;
  }
  return NULL;
}

static void math_text(xmlNodePtr n, GString *out, int depth) {
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, "t")) {
      char *t = od_xml_text(c);
      if (t) g_string_append(out, t);
      g_free(t);
    } else if (depth < 60) math_text(c, out, depth + 1);
  }
}

static SlText *parse_txbody(const Src *s, xmlNodePtr tx, TxChain *ch, gboolean keep_xml) {
  if (!tx) return NULL;
  SlText *t = sl_text_new();
  for (int i = 0; i < ch->n_bodies; i++) parse_body_pr(s, t, ch->bodies[i]);
  xmlNodePtr bp = od_xml_child(tx, "bodyPr"), ls = od_xml_child(tx, "lstStyle");
  parse_body_pr(s, t, bp);
  if (ls && ch->n < (int)G_N_ELEMENTS(ch->lists)) ch->lists[ch->n++] = ls;
  if (keep_xml) {
    t->bodypr_xml = sl_xml_node_string(bp);
    t->lststyle_xml = sl_xml_node_string(ls);
  }
  OD_XML_FOREACH(pn, tx) {
    if (!od_xml_is(pn, "p")) continue;
    xmlNodePtr ppr = od_xml_child(pn, "pPr");
    int level = ppr ? (int)attr_num(ppr, "lvl", 0) : 0;
    Ps ps;
    ps_resolve(s, ch, level, &ps);
    apply_ppr(s, &ps, ppr);
    SlPara *para = sl_text_add_para(t);
    para->level = level;
    if (keep_xml) para->ppr_xml = sl_xml_node_string(ppr);
    para->end_size = ps.r.size;
    Rs end_rs = ps.r;
    OD_XML_FOREACH(rn, pn) {
      const char *n = (const char *)rn->name;
      gboolean is_r = !strcmp(n, "r"), is_fld = !strcmp(n, "fld"), is_br = !strcmp(n, "br");
      if (!strcmp(n, "m")) {
        GString *f = g_string_new(NULL);
        math_text(rn, f, 0);
        Rs rs = ps.r;
        apply_rpr(s, &rs, drawing_rpr(rn, 0));
        rs.i = TRUE;
        if (f->len) {
          SlRun *r = sl_para_add_run(para, f->str);
          run_from(r, &rs);
          xmlNodePtr top = od_xml_child(rn, "oMathPara");
          if (!top) top = od_xml_child(rn, "oMath");
          char *xml = top ? sl_xml_node_string(top) : NULL;
          r->math = xml ? wm_omml_tex(xml, &r->math_display) : NULL;
          if (!r->math) r->math = g_strdup("");
          g_free(xml);
        }
        g_string_free(f, TRUE);
        continue;
      }
      if (!is_r && !is_fld && !is_br) {
        if (!strcmp(n, "endParaRPr")) {
          Rs rs = ps.r;
          apply_rpr(s, &rs, rn);
          para->end_size = rs.size;
          end_rs = rs;
          if (keep_xml) para->endrpr_xml = sl_xml_node_string(rn);
        }
        continue;
      }
      xmlNodePtr rpr = od_xml_child(rn, "rPr");
      Rs rs = ps.r;
      apply_rpr(s, &rs, rpr);
      char *text = is_br ? g_strdup("") : od_xml_text(od_xml_child(rn, "t"));
      SlRun *r = sl_para_add_run(para, text);
      g_free(text);
      run_from(r, &rs);
      if (rs.link && s->is_slide) r->link = link_action(s->rels, od_xml_child(rpr, "hlinkClick"));
      if (is_br) r->kind = SL_RUN_BREAK;
      else if (is_fld) {
        char *type = od_xml_attr(rn, "type");
        r->kind = type && !strcmp(type, "slidenum") ? SL_RUN_FIELD_SLIDENUM : SL_RUN_FIELD;
        r->fld = type;
      }
      if (keep_xml) r->rpr_xml = sl_xml_node_string(rpr);
    }
    if (!para->n_runs) {
      SlRun *r = sl_para_add_run(para, "");
      run_from(r, &end_rs);
    }
    finish_para(para, &ps);
    gboolean all_display = para->n_runs > 0;
    for (int k = 0; k < para->n_runs; k++) if (!para->runs[k].math || !para->runs[k].math_display) all_display = FALSE;
    if (all_display) {
      xmlNodePtr jc = od_xml_find(od_xml_find(pn, "oMathParaPr"), "jc");
      char *v = jc ? od_xml_attr(jc, "val") : NULL;
      para->align = v && !strcmp(v, "left") ? SL_ALIGN_LEFT : v && !strcmp(v, "right") ? SL_ALIGN_RIGHT : SL_ALIGN_CENTER;
      g_free(v);
    }
  }
  if (!t->n_paras) {
    Ps ps;
    ps_resolve(s, ch, 0, &ps);
    SlPara *para = sl_text_add_para(t);
    para->end_size = ps.r.size;
    run_from(sl_para_add_run(para, ""), &ps.r);
    finish_para(para, &ps);
  }
  return t;
}

static SlPhType ph_type_of(const char *t) {
  if (!t) return SL_PH_OBJ;
  if (!strcmp(t, "title")) return SL_PH_TITLE;
  if (!strcmp(t, "ctrTitle")) return SL_PH_CTR_TITLE;
  if (!strcmp(t, "subTitle")) return SL_PH_SUBTITLE;
  if (!strcmp(t, "body")) return SL_PH_BODY;
  if (!strcmp(t, "obj")) return SL_PH_OBJ;
  if (!strcmp(t, "dt")) return SL_PH_DATE;
  if (!strcmp(t, "ftr")) return SL_PH_FOOTER;
  if (!strcmp(t, "sldNum")) return SL_PH_SLIDENUM;
  if (!strcmp(t, "pic")) return SL_PH_PIC;
  return SL_PH_OTHER;
}

static xmlNodePtr nv_props(xmlNodePtr el) {
  OD_XML_FOREACH(c, el) {
    const char *n = (const char *)c->name;
    if (g_str_has_prefix(n, "nv") && g_str_has_suffix(n, "Pr")) return c;
  }
  return NULL;
}

static xmlNodePtr ph_of(xmlNodePtr el) {
  return od_xml_child(od_xml_child(nv_props(el), "nvPr"), "ph");
}

static int ph_class(SlPhType t) {
  switch (t) {
    case SL_PH_TITLE: case SL_PH_CTR_TITLE: return 1;
    case SL_PH_DATE: return 3;
    case SL_PH_FOOTER: return 4;
    case SL_PH_SLIDENUM: return 5;
    default: return 2;
  }
}

static xmlNodePtr find_ph(xmlNodePtr tree, SlPhType type, int idx, gboolean by_class) {
  if (!tree) return NULL;
  xmlNodePtr by_type = NULL, by_cls = NULL;
  OD_XML_FOREACH(c, tree) {
    xmlNodePtr ph = ph_of(c);
    if (!ph) continue;
    char *t = od_xml_attr(ph, "type");
    SlPhType pt = ph_type_of(t);
    g_free(t);
    int pidx = (int)attr_num(ph, "idx", 0);
    if (!by_class && idx > 0 && pidx == idx) return c;
    if (!by_type && pt == type) by_type = c;
    if (!by_cls && ph_class(pt) == ph_class(type)) by_cls = c;
  }
  if (by_type) return by_type;
  if (by_class || type == SL_PH_OBJ || type == SL_PH_BODY || type == SL_PH_SUBTITLE) {
    return ph_class(type) == 2 || by_class ? by_cls : NULL;
  }
  return NULL;
}

static xmlNodePtr master_text_style(Master *m, SlPhType t) {
  if (!m) return NULL;
  switch (ph_class(t)) {
    case 1: return m->title_style;
    case 2: return t == SL_PH_NONE ? m->other_style : m->body_style;
    default: return m->other_style;
  }
}

static SlShape *parse_element(const Src *s, xmlNodePtr el);

static void parse_xfrm(SlShape *sh, xmlNodePtr x) {
  if (!x) return;
  xmlNodePtr off = od_xml_child(x, "off"), ext = od_xml_child(x, "ext");
  if (off) { sh->x = attr_pt(off, "x", 0); sh->y = attr_pt(off, "y", 0); }
  if (ext) { sh->w = attr_pt(ext, "cx", 0); sh->h = attr_pt(ext, "cy", 0); }
  sh->rot = attr_num(x, "rot", 0) / 60000.0;
  sh->flip_h = attr_bool(x, "flipH", FALSE);
  sh->flip_v = attr_bool(x, "flipV", FALSE);
  xmlNodePtr choff = od_xml_child(x, "chOff"), chext = od_xml_child(x, "chExt");
  if (choff) { sh->ch_x = attr_pt(choff, "x", 0); sh->ch_y = attr_pt(choff, "y", 0); }
  if (chext) { sh->ch_w = attr_pt(chext, "cx", 0); sh->ch_h = attr_pt(chext, "cy", 0); }
}

static void parse_geometry(SlShape *sh, xmlNodePtr sppr) {
  xmlNodePtr pg = od_xml_child(sppr, "prstGeom");
  if (pg) {
    g_free(sh->prst);
    sh->prst = od_xml_attr(pg, "prst");
    OD_XML_FOREACH(gd, od_xml_child(pg, "avLst")) {
      char *name = od_xml_attr(gd, "name"), *f = od_xml_attr(gd, "fmla");
      if (name && f && g_str_has_prefix(f, "val ")) {
        int i = !strcmp(name, "adj") ? 0 : g_str_has_prefix(name, "adj") && name[3] >= '1' && name[3] <= '8' && !name[4] ? name[3] - '1' : -1;
        if (i >= 0) sh->adj[i] = g_ascii_strtod(f + 4, NULL);
      }
      g_free(name); g_free(f);
    }
    return;
  }
  xmlNodePtr cg = od_xml_child(sppr, "custGeom");
  if (!cg) return;
  gboolean own = FALSE;
  OD_XML_FOREACH(gd, od_xml_child(cg, "avLst")) {
    char *name = od_xml_attr(gd, "name"), *f = od_xml_attr(gd, "fmla");
    double v = f && g_str_has_prefix(f, "val ") ? g_ascii_strtod(f + 4, NULL) : NAN;
    if (name && g_str_has_prefix(name, "odPrst_") && name[7] && !own) { own = TRUE; g_free(sh->prst); sh->prst = g_strdup(name + 7); }
    else if (name && g_str_has_prefix(name, "odAdj") && name[5] >= '1' && name[5] <= '8' && !name[6] && isfinite(v)) sh->adj[name[5] - '1'] = v;
    else if (name && g_str_has_prefix(name, "odR") && isfinite(v)) {
      int i = atoi(name + 3);
      if (i >= 0 && i < (int)G_N_ELEMENTS(sh->corner)) sh->corner[i] = (float)CLAMP(v / SL_EMU_PER_PT, 0, 10000);
    }
    g_free(name); g_free(f);
  }
  if (own) return;
  for (int i = 0; i < 8; i++) sh->adj[i] = NAN;
  memset(sh->corner, 0, sizeof sh->corner);
  sh->geom_src = sl_geom_program(cg);
}

static void parse_nv(SlShape *sh, xmlNodePtr el, xmlNodePtr *ph_out) {
  xmlNodePtr nv = nv_props(el);
  xmlNodePtr c = od_xml_child(nv, "cNvPr");
  if (c) {
    sh->id = (int)attr_num(c, "id", 0);
    sh->name = od_xml_attr(c, "name");
    sh->hidden = attr_bool(c, "hidden", FALSE);
  }
  OD_XML_FOREACH(p, nv) OD_XML_FOREACH(l, p)
    if (g_str_has_suffix((const char *)l->name, "Locks")) sh->pinned = attr_bool(l, "noMove", FALSE);
  xmlNodePtr ph = od_xml_child(od_xml_child(nv, "nvPr"), "ph");
  if (ph) {
    char *t = od_xml_attr(ph, "type");
    sh->ph = ph_type_of(t);
    g_free(t);
    sh->ph_idx = (int)attr_num(ph, "idx", 0);
  }
  if (ph_out) *ph_out = ph;
}

static void ph_chain(const Src *s, SlShape *sh, xmlNodePtr *master_ph, xmlNodePtr *layout_ph) {
  *master_ph = *layout_ph = NULL;
  if (sh->ph == SL_PH_NONE) return;
  if (s->layout && s->is_slide) {
    *layout_ph = find_ph(s->layout->sptree, sh->ph, sh->ph_idx, FALSE);
    SlPhType t = sh->ph;
    if (*layout_ph) {
      xmlNodePtr ph = ph_of(*layout_ph);
      char *ty = od_xml_attr(ph, "type");
      t = ph_type_of(ty);
      g_free(ty);
    }
    *master_ph = find_ph(s->master ? s->master->sptree : NULL, t, 0, TRUE);
  } else if (s->layout) {
    *master_ph = find_ph(s->master ? s->master->sptree : NULL, sh->ph, 0, TRUE);
  }
}

static xmlNodePtr tx_lst(xmlNodePtr el) { return od_xml_child(od_xml_child(el, "txBody"), "lstStyle"); }
static xmlNodePtr tx_body_pr(xmlNodePtr el) { return od_xml_child(od_xml_child(el, "txBody"), "bodyPr"); }

static void build_chain(const Src *s, SlShape *sh, xmlNodePtr style, xmlNodePtr mph, xmlNodePtr lph, TxChain *ch) {
  memset(ch, 0, sizeof *ch);
  if (sh->ph != SL_PH_NONE) ch->lists[ch->n++] = master_text_style(s->master, sh->ph);
  else if (s->is_slide || !s->master) ch->lists[ch->n++] = s->x->default_style;
  else ch->lists[ch->n++] = s->master->other_style;
  if (mph) ch->lists[ch->n++] = tx_lst(mph);
  if (lph) ch->lists[ch->n++] = tx_lst(lph);
  ch->fontref_after = ch->n;
  xmlNodePtr fr = od_xml_child(style, "fontRef");
  if (fr) {
    ch->has_fontref = parse_color_in(s, fr, NULL, &ch->fontref_color);
    char *idx = od_xml_attr(fr, "idx");
    if (idx && s->theme) {
      const char *f = !strcmp(idx, "major") ? s->theme->major : !strcmp(idx, "minor") ? s->theme->minor : NULL;
      if (f) {
        g_strlcpy(ch->fontref_font, f, sizeof ch->fontref_font);
        ch->has_fontref = TRUE;
        if (!parse_color_in(s, fr, NULL, &ch->fontref_color))
          ch->fontref_color = s->theme->scheme[s->map ? s->map->map[0] : 0];
      }
    }
    g_free(idx);
  }
  if (mph) ch->bodies[ch->n_bodies++] = tx_body_pr(mph);
  if (lph) ch->bodies[ch->n_bodies++] = tx_body_pr(lph);
}

static void parse_effects(const Src *s, xmlNodePtr list, const SlColor *ph, SlShape *sh) {
  if (!list) return;
  SlShadow *out = &sh->shadow;
  sh->soft = attr_pt(od_xml_child(list, "softEdge"), "rad", 0);
  xmlNodePtr gl = od_xml_child(list, "glow");
  sh->glow = attr_pt(gl, "rad", 0);
  if (gl && !parse_color_in(s, gl, ph, &sh->glow_color)) sh->glow = 0;
  *out = (SlShadow){0};
  xmlNodePtr n = od_xml_child(list, "outerShdw");
  if (!n) return;
  out->on = TRUE;
  out->color = sl_rgba(0, 0, 0, 1);
  parse_color_in(s, n, ph, &out->color);
  out->blur = attr_pt(n, "blurRad", 0);
  out->dist = attr_pt(n, "dist", 0);
  out->dir = attr_num(n, "dir", 0) / 60000;
  out->sx = attr_num(n, "sx", 100000) / 100000;
  out->sy = attr_num(n, "sy", 100000) / 100000;
  out->turns = attr_bool(n, "rotWithShape", TRUE);
}

static void shape_effects(const Src *s, SlShape *sh, xmlNodePtr style, xmlNodePtr sppr) {
  xmlNodePtr ref = od_xml_child(style, "effectRef");
  int idx = ref ? (int)attr_num(ref, "idx", 0) : 0;
  if (idx > 0 && s->theme && s->theme->effects) {
    SlColor ph;
    gboolean has = parse_color_in(s, ref, NULL, &ph);
    parse_effects(s, od_xml_child(style_list_item(s->theme->effects, idx), "effectLst"), has ? &ph : NULL, sh);
  }
  parse_effects(s, od_xml_child(sppr, "effectLst"), NULL, sh);
}

static SlShape *parse_sp(const Src *s, xmlNodePtr el, gboolean connector) {
  SlShape *sh = sl_shape_new(SL_SHAPE_SP);
  xmlNodePtr ph;
  parse_nv(sh, el, &ph);
  xmlNodePtr mph, lph;
  ph_chain(s, sh, &mph, &lph);
  xmlNodePtr chain[3] = {mph, lph, el};
  xmlNodePtr style = od_xml_child(el, "style");
  gboolean have_xfrm = FALSE, have_fill = FALSE, have_geom = FALSE;
  for (int i = 2; i >= 0; i--) {
    xmlNodePtr sppr = od_xml_child(chain[i], "spPr");
    if (!sppr) continue;
    xmlNodePtr x = od_xml_child(sppr, "xfrm");
    if (!have_xfrm && x) { parse_xfrm(sh, x); have_xfrm = TRUE; }
    if (!have_geom && (od_xml_child(sppr, "prstGeom") || od_xml_child(sppr, "custGeom"))) {
      parse_geometry(sh, sppr);
      have_geom = TRUE;
    }
  }
  if (parse_fill_in(s, od_xml_child(el, "spPr"), NULL, &sh->fill)) have_fill = TRUE;
  else if (style && style_fill(s, style, &sh->fill)) have_fill = TRUE;
  for (int i = 1; i >= 0 && !have_fill; i--) {
    if (!chain[i]) continue;
    if (parse_fill_in(s, od_xml_child(chain[i], "spPr"), NULL, &sh->fill)) have_fill = TRUE;
    else if (style_fill(s, od_xml_child(chain[i], "style"), &sh->fill)) have_fill = TRUE;
  }
  if ((sh->bg_fill = attr_bool(el, "useBgFill", FALSE))) sl_fill_clear(&sh->fill);
  if (style) style_line(s, style, &sh->line);
  for (int i = 0; i < 3; i++) {
    xmlNodePtr sppr = od_xml_child(chain[i], "spPr");
    if (i < 2 && chain[i] && od_xml_child(chain[i], "style")) style_line(s, od_xml_child(chain[i], "style"), &sh->line);
    if (sppr) parse_line(s, od_xml_child(sppr, "ln"), NULL, &sh->line);
  }
  if (sh->line.fill.type != SL_FILL_NONE && sh->line.width <= 0) sh->line.width = 0.75f;
  if (connector || (sh->prst && (!strcmp(sh->prst, "line") || g_str_has_suffix(sh->prst, "Connector1") ||
                                 g_str_has_prefix(sh->prst, "bentConnector") || g_str_has_prefix(sh->prst, "curvedConnector") ||
                                 !strcmp(sh->prst, "straightConnector1"))))
    sh->is_line = TRUE;
  if (!have_geom && !sh->prst) sh->prst = g_strdup("rect");
  for (int i = 0; i < 3; i++) if (chain[i]) shape_effects(s, sh, od_xml_child(chain[i], "style"), od_xml_child(chain[i], "spPr"));
  xmlNodePtr tx = od_xml_child(el, "txBody");
  if (tx || sh->ph != SL_PH_NONE) {
    TxChain ch;
    build_chain(s, sh, style, mph, lph, &ch);
    if (tx) sh->text = parse_txbody(s, tx, &ch, s->is_slide);
    xmlNodePtr tb = od_xml_child(el, "txXfrm");
    if (tb && sh->w > 0 && sh->h > 0) {
      xmlNodePtr off = od_xml_child(tb, "off"), ext = od_xml_child(tb, "ext");
      sh->has_tx_box = TRUE;
      double tw = attr_pt(ext, "cx", 0), th = attr_pt(ext, "cy", 0), dx = attr_pt(off, "x", 0) + tw / 2 - sh->x - sh->w / 2, dy = attr_pt(off, "y", 0) + th / 2 - sh->y - sh->h / 2,
             a = -sh->rot * G_PI / 180, ox = dx * cos(a) - dy * sin(a), oy = dx * sin(a) + dy * cos(a);
      sh->tx_box[0] = (sh->w / 2 + ox - tw / 2) / sh->w;
      sh->tx_box[1] = (sh->h / 2 + oy - th / 2) / sh->h;
      sh->tx_box[2] = tw / sh->w;
      sh->tx_box[3] = th / sh->h;
      if (sh->text) sh->text->rot += attr_num(tb, "rot", 0) / 60000;
    }
    if (!tx) {
      sh->text = sl_text_new();
      for (int i = 0; i < ch.n_bodies; i++) parse_body_pr(s, sh->text, ch.bodies[i]);
      Ps ps;
      ps_resolve(s, &ch, 0, &ps);
      SlPara *p = sl_text_add_para(sh->text);
      p->end_size = ps.r.size;
      run_from(sl_para_add_run(p, ""), &ps.r);
      finish_para(p, &ps);
    }
  }
  return sh;
}

static SlShape *parse_pic(const Src *s, xmlNodePtr el) {
  SlShape *sh = sl_shape_new(SL_SHAPE_PIC);
  parse_nv(sh, el, NULL);
  xmlNodePtr mph, lph;
  ph_chain(s, sh, &mph, &lph);
  xmlNodePtr chain[3] = {mph, lph, el};
  for (int i = 2; i >= 0; i--) {
    xmlNodePtr x = od_xml_child(od_xml_child(chain[i], "spPr"), "xfrm");
    if (x) { parse_xfrm(sh, x); break; }
  }
  xmlNodePtr sppr = od_xml_child(el, "spPr");
  parse_geometry(sh, sppr);
  parse_fill_in(s, sppr, NULL, &sh->fill);
  xmlNodePtr style = od_xml_child(el, "style");
  if (style) style_line(s, style, &sh->line);
  parse_line(s, od_xml_child(sppr, "ln"), NULL, &sh->line);
  if (sh->line.fill.type != SL_FILL_NONE && sh->line.width <= 0) sh->line.width = 0.75f;
  shape_effects(s, sh, style, sppr);
  xmlNodePtr bf = od_xml_child(el, "blipFill");
  xmlNodePtr blip = od_xml_child(bf, "blip");
  sh->image = blip_part(s, blip, &sh->image_svg);
  xmlNodePtr was = blip ? od_xml_find(blip, "orig") : NULL;
  if (was && was->ns && !g_strcmp0((const char *)was->ns->href, "urn:docs:picture-before-cutout")) {
    char *oid = od_xml_attr(was, "embed");
    const char *ot = rel_target(s->rels, oid);
    if (ot) { sh->image_orig = g_strdup(ot); add_media(s->x, ot); }
    g_free(oid);
  }
  sh->image_fx = blip_fx(s, blip, NULL);
  xmlNodePtr am = od_xml_child(blip, "alphaModFix");
  if (am) sh->image_alpha = attr_num(am, "amt", 100000) / 100000.f;
  xmlNodePtr sr = od_xml_child(bf, "srcRect");
  if (sr) {
    sh->crop_l = attr_num(sr, "l", 0) / 100000.f;
    sh->crop_t = attr_num(sr, "t", 0) / 100000.f;
    sh->crop_r = attr_num(sr, "r", 0) / 100000.f;
    sh->crop_b = attr_num(sr, "b", 0) / 100000.f;
  }
  return sh;
}

static SlShape *parse_group(const Src *s, xmlNodePtr el) {
  SlShape *g = sl_shape_new(SL_SHAPE_GROUP);
  parse_nv(g, el, NULL);
  xmlNodePtr gp = od_xml_child(el, "grpSpPr");
  parse_xfrm(g, od_xml_child(gp, "xfrm"));
  if (g->ch_w <= 0) g->ch_w = g->w;
  if (g->ch_h <= 0) g->ch_h = g->h;
  SlFill gf = {0};
  parse_fill_in(s, gp, NULL, &gf);
  Src sub = *s;
  sub.grp_fill = &gf;
  int ordinal = 0;
  OD_XML_FOREACH(c, el) {
    SlShape *ch = parse_element(&sub, c);
    if (ch) { ch->ordinal = ordinal; sl_shape_add_child(g, ch); }
    ordinal++;
  }
  sl_fill_clear(&gf);
  return g;
}

static SlColor tinted(SlColor c, float tint) {
  c.r = unlin(lin(c.r) * tint + 1 - tint);
  c.g = unlin(lin(c.g) * tint + 1 - tint);
  c.b = unlin(lin(c.b) * tint + 1 - tint);
  return c;
}

static void part_fill(SlTblPart *p, SlColor c) {
  p->has_fill = TRUE;
  sl_fill_solid(&p->fill, c);
}

static void part_text(SlTblPart *p, SlColor c) { p->has_color = p->bold = TRUE; p->color = c; }

static void part_lines(SlTblPart *p, int sides, SlColor c, float w) {
  for (int k = 0; k < 6; k++) if (sides >> k & 1) {
    p->has_border[k] = TRUE;
    p->border[k].width = w;
    sl_fill_solid(&p->border[k].fill, c);
  }
}

static void table_builtin_style(const Src *s, const char *id, SlTblStyle *st) {
  const char *kind = "M2";
  int accent = 1;
  for (guint i = 0; i < G_N_ELEMENTS(builtin_tables); i++)
    if (!g_ascii_strcasecmp(id, builtin_tables[i].id)) { kind = builtin_tables[i].kind; accent = builtin_tables[i].accent; }
  int d = scheme_index(s, "dk1"), l = scheme_index(s, "lt1");
  SlColor dk = s->theme && d >= 0 ? s->theme->scheme[d] : sl_rgb(0), lt = s->theme && l >= 0 ? s->theme->scheme[l] : sl_rgb(0xffffff);
  SlColor c = !accent ? dk : s->theme ? s->theme->scheme[3 + accent] : sl_rgb(0x4472c4), pale = c;
  pale.a = 0.2f;
  enum { LEFT = 1, TOP = 2, RIGHT = 4, BOTTOM = 8, INV = 16, INH = 32, BOX = 15, ALL = 63 };
  SlTblPart *p = st->part, *whole = &p[SL_TBL_WHOLE], *fr = &p[SL_TBL_FIRST_ROW], *lr = &p[SL_TBL_LAST_ROW], *fc = &p[SL_TBL_FIRST_COL], *lc = &p[SL_TBL_LAST_COL];
  SlTblPart *bands[2] = {&p[SL_TBL_BAND1H], &p[SL_TBL_BAND1V]}, *heads[4] = {fr, lr, fc, lc};
  int v = kind[1] - '0';
  switch (kind[0]) {
    case 'G': part_lines(whole, ALL, dk, 1); return;
    case 'T':
      for (int k = 0; k < 4; k++) heads[k]->bold = TRUE;
      if (v == 1) {
        part_lines(whole, ALL, c, 1);
        SlColor b = c;
        b.a = 0.4f;
        for (int k = 0; k < 2; k++) part_fill(bands[k], b);
        part_fill(fr, c);
        part_text(fr, lt);
      } else {
        SlColor b = lt;
        b.a = 0.2f;
        part_fill(whole, c);
        part_text(whole, lt);
        whole->bold = FALSE;
        part_lines(whole, BOX, tinted(c, 0.5f), 1);
        for (int k = 0; k < 2; k++) part_fill(bands[k], b);
        part_lines(fr, BOTTOM, lt, 1);
        part_lines(lr, TOP, lt, 1);
        part_lines(fc, RIGHT, lt, 1);
        part_lines(lc, LEFT, lt, 1);
      }
      return;
    case 'L':
      for (int k = 0; k < 4; k++) heads[k]->bold = TRUE;
      part_lines(whole, v == 1 ? TOP | BOTTOM : v == 2 ? BOX : ALL, c, 1);
      if (v == 2) {
        part_lines(bands[0], TOP | BOTTOM, c, 1);
        part_lines(bands[1], LEFT | RIGHT, c, 1);
        part_fill(fr, c);
        part_text(fr, lt);
      } else {
        for (int k = 0; k < 2; k++) part_fill(bands[k], pale);
        part_lines(fr, BOTTOM, c, v == 3 ? 2 : 1);
        if (v == 3) part_text(fr, c);
      }
      part_lines(lr, TOP, c, v == 3 ? 2 : 1);
      return;
    case 'M':
      if (v == 1 || v == 3) {
        for (int k = 0; k < 4; k++) heads[k]->bold = TRUE;
        part_fill(whole, lt);
        if (v == 1) part_lines(whole, BOX | INH, c, 1);
        else part_lines(whole, TOP | BOTTOM, dk, 2);
        for (int k = 0; k < 2; k++) part_fill(bands[k], tinted(v == 1 ? c : dk, 0.2f));
        part_fill(fr, c);
        part_text(fr, lt);
        if (v == 3) {
          part_fill(fc, c); part_text(fc, lt);
          part_fill(lc, c); part_text(lc, lt);
          part_lines(fr, BOTTOM, dk, 2);
        }
        part_lines(lr, TOP, v == 1 ? c : dk, 2);
        return;
      }
      part_fill(whole, tinted(c, 0.2f));
      part_lines(whole, ALL, v == 4 ? c : lt, 1);
      for (int k = 0; k < 2; k++) part_fill(bands[k], tinted(c, 0.4f));
      for (int k = 0; k < 4; k++) {
        if (v == 4) { heads[k]->bold = TRUE; continue; }
        part_fill(heads[k], c);
        part_text(heads[k], lt);
      }
      if (v == 4) { part_text(fr, c); part_lines(lr, TOP, c, 2); }
      else { part_lines(fr, BOTTOM, lt, 3); part_lines(lr, TOP, lt, 3); }
      return;
    case 'D': {
      SlColor dark = c;
      dark.r = unlin(lin(c.r) * 0.6f); dark.g = unlin(lin(c.g) * 0.6f); dark.b = unlin(lin(c.b) * 0.6f);
      for (int k = 0; k < 4; k++) heads[k]->bold = TRUE;
      if (v == 1) {
        part_fill(whole, accent ? c : tinted(dk, 0.2f));
        if (accent) { part_text(whole, lt); whole->bold = FALSE; }
        for (int k = 0; k < 2; k++) part_fill(bands[k], accent ? dark : tinted(dk, 0.4f));
        for (int k = 1; k < 4; k++) part_fill(heads[k], accent ? dark : tinted(dk, 0.6f));
        part_fill(fr, dk);
        part_text(fr, lt);
        part_lines(fr, BOTTOM, lt, 2);
        part_lines(lr, TOP, lt, 2);
        part_lines(fc, RIGHT, lt, 2);
        part_lines(lc, LEFT, lt, 2);
      } else {
        part_fill(whole, tinted(c, 0.2f));
        for (int k = 0; k < 2; k++) part_fill(bands[k], tinted(c, 0.4f));
        part_fill(fr, accent && accent < 6 && s->theme ? s->theme->scheme[4 + accent] : dk);
        part_text(fr, lt);
        part_lines(lr, TOP, dk, 2);
      }
      return;
    }
  }
}

static void tbl_part_parse(const Src *s, xmlNodePtr n, SlTblPart *p) {
  if (!n) return;
  xmlNodePtr tx = od_xml_child(n, "tcTxStyle");
  if (tx) {
    p->bold = attr_is(tx, "b", "on");
    if (parse_color_in(s, tx, NULL, &p->color)) p->has_color = TRUE;
    else {
      xmlNodePtr fr = od_xml_child(tx, "fontRef");
      if (fr && parse_color_in(s, fr, NULL, &p->color)) p->has_color = TRUE;
    }
  }
  xmlNodePtr ts = od_xml_child(n, "tcStyle");
  xmlNodePtr fill = od_xml_child(ts, "fill");
  if (fill && parse_fill_in(s, fill, NULL, &p->fill)) p->has_fill = TRUE;
  xmlNodePtr fref = od_xml_child(ts, "fillRef");
  if (!p->has_fill && fref) {
    SlColor c;
    if (parse_color_in(s, fref, NULL, &c)) { sl_fill_solid(&p->fill, c); p->has_fill = TRUE; }
  }
  static const char *sides[6] = {"left", "top", "right", "bottom", "insideV", "insideH"};
  xmlNodePtr bdr = od_xml_child(ts, "tcBdr");
  for (int i = 0; i < 6; i++) {
    xmlNodePtr ln = od_xml_child(od_xml_child(bdr, sides[i]), "ln");
    if (!ln) continue;
    p->border[i].width = 1;
    parse_line(s, ln, NULL, &p->border[i]);
    p->has_border[i] = TRUE;
  }
}

static SlShape *parse_table(const Src *s, xmlNodePtr frame, xmlNodePtr tbl) {
  SlShape *sh = sl_shape_new(SL_SHAPE_TABLE);
  xmlNodePtr grid = od_xml_child(tbl, "tblGrid");
  int cols = 0, rows = 0;
  OD_XML_FOREACH(c, grid) if (od_xml_is(c, "gridCol")) cols++;
  OD_XML_FOREACH(c, tbl) if (od_xml_is(c, "tr")) rows++;
  if (!cols || !rows) return sh;
  SlTable *t = sh->table = sl_table_new(rows, cols);
  int i = 0;
  OD_XML_FOREACH(c, grid) if (od_xml_is(c, "gridCol")) t->col_w[i++] = attr_pt(c, "w", 0);
  xmlNodePtr tp = od_xml_child(tbl, "tblPr");
  SlTblStyle *st = t->style = g_new0(SlTblStyle, 1);
  st->ref = 1;
  st->first_row = attr_bool(tp, "firstRow", FALSE);
  st->band_row = attr_bool(tp, "bandRow", FALSE);
  st->last_row = attr_bool(tp, "lastRow", FALSE);
  st->first_col = attr_bool(tp, "firstCol", FALSE);
  st->last_col = attr_bool(tp, "lastCol", FALSE);
  st->band_col = attr_bool(tp, "bandCol", FALSE);
  int tx1 = scheme_index(s, "tx1");
  st->text_color = s->theme && tx1 >= 0 ? s->theme->scheme[tx1] : sl_rgb(0);
  char *sid = od_xml_text(od_xml_child(tp, "tableStyleId"));
  xmlNodePtr def = NULL;
  if (s->x->tbl_doc) {
    xmlNodePtr root = xmlDocGetRootElement(s->x->tbl_doc);
    if (!sid || !*sid) { g_free(sid); sid = od_xml_attr(root, "def"); }
    OD_XML_FOREACH(st, root) {
      char *id = od_xml_attr(st, "styleId");
      if (id && sid && !strcmp(id, sid)) def = st;
      g_free(id);
    }
  }
  if (def) {
    static const char *parts[SL_TBL_PARTS] = {"wholeTbl", "band1H", "band2H", "band1V", "band2V", "lastCol", "firstCol", "lastRow", "firstRow"};
    for (int k = 0; k < SL_TBL_PARTS; k++) tbl_part_parse(s, od_xml_child(def, parts[k]), &st->part[k]);
    xmlNodePtr bg = od_xml_child(def, "tblBg"), ref = od_xml_child(bg, "fillRef");
    SlTblPart *whole = &st->part[SL_TBL_WHOLE];
    if (bg && !whole->has_fill) {
      if (ref) whole->has_fill = style_fill(s, bg, &whole->fill);
      else whole->has_fill = parse_fill_in(s, od_xml_child(bg, "fill"), NULL, &whole->fill);
    }
  } else if (sid && *sid) table_builtin_style(s, sid, st);
  g_free(sid);
  int r = 0;
  OD_XML_FOREACH(tr, tbl) {
    if (!od_xml_is(tr, "tr")) continue;
    t->row_h[r] = attr_pt(tr, "h", 0);
    int c = 0;
    OD_XML_FOREACH(tc, tr) {
      if (!od_xml_is(tc, "tc") || c >= cols) continue;
      SlCell *cell = &t->cells[r * cols + c];
      cell->grid_span = MAX(1, (int)attr_num(tc, "gridSpan", 1));
      cell->row_span = MAX(1, (int)attr_num(tc, "rowSpan", 1));
      cell->merged = attr_bool(tc, "hMerge", FALSE) || attr_bool(tc, "vMerge", FALSE);
      TxChain ch = {0};
      ch.lists[ch.n++] = s->x->default_style;
      xmlNodePtr tcpr = od_xml_child(tc, "tcPr");
      xmlNodePtr tx = od_xml_child(tc, "txBody");
      cell->text = tx ? parse_txbody(s, tx, &ch, TRUE) : sl_text_new();
      if (!cell->text->n_paras) sl_text_add_para(cell->text);
      for (int pi = 0; pi < cell->text->n_paras; pi++) {
        SlPara *pa = &cell->text->paras[pi];
        if (pa->n_runs) continue;
        Ps ps;
        ps_resolve(s, &ch, 0, &ps);
        SlRun *run = sl_para_add_run(pa, "");
        run_from(run, &ps.r);
        if (pa->end_size > 0) run->size = pa->end_size;
        if (pa->endrpr_xml) run->rpr_xml = g_strdup(pa->endrpr_xml);
      }
      if (cell->text) {
        cell->text->ins_l = attr_pt(tcpr, "marL", 7.2);
        cell->text->ins_r = attr_pt(tcpr, "marR", 7.2);
        cell->text->ins_t = attr_pt(tcpr, "marT", 3.6);
        cell->text->ins_b = attr_pt(tcpr, "marB", 3.6);
        char *a = od_xml_attr(tcpr, "anchor");
        cell->text->anchor = !a ? SL_ANCHOR_TOP : !strcmp(a, "ctr") ? SL_ANCHOR_MIDDLE : !strcmp(a, "b") ? SL_ANCHOR_BOTTOM : SL_ANCHOR_TOP;
        g_free(a);
        if (attr_is(tcpr, "vert", "vert") || attr_is(tcpr, "vert", "eaVert")) cell->text->vert = 1;
        else if (attr_is(tcpr, "vert", "vert270")) cell->text->vert = 2;
        else if (attr_is(tcpr, "vert", "wordArtVert")) cell->text->vert = 3;
      }
      if (tcpr) {
        SlFill f = {0};
        if (parse_fill_in(s, tcpr, NULL, &f)) {
          sl_fill_clear(&cell->fill);
          cell->fill = f;
          cell->own_fill = TRUE;
        }
        static const char *ln_names[4] = {"lnL", "lnT", "lnR", "lnB"};
        for (int b = 0; b < 4; b++) {
          xmlNodePtr ln = od_xml_child(tcpr, ln_names[b]);
          if (ln) {
            cell->own_border |= 1u << b;
            if (cell->border[b].width <= 0) cell->border[b].width = 1;
            parse_line(s, ln, NULL, &cell->border[b]);
          }
        }
      }
      c++;
    }
    r++;
  }
  sl_table_restyle(t);
  (void)frame;
  return sh;
}

typedef struct { xmlNodePtr pt; int parent, order, depth, slot; } DgmNode;

static int dgm_cmp(gconstpointer a, gconstpointer b, gpointer nodes) {
  const DgmNode *x = (DgmNode *)nodes + *(const int *)a, *y = (DgmNode *)nodes + *(const int *)b;
  return x->order != y->order ? x->order - y->order : *(const int *)a - *(const int *)b;
}

static void dgm_paras(const Src *s, SlShape *sh, DgmNode *nodes, int n, int at, int level) {
  xmlNodePtr t = od_xml_child(nodes[at].pt, "t");
  if (t) {
    TxChain ch = {0};
    ch.lists[ch.n++] = s->x->default_style;
    SlText *part = parse_txbody(s, t, &ch, FALSE);
    for (int i = 0; i < part->n_paras; i++) {
      SlPara *p = sl_text_add_para(sh->text);
      sl_para_copy(p, &part->paras[i]);
      p->align = SL_ALIGN_CENTER;
      for (int k = 0; k < p->n_runs; k++) {
        p->runs[k].color = s->theme ? s->theme->scheme[s->map ? s->map->map[1] : 1] : sl_rgb(0xffffff);
        p->runs[k].size = level ? 14 : 20;
      }
    }
    sl_text_free(part);
  }
  if (level > 20) return;
  for (int i = 0; i < n; i++) if (nodes[i].parent == at) dgm_paras(s, sh, nodes, n, i, level + 1);
}

static void diagram_boxes(const Src *s, SlShape *frame, xmlNodePtr root) {
  xmlNodePtr pts = od_xml_child(root, "ptLst"), cxn = od_xml_child(root, "cxnLst");
  int n = 0, i = 0, doc = -1;
  OD_XML_FOREACH(p, pts) n++;
  if (!n || n > 2000 || frame->w < 1 || frame->h < 1) return;
  DgmNode *nodes = g_new0(DgmNode, n);
  GHashTable *ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  OD_XML_FOREACH(p, pts) {
    char *id = od_xml_attr(p, "modelId"), *type = od_xml_attr(p, "type");
    nodes[i] = (DgmNode){.pt = p, .parent = -1};
    if (type && !strcmp(type, "doc")) doc = i;
    if (id) g_hash_table_insert(ids, g_strdup(id), GINT_TO_POINTER(i + 1));
    g_free(id);
    g_free(type);
    i++;
  }
  OD_XML_FOREACH(c, cxn) {
    char *type = od_xml_attr(c, "type"), *a = od_xml_attr(c, "srcId"), *b = od_xml_attr(c, "destId");
    if (a && b && (!type || !strcmp(type, "parOf"))) {
      int x = GPOINTER_TO_INT(g_hash_table_lookup(ids, a)) - 1, y = GPOINTER_TO_INT(g_hash_table_lookup(ids, b)) - 1;
      if (x >= 0 && y >= 0 && x != y) { nodes[y].parent = x; nodes[y].order = (int)attr_num(c, "srcOrd", 0); }
    }
    g_free(type); g_free(a); g_free(b);
  }
  g_hash_table_unref(ids);
  int *top = g_new(int, n), m = 0;
  for (i = 0; i < n; i++) if (doc >= 0 && nodes[i].parent == doc) top[m++] = i;
  g_sort_array(top, m, sizeof *top, dgm_cmp, nodes);
  if (m) {
    int cols = CLAMP((int)ceil(sqrt(m * frame->w / frame->h / 1.6)), 1, m), rows = (m + cols - 1) / cols;
    double gap = MIN(frame->w, frame->h) * 0.04, w = (frame->w - gap * (cols - 1)) / cols, h = (frame->h - gap * (rows - 1)) / rows;
    for (i = 0; i < m; i++) {
      SlShape *b = sl_shape_new(SL_SHAPE_SP);
      b->prst = g_strdup("roundRect");
      b->x = i % cols * (w + gap);
      b->y = i / cols * (h + gap);
      b->w = w;
      b->h = h;
      sl_fill_solid(&b->fill, s->theme ? s->theme->scheme[4] : sl_rgb(0x4472c4));
      b->text = sl_text_new();
      b->text->anchor = SL_ANCHOR_MIDDLE;
      b->text->autofit = SL_AUTOFIT_SHRINK;
      dgm_paras(s, b, nodes, n, top[i], 0);
      sl_shape_add_child(frame, b);
    }
  }
  g_free(top);
  g_free(nodes);
}

static GHashTable *rel_names(Pptx *x, const char *part) {
  GHashTable *rels = load_rels(x, part), *out = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, rels);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    Rel *r = v;
    g_hash_table_insert(out, g_strdup(k), g_strdup_printf("%s|%s%s", r->type, r->external ? "ext:" : "", r->target));
  }
  g_hash_table_unref(rels);
  return out;
}

static void name_links(xmlNodePtr n, GHashTable *rels) {
  for (xmlAttrPtr a = n->properties; a; a = a->next) {
    if (!a->ns || strcmp((const char *)a->name, "id")) continue;
    xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
    Rel *r = v && rels ? g_hash_table_lookup(rels, v) : NULL;
    if (r) {
      char *t = g_strdup_printf("%s|%s%s", r->type, r->external ? "ext:" : "", r->target);
      xmlSetNsProp(n, a->ns, a->name, BAD_CAST t);
      g_free(t);
    }
    xmlFree(v);
  }
  OD_XML_FOREACH(c, n) name_links(c, rels);
}

static SlText *dgm_text(const char *t, gpointer data) {
  const Src *s = data;
  char *x = g_strconcat("<x xmlns:a=\"" SM_NS_A "\" xmlns:r=\"" SM_NS_R "\" xmlns:dgm=\"" SM_NS_DGM "\">", t ? t : "", "</x>", NULL);
  xmlDocPtr d = xmlReadMemory(x, strlen(x), NULL, NULL, XML_PARSE_NONET | XML_PARSE_RECOVER | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  g_free(x);
  TxChain ch = {0};
  ch.lists[ch.n++] = s->x->default_style;
  xmlNodePtr n = d ? od_xml_child(xmlDocGetRootElement(d), "t") : NULL;
  SlText *r = n ? parse_txbody(s, n, &ch, TRUE) : sl_text_new();
  if (d) xmlFreeDoc(d);
  return r;
}

static gboolean dgm_color(xmlNodePtr parent, SlColor *out, gpointer data) { return parse_color_in(data, parent, NULL, out); }

static xmlDocPtr dgm_draw(const Src *s, const SlShape *frame, GBytes *const b[SM_PARTS], GHashTable *rels) {
  if (!b[SM_DATA] || !b[SM_LAYOUT]) return NULL;
  SmModel *m = sm_model_parse(b[SM_DATA], rels);
  SmDef *def = m ? sm_def_parse(b[SM_LAYOUT]) : NULL;
  SmLayout *l = def ? sm_layout(m, def, frame->w, frame->h, s->x->pres, dgm_text, (gpointer)s) : NULL;
  xmlDocPtr d = NULL;
  if (l && l->complete && l->n) {
    SmLook look = {b[SM_COLORS], b[SM_STYLE], dgm_color, (gpointer)s};
    char *x = sm_drawing_xml(m, l, &look);
    GBytes *xb = g_bytes_new_take(x, strlen(x));
    d = od_xml_parse(xb);
    g_bytes_unref(xb);
  }
  sm_layout_free(l);
  sm_def_unref(def);
  sm_model_unref(m);
  return d;
}

static SlShape *parse_diagram(const Src *s, SlShape *frame, xmlNodePtr gd, xmlNodePtr el) {
  xmlNodePtr ids = od_xml_child(gd, "relIds");
  char *dm = od_xml_attr(ids, "dm");
  const char *dm_part = rel_target(s->rels, dm);
  g_free(dm);
  if (!dm_part) return NULL;
  GPtrArray *kids = g_ptr_array_new_with_free_func(g_free);
  xmlDocPtr data = load_xml(s->x, dm_part);
  if (!data) { g_ptr_array_unref(kids); return NULL; }
  xmlNodePtr root = xmlDocGetRootElement(data), ext = od_xml_find(root, "dataModelExt");
  char *rid = od_xml_attr(ext, "relId");
  const char *drawing = rel_target(s->rels, rid);
  g_autofree char *named = NULL;
  if (!drawing && rid && strchr(rid, '|')) {
    drawing = named = g_strdup(strchr(rid, '|') + 1);
    named[strcspn(named, "|")] = 0;
  }
  g_free(rid);
  frame->kind = SL_SHAPE_GROUP;
  frame->ch_x = 0;
  frame->ch_y = 0;
  frame->ch_w = frame->w;
  frame->ch_h = frame->h;
  SlFill bg = {0};
  if (parse_fill_in(s, od_xml_child(root, "bg"), NULL, &bg) && bg.type != SL_FILL_NONE) {
    SlShape *b = sl_shape_new(SL_SHAPE_SP);
    b->prst = g_strdup("rect");
    b->w = frame->w;
    b->h = frame->h;
    b->fill = bg;
    sl_shape_add_child(frame, b);
    g_ptr_array_add(kids, NULL);
  } else sl_fill_clear(&bg);
  GBytes *bytes[SM_PARTS] = {part_get(s->x, dm_part)};
  char *parts[SM_PARTS] = {g_strdup(dm_part)};
  static const char *const at[] = {NULL, "lo", "qs", "cs"};
  for (int i = SM_LAYOUT; i <= SM_COLORS; i++) {
    char *id = od_xml_attr(ids, at[i]);
    parts[i] = g_strdup(rel_target(s->rels, id));
    if (parts[i]) bytes[i] = part_get(s->x, parts[i]);
    g_free(id);
  }
  parts[SM_DRAWING] = g_strdup(drawing);
  if (drawing) bytes[SM_DRAWING] = part_get(s->x, drawing);
  xmlNodePtr nv = xmlCopyNode(od_xml_child(el, "nvGraphicFramePr"), 1);
  if (nv) name_links(nv, s->rels);
  GHashTable *names = rel_names(s->x, dm_part);
  xmlDocPtr d = bytes[SM_DRAWING] ? od_xml_parse(bytes[SM_DRAWING]) : NULL;
  if (!d && frame->w >= 1 && frame->h >= 1) d = dgm_draw(s, frame, bytes, names);
  if (!d) diagram_boxes(s, frame, root);
  frame->smart = sl_smart_new(bytes, parts, nv ? sl_xml_node_string(nv) : g_strdup("<p:nvGraphicFramePr><p:cNvPr id=\"2\" name=\"\"/><p:cNvGraphicFramePr/><p:nvPr/></p:nvGraphicFramePr>"), names, kids);
  if (nv) xmlFreeNode(nv);
  xmlFreeDoc(data);
  if (!d) return frame;
  GHashTable *rels = load_rels(s->x, drawing ? drawing : "");
  Src sub = *s;
  sub.rels = rels;
  sub.part = drawing;
  sub.is_slide = FALSE;
  xmlNodePtr tree = od_xml_find(xmlDocGetRootElement(d), "spTree");
  OD_XML_FOREACH(c, tree) {
    SlShape *ch = parse_element(&sub, c);
    if (!ch) continue;
    sl_shape_add_child(frame, ch);
    g_ptr_array_add(kids, od_xml_attr(c, "modelId"));
  }
  g_hash_table_unref(rels);
  xmlFreeDoc(d);
  return frame;
}

static Theme *load_theme(Pptx *x, const char *part);
static void clrmap_parse(ClrMap *m, xmlNodePtr n);

static GdkRGBA rgba_of(SlColor c) { return (GdkRGBA){c.r, c.g, c.b, c.a}; }

static SlChart *load_chart(const Src *s, xmlNodePtr gd) {
  char *rid = od_xml_attr(od_xml_child(gd, "chart"), "id");
  const char *part = rel_target(s->rels, rid);
  g_free(rid);
  GBytes *b = part ? part_get(s->x, part) : NULL;
  if (!b) return NULL;
  const Theme *t = s->theme;
  ClrMap map;
  if (s->map) map = *s->map;
  else for (int i = 0; i < N_SCHEME; i++) map.map[i] = i;
  GHashTable *rels = load_rels(s->x, part);
  const char *ovr = rel_by_type(rels, "/themeOverride");
  if (ovr) t = load_theme(s->x, ovr);
  xmlDocPtr d = od_xml_parse(b);
  if (d) {
    xmlNodePtr m = od_xml_child(xmlDocGetRootElement(d), "clrMapOvr");
    if (m) clrmap_parse(&map, m);
    xmlFreeDoc(d);
  }
  OdChart *c = NULL;
  if (t) {
    const Theme *fonts = t->minor || !s->theme ? t : s->theme;
    OdChartTheme ct = {.dk1 = rgba_of(t->scheme[map.map[0]]), .lt1 = rgba_of(t->scheme[map.map[1]]),
                       .dk2 = rgba_of(t->scheme[map.map[2]]), .lt2 = rgba_of(t->scheme[map.map[3]]),
                       .major_font = fonts->major, .minor_font = fonts->minor};
    for (int i = 0; i < 6; i++) ct.accent[i] = rgba_of(t->scheme[map.map[4 + i]]);
    c = od_chart_parse(b, &ct, NULL);
  } else c = od_chart_parse(b, NULL, NULL);
  g_hash_table_unref(rels);
  g_bytes_unref(b);
  return c ? sl_chart_new(c) : NULL;
}

static xmlNodePtr vml_shape(xmlNodePtr n, const char *id, int depth) {
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, "shape") && attr_is(c, "id", id)) return c;
    xmlNodePtr r = depth < 8 ? vml_shape(c, id, depth + 1) : NULL;
    if (r) return r;
  }
  return NULL;
}

static char *vml_preview(const Src *s, const char *spid) {
  const char *part = spid ? rel_by_type(s->rels, "/vmlDrawing") : NULL;
  xmlDocPtr d = part ? load_xml(s->x, part) : NULL;
  if (!d) return NULL;
  char *rid = od_xml_attr(od_xml_child(vml_shape(xmlDocGetRootElement(d), spid, 0), "imagedata"), "relid");
  GHashTable *rels = load_rels(s->x, part);
  char *img = g_strdup(rel_target(rels, rid));
  if (img) add_media(s->x, img);
  g_hash_table_unref(rels);
  g_free(rid);
  xmlFreeDoc(d);
  return img;
}

static SlShape *parse_frame(const Src *s, xmlNodePtr el) {
  xmlNodePtr gd = od_xml_child(od_xml_child(el, "graphic"), "graphicData");
  xmlNodePtr tbl = od_xml_child(gd, "tbl");
  SlShape *sh;
  if (tbl) sh = parse_table(s, el, tbl);
  else {
    char *uri = od_xml_attr(gd, "uri");
    sh = sl_shape_new(uri && strstr(uri, "chart") ? SL_SHAPE_CHART : SL_SHAPE_OTHER);
    gboolean diagram = uri && strstr(uri, "diagram");
    g_free(uri);
    parse_nv(sh, el, NULL);
    parse_xfrm(sh, od_xml_child(el, "xfrm"));
    if (sh->kind == SL_SHAPE_CHART) sh->chart = load_chart(s, gd);
    if (diagram) parse_diagram(s, sh, gd, el);
    xmlNodePtr ole = od_xml_find(gd, "oleObj");
    xmlNodePtr pic = ole ? od_xml_find(gd, "pic") : NULL;
    if (pic) {
      xmlNodePtr blip = od_xml_find(pic, "blip");
      sh->image = blip_part(s, blip, NULL);
    } else if (ole) {
      char *spid = od_xml_attr(ole, "spid");
      sh->image = vml_preview(s, spid);
      g_free(spid);
    }
    if (sh->image) sh->kind = SL_SHAPE_PIC;
    sh->locked = TRUE;
    return sh;
  }
  parse_nv(sh, el, NULL);
  parse_xfrm(sh, od_xml_child(el, "xfrm"));
  sh->locked = !sh->table;
  if (sh->table) {
    double *cx = g_new(double, sh->table->cols + 1), *ry = g_new(double, sh->table->rows + 1);
    sl_table_layout(s->x->pres, sh->table, cx, ry);
    sh->w = cx[sh->table->cols];
    sh->h = ry[sh->table->rows];
    g_free(cx);
    g_free(ry);
  }
  return sh;
}

static gboolean text_math_ok(const SlText *t) {
  int n = 0;
  for (int i = 0; i < t->n_paras; i++)
    for (int k = 0; k < t->paras[i].n_runs; k++) {
      const SlRun *r = &t->paras[i].runs[k];
      if (!r->math) continue;
      if (!*r->math) return FALSE;
      OdMath *m = od_math_new(r->math, -1, r->math_display, 12);
      gboolean bad = od_math_failed(m);
      od_math_free(m);
      if (bad) return FALSE;
      n++;
    }
  return n > 0;
}

static const char *known_requires[] = {"p14", "a14", "p15", "a16", "v", "p159", "wps", "wpg",
                                       "cx", "cx1", "cx2", "cx3", "cx4", "cx5", "cx6", "cx7", "cx8"};

static void parse_media(const Src *s, SlShape *sh, xmlNodePtr el) {
  xmlNodePtr nv = nv_props(el), pr = od_xml_child(nv, "nvPr"), f = NULL;
  if (!sh || !nv) return;
  sh->action = link_action(s->rels, od_xml_child(od_xml_child(nv, "cNvPr"), "hlinkClick"));
  gboolean video = FALSE;
  OD_XML_FOREACH(c, pr) {
    if (od_xml_is(c, "videoFile") || od_xml_is(c, "quickTimeFile")) { f = c; video = TRUE; }
    else if (od_xml_is(c, "audioFile") || od_xml_is(c, "wavAudioFile")) f = c;
  }
  xmlNodePtr m = NULL;
  OD_XML_FOREACH(e, od_xml_child(pr, "extLst")) if (!m) m = od_xml_child(e, "media");
  if (!f && !m) return;
  sh->media = sl_media_new(video || !f);
  for (int pass = 0; pass < 2; pass++) {
    xmlNodePtr n = pass ? f : m;
    for (xmlAttrPtr a = n ? n->properties : NULL; a; a = a->next) {
      if (!a->ns || (strcmp((const char *)a->name, "embed") && strcmp((const char *)a->name, "link"))) continue;
      xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
      Rel *r = v && s->rels ? g_hash_table_lookup(s->rels, v) : NULL;
      if (r && !r->external && !sh->media->part && strcmp(r->target, "NULL")) sh->media->part = g_strdup(r->target);
      else if (r && r->external && !sh->media->url) sh->media->url = g_strdup(r->target);
      xmlFree(v);
    }
  }
  xmlNodePtr trim = od_xml_child(m, "trim"), fade = od_xml_child(m, "fade");
  sh->media->start = MAX(attr_num(trim, "st", 0) / 1000, 0);
  sh->media->end = MAX(attr_num(trim, "end", 0) / 1000, 0);
  sh->media->fade_in = CLAMP(attr_num(fade, "in", 0) / 1000, 0, 60);
  sh->media->fade_out = CLAMP(attr_num(fade, "out", 0) / 1000, 0, 60);
}

static SlShape *parse_element(const Src *s, xmlNodePtr el) {
  const char *n = (const char *)el->name;
  if (!strcmp(n, "pic") || !strcmp(n, "sp") || !strcmp(n, "grpSp")) {
    SlShape *sh = *n == 'p' ? parse_pic(s, el) : *n == 's' ? parse_sp(s, el, FALSE) : parse_group(s, el);
    parse_media(s, sh, el);
    return sh;
  }
  if (!strcmp(n, "cxnSp")) return parse_sp(s, el, TRUE);
  if (!strcmp(n, "graphicFrame")) return parse_frame(s, el);
  if (!strcmp(n, "AlternateContent")) {
    xmlNodePtr pick = NULL;
    OD_XML_FOREACH(c, el) {
      if (od_xml_is(c, "Choice")) {
        char *req = od_xml_attr(c, "Requires");
        gboolean ok = req != NULL;
        if (req) {
          char **parts = g_strsplit(req, " ", -1);
          for (char **p = parts; *p; p++) {
            gboolean known = FALSE;
            for (guint i = 0; i < G_N_ELEMENTS(known_requires); i++) if (!strcmp(*p, known_requires[i])) known = TRUE;
            if (!known) ok = FALSE;
          }
          g_strfreev(parts);
        }
        g_free(req);
        if (ok && !pick) pick = c;
      } else if (od_xml_is(c, "Fallback") && !pick) pick = c;
    }
    SlShape *g = NULL;
    OD_XML_FOREACH(c, pick) {
      SlShape *sh = parse_element(s, c);
      if (!sh) continue;
      if (!g) g = sh;
      else sl_shape_free(sh);
    }
    if (g && g->text && od_xml_is(pick, "Choice") && od_xml_find(pick, "oMath") && !text_math_ok(g->text))
      OD_XML_FOREACH(c, od_xml_child(el, "Fallback")) {
        SlShape *f = od_xml_is(c, "sp") ? parse_element(s, c) : NULL;
        if (f && f->fill.type == SL_FILL_IMAGE) {
          sl_fill_clear(&g->fill);
          sl_fill_copy(&g->fill, &f->fill);
          sl_text_free(g->text);
          g->text = NULL;
        }
        sl_shape_free(f);
        if (!g->text) break;
      }
    if (g) g->locked = TRUE;
    return g;
  }
  return NULL;
}

static gboolean parse_bg(const Src *s, xmlNodePtr csld, SlFill *out) {
  xmlNodePtr bg = od_xml_child(csld, "bg");
  if (!bg) return FALSE;
  xmlNodePtr pr = od_xml_child(bg, "bgPr");
  if (pr && parse_fill_in(s, pr, NULL, out)) return TRUE;
  xmlNodePtr ref = od_xml_child(bg, "bgRef");
  if (ref && s->theme) {
    int idx = (int)attr_num(ref, "idx", 0);
    SlColor ph = sl_rgb(0xffffff);
    parse_color_in(s, ref, NULL, &ph);
    xmlNodePtr el = idx >= 1000 ? style_list_item(s->theme->bg_styles, idx - 1000) : style_list_item(s->theme->fill_styles, idx);
    Src ts = *s;
    if (s->theme->rels) ts.rels = s->theme->rels;
    if (!el || !parse_fill_el(&ts, el, &ph, out)) sl_fill_solid(out, ph);
    return TRUE;
  }
  return FALSE;
}

static void theme_free(gpointer p) {
  Theme *t = p;
  if (t->doc) xmlFreeDoc(t->doc);
  if (t->rels) g_hash_table_unref(t->rels);
  g_free(t->major);
  g_free(t->minor);
  g_free(t);
}

static Theme *load_theme(Pptx *x, const char *part) {
  Theme *t = g_hash_table_lookup(x->themes, part ? part : "");
  if (t) return t;
  t = g_new0(Theme, 1);
  static const guint32 defaults[N_SCHEME] = {0x000000, 0xffffff, 0x44546a, 0xe7e6e6, 0x4472c4, 0xed7d31,
                                             0xa5a5a5, 0xffc000, 0x5b9bd5, 0x70ad47, 0x0563c1, 0x954f72};
  for (int i = 0; i < N_SCHEME; i++) t->scheme[i] = sl_rgb(defaults[i]);
  t->doc = part ? load_xml(x, part) : NULL;
  t->rels = part ? load_rels(x, part) : NULL;
  xmlNodePtr root = t->doc ? xmlDocGetRootElement(t->doc) : NULL;
  xmlNodePtr te = od_xml_child(root, "themeElements");
  if (!te) te = root;
  xmlNodePtr cs = od_xml_child(te, "clrScheme");
  Src s = {.x = x, .theme = NULL};
  for (int i = 0; i < N_SCHEME; i++) {
    xmlNodePtr c = od_xml_child(cs, scheme_names[i]);
    if (c) parse_color_in(&s, c, NULL, &t->scheme[i]);
  }
  xmlNodePtr fs = od_xml_child(te, "fontScheme");
  t->major = od_xml_attr(od_xml_child(od_xml_child(fs, "majorFont"), "latin"), "typeface");
  t->minor = od_xml_attr(od_xml_child(od_xml_child(fs, "minorFont"), "latin"), "typeface");
  xmlNodePtr fmt = od_xml_child(te, "fmtScheme");
  t->fill_styles = od_xml_child(fmt, "fillStyleLst");
  t->line_styles = od_xml_child(fmt, "lnStyleLst");
  t->effects = od_xml_child(fmt, "effectStyleLst");
  t->bg_styles = od_xml_child(fmt, "bgFillStyleLst");
  g_hash_table_insert(x->themes, g_strdup(part ? part : ""), t);
  return t;
}

static void clrmap_parse(ClrMap *m, xmlNodePtr n) {
  for (int i = 0; i < N_SCHEME; i++) {
    char *v = n ? od_xml_attr(n, logical_names[i]) : NULL;
    if (!v) continue;
    for (int k = 0; k < N_SCHEME; k++) if (!strcmp(v, scheme_names[k])) m->map[i] = k;
    g_free(v);
  }
}

static void clrmap_default(ClrMap *m) {
  for (int i = 0; i < N_SCHEME; i++) m->map[i] = i;
  m->map[0] = 0;
  m->map[1] = 1;
}

static void master_free(gpointer p) {
  Master *m = p;
  if (m->doc) xmlFreeDoc(m->doc);
  if (m->rels) g_hash_table_unref(m->rels);
  g_free(m->part);
  g_free(m);
}

static Master *load_master(Pptx *x, const char *part) {
  Master *m = g_hash_table_lookup(x->masters, part);
  if (m) return m;
  m = g_new0(Master, 1);
  m->part = g_strdup(part);
  m->doc = load_xml(x, part);
  m->rels = load_rels(x, part);
  m->theme = load_theme(x, rel_by_type(m->rels, "/theme"));
  clrmap_default(&m->map);
  xmlNodePtr root = m->doc ? xmlDocGetRootElement(m->doc) : NULL;
  clrmap_parse(&m->map, od_xml_child(root, "clrMap"));
  m->csld = od_xml_child(root, "cSld");
  m->sptree = od_xml_child(m->csld, "spTree");
  xmlNodePtr ts = od_xml_child(root, "txStyles");
  m->title_style = od_xml_child(ts, "titleStyle");
  m->body_style = od_xml_child(ts, "bodyStyle");
  m->other_style = od_xml_child(ts, "otherStyle");
  g_hash_table_insert(x->masters, g_strdup(part), m);
  return m;
}

static void layout_free(gpointer p) {
  Layout *l = p;
  if (l->doc) xmlFreeDoc(l->doc);
  if (l->rels) g_hash_table_unref(l->rels);
  sl_layer_unref(l->layer);
  sl_layer_unref(l->xlayer);
  g_free(l->part);
  g_free(l->name);
  g_free(l->type);
  g_free(l);
}

static void add_layer_shapes(const Src *s, SlLayer *layer, xmlNodePtr tree) {
  OD_XML_FOREACH(c, tree) {
    if (ph_of(c)) continue;
    SlShape *sh = parse_element(s, c);
    if (sh) sl_layer_add(layer, sh);
  }
}

static Layout *load_layout(Pptx *x, const char *part) {
  Layout *l = g_hash_table_lookup(x->layouts, part);
  if (l) return l;
  l = g_new0(Layout, 1);
  l->part = g_strdup(part);
  l->doc = load_xml(x, part);
  l->rels = load_rels(x, part);
  const char *mp = rel_by_type(l->rels, "/slideMaster");
  l->master = mp ? load_master(x, mp) : NULL;
  if (l->master) l->map = l->master->map;
  else clrmap_default(&l->map);
  xmlNodePtr root = l->doc ? xmlDocGetRootElement(l->doc) : NULL;
  xmlNodePtr ovr = od_xml_child(od_xml_child(root, "clrMapOvr"), "overrideClrMapping");
  if (ovr) clrmap_parse(&l->map, ovr);
  l->show_master = attr_bool(root, "showMasterSp", TRUE);
  l->type = od_xml_attr(root, "type");
  l->csld = od_xml_child(root, "cSld");
  l->name = od_xml_attr(l->csld, "name");
  l->sptree = od_xml_child(l->csld, "spTree");
  g_hash_table_insert(x->layouts, g_strdup(part), l);
  return l;
}

static SlLayer *layout_layer(Pptx *x, Layout *l) {
  if (l->layer) return l->layer;
  SlLayer *layer = l->layer = sl_layer_new();
  layer->part = g_strdup(l->part);
  layer->name = g_strdup(l->name);
  Master *m = l->master;
  Src s = {.x = x, .master = m, .layout = NULL, .map = &l->map, .theme = m ? m->theme : NULL, .rels = m ? m->rels : NULL,
           .part = m ? m->part : NULL};
  if (m && l->show_master) add_layer_shapes(&s, layer, m->sptree);
  Src ls = s;
  ls.layout = l;
  ls.rels = l->rels;
  ls.part = l->part;
  if (!parse_bg(&ls, l->csld, &layer->bg) && m) parse_bg(&s, m->csld, &layer->bg);
  add_layer_shapes(&ls, layer, l->sptree);
  return layer;
}

static int max_id(xmlNodePtr n) {
  int m = 0;
  for (xmlNodePtr c = n ? n->children : NULL; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE) continue;
    if (od_xml_is(c, "cNvPr")) m = MAX(m, (int)attr_num(c, "id", 0));
    m = MAX(m, max_id(c));
  }
  return m;
}

char *sl_xml_para_text(xmlNodePtr p) {
  GString *out = g_string_new(NULL);
  OD_XML_FOREACH(r, p) {
    if (od_xml_is(r, "br")) g_string_append_c(out, '\v');
    char *t = od_xml_text(od_xml_child(r, "t"));
    if (t) g_string_append(out, t);
    g_free(t);
  }
  return g_string_free(out, FALSE);
}

static char *notes_text(Pptx *x, GHashTable *rels) {
  const char *np = rel_by_type(rels, "/notesSlide");
  if (!np) return NULL;
  xmlDocPtr d = load_xml(x, np);
  if (!d) return NULL;
  xmlNodePtr tree = od_xml_find(xmlDocGetRootElement(d), "spTree");
  GString *out = g_string_new(NULL);
  OD_XML_FOREACH(c, tree) {
    xmlNodePtr ph = ph_of(c);
    if (!ph || !attr_is(ph, "type", "body")) continue;
    gboolean first = TRUE;
    OD_XML_FOREACH(p, od_xml_child(c, "txBody")) {
      if (!od_xml_is(p, "p")) continue;
      char *t = sl_xml_para_text(p);
      if (!first) g_string_append_c(out, '\n');
      first = FALSE;
      g_string_append(out, t);
      g_free(t);
    }
    break;
  }
  xmlFreeDoc(d);
  char *s = g_string_free(out, FALSE);
  for (const char *p = s; *p; p++) if (!g_ascii_isspace(*p)) return s;
  g_free(s);
  return NULL;
}

static void slide_from_layout_ph(Pptx *x, Layout *l, SlSlide *slide);

static void trans_dir(SlTransition *t, const char *dir) {
  t->dx = strchr(dir, 'l') ? -1 : strchr(dir, 'r') ? 1 : 0;
  t->dy = strchr(dir, 'u') ? -1 : strchr(dir, 'd') ? 1 : 0;
}

static char *sound_part(GHashTable *rels, xmlNodePtr snd) {
  char *id = od_xml_attr(snd, "embed");
  const char *t = rel_target(rels, id);
  g_free(id);
  return g_strdup(t);
}

static void parse_transition(xmlNodePtr root, GHashTable *rels, SlTransition *out, char **sound) {
  xmlNodePtr tr = od_xml_child(root, "transition");
  OD_XML_FOREACH(ac, root) {
    if (tr || !od_xml_is(ac, "AlternateContent")) continue;
    OD_XML_FOREACH(branch, ac) if (!tr) tr = od_xml_child(branch, "transition");
  }
  if (!tr) return;
  double adv = attr_num(tr, "advTm", -1);
  if (adv >= 0) out->advance = (int)MIN(adv, 24 * 3600e3) + 1;
  out->no_click = !attr_bool(tr, "advClick", TRUE);
  xmlNodePtr e = NULL, sa = od_xml_child(tr, "sndAc"), st = od_xml_child(sa, "stSnd");
  if (st) { *sound = sound_part(rels, od_xml_child(st, "snd")); out->sound_loop = attr_bool(st, "loop", FALSE); }
  out->sound_stop = st || od_xml_child(sa, "endSnd");
  OD_XML_FOREACH(c, tr) if (!e && !od_xml_is(c, "sndAc") && !od_xml_is(c, "extLst")) e = c;
  if (!e) return;
  char *spd = od_xml_attr(tr, "spd");
  out->ms = !spd || !strcmp(spd, "fast") ? 500 : !strcmp(spd, "med") ? 750 : 1000;
  g_free(spd);
  double dur = attr_num(tr, "dur", 0);
  if (dur > 0) out->ms = (int)CLAMP(dur, 50, 30000);
  const char *n = (const char *)e->name;
  char *dir = od_xml_attr(e, "dir"), *orient = od_xml_attr(e, "orient");
  out->horz = !orient || !strcmp(orient, "horz");
  out->type = SL_TR_FADE;
  if (!strcmp(n, "cut")) out->type = SL_TR_CUT;
  else if (!strcmp(n, "fade")) { if (attr_bool(e, "thruBlk", FALSE)) out->type = SL_TR_FADE_BLACK; }
  else if (!strcmp(n, "push") || !strcmp(n, "pan")) { out->type = SL_TR_PUSH; trans_dir(out, dir ? dir : "l"); }
  else if (!strcmp(n, "wipe")) { out->type = SL_TR_WIPE; trans_dir(out, dir ? dir : "l"); }
  else if (!strcmp(n, "cover")) { out->type = SL_TR_COVER; trans_dir(out, dir ? dir : "l"); }
  else if (!strcmp(n, "pull")) { out->type = SL_TR_PULL; trans_dir(out, dir ? dir : "l"); }
  else if (!strcmp(n, "split")) { out->type = SL_TR_SPLIT; out->out = !dir || strcmp(dir, "in"); }
  else if (!strcmp(n, "zoom")) { out->type = SL_TR_ZOOM; out->out = !dir || strcmp(dir, "in"); }
  else if (!strcmp(n, "circle")) { out->type = SL_TR_CIRCLE; out->out = TRUE; }
  else {
    static const struct { const char *n; SlTransType t; } more[] = {
      {"diamond", SL_TR_DIAMOND}, {"plus", SL_TR_PLUS}, {"wedge", SL_TR_WEDGE}, {"wheel", SL_TR_WHEEL}, {"wheelReverse", SL_TR_WHEEL}, {"blinds", SL_TR_BLINDS},
      {"checker", SL_TR_CHECKER}, {"comb", SL_TR_COMB}, {"dissolve", SL_TR_DISSOLVE}, {"randomBar", SL_TR_BARS}, {"strips", SL_TR_STRIPS}, {"newsflash", SL_TR_NEWS},
      {"random", SL_TR_RANDOM}, {"flash", SL_TR_FLASH}, {"prism", SL_TR_CUBE}, {"flip", SL_TR_FLIP}, {"switch", SL_TR_FLIP}, {"doors", SL_TR_DOORS}, {"window", SL_TR_WINDOW},
      {"gallery", SL_TR_GALLERY}, {"conveyor", SL_TR_GALLERY}, {"ferris", SL_TR_GALLERY}, {"warp", SL_TR_ZOOM_THROUGH}, {"flythrough", SL_TR_ZOOM_THROUGH}, {"reveal", SL_TR_REVEAL},
      {"ripple", SL_TR_RIPPLE}, {"vortex", SL_TR_VORTEX}, {"glitter", SL_TR_VORTEX}, {"honeycomb", SL_TR_VORTEX}, {"shred", SL_TR_VORTEX}, {"morph", SL_TR_MORPH}, {"prstTrans", SL_TR_FADE},
    };
    for (guint i = 0; i < G_N_ELEMENTS(more); i++) if (!strcmp(n, more[i].n)) out->type = more[i].t;
    out->out = TRUE;
    if (!dir) dir = g_strdup("l");
    trans_dir(out, dir);
    if (out->type == SL_TR_BLINDS || out->type == SL_TR_CHECKER || out->type == SL_TR_COMB || out->type == SL_TR_BARS) out->horz = strcmp(dir, "vert") != 0;
    out->n = out->type == SL_TR_WHEEL ? (int)CLAMP(attr_num(e, "spokes", 4), 1, 16) : 0;
    if (!strcmp(n, "wheelReverse")) out->out = FALSE;
    if (!strcmp(n, "prism") && attr_bool(e, "isInverted", FALSE)) out->type = SL_TR_BOX;
    char *v = od_xml_attr(e, !strcmp(n, "prstTrans") ? "prst" : "option");
    if (out->type == SL_TR_MORPH) out->n = v && !strcmp(v, "byWord") ? 1 : v && !strcmp(v, "byChar") ? 2 : 0;
    if (!strcmp(n, "prstTrans") && v)
      out->type = !strcmp(v, "fallOver") || !strcmp(v, "fracture") || !strcmp(v, "crush") ? SL_TR_FALL : !strcmp(v, "curtains") ? SL_TR_DOORS :
                  !strcmp(v, "prestige") ? SL_TR_ZOOM_THROUGH : SL_TR_PEEL;
    g_free(v);
  }
  g_free(dir);
  g_free(orient);
}

static SlSlide *load_slide(Pptx *x, const char *part) {
  xmlDocPtr d = load_xml(x, part);
  if (!d) return NULL;
  GHashTable *rels = load_rels(x, part);
  const char *lp = rel_by_type(rels, "/slideLayout");
  Layout *l = lp ? load_layout(x, lp) : NULL;
  Master *m = l ? l->master : NULL;
  SlSlide *slide = sl_slide_new();
  slide->part = g_strdup(part);
  xmlNodePtr root = xmlDocGetRootElement(d);
  ClrMap map;
  if (l) map = l->map;
  else clrmap_default(&map);
  xmlNodePtr ovr = od_xml_child(od_xml_child(root, "clrMapOvr"), "overrideClrMapping");
  if (ovr) clrmap_parse(&map, ovr);
  Src s = {.x = x, .master = m, .layout = l, .map = &map, .theme = m ? m->theme : load_theme(x, NULL), .rels = rels,
           .part = part, .is_slide = TRUE};
  xmlNodePtr csld = od_xml_child(root, "cSld");
  if (l) {
    slide->layout = g_strdup(l->part);
    SlLayer *layer = layout_layer(x, l);
    sl_fill_clear(&slide->bg);
    sl_fill_copy(&slide->bg, &layer->bg);
    if (attr_bool(root, "showMasterSp", TRUE)) slide->layer = sl_layer_ref(layer);
  }
  if (parse_bg(&s, csld, &slide->bg)) {}
  xmlNodePtr tree = od_xml_child(csld, "spTree");
  int ordinal = 0;
  OD_XML_FOREACH(c, tree) {
    if (od_xml_is(c, "nvGrpSpPr") || od_xml_is(c, "grpSpPr")) { ordinal++; continue; }
    SlShape *sh = parse_element(&s, c);
    if (!sh) {
      sh = sl_shape_new(SL_SHAPE_OTHER);
      sh->locked = TRUE;
      sh->hidden = TRUE;
    }
    sh->ordinal = ordinal++;
    sl_slide_add(slide, sh);
  }
  slide->next_id = max_id(tree) + 1;
  slide->notes = notes_text(x, rels);
  parse_transition(root, rels, &slide->trans, &slide->trans_sound);
  slide->skip = !attr_bool(root, "show", TRUE);
  xmlNodePtr tm = od_xml_child(root, "timing");
  OD_XML_FOREACH(ac, root) if (!tm && od_xml_is(ac, "AlternateContent")) OD_XML_FOREACH(br, ac) if (!tm) tm = od_xml_child(br, "timing");
  if (tm && od_xml_find(tm, "childTnLst")) {
    char *ts = sl_xml_node_string(tm);
    slide->timing = sl_timing_new(ts, FALSE);
    g_free(ts);
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, rels);
    while (g_hash_table_iter_next(&it, &k, &v)) if (!((Rel *)v)->external && g_str_has_suffix(((Rel *)v)->type, "/audio")) g_hash_table_insert(slide->timing->rels, g_strdup(k), g_strdup(((Rel *)v)->target));
  }
  g_hash_table_unref(rels);
  xmlFreeDoc(d);
  return slide;
}

char *sl_pptx_child_xml(const char *xml, int n) {
  xmlDocPtr d = xmlReadMemory(xml, strlen(xml), NULL, NULL, XML_PARSE_NONET | XML_PARSE_HUGE | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  xmlNodePtr root = d ? xmlDocGetRootElement(d) : NULL, hit = NULL;
  OD_XML_FOREACH(c, root) if (n-- == 0) { hit = c; break; }
  char *out = NULL;
  if (hit) {
    xmlNsPtr *all = xmlGetNsList(d, hit);
    xmlDocPtr one = xmlNewDoc(BAD_CAST "1.0");
    xmlNodePtr c = xmlDocCopyNode(hit, one, 1);
    xmlDocSetRootElement(one, c);
    for (int i = 0; all && all[i]; i++) {
      gboolean have = FALSE;
      for (xmlNsPtr q = c->nsDef; q; q = q->next) have |= !xmlStrcmp(q->prefix, all[i]->prefix);
      if (!have) xmlNewNs(c, all[i]->href, all[i]->prefix);
    }
    xmlFree(all);
    out = sl_xml_node_string(c);
    xmlFreeDoc(one);
  }
  if (d) xmlFreeDoc(d);
  return out;
}

static void self_rels(xmlNodePtr n, GHashTable *rels, int depth) {
  for (xmlAttrPtr a = n->properties; a; a = a->next) {
    if (!a->ns || strcmp((const char *)a->ns->href, "http://schemas.openxmlformats.org/officeDocument/2006/relationships")) continue;
    xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
    const char *bar = v ? strchr((char *)v, '|') : NULL;
    if (bar) {
      Rel *r = g_new0(Rel, 1);
      r->type = g_strconcat("/", strrchr((char *)v, '/') && strrchr((char *)v, '/') < bar ? strrchr((char *)v, '/') + 1 : (char *)v, NULL);
      *strchr(r->type, '|') = 0;
      r->external = g_str_has_prefix(bar + 1, "ext:");
      r->target = g_strdup(r->external ? bar + 5 : bar + 1);
      g_hash_table_replace(rels, g_strdup((char *)v), r);
    }
    xmlFree(v);
  }
  if (depth < 200) for (xmlNodePtr c = n->children; c; c = c->next) if (c->type == XML_ELEMENT_NODE) self_rels(c, rels, depth + 1);
}

static void pptx_free(gpointer p) {
  Pptx *x = p;
  g_hash_table_unref(x->layouts);
  g_hash_table_unref(x->masters);
  g_hash_table_unref(x->themes);
  if (x->layout_order) g_ptr_array_unref(x->layout_order);
  if (x->pres_doc) xmlFreeDoc(x->pres_doc);
  if (x->tbl_doc) xmlFreeDoc(x->tbl_doc);
  if (x->zip) od_zip_free(x->zip);
  g_free(x->pres_part);
  g_free(x);
}

static void load_embedded_fonts(Pptx *x, xmlNodePtr root, GHashTable *prels) {
  OD_XML_FOREACH(ef, od_xml_child(root, "embeddedFontLst")) {
    OD_XML_FOREACH(c, ef) {
      char *rid = od_xml_attr(c, "id");
      const char *part = od_xml_is(c, "font") ? NULL : rel_target(prels, rid);
      g_free(rid);
      GBytes *b = part ? od_zip_get(x->zip, part) : NULL;
      if (!b) continue;
      sl_font_embed(b);
      g_bytes_unref(b);
    }
  }
}

SlPres *sl_pptx_read(const char *path, GError **error) {
  OdZip *zip = od_zip_open(path, error);
  if (!zip) return NULL;
  Pptx *x = g_new0(Pptx, 1);
  x->zip = zip;
  x->themes = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, theme_free);
  x->masters = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, master_free);
  x->layouts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, layout_free);
  GHashTable *root_rels = load_rels(x, "");
  const char *pp = rel_by_type(root_rels, "/officeDocument");
  x->pres_part = g_strdup(pp ? pp : "ppt/presentation.xml");
  g_hash_table_unref(root_rels);
  x->pres_doc = load_xml(x, x->pres_part);
  if (!x->pres_doc) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Это не презентация PowerPoint"));
    pptx_free(x);
    return NULL;
  }
  xmlNodePtr root = xmlDocGetRootElement(x->pres_doc);
  xmlNodePtr sz = od_xml_child(root, "sldSz");
  double w = sz ? attr_pt(sz, "cx", 720) : 720, h = sz ? attr_pt(sz, "cy", 540) : 540;
  SlPres *p = sl_pres_new(SL_FORMAT_PPTX, w, h);
  x->pres = p;
  p->reader = x;
  p->reader_free = pptx_free;
  x->default_style = od_xml_child(root, "defaultTextStyle");
  GHashTable *prels = load_rels(x, x->pres_part);
  load_embedded_fonts(x, root, prels);
  const char *ts = rel_by_type(prels, "/tableStyles");
  if (ts) x->tbl_doc = load_xml(x, ts);
  x->layout_order = g_ptr_array_new();
  OD_XML_FOREACH(mid, od_xml_child(root, "sldMasterIdLst")) {
    char *rid = rel_attr(mid);
    const char *mp = rel_target(prels, rid);
    g_free(rid);
    if (!mp) continue;
    Master *m = load_master(x, mp);
    OD_XML_FOREACH(lid, od_xml_child(xmlDocGetRootElement(m->doc), "sldLayoutIdLst")) {
      char *lr = rel_attr(lid);
      const char *lp = rel_target(m->rels, lr);
      g_free(lr);
      if (lp) g_ptr_array_add(x->layout_order, load_layout(x, lp));
    }
  }
  OD_XML_FOREACH(sid, od_xml_child(root, "sldIdLst")) {
    char *rid = od_xml_attr(sid, "id");
    char *num = NULL, *rel = NULL;
    for (xmlAttrPtr a = sid->properties; a; a = a->next) {
      xmlChar *v = xmlNodeListGetString(sid->doc, a->children, 1);
      if (a->ns) { g_free(rel); rel = g_strdup((char *)v); }
      else { g_free(num); num = g_strdup((char *)v); }
      xmlFree(v);
    }
    g_free(rid);
    const char *sp = rel_target(prels, rel);
    SlSlide *slide = sp ? load_slide(x, sp) : NULL;
    if (slide) {
      slide->rid = g_strdup(rel);
      slide->sld_id = num ? (guint)g_ascii_strtoull(num, NULL, 10) : 0;
      g_ptr_array_add(p->slides, slide);
    }
    g_free(num);
    g_free(rel);
  }
  const char *pr = rel_by_type(prels, "/presProps");
  xmlDocPtr ppd = pr ? load_xml(x, pr) : NULL;
  xmlNodePtr sp = ppd ? od_xml_child(xmlDocGetRootElement(ppd), "showPr") : NULL;
  if (sp) {
    xmlNodePtr rg = od_xml_child(sp, "sldRg");
    p->show_loop = attr_bool(sp, "loop", FALSE) || od_xml_child(sp, "kiosk");
    p->show_still = !attr_bool(sp, "showAnimation", TRUE);
    p->show_manual = !attr_bool(sp, "useTimings", TRUE);
    if (rg) { p->show_from = (int)CLAMP(attr_num(rg, "st", 0), 0, 1e6); p->show_to = (int)CLAMP(attr_num(rg, "end", 0), 0, 1e6); }
  }
  if (ppd) xmlFreeDoc(ppd);
  g_hash_table_unref(prels);
  od_zip_free(x->zip);
  x->zip = NULL;
  if (!p->slides->len && !x->layout_order->len) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В презентации нет слайдов"));
    sl_pres_free(p);
    return NULL;
  }
  return p;
}

static gboolean resized(const SlPres *p) { return fabs(p->xf_k - 1) > 1e-9 || fabs(p->xf_dx) > 1e-6 || fabs(p->xf_dy) > 1e-6; }

static void slide_from_layout_ph(Pptx *x, Layout *l, SlSlide *slide) {
  Master *m = l->master;
  Src s = {.x = x, .master = m, .layout = l, .map = &l->map, .theme = m ? m->theme : NULL, .rels = l->rels,
           .part = l->part, .is_slide = TRUE};
  OD_XML_FOREACH(c, l->sptree) {
    xmlNodePtr ph = ph_of(c);
    if (!ph) continue;
    char *t = od_xml_attr(ph, "type");
    SlPhType type = ph_type_of(t);
    g_free(t);
    if (type == SL_PH_DATE || type == SL_PH_FOOTER || type == SL_PH_SLIDENUM) continue;
    if (!od_xml_is(c, "sp")) continue;
    SlShape *sh = parse_sp(&s, c, FALSE);
    if (sh->text) {
      SlText *t2 = sl_text_new();
      *t2 = *sh->text;
      t2->paras = NULL;
      t2->n_paras = 0;
      t2->bodypr_xml = NULL;
      t2->lststyle_xml = NULL;
      SlPara *p = sl_text_add_para(t2);
      p->end_size = sh->text->n_paras ? (sh->text->paras[0].n_runs ? sh->text->paras[0].runs[0].size : sh->text->paras[0].end_size) : 18;
      if (sh->text->n_paras) {
        SlPara *src = &sh->text->paras[0];
        p->align = src->align;
        p->mar_l = src->mar_l;
        p->indent = src->indent;
        p->level = src->level;
        p->bullet = src->bullet;
        p->bu_char = g_strdup(src->bu_char);
        p->bu_font = g_strdup(src->bu_font);
        p->bu_has_color = src->bu_has_color;
        p->bu_color = src->bu_color;
        p->bu_size = src->bu_size;
        p->bu_scheme = src->bu_scheme;
        p->bu_start = src->bu_start;
        p->line_pct = src->line_pct;
        p->line_pts = src->line_pts;
        p->spc_bef = src->spc_bef;
        p->spc_aft = src->spc_aft;
        SlRun *r = sl_para_add_run(p, "");
        if (src->n_runs) {
          SlRun *sr = &src->runs[0];
          r->size = sr->size; r->bold = sr->bold; r->italic = sr->italic; r->underline = sr->underline;
          r->color = sr->color;
          r->font = g_strdup(sr->font);
        }
      }
      sl_text_free(sh->text);
      sh->text = t2;
    }
    sh->dirty = SL_DIRTY_TEXT;
    if (resized(x->pres)) sl_shape_rescale(sh, x->pres->xf_k, x->pres->xf_dx, x->pres->xf_dy);
    sh->ordinal = -1;
    sh->id = slide->next_id++;
    sl_slide_add(slide, sh);
  }
}

static Layout *find_layout(Pptx *x, const char *part) {
  return part ? g_hash_table_lookup(x->layouts, part) : NULL;
}

static SlLayer *current_layer(Pptx *x, Layout *l) {
  SlLayer *layer = layout_layer(x, l);
  SlPres *p = x->pres;
  if (!resized(p)) return layer;
  if (!l->xlayer || l->xk != p->xf_k || l->xdx != p->xf_dx || l->xdy != p->xf_dy) {
    sl_layer_unref(l->xlayer);
    l->xlayer = sl_layer_rescaled(layer, p->xf_k, p->xf_dx, p->xf_dy);
    l->xk = p->xf_k;
    l->xdx = p->xf_dx;
    l->xdy = p->xf_dy;
  }
  return l->xlayer;
}

static SlSlide *slide_with_layout(Pptx *x, Layout *l) {
  SlSlide *slide = sl_slide_new();
  slide->dirty = TRUE;
  if (!l) return slide;
  SlLayer *layer = current_layer(x, l);
  sl_fill_clear(&slide->bg);
  sl_fill_copy(&slide->bg, &layer->bg);
  slide->layer = sl_layer_ref(layer);
  slide->layout = g_strdup(l->part);
  slide_from_layout_ph(x, l, slide);
  return slide;
}

static Pptx *pptx_of(SlPres *p) { return p->format == SL_FORMAT_PPTX ? p->reader : NULL; }

SlSlide *sl_pptx_new_slide(SlPres *p, SlSlide *after) {
  Pptx *x = pptx_of(p);
  if (!x) return slide_with_layout(NULL, NULL);
  Layout *cur = after ? find_layout(x, after->layout) : NULL;
  Master *m = cur ? cur->master : NULL;
  Layout *pick = NULL;
  for (guint i = 0; i < x->layout_order->len && !pick; i++) {
    Layout *l = x->layout_order->pdata[i];
    if ((!m || l->master == m) && l->type && !strcmp(l->type, "obj")) pick = l;
  }
  if (!pick) pick = cur;
  if (!pick && x->layout_order->len) pick = x->layout_order->pdata[0];
  SlSlide *s = slide_with_layout(x, pick);
  sl_pptx_number_like(p, s, after);
  return s;
}

SlSlide *sl_pptx_new_slide_with(SlPres *p, const char *layout_part) {
  Pptx *x = pptx_of(p);
  Layout *l = x ? find_layout(x, layout_part) : NULL;
  return l ? slide_with_layout(x, l) : NULL;
}

void sl_pptx_number_like(SlPres *p, SlSlide *slide, const SlSlide *like) {
  Pptx *x = pptx_of(p);
  Layout *l = x && slide ? find_layout(x, slide->layout) : NULL;
  gboolean has = FALSE;
  for (int i = 0; like && i < like->n_shapes; i++) has |= like->shapes[i]->ph == SL_PH_SLIDENUM;
  if (like && p->slides->len && like == p->slides->pdata[0])
    for (guint k = 1; k < p->slides->len && !has; k++) {
      const SlSlide *o = p->slides->pdata[k];
      for (int i = 0; i < o->n_shapes; i++) has |= o->shapes[i]->ph == SL_PH_SLIDENUM;
    }
  if (!l || !has) return;
  Master *m = l->master;
  Src s = {.x = x, .master = m, .layout = l, .map = &l->map, .theme = m ? m->theme : NULL, .rels = l->rels, .part = l->part, .is_slide = TRUE};
  OD_XML_FOREACH(c, l->sptree) {
    xmlNodePtr ph = ph_of(c);
    char *t = ph ? od_xml_attr(ph, "type") : NULL;
    gboolean num = t && ph_type_of(t) == SL_PH_SLIDENUM && od_xml_is(c, "sp");
    g_free(t);
    if (!num) continue;
    SlShape *sh = parse_sp(&s, c, FALSE);
    sh->dirty = SL_DIRTY_TEXT;
    if (resized(p)) sl_shape_rescale(sh, p->xf_k, p->xf_dx, p->xf_dy);
    sh->ordinal = -1;
    sh->id = slide->next_id++;
    sl_slide_add(slide, sh);
    return;
  }
}

int sl_pptx_n_layouts(SlPres *p) {
  Pptx *x = pptx_of(p);
  return x ? (int)x->layout_order->len : 0;
}

void sl_pptx_layout(SlPres *p, int i, const char **part, const char **name, const char **type) {
  Layout *l = pptx_of(p)->layout_order->pdata[i];
  if (part) *part = l->part;
  if (name) *name = l->name ? l->name : "";
  if (type) *type = l->type ? l->type : "";
}

static xmlNodePtr stored_node(const char *xml, xmlDocPtr *doc) {
  *doc = NULL;
  if (!xml || !*xml) return NULL;
  char *s = g_strconcat("<x xmlns:a=\"a\" xmlns:r=\"r\" xmlns:a14=\"a14\" xmlns:a16=\"a16\" xmlns:p=\"p\">", xml, "</x>", NULL);
  *doc = xmlReadMemory(s, strlen(s), NULL, NULL, XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING | XML_PARSE_RECOVER);
  g_free(s);
  xmlNodePtr root = *doc ? xmlDocGetRootElement(*doc) : NULL;
  for (xmlNodePtr c = root ? root->children : NULL; c; c = c->next) if (c->type == XML_ELEMENT_NODE) return c;
  return NULL;
}

void sl_pptx_set_level(SlPres *p, const SlSlide *slide, const SlShape *sh, SlPara *pa, int level) {
  level = CLAMP(level, 0, 8);
  Pptx *x = pptx_of(p);
  Layout *l = x && slide ? find_layout(x, slide->layout) : NULL;
  pa->level = level;
  pa->level_dirty = TRUE;
  if (!x) return;
  Master *m = l ? l->master : NULL;
  Src s = {.x = x, .master = m, .layout = l, .map = l ? &l->map : NULL, .theme = m ? m->theme : load_theme(x, NULL),
           .rels = NULL, .part = "", .is_slide = TRUE};
  TxChain ch = {0};
  if (sh && sh->kind == SL_SHAPE_SP) {
    xmlNodePtr mph, lph;
    ph_chain(&s, (SlShape *)sh, &mph, &lph);
    build_chain(&s, (SlShape *)sh, NULL, mph, lph, &ch);
  } else ch.lists[ch.n++] = x->default_style;
  xmlDocPtr ld = NULL;
  xmlNodePtr ls = sh && sh->text ? stored_node(sh->text->lststyle_xml, &ld) : NULL;
  if (ls) ch.lists[ch.n++] = ls;
  Ps ps;
  ps_resolve(&s, &ch, level, &ps);
  SlColor plain = pa->n_runs ? pa->runs[0].color : sl_rgb(0);
  for (int i = 0; i < pa->n_runs; i++) {
    SlRun *r = &pa->runs[i];
    Rs rs = ps.r;
    rs.color = plain;
    xmlDocPtr d = NULL;
    xmlNodePtr rp = stored_node(r->rpr_xml, &d);
    if (rp) apply_rpr(&s, &rs, rp);
    if (d) xmlFreeDoc(d);
    if (!(r->dirty & SL_RUN_SIZE)) r->size = rs.size;
    if (!(r->dirty & SL_RUN_FONT)) { g_free(r->font); r->font = g_strdup(rs.font); }
    pa->end_size = r->size;
  }
  g_clear_pointer(&pa->bu_char, g_free);
  g_clear_pointer(&pa->bu_font, g_free);
  SlAlign align = pa->align;
  finish_para(pa, &ps);
  pa->align = align;
  if (ld) xmlFreeDoc(ld);
}

SlText *sl_pptx_text(SlPres *p, const SlSlide *slide, const char *xml, const char *ns) {
  Pptx *x = pptx_of(p);
  if (!x) return sl_text_new();
  Layout *l = slide ? find_layout(x, slide->layout) : NULL;
  Master *m = l ? l->master : NULL;
  ClrMap map;
  if (l) map = l->map; else clrmap_default(&map);
  Src s = {.x = x, .master = m, .layout = l, .map = &map, .theme = m ? m->theme : load_theme(x, NULL), .part = "", .is_slide = TRUE};
  char *w = g_strconcat("<x ", ns, ">", xml, "</x>", NULL);
  xmlDocPtr d = xmlReadMemory(w, strlen(w), NULL, NULL, XML_PARSE_NONET | XML_PARSE_HUGE | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  g_free(w);
  TxChain ch = {0};
  ch.lists[ch.n++] = x->default_style;
  SlText *t = NULL;
  OD_XML_FOREACH(c, d ? xmlDocGetRootElement(d) : NULL) { t = parse_txbody(&s, c, &ch, TRUE); break; }
  if (d) xmlFreeDoc(d);
  return t ? t : sl_text_new();
}

gboolean sl_pptx_color(SlPres *p, const SlSlide *slide, xmlNodePtr parent, SlColor *out) {
  Pptx *x = pptx_of(p);
  if (!x) return FALSE;
  Layout *l = slide ? find_layout(x, slide->layout) : NULL;
  Master *m = l ? l->master : NULL;
  ClrMap map;
  if (l) map = l->map; else clrmap_default(&map);
  Src s = {.x = x, .master = m, .layout = l, .map = &map, .theme = m ? m->theme : load_theme(x, NULL), .part = "", .is_slide = TRUE};
  return parse_color_in(&s, parent, NULL, out);
}

SlShape *sl_pptx_parse_shape(SlPres *p, const SlSlide *slide, const char *xml) {
  Pptx *x = pptx_of(p);
  if (!x || !xml) return NULL;
  char *doc = g_strconcat("<p:spTree xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" "
    "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" "
    "xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\">", xml, "</p:spTree>", NULL);
  GBytes *b = g_bytes_new_take(doc, strlen(doc));
  xmlDocPtr d = od_xml_parse(b);
  g_bytes_unref(b);
  if (!d) return NULL;
  Layout *l = slide ? find_layout(x, slide->layout) : NULL;
  Master *m = l ? l->master : NULL;
  ClrMap map;
  if (l) map = l->map; else clrmap_default(&map);
  GHashTable *rels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, rel_free);
  self_rels(xmlDocGetRootElement(d), rels, 0);
  Src s = {.x = x, .master = m, .layout = l, .map = &map, .theme = m ? m->theme : load_theme(x, NULL), .rels = rels, .part = "", .is_slide = TRUE};
  xmlNodePtr el = NULL;
  OD_XML_FOREACH(c, xmlDocGetRootElement(d)) { el = c; break; }
  SlShape *sh = el ? parse_element(&s, el) : NULL;
  if (sh) {
    sh->ordinal = -1;
    g_free(sh->xml);
    sh->xml = g_strdup(xml);
  }
  g_hash_table_unref(rels);
  xmlFreeDoc(d);
  return sh;
}

SlShape *sl_pptx_new_table(SlPres *p, const SlSlide *slide, int rows, int cols) {
  GString *s = g_string_new(
    "<p:graphicFrame><p:nvGraphicFramePr><p:cNvPr id=\"2\" name=\"Table\"/><p:cNvGraphicFramePr><a:graphicFrameLocks noGrp=\"1\"/></p:cNvGraphicFramePr>"
    "<p:nvPr/></p:nvGraphicFramePr><p:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"1270000\" cy=\"370840\"/></p:xfrm><a:graphic>"
    "<a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/table\"><a:tbl><a:tblPr firstRow=\"1\" bandRow=\"1\">"
    "<a:tableStyleId>{5C22544A-7EE6-4342-B048-85BDC9FD1C3A}</a:tableStyleId></a:tblPr><a:tblGrid>");
  for (int c = 0; c < cols; c++) g_string_append(s, "<a:gridCol w=\"1270000\"/>");
  g_string_append(s, "</a:tblGrid>");
  for (int r = 0; r < rows; r++) {
    g_string_append(s, "<a:tr h=\"370840\">");
    for (int c = 0; c < cols; c++) g_string_append(s, "<a:tc><a:txBody><a:bodyPr/><a:lstStyle/><a:p><a:endParaRPr/></a:p></a:txBody><a:tcPr/></a:tc>");
    g_string_append(s, "</a:tr>");
  }
  g_string_append(s, "</a:tbl></a:graphicData></a:graphic></p:graphicFrame>");
  SlShape *sh = sl_pptx_parse_shape(p, slide, s->str);
  g_string_free(s, TRUE);
  if (sh) { g_free(sh->name); sh->name = g_strdup(_("Таблица")); }
  return sh;
}

static char *str_replace(const char *s, const char *from, const char *to) {
  char **p = g_strsplit(s, from, -1), *r = g_strjoinv(to, p);
  g_strfreev(p);
  return r;
}

static void new_ids(xmlNodePtr n, SlSlide *slide, GHashTable *map, gboolean links, int depth) {
  for (xmlNodePtr c = n; c && depth < 200; c = c->next) {
    if (c->type != XML_ELEMENT_NODE) continue;
    gboolean nv = od_xml_is(c, "cNvPr"), cx = od_xml_is(c, "stCxn") || od_xml_is(c, "endCxn");
    char *id = (links ? cx : nv) ? od_xml_attr(c, "id") : NULL;
    if (id) {
      int k = links ? GPOINTER_TO_INT(g_hash_table_lookup(map, id)) : slide->next_id++;
      if (k > 0) {
        char buf[16];
        g_snprintf(buf, sizeof buf, "%d", k);
        xmlSetProp(c, (const xmlChar *)"id", (const xmlChar *)buf);
        if (!links) g_hash_table_replace(map, g_strdup(id), GINT_TO_POINTER(k));
      }
      g_free(id);
    }
    new_ids(c->children, slide, map, links, depth + 1);
  }
}

SlShape *sl_pptx_clip_paste(SlPres *p, SlSlide *slide, GBytes *clip) {
  if (!pptx_of(p) || !clip || g_bytes_get_size(clip) > 512u << 20) return NULL;
  GVariant *raw = g_variant_ref_sink(g_variant_new_from_bytes(G_VARIANT_TYPE("(sa(ssay))"), clip, FALSE));
  GVariant *v = g_variant_get_normal_form(raw);
  g_variant_unref(raw);
  char *xml = NULL;
  GVariant *parts = NULL;
  g_variant_get(v, "(s@a(ssay))", &xml, &parts);
  guint n = MIN(g_variant_n_children(parts), 500);
  char **old = g_new0(char *, n + 1), **new = g_new0(char *, n + 1);
  guint32 tag = g_random_int();
  for (guint i = 0; i < n; i++) {
    g_variant_get_child(parts, i, "(ss@ay)", &old[i], NULL, NULL);
    if (strstr(old[i], "..") || *old[i] == '/' || !*old[i]) { *old[i] = 0; new[i] = g_strdup(""); continue; }
    char *dir = g_path_get_dirname(old[i]), *base = g_path_get_basename(old[i]);
    new[i] = g_strdup_printf("%s/od%08x-%s", dir, tag, base);
    g_free(dir);
    g_free(base);
  }
  for (guint i = 0; i < n; i++) {
    if (!*old[i]) continue;
    char *type = NULL;
    GVariant *data = NULL;
    g_variant_get_child(parts, i, "(ss@ay)", NULL, &type, &data);
    gsize len = 0;
    gconstpointer d = g_variant_get_fixed_array(data, &len, 1);
    GBytes *b = g_bytes_new(d, len);
    if (g_str_has_suffix(old[i], ".rels") || (strstr(type, "diagramData") && len < 64u << 20)) {
      char *t = g_strndup(d, len);
      for (guint k = 0; k < n; k++) {
        if (!*old[k]) continue;
        char *f = g_strdup_printf("|%s|", old[k]), *to = g_str_has_suffix(old[i], ".rels") ? g_strconcat("/", new[k], NULL) : g_strdup_printf("|%s|", new[k]), *r = str_replace(t, f, to);
        g_free(t); g_free(f); g_free(to);
        t = r;
      }
      g_bytes_unref(b);
      b = g_bytes_new_take(t, strlen(t));
    }
    sl_pres_add_media(p, new[i], b);
    if (*type) g_hash_table_replace(p->part_types, g_strdup(new[i]), g_strdup(type));
    g_bytes_unref(b);
    g_free(type);
    g_variant_unref(data);
  }
  for (guint i = 0; i < n; i++) {
    if (!*old[i]) continue;
    char *f = g_strdup_printf("|%s\"", old[i]), *to = g_strdup_printf("|%s\"", new[i]), *r = str_replace(xml, f, to);
    g_free(f); g_free(to); g_free(xml);
    xml = r;
  }
  xmlDocPtr d = xmlReadMemory(xml, strlen(xml), NULL, NULL, XML_PARSE_NONET | XML_PARSE_HUGE | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  SlShape *sh = NULL;
  xmlNodePtr root = d ? xmlDocGetRootElement(d) : NULL;
  if (root) {
    GHashTable *map = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    new_ids(root, slide, map, FALSE, 0);
    new_ids(root, slide, map, TRUE, 0);
    g_hash_table_unref(map);
    char *s = sl_xml_node_string(root);
    sh = sl_pptx_parse_shape(p, slide, s);
    g_free(s);
  }
  if (d) xmlFreeDoc(d);
  g_strfreev(old);
  g_strfreev(new);
  g_free(xml);
  g_variant_unref(parts);
  g_variant_unref(v);
  return sh;
}

static void sign_node(GChecksum *c, xmlNodePtr n) {
  char *x = n ? sl_xml_node_string(n) : NULL;
  g_checksum_update(c, (const guchar *)(x ? x : "-"), -1);
  g_free(x);
}

static char *sign_layout(xmlNodePtr layout, xmlNodePtr master, xmlNodePtr theme) {
  GChecksum *c = g_checksum_new(G_CHECKSUM_SHA256);
  sign_node(c, od_xml_child(layout, "cSld"));
  sign_node(c, od_xml_child(master, "cSld"));
  sign_node(c, od_xml_child(master, "clrMap"));
  sign_node(c, od_xml_child(master, "txStyles"));
  sign_node(c, od_xml_child(theme, "themeElements"));
  char *s = g_strdup(g_checksum_get_string(c));
  g_checksum_free(c);
  return s;
}

typedef struct { GBytes *data; char *type; } Part;
static void part_free(gpointer p) { Part *q = p; g_bytes_unref(q->data); g_free(q->type); g_free(q); }

static char *clip_target(GHashTable *parts, const char *part, const char *type) {
  char *rp = sl_part_rels(part), *out = NULL;
  Part *q = g_hash_table_lookup(parts, rp);
  xmlDocPtr d = q ? od_xml_parse(q->data) : NULL;
  OD_XML_FOREACH(rel, d ? xmlDocGetRootElement(d) : NULL) {
    char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target");
    if (!out && ty && t && g_str_has_suffix(ty, type)) out = g_strdup(t);
    g_free(ty); g_free(t);
  }
  if (d) xmlFreeDoc(d);
  g_free(rp);
  return out;
}

static xmlDocPtr clip_doc(GHashTable *parts, const char *part) { Part *q = part ? g_hash_table_lookup(parts, part) : NULL; return q ? od_xml_parse(q->data) : NULL; }
static xmlNodePtr doc_root(xmlDocPtr d) { return d ? xmlDocGetRootElement(d) : NULL; }

static const char *same_layout(Pptx *x, GHashTable *parts, const char *layout) {
  char *master = clip_target(parts, layout, "/slideMaster"), *theme = master ? clip_target(parts, master, "/theme") : NULL;
  xmlDocPtr l = clip_doc(parts, layout), m = clip_doc(parts, master), t = clip_doc(parts, theme);
  char *want = sign_layout(doc_root(l), doc_root(m), doc_root(t));
  const char *hit = NULL;
  for (guint i = 0; i < x->layout_order->len && !hit; i++) {
    Layout *q = x->layout_order->pdata[i];
    if (!q->master) continue;
    char *have = sign_layout(doc_root(q->doc), doc_root(q->master->doc), q->master->theme ? doc_root(q->master->theme->doc) : NULL);
    if (!strcmp(have, want)) hit = q->part;
    g_free(have);
  }
  if (l) xmlFreeDoc(l);
  if (m) xmlFreeDoc(m);
  if (t) xmlFreeDoc(t);
  g_free(want); g_free(master); g_free(theme);
  return hit;
}

static GBytes *doc_bytes(xmlDocPtr d) {
  xmlChar *txt = NULL;
  int len = 0;
  xmlDocDumpMemory(d, &txt, &len);
  GBytes *b = g_bytes_new(txt, len);
  xmlFree(txt);
  return b;
}

GPtrArray *sl_pptx_slides_paste(SlPres *p, GBytes *clip) {
  Pptx *x = pptx_of(p);
  if (!x || !clip || g_bytes_get_size(clip) > 600u << 20) return NULL;
  GVariant *raw = g_variant_ref_sink(g_variant_new_from_bytes(G_VARIANT_TYPE("(ddasa(ssay))"), clip, FALSE)), *v = g_variant_get_normal_form(raw);
  g_variant_unref(raw);
  double w, h;
  char **names = NULL;
  GVariantIter *it = NULL;
  g_variant_get(v, "(dd^asa(ssay))", &w, &h, &names, &it);
  GHashTable *parts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, part_free);
  char *name, *type;
  GVariant *data;
  while (g_variant_iter_next(it, "(ss@ay)", &name, &type, &data)) {
    gsize len = 0;
    gconstpointer d = g_variant_get_fixed_array(data, &len, 1);
    if (*name && *name != '/' && !strstr(name, "..") && g_hash_table_size(parts) < 20000) {
      Part *q = g_new0(Part, 1);
      q->data = g_bytes_new(d, len);
      q->type = type;
      g_hash_table_replace(parts, name, q);
    } else { g_free(name); g_free(type); }
    g_variant_unref(data);
  }
  g_variant_iter_free(it);
  GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)sl_slide_unref);
  double W = (p->width - 2 * p->xf_dx) / p->xf_k, H = (p->height - 2 * p->xf_dy) / p->xf_k, k = 1, dx = 0, dy = 0;
  gboolean fit = w > 1 && h > 1 && (fabs(w - W) > .5 || fabs(h - H) > .5);
  if (fit) sl_resize_params(w, h, W, H, TRUE, &k, &dx, &dy);
  GHashTable *names_new = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  GQueue todo = G_QUEUE_INIT;
  guint32 tag = g_random_int();
  for (int i = 0; names && names[i] && i < 5000; i++) if (g_hash_table_contains(parts, names[i])) g_queue_push_tail(&todo, g_strdup(names[i]));
  char *part;
  while ((part = g_queue_pop_head(&todo))) {
    Part *q = g_hash_table_lookup(parts, part);
    if (!q || g_hash_table_contains(names_new, part)) { g_free(part); continue; }
    const char *same = !fit && g_str_has_suffix(q->type, ".slideLayout+xml") ? same_layout(x, parts, part) : NULL;
    if (same) { g_hash_table_insert(names_new, part, g_strdup(same)); continue; }
    char *dir = g_path_get_dirname(part), *base = g_path_get_basename(part), *rp = sl_part_rels(part);
    g_hash_table_insert(names_new, part, g_strdup_printf("%s/od%08x-%s", dir, tag, base));
    Part *r = g_hash_table_lookup(parts, rp);
    xmlDocPtr d = r ? od_xml_parse(r->data) : NULL;
    OD_XML_FOREACH(rel, doc_root(d)) {
      char *t = od_xml_attr(rel, "Target"), *mode = od_xml_attr(rel, "TargetMode");
      if (t && !mode) g_queue_push_tail(&todo, g_strdup(t));
      g_free(t); g_free(mode);
    }
    if (d) xmlFreeDoc(d);
    g_free(dir); g_free(base); g_free(rp);
  }
  GHashTableIter hi;
  gpointer key, val;
  g_hash_table_iter_init(&hi, names_new);
  while (g_hash_table_iter_next(&hi, &key, &val)) {
    const char *to = val;
    if (!strstr(to, "/od") || sl_pres_media(p, to) || g_hash_table_contains(x->layouts, to)) continue;
    Part *q = g_hash_table_lookup(parts, key);
    GBytes *b = g_bytes_ref(q->data);
    if (fit && (g_str_has_suffix(q->type, ".slide+xml") || g_str_has_suffix(q->type, ".slideLayout+xml") || g_str_has_suffix(q->type, ".slideMaster+xml"))) {
      xmlDocPtr d = od_xml_parse(b);
      if (d) { sl_xml_rescale(doc_root(d), k, dx, dy); g_bytes_unref(b); b = doc_bytes(d); xmlFreeDoc(d); }
    }
    sl_pres_add_media(p, to, b);
    g_bytes_unref(b);
    if (*q->type) g_hash_table_replace(p->part_types, g_strdup(to), g_strdup(q->type));
    char *rp = sl_part_rels(key);
    Part *r = g_hash_table_lookup(parts, rp);
    g_free(rp);
    xmlDocPtr d = r ? od_xml_parse(r->data) : NULL;
    if (!d) continue;
    OD_XML_FOREACH(rel, doc_root(d)) {
      char *t = od_xml_attr(rel, "Target"), *mode = od_xml_attr(rel, "TargetMode");
      const char *n = t && !mode ? g_hash_table_lookup(names_new, t) : NULL;
      if (n) { char *abs = g_strconcat("/", n, NULL); xmlSetProp(rel, (const xmlChar *)"Target", (const xmlChar *)abs); g_free(abs); }
      g_free(t); g_free(mode);
    }
    b = doc_bytes(d);
    xmlFreeDoc(d);
    rp = sl_part_rels(to);
    sl_pres_add_media(p, rp, b);
    g_bytes_unref(b);
    g_free(rp);
  }
  GHashTable *layers = sl_layer_map_new();
  for (int i = 0; names && names[i]; i++) {
    const char *to = g_hash_table_lookup(names_new, names[i]);
    SlSlide *s = to ? load_slide(x, to) : NULL;
    if (!s) continue;
    char *rp = sl_part_rels(to);
    xmlDocPtr d = od_xml_parse(sl_pres_media(p, rp));
    if (d) {
      for (xmlNodePtr rel = doc_root(d)->children, next; rel; rel = next) {
        next = rel->next;
        char *ty = rel->type == XML_ELEMENT_NODE ? od_xml_attr(rel, "Type") : NULL;
        if (ty && g_str_has_suffix(ty, "/notesSlide")) { xmlUnlinkNode(rel); xmlFreeNode(rel); }
        g_free(ty);
      }
      GBytes *b = doc_bytes(d);
      sl_pres_add_media(p, rp, b);
      g_bytes_unref(b);
      xmlFreeDoc(d);
    }
    g_free(rp);
    if (s->notes && *s->notes) s->notes_dirty = TRUE;
    Layout *l = find_layout(x, s->layout);
    gboolean known = !l || !l->master;
    for (guint q = 0; q < x->layout_order->len && !known; q++) known = ((Layout *)x->layout_order->pdata[q])->master == l->master;
    if (!known) OD_XML_FOREACH(lid, od_xml_child(doc_root(l->master->doc), "sldLayoutIdLst")) {
      char *lr = rel_attr(lid);
      const char *lp = rel_target(l->master->rels, lr);
      g_free(lr);
      if (lp && sl_pres_media(p, lp)) g_ptr_array_add(x->layout_order, load_layout(x, lp));
    }
    if (resized(p)) sl_slide_rescale(s, p->xf_k, p->xf_dx, p->xf_dy, layers);
    s->src_part = s->part;
    s->part = NULL;
    s->dirty = TRUE;
    g_ptr_array_add(out, s);
  }
  g_hash_table_unref(layers);
  g_hash_table_unref(names_new);
  g_hash_table_unref(parts);
  g_strfreev(names);
  g_variant_unref(v);
  if (!out->len) { g_ptr_array_unref(out); return NULL; }
  return out;
}

void sl_pptx_init_run(SlPres *p, SlRun *r) {
  Pptx *x = pptx_of(p);
  r->size = 18;
  r->color = sl_rgb(0);
  g_free(r->font);
  r->font = g_strdup("Calibri");
  if (!x) return;
  Master *m = NULL;
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, x->masters);
  if (g_hash_table_iter_next(&it, &k, &v)) m = v;
  Src s = {.x = x, .master = m, .map = m ? &m->map : NULL, .theme = m ? m->theme : NULL, .is_slide = TRUE};
  TxChain ch = {0};
  ch.lists[ch.n++] = x->default_style;
  Ps ps;
  ps_resolve(&s, &ch, 0, &ps);
  run_from(r, &ps.r);
}
