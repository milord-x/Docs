#include "word.h"
#include "util.h"
#include <string.h>
#include <stdlib.h>

#define NS_W "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
#define NS_R "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define NS_WP "http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing"
#define NS_A "http://schemas.openxmlformats.org/drawingml/2006/main"
#define NS_PIC "http://schemas.openxmlformats.org/drawingml/2006/picture"
#define REL_BASE "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"

typedef struct {
  GString *add;
  int next_rid;
  GHashTable *url_rid;
  GHashTable *img_name;
  GHashTable *rels;
} PRels;

typedef struct {
  WDoc *d;
  OdZip *zip;
  gboolean kept;
  PRels main, *cur;
  WPart *part;
  GPtrArray *subs;
  GHashTable *skip;
  GHashTable *out;
  GPtrArray *overrides;
  GHashTable *media;
  GHashTable *exts;
  GPtrArray *img_done;
  int docpr;
  char *main_dir;
  int top_id;
} WCtx;

static void esc(GString *s, const char *t, gssize len) {
  char *e = g_markup_escape_text(t, len);
  g_string_append(s, e);
  g_free(e);
}

static const char *RPR_ORDER[] = {
  "rStyle", "rFonts", "b", "bCs", "i", "iCs", "caps", "smallCaps", "strike", "dstrike", "outline", "shadow",
  "emboss", "imprint", "noProof", "snapToGrid", "vanish", "webHidden", "color", "spacing", "w", "kern",
  "position", "sz", "szCs", "highlight", "u", "effect", "bdr", "shd", "fitText", "vertAlign", "rtl", "cs",
  "em", "lang", "eastAsianLayout", "specVanish", "oMath", "rPrChange", NULL};

static const char *PPR_ORDER[] = {
  "pStyle", "keepNext", "keepLines", "pageBreakBefore", "framePr", "widowControl", "numPr",
  "suppressLineNumbers", "pBdr", "shd", "tabs", "suppressAutoHyphens", "kinsoku", "wordWrap",
  "overflowPunct", "topLinePunct", "autoSpaceDE", "autoSpaceDN", "bidi", "adjustRightInd", "snapToGrid",
  "spacing", "ind", "contextualSpacing", "mirrorIndents", "suppressOverlap", "jc", "textDirection",
  "textAlignment", "textboxTightWrap", "outlineLvl", "divId", "cnfStyle", "rPr", "sectPr", "pPrChange", NULL};

typedef struct { int order; const char *name; char *xml; } PEl;

static int order_of(const char **tab, const char *name) {
  int n = 0;
  for (; tab[n]; n++) if (!strcmp(tab[n], name)) return 2 * n;
  return n && g_str_has_suffix(tab[n - 1], "Change") ? 2 * n - 3 : 2000;
}

static void el_add(GArray *a, const char **tab, const char *name, char *xml) {
  for (guint i = 0; i < a->len; i++) {
    PEl *e = &g_array_index(a, PEl, i);
    if (!strcmp(e->name, name)) { g_free(xml); return; }
  }
  PEl e = {order_of(tab, name), g_intern_string(name), xml};
  g_array_append_val(a, e);
}

static void el_extra(GArray *a, const char **tab, const char *extra) {
  if (!extra) return;
  char **items = g_strsplit(extra, "\x01", -1);
  for (char **it = items; *it; it++) {
    char *sep = strchr(*it, '\x02');
    if (!sep) continue;
    *sep = 0;
    el_add(a, tab, *it, g_strdup(sep + 1));
  }
  g_strfreev(items);
}

static int el_cmp(gconstpointer a, gconstpointer b) { return ((const PEl *)a)->order - ((const PEl *)b)->order; }

static void el_flush(GString *s, GArray *a, const char *wrap) {
  if (!a->len) { g_array_unref(a); return; }
  for (guint i = 1; i < a->len; i++) {
    PEl x = g_array_index(a, PEl, i);
    int j = i - 1;
    while (j >= 0 && el_cmp(&g_array_index(a, PEl, j), &x) > 0) {
      g_array_index(a, PEl, j + 1) = g_array_index(a, PEl, j);
      j--;
    }
    g_array_index(a, PEl, j + 1) = x;
  }
  g_string_append_printf(s, "<w:%s>", wrap);
  for (guint i = 0; i < a->len; i++) {
    PEl *e = &g_array_index(a, PEl, i);
    g_string_append(s, e->xml);
    g_free(e->xml);
  }
  g_string_append_printf(s, "</w:%s>", wrap);
  g_array_unref(a);
}

static char *attr_val(const char *name, const char *v) {
  char *e = g_markup_escape_text(v, -1);
  char *r = g_strdup_printf("<w:%s w:val=\"%s\"/>", name, e);
  g_free(e);
  return r;
}

static char *onoff(const char *name, int v) {
  return v ? g_strdup_printf("<w:%s/>", name) : g_strdup_printf("<w:%s w:val=\"0\"/>", name);
}

static const char *chg_of(GSList *tags, WKind k) {
  for (; tags; tags = tags->next) { WTag *t = wt_info(tags->data); if (t && t->kind == k) return t->s; }
  return NULL;
}

static char *rpr_xml(WDoc *d, GSList *tags) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(PEl));
  const char *extra = NULL;
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t && t->kind == WK_REXTRA) extra = t->s;
  }
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (!t) continue;
    if (t->raw) {
      const char *n = t->kind == WK_COLOR ? "color" : t->kind == WK_UNDERLINE ? "u" : t->kind == WK_SHADE ? "shd" : NULL;
      if (n) { el_add(a, RPR_ORDER, n, g_strdup(t->raw)); continue; }
    }
    switch (t->kind) {
    case WK_RSTYLE: el_add(a, RPR_ORDER, "rStyle", attr_val("rStyle", t->s)); break;
    case WK_FONT: if (t->s) el_add(a, RPR_ORDER, "rFonts", g_strdup(t->s)); break;
    case WK_BOLD: el_add(a, RPR_ORDER, "b", onoff("b", t->v[0])); break;
    case WK_ITALIC: el_add(a, RPR_ORDER, "i", onoff("i", t->v[0])); break;
    case WK_SMALLCAPS: el_add(a, RPR_ORDER, "smallCaps", onoff("smallCaps", t->v[0])); break;
    case WK_STRIKE: el_add(a, RPR_ORDER, "strike", onoff("strike", t->v[0])); break;
    case WK_HIDDEN: el_add(a, RPR_ORDER, "vanish", onoff("vanish", t->v[0])); break;
    case WK_COLOR: el_add(a, RPR_ORDER, "color", attr_val("color", t->s)); break;
    case WK_SIZE:
      el_add(a, RPR_ORDER, "sz", g_strdup_printf("<w:sz w:val=\"%d\"/>", t->v[0]));
      break;
    case WK_HIGHLIGHT: el_add(a, RPR_ORDER, "highlight", attr_val("highlight", t->s)); break;
    case WK_UNDERLINE: el_add(a, RPR_ORDER, "u", attr_val("u", t->s)); break;
    case WK_SHADE: el_add(a, RPR_ORDER, "shd", g_strdup_printf("<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%s\"/>", t->s)); break;
    case WK_VALIGN:
      el_add(a, RPR_ORDER, "vertAlign", attr_val("vertAlign", t->v[0] == 1 ? "superscript" : t->v[0] == 2 ? "subscript" : "baseline"));
      break;
    default: break;
    }
  }
  el_extra(a, RPR_ORDER, extra);
  const char *chg = chg_of(tags, WK_RCHG);
  if (chg && chg_of(tags, WK_DEL) && wr_who(chg) == wr_who(chg_of(tags, WK_DEL))) {
    const char *o = strstr(chg, "<w:rPr>"), *z = g_strrstr(chg, "</w:rPr>");
    char *was = o && z > o ? g_strndup(o, z + 8 - o) : NULL;
    for (guint i = 0; i < a->len; i++) g_free(g_array_index(a, PEl, i).xml);
    g_array_unref(a);
    return was;
  }
  if (chg) el_add(a, RPR_ORDER, "rPrChange", g_strdup(chg));
  if (!a->len) { g_array_unref(a); return NULL; }
  GString *s = g_string_new(NULL);
  el_flush(s, a, "rPr");
  return g_string_free(s, FALSE);
}

static const char *jc_name(int jc) { return jc == 1 ? "center" : jc == 2 ? "right" : jc == 3 ? "both" : "left"; }

static char *sect_out(WDoc *d, const char *xml);

static void ppr_xml(WDoc *d, GString *s, GSList *tags, GSList *mark_tags, gboolean mark, gboolean plain) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(PEl));
  const char *extra = NULL;
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (!t) continue;
    switch (t->kind) {
    case WK_PSTYLE:
      if (strcmp(t->s, ws_default_para(d))) el_add(a, PPR_ORDER, "pStyle", attr_val("pStyle", t->s));
      break;
    case WK_NUM:
      el_add(a, PPR_ORDER, "numPr", g_strdup_printf("<w:numPr><w:ilvl w:val=\"%d\"/><w:numId w:val=\"%d\"/></w:numPr>",
                                                    MAX(0, t->v[1]), MAX(0, t->v[0])));
      break;
    case WK_JC: el_add(a, PPR_ORDER, "jc", t->raw ? g_strdup(t->raw) : attr_val("jc", jc_name(t->v[0]))); break;
    case WK_IND: {
      if (t->s) { el_add(a, PPR_ORDER, "ind", g_strdup(t->s)); break; }
      GString *x = g_string_new("<w:ind");
      if (t->v[0] != WUNSET) g_string_append_printf(x, " w:left=\"%d\"", t->v[0]);
      if (t->v[1] != WUNSET) g_string_append_printf(x, " w:right=\"%d\"", t->v[1]);
      if (t->v[2] != WUNSET) {
        if (t->v[2] < 0) g_string_append_printf(x, " w:hanging=\"%d\"", -t->v[2]);
        else g_string_append_printf(x, " w:firstLine=\"%d\"", t->v[2]);
      }
      g_string_append(x, "/>");
      el_add(a, PPR_ORDER, "ind", g_string_free(x, FALSE));
      break;
    }
    case WK_SPACING: {
      if (t->s) { el_add(a, PPR_ORDER, "spacing", g_strdup(t->s)); break; }
      GString *x = g_string_new("<w:spacing");
      if (t->v[0] != WUNSET) g_string_append_printf(x, " w:before=\"%d\"", t->v[0]);
      if (t->v[1] != WUNSET) g_string_append_printf(x, " w:after=\"%d\"", t->v[1]);
      if (t->v[2] != WUNSET && t->v[2] > 0)
        g_string_append_printf(x, " w:line=\"%d\" w:lineRule=\"%s\"", t->v[2], t->v[3] == 1 ? "exact" : t->v[3] == 2 ? "atLeast" : "auto");
      g_string_append(x, "/>");
      el_add(a, PPR_ORDER, "spacing", g_string_free(x, FALSE));
      break;
    }
    case WK_PEXTRA: extra = t->s; break;
    case WK_SECT: if (!plain) el_add(a, PPR_ORDER, "sectPr", sect_out(d, t->s)); break;
    default: break;
    }
  }
  el_extra(a, PPR_ORDER, extra);
  if (plain) {
    for (guint i = 0; i < a->len; i++) if (!strcmp(g_array_index(a, PEl, i).name, "rPr")) { g_free(g_array_index(a, PEl, i).xml); g_array_remove_index(a, i); break; }
    el_flush(s, a, "pPr");
    return;
  }
  const char *chg = mark ? chg_of(tags, WK_PCHG) : NULL;
  if (chg) el_add(a, PPR_ORDER, "pPrChange", g_strdup(chg));
  PEl *rp = NULL;
  for (guint i = 0; i < a->len; i++) if (!strcmp(g_array_index(a, PEl, i).name, "rPr")) rp = &g_array_index(a, PEl, i);
  char *own = !rp && mark_tags ? rpr_xml(d, mark_tags) : NULL;
  GString *rev = g_string_new(NULL);
  for (int k = WK_INS; mark && k <= WK_DEL; k++)
    for (GSList *l = tags; l; l = l->next) { WTag *t = wt_info(l->data); if (t && (int)t->kind == k) g_string_append_printf(rev, "<%s/>", t->s); }
  if (rev->len) {
    char *was = rp ? rp->xml : own, *gt = was ? strchr(was, '>') : NULL;
    char *now = gt && gt[-1] != '/' ? g_strdup_printf("%.*s%s%s", (int)(gt + 1 - was), was, rev->str, gt + 1) : g_strdup_printf("<w:rPr>%s</w:rPr>", rev->str);
    g_free(was);
    if (rp) rp->xml = now; else own = now;
  }
  g_string_free(rev, TRUE);
  if (rp && mark && (chg = chg_of(tags, WK_RCHG))) {
    char *z = g_strrstr(rp->xml, "</w:rPr>"), *now = z ? g_strdup_printf("%.*s%s</w:rPr>", (int)(z - rp->xml), rp->xml, chg) : g_strdup_printf("<w:rPr>%s</w:rPr>", chg);
    g_free(rp->xml);
    rp->xml = now;
  }
  if (own) el_add(a, PPR_ORDER, "rPr", own);
  el_flush(s, a, "pPr");
}

char *wdocx_props(WDoc *d, GSList *tags, gboolean paragraph) {
  GSList *l = NULL;
  for (GSList *i = tags; i; i = i->next) { WTag *t = wt_info(i->data); if (t && t->kind != WK_RCHG && t->kind != WK_PCHG) l = g_slist_prepend(l, i->data); }
  l = g_slist_reverse(l);
  char *r;
  if (paragraph) {
    GString *s = g_string_new(NULL);
    ppr_xml(d, s, l, NULL, FALSE, TRUE);
    r = g_string_free(s, FALSE);
  } else r = rpr_xml(d, l);
  g_slist_free(l);
  return r && *r ? r : (g_free(r), g_strdup(paragraph ? "<w:pPr/>" : "<w:rPr/>"));
}

static const char *link_rid(WCtx *c, const char *url) {
  PRels *r = c->cur;
  const char *rid = g_hash_table_lookup(r->url_rid, url);
  if (rid) return rid;
  char *id = g_strdup_printf("rId%d", r->next_rid++);
  char *eu = g_markup_escape_text(url, -1);
  g_string_append_printf(r->add, "<Relationship Id=\"%s\" Type=\"" REL_BASE "hyperlink\" Target=\"%s\" TargetMode=\"External\"/>", id, eu);
  g_free(eu);
  g_hash_table_insert(r->url_rid, g_strdup(url), id);
  return id;
}

static char *image_xml(WCtx *c, WObj *o) {
  PRels *r = c->cur;
  const char *rid = g_hash_table_lookup(r->img_name, o);
  if (!rid) {
    char *name = NULL, *part = NULL;
    do {
      g_free(name);
      g_free(part);
      name = g_strdup_printf("media/docsimg%d.%s", ++c->d->img_count, o->img_ext ? o->img_ext : "png");
      part = g_strdup_printf("%s/%s", c->main_dir, name);
    } while (g_hash_table_contains(c->media, part) || (c->zip && od_zip_has(c->zip, part)));
    g_hash_table_insert(c->media, part, g_bytes_ref(o->img));
    g_hash_table_add(c->exts, (gpointer)g_intern_string(o->img_ext ? o->img_ext : "png"));
    char *id = g_strdup_printf("rId%d", r->next_rid++);
    g_string_append_printf(r->add, "<Relationship Id=\"%s\" Type=\"" REL_BASE "image\" Target=\"%s\"/>", id, name);
    g_hash_table_insert(r->rels, g_strdup(id), name);
    g_hash_table_insert(r->img_name, o, id);
    rid = id;
  }
  int n = ++c->docpr + 1000;
  return g_strdup_printf(
    "<w:drawing><wp:inline xmlns:wp=\"" NS_WP "\" distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">"
    "<wp:extent cx=\"%d\" cy=\"%d\"/><wp:docPr id=\"%d\" name=\"Picture %d\"/>"
    "<a:graphic xmlns:a=\"" NS_A "\"><a:graphicData uri=\"" NS_PIC "\">"
    "<pic:pic xmlns:pic=\"" NS_PIC "\"><pic:nvPicPr><pic:cNvPr id=\"%d\" name=\"Picture %d\"/><pic:cNvPicPr/></pic:nvPicPr>"
    "<pic:blipFill><a:blip xmlns:r=\"" NS_R "\" r:embed=\"%s\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill>"
    "<pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr>"
    "</pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing>",
    o->g.cx, o->g.cy, n, n, n, n, rid, o->g.cx, o->g.cy);
}

static void write_blocks(WCtx *c, GString *s, GtkTextBuffer *b, gboolean cell);

static gboolean skip_tag(WTag *t) {
  return !t || t->kind == WK_LABEL || t->kind == WK_RAWCH || t->kind == WK_INVIS || t->kind == WK_WRAP || t->kind == WK_WRAPIN || t->kind == WK_INS || t->kind == WK_PCHG || WK_IS_PARA(t->kind) || t->kind == WK_LINK;
}

static const char *rid_of(WDoc *d, const char *path);

static GSList *run_tags(GSList *all) {
  GSList *r = NULL;
  for (GSList *l = all; l; l = l->next) if (!skip_tag(wt_info(l->data))) r = g_slist_prepend(r, l->data);
  return g_slist_reverse(r);
}

static char *map_rels(WCtx *c, WObj *o) {
  if (o->part == c->part) return g_strdup(o->xml);
  GHashTable *from = o->part ? o->part->rels : c->d->rels;
  GString *s = g_string_new(NULL);
  const char *p = o->xml;
  for (const char *q; (q = strstr(p, " r:"));) {
    const char *v = q + 3;
    while (g_ascii_isalpha(*v)) v++;
    const char *e = *v == '=' && v[1] == '"' ? strchr(v + 2, '"') : NULL;
    if (!e) { g_string_append_len(s, p, q + 3 - p); p = q + 3; continue; }
    char *id = g_strndup(v + 2, e - v - 2);
    const char *target = g_hash_table_lookup(from, id), *rid = target ? g_hash_table_lookup(c->cur->url_rid, target) : NULL;
    if (target && !rid) {
      const char *type = strstr(target, "charts/") ? "chart" : strstr(target, "media/") ? "image" : strstr(target, "embeddings/") ? "oleObject" : "hyperlink";
      char *et = g_markup_escape_text(target, -1), *nid = g_strdup_printf("rId%d", c->cur->next_rid++);
      g_string_append_printf(c->cur->add, "<Relationship Id=\"%s\" Type=\"" REL_BASE "%s\" Target=\"%s\"%s/>", nid, type, et, !strcmp(type, "hyperlink") ? " TargetMode=\"External\"" : "");
      g_free(et);
      g_hash_table_insert(c->cur->url_rid, g_strdup(target), nid);
      rid = nid;
    }
    g_string_append_len(s, p, v + 2 - p);
    g_string_append(s, rid ? rid : id);
    g_free(id);
    p = e;
  }
  g_string_append(s, p);
  return g_string_free(s, FALSE);
}

static char *splice_boxes(WCtx *c, WObj *o) {
  int n = 0, have = 0;
  gboolean edited = FALSE;
  for (guint i = 0; o->shapes && i < o->shapes->len; i++) {
    WShape *s = o->shapes->pdata[i];
    if (!s->flow) continue;
    n++;
    if (g_object_get_data(G_OBJECT(s->flow->b), "od-edited")) edited = TRUE;
  }
  char *xml = map_rels(c, o);
  if (!edited) return xml;
  for (const char *p = xml; (p = strstr(p, "<w:txbxContent>")); p++) have++;
  GString *out = g_string_new(NULL);
  const char *p = xml;
  for (int k = 0; k < have; k++) {
    const char *a = strstr(p, "<w:txbxContent>"), *z = a ? strstr(a, "</w:txbxContent>") : NULL;
    if (!z) break;
    a += strlen("<w:txbxContent>");
    g_string_append_len(out, p, a - p);
    WFlow *f = NULL;
    int want = k % n;
    for (guint i = 0; i < o->shapes->len && !f; i++) { WShape *s = o->shapes->pdata[i]; if (s->flow && !want--) f = s->flow; }
    if (f && g_object_get_data(G_OBJECT(f->b), "od-edited")) write_blocks(c, out, f->b, TRUE);
    else g_string_append_len(out, a, z - a);
    p = z;
  }
  g_string_append(out, p);
  g_free(xml);
  return g_string_free(out, FALSE);
}

typedef struct {
  WCtx *c;
  GString *s;
  GtkTextTag *cur[5];
  gboolean in_link;
  char *run_rpr;
  gboolean in_run;
} PW;

static void close_run(PW *p) {
  if (p->in_run) g_string_append(p->s, "</w:r>");
  p->in_run = FALSE;
  g_free(p->run_rpr);
  p->run_rpr = NULL;
}

static void set_link(PW *p, GSList *all, gboolean bare) {
  static const WKind order[5] = {WK_WRAP, WK_LINK, WK_WRAPIN, WK_INS, WK_DEL};
  GtkTextTag *want[5] = {0};
  for (GSList *l = all; l; l = l->next) {
    WTag *t = wt_info(l->data);
    for (int i = 0; t && i < (bare ? 3 : 5); i++) if (t->kind == order[i]) want[i] = l->data;
  }
  int same = 0;
  while (same < 5 && want[same] == p->cur[same]) same++;
  if (same == 5) return;
  close_run(p);
  for (int i = 4; i >= same; i--) {
    if (p->cur[i] && i > 2) { const char *t = wt_info(p->cur[i])->s; g_string_append_printf(p->s, "</%.*s>", (int)strcspn(t, " "), t); }
    else if (p->cur[i]) g_string_append(p->s, i == 1 ? "</w:hyperlink>" : strchr(wt_info(p->cur[i])->s, '\x02') + 1);
    p->cur[i] = NULL;
  }
  for (int i = same; i < 5; i++) {
    if (!(p->cur[i] = want[i])) continue;
    WTag *t = wt_info(want[i]);
    if (i > 2) { g_string_append_printf(p->s, "<%s>", t->s); continue; }
    if (i != 1) { g_string_append_len(p->s, t->s, strchr(t->s, '\x02') - t->s); continue; }
    if (t->s[0] == '#') {
      g_string_append(p->s, "<w:hyperlink w:anchor=\"");
      esc(p->s, t->s + 1, -1);
      g_string_append_c(p->s, '"');
    } else g_string_append_printf(p->s, "<w:hyperlink r:id=\"%s\"", link_rid(p->c, t->s));
    if (t->raw) g_string_append(p->s, t->raw);
    g_string_append_c(p->s, '>');
  }
}

static void open_run(PW *p, const char *rpr) {
  if (p->in_run && !g_strcmp0(rpr, p->run_rpr)) return;
  close_run(p);
  g_string_append(p->s, "<w:r>");
  if (rpr) g_string_append(p->s, rpr);
  p->run_rpr = g_strdup(rpr);
  p->in_run = TRUE;
}

static gboolean in_del(PW *p) { return p->cur[4] && g_str_has_prefix(wt_info(p->cur[4])->s, "w:del"); }

static void text_out(PW *p, const char *t, int len) {
  const char *e = t + len, *start = t, *el = in_del(p) ? "w:delText" : "w:t";
  gboolean in_t = FALSE;
#define OPEN_T() if (!in_t) { g_string_append_printf(p->s, "<%s xml:space=\"preserve\">", el); in_t = TRUE; }
#define CLOSE_T() if (in_t) { g_string_append_printf(p->s, "</%s>", el); in_t = FALSE; }
  for (const char *q = t; q < e; q = g_utf8_next_char(q)) {
    gunichar ch = g_utf8_get_char(q);
    const char *repl = NULL;
    if (ch == '\t') repl = "<w:tab/>";
    else if (ch == 0x2028) repl = "<w:br/>";
    else if (ch == 0x2011) repl = "<w:noBreakHyphen/>";
    else if (ch == 0xAD) repl = "<w:softHyphen/>";
    else if (ch == 0x2029 || ch == '\r' || (ch < 0x20 && ch != '\n')) repl = "";
    if (!repl) continue;
    if (q > start) { OPEN_T(); esc(p->s, start, q - start); }
    if (*repl) { CLOSE_T(); g_string_append(p->s, repl); }
    start = g_utf8_next_char(q);
  }
  if (e > start) { OPEN_T(); esc(p->s, start, e - start); }
  CLOSE_T();
#undef OPEN_T
#undef CLOSE_T
}

static void raw_out(PW *p, const char *xml) {
  static const char *const names[2][2] = {{"w:instrText", "w:t"}, {"w:delInstrText", "w:delText"}};
  gboolean del = in_del(p);
  const char *box = strstr(xml, "<w:txbxContent");
  for (const char *q; (q = strchr(xml, '<')) && (!box || q < box); ) {
    q += q[1] == '/' ? 2 : 1;
    g_string_append_len(p->s, xml, q - xml);
    size_t n = strcspn(q, " />");
    const char *now = NULL;
    for (int i = 0; i < 2; i++) if (strlen(names[!del][i]) == n && !strncmp(q, names[!del][i], n)) now = names[del][i];
    if (now) g_string_append(p->s, now); else g_string_append_len(p->s, q, n);
    xml = q + n;
  }
  g_string_append(p->s, xml);
}

static void field_out(PW *p, const char *instr, const char *rpr, const char *inner) {
  if (!rpr) rpr = "";
  char *x = g_strdup_printf("<w:r>%s<w:fldChar w:fldCharType=\"begin\"/></w:r><w:r>%s<w:instrText xml:space=\"preserve\">%s</w:instrText></w:r>"
                            "<w:r>%s<w:fldChar w:fldCharType=\"separate\"/></w:r>%s<w:r>%s<w:fldChar w:fldCharType=\"end\"/></w:r>", rpr, rpr, instr, rpr, inner, rpr);
  raw_out(p, x);
  g_free(x);
}

static gboolean simple_out(PW *p, const char *xml) {
  if ((!p->cur[3] && !p->cur[4]) || !g_str_has_prefix(xml, "<w:fldSimple")) return FALSE;
  char in[512];
  const char *a = strchr(xml, '>'), *z = g_strrstr(xml, "</w:fldSimple>");
  if (!a || !wu_attr(xml, "w:fldSimple", "w:instr", in, sizeof in)) return FALSE;
  char *inner = z && z > a ? g_strndup(a + 1, z - a - 1) : g_strdup("");
  field_out(p, in, NULL, inner);
  g_free(inner);
  return TRUE;
}

static gboolean is_anchor(gunichar ch, gpointer p) { (void)p; return ch == 0xFFFC; }

static void write_para(WCtx *c, GString *s, GtkTextBuffer *b, GtkTextIter *ps, GtkTextIter *pe) {
  WDoc *d = c->d;
  GtkTextIter pi = *pe;
  GSList *ptags = NULL, *mtags = NULL;
  if (!gtk_text_iter_is_end(&pi)) {
    ptags = gtk_text_iter_get_tags(&pi);
    mtags = run_tags(ptags);
  } else if (!gtk_text_iter_equal(ps, pe)) {
    GtkTextIter f = *ps;
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&f));
    if (o && o->type == WO_LABEL) gtk_text_iter_forward_char(&f);
    ptags = gtk_text_iter_get_tags(&f);
  }
  GtkTextIter bi = *ps;
  gboolean more = !gtk_text_iter_equal(ps, pe) && (gtk_text_iter_get_char(&bi) == 0xFFFC || gtk_text_iter_forward_find_char(&bi, is_anchor, NULL, pe));
  for (; more && gtk_text_iter_compare(&bi, pe) < 0; more = gtk_text_iter_forward_find_char(&bi, is_anchor, NULL, pe)) {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&bi));
    if (o && o->block && o->xml && !g_hash_table_contains(c->skip, o)) g_string_append(s, o->xml);
  }
  g_string_append(s, "<w:p>");
  if (ptags) ppr_xml(d, s, ptags, mtags, !gtk_text_iter_is_end(&pi), FALSE);
  g_slist_free(ptags);
  g_slist_free(mtags);

  PW p = {c, s, {NULL}, FALSE, NULL, FALSE};
  GtkTextIter it = *ps;
  while (gtk_text_iter_compare(&it, pe) < 0) {
    gunichar ch = gtk_text_iter_get_char(&it);
    if (ch == 0xFFFC) {
      WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
      GSList *all = gtk_text_iter_get_tags(&it);
      if (o) switch (o->type) {
      case WO_LABEL: break;
      case WO_PB:
        set_link(&p, all, FALSE);
        close_run(&p);
        g_string_append_printf(s, "<w:r><w:br w:type=\"%s\"/></w:r>", o->pb_kind ? "column" : "page");
        break;
      case WO_IMAGE:
      case WO_RAW: {
        if (o->block || g_hash_table_contains(c->skip, o)) break;
        if (o->type == WO_RAW && !o->in_run) {
          set_link(&p, all, o->mark != 0);
          close_run(&p);
          if (o->xml && !simple_out(&p, o->xml)) raw_out(&p, o->xml);
          break;
        }
        if (o->field && !o->xml) {
          set_link(&p, all, FALSE);
          close_run(&p);
          GSList *rt = run_tags(all);
          char *rpr = rpr_xml(d, rt);
          g_slist_free(rt);
          if (p.cur[3] || p.cur[4]) {
            char *in = g_strdup_printf("<w:r>%s<w:t>%s</w:t></w:r>", rpr ? rpr : "", o->text ? o->text : "1");
            field_out(&p, o->field == WFLD_PAGE ? " PAGE " : " NUMPAGES ", rpr, in);
            g_free(in);
            g_free(rpr);
            break;
          }
          g_string_append_printf(s, "<w:fldSimple w:instr=\" %s \">", o->field == WFLD_PAGE ? "PAGE" : "NUMPAGES");
          open_run(&p, rpr);
          g_string_append_printf(s, "<w:t>%s</w:t>", o->text ? o->text : "1");
          close_run(&p);
          g_string_append(s, "</w:fldSimple>");
          g_free(rpr);
          break;
        }
        char *x = o->xml ? splice_boxes(c, o) : o->img ? image_xml(c, o) : NULL;
        if (!o->xml && x) { g_ptr_array_add(c->img_done, o); g_ptr_array_add(c->img_done, g_strdup(x)); g_ptr_array_add(c->img_done, c->part); }
        if (x) {
          set_link(&p, all, FALSE);
          GSList *rt = run_tags(all);
          char *rpr = rpr_xml(d, rt);
          g_slist_free(rt);
          close_run(&p);
          open_run(&p, rpr);
          g_string_append(s, x);
          close_run(&p);
          g_free(rpr);
          g_free(x);
        }
        break;
      }
      case WO_NOTE: {
        set_link(&p, all, FALSE);
        GSList *rt = run_tags(all);
        char *rpr = rpr_xml(d, rt);
        g_slist_free(rt);
        open_run(&p, rpr);
        g_free(rpr);
        if (o->xml) g_string_append(s, o->xml);
        else g_string_append_printf(s, "<w:%s w:id=\"%d\"/>", o->note->end ? "endnoteReference" : "footnoteReference", o->note->id);
        break;
      }
      case WO_TABLE:
      case WO_BLOCKRAW:
        break;
      }
      g_slist_free(all);
      gtk_text_iter_forward_char(&it);
      continue;
    }
    GtkTextIter n = it;
    gtk_text_iter_forward_to_tag_toggle(&n, NULL);
    if (gtk_text_iter_compare(&n, pe) > 0) n = *pe;
    GtkTextIter q = it;
    while (gtk_text_iter_compare(&q, &n) < 0 && gtk_text_iter_get_char(&q) != 0xFFFC) gtk_text_iter_forward_char(&q);
    n = q;
    if (gtk_text_iter_equal(&n, &it)) { gtk_text_iter_forward_char(&it); continue; }
    GSList *all = gtk_text_iter_get_tags(&it);
    gboolean label = FALSE;
    const char *rawch = NULL;
    for (GSList *l = all; l; l = l->next) {
      WTag *t = wt_info(l->data);
      if (t && t->kind == WK_LABEL) label = TRUE;
      if (t && t->kind == WK_RAWCH && *t->s) rawch = t->s;
    }
    if (!label) {
      set_link(&p, all, FALSE);
      GSList *rt = run_tags(all);
      char *rpr = rpr_xml(d, rt);
      g_slist_free(rt);
      open_run(&p, rpr);
      g_free(rpr);
      char *txt = gtk_text_iter_get_slice(&it, &n);
      if (rawch) for (glong k = g_utf8_strlen(txt, -1); k > 0; k--) g_string_append(s, rawch);
      else text_out(&p, txt, strlen(txt));
      g_free(txt);
    }
    g_slist_free(all);
    it = n;
  }
  set_link(&p, NULL, FALSE);
  close_run(&p);
  g_string_append(s, "</w:p>");
}

static WWrap *move_wrap(WCtx *c, GString *s, WWrap *from, WWrap *to) {
  GPtrArray *path = g_ptr_array_new();
  for (WWrap *w = to; w; w = w->up) g_ptr_array_insert(path, 0, w);
  for (; from; from = from->up) {
    if (g_ptr_array_find(path, from, NULL)) break;
    if (from->post) g_string_append(s, from->post);
    g_string_append(s, from->close);
    g_hash_table_add(c->skip, from);
  }
  WWrap *now = from;
  for (guint i = 0; i < path->len; i++) {
    WWrap *w = path->pdata[i];
    if (w->up != now || g_hash_table_contains(c->skip, w)) continue;
    if (w->pre) g_string_append(s, w->pre);
    g_string_append(s, w->open);
    now = w;
  }
  g_ptr_array_unref(path);
  return now;
}

static void write_table(WCtx *c, GString *s, WTable *t) {
  g_string_append(s, "<w:tbl>");
  if (t->tblpr) g_string_append(s, t->tblpr);
  else g_string_append(s, "<w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/></w:tblPr>");
  g_string_append(s, "<w:tblGrid>");
  for (guint i = 0; i < t->cols->len; i++) g_string_append_printf(s, "<w:gridCol w:w=\"%d\"/>", g_array_index(t->cols, int, i));
  g_string_append(s, "</w:tblGrid>");
  WWrap *rw = NULL;
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    WWrap *cw = NULL;
    rw = move_wrap(c, s, rw, row->wrap);
    if (row->pre) g_string_append(s, row->pre);
    g_string_append(s, "<w:tr>");
    if (row->prex) g_string_append(s, row->prex);
    if (row->trpr) g_string_append(s, row->trpr);
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *cl = row->cells->pdata[k];
      cw = move_wrap(c, s, cw, cl->wrap);
      if (cl->pre) g_string_append(s, cl->pre);
      g_string_append(s, "<w:tc>");
      if (cl->tcpr) g_string_append(s, cl->tcpr);
      else if (cl->span > 1) g_string_append_printf(s, "<w:tcPr><w:gridSpan w:val=\"%d\"/></w:tcPr>", cl->span);
      write_blocks(c, s, cl->buf, TRUE);
      g_string_append(s, "</w:tc>");
    }
    move_wrap(c, s, cw, NULL);
    if (row->tail) g_string_append(s, row->tail);
    g_string_append(s, "</w:tr>");
  }
  move_wrap(c, s, rw, NULL);
  if (t->tail) g_string_append(s, t->tail);
  g_string_append(s, "</w:tbl>");
}

static void find_orphans(WCtx *c, GtkTextBuffer *b) {
  GPtrArray *marks = g_ptr_array_new(), *flds = g_ptr_array_new();
  GArray *open = g_array_new(FALSE, FALSE, sizeof(guint));
  GtkTextIter i;
  gtk_text_buffer_get_start_iter(b, &i);
  gboolean ok = gtk_text_iter_get_char(&i) == 0xFFFC || gtk_text_iter_forward_find_char(&i, is_anchor, NULL, NULL);
  for (; ok; ok = gtk_text_iter_forward_find_char(&i, is_anchor, NULL, NULL)) {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&i));
    if (!o || o->type != WO_RAW || !o->xml) continue;
    if (o->comment && wc_orphan(c->d, o)) { g_hash_table_add(c->skip, o); continue; }
    if (o->mark > 0) g_ptr_array_add(marks, o);
    else if (o->mark < 0) {
      WObj *m = marks->len ? marks->pdata[marks->len - 1] : NULL;
      if (m && g_str_has_prefix(m->xml, "<w:sdt") == (strstr(o->xml, "sdt>") != NULL)) g_ptr_array_set_size(marks, marks->len - 1);
      else g_hash_table_add(c->skip, o);
    } else if (o->in_run && g_str_has_prefix(o->xml, "<w:fldChar")) {
      if (strstr(o->xml, "\"begin\"")) g_array_append_val(open, flds->len);
      else if (!open->len) { g_hash_table_add(c->skip, o); continue; }
      if (strstr(o->xml, "\"end\"")) {
        g_ptr_array_set_size(flds, g_array_index(open, guint, open->len - 1));
        g_array_set_size(open, open->len - 1);
      } else g_ptr_array_add(flds, o);
    } else if (o->in_run && g_str_has_prefix(o->xml, "<w:instrText")) {
      if (open->len) g_ptr_array_add(flds, o); else g_hash_table_add(c->skip, o);
    }
  }
  for (guint k = 0; k < marks->len; k++) g_hash_table_add(c->skip, marks->pdata[k]);
  for (guint k = 0; k < flds->len; k++) g_hash_table_add(c->skip, flds->pdata[k]);
  g_ptr_array_unref(marks);
  g_ptr_array_unref(flds);
  g_array_unref(open);
}

static GtkTextTag *tag_at(GtkTextIter *it, WKind k) {
  GSList *tags = gtk_text_iter_get_tags(it);
  GtkTextTag *r = NULL;
  for (GSList *l = tags; l; l = l->next) { WTag *t = wt_info(l->data); if (t && t->kind == k) r = l->data; }
  g_slist_free(tags);
  return r;
}

static gboolean raw_only(GtkTextIter *s, GtkTextIter *pe) {
  if (gtk_text_iter_equal(s, pe) || tag_at(pe, WK_PSTYLE)) return FALSE;
  for (GtkTextIter q = *s; gtk_text_iter_compare(&q, pe) < 0; gtk_text_iter_forward_char(&q)) {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&q));
    if (!o || o->type != WO_RAW || o->in_run || tag_at(&q, WK_PSTYLE)) return FALSE;
  }
  return TRUE;
}

static void write_blocks(WCtx *c, GString *s, GtkTextBuffer *b, gboolean need_para) {
  GtkTextIter it;
  gtk_text_buffer_get_start_iter(b, &it);
  gboolean para = FALSE;
  find_orphans(c, b);
  while (!gtk_text_iter_is_end(&it)) {
    GtkTextIter pe = it;
    while (!gtk_text_iter_is_end(&pe) && gtk_text_iter_get_char(&pe) != '\n')
      if (!gtk_text_iter_forward_to_line_end(&pe)) { gtk_text_iter_forward_to_end(&pe); break; }
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
    GtkTextTag *rc = gtk_text_iter_equal(&it, &pe) ? tag_at(&it, WK_RAWCH) : NULL;
    if (o && o->type == WO_TABLE && !o->table->readonly) { write_table(c, s, o->table); para = FALSE; }
    else if (o && (o->type == WO_BLOCKRAW || o->type == WO_TABLE)) { if (o->xml) g_string_append(s, o->xml); para = FALSE; }
    else if (raw_only(&it, &pe)) {
      for (GtkTextIter q = it; gtk_text_iter_compare(&q, &pe) < 0; gtk_text_iter_forward_char(&q)) {
        WObj *r = wo_of(gtk_text_iter_get_child_anchor(&q));
        if (r && r->xml && !g_hash_table_contains(c->skip, r)) g_string_append(s, r->xml);
      }
    } else if (rc && !*wt_info(rc)->s && !need_para) ;
    else { write_para(c, s, b, &it, &pe); para = TRUE; }
    it = pe;
    gtk_text_iter_forward_char(&it);
  }
  if (!para && need_para) g_string_append(s, "<w:p/>");
}

static const char *fmt_name(int f) {
  static const char *n[] = {"decimal", "bullet", "lowerLetter", "upperLetter", "lowerRoman", "upperRoman", "none",
                            "decimalZero", "russianLower", "russianUpper"};
  return f >= 0 && f < (int)G_N_ELEMENTS(n) ? n[f] : "decimal";
}

static void num_xml(WDoc *d, GString *abs, GString *nums, int num_id) {
  WNum *n = wn_get(d, num_id);
  if (!n) return;
  WAbsNum *a = n->abs;
  g_string_append_printf(abs, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"hybridMultilevel\"/>", a->id);
  for (int l = 0; l < 9; l++) {
    WLvl *v = &a->lvl[l];
    g_string_append_printf(abs, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"%d\"/><w:numFmt w:val=\"%s\"/><w:lvlText w:val=\"", l,
                           v->start, fmt_name(v->fmt));
    esc(abs, v->text ? v->text : "", -1);
    g_string_append_printf(abs, "\"/><w:lvlJc w:val=\"%s\"/><w:pPr><w:ind w:left=\"%d\" w:hanging=\"%d\"/></w:pPr>",
                           jc_name(v->jc), v->ind_l, v->ind_hang);
    if (v->font) {
      g_string_append(abs, "<w:rPr><w:rFonts w:ascii=\"");
      esc(abs, v->font, -1);
      g_string_append(abs, "\" w:hAnsi=\"");
      esc(abs, v->font, -1);
      g_string_append(abs, "\" w:hint=\"default\"/></w:rPr>");
    }
    g_string_append(abs, "</w:lvl>");
  }
  g_string_append(abs, "</w:abstractNum>");
  g_string_append_printf(nums, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"%d\"/></w:num>", n->id, a->id);
}

static void fonts_xml(GString *s, const char *font) {
  if (!font || !*font) return;
  g_string_append(s, "<w:rFonts");
  static const char *at[] = {"ascii", "hAnsi", "eastAsia", "cs"};
  for (int i = 0; i < 4; i++) { g_string_append_printf(s, " w:%s=\"", at[i]); esc(s, font, -1); g_string_append_c(s, '"'); }
  g_string_append(s, "/>");
}

static char *style_xml(WDoc *d, WStyle *st) {
  if (st->xml) return g_strdup(st->xml);
  if (st->type != WS_PARA && st->type != WS_CHAR) return NULL;
  GString *s = g_string_new(NULL);
  g_string_append_printf(s, "<w:style w:type=\"%s\"%s w:styleId=\"", st->type == WS_PARA ? "paragraph" : "character",
                         st->is_default ? " w:default=\"1\"" : "");
  esc(s, st->id, -1);
  g_string_append(s, "\"><w:name w:val=\"");
  esc(s, st->name ? st->name : st->id, -1);
  g_string_append(s, "\"/>");
  if (st->based) { g_string_append(s, "<w:basedOn w:val=\""); esc(s, st->based, -1); g_string_append(s, "\"/>"); }
  if (st->next) { g_string_append(s, "<w:next w:val=\""); esc(s, st->next, -1); g_string_append(s, "\"/>"); }
  g_string_append(s, "<w:qFormat/>");
  WProps *p = &st->own;
  if (st->type == WS_PARA) {
    GString *pp = g_string_new(NULL);
    if (p->keep_next == 1) g_string_append(pp, "<w:keepNext/>");
    if (p->page_before == 1) g_string_append(pp, "<w:pageBreakBefore/>");
    if (p->sb != WUNSET || p->sa != WUNSET || (p->line != WUNSET && p->line > 0)) {
      g_string_append(pp, "<w:spacing");
      if (p->sb != WUNSET) g_string_append_printf(pp, " w:before=\"%d\"", p->sb);
      if (p->sa != WUNSET) g_string_append_printf(pp, " w:after=\"%d\"", p->sa);
      if (p->line != WUNSET && p->line > 0)
        g_string_append_printf(pp, " w:line=\"%d\" w:lineRule=\"%s\"", p->line, p->rule == 1 ? "exact" : p->rule == 2 ? "atLeast" : "auto");
      g_string_append(pp, "/>");
    }
    if (p->ind_l != WUNSET || p->ind_r != WUNSET || p->ind_f != WUNSET) {
      g_string_append(pp, "<w:ind");
      if (p->ind_l != WUNSET) g_string_append_printf(pp, " w:left=\"%d\"", p->ind_l);
      if (p->ind_r != WUNSET) g_string_append_printf(pp, " w:right=\"%d\"", p->ind_r);
      if (p->ind_f != WUNSET) g_string_append_printf(pp, p->ind_f < 0 ? " w:hanging=\"%d\"" : " w:firstLine=\"%d\"", ABS(p->ind_f));
      g_string_append(pp, "/>");
    }
    if (p->jc >= 0) g_string_append_printf(pp, "<w:jc w:val=\"%s\"/>", jc_name(p->jc));
    if (pp->len) g_string_append_printf(s, "<w:pPr>%s</w:pPr>", pp->str);
    g_string_free(pp, TRUE);
  }
  GString *rp = g_string_new(NULL);
  fonts_xml(rp, p->font);
  if (p->b >= 0) g_string_append(rp, p->b ? "<w:b/>" : "<w:b w:val=\"0\"/>");
  if (p->i >= 0) g_string_append(rp, p->i ? "<w:i/>" : "<w:i w:val=\"0\"/>");
  if (p->smallcaps >= 0) g_string_append(rp, p->smallcaps ? "<w:smallCaps/>" : "<w:smallCaps w:val=\"0\"/>");
  if (p->strike >= 0) g_string_append(rp, p->strike ? "<w:strike/>" : "<w:strike w:val=\"0\"/>");
  if (p->color) g_string_append_printf(rp, "<w:color w:val=\"%s\"/>", p->color);
  if (p->sz) g_string_append_printf(rp, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", p->sz, p->sz);
  if (p->u) g_string_append_printf(rp, "<w:u w:val=\"%s\"/>", p->u);
  if (rp->len) g_string_append_printf(s, "<w:rPr>%s</w:rPr>", rp->str);
  g_string_free(rp, TRUE);
  g_string_append(s, "</w:style>");
  return g_string_free(s, FALSE);
}

static GBytes *insert_before_close(const char *xml, const char *close, const char *add) {
  const char *p = g_strrstr(xml, close);
  if (!p) return NULL;
  GString *s = g_string_new_len(xml, p - xml);
  g_string_append(s, add);
  g_string_append(s, p);
  return g_string_free_to_bytes(s);
}

static char *main_part_name(OdZip *zip) {
  char *rels = od_zip_get_text(zip, "_rels/.rels");
  char *r = NULL;
  if (rels) {
    const char *p = strstr(rels, "/officeDocument\"");
    if (p) {
      const char *st = p;
      while (st > rels && *st != '<') st--;
      const char *en = strchr(p, '>');
      char *el = g_strndup(st, en ? en - st : (gssize)strlen(st));
      char *t = strstr(el, "Target=\"");
      if (t) {
        t += 8;
        char *q = strchr(t, '"');
        if (q) r = g_strndup(t[0] == '/' ? t + 1 : t, q - t - (t[0] == '/'));
      }
      g_free(el);
    }
    g_free(rels);
  }
  if (!r || !od_zip_has(zip, r)) { g_free(r); r = g_strdup("word/document.xml"); }
  return r;
}

static int max_rid(const char *rels) {
  int m = 0;
  for (const char *p = rels; p && (p = strstr(p, "Id=\"rId")); p += 7) m = MAX(m, atoi(p + 7));
  return m;
}

static char *rels_part(const char *main) {
  char *dir = g_path_get_dirname(main), *base = g_path_get_basename(main);
  char *r = !strcmp(dir, ".") ? g_strdup_printf("_rels/%s.rels", base) : g_strdup_printf("%s/_rels/%s.rels", dir, base);
  g_free(dir); g_free(base);
  return r;
}

static void add_namespaces(WDoc *d, GString *x) {
  const char *rt = strstr(x->str, "<w:"), *end = rt ? strchr(rt, '>') : NULL;
  if (!end) return;
  gsize pos = end - x->str;
  GPtrArray *src = g_ptr_array_new();
  if (d->root_xml) g_ptr_array_add(src, d->root_xml);
  for (guint i = 0; i < d->parts->len; i++) if (((WPart *)d->parts->pdata[i])->root) g_ptr_array_add(src, ((WPart *)d->parts->pdata[i])->root);
  for (int i = 0; i < 2; i++) if (d->note_part[i] && d->note_part[i]->root) g_ptr_array_add(src, d->note_part[i]->root);
  for (guint i = 0; i < src->len; i++)
    for (const char *p = src->pdata[i]; (p = strstr(p, " xmlns:")); p += 7) {
      const char *eq = strchr(p, '='), *q = eq && eq[1] == '"' ? strchr(eq + 2, '"') : NULL;
      if (!q) break;
      char *decl = g_strndup(p, eq + 1 - p), *el = g_strdup_printf("<%.*s:", (int)(eq - p - 7), p + 7), *at = g_strdup_printf(" %.*s:", (int)(eq - p - 7), p + 7);
      if (!g_strstr_len(x->str, pos, decl) && (strstr(x->str + pos, el) || strstr(x->str + pos, at))) {
        g_string_insert_len(x, pos, p, q + 1 - p);
        pos += q + 1 - p;
      }
      g_free(decl); g_free(el); g_free(at);
    }
  g_ptr_array_unref(src);
}

static char *fix_root(const char *root) {
  GString *s = g_string_new(root);
  const char *tag_end = strchr(s->str, '>');
  if (!tag_end) return g_string_free(s, FALSE);
  gsize pos = tag_end - s->str;
  if (pos > 0 && s->str[pos - 1] == '/') pos--;
  gchar *head = g_strndup(s->str, pos);
  if (!strstr(head, "xmlns:r=")) g_string_insert(s, pos, " xmlns:r=\"" NS_R "\"");
  g_free(head);
  return g_string_free(s, FALSE);
}

static char *default_sect(WDoc *d) {
  return g_strdup_printf("<w:sectPr><w:pgSz w:w=\"%d\" w:h=\"%d\"/><w:pgMar w:top=\"%d\" w:right=\"%d\" w:bottom=\"%d\" "
                         "w:left=\"%d\" w:header=\"708\" w:footer=\"708\" w:gutter=\"0\"/></w:sectPr>",
                         d->pg_w, d->pg_h, d->mar_t, d->mar_r, d->mar_b, d->mar_l);
}

static const char *img_type(const char *ext) { return !strcmp(ext, "emf") ? "x-emf" : !strcmp(ext, "wmf") ? "x-wmf" : ext; }

static GBytes *add_content_types(const char *ct, GHashTable *exts, GPtrArray *overrides) {
  GString *add = g_string_new(NULL);
  GHashTableIter hi;
  gpointer k;
  g_hash_table_iter_init(&hi, exts);
  while (g_hash_table_iter_next(&hi, &k, NULL)) {
    char *needle = g_strdup_printf("Extension=\"%s\"", (char *)k);
    char *up = g_ascii_strup(k, -1);
    char *needle2 = g_strdup_printf("Extension=\"%s\"", up);
    g_free(up);
    gboolean have = strstr(ct, needle) || g_strstr_len(ct, -1, needle2);
    g_free(needle); g_free(needle2);
    if (!have) g_string_append_printf(add, "<Default Extension=\"%s\" ContentType=\"image/%s\"/>", (char *)k, img_type(k));
  }
  for (guint i = 0; overrides && i + 1 < overrides->len; i += 2) {
    char *needle = g_strdup_printf("PartName=\"/%s\"", (char *)overrides->pdata[i]);
    if (!strstr(ct, needle)) g_string_append_printf(add, "<Override PartName=\"/%s\" ContentType=\"%s\"/>", (char *)overrides->pdata[i], (char *)overrides->pdata[i + 1]);
    g_free(needle);
  }
  GBytes *r = add->len ? insert_before_close(ct, "</Types>", add->str) : NULL;
  g_string_free(add, TRUE);
  return r;
}

#define CT_STYLES "application/vnd.openxmlformats-officedocument.wordprocessingml.styles+xml"
#define CT_NUMBERING "application/vnd.openxmlformats-officedocument.wordprocessingml.numbering+xml"
#define CT_BASE "application/vnd.openxmlformats-officedocument.wordprocessingml."
#define CT_MAIN "application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"

static void prels_init(PRels *r, GHashTable *rels) {
  r->add = g_string_new(NULL);
  r->url_rid = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  r->img_name = g_hash_table_new_full(NULL, NULL, NULL, g_free);
  r->rels = rels;
  r->next_rid = 1;
  GHashTableIter hi;
  gpointer k, v;
  g_hash_table_iter_init(&hi, rels);
  while (g_hash_table_iter_next(&hi, &k, &v)) {
    if (g_str_has_prefix(k, "rId")) r->next_rid = MAX(r->next_rid, atoi((char *)k + 3) + 1);
    if (!g_hash_table_contains(r->url_rid, v)) g_hash_table_insert(r->url_rid, g_strdup(v), g_strdup(k));
  }
}

static void prels_clear(PRels *r) {
  g_string_free(r->add, TRUE);
  g_hash_table_unref(r->url_rid);
  g_hash_table_unref(r->img_name);
}

static GBytes *rels_bytes(const char *old, GString *add) {
  if (!add->len) return NULL;
  GBytes *nb = old ? insert_before_close(old, "</Relationships>", add->str) : NULL;
  if (nb) return nb;
  GString *f = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                            "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">");
  g_string_append(f, add->str);
  g_string_append(f, "</Relationships>");
  return g_string_free_to_bytes(f);
}

static GString *document_xml(WCtx *c, const char *root) {
  WDoc *d = c->d;
  c->cur = &c->main;
  d->sect_done = FALSE;
  GString *s = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n");
  char *r = fix_root(root);
  g_string_append(s, r);
  g_free(r);
  g_string_append(s, "<w:body>");
  write_blocks(c, s, d->buf, FALSE);
  char *last = d->body_sectpr ? g_strdup(d->body_sectpr) : default_sect(d), *x = sect_out(d, last);
  g_string_append(s, x);
  g_free(x);
  g_free(last);
  g_string_append(s, "</w:body></w:document>");
  add_namespaces(d, s);
  wd_hints(d, s, TRUE);
  return s;
}

#define XML_HEAD "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
#define ROOT_NS " xmlns:w=\"" NS_W "\" xmlns:r=\"" NS_R "\" xmlns:wp=\"" NS_WP "\">"

static char *rels_part(const char *main);

static void emit_part(WCtx *c, WPart *p, GString *x, PRels *pr, const char *type, const char *rid) {
  add_namespaces(c->d, x);
  wd_hints(c->d, x, TRUE);
  char *was = c->zip ? od_zip_get_text(c->zip, p->path) : NULL;
  wr_number(x, was, &c->top_id);
  g_free(was);
  char *rp = rels_part(p->path), *old = c->zip ? od_zip_get_text(c->zip, rp) : NULL;
  GBytes *rb = rels_bytes(old, pr->add);
  if (rb) g_hash_table_insert(c->out, g_strdup(rp), rb);
  g_free(old);
  g_free(rp);
  g_hash_table_insert(c->out, g_strdup(p->path), g_string_free_to_bytes(x));
  if (!p->is_new) return;
  char *base = g_path_get_basename(p->path), *id = rid ? g_strdup(rid) : g_strdup_printf("rId%d", c->main.next_rid++);
  g_string_append_printf(c->main.add, "<Relationship Id=\"%s\" Type=\"" REL_BASE "%s\" Target=\"%s\"/>", id, type, base);
  g_hash_table_insert(c->d->rels, g_strdup(id), base);
  g_free(id);
  g_ptr_array_add(c->overrides, g_strdup(p->path));
  g_ptr_array_add(c->overrides, g_strdup_printf(CT_BASE "%s+xml", type));
}

static PRels *enter_part(WCtx *c, WPart *p) {
  PRels *r = g_new0(PRels, 1);
  prels_init(r, p->rels);
  g_ptr_array_add(c->subs, r);
  c->cur = r;
  c->part = p;
  return r;
}

static gboolean part_unused(WPart *p) { return p->is_new && !p->keep && gtk_text_buffer_get_char_count(p->flow->b) <= 1; }

static char *sect_out(WDoc *d, const char *xml) {
  char *x;
  const char *gt = strchr(xml, '>');
  if (d->extra_refs && !d->sect_done && gt)
    x = gt[-1] == '/' ? g_strdup_printf("%.*s>%s</w:sectPr>", (int)(gt - 1 - xml), xml, d->extra_refs->str)
                      : g_strdup_printf("%.*s%s%s", (int)(gt + 1 - xml), xml, d->extra_refs->str, gt + 1);
  else x = g_strdup(xml);
  d->sect_done = TRUE;
  for (guint i = 0; i < d->parts->len; i++) {
    WPart *p = d->parts->pdata[i];
    const char *rid = part_unused(p) ? rid_of(d, p->path) : NULL;
    char *key = rid ? g_strdup_printf("r:id=\"%s\"", rid) : NULL, *at = key ? strstr(x, key) : NULL;
    if (at) {
      char *a = at, *z = strchr(at, '>');
      while (a > x && *a != '<') a--;
      if (z) memmove(a, z + 1, strlen(z + 1) + 1);
    }
    g_free(key);
  }
  return x;
}

static const char *rid_of(WDoc *d, const char *path) {
  char *base = g_path_get_basename(path);
  GHashTableIter hi;
  gpointer k, v;
  const char *r = NULL;
  g_hash_table_iter_init(&hi, d->rels);
  while (!r && g_hash_table_iter_next(&hi, &k, &v)) if (!strcmp(v, base)) r = k;
  g_free(base);
  return r;
}

static void write_parts(WCtx *c) {
  WDoc *d = c->d;
  for (guint i = 0; i < d->parts->len; i++) {
    WPart *p = d->parts->pdata[i];
    if ((!p->dirty && !p->is_new) || part_unused(p)) continue;
    PRels *pr = enter_part(c, p);
    const char *el = p->footer ? "w:ftr" : "w:hdr";
    GString *x = g_string_new(XML_HEAD);
    if (p->root) { char *r = fix_root(p->root); g_string_append(x, r); g_free(r); }
    else g_string_append_printf(x, "<%s" ROOT_NS, el);
    write_blocks(c, x, p->flow->b, TRUE);
    g_string_append_printf(x, "</%s>", el);
    char *rid = g_strdup(rid_of(d, p->path));
    emit_part(c, p, x, pr, p->footer ? "footer" : "header", rid);
    g_free(rid);
  }
  for (int end = 0; end < 2; end++) {
    WPart *p = d->note_part[end];
    if (!p) continue;
    wn_renumber(d);
    for (guint i = 0; i < d->notes->len; i++) { WNote *n = d->notes->pdata[i]; if (n->end == end && n->placed != n->in_file) p->dirty = TRUE; }
    if (!p->dirty) continue;
    const char *el = end ? "endnote" : "footnote";
    GBytes *src = c->zip && !p->is_new ? od_zip_get(c->zip, p->path) : NULL;
    xmlDocPtr sx = src ? od_xml_parse(src) : NULL;
    if (src) g_bytes_unref(src);
    PRels *pr = enter_part(c, p);
    GString *x = g_string_new(XML_HEAD);
    if (p->root) { char *r = fix_root(p->root); g_string_append(x, r); g_free(r); }
    else g_string_append_printf(x, "<w:%ss" ROOT_NS, el);
    int special = 0;
    OD_XML_FOREACH(k, sx ? xmlDocGetRootElement(sx) : NULL) {
      char *type = od_xml_attr(k, "type");
      if (type && strcmp(type, "normal")) { char *r = wx_dump(k); g_string_append(x, r); g_free(r); special++; }
      g_free(type);
    }
    if (sx) xmlFreeDoc(sx);
    if (!special)
      g_string_append_printf(x, "<w:%s w:type=\"separator\" w:id=\"-1\"><w:p><w:r><w:separator/></w:r></w:p></w:%s>"
                                "<w:%s w:type=\"continuationSeparator\" w:id=\"0\"><w:p><w:r><w:continuationSeparator/></w:r></w:p></w:%s>", el, el, el, el);
    for (guint i = 0; i < d->notes->len; i++) {
      WNote *n = d->notes->pdata[i];
      if (n->end != end || !n->placed) continue;
      if (n->xml) { g_string_append(x, n->xml); continue; }
      g_string_append_printf(x, "<w:%s w:id=\"%d\">", el, n->id);
      write_blocks(c, x, n->flow->b, TRUE);
      g_string_append_printf(x, "</w:%s>", el);
    }
    g_string_append_printf(x, "</w:%ss>", el);
    emit_part(c, p, x, pr, end ? "endnotes" : "footnotes", NULL);
  }
  c->cur = &c->main;
  c->part = NULL;
}

static void comment_part(WCtx *c, char **path, const char *name, const char *rel, GString *x) {
  if (!*path) {
    *path = g_strdup_printf("%s/%s.xml", c->main_dir, name);
    g_string_append_printf(c->main.add, "<Relationship Id=\"rId%d\" Type=\"%s%s\" Target=\"%s.xml\"/>", c->main.next_rid++, rel, name, name);
    g_ptr_array_add(c->overrides, g_strdup(*path));
    g_ptr_array_add(c->overrides, g_strdup_printf(CT_BASE "%s+xml", name));
  }
  add_namespaces(c->d, x);
  g_string_prepend(x, XML_HEAD);
  g_hash_table_insert(c->out, g_strdup(*path), g_string_free_to_bytes(x));
}

static void write_comments(WCtx *c) {
  GString *com, *ext;
  if (!wc_write(c->d, &com, &ext)) return;
  comment_part(c, &c->d->cm_path, "comments", REL_BASE, com);
  if (ext) comment_part(c, &c->d->cmx_path, "commentsExtended", "http://schemas.microsoft.com/office/2011/relationships/", ext);
}

static void ctx_init(WCtx *c, WDoc *d) {
  memset(c, 0, sizeof *c);
  c->d = d;
  prels_init(&c->main, d->rels);
  c->cur = &c->main;
  c->subs = g_ptr_array_new();
  c->skip = g_hash_table_new(NULL, NULL);
  c->out = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
  c->overrides = g_ptr_array_new_with_free_func(g_free);
  c->media = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
  c->exts = g_hash_table_new(g_str_hash, g_str_equal);
  c->img_done = g_ptr_array_new();
  c->main_dir = g_strdup("word");
}

static void ctx_free(WCtx *c) {
  prels_clear(&c->main);
  for (guint i = 0; i < c->subs->len; i++) { prels_clear(c->subs->pdata[i]); g_free(c->subs->pdata[i]); }
  g_ptr_array_unref(c->subs);
  g_hash_table_unref(c->out);
  g_hash_table_unref(c->skip);
  g_ptr_array_unref(c->overrides);
  g_hash_table_unref(c->media);
  g_hash_table_unref(c->exts);
  for (guint i = 1; i < c->img_done->len; i += 3) g_free(c->img_done->pdata[i]);
  g_ptr_array_unref(c->img_done);
  g_free(c->main_dir);
}

static void commit_rels(PRels *r) {
  GHashTableIter hi;
  gpointer k, v;
  g_hash_table_iter_init(&hi, r->url_rid);
  while (g_hash_table_iter_next(&hi, &k, &v)) if (!g_hash_table_contains(r->rels, v)) g_hash_table_insert(r->rels, g_strdup(v), g_strdup(k));
}

static void commit(WCtx *c) {
  WDoc *d = c->d;
  for (guint i = 0; i + 2 < c->img_done->len; i += 3) {
    WObj *o = c->img_done->pdata[i];
    if (!o->xml) { o->part = c->img_done->pdata[i + 2]; o->xml = c->img_done->pdata[i + 1]; c->img_done->pdata[i + 1] = NULL; }
  }
  commit_rels(&c->main);
  for (guint i = 0; i < c->subs->len; i++) commit_rels(c->subs->pdata[i]);
  for (guint i = 0; i < d->parts->len; i++) {
    WPart *p = d->parts->pdata[i];
    if (!part_unused(p)) p->dirty = p->is_new = FALSE;
  }
  for (int i = 0; i < 2; i++) if (d->note_part[i]) { if (d->note_part[i]->dirty) d->note_part[i]->is_new = FALSE; d->note_part[i]->dirty = FALSE; }
  for (guint i = 0; !c->kept && i < d->new_styles->len; i++) {
    WStyle *st = d->new_styles->pdata[i];
    st->synthetic = FALSE;
  }
  if (!c->kept) g_ptr_array_set_size(d->new_styles, 0);
  d->track_saved = d->track;
  for (guint i = 0; i < d->notes->len; i++) { WNote *n = d->notes->pdata[i]; n->in_file = n->placed; }
  g_ptr_array_set_size(d->new_nums, 0);
}

static gint int_cmp(gconstpointer a, gconstpointer b) { return GPOINTER_TO_INT(a) - GPOINTER_TO_INT(b); }

static const char *main_type(const char *path) {
  char *ext = od_ext(path);
  const char *r = !strcmp(ext, "docm") ? "application/vnd.ms-word.document.macroEnabled.main+xml" : !strcmp(ext, "dotm") ? "application/vnd.ms-word.template.macroEnabledTemplate.main+xml" :
                  !strcmp(ext, "dotx") ? CT_BASE "template.main+xml" : CT_MAIN;
  g_free(ext);
  return r;
}

static gboolean is_macro(const char *name) {
  char *b = g_path_get_basename(name);
  gboolean r = g_str_has_prefix(b, "vbaProject") || !strcmp(b, "vbaData.xml");
  g_free(b);
  return r;
}

static void cut_tags(GString *s, const char *el, const char *a, const char *b) {
  for (gsize at = 0; at < s->len; ) {
    char *p = strstr(s->str + at, el), *e = p ? strchr(p, '>') : NULL;
    if (!e) return;
    char *t = g_strndup(p, e + 1 - p);
    at = p - s->str;
    if (strstr(t, a) || (b && strstr(t, b))) g_string_erase(s, at, e + 1 - p); else at += e + 1 - p;
    g_free(t);
  }
}

static gboolean write_fresh(WCtx *c, const char *path, GError **error) {
  WDoc *d = c->d;
  c->main.next_rid = MAX(c->main.next_rid, 10);
  write_parts(c);
  write_comments(c);
  GString *doc = document_xml(c, "<w:document xmlns:w=\"" NS_W "\" xmlns:r=\"" NS_R "\" xmlns:wp=\"" NS_WP "\">");
  wr_number(doc, NULL, &c->top_id);
  GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
  GHashTable *parts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
#define PUT(n, bytes) do { g_ptr_array_add(names, g_strdup(n)); g_hash_table_insert(parts, g_strdup(n), bytes); } while (0)
  GString *ct = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                             "<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                             "<Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/>"
                             "<Default Extension=\"xml\" ContentType=\"application/xml\"/>"
                             "<Override PartName=\"/word/document.xml\" ContentType=\"MAINTYPE\"/>"
                             "<Override PartName=\"/word/styles.xml\" ContentType=\"" CT_STYLES "\"/>");
  g_string_replace(ct, "MAINTYPE", main_type(path), 1);
  GString *st = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:styles xmlns:w=\"" NS_W "\">");
  g_string_append(st, "<w:docDefaults><w:rPrDefault><w:rPr>");
  fonts_xml(st, d->defaults.font);
  if (d->defaults.sz) g_string_append_printf(st, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", d->defaults.sz, d->defaults.sz);
  g_string_append(st, "</w:rPr></w:rPrDefault><w:pPrDefault/></w:docDefaults>");
  ws_ensure_builtin(d, "Normal");
  GHashTableIter hi;
  gpointer k, v;
  g_hash_table_iter_init(&hi, d->styles);
  GHashTable *done = g_hash_table_new(NULL, NULL);
  while (g_hash_table_iter_next(&hi, &k, &v)) {
    if (g_hash_table_contains(done, v)) continue;
    g_hash_table_add(done, v);
    char *x = style_xml(d, v);
    if (x) g_string_append(st, x);
    g_free(x);
  }
  g_hash_table_unref(done);
  g_string_append(st, "</w:styles>");
  gboolean have_num = d->nums && g_hash_table_size(d->nums);
  if (have_num) {
    GString *abs = g_string_new(NULL), *nums = g_string_new(NULL);
    GList *keys = g_list_sort(g_hash_table_get_keys(d->nums), int_cmp);
    for (GList *l = keys; l; l = l->next) num_xml(d, abs, nums, GPOINTER_TO_INT(l->data));
    g_list_free(keys);
    GString *nx = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:numbering xmlns:w=\"" NS_W "\">");
    g_string_append(nx, abs->str);
    g_string_append(nx, nums->str);
    g_string_append(nx, "</w:numbering>");
    g_string_free(abs, TRUE);
    g_string_free(nums, TRUE);
    PUT("word/numbering.xml", g_string_free_to_bytes(nx));
    g_string_append(ct, "<Override PartName=\"/word/numbering.xml\" ContentType=\"" CT_NUMBERING "\"/>");
  }
  char *set = g_strdup_printf(XML_HEAD "<w:settings xmlns:w=\"" NS_W "\">%s<w:defaultTabStop w:val=\"%d\"/>%s<w:compat>%s"
                              "<w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"%d\"/></w:compat></w:settings>",
                              d->track ? "<w:trackRevisions/>" : "", d->default_tab > 0 ? d->default_tab : 720, d->even_odd ? "<w:evenAndOddHeaders/>" : "", d->sp_sum ? "<w:doNotUseHTMLParagraphAutoSpacing/>" : "", d->compat);
  PUT("word/settings.xml", g_bytes_new_take(set, strlen(set)));
  g_string_append(ct, "<Override PartName=\"/word/settings.xml\" ContentType=\"" CT_BASE "settings+xml\"/>");
  for (guint i = 0; i + 1 < c->overrides->len; i += 2)
    g_string_append_printf(ct, "<Override PartName=\"/%s\" ContentType=\"%s\"/>", (char *)c->overrides->pdata[i], (char *)c->overrides->pdata[i + 1]);
  g_hash_table_iter_init(&hi, c->exts);
  while (g_hash_table_iter_next(&hi, &k, NULL))
    g_string_append_printf(ct, "<Default Extension=\"%s\" ContentType=\"image/%s\"/>", (char *)k, img_type(k));
  g_string_append(ct, "</Types>");
  GString *rels = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                               "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                               "<Relationship Id=\"rId1\" Type=\"" REL_BASE "styles\" Target=\"styles.xml\"/>");
  if (have_num) g_string_append(rels, "<Relationship Id=\"rId2\" Type=\"" REL_BASE "numbering\" Target=\"numbering.xml\"/>");
  g_string_append(rels, "<Relationship Id=\"rId3\" Type=\"" REL_BASE "settings\" Target=\"settings.xml\"/>");
  g_string_append(rels, c->main.add->str);
  g_string_append(rels, "</Relationships>");
  PUT("[Content_Types].xml", g_string_free_to_bytes(ct));
  PUT("_rels/.rels", g_bytes_new_static("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                                        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                                        "<Relationship Id=\"rId1\" Type=\"" REL_BASE "officeDocument\" Target=\"word/document.xml\"/>"
                                        "</Relationships>", strlen("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
                                        "<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"
                                        "<Relationship Id=\"rId1\" Type=\"" REL_BASE "officeDocument\" Target=\"word/document.xml\"/>"
                                        "</Relationships>")));
  PUT("word/document.xml", g_string_free_to_bytes(doc));
  PUT("word/styles.xml", g_string_free_to_bytes(st));
  PUT("word/_rels/document.xml.rels", g_string_free_to_bytes(rels));
  g_hash_table_iter_init(&hi, c->media);
  while (g_hash_table_iter_next(&hi, &k, &v)) PUT(k, g_bytes_ref(v));
  g_hash_table_iter_init(&hi, c->out);
  while (g_hash_table_iter_next(&hi, &k, &v)) PUT(k, g_bytes_ref(v));
#undef PUT
  gboolean ok = od_zip_write(path, names, parts, error);
  g_ptr_array_unref(names);
  g_hash_table_unref(parts);
  return ok;
}

static void settings_track(WCtx *c, GHashTable *rep) {
  static const char *const before[] = {"writeProtection", "view", "zoom", "removePersonalInformation", "removeDateAndTime", "doNotDisplayPageBoundaries",
    "displayBackgroundShape", "printPostScriptOverText", "printFractionalCharacterWidth", "printFormsData", "embedTrueTypeFonts", "embedSystemFonts",
    "saveSubsetFonts", "saveFormsData", "mirrorMargins", "alignBordersAndEdges", "bordersDoNotSurroundHeader", "bordersDoNotSurroundFooter", "gutterAtTop",
    "hideSpellingErrors", "hideGrammaticalErrors", "activeWritingStyle", "proofState", "formsDesign", "attachedTemplate", "linkStyles",
    "stylePaneFormatFilter", "stylePaneSortMethod", "documentType", "mailMerge", "revisionView"};
  char *sp = g_strdup_printf("%s/settings.xml", c->main_dir), *was = od_zip_get_text(c->zip, sp);
  xmlNodePtr root = NULL;
  GBytes *wb = was ? g_bytes_new(was, strlen(was)) : NULL;
  xmlDocPtr x = wb ? od_xml_parse(wb) : NULL;
  if (wb) g_bytes_unref(wb);
  if (x) root = xmlDocGetRootElement(x);
  if (!root || !root->ns) {
    char *s = g_strdup_printf(XML_HEAD "<w:settings xmlns:w=\"" NS_W "\">%s</w:settings>", c->d->track ? "<w:trackRevisions/>" : "");
    g_hash_table_insert(rep, g_strdup(sp), g_bytes_new_take(s, strlen(s)));
    if (!was) {
      g_string_append_printf(c->main.add, "<Relationship Id=\"rId%d\" Type=\"" REL_BASE "settings\" Target=\"settings.xml\"/>", c->main.next_rid++);
      g_ptr_array_add(c->overrides, g_strdup(sp));
      g_ptr_array_add(c->overrides, g_strdup(CT_BASE "settings+xml"));
    }
  } else {
    xmlNodePtr t = od_xml_child(root, "trackRevisions"), after = NULL;
    if (t) { xmlUnlinkNode(t); xmlFreeNode(t); }
    if (c->d->track) {
      OD_XML_FOREACH(k, root) for (guint i = 0; i < G_N_ELEMENTS(before); i++) if (od_xml_is(k, before[i])) after = k;
      t = xmlNewNode(root->ns, (const xmlChar *)"trackRevisions");
      if (after) xmlAddNextSibling(after, t);
      else if (root->children) xmlAddPrevSibling(root->children, t);
      else xmlAddChild(root, t);
    }
    xmlChar *out = NULL;
    int n = 0;
    xmlDocDumpMemoryEnc(x, &out, &n, "UTF-8");
    if (out) g_hash_table_insert(rep, g_strdup(sp), g_bytes_new(out, n));
    xmlFree(out);
  }
  if (x) xmlFreeDoc(x);
  g_free(was);
  g_free(sp);
}

static gboolean write_rewrite(WCtx *c, const char *path, GError **error) {
  WDoc *d = c->d;
  OdZip *zip = od_zip_open(d->src, error);
  if (!zip) return FALSE;
  char *main = main_part_name(zip);
  g_free(c->main_dir);
  c->main_dir = g_path_get_dirname(main);
  char *relp = rels_part(main);
  char *rels = od_zip_get_text(zip, relp);
  c->zip = zip;
  c->main.next_rid = MAX(c->main.next_rid, MAX(max_rid(rels), d->next_rid) + 1);
  GPtrArray *all = d->has_rev ? od_zip_names(zip) : NULL;
  for (guint i = 0; all && i < all->len; i++) {
    const char *n = all->pdata[i];
    if (!g_str_has_prefix(n, c->main_dir) || !g_str_has_suffix(n, ".xml") || !(strstr(n, "/header") || strstr(n, "/footer") || strstr(n, "notes") || !strcmp(n, main))) continue;
    char *t = od_zip_get_text(zip, n);
    c->top_id = wr_top_id(t, c->top_id);
    g_free(t);
  }
  write_parts(c);
  write_comments(c);

  GString *doc = document_xml(c, d->root_xml ? d->root_xml : "<w:document xmlns:w=\"" NS_W "\" xmlns:r=\"" NS_R "\">");
  if (d->has_rev) {
    char *was = od_zip_get_text(zip, main);
    wr_number(doc, was, &c->top_id);
    g_free(was);
  }
  GHashTable *rep = od_zip_replace_table();
  g_hash_table_insert(rep, g_strdup(main), g_string_free_to_bytes(doc));
  GPtrArray *overrides = c->overrides;

  c->kept = d->new_styles->len == 1 && ((WStyle *)d->new_styles->pdata[0])->is_default;
  if (d->new_styles->len && !c->kept) {
    GString *add = g_string_new(NULL);
    for (guint i = 0; i < d->new_styles->len; i++) {
      char *x = style_xml(d, d->new_styles->pdata[i]);
      if (x) g_string_append(add, x);
      g_free(x);
    }
    char *sp = g_strdup_printf("%s/styles.xml", c->main_dir);
    char *styles = od_zip_get_text(zip, sp);
    GBytes *nb = styles ? insert_before_close(styles, "</w:styles>", add->str) : NULL;
    if (!nb) {
      GString *f = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:styles xmlns:w=\"" NS_W "\">");
      g_string_append(f, add->str);
      g_string_append(f, "</w:styles>");
      nb = g_string_free_to_bytes(f);
      if (!styles) {
        g_string_append_printf(c->main.add, "<Relationship Id=\"rId%d\" Type=\"" REL_BASE "styles\" Target=\"styles.xml\"/>", c->main.next_rid++);
        g_ptr_array_add(overrides, g_strdup(sp));
        g_ptr_array_add(overrides, g_strdup(CT_STYLES));
      }
    }
    g_hash_table_insert(rep, sp, nb);
    g_free(styles);
    g_string_free(add, TRUE);
  }
  if (d->new_nums->len) {
    GString *abs = g_string_new(NULL), *nums = g_string_new(NULL);
    for (guint i = 0; i < d->new_nums->len; i++) num_xml(d, abs, nums, GPOINTER_TO_INT(d->new_nums->pdata[i]));
    char *np = g_strdup_printf("%s/numbering.xml", c->main_dir);
    char *numx = od_zip_get_text(zip, np);
    GBytes *nb = NULL;
    if (numx) {
      const char *p = numx;
      const char *first = NULL;
      while ((p = strstr(p, "<w:num"))) {
        if (p[6] == ' ' || p[6] == '>') { first = p; break; }
        p += 6;
      }
      GString *s = g_string_new(NULL);
      const char *close = g_strrstr(numx, "</w:numbering>");
      if (close) {
        if (!first || first > close) first = close;
        g_string_append_len(s, numx, first - numx);
        g_string_append(s, abs->str);
        g_string_append_len(s, first, close - first);
        g_string_append(s, nums->str);
        g_string_append(s, close);
        nb = g_string_free_to_bytes(s);
      } else g_string_free(s, TRUE);
    }
    if (!nb) {
      GString *f = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<w:numbering xmlns:w=\"" NS_W "\">");
      g_string_append(f, abs->str);
      g_string_append(f, nums->str);
      g_string_append(f, "</w:numbering>");
      nb = g_string_free_to_bytes(f);
      if (!numx) {
        g_string_append_printf(c->main.add, "<Relationship Id=\"rId%d\" Type=\"" REL_BASE "numbering\" Target=\"numbering.xml\"/>", c->main.next_rid++);
        g_ptr_array_add(overrides, g_strdup(np));
        g_ptr_array_add(overrides, g_strdup(CT_NUMBERING));
      }
    }
    g_hash_table_insert(rep, np, nb);
    g_free(numx);
    g_string_free(abs, TRUE);
    g_string_free(nums, TRUE);
  }
  if (d->track != d->track_saved) settings_track(c, rep);
  GHashTableIter hi;
  gpointer k, v;
  g_hash_table_iter_init(&hi, c->media);
  while (g_hash_table_iter_next(&hi, &k, &v)) g_hash_table_insert(rep, g_strdup(k), g_bytes_ref(v));
  g_hash_table_iter_init(&hi, c->out);
  while (g_hash_table_iter_next(&hi, &k, &v)) g_hash_table_insert(rep, g_strdup(k), g_bytes_ref(v));
  const char *mt = main_type(path);
  char *ct = od_zip_get_text(zip, "[Content_Types].xml");
  gboolean retype = ct && !strstr(ct, mt);
  if (retype && !strstr(mt, "acroEnabled")) {
    GString *r = g_string_new(rels), *t = g_string_new(ct);
    GPtrArray *names = od_zip_names(zip);
    for (guint i = 0; i < names->len; i++) if (is_macro(names->pdata[i])) g_hash_table_insert(rep, g_strdup(names->pdata[i]), NULL);
    cut_tags(r, "<Relationship ", "vbaProject", NULL);
    cut_tags(t, "<Override ", "vbaProject", "vbaData");
    g_free(rels);
    g_free(ct);
    rels = g_string_free(r, FALSE);
    ct = g_string_free(t, FALSE);
    if (!c->main.add->len) g_hash_table_insert(rep, g_strdup(relp), g_bytes_new(rels, strlen(rels)));
  }
  GBytes *rb = rels_bytes(rels, c->main.add);
  if (rb) g_hash_table_insert(rep, g_strdup(relp), rb);
  if (retype) {
    char *part = g_strdup_printf("PartName=\"/%s\"", main), *p = strstr(ct, part), *o = p;
    while (o && o > ct && *o != '<') o--;
    char *e = p ? strchr(p, '>') : NULL;
    GString *t = g_string_new(ct);
    if (e) {
      g_string_erase(t, o - ct, e + 1 - o);
      char *now = g_strdup_printf("<Override %s ContentType=\"%s\"/>", part, mt);
      g_string_insert(t, o - ct, now);
      g_free(now);
    }
    g_free(part);
    g_free(ct);
    ct = g_string_free(t, FALSE);
  }
  if (ct && (retype || g_hash_table_size(c->exts) || overrides->len)) {
    GBytes *nb = add_content_types(ct, c->exts, overrides);
    if (!nb && retype) nb = g_bytes_new(ct, strlen(ct));
    if (nb) g_hash_table_insert(rep, g_strdup("[Content_Types].xml"), nb);
  }
  g_free(ct);
  od_zip_free(zip);
  c->zip = NULL;
  gboolean ok = od_zip_rewrite(d->src, path, rep, error);
  g_hash_table_unref(rep);
  g_free(rels);
  g_free(relp);
  g_free(main);
  return ok;
}

gboolean wdocx_draft(WDoc *d, const char *path, GError **error) {
  WCtx c;
  gboolean cm = d->cm_path != NULL, cmx = d->cmx_path != NULL;
  int imgs = d->img_count;
  ctx_init(&c, d);
  gboolean ok = d->src ? write_rewrite(&c, path, error) : write_fresh(&c, path, error);
  d->img_count = imgs;
  if (!cm) g_clear_pointer(&d->cm_path, g_free);
  if (!cmx) g_clear_pointer(&d->cmx_path, g_free);
  ctx_free(&c);
  return ok;
}

gboolean wdocx_write(WDoc *d, const char *path, GError **error) {
  WCtx c;
  gboolean cm = d->cm_path != NULL, cmx = d->cmx_path != NULL;
  ctx_init(&c, d);
  gboolean ok = d->src ? write_rewrite(&c, path, error) : write_fresh(&c, path, error);
  if (ok) { commit(&c); wc_saved(d); }
  else {
    if (!cm) g_clear_pointer(&d->cm_path, g_free);
    if (!cmx) g_clear_pointer(&d->cmx_path, g_free);
  }
  ctx_free(&c);
  return ok;
}
