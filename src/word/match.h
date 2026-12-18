#pragma once
#include <glib.h>

typedef struct {
  gunichar *q;
  int n;
  gboolean cs, word;
  gboolean loose;
} WMatcher;

static inline gunichar wm_fold(const WMatcher *m, gunichar c) {
  if (m->loose) switch (c) {
    case 0xA0: case 0x202F: case 0x2009: return ' ';
    case 0x2018: case 0x2019: return '\'';
    case 0x201C: case 0x201D: case 0x201E: return '"';
    case 0x2011: return '-';
    }
  return m->cs || c < 'A' ? c : g_unichar_tolower(c);
}

static inline void wm_init(WMatcher *m, const char *text, gboolean cs, gboolean word, gboolean loose) {
  *m = (WMatcher){NULL, 0, cs, word, loose};
  glong n = 0;
  m->q = g_utf8_to_ucs4_fast(text, -1, &n);
  m->n = n;
  for (int i = 0; i < m->n; i++) m->q[i] = wm_fold(m, m->q[i]);
}

static inline void wm_clear(WMatcher *m) { g_clear_pointer(&m->q, g_free); m->n = 0; }
static inline gboolean wm_letter(gunichar c) { return c == '_' || g_unichar_isalnum(c) || g_unichar_ismark(c); }

static inline gboolean wm_at(const WMatcher *m, const gunichar *t, int len, int i) {
  if (!m->n || i + m->n > len || t[i] != m->q[0]) return FALSE;
  for (int k = 1; k < m->n; k++) if (t[i + k] != m->q[k]) return FALSE;
  if (m->word && i > 0 && wm_letter(m->q[0]) && wm_letter(t[i - 1])) return FALSE;
  if (m->word && i + m->n < len && wm_letter(m->q[m->n - 1]) && wm_letter(t[i + m->n])) return FALSE;
  return TRUE;
}
