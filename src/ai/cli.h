#pragma once
#include "ai/net.h"

enum { OD_CLI_READ, OD_CLI_ASK, OD_CLI_FULL };

typedef struct OdCli OdCli;

typedef struct {
  void (*text)(const char *delta, gpointer data);
  void (*text_break)(gpointer data);
  void (*think)(const char *delta, gpointer data);
  void (*step)(const char *icon, const char *text, gpointer data);
  void (*step_end)(const char *result, gboolean failed, gpointer data);
  void (*ask)(const char *title, const char *detail, gboolean can_always, gpointer data);
  void (*tool)(const char *name, const char *args, gpointer data);
  void (*usage)(int used, int context, gpointer data);
  void (*done)(const char *error, OdFail fail, gpointer data);
} OdCliOps;

OdCli *od_cli_new(OdService *s, const char *folder, const char *rules, const OdToolDef *tools, int n_tools, const OdCliOps *ops, gpointer data);
void   od_cli_send(OdCli *c, const char *text);
gboolean od_cli_fresh(OdCli *c);
void   od_cli_stop(OdCli *c);
void   od_cli_free(OdCli *c);
void   od_cli_flush(void);
typedef enum { OD_CLI_NO, OD_CLI_YES, OD_CLI_ALWAYS } OdCliAnswer;
void   od_cli_answer(OdCli *c, OdCliAnswer a);
void   od_cli_result(OdCli *c, const char *text, gboolean failed);

typedef struct { int percent, minutes; gint64 resets, seen; } OdLimit;
gboolean od_cli_limit(OdService *s, OdLimit *out);
gboolean od_service_is_cli(OdService *s);
const char *od_cli_command(OdService *s);
char    *od_cli_find(const char *command);
char    *od_cli_signature(OdService *s, const char *folder);
char    *od_cli_folder(OdService *s, const char *path);
void     od_cli_probe(OdService *s, GCancellable *cancel, OdDoneCb cb, gpointer data);
int      od_mcp_bridge(const char *socket);

typedef struct OdMcp OdMcp;
typedef void (*OdMcpCall)(const char *name, const char *args, guint id, gpointer data);
OdMcp *od_mcp_new(const OdToolDef *tools, int n, OdMcpCall call, gpointer data, GError **e);
const char *od_mcp_path(OdMcp *m);
void   od_mcp_reply(OdMcp *m, guint id, const char *text, gboolean failed);
void   od_mcp_free(OdMcp *m);
