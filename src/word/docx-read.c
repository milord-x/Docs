#include "word.h"
#include "crypt/crypt.h"
#include "util.h"
#include <string.h>
#include <stdlib.h>
#include <glib/gstdio.h>
#include <fontconfig/fontconfig.h>
#include <pango/pangocairo.h>

#define NS_W "http://schemas.openxmlformats.org/wordprocessingml/2006/main"

typedef struct {
  WDoc *d;
  OdZip *zip;
  char *dir;
  GHashTable *rels;
  GPtrArray *hf;
  GHashTable *notes;
  char *wrap;
  gboolean wrap_in;
  GtkTextTag *ins, *del;
  int depth;
} Ctx;

#define MAXT 32

static int iattr(xmlNodePtr n, const char *name, int def) {
  char *v = od_xml_attr(n, name);
  int r = v && *v ? atoi(v) : def;
  g_free(v);
  return r;
}

static gboolean on(xmlNodePtr n) {
  char *v = od_xml_attr(n, "val");
  gboolean r = !v || !(strcmp(v, "0") == 0 || strcmp(v, "false") == 0 || strcmp(v, "off") == 0);
  g_free(v);
  return r;
}

static const char *sattr(xmlNodePtr n, const char *name) {
  char *v = od_xml_attr(n, name);
  const char *r = v ? g_intern_string(v) : NULL;
  g_free(v);
  return r;
}

static void extra_add(GString *x, xmlNodePtr n) {
  if (!x) return;
  char *s = wx_dump(n);
  if (x->len) g_string_append_c(x, '\x01');
  g_string_append_printf(x, "%s\x02%s", (const char *)n->name, s);
  g_free(s);
}

static const char *theme_font(Ctx *c, const char *t) {
  if (!t) return NULL;
  if (g_str_has_prefix(t, "major")) return c->d->theme_major;
  return c->d->theme_minor;
}

static char *part_path(Ctx *c, const char *target) {
  if (!target) return NULL;
  if (target[0] == '/') return g_strdup(target + 1);
  char *p = g_build_filename(c->dir, target, NULL);
  char *q;
  while ((q = strstr(p, "/../"))) {
    char *s = q - 1;
    while (s > p && *s != '/') s--;
    if (*s == '/') s++;
    memmove(s, q + 4, strlen(q + 4) + 1);
  }
  return p;
}

static char *raw_if(xmlNodePtr n, const char *const *known) {
  for (xmlAttrPtr a = n->properties; a; a = a->next) {
    gboolean ok = FALSE;
    for (int i = 0; known[i]; i++) if (!strcmp((const char *)a->name, known[i])) ok = TRUE;
    if (!ok) return wx_dump(n);
  }
  return NULL;
}

typedef struct { char *color, *u, *shd, *chg; } RawR;
static const char *const K_VAL[] = {"val", NULL};

static void parse_rpr(Ctx *c, xmlNodePtr rpr, WProps *p, const char **rstyle, char **rfonts, GString *extra, const char **hl, RawR *raw) {
  OD_XML_FOREACH(n, rpr) {
    const char *nm = (const char *)n->name;
    if (!strcmp(nm, "rStyle")) { if (rstyle) *rstyle = sattr(n, "val"); }
    else if (!strcmp(nm, "rFonts")) {
      char *f = od_xml_attr(n, "ascii");
      if (!f) f = od_xml_attr(n, "hAnsi");
      if (!f) { char *t = od_xml_attr(n, "asciiTheme"); if (!t) t = od_xml_attr(n, "hAnsiTheme"); if (t) f = g_strdup(theme_font(c, t)); g_free(t); }
      if (!f) f = od_xml_attr(n, "cs");
      if (!f) f = od_xml_attr(n, "eastAsia");
      if (f) p->font = g_intern_string(f);
      g_free(f);
      if (rfonts) { g_free(*rfonts); *rfonts = wx_dump(n); }
    }
    else if (!strcmp(nm, "b")) p->b = on(n);
    else if (!strcmp(nm, "i")) p->i = on(n);
    else if (!strcmp(nm, "strike") || !strcmp(nm, "dstrike")) {
      if (extra && nm[0] == 'd') extra_add(extra, n);
      else if (nm[0] == 'd') p->dstrike = on(n);
      else p->strike = on(n);
    }
    else if (!strcmp(nm, "smallCaps")) p->smallcaps = on(n);
    else if (!strcmp(nm, "vanish")) p->hidden = on(n);
    else if (!strcmp(nm, "u")) {
      p->u = sattr(n, "val") ? sattr(n, "val") : g_intern_string("single");
      if (raw && !raw->u) raw->u = raw_if(n, K_VAL);
    }
    else if (!strcmp(nm, "color")) { const char *v = sattr(n, "val"); if (v) p->color = v; if (raw && !raw->color) raw->color = raw_if(n, K_VAL); }
    else if (!strcmp(nm, "highlight")) {
      const char *v = sattr(n, "val");
      if (hl) *hl = v;
      else if (v && wcolor_highlight(v)) p->bg = wcolor_highlight(v);
    }
    else if (!strcmp(nm, "shd")) {
      const char *f = sattr(n, "fill");
      static const char *const k[] = {"val", "color", "fill", NULL};
      if (f && strcmp(f, "auto") && strlen(f) == 6) {
        const char *v = sattr(n, "val"), *cl = sattr(n, "color");
        p->bg = f;
        if (raw && !raw->shd) raw->shd = g_strcmp0(v, "clear") || g_strcmp0(cl, "auto") ? wx_dump(n) : raw_if(n, k);
      } else if (extra) extra_add(extra, n);
    }
    else if (!strcmp(nm, "sz")) p->sz = iattr(n, "val", 0);
    else if (!strcmp(nm, "vertAlign")) {
      const char *v = sattr(n, "val");
      p->valign = !g_strcmp0(v, "superscript") ? 1 : !g_strcmp0(v, "subscript") ? 2 : 0;
    }
    else if (!strcmp(nm, "rPrChange")) { if (raw && !raw->chg) raw->chg = wx_dump(n); }
    else if (extra) extra_add(extra, n);
    else if (!strcmp(nm, "caps")) p->caps = on(n);
    else if (!strcmp(nm, "spacing")) p->ls = iattr(n, "val", 0);
    else if (!strcmp(nm, "position")) p->pos = iattr(n, "val", 0);
  }
}

static int jc_val(const char *v) {
  if (!v) return -1;
  if (!strcmp(v, "center")) return 1;
  if (!strcmp(v, "right") || !strcmp(v, "end")) return 2;
  if (!strcmp(v, "both") || !strcmp(v, "distribute") || !strcmp(v, "justify")) return 3;
  return 0;
}

static void parse_ind(xmlNodePtr n, int *l, int *r, int *f) {
  char *v;
  if ((v = od_xml_attr(n, "left")) || (v = od_xml_attr(n, "start"))) { *l = atoi(v); g_free(v); }
  if ((v = od_xml_attr(n, "right")) || (v = od_xml_attr(n, "end"))) { *r = atoi(v); g_free(v); }
  if ((v = od_xml_attr(n, "firstLine"))) { *f = atoi(v); g_free(v); }
  if ((v = od_xml_attr(n, "hanging"))) { *f = -atoi(v); g_free(v); }
}

static void parse_spacing(xmlNodePtr n, int *b, int *a, int *line, int *rule) {
  char *v;
  if ((v = od_xml_attr(n, "before"))) { *b = atoi(v); g_free(v); }
  if ((v = od_xml_attr(n, "after"))) { *a = atoi(v); g_free(v); }
  if ((v = od_xml_attr(n, "beforeAutospacing")) && strcmp(v, "0") && strcmp(v, "false")) *b = WAUTO_SP;
  g_free(v);
  if ((v = od_xml_attr(n, "afterAutospacing")) && strcmp(v, "0") && strcmp(v, "false")) *a = WAUTO_SP;
  g_free(v);
  if ((v = od_xml_attr(n, "line"))) {
    *line = atoi(v);
    g_free(v);
    char *r = od_xml_attr(n, "lineRule");
    *rule = !r || !strcmp(r, "auto") ? 0 : !strcmp(r, "exact") ? 1 : 2;
    g_free(r);
    if (*line < 0) { *line = -*line; *rule = 1; }
  }
}

typedef struct {
  WProps p;
  const char *pstyle;
  gboolean has_ind, has_sp, has_num;
  char *sect;
  xmlNodePtr mark;
  char *raw_ind, *raw_sp, *raw_jc, *chg;
} ParaP;

static void parse_ppr(Ctx *c, xmlNodePtr ppr, ParaP *pp, GString *extra) {
  OD_XML_FOREACH(n, ppr) {
    const char *nm = (const char *)n->name;
    if (!strcmp(nm, "pStyle")) pp->pstyle = sattr(n, "val");
    else if (!strcmp(nm, "jc")) {
      const char *v = sattr(n, "val");
      pp->p.jc = jc_val(v);
      if (extra && v && strcmp(v, "left") && strcmp(v, "center") && strcmp(v, "right") && strcmp(v, "both")) pp->raw_jc = wx_dump(n);
    }
    else if (!strcmp(nm, "ind")) { parse_ind(n, &pp->p.ind_l, &pp->p.ind_r, &pp->p.ind_f); pp->has_ind = TRUE;
      static const char *const k[] = {"left", "right", "firstLine", "hanging", NULL};
      if (extra) pp->raw_ind = raw_if(n, k);
    }
    else if (!strcmp(nm, "spacing")) { parse_spacing(n, &pp->p.sb, &pp->p.sa, &pp->p.line, &pp->p.rule); pp->has_sp = TRUE;
      static const char *const k[] = {"before", "after", "line", "lineRule", NULL};
      if (extra) pp->raw_sp = iattr(n, "line", 0) < 0 || (iattr(n, "line", 0) && !sattr(n, "lineRule")) ? wx_dump(n) : raw_if(n, k);
    }
    else if (!strcmp(nm, "numPr")) {
      xmlNodePtr il = od_xml_child(n, "ilvl"), id = od_xml_child(n, "numId");
      pp->p.ilvl = il ? iattr(il, "val", 0) : 0;
      if (id) { pp->p.num_id = iattr(id, "val", 0); pp->has_num = TRUE; }
      else if (extra) extra_add(extra, n);
    }
    else if (!strcmp(nm, "sectPr")) {
      if (extra) pp->sect = wx_dump(n);
    }
    else if (!strcmp(nm, "pPrChange")) { if (extra && !pp->chg) pp->chg = wx_dump(n); }
    else if (extra && strcmp(nm, "rPr")) extra_add(extra, n);
    else if (!strcmp(nm, "keepNext")) pp->p.keep_next = on(n);
    else if (!strcmp(nm, "keepLines")) pp->p.keep_lines = on(n);
    else if (!strcmp(nm, "widowControl")) pp->p.widow = on(n);
    else if (!strcmp(nm, "pBdr")) { char *x = wx_dump(n); pp->p.pbdr = g_intern_string(x); g_free(x); }
    else if (!strcmp(nm, "pageBreakBefore")) pp->p.page_before = on(n);
    else if (!strcmp(nm, "contextualSpacing")) pp->p.contextual = on(n);
    else if (!strcmp(nm, "tabs")) {
      char *x = wx_dump(n);
      pp->p.tabs = wt_parse_tabs(x);
      g_free(x);
    }
    else if (!strcmp(nm, "shd")) {
      const char *f = sattr(n, "fill");
      if (f && strcmp(f, "auto") && strlen(f) == 6) pp->p.pbg = f;
    }
    else if (!strcmp(nm, "rPr")) { pp->mark = n; if (extra) extra_add(extra, n); }
  }
}

static void read_theme(Ctx *c) {
  GBytes *b = od_zip_get(c->zip, "word/theme/theme1.xml");
  xmlDocPtr x = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!x) return;
  xmlNodePtr root = xmlDocGetRootElement(x);
  xmlNodePtr maj = od_xml_find(root, "majorFont"), min = od_xml_find(root, "minorFont");
  if (maj) { char *t = od_xml_attr(od_xml_child(maj, "latin"), "typeface"); c->d->theme_major = t; }
  if (min) { char *t = od_xml_attr(od_xml_child(min, "latin"), "typeface"); c->d->theme_minor = t; }
  int i = 0;
  OD_XML_FOREACH(k, od_xml_find(root, "clrScheme")) {
    if (i >= 12) break;
    xmlNodePtr v = od_xml_child(k, "srgbClr");
    c->d->theme_col[i++] = v ? od_xml_attr(v, "val") : od_xml_attr(od_xml_child(k, "sysClr"), "lastClr");
  }
  xmlFreeDoc(x);
}

static void parse_borders(xmlNodePtr bd, int *w, const char **col);

static WCond *cond_new(void) {
  WCond *q = g_new0(WCond, 1);
  wp_init(&q->p);
  for (int i = 0; i < 6; i++) q->bdr[i] = -1;
  q->valign = -1;
  return q;
}

static const char *fill_of(xmlNodePtr shd) {
  const char *f = sattr(shd, "fill"), *v = sattr(shd, "val");
  if (!g_strcmp0(v, "solid")) { const char *cl = sattr(shd, "color"); if (cl && strlen(cl) == 6) return cl; }
  return f && strlen(f) == 6 ? f : "";
}

static int valign_of(xmlNodePtr k) {
  const char *v = sattr(k, "val");
  return !g_strcmp0(v, "center") ? 1 : !g_strcmp0(v, "bottom") ? 2 : 0;
}

static void parse_cond(Ctx *c, xmlNodePtr n, WCond *q) {
  xmlNodePtr k;
  if ((k = od_xml_child(n, "pPr"))) {
    ParaP pp;
    memset(&pp, 0, sizeof pp);
    wp_init(&pp.p);
    parse_ppr(c, k, &pp, NULL);
    if (pp.p.tabs) { g_array_unref(pp.p.tabs); pp.p.tabs = NULL; }
    pp.p.num_id = pp.p.ilvl = WUNSET;
    q->p = pp.p;
  }
  if ((k = od_xml_child(n, "rPr"))) parse_rpr(c, k, &q->p, NULL, NULL, NULL, NULL, NULL);
  if ((k = od_xml_child(od_xml_child(n, "tblPr"), "tblBorders"))) parse_borders(k, q->bdr, q->col);
  xmlNodePtr tc = od_xml_child(n, "tcPr");
  if ((k = od_xml_child(tc, "tcBorders"))) parse_borders(k, q->bdr, q->col);
  if ((k = od_xml_child(tc, "shd"))) q->shade = fill_of(k);
  if ((k = od_xml_child(tc, "vAlign"))) q->valign = valign_of(k);
}

static void parse_table_style(Ctx *c, xmlNodePtr n, WStyle *s) {
  static const char *names[WC_N] = {"wholeTable", "band1Horz", "band2Horz", "band1Vert", "band2Vert", "firstCol", "lastCol", "firstRow", "lastRow",
                                    "nwCell", "neCell", "swCell", "seCell"};
  s->cond[WC_WHOLE] = cond_new();
  parse_cond(c, n, s->cond[WC_WHOLE]);
  xmlNodePtr pr = od_xml_child(n, "tblPr"), k;
  if ((k = od_xml_child(pr, "tblStyleRowBandSize"))) { int v = iattr(k, "val", 1); s->band_r = v < 1 ? -1 : v; }
  if ((k = od_xml_child(pr, "tblStyleColBandSize"))) { int v = iattr(k, "val", 1); s->band_c = v < 1 ? -1 : v; }
  if ((k = od_xml_child(pr, "tblInd"))) s->tbl_ind = iattr(k, "w", 0);
  OD_XML_FOREACH(q, n) {
    const char *ty = od_xml_is(q, "tblStylePr") ? sattr(q, "type") : NULL;
    for (int i = 0; ty && i < WC_N; i++) {
      if (strcmp(ty, names[i])) continue;
      if (!s->cond[i]) s->cond[i] = cond_new();
      parse_cond(c, q, s->cond[i]);
    }
  }
}

static void read_styles(Ctx *c) {
  WDoc *d = c->d;
  wp_init(&d->defaults);
  d->defaults.font = g_intern_string("Times New Roman");
  d->defaults.sz = 20;
  GBytes *b = od_zip_get(c->zip, "word/styles.xml");
  xmlDocPtr x = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!x) return;
  xmlNodePtr root = xmlDocGetRootElement(x);
  xmlNodePtr dd = od_xml_child(root, "docDefaults");
  if (dd) {
    xmlNodePtr r = od_xml_find(od_xml_child(dd, "rPrDefault"), "rPr");
    xmlNodePtr p = od_xml_find(od_xml_child(dd, "pPrDefault"), "pPr");
    if (r) parse_rpr(c, r, &d->defaults, NULL, NULL, NULL, NULL, NULL);
    if (p) { ParaP pp; memset(&pp, 0, sizeof pp); wp_init(&pp.p); parse_ppr(c, p, &pp, NULL); wp_merge(&d->defaults, &pp.p); }
  }
  OD_XML_FOREACH(n, root) {
    if (!od_xml_is(n, "style")) continue;
    WStyle *s = g_new0(WStyle, 1);
    s->id = od_xml_attr(n, "styleId");
    if (!s->id) { g_free(s); continue; }
    char *type = od_xml_attr(n, "type");
    s->type = !g_strcmp0(type, "paragraph") ? WS_PARA : !g_strcmp0(type, "character") ? WS_CHAR
            : !g_strcmp0(type, "table") ? WS_TABLE : WS_OTHER;
    g_free(type);
    s->is_default = iattr(n, "default", 0) == 1 || sattr(n, "default") == g_intern_string("true");
    wp_init(&s->own);
    s->cell_mar_l = s->cell_mar_r = s->cell_mar_t = s->cell_mar_b = s->tbl_ind = WUNSET;
    if (s->type == WS_TABLE) parse_table_style(c, n, s);
    OD_XML_FOREACH(k, n) {
      const char *nm = (const char *)k->name;
      if (!strcmp(nm, "name")) s->name = od_xml_attr(k, "val");
      else if (!strcmp(nm, "basedOn")) s->based = od_xml_attr(k, "val");
      else if (!strcmp(nm, "next")) s->next = od_xml_attr(k, "val");
      else if (!strcmp(nm, "rPr")) parse_rpr(c, k, &s->own, NULL, NULL, NULL, NULL, NULL);
      else if (!strcmp(nm, "pPr")) {
        ParaP pp;
        memset(&pp, 0, sizeof pp);
        wp_init(&pp.p);
        parse_ppr(c, k, &pp, NULL);
        WProps run = s->own;
        s->own = pp.p;
        s->own.b = run.b; s->own.i = run.i; s->own.strike = run.strike; s->own.u = run.u; s->own.sz = run.sz;
        s->own.font = run.font; s->own.color = run.color; s->own.bg = run.bg; s->own.smallcaps = run.smallcaps;
        s->own.hidden = run.hidden; s->own.valign = run.valign; s->own.caps = run.caps; s->own.dstrike = run.dstrike;
        s->own.ls = run.ls; s->own.pos = run.pos;
      }
      else if (!strcmp(nm, "tblPr")) {
        xmlNodePtr cm = od_xml_child(k, "tblCellMar");
        if (cm) {
          xmlNodePtr l = od_xml_child(cm, "left"), r = od_xml_child(cm, "right");
          if (!l) l = od_xml_child(cm, "start");
          if (!r) r = od_xml_child(cm, "end");
          if (l) s->cell_mar_l = iattr(l, "w", 108);
          if (r) s->cell_mar_r = iattr(r, "w", 108);
          if ((l = od_xml_child(cm, "top"))) s->cell_mar_t = iattr(l, "w", 0);
          if ((l = od_xml_child(cm, "bottom"))) s->cell_mar_b = iattr(l, "w", 0);
        }
      }
    }
    if (s->is_default && s->type == WS_PARA && !d->def_pstyle) d->def_pstyle = g_strdup(s->id);
    WStyle *old = g_hash_table_lookup(d->styles, s->id);
    if (old) { g_free(s->id); g_free(s->name); g_free(s->based); g_free(s->next); for (int i = 0; i < WC_N; i++) g_free(s->cond[i]); g_free(s); continue; }
    g_hash_table_insert(d->styles, s->id, s);
  }
  xmlFreeDoc(x);
}

static int num_fmt(const char *v) {
  if (!v) return NF_DECIMAL;
  static const struct { const char *n; int f; } m[] = {
    {"bullet", NF_BULLET}, {"lowerLetter", NF_LLETTER}, {"upperLetter", NF_ULETTER},
    {"lowerRoman", NF_LROMAN}, {"upperRoman", NF_UROMAN}, {"none", NF_NONE},
    {"decimalZero", NF_DECZERO}, {"russianLower", NF_RLOWER}, {"russianUpper", NF_RUPPER},
  };
  for (guint i = 0; i < G_N_ELEMENTS(m); i++) if (!strcmp(v, m[i].n)) return m[i].f;
  return NF_DECIMAL;
}

static void read_numbering(Ctx *c) {
  WDoc *d = c->d;
  d->absnums = g_hash_table_new(NULL, NULL);
  d->nums = g_hash_table_new(NULL, NULL);
  GBytes *b = od_zip_get(c->zip, "word/numbering.xml");
  xmlDocPtr x = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!x) return;
  xmlNodePtr root = xmlDocGetRootElement(x);
  GHashTable *links = g_hash_table_new(NULL, NULL);
  OD_XML_FOREACH(n, root) {
    if (!od_xml_is(n, "abstractNum")) continue;
    WAbsNum *a = g_new0(WAbsNum, 1);
    a->id = iattr(n, "abstractNumId", 0);
    d->next_abs = MAX(d->next_abs, a->id);
    for (int l = 0; l < 9; l++) {
      a->lvl[l].start = 1; a->lvl[l].fmt = NF_DECIMAL; a->lvl[l].b = -1;
      a->lvl[l].ind_l = 720 * (l + 1); a->lvl[l].ind_hang = 360;
      a->lvl[l].text = g_strdup_printf("%%%d.", l + 1);
    }
    OD_XML_FOREACH(lv, n) {
      if (od_xml_is(lv, "numStyleLink")) g_hash_table_insert(links, a, (gpointer)sattr(lv, "val"));
      if (!od_xml_is(lv, "lvl")) continue;
      int il = iattr(lv, "ilvl", 0);
      if (il < 0 || il > 8) continue;
      WLvl *L = &a->lvl[il];
      OD_XML_FOREACH(k, lv) {
        const char *nm = (const char *)k->name;
        if (!strcmp(nm, "start")) L->start = iattr(k, "val", 1);
        else if (!strcmp(nm, "numFmt")) L->fmt = num_fmt(sattr(k, "val"));
        else if (!strcmp(nm, "lvlText")) { g_free(L->text); L->text = od_xml_attr(k, "val"); if (!L->text) L->text = g_strdup(""); }
        else if (!strcmp(nm, "lvlJc")) L->jc = MAX(0, jc_val(sattr(k, "val")));
        else if (!strcmp(nm, "suff")) { const char *v = sattr(k, "val"); L->suff = !g_strcmp0(v, "space") ? 1 : !g_strcmp0(v, "nothing") ? 2 : 0; }
        else if (!strcmp(nm, "isLgl")) L->lgl = on(k);
        else if (!strcmp(nm, "pPr")) {
          xmlNodePtr ind = od_xml_child(k, "ind");
          if (ind) {
            int l = L->ind_l, r = 0, f = -L->ind_hang;
            parse_ind(ind, &l, &r, &f);
            L->ind_l = l;
            L->ind_hang = -f;
          }
          OD_XML_FOREACH(tb, od_xml_child(k, "tabs")) {
            const char *v = sattr(tb, "val");
            if (od_xml_is(tb, "tab") && g_strcmp0(v, "clear")) { L->tab = MAX(0, iattr(tb, "pos", 0)); break; }
          }
        }
        else if (!strcmp(nm, "rPr")) {
          WProps p;
          wp_init(&p);
          xmlNodePtr rf = od_xml_child(k, "rFonts");
          if (rf) { char *f = od_xml_attr(rf, "ascii"); if (!f) f = od_xml_attr(rf, "hAnsi"); if (f) L->font = g_intern_string(f); g_free(f); }
          parse_rpr(c, k, &p, NULL, NULL, NULL, NULL, NULL);
          L->b = p.b; L->color = p.color; L->sz = p.sz;
        }
      }
    }
    g_hash_table_insert(d->absnums, GINT_TO_POINTER(a->id), a);
  }
  OD_XML_FOREACH(n, root) {
    if (!od_xml_is(n, "num")) continue;
    WNum *m = g_new0(WNum, 1);
    m->id = iattr(n, "numId", 0);
    d->next_num = MAX(d->next_num, m->id);
    for (int l = 0; l < 9; l++) m->start_override[l] = WUNSET;
    xmlNodePtr an = od_xml_child(n, "abstractNumId");
    m->abs = an ? g_hash_table_lookup(d->absnums, GINT_TO_POINTER(iattr(an, "val", -1))) : NULL;
    OD_XML_FOREACH(o, n) {
      if (!od_xml_is(o, "lvlOverride")) continue;
      int il = iattr(o, "ilvl", 0);
      xmlNodePtr so = od_xml_child(o, "startOverride");
      if (so && il >= 0 && il < 9) m->start_override[il] = iattr(so, "val", 1);
    }
    g_hash_table_insert(d->nums, GINT_TO_POINTER(m->id), m);
  }
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, d->nums);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    WNum *m = v;
    const char *link = m->abs ? g_hash_table_lookup(links, m->abs) : NULL;
    WStyle *s = link ? g_hash_table_lookup(d->styles, link) : NULL;
    if (s && s->own.num_id != WUNSET) {
      WNum *t = g_hash_table_lookup(d->nums, GINT_TO_POINTER(s->own.num_id));
      if (t && t->abs && t != m) m->abs = t->abs;
    }
  }
  g_hash_table_unref(links);
  xmlFreeDoc(x);
}

static void read_rels(Ctx *c, const char *part, GHashTable *into) {
  char *dir = g_path_get_dirname(part), *base = g_path_get_basename(part);
  char *rp = g_strdup_printf("%s/_rels/%s.rels", dir, base);
  GBytes *b = od_zip_get(c->zip, rp);
  g_free(rp); g_free(dir); g_free(base);
  if (!b) return;
  xmlDocPtr x = od_xml_parse(b);
  g_bytes_unref(b);
  if (!x) return;
  OD_XML_FOREACH(n, xmlDocGetRootElement(x)) {
    char *id = od_xml_attr(n, "Id"), *t = od_xml_attr(n, "Target"), *type = od_xml_attr(n, "Type");
    if (id && t) {
      if (into == c->d->rels && g_str_has_prefix(id, "rId")) c->d->next_rid = MAX(c->d->next_rid, atoi(id + 3));
      if (into == c->d->rels && type && g_str_has_suffix(type, "/comments") && !c->d->cm_path) c->d->cm_path = part_path(c, t);
      if (into == c->d->rels && type && g_str_has_suffix(type, "/commentsExtended") && !c->d->cmx_path) c->d->cmx_path = part_path(c, t);
      if (into == c->d->rels && type && (g_str_has_suffix(type, "/header") || g_str_has_suffix(type, "/footer"))) g_ptr_array_add(c->hf, g_strdup(t));
      g_hash_table_insert(into, id, t);
    } else { g_free(id); g_free(t); }
    g_free(type);
  }
  xmlFreeDoc(x);
}

static void note_format(WDoc *d, xmlNodePtr parent) {
  static const char *els[] = {"footnotePr", "endnotePr"};
  for (int i = 0; i < 2; i++) {
    xmlNodePtr f = od_xml_child(od_xml_child(parent, els[i]), "numFmt");
    if (f) d->note_fmt[i] = num_fmt(sattr(f, "val"));
  }
}

static void read_settings(Ctx *c) {
  WDoc *d = c->d;
  d->default_tab = 720;
  d->compat = 12;
  d->note_fmt[0] = NF_DECIMAL;
  d->note_fmt[1] = NF_LROMAN;
  GBytes *b = od_zip_get(c->zip, "word/settings.xml");
  xmlDocPtr x = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!x) return;
  xmlNodePtr root = xmlDocGetRootElement(x), t = od_xml_child(root, "defaultTabStop");
  if (t) d->default_tab = MAX(144, iattr(t, "val", 720));
  if ((t = od_xml_child(root, "evenAndOddHeaders"))) d->even_odd = on(t);
  if ((t = od_xml_child(root, "trackRevisions"))) d->track = on(t);
  if ((t = od_xml_child(root, "documentProtection")) && sattr(t, "edit") == g_intern_string("trackedChanges") && (iattr(t, "enforcement", 0) || sattr(t, "enforcement") == g_intern_string("true"))) d->track = TRUE;
  d->track_saved = d->track;
  OD_XML_FOREACH(k, od_xml_child(root, "compat"))
    if (od_xml_is(k, "compatSetting") && sattr(k, "name") == g_intern_string("compatibilityMode")) d->compat = iattr(k, "val", 12);
  if ((t = od_xml_child(od_xml_child(root, "compat"), "doNotExpandShiftReturn"))) d->no_expand_br = on(t);
  if ((t = od_xml_child(od_xml_child(root, "compat"), "doNotUseHTMLParagraphAutoSpacing"))) d->sp_sum = on(t);
  note_format(d, root);
  xmlFreeDoc(x);
}

static void read_sect(WDoc *d, xmlNodePtr s) {
  xmlNodePtr sz = od_xml_child(s, "pgSz"), m = od_xml_child(s, "pgMar");
  if (sz) { d->pg_w = iattr(sz, "w", 11906); d->pg_h = iattr(sz, "h", 16838); }
  if (m) {
    d->mar_l = iattr(m, "left", 1440); d->mar_r = iattr(m, "right", 1440);
    d->mar_t = ABS(iattr(m, "top", 1440)); d->mar_b = ABS(iattr(m, "bottom", 1440));
  }
  if (d->pg_w < 2000) d->pg_w = 11906;
  if (d->mar_l + d->mar_r > d->pg_w - 1440) d->mar_l = d->mar_r = 1134;
  note_format(d, s);
}

static void parse_blocks(Ctx *c, WBuild *wb, xmlNodePtr parent);

static int outer_tags(Ctx *c, GtkTextTag **tags, GtkTextTag *link) {
  int n = 0;
  if (link) tags[n++] = link;
  if (c->wrap) tags[n++] = wt_str(c->d, c->wrap_in ? WK_WRAPIN : WK_WRAP, c->wrap);
  if (c->ins) tags[n++] = c->ins;
  if (c->del) tags[n++] = c->del;
  return n;
}

static int collect_run_tags(Ctx *c, WBuild *wb, xmlNodePtr rpr, GtkTextTag **tags, GtkTextTag *link) {
  WDoc *d = c->d;
  int n = outer_tags(c, tags, link);
  if (!rpr) return n;
  WProps p;
  wp_init(&p);
  const char *rstyle = NULL, *hl = NULL;
  char *rfonts = NULL;
  GString *extra = g_string_new(NULL);
  RawR raw = {0};
  parse_rpr(c, rpr, &p, &rstyle, &rfonts, extra, &hl, &raw);
  if (rstyle) tags[n++] = wt_str(d, WK_RSTYLE, rstyle);
  if (rfonts) tags[n++] = wt_font(d, rfonts, p.font);
  if (p.b >= 0) tags[n++] = wt_bool(d, WK_BOLD, p.b);
  if (p.i >= 0) tags[n++] = wt_bool(d, WK_ITALIC, p.i);
  if (p.strike >= 0) tags[n++] = wt_bool(d, WK_STRIKE, p.strike);
  if (p.smallcaps >= 0) tags[n++] = wt_bool(d, WK_SMALLCAPS, p.smallcaps);
  if (p.hidden >= 0) tags[n++] = wt_bool(d, WK_HIDDEN, p.hidden);
  if (p.u) tags[n++] = wt_xml(d, WK_UNDERLINE, 0, p.u, raw.u);
  if (p.color) tags[n++] = wt_xml(d, WK_COLOR, 0, p.color, raw.color);
  if (hl) tags[n++] = wt_str(d, WK_HIGHLIGHT, hl);
  if (p.bg) tags[n++] = wt_xml(d, WK_SHADE, 0, p.bg, raw.shd);
  if (p.sz) tags[n++] = wt_int(d, WK_SIZE, p.sz);
  if (p.valign >= 0) tags[n++] = wt_int(d, WK_VALIGN, p.valign);
  if (extra->len) tags[n++] = wt_str(d, WK_REXTRA, extra->str);
  if (raw.chg) tags[n++] = wt_str(d, WK_RCHG, raw.chg);
  g_string_free(extra, TRUE);
  g_free(rfonts);
  g_free(raw.u); g_free(raw.color); g_free(raw.shd); g_free(raw.chg);
  return n;
}

static WObj *raw_obj(xmlNodePtr n, gboolean in_run, const char *display) {
  WObj *o = wo_new(WO_RAW);
  o->xml = wx_dump(n);
  o->in_run = in_run;
  if (display && *display) o->text = g_strdup(display);
  if (strstr(o->xml, "<w:comment")) wc_mark(o, n);
  return o;
}

static void box_text(gpointer ctx, WFlow *f, xmlNodePtr txbx) {
  Ctx *c = ctx;
  WBuild wb;
  wb_init(&wb, c->d, f->b);
  parse_blocks(c, &wb, txbx);
  wb_done(&wb);
}

static WObj *parse_image(Ctx *c, xmlNodePtr raw, xmlNodePtr dr) {
  return wo_parse_drawing(c->d, c->zip, c->dir, c->rels, raw, dr, box_text, c);
}

static WObj *parse_vml(Ctx *c, xmlNodePtr raw) {
  return wo_parse_vml(c->d, c->zip, c->dir, c->rels, raw, box_text, c);
}

static gunichar sym_char(xmlNodePtr n) {
  char *ch = od_xml_attr(n, "char"), *font = od_xml_attr(n, "font");
  gunichar c = ch ? (gunichar)strtol(ch, NULL, 16) : 0x2022;
  if (c >= 0xF000) c -= 0xF000;
  if (font && !g_ascii_strncasecmp(font, "Wingdings", 9)) {
    switch (c) {
    case 0xFC: c = 0x2713; break;
    case 0xFB: c = 0x2717; break;
    case 0xA8: case 0x6F: c = 0x2610; break;
    case 0xFE: c = 0x2611; break;
    case 0xA7: case 0x6E: c = 0x25AA; break;
    case 0x9F: case 0x6C: c = 0x25CF; break;
    default: c = 0x2022;
    }
  } else if (font && !g_ascii_strncasecmp(font, "Symbol", 6)) {
    static const char *greek = "ΑΒΧΔΕΦΓΗΙϑΚΛΜΝΟΠΘΡΣΤΥςΩΞΨΖ";
    if (c >= 'A' && c <= 'Z') c = g_utf8_get_char(g_utf8_offset_to_pointer(greek, c - 'A'));
    else if (c >= 'a' && c <= 'z') c = g_unichar_tolower(g_utf8_get_char(g_utf8_offset_to_pointer(greek, c - 'a')));
    else if (c == 0xB7) c = 0x2022;
    else if (c == 0xB4) c = 0x00D7;
    else if (c == 0xB1) c = 0x00B1;
    else if (c == 0xA3) c = 0x2264;
    else if (c == 0xB3) c = 0x2265;
    else if (c == 0xAE) c = 0x2192;
    else if (c < 0x20 || c > 0xFF) c = 0x2022;
  }
  g_free(ch); g_free(font);
  return c;
}

static void parse_run(Ctx *c, WBuild *wb, xmlNodePtr r, GtkTextTag *link) {
  WDoc *d = c->d;
  OD_XML_FOREACH(k, r) {
    const char *nm = (const char *)k->name;
    if (!strcmp(nm, "fldChar") || !strcmp(nm, "instrText") || !strcmp(nm, "commentReference") ||
        !strcmp(nm, "annotationRef") || !strcmp(nm, "delInstrText")) {
      GtkTextTag *tags[MAXT];
      WObj *o = raw_obj(r, FALSE, NULL);
      wb_obj(wb, o, tags, outer_tags(c, tags, link));
      wo_unref(o);
      return;
    }
  }
  GtkTextTag *tags[MAXT];
  int n = collect_run_tags(c, wb, od_xml_child(r, "rPr"), tags, link);
  GString *text = g_string_new(NULL);
#define FLUSH() if (text->len) { wb_text(wb, text->str, text->len, tags, n); g_string_truncate(text, 0); }
  OD_XML_FOREACH(k, r) {
    const char *nm = (const char *)k->name;
    if (!strcmp(nm, "rPr") || !strcmp(nm, "lastRenderedPageBreak")) continue;
    if (!strcmp(nm, "t") || !strcmp(nm, "delText")) {
      xmlChar *s = xmlNodeGetContent(k);
      if (s) {
        for (char *p = (char *)s; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
        g_string_append(text, (const char *)s);
      }
      xmlFree(s);
    } else if (!strcmp(nm, "tab")) g_string_append_c(text, '\t');
    else if (!strcmp(nm, "ptab") || !strcmp(nm, "sym")) {
      FLUSH();
      char ch[8] = {0}, *x = wx_dump(k);
      g_unichar_to_utf8(nm[0] == 'p' ? '\t' : sym_char(k), ch);
      tags[n] = wt_str(d, WK_RAWCH, x);
      wb_text(wb, ch, -1, tags, n + 1);
      g_free(x);
    }
    else if (!strcmp(nm, "br")) {
      char *type = od_xml_attr(k, "type");
      gboolean page = type && !strcmp(type, "page"), col = type && !strcmp(type, "column");
      if ((page || col) && wb->b == d->buf) {
        FLUSH();
        wb->rev[0] = c->ins;
        wb->rev[1] = c->del;
        wb_pagebreak(wb, col ? 1 : 0);
      } else if (page || col) {
        FLUSH();
        WObj *o = raw_obj(k, TRUE, NULL);
        wb_obj(wb, o, tags, n);
        wo_unref(o);
      } else g_string_append(text, "\xe2\x80\xa8");
      g_free(type);
    } else if (!strcmp(nm, "cr")) g_string_append(text, "\xe2\x80\xa8");
    else if (!strcmp(nm, "noBreakHyphen")) g_string_append(text, "\xe2\x80\x91");
    else if (!strcmp(nm, "softHyphen")) g_string_append(text, "\xc2\xad");
    else {
      FLUSH();
      WObj *o = NULL;
      if (!strcmp(nm, "drawing")) o = parse_image(c, k, k);
      else if (!strcmp(nm, "AlternateContent")) {
        xmlNodePtr dr = od_xml_find(k, "drawing");
        if (dr) o = parse_image(c, k, dr);
        if (!o) { xmlNodePtr p = od_xml_find(k, "pict"); if (p) o = parse_vml(c, k); }
      } else if (!strcmp(nm, "pict") || !strcmp(nm, "object")) o = parse_vml(c, k);
      else if (!strcmp(nm, "footnoteReference") || !strcmp(nm, "endnoteReference")) {
        char key[32];
        g_snprintf(key, sizeof key, "%c%d", nm[0], iattr(k, "id", -99));
        WNote *nt = g_hash_table_lookup(c->notes, key);
        if (nt) {
          o = wo_new(WO_NOTE);
          o->note = nt;
          o->in_run = TRUE;
          o->xml = wx_dump(k);
        }
      } else if (!strcmp(nm, "footnoteRef") || !strcmp(nm, "endnoteRef")) {
        o = raw_obj(k, TRUE, NULL);
        o->note_mark = TRUE;
        o->text = g_strdup("");
      }
      if (!o) o = raw_obj(k, TRUE, NULL);
      wb_obj(wb, o, tags, n);
      wo_unref(o);
    }
  }
  FLUSH();
#undef FLUSH
  g_string_free(text, TRUE);
}

static void parse_inline(Ctx *c, WBuild *wb, xmlNodePtr parent, GtkTextTag *link);

static void parse_wrapped(Ctx *c, WBuild *wb, xmlNodePtr k, GtkTextTag *link) {
  xmlNodePtr body = od_xml_is(k, "sdt") ? od_xml_child(k, "sdtContent") : k;
  gboolean any = FALSE;
  OD_XML_FOREACH(q, body) if (!g_str_has_suffix((const char *)q->name, "Pr")) any = TRUE;
  if (!any) {
    GtkTextTag *tags[MAXT];
    WObj *o = raw_obj(k, FALSE, NULL);
    wb_obj(wb, o, tags, outer_tags(c, tags, link));
    wo_unref(o);
    return;
  }
  GString *open = g_string_new(NULL), *close = g_string_new(NULL);
  char *x = wx_dump(k), *gt = strchr(x, '>');
  if (c->wrap) { const char *sep = strchr(c->wrap, '\x02'); g_string_append_len(open, c->wrap, sep - c->wrap); }
  g_string_append_len(open, x, gt + 1 - x);
  g_free(x);
  OD_XML_FOREACH(q, k) if (g_str_has_suffix((const char *)q->name, "Pr")) { x = wx_dump(q); g_string_append(open, x); g_free(x); }
  if (body != k) { g_string_append(open, "<w:sdtContent>"); g_string_append(close, "</w:sdtContent>"); }
  g_string_append_printf(close, "</%s%s%s>", k->ns && k->ns->prefix ? (const char *)k->ns->prefix : "", k->ns && k->ns->prefix ? ":" : "", (const char *)k->name);
  if (c->wrap) g_string_append(close, strchr(c->wrap, '\x02') + 1);
  g_string_append_c(open, '\x02');
  g_string_append(open, close->str);
  char *keep = c->wrap;
  gboolean in = c->wrap_in;
  c->wrap = open->str;
  if (!keep) c->wrap_in = link != NULL;
  parse_inline(c, wb, body, link);
  c->wrap = keep;
  c->wrap_in = in;
  g_string_free(open, TRUE);
  g_string_free(close, TRUE);
}

static GtkTextTag *change_tag(WDoc *d, xmlNodePtr k) {
  const char *nm = (const char *)k->name;
  gboolean in = !strcmp(nm, "ins") || !strcmp(nm, "moveTo");
  if (!in && strcmp(nm, "del") && strcmp(nm, "moveFrom")) return NULL;
  GString *t = g_string_new("w:");
  g_string_append(t, nm);
  static const char *const at[] = {"id", "author", "date"};
  for (guint i = 0; i < G_N_ELEMENTS(at); i++) {
    char *v = od_xml_attr(k, at[i]), *e = v || i < 2 ? g_markup_escape_text(v ? v : i ? "" : "0", -1) : NULL;
    if (e) g_string_append_printf(t, " w:%s=\"%s\"", at[i], e);
    g_free(e);
    g_free(v);
  }
  GtkTextTag *r = wt_str(d, in ? WK_INS : WK_DEL, t->str);
  g_string_free(t, TRUE);
  return r;
}

static void parse_change(Ctx *c, WBuild *wb, xmlNodePtr k, GtkTextTag *link) {
  GtkTextTag *ins = c->ins, *del = c->del, *t = change_tag(c->d, k);
  if (wt_info(t)->kind == WK_INS) c->ins = t; else c->del = t;
  parse_inline(c, wb, k, link);
  c->ins = ins;
  c->del = del;
}

static xmlNodePtr parse_field(Ctx *c, WBuild *wb, xmlNodePtr first, GtkTextTag *link) {
  const char *type = sattr(od_xml_child(first, "fldChar"), "fldCharType");
  if (!type || strcmp(type, "begin")) return NULL;
  GString *instr = g_string_new(NULL), *xml = g_string_new(NULL);
  xmlNodePtr last = NULL, look = first;
  gboolean result = FALSE;
  int begun = 0;
  for (xmlNodePtr k = first; k && !last; k = k->next) {
    if (k->type != XML_ELEMENT_NODE) continue;
    if (od_xml_is(k, "proofErr")) continue;
    if (!od_xml_is(k, "r")) break;
    gboolean stop = FALSE, end = FALSE;
    OD_XML_FOREACH(q, k) {
      const char *ft = od_xml_is(q, "fldChar") ? sattr(q, "fldCharType") : NULL;
      if (od_xml_is(q, "instrText") || od_xml_is(q, "delInstrText")) { char *t = od_xml_text(q); g_string_append(instr, t); g_free(t); }
      else if ((od_xml_is(q, "t") || od_xml_is(q, "delText")) && result) look = k;
      if (!ft) continue;
      if (!strcmp(ft, "begin") && begun++) stop = TRUE;
      else if (!strcmp(ft, "separate")) result = TRUE;
      else if (!strcmp(ft, "end")) end = TRUE;
    }
    if (stop) break;
    char *x = wx_dump(k);
    g_string_append(xml, x);
    g_free(x);
    if (end) last = k;
  }
  int f = last ? wd_field_kind(instr->str) : WFLD_NONE;
  if (f) {
    GtkTextTag *tags[MAXT];
    int n = collect_run_tags(c, wb, od_xml_child(look, "rPr"), tags, link);
    WObj *o = wo_new(WO_RAW);
    o->xml = g_strdup(xml->str);
    o->field = f;
    o->text = g_strdup("1");
    wb_obj(wb, o, tags, n);
    wo_unref(o);
  }
  g_string_free(instr, TRUE);
  g_string_free(xml, TRUE);
  return f ? last : NULL;
}

static void parse_inline(Ctx *c, WBuild *wb, xmlNodePtr parent, GtkTextTag *link) {
  WDoc *d = c->d;
  OD_XML_FOREACH(k, parent) {
    const char *nm = (const char *)k->name;
    if (!strcmp(nm, "r")) {
      xmlNodePtr end = od_xml_child(k, "fldChar") ? parse_field(c, wb, k, link) : NULL;
      if (end) k = end; else parse_run(c, wb, k, link);
    }
    else if (!strcmp(nm, "pPr") || !strcmp(nm, "proofErr") || !strcmp(nm, "sdtPr") || !strcmp(nm, "sdtEndPr")) continue;
    else if (!strcmp(nm, "hyperlink")) {
      char *rid = od_xml_attr(k, "id"), *anchor = od_xml_attr(k, "anchor");
      const char *target = rid ? g_hash_table_lookup(c->rels, rid) : NULL;
      char *url = target ? g_strdup(target) : anchor ? g_strdup_printf("#%s", anchor) : NULL;
      GString *at = g_string_new(NULL);
      for (xmlAttrPtr a = k->properties; a; a = a->next) {
        const char *an = (const char *)a->name, *pre = a->ns && a->ns->prefix ? (const char *)a->ns->prefix : "w";
        if (!strcmp(an, "id") || (!strcmp(an, "anchor") && !target)) continue;
        char *v = od_xml_attr(k, an), *ev = g_markup_escape_text(v ? v : "", -1);
        g_string_append_printf(at, " %s:%s=\"%s\"", pre, an, ev);
        g_free(v); g_free(ev);
      }
      GtkTextTag *lt = url ? wt_xml(d, WK_LINK, 0, url, at->len ? at->str : NULL) : link;
      g_string_free(at, TRUE);
      parse_inline(c, wb, k, lt);
      g_free(rid); g_free(anchor); g_free(url);
    }
    else if (!strcmp(nm, "ins") || !strcmp(nm, "del") || !strcmp(nm, "moveTo") || !strcmp(nm, "moveFrom")) parse_change(c, wb, k, link);
    else if (!strcmp(nm, "smartTag") || !strcmp(nm, "customXml") || !strcmp(nm, "dir") || !strcmp(nm, "bdo") || !strcmp(nm, "sdt"))
      parse_wrapped(c, wb, k, link);
    else if (g_str_has_suffix(nm, "Pr") && c->wrap) {}
    else if (!strcmp(nm, "fldSimple")) {
      char *t = od_xml_text(k), *in = od_xml_attr(k, "instr");
      WObj *o = raw_obj(k, FALSE, t);
      o->field = wd_field_kind(in);
      g_free(t);
      g_free(in);
      GtkTextTag *tags[MAXT];
      int n = collect_run_tags(c, wb, od_xml_child(od_xml_child(k, "r"), "rPr"), tags, link);
      wb_obj(wb, o, tags, n);
      wo_unref(o);
    }
    else if (!strcmp(nm, "oMath") || !strcmp(nm, "oMathPara")) {
      char *t = od_xml_text(k);
      GtkTextTag *tags[MAXT];
      WObj *o = raw_obj(k, FALSE, t);
      g_free(t);
      wb_obj(wb, o, tags, outer_tags(c, tags, link));
      wo_unref(o);
    }
    else {
      GtkTextTag *tags[MAXT];
      WObj *o = raw_obj(k, FALSE, NULL);
      wb_obj(wb, o, tags, outer_tags(c, tags, link));
      wo_unref(o);
    }
  }
}

static int para_tags(WDoc *d, ParaP *pp, GString *extra, GtkTextTag **pt) {
  int np = 0;
  pt[np++] = wt_str(d, WK_PSTYLE, pp->pstyle ? pp->pstyle : ws_default_para(d));
  if (pp->p.jc >= 0) pt[np++] = wt_xml(d, WK_JC, pp->p.jc, NULL, pp->raw_jc);
  if (pp->has_ind) pt[np++] = wt_raw4(d, WK_IND, (int[4]){pp->p.ind_l, pp->p.ind_r, pp->p.ind_f, 0}, pp->raw_ind);
  if (pp->has_sp) pt[np++] = wt_raw4(d, WK_SPACING, (int[4]){pp->p.sb, pp->p.sa, pp->p.line, pp->p.rule}, pp->raw_sp);
  if (pp->has_num) pt[np++] = wt_num(d, pp->p.num_id, pp->p.ilvl);
  if (extra->len) pt[np++] = wt_str(d, WK_PEXTRA, extra->str);
  if (pp->sect) pt[np++] = wt_str(d, WK_SECT, pp->sect);
  return np;
}

static void parap_clear(ParaP *pp) { g_free(pp->chg); g_free(pp->sect); g_free(pp->raw_ind); g_free(pp->raw_sp); g_free(pp->raw_jc); }

static void parse_para(Ctx *c, WBuild *wb, xmlNodePtr p) {
  WDoc *d = c->d;
  ParaP pp;
  memset(&pp, 0, sizeof pp);
  wp_init(&pp.p);
  GString *extra = g_string_new(NULL);
  xmlNodePtr ppr = od_xml_child(p, "pPr");
  GtkTextTag *pt[12], *mt[MAXT], *rev[3] = {NULL};
  int np = 0, nm = 0;
  for (xmlNodePtr k = ppr ? od_xml_child(ppr, "rPr") : NULL, q = k ? k->children : NULL, nx; q; q = nx) {
    nx = q->next;
    GtkTextTag *t = q->type == XML_ELEMENT_NODE ? change_tag(d, q) : NULL;
    if (od_xml_is(q, "rPrChange")) { char *x = wx_dump(q); t = wt_str(d, WK_RCHG, x); g_free(x); }
    if (!t) continue;
    rev[wt_info(t)->kind - WK_INS] = t;
    xmlUnlinkNode(q);
    xmlFreeNode(q);
    if (!xmlChildElementCount(k)) { xmlUnlinkNode(k); xmlFreeNode(k); break; }
  }
  if (ppr) parse_ppr(c, ppr, &pp, extra);
  np = para_tags(d, &pp, extra, pt);
  if (pp.mark) nm = collect_run_tags(c, wb, pp.mark, mt, NULL);
  for (int i = 0; i < 3; i++) if (rev[i]) mt[nm++] = rev[i];
  if (pp.chg) mt[nm++] = wt_str(d, WK_PCHG, pp.chg);
  parse_inline(c, wb, p, NULL);
  wb_para(wb, pt, np, mt, nm);
  g_string_free(extra, TRUE);
  parap_clear(&pp);
}

int wdocx_tags(WDoc *d, WPart *part, const char *xml, gboolean paragraph, GtkTextTag *tags[40]) {
  static const char *none = "<w:document xmlns:w=\"" NS_W "\">";
  const char *root = part && part->root ? part->root : d->root_xml ? d->root_xml : none, *e = root + 1;
  while (*e && !strchr(" \t\r\n/>", *e)) e++;
  char *full = g_strdup_printf("%s%s</%.*s>", root, xml, (int)(e - root - 1), root + 1);
  GBytes *b = g_bytes_new_take(full, strlen(full));
  xmlDocPtr x = od_xml_parse(b);
  g_bytes_unref(b);
  xmlNodePtr n = x ? xmlDocGetRootElement(x)->children : NULL;
  while (n && n->next) n = n->next;
  int k = 0;
  if (n) {
    Ctx c = {.d = d, .rels = d->rels};
    if (paragraph) {
      ParaP pp;
      memset(&pp, 0, sizeof pp);
      wp_init(&pp.p);
      GString *extra = g_string_new(NULL);
      parse_ppr(&c, n, &pp, extra);
      k = para_tags(d, &pp, extra, tags);
      g_string_free(extra, TRUE);
      parap_clear(&pp);
    } else k = collect_run_tags(&c, NULL, n, tags, NULL);
  }
  if (x) xmlFreeDoc(x);
  return k;
}

static void parse_borders(xmlNodePtr bd, int *w, const char **col) {
  static const char *names[] = {"top", "left", "bottom", "right", "insideH", "insideV"};
  OD_XML_FOREACH(b, bd) {
    const char *nm = (const char *)b->name;
    int idx = -1;
    for (int i = 0; i < 6; i++) if (!strcmp(nm, names[i])) idx = i;
    if (!strcmp(nm, "start")) idx = 1;
    if (!strcmp(nm, "end")) idx = 3;
    if (idx < 0) continue;
    const char *v = sattr(b, "val");
    if (!v || !strcmp(v, "nil") || !strcmp(v, "none")) { w[idx] = 0; continue; }
    w[idx] = CLAMP(iattr(b, "sz", 4), 2, 255);
    if (!strcmp(v, "double") || !strcmp(v, "triple")) w[idx] |= WB_DOUBLE;
    else if (!strcmp(v, "dotted")) w[idx] |= WB_DOTTED;
    else if (!strncmp(v, "dash", 4) || !strncmp(v, "dotD", 4)) w[idx] |= WB_DASHED;
    const char *cl = sattr(b, "color");
    col[idx] = cl && strcmp(cl, "auto") ? cl : NULL;
  }
}

static void parse_tc(Ctx *c, WTable *t, WRow *row, xmlNodePtr tc) {
  WCell *cell = wtab_cell_new(c->d);
  xmlNodePtr pr = od_xml_child(tc, "tcPr");
  if (pr) {
    cell->tcpr = wx_dump(pr);
    xmlNodePtr k;
    if ((k = od_xml_child(pr, "gridSpan"))) cell->span = MAX(1, iattr(k, "val", 1));
    if ((k = od_xml_child(pr, "vMerge"))) cell->vmerge = sattr(k, "val") == g_intern_string("restart") ? 1 : 2;
    if ((k = od_xml_child(pr, "shd"))) {
      cell->shade = fill_of(k);
    }
    if ((k = od_xml_child(pr, "vAlign"))) {
      cell->valign = valign_of(k);
    }
    if ((k = od_xml_child(pr, "tcBorders"))) {
      int w[6] = {-1, -1, -1, -1, -1, -1};
      const char *col[6] = {0};
      parse_borders(k, w, col);
      for (int i = 0; i < 4; i++) { cell->bdr[i] = w[i]; cell->bdr_col[i] = col[i]; }
    }
    if ((k = od_xml_child(pr, "tcMar"))) {
      xmlNodePtr l = od_xml_child(k, "left"), r = od_xml_child(k, "right");
      if (!l) l = od_xml_child(k, "start");
      if (!r) r = od_xml_child(k, "end");
      if (l) cell->mar_l = iattr(l, "w", 108);
      if (r) cell->mar_r = iattr(r, "w", 108);
      if ((l = od_xml_child(k, "top"))) cell->mar_t = iattr(l, "w", 0);
      if ((l = od_xml_child(k, "bottom"))) cell->mar_b = iattr(l, "w", 0);
    }
  }
  if (cell->span < 1) cell->span = 1;
  WBuild cb;
  wb_init(&cb, c->d, cell->buf);
  parse_blocks(c, &cb, tc);
  wb_done(&cb);
  g_ptr_array_add(row->cells, cell);
}

static char *wrap_open(xmlNodePtr k) {
  char *x = wx_dump(k);
  GString *open = g_string_new(NULL);
  g_string_append_len(open, x, strchr(x, '>') + 1 - x);
  g_free(x);
  OD_XML_FOREACH(q, k) if (g_str_has_suffix((const char *)q->name, "Pr")) { x = wx_dump(q); g_string_append(open, x); g_free(x); }
  if (od_xml_is(k, "sdt")) g_string_append(open, "<w:sdtContent>");
  return g_string_free(open, FALSE);
}

static WWrap *wrap_new(WDoc *d, xmlNodePtr k, WWrap *up) {
  WWrap *w = g_new0(WWrap, 1);
  w->up = up;
  w->open = wrap_open(k);
  w->close = g_strdup(od_xml_is(k, "sdt") ? "</w:sdtContent></w:sdt>" : "</w:customXml>");
  if (!d->wraps) d->wraps = g_ptr_array_new();
  g_ptr_array_add(d->wraps, w);
  return w;
}

static gboolean holds(xmlNodePtr n, const char *name) {
  OD_XML_FOREACH(k, n) if (od_xml_is(k, name) || ((od_xml_is(k, "sdt") || od_xml_is(k, "sdtContent") || od_xml_is(k, "customXml")) && holds(k, name))) return TRUE;
  return FALSE;
}

static void keep_raw(char **pre, xmlNodePtr k) {
  if (od_xml_is(k, "proofErr")) return;
  char *x = wx_dump(k), *s = g_strconcat(*pre ? *pre : "", x, NULL);
  g_free(x);
  g_free(*pre);
  *pre = s;
}

static void parse_cells(Ctx *c, WTable *t, WRow *row, xmlNodePtr parent, WWrap *up, char **pre) {
  OD_XML_FOREACH(k, parent) {
    if (od_xml_is(k, "tc")) {
      parse_tc(c, t, row, k);
      WCell *cell = row->cells->pdata[row->cells->len - 1];
      cell->wrap = up;
      cell->pre = *pre;
      *pre = NULL;
    } else if ((od_xml_is(k, "sdt") || od_xml_is(k, "customXml")) && holds(k, "tc")) {
      WWrap *w = wrap_new(c->d, k, up);
      w->pre = *pre;
      *pre = NULL;
      parse_cells(c, t, row, od_xml_is(k, "sdt") ? od_xml_child(k, "sdtContent") : k, w, pre);
      w->post = *pre;
      *pre = NULL;
    } else if (!g_str_has_suffix((const char *)k->name, "Pr") && !od_xml_is(k, "tblPrEx")) keep_raw(pre, k);
  }
}

static void parse_tr(Ctx *c, WTable *t, xmlNodePtr tr) {
  WRow *row = g_new0(WRow, 1);
  row->cells = g_ptr_array_new();
  OD_XML_FOREACH(k, tr) {
    const char *nm = (const char *)k->name;
    if (!strcmp(nm, "trPr")) {
      row->trpr = wx_dump(k);
      if (strstr(row->trpr, "<w:ins ") || strstr(row->trpr, "<w:del ")) c->d->has_rev = TRUE;
      xmlNodePtr h = od_xml_child(k, "trHeight");
      if (h) {
        int v = iattr(h, "val", 0);
        const char *rule = sattr(h, "hRule");
        if (rule && !strcmp(rule, "exact")) row->exact_h = v; else row->min_h = v;
      }
      xmlNodePtr q;
      if ((q = od_xml_child(k, "tblHeader"))) row->header = on(q);
      if ((q = od_xml_child(k, "cantSplit"))) row->cant_split = on(q);
      if ((q = od_xml_child(k, "gridBefore"))) row->before = CLAMP(iattr(q, "val", 0), 0, 60);
    } else if (!strcmp(nm, "tblPrEx")) row->prex = wx_dump(k);
  }
  parse_cells(c, t, row, tr, NULL, &row->tail);
  g_ptr_array_add(t->rows, row);
}

static void parse_rows(Ctx *c, WTable *t, xmlNodePtr parent, WWrap *up) {
  OD_XML_FOREACH(k, parent) {
    if (od_xml_is(k, "tr")) {
      parse_tr(c, t, k);
      WRow *row = t->rows->pdata[t->rows->len - 1];
      row->wrap = up;
      row->pre = t->tail;
      t->tail = NULL;
    } else if ((od_xml_is(k, "sdt") || od_xml_is(k, "customXml")) && holds(k, "tr"))
      {
      WWrap *w = wrap_new(c->d, k, up);
      w->pre = t->tail;
      t->tail = NULL;
      parse_rows(c, t, od_xml_is(k, "sdt") ? od_xml_child(k, "sdtContent") : k, w);
      w->post = t->tail;
      t->tail = NULL;
    }
    else if (!g_str_has_suffix((const char *)k->name, "Pr") && !od_xml_is(k, "tblGrid")) keep_raw(&t->tail, k);
  }
}

static WObj *parse_tbl(Ctx *c, xmlNodePtr tbl) {
  WDoc *d = c->d;
  WTable *t = wtab_new();
  t->mar_l = t->mar_r = 108;
  xmlNodePtr pr = od_xml_child(tbl, "tblPr");
  if (pr) {
    t->tblpr = wx_dump(pr);
    xmlNodePtr k;
    const char *style = (k = od_xml_child(pr, "tblStyle")) ? sattr(k, "val") : NULL;
    WStyle *s = style ? ws_get(d, style) : NULL;
    if (!s) {
      GHashTableIter it; gpointer kk, v;
      g_hash_table_iter_init(&it, d->styles);
      while (g_hash_table_iter_next(&it, &kk, &v))
        if (((WStyle *)v)->type == WS_TABLE && ((WStyle *)v)->is_default) s = v;
    }
    t->style = s;
    t->look = WLOOK_FIRSTROW | WLOOK_FIRSTCOL | WLOOK_NOV;
    if ((k = od_xml_child(pr, "tblLook"))) {
      static const struct { const char *n; guint bit; } a[] = {{"firstRow", WLOOK_FIRSTROW}, {"lastRow", WLOOK_LASTROW}, {"firstColumn", WLOOK_FIRSTCOL},
                                                               {"lastColumn", WLOOK_LASTCOL}, {"noHBand", WLOOK_NOH}, {"noVBand", WLOOK_NOV}};
      const char *v = sattr(k, "val");
      t->look = v ? strtoul(v, NULL, 16) : 0;
      for (guint i = 0; i < G_N_ELEMENTS(a); i++) {
        if (!(v = sattr(k, a[i].n))) continue;
        if (!strcmp(v, "1") || !strcmp(v, "true") || !strcmp(v, "on")) t->look |= a[i].bit; else t->look &= ~a[i].bit;
      }
    }
    wtab_use_style(d, t);
    if ((k = od_xml_child(pr, "tblBorders"))) {
      int w[6] = {-1, -1, -1, -1, -1, -1};
      const char *col[6] = {0};
      parse_borders(k, w, col);
      for (int i = 0; i < 6; i++) if (w[i] >= 0) { t->bdr[i] = w[i]; t->bdr_col[i] = col[i]; t->own_bdr |= 1u << i; }
    }
    if ((k = od_xml_child(pr, "tblInd"))) t->ind = iattr(k, "w", 0);
    if ((k = od_xml_child(pr, "jc"))) t->jc = MAX(0, jc_val(sattr(k, "val")));
    if ((k = od_xml_child(pr, "tblCellMar"))) {
      xmlNodePtr l = od_xml_child(k, "left"), r = od_xml_child(k, "right");
      if (!l) l = od_xml_child(k, "start");
      if (!r) r = od_xml_child(k, "end");
      if (l) t->mar_l = iattr(l, "w", 108);
      if (r) t->mar_r = iattr(r, "w", 108);
      if ((l = od_xml_child(k, "top"))) t->mar_t = iattr(l, "w", 0);
      if ((l = od_xml_child(k, "bottom"))) t->mar_b = iattr(l, "w", 0);
    }
  }
  xmlNodePtr grid = od_xml_child(tbl, "tblGrid");
  OD_XML_FOREACH(gc, grid) if (od_xml_is(gc, "gridCol")) { int w = iattr(gc, "w", 0); g_array_append_val(t->cols, w); }
  parse_rows(c, t, tbl, NULL);
  wtab_finish(t);
  WObj *o = wo_new(WO_TABLE);
  o->table = t;
  return o;
}

static void block_line(Ctx *c, WBuild *wb, WObj *o) {
  int ind = o->table ? o->table->ind : 0, jc = o->table ? o->table->jc : 0;
  GtkTextTag *bt = wt_block(c->d, ind, jc);
  GtkTextIter e;
  gtk_text_buffer_get_end_iter(wb->b, &e);
  if (!gtk_text_iter_starts_line(&e)) wb_para(wb, NULL, 0, NULL, 0);
  wb_obj(wb, o, &bt, 1);
  wb_para(wb, &bt, 1, NULL, 0);
}

static void mark_obj(WBuild *wb, const char *xml, int mark) {
  WObj *o = wo_new(WO_RAW);
  o->xml = g_strdup(xml);
  o->block = TRUE;
  o->mark = mark;
  wb_obj(wb, o, NULL, 0);
  wo_unref(o);
}

static void parse_blocks(Ctx *c, WBuild *wb, xmlNodePtr parent) {
  c->depth++;
  OD_XML_FOREACH(k, parent) {
    const char *nm = (const char *)k->name;
    if (c->depth > 24 && strcmp(nm, "p")) nm = "";
    if (!strcmp(nm, "p")) parse_para(c, wb, k);
    else if (!strcmp(nm, "tbl")) {
      WObj *o = parse_tbl(c, k);
      block_line(c, wb, o);
      wo_unref(o);
    }
    else if (!strcmp(nm, "sdt") || !strcmp(nm, "customXml")) {
      xmlNodePtr content = nm[0] == 's' ? od_xml_child(k, "sdtContent") : k;
      char *x = wx_dump(k);
      if (!content || !strstr(x, "<w:p")) {
        WObj *o = wo_new(WO_BLOCKRAW);
        o->xml = x;
        block_line(c, wb, o);
        wo_unref(o);
        continue;
      }
      g_free(x);
      x = wrap_open(k);
      mark_obj(wb, x, 1);
      g_free(x);
      parse_blocks(c, wb, content);
      mark_obj(wb, content != k ? "</w:sdtContent></w:sdt>" : "</w:customXml>", -1);
    }
    else if (!strcmp(nm, "sectPr") || !strcmp(nm, "tcPr") || g_str_has_suffix(nm, "Pr")) continue;
    else if (!strcmp(nm, "bookmarkStart") || !strcmp(nm, "bookmarkEnd") || !strcmp(nm, "commentRangeStart") ||
             !strcmp(nm, "commentRangeEnd") || !strcmp(nm, "permStart") || !strcmp(nm, "permEnd") || !strcmp(nm, "proofErr")) {
      if (!strcmp(nm, "proofErr")) continue;
      WObj *o = raw_obj(k, FALSE, NULL);
      o->block = TRUE;
      wb_obj(wb, o, NULL, 0);
      wo_unref(o);
    }
    else {
      WObj *o = wo_new(WO_BLOCKRAW);
      o->xml = wx_dump(k);
      block_line(c, wb, o);
      wo_unref(o);
    }
  }
  c->depth--;
}

static char *main_part(OdZip *zip) {
  GBytes *b = od_zip_get(zip, "_rels/.rels");
  xmlDocPtr x = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  char *r = NULL;
  if (x) {
    OD_XML_FOREACH(n, xmlDocGetRootElement(x)) {
      char *type = od_xml_attr(n, "Type");
      if (type && g_str_has_suffix(type, "/officeDocument") && !r) {
        char *t = od_xml_attr(n, "Target");
        r = g_strdup(t && t[0] == '/' ? t + 1 : t);
        g_free(t);
      }
      g_free(type);
    }
    xmlFreeDoc(x);
  }
  if (!r || !od_zip_has(zip, r)) { g_free(r); r = g_strdup("word/document.xml"); }
  return r;
}

static char *root_tag(GBytes *b, const char *stop) {
  gsize len;
  const char *p = g_bytes_get_data(b, &len), *end = p + len;
  if (len > 5 && !strncmp(p, "<?xml", 5)) { const char *q = g_strstr_len(p, len, "?>"); if (q) p = q + 2; }
  while (p + 4 < end && !(*p == '<' && g_ascii_isalpha(p[1]))) {
    if (!strncmp(p, "<!--", 4)) { const char *q = g_strstr_len(p, end - p, "-->"); if (!q) return NULL; p = q; }
    p++;
  }
  const char *e = memchr(p, '>', end - p);
  if (!e) return NULL;
  if (stop) { const char *q = g_strstr_len(e, end - e, stop); if (q) e = q - 1; }
  return g_strndup(p, e + 1 - p);
}

static void flow_blocks(Ctx *c, WFlow *f, xmlNodePtr parent) {
  WBuild wb;
  wb_init(&wb, c->d, f->b);
  parse_blocks(c, &wb, parent);
  wb_done(&wb);
}

static void enter_part(Ctx *c, WPart *p) {
  c->d->build_part = p;
  c->rels = p ? p->rels : c->d->rels;
}

static void note_hints(WDoc *d, GBytes *b) {
  gsize n;
  const char *p = g_bytes_get_data(b, &n);
  if (!g_strstr_len(p, n, "<w:showingPlcHdr")) return;
  GString *s = g_string_new_len(p, n);
  wd_hints(d, s, FALSE);
  g_string_free(s, TRUE);
}

static void read_notes(Ctx *c, gboolean end) {
  WDoc *d = c->d;
  char *path = g_strdup_printf("%s/%s.xml", c->dir, end ? "endnotes" : "footnotes");
  GBytes *b = od_zip_get(c->zip, path);
  xmlDocPtr x = b ? od_xml_parse(b) : NULL;
  if (x) {
    WPart *p = g_new0(WPart, 1);
    p->path = g_strdup(path);
    p->root = root_tag(b, NULL);
    p->rels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    read_rels(c, path, p->rels);
    d->note_part[end] = p;
    note_hints(d, b);
    enter_part(c, p);
    OD_XML_FOREACH(k, xmlDocGetRootElement(x)) {
      const char *type = sattr(k, "type");
      if (!od_xml_is(k, end ? "endnote" : "footnote") || (type && strcmp(type, "normal"))) continue;
      WNote *n = wn_new(d, end);
      n->id = iattr(k, "id", n->id);
      n->xml = wx_dump(k);
      flow_blocks(c, n->flow, k);
      g_hash_table_insert(c->notes, g_strdup_printf("%c%d", end ? 'e' : 'f', n->id), n);
    }
    enter_part(c, NULL);
    xmlFreeDoc(x);
  }
  if (b) g_bytes_unref(b);
  g_free(path);
}

static void read_hf(Ctx *c) {
  WDoc *d = c->d;
  for (guint i = 0; i < c->hf->len; i++) {
    char *path = part_path(c, c->hf->pdata[i]);
    GBytes *b = od_zip_get(c->zip, path);
    xmlDocPtr x = b ? od_xml_parse(b) : NULL;
    gboolean dup = FALSE;
    for (guint k = 0; k < d->parts->len; k++) if (!strcmp(((WPart *)d->parts->pdata[k])->path, path)) dup = TRUE;
    if (x && !dup) {
      xmlNodePtr root = xmlDocGetRootElement(x);
      WPart *p = g_new0(WPart, 1);
      p->path = g_strdup(path);
      p->root = root_tag(b, NULL);
      p->footer = od_xml_is(root, "ftr");
      p->rels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
      read_rels(c, path, p->rels);
      g_ptr_array_add(d->parts, p);
      note_hints(d, b);
      enter_part(c, p);
      p->flow = wf_new(d, p);
      flow_blocks(c, p->flow, root);
      enter_part(c, NULL);
    }
    if (x) xmlFreeDoc(x);
    if (b) g_bytes_unref(b);
    g_free(path);
  }
}

static GPtrArray *font_dirs;

static void drop_fonts(void) {
  for (guint i = 0; i < font_dirs->len; i++) {
    GDir *dir = g_dir_open(font_dirs->pdata[i], 0, NULL);
    const char *n;
    while (dir && (n = g_dir_read_name(dir))) { char *f = g_build_filename(font_dirs->pdata[i], n, NULL); g_unlink(f); g_free(f); }
    if (dir) g_dir_close(dir);
    g_rmdir(font_dirs->pdata[i]);
  }
}

static gboolean font_key(const char *guid, guint8 key[16]) {
  int n = 0;
  for (const char *p = guid; *p && n < 32; p++) {
    int v = g_ascii_xdigit_value(*p);
    if (v < 0) continue;
    if (n % 2 == 0) key[15 - n / 2] = v << 4; else key[15 - n / 2] |= v;
    n++;
  }
  return n == 32;
}

static void read_fonts(Ctx *c) {
  char *path = g_strdup_printf("%s/fontTable.xml", c->dir);
  GBytes *b = od_zip_get(c->zip, path);
  if (b && g_bytes_get_size(b) && g_strstr_len(g_bytes_get_data(b, NULL), g_bytes_get_size(b), ":embed")) {
    xmlDocPtr x = od_xml_parse(b);
    GHashTable *rels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    read_rels(c, path, rels);
    static const char *els[] = {"embedRegular", "embedBold", "embedItalic", "embedBoldItalic"};
    char *dir = NULL;
    int added = 0;
    OD_XML_FOREACH(f, x ? xmlDocGetRootElement(x) : NULL)
      for (int i = 0; i < 4; i++) {
        xmlNodePtr e = od_xml_child(f, els[i]);
        char *rid = e ? od_xml_attr(e, "id") : NULL, *guid = e ? od_xml_attr(e, "fontKey") : NULL;
        char *fp = rid ? part_path(c, g_hash_table_lookup(rels, rid)) : NULL;
        GBytes *fb = fp ? od_zip_get(c->zip, fp) : NULL;
        guint8 key[16] = {0};
        gsize len = 0;
        if (fb && g_bytes_get_size(fb) > 32) {
          guint8 *data = g_bytes_unref_to_data(fb, &len);
          if (guid && font_key(guid, key)) for (int k = 0; k < 32; k++) data[k] ^= key[k % 16];
          char *out = od_safe_font(data, len);
          if (!out && !dir) {
            dir = g_dir_make_tmp("docs-fonts-XXXXXX", NULL);
            if (!font_dirs) { font_dirs = g_ptr_array_new(); atexit(drop_fonts); }
            if (dir) g_ptr_array_add(font_dirs, dir);
          }
          gboolean here = out != NULL;
          if (!out && dir) out = g_strdup_printf("%s/%d.ttf", dir, added);
          if (out && (here || g_file_set_contents(out, (char *)data, len, NULL)) && FcConfigAppFontAddFile(NULL, (const FcChar8 *)out)) added++;
          g_free(out);
          g_free(data);
        } else if (fb) g_bytes_unref(fb);
        g_free(rid); g_free(guid); g_free(fp);
      }
    if (added) {
      c->d->fmap = pango_cairo_font_map_new();
    }
    g_hash_table_unref(rels);
    if (x) xmlFreeDoc(x);
  }
  if (b) g_bytes_unref(b);
  g_free(path);
}

gboolean wdocx_read(WDoc *d, const char *path, GError **error) {
  OdZip *zip = od_zip_open(path, error);
  if (!zip) return FALSE;
  char *main = main_part(zip);
  GBytes *bytes = od_zip_get(zip, main);
  xmlDocPtr x = bytes ? od_xml_parse(bytes) : NULL;
  if (!x) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, bytes ? _("Документ повреждён") : _("В файле нет текста документа"));
    if (bytes) g_bytes_unref(bytes);
    g_free(main);
    od_zip_free(zip);
    return FALSE;
  }
  Ctx c = {d, zip, g_path_get_dirname(main), d->rels, g_ptr_array_new_with_free_func(g_free),
           g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL)};
  read_rels(&c, main, d->rels);
  read_theme(&c);
  read_settings(&c);
  read_fonts(&c);
  read_styles(&c);
  read_numbering(&c);
  if (!d->def_pstyle) {
    WStyle *n = g_hash_table_lookup(d->styles, "Normal");
    if (n) d->def_pstyle = g_strdup("Normal");
  }
  d->root_xml = root_tag(bytes, "<w:body");
  if (d->root_xml && !g_str_has_prefix(d->root_xml, "<w:")) g_clear_pointer(&d->root_xml, g_free);
  note_hints(d, bytes);
  g_bytes_unref(bytes);
  xmlNodePtr root = xmlDocGetRootElement(x);
  xmlNodePtr bodyn = od_xml_child(root, "body");
  xmlNodePtr sect = bodyn ? od_xml_child(bodyn, "sectPr") : NULL;
  if (sect) { d->body_sectpr = wx_dump(sect); read_sect(d, sect); }
  if (d->cm_path) {
    GBytes *cb = od_zip_get(zip, d->cm_path), *eb = d->cmx_path ? od_zip_get(zip, d->cmx_path) : NULL;
    char *rt = cb ? root_tag(cb, NULL) : NULL;
    wc_read(d, cb, eb, rt);
    g_free(rt);
    if (cb) g_bytes_unref(cb);
    if (eb) g_bytes_unref(eb);
  }
  read_notes(&c, FALSE);
  read_notes(&c, TRUE);
  read_hf(&c);
  if (bodyn) flow_blocks(&c, d->body, bodyn);
  xmlFreeDoc(x);
  wd_set_src(d, path);
  g_free(main);
  g_free(c.dir);
  g_ptr_array_unref(c.hf);
  g_hash_table_unref(c.notes);
  od_zip_free(zip);
  return TRUE;
}
