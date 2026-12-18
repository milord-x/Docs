#include "smart-def.h"
#include "../util.h"
#include <math.h>
#include <string.h>

static const char *keep(SmDef *d, xmlNodePtr n, const char *attr) {
  char *s = od_xml_attr(n, attr);
  const char *r = s && *s ? g_string_chunk_insert_const(d->str, s) : NULL;
  g_free(s);
  return r;
}

static int pick(const char *s, const char *const *list, int def) {
  for (int i = 0; s && list[i]; i++) if (!strcmp(s, list[i])) return i;
  return def;
}

static int pick_attr(xmlNodePtr n, const char *attr, const char *const *list, int def) {
  char *s = od_xml_attr(n, attr);
  int r = pick(s, list, def);
  g_free(s);
  return r;
}

static double num(xmlNodePtr n, const char *attr, double def) {
  char *s = od_xml_attr(n, attr);
  double v = s && *s ? !strcmp(s, "NaN") ? NAN : !strcmp(s, "INF") ? INFINITY : g_ascii_strtod(s, NULL) : def;
  g_free(s);
  return v;
}

static gboolean flag(xmlNodePtr n, const char *attr) {
  char *s = od_xml_attr(n, attr);
  gboolean r = s && (!strcmp(s, "1") || !strcmp(s, "true"));
  g_free(s);
  return r;
}

static CType ctype(const char *s) {
  static const char *const names[] = {"none", "w", "h", "l", "t", "r", "b", "ctrX", "ctrY", "wOff", "hOff", "lOff", "tOff", "rOff", "bOff", "ctrXOff", "ctrYOff",
    "sp", "sibSp", "secSibSp", "primFontSz", "secFontSz", "lMarg", "tMarg", "rMarg", "bMarg", "begPad", "endPad", "connDist", "bendDist", "diam", "stemThick",
    "wArH", "hArH", "alignOff", "pyraAcctRatio", NULL};
  if (s && g_str_has_prefix(s, "user") && s[4] >= 'A' && s[4] <= 'Z' && !s[5]) return C_USER + (s[4] - 'A');
  return pick(s, names, C_NONE);
}

static const char *const pt_names[] = {"all", "doc", "node", "norm", "nonNorm", "asst", "nonAsst", "parTrans", "pres", "sibTrans", NULL};
static const char *const who_names[] = {"self", "ch", "des", NULL};

static void steps(xmlNodePtr n, DNode *d) {
  static const char *const axes[] = {"none", "self", "ch", "des", "desOrSelf", "par", "ancst", "ancstOrSelf", "followSib", "precedSib", "follow", "preced", "root", NULL};
  static const char *const attrs[] = {"axis", "ptType", "st", "cnt", "step", "hideLastTrans"};
  char **v[6];
  for (int i = 0; i < 6; i++) {
    char *s = od_xml_attr(n, attrs[i]);
    v[i] = g_strsplit(s ? g_strstrip(s) : "", " ", D_STEPS + 1);
    g_free(s);
  }
  int len[6];
  for (int i = 0; i < 6; i++) len[i] = g_strv_length(v[i]);
  d->n_steps = MIN(len[0], D_STEPS);
  for (int i = 0; i < d->n_steps; i++) {
#define V(k, def) (i < len[k] && *v[k][i] ? v[k][i] : def)
    const char *h = V(5, "1");
    d->steps[i] = (Step){pick(V(0, "none"), axes, AX_NONE), pick(V(1, "all"), pt_names, PT_ALL), atoi(V(2, "1")), atoi(V(3, "0")), atoi(V(4, "1")),
                         !strcmp(h, "1") || !strcmp(h, "true")};
#undef V
  }
  for (int i = 0; i < 6; i++) g_strfreev(v[i]);
}

static void free_node(DNode *d) {
  if (d->kind == D_ALG && d->alg.par) g_hash_table_unref(d->alg.par);
  for (int i = 0; i < d->n_ch; i++) free_node(d->ch[i]);
  g_free(d->ch);
  g_free(d);
}

static void read_children(SmDef *d, DNode *to, xmlNodePtr n, int depth);

static DNode *add(DNode *to, DKind kind) {
  DNode *c = g_new0(DNode, 1);
  c->kind = kind;
  to->ch = g_renew(DNode *, to->ch, to->n_ch + 1);
  return to->ch[to->n_ch++] = c;
}

static void read_one(SmDef *d, DNode *to, xmlNodePtr n, int depth) {
  const char *t = (const char *)n->name;
  DNode *c;
  if (!strcmp(t, "layoutNode")) {
    static const char *const order[] = {"b", "t", NULL};
    c = add(to, D_LAYOUT);
    c->name = keep(d, n, "name");
    c->style = keep(d, n, "styleLbl");
    c->move_with = keep(d, n, "moveWith");
    c->ch_top = pick_attr(n, "chOrder", order, 0);
    read_children(d, c, n, depth);
  } else if (!strcmp(t, "forEach")) {
    c = add(to, D_FOREACH);
    c->name = keep(d, n, "name");
    c->ref = keep(d, n, "ref");
    steps(n, c);
    if (c->name && !g_hash_table_contains(d->named, c->name)) g_hash_table_insert(d->named, (gpointer)c->name, c);
    read_children(d, c, n, depth);
  } else if (!strcmp(t, "choose")) {
    c = add(to, D_CHOOSE);
    read_children(d, c, n, depth);
  } else if (!strcmp(t, "if")) {
    static const char *const funcs[] = {"cnt", "pos", "revPos", "posEven", "posOdd", "var", "depth", "maxDepth", NULL}, *const ops[] = {"equ", "neq", "gt", "lt", "gte", "lte", NULL};
    c = add(to, D_IF);
    steps(n, c);
    c->func = pick_attr(n, "func", funcs, 0);
    c->op = pick_attr(n, "op", ops, 0);
    c->arg = keep(d, n, "arg");
    c->val = keep(d, n, "val");
    read_children(d, c, n, depth);
  } else if (!strcmp(t, "else")) {
    c = add(to, D_ELSE);
    read_children(d, c, n, depth);
  } else if (!strcmp(t, "alg")) {
    static const char *const algs[] = {"composite", "conn", "cycle", "hierChild", "hierRoot", "lin", "pyra", "snake", "sp", "tx", NULL};
    c = add(to, D_ALG);
    c->alg.type = pick_attr(n, "type", algs, ALG_SP);
    c->alg.par = g_hash_table_new(g_str_hash, g_str_equal);
    OD_XML_FOREACH(p, n) {
      const char *k = keep(d, p, "type"), *v = keep(d, p, "val");
      if (k && v) g_hash_table_replace(c->alg.par, (gpointer)k, (gpointer)v);
    }
  } else if (!strcmp(t, "shape")) {
    c = add(to, D_SHAPE);
    c->shape.type = keep(d, n, "type");
    if (c->shape.type && !strcmp(c->shape.type, "none")) c->shape.type = NULL;
    c->shape.rot = num(n, "rot", 0);
    if (!isfinite(c->shape.rot)) c->shape.rot = 0;
    c->shape.z = (int)CLAMP(num(n, "zOrderOff", 0), -1e6, 1e6);
    c->shape.hide = flag(n, "hideGeom");
    char *b = od_xml_attr(n, "blip");
    c->shape.blip = (b && *b) || flag(n, "blipPhldr");
    g_free(b);
    for (int i = 0; i < 8; i++) c->shape.adj[i] = NAN;
    OD_XML_FOREACH(a, od_xml_child(n, "adjLst")) {
      int i = (int)num(a, "idx", 0);
      if (i >= 1 && i <= 8) c->shape.adj[i - 1] = num(a, "val", NAN);
    }
  } else if (!strcmp(t, "presOf")) {
    c = add(to, D_PRESOF);
    steps(n, c);
  } else if (!strcmp(t, "varLst")) {
    c = add(to, D_VARS);
    GString *x = g_string_new(NULL);
    OD_XML_FOREACH(v, n) {
      char *val = od_xml_attr(v, "val"), *e = val ? g_markup_escape_text(val, -1) : NULL;
      g_string_append_printf(x, e ? "<dgm:%s val=\"%s\"/>" : "<dgm:%s/>", (const char *)v->name, e);
      g_free(val); g_free(e);
      if (od_xml_is(v, "hierBranch")) c->branch = keep(d, v, "val");
      else if (od_xml_is(v, "dir")) c->dir = keep(d, v, "val");
    }
    if (x->len) c->vars = g_string_chunk_insert_const(d->str, x->str);
    g_string_free(x, TRUE);
  } else if (!strcmp(t, "constrLst")) {
    static const char *const ops[] = {"none", "equ", "lte", "gte", NULL};
    OD_XML_FOREACH(q, n) {
      if (!od_xml_is(q, "constr")) continue;
      c = add(to, D_CONSTR);
      char *a = od_xml_attr(q, "type"), *b = od_xml_attr(q, "refType");
      c->c = (DConstr){.type = ctype(a), .ref = ctype(b), .who = pick_attr(q, "for", who_names, 0), .ref_who = pick_attr(q, "refFor", who_names, 0),
                       .name = keep(d, q, "forName"), .ref_name = keep(d, q, "refForName"), .pt = pick_attr(q, "ptType", pt_names, 0),
                       .ref_pt = pick_attr(q, "refPtType", pt_names, 0), .op = pick_attr(q, "op", ops, 0), .fact = num(q, "fact", 1), .val = num(q, "val", 0)};
      c->c.has_ref = c->c.ref != C_NONE;
      if (!isfinite(c->c.fact)) c->c.fact = 1;
      if (!isfinite(c->c.val)) c->c.val = 0;
      c->c.val = CLAMP(c->c.val, -1e5, 1e5);
      c->c.fact = CLAMP(c->c.fact, -1e4, 1e4);
      g_free(a); g_free(b);
    }
  } else if (!strcmp(t, "ruleLst")) {
    OD_XML_FOREACH(q, n) {
      if (!od_xml_is(q, "rule")) continue;
      c = add(to, D_RULE);
      char *a = od_xml_attr(q, "type");
      c->r = (DRule){ctype(a), pick_attr(q, "for", who_names, 0), keep(d, q, "forName"), pick_attr(q, "ptType", pt_names, 0), num(q, "val", NAN), num(q, "fact", NAN), num(q, "max", NAN)};
      g_free(a);
    }
  }
}

static void read_children(SmDef *d, DNode *to, xmlNodePtr n, int depth) {
  if (depth < 100) OD_XML_FOREACH(c, n) read_one(d, to, c, depth + 1);
}

SmDef *sm_def_parse(GBytes *bytes) {
  xmlDocPtr x = od_xml_parse(bytes);
  xmlNodePtr r = x ? xmlDocGetRootElement(x) : NULL;
  if (!r || !od_xml_is(r, "layoutDef") || !od_xml_child(r, "layoutNode")) { if (x) xmlFreeDoc(x); return NULL; }
  SmDef *d = g_new0(SmDef, 1);
  d->ref = 1;
  d->id = od_xml_attr(r, "uniqueId");
  d->str = g_string_chunk_new(4096);
  d->named = g_hash_table_new(g_str_hash, g_str_equal);
  DNode top = {0};
  read_one(d, &top, od_xml_child(r, "layoutNode"), 0);
  d->root = top.ch[0];
  g_free(top.ch);
  xmlFreeDoc(x);
  return d;
}

SmDef *sm_def_ref(SmDef *d) { if (d) d->ref++; return d; }

void sm_def_unref(SmDef *d) {
  if (!d || --d->ref > 0) return;
  if (d->root) free_node(d->root);
  g_hash_table_unref(d->named);
  g_string_chunk_free(d->str);
  g_free(d->id);
  g_free(d);
}

const char *sm_def_id(const SmDef *d) { return d && d->id ? d->id : ""; }
