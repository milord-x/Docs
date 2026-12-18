#include "crypt.h"
#include "i18n.h"
#include "util.h"
#include <archive.h>
#include <archive_entry.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/provider.h>
#include <openssl/core_names.h>
#include <string.h>

#define MANIFEST "META-INF/manifest.xml"
#define NS_M "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0"
#define WRITE_ITER 100000
#define MAX_ALL_ITER 100000000ull
#define MAX_PLAIN ((gsize)1 << 31)

gboolean cr_odf_locked(const char *path) {
  struct archive *a = archive_read_new();
  struct archive_entry *e;
  archive_read_support_format_zip(a);
  gboolean yes = FALSE;
  if (archive_read_open_filename(a, path, 1 << 16) == ARCHIVE_OK)
    for (int i = 0; i < 100000 && !yes && archive_read_next_header(a, &e) == ARCHIVE_OK; i++) {
      const char *name = archive_entry_pathname(e);
      if (g_strcmp0(name, "encrypted-package") == 0) yes = TRUE;
      if (g_strcmp0(name, MANIFEST)) continue;
      GString *t = g_string_new(NULL);
      char buf[8192];
      la_ssize_t n;
      while ((n = archive_read_data(a, buf, sizeof buf)) > 0 && t->len < (64u << 20)) g_string_append_len(t, buf, n);
      yes = strstr(t->str, "encryption-data") != NULL;
      g_string_free(t, TRUE);
      break;
    }
  archive_read_free(a);
  return yes;
}

typedef enum { C_BLOWFISH, C_AES, C_GCM } Cipher;
typedef struct {
  Cipher cipher;
  int key;
  guint8 *iv, *salt, *check;
  gsize iv_n, salt_n, check_n;
  gboolean argon, start256, check256;
  guint32 iter, mem, lanes;
} Enc;

static void enc_clear(Enc *e) { g_free(e->iv); g_free(e->salt); g_free(e->check); }

static gint64 num(xmlNodePtr n, const char *name, gint64 def) {
  char *t = od_xml_attr(n, name);
  gint64 v = t ? g_ascii_strtoll(t, NULL, 10) : def;
  g_free(t);
  return v;
}

static guint8 *b64(xmlNodePtr n, const char *name, gsize *len) {
  char *t = od_xml_attr(n, name);
  guint8 *r = t ? g_base64_decode(t, len) : NULL;
  if (!t) *len = 0;
  g_free(t);
  return r;
}

static gboolean says(xmlNodePtr n, const char *name, const char *what) {
  char *t = od_xml_attr(n, name), *l = t ? g_ascii_strdown(t, -1) : NULL;
  gboolean r = l && strstr(l, what);
  g_free(t); g_free(l);
  return r;
}

static gboolean enc_read(Enc *e, xmlNodePtr d, GError **error) {
  xmlNodePtr a = od_xml_child(d, "algorithm"), k = od_xml_child(d, "key-derivation"), s = od_xml_child(d, "start-key-generation");
  memset(e, 0, sizeof *e);
  if (!a || !k) { cr_damaged(error); return FALSE; }
  e->check = b64(d, "checksum", &e->check_n);
  e->check256 = says(d, "checksum-type", "sha256");
  e->iv = b64(a, "initialisation-vector", &e->iv_n);
  e->salt = b64(k, "salt", &e->salt_n);
  e->start256 = says(s, "start-key-generation-name", "sha256");
  e->key = num(k, "key-size", 16);
  if (says(a, "algorithm-name", "blowfish")) e->cipher = C_BLOWFISH;
  else if (says(a, "algorithm-name", "aes") && says(a, "algorithm-name", "gcm")) e->cipher = C_GCM;
  else if (says(a, "algorithm-name", "aes")) e->cipher = C_AES;
  else { cr_unsupported(error, "PGP"); return FALSE; }
  e->argon = says(k, "key-derivation-name", "argon2id");
  if (!e->argon && !says(k, "key-derivation-name", "pbkdf2")) { cr_unsupported(error, "PGP"); return FALSE; }
  gint64 it = num(k, e->argon ? "argon2-iterations" : "iteration-count", 0), mem = num(k, "argon2-memory", 0), lanes = num(k, "argon2-lanes", 1);
  gboolean ok = e->iv && e->salt && e->salt_n && e->salt_n <= 1024 && e->iv_n <= 64 && it > 0 && it <= CR_MAX_SPIN && e->key >= 5 && e->key <= 56 &&
                (e->cipher == C_BLOWFISH ? e->iv_n == 8 : e->iv_n == (e->cipher == C_GCM ? 12 : 16) && (e->key == 16 || e->key == 24 || e->key == 32));
  if (e->argon) ok = ok && it <= 64 && mem >= 8 && mem <= (1 << 20) && lanes >= 1 && lanes <= 64 && it * mem <= (8 << 20) && e->salt_n >= 8;
  if (!ok) { cr_damaged(error); return FALSE; }
  e->iter = it; e->mem = mem; e->lanes = lanes;
  return TRUE;
}

static gboolean argon2(const guint8 *pw, gsize pn, const Enc *e, guint8 *key) {
  EVP_KDF *kdf = EVP_KDF_fetch(NULL, "ARGON2ID", NULL);
  EVP_KDF_CTX *c = kdf ? EVP_KDF_CTX_new(kdf) : NULL;
  guint32 one = 1, iter = e->iter, mem = e->mem, lanes = e->lanes;
  OSSL_PARAM p[] = {
    OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_PASSWORD, (void *)pw, pn), OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_SALT, e->salt, e->salt_n),
    OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ITER, &iter), OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_THREADS, &one),
    OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_LANES, &lanes), OSSL_PARAM_construct_uint32(OSSL_KDF_PARAM_ARGON2_MEMCOST, &mem), OSSL_PARAM_construct_end()};
  gboolean ok = c && EVP_KDF_derive(c, key, e->key, p) > 0;
  EVP_KDF_CTX_free(c);
  EVP_KDF_free(kdf);
  return ok;
}

typedef struct { GHashTable *keys; const char *password; guint64 iter; } Keys;

static const guint8 *get_key(Keys *ks, const Enc *e) {
  GString *id = g_string_new(NULL);
  g_string_append_len(id, (char *)e->salt, e->salt_n);
  g_string_append_printf(id, "|%u|%u|%u|%d%d%d", e->iter, e->mem, e->lanes, e->argon, e->start256, e->key);
  GBytes *b = g_string_free_to_bytes(id);
  guint8 *key = g_hash_table_lookup(ks->keys, b);
  if (key || (ks->iter += e->iter) > MAX_ALL_ITER) { g_bytes_unref(b); return key; }
  key = g_malloc0(64);
  guint8 start[64];
  int sn = e->start256 ? 32 : 20;
  cr_hash(e->start256 ? CR_SHA256 : CR_SHA1, start, ks->password, strlen(ks->password), NULL, 0);
  gboolean ok = e->argon ? argon2(start, sn, e, key) : PKCS5_PBKDF2_HMAC((char *)start, sn, e->salt, e->salt_n, e->iter, EVP_sha1(), e->key, key) == 1;
  cr_wipe(start, sizeof start);
  if (!ok) { g_free(key); g_bytes_unref(b); return NULL; }
  g_hash_table_insert(ks->keys, b, key);
  return key;
}

static void key_free(gpointer k) { cr_wipe(k, 64); g_free(k); }

static gboolean blowfish(const guint8 *key, int kn, const guint8 *iv, const guint8 *in, gsize n, guint8 *out) {
  OSSL_LIB_CTX *lib = OSSL_LIB_CTX_new();
  OSSL_PROVIDER *p = OSSL_PROVIDER_load(lib, "legacy");
  EVP_CIPHER *bf = p ? EVP_CIPHER_fetch(lib, "BF-CFB", NULL) : NULL;
  EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
  int w = 0;
  gboolean ok = bf && n < G_MAXINT32 && EVP_EncryptInit_ex2(c, bf, NULL, NULL, NULL) && EVP_CIPHER_CTX_set_key_length(c, kn) &&
                EVP_DecryptInit_ex2(c, NULL, key, iv, NULL) && EVP_DecryptUpdate(c, out, &w, in, n);
  EVP_CIPHER_CTX_free(c);
  EVP_CIPHER_free(bf);
  if (p) OSSL_PROVIDER_unload(p);
  OSSL_LIB_CTX_free(lib);
  return ok;
}

static gboolean gcm(gboolean enc, const guint8 *key, int kn, const guint8 *iv, const guint8 *in, gsize n, guint8 *out, guint8 tag[16]) {
  EVP_CIPHER_CTX *c = EVP_CIPHER_CTX_new();
  int w = 0;
  gboolean ok = n < G_MAXINT32 && EVP_CipherInit_ex(c, kn == 16 ? EVP_aes_128_gcm() : kn == 24 ? EVP_aes_192_gcm() : EVP_aes_256_gcm(), NULL, key, iv, enc) &&
                (enc || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_SET_TAG, 16, tag)) && EVP_CipherUpdate(c, out, &w, in, n);
  guint8 rest[16];
  ok = ok && EVP_CipherFinal_ex(c, rest, &w) && (!enc || EVP_CIPHER_CTX_ctrl(c, EVP_CTRL_GCM_GET_TAG, 16, tag));
  EVP_CIPHER_CTX_free(c);
  return ok;
}

static GByteArray *pump(GConverter *z, const guint8 *d, gsize n, gsize limit) {
  GByteArray *o = g_byte_array_new();
  guint8 *buf = g_malloc(1 << 16);
  gsize pos = 0;
  GConverterResult r = G_CONVERTER_CONVERTED;
  while (r != G_CONVERTER_FINISHED) {
    gsize rd = 0, wr = 0;
    r = g_converter_convert(z, d + pos, n - pos, buf, 1 << 16, G_CONVERTER_INPUT_AT_END, &rd, &wr, NULL);
    if (r == G_CONVERTER_ERROR || o->len + wr > limit) { g_byte_array_unref(o); o = NULL; break; }
    g_byte_array_append(o, buf, wr);
    pos += rd;
  }
  g_free(buf);
  g_object_unref(z);
  return o;
}
static GByteArray *inflate_(const guint8 *d, gsize n, gsize limit) { return pump(G_CONVERTER(g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW)), d, n, limit); }
static GByteArray *deflate_(const guint8 *d, gsize n) { return pump(G_CONVERTER(g_zlib_compressor_new(G_ZLIB_COMPRESSOR_FORMAT_RAW, 6)), d, n, G_MAXUINT32 / 2); }

static gboolean sum_fits(const Enc *e, const guint8 *d, gsize n) {
  guint8 h[64];
  if (!e->check_n) return TRUE;
  if (e->check_n != (e->check256 ? 32u : 20u)) return FALSE;
  cr_hash(e->check256 ? CR_SHA256 : CR_SHA1, h, d, MIN(n, 1024), NULL, 0);
  return cr_same(h, e->check, e->check_n);
}

static GByteArray *entry_open(const Enc *e, Keys *ks, GBytes *in, gsize limit, gboolean proved, GError **error) {
  gsize n;
  const guint8 *d = g_bytes_get_data(in, &n), *key = get_key(ks, e);
  if (!key) { cr_damaged(error); return NULL; }
  guint8 *out = g_malloc(MAX(n, 1));
  gsize on = n;
  gboolean ok = FALSE, sure = FALSE;
  if (e->cipher == C_GCM) {
    if (n > 28 && !memcmp(d, e->iv, 12)) {
      on = n - 28;
      ok = gcm(FALSE, key, e->key, e->iv, d + 12, on, out, (guint8 *)d + n - 16);
      sure = !ok;
    }
  } else if (e->cipher == C_AES) {
    char name[16];
    g_snprintf(name, sizeof name, "aes-%d-cbc", e->key * 8);
    if (n && n % 16 == 0 && cr_cipher(name, FALSE, key, e->iv, d, n, out)) {
      int pad = out[n - 1];
      on = pad >= 1 && pad <= 16 ? n - pad : n;
      ok = sum_fits(e, out, on) || (on != n && sum_fits(e, out, on = n));
      sure = !ok;
    }
  } else if (blowfish(key, e->key, e->iv, d, n, out)) { ok = sum_fits(e, out, n); sure = !ok; }
  GByteArray *r = ok ? inflate_(out, on, limit) : NULL;
  if (!r) { if (!proved && (sure || !e->check_n)) cr_wrong(error); else cr_damaged(error); }
  cr_wipe(out, n);
  g_free(out);
  return r;
}

static guint32 crc32_of(const guint8 *d, gsize n) {
  static guint32 t[256];
  static gsize once;
  if (g_once_init_enter(&once)) {
    for (guint32 i = 0; i < 256; i++) { guint32 c = i; for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1; t[i] = c; }
    g_once_init_leave(&once, 1);
  }
  guint32 c = ~0u;
  for (gsize i = 0; i < n; i++) c = t[(c ^ d[i]) & 0xFF] ^ (c >> 8);
  return ~c;
}

typedef struct { GByteArray *o, *dir; guint count; gboolean big; } Zip;
static void p16(GByteArray *b, guint v) { guint8 x[2] = {v, v >> 8}; g_byte_array_append(b, x, 2); }
static void p32(GByteArray *b, guint32 v) { guint8 x[4]; cr_w32(x, v); g_byte_array_append(b, x, 4); }

static void zip_add(Zip *z, const char *name, const guint8 *d, gsize n, gboolean pack) {
  GByteArray *c = pack && n ? deflate_(d, n) : NULL;
  if (c && c->len >= n) g_clear_pointer(&c, g_byte_array_unref);
  gsize cn = c ? c->len : n, nl = strlen(name);
  if ((guint64)z->o->len + cn + nl + 64 > MAX_PLAIN - 1 || z->count >= 65000) z->big = TRUE;
  else {
    guint32 crc = crc32_of(d, n), off = z->o->len;
    for (int k = 0; k < 2; k++) {
      GByteArray *t = k ? z->dir : z->o;
      p32(t, k ? 0x02014B50 : 0x04034B50);
      if (k) p16(t, 20);
      p16(t, 20); p16(t, 0x0800); p16(t, c ? 8 : 0); p16(t, 0); p16(t, 0x21);
      p32(t, crc); p32(t, cn); p32(t, n); p16(t, nl); p16(t, 0);
      if (k) { p16(t, 0); p16(t, 0); p16(t, 0); p32(t, 0); p32(t, off); }
      g_byte_array_append(t, (const guint8 *)name, nl);
    }
    if (cn) g_byte_array_append(z->o, c ? c->data : d, cn);
    z->count++;
  }
  if (c) g_byte_array_unref(c);
}

static GBytes *zip_end(Zip *z, GError **error) {
  guint32 off = z->o->len, dn = z->dir->len;
  if (z->big || (guint64)off + dn > MAX_PLAIN) {
    g_byte_array_unref(z->o); g_byte_array_unref(z->dir);
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Файл слишком большой, чтобы защитить его паролем"));
    return NULL;
  }
  g_byte_array_append(z->o, z->dir->data, dn);
  p32(z->o, 0x06054B50); p16(z->o, 0); p16(z->o, 0); p16(z->o, z->count); p16(z->o, z->count); p32(z->o, dn); p32(z->o, off); p16(z->o, 0);
  g_byte_array_unref(z->dir);
  return g_byte_array_free_to_bytes(z->o);
}

GBytes *cr_odf_open(const char *path, const char *password, const int *stop, GError **error) {
  GMappedFile *map = g_mapped_file_new(path, FALSE, error);
  if (!map) return NULL;
  GBytes *file = g_mapped_file_get_bytes(map), *res = NULL;
  g_mapped_file_unref(map);
  OdZip *z = od_zip_open_bytes(file, error);
  g_bytes_unref(file);
  if (!z) return NULL;
  GBytes *mb = od_zip_get(z, MANIFEST);
  xmlDocPtr doc = od_xml_parse(mb);
  if (mb) g_bytes_unref(mb);
  Keys ks = {g_hash_table_new_full(g_bytes_hash, g_bytes_equal, (GDestroyNotify)g_bytes_unref, key_free), password, 0};
  GHashTable *open = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_byte_array_unref);
  GError *e = NULL;
  gsize total = 0;
  OD_XML_FOREACH(n, doc ? xmlDocGetRootElement(doc) : NULL) {
    xmlNodePtr d = od_xml_is(n, "file-entry") ? od_xml_child(n, "encryption-data") : NULL;
    char *name = d ? od_xml_attr(n, "full-path") : NULL;
    GBytes *b = name ? od_zip_get(z, name) : NULL;
    Enc enc = {0};
    if (b && !cr_stopped(stop) && enc_read(&enc, d, &e)) {
      GByteArray *o = entry_open(&enc, &ks, b, MAX_PLAIN - total, g_hash_table_size(open) > 0, &e);
      if (o) { total += o->len; g_hash_table_replace(open, g_strdup(name), o); }
    }
    enc_clear(&enc);
    if (b) g_bytes_unref(b);
    if (d) { xmlUnlinkNode(d); xmlFreeNode(d); }
    g_free(name);
    if (e || cr_stopped(stop)) break;
  }
  GByteArray *whole = g_hash_table_lookup(open, "encrypted-package");
  if (!e && !g_hash_table_size(open)) cr_damaged(&e);
  if (!e && whole) res = g_bytes_new(whole->data, whole->len);
  else if (!e) {
    Zip out = {g_byte_array_new(), g_byte_array_new(), 0, FALSE};
    GPtrArray *names = od_zip_names(z);
    for (int first = 1; first >= 0; first--)
      for (guint i = 0; i < names->len; i++) {
        const char *name = names->pdata[i];
        GByteArray *o = g_hash_table_lookup(open, name);
        if ((strcmp(name, "mimetype") == 0) != first) continue;
        GBytes *b = !strcmp(name, MANIFEST) ? od_xml_dump(doc) : o ? NULL : od_zip_get(z, name);
        zip_add(&out, name, b ? g_bytes_get_data(b, NULL) : o->data, b ? g_bytes_get_size(b) : o->len, FALSE);
        if (b) g_bytes_unref(b);
      }
    res = zip_end(&out, &e);
  }
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, open);
  while (g_hash_table_iter_next(&it, NULL, &v)) cr_wipe(((GByteArray *)v)->data, ((GByteArray *)v)->len);
  g_hash_table_unref(open);
  g_hash_table_unref(ks.keys);
  if (doc) xmlFreeDoc(doc);
  od_zip_free(z);
  if (e) g_propagate_error(error, e);
  return res;
}

GBytes *cr_odf_make(GBytes *plain, const char *password, GError **error) {
  OdZip *z = od_zip_open_bytes(plain, error);
  if (!z) return NULL;
  guint8 salt[16], start[64], key[32];
  cr_random(salt, 16);
  cr_hash(CR_SHA256, start, password, strlen(password), NULL, 0);
  PKCS5_PBKDF2_HMAC((char *)start, 32, salt, 16, WRITE_ITER, EVP_sha1(), 32, key);
  cr_wipe(start, sizeof start);
  char *salt64 = g_base64_encode(salt, 16), *mime = od_zip_get_text(z, "mimetype");
  GBytes *mb = od_zip_get(z, MANIFEST);
  xmlDocPtr doc = od_xml_parse(mb);
  if (mb) g_bytes_unref(mb);
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;
  if (!root) {
    if (doc) xmlFreeDoc(doc);
    doc = xmlNewDoc((const xmlChar *)"1.0");
    root = xmlNewNode(NULL, (const xmlChar *)"manifest");
    xmlDocSetRootElement(doc, root);
    xmlSetNs(root, xmlNewNs(root, (const xmlChar *)NS_M, (const xmlChar *)"manifest"));
    xmlNodePtr r = xmlNewChild(root, root->ns, (const xmlChar *)"file-entry", NULL);
    xmlSetNsProp(r, root->ns, (const xmlChar *)"full-path", (const xmlChar *)"/");
    xmlSetNsProp(r, root->ns, (const xmlChar *)"media-type", (const xmlChar *)(mime ? mime : ""));
  }
  xmlNsPtr ns = root->ns;
#define PROP(node, name, val) xmlSetNsProp(node, ns, (const xmlChar *)(name), (const xmlChar *)(val))
  PROP(root, "version", "1.2");
  GHashTable *entries = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  OD_XML_FOREACH(n, root) { char *p = od_xml_attr(n, "full-path"); if (p) g_hash_table_replace(entries, p, n); }
  Zip out = {g_byte_array_new(), g_byte_array_new(), 0, FALSE};
  if (mime) zip_add(&out, "mimetype", (guint8 *)mime, strlen(mime), FALSE);
  GPtrArray *names = od_zip_names(z);
  gboolean ok = TRUE;
  for (guint i = 0; ok && i < names->len; i++) {
    const char *name = names->pdata[i];
    gsize n;
    if (!strcmp(name, "mimetype") || !strcmp(name, MANIFEST)) continue;
    GBytes *b = od_zip_get(z, name);
    const guint8 *d = g_bytes_get_data(b, &n);
    if (g_str_has_prefix(name, "META-INF/")) { if (!strstr(name, "signatures")) zip_add(&out, name, d, n, TRUE); g_bytes_unref(b); continue; }
    GByteArray *c = n ? deflate_(d, n) : g_byte_array_append(g_byte_array_new(), (const guint8 *)"\3\0", 2);
    guint8 sum[64], iv[16], pad[16];
    cr_hash(CR_SHA256, sum, c->data, MIN(c->len, 1024), NULL, 0);
    int p = 16 - c->len % 16;
    cr_random(pad, 16);
    pad[p - 1] = p;
    g_byte_array_append(c, pad, p);
    cr_random(iv, 16);
    guint8 *enc = g_malloc(c->len);
    ok = cr_cipher("aes-256-cbc", TRUE, key, iv, c->data, c->len, enc);
    zip_add(&out, name, enc, c->len, FALSE);
    g_free(enc);
    g_byte_array_unref(c);
    g_bytes_unref(b);

    xmlNodePtr fe = g_hash_table_lookup(entries, name), x;
    if (!fe) {
      fe = xmlNewChild(root, ns, (const xmlChar *)"file-entry", NULL);
      PROP(fe, "full-path", name);
      PROP(fe, "media-type", g_str_has_suffix(name, ".xml") ? "text/xml" : "");
    }
    char size[32], *s64 = g_base64_encode(sum, 32), *iv64 = g_base64_encode(iv, 16);
    g_snprintf(size, sizeof size, "%" G_GSIZE_FORMAT, n);
    PROP(fe, "size", size);
    xmlNodePtr ed = xmlNewChild(fe, ns, (const xmlChar *)"encryption-data", NULL);
    PROP(ed, "checksum-type", NS_M "#sha256-1k");
    PROP(ed, "checksum", s64);
    x = xmlNewChild(ed, ns, (const xmlChar *)"algorithm", NULL);
    PROP(x, "algorithm-name", "http://www.w3.org/2001/04/xmlenc#aes256-cbc");
    PROP(x, "initialisation-vector", iv64);
    x = xmlNewChild(ed, ns, (const xmlChar *)"key-derivation", NULL);
    PROP(x, "key-derivation-name", "PBKDF2");
    PROP(x, "key-size", "32");
    PROP(x, "iteration-count", G_STRINGIFY(WRITE_ITER));
    PROP(x, "salt", salt64);
    x = xmlNewChild(ed, ns, (const xmlChar *)"start-key-generation", NULL);
    PROP(x, "start-key-generation-name", "http://www.w3.org/2000/09/xmldsig#sha256");
    PROP(x, "key-size", "32");
    g_free(s64); g_free(iv64);
  }
#undef PROP
  GBytes *nm = od_xml_dump(doc);
  zip_add(&out, MANIFEST, g_bytes_get_data(nm, NULL), g_bytes_get_size(nm), TRUE);
  g_bytes_unref(nm);
  GBytes *r = zip_end(&out, error);
  cr_wipe(key, sizeof key);
  g_hash_table_unref(entries);
  xmlFreeDoc(doc);
  g_free(salt64); g_free(mime);
  od_zip_free(z);
  return r;
}
