#include "keys.h"
#include <string.h>
#ifdef OD_HAVE_LIBSECRET
#include <libsecret/secret.h>
#elif defined(G_OS_WIN32)
#include <windows.h>
#include <wincred.h>
#elif defined(__APPLE__)
#include <Security/Security.h>
#endif

void od_key_free(char *key) {
  if (!key) return;
  volatile char *p = key;
  for (gsize i = 0, n = strlen(key); i < n; i++) p[i] = 0;
  g_free(key);
}

#ifdef OD_HAVE_LIBSECRET

static const SecretSchema schema = {"io.github.milord_x.Docs.AiKey", SECRET_SCHEMA_NONE, {{"service", SECRET_SCHEMA_ATTRIBUTE_STRING}, {NULL, 0}}};
static const SecretSchema schema_old = {"io.oled.Docs.AiKey", SECRET_SCHEMA_NONE, {{"service", SECRET_SCHEMA_ATTRIBUTE_STRING}, {NULL, 0}}};

gboolean od_keystore_lasts(void) { return TRUE; }

typedef struct { char *id; OdKeyGot cb; gpointer data; } Ask;

static void give(Ask *a, char *key, GError *e) {
  a->cb(key ? g_strdup(key) : NULL, e, a->data);
  g_free(a->id);
  g_free(a);
}

static void old_found(GObject *src, GAsyncResult *res, gpointer data) {
  Ask *a = data;
  char *key = secret_password_lookup_finish(res, NULL);
  if (key) {
    char *label = g_strdup_printf("Docs: %s", a->id);
    if (secret_password_store_sync(&schema, SECRET_COLLECTION_DEFAULT, label, key, NULL, NULL, "service", a->id, NULL))
      secret_password_clear(&schema_old, NULL, NULL, NULL, "service", a->id, NULL);
    g_free(label);
  }
  give(a, key, NULL);
  secret_password_free(key);
}

static void found(GObject *src, GAsyncResult *res, gpointer data) {
  Ask *a = data;
  GError *e = NULL;
  char *key = secret_password_lookup_finish(res, &e);
  if (!key && !e) { secret_password_lookup(&schema_old, NULL, old_found, a, "service", a->id, NULL); return; }
  give(a, key, e);
  secret_password_free(key);
  g_clear_error(&e);
}

void od_keystore_lookup(const char *id, OdKeyGot cb, gpointer data) {
  Ask *a = g_new0(Ask, 1);
  *a = (Ask){g_strdup(id), cb, data};
  secret_password_lookup(&schema, NULL, found, a, "service", id, NULL);
}

typedef struct { OdKeyPut cb; gpointer data; } Put;

static void stored(GObject *src, GAsyncResult *res, gpointer data) {
  Put *p = data;
  gboolean ok = secret_password_store_finish(res, NULL);
  if (p->cb) p->cb(ok, p->data);
  g_free(p);
}

void od_keystore_store(const char *id, const char *label, const char *key, OdKeyPut cb, gpointer data) {
  Put *p = g_new0(Put, 1);
  *p = (Put){cb, data};
  secret_password_store(&schema, SECRET_COLLECTION_DEFAULT, label, key, NULL, stored, p, "service", id, NULL);
}

void od_keystore_clear(const char *id) {
  secret_password_clear(&schema, NULL, NULL, NULL, "service", id, NULL);
  secret_password_clear(&schema_old, NULL, NULL, NULL, "service", id, NULL);
}

#else

typedef struct { OdKeyGot got; OdKeyPut put; char *key; gboolean ok; gpointer data; } Later;

static gboolean later(gpointer d) {
  Later *l = d;
  if (l->got) l->got(l->key, NULL, l->data); else { od_key_free(l->key); if (l->put) l->put(l->ok, l->data); }
  g_free(l);
  return G_SOURCE_REMOVE;
}

#ifdef G_OS_WIN32
static wchar_t *target(const char *id) {
  char *t = g_strconcat("Docs/", id, NULL);
  wchar_t *w = (wchar_t *)g_utf8_to_utf16(t, -1, NULL, NULL, NULL);
  g_free(t);
  return w;
}

gboolean od_keystore_lasts(void) { return TRUE; }

void od_keystore_lookup(const char *id, OdKeyGot cb, gpointer data) {
  wchar_t *t = target(id);
  PCREDENTIALW c = NULL;
  char *key = NULL;
  if (t && CredReadW(t, CRED_TYPE_GENERIC, 0, &c)) {
    key = g_strndup((const char *)c->CredentialBlob, c->CredentialBlobSize);
    SecureZeroMemory(c->CredentialBlob, c->CredentialBlobSize);
    CredFree(c);
  }
  g_free(t);
  Later *l = g_new0(Later, 1);
  *l = (Later){.got = cb, .key = key, .data = data};
  g_idle_add(later, l);
}

void od_keystore_store(const char *id, const char *label, const char *key, OdKeyPut cb, gpointer data) {
  wchar_t *t = target(id), *who = (wchar_t *)g_utf8_to_utf16(label, -1, NULL, NULL, NULL);
  CREDENTIALW c = {0};
  c.Type = CRED_TYPE_GENERIC;
  c.TargetName = t;
  c.Comment = who;
  c.CredentialBlobSize = (DWORD)strlen(key);
  c.CredentialBlob = (LPBYTE)key;
  c.Persist = CRED_PERSIST_LOCAL_MACHINE;
  Later *l = g_new0(Later, 1);
  *l = (Later){.put = cb, .ok = t && CredWriteW(&c, 0), .data = data};
  g_free(t);
  g_free(who);
  g_idle_add(later, l);
}

void od_keystore_clear(const char *id) {
  wchar_t *t = target(id);
  if (t) CredDeleteW(t, CRED_TYPE_GENERIC, 0);
  g_free(t);
}
#elif defined(__APPLE__)
static CFMutableDictionaryRef query(const char *id) {
  CFStringRef acc = id ? CFStringCreateWithCString(NULL, id, kCFStringEncodingUTF8) : NULL;
  if (!acc) return NULL;
  CFMutableDictionaryRef q = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
  CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
  CFDictionarySetValue(q, kSecAttrService, CFSTR("io.github.milord_x.Docs"));
  CFDictionarySetValue(q, kSecAttrAccount, acc);
  CFRelease(acc);
  return q;
}

gboolean od_keystore_lasts(void) { return TRUE; }

void od_keystore_lookup(const char *id, OdKeyGot cb, gpointer data) {
  CFMutableDictionaryRef q = query(id);
  CFTypeRef got = NULL;
  char *key = NULL;
  if (q) {
    CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
    CFDictionarySetValue(q, kSecMatchLimit, kSecMatchLimitOne);
    if (SecItemCopyMatching(q, &got) == errSecSuccess && got && CFGetTypeID(got) == CFDataGetTypeID())
      key = g_strndup((const char *)CFDataGetBytePtr(got), (gsize)CFDataGetLength(got));
    if (got) CFRelease(got);
    CFRelease(q);
  }
  Later *l = g_new0(Later, 1);
  *l = (Later){.got = cb, .key = key, .data = data};
  g_idle_add(later, l);
}

void od_keystore_store(const char *id, const char *label, const char *key, OdKeyPut cb, gpointer data) {
  CFMutableDictionaryRef q = query(id);
  gboolean ok = FALSE;
  if (q && key) {
    SecItemDelete(q);
    CFDataRef v = CFDataCreate(NULL, (const UInt8 *)key, (CFIndex)strlen(key));
    CFStringRef l = CFStringCreateWithCString(NULL, label ? label : "Docs", kCFStringEncodingUTF8);
    CFDictionarySetValue(q, kSecValueData, v);
    if (l) CFDictionarySetValue(q, kSecAttrLabel, l);
    ok = SecItemAdd(q, NULL) == errSecSuccess;
    if (l) CFRelease(l);
    CFRelease(v);
  }
  if (q) CFRelease(q);
  Later *l = g_new0(Later, 1);
  *l = (Later){.put = cb, .ok = ok, .data = data};
  g_idle_add(later, l);
}

void od_keystore_clear(const char *id) {
  CFMutableDictionaryRef q = query(id);
  if (q) { SecItemDelete(q); CFRelease(q); }
}
#else
gboolean od_keystore_lasts(void) { return FALSE; }
void od_keystore_lookup(const char *id, OdKeyGot cb, gpointer data) {
  Later *l = g_new0(Later, 1);
  *l = (Later){.got = cb, .data = data};
  g_idle_add(later, l);
}
void od_keystore_store(const char *id, const char *label, const char *key, OdKeyPut cb, gpointer data) {
  Later *l = g_new0(Later, 1);
  *l = (Later){.put = cb, .ok = FALSE, .data = data};
  g_idle_add(later, l);
}
void od_keystore_clear(const char *id) {}
#endif
#endif
