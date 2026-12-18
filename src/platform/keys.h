#pragma once
#include <glib.h>

typedef void (*OdKeyGot)(char *key, GError *error, gpointer data);
typedef void (*OdKeyPut)(gboolean ok, gpointer data);

gboolean od_keystore_lasts(void);
void     od_keystore_lookup(const char *id, OdKeyGot cb, gpointer data);
void     od_keystore_store(const char *id, const char *label, const char *key, OdKeyPut cb, gpointer data);
void     od_keystore_clear(const char *id);
void     od_key_free(char *key);
