#include "words.h"
#include <gio/gio.h>
#include <string.h>

typedef struct { guint32 code; guint16 row[12]; } Glyph;

static const Glyph *glyph(gunichar c) {
  static const guint8 *d;
  static guint32 n;
  if (!d) {
    GBytes *b = g_resources_lookup_data("/docs/pixel.font", 0, NULL);
    if (!b) return NULL;
    d = g_bytes_get_data(b, NULL);
    memcpy(&n, d, 4);
    n = GUINT32_FROM_LE(n);
  }
  static Glyph g;
  guint32 lo = 0, hi = n;
  while (lo < hi) {
    guint32 m = (lo + hi) / 2;
    memcpy(&g, d + 4 + (gsize)m * sizeof g, sizeof g);
    guint32 code = GUINT32_FROM_LE(g.code);
    if ((code & 0xffffff) == c) { g.code = code; for (int i = 0; i < 12; i++) g.row[i] = GUINT16_FROM_LE(g.row[i]); return &g; }
    if ((code & 0xffffff) < c) lo = m + 1; else hi = m;
  }
  return NULL;
}

static const Glyph *letter(gunichar c) {
  const Glyph *g = glyph(c);
  if (g) return g;
  gunichar d[8];
  if (g_unichar_fully_decompose(c, FALSE, d, 8) > 1 && (g = glyph(d[0]))) return g;
  if (g_unichar_iszerowidth(c) || c < 32) return NULL;
  return glyph(0x25a1) ? glyph(0x25a1) : glyph('?');
}

int px_text_width(const char *s) {
  int w = 0;
  for (; *s; s = g_utf8_next_char(s)) { const Glyph *g = letter(g_utf8_get_char(s)); if (g) w += g->code >> 24; }
  return MAX(0, w - 1);
}

static int put(Px *p, int x, int y, gunichar c, guint32 color) {
  const Glyph *g = letter(c);
  if (!g) return 0;
  for (int j = 0; j < 12; j++) for (int i = 0; i < 16; i++) if (g->row[j] >> i & 1) px_set(p, x + i, y + j, color);
  return g->code >> 24;
}

void px_text(Px *p, int x, int y, const char *s, guint32 color, gboolean bright) {
  for (int k = 0; *s; s = g_utf8_next_char(s)) { gunichar c = g_utf8_get_char(s); x += put(p, x, y, c, bright ? px_brand[k & 3] : color); k += c > 32; }
}

char *px_text_fit(const char *s, int cells) {
  if (px_text_width(s) <= cells) return g_strdup(s);
  GString *o = g_string_new("");
  int w = px_text_width("…") + 1;
  for (; *s; s = g_utf8_next_char(s)) {
    const Glyph *g = letter(g_utf8_get_char(s));
    int more = g ? g->code >> 24 : 0;
    if (w + more > cells) break;
    w += more;
    g_string_append_unichar(o, g_utf8_get_char(s));
  }
  g_strchomp(o->str);
  o->len = strlen(o->str);
  g_string_append(o, "…");
  return g_string_free(o, FALSE);
}

static gboolean wide(gunichar c) { return g_unichar_iswide(c); }
static gboolean stops(gunichar c) { return c == 0x3002 || c == 0xff0c || c == 0xff01 || c == 0x3001 || c == 0xff1f || c == '!' || c == ',' || c == '.' || c == 0x2026; }

char **px_text_wrap(const char *s, int cells) {
  GPtrArray *a = g_ptr_array_new();
  const char *from = s, *last = NULL;
  int w = 0;
  for (const char *q = s; *q; q = g_utf8_next_char(q)) {
    gunichar c = g_utf8_get_char(q);
    const Glyph *g = letter(c);
    if (c == '\n') { g_ptr_array_add(a, g_strndup(from, q - from)); from = q + 1; last = NULL; w = 0; continue; }
    if (c == ' ') last = q;
    else if (wide(c) && q > from && !stops(c)) last = q;
    w += g ? g->code >> 24 : 0;
    if (w - 1 > cells && last && last > from) {
      g_ptr_array_add(a, g_strchomp(g_strndup(from, last - from)));
      from = *last == ' ' ? last + 1 : last;
      w = 0;
      for (const char *r = from; r <= q; r = g_utf8_next_char(r)) { g = letter(g_utf8_get_char(r)); w += g ? g->code >> 24 : 0; }
      last = NULL;
    }
  }
  if (*from || !a->len) g_ptr_array_add(a, g_strdup(from));
  g_ptr_array_add(a, NULL);
  return (char **)g_ptr_array_free(a, FALSE);
}

PxBubble *px_bubble_new(const char *text, int cells) {
  PxBubble *b = g_new0(PxBubble, 1);
  b->line = px_text_wrap(text, cells);
  for (; b->line[b->n]; b->n++) { b->w = MAX(b->w, px_text_width(b->line[b->n])); b->letters += g_utf8_strlen(b->line[b->n], -1); }
  b->w += 8;
  b->per = b->n;
  b->h = b->n * PX_LINE + 4;
  return b;
}

void px_bubble_room(PxBubble *b, int high) { b->per = CLAMP((high - 4) / PX_LINE, 1, MAX(1, b->n)); b->h = b->per * PX_LINE + 4; }
int px_bubble_letters(const PxBubble *b, int from) { int s = 0; for (int i = from; i < MIN(b->n, from + b->per); i++) s += g_utf8_strlen(b->line[i], -1); return s; }

void px_bubble_free(PxBubble *b) { if (!b) return; g_strfreev(b->line); g_free(b); }

void px_bubble(Px *p, const PxBubble *b, int x, int y, int shown, int left, int right) {
  guint32 paper = b->paper ? b->paper : HEX(0xffffff), ink = b->ink ? b->ink : HEX(0x15171c), edge = b->edge ? b->edge : HEX(0x15171c);
  int bx = CLAMP(x - b->w / 3, left, MAX(left, right - b->w)), by = y - 3 - b->h;
  for (int j = -1; j <= b->h; j++) for (int i = -1; i <= b->w; i++) {
    int cx = MIN(i, b->w - 1 - i), cy = MIN(j, b->h - 1 - j);
    if (cx + cy < 1) { if (cx + cy >= 0 && cx >= 0 && cy >= 0) px_set(p, bx + i, by + j, edge); continue; }
    px_set(p, bx + i, by + j, cx < 0 || cy < 0 ? edge : paper);
  }
  int tx = CLAMP(x, bx + 3, bx + b->w - 5);
  for (int j = 0; j < 3; j++) { for (int i = 0; i < 3 - j; i++) px_set(p, tx + i, by + b->h + j, paper); px_set(p, tx - 1, by + b->h + j, edge); px_set(p, tx + 3 - j, by + b->h + j, edge); }
  gboolean bright = FALSE;
  int k = 0;
  for (int n = 0; n < b->per && b->from + n < b->n; n++) {
    int at = bx + 4;
    for (const char *s = b->line[b->from + n]; *s; s = g_utf8_next_char(s)) {
      gunichar c = g_utf8_get_char(s);
      if (c == 2 || c == 3) { bright = c == 2; k = 0; continue; }
      if (shown-- <= 0) return;
      static const guint32 deep[4] = {HEX(0x1478e6), HEX(0x00a848), HEX(0xe08a00), HEX(0xff2d3f)};
      at += put(p, at, by + 2 + n * PX_LINE, c, bright && !b->paper ? deep[k++ & 3] : ink);
    }
  }
}
