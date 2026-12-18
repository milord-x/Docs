#include "ai.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define ERR(...) g_set_error(error, OD_AI_ERROR, 1, __VA_ARGS__)
#define ELS(a, i) g_array_index(a, AiEl, i)
#define CHS(a, i) g_array_index(a, AiCh, i)

const char wai_help[] =
  "Operations for a text document. Anchors (B12, B7.R2C1) are the ones from read/overview and mean the document BEFORE this batch.\n"
  "{\"op\":\"replace\",\"at\":\"B12\",\"find\":\"exact old words\",\"replace\":\"new words\"}  change words inside a paragraph, formatting stays; leave out \"at\" to search everywhere, add \"all\":true for every occurrence\n"
  "{\"op\":\"set_text\",\"at\":\"B12\",\"text\":\"The whole new paragraph.\"}  rewrite a paragraph, or a table cell: \"at\":\"B7.R2C1\"\n"
  "{\"op\":\"insert\",\"after\":\"B12\",\"text\":\"## Heading\\nA paragraph with **bold** and *italic*.\\n- bullet\\n1. numbered\\n> quote\"}  one line is one paragraph; or \"before\":\"B12\", \"after\":\"end\"; \"style\" for all lines: body, heading 1-3, title, bullet, numbered, quote\n"
  "{\"op\":\"delete\",\"at\":\"B12-B14\"}  paragraphs or tables; also table rows \"B7.R3-R4\" and columns \"B7.C2\"\n"
  "{\"op\":\"format\",\"at\":\"B12\",\"quote\":\"only these words\",\"bold\":true}  without \"quote\" the whole paragraph; settings: style, bold, italic, underline, strike, color \"#C00000\", highlight \"yellow\", size 14, font \"Arial\", align left|center|right|justify, fill \"#DDEEFF\" (table cells), script super|sub|none (superscript, subscript), case upper|lower|title (rewrites the letters)\n"
  "{\"op\":\"format\",\"at\":\"B3-B40\",\"line_spacing\":1.5,\"space_before\":0,\"space_after\":6,\"first_line_indent\":1.25}  paragraph settings, whole paragraphs only: line_spacing 1|1.15|1.5|2 (or any 0.5-5), space_before / space_after in pt, first_line_indent in cm (0 = none)\n"
  "{\"op\":\"page_setup\",\"orientation\":\"landscape\",\"margins\":\"gost\"}  the page of the whole document; give only what changes: orientation portrait|landscape, paper A4|A5|A3|Letter|Legal, margins normal (2.54 cm)|narrow (1.27)|wide|gost (top 2, bottom 2, left 3, right 1.5) or {\"top\":2,\"bottom\":2,\"left\":3,\"right\":1.5} in cm, columns 1-3 (newspaper columns), page_numbers top|bottom|none with page_numbers_align left|center|right; \"section\":2 for one section of the overview only\n"
  "{\"op\":\"insert_rows\",\"after\":\"B7.R3\",\"rows\":[[\"a\",\"b\"],[\"c\",\"d\"]]}  \"after\":\"B7\" adds them at the end of the table\n"
  "{\"op\":\"insert_column\",\"after\":\"B7.C2\",\"cells\":[\"Heading\",\"1\",\"2\"]}\n"
  "{\"op\":\"insert_table\",\"after\":\"B12\",\"rows\":[[\"Name\",\"Sum\"],[\"Rent\",\"100\"]]}  the first row is the heading\n"
  "\"[picture]\", \"[^1]\" and the like in a text stand for objects: keep them where they are. Ask for no formatting you were not asked for.";

#define MAX_OPS 500
#define MAX_TEXT 400000

typedef enum { K_SAME, K_BODY, K_HEAD, K_TITLE, K_BULLET, K_NUMBER, K_QUOTE, K_STYLE, K_BREAK, K_TABLE } PKind;
typedef struct { PKind k; int level; GArray *ch; GPtrArray *rows; const char *style; } Para;

typedef enum { O_REPLACE, O_SET, O_INSERT, O_DELETE, O_FORMAT, O_ROWS, O_COL, O_PAGE } OKind;
typedef struct { WFlow *f; GtkTextMark *a, *z; } Reg;

typedef struct {
  OKind k;
  int no;
  GArray *reg;
  GArray *ch;
  gboolean loose;
  GPtrArray *paras, *links;
  gboolean after;
  gboolean cell;
  WObj *to;
  WTable *t;
  GPtrArray *rowv;
  GArray *colv;
  int at;
  GPtrArray *vals;
  PKind style; int style_level; const char *style_id; gboolean has_style;
  int b, i, u, st, jc;
  char *color, *hl, *fill, *font;
  double size;
  GArray *fills;
  int script, kase;
  int sb, sa, line, first;
  unsigned what;
  WPageSet page;
  int sect;
  int num_where, num_jc;
} Op;

typedef struct {
  AiCtx x;
  WDoc *d;
  GPtrArray *ops;
  GArray *leaves;
  GPtrArray *paras;
  JsonArray *out;
  GArray *gone, *set;
  gsize text;
} Plan;
typedef struct { WFlow *f; int block, op; WRow *row; WTable *t; int c; } Where;

static void para_free(gpointer p) {
  Para *q = p;
  if (q->ch) g_array_unref(q->ch);
  if (q->rows) g_ptr_array_unref(q->rows);
  g_free(q);
}

static void reg_add(Op *o, WFlow *f, int a, int z) {
  GtkTextIter i;
  Reg r = {f, NULL, NULL};
  f->ref++;
  wu_attach(f->d, f->b);
  gtk_text_buffer_get_iter_at_offset(f->b, &i, a);
  r.a = gtk_text_buffer_create_mark(f->b, NULL, &i, FALSE);
  if (z >= 0) { gtk_text_buffer_get_iter_at_offset(f->b, &i, z); r.z = gtk_text_buffer_create_mark(f->b, NULL, &i, TRUE); }
  g_array_append_val(o->reg, r);
}

static int off_of(GtkTextBuffer *b, GtkTextMark *m) {
  GtkTextIter i;
  gtk_text_buffer_get_iter_at_mark(b, &i, m);
  return gtk_text_iter_get_offset(&i);
}

static int block_at(AiCtx *x, WFlow *f, GtkTextMark *m) {
  GtkTextIter i;
  gtk_text_buffer_get_iter_at_mark(f->b, &i, m);
  return ax_block_of(x, f, gtk_text_iter_get_line(&i));
}

static void op_free(gpointer p) {
  Op *o = p;
  for (guint i = 0; i < o->reg->len; i++) {
    Reg *r = &g_array_index(o->reg, Reg, i);
    gtk_text_buffer_delete_mark(r->f->b, r->a);
    if (r->z) gtk_text_buffer_delete_mark(r->f->b, r->z);
    wf_free(r->f);
  }
  g_array_unref(o->reg);
  if (o->ch) g_array_unref(o->ch);
  if (o->paras) g_ptr_array_unref(o->paras);
  g_ptr_array_unref(o->links);
  if (o->to) wo_unref(o->to);
  if (o->rowv) g_ptr_array_unref(o->rowv);
  if (o->colv) g_array_unref(o->colv);
  if (o->vals) g_ptr_array_unref(o->vals);
  if (o->fills) g_array_unref(o->fills);
  g_free(o->color); g_free(o->hl); g_free(o->fill); g_free(o->font);
  g_free(o);
}

static void plan_clear(Plan *p) {
  g_ptr_array_unref(p->ops);
  if (p->leaves) g_array_unref(p->leaves);
  if (p->paras) g_ptr_array_unref(p->paras);
  if (p->out) json_array_unref(p->out);
  g_array_unref(p->gone);
  g_array_unref(p->set);
  ax_clear(&p->x);
}

static void change(Plan *p, const char *at, const char *before, const char *after) {
  if (!p->out || json_array_get_length(p->out) >= 200) return;
  char *b = ax_cut(before ? before : "", 400), *a = ax_cut(after ? after : "", 400);
  od_ai_change(p->out, at, b, a);
  g_free(b);
  g_free(a);
}

static void chars_text(AiCtx *x, GString *s, GArray *ch) {
  for (guint i = 0; i < ch->len; i++) {
    guint32 c = CHS(ch, i).c;
    if (c >= AI_MARK) g_string_append(s, x->marks->pdata[c - AI_MARK]);
    else if (c == 0x2028) g_string_append(s, " \xe2\x8f\x8e ");
    else g_string_append_unichar(s, c);
  }
}

static char *block_text(AiCtx *x, WFlow *f, int b) {
  GArray *e = ax_para(x, f, b);
  if (e) { char *t = ax_text(x, e, 0, e->len); g_array_unref(e); return t; }
  WTable *t = ax_table(x, f, b);
  GString *s = g_string_new(NULL);
  WRow *row = t->rows->len ? t->rows->pdata[0] : NULL;
  g_string_append_printf(s, "[%s %u \xc3\x97 %d] ", _("таблица"), t->rows->len, wtab_ncols(t));
  for (guint k = 0; row && k < row->cells->len && s->len < 300; k++) {
    WCell *c = row->cells->pdata[k];
    if (!(e = ax_para(x, c->flow, 0))) continue;
    if (k) g_string_append(s, " | ");
    ax_append(x, s, e, 0, e->len);
    g_array_unref(e);
  }
  return g_string_free(s, FALSE);
}

static gboolean is_row(const char *l) {
  while (*l == ' ') l++;
  return *l == '|' && strchr(l + 1, '|');
}

static GPtrArray *split_row(const char *l) {
  GPtrArray *r = g_ptr_array_new_with_free_func(g_free);
  GString *s = g_string_new(NULL);
  while (*l == ' ') l++;
  if (*l == '|') l++;
  for (; ; l++) {
    if (*l == '\\' && l[1] == '|') { g_string_append_c(s, '|'); l++; continue; }
    if (*l && *l != '|') { g_string_append_c(s, *l); continue; }
    if (*l || *g_strstrip(s->str)) g_ptr_array_add(r, g_strdup(g_strstrip(s->str)));
    g_string_truncate(s, 0);
    if (!*l) break;
  }
  g_string_free(s, TRUE);
  return r;
}

static gboolean rule_row(GPtrArray *r) {
  for (guint i = 0; i < r->len; i++) { const char *t = r->pdata[i]; if (!*t || strspn(t, "-: ") != strlen(t)) return FALSE; }
  return r->len > 0;
}

static int list_number(const char *t) {
  int n = strspn(t, "0123456789");
  return n && n < 4 && (t[n] == '.' || t[n] == ')') && t[n + 1] == ' ' ? n + 2 : 0;
}

static const struct { const char *name; PKind k; int level; } STYLES[] = {
  {"body", K_BODY, 0}, {"normal", K_BODY, 0}, {"text", K_BODY, 0}, {"paragraph", K_BODY, 0}, {"body text", K_BODY, 0}, {"plain", K_BODY, 0},
  {"title", K_TITLE, 0}, {"heading", K_HEAD, 1},
  {"bullet", K_BULLET, 0}, {"bullets", K_BULLET, 0}, {"bullet list", K_BULLET, 0}, {"bulleted", K_BULLET, 0}, {"list", K_BULLET, 0},
  {"numbered", K_NUMBER, 0}, {"number", K_NUMBER, 0}, {"numbered list", K_NUMBER, 0}, {"ordered", K_NUMBER, 0},
  {"quote", K_QUOTE, 0}, {"blockquote", K_QUOTE, 0},
};

static gboolean style_named(WDoc *d, const char *name, PKind *k, int *level, const char **id) {
  char *n = g_strstrip(g_utf8_strdown(name, -1));
  int l = 0;
  gboolean ok = FALSE;
  for (char *c = n; *c; c++) if (*c == '_' || *c == '-') *c = ' ';
  if ((!strncmp(n, "heading", 7) && (l = atoi(n + 7 + strspn(n + 7, " "))) > 0) || (*n == 'h' && g_ascii_isdigit(n[1]) && !n[2] && (l = n[1] - '0') > 0)) {
    *k = K_HEAD; *level = MIN(l, 9); ok = TRUE;
  }
  for (guint i = 0; !ok && i < G_N_ELEMENTS(STYLES); i++) if (!strcmp(n, STYLES[i].name)) { *k = STYLES[i].k; *level = STYLES[i].level; ok = TRUE; }
  if (!ok) {
    WStyle *s = ws_by_name(d, name);
    if (!s) s = ws_get(d, name);
    if (s && s->type == WS_PARA) { *k = K_STYLE; *level = 0; *id = g_intern_string(s->id); ok = TRUE; }
  }
  g_free(n);
  return ok;
}

static char *style_list(WDoc *d) {
  GString *s = g_string_new("body, title, heading 1, heading 2, heading 3, bullet, numbered, quote");
  GHashTableIter it;
  gpointer v;
  int n = 0;
  if (d->styles) g_hash_table_iter_init(&it, d->styles);
  while (d->styles && n < 15 && g_hash_table_iter_next(&it, NULL, &v)) {
    WStyle *w = v;
    if (w->type != WS_PARA || !w->name || ax_heading(d, w) || strlen(w->name) > 30 || !g_ascii_strncasecmp(w->name, "toc", 3) || !g_ascii_strcasecmp(w->name, "normal")) continue;
    g_string_append_printf(s, ", %s", w->name);
    n++;
  }
  return g_string_free(s, FALSE);
}

static const char *line_kind(WDoc *d, const char *t, Para *p) {
  int ind = 0;
  for (; *t == ' ' || *t == '\t' || g_str_has_prefix(t, "\xc2\xa0"); t += *t == '\xc2' ? 2 : 1) ind += *t == '\t' ? 4 : 1;
  p->k = K_SAME;
  if (*t == '[') {
    const char *e = strchr(t, ']');
    if (e && e - t < 30 && e[1] == ' ') {
      char *n = g_strndup(t + 1, e - t - 1), *lv = strstr(n, " level ");
      const char *id;
      PKind k;
      int l = 0;
      if (!strncmp(n, "numbered", 8) && (n[8] == ' ' || !n[8])) { p->k = K_NUMBER; n[8] = 0; }
      else if (!strncmp(n, "bullet", 6) && (n[6] == ' ' || !n[6])) { p->k = K_BULLET; n[6] = 0; }
      else if (strchr(n, ',')) *strchr(n, ',') = 0;
      if (p->k != K_SAME) { p->level = lv ? CLAMP(atoi(lv + 7) - 1, 0, 8) : 0; t = e + 2; }
      else if ((!strncmp(n, "heading ", 8) || !strcmp(n, "title") || !strcmp(n, "quote")) && style_named(d, n, &k, &l, &id)) { p->k = k; p->level = l; t = e + 2; }
      g_free(n);
      return t;
    }
  }
  int h = strspn(t, "#");
  if (h && h < 7 && t[h] == ' ') { p->k = K_HEAD; p->level = h; t += h + 1; }
  else if ((*t == '-' || *t == '*' || *t == '+') && t[1] == ' ') { p->k = K_BULLET; p->level = MIN(ind / 2, 8); t += 2; }
  else if (g_str_has_prefix(t, "\xe2\x80\xa2")) { p->k = K_BULLET; p->level = MIN(ind / 2, 8); t += 3; }
  else if (list_number(t)) { p->k = K_NUMBER; p->level = MIN(ind / 3, 8); t += list_number(t); }
  else if (*t == '>' && (t[1] == ' ' || !t[1])) { p->k = K_QUOTE; t += 1; }
  while (*t == ' ') t++;
  return t;
}

static GPtrArray *parse_text(Plan *p, const char *text, GPtrArray *links) {
  GPtrArray *r = g_ptr_array_new_with_free_func(para_free);
  char *norm = g_utf8_make_valid(text, -1);
  char **l = g_strsplit_set(norm, "\n", -1);
  for (int i = 0; l[i]; i++) {
    g_strchomp(l[i]);
    if (!*l[i]) continue;
    Para *q = g_new0(Para, 1);
    if (is_row(l[i])) {
      q->k = K_TABLE;
      q->rows = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
      for (; l[i] && is_row(l[i]); i++) {
        GPtrArray *row = split_row(l[i]);
        if (rule_row(row) && q->rows->len == 1) g_ptr_array_unref(row); else g_ptr_array_add(q->rows, row);
      }
      i--;
      g_ptr_array_add(r, q);
      continue;
    }
    const char *t = line_kind(p->d, l[i], q);
    if (!strcmp(t, "[page break]") || !strcmp(t, "---") || !strcmp(t, "***") || !strcmp(t, "___")) {
      q->k = *t == '[' ? K_BREAK : K_SAME;
      if (*t != '[') { para_free(q); continue; }
    } else q->ch = ax_chars(&p->x, t, TRUE, links);
    g_ptr_array_add(r, q);
  }
  g_strfreev(l);
  g_free(norm);
  return r;
}

static Op *op_new(Plan *p, OKind k, int no) {
  Op *o = g_new0(Op, 1);
  o->k = k;
  o->no = no;
  o->reg = g_array_new(FALSE, FALSE, sizeof(Reg));
  o->links = g_ptr_array_new_with_free_func(g_free);
  o->b = o->i = o->u = o->st = o->jc = o->script = o->kase = -1;
  o->sb = o->sa = o->line = o->first = WUNSET;
  o->num_where = o->num_jc = -1;
  g_ptr_array_add(p->ops, o);
  return o;
}

static char *member_text(JsonObject *j, const char *name) {
  JsonArray *a = od_js_arr(j, name);
  if (!a) return od_js_text(j, name);
  GString *s = g_string_new(NULL);
  for (guint i = 0; i < json_array_get_length(a) && i < 5000; i++) {
    JsonNode *n = json_array_get_element(a, i);
    if (i) g_string_append_c(s, '\n');
    if (JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_STRING) g_string_append(s, json_node_get_string(n));
  }
  return g_string_free(s, FALSE);
}

static char *first_text(JsonObject *j, const char *const *names) {
  for (; *names; names++) { char *t = member_text(j, *names); if (t) return t; }
  return NULL;
}
#define TEXT_OF(j, ...) first_text(j, (const char *const[]){__VA_ARGS__, NULL})

static gboolean text_ok(Plan *p, const char *t, GError **error) {
  p->text += strlen(t);
  if (p->text > MAX_TEXT) { ERR("the batch has too much text; split it into several calls"); return FALSE; }
  return TRUE;
}

static gboolean writable(AiCtx *x, WFlow *f, WTable *t, GError **error) {
  if (!f->readonly && !(t && t->readonly)) return TRUE;
  ERR("this part of the document can only be read");
  return FALSE;
}

static gboolean get_at(Plan *p, JsonObject *j, const char *const *names, AiAt *a, char **name, GError **error) {
  char *at = first_text(j, names);
  if (!at || !*g_strstrip(at)) { g_free(at); ERR("\"%s\" is missing; give an anchor like \"B12\"", names[0]); return FALSE; }
  gboolean ok = ax_parse(&p->x, at, a, error) && writable(&p->x, a->f, a->t, error);
  if (name && ok) *name = at; else g_free(at);
  return ok;
}

static gboolean all_text(Plan *p) {
  if (!p->leaves) { p->leaves = ax_all_leaves(&p->x); p->paras = ax_paras(&p->x, p->leaves); }
  return TRUE;
}

static char *places(Plan *p, GArray *lv, GArray *q) {
  GString *s = g_string_new(NULL);
  int last = -1, n = 0;
  for (guint i = 0; i + 2 < q->len; i += 3) {
    int k = g_array_index(q, int, i);
    if (k == last) continue;
    if (++n > 8) { g_string_append(s, " ..."); break; }
    char *a = ax_anchor(&p->x, g_array_index(lv, AiLeaf, k).f, g_array_index(lv, AiLeaf, k).block);
    g_string_append_printf(s, "%s%s", s->len ? ", " : "", a);
    g_free(a);
    last = k;
  }
  return g_string_free(s, FALSE);
}

static void where_add(GArray *w, WFlow *f, int block, int op) { Where q = {f, block, op, NULL, NULL, 0}; g_array_append_val(w, q); }

static GArray *find_regions(Plan *p, Op *o, const AiAt *a, const char *at, const char *quote, gboolean all, GArray **leaves, GPtrArray **paras, GError **error) {
  if (a) { *leaves = ax_leaves(&p->x, a); *paras = ax_paras(&p->x, *leaves); }
  else { all_text(p); *leaves = g_array_ref(p->leaves); *paras = g_ptr_array_ref(p->paras); }
  GArray *q = ax_quote(&p->x, *paras, quote, &o->loose);
  char *shown = ax_cut(quote, 80);
  gboolean ok = FALSE;
  if (!q->len) {
    if (strchr(quote, '\n')) ERR("\"%s\" was not found: a quote must lie inside one paragraph; use one operation per paragraph", shown);
    else if (a && (*leaves)->len == 1) {
      char *t = block_text(&p->x, g_array_index(*leaves, AiLeaf, 0).f, g_array_index(*leaves, AiLeaf, 0).block), *c = ax_cut(t, 500);
      all_text(p);
      GArray *els = ax_quote(&p->x, p->paras, quote, NULL);
      char *w = els->len ? places(p, p->leaves, els) : NULL;
      ERR("\"%s\" is not in %s%s%s. %s says: %s", shown, at, w ? ", but in " : "", w ? w : "", at, c);
      g_free(w); g_free(t); g_free(c);
      g_array_unref(els);
    } else ERR("\"%s\" was not found%s%s; copy the words exactly as read shows them", shown, a ? " in " : "", a ? at : "");
  } else if (q->len > 3 && !all) {
    char *w = places(p, *leaves, q);
    ERR("\"%s\" occurs %u times (%s); give \"at\", a longer quote, or \"all\":true", shown, q->len / 3, w);
    g_free(w);
  } else if (q->len > 30000) ERR("\"%s\" occurs too often", shown);
  else ok = TRUE;
  g_free(shown);
  for (guint i = 0; ok && i < q->len; i += 3) {
    AiLeaf *l = &g_array_index(*leaves, AiLeaf, g_array_index(q, int, i));
    GArray *e = (*paras)->pdata[g_array_index(q, int, i)];
    if (!writable(&p->x, l->f, NULL, error)) { ok = FALSE; break; }
    reg_add(o, l->f, ELS(e, g_array_index(q, int, i + 1)).off, ELS(e, g_array_index(q, int, i + 2) - 1).off + 1);
  }
  if (!ok) g_clear_pointer(&q, g_array_unref);
  return q;
}

static gboolean plan_replace(Plan *p, JsonObject *j, int no, GError **error) {
  char *find = TEXT_OF(j, "find", "old", "quote", "search"), *with = TEXT_OF(j, "replace", "with", "new", "text");
  char *at = TEXT_OF(j, "at");
  Op *o = op_new(p, O_REPLACE, no);
  GArray *lv = NULL, *q = NULL;
  GPtrArray *ps = NULL;
  AiAt a;
  gboolean ok = FALSE, all = od_js_bool(j, "all", FALSE);
  if (!find || !*find) ERR("\"find\" is missing: the exact old words; to rewrite a whole paragraph use set_text");
  else if (!with) ERR("\"replace\" is missing: the new words (\"\" deletes the old ones)");
  else if (!text_ok(p, find, error) || !text_ok(p, with, error)) ;
  else if (at && *at && !ax_parse(&p->x, at, &a, error)) ;
  else if ((q = find_regions(p, o, at && *at ? &a : NULL, at, find, all, &lv, &ps, error))) {
    ok = TRUE;
    o->ch = ax_chars(&p->x, with, !strchr(find, '*') || o->loose, o->links);
    GString *n = g_string_new(NULL);
    chars_text(&p->x, n, o->ch);
    for (guint i = 0; p->out && i < q->len && i < 600; i += 3) {
      AiLeaf *l = &g_array_index(lv, AiLeaf, g_array_index(q, int, i));
      GArray *e = ps->pdata[g_array_index(q, int, i)];
      int s = g_array_index(q, int, i + 1), z = g_array_index(q, int, i + 2), c0 = MAX(0, s - 40), c1 = MIN((int)e->len, z + 40);
      char *name = ax_anchor(&p->x, l->f, l->block), *b = ax_text(&p->x, e, c0, c1), *h = ax_text(&p->x, e, c0, s), *t = ax_text(&p->x, e, z, c1);
      char *bf = g_strconcat(c0 ? "\xe2\x80\xa6" : "", b, c1 < (int)e->len ? "\xe2\x80\xa6" : "", NULL);
      char *af = g_strconcat(c0 ? "\xe2\x80\xa6" : "", h, n->str, t, c1 < (int)e->len ? "\xe2\x80\xa6" : "", NULL);
      change(p, name, bf, af);
      g_free(name); g_free(b); g_free(h); g_free(t); g_free(bf); g_free(af);
    }
    g_string_free(n, TRUE);
  }
  if (q) g_array_unref(q);
  if (lv) g_array_unref(lv);
  if (ps) g_ptr_array_unref(ps);
  g_free(find); g_free(with); g_free(at);
  return ok;
}

static gboolean plan_set(Plan *p, JsonObject *j, int no, GError **error) {
  AiAt a;
  char *at = NULL, *text = TEXT_OF(j, "text", "replace", "value", "new", "content");
  gboolean ok = FALSE;
  Op *o = op_new(p, O_SET, no);
  if (!text) { ERR("\"text\" is missing: the whole new text"); return FALSE; }
  if (!get_at(p, j, (const char *const[]){"at", "block", "cell", NULL}, &a, &at, error) || !text_ok(p, text, error)) goto out;
  WCell *c = a.t && a.kind == AT_CELLS && a.s.r0 == a.s.r1 && a.s.c0 == a.s.c1 ? wtab_at(a.t, a.s.r0, a.s.c0) : NULL;
  if (c) { a.f = c->flow; a.b0 = 0; a.b1 = ax_count(&p->x, a.f) - 1; a.t = NULL; a.root = TRUE; }
  if (a.t) { ERR("%s is a table: set one cell (\"%s.R1C1\"), or use insert_rows / delete", at, at); goto out; }
  if (!a.root && a.b0 != a.b1) { ERR("set_text changes one paragraph, \"%s\" is several; use one operation for each", at); goto out; }
  if (a.root && a.f == p->d->body) { ERR("\"at\" must name one paragraph, like \"B12\""); goto out; }
  o->cell = a.root;
  int s, z;
  ax_block_range(&p->x, a.f, a.b0, &s, &z);
  reg_add(o, a.f, s, -1);
  o->paras = parse_text(p, text, o->links);
  if (!o->paras->len) { Para *q = g_new0(Para, 1); q->ch = g_array_new(FALSE, FALSE, sizeof(AiCh)); g_ptr_array_add(o->paras, q); }
  Para *q = o->paras->pdata[0];
  if (q->k == K_BREAK) { ERR("a page break is inserted with {\"op\":\"insert\",\"before\":\"%s\",\"text\":\"[page break]\"}", at); goto out; }
  if (q->k == K_TABLE && !o->cell) { ERR("a table is inserted with insert_table"); goto out; }
  for (guint i = 0; i < o->paras->len; i++) {
    Para *k = o->paras->pdata[i];
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(a.f->b, &it, g_array_index(o->reg, Reg, 0).a);
    WProps pp;
    we_para_props(p->d, &it, &pp);
    AiList l = ax_list(&p->x, a.f, a.b0, NULL, &pp);
    GArray *e = ax_para(&p->x, a.f, a.b0);
    guint32 c0 = e && e->len ? ELS(e, 0).c : 0;
    if (e) g_array_unref(e);
    gboolean literal = (k->k == K_NUMBER && (l != LK_NUMBER) && (!i || o->cell)) || (k->k == K_BULLET && l == LK_NONE && (c0 == '-' || c0 == '*' || c0 == 0x2022 || o->cell)) ||
                       (k->k == K_TABLE && o->cell) || (k->k == K_HEAD && o->cell);
    if (literal) {
      char **ln = g_strsplit(text, "\n", -1);
      int n = -1, x;
      for (x = 0; ln[x]; x++) if (*g_strstrip(ln[x]) && ++n == (int)i) break;
      k->k = K_SAME;
      if (k->ch) g_array_unref(k->ch);
      k->ch = ax_chars(&p->x, ln[x] ? ln[x] : "", TRUE, o->links);
      g_clear_pointer(&k->rows, g_ptr_array_unref);
      g_strfreev(ln);
    } else if ((k->k == K_NUMBER && l == LK_NUMBER) || (k->k == K_BULLET && l == LK_BULLET)) k->k = K_SAME;
    else if (k->k == K_HEAD && !i && ax_heading(p->d, ax_style(p->d, &it)) == k->level) k->k = K_SAME;
  }
  for (int b = a.b0; b <= (o->cell ? a.b1 : a.b0); b++) where_add(p->set, a.f, b, no);
  if (p->out) {
    GString *bf = g_string_new(NULL), *af = g_string_new(NULL);
    for (int b = a.b0; b <= a.b1; b++) { char *t = block_text(&p->x, a.f, b); g_string_append_printf(bf, "%s%s", b > a.b0 ? " \xc2\xb6 " : "", t); g_free(t); }
    for (guint i = 0; i < o->paras->len; i++) { if (i) g_string_append(af, " \xc2\xb6 "); Para *k = o->paras->pdata[i]; if (k->ch) chars_text(&p->x, af, k->ch); }
    change(p, at, bf->str, af->str);
    g_string_free(bf, TRUE);
    g_string_free(af, TRUE);
  }
  ok = TRUE;
out:
  g_free(at);
  g_free(text);
  return ok;
}

static gboolean plan_pos(Plan *p, Op *o, JsonObject *j, AiAt *a, char **name, GError **error) {
  char *at = TEXT_OF(j, "after", "insert_after");
  o->after = TRUE;
  if (!at && (at = TEXT_OF(j, "before", "insert_before"))) o->after = FALSE;
  if (!at && (at = TEXT_OF(j, "at", "position")) && !g_ascii_strcasecmp(g_strstrip(at), "start")) o->after = FALSE;
  if (!at) { ERR("say where: \"after\":\"B12\", \"before\":\"B12\" or \"after\":\"end\""); return FALSE; }
  g_strstrip(at);
  gboolean end = !g_ascii_strcasecmp(at, "end"), start = !g_ascii_strcasecmp(at, "start") || !g_ascii_strcasecmp(at, "beginning") || !strcmp(at, "B0") || !strcmp(at, "0");
  if (start) o->after = FALSE;
  gboolean ok = ax_parse(&p->x, end || start ? "" : at, a, error) && writable(&p->x, a->f, a->t, error);
  *name = at;
  return ok;
}

static gboolean pos_mark(Plan *p, Op *o, const AiAt *a) {
  GArray *s = ax_starts(&p->x, a->f);
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_line(a->f->b, &it, AX_START(s, o->after ? a->b1 + 1 : a->b0));
  if (o->after && a->b1 + 2 == (int)s->len && gtk_text_buffer_get_line_count(a->f->b) <= AX_START(s, a->b1 + 1)) gtk_text_buffer_get_end_iter(a->f->b, &it);
  reg_add(o, a->f, gtk_text_iter_get_offset(&it), -1);
  return TRUE;
}

static char *val_text(JsonNode *n) {
  if (!JSON_NODE_HOLDS_VALUE(n)) return g_strdup("");
  GType t = json_node_get_value_type(n);
  if (t == G_TYPE_STRING) return g_utf8_make_valid(json_node_get_string(n), -1);
  if (t == G_TYPE_INT64) return g_strdup_printf("%" G_GINT64_FORMAT, json_node_get_int(n));
  if (t == G_TYPE_BOOLEAN) return g_strdup(json_node_get_boolean(n) ? "true" : "false");
  char b[G_ASCII_DTOSTR_BUF_SIZE];
  return g_strdup(g_ascii_formatd(b, sizeof b, "%.12g", json_node_get_double(n)));
}

static GPtrArray *get_rows(Plan *p, JsonObject *j, int max_cols, GError **error) {
  JsonArray *a = od_js_arr(j, "rows");
  if (!a) a = od_js_arr(j, "values");
  if (!a) a = od_js_arr(j, "cells");
  if (!a || !json_array_get_length(a)) { ERR("\"rows\" is missing: a list of rows, each a list of cell texts: [[\"a\",\"b\"],[\"c\",\"d\"]]"); return NULL; }
  guint n = json_array_get_length(a);
  if (n > 1000) { ERR("at most 1000 rows in one operation"); return NULL; }
  GPtrArray *r = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
  gboolean flat = !JSON_NODE_HOLDS_ARRAY(json_array_get_element(a, 0));
  for (guint i = 0; i < (flat ? 1 : n); i++) {
    JsonNode *e = json_array_get_element(a, i);
    GPtrArray *row = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(r, row);
    JsonArray *c = flat ? a : JSON_NODE_HOLDS_ARRAY(e) ? json_node_get_array(e) : NULL;
    if (!c) { ERR("row %u must be a list of cell texts", i + 1); goto bad; }
    if (flat && n == 1 && JSON_NODE_HOLDS_VALUE(e) && json_node_get_value_type(e) == G_TYPE_STRING && is_row(json_node_get_string(e))) {
      g_ptr_array_unref(row);
      r->pdata[r->len - 1] = row = split_row(json_node_get_string(e));
    } else for (guint k = 0; k < json_array_get_length(c) && k < 100; k++) g_ptr_array_add(row, val_text(json_array_get_element(c, k)));
    if ((int)row->len > max_cols) { ERR("row %u has %u cells, the table has %d columns", i + 1, row->len, max_cols); goto bad; }
    for (guint k = 0; k < row->len; k++) if (!text_ok(p, row->pdata[k], error)) goto bad;
  }
  return r;
bad:
  g_ptr_array_unref(r);
  return NULL;
}

static char *rows_text(GPtrArray *rows, guint i) {
  GString *s = g_string_new(NULL);
  GPtrArray *r = rows->pdata[i];
  for (guint k = 0; k < r->len; k++) g_string_append_printf(s, "%s%s", k ? " | " : "", (char *)r->pdata[k]);
  return g_string_free(s, FALSE);
}

static gboolean plan_insert(Plan *p, JsonObject *j, int no, gboolean table, GError **error) {
  Op *o = op_new(p, O_INSERT, no);
  AiAt a;
  char *at = NULL, *text = NULL, *style = NULL;
  gboolean ok = FALSE;
  if (!plan_pos(p, o, j, &a, &at, error)) goto out;
  if (a.t && a.kind != AT_BLOCKS && !(a.kind == AT_CELLS)) { ERR("\"%s\" is inside a table; use insert_rows or insert_column there", at); goto out; }
  if (a.t && a.kind == AT_CELLS) {
    WCell *c = wtab_at(a.t, a.s.r0, a.s.c0);
    if (!c) { ERR("there is no cell at \"%s\"", at); goto out; }
    a.f = c->flow; a.b0 = 0; a.b1 = ax_count(&p->x, a.f) - 1; a.t = NULL;
  }
  if (table) {
    GPtrArray *rows = get_rows(p, j, 63, error);
    if (!rows) goto out;
    guint w = 0;
    for (guint i = 0; i < rows->len; i++) w = MAX(w, ((GPtrArray *)rows->pdata[i])->len);
    if (!w) { g_ptr_array_unref(rows); ERR("the rows are empty"); goto out; }
    Para *q = g_new0(Para, 1);
    q->k = K_TABLE;
    q->rows = rows;
    o->paras = g_ptr_array_new_with_free_func(para_free);
    g_ptr_array_add(o->paras, q);
  } else {
    text = TEXT_OF(j, "text", "content", "paragraphs", "replace");
    if (!text) { ERR("\"text\" is missing: the paragraphs to insert, one per line"); goto out; }
    if (!text_ok(p, text, error)) goto out;
    o->paras = parse_text(p, text, o->links);
    style = od_js_text(j, "style");
    if (style && *style) {
      PKind k;
      int l;
      const char *id = NULL;
      if (!style_named(p->d, style, &k, &l, &id)) { char *s = style_list(p->d); ERR("no style \"%s\"; styles: %s", style, s); g_free(s); goto out; }
      for (guint i = 0; i < o->paras->len; i++) {
        Para *q = o->paras->pdata[i];
        if (q->k == K_TABLE || q->k == K_BREAK) continue;
        int keep = (k == K_BULLET || k == K_NUMBER) && q->k == k ? q->level : l;
        q->k = k; q->level = keep; q->style = id;
      }
    }
    if (!o->paras->len) { ERR("\"text\" is empty"); goto out; }
  }
  for (guint i = 0; i < o->paras->len; i++) {
    Para *q = o->paras->pdata[i];
    if (q->k == K_SAME) q->k = K_BODY;
    if (q->k == K_BREAK && a.f != p->d->body) { ERR("a page break can only stand in the main text"); goto out; }
    if (q->k == K_TABLE) { guint w = 0; for (guint k = 0; k < q->rows->len; k++) w = MAX(w, ((GPtrArray *)q->rows->pdata[k])->len); if (w > 63) { ERR("a table can have at most 63 columns"); goto out; } }
    if (!p->out) continue;
    GString *s = g_string_new(NULL);
    if (q->ch) chars_text(&p->x, s, q->ch);
    else if (q->k == K_BREAK) g_string_append_printf(s, "[%s]", _("разрыв страницы"));
    else for (guint r = 0; r < q->rows->len && s->len < 300; r++) { char *t = rows_text(q->rows, r); g_string_append_printf(s, "%s%s", r ? " / " : "", t); g_free(t); }
    char *n = g_strdup_printf("%s %s", o->after ? _("после") : _("перед"), at);
    change(p, n, "", s->str);
    g_free(n);
    g_string_free(s, TRUE);
  }
  ok = pos_mark(p, o, &a);
out:
  g_free(at); g_free(text); g_free(style);
  return ok;
}

static gboolean plan_delete(Plan *p, JsonObject *j, int no, GError **error) {
  Op *o = op_new(p, O_DELETE, no);
  AiAt a;
  char *at = NULL, *quote = TEXT_OF(j, "quote", "find");
  if (quote && *quote) { g_free(quote); ERR("to delete words use {\"op\":\"replace\",\"find\":\"the words\",\"replace\":\"\"}; delete removes whole paragraphs, rows or columns"); return FALSE; }
  g_free(quote);
  if (!get_at(p, j, (const char *const[]){"at", "block", "row", "column", NULL}, &a, &at, error)) return FALSE;
  if (a.t && a.kind == AT_CELLS) {
    GArray *lv = ax_leaves(&p->x, &a);
    for (guint i = 0; i < lv->len; i++) {
      AiLeaf *l = &g_array_index(lv, AiLeaf, i);
      int s, z;
      ax_block_range(&p->x, l->f, l->block, &s, &z);
      reg_add(o, l->f, s, -1);
      where_add(p->set, l->f, l->block, no);
      char *n = ax_anchor(&p->x, l->f, l->block), *t = block_text(&p->x, l->f, l->block);
      change(p, n, t, "");
      g_free(n); g_free(t);
    }
    o->cell = TRUE;
    g_array_unref(lv);
    g_free(at);
    return TRUE;
  }
  int rows = a.t ? a.t->rows->len : 0, cols = a.t ? wtab_ncols(a.t) : 0;
  if (a.t && ((a.kind == AT_ROWS && a.s.r0 == 0 && a.s.r1 == rows - 1) || (a.kind == AT_COLS && a.s.c0 == 0 && a.s.c1 == cols - 1))) a.kind = AT_BLOCKS;
  if (a.t && a.kind != AT_BLOCKS) {
    o->t = a.t;
    o->to = wo_ref(a.t->obj);
    if (a.kind == AT_ROWS) {
      o->rowv = g_ptr_array_new();
      for (int r = a.s.r0; r <= a.s.r1; r++) {
        Where w = {a.f, -1, no, a.t->rows->pdata[r], a.t, 0};
        g_array_append_val(p->gone, w);
        g_ptr_array_add(o->rowv, w.row);
      }
    } else {
      o->colv = g_array_new(FALSE, FALSE, sizeof(int));
      for (int c = a.s.c0; c <= a.s.c1; c++) { Where w = {a.f, -1, no, NULL, a.t, c}; g_array_append_val(p->gone, w); g_array_append_val(o->colv, c); }
    }
    for (int r = a.s.r0; p->out && r <= a.s.r1; r++) {
      GString *s = g_string_new(NULL);
      for (int c = a.s.c0; c <= a.s.c1 && s->len < 400; c++) {
        WCell *cl = wtab_at(a.t, r, c);
        char *t = cl && cl->col == c ? block_text(&p->x, cl->flow, 0) : NULL;
        g_string_append_printf(s, "%s%s", c > a.s.c0 ? " | " : "", t ? t : "");
        g_free(t);
      }
      char *n = ax_anchor(&p->x, a.f, a.b0), *m = g_strdup_printf("%s.R%d", n, r + 1);
      change(p, m, s->str, "");
      g_free(n); g_free(m);
      g_string_free(s, TRUE);
    }
    g_free(at);
    return TRUE;
  }
  for (int b = a.b0; b <= a.b1; b++) {
    int s, z;
    ax_block_range(&p->x, a.f, b, &s, &z);
    reg_add(o, a.f, s, -1);
    where_add(p->gone, a.f, b, no);
    if (!p->out || b - a.b0 > 200) continue;
    char *n = ax_anchor(&p->x, a.f, b), *t = block_text(&p->x, a.f, b);
    change(p, n, t, "");
    g_free(n); g_free(t);
  }
  g_free(at);
  return TRUE;
}

static char *colour(const char *s, GError **error) {
  char *t = g_ascii_strdown(s, -1);
  g_strstrip(t);
  GdkRGBA c;
  char *r = NULL;
  if (!*t || !strcmp(t, "none") || !strcmp(t, "auto") || !strcmp(t, "default") || !strcmp(t, "automatic") || !strcmp(t, "false") || !strcmp(t, "transparent")) r = g_strdup("");
  else {
    if (strlen(t) == 6 && strspn(t, "0123456789abcdef") == 6) { char *u = g_strconcat("#", t, NULL); g_free(t); t = u; }
    if (gdk_rgba_parse(&c, t)) r = g_strdup_printf("%02X%02X%02X", (int)(c.red * 255 + .5), (int)(c.green * 255 + .5), (int)(c.blue * 255 + .5));
    else ERR("\"%s\" is not a colour; use \"#C00000\" or a name like \"red\"", s);
  }
  g_free(t);
  return r;
}

static int tri(JsonObject *j, const char *name) { return json_object_has_member(j, name) ? od_js_bool(j, name, TRUE) : -1; }

static gboolean plan_format(Plan *p, JsonObject *j, int no, GError **error) {
  Op *o = op_new(p, O_FORMAT, no);
  AiAt a = {0};
  char *at = TEXT_OF(j, "at"), *quote = TEXT_OF(j, "quote", "find"), *s = NULL;
  gboolean ok = FALSE, any = FALSE;
  GString *what = g_string_new(NULL);
  JsonObject *f = od_js_obj(j, "format");
  GArray *lv = NULL, *q = NULL;
  GPtrArray *ps = NULL;
  if (!f) f = j;
#define SAY(...) (g_string_append(what, what->len ? ", " : ""), g_string_append_printf(what, __VA_ARGS__))
  if (quote && !*quote) g_clear_pointer(&quote, g_free);
  if ((!at || !*at) && !quote) { ERR("\"at\" is missing; give an anchor like \"B12\""); goto out; }
  if (at && *at && (!ax_parse(&p->x, at, &a, error) || !writable(&p->x, a.f, a.t, error))) goto out;
  if ((o->b = tri(f, "bold")) >= 0) SAY("%s", o->b ? _("полужирный") : _("без полужирного"));
  if ((o->i = tri(f, "italic")) >= 0) SAY("%s", o->i ? _("курсив") : _("без курсива"));
  if ((o->u = tri(f, "underline")) >= 0) SAY("%s", o->u ? _("подчёркнутый") : _("без подчёркивания"));
  if ((o->st = tri(f, "strike")) >= 0) SAY("%s", o->st ? _("зачёркнутый") : _("без зачёркивания"));
  any = what->len > 0;
  if ((s = od_js_text(f, "style")) && *s) {
    if (!style_named(p->d, s, &o->style, &o->style_level, &o->style_id)) { char *l = style_list(p->d); ERR("no style \"%s\"; styles: %s", s, l); g_free(l); goto out; }
    if (quote) { ERR("\"style\" is for whole paragraphs; leave out \"quote\""); goto out; }
    o->has_style = any = TRUE;
    SAY("%s \xc2\xab%s\xc2\xbb", _("стиль"), s);
  }
  g_free(s);
  if ((s = od_js_text(f, "color"))) { if (!(o->color = colour(s, error))) goto out; any = TRUE; SAY("%s %s%s", _("цвет"), *o->color ? "#" : "", *o->color ? o->color : "\xe2\x80\x93"); }
  g_free(s);
  if ((s = od_js_text(f, "highlight"))) { if (!(o->hl = colour(s, error))) goto out; any = TRUE; SAY("%s %s%s", _("выделение цветом"), *o->hl ? "#" : "", *o->hl ? o->hl : "\xe2\x80\x93"); }
  g_free(s);
  if ((s = od_js_text(f, "fill"))) {
    if (!(o->fill = colour(s, error))) goto out;
    if (!a.t) { ERR("\"fill\" is for table cells (\"at\":\"B7.R1\"); for text use \"highlight\""); goto out; }
    o->fills = g_array_new(FALSE, FALSE, sizeof(WSel));
    g_array_append_val(o->fills, a.s);
    o->to = wo_ref(a.t->obj);
    any = TRUE;
    SAY("%s %s%s", _("заливка"), *o->fill ? "#" : "", *o->fill ? o->fill : "\xe2\x80\x93");
  }
  g_free(s);
  s = NULL;
  if (json_object_has_member(f, "size")) {
    char *t = od_js_text(f, "size");
    o->size = t ? g_ascii_strtod(t, NULL) : 0;
    g_free(t);
    if (!(o->size >= 1 && o->size <= 400)) { ERR("\"size\" is the font size in points, like 14"); goto out; }
    any = TRUE;
    SAY("%g pt", o->size);
  }
  if ((s = od_js_text(f, "font"))) {
    if (!*g_strstrip(s) || strlen(s) > 80 || strpbrk(s, "<>&\"")) { ERR("\"font\" must be a font name like \"Arial\""); goto out; }
    o->font = g_strdup(s);
    any = TRUE;
    SAY("%s", s);
  }
  g_free(s);
  if ((s = od_js_text(f, "align"))) {
    static const struct { const char *n; int v; } al[] = {{"left", 0}, {"center", 1}, {"centre", 1}, {"middle", 1}, {"right", 2}, {"justify", 3}, {"justified", 3}, {"both", 3}};
    static const char *const ui[] = {N_("по левому краю"), N_("по центру"), N_("по правому краю"), N_("по ширине")};
    for (guint i = 0; i < G_N_ELEMENTS(al); i++) if (!g_ascii_strcasecmp(g_strstrip(s), al[i].n)) o->jc = al[i].v;
    if (o->jc < 0) { ERR("\"align\" is left, center, right or justify"); goto out; }
    any = TRUE;
    SAY("%s", _(ui[o->jc]));
  }
  g_clear_pointer(&s, g_free);
  if ((s = od_js_text(f, "script")) || (s = od_js_text(f, "vertical_align")) || (s = od_js_text(f, "position"))) {
    static const char *const ui[] = {N_("обычный текст"), N_("надстрочный"), N_("подстрочный")};
    g_strstrip(s);
    o->script = !g_ascii_strncasecmp(s, "sup", 3) ? 1 : !g_ascii_strncasecmp(s, "sub", 3) ? 2
              : !g_ascii_strcasecmp(s, "none") || !g_ascii_strcasecmp(s, "normal") || !g_ascii_strcasecmp(s, "baseline") || !g_ascii_strcasecmp(s, "false") ? 0 : -1;
    if (o->script < 0) { ERR("\"script\" is super, sub or none"); goto out; }
    any = TRUE;
    SAY("%s", _(ui[o->script]));
  }
  g_clear_pointer(&s, g_free);
  if (tri(f, "superscript") == 1) { o->script = 1; any = TRUE; SAY("%s", _("надстрочный")); }
  if (tri(f, "subscript") == 1) { o->script = 2; any = TRUE; SAY("%s", _("подстрочный")); }
  if ((s = od_js_text(f, "case"))) {
    static const struct { const char *n; int v; } cs[] = {{"upper", WCASE_UPPER}, {"uppercase", WCASE_UPPER}, {"lower", WCASE_LOWER}, {"lowercase", WCASE_LOWER}, {"title", WCASE_TITLE}, {"titlecase", WCASE_TITLE}, {"capitalize", WCASE_TITLE}};
    static const char *const ui[] = {N_("все строчные"), N_("ВСЕ ПРОПИСНЫЕ"), N_("Каждое Слово С Прописной")};
    for (guint i = 0; i < G_N_ELEMENTS(cs); i++) if (!g_ascii_strcasecmp(g_strstrip(s), cs[i].n)) o->kase = cs[i].v;
    if (o->kase < 0) { ERR("\"case\" is upper, lower or title"); goto out; }
    any = TRUE;
    SAY("%s", _(ui[o->kase]));
  }
  g_clear_pointer(&s, g_free);
  gboolean para = FALSE;
  if (json_object_has_member(f, "line_spacing") || json_object_has_member(f, "line_height")) {
    double v = od_js_num(f, json_object_has_member(f, "line_spacing") ? "line_spacing" : "line_height", -1);
    if (v >= 50 && v <= 500) v /= 100;
    if (!(v >= 0.5 && v <= 5)) { ERR("\"line_spacing\" is a multiple of a single line: 1, 1.15, 1.5 or 2"); goto out; }
    o->line = (int)lround(v * 240);
    para = any = TRUE;
    SAY("%s %g", _("интервал"), v);
  }
  static const char *const spn[] = {"space_before", "space_after"};
  for (int k = 0; k < 2; k++) {
    if (!json_object_has_member(f, spn[k])) continue;
    char *t = od_js_text(f, spn[k]);
    double v = t ? g_ascii_strtod(t, NULL) : -1;
    g_free(t);
    if (!(v >= 0 && v <= 200)) { ERR("\"%s\" is in points, like 0, 6 or 12", spn[k]); goto out; }
    if (k) o->sa = (int)lround(v * 20); else o->sb = (int)lround(v * 20);
    para = any = TRUE;
    SAY("%s %g pt", k ? _("после абзаца") : _("перед абзацем"), v);
  }
  if (json_object_has_member(f, "first_line_indent") || json_object_has_member(f, "indent_first_line")) {
    char *t = od_js_text(f, json_object_has_member(f, "first_line_indent") ? "first_line_indent" : "indent_first_line");
    double v = t ? g_ascii_strtod(t, NULL) : -1;
    if (t && (!g_ascii_strcasecmp(t, "false") || !g_ascii_strcasecmp(t, "none"))) v = 0;
    if (t && !g_ascii_strcasecmp(t, "true")) v = 1.25;
    g_free(t);
    if (!(v >= 0 && v <= 10)) { ERR("\"first_line_indent\" is in cm, like 1.25; 0 = none"); goto out; }
    o->first = (int)lround(v * 1440 / 2.54);
    para = any = TRUE;
    SAY("%s %g cm", _("отступ первой строки"), v);
  }
  if (para && quote) { ERR("line_spacing, space_before, space_after and first_line_indent are for whole paragraphs; leave out \"quote\""); goto out; }
  if (!any) { ERR("nothing to set; give style, bold, italic, underline, strike, color, highlight, size, font, align, fill, script, case, line_spacing, space_before, space_after or first_line_indent"); goto out; }
  if (quote) {
    q = find_regions(p, o, at && *at ? &a : NULL, at, quote, od_js_bool(j, "all", FALSE), &lv, &ps, error);
    if (!q) goto out;
    for (guint i = 0; p->out && i < q->len && i < 600; i += 3) {
      AiLeaf *l = &g_array_index(lv, AiLeaf, g_array_index(q, int, i));
      char *n = ax_anchor(&p->x, l->f, l->block), *t = ax_text(&p->x, ps->pdata[g_array_index(q, int, i)], g_array_index(q, int, i + 1), g_array_index(q, int, i + 2));
      char *c = ax_cut(t, 200), *m = g_strdup_printf("%s (%s)", c, what->str);
      change(p, n, c, m);
      g_free(n); g_free(t); g_free(c); g_free(m);
    }
  } else {
    lv = ax_leaves(&p->x, &a);
    if (lv->len > 20000) { ERR("too many paragraphs at once"); goto out; }
    for (guint i = 0; i < lv->len; i++) {
      AiLeaf *l = &g_array_index(lv, AiLeaf, i);
      int x0, z0;
      ax_block_range(&p->x, l->f, l->block, &x0, &z0);
      reg_add(o, l->f, x0, -1);
    }
    for (int b = a.b0; p->out && !a.t && b <= a.b1 && b < a.b0 + 200; b++) {
      char *n = ax_anchor(&p->x, a.f, b), *t = block_text(&p->x, a.f, b), *c = ax_cut(t, 200), *m = g_strdup_printf("%s (%s)", c, what->str);
      change(p, n, c, m);
      g_free(n); g_free(t); g_free(c); g_free(m);
    }
    if (a.t) change(p, at, "", what->str);
  }
  ok = TRUE;
out:
  g_free(at); g_free(quote); g_free(s);
  if (q) g_array_unref(q);
  if (lv) g_array_unref(lv);
  if (ps) g_ptr_array_unref(ps);
  g_string_free(what, TRUE);
  return ok;
}

static int length_tw(JsonNode *n) {
  if (!n || !JSON_NODE_HOLDS_VALUE(n)) return -1;
  double v;
  char *e = NULL;
  if (json_node_get_value_type(n) == G_TYPE_STRING) {
    const char *t = json_node_get_string(n);
    char *c = g_strdup(t);
    for (char *q = c; *q; q++) if (*q == ',') *q = '.';
    v = g_ascii_strtod(c, &e);
    if (e == c) { g_free(c); return -1; }
    while (*e == ' ') e++;
    double k = !*e || !g_ascii_strcasecmp(e, "cm") ? 1 : !g_ascii_strcasecmp(e, "mm") ? .1 : !g_ascii_strcasecmp(e, "in") || !g_ascii_strcasecmp(e, "inch") || !strcmp(e, "\"") ? 2.54
             : !g_ascii_strcasecmp(e, "pt") ? 2.54 / 72 : -1;
    g_free(c);
    if (k < 0) return -1;
    v *= k;
  } else v = json_node_get_double(n);
  if (!(v >= 0 && v <= 50)) return -1;
  return (int)lround(v * 1440 / 2.54);
}

static gboolean plan_page(Plan *p, JsonObject *j, int no, GError **error) {
  Op *o = op_new(p, O_PAGE, no);
  WDoc *d = p->d;
  JsonObject *f = od_js_obj(j, "page");
  if (!f) f = j;
  char *s = NULL;
  gboolean ok = FALSE;
  int n = wps_count(d);
  o->sect = -1;
  if (json_object_has_member(f, "section")) {
    char *t = od_js_text(f, "section");
    if (t && g_ascii_strcasecmp(t, "all")) {
      int k = atoi(t + (t[0] == 'S' || t[0] == 's'));
      if (k < 1 || k > n) { ERR("no section %s; the document has %d", t, n); g_free(t); goto out; }
      o->sect = k - 1;
    }
    g_free(t);
  }
  WPageSet cur;
  wps_get(d, MAX(0, o->sect), &cur);
  o->page = cur;
  if ((s = od_js_text(f, "orientation"))) {
    g_strstrip(s);
    if (!g_ascii_strcasecmp(s, "landscape") || !g_ascii_strcasecmp(s, "horizontal")) o->page.land = TRUE;
    else if (!g_ascii_strcasecmp(s, "portrait") || !g_ascii_strcasecmp(s, "vertical")) o->page.land = FALSE;
    else { ERR("\"orientation\" is portrait or landscape"); goto out; }
    o->what |= WPS_ORIENT;
  }
  g_clear_pointer(&s, g_free);
  if ((s = od_js_text(f, "paper")) || (s = od_js_text(f, "size"))) {
    int k = -1;
    for (int i = 0; i < WPS_NPAPERS; i++) if (!g_ascii_strcasecmp(g_strstrip(s), wps_papers[i].name)) k = i;
    if (k < 0) { ERR("\"paper\" is A4, A5, A3, Letter or Legal"); goto out; }
    o->page.w = wps_papers[k].w;
    o->page.h = wps_papers[k].h;
    o->what |= WPS_SIZE;
  }
  g_clear_pointer(&s, g_free);
  JsonNode *m = json_object_get_member(f, "margins");
  if (m && JSON_NODE_HOLDS_OBJECT(m)) {
    JsonObject *mo = json_node_get_object(m);
    static const char *const side[] = {"top", "bottom", "left", "right"};
    int *v[] = {&o->page.top, &o->page.bottom, &o->page.left, &o->page.right};
    for (int i = 0; i < 4; i++) {
      if (!json_object_has_member(mo, side[i])) continue;
      int t = length_tw(json_object_get_member(mo, side[i]));
      if (t < 0) { ERR("margin \"%s\" must be in cm, like 2 or \"2.5 cm\"", side[i]); goto out; }
      *v[i] = t;
    }
    o->what |= WPS_MARGINS;
  } else if (m) {
    s = od_js_text(f, "margins");
    static const char *const names[] = {"normal", "narrow", "wide", "gost"};
    int k = -1, t = -1;
    for (int i = 0; s && i < 4; i++) if (!g_ascii_strcasecmp(g_strstrip(s), names[i])) k = i;
    if (k < 0) t = length_tw(m);
    if (k < 0 && t < 0) { ERR("\"margins\" is normal, narrow, wide, gost, one length in cm for all sides, or {\"top\":2,\"bottom\":2,\"left\":3,\"right\":1.5}"); goto out; }
    if (k >= 0) { o->page.top = wps_margins[k].top; o->page.bottom = wps_margins[k].bottom; o->page.left = wps_margins[k].left; o->page.right = wps_margins[k].right; }
    else o->page.top = o->page.bottom = o->page.left = o->page.right = t;
    o->what |= WPS_MARGINS;
  }
  g_clear_pointer(&s, g_free);
  static const char *const side1[] = {"margin_top", "margin_bottom", "margin_left", "margin_right"};
  int *v1[] = {&o->page.top, &o->page.bottom, &o->page.left, &o->page.right};
  for (int i = 0; i < 4; i++) {
    if (!json_object_has_member(f, side1[i])) continue;
    int t = length_tw(json_object_get_member(f, side1[i]));
    if (t < 0) { ERR("\"%s\" must be in cm, like 2", side1[i]); goto out; }
    *v1[i] = t;
    o->what |= WPS_MARGINS;
  }
  if (json_object_has_member(f, "columns")) {
    gint64 c = od_js_int(f, "columns", 0);
    if (c < 1 || c > 3) { ERR("\"columns\" is 1, 2 or 3"); goto out; }
    o->page.cols = c;
    o->what |= WPS_COLS;
  }
  if ((s = od_js_text(f, "page_numbers"))) {
    g_strstrip(s);
    o->num_where = !g_ascii_strcasecmp(s, "none") || !g_ascii_strcasecmp(s, "false") || !g_ascii_strcasecmp(s, "off") ? 0
                 : !g_ascii_strcasecmp(s, "top") || !g_ascii_strcasecmp(s, "header") ? 1
                 : !g_ascii_strcasecmp(s, "bottom") || !g_ascii_strcasecmp(s, "footer") || !g_ascii_strcasecmp(s, "true") ? 2 : -1;
    if (o->num_where < 0) { ERR("\"page_numbers\" is top, bottom or none"); goto out; }
  }
  g_clear_pointer(&s, g_free);
  if ((s = od_js_text(f, "page_numbers_align"))) {
    g_strstrip(s);
    o->num_jc = !g_ascii_strcasecmp(s, "left") ? 0 : !g_ascii_strcasecmp(s, "center") || !g_ascii_strcasecmp(s, "centre") ? 1 : !g_ascii_strcasecmp(s, "right") ? 2 : -1;
    if (o->num_jc < 0) { ERR("\"page_numbers_align\" is left, center or right"); goto out; }
    if (o->num_where < 0) {
      int jc;
      wps_numbers(d, MAX(0, o->sect), &o->num_where, &jc);
      if (!o->num_where) { ERR("there are no page numbers yet; give \"page_numbers\":\"bottom\" too"); goto out; }
    }
  }
  g_clear_pointer(&s, g_free);
  if (o->num_where > 0 && o->num_jc < 0) o->num_jc = o->num_where == 1 ? 2 : 1;
  if (o->num_where >= 0) {
    static const char *const wn[] = {"none", "top", "bottom"}, *const jn[] = {"left", "center", "right"};
    int w0, j0;
    wps_numbers(d, MAX(0, o->sect), &w0, &j0);
    char *a = w0 ? g_strdup_printf("page numbers %s %s", wn[w0], jn[CLAMP(j0, 0, 2)]) : g_strdup("no page numbers"),
         *b = o->num_where ? g_strdup_printf("page numbers %s %s", wn[o->num_where], jn[o->num_jc]) : g_strdup("no page numbers");
    change(p, _("Номера страниц"), a, b);
    g_free(a); g_free(b);
  }
  if (!o->what && o->num_where < 0) { ERR("nothing to set; give orientation, paper, margins, columns or page_numbers"); goto out; }
  for (int i = o->sect < 0 ? 0 : o->sect; o->what && i < (o->sect < 0 ? n : o->sect + 1); i++) {
    WPageSet a, b;
    wps_get(d, i, &a);
    b = a;
    if (o->what & WPS_SIZE) { int x = MIN(o->page.w, o->page.h), y = MAX(o->page.w, o->page.h); b.w = a.land ? y : x; b.h = a.land ? x : y; }
    if ((o->what & WPS_ORIENT) && o->page.land != (b.w > b.h)) { int t = b.w; b.w = b.h; b.h = t; }
    b.land = b.w > b.h;
    if (o->what & WPS_MARGINS) { b.top = o->page.top; b.bottom = o->page.bottom; b.left = o->page.left; b.right = o->page.right; }
    if (o->what & WPS_COLS) b.cols = o->page.cols;
    if (!wps_margins_fit(&b)) { ERR("these margins leave no room for text on a %.1f x %.1f cm page", b.w * 2.54 / 1440, b.h * 2.54 / 1440); goto out; }
    if (i - (o->sect < 0 ? 0 : o->sect) < 20) {
      char *x = wps_describe(&a), *y = wps_describe(&b), *at = n > 1 ? g_strdup_printf("%s %d", _("Раздел"), i + 1) : g_strdup(_("Страница"));
      change(p, at, x, y);
      g_free(x); g_free(y); g_free(at);
    }
  }
  ok = TRUE;
out:
  g_free(s);
  return ok;
}

static gboolean plan_rows(Plan *p, JsonObject *j, int no, GError **error) {
  Op *o = op_new(p, O_ROWS, no);
  AiAt a;
  char *at = NULL;
  gboolean ok = FALSE;
  if (!plan_pos(p, o, j, &a, &at, error)) goto out;
  if (!a.t || !a.t->rows->len) { char *l = ax_tables(&p->x); ERR("\"%s\" is not a table; give a row like \"B7.R3\"%s%s", at, *l ? "; tables: " : "", l); g_free(l); goto out; }
  gint64 r = od_js_int(j, "after_row", -1);
  if (a.kind == AT_BLOCKS && r >= 0) {
    if (r > a.t->rows->len) { ERR("the table has only %u rows", a.t->rows->len); goto out; }
    o->after = r > 0;
    a.s.r0 = a.s.r1 = MAX(0, (int)r - 1);
  }
  if (a.kind == AT_COLS) { ERR("\"%s\" is a column; use insert_column", at); goto out; }
  if (!(o->vals = get_rows(p, j, wtab_ncols(a.t), error))) goto out;
  o->t = a.t;
  o->to = wo_ref(a.t->obj);
  o->rowv = g_ptr_array_new();
  g_ptr_array_add(o->rowv, a.t->rows->pdata[o->after ? a.s.r1 : a.s.r0]);
  char *n = ax_anchor(&p->x, a.f, a.b0), *m = g_strdup_printf("%s %s.R%d", o->after ? _("после") : _("перед"), n, (o->after ? a.s.r1 : a.s.r0) + 1);
  for (guint i = 0; i < o->vals->len; i++) { char *t = rows_text(o->vals, i); change(p, m, "", t); g_free(t); }
  g_free(n); g_free(m);
  ok = TRUE;
out:
  g_free(at);
  return ok;
}

static gboolean plan_col(Plan *p, JsonObject *j, int no, GError **error) {
  Op *o = op_new(p, O_COL, no);
  AiAt a;
  char *at = NULL;
  gboolean ok = FALSE;
  if (!plan_pos(p, o, j, &a, &at, error)) goto out;
  if (!a.t || !a.t->rows->len || a.kind == AT_ROWS) { char *l = ax_tables(&p->x); ERR("\"%s\" is not a column; give one like \"B7.C2\"%s%s", at, *l ? "; tables: " : "", l); g_free(l); goto out; }
  if (wtab_ncols(a.t) >= 63) { ERR("the table already has the maximum of 63 columns"); goto out; }
  JsonArray *c = od_js_arr(j, "cells");
  if (!c) c = od_js_arr(j, "values");
  if (!c) c = od_js_arr(j, "rows");
  o->vals = g_ptr_array_new_with_free_func(g_free);
  for (guint i = 0; c && i < json_array_get_length(c); i++) {
    JsonNode *n = json_array_get_element(c, i);
    if (JSON_NODE_HOLDS_ARRAY(n) && json_array_get_length(json_node_get_array(n))) n = json_array_get_element(json_node_get_array(n), 0);
    if (i >= a.t->rows->len) { ERR("%u cells for a table with %u rows", json_array_get_length(c), a.t->rows->len); goto out; }
    g_ptr_array_add(o->vals, val_text(n));
    if (!text_ok(p, o->vals->pdata[i], error)) goto out;
  }
  o->t = a.t;
  o->to = wo_ref(a.t->obj);
  o->at = o->after ? a.s.c1 + 1 : a.s.c0;
  GString *s = g_string_new(NULL);
  for (guint i = 0; i < o->vals->len; i++) g_string_append_printf(s, "%s%s", i ? " / " : "", (char *)o->vals->pdata[i]);
  char *n = ax_anchor(&p->x, a.f, a.b0), *m = g_strdup_printf("%s %s.C%d", o->after ? _("после") : _("перед"), n, o->after ? o->at : o->at + 1);
  change(p, m, "", s->len ? s->str : _("новый столбец"));
  g_free(n); g_free(m);
  g_string_free(s, TRUE);
  o->rowv = g_ptr_array_new();
  for (guint i = 0; i < a.t->rows->len; i++) g_ptr_array_add(o->rowv, a.t->rows->pdata[i]);
  ok = TRUE;
out:
  g_free(at);
  return ok;
}

static int gone_by(Plan *p, WFlow *f, int block) {
  for (int depth = 0; f && depth < 14; depth++) {
    for (guint i = 0; i < p->gone->len; i++) {
      Where *w = &g_array_index(p->gone, Where, i);
      if (w->f == f && w->block >= 0 && w->block == block) return w->op;
      if (f->cell && w->t && w->t == f->cell->table &&
          (w->row ? f->cell->row < (int)w->t->rows->len && w->t->rows->pdata[f->cell->row] == w->row && f->cell->rowspan < 2 : w->c == f->cell->col && f->cell->span < 2)) return w->op;
    }
    GtkTextIter it;
    f = wf_parent(f, &it);
    if (f) block = ax_block_of(&p->x, f, gtk_text_iter_get_line(&it));
  }
  return 0;
}

static gboolean reg_cmp_clash(Plan *p, GError **error) {
  for (guint i = 0; i < p->ops->len; i++) {
    Op *o = p->ops->pdata[i];
    if (o->to && o->k != O_DELETE && o->to->anchor) {
      GtkTextIter it;
      GtkTextBuffer *b;
      int g = wo_where(o->to, &b, &it) ? gone_by(p, wf_of(b), ax_block_of(&p->x, wf_of(b), gtk_text_iter_get_line(&it))) : 0;
      if (g) { ERR("op %d: op %d deletes this table", o->no, g); return FALSE; }
    }
    for (guint k = 0; k < o->reg->len; k++) {
      Reg *r = &g_array_index(o->reg, Reg, k);
      int blk = block_at(&p->x, r->f, r->a), g = 0;
      if (o->k == O_DELETE && !o->cell) continue;
      g = gone_by(p, r->f, o->k == O_INSERT ? -2 : blk);
      if (g && g != o->no) { char *n = ax_anchor(&p->x, r->f, blk); ERR("op %d: %s is deleted by op %d; leave one of them out", o->no, n, g); g_free(n); return FALSE; }
      if (o->k == O_INSERT || (o->k == O_FORMAT && !r->z)) continue;
      for (guint w = 0; w < p->set->len; w++) {
        Where *q = &g_array_index(p->set, Where, w);
        if (q->f != r->f || q->block != blk || q->op == o->no) continue;
        char *n = ax_anchor(&p->x, r->f, blk);
        ERR("op %d: %s is already rewritten by op %d; put both changes into one operation", o->no, n, q->op);
        g_free(n);
        return FALSE;
      }
      if (o->k != O_REPLACE || p->ops->len > 400) continue;
      for (guint m = 0; m < i; m++) {
        Op *u = p->ops->pdata[m];
        if (u->k != O_REPLACE || (o->reg->len > 50 && u->reg->len > 50)) continue;
        for (guint n = 0; n < u->reg->len; n++) {
          Reg *v = &g_array_index(u->reg, Reg, n);
          if (v->f != r->f || off_of(v->f->b, v->a) >= off_of(r->f->b, r->z) || off_of(r->f->b, r->a) >= off_of(v->f->b, v->z)) continue;
          ERR("op %d changes the same words as op %d; put both changes into one operation", o->no, u->no);
          return FALSE;
        }
      }
    }
  }
  return TRUE;
}

static gboolean plan(Plan *p, WDoc *d, JsonArray *ops, gboolean preview, GError **error) {
  memset(p, 0, sizeof *p);
  p->d = d;
  ax_init(&p->x, d);
  p->ops = g_ptr_array_new_with_free_func(op_free);
  p->gone = g_array_new(FALSE, FALSE, sizeof(Where));
  p->set = g_array_new(FALSE, FALSE, sizeof(Where));
  if (preview) p->out = json_array_new();
  guint n = ops ? json_array_get_length(ops) : 0;
  if (!d->undo) { ERR("this document cannot be edited"); return FALSE; }
  if (!n) { ERR("no operations given; ops is a list like [{\"op\":\"replace\",\"at\":\"B12\",\"find\":\"old\",\"replace\":\"new\"}]"); return FALSE; }
  if (n > MAX_OPS) { ERR("at most %d operations in one call", MAX_OPS); return FALSE; }
  for (guint i = 0; i < n; i++) {
    JsonObject *j = od_js_at(ops, i);
    GError *e = NULL;
    gboolean ok = FALSE;
    char *k = j ? TEXT_OF(j, "op", "type", "action", "operation") : NULL;
    int no = i + 1;
    if (k) for (char *c = g_strstrip(k); *c; c++) *c = *c == ' ' || *c == '-' ? '_' : g_ascii_tolower(*c);
    if (!j) g_set_error(&e, OD_AI_ERROR, 1, "must be an object like {\"op\":\"replace\", ...}");
    else if (!k) g_set_error(&e, OD_AI_ERROR, 1, "\"op\" is missing: replace, set_text, insert, delete, format, page_setup, insert_rows, insert_column or insert_table");
    else if (!strcmp(k, "replace") || !strcmp(k, "replace_text")) ok = plan_replace(p, j, no, &e);
    else if (!strcmp(k, "set_text") || !strcmp(k, "set") || !strcmp(k, "set_cell") || !strcmp(k, "rewrite") || !strcmp(k, "replace_block")) ok = plan_set(p, j, no, &e);
    else if (!strcmp(k, "insert") || !strcmp(k, "insert_text") || !strcmp(k, "insert_paragraph") || !strcmp(k, "insert_paragraphs") || !strcmp(k, "append")) ok = plan_insert(p, j, no, FALSE, &e);
    else if (!strcmp(k, "insert_table")) ok = plan_insert(p, j, no, TRUE, &e);
    else if (!strcmp(k, "delete") || !strcmp(k, "remove") || !strncmp(k, "delete_", 7)) ok = plan_delete(p, j, no, &e);
    else if (!strcmp(k, "format") || !strcmp(k, "set_style") || !strcmp(k, "style") || !strcmp(k, "set_format")) ok = plan_format(p, j, no, &e);
    else if (!strcmp(k, "insert_rows") || !strcmp(k, "insert_row") || !strcmp(k, "add_rows") || !strcmp(k, "add_row")) ok = plan_rows(p, j, no, &e);
    else if (!strcmp(k, "insert_column") || !strcmp(k, "insert_columns") || !strcmp(k, "add_column")) ok = plan_col(p, j, no, &e);
    else if (!strcmp(k, "page_setup") || !strcmp(k, "page") || !strcmp(k, "set_page") || !strcmp(k, "page_layout")) ok = plan_page(p, j, no, &e);
    else { char *c = ax_cut(k, 40); g_set_error(&e, OD_AI_ERROR, 1, "unknown op \"%s\"; use replace, set_text, insert, delete, format, page_setup, insert_rows, insert_column or insert_table", c); g_free(c); }
    g_free(k);
    if (ok) continue;
    ERR("op %d: %s", no, e ? e->message : "cannot be done");
    g_clear_error(&e);
    return FALSE;
  }
  return reg_cmp_clash(p, error);
}

JsonArray *wai_preview(OdDoc *doc, JsonArray *ops, GError **error) {
  Plan p;
  gboolean ok = plan(&p, doc->priv, ops, TRUE, error);
  JsonArray *r = ok ? g_steal_pointer(&p.out) : NULL;
  plan_clear(&p);
  return r;
}

typedef struct { GPtrArray *p, *r; } Look;

static void look_clear(Look *l) { g_ptr_array_unref(l->p); g_ptr_array_unref(l->r); }
static void look_drop(GPtrArray *a, WKind k) { for (guint i = a->len; i-- > 0; ) if (wt_info(a->pdata[i])->kind == k) g_ptr_array_remove_index(a, i); }
static void look_set(Look *l, GtkTextTag *t) { GPtrArray *a = WK_IS_PARA(wt_info(t)->kind) ? l->p : l->r; look_drop(a, wt_info(t)->kind); g_ptr_array_add(a, t); }

enum { LF_NUM = 1, LF_RUNS = 2, LF_HEAD = 4 };
static Look look_of(AiCtx *x, WFlow *f, int block, int flags) {
  Look l = {g_ptr_array_new(), g_ptr_array_new()};
  GtkTextIter it;
  int a, z, off;
  ax_block_range(x, f, block, &a, &z);
  gtk_text_buffer_get_iter_at_offset(f->b, &it, x->d->has_rev ? z : a);
  GSList *tags = gtk_text_iter_get_tags(&it);
  for (GSList *i = tags; i; i = i->next) {
    WTag *t = wt_info(i->data);
    if (!t || !WK_IS_PARA(t->kind) || t->kind == WK_SECT || t->kind == WK_PB || t->kind == WK_BLOCK || (t->kind == WK_NUM && !(flags & LF_NUM))) continue;
    if (t->kind == WK_PEXTRA && t->x && t->x->page_before > 0) continue;
    g_ptr_array_add(l.p, i->data);
  }
  g_slist_free(tags);
  off = z;
  for (int from = a, best = 0; from < z; ) {
    gtk_text_buffer_get_iter_at_offset(f->b, &it, from);
    gboolean obj = gtk_text_iter_get_child_anchor(&it) != NULL;
    int to = gtk_text_iter_forward_to_tag_toggle(&it, NULL) ? MIN(z, gtk_text_iter_get_offset(&it)) : z;
    GtkTextIter c;
    gtk_text_buffer_get_iter_at_offset(f->b, &c, from);
    if (!obj && to - from > best && !(x->d->has_rev && wr_dead(&c))) { best = to - from; off = from; }
    from = MAX(to, from + 1);
  }
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  tags = gtk_text_iter_get_tags(&it);
  for (GSList *i = tags; i; i = i->next) {
    WTag *t = wt_info(i->data);
    if (!t) continue;
    gboolean take = t->kind == WK_SIZE || t->kind == WK_FONT || t->kind == WK_COLOR || t->kind == WK_REXTRA;
    if (flags & (LF_RUNS | LF_HEAD)) take |= t->kind == WK_BOLD || t->kind == WK_ITALIC || t->kind == WK_UNDERLINE || t->kind == WK_SMALLCAPS;
    if (flags & LF_RUNS) take |= WK_IS_RUN(t->kind) && t->kind != WK_LINK && t->kind != WK_RSTYLE && t->kind != WK_VALIGN;
    if (take) g_ptr_array_add(l.r, i->data);
  }
  g_slist_free(tags);
  return l;
}

static int body_near(AiCtx *x, WFlow *f, int b) {
  int n = ax_count(x, f), weak = -1;
  for (int k = 0; k < 160; k++) {
    int i = k & 1 ? b + k / 2 : b - 1 - k / 2;
    if (i < 0 || i >= n || ax_table(x, f, i)) continue;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_line(f->b, &it, AX_START(ax_starts(x, f), i));
    WStyle *s = ax_style(x->d, &it);
    WProps pp;
    we_para_props(x->d, &it, &pp);
    if (ax_heading(x->d, s) || wn_get(x->d, pp.num_id)) continue;
    gboolean plain = !s || !s->name || !strcmp(s->id, ws_default_para(x->d)) || !g_ascii_strncasecmp(s->name, "body", 4) || !g_ascii_strncasecmp(s->name, "normal", 6);
    int a, z;
    ax_block_range(x, f, i, &a, &z);
    if (z == a || ax_bold_line(x, f, i) || pp.jc == 1 || pp.jc == 2) continue;
    if (plain && z - a >= 60) return i;
    if (weak < 0 && plain) weak = i;
  }
  return weak;
}

static int list_near(AiCtx *x, WFlow *f, int b, AiList kind, int reach) {
  int n = ax_count(x, f);
  for (int k = 0; k < reach * 2; k++) {
    int i = k & 1 ? b + k / 2 : b - 1 - k / 2;
    if (i < 0 || i >= n || ax_table(x, f, i)) continue;
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_line(f->b, &it, AX_START(ax_starts(x, f), i));
    WProps pp;
    we_para_props(x->d, &it, &pp);
    if (ax_list(x, f, i, NULL, &pp) == kind && !ax_heading(x->d, ax_style(x->d, &it))) return i;
  }
  return -1;
}

static Look look_for(AiCtx *x, WFlow *f, int b, const Para *q) {
  WDoc *d = x->d;
  int t = body_near(x, f, b);
  Look l;
  if (q->k == K_HEAD || q->k == K_TITLE) {
    int want = q->k == K_TITLE ? 10 : q->level, n = ax_count(x, d->body), found = -1;
    for (int i = 0; i < n; i++) {
      GtkTextIter it;
      gtk_text_buffer_get_iter_at_line(d->body->b, &it, AX_START(ax_starts(x, d->body), i));
      int s, z;
      if (ax_table(x, d->body, i) || ax_heading(d, ax_style(d, &it)) != want) continue;
      ax_block_range(x, d->body, i, &s, &z);
      if (z > s && (found < 0 || ABS(i - b) < ABS(found - b))) found = i;
    }
    if (found >= 0) return look_of(x, d->body, found, LF_NUM | LF_HEAD);
    char id[16];
    g_snprintf(id, sizeof id, "Heading%d", MIN(want, 3));
    char name[16];
    g_snprintf(name, sizeof name, "heading %d", want);
    WStyle *s = want < 10 ? ws_by_name(d, name) : NULL;
    if (!s) s = ws_ensure_builtin(d, want == 10 ? "Title" : id);
    l = (Look){g_ptr_array_new(), g_ptr_array_new()};
    look_set(&l, wt_str(d, WK_PSTYLE, s ? s->id : ws_default_para(d)));
    if (t >= 0 && s && !s->own.font) {
      Look m = look_of(x, f, t, 0);
      for (guint i = 0; i < m.r->len; i++) if (wt_info(m.r->pdata[i])->kind == WK_FONT) g_ptr_array_add(l.r, m.r->pdata[i]);
      look_clear(&m);
    }
    return l;
  }
  if (q->k == K_STYLE) {
    l = (Look){g_ptr_array_new(), g_ptr_array_new()};
    look_set(&l, wt_str(d, WK_PSTYLE, q->style));
    return l;
  }
  if (q->k == K_BULLET || q->k == K_NUMBER) {
    AiList k = q->k == K_BULLET ? LK_BULLET : LK_NUMBER;
    int i = list_near(x, f, b, k, 1), lvl = q->level;
    if (i < 0 && k == LK_BULLET) i = list_near(x, f, b, k, 400);
    if (i >= 0) {
      GtkTextIter it;
      WProps pp;
      gtk_text_buffer_get_iter_at_line(f->b, &it, AX_START(ax_starts(x, f), i));
      we_para_props(d, &it, &pp);
      int have = pp.ilvl == WUNSET ? 0 : pp.ilvl;
      l = look_of(x, f, i, LF_NUM);
      if (lvl != have && (lvl || i < b - 1 || i > b)) { look_drop(l.p, WK_IND); look_set(&l, wt_num(d, pp.num_id, lvl)); }
      return l;
    }
  }
  if (t >= 0) l = look_of(x, f, t, 0);
  else {
    l = (Look){g_ptr_array_new(), g_ptr_array_new()};
    look_set(&l, wt_str(d, WK_PSTYLE, ws_default_para(d)));
  }
  if (q->k == K_BULLET || q->k == K_NUMBER) {
    WStyle *s = ws_by_name(d, q->k == K_BULLET ? "list bullet" : "list number");
    if (s && s->type == WS_PARA) { g_ptr_array_set_size(l.p, 0); look_set(&l, wt_str(d, WK_PSTYLE, s->id)); }
    look_drop(l.p, WK_IND);
    look_set(&l, wt_num(d, wn_new_list(d, q->k == K_BULLET), q->level));
  }
  if (q->k == K_QUOTE) {
    WStyle *s = ws_by_name(d, "quote");
    if (!s) s = ws_by_name(d, "intense quote");
    if (!s) s = ws_by_name(d, "quotations");
    if (s && s->type == WS_PARA) { g_ptr_array_set_size(l.p, 0); look_drop(l.r, WK_COLOR); look_set(&l, wt_str(d, WK_PSTYLE, s->id)); }
    else { look_set(&l, wt_ind(d, 720, 720, 0)); look_set(&l, wt_bool(d, WK_ITALIC, TRUE)); }
  }
  return l;
}

static void mark_changed(WDoc *d, WFlow *f, int a, int z) { wv_ai_add(d, f, a, z); }

static int tag_chars(WDoc *d, WFlow *f, int a, int z, const AiCh *c, GPtrArray *links) {
  if (a >= z) return 0;
  int more = 0;
  if (c->fmt & FM_BOLD) we_run_at(d, f->b, a, z, WK_BOLD, wt_bool(d, WK_BOLD, TRUE));
  if (c->fmt & FM_ITALIC) we_run_at(d, f->b, a, z, WK_ITALIC, wt_bool(d, WK_ITALIC, TRUE));
  if (c->link >= 0 && c->link < (int)links->len) more = we_link_at(d, f->b, a, z, links->pdata[c->link], TRUE) - z;
  return more;
}

static char *plain(GArray *ch, int a, int z, int *n) {
  GString *s = g_string_new(NULL);
  *n = 0;
  for (int i = a; i < z; i++) if (CHS(ch, i).c < AI_MARK) { g_string_append_unichar(s, CHS(ch, i).c); ++*n; }
  return g_string_free(s, FALSE);
}

void wr_put_text(WDoc *d, WFlow *f, int off, const char *text, int n, int src, int after) {
  GtkTextIter s, e, it;
  GtkTextBuffer *b = f->b;
  gtk_text_buffer_get_iter_at_offset(b, &it, src);
  GSList *tags = gtk_text_iter_get_tags(&it);
  d->internal = TRUE;
  gtk_text_buffer_get_iter_at_offset(b, &s, off);
  gtk_text_buffer_insert(b, &s, text, -1);
  gtk_text_buffer_get_iter_at_offset(b, &s, off);
  gtk_text_buffer_get_iter_at_offset(b, &e, off + n);
  gtk_text_buffer_remove_all_tags(b, &s, &e);
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (!t || t->kind == WK_LABEL || t->kind == WK_INVIS || t->kind == WK_RAWCH || t->kind == WK_PB || t->kind == WK_BLOCK || (t->kind >= WK_INS && t->kind <= WK_PCHG)) continue;
    if ((t->kind == WK_LINK || t->kind == WK_WRAP || t->kind == WK_WRAPIN) && after >= 0) {
      gtk_text_buffer_get_iter_at_offset(b, &it, after + n);
      if (!gtk_text_iter_has_tag(&it, l->data)) continue;
    }
    gtk_text_buffer_apply_tag(b, l->data, &s, &e);
  }
  d->internal = FALSE;
  g_slist_free(tags);
  wr_inserted(d, b, off, n);
}

typedef struct { int a, z; } Tok;

static gboolean word_c(guint32 c) { return c < AI_MARK && (g_unichar_isalnum(c) || g_unichar_ismark(c)); }

static GArray *tokens(GArray *a, int from, int to, gboolean els) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(Tok));
#define C(i) (els ? ELS(a, i).c : CHS(a, i).c)
  for (int i = from; i < to; ) {
    Tok t = {i, i + 1};
    if (word_c(C(i))) while (t.z < to && word_c(C(t.z))) t.z++;
    g_array_append_val(r, t);
    i = t.z;
  }
#undef C
  return r;
}

static gboolean same_c(guint32 o, guint32 n, gboolean loose) {
  if (o == n) return TRUE;
  if (n == ' ') return o == 0xA0 || o == 0x202F || o == 0x2009;
  if (!loose) return FALSE;
  if (n == '"') return o == 0x201C || o == 0x201D || o == 0x201E || o == 0xAB || o == 0xBB;
  if (n == '\'') return o == 0x2018 || o == 0x2019;
  if (n == '-') return o == 0x2011 || o == 0x2013 || o == 0x2014;
  return FALSE;
}

static gboolean tok_eq(GArray *e, const Tok *o, GArray *c, const Tok *n, gboolean loose) {
  if (o->z - o->a != n->z - n->a) return FALSE;
  for (int i = 0; i < o->z - o->a; i++) if (!same_c(ELS(e, o->a + i).c, CHS(c, n->a + i).c, loose)) return FALSE;
  return TRUE;
}

static void delete_els(WDoc *d, WFlow *f, GArray *e, int a, int z, int at, int shift) {
  GtkTextIter s, t;
  for (int i = z - 1; i >= a; ) {
    AiEl *q = &ELS(e, i);
    if (q->kind == EL_OBJ) { i--; continue; }
    int hi = q->off, lo = hi, k = i - 1;
    while (k >= a && ELS(e, k).kind != EL_OBJ && (ELS(e, k).off == lo || (ELS(e, k).off == lo - 1 && (lo - 1 >= at) == (hi >= at)))) lo = ELS(e, k--).off;
    int sh = lo >= at ? shift : 0;
    gtk_text_buffer_get_iter_at_offset(f->b, &s, lo + sh);
    gtk_text_buffer_get_iter_at_offset(f->b, &t, hi + 1 + sh);
    wr_erase(d, f->b, &s, &t);
    i = k;
  }
}

static void edit_text(Plan *p, WFlow *f, int block, int i0, int i1, GArray *ch, GPtrArray *links, gboolean loose, gboolean show) {
  WDoc *d = p->d;
  GArray *e = ax_para(&p->x, f, block);
  if (!e) return;
  i1 = MIN(i1, (int)e->len);
  GArray *o = tokens(e, i0, i1, TRUE), *n = tokens(ch, 0, ch->len, FALSE);
  int on = o->len, nn = n->len, pre = 0, suf = 0;
#define OT(i) g_array_index(o, Tok, i)
#define NT(i) g_array_index(n, Tok, i)
  int *mo = g_new(int, on + 1);
  for (int i = 0; i <= on; i++) mo[i] = -1;
  while (pre < on && pre < nn && tok_eq(e, &OT(pre), ch, &NT(pre), loose)) { mo[pre] = pre; pre++; }
  while (suf < on - pre && suf < nn - pre && tok_eq(e, &OT(on - 1 - suf), ch, &NT(nn - 1 - suf), loose)) { mo[on - 1 - suf] = nn - 1 - suf; suf++; }
  int a = on - pre - suf, b = nn - pre - suf;
  if (a > 0 && b > 0 && (gint64)a * b <= 4000000) {
    guint16 *t = g_new0(guint16, (gsize)(a + 1) * (b + 1));
#define L(i, j) t[(gsize)(i) * (b + 1) + (j)]
    for (int i = a - 1; i >= 0; i--)
      for (int j = b - 1; j >= 0; j--)
        L(i, j) = tok_eq(e, &OT(pre + i), ch, &NT(pre + j), loose) ? L(i + 1, j + 1) + 1 : MAX(L(i + 1, j), L(i, j + 1));
    for (int i = 0, j = 0; i < a && j < b; ) {
      if (tok_eq(e, &OT(pre + i), ch, &NT(pre + j), loose)) { mo[pre + i] = pre + j; i++; j++; }
      else if (L(i + 1, j) >= L(i, j + 1)) i++;
      else j++;
    }
#undef L
    g_free(t);
  }
  for (int again = 1; again; ) {
    again = 0;
    for (int i = 0; i + 1 < on; i++) {
      AiEl *u = &ELS(e, OT(i).z - 1), *v = &ELS(e, OT(i + 1).a);
      if (u->kind == EL_FIELD && v->kind == EL_FIELD && u->off == v->off && (mo[i] < 0) != (mo[i + 1] < 0)) { mo[i] = mo[i + 1] = -1; again = 1; }
    }
  }
  GArray *news = g_array_new(FALSE, FALSE, sizeof(Tok));
  int oi = on, ni = nn;
  while (oi > 0 || ni > 0) {
    if (oi > 0 && mo[oi - 1] == ni - 1 && ni > 0) { oi--; ni--; continue; }
    int os = oi, ns;
    while (os > 0 && mo[os - 1] < 0) os--;
    ns = os > 0 ? mo[os - 1] + 1 : 0;
    int ea = os < on ? OT(os).a : i1, ez = oi > os ? OT(oi - 1).z : ea;
    int ca = ns < nn ? NT(ns).a : (int)ch->len, cz = ni > ns ? NT(ni - 1).z : ca, len;
    char *text = plain(ch, ca, cz, &len);
    int first = -1, at, src, after = -1;
    for (int i = ea; i < ez && first < 0; i++) if (ELS(e, i).kind == EL_TEXT) first = i;
    if (first >= 0) {
      src = ELS(e, first).off;
      if (wr_on(d)) while (first + 1 < ez && ELS(e, first + 1).kind != EL_OBJ) first++;
      at = ELS(e, first).off + 1;
    }
    else {
      int s0, z0;
      ax_block_range(&p->x, f, block, &s0, &z0);
      at = ea > 0 && ea <= (int)e->len ? ELS(e, ea - 1).off + 1 : e->len ? ELS(e, 0).off : z0;
      int k = ea - 1;
      while (k >= 0 && ELS(e, k).kind == EL_OBJ) k--;
      if (k >= 0 && (ea == 0 || ELS(e, ea - 1).c != 0x2028 || ea >= (int)e->len)) src = ELS(e, k).off;
      else { for (k = ea; k < (int)e->len && ELS(e, k).kind == EL_OBJ; ) k++; src = k < (int)e->len ? ELS(e, k).off : z0; }
      after = ea < (int)e->len ? ELS(e, ea).off : z0;
    }
    if (len) wr_put_text(d, f, at, text, len, src, after);
    delete_els(d, f, e, ea, ez, at, len);
    g_free(text);
    if (cz > ca) { Tok t = {ca, cz}; g_array_append_val(news, t); }
    else { Tok t = {ca, ca}; g_array_append_val(news, t); }
    oi = os;
    ni = ns;
  }
  GArray *q = ax_para(&p->x, f, block);
  int *pos = g_new(int, ch->len + 1), k = i0;
  for (guint i = 0; i < ch->len; i++) {
    guint32 c = CHS(ch, i).c;
    int m = k;
    while (m < (int)q->len && ELS(q, m).kind == EL_OBJ && ELS(q, m).c != c) m++;
    if (m < (int)q->len && same_c(ELS(q, m).c, c, TRUE)) { pos[i] = ELS(q, m).off; k = m + 1; } else pos[i] = -1;
  }
  for (guint i = 0; i < ch->len; ) {
    guint j = i + 1;
    AiCh *c = &CHS(ch, i);
    while (j < ch->len && CHS(ch, j).fmt == c->fmt && CHS(ch, j).link == c->link && pos[j] == pos[j - 1] + 1) j++;
    if ((c->fmt || c->link >= 0) && pos[i] >= 0) {
      int more = tag_chars(d, f, pos[i], pos[j - 1] + 1, c, links);
      for (guint m = i; more && m < ch->len; m++) if (pos[m] >= 0) pos[m] += more;
    }
    i = j;
  }
  if (show && news->len) {
    int s0, z0, lo = G_MAXINT, hi = -1;
    ax_block_range(&p->x, f, block, &s0, &z0);
    for (guint i = 0; i < news->len; i++) {
      Tok *t = &g_array_index(news, Tok, i);
      int from = -1, to = -1;
      for (int c = t->a; c < t->z; c++) if (pos[c] >= 0) { if (from < 0) from = pos[c]; to = pos[c] + 1; }
      if (from < 0) { from = t->a < (int)ch->len && pos[t->a] >= 0 ? pos[t->a] : t->a > 0 && pos[t->a - 1] >= 0 ? pos[t->a - 1] + 1 : k < (int)q->len ? ELS(q, k).off : z0; to = from; }
      if (news->len <= 4) mark_changed(d, f, from, to);
      lo = MIN(lo, from); hi = MAX(hi, to);
    }
    if (news->len > 4) mark_changed(d, f, lo, hi);
  }
#undef OT
#undef NT
  g_free(pos);
  g_array_unref(q);
  g_array_unref(news);
  g_free(mo);
  g_array_unref(o);
  g_array_unref(n);
  g_array_unref(e);
}

static int insert_para(Plan *p, WFlow *f, int off, GArray *ch, const Look *l, GPtrArray *links) {
  WDoc *d = p->d;
  int n;
  char *t = ch ? plain(ch, 0, ch->len, &n) : g_strdup(""), *u = g_strconcat(t, "\n", NULL);
  if (!ch) n = 0;
  GtkTextIter s, e;
  d->internal = TRUE;
  gtk_text_buffer_get_iter_at_offset(f->b, &s, off);
  gtk_text_buffer_insert(f->b, &s, u, -1);
  gtk_text_buffer_get_iter_at_offset(f->b, &s, off);
  gtk_text_buffer_get_iter_at_offset(f->b, &e, off + n + 1);
  gtk_text_buffer_remove_all_tags(f->b, &s, &e);
  for (int k = 0; l && k < 2; k++) {
    GPtrArray *a = k ? l->r : l->p;
    for (guint i = 0; i < a->len; i++) gtk_text_buffer_apply_tag(f->b, a->pdata[i], &s, &e);
  }
  d->internal = FALSE;
  wr_inserted(d, f->b, off, n + 1);
  for (int i = 0, o = off; ch && i < (int)ch->len; ) {
    int j = i, m = 0;
    while (j < (int)ch->len && CHS(ch, j).fmt == CHS(ch, i).fmt && CHS(ch, j).link == CHS(ch, i).link) m += CHS(ch, j++).c < AI_MARK;
    tag_chars(d, f, o, o + m, &CHS(ch, i), links);
    o += m;
    i = j;
  }
  g_free(t);
  g_free(u);
  ax_changed(&p->x);
  return off + n + 1;
}

static void fill_cell(Plan *p, WCell *c, const char *text, gboolean bold) {
  GPtrArray *links = g_ptr_array_new_with_free_func(g_free);
  char **ln = g_strsplit(text, "\n", 200);
  wu_attach(p->d, c->buf);
  for (int i = 0, k = 0; ln[i]; i++) {
    g_strstrip(ln[i]);
    if (!*ln[i] && (k || ln[i + 1])) continue;
    GArray *ch = ax_chars(&p->x, ln[i], TRUE, links);
    if (bold) for (guint m = 0; m < ch->len; m++) CHS(ch, m).fmt |= FM_BOLD;
    if (!k) edit_text(p, c->flow, 0, 0, 0, ch, links, FALSE, FALSE);
    else {
      Look l = look_of(&p->x, c->flow, 0, LF_NUM | LF_RUNS);
      GtkTextIter it;
      gtk_text_buffer_get_iter_at_line(c->buf, &it, k);
      insert_para(p, c->flow, gtk_text_iter_get_offset(&it), ch, &l, links);
      look_clear(&l);
    }
    k++;
    g_array_unref(ch);
  }
  g_strfreev(ln);
  g_ptr_array_unref(links);
}

static WTable *table_near(AiCtx *x, WFlow *f, int b) {
  int n = ax_count(x, f);
  for (int k = 0; k < 2 * n && k < 4000; k++) {
    int i = k & 1 ? b + k / 2 : b - 1 - k / 2;
    WTable *t = i >= 0 && i < n ? ax_table(x, f, i) : NULL;
    if (!t || t->readonly || t->rows->len < 2 || wtab_ncols(t) < 2) continue;
    gboolean ok = t->obj && !t->obj->floating;
    for (guint r = 0; ok && r < t->rows->len && r < 40; r++) { WRow *w = t->rows->pdata[r]; if (!w->cells->len) ok = FALSE; for (guint c = 0; ok && c < w->cells->len; c++) { WCell *q = w->cells->pdata[c]; if (q->vmerge || q->span > 1) ok = FALSE; } }
    if (ok) return t;
  }
  return NULL;
}

static int insert_tab(Plan *p, WFlow *f, int off, int block, GPtrArray *rows) {
  WDoc *d = p->d;
  int cols = 1;
  for (guint i = 0; i < rows->len; i++) cols = MAX(cols, (int)((GPtrArray *)rows->pdata[i])->len);
  WTable *like = table_near(&p->x, f, block);
  if (!like && f != d->body) like = table_near(&p->x, d->body, 0);
  int t0 = body_near(&p->x, f, block);
  int width = f->cell ? (int)(f->cell->cw * 15) : (int)(d->pg_w - d->mar_l - d->mar_r);
  WPart *was = d->build_part;
  if (!f->cell && f == d->body) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
    int line = gtk_text_iter_get_line(&it);
    for (guint i = 0; i < d->sects->len; i++) { WSect *s = d->sects->pdata[i]; if (line <= s->end_line || i + 1 == d->sects->len) { if (s->col_w[0] > 0) width = s->col_w[0] * 15; break; } }
  }
  width = MAX(width, 1000);
  d->build_part = f->part;
  WObj *o = wo_new(WO_TABLE);
  gboolean was_load = d->loading;
  d->loading = TRUE;
  o->table = like ? wtab_new_like(d, like, rows->len, cols, width) : wtab_new_simple(d, rows->len, cols, width);
  if (!like) o->table->ind = d->compat < 15 && !f->cell ? 108 : 0;
  double *part = g_new0(double, cols), sum = 0;
  Look l = t0 >= 0 ? look_of(&p->x, f, t0, 0) : (Look){g_ptr_array_new(), g_ptr_array_new()};
  for (guint r = 0; r < rows->len; r++) {
    GPtrArray *v = rows->pdata[r];
    WRow *row = o->table->rows->pdata[r];
    for (guint c = 0; c < row->cells->len; c++) {
      WCell *cell = row->cells->pdata[c];
      GtkTextIter s, e;
      gtk_text_buffer_get_bounds(cell->buf, &s, &e);
      if (!like) {
        gtk_text_buffer_remove_all_tags(cell->buf, &s, &e);
        gtk_text_buffer_apply_tag(cell->buf, wt_str(d, WK_PSTYLE, ws_default_para(d)), &s, &e);
        gtk_text_buffer_apply_tag(cell->buf, wt_spacing(d, 40, 40, 240, 0), &s, &e);
        for (guint i = 0; i < l.r->len; i++) gtk_text_buffer_apply_tag(cell->buf, l.r->pdata[i], &s, &e);
      }
      const char *t = c < v->len ? v->pdata[c] : "";
      double w = CLAMP(g_utf8_strlen(t, -1), 4, 40);
      if (c < (guint)cols) part[c] = MAX(part[c], w);
      if (*t) fill_cell(p, cell, t, !like && !r && rows->len > 1);
    }
  }
  look_clear(&l);
  for (int c = 0; c < cols; c++) sum += part[c];
  for (int c = 0; c < cols; c++) part[c] = part[c] / sum * .6 + .4 / cols;
  wtab_set_widths(o->table, part, width);
  g_free(part);
  if (!like && rows->len > 1) {
    WRow *h = o->table->rows->pdata[0];
    h->header = TRUE;
    h->trpr = g_strdup("<w:trPr><w:tblHeader/></w:trPr>");
  }
  wtab_finish(o->table);
  d->loading = was_load;
  d->build_part = was;
  if (!like && rows->len > 1) { WSel s = {o->table, 0, 0, 0, cols - 1}; wtab_fill_head(d, s, "EFEFEF"); }
  GtkTextIter it;
  d->internal = TRUE;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  gtk_text_buffer_insert(f->b, &it, "\n", 1);
  GtkTextIter e;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  gtk_text_buffer_get_iter_at_offset(f->b, &e, off + 1);
  gtk_text_buffer_remove_all_tags(f->b, &it, &e);
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  wo_insert(d, f->b, &it, o);
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  gtk_text_buffer_get_iter_at_offset(f->b, &e, off + 2);
  gtk_text_buffer_apply_tag(f->b, wt_block(d, o->table->ind, 0), &it, &e);
  d->internal = FALSE;
  wo_unref(o);
  ax_changed(&p->x);
  mark_changed(d, f, off, off + 1);
  return off + 2;
}

static GtkTextTag *para_tag(WFlow *f, int off, WKind k) {
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  GSList *tags = gtk_text_iter_get_tags(&it);
  GtkTextTag *r = NULL;
  for (GSList *l = tags; l; l = l->next) { WTag *t = wt_info(l->data); if (t && t->kind == k) r = l->data; }
  g_slist_free(tags);
  return r;
}

static void whole(AiCtx *x, WFlow *f, int b, GtkTextIter *s, GtkTextIter *e) {
  GArray *st = ax_starts(x, f);
  gtk_text_buffer_get_iter_at_line(f->b, s, AX_START(st, b));
  if (AX_START(st, b + 1) < gtk_text_buffer_get_line_count(f->b)) gtk_text_buffer_get_iter_at_line(f->b, e, AX_START(st, b + 1));
  else gtk_text_buffer_get_end_iter(f->b, e);
}

static int insert_all(Plan *p, Op *o, WFlow *f, int off, guint from, int same) {
  WDoc *d = p->d;
  GtkTextIter it;
  GtkTextTag *sect = NULL;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  int blk = gtk_text_iter_get_line(&it) > 0 ? ax_block_of(&p->x, f, gtk_text_iter_get_line(&it) - 1) : -1;
  gboolean last_para = ((Para *)o->paras->pdata[o->paras->len - 1])->ch != NULL;
  if (o->after && blk >= 0 && last_para && f == d->body && !ax_table(&p->x, f, blk) && (sect = para_tag(f, off - 1, WK_SECT))) {
    GtkTextIter s, e;
    whole(&p->x, f, blk, &s, &e);
    gtk_text_buffer_remove_tag(f->b, sect, &s, &e);
  }
  int last = off, first = off;
  for (guint i = from; i < o->paras->len; i++) {
    Para *q = o->paras->pdata[i];
    gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
    int line = gtk_text_iter_get_line(&it), n = ax_count(&p->x, f);
    int b = line >= AX_START(ax_starts(&p->x, f), n) ? n : ax_block_of(&p->x, f, line);
    last = off;
    if (q->k == K_TABLE) {
      off = insert_tab(p, f, off, b, q->rows);
      gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
      if (wr_on(d) && f->cell && i + 1 == o->paras->len && gtk_text_iter_is_end(&it) && blk >= 0 && !ax_table(&p->x, f, blk)) {
        Look l = look_of(&p->x, f, blk, 0);
        off = insert_para(p, f, off, NULL, &l, o->links);
        look_clear(&l);
        wr_swap_marks(d, f->b, first - 1, off - 1);
      }
      continue;
    }
    if (q->k == K_BREAK) {
      Para body = {.k = K_BODY};
      Look l = look_for(&p->x, f, b, &body);
      off = insert_para(p, f, off, NULL, &l, o->links);
      look_clear(&l);
      WObj *pb = wo_new(WO_PB);
      gtk_text_buffer_get_iter_at_offset(f->b, &it, last);
      d->internal = TRUE;
      wo_insert(d, f->b, &it, pb);
      d->internal = FALSE;
      wo_unref(pb);
      off++;
      ax_changed(&p->x);
      mark_changed(d, f, last, last + 1);
      continue;
    }
    Look l = q->k == K_SAME && same >= 0 ? look_of(&p->x, f, same, LF_NUM | LF_RUNS) : look_for(&p->x, f, b, q->k == K_SAME ? &(Para){.k = K_BODY} : q);
    off = insert_para(p, f, off, q->ch, &l, o->links);
    look_clear(&l);
    mark_changed(d, f, last, off - 1);
  }
  if (sect) {
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(f->b, &s, last);
    gtk_text_buffer_get_iter_at_offset(f->b, &e, off);
    gtk_text_buffer_apply_tag(f->b, sect, &s, &e);
    if (wr_on(d)) wr_swap_marks(d, f->b, first - 1, off - 1);
  } else if (wr_on(d) && last_para && first > 0 && blk >= 0 && !ax_table(&p->x, f, blk)) {
    gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
    if (gtk_text_iter_is_end(&it)) wr_swap_marks(d, f->b, first - 1, off - 1);
  }
  return off;
}

static void restyle(Plan *p, WFlow *f, int b, const Para *q) {
  WDoc *d = p->d;
  if (ax_table(&p->x, f, b)) return;
  gboolean bold = ax_bold_line(&p->x, f, b);
  Look l = look_for(&p->x, f, b, q);
  GtkTextIter s, e;
  static const WKind pk[] = {WK_PSTYLE, WK_NUM, WK_IND, WK_SPACING}, rk[] = {WK_SIZE, WK_FONT, WK_COLOR};
  for (guint i = 0; i < G_N_ELEMENTS(pk); i++) { whole(&p->x, f, b, &s, &e); we_drop_kind(d, f->b, pk[i], &s, &e); }
  for (guint i = 0; i < G_N_ELEMENTS(rk); i++) { whole(&p->x, f, b, &s, &e); we_drop_kind(d, f->b, rk[i], &s, &e); }
  if (bold || q->k == K_HEAD || q->k == K_TITLE) { whole(&p->x, f, b, &s, &e); we_drop_kind(d, f->b, WK_BOLD, &s, &e); }
  whole(&p->x, f, b, &s, &e);
  for (guint i = 0; i < l.p->len; i++) {
    WKind k = wt_info(l.p->pdata[i])->kind;
    if (k == WK_JC || k == WK_PEXTRA) { if (q->k != K_HEAD) continue; we_drop_kind(d, f->b, k, &s, &e); whole(&p->x, f, b, &s, &e); }
    gtk_text_buffer_apply_tag(f->b, l.p->pdata[i], &s, &e);
  }
  for (guint i = 0; i < l.r->len; i++) {
    WKind k = wt_info(l.r->pdata[i])->kind;
    if (k != WK_REXTRA) gtk_text_buffer_apply_tag(f->b, l.r->pdata[i], &s, &e);
  }
  GtkTextIter it;
  WProps pp;
  gtk_text_buffer_get_iter_at_line(f->b, &it, AX_START(ax_starts(&p->x, f), b));
  we_para_props(d, &it, &pp);
  look_clear(&l);
}

static void do_format(Plan *p, Op *o) {
  WDoc *d = p->d;
  for (guint i = 0; i < o->reg->len; i++) {
    Reg *r = &g_array_index(o->reg, Reg, i);
    WFlow *f = r->f;
    int b = block_at(&p->x, f, r->a), a, z, end;
    if (r->z) { a = off_of(f->b, r->a); end = z = off_of(f->b, r->z); if (z <= a) continue; }
    else {
      if (ax_table(&p->x, f, b)) continue;
      if (o->has_style) { Para q = {.k = o->style, .level = o->style_level, .style = o->style_id}; restyle(p, f, b, &q); }
      GtkTextIter s, e;
      ax_block_range(&p->x, f, b, &a, &z);
      whole(&p->x, f, b, &s, &e);
      end = gtk_text_iter_get_offset(&e);
    }
    if (o->b >= 0) we_run_at(d, f->b, a, end, WK_BOLD, wt_bool(d, WK_BOLD, o->b));
    if (o->i >= 0) we_run_at(d, f->b, a, end, WK_ITALIC, wt_bool(d, WK_ITALIC, o->i));
    if (o->u >= 0) we_run_at(d, f->b, a, end, WK_UNDERLINE, wt_str(d, WK_UNDERLINE, o->u ? "single" : "none"));
    if (o->st >= 0) we_run_at(d, f->b, a, end, WK_STRIKE, wt_bool(d, WK_STRIKE, o->st));
    if (o->color) we_run_at(d, f->b, a, end, WK_COLOR, *o->color ? wt_str(d, WK_COLOR, o->color) : NULL);
    if (o->hl) {
      static const char *const names[] = {"yellow", "green", "cyan", "magenta", "blue", "red", "darkBlue", "darkCyan", "darkGreen", "darkMagenta", "darkRed", "darkYellow", "darkGray", "lightGray", "black"};
      const char *nm = NULL;
      for (guint k = 0; k < G_N_ELEMENTS(names); k++) { const char *h = wcolor_highlight(names[k]); if (h && !g_ascii_strcasecmp(h, o->hl)) nm = names[k]; }
      we_run_at(d, f->b, a, end, WK_SHADE, *o->hl && !nm ? wt_str(d, WK_SHADE, o->hl) : NULL);
      we_run_at(d, f->b, a, end, WK_HIGHLIGHT, nm ? wt_str(d, WK_HIGHLIGHT, nm) : NULL);
    }
    if (o->size > 0) we_run_at(d, f->b, a, end, WK_SIZE, wt_int(d, WK_SIZE, (int)(o->size * 2 + .5)));
    if (o->font) {
      char *raw = g_markup_printf_escaped("<w:rFonts w:ascii=\"%s\" w:hAnsi=\"%s\" w:cs=\"%s\" w:eastAsia=\"%s\"/>", o->font, o->font, o->font, o->font);
      we_run_at(d, f->b, a, end, WK_FONT, wt_font(d, raw, g_intern_string(o->font)));
      g_free(raw);
    }
    if (o->jc >= 0) {
      GtkTextIter s, e;
      whole(&p->x, f, b, &s, &e);
      we_align_at(d, f->b, &s, &e, o->jc);
    }
    if (o->script >= 0) we_run_at(d, f->b, a, end, WK_VALIGN, o->script ? wt_int(d, WK_VALIGN, o->script) : NULL);
    if (!r->z && (o->sb != WUNSET || o->sa != WUNSET || o->line != WUNSET)) {
      GtkTextIter s, e;
      whole(&p->x, f, b, &s, &e);
      we_spacing_at(d, f->b, &s, &e, o->sb, o->sa, o->line);
    }
    if (!r->z && o->first != WUNSET) {
      GtkTextIter s, e;
      whole(&p->x, f, b, &s, &e);
      we_first_line_at(d, f->b, &s, &e, o->first);
    }
    if (o->kase >= 0) {
      int n0 = gtk_text_buffer_get_char_count(f->b);
      if (we_case_at(d, f->b, a, z, o->kase)) ax_changed(&p->x);
      z += gtk_text_buffer_get_char_count(f->b) - n0;
    }
    if (!o->fills) mark_changed(d, f, a, z);
  }
  for (guint i = 0; o->fills && i < o->fills->len; i++) {
    WSel s = g_array_index(o->fills, WSel, i);
    if (!s.t->rows->len) continue;
    wtab_shade(d, s, *o->fill ? o->fill : NULL);
    GtkTextBuffer *b;
    GtkTextIter it;
    if (s.r1 - s.r0 + 1 >= (int)s.t->rows->len && s.c1 - s.c0 + 1 >= wtab_ncols(s.t) && wo_where(o->to, &b, &it)) mark_changed(d, wf_of(b), gtk_text_iter_get_offset(&it), gtk_text_iter_get_offset(&it) + 1);
    else for (int r = s.r0; r <= s.r1; r++) for (int c = s.c0; c <= s.c1; c++) { WCell *q = wtab_at(s.t, r, c); if (q) mark_changed(d, q->flow, 0, MAX(1, gtk_text_buffer_get_char_count(q->buf) - 1)); }
  }
}

static void clear_block(Plan *p, WFlow *f, int b) {
  GArray *e = ax_para(&p->x, f, b);
  if (!e) return;
  int a, z;
  GtkTextIter s, t;
  ax_block_range(&p->x, f, b, &a, &z);
  gtk_text_buffer_get_iter_at_offset(f->b, &s, a);
  gtk_text_buffer_get_iter_at_offset(f->b, &t, z);
  wr_erase(p->d, f->b, &s, &t);
  g_array_unref(e);
  ax_changed(&p->x);
}

static void drop_block(Plan *p, WFlow *f, int b) {
  GtkTextIter s, e;
  whole(&p->x, f, b, &s, &e);
  if (wr_on(p->d) && b > 0 && !ax_table(&p->x, f, b) && !ax_table(&p->x, f, b - 1)) {
    int a, z, a1, z1;
    ax_block_range(&p->x, f, b, &a, &z);
    ax_block_range(&p->x, f, b - 1, &a1, &z1);
    if (gtk_text_iter_is_end(&e) || para_tag(f, z, WK_SECT)) {
      gtk_text_buffer_get_iter_at_offset(f->b, &s, z1);
      gtk_text_buffer_get_iter_at_offset(f->b, &e, z);
    }
  }
  wr_erase(p->d, f->b, &s, &e);
  ax_changed(&p->x);
}

static void do_delete_blocks(Plan *p, Op *o) {
  WDoc *d = p->d;
  for (guint i = o->reg->len; i-- > 0; ) {
    Reg *r = &g_array_index(o->reg, Reg, i);
    WFlow *f = r->f;
    if (!wu_live(d, f)) continue;
    int b = block_at(&p->x, f, r->a), n = ax_count(&p->x, f);
    GtkTextIter s, e;
    if (!ax_table(&p->x, f, b)) {
      int a, z;
      ax_block_range(&p->x, f, b, &a, &z);
      GtkTextTag *sect = f == d->body ? para_tag(f, z, WK_SECT) : NULL;
      gboolean up = b > 0 && !ax_table(&p->x, f, b - 1);
      if (sect && up) {
        int a1, z1;
        ax_block_range(&p->x, f, b - 1, &a1, &z1);
        if (para_tag(f, z1, WK_SECT)) up = FALSE;
        else if (!wr_on(d)) {
          whole(&p->x, f, b - 1, &s, &e);
          gtk_text_buffer_apply_tag(f->b, sect, &s, &e);
        }
      }
      gboolean glue = b > 0 && b + 1 < n && ax_table(&p->x, f, b - 1) && ax_table(&p->x, f, b + 1);
      if (n < 2 || (sect && !up) || glue) { clear_block(p, f, b); ax_block_range(&p->x, f, MIN(b, ax_count(&p->x, f) - 1), &a, &z); mark_changed(d, f, a, a); continue; }
    } else if (n < 2) {
      GtkTextIter it;
      gtk_text_buffer_get_end_iter(f->b, &it);
      Para q = {.k = K_BODY};
      Look l = look_for(&p->x, f, b, &q);
      insert_para(p, f, gtk_text_iter_get_offset(&it), NULL, &l, o->links);
      look_clear(&l);
      b = block_at(&p->x, f, r->a);
    }
    whole(&p->x, f, b, &s, &e);
    int at = gtk_text_iter_get_offset(&s);
    drop_block(p, f, b);
    if (i == 0) { at = MIN(at, gtk_text_buffer_get_char_count(f->b) - 1); mark_changed(d, f, MAX(0, at), MAX(0, at)); }
  }
}

static int row_index(WTable *t, WRow *r) { guint i; return g_ptr_array_find(t->rows, r, &i) ? (int)i : -1; }

static void mark_table(Plan *p, Op *o) {
  GtkTextBuffer *b;
  GtkTextIter it;
  if (wo_where(o->to, &b, &it)) mark_changed(p->d, wf_of(b), gtk_text_iter_get_offset(&it), gtk_text_iter_get_offset(&it));
}

static void do_op(Plan *p, Op *o) {
  WDoc *d = p->d;
  if (o->k == O_REPLACE) {
    for (guint i = o->reg->len; i-- > 0; ) {
      Reg *r = &g_array_index(o->reg, Reg, i);
      int b = block_at(&p->x, r->f, r->a), a = off_of(r->f->b, r->a), z = off_of(r->f->b, r->z);
      GArray *e = ax_para(&p->x, r->f, b);
      if (!e) continue;
      int i0 = 0, i1;
      while (i0 < (int)e->len && ELS(e, i0).off < a) i0++;
      for (i1 = i0; i1 < (int)e->len && ELS(e, i1).off < z; ) i1++;
      g_array_unref(e);
      edit_text(p, r->f, b, i0, i1, o->ch, o->links, o->loose, TRUE);
    }
  } else if (o->k == O_SET) {
    Reg *r = &g_array_index(o->reg, Reg, 0);
    WFlow *f = r->f;
    int b = block_at(&p->x, f, r->a), n = ax_count(&p->x, f);
    guint k = 0;
    GtkTextIter s, e;
    int last = b;
    for (; k < o->paras->len && b < n; b++) {
      if (ax_table(&p->x, f, b)) { if (o->cell) continue; break; }
      Para *q = o->paras->pdata[k];
      if (!q->ch) break;
      edit_text(p, f, b, 0, G_MAXINT, q->ch, o->links, TRUE, TRUE);
      if (q->k != K_SAME) restyle(p, f, b, q);
      last = b;
      k++;
      if (!o->cell) break;
    }
    if (k < o->paras->len) {
      whole(&p->x, f, last, &s, &e);
      o->after = TRUE;
      insert_all(p, o, f, gtk_text_iter_get_offset(&e), k, last);
    } else if (o->cell)
      for (int i = ax_count(&p->x, f) - 1; i > last; i--) {
        if (ax_table(&p->x, f, i)) continue;
        drop_block(p, f, i);
      }
  } else if (o->k == O_INSERT) {
    Reg *r = &g_array_index(o->reg, Reg, 0);
    insert_all(p, o, r->f, off_of(r->f->b, r->a), 0, -1);
  } else if (o->k == O_FORMAT) do_format(p, o);
  else if (o->k == O_PAGE) {
    if (o->what) wps_apply(d, o->sect, o->what, &o->page);
    if (o->num_where >= 0) wps_set_numbers(d, o->sect, o->num_where, o->num_jc);
  }
  else if (o->k == O_ROWS) {
    int at = row_index(o->t, o->rowv->pdata[0]);
    if (at < 0) return;
    if (o->after) at++;
    wtab_change(d, o->t, WT_ROW_ABOVE, at, o->vals->len);
    ax_changed(&p->x);
    for (guint i = 0; i < o->vals->len; i++) {
      WRow *row = o->t->rows->pdata[at + i];
      GPtrArray *v = o->vals->pdata[i];
      int cols = wtab_ncols(o->t);
      for (guint k = 0; k < row->cells->len; k++) {
        WCell *c = row->cells->pdata[k];
        guint vi = v->len > row->cells->len || (int)v->len == cols ? (guint)c->col : k;
        if (c->vmerge == 2) continue;
        if (vi < v->len && *(char *)v->pdata[vi]) fill_cell(p, c, v->pdata[vi], FALSE);
        mark_changed(d, c->flow, 0, MAX(1, gtk_text_buffer_get_char_count(c->buf) - 1));
      }
    }
    for (guint i = 0; i < p->ops->len; i++) {
      Op *q = p->ops->pdata[i];
      for (guint k = 0; q->fills && k < q->fills->len; k++) { WSel *s = &g_array_index(q->fills, WSel, k); if (s->t != o->t) continue; if (s->r0 >= at) s->r0 += o->vals->len; if (s->r1 >= at) s->r1 += o->vals->len; }
    }
    WRow *ref = o->rowv->pdata[0], *end = o->t->rows->pdata[at + o->vals->len - 1];
    for (guint i = 0; i < p->ops->len; i++) { Op *q = p->ops->pdata[i]; if (q != o && q->k == O_ROWS && q->t == o->t && o->after && q->after && q->no > o->no && q->rowv->pdata[0] == ref) q->rowv->pdata[0] = end; }
  } else if (o->k == O_COL) {
    wtab_change(d, o->t, WT_COL_LEFT, o->at, 1);
    ax_changed(&p->x);
    for (guint i = 0; i < o->t->rows->len; i++) {
      WCell *c = wtab_at(o->t, i, o->at);
      guint v;
      if (!c || c->col != o->at || c->row != (int)i || c->span > 1) continue;
      if (g_ptr_array_find(o->rowv, o->t->rows->pdata[i], &v) && v < o->vals->len && *(char *)o->vals->pdata[v]) fill_cell(p, c, o->vals->pdata[v], FALSE);
      mark_changed(d, c->flow, 0, MAX(1, gtk_text_buffer_get_char_count(c->buf) - 1));
    }
    for (guint i = 0; i < p->ops->len; i++) {
      Op *q = p->ops->pdata[i];
      if (q->k == O_COL && q->t == o->t && q->no > o->no && q->at >= o->at) q->at++;
      for (guint k = 0; q->t == o->t && q->colv && k < q->colv->len; k++) if (g_array_index(q->colv, int, k) >= o->at) g_array_index(q->colv, int, k)++;
      for (guint k = 0; q->fills && k < q->fills->len; k++) { WSel *s = &g_array_index(q->fills, WSel, k); if (s->t == o->t && q->no > o->no) { if (!s->c0 && s->c1 == wtab_ncols(o->t) - 2) { s->c1++; continue; } if (s->c0 >= o->at) s->c0++; if (s->c1 >= o->at) s->c1++; } }
    }
  }
}

static void do_delete(Plan *p, Op *o) {
  WDoc *d = p->d;
  if (!o->t) {
    if (!o->cell) { do_delete_blocks(p, o); return; }
    for (guint i = o->reg->len; i-- > 0; ) {
      Reg *r = &g_array_index(o->reg, Reg, i);
      int b = block_at(&p->x, r->f, r->a);
      if (b > 0 && !ax_table(&p->x, r->f, b)) drop_block(p, r->f, b);
      else clear_block(p, r->f, b);
      mark_changed(d, r->f, 0, 0);
    }
    return;
  }
  if (!wo_where(o->to, &(GtkTextBuffer *){0}, &(GtkTextIter){0})) return;
  if (o->rowv) {
    for (guint i = o->rowv->len; i > 0; ) {
      int z = row_index(o->t, o->rowv->pdata[i - 1]), a = z;
      i--;
      if (z < 0) continue;
      while (i > 0 && a > 0 && o->t->rows->pdata[a - 1] == o->rowv->pdata[i - 1]) { a--; i--; }
      if (z - a + 1 >= (int)o->t->rows->len) { if (a == z) break; a++; }
      wtab_change(d, o->t, WT_DEL_ROW, a, z - a + 1);
    }
  } else
    for (guint i = o->colv->len; i-- > 0; ) {
      int c = g_array_index(o->colv, int, i);
      if (c < 0 || c >= wtab_ncols(o->t) || wtab_ncols(o->t) < 2) continue;
      wtab_change(d, o->t, WT_DEL_COL, c, 1);
      for (guint k = 0; k < p->ops->len; k++) {
        Op *q = p->ops->pdata[k];
        for (guint m = 0; q != o && q->t == o->t && q->colv && m < q->colv->len; m++) { int *v = &g_array_index(q->colv, int, m); if (*v == c) *v = -1; else if (*v > c) --*v; }
      }
    }
  ax_changed(&p->x);
  mark_table(p, o);
}

gboolean wai_apply(OdDoc *doc, JsonArray *ops, GError **error) {
  WDoc *d = doc->priv;
  Plan p;
  if (!plan(&p, d, ops, FALSE, error)) { plan_clear(&p); return FALSE; }
  gboolean clean = !doc->modified;
  guint before = wu_stamp(d);
  g_hash_table_remove_all(d->pending_fmt);
  d->csel.t = NULL;
  d->osel = NULL;
  d->line_end = FALSE;
  wv_ai_forget(d);
  wu_begin(d);
  d->rev_ai = TRUE;
  for (int pass = 0; pass < 3; pass++)
    for (guint i = 0; i < p.ops->len; i++) {
      Op *o = p.ops->pdata[i];
      if ((o->k == O_ROWS ? 0 : o->k == O_DELETE ? 2 : 1) != pass) continue;
      if (pass == 2) do_delete(&p, o); else do_op(&p, o);
    }
  plan_clear(&p);
  if (!wu_live(d, d->act)) { wv_set_flow(d, d->body); d->act_page = 0; }
  wu_end(d);
  d->rev_ai = FALSE;
  wu_seal(d);
  wn_renumber(d);
  wl_renumber(d);
  d->ai_undo = wu_stamp(d) != before ? wu_stamp(d) : 0;
  d->ai_clean = clean;
  wv_find_forget(d);
  web_sync(d);
  wv_ai_show(d);
  return TRUE;
}

gboolean wai_undo(OdDoc *doc) {
  WDoc *d = doc->priv;
  if (!d->ai_undo || wu_stamp(d) != d->ai_undo) return FALSE;
  gboolean clean = d->ai_clean && doc->modified;
  wv_ai_forget(d);
  wv_ai_clear(d);
  wv_hold(d, TRUE);
  wu_undo(d);
  wv_hold(d, FALSE);
  d->ai_undo = 0;
  if (clean) od_doc_set_modified(doc, FALSE);
  return TRUE;
}
