#include "crypt.h"
#include "i18n.h"
#include <gsf/gsf.h>
#include <string.h>

typedef struct { gboolean capi; guint8 base[64]; CrHash hash; int key;  } Rc4Key;

static void block_key(const Rc4Key *k, guint32 block, CrRc4 *r) {
  guint8 ix[4], h[64] = {0};
  cr_w32(ix, block);
  if (k->capi) {
    cr_hash(k->hash, h, k->base, cr_hash_size(k->hash), ix, 4);
    if (k->key == 5) memset(h + 5, 0, 11);
    cr_rc4_init(r, h, k->key == 5 ? 16 : k->key);
  } else {
    cr_hash(CR_MD5, h, k->base, 5, ix, 4);
    cr_rc4_init(r, h, 16);
  }
  cr_wipe(h, sizeof h);
}

static gboolean verify(const Rc4Key *k, const guint8 *ver, const guint8 *hash, int n) {
  CrRc4 r;
  guint8 a[16], b[20], c[64];
  block_key(k, 0, &r);
  cr_rc4(&r, ver, a, 16);
  cr_rc4(&r, hash, b, n);
  cr_hash(n == 16 ? CR_MD5 : CR_SHA1, c, a, 16, NULL, 0);
  return cr_same(b, c, n);
}

static gboolean read_info(const guint8 *d, gsize n, const char *password, Rc4Key *k, GError **error) {
  gsize wn;
  if (n < 4) { cr_damaged(error); return FALSE; }
  int major = cr_u16(d), minor = cr_u16(d + 2);
  guint8 *w = cr_utf16(password, &wn);
  gboolean ok = FALSE;
  memset(k, 0, sizeof *k);
  if (major == 1 && minor == 1) {
    if (n < 52) { cr_damaged(error); goto out; }
    guint8 h[64], mix[16 * 21];
    cr_hash(CR_MD5, h, w, wn, NULL, 0);
    for (int i = 0; i < 16; i++) { memcpy(mix + i * 21, h, 5); memcpy(mix + i * 21 + 5, d + 4, 16); }
    cr_hash(CR_MD5, k->base, mix, sizeof mix, NULL, 0);
    cr_wipe(mix, sizeof mix);
    k->key = 16;
    if (!(ok = verify(k, d + 20, d + 36, 16))) cr_wrong(error);
  } else if (major >= 2 && major <= 4 && minor == 2) {
    guint32 hn = n >= 12 ? cr_u32(d + 8) : 0;
    if (n < 12 || hn < 32 || hn > n - 12 || n - 12 - hn < 4 + 16 + 16 + 4 + 20) { cr_damaged(error); goto out; }
    const guint8 *h = d + 12, *v = h + hn;
    guint32 alg = cr_u32(h + 8), ah = cr_u32(h + 12), bits = cr_u32(h + 16);
    if ((alg && alg != 0x6801) || (ah && ah != 0x8004)) { cr_unsupported(error, "CryptoAPI"); goto out; }
    if (!bits) bits = 40;
    if (bits < 40 || bits > 128 || bits % 8 || cr_u32(v) != 16) { cr_damaged(error); goto out; }
    k->capi = TRUE;
    k->hash = CR_SHA1;
    k->key = bits / 8;
    cr_hash(CR_SHA1, k->base, v + 4, 16, w, wn);
    if (!(ok = verify(k, v + 20, v + 40, 20))) cr_wrong(error);
  } else cr_unsupported(error, "?");
out:
  cr_wipe(w, wn);
  g_free(w);
  return ok;
}

typedef struct { const Rc4Key *k; gsize step, at; CrRc4 r; gboolean on; } Stream;
static void run(Stream *s, const guint8 *in, guint8 *out, gsize n) {
  while (n) {
    if (!s->on || s->at % s->step == 0) {
      block_key(s->k, s->at / s->step, &s->r);
      cr_rc4(&s->r, NULL, NULL, s->at % s->step);
      s->on = TRUE;
    }
    gsize part = MIN(n, s->step - s->at % s->step);
    cr_rc4(&s->r, in, out, part);
    if (in) { in += part; out += part; }
    s->at += part;
    n -= part;
  }
}

static gboolean xor_array(const char *password, guint16 key, guint16 check, guint8 arr[16]) {
  static const guint16 init[15] = {0xE1F0, 0x1D0F, 0xCC9C, 0x84C0, 0x110C, 0x0E10, 0xF1CE, 0x313E, 0x1872, 0xE139, 0xD40F, 0x84F9, 0x280C, 0xA96A, 0x4EC3};
  static const guint16 mat[105] = {
    0xAEFC, 0x4DD9, 0x9BB2, 0x2745, 0x4E8A, 0x9D14, 0x2A09, 0x7B61, 0xF6C2, 0xFDA5, 0xEB6B, 0xC6F7, 0x9DCF, 0x2BBF, 0x4563, 0x8AC6, 0x05AD, 0x0B5A, 0x16B4, 0x2D68, 0x5AD0,
    0x0375, 0x06EA, 0x0DD4, 0x1BA8, 0x3750, 0x6EA0, 0xDD40, 0xD849, 0xA0B3, 0x5147, 0xA28E, 0x553D, 0xAA7A, 0x44D5, 0x6F45, 0xDE8A, 0xAD35, 0x4A4B, 0x9496, 0x390D, 0x721A,
    0xEB23, 0xC667, 0x9CEF, 0x29FF, 0x53FE, 0xA7FC, 0x5FD9, 0x47D3, 0x8FA6, 0x0F6D, 0x1EDA, 0x3DB4, 0x7B68, 0xF6D0, 0xB861, 0x60E3, 0xC1C6, 0x93AD, 0x377B, 0x6EF6, 0xDDEC,
    0x45A0, 0x8B40, 0x06A1, 0x0D42, 0x1A84, 0x3508, 0x6A10, 0xAA51, 0x4483, 0x8906, 0x022D, 0x045A, 0x08B4, 0x1168, 0x76B4, 0xED68, 0xCAF1, 0x85C3, 0x1BA7, 0x374E, 0x6E9C,
    0x3730, 0x6E60, 0xDCC0, 0xA9A1, 0x4363, 0x86C6, 0x1DAD, 0x3331, 0x6662, 0xCCC4, 0x89A9, 0x0373, 0x06E6, 0x0DCC, 0x1021, 0x2042, 0x4084, 0x8108, 0x1231, 0x2462, 0x48C4};
  static const guint8 pad[15] = {0xBB, 0xFF, 0xFF, 0xBA, 0xFF, 0xFF, 0xB9, 0x80, 0x00, 0xBE, 0x0F, 0x00, 0xBF, 0x0F, 0x00};
  for (int cp = 0; cp < 2; cp++) {
    gsize n = 0;
    char *p = g_convert(password, -1, cp ? "CP1251" : "CP1252", "UTF-8", NULL, &n, NULL);
    if (!p) continue;
    guint8 pw[16];
    n = MIN(n, 15);
    memcpy(pw, p, n);
    cr_wipe(p, strlen(p));
    g_free(p);
    if (!n) continue;
    guint16 k = init[n - 1], v = 0;
    for (gsize i = 0; i < n; i++)
      for (int b = 0; b < 7; b++) if (pw[i] >> b & 1) k ^= mat[(15 - n + i) * 7 + b];
    for (int i = (int)n; i >= 0; i--) v = ((v >> 14 & 1) | (v << 1 & 0x7FFF)) ^ (i ? pw[i - 1] : (guint8)n);
    v ^= 0xCE4B;
    if (k != key || v != check) continue;
    for (gsize i = 0; i < 16; i++) {
      guint8 c = (i < n ? pw[i] : pad[i - n]) ^ (i & 1 ? key >> 8 : key & 255);
      arr[i] = c << 2 | c >> 6;
    }
    cr_wipe(pw, sizeof pw);
    return TRUE;
  }
  return FALSE;
}

static gboolean plain_record(int type) {
  return type == 0x0809 || type == 0x002F || type == 0x00E1 || type == 0x0194 || type == 0x0195 || type == 0x0196 || type == 0x0138;
}

static gboolean xls_open(GByteArray *wb, const char *password, const int *stop, GError **error) {
  guint8 *d = wb->data;
  gsize n = wb->len, pos = 0, pass = 0;
  gboolean biff8 = n >= 8 && cr_u16(d) == 0x0809 && cr_u16(d + 4) == 0x0600;
  for (int i = 0; i < 64 && pos + 4 <= n; i++) {
    if (cr_u16(d + pos) == 0x2F) { pass = pos; break; }
    pos += 4 + cr_u16(d + pos + 2);
  }
  gsize len = pass ? cr_u16(d + pass + 2) : 0;
  if (!pass || pass + 4 + len > n || len < 4) { cr_damaged(error); return FALSE; }
  const guint8 *f = d + pass + 4;
  gboolean xor = !biff8 || cr_u16(f) == 0;
  guint8 arr[16];
  Rc4Key k;
  if (xor) {
    const guint8 *x = biff8 ? f + 2 : f;
    if (biff8 && len < 6) { cr_damaged(error); return FALSE; }
    if (!xor_array(password, cr_u16(x), cr_u16(x + 2), arr)) { cr_wrong(error); return FALSE; }
  } else if (!read_info(f + 2, len - 2, password, &k, error)) return FALSE;
  cr_w32(d + pass, 0x0000 | (guint32)len << 16);
  memset(d + pass + 4, 0, len);

  Stream s = {.k = &k, .step = 1024};
  for (pos = 0, len = 0; pos + 4 <= n && !cr_stopped(stop); pos += 4 + len) {
    int type = cr_u16(d + pos);
    len = MIN((gsize)cr_u16(d + pos + 2), n - pos - 4);
    if (pos == pass) type = 0x2F;
    gsize skip = plain_record(type) ? len : type == 0x85 ? MIN(len, 4) : 0;
    guint8 *b = d + pos + 4;
    if (xor)
      for (gsize i = skip; i < len; i++) { b[i] = b[i] << 3 | b[i] >> 5; b[i] ^= arr[(pos + 4 + i + len) & 15]; }
    else {
      run(&s, NULL, NULL, 4 + skip);
      run(&s, b + skip, b + skip, len - skip);
    }
  }
  cr_wipe(&k, sizeof k); cr_wipe(&s, sizeof s); cr_wipe(arr, 16);
  return TRUE;
}

static gboolean doc_open(GByteArray *wd, GByteArray *tab, GByteArray *data, const char *password, GError **error) {
  if (wd->len < 0x44 || !tab) { cr_damaged(error); return FALSE; }
  guint flags = cr_u16(wd->data + 10);
  guint32 size = cr_u32(wd->data + 14);
  if (flags & 0x8000) { cr_unsupported(error, "XOR"); return FALSE; }
  if (size > tab->len) { cr_damaged(error); return FALSE; }
  Rc4Key k;
  if (!read_info(tab->data, size, password, &k, error)) return FALSE;
  guint8 fib[0x44];
  memcpy(fib, wd->data, sizeof fib);
  GByteArray *all[] = {wd, tab, data};
  for (int i = 0; i < 3; i++) if (all[i]) { Stream s = {.k = &k, .step = 512}; run(&s, all[i]->data, all[i]->data, all[i]->len); }
  flags &= ~0x0100;
  fib[10] = flags; fib[11] = flags >> 8;
  cr_w32(fib + 14, 0);
  memcpy(wd->data, fib, sizeof fib);
  cr_wipe(&k, sizeof k);
  return TRUE;
}

static void from_zero(const Rc4Key *k, guint32 block, guint8 *d, gsize n) {
  CrRc4 r;
  block_key(k, block, &r);
  cr_rc4(&r, d, d, n);
}

static void ppt_pictures(const Rc4Key *k, guint8 *d, gsize n) {
  gsize at = 0;
#define FIELD(len) G_STMT_START { gsize l_ = MIN((gsize)(len), end - at); from_zero(k, 0, d + at, l_); at += l_; } G_STMT_END
  while (n - at >= 8) {
    gsize end = at + 8;
    FIELD(8);
    int inst = cr_u16(d + at - 8), type = cr_u16(d + at - 6);
    gsize len = cr_u32(d + at - 4);
    if (len > n - at || (type != 0xF007 && (type < 0xF018 || type > 0xF117))) return;
    end = at + len;
    if (type == 0xF007) {
      static const guint8 f[] = {1, 1, 16, 2, 4, 4, 4, 1, 1, 1, 1};
      if (len < 36) return;
      for (guint i = 0; i < sizeof f; i++) FIELD(f[i]);
      FIELD(d[at - 3]);
      if (end - at < 8) { at = end; continue; }
      FIELD(8);
      inst = cr_u16(d + at - 8); type = cr_u16(d + at - 6);
    }
    static const guint16 two[] = {0x217, 0x3D5, 0x467, 0x543, 0x6E1, 0x6E3, 0x6E5, 0x7A9};
    int uids = 1;
    for (guint i = 0; i < G_N_ELEMENTS(two); i++) if (inst >> 4 == two[i]) uids = 2;
    while (uids--) FIELD(16);
    FIELD(type >= 0xF01A && type <= 0xF01C ? 34 : 1);
    FIELD(end - at);
  }
#undef FIELD
}

static gboolean ppt_open(GByteArray *doc, GByteArray *cu, GByteArray *pics, const char *password, GError **error) {
  const guint8 *d = doc->data;
  gsize n = doc->len;
  if (cu->len < 20) { cr_damaged(error); return FALSE; }
  GHashTable *off = g_hash_table_new(NULL, NULL);
  guint32 at = cr_u32(cu->data + 16), session = 0;
  gboolean ok = FALSE;
  for (int hops = 0; hops < 10000 && at && (gsize)at + 8 + 28 <= n && cr_u16(d + at + 2) == 0x0FF5; hops++) {
    const guint8 *u = d + at + 8;
    guint32 dir = cr_u32(u + 12), prev = cr_u32(u + 8);
    if (!session && cr_u32(d + at + 4) >= 32 && (gsize)at + 8 + 32 <= n) session = cr_u32(u + 28);
    if ((gsize)dir + 8 <= n && cr_u16(d + dir + 2) == 0x1772) {
      gsize p = (gsize)dir + 8, end = MIN(n, p + cr_u32(d + dir + 4));
      while (p + 4 <= end) {
        guint32 e = cr_u32(d + p), id = e & 0xFFFFF, c = e >> 20;
        p += 4;
        for (guint32 i = 0; i < c && p + 4 <= end; i++, p += 4)
          if (!g_hash_table_contains(off, GUINT_TO_POINTER(id + i))) g_hash_table_insert(off, GUINT_TO_POINTER(id + i), GSIZE_TO_POINTER((gsize)cr_u32(d + p) + 1));
      }
    }
    if (prev >= at) break;
    at = prev;
  }
  gsize so = GPOINTER_TO_SIZE(g_hash_table_lookup(off, GUINT_TO_POINTER(session)));
  Rc4Key k;
  if (!session || !so || so + 7 > n || cr_u16(d + so - 1 + 2) != 0x2F14 || cr_u32(d + so - 1 + 4) > n - (so + 7)) cr_damaged(error);
  else if (read_info(d + so + 7, cr_u32(d + so - 1 + 4), password, &k, error)) {
    GHashTableIter it;
    gpointer id, o;
    GHashTable *seen = g_hash_table_new(NULL, NULL);
    guint64 work = 0;
    g_hash_table_iter_init(&it, off);
    while (g_hash_table_iter_next(&it, &id, &o)) {
      gsize a = GPOINTER_TO_SIZE(o) - 1;
      if (GPOINTER_TO_UINT(id) == session || a + 8 > n || !g_hash_table_add(seen, o)) continue;
      CrRc4 r;
      guint8 *b = doc->data + a;
      block_key(&k, GPOINTER_TO_UINT(id), &r);
      cr_rc4(&r, b, b, 8);
      gsize len = MIN((gsize)cr_u32(b + 4), n - a - 8);
      if ((work += len) > 4 * (guint64)n + (1 << 20)) break;
      cr_rc4(&r, b + 8, b + 8, len);
    }
    g_hash_table_unref(seen);
    if (pics) ppt_pictures(&k, pics->data, pics->len);
    cr_w32(cu->data + 12, 0xE391C05F);
    ok = TRUE;
    cr_wipe(&k, sizeof k);
  }
  g_hash_table_unref(off);
  return ok;
}

static gboolean copy_tree(GsfInfile *in, GsfOutfile *out, GHashTable *new_bytes, int depth, int *budget) {
  int n = gsf_infile_num_children(in);
  for (int i = 0; i < n; i++) {
    const char *name = gsf_infile_name_by_index(in, i);
    GsfInput *c = gsf_infile_child_by_index(in, i);
    if (!name || !c || --*budget < 0 || (!depth && !strcmp(name, "EncryptedSummary"))) {  if (c) g_object_unref(c); continue; }
    gboolean dir = GSF_IS_INFILE(c) && gsf_infile_num_children(GSF_INFILE(c)) >= 0, ok = TRUE;
    GsfOutput *o = gsf_outfile_new_child(out, name, dir);
    GByteArray *b = !dir && !depth ? g_hash_table_lookup(new_bytes, name) : NULL;
    if (dir) { if (depth < 16) ok = copy_tree(GSF_INFILE(c), GSF_OUTFILE(o), new_bytes, depth + 1, budget); }
    else if (b) ok = gsf_output_write(o, b->len, b->data);
    else gsf_input_copy(c, o);
    gsf_output_close(o);
    g_object_unref(o);
    g_object_unref(c);
    if (!ok) return FALSE;
  }
  return TRUE;
}

static GBytes *rebuild(GsfInfile *ole, GHashTable *new_bytes, GError **error) {
  GsfOutput *mem = gsf_output_memory_new();
  GsfOutfile *root = gsf_outfile_msole_new(mem);
  int budget = 20000;
  gboolean ok = copy_tree(ole, root, new_bytes, 0, &budget);
  ok = gsf_output_close(GSF_OUTPUT(root)) && ok;
  GBytes *r = ok ? g_bytes_new(gsf_output_memory_get_bytes(GSF_OUTPUT_MEMORY(mem)), gsf_output_size(mem)) : NULL;
  g_object_unref(root);
  g_object_unref(mem);
  if (!r) cr_damaged(error);
  return r;
}

static GByteArray *take(GsfInfile *ole, GHashTable *t, const char *name) {
  GByteArray *b = cr_stream(ole, name);
  if (b) g_hash_table_insert(t, (gpointer)name, b);
  return b;
}

static const char *workbook_name(GsfInfile *ole) {
  static const char *const names[] = {"Workbook", "Book", "WORKBOOK"};
  for (int i = 0; i < 3; i++) {
    GsfInput *in = gsf_infile_child_by_name(ole, names[i]);
    if (in) { g_object_unref(in); return names[i]; }
  }
  return NULL;
}

GBytes *cr_legacy_open(GsfInfile *ole, OdLock kind, const char *password, const int *stop, GError **error) {
  GHashTable *t = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, (GDestroyNotify)g_byte_array_unref);
  gboolean ok = FALSE;
  if (kind == OD_LOCK_XLS) {
    const char *name = workbook_name(ole);
    GByteArray *wb = name ? take(ole, t, name) : NULL;
    if (wb) ok = xls_open(wb, password, stop, error); else cr_damaged(error);
  } else if (kind == OD_LOCK_DOC) {
    GByteArray *wd = take(ole, t, "WordDocument");
    if (wd && wd->len >= 12) {
      GByteArray *tab = take(ole, t, cr_u16(wd->data + 10) & 0x0200 ? "1Table" : "0Table");
      ok = doc_open(wd, tab, take(ole, t, "Data"), password, error);
    } else cr_damaged(error);
  } else {
    GByteArray *doc = take(ole, t, "PowerPoint Document"), *cu = take(ole, t, "Current User");
    if (doc && cu) ok = ppt_open(doc, cu, take(ole, t, "Pictures"), password, error); else cr_damaged(error);
  }
  GBytes *r = ok ? rebuild(ole, t, error) : NULL;
  GHashTableIter it;
  gpointer b;
  g_hash_table_iter_init(&it, t);
  while (g_hash_table_iter_next(&it, NULL, &b)) cr_wipe(((GByteArray *)b)->data, ((GByteArray *)b)->len);
  g_hash_table_unref(t);
  return r;
}

GBytes *cr_xls_make(GBytes *plain, const char *password, GError **error) {
  gsize size;
  const guint8 *p = g_bytes_get_data(plain, &size);
  GsfInput *in = gsf_input_memory_new(p, size, FALSE);
  GsfInfile *ole = gsf_infile_msole_new(in, NULL);
  g_object_unref(in);
  const char *name = ole ? workbook_name(ole) : NULL;
  GByteArray *wb = name ? cr_stream(ole, name) : NULL;
  GBytes *r = NULL;
  if (!wb || wb->len < 8 || cr_u16(wb->data) != 0x0809 || cr_u16(wb->data + 4) != 0x0600) { cr_damaged(error); goto out; }

  static const char csp[] = "Microsoft Enhanced Cryptographic Provider v1.0";
  gsize cn, wn;
  guint8 *cw = cr_utf16(csp, &cn), *w = cr_utf16(password, &wn), f[256] = {0}, *q = f + 4;
  guint32 hn = 32 + cn + 2;
  Rc4Key k = {.capi = TRUE, .hash = CR_SHA1, .key = 16};
  *q = 1; q += 2;
  q[0] = 4; q[2] = 2; q += 4;
  cr_w32(q, 4); cr_w32(q + 4, hn); q += 8;
  cr_w32(q, 4); cr_w32(q + 8, 0x6801); cr_w32(q + 12, 0x8004); cr_w32(q + 16, 128); cr_w32(q + 20, 1);
  memcpy(q + 32, cw, cn);
  q += hn;
  guint8 ver[16], h[64];
  cr_w32(q, 16);
  cr_random(q + 4, 16);
  cr_hash(CR_SHA1, k.base, q + 4, 16, w, wn);
  cr_random(ver, 16);
  cr_hash(CR_SHA1, h, ver, 16, NULL, 0);
  CrRc4 rc;
  block_key(&k, 0, &rc);
  cr_rc4(&rc, ver, q + 20, 16);
  cr_w32(q + 36, 20);
  cr_rc4(&rc, h, q + 40, 20);
  q += 60;
  guint32 fn = q - f;
  f[0] = 0x2F; f[2] = fn - 4; f[3] = (fn - 4) >> 8;
  cr_wipe(w, wn);
  g_free(w); g_free(cw);

  gsize bof = 4 + cr_u16(wb->data + 2);
  if (bof > wb->len) { cr_damaged(error); goto out; }
  GByteArray *o = g_byte_array_sized_new(wb->len + fn);
  g_byte_array_append(o, wb->data, bof);
  g_byte_array_append(o, f, fn);
  g_byte_array_append(o, wb->data + bof, wb->len - bof);
  cr_wipe(wb->data, wb->len);
  g_byte_array_unref(wb);
  wb = o;
  Stream s = {.k = &k, .step = 1024};
  for (gsize pos = 0, len; pos + 4 <= wb->len; pos += 4 + len) {
    int type = cr_u16(wb->data + pos);
    len = MIN((gsize)cr_u16(wb->data + pos + 2), wb->len - pos - 4);
    guint8 *b = wb->data + pos + 4;
    if (type == 0x85 && len >= 4) cr_w32(b, cr_u32(b) + fn);
    if (type == 0x20B && len >= 16)
      for (gsize i = 12; i + 4 <= len; i += 4) if (cr_u32(b + i)) cr_w32(b + i, cr_u32(b + i) + fn);
    if (type == 0xFF) for (gsize i = 2; i + 8 <= len; i += 8) cr_w32(b + i, cr_u32(b + i) + fn);
    gsize skip = plain_record(type) ? len : type == 0x85 ? MIN(len, 4) : 0;
    run(&s, NULL, NULL, 4 + skip);
    run(&s, b + skip, b + skip, len - skip);
  }
  cr_wipe(&k, sizeof k);
  GHashTable *t = g_hash_table_new(g_str_hash, g_str_equal);
  g_hash_table_insert(t, (gpointer)name, wb);
  r = rebuild(ole, t, error);
  g_hash_table_unref(t);
out:
  if (wb) g_byte_array_unref(wb);
  if (ole) g_object_unref(ole);
  return r;
}
