#include "word.h"
#include "match.h"
#include <string.h>

#define MOST 500000

typedef struct { WFlow *f; int off; WCell *c; } Up;

void wv_find_forget(WDoc *d) {
  g_clear_pointer(&d->find_text, g_free);
  if (!d->matches || !d->matches->len) return;
  for (guint i = 0; i < d->matches->len; i++) {
    WFlow *f = g_array_index(d->matches, WMatch, i).f;
    if (f->marks) { g_array_unref(f->marks); f->marks = NULL; }
  }
  for (guint i = 0; i < d->matches->len; i++) wf_free(g_array_index(d->matches, WMatch, i).f);
  g_array_set_size(d->matches, 0);
  if (d->view) gtk_widget_queue_draw(d->view);
}

typedef struct { gunichar c; int off; } Ch;

static GArray *read_text(WDoc *d, WFlow *f, const WMatcher *m, const GtkTextIter *from, const GtkTextIter *to) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(Ch));
  GtkTextIter it = *from;
  gboolean shy = FALSE;
  for (int i = 0; i < m->n; i++) shy |= m->q[i] == 0xAD;
  while (gtk_text_iter_compare(&it, to) < 0) {
    if (d->has_rev && wr_fwd_dead(&it)) continue;
    GtkTextIter n = *to;
    if (d->has_rev) {
      n = it;
      if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL)) n = *to;
      GtkTextIter l = it;
      if (gtk_text_iter_forward_line(&l) && gtk_text_iter_compare(&l, &n) < 0) n = l;
      if (gtk_text_iter_compare(&n, to) > 0) n = *to;
    }
    char *t = gtk_text_buffer_get_slice(f->b, &it, &n, TRUE);
    int off = gtk_text_iter_get_offset(&it);
    for (const char *p = t; *p; p = g_utf8_next_char(p), off++) {
      Ch c = {g_utf8_get_char(p), off};
      if (c.c == 0xAD && !shy && m->loose) continue;
      if (c.c == 0xFFFC) {
        GtkTextIter oi;
        gtk_text_buffer_get_iter_at_offset(f->b, &oi, off);
        WObj *o = wo_of(gtk_text_iter_get_child_anchor(&oi));
        if (o && o->type != WO_PB && o->type != WO_LABEL && !o->table && wo_invisible(o)) continue;
      } else c.c = wm_fold(m, c.c);
      g_array_append_val(r, c);
    }
    g_free(t);
    it = n;
  }
  return r;
}

static void find_in(WDoc *d, WFlow *f, const WMatcher *m, int page) {
  GtkTextIter s, e;
  gtk_text_buffer_get_bounds(f->b, &s, &e);
  GArray *t = read_text(d, f, m, &s, &e);
  gunichar *c = g_new(gunichar, t->len + 1);
#define CH(i) g_array_index(t, Ch, i)
  for (guint i = 0; i < t->len; i++) c[i] = CH(i).c;
  for (int i = 0; i < (int)t->len && d->matches->len < MOST; ) {
    if (c[i] == 0xFFFC) {
      gtk_text_buffer_get_iter_at_offset(f->b, &s, CH(i).off);
      WObj *o = wo_of(gtk_text_iter_get_child_anchor(&s));
      for (guint r = 0; o && o->table && r < o->table->rows->len; r++) {
        WRow *row = o->table->rows->pdata[r];
        for (guint k = 0; k < row->cells->len; k++) { WCell *x = row->cells->pdata[k]; if (x->vmerge != 2) find_in(d, x->flow, m, page); }
      }
      i++;
      continue;
    }
    if (!wm_at(m, c, t->len, i)) { i++; continue; }
    WMatch w = {f, CH(i).off, CH(i + m->n - 1).off + 1, page};
    f->ref++;
    g_array_append_val(d->matches, w);
    if (!f->marks) f->marks = g_array_new(FALSE, FALSE, sizeof(int));
    g_array_append_val(f->marks, w.s);
    g_array_append_val(f->marks, w.e);
    i += m->n;
  }
#undef CH
  g_free(c);
  g_array_unref(t);
}

static gboolean is_obj(gunichar c, gpointer data) { return c == 0xFFFC; }

static void find_boxes(WDoc *d, WFlow *f, const WMatcher *m) {
  GtkTextIter it;
  gtk_text_buffer_get_start_iter(f->b, &it);
  do {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
    for (guint i = 0; o && o->shapes && i < o->shapes->len; i++) {
      WShape *s = o->shapes->pdata[i];
      if (s->flow) find_in(d, s->flow, m, -1);
    }
  } while (gtk_text_iter_forward_find_char(&it, is_obj, NULL, NULL));
}

static void look(WDoc *d, const char *text) {
  int opt = (d->od->find_case ? 1 : 0) | (d->od->find_word ? 2 : 0);
  if (!d->matches) d->matches = g_array_new(FALSE, FALSE, sizeof(WMatch));
  if (opt == d->find_opt && !g_strcmp0(text, d->find_text)) return;
  wv_find_forget(d);
  d->find_text = g_strdup(text);
  d->find_opt = opt;
  WMatcher m;
  wm_init(&m, text, opt & 1, (opt & 2) != 0, TRUE);
  find_in(d, d->body, &m, -1);
  find_boxes(d, d->body, &m);
  for (guint i = 0; i < d->notes->len; i++) { WNote *n = d->notes->pdata[i]; if (n->placed) find_in(d, n->flow, &m, -1); }
  for (guint i = 0; i < d->parts->len; i++)
    for (guint p = 0; p < d->pages->len; p++) {
      WPage *pg = d->pages->pdata[p];
      if (pg->hdr == d->parts->pdata[i] || pg->ftr == d->parts->pdata[i]) { find_in(d, ((WPart *)d->parts->pdata[i])->flow, &m, p); break; }
    }
  wm_clear(&m);
  if (d->view) gtk_widget_queue_draw(d->view);
}

static int chain(WFlow *f, int off, Up *u, int max) {
  int n = 0;
  u[n++] = (Up){f, off, NULL};
  GtkTextIter it;
  for (WFlow *up; n < max && (up = wf_parent(f, &it)); f = up) u[n++] = (Up){up, gtk_text_iter_get_offset(&it), f->cell};
  return n;
}

static int order(const Up *a, int na, const Up *b, int nb) {
  int i = na - 1, k = nb - 1;
  for (; i >= 0 && k >= 0; i--, k--) {
    if (a[i].f != b[k].f) return 2;
    if (a[i].off != b[k].off) return (i && !a[i].c) || (k && !b[k].c) ? 2 : a[i].off < b[k].off ? -1 : 1;
    if (!i || !k) return i ? 1 : k ? -1 : 0;
    WCell *x = a[i].c, *y = b[k].c;
    if (!x || !y) { if (a[i - 1].f != b[k - 1].f) return 2; continue; }
    if (x != y) return x->row != y->row ? (x->row < y->row ? -1 : 1) : x->col < y->col ? -1 : 1;
  }
  return 0;
}

static int sel_start(WDoc *d, int *end) {
  GtkTextIter a, b;
  gtk_text_buffer_get_selection_bounds(d->act->b, &a, &b);
  *end = gtk_text_iter_get_offset(&b);
  return gtk_text_iter_get_offset(&a);
}

static int current(WDoc *d) {
  int e, s = d->act ? sel_start(d, &e) : 0;
  if (!d->act || s == e || d->csel.t) return -1;
#define M(i) g_array_index(d->matches, WMatch, i)
  if (d->match_idx >= 0 && d->match_idx < (int)d->matches->len && M(d->match_idx).f == d->act && M(d->match_idx).s == s && M(d->match_idx).e == e) return d->match_idx;
  for (guint i = 0; i < d->matches->len; i++) if (M(i).f == d->act && M(i).s == s && M(i).e == e) return i;
  return -1;
}

static int from_caret(WDoc *d) {
  if (!d->act) return 0;
  Up c[16], u[16];
  int e, s = sel_start(d, &e), nc = chain(d->act, s, c, 16), n = d->matches->len, last = -1;
  for (int i = 0; i < n; i++) {
    int o = order(u, chain(M(i).f, M(i).s, u, 16), c, nc);
    if (o == 0 || o == 1) return i;
    if (o == -1) last = i;
  }
  return (last + 1) % n;
}

static void show(WDoc *d, int i) {
  WMatch m = M(i);
  d->match_idx = i;
  wv_reveal(d, m.f, m.s, m.e, m.page);
}

gboolean wv_find(WDoc *d, const char *text, gboolean back) {
  if (!text || !*text) { wv_find_forget(d); g_clear_pointer(&d->find_last, g_free); return FALSE; }
  look(d, text);
  char *key = g_strdup_printf("%d%s", d->find_opt, text);
  gboolean fresh = g_strcmp0(key, d->find_last);
  g_free(d->find_last);
  d->find_last = key;
  int n = d->matches->len, i = n && !fresh ? current(d) : -1;
  if (!n) return FALSE;
  if (i >= 0) i = (i + (back ? n - 1 : 1)) % n;
  else {
    i = from_caret(d);
    if (back) i = (i + n - 1) % n;
  }
  show(d, i);
  return TRUE;
}

int wv_find_count(WDoc *d, const char *text, int *cur) {
  if (cur) *cur = 0;
  if (!text || !*text) return 0;
  look(d, text);
  if (cur) *cur = current(d) + 1;
  return d->matches->len;
}

static gboolean can(WDoc *d, WFlow *f) {
  for (GtkTextIter it; f; f = wf_parent(f, &it)) if (f->readonly || (f->cell && (!f->cell->table || f->cell->table->readonly))) return FALSE;
  return TRUE;
}

static int put(WDoc *d, const WMatch *m, const char *with) {
  WFlow *f = m->f;
  wu_attach(d, f->b);
  int n = g_utf8_strlen(with, -1), at = m->e;
  GArray *off = g_array_new(FALSE, FALSE, sizeof(int));
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(f->b, &s, m->s);
  while (gtk_text_iter_get_offset(&s) < m->e) {
    if (d->has_rev && wr_fwd_dead(&s)) continue;
    int o = gtk_text_iter_get_offset(&s);
    if (o < m->e && gtk_text_iter_get_char(&s) != 0xFFFC) g_array_append_val(off, o);
    if (!gtk_text_iter_forward_char(&s)) break;
  }
  if (n && off->len) wr_put_text(d, f, at, with, n, g_array_index(off, int, 0), -1);
  for (int i = (int)off->len - 1; i >= 0; i--) {
    int hi = g_array_index(off, int, i), lo = hi;
    while (i > 0 && g_array_index(off, int, i - 1) == lo - 1) { lo--; i--; }
    gtk_text_buffer_get_iter_at_offset(f->b, &s, lo);
    gtk_text_buffer_get_iter_at_offset(f->b, &e, hi + 1);
    int had = gtk_text_buffer_get_char_count(f->b);
    wr_erase(d, f->b, &s, &e);
    at += gtk_text_buffer_get_char_count(f->b) - had;
  }
  g_array_unref(off);
  return at + n;
}

void wv_put(WDoc *d, const WMatch *m, const char *with) {
  if (!d->editing || d->rev_view || !can(d, m->f)) return;
  WFlow *f = m->f;
  WMatch c = *m;
  g_hash_table_remove_all(d->pending_fmt);
  d->osel = NULL;
  d->line_end = FALSE;
  f->ref++;
  wu_seal(d);
  wu_begin(d);
  int end = put(d, &c, with);
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(f->b, &it, end);
  gtk_text_buffer_place_cursor(f->b, &it);
  wu_end(d);
  wu_seal(d);
  d->sp_typing = FALSE;
  wv_find_forget(d);
  web_sync(d);
  wv_queue_status(d);
  wf_free(f);
}

int wv_replace(WDoc *d, const char *text, const char *with_in, gboolean all) {
  if (!d->editing || d->rev_view || !d->undo || !text || !*text) return 0;
  look(d, text);
  char *with = g_strdelimit(g_strdup(with_in ? with_in : ""), "\r\n", ' ');
  int done = 0;
  if (!all) {
    int cur = current(d);
    if (cur >= 0 && can(d, M(cur).f)) { wv_put(d, &M(cur), with); done = 1; }
    wv_find(d, text, FALSE);
  } else if (d->matches->len) {
    GArray *list = d->matches;
    d->matches = NULL;
    g_clear_pointer(&d->find_text, g_free);
    g_hash_table_remove_all(d->pending_fmt);
    d->osel = NULL;
    d->line_end = FALSE;
    wu_seal(d);
    wu_begin(d);
    for (guint i = list->len; i-- > 0; ) {
      WMatch *m = &g_array_index(list, WMatch, i);
      if (!can(d, m->f)) continue;
      put(d, m, with);
      done++;
    }
    wu_end(d);
    wu_seal(d);
    d->sp_typing = FALSE;
    d->matches = list;
    wv_find_forget(d);
    web_sync(d);
    wv_queue_status(d);
    look(d, text);
  }
  g_free(with);
  return done;
}
#undef M
