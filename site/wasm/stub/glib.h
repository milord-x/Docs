#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
typedef int gboolean;
typedef int32_t gint32; typedef uint32_t guint32; typedef int64_t gint64; typedef uint64_t guint64;
typedef uint16_t guint16; typedef int16_t gint16; typedef uint8_t guint8; typedef int8_t gint8; typedef int gint; typedef unsigned guint; typedef char gchar;
typedef void *gpointer; typedef const void *gconstpointer; typedef size_t gsize; typedef double gdouble; typedef float gfloat;
typedef uint32_t gunichar;
#define TRUE 1
#define FALSE 0
#ifndef MIN
#define MIN(a, b) (((a) < (b)) ? (a) : (b))
#define MAX(a, b) (((a) > (b)) ? (a) : (b))
#endif
#define ABS(a) (((a) < 0) ? -(a) : (a))
#define CLAMP(x, lo, hi) (((x) > (hi)) ? (hi) : (((x) < (lo)) ? (lo) : (x)))
#define G_PI 3.1415926535897932384626433832795028841971693993751
#define G_PI_2 1.57079632679489661923
#define G_N_ELEMENTS(a) (sizeof(a) / sizeof((a)[0]))
#define G_GNUC_UNUSED __attribute__((unused))
#define G_MAXUINT32 0xffffffffu
#define GUINT32_FROM_LE(v) (v)
#define GUINT16_FROM_LE(v) (v)
#define g_new0(T, n) ((T *)calloc((n), sizeof(T)))
#define g_new(T, n) ((T *)malloc((n) * sizeof(T)))
#define g_free free
#define g_snprintf snprintf
#define g_error(...) abort()
#define g_clear_pointer(pp, fn) do { if (*(pp)) { fn(*(pp)); *(pp) = NULL; } } while (0)
gpointer g_memdup2(gconstpointer p, gsize n);
gchar *g_strdup(const gchar *s);
gchar *g_strndup(const gchar *s, gsize n);
void g_strfreev(gchar **v);
gchar *g_strchomp(gchar *s);
guint32 g_random_int(void);
gboolean g_random_boolean(void);
gint g_random_int_range(gint a, gint b);
double g_random_double(void);
#define g_utf8_next_char(p) ((p) + g_utf8_skip(*(const unsigned char *)(p)))
int g_utf8_skip(unsigned char c);
gunichar g_utf8_get_char(const gchar *p);
long g_utf8_strlen(const gchar *p, long max);
gboolean g_unichar_iswide(gunichar c);
gboolean g_unichar_iszerowidth(gunichar c);
gsize g_unichar_fully_decompose(gunichar c, gboolean compat, gunichar *out, gsize len);
typedef struct { gpointer *pdata; guint len, cap; } GPtrArray;
GPtrArray *g_ptr_array_new(void);
void g_ptr_array_add(GPtrArray *a, gpointer p);
gpointer *g_ptr_array_free(GPtrArray *a, gboolean free_segment);
typedef struct { gchar *str; gsize len, cap; } GString;
GString *g_string_new(const gchar *init);
GString *g_string_append(GString *s, const gchar *t);
GString *g_string_append_unichar(GString *s, gunichar c);
gchar *g_string_free(GString *s, gboolean free_segment);
typedef struct GBytes GBytes;
GBytes *g_resources_lookup_data(const char *path, int flags, void *error);
gconstpointer g_bytes_get_data(GBytes *b, gsize *size);
gint64 g_get_monotonic_time(void);
