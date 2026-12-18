#include "words.h"
#include <string.h>

static void word_clear(gpointer p) { g_free(((PWord *)p)->text); }

GArray *pwords_new(void) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(PWord));
  g_array_set_clear_func(a, word_clear);
  return a;
}

void pwords_add(GArray *words, PRect r, const char *text, int line) {
  PWord w = {r, g_strdup(text), line};
  g_array_append_val(words, w);
}

static gboolean letter_at(const char *start, const char *p, gboolean before) {
  if (before) {
    if (p <= start) return FALSE;
    p = g_utf8_find_prev_char(start, p);
  }
  gunichar c = p ? g_utf8_get_char_validated(p, -1) : 0;
  return c && c < 0x110000 && (g_unichar_isalnum(c) || c == '_');
}

int pwords_find(GArray *words, const char *needle, int flags, PRect *hits, int *marks, int max) {
  char *fold = flags & PFIND_CASE ? g_strdup(needle) : g_utf8_casefold(needle, -1);
  GString *all = g_string_new(NULL);
  GArray *starts = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint i = 0; i < words->len; i++) {
    int pos = all->len;
    g_array_append_val(starts, pos);
    const char *t = g_array_index(words, PWord, i).text;
    char *w = flags & PFIND_CASE ? g_strdup(t) : g_utf8_casefold(t, -1);
    g_string_append(all, w);
    g_string_append_c(all, ' ');
    g_free(w);
  }
  int n = 0, found = 0;
  size_t nl = strlen(fold);
  for (char *p = nl ? strstr(all->str, fold) : NULL; p && n < max; p = strstr(p + nl, fold)) {
    if ((flags & PFIND_WORD) && (letter_at(all->str, p, TRUE) || letter_at(all->str, p + nl, FALSE))) continue;
    int a = p - all->str, b = a + nl, first = n;
    for (guint i = 0; i < words->len && n < max; i++) {
      int ws = g_array_index(starts, int, i);
      int we = i + 1 < starts->len ? g_array_index(starts, int, i + 1) : (int)all->len;
      if (ws >= b) break;
      if (we - 1 <= a) continue;
      PWord *w = &g_array_index(words, PWord, i);
      if (n > first && w->line == g_array_index(words, PWord, i - 1).line) {
        PRect *h = &hits[n - 1];
        h->x0 = MIN(h->x0, w->r.x0); h->y0 = MIN(h->y0, w->r.y0); h->x1 = MAX(h->x1, w->r.x1); h->y1 = MAX(h->y1, w->r.y1);
        continue;
      }
      if (marks) marks[n] = found;
      hits[n++] = w->r;
    }
    if (n > first) found++;
  }
  g_array_free(starts, TRUE);
  g_string_free(all, TRUE);
  g_free(fold);
  return n;
}

static int nearest(GArray *words, double x, double y) {
  int best = -1;
  double bd = 1e18;
  for (guint i = 0; i < words->len; i++) {
    PRect r = g_array_index(words, PWord, i).r;
    double dx = x < r.x0 ? r.x0 - x : x > r.x1 ? x - r.x1 : 0;
    double dy = y < r.y0 ? r.y0 - y : y > r.y1 ? y - r.y1 : 0;
    double d = dx * dx + dy * dy * 4;
    if (d < bd) { bd = d; best = i; }
  }
  return best;
}

static void range(GArray *words, double ax, double ay, double bx, double by, int *i0, int *i1) {
  int a = nearest(words, ax, ay), b = nearest(words, bx, by);
  *i0 = MIN(a, b);
  *i1 = MAX(a, b);
}

int pwords_select(GArray *words, double ax, double ay, double bx, double by, PRect *rects, int max) {
  int n = 0, i0, i1;
  if (!words->len) return 0;
  range(words, ax, ay, bx, by, &i0, &i1);
  for (int i = i0; i <= i1 && i >= 0 && n < max; i++) rects[n++] = g_array_index(words, PWord, i).r;
  return n;
}

static char *join(GArray *words, int i0, int i1) {
  GString *out = g_string_new(NULL);
  for (int i = i0; i <= i1; i++) {
    PWord *w = &g_array_index(words, PWord, i);
    if (i > i0) g_string_append_c(out, w->line != g_array_index(words, PWord, i - 1).line ? '\n' : ' ');
    g_string_append(out, w->text);
  }
  return g_string_free(out, FALSE);
}

char *pwords_copy(GArray *words, double ax, double ay, double bx, double by) {
  int i0, i1;
  if (!words->len) return g_strdup("");
  range(words, ax, ay, bx, by, &i0, &i1);
  return join(words, i0, i1);
}

char *pwords_text(GArray *words) { return join(words, 0, (int)words->len - 1); }
