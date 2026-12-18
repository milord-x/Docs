#include "smart.h"
#include "pptx.h"
#include "../util.h"
#include <libxml/parser.h>
#include <string.h>

#define MAX_NODES 20000
#define MAX_DEPTH 60

static char *rs(const char *s) { return s ? g_ref_string_new(s) : NULL; }
static char *rs_ref(char *s) { return s ? g_ref_string_acquire(s) : NULL; }
static void rs_free(char *s) { if (s) g_ref_string_release(s); }
static void rs_take(char **slot, char *s) { rs_free(*slot); *slot = s; }

static char *new_id(void) {
  char *u = g_uuid_string_random(), *up = g_ascii_strup(u, -1), *q = g_strconcat("{", up, "}", NULL), *r = rs(q);
  g_free(u); g_free(up); g_free(q);
  return r;
}

static char *node_xml(xmlNodePtr n, char **decl) {
  if (!n) return NULL;
  xmlDocPtr d = xmlNewDoc(BAD_CAST "1.0");
  xmlNodePtr c = xmlDocCopyNode(n, d, 1);
  xmlDocSetRootElement(d, c);
  xmlReconciliateNs(d, c);
  char *s = sl_xml_node_string(c);
  xmlFreeDoc(d);
  for (int i = 0; decl[i]; i++) {
    if (!strstr(s, decl[i])) continue;
    char **p = g_strsplit(s, decl[i], -1);
    g_free(s);
    s = g_strjoinv("", p);
    g_strfreev(p);
  }
  char *r = rs(s);
  g_free(s);
  return r;
}

static xmlNodePtr frag(const char *xml, const char *ns, xmlDocPtr *doc) {
  *doc = NULL;
  if (!xml) return NULL;
  char *s = g_strconcat("<x ", ns ? ns : "", ">", xml, "</x>", NULL);
  *doc = xmlReadMemory(s, strlen(s), NULL, NULL, XML_PARSE_NONET | XML_PARSE_HUGE | XML_PARSE_NOERROR | XML_PARSE_NOWARNING);
  g_free(s);
  OD_XML_FOREACH(c, *doc ? xmlDocGetRootElement(*doc) : NULL) return c;
  return NULL;
}

static char **ns_decl(const char *ns) {
  GPtrArray *a = g_ptr_array_new();
  char **w = g_strsplit(ns, " ", -1);
  for (int i = 0; w[i]; i++) if (*w[i]) g_ptr_array_add(a, g_strconcat(" ", w[i], NULL));
  g_strfreev(w);
  g_ptr_array_add(a, NULL);
  return (char **)g_ptr_array_free(a, FALSE);
}

static char *frag_xml(const SmModel *m, xmlNodePtr n) {
  char **d = ns_decl(m->ns), *s = node_xml(n, d);
  g_strfreev(d);
  return s;
}

static void point_free(SmPoint *p) {
  rs_free(p->id); rs_free(p->cxn); rs_free(p->prset); rs_free(p->sppr); rs_free(p->t); rs_free(p->ext);
  rs_free(p->assoc); rs_free(p->name);
  g_free(p->ch);
}

SmModel *sm_model_ref(SmModel *m) { if (m) m->ref++; return m; }

void sm_model_unref(SmModel *m) {
  if (!m || --m->ref > 0) return;
  for (int i = 0; i < m->n; i++) point_free(&m->p[i]);
  g_free(m->p);
  rs_free(m->ns); rs_free(m->bg); rs_free(m->whole); rs_free(m->exts);
  g_ptr_array_unref(m->more);
  if (m->pres) g_hash_table_unref(m->pres);
  g_free(m);
}

static SmModel *model_empty(void) {
  SmModel *m = g_new0(SmModel, 1);
  m->ref = 1;
  m->doc = -1;
  m->more = g_ptr_array_new_with_free_func((GDestroyNotify)rs_free);
  return m;
}

static int add_point(SmModel *m, SmType type) {
  if (!(m->n & (m->n - 1)) && (m->n >= 16 || !m->n)) m->p = g_renew(SmPoint, m->p, MAX(m->n * 2, 16));
  m->p[m->n] = (SmPoint){.type = type, .parent = -1, .par = -1, .sib = -1, .owner = -1};
  return m->n++;
}

SmModel *sm_model_new(void) {
  SmModel *m = model_empty();
  m->ns = rs("xmlns:dgm=\"" SM_NS_DGM "\" xmlns:a=\"" SM_NS_A "\" xmlns:r=\"" SM_NS_R "\"");
  m->doc = add_point(m, SM_DOC);
  m->p[0].id = new_id();
  m->p[0].prset = rs("<dgm:prSet/>");
  m->p[0].sppr = rs("<dgm:spPr/>");
  return m;
}

SmModel *sm_model_copy(const SmModel *s) {
  SmModel *m = g_new(SmModel, 1);
  *m = *s;
  m->ref = 1;
  m->pres = NULL;
  int cap = 16;
  while (cap < s->n) cap *= 2;
  m->p = g_new(SmPoint, cap);
  for (int i = 0; i < s->n; i++) {
    SmPoint *p = &m->p[i];
    *p = s->p[i];
    rs_ref(p->id); rs_ref(p->cxn); rs_ref(p->prset); rs_ref(p->sppr); rs_ref(p->t); rs_ref(p->ext); rs_ref(p->assoc); rs_ref(p->name);
    p->ch = p->n_ch ? g_memdup2(p->ch, sizeof(int) * p->n_ch) : NULL;
  }
  rs_ref(m->ns); rs_ref(m->bg); rs_ref(m->whole); rs_ref(m->exts);
  m->more = g_ptr_array_new_with_free_func((GDestroyNotify)rs_free);
  for (guint i = 0; i < s->more->len; i++) g_ptr_array_add(m->more, rs_ref(s->more->pdata[i]));
  return m;
}

int sm_count(const SmModel *m) {
  int n = 0;
  for (int i = 0; i < m->n; i++) n += m->p[i].type == SM_NODE || m->p[i].type == SM_ASST;
  return n;
}

int sm_find(const SmModel *m, const char *id) {
  for (int i = 0; id && i < m->n; i++) if (!strcmp(m->p[i].id, id)) return i;
  return -1;
}

static void add_child(SmModel *m, int parent, int at, int child) {
  SmPoint *p = &m->p[parent];
  if (at < 0 || at > p->n_ch) at = p->n_ch;
  p->ch = g_renew(int, p->ch, p->n_ch + 1);
  memmove(p->ch + at + 1, p->ch + at, sizeof(int) * (p->n_ch - at));
  p->ch[at] = child;
  p->n_ch++;
  m->p[child].parent = parent;
}

static void set_depth(SmModel *m, int i, int depth) {
  m->p[i].depth = depth;
  for (int k = 0; k < m->p[i].n_ch; k++) set_depth(m, m->p[i].ch[k], depth + 1);
}

static char *simple_attr(xmlNodePtr n, const char *name) { return od_xml_attr(n, name); }

typedef struct { int src, dst, ord, seq; char *id, *par, *sib; } Cx;

static int cx_cmp(gconstpointer a, gconstpointer b) {
  const Cx *x = a, *y = b;
  return x->src != y->src ? x->src - y->src : x->ord != y->ord ? x->ord - y->ord : x->seq - y->seq;
}

static void name_rels(xmlNodePtr n, GHashTable *rels, int depth) {
  for (xmlAttrPtr a = n->properties; a && rels; a = a->next) {
    if (!a->ns || (strcmp((const char *)a->ns->href, SM_NS_R) && !strstr((const char *)a->ns->href, "officeDocument/relationships"))) continue;
    xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
    const char *to = v ? g_hash_table_lookup(rels, v) : NULL;
    if (to) xmlSetNsProp(n, a->ns, a->name, BAD_CAST to);
    xmlFree(v);
  }
  if (depth < 200) for (xmlNodePtr c = n->children; c; c = c->next) if (c->type == XML_ELEMENT_NODE) name_rels(c, rels, depth + 1);
}

SmModel *sm_model_parse(GBytes *data, GHashTable *rels) {
  xmlDocPtr d = od_xml_parse(data);
  xmlNodePtr root = d ? xmlDocGetRootElement(d) : NULL, pts = od_xml_child(root, "ptLst");
  if (!root || !od_xml_is(root, "dataModel") || !pts) { if (d) xmlFreeDoc(d); return NULL; }
  if (rels && g_hash_table_size(rels)) name_rels(root, rels, 0);
  SmModel *m = model_empty();
  GString *ns = g_string_new(NULL);
  gboolean have_r = FALSE, have_dgm = FALSE, have_a = FALSE;
  for (xmlNsPtr n = root->nsDef; n; n = n->next) {
    if (!n->prefix) continue;
    char *h = g_markup_escape_text((const char *)n->href, -1);
    g_string_append_printf(ns, "%sxmlns:%s=\"%s\"", ns->len ? " " : "", n->prefix, h);
    g_free(h);
    have_r |= !strcmp((const char *)n->prefix, "r");
    have_dgm |= !strcmp((const char *)n->prefix, "dgm");
    have_a |= !strcmp((const char *)n->prefix, "a");
  }
  const char *dgm = root->ns ? (const char *)root->ns->href : SM_NS_DGM;
  if (!have_dgm || strcmp(dgm, SM_NS_DGM)) { g_string_free(ns, TRUE); sm_model_unref(m); xmlFreeDoc(d); return NULL; }
  if (!have_a) g_string_append(ns, " xmlns:a=\"" SM_NS_A "\"");
  if (!have_r) g_string_append(ns, " xmlns:r=\"" SM_NS_R "\"");
  m->ns = rs(ns->str);
  g_string_free(ns, TRUE);
  char **decl = ns_decl(m->ns);
  GHashTable *ids = g_hash_table_new(g_str_hash, g_str_equal);
  OD_XML_FOREACH(p, pts) {
    if (!od_xml_is(p, "pt") || m->n >= MAX_NODES * 8) continue;
    char *id = simple_attr(p, "modelId"), *ty = simple_attr(p, "type");
    SmType type = !ty || !strcmp(ty, "node") ? SM_NODE : !strcmp(ty, "doc") ? SM_DOC : !strcmp(ty, "asst") ? SM_ASST : !strcmp(ty, "parTrans") ? SM_PAR
                : !strcmp(ty, "sibTrans") ? SM_SIB : !strcmp(ty, "pres") ? SM_PRES : SM_NODE;
    g_free(ty);
    if (!id || !*id || strpbrk(id, "\"<>&'|") || g_hash_table_contains(ids, id) || (type == SM_DOC && m->doc >= 0)) { g_free(id); continue; }
    int i = add_point(m, type);
    SmPoint *q = &m->p[i];
    q->id = rs(id);
    g_free(id);
    g_hash_table_insert(ids, q->id, GINT_TO_POINTER(i + 1));
    if (type == SM_DOC) m->doc = i;
    OD_XML_FOREACH(c, p) {
      char **slot = od_xml_is(c, "prSet") ? &q->prset : od_xml_is(c, "spPr") ? &q->sppr : od_xml_is(c, "t") ? &q->t : od_xml_is(c, "extLst") ? &q->ext : NULL;
      if (slot && !*slot) *slot = node_xml(c, decl);
      if (type == SM_PRES && slot == &q->prset && !q->assoc) {
        char *a = simple_attr(c, "presAssocID"), *n = simple_attr(c, "presName");
        q->assoc = rs(a ? a : "");
        q->name = rs(n ? n : "");
        g_free(a); g_free(n);
      }
    }
  }
  if (m->doc < 0) { m->doc = add_point(m, SM_DOC); m->p[m->doc].id = new_id(); }
  GArray *cx = g_array_new(FALSE, FALSE, sizeof(Cx));
  OD_XML_FOREACH(c, od_xml_child(root, "cxnLst")) {
    char *ty = simple_attr(c, "type");
    if (od_xml_is(c, "cxn") && (!ty || !strcmp(ty, "parOf"))) {
      char *a = simple_attr(c, "srcId"), *b = simple_attr(c, "destId"), *o = simple_attr(c, "srcOrd");
      Cx x = {.src = a ? GPOINTER_TO_INT(g_hash_table_lookup(ids, a)) - 1 : -1, .dst = b ? GPOINTER_TO_INT(g_hash_table_lookup(ids, b)) - 1 : -1,
              .ord = o ? (int)CLAMP(g_ascii_strtoll(o, NULL, 10), 0, G_MAXINT) : 0, .seq = cx->len};
      g_free(a); g_free(b); g_free(o);
      if (x.src >= 0 && x.dst >= 0) {
        x.id = simple_attr(c, "modelId");
        x.par = simple_attr(c, "parTransId");
        x.sib = simple_attr(c, "sibTransId");
        g_array_append_val(cx, x);
      }
    }
    g_free(ty);
  }
  g_array_sort(cx, cx_cmp);
  for (guint i = 0; i < cx->len; i++) {
    Cx *x = &g_array_index(cx, Cx, i);
    SmPoint *s = &m->p[x->src], *t = &m->p[x->dst];
    gboolean node = (t->type == SM_NODE || t->type == SM_ASST) && (s->type == SM_NODE || s->type == SM_ASST || s->type == SM_DOC);
    if (node && t->parent < 0 && x->src != x->dst) {
      add_child(m, x->src, -1, x->dst);
      t->cxn = x->id && !strpbrk(x->id, "\"<>&'") ? rs(x->id) : new_id();
      int a = x->par ? GPOINTER_TO_INT(g_hash_table_lookup(ids, x->par)) - 1 : -1, b = x->sib ? GPOINTER_TO_INT(g_hash_table_lookup(ids, x->sib)) - 1 : -1;
      if (a >= 0 && m->p[a].type == SM_PAR && m->p[a].owner < 0) { t->par = a; m->p[a].owner = x->dst; }
      if (b >= 0 && m->p[b].type == SM_SIB && m->p[b].owner < 0) { t->sib = b; m->p[b].owner = x->dst; }
    } else if (node && x->src != x->dst) {
      char *q = g_strdup_printf("<dgm:cxn modelId=\"%s\" srcId=\"%s\" destId=\"%s\" srcOrd=\"%d\" destOrd=\"0\"/>", x->id ? x->id : "", s->id, t->id, x->ord);
      if (!strpbrk(q, "&") && x->id) g_ptr_array_add(m->more, rs(q));
      g_free(q);
    }
    g_free(x->id); g_free(x->par); g_free(x->sib);
  }
  g_array_free(cx, TRUE);
  g_hash_table_unref(ids);
  gboolean *seen = g_new0(gboolean, m->n);
  GArray *todo = g_array_new(FALSE, FALSE, sizeof(int));
  g_array_append_val(todo, m->doc);
  seen[m->doc] = TRUE;
  for (guint i = 0; i < todo->len; i++) {
    int k = g_array_index(todo, int, i);
    SmPoint *p = &m->p[k];
    if (p->depth >= MAX_DEPTH) p->n_ch = 0;
    for (int c = 0; c < p->n_ch; c++) {
      int q = p->ch[c];
      m->p[q].depth = p->depth + 1;
      seen[q] = TRUE;
      g_array_append_val(todo, q);
    }
  }
  int *map = g_new(int, m->n), n = 0;
  for (int i = 0; i < m->n; i++) {
    SmPoint *p = &m->p[i];
    gboolean keep = p->type == SM_PRES || (p->type == SM_PAR || p->type == SM_SIB ? p->owner >= 0 && seen[p->owner] : seen[i]);
    map[i] = keep ? n++ : -1;
    if (!keep) point_free(p);
    else if (map[i] != i) m->p[map[i]] = *p;
  }
  m->n = n;
  for (int i = 0; i < n; i++) {
    SmPoint *p = &m->p[i];
    if (p->parent >= 0) p->parent = map[p->parent];
    if (p->par >= 0) p->par = map[p->par];
    if (p->sib >= 0) p->sib = map[p->sib];
    if (p->owner >= 0) p->owner = map[p->owner];
    for (int c = 0; c < p->n_ch; c++) p->ch[c] = map[p->ch[c]];
  }
  m->doc = map[m->doc];
  g_free(map);
  g_free(seen);
  g_array_free(todo, TRUE);
  OD_XML_FOREACH(c, root) {
    if (od_xml_is(c, "bg")) rs_take(&m->bg, node_xml(c, decl));
    else if (od_xml_is(c, "whole")) rs_take(&m->whole, node_xml(c, decl));
    else if (od_xml_is(c, "extLst")) {
      for (xmlNodePtr e = c->children, next; e; e = next) {
        next = e->next;
        if (e->type == XML_ELEMENT_NODE && od_xml_find(e, "dataModelExt")) { xmlUnlinkNode(e); xmlFreeNode(e); }
      }
      GString *x = g_string_new(NULL);
      OD_XML_FOREACH(e, c) { char *s = node_xml(e, decl); g_string_append(x, s); rs_free(s); }
      if (x->len) rs_take(&m->exts, rs(x->str));
      g_string_free(x, TRUE);
    }
  }
  g_strfreev(decl);
  xmlFreeDoc(d);
  return m;
}

char *sm_text(const SmModel *m, int i) {
  xmlDocPtr d;
  xmlNodePtr t = frag(m->p[i].t, m->ns, &d);
  GString *s = g_string_new(NULL);
  gboolean first = TRUE;
  OD_XML_FOREACH(p, t) {
    if (!od_xml_is(p, "p")) continue;
    char *x = sl_xml_para_text(p);
    if (!first) g_string_append_c(s, '\v');
    first = FALSE;
    g_string_append(s, x ? x : "");
    g_free(x);
  }
  if (d) xmlFreeDoc(d);
  return g_string_free(s, FALSE);
}

static void put_esc(GString *o, const char *s, gssize n) {
  char *e = g_markup_escape_text(s, n);
  g_string_append(o, e);
  g_free(e);
}

static void put_run(GString *o, const char *rpr, const char *s, gssize n) {
  while (n > 0) {
    const char *v = memchr(s, '\v', n);
    gssize k = v ? v - s : n;
    if (k) {
      g_string_append_printf(o, "<a:r>%s<a:t>", rpr ? rpr : "<a:rPr/>");
      put_esc(o, s, k);
      g_string_append(o, "</a:t></a:r>");
    }
    if (v) g_string_append_printf(o, "<a:br>%s</a:br>", rpr ? rpr : "");
    s += k + (v != NULL);
    n -= k + (v != NULL);
  }
}

void sm_set_t(SmModel *m, int i, const char *xml) { rs_take(&m->p[i].t, rs(xml)); }

static void drop_prompt(SmModel *m, int i) {
  if (m->p[i].prset && strstr(m->p[i].prset, "phldr")) { sm_set_prop(m, i, "phldrT", NULL); sm_set_prop(m, i, "phldr", NULL); }
}

void sm_set_text(SmModel *m, int i, const char *text) {
  char *was = sm_text(m, i), *now = g_utf8_make_valid(text ? text : "", -1), *w = now;
  for (char *c = now; *c; c++) if ((guchar)*c >= 0x20 || *c == '\v' || *c == '\t') *w++ = *c; else if (*c == '\n') *w++ = '\v';
  *w = 0;
  if (!strcmp(was, now) && m->p[i].t) { g_free(was); g_free(now); return; }
  int la = strlen(was), lb = strlen(now), a = 0, z = 0;
  while (a < la && a < lb && was[a] == now[a]) a++;
  while (a > 0 && (((guchar)was[a] & 0xC0) == 0x80 || ((guchar)now[a] & 0xC0) == 0x80)) a--;
  while (z < la - a && z < lb - a && was[la - 1 - z] == now[lb - 1 - z]) z++;
  while (z > 0 && ((guchar)was[la - z] & 0xC0) == 0x80) z--;
  xmlDocPtr d;
  xmlNodePtr t = frag(m->p[i].t, m->ns, &d);
  GString *o = g_string_new("<dgm:t>");
  char *bp = frag_xml(m, od_xml_child(t, "bodyPr")), *ls = frag_xml(m, od_xml_child(t, "lstStyle")), *ppr = NULL, *end = NULL, *last = NULL;
  g_string_append(o, bp ? bp : "<a:bodyPr/>");
  g_string_append(o, ls ? ls : "<a:lstStyle/>");
  g_string_append(o, "<a:p>");
  int at = 0;
  gboolean mid = FALSE, first_p = TRUE;
#define MID() G_STMT_START { if (!mid) { mid = TRUE; put_run(o, last, now + a, lb - a - z); } } G_STMT_END
  OD_XML_FOREACH(p, t) {
    if (!od_xml_is(p, "p")) continue;
    if (!ppr && first_p && (ppr = frag_xml(m, od_xml_child(p, "pPr")))) g_string_append(o, ppr);
    if (!first_p) {
      if (at >= a) MID();
      if (at < a || at >= la - z) put_run(o, last, "\v", 1);
      at++;
    }
    first_p = FALSE;
    OD_XML_FOREACH(r, p) {
      gboolean br = od_xml_is(r, "br");
      if (!br && !od_xml_is(r, "r") && !od_xml_is(r, "fld")) {
        if (od_xml_is(r, "endParaRPr")) rs_take(&end, frag_xml(m, r));
        continue;
      }
      char *s = br ? g_strdup("\v") : od_xml_text(od_xml_child(r, "t")), *rp = frag_xml(m, od_xml_child(r, "rPr"));
      int n = s ? strlen(s) : 0, b = at + n;
      if (!last || at < a) rs_take(&last, rs_ref(rp));
      if (at < a) put_run(o, rp, s, MIN(b, a) - at);
      if (b >= a) MID();
      int from = MAX(at, la - z);
      if (from < b) put_run(o, rp, s + (from - at), b - from);
      at = b;
      g_free(s);
      rs_free(rp);
    }
  }
  if (!last && end) {
    char *x = g_strdup(end), *e = strstr(x, "endParaRPr");
    if (e) {
      char **q = g_strsplit(x, "endParaRPr", -1), *j = g_strjoinv("rPr", q);
      last = rs(j);
      g_strfreev(q);
      g_free(j);
    }
    g_free(x);
  }
  MID();
#undef MID
  if (end) g_string_append(o, end);
  g_string_append(o, "</a:p></dgm:t>");
  sm_set_t(m, i, o->str);
  drop_prompt(m, i);
  g_string_free(o, TRUE);
  rs_free(bp); rs_free(ls); rs_free(ppr); rs_free(end); rs_free(last);
  if (d) xmlFreeDoc(d);
  g_free(was);
  g_free(now);
}

static void format_rpr(xmlNodePtr rp, const char *attr, const char *value) {
  static const char *const fills[] = {"noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill"};
  if (strcmp(attr, "color")) { if (value) xmlSetProp(rp, BAD_CAST attr, BAD_CAST value); else xmlUnsetProp(rp, BAD_CAST attr); return; }
  xmlNodePtr ln = NULL;
  for (xmlNodePtr c = rp->children, next; c; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    if (od_xml_is(c, "ln")) ln = c;
    for (guint k = 0; k < G_N_ELEMENTS(fills); k++) if (od_xml_is(c, fills[k])) { xmlUnlinkNode(c); xmlFreeNode(c); break; }
  }
  if (!value) return;
  xmlNodePtr f = xmlNewDocNode(rp->doc, rp->ns, BAD_CAST "solidFill", NULL), q = xmlNewChild(f, rp->ns, BAD_CAST "srgbClr", NULL);
  xmlSetProp(q, BAD_CAST "val", BAD_CAST value);
  if (ln) xmlAddNextSibling(ln, f);
  else if (rp->children) xmlAddPrevSibling(rp->children, f);
  else xmlAddChild(rp, f);
}

static void format_run(xmlNodePtr r, const char *attr, const char *value) {
  xmlNodePtr rp = od_xml_child(r, "rPr");
  if (!rp) {
    rp = xmlNewDocNode(r->doc, r->ns, BAD_CAST "rPr", NULL);
    if (r->children) xmlAddPrevSibling(r->children, rp); else xmlAddChild(r, rp);
  }
  format_rpr(rp, attr, value);
}

static void run_text(xmlNodePtr r, const char *s, gssize n) {
  xmlNodePtr t = od_xml_child(r, "t");
  char *x = g_strndup(s, n);
  if (t) { xmlNodeSetContent(t, NULL); xmlNodeAddContent(t, BAD_CAST x); }
  g_free(x);
}

void sm_format(SmModel *m, int i, int from, int to, const char *attr, const char *value) {
  xmlDocPtr d;
  xmlNodePtr t = frag(m->p[i].t ? m->p[i].t : "<dgm:t><a:bodyPr/><a:lstStyle/><a:p/></dgm:t>", m->ns, &d);
  gboolean all = to < 0, first = TRUE;
  if (all) to = G_MAXINT;
  int at = 0;
  OD_XML_FOREACH(p, t) {
    if (!od_xml_is(p, "p")) continue;
    if (!first) at++;
    first = FALSE;
    for (xmlNodePtr r = p->children, next; r; r = next) {
      next = r->next;
      if (r->type != XML_ELEMENT_NODE) continue;
      if (od_xml_is(r, "endParaRPr")) { if (all) format_rpr(r, attr, value); continue; }
      gboolean br = od_xml_is(r, "br");
      if (!br && !od_xml_is(r, "r") && !od_xml_is(r, "fld")) continue;
      char *s = br ? g_strdup("\v") : od_xml_text(od_xml_child(r, "t"));
      int n = s ? strlen(s) : 0, a = MAX(from - at, 0), b = MIN(to - at, n);
      at += n;
      if (a >= b && !(all && !n)) { g_free(s); continue; }
      if (!br && od_xml_is(r, "r")) {
        if (a > 0) { xmlNodePtr h = xmlDocCopyNode(r, d, 1); xmlAddPrevSibling(r, h); run_text(h, s, a); }
        if (b < n) { xmlNodePtr h = xmlDocCopyNode(r, d, 1); xmlAddNextSibling(r, h); run_text(h, s + b, n - b); }
        if (a > 0 || b < n) run_text(r, s + a, b - a);
      }
      format_run(r, attr, value);
      g_free(s);
    }
    if (all && !od_xml_child(p, "endParaRPr") && !od_xml_child(p, "r") && t->children) {
      xmlNodePtr e = xmlNewChild(p, od_xml_child(t, "bodyPr") ? od_xml_child(t, "bodyPr")->ns : p->ns, BAD_CAST "endParaRPr", NULL);
      format_rpr(e, attr, value);
    }
  }
  if (t) rs_take(&m->p[i].t, frag_xml(m, t));
  if (d) xmlFreeDoc(d);
}

void sm_clear_look(SmModel *m, int i) { rs_take(&m->p[i].sppr, rs("<dgm:spPr/>")); }

void sm_set_align(SmModel *m, int i, const char *algn) {
  xmlDocPtr d;
  xmlNodePtr t = frag(m->p[i].t, m->ns, &d);
  OD_XML_FOREACH(p, t) {
    if (!od_xml_is(p, "p")) continue;
    xmlNodePtr pr = od_xml_child(p, "pPr");
    if (!pr) {
      pr = xmlNewDocNode(d, p->ns, BAD_CAST "pPr", NULL);
      if (p->children) xmlAddPrevSibling(p->children, pr); else xmlAddChild(p, pr);
    }
    if (algn) xmlSetProp(pr, BAD_CAST "algn", BAD_CAST algn); else xmlUnsetProp(pr, BAD_CAST "algn");
  }
  if (t) rs_take(&m->p[i].t, frag_xml(m, t));
  if (d) xmlFreeDoc(d);
}

char *sm_attr(const SmModel *m, int i, const char *name) {
  if (!m->p[i].prset || !strstr(m->p[i].prset, name)) return NULL;
  xmlDocPtr d;
  char *v = od_xml_attr(frag(m->p[i].prset, m->ns, &d), name);
  if (d) xmlFreeDoc(d);
  return v;
}

void sm_set_prop(SmModel *m, int i, const char *attr, const char *value) {
  xmlDocPtr d;
  xmlNodePtr n = frag(m->p[i].prset ? m->p[i].prset : "<dgm:prSet/>", m->ns, &d);
  if (n) {
    if (value) xmlSetProp(n, BAD_CAST attr, BAD_CAST value);
    else xmlUnsetProp(n, BAD_CAST attr);
    rs_take(&m->p[i].prset, frag_xml(m, n));
  }
  if (d) xmlFreeDoc(d);
}

int sm_pres(SmModel *m, const char *assoc, const char *name) {
  if (!m->pres) {
    m->pres = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (int i = m->n - 1; i >= 0; i--)
      if (m->p[i].type == SM_PRES && m->p[i].assoc) g_hash_table_replace(m->pres, g_strconcat(m->p[i].assoc, "|", m->p[i].name, NULL), GINT_TO_POINTER(i + 1));
  }
  char *k = g_strconcat(assoc, "|", name, NULL);
  int i = GPOINTER_TO_INT(g_hash_table_lookup(m->pres, k)) - 1;
  g_free(k);
  return i;
}

static int pres_make(SmModel *m, const char *assoc, const char *name) {
  int i = sm_pres(m, assoc, name);
  if (i >= 0) return i;
  i = add_point(m, SM_PRES);
  m->p[i].id = new_id();
  m->p[i].assoc = rs(assoc);
  m->p[i].name = rs(name);
  char *a = g_markup_escape_text(assoc, -1), *n = g_markup_escape_text(name, -1), *x = g_strdup_printf("<dgm:prSet presAssocID=\"%s\" presName=\"%s\"/>", a, n);
  m->p[i].prset = rs(x);
  m->p[i].sppr = rs("<dgm:spPr/>");
  g_free(a); g_free(n); g_free(x);
  g_clear_pointer(&m->pres, g_hash_table_unref);
  return i;
}

void sm_set_pres_attr(SmModel *m, const char *assoc, const char *name, const char *attr, const char *value) {
  if (!value && sm_pres(m, assoc, name) < 0) return;
  sm_set_prop(m, pres_make(m, assoc, name), attr, value);
}

void sm_set_pres_fill(SmModel *m, const char *assoc, const char *name, const char *fill) {
  static const char *const names[] = {"noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill"}, *const after[] = {"xfrm", "custGeom", "prstGeom"};
  int i = pres_make(m, assoc, name);
  xmlDocPtr d, fd;
  xmlNodePtr n = frag(m->p[i].sppr ? m->p[i].sppr : "<dgm:spPr/>", m->ns, &d), f = frag(fill, m->ns, &fd), at = NULL;
  for (xmlNodePtr c = n ? n->children : NULL, next; c; c = next) {
    next = c->next;
    for (guint k = 0; k < G_N_ELEMENTS(names); k++) if (c->type == XML_ELEMENT_NODE && od_xml_is(c, names[k])) { xmlUnlinkNode(c); xmlFreeNode(c); break; }
  }
  OD_XML_FOREACH(c, n) for (guint k = 0; k < G_N_ELEMENTS(after); k++) if (od_xml_is(c, after[k])) at = c;
  if (n && f) {
    xmlNodePtr q = xmlDocCopyNode(f, d, 1);
    if (at) xmlAddNextSibling(at, q);
    else if (n->children) xmlAddPrevSibling(n->children, q);
    else xmlAddChild(n, q);
    xmlReconciliateNs(d, q);
  }
  if (n) rs_take(&m->p[i].sppr, frag_xml(m, n));
  if (d) xmlFreeDoc(d);
  if (fd) xmlFreeDoc(fd);
}

void sm_line_clear(gpointer p) { g_clear_pointer(&((SmLine *)p)->text, g_free); }

static void walk_lines(const SmModel *m, int i, int level, GArray *out, gboolean text) {
  for (int k = 0; k < m->p[i].n_ch; k++) {
    int c = m->p[i].ch[k];
    SmLine l = {c, level, text ? sm_text(m, c) : NULL, m->p[c].type == SM_ASST};
    g_array_append_val(out, l);
    walk_lines(m, c, level + 1, out, text);
  }
}

static GArray *lines_of(const SmModel *m, gboolean text) {
  GArray *a = g_array_new(FALSE, TRUE, sizeof(SmLine));
  g_array_set_clear_func(a, sm_line_clear);
  walk_lines(m, m->doc, 0, a, text);
  return a;
}

GArray *sm_outline(const SmModel *m) { return lines_of(m, TRUE); }

static int new_trans(SmModel *m, SmType type, int owner) {
  int i = add_point(m, type);
  m->p[i].id = new_id();
  m->p[i].owner = owner;
  m->p[i].prset = rs("<dgm:prSet/>");
  m->p[i].sppr = rs("<dgm:spPr/>");
  m->p[i].t = rs("<dgm:t><a:bodyPr/><a:lstStyle/><a:p><a:endParaRPr lang=\"en-US\"/></a:p></dgm:t>");
  return i;
}

static int new_node(SmModel *m, const char *text) {
  int i = add_point(m, SM_NODE);
  SmPoint *p = &m->p[i];
  p->id = new_id();
  p->cxn = new_id();
  p->prset = rs("<dgm:prSet/>");
  p->sppr = rs("<dgm:spPr/>");
  p->t = rs("<dgm:t><a:bodyPr/><a:lstStyle/><a:p><a:endParaRPr lang=\"en-US\"/></a:p></dgm:t>");
  int a = new_trans(m, SM_PAR, i), b = new_trans(m, SM_SIB, i);
  m->p[i].par = a;
  m->p[i].sib = b;
  if (text && *text) sm_set_text(m, i, text);
  else sm_set_prop(m, i, "phldr", "1");
  return i;
}

void sm_fix(SmModel *m) {
  for (int i = 0, n = m->n; i < n; i++) {
    if (m->p[i].type != SM_NODE && m->p[i].type != SM_ASST) continue;
    if (!m->p[i].cxn) m->p[i].cxn = new_id();
    if (m->p[i].par < 0) { int a = new_trans(m, SM_PAR, i); m->p[i].par = a; }
    if (m->p[i].sib < 0) { int a = new_trans(m, SM_SIB, i); m->p[i].sib = a; }
  }
}

static void sweep(SmModel *m) {
  gboolean *keep = g_new0(gboolean, m->n);
  GArray *l = lines_of(m, FALSE);
  keep[m->doc] = TRUE;
  for (guint i = 0; i < l->len; i++) {
    SmPoint *p = &m->p[g_array_index(l, SmLine, i).node];
    keep[g_array_index(l, SmLine, i).node] = TRUE;
    if (p->par >= 0) keep[p->par] = TRUE;
    if (p->sib >= 0) keep[p->sib] = TRUE;
  }
  GHashTable *ids = g_hash_table_new(g_str_hash, g_str_equal);
  for (int i = 0; i < m->n; i++) if (keep[i]) g_hash_table_add(ids, m->p[i].id);
  for (int i = 0; i < m->n; i++) if (m->p[i].type == SM_PRES) keep[i] = m->p[i].assoc && g_hash_table_contains(ids, m->p[i].assoc);
  for (guint i = m->more->len; i-- > 0;) {
    xmlDocPtr d;
    xmlNodePtr c = frag(m->more->pdata[i], m->ns, &d);
    char *a = od_xml_attr(c, "srcId"), *b = od_xml_attr(c, "destId");
    if (!a || !b || !g_hash_table_contains(ids, a) || !g_hash_table_contains(ids, b)) g_ptr_array_remove_index(m->more, i);
    g_free(a); g_free(b);
    if (d) xmlFreeDoc(d);
  }
  g_hash_table_unref(ids);
  int *map = g_new(int, m->n), n = 0;
  for (int i = 0; i < m->n; i++) {
    map[i] = keep[i] ? n++ : -1;
    if (!keep[i]) point_free(&m->p[i]);
    else if (map[i] != i) m->p[map[i]] = m->p[i];
  }
  m->n = n;
  for (int i = 0; i < n; i++) {
    SmPoint *p = &m->p[i];
    p->parent = p->parent >= 0 ? map[p->parent] : -1;
    p->par = p->par >= 0 ? map[p->par] : -1;
    p->sib = p->sib >= 0 ? map[p->sib] : -1;
    p->owner = p->owner >= 0 ? map[p->owner] : -1;
    for (int c = 0; c < p->n_ch; c++) p->ch[c] = map[p->ch[c]];
  }
  m->doc = map[m->doc];
  set_depth(m, m->doc, 0);
  g_free(map);
  g_free(keep);
  g_array_unref(l);
  g_clear_pointer(&m->pres, g_hash_table_unref);
}

static void relink(SmModel *m, const GArray *lines) {
  int n_old = m->n;
  for (int i = 0; i < n_old; i++) if (m->p[i].type <= SM_ASST) { m->p[i].n_ch = 0; m->p[i].parent = -1; }
  int stack[MAX_DEPTH + 1] = {m->doc}, top = 0;
  gboolean *used = g_new0(gboolean, n_old);
  for (guint i = 0; i < lines->len; i++) {
    SmLine *l = &g_array_index(lines, SmLine, i);
    int level = CLAMP(l->level, 0, MIN(top, MAX_DEPTH - 2)), n = l->node;
    if (n < 0 || n >= n_old || used[n] || m->p[n].type > SM_ASST || m->p[n].type == SM_DOC) n = new_node(m, l->text);
    else { used[n] = TRUE; if (l->text) sm_set_text(m, n, l->text); }
    l->node = n;
    m->p[n].type = l->asst ? SM_ASST : SM_NODE;
    if (!m->p[n].cxn) m->p[n].cxn = new_id();
    if (m->p[n].par < 0) { int a = new_trans(m, SM_PAR, n); m->p[n].par = a; }
    if (m->p[n].sib < 0) { int a = new_trans(m, SM_SIB, n); m->p[n].sib = a; }
    add_child(m, stack[level], -1, n);
    top = level + 1;
    stack[top] = n;
  }
  g_free(used);
}

void sm_set_outline(SmModel *m, const GArray *lines) {
  relink(m, lines);
  sweep(m);
}

static int line_at(const GArray *l, int node) {
  for (guint i = 0; i < l->len; i++) if (g_array_index(l, SmLine, i).node == node) return i;
  return -1;
}

static int branch_end(const GArray *l, int at) {
  int lv = g_array_index(l, SmLine, at).level, e = at + 1;
  while (e < (int)l->len && g_array_index(l, SmLine, e).level > lv) e++;
  return e;
}

int sm_add(SmModel *m, int at, SmWhere where, const char *text) {
  GArray *l = lines_of(m, FALSE);
  int k = at == m->doc ? -1 : line_at(l, at), pos;
  SmLine n = {-1, 0, g_strdup(text ? text : ""), FALSE};
  if (k < 0) pos = l->len;
  else {
    SmLine *c = &g_array_index(l, SmLine, k);
    n.level = c->level;
    n.asst = (where == SM_AFTER || where == SM_BEFORE) && c->asst;
    pos = branch_end(l, k);
    if (where == SM_BEFORE) pos = k;
    else if (where == SM_BELOW) n.level++;
    else if (where == SM_ASSISTANT) { n.level++; n.asst = TRUE; pos = k + 1; }
    else if (where == SM_ABOVE) {
      n.asst = c->asst;
      for (int i = k; i < pos; i++) g_array_index(l, SmLine, i).level++;
      g_array_index(l, SmLine, k).asst = FALSE;
      pos = k;
    }
  }
  g_array_insert_val(l, pos, n);
  relink(m, l);
  char *id = rs_ref(m->p[g_array_index(l, SmLine, pos).node].id);
  sweep(m);
  int r = sm_find(m, id);
  rs_free(id);
  g_array_unref(l);
  return r;
}

gboolean sm_delete(SmModel *m, int i, gboolean branch) {
  GArray *l = lines_of(m, FALSE);
  int k = line_at(l, i);
  if (k >= 0) {
    int e = branch_end(l, k), lv = g_array_index(l, SmLine, k).level;
    if (branch) g_array_remove_range(l, k, e - k);
    else {
      gboolean first = TRUE, asst = g_array_index(l, SmLine, k).asst;
      for (int q = k + 1; q < e; q++) {
        SmLine *c = &g_array_index(l, SmLine, q);
        if (first) { c->level = lv; c->asst = asst; first = FALSE; }
        else if (q > k + 1 && c->level == lv + 1) break;
        else c->level--;
      }
      g_array_remove_index(l, k);
    }
    relink(m, l);
    sweep(m);
  }
  g_array_unref(l);
  return k >= 0;
}

gboolean sm_indent(SmModel *m, int i, int by) {
  GArray *l = lines_of(m, FALSE);
  int k = line_at(l, i);
  SmLine *c = k >= 0 ? &g_array_index(l, SmLine, k) : NULL;
  gboolean ok = c && (by > 0 ? k > 0 && g_array_index(l, SmLine, k - 1).level >= c->level : c->level > 0);
  if (ok) {
    int e = branch_end(l, k);
    c->asst = FALSE;
    for (int q = k; q < e; q++) g_array_index(l, SmLine, q).level += by > 0 ? 1 : -1;
    relink(m, l);
    sweep(m);
  }
  g_array_unref(l);
  return ok;
}

gboolean sm_move(SmModel *m, int i, int by) {
  int p = m->p[i].parent, k = -1;
  if (p < 0) return FALSE;
  for (int c = 0; c < m->p[p].n_ch; c++) if (m->p[p].ch[c] == i) k = c;
  int to = k + (by > 0 ? 1 : -1);
  if (k < 0 || to < 0 || to >= m->p[p].n_ch) return FALSE;
  m->p[p].ch[k] = m->p[p].ch[to];
  m->p[p].ch[to] = i;
  return TRUE;
}

void sm_clear_pres(SmModel *m, gboolean keep_fill) {
  int n = 0, *map = g_new(int, m->n);
  for (int i = 0; i < m->n; i++) {
    SmPoint *p = &m->p[i];
    gboolean keep = p->type != SM_PRES;
    if (!keep && keep_fill && p->assoc && p->sppr && strstr(p->sppr, "Fill")) {
      int a = sm_find(m, p->assoc);
      if (a >= 0 && (!m->p[a].sppr || !strstr(m->p[a].sppr, "Fill"))) rs_take(&m->p[a].sppr, rs_ref(p->sppr));
    }
    map[i] = keep ? n++ : -1;
    if (!keep) { point_free(p); p->id = NULL; }
  }
  for (int i = 0; i < m->n; i++) if (map[i] >= 0 && map[i] != i) m->p[map[i]] = m->p[i];
  m->n = n;
  for (int i = 0; i < n; i++) {
    SmPoint *p = &m->p[i];
    if (p->parent >= 0) p->parent = map[p->parent];
    if (p->par >= 0) p->par = map[p->par];
    if (p->sib >= 0) p->sib = map[p->sib];
    if (p->owner >= 0) p->owner = map[p->owner];
    for (int c = 0; c < p->n_ch; c++) p->ch[c] = map[p->ch[c]];
  }
  m->doc = map[m->doc];
  g_free(map);
  g_clear_pointer(&m->pres, g_hash_table_unref);
}
