#include "ai/net.h"
#include "ai/cli.h"
#include "ai/aidoc.h"
#include "i18n.h"
#include <gio/gunixsocketaddress.h>
#include <string.h>

#define MAX_LINE  (8u << 20)
#define MAX_REPLY (24u << 20)

static void call_free(gpointer p) {
  OdToolCall *c = p;
  g_free(c->id); g_free(c->name); g_free(c->args);
  g_free(c);
}

OdMsg *od_msg_new(OdRole role, const char *text) {
  OdMsg *m = g_new0(OdMsg, 1);
  m->role = role;
  m->text = g_strdup(text ? text : "");
  m->calls = g_ptr_array_new_with_free_func(call_free);
  return m;
}

void od_msg_free(gpointer p) {
  OdMsg *m = p;
  if (!m) return;
  g_free(m->text); g_free(m->thinking); g_free(m->call_id); g_free(m->name); g_free(m->raw_for);
  g_ptr_array_unref(m->calls);
  if (m->raw) json_node_unref(m->raw);
  g_free(m);
}

void od_msg_add_call(OdMsg *m, const char *id, const char *name, const char *args) {
  OdToolCall *c = g_new0(OdToolCall, 1);
  c->id = id && *id ? g_strdup(id) : g_strdup_printf("call_%08x", g_random_int());
  c->name = g_strdup(name ? name : "");
  c->args = g_strdup(args && *args ? args : "{}");
  g_ptr_array_add(m->calls, c);
}

static SoupSession *session_for(const char *url, char **real_url) {
  static SoupSession *direct, *proxied;
  *real_url = NULL;
  if (g_str_has_prefix(url, "unix:")) {
    const char *path = url + 5, *sock = strstr(path, ".sock");
    const char *rest = sock ? sock + 5 : path + strlen(path);
    if (*rest == ':') rest++;
    char *file = sock ? g_strndup(path, sock + 5 - path) : g_strdup(path);
    GSocketAddress *a = g_unix_socket_address_new(file);
    *real_url = g_strconcat("http://localhost", *rest == '/' || !*rest ? "" : "/", rest, NULL);
    SoupSession *s = g_object_new(SOUP_TYPE_SESSION, "remote-connectable", a, "timeout", 0u, "user-agent", "Docs", NULL);
    g_object_unref(a);
    g_free(file);
    return s;
  }
  gboolean near = od_place(url) != OD_PLACE_INTERNET;
  SoupSession **s = near ? &direct : &proxied;
  if (!*s) {
    *s = g_object_new(SOUP_TYPE_SESSION, "timeout", 0u, "idle-timeout", 60u, "user-agent", "Docs", NULL);
    if (near) soup_session_set_proxy_resolver(*s, NULL);
  }
  *real_url = g_strdup(url);
  return g_object_ref(*s);
}

static char *fingerprint(GTlsCertificate *c) {
  GByteArray *der = NULL;
  g_object_get(c, "certificate", &der, NULL);
  if (!der) return NULL;
  char *f = g_compute_checksum_for_data(G_CHECKSUM_SHA256, der->data, der->len);
  g_byte_array_unref(der);
  return f;
}

typedef struct { char *accept, *seen; } Tls;

static gboolean on_certificate(SoupMessage *m, GTlsCertificate *c, GTlsCertificateFlags f, Tls *t) {
  g_free(t->seen);
  t->seen = fingerprint(c);
  return t->accept && t->seen && !strcmp(t->accept, t->seen);
}
static void tls_free(gpointer p, GClosure *c) { Tls *t = p; g_free(t->accept); g_free(t->seen); g_free(t); }

static char *join_url(const char *base, const char *path) {
  gsize n = strlen(base);
  while (n && base[n - 1] == '/') n--;
  return g_strdup_printf("%.*s%s", (int)n, base, path);
}

static gboolean header_ok(const char *name, const char *value) {
  if (!*name) return FALSE;
  for (const char *c = name; *c; c++) if (!g_ascii_isalnum(*c) && *c != '-' && *c != '_') return FALSE;
  for (const char *c = value; *c; c++) if ((guchar)*c < 32 || *c == 127) return FALSE;
  return TRUE;
}

static SoupMessage *message_new(OdService *s, const char *method, const char *real_url, const char *key, Tls **tls) {
  SoupMessage *m = soup_message_new(method, real_url);
  if (!m) return NULL;
  soup_message_add_flags(m, SOUP_MESSAGE_NO_REDIRECT);
  SoupMessageHeaders *h = soup_message_get_request_headers(m);
  *tls = g_new0(Tls, 1);
  if (s && s->insecure) (*tls)->accept = g_strdup(s->cert);
  g_signal_connect_data(m, "accept-certificate", G_CALLBACK(on_certificate), *tls, tls_free, 0);
  if (!s) return m;
  if (s->proto == OD_PROTO_ANTHROPIC) soup_message_headers_replace(h, "anthropic-version", "2023-06-01");
  for (char **l = g_strsplit(s->headers ? s->headers : "", "\n", 32), **i = l; ; i++) {
    if (!*i) { g_strfreev(l); break; }
    char *colon = strchr(*i, ':');
    if (!colon) continue;
    *colon = 0;
    char *n = g_strstrip(*i), *v = g_strstrip(colon + 1);
    if (header_ok(n, v)) soup_message_headers_replace(h, n, v);
  }
  if (key && *key && header_ok("k", key)) {
    const char *own = s->key_header && *s->key_header ? s->key_header : NULL;
    if (own && g_ascii_strcasecmp(own, "Authorization") && header_ok(own, "")) soup_message_headers_replace(h, own, key);
    else if (!own && s->proto == OD_PROTO_ANTHROPIC) soup_message_headers_replace(h, "x-api-key", key);
    else if (!own && s->proto == OD_PROTO_GEMINI) soup_message_headers_replace(h, "x-goog-api-key", key);
    else {
      char *b = g_strconcat("Bearer ", key, NULL);
      soup_message_headers_replace(h, "Authorization", b);
      memset(b, 0, strlen(b));
      g_free(b);
    }
  }
  return m;
}

static char *error_text(JsonNode *n) {
  if (!n || !JSON_NODE_HOLDS_OBJECT(n)) return NULL;
  JsonObject *o = json_node_get_object(n), *e = od_js_obj(o, "error");
  const char *t = e ? od_js_str(e, "message", NULL) : od_js_str(o, "error", NULL);
  if (!t && (e || json_object_has_member(o, "error"))) t = e ? od_js_str(e, "type", NULL) : NULL;
  if (!t) t = od_js_str(o, "message", NULL);
  if (!t) t = od_js_str(o, "detail", NULL);
  if (!t && od_js_arr(o, "detail")) t = od_js_str(od_js_at(od_js_arr(o, "detail"), 0), "msg", NULL);
  return g_strdup(t);
}

static char *body_error(const char *body, gsize len) {
  JsonNode *n = NULL;
  JsonParser *p = json_parser_new();
  if (len && json_parser_load_from_data(p, body, len, NULL)) n = json_parser_get_root(p);
  char *t = NULL;
  if (n && JSON_NODE_HOLDS_ARRAY(n) && json_array_get_length(json_node_get_array(n)))
    t = error_text(json_array_get_element(json_node_get_array(n), 0));
  else t = error_text(n);
  if (!t && len && !n) {
    char *u = g_utf8_make_valid(body, MIN(len, 300));
    if (!strchr(u, '<')) t = g_strdup(g_strstrip(u));
    g_free(u);
  }
  g_object_unref(p);
  if (t && strlen(t) > 600) { char *e = g_utf8_find_prev_char(t, t + 600); if (e) *e = 0; }
  if (t && !*t) g_clear_pointer(&t, g_free);
  return t;
}

static char *describe_http(int status, const char *detail, OdFail *fail) {
  const char *head;
  *fail = OD_FAIL_OTHER;
  if (status == 401 || status == 403) { *fail = OD_FAIL_AUTH; head = _("Сервис не принял ключ"); }
  else if (status == 402) { *fail = OD_FAIL_LIMIT; head = _("На счёте сервиса закончились средства"); }
  else if (status == 404) head = _("Адрес или модель не найдены");
  else if (status == 413) { *fail = OD_FAIL_CONTEXT; head = _("Запрос слишком большой для этой модели"); }
  else if (status == 429) { *fail = OD_FAIL_LIMIT; head = _("Слишком много запросов, подождите немного"); }
  else if (status >= 300 && status < 400) head = _("Сервер перенаправляет на другой адрес. Укажите конечный адрес.");
  else if (status >= 500) head = _("Сервер сообщил об ошибке");
  else head = _("Сервер не принял запрос");
  return detail ? g_strdup_printf("%s: %s", head, detail) : g_strdup_printf("%s (HTTP %d)", head, status);
}

static char *describe_gerror(GError *e, OdFail *fail, const char *url) {
  *fail = OD_FAIL_NETWORK;
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) { *fail = OD_FAIL_CANCELLED; return g_strdup(_("Остановлено")); }
  if (e->domain == G_TLS_ERROR) { *fail = OD_FAIL_TLS; return g_strdup(_("Не удалось проверить сертификат сервера")); }
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CONNECTION_REFUSED) || g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
    char *h = od_url_host(url), *t = g_strdup_printf(_("%s не отвечает. Запущен ли сервер?"), h);
    g_free(h);
    return t;
  }
  if (e->domain == G_RESOLVER_ERROR) return g_strdup(_("Адрес не найден. Проверьте его и подключение к сети."));
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_TIMED_OUT)) return g_strdup(_("Сервер слишком долго не отвечает"));
  return g_strdup_printf(_("Нет связи с сервером: %s"), e->message);
}

typedef struct {
  gsize max;
  OdGetCb cb;
  gpointer data;
  SoupMessage *msg;
  SoupSession *session;
  GInputStream *in;
  GByteArray *buf;
  GCancellable *cancel, *outer;
  gulong outer_id;
  guint timer;
  GError *error;
} Get;

static void get_done(Get *g, gboolean ok) {
  GBytes *b = ok ? g_bytes_new(g->buf->data, g->buf->len) : NULL;
  const char *type = g->msg ? soup_message_headers_get_content_type(soup_message_get_response_headers(g->msg), NULL) : NULL;
  if (g->timer) g_source_remove(g->timer);
  if (g->outer) { g_cancellable_disconnect(g->outer, g->outer_id); }
  g->cb(b, type, g->msg ? soup_message_get_status(g->msg) : 0, g->data);
  if (b) g_bytes_unref(b);
  g_clear_object(&g->in);
  g_clear_object(&g->msg);
  g_clear_object(&g->session);
  g_clear_object(&g->cancel);
  g_clear_object(&g->outer);
  g_clear_error(&g->error);
  g_byte_array_unref(g->buf);
  g_free(g);
}

static void get_more(Get *g);
static void get_read(GObject *src, GAsyncResult *res, gpointer data) {
  Get *g = data;
  GBytes *b = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), res, &g->error);
  if (!b) { get_done(g, FALSE); return; }
  gsize n = g_bytes_get_size(b);
  if (n) g_byte_array_append(g->buf, g_bytes_get_data(b, NULL), n);
  g_bytes_unref(b);
  if (!n) get_done(g, TRUE);
  else if (g->buf->len > g->max) get_done(g, FALSE);
  else get_more(g);
}
static void get_more(Get *g) { g_input_stream_read_bytes_async(g->in, 16384, G_PRIORITY_DEFAULT, g->cancel, get_read, g); }

static void get_sent(GObject *src, GAsyncResult *res, gpointer data) {
  Get *g = data;
  g->in = soup_session_send_finish(SOUP_SESSION(src), res, &g->error);
  if (g->in) get_more(g); else get_done(g, FALSE);
}

static gboolean get_timeout(gpointer data) { Get *g = data; g->timer = 0; g_cancellable_cancel(g->cancel); return G_SOURCE_REMOVE; }
static void chain_cancel(GCancellable *outer, GCancellable *inner) { g_cancellable_cancel(inner); }

static void http_get(OdService *s, const char *key, const char *url, gsize max, int ms, GCancellable *cancel, OdGetCb cb, gpointer data, gboolean redirects) {
  Get *g = g_new0(Get, 1);
  g->max = max; g->cb = cb; g->data = data;
  g->buf = g_byte_array_new();
  g->cancel = g_cancellable_new();
  char *real;
  Tls *tls;
  g->session = session_for(url, &real);
  g->msg = message_new(s, "GET", real, key, &tls);
  g_free(real);
  if (cancel) {
    g->outer = g_object_ref(cancel);
    g->outer_id = g_cancellable_connect(cancel, G_CALLBACK(chain_cancel), g_object_ref(g->cancel), g_object_unref);
  }
  if (!g->msg) { get_done(g, FALSE); return; }
  if (redirects) soup_message_remove_flags(g->msg, SOUP_MESSAGE_NO_REDIRECT);
  g->timer = g_timeout_add(ms, get_timeout, g);
  soup_session_send_async(g->session, g->msg, G_PRIORITY_DEFAULT, g->cancel, get_sent, g);
}

void od_http_get(const char *url, gsize max, GCancellable *cancel, OdGetCb cb, gpointer data) {
  http_get(NULL, NULL, url, max, 12000, cancel, cb, data, TRUE);
}

static JsonNode *parse_json(const char *s, gssize n) {
  JsonParser *p = json_parser_new();
  JsonNode *r = NULL;
  if (json_parser_load_from_data(p, s, n, NULL)) r = json_parser_steal_root(p);
  g_object_unref(p);
  return r;
}

static JsonNode *args_object(const char *args) {
  JsonNode *n = parse_json(args, -1);
  if (n && JSON_NODE_HOLDS_OBJECT(n)) return n;
  if (n) json_node_unref(n);
  n = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(n, json_object_new());
  return n;
}

static void set_obj(JsonObject *o, const char *k, JsonObject *v) { json_object_set_object_member(o, k, v); }
static void set_str(JsonObject *o, const char *k, const char *v) { json_object_set_string_member(o, k, v); }

static char *dump(JsonObject *o) {
  JsonNode *n = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(n, o);
  char *t = json_to_string(n, FALSE);
  json_node_unref(n);
  return t;
}

enum { DROP_THINK = 1, DROP_TEMP = 2, DROP_USAGE = 4, DROP_STREAM = 8, DROP_MAX = 16, NEW_MAX = 32, DROP_TRUNC = 64 };

typedef enum { W_OPENAI, W_OLLAMA, W_ANTHROPIC, W_GEMINI } Wire;

struct OdCall {
  OdService *s;
  char *store_id;
  char *system, *tag;
  GPtrArray *msgs;
  OdToolDef *tools;
  int n_tools, max_tokens;
  OdCallOps ops;
  gpointer data;
  char *body;
  SoupSession *session;
  SoupMessage *msg;
  Tls *tls;
  char *cert;
  GInputStream *in;
  GCancellable *cancel;
  GByteArray *line;
  gsize total;
  guint timer;
  gboolean dead, streaming, finished, got_any, key_loading;
  int tries, status;
  int again;
  guint wait;
  gboolean net_lost;
  guint sent;
  char *key;
  GString *text, *think, *pending;
  int tag_state;
  GPtrArray *calls;
  JsonArray *blocks;
  const char *think_field;
  JsonArray *details;
  int in_tokens, out_tokens;
  gboolean cut;
  char *stream_error;
  char *event_data;
};

typedef struct { int index; char *id, *name; GString *args; JsonObject *raw; } Acc;
static void acc_free(gpointer p) { Acc *a = p; g_free(a->id); g_free(a->name); g_string_free(a->args, TRUE); if (a->raw) json_object_unref(a->raw); g_free(a); }

int od_service_context(OdService *s) {
  OdModel *m = od_service_model(s);
  int has = m ? m->context : 0;
  if (s->context) return has && s->proto != OD_PROTO_OLLAMA ? MIN(s->context, MAX(has, 2048)) : s->context;
  if (s->proto == OD_PROTO_OLLAMA) return has ? MIN(has, 16384) : 16384;
  if (has) return has;
  return od_place(s->url) == OD_PLACE_INTERNET ? 64000 : 8192;
}

static JsonArray *tools_json(OdCall *c, Wire w) {
  JsonArray *a = json_array_new();
  for (int i = 0; i < c->n_tools; i++) {
    JsonObject *f = json_object_new(), *t;
    set_str(f, "name", c->tools[i].name);
    set_str(f, "description", c->tools[i].description);
    json_object_set_member(f, w == W_ANTHROPIC ? "input_schema" : "parameters", args_object(c->tools[i].schema));
    if (w == W_ANTHROPIC || w == W_GEMINI) t = f;
    else { t = json_object_new(); set_str(t, "type", "function"); set_obj(t, "function", f); }
    json_array_add_object_element(a, t);
  }
  return a;
}

static gboolean usable_raw(OdCall *c, OdMsg *m) { return m->raw && !g_strcmp0(m->raw_for, c->tag); }

static JsonArray *messages_openai(OdCall *c, Wire w) {
  JsonArray *a = json_array_new();
  JsonObject *o = json_object_new();
  set_str(o, "role", "system");
  set_str(o, "content", c->system);
  json_array_add_object_element(a, o);
  for (guint i = 0; i < c->msgs->len; i++) {
    OdMsg *m = c->msgs->pdata[i];
    if (m->role == OD_ASSISTANT && usable_raw(c, m)) { json_array_add_element(a, json_node_copy(m->raw)); continue; }
    o = json_object_new();
    set_str(o, "role", m->role == OD_USER ? "user" : m->role == OD_TOOL ? "tool" : "assistant");
    set_str(o, "content", m->text);
    if (m->role == OD_TOOL) { set_str(o, "tool_call_id", m->call_id ? m->call_id : ""); if (w == W_OLLAMA) set_str(o, "tool_name", m->name ? m->name : ""); }
    if (m->role == OD_ASSISTANT && m->calls->len) {
      JsonArray *t = json_array_new();
      for (guint k = 0; k < m->calls->len; k++) {
        OdToolCall *tc = m->calls->pdata[k];
        JsonObject *j = json_object_new(), *f = json_object_new();
        set_str(j, "id", tc->id);
        set_str(j, "type", "function");
        set_str(f, "name", tc->name);
        if (w == W_OLLAMA) json_object_set_member(f, "arguments", args_object(tc->args));
        else set_str(f, "arguments", tc->args);
        set_obj(j, "function", f);
        json_array_add_object_element(t, j);
      }
      json_object_set_array_member(o, "tool_calls", t);
    }
    json_array_add_object_element(a, o);
  }
  return a;
}

static JsonArray *messages_parts(OdCall *c, Wire w) {
  gboolean g = w == W_GEMINI;
  JsonArray *a = json_array_new(), *open = NULL;
  for (guint i = 0; i < c->msgs->len; i++) {
    OdMsg *m = c->msgs->pdata[i];
    if (m->role == OD_ASSISTANT) {
      open = NULL;
      JsonObject *o = json_object_new();
      set_str(o, "role", g ? "model" : "assistant");
      if (usable_raw(c, m)) json_object_set_member(o, g ? "parts" : "content", json_node_copy(m->raw));
      else {
        JsonArray *p = json_array_new();
        if (*m->text) { JsonObject *t = json_object_new(); if (!g) set_str(t, "type", "text"); set_str(t, "text", m->text); json_array_add_object_element(p, t); }
        for (guint k = 0; k < m->calls->len; k++) {
          OdToolCall *tc = m->calls->pdata[k];
          JsonObject *t = json_object_new();
          if (g) {
            JsonObject *f = json_object_new();
            set_str(f, "name", tc->name);
            json_object_set_member(f, "args", args_object(tc->args));
            set_obj(t, "functionCall", f);
            if (!k) set_str(t, "thoughtSignature", "skip_thought_signature_validator");
          } else {
            set_str(t, "type", "tool_use");
            set_str(t, "id", tc->id);
            set_str(t, "name", tc->name);
            json_object_set_member(t, "input", args_object(tc->args));
          }
          json_array_add_object_element(p, t);
        }
        if (!json_array_get_length(p)) { JsonObject *t = json_object_new(); if (!g) set_str(t, "type", "text"); set_str(t, "text", "…"); json_array_add_object_element(p, t); }
        json_object_set_array_member(o, g ? "parts" : "content", p);
      }
      json_array_add_object_element(a, o);
      continue;
    }
    if (!open) {
      JsonObject *o = json_object_new();
      set_str(o, "role", "user");
      open = json_array_new();
      json_object_set_array_member(o, g ? "parts" : "content", open);
      json_array_add_object_element(a, o);
    }
    JsonObject *t = json_object_new();
    if (m->role == OD_TOOL && g) {
      JsonObject *f = json_object_new(), *r = json_object_new();
      set_str(f, "name", m->name ? m->name : "tool");
      if (m->call_id && !g_str_has_prefix(m->call_id, "call_")) set_str(f, "id", m->call_id);
      set_str(r, m->failed ? "error" : "result", m->text);
      set_obj(f, "response", r);
      set_obj(t, "functionResponse", f);
    } else if (m->role == OD_TOOL) {
      set_str(t, "type", "tool_result");
      set_str(t, "tool_use_id", m->call_id ? m->call_id : "");
      set_str(t, "content", *m->text ? m->text : "(empty)");
      if (m->failed) json_object_set_boolean_member(t, "is_error", TRUE);
    } else {
      if (!g) set_str(t, "type", "text");
      set_str(t, "text", *m->text ? m->text : "…");
    }
    json_array_add_object_element(open, t);
  }
  return a;
}

static Wire wire_of(OdService *s) { return s->proto == OD_PROTO_OLLAMA ? W_OLLAMA : s->proto == OD_PROTO_ANTHROPIC ? W_ANTHROPIC : s->proto == OD_PROTO_GEMINI ? W_GEMINI : W_OPENAI; }

static JsonObject *kv(const char *k, const char *v) { JsonObject *o = json_object_new(); set_str(o, k, v); return o; }

static void think_openai(OdCall *c, JsonObject *o) {
  OdService *s = c->s;
  if (s->think == OD_THINK_AUTO || (s->drop & DROP_THINK)) return;
  gboolean on = s->think == OD_THINK_ON;
  const char *p = s->preset ? s->preset : "";
  c->sent |= DROP_THINK;
  if (!strcmp(p, "deepseek") || !strcmp(p, "zai")) set_obj(o, "thinking", kv("type", on ? "enabled" : "disabled"));
  else if (!strcmp(p, "qwen")) json_object_set_boolean_member(o, "enable_thinking", on);
  else if (!strcmp(p, "openrouter")) set_obj(o, "reasoning", kv("effort", on ? "medium" : "none"));
  else if (!strcmp(p, "together")) { JsonObject *r = json_object_new(); json_object_set_boolean_member(r, "enabled", on); set_obj(o, "reasoning", r); }
  else {
    set_str(o, "reasoning_effort", on ? "medium" : "none");
    if (od_place(s->url) != OD_PLACE_INTERNET) {
      JsonObject *k = json_object_new();
      json_object_set_boolean_member(k, "enable_thinking", on);
      set_obj(o, "chat_template_kwargs", k);
    }
  }
}

static char *build_body(OdCall *c, Wire w) {
  OdService *s = c->s;
  JsonObject *o = json_object_new();
  gboolean stream = !(s->drop & DROP_STREAM), temp = s->temperature >= 0 && !(s->drop & DROP_TEMP);
  int max = s->max_tokens ? s->max_tokens : c->max_tokens;
  c->sent = 0;
  if (w != W_GEMINI) set_str(o, "model", s->model ? s->model : "");
  if (w == W_OPENAI) {
    json_object_set_boolean_member(o, "stream", stream);
    if (stream) {
      c->sent |= DROP_STREAM;
      if (!(s->drop & DROP_USAGE)) {
        JsonObject *u = json_object_new();
        json_object_set_boolean_member(u, "include_usage", TRUE);
        set_obj(o, "stream_options", u);
        c->sent |= DROP_USAGE;
      }
    }
    if (max && !(s->drop & DROP_MAX)) {
      gboolean renamed = (s->drop & NEW_MAX) || !g_strcmp0(s->preset, "openai");
      json_object_set_int_member(o, renamed ? "max_completion_tokens" : "max_tokens", max);
      c->sent |= DROP_MAX;
    }
    if (temp) { json_object_set_double_member(o, "temperature", s->temperature); c->sent |= DROP_TEMP; }
    think_openai(c, o);
    json_object_set_array_member(o, "messages", messages_openai(c, w));
    if (c->n_tools) json_object_set_array_member(o, "tools", tools_json(c, w));
    if (!g_strcmp0(s->preset, "openrouter") && s->model && g_str_has_suffix(s->model, ":free")) {
      JsonObject *p = json_object_new(), *price = json_object_new();
      json_object_set_int_member(price, "prompt", 0);
      json_object_set_int_member(price, "completion", 0);
      set_obj(p, "max_price", price);
      set_obj(o, "provider", p);
    }
  } else if (w == W_OLLAMA) {
    json_object_set_boolean_member(o, "stream", TRUE);
    set_str(o, "keep_alive", "10m");
    if (!(s->drop & DROP_TRUNC)) { json_object_set_boolean_member(o, "truncate", FALSE); c->sent |= DROP_TRUNC; }
    JsonObject *op = json_object_new();
    json_object_set_int_member(op, "num_ctx", od_service_context(s));
    if (temp) json_object_set_double_member(op, "temperature", s->temperature);
    if (max) json_object_set_int_member(op, "num_predict", max);
    set_obj(o, "options", op);
    OdModel *m = od_service_model(s);
    if (s->think != OD_THINK_AUTO && !(s->drop & DROP_THINK) && !(m && m->thinking == 0)) { json_object_set_boolean_member(o, "think", s->think == OD_THINK_ON); c->sent |= DROP_THINK; }
    json_object_set_array_member(o, "messages", messages_openai(c, w));
    if (c->n_tools) json_object_set_array_member(o, "tools", tools_json(c, w));
  } else if (w == W_ANTHROPIC) {
    json_object_set_int_member(o, "max_tokens", max ? max : 8192);
    json_object_set_boolean_member(o, "stream", TRUE);
    set_str(o, "system", c->system);
    if (temp) { json_object_set_double_member(o, "temperature", s->temperature); c->sent |= DROP_TEMP; }
    if (s->think != OD_THINK_AUTO && !(s->drop & DROP_THINK)) {
      JsonObject *t = kv("type", s->think == OD_THINK_ON ? "adaptive" : "disabled");
      if (s->think == OD_THINK_ON) set_str(t, "display", "summarized");
      set_obj(o, "thinking", t);
      c->sent |= DROP_THINK;
    }
    json_object_set_array_member(o, "messages", messages_parts(c, w));
    if (c->n_tools) json_object_set_array_member(o, "tools", tools_json(c, w));
  } else {
    JsonObject *sys = json_object_new(), *g = json_object_new();
    JsonArray *p = json_array_new();
    json_array_add_object_element(p, kv("text", c->system));
    json_object_set_array_member(sys, "parts", p);
    set_obj(o, "systemInstruction", sys);
    json_object_set_array_member(o, "contents", messages_parts(c, w));
    if (c->n_tools) {
      JsonObject *t = json_object_new();
      JsonArray *ta = json_array_new();
      json_object_set_array_member(t, "functionDeclarations", tools_json(c, w));
      json_array_add_object_element(ta, t);
      json_object_set_array_member(o, "tools", ta);
    }
    if (max) json_object_set_int_member(g, "maxOutputTokens", max);
    if (temp) { json_object_set_double_member(g, "temperature", s->temperature); c->sent |= DROP_TEMP; }
    if (!(s->drop & DROP_THINK)) {
      JsonObject *t = json_object_new();
      json_object_set_boolean_member(t, "includeThoughts", s->think != OD_THINK_OFF);
      if (s->think == OD_THINK_OFF) set_str(t, "thinkingLevel", "LOW");
      set_obj(g, "thinkingConfig", t);
      c->sent |= DROP_THINK;
    }
    set_obj(o, "generationConfig", g);
  }
  return dump(o);
}

static void emit_text(OdCall *c, const char *s, gsize n) {
  if (!n) return;
  g_string_append_len(c->text, s, n);
  char *d = g_strndup(s, n);
  c->got_any = TRUE;
  if (c->ops.text) c->ops.text(d, c->data);
  g_free(d);
}

static void emit_think(OdCall *c, const char *s, gsize n) {
  if (!n) return;
  g_string_append_len(c->think, s, n);
  char *d = g_strndup(s, n);
  c->got_any = TRUE;
  if (c->ops.think) c->ops.think(d, c->data);
  g_free(d);
}

static void feed_text(OdCall *c, const char *s, gboolean end) {
  static const struct { const char *open, *close; } tags[] = {{"<think>", "</think>"}, {"<thinking>", "</thinking>"}, {"<|channel|>analysis<|message|>", "<|end|>"}};
  if (c->tag_state >= 10) { emit_text(c, s, strlen(s)); return; }
  g_string_append(c->pending, s);
  if (c->tag_state == 0) {
    const char *p = c->pending->str;
    while (*p && g_ascii_isspace(*p)) p++;
    if (!*p && !end) return;
    gboolean maybe = FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(tags); i++) {
      gsize l = strlen(tags[i].open), have = strlen(p);
      if (have >= l && !strncmp(p, tags[i].open, l)) {
        c->tag_state = 1 + i;
        char *rest = g_strdup(p + l);
        g_string_assign(c->pending, rest);
        g_free(rest);
        break;
      }
      if (have < l && !strncmp(p, tags[i].open, have)) maybe = TRUE;
    }
    if (!c->tag_state) {
      if (maybe && !end) return;
      c->tag_state = 10;
      emit_text(c, c->pending->str, c->pending->len);
      g_string_truncate(c->pending, 0);
      return;
    }
  }
  const char *close = tags[c->tag_state - 1].close, *at = strstr(c->pending->str, close);
  if (at) {
    emit_think(c, c->pending->str, at - c->pending->str);
    at += strlen(close);
    while (g_ascii_isspace(*at)) at++;
    c->tag_state = 10;
    emit_text(c, at, strlen(at));
    g_string_truncate(c->pending, 0);
    return;
  }
  gsize keep = end ? 0 : MIN(c->pending->len, strlen(close) - 1);
  while (keep && strncmp(c->pending->str + c->pending->len - keep, close, keep)) keep--;
  emit_think(c, c->pending->str, c->pending->len - keep);
  g_string_erase(c->pending, 0, c->pending->len - keep);
}

static Acc *acc_for(OdCall *c, int index, const char *id) {
  for (guint i = 0; i < c->calls->len; i++) {
    Acc *a = c->calls->pdata[i];
    if (a->index == index && !(id && *id && a->id && strcmp(a->id, id))) return a;
  }
  if (c->calls->len >= 64) return c->calls->pdata[63];
  Acc *a = g_new0(Acc, 1);
  a->index = index;
  a->args = g_string_new(NULL);
  g_ptr_array_add(c->calls, a);
  return a;
}

static void take_call(OdCall *c, JsonObject *t, int pos) {
  JsonObject *f = od_js_obj(t, "function");
  if (!f) f = t;
  const char *id = od_js_str(t, "id", NULL);
  int index = od_js_int(t, "index", od_js_int(f, "index", id || !c->calls->len ? (int)MAX(pos, (int)c->calls->len) : (int)c->calls->len - 1));
  Acc *a = acc_for(c, index, id);
  if (id && *id && !a->id) a->id = g_strdup(id);
  const char *n = od_js_str(f, "name", NULL);
  if (n && *n && !a->name) a->name = g_strdup(n);
  if (!a->raw) a->raw = json_object_ref(t);
  JsonNode *v = json_object_get_member(f, "arguments");
  if (v && JSON_NODE_HOLDS_OBJECT(v)) { char *s = json_to_string(v, FALSE); g_string_append(a->args, s); g_free(s); }
  else if (v) { const char *s = od_js_str(f, "arguments", ""); if (a->args->len + strlen(s) < MAX_LINE) g_string_append(a->args, s); }
  c->got_any = TRUE;
}

static void take_content(OdCall *c, JsonObject *d) {
  JsonArray *a = od_js_arr(d, "content");
  if (!a) { const char *s = od_js_str(d, "content", NULL); if (s && *s) feed_text(c, s, FALSE); return; }
  for (guint i = 0; i < json_array_get_length(a); i++) {
    JsonObject *p = od_js_at(a, i);
    JsonArray *t = od_js_arr(p, "thinking");
    for (guint k = 0; t && k < json_array_get_length(t); k++) { const char *s = od_js_str(od_js_at(t, k), "text", ""); emit_think(c, s, strlen(s)); }
    const char *s = t ? NULL : od_js_str(p, "text", NULL);
    if (s) feed_text(c, s, FALSE);
  }
}

static void on_openai(OdCall *c, JsonObject *o) {
  JsonObject *u = od_js_obj(o, "usage");
  if (u) { c->in_tokens = od_js_int(u, "prompt_tokens", c->in_tokens); c->out_tokens = od_js_int(u, "completion_tokens", c->out_tokens); }
  JsonObject *ch = od_js_at(od_js_arr(o, "choices"), 0);
  if (!ch) return;
  JsonObject *d = od_js_obj(ch, "delta");
  if (!d) d = od_js_obj(ch, "message");
  if (d) {
    static const char *const f[] = {"reasoning_content", "reasoning", "thinking"};
    for (int i = 0; i < 3; i++) {
      const char *t = od_js_str(d, f[i], NULL);
      if (t && *t) { c->think_field = f[i]; emit_think(c, t, strlen(t)); break; }
    }
    JsonArray *det = od_js_arr(d, "reasoning_details");
    for (guint i = 0; det && i < json_array_get_length(det); i++) json_array_add_element(c->details, json_node_copy(json_array_get_element(det, i)));
    take_content(c, d);
    JsonArray *t = od_js_arr(d, "tool_calls");
    for (guint i = 0; t && i < json_array_get_length(t); i++) if (od_js_at(t, i)) take_call(c, od_js_at(t, i), i);
  }
  const char *fin = od_js_str(ch, "finish_reason", NULL);
  if (fin) { c->finished = TRUE; if (!strcmp(fin, "length")) c->cut = TRUE; }
}

static void on_ollama(OdCall *c, JsonObject *o) {
  JsonObject *m = od_js_obj(o, "message");
  const char *t = od_js_str(m, "thinking", NULL);
  if (t && *t) { c->think_field = "thinking"; emit_think(c, t, strlen(t)); }
  t = od_js_str(m, "content", NULL);
  if (t && *t) feed_text(c, t, FALSE);
  JsonArray *a = od_js_arr(m, "tool_calls");
  for (guint i = 0; a && i < json_array_get_length(a); i++) {
    JsonObject *j = od_js_at(a, i);
    if (!j) continue;
    json_object_remove_member(j, "index");
    if (od_js_obj(j, "function")) json_object_remove_member(od_js_obj(j, "function"), "index");
    if (!json_object_has_member(j, "id")) { char *id = g_strdup_printf("call_%08x", g_random_int()); set_str(j, "id", id); g_free(id); }
    take_call(c, j, c->calls->len);
  }
  if (od_js_bool(o, "done", FALSE)) {
    c->finished = TRUE;
    c->in_tokens = od_js_int(o, "prompt_eval_count", 0);
    c->out_tokens = od_js_int(o, "eval_count", 0);
    if (!g_strcmp0(od_js_str(o, "done_reason", ""), "length")) c->cut = TRUE;
  }
}

static void on_anthropic(OdCall *c, JsonObject *o) {
  const char *t = od_js_str(o, "type", "");
  if (!strcmp(t, "message_start")) c->in_tokens = od_js_int(od_js_obj(od_js_obj(o, "message"), "usage"), "input_tokens", 0);
  else if (!strcmp(t, "content_block_start") && od_js_obj(o, "content_block")) {
    JsonObject *b = od_js_obj(o, "content_block");
    json_array_add_object_element(c->blocks, json_object_ref(b));
    if (!strcmp(od_js_str(b, "type", ""), "tool_use")) {
      Acc *a = acc_for(c, od_js_int(o, "index", c->calls->len), od_js_str(b, "id", NULL));
      a->id = g_strdup(od_js_str(b, "id", NULL));
      a->name = g_strdup(od_js_str(b, "name", NULL));
    }
    const char *first = od_js_str(b, "text", "");
    if (*first) feed_text(c, first, FALSE);
  } else if (!strcmp(t, "content_block_delta")) {
    JsonObject *d = od_js_obj(o, "delta");
    guint n = json_array_get_length(c->blocks);
    JsonObject *b = n ? od_js_at(c->blocks, n - 1) : NULL;
    static const char *const f[] = {"text", "thinking", "signature"};
    for (int i = 0; b && i < 3; i++) {
      const char *s = od_js_str(d, f[i], NULL);
      if (!s) continue;
      char *all = g_strconcat(od_js_str(b, f[i], ""), s, NULL);
      set_str(b, f[i], all);
      g_free(all);
      if (i == 0) feed_text(c, s, FALSE);
      if (i == 1) emit_think(c, s, strlen(s));
    }
    const char *j = od_js_str(d, "partial_json", NULL);
    if (j) { Acc *a = acc_for(c, od_js_int(o, "index", 0), NULL); if (a->args->len + strlen(j) < MAX_LINE) g_string_append(a->args, j); c->got_any = TRUE; }
  } else if (!strcmp(t, "content_block_stop")) {
    guint n = json_array_get_length(c->blocks);
    JsonObject *b = n ? od_js_at(c->blocks, n - 1) : NULL;
    if (b && !strcmp(od_js_str(b, "type", ""), "tool_use") && c->calls->len)
      json_object_set_member(b, "input", args_object(((Acc *)c->calls->pdata[c->calls->len - 1])->args->str));
  } else if (!strcmp(t, "message_delta")) {
    c->out_tokens = od_js_int(od_js_obj(o, "usage"), "output_tokens", 0);
    const char *r = od_js_str(od_js_obj(o, "delta"), "stop_reason", "");
    if (!strcmp(r, "max_tokens")) c->cut = TRUE;
  } else if (!strcmp(t, "message_stop")) c->finished = TRUE;
}

static void on_gemini(OdCall *c, JsonObject *o) {
  JsonObject *u = od_js_obj(o, "usageMetadata"), *cand = od_js_at(od_js_arr(o, "candidates"), 0);
  if (u) { c->in_tokens = od_js_int(u, "promptTokenCount", c->in_tokens); c->out_tokens = od_js_int(u, "candidatesTokenCount", c->out_tokens); }
  const char *block = od_js_str(od_js_obj(o, "promptFeedback"), "blockReason", NULL);
  if (block && !c->stream_error) c->stream_error = g_strdup_printf(_("Сервис отказался отвечать (%s)"), block);
  JsonArray *p = od_js_arr(od_js_obj(cand, "content"), "parts");
  for (guint i = 0; p && i < json_array_get_length(p); i++) {
    JsonObject *t = od_js_at(p, i), *f = od_js_obj(t, "functionCall");
    if (!t) continue;
    const char *s = od_js_str(t, "text", NULL);
    guint n = json_array_get_length(c->blocks);
    JsonObject *last = n ? od_js_at(c->blocks, n - 1) : NULL;
    gboolean th = od_js_bool(t, "thought", FALSE);
    if (s && last && od_js_str(last, "text", NULL) && od_js_bool(last, "thought", FALSE) == th && !json_object_has_member(last, "thoughtSignature") && !json_object_has_member(t, "thoughtSignature")) {
      char *all = g_strconcat(od_js_str(last, "text", ""), s, NULL);
      set_str(last, "text", all);
      g_free(all);
    } else json_array_add_object_element(c->blocks, json_object_ref(t));
    if (s && th) emit_think(c, s, strlen(s));
    else if (s) feed_text(c, s, FALSE);
    if (f) {
      Acc *a = acc_for(c, c->calls->len, NULL);
      a->id = g_strdup(od_js_str(f, "id", NULL));
      a->name = g_strdup(od_js_str(f, "name", NULL));
      JsonNode *v = json_object_get_member(f, "args");
      char *j = v && JSON_NODE_HOLDS_OBJECT(v) ? json_to_string(v, FALSE) : g_strdup("{}");
      g_string_assign(a->args, j);
      g_free(j);
      c->got_any = TRUE;
    }
  }
  const char *fin = od_js_str(cand, "finishReason", NULL);
  if (fin) { c->finished = TRUE; if (!strcmp(fin, "MAX_TOKENS")) c->cut = TRUE; }
}

static void on_event(OdCall *c, const char *json, gsize n) {
  if (n == 6 && !strncmp(json, "[DONE]", 6)) { c->finished = TRUE; return; }
  JsonNode *node = parse_json(json, n);
  if (node && JSON_NODE_HOLDS_OBJECT(node)) {
    JsonObject *o = json_node_get_object(node);
    if (json_object_has_member(o, "error") && !json_node_is_null(json_object_get_member(o, "error"))) {
      g_free(c->stream_error);
      c->stream_error = error_text(node);
      if (!c->stream_error) c->stream_error = g_strdup(_("Сервер сообщил об ошибке"));
    } else switch (wire_of(c->s)) {
    case W_OPENAI: on_openai(c, o); break;
    case W_OLLAMA: on_ollama(c, o); break;
    case W_ANTHROPIC: on_anthropic(c, o); break;
    case W_GEMINI: on_gemini(c, o); break;
    }
  }
  if (node) json_node_unref(node);
}

static void on_line(OdCall *c, const char *l, gsize n) {
  if (n && l[n - 1] == '\r') n--;
  if (wire_of(c->s) == W_OLLAMA) { if (n) on_event(c, l, n); return; }
  if (n < 5 || strncmp(l, "data:", 5)) return;
  l += 5; n -= 5;
  if (n && *l == ' ') { l++; n--; }
  if (n) on_event(c, l, n);
}

static GList *live;

static void call_really_free(OdCall *c) {
  live = g_list_remove(live, c);
  if (c->timer) g_source_remove(c->timer);
  if (c->wait) g_source_remove(c->wait);
  g_clear_object(&c->in);
  g_clear_object(&c->msg);
  g_clear_object(&c->session);
  g_clear_object(&c->cancel);
  od_service_free(c->s);
  for (int i = 0; i < c->n_tools; i++) { g_free((char *)c->tools[i].name); g_free((char *)c->tools[i].description); g_free((char *)c->tools[i].schema); }
  g_free(c->tools);
  g_free(c->store_id); g_free(c->system); g_free(c->tag); g_free(c->body); g_free(c->cert); g_free(c->stream_error);
  if (c->key) { memset(c->key, 0, strlen(c->key)); g_free(c->key); }
  g_byte_array_unref(c->line);
  g_string_free(c->text, TRUE); g_string_free(c->think, TRUE); g_string_free(c->pending, TRUE);
  g_ptr_array_unref(c->calls);
  g_ptr_array_unref(c->msgs);
  json_array_unref(c->blocks);
  json_array_unref(c->details);
  g_free(c);
}

static OdMsg *build_msg(OdCall *c) {
  Wire w = wire_of(c->s);
  if (!c->text->len && !c->think->len && !c->calls->len) return NULL;
  OdMsg *m = od_msg_new(OD_ASSISTANT, c->text->str);
  if (c->think->len) m->thinking = g_strdup(c->think->str);
  for (guint i = 0; i < c->calls->len; i++) {
    Acc *a = c->calls->pdata[i];
    if (a->name) od_msg_add_call(m, a->id, a->name, a->args->str);
  }
  m->raw_for = g_strdup(c->tag);
  if (w == W_ANTHROPIC || w == W_GEMINI) {
    if (!json_array_get_length(c->blocks)) return m;
    m->raw = json_node_new(JSON_NODE_ARRAY);
    json_node_set_array(m->raw, c->blocks);
    return m;
  }
  JsonObject *o = json_object_new();
  set_str(o, "role", "assistant");
  set_str(o, "content", c->text->str);
  if (c->think->len && c->think_field) set_str(o, c->think_field, c->think->str);
  if (json_array_get_length(c->details)) json_object_set_array_member(o, "reasoning_details", json_array_ref(c->details));
  if (m->calls->len) {
    JsonArray *t = json_array_new();
    for (guint i = 0, k = 0; i < c->calls->len; i++) {
      Acc *a = c->calls->pdata[i];
      if (!a->name) continue;
      OdToolCall *tc = m->calls->pdata[k++];
      JsonObject *j = a->raw ? json_object_ref(a->raw) : json_object_new(), *f = od_js_obj(j, "function");
      f = f ? json_object_ref(f) : json_object_new();
      json_object_remove_member(j, "index");
      set_str(j, "id", tc->id);
      set_str(j, "type", "function");
      set_str(f, "name", tc->name);
      if (w == W_OLLAMA) json_object_set_member(f, "arguments", args_object(tc->args));
      else set_str(f, "arguments", tc->args);
      set_obj(j, "function", f);
      json_array_add_object_element(t, j);
    }
    json_object_set_array_member(o, "tool_calls", t);
  }
  m->raw = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(m->raw, o);
  return m;
}

static void finish(OdCall *c, OdFail fail, char *error) {
  if (c->dead) { g_free(error); call_really_free(c); return; }
  if (c->timer) { g_source_remove(c->timer); c->timer = 0; }
  if (c->tag_state < 10 && (c->pending->len || c->tag_state)) feed_text(c, "", TRUE);
  OdReply r = {build_msg(c), fail, error, c->cert, c->in_tokens, c->out_tokens, c->cut};
  OdService *s = od_service_by_id(c->store_id);
  if (s) s->drop = c->s->drop;
  c->dead = TRUE;
  c->ops.done(&r, c->data);
  od_msg_free(r.msg);
  g_free(error);
  call_really_free(c);
}

static void send_now(OdCall *c);
static gboolean repeat(OdCall *c, int seconds);

static gboolean has_word(const char *t, const char *const *w) {
  char *low = t ? g_ascii_strdown(t, -1) : NULL;
  gboolean r = FALSE;
  for (; low && *w && !r; w++) r = strstr(low, *w) != NULL;
  g_free(low);
  return r;
}

static gboolean adapt(OdCall *c, const char *err) {
  static const char *const think[] = {"think", "reason", "effort", "chat_template", NULL}, *const temp[] = {"temperature", NULL},
      *const usage[] = {"stream_options", "include_usage", NULL}, *const stream[] = {"'stream'", "\"stream\"", "streaming", NULL},
      *const max[] = {"max_tokens", "max_completion_tokens", NULL}, *const trunc[] = {"truncate", NULL};
  guint d = c->s->drop, add = 0;
  if ((c->sent & DROP_USAGE) && has_word(err, usage)) add = DROP_USAGE;
  else if ((c->sent & DROP_MAX) && has_word(err, max)) add = (d & NEW_MAX) || !has_word(err, (const char *const[]){"max_completion_tokens", NULL}) ? DROP_MAX : NEW_MAX;
  else if ((c->sent & DROP_TEMP) && has_word(err, temp)) add = DROP_TEMP;
  else if ((c->sent & DROP_THINK) && has_word(err, think)) add = DROP_THINK;
  else if ((c->sent & DROP_TRUNC) && has_word(err, trunc)) add = DROP_TRUNC;
  else if ((c->sent & DROP_STREAM) && has_word(err, stream)) add = DROP_STREAM;
  else if (c->sent & DROP_THINK) add = DROP_THINK;
  else if (c->sent & DROP_USAGE) add = DROP_USAGE;
  if (!add || c->tries > 5) return FALSE;
  c->s->drop |= add;
  return TRUE;
}

static gboolean too_long(const char *e) {
  return has_word(e, (const char *const[]){"context length", "context_length", "exceed_context", "maximum context", "context size", "context window", "too many tokens", "prompt is too long", "input is too long", NULL});
}

static void http_failed(OdCall *c) {
  if (c->status == 502 || c->status == 503 || c->status == 504 || c->status == 429) {
    const char *ra = soup_message_headers_get_one(soup_message_get_response_headers(c->msg), "Retry-After");
    gint64 sec = ra ? g_ascii_strtoll(ra, NULL, 10) : 0;
    if ((c->status != 429 || (ra && sec >= 1)) && sec <= 8 && repeat(c, (int)sec)) return;
  }
  char *e = body_error((char *)c->line->data, c->line->len);
  gboolean local = c->status == 400 || c->status == 422 || c->status == 500 || c->status == 501;
  if (local && !c->got_any && !too_long(e)) {
    if (c->n_tools && has_word(e, (const char *const[]){"tool", "function call", "function_call", "jinja", NULL}) && !has_word(e, (const char *const[]){"tool_call_id", NULL})) {
      finish(c, OD_FAIL_NO_TOOLS, e);
      return;
    }
    if (c->status != 500 && adapt(c, e)) { g_free(e); send_now(c); return; }
  }
  OdFail f;
  char *t = describe_http(c->status, e, &f);
  if (c->status == 404 && c->s->model && g_str_has_suffix(c->s->model, ":free")) {
    g_free(t);
    t = g_strdup(_("Этой модели больше нет бесплатно (HTTP 404). Docs не переключается на платную: выберите другую модель с «:free»."));
  }
  if (too_long(e)) f = OD_FAIL_CONTEXT;
  g_free(e);
  finish(c, f, t);
}

static void end_of_stream(OdCall *c) {
  if (c->status >= 300 || c->status < 200) { http_failed(c); return; }
  if (c->line->len) {
    if (c->streaming) on_line(c, (char *)c->line->data, c->line->len);
    else on_event(c, (char *)c->line->data, c->line->len);
  }
  if (c->stream_error) {
    char *e = g_steal_pointer(&c->stream_error);
    if (!c->got_any && c->n_tools && has_word(e, (const char *const[]){"does not support tools", NULL})) { finish(c, OD_FAIL_NO_TOOLS, e); return; }
    finish(c, too_long(e) ? OD_FAIL_CONTEXT : OD_FAIL_OTHER, e);
    return;
  }
  if (!c->finished && !c->got_any) { finish(c, OD_FAIL_OTHER, g_strdup(_("Сервер прислал пустой ответ"))); return; }
  if (!c->finished && c->streaming) { finish(c, OD_FAIL_NETWORK, g_strdup(_("Связь оборвалась, ответ получен не полностью"))); return; }
  finish(c, OD_FAIL_NONE, NULL);
}

static void read_more(OdCall *c);

static gboolean on_silence(gpointer data) {
  OdCall *c = data;
  c->timer = 0;
  c->tries = 99;
  g_cancellable_cancel(c->cancel);
  return G_SOURCE_REMOVE;
}
static void arm(OdCall *c) {
  if (c->timer) g_source_remove(c->timer);
  c->timer = g_timeout_add_seconds(MAX(10, c->s->timeout), on_silence, c);
}

static gboolean again_now(gpointer data) { OdCall *c = data; c->wait = 0; send_now(c); return G_SOURCE_REMOVE; }

static gboolean repeat(OdCall *c, int seconds) {
  if (c->got_any || c->again >= 2 || c->tries == 99 || c->net_lost || od_net_offline()) return FALSE;
  c->again++;
  if (c->timer) { g_source_remove(c->timer); c->timer = 0; }
  c->wait = g_timeout_add(seconds > 0 ? seconds * 1000 : c->again == 1 ? 1500 : 4000, again_now, c);
  return TRUE;
}

static gboolean passing(GError *e) {
  static const int io[] = {G_IO_ERROR_CONNECTION_CLOSED, G_IO_ERROR_BROKEN_PIPE, G_IO_ERROR_NETWORK_UNREACHABLE, G_IO_ERROR_HOST_UNREACHABLE, G_IO_ERROR_TIMED_OUT, G_IO_ERROR_PARTIAL_INPUT};
  if (g_error_matches(e, G_RESOLVER_ERROR, G_RESOLVER_ERROR_TEMPORARY_FAILURE)) return TRUE;
  for (guint i = 0; i < G_N_ELEMENTS(io); i++) if (g_error_matches(e, G_IO_ERROR, io[i])) return TRUE;
  return e->domain == SOUP_SESSION_ERROR;
}

static char *lost_text(OdCall *c) {
  return g_strdup(c->got_any ? _("Сеть пропала, ответ получен не полностью. Когда она вернётся, нажмите «Ещё раз».")
                             : _("Сеть пропала. Когда она вернётся, нажмите «Ещё раз»."));
}

static void fail_gerror(OdCall *c, GError *e) {
  OdFail f = OD_FAIL_NETWORK;
  char *t;
  if (c->net_lost) t = lost_text(c);
  else if (c->tries == 99) t = g_strdup(_("Сервер слишком долго не отвечает"));
  else if (passing(e) && repeat(c, 0)) { g_error_free(e); return; }
  else if (od_net_offline() && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) t = lost_text(c);
  else t = describe_gerror(e, &f, c->s->url);
  g_error_free(e);
  finish(c, f, t);
}

static guint lost_wait;
static gboolean lost_check(gpointer d) {
  lost_wait = 0;
  if (!od_net_offline()) return G_SOURCE_REMOVE;
  for (GList *l = live; l; l = l->next) {
    OdCall *c = l->data;
    if (c->dead || c->net_lost) continue;
    c->net_lost = TRUE;
    if (c->wait) { g_source_remove(c->wait); c->wait = 0; finish(c, OD_FAIL_NETWORK, lost_text(c)); return lost_check(d); }
    g_cancellable_cancel(c->cancel);
  }
  return G_SOURCE_REMOVE;
}
static void network_changed(GNetworkMonitor *m, gboolean up, gpointer d) {
  if (od_net_offline() && live && !lost_wait) lost_wait = g_timeout_add_seconds(3, lost_check, NULL);
}

static void got_data(GObject *src, GAsyncResult *res, gpointer data) {
  OdCall *c = data;
  GError *e = NULL;
  GBytes *b = g_input_stream_read_bytes_finish(G_INPUT_STREAM(src), res, &e);
  if (c->dead) { if (b) g_bytes_unref(b); g_clear_error(&e); call_really_free(c); return; }
  if (!b) { fail_gerror(c, e); return; }
  gsize n;
  const char *p = g_bytes_get_data(b, &n);
  if (!n) { g_bytes_unref(b); end_of_stream(c); return; }
  arm(c);
  c->total += n;
  if (c->total > MAX_REPLY || c->line->len > MAX_LINE) {
    g_bytes_unref(b);
    finish(c, OD_FAIL_OTHER, g_strdup(_("Ответ сервера слишком большой")));
    return;
  }
  if (!c->streaming || c->status >= 300) g_byte_array_append(c->line, (const guint8 *)p, n);
  else {
    const char *end = p + n;
    while (p < end && !c->dead) {
      const char *nl = memchr(p, '\n', end - p);
      g_byte_array_append(c->line, (const guint8 *)p, (nl ? nl : end) - p);
      if (!nl) break;
      on_line(c, (char *)c->line->data, c->line->len);
      g_byte_array_set_size(c->line, 0);
      p = nl + 1;
    }
  }
  g_bytes_unref(b);
  if (c->dead) { call_really_free(c); return; }
  read_more(c);
}

static void read_more(OdCall *c) { g_input_stream_read_bytes_async(c->in, 16384, G_PRIORITY_DEFAULT, c->cancel, got_data, c); }

static void on_sent(GObject *src, GAsyncResult *res, gpointer data) {
  OdCall *c = data;
  GError *e = NULL;
  GInputStream *in = soup_session_send_finish(SOUP_SESSION(src), res, &e);
  if (c->tls && c->tls->seen && !c->cert) c->cert = g_strdup(c->tls->seen);
  if (c->dead) { g_clear_object(&in); g_clear_error(&e); call_really_free(c); return; }
  if (!in) { fail_gerror(c, e); return; }
  c->in = in;
  c->status = soup_message_get_status(c->msg);
  const char *type = soup_message_headers_get_content_type(soup_message_get_response_headers(c->msg), NULL);
  c->streaming = type && (strstr(type, "event-stream") || strstr(type, "ndjson"));
  if (!type && wire_of(c->s) == W_OLLAMA) c->streaming = TRUE;
  if (type && strstr(type, "html") && od_net_portal()) {
    finish(c, OD_FAIL_NETWORK, g_strdup(_("Сеть просит сначала войти: откройте браузер и пройдите страницу входа Wi-Fi.")));
    return;
  }
  arm(c);
  read_more(c);
}

static void send_now(OdCall *c) {
  Wire w = wire_of(c->s);
  c->tries++;
  g_clear_object(&c->in);
  g_clear_object(&c->msg);
  g_clear_object(&c->session);
  g_byte_array_set_size(c->line, 0);
  g_free(c->body);
  c->body = build_body(c, w);
  char *url;
  if (w == W_OLLAMA) url = join_url(c->s->url, "/api/chat");
  else if (w == W_ANTHROPIC) url = join_url(c->s->url, g_str_has_suffix(c->s->url, "/v1") ? "/messages" : "/v1/messages");
  else if (w == W_GEMINI) {
    char *id = g_uri_escape_string(c->s->model ? c->s->model : "", NULL, FALSE), *p = g_strdup_printf("/models/%s:streamGenerateContent?alt=sse", id);
    url = join_url(c->s->url, p);
    g_free(id); g_free(p);
  } else url = join_url(c->s->url, "/chat/completions");
  char *real;
  c->session = session_for(url, &real);
  c->msg = message_new(c->s, "POST", real, c->key, &c->tls);
  g_free(real); g_free(url);
  if (!c->msg) { finish(c, OD_FAIL_OTHER, g_strdup(_("Неверный адрес сервера"))); return; }
  GBytes *b = g_bytes_new(c->body, strlen(c->body));
  soup_message_set_request_body_from_bytes(c->msg, "application/json", b);
  g_bytes_unref(b);
  arm(c);
  soup_session_send_async(c->session, c->msg, G_PRIORITY_DEFAULT, c->cancel, on_sent, c);
}

static void got_key(const char *key, const char *error, gpointer data) {
  OdCall *c = data;
  c->key_loading = FALSE;
  if (c->dead) { call_really_free(c); return; }
  if (error) { finish(c, OD_FAIL_AUTH, g_strdup(error)); return; }
  c->key = g_strdup(key);
  send_now(c);
}

static gboolean start_idle(gpointer data) {
  OdCall *c = data;
  if (c->dead) { call_really_free(c); return G_SOURCE_REMOVE; }
  c->key_loading = TRUE;
  od_service_get_key(c->s, got_key, c);
  return G_SOURCE_REMOVE;
}

static OdMsg *msg_copy(OdMsg *m) {
  OdMsg *n = od_msg_new(m->role, m->text);
  n->thinking = g_strdup(m->thinking); n->call_id = g_strdup(m->call_id); n->name = g_strdup(m->name);
  n->failed = m->failed;
  n->raw = m->raw ? json_node_copy(m->raw) : NULL;
  n->raw_for = g_strdup(m->raw_for);
  for (guint i = 0; i < m->calls->len; i++) { OdToolCall *t = m->calls->pdata[i]; od_msg_add_call(n, t->id, t->name, t->args); }
  return n;
}

OdCall *od_call_start(OdService *s, const char *system, GPtrArray *msgs, const OdToolDef *tools, int n, int max_tokens, const OdCallOps *ops, gpointer data) {
  OdCall *c = g_new0(OdCall, 1);
  c->s = od_service_copy(s);
  c->s->drop = s->drop;
  c->store_id = g_strdup(s->id);
  c->tag = g_strdup_printf("%s/%s", s->id, s->model ? s->model : "");
  c->system = g_strdup(system);
  c->msgs = g_ptr_array_new_with_free_func(od_msg_free);
  for (guint i = 0; i < msgs->len; i++) g_ptr_array_add(c->msgs, msg_copy(msgs->pdata[i]));
  c->tools = g_new0(OdToolDef, MAX(1, n));
  for (int i = 0; i < n; i++) c->tools[i] = (OdToolDef){g_strdup(tools[i].name), g_strdup(tools[i].description), g_strdup(tools[i].schema)};
  c->n_tools = n;
  c->max_tokens = max_tokens;
  c->ops = *ops;
  c->data = data;
  c->cancel = g_cancellable_new();
  c->line = g_byte_array_new();
  c->text = g_string_new(NULL);
  c->think = g_string_new(NULL);
  c->pending = g_string_new(NULL);
  c->calls = g_ptr_array_new_with_free_func(acc_free);
  c->blocks = json_array_new();
  c->details = json_array_new();
  static gboolean watching;
  if (!watching) { watching = TRUE; g_signal_connect(g_network_monitor_get_default(), "network-changed", G_CALLBACK(network_changed), NULL); }
  live = g_list_prepend(live, c);
  g_idle_add(start_idle, c);
  return c;
}

void od_call_cancel(OdCall *c) {
  if (!c || c->dead) return;
  c->dead = TRUE;
  if (c->timer) { g_source_remove(c->timer); c->timer = 0; }
  if (c->wait) { call_really_free(c); return; }
  g_cancellable_cancel(c->cancel);
}

typedef struct { OdService *s; GCancellable *cancel; OdDoneCb cb; gpointer data; int step; char *key; OdModel *show; SoupMessage *msg; } Fetch;

static void fetch_end(Fetch *f, const char *error, OdFail fail, const char *cert) {
  if (!f->cancel || !g_cancellable_is_cancelled(f->cancel)) f->cb(error, fail, cert, f->data);
  g_clear_object(&f->cancel);
  if (f->key) { memset(f->key, 0, strlen(f->key)); g_free(f->key); }
  g_free(f);
}

static gboolean not_chat(const char *id) {
  static const char *const no[] = {"embed", "whisper", "tts", "dall-e", "moderation", "rerank", "transcri", "speech", "audio-", "image-", "-image", "imagen", "veo-", "sora", "bge-", "nomic-embed", "realtime", NULL};
  return has_word(id, no);
}

static OdModel *model_add(GPtrArray *list, const char *id) {
  if (!id || !*id || strlen(id) > 300 || list->len >= 600) return NULL;
  OdModel *m = g_new0(OdModel, 1);
  m->id = g_strdup(id);
  m->tools = m->vision = m->thinking = -1;
  g_ptr_array_add(list, m);
  return m;
}

static gboolean arr_has(JsonArray *a, const char *v) {
  for (guint i = 0; a && i < json_array_get_length(a); i++) {
    JsonNode *n = json_array_get_element(a, i);
    if (JSON_NODE_HOLDS_VALUE(n) && json_node_get_value_type(n) == G_TYPE_STRING && !strcmp(json_node_get_string(n), v)) return TRUE;
  }
  return FALSE;
}

static int safe_ctx(gint64 v) { return v > 0 && v < 100000000 ? (int)v : 0; }

static void parse_models(OdService *s, JsonNode *root, GPtrArray *out) {
  JsonObject *o = JSON_NODE_HOLDS_OBJECT(root) ? json_node_get_object(root) : NULL;
  JsonArray *a = o ? od_js_arr(o, "data") : JSON_NODE_HOLDS_ARRAY(root) ? json_node_get_array(root) : NULL;
  if (!a && o) a = od_js_arr(o, "models");
  for (guint i = 0; a && i < json_array_get_length(a); i++) {
    JsonObject *j = od_js_at(a, i);
    if (!j) continue;
    if (s->proto == OD_PROTO_OLLAMA) {
      JsonArray *cap = od_js_arr(j, "capabilities");
      const char *id = od_js_str(j, "model", od_js_str(j, "name", NULL));
      if (cap ? !arr_has(cap, "completion") : id && not_chat(id)) continue;
      OdModel *m = model_add(out, id);
      if (m && cap) { m->tools = arr_has(cap, "tools"); m->vision = arr_has(cap, "vision"); m->thinking = arr_has(cap, "thinking"); }
      continue;
    }
    if (s->proto == OD_PROTO_GEMINI) {
      const char *id = od_js_str(j, "name", "");
      if (!arr_has(od_js_arr(j, "supportedGenerationMethods"), "generateContent") || not_chat(id)) continue;
      OdModel *m = model_add(out, g_str_has_prefix(id, "models/") ? id + 7 : id);
      if (m) { m->name = g_strdup(od_js_str(j, "displayName", NULL)); m->context = safe_ctx(od_js_int(j, "inputTokenLimit", 0)); m->thinking = od_js_bool(j, "thinking", FALSE); m->tools = 1; }
      continue;
    }
    if (od_js_str(j, "key", NULL) && od_js_arr(j, "loaded_instances")) {
      if (strcmp(od_js_str(j, "type", "llm"), "llm")) continue;
      OdModel *m = model_add(out, od_js_str(j, "key", NULL));
      if (!m) continue;
      JsonObject *cap = od_js_obj(j, "capabilities"), *in = od_js_at(od_js_arr(j, "loaded_instances"), 0);
      m->name = g_strdup(od_js_str(j, "display_name", NULL));
      m->context = safe_ctx(od_js_int(od_js_obj(in, "config"), "context_length", 0));
      m->vision = od_js_bool(cap, "vision", FALSE);
      m->tools = od_js_bool(cap, "trained_for_tool_use", FALSE);
      m->thinking = od_js_obj(cap, "reasoning") != NULL;
      continue;
    }
    const char *id = od_js_str(j, "id", od_js_str(j, "name", NULL)), *type = od_js_str(j, "type", NULL);
    if (!id || not_chat(id) || (type && has_word(type, (const char *const[]){"embed", "image", "audio", "rerank", "moderation", NULL}))) continue;
    OdModel *m = model_add(out, id);
    if (!m) continue;
    m->name = g_strdup(od_js_str(j, "display_name", NULL));
    static const char *const ctx[] = {"context_length", "max_model_len", "max_context_length", "context_window", "max_context_window", "max_input_tokens", "context_size"};
    for (guint k = 0; k < G_N_ELEMENTS(ctx) && !m->context; k++) m->context = safe_ctx(od_js_int(j, ctx[k], 0));
    JsonArray *sup = od_js_arr(j, "supported_parameters"), *cap = od_js_arr(j, "capabilities"), *in = od_js_arr(od_js_obj(j, "architecture"), "input_modalities");
    if (sup) { m->tools = arr_has(sup, "tools"); m->thinking = arr_has(sup, "reasoning"); }
    if (cap) { m->tools = arr_has(cap, "tools"); m->thinking = arr_has(cap, "thinking"); m->vision = arr_has(cap, "vision"); }
    if (in) m->vision = arr_has(in, "image");
  }
}

static const char *models_path(OdService *s, int step, char **free_me) {
  *free_me = NULL;
  if (s->proto == OD_PROTO_OLLAMA) return *free_me = join_url(s->url, "/api/tags");
  if (s->proto == OD_PROTO_ANTHROPIC) return *free_me = join_url(s->url, g_str_has_suffix(s->url, "/v1") ? "/models?limit=1000" : "/v1/models?limit=1000");
  if (s->proto == OD_PROTO_GEMINI) return *free_me = join_url(s->url, "/models?pageSize=1000");
  if (!g_strcmp0(s->preset, "perplexity")) return "https://api.perplexity.ai/v1/models";
  if (!g_strcmp0(s->preset, "lmstudio") && !step && g_str_has_suffix(s->url, "/v1")) {
    char *root = g_strndup(s->url, strlen(s->url) - 3);
    *free_me = join_url(root, "/api/v1/models");
    g_free(root);
    return *free_me;
  }
  return *free_me = join_url(s->url, "/models");
}

static void fetch_go(Fetch *f);

static void ctx_got(GBytes *b, const char *type, int status, gpointer data) {
  Fetch *f = data;
  if (f->cancel && g_cancellable_is_cancelled(f->cancel)) { fetch_end(f, NULL, OD_FAIL_NONE, NULL); return; }
  JsonNode *n = b && status == 200 ? parse_json(g_bytes_get_data(b, NULL), g_bytes_get_size(b)) : NULL;
  if (n && JSON_NODE_HOLDS_OBJECT(n)) {
    JsonObject *o = json_node_get_object(n);
    int v = safe_ctx(od_js_int(od_js_obj(o, "default_generation_settings"), "n_ctx", od_js_int(o, "value", 0)));
    JsonObject *caps = od_js_obj(o, "chat_template_caps");
    for (guint i = 0; i < f->s->models->len; i++) {
      OdModel *m = f->s->models->pdata[i];
      if (v) m->context = v;
      if (caps && f->s->models->len == 1) m->tools = od_js_bool(caps, "supports_tools", TRUE);
    }
  }
  if (n) json_node_unref(n);
  fetch_end(f, NULL, OD_FAIL_NONE, NULL);
}

static void fetch_got(GBytes *b, const char *type, int status, gpointer data) {
  Fetch *f = data;
  if (f->cancel && g_cancellable_is_cancelled(f->cancel)) { fetch_end(f, NULL, OD_FAIL_NONE, NULL); return; }
  OdFail fail = OD_FAIL_NETWORK;
  if (status >= 200 && status < 300 && b) {
    JsonNode *n = parse_json(g_bytes_get_data(b, NULL), g_bytes_get_size(b));
    GPtrArray *list = g_ptr_array_new_with_free_func(od_model_free);
    if (n) { parse_models(f->s, n, list); json_node_unref(n); }
    if (!list->len && !f->step && !g_strcmp0(f->s->preset, "lmstudio")) { g_ptr_array_unref(list); f->step = 1; fetch_go(f); return; }
    g_ptr_array_unref(f->s->models);
    f->s->models = list;
    if (!list->len) { fetch_end(f, n ? _("Сервер отвечает, но в нём нет ни одной модели") : _("По этому адресу отвечает не ИИ-сервис"), OD_FAIL_OTHER, NULL); return; }
    const char *p = f->s->preset;
    gboolean llama = !g_strcmp0(p, "llamacpp"), kobold = !g_strcmp0(p, "koboldcpp");
    if (llama || kobold) {
      char *root = g_str_has_suffix(f->s->url, "/v1") ? g_strndup(f->s->url, strlen(f->s->url) - 3) : g_strdup(f->s->url);
      char *u = join_url(root, llama ? "/props" : "/api/extra/true_max_context_length");
      http_get(f->s, f->key, u, 4 << 20, 4000, f->cancel, ctx_got, f, FALSE);
      g_free(root); g_free(u);
      return;
    }
    fetch_end(f, NULL, OD_FAIL_NONE, NULL);
    return;
  }
  if (!f->step && !g_strcmp0(f->s->preset, "lmstudio")) { f->step = 1; fetch_go(f); return; }
  char *t;
  if (!status || !b) {
    char *h = od_url_host(f->s->url);
    Tls *tls = f->msg ? g_object_get_data(G_OBJECT(f->msg), "od-tls") : NULL;
    if (tls && tls->seen) { fetch_end(f, _("Не удалось проверить сертификат сервера"), OD_FAIL_TLS, tls->seen); g_free(h); return; }
    t = g_strdup_printf(_("%s не отвечает. Запущен ли сервер?"), h);
    g_free(h);
  } else {
    char *e = body_error(g_bytes_get_data(b, NULL), g_bytes_get_size(b));
    t = describe_http(status, e, &fail);
    g_free(e);
  }
  fetch_end(f, t, fail, NULL);
  g_free(t);
}

static void fetch_go(Fetch *f) {
  char *fr;
  const char *u = models_path(f->s, f->step, &fr);
  Get *g = g_new0(Get, 1);
  g->max = 24 << 20; g->cb = fetch_got; g->data = f;
  g->buf = g_byte_array_new();
  g->cancel = g_cancellable_new();
  char *real;
  Tls *tls;
  g->session = session_for(u, &real);
  g->msg = f->msg = message_new(f->s, "GET", real, f->key, &tls);
  g_free(real); g_free(fr);
  if (f->cancel) {
    g->outer = g_object_ref(f->cancel);
    g->outer_id = g_cancellable_connect(f->cancel, G_CALLBACK(chain_cancel), g_object_ref(g->cancel), g_object_unref);
  }
  if (!g->msg) { get_done(g, FALSE); return; }
  g_object_set_data(G_OBJECT(g->msg), "od-tls", tls);
  g->timer = g_timeout_add(20000, get_timeout, g);
  soup_session_send_async(g->session, g->msg, G_PRIORITY_DEFAULT, g->cancel, get_sent, g);
}

static void fetch_key(const char *key, const char *error, gpointer data) {
  Fetch *f = data;
  if (f->cancel && g_cancellable_is_cancelled(f->cancel)) { fetch_end(f, NULL, OD_FAIL_NONE, NULL); return; }
  if (error) { fetch_end(f, error, OD_FAIL_AUTH, NULL); return; }
  f->key = g_strdup(key);
  fetch_go(f);
}

void od_fetch_models(OdService *s, GCancellable *cancel, OdDoneCb cb, gpointer data) {
  if (od_service_is_cli(s)) { od_cli_probe(s, cancel, cb, data); return; }
  Fetch *f = g_new0(Fetch, 1);
  f->s = s; f->cb = cb; f->data = data;
  f->cancel = cancel ? g_object_ref(cancel) : NULL;
  od_service_get_key(s, fetch_key, f);
}

static const struct { const char *path; } steps[] = {{"/"}, {"/api/extra/version"}, {"/.well-known/localai.json"}, {"/api/v1/models"}, {"/v1/models"}, {"/v1/internal/model/info"}, {"/api/version"}, {NULL }};

typedef struct { char *root, *typed; int step, ms; gboolean alive, auth; GCancellable *cancel; OdProbeCb cb; gpointer data; } Probe;

static void probe_end(Probe *p, const char *preset, const char *path, gboolean key) {
  char *u = path ? join_url(p->root, path) : g_strdup(p->typed);
  if (!p->cancel || !g_cancellable_is_cancelled(p->cancel)) p->cb(preset, u, key, NULL, p->data);
  g_free(u);
  g_free(p->root); g_free(p->typed);
  g_clear_object(&p->cancel);
  g_free(p);
}

static void probe_go(Probe *p);

static void probe_got(GBytes *b, const char *type, int status, gpointer data) {
  Probe *p = data;
  if (p->cancel && g_cancellable_is_cancelled(p->cancel)) { g_free(p->root); g_free(p->typed); g_object_unref(p->cancel); g_free(p); return; }
  gsize n = 0;
  const char *t = b ? g_bytes_get_data(b, &n) : NULL;
  if (status) p->alive = TRUE;
  if (!status && !p->alive && !p->step) {
    if (!p->cancel || !g_cancellable_is_cancelled(p->cancel)) {
      char *h = od_url_host(p->root), *e = g_strdup_printf(_("%s не отвечает. Запущен ли сервер?"), h);
      p->cb(NULL, p->typed, FALSE, e, p->data);
      g_free(h); g_free(e);
    }
    g_free(p->root); g_free(p->typed); g_clear_object(&p->cancel); g_free(p);
    return;
  }
  gboolean ok = status == 200, auth = status == 401 || status == 403;
  JsonNode *node = ok && n ? parse_json(t, n) : NULL;
  JsonObject *o = node && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
  const char *found = NULL, *path = "/v1";
  gboolean key = FALSE;
  switch (p->step) {
  case 0: if (ok && n >= 17 && !strncmp(t, "Ollama is running", 17)) { found = "ollama"; path = ""; } break;
  case 1: if (!g_strcmp0(od_js_str(o, "result", NULL), "KoboldCpp")) { found = "koboldcpp"; key = od_js_bool(o, "protected", FALSE); } break;
  case 2: if (o && json_object_has_member(o, "endpoints")) found = "localai"; break;
  case 3: if (od_js_arr(o, "models") && !json_object_has_member(o, "data")) found = "lmstudio"; break;
  case 4: {
    const char *own = od_js_str(od_js_at(od_js_arr(o, "data"), 0), "owned_by", "");
    static const struct { const char *own, *preset; } map[] = {{"vllm", "vllm"}, {"docker", "docker"}, {"lemonade", "lemonade"}, {"llamacpp", "llamacpp"}, {"llama.cpp", "jan"}, {"mlx", "jan"}, {"remote", "jan"}, {"humanity", "gpt4all"}, {"library", "ollama"}};
    for (guint i = 0; i < G_N_ELEMENTS(map) && !found; i++) if (!strcmp(own, map[i].own)) found = map[i].preset;
    if (!found && od_js_arr(o, "data")) found = "custom";
    if (auth) p->auth = TRUE;
    if (found && !strcmp(found, "ollama")) found = "custom";
    break;
  }
  case 5: if (o && json_object_has_member(o, "model_name")) found = "textgen"; break;
  case 6: if (o && json_object_has_member(o, "deployment_id")) { found = "openwebui"; path = "/api/v1"; key = TRUE; } break;
  default:
    if (od_js_arr(o, "data") || auth) { found = "custom"; path = NULL; key = auth; }
    else if (p->auth) { found = "custom"; key = TRUE; }
    else if (o && od_js_arr(o, "models")) { found = "custom"; path = NULL; }
    break;
  }
  if (node) json_node_unref(node);
  if (found) { probe_end(p, found, path, key); return; }
  p->step++;
  if (p->step < (int)G_N_ELEMENTS(steps)) { probe_go(p); return; }
  if (!p->cancel || !g_cancellable_is_cancelled(p->cancel)) p->cb(NULL, p->typed, FALSE, _("По этому адресу отвечает не ИИ-сервис"), p->data);
  g_free(p->root); g_free(p->typed); g_clear_object(&p->cancel); g_free(p);
}

static void probe_go(Probe *p) {
  char *u = steps[p->step].path ? join_url(p->root, steps[p->step].path) : join_url(p->typed, "/models");
  http_get(NULL, NULL, u, 4 << 20, p->ms, p->cancel, probe_got, p, FALSE);
  g_free(u);
}

void od_probe(const char *url, GCancellable *cancel, OdProbeCb cb, gpointer data) {
  Probe *p = g_new0(Probe, 1);
  p->typed = g_strstrip(g_strdup(url));
  while (*p->typed && p->typed[strlen(p->typed) - 1] == '/') p->typed[strlen(p->typed) - 1] = 0;
  if (!strstr(p->typed, "://") && !g_str_has_prefix(p->typed, "unix:")) {
    char *probe = g_strconcat("http://", p->typed, NULL);
    if (od_place(probe) == OD_PLACE_INTERNET) { g_free(probe); probe = g_strconcat("https://", p->typed, NULL); }
    g_free(p->typed);
    p->typed = probe;
  }
  if (g_str_has_prefix(p->typed, "unix:")) p->root = g_strdup(p->typed);
  else {
    GUri *u = g_uri_parse(p->typed, G_URI_FLAGS_NONE, NULL);
    if (u) {
      p->root = g_uri_join(G_URI_FLAGS_NONE, g_uri_get_scheme(u), NULL, g_uri_get_host(u), g_uri_get_port(u), "", NULL, NULL);
      g_uri_unref(u);
    } else p->root = g_strdup(p->typed);
  }
  p->cancel = cancel ? g_object_ref(cancel) : NULL;
  p->ms = od_place(p->root) == OD_PLACE_DEVICE ? 1500 : 8000;
  p->cb = cb;
  p->data = data;
  const OdPreset *known = od_preset_for_url(p->typed);
  if (known && !known->local) { probe_end(p, known->id, NULL, TRUE); return; }
  probe_go(p);
}

typedef struct { int left; OdProbeCb cb; gpointer data; GCancellable *cancel; GHashTable *seen; } Local;
typedef struct { Local *l; int port; } LocalOne;

static void local_got(const char *preset, const char *url, gboolean key, const char *error, gpointer data) {
  LocalOne *o = data;
  Local *l = o->l;
  gboolean off = l->cancel && g_cancellable_is_cancelled(l->cancel);
  if (!off && preset && (strcmp(preset, "custom") || (o->port != 8080 && o->port != 8000 && o->port != 5000 && o->port != 3000)) && g_hash_table_add(l->seen, g_strdup(url))) {
    const char *name = preset;
    if (!strcmp(preset, "custom")) { int n; const OdPreset *p = od_presets(&n); for (int i = 0; i < n; i++) if (p[i].local && p[i].port == o->port) name = p[i].id; }
    l->cb(name, url, key, NULL, l->data);
  }
  g_free(o);
  if (--l->left) return;
  if (!l->cancel || !g_cancellable_is_cancelled(l->cancel)) l->cb(NULL, NULL, FALSE, NULL, l->data);
  g_hash_table_unref(l->seen);
  g_clear_object(&l->cancel);
  g_free(l);
}

void od_probe_local(GCancellable *cancel, OdProbeCb cb, gpointer data) {
  static const int ports[] = {11434, 1234, 9931, 8080, 8000, 1337, 5001, 5000, 4891, 12434, 13305, 3000};
  Local *l = g_new0(Local, 1);
  l->left = G_N_ELEMENTS(ports) + 1;
  l->cb = cb;
  l->data = data;
  l->cancel = cancel ? g_object_ref(cancel) : NULL;
  l->seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = 0; i < G_N_ELEMENTS(ports); i++) {
    LocalOne *o = g_new(LocalOne, 1);
    o->l = l;
    o->port = ports[i];
    char *u = g_strdup_printf("http://127.0.0.1:%d", ports[i]);
    od_probe(u, NULL, local_got, o);
    g_free(u);
  }
  LocalOne *o = g_new(LocalOne, 1);
  o->l = l;
  o->port = 0;
  local_got(NULL, NULL, FALSE, NULL, o);
}

gboolean od_net_offline(void) {
  GNetworkMonitor *m = g_network_monitor_get_default();
  return m && (!g_network_monitor_get_network_available(m) || g_network_monitor_get_connectivity(m) == G_NETWORK_CONNECTIVITY_LOCAL);
}

gboolean od_net_portal(void) {
  GNetworkMonitor *m = g_network_monitor_get_default();
  return m && g_network_monitor_get_connectivity(m) == G_NETWORK_CONNECTIVITY_PORTAL;
}
