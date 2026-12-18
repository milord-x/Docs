#include "smart-def.h"
#include "pptx.h"
#include "render.h"
#include "geom.h"
#include "../util.h"
#include "../i18n.h"
#include <math.h>
#include <string.h>

#define RT "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
static const char *const rel_types[SM_PARTS] = {RT "diagramData", RT "diagramLayout", RT "diagramQuickStyle", RT "diagramColors",
  "http://schemas.microsoft.com/office/2007/relationships/diagramDrawing"};
static const char *const ctypes[SM_PARTS] = {
  "application/vnd.openxmlformats-officedocument.drawingml.diagramData+xml", "application/vnd.openxmlformats-officedocument.drawingml.diagramLayout+xml",
  "application/vnd.openxmlformats-officedocument.drawingml.diagramStyle+xml", "application/vnd.openxmlformats-officedocument.drawingml.diagramColors+xml",
  "application/vnd.ms-office.drawingml.diagramDrawing+xml"};
static const char *const stems[SM_PARTS] = {"data", "layout", "quickStyle", "colors", "drawing"};

struct SlSmart {
  int ref;
  GBytes *bytes[SM_PARTS];
  char *parts[SM_PARTS];
  char *nv;
  GHashTable *data_rels;
  GPtrArray *ids;
  GHashTable *media, *types;
  GPtrArray *owned;
  gboolean tried;
  SmModel *m;
  SmDef *def;
  SmKid *kids; int n_kids;
  char **names, **styles;
  int n_pres;
};

SlSmart *sl_smart_new(GBytes *bytes[SM_PARTS], char *parts[SM_PARTS], char *nv, GHashTable *rels, GPtrArray *ids) {
  SlSmart *s = g_new0(SlSmart, 1);
  s->ref = 1;
  for (int i = 0; i < SM_PARTS; i++) { s->bytes[i] = bytes[i]; s->parts[i] = parts[i]; }
  s->nv = nv;
  s->data_rels = rels;
  s->ids = ids;
  return s;
}

SlSmart *sl_smart_ref(SlSmart *s) { if (s) s->ref++; return s; }

static void forget(SlSmart *s) {
  for (int i = 0; i < s->n_kids; i++) g_free(s->kids[i].par);
  g_clear_pointer(&s->kids, g_free);
  s->n_kids = 0;
  for (int i = 0; i < s->n_pres; i++) { g_free(s->names[i]); g_free(s->styles[i]); }
  g_clear_pointer(&s->names, g_free);
  g_clear_pointer(&s->styles, g_free);
  s->n_pres = 0;
}

void sl_smart_unref(SlSmart *s) {
  if (!s || --s->ref > 0) return;
  forget(s);
  for (guint i = 0; s->owned && i < s->owned->len; i++) {
    g_hash_table_remove(s->media, s->owned->pdata[i]);
    if (s->types) g_hash_table_remove(s->types, s->owned->pdata[i]);
  }
  if (s->owned) g_ptr_array_unref(s->owned);
  if (s->media) g_hash_table_unref(s->media);
  if (s->types) g_hash_table_unref(s->types);
  for (int i = 0; i < SM_PARTS; i++) { if (s->bytes[i]) g_bytes_unref(s->bytes[i]); g_free(s->parts[i]); }
  if (s->data_rels) g_hash_table_unref(s->data_rels);
  if (s->ids) g_ptr_array_unref(s->ids);
  sm_model_unref(s->m);
  sm_def_unref(s->def);
  g_free(s->nv);
  g_free(s);
}

GBytes *sl_smart_part(const SlShape *sh, int which) { return sh->smart ? sh->smart->bytes[which] : NULL; }

typedef struct { SlPres *p; const SlSlide *slide; const char *ns; } Ctx;

static SlText *text_cb(const char *t, gpointer data) {
  Ctx *c = data;
  return sl_pptx_text(c->p, c->slide, t ? t : "<dgm:t/>", c->ns);
}

static gboolean color_cb(xmlNodePtr parent, SlColor *out, gpointer data) {
  Ctx *c = data;
  return sl_pptx_color(c->p, c->slide, parent, out);
}

static void take_kids(SlSmart *s, const SmModel *m, SmLayout *l) {
  forget(s);
  s->n_pres = l->n_pres;
  s->names = g_new0(char *, l->n_pres + 1);
  s->styles = g_new0(char *, l->n_pres + 1);
  GHashTable *by = g_hash_table_new(g_str_hash, g_str_equal), *sh = g_hash_table_new(NULL, NULL);
  for (int i = 0; i < l->n_pres; i++) {
    s->names[i] = g_strdup(l->pres[i].name);
    s->styles[i] = g_strdup(l->pres[i].style);
    if (l->pres[i].id) g_hash_table_insert(by, l->pres[i].id, GINT_TO_POINTER(i + 1));
  }
  for (int i = 0; i < l->n; i++) g_hash_table_insert(sh, GINT_TO_POINTER(l->shapes[i].pres + 1), &l->shapes[i]);
  s->n_kids = s->ids ? s->ids->len : 0;
  s->kids = g_new0(SmKid, s->n_kids + 1);
  for (int i = 0; i < s->n_kids; i++) {
    const char *id = s->ids->pdata[i];
    int p = id ? GPOINTER_TO_INT(g_hash_table_lookup(by, id)) - 1 : -1;
    SmKid *k = &s->kids[i];
    k->node = k->pres = k->assoc = -1;
    if (p < 0) continue;
    k->pres = p;
    const SmPres *q = &l->pres[p];
    k->assoc = q->assoc;
    int a = q->n_of ? q->of[0] : q->assoc;
    if (m->p[a].owner >= 0) a = -1;
    if (a >= 0 && m->p[a].type != SM_DOC) k->node = a;
    const SmShape *x = g_hash_table_lookup(sh, GINT_TO_POINTER(p + 1));
    if (x && x->n_par) { k->n_par = x->n_par; k->par = g_memdup2(x->par_node, sizeof(int) * x->n_par); }
  }
  g_hash_table_unref(by);
  g_hash_table_unref(sh);
}

static gboolean ready(SlPres *p, const SlSlide *slide, const SlShape *sh) {
  SlSmart *s = sh->smart;
  if (!s) return FALSE;
  if (s->tried) return s->m && s->def;
  s->tried = TRUE;
  if (!s->m && s->bytes[SM_DATA]) s->m = sm_model_parse(s->bytes[SM_DATA], s->data_rels);
  if (!s->def && s->bytes[SM_LAYOUT]) s->def = sm_def_parse(s->bytes[SM_LAYOUT]);
  if (!s->m || !s->def || !s->def->root) return FALSE;
  Ctx c = {p, slide, s->m->ns};
  SmModel *m = sm_model_copy(s->m);
  SmLayout *l = sm_layout(m, s->def, MAX(sh->ch_w, 1), MAX(sh->ch_h, 1), p, text_cb, &c);
  if (l) take_kids(s, m, l);
  sm_layout_free(l);
  sm_model_unref(m);
  return TRUE;
}

SmModel *sl_smart_model(SlPres *p, const SlSlide *slide, const SlShape *sh) { return ready(p, slide, sh) ? sh->smart->m : NULL; }
SmDef *sl_smart_def(SlPres *p, const SlSlide *slide, const SlShape *sh) { return ready(p, slide, sh) ? sh->smart->def : NULL; }

const SmKid *sl_smart_kid(SlPres *p, const SlSlide *slide, const SlShape *sh, int child) {
  if (!ready(p, slide, sh) || child < 0 || child >= sh->smart->n_kids || child >= sh->n_children) return NULL;
  return &sh->smart->kids[child];
}

const char *sl_smart_pres_name(const SlShape *sh, const SmKid *k, const char **style) {
  SlSmart *s = sh->smart;
  if (style) *style = NULL;
  if (!s || !k || k->pres < 0 || k->pres >= s->n_pres) return NULL;
  if (style) *style = s->styles[k->pres];
  return s->names[k->pres];
}

static void put_attr(GString *o, const char *type, const char *part) {
  char *e = g_markup_escape_text(part, -1);
  g_string_append_printf(o, "%s|%s", type, e);
  g_free(e);
}

static char *frame_xml(const char *nv, char *const parts[SM_PARTS], double x, double y, double w, double h) {
  GString *o = g_string_new("<p:graphicFrame>");
  g_string_append(o, nv);
  g_string_append_printf(o, "<p:xfrm><a:off x=\"%d\" y=\"%d\"/><a:ext cx=\"%d\" cy=\"%d\"/></p:xfrm><a:graphic><a:graphicData uri=\"" SM_NS_DGM "\"><dgm:relIds xmlns:dgm=\"" SM_NS_DGM "\"",
                         (int)(x * SL_EMU_PER_PT), (int)(y * SL_EMU_PER_PT), (int)(w * SL_EMU_PER_PT), (int)(h * SL_EMU_PER_PT));
  static const char *const at[] = {"dm", "lo", "qs", "cs"};
  for (int i = 0; i < 4; i++) {
    if (!parts[i]) continue;
    g_string_append_printf(o, " r:%s=\"", at[i]);
    put_attr(o, rel_types[i], parts[i]);
    g_string_append_c(o, '"');
  }
  g_string_append(o, "/></a:graphicData></a:graphic></p:graphicFrame>");
  return g_string_free(o, FALSE);
}

static void add_part(SlPres *p, SlSmart *s, const char *name, GBytes *b, const char *type) {
  sl_pres_add_media(p, name, b);
  if (type) g_hash_table_replace(p->part_types, g_strdup(name), g_strdup(type));
  g_ptr_array_add(s->owned, g_strdup(name));
}

static gboolean same_tree(const SmModel *a, const SmModel *b) {
  GArray *x = sm_outline(a), *y = sm_outline(b);
  gboolean ok = x->len == y->len;
  for (guint i = 0; ok && i < x->len; i++) {
    const SmLine *p = &g_array_index(x, SmLine, i), *q = &g_array_index(y, SmLine, i);
    ok = p->level == q->level && p->asst == q->asst && !strcmp(a->p[p->node].id, b->p[q->node].id);
  }
  g_array_unref(x);
  g_array_unref(y);
  return ok;
}

static char *scale_path(const char *path, double fx, double fy) {
  char **w = g_strsplit(path, " ", -1);
  GString *o = g_string_new(NULL);
  gboolean x = TRUE, ok = TRUE;
  for (int i = 0; w[i] && ok; i++) {
    if (!*w[i]) continue;
    if (o->len) g_string_append_c(o, ' ');
    if (g_ascii_isalpha(*w[i])) { ok = strchr("MLZ", *w[i]) && !w[i][1]; x = TRUE; g_string_append(o, w[i]); continue; }
    char b[G_ASCII_DTOSTR_BUF_SIZE];
    g_string_append(o, g_ascii_formatd(b, sizeof b, "%.4f", g_ascii_strtod(w[i], NULL) * (x ? fx : fy)));
    x = !x;
  }
  g_strfreev(w);
  return g_string_free(o, !ok);
}

static void keep_look(SmLayout *l, const SmLayout *was, const SlShape *sh) {
  const SlSmart *s = sh->smart;
  if (l->n != was->n || l->n_pres != was->n_pres || s->n_kids > sh->n_children) return;
  int *kid = g_new(int, l->n_pres + 1);
  for (int i = 0; i <= l->n_pres; i++) kid[i] = -1;
  for (int i = 0; i < s->n_kids; i++) if (s->kids[i].pres >= 0 && s->kids[i].pres < l->n_pres) kid[s->kids[i].pres] = i;
  gboolean ok = TRUE;
  for (int i = 0; i < l->n && ok; i++) {
    const SmShape *a = &l->shapes[i], *b = &was->shapes[i];
    ok = a->pres == b->pres && a->n_par == b->n_par && !a->path == !b->path && kid[a->pres] >= 0;
  }
  for (int i = 0; i < l->n && ok; i++) {
    SmShape *a = &l->shapes[i];
    const SmShape *b = &was->shapes[i];
    const SlShape *c = sh->children[kid[a->pres]];
    double w = MAX(0, c->w + a->w - b->w), h = MAX(0, c->h + a->h - b->h), x = c->x + a->x - b->x, y = c->y + a->y - b->y;
    double fx = a->w > 0.01 ? w / a->w : 1, fy = a->h > 0.01 ? h / a->h : 1;
    if (a->path) {
      char *q = scale_path(a->path, fx, fy);
      if (!q) continue;
      g_free(a->path);
      a->path = q;
    } else for (int k = 0; k < 8; k++) if (!isnan(c->adj[k]) && !isnan(a->adj[k]) && a->adj[k] == b->adj[k]) a->adj[k] = c->adj[k];
    a->tx[0] = x + (a->tx[0] - a->x) * fx;
    a->tx[1] = y + (a->tx[1] - a->y) * fy;
    a->tx[2] *= fx;
    a->tx[3] *= fy;
    a->x = x; a->y = y; a->w = w; a->h = h;
    for (int k = 0; a->text && b->text && c->text && k < a->text->n_paras && k < b->text->n_paras && k < c->text->n_paras; k++) {
      SlPara *q = &a->text->paras[k];
      const SlPara *o = &b->text->paras[k], *d = &c->text->paras[k];
      if (!q->n_runs || !o->n_runs || !d->n_runs || o->runs[0].size <= 0) continue;
      double f = d->runs[0].size / o->runs[0].size;
      for (int n = 0; n < q->n_runs; n++) if (q->runs[n].size > 0) q->runs[n].size = MAX(1, round(q->runs[n].size * f));
    }
  }
  g_free(kid);
}

static SlShape *make(SlPres *p, const SlSlide *slide, SmModel *m, SmDef *def, GBytes *const in[SM_PARTS], char *const old_parts[SM_PARTS], const char *nv, double x, double y, double w, double h, const SlShape *keep) {
  Ctx c = {p, slide, m->ns};
  SmLayout *l = sm_layout(m, def, MAX(w, 1), MAX(h, 1), p, text_cb, &c);
  if (!l || !l->complete) { sm_layout_free(l); return NULL; }
  if (keep) {
    SmModel *old = sm_model_copy(keep->smart->m);
    SmLayout *was = sm_layout(old, def, MAX(w, 1), MAX(h, 1), p, text_cb, &c);
    if (was) keep_look(l, was, keep);
    sm_layout_free(was);
    sm_model_unref(old);
  }
  if (!p->part_types) p->part_types = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  SlSmart tmp = {.owned = g_ptr_array_new_with_free_func(g_free)};
  guint32 tag = g_random_int();
  char *parts[SM_PARTS];
  for (int i = 0; i < SM_PARTS; i++) parts[i] = old_parts && old_parts[i] && i != SM_DATA && i != SM_DRAWING ? g_strdup(old_parts[i]) : g_strdup_printf("ppt/diagrams/od%08x-%s.xml", tag, stems[i]);
  SmLook look = {in[SM_COLORS], in[SM_STYLE], color_cb, &c};
  char *drawing = sm_drawing_xml(m, l, &look), *rel = g_strdup_printf("%s|%s|", rel_types[SM_DRAWING], parts[SM_DRAWING]), *data = sm_data_xml(m, l, sm_def_id(def), rel);
  g_free(rel);
  char *xml[SM_PARTS] = {data, NULL, NULL, NULL, drawing};
  for (int i = 0; i < SM_PARTS; i++) {
    GBytes *b;
    if (xml[i]) {
      char *rels = sm_take_rels(&xml[i]);
      if (rels) {
        char *rp = sl_part_rels(parts[i]);
        GBytes *rb = g_bytes_new_take(rels, strlen(rels));
        add_part(p, &tmp, rp, rb, NULL);
        g_bytes_unref(rb);
        g_free(rp);
      }
      b = g_bytes_new_take(xml[i], strlen(xml[i]));
    } else if ((old_parts && old_parts[i]) || !in[i]) continue;
    else b = g_bytes_ref(in[i]);
    add_part(p, &tmp, parts[i], b, ctypes[i]);
    g_bytes_unref(b);
  }
  if (!in[SM_STYLE]) g_clear_pointer(&parts[SM_STYLE], g_free);
  if (!in[SM_COLORS]) g_clear_pointer(&parts[SM_COLORS], g_free);
  char *fx = frame_xml(nv, parts, x, y, w, h);
  SlShape *sh = sl_pptx_parse_shape(p, slide, fx);
  g_free(fx);
  for (int i = 0; i < SM_PARTS; i++) g_free(parts[i]);
  if (sh && sh->smart) {
    SlSmart *s = sh->smart;
    s->owned = tmp.owned;
    s->media = g_hash_table_ref(p->media);
    s->types = g_hash_table_ref(p->part_types);
    for (int i = SM_LAYOUT; i <= SM_COLORS; i++) if (in[i] && !s->bytes[i]) s->bytes[i] = g_bytes_ref(in[i]);
    s->m = sm_model_parse(s->bytes[SM_DATA], s->data_rels);
    s->def = sm_def_ref(def);
    s->tried = s->m != NULL;
    if (s->m) {
      for (int i = 0; i < l->n_pres; i++) {
        SmPres *q = &l->pres[i];
        q->assoc = MAX(0, sm_find(s->m, m->p[q->assoc].id));
        for (int k = 0; k < q->n_of; k++) q->of[k] = MAX(0, sm_find(s->m, m->p[q->of[k]].id));
      }
      for (int i = 0; i < l->n; i++) for (int k = 0; k < l->shapes[i].n_par; k++) l->shapes[i].par_node[k] = MAX(0, sm_find(s->m, m->p[l->shapes[i].par_node[k]].id));
      take_kids(s, s->m, l);
    }
  } else {
    for (guint i = 0; i < tmp.owned->len; i++) { g_hash_table_remove(p->media, tmp.owned->pdata[i]); g_hash_table_remove(p->part_types, tmp.owned->pdata[i]); }
    g_ptr_array_unref(tmp.owned);
    g_clear_pointer(&sh, sl_shape_free);
  }
  sm_layout_free(l);
  return sh;
}

gboolean sl_smart_apply(SlPres *p, const SlSlide *slide, SlShape *sh, SmModel *m, const SmParts *pt) {
  if (!ready(p, slide, sh)) return FALSE;
  SlSmart *s = sl_smart_ref(sh->smart);
  GBytes *in[SM_PARTS] = {NULL, pt && pt->layout ? pt->layout : s->bytes[SM_LAYOUT], pt && pt->style ? pt->style : s->bytes[SM_STYLE], pt && pt->colors ? pt->colors : s->bytes[SM_COLORS], NULL};
  char *parts[SM_PARTS] = {NULL, pt && pt->layout ? NULL : s->parts[SM_LAYOUT], pt && pt->style ? NULL : s->parts[SM_STYLE], pt && pt->colors ? NULL : s->parts[SM_COLORS], NULL};
  SmDef *def = pt && pt->layout ? sm_def_parse(pt->layout) : sm_def_ref(s->def);
  gboolean keep = !pt && fabs(sh->w - sh->ch_w) < 0.5 && fabs(sh->h - sh->ch_h) < 0.5 && same_tree(s->m, m);
  SlShape *n = def ? make(p, slide, m, def, in, parts, s->nv, sh->x, sh->y, sh->w, sh->h, keep ? sh : NULL) : NULL;
  if (n) {
    for (guint i = 0; s->owned && i < s->owned->len; i++) {
      const char *o = s->owned->pdata[i];
      for (int k = SM_LAYOUT; k <= SM_COLORS; k++) if (parts[k] && !strcmp(parts[k], o)) {
        GBytes *b = g_hash_table_lookup(p->media, o);
        char *name = g_strdup_printf("ppt/diagrams/od%08x-%s.xml", g_random_int(), stems[k]), *xml = NULL;
        GRegex *re = NULL;
        if (b) {
          add_part(p, n->smart, name, b, ctypes[k]);
          char *q = g_regex_escape_string(o, -1), *e = g_strconcat("\\|", q, "\"", NULL), *to = g_strconcat("|", name, "\"", NULL);
          re = g_regex_new(e, 0, 0, NULL);
          xml = g_regex_replace_literal(re, n->xml, -1, 0, to, 0, NULL);
          g_free(n->xml);
          n->xml = xml;
          g_free(n->smart->parts[k]);
          n->smart->parts[k] = g_strdup(name);
          g_regex_unref(re);
          g_free(q); g_free(e); g_free(to);
        }
        g_free(name);
      }
    }
    n->id = sh->id;
    n->rot = sh->rot;
    n->flip_h = sh->flip_h;
    n->flip_v = sh->flip_v;
    SlShape t = *sh;
    *sh = *n;
    *n = t;
    sl_shape_free(n);
  }
  sm_def_unref(def);
  sl_smart_unref(s);
  return n != NULL;
}

SlShape *sl_smart_create(SlPres *p, const SlSlide *slide, const SmBuiltin *b, const SmColors *c, const GArray *lines, double x, double y, double w, double h) {
  char *lay = sm_builtin_layout(b), *col = sm_colors_xml(c ? c : &sm_colors[0]), *sty = sm_style_xml();
  GBytes *in[SM_PARTS] = {NULL, g_bytes_new_take(lay, strlen(lay)), g_bytes_new_take(sty, strlen(sty)), g_bytes_new_take(col, strlen(col)), NULL};
  SmDef *def = sm_def_parse(in[SM_LAYOUT]);
  SmModel *m = sm_model_new();
  sm_describe(m, b, c ? c : &sm_colors[0]);
  GArray *l = g_array_new(FALSE, TRUE, sizeof(SmLine));
  for (guint i = 0; i < lines->len; i++) { SmLine q = g_array_index(lines, SmLine, i); q.node = -1; g_array_append_val(l, q); }
  sm_set_outline(m, l);
  g_array_free(l, TRUE);
  char *name = g_markup_escape_text(_("Схема"), -1), *nv = g_strdup_printf("<p:nvGraphicFramePr><p:cNvPr id=\"2\" name=\"%s\"/><p:cNvGraphicFramePr/><p:nvPr/></p:nvGraphicFramePr>", name);
  SlShape *sh = def ? make(p, slide, m, def, in, NULL, nv, x, y, w, h, NULL) : NULL;
  g_free(name);
  g_free(nv);
  sm_model_unref(m);
  sm_def_unref(def);
  for (int i = 0; i < SM_PARTS; i++) if (in[i]) g_bytes_unref(in[i]);
  return sh;
}

void sm_describe(SmModel *m, const SmBuiltin *b, const SmColors *c) {
  if (b) { sm_set_prop(m, m->doc, "loTypeId", b->id); sm_set_prop(m, m->doc, "loCatId", b->cat); }
  if (c) { sm_set_prop(m, m->doc, "csTypeId", c->id); sm_set_prop(m, m->doc, "csCatId", c->cat); }
  char *q = sm_attr(m, m->doc, "qsTypeId");
  if (!q) { sm_set_prop(m, m->doc, "qsTypeId", SM_STYLE_ID); sm_set_prop(m, m->doc, "qsCatId", "simple"); }
  g_free(q);
}

static void dsp_to_p(xmlNodePtr n, xmlNsPtr p, int depth) {
  if (n->ns && !strcmp((const char *)n->ns->href, SM_NS_DSP)) xmlSetNs(n, p);
  if (depth < 200) for (xmlNodePtr c = n->children; c; c = c->next) if (c->type == XML_ELEMENT_NODE) dsp_to_p(c, p, depth + 1);
}

static void set_num(xmlNodePtr n, const char *attr, double v) {
  char b[32];
  g_snprintf(b, sizeof b, "%d", (int)CLAMP(v, -2e9, 2e9));
  xmlSetProp(n, BAD_CAST attr, BAD_CAST b);
}

static void area_to_insets(xmlNodePtr sp, const SlShape *c) {
  xmlNodePtr bp = od_xml_child(od_xml_child(sp, "txBody"), "bodyPr"), tx = od_xml_child(sp, "txXfrm");
  if (bp && c->text && c->has_tx_box) {
    SlShape g = *c;
    double b[4], t[4];
    g.has_tx_box = FALSE;
    sl_shape_text_box(&g, c->w, c->h, b);
    for (int i = 0; i < 4; i++) t[i] = c->tx_box[i] * (i % 2 ? c->h : c->w);
    double rot = c->text->rot;
    if (fabs(fmod(fabs(rot), 180) - 90) < 1) {
      double cx = t[0] + t[2] / 2, cy = t[1] + t[3] / 2, s = t[2];
      t[2] = t[3]; t[3] = s;
      t[0] = cx - t[2] / 2; t[1] = cy - t[3] / 2;
      xmlSetProp(bp, BAD_CAST "vert", BAD_CAST (fmod(rot + 720, 360) > 180 ? "vert270" : "vert"));
    } else if (fabs(rot) > 0.01) set_num(bp, "rot", rot * 60000);
    const float ins[4] = {c->text->ins_l, c->text->ins_t, c->text->ins_r, c->text->ins_b};
    double d[4] = {t[0] - b[0], t[1] - b[1], b[0] + b[2] - t[0] - t[2], b[1] + b[3] - t[1] - t[3]};
    static const char *const a[4] = {"lIns", "tIns", "rIns", "bIns"};
    for (int i = 0; i < 4; i++) set_num(bp, a[i], MAX(0, (ins[i] + d[i])) * SL_EMU_PER_PT);
  }
  if (tx) { xmlUnlinkNode(tx); xmlFreeNode(tx); }
}

static double get_num(xmlNodePtr n, const char *attr) {
  char *v = od_xml_attr(n, attr);
  double r = v ? g_ascii_strtod(v, NULL) : 0;
  g_free(v);
  return isfinite(r) ? r : 0;
}

static void to_slide(xmlNodePtr sp, const SlShape *sh) {
  xmlNodePtr x = od_xml_child(od_xml_child(sp, "spPr"), "xfrm"), off = od_xml_child(x, "off"), ext = od_xml_child(x, "ext");
  double fx = sh->ch_w > 0 ? sh->w / sh->ch_w : 1, fy = sh->ch_h > 0 ? sh->h / sh->ch_h : 1;
  if (!off || !ext) return;
  set_num(off, "x", (sh->x + (get_num(off, "x") / SL_EMU_PER_PT - sh->ch_x) * fx) * SL_EMU_PER_PT);
  set_num(off, "y", (sh->y + (get_num(off, "y") / SL_EMU_PER_PT - sh->ch_y) * fy) * SL_EMU_PER_PT);
  set_num(ext, "cx", get_num(ext, "cx") * fx);
  set_num(ext, "cy", get_num(ext, "cy") * fy);
}

GPtrArray *sl_smart_to_shapes(SlPres *p, const SlSlide *slide, const SlShape *sh) {
  GBytes *b = sl_smart_part(sh, SM_DRAWING);
  SlShape *made = NULL;
  if (!b && ready(p, slide, sh)) {
    made = sl_shape_copy(sh);
    if (!sl_smart_apply(p, slide, made, sh->smart->m, NULL)) { sl_shape_free(made); return NULL; }
    sh = made;
    b = sl_smart_part(sh, SM_DRAWING);
  }
  xmlDocPtr d = b ? od_xml_parse(b) : NULL;
  xmlNodePtr tree = d ? od_xml_find(xmlDocGetRootElement(d), "spTree") : NULL;
  if (!tree) { if (d) xmlFreeDoc(d); if (made) sl_shape_free(made); return NULL; }
  xmlNsPtr ns = xmlNewNs(xmlDocGetRootElement(d), BAD_CAST "http://schemas.openxmlformats.org/presentationml/2006/main", BAD_CAST "p");
  GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)sl_shape_free);
  int id = slide->next_id, k = 0;
  for (int i = 0; sh->smart && sh->smart->ids && i < (int)sh->smart->ids->len && !sh->smart->ids->pdata[i]; i++) k++;
  OD_XML_FOREACH(c, tree) {
    if (!od_xml_is(c, "sp")) continue;
    const SlShape *ch = k < sh->n_children ? sh->children[k++] : NULL;
    if (ch) area_to_insets(c, ch);
    to_slide(c, sh);
    xmlNodePtr nv = od_xml_child(c, "nvSpPr"), pr = od_xml_child(nv, "cNvPr");
    if (!nv || !pr) continue;
    set_num(pr, "id", id);
    char name[64];
    g_snprintf(name, sizeof name, "%s %d", _("Фигура"), id++);
    xmlSetProp(pr, BAD_CAST "name", BAD_CAST name);
    dsp_to_p(c, ns, 0);
    if (!od_xml_child(nv, "nvPr")) xmlNewTextChild(nv, ns, BAD_CAST "nvPr", NULL);
    xmlUnsetProp(c, BAD_CAST "modelId");
    char *s = sl_xml_node_string(c);
    SlShape *one = sl_pptx_parse_shape(p, slide, s);
    g_free(s);
    if (one) { one->id = id - 1; g_ptr_array_add(out, one); }
  }
  xmlFreeDoc(d);
  if (made) sl_shape_free(made);
  return out;
}

double sl_smart_text_size(SlPres *p, const SlSlide *slide, const SlShape *sh, const SmModel *m, int node) {
  if (!ready(p, slide, sh)) return 0;
  Ctx c = {p, slide, m->ns};
  SmModel *t = sm_model_copy(m);
  SmLayout *l = sm_layout(t, sh->smart->def, MAX(sh->w, 1), MAX(sh->h, 1), p, text_cb, &c);
  double r = 0;
  for (int i = 0; l && i < l->n && !r; i++)
    for (int k = 0; k < l->shapes[i].n_par && !r; k++)
      if (l->shapes[i].par_node[k] == node && l->shapes[i].text && k < l->shapes[i].text->n_paras) {
        const SlPara *q = &l->shapes[i].text->paras[k];
        r = q->n_runs ? q->runs[0].size : q->end_size;
      }
  sm_layout_free(l);
  sm_model_unref(t);
  return r;
}
