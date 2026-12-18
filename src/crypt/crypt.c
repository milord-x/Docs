#include "crypt.h"
#include "i18n.h"
#include "util.h"
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>
#include <gsf/gsf.h>
#include <string.h>
#include <stdio.h>

static const EVP_MD *md(CrHash h) {
  switch (h) {
  case CR_MD5: return EVP_md5();
  case CR_SHA1: return EVP_sha1();
  case CR_SHA256: return EVP_sha256();
  case CR_SHA384: return EVP_sha384();
  default: return EVP_sha512();
  }
}

int cr_hash_size(CrHash h) { return EVP_MD_get_size(md(h)); }

static void ctx_free(gpointer p) { EVP_MD_CTX_free(p); }
static GPrivate md_ctx = G_PRIVATE_INIT(ctx_free);

gboolean cr_hash(CrHash h, guint8 *out, const void *a, gsize an, const void *b, gsize bn) {
  EVP_MD_CTX *c = g_private_get(&md_ctx);
  if (!c) g_private_set(&md_ctx, c = EVP_MD_CTX_new());
  return EVP_DigestInit_ex2(c, EVP_MD_CTX_get0_md(c) && EVP_MD_get_type(EVP_MD_CTX_get0_md(c)) == EVP_MD_get_type(md(h)) ? NULL : md(h), NULL) &&
         EVP_DigestUpdate(c, a, an) && (!bn || EVP_DigestUpdate(c, b, bn)) && EVP_DigestFinal_ex(c, out, NULL);
}

gboolean cr_hmac(CrHash h, const guint8 *key, gsize kn, const void *d, gsize n, guint8 *out) {
  return HMAC(md(h), key, kn, d, n, out, NULL) != NULL;
}

gboolean cr_cipher(const char *name, gboolean encrypt, const guint8 *key, const guint8 *iv, const guint8 *in, gsize n, guint8 *out) {
  EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
  const EVP_CIPHER *k = EVP_get_cipherbyname(name);
  gboolean ok = c && k && EVP_CipherInit_ex(c, k, NULL, key, iv, encrypt) && EVP_CIPHER_CTX_set_padding(c, 0);
  while (ok && n) {
    int part = MIN(n, (gsize)1 << 30), w = 0;
    ok = EVP_CipherUpdate(c, out, &w, in, part) && w == part;
    in += part; out += part; n -= part;
  }
  EVP_CIPHER_CTX_free(c);
  return ok;
}

void cr_rc4_init(CrRc4 *r, const guint8 *key, gsize n) {
  for (int i = 0; i < 256; i++) r->s[i] = i;
  r->i = r->j = 0;
  guint8 j = 0;
  for (int i = 0; i < 256 && n; i++) {
    guint8 t = r->s[i];
    j += t + key[i % n];
    r->s[i] = r->s[j];
    r->s[j] = t;
  }
}

void cr_rc4(CrRc4 *r, const guint8 *in, guint8 *out, gsize n) {
  for (gsize k = 0; k < n; k++) {
    guint8 a = r->s[++r->i];
    r->j += a;
    guint8 b = r->s[r->i] = r->s[r->j];
    r->s[r->j] = a;
    if (in) out[k] = in[k] ^ r->s[(guint8)(a + b)];
  }
}

void cr_random(void *out, gsize n) { if (RAND_bytes(out, n) != 1) g_error("no random numbers"); }
void cr_wipe(void *p, gsize n) { if (p) OPENSSL_cleanse(p, n); }
gboolean cr_same(const void *a, const void *b, gsize n) { return CRYPTO_memcmp(a, b, n) == 0; }
gboolean cr_stopped(const int *stop) { return stop && g_atomic_int_get(stop); }

guint8 *cr_utf16(const char *utf8, gsize *n) {
  glong items = 0;
  gunichar2 *w = g_utf8_to_utf16(utf8, -1, NULL, &items, NULL);
  *n = w ? items * 2 : 0;
  for (glong i = 0; w && i < items; i++) w[i] = GUINT16_TO_LE(w[i]);
  return w ? (guint8 *)w : g_malloc0(2);
}

void cr_wrong(GError **error) { g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, _("Пароль не подходит")); }
void cr_damaged(GError **error) { g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Защищённый файл повреждён")); }
void cr_unsupported(GError **error, const char *what) {
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Такая защита не поддерживается: %s"), what);
}

GByteArray *cr_stream(GsfInfile *ole, const char *name) {
  GsfInput *in = gsf_infile_child_by_name(ole, name);
  if (!in) return NULL;
  gsf_off_t n = gsf_input_size(in);
  GByteArray *b = NULL;
  if (n >= 0 && n < G_MAXINT32 && (!GSF_IS_INFILE(in) || gsf_infile_num_children(GSF_INFILE(in)) < 0)) {
    b = g_byte_array_sized_new(MAX(n, 1));
    g_byte_array_set_size(b, n);
    if (n && !gsf_input_read(in, n, b->data)) g_clear_pointer(&b, g_byte_array_unref);
  }
  g_object_unref(in);
  return b;
}

static GsfInfile *ole_open(const char *path, GError **error) {
  GsfInput *in = gsf_input_stdio_new(path, error);
  GsfInfile *ole = in ? gsf_infile_msole_new(in, NULL) : NULL;
  if (in) g_object_unref(in);
  if (in && !ole) cr_damaged(error);
  return ole;
}

static gboolean has(GsfInfile *ole, const char *name) {
  GsfInput *in = gsf_infile_child_by_name(ole, name);
  if (in) g_object_unref(in);
  return in != NULL;
}

static gboolean head(GsfInfile *ole, const char *name, guint8 *buf, gsize want) {
  GsfInput *in = gsf_infile_child_by_name(ole, name);
  gboolean ok = in && gsf_input_size(in) >= (gsf_off_t)want && gsf_input_read(in, want, buf);
  if (in) g_object_unref(in);
  return ok;
}

static gboolean xls_locked(GsfInfile *ole) {
  static const char *const names[] = {"Workbook", "Book", "WORKBOOK"};
  GsfInput *in = NULL;
  for (int i = 0; i < 3 && !in; i++) in = gsf_infile_child_by_name(ole, names[i]);
  gboolean yes = FALSE;
  guint8 h[4];
  for (int i = 0; in && i < 64 && gsf_input_remaining(in) >= 4 && gsf_input_read(in, 4, h); i++) {
    int type = cr_u16(h), n = cr_u16(h + 2);
    if (type == 0x2F) { yes = TRUE; break; }
    if (type == 0x0A || type == 0x31 || type == 0x85 || gsf_input_seek(in, n, G_SEEK_CUR)) break;
  }
  if (in) g_object_unref(in);
  return yes;
}

OdLock od_lock_kind(const char *path) {
  guint8 h[512] = {0};
  FILE *f = fopen(path, "rb");
  gsize n = f ? fread(h, 1, sizeof h, f) : 0;
  if (f) fclose(f);
  if (n > 4 && !memcmp(h, "PK\3\4", 4)) {
    char *ext = od_ext(path);
    static const char *const odf[] = {"odt", "ott", "ods", "ots", "odp", "otp", NULL};
    gboolean maybe = g_strv_contains(odf, ext) || g_strstr_len((char *)h, n, "opendocument") != NULL;
    g_free(ext);
    return maybe && cr_odf_locked(path) ? OD_LOCK_ODF : OD_LOCK_NONE;
  }
  if (n < 512 || memcmp(h, "\xD0\xCF\x11\xE0\xA1\xB1\x1A\xE1", 8)) return OD_LOCK_NONE;
  GsfInfile *ole = ole_open(path, NULL);
  if (!ole) return OD_LOCK_NONE;
  OdLock r = OD_LOCK_NONE;
  guint8 b[20];
  if (has(ole, "EncryptedPackage")) r = OD_LOCK_OOXML;
  else if (head(ole, "WordDocument", b, 12)) { if (cr_u16(b) == 0xA5EC && (b[11] & 1)) r = OD_LOCK_DOC; }
  else if (head(ole, "Current User", b, 16)) { if (cr_u16(b + 2) == 0x0FF6 && cr_u32(b + 12) == 0xF3D1C4DF) r = OD_LOCK_PPT; }
  else if (xls_locked(ole)) r = OD_LOCK_XLS;
  g_object_unref(ole);
  return r;
}

GBytes *od_lock_open(const char *path, OdLock kind, const char *password, const int *stop, GError **error) {
  if (kind == OD_LOCK_ODF) return cr_odf_open(path, password, stop, error);
  GsfInfile *ole = ole_open(path, error);
  if (!ole) return NULL;
  GBytes *r = kind == OD_LOCK_OOXML ? cr_ooxml_open(ole, password, stop, error) : cr_legacy_open(ole, kind, password, stop, error);
  g_object_unref(ole);
  return r;
}

static OdLock write_kind(const char *ext) {
  static const char *const ooxml[] = {"docx", "docm", "dotx", "dotm", "xlsx", "xlsm", "xltx", "xltm", "pptx", "pptm", "ppsx", "ppsm", "potx", "potm", NULL};
  static const char *const odf[] = {"ods", "odt", "odp", "ots", "ott", "otp", NULL};
  return !ext ? OD_LOCK_NONE : g_strv_contains(ooxml, ext) ? OD_LOCK_OOXML : g_strv_contains(odf, ext) ? OD_LOCK_ODF : !strcmp(ext, "xls") ? OD_LOCK_XLS : OD_LOCK_NONE;
}

gboolean od_lock_can_write(const char *ext) { return write_kind(ext) != OD_LOCK_NONE; }

GBytes *od_lock_make(GBytes *plain, const char *ext, const char *password, GError **error) {
  switch (write_kind(ext)) {
  case OD_LOCK_OOXML: return cr_ooxml_make(plain, password, error);
  case OD_LOCK_ODF: return cr_odf_make(plain, password, error);
  case OD_LOCK_XLS: return cr_xls_make(plain, password, error);
  default: cr_unsupported(error, ext); return NULL;
  }
}
