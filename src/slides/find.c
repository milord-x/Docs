#include "slides.h"
#include "find.h"
#include <string.h>

#define BREAK "\342\200\250"

typedef struct { int slide, shape, para, start, len; } Match;

struct SlFind {
  char *text;
  gboolean cased, word;
  guint state;
  GArray *matches;
  int at;
  Match last;
  gboolean has_last;
  GtkTextTag *tag;
};

static SlFind *find_of(Sl *sl) {
  if (!sl->find) {
    sl->find = g_new0(SlFind, 1);
    sl->find->matches = g_array_new(FALSE, FALSE, sizeof(Match));
    sl->find->at = -1;
  }
  return sl->find;
}

static gunichar plain(gunichar c, gboolean cased) {
  if (c == 0xa0 || c == 0x202f || c == 0x2028 || c == '\v') return ' ';
  return cased ? c : g_unichar_tolower(c);
}

static gboolean wordy(gunichar c) { return g_unichar_isalnum(c) || g_unichar_ismark(c) || c == '_'; }

static gboolean next_match(const char *hay, const char *needle, gboolean cased, gboolean word, int from, int *start, int *end) {
  if (!*needle) return FALSE;
  for (const char *p = hay + from; *p; p = g_utf8_next_char(p)) {
    const char *a = p, *b = needle;
    while (*a && *b && plain(g_utf8_get_char(a), cased) == plain(g_utf8_get_char(b), cased)) { a = g_utf8_next_char(a); b = g_utf8_next_char(b); }
    if (*b) continue;
    if (word) {
      gboolean first = wordy(g_utf8_get_char(needle)), last = wordy(g_utf8_get_char(g_utf8_find_prev_char(needle, needle + strlen(needle))));
      if (first && p > hay && wordy(g_utf8_get_char(g_utf8_prev_char(p)))) continue;
      if (last && *a && wordy(g_utf8_get_char(a))) continue;
    }
    *start = (int)(p - hay);
    *end = (int)(a - hay);
    return TRUE;
  }
  return FALSE;
}

static char *swapped(const char *t, const char *needle, const char *with, gboolean cased, gboolean word, int only, int *n) {
  GString *o = NULL;
  int from = 0, a, b, k = 0;
  while (next_match(t, needle, cased, word, from, &a, &b)) {
    if (!o) o = g_string_new(NULL);
    g_string_append_len(o, t + from, a - from);
    if (only < 0 || k == only) { g_string_append(o, with); ++*n; }
    else g_string_append_len(o, t + a, b - a);
    from = b;
    k++;
  }
  if (o) g_string_append(o, t + from);
  return o ? g_string_free(o, FALSE) : NULL;
}

char *sl_para_plain(const SlPara *p) {
  GString *s = g_string_new(NULL);
  for (int r = 0; r < p->n_runs; r++) g_string_append(s, p->runs[r].kind == SL_RUN_BREAK ? BREAK : p->runs[r].text ? p->runs[r].text : "");
  return g_string_free(s, FALSE);
}

static void shape_texts(SlShape *sh, SlShape *top, int top_i, GArray *out, int child) {
  SlTextAt a = {sh->text, top, sh, top_i, child, -1};
  if (sh->text) g_array_append_val(out, a);
  for (int i = 0; i < sh->n_children; i++) shape_texts(sh->children[i], top, top_i, out, sh == top ? i : child);
  for (int i = 0; sh->table && i < sh->table->rows * sh->table->cols; i++)
    if (sh->table->cells[i].text) { a = (SlTextAt){sh->table->cells[i].text, top, sh, top_i, child, i}; g_array_append_val(out, a); }
}

GArray *sl_slide_texts(const SlSlide *s) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(SlTextAt));
  for (int i = 0; i < s->n_shapes; i++) shape_texts(s->shapes[i], s->shapes[i], i, a, -1);
  return a;
}

static guint state_of(Sl *sl) {
  guint h = 5381;
  for (guint i = 0; i < sl->pres->slides->len; i++) {
    const SlSlide *s = sl->pres->slides->pdata[i];
    h = h * 33 + s->stamp;
    if (s->notes) h = h * 33 + g_str_hash(s->notes);
  }
  return h;
}

static int order(const Match *a, const Match *b) {
  int sa = a->shape < 0 ? G_MAXINT : a->shape, sb = b->shape < 0 ? G_MAXINT : b->shape;
  if (a->slide != b->slide) return a->slide < b->slide ? -1 : 1;
  if (sa != sb) return sa < sb ? -1 : 1;
  if (a->para != b->para) return a->para < b->para ? -1 : 1;
  return a->start < b->start ? -1 : a->start > b->start;
}

static void scan(Sl *sl, const char *text) {
  SlFind *f = find_of(sl);
  guint state = state_of(sl);
  if (f->text && !strcmp(f->text, text) && f->cased == sl->doc->find_case && f->word == sl->doc->find_word && f->state == state) return;
  if (f->at >= 0) { f->last = g_array_index(f->matches, Match, f->at); f->has_last = TRUE; }
  if (!f->text || strcmp(f->text, text)) { g_free(f->text); f->text = g_strdup(text); }
  f->cased = sl->doc->find_case;
  f->word = sl->doc->find_word;
  f->state = state;
  f->at = -1;
  g_array_set_size(f->matches, 0);
  for (guint i = 0; i < sl->pres->slides->len; i++) {
    const SlSlide *s = sl->pres->slides->pdata[i];
    GArray *texts = sl_slide_texts(s);
    int a, b;
    for (guint k = 0; k < texts->len; k++) {
      const SlText *t = g_array_index(texts, SlTextAt, k).text;
      for (int p = 0; p < t->n_paras; p++) {
        char *str = sl_para_plain(&t->paras[p]);
        for (int from = 0; next_match(str, f->text, f->cased, f->word, from, &a, &b); from = b) {
          Match m = {(int)i, (int)k, p, a, b - a};
          g_array_append_val(f->matches, m);
        }
        g_free(str);
      }
    }
    g_array_unref(texts);
    for (int from = 0; s->notes && next_match(s->notes, f->text, f->cased, f->word, from, &a, &b); from = b) {
      Match m = {(int)i, -1, 0, a, b - a};
      g_array_append_val(f->matches, m);
    }
  }
}

static void mark_notes(Sl *sl, const Match *m) {
  SlFind *f = find_of(sl);
  GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(sl->notes_view));
  GtkTextIter a, b;
  gtk_text_buffer_get_bounds(buf, &a, &b);
  if (f->tag) gtk_text_buffer_remove_tag(buf, f->tag, &a, &b);
  if (!m) return;
  if (!f->tag) f->tag = gtk_text_buffer_create_tag(buf, NULL, "background-rgba", &(GdkRGBA){1, .82, .15, .85}, "foreground", "#101010", NULL);
  const char *t = sl_cur_slide(sl)->notes;
  gtk_text_buffer_get_iter_at_offset(buf, &a, (int)g_utf8_pointer_to_offset(t, t + m->start));
  gtk_text_buffer_get_iter_at_offset(buf, &b, (int)g_utf8_pointer_to_offset(t, t + m->start + m->len));
  gtk_text_buffer_apply_tag(buf, f->tag, &a, &b);
  gtk_text_buffer_place_cursor(buf, &a);
  gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(sl->notes_view), &a, .1, FALSE, 0, 0);
}

static gboolean show_match(Sl *sl) {
  SlFind *f = find_of(sl);
  g_free(sl->find_text);
  sl->find_text = g_strdup(f->text);
  sl->hl_slide = -1;
  sl->hl_len = 0;
  mark_notes(sl, NULL);
  if (f->at < 0) { sl_view_flush(sl); return FALSE; }
  const Match *m = &g_array_index(f->matches, Match, f->at);
  if (m->shape >= 0) {
    sl->hl_slide = m->slide;
    sl->hl_shape = m->shape;
    sl->hl_para = m->para;
    sl->hl_start = m->start;
    sl->hl_len = m->len;
  }
  sl_view_flush(sl);
  sl_view_goto(sl, m->slide, FALSE);
  if (m->shape < 0) { sl_notes_reveal(sl); mark_notes(sl, m); }
  return TRUE;
}

static void clear(Sl *sl) {
  SlFind *f = find_of(sl);
  g_clear_pointer(&sl->find_text, g_free);
  sl->hl_slide = -1;
  sl->hl_len = 0;
  mark_notes(sl, NULL);
  g_clear_pointer(&f->text, g_free);
  g_array_set_size(f->matches, 0);
  f->at = -1;
  f->has_last = FALSE;
  sl_view_flush(sl);
}

gboolean sl_find(OdDoc *doc, const char *text, gboolean backwards) {
  Sl *sl = sl_of(doc);
  SlFind *f = find_of(sl);
  if (!text || !*text) { clear(sl); return FALSE; }
  sl_editor_commit_text(sl);
  gboolean same = f->text && !strcmp(f->text, text) && f->cased == doc->find_case && f->word == doc->find_word;
  scan(sl, text);
  int n = (int)f->matches->len;
  if (f->at >= 0 && g_array_index(f->matches, Match, f->at).slide == sl->cur) f->at = (f->at + (backwards ? n - 1 : 1)) % n;
  else {
    Match from = {sl->cur, backwards ? -1 : 0, backwards ? G_MAXINT : 0, backwards ? G_MAXINT : -1, 0};
    gboolean here = f->has_last && f->last.slide == sl->cur;
    if (here) from = f->last;
    f->at = -1;
    for (int i = 0; i < n; i++) {
      int c = order(&g_array_index(f->matches, Match, i), &from);
      if (backwards ? c < 0 || (c == 0 && !same) : c > 0 || (c == 0 && !same)) { f->at = i; if (!backwards) break; }
    }
    if (f->at < 0 && n) f->at = backwards ? n - 1 : 0;
  }
  f->has_last = FALSE;
  return show_match(sl);
}

int sl_find_count(OdDoc *doc, const char *text, int *current) {
  Sl *sl = sl_of(doc);
  if (current) *current = 0;
  if (!text || !*text) return 0;
  SlFind *f = find_of(sl);
  scan(sl, text);
  if (current) *current = f->at + 1;
  return (int)f->matches->len;
}

static int node_rank(const SlText *t, const SmKid *k, int para, int start, const char *needle, gboolean cased, gboolean word) {
  int n = 0;
  for (int p = 0; p <= para && p < t->n_paras && p < k->n_par; p++) {
    if (k->par[p] != k->par[para]) continue;
    char *s = sl_para_plain(&t->paras[p]);
    int a, b;
    for (int from = 0; next_match(s, needle, cased, word, from, &a, &b) && (p < para || a < start); from = b) n++;
    g_free(s);
  }
  return n;
}

static int smart_replace(SlPres *p, SlSlide *s, SlShape *sh, int node, int only, const char *needle, const char *with, gboolean cased, gboolean word) {
  SmModel *was = sl_smart_model(p, s, sh);
  if (!was) return 0;
  SmModel *m = sm_model_copy(was);
  GArray *l = sm_outline(m);
  int n = 0;
  for (guint i = 0; i < l->len; i++) {
    const SmLine *ln = &g_array_index(l, SmLine, i);
    if (node >= 0 && ln->node != node) continue;
    char *t = ln->text ? swapped(ln->text, needle, with, cased, word, only, &n) : NULL;
    if (t) sm_set_text(m, ln->node, t);
    g_free(t);
  }
  g_array_unref(l);
  if (n && !sl_smart_apply(p, s, sh, m, NULL)) n = 0;
  sm_model_unref(m);
  return n;
}

static gboolean text_replace(SlPres *p, const SlTextAt *a, int para, int start, int end, const char *with) {
  if (a->top->locked || a->owner->locked || a->owner->is_line || !sl_para_replace(&a->text->paras[para], start, end, with)) return FALSE;
  if (a->cell >= 0) {
    a->owner->table->cells[a->cell].dirty |= SL_DIRTY_TEXT;
    a->owner->dirty |= SL_DIRTY_TABLE;
  } else a->owner->dirty |= SL_DIRTY_TEXT;
  return TRUE;
}

static SlSlide *own(GPtrArray *all, int i) {
  SlSlide *s = sl_slide_copy(all->pdata[i]);
  s->dirty = TRUE;
  sl_slide_unref(all->pdata[i]);
  all->pdata[i] = s;
  return s;
}

static GPtrArray *slides_now(Sl *sl) {
  GPtrArray *a = g_ptr_array_new_with_free_func((GDestroyNotify)sl_slide_unref);
  for (guint i = 0; i < sl->pres->slides->len; i++) g_ptr_array_add(a, sl_slide_ref(sl->pres->slides->pdata[i]));
  return a;
}

static int slide_replace(Sl *sl, SlSlide *s, const char *with) {
  SlFind *f = find_of(sl);
  int n = 0;
  for (int i = 0; i < s->n_shapes; i++) if (s->shapes[i]->smart) n += smart_replace(sl->pres, s, s->shapes[i], -1, -1, f->text, with, f->cased, f->word);
  GArray *texts = sl_slide_texts(s);
  for (guint k = 0; k < texts->len; k++) {
    const SlTextAt *t = &g_array_index(texts, SlTextAt, k);
    if (t->top->smart) continue;
    int had = n;
    for (int p = 0; p < t->text->n_paras; p++) {
      int a, b, from = 0;
      char *str = sl_para_plain(&t->text->paras[p]);
      while (next_match(str, f->text, f->cased, f->word, from, &a, &b)) {
        if (!text_replace(sl->pres, t, p, a, b, with)) { from = b; continue; }
        n++;
        from = a + (int)strlen(with);
        g_free(str);
        str = sl_para_plain(&t->text->paras[p]);
      }
      g_free(str);
    }
    if (n > had) sl_shape_text_changed(sl->pres, t->owner);
  }
  g_array_unref(texts);
  int was = n;
  char *notes = s->notes ? swapped(s->notes, f->text, with, f->cased, f->word, -1, &n) : NULL;
  if (n > was) { g_free(s->notes); s->notes = g_steal_pointer(&notes); s->notes_dirty = TRUE; }
  g_free(notes);
  return n;
}

static gboolean replace_at(Sl *sl, const Match *m, const char *with, int rank) {
  SlFind *f = sl->find;
  GPtrArray *all = slides_now(sl);
  SlSlide *s = own(all, m->slide);
  gboolean ok = FALSE;
  if (m->shape < 0) {
    char *t = g_strdup_printf("%.*s%s%s", m->start, s->notes, with, s->notes + m->start + m->len);
    g_free(s->notes);
    s->notes = t;
    s->notes_dirty = ok = TRUE;
  } else {
    GArray *texts = sl_slide_texts(s);
    if (m->shape < (int)texts->len) {
      const SlTextAt *t = &g_array_index(texts, SlTextAt, m->shape);
      if (t->top->smart) {
        const SmKid *k = t->child >= 0 ? sl_smart_kid(sl->pres, s, t->top, t->child) : NULL;
        if (k && m->para < k->n_par) {
          char *str = sl_para_plain(&t->text->paras[m->para]), *word = g_strndup(str + m->start, m->len);
          gboolean typed = rank < 0;
          const char *needle = typed ? word : f->text;
          gboolean cased = typed || f->cased, whole = typed ? FALSE : f->word;
          int r = node_rank(t->text, k, m->para, m->start, needle, cased, whole);
          ok = smart_replace(sl->pres, s, t->top, k->par[m->para], r, needle, with, cased, whole) > 0;
          g_free(str);
          g_free(word);
        }
      } else if ((ok = text_replace(sl->pres, t, m->para, m->start, m->start + m->len, with))) sl_shape_text_changed(sl->pres, t->owner);
    }
    g_array_unref(texts);
  }
  if (ok) sl_editor_swap_slides(sl, all, m->slide);
  g_ptr_array_unref(all);
  return ok;
}

gboolean sl_replace_word(Sl *sl, int slide, int shape, int para, int start, int len, const char *with) {
  Match m = {slide, shape, para, start, len};
  return replace_at(sl, &m, with, -1);
}

int sl_replace(OdDoc *doc, const char *text, const char *with, gboolean all) {
  Sl *sl = sl_of(doc);
  if (!text || !*text || !doc->editing || !(doc->caps & OD_CAP_EDIT)) return 0;
  if (!with) with = "";
  sl_editor_commit_text(sl);
  SlFind *f = find_of(sl);
  if (!all) {
    scan(sl, text);
    if (f->at < 0 || g_array_index(f->matches, Match, f->at).slide != sl->cur) { sl_find(doc, text, FALSE); return 0; }
    Match m = g_array_index(f->matches, Match, f->at);
    gboolean ok = replace_at(sl, &m, with, 0);
    scan(sl, text);
    f->at = -1;
    m.start += ok ? (int)strlen(with) : m.len;
    for (guint i = 0; i < f->matches->len && f->at < 0; i++) if (order(&g_array_index(f->matches, Match, i), &m) >= 0) f->at = (int)i;
    if (f->at < 0 && f->matches->len) f->at = 0;
    f->has_last = FALSE;
    show_match(sl);
    return ok;
  }
  scan(sl, text);
  GPtrArray *slides = slides_now(sl);
  int n = 0, last = -1;
  for (guint i = 0; i < f->matches->len; i++) {
    int at = g_array_index(f->matches, Match, i).slide;
    if (at == last) continue;
    last = at;
    SlSlide *was = sl_slide_ref(slides->pdata[at]);
    int k = slide_replace(sl, own(slides, at), with);
    if (!k) { sl_slide_unref(slides->pdata[at]); slides->pdata[at] = sl_slide_ref(was); }
    sl_slide_unref(was);
    n += k;
  }
  if (n) sl_editor_swap_slides(sl, slides, sl->cur);
  g_ptr_array_unref(slides);
  scan(sl, text);
  f->at = -1;
  f->has_last = FALSE;
  show_match(sl);
  return n;
}

void sl_find_free(Sl *sl) {
  if (!sl->find) return;
  g_array_unref(sl->find->matches);
  g_free(sl->find->text);
  g_clear_pointer(&sl->find, g_free);
}
