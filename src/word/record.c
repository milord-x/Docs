#include "word.h"
#include "ui.h"
#include <string.h>
#include <stdlib.h>

typedef struct { GtkTextBuffer *b; GtkTextMark *a, *z; } Span;
struct WRec {
  GArray *ins;
  GArray *fmt;
  gboolean busy;
};

static struct WRec *rec(WDoc *d) {
  if (!d->rec) {
    d->rec = g_new0(struct WRec, 1);
    d->rec->ins = g_array_new(FALSE, FALSE, sizeof(Span));
    d->rec->fmt = g_array_new(FALSE, FALSE, sizeof(Span));
  }
  return d->rec;
}

static void spans_clear(GArray *a) {
  for (guint i = 0; i < a->len; i++) {
    Span *s = &g_array_index(a, Span, i);
    gtk_text_buffer_delete_mark(s->b, s->a);
    gtk_text_buffer_delete_mark(s->b, s->z);
    g_object_unref(s->b);
  }
  g_array_set_size(a, 0);
}

void wr_free(WDoc *d) {
  if (!d->rec) return;
  spans_clear(d->rec->ins);
  spans_clear(d->rec->fmt);
  g_array_unref(d->rec->ins);
  g_array_unref(d->rec->fmt);
  g_clear_pointer(&d->rec, g_free);
}

gboolean wr_on(WDoc *d) { return d->track && d->undo && !d->loading && !d->replaying && !d->rev_raw; }

char *wr_author(void) {
  char *s = g_strstrip(od_setting_string("author", ""));
  if (*s) return s;
  g_free(s);
  const char *n = g_get_real_name();
  if (!n || !*n || !strcmp(n, "Unknown")) n = g_get_user_name();
  return n && *n ? g_strdup(n) : g_strdup(_("Автор"));
}

char *wr_initials(const char *name) {
  GString *r = g_string_new(NULL);
  gboolean start = TRUE;
  for (const char *p = name; *p && g_utf8_strlen(r->str, -1) < 3; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (start && g_unichar_isalnum(c)) g_string_append_unichar(r, g_unichar_toupper(c));
    start = g_unichar_isspace(c) || c == '-';
  }
  return g_string_free(r, FALSE);
}

static const char *me(WDoc *d) {
  if (d->rev_ai) return g_intern_static_string("Docs AI");
  char *n = wr_author();
  const char *r = g_intern_string(n);
  g_free(n);
  return r;
}

gboolean wr_mine(WDoc *d, const WTag *t) { return t && t->who == me(d); }

char *wr_stamp(WDoc *d, const char *el) {
  GDateTime *t = g_date_time_new_now_local();
  char *when = g_date_time_format(t, "%Y-%m-%dT%H:%M:00Z"), *who = g_markup_escape_text(me(d), -1);
  char *r = g_strdup_printf("%s w:id=\"@\" w:author=\"%s\" w:date=\"%s\"", el, who, when);
  g_date_time_unref(t);
  g_free(when);
  g_free(who);
  return r;
}

static gint64 minute_of(const char *tag) {
  int y, m, dd, h, mi;
  const char *p = strstr(tag, " w:date=\"");
  if (!p || sscanf(p + 9, "%d-%d-%dT%d:%d", &y, &m, &dd, &h, &mi) != 5) return -1;
  return ((((gint64)y * 12 + m) * 31 + dd) * 24 + h) * 60 + mi;
}

static GtkTextTag *tag_k(const GtkTextIter *it, WKind k) {
  GSList *tags = gtk_text_iter_get_tags(it);
  GtkTextTag *r = NULL;
  for (GSList *l = tags; l; l = l->next) { WTag *t = wt_info(l->data); if (t && t->kind == k) r = l->data; }
  g_slist_free(tags);
  return r;
}

static GtkTextTag *own_tag(WDoc *d, GtkTextBuffer *b, WKind k, int a, int z) {
  char *now = wr_stamp(d, k == WK_INS ? "w:ins" : "w:del");
  gint64 t = minute_of(now);
  GtkTextTag *r = NULL;
  for (int i = 0; i < 2 && !r; i++) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_offset(b, &it, i ? z : MAX(0, a - 1));
    if (!i && !a) continue;
    GtkTextTag *n = tag_k(&it, k);
    WTag *w = wt_info(n);
    if (w && wr_mine(d, w) && g_str_has_prefix(w->s, k == WK_INS ? "w:ins " : "w:del ") && t - minute_of(w->s) >= 0 && t - minute_of(w->s) < 30) r = n;
  }
  if (!r) r = wt_str(d, k, now);
  g_free(now);
  return r;
}

gboolean wr_dead(GtkTextIter *it) { return tag_k(it, WK_DEL) != NULL; }

static gboolean is_label(const GtkTextIter *it) { WObj *o = wo_of(gtk_text_iter_get_child_anchor(it)); return o && o->type == WO_LABEL; }

static gboolean row_has(WRow *r, const char *el) { return r->trpr && strstr(r->trpr, el); }

static gboolean live_block(GtkTextIter *ls) {
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(ls));
  if (!o) return FALSE;
  if (o->type == WO_PB) return !wr_dead(ls);
  if (o->type == WO_BLOCKRAW || (o->table && o->table->readonly)) return TRUE;
  if (!o->table) return FALSE;
  for (guint i = 0; i < o->table->rows->len; i++) if (!row_has(o->table->rows->pdata[i], "<w:del ")) return TRUE;
  return FALSE;
}

static gboolean dead_block(GtkTextIter *ls) { WObj *o = wo_of(gtk_text_iter_get_child_anchor(ls)); return o && o->table && !live_block(ls); }

gboolean wr_fwd_dead(GtkTextIter *it) {
  gboolean moved = FALSE;
  while (!gtk_text_iter_is_end(it)) {
    if (wr_dead(it)) {
      if (gtk_text_iter_get_char(it) == '\n') {
        GtkTextIter n = *it;
        if (!gtk_text_iter_forward_char(&n) || live_block(&n)) break;
      }
      gtk_text_iter_forward_char(it);
    } else if (gtk_text_iter_starts_line(it) && dead_block(it)) gtk_text_iter_forward_line(it);
    else if (moved && is_label(it)) gtk_text_iter_forward_char(it);
    else break;
    moved = TRUE;
  }
  return moved;
}

gboolean wr_back_dead(GtkTextIter *it) {
  gboolean moved = FALSE;
  for (GtkTextIter p = *it; gtk_text_iter_backward_char(&p); ) {
    GtkTextIter q = p, ls = p;
    if (is_label(&p) && gtk_text_iter_starts_line(&p)) { if (!gtk_text_iter_backward_char(&q)) break; }
    gtk_text_iter_set_line_offset(&ls, 0);
    if (dead_block(&ls)) { *it = p = ls; moved = TRUE; continue; }
    if (gtk_text_iter_get_char(&q) == '\n') {
      ls = q;
      gtk_text_iter_set_line_offset(&ls, 0);
      if (dead_block(&ls)) { *it = p = ls; moved = TRUE; continue; }
      ls = q;
      gtk_text_iter_forward_char(&ls);
      if (live_block(&ls)) break;
    }
    if (!wr_dead(&q)) break;
    *it = p = q;
    moved = TRUE;
  }
  return moved;
}

static void line_end(GtkTextIter *it) { if (!gtk_text_iter_ends_line(it)) gtk_text_iter_forward_to_line_end(it); }

void wr_para(const GtkTextIter *at, GtkTextIter *s, GtkTextIter *e) {
  *s = *e = *at;
  gtk_text_iter_set_line_offset(s, 0);
  line_end(e);
  gtk_text_iter_set_line_offset(s, 0);
  if (wo_of(gtk_text_iter_get_child_anchor(s)) && (live_block(s) || dead_block(s)) && gtk_text_iter_get_char(e) != 0x2029) {
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(s));
    if (o->type != WO_PB) return;
  }
  while (!gtk_text_iter_is_start(s)) {
    GtkTextIter p = *s, ls;
    gtk_text_iter_backward_char(&p);
    gunichar c = gtk_text_iter_get_char(&p);
    ls = p;
    gtk_text_iter_set_line_offset(&ls, 0);
    if (c == '\n' && !dead_block(&ls) && (!wr_dead(&p) || live_block(s))) break;
    *s = ls;
  }
  while (dead_block(s) && gtk_text_iter_forward_line(s)) {}
  while (TRUE) {
    GtkTextIter n = *e;
    gunichar c = gtk_text_iter_get_char(e);
    if ((c != '\n' && c != 0x2029) || !gtk_text_iter_forward_char(&n) || gtk_text_iter_is_end(&n)) break;
    if (c == '\n') {
      if (!wr_dead(e)) break;
      while (dead_block(&n) && gtk_text_iter_forward_line(&n)) {}
      if (live_block(&n) || gtk_text_iter_is_end(&n)) break;
    }
    line_end(&n);
    *e = n;
  }
}

gboolean wr_ghost(WObj *o) {
  static const char *const el[] = {"bookmark", "perm", "commentRange", "proofErr", "move", "customXml"};
  if (!o || o->type != WO_RAW || !o->xml || !g_str_has_prefix(o->xml, "<w:")) return FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(el); i++) if (g_str_has_prefix(o->xml + 3, el[i])) return TRUE;
  return FALSE;
}

static gboolean plain_obj(WObj *o) { return o && !wr_ghost(o) && o->type != WO_LABEL && o->type != WO_TABLE && o->type != WO_BLOCKRAW && !o->mark && !o->block; }

static char *with_mark(const char *trpr, const char *el) {
  if (!trpr || g_str_has_suffix(trpr, "<w:trPr/>")) return g_strdup_printf("<w:trPr>%s</w:trPr>", el);
  const char *at = strstr(trpr, "<w:trPrChange");
  if (!at) at = g_strrstr(trpr, "</w:trPr>");
  return at ? g_strdup_printf("%.*s%s%s", (int)(at - trpr), trpr, el, at) : g_strdup_printf("<w:trPr>%s</w:trPr>", el);
}

static void rows_mark(WDoc *d, WTable *t, int r0, int r1, const char *el) {
  char *s = wr_stamp(d, el), *x = g_strdup_printf("<%s/>", s), *key = g_strdup_printf("<%s ", el);
  for (int r = r0; r <= r1; r++) {
    WRow *row = t->rows->pdata[r];
    if (row_has(row, key)) continue;
    char *n = with_mark(row->trpr, x);
    g_free(row->trpr);
    row->trpr = n;
  }
  g_free(key);
  g_free(x);
  g_free(s);
  d->has_rev = TRUE;
}

void wr_rows_inserted(WDoc *d, WTable *t, int r0, int r1) { if (!t->readonly) rows_mark(d, t, r0, r1, "w:ins"); }

static void mark_inserted(WDoc *d, GtkTextBuffer *b, int a, int z) {
  GtkTextTag *own = own_tag(d, b, WK_INS, a, z);
  for (int p = a; p < z; ) {
    GtkTextIter it, n, ls;
    gtk_text_buffer_get_iter_at_offset(b, &it, p);
    n = it;
    if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL)) gtk_text_buffer_get_end_iter(b, &n);
    int e = MIN(z, gtk_text_iter_get_offset(&n));
    WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
    ls = it;
    gtk_text_iter_set_line_offset(&ls, 0);
    WObj *blk = wo_of(gtk_text_iter_get_child_anchor(&ls));
    gboolean none = o ? !plain_obj(o) : gtk_text_iter_get_char(&it) == '\n' && blk && (blk->type == WO_TABLE || blk->type == WO_BLOCKRAW);
    if (o || none) e = p + 1;
    else {
      char *t = gtk_text_buffer_get_slice(b, &it, &n, TRUE);
      int k = 0;
      for (const char *q = t; *q && p + k < e; q = g_utf8_next_char(q), k++) if (k && g_utf8_get_char(q) == 0xFFFC) break;
      e = MIN(e, p + MAX(1, k));
      g_free(t);
    }
    gtk_text_buffer_get_iter_at_offset(b, &n, e);
    GSList *tags = gtk_text_iter_get_tags(&it);
    gboolean has = FALSE;
    for (GSList *l = tags; l; l = l->next) {
      WTag *t = wt_info(l->data);
      if (!t || t->kind < WK_INS || t->kind > WK_PCHG) continue;
      if (t->kind == WK_INS && !none && !has && wr_mine(d, t)) { has = TRUE; continue; }
      gtk_text_buffer_get_iter_at_offset(b, &it, p);
      gtk_text_buffer_get_iter_at_offset(b, &n, e);
      gtk_text_buffer_remove_tag(b, l->data, &it, &n);
    }
    g_slist_free(tags);
    if (!none && !has) {
      gtk_text_buffer_get_iter_at_offset(b, &it, p);
      gtk_text_buffer_get_iter_at_offset(b, &n, e);
      gtk_text_buffer_apply_tag(b, own, &it, &n);
    }
    if (o && o->table && !o->table->readonly) {
      WTable *before = wtab_state(d, o->table);
      wr_rows_inserted(d, o->table, 0, (int)o->table->rows->len - 1);
      wu_table(d, o->table, before);
    }
    p = e;
  }
}

GSList *wr_look(const GtkTextIter *nl) {
  GSList *tags = gtk_text_iter_get_tags(nl), *r = NULL;
  for (GSList *l = tags; l; l = l->next) {
    WTag *t = wt_info(l->data);
    if (t && WK_IS_PARA(t->kind) && t->kind != WK_SECT && t->kind != WK_PB && t->kind != WK_BLOCK) r = g_slist_prepend(r, l->data);
  }
  g_slist_free(tags);
  return r;
}

void wr_set_look(GtkTextBuffer *b, int off, GSList *want) {
  GtkTextIter ls, le, nl;
  gtk_text_buffer_get_iter_at_offset(b, &nl, off);
  ls = nl;
  gtk_text_iter_set_line_offset(&ls, 0);
  for (GtkTextIter p = ls; gtk_text_iter_backward_char(&p) && gtk_text_iter_get_char(&p) == 0x2029; p = ls) { ls = p; gtk_text_iter_set_line_offset(&ls, 0); }
  int a = gtk_text_iter_get_offset(&ls);
  GHashTable *seen = g_hash_table_new(NULL, NULL);
  for (GtkTextIter it = ls; gtk_text_iter_compare(&it, &nl) <= 0; ) {
    GSList *have = wr_look(&it);
    for (GSList *l = have; l; l = l->next) if (!g_slist_find(want, l->data)) g_hash_table_add(seen, l->data);
    g_slist_free(have);
    if (!gtk_text_iter_forward_to_tag_toggle(&it, NULL)) break;
  }
  GHashTableIter hi;
  gpointer k;
  g_hash_table_iter_init(&hi, seen);
  while (g_hash_table_iter_next(&hi, &k, NULL)) {
    gtk_text_buffer_get_iter_at_offset(b, &ls, a);
    gtk_text_buffer_get_iter_at_offset(b, &le, off + 1);
    gtk_text_buffer_remove_tag(b, k, &ls, &le);
  }
  g_hash_table_unref(seen);
  for (GSList *l = want; l; l = l->next) {
    gtk_text_buffer_get_iter_at_offset(b, &ls, a);
    gtk_text_buffer_get_iter_at_offset(b, &le, off + 1);
    GtkTextIter t = ls;
    if (gtk_text_iter_has_tag(&t, l->data) && (!gtk_text_iter_forward_to_tag_toggle(&t, l->data) || gtk_text_iter_compare(&t, &le) >= 0)) continue;
    gtk_text_buffer_apply_tag(b, l->data, &ls, &le);
  }
}

static void span_add(GArray *a, GtkTextBuffer *b, int s, int e, gboolean one) {
  GtkTextIter i, k;
  for (int n = (int)a->len - 1; n >= 0; n--) {
    Span *x = &g_array_index(a, Span, n);
    if (x->b != b) continue;
    gtk_text_buffer_get_iter_at_mark(b, &i, x->a);
    gtk_text_buffer_get_iter_at_mark(b, &k, x->z);
    int xs = gtk_text_iter_get_offset(&i), xe = gtk_text_iter_get_offset(&k);
    if (!one && (s > xe || e < xs)) { if (n + 8 < (int)a->len) break; continue; }
    gtk_text_buffer_get_iter_at_offset(b, &i, MIN(s, xs));
    gtk_text_buffer_get_iter_at_offset(b, &k, MAX(e, xe));
    gtk_text_buffer_move_mark(b, x->a, &i);
    gtk_text_buffer_move_mark(b, x->z, &k);
    return;
  }
  gtk_text_buffer_get_iter_at_offset(b, &i, s);
  gtk_text_buffer_get_iter_at_offset(b, &k, e);
  Span n = {g_object_ref(b), gtk_text_buffer_create_mark(b, NULL, &i, TRUE), gtk_text_buffer_create_mark(b, NULL, &k, FALSE)};
  g_array_append_val(a, n);
}

void wr_inserted(WDoc *d, GtkTextBuffer *b, int off, int n) {
  if (!wr_on(d) || n < 1) return;
  GtkTextIter it, s, e;
  gtk_text_buffer_get_iter_at_offset(b, &it, off);
  if (n == 1 && is_label(&it)) return;
  span_add(rec(d)->ins, b, off, off + n, FALSE);
  mark_inserted(d, b, off, off + n);
  gtk_text_buffer_get_iter_at_offset(b, &it, off + n);
  GtkTextIter le = it;
  line_end(&le);
  if (gtk_text_iter_get_char(&le) != '\n' || !wr_dead(&le)) return;
  wr_para(&it, &s, &e);
  if (gtk_text_iter_equal(&le, &e)) return;
  GSList *live = wr_look(&e);
  gboolean keep = d->internal;
  d->internal = TRUE;
  for (int p = off; p < off + n; p++) {
    gtk_text_buffer_get_iter_at_offset(b, &it, p);
    if (gtk_text_iter_get_char(&it) == '\n') wr_set_look(b, p, live);
  }
  d->internal = keep;
  g_slist_free(live);
}

static void mark_changed(WDoc *d, GtkTextBuffer *b, int a, int z, GSList *tags, gboolean para);
static gboolean is_run(WKind k) { return WK_IS_RUN(k) && k != WK_LINK; }

void wr_swap_marks(WDoc *d, GtkTextBuffer *b, int old, int own) {
  GtkTextIter a, o, s, e;
  gtk_text_buffer_get_iter_at_offset(b, &a, old);
  gtk_text_buffer_get_iter_at_offset(b, &o, own);
  if (gtk_text_iter_get_char(&a) != '\n' || gtk_text_iter_get_char(&o) != '\n' || tag_k(&a, WK_INS) || tag_k(&a, WK_DEL)) return;
  GSList *was = gtk_text_iter_get_tags(&a);
  GtkTextTag *ins = tag_k(&o, WK_INS), *pc = tag_k(&a, WK_PCHG);
  struct WRec *r = rec(d);
  for (guint i = 0; i < r->ins->len; i++) {
    Span *x = &g_array_index(r->ins, Span, i);
    if (x->b != b) continue;
    gtk_text_buffer_get_iter_at_mark(b, &s, x->a);
    gtk_text_buffer_get_iter_at_mark(b, &e, x->z);
    if (gtk_text_iter_get_offset(&s) <= own && gtk_text_iter_get_offset(&e) > own) gtk_text_buffer_move_mark(b, x->z, &o);
  }
  e = o;
  gtk_text_iter_forward_char(&e);
  if (ins) gtk_text_buffer_remove_tag(b, ins, &o, &e);
  if (pc) {
    gtk_text_buffer_get_iter_at_offset(b, &s, own);
    gtk_text_buffer_get_iter_at_offset(b, &e, own + 1);
    gtk_text_buffer_apply_tag(b, pc, &s, &e);
    gtk_text_buffer_get_iter_at_offset(b, &s, old);
    gtk_text_buffer_get_iter_at_offset(b, &e, old + 1);
    gtk_text_buffer_remove_tag(b, pc, &s, &e);
  } else {
    GSList *now = NULL;
    for (GSList *l = was; l; l = l->next) if (wt_info(l->data) && wt_info(l->data)->kind != WK_SECT) now = g_slist_append(now, l->data);
    mark_changed(d, b, own, own + 1, now, TRUE);
    g_slist_free(now);
  }
  gtk_text_buffer_get_iter_at_offset(b, &s, own);
  GSList *now = gtk_text_iter_get_tags(&s);
  for (GSList *l = now; l; l = l->next)
    if (wt_info(l->data) && is_run(wt_info(l->data)->kind) && !g_slist_find(was, l->data)) {
      gtk_text_buffer_get_iter_at_offset(b, &s, own);
      gtk_text_buffer_get_iter_at_offset(b, &e, own + 1);
      gtk_text_buffer_remove_tag(b, l->data, &s, &e);
    }
  for (GSList *l = was; l; l = l->next)
    if (wt_info(l->data) && is_run(wt_info(l->data)->kind) && !g_slist_find(now, l->data)) {
      gtk_text_buffer_get_iter_at_offset(b, &s, own);
      gtk_text_buffer_get_iter_at_offset(b, &e, own + 1);
      gtk_text_buffer_apply_tag(b, l->data, &s, &e);
    }
  g_slist_free(now);
  gtk_text_buffer_get_iter_at_offset(b, &s, old);
  gtk_text_buffer_get_iter_at_offset(b, &e, old + 1);
  gtk_text_buffer_apply_tag(b, own_tag(d, b, WK_INS, old, old + 1), &s, &e);
  g_slist_free(was);
}

static void mark_changed(WDoc *d, GtkTextBuffer *b, int a, int z, GSList *tags, gboolean para) {
  char *el = wr_stamp(d, para ? "w:pPrChange" : "w:rPrChange"), *was = wdocx_props(d, tags, para);
  char *x = g_strdup_printf("<%s>%s</%s>", el, was, para ? "w:pPrChange" : "w:rPrChange");
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(b, &s, a);
  gtk_text_buffer_get_iter_at_offset(b, &e, z);
  gtk_text_buffer_apply_tag(b, wt_str(d, para ? WK_PCHG : WK_RCHG, x), &s, &e);
  span_add(rec(d)->fmt, b, a, z, TRUE);
  g_free(x);
  g_free(was);
  g_free(el);
}

void wr_format(WDoc *d, GtkTextBuffer *b, GtkTextTag *tag, const GtkTextIter *s, const GtkTextIter *e, gboolean apply) {
  WTag *w = wt_info(tag);
  if (!w || d->internal || !wr_on(d)) return;
  gboolean para = WK_IS_PARA(w->kind);
  if (para ? w->kind == WK_SECT || w->kind == WK_PB || w->kind == WK_BLOCK : !is_run(w->kind)) return;
  int z = gtk_text_iter_get_offset(e);
  for (int p = gtk_text_iter_get_offset(s); p < z; ) {
    GtkTextIter it, n;
    gtk_text_buffer_get_iter_at_offset(b, &it, p);
    n = it;
    if (para) {
      line_end(&it);
      p = gtk_text_iter_get_offset(&it);
      n = it;
      if (p >= z || !gtk_text_iter_forward_char(&n)) n = it;
      if (p >= z) break;
      if (gtk_text_iter_get_char(&it) != '\n') { p++; continue; }
    } else if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL)) gtk_text_buffer_get_end_iter(b, &n);
    int q = para ? p + 1 : MIN(z, gtk_text_iter_get_offset(&n));
    GSList *tags = gtk_text_iter_get_tags(&it);
    gboolean skip = (g_slist_find(tags, tag) != NULL) == apply, raw = FALSE;
    for (GSList *l = tags; l; l = l->next) {
      WTag *t = wt_info(l->data);
      if (!t) continue;
      if (t->kind == (para ? WK_PCHG : WK_RCHG) || t->kind == WK_BLOCK || t->kind == WK_LABEL || (t->kind == WK_INS && wr_mine(d, t))) skip = TRUE;
      if (t->kind == WK_PEXTRA && (g_str_has_prefix(t->s, "rPr\x02") || strstr(t->s, "\x01rPr\x02"))) raw = TRUE;
    }
    if (!para && !skip) {
      GtkTextIter nl = it;
      line_end(&nl);
      int k = gtk_text_iter_get_offset(&nl);
      if (k < q) { if (k == p) { q = p + 1; skip = raw; } else q = k; }
    }
    if (!skip) mark_changed(d, b, p, q, tags, para);
    g_slist_free(tags);
    p = q;
  }
}

static void drop_noop(WDoc *d, GtkTextBuffer *b, int a, int z) {
  for (int p = a; p < z; ) {
    GtkTextIter it, n;
    gtk_text_buffer_get_iter_at_offset(b, &it, p);
    n = it;
    if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL)) gtk_text_buffer_get_end_iter(b, &n);
    int q = MIN(z, gtk_text_iter_get_offset(&n));
    GSList *tags = gtk_text_iter_get_tags(&it);
    for (GSList *l = tags; l; l = l->next) {
      WTag *t = wt_info(l->data);
      if (!t || (t->kind != WK_RCHG && t->kind != WK_PCHG) || !wr_mine(d, t)) continue;
      const char *in = strchr(t->s, '>');
      char *now = wdocx_props(d, tags, t->kind == WK_PCHG);
      size_t len = strlen(now);
      if (in && !strncmp(in + 1, now, len) && g_str_has_prefix(in + 1 + len, "</w:") && strchr(in + 1 + len, '>')[1] == 0) {
        gtk_text_buffer_get_iter_at_offset(b, &it, p);
        gtk_text_buffer_get_iter_at_offset(b, &n, q);
        gtk_text_buffer_remove_tag(b, l->data, &it, &n);
      }
      g_free(now);
    }
    g_slist_free(tags);
    p = MAX(q, p + 1);
  }
}

void wr_commit(WDoc *d) {
  struct WRec *r = d->rec;
  if (!r || r->busy || (!r->ins->len && !r->fmt->len)) return;
  r->busy = TRUE;
  for (int k = 0; k < 2; k++) {
    GArray *a = k ? r->fmt : r->ins;
    for (guint i = 0; i < a->len; i++) {
      Span s = g_array_index(a, Span, i);
      GtkTextIter x, y;
      gtk_text_buffer_get_iter_at_mark(s.b, &x, s.a);
      gtk_text_buffer_get_iter_at_mark(s.b, &y, s.z);
      int from = gtk_text_iter_get_offset(&x), to = gtk_text_iter_get_offset(&y);
      if (from < to && wr_on(d)) { if (k) drop_noop(d, s.b, from, to); else mark_inserted(d, s.b, from, to); }
    }
    spans_clear(a);
  }
  r->busy = FALSE;
}

gboolean wr_live_in(GtkTextBuffer *b, int a, int z, int x, int y) {
  GtkTextIter it;
  for (int p = a; p < z; ) {
    if (p >= x && p < y) { p = y; continue; }
    gtk_text_buffer_get_iter_at_offset(b, &it, p);
    GtkTextIter q = it;
    if (gtk_text_iter_starts_line(&it) && dead_block(&it)) { if (!gtk_text_iter_forward_line(&it)) break; p = gtk_text_iter_get_offset(&it); continue; }
    if (wr_dead(&it)) { if (!gtk_text_iter_forward_to_tag_toggle(&q, NULL)) break; p = gtk_text_iter_get_offset(&q); continue; }
    if (!is_label(&it) && gtk_text_iter_get_char(&it) != '\n' && !wr_ghost(wo_of(gtk_text_iter_get_child_anchor(&it)))) return TRUE;
    p++;
  }
  return FALSE;
}

static void really_delete(GtkTextBuffer *b, int a, int z) {
  GtkTextIter s, e;
  gtk_text_buffer_get_iter_at_offset(b, &s, a);
  gtk_text_buffer_get_iter_at_offset(b, &e, z);
  gtk_text_buffer_delete(b, &s, &e);
}

static void mark_deleted(WDoc *d, GtkTextBuffer *b, int a, int z) {
  GtkTextIter s, e;
  GtkTextTag *t = own_tag(d, b, WK_DEL, a, z);
  gtk_text_buffer_get_iter_at_offset(b, &s, a);
  gtk_text_buffer_get_iter_at_offset(b, &e, z);
  gtk_text_buffer_apply_tag(b, t, &s, &e);
}

static gboolean own_row(WDoc *d, WRow *r) {
  const char *p = r->trpr ? strstr(r->trpr, "<w:ins ") : NULL;
  if (!p) return FALSE;
  char *x = g_strndup(p, strcspn(p, ">"));
  gboolean mine = wr_who(x) == me(d);
  g_free(x);
  return mine;
}

gboolean wr_erase_rows(WDoc *d, WTable *t, int r0, int r1) {
  r1 = MIN(r1, (int)t->rows->len - 1);
  gboolean all = r0 == 0 && r1 == (int)t->rows->len - 1;
  for (int r = r0; r <= r1 && all; r++) if (!own_row(d, t->rows->pdata[r])) all = FALSE;
  GtkTextBuffer *b;
  GtkTextIter s, e;
  if (all) {
    if (wo_where(t->obj, &b, &s)) {
      int off = gtk_text_iter_get_offset(&s);
      e = s;
      gtk_text_iter_forward_char(&e);
      really_delete(b, off, off + 1 + (gtk_text_iter_get_char(&e) == '\n'));
    }
    return FALSE;
  }
  for (int r = r1; r >= r0; r--) {
    if (!own_row(d, t->rows->pdata[r])) continue;
    d->rev_raw++;
    wtab_change(d, t, WT_DEL_ROW, r, 1);
    d->rev_raw--;
    r1--;
  }
  if (r1 < r0) return TRUE;
  for (int r = r0; r <= r1; r++) {
    WRow *row = t->rows->pdata[r];
    for (guint i = 0; i < row->cells->len; i++) {
      WCell *c = row->cells->pdata[i];
      wu_attach(d, c->buf);
      gtk_text_buffer_get_start_iter(c->buf, &s);
      gtk_text_buffer_get_iter_at_offset(c->buf, &e, MAX(0, gtk_text_buffer_get_char_count(c->buf) - 1));
      wr_erase(d, c->buf, &s, &e);
    }
  }
  WTable *before = wtab_state(d, t);
  rows_mark(d, t, r0, r1, "w:del");
  if (wo_where(t->obj, &b, &s)) { wf_touch(wf_of(b)); wf_dirty(wf_of(b), gtk_text_iter_get_line(&s), gtk_text_iter_get_line(&s)); }
  wu_table(d, t, before);
  return TRUE;
}

static void erase_char(WDoc *d, GtkTextBuffer *b, int q, gboolean own, int a, int z) {
  GtkTextIter it, ls, n, s, e;
  gtk_text_buffer_get_iter_at_offset(b, &it, q);
  ls = n = it;
  gtk_text_iter_set_line_offset(&ls, 0);
  WObj *o = wo_of(gtk_text_iter_get_child_anchor(&it));
  if (o) {
    if (o->type == WO_LABEL || o->mark || o->block || (!own && wr_ghost(o))) return;
    if (o->type == WO_BLOCKRAW || (o->table && o->table->readonly)) { really_delete(b, q, q + 2); return; }
    if (o->table) { wr_erase_rows(d, o->table, 0, (int)o->table->rows->len - 1); return; }
    if (own) really_delete(b, q, q + 1); else mark_deleted(d, b, q, q + 1);
    return;
  }
  WObj *blk = wo_of(gtk_text_iter_get_child_anchor(&ls));
  if (blk && (blk->type == WO_TABLE || blk->type == WO_BLOCKRAW)) return;
  if (!gtk_text_iter_forward_char(&n) || gtk_text_iter_is_end(&n) || tag_k(&it, WK_SECT)) return;
  if (live_block(&n)) {
    wr_para(&it, &s, &e);
    if (wr_live_in(b, gtk_text_iter_get_offset(&s), q, a, z)) return;
  }
  if (!own) { mark_deleted(d, b, q, q + 1); return; }
  really_delete(b, q, q + 1);
  gtk_text_buffer_get_iter_at_offset(b, &it, q);
  line_end(&it);
  if (gtk_text_iter_is_end(&it)) return;
  ls = it;
  gtk_text_iter_set_line_offset(&ls, 0);
  if (live_block(&ls) || dead_block(&ls)) return;
  GSList *tags = wr_look(&it);
  gboolean keep = d->internal;
  d->internal = TRUE;
  wr_set_look(b, gtk_text_iter_get_offset(&it), tags);
  d->internal = keep;
  g_slist_free(tags);
}

GSList *wr_own_look(WDoc *d, GSList *look, GtkTextIter *nl) {
  GString *x = g_string_new(NULL);
  GtkTextTag *mine = tag_k(nl, WK_PEXTRA);
  for (GSList *l = look, *n; l; l = n) {
    n = l->next;
    if (wt_info(l->data)->kind != WK_PEXTRA) continue;
    g_string_assign(x, wt_info(l->data)->s);
    look = g_slist_delete_link(look, l);
  }
  g_free(wr_cut_extra(x, "rPr"));
  GString *y = g_string_new(mine ? wt_info(mine)->s : "");
  char *r = wr_cut_extra(y, "rPr");
  if (r) g_string_append_printf(x, "%srPr\x02%s", x->len ? "\x01" : "", r);
  if (x->len) look = g_slist_prepend(look, wt_str(d, WK_PEXTRA, x->str));
  g_free(r);
  g_string_free(x, TRUE);
  g_string_free(y, TRUE);
  return look;
}

void wr_erase(WDoc *d, GtkTextBuffer *b, GtkTextIter *s, GtkTextIter *e) {
  if (!wr_on(d)) {
    GtkTextIter p = *e;
    if (gtk_text_iter_get_char(e) == '\n' && gtk_text_iter_backward_char(&p) && gtk_text_iter_compare(&p, s) >= 0) {
      WObj *o = wo_of(gtk_text_iter_get_child_anchor(&p));
      if (o && (o->table || o->type == WO_BLOCKRAW)) gtk_text_iter_forward_char(e);
    }
    gtk_text_buffer_delete(b, s, e);
    return;
  }
  int a = gtk_text_iter_get_offset(s), z = gtk_text_iter_get_offset(e);
  if (a >= z) return;
  wu_begin(d);
  GtkTextMark *ma = gtk_text_buffer_create_mark(b, NULL, s, TRUE), *mz = gtk_text_buffer_create_mark(b, NULL, e, FALSE);
  GtkTextIter ps, pe;
  wr_para(s, &ps, &pe);
  GSList *look = wr_live_in(b, gtk_text_iter_get_offset(&ps), a, 0, 0) ? wr_look(&pe) : NULL;
  for (int p = z; p > a; ) {
    GtkTextIter it, q;
    gtk_text_buffer_get_iter_at_offset(b, &it, p);
    q = it;
    if (!gtk_text_iter_backward_to_tag_toggle(&q, NULL) || gtk_text_iter_get_offset(&q) < a) gtk_text_buffer_get_iter_at_offset(b, &q, a);
    int so = gtk_text_iter_get_offset(&q);
    if (wr_dead(&q)) { p = so; continue; }
    GtkTextTag *ins = tag_k(&q, WK_INS);
    gboolean own = ins && wr_mine(d, wt_info(ins));
    char *t = gtk_text_buffer_get_slice(b, &q, &it, TRUE);
    int hi = p, at = p;
    for (const char *c = t + strlen(t); c > t; ) {
      c = g_utf8_prev_char(c);
      at--;
      gunichar ch = g_utf8_get_char(c);
      if (ch != '\n' && ch != 0xFFFC) continue;
      if (hi > at + 1) { if (own) really_delete(b, at + 1, hi); else mark_deleted(d, b, at + 1, hi); }
      erase_char(d, b, at, own, a, z);
      hi = at;
    }
    if (hi > so) { if (own) really_delete(b, so, hi); else mark_deleted(d, b, so, hi); }
    g_free(t);
    p = so;
  }
  gtk_text_buffer_get_iter_at_mark(b, s, ma);
  if (look) {
    wr_para(s, &ps, &pe);
    gboolean keep = d->internal;
    d->internal = FALSE;
    look = wr_own_look(d, look, &pe);
    if (gtk_text_iter_get_char(&pe) == '\n' && !dead_block(&ps)) wr_set_look(b, gtk_text_iter_get_offset(&pe), look);
    d->internal = keep;
    g_slist_free(look);
  }
  gtk_text_buffer_get_iter_at_mark(b, s, ma);
  gtk_text_buffer_get_iter_at_mark(b, e, mz);
  int so = gtk_text_iter_get_offset(s), eo = gtk_text_iter_get_offset(e);
  gtk_text_buffer_delete_mark(b, ma);
  gtk_text_buffer_delete_mark(b, mz);
  wu_end(d);
  gtk_text_buffer_get_iter_at_offset(b, s, so);
  gtk_text_buffer_get_iter_at_offset(b, e, eo);
}

static gboolean is_change(const char *lt) {
  static const char *const el[] = {"w:ins", "w:del", "w:moveFrom", "w:moveTo", "w:rPrChange", "w:pPrChange", "w:sectPrChange", "w:tblPrChange",
                                   "w:trPrChange", "w:tcPrChange", "w:tblPrExChange", "w:tblGridChange", "w:numberingChange", "w:cellIns", "w:cellDel", "w:cellMerge"};
  size_t n = strcspn(lt + 1, " />");
  for (guint i = 0; i < G_N_ELEMENTS(el); i++) if (strlen(el[i]) == n && !strncmp(lt + 1, el[i], n)) return TRUE;
  return FALSE;
}

static const char *next_id(const char *p, const char **val, int *len) {
  while ((p = strstr(p, " w:id=\""))) {
    const char *lt = p;
    while (*lt != '<') lt--;
    *val = p + 7;
    *len = (int)strcspn(*val, "\"");
    if (is_change(lt)) return *val + *len;
    p = *val;
  }
  return NULL;
}

int wr_top_id(const char *xml, int max) {
  for (const char *p = xml; p && (p = strstr(p, " w:id=\"")); p += 7) { long k = strtol(p + 7, NULL, 10); if (k > max && k < 0x3fffffff) max = (int)k; }
  return max;
}

void wr_number(GString *xml, const char *was, int *top) {
  const char *v;
  int n;
  GHashTable *twice = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL), *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  for (const char *p = was; p && (p = next_id(p, &v, &n)); ) {
    char *k = g_strndup(v, n);
    if (g_hash_table_contains(seen, k)) g_hash_table_add(twice, k); else g_hash_table_add(seen, k);
  }
  g_hash_table_remove_all(seen);
  *top = wr_top_id(xml->str, *top);
  GString *o = g_string_sized_new(xml->len + 1024);
  const char *from = xml->str;
  for (const char *p = from; (p = next_id(p, &v, &n)); ) {
    char *k = g_strndup(v, n);
    if (strcmp(k, "@") && (g_hash_table_contains(twice, k) || !g_hash_table_contains(seen, k))) { g_hash_table_add(seen, k); continue; }
    g_free(k);
    g_string_append_len(o, from, v - from);
    g_string_append_printf(o, "%d", ++*top);
    from = v + n;
  }
  if (from != xml->str) {
    g_string_append(o, from);
    g_string_truncate(xml, 0);
    g_string_append_len(xml, o->str, o->len);
  }
  g_string_free(o, TRUE);
  g_hash_table_unref(twice);
  g_hash_table_unref(seen);
}

void wr_set(WDoc *d, gboolean on) {
  if (d->track == on) return;
  d->track = on;
  if (d->undo) wu_seal(d);
  od_doc_set_modified(d->od, TRUE);
  wv_queue_status(d);
  web_sync(d);
}
