#include "crypt.h"
#include "i18n.h"
#include "util.h"
#include <gsf/gsf.h>
#include <string.h>

#define SEG 4096
#define WRITE_SPIN 100000

static const guint8 B_INPUT[8] = {0xFE, 0xA7, 0xD2, 0x76, 0x3B, 0x4B, 0x9E, 0x79}, B_VALUE[8] = {0xD7, 0xAA, 0x0F, 0x6D, 0x30, 0x61, 0x34, 0x4E},
                    B_KEY[8] = {0x14, 0x6E, 0x0B, 0xE7, 0xAB, 0xAC, 0xD0, 0xD6}, B_MACKEY[8] = {0x5F, 0xB2, 0xAD, 0x01, 0x0C, 0xB9, 0xE1, 0xF6},
                    B_MAC[8] = {0xA0, 0x67, 0x7F, 0x02, 0xB2, 0x2C, 0x84, 0x33};

typedef struct { CrHash hash; char cipher[24]; int block, key; guint8 *salt; gsize salt_n; } Params;

static void params_clear(Params *p) { g_free(p->salt); }

static guint8 *b64(xmlNodePtr n, const char *name, gsize *len) {
  char *t = od_xml_attr(n, name);
  guint8 *r = t ? g_base64_decode(t, len) : NULL;
  if (!t) *len = 0;
  g_free(t);
  return r;
}

static gint64 num(xmlNodePtr n, const char *name) {
  char *t = od_xml_attr(n, name);
  gint64 v = t ? g_ascii_strtoll(t, NULL, 10) : -1;
  g_free(t);
  return v;
}

static gboolean params_read(Params *p, xmlNodePtr n, GError **error) {
  static const struct { const char *name; CrHash h; } hashes[] = {{"SHA1", CR_SHA1}, {"SHA-1", CR_SHA1}, {"SHA256", CR_SHA256}, {"SHA-256", CR_SHA256},
    {"SHA384", CR_SHA384}, {"SHA-384", CR_SHA384}, {"SHA512", CR_SHA512}, {"SHA-512", CR_SHA512}, {"MD5", CR_MD5}};
  char *h = od_xml_attr(n, "hashAlgorithm"), *c = od_xml_attr(n, "cipherAlgorithm"), *m = od_xml_attr(n, "cipherChaining");
  gint64 bits = num(n, "keyBits"), block = num(n, "blockSize"), salt = num(n, "saltSize");
  int k = -1;
  for (guint i = 0; i < G_N_ELEMENTS(hashes); i++) if (!g_strcmp0(h, hashes[i].name)) k = hashes[i].h;
  gboolean cfb = !g_strcmp0(m, "ChainingModeCFB"), cbc = !g_strcmp0(m, "ChainingModeCBC"), ok = TRUE;
  p->salt = b64(n, "saltValue", &p->salt_n);
  if (k < 0) { cr_unsupported(error, h ? h : "?"); ok = FALSE; }
  else if (!g_strcmp0(c, "AES") && (bits == 128 || bits == 192 || bits == 256) && block == 16 && (cbc || cfb))
    g_snprintf(p->cipher, sizeof p->cipher, "aes-%d-%s", (int)bits, cbc ? "cbc" : "cfb8");
  else if (!g_strcmp0(c, "3DES") && (bits == 168 || bits == 192) && block == 8 && cbc) { strcpy(p->cipher, "des-ede3-cbc"); bits = 192; }
  else { cr_unsupported(error, c ? c : "?"); ok = FALSE; }
  if (ok && (!p->salt || p->salt_n < 1 || p->salt_n > 1024 || (gint64)p->salt_n != salt)) { cr_damaged(error); ok = FALSE; }
  p->hash = MAX(k, 0);
  p->block = block;
  p->key = bits / 8;
  g_free(h); g_free(c); g_free(m);
  return ok;
}

static void fit(guint8 *d, int have, int want) { if (want > have) memset(d + have, 0x36, want - have); }

static gboolean stretch(CrHash h, const guint8 *salt, gsize sn, const char *password, guint32 spin, const int *stop, guint8 out[64]) {
  gsize n;
  guint8 *w = cr_utf16(password, &n), in[4 + 64];
  int hs = cr_hash_size(h);
  gboolean ok = cr_hash(h, in + 4, salt, sn, w, n);
  for (guint32 i = 0; ok && i < spin; i++) {
    cr_w32(in, i);
    ok = cr_hash(h, in + 4, in, 4 + hs, NULL, 0);
    if (!(i & 0x3FFF) && cr_stopped(stop)) ok = FALSE;
  }
  memcpy(out, in + 4, hs);
  cr_wipe(in, sizeof in);
  cr_wipe(w, n);
  g_free(w);
  return ok;
}

static gboolean derived(const Params *p, const guint8 *h, const guint8 block[8], gboolean encrypt, const guint8 *in, gsize n, guint8 *out) {
  guint8 key[64 + 16], iv[16];
  int hs = cr_hash_size(p->hash);
  gboolean ok = n % p->block == 0 && cr_hash(p->hash, key, h, hs, block, 8);
  fit(key, hs, p->key);
  memcpy(iv, p->salt, MIN(p->salt_n, 16));
  fit(iv, MIN(p->salt_n, 16), 16);
  ok = ok && cr_cipher(p->cipher, encrypt, key, iv, in, n, out);
  cr_wipe(key, sizeof key);
  return ok;
}

static void segment_iv(const Params *p, const void *tag, gsize n, guint8 iv[64]) {
  cr_hash(p->hash, iv, p->salt, p->salt_n, tag, n);
  fit(iv, cr_hash_size(p->hash), p->block);
}

static gboolean segments(const Params *p, const guint8 *key, gboolean encrypt, const guint8 *in, gsize n, guint8 *out, const int *stop) {
  for (gsize at = 0, i = 0; at < n; at += SEG, i++) {
    guint8 iv[64], ix[4];
    cr_w32(ix, i);
    segment_iv(p, ix, 4, iv);
    if (!cr_cipher(p->cipher, encrypt, key, iv, in + at, MIN(n - at, SEG), out + at) || (!(i & 0xFF) && cr_stopped(stop))) return FALSE;
  }
  return TRUE;
}

static GBytes *agile_open(const guint8 *xml, gsize xml_n, GByteArray *pkg, const char *password, const int *stop, GError **error) {
  GBytes *xb = g_bytes_new_static(xml, xml_n), *res = NULL;
  xmlDocPtr doc = xml_n < (1 << 20) ? od_xml_parse(xb) : NULL;
  g_bytes_unref(xb);
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL, kd = od_xml_child(root, "keyData"), di = od_xml_child(root, "dataIntegrity"), ek = NULL;
  OD_XML_FOREACH(e, od_xml_child(root, "keyEncryptors")) if (!ek) ek = od_xml_child(e, "encryptedKey");
  Params data = {0}, pw = {0};
  guint8 *vi = NULL, *vh = NULL, *kv = NULL, *mk = NULL, *mv = NULL, *out = NULL;
  gsize vi_n, vh_n, kv_n, mk_n = 0, mv_n = 0;
  guint8 h[64], key[64], a[128], b[128], c[64];
  if (!kd || !ek) { cr_damaged(error); goto out; }
  if (!params_read(&data, kd, error) || !params_read(&pw, ek, error)) goto out;
  gint64 spin = num(ek, "spinCount");
  vi = b64(ek, "encryptedVerifierHashInput", &vi_n);
  vh = b64(ek, "encryptedVerifierHashValue", &vh_n);
  kv = b64(ek, "encryptedKeyValue", &kv_n);
  int hs = cr_hash_size(pw.hash), dhs = cr_hash_size(data.hash);
  if (spin < 0 || spin > CR_MAX_SPIN || vi_n > 64 || vi_n < pw.salt_n || vh_n > 64 + 16 || (int)vh_n < hs || kv_n > 64 || (int)kv_n < data.key || pkg->len < 8) { cr_damaged(error); goto out; }
  if (!stretch(pw.hash, pw.salt, pw.salt_n, password, spin, stop, h)) { cr_damaged(error); goto out; }
  if (!derived(&pw, h, B_INPUT, FALSE, vi, vi_n, a) || !derived(&pw, h, B_VALUE, FALSE, vh, vh_n, b) || !derived(&pw, h, B_KEY, FALSE, kv, kv_n, key)) { cr_damaged(error); goto out; }
  cr_hash(pw.hash, c, a, pw.salt_n, NULL, 0);
  if (!cr_same(c, b, hs)) { cr_wrong(error); goto out; }

  if (di) {
    mk = b64(di, "encryptedHmacKey", &mk_n);
    mv = b64(di, "encryptedHmacValue", &mv_n);
    if ((int)mk_n < dhs || mk_n > 128 || mk_n % data.block || (int)mv_n < dhs || mv_n > 128 || mv_n % data.block) { cr_damaged(error); goto out; }
    segment_iv(&data, B_MACKEY, 8, c);
    gboolean ok = cr_cipher(data.cipher, FALSE, key, c, mk, mk_n, a);
    segment_iv(&data, B_MAC, 8, c);
    ok = ok && cr_cipher(data.cipher, FALSE, key, c, mv, mv_n, b) && cr_hmac(data.hash, a, dhs, pkg->data, pkg->len, c);
    if (!ok || !cr_same(c, b, dhs)) { cr_damaged(error); goto out; }
  }
  guint64 size = cr_u32(pkg->data) | (guint64)cr_u32(pkg->data + 4) << 32;
  gsize n = pkg->len - 8;
  n -= n % data.block;
  if (size > n) { cr_damaged(error); goto out; }
  out = g_malloc(MAX(n, 1));
  if (!segments(&data, key, FALSE, pkg->data + 8, n, out, stop)) { cr_damaged(error); goto out; }
  res = g_bytes_new_take(g_steal_pointer(&out), size);
out:
  cr_wipe(h, sizeof h); cr_wipe(key, sizeof key); cr_wipe(a, sizeof a); cr_wipe(b, sizeof b);
  g_free(vi); g_free(vh); g_free(kv); g_free(mk); g_free(mv); g_free(out);
  params_clear(&data); params_clear(&pw);
  if (doc) xmlFreeDoc(doc);
  return res;
}

static GBytes *standard_open(const guint8 *d, gsize n, GByteArray *pkg, const char *password, const int *stop, GError **error) {
  guint32 hn = n >= 12 ? cr_u32(d + 8) : 0;
  if (n < 12 || hn < 32 || hn > n - 12 || n - 12 - hn < 4 + 16 + 16 + 4 + 32 || pkg->len < 8) { cr_damaged(error); return NULL; }
  guint32 alg = cr_u32(d + 12 + 8), bits = cr_u32(d + 12 + 16);
  const guint8 *v = d + 12 + hn;
  if (!bits) bits = alg == 0x660E ? 128 : alg == 0x660F ? 192 : alg == 0x6610 ? 256 : 0;
  if (alg < 0x660E || alg > 0x6610 || (bits != 128 && bits != 192 && bits != 256)) { cr_unsupported(error, "RC4"); return NULL; }
  if (cr_u32(v) != 16) { cr_damaged(error); return NULL; }
  guint8 h[64 + 4], x[2][64], vin[16], vh[32], c[64], *key = x[0];
  if (!stretch(CR_SHA1, v + 4, 16, password, 50000, stop, h)) { cr_damaged(error); return NULL; }
  cr_w32(h + 20, 0);
  cr_hash(CR_SHA1, c, h, 24, NULL, 0);
  guint8 pad[64];
  for (int k = 0; k < 2; k++) {
    memset(pad, k ? 0x5C : 0x36, 64);
    for (int i = 0; i < 20; i++) pad[i] ^= c[i];
    cr_hash(CR_SHA1, h, pad, 64, NULL, 0);
    memcpy(key + 20 * k, h, 20);
  }
  char cipher[16];
  g_snprintf(cipher, sizeof cipher, "aes-%u-ecb", bits);
  GBytes *res = NULL;
  if (!cr_cipher(cipher, FALSE, key, NULL, v + 20, 16, vin) || !cr_cipher(cipher, FALSE, key, NULL, v + 40, 32, vh)) cr_damaged(error);
  else {
    cr_hash(CR_SHA1, c, vin, 16, NULL, 0);
    guint64 size = cr_u32(pkg->data) | (guint64)cr_u32(pkg->data + 4) << 32;
    gsize pn = (pkg->len - 8) & ~(gsize)15;
    if (!cr_same(c, vh, 20)) cr_wrong(error);
    else if (size > pn) cr_damaged(error);
    else {
      guint8 *out = g_malloc(MAX(pn, 1));
      cr_cipher(cipher, FALSE, key, NULL, pkg->data + 8, pn, out);
      res = g_bytes_new_take(out, size);
    }
  }
  cr_wipe(h, sizeof h); cr_wipe(x, sizeof x);
  return res;
}

GBytes *cr_ooxml_open(GsfInfile *ole, const char *password, const int *stop, GError **error) {
  GByteArray *info = cr_stream(ole, "EncryptionInfo"), *pkg = cr_stream(ole, "EncryptedPackage");
  GBytes *r = NULL;
  if (!info || !pkg || info->len < 8) cr_damaged(error);
  else {
    int major = cr_u16(info->data), minor = cr_u16(info->data + 2);
    if (major == 4 && minor == 4) r = agile_open(info->data + 8, info->len - 8, pkg, password, stop, error);
    else if (minor == 2 && major >= 2 && major <= 4) r = standard_open(info->data, info->len, pkg, password, stop, error);
    else cr_unsupported(error, "Extensible / IRM");
  }
  if (r && (g_bytes_get_size(r) < 4 || memcmp(g_bytes_get_data(r, NULL), "PK", 2))) {
    g_clear_pointer(&r, g_bytes_unref);
    cr_damaged(error);
  }
  if (info) g_byte_array_unref(info);
  if (pkg) g_byte_array_unref(pkg);
  return r;
}

static void put(GsfOutfile *dir, const char *name, const void *d, gsize n, gboolean *ok) {
  GsfOutput *o = gsf_outfile_new_child(dir, name, FALSE);
  *ok = *ok && o && gsf_output_write(o, n, d) && gsf_output_close(o);
  if (o) g_object_unref(o);
}

static void p32(GByteArray *b, guint32 v) { guint8 d[4]; cr_w32(d, v); g_byte_array_append(b, d, 4); }
static void pstr(GByteArray *b, const char *s) {
  gsize n;
  guint8 *w = cr_utf16(s, &n);
  p32(b, n);
  g_byte_array_append(b, w, n);
  if (n % 4) g_byte_array_append(b, (const guint8 *)"\0\0", 2);
  g_free(w);
}

static void data_spaces(GsfOutfile *root, gboolean *ok) {
  GByteArray *b = g_byte_array_new();
  GsfOutfile *ds = GSF_OUTFILE(gsf_outfile_new_child(root, "\006DataSpaces", TRUE));
  pstr(b, "Microsoft.Container.DataSpaces");
  for (int i = 0; i < 3; i++) p32(b, 1);
  put(ds, "Version", b->data, b->len, ok);
  g_byte_array_set_size(b, 0);
  p32(b, 8); p32(b, 1); p32(b, 0x68); p32(b, 1); p32(b, 0);
  pstr(b, "EncryptedPackage");
  pstr(b, "StrongEncryptionDataSpace");
  put(ds, "DataSpaceMap", b->data, b->len, ok);
  GsfOutfile *d = GSF_OUTFILE(gsf_outfile_new_child(ds, "DataSpaceInfo", TRUE));
  g_byte_array_set_size(b, 0);
  p32(b, 8); p32(b, 1);
  pstr(b, "StrongEncryptionTransform");
  put(d, "StrongEncryptionDataSpace", b->data, b->len, ok);
  gsf_output_close(GSF_OUTPUT(d));
  g_object_unref(d);
  GsfOutfile *t = GSF_OUTFILE(gsf_outfile_new_child(ds, "TransformInfo", TRUE)), *s = GSF_OUTFILE(gsf_outfile_new_child(t, "StrongEncryptionTransform", TRUE));
  g_byte_array_set_size(b, 0);
  p32(b, 0x58); p32(b, 1);
  pstr(b, "{FF9A3F03-56EF-4613-BDD5-5A41C1D07246}");
  pstr(b, "Microsoft.Container.EncryptionTransform");
  for (int i = 0; i < 3; i++) p32(b, 1);
  p32(b, 0); p32(b, 0); p32(b, 0); p32(b, 4);
  put(s, "\006Primary", b->data, b->len, ok);
  gsf_output_close(GSF_OUTPUT(s));
  gsf_output_close(GSF_OUTPUT(t));
  gsf_output_close(GSF_OUTPUT(ds));
  g_object_unref(s); g_object_unref(t); g_object_unref(ds);
  g_byte_array_unref(b);
}

GBytes *cr_ooxml_make(GBytes *plain, const char *password, GError **error) {
  guint8 salt[2][16], key[32], vin[16], vh[64], mac_key[64], mac[64], h[64], iv[64], e[5][80];
  gsize n, vis = 16;
  const guint8 *d = g_bytes_get_data(plain, &n);
  if (n > 0x7FF00000) { g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Файл слишком большой, чтобы защитить его паролем")); return NULL; }
  cr_random(salt, sizeof salt); cr_random(key, 32); cr_random(vin, 16); cr_random(mac_key, 64);
  Params data = {CR_SHA512, "aes-256-cbc", 16, 32, salt[0], 16}, pw = {CR_SHA512, "aes-256-cbc", 16, 32, salt[1], 16};
  stretch(CR_SHA512, salt[1], 16, password, WRITE_SPIN, NULL, h);
  cr_hash(CR_SHA512, vh, vin, 16, NULL, 0);
  gboolean ok = derived(&pw, h, B_INPUT, TRUE, vin, vis, e[0]) && derived(&pw, h, B_VALUE, TRUE, vh, 64, e[1]) && derived(&pw, h, B_KEY, TRUE, key, 32, e[2]);

  gsize pn = (n + 15) & ~(gsize)15;
  guint8 *pad = g_malloc0(MAX(pn, 1)), *pkg = g_malloc(8 + pn);
  memcpy(pad, d, n);
  cr_w32(pkg, n); cr_w32(pkg + 4, (guint64)n >> 32);
  ok = ok && segments(&data, key, TRUE, pad, pn, pkg + 8, NULL);
  cr_wipe(pad, pn);
  g_free(pad);
  segment_iv(&data, B_MACKEY, 8, iv);
  ok = ok && cr_cipher(data.cipher, TRUE, key, iv, mac_key, 64, e[3]) && cr_hmac(CR_SHA512, mac_key, 64, pkg, 8 + pn, mac);
  segment_iv(&data, B_MAC, 8, iv);
  ok = ok && cr_cipher(data.cipher, TRUE, key, iv, mac, 64, e[4]);

  static const int en[5] = {16, 64, 32, 64, 64};
  char *t[5], *s[2];
  for (int i = 0; i < 5; i++) t[i] = g_base64_encode(e[i], en[i]);
  for (int i = 0; i < 2; i++) s[i] = g_base64_encode(salt[i], 16);
#define SPEC "saltSize=\"16\" blockSize=\"16\" keyBits=\"256\" hashSize=\"64\" cipherAlgorithm=\"AES\" cipherChaining=\"ChainingModeCBC\" hashAlgorithm=\"SHA512\" saltValue=\"%s\""
  char *xml = g_strdup_printf("<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<encryption xmlns=\"http://schemas.microsoft.com/office/2006/encryption\" xmlns:p=\"http://schemas.microsoft.com/office/2006/keyEncryptor/password\""
    " xmlns:c=\"http://schemas.microsoft.com/office/2006/keyEncryptor/certificate\"><keyData " SPEC "/>"
    "<dataIntegrity encryptedHmacKey=\"%s\" encryptedHmacValue=\"%s\"/><keyEncryptors><keyEncryptor uri=\"http://schemas.microsoft.com/office/2006/keyEncryptor/password\">"
    "<p:encryptedKey spinCount=\"%d\" " SPEC " encryptedVerifierHashInput=\"%s\" encryptedVerifierHashValue=\"%s\" encryptedKeyValue=\"%s\"/></keyEncryptor></keyEncryptors></encryption>",
    s[0], t[3], t[4], WRITE_SPIN, s[1], t[0], t[1], t[2]);
  for (int i = 0; i < 5; i++) g_free(t[i]);
  for (int i = 0; i < 2; i++) g_free(s[i]);
  GString *info = g_string_new_len("\4\0\4\0\x40\0\0\0", 8);
  g_string_append(info, xml);
  g_free(xml);

  GsfOutput *mem = gsf_output_memory_new();
  GsfOutfile *root = gsf_outfile_msole_new(mem);
  put(root, "EncryptionInfo", info->str, info->len, &ok);
  data_spaces(root, &ok);
  put(root, "EncryptedPackage", pkg, 8 + pn, &ok);
  ok = gsf_output_close(GSF_OUTPUT(root)) && ok;
  GBytes *r = ok ? g_bytes_new(gsf_output_memory_get_bytes(GSF_OUTPUT_MEMORY(mem)), gsf_output_size(mem)) : NULL;
  if (!ok) g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Не удалось зашифровать файл"));
  g_object_unref(root);
  g_object_unref(mem);
  g_string_free(info, TRUE);
  g_free(pkg);
  cr_wipe(key, 32); cr_wipe(h, 64); cr_wipe(mac_key, 64); cr_wipe(vin, 16);
  return r;
}
