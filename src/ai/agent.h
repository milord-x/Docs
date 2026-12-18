#pragma once
#include "ai/aidoc.h"
#include "ai/cli.h"
#include "ai/folder.h"

typedef struct OdAgent OdAgent;

typedef struct {
  OdDoc *(*doc)(gpointer data);
  void (*create)(const char *ext, gpointer data);
  gboolean (*point)(const char *control, gpointer data);
  char *(*controls)(gpointer data);
  char *(*rows)(gpointer data);
  OdFolder *(*folder)(gpointer data);
  void (*open)(const char *path, gpointer data);

  void (*round)(gpointer data);
  void (*text)(const char *all, gpointer data);
  void (*think)(const char *delta, gpointer data);
  void (*step)(const char *icon, const char *text, const char *at, gpointer data);
  void (*step_end)(const char *result, gboolean failed, gpointer data);
  void (*step_text)(const char *text, gpointer data);
  void (*ask)(const char *summary, JsonArray *changes, gpointer data);
  void (*permit)(const char *title, const char *detail, gboolean can_always, gpointer data);
  void (*applied)(const char *summary, JsonArray *changes, gpointer data);
  void (*done)(const char *error, OdFail fail, const char *cert, gpointer data);
} OdAgentOps;

OdAgent *od_agent_new(const OdAgentOps *ops, gpointer data);
void     od_agent_free(OdAgent *a);
void     od_agent_send(OdAgent *a, const char *text, const char *selection);
void     od_agent_retry(OdAgent *a);
void     od_agent_stop(OdAgent *a);
gboolean od_agent_busy(OdAgent *a);
gboolean od_agent_waiting(OdAgent *a);
void     od_agent_decide(OdAgent *a, gboolean accept);
void     od_agent_permit(OdAgent *a, OdCliAnswer answer);
void     od_agent_clear(OdAgent *a);
void     od_agent_remember(OdAgent *a, gboolean user, const char *text);
void     od_agent_tokens(OdAgent *a, int *used, int *context);
