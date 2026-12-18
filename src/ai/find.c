#include "ai/find.h"
#include <string.h>

typedef struct { GString *s; GArray *pos; } Fold;

struct OdFind { char *phrase; char **stems; int n; };

static void fold(const char *t, Fold *f) {
  f->s = g_string_new(NULL);
  f->pos = f->pos ? f->pos : NULL;
  gboolean space = TRUE;
  for (const char *p = t; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p), d[G_UNICHAR_MAX_DECOMPOSITION_LENGTH];
    int at = p - t;
    if (c == 0xAD) continue;
    if (g_unichar_isspace(c)) {
      if (space) continue;
      space = TRUE;
      g_string_append_c(f->s, ' ');
      if (f->pos) g_array_append_val(f->pos, at);
      continue;
    }
    space = FALSE;
    if (c >= 0x80) { gsize n = g_unichar_fully_decompose(c, FALSE, d, G_N_ELEMENTS(d)); if (n && c != 0x419 && c != 0x439) c = d[0]; }
    gsize before = f->s->len;
    g_string_append_unichar(f->s, g_unichar_tolower(c));
    if (f->pos) for (gsize i = before; i < f->s->len; i++) g_array_append_val(f->pos, at);
  }
}

static char *folded(const char *t) { Fold f = {0}; fold(t, &f); return g_string_free(f.s, FALSE); }

static char *stem(const char *w) {
  int n = g_utf8_strlen(w, -1), keep = n >= 8 ? n - 3 : n >= 6 ? n - 2 : n >= 5 ? n - 1 : n;
  return g_utf8_substring(w, 0, keep);
}

OdFind *od_find_new(const char *q) {
  OdFind *f = g_new0(OdFind, 1);
  f->phrase = g_strstrip(folded(q));
  char **w = g_strsplit_set(f->phrase, " .,;:!?\"'()«»", -1);
  GPtrArray *a = g_ptr_array_new();
  for (char **i = w; *i; i++) if (g_utf8_strlen(*i, -1) > 2 || (g_ascii_isdigit(**i))) g_ptr_array_add(a, stem(*i));
  f->n = a->len;
  g_ptr_array_add(a, NULL);
  f->stems = (char **)g_ptr_array_free(a, FALSE);
  g_strfreev(w);
  return f;
}

void od_find_free(OdFind *f) { if (!f) return; g_free(f->phrase); g_strfreev(f->stems); g_free(f); }

static gboolean word_start(const char *s, const char *p) { return p == s || !g_unichar_isalnum(g_utf8_get_char(g_utf8_prev_char(p))); }

int od_find_in(OdFind *f, const char *text, int from, int level) {
  if (!*f->phrase || from > (int)strlen(text)) return -1;
  Fold t = {.pos = g_array_new(FALSE, FALSE, sizeof(int))};
  fold(text + from, &t);
  int r = -1;
  if (!level) {
    char *p = strstr(t.s->str, f->phrase);
    if (p) r = g_array_index(t.pos, int, p - t.s->str);
  } else if (f->n) {
    for (int i = 0; i < f->n; i++) {
      char *p = t.s->str;
      while ((p = strstr(p, f->stems[i])) && !word_start(t.s->str, p)) p++;
      if (!p) { r = -1; break; }
      int at = g_array_index(t.pos, int, p - t.s->str);
      if (!i || at < r) r = at;
    }
  }
  g_string_free(t.s, TRUE);
  g_array_free(t.pos, TRUE);
  return r < 0 ? -1 : r + from;
}

char *od_find_context(const char *t, int at, int around) {
  const char *a = t + at, *b = t + at;
  for (int i = 0; i < around && a > t; i++) a = g_utf8_prev_char(a);
  for (int i = 0; i < around * 2 && *b; i++) b = g_utf8_next_char(b);
  GString *s = g_string_new(a > t ? "…" : NULL);
  gboolean sp = TRUE;
  for (const char *p = a; p < b; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (g_unichar_isspace(c)) { if (!sp) g_string_append_c(s, ' '); sp = TRUE; }
    else { g_string_append_unichar(s, c); sp = FALSE; }
  }
  if (*b) g_string_append(s, "…");
  return g_string_free(s, FALSE);
}
