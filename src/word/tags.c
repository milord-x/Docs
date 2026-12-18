#include "word.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

static GQuark q_wtag;

void wp_init(WProps *p) {
  memset(p, 0, sizeof *p);
  p->b = p->i = p->strike = p->smallcaps = p->hidden = p->valign = -1;
  p->contextual = p->page_before = p->keep_next = p->keep_lines = p->widow = p->caps = p->dstrike = -1;
  p->ls = p->pos = WUNSET;
  p->jc = -1;
  p->ind_l = p->ind_r = p->ind_f = WUNSET;
  p->sb = p->sa = p->line = p->rule = WUNSET;
  p->num_id = p->ilvl = WUNSET;
}

void wp_merge(WProps *d, const WProps *s) {
#define M8(f) if (s->f >= 0) d->f = s->f
#define MI(f) if (s->f != WUNSET) d->f = s->f
#define MP(f) if (s->f) d->f = s->f
  M8(b); M8(i); M8(strike); M8(smallcaps); M8(hidden); M8(valign); M8(contextual); M8(page_before);
  MP(rcol); if (s->rev) d->rev |= s->rev;
  M8(keep_next); M8(keep_lines); M8(widow); M8(caps); M8(dstrike); MI(ls); MI(pos); MP(pbdr);
  MP(u); MP(font); MP(color); MP(bg); MP(pbg); MP(tabs);
  if (s->sz) d->sz = s->sz;
  if (s->jc >= 0) d->jc = s->jc;
  MI(ind_l); MI(ind_r); MI(ind_f); MI(sb); MI(sa); MI(line); MI(rule); MI(num_id); MI(ilvl);
#undef M8
#undef MI
#undef MP
}

const char *wcolor_highlight(const char *n) {
  static const char *map[][2] = {
    {"yellow", "FFFF00"}, {"green", "00FF00"}, {"cyan", "00FFFF"}, {"magenta", "FF00FF"},
    {"blue", "0000FF"}, {"red", "FF0000"}, {"darkBlue", "000080"}, {"darkCyan", "008080"},
    {"darkGreen", "008000"}, {"darkMagenta", "800080"}, {"darkRed", "800000"}, {"darkYellow", "808000"},
    {"darkGray", "808080"}, {"lightGray", "C0C0C0"}, {"black", "000000"}, {"white", "FFFFFF"},
  };
  for (guint i = 0; i < G_N_ELEMENTS(map); i++)
    if (!g_strcmp0(n, map[i][0])) return map[i][1];
  return NULL;
}

const char *wu_attr(const char *xml, const char *el, const char *attr, char *buf, int n) {
  if (!xml) return NULL;
  char open[64], key[64];
  g_snprintf(open, sizeof open, "<%s", el);
  g_snprintf(key, sizeof key, " %s=\"", attr);
  size_t ol = strlen(open);
  for (const char *p = xml; (p = strstr(p, open)); p += ol) {
    if (!strchr(" />", p[ol]) || !p[ol]) continue;
    const char *e = strchr(p, '>'), *v = strstr(p, key);
    if (!v || (e && v > e)) return NULL;
    v += strlen(key);
    int len = (int)strcspn(v, "\"");
    g_strlcpy(buf, v, MIN(n, len + 1));
    return buf;
  }
  return NULL;
}

static gboolean has_el(const char *xml, const char *el) {
  char open[64];
  g_snprintf(open, sizeof open, "<%s", el);
  size_t ol = strlen(open);
  for (const char *p = xml; (p = strstr(p, open)); p += ol) if (p[ol] && strchr(" />", p[ol])) return TRUE;
  return FALSE;
}

static gint8 onoff(const char *xml, const char *el) {
  char v[16];
  if (!has_el(xml, el)) return -1;
  if (!wu_attr(xml, el, "w:val", v, sizeof v)) return 1;
  return !(!strcmp(v, "0") || !strcmp(v, "false") || !strcmp(v, "off"));
}

void wt_parse_ppr_extra(const char *xml, WProps *p) {
  char *cut = g_strdup(xml), v[64];
  for (char *r; (r = strstr(cut, "<w:rPr"));) {
    char *e = strstr(r, "</w:rPr>");
    if (!e) { *r = 0; break; }
    memmove(r, e + 8, strlen(e + 8) + 1);
  }
  p->keep_next = onoff(cut, "w:keepNext");
  p->keep_lines = onoff(cut, "w:keepLines");
  p->widow = onoff(cut, "w:widowControl");
  p->contextual = onoff(cut, "w:contextualSpacing");
  p->page_before = onoff(cut, "w:pageBreakBefore");
  const char *b = strstr(cut, "<w:pBdr>"), *be = b ? strstr(b, "</w:pBdr>") : NULL;
  if (be) { char *x = g_strndup(b, be - b); p->pbdr = g_intern_string(x); g_free(x); }
  const char *shd = cut;
  if (be) shd = be;
  if (wu_attr(shd, "w:shd", "w:fill", v, sizeof v) && strlen(v) == 6) p->pbg = g_intern_string(v);
  p->tabs = wt_parse_tabs(cut);
  g_free(cut);
}

static void parse_rpr_extra(const char *xml, WProps *p) {
  char v[32];
  p->caps = onoff(xml, "w:caps");
  p->dstrike = onoff(xml, "w:dstrike");
  if (wu_attr(xml, "w:spacing", "w:val", v, sizeof v)) p->ls = atoi(v);
  if (wu_attr(xml, "w:position", "w:val", v, sizeof v)) p->pos = atoi(v);
}

GArray *wt_parse_tabs(const char *xml) {
  const char *p = xml ? strstr(xml, "<w:tabs>") : NULL;
  if (!p) return NULL;
  const char *end = strstr(p, "</w:tabs>");
  GArray *a = g_array_new(FALSE, TRUE, sizeof(WTab));
  while ((p = strstr(p + 1, "<w:tab ")) && (!end || p < end)) {
    const char *e = strchr(p, '>');
    WTab t = {0, 'l', 0, 0};
    const char *v = strstr(p, "w:val=\""), *pos = strstr(p, "w:pos=\"");
    if (pos && pos < e) t.pos = atoi(pos + 7);
    if (v && v < e) {
      v += 7;
      if (!strncmp(v, "right", 5) || !strncmp(v, "end", 3)) t.align = 'r';
      else if (!strncmp(v, "center", 6)) t.align = 'c';
      else if (!strncmp(v, "decimal", 7)) t.align = 'd';
      else if (!strncmp(v, "clear", 5) || !strncmp(v, "bar", 3)) t.clear = 1;
    }
    const char *ld = strstr(p, "w:leader=\"");
    if (ld && ld < e) t.leader = ld[10] == 'd' || ld[10] == 'm' ? '.' : ld[10] == 'h' ? '-' : ld[10] == 'u' ? '_' : 0;
    g_array_append_val(a, t);
  }
  if (!a->len) { g_array_unref(a); return NULL; }
  return a;
}

static gint tab_cmp(gconstpointer a, gconstpointer b) { return ((const WTab *)a)->pos - ((const WTab *)b)->pos; }

static GArray *merge_tabs(GArray *base, GArray *direct) {
  GArray *r = g_array_new(FALSE, TRUE, sizeof(WTab));
  for (guint i = 0; base && i < base->len; i++) {
    WTab t = g_array_index(base, WTab, i);
    gboolean cleared = FALSE;
    for (guint j = 0; j < direct->len; j++)
      if (g_array_index(direct, WTab, j).pos == t.pos) cleared = TRUE;
    if (!cleared && !t.clear) g_array_append_val(r, t);
  }
  for (guint j = 0; j < direct->len; j++)
    if (!g_array_index(direct, WTab, j).clear) g_array_append_val(r, g_array_index(direct, WTab, j));
  g_array_sort(r, tab_cmp);
  return r;
}

static void wtag_free(gpointer p) {
  WTag *t = p;
  g_free(t->key);
  g_free(t->s);
  g_free(t->raw);
  if (t->x) {
    if (t->x->tabs) g_array_unref(t->x->tabs);
    g_free(t->x);
  }
  if (t->merged) g_array_unref(t->merged);
  g_free(t);
}

WTag *wt_info(GtkTextTag *tag) { return tag ? g_object_get_qdata(G_OBJECT(tag), q_wtag) : NULL; }

GtkTextTagTable *wt_table(WDoc *d) {
  if (!d->ttab) {
    if (!q_wtag) q_wtag = g_quark_from_static_string("od-wtag");
    d->ttab = gtk_text_tag_table_new();
    d->tags = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  }
  return d->ttab;
}

static int kind_class(WKind k) {
  switch (k) {
  case WK_PSTYLE: return 0;
  case WK_NUM: return 1;
  case WK_RSTYLE: return 4;
  case WK_LINK: return 6;
  case WK_LABEL: case WK_PB: case WK_INVIS: case WK_RAWCH: return 7;
  case WK_WRAP: case WK_WRAPIN: return 6;
  case WK_INS: case WK_DEL: case WK_RCHG: case WK_PCHG: return 8;
  default: return WK_IS_PARA(k) ? 2 : 5;
  }
}

static GtkTextTag *lookup(WDoc *d, WKind k, const char *key, WTag **fresh) {
  wt_table(d);
  char small[128], *full = small;
  if (strlen(key) < 100) g_snprintf(small, sizeof small, "%d|%s", k, key);
  else full = g_strdup_printf("%d|%s", k, key);
  GtkTextTag *tag = g_hash_table_lookup(d->tags, full);
  *fresh = NULL;
  if (!tag) {
    tag = gtk_text_tag_new(NULL);
    WTag *t = g_new0(WTag, 1);
    t->kind = k;
    t->key = g_strdup(key);
    g_object_set_qdata_full(G_OBJECT(tag), q_wtag, t, wtag_free);
    gtk_text_tag_table_add(d->ttab, tag);
    g_object_unref(tag);
    int c = kind_class(k), below = 0;
    for (int i = 0; i <= c; i++) below += d->prio[i];
    d->prio[c]++;
    if (gtk_text_tag_get_priority(tag) != below) gtk_text_tag_set_priority(tag, below);
    g_hash_table_insert(d->tags, g_strdup(full), tag);
    *fresh = t;
  }
  if (full != small) g_free(full);
  return tag;
}

GtkTextTag *wt_bool(WDoc *d, WKind k, gboolean on) { return wt_int(d, k, on ? 1 : 0); }

GtkTextTag *wt_int(WDoc *d, WKind k, int v) {
  char key[32];
  g_snprintf(key, sizeof key, "%d", v);
  WTag *t;
  GtkTextTag *tag = lookup(d, k, key, &t);
  if (t) t->v[0] = v;
  return tag;
}

GtkTextTag *wt_str(WDoc *d, WKind k, const char *s) {
  WTag *t;
  GtkTextTag *tag = lookup(d, k, s ? s : "", &t);
  if (t) {
    t->s = g_strdup(s ? s : "");
    if (k >= WK_INS && k <= WK_PCHG) { t->who = wr_who(t->s); t->family = wr_color(d, t->s); d->has_rev = TRUE; }
    if (k == WK_PEXTRA || k == WK_REXTRA) {
      t->x = g_new(WProps, 1);
      wp_init(t->x);
      if (k == WK_PEXTRA) wt_parse_ppr_extra(t->s, t->x);
      else parse_rpr_extra(t->s, t->x);
    }
  }
  return tag;
}

GtkTextTag *wt_xml(WDoc *d, WKind k, int v, const char *s, const char *raw) {
  if (!raw) return s ? wt_str(d, k, s) : wt_int(d, k, v);
  char *key = g_strdup_printf("%d|%s|%s", v, s ? s : "", raw);
  WTag *t;
  GtkTextTag *tag = lookup(d, k, key, &t);
  if (t) { t->v[0] = v; t->s = g_strdup(s); t->raw = g_strdup(raw); }
  g_free(key);
  return tag;
}

GtkTextTag *wt_font(WDoc *d, const char *raw, const char *family) {
  WTag *t;
  GtkTextTag *tag = lookup(d, WK_FONT, raw, &t);
  if (t) { t->s = g_strdup(raw); t->family = family; }
  return tag;
}

GtkTextTag *wt_raw4(WDoc *d, WKind k, const int v[4], const char *raw) {
  char *key = g_strdup_printf("%d,%d,%d,%d%s", v[0], v[1], v[2], v[3], raw ? raw : "");
  WTag *t;
  GtkTextTag *tag = lookup(d, k, key, &t);
  if (t) { memcpy(t->v, v, sizeof t->v); t->s = g_strdup(raw); }
  g_free(key);
  return tag;
}

GtkTextTag *wt_ind(WDoc *d, int l, int r, int f) { return wt_raw4(d, WK_IND, (int[4]){l, r, f, 0}, NULL); }
GtkTextTag *wt_spacing(WDoc *d, int b, int a, int line, int rule) { return wt_raw4(d, WK_SPACING, (int[4]){b, a, line, rule}, NULL); }
GtkTextTag *wt_num(WDoc *d, int num_id, int ilvl) { return wt_raw4(d, WK_NUM, (int[4]){num_id, ilvl, 0, 0}, NULL); }
GtkTextTag *wt_block(WDoc *d, int ind, int jc) { return wt_raw4(d, WK_BLOCK, (int[4]){ind, jc, 0, 0}, NULL); }

GtkTextTag *wt_simple(WDoc *d, WKind k) {
  WTag *t;
  return lookup(d, k, "", &t);
}

void wt_context(WFlow *f) { f->d->tprops = f->cell && f->cell->ts ? &f->cell->ts->p : NULL; }

void wt_num_indent(WDoc *d, WProps *p, int num_id, int ilvl) {
  WNum *n = wn_get(d, num_id);
  if (ilvl == WUNSET) ilvl = 0;
  if (ilvl < 0 || ilvl > 8) return;
  if (n) { p->ind_l = n->abs->lvl[ilvl].ind_l; p->ind_f = -n->abs->lvl[ilvl].ind_hang; return; }
  n = num_id == 0 ? wn_get(d, p->num_id) : NULL;
  const WLvl *v = n ? &n->abs->lvl[p->ilvl == WUNSET ? 0 : CLAMP(p->ilvl, 0, 8)] : NULL;
  if (v && p->ind_l == v->ind_l && p->ind_f == -v->ind_hang) p->ind_l = p->ind_f = 0;
}

static void style_props(WDoc *d, const WStyle *s, WProps *o) {
  const WProps *t = s && s->type != WS_PARA ? NULL : d->tprops;
  if (!t) { wp_merge(o, s ? &s->eff : &d->defaults); return; }
  WProps e = d->defaults;
  wp_merge(&e, t);
  if (s) {
    WProps c = s->chain;
    const WProps *q = &d->defaults;
    if (c.sz == q->sz) c.sz = 0;
    if (c.font == q->font) c.font = NULL;
    if (c.color == q->color) c.color = NULL;
    if (c.sb == q->sb) c.sb = WUNSET;
    if (c.sa == q->sa) c.sa = WUNSET;
    if (c.line == q->line && c.rule == q->rule) c.line = c.rule = WUNSET;
    wp_merge(&e, &c);
  }
  wp_merge(o, &e);
}

static void fold_one(WDoc *d, WTag *t, WProps *o, const char **pstyle) {
  switch (t->kind) {
  case WK_PSTYLE: {
    WStyle *s = ws_get(d, t->s);
    if (s) style_props(d, s, o);
    if (pstyle) *pstyle = s ? s->id : NULL;
    break;
  }
  case WK_RSTYLE: {
    WStyle *s = ws_get(d, t->s);
    if (s) {
      WProps r = s->eff;
      r.jc = -1; r.ind_l = r.ind_r = r.ind_f = r.sb = r.sa = r.line = r.rule = WUNSET;
      wp_merge(o, &r);
    }
    break;
  }
  case WK_NUM: {
    wt_num_indent(d, o, t->v[0], t->v[1]);
    o->num_id = t->v[0]; o->ilvl = t->v[1];
    break;
  }
  case WK_JC: o->jc = t->v[0]; break;
  case WK_IND:
    if (t->v[0] != WUNSET) o->ind_l = t->v[0];
    if (t->v[1] != WUNSET) o->ind_r = t->v[1];
    if (t->v[2] != WUNSET) o->ind_f = t->v[2];
    break;
  case WK_SPACING:
    if (t->v[0] != WUNSET) o->sb = t->v[0];
    if (t->v[1] != WUNSET) o->sa = t->v[1];
    if (t->v[2] != WUNSET) { o->line = t->v[2]; o->rule = t->v[3] == WUNSET ? 0 : t->v[3]; }
    break;
  case WK_PEXTRA: {
    GArray *base = o->tabs;
    wp_merge(o, t->x);
    if (t->x->tabs) {
      if (!t->merged || t->merged_base != base) {
        if (t->merged) g_array_unref(t->merged);
        t->merged = merge_tabs(base, t->x->tabs);
        t->merged_base = base;
      }
      o->tabs = t->merged;
    }
    break;
  }
  case WK_REXTRA: wp_merge(o, t->x); break;
  case WK_BOLD: o->b = t->v[0]; break;
  case WK_ITALIC: o->i = t->v[0]; break;
  case WK_STRIKE: o->strike = t->v[0]; break;
  case WK_SMALLCAPS: o->smallcaps = t->v[0]; break;
  case WK_HIDDEN: o->hidden = t->v[0]; break;
  case WK_UNDERLINE: o->u = g_intern_string(t->s); break;
  case WK_COLOR: o->color = g_intern_string(t->s); break;
  case WK_HIGHLIGHT: o->bg = wcolor_highlight(t->s); break;
  case WK_SHADE: o->bg = g_intern_string(t->s); break;
  case WK_SIZE: o->sz = t->v[0]; break;
  case WK_FONT: o->font = t->family; break;
  case WK_VALIGN: o->valign = t->v[0]; break;
  case WK_INS: case WK_DEL: o->rev |= t->kind == WK_INS ? 1 : 2; o->rcol = t->family; break;
  case WK_RCHG: o->rev |= 4; break;
  default: break;
  }
}

void wt_fold(WDoc *d, GSList *tags, WProps *out, const char **pstyle) {
  wp_init(out);
  if (pstyle) *pstyle = NULL;
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t) fold_one(d, t, out, pstyle);
  }
}

void wt_run_props(WDoc *d, GSList *tags, WProps *out) {
  const char *ps = NULL;
  wt_fold(d, tags, out, &ps);
  if (ps) return;
  WStyle *s = ws_get(d, ws_default_para(d));
  WProps p;
  wp_init(&p);
  style_props(d, s, &p);
  wp_merge(&p, out);
  *out = p;
}

void wt_para_props(WDoc *d, GSList *tags, WProps *out) {
  wp_init(out);
  const char *ps = NULL;
  gboolean has_style = FALSE;
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t && t->kind == WK_PSTYLE) has_style = TRUE;
  }
  if (!has_style) {
    WStyle *s = ws_get(d, ws_default_para(d));
    style_props(d, s, out);
  }
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t && (WK_IS_PARA(t->kind))) fold_one(d, t, out, &ps);
  }
}
