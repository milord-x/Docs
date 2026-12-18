#include "ai/cli.h"
#include "ai/aidoc.h"
#include <errno.h>
#include <fcntl.h>
#include <gio/gunixsocketaddress.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#define LINE_MAX_BYTES (8 << 20)

typedef struct { OdMcp *m; GSocketConnection *c; GDataInputStream *in; GCancellable *cancel; } Peer;
typedef struct { Peer *p; JsonNode *id, *progress; guint beat; int n; } Wait;

struct OdMcp {
  GSocketService *service;
  char *dir, *path;
  const OdToolDef *tools;
  int n;
  OdMcpCall call;
  gpointer data;
  GPtrArray *peers;
  GHashTable *waits;
  guint next;
};

static void wait_free(gpointer p) {
  Wait *w = p;
  if (w->beat) g_source_remove(w->beat);
  json_node_unref(w->id);
  if (w->progress) json_node_unref(w->progress);
  g_free(w);
}

static void peer_free(gpointer q) {
  Peer *p = q;
  g_cancellable_cancel(p->cancel);
  g_io_stream_close(G_IO_STREAM(p->c), NULL, NULL);
  g_object_unref(p->cancel); g_object_unref(p->in); g_object_unref(p->c);
  g_free(p);
}

static void put(Peer *p, JsonObject *o) {
  json_object_set_string_member(o, "jsonrpc", "2.0");
  JsonNode *n = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(n, o);
  char *t = json_to_string(n, FALSE), *l = g_strconcat(t, "\n", NULL);
  json_node_unref(n);
  g_output_stream_write_all(g_io_stream_get_output_stream(G_IO_STREAM(p->c)), l, strlen(l), NULL, p->cancel, NULL);
  g_free(t); g_free(l);
}

static void reply(Peer *p, JsonNode *id, JsonObject *result) {
  JsonObject *o = json_object_new();
  json_object_set_member(o, "id", json_node_copy(id));
  json_object_set_object_member(o, "result", result);
  put(p, o);
}

static gboolean beat(gpointer data) {
  Wait *w = data;
  JsonObject *o = json_object_new(), *a = json_object_new();
  json_object_set_string_member(o, "method", "notifications/progress");
  json_object_set_member(a, "progressToken", json_node_copy(w->progress));
  json_object_set_int_member(a, "progress", ++w->n);
  json_object_set_object_member(o, "params", a);
  put(w->p, o);
  return G_SOURCE_CONTINUE;
}

static void handle(Peer *p, const char *line) {
  OdMcp *m = p->m;
  JsonNode *n = json_from_string(line, NULL);
  JsonObject *o = n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
  const char *method = od_js_str(o, "method", "");
  JsonNode *id = o ? json_object_get_member(o, "id") : NULL;
  JsonObject *a = od_js_obj(o, "params");
  if (!id || !*method) { if (n) json_node_unref(n); return; }
  if (!strcmp(method, "initialize")) {
    JsonObject *r = json_object_new(), *caps = json_object_new(), *info = json_object_new();
    json_object_set_string_member(r, "protocolVersion", od_js_str(a, "protocolVersion", "2025-06-18"));
    json_object_set_object_member(caps, "tools", json_object_new());
    json_object_set_object_member(r, "capabilities", caps);
    json_object_set_string_member(info, "name", "docs");
    json_object_set_string_member(info, "version", OD_VERSION);
    json_object_set_object_member(r, "serverInfo", info);
    json_object_set_string_member(r, "instructions", "Docs, the document program the user is looking at. Use these tools for the document open in it instead of reading or writing its file; app_help for every question about the program; open_file to show the user a file in Docs; point_at to show a button.");
    reply(p, id, r);
  } else if (!strcmp(method, "ping")) reply(p, id, json_object_new());
  else if (!strcmp(method, "tools/list")) {
    JsonObject *r = json_object_new();
    JsonArray *l = json_array_new();
    for (int i = 0; i < m->n; i++) {
      JsonObject *t = json_object_new();
      json_object_set_string_member(t, "name", m->tools[i].name);
      json_object_set_string_member(t, "description", m->tools[i].description);
      json_object_set_member(t, "inputSchema", json_from_string(m->tools[i].schema, NULL));
      json_array_add_object_element(l, t);
    }
    json_object_set_array_member(r, "tools", l);
    reply(p, id, r);
  } else if (!strcmp(method, "tools/call")) {
    JsonObject *args = od_js_obj(a, "arguments");
    char *t = args ? json_to_string(json_object_get_member(a, "arguments"), FALSE) : g_strdup("{}");
    Wait *w = g_new0(Wait, 1);
    JsonNode *tok = od_js_obj(a, "_meta") ? json_object_get_member(od_js_obj(a, "_meta"), "progressToken") : NULL;
    *w = (Wait){p, json_node_copy(id), tok ? json_node_copy(tok) : NULL, 0, 0};
    if (tok) w->beat = g_timeout_add_seconds(10, beat, w);
    guint k = ++m->next;
    g_hash_table_insert(m->waits, GUINT_TO_POINTER(k), w);
    m->call(od_js_str(a, "name", ""), t, k, m->data);
    g_free(t);
  } else {
    JsonObject *r = json_object_new(), *e = json_object_new();
    json_object_set_member(r, "id", json_node_copy(id));
    json_object_set_int_member(e, "code", -32601);
    json_object_set_string_member(e, "message", "Method not found");
    json_object_set_object_member(r, "error", e);
    put(p, r);
  }
  json_node_unref(n);
}

static gboolean of_peer(gpointer k, gpointer w, gpointer p) { return ((Wait *)w)->p == p; }

static void got_line(GObject *src, GAsyncResult *res, gpointer data) {
  gsize len = 0;
  GError *e = NULL;
  char *l = g_data_input_stream_read_line_finish(G_DATA_INPUT_STREAM(src), res, &len, &e);
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { g_error_free(e); return; }
  Peer *p = data;
  if (!l || len > LINE_MAX_BYTES) {
    g_clear_error(&e);
    g_free(l);
    g_hash_table_foreach_remove(p->m->waits, of_peer, p);
    g_ptr_array_remove(p->m->peers, p);
    return;
  }
  GCancellable *c = g_object_ref(p->cancel);
  handle(p, l);
  g_free(l);
  if (!g_cancellable_is_cancelled(c)) g_data_input_stream_read_line_async(p->in, G_PRIORITY_DEFAULT, p->cancel, got_line, p);
  g_object_unref(c);
}

static gboolean incoming(GSocketService *s, GSocketConnection *c, GObject *src, gpointer data) {
  OdMcp *m = data;
  if (m->peers->len >= 8) return TRUE;
  Peer *p = g_new0(Peer, 1);
  p->m = m;
  p->c = g_object_ref(c);
  p->cancel = g_cancellable_new();
  p->in = g_data_input_stream_new(g_io_stream_get_input_stream(G_IO_STREAM(c)));
  g_socket_set_timeout(g_socket_connection_get_socket(c), 0);
  g_ptr_array_add(m->peers, p);
  g_data_input_stream_read_line_async(p->in, G_PRIORITY_DEFAULT, p->cancel, got_line, p);
  return TRUE;
}

OdMcp *od_mcp_new(const OdToolDef *tools, int n, OdMcpCall call, gpointer data, GError **e) {
  OdMcp *m = g_new0(OdMcp, 1);
  m->tools = tools;
  m->n = n;
  m->call = call;
  m->data = data;
  m->peers = g_ptr_array_new_with_free_func(peer_free);
  m->waits = g_hash_table_new_full(NULL, NULL, NULL, wait_free);
  m->dir = g_build_filename(g_get_user_runtime_dir(), "docs-XXXXXX", NULL);
  if (!g_mkdtemp_full(m->dir, 0700)) {
    g_set_error(e, G_IO_ERROR, g_io_error_from_errno(errno), "%s: %s", m->dir, g_strerror(errno));
    g_clear_pointer(&m->dir, g_free);
    od_mcp_free(m);
    return NULL;
  }
  m->path = g_build_filename(m->dir, "mcp", NULL);
  m->service = g_socket_service_new();
  GSocketAddress *a = g_unix_socket_address_new(m->path);
  gboolean ok = g_socket_listener_add_address(G_SOCKET_LISTENER(m->service), a, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_DEFAULT, NULL, NULL, e);
  g_object_unref(a);
  if (!ok) { od_mcp_free(m); return NULL; }
  g_chmod(m->path, 0600);
  g_signal_connect(m->service, "incoming", G_CALLBACK(incoming), m);
  g_socket_service_start(m->service);
  return m;
}

const char *od_mcp_path(OdMcp *m) { return m->path; }

void od_mcp_reply(OdMcp *m, guint id, const char *text, gboolean failed) {
  Wait *w = g_hash_table_lookup(m->waits, GUINT_TO_POINTER(id));
  if (!w) return;
  JsonObject *r = json_object_new(), *t = json_object_new();
  JsonArray *c = json_array_new();
  char *v = g_utf8_make_valid(text, -1);
  json_object_set_string_member(t, "type", "text");
  json_object_set_string_member(t, "text", v);
  g_free(v);
  json_array_add_object_element(c, t);
  json_object_set_array_member(r, "content", c);
  if (failed) json_object_set_boolean_member(r, "isError", TRUE);
  reply(w->p, w->id, r);
  g_hash_table_remove(m->waits, GUINT_TO_POINTER(id));
}

void od_mcp_free(OdMcp *m) {
  if (!m) return;
  g_hash_table_unref(m->waits);
  if (m->service) { g_socket_service_stop(m->service); g_socket_listener_close(G_SOCKET_LISTENER(m->service)); g_object_unref(m->service); }
  g_ptr_array_unref(m->peers);
  if (m->path) g_unlink(m->path);
  if (m->dir) g_rmdir(m->dir);
  g_free(m->path); g_free(m->dir);
  g_free(m);
}

static gboolean push(int fd, const char *b, gssize n) {
  while (n > 0) {
    gssize k = write(fd, b, n);
    if (k < 0 && errno == EINTR) continue;
    if (k <= 0) return FALSE;
    b += k;
    n -= k;
  }
  return TRUE;
}

static gpointer up(gpointer sock) {
  static char buf[65536];
  for (;;) {
    gssize n = read(0, buf, sizeof buf);
    if (n < 0 && errno == EINTR) continue;
    if (n <= 0) break;
    gssize at = 0, k = 0;
    while (at < n && (k = g_socket_send(sock, buf + at, n - at, NULL, NULL)) > 0) at += k;
    if (at < n) break;
  }
  g_socket_shutdown(sock, FALSE, TRUE, NULL);
  return NULL;
}

int od_mcp_bridge(const char *path) {
  GSocket *s = g_socket_new(G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_DEFAULT, NULL);
  GSocketAddress *a = g_unix_socket_address_new(path);
  gboolean ok = s && g_socket_connect(s, a, NULL, NULL);
  g_object_unref(a);
  if (!ok) { g_printerr("Docs is not listening any more\n"); return 1; }
  g_thread_unref(g_thread_new("up", up, s));
  static char buf[65536];
  for (;;) {
    gssize n = g_socket_receive(s, buf, sizeof buf, NULL, NULL);
    if (n <= 0 || !push(1, buf, n)) return 0;
  }
}
