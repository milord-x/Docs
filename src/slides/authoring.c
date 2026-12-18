#include "authoring.h"
#include "i18n.h"
#include "util.h"
#include <libxml/parser.h>
#include <math.h>
#include <string.h>

#define NS_DECL "xmlns:p=\"http://schemas.openxmlformats.org/presentationml/2006/main\" xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\" " \
  "xmlns:r=\"http://schemas.openxmlformats.org/officeDocument/2006/relationships\" xmlns:p14=\"http://schemas.microsoft.com/office/powerpoint/2010/main\" " \
  "xmlns:p15=\"http://schemas.microsoft.com/office/powerpoint/2012/main\" xmlns:a14=\"http://schemas.microsoft.com/office/drawing/2010/main\" " \
  "xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\""

static xmlDocPtr wrap(const char *xml) {
  char *s = g_strconcat("<x " NS_DECL ">", xml, "</x>", NULL);
  GBytes *b = g_bytes_new_take(s, strlen(s));
  xmlDocPtr d = od_xml_parse(b);
  g_bytes_unref(b);
  return d;
}

static char *dump(xmlNodePtr n) {
  xmlBufferPtr b = xmlBufferCreate();
  xmlNodeDump(b, n->doc, n, 0, 0);
  char *s = g_strdup((const char *)xmlBufferContent(b));
  xmlBufferFree(b);
  return s;
}

static int int_attr(xmlNodePtr n, const char *name, int def) {
  char *v = n ? od_xml_attr(n, name) : NULL;
  int r = v && g_ascii_isdigit(*v) ? (int)CLAMP(g_ascii_strtoll(v, NULL, 10), 0, G_MAXINT / 2) : def;
  g_free(v);
  return r;
}

static void set_num(xmlNodePtr n, const char *name, gint64 v) {
  char b[32];
  g_snprintf(b, sizeof b, "%" G_GINT64_FORMAT, v);
  xmlSetProp(n, (const xmlChar *)name, (const xmlChar *)b);
}

static gboolean attr_is(xmlNodePtr n, const char *name, const char *val) {
  char *v = n ? od_xml_attr(n, name) : NULL;
  gboolean r = v && !strcmp(v, val);
  g_free(v);
  return r;
}

static void drop(xmlNodePtr n) {
  xmlUnlinkNode(n);
  xmlFreeNode(n);
}

typedef void (*Visit)(xmlNodePtr n, gpointer data);
static void walk(xmlNodePtr n, Visit fn, gpointer data, int depth) {
  if (depth > 200) return;
  fn(n, data);
  OD_XML_FOREACH(c, n) walk(c, fn, data, depth + 1);
}

static xmlNodePtr ctn(xmlNodePtr par) { return od_xml_child(par, "cTn"); }
static xmlNodePtr kids(xmlNodePtr par) { return od_xml_child(ctn(par), "childTnLst"); }

typedef struct {
  xmlNodePtr par, outer, inner;
  SlEffectStart start;
} Fx;

typedef struct {
  xmlDocPtr doc;
  xmlNodePtr timing, root, main;
  SlTiming *old;
  GArray *fx;
  gboolean foreign;
  int next_id;
  GHashTable *begins;
} Ed;

static void count_id(xmlNodePtr n, gpointer d) {
  if (od_xml_is(n, "cTn")) *(int *)d = MAX(*(int *)d, int_attr(n, "id", 0) + 1);
}

static void find_main(xmlNodePtr n, gpointer d) {
  xmlNodePtr *m = d;
  if (!*m && od_xml_is(n, "cTn") && attr_is(n, "nodeType", "mainSeq")) *m = n;
}

static SlEffectStart start_of(xmlNodePtr par) {
  xmlNodePtr c = ctn(par);
  return attr_is(c, "nodeType", "withEffect") ? SL_START_WITH : attr_is(c, "nodeType", "afterEffect") ? SL_START_AFTER : SL_START_CLICK;
}

static const SlTn *tn_by_id(const SlTn *n, int id) {
  if (!n) return NULL;
  if (n->id == id) return n;
  for (const SlTn *c = n->first; c; c = c->next) {
    const SlTn *r = tn_by_id(c, id);
    if (r) return r;
  }
  return NULL;
}

static double lasts(const SlTn *n) {
  double e = 0;
  for (const SlTn *c = n ? n->first : NULL; c; c = c->next) if (isfinite(c->delay) && !c->after && c->type != SL_TN_MEDIA) {
    double a = isfinite(c->active) ? c->active : isfinite(c->simple) ? c->simple : 0;
    e = MAX(e, c->delay + a + c->iter_total);
  }
  return e;
}

static GHashTable *count_begins(Ed *e) {
  GHashTable *h = g_hash_table_new(NULL, NULL);
  char *s = dump(e->timing);
  SlTiming *t = sl_timing_new(s, FALSE);
  g_free(s);
  sl_timing_parse(t, NULL, NULL);
  OD_XML_FOREACH(o, e->main ? od_xml_child(e->main, "childTnLst") : NULL) {
    double at = 0;
    OD_XML_FOREACH(in, kids(o)) {
      g_hash_table_insert(h, in, GINT_TO_POINTER((int)lround(MIN(at, 1e6) * 1000)));
      at += lasts(tn_by_id(t->root, int_attr(ctn(in), "id", 0)));
    }
  }
  sl_timing_unref(t);
  return h;
}

static const char *const skeleton =
  "<p:timing><p:tnLst><p:par><p:cTn id=\"1\" dur=\"indefinite\" restart=\"never\" nodeType=\"tmRoot\"><p:childTnLst/></p:cTn></p:par></p:tnLst></p:timing>";
static const char *const main_seq =
  "<p:seq concurrent=\"1\" nextAc=\"seek\"><p:cTn id=\"%d\" dur=\"indefinite\" nodeType=\"mainSeq\"><p:childTnLst/></p:cTn>"
  "<p:prevCondLst><p:cond evt=\"onPrev\" delay=\"0\"><p:tgtEl><p:sldTgt/></p:tgtEl></p:cond></p:prevCondLst>"
  "<p:nextCondLst><p:cond evt=\"onNext\" delay=\"0\"><p:tgtEl><p:sldTgt/></p:tgtEl></p:cond></p:nextCondLst></p:seq>";

static xmlNodePtr fragment(Ed *e, const char *xml) {
  xmlNodePtr list = NULL;
  if (xmlParseInNodeContext(e->root, xml, (int)strlen(xml), XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING, &list) != XML_ERR_OK || !list) {
    if (list) xmlFreeNodeList(list);
    return NULL;
  }
  list->parent = NULL;
  return list;
}

static void ed_free(Ed *e) {
  if (!e) return;
  if (e->doc) xmlFreeDoc(e->doc);
  if (e->fx) g_array_unref(e->fx);
  if (e->begins) g_hash_table_unref(e->begins);
  g_free(e);
}

static Ed *ed_open(SlTiming *t) {
  if (t && t->odf) return NULL;
  Ed *e = g_new0(Ed, 1);
  e->old = t;
  e->fx = g_array_new(FALSE, TRUE, sizeof(Fx));
  e->doc = wrap(t && t->xml ? t->xml : skeleton);
  e->root = e->doc ? xmlDocGetRootElement(e->doc) : NULL;
  e->timing = od_xml_child(e->root, "timing");
  if (!e->timing || !e->timing->ns) { ed_free(e); return NULL; }
  e->next_id = 1;
  walk(e->timing, count_id, &e->next_id, 0);
  walk(e->timing, find_main, &e->main, 0);
  OD_XML_FOREACH(o, e->main ? od_xml_child(e->main, "childTnLst") : NULL) {
    if (!od_xml_is(o, "par") || !kids(o)) { e->foreign = TRUE; break; }
    OD_XML_FOREACH(in, kids(o)) {
      if (!od_xml_is(in, "par") || !kids(in)) { e->foreign = TRUE; break; }
      OD_XML_FOREACH(f, kids(in)) {
        if (!ctn(f)) { e->foreign = TRUE; break; }
        Fx x = {f, o, in, start_of(f)};
        g_array_append_val(e->fx, x);
      }
    }
  }
  e->begins = count_begins(e);
  return e;
}

static xmlNodePtr need_main(Ed *e) {
  if (e->main) return e->main;
  xmlNodePtr list = od_xml_child(od_xml_child(od_xml_child(od_xml_child(e->timing, "tnLst"), "par"), "cTn"), "childTnLst");
  if (!list) return NULL;
  char *s = g_strdup_printf(main_seq, e->next_id++);
  xmlNodePtr q = fragment(e, s), first = xmlFirstElementChild(list);
  g_free(s);
  if (!q) return NULL;
  if (first) xmlAddPrevSibling(first, q); else xmlAddChild(list, q);
  return e->main = od_xml_child(q, "cTn");
}

static xmlNodePtr new_group(Ed *e, const char *delay) {
  char *s = g_strdup_printf("<p:par><p:cTn id=\"%d\" fill=\"hold\"><p:stCondLst><p:cond delay=\"%s\"/></p:stCondLst><p:childTnLst/></p:cTn></p:par>", e->next_id++, delay);
  xmlNodePtr n = fragment(e, s);
  g_free(s);
  return n;
}

static void set_auto(Ed *e, xmlNodePtr outer, gboolean on) {
  xmlNodePtr st = od_xml_child(ctn(outer), "stCondLst"), has = NULL;
  OD_XML_FOREACH(c, st) if (attr_is(c, "evt", "onBegin")) has = c;
  if (has && !on) drop(has);
  if (has || !on || !st) return;
  char *s = g_strdup_printf("<p:cond evt=\"onBegin\" delay=\"0\"><p:tn val=\"%d\"/></p:cond>", int_attr(e->main, "id", 2));
  xmlNodePtr n = fragment(e, s);
  g_free(s);
  if (n) xmlAddChild(st, n);
}

static void regroup(Ed *e) {
  xmlNodePtr list = od_xml_child(e->main, "childTnLst");
  GHashTable *used = g_hash_table_new(NULL, NULL);
  GPtrArray *groups = g_ptr_array_new();
  OD_XML_FOREACH(o, list) g_ptr_array_add(groups, o);
  for (guint i = 0; i < e->fx->len; i++) xmlUnlinkNode(g_array_index(e->fx, Fx, i).par);
  GPtrArray *inners = g_ptr_array_new();
  for (guint i = 0; i < groups->len; i++) {
    OD_XML_FOREACH(in, kids(groups->pdata[i])) g_ptr_array_add(inners, in);
    xmlUnlinkNode(groups->pdata[i]);
  }
  for (guint i = 0; i < inners->len; i++) xmlUnlinkNode(inners->pdata[i]);
  xmlNodePtr outer = NULL, inner = NULL;
  for (guint i = 0; i < e->fx->len; i++) {
    Fx *x = &g_array_index(e->fx, Fx, i);
    if (!outer || x->start == SL_START_CLICK) {
      outer = x->outer && g_hash_table_add(used, x->outer) ? x->outer : new_group(e, "indefinite");
      if (!outer) break;
      xmlAddChild(list, outer);
      set_auto(e, outer, i == 0 && x->start != SL_START_CLICK);
      inner = NULL;
    }
    if (!inner || x->start == SL_START_AFTER) {
      inner = x->inner && g_hash_table_add(used, x->inner) ? x->inner : new_group(e, "0");
      if (!inner) break;
      xmlAddChild(kids(outer), inner);
    }
    const char *type = x->start == SL_START_WITH ? "withEffect" : x->start == SL_START_AFTER ? "afterEffect" : "clickEffect";
    if (!attr_is(ctn(x->par), "nodeType", type)) xmlSetProp(ctn(x->par), (const xmlChar *)"nodeType", (const xmlChar *)type);
    xmlAddChild(kids(inner), x->par);
  }
  for (guint i = 0; i < inners->len; i++) if (!g_hash_table_contains(used, inners->pdata[i])) xmlFreeNode(inners->pdata[i]);
  for (guint i = 0; i < groups->len; i++) if (!g_hash_table_contains(used, groups->pdata[i])) xmlFreeNode(groups->pdata[i]);
  g_ptr_array_unref(inners);
  g_ptr_array_unref(groups);
  g_hash_table_unref(used);
  GHashTable *now = count_begins(e);
  OD_XML_FOREACH(o, list) OD_XML_FOREACH(in, kids(o)) {
    gpointer was = NULL;
    int at = GPOINTER_TO_INT(g_hash_table_lookup(now, in));
    if (g_hash_table_lookup_extended(e->begins, in, NULL, &was) && GPOINTER_TO_INT(was) == at) continue;
    xmlNodePtr c = od_xml_child(od_xml_child(ctn(in), "stCondLst"), "cond");
    if (c) set_num(c, "delay", at);
  }
  g_hash_table_unref(now);
}

typedef struct { int shape, grp; gboolean found; } Has;

static void has_effect(xmlNodePtr n, gpointer d) {
  Has *h = d;
  if (h->found || !od_xml_is(n, "spTgt") || int_attr(n, "spid", -1) != h->shape) return;
  for (xmlNodePtr p = n->parent; p; p = p->parent)
    if (od_xml_is(p, "cTn") && xmlHasProp(p, (const xmlChar *)"presetClass")) { if (h->grp < 0 || int_attr(p, "grpId", 0) == h->grp) h->found = TRUE; return; }
}

static void check_builds(xmlNodePtr timing) {
  xmlNodePtr list = od_xml_child(timing, "bldLst"), next;
  for (xmlNodePtr b = list ? xmlFirstElementChild(list) : NULL; b; b = next) {
    next = xmlNextElementSibling(b);
    Has h = {int_attr(b, "spid", -1), int_attr(b, "grpId", 0), FALSE};
    walk(od_xml_child(timing, "tnLst"), has_effect, &h, 0);
    if (!h.found) drop(b);
  }
  if (list && !xmlFirstElementChild(list)) drop(list);
}

static void drop_empty_main(xmlNodePtr main) {
  xmlNodePtr list = od_xml_child(main, "childTnLst");
  if (list && !xmlFirstElementChild(list) && main->parent) drop(main->parent);
}

static SlTiming *commit(Ed *e) {
  check_builds(e->timing);
  if (e->main) drop_empty_main(e->main);
  char *s = dump(e->timing);
  SlTiming *t = sl_timing_new(s, FALSE);
  g_free(s);
  if (e->old) {
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, e->old->rels);
    while (g_hash_table_iter_next(&it, &k, &v)) g_hash_table_insert(t->rels, g_strdup(k), g_strdup(v));
  }
  ed_free(e);
  return t;
}

static SlTiming *give_up(Ed *e) {
  ed_free(e);
  return NULL;
}

static int fx_index(Ed *e, int id) {
  for (guint i = 0; i < e->fx->len; i++) if (id > 0 && int_attr(ctn(g_array_index(e->fx, Fx, i).par), "id", 0) == id) return i;
  return -1;
}

typedef struct { int id; xmlNodePtr n; } ById;
static void by_id(xmlNodePtr n, gpointer d) {
  ById *b = d;
  if (!b->n && od_xml_is(n, "cTn") && int_attr(n, "id", 0) == b->id) b->n = n;
}
static xmlNodePtr ctn_by_id(Ed *e, int id) {
  ById b = {id, NULL};
  if (id > 0) walk(e->timing, by_id, &b, 0);
  return b.n;
}

static void remove_up(xmlNodePtr par) {
  while (par) {
    xmlNodePtr list = par->parent, c = list ? list->parent : NULL, up = c ? c->parent : NULL;
    drop(par);
    if (!list || !od_xml_is(list, "childTnLst") || xmlFirstElementChild(list) || !c || !od_xml_is(c, "cTn") || attr_is(c, "nodeType", "tmRoot")) return;
    par = up;
  }
}

SlTiming *sl_te_remove(SlTiming *t, int id) {
  Ed *e = ed_open(t);
  if (!e) return NULL;
  int i = fx_index(e, id);
  if (i >= 0 && !e->foreign) {
    xmlNodePtr par = g_array_index(e->fx, Fx, i).par;
    Fx gone = g_array_index(e->fx, Fx, i);
    g_array_remove_index(e->fx, i);
    if (i < (int)e->fx->len && gone.start != SL_START_WITH) {
      Fx *n = &g_array_index(e->fx, Fx, i);
      if (n->inner == gone.inner && gone.start == SL_START_AFTER && n->start == SL_START_WITH) n->start = SL_START_AFTER;
      else if (n->outer == gone.outer && gone.start == SL_START_CLICK) n->start = SL_START_CLICK;
    }
    drop(par);
    regroup(e);
    return commit(e);
  }
  xmlNodePtr c = ctn_by_id(e, id);
  if (!c || !c->parent) return give_up(e);
  if (e->main && od_xml_find(c, "childTnLst") && attr_is(c, "nodeType", "mainSeq")) return give_up(e);
  e->main = NULL;
  remove_up(c->parent);
  return commit(e);
}

SlTiming *sl_te_start(SlTiming *t, int id, SlEffectStart start) {
  Ed *e = ed_open(t);
  int i = e ? fx_index(e, id) : -1;
  if (!e || i < 0 || e->foreign) return give_up(e);
  g_array_index(e->fx, Fx, i).start = start;
  regroup(e);
  return commit(e);
}

SlTiming *sl_te_move(SlTiming *t, int id, int before) {
  Ed *e = ed_open(t);
  int i = e ? fx_index(e, id) : -1, j = e && before ? fx_index(e, before) : -1;
  if (!e || i < 0 || e->foreign || (before && j < 0) || i == j) return give_up(e);
  if (j < 0) j = e->fx->len;
  Fx x = g_array_index(e->fx, Fx, i);
  g_array_remove_index(e->fx, i);
  if (j > i) j--;
  g_array_insert_val(e->fx, j, x);
  regroup(e);
  return commit(e);
}

typedef struct { double f; int was, now; } Scale;

static void scale_times(xmlNodePtr n, const Scale *s) {
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, "subTnLst") || od_xml_is(c, "tgtEl")) continue;
    if (od_xml_is(c, "cTn")) {
      int d = int_attr(c, "dur", -1);
      if (d > 1) set_num(c, "dur", MAX(lround(d * s->f), 1));
    } else if (od_xml_is(c, "cond")) {
      int d = int_attr(c, "delay", -1);
      if (d > 0) set_num(c, "delay", d >= s->was - 1 && d <= s->was ? s->now - (s->was - d) : MAX(lround(d * s->f), 0));
    }
    scale_times(c, s);
  }
}

SlTiming *sl_te_times(SlTiming *t, int id, double dur, double delay) {
  Ed *e = ed_open(t);
  xmlNodePtr c = e ? ctn_by_id(e, id) : NULL;
  if (!c) return give_up(e);
  if (dur > 0) {
    SlTiming *now = sl_timing_new(t->xml, FALSE);
    sl_timing_parse(now, NULL, NULL);
    double was = lasts(tn_by_id(now->root, id));
    sl_timing_unref(now);
    if (was < 0.002) { if (delay < 0) return give_up(e); }
    else {
      Scale s = {dur / was, (int)lround(was * 1000), (int)lround(dur * 1000)};
      scale_times(od_xml_child(c, "childTnLst"), &s);
    }
  }
  if (delay >= 0) {
    xmlNodePtr st = od_xml_child(od_xml_child(c, "stCondLst"), "cond");
    if (st) set_num(st, "delay", lround(delay * 1000));
  }
  if (e->main && !e->foreign && fx_index(e, id) >= 0) regroup(e);
  return commit(e);
}

static const struct { SlEffectClass cls; const char *name; int id, sub; double dur; } news[SL_NEW_LAST] = {
  [SL_NEW_APPEAR] = {SL_CLS_ENTR, N_("Появление"), 1, 0, 0},
  [SL_NEW_FADE] = {SL_CLS_ENTR, N_("Проявление"), 10, 0, .5},
  [SL_NEW_FLY] = {SL_CLS_ENTR, N_("Вылет снизу"), 2, 4, .5},
  [SL_NEW_WIPE] = {SL_CLS_ENTR, N_("Открытие слева"), 22, 8, .5},
  [SL_NEW_ZOOM] = {SL_CLS_ENTR, N_("Увеличение из точки"), 23, 16, .5},
  [SL_NEW_PULSE] = {SL_CLS_EMPH, N_("Пульсация"), 26, 0, .5},
  [SL_NEW_GROW] = {SL_CLS_EMPH, N_("Рост"), 6, 0, 1},
  [SL_NEW_SPIN] = {SL_CLS_EMPH, N_("Вращение"), 8, 0, 1},
  [SL_NEW_HIDE] = {SL_CLS_EXIT, N_("Исчезновение"), 1, 0, 0},
  [SL_NEW_FADE_OUT] = {SL_CLS_EXIT, N_("Угасание"), 10, 0, .5},
  [SL_NEW_FLY_OUT] = {SL_CLS_EXIT, N_("Вылет вниз"), 2, 4, .5},
  [SL_NEW_ZOOM_OUT] = {SL_CLS_EXIT, N_("Сжатие в точку"), 23, 32, .5},
  [SL_NEW_PLAY] = {SL_CLS_MEDIA, N_("Воспроизвести"), 1, 0, 0},
};

gboolean sl_new_effect_info(SlNewEffect e, SlEffectClass *cls, const char **name) {
  if (e < 0 || e >= SL_NEW_LAST) return FALSE;
  *cls = news[e].cls;
  *name = news[e].name;
  return TRUE;
}

char *sl_effect_name(const SlEffect *e) {
  static const struct { SlEffectClass cls; int id; const char *name; } known[] = {
    {SL_CLS_ENTR, 1, N_("Появление")}, {SL_CLS_ENTR, 2, N_("Вылет")}, {SL_CLS_ENTR, 3, N_("Жалюзи")}, {SL_CLS_ENTR, 4, N_("Прямоугольник")}, {SL_CLS_ENTR, 5, N_("Шахматы")},
    {SL_CLS_ENTR, 6, N_("Круг")}, {SL_CLS_ENTR, 8, N_("Ромб")}, {SL_CLS_ENTR, 9, N_("Растворение")}, {SL_CLS_ENTR, 10, N_("Проявление")}, {SL_CLS_ENTR, 13, N_("Плюс")},
    {SL_CLS_ENTR, 14, N_("Случайные полосы")}, {SL_CLS_ENTR, 16, N_("Раскол")}, {SL_CLS_ENTR, 18, N_("Ступени")}, {SL_CLS_ENTR, 20, N_("Клин")}, {SL_CLS_ENTR, 21, N_("Колесо")},
    {SL_CLS_ENTR, 22, N_("Открытие")}, {SL_CLS_ENTR, 23, N_("Масштаб")}, {SL_CLS_ENTR, 26, N_("Отскок")}, {SL_CLS_ENTR, 31, N_("Рост с поворотом")}, {SL_CLS_ENTR, 42, N_("Подъём")},
    {SL_CLS_ENTR, 45, N_("Поворот")}, {SL_CLS_ENTR, 47, N_("Спуск")}, {SL_CLS_ENTR, 53, N_("Масштаб")},
    {SL_CLS_EMPH, 1, N_("Цвет заливки")}, {SL_CLS_EMPH, 3, N_("Цвет текста")}, {SL_CLS_EMPH, 6, N_("Рост")}, {SL_CLS_EMPH, 7, N_("Цвет линии")}, {SL_CLS_EMPH, 8, N_("Вращение")},
    {SL_CLS_EMPH, 9, N_("Прозрачность")}, {SL_CLS_EMPH, 26, N_("Пульсация")}, {SL_CLS_EMPH, 32, N_("Качание")}, {SL_CLS_EMPH, 35, N_("Мигание")},
    {SL_CLS_EXIT, 1, N_("Исчезновение")}, {SL_CLS_EXIT, 2, N_("Вылет")}, {SL_CLS_EXIT, 10, N_("Угасание")}, {SL_CLS_EXIT, 22, N_("Закрытие")}, {SL_CLS_EXIT, 23, N_("Сжатие в точку")},
  };
  for (guint i = 0; i < G_N_ELEMENTS(known); i++) if (known[i].cls == e->cls && known[i].id == e->preset) return g_strdup(_(known[i].name));
  if (e->cls == SL_CLS_MEDIA) {
    const SlTn *c = e->tn ? e->tn->first : NULL;
    return g_strdup(c && c->cmd && g_str_has_prefix(c->cmd, "togglePause") ? _("Пауза") : c && c->cmd && g_str_has_prefix(c->cmd, "stop") ? _("Остановить") : _("Воспроизвести"));
  }
  return g_strdup(e->cls == SL_CLS_ENTR ? _("Вход") : e->cls == SL_CLS_EXIT ? _("Выход") : e->cls == SL_CLS_PATH ? _("Движение по пути") : _("Выделение"));
}

typedef struct { GString *s; Ed *e; char *tgt; } Mk;

static void bhvr(Mk *m, const char *ctn_attrs, const char *attr, const char *cbhvr) {
  g_string_append_printf(m->s, "<p:cBhvr%s><p:cTn id=\"%d\" %s", cbhvr, m->e->next_id++, ctn_attrs);
  g_string_append_printf(m->s, "/>%s", m->tgt);
  if (attr) g_string_append_printf(m->s, "<p:attrNameLst><p:attrName>%s</p:attrName></p:attrNameLst>", attr);
  g_string_append(m->s, "</p:cBhvr>");
}

static void mk_show(Mk *m, gboolean on, int at) {
  g_string_append_printf(m->s, "<p:set><p:cBhvr><p:cTn id=\"%d\" dur=\"1\" fill=\"hold\"><p:stCondLst><p:cond delay=\"%d\"/></p:stCondLst></p:cTn>%s"
    "<p:attrNameLst><p:attrName>style.visibility</p:attrName></p:attrNameLst></p:cBhvr><p:to><p:strVal val=\"%s\"/></p:to></p:set>", m->e->next_id++, at, m->tgt, on ? "visible" : "hidden");
}

static void mk_filter(Mk *m, gboolean in, const char *f, int ms) {
  char a[32];
  g_snprintf(a, sizeof a, "dur=\"%d\"", ms);
  g_string_append_printf(m->s, "<p:animEffect transition=\"%s\" filter=\"%s\">", in ? "in" : "out", f);
  bhvr(m, a, NULL, "");
  g_string_append(m->s, "</p:animEffect>");
}

static void mk_anim(Mk *m, const char *attr, const char *from, const char *to, int ms, gboolean hold) {
  char a[48];
  g_snprintf(a, sizeof a, hold ? "dur=\"%d\" fill=\"hold\"" : "dur=\"%d\"", ms);
  g_string_append(m->s, "<p:anim calcmode=\"lin\" valueType=\"num\">");
  bhvr(m, a, attr, strchr(attr, '_') && (attr[4] == 'x' || attr[4] == 'y') ? " additive=\"base\"" : "");
  const char *v[2] = {from, to};
  g_string_append(m->s, "<p:tavLst>");
  for (int i = 0; i < 2; i++)
    g_string_append_printf(m->s, strcmp(v[i], "0") ? "<p:tav tm=\"%d\"><p:val><p:strVal val=\"%s\"/></p:val></p:tav>" : "<p:tav tm=\"%d\"><p:val><p:fltVal val=\"%s\"/></p:val></p:tav>", i * 100000, v[i]);
  g_string_append(m->s, "</p:tavLst></p:anim>");
}

static int next_group(Ed *e, int shape) {
  for (int g = 0; g < 1000; g++) {
    Has h = {shape, g, FALSE};
    walk(e->timing, has_effect, &h, 0);
    if (!h.found) return g;
  }
  return 0;
}

static xmlNodePtr make_effect(Ed *e, int shape, int para, SlNewEffect fx, int ms, int grp) {
  Mk m = {g_string_new(NULL), e, NULL};
  m.tgt = para < 0 ? g_strdup_printf("<p:tgtEl><p:spTgt spid=\"%d\"/></p:tgtEl>", shape)
                   : g_strdup_printf("<p:tgtEl><p:spTgt spid=\"%d\"><p:txEl><p:pRg st=\"%d\" end=\"%d\"/></p:txEl></p:spTgt></p:tgtEl>", shape, para, para);
  static const char *const cls[] = {"", "entr", "emph", "exit", "path", "mediacall", "verb"};
  g_string_append_printf(m.s, "<p:par><p:cTn id=\"%d\" presetID=\"%d\" presetClass=\"%s\" presetSubtype=\"%d\" fill=\"hold\"", e->next_id++, news[fx].id, cls[news[fx].cls], news[fx].sub);
  if (grp >= 0) g_string_append_printf(m.s, " grpId=\"%d\"", grp);
  g_string_append(m.s, " nodeType=\"clickEffect\"><p:stCondLst><p:cond delay=\"0\"/></p:stCondLst><p:childTnLst>");
  char a[64];
  if (news[fx].cls == SL_CLS_ENTR) mk_show(&m, TRUE, 0);
  switch (fx) {
    case SL_NEW_FADE: mk_filter(&m, TRUE, "fade", ms); break;
    case SL_NEW_WIPE: mk_filter(&m, TRUE, "wipe(left)", ms); break;
    case SL_NEW_FLY: mk_anim(&m, "ppt_x", "#ppt_x", "#ppt_x", ms, TRUE); mk_anim(&m, "ppt_y", "1+#ppt_h/2", "#ppt_y", ms, TRUE); break;
    case SL_NEW_ZOOM: mk_anim(&m, "ppt_w", "0", "#ppt_w", ms, TRUE); mk_anim(&m, "ppt_h", "0", "#ppt_h", ms, TRUE); break;
    case SL_NEW_PULSE:
      g_string_append(m.s, "<p:animEffect transition=\"out\" filter=\"fade\">");
      g_snprintf(a, sizeof a, "dur=\"%d\" tmFilter=\"0, 0; .2, .5; .8, .5; 1, 0\"", ms);
      bhvr(&m, a, NULL, "");
      g_string_append(m.s, "</p:animEffect><p:animScale>");
      g_snprintf(a, sizeof a, "dur=\"%d\" autoRev=\"1\" fill=\"hold\"", ms / 2);
      bhvr(&m, a, NULL, "");
      g_string_append(m.s, "<p:by x=\"105000\" y=\"105000\"/></p:animScale>");
      break;
    case SL_NEW_GROW:
      g_string_append(m.s, "<p:animScale>");
      g_snprintf(a, sizeof a, "dur=\"%d\" fill=\"hold\"", ms);
      bhvr(&m, a, NULL, "");
      g_string_append(m.s, "<p:by x=\"150000\" y=\"150000\"/></p:animScale>");
      break;
    case SL_NEW_SPIN:
      g_string_append(m.s, "<p:animRot by=\"21600000\">");
      g_snprintf(a, sizeof a, "dur=\"%d\" fill=\"hold\"", ms);
      bhvr(&m, a, "r", "");
      g_string_append(m.s, "</p:animRot>");
      break;
    case SL_NEW_FADE_OUT: mk_filter(&m, FALSE, "fade", ms); break;
    case SL_NEW_FLY_OUT: mk_anim(&m, "ppt_x", "ppt_x", "ppt_x", ms, FALSE); mk_anim(&m, "ppt_y", "ppt_y", "1+ppt_h/2", ms, FALSE); break;
    case SL_NEW_ZOOM_OUT: mk_anim(&m, "ppt_w", "ppt_w", "0", ms, FALSE); mk_anim(&m, "ppt_h", "ppt_h", "0", ms, FALSE); break;
    case SL_NEW_PLAY:
      g_string_append(m.s, "<p:cmd type=\"call\" cmd=\"playFrom(0.0)\">");
      bhvr(&m, "dur=\"1\" fill=\"hold\"", NULL, "");
      g_string_append(m.s, "</p:cmd>");
      break;
    default: break;
  }
  if (news[fx].cls == SL_CLS_EXIT) mk_show(&m, FALSE, MAX(ms - 1, 0));
  g_string_append(m.s, "</p:childTnLst></p:cTn></p:par>");
  xmlNodePtr n = fragment(e, m.s->str);
  g_string_free(m.s, TRUE);
  g_free(m.tgt);
  return n;
}

static void add_build(Ed *e, const SlShape *sh, int grp, gboolean by_para) {
  xmlNodePtr list = od_xml_child(e->timing, "bldLst");
  if (!list) {
    list = xmlNewDocNode(e->doc, e->timing->ns, (const xmlChar *)"bldLst", NULL);
    xmlAddNextSibling(od_xml_child(e->timing, "tnLst"), list);
  }
  xmlNodePtr b = xmlNewChild(list, e->timing->ns, (const xmlChar *)"bldP", NULL);
  set_num(b, "spid", sh->id);
  set_num(b, "grpId", grp);
  if (by_para) xmlSetProp(b, (const xmlChar *)"build", (const xmlChar *)"p");
  if (!by_para && (sh->fill.type != SL_FILL_NONE || sh->line.fill.type != SL_FILL_NONE)) set_num(b, "animBg", 1);
}

static void media_of(xmlNodePtr n, gpointer d) {
  Has *h = d;
  if (od_xml_is(n, "cMediaNode") && int_attr(od_xml_find(n, "spTgt"), "spid", -1) == h->shape) h->found = TRUE;
}

static void add_media(Ed *e, const SlShape *sh) {
  Has h = {sh->id, 0, FALSE};
  walk(e->timing, media_of, &h, 0);
  xmlNodePtr list = od_xml_child(od_xml_child(od_xml_child(od_xml_child(e->timing, "tnLst"), "par"), "cTn"), "childTnLst");
  if (h.found || !list || !sh->media) return;
  const char *el = sh->media->video ? "video" : "audio";
  char *s = g_strdup_printf("<p:%s><p:cMediaNode vol=\"80000\"%s><p:cTn id=\"%d\" fill=\"hold\" display=\"0\"><p:stCondLst><p:cond delay=\"indefinite\"/></p:stCondLst>%s</p:cTn>"
    "<p:tgtEl><p:spTgt spid=\"%d\"/></p:tgtEl></p:cMediaNode></p:%s>", el, "", e->next_id++,
    sh->media->video ? "" : "<p:endCondLst><p:cond evt=\"onStopAudio\" delay=\"0\"><p:tgtEl><p:sldTgt/></p:tgtEl></p:cond></p:endCondLst>", sh->id, el);
  xmlNodePtr n = fragment(e, s);
  g_free(s);
  if (n) xmlAddChild(list, n);
}

SlTiming *sl_te_media(SlTiming *t, const SlShape *sh) {
  Ed *e = ed_open(t);
  if (!e) return NULL;
  e->main = NULL;
  add_media(e, sh);
  return commit(e);
}

SlTiming *sl_te_add(SlTiming *t, const SlShape *sh, SlNewEffect fx, SlEffectStart start, double dur, gboolean by_para) {
  Ed *e = ed_open(t);
  if (!e || e->foreign || fx < 0 || fx >= SL_NEW_LAST || sh->id <= 0 || !need_main(e)) return give_up(e);
  if (sh->media) add_media(e, sh);
  int ms = (int)lround((dur > 0 ? dur : news[fx].dur) * 1000), n = 0;
  const SlText *tx = sh->text;
  gboolean text = sh->kind == SL_SHAPE_SP && !sh->is_line && news[fx].cls != SL_CLS_MEDIA;
  int grp = text ? next_group(e, sh->id) : -1;
  by_para = by_para && text && tx && tx->n_paras > 1;
  for (int i = 0; i < (by_para ? tx->n_paras : 1); i++) {
    if (by_para && !tx->paras[i].n_runs) continue;
    Fx x = {make_effect(e, sh->id, by_para ? i : -1, fx, ms, grp), NULL, NULL, n++ && start == SL_START_WITH ? SL_START_WITH : start};
    if (x.par) g_array_append_val(e->fx, x);
  }
  if (!n) return give_up(e);
  if (text) add_build(e, sh, grp, by_para);
  regroup(e);
  return commit(e);
}

typedef struct { int from, to, *next; } Remap;

static void remap(xmlNodePtr n, gpointer d) {
  Remap *r = d;
  if (od_xml_is(n, "spTgt") && int_attr(n, "spid", -1) == r->from) set_num(n, "spid", r->to);
  if (od_xml_is(n, "cTn") && xmlHasProp(n, (const xmlChar *)"id")) set_num(n, "id", (*r->next)++);
}

typedef struct { int shape; gboolean mine, other; } Whose;
static void whose(xmlNodePtr n, gpointer d) {
  Whose *w = d;
  if (od_xml_is(n, "spTgt")) { if (int_attr(n, "spid", -1) == w->shape) w->mine = TRUE; else w->other = TRUE; }
}

SlTiming *sl_te_copy(SlTiming *t, int shape, int as) {
  if (!t || shape <= 0 || as <= 0) return NULL;
  Ed *e = ed_open(t);
  if (!e || e->foreign) return give_up(e);
  Remap r = {shape, as, &e->next_id};
  guint n = e->fx->len, added = 0;
  for (guint i = 0; i < n; i++) {
    Fx *x = &g_array_index(e->fx, Fx, i);
    Whose w = {.shape = shape};
    walk(x->par, whose, &w, 0);
    if (!w.mine || w.other) continue;
    Fx c = {xmlDocCopyNode(x->par, e->doc, 1), NULL, NULL, x->start};
    if (!c.par) continue;
    walk(c.par, remap, &r, 0);
    g_array_append_val(e->fx, c);
    added++;
  }
  xmlNodePtr list = od_xml_child(od_xml_child(od_xml_child(od_xml_child(e->timing, "tnLst"), "par"), "cTn"), "childTnLst"), next;
  for (xmlNodePtr c = list ? xmlFirstElementChild(list) : NULL, end = list ? xmlLastElementChild(list) : NULL; c; c = c == end ? NULL : next) {
    next = xmlNextElementSibling(c);
    Whose w = {.shape = shape};
    walk(c, whose, &w, 0);
    if (!w.mine || w.other || (e->main && c == e->main->parent)) continue;
    xmlNodePtr k = xmlDocCopyNode(c, e->doc, 1);
    if (!k) continue;
    walk(k, remap, &r, 0);
    xmlAddChild(list, k);
    added++;
  }
  if (!added) return give_up(e);
  xmlNodePtr bl = od_xml_child(e->timing, "bldLst");
  for (xmlNodePtr b = bl ? xmlFirstElementChild(bl) : NULL, end = bl ? xmlLastElementChild(bl) : NULL; b; b = b == end ? NULL : xmlNextElementSibling(b))
    if (int_attr(b, "spid", -1) == shape) {
      xmlNodePtr k = xmlDocCopyNode(b, e->doc, 1);
      if (k) { set_num(k, "spid", as); xmlAddNextSibling(end, k); end = b == end ? b : end; }
    }
  if (e->main) regroup(e);
  return commit(e);
}

static gboolean lost(xmlNodePtr n, GHashTable *ids) {
  xmlNodePtr t = n ? od_xml_find(n, "spTgt") : NULL;
  return t && !g_hash_table_contains(ids, GINT_TO_POINTER(int_attr(t, "spid", -1)));
}

static gboolean prune_list(xmlNodePtr list, GHashTable *ids, int depth, int *left) {
  gboolean any = FALSE;
  *left = 0;
  for (xmlNodePtr c = list ? xmlFirstElementChild(list) : NULL, next; c; c = next) {
    next = xmlNextElementSibling(c);
    gboolean gone = FALSE;
    if (depth > 200) { ++*left; continue; }
    if (od_xml_is(c, "par") || od_xml_is(c, "seq") || od_xml_is(c, "excl")) {
      xmlNodePtr t = ctn(c), sub = od_xml_child(t, "subTnLst");
      int n = 0, m = 0;
      gone = lost(od_xml_child(t, "stCondLst"), ids);
      if (!gone) {
        any |= prune_list(od_xml_child(t, "childTnLst"), ids, depth + 1, &n);
        if (sub) { any |= prune_list(sub, ids, depth + 1, &m); if (!m) drop(sub); }
        gone = !n && !attr_is(t, "nodeType", "tmRoot");
      }
    } else if (od_xml_is(c, "AlternateContent") || od_xml_is(c, "Choice") || od_xml_is(c, "Fallback")) {
      int n = 0;
      any |= prune_list(c, ids, depth + 1, &n);
      gone = !n;
    } else {
      xmlNodePtr b = od_xml_child(c, "cBhvr");
      if (!b) b = od_xml_child(c, "cMediaNode");
      gone = lost(od_xml_child(b, "tgtEl"), ids);
    }
    if (gone) { drop(c); any = TRUE; } else ++*left;
  }
  return any;
}

static gboolean anything(xmlNodePtr n, int depth) {
  if (depth > 200) return TRUE;
  if (od_xml_is(n, "cBhvr") || od_xml_is(n, "cMediaNode")) return TRUE;
  OD_XML_FOREACH(c, n) if (anything(c, depth + 1)) return TRUE;
  return FALSE;
}

gboolean sl_te_prune(xmlNodePtr timing, GHashTable *ids, gboolean *empty) {
  int n;
  gboolean any = prune_list(od_xml_child(timing, "tnLst"), ids, 0, &n);
  *empty = FALSE;
  xmlNodePtr bl = od_xml_child(timing, "bldLst"), next;
  for (xmlNodePtr c = bl ? xmlFirstElementChild(bl) : NULL; c; c = next) {
    next = xmlNextElementSibling(c);
    if (!g_hash_table_contains(ids, GINT_TO_POINTER(int_attr(c, "spid", -1)))) { drop(c); any = TRUE; }
  }
  if (any && bl && !xmlFirstElementChild(bl)) drop(bl);
  if (any) { check_builds(timing); *empty = !anything(timing, 0); }
  return any;
}

const SlTransChoice *sl_trans_choices(int *n) {
  static const SlTransChoice c[] = {
    {SL_TR_NONE, N_("Без перехода"), FALSE, 0}, {SL_TR_FADE, N_("Проявление"), FALSE, 700}, {SL_TR_FADE_BLACK, N_("Через чёрный"), FALSE, 700},
    {SL_TR_MORPH, N_("Морф"), FALSE, 2000}, {SL_TR_PUSH, N_("Сдвиг"), TRUE, 1000}, {SL_TR_WIPE, N_("Открытие"), TRUE, 1000},
    {SL_TR_COVER, N_("Наезд"), TRUE, 800}, {SL_TR_PULL, N_("Отъезд"), TRUE, 800}, {SL_TR_SPLIT, N_("Раскол"), FALSE, 1000},
    {SL_TR_CIRCLE, N_("Круг"), FALSE, 1000}, {SL_TR_WHEEL, N_("Колесо"), FALSE, 1500}, {SL_TR_BLINDS, N_("Жалюзи"), FALSE, 1200},
    {SL_TR_DISSOLVE, N_("Растворение"), FALSE, 1200}, {SL_TR_CUBE, N_("Куб"), TRUE, 1200}, {SL_TR_DOORS, N_("Двери"), FALSE, 1400}, {SL_TR_GALLERY, N_("Галерея"), TRUE, 1400},
  };
  *n = G_N_ELEMENTS(c);
  return c;
}

char *sl_trans_xml(const SlTransition *t, const char *snd) {
  const char *dir = t->dx < 0 ? "l" : t->dx > 0 ? "r" : t->dy < 0 ? "u" : t->dy > 0 ? "d" : "l";
  char *in = NULL, *plain = NULL;
  const char *need = "p14";
  switch (t->type) {
    case SL_TR_NONE: break;
    case SL_TR_FADE: in = g_strdup("<p:fade/>"); break;
    case SL_TR_FADE_BLACK: in = g_strdup("<p:fade thruBlk=\"1\"/>"); break;
    case SL_TR_PUSH: in = g_strdup_printf("<p:push dir=\"%s\"/>", dir); break;
    case SL_TR_WIPE: in = g_strdup_printf("<p:wipe dir=\"%s\"/>", dir); break;
    case SL_TR_COVER: in = g_strdup_printf("<p:cover dir=\"%s\"/>", dir); break;
    case SL_TR_PULL: in = g_strdup_printf("<p:pull dir=\"%s\"/>", dir); break;
    case SL_TR_SPLIT: in = g_strdup("<p:split orient=\"vert\"/>"); break;
    case SL_TR_CIRCLE: in = g_strdup("<p:circle/>"); break;
    case SL_TR_WHEEL: in = g_strdup("<p:wheel spokes=\"1\"/>"); break;
    case SL_TR_BLINDS: in = g_strdup("<p:blinds dir=\"vert\"/>"); break;
    case SL_TR_DISSOLVE: in = g_strdup("<p:dissolve/>"); break;
    case SL_TR_CUBE: in = g_strdup_printf("<p14:prism dir=\"%s\"/>", dir); plain = "<p:fade/>"; break;
    case SL_TR_DOORS: in = g_strdup("<p14:doors dir=\"vert\"/>"); plain = "<p:fade/>"; break;
    case SL_TR_GALLERY: in = g_strdup_printf("<p14:gallery dir=\"%s\"/>", dir); plain = "<p:fade/>"; break;
    case SL_TR_MORPH: in = g_strdup("<p159:morph option=\"byObject\"/>"); plain = "<p:fade/>"; need = "p159"; break;
    default: in = g_strdup("<p:fade/>"); break;
  }
  if (!in && !t->advance && !t->no_click && !snd) return g_strdup("");
  GString *at = g_string_new(NULL);
  if (t->no_click) g_string_append(at, " advClick=\"0\"");
  if (t->advance) g_string_append_printf(at, " advTm=\"%d\"", t->advance - 1);
  char *r;
  if (!in) r = g_strdup_printf("<p:transition%s>%s</p:transition>", at->str, snd ? snd : "");
  else {
    const char *spd = t->ms > 850 ? "slow" : t->ms > 600 ? "med" : "fast";
    r = g_strdup_printf("<mc:AlternateContent xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\"><mc:Choice xmlns:%s=\"%s\" Requires=\"%s\">"
      "<p:transition xmlns:p14=\"http://schemas.microsoft.com/office/powerpoint/2010/main\" spd=\"%s\" p14:dur=\"%d\"%s>%s%s</p:transition></mc:Choice>"
      "<mc:Fallback><p:transition spd=\"%s\"%s>%s%s</p:transition></mc:Fallback></mc:AlternateContent>",
      need, !strcmp(need, "p14") ? "http://schemas.microsoft.com/office/powerpoint/2010/main" : "http://schemas.microsoft.com/office/powerpoint/2015/09/main", need,
      spd, t->ms, at->str, in, snd ? snd : "", spd, at->str, plain ? plain : in, snd ? snd : "");
  }
  g_string_free(at, TRUE);
  g_free(in);
  return r;
}
