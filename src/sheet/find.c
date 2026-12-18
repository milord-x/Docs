#include "find.h"
#include <string.h>

typedef struct { int sheet, r, c; } Hit;

struct ShFind {
  char *text;
  gboolean cas, word, editing;
  GArray *hits;
};

typedef struct { GString *s; GArray *from; } Fold;

static void fold(Fold *f, const char *t, gboolean cas) {
  g_string_truncate(f->s, 0);
  g_array_set_size(f->from, 0);
  for (const char *p = t; *p;) {
    const char *n = g_utf8_next_char(p);
    guint at = p - t;
    gunichar u = g_utf8_get_char(p);
    gsize was = f->s->len;
    if (u == 0xA0 || u == 0x202F || u == 0x2009 || u == '\n' || u == '\r') g_string_append_c(f->s, ' ');
    else if (cas) g_string_append_len(f->s, p, n - p);
    else if (u < 128) g_string_append_c(f->s, g_ascii_tolower(u));
    else {
      char *c = g_utf8_casefold(p, n - p);
      g_string_append(f->s, c);
      g_free(c);
    }
    for (gsize i = was; i < f->s->len; i++) g_array_append_val(f->from, at);
    p = n;
  }
  guint end = strlen(t);
  g_array_append_val(f->from, end);
}

typedef struct { Fold hay, needle; gboolean cas, word; const char *seen; gboolean seen_has; } Match;

static void match_init(Match *m, const char *text, gboolean cas, gboolean word) {
  m->cas = cas; m->word = word; m->seen = NULL;
  m->hay = (Fold){g_string_new(NULL), g_array_new(FALSE, FALSE, sizeof(guint))};
  m->needle = (Fold){g_string_new(NULL), g_array_new(FALSE, FALSE, sizeof(guint))};
  fold(&m->needle, text, cas);
}

static void match_clear(Match *m) {
  Fold *f[] = {&m->hay, &m->needle};
  for (int i = 0; i < 2; i++) { g_string_free(f[i]->s, TRUE); g_array_free(f[i]->from, TRUE); }
}

static gboolean wordy(gunichar u) { return u == '_' || g_unichar_isalnum(u) || g_unichar_ismark(u); }

static gboolean next(Match *m, const char *t, gsize *from, guint *a, guint *b) {
  const GString *h = m->hay.s, *n = m->needle.s;
  if (!n->len) return FALSE;
  while (*from + n->len <= h->len) {
    const char *p = strstr(h->str + *from, n->str);
    if (!p) return FALSE;
    gsize i = p - h->str, e = i + n->len;
    guint x = g_array_index(m->hay.from, guint, i), y = g_array_index(m->hay.from, guint, e);
    *from = i + 1;
    if ((i && g_array_index(m->hay.from, guint, i - 1) == x) || g_array_index(m->hay.from, guint, e - 1) == y) continue;
    if (m->word) {
      gunichar first = g_utf8_get_char(t + x), last = g_utf8_get_char(g_utf8_prev_char(t + y));
      if (x && wordy(first) && wordy(g_utf8_get_char(g_utf8_prev_char(t + x)))) continue;
      if (t[y] && wordy(last) && wordy(g_utf8_get_char(t + y))) continue;
    }
    *from = e;
    *a = x; *b = y;
    return TRUE;
  }
  return FALSE;
}

static gboolean has(Match *m, const char *t) {
  if (!t || !*t) return FALSE;
  fold(&m->hay, t, m->cas);
  gsize from = 0;
  guint a, b;
  return next(m, t, &from, &a, &b);
}

static gboolean cell_has(Match *m, ShBook *b, ShSheet *sh, int r, const ShCell *cell, gboolean editing) {
  if (editing && (cell->flags & SH_CELL_FORMULA)) {
    char *f = sh_cell_edit_text(b, sh, r, cell->col);
    gboolean ok = has(m, f);
    g_free(f);
    if (ok) return TRUE;
  }
  if (cell->type == SH_EMPTY) return FALSE;
  if (cell->type == SH_STR && !sh_book_get_style(b, cell->style)->numfmt) {
    if (cell->v.str != m->seen) { m->seen_has = has(m, cell->v.str); m->seen = cell->v.str; }
    return m->seen_has;
  }
  char *t = sh_cell_display(b, cell, NULL);
  gboolean ok = has(m, t);
  g_free(t);
  return ok;
}

void sh_find_stale(Sheet *s) { if (s->find && s->find->hits) { g_array_free(s->find->hits, TRUE); s->find->hits = NULL; } }

void sh_find_free(Sheet *s) {
  if (!s->find) return;
  sh_find_stale(s);
  g_free(s->find->text);
  g_clear_pointer(&s->find, g_free);
}

static void scan(Sheet *s, Match *m, int ix, GArray *hits) {
  ShSheet *sh = s->book->sheets->pdata[ix];
  if (sh->hidden || !sh_book_ensure_loaded(s->book, sh, NULL)) return;
  for (guint r = 0; r < sh->rows->len; r++) {
    const ShRow *row = &g_array_index(sh->rows, ShRow, r);
    if (row->hidden) continue;
    for (guint i = 0; i < row->n; i++) {
      const ShCell *cell = &row->cells[i];
      int c = cell->col;
      if ((cell->type == SH_EMPTY && !(cell->flags & SH_CELL_FORMULA)) || (c < (int)sh->cols->len && g_array_index(sh->cols, ShCol, c).hidden)) continue;
      if (!cell_has(m, s->book, sh, r, cell, s->doc->editing)) continue;
      const ShRange *g = sh->merges->len ? sh_merge_at(sh, r, c) : NULL;
      if (g && (g->r1 != (int)r || g->c1 != c)) continue;
      Hit h = {ix, r, c};
      g_array_append_val(hits, h);
    }
  }
}

static gboolean look(Sheet *s, const char *text) {
  OdDoc *d = s->doc;
  if (!s->find) s->find = g_new0(struct ShFind, 1);
  struct ShFind *f = s->find;
  gboolean fresh = g_strcmp0(f->text, text) || f->cas != d->find_case || f->word != d->find_word;
  if (!fresh && f->hits && f->editing == d->editing) return FALSE;
  sh_find_stale(s);
  g_free(f->text);
  f->text = g_strdup(text);
  f->cas = d->find_case; f->word = d->find_word; f->editing = d->editing;
  f->hits = g_array_new(FALSE, FALSE, sizeof(Hit));
  Match m;
  match_init(&m, text, f->cas, f->word);
  for (guint i = 0; i < s->book->sheets->len; i++) scan(s, &m, i, f->hits);
  match_clear(&m);
  return fresh;
}

static int order(const Hit *a, const Hit *b) { return a->sheet != b->sheet ? a->sheet - b->sheet : a->r != b->r ? a->r - b->r : a->c - b->c; }

static guint lower(const GArray *h, const Hit *p) {
  guint lo = 0, hi = h->len;
  while (lo < hi) { guint mid = (lo + hi) / 2; if (order(&g_array_index(h, Hit, mid), p) < 0) lo = mid + 1; else hi = mid; }
  return lo;
}

static Hit cursor(Sheet *s) {
  Hit h = {s->sheet_ix, 0, 0};
  sh_grid_get_cursor(sh_doc_grid(s), &h.r, &h.c);
  return h;
}

static int current(Sheet *s) {
  ShRange found;
  if (!sh_grid_get_found(sh_doc_grid(s), &found)) return -1;
  Hit h = cursor(s);
  if (found.r1 != h.r || found.c1 != h.c) return -1;
  guint i = lower(s->find->hits, &h);
  return i < s->find->hits->len && !order(&g_array_index(s->find->hits, Hit, i), &h) ? (int)i : -1;
}

static gboolean go(Sheet *s, int i) {
  if (i < 0) { sh_grid_set_found(sh_doc_grid(s), -1, -1); return FALSE; }
  Hit h = g_array_index(s->find->hits, Hit, i);
  if (h.sheet != s->sheet_ix) sh_doc_switch(s, h.sheet);
  sh_grid_select(sh_doc_grid(s), h.r, h.c, FALSE);
  sh_grid_set_found(sh_doc_grid(s), h.r, h.c);
  return TRUE;
}

static gboolean find_next(Sheet *s, gboolean backwards, gboolean here) {
  const GArray *h = s->find->hits;
  if (!h->len) return go(s, -1);
  Hit p = cursor(s);
  guint i = lower(h, &p);
  gboolean on = i < h->len && !order(&g_array_index(h, Hit, i), &p);
  if (backwards) i = (i + h->len - 1) % h->len;
  else if (on && !here) i++;
  return go(s, i % h->len);
}

gboolean sh_find(OdDoc *doc, const char *text, gboolean backwards) {
  Sheet *s = doc->priv;
  if (!text || !*text) { sh_grid_set_found(sh_doc_grid(s), -1, -1); return FALSE; }
  sh_doc_commit(s);
  gboolean fresh = look(s, text);
  return find_next(s, backwards, fresh && !backwards);
}

int sh_find_count(OdDoc *doc, const char *text, int *cur) {
  Sheet *s = doc->priv;
  if (cur) *cur = 0;
  if (!text || !*text) return 0;
  look(s, text);
  if (cur) *cur = current(s) + 1;
  return s->find->hits->len;
}

static char *swap_text(Match *m, const char *t, const char *with, GArray *runs) {
  fold(&m->hay, t, m->cas);
  GString *o = NULL;
  GArray *spans = runs ? g_array_new(FALSE, FALSE, sizeof(guint)) : NULL;
  gsize from = 0;
  guint a, b, done = 0;
  while (next(m, t, &from, &a, &b)) {
    if (!o) o = g_string_new(NULL);
    g_string_append_len(o, t + done, a - done);
    guint v[4] = {a, b, o->len, o->len + strlen(with)};
    g_string_append(o, with);
    if (spans) g_array_append_vals(spans, v, 4);
    done = b;
  }
  if (o) g_string_append(o, t + done);
  for (guint i = 0; o && runs && i < runs->len; i++) {
    ShRun *r = &g_array_index(runs, ShRun, i);
    guint e[2] = {r->start, r->start + r->len};
    for (int k = 0; k < 2; k++) {
      int shift = 0;
      for (guint q = 0; q < spans->len; q += 4) {
        const guint *v = &g_array_index(spans, guint, q);
        if (e[k] <= v[0]) break;
        if (e[k] < v[1]) { shift = (int)v[3] - (int)e[k]; break; }
        shift = (int)v[3] - (int)v[1];
      }
      e[k] += shift;
    }
    r->start = e[0]; r->len = e[1] > e[0] ? e[1] - e[0] : 0;
  }
  if (spans) g_array_free(spans, TRUE);
  return o ? g_string_free(o, FALSE) : NULL;
}

static gboolean formula_ok(Sheet *s, ShSheet *sh, int r, int c, const char *was, const char *now) {
  char *p[2];
  const char *in[2] = {was, now};
  for (int i = 0; i < 2; i++) {
    char *raw = in[i] ? sh_formula_from_input(in[i] + 1) : NULL, *f = raw ? sh_ext_spell(s->book, raw, FALSE) : NULL, *q = f ? sh_formula_qualify(sh, r, c, f) : NULL;
    p[i] = q ? sh_formula_problem(s->book, sh, r, c, q) : NULL;
    g_free(raw); g_free(f); g_free(q);
  }
  gboolean ok = !p[1] || !g_strcmp0(p[0], p[1]);
  g_free(p[0]); g_free(p[1]);
  return ok;
}

static gboolean replace_cell(Sheet *s, Match *m, const Hit *h, const char *with) {
  ShSheet *sh = s->book->sheets->pdata[h->sheet];
  const ShCell *cell = sh_cell(sh, h->r, h->c);
  if (!cell || (cell->flags & SH_CELL_SPILL) || ((cell->flags & SH_CELL_ARRAY) && !(cell->flags & SH_CELL_DYN))) return FALSE;
  if (cell->type != SH_EMPTY && sh_rich_value(s->book, cell->v.str) && (cell->type == SH_STR || cell->type == SH_ERR)) return FALSE;
  ShRange one = {h->r, h->c, h->r, h->c};
  if (!sh_edit_allowed(sh, one)) return FALSE;
  char *t = sh_cell_edit_text(s->book, sh, h->r, h->c), *n = NULL;
  gboolean done = FALSE;
  if (cell->flags & SH_CELL_FORMULA) {
    n = swap_text(m, t, with, NULL);
    if (n && strcmp(n, t) && (*n != '=' || (n[1] && formula_ok(s, sh, h->r, h->c, t, n)))) { sh_edit_input(s->hist, sh, h->r, h->c, n); done = TRUE; }
  } else if (cell->type == SH_STR) {
    const ShRich *rich = sh_rich(s->book, cell->v.str);
    GArray *runs = NULL;
    if (rich) { runs = g_array_new(FALSE, FALSE, sizeof(ShRun)); g_array_append_vals(runs, rich->runs, rich->n); }
    n = swap_text(m, t, with, runs);
    if (n && strcmp(n, t)) {
      double v;
      done = TRUE;
      if (runs && *n) {
        for (guint i = runs->len; i > 0; i--) if (!g_array_index(runs, ShRun, i - 1).len) g_array_remove_index(runs, i - 1);
        sh_edit_rich(s->hist, sh, h->r, h->c, n, (const ShRun *)(void *)runs->data, runs->len);
      } else if (*n && (sh_parse_input(t, s->book->date1904, &v) != SH_IN_TEXT || (*n == '=' && (*t == '=' || !n[1] || !formula_ok(s, sh, h->r, h->c, NULL, n))) || *n == '\'')) {
        char *q = g_strconcat("'", n, NULL);
        sh_edit_input(s->hist, sh, h->r, h->c, q);
        g_free(q);
      } else sh_edit_input(s->hist, sh, h->r, h->c, n);
    }
    if (runs) g_array_free(runs, TRUE);
  } else {
    n = swap_text(m, t, with, NULL);
    if (n && strcmp(n, t)) { sh_edit_input(s->hist, sh, h->r, h->c, n); done = TRUE; }
  }
  g_free(t); g_free(n);
  return done;
}

int sh_replace(OdDoc *doc, const char *text, const char *with, gboolean all) {
  Sheet *s = doc->priv;
  if (!doc->editing || !text || !*text) return 0;
  if (!with) with = "";
  sh_doc_commit(s);
  gboolean fresh = look(s, text);
  int at = current(s), n = 0;
  if (!all && at < 0) { find_next(s, FALSE, fresh); return 0; }
  Match m;
  match_init(&m, text, doc->find_case, doc->find_word);
  GArray *hits = g_array_copy(s->find->hits);
  ShRange sel = sh_grid_get_range(sh_doc_grid(s));
  sh_undo_begin(s->hist, s->sheet, sel);
  for (guint i = all ? 0 : at; i < (all ? hits->len : (guint)at + 1); i++) n += replace_cell(s, &m, &g_array_index(hits, Hit, i), with);
  if (sh_undo_end(s->hist)) {
    sh_recalc(s->book);
    sh_doc_changed(s);
  }
  g_array_free(hits, TRUE);
  match_clear(&m);
  look(s, text);
  if (all) sh_grid_set_found(sh_doc_grid(s), -1, -1);
  else find_next(s, FALSE, FALSE);
  return n;
}
