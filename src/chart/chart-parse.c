#include "chart-priv.h"
#include "util.h"
#include "i18n.h"
#include <stdlib.h>
#include <string.h>

static char *val_attr(xmlNodePtr n) { return n ? od_xml_attr(n, "val") : NULL; }

static double num_attr(xmlNodePtr n, const char *name, double def) {
  char *v = n ? od_xml_attr(n, name) : NULL;
  if (!v) return def;
  char *end;
  double d = g_ascii_strtod(v, &end);
  if (end == v || !(fabs(d) < 1e150)) d = def;
  g_free(v);
  return d;
}

static int num_int(xmlNodePtr n, const char *name, int def) { return (int)CLAMP(num_attr(n, name, def), -1e9, 1e9); }

static double child_num(xmlNodePtr p, const char *name, double def) { return num_attr(od_xml_child(p, name), "val", def); }

static int child_int(xmlNodePtr p, const char *name, int def) { return num_int(od_xml_child(p, name), "val", def); }

static int child_bool(xmlNodePtr p, const char *name, int def) {
  xmlNodePtr n = od_xml_child(p, name);
  if (!n) return def;
  char *v = val_attr(n);
  int b = !v || !strcmp(v, "1") || !g_ascii_strcasecmp(v, "true") || !g_ascii_strcasecmp(v, "on");
  g_free(v);
  return b;
}

static gboolean child_is(xmlNodePtr p, const char *name, const char *value) {
  char *v = val_attr(od_xml_child(p, name));
  gboolean r = v && !strcmp(v, value);
  g_free(v);
  return r;
}

static int count_children(xmlNodePtr p, const char *name) {
  int n = 0;
  OD_XML_FOREACH(c, p) n += od_xml_is(c, name);
  return n;
}

static void to_hsl(const GdkRGBA *c, double *h, double *s, double *l) {
  double mx = MAX(c->red, MAX(c->green, c->blue)), mn = MIN(c->red, MIN(c->green, c->blue)), d = mx - mn;
  *l = (mx + mn) / 2;
  if (d <= 0) { *h = *s = 0; return; }
  *s = *l > .5 ? d / (2 - mx - mn) : d / (mx + mn);
  if (mx == c->red) *h = (c->green - c->blue) / d + (c->green < c->blue ? 6 : 0);
  else if (mx == c->green) *h = (c->blue - c->red) / d + 2;
  else *h = (c->red - c->green) / d + 4;
  *h /= 6;
}

static double hue_chan(double p, double q, double t) {
  t -= floor(t);
  if (t < 1 / 6.) return p + (q - p) * 6 * t;
  if (t < .5) return q;
  if (t < 2 / 3.) return p + (q - p) * (2 / 3. - t) * 6;
  return p;
}

static void from_hsl(GdkRGBA *c, double h, double s, double l) {
  s = CLAMP(s, 0, 1);
  l = CLAMP(l, 0, 1);
  double q = l < .5 ? l * (1 + s) : l + s - l * s, p = 2 * l - q;
  c->red = hue_chan(p, q, h + 1 / 3.);
  c->green = hue_chan(p, q, h);
  c->blue = hue_chan(p, q, h - 1 / 3.);
}

void ch_tint(GdkRGBA *c, double mod, double off) {
  double h, s, l;
  to_hsl(c, &h, &s, &l);
  from_hsl(c, h, s, l * mod + off);
}

static double lin(double c) { return c <= .04045 ? c / 12.92 : pow((c + .055) / 1.055, 2.4); }
static double unlin(double c) { return c <= .0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - .055; }

static void transforms(GdkRGBA *c, xmlNodePtr node) {
  OD_XML_FOREACH(t, node) {
    const char *n = (const char *)t->name;
    double raw = num_attr(t, "val", 0), v = raw / 100000;
    double h, s, l;
    to_hsl(c, &h, &s, &l);
    if (!strcmp(n, "alpha")) c->alpha = v;
    else if (!strcmp(n, "alphaMod")) c->alpha *= v;
    else if (!strcmp(n, "alphaOff")) c->alpha += v;
    else if (!strcmp(n, "lumMod")) from_hsl(c, h, s, l * v);
    else if (!strcmp(n, "lumOff")) from_hsl(c, h, s, l + v);
    else if (!strcmp(n, "lum")) from_hsl(c, h, s, v);
    else if (!strcmp(n, "satMod")) from_hsl(c, h, s * v, l);
    else if (!strcmp(n, "satOff")) from_hsl(c, h, s + v, l);
    else if (!strcmp(n, "sat")) from_hsl(c, h, v, l);
    else if (!strcmp(n, "hueMod")) from_hsl(c, h * v, s, l);
    else if (!strcmp(n, "hueOff")) from_hsl(c, h + raw / 21600000, s, l);
    else if (!strcmp(n, "tint") || !strcmp(n, "shade")) {
      double add = !strcmp(n, "tint") ? 1 - v : 0;
      c->red = unlin(lin(c->red) * v + add);
      c->green = unlin(lin(c->green) * v + add);
      c->blue = unlin(lin(c->blue) * v + add);
    } else if (!strcmp(n, "inv")) {
      c->red = 1 - c->red; c->green = 1 - c->green; c->blue = 1 - c->blue;
    } else if (!strcmp(n, "gray")) c->red = c->green = c->blue = .3 * c->red + .59 * c->green + .11 * c->blue;
    c->red = CLAMP(c->red, 0, 1);
    c->green = CLAMP(c->green, 0, 1);
    c->blue = CLAMP(c->blue, 0, 1);
    c->alpha = CLAMP(c->alpha, 0, 1);
  }
}

static gboolean scheme_color(const OdChart *c, const char *v, GdkRGBA *out) {
  if (!strcmp(v, "tx1") || !strcmp(v, "dk1")) *out = c->dk1;
  else if (!strcmp(v, "bg1") || !strcmp(v, "lt1")) *out = c->lt1;
  else if (!strcmp(v, "tx2") || !strcmp(v, "dk2")) *out = c->dk2;
  else if (!strcmp(v, "bg2") || !strcmp(v, "lt2")) *out = c->lt2;
  else if (g_str_has_prefix(v, "accent") && v[6] >= '1' && v[6] <= '6') *out = c->accent[v[6] - '1'];
  else if (!strcmp(v, "hlink")) gdk_rgba_parse(out, "#0563c1");
  else if (!strcmp(v, "folHlink")) gdk_rgba_parse(out, "#954f72");
  else return FALSE;
  return TRUE;
}

static gboolean hex_color(const char *v, GdkRGBA *out) {
  if (!v || strlen(v) != 6) return FALSE;
  char buf[8] = "#";
  memcpy(buf + 1, v, 7);
  return gdk_rgba_parse(out, buf);
}

static gboolean color_in(const OdChart *c, xmlNodePtr parent, GdkRGBA *out) {
  OD_XML_FOREACH(n, parent) {
    const char *name = (const char *)n->name;
    GdkRGBA col = {0, 0, 0, 1};
    char *v = val_attr(n);
    gboolean ok = TRUE;
    if (!strcmp(name, "srgbClr")) ok = hex_color(v, &col);
    else if (!strcmp(name, "schemeClr")) ok = v && scheme_color(c, v, &col);
    else if (!strcmp(name, "sysClr")) {
      char *last = od_xml_attr(n, "lastClr");
      if (!hex_color(last, &col)) col = v && !strcmp(v, "window") ? (GdkRGBA){1, 1, 1, 1} : (GdkRGBA){0, 0, 0, 1};
      g_free(last);
    } else if (!strcmp(name, "prstClr")) {
      static const char *const ab[][2] = {{"dk", "dark"}, {"lt", "light"}, {"med", "medium"}};
      char *css = g_ascii_strdown(v ? v : "black", -1);
      if (!gdk_rgba_parse(&col, css))
        for (int i = 0; i < 3; i++)
          if (g_str_has_prefix(css, ab[i][0])) {
            char *full = g_strconcat(ab[i][1], css + strlen(ab[i][0]), NULL);
            gboolean hit = gdk_rgba_parse(&col, full);
            g_free(full);
            if (hit) break;
          }
      g_free(css);
    } else if (!strcmp(name, "scrgbClr")) {
      col.red = unlin(num_attr(n, "r", 0) / 100000);
      col.green = unlin(num_attr(n, "g", 0) / 100000);
      col.blue = unlin(num_attr(n, "b", 0) / 100000);
    } else if (!strcmp(name, "hslClr"))
      from_hsl(&col, num_attr(n, "hue", 0) / 21600000, num_attr(n, "sat", 0) / 100000, num_attr(n, "lum", 0) / 100000);
    else ok = FALSE;
    g_free(v);
    if (!ok) continue;
    transforms(&col, n);
    *out = col;
    return TRUE;
  }
  return FALSE;
}

static GdkRGBA mix(GdkRGBA a, GdkRGBA b, double t) {
  return (GdkRGBA){a.red + (b.red - a.red) * t, a.green + (b.green - a.green) * t, a.blue + (b.blue - a.blue) * t,
                   a.alpha + (b.alpha - a.alpha) * t};
}

static void parse_fill(const OdChart *c, xmlNodePtr pr, ChFill *f) {
  OD_XML_FOREACH(n, pr) {
    const char *name = (const char *)n->name;
    if (!strcmp(name, "noFill")) { f->type = CH_FILL_NONE; return; }
    if (!strcmp(name, "solidFill")) {
      if (color_in(c, n, &f->c)) f->type = CH_FILL_SOLID;
      return;
    }
    if (!strcmp(name, "gradFill")) {
      OD_XML_FOREACH(gs, od_xml_child(n, "gsLst")) {
        if (f->n_stops >= CH_MAX_STOPS) break;
        if (!color_in(c, gs, &f->stops[f->n_stops].c)) continue;
        f->stops[f->n_stops++].pos = CLAMP(num_attr(gs, "pos", 0) / 100000, 0, 1);
      }
      if (!f->n_stops) return;
      f->type = CH_FILL_GRAD;
      f->c = f->stops[f->n_stops / 2].c;
      f->radial = od_xml_child(n, "path") != NULL;
      f->angle = num_attr(od_xml_child(n, "lin"), "ang", 0) / 60000;
      return;
    }
    if (!strcmp(name, "pattFill")) {
      GdkRGBA fg = c->dk1, bg = c->lt1;
      color_in(c, od_xml_child(n, "fgClr"), &fg);
      color_in(c, od_xml_child(n, "bgClr"), &bg);
      f->type = CH_FILL_SOLID;
      f->c = mix(bg, fg, .5);
      return;
    }
  }
}

static void parse_line(const OdChart *c, xmlNodePtr ln, ChLine *l) {
  if (!ln) return;
  double w = num_attr(ln, "w", 0) / 12700;
  if (w > 0) l->w = w;
  ChFill f = {0};
  parse_fill(c, ln, &f);
  if (f.type) { l->type = f.type == CH_FILL_NONE ? CH_FILL_NONE : CH_FILL_SOLID; l->c = f.c; }
  char *d = val_attr(od_xml_child(ln, "prstDash"));
  if (d) {
    l->dash = !strcmp(d, "dash") ? 1 : !strcmp(d, "sysDash") ? 5 : !strcmp(d, "dot") || !strcmp(d, "sysDot") ? 2 :
              strstr(d, "DashDot") || strstr(d, "dashDot") ? 3 : !strcmp(d, "lgDash") ? 4 : 0;
    g_free(d);
  }
}

static void parse_sp(const OdChart *c, xmlNodePtr parent, ChSp *sp) {
  xmlNodePtr pr = od_xml_child(parent, "spPr");
  if (!pr) return;
  parse_fill(c, pr, &sp->fill);
  parse_line(c, od_xml_child(pr, "ln"), &sp->line);
}

void ch_tx_init(ChTx *t) {
  memset(t, 0, sizeof *t);
  t->bold = t->italic = t->underline = -1;
}

ChTx ch_tx_merge(ChTx b, const ChTx *o) {
  if (!o) return b;
  if (o->size > 0) b.size = o->size;
  if (o->bold >= 0) b.bold = o->bold;
  if (o->italic >= 0) b.italic = o->italic;
  if (o->underline >= 0) b.underline = o->underline;
  if (o->has_color) { b.has_color = TRUE; b.color = o->color; }
  if (o->has_rot) { b.has_rot = TRUE; b.rot = o->rot; }
  if (o->font) b.font = o->font;
  return b;
}

static int flag_attr(xmlNodePtr n, const char *name) {
  char *v = od_xml_attr(n, name);
  int r = !v ? -1 : strcmp(v, "0") && strcmp(v, "false") && strcmp(v, "none");
  g_free(v);
  return r;
}

static void parse_rpr(const OdChart *c, xmlNodePtr r, ChTx *t) {
  if (!r) return;
  double sz = num_attr(r, "sz", 0) / 100;
  if (sz > 0) t->size = MIN(sz, 400);
  int f;
  if ((f = flag_attr(r, "b")) >= 0) t->bold = f;
  if ((f = flag_attr(r, "i")) >= 0) t->italic = f;
  if ((f = flag_attr(r, "u")) >= 0) t->underline = f;
  ChFill fill = {0};
  parse_fill(c, r, &fill);
  if (fill.type >= CH_FILL_SOLID) { t->has_color = TRUE; t->color = fill.c; }
  char *face = od_xml_attr(od_xml_child(r, "latin"), "typeface");
  if (face && *face)
    t->font = g_str_has_prefix(face, "+mj") ? c->major_font : *face == '+' ? c->minor_font : g_intern_string(face);
  g_free(face);
}

static void parse_body(const OdChart *c, xmlNodePtr tx, ChTx *t) {
  if (!tx) return;
  xmlNodePtr bp = od_xml_child(tx, "bodyPr");
  double rot = num_attr(bp, "rot", -60000000);
  char *vert = od_xml_attr(bp, "vert");
  if (rot > -59999999 || (vert && strcmp(vert, "horz"))) {
    t->has_rot = TRUE;
    t->rot = rot > -59999999 ? fmod(rot / 60000, 360) : 0;
    if (vert && !strcmp(vert, "vert270")) t->rot -= 90;
    else if (vert && !strcmp(vert, "vert")) t->rot += 90;
  }
  g_free(vert);
  parse_rpr(c, od_xml_child(od_xml_child(od_xml_child(tx, "p"), "pPr"), "defRPr"), t);
}

static void parse_rich(OdChart *c, xmlNodePtr rich, ChRich *out, ChTx *body) {
  if (!rich) return;
  parse_body(c, rich, body);
  int n = 0;
  OD_XML_FOREACH(p, rich) if (od_xml_is(p, "p")) n += 1 + count_children(p, "r") + count_children(p, "fld") + count_children(p, "br");
  out->runs = ch_alloc(c, n * sizeof(ChRun));
  int pi = 0;
  OD_XML_FOREACH(p, rich) {
    if (!od_xml_is(p, "p")) continue;
    ChTx ptx;
    ch_tx_init(&ptx);
    parse_rpr(c, od_xml_child(od_xml_child(p, "pPr"), "defRPr"), &ptx);
    if (pi++ && out->n) { ch_tx_init(&out->runs[out->n].tx); out->runs[out->n++].text = "\n"; }
    OD_XML_FOREACH(r, p) {
      gboolean br = od_xml_is(r, "br"), fld = od_xml_is(r, "fld");
      if (!br && !fld && !od_xml_is(r, "r")) continue;
      ChRun *run = &out->runs[out->n];
      run->tx = ptx;
      parse_rpr(c, od_xml_child(r, "rPr"), &run->tx);
      if (br) run->text = "\n";
      else {
        xmlNodePtr t = od_xml_child(r, "t");
        char *s = t ? od_xml_text(t) : NULL;
        run->text = ch_strdup(c, s ? s : "");
        g_free(s);
        if (fld) { char *ty = od_xml_attr(r, "type"); run->field = ch_strdup(c, ty ? ty : ""); g_free(ty); }
      }
      out->n++;
    }
  }
  gboolean any = FALSE;
  for (int i = 0; i < out->n; i++) any |= out->runs[i].text[0] && strcmp(out->runs[i].text, "\n");
  if (!any) out->n = 0;
}

static void parse_layout(xmlNodePtr parent, ChLayout *l) {
  l->x = l->y = l->w = l->h = NAN;
  xmlNodePtr m = od_xml_child(od_xml_child(parent, "layout"), "manualLayout");
  if (!m) return;
  l->set = TRUE;
  l->inner = child_is(m, "layoutTarget", "inner");
  l->x_edge = child_is(m, "xMode", "edge");
  l->y_edge = child_is(m, "yMode", "edge");
  l->w_edge = child_is(m, "wMode", "edge");
  l->h_edge = child_is(m, "hMode", "edge");
  l->x = CLAMP(child_num(m, "x", NAN), -10, 10);
  l->y = CLAMP(child_num(m, "y", NAN), -10, 10);
  l->w = CLAMP(child_num(m, "w", NAN), -10, 10);
  l->h = CLAMP(child_num(m, "h", NAN), -10, 10);
}

enum { MAX_POINTS = 1 << 20 };

static void fill_cache(ChData *d, xmlNodePtr cache, gboolean num) {
  OD_XML_FOREACH(p, cache) {
    if (!od_xml_is(p, "pt")) continue;
    int i = num_int(p, "idx", -1);
    if (i < 0 || i >= d->n) continue;
    xmlNodePtr vn = od_xml_child(p, "v");
    char *v = vn ? od_xml_text(vn) : NULL;
    if (!v) continue;
    g_free(d->s[i]);
    d->s[i] = v;
    char *end;
    double x = g_ascii_strtod(v, &end);
    while (g_ascii_isspace(*end)) end++;
    if (num && end != v && !*end && fabs(x) < 1e150) d->v[i] = x;
  }
}

static int cache_count(xmlNodePtr cache) {
  double n = child_num(cache, "ptCount", -1), m = 0;
  OD_XML_FOREACH(p, cache) if (od_xml_is(p, "pt")) m = MAX(m, num_attr(p, "idx", 0) + 1);
  return (int)CLAMP(MAX(n, m), 0, MAX_POINTS);
}

static ChData *parse_data(OdChart *c, xmlNodePtr src) {
  OD_XML_FOREACH(r, src) {
    const char *name = (const char *)r->name;
    gboolean num = !strcmp(name, "numRef") || !strcmp(name, "numLit"), multi = !strcmp(name, "multiLvlStrRef");
    gboolean str = !strcmp(name, "strRef") || !strcmp(name, "strLit");
    if (!strcmp(name, "v")) {
      ChData *d = ch_data_new(c, 1);
      d->s[0] = od_xml_text(r);
      return d;
    }
    if (!num && !str && !multi) continue;
    xmlNodePtr cache = g_str_has_suffix(name, "Lit") ? r : od_xml_child(r, multi ? "multiLvlStrCache" : num ? "numCache" : "strCache");
    ChData *d;
    if (multi) {
      int n = cache_count(cache), k = 0;
      OD_XML_FOREACH(l, cache) if (od_xml_is(l, "lvl")) n = MAX(n, cache_count(l));
      d = ch_data_new(c, n);
      int levels = count_children(cache, "lvl");
      if (levels > 1) d->outer = g_new0(ChLevel, levels - 1);
      OD_XML_FOREACH(l, cache) {
        if (!od_xml_is(l, "lvl")) continue;
        if (k++ == 0) { fill_cache(d, l, FALSE); continue; }
        ChLevel *lv = &d->outer[d->n_outer++];
        lv->n = n;
        lv->s = g_new0(char *, n + 1);
        OD_XML_FOREACH(p, l) {
          int i = num_int(p, "idx", -1);
          if (!od_xml_is(p, "pt") || i < 0 || i >= n || lv->s[i]) continue;
          lv->s[i] = od_xml_text(od_xml_child(p, "v"));
        }
      }
    } else {
      d = ch_data_new(c, cache_count(cache));
      fill_cache(d, cache, num);
      xmlNodePtr fc = od_xml_child(cache, "formatCode");
      if (fc) d->fmt = od_xml_text(fc);
    }
    d->num = num;
    xmlNodePtr f = od_xml_child(r, "f");
    if (f) d->ref = od_xml_text(f);
    return d;
  }
  return NULL;
}

static void parse_title(OdChart *c, xmlNodePtr t, ChTitle *out) {
  ch_tx_init(&out->tx);
  if (!t) return;
  out->present = TRUE;
  out->overlay = child_bool(t, "overlay", FALSE);
  parse_layout(t, &out->layout);
  parse_sp(c, t, &out->sp);
  parse_body(c, od_xml_child(t, "txPr"), &out->tx);
  xmlNodePtr tx = od_xml_child(t, "tx");
  xmlNodePtr rich = od_xml_child(tx, "rich");
  if (rich) parse_rich(c, rich, &out->rich, &out->tx);
  else if (tx) out->data = parse_data(c, tx);
  out->has_text = out->rich.n || out->data;
}

static ChLblPos parse_lblpos(xmlNodePtr p) {
  static const struct { const char *n; ChLblPos p; } map[] = {
    {"ctr", CH_LP_CTR}, {"inEnd", CH_LP_IN_END}, {"inBase", CH_LP_IN_BASE}, {"outEnd", CH_LP_OUT_END}, {"t", CH_LP_T},
    {"b", CH_LP_B}, {"l", CH_LP_L}, {"r", CH_LP_R}, {"bestFit", CH_LP_BEST}};
  char *v = val_attr(od_xml_child(p, "dLblPos"));
  ChLblPos r = CH_LP_AUTO;
  for (guint i = 0; v && i < G_N_ELEMENTS(map); i++) if (!strcmp(v, map[i].n)) r = map[i].p;
  g_free(v);
  return r;
}

static void parse_dlbl_common(OdChart *c, xmlNodePtr n, ChDLbls *l) {
  ch_tx_init(&l->tx);
  l->present = TRUE;
  l->deleted = child_bool(n, "delete", FALSE);
  l->val = child_bool(n, "showVal", -1);
  l->cat = child_bool(n, "showCatName", -1);
  l->ser = child_bool(n, "showSerName", -1);
  l->pct = child_bool(n, "showPercent", -1);
  l->bubble = child_bool(n, "showBubbleSize", -1);
  l->key = child_bool(n, "showLegendKey", -1);
  l->leader = child_bool(n, "showLeaderLines", -1);
  l->pos = parse_lblpos(n);
  xmlNodePtr sep = od_xml_child(n, "separator"), nf = od_xml_child(n, "numFmt");
  if (sep) { char *s = od_xml_text(sep); l->sep = ch_strdup(c, s); g_free(s); }
  if (nf && num_attr(nf, "sourceLinked", 0) == 0) { char *s = od_xml_attr(nf, "formatCode"); l->fmt = ch_strdup(c, s); g_free(s); }
  parse_sp(c, n, &l->sp);
  parse_body(c, od_xml_child(n, "txPr"), &l->tx);
}

static void parse_dlbls(OdChart *c, xmlNodePtr n, ChDLbls *l) {
  ch_tx_init(&l->tx);
  l->val = l->cat = l->ser = l->pct = l->bubble = l->key = l->leader = -1;
  if (!n) return;
  parse_dlbl_common(c, n, l);
  l->pts = ch_alloc(c, count_children(n, "dLbl") * sizeof(ChDLbls));
  OD_XML_FOREACH(p, n) {
    if (!od_xml_is(p, "dLbl")) continue;
    ChDLbls *q = &l->pts[l->n_pts++];
    parse_dlbl_common(c, p, q);
    q->idx = child_int(p, "idx", 0);
    parse_layout(p, &q->layout);
    parse_rich(c, od_xml_child(od_xml_child(p, "tx"), "rich"), &q->rich, &q->tx);
  }
}

static gboolean parse_marker(OdChart *c, xmlNodePtr n, ChMarker *m) {
  if (!n) return FALSE;
  static const char *const names[] = {"auto", "none", "circle", "square", "diamond", "triangle", "x", "star", "plus", "dot", "dash"};
  char *v = val_attr(od_xml_child(n, "symbol"));
  for (guint i = 0; v && i < G_N_ELEMENTS(names); i++) if (!strcmp(v, names[i])) m->sym = (ChSymbol)i;
  if (v && !strcmp(v, "picture")) m->sym = CH_SYM_SQUARE;
  g_free(v);
  m->size = CLAMP(child_num(n, "size", 0), 0, 72);
  parse_sp(c, n, &m->sp);
  return TRUE;
}

static void parse_errbars(OdChart *c, xmlNodePtr n, ChErr *e) {
  e->present = TRUE;
  e->x_dir = child_is(n, "errDir", "x");
  e->plus = !child_is(n, "errBarType", "minus");
  e->minus = !child_is(n, "errBarType", "plus");
  e->no_cap = child_bool(n, "noEndCap", FALSE);
  e->type = child_is(n, "errValType", "percentage") ? CH_ERR_PERCENT : child_is(n, "errValType", "stdDev") ? CH_ERR_STDDEV :
            child_is(n, "errValType", "stdErr") ? CH_ERR_STDERR : child_is(n, "errValType", "cust") ? CH_ERR_CUSTOM : CH_ERR_FIXED;
  e->val = child_num(n, "val", 0);
  e->p = parse_data(c, od_xml_child(n, "plus"));
  e->m = parse_data(c, od_xml_child(n, "minus"));
  parse_sp(c, n, &e->sp);
}

static ChSer *parse_ser(OdChart *c, xmlNodePtr n) {
  ChSer *s = ch_alloc(c, sizeof *s);
  s->idx = child_int(n, "idx", 0);
  s->order = child_int(n, "order", s->idx);
  s->name = parse_data(c, od_xml_child(n, "tx"));
  xmlNodePtr x = od_xml_child(n, "xVal"), y = od_xml_child(n, "yVal");
  s->cat = parse_data(c, x ? x : od_xml_child(n, "cat"));
  s->val = parse_data(c, y ? y : od_xml_child(n, "val"));
  s->size = parse_data(c, od_xml_child(n, "bubbleSize"));
  parse_sp(c, n, &s->sp);
  parse_marker(c, od_xml_child(n, "marker"), &s->marker);
  s->smooth = child_bool(n, "smooth", -1);
  s->invert_neg = child_bool(n, "invertIfNegative", FALSE);
  s->explosion = child_num(n, "explosion", 0);
  parse_dlbls(c, od_xml_child(n, "dLbls"), &s->lbl);
  s->pts = ch_alloc(c, count_children(n, "dPt") * sizeof(ChPoint));
  s->trends = ch_alloc(c, count_children(n, "trendline") * sizeof(ChTrend));
  OD_XML_FOREACH(p, n) {
    if (od_xml_is(p, "dPt")) {
      ChPoint *q = &s->pts[s->n_pts++];
      q->idx = child_int(p, "idx", 0);
      q->explosion = child_num(p, "explosion", -1);
      parse_sp(c, p, &q->sp);
      q->has_marker = parse_marker(c, od_xml_child(p, "marker"), &q->marker);
    } else if (od_xml_is(p, "trendline")) {
      static const char *const names[] = {"linear", "exp", "log", "power", "poly", "movingAvg"};
      ChTrend *t = &s->trends[s->n_trends++];
      for (guint i = 0; i < G_N_ELEMENTS(names); i++) if (child_is(p, "trendlineType", names[i])) t->type = (ChTrendType)i;
      t->order = (int)CLAMP(child_int(p, "order", 2), 1, 6);
      t->period = MAX(child_int(p, "period", 2), 2);
      t->fwd = child_num(p, "forward", 0);
      t->back = child_num(p, "backward", 0);
      xmlNodePtr nm = od_xml_child(p, "name");
      if (nm) { char *v = od_xml_text(nm); t->name = ch_strdup(c, v); g_free(v); }
      parse_sp(c, p, &t->sp);
    } else if (od_xml_is(p, "errBars")) parse_errbars(c, p, &s->err[s->err[0].present]);
  }
  xmlNodePtr dr = od_xml_find(od_xml_child(n, "extLst"), "datalabelsRange");
  if (dr) {
    xmlNodePtr cache = od_xml_child(dr, "dlblRangeCache");
    s->lblrange = ch_data_new(c, cache_count(cache));
    fill_cache(s->lblrange, cache, FALSE);
    xmlNodePtr f = od_xml_child(dr, "f");
    if (f) s->lblrange->ref = od_xml_text(f);
  }
  return s;
}

static int ser_cmp(gconstpointer a, gconstpointer b) {
  const ChSer *x = *(ChSer *const *)a, *y = *(ChSer *const *)b;
  return x->order - y->order;
}

static ChGroup *parse_group(OdChart *c, xmlNodePtr n) {
  static const struct { const char *name; ChType t; } map[] = {
    {"barChart", CH_BAR}, {"bar3DChart", CH_BAR}, {"lineChart", CH_LINE}, {"line3DChart", CH_LINE}, {"stockChart", CH_LINE},
    {"areaChart", CH_AREA}, {"area3DChart", CH_AREA}, {"pieChart", CH_PIE}, {"pie3DChart", CH_PIE}, {"ofPieChart", CH_PIE},
    {"doughnutChart", CH_DOUGHNUT}, {"scatterChart", CH_SCATTER}, {"bubbleChart", CH_BUBBLE}, {"radarChart", CH_RADAR},
    {"surfaceChart", CH_LINE}, {"surface3DChart", CH_LINE}};
  int k = -1;
  for (guint i = 0; i < G_N_ELEMENTS(map); i++) if (od_xml_is(n, map[i].name)) k = i;
  if (k < 0) return NULL;
  ChGroup *g = ch_alloc(c, sizeof *g);
  g->type = map[k].t;
  gboolean is3d = strstr(map[k].name, "3D") != NULL;
  g->horizontal = child_is(n, "barDir", "bar");
  g->grouping = child_is(n, "grouping", "stacked") ? CH_GROUP_STACKED : child_is(n, "grouping", "percentStacked") ? CH_GROUP_PERCENT : CH_GROUP_STD;
  g->vary = child_bool(n, "varyColors", -1);
  g->gap = CLAMP(child_num(n, "gapWidth", 150), 0, 500) / 100;
  g->overlap = is3d ? 0 : CLAMP(child_num(n, "overlap", 0), -100, 100) / 100;
  g->hole = CLAMP(child_num(n, "holeSize", 50), 1, 90) / 100;
  g->first_angle = child_num(n, "firstSliceAng", 0);
  g->bubble_scale = CLAMP(child_num(n, "bubbleScale", 100), 0, 300) / 100;
  g->bubble_neg = child_bool(n, "showNegBubbles", FALSE);
  g->size_width = child_is(n, "sizeRepresents", "w");
  g->markers = child_bool(n, "marker", FALSE);
  g->smooth_all = FALSE;
  if (g->type == CH_SCATTER) {
    char *st = val_attr(od_xml_child(n, "scatterStyle"));
    g->markers = TRUE;
    g->scatter_line = !st || strcmp(st, "marker") != 0;
    if (st && !strcmp(st, "none")) g->scatter_line = g->markers = FALSE;
    g_free(st);
  }
  if (g->type == CH_RADAR) {
    g->filled = child_is(n, "radarStyle", "filled");
    g->markers = child_is(n, "radarStyle", "marker");
  }
  g->has_hilow = od_xml_child(n, "hiLowLines") != NULL;
  g->has_drop = od_xml_child(n, "dropLines") != NULL;
  g->has_serlines = od_xml_child(n, "serLines") != NULL;
  ChSp sp = {0};
  parse_sp(c, od_xml_child(n, "hiLowLines"), &sp);
  g->hilow = sp.line;
  memset(&sp, 0, sizeof sp);
  parse_sp(c, od_xml_child(n, "dropLines"), &sp);
  g->drop = sp.line;
  memset(&sp, 0, sizeof sp);
  parse_sp(c, od_xml_child(n, "serLines"), &sp);
  g->serlines = sp.line;
  xmlNodePtr ud = od_xml_child(n, "upDownBars");
  if (ud) {
    g->has_updown = TRUE;
    g->updown_gap = child_num(ud, "gapWidth", 150) / 100;
    parse_sp(c, od_xml_child(ud, "upBars"), &g->up);
    parse_sp(c, od_xml_child(ud, "downBars"), &g->down);
  }
  parse_dlbls(c, od_xml_child(n, "dLbls"), &g->lbl);
  g->ser = ch_alloc(c, count_children(n, "ser") * sizeof(ChSer *));
  OD_XML_FOREACH(s, n) if (od_xml_is(s, "ser")) g->ser[g->n_ser++] = parse_ser(c, s);
  if (od_xml_is(n, "stockChart"))
    for (int i = 0; i < g->n_ser; i++) if (!g->ser[i]->sp.line.type) g->ser[i]->sp.line.type = CH_FILL_NONE;
  if (g->n_ser > 1) qsort(g->ser, g->n_ser, sizeof *g->ser, ser_cmp);
  int a = 0;
  OD_XML_FOREACH(x, n) {
    if (!od_xml_is(x, "axId") || a >= 3) continue;
    char *v = val_attr(x);
    g->ax_id[a++] = ch_strdup(c, v ? v : "");
    g_free(v);
  }
  return g;
}

static int time_unit(xmlNodePtr n, const char *name) {
  char *v = val_attr(od_xml_child(n, name));
  int r = !v ? -1 : !strcmp(v, "years") ? 2 : !strcmp(v, "months") ? 1 : 0;
  g_free(v);
  return r;
}

static int tick_mark(xmlNodePtr n, const char *name, int def) {
  char *v = val_attr(od_xml_child(n, name));
  int r = !v ? def : !strcmp(v, "out") ? 1 : !strcmp(v, "in") ? 2 : !strcmp(v, "cross") ? 3 : 0;
  g_free(v);
  return r;
}

static ChAxis *parse_axis(OdChart *c, xmlNodePtr n) {
  ChAxis *a = ch_alloc(c, sizeof *a);
  a->kind = od_xml_is(n, "valAx") ? CH_AX_VAL : od_xml_is(n, "dateAx") ? CH_AX_DATE : CH_AX_CAT;
  char *v = val_attr(od_xml_child(n, "axId"));
  a->id = ch_strdup(c, v ? v : "");
  g_free(v);
  v = val_attr(od_xml_child(n, "crossAx"));
  a->cross_id = ch_strdup(c, v ? v : "");
  g_free(v);
  v = val_attr(od_xml_child(n, "axPos"));
  a->pos = v ? v[0] : a->kind == CH_AX_VAL ? 'l' : 'b';
  g_free(v);
  a->deleted = child_bool(n, "delete", FALSE);
  xmlNodePtr sc = od_xml_child(n, "scaling");
  a->reversed = child_is(sc, "orientation", "maxMin");
  a->min = child_num(sc, "min", NAN);
  a->max = child_num(sc, "max", NAN);
  a->log_base = child_num(sc, "logBase", 0);
  if (a->log_base < 2) a->log_base = 0;
  a->major = MAX(child_num(n, "majorUnit", 0), 0);
  a->minor = MAX(child_num(n, "minorUnit", 0), 0);
  a->major_tu = time_unit(n, "majorTimeUnit");
  a->minor_tu = time_unit(n, "minorTimeUnit");
  a->base_tu = time_unit(n, "baseTimeUnit");
  a->major_tick = tick_mark(n, "majorTickMark", 1);
  a->minor_tick = tick_mark(n, "minorTickMark", 0);
  a->lblpos = child_is(n, "tickLblPos", "low") ? CH_TL_LOW : child_is(n, "tickLblPos", "high") ? CH_TL_HIGH :
              child_is(n, "tickLblPos", "none") ? CH_TL_NONE : CH_TL_NEXT;
  a->crosses = child_is(n, "crosses", "max") ? CH_CR_MAX : child_is(n, "crosses", "min") ? CH_CR_MIN : CH_CR_AUTO;
  if (od_xml_child(n, "crossesAt")) { a->crosses = CH_CR_AT; a->crosses_at = child_num(n, "crossesAt", 0); }
  a->between = !child_is(n, "crossBetween", "midCat");
  ChSp sp = {0};
  xmlNodePtr g = od_xml_child(n, "majorGridlines");
  a->has_major_grid = g != NULL;
  parse_sp(c, g, &sp);
  a->major_grid = sp.line;
  memset(&sp, 0, sizeof sp);
  g = od_xml_child(n, "minorGridlines");
  a->has_minor_grid = g != NULL;
  parse_sp(c, g, &sp);
  a->minor_grid = sp.line;
  parse_title(c, od_xml_child(n, "title"), &a->title);
  xmlNodePtr nf = od_xml_child(n, "numFmt");
  if (nf) {
    v = od_xml_attr(nf, "formatCode");
    a->fmt = ch_strdup(c, v);
    g_free(v);
    v = od_xml_attr(nf, "sourceLinked");
    a->linked = v && (!strcmp(v, "1") || !strcmp(v, "true"));
    g_free(v);
  } else a->linked = TRUE;
  a->lbl_skip = MAX(child_int(n, "tickLblSkip", 0), 0);
  a->mark_skip = MAX(child_int(n, "tickMarkSkip", 0), 0);
  a->unit = 1;
  xmlNodePtr du = od_xml_child(n, "dispUnits");
  if (du) {
    static const struct { const char *n; double f; const char *l; } units[] = {
      {"hundreds", 1e2, N_("Сотни")}, {"thousands", 1e3, N_("Тысячи")}, {"tenThousands", 1e4, N_("Десятки тысяч")},
      {"hundredThousands", 1e5, N_("Сотни тысяч")}, {"millions", 1e6, N_("Миллионы")}, {"tenMillions", 1e7, N_("Десятки миллионов")},
      {"hundredMillions", 1e8, N_("Сотни миллионов")}, {"billions", 1e9, N_("Миллиарды")}, {"trillions", 1e12, N_("Триллионы")}};
    a->unit = child_num(du, "custUnit", 1);
    for (guint i = 0; i < G_N_ELEMENTS(units); i++)
      if (child_is(du, "builtInUnit", units[i].n)) { a->unit = units[i].f; a->unit_label = _(units[i].l); }
    if (a->unit <= 0) a->unit = 1;
    if (!od_xml_child(du, "dispUnitsLbl")) a->unit_label = NULL;
  }
  parse_sp(c, n, &a->sp);
  ch_tx_init(&a->tx);
  parse_body(c, od_xml_child(n, "txPr"), &a->tx);
  return a;
}

static ChAxis *axis_by_id(const OdChart *c, const char *id) {
  for (int i = 0; id && i < c->n_axes; i++) if (!strcmp(c->axes[i]->id, id)) return c->axes[i];
  return NULL;
}

static ChAxis *fake_axis(OdChart *c, int kind, char pos) {
  ChAxis *a = ch_alloc(c, sizeof *a);
  a->kind = kind;
  a->pos = pos;
  a->id = a->cross_id = ch_strdup(c, "");
  a->deleted = TRUE;
  a->between = TRUE;
  a->min = a->max = NAN;
  a->base_tu = a->major_tu = a->minor_tu = -1;
  a->unit = 1;
  ch_tx_init(&a->tx);
  ch_tx_init(&a->title.tx);
  return a;
}

static void link_axes(OdChart *c) {
  for (int i = 0; i < c->n_groups; i++) {
    ChGroup *g = c->groups[i];
    if (g->type == CH_PIE || g->type == CH_DOUGHNUT) continue;
    ChAxis *a = axis_by_id(c, g->ax_id[0]), *b = axis_by_id(c, g->ax_id[1]);
    if (a == b) b = NULL;
    gboolean xy = g->type == CH_SCATTER || g->type == CH_BUBBLE;
    if (xy) {
      gboolean av = a && (a->pos == 'l' || a->pos == 'r'), bh = b && (b->pos == 't' || b->pos == 'b');
      if (av && bh) { ChAxis *t = a; a = b; b = t; }
    } else if (a && a->kind == CH_AX_VAL && (!b || b->kind != CH_AX_VAL)) { ChAxis *t = a; a = b; b = t; }
    g->x = a ? a : fake_axis(c, xy ? CH_AX_VAL : CH_AX_CAT, 'b');
    g->y = b ? b : fake_axis(c, CH_AX_VAL, 'l');
    g->x->cross = g->y;
    g->y->cross = g->x;
    g->x->used = g->y->used = TRUE;
    g->x->horiz = TRUE;
    g->y->horiz = FALSE;
    if (g->type == CH_BAR) g->y->between = TRUE;
  }
  for (int i = 0; i < c->n_groups; i++) {
    ChGroup *g = c->groups[i];
    if (g->type != CH_BAR || !g->horizontal) continue;
    g->x->horiz = FALSE;
    g->y->horiz = TRUE;
  }
}

static void splice_alternates(xmlNodePtr n) {
  for (xmlNodePtr next; n; n = next) {
    next = n->next;
    if (n->type != XML_ELEMENT_NODE) continue;
    if (!od_xml_is(n, "AlternateContent")) { splice_alternates(n->children); continue; }
    xmlNodePtr pick = NULL;
    OD_XML_FOREACH(b, n) {
      char *req = od_xml_attr(b, "Requires");
      if (od_xml_is(b, "Choice") && !pick && req && (!strcmp(req, "c14") || !strcmp(req, "a14") || !strncmp(req, "c16", 3) || !strcmp(req, "c15"))) pick = b;
      else if (od_xml_is(b, "Fallback") && !pick) pick = b;
      g_free(req);
    }
    if (pick) splice_alternates(pick->children);
    while (pick && pick->children) {
      xmlNodePtr k = pick->children;
      xmlUnlinkNode(k);
      xmlAddPrevSibling(n, k);
    }
    xmlUnlinkNode(n);
    xmlFreeNode(n);
  }
}

static void init_defaults(OdChart *c) {
  ch_tx_init(&c->tx);
  ch_tx_init(&c->legend_tx);
  ch_tx_init(&c->title.tx);
  c->tx.bold = c->tx.italic = c->tx.underline = 0;
  c->tx.font = c->minor_font;
  c->tx.has_color = TRUE;
  c->tx.color = c->dk1;
  c->style = 2;
  c->plot_layout.x = NAN;
}

gboolean ch_parse(OdChart *c, xmlNodePtr root, GError **error) {
  splice_alternates(root->children);
  init_defaults(c);
  c->date1904 = child_bool(root, "date1904", FALSE);
  c->rounded = child_bool(root, "roundedCorners", FALSE);
  int st = child_int(root, "style", 2);
  if (st > 100) st -= 100;
  c->style = CLAMP(st, 1, 48);
  if (c->style > 40) c->tx.color = c->lt1;
  parse_sp(c, root, &c->sp);
  ChTx t;
  ch_tx_init(&t);
  parse_body(c, od_xml_child(root, "txPr"), &t);
  c->tx = ch_tx_merge(c->tx, &t);
  c->tx.has_rot = FALSE;
  xmlNodePtr ch = od_xml_child(root, "chart"), pa = od_xml_child(ch, "plotArea");
  if (!pa) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В диаграмме нет области построения"));
    return FALSE;
  }
  c->auto_title_deleted = child_bool(ch, "autoTitleDeleted", FALSE);
  parse_title(c, od_xml_child(ch, "title"), &c->title);
  c->blanks = child_is(ch, "dispBlanksAs", "zero") ? CH_BLANK_ZERO : child_is(ch, "dispBlanksAs", "span") ? CH_BLANK_SPAN : CH_BLANK_GAP;
  parse_layout(pa, &c->plot_layout);
  parse_sp(c, pa, &c->plot_sp);
  int n = 0;
  OD_XML_FOREACH(x, pa) n++;
  c->groups = ch_alloc(c, n * sizeof(ChGroup *));
  c->axes = ch_alloc(c, n * sizeof(ChAxis *));
  OD_XML_FOREACH(x, pa) {
    if (od_xml_is(x, "catAx") || od_xml_is(x, "valAx") || od_xml_is(x, "dateAx") || od_xml_is(x, "serAx"))
      c->axes[c->n_axes++] = parse_axis(c, x);
    else {
      ChGroup *g = parse_group(c, x);
      if (g) c->groups[c->n_groups++] = g;
    }
  }
  link_axes(c);
  xmlNodePtr lg = od_xml_child(ch, "legend");
  if (lg) {
    c->has_legend = TRUE;
    char *p = val_attr(od_xml_child(lg, "legendPos"));
    c->legend_pos = !p ? 'r' : !strcmp(p, "tr") ? 'c' : p[0];
    g_free(p);
    c->legend_overlay = child_bool(lg, "overlay", FALSE);
    parse_layout(lg, &c->legend_layout);
    parse_sp(c, lg, &c->legend_sp);
    parse_body(c, od_xml_child(lg, "txPr"), &c->legend_tx);
    c->leg_entries = ch_alloc(c, count_children(lg, "legendEntry") * sizeof(ChLegEntry));
    OD_XML_FOREACH(e, lg) {
      if (!od_xml_is(e, "legendEntry")) continue;
      ChLegEntry *le = &c->leg_entries[c->n_leg_entries++];
      le->idx = child_int(e, "idx", -1);
      le->deleted = child_bool(e, "delete", FALSE);
      ch_tx_init(&le->tx);
      parse_body(c, od_xml_child(e, "txPr"), &le->tx);
    }
  }
  return TRUE;
}

static void cx_level(ChData *d, xmlNodePtr lvl, char **out, gboolean num) {
  OD_XML_FOREACH(p, lvl) {
    int i = num_int(p, "idx", -1);
    if (!od_xml_is(p, "pt") || i < 0 || i >= d->n || out[i]) continue;
    out[i] = od_xml_text(p);
    if (num && out[i]) { double v = g_ascii_strtod(out[i], NULL); d->v[i] = fabs(v) < 1e150 ? v : NAN; }
  }
}

static ChData *cx_data(OdChart *c, xmlNodePtr data, gboolean num, const char *type) {
  OD_XML_FOREACH(dim, data) {
    if (!od_xml_is(dim, num ? "numDim" : "strDim")) continue;
    char *t = od_xml_attr(dim, "type");
    gboolean skip = type ? g_strcmp0(t, type) != 0 : !g_strcmp0(t, "colorStr") || !g_strcmp0(t, "entityId") || !g_strcmp0(t, "x") || !g_strcmp0(t, "y");
    g_free(t);
    if (skip) continue;
    int n = 0, levels = 0;
    OD_XML_FOREACH(l, dim) if (od_xml_is(l, "lvl")) { n = MAX(n, (int)CLAMP(num_attr(l, "ptCount", 0), 0, MAX_POINTS)); levels++; }
    levels = MIN(levels, 8);
    ChData *d = ch_data_new(c, n);
    d->num = num;
    d->flat = TRUE;
    if (levels > 1) d->outer = g_new0(ChLevel, levels - 1);
    int k = 0;
    OD_XML_FOREACH(l, dim) {
      if (!od_xml_is(l, "lvl") || k >= levels) continue;
      if (k++ == 0) { d->fmt = od_xml_attr(l, "formatCode"); cx_level(d, l, d->s, num); continue; }
      ChLevel *lv = &d->outer[d->n_outer++];
      lv->n = n;
      lv->s = g_new0(char *, n + 1);
      cx_level(d, l, lv->s, FALSE);
    }
    xmlNodePtr f = od_xml_child(dim, "f");
    if (f) {
      d->ref = od_xml_text(f);
      char *dir = od_xml_attr(f, "dir");
      d->by_row = !g_strcmp0(dir, "row");
      g_free(dir);
    }
    return d;
  }
  return NULL;
}

static ChData *cx_text(OdChart *c, xmlNodePtr tx) {
  xmlNodePtr td = od_xml_child(tx, "txData"), f = od_xml_child(td, "f"), v = od_xml_child(td, "v");
  if (!f && !v) return NULL;
  ChData *d = ch_data_new(c, 1);
  if (f) d->ref = od_xml_text(f);
  if (v) d->s[0] = od_xml_text(v);
  return d;
}

static void cx_title(OdChart *c, xmlNodePtr t, ChTitle *out) {
  ch_tx_init(&out->tx);
  if (!t) return;
  out->present = TRUE;
  out->overlay = num_attr(t, "overlay", 0) != 0;
  out->layout.x = out->layout.y = out->layout.w = out->layout.h = NAN;
  parse_sp(c, t, &out->sp);
  xmlNodePtr tx = od_xml_child(t, "tx"), rich = od_xml_child(tx, "rich"), body = od_xml_child(t, "txPr");
  out->data = cx_text(c, tx);
  if (rich) parse_rich(c, rich, &out->rich, &out->tx);
  else if (body) {
    ChRich own = {0};
    parse_rich(c, body, &own, &out->tx);
    if (own.n) out->tx = ch_tx_merge(out->tx, &own.runs[0].tx);
    if (!out->data || !out->data->s[0]) out->rich = own;
  }
  out->has_text = out->rich.n || (out->data && (out->data->s[0] || out->data->ref));
}

static void cx_label(OdChart *c, xmlNodePtr n, ChDLbls *l, const ChDLbls *base) {
  static const struct { const char *n; ChLblPos p; } map[] = {{"ctr", CH_LP_CTR}, {"inEnd", CH_LP_IN_END}, {"inBase", CH_LP_IN_BASE},
    {"outEnd", CH_LP_OUT_END}, {"t", CH_LP_T}, {"b", CH_LP_B}, {"l", CH_LP_L}, {"r", CH_LP_R}, {"bestFit", CH_LP_BEST}};
  ch_tx_init(&l->tx);
  l->present = TRUE;
  l->pct = l->bubble = l->key = l->leader = -1;
  l->val = l->cat = l->ser = -1;
  xmlNodePtr v = od_xml_child(n, "visibility"), sep = od_xml_child(n, "separator"), nf = od_xml_child(n, "numFmt");
  if (v || !base) {
    l->val = (int)num_attr(v, "value", base ? -1 : 1);
    l->cat = (int)num_attr(v, "categoryName", base ? -1 : 0);
    l->ser = (int)num_attr(v, "seriesName", base ? -1 : 0);
  }
  char *pos = od_xml_attr(n, "pos");
  for (guint i = 0; pos && i < G_N_ELEMENTS(map); i++) if (!strcmp(pos, map[i].n)) l->pos = map[i].p;
  g_free(pos);
  if (sep) { char *s = od_xml_text(sep); l->sep = ch_strdup(c, s); g_free(s); } else if (!base) l->sep = ", ";
  if (nf && num_attr(nf, "sourceLinked", 0) == 0) { char *s = od_xml_attr(nf, "formatCode"); l->fmt = ch_strdup(c, s); g_free(s); }
  parse_sp(c, n, &l->sp);
  parse_body(c, od_xml_child(n, "txPr"), &l->tx);
}

static void cx_labels(OdChart *c, xmlNodePtr n, ChDLbls *l) {
  ch_tx_init(&l->tx);
  l->val = l->cat = l->ser = l->pct = l->bubble = l->key = l->leader = -1;
  if (!n) return;
  cx_label(c, n, l, NULL);
  l->pts = ch_alloc(c, (count_children(n, "dataLabel") + count_children(n, "dataLabelHidden")) * sizeof(ChDLbls));
  OD_XML_FOREACH(p, n) {
    gboolean hid = od_xml_is(p, "dataLabelHidden");
    if (!hid && !od_xml_is(p, "dataLabel")) continue;
    ChDLbls *q = &l->pts[l->n_pts++];
    cx_label(c, p, q, l);
    q->idx = num_int(p, "idx", -1);
    q->deleted = hid;
  }
}

static double cx_num(xmlNodePtr n, const char *name, double def) {
  char *s = od_xml_attr(n, name), *end = NULL;
  double v = s ? g_ascii_strtod(s, &end) : def;
  if (s && end == s) v = def;
  g_free(s);
  return isfinite(v) ? v : def;
}

static int cx_tick(xmlNodePtr n) {
  char *s = n ? od_xml_attr(n, "type") : NULL;
  int r = !s || !strcmp(s, "none") ? 0 : !strcmp(s, "out") ? 1 : !strcmp(s, "in") ? 2 : 3;
  g_free(s);
  return r;
}

static ChAxis *cx_axis(OdChart *c, xmlNodePtr n, int kind) {
  ChAxis *a = fake_axis(c, kind, kind == CH_AX_CAT ? 'b' : 'l');
  a->linked = TRUE;
  a->deleted = n && num_attr(n, "hidden", 0) != 0;
  if (!n) { a->has_major_grid = kind == CH_AX_VAL; return a; }
  xmlNodePtr sc = od_xml_child(n, "valScaling"), g = od_xml_child(n, "majorGridlines"), mg = od_xml_child(n, "minorGridlines"), nf = od_xml_child(n, "numFmt");
  if (sc) {
    a->min = cx_num(sc, "min", NAN);
    a->max = cx_num(sc, "max", NAN);
    a->major = MAX(cx_num(sc, "majorUnit", 0), 0);
    a->minor = MAX(cx_num(sc, "minorUnit", 0), 0);
  }
  ChSp sp = {0};
  if ((a->has_major_grid = g != NULL)) { parse_sp(c, g, &sp); a->major_grid = sp.line; }
  sp = (ChSp){0};
  if ((a->has_minor_grid = mg != NULL)) { parse_sp(c, mg, &sp); a->minor_grid = sp.line; }
  a->major_tick = cx_tick(od_xml_child(n, "majorTickMarks"));
  a->minor_tick = cx_tick(od_xml_child(n, "minorTickMarks"));
  if (!od_xml_child(n, "tickLabels")) a->lblpos = CH_TL_NONE;
  if (nf) { char *s = od_xml_attr(nf, "formatCode"); a->fmt = ch_strdup(c, s); a->linked = num_attr(nf, "sourceLinked", 0) != 0; g_free(s); }
  parse_sp(c, n, &a->sp);
  parse_body(c, od_xml_child(n, "txPr"), &a->tx);
  cx_title(c, od_xml_child(n, "title"), &a->title);
  if (a->title.present && a->title.tx.bold < 0) a->title.tx.bold = 0;
  return a;
}

static gboolean cx_flag(xmlNodePtr vis, const char *name, gboolean def) {
  char *s = vis ? od_xml_attr(vis, name) : NULL;
  gboolean r = s ? !strcmp(s, "1") || !strcmp(s, "true") : def;
  g_free(s);
  return r;
}

static void cx_colours(OdChart *c, xmlNodePtr ser) {
  ChCx *x = c->cx;
  xmlNodePtr vc = od_xml_child(ser, "valueColors"), vp = od_xml_child(ser, "valueColorPositions");
  const char *names[] = {"minColor", "midColor", "maxColor"}, *pn[] = {"min", "mid", "max"};
  gboolean mid = od_xml_child(vc, "midColor") || (int)num_attr(vp, "count", 2) == 3;
  x->n_col = 0;
  for (int i = 0; i < 3; i++) {
    if (i == 1 && !mid) continue;
    GdkRGBA col = c->accent[0];
    if (i < 2) ch_tint(&col, i ? .6 : .25, i ? .4 : .75);
    xmlNodePtr k = od_xml_child(vc, names[i]), p = od_xml_child(vp, pn[i]);
    for (xmlNodePtr q = k ? k->children : NULL; q; q = q->next) if (q->type == XML_ELEMENT_NODE) { color_in(c, k, &col); break; }
    col.alpha = 1;
    x->pos[x->n_col] = NAN;
    OD_XML_FOREACH(q, p) if (od_xml_is(q, "number")) x->pos[x->n_col] = cx_num(q, "val", NAN);
    x->col[x->n_col++] = col;
  }
}

static ChCxSer *cx_series(OdChart *c, xmlNodePtr n, xmlNodePtr datas) {
  ChCxSer *s = ch_alloc(c, sizeof *s);
  xmlNodePtr data = NULL, lp = od_xml_child(n, "layoutPr"), vis = od_xml_child(lp, "visibility"), bin = od_xml_child(lp, "binning");
  char *did = val_attr(od_xml_child(n, "dataId"));
  OD_XML_FOREACH(d, datas) {
    char *id = od_xml_attr(d, "id");
    if (od_xml_is(d, "data") && (!data || !g_strcmp0(id, did))) data = d;
    g_free(id);
  }
  g_free(did);
  s->cat = cx_data(c, data, FALSE, NULL);
  if (!s->cat) s->cat = cx_data(c, data, TRUE, "cat");
  if (s->cat) s->cat->num = FALSE;
  s->colour = cx_data(c, data, FALSE, "colorStr");
  static const char *const types[] = {"val", "size", "colorVal"};
  for (guint i = 0; i < G_N_ELEMENTS(types) && !s->val; i++) s->val = cx_data(c, data, TRUE, types[i]);
  s->name = cx_text(c, od_xml_child(n, "tx"));
  parse_sp(c, n, &s->sp);
  s->pts = ch_alloc(c, count_children(n, "dataPt") * sizeof(ChPoint));
  OD_XML_FOREACH(p, n) {
    if (!od_xml_is(p, "dataPt")) continue;
    ChPoint *q = &s->pts[s->n_pts++];
    q->idx = num_int(p, "idx", -1);
    parse_sp(c, p, &q->sp);
  }
  cx_labels(c, od_xml_child(n, "dataLabels"), &s->lbl);
  xmlNodePtr st = od_xml_child(lp, "subtotals");
  s->subs = ch_alloc(c, count_children(st, "idx") * sizeof(int));
  OD_XML_FOREACH(p, st) if (od_xml_is(p, "idx")) s->subs[s->n_subs++] = num_int(p, "val", -1);
  s->connectors = cx_flag(vis, "connectorLines", TRUE);
  s->mean_line = cx_flag(vis, "meanLine", FALSE);
  s->mean_marker = cx_flag(vis, "meanMarker", TRUE);
  s->inner = cx_flag(vis, "nonoutliers", FALSE);
  s->outliers = cx_flag(vis, "outliers", TRUE);
  char *q = od_xml_attr(od_xml_child(lp, "statistics"), "quartileMethod");
  s->inclusive = !g_strcmp0(q, "inclusive");
  g_free(q);
  s->aggregate = od_xml_child(lp, "aggregation") != NULL;
  s->under = cx_num(bin, "underflow", NAN);
  s->over = cx_num(bin, "overflow", NAN);
  if (bin) {
    char *a = od_xml_attr(bin, "underflow"), *b = od_xml_attr(bin, "overflow"), *i = od_xml_attr(bin, "intervalClosed");
    s->under_auto = !g_strcmp0(a, "auto");
    s->over_auto = !g_strcmp0(b, "auto");
    s->closed_left = !g_strcmp0(i, "l");
    g_free(a);
    g_free(b);
    g_free(i);
    s->bin_size = cx_num(od_xml_child(bin, "binSize"), "val", 0);
    s->bins = (int)CLAMP(cx_num(od_xml_child(bin, "binCount"), "val", 0), 0, 1000);
  }
  char *pl = val_attr(od_xml_child(lp, "parentLabelLayout"));
  s->parents = !pl || !strcmp(pl, "overlapping") ? 2 : !strcmp(pl, "banner") ? 1 : 0;
  g_free(pl);
  return s;
}

gboolean ch_parse_cx(OdChart *c, xmlNodePtr root, GError **error) {
  static const struct { const char *n; ChCxKind k; } kinds[] = {{"waterfall", CX_WATERFALL}, {"funnel", CX_FUNNEL}, {"clusteredColumn", CX_HIST},
    {"boxWhisker", CX_BOX}, {"treemap", CX_TREEMAP}, {"sunburst", CX_SUNBURST}, {"regionMap", CX_MAP}};
  splice_alternates(root->children);
  init_defaults(c);
  ChCx *x = c->cx = g_new0(ChCx, 1);
  parse_sp(c, root, &c->sp);
  ChTx t;
  ch_tx_init(&t);
  parse_body(c, od_xml_child(root, "txPr"), &t);
  c->tx = ch_tx_merge(c->tx, &t);
  if (c->tx.size <= 0) c->tx.size = 9;
  xmlNodePtr ch = od_xml_child(root, "chart"), pa = od_xml_child(ch, "plotArea"), reg = od_xml_child(pa, "plotAreaRegion"), datas = od_xml_child(root, "chartData");
  cx_title(c, od_xml_child(ch, "title"), &c->title);
  if (c->title.tx.size <= 0) c->title.tx.size = 14;
  if (c->title.tx.bold < 0) c->title.tx.bold = 0;
  c->auto_title_deleted = !c->title.present;
  parse_sp(c, od_xml_child(reg, "plotSurface"), &c->plot_sp);
  x->ser = ch_alloc(c, MAX(count_children(reg, "series"), 1) * sizeof(ChCxSer *));
  OD_XML_FOREACH(n, reg) {
    if (!od_xml_is(n, "series")) continue;
    char *l = od_xml_attr(n, "layoutId"), *hid = od_xml_attr(n, "hidden");
    ChCxKind k = CX_NONE;
    for (guint i = 0; l && i < G_N_ELEMENTS(kinds); i++) if (!strcmp(l, kinds[i].n)) k = kinds[i].k;
    if (!g_strcmp0(l, "paretoLine") && x->n_ser && x->kind == CX_HIST) {
      x->ser[0]->pareto = TRUE;
      parse_sp(c, n, &x->ser[0]->pareto_sp);
    } else if (g_strcmp0(hid, "1") && g_strcmp0(hid, "true") && k && (!x->kind || x->kind == k) && x->n_ser < 64) {
      x->kind = k;
      x->ser[x->n_ser++] = cx_series(c, n, datas);
      if (k == CX_MAP && x->n_ser == 1) {
        xmlNodePtr geo = od_xml_child(od_xml_child(n, "layoutPr"), "geography");
        char *v = geo ? od_xml_attr(geo, "viewedRegionType") : NULL;
        x->world = !g_strcmp0(v, "world");
        g_free(v);
        x->projection = geo ? od_xml_attr(geo, "projectionType") : NULL;
        x->attribution = geo ? od_xml_attr(geo, "attribution") : NULL;
        cx_colours(c, n);
        xmlNodePtr bin = od_xml_child(od_xml_child(geo, "geoCache"), "binary");
        char *b64 = bin ? od_xml_text(bin) : NULL;
        ch_geo_cache(c, b64);
        g_free(b64);
      }
    }
    g_free(l);
    g_free(hid);
  }
  x->gap = -1;
  c->axes = ch_alloc(c, 3 * sizeof(ChAxis *));
  OD_XML_FOREACH(n, pa) {
    if (!od_xml_is(n, "axis")) continue;
    xmlNodePtr cs = od_xml_child(n, "catScaling"), u = od_xml_child(n, "units");
    char *un = u ? od_xml_attr(u, "unit") : NULL;
    if (cs) {
      if (!x->x) x->x = cx_axis(c, n, CH_AX_CAT);
      x->gap = CLAMP(cx_num(cs, "gapWidth", -1), -1, 20);
    } else if (!g_strcmp0(un, "percentage")) { if (!x->y2) x->y2 = cx_axis(c, n, CH_AX_VAL); }
    else if (!x->y) x->y = cx_axis(c, n, CH_AX_VAL);
    else if (!x->y2) x->y2 = cx_axis(c, n, CH_AX_VAL);
    g_free(un);
  }
  if (!x->x) x->x = cx_axis(c, NULL, CH_AX_CAT);
  if (!x->y) x->y = cx_axis(c, NULL, CH_AX_VAL);
  if (!x->y2) { x->y2 = cx_axis(c, NULL, CH_AX_VAL); x->y2->has_major_grid = FALSE; }
  c->axes[c->n_axes++] = x->x;
  c->axes[c->n_axes++] = x->y;
  if (x->n_ser && x->ser[0]->pareto) c->axes[c->n_axes++] = x->y2;
  xmlNodePtr lg = od_xml_child(ch, "legend");
  if (lg) {
    c->has_legend = TRUE;
    char *p = od_xml_attr(lg, "pos");
    c->legend_pos = p && strchr("lrtb", p[0]) ? p[0] : 'r';
    g_free(p);
    c->legend_overlay = num_attr(lg, "overlay", 0) != 0;
    c->legend_layout.x = c->legend_layout.y = c->legend_layout.w = c->legend_layout.h = NAN;
    parse_sp(c, lg, &c->legend_sp);
    parse_body(c, od_xml_child(lg, "txPr"), &c->legend_tx);
  }
  x->n_datas = c->datas->len;
  return TRUE;
}
