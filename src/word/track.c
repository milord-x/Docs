#include "word.h"
#include <string.h>
#include <stdlib.h>

enum { R_INS = 1, R_DEL = 2, R_RUN = 4, R_PAR = 8, R_ROW = 16, R_ALL = 31, R_INSIDE = 32 };

static char *attr_of(const char *tag, const char *name) {
  char key[32];
  g_snprintf(key, sizeof key, " w:%s=\"", name);
  const char *p = strstr(tag, key), *e = p ? strchr(p += strlen(key), '"') : NULL;
  if (!e) return g_strdup("");
  char *r = g_strndup(p, e - p), *w = r;
  for (const char *q = r; *q; ) {
    static const struct { const char *e; char c; } ents[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&#39;", '\''}, {"&apos;", '\''}};
    gboolean hit = FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(ents) && !hit; i++)
      if (g_str_has_prefix(q, ents[i].e)) { *w++ = ents[i].c; q += strlen(ents[i].e); hit = TRUE; }
    if (!hit) *w++ = *q++;
  }
  *w = 0;
  return r;
}

const char *wr_who(const char *tag) {
  char *a = attr_of(tag, "author");
  const char *who = g_intern_string(a);
  g_free(a);
  return who;
}

const char *wr_color(WDoc *d, const char *tag) {
  static const char *const col[] = {"E60023", "0062FF", "00A63E", "9500FF", "F26B00", "009DB8", "F0047F", "7A9900"};
  const char *who = wr_who(tag);
  if (!d->rev_auth) d->rev_auth = g_ptr_array_new();
  guint i;
  if (!g_ptr_array_find(d->rev_auth, who, &i)) { i = d->rev_auth->len; g_ptr_array_add(d->rev_auth, (gpointer)who); }
  return col[i % G_N_ELEMENTS(col)];
}

static char *cut_el(GString *s, const char *name) {
  char open[40], close[40];
  g_snprintf(open, sizeof open, "<w:%s", name);
  g_snprintf(close, sizeof close, "</w:%s>", name);
  size_t n = strlen(open);
  for (char *p = s->str; (p = strstr(p, open)); p += n) {
    if (!p[n] || !strchr(" />", p[n])) continue;
    char *gt = strchr(p, '>'), *e;
    if (!gt) return NULL;
    if (gt[-1] == '/') e = gt + 1;
    else { e = strstr(gt, close); if (!e) return NULL; e += strlen(close); }
    char *r = g_strndup(p, e - p);
    g_string_erase(s, p - s->str, e - p);
    return r;
  }
  return NULL;
}

char *wr_cut_extra(GString *s, const char *name) {
  char *r = NULL, **it = g_strsplit(s->str, "\x01", -1);
  g_string_truncate(s, 0);
  for (int i = 0; it[i]; i++) {
    size_t n = strcspn(it[i], "\x02");
    if (!r && n == strlen(name) && !strncmp(it[i], name, n) && it[i][n]) { r = g_strdup(it[i] + n + 1); continue; }
    if (!*it[i]) continue;
    if (s->len) g_string_append_c(s, '\x01');
    g_string_append(s, it[i]);
  }
  g_strfreev(it);
  return r;
}

static char *inner(const char *xml) {
  const char *a = strchr(xml, '>'), *z = strrchr(xml, '<');
  return a && a[-1] != '/' && z > a ? g_strndup(a + 1, z - a - 1) : g_strdup("");
}

static GtkTextTag *tag_k(GtkTextIter *it, WKind k) {
  GSList *tags = gtk_text_iter_get_tags(it);
  GtkTextTag *r = NULL;
  for (GSList *l = tags; l; l = l->next) { WTag *t = wt_info(l->data); if (t && t->kind == k) r = l->data; }
  g_slist_free(tags);
  return r;
}

static gboolean same_author(GtkTextTag *a, GtkTextTag *b) {
  if (a == b) return TRUE;
  if (!a || !b) return FALSE;
  const char *x = wt_info(a)->s, *y = wt_info(b)->s;
  return strcspn(x, " ") == strcspn(y, " ") && !strncmp(x, y, strcspn(x, " ")) && wt_info(a)->who == wt_info(b)->who;
}

typedef struct { WFlow *f; int a, z, what; GtkTextTag *tag; } Unit;

static int kind_at(GtkTextIter *it, GtkTextTag **tag) {
  if ((*tag = tag_k(it, WK_DEL))) return R_DEL;
  if ((*tag = tag_k(it, WK_INS))) return R_INS;
  if ((*tag = tag_k(it, WK_PCHG))) return R_PAR;
  if ((*tag = tag_k(it, WK_RCHG))) return R_RUN;
  return 0;
}

static gboolean same_kind(int k, GtkTextTag *a, int k2, GtkTextTag *b) {
  if (k != k2 || !k) return FALSE;
  if (k & (R_INS | R_DEL)) return same_author(a, b);
  return a == b || (k == R_RUN && wt_info(a)->who == wt_info(b)->who && !strncmp(strstr(wt_info(a)->s, " w:date") ? strstr(wt_info(a)->s, " w:date") : "",
                                                                                 strstr(wt_info(b)->s, " w:date") ? strstr(wt_info(b)->s, " w:date") : "", 24));
}

static gboolean same_at(int k, GtkTextTag *t, GtkTextIter *it) {
  GtkTextTag *t2;
  int k2 = kind_at(it, &t2);
  return same_kind(k, t, k2, t2);
}

static gboolean invis(GtkTextIter *it) { WObj *o = wo_of(gtk_text_iter_get_child_anchor(it)); return o && (o->type == WO_LABEL || wo_invisible(o)) && !o->table; }

static gboolean unit_at(WFlow *f, int off, Unit *u) {
  GtkTextIter it, s, e;
  GtkTextTag *t, *t2;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, off);
  while (invis(&it) && !tag_k(&it, WK_INS) && !tag_k(&it, WK_DEL) && gtk_text_iter_forward_char(&it)) {}
  int k = gtk_text_iter_is_end(&it) ? 0 : kind_at(&it, &t), k2;
  if (!(k & (R_INS | R_DEL)) && !gtk_text_iter_starts_line(&it)) {
    GtkTextIter p = it;
    gtk_text_iter_backward_char(&p);
    if ((k2 = kind_at(&p, &t2)) && (!k || k2 < k)) { it = p; k = k2; t = t2; }
  }
  if (!k && !gtk_text_iter_is_end(&it)) {
    if (!gtk_text_iter_ends_line(&it)) gtk_text_iter_forward_to_line_end(&it);
    if ((t = tag_k(&it, WK_PCHG)) && kind_at(&it, &t2) == R_PAR) k = R_PAR;
  }
  if (!k) return FALSE;
  s = e = it;
  while (!gtk_text_iter_is_start(&s)) {
    GtkTextIter p = s, q;
    gtk_text_iter_backward_char(&p);
    while (invis(&p) && !kind_at(&p, &t2) && !gtk_text_iter_is_start(&p)) gtk_text_iter_backward_char(&p);
    if (!same_at(k, t, &p)) break;
    q = p;
    if (!gtk_text_iter_starts_line(&q)) { gtk_text_iter_backward_to_tag_toggle(&q, NULL); if (gtk_text_iter_compare(&q, &p) > 0) q = p; }
    s = q;
  }
  for (gboolean more = TRUE; more; ) {
    more = gtk_text_iter_forward_to_tag_toggle(&e, NULL);
    GtkTextIter p = e;
    while (!gtk_text_iter_is_end(&p) && invis(&p) && !kind_at(&p, &t2)) gtk_text_iter_forward_char(&p);
    if (gtk_text_iter_is_end(&p) || !same_at(k, t, &p)) break;
    e = p;
  }
  *u = (Unit){f, gtk_text_iter_get_offset(&s), gtk_text_iter_get_offset(&e), k, t};
  return TRUE;
}

static int caret(WFlow *f) {
  GtkTextIter it, e;
  if (!gtk_text_buffer_get_selection_bounds(f->b, &it, &e)) gtk_text_buffer_get_iter_at_mark(f->b, &it, gtk_text_buffer_get_insert(f->b));
  return gtk_text_iter_get_offset(&it);
}

static int row_kind(WRow *r) { return !r->trpr ? 0 : strstr(r->trpr, "<w:del ") ? R_DEL : strstr(r->trpr, "<w:ins ") ? R_INS : 0; }

gboolean wr_any(WDoc *d) { return d->has_rev; }

static const char *cell_change(WDoc *d, const char **what) {
  WCell *c = d->act ? d->act->cell : NULL;
  if (!c || !c->table || c->table->readonly) return NULL;
  WRow *row = c->table->rows->pdata[c->row];
  int k = row_kind(row);
  if (k) { *what = k == R_INS ? _("Строка вставлена") : _("Строка удалена"); return strstr(row->trpr, k == R_INS ? "<w:ins " : "<w:del "); }
  const char *p = wtab_col_mark(c->table, c->col, "w:cellIns");
  if (p) { *what = _("Столбец вставлен"); return p; }
  if ((p = wtab_col_mark(c->table, c->col, "w:cellDel"))) *what = _("Столбец удалён");
  return p;
}

gboolean wr_at_para(WDoc *d) {
  Unit u;
  return d->has_rev && d->act && unit_at(d->act, caret(d->act), &u) && u.what == R_PAR;
}

const char *wr_color_at(WDoc *d) {
  Unit u;
  const char *w;
  if (d->act && unit_at(d->act, caret(d->act), &u)) return wt_info(u.tag)->family;
  const char *t = cell_change(d, &w);
  return t ? wr_color(d, t + 1) : NULL;
}

char *wr_at(WDoc *d, char **when) {
  Unit u;
  const char *t, *what;
  if (!d->has_rev || !d->act) return NULL;
  if (unit_at(d->act, caret(d->act), &u)) {
    t = wt_info(u.tag)->s;
    what = u.what == R_INS ? _("Вставлено") : u.what == R_DEL ? _("Удалено") : u.what == R_PAR ? _("Изменён абзац") : _("Изменён формат");
  } else if ((t = cell_change(d, &what))) t++;
  else return NULL;
  char *el = g_strndup(t, strcspn(t, ">"));
  t = el;
  if (g_str_has_prefix(t, "w:move")) what = _("Перемещено");
  char *who = attr_of(t, "author"), *r = *who ? g_strdup_printf("%s: %s", what, who) : g_strdup(what);
  if (when) { char *w = attr_of(t, "date"); *when = wd_date(w); g_free(w); }
  g_free(who);
  g_free(el);
  return r;
}

char *wd_date(const char *iso) {
  int y, m, dd, h = -1, mi = 0;
  if (!iso || sscanf(iso, "%d-%d-%dT%d:%d", &y, &m, &dd, &h, &mi) < 3 || y < 1980 || m < 1 || m > 12) return NULL;
  GDateTime *t = g_date_time_new_local(y, m, dd, CLAMP(h, 0, 23), CLAMP(mi, 0, 59), 0);
  if (!t) return NULL;
  char *r = od_format_date(g_date_time_to_unix(t), h > 0 || mi);
  g_date_time_unref(t);
  return r;
}

static void retag(WDoc *d, GtkTextBuffer *b, int a, int z, gboolean para, GtkTextTag **tags, int n) {
  GtkTextIter s, e;
  for (int k = 0; k < WK_N; k++) {
    if (para ? !WK_IS_PARA(k) || k == WK_SECT || k == WK_PB || k == WK_BLOCK : !WK_IS_RUN(k) || k == WK_LINK) continue;
    gtk_text_buffer_get_iter_at_offset(b, &s, a);
    gtk_text_buffer_get_iter_at_offset(b, &e, z);
    we_drop_kind(d, b, k, &s, &e);
  }
  for (int i = 0; i < n; i++) {
    if (wt_info(tags[i])->kind == WK_SECT) continue;
    gtk_text_buffer_get_iter_at_offset(b, &s, a);
    gtk_text_buffer_get_iter_at_offset(b, &e, z);
    gtk_text_buffer_apply_tag(b, tags[i], &s, &e);
  }
}

static void swap_tag(GtkTextBuffer *b, GtkTextTag *old, GtkTextTag *now, int a, int z) {
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(b, &s, a);
  gtk_text_buffer_get_iter_at_offset(b, &e, z);
  if (old) gtk_text_buffer_remove_tag(b, old, &s, &e);
  if (now) gtk_text_buffer_apply_tag(b, now, &s, &e);
}

static void run_format(WDoc *d, WFlow *f, int a, int z, GtkTextTag *rx, WRevAct act) {
  if (act == WR_REJECT) {
    GtkTextTag *tags[40];
    char *old = inner(wt_info(rx)->s);
    int n = *old ? wdocx_tags(d, f->part, old, FALSE, tags) : 0;
    retag(d, f->b, a, z, FALSE, tags, n);
    g_free(old);
  }
  swap_tag(f->b, rx, NULL, a, z);
}

static void par_format(WDoc *d, WFlow *f, int line, int what, int from, int to, WRevAct act) {
  GtkTextIter ls, le;
  gtk_text_buffer_get_iter_at_line(f->b, &ls, line);
  le = ls;
  if (!gtk_text_iter_forward_line(&le)) gtk_text_iter_forward_to_end(&le);
  int a = gtk_text_iter_get_offset(&ls), z = gtk_text_iter_get_offset(&le);
  GtkTextIter m = le;
  gtk_text_iter_backward_char(&m);
  GtkTextTag *px = tag_k(&m, WK_PEXTRA), *sc = tag_k(&m, WK_SECT), *pc = tag_k(&m, WK_PCHG), *rc = tag_k(&m, WK_RCHG);
  if (px && rc && (what & R_RUN) && z - 1 >= from && z - 1 < to) {
    GString *x = g_string_new(wt_info(px)->s);
    char *was = act == WR_REJECT ? wr_cut_extra(x, "rPr") : NULL, *old = was ? inner(wt_info(rc)->s) : NULL;
    if (was) {
      if (*old && !g_str_has_suffix(old, "<w:rPr/>")) g_string_append_printf(x, "%srPr\x02%s", x->len ? "\x01" : "", old);
      GtkTextTag *now = x->len ? wt_str(d, WK_PEXTRA, x->str) : NULL;
      swap_tag(f->b, px, now, a, z);
      px = now;
    }
    g_free(was);
    g_free(old);
    g_string_free(x, TRUE);
  }
  if (!(what & R_PAR) || ((what & R_INSIDE) && (z - 1 < from || z - 1 >= to))) return;
  if (pc) {
    if (act == WR_REJECT) {
      GString *x = g_string_new(px ? wt_info(px)->s : "");
      GtkTextTag *tags[40];
      char *old = inner(wt_info(pc)->s), *keep = wr_cut_extra(x, "rPr");
      int n = wdocx_tags(d, f->part, *old ? old : "<w:pPr/>", TRUE, tags);
      if (keep) {
        GString *y = g_string_new(NULL);
        for (int i = 0; i < n; i++) if (wt_info(tags[i])->kind == WK_PEXTRA) { g_string_append(y, wt_info(tags[i])->s); tags[i] = tags[--n]; }
        g_string_append_printf(y, "%srPr\x02%s", y->len ? "\x01" : "", keep);
        tags[n++] = wt_str(d, WK_PEXTRA, y->str);
        g_string_free(y, TRUE);
      }
      retag(d, f->b, a, z, TRUE, tags, n);
      g_free(keep);
      g_free(old);
      g_string_free(x, TRUE);
    }
    swap_tag(f->b, pc, NULL, z - 1, z);
  }
  if (sc && strstr(wt_info(sc)->s, "<w:sectPrChange") && act == WR_ACCEPT) {
    GString *x = g_string_new(wt_info(sc)->s);
    g_free(cut_el(x, "sectPrChange"));
    swap_tag(f->b, sc, wt_str(d, WK_SECT, x->str), a, z);
    g_string_free(x, TRUE);
  }
}

static void join_next(WDoc *d, WFlow *f, int off) {
  GtkTextBuffer *b = f->b;
  GtkTextIter nl, ls, nx;
  gtk_text_buffer_get_iter_at_offset(b, &nl, off);
  if (gtk_text_iter_get_char(&nl) != '\n') return;
  ls = nx = nl;
  gtk_text_iter_set_line_offset(&ls, 0);
  int a = gtk_text_iter_get_offset(&ls);
  if (!gtk_text_iter_forward_char(&nx) || gtk_text_iter_is_end(&nx)) goto keep;
  WObj *lab = wo_of(gtk_text_iter_get_child_anchor(&ls)), *o = wo_of(gtk_text_iter_get_child_anchor(&nx));
  int from = a + (lab && lab->type == WO_LABEL);
  if (from == off) {
    gtk_text_buffer_get_iter_at_offset(b, &ls, a);
    gtk_text_buffer_delete(b, &ls, &nx);
    return;
  }
  if (o && (o->table || o->type == WO_BLOCKRAW || o->type == WO_PB)) goto keep;
  gboolean label = o && o->type == WO_LABEL;
  GtkTextTag *tags[40];
  int n = 0;
  GtkTextIter t = nx;
  if (label) gtk_text_iter_forward_char(&t);
  GSList *all = gtk_text_iter_get_tags(&t);
  for (GSList *l = all; l && n < 40; l = l->next) { WTag *w = wt_info(l->data); if (w && WK_IS_PARA(w->kind)) tags[n++] = l->data; }
  g_slist_free(all);
  retag(d, b, a, off + 1, TRUE, tags, n);
  gtk_text_buffer_get_iter_at_offset(b, &nl, off);
  gtk_text_buffer_get_iter_at_offset(b, &nx, off + 1 + label);
  gtk_text_buffer_delete(b, &nl, &nx);
  return;
keep:
  for (int k = 0; k < 2; k++) {
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(b, &s, off);
    gtk_text_buffer_get_iter_at_offset(b, &e, off + 1);
    we_drop_kind(d, b, k ? WK_DEL : WK_INS, &s, &e);
  }
}

static int resolve(WDoc *d, WFlow *f, int a, int z, int what, WRevAct act) {
  GtkTextBuffer *b = f->b;
  wu_attach(d, b);
  z = MIN(z, gtk_text_buffer_get_char_count(b));
  GtkTextIter ia, iz;
  gtk_text_buffer_get_iter_at_offset(b, &ia, a);
  gtk_text_buffer_get_iter_at_offset(b, &iz, z);
  GtkTextMark *end = gtk_text_buffer_create_mark(b, NULL, &iz, FALSE);
  if (what & (R_PAR | R_RUN)) {
    int l0 = gtk_text_iter_get_line(&ia), l1 = gtk_text_iter_get_line(&iz);
    if (l1 > l0 && gtk_text_iter_starts_line(&iz)) l1--;
    for (int l = MIN(l1, wf_lines(f) - 1); l >= l0; l--) par_format(d, f, l, what, a, z, act);
  }
  GArray *marks = g_array_new(FALSE, FALSE, sizeof(int));
  for (int e = z; e > a; ) {
    GtkTextIter q, s;
    gtk_text_buffer_get_iter_at_offset(b, &q, e);
    s = q;
    if (!gtk_text_iter_backward_to_tag_toggle(&s, NULL) || gtk_text_iter_get_offset(&s) < a) gtk_text_buffer_get_iter_at_offset(b, &s, a);
    int so = gtk_text_iter_get_offset(&s);
    GtkTextTag *ins = what & R_INS ? tag_k(&s, WK_INS) : NULL, *del = what & R_DEL ? tag_k(&s, WK_DEL) : NULL, *rx = what & R_RUN ? tag_k(&s, WK_RCHG) : NULL;
    if (rx) run_format(d, f, so, e, rx, act);
    if (act == WR_ACCEPT ? del != NULL : ins != NULL) {
      for (int p = e; p > so; ) {
        GtkTextIter x, y;
        int c = p;
        gunichar ch = 0;
        do {
          gtk_text_buffer_get_iter_at_offset(b, &x, c - 1);
          ch = gtk_text_iter_get_char(&x);
          if (ch != '\n') c--;
        } while (ch != '\n' && c > so);
        if (c < p) {
          gtk_text_buffer_get_iter_at_offset(b, &x, c);
          gtk_text_buffer_get_iter_at_offset(b, &y, p);
          gtk_text_buffer_delete(b, &x, &y);
          for (guint i = 0; i < marks->len; i++) g_array_index(marks, int, i) -= p - c;
        }
        if (c > so) { int m = c - 1; g_array_append_val(marks, m); c--; }
        p = c;
      }
    } else if (act == WR_ACCEPT ? ins != NULL : del != NULL) swap_tag(b, act == WR_ACCEPT ? ins : del, NULL, so, e);
    e = so;
  }
  for (guint i = 0; i < marks->len; i++) join_next(d, f, g_array_index(marks, int, i));
  g_array_unref(marks);
  gtk_text_buffer_get_iter_at_mark(b, &iz, end);
  gtk_text_buffer_delete_mark(b, end);
  return gtk_text_iter_get_offset(&iz);
}

static void drop_table(WDoc *d, WTable *t) {
  GtkTextBuffer *b;
  GtkTextIter s, e;
  if (!wo_where(t->obj, &b, &s)) return;
  wu_attach(d, b);
  e = s;
  gtk_text_iter_forward_char(&e);
  if (gtk_text_iter_get_char(&e) == '\n') gtk_text_iter_forward_char(&e);
  gtk_text_buffer_delete(b, &s, &e);
}

static gboolean resolve_col(WDoc *d, WTable *t, int c, WRevAct act) {
  if (wtab_col_mark(t, c, act == WR_ACCEPT ? "w:cellDel" : "w:cellIns")) {
    if (wtab_ncols(t) == 1) { drop_table(d, t); return FALSE; }
    if (act == WR_REJECT) wtab_uninsert_col(d, t, c);
    else wtab_change(d, t, WT_DEL_COL, c, 1);
    return TRUE;
  }
  WTable *before = NULL;
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *cl = row->cells->pdata[k];
      if (cl->col != c || !cl->tcpr || !(strstr(cl->tcpr, "<w:cellIns") || strstr(cl->tcpr, "<w:cellDel"))) continue;
      if (!before) before = wtab_state(d, t);
      GString *x = g_string_new(cl->tcpr);
      g_free(cut_el(x, "cellIns"));
      g_free(cut_el(x, "cellDel"));
      g_free(cl->tcpr);
      cl->tcpr = g_string_free(x, FALSE);
    }
  }
  if (before) wu_table(d, t, before);
  return TRUE;
}

static gboolean resolve_rows(WDoc *d, WTable *t, int r0, int r1, WRevAct act, gboolean props) {
  for (int r = r1; r >= r0; r--) {
    int k = row_kind(t->rows->pdata[r]);
    if (k != (act == WR_ACCEPT ? R_DEL : R_INS)) continue;
    if (t->rows->len == 1) { drop_table(d, t); return FALSE; }
    wtab_change(d, t, WT_DEL_ROW, r, 1);
    r1--;
  }
  static const char *const els[] = {"ins", "del", "trPrChange", "tblPrChange", "tblPrExChange", "tcPrChange", "cellIns", "cellDel", "cellMerge"};
  WTable *before = NULL;
#define CUT(field, from, to) if (field) { \
    GString *x = g_string_new(field); gboolean hit = FALSE; \
    for (int i = from; i < (to); i++) { char *c = cut_el(x, els[i]); hit |= c != NULL; g_free(c); } \
    if (hit) { if (!before) before = wtab_state(d, t); g_free(field); field = g_strdup(x->str); } \
    g_string_free(x, TRUE); }
  for (int c = props ? wtab_ncols(t) - 1 : -1; c >= 0; c--) if (!resolve_col(d, t, c, act)) return FALSE;
  r1 = MIN(r1, (int)t->rows->len - 1);
  props = props && act == WR_ACCEPT;
  if (props) CUT(t->tblpr, 3, 4)
  for (int r = r0; r <= r1; r++) {
    WRow *row = t->rows->pdata[r];
    CUT(row->trpr, 0, props ? 3 : 2)
    if (!props) continue;
    CUT(row->prex, 4, 5)
    for (guint c = 0; c < row->cells->len; c++) { WCell *cl = row->cells->pdata[c]; CUT(cl->tcpr, 5, 9) }
  }
#undef CUT
  if (before) {
    GtkTextBuffer *b;
    GtkTextIter it;
    if (wo_where(t->obj, &b, &it)) wf_touch(wf_of(b));
    wu_table(d, t, before);
  }
  return TRUE;
}

static void find_tables(WDoc *d, GtkTextBuffer *b, GtkTextIter *it, gpointer data) {
  WFlow *f = wf_of(b);
  if (f && f->cell && f->cell->table && !f->cell->table->readonly) g_hash_table_add(data, f->cell->table);
}

static void collect_buf(WDoc *d, GtkTextBuffer *b) {
  WFlow *f = wf_of(b);
  if (f && !f->readonly) { f->ref++; g_ptr_array_add(g_object_get_data(G_OBJECT(d->buf), "od-bufs"), f); }
}

static gboolean moved(const char *xml) {
  static const char *const p[] = {"<w:moveFromRange", "<w:moveToRange"};
  return xml && (g_str_has_prefix(xml, p[0]) || g_str_has_prefix(xml, p[1]));
}

static gboolean is_obj(gunichar c, gpointer p) { return c == 0xFFFC; }

void wr_resolve(WDoc *d, WRevAct act, gboolean all) {
  if (!d->editing || !d->undo) return;
  wr_show(d, WR_VIEW_ALL);
  wu_begin(d);
  d->rev_raw++;
  if (all) {
    GHashTable *tabs = g_hash_table_new(NULL, NULL);
    wd_walk(d, find_tables, tabs);
    GHashTableIter hi;
    gpointer k;
    GPtrArray *list = g_ptr_array_new();
    g_hash_table_iter_init(&hi, tabs);
    while (g_hash_table_iter_next(&hi, &k, NULL)) g_ptr_array_add(list, k);
    for (guint i = 0; i < list->len; i++) {
      WTable *t = list->pdata[i];
      GtkTextBuffer *b;
      GtkTextIter it;
      if (wo_where(t->obj, &b, &it) && wu_live(d, wf_of(b)) && t->rows->len) resolve_rows(d, t, 0, (int)t->rows->len - 1, act, TRUE);
    }
    g_ptr_array_unref(list);
    g_hash_table_unref(tabs);
    GPtrArray *fl = g_ptr_array_new();
    g_object_set_data(G_OBJECT(d->buf), "od-bufs", fl);
    wd_each_buffer(d, collect_buf);
    for (guint i = 0; i < fl->len; i++) {
      WFlow *f = fl->pdata[i];
      resolve(d, f, 0, gtk_text_buffer_get_char_count(f->b), R_ALL, act);
      GtkTextIter it, e;
      gtk_text_buffer_get_end_iter(f->b, &it);
      while (gtk_text_iter_backward_find_char(&it, is_obj, NULL, NULL)) {
        WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
        if (!o || o->type != WO_RAW || !moved(o->xml)) continue;
        e = it;
        gtk_text_iter_forward_char(&e);
        gtk_text_buffer_delete(f->b, &it, &e);
      }
      wf_free(f);
    }
    g_ptr_array_unref(fl);
  } else if (d->act) {
    GtkTextIter s, e;
    Unit u;
    WFlow *f = d->act;
    WCell *c = f->cell;
    if (gtk_text_buffer_get_selection_bounds(f->b, &s, &e) && !(unit_at(f, gtk_text_iter_get_offset(&s), &u) && u.a <= gtk_text_iter_get_offset(&s) && u.z >= gtk_text_iter_get_offset(&e)))
      resolve(d, f, gtk_text_iter_get_offset(&s), gtk_text_iter_get_offset(&e), R_ALL, act);
    else if (c && c->table && !c->table->readonly && row_kind(c->table->rows->pdata[c->row])) {
      WTable *t = c->table;
      int r = c->row;
      GPtrArray *cells = ((WRow *)t->rows->pdata[r])->cells;
      gboolean gone = row_kind(t->rows->pdata[r]) == (act == WR_ACCEPT ? R_DEL : R_INS);
      for (guint i = 0; i < cells->len && !gone; i++) { WCell *q = cells->pdata[i]; resolve(d, q->flow, 0, gtk_text_buffer_get_char_count(q->buf), R_INS | R_DEL, act); }
      WFlow *up = wf_parent(f, &s);
      if (!resolve_rows(d, t, r, r, act, FALSE) && up) wv_set_flow(d, up);
      else if (gone) { WCell *n = wtab_at(t, MIN(r, (int)t->rows->len - 1), 0); if (n) wv_set_flow(d, n->flow); }
    } else if (unit_at(f, caret(f), &u)) resolve(d, f, u.a, u.z, u.what == R_PAR ? R_PAR | R_RUN : u.what, act);
    else if (c && c->table && !c->table->readonly && c->span == 1 && (wtab_col_mark(c->table, c->col, "w:cellIns") || wtab_col_mark(c->table, c->col, "w:cellDel"))) {
      WTable *t = c->table;
      int r = c->row, k = c->col;
      WFlow *up = wf_parent(f, &s);
      gboolean there = resolve_col(d, t, k, act);
      WCell *n = there ? wtab_at(t, MIN(r, (int)t->rows->len - 1), MIN(k, wtab_ncols(t) - 1)) : NULL;
      if (n) wv_set_flow(d, n->flow); else if (up) wv_set_flow(d, up);
    }
  }
  d->csel.t = NULL;
  d->osel = NULL;
  wu_end(d);
  d->rev_raw--;
  if (d->act && !wu_live(d, d->act)) wv_set_flow(d, d->body);
  if (!all) wv_show_caret(d);
  web_sync(d);
}

static void strip_tables(WDoc *d, GtkTextBuffer *b, int a, int z) {
  GtkTextIter it;
  for (int p = z - 1; p >= a; p--) {
    gtk_text_buffer_get_iter_at_offset(b, &it, p);
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
    if (!o || !o->table || o->table->readonly) continue;
    for (guint r = 0; r < o->table->rows->len; r++) {
      WRow *row = o->table->rows->pdata[r];
      for (guint i = 0; i < row->cells->len; i++) {
        WCell *c = row->cells->pdata[i];
        strip_tables(d, c->buf, 0, gtk_text_buffer_get_char_count(c->buf));
        resolve(d, c->flow, 0, gtk_text_buffer_get_char_count(c->buf), R_ALL, WR_ACCEPT);
      }
    }
    resolve_rows(d, o->table, 0, (int)o->table->rows->len - 1, WR_ACCEPT, TRUE);
  }
}

void wr_strip(WDoc *d, GtkTextBuffer *b, int a, int *z) {
  if (!d->has_rev) return;
  d->rev_raw++;
  int n = gtk_text_buffer_get_char_count(b);
  strip_tables(d, b, a, *z);
  *z += gtk_text_buffer_get_char_count(b) - n;
  *z = resolve(d, wf_of(b), a, *z, R_ALL | R_INSIDE, WR_ACCEPT);
  d->rev_raw--;
}

typedef struct { WDoc *d; GArray *u; int at; } Find;

static void find_line(WDoc *d, GtkTextBuffer *b, GtkTextIter *line, gpointer data) {
  Find *q = data;
  WFlow *f = wf_of(b);
  GtkTextIter it = *line, e = *line;
  if (!gtk_text_iter_forward_line(&e)) gtk_text_iter_forward_to_end(&e);
  int cur = f == d->act ? caret(f) : -1, end = gtk_text_iter_get_offset(&e);
  while (gtk_text_iter_compare(&it, &e) < 0) {
    GtkTextTag *t;
    int k = kind_at(&it, &t), off = gtk_text_iter_get_offset(&it);
    Unit *last = q->u->len ? &g_array_index(q->u, Unit, q->u->len - 1) : NULL;
    GtkTextIter n = it;
    if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL) || gtk_text_iter_compare(&n, &e) > 0) n = e;
    int z = gtk_text_iter_get_offset(&n);
    if (cur >= off && cur < z && q->at < 0) q->at = q->u->len;
    if (k && last && last->f == f && last->z == off && same_kind(k, t, last->what, last->tag)) last->z = z;
    else if (k && !(invis(&it) && z == off + 1)) { Unit u = {f, off, z, k, t}; g_array_append_val(q->u, u); }
    it = n;
  }
  if (cur == end && q->at < 0 && gtk_text_iter_is_end(&e)) q->at = q->u->len;
}

gboolean wr_next(WDoc *d, int dir) {
  Find q = {d, g_array_new(FALSE, FALSE, sizeof(Unit)), -1};
  wd_walk(d, find_line, &q);
  int n = q.u->len, i = MAX(0, q.at);
  if (!n) { g_array_unref(q.u); return FALSE; }
  int cur = d->act ? caret(d->act) : 0, off = -1;
  for (int k = 0; k < n; k++) { Unit *u = &g_array_index(q.u, Unit, k); if (u->f == d->act && cur >= u->a && cur < u->z) off = k; }
  if (off >= 0) {
    GtkTextIter s, e;
    Unit *u = &g_array_index(q.u, Unit, off);
    gboolean sel = gtk_text_buffer_get_selection_bounds(u->f->b, &s, &e) && gtk_text_iter_get_offset(&s) == u->a;
    i = sel || dir < 0 ? off + dir : off;
  } else if (dir < 0) i--;
  Unit u = g_array_index(q.u, Unit, (i % n + n) % n);
  g_array_unref(q.u);
  wv_set_flow(d, u.f);
  GtkTextIter a, z;
  gtk_text_buffer_get_iter_at_offset(u.f->b, &a, u.a);
  gtk_text_buffer_get_iter_at_offset(u.f->b, &z, u.z);
  gtk_text_buffer_select_range(u.f->b, &a, &z);
  wv_show_caret(d);
  gtk_widget_queue_draw(d->view);
  return TRUE;
}

static void count_rows(WDoc *d, GtkTextBuffer *b, GtkTextIter *line, gpointer data) {
  Find *q = data;
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(line));
  find_line(d, b, line, data);
  if (!o || !o->table || o->table->readonly) return;
  WTable *t = o->table;
  int was = 0;
  for (guint r = 0; r < t->rows->len; r++) { int k = row_kind(t->rows->pdata[r]); if (k && k != was) q->at++; was = k; }
  const char *const el[] = {"w:cellIns", "w:cellDel"};
  for (int i = 0, n = wtab_ncols(t); i < 2; i++)
    for (int c = 0, on = 0; c < n; c++) { gboolean m = wtab_col_mark(t, c, el[i]) != NULL; if (m && !on) q->at++; on = m; }
}

int wr_count(WDoc *d) {
  if (!d->has_rev) return 0;
  Find q = {d, g_array_new(FALSE, FALSE, sizeof(Unit)), 0};
  WFlow *act = d->act;
  d->act = NULL;
  wd_walk(d, count_rows, &q);
  d->act = act;
  int n = q.at;
  for (guint i = 0; i < q.u->len; i++) {
    WCell *c = g_array_index(q.u, Unit, i).f->cell;
    if (c && c->table && (row_kind(c->table->rows->pdata[c->row]) || (c->tcpr && (strstr(c->tcpr, "<w:cellIns ") || strstr(c->tcpr, "<w:cellDel "))))) continue;
    n++;
  }
  g_array_unref(q.u);
  return n;
}

void wr_show(WDoc *d, int view) {
  if (view == d->rev_view || !d->undo) return;
  gboolean was = d->od->modified, edit = d->editing;
  wv_hold(d, TRUE);
  if (d->rev_view) {
    d->rev_view = WR_VIEW_ALL;
    while (wu_can_undo(d)) wu_undo(d);
    wu_stash(d, FALSE);
  }
  if (view) {
    wu_seal(d);
    wu_stash(d, TRUE);
    d->editing = TRUE;
    wr_resolve(d, view == WR_VIEW_FINAL ? WR_ACCEPT : WR_REJECT, TRUE);
    d->editing = edit;
    d->rev_view = view;
  }
  wv_hold(d, FALSE);
  od_doc_set_modified(d->od, was);
  wv_queue_status(d);
  web_sync(d);
}

char *wr_text(WDoc *d, GtkTextBuffer *b, const GtkTextIter *s, const GtkTextIter *e) {
  if (!d->has_rev) return gtk_text_buffer_get_slice(b, s, e, FALSE);
  GString *t = g_string_new(NULL);
  for (GtkTextIter it = *s; gtk_text_iter_compare(&it, e) < 0; ) {
    GtkTextIter n = it;
    if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL) || gtk_text_iter_compare(&n, e) > 0) n = *e;
    if (!tag_k(&it, WK_DEL)) { char *p = gtk_text_buffer_get_slice(b, &it, &n, FALSE); g_string_append(t, p); g_free(p); }
    it = n;
  }
  return g_string_free(t, FALSE);
}
