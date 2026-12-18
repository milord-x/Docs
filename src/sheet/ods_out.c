#include "ods_out.h"
#include "newchart.h"
#include "objects.h"
#include "../chart/chart.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <string.h>
#include <stdlib.h>

void out_len(GString *o, double px) {
  char b[32];
  g_string_append(o, g_ascii_formatd(b, sizeof b, "%.4f", px * 2.54 / 96));
  g_string_append(o, "cm");
}

static gboolean shift_hook(xmlNodePtr n, xmlAttrPtr a, const char *val, char **out, gpointer data) {
  static const char *const lists[] = {
    "cell-range-address", "base-cell-address", "target-range-address", "end-cell-address", "condition-source-range-address",
    "source-cell-range-addresses", "target-cell-address", "buttons", "linked-cell", "source-cell-range", "print-ranges",
    "cell-address", "data-range", "notify-on-update-of-ranges", "values-cell-range-address", "label-cell-address",
    "source-range-address", "label-cell-range-address", "data-cell-range-address", "criteria-range", "range-address"};
  static const char *const droppable[] = {"end-cell-address", "values-cell-range-address", "label-cell-address", "print-ranges",
    "notify-on-update-of-ranges", "linked-cell", "source-cell-range"};
  Out *x = data;
  const char *k = (const char *)a->name;
  if (!strcmp(k, "formula") || !strcmp(k, "expression") || !strcmp(k, "condition") ||
      (!strcmp(k, "value") && a->ns && !strcmp((const char *)a->ns->href, NS_CALCEXT))) {
    if (strchr(val, '[')) *out = ods_formula_shift(&x->sx, val, x->home);
    return TRUE;
  }
  if (!strcmp(k, "href") && *val == '#' && strpbrk(val, ".!")) {
    char *in = g_strdup(val + 1), *bang = strrchr(in, '!');
    if (bang) *bang = '.';
    char *t = ods_addr_shift(&x->sx, in, x->home), *dot = t && bang ? strrchr(t, '.') : NULL;
    if (dot) *dot = '!';
    if (t) *out = g_strconcat("#", t, NULL);
    g_free(t);
    g_free(in);
    return TRUE;
  }
  for (guint i = 0; i < G_N_ELEMENTS(lists); i++) {
    if (strcmp(k, lists[i])) continue;
    *out = ods_addr_shift(&x->sx, val, x->home);
    if (*out || !*val) return TRUE;
    for (guint j = 0; j < G_N_ELEMENTS(droppable); j++) if (!strcmp(k, droppable[j])) return FALSE;
    return !(!strcmp(k, "cell-range-address") && n->ns && strstr((const char *)n->ns->href, ":chart:"));
  }
  return TRUE;
}

OdsAttrHook out_hook(Out *x) { return x->moved ? shift_hook : NULL; }

xmlNodePtr out_parse(Out *x, const char *xml, xmlDocPtr *doc) {
  char *s = g_strconcat(x->root_tag, xml, "</office:document-content>", NULL);
  GBytes *b = g_bytes_new_take(s, strlen(s));
  *doc = od_xml_parse(b);
  g_bytes_unref(b);
  return *doc ? od_xml_child(xmlDocGetRootElement(*doc), NULL) : NULL;
}

gboolean out_abs_range(const char *f, char **sheet, ShRange *r) {
  if (*f == '=') f++;
  const char *bang = strrchr(f, '!');
  if (!bang || bang == f || !bang[1] || strpbrk(bang + 1, "(),;+-*/&\" #[")) return FALSE;
  for (const char *p = bang + 1; *p; p++) if (!g_ascii_isalnum(*p) && *p != '$' && *p != ':') return FALSE;
  GString *t = g_string_new(NULL);
  for (const char *p = bang + 1; *p; p++) if (*p != '$') g_string_append_c(t, *p);
  gboolean ok = sh_parse_range(t->str, r);
  int dollars = 0, parts = strchr(bang, ':') ? 2 : 1;
  for (const char *p = bang; *p; p++) if (*p == '$') dollars++;
  if (dollars != 2 * parts) ok = FALSE;
  g_string_free(t, TRUE);
  char *s = g_strndup(f, bang - f);
  if (ok && *s == '\'') {
    gsize n = strlen(s);
    if (n < 3 || s[n - 1] != '\'') ok = FALSE;
    else {
      GString *u = g_string_new(NULL);
      for (gsize i = 1; i + 1 < n; i++) { if (s[i] == '\'') i++; g_string_append_c(u, s[i]); }
      g_free(s);
      s = g_string_free(u, FALSE);
    }
  } else if (ok && strpbrk(s, "(),;+-*/&\" '![")) ok = FALSE;
  if (!ok) { g_free(s); return FALSE; }
  *sheet = s;
  return TRUE;
}

enum { G_MAIN, G_PARA, G_TEXT, G_N };

typedef struct {
  const char *family, *group[G_N];
  GString *attrs;
  char *parent, *data;
  GPtrArray *props[G_N];
  GString *kids[G_N], *maps;
} St;

static St *st_new(const char *family, const char *main) {
  St *s = g_new0(St, 1);
  s->family = family;
  s->group[G_MAIN] = main;
  s->group[G_PARA] = "paragraph-properties";
  s->group[G_TEXT] = "text-properties";
  s->attrs = g_string_new(NULL);
  s->maps = g_string_new(NULL);
  for (int i = 0; i < G_N; i++) { s->props[i] = g_ptr_array_new_with_free_func(g_free); s->kids[i] = g_string_new(NULL); }
  return s;
}

static void st_free(St *s) {
  for (int i = 0; i < G_N; i++) { g_ptr_array_unref(s->props[i]); g_string_free(s->kids[i], TRUE); }
  g_string_free(s->attrs, TRUE);
  g_string_free(s->maps, TRUE);
  g_free(s->parent); g_free(s->data);
  g_free(s);
}

static void st_set(St *s, int g, const char *name, const char *v) {
  GPtrArray *a = s->props[g];
  for (guint i = 0; i + 1 < a->len; i += 2) {
    if (strcmp(a->pdata[i], name)) continue;
    if (v) { g_free(a->pdata[i + 1]); a->pdata[i + 1] = g_strdup(v); }
    else g_ptr_array_remove_range(a, i, 2);
    return;
  }
  if (!v) return;
  g_ptr_array_add(a, g_strdup(name));
  g_ptr_array_add(a, g_strdup(v));
}

static void st_set_px(St *s, int g, const char *name, double px) {
  GString *t = g_string_new(NULL);
  out_len(t, px);
  st_set(s, g, name, t->str);
  g_string_free(t, TRUE);
}

static char *qname(const xmlNs *ns, const xmlChar *name) {
  return ns && ns->prefix ? g_strdup_printf("%s:%s", (const char *)ns->prefix, (const char *)name) : g_strdup((const char *)name);
}

static void st_load(Out *x, St *s, xmlNodePtr n) {
  for (xmlAttrPtr a = n->properties; a; a = a->next) {
    const char *k = (const char *)a->name;
    xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
    const char *val = v ? (const char *)v : "";
    if (!strcmp(k, "parent-style-name")) { g_free(s->parent); s->parent = g_strdup(val); }
    else if (!strcmp(k, "data-style-name")) { g_free(s->data); s->data = g_strdup(val); }
    else if (strcmp(k, "name") && strcmp(k, "family") && strcmp(k, "display-name")) {
      char *q = qname(a->ns, a->name);
      g_string_append_printf(s->attrs, " %s=\"", q);
      ods_esc(s->attrs, val);
      g_string_append_c(s->attrs, '"');
      g_free(q);
    }
    xmlFree(v);
  }
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, "map")) { OUT_DUMP(x, s->maps, c); continue; }
    for (int g = 0; g < G_N; g++) {
      if (!od_xml_is(c, s->group[g])) continue;
      for (xmlAttrPtr a = c->properties; a; a = a->next) {
        xmlChar *v = xmlNodeListGetString(c->doc, a->children, 1);
        char *q = qname(a->ns, a->name);
        st_set(s, g, q, v ? (const char *)v : "");
        g_free(q);
        xmlFree(v);
      }
      OD_XML_FOREACH(k, c) ods_dump(s->kids[g], k, NULL, NULL);
    }
  }
}

static void st_write(St *s, GString *o, const char *name, const char *display) {
  g_string_append_printf(o, "<style:style style:name=\"%s\"", name);
  if (display) g_string_append_printf(o, " style:display-name=\"%s\"", display);
  g_string_append_printf(o, " style:family=\"%s\"", s->family);
  if (s->parent) { g_string_append(o, " style:parent-style-name=\""); ods_esc(o, s->parent); g_string_append_c(o, '"'); }
  if (s->data) { g_string_append(o, " style:data-style-name=\""); ods_esc(o, s->data); g_string_append_c(o, '"'); }
  g_string_append_printf(o, "%s>", s->attrs->str);
  for (int g = 0; g < G_N; g++) {
    if (!s->props[g]->len && !s->kids[g]->len) continue;
    g_string_append_printf(o, "<style:%s", s->group[g]);
    for (guint i = 0; i + 1 < s->props[g]->len; i += 2) {
      g_string_append_printf(o, " %s=\"", (char *)s->props[g]->pdata[i]);
      ods_esc(o, s->props[g]->pdata[i + 1]);
      g_string_append_c(o, '"');
    }
    if (s->kids[g]->len) g_string_append_printf(o, ">%s</style:%s>", s->kids[g]->str, s->group[g]);
    else g_string_append(o, "/>");
  }
  g_string_append_printf(o, "%s</style:style>", s->maps->str);
}

static xmlNodePtr orig_node(Out *x, char family, const char *name) {
  if (!name || !x->nodes) return NULL;
  char *k = g_strdup_printf("%c:%s", family, name);
  xmlNodePtr n = g_hash_table_lookup(x->nodes, k);
  g_free(k);
  return n;
}

static const char *st_done(Out *x, St *s, const char *key, const char *stem) {
  char *name = g_strdup_printf("%s%s%d", x->prefix, stem, ++x->n_style);
  st_write(s, x->autos, name, NULL);
  st_free(s);
  g_hash_table_insert(x->made, g_strdup(key), name);
  return name;
}

static const char *data_style(Out *x, const char *code, gboolean common) {
  char *key = g_strdup_printf("%c|%s", common ? 'D' : 'd', code ? code : "General");
  const char *name = g_hash_table_lookup(x->made, key);
  if (!name) {
    char *n = g_strdup_printf("%s%s%d", x->prefix, common ? "CN" : "N", ++x->n_style);
    ods_numfmt_out(common ? x->commons : x->data, n, code ? code : "General");
    g_hash_table_insert(x->made, g_strdup(key), n);
    name = n;
  }
  g_free(key);
  return name;
}

static void hex(char b[8], guint32 c) { g_snprintf(b, 8, "#%06x", c & 0xFFFFFF); }

static const char *border_css(char b[48], guint8 k, guint32 color) {
  static const char *const w[] = {"", "0.74pt solid", "1.76pt solid", "2.49pt solid", "0.74pt dashed", "0.74pt dotted", "2.49pt double", "0.06pt dotted"};
  if (!k || k >= G_N_ELEMENTS(w)) return "none";
  g_snprintf(b, 48, "%s #%06x", w[k], color & 0xFFFFFF);
  return b;
}

static void put_borders(St *s, const guint8 *b, const guint32 *c) {
  static const char *const side[4] = {"left", "top", "right", "bottom"};
  char t[48], n[48];
  st_set(s, G_MAIN, "fo:border", NULL);
  st_set(s, G_MAIN, "style:border-line-width", NULL);
  for (int i = 0; i < 4; i++) {
    g_snprintf(n, sizeof n, "fo:border-%s", side[i]);
    st_set(s, G_MAIN, n, border_css(t, b[i], c[i]));
    g_snprintf(n, sizeof n, "style:border-line-width-%s", side[i]);
    st_set(s, G_MAIN, n, b[i] == SH_B_DOUBLE ? "0.74pt 1pt 0.74pt" : NULL);
  }
}

static void put_weight(St *s, int g, gboolean v) {
  static const char *const n[] = {"fo:font-weight", "style:font-weight-asian", "style:font-weight-complex"};
  for (int i = 0; i < 3; i++) st_set(s, g, n[i], v ? "bold" : "normal");
}
static void put_italic(St *s, int g, gboolean v) {
  static const char *const n[] = {"fo:font-style", "style:font-style-asian", "style:font-style-complex"};
  for (int i = 0; i < 3; i++) st_set(s, g, n[i], v ? "italic" : "normal");
}
static void put_underline(St *s, int g, gboolean v) {
  st_set(s, g, "style:text-underline-style", v ? "solid" : "none");
  st_set(s, g, "style:text-underline-type", NULL);
  st_set(s, g, "style:text-underline-width", v ? "auto" : NULL);
  st_set(s, g, "style:text-underline-color", v ? "font-color" : NULL);
}
static void put_strike(St *s, int g, gboolean v) {
  st_set(s, g, "style:text-line-through-style", v ? "solid" : "none");
  st_set(s, g, "style:text-line-through-type", v ? "single" : NULL);
}
static void put_color(St *s, int g, guint32 c) {
  char h[8];
  hex(h, c);
  st_set(s, g, "fo:color", c ? h : NULL);
  st_set(s, g, "style:use-window-font-color", c ? NULL : "true");
}
static void put_size(St *s, int g, float pt) {
  char b[24];
  static const char *const n[] = {"fo:font-size", "style:font-size-asian", "style:font-size-complex"};
  g_ascii_formatd(b, sizeof b - 2, "%.4g", pt);
  strcat(b, "pt");
  for (int i = 0; i < 3; i++) st_set(s, g, n[i], b);
}
static void put_font(St *s, int g, const char *f) {
  st_set(s, g, "style:font-name", NULL);
  st_set(s, g, "style:font-family-generic", NULL);
  st_set(s, g, "style:font-pitch", NULL);
  st_set(s, g, "style:font-charset", NULL);
  st_set(s, g, "style:font-style-name", NULL);
  char *q = strpbrk(f, " ,'") ? g_strdup_printf("'%s'", f) : g_strdup(f);
  if (strchr(f, '\'')) { g_free(q); q = g_strdup_printf("\"%s\"", f); }
  st_set(s, g, "fo:font-family", q);
  g_free(q);
}

static gboolean str0(const char *a, const char *b) { return !g_strcmp0(a && *a ? a : NULL, b && *b ? b : NULL); }

static void st_diff(Out *x, St *s, const ShStyle *a, const ShStyle *b) {
  char h[8];
  if (a->fill != b->fill) {
    hex(h, b->fill);
    st_set(s, G_MAIN, "fo:background-color", b->fill ? h : "transparent");
    g_string_truncate(s->kids[G_MAIN], 0);
  }
  if (memcmp(a->border, b->border, 4) || memcmp(a->bcolor, b->bcolor, sizeof a->bcolor)) put_borders(s, b->border, b->bcolor);
  if (a->valign != b->valign)
    st_set(s, G_MAIN, "style:vertical-align", b->valign == SH_VA_TOP ? "top" : b->valign == SH_VA_CENTER ? "middle" : "bottom");
  if (a->wrap != b->wrap) st_set(s, G_MAIN, "fo:wrap-option", b->wrap ? "wrap" : "no-wrap");
  if (a->rotation != b->rotation) {
    char t[16];
    int r = b->rotation;
    g_snprintf(t, sizeof t, "%d", r > 0 && r <= 90 ? r : r > 90 && r <= 180 ? 450 - r : 0);
    st_set(s, G_MAIN, "style:rotation-angle", t);
    if (r == 255 || a->rotation == 255) st_set(s, G_MAIN, "style:direction", r == 255 ? "ttb" : "ltr");
  }
  if (a->halign != b->halign) {
    static const char *const al[] = {NULL, "start", "center", "end", "start", "justify", "center"};
    int k = b->halign < G_N_ELEMENTS(al) ? b->halign : 0;
    st_set(s, G_MAIN, "style:text-align-source", k ? "fix" : "value-type");
    st_set(s, G_MAIN, "style:repeat-content", k == SH_HA_FILL ? "true" : "false");
    st_set(s, G_PARA, "fo:text-align", al[k]);
  }
  if (a->indent != b->indent) st_set_px(s, G_PARA, "fo:margin-left", b->indent * 10 / 0.75);
  if (!a->bold != !b->bold) put_weight(s, G_TEXT, b->bold);
  if (!a->italic != !b->italic) put_italic(s, G_TEXT, b->italic);
  if (!a->underline != !b->underline) put_underline(s, G_TEXT, b->underline);
  if (!a->strike != !b->strike) put_strike(s, G_TEXT, b->strike);
  if (a->color != b->color) put_color(s, G_TEXT, b->color);
  if (a->size != b->size) put_size(s, G_TEXT, b->size > 0 ? b->size : x->book->def_size);
  if (!str0(a->font, b->font)) put_font(s, G_TEXT, b->font ? b->font : x->book->def_font ? x->book->def_font : SH_DEF_FONT);
  if (!str0(a->numfmt, b->numfmt)) { g_free(s->data); s->data = g_strdup(data_style(x, b->numfmt, FALSE)); }
}

void out_default_style(Out *x) {
  ShStyle plain;
  sh_style_init(&plain);
  St *s = st_new("table-cell", "table-cell-properties");
  st_diff(x, s, &plain, sh_book_get_style(x->book, 0));
  if (s->data) { g_free(s->data); s->data = g_strdup(data_style(x, sh_book_get_style(x->book, 0)->numfmt, TRUE)); }
  st_write(s, x->commons, "Default", NULL);
  st_free(s);
  g_string_truncate(x->data, 0);
  g_hash_table_remove_all(x->made);
}

const char *out_cell_style(Out *x, guint32 id, const char *orig) {
  if (id >= x->book->styles->len) id = 0;
  guint32 oid = 0;
  gboolean maps = FALSE;
  if (orig && (!x->keep || !ods_keep_style(x->keep, orig, &oid, &maps))) orig = NULL;
  if (orig && oid == id) return orig;
  if (!orig && x->keep && id < x->keep->style_names->len && x->keep->style_names->pdata[id]) {
    const char *n = x->keep->style_names->pdata[id];
    if (ods_keep_style(x->keep, n, &oid, &maps) && !maps) return n;
  }
  if (!orig && !id && x->has_default) return "Default";
  char *key = g_strdup_printf("ce|%u|%s", id, orig ? orig : "");
  const char *name = g_hash_table_lookup(x->made, key);
  if (!name) {
    St *s = st_new("table-cell", "table-cell-properties");
    xmlNodePtr n = orig_node(x, 'c', orig);
    if (n) st_load(x, s, n);
    else s->parent = g_strdup(orig ? orig : x->has_default ? "Default" : NULL);
    const ShStyle *a = x->old ? sh_book_get_style(x->old, orig ? oid : 0) : sh_book_get_style(x->book, 0);
    st_diff(x, s, a, sh_book_get_style(x->book, id));
    name = st_done(x, s, key, "ce");
  }
  g_free(key);
  return name;
}

const char *out_len_style(Out *x, gboolean row, const char *orig, float px, gboolean optimal) {
  char *key = g_strdup_printf("%s|%ld|%d|%s", row ? "ro" : "co", lround(px * 100), optimal, orig ? orig : "");
  const char *name = g_hash_table_lookup(x->made, key);
  if (!name) {
    St *s = st_new(row ? "table-row" : "table-column", row ? "table-row-properties" : "table-column-properties");
    xmlNodePtr n = orig_node(x, row ? 'r' : 'k', orig);
    if (n) st_load(x, s, n);
    else st_set(s, G_MAIN, "fo:break-before", "auto");
    st_set_px(s, G_MAIN, row ? "style:row-height" : "style:column-width", px);
    if (row) st_set(s, G_MAIN, "style:use-optimal-row-height", optimal ? "true" : "false");
    else st_set(s, G_MAIN, "style:use-optimal-column-width", NULL);
    name = st_done(x, s, key, row ? "ro" : "co");
  }
  g_free(key);
  return name;
}

const char *out_table_master(Out *x, const char *orig) {
  xmlNodePtr n = orig_node(x, 't', orig);
  return n ? ods_attr(n, "master-page-name") : NULL;
}

const char *out_table_style(Out *x, const char *orig, gboolean hidden, guint32 tab, const char *master) {
  char *key = g_strdup_printf("ta|%d|%x|%s|%s", hidden, tab, orig ? orig : "", master ? master : ""), h[8];
  const char *name = g_hash_table_lookup(x->made, key);
  if (!name) {
    St *s = st_new("table", "table-properties");
    xmlNodePtr n = orig_node(x, 't', orig);
    if (n) st_load(x, s, n);
    else if (!x->old && !master) g_string_append(s->attrs, " style:master-page-name=\"Default\"");
    if (master) {
      GRegex *re = g_regex_new(" [A-Za-z0-9_]+:master-page-name=\"[^\"]*\"", 0, 0, NULL);
      char *t = g_regex_replace_literal(re, s->attrs->str, -1, 0, "", 0, NULL);
      g_string_assign(s->attrs, t);
      g_free(t);
      g_regex_unref(re);
      g_string_append(s->attrs, " style:master-page-name=\"");
      ods_esc(s->attrs, master);
      g_string_append_c(s->attrs, '"');
    }
    st_set(s, G_MAIN, "table:display", hidden ? "false" : "true");
    st_set(s, G_MAIN, "tableooo:tab-color", NULL);
    hex(h, tab);
    st_set(s, G_MAIN, "table:tab-color", tab ? h : NULL);
    name = st_done(x, s, key, "ta");
  }
  g_free(key);
  return name;
}

static void run_props(St *s, const ShRun *r) {
  put_weight(s, G_TEXT, r->bold);
  put_italic(s, G_TEXT, r->italic);
  put_underline(s, G_TEXT, r->underline);
  put_strike(s, G_TEXT, r->strike);
  put_color(s, G_TEXT, r->color);
  if (r->size > 0) put_size(s, G_TEXT, r->size);
  if (r->font) put_font(s, G_TEXT, r->font);
  if (r->script) st_set(s, G_TEXT, "style:text-position", r->script > 0 ? "super 58%" : "sub 58%");
}

static const char *run_style(Out *x, const ShRun *r) {
  char *key = g_strdup_printf("T|%d%d%d%d%d|%g|%x|%s", !!r->bold, !!r->italic, !!r->underline, !!r->strike, r->script, r->size, r->color, r->font ? r->font : "");
  const char *name = g_hash_table_lookup(x->made, key);
  if (!name) {
    St *s = st_new("text", "-");
    run_props(s, r);
    name = st_done(x, s, key, "T");
  }
  g_free(key);
  return name;
}

typedef struct { GString *o; gboolean ws; } Txt;

static void txt(Txt *t, const char *s, const char *e, gboolean last) {
  while (s < e) {
    if (*s == ' ') {
      int k = 0;
      while (s < e && *s == ' ') { k++; s++; }
      if (!t->ws && !(last && s == e)) { g_string_append_c(t->o, ' '); k--; }
      if (k == 1) g_string_append(t->o, "<text:s/>");
      else if (k) g_string_append_printf(t->o, "<text:s text:c=\"%d\"/>", k);
      t->ws = TRUE;
    } else if (*s == '\t') { g_string_append(t->o, "<text:tab/>"); t->ws = TRUE; s++; }
    else if (*s == '\r') s++;
    else {
      const char *q = s;
      while (q < e && *q != ' ' && *q != '\t' && *q != '\r') q++;
      char *part = g_strndup(s, q - s);
      ods_esc(t->o, part);
      g_free(part);
      t->ws = FALSE;
      s = q;
    }
  }
}

void out_text(Out *x, GString *o, const char *text, const ShRich *rich, const char *href) {
  const char *p = text ? text : "";
  guint run = 0;
  for (;;) {
    const char *e = strchr(p, '\n');
    if (!e) e = p + strlen(p);
    Txt t = {o, TRUE};
    g_string_append(o, "<text:p>");
    gboolean link = href && (e > p || !text || !*text);
    if (link) { g_string_append(o, "<text:a xlink:href=\""); ods_esc(o, href); g_string_append(o, "\" xlink:type=\"simple\">"); }
    const char *s = p;
    while (s < e) {
      const ShRun *r = NULL;
      const char *q = e;
      if (rich) {
        guint at = s - text;
        while (run < rich->n && rich->runs[run].start + rich->runs[run].len <= at) run++;
        if (run < rich->n) {
          r = &rich->runs[run];
          if (r->start > at) { q = MIN(e, text + r->start); r = NULL; }
          else q = MIN(e, text + r->start + r->len);
        }
      }
      const char *st = r && !r->plain ? run_style(x, r) : NULL;
      if (st) g_string_append_printf(o, "<text:span text:style-name=\"%s\">", st);
      txt(&t, s, q, q == e);
      if (st) g_string_append(o, "</text:span>");
      s = q;
    }
    if (link) g_string_append(o, "</text:a>");
    g_string_append(o, "</text:p>");
    if (!*e) break;
    p = e + 1;
  }
}

char *out_href(ShBook *book, const ShLink *l) {
  const char *inner = l->location;
  if (l->url && *l->url == '#' && strchr(l->url, '!')) inner = l->url + 1;
  else if (l->url && *l->url) {
    GString *g = g_string_new(NULL);
    char *scheme = g_uri_parse_scheme(l->url);
    if (!scheme && *l->url != '/' && *l->url != '#') g_string_append(g, "../");
    g_free(scheme);
    for (const char *p = l->url; *p; p++) {
      if (*p == ' ') g_string_append(g, "%20");
      else if (*p == '\\') g_string_append_c(g, '/');
      else g_string_append_c(g, *p);
    }
    if (l->location && *l->location && !strchr(l->url, '#')) { g_string_append_c(g, '#'); g_string_append(g, l->location); }
    return g_string_free(g, FALSE);
  }
  if (!inner || !*inner) return NULL;
  const char *bang = strrchr(inner, '!');
  GString *g = g_string_new("#");
  if (bang) {
    g_string_append_len(g, inner, bang - inner);
    g_string_append_c(g, '.');
    for (const char *p = bang + 1; *p; p++) if (*p != '$') g_string_append_c(g, *p);
  } else g_string_append(g, inner);
  return g_string_free(g, FALSE);
}

void out_note(Out *x, GString *o, const ShNote *n) {
  g_string_append(o, "<office:annotation>");
  if (n->author) { g_string_append(o, "<dc:creator>"); ods_esc(o, n->author); g_string_append(o, "</dc:creator>"); }
  out_text(x, o, n->text, NULL, NULL);
  g_string_append(o, "</office:annotation>");
}

static void num_attr(GString *o, const char *name, double v) {
  g_string_append_printf(o, " %s=\"", name);
  ods_num(o, v);
  g_string_append_c(o, '"');
}

static void put_seconds(GString *o, double sec) {
  char b[32], *z;
  g_ascii_formatd(b, sizeof b, "%012.9f", sec);
  for (z = b + strlen(b) - 1; *z == '0'; z--) *z = 0;
  if (*z == '.') *z = 0;
  g_string_append(o, b);
}

static void split_days(double v, double *days, double *sec) {
  *days = floor(v);
  *sec = round((v - *days) * 86400 * 1e6) / 1e6;
  if (*sec >= 86400) { *days += 1; *sec = 0; }
}

void out_value_attrs(Out *x, GString *o, const ShCell *c, gboolean formula) {
  const char *t = "float";
  if (!c || c->type == SH_EMPTY) return;
  if (c->type == SH_BOOL) {
    g_string_append_printf(o, " office:value-type=\"boolean\" office:boolean-value=\"%s\"", c->v.num ? "true" : "false");
    t = "boolean";
  } else if (c->type == SH_NUM) {
    const char *code = sh_book_get_style(x->book, c->style)->numfmt;
    double v = isfinite(c->v.num) ? c->v.num : 0, d, s;
    OdsValueKind k = ods_numfmt_kind(code);
    if (k == ODS_V_DATE && (v < -600000 || v > 2900000)) k = ODS_V_FLOAT;
    if (k == ODS_V_TIME && fabs(v) > 1e6) k = ODS_V_FLOAT;
    if (k == ODS_V_DATE) {
      GDate g;
      split_days(v, &d, &s);
      g_date_clear(&g, 1);
      if (x->book->date1904) g_date_set_dmy(&g, 1, 1, 1904);
      else g_date_set_dmy(&g, 30, 12, 1899);
      if (d >= 0) g_date_add_days(&g, (guint)d); else g_date_subtract_days(&g, (guint)-d);
      g_string_append_printf(o, " office:value-type=\"date\" office:date-value=\"%04d-%02d-%02d", g_date_get_year(&g), g_date_get_month(&g), g_date_get_day(&g));
      if (s > 0) {
        int m = (int)(s / 60);
        g_string_append_printf(o, "T%02d:%02d:", m / 60, m % 60);
        put_seconds(o, s - m * 60.0);
      }
      g_string_append_c(o, '"');
      t = "date";
    } else if (k == ODS_V_TIME) {
      split_days(fabs(v), &d, &s);
      int m = (int)(s / 60);
      g_string_append_printf(o, " office:value-type=\"time\" office:time-value=\"%sPT%02dH%02dM", v < 0 ? "-" : "", (int)d * 24 + m / 60, m % 60);
      put_seconds(o, s - m * 60.0);
      g_string_append(o, "S\"");
      t = "time";
    } else {
      t = k == ODS_V_PERCENT ? "percentage" : k == ODS_V_CURRENCY ? "currency" : "float";
      g_string_append_printf(o, " office:value-type=\"%s\"", t);
      const char *cur = k == ODS_V_CURRENCY ? ods_numfmt_currency(code) : NULL;
      if (cur) g_string_append_printf(o, " office:currency=\"%s\"", cur);
      num_attr(o, "office:value", v);
    }
  } else if (c->type == SH_ERR) {
    g_string_append(o, " office:value-type=\"string\" office:string-value=\"\"");
    t = "error";
  } else {
    g_string_append(o, " office:value-type=\"string\"");
    if (formula) { g_string_append(o, " office:string-value=\""); ods_esc(o, c->v.str); g_string_append_c(o, '"'); }
    t = "string";
  }
  g_string_append_printf(o, " calcext:value-type=\"%s\"", t);
}

static void attr(GString *o, const char *name, const char *v) {
  if (!v) return;
  g_string_append_printf(o, " %s=\"", name);
  ods_esc(o, v);
  g_string_append_c(o, '"');
}

static void base_cell(GString *o, const char *name, const char *sheet, int r, int c) {
  GString *t = g_string_new(NULL);
  ods_put_range(t, sheet, (ShRange){r, c, r, c}, FALSE);
  attr(o, name, t->str);
  g_string_free(t, TRUE);
}

static void ranges_attr(GString *o, const char *name, const char *sheet, const GArray *a) {
  GString *t = g_string_new(NULL);
  for (guint i = 0; i < a->len; i++) {
    if (i) g_string_append_c(t, ' ');
    ods_put_range(t, sheet, g_array_index(a, ShRange, i), FALSE);
  }
  attr(o, name, t->str);
  g_string_free(t, TRUE);
}

static const char *const cmp[] = {NULL, NULL, "=", "!=", ">", "<", ">=", "<="};

char *out_cond_value(Out *x, ShSheet *sh, const ShCond *c) {
  int r0, c0;
  sh_ranges_origin(c->ranges, &r0, &c0);
  char *f[2] = {NULL, NULL}, *res = NULL, *cell = sh_ref_name(r0, c0);
  for (int i = 0; i < 2; i++) f[i] = c->f[i] && *c->f[i] ? ods_formula_out(x->book, sh, r0, c->f[i]) : NULL;
  GString *q = g_string_new("\"");
  for (const char *p = c->text ? c->text : ""; *p; p++) { if (*p == '"') g_string_append_c(q, '"'); g_string_append_c(q, *p); }
  g_string_append_c(q, '"');
  switch (c->type) {
  case SH_CF_CELL_IS:
    if (c->op <= SH_OP_NOT_BETWEEN) { if (f[0] && f[1]) res = g_strdup_printf("%s(%s,%s)", c->op ? "not-between" : "between", f[0], f[1]); }
    else if (f[0]) res = g_strconcat(cmp[c->op], f[0], NULL);
    break;
  case SH_CF_EXPRESSION: if (f[0]) res = g_strdup_printf("formula-is(%s)", f[0]); break;
  case SH_CF_DUPLICATE: res = g_strdup("duplicate"); break;
  case SH_CF_UNIQUE: res = g_strdup("unique"); break;
  case SH_CF_ERRORS: res = g_strdup("is-error"); break;
  case SH_CF_NOT_ERRORS: res = g_strdup("is-no-error"); break;
  case SH_CF_TOP10: res = g_strdup_printf("%s-%s(%d)", c->bottom ? "bottom" : "top", c->percent ? "percent" : "elements", MAX(c->rank, 1)); break;
  case SH_CF_ABOVE_AVERAGE:
    if (c->stddev && c->ranges->len) {
      ShRange g = g_array_index(c->ranges, ShRange, 0);
      char a[8], b[8];
      sh_col_name(g.c1, a); sh_col_name(g.c2, b);
      char *rg = g_strdup_printf("[.$%s$%d:.$%s$%d]", a, g.r1 + 1, b, g.r2 + 1);
      res = g_strdup_printf("formula-is([.%s]%sAVERAGE(%s)%s%d*STDEV(%s))", cell, c->below ? "<" : ">", rg, c->below ? "-" : "+", c->stddev, rg);
      g_free(rg);
    } else res = g_strdup_printf("%s%s-average", c->below ? "below" : "above", c->equal ? "-equal" : "");
    break;
  case SH_CF_BEGINS: res = g_strdup_printf("begins-with(%s)", q->str); break;
  case SH_CF_ENDS: res = g_strdup_printf("ends-with(%s)", q->str); break;
  case SH_CF_CONTAINS: res = g_strdup_printf("contains-text(%s)", q->str); break;
  case SH_CF_NOT_CONTAINS: res = g_strdup_printf("not-contains-text(%s)", q->str); break;
  case SH_CF_BLANKS: res = g_strdup_printf("formula-is(LEN(TRIM([.%s]))=0)", cell); break;
  case SH_CF_NOT_BLANKS: res = g_strdup_printf("formula-is(LEN(TRIM([.%s]))>0)", cell); break;
  default: break;
  }
  g_string_free(q, TRUE);
  g_free(f[0]); g_free(f[1]); g_free(cell);
  return res;
}

static const char *dxf_style(Out *x, const ShDxf *d) {
  St *s = st_new("table-cell", "table-cell-properties");
  char h[8];
  s->parent = g_strdup(x->has_default ? "Default" : NULL);
  if (d->mask & SH_DX_FILL) { hex(h, d->fill); st_set(s, G_MAIN, "fo:background-color", d->fill ? h : "transparent"); }
  if (d->mask & SH_DX_BORDER) put_borders(s, d->border, d->bcolor);
  if (d->mask & SH_DX_COLOR) put_color(s, G_TEXT, d->color);
  if (d->mask & SH_DX_BOLD) put_weight(s, G_TEXT, d->bold);
  if (d->mask & SH_DX_ITALIC) put_italic(s, G_TEXT, d->italic);
  if (d->mask & SH_DX_UNDERLINE) put_underline(s, G_TEXT, d->underline);
  if (d->mask & SH_DX_STRIKE) put_strike(s, G_TEXT, d->strike);
  if ((d->mask & SH_DX_NUMFMT) && d->numfmt) s->data = g_strdup(data_style(x, d->numfmt, TRUE));
  GString *t = g_string_new("cf|");
  st_write(s, t, "?", NULL);
  const char *name = g_hash_table_lookup(x->made, t->str);
  if (!name) {
    char *n = g_strdup_printf("%sCond%d", x->prefix, ++x->n_style);
    st_write(s, x->commons, n, NULL);
    g_hash_table_insert(x->made, g_strdup(t->str), n);
    name = n;
  }
  g_string_free(t, TRUE);
  st_free(s);
  return name;
}

static void cfvo_out(Out *x, GString *o, ShSheet *sh, int row, const ShCfvo *v) {
  static const char *const t[] = {"minimum", "maximum", "number", "percent", "percentile", "formula", "auto-minimum", "auto-maximum"};
  char *f = v->type == SH_V_FORMULA && v->val ? ods_formula_out(x->book, sh, row, v->val) : NULL;
  char *val = v->type == SH_V_FORMULA ? g_strconcat("=", f ? f : "0", NULL) : g_strdup(v->val && *v->val ? v->val : "0");
  attr(o, "calcext:value", val);
  attr(o, "calcext:type", t[v->type]);
  g_free(val); g_free(f);
}

static const struct { const char *ods, *ooxml; } periods[] = {
  {"today", "today"}, {"yesterday", "yesterday"}, {"tomorrow", "tomorrow"}, {"last-7-days", "last7Days"},
  {"this-week", "thisWeek"}, {"last-week", "lastWeek"}, {"next-week", "nextWeek"}, {"this-month", "thisMonth"},
  {"last-month", "lastMonth"}, {"next-month", "nextMonth"}, {"this-year", "thisYear"}, {"last-year", "lastYear"}, {"next-year", "nextYear"},
};

static gboolean cond_entry(Out *x, GString *o, ShSheet *sh, const ShCond *c) {
  int r0, c0;
  char h[8];
  sh_ranges_origin(c->ranges, &r0, &c0);
  if (c->type == SH_CF_COLOR_SCALE || c->type == SH_CF_DATA_BAR || c->type == SH_CF_ICON_SET) {
    if (c->n_cfvo < 2) return FALSE;
    if (c->type == SH_CF_COLOR_SCALE) {
      g_string_append(o, "<calcext:color-scale>");
      for (int i = 0; i < c->n_cfvo; i++) {
        g_string_append(o, "<calcext:color-scale-entry");
        cfvo_out(x, o, sh, r0, &c->cfvo[i]);
        hex(h, c->colors[i]);
        g_string_append_printf(o, " calcext:color=\"%s\"/>", h);
      }
      g_string_append(o, "</calcext:color-scale>");
      return TRUE;
    }
    if (c->type == SH_CF_DATA_BAR) {
      g_string_append(o, "<calcext:data-bar");
      if (c->bar_min_len || (c->bar_max_len && c->bar_max_len != 100))
        g_string_append_printf(o, " calcext:min-length=\"%d\" calcext:max-length=\"%d\"", c->bar_min_len, c->bar_max_len ? c->bar_max_len : 100);
      if (c->bar_solid) g_string_append(o, " calcext:gradient=\"false\"");
      if (c->hide_value) g_string_append(o, " calcext:show-value=\"false\"");
      if (c->bar_axis_mid || c->bar_no_axis) attr(o, "calcext:axis-position", c->bar_no_axis ? "none" : "middle");
      hex(h, c->colors[0]);
      attr(o, "calcext:positive-color", h);
      if (c->colors[1]) { hex(h, c->colors[1]); attr(o, "calcext:negative-color", h); }
      g_string_append(o, " calcext:axis-color=\"#000000\">");
    } else {
      g_string_append(o, "<calcext:icon-set");
      attr(o, "calcext:icon-set-type", c->icons);
      if (c->hide_value) g_string_append(o, " calcext:show-value=\"false\"");
      if (c->reverse) g_string_append(o, " calcext:reverse=\"true\"");
      g_string_append_c(o, '>');
    }
    for (int i = 0; i < c->n_cfvo; i++) {
      g_string_append(o, "<calcext:formatting-entry");
      cfvo_out(x, o, sh, r0, &c->cfvo[i]);
      g_string_append(o, "/>");
    }
    g_string_append(o, c->type == SH_CF_DATA_BAR ? "</calcext:data-bar>" : "</calcext:icon-set>");
    return TRUE;
  }
  if (c->type == SH_CF_TIME_PERIOD) {
    for (guint i = 0; c->text && i < G_N_ELEMENTS(periods); i++) {
      if (strcmp(c->text, periods[i].ooxml)) continue;
      g_string_append_printf(o, "<calcext:date-is calcext:style=\"%s\" calcext:date=\"%s\"/>", dxf_style(x, &c->dxf), periods[i].ods);
      return TRUE;
    }
    return FALSE;
  }
  char *v = out_cond_value(x, sh, c);
  if (!v) return FALSE;
  g_string_append(o, "<calcext:condition");
  attr(o, "calcext:apply-style-name", dxf_style(x, &c->dxf));
  attr(o, "calcext:value", v);
  base_cell(o, "calcext:base-cell-address", sh->name, r0, c0);
  g_string_append(o, "/>");
  g_free(v);
  return TRUE;
}

static int by_priority(gconstpointer a, gconstpointer b) {
  const ShCond *p = *(ShCond *const *)a, *q = *(ShCond *const *)b;
  return (p->priority > q->priority) - (p->priority < q->priority);
}

void out_conds(Out *x, GString *o, ShSheet *sh, GPtrArray *conds) {
  GPtrArray *a = g_ptr_array_new();
  for (guint i = 0; i < conds->len; i++) g_ptr_array_add(a, conds->pdata[i]);
  g_ptr_array_sort(a, by_priority);
  for (guint i = 0; i < a->len; i++) {
    const ShCond *c = a->pdata[i];
    if (!c->ranges->len) continue;
    GString *e = g_string_new(NULL);
    gboolean any = cond_entry(x, e, sh, c);
    while (c->stop && i + 1 < a->len) {
      const ShCond *n = a->pdata[i + 1];
      if (n->ranges->len != c->ranges->len || memcmp(n->ranges->data, c->ranges->data, c->ranges->len * sizeof(ShRange))) break;
      any |= cond_entry(x, e, sh, n);
      c = n;
      i++;
    }
    if (any) {
      g_string_append(o, "<calcext:conditional-format");
      ranges_attr(o, "calcext:target-range-address", sh->name, c->ranges);
      g_string_append_printf(o, ">%s</calcext:conditional-format>", e->str);
    }
    g_string_free(e, TRUE);
  }
  g_ptr_array_free(a, TRUE);
}

static char *valid_condition(Out *x, ShSheet *sh, const ShValid *v, int r0) {
  static const char *const kind[] = {NULL, "cell-content-is-whole-number()", "cell-content-is-decimal-number()", NULL, "cell-content-is-date()", "cell-content-is-time()"};
  char *f[2] = {NULL, NULL}, *res = NULL;
  for (int i = 0; i < 2; i++) f[i] = v->f[i] && *v->f[i] ? ods_formula_out(x->book, sh, r0, v->f[i]) : NULL;
  if (v->type == SH_DV_CUSTOM) { if (f[0]) res = g_strdup_printf("of:is-true-formula(%s)", f[0]); }
  else if (v->type == SH_DV_LIST && v->f[0] && *v->f[0] == '"') {
    GString *g = g_string_new("of:cell-content-is-in-list(");
    char *in = g_strndup(v->f[0] + 1, strlen(v->f[0]) - 1);
    gsize n = strlen(in);
    if (n && in[n - 1] == '"') in[n - 1] = 0;
    char **it = g_strsplit(in, ",", -1);
    for (char **p = it; *p; p++) g_string_append_printf(g, "%s\"%s\"", p == it ? "" : ";", g_strstrip(*p));
    g_strfreev(it);
    g_free(in);
    g_string_append_c(g, ')');
    res = g_string_free(g, FALSE);
  } else if (v->type == SH_DV_LIST) { if (f[0]) res = g_strdup_printf("of:cell-content-is-in-list(%s)", f[0]); }
  else if (v->type != SH_DV_ANY && f[0] && (v->op > SH_OP_NOT_BETWEEN || f[1])) {
    GString *g = g_string_new("of:");
    const char *fn = v->type == SH_DV_LENGTH ? "cell-content-text-length" : "cell-content";
    if (v->type != SH_DV_LENGTH) g_string_append_printf(g, "%s and ", kind[v->type]);
    if (v->op <= SH_OP_NOT_BETWEEN) g_string_append_printf(g, "%s-is-%sbetween(%s,%s)", fn, v->op ? "not-" : "", f[0], f[1]);
    else g_string_append_printf(g, "%s()%s%s", fn, cmp[v->op], f[0]);
    res = g_string_free(g, FALSE);
  }
  g_free(f[0]); g_free(f[1]);
  return res;
}

const char *out_valid(Out *x, ShSheet *sh, const ShValid *v, const char *orig) {
  int r0, c0;
  GString *o = x->valids;
  sh_ranges_origin(v->ranges, &r0, &c0);
  char *name = g_strdup_printf("%sval%d", x->prefix, ++x->n_valid), *cond = valid_condition(x, sh, v, r0);
  xmlDocPtr doc = NULL;
  xmlNodePtr n = orig ? out_parse(x, orig, &doc) : NULL;
  g_string_append(o, "<table:content-validation");
  attr(o, "table:name", name);
  attr(o, "table:condition", cond);
  attr(o, "table:allow-empty-cell", v->allow_blank ? "true" : "false");
  const char *dl = n ? ods_attr(n, "display-list") : NULL;
  attr(o, "table:display-list", v->no_dropdown ? "none" : dl && strcmp(dl, "none") ? dl : "unsorted");
  base_cell(o, "table:base-cell-address", sh->name, r0, c0);
  g_string_append_c(o, '>');
  if (n) {
    OD_XML_FOREACH(c, n) ods_dump(o, c, NULL, NULL);
  } else {
    if (v->prompt_title || v->prompt) {
      g_string_append(o, "<table:help-message");
      attr(o, "table:title", v->prompt_title);
      attr(o, "table:display", v->show_prompt ? "true" : "false");
      g_string_append_c(o, '>');
      if (v->prompt) out_text(x, o, v->prompt, NULL, NULL);
      g_string_append(o, "</table:help-message>");
    }
    g_string_append(o, "<table:error-message");
    attr(o, "table:title", v->error_title);
    attr(o, "table:message-type", v->error_style == 1 ? "warning" : v->error_style == 2 ? "information" : "stop");
    attr(o, "table:display", v->show_error ? "true" : "false");
    g_string_append_c(o, '>');
    if (v->error) out_text(x, o, v->error, NULL, NULL);
    g_string_append(o, "</table:error-message>");
  }
  g_string_append(o, "</table:content-validation>");
  if (doc) xmlFreeDoc(doc);
  g_free(cond);
  g_hash_table_insert(x->made, g_strdup_printf("val|%s", name), name);
  return name;
}

void out_name(Out *x, GString *o, const ShName *n, const char *base) {
  char *sheet = NULL;
  ShRange r;
  GString *b = g_string_new("$");
  ods_sheet_name(b, base);
  g_string_append(b, ".$A$1");
  if (out_abs_range(n->formula, &sheet, &r)) {
    GString *t = g_string_new(NULL);
    ods_put_range(t, sheet, r, TRUE);
    g_string_append(o, "<table:named-range");
    attr(o, "table:name", n->name);
    attr(o, "table:base-cell-address", b->str);
    attr(o, "table:cell-range-address", t->str);
    g_string_append(o, "/>");
    g_string_free(t, TRUE);
    g_free(sheet);
  } else {
    char *f = ods_formula_out(x->book, sh_book_sheet(x->book, MAX(n->sheet, 0)), 0, n->formula);
    if (f) {
      g_string_append(o, "<table:named-expression");
      attr(o, "table:name", n->name);
      attr(o, "table:base-cell-address", b->str);
      attr(o, "table:expression", f);
      g_string_append(o, "/>");
    }
    g_free(f);
  }
  g_string_free(b, TRUE);
}

static void filter_custom(GString *o, int field, ShOp op, const char *val) {
  const char *v = val ? val : "";
  gsize n = strlen(v);
  gboolean pre = n > 1 && v[0] == '*', post = n > 1 && v[n - 1] == '*';
  char *core = pre && post && n > 2 ? g_strndup(v + 1, n - 2) : pre && !post ? g_strdup(v + 1) : post && !pre ? g_strndup(v, n - 1) : NULL;
  const char *name = op >= SH_OP_EQ ? cmp[op] : "=";
  if (core && !strpbrk(core, "*?") && (op == SH_OP_EQ || op == SH_OP_NE)) {
    name = pre && post ? (op == SH_OP_EQ ? "contains" : "!contains") : pre ? (op == SH_OP_EQ ? "ends" : "!ends") : (op == SH_OP_EQ ? "begins" : "!begins");
    v = core;
  }
  if (!*v) name = op == SH_OP_NE ? "!empty" : "empty";
  char *end = NULL;
  if (*v) g_ascii_strtod(v, &end);
  g_string_append_printf(o, "<table:filter-condition table:field-number=\"%d\"", field);
  attr(o, "table:value", v);
  attr(o, "table:operator", name);
  if (end && end != v && !*end) attr(o, "table:data-type", "number");
  g_string_append(o, "/>");
  g_free(core);
}

void out_filter(Out *x, GString *o, const char *name, const char *sheet, const ShFilter *f) {
  GString *t = g_string_new(NULL), *c = g_string_new(NULL);
  ods_put_range(t, sheet, f->range, FALSE);
  g_string_append(o, "<table:database-range");
  attr(o, "table:name", name);
  attr(o, "table:target-range-address", t->str);
  attr(o, "table:display-filter-buttons", "true");
  int parts = 0;
  for (guint i = 0; i < f->cols->len; i++) {
    const ShFilterCol *k = f->cols->pdata[i];
    int field = k->col - f->range.c1;
    if (k->values || k->blanks) {
      GList *vals = k->values ? g_list_sort(g_hash_table_get_keys(k->values), (GCompareFunc)strcmp) : NULL;
      if (!vals && !k->blanks) continue;
      parts++;
      g_string_append_printf(c, "<table:filter-condition table:field-number=\"%d\"", field);
      attr(c, "table:value", vals ? vals->data : "");
      attr(c, "table:operator", "=");
      g_string_append_c(c, '>');
      for (GList *l = vals; l; l = l->next) { g_string_append(c, "<table:filter-set-item"); attr(c, "table:value", l->data); g_string_append(c, "/>"); }
      if (k->blanks) g_string_append(c, "<table:filter-set-item table:value=\"\"/>");
      g_string_append(c, "</table:filter-condition>");
      g_list_free(vals);
    } else if (k->n_custom) {
      gboolean or_ = k->n_custom == 2 && !k->and_;
      parts += or_ ? 1 : k->n_custom;
      if (or_) g_string_append(c, "<table:filter-or>");
      for (int j = 0; j < k->n_custom; j++) filter_custom(c, field, k->op[j], k->val[j]);
      if (or_) g_string_append(c, "</table:filter-or>");
    }
  }
  if (!parts) g_string_append(o, "/>");
  else g_string_append_printf(o, "><table:filter>%s%s%s</table:filter></table:database-range>",
                              parts > 1 ? "<table:filter-and>" : "", c->str, parts > 1 ? "</table:filter-and>" : "");
  g_string_free(t, TRUE);
  g_string_free(c, TRUE);
}

static double cells_size(ShSheet *sh, gboolean rows, int a, int b) {
  double s = 0;
  for (int i = a; i < b; i++) s += rows ? sh_row_height(sh, i) : sh_col_width(sh, i);
  return s;
}

static void object_rect(ShSheet *sh, const ShObject *o, double *x, double *y, double *w, double *h) {
  *x = o->dx1; *y = o->dy1; *w = o->w; *h = o->h;
  if (o->anchor == SH_ANCHOR_TWO) {
    *w = cells_size(sh, FALSE, o->c1, o->c2) + o->dx2 - o->dx1;
    *h = cells_size(sh, TRUE, o->r1, o->r2) + o->dy2 - o->dy1;
  }
  if (o->sub[2] > 0 || o->sub[3] > 0) {
    *x += o->sub[0] * *w; *y += o->sub[1] * *h;
    *w *= o->sub[2]; *h *= o->sub[3];
  }
  *w = MAX(*w, 0); *h = MAX(*h, 0);
}

static void to_cell(ShSheet *sh, gboolean rows, int *i, double *d) {
  int max = (rows ? SH_MAX_ROWS : SH_MAX_COLS) - 1;
  for (double s; *i < max && *d >= (s = rows ? sh_row_height(sh, *i) : sh_col_width(sh, *i)); (*i)++) *d -= s;
}

static void len_attr(GString *o, const char *name, double px) {
  g_string_append_printf(o, " %s=\"", name);
  out_len(o, px);
  g_string_append_c(o, '"');
}

static void end_cell(GString *o, ShSheet *sh, int r, int c, double dx, double dy) {
  to_cell(sh, TRUE, &r, &dy);
  to_cell(sh, FALSE, &c, &dx);
  base_cell(o, "table:end-cell-address", sh->name, r, c);
  len_attr(o, "table:end-x", dx);
  len_attr(o, "table:end-y", dy);
}

static const char *graphic_style(Out *x, const ShObject *ob) {
  gboolean img = ob->kind != SH_OBJ_SHAPE;
  char *key = g_strdup_printf("gr|%d|%x|%x|%g|%d%d", img, ob->fill, ob->line, ob->line_w, ob->flip_h, ob->flip_v), h[8];
  const char *name = g_hash_table_lookup(x->made, key);
  if (!name) {
    St *s = st_new("graphic", "graphic-properties");
    st_set(s, G_MAIN, "draw:fill", !img && ob->fill ? "solid" : "none");
    if (!img && ob->fill) { hex(h, ob->fill); st_set(s, G_MAIN, "draw:fill-color", h); }
    st_set(s, G_MAIN, "draw:stroke", !img && ob->line ? "solid" : "none");
    if (!img && ob->line) { hex(h, ob->line); st_set(s, G_MAIN, "svg:stroke-color", h); st_set_px(s, G_MAIN, "svg:stroke-width", ob->line_w > 0 ? ob->line_w : 1); }
    if (img && (ob->flip_h || ob->flip_v)) st_set(s, G_MAIN, "style:mirror", ob->flip_h && ob->flip_v ? "horizontal vertical" : ob->flip_h ? "horizontal" : "vertical");
    if (!img) { st_set(s, G_MAIN, "draw:textarea-vertical-align", ob->text_center ? "middle" : "top"); st_set(s, G_MAIN, "fo:wrap-option", "wrap"); }
    name = st_done(x, s, key, "gr");
  }
  g_free(key);
  return name;
}

static cairo_status_t png_chunk(void *data, const unsigned char *d, unsigned int n) {
  g_byte_array_append(data, d, n);
  return CAIRO_STATUS_SUCCESS;
}

GBytes *ods_chart_png(ShBook *book, const ShObject *ob, double w, double h) {
  double k = MIN(2.0, MIN(8000 / MAX(w, 1), 8000 / MAX(h, 1)));
  if (w < 4 || h < 4) return NULL;
  OdChart *c = sh_chart_load(book, book->sheets->pdata[0], ob->media->bytes);
  if (!c) return NULL;
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, (int)ceil(w * k), (int)ceil(h * k));
  cairo_t *cr = cairo_create(s);
  cairo_scale(cr, k * 96 / 72, k * 96 / 72);
  od_chart_render(c, cr, 0, 0, w * 0.75, h * 0.75);
  cairo_destroy(cr);
  od_chart_free(c);
  GByteArray *a = g_byte_array_new();
  gboolean ok = cairo_surface_write_to_png_stream(s, png_chunk, a) == CAIRO_STATUS_SUCCESS;
  cairo_surface_destroy(s);
  GBytes *b = g_byte_array_free_to_bytes(a);
  if (!ok) g_clear_pointer(&b, g_bytes_unref);
  return b;
}

GBytes *ods_crop_png(const ShObject *ob) {
  GInputStream *in = g_memory_input_stream_new_from_bytes(ob->media->bytes);
  GdkPixbuf *p = gdk_pixbuf_new_from_stream(in, NULL, NULL);
  g_object_unref(in);
  if (!p) return NULL;
  int w = gdk_pixbuf_get_width(p), h = gdk_pixbuf_get_height(p);
  int l = CLAMP((int)lround(ob->crop[0] * w), 0, w - 1), t = CLAMP((int)lround(ob->crop[1] * h), 0, h - 1);
  int r = CLAMP((int)lround(ob->crop[2] * w), 0, w - l - 1), b = CLAMP((int)lround(ob->crop[3] * h), 0, h - t - 1);
  GdkPixbuf *s = gdk_pixbuf_new_subpixbuf(p, l, t, w - l - r, h - t - b);
  gchar *buf = NULL;
  gsize n = 0;
  GBytes *res = s && gdk_pixbuf_save_to_buffer(s, &buf, &n, "png", NULL, NULL) ? g_bytes_new_take(buf, n) : NULL;
  g_clear_object(&s);
  g_object_unref(p);
  return res;
}

static const char *picture_part(Out *x, GBytes *b, const char *mime, gpointer key) {
  static const char *const ext[][2] = {{"image/png", "png"}, {"image/jpeg", "jpg"}, {"image/gif", "gif"}, {"image/bmp", "bmp"},
    {"image/tiff", "tif"}, {"image/svg+xml", "svg"}, {"image/webp", "webp"}, {"image/x-emf", "emf"}, {"image/x-wmf", "wmf"}, {"image/emf", "emf"}, {"image/wmf", "wmf"}};
  const char *have = key ? g_hash_table_lookup(x->media, key) : NULL, *e = NULL;
  if (have) return have;
  for (guint i = 0; mime && i < G_N_ELEMENTS(ext); i++) if (!strcmp(mime, ext[i][0])) e = ext[i][1];
  if (!e) return NULL;
  char *sum = g_compute_checksum_for_bytes(G_CHECKSUM_SHA1, b);
  char *part = g_strdup_printf("Pictures/%s.%s", sum, e);
  g_free(sum);
  if (!ods_pkg_get(x->pkg, part)) ods_pkg_put(x->pkg, part, g_bytes_ref(b));
  g_hash_table_insert(x->media, key ? key : (gpointer)part, part);
  return part;
}

static const char *const shape_names[][2] = {
  {"rectangle", "rect"}, {"round-rectangle", "roundRect"}, {"isosceles-triangle", "triangle"}, {"diamond", "diamond"},
  {"right-arrow", "rightArrow"}, {"left-arrow", "leftArrow"}, {"up-arrow", "upArrow"}, {"down-arrow", "downArrow"},
  {"hexagon", "hexagon"}, {"parallelogram", "parallelogram"}, {"right-triangle", "rtTriangle"},
};

static void rotation_css(GString *o, double deg, double px, double py, double w, double h) {
  double a = -deg * G_PI / 180;
  double tx = px + w / 2 - (w / 2 * cos(a) + h / 2 * sin(a)), ty = py + h / 2 - (-w / 2 * sin(a) + h / 2 * cos(a));
  char b[32];
  g_string_append_printf(o, "rotate (%s) translate (", g_ascii_formatd(b, sizeof b, "%.10g", a));
  out_len(o, tx);
  g_string_append_c(o, ' ');
  out_len(o, ty);
  g_string_append_c(o, ')');
}

static GString *chart_ranges(ShBook *b, ShSheet *home, GBytes *xml) {
  GString *o = g_string_new(NULL);
  ShChartSpec *c = sh_chart_spec(b, home, xml);
  GArray *a = g_array_new(FALSE, FALSE, sizeof(ShArea));
  for (guint i = 0; c && i < c->ser->len; i++) {
    const ShChartSer *s = c->ser->pdata[i];
    if (s->cat && !i) sh_ref_areas(b, home, s->cat, a);
    if (s->name) sh_ref_areas(b, home, s->name, a);
    sh_ref_areas(b, home, s->val, a);
  }
  for (guint i = 0; i < a->len; i++) {
    const ShArea *q = &g_array_index(a, ShArea, i);
    if (i) g_string_append_c(o, ' ');
    ods_put_range(o, q->sheet->name, q->range, FALSE);
  }
  g_array_free(a, TRUE);
  sh_chart_spec_free(c);
  return o;
}

char *out_object(Out *x, ShSheet *sh, const ShObject *ob, int *r, int *c) {
  double px, py, w, h;
  object_rect(sh, ob, &px, &py, &w, &h);
  *r = *c = -1;
  if (ob->anchor != SH_ANCHOR_ABS) {
    *r = ob->r1; *c = ob->c1;
    to_cell(sh, TRUE, r, &py);
    to_cell(sh, FALSE, c, &px);
  }
  const char *part = NULL;
  char *dir = NULL;
  if (ob->kind == SH_OBJ_CHART && ob->media && ob->media->bytes) {
    GBytes *b = ods_chart_content(x->book, sh, ob->media->bytes, w, h);
    for (int i = 1; b && !dir; i++) {
      char *t = g_strdup_printf("Object %d/content.xml", i);
      if (!ods_pkg_get(x->pkg, t)) { ods_pkg_put(x->pkg, t, b); dir = g_strndup(t, strchr(t, '/') - t); g_hash_table_add(x->charts, g_steal_pointer(&t)); }
      g_free(t);
    }
  }
  if (ob->kind != SH_OBJ_SHAPE && !dir) {
    if (!ob->media || !ob->media->bytes) return NULL;
    if (ob->kind == SH_OBJ_CHART) {
      GBytes *b = ods_chart_png(x->book, ob, w, h);
      if (b) { part = picture_part(x, b, "image/png", NULL); g_bytes_unref(b); }
    } else {
      gboolean crop = ob->crop[0] > 0.001 || ob->crop[1] > 0.001 || ob->crop[2] > 0.001 || ob->crop[3] > 0.001;
      GBytes *b = crop ? ods_crop_png(ob) : NULL;
      part = b ? picture_part(x, b, "image/png", NULL) : picture_part(x, ob->media->bytes, ob->media->mime, ob->media);
      if (b) g_bytes_unref(b);
    }
    if (!part) return NULL;
  }
  GString *o = g_string_new(NULL);
  gboolean line = ob->kind == SH_OBJ_SHAPE && ob->geom && (!strcmp(ob->geom, "line") || strstr(ob->geom, "Connector"));
  const char *elem = part || dir ? "draw:frame" : line ? "draw:line" : !g_strcmp0(ob->geom, "ellipse") ? "draw:ellipse" : "draw:rect", *type = NULL;
  for (guint i = 1; !part && !dir && ob->geom && i < G_N_ELEMENTS(shape_names); i++)
    if (!strcmp(ob->geom, shape_names[i][1])) { type = shape_names[i][0]; elem = "draw:custom-shape"; }
  g_string_append_printf(o, "<%s draw:style-name=\"%s\"", elem, graphic_style(x, ob));
  if (*r >= 0 && ob->anchor == SH_ANCHOR_TWO && ob->edit_as == 0 && !ob->rotation) end_cell(o, sh, *r, *c, px + w, py + h);
  if (line) {
    len_attr(o, "svg:x1", ob->flip_h ? px + w : px); len_attr(o, "svg:y1", ob->flip_v ? py + h : py);
    len_attr(o, "svg:x2", ob->flip_h ? px : px + w); len_attr(o, "svg:y2", ob->flip_v ? py : py + h);
  } else {
    len_attr(o, "svg:width", w);
    len_attr(o, "svg:height", h);
    if (ob->rotation) {
      g_string_append(o, " draw:transform=\"");
      rotation_css(o, ob->rotation, px, py, w, h);
      g_string_append_c(o, '"');
    } else { len_attr(o, "svg:x", px); len_attr(o, "svg:y", py); }
  }
  g_string_append_c(o, '>');
  if (part) g_string_append_printf(o, "<draw:image xlink:href=\"%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>", part);
  if (dir) {
    g_string_append_printf(o, "<draw:object draw:notify-on-update-of-ranges=\"");
    GString *t = chart_ranges(x->book, sh, ob->media->bytes);
    ods_esc(o, t->str);
    g_string_free(t, TRUE);
    g_string_append_printf(o, "\" xlink:href=\"./%s\" xlink:type=\"simple\" xlink:show=\"embed\" xlink:actuate=\"onLoad\"/>", dir);
    g_free(dir);
  }
  if (!part && ob->kind == SH_OBJ_SHAPE && ob->text && *ob->text) {
    ShRun run = {0};
    run.bold = ob->text_bold; run.size = ob->text_size; run.color = ob->text_color; run.len = strlen(ob->text);
    ShRich rich = {1, &run};
    GString *t = g_string_new(NULL);
    out_text(x, t, ob->text, &rich, NULL);
    if (ob->text_center) {
      const char *name = g_hash_table_lookup(x->made, "P|center");
      if (!name) { St *s = st_new("paragraph", "-"); st_set(s, G_PARA, "fo:text-align", "center"); name = st_done(x, s, "P|center", "P"); }
      char **v = g_strsplit(t->str, "<text:p>", -1), *open = g_strdup_printf("<text:p text:style-name=\"%s\">", name), *j = g_strjoinv(open, v);
      g_string_append(o, j);
      g_strfreev(v); g_free(open); g_free(j);
    } else g_string_append(o, t->str);
    g_string_free(t, TRUE);
  }
  if (type) g_string_append_printf(o, "<draw:enhanced-geometry svg:viewBox=\"0 0 21600 21600\" draw:type=\"%s\"/>", type);
  g_string_append_printf(o, "</%s>", elem);
  return g_string_free(o, FALSE);
}

char *out_object_moved(Out *x, ShSheet *sh, const ShObject *ob, const char *xml, gboolean geometry, int *r, int *c) {
  xmlDocPtr doc;
  xmlNodePtr n = out_parse(x, xml, &doc), top = n;
  if (!n) return NULL;
  if (od_xml_is(n, "a") && od_xml_child(n, NULL)) n = od_xml_child(n, NULL);
  double px, py, w, h;
  object_rect(sh, ob, &px, &py, &w, &h);
  *r = *c = -1;
  if (ob->anchor != SH_ANCHOR_ABS) { *r = ob->r1; *c = ob->c1; }
  static const char *const drop[] = {"end-cell-address", "end-x", "end-y"}, *const geo[] = {"x", "y", "width", "height"};
  xmlNsPtr svg = xmlSearchNs(doc, n, BAD_CAST "svg"), tab = xmlSearchNs(doc, n, BAD_CAST "table");
  if (svg && tab && !od_xml_is(n, "g")) {
    GString *t = g_string_new(NULL);
    if (ob->anchor == SH_ANCHOR_TWO) {
      ods_put_range(g_string_truncate(t, 0), sh->name, (ShRange){ob->r2, ob->c2, ob->r2, ob->c2}, FALSE);
      xmlSetNsProp(n, tab, BAD_CAST drop[0], BAD_CAST t->str);
      out_len(g_string_truncate(t, 0), ob->dx2);
      xmlSetNsProp(n, tab, BAD_CAST drop[1], BAD_CAST t->str);
      out_len(g_string_truncate(t, 0), ob->dy2);
      xmlSetNsProp(n, tab, BAD_CAST drop[2], BAD_CAST t->str);
    } else for (int i = 0; i < 3; i++) xmlUnsetNsProp(n, tab, BAD_CAST drop[i]);
    if (geometry && od_xml_is(n, "line")) {
      static const char *const ln[] = {"x1", "y1", "x2", "y2"};
      double v[4] = {ob->flip_h ? px + w : px, ob->flip_v ? py + h : py, ob->flip_h ? px : px + w, ob->flip_v ? py : py + h};
      for (int i = 0; i < 4; i++) { out_len(g_string_truncate(t, 0), v[i]); xmlSetNsProp(n, svg, BAD_CAST ln[i], BAD_CAST t->str); }
    } else if (geometry && ob->rotation) {
      xmlNsPtr dr = xmlSearchNs(doc, n, BAD_CAST "draw");
      rotation_css(g_string_truncate(t, 0), ob->rotation, px, py, w, h);
      if (dr) xmlSetNsProp(n, dr, BAD_CAST "transform", BAD_CAST t->str);
    } else if (geometry) {
      double v[4] = {px, py, w, h};
      for (int i = 0; i < 4; i++) { out_len(g_string_truncate(t, 0), v[i]); xmlSetNsProp(n, svg, BAD_CAST geo[i], BAD_CAST t->str); }
    }
    g_string_free(t, TRUE);
  }
  GString *o = g_string_new(NULL);
  xmlAttrPtr e = tab ? xmlHasNsProp(n, BAD_CAST "end-cell-address", BAD_CAST NS_TABLE) : NULL;
  char *keep = NULL;
  if (e && out_hook(x) && ob->anchor == SH_ANCHOR_TWO) {
    xmlChar *v = xmlNodeListGetString(doc, e->children, 1);
    keep = g_strdup((char *)v);
    xmlFree(v);
    xmlSetNsProp(n, tab, BAD_CAST "end-cell-address", BAD_CAST "@END@");
  }
  OUT_DUMP(x, o, top);
  if (keep) {
    GString *k = g_string_new(NULL);
    ods_esc(k, keep);
    g_string_replace(o, "@END@", k->str, 1);
    g_string_free(k, TRUE);
    g_free(keep);
  }
  xmlFreeDoc(doc);
  return g_string_free(o, FALSE);
}
