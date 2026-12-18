#pragma once
#include <gtk/gtk.h>

typedef enum {
  OD_LOCK_NONE,
  OD_LOCK_OOXML,
  OD_LOCK_ODF,
  OD_LOCK_XLS, OD_LOCK_DOC, OD_LOCK_PPT,
  OD_LOCK_PDF,
} OdLock;

OdLock  od_lock_kind(const char *path);
GBytes *od_lock_open(const char *path, OdLock kind, const char *password, const int *stop, GError **error);
gboolean od_lock_can_write(const char *ext);
GBytes *od_lock_make(GBytes *plain, const char *ext, const char *password, GError **error);

gboolean    od_safe_put(const char *path, const char *password, GBytes *plain, GError **error);
void        od_safe_drop(const char *path);
void        od_safe_set_password(const char *path, const char *password);
const char *od_safe_password(const char *path);
gboolean    od_safe_secret(const char *path);
const char *od_plain_path(const char *path);
gboolean    od_safe_refuse(const char *path, GError **error);
char       *od_safe_tmp(const char *path);
gboolean    od_safe_commit(const char *tmp, const char *path, gboolean ok, GError **error);
gboolean    od_safe_write(const char *path, const void *data, gsize len, GError **error);
void        od_safe_written(const char *path);
void        od_safe_opening(gboolean secret);
char       *od_safe_font(const void *data, gsize len);
char       *od_safe_convert(const char *path, const char *format);

GHashTable *od_keys_new(void);
void        od_keys_set(GHashTable *keys, const char *path, const char *password);
char       *od_secret_dup(const char *s);
void        od_secret_free(char *s);

gboolean    od_unlock(GtkWidget *window, const char *path, GHashTable *keys, gboolean *held, GError **error);
char       *od_ask_password(GtkWidget *window, const char *path, gboolean (*try)(const char *password, gpointer data), gpointer data);
int         od_password_dialog(GtkWidget *window, const char *name, gboolean has, char **out);

#define CR_MAX_SPIN 10000000u
typedef enum { CR_MD5, CR_SHA1, CR_SHA256, CR_SHA384, CR_SHA512 } CrHash;
int      cr_hash_size(CrHash h);
gboolean cr_hash(CrHash h, guint8 *out, const void *a, gsize an, const void *b, gsize bn);
gboolean cr_hmac(CrHash h, const guint8 *key, gsize kn, const void *d, gsize n, guint8 *out);
gboolean cr_cipher(const char *name, gboolean encrypt, const guint8 *key, const guint8 *iv, const guint8 *in, gsize n, guint8 *out);
typedef struct { guint8 s[256], i, j; } CrRc4;
void     cr_rc4_init(CrRc4 *r, const guint8 *key, gsize n);
void     cr_rc4(CrRc4 *r, const guint8 *in, guint8 *out, gsize n);
void     cr_random(void *out, gsize n);
void     cr_wipe(void *p, gsize n);
gboolean cr_same(const void *a, const void *b, gsize n);
guint8  *cr_utf16(const char *utf8, gsize *n);
gboolean cr_stopped(const int *stop);
void     cr_wrong(GError **error);
void     cr_damaged(GError **error);
void     cr_unsupported(GError **error, const char *what);
static inline guint32 cr_u32(const guint8 *d) { return d[0] | d[1] << 8 | d[2] << 16 | (guint32)d[3] << 24; }
static inline guint16 cr_u16(const guint8 *d) { return d[0] | d[1] << 8; }
static inline void cr_w32(guint8 *d, guint32 v) { for (int i = 0; i < 4; i++) d[i] = v >> (8 * i); }

typedef struct _GsfInfile GsfInfile;
GByteArray *cr_stream(GsfInfile *ole, const char *name);

GBytes  *cr_ooxml_open(GsfInfile *ole, const char *password, const int *stop, GError **error);
GBytes  *cr_ooxml_make(GBytes *plain, const char *password, GError **error);
GBytes  *cr_legacy_open(GsfInfile *ole, OdLock kind, const char *password, const int *stop, GError **error);
GBytes  *cr_xls_make(GBytes *plain, const char *password, GError **error);
gboolean cr_odf_locked(const char *path);
GBytes  *cr_odf_open(const char *path, const char *password, const int *stop, GError **error);
GBytes  *cr_odf_make(GBytes *plain, const char *password, GError **error);
