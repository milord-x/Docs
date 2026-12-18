#include "smart-def.h"
#include "geom.h"
#include "pptx.h"
#include "../util.h"
#include <math.h>
#include <string.h>

typedef struct {
  xmlDocPtr colors, style;
  GHashTable *c, *s;
  const SmLook *look;
} Look;

static GHashTable *labels(GBytes *part, xmlDocPtr *doc) {
  GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  *doc = part ? od_xml_parse(part) : NULL;
  OD_XML_FOREACH(n, *doc ? xmlDocGetRootElement(*doc) : NULL) {
    char *name = od_xml_is(n, "styleLbl") ? od_xml_attr(n, "name") : NULL;
    if (name) g_hash_table_replace(h, name, n);
  }
  return h;
}

static xmlNodePtr label_of(GHashTable *h, const char *label) {
  xmlNodePtr n = label ? g_hash_table_lookup(h, label) : NULL;
  if (n || !label) return n;
  static const char *const alt[][2] = {{"node", "node1"}, {"asst", "node1"}, {"parChTrans1D", "parChTrans1D1"}, {"parChTrans2D", "sibTrans2D1"}, {"sibTrans", "sibTrans2D1"}};
  for (guint i = 0; i < G_N_ELEMENTS(alt); i++) if (g_str_has_prefix(label, alt[i][0]) && (n = g_hash_table_lookup(h, alt[i][1]))) return n;
  return g_hash_table_lookup(h, "node1");
}

static void hsl(SlColor c, double *h, double *s, double *l) {
  double mx = MAX(c.r, MAX(c.g, c.b)), mn = MIN(c.r, MIN(c.g, c.b)), d = mx - mn;
  *l = (mx + mn) / 2;
  *s = d > 0 ? d / (1 - fabs(2 * *l - 1)) : 0;
  *h = d <= 0 ? 0 : mx == c.r ? fmod((c.g - c.b) / d + 6, 6) / 6 : mx == c.g ? ((c.b - c.r) / d + 2) / 6 : ((c.r - c.g) / d + 4) / 6;
}

static gboolean resolve(const Look *k, xmlNodePtr el, SlColor *out) {
  xmlDocPtr d = xmlNewDoc(BAD_CAST "1.0");
  xmlNodePtr r = xmlNewNode(NULL, BAD_CAST "x");
  xmlDocSetRootElement(d, r);
  xmlAddChild(r, xmlDocCopyNode(el, d, 1));
  gboolean ok = k->look->color && k->look->color(r, out, k->look->data);
  xmlFreeDoc(d);
  return ok;
}

static char *list_color(const Look *k, const char *label, const char *list, int idx, int cnt) {
  xmlNodePtr lst = od_xml_child(label_of(k->c, label), list), el[16];
  int n = 0;
  OD_XML_FOREACH(c, lst) if (n < 16) el[n++] = c;
  if (!n) return NULL;
  char *meth = od_xml_attr(lst, "meth"), *dir = od_xml_attr(lst, "hueDir");
  xmlNodePtr pick = el[0];
  double off[4] = {0, 0, 0, 0};
  if (meth && !strcmp(meth, "repeat")) pick = el[idx % n];
  else if (n > 1) {
    double f = cnt <= 1 ? 0 : meth && !strcmp(meth, "cycle") ? idx * 2.0 / cnt : (double)idx / (cnt - 1);
    if (f > 1) f = 2 - f;
    f *= n - 1;
    int a = CLAMP((int)floor(f), 0, n - 2);
    f -= a;
    SlColor x, y;
    pick = el[a];
    if (f > 0.999) { pick = el[a + 1]; f = 0; }
    if (f > 0.001 && resolve(k, el[a], &x) && resolve(k, el[a + 1], &y)) {
      double p[3], q[3];
      hsl(x, &p[0], &p[1], &p[2]);
      hsl(y, &q[0], &q[1], &q[2]);
      double dh = q[0] - p[0];
      if (dir && !strcmp(dir, "ccw")) { if (dh > 0) dh -= 1; } else if (dir && !strcmp(dir, "cw")) { if (dh < 0) dh += 1; }
      else if (dh > 0.5) dh -= 1;
      else if (dh < -0.5) dh += 1;
      off[0] = dh * f * 21600000;
      off[1] = (q[1] - p[1]) * f * 100000;
      off[2] = (q[2] - p[2]) * f * 100000;
      off[3] = (y.a - x.a) * f * 100000;
    }
  }
  g_free(meth);
  g_free(dir);
  GString *o = g_string_new(NULL);
  char *name = od_xml_attr(pick, "val");
  char *body = g_markup_escape_text(name ? name : "", -1);
  g_string_append_printf(o, "<a:%s val=\"%s\">", (const char *)pick->name, body);
  g_free(body);
  g_free(name);
  if (strcmp((const char *)pick->name, "schemeClr") && strcmp((const char *)pick->name, "srgbClr") && strcmp((const char *)pick->name, "prstClr")) {
    g_string_assign(o, "<a:schemeClr val=\"accent1\">");
    OD_XML_FOREACH(t, pick) (void)t;
  } else OD_XML_FOREACH(t, pick) {
    char *v = od_xml_attr(t, "val");
    if (v) g_string_append_printf(o, "<a:%s val=\"%d\"/>", (const char *)t->name, (int)CLAMP(g_ascii_strtod(v, NULL) * (strchr(v, '%') ? 1000 : 1), -1e8, 1e8));
    else g_string_append_printf(o, "<a:%s/>", (const char *)t->name);
    g_free(v);
  }
  static const char *const tr[4] = {"hueOff", "satOff", "lumOff", "alphaOff"};
  for (int i = 0; i < 4; i++) g_string_append_printf(o, "<a:%s val=\"%d\"/>", tr[i], (int)off[i]);
  if (!strncmp(o->str, "<a:srgbClr", 10)) g_string_append(o, "</a:srgbClr>");
  else if (!strncmp(o->str, "<a:prstClr", 10)) g_string_append(o, "</a:prstClr>");
  else g_string_append(o, "</a:schemeClr>");
  return g_string_free(o, FALSE);
}

static int ref_idx(const Look *k, const char *label, const char *ref, int def) {
  xmlNodePtr n = od_xml_child(od_xml_child(label_of(k->s, label), "style"), ref);
  char *v = n ? od_xml_attr(n, "idx") : NULL;
  int i = v ? CLAMP(atoi(v), 0, 3) : def;
  g_free(v);
  return i;
}

static char *font_color(const Look *k, const char *label) {
  OD_XML_FOREACH(c, od_xml_child(od_xml_child(label_of(k->s, label), "style"), "fontRef")) {
    char *v = od_xml_is(c, "schemeClr") ? od_xml_attr(c, "val") : NULL;
    if (v && !strpbrk(v, "\"<>&")) { char *r = g_strdup_printf("<a:schemeClr val=\"%s\"/>", v); g_free(v); return r; }
    g_free(v);
  }
  return NULL;
}

static xmlNodePtr open_xml(const char *xml, const char *ns, xmlDocPtr *doc) {
  *doc = NULL;
  if (!xml) return NULL;
  char *s = g_strconcat("<x ", ns, ">", xml, "</x>", NULL);
  *doc = xmlReadMemory(s, strlen(s), NULL, NULL, XML_PARSE_NONET | XML_PARSE_HUGE | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  g_free(s);
  OD_XML_FOREACH(c, *doc ? xmlDocGetRootElement(*doc) : NULL) return c;
  return NULL;
}

static char *plain(xmlNodePtr n) {
  xmlDocPtr doc = xmlNewDoc(BAD_CAST "1.0");
  xmlNodePtr c = xmlDocCopyNode(n, doc, 1);
  xmlDocSetRootElement(doc, c);
  xmlReconciliateNs(doc, c);
  char *s = sl_xml_node_string(c);
  xmlFreeDoc(doc);
  if (!s || !strstr(s, " xmlns:")) return s;
  GString *o = g_string_new(NULL);
  for (const char *p = s; *p;) {
    const char *d = strstr(p, " xmlns:"), *q = d ? strchr(d, '"') : NULL, *e = q ? strchr(q + 1, '"') : NULL;
    if (!e) { g_string_append(o, p); break; }
    const char *pre = d + 7;
    g_string_append_len(o, p, d - p);
    if (strncmp(pre, "a=", 2) && strncmp(pre, "r=", 2) && strncmp(pre, "dgm=", 4) && strncmp(pre, "dsp=", 4)) g_string_append_len(o, d, e + 1 - d);
    p = e + 1;
  }
  g_free(s);
  return g_string_free(o, FALSE);
}

static char *part_of(const char *sppr, const char *ns, const char *const *names) {
  xmlDocPtr d;
  char *r = NULL;
  if (!sppr || g_str_has_suffix(sppr, ":spPr/>")) return NULL;
  xmlNodePtr n = open_xml(sppr, ns, &d);
  OD_XML_FOREACH(c, n) for (int i = 0; names[i] && !r; i++) if (od_xml_is(c, names[i])) r = plain(c);
  if (d) xmlFreeDoc(d);
  return r;
}

static const char *const fills[] = {"noFill", "solidFill", "gradFill", "blipFill", "pattFill", NULL}, *const lines[] = {"ln", NULL}, *const geos[] = {"prstGeom", "custGeom", NULL},
    *const effects[] = {"effectLst", NULL};

static int emu(double pt) { return (int)CLAMP(floor(pt * SL_EMU_PER_PT + 0.5), -2e9, 2e9); }

static void put_esc(GString *o, const char *s) {
  for (const char *p = s ? s : ""; *p; p++)
    switch (*p) {
      case '&': g_string_append(o, "&amp;"); break;
      case '<': g_string_append(o, "&lt;"); break;
      case '>': g_string_append(o, "&gt;"); break;
      case '"': g_string_append(o, "&quot;"); break;
      default: if ((guchar)*p >= 0x20 || *p == '\t') g_string_append_c(o, *p);
    }
}

static void put_rpr(GString *o, const char *tag, const char *xml, double size, gboolean keep_size) {
  xmlDocPtr d;
  xmlNodePtr n = open_xml(xml, "xmlns:a=\"" SM_NS_A "\" xmlns:r=\"" SM_NS_R "\" xmlns:a14=\"a14\" xmlns:a16=\"a16\" xmlns:p=\"p\" xmlns:dgm=\"d\"", &d);
  g_string_append_printf(o, "<a:%s", tag);
  gboolean sz = FALSE;
  for (xmlAttrPtr a = n ? n->properties : NULL; a; a = a->next) {
    const char *k = (const char *)a->name;
    if (a->ns || !strcmp(k, "kern") || !strcmp(k, "dirty") || !strcmp(k, "smtClean") || !strcmp(k, "err") || (!strcmp(k, "sz") && !keep_size)) continue;
    sz |= !strcmp(k, "sz");
    xmlChar *v = xmlNodeListGetString(d, a->children, 1);
    g_string_append_printf(o, " %s=\"", k);
    put_esc(o, (const char *)v);
    g_string_append_c(o, '"');
    xmlFree(v);
  }
  if (!sz) g_string_append_printf(o, " sz=\"%d\"", (int)(size * 100 + 0.5));
  g_string_append(o, " kern=\"1200\">");
  OD_XML_FOREACH(c, n) {
    if (g_str_has_prefix((const char *)c->name, "hlink") || od_xml_is(c, "extLst")) continue;
    char *s = plain(c);
    if (s && !strstr(s, "|")) g_string_append(o, s);
    g_free(s);
  }
  g_string_append_printf(o, "</a:%s>", tag);
  if (d) xmlFreeDoc(d);
}

static void put_text(GString *o, const SmShape *s) {
  static const char *const al[] = {"l", "ctr", "r", "just"};
  const SlText *t = s->text;
  g_string_append_printf(o, "<dsp:txBody><a:bodyPr spcFirstLastPara=\"0\" vert=\"horz\" wrap=\"square\" lIns=\"%d\" tIns=\"%d\" rIns=\"%d\" bIns=\"%d\" numCol=\"1\" spcCol=\"1270\" anchor=\"%s\" anchorCtr=\"%d\"><a:noAutofit/></a:bodyPr><a:lstStyle/>",
                         emu(t->ins_l), emu(t->ins_t), emu(t->ins_r), emu(t->ins_b), t->anchor == SL_ANCHOR_TOP ? "t" : t->anchor == SL_ANCHOR_BOTTOM ? "b" : "ctr", t->anchor_ctr);
  for (int i = 0; i < t->n_paras; i++) {
    const SlPara *p = &t->paras[i];
    double big = p->end_size;
    for (int k = 0; k < p->n_runs; k++) big = k ? MAX(big, p->runs[k].size) : p->runs[k].size;
    gboolean b = p->bullet != SL_BULLET_NONE;
    g_string_append_printf(o, "<a:p><a:pPr marL=\"%d\" lvl=\"%d\" indent=\"%d\" algn=\"%s\" defTabSz=\"%d\"><a:lnSpc><a:spcPct val=\"90000\"/></a:lnSpc><a:spcBef><a:spcPct val=\"0\"/></a:spcBef>"
                           "<a:spcAft><a:spcPct val=\"%d\"/></a:spcAft>%s</a:pPr>", emu(p->mar_l), p->level, emu(p->indent), al[p->align], (int)(big * 44450), b ? 15000 : 35000,
                           b ? "<a:buChar char=\"•\"/>" : "<a:buNone/>");
    for (int k = 0; k < p->n_runs; k++) {
      const SlRun *r = &p->runs[k];
      gboolean own = s->cust_t && r->rpr_xml && strstr(r->rpr_xml, " sz=\"");
      g_string_append(o, r->kind == SL_RUN_BREAK ? "<a:br>" : "<a:r>");
      put_rpr(o, "rPr", r->rpr_xml, r->size, own);
      if (r->kind == SL_RUN_BREAK) g_string_append(o, "</a:br>");
      else { g_string_append(o, "<a:t>"); put_esc(o, r->text); g_string_append(o, "</a:t></a:r>"); }
    }
    if (!p->n_runs) put_rpr(o, "endParaRPr", p->endrpr_xml, p->end_size, FALSE);
    g_string_append(o, "</a:p>");
  }
  g_string_append(o, "</dsp:txBody>");
}

static void put_path(GString *o, const SmShape *s) {
  g_string_append_printf(o, "<a:custGeom><a:avLst/><a:gdLst/><a:ahLst/><a:cxnLst/><a:rect l=\"0\" t=\"0\" r=\"0\" b=\"0\"/><a:pathLst><a:path%s>", s->filled ? "" : " fill=\"none\"");
  char **w = g_strsplit(s->path, " ", -1);
  for (int i = 0; w[i] && w[i + 1] && w[i + 2]; i += 3)
    g_string_append_printf(o, "<a:%s><a:pt x=\"%d\" y=\"%d\"/></a:%s>", *w[i] == 'M' ? "moveTo" : "lnTo", emu(g_ascii_strtod(w[i + 1], NULL)), emu(g_ascii_strtod(w[i + 2], NULL)),
                           *w[i] == 'M' ? "moveTo" : "lnTo");
  if (s->filled) g_string_append(o, "<a:close/>");
  g_strfreev(w);
  g_string_append(o, "</a:path></a:pathLst></a:custGeom>");
}

static void put_shape(GString *o, const Look *k, const SmModel *m, const SmLayout *l, const SmShape *s) {
  const SmPres *p = &l->pres[s->pres];
  const char *own = p->old >= 0 ? m->p[p->old].sppr : NULL, *lb = p->style ? p->style : "node1";
  g_string_append_printf(o, "<dsp:sp modelId=\"%s\"><dsp:nvSpPr><dsp:cNvPr id=\"0\" name=\"\"/><dsp:cNvSpPr/></dsp:nvSpPr><dsp:spPr><a:xfrm", p->id);
  if (s->rot) g_string_append_printf(o, " rot=\"%d\"", (int)(s->rot * 60000 + 0.5));
  if (s->flip_h) g_string_append(o, " flipH=\"1\"");
  if (s->flip_v) g_string_append(o, " flipV=\"1\"");
  g_string_append_printf(o, "><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></a:xfrm>", emu(s->x), emu(s->y), MAX(0, emu(s->w)), MAX(0, emu(s->h)));
  char *geo = part_of(own, m->ns, geos);
  if (s->path) put_path(o, s);
  else if (geo) g_string_append(o, geo);
  else {
    g_string_append_printf(o, "<a:prstGeom prst=\"%s\"><a:avLst>", s->type);
    gboolean one = sl_geom_one_adj(s->type);
    for (int i = 0; i < 8; i++) if (!isnan(s->adj[i])) {
      if (one && i) break;
      char name[8];
      g_snprintf(name, sizeof name, one ? "adj" : "adj%d", i + 1);
      g_string_append_printf(o, "<a:gd name=\"%s\" fmla=\"val %d\"/>", name, (int)CLAMP(s->adj[i], -1e8, 1e8));
    }
    g_string_append(o, "</a:avLst></a:prstGeom>");
  }
  g_free(geo);
  int fi = ref_idx(k, lb, "fillRef", 1), li = ref_idx(k, lb, "lnRef", 2), ei = ref_idx(k, lb, "effectRef", 0);
  char *fc = list_color(k, lb, "fillClrLst", p->idx, p->cnt), *lc = list_color(k, lb, "linClrLst", p->idx, p->cnt), *tc = list_color(k, lb, "txFillClrLst", p->idx, p->cnt);
  gboolean line = s->path && !s->filled;
  char *f = part_of(own, m->ns, fills), *ln = part_of(own, m->ns, lines), *ef = part_of(own, m->ns, effects);
  if (!f && p->old < 0 && !line && !s->hide && m->p[p->assoc].type <= SM_ASST) f = part_of(m->p[p->assoc].sppr, m->ns, fills);
  if (line || s->hide) g_string_append(o, "<a:noFill/>");
  else if (f) g_string_append(o, f);
  else if (s->blip) g_string_append_printf(o, "<a:solidFill>%s</a:solidFill>", fc ? fc : "<a:schemeClr val=\"accent1\"><a:tint val=\"40000\"/></a:schemeClr>");
  else if (!fi) g_string_append(o, "<a:noFill/>");
  else if (fi == 1) g_string_append_printf(o, "<a:solidFill>%s</a:solidFill>", fc ? fc : "<a:schemeClr val=\"accent1\"/>");
  if (s->hide) g_string_append(o, "<a:ln><a:noFill/></a:ln>");
  else if (ln) g_string_append(o, ln);
  else if (li) g_string_append_printf(o, "<a:ln><a:solidFill>%s</a:solidFill>%s%s</a:ln>", lc ? lc : line ? "<a:schemeClr val=\"accent1\"/>" : "<a:schemeClr val=\"lt1\"/>",
                                      line && s->arrows[0] ? "<a:headEnd type=\"arrow\"/>" : "", line && s->arrows[1] ? "<a:tailEnd type=\"arrow\"/>" : "");
  else g_string_append(o, "<a:ln><a:noFill/></a:ln>");
  if (s->hide) g_string_append(o, "<a:effectLst/>");
  else if (ef) g_string_append(o, ef);
  else if (!ei) g_string_append(o, "<a:effectLst/>");
  char *q = tc ? NULL : font_color(k, lb);
  const char *zero = "<a:scrgbClr r=\"0\" g=\"0\" b=\"0\"/>";
  g_string_append_printf(o, "</dsp:spPr><dsp:style><a:lnRef idx=\"%d\">%s</a:lnRef><a:fillRef idx=\"%d\">%s</a:fillRef><a:effectRef idx=\"%d\">%s</a:effectRef><a:fontRef idx=\"minor\">%s</a:fontRef></dsp:style>",
                         s->hide ? 0 : li, lc ? lc : zero, s->hide || line ? 0 : fi, fc ? fc : zero, s->hide ? 0 : ei, fc ? fc : zero, tc ? tc : q ? q : "<a:schemeClr val=\"lt1\"/>");
  g_free(q);
  g_free(fc); g_free(lc); g_free(tc); g_free(f); g_free(ln); g_free(ef);
  if (s->text) {
    put_text(o, s);
    g_string_append(o, "<dsp:txXfrm");
    double turn = fmod(s->tx_rot - s->rot + 900, 360) - 180;
    if (fabs(turn) > 0.01) g_string_append_printf(o, " rot=\"%d\"", (int)(turn * 60000));
    g_string_append_printf(o, "><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></dsp:txXfrm>", emu(s->tx[0]), emu(s->tx[1]), MAX(0, emu(s->tx[2])), MAX(0, emu(s->tx[3])));
  }
  g_string_append(o, "</dsp:sp>");
}

char *sm_drawing_xml(SmModel *m, SmLayout *l, const SmLook *look) {
  Look k = {.look = look};
  k.c = labels(look->colors, &k.colors);
  k.s = labels(look->style, &k.style);
  for (int i = 0; i < l->n_pres; i++) if (!l->pres[i].id) {
    char *u = g_uuid_string_random(), *up = g_ascii_strup(u, -1);
    l->pres[i].id = g_strconcat("{", up, "}", NULL);
    g_free(u);
    g_free(up);
  }
  GString *o = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<dsp:drawing xmlns:dgm=\"" SM_NS_DGM "\" xmlns:dsp=\"" SM_NS_DSP "\" xmlns:a=\"" SM_NS_A
                            "\" xmlns:r=\"" SM_NS_R "\"><dsp:spTree><dsp:nvGrpSpPr><dsp:cNvPr id=\"0\" name=\"\"/><dsp:cNvGrpSpPr/></dsp:nvGrpSpPr><dsp:grpSpPr/>");
  for (int i = 0; i < l->n; i++) put_shape(o, &k, m, l, &l->shapes[i]);
  g_string_append(o, "</dsp:spTree></dsp:drawing>");
  g_hash_table_unref(k.c);
  g_hash_table_unref(k.s);
  if (k.colors) xmlFreeDoc(k.colors);
  if (k.style) xmlFreeDoc(k.style);
  return g_string_free(o, FALSE);
}

static void uuid(GString *o) {
  char *u = g_uuid_string_random(), *up = g_ascii_strup(u, -1);
  g_string_append_printf(o, "{%s}", up);
  g_free(u);
  g_free(up);
}

static void put_pt(GString *o, const SmPoint *p, const char *type, const char *cxn) {
  g_string_append_printf(o, "<dgm:pt modelId=\"%s\"", p->id);
  if (type) g_string_append_printf(o, " type=\"%s\"", type);
  if (cxn) g_string_append_printf(o, " cxnId=\"%s\"", cxn);
  g_string_append_printf(o, ">%s%s%s%s</dgm:pt>", p->prset ? p->prset : "<dgm:prSet/>", p->sppr ? p->sppr : "<dgm:spPr/>", p->t ? p->t : "", p->ext ? p->ext : "");
}

char *sm_data_xml(SmModel *m, SmLayout *l, const char *def_id, const char *drawing_rel) {
  static const char *const types[] = {"doc", NULL, "asst", "parTrans", "sibTrans"};
  GString *o = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<dgm:dataModel ");
  g_string_append_printf(o, "%s><dgm:ptLst>", m->ns);
  for (int i = 0; i < m->n; i++) {
    const SmPoint *p = &m->p[i];
    if (p->type != SM_PRES) put_pt(o, p, types[p->type], p->owner >= 0 ? m->p[p->owner].cxn : NULL);
  }
  for (int i = 0; i < l->n_pres; i++) {
    const SmPres *p = &l->pres[i];
    const SmPoint *old = p->old >= 0 ? &m->p[p->old] : NULL;
    xmlDocPtr d;
    xmlNodePtr n = open_xml(old && old->prset ? old->prset : "<dgm:prSet/>", m->ns, &d);
    g_string_append_printf(o, "<dgm:pt modelId=\"%s\" type=\"pres\"><dgm:prSet presAssocID=\"%s\" presName=\"", p->id, m->p[p->assoc].id);
    put_esc(o, p->name);
    g_string_append_c(o, '"');
    if (p->style) { g_string_append(o, " presStyleLbl=\""); put_esc(o, p->style); g_string_append_printf(o, "\" presStyleIdx=\"%d\" presStyleCnt=\"%d\"", p->idx, p->cnt); }
    else g_string_append(o, " presStyleCnt=\"0\"");
    for (xmlAttrPtr a = n ? n->properties : NULL; a; a = a->next) {
      if (a->ns || g_str_has_prefix((const char *)a->name, "pres")) continue;
      xmlChar *v = xmlNodeListGetString(d, a->children, 1);
      g_string_append_printf(o, " %s=\"", (const char *)a->name);
      put_esc(o, (const char *)v);
      g_string_append_c(o, '"');
      xmlFree(v);
    }
    g_string_append_c(o, '>');
    if (n && od_xml_child(n, "presLayoutVars")) { char *s = plain(od_xml_child(n, "presLayoutVars")); g_string_append(o, s); g_free(s); }
    else if (p->vars) g_string_append(o, p->vars);
    if (n && od_xml_child(n, "style")) { char *s = plain(od_xml_child(n, "style")); g_string_append(o, s); g_free(s); }
    if (d) xmlFreeDoc(d);
    g_string_append(o, "</dgm:prSet>");
    char *f = !old && m->p[p->assoc].type <= SM_ASST && p->style ? part_of(m->p[p->assoc].sppr, m->ns, fills) : NULL;
    if (f) g_string_append_printf(o, "<dgm:spPr>%s</dgm:spPr>", f);
    else g_string_append(o, old && old->sppr ? old->sppr : "<dgm:spPr/>");
    if (old && old->t) g_string_append(o, old->t);
    if (old && old->ext) g_string_append(o, old->ext);
    g_string_append(o, "</dgm:pt>");
    g_free(f);
  }
  g_string_append(o, "</dgm:ptLst><dgm:cxnLst>");
  for (int i = 0; i < m->n; i++) for (int k = 0; k < m->p[i].n_ch; k++) {
    const SmPoint *c = &m->p[m->p[i].ch[k]];
    g_string_append_printf(o, "<dgm:cxn modelId=\"%s\" srcId=\"%s\" destId=\"%s\" srcOrd=\"%d\" destOrd=\"0\"", c->cxn, m->p[i].id, c->id, k);
    if (c->par >= 0) g_string_append_printf(o, " parTransId=\"%s\"", m->p[c->par].id);
    if (c->sib >= 0) g_string_append_printf(o, " sibTransId=\"%s\"", m->p[c->sib].id);
    g_string_append(o, "/>");
  }
  for (guint i = 0; i < m->more->len; i++) g_string_append(o, m->more->pdata[i]);
  char *id = g_markup_escape_text(def_id, -1);
  int *used = g_new0(int, m->n);
  for (int i = 0; i < l->n_pres; i++) {
    const SmPres *p = &l->pres[i];
    if (p->parent < 0) {
      g_string_append(o, "<dgm:cxn modelId=\""); uuid(o);
      g_string_append_printf(o, "\" type=\"presOf\" srcId=\"%s\" destId=\"%s\" srcOrd=\"%d\" destOrd=\"0\" presId=\"%s\"/>", m->p[p->assoc].id, p->id, used[p->assoc]++, id);
    }
    for (int k = 0; k < p->n_of; k++) {
      g_string_append(o, "<dgm:cxn modelId=\""); uuid(o);
      g_string_append_printf(o, "\" type=\"presOf\" srcId=\"%s\" destId=\"%s\" srcOrd=\"%d\" destOrd=\"%d\" presId=\"%s\"/>", m->p[p->of[k]].id, p->id, used[p->of[k]]++, k, id);
    }
  }
  for (int i = 0; i < l->n_pres; i++) {
    const SmPres *p = &l->pres[i];
    if (p->parent < 0) continue;
    g_string_append(o, "<dgm:cxn modelId=\""); uuid(o);
    g_string_append_printf(o, "\" type=\"presParOf\" srcId=\"%s\" destId=\"%s\" srcOrd=\"%d\" destOrd=\"0\" presId=\"%s\"/>", l->pres[p->parent].id, p->id, p->order, id);
  }
  g_free(used);
  g_free(id);
  g_string_append_printf(o, "</dgm:cxnLst>%s%s<dgm:extLst><a:ext uri=\"http://schemas.microsoft.com/office/drawing/2008/diagram\"><dsp:dataModelExt xmlns:dsp=\"" SM_NS_DSP "\" relId=\"",
                         m->bg ? m->bg : "<dgm:bg/>", m->whole ? m->whole : "<dgm:whole/>");
  put_esc(o, drawing_rel);
  g_string_append_printf(o, "\" minVer=\"http://schemas.openxmlformats.org/drawingml/2006/diagram\"/></a:ext>%s</dgm:extLst></dgm:dataModel>", m->exts ? m->exts : "");
  return g_string_free(o, FALSE);
}

char *sm_take_rels(char **xml) {
  GRegex *re = g_regex_new(" r:[a-z]+=\"([^\"|]+)\\|([^\"]+)\"", G_REGEX_OPTIMIZE, 0, NULL);
  GMatchInfo *mi;
  if (!g_regex_match(re, *xml, 0, &mi)) { g_match_info_free(mi); g_regex_unref(re); return NULL; }
  GHashTable *ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GString *r = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">"), *o = g_string_new(NULL);
  int at = 0;
  for (; g_match_info_matches(mi); g_match_info_next(mi, NULL)) {
    int a, b, k0, k1;
    g_match_info_fetch_pos(mi, 0, &a, &b);
    g_match_info_fetch_pos(mi, 1, &k0, &k1);
    char *ty = g_match_info_fetch(mi, 1), *to = g_match_info_fetch(mi, 2), *key = g_strconcat(ty, "|", to, NULL);
    int id = GPOINTER_TO_INT(g_hash_table_lookup(ids, key));
    if (!id) {
      id = g_hash_table_size(ids) + 1;
      gboolean ext = g_str_has_prefix(to, "ext:");
      g_string_append_printf(r, "<Relationship Id=\"rId%d\" Type=\"%s%s\" Target=\"%s%s\"%s/>", id, strchr(ty, '/') ? "" : "http://schemas.openxmlformats.org/officeDocument/2006/relationships/",
                             ty, ext ? "" : "/", ext ? to + 4 : to, ext ? " TargetMode=\"External\"" : "");
      g_hash_table_insert(ids, key, GINT_TO_POINTER(id));
    } else g_free(key);
    g_string_append_len(o, *xml + at, k0 - at);
    g_string_append_printf(o, "rId%d\"", id);
    at = b;
    g_free(ty);
    g_free(to);
  }
  g_string_append(o, *xml + at);
  g_match_info_free(mi);
  g_regex_unref(re);
  g_hash_table_unref(ids);
  g_free(*xml);
  *xml = g_string_free(o, FALSE);
  g_string_append(r, "</Relationships>");
  return g_string_free(r, FALSE);
}
