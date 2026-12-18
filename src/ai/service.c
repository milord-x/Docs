#include "ai/service.h"
#include "ai/aidoc.h"
#include "ai/cli.h"
#include "i18n.h"
#include "util.h"
#include <glib/gstdio.h>
#include "platform/keys.h"
#include <string.h>

static const OdPreset presets[] = {
  {"ollama", "Ollama", "ollama", OD_PROTO_OLLAMA, "http://127.0.0.1:11434", TRUE, 11434},
  {"lmstudio", "LM Studio", "lmstudio", OD_PROTO_OPENAI, "http://127.0.0.1:1234/v1", TRUE, 1234},
  {"llamacpp", "llama.cpp", "llamacpp", OD_PROTO_OPENAI, "http://127.0.0.1:9931/v1", TRUE, 9931},
  {"jan", "Jan", "jan", OD_PROTO_OPENAI, "http://127.0.0.1:1337/v1", TRUE, 1337},
  {"koboldcpp", "KoboldCpp", "koboldcpp", OD_PROTO_OPENAI, "http://127.0.0.1:5001/v1", TRUE, 5001},
  {"vllm", "vLLM", "vllm", OD_PROTO_OPENAI, "http://127.0.0.1:8000/v1", TRUE, 8000},
  {"localai", "LocalAI", "localai", OD_PROTO_OPENAI, "http://127.0.0.1:8080/v1", TRUE, 8080},
  {"gpt4all", "GPT4All", "gpt4all", OD_PROTO_OPENAI, "http://127.0.0.1:4891/v1", TRUE, 4891},
  {"openwebui", "Open WebUI", "openwebui", OD_PROTO_OPENAI, "http://127.0.0.1:3000/api/v1", TRUE, 3000},
  {"docker", "Docker Model Runner", "docker", OD_PROTO_OPENAI, "http://127.0.0.1:12434/engines/v1", TRUE, 12434},
  {"lemonade", "Lemonade", "lemonade", OD_PROTO_OPENAI, "http://127.0.0.1:13305/v1", TRUE, 13305},
  {"textgen", "TextGen", NULL, OD_PROTO_OPENAI, "http://127.0.0.1:5000/v1", TRUE, 5000},
  {"opencode", "opencode", "opencode", OD_PROTO_ACP, "cli:opencode acp", FALSE, 0, "opencode auth login"},
  {"codex", "Codex", "openai", OD_PROTO_CODEX, "cli:codex app-server", FALSE, 0, "codex login"},
  {"claudecode", "Claude Code", "claude", OD_PROTO_CLAUDE, "cli:claude", FALSE, 0, "claude auth login"},
  {"geminicli", "Gemini CLI", "gemini", OD_PROTO_ACP, "cli:gemini --acp", FALSE, 0, "gemini"},
  {"qwencode", "Qwen Code", "qwen", OD_PROTO_ACP, "cli:qwen --acp", FALSE, 0, "qwen"},
  {"copilot", "GitHub Copilot", "github", OD_PROTO_ACP, "cli:copilot --acp", FALSE, 0, "copilot login"},
  {"goose", "Goose", "goose", OD_PROTO_ACP, "cli:goose acp", FALSE, 0, "goose configure"},
  {"kimicli", "Kimi CLI", "kimi", OD_PROTO_ACP, "cli:kimi acp", FALSE, 0, "kimi login"},
  {"openai", "OpenAI", "openai", OD_PROTO_OPENAI, "https://api.openai.com/v1", FALSE, 0, "https://platform.openai.com/api-keys"},
  {"anthropic", "Anthropic", "anthropic", OD_PROTO_ANTHROPIC, "https://api.anthropic.com", FALSE, 0, "https://platform.claude.com/settings/keys"},
  {"gemini", "Google Gemini", "gemini", OD_PROTO_GEMINI, "https://generativelanguage.googleapis.com/v1beta", FALSE, 0, "https://aistudio.google.com/apikey"},
  {"openrouter", "OpenRouter", "openrouter", OD_PROTO_OPENAI, "https://openrouter.ai/api/v1", FALSE, 0, "https://openrouter.ai/settings/keys"},
  {"mistral", "Mistral", "mistral", OD_PROTO_OPENAI, "https://api.mistral.ai/v1", FALSE, 0, "https://console.mistral.ai/api-keys"},
  {"deepseek", "DeepSeek", "deepseek", OD_PROTO_OPENAI, "https://api.deepseek.com/v1", FALSE, 0, "https://platform.deepseek.com/api_keys"},
  {"groq", "Groq", "groq", OD_PROTO_OPENAI, "https://api.groq.com/openai/v1", FALSE, 0, "https://console.groq.com/keys"},
  {"xai", "xAI", "xai", OD_PROTO_OPENAI, "https://api.x.ai/v1", FALSE, 0, "https://console.x.ai"},
  {"qwen", "Qwen", "qwen", OD_PROTO_OPENAI, "https://dashscope-intl.aliyuncs.com/compatible-mode/v1", FALSE, 0, "https://modelstudio.console.alibabacloud.com"},
  {"moonshot", "Kimi", "kimi", OD_PROTO_OPENAI, "https://api.moonshot.ai/v1", FALSE, 0, "https://platform.moonshot.ai/console/api-keys"},
  {"zai", "Z.ai", "zai", OD_PROTO_OPENAI, "https://api.z.ai/api/paas/v4", FALSE, 0, "https://z.ai/manage-apikey/apikey-list"},
  {"cerebras", "Cerebras", "cerebras", OD_PROTO_OPENAI, "https://api.cerebras.ai/v1", FALSE, 0, "https://cloud.cerebras.ai"},
  {"together", "Together AI", "together", OD_PROTO_OPENAI, "https://api.together.ai/v1", FALSE, 0, "https://api.together.ai/settings/api-keys"},
  {"fireworks", "Fireworks", "fireworks", OD_PROTO_OPENAI, "https://api.fireworks.ai/inference/v1", FALSE, 0, "https://app.fireworks.ai/settings/users/api-keys"},
  {"huggingface", "Hugging Face", "huggingface", OD_PROTO_OPENAI, "https://router.huggingface.co/v1", FALSE, 0, "https://huggingface.co/settings/tokens"},
  {"nvidia", "NVIDIA", "nvidia", OD_PROTO_OPENAI, "https://integrate.api.nvidia.com/v1", FALSE, 0, "https://build.nvidia.com/settings/api-keys"},
  {"sambanova", "SambaNova", "sambanova", OD_PROTO_OPENAI, "https://api.sambanova.ai/v1", FALSE, 0, "https://cloud.sambanova.ai/apis"},
  {"cohere", "Cohere", "cohere", OD_PROTO_OPENAI, "https://api.cohere.ai/compatibility/v1", FALSE, 0, "https://dashboard.cohere.com/api-keys"},
  {"perplexity", "Perplexity", "perplexity", OD_PROTO_OPENAI, "https://api.perplexity.ai/orchestrator/v1", FALSE, 0, "https://www.perplexity.ai/account/api/keys"},
};

const OdPreset *od_presets(int *n) { *n = G_N_ELEMENTS(presets); return presets; }

const OdPreset *od_preset(const char *id) {
  for (guint i = 0; id && i < G_N_ELEMENTS(presets); i++) if (!strcmp(presets[i].id, id)) return &presets[i];
  return NULL;
}

static char *host_of(const char *url, int *port) {
  GUri *u = url ? g_uri_parse(url, G_URI_FLAGS_SCHEME_NORMALIZE, NULL) : NULL;
  if (!u) return NULL;
  char *h = g_uri_get_host(u) ? g_ascii_strdown(g_uri_get_host(u), -1) : NULL;
  if (port) *port = g_uri_get_port(u);
  g_uri_unref(u);
  return h;
}

const OdPreset *od_preset_for_url(const char *url) {
  int port = 0;
  char *h = host_of(url, &port);
  const OdPreset *r = NULL;
  for (guint i = 0; h && i < G_N_ELEMENTS(presets) && !r; i++) {
    if (presets[i].local) {
      if (port == presets[i].port && port != 8080 && port != 8000 && port != 3000) r = &presets[i];
      continue;
    }
    if (presets[i].proto >= OD_PROTO_ACP) continue;
    char *p = host_of(presets[i].url, NULL);
    if (!g_strcmp0(p, h)) r = &presets[i];
    g_free(p);
  }
  g_free(h);
  return r;
}

void od_model_free(gpointer p) {
  OdModel *m = p;
  g_free(m->id); g_free(m->name);
  g_free(m);
}

static GPtrArray *all;
static char *current;

OdService *od_service_new(const char *preset) {
  const OdPreset *p = od_preset(preset);
  OdService *s = g_new0(OdService, 1);
  s->id = g_uuid_string_random();
  s->name = g_strdup(p ? p->name : _("Мой сервер"));
  s->preset = g_strdup(p ? p->id : "custom");
  s->proto = p ? p->proto : OD_PROTO_OPENAI;
  s->url = g_strdup(p ? p->url : "");
  s->temperature = -1;
  s->timeout = 180;
  s->models = g_ptr_array_new_with_free_func(od_model_free);
  s->agents = g_ptr_array_new_with_free_func(od_model_free);
  s->efforts = g_ptr_array_new_with_free_func(od_model_free);
  s->access = OD_CLI_ASK;
  if (s->proto >= OD_PROTO_ACP) s->model = g_strdup("default");
  return s;
}

void od_service_free(OdService *s) {
  if (!s) return;
  g_free(s->id); g_free(s->name); g_free(s->preset); g_free(s->url); g_free(s->model);
  g_free(s->key_header); g_free(s->headers); g_free(s->instructions); g_free(s->cert);
  g_free(s->agent); g_free(s->effort); g_free(s->folder);
  g_ptr_array_unref(s->models); g_ptr_array_unref(s->agents); g_ptr_array_unref(s->efforts);
  g_free(s);
}

static const char *const proto_names[] = {"openai", "ollama", "anthropic", "gemini", "acp", "codex", "claude-code"};

static void put(JsonObject *o, const char *k, const char *v) { if (v && *v) json_object_set_string_member(o, k, v); }

static JsonArray *list_json(GPtrArray *l) {
  JsonArray *a = json_array_new();
  for (guint i = 0; i < l->len && i < 600; i++) {
    OdModel *m = l->pdata[i];
    JsonObject *j = json_object_new();
    put(j, "id", m->id); put(j, "name", m->name);
    json_object_set_int_member(j, "context", m->context);
    json_object_set_int_member(j, "tools", m->tools);
    json_object_set_int_member(j, "vision", m->vision);
    json_object_set_int_member(j, "thinking", m->thinking);
    json_array_add_object_element(a, j);
  }
  return a;
}

static void list_from(GPtrArray *l, JsonArray *a) {
  for (guint i = 0; a && i < json_array_get_length(a); i++) {
    JsonObject *j = od_js_at(a, i);
    if (!j || !od_js_str(j, "id", NULL)) continue;
    OdModel *m = g_new0(OdModel, 1);
    m->id = g_strdup(od_js_str(j, "id", ""));
    m->name = g_strdup(od_js_str(j, "name", NULL));
    m->context = CLAMP(od_js_int(j, "context", 0), 0, 100000000);
    m->tools = od_js_int(j, "tools", -1); m->vision = od_js_int(j, "vision", -1); m->thinking = od_js_int(j, "thinking", -1);
    g_ptr_array_add(l, m);
  }
}

static JsonObject *to_json(OdService *s) {
  JsonObject *o = json_object_new();
  put(o, "id", s->id); put(o, "name", s->name); put(o, "preset", s->preset);
  put(o, "protocol", proto_names[s->proto]);
  put(o, "url", s->url); put(o, "model", s->model); put(o, "key_header", s->key_header); put(o, "headers", s->headers);
  put(o, "instructions", s->instructions); put(o, "certificate", s->cert);
  if (s->temperature >= 0) json_object_set_double_member(o, "temperature", s->temperature);
  if (s->max_tokens) json_object_set_int_member(o, "max_tokens", s->max_tokens);
  if (s->context) json_object_set_int_member(o, "context", s->context);
  json_object_set_int_member(o, "timeout", s->timeout);
  json_object_set_int_member(o, "think", s->think);
  json_object_set_int_member(o, "tools", s->tools);
  json_object_set_boolean_member(o, "insecure", s->insecure);
  json_object_set_boolean_member(o, "consent", s->consent);
  json_object_set_boolean_member(o, "has_key", s->has_key);
  json_object_set_boolean_member(o, "text_tools", s->text_tools);
  if (s->proto >= OD_PROTO_ACP) {
    put(o, "agent", s->agent); put(o, "effort", s->effort); put(o, "folder", s->folder);
    json_object_set_int_member(o, "access", s->access);
    json_object_set_boolean_member(o, "keep", s->keep);
    json_object_set_boolean_member(o, "others", s->others);
    json_object_set_array_member(o, "agents", list_json(s->agents));
    json_object_set_array_member(o, "efforts", list_json(s->efforts));
  }
  json_object_set_array_member(o, "models", list_json(s->models));
  return o;
}

static void take(char **dst, JsonObject *o, const char *k) {
  const char *v = od_js_str(o, k, NULL);
  if (v) { g_free(*dst); *dst = g_strdup(v); }
}

static OdService *from_json(JsonObject *o) {
  if (!od_js_str(o, "id", NULL) || !od_js_str(o, "url", NULL)) return NULL;
  OdService *s = od_service_new("custom");
  take(&s->id, o, "id"); take(&s->name, o, "name"); take(&s->preset, o, "preset"); take(&s->url, o, "url");
  take(&s->model, o, "model"); take(&s->key_header, o, "key_header"); take(&s->headers, o, "headers");
  take(&s->instructions, o, "instructions"); take(&s->cert, o, "certificate");
  for (guint i = 0; i < G_N_ELEMENTS(proto_names); i++) if (!strcmp(od_js_str(o, "protocol", "openai"), proto_names[i])) s->proto = i;
  s->temperature = od_js_num(o, "temperature", -1);
  s->max_tokens = CLAMP(od_js_int(o, "max_tokens", 0), 0, 10000000);
  s->context = CLAMP(od_js_int(o, "context", 0), 0, 100000000);
  s->timeout = CLAMP(od_js_int(o, "timeout", 180), 10, 3600);
  s->think = CLAMP(od_js_int(o, "think", 0), 0, 2);
  s->tools = CLAMP(od_js_int(o, "tools", 0), 0, 2);
  s->insecure = od_js_bool(o, "insecure", FALSE);
  s->consent = od_js_bool(o, "consent", FALSE);
  s->has_key = od_js_bool(o, "has_key", FALSE);
  s->text_tools = od_js_bool(o, "text_tools", FALSE);
  take(&s->agent, o, "agent"); take(&s->effort, o, "effort"); take(&s->folder, o, "folder");
  s->access = CLAMP(od_js_int(o, "access", OD_CLI_ASK), OD_CLI_READ, OD_CLI_FULL);
  s->keep = od_js_bool(o, "keep", FALSE);
  s->others = od_js_bool(o, "others", FALSE);
  list_from(s->agents, od_js_arr(o, "agents"));
  list_from(s->efforts, od_js_arr(o, "efforts"));
  list_from(s->models, od_js_arr(o, "models"));
  return s;
}

static char *store_path(void) { return g_build_filename(g_get_user_config_dir(), "docs", "ai.json", NULL); }

GPtrArray *od_services(void) {
  if (all) return all;
  all = g_ptr_array_new_with_free_func((GDestroyNotify)od_service_free);
  char *p = store_path();
  JsonParser *j = json_parser_new();
  if (json_parser_load_from_file(j, p, NULL)) {
    JsonNode *n = json_parser_get_root(j);
    JsonObject *o = n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
    JsonArray *a = od_js_arr(o, "services");
    for (guint i = 0; a && i < json_array_get_length(a); i++) {
      OdService *s = od_js_at(a, i) ? from_json(od_js_at(a, i)) : NULL;
      if (s) g_ptr_array_add(all, s);
    }
    current = g_strdup(od_js_str(o, "current", NULL));
  }
  g_object_unref(j);
  g_free(p);
  return all;
}

void od_services_save(void) {
  JsonObject *o = json_object_new();
  JsonArray *a = json_array_new();
  for (guint i = 0; i < od_services()->len; i++) json_array_add_object_element(a, to_json(all->pdata[i]));
  put(o, "current", current);
  json_object_set_array_member(o, "services", a);
  JsonNode *n = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(n, o);
  char *text = json_to_string(n, TRUE), *p = store_path(), *dir = g_path_get_dirname(p);
  json_node_unref(n);
  g_mkdir_with_parents(dir, 0700);
  GError *e = NULL;
  if (!g_file_set_contents_full(p, text, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &e)) {
    g_warning("ai.json: %s", e->message);
    g_error_free(e);
  }
  g_free(text); g_free(p); g_free(dir);
}

OdService *od_service_by_id(const char *id) {
  for (guint i = 0; id && i < od_services()->len; i++)
    if (!strcmp(((OdService *)all->pdata[i])->id, id)) return all->pdata[i];
  return NULL;
}

OdService *od_service_current(void) {
  OdService *s = od_service_by_id((od_services(), current));
  return s ? s : all->len ? all->pdata[0] : NULL;
}

void od_service_set_current(OdService *s) {
  od_services();
  g_free(current);
  current = g_strdup(s ? s->id : NULL);
  od_services_save();
  od_services_changed();
}

void od_service_add(OdService *s) {
  g_ptr_array_add(od_services(), s);
  od_services_save();
  od_services_changed();
}

OdService *od_service_copy(OdService *s) {
  JsonObject *o = to_json(s);
  OdService *c = from_json(o);
  json_object_unref(o);
  return c;
}

OdModel *od_service_model(OdService *s) {
  for (guint i = 0; s && s->model && i < s->models->len; i++)
    if (!strcmp(((OdModel *)s->models->pdata[i])->id, s->model)) return s->models->pdata[i];
  return NULL;
}

void od_service_remove(OdService *s) {
  od_service_set_key(s, NULL, NULL, NULL);
  od_service_logo_forget(s);
  g_ptr_array_remove(od_services(), s);
  od_services_save();
  od_services_changed();
}

typedef struct { GtkWidget *owner; OdServicesCb cb; gpointer data; } Watch;
static GList *watches;

static void watch_gone(GtkWidget *w, Watch *x) { watches = g_list_remove(watches, x); g_free(x); }

void od_services_watch(GtkWidget *owner, OdServicesCb cb, gpointer data) {
  Watch *x = g_new0(Watch, 1);
  *x = (Watch){owner, cb, data};
  watches = g_list_append(watches, x);
  g_signal_connect(owner, "destroy", G_CALLBACK(watch_gone), x);
}

void od_services_changed(void) {
  GList *copy = g_list_copy(watches);
  for (GList *l = copy; l; l = l->next)
    if (g_list_find(watches, l->data)) { Watch *x = l->data; x->cb(x->data); }
  g_list_free(copy);
}

static GHashTable *session_keys;

static GHashTable *session(void) {
  if (!session_keys) session_keys = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)od_key_free);
  return session_keys;
}

typedef struct { char *id; OdKeyCb cb; gpointer data; } KeyAsk;

static void key_found(char *key, GError *e, gpointer data) {
  KeyAsk *k = data;
  if (key) g_hash_table_replace(session(), g_strdup(k->id), g_strdup(key));
  k->cb(key, key ? NULL : e ? e->message : _("Ключ не найден в хранилище паролей. Введите его заново."), k->data);
  od_key_free(key);
  g_free(k->id);
  g_free(k);
}

void od_service_get_key(OdService *s, OdKeyCb cb, gpointer data) {
  const char *k = g_hash_table_lookup(session(), s->id);
  if (k || !s->has_key) { cb(k, NULL, data); return; }
  KeyAsk *a = g_new0(KeyAsk, 1);
  *a = (KeyAsk){g_strdup(s->id), cb, data};
  od_keystore_lookup(s->id, key_found, a);
}

void od_service_set_key(OdService *s, const char *key, OdKeyStored cb, gpointer data) {
  char *t = key ? g_strstrip(g_strdup(key)) : NULL;
  if (!t || !*t) {
    g_free(t);
    g_hash_table_remove(session(), s->id);
    od_keystore_clear(s->id);
    s->has_key = FALSE;
    if (cb) cb(TRUE, data);
    return;
  }
  s->has_key = TRUE;
  g_hash_table_replace(session(), g_strdup(s->id), g_strdup(t));
  char *label = g_strdup_printf("Docs: %s", s->name);
  od_keystore_store(s->id, label, t, cb, data);
  g_free(label);
  od_key_free(t);
}

OdPlace od_place(const char *url) {
  if (!url || g_str_has_prefix(url, "unix:")) return OD_PLACE_DEVICE;
  if (g_str_has_prefix(url, "cli:")) return OD_PLACE_INTERNET;
  char *h = host_of(url, NULL);
  if (!h) return OD_PLACE_INTERNET;
  OdPlace p = OD_PLACE_INTERNET;
  GInetAddress *a = g_inet_address_new_from_string(h);
  if (a) {
    const guint8 *b = g_inet_address_to_bytes(a);
    gboolean v4 = g_inet_address_get_family(a) == G_SOCKET_FAMILY_IPV4;
    if (g_inet_address_get_is_loopback(a)) p = OD_PLACE_DEVICE;
    else if (g_inet_address_get_is_site_local(a) || g_inet_address_get_is_link_local(a)) p = OD_PLACE_LAN;
    else if (v4 && b[0] == 100 && b[1] >= 64 && b[1] < 128) p = OD_PLACE_LAN;
    else if (!v4 && (b[0] & 0xfe) == 0xfc) p = OD_PLACE_LAN;
    g_object_unref(a);
  } else if (!strcmp(h, "localhost") || g_str_has_suffix(h, ".localhost")) p = OD_PLACE_DEVICE;
  else if (!strchr(h, '.') || g_str_has_suffix(h, ".local") || g_str_has_suffix(h, ".lan") || g_str_has_suffix(h, ".home.arpa") ||
           g_str_has_suffix(h, ".internal") || g_str_has_suffix(h, ".ts.net")) p = OD_PLACE_LAN;
  g_free(h);
  return p;
}

gboolean od_place_exposed_key(OdService *s) {
  return s->has_key && od_place(s->url) == OD_PLACE_INTERNET && s->url && g_ascii_strncasecmp(s->url, "https:", 6);
}

char *od_url_host(const char *url) {
  if (url && g_str_has_prefix(url, "unix:")) return g_strdup(url + 5);
  if (url && g_str_has_prefix(url, "cli:")) return g_strdup(url + 4);
  int port = -1;
  char *h = host_of(url, &port);
  if (!h) return g_strdup(url ? url : "");
  char *r = port > 0 ? g_strdup_printf(strchr(h, ':') ? "[%s]:%d" : "%s:%d", h, port) : g_strdup(h);
  g_free(h);
  return r;
}

void od_pasted_clear(OdPasted *p) {
  g_free(p->url); g_free(p->model); g_free(p->preset); g_free(p->name);
  od_key_free(p->key);
  memset(p, 0, sizeof *p);
}

static char *grab(const char *text, const char *re, int group) {
  GRegex *r = g_regex_new(re, G_REGEX_CASELESS | G_REGEX_MULTILINE, 0, NULL);
  GMatchInfo *m = NULL;
  char *v = NULL;
  if (r && g_regex_match(r, text, 0, &m)) v = g_match_info_fetch(m, group);
  if (m) g_match_info_free(m);
  if (r) g_regex_unref(r);
  if (v && !*v) g_clear_pointer(&v, g_free);
  return v;
}

static gboolean paste_parse(const char *text, OdPasted *o) {
#define SEP "[\"'`]?\\s*[:=]\\s*[\"'`]?"
#define VAL "([^\"'`\\s,;}]+)"
  o->url = grab(text, "(?:^|[^a-z])(?:[a-z_]*(?:base[_ -]?url|api[_ -]?base|endpoint|host|server|address|url|адрес|сервер))" SEP "((?:https?://|unix:)[^\"'`\\s,;}]+)", 1);
  if (!o->url) o->url = grab(text, "(https?://[^\"'`\\s,;}<>)]+|unix:/[^\"'`\\s,;}]+)", 1);
  if (!o->url) {
    char *h = grab(text, "(?:^|\\s)((?:[a-z0-9-]+\\.)*[a-z0-9-]+:\\d{2,5}(?:/\\S*)?)", 1);
    if (h) { o->url = g_strconcat("http://", h, NULL); g_free(h); }
  }
  o->key = grab(text, "(?:authorization\\s*:\\s*)?bearer\\s+([A-Za-z0-9._~+/=-]{8,})", 1);
  if (!o->key) o->key = grab(text, "x-api-key" SEP VAL, 1);
  if (!o->key) o->key = grab(text, "(?:[a-z_]*(?:api[_ -]?key|token|secret|ключ))" SEP VAL, 1);
  if (!o->key) o->key = grab(text, "\\b((?:sk|gsk|hf|nvapi|xai|csk|fw|pplx|AIza)[_-]?[A-Za-z0-9_-]{16,})", 1);
  o->model = grab(text, "(?:[a-z_]*model(?:[_ -]?(?:name|id))?|модель)" SEP VAL, 1);
  if (!o->url && o->key) {
    static const struct { const char *prefix, *preset; } k[] = {
      {"sk-ant-", "anthropic"}, {"sk-or-", "openrouter"}, {"gsk_", "groq"}, {"hf_", "huggingface"}, {"nvapi-", "nvidia"},
      {"xai-", "xai"}, {"csk-", "cerebras"}, {"fw_", "fireworks"}, {"pplx-", "perplexity"}, {"AIza", "gemini"}, {"sk-proj-", "openai"}};
    for (guint i = 0; i < G_N_ELEMENTS(k) && !o->preset; i++) if (g_str_has_prefix(o->key, k[i].prefix)) o->preset = g_strdup(k[i].preset);
    if (o->preset) o->url = g_strdup(od_preset(o->preset)->url);
  }
  if (o->url) {
    static const char *const tail[] = {"/chat/completions", "/completions", "/messages", "/api/chat", "/api/generate", "/api/tags", "/models", "/responses"};
    for (guint i = 0; i < G_N_ELEMENTS(tail); i++)
      if (g_str_has_suffix(o->url, tail[i])) o->url[strlen(o->url) - strlen(tail[i])] = 0;
    while (*o->url && o->url[strlen(o->url) - 1] == '/') o->url[strlen(o->url) - 1] = 0;
    const OdPreset *p = od_preset_for_url(o->url);
    if (p && !o->preset) o->preset = g_strdup(p->id);
    GUri *u = g_uri_parse(o->url, G_URI_FLAGS_HAS_PASSWORD, NULL);
    if (u && g_uri_get_userinfo(u)) {
      if (!o->key && g_uri_get_password(u)) o->key = g_strdup(g_uri_get_password(u));
      char *clean = g_uri_join(G_URI_FLAGS_NONE, g_uri_get_scheme(u), NULL, g_uri_get_host(u), g_uri_get_port(u), g_uri_get_path(u), NULL, NULL);
      g_free(o->url);
      o->url = clean;
    }
    if (u) g_uri_unref(u);
  }
  return o->url != NULL;
}

gboolean od_paste_parse(const char *text, OdPasted *o) {
  memset(o, 0, sizeof *o);
  if (!text || strlen(text) > 64 * 1024 || !g_utf8_validate(text, -1, NULL)) return FALSE;
  char *plain = g_malloc(strlen(text) + 1), *w = plain;
  for (const char *p = text; *p; p++) if (!(p[0] == '\\' && (p[1] == '"' || p[1] == '/'))) *w++ = *p;
  *w = 0;
  gboolean ok = paste_parse(plain, o);
  memset(plain, 0, strlen(plain));
  g_free(plain);
  return ok;
}
