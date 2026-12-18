#include "ai.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define ERR(...) g_set_error(error, OD_AI_ERROR, 1, __VA_ARGS__)

void ax_init(AiCtx *x, WDoc *d) {
  memset(x, 0, sizeof *x);
  x->d = d;
  wr_show(d, WR_VIEW_ALL);
  x->starts = g_hash_table_new_full(NULL, NULL, NULL, (GDestroyNotify)g_array_unref);
  x->marks = g_ptr_array_new_with_free_func(g_free);
  x->hidden = d->has_rev || d->track;
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, d->tags);
  while (g_hash_table_iter_next(&it, NULL, &v)) { WTag *t = wt_info(v); if (t && ((t->kind == WK_HIDDEN && t->v[0]) || t->kind == WK_DEL)) x->hidden = TRUE; }
}

void ax_changed(AiCtx *x) {
  g_hash_table_remove_all(x->starts);
  g_clear_pointer(&x->boxes, g_ptr_array_unref);
}

void ax_clear(AiCtx *x) {
  g_hash_table_unref(x->starts);
  g_ptr_array_unref(x->marks);
  if (x->boxes) g_ptr_array_unref(x->boxes);
}

static gboolean gone(WObj *o) {
  if (!o || !o->table || o->table->readonly || !o->table->rows->len) return FALSE;
  for (guint i = 0; i < o->table->rows->len; i++) { const char *t = ((WRow *)o->table->rows->pdata[i])->trpr; if (!t || !strstr(t, "<w:del ")) return FALSE; }
  return TRUE;
}

static gboolean goes_on(AiCtx *x, GtkTextIter *nl) {
  if (gtk_text_iter_get_char(nl) == 0x2029) return TRUE;
  if (!x->d->has_rev) return FALSE;
  GtkTextIter ls = *nl;
  gtk_text_iter_set_line_offset(&ls, 0);
  return wr_dead(nl) || gone(wo_of(gtk_text_iter_get_child_anchor(&ls)));
}

GArray *ax_starts(AiCtx *x, WFlow *f) {
  GArray *s = g_hash_table_lookup(x->starts, f);
  if (s) return s;
  s = g_array_new(FALSE, FALSE, sizeof(int));
  int n = wf_lines(f);
  GtkTextIter it, p;
  gtk_text_buffer_get_start_iter(f->b, &it);
  for (int l = 0; l < n; l++) {
    p = it;
    if (!l || (gtk_text_iter_backward_char(&p) && !goes_on(x, &p))) {
      if (l == n - 1 && l && gtk_text_iter_ends_line(&it) && gtk_text_iter_has_tag(&it, wt_str(x->d, WK_RAWCH, ""))) { n--; break; }
      g_array_append_val(s, l);
    }
    if (!gtk_text_iter_forward_line(&it)) break;
  }
  g_array_append_val(s, n);
  g_hash_table_insert(x->starts, f, s);
  return s;
}

#define START AX_START

int ax_count(AiCtx *x, WFlow *f) { return MAX(1, (int)ax_starts(x, f)->len - 1); }

int ax_block_of(AiCtx *x, WFlow *f, int line) {
  GArray *s = ax_starts(x, f);
  int a = 0, b = (int)s->len - 2;
  while (a < b) { int m = (a + b + 1) / 2; if (START(s, m) <= line) a = m; else b = m - 1; }
  return MAX(0, a);
}

WTable *ax_table(AiCtx *x, WFlow *f, int block) {
  GtkTextIter it;
  GArray *s = ax_starts(x, f);
  gtk_text_buffer_get_iter_at_line(f->b, &it, x->d->has_rev ? MAX(START(s, block), START(s, block + 1) - 1) : START(s, block));
  do {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
    if (!o) return NULL;
    if (o->table) return o->table;
  } while (gtk_text_iter_forward_char(&it) && !gtk_text_iter_ends_line(&it));
  return NULL;
}

void ax_block_range(AiCtx *x, WFlow *f, int block, int *a, int *z) {
  GArray *s = ax_starts(x, f);
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_line(f->b, &it, START(s, block));
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
  *a = gtk_text_iter_get_offset(&it) + (o && o->type == WO_LABEL);
  gtk_text_buffer_get_iter_at_line(f->b, &it, START(s, block + 1) - 1);
  if (!gtk_text_iter_ends_line(&it)) gtk_text_iter_forward_to_line_end(&it);
  *z = MAX(*a, gtk_text_iter_get_offset(&it));
}

static void box_line(WDoc *d, GtkTextBuffer *b, GtkTextIter *line, gpointer data) {
  GtkTextIter it = *line;
  for (; !gtk_text_iter_ends_line(&it); ) {
    WObj *o = gtk_text_iter_get_char(&it) == 0xFFFC ? wo_of(gtk_text_iter_get_child_anchor(&it)) : NULL;
    if (o && o->shapes)
      for (guint i = 0; i < o->shapes->len; i++) { WShape *s = o->shapes->pdata[i]; if (s->flow) g_ptr_array_add(data, s->flow); }
    if (!gtk_text_iter_forward_char(&it)) break;
  }
}

static GPtrArray *boxes(AiCtx *x) {
  if (!x->boxes) {
    x->boxes = g_ptr_array_new();
    wd_walk(x->d, box_line, x->boxes);
  }
  return x->boxes;
}

static WPart *part_no(WDoc *d, gboolean footer, int n) {
  for (guint i = 0; i < d->parts->len; i++) {
    WPart *p = d->parts->pdata[i];
    if (p->footer == footer && p->flow && !--n) return p;
  }
  return NULL;
}

static WNote *note_no(WDoc *d, gboolean end, int n) {
  for (guint i = 0; i < d->notes->len; i++) { WNote *o = d->notes->pdata[i]; if (o->end == end && o->placed && o->num == n) return o; }
  return NULL;
}

static char *flow_name(AiCtx *x, WFlow *f) {
  WDoc *d = x->d;
  if (f->cell) return ax_cell_anchor(x, f->cell);
  if (f->shape_obj) {
    guint i;
    return g_ptr_array_find(boxes(x), f, &i) ? g_strdup_printf("T%u", i + 1) : g_strdup("T?");
  }
  if (f->note) return g_strdup_printf("%c%d", f->note->end ? 'E' : 'N', f->note->num);
  int n = 0;
  for (guint i = 0; f->part && i < d->parts->len; i++) {
    WPart *p = d->parts->pdata[i];
    if (p->footer == f->part->footer && p->flow) n++;
    if (p == f->part) return g_strdup_printf("%c%d", p->footer ? 'F' : 'H', n);
  }
  return g_strdup("");
}

char *ax_anchor(AiCtx *x, WFlow *f, int block) {
  char *n = flow_name(x, f), *r;
  if (*n && ax_count(x, f) < 2 && !ax_table(x, f, 0)) return n;
  r = g_strdup_printf("%s%sB%d", n, *n ? "." : "", block + 1);
  g_free(n);
  return r;
}

char *ax_cell_anchor(AiCtx *x, WCell *c) {
  GtkTextIter it;
  WFlow *up = wf_parent(c->flow, &it);
  if (!up) return g_strdup("?");
  char *t = ax_anchor(x, up, ax_block_of(x, up, gtk_text_iter_get_line(&it)));
  char *r = g_strdup_printf("%s.R%dC%d", t, c->row + 1, c->col + 1);
  g_free(t);
  return r;
}

char *ax_tables(AiCtx *x) {
  GString *s = g_string_new(NULL);
  int n = ax_count(x, x->d->body), k = 0;
  for (int i = 0; i < n && k < 12; i++) if (ax_table(x, x->d->body, i)) g_string_append_printf(s, "%sB%d", k++ ? ", " : "", i + 1);
  if (k == 12) g_string_append(s, " ...");
  return g_string_free(s, FALSE);
}

typedef struct { const char *p; } Cur;

static void skip(Cur *c) { while (g_ascii_isspace(*c->p) || *c->p == '[' || *c->p == ']' || *c->p == '"' || *c->p == '\'' || *c->p == '`') c->p++; }

static int number(Cur *c) {
  long v = 0;
  if (!g_ascii_isdigit(*c->p)) return -1;
  while (g_ascii_isdigit(*c->p)) { v = MIN(v * 10 + (*c->p - '0'), 100000000); c->p++; }
  return (int)v;
}

static gboolean item(Cur *c, char letter, int *n) {
  Cur t = *c;
  skip(&t);
  if (g_ascii_toupper(*t.p) != letter) return FALSE;
  t.p++;
  while (*t.p == ' ' || *t.p == '_') t.p++;
  int v = number(&t);
  if (v < 0) return FALSE;
  *n = v;
  *c = t;
  return TRUE;
}

static gboolean dash(Cur *c) {
  Cur t = *c;
  skip(&t);
  if (g_str_has_prefix(t.p, "\xe2\x80\x93") || g_str_has_prefix(t.p, "\xe2\x80\x94")) t.p += 3;
  else if (g_str_has_prefix(t.p, "..")) { while (*t.p == '.') t.p++; }
  else if (*t.p == '-' || *t.p == ':') t.p++;
  else if (!g_ascii_strncasecmp(t.p, "to ", 3)) t.p += 3;
  else return FALSE;
  skip(&t);
  *c = t;
  return TRUE;
}

static gboolean table_rect(AiCtx *x, Cur *c, AiAt *o, const char *at, GError **error) {
  int r = -1, k = -1, r2, k2, rows = o->t->rows->len, cols = wtab_ncols(o->t);
  gboolean hr = item(c, 'R', &r);
  if (hr && *c->p == '.') c->p++;
  gboolean hc = item(c, 'C', &k);
  if (!hr && !hc) { ERR("bad anchor \"%s\": after a table write a cell (B7.R2C1), a row (B7.R2) or a column (B7.C1)", at); return FALSE; }
  r2 = r; k2 = k;
  Cur t = *c;
  if (dash(&t)) {
    gboolean a = item(&t, 'R', &r2), b = item(&t, 'C', &k2);
    int n;
    if (!a && !b && (n = number(&t)) >= 0) { if (hc && !hr) k2 = n; else r2 = n; b = TRUE; }
    if (a || b) *c = t;
  }
  if (r2 < r) { int s = r; r = r2; r2 = s; }
  if (k2 < k) { int s = k; k = k2; k2 = s; }
  if ((hr && (r < 1 || r2 > rows)) || (hc && (k < 1 || k2 > cols))) {
    ERR("\"%s\" is outside the table, which has %d rows (R1-R%d) and %d columns (C1-C%d)", at, rows, rows, cols, cols);
    return FALSE;
  }
  o->kind = hr && hc ? AT_CELLS : hr ? AT_ROWS : AT_COLS;
  o->s = (WSel){o->t, hr ? r - 1 : 0, hc ? k - 1 : 0, hr ? r2 - 1 : rows - 1, hc ? k2 - 1 : cols - 1};
  return TRUE;
}

static gboolean laid_out(WDoc *d) {
  for (int i = 0; i < 4; i++) if (wp_run(d, 1e12, 20000)) return TRUE;
  return FALSE;
}

static gboolean page_blocks(AiCtx *x, int page, int *b0, int *b1) {
  WDoc *d = x->d;
  if (page < 0 || page >= (int)d->pages->len) return FALSE;
  WPage *p = d->pages->pdata[page];
  int last = p->par0;
  for (guint i = 0; i < p->frags->len; i++) last = MAX(last, g_array_index(p->frags, WFrag, i).par);
  *b0 = ax_block_of(x, d->body, p->par0);
  *b1 = MAX(*b0, ax_block_of(x, d->body, last));
  return TRUE;
}

gboolean ax_parse(AiCtx *x, const char *at, AiAt *o, GError **error) {
  WDoc *d = x->d;
  memset(o, 0, sizeof *o);
  o->f = d->body;
  Cur c = {at ? at : ""};
  skip(&c);
  if (strlen(c.p) > 200) { ERR("the anchor is too long; use one like B12 or B12-B20"); return FALSE; }
  int n, total;
  if (!*c.p || !g_ascii_strcasecmp(c.p, "all") || !g_ascii_strcasecmp(c.p, "document")) { o->b1 = ax_count(x, o->f) - 1; o->root = TRUE; return TRUE; }
  if (item(&c, 'P', &n)) {
    int e = n, b0, b1;
    laid_out(d);
    if (dash(&c) && !item(&c, 'P', &e) && (e = number(&c)) < 0) e = n;
    if (!page_blocks(x, n - 1, &o->b0, &b1) || !page_blocks(x, MAX(n, e) - 1, &b0, &o->b1)) { ERR("no page %s; the document has pages P1-P%u", at, d->pages->len); return FALSE; }
    return TRUE;
  }
  gboolean named = TRUE;
  if (item(&c, 'H', &n) || item(&c, 'F', &n)) {
    gboolean foot = strpbrk(at, "Ff") != NULL;
    WPart *p = part_no(d, foot, n);
    if (!p) { ERR("no %s %s in this document (see the overview)", foot ? "footer" : "header", at); return FALSE; }
    o->f = p->flow;
  } else if (item(&c, 'N', &n) || item(&c, 'E', &n)) {
    gboolean end = strpbrk(at, "Ee") != NULL;
    WNote *p = note_no(d, end, n);
    if (!p) { ERR("no %s %s in this document", end ? "endnote" : "footnote", at); return FALSE; }
    o->f = p->flow;
  } else if (item(&c, 'T', &n)) {
    GPtrArray *b = boxes(x);
    if (n < 1 || n > (int)b->len) { ERR("no text box %s; the document has %u", at, b->len); return FALSE; }
    o->f = b->pdata[n - 1];
  } else named = FALSE;
  for (int depth = 0; depth < 12; depth++) {
    total = ax_count(x, o->f);
    skip(&c);
    if (named) {
      if (!*c.p) { o->b0 = 0; o->b1 = total - 1; o->root = TRUE; return TRUE; }
      if (*c.p != '.' && *c.p != ' ' && *c.p != '!') goto bad;
      c.p++;
      skip(&c);
    }
    if (!item(&c, 'B', &n)) {
      n = number(&c);
      if (n < 0) goto bad;
    }
    if (n < 1 || n > total) {
      char *w = named ? flow_name(x, o->f) : g_strdup("the document");
      ERR("no block \"%s\"; %s has blocks B1-B%d", at, w, total);
      g_free(w);
      return FALSE;
    }
    o->b0 = o->b1 = n - 1;
    skip(&c);
    if (!*c.p) { o->t = ax_table(x, o->f, o->b0); if (o->t) { o->s = (WSel){o->t, 0, 0, MAX(0, (int)o->t->rows->len - 1), MAX(0, wtab_ncols(o->t) - 1)}; } return TRUE; }
    Cur t = c;
    if (dash(&t)) {
      int e;
      if (!item(&t, 'H', &e)) (void)item(&t, 'F', &e);
      if (*t.p == '.') t.p++;
      if (!item(&t, 'B', &e) && (e = number(&t)) < 0) goto bad;
      if (e > total) { ERR("\"%s\" goes past the end; the last block is B%d", at, total); return FALSE; }
      if (e < 1) goto bad;
      o->b0 = MIN(n, e) - 1;
      o->b1 = MAX(n, e) - 1;
      skip(&t);
      if (*t.p) goto bad;
      return TRUE;
    }
    if (*c.p != '.' && *c.p != '!' && g_ascii_toupper(*c.p) != 'R' && g_ascii_toupper(*c.p) != 'C') goto bad;
    while (*c.p == '.' || *c.p == '!') c.p++;
    o->t = ax_table(x, o->f, o->b0);
    if (!o->t) {
      char *l = ax_tables(x);
      ERR("\"%s\": B%d is a paragraph, not a table%s%s", at, n, *l ? "; tables: " : "; this document has no tables", l);
      g_free(l);
      return FALSE;
    }
    if (!o->t->rows->len) goto bad;
    if (!table_rect(x, &c, o, at, error)) return FALSE;
    skip(&c);
    if (!*c.p) {
      if (o->kind == AT_CELLS && o->s.r0 == o->s.r1 && o->s.c0 == o->s.c1 && !wtab_at(o->t, o->s.r0, o->s.c0)) { ERR("there is no cell at \"%s\"", at); return FALSE; }
      return TRUE;
    }
    WCell *cell = o->kind == AT_CELLS ? wtab_at(o->t, o->s.r0, o->s.c0) : NULL;
    if (!cell) goto bad;
    o->f = cell->flow;
    o->t = NULL;
    o->kind = AT_BLOCKS;
    named = TRUE;
  }
bad:
  ERR("bad anchor \"%s\"; use B12, B12-B20, or B7.R2C1 for a cell of table B7", at);
  return FALSE;
}

static guint32 marker(AiCtx *x, const char *t) {
  guint i;
  for (i = 0; i < x->marks->len; i++) if (!strcmp(x->marks->pdata[i], t)) return AI_MARK + i;
  g_ptr_array_add(x->marks, g_strdup(t));
  return AI_MARK + i;
}

static void add_obj(AiCtx *x, GArray *r, WObj *o, int off, const char *text) {
  char b[64];
  const char *m = NULL;
  if (o->type == WO_LABEL || o->note_mark) return;
  if (o->type == WO_PB) m = o->pb_kind ? "[column break]" : "[page break]";
  else if (o->type == WO_NOTE && o->note) {
    if (o->note->end) g_snprintf(b, sizeof b, "[^e%d]", o->note->num); else g_snprintf(b, sizeof b, "[^%d]", o->note->num);
    m = b;
  } else if (o->chart) m = "[chart]";
  else if (o->shapes && o->shapes->len) {
    WFlow *f = NULL;
    for (guint i = 0; i < o->shapes->len && !f; i++) f = ((WShape *)o->shapes->pdata[i])->flow;
    guint i;
    if (f && g_ptr_array_find(boxes(x), f, &i)) { g_snprintf(b, sizeof b, "[text box T%u]", i + 1); m = b; }
    else m = o->img ? "[picture]" : "[shape]";
  } else if (o->img || o->type == WO_IMAGE) m = "[picture]";
  else if (o->table) m = "[table]";
  if (m) { AiEl e = {marker(x, m), off, EL_OBJ}; g_array_append_val(r, e); return; }
  if (wo_invisible(o) || !o->text) return;
  const char *t = o->field == WFLD_PAGE ? "[page number]" : o->field == WFLD_NUMPAGES ? "[page count]" : NULL;
  if (t) { AiEl e = {marker(x, t), off, EL_OBJ}; g_array_append_val(r, e); return; }
  for (const char *p = o->text; *p; p = g_utf8_next_char(p)) { AiEl e = {g_utf8_get_char(p), off, EL_FIELD}; g_array_append_val(r, e); }
}

static void add_range(AiCtx *x, WFlow *f, int a, int z, GArray *r) {
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(f->b, &s, a);
  gtk_text_buffer_get_iter_at_offset(f->b, &e, z);
  char *t = gtk_text_buffer_get_slice(f->b, &s, &e, TRUE);
  int off = a;
  for (const char *p = t; *p; p = g_utf8_next_char(p), off++) {
    gunichar c = g_utf8_get_char(p);
    if (c == 0x2029) continue;
    if (c == 0xFFFC) {
      GtkTextIter it;
      gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
      WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
      if (o && !(x->d->has_rev && (wr_dead(&it) || gone(o)))) add_obj(x, r, o, off, NULL);
      continue;
    }
    if (x->hidden) {
      GtkTextIter it;
      gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
      GSList *tags = gtk_text_iter_get_tags(&it);
      gboolean hid = FALSE;
      for (GSList *l = tags; l; l = l->next) { WTag *w = wt_info(l->data); if (w && w->kind == WK_HIDDEN && !hid) hid = w->v[0]; if (w && w->kind == WK_DEL) hid = TRUE; }
      g_slist_free(tags);
      if (hid) continue;
    }
    AiEl el = {c, off, EL_TEXT};
    g_array_append_val(r, el);
  }
  g_free(t);
}

GArray *ax_para(AiCtx *x, WFlow *f, int block) {
  if (ax_table(x, f, block)) return NULL;
  GArray *r = g_array_new(FALSE, FALSE, sizeof(AiEl));
  int a, z;
  ax_block_range(x, f, block, &a, &z);
  add_range(x, f, a, z, r);
  return r;
}

static void put(AiCtx *x, GString *s, guint32 c) {
  if (c >= AI_MARK) g_string_append(s, c - AI_MARK < x->marks->len ? x->marks->pdata[c - AI_MARK] : "");
  else if (c == 0x2028 || c == '\n') g_string_append(s, " \xe2\x8f\x8e ");
  else g_string_append_unichar(s, c);
}

void ax_append(AiCtx *x, GString *s, GArray *els, int a, int z) {
  for (int i = MAX(0, a); i < z && i < (int)els->len; i++) put(x, s, g_array_index(els, AiEl, i).c);
}

char *ax_text(AiCtx *x, GArray *els, int a, int z) {
  GString *s = g_string_new(NULL);
  ax_append(x, s, els, a, z);
  return g_string_free(s, FALSE);
}

char *ax_cut(const char *s, int chars) {
  char *r = g_utf8_strlen(s, -1) <= chars ? g_strdup(s) : NULL;
  if (!r) {
    char *h = g_utf8_substring(s, 0, MAX(1, chars - 1));
    r = g_strconcat(g_strchomp(h), "\xe2\x80\xa6", NULL);
    g_free(h);
  }
  for (char *p = r; *p; p++) if (*p == '\n' || *p == '\t') *p = ' ';
  return r;
}

static int ghost(const char *p) {
  static const char *w[] = {"[picture]", "[chart]", "[shape]", "[table]", "[page break]", "[column break]", "[page number]", "[page count]"};
  for (guint i = 0; i < G_N_ELEMENTS(w); i++) if (g_str_has_prefix(p, w[i])) return strlen(w[i]);
  const char *q = p;
  if (g_str_has_prefix(p, "[^")) q += 2; else if (g_str_has_prefix(p, "[text box T")) q += 11; else return 0;
  while (g_ascii_isalnum(*q)) q++;
  return *q == ']' ? q + 1 - p : 0;
}

static gboolean solid(const char *p) { return *p && !g_unichar_isspace(g_utf8_get_char(p)); }
static gboolean wordy(guint32 c) { return c < AI_MARK && c && g_unichar_isalnum(c); }

static const char *closing(const char *p, int n) {
  if (!solid(p + n)) return NULL;
  for (const char *q = p + n; (q = strchr(q, '*')); ) {
    if (*q == '\n') break;
    int k = strspn(q, "*");
    if ((k == n || (k == 3 && n < 3)) && !g_ascii_isspace(q[-1])) return q;
    q += k;
  }
  return NULL;
}

GArray *ax_chars(AiCtx *x, const char *s, gboolean markup, GPtrArray *links) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(AiCh));
  guint8 fmt = 0;
  gint16 link = -1;
  const char *link_end = NULL, *link_skip = NULL;
  for (const char *p = s; *p; ) {
    if (link_end && p >= link_end) { p = link_skip; link_end = NULL; link = -1; continue; }
    guint32 prev = r->len ? g_array_index(r, AiCh, r->len - 1).c : 0;
    if (*p == '[') {
      guint i;
      for (i = 0; i < x->marks->len; i++) if (g_str_has_prefix(p, x->marks->pdata[i])) break;
      if (i < x->marks->len) {
        AiCh c = {AI_MARK + i, 0, -1};
        g_array_append_val(r, c);
        p += strlen(x->marks->pdata[i]);
        continue;
      }
      int n = markup ? ghost(p) : 0;
      if (n) { p += n; continue; }
      const char *m = markup && links && link < 0 ? strstr(p, "](") : NULL, *e = m ? strchr(m, ')') : NULL, *nl = strpbrk(p, "\n");
      if (e && e > m + 2 && m > p + 1 && (!nl || nl > e) && (g_str_has_prefix(m + 2, "http") || g_str_has_prefix(m + 2, "mailto:") || m[2] == '#')) {
        link = links->len;
        g_ptr_array_add(links, g_strndup(m + 2, e - m - 2));
        link_end = m;
        link_skip = e + 1;
        p++;
        continue;
      }
    }
    if (markup && *p == '*') {
      int k = strspn(p, "*");
      if (k <= 3) {
        guint8 bit = k == 1 ? FM_ITALIC : k == 2 ? FM_BOLD : FM_BOLD | FM_ITALIC;
        if ((fmt & bit) == bit && !g_ascii_isspace(p[-1])) { fmt &= ~bit; p += k; continue; }
        if (!(fmt & bit) && (k > 1 || !wordy(prev)) && closing(p, k)) { fmt |= bit; p += k; continue; }
      }
      for (; k > 0; k--, p++) { AiCh c = {'*', fmt, link}; g_array_append_val(r, c); }
      continue;
    }
    if (markup && *p == '\\' && p[1] && strchr("*[]\\|#-_", p[1])) p++;
    gunichar u = g_utf8_get_char_validated(p, -1);
    if (u == (gunichar)-1 || u == (gunichar)-2) { p++; continue; }
    p = g_utf8_next_char(p);
    if (u == 0x23CE || u == '\n' || u == 0x2028 || u == 0x2029) {
      if (u == 0x23CE && r->len && g_array_index(r, AiCh, r->len - 1).c == ' ') g_array_set_size(r, r->len - 1);
      if (u == 0x23CE && *p == ' ') p++;
      u = 0x2028;
    }
    if ((u < 32 && u != '\t') || u == 0xFFFC || u == 0xFEFF) continue;
    AiCh c = {u, fmt, link};
    g_array_append_val(r, c);
  }
  return r;
}

static guint32 canon(guint32 c, gboolean ci) {
  switch (c) {
  case 0xAD: case 0x200B: case 0x200C: case 0x200D: case 0x2060: case 0x200E: case 0x200F: return 0;
  case 0xA0: case 0x202F: case 0x2007: case 0x2009: case 0x200A: case '\t': case 0x2028: return ' ';
  case 0x2018: case 0x2019: case 0x201A: case 0x2032: case '`': return '\'';
  case 0x201C: case 0x201D: case 0x201E: case 0xAB: case 0xBB: case 0x2033: return '"';
  case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2212: return '-';
  }
  if (c >= AI_MARK) return c;
  return ci ? g_unichar_tolower(c) : c;
}

void ax_find(GArray *els, GArray *q, int level, GArray *hits) {
  int n = els->len, m = q->len;
  if (level) while (m && canon(g_array_index(q, AiCh, m - 1).c, FALSE) == ' ') m--;
  int lead = 0;
  if (level) while (lead < m && canon(g_array_index(q, AiCh, lead).c, FALSE) == ' ') lead++;
  if (lead >= m) return;
#define Q(i) (level ? canon(g_array_index(q, AiCh, i).c, level > 1) : g_array_index(q, AiCh, i).c)
#define T(i) (level ? canon(g_array_index(els, AiEl, i).c, level > 1) : g_array_index(els, AiEl, i).c)
  for (int i = 0; i < n; ) {
    int a = i, b = lead;
    if (T(i) != Q(lead)) { i++; continue; }
    while (b < m) {
      guint32 w = Q(b);
      if (level && !w) { b++; continue; }
      if (a >= n) break;
      guint32 c = T(a);
      if (level && !c) { a++; continue; }
      if (c != w) break;
      if (level && w == ' ') { while (a < n && (T(a) == ' ' || !T(a))) a++; while (b < m && (Q(b) == ' ' || !Q(b))) b++; continue; }
      a++; b++;
    }
    if (b < m) { i++; continue; }
    g_array_append_val(hits, i);
    g_array_append_val(hits, a);
    i = MAX(a, i + 1);
  }
#undef Q
#undef T
}

static void leaves_of(AiCtx *x, WFlow *f, int b0, int b1, GArray *out, int depth);

static void leaves_rect(AiCtx *x, const WSel *s, GArray *out, int depth) {
  for (int r = s->r0; r <= s->r1 && r < (int)s->t->rows->len; r++) {
    WRow *row = s->t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *c = row->cells->pdata[k];
      if (c->vmerge == 2 && !(r == s->r0 && (c = wtab_at(s->t, r, c->col)))) continue;
      if (c->col > s->c1 || c->col + c->span <= s->c0) continue;
      leaves_of(x, c->flow, 0, ax_count(x, c->flow) - 1, out, depth + 1);
    }
  }
}

static void leaves_of(AiCtx *x, WFlow *f, int b0, int b1, GArray *out, int depth) {
  for (int b = b0; b <= b1; b++) {
    WTable *t = depth < 12 ? ax_table(x, f, b) : NULL;
    if (t) { WSel s = {t, 0, 0, (int)t->rows->len - 1, G_MAXINT / 2}; leaves_rect(x, &s, out, depth); continue; }
    AiLeaf l = {f, b};
    g_array_append_val(out, l);
  }
}

GArray *ax_leaves(AiCtx *x, const AiAt *at) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(AiLeaf));
  if (at->t) leaves_rect(x, &at->s, r, 0);
  else leaves_of(x, at->f, at->b0, at->b1, r, 0);
  return r;
}

GArray *ax_all_leaves(AiCtx *x) {
  WDoc *d = x->d;
  GArray *r = g_array_new(FALSE, FALSE, sizeof(AiLeaf));
  leaves_of(x, d->body, 0, ax_count(x, d->body) - 1, r, 0);
  GPtrArray *b = boxes(x);
  for (guint i = 0; i < b->len; i++) leaves_of(x, b->pdata[i], 0, ax_count(x, b->pdata[i]) - 1, r, 0);
  for (guint i = 0; i < d->parts->len; i++) { WFlow *f = ((WPart *)d->parts->pdata[i])->flow; if (f) leaves_of(x, f, 0, ax_count(x, f) - 1, r, 0); }
  for (guint i = 0; i < d->notes->len; i++) { WNote *n = d->notes->pdata[i]; if (n->placed) leaves_of(x, n->flow, 0, ax_count(x, n->flow) - 1, r, 0); }
  return r;
}

GPtrArray *ax_paras(AiCtx *x, GArray *leaves) {
  GPtrArray *ps = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
  for (guint i = 0; i < leaves->len; i++) {
    AiLeaf *l = &g_array_index(leaves, AiLeaf, i);
    GArray *p = ax_para(x, l->f, l->block);
    g_ptr_array_add(ps, p ? p : g_array_new(FALSE, FALSE, sizeof(AiEl)));
  }
  return ps;
}

GArray *ax_quote(AiCtx *x, GPtrArray *ps, const char *quote, gboolean *loose) {
  GArray *out = g_array_new(FALSE, FALSE, sizeof(int)), *hits = g_array_new(FALSE, FALSE, sizeof(int));
  for (int k = 0; k < 4 && !out->len; k++) {
    GPtrArray *links = g_ptr_array_new_with_free_func(g_free);
    GArray *q = ax_chars(x, quote, k > 0, links);
    if (loose) *loose = k > 0;
    for (guint i = 0; q->len && i < ps->len; i++) {
      g_array_set_size(hits, 0);
      ax_find(ps->pdata[i], q, MAX(0, k - 1), hits);
      for (guint h = 0; h + 1 < hits->len; h += 2) {
        int v[3] = {i, g_array_index(hits, int, h), g_array_index(hits, int, h + 1)};
        g_array_append_vals(out, v, 3);
      }
    }
    g_array_unref(q);
    g_ptr_array_unref(links);
  }
  g_array_unref(hits);
  return out;
}

WStyle *ax_style(WDoc *d, GtkTextIter *it) {
  GSList *tags = gtk_text_iter_get_tags(it);
  WStyle *s = NULL;
  for (GSList *l = tags; l; l = l->next) { WTag *t = wt_info(l->data); if (t && t->kind == WK_PSTYLE) s = ws_get(d, t->s); }
  g_slist_free(tags);
  return s ? s : ws_get(d, ws_default_para(d));
}

int ax_heading(WDoc *d, const WStyle *s) {
  for (int i = 0; s && i < 8; i++, s = ws_get(d, s->based)) {
    if (!s->name) continue;
    if (!g_ascii_strncasecmp(s->name, "heading", 7)) {
      int n = atoi(s->name + 7 + strspn(s->name + 7, " _"));
      if (n >= 1 && n <= 9) return n;
    }
    if (!g_ascii_strcasecmp(s->name, "title")) return 10;
  }
  return 0;
}

AiList ax_list(AiCtx *x, WFlow *f, int block, int *level, const WProps *pp) {
  WNum *n = wn_get(x->d, pp->num_id);
  if (!n) return LK_NONE;
  int l = CLAMP(pp->ilvl == WUNSET ? 0 : pp->ilvl, 0, 8);
  if (level) *level = l;
  int fmt = n->abs->lvl[l].fmt;
  return fmt == NF_BULLET ? LK_BULLET : fmt == NF_NONE ? LK_NONE : LK_NUMBER;
}

static void block_start(AiCtx *x, WFlow *f, int block, GtkTextIter *it) { gtk_text_buffer_get_iter_at_line(f->b, it, START(ax_starts(x, f), block)); }

static void kind_tag(AiCtx *x, GString *s, WFlow *f, int block) {
  WDoc *d = x->d;
  GtkTextIter it;
  block_start(x, f, block, &it);
  WStyle *st = ax_style(d, &it);
  int h = ax_heading(d, st), lvl = 0;
  WProps pp;
  we_para_props(d, &it, &pp);
  AiList k = ax_list(x, f, block, &lvl, &pp);
  WObj *lab = wo_of(gtk_text_iter_get_child_anchor(&it));
  const char *num = k == LK_NUMBER && lab && lab->type == WO_LABEL && lab->text && *lab->text ? lab->text : NULL;
  if (h == 10) g_string_append(s, "[title] ");
  else if (h) { g_string_append_printf(s, "[heading %d%s%s] ", h, num ? ", numbered " : "", num ? num : ""); }
  else if (k == LK_BULLET) { if (lvl) g_string_append_printf(s, "[bullet level %d] ", lvl + 1); else g_string_append(s, "[bullet] "); }
  else if (k == LK_NUMBER) { g_string_append_printf(s, "[numbered %s", num ? num : "item"); if (lvl) g_string_append_printf(s, " level %d", lvl + 1); g_string_append(s, "] "); }
  else if (st && st->name && strcmp(st->id, ws_default_para(d)) && strlen(st->name) < 40 && g_ascii_strncasecmp(st->name, "body", 4) && g_ascii_strncasecmp(st->name, "normal", 6) && g_ascii_strncasecmp(st->name, "list", 4)) {
    char *n = g_utf8_strdown(st->name, -1);
    g_string_append_printf(s, "[%s] ", n);
    g_free(n);
  }
}

static guint8 emphasis(WDoc *d, GtkTextIter *it, const WStyle *st) {
  GSList *tags = gtk_text_iter_get_tags(it);
  int b = -1, i = -1;
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (!t) continue;
    if (t->kind == WK_RSTYLE) { WStyle *r = ws_get(d, t->s); if (r && b < 0 && r->eff.b > 0) b = 1; if (r && i < 0 && r->eff.i > 0) i = 1; }
    if (t->kind == WK_BOLD) b = t->v[0];
    if (t->kind == WK_ITALIC) i = t->v[0];
  }
  g_slist_free(tags);
  return (b > 0 && !(st && st->eff.b > 0) ? FM_BOLD : 0) | (i > 0 && !(st && st->eff.i > 0) ? FM_ITALIC : 0);
}

static void emph(GString *s, guint8 f) {
  g_string_append(s, f == 3 ? "***" : f == FM_BOLD ? "**" : f ? "*" : "");
}

static void para_md(AiCtx *x, GString *s, WFlow *f, int block) {
  GArray *e = ax_para(x, f, block);
  if (!e) return;
  GtkTextIter it, ls;
  block_start(x, f, block, &ls);
  WStyle *st = ax_style(x->d, &ls);
  guint8 cur = 0;
  int next = -1, n = e->len;
  guint8 fm = 0;
  for (int i = 0; i < n; i++) {
    AiEl *el = &g_array_index(e, AiEl, i);
    if (el->off >= next) {
      gtk_text_buffer_get_iter_at_offset(f->b, &it, el->off);
      fm = ax_heading(x->d, st) ? 0 : emphasis(x->d, &it, st);
      next = gtk_text_iter_forward_to_tag_toggle(&it, NULL) ? gtk_text_iter_get_offset(&it) : G_MAXINT;
    }
    guint8 w = el->kind == EL_OBJ ? 0 : fm;
    if (w != cur) {
      int sp = 0;
      while (cur && s->len > 0 && s->str[s->len - 1] == ' ') { g_string_truncate(s, s->len - 1); sp++; }
      emph(s, cur);
      while (sp--) g_string_append_c(s, ' ');
      if (w && (el->c == ' ' || el->c == 0x2028)) w = 0;
      emph(s, w);
      cur = w;
    }
    put(x, s, el->c);
  }
  int sp = 0;
  while (cur && s->len > 0 && s->str[s->len - 1] == ' ') { g_string_truncate(s, s->len - 1); sp++; }
  emph(s, cur);
  while (sp--) g_string_append_c(s, ' ');
  g_array_unref(e);
}

static void cell_text(AiCtx *x, GString *s, WFlow *f, int depth) {
  int n = ax_count(x, f);
  for (int b = 0; b < n; b++) {
    if (b) g_string_append(s, " \xc2\xb6 ");
    WTable *t = ax_table(x, f, b);
    if (!t) {
      gsize at = s->len;
      para_md(x, s, f, b);
      for (char *p; (p = memchr(s->str + at, '|', s->len - at)); ) { at = p - s->str + 1; g_string_insert_c(s, at - 1, '\\'); at++; }
      continue;
    }
    g_string_append_printf(s, "[table %u \xc3\x97 %d", t->rows->len, wtab_ncols(t));
    for (guint r = 0; depth < 2 && r < t->rows->len && r < 20; r++) {
      WRow *row = t->rows->pdata[r];
      g_string_append(s, r ? " / " : ": ");
      for (guint k = 0; k < row->cells->len; k++) { if (k) g_string_append(s, "; "); cell_text(x, s, ((WCell *)row->cells->pdata[k])->flow, depth + 1); }
    }
    g_string_append_c(s, ']');
  }
}

static void row_text(AiCtx *x, GString *s, WTable *t, int r, int c0, int c1) {
  g_string_append_printf(s, "R%d: ", r + 1);
  const char *pr = ((WRow *)t->rows->pdata[r])->trpr;
  if (pr && strstr(pr, "<w:del ")) { g_string_append(s, "(deleted as a tracked change, leave it)"); return; }
  for (int c = c0; c <= c1; c++) {
    if (c > c0) g_string_append(s, " | ");
    WCell *cell = wtab_at(t, r, c);
    if (!cell) continue;
    if (cell->tcpr && strstr(cell->tcpr, "<w:cellDel ")) { g_string_append(s, "(deleted)"); continue; }
    if (cell->col != c && c > c0) g_string_append(s, "\xe2\x86\x90");
    else if (cell->row != r && r) g_string_append(s, "\xe2\x86\x91");
    else cell_text(x, s, cell->flow, 0);
  }
}

static char *table_head(WTable *t) {
  int rows = t->rows->len, cols = wtab_ncols(t);
  return g_strdup_printf("table, %d row%s \xc3\x97 %d column%s%s", rows, rows == 1 ? "" : "s", cols, cols == 1 ? "" : "s", t->readonly ? " (read-only)" : "");
}

static void read_table(AiCtx *x, GString *s, const char *name, const WSel *q, int max) {
  char *h = table_head(q->t);
  g_string_append_printf(s, "%s %s\n", name, h);
  g_free(h);
  for (int r = q->r0; r <= q->r1; r++) {
    gsize was = s->len;
    row_text(x, s, q->t, r, q->c0, q->c1);
    g_string_append_c(s, '\n');
    if ((int)s->len > max && r > q->r0) {
      g_string_truncate(s, was);
      g_string_append_printf(s, "\xe2\x80\xa6 %d more rows, read \"%s.R%d-R%d\"\n", q->r1 - r + 1, name, r + 1, q->r1 + 1);
      return;
    }
  }
}

static const char *const JC[] = {"left", "center", "right", "justify"};

static void describe(AiCtx *x, GString *s, WFlow *f, int block) {
  WDoc *d = x->d;
  GArray *e = ax_para(x, f, block);
  GtkTextIter it;
  if (!e) return;
  if (e->len) gtk_text_buffer_get_iter_at_offset(f->b, &it, g_array_index(e, AiEl, 0).off);
  else { int a, z; ax_block_range(x, f, block, &a, &z); gtk_text_buffer_get_iter_at_offset(f->b, &it, a); }
  WProps rp, pp;
  GSList *tags = gtk_text_iter_get_tags(&it);
  wt_context(f);
  wt_run_props(d, tags, &rp);
  g_slist_free(tags);
  we_para_props(d, &it, &pp);
  char *fam = g_strdup(rp.font ? rp.font : "default font");
  if (strchr(fam, ',')) *strchr(fam, ',') = 0;
  g_string_append_printf(s, "(look: %s %g pt", fam, rp.sz ? rp.sz / 2.0 : 10);
  if (rp.b > 0) g_string_append(s, ", bold");
  if (rp.i > 0) g_string_append(s, ", italic");
  if (rp.u && strcmp(rp.u, "none")) g_string_append(s, ", underline");
  if (rp.color && strcmp(rp.color, "auto")) g_string_append_printf(s, ", color #%s", rp.color);
  if (rp.bg) g_string_append_printf(s, ", highlight #%s", rp.bg);
  if (rp.strike > 0) g_string_append(s, ", strike");
  if (rp.valign == 1 || rp.valign == 2) g_string_append(s, rp.valign == 1 ? ", superscript" : ", subscript");
  g_string_append_printf(s, ", align %s", JC[CLAMP(pp.jc, 0, 3)]);
  if (pp.rule == 0 && pp.line > 0 && pp.line != 240) g_string_append_printf(s, ", line_spacing %g", round(pp.line / 2.4) / 100);
  else if (pp.rule && pp.line > 0) g_string_append_printf(s, ", lines %s %g pt", pp.rule == 1 ? "exactly" : "at least", pp.line / 20.0);
  if (pp.sb != WUNSET && pp.sb > 0) g_string_append_printf(s, ", space_before %g", pp.sb / 20.0);
  if (pp.sa != WUNSET && pp.sa > 0) g_string_append_printf(s, ", space_after %g", pp.sa / 20.0);
  if (pp.ind_f != WUNSET && pp.ind_f > 0) g_string_append_printf(s, ", first_line_indent %g", round(pp.ind_f * 254.0 / 1440) / 100);
  g_string_append(s, ")\n");
  g_free(fam);
  int n = 0;
  const char *last = NULL;
  for (guint i = 0; i < e->len && n < 10; i++) {
    gtk_text_buffer_get_iter_at_offset(f->b, &it, g_array_index(e, AiEl, i).off);
    tags = gtk_text_iter_get_tags(&it);
    const char *url = NULL;
    for (GSList *l = tags; l; l = l->next) { WTag *t = wt_info(l->data); if (t && t->kind == WK_LINK) url = t->s; }
    g_slist_free(tags);
    if (url && url != last) { char *c = ax_cut(url, 200); g_string_append_printf(s, "(link: %s)\n", c); g_free(c); n++; }
    last = url;
  }
  g_array_unref(e);
}

static void read_block(AiCtx *x, GString *s, WFlow *f, int b, int max) {
  char *n = ax_anchor(x, f, b);
  WTable *t = ax_table(x, f, b);
  if (t) {
    WSel q = {t, 0, 0, (int)t->rows->len - 1, wtab_ncols(t) - 1};
    read_table(x, s, n, &q, max);
  } else {
    g_string_append_printf(s, "%s ", n);
    kind_tag(x, s, f, b);
    gsize was = s->len;
    para_md(x, s, f, b);
    if (s->len == was) g_string_append(s, "(empty)");
    if ((int)s->len > max && s->len > was + 200) {
      gsize keep = MAX((gsize)max, was + 100);
      while (keep && (s->str[keep] & 0xC0) == 0x80) keep--;
      g_string_truncate(s, keep);
      g_string_append(s, " \xe2\x80\xa6 (paragraph cut)");
    }
    g_string_append_c(s, '\n');
  }
  g_free(n);
}

static char *ai_read(OdDoc *doc, const char *at, int max, GError **error) {
  AiCtx x;
  AiAt a;
  ax_init(&x, doc->priv);
  if (!ax_parse(&x, at, &a, error)) { ax_clear(&x); return NULL; }
  if (max <= 0) max = OD_AI_READ_MAX;
  max = CLAMP(max, 400, OD_AI_READ_MAX * 4) - 120;
  GString *s = g_string_new(NULL);
  if (a.t && a.kind == AT_CELLS && a.s.r0 == a.s.r1 && a.s.c0 == a.s.c1) {
    WCell *c = wtab_at(a.t, a.s.r0, a.s.c0);
    a.f = c->flow;
    a.b0 = 0;
    a.b1 = ax_count(&x, a.f) - 1;
    a.t = NULL;
  }
  if (a.t) {
    char *n = ax_anchor(&x, a.f, a.b0);
    read_table(&x, s, n, &a.s, max);
    g_free(n);
  } else {
    for (int b = a.b0; b <= a.b1; b++) {
      gsize was = s->len;
      read_block(&x, s, a.f, b, max);
      if ((int)s->len > max && b > a.b0) {
        g_string_truncate(s, was);
        char *p = ax_anchor(&x, a.f, b);
        g_string_append_printf(s, "\xe2\x80\xa6 %d more blocks, read \"%s-B%d\"\n", a.b1 - b + 1, p, a.b1 + 1);
        g_free(p);
        break;
      }
    }
    if (a.b0 == a.b1) describe(&x, s, a.f, a.b0);
  }
  ax_clear(&x);
  return g_string_free(s, FALSE);
}

static int words_in(const char *t) {
  int n = 0;
  gboolean in = FALSE;
  for (; *t; t = g_utf8_next_char(t)) {
    gboolean w = !g_unichar_isspace(g_utf8_get_char(t)) && g_utf8_get_char(t) != 0xFFFC;
    if (w && !in) n++;
    in = w;
  }
  return n;
}

static void count_line(WDoc *d, GtkTextBuffer *b, GtkTextIter *ls, gpointer data) {
  WFlow *f = wf_of(b);
  if (!f || (f->part && !f->note)) return;
  GtkTextIter e = *ls;
  if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
  char *t = wr_text(d, b, ls, &e);
  *(int *)data += words_in(t);
  g_free(t);
}

static char *first_words(AiCtx *x, WFlow *f, int b, int n) {
  GArray *e = ax_para(x, f, b);
  if (!e) return g_strdup("");
  char *t = ax_text(x, e, 0, n * 2), *r = ax_cut(t, n);
  g_free(t);
  g_array_unref(e);
  return r;
}

gboolean ax_bold_line(AiCtx *x, WFlow *f, int b) {
  GArray *e = ax_para(x, f, b);
  if (!e) return FALSE;
  gboolean ok = e->len >= 2 && e->len <= 120, letter = FALSE;
  GtkTextIter it;
  for (guint i = 0; ok && i < e->len; i++) {
    AiEl *el = &g_array_index(e, AiEl, i);
    if (wordy(el->c)) letter = TRUE;
    if (i % 4 && i + 1 < e->len) continue;
    if (el->c == ' ' || el->kind == EL_OBJ) continue;
    gtk_text_buffer_get_iter_at_offset(f->b, &it, el->off);
    if (!(emphasis(x->d, &it, NULL) & FM_BOLD)) ok = FALSE;
  }
  if (ok) { guint32 c = g_array_index(e, AiEl, e->len - 1).c; ok = letter && c != '.' && c != ',' && c != ';'; }
  g_array_unref(e);
  return ok;
}

static void where_user(AiCtx *x, GString *s) {
  WDoc *d = x->d;
  int cur = wv_cur_page(d), b0, b1;
  if (page_blocks(x, cur, &b0, &b1)) g_string_append_printf(s, "The user is looking at page %d (B%d-B%d).\n", cur + 1, b0 + 1, b1 + 1);
  if (d->editing && d->act) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(d->act->b, &it, gtk_text_buffer_get_insert(d->act->b));
    char *a = ax_anchor(x, d->act, ax_block_of(x, d->act, gtk_text_iter_get_line(&it)));
    g_string_append_printf(s, "Edit mode is on, the caret is in %s.\n", a);
    g_free(a);
  }
  if (d->csel.t || d->osel || gtk_text_buffer_get_has_selection(we_buffer(d))) g_string_append(s, "Something is selected (see the selection).\n");
}

static void page_setup(AiCtx *x, GString *s) {
  WDoc *d = x->d;
  int n = wps_count(d);
  WPageSet first;
  wps_get(d, 0, &first);
  gboolean same = TRUE;
  for (int i = 1; i < n && same; i++) { WPageSet p; wps_get(d, i, &p); same = !memcmp(&p, &first, sizeof p); }
  int where, jc;
  static const char *const wn[] = {"", "top", "bottom"}, *const jn[] = {"left", "center", "right"};
  wps_numbers(d, wps_current(d), &where, &jc);
  if (where) g_string_append_printf(s, "Page numbers: %s %s.\n", wn[where], jn[CLAMP(jc, 0, 2)]);
  if (n == 1 || same) {
    char *t = wps_describe(&first);
    g_string_append_printf(s, "Page: %s.%s\n", t, n > 1 ? " Every section is the same." : "");
    g_free(t);
    return;
  }
  for (int i = 0; i < n && i < 20; i++) {
    WPageSet p;
    int last, b0 = ax_block_of(x, d->body, wps_first_line(d, i, &last)), b1 = ax_block_of(x, d->body, last);
    wps_get(d, i, &p);
    char *t = wps_describe(&p);
    g_string_append_printf(s, "Section %d (B%d-B%d) page: %s.\n", i + 1, b0 + 1, MAX(b0, b1) + 1, t);
    g_free(t);
  }
  if (n > 20) g_string_append_printf(s, "\xe2\x80\xa6 %d sections in all\n", n);
}

static char *ai_overview(OdDoc *doc) {
  WDoc *d = doc->priv;
  AiCtx x;
  ax_init(&x, d);
  GString *s = g_string_new(NULL);
  char *name = g_path_get_basename(doc->path ? doc->path : "untitled");
  int words = 0, n = ax_count(&x, d->body);
  gboolean all = laid_out(d);
  wd_walk(d, count_line, &words);
  g_string_append_printf(s, "Text document \"%s\": %u%s pages, %d words, blocks B1-B%d.\n", name, d->pages->len, all ? "" : "+", words, n);
  g_free(name);
  where_user(&x, s);
  page_setup(&x, s);
  GArray *heads = g_array_new(FALSE, FALSE, sizeof(int)), *tabs = g_array_new(FALSE, FALSE, sizeof(int));
  for (int b = 0; b < n; b++) {
    GtkTextIter it;
    if (ax_table(&x, d->body, b)) { g_array_append_val(tabs, b); continue; }
    block_start(&x, d->body, b, &it);
    if (ax_heading(d, ax_style(d, &it))) g_array_append_val(heads, b);
  }
  gboolean pseudo = !heads->len, start = FALSE;
  if (pseudo) for (int b = 0; b < n && heads->len < 300; b++) if (ax_bold_line(&x, d->body, b)) g_array_append_val(heads, b);
  if (!heads->len) { start = TRUE; for (int b = 0; b < n && heads->len < 12; b++) if (!ax_table(&x, d->body, b)) g_array_append_val(heads, b); }
  g_string_append(s, start ? "No headings; it starts with:\n" : pseudo ? "No heading styles; bold lines that look like headings:\n" : "Outline:\n");
  int limit = OD_AI_OVERVIEW_MAX - 1500, maxl = 10;
  if (!pseudo && heads->len > 60)
    for (maxl = 1; maxl < 9; maxl++) {
      int k = 0;
      for (guint i = 0; i < heads->len; i++) { GtkTextIter it; block_start(&x, d->body, g_array_index(heads, int, i), &it); int h = ax_heading(d, ax_style(d, &it)); if (h == 10 || h <= maxl + 1) k++; }
      if (k > 60) break;
    }
  int left = 0;
  for (guint i = 0; i < heads->len; i++) {
    int b = g_array_index(heads, int, i);
    GtkTextIter it;
    block_start(&x, d->body, b, &it);
    int h = ax_heading(d, ax_style(d, &it));
    if ((h < 10 && h > maxl) || (int)s->len > limit) { left++; continue; }
    char *t = first_words(&x, d->body, b, 80);
    if (!*t) { g_free(t); continue; }
    for (int k = 1; k < h && h < 10; k++) g_string_append(s, "  ");
    g_string_append_printf(s, "B%d ", b + 1);
    kind_tag(&x, s, d->body, b);
    g_string_append(s, t);
    int p = wp_page_of_line(d, START(ax_starts(&x, d->body), b), -1);
    if (p >= 0 && !start) g_string_append_printf(s, " (p. %d)", p + 1);
    g_string_append_c(s, '\n');
    g_free(t);
  }
  if (left) g_string_append_printf(s, "\xe2\x80\xa6 %d more headings; read a range like \"B1-B60\" or search\n", left);
  if (tabs->len) g_string_append(s, "Tables:\n");
  for (guint i = 0; i < tabs->len; i++) {
    int b = g_array_index(tabs, int, i);
    if ((int)s->len > OD_AI_OVERVIEW_MAX - 700) { g_string_append_printf(s, "\xe2\x80\xa6 %u more tables\n", tabs->len - i); break; }
    WTable *t = ax_table(&x, d->body, b);
    char *h = table_head(t);
    GString *r = g_string_new(NULL);
    if (t->rows->len) row_text(&x, r, t, 0, 0, MIN(12, wtab_ncols(t) - 1));
    char *c = ax_cut(r->str, 120);
    g_string_append_printf(s, "B%d %s; %s\n", b + 1, h, c);
    g_free(c);
    g_free(h);
    g_string_free(r, TRUE);
  }
  GString *o = g_string_new(NULL);
  int hn[2] = {0, 0}, nn[2] = {0, 0};
  for (guint i = 0; i < d->parts->len && o->len < 400; i++) {
    WPart *p = d->parts->pdata[i];
    if (!p->flow) continue;
    int k = ++hn[p->footer];
    char *t = first_words(&x, p->flow, 0, 60);
    if (*t) g_string_append_printf(o, "%s%c%d \"%s\"", o->len ? ", " : "", p->footer ? 'F' : 'H', k, t);
    g_free(t);
  }
  if (o->len) g_string_append_printf(s, "Headers and footers: %s\n", o->str);
  for (guint i = 0; i < d->notes->len; i++) { WNote *q = d->notes->pdata[i]; if (q->placed) nn[q->end]++; }
  if (nn[0]) g_string_append_printf(s, "Footnotes: N1-N%d\n", nn[0]);
  if (nn[1]) g_string_append_printf(s, "Endnotes: E1-E%d\n", nn[1]);
  GPtrArray *bx = boxes(&x);
  if (bx->len) g_string_append_printf(s, "Text boxes: T1-T%u\n", bx->len);
  g_string_free(o, TRUE);
  g_array_unref(heads);
  g_array_unref(tabs);
  ax_clear(&x);
  return g_string_free(s, FALSE);
}

static guint32 fold(guint32 c) {
  c = canon(c, TRUE);
  if (c < 0xC0 || c >= AI_MARK || c == 0x439) return c;
  if (c == 0xDF) return 's';
  gunichar d[8];
  return g_unichar_fully_decompose(c, FALSE, d, 8) ? d[0] : c;
}

static void hit(AiCtx *x, GString *s, AiLeaf *l, GArray *e, int a, int z) {
  char *n = ax_anchor(x, l->f, l->block);
  int from = MAX(0, a - 60), to = MIN((int)e->len, MAX(z, a) + 80);
  while (from > 0 && from < a && wordy(g_array_index(e, AiEl, from - 1).c)) from++;
  while (to < (int)e->len && to > z && wordy(g_array_index(e, AiEl, to).c)) to--;
  char *t = ax_text(x, e, from, to);
  g_string_append_printf(s, "%s\t%s%s%s\n", n, from ? "\xe2\x80\xa6" : "", t, to < (int)e->len ? "\xe2\x80\xa6" : "");
  g_free(t);
  g_free(n);
}

static int find_fold(guint32 *t, int n, const guint32 *q, int m, int from) {
  for (int i = from; i + m <= n; i++) {
    int k = 0;
    while (k < m && t[i + k] == q[k]) k++;
    if (k == m) return i;
  }
  return -1;
}

static char *ai_search(OdDoc *doc, const char *query, GError **error) {
  AiCtx x;
  char *qs = g_strstrip(g_utf8_make_valid(query ? query : "", -1));
  int ql = strlen(qs);
  if (ql > 2 && *qs == '"' && qs[ql - 1] == '"') { qs[ql - 1] = 0; memmove(qs, qs + 1, ql - 1); }
  if (!*qs || ql > 2000) { g_free(qs); ERR("give a word or phrase to search for"); return NULL; }
  ax_init(&x, doc->priv);
  GArray *lv = ax_all_leaves(&x), *q = g_array_new(FALSE, FALSE, sizeof(guint32));
  for (const char *p = qs; *p; p = g_utf8_next_char(p)) {
    guint32 c = fold(g_utf8_get_char(p));
    if (c && !(c == ' ' && q->len && g_array_index(q, guint32, q->len - 1) == ' ')) g_array_append_val(q, c);
  }
  GPtrArray *w = g_ptr_array_new_with_free_func((GDestroyNotify)g_array_unref);
  for (guint i = 0; i <= q->len; i++) {
    static gboolean in;
    guint32 c = i < q->len ? g_array_index(q, guint32, i) : 0;
    if (!i) in = FALSE;
    if (!wordy(c)) { in = FALSE; continue; }
    if (!in) g_ptr_array_add(w, g_array_new(FALSE, FALSE, sizeof(guint32)));
    in = TRUE;
    g_array_append_val((GArray *)w->pdata[w->len - 1], c);
  }
  for (guint i = 0; i < w->len; i++) { GArray *g = w->pdata[i]; if (g->len > 4) g_array_set_size(g, MAX(4, g->len - 2)); }
  GString *s = g_string_new(NULL), *loose = g_string_new(NULL);
  int hits = 0, shown = 0, near = 0;
  GArray *fo = g_array_new(FALSE, FALSE, sizeof(guint32)), *map = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint i = 0; q->len && i < lv->len; i++) {
    AiLeaf *l = &g_array_index(lv, AiLeaf, i);
    GArray *e = ax_para(&x, l->f, l->block);
    if (!e) continue;
    g_array_set_size(fo, 0);
    g_array_set_size(map, 0);
    for (int k = 0; k < (int)e->len; k++) {
      guint32 c = fold(g_array_index(e, AiEl, k).c);
      if (!c || (c == ' ' && fo->len && g_array_index(fo, guint32, fo->len - 1) == ' ')) continue;
      g_array_append_val(fo, c);
      g_array_append_val(map, k);
    }
    int at = 0, last = -1000;
    while ((at = find_fold((guint32 *)fo->data, fo->len, (guint32 *)q->data, q->len, at)) >= 0) {
      int a = g_array_index(map, int, at), z = g_array_index(map, int, at + q->len - 1) + 1;
      hits++;
      if (shown < OD_AI_HITS_MAX && a - last > 80) { hit(&x, s, l, e, a, z); shown++; last = a; }
      at += q->len;
    }
    if (!hits && w->len > 0 && near < 15) {
      int first = -1, k;
      for (k = 0; k < (int)w->len; k++) {
        GArray *g = w->pdata[k];
        int p = find_fold((guint32 *)fo->data, fo->len, (guint32 *)g->data, g->len, 0);
        if (p < 0) break;
        if (first < 0) first = g_array_index(map, int, p);
      }
      if (k == (int)w->len) { hit(&x, loose, l, e, first, first); near++; }
    }
    g_array_unref(e);
  }
  if (hits > shown) g_string_append_printf(s, "(%d matches in all, %d shown; make the query longer to narrow it)\n", hits, shown);
  if (!hits && near) g_string_append_printf(s, "No exact match for \"%s\"; places with all its words:\n%s", qs, loose->str);
  else if (!hits) g_string_append_printf(s, "Nothing found for \"%s\". Try one shorter word, or another form of it.\n", qs);
  g_string_free(loose, TRUE);
  g_array_unref(fo);
  g_array_unref(map);
  g_array_unref(q);
  g_ptr_array_unref(w);
  g_array_unref(lv);
  g_free(qs);
  ax_clear(&x);
  return g_string_free(s, FALSE);
}

static gboolean ai_show(OdDoc *doc, const char *at, const char *quote, GError **error) {
  WDoc *d = doc->priv;
  AiCtx x;
  AiAt a;
  ax_init(&x, d);
  if (!at || !*at) at = quote && *quote ? "all" : "B1";
  if (!ax_parse(&x, at, &a, error)) { ax_clear(&x); return FALSE; }
  wv_ai_forget(d);
  int n = 0;
  if (quote && *quote) {
    GArray *lv = ax_leaves(&x, &a);
    GPtrArray *ps = ax_paras(&x, lv);
    char **parts = g_strsplit(quote, "\n", 40);
    gboolean many = parts[0] && parts[1];
    for (int p = 0; parts[p]; p++) {
      if (!*g_strstrip(parts[p])) continue;
      GArray *q = ax_quote(&x, ps, parts[p], NULL);
      for (guint i = 0; i + 2 < q->len && i < (many ? 3 : 60); i += 3) {
        AiLeaf *l = &g_array_index(lv, AiLeaf, g_array_index(q, int, i));
        GArray *e = ps->pdata[g_array_index(q, int, i)];
        wv_ai_add(d, l->f, g_array_index(e, AiEl, g_array_index(q, int, i + 1)).off, g_array_index(e, AiEl, g_array_index(q, int, i + 2) - 1).off + 1);
        n++;
      }
      g_array_unref(q);
    }
    g_strfreev(parts);
    g_ptr_array_unref(ps);
    g_array_unref(lv);
  }
  int f0, f1;
  if (!n && a.t && a.kind != AT_BLOCKS) {
    GArray *lv = ax_leaves(&x, &a);
    for (guint i = 0; i < lv->len && i < 200; i++) {
      AiLeaf *l = &g_array_index(lv, AiLeaf, i);
      ax_block_range(&x, l->f, l->block, &f0, &f1);
      wv_ai_add(d, l->f, f0, f1);
    }
    g_array_unref(lv);
  } else if (!n)
    for (int b = a.b0; b <= a.b1 && b < a.b0 + 200; b++) {
      ax_block_range(&x, a.f, b, &f0, &f1);
      wv_ai_add(d, a.f, f0, ax_table(&x, a.f, b) ? f0 + 1 : f1);
    }
  ax_clear(&x);
  wv_ai_show(d);
  return TRUE;
}

static void ai_clear(OdDoc *doc) { wv_ai_clear(doc->priv); }

static char *ai_selection(OdDoc *doc) {
  WDoc *d = doc->priv;
  AiCtx x;
  WFlow *f = d->act ? d->act : d->body;
  GtkTextIter s, e;
  ax_init(&x, d);
  GString *r = g_string_new(NULL);
  GtkTextBuffer *b;
  if (d->csel.t) {
    WSel q = d->csel;
    if (q.r0 > q.r1) { int t = q.r0; q.r0 = q.r1; q.r1 = t; }
    if (q.c0 > q.c1) { int t = q.c0; q.c0 = q.c1; q.c1 = t; }
    q.r1 = MIN(q.r1, (int)q.t->rows->len - 1);
    q.c1 = MIN(q.c1, wtab_ncols(q.t) - 1);
    if (wo_where(q.t->obj, &b, &s)) {
      char *n = ax_anchor(&x, wf_of(b), ax_block_of(&x, wf_of(b), gtk_text_iter_get_line(&s)));
      if (q.r0 == q.r1 && q.c0 == q.c1) g_string_append_printf(r, "%s.R%dC%d\n", n, q.r0 + 1, q.c0 + 1);
      else g_string_append_printf(r, "%s.R%dC%d-R%dC%d\n", n, q.r0 + 1, q.c0 + 1, q.r1 + 1, q.c1 + 1);
      for (int i = q.r0; i <= q.r1; i++) {
        if (r->len > OD_AI_READ_MAX / 2) { g_string_append(r, "\xe2\x80\xa6\n"); break; }
        row_text(&x, r, q.t, i, q.c0, q.c1);
        g_string_append_c(r, '\n');
      }
      g_free(n);
    }
  } else if (d->osel && wo_where(d->osel, &b, &s)) {
    char *n = ax_anchor(&x, wf_of(b), ax_block_of(&x, wf_of(b), gtk_text_iter_get_line(&s)));
    g_string_append_printf(r, "%s\nThe picture or object in this paragraph is selected.\n", n);
    g_free(n);
  } else if (gtk_text_buffer_get_selection_bounds(f->b, &s, &e)) {
    int a = gtk_text_iter_get_offset(&s), z = gtk_text_iter_get_offset(&e);
    int b0 = ax_block_of(&x, f, gtk_text_iter_get_line(&s)), b1 = ax_block_of(&x, f, gtk_text_iter_get_line(&e));
    if (b1 > b0 && gtk_text_iter_starts_line(&e)) b1--;
    char *n = ax_anchor(&x, f, b0);
    if (b1 > b0) g_string_append_printf(r, "%s-B%d\n", n, b1 + 1); else g_string_append_printf(r, "%s\n", n);
    g_free(n);
    for (int i = b0; i <= b1; i++) {
      if (r->len > OD_AI_READ_MAX / 2) { g_string_append_printf(r, "\xe2\x80\xa6 (read \"B%d-B%d\" for the rest)\n", i + 1, b1 + 1); break; }
      GArray *p = ax_para(&x, f, i);
      if (!p) { read_block(&x, r, f, i, 4000); continue; }
      int k0 = 0, k1 = p->len;
      while (k0 < k1 && g_array_index(p, AiEl, k0).off < a) k0++;
      while (k1 > k0 && g_array_index(p, AiEl, k1 - 1).off >= z) k1--;
      ax_append(&x, r, p, k0, k1);
      g_string_append_c(r, '\n');
      g_array_unref(p);
    }
  }
  ax_clear(&x);
  return g_string_free(r, r->len == 0);
}

const OdAiOps wai_ops = {
  .overview = ai_overview, .read = ai_read, .search = ai_search, .show = ai_show, .clear_marks = ai_clear,
  .selection = ai_selection, .edit_help = wai_help, .preview = wai_preview, .apply = wai_apply, .undo = wai_undo,
};
