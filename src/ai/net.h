#pragma once
#include "ai/service.h"

typedef enum { OD_USER, OD_ASSISTANT, OD_TOOL } OdRole;
typedef struct { char *id, *name, *args; } OdToolCall;
typedef struct {
  OdRole role;
  char *text;
  char *thinking;
  GPtrArray *calls;
  char *call_id, *name;
  gboolean failed;
  JsonNode *raw;
  char *raw_for;
} OdMsg;
OdMsg *od_msg_new(OdRole role, const char *text);
void   od_msg_free(gpointer msg);
void   od_msg_add_call(OdMsg *m, const char *id, const char *name, const char *args);

typedef struct { const char *name, *description, *schema; } OdToolDef;

typedef enum { OD_FAIL_NONE, OD_FAIL_CANCELLED, OD_FAIL_NETWORK, OD_FAIL_TLS, OD_FAIL_AUTH, OD_FAIL_LIMIT, OD_FAIL_CONTEXT, OD_FAIL_NO_TOOLS, OD_FAIL_OTHER } OdFail;
typedef struct {
  OdMsg *msg;
  OdFail fail;
  char *error;
  char *cert;
  int in_tokens, out_tokens;
  gboolean cut;
} OdReply;

typedef struct {
  void (*text)(const char *delta, gpointer data);
  void (*think)(const char *delta, gpointer data);
  void (*done)(OdReply *reply, gpointer data);
} OdCallOps;

typedef struct OdCall OdCall;
OdCall *od_call_start(OdService *s, const char *system, GPtrArray *msgs, const OdToolDef *tools, int n_tools,
                      int max_tokens, const OdCallOps *ops, gpointer data);
void    od_call_cancel(OdCall *c);
int     od_service_context(OdService *s);

typedef void (*OdDoneCb)(const char *error, OdFail fail, const char *cert, gpointer data);
void od_fetch_models(OdService *s, GCancellable *cancel, OdDoneCb cb, gpointer data);
typedef void (*OdProbeCb)(const char *preset, const char *url, gboolean needs_key, const char *error, gpointer data);
void od_probe(const char *url, GCancellable *cancel, OdProbeCb cb, gpointer data);
void od_probe_local(GCancellable *cancel, OdProbeCb cb, gpointer data);

typedef void (*OdGetCb)(GBytes *body, const char *type, int status, gpointer data);
void od_http_get(const char *url, gsize max, GCancellable *cancel, OdGetCb cb, gpointer data);

gboolean od_net_offline(void);
gboolean od_net_portal(void);
