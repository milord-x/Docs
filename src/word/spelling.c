#include "word.h"
#include "spell.h"
#include <string.h>

typedef struct { GString *t; GArray *at; GArray *out; } Text;

static void found(int from, int to, gpointer data) {
  Text *x = data;
  int a = g_utf8_pointer_to_offset(x->t->str, x->t->str + from), z = g_utf8_pointer_to_offset(x->t->str, x->t->str + to);
  int v[2] = {g_array_index(x->at, int, a), g_array_index(x->at, int, z - 1) + 1};
  g_array_append_vals(x->out, v, 2);
}

static GArray *check(WFlow *f, int line) {
  Text x = {g_string_new(NULL), g_array_new(FALSE, FALSE, sizeof(int)), g_array_new(FALSE, FALSE, sizeof(int))};
  GtkTextIter it, e;
  gtk_text_buffer_get_iter_at_line(f->b, &it, line);
  e = it;
  if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
  int base = gtk_text_iter_get_offset(&it);
  while (gtk_text_iter_compare(&it, &e) < 0) {
    GtkTextIter n = it;
    if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL) || gtk_text_iter_compare(&n, &e) > 0) n = e;
    gboolean gone = FALSE, other = FALSE;
    GSList *tags = gtk_text_iter_get_tags(&it);
    for (GSList *t = tags; t; t = t->next) {
      WTag *w = wt_info(t->data);
      if (!w) continue;
      if (w->kind == WK_DEL || (w->kind == WK_HIDDEN && w->v[0])) gone = TRUE;
      if (w->kind == WK_LINK || w->kind == WK_RAWCH) other = TRUE;
    }
    g_slist_free(tags);
    char *s = gone ? NULL : gtk_text_iter_get_slice(&it, &n);
    int off = gtk_text_iter_get_offset(&it);
    for (const char *p = s; p && *p; p = g_utf8_next_char(p), off++) {
      gunichar c = g_utf8_get_char(p);
      int at = off - base;
      if (c == 0xFFFC) {
        GtkTextIter oi;
        gtk_text_buffer_get_iter_at_offset(f->b, &oi, off);
        WObj *o = wo_of(gtk_text_iter_get_child_anchor(&oi));
        if (o && wo_invisible(o)) continue;
      }
      g_string_append_unichar(x.t, other ? 0xFFFC : c);
      g_array_append_val(x.at, at);
    }
    g_free(s);
    it = n;
  }
  od_spell_each(x.t->str, x.t->len, found, &x);
  g_string_free(x.t, TRUE);
  g_array_unref(x.at);
  return x.out;
}

GArray *wq_words(WFlow *f, int line) {
  WDoc *d = f->d;
  WPar *p = line < (int)f->pars->len ? f->pars->pdata[line] : NULL;
  if (!p || p->table || !d->editing || d->rev_view || d->printing || f->readonly || !od_spell_on()) return NULL;
  guint age = od_spell_age() + 1;
  if (p->sp_age != age) {
    if (p->sp) g_array_unref(p->sp);
    p->sp = check(f, line);
    if (!p->sp->len) g_clear_pointer(&p->sp, g_array_unref);
    p->sp_age = age;
  }
  return p->sp;
}

gboolean wq_typing(WFlow *f, int a, int z) {
  WDoc *d = f->d;
  if (!d->sp_typing || d->act != f) return FALSE;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_mark(f->b, &it, gtk_text_buffer_get_insert(f->b));
  int c = gtk_text_iter_get_offset(&it);
  return c >= a && c <= z;
}

typedef struct { WDoc *d; WMatch m; guint stamp; } Pick;

static void picked(const char *word, gpointer data) {
  Pick *p = data;
  if (word && wu_stamp(p->d) == p->stamp) wv_put(p->d, &p->m, word);
  gtk_widget_queue_draw(p->d->view);
}

void wq_menu(WDoc *d, GtkWidget *pop) {
  WFlow *f = d->act;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_mark(f->b, &it, gtk_text_buffer_get_insert(f->b));
  int at = gtk_text_iter_get_offset(&it), line = gtk_text_iter_get_line(&it), base = at - gtk_text_iter_get_line_offset(&it);
  GArray *w = f->pars ? wq_words(f, line) : NULL;
  for (guint i = 0; w && i + 1 < w->len; i += 2) {
    int a = base + g_array_index(w, int, i), z = base + g_array_index(w, int, i + 1);
    if (at < a || at > z) continue;
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(f->b, &s, a);
    gtk_text_buffer_get_iter_at_offset(f->b, &e, z);
    char *raw = wr_text(d, f->b, &s, &e), **parts = g_strsplit(raw, "\xEF\xBF\xBC", -1), *t = g_strjoinv(NULL, parts);
    Pick *p = g_new(Pick, 1);
    *p = (Pick){d, {f, a, z, -1}, wu_stamp(d)};
    od_spell_menu(pop, t, picked, p, g_free);
    g_free(t);
    g_free(raw);
    g_strfreev(parts);
    return;
  }
}
