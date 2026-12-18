#pragma once
#include <gtk/gtk.h>
#include <json-glib/json-glib.h>
#include <libsoup/soup.h>

typedef enum { OD_PROTO_OPENAI, OD_PROTO_OLLAMA, OD_PROTO_ANTHROPIC, OD_PROTO_GEMINI,
               OD_PROTO_ACP, OD_PROTO_CODEX, OD_PROTO_CLAUDE  } OdProto;
typedef enum { OD_PLACE_DEVICE, OD_PLACE_LAN, OD_PLACE_INTERNET } OdPlace;
typedef enum { OD_THINK_AUTO, OD_THINK_OFF, OD_THINK_ON } OdThink;
typedef enum { OD_TOOLS_AUTO, OD_TOOLS_NATIVE, OD_TOOLS_TEXT } OdTools;

typedef struct {
  const char *id, *name, *logo;
  OdProto proto;
  const char *url;
  gboolean local;
  int port;
  const char *key_page;
  const char *context_hint;
} OdPreset;
const OdPreset *od_presets(int *n);
const OdPreset *od_preset(const char *id);
const OdPreset *od_preset_for_url(const char *url);

typedef struct {
  char *id, *name, *model;
  int context;
  int tools, vision, thinking;
} OdModel;
void od_model_free(gpointer model);

typedef struct OdService {
  char *id;
  char *name;
  char *preset;
  OdProto proto;
  char *url;
  char *model;
  char *key_header;
  char *headers;
  char *instructions;
  double temperature;
  int max_tokens;
  int context;
  int timeout;
  OdThink think;
  OdTools tools;
  gboolean insecure;
  char *cert;
  gboolean consent;
  gboolean has_key;
  GPtrArray *models;
  gboolean text_tools;
  char *agent, *effort;
  char *folder;
  int access;
  gboolean keep;
  gboolean others;
  GPtrArray *agents, *efforts;
  guint drop;
} OdService;

GPtrArray *od_services(void);
OdService *od_service_by_id(const char *id);
OdService *od_service_current(void);
void       od_service_set_current(OdService *s);
OdService *od_service_new(const char *preset);
void       od_service_add(OdService *s);
void       od_service_remove(OdService *s);
void       od_service_free(OdService *s);
OdService *od_service_copy(OdService *s);
void       od_services_save(void);
typedef void (*OdServicesCb)(gpointer data);
void       od_services_watch(GtkWidget *owner, OdServicesCb cb, gpointer data);
void       od_services_changed(void);
OdModel   *od_service_model(OdService *s);

typedef void (*OdKeyCb)(const char *key, const char *error_text, gpointer data);
void     od_service_get_key(OdService *s, OdKeyCb cb, gpointer data);
typedef void (*OdKeyStored)(gboolean stored, gpointer data);
void     od_service_set_key(OdService *s, const char *key, OdKeyStored cb, gpointer data);

OdPlace  od_place(const char *url);
gboolean od_place_exposed_key(OdService *s);
char    *od_url_host(const char *url);

typedef struct { char *url, *key, *model, *preset, *name; } OdPasted;
gboolean od_paste_parse(const char *text, OdPasted *out);
void     od_pasted_clear(OdPasted *p);

GtkWidget *od_service_logo_new(OdService *s, int size);
GtkWidget *od_logo_image_new(const char *logo, int size);
const char *od_model_logo(const char *model);
GtkWidget *od_model_logo_new(OdService *s, const char *model, int size);
void       od_service_logo_refresh(OdService *s);
void       od_service_logo_forget(OdService *s);
