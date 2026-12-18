#include <glib.h>
#include <cairo.h>

gpointer g_memdup2(gconstpointer p, gsize n) { void *q = malloc(n ? n : 1); if (p && n) memcpy(q, p, n); return q; }
gchar *g_strdup(const gchar *s) { return s ? g_memdup2(s, strlen(s) + 1) : NULL; }
gchar *g_strndup(const gchar *s, gsize n) { if (!s) return NULL; gsize k = strnlen(s, n); gchar *q = malloc(k + 1); memcpy(q, s, k); q[k] = 0; return q; }
void g_strfreev(gchar **v) { if (!v) return; for (gchar **p = v; *p; p++) free(*p); free(v); }
gchar *g_strchomp(gchar *s) { size_t n = strlen(s); while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0; return s; }

static guint32 seed = 0x9e3779b9u;
__attribute__((export_name("px_seed"))) void px_seed(guint32 s) { seed = s ? s : 1; }
guint32 g_random_int(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
gboolean g_random_boolean(void) { return g_random_int() >> 31; }
gint g_random_int_range(gint a, gint b) { return b > a ? a + (gint)(g_random_int() % (guint32)(b - a)) : a; }
double g_random_double(void) { return g_random_int() / 4294967296.0; }

int g_utf8_skip(unsigned char c) { return c < 0xc0 ? 1 : c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4; }
gunichar g_utf8_get_char(const gchar *p) {
  const unsigned char *s = (const unsigned char *)p;
  if (s[0] < 0x80) return s[0];
  if (s[0] < 0xe0) return (s[0] & 0x1f) << 6 | (s[1] & 0x3f);
  if (s[0] < 0xf0) return (s[0] & 0x0f) << 12 | (s[1] & 0x3f) << 6 | (s[2] & 0x3f);
  return (s[0] & 0x07) << 18 | (s[1] & 0x3f) << 12 | (s[2] & 0x3f) << 6 | (s[3] & 0x3f);
}
long g_utf8_strlen(const gchar *p, long max) {
  long n = 0; const gchar *e = max < 0 ? NULL : p + max;
  for (; *p && (!e || p < e); p = g_utf8_next_char(p)) n++;
  return n;
}
gboolean g_unichar_iswide(gunichar c) {
  return (c >= 0x1100 && c <= 0x115f) || (c >= 0x2e80 && c <= 0xa4cf) || (c >= 0xac00 && c <= 0xd7a3) || (c >= 0xf900 && c <= 0xfaff) ||
         (c >= 0xfe30 && c <= 0xfe4f) || (c >= 0xff00 && c <= 0xff60) || (c >= 0xffe0 && c <= 0xffe6) || (c >= 0x20000 && c <= 0x3fffd);
}
gboolean g_unichar_iszerowidth(gunichar c) { return (c >= 0x300 && c <= 0x36f) || c == 0x200b || c == 0x200d || c == 0xfeff; }
gsize g_unichar_fully_decompose(gunichar c, gboolean compat, gunichar *out, gsize len) { (void)compat; if (len) out[0] = c; return 1; }

GPtrArray *g_ptr_array_new(void) { return calloc(1, sizeof(GPtrArray)); }
void g_ptr_array_add(GPtrArray *a, gpointer p) {
  if (a->len + 1 >= a->cap) { a->cap = a->cap ? a->cap * 2 : 8; a->pdata = realloc(a->pdata, a->cap * sizeof(gpointer)); }
  a->pdata[a->len++] = p;
}
gpointer *g_ptr_array_free(GPtrArray *a, gboolean free_segment) {
  gpointer *d = a->pdata;
  free(a);
  if (free_segment) { free(d); return NULL; }
  return d;
}
GString *g_string_new(const gchar *init) { GString *s = calloc(1, sizeof(GString)); s->cap = 32; s->str = calloc(1, s->cap); if (init) g_string_append(s, init); return s; }
static void grow(GString *s, gsize more) { if (s->len + more + 1 > s->cap) { while (s->len + more + 1 > s->cap) s->cap *= 2; s->str = realloc(s->str, s->cap); } }
GString *g_string_append(GString *s, const gchar *t) { gsize n = strlen(t); grow(s, n); memcpy(s->str + s->len, t, n + 1); s->len += n; return s; }
GString *g_string_append_unichar(GString *s, gunichar c) {
  char b[5] = {0};
  if (c < 0x80) b[0] = c;
  else if (c < 0x800) { b[0] = 0xc0 | c >> 6; b[1] = 0x80 | (c & 0x3f); }
  else if (c < 0x10000) { b[0] = 0xe0 | c >> 12; b[1] = 0x80 | (c >> 6 & 0x3f); b[2] = 0x80 | (c & 0x3f); }
  else { b[0] = 0xf0 | c >> 18; b[1] = 0x80 | (c >> 12 & 0x3f); b[2] = 0x80 | (c >> 6 & 0x3f); b[3] = 0x80 | (c & 0x3f); }
  return g_string_append(s, b);
}
gchar *g_string_free(GString *s, gboolean free_segment) { gchar *r = s->str; free(s); if (free_segment) { free(r); return NULL; } return r; }

extern const unsigned char docs_font[];
extern const unsigned int docs_font_len;
struct GBytes { const void *d; gsize n; };
GBytes *g_resources_lookup_data(const char *path, int flags, void *error) { (void)path; (void)flags; (void)error; static GBytes b; b.d = docs_font; b.n = docs_font_len; return &b; }
gconstpointer g_bytes_get_data(GBytes *b, gsize *size) { if (size) *size = b->n; return b->d; }

cairo_surface_t *cairo_image_surface_create(cairo_format_t f, int w, int h) { (void)f; cairo_surface_t *s = malloc(sizeof *s); s->data = calloc((size_t)w * h, 4); return s; }
unsigned char *cairo_image_surface_get_data(cairo_surface_t *s) { return s->data; }
void cairo_surface_destroy(cairo_surface_t *s) { if (s) { free(s->data); free(s); } }
gint64 g_get_monotonic_time(void) { return 0; }
