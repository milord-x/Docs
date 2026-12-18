#include "platform/platform.h"
#include "ai/cli.h"
#include "ai/aidoc.h"
#include "i18n.h"
#include <math.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <string.h>

typedef enum { R_INIT = 1, R_SESSION, R_OPTION, R_PROMPT, R_ACCOUNT, R_CONFIG, R_MODELS, R_IGNORE, R_LIMITS } Req;
typedef enum { ASK_ACP, ASK_CODEX, ASK_CODEX_OLD, ASK_CODEX_PERM, ASK_MCP } AskKind;
typedef struct { AskKind kind; JsonNode *id; guint call; char *title, *detail, *yes, *always, *no; JsonNode *input; gboolean can_always; } Ask;
typedef struct { char *name, *args; guint id; } Tool;

struct OdCli {
  OdService *s;
  char *folder, *rules;
  OdToolDef *all_tools;
  int n_tools;
  OdCliOps ops;
  gpointer data;
  GSubprocess *p;
  GDataInputStream *out;
  GCancellable *cancel;
  GQueue *outq;
  gboolean writing;
  GString *err;
  OdMcp *mcp;
  int next_id;
  GHashTable *reqs;
  char *session, *turn;
  gboolean ready, on, muted, used;
  int options;
  char *queued;
  GQueue *asks, *calls;
  gboolean asking, calling;
  char *step, *last_text;
  JsonNode *files;
  GHashTable *off;
  guint starting, stopping;
  OdService *target;
  OdDoneCb probed;
  gpointer probe_data;
};

static void start(OdCli *c);
static void begin(OdCli *c);
static void shut(OdCli *c);

static void ask_free(gpointer p) {
  Ask *a = p;
  if (a->id) json_node_unref(a->id);
  if (a->input) json_node_unref(a->input);
  g_free(a->title); g_free(a->detail); g_free(a->yes); g_free(a->always); g_free(a->no);
  g_free(a);
}
static void tool_free(gpointer p) { Tool *t = p; g_free(t->name); g_free(t->args); g_free(t); }

gboolean od_service_is_cli(OdService *s) { return s && s->proto >= OD_PROTO_ACP; }
const char *od_cli_command(OdService *s) { return s->url && g_str_has_prefix(s->url, "cli:") ? s->url + 4 : ""; }

static char *search_path(void) {
#ifdef G_OS_WIN32
  static const char *const more[] = {"AppData/Roaming/npm", ".local/bin", ".opencode/bin", ".bun/bin", ".cargo/bin", ".deno/bin", "scoop/shims", "AppData/Local/pnpm", "go/bin"};
  const char *old = g_getenv("PATH");
  GString *p = g_string_new(old ? old : "");
#else
  static const char *const more[] = {".local/bin", ".opencode/bin", ".npm-global/bin", ".bun/bin", ".cargo/bin", ".deno/bin", ".volta/bin", ".local/share/pnpm", ".local/share/mise/shims", ".asdf/shims", "go/bin", "bin"};
  const char *old = g_getenv("PATH");
  GString *p = g_string_new(old && *old ? old : "/usr/local/bin:/usr/bin:/bin");
#endif
  for (guint i = 0; i < G_N_ELEMENTS(more); i++) {
    char *d = g_build_filename(g_get_home_dir(), more[i], NULL);
    g_string_append_printf(p, "%s%s", G_SEARCHPATH_SEPARATOR_S, d);
    g_free(d);
  }
#ifndef G_OS_WIN32
  g_string_append(p, ":/usr/local/bin:/opt/homebrew/bin");
  char *nvm = g_build_filename(g_get_home_dir(), ".nvm", "versions", "node", NULL);
  GDir *d = g_dir_open(nvm, 0, NULL);
  for (const char *n; d && (n = g_dir_read_name(d));) g_string_append_printf(p, ":%s/%s/bin", nvm, n);
  if (d) g_dir_close(d);
  g_free(nvm);
#endif
  return g_string_free(p, FALSE);
}

char *od_cli_find(const char *command) {
  char **v = NULL, *r = NULL;
  if (!command || !g_shell_parse_argv(command, NULL, &v, NULL)) return NULL;
  if (strchr(v[0], '/')) {
    char *p = g_str_has_prefix(v[0], "~/") ? g_build_filename(g_get_home_dir(), v[0] + 2, NULL) : g_strdup(v[0]);
    if (g_path_is_absolute(p) && g_file_test(p, G_FILE_TEST_IS_EXECUTABLE) && !g_file_test(p, G_FILE_TEST_IS_DIR)) r = p; else g_free(p);
  } else {
    char *path = search_path(), **d = g_strsplit(path, ":", -1);
    for (int i = 0; d[i] && !r; i++) {
      if (!g_path_is_absolute(d[i])) continue;
      char *f = g_build_filename(d[i], v[0], NULL);
      if (g_file_test(f, G_FILE_TEST_IS_EXECUTABLE) && !g_file_test(f, G_FILE_TEST_IS_DIR)) r = f; else g_free(f);
    }
    g_strfreev(d); g_free(path);
  }
  g_strfreev(v);
  return r;
}

static char *own_folder(void) {
  char *d = g_build_filename(g_get_user_data_dir(), "docs", "agent", NULL);
  g_mkdir_with_parents(d, 0700);
  return d;
}

char *od_cli_folder(OdService *s, const char *path) {
  if (s->folder && *s->folder && g_file_test(s->folder, G_FILE_TEST_IS_DIR)) return g_strdup(s->folder);
  char *dir = path ? g_path_get_dirname(path) : NULL;
  if (!dir || !g_path_is_absolute(dir) || !g_file_test(dir, G_FILE_TEST_IS_DIR)) { g_free(dir); return own_folder(); }
  static const char *const marks[] = {".git", ".hg", ".svn", "AGENTS.md", "CLAUDE.md", "opencode.json", "package.json", "pyproject.toml", "Cargo.toml", "go.mod", "meson.build", "CMakeLists.txt", "pubspec.yaml", "composer.json"};
  const char *home = g_get_home_dir();
  char *best = NULL, *at = g_strdup(dir);
  while (strcmp(at, home) && strcmp(at, "/")) {
    gboolean stop = FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(marks); i++) {
      char *f = g_build_filename(at, marks[i], NULL);
      if ((i < 3 || !best) && g_file_test(f, G_FILE_TEST_EXISTS)) { g_free(best); best = g_strdup(at); stop = i < 3; }
      g_free(f);
      if (stop) break;
    }
    if (stop) break;
    char *up = g_path_get_dirname(at);
    g_free(at);
    at = up;
  }
  g_free(at);
  if (best) { g_free(dir); return best; }
  if (!strcmp(dir, home) || !strcmp(dir, "/")) { g_free(dir); return own_folder(); }
  return dir;
}

char *od_cli_signature(OdService *s, const char *folder) {
  return g_strdup_printf("%s|%s|%s|%s|%s|%d|%d|%d|%s|%s", s->id, s->url, s->model ? s->model : "", s->agent ? s->agent : "", s->effort ? s->effort : "", s->access, s->keep, s->others,
                         s->instructions ? s->instructions : "", folder);
}

static const char *set(const char *v) { return v && *v && strcmp(v, "default") ? v : NULL; }

static void pump(OdCli *c);
static void written(GObject *o, GAsyncResult *r, gpointer data) {
  gsize n;
  GError *e = NULL;
  gboolean ok = g_output_stream_write_all_finish(G_OUTPUT_STREAM(o), r, &n, &e);
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(e); return; }
  g_clear_error(&e);
  OdCli *c = data;
  c->writing = FALSE;
  g_bytes_unref(g_queue_pop_head(c->outq));
  if (ok) pump(c);
}
static void pump(OdCli *c) {
  GBytes *b = g_queue_peek_head(c->outq);
  if (!b || c->writing || !c->p) return;
  gsize n;
  const void *d = g_bytes_get_data(b, &n);
  c->writing = TRUE;
  g_output_stream_write_all_async(g_subprocess_get_stdin_pipe(c->p), d, n, G_PRIORITY_DEFAULT, c->cancel, written, c);
}

static void put(OdCli *c, JsonObject *o) {
  if (c->s->proto == OD_PROTO_ACP) json_object_set_string_member(o, "jsonrpc", "2.0");
  JsonNode *n = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(n, o);
  char *t = json_to_string(n, FALSE), *l = g_strconcat(t, "\n", NULL);
  json_node_unref(n);
  if (g_getenv("OD_CLI_LOG")) g_printerr("> %.600s\n", t);
  g_free(t);
  g_queue_push_tail(c->outq, g_bytes_new_take(l, strlen(l)));
  pump(c);
}

static void call(OdCli *c, Req kind, const char *method, JsonObject *params) {
  JsonObject *o = json_object_new();
  int id = ++c->next_id;
  g_hash_table_insert(c->reqs, GINT_TO_POINTER(id), GINT_TO_POINTER(kind));
  json_object_set_int_member(o, "id", id);
  json_object_set_string_member(o, "method", method);
  json_object_set_object_member(o, "params", params ? params : json_object_new());
  put(c, o);
}

static void notify(OdCli *c, const char *method, JsonObject *params) {
  JsonObject *o = json_object_new();
  json_object_set_string_member(o, "method", method);
  if (params) json_object_set_object_member(o, "params", params);
  put(c, o);
}

static void answer(OdCli *c, JsonNode *id, JsonObject *result) {
  JsonObject *o = json_object_new();
  json_object_set_member(o, "id", json_node_copy(id));
  json_object_set_object_member(o, "result", result);
  put(c, o);
}

static void refuse(OdCli *c, JsonNode *id) {
  JsonObject *o = json_object_new(), *e = json_object_new();
  json_object_set_member(o, "id", json_node_copy(id));
  json_object_set_int_member(e, "code", -32601);
  json_object_set_string_member(e, "message", "Not supported by Docs");
  json_object_set_object_member(o, "error", e);
  put(c, o);
}

static void step_end(OdCli *c, const char *id, const char *res, gboolean failed) {
  if (!c->step || (id && strcmp(id, c->step))) return;
  g_clear_pointer(&c->step, g_free);
  if (!c->muted) c->ops.step_end(res, failed, c->data);
}

static void step(OdCli *c, const char *id, const char *icon, const char *text) {
  if (c->muted || !g_strcmp0(id, c->step)) return;
  step_end(c, NULL, NULL, FALSE);
  c->step = g_strdup(id);
  c->ops.step(icon, text, c->data);
}

static void drop_waiting(OdCli *c) {
  g_queue_clear_full(c->asks, ask_free);
  for (Tool *t; (t = g_queue_pop_head(c->calls)); tool_free(t)) if (c->mcp) od_mcp_reply(c->mcp, t->id, "Stopped by the user.", TRUE);
  c->asking = c->calling = FALSE;
}

static void turn_over(OdCli *c, const char *error, OdFail fail) {
  if (c->target) {
    OdDoneCb cb = c->probed;
    gpointer d = c->probe_data;
    if (!error) {
      OdService *t = c->target;
      GPtrArray **from[] = {&c->s->models, &c->s->agents, &c->s->efforts}, **to[] = {&t->models, &t->agents, &t->efforts};
      for (int i = 0; i < 3; i++) { g_ptr_array_unref(*to[i]); *to[i] = g_ptr_array_ref(*from[i]); }
    }
    c->target = NULL;
    char *e = g_strdup(error);
    cb(e, fail, NULL, d);
    g_free(e);
    od_cli_free(c);
    return;
  }
  gboolean was = c->on || c->queued, muted = c->muted;
  step_end(c, NULL, NULL, FALSE);
  if (c->stopping) { g_source_remove(c->stopping); c->stopping = 0; }
  c->on = c->muted = FALSE;
  g_clear_pointer(&c->last_text, g_free);
  drop_waiting(c);
  if (muted) { if (c->queued) { if (c->p && c->ready) begin(c); else start(c); } return; }
  g_clear_pointer(&c->queued, g_free);
  if (was) { char *e = g_strdup(error); c->ops.done(e, fail, c->data); g_free(e); }
}

static void lost(OdCli *c, const char *error, OdFail fail) { shut(c); turn_over(c, error, fail); }

static char *login_text(OdCli *c) {
  const OdPreset *p = od_preset(c->s->preset);
  return g_strdup_printf(_("Сначала войдите в %s: выполните в терминале команду «%s»."), c->s->name, p && p->key_page ? p->key_page : od_cli_command(c->s));
}

static void ended(OdCli *c) {
  char *t = g_utf8_make_valid(c->err->str, -1), *m;
  g_strstrip(t);
  char *last = strrchr(t, '\n');
  const char *why = last ? last + 1 : t;
  if (strcasestr(t, "log in") || strcasestr(t, "login") || strcasestr(t, "logged")) m = login_text(c);
  else m = *why ? g_strdup_printf(_("%s неожиданно завершился: %.300s"), c->s->name, why) : g_strdup_printf(_("%s неожиданно завершился"), c->s->name);
  g_free(t);
  lost(c, m, OD_FAIL_OTHER);
  g_free(m);
}

static void next_ask(OdCli *c) {
  Ask *a = g_queue_peek_head(c->asks);
  if (!a || c->asking) return;
  c->asking = TRUE;
  c->ops.ask(a->title, a->detail ? a->detail : "", a->can_always, c->data);
}

static void next_tool(OdCli *c) {
  Tool *t = g_queue_peek_head(c->calls);
  if (!t || c->calling) return;
  c->calling = TRUE;
  step_end(c, NULL, NULL, FALSE);
  c->ops.tool(t->name, t->args, c->data);
}

void od_cli_result(OdCli *c, const char *text, gboolean failed) {
  Tool *t = g_queue_pop_head(c->calls);
  c->calling = FALSE;
  if (!t) return;
  if (c->mcp) od_mcp_reply(c->mcp, t->id, text, failed);
  tool_free(t);
  next_tool(c);
}

static const char *what(const char *kind) {
  return !strcmp(kind, "execute") ? _("%s хочет выполнить команду") : !strcmp(kind, "edit") || !strcmp(kind, "delete") || !strcmp(kind, "move") ? _("%s хочет изменить файлы")
       : !strcmp(kind, "fetch") ? _("%s хочет выйти в интернет") : !strcmp(kind, "read") || !strcmp(kind, "search") ? _("%s хочет прочитать файлы") : _("%s хочет использовать инструмент");
}

static char *titled(OdCli *c, const char *kind) {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wformat-nonliteral"
  return g_strdup_printf(what(kind), c->s->name);
#pragma GCC diagnostic pop
}

static void respond(OdCli *c, Ask *a, OdCliAnswer r) {
  JsonObject *o = json_object_new();
  if (a->kind == ASK_ACP) {
    const char *id = r == OD_CLI_ALWAYS && a->always ? a->always : r != OD_CLI_NO ? a->yes : a->no;
    JsonObject *x = json_object_new();
    json_object_set_string_member(x, "outcome", id ? "selected" : "cancelled");
    if (id) json_object_set_string_member(x, "optionId", id);
    json_object_set_object_member(o, "outcome", x);
    answer(c, a->id, o);
  } else if (a->kind == ASK_CODEX) {
    json_object_set_string_member(o, "decision", r == OD_CLI_ALWAYS ? "acceptForSession" : r == OD_CLI_YES ? "accept" : "decline");
    answer(c, a->id, o);
  } else if (a->kind == ASK_CODEX_OLD) {
    json_object_set_string_member(o, "decision", r == OD_CLI_ALWAYS ? "approved_for_session" : r == OD_CLI_YES ? "approved" : "denied");
    answer(c, a->id, o);
  } else if (a->kind == ASK_CODEX_PERM) {
    if (r != OD_CLI_NO && a->input) json_object_set_member(o, "permissions", json_node_copy(a->input)); else json_object_set_object_member(o, "permissions", json_object_new());
    json_object_set_string_member(o, "scope", r == OD_CLI_ALWAYS ? "session" : "turn");
    answer(c, a->id, o);
  } else {
    json_object_set_string_member(o, "behavior", r != OD_CLI_NO ? "allow" : "deny");
    if (r != OD_CLI_NO && a->input) json_object_set_member(o, "updatedInput", json_node_copy(a->input));
    if (r == OD_CLI_NO) json_object_set_string_member(o, "message", "The user declined this. Do not repeat it.");
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(n, o);
    char *t = json_to_string(n, FALSE);
    if (c->mcp) od_mcp_reply(c->mcp, a->call, t, FALSE);
    g_free(t);
    json_node_unref(n);
  }
  ask_free(a);
}

void od_cli_answer(OdCli *c, OdCliAnswer r) {
  Ask *a = g_queue_pop_head(c->asks);
  c->asking = FALSE;
  if (!a) return;
  respond(c, a, r);
  next_ask(c);
}

static char *path_shown(OdCli *c, const char *p) {
  gsize n = strlen(c->folder);
  if (!strncmp(p, c->folder, n) && p[n] == '/') return g_strdup(p + n + 1);
  const char *home = g_get_home_dir();
  return g_str_has_prefix(p, home) ? g_strconcat("~", p + strlen(home), NULL) : g_strdup(p);
}

static char *object_of(OdCli *c, JsonObject *in) {
  static const char *const keys[] = {"command", "cmd", "filePath", "file_path", "path", "notebook_path", "url", "query", "pattern", "description"};
  for (guint i = 0; in && i < G_N_ELEMENTS(keys); i++) {
    const char *v = od_js_str(in, keys[i], NULL);
    if (v && *v) return i >= 2 && i <= 5 ? path_shown(c, v) : g_strdup(v);
    JsonArray *l = i < 2 ? od_js_arr(in, keys[i]) : NULL;
    if (!l) continue;
    GString *s = g_string_new(NULL);
    for (guint k = 0; k < json_array_get_length(l); k++) if (JSON_NODE_HOLDS_VALUE(json_array_get_element(l, k))) g_string_append_printf(s, "%s%s", k ? " " : "", json_array_get_string_element(l, k) ? json_array_get_string_element(l, k) : "");
    return g_string_free(s, FALSE);
  }
  return NULL;
}

static char *one_line(const char *s, int max) {
  char *t = g_utf8_make_valid(s ? s : "", -1);
  g_strdelimit(t, "\r\n\t", ' ');
  g_strstrip(t);
  if (g_utf8_strlen(t, -1) <= max) return t;
  char *u = g_utf8_substring(t, 0, max), *r = g_strconcat(u, "…", NULL);
  g_free(t); g_free(u);
  return r;
}

static void show_step(OdCli *c, const char *id, const char *kind, const char *object) {
  static const struct { const char *kind, *icon, *text; } k[] = {
    {"read", "eye", N_("Читает файлы")}, {"edit", "pencil", N_("Правит файлы")}, {"delete", "trash", N_("Удаляет файлы")}, {"move", "arrow-right", N_("Переносит файлы")},
    {"search", "search", N_("Ищет в проекте")}, {"execute", "code", N_("Выполняет команду")}, {"fetch", "world", N_("Смотрит в интернете")}, {"think", "brain", N_("Обдумывает")}};
  const char *icon = "tools", *text = _("Использует инструмент");
  for (guint i = 0; i < G_N_ELEMENTS(k); i++) if (!strcmp(k[i].kind, kind)) { icon = k[i].icon; text = _(k[i].text); }
  char *o = one_line(object, 90), *t = *o ? g_strdup_printf("%s: %s", text, o) : g_strdup(text);
  step(c, id, icon, t);
  g_free(o); g_free(t);
}

static void mcp_call(const char *name, const char *args, guint id, gpointer data) {
  OdCli *c = data;
  if (!c->on || c->muted) { od_mcp_reply(c->mcp, id, "The user is not waiting for this any more.", TRUE); return; }
  if (!strcmp(name, "approve") && c->s->proto == OD_PROTO_CLAUDE) {
    JsonNode *n = json_from_string(args, NULL);
    JsonObject *o = n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL, *in = od_js_obj(o, "input");
    const char *tool = od_js_str(o, "tool_name", "");
    const char *kind = !strcmp(tool, "Bash") ? "execute" : strstr(tool, "Edit") || !strcmp(tool, "Write") ? "edit" : g_str_has_prefix(tool, "Web") ? "fetch" : !strcmp(tool, "Read") ? "read" : "other";
    Ask *a = g_new0(Ask, 1);
    char *obj = object_of(c, in);
    *a = (Ask){.kind = ASK_MCP, .call = id, .title = titled(c, kind), .detail = !strcmp(kind, "other") && !obj ? g_strdup(tool) : g_strdup(obj ? obj : tool), .input = in ? json_node_copy(json_object_get_member(o, "input")) : NULL};
    g_free(obj);
    if (n) json_node_unref(n);
    g_queue_push_tail(c->asks, a);
    next_ask(c);
    return;
  }
  Tool *t = g_new0(Tool, 1);
  *t = (Tool){g_strdup(name), g_strdup(args), id};
  g_queue_push_tail(c->calls, t);
  next_tool(c);
}

static void add_text(OdCli *c, const char *id, const char *t) {
  if (c->muted || !t || !*t) return;
  step_end(c, NULL, NULL, FALSE);
  if (id && c->last_text && strcmp(id, c->last_text)) c->ops.text_break(c->data);
  if (id && g_strcmp0(id, c->last_text)) { g_free(c->last_text); c->last_text = g_strdup(id); }
  c->ops.text(t, c->data);
}

static void add_item(GPtrArray *l, const char *id, const char *name) {
  if (!id || !*id) return;
  for (guint i = 0; i < l->len; i++) if (!strcmp(((OdModel *)l->pdata[i])->id, id)) return;
  OdModel *m = g_new0(OdModel, 1);
  m->id = g_strdup(id);
  m->name = name && strcmp(name, id) ? g_strdup(name) : NULL;
  m->tools = m->vision = m->thinking = -1;
  g_ptr_array_add(l, m);
}
static void clear_lists(OdService *s) {
  g_ptr_array_set_size(s->models, 0); g_ptr_array_set_size(s->agents, 0); g_ptr_array_set_size(s->efforts, 0);
  add_item(s->models, "default", _("По умолчанию"));
}

static gboolean has_item(GPtrArray *l, const char *id) {
  for (guint i = 0; i < l->len; i++) if (!g_strcmp0(((OdModel *)l->pdata[i])->id, id)) return TRUE;
  return FALSE;
}

static void is_ready(OdCli *c) {
  if (c->starting) { g_source_remove(c->starting); c->starting = 0; }
  c->ready = TRUE;
  if (c->target) { turn_over(c, NULL, OD_FAIL_NONE); return; }
  if (c->queued && !c->on) begin(c);
}

static void acp_options(OdCli *c, JsonObject *r) {
  JsonArray *l = od_js_arr(r, "configOptions");
  for (guint i = 0; l && i < json_array_get_length(l); i++) {
    JsonObject *o = od_js_at(l, i);
    const char *cat = od_js_str(o, "category", od_js_str(o, "id", ""));
    GPtrArray *to = !strcmp(cat, "model") ? c->s->models : !strcmp(cat, "mode") ? c->s->agents : !strcmp(cat, "thought_level") ? c->s->efforts : NULL;
    JsonArray *v = od_js_arr(o, "options");
    for (guint k = 0; to && v && k < json_array_get_length(v); k++) {
      JsonObject *x = od_js_at(v, k);
      JsonArray *group = od_js_arr(x, "options");
      for (guint q = 0; group && q < json_array_get_length(group); q++) add_item(to, od_js_str(od_js_at(group, q), "value", NULL), od_js_str(od_js_at(group, q), "name", NULL));
      if (!group) add_item(to, od_js_str(x, "value", NULL), od_js_str(x, "name", NULL));
    }
  }
  JsonArray *m = od_js_arr(od_js_obj(r, "models"), "availableModels"), *a = od_js_arr(od_js_obj(r, "modes"), "availableModes");
  for (guint i = 0; m && i < json_array_get_length(m); i++) add_item(c->s->models, od_js_str(od_js_at(m, i), "modelId", NULL), od_js_str(od_js_at(m, i), "name", NULL));
  for (guint i = 0; a && i < json_array_get_length(a); i++) add_item(c->s->agents, od_js_str(od_js_at(a, i), "id", NULL), od_js_str(od_js_at(a, i), "name", NULL));
}

static void acp_choose(OdCli *c, JsonObject *r, const char *category, const char *value, const char *old_method, const char *old_key, GPtrArray *known) {
  if (!set(value) || !has_item(known, value)) return;
  JsonArray *l = od_js_arr(r, "configOptions");
  JsonObject *p = json_object_new();
  json_object_set_string_member(p, "sessionId", c->session);
  for (guint i = 0; l && i < json_array_get_length(l); i++) {
    JsonObject *o = od_js_at(l, i);
    if (strcmp(od_js_str(o, "category", od_js_str(o, "id", "")), category)) continue;
    if (!strcmp(od_js_str(o, "currentValue", ""), value)) { json_object_unref(p); return; }
    json_object_set_string_member(p, "configId", od_js_str(o, "id", category));
    json_object_set_string_member(p, "value", value);
    c->options++;
    call(c, R_OPTION, "session/set_config_option", p);
    return;
  }
  if (!old_method) { json_object_unref(p); return; }
  json_object_set_string_member(p, old_key, value);
  c->options++;
  call(c, R_OPTION, old_method, p);
}

static char *self_path(void) {
  char *p = od_self_exe();
  if (p && g_file_test(p, G_FILE_TEST_IS_EXECUTABLE)) return p;
  g_free(p);
  return g_file_test(OD_BIN_PATH, G_FILE_TEST_IS_EXECUTABLE) ? g_strdup(OD_BIN_PATH) : NULL;
}

static JsonArray *strings(const char *first, ...) {
  JsonArray *a = json_array_new();
  va_list v;
  va_start(v, first);
  for (const char *s = first; s; s = va_arg(v, const char *)) json_array_add_string_element(a, s);
  va_end(v);
  return a;
}

static void acp_session(OdCli *c) {
  JsonObject *p = json_object_new();
  JsonArray *servers = json_array_new();
  if (c->mcp && strcmp(c->s->preset, "opencode")) {
    JsonObject *d = json_object_new();
    char *self = self_path();
    json_object_set_string_member(d, "name", "docs");
    json_object_set_string_member(d, "command", self ? self : OD_BIN_PATH);
    json_object_set_array_member(d, "args", strings("--mcp-bridge", od_mcp_path(c->mcp), NULL));
    json_object_set_array_member(d, "env", json_array_new());
    json_array_add_object_element(servers, d);
    g_free(self);
  }
  json_object_set_string_member(p, "cwd", c->folder);
  json_object_set_array_member(p, "mcpServers", servers);
  call(c, R_SESSION, "session/new", p);
}

static void acp_ask(OdCli *c, JsonNode *id, JsonObject *p) {
  JsonObject *t = od_js_obj(p, "toolCall");
  JsonArray *l = od_js_arr(p, "options");
  const char *kind = od_js_str(t, "kind", "other");
  Ask *a = g_new0(Ask, 1);
  a->kind = ASK_ACP;
  a->id = json_node_copy(id);
  for (guint i = 0; l && i < json_array_get_length(l); i++) {
    JsonObject *o = od_js_at(l, i);
    const char *k = od_js_str(o, "kind", ""), *oid = od_js_str(o, "optionId", NULL);
    char **to = !strcmp(k, "allow_once") ? &a->yes : !strcmp(k, "allow_always") ? &a->always : !strcmp(k, "reject_once") ? &a->no : NULL;
    if (to && !*to) *to = g_strdup(oid);
  }
  a->can_always = a->always && a->yes;
  if (!a->yes) a->yes = g_strdup(a->always);
  a->title = titled(c, kind);
  char *o = object_of(c, od_js_obj(t, "rawInput"));
  const char *title = od_js_str(t, "title", "");
  a->detail = o && *title && strcmp(title, o) && strcmp(kind, "execute") ? g_strdup_printf("%s\n%s", title, o) : g_strdup(o ? o : title);
  g_free(o);
  g_queue_push_tail(c->asks, a);
  if (strcmp(c->s->preset, "opencode") && c->s->access != OD_CLI_ASK && !c->asking) {
    c->asking = TRUE;
    od_cli_answer(c, c->s->access == OD_CLI_FULL ? OD_CLI_YES : OD_CLI_NO);
    return;
  }
  next_ask(c);
}

static gboolean own_tool(const char *name, JsonObject *in) {
  const char *code = od_js_str(in, "code", "");
  return g_str_has_prefix(name, "docs_") || g_str_has_prefix(name, "docs.") || strstr(name, "mcp__docs__") || strstr(name, "(docs MCP") || strstr(code, "tools.docs.");
}

static void acp_update(OdCli *c, JsonObject *u) {
  const char *t = od_js_str(u, "sessionUpdate", "");
  if (c->muted) return;
  if (!strcmp(t, "agent_message_chunk")) add_text(c, od_js_str(u, "messageId", NULL), od_js_str(od_js_obj(u, "content"), "text", NULL));
  else if (!strcmp(t, "agent_thought_chunk")) { const char *x = od_js_str(od_js_obj(u, "content"), "text", NULL); if (x && *x) { step_end(c, NULL, NULL, FALSE); c->ops.think(x, c->data); } }
  else if (!strcmp(t, "usage_update")) c->ops.usage(od_js_int(u, "used", 0), od_js_int(u, "size", 0), c->data);
  else if (!strcmp(t, "tool_call") || !strcmp(t, "tool_call_update")) {
    const char *id = od_js_str(u, "toolCallId", ""), *st = od_js_str(u, "status", "pending");
    JsonObject *in = od_js_obj(u, "rawInput");
    const char *title = od_js_str(u, "title", ""), *name = od_js_str(u, "name", title);
    if (!strcmp(st, "completed") || !strcmp(st, "failed")) { step_end(c, id, NULL, !strcmp(st, "failed")); return; }
    if (own_tool(name, in) || own_tool(title, in)) return;
    if (strcmp(st, "in_progress") && strcmp(c->s->preset, "opencode") == 0) return;
    char *o = object_of(c, in);
    show_step(c, id, od_js_str(u, "kind", "other"), o ? o : title);
    g_free(o);
  }
}

static void acp_message(OdCli *c, JsonObject *o, const char *method, JsonNode *id) {
  JsonObject *p = od_js_obj(o, "params");
  if (!strcmp(method, "session/update")) { if (c->on && !g_strcmp0(od_js_str(p, "sessionId", NULL), c->session)) acp_update(c, od_js_obj(p, "update")); }
  else if (!strcmp(method, "session/request_permission") && id) {
    if (c->on && !c->muted) { acp_ask(c, id, p); return; }
    JsonObject *r = json_object_new(), *x = json_object_new();
    json_object_set_string_member(x, "outcome", "cancelled");
    json_object_set_object_member(r, "outcome", x);
    answer(c, id, r);
  } else if (id) refuse(c, id);
}

static GHashTable *limits;

static void limits_load(void) {
  if (limits) return;
  limits = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  char *all = od_setting_string("ai_limits", ""), **l = g_strsplit(all, "\n", 32);
  for (int i = 0; l[i]; i++) {
    char **f = g_strsplit(l[i], "\t", 5);
    if (g_strv_length(f) == 5 && od_service_by_id(f[0])) {
      OdLimit *x = g_new0(OdLimit, 1);
      x->percent = CLAMP((int)g_ascii_strtoll(f[1], NULL, 10), 0, 100);
      x->minutes = (int)g_ascii_strtoll(f[2], NULL, 10);
      x->resets = g_ascii_strtoll(f[3], NULL, 10);
      x->seen = g_ascii_strtoll(f[4], NULL, 10);
      g_hash_table_replace(limits, g_strdup(f[0]), x);
    }
    g_strfreev(f);
  }
  g_strfreev(l); g_free(all);
}

static void limit_put(OdCli *c, double percent, int minutes, gint64 resets) {
  if (!c->s->id || percent < 0) return;
  limits_load();
  OdLimit *x = g_new0(OdLimit, 1);
  x->percent = (int)CLAMP(lround(percent), 0, 100);
  x->minutes = MAX(minutes, 0);
  x->resets = resets > 0 ? resets : 0;
  x->seen = g_get_real_time() / G_USEC_PER_SEC;
  g_hash_table_replace(limits, g_strdup(c->s->id), x);
  GString *o = g_string_new(NULL);
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, limits);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    OdLimit *y = v;
    g_string_append_printf(o, "%s%s\t%d\t%d\t%" G_GINT64_FORMAT "\t%" G_GINT64_FORMAT, o->len ? "\n" : "", (char *)k, y->percent, y->minutes, y->resets, y->seen);
  }
  od_setting_set_string("ai_limits", o->str);
  g_string_free(o, TRUE);
}

gboolean od_cli_limit(OdService *s, OdLimit *out) {
  if (!s || !s->id || !od_service_is_cli(s)) return FALSE;
  limits_load();
  OdLimit *x = g_hash_table_lookup(limits, s->id);
  if (!x) return FALSE;
  *out = *x;
  if (out->resets && g_get_real_time() / G_USEC_PER_SEC >= out->resets) { out->percent = 0; out->resets = 0; }
  return TRUE;
}

static void codex_limits(OdCli *c, JsonObject *r) {
  JsonObject *w[2] = {od_js_obj(r, "primary"), od_js_obj(r, "secondary")}, *best = NULL;
  int bm = 0;
  for (int i = 0; i < 2; i++) {
    if (!w[i] || !json_object_has_member(w[i], "usedPercent")) continue;
    int m = (int)od_js_int(w[i], "windowDurationMins", 0);
    if (!best || m == 300 || (bm != 300 && m && (m < bm || !bm))) { best = w[i]; bm = m; }
  }
  if (best) limit_put(c, od_js_int(best, "usedPercent", 0), bm, od_js_int(best, "resetsAt", 0));
}

static void codex_thread(OdCli *c) {
  JsonObject *p = json_object_new(), *cfg = json_object_new();
  json_object_set_string_member(p, "cwd", c->folder);
  json_object_set_string_member(p, "sandbox", c->s->access == OD_CLI_FULL ? "workspace-write" : "read-only");
  json_object_set_string_member(p, "approvalPolicy", c->s->access == OD_CLI_READ ? "never" : "on-request");
  json_object_set_string_member(p, "approvalsReviewer", "user");
  json_object_set_boolean_member(p, "ephemeral", !c->s->keep);
  if (set(c->s->model)) json_object_set_string_member(p, "model", c->s->model);
  if (c->rules) json_object_set_string_member(p, "developerInstructions", c->rules);
  if (c->mcp) {
    JsonObject *d = json_object_new();
    char *self = self_path();
    json_object_set_string_member(d, "command", self ? self : OD_BIN_PATH);
    json_object_set_array_member(d, "args", strings("--mcp-bridge", od_mcp_path(c->mcp), NULL));
    json_object_set_int_member(d, "tool_timeout_sec", 86400);
    json_object_set_string_member(d, "default_tools_approval_mode", "approve");
    json_object_set_object_member(cfg, "mcp_servers.docs", d);
    g_free(self);
  }
  if (!c->s->others) {
    GHashTableIter it;
    gpointer k;
    g_hash_table_iter_init(&it, c->off);
    while (g_hash_table_iter_next(&it, &k, NULL)) json_object_set_boolean_member(cfg, k, FALSE);
    json_object_set_boolean_member(cfg, "features.apps", FALSE);
    json_object_set_boolean_member(cfg, "features.plugins", FALSE);
  }
  json_object_set_object_member(p, "config", cfg);
  call(c, R_SESSION, "thread/start", p);
}

static void codex_config(OdCli *c, JsonObject *cfg) {
  JsonObject *o = od_js_obj(cfg, "mcp_servers");
  GList *names = o ? json_object_get_members(o) : NULL;
  for (GList *l = names; l; l = l->next) {
    const char *n = l->data;
    if (!strpbrk(n, "\"\\\n")) g_hash_table_add(c->off, g_strdup_printf(strpbrk(n, ". ") ? "mcp_servers.\"%s\".enabled" : "mcp_servers.%s.enabled", n));
  }
  g_list_free(names);
}

static void codex_item(OdCli *c, JsonObject *i, gboolean done) {
  const char *t = od_js_str(i, "type", ""), *id = od_js_str(i, "id", ""), *st = od_js_str(i, "status", "");
  if (done && strcmp(t, "agentMessage")) { step_end(c, id, NULL, !strcmp(st, "failed")); return; }
  if (done) return;
  if (!strcmp(t, "commandExecution")) {
    JsonObject *a = od_js_at(od_js_arr(i, "commandActions"), 0);
    const char *k = od_js_str(a, "type", "unknown");
    char *p = od_js_str(a, "path", NULL) ? path_shown(c, od_js_str(a, "path", "")) : NULL;
    if (!strcmp(k, "read")) show_step(c, id, "read", p ? p : od_js_str(a, "name", ""));
    else if (!strcmp(k, "search") || !strcmp(k, "listFiles")) show_step(c, id, "search", od_js_str(a, "query", p ? p : ""));
    else show_step(c, id, "execute", od_js_str(a, "command", od_js_str(i, "command", "")));
    g_free(p);
  } else if (!strcmp(t, "fileChange")) {
    JsonArray *ch = od_js_arr(i, "changes");
    GString *s = g_string_new(NULL);
    for (guint k = 0; ch && k < json_array_get_length(ch) && k < 12; k++) { char *p = path_shown(c, od_js_str(od_js_at(ch, k), "path", "")); g_string_append_printf(s, "%s%s", k ? "\n" : "", p); g_free(p); }
    show_step(c, id, "edit", s->str);
    if (c->files) json_node_unref(c->files);
    c->files = json_node_init_string(json_node_alloc(), s->str);
    g_string_free(s, TRUE);
  } else if (!strcmp(t, "webSearch")) show_step(c, id, "fetch", od_js_str(i, "query", ""));
  else if (!strcmp(t, "mcpToolCall") && strcmp(od_js_str(i, "server", ""), "docs")) show_step(c, id, "other", od_js_str(i, "tool", ""));
}

static void codex_message(OdCli *c, JsonObject *o, const char *method, JsonNode *id) {
  JsonObject *p = od_js_obj(o, "params");
  if (id) {
    if (!c->on || c->muted) { refuse(c, id); return; }
    Ask *a = g_new0(Ask, 1);
    const char *why = od_js_str(p, "reason", NULL);
    a->id = json_node_copy(id);
    a->can_always = TRUE;
    if (!strcmp(method, "item/commandExecution/requestApproval") || !strcmp(method, "execCommandApproval")) {
      char *cmd = object_of(c, p);
      a->kind = method[0] == 'i' ? ASK_CODEX : ASK_CODEX_OLD;
      a->title = titled(c, "execute");
      a->detail = why && cmd ? g_strdup_printf("%s\n\n%s", cmd, why) : g_strdup(cmd ? cmd : why);
      g_free(cmd);
    } else if (!strcmp(method, "item/fileChange/requestApproval") || !strcmp(method, "applyPatchApproval")) {
      a->kind = method[0] == 'i' ? ASK_CODEX : ASK_CODEX_OLD;
      a->title = titled(c, "edit");
      a->detail = g_strdup(c->files ? json_node_get_string(c->files) : why);
    } else if (!strcmp(method, "item/permissions/requestApproval")) {
      JsonNode *want = json_object_get_member(p, "permissions");
      a->kind = ASK_CODEX_PERM;
      a->title = g_strdup_printf(_("%s просит больше прав"), c->s->name);
      a->input = want ? json_node_copy(want) : NULL;
      char *t = want ? json_to_string(want, TRUE) : NULL;
      a->detail = g_strdup_printf("%s%s%s", why ? why : "", why && t ? "\n\n" : "", t ? t : "");
      g_free(t);
    } else if (!strcmp(method, "mcpServer/elicitation/request")) {
      JsonObject *r = json_object_new();
      json_object_set_string_member(r, "action", "decline");
      json_object_set_null_member(r, "content");
      json_object_set_null_member(r, "_meta");
      answer(c, id, r);
      ask_free(a);
      return;
    } else { refuse(c, id); ask_free(a); return; }
    g_queue_push_tail(c->asks, a);
    next_ask(c);
    return;
  }
  if (!strcmp(method, "account/rateLimits/updated")) { codex_limits(c, od_js_obj(p, "rateLimits")); return; }
  if (!c->on) return;
  if (!strcmp(method, "turn/started")) { g_free(c->turn); c->turn = g_strdup(od_js_str(od_js_obj(p, "turn"), "id", NULL)); }
  else if (!strcmp(method, "turn/completed")) {
    JsonObject *t = od_js_obj(p, "turn"), *e = od_js_obj(t, "error");
    const char *info = od_js_str(e, "codexErrorInfo", "");
    OdFail f = !strcmp(info, "usageLimitExceeded") ? OD_FAIL_LIMIT : !strcmp(info, "unauthorized") ? OD_FAIL_AUTH : !strcmp(info, "contextWindowExceeded") ? OD_FAIL_CONTEXT : OD_FAIL_OTHER;
    if (!strcmp(od_js_str(t, "status", ""), "failed")) turn_over(c, od_js_str(e, "message", _("Не получилось")), f);
    else turn_over(c, NULL, OD_FAIL_NONE);
  } else if (c->muted) return;
  else if (!strcmp(method, "item/agentMessage/delta")) add_text(c, od_js_str(p, "itemId", NULL), od_js_str(p, "delta", NULL));
  else if (!strcmp(method, "item/reasoning/summaryTextDelta") || !strcmp(method, "item/reasoning/textDelta")) { const char *x = od_js_str(p, "delta", NULL); if (x) c->ops.think(x, c->data); }
  else if (!strcmp(method, "item/reasoning/summaryPartAdded")) c->ops.think("\n", c->data);
  else if (!strcmp(method, "item/started")) codex_item(c, od_js_obj(p, "item"), FALSE);
  else if (!strcmp(method, "item/completed")) codex_item(c, od_js_obj(p, "item"), TRUE);
  else if (!strcmp(method, "thread/tokenUsage/updated")) {
    JsonObject *u = od_js_obj(p, "tokenUsage");
    c->ops.usage(od_js_int(od_js_obj(u, "last"), "totalTokens", 0), od_js_int(u, "modelContextWindow", 0), c->data);
  }
}

static const char *claude_kind(const char *n) {
  return !strcmp(n, "Bash") ? "execute" : !strcmp(n, "Read") ? "read" : !strcmp(n, "Grep") || !strcmp(n, "Glob") ? "search" : strstr(n, "Edit") || !strcmp(n, "Write") ? "edit" : g_str_has_prefix(n, "Web") ? "fetch" : "other";
}

static void claude_message(OdCli *c, JsonObject *o) {
  const char *t = od_js_str(o, "type", "");
  JsonObject *m = od_js_obj(o, "message");
  JsonArray *l = od_js_arr(m, "content");
  if (!strcmp(t, "rate_limit_event")) {
    JsonObject *i = od_js_obj(o, "rate_limit_info"), *u = od_js_obj(i, "unifiedWindows"), *w = od_js_obj(u, "five_hour");
    int mins = 300;
    if (!w) { w = od_js_obj(u, "seven_day"); mins = 10080; }
    if (w && json_object_has_member(w, "utilization")) limit_put(c, 100 * json_object_get_double_member(w, "utilization"), mins, od_js_int(w, "resetsAt", 0));
    return;
  }
  if (!c->on) return;
  if (!strcmp(t, "result")) {
    gboolean bad = od_js_bool(o, "is_error", FALSE) || strcmp(od_js_str(o, "subtype", "success"), "success");
    const char *r = od_js_str(o, "result", NULL);
    if (bad && !c->muted && r && strcasestr(r, "/login")) { char *x = login_text(c); turn_over(c, x, OD_FAIL_AUTH); g_free(x); }
    else turn_over(c, bad ? r && *r ? r : _("Не получилось") : NULL, bad ? OD_FAIL_OTHER : OD_FAIL_NONE);
    return;
  }
  if (c->muted || od_js_str(o, "parent_tool_use_id", NULL)) return;
  if (!strcmp(t, "stream_event")) {
    JsonObject *e = od_js_obj(o, "event"), *d = od_js_obj(e, "delta");
    const char *k = od_js_str(e, "type", ""), *dt = od_js_str(d, "type", "");
    if (!strcmp(k, "content_block_start") && !strcmp(od_js_str(od_js_obj(e, "content_block"), "type", ""), "text")) c->ops.text_break(c->data);
    else if (!strcmp(dt, "text_delta")) add_text(c, NULL, od_js_str(d, "text", NULL));
    else if (!strcmp(dt, "thinking_delta")) { const char *x = od_js_str(d, "thinking", NULL); if (x && *x) c->ops.think(x, c->data); }
  } else if (!strcmp(t, "assistant")) {
    JsonObject *u = od_js_obj(m, "usage");
    int used = od_js_int(u, "input_tokens", 0) + od_js_int(u, "cache_read_input_tokens", 0) + od_js_int(u, "cache_creation_input_tokens", 0) + od_js_int(u, "output_tokens", 0);
    if (used) c->ops.usage(used, 0, c->data);
    for (guint i = 0; l && i < json_array_get_length(l); i++) {
      JsonObject *b = od_js_at(l, i);
      const char *n = od_js_str(b, "name", "");
      if (strcmp(od_js_str(b, "type", ""), "tool_use") || own_tool(n, NULL) || !strcmp(n, "ToolSearch")) continue;
      const char *k = claude_kind(n);
      char *x = object_of(c, od_js_obj(b, "input"));
      show_step(c, od_js_str(b, "id", ""), k, x && strcmp(k, "other") ? x : n);
      g_free(x);
    }
  } else if (!strcmp(t, "user"))
    for (guint i = 0; l && i < json_array_get_length(l); i++) {
      JsonObject *b = od_js_at(l, i);
      if (!strcmp(od_js_str(b, "type", ""), "tool_result")) step_end(c, od_js_str(b, "tool_use_id", ""), NULL, od_js_bool(b, "is_error", FALSE));
    }
}

static void claude_lists(OdCli *c) {
  static const char *const models[] = {"fable", "Fable", "opus", "Opus", "sonnet", "Sonnet", "haiku", "Haiku"}, *const efforts[] = {"low", "medium", "high", "xhigh", "max"};
  clear_lists(c->s);
  for (guint i = 0; i < G_N_ELEMENTS(models); i += 2) add_item(c->s->models, models[i], models[i + 1]);
  for (guint i = 0; i < G_N_ELEMENTS(efforts); i++) add_item(c->s->efforts, efforts[i], NULL);
  char *d = g_build_filename(g_get_home_dir(), ".claude", "agents", NULL);
  GDir *g = g_dir_open(d, 0, NULL);
  for (const char *n; g && (n = g_dir_read_name(g));) if (g_str_has_suffix(n, ".md") && *n != '-') { char *id = g_strndup(n, strlen(n) - 3); add_item(c->s->agents, id, NULL); g_free(id); }
  if (g) g_dir_close(g);
  g_free(d);
}

static void replied(OdCli *c, JsonObject *o, Req kind) {
  JsonObject *r = od_js_obj(o, "result"), *e = od_js_obj(o, "error");
  gboolean acp = c->s->proto == OD_PROTO_ACP;
  if (e && kind != R_OPTION && kind != R_IGNORE && kind != R_CONFIG && kind != R_MODELS && kind != R_LIMITS) {
    const char *m = od_js_str(e, "message", _("Не получилось")), *more = od_js_str(od_js_obj(e, "data"), "message", od_js_str(od_js_obj(e, "data"), "details", NULL));
    gboolean auth = od_js_int(e, "code", 0) == -32000 || strcasestr(m, "authenticat") || strcasestr(m, "log in");
    char *t = auth ? login_text(c) : more ? g_strdup_printf("%s: %s", m, more) : g_strdup(m);
    if (kind == R_PROMPT) turn_over(c, t, auth ? OD_FAIL_AUTH : OD_FAIL_OTHER); else lost(c, t, auth ? OD_FAIL_AUTH : OD_FAIL_OTHER);
    g_free(t);
    return;
  }
  switch (kind) {
  case R_INIT:
    if (acp) { acp_session(c); return; }
    notify(c, "initialized", NULL);
    call(c, R_ACCOUNT, "account/read", NULL);
    break;
  case R_ACCOUNT:
    if (od_js_bool(r, "requiresOpenaiAuth", FALSE) && !od_js_obj(r, "account")) { char *t = login_text(c); lost(c, t, OD_FAIL_AUTH); g_free(t); return; }
    if (c->target) { clear_lists(c->s); call(c, R_MODELS, "model/list", NULL); }
    else { call(c, R_LIMITS, "account/rateLimits/read", NULL); call(c, R_CONFIG, "config/read", NULL); }
    break;
  case R_LIMITS: codex_limits(c, od_js_obj(r, "rateLimits")); break;
  case R_CONFIG: codex_config(c, od_js_obj(r, "config")); codex_thread(c); break;
  case R_MODELS: {
    JsonArray *l = od_js_arr(r, "data");
    for (guint i = 0; l && i < json_array_get_length(l); i++) {
      JsonObject *m = od_js_at(l, i);
      const char *id = od_js_str(m, "model", od_js_str(m, "id", NULL));
      if (od_js_bool(m, "hidden", FALSE)) continue;
      add_item(c->s->models, id, od_js_str(m, "displayName", NULL));
      if (!g_strcmp0(id, c->s->model) || (!set(c->s->model) && od_js_bool(m, "isDefault", FALSE))) {
        JsonArray *f = od_js_arr(m, "supportedReasoningEfforts");
        for (guint k = 0; f && k < json_array_get_length(f); k++) add_item(c->s->efforts, od_js_str(od_js_at(f, k), "reasoningEffort", NULL), NULL);
      }
    }
    is_ready(c);
    break;
  }
  case R_SESSION:
    g_free(c->session);
    c->session = g_strdup(acp ? od_js_str(r, "sessionId", "") : od_js_str(od_js_obj(r, "thread"), "id", ""));
    if (acp) {
      clear_lists(c->s);
      acp_options(c, r);
      acp_choose(c, r, "model", c->s->model, "session/set_model", "modelId", c->s->models);
      acp_choose(c, r, "mode", c->s->agent, "session/set_mode", "modeId", c->s->agents);
      acp_choose(c, r, "thought_level", c->s->effort, NULL, NULL, c->s->efforts);
    }
    if (!c->options) is_ready(c);
    break;
  case R_OPTION:
    if (od_js_arr(r, "configOptions") && c->target) { g_ptr_array_set_size(c->s->efforts, 0); acp_options(c, r); }
    if (c->options && !--c->options) is_ready(c);
    break;
  case R_PROMPT: {
    if (!acp) break;
    const char *why = od_js_str(r, "stopReason", "end_turn");
    if (!strcmp(why, "refusal")) turn_over(c, _("Модель отказалась отвечать на это."), OD_FAIL_OTHER);
    else if (g_str_has_prefix(why, "max_")) turn_over(c, _("Ответ оборван: достигнут предел длины."), OD_FAIL_OTHER);
    else turn_over(c, NULL, OD_FAIL_NONE);
    break;
  }
  case R_IGNORE: break;
  }
}

static void handle(OdCli *c, const char *line) {
  JsonNode *n = json_from_string(line, NULL);
  if (n && JSON_NODE_HOLDS_OBJECT(n)) {
    JsonObject *o = json_node_get_object(n);
    const char *method = od_js_str(o, "method", NULL);
    JsonNode *id = json_object_get_member(o, "id");
    if (c->s->proto == OD_PROTO_CLAUDE) claude_message(c, o);
    else if (method) { if (c->s->proto == OD_PROTO_ACP) acp_message(c, o, method, id); else codex_message(c, o, method, id); }
    else if (id) {
      gpointer k = GINT_TO_POINTER((int)od_js_int(o, "id", 0));
      Req r = GPOINTER_TO_INT(g_hash_table_lookup(c->reqs, k));
      g_hash_table_remove(c->reqs, k);
      if (r) replied(c, o, r);
    }
  }
  if (n) json_node_unref(n);
}

static void got_line(GObject *src, GAsyncResult *res, gpointer data) {
  GError *e = NULL;
  char *l = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(src), res, NULL, &e);
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(e); g_free(l); return; }
  g_clear_error(&e);
  OdCli *c = data;
  if (!l) { ended(c); return; }
  if (g_getenv("OD_CLI_LOG")) g_printerr("< %.600s\n", l);
  GCancellable *k = g_object_ref(c->cancel);
  handle(c, l);
  g_free(l);
  if (!g_cancellable_is_cancelled(k)) g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(src), G_PRIORITY_DEFAULT, k, got_line, c);
  g_object_unref(k);
}

typedef struct { OdCli *c; char buf[4096]; } Err;
static void got_err(GObject *src, GAsyncResult *res, gpointer data) {
  Err *b = data;
  GError *e = NULL;
  gssize n = g_input_stream_read_finish(G_INPUT_STREAM(src), res, &e);
  gboolean gone = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error(&e);
  if (gone || n <= 0) { g_free(b); return; }
  g_string_append_len(b->c->err, b->buf, n);
  if (b->c->err->len > 4096) g_string_erase(b->c->err, 0, b->c->err->len - 2048);
  g_input_stream_read_async(G_INPUT_STREAM(src), b->buf, sizeof b->buf, G_PRIORITY_DEFAULT, b->c->cancel, got_err, b);
}

static gboolean kill_late(gpointer p) { if (g_subprocess_get_identifier(p)) g_subprocess_force_exit(p); return G_SOURCE_REMOVE; }

static int leaving;
static gboolean close_late(gpointer p) {
  g_output_stream_close(g_subprocess_get_stdin_pipe(p), NULL, NULL);
  leaving--;
  return G_SOURCE_REMOVE;
}
void od_cli_flush(void) { while (leaving > 0) g_main_context_iteration(NULL, TRUE); }

static void shut(OdCli *c) {
  if (c->starting) { g_source_remove(c->starting); c->starting = 0; }
  if (c->stopping) { g_source_remove(c->stopping); c->stopping = 0; }
  if (c->p) {
    GOutputStream *in = g_subprocess_get_stdin_pipe(c->p);
    gboolean busy = c->writing, wait = FALSE;
    g_cancellable_cancel(c->cancel);
    if (!busy && c->session && c->s->proto == OD_PROTO_ACP) {
      char *t = g_strdup_printf("{\"jsonrpc\":\"2.0\",\"method\":\"session/cancel\",\"params\":{\"sessionId\":\"%s\"}}\n"
                                "{\"jsonrpc\":\"2.0\",\"id\":999999,\"method\":\"session/delete\",\"params\":{\"sessionId\":\"%s\"}}\n", c->session, c->session);
      if (!strpbrk(c->session, "\"\\\n")) g_output_stream_write_all(in, t, c->s->keep ? strchr(t, '\n') + 1 - t : strlen(t), NULL, NULL, NULL), wait = !c->s->keep;
      g_free(t);
    }
    if (wait) { leaving++; g_timeout_add_full(G_PRIORITY_DEFAULT, 900, close_late, g_object_ref(c->p), g_object_unref); }
    else if (!busy) g_output_stream_close(in, NULL, NULL);
#ifndef G_OS_WIN32
    if (c->on && c->s->proto != OD_PROTO_ACP) g_subprocess_send_signal(c->p, SIGTERM);
#else
    if (c->on && c->s->proto != OD_PROTO_ACP) g_subprocess_force_exit(c->p);
#endif
    g_timeout_add_seconds_full(G_PRIORITY_DEFAULT, 4, kill_late, g_object_ref(c->p), g_object_unref);
    g_clear_object(&c->p);
    g_clear_object(&c->out);
  }
  g_clear_object(&c->cancel);
  g_queue_clear_full(c->outq, (GDestroyNotify)g_bytes_unref);
  g_hash_table_remove_all(c->reqs);
  drop_waiting(c);
  g_clear_pointer(&c->mcp, od_mcp_free);
  g_clear_pointer(&c->session, g_free);
  g_clear_pointer(&c->turn, g_free);
  c->ready = c->used = c->writing = FALSE;
  c->options = 0;
}

static JsonObject *rights(const char *all) {
  JsonObject *p = json_object_new();
  json_object_set_string_member(p, "*", all);
  static const char *const free_ones[] = {"read", "grep", "glob", "list", "lsp", "skill", "todowrite", "todoread", "question", "docs_*"};
  for (guint i = 0; i < G_N_ELEMENTS(free_ones); i++) json_object_set_string_member(p, free_ones[i], strcmp(free_ones[i], "question") ? "allow" : "deny");
  json_object_set_string_member(p, "external_directory", strcmp(all, "deny") ? "ask" : "deny");
  return p;
}

static char *opencode_config(OdCli *c) {
  JsonObject *o = json_object_new(), *m = json_object_new(), *d = json_object_new();
  json_object_set_object_member(o, "permission", rights(c->s->access == OD_CLI_READ ? "deny" : c->s->access == OD_CLI_ASK ? "ask" : "allow"));
  if (c->mcp) {
    char *self = self_path();
    json_object_set_string_member(d, "type", "local");
    json_object_set_array_member(d, "command", strings(self ? self : OD_BIN_PATH, "--mcp-bridge", od_mcp_path(c->mcp), NULL));
    json_object_set_int_member(d, "timeout", 86400000);
    json_object_set_boolean_member(d, "enabled", TRUE);
    json_object_set_object_member(m, "docs", d);
    json_object_set_object_member(o, "mcp", m);
    g_free(self);
  } else { json_object_unref(m); json_object_unref(d); }
  JsonNode *n = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(n, o);
  char *t = json_to_string(n, FALSE);
  json_node_unref(n);
  return t;
}

static void claude_args(OdCli *c, GPtrArray *v) {
#define ADD(x) g_ptr_array_add(v, g_strdup(x))
  ADD("-p"); ADD("--input-format"); ADD("stream-json"); ADD("--output-format"); ADD("stream-json"); ADD("--verbose"); ADD("--include-partial-messages");
  if (set(c->s->model)) { ADD("--model"); ADD(c->s->model); }
  if (set(c->s->agent)) { ADD("--agent"); ADD(c->s->agent); }
  if (set(c->s->effort)) { ADD("--effort"); ADD(c->s->effort); }
  if (!c->s->keep) ADD("--no-session-persistence");
  if (c->rules) { ADD("--append-system-prompt"); ADD(c->rules); }
  if (!c->s->others) ADD("--strict-mcp-config");
  if (c->mcp) {
    JsonObject *o = json_object_new(), *m = json_object_new(), *d = json_object_new();
    char *self = self_path();
    json_object_set_string_member(d, "command", self ? self : OD_BIN_PATH);
    json_object_set_array_member(d, "args", strings("--mcp-bridge", od_mcp_path(c->mcp), NULL));
    json_object_set_object_member(m, "docs", d);
    json_object_set_object_member(o, "mcpServers", m);
    JsonNode *n = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(n, o);
    ADD("--mcp-config");
    g_ptr_array_add(v, json_to_string(n, FALSE));
    json_node_unref(n);
    g_free(self);
  }
  ADD("--permission-mode"); ADD(c->s->access == OD_CLI_READ ? "dontAsk" : c->s->access == OD_CLI_ASK ? "manual" : "acceptEdits");
  if (c->s->access == OD_CLI_READ) { ADD("--tools"); ADD("Read,Grep,Glob"); }
  else if (!c->s->others) { ADD("--tools"); ADD("Read,Grep,Glob,Bash,Edit,Write,NotebookEdit,WebSearch,WebFetch"); }
  else { ADD("--disallowedTools"); ADD("AskUserQuestion,EnterPlanMode,ExitPlanMode,EnterWorktree,ExitWorktree,CronCreate,RemoteTrigger,ScheduleWakeup,PushNotification"); }
  if (c->s->access != OD_CLI_READ && c->mcp) { ADD("--permission-prompt-tool"); ADD("mcp__docs__approve"); }
  ADD("--allowedTools"); ADD(c->s->access == OD_CLI_FULL ? "mcp__docs,Read,Grep,Glob,Bash,Edit,Write" : "mcp__docs,Read,Grep,Glob");
#undef ADD
}

static gboolean too_long(gpointer data) {
  OdCli *c = data;
  c->starting = 0;
  char *t = g_strdup_printf(_("%s не отвечает"), c->s->name);
  lost(c, t, OD_FAIL_OTHER);
  g_free(t);
  return G_SOURCE_REMOVE;
}

static gboolean ready_idle(gpointer data) { OdCli *c = data; c->starting = 0; is_ready(c); return G_SOURCE_REMOVE; }

static gboolean fail_idle(gpointer data) {
  OdCli *c = data;
  c->starting = 0;
  char *t = g_strdup(c->err->str);
  lost(c, t, OD_FAIL_OTHER);
  g_free(t);
  return G_SOURCE_REMOVE;
}
static void fail_soon(OdCli *c, const char *t) { g_string_assign(c->err, t); if (!c->starting) c->starting = g_idle_add(fail_idle, c); }

static void start(OdCli *c) {
  char *bin = od_cli_find(od_cli_command(c->s)), **cmd = NULL, *path = search_path();
  GError *e = NULL;
  GPtrArray *v = g_ptr_array_new_with_free_func(g_free);
  shut(c);
  if (!bin || !g_shell_parse_argv(od_cli_command(c->s), NULL, &cmd, NULL)) {
    char *first = g_strndup(od_cli_command(c->s), strcspn(od_cli_command(c->s), " ")), *t = g_strdup_printf(_("Программа «%s» не найдена на этом компьютере"), first);
    fail_soon(c, t);
    g_free(first); g_free(t);
    goto out;
  }
  g_ptr_array_add(v, g_strdup(bin));
  for (int i = 1; cmd[i]; i++) g_ptr_array_add(v, g_strdup(cmd[i]));
  if (c->target && c->s->proto == OD_PROTO_CLAUDE) { claude_lists(c); c->starting = g_idle_add(ready_idle, c); goto out; }
  if (!c->target) {
    c->mcp = od_mcp_new(c->all_tools, c->n_tools, mcp_call, c, &e);
    if (!c->mcp) { fail_soon(c, e->message); g_error_free(e); goto out; }
  }
  if (c->s->proto == OD_PROTO_CLAUDE) claude_args(c, v);
  g_ptr_array_add(v, NULL);
  GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
  g_subprocess_launcher_set_cwd(l, c->folder);
  g_subprocess_launcher_setenv(l, "PATH", path, TRUE);
  g_subprocess_launcher_unsetenv(l, "GDK_GL");
  if (c->s->proto == OD_PROTO_CLAUDE) g_subprocess_launcher_unsetenv(l, "CLAUDECODE");
  if (c->s->proto == OD_PROTO_CLAUDE) g_subprocess_launcher_setenv(l, "MCP_TOOL_TIMEOUT", "86400000", TRUE);
  if (!strcmp(c->s->preset, "opencode")) { char *t = opencode_config(c); g_subprocess_launcher_setenv(l, "OPENCODE_CONFIG_CONTENT", t, TRUE); g_free(t); }
  c->p = g_subprocess_launcher_spawnv(l, (const char *const *)v->pdata, &e);
  g_object_unref(l);
  if (!c->p) { fail_soon(c, e->message); g_error_free(e); goto out; }
  g_string_truncate(c->err, 0);
  c->cancel = g_cancellable_new();
  c->out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(c->p));
  g_data_input_stream_read_line_async(c->out, G_PRIORITY_DEFAULT, c->cancel, got_line, c);
  Err *b = g_new0(Err, 1);
  b->c = c;
  g_input_stream_read_async(g_subprocess_get_stderr_pipe(c->p), b->buf, sizeof b->buf, G_PRIORITY_DEFAULT, c->cancel, got_err, b);
  if (c->s->proto == OD_PROTO_CLAUDE) { c->starting = g_idle_add(ready_idle, c); goto out; }
  c->starting = g_timeout_add_seconds(60, too_long, c);
  JsonObject *p = json_object_new(), *info = json_object_new();
  json_object_set_string_member(info, "name", "docs");
  json_object_set_string_member(info, "title", "Docs");
  json_object_set_string_member(info, "version", OD_VERSION);
  json_object_set_object_member(p, "clientInfo", info);
  if (c->s->proto == OD_PROTO_ACP) {
    JsonObject *caps = json_object_new(), *fs = json_object_new();
    json_object_set_boolean_member(fs, "readTextFile", FALSE);
    json_object_set_boolean_member(fs, "writeTextFile", FALSE);
    json_object_set_object_member(caps, "fs", fs);
    json_object_set_boolean_member(caps, "terminal", FALSE);
    json_object_set_object_member(p, "clientCapabilities", caps);
    json_object_set_int_member(p, "protocolVersion", 1);
  }
  call(c, R_INIT, "initialize", p);
out:
  g_strfreev(cmd); g_free(bin); g_free(path);
  g_ptr_array_unref(v);
}

static JsonObject *text_part(const char *t) {
  JsonObject *o = json_object_new();
  json_object_set_string_member(o, "type", "text");
  json_object_set_string_member(o, "text", t);
  return o;
}

static void begin(OdCli *c) {
  char *q = g_steal_pointer(&c->queued);
  JsonObject *p = json_object_new();
  JsonArray *in = json_array_new();
  json_array_add_object_element(in, text_part(q));
  g_free(q);
  c->on = c->used = TRUE;
  if (c->s->proto == OD_PROTO_CLAUDE) {
    JsonObject *m = json_object_new();
    json_object_set_string_member(m, "role", "user");
    json_object_set_array_member(m, "content", in);
    json_object_set_string_member(p, "type", "user");
    json_object_set_object_member(p, "message", m);
    put(c, p);
  } else if (c->s->proto == OD_PROTO_ACP) {
    json_object_set_string_member(p, "sessionId", c->session);
    json_object_set_array_member(p, "prompt", in);
    call(c, R_PROMPT, "session/prompt", p);
  } else {
    json_object_set_string_member(p, "threadId", c->session);
    json_object_set_array_member(p, "input", in);
    json_object_set_string_member(p, "summary", "auto");
    if (set(c->s->effort)) json_object_set_string_member(p, "effort", c->s->effort);
    call(c, R_PROMPT, "turn/start", p);
  }
}

OdCli *od_cli_new(OdService *s, const char *folder, const char *rules, const OdToolDef *tools, int n, const OdCliOps *ops, gpointer data) {
  OdCli *c = g_new0(OdCli, 1);
  c->s = od_service_copy(s);
  c->folder = g_strdup(folder);
  c->rules = g_strdup(rules);
  c->all_tools = g_new0(OdToolDef, n + 1);
  for (int i = 0; i < n; i++) c->all_tools[i] = tools[i];
  if (s->proto == OD_PROTO_CLAUDE) c->all_tools[n++] = (OdToolDef){"approve", "Used by the program itself to ask the user for permission. Never call it.",
    "{\"type\":\"object\",\"properties\":{\"tool_name\":{\"type\":\"string\"},\"input\":{\"type\":\"object\"},\"tool_use_id\":{\"type\":\"string\"}},\"required\":[\"tool_name\",\"input\"]}"};
  c->n_tools = n;
  if (ops) c->ops = *ops;
  c->data = data;
  c->outq = g_queue_new();
  c->asks = g_queue_new();
  c->calls = g_queue_new();
  c->err = g_string_new(NULL);
  c->reqs = g_hash_table_new(NULL, NULL);
  c->off = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  return c;
}

gboolean od_cli_fresh(OdCli *c) { return !c->used; }

void od_cli_send(OdCli *c, const char *text) {
  g_free(c->queued);
  c->queued = g_strdup(text);
  if (c->on) return;
  if (c->ready) begin(c);
  else if (!c->starting) start(c);
}

static gboolean stop_late(gpointer data) {
  OdCli *c = data;
  c->stopping = 0;
  char *q = g_steal_pointer(&c->queued);
  shut(c);
  c->queued = q;
  turn_over(c, NULL, OD_FAIL_NONE);
  return G_SOURCE_REMOVE;
}

void od_cli_stop(OdCli *c) {
  g_clear_pointer(&c->queued, g_free);
  if (!c->on || c->muted) return;
  step_end(c, NULL, NULL, TRUE);
  c->muted = TRUE;
  for (Ask *a; (a = g_queue_pop_head(c->asks));) {
    g_clear_pointer(&a->no, g_free);
    respond(c, a, OD_CLI_NO);
  }
  drop_waiting(c);
  JsonObject *p = json_object_new();
  if (c->s->proto == OD_PROTO_ACP) {
    json_object_set_string_member(p, "sessionId", c->session);
    notify(c, "session/cancel", p);
  } else if (c->s->proto == OD_PROTO_CODEX) {
    json_object_set_string_member(p, "threadId", c->session);
    json_object_set_string_member(p, "turnId", c->turn ? c->turn : "");
    call(c, R_IGNORE, "turn/interrupt", p);
  } else {
    JsonObject *r = json_object_new();
    json_object_set_string_member(r, "subtype", "interrupt");
    json_object_set_string_member(p, "type", "control_request");
    json_object_set_string_member(p, "request_id", "docs-stop");
    json_object_set_object_member(p, "request", r);
    put(c, p);
  }
  if (!c->stopping) c->stopping = g_timeout_add_seconds(5, stop_late, c);
}

void od_cli_free(OdCli *c) {
  if (!c) return;
  shut(c);
  od_service_free(c->s);
  g_free(c->folder); g_free(c->rules); g_free(c->all_tools); g_free(c->queued); g_free(c->step); g_free(c->last_text);
  if (c->files) json_node_unref(c->files);
  g_queue_free(c->outq); g_queue_free(c->asks); g_queue_free(c->calls);
  g_string_free(c->err, TRUE);
  g_hash_table_unref(c->reqs); g_hash_table_unref(c->off);
  g_free(c);
}

typedef struct { OdCli *c; GCancellable *cancel; gulong id; OdDoneCb cb; gpointer data; } Probe;

static void probe_end(Probe *p) {
  if (p->cancel) { g_signal_handler_disconnect(p->cancel, p->id); g_object_unref(p->cancel); }
  g_free(p);
}
static void probe_got(const char *error, OdFail f, const char *cert, gpointer data) {
  Probe *p = data;
  OdDoneCb cb = p->cb;
  gpointer d = p->data;
  probe_end(p);
  cb(error, f, NULL, d);
}
static gboolean probe_drop(gpointer c) { od_cli_free(c); return G_SOURCE_REMOVE; }
static void probe_cancel(GCancellable *k, Probe *p) {
  OdCli *c = p->c;
  c->target = NULL;
  c->probed = NULL;
  shut(c);
  g_idle_add(probe_drop, c);
  g_signal_handlers_disconnect_by_data(k, p);
  g_object_unref(p->cancel);
  g_free(p);
}

void od_cli_probe(OdService *s, GCancellable *cancel, OdDoneCb cb, gpointer data) {
  char *dir = own_folder();
  Probe *p = g_new0(Probe, 1);
  OdCli *c = od_cli_new(s, dir, NULL, NULL, 0, NULL, NULL);
  g_free(dir);
  c->s->keep = FALSE;
  *p = (Probe){c, cancel ? g_object_ref(cancel) : NULL, 0, cb, data};
  if (cancel) p->id = g_signal_connect(cancel, "cancelled", G_CALLBACK(probe_cancel), p);
  c->target = s;
  c->probed = probe_got;
  c->probe_data = p;
  start(c);
}
