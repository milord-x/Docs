#include "theme.h"
#include "ai/chat.h"
#include "ai/agent.h"
#include "ai/mdview.h"
#include "i18n.h"
#include "hint.h"
#include "ai/net.h"
#include "pixel/figure.h"
#include "pixel/px.h"
#include "settings.h"
#include "shell.h"
#include "mode.h"
#include "store.h"
#include "ui.h"
#include <math.h>
#include <string.h>

typedef struct { gboolean user; char *text, *model, *point; gint64 time; } Note;
static void note_free(gpointer p) { Note *n = p; g_free(n->text); g_free(n->model); g_free(n->point); g_free(n); }

typedef struct {
  OdChatOps ops;
  GtkWidget *root, *stars, *scroll, *list, *empty, *gate, *stack, *entry, *hint, *send, *chip, *chip_label, *sel_chip, *sel_label, *ring, *composer;
  GtkWidget *model_name, *model_logo;
  OdAgent *agent;
  OdDoc *doc;
  char *key;
  char *id;
  GtkWidget *past;
  GtkWidget *past_page, *past_list, *past_find, *past_count;
  gboolean past_on;
  guint past_wait;
  char *named;
  GtkWidget *offline, *offline_label;
  gulong net_id;
  GPtrArray *notes;
  GtkWidget *turn, *body, *md, *think_box, *think_text, *think_label, *think_icon, *think_rev, *wait, *steps, *step_icon, *step_row;
  GString *think;
  char *round_text;
  GString *answer;
  gint64 think_start;
  double think_s;
  GtkWidget *ask_card, *ask_buttons, *permit_buttons;
  gboolean stick, sel_off, creating, want_focus;
  guint follow, sel_id, gate_id, go_id, fit_id;
  OdFolder *folder;
  GtkWidget *f_chip, *f_label, *step_label, *entry_sw;
  char *go_path, *go_at;
  char *selection;
  char *pointed;
  cairo_surface_t *glass;
  gboolean glass_old, glass_busy;
  int pad;
} Chat;

static Chat *chat_of(GtkWidget *w) { return g_object_get_data(G_OBJECT(w), "od-chat"); }
static void refresh(Chat *c);
static void past_leave(Chat *c);
static gboolean needs_net(OdService *s);
static void offline_show(Chat *c);
static void ring_update(Chat *c);
static void update_send(Chat *c);
static void on_folder(GtkWidget *b, Chat *c);

static GtkWidget *lab(const char *s, const char *css) {
  GtkWidget *l = gtk_label_new(s);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  od_css(l, css);
  return l;
}

static gboolean follow_tick(GtkWidget *w, GdkFrameClock *k, gpointer data) {
  Chat *c = data;
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(c->scroll));
  double to = gtk_adjustment_get_upper(a) - gtk_adjustment_get_page_size(a), v = gtk_adjustment_get_value(a);
  if (!c->stick || fabs(to - v) < .6) {
    if (c->stick) gtk_adjustment_set_value(a, to);
    if (!od_agent_busy(c->agent) && !(c->md && od_md_busy(c->md))) { c->follow = 0; return G_SOURCE_REMOVE; }
    return G_SOURCE_CONTINUE;
  }
  gtk_adjustment_set_value(a, od_animations_enabled(w) ? v + (to - v) * .22 + .4 : to);
  return G_SOURCE_CONTINUE;
}
static void follow(Chat *c) { if (!c->follow && gtk_widget_get_mapped(c->scroll)) c->follow = gtk_widget_add_tick_callback(c->scroll, follow_tick, c, NULL); }
static void on_grow(gpointer c) { follow(c); }
static void on_height(GtkAdjustment *a, Chat *c) { if (c->stick) follow(c); }

static gboolean on_wheel(GtkWidget *w, GdkEventScroll *e, Chat *c) {
  GtkAdjustment *a = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(c->scroll));
  double dy = 0;
  if (e->direction == GDK_SCROLL_UP) dy = -1;
  else if (e->direction == GDK_SCROLL_DOWN) dy = 1;
  else dy = e->delta_y;
  if (dy < 0) c->stick = FALSE;
  else if (gtk_adjustment_get_value(a) + gtk_adjustment_get_page_size(a) > gtk_adjustment_get_upper(a) - 60) { c->stick = TRUE; follow(c); }
  return FALSE;
}

static void show_place(Chat *c, GtkWidget *view, const char *at) {
  char **p = g_strsplit(at, "|", 2);
  GError *e = NULL;
  if (c->doc && c->doc->ai && p[0] && *p[0] && !c->doc->ai->show(c->doc, p[0], p[1], &e)) od_toast(view, _("Это место уже не найти: документ изменился"));
  g_clear_error(&e);
  g_strfreev(p);
}

static gboolean go_now(gpointer data) {
  Chat *c = data;
  c->go_id = 0;
  if (c->doc && !g_strcmp0(c->doc->path, c->go_path)) show_place(c, c->root, c->go_at);
  g_clear_pointer(&c->go_path, g_free);
  g_clear_pointer(&c->go_at, g_free);
  return G_SOURCE_REMOVE;
}

static void go_to(Chat *c, const char *path, const char *at) {
  if (c->doc && !strcmp(c->doc->path, path)) { show_place(c, c->root, at); return; }
  if (!g_file_test(path, G_FILE_TEST_IS_REGULAR)) { od_toast(c->root, _("Этого документа больше нет на прежнем месте")); return; }
  g_free(c->go_path); g_free(c->go_at);
  c->go_path = g_strdup(path);
  c->go_at = g_strdup(at);
  c->ops.open(path, c->ops.data);
}

static void on_link(GtkWidget *view, const char *href, gpointer data) {
  Chat *c = data;
  if (g_str_has_prefix(href, "file:///")) {
    const char *cut = strrchr(href, '#');
    char *path = cut ? g_strndup(href + 7, cut - href - 7) : g_strdup(href + 7);
    if (od_shell_backend_for(path)) go_to(c, path, cut ? cut + 1 : "");
    g_free(path);
    return;
  }
  if (g_str_has_prefix(href, "doc:")) {
    char *at = NULL, *path = c->folder ? od_folder_resolve(c->folder, href + 4, &at) : NULL;
    const char *own = g_object_get_data(G_OBJECT(view), "od-doc");
    if (path) { go_to(c, path, at); g_free(path); g_free(at); return; }
    g_free(at);
    if (c->folder && own && c->doc && strcmp(own, c->doc->path)) { go_to(c, own, href + 4); return; }
  }
  if (!g_str_has_prefix(href, "doc:")) { od_open_link(view, href); return; }
  if (!c->doc || !c->doc->ai) return;
  show_place(c, view, href + 4);
}

static gboolean icon_back(gpointer icon) { od_icon_set_name(icon, "copy"); return G_SOURCE_REMOVE; }

static void on_copy(GtkWidget *b, gpointer d) {
  const char *t = g_object_get_data(G_OBJECT(b), "od-text");
  GRegex *l = g_regex_new("\\[([^\\]]*)\\]\\(doc:[^)]*\\)", 0, 0, NULL), *i = g_regex_new("\\{\\{[a-z0-9-]+\\}\\}\\s?", 0, 0, NULL);
  char *a = g_regex_replace(l, t, -1, 0, "\\1", 0, NULL), *x = g_regex_replace_literal(i, a, -1, 0, "", 0, NULL);
  gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), x, -1);
  g_regex_unref(l); g_regex_unref(i); g_free(a); g_free(x);
  od_icon_set_name(od_button_get_icon(b), "check");
  g_timeout_add_full(G_PRIORITY_DEFAULT, 1400, icon_back, g_object_ref(od_button_get_icon(b)), g_object_unref);
}

static void on_retry(GtkWidget *b, Chat *c);
static void on_again(GtkWidget *b, Chat *c) {
  const char *w = g_object_get_data(G_OBJECT(b), "od-point");
  if (w && !c->ops.point(w, c->ops.data)) od_toast(b, _("Эта кнопка сейчас не на экране"));
}

static GtkWidget *footer(Chat *c, Note *n, gboolean last) {
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2), *cp = od_button_new("copy", 16);
  od_css(h, "od-ai-foot");
  GDateTime *t = g_date_time_new_from_unix_local(n->time);
  char *clock = od_format_clock(t), *info = n->model && *n->model ? g_strdup_printf("%s  ·  %s", clock, n->model) : g_strdup(clock);
  GtkWidget *l = lab(info, "od-ai-meta");
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE);
  g_object_set_data_full(G_OBJECT(cp), "od-text", g_strdup(n->text), g_free);
  g_signal_connect(cp, "clicked", G_CALLBACK(on_copy), NULL);
  if (n->user) {
    gtk_widget_set_halign(h, GTK_ALIGN_END);
    gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(h), cp, FALSE, FALSE, 0);
  } else {
    gtk_box_pack_start(GTK_BOX(h), cp, FALSE, FALSE, 0);
    GtkWidget *r = od_button_new("refresh", 16);
    g_signal_connect(r, "clicked", G_CALLBACK(on_retry), c);
    gtk_box_pack_start(GTK_BOX(h), r, FALSE, FALSE, 0);
    if (!last) gtk_widget_set_no_show_all(r, TRUE);
    g_object_set_data(G_OBJECT(h), "od-retry", r);
    if (n->point) {
      GtkWidget *again = od_button_new_with_label("pointer", _("Показать снова"));
      od_css(again, "od-ai-again");
      g_object_set_data_full(G_OBJECT(again), "od-point", g_strdup(n->point), g_free);
      g_signal_connect(again, "clicked", G_CALLBACK(on_again), c);
      gtk_box_pack_start(GTK_BOX(h), again, FALSE, FALSE, 2);
    }
    gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 4);
  }
  g_date_time_unref(t);
  g_free(clock); g_free(info);
  gtk_widget_show_all(h);
  return h;
}

static void hide_old_retry(Chat *c) {
  GList *k = gtk_container_get_children(GTK_CONTAINER(c->list));
  for (GList *l = k; l; l = l->next) {
    GtkWidget *f = g_object_get_data(G_OBJECT(l->data), "od-foot"), *r = f ? g_object_get_data(G_OBJECT(f), "od-retry") : NULL;
    if (r) gtk_widget_hide(r);
  }
  g_list_free(k);
}

static void add_user(Chat *c, Note *n, const char *selection, gboolean animate) {
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  od_css(v, "od-ai-user");
  od_css(b, "od-ai-bubble");
  gtk_widget_set_halign(b, GTK_ALIGN_END);
  if (selection) {
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5), *l = lab(selection, "od-ai-meta");
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 30);
    gtk_box_pack_start(GTK_BOX(h), od_icon_new("cursor-text", 14), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(b), h, FALSE, FALSE, 0);
  }
  gtk_box_pack_start(GTK_BOX(b), od_rich_new_plain(n->text), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), b, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), footer(c, n, FALSE), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->list), v, FALSE, FALSE, 0);
  gtk_widget_show_all(v);
  if (animate) od_appear(v);
}

static void add_answer(Chat *c, Note *n, gboolean last) {
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *md = od_md_new(on_link, c), *f = footer(c, n, last);
  od_css(v, "od-ai-turn");
  gtk_box_pack_start(GTK_BOX(v), md, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), f, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->list), v, FALSE, FALSE, 0);
  g_object_set_data(G_OBJECT(v), "od-foot", f);
  gtk_widget_show_all(v);
  od_md_set(md, n->text, FALSE);
}

static Note *note_add(Chat *c, gboolean user, const char *text, const char *model) {
  Note *n = g_new0(Note, 1);
  n->user = user;
  n->text = g_strdup(text);
  n->model = g_strdup(model);
  n->time = g_get_real_time() / G_USEC_PER_SEC;
  g_ptr_array_add(c->notes, n);
  return n;
}

static char *key_for(Chat *c, OdDoc *d) {
  if (c->folder) {
    char *k = g_strconcat("folder:", od_folder_path(c->folder), NULL), *r = g_compute_checksum_for_string(G_CHECKSUM_SHA256, k, -1);
    g_free(k);
    return r;
  }
  if (!d || !d->path) return g_strdup("home");
  char *drafts = g_build_filename(g_get_user_cache_dir(), "docs", "new", NULL);
  gboolean draft = g_str_has_prefix(d->path, drafts);
  g_free(drafts);
  return draft ? g_strdup("new") : g_compute_checksum_for_string(G_CHECKSUM_SHA256, d->path, -1);
}

static gboolean id_ok(const char *id) {
  if (!id || !*id || strlen(id) > 80) return FALSE;
  for (const char *p = id; *p; p++) if (!g_ascii_isalnum(*p) && *p != '-') return FALSE;
  return TRUE;
}

static char *chat_file(const char *id) {
  char *d = od_chat_dir(), *n = g_strconcat(id, ".json", NULL), *f = g_build_filename(d, n, NULL);
  g_free(d); g_free(n);
  return f;
}

static JsonArray *index_read(void) {
  char *d = od_chat_dir(), *f = g_build_filename(d, "index.json", NULL);
  JsonParser *p = json_parser_new();
  JsonArray *a = NULL;
  if (json_parser_load_from_file(p, f, NULL) && json_parser_get_root(p) && JSON_NODE_HOLDS_ARRAY(json_parser_get_root(p)))
    a = json_array_ref(json_node_get_array(json_parser_get_root(p)));
  g_object_unref(p);
  g_free(d); g_free(f);
  return a ? a : json_array_new();
}

static void index_write(JsonArray *a) {
  char *d = od_chat_dir(), *f = g_build_filename(d, "index.json", NULL);
  JsonNode *n = json_node_new(JSON_NODE_ARRAY);
  json_node_set_array(n, a);
  char *t = json_to_string(n, FALSE);
  json_node_unref(n);
  g_mkdir_with_parents(d, 0700);
  g_file_set_contents_full(f, t, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
  g_free(t); g_free(d); g_free(f);
}

static JsonArray *index_list(void) {
  JsonArray *a = index_read(), *out = json_array_new();
  for (guint i = 0; i < json_array_get_length(a); i++) {
    JsonObject *o = od_js_at(a, i);
    const char *id = od_js_str(o, "id", NULL);
    if (!id_ok(id)) continue;
    char *f = chat_file(id);
    if (g_file_test(f, G_FILE_TEST_EXISTS)) json_array_add_object_element(out, json_object_ref(o));
    g_free(f);
  }
  json_array_unref(a);
  return out;
}

static void index_put(const char *id, const char *key, const char *title, const char *where, gint64 time, int count, gboolean named) {
  JsonArray *a = index_list(), *out = json_array_new();
  JsonObject *me = json_object_new();
  json_object_set_string_member(me, "id", id);
  json_object_set_string_member(me, "key", key ? key : "");
  json_object_set_string_member(me, "title", title ? title : "");
  json_object_set_string_member(me, "where", where ? where : "");
  json_object_set_int_member(me, "time", time);
  json_object_set_int_member(me, "count", count);
  if (named) json_object_set_boolean_member(me, "named", TRUE);
  json_array_add_object_element(out, me);
  for (guint i = 0; i < json_array_get_length(a) && json_array_get_length(out) < 300; i++) {
    JsonObject *o = od_js_at(a, i);
    if (g_strcmp0(od_js_str(o, "id", NULL), id)) json_array_add_object_element(out, json_object_ref(o));
  }
  index_write(out);
  json_array_unref(a); json_array_unref(out);
}

static void index_drop(const char *id) {
  JsonArray *a = index_list(), *out = json_array_new();
  for (guint i = 0; i < json_array_get_length(a); i++) {
    JsonObject *o = od_js_at(a, i);
    if (g_strcmp0(od_js_str(o, "id", NULL), id)) json_array_add_object_element(out, json_object_ref(o));
  }
  index_write(out);
  json_array_unref(a); json_array_unref(out);
}

static char *latest_for(const char *key) {
  if (!key || !od_setting_bool("ai_history", TRUE)) return NULL;
  JsonArray *a = index_list();
  char *id = NULL;
  for (guint i = 0; i < json_array_get_length(a) && !id; i++) {
    JsonObject *o = od_js_at(a, i);
    if (!g_strcmp0(od_js_str(o, "key", NULL), key)) id = g_strdup(od_js_str(o, "id", NULL));
  }
  json_array_unref(a);
  if (!id && id_ok(key)) {
    char *f = chat_file(key);
    if (g_file_test(f, G_FILE_TEST_EXISTS)) id = g_strdup(key);
    g_free(f);
  }
  return id;
}

static char *one_line(const char *t, int max) {
  char *s = g_strdup(t ? t : "");
  for (char *p = s; *p; p++) if (*p == '\n' || *p == '\t' || *p == '\r') *p = ' ';
  g_strstrip(s);
  if (g_utf8_strlen(s, -1) > max) { char *cut = g_utf8_substring(s, 0, max - 1), *r = g_strconcat(g_strchomp(cut), "…", NULL); g_free(cut); g_free(s); s = r; }
  return s;
}

static void history_save(Chat *c) {
  if (!c->key || !od_setting_bool("ai_history", TRUE)) return;
  if (!c->notes->len) {
    if (c->id) { char *f = chat_file(c->id); remove(f); g_free(f); index_drop(c->id); }
    return;
  }
  if (!c->id) c->id = g_strdup_printf("%" G_GINT64_FORMAT "-%08x", g_get_real_time() / 1000, g_random_int());
  char *f = chat_file(c->id), *dir = od_chat_dir();
  JsonArray *a = json_array_new();
  for (guint i = c->notes->len > 200 ? c->notes->len - 200 : 0; i < c->notes->len; i++) {
    Note *n = c->notes->pdata[i];
    JsonObject *o = json_object_new();
    json_object_set_boolean_member(o, "user", n->user);
    json_object_set_string_member(o, "text", n->text);
    if (n->model) json_object_set_string_member(o, "model", n->model);
    json_object_set_int_member(o, "time", n->time);
    if (n->point) json_object_set_string_member(o, "point", n->point);
    json_array_add_object_element(a, o);
  }
  Note *first = NULL, *last = c->notes->pdata[c->notes->len - 1];
  for (guint i = 0; i < c->notes->len && !first; i++) if (((Note *)c->notes->pdata[i])->user) first = c->notes->pdata[i];
  char *title = c->named ? g_strdup(c->named) : one_line(first ? first->text : last->text, 120), *where = NULL;
  if (c->folder) where = g_path_get_basename(od_folder_path(c->folder));
  else if (c->doc && strcmp(c->key, "new")) where = g_path_get_basename(c->doc->path);
  JsonObject *top = json_object_new();
  json_object_set_string_member(top, "key", c->key);
  json_object_set_string_member(top, "title", title);
  if (c->named) json_object_set_boolean_member(top, "named", TRUE);
  if (where) json_object_set_string_member(top, "where", where);
  if (c->doc && c->doc->path && !c->folder && strcmp(c->key, "new")) json_object_set_string_member(top, "path", c->doc->path);
  json_object_set_int_member(top, "time", last->time);
  json_object_set_array_member(top, "notes", a);
  JsonNode *node = json_node_new(JSON_NODE_OBJECT);
  json_node_take_object(node, top);
  char *t = json_to_string(node, FALSE);
  json_node_unref(node);
  g_mkdir_with_parents(dir, 0700);
  g_file_set_contents_full(f, t, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
  index_put(c->id, c->key, title, where, last->time, c->notes->len, c->named != NULL);
  g_free(t); g_free(f); g_free(dir); g_free(title); g_free(where);
}

static void clear_list(Chat *c) {
  gtk_container_foreach(GTK_CONTAINER(c->list), (GtkCallback)gtk_widget_destroy, NULL);
  c->turn = c->body = c->md = c->think_box = c->wait = c->steps = c->step_row = c->ask_card = NULL;
  g_ptr_array_set_size(c->notes, 0);
}

static void history_load(Chat *c) {
  char *f = c->id && id_ok(c->id) && od_setting_bool("ai_history", TRUE) ? chat_file(c->id) : NULL;
  JsonParser *p = json_parser_new();
  JsonNode *root = f && json_parser_load_from_file(p, f, NULL) ? json_parser_get_root(p) : NULL;
  JsonArray *a = !root ? NULL : JSON_NODE_HOLDS_ARRAY(root) ? json_node_get_array(root)
               : JSON_NODE_HOLDS_OBJECT(root) ? od_js_arr(json_node_get_object(root), "notes") : NULL;
  guint len = a ? json_array_get_length(a) : 0;
  g_clear_pointer(&c->named, g_free);
  if (root && JSON_NODE_HOLDS_OBJECT(root) && od_js_bool(json_node_get_object(root), "named", FALSE))
    c->named = g_strdup(od_js_str(json_node_get_object(root), "title", NULL));
  for (guint i = 0; i < len; i++) {
    JsonObject *o = od_js_at(a, i);
    const char *t = od_js_str(o, "text", NULL);
    if (!t) continue;
    Note *n = note_add(c, od_js_bool(o, "user", FALSE), t, od_js_str(o, "model", NULL));
    n->time = od_js_int(o, "time", n->time);
    n->point = g_strdup(od_js_str(o, "point", NULL));
    if (n->user) add_user(c, n, NULL, FALSE); else add_answer(c, n, i == len - 1);
    od_agent_remember(c->agent, n->user, t);
  }
  g_object_unref(p);
  g_free(f);
}

static void toggle_think(GtkWidget *b, GtkWidget *rev) {
  gboolean on = !gtk_revealer_get_reveal_child(GTK_REVEALER(rev));
  gtk_revealer_set_reveal_child(GTK_REVEALER(rev), on);
  od_icon_set_name(g_object_get_data(G_OBJECT(b), "od-chev"), on ? "chevron-down" : "chevron-right");
}

static void turn_start(Chat *c) {
  g_clear_pointer(&c->pointed, g_free);
  hide_old_retry(c);
  c->turn = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  c->body = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  od_css(c->turn, "od-ai-turn");
  gtk_box_pack_start(GTK_BOX(c->turn), c->body, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->list), c->turn, FALSE, FALSE, 0);
  gtk_widget_show_all(c->turn);
  c->md = c->think_box = c->wait = c->steps = c->step_row = NULL;
  g_string_truncate(c->answer, 0);
  od_figure_busy(c->stars, TRUE);
}

static void drop_wait(Chat *c) { if (c->wait) gtk_widget_destroy(c->wait); c->wait = NULL; }

static void show_wait(Chat *c, const char *text) {
  drop_wait(c);
  c->wait = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9);
  GtkWidget *s = od_figure_new(OD_FIG_DOTS);
  gtk_box_pack_start(GTK_BOX(c->wait), s, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->wait), od_shimmer_new(text), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->body), c->wait, FALSE, FALSE, 0);
  gtk_widget_show_all(c->wait);
  od_figure_busy(s, TRUE);
  od_appear(c->wait);
  follow(c);
}

static void end_think(Chat *c) {
  if (!c->think_box || !c->think_start) return;
  double s = (g_get_monotonic_time() - c->think_start) / 1e6;
  c->think_start = 0;
  char *t = s < 1.5 ? g_strdup(_("Подумал")) : g_strdup_printf(_("Думал %d с"), (int)(s + .5));
  od_shimmer_set(c->think_label, t, FALSE);
  od_figure_busy(c->think_icon, FALSE);
  g_free(t);
}

static void ev_round(gpointer data) {
  Chat *c = data;
  end_think(c);
  c->md = c->think_box = NULL;
  g_clear_pointer(&c->round_text, g_free);
  show_wait(c, _("Думаю…"));
}

static void ev_think(const char *d, gpointer data) {
  Chat *c = data;
  if (!c->think_box) {
    drop_wait(c);
    g_string_truncate(c->think, 0);
    c->think_start = g_get_monotonic_time();
    c->think_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    GtkWidget *b = gtk_button_new(), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9), *chev = od_icon_new("chevron-right", 15);
    od_css(b, "od-bare");
    gtk_widget_set_can_focus(b, FALSE);
    gtk_widget_set_halign(b, GTK_ALIGN_START);
    c->think_icon = od_figure_new(OD_FIG_DOTS);
    c->think_label = od_shimmer_new(_("Думаю…"));
    gtk_box_pack_start(GTK_BOX(h), c->think_icon, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), c->think_label, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), chev, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(b), h);
    c->think_rev = gtk_revealer_new();
    gtk_revealer_set_transition_duration(GTK_REVEALER(c->think_rev), 200);
    c->think_text = od_rich_new_plain("");
    od_css(c->think_text, "od-ai-thought");
    gtk_container_add(GTK_CONTAINER(c->think_rev), c->think_text);
    g_object_set_data(G_OBJECT(b), "od-chev", chev);
    g_signal_connect(b, "clicked", G_CALLBACK(toggle_think), c->think_rev);
    gtk_box_pack_start(GTK_BOX(c->think_box), b, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(c->think_box), c->think_rev, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(c->body), c->think_box, FALSE, FALSE, 0);
    gtk_widget_show_all(c->think_box);
    od_figure_busy(c->think_icon, TRUE);
  }
  if (c->think->len < 200000) g_string_append(c->think, d);
  char *t = g_strstrip(g_strdup(c->think->str));
  od_rich_set_plain(c->think_text, t);
  char *nl = strrchr(t, '\n'), *line = g_strstrip(g_strdup(nl ? nl + 1 : t));
  g_strdelimit(line, "*#`", ' ');
  g_strstrip(line);
  if (g_utf8_strlen(line, -1) > 12) od_shimmer_set(c->think_label, line, TRUE);
  g_free(line); g_free(t);
  follow(c);
}

static void ev_text(const char *all, gpointer data) {
  Chat *c = data;
  if (!g_strcmp0(all, c->round_text)) return;
  char *v = g_strdup(all);
  g_strchug(v);
  if (*v) {
    drop_wait(c);
    end_think(c);
    if (!c->md) {
      c->md = od_md_new(on_link, c);
      if (c->doc) g_object_set_data_full(G_OBJECT(c->md), "od-doc", g_strdup(c->doc->path), g_free);
      od_md_on_grow(c->md, on_grow, c);
      gtk_box_pack_start(GTK_BOX(c->body), c->md, FALSE, FALSE, 0);
      gtk_widget_show_all(c->md);
    }
    od_md_set(c->md, v, TRUE);
    follow(c);
  }
  g_free(v);
  g_free(c->round_text);
  c->round_text = g_strdup(all);
}

static void keep_round(Chat *c) {
  if (!c->round_text) return;
  char *t = g_strstrip(g_steal_pointer(&c->round_text));
  if (*t) { if (c->answer->len) g_string_append(c->answer, "\n\n"); g_string_append(c->answer, t); }
  g_free(t);
}

static void on_chip(GtkWidget *b, Chat *c) {
  char *h = g_strconcat("doc:", g_object_get_data(G_OBJECT(b), "od-at"), NULL);
  on_link(b, h, c);
  g_free(h);
}

static GtkWidget *place_chip(Chat *c, const char *at) {
  GtkWidget *b = gtk_button_new(), *l = gtk_label_new(at);
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_max_width_chars(GTK_LABEL(l), 18);
  gtk_container_add(GTK_CONTAINER(b), l);
  gtk_widget_set_can_focus(b, FALSE);
  gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
  od_css(b, "od-ai-place");
  g_object_set_data_full(G_OBJECT(b), "od-at", g_strdup(at), g_free);
  g_signal_connect(b, "clicked", G_CALLBACK(on_chip), c);
  return b;
}

static void ev_step(const char *icon, const char *text, const char *at, gpointer data) {
  Chat *c = data;
  drop_wait(c);
  end_think(c);
  keep_round(c);
  c->md = c->think_box = NULL;
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *l = lab(text, "od-ai-step");
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
  c->step_icon = od_icon_new(icon, 17);
  od_css(c->step_icon, "od-ai-stepicon");
  gtk_box_pack_start(GTK_BOX(h), c->step_icon, FALSE, FALSE, 1);
  gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 0);
  if (at) gtk_box_pack_start(GTK_BOX(h), place_chip(c, at), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->body), h, FALSE, FALSE, 0);
  gtk_widget_show_all(h);
  od_appear(h);
  od_icon_play(c->step_icon);
  c->step_row = h;
  c->step_label = l;
  follow(c);
}

static void ev_step_text(const char *t, gpointer data) { Chat *c = data; if (c->step_row) gtk_label_set_text(GTK_LABEL(c->step_label), t); }

static void ev_step_end(const char *res, gboolean failed, gpointer data) {
  Chat *c = data;
  c->creating = FALSE;
  if (!c->step_row) return;
  if (res || failed) {
    GtkWidget *l = lab(res ? res : _("не вышло"), failed ? "od-ai-bad" : "od-ai-meta");
    gtk_box_pack_start(GTK_BOX(c->step_row), l, FALSE, FALSE, 0);
    gtk_widget_show(l);
  }
  c->step_row = NULL;
}

static void more_changes(GtkWidget *b, GtkWidget *rest) { gtk_widget_set_no_show_all(rest, FALSE); gtk_widget_show_all(rest); gtk_widget_destroy(b); }

static GtkWidget *change_row(Chat *c, JsonObject *o) {
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  const char *at = od_js_str(o, "at", ""), *b = od_js_str(o, "before", ""), *a = od_js_str(o, "after", "");
  od_css(v, "od-ai-change");
  if (*at) { gtk_box_pack_start(GTK_BOX(h), place_chip(c, at), FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(v), h, FALSE, FALSE, 0); }
  for (int i = 0; i < 2; i++) {
    const char *s = i ? a : b;
    if (!*s) continue;
    char *shown = g_utf8_strlen(s, -1) > 400 ? g_utf8_substring(s, 0, 400) : g_strdup(s);
    GtkWidget *r = od_rich_new_plain(shown);
    od_css(r, i ? "od-ai-new" : "od-ai-old");
    gtk_box_pack_start(GTK_BOX(v), r, FALSE, FALSE, 0);
    g_free(shown);
  }
  return v;
}

static GtkWidget *edit_card(Chat *c, const char *summary, JsonArray *ch) {
  GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  od_css(card, "od-ai-card");
  GtkWidget *t = lab(*summary ? summary : _("Изменения в документе"), "od-ai-cardtitle"), *i = od_icon_new("pencil", 18);
  gtk_label_set_line_wrap(GTK_LABEL(t), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(t), 28);
  gtk_widget_set_valign(i, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(h), i, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), t, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(card), h, FALSE, FALSE, 0);
  guint n = json_array_get_length(ch), first = n > 5 ? 4 : n;
  GtkWidget *rest = NULL;
  for (guint k = 0; k < n; k++) {
    if (!od_js_at(ch, k)) continue;
    if (k == first) {
      rest = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
      char *m = g_strdup_printf(_("Ещё %d"), (int)(n - first));
      GtkWidget *b = od_button_new_with_label("chevron-down", m);
      g_free(m);
      gtk_widget_set_halign(b, GTK_ALIGN_START);
      g_signal_connect(b, "clicked", G_CALLBACK(more_changes), rest);
      gtk_widget_set_no_show_all(rest, TRUE);
      gtk_box_pack_start(GTK_BOX(card), b, FALSE, FALSE, 0);
      gtk_box_pack_start(GTK_BOX(card), rest, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(rest ? rest : card), change_row(c, od_js_at(ch, k)), FALSE, FALSE, 0);
  }
  return card;
}

static void on_undo(GtkWidget *b, Chat *c) {
  if (c->doc && c->doc->ai && c->doc->ai->undo && c->doc->ai->undo(c->doc)) {
    GtkWidget *box = gtk_widget_get_parent(b);
    gtk_container_foreach(GTK_CONTAINER(box), (GtkCallback)gtk_widget_destroy, NULL);
    GtkWidget *l = lab(_("Отменено"), "od-ai-meta");
    gtk_box_pack_start(GTK_BOX(box), l, FALSE, FALSE, 0);
    gtk_widget_show(l);
  } else od_toast(b, _("Документ уже менялся после этой правки. Используйте Ctrl+Z."));
}

static void applied_line(Chat *c, GtkWidget *box) {
  GtkWidget *i = od_icon_new("check", 17), *u = od_button_new_with_label("arrow-back-up", _("Отменить"));
  gtk_box_pack_start(GTK_BOX(box), i, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), lab(_("Применено"), "od-ai-meta"), FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(box), u, FALSE, FALSE, 0);
  g_signal_connect(u, "clicked", G_CALLBACK(on_undo), c);
  gtk_widget_show_all(box);
}

static void decide(Chat *c, gboolean yes) {
  GtkWidget *box = c->ask_buttons;
  if (!box || !od_agent_waiting(c->agent)) return;
  c->ask_buttons = NULL;
  gtk_container_foreach(GTK_CONTAINER(box), (GtkCallback)gtk_widget_destroy, NULL);
  if (!yes) { gtk_box_pack_start(GTK_BOX(box), lab(_("Отклонено"), "od-ai-meta"), FALSE, FALSE, 0); gtk_widget_show_all(box); }
  else applied_line(c, box);
  od_agent_decide(c->agent, yes);
  update_send(c);
}
static void on_yes(GtkWidget *b, Chat *c) { decide(c, TRUE); }
static void on_no(GtkWidget *b, Chat *c) { decide(c, FALSE); }

static void ev_ask(const char *summary, JsonArray *ch, gpointer data) {
  Chat *c = data;
  GtkWidget *card = edit_card(c, summary, ch), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  GtkWidget *y = od_primary_button_new(_("Применить")), *n = od_button_new_with_label(NULL, _("Отклонить"));
  g_signal_connect(y, "clicked", G_CALLBACK(on_yes), c);
  g_signal_connect(n, "clicked", G_CALLBACK(on_no), c);
  gtk_box_pack_start(GTK_BOX(h), y, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), n, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(card), h, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->body), card, FALSE, FALSE, 0);
  gtk_widget_show_all(card);
  od_appear(card);
  c->ask_buttons = h;
  od_figure_busy(c->stars, FALSE);
  c->stick = TRUE;
  follow(c);
}

static void permitted(Chat *c, OdCliAnswer r) {
  GtkWidget *box = c->permit_buttons;
  if (!box || !od_agent_waiting(c->agent)) return;
  c->permit_buttons = NULL;
  gtk_container_foreach(GTK_CONTAINER(box), (GtkCallback)gtk_widget_destroy, NULL);
  if (r != OD_CLI_NO) gtk_box_pack_start(GTK_BOX(box), od_icon_new("check", 17), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), lab(r == OD_CLI_NO ? _("Запрещено") : r == OD_CLI_ALWAYS ? _("Разрешено до конца чата") : _("Разрешено"), "od-ai-meta"), FALSE, FALSE, 0);
  gtk_widget_show_all(box);
  od_figure_busy(c->stars, TRUE);
  od_agent_permit(c->agent, r);
  update_send(c);
}
static void on_permit(GtkWidget *b, Chat *c) { permitted(c, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "od-answer"))); }

static void ev_permit(const char *title, const char *detail, gboolean always, gpointer data) {
  Chat *c = data;
  drop_wait(c);
  end_think(c);
  keep_round(c);
  c->md = c->think_box = NULL;
  GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *i = od_icon_new("shield-lock", 18), *t = lab(title, "od-ai-cardtitle");
  od_css(card, "od-ai-card");
  gtk_label_set_line_wrap(GTK_LABEL(t), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(t), 28);
  gtk_widget_set_valign(i, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(h), i, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), t, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(card), h, FALSE, FALSE, 0);
  if (*detail) {
    char *s = g_utf8_strlen(detail, -1) > 1500 ? g_utf8_substring(detail, 0, 1500) : g_strdup(detail);
    GtkWidget *d = od_rich_new_plain(s);
    od_css(d, "od-ai-ask");
    gtk_box_pack_start(GTK_BOX(card), d, FALSE, FALSE, 0);
    g_free(s);
  }
  GtkWidget *bs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  const struct { const char *text; int answer; } b[] = {{_("Разрешить"), OD_CLI_YES}, {_("Всегда"), OD_CLI_ALWAYS}, {_("Запретить"), OD_CLI_NO}};
  for (int k = 0; k < 3; k++) {
    if (k == 1 && !always) continue;
    GtkWidget *w = k ? od_button_new_with_label(NULL, b[k].text) : od_primary_button_new(b[k].text);
    g_object_set_data(G_OBJECT(w), "od-answer", GINT_TO_POINTER(b[k].answer));
    g_signal_connect(w, "clicked", G_CALLBACK(on_permit), c);
    gtk_box_pack_start(GTK_BOX(bs), w, FALSE, FALSE, 0);
  }
  gtk_box_pack_start(GTK_BOX(card), bs, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->body), card, FALSE, FALSE, 0);
  gtk_widget_show_all(card);
  od_appear(card);
  c->permit_buttons = bs;
  od_figure_busy(c->stars, FALSE);
  c->stick = TRUE;
  update_send(c);
  follow(c);
}

static void ev_applied(const char *summary, JsonArray *ch, gpointer data) {
  Chat *c = data;
  GtkWidget *card = edit_card(c, summary, ch), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  applied_line(c, h);
  gtk_box_pack_start(GTK_BOX(card), h, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->body), card, FALSE, FALSE, 0);
  gtk_widget_show_all(card);
  od_appear(card);
  follow(c);
}

static void on_open_settings(GtkWidget *b, Chat *c) { c->ops.settings(FALSE, c->ops.data); }

static void close_cards(Chat *c) {
  if (c->ask_buttons) { gtk_container_foreach(GTK_CONTAINER(c->ask_buttons), (GtkCallback)gtk_widget_destroy, NULL); c->ask_buttons = NULL; }
  if (c->permit_buttons) { gtk_container_foreach(GTK_CONTAINER(c->permit_buttons), (GtkCallback)gtk_widget_destroy, NULL); gtk_box_pack_start(GTK_BOX(c->permit_buttons), lab(_("Запрещено"), "od-ai-meta"), FALSE, FALSE, 0); gtk_widget_show_all(c->permit_buttons); c->permit_buttons = NULL; }
}

static void finish_turn(Chat *c, const char *error, OdFail fail) {
  close_cards(c);
  drop_wait(c);
  end_think(c);
  keep_round(c);
  od_figure_busy(c->stars, FALSE);
  if (!c->turn) return;
  if (error) {
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 9), *i = od_icon_new("alert-triangle", 18), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6), *t = od_rich_new_plain(error);
    od_css(h, "od-ai-error");
    gtk_widget_set_valign(i, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(h), i, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), t, FALSE, FALSE, 0);
    GtkWidget *bs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *r = od_button_new_with_label("refresh", _("Ещё раз"));
    od_css(r, "od-soft");
    g_signal_connect(r, "clicked", G_CALLBACK(on_retry), c);
    gtk_box_pack_start(GTK_BOX(bs), r, FALSE, FALSE, 0);
    if (fail == OD_FAIL_AUTH || fail == OD_FAIL_TLS || fail == OD_FAIL_NETWORK || fail == OD_FAIL_CONTEXT) {
      GtkWidget *s = od_button_new_with_label("settings", _("Настройки"));
      od_css(s, "od-soft");
      g_signal_connect(s, "clicked", G_CALLBACK(on_open_settings), c);
      gtk_box_pack_start(GTK_BOX(bs), s, FALSE, FALSE, 0);
    }
    gtk_box_pack_start(GTK_BOX(v), bs, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), v, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(c->body), h, FALSE, FALSE, 0);
    gtk_widget_show_all(h);
    od_appear(h);
  }
  if (c->answer->len) {
    OdService *s = od_service_current();
    if (c->folder) {
      char *t = od_folder_links(c->folder, c->answer->str);
      if (c->doc && strstr(t, "](doc:")) {
        char *u = g_filename_to_uri(c->doc->path, NULL, NULL);
        GString *g = g_string_new(u);
        g_string_replace(g, "(", "%28", 0); g_string_replace(g, ")", "%29", 0);
        g_string_prepend(g, "]("); g_string_append_c(g, '#');
        GString *all = g_string_new(t);
        g_string_replace(all, "](doc:", g->str, 0);
        g_free(t); g_free(u); g_string_free(g, TRUE);
        t = g_string_free(all, FALSE);
      }
      g_string_assign(c->answer, t);
      g_free(t);
    }
    Note *n = note_add(c, FALSE, c->answer->str, !s ? NULL : od_service_is_cli(s) && !g_strcmp0(s->model, "default") ? s->name : s->model);
    n->point = g_steal_pointer(&c->pointed);
    GtkWidget *f = footer(c, n, TRUE);
    gtk_box_pack_start(GTK_BOX(c->turn), f, FALSE, FALSE, 0);
    g_object_set_data(G_OBJECT(c->turn), "od-foot", f);
    od_appear(f);
  }
  c->turn = NULL;
  history_save(c);
  update_send(c);
  ring_update(c);
  follow(c);
}

static void ev_done(const char *error, OdFail fail, const char *cert, gpointer data) { finish_turn(data, error, fail); }

static OdDoc *ev_doc(gpointer data) { return ((Chat *)data)->doc; }
static void ev_create(const char *ext, gpointer data) { Chat *c = data; c->creating = TRUE; c->ops.create(ext, c->ops.data); }
static gboolean ev_point(const char *w, gpointer data) {
  Chat *c = data;
  gboolean ok = c->ops.point(w, c->ops.data);
  if (ok) { g_free(c->pointed); c->pointed = g_strdup(w); }
  return ok;
}
static char *ev_controls(gpointer data) { Chat *c = data; return c->ops.controls(c->ops.data); }
static char *ev_rows(gpointer data) { Chat *c = data; return c->ops.rows(c->ops.data); }

static OdFolder *ev_folder(gpointer data) { return ((Chat *)data)->folder; }
static void ev_open(const char *path, gpointer data) { Chat *c = data; c->creating = TRUE; c->ops.open(path, c->ops.data); }

static const OdAgentOps agent_ops = {ev_doc, ev_create, ev_point, ev_controls, ev_rows, ev_folder, ev_open, ev_round, ev_text, ev_think, ev_step, ev_step_end, ev_step_text, ev_ask, ev_permit, ev_applied, ev_done};

static char *entry_text(Chat *c) {
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->entry));
  GtkTextIter s, e;
  gtk_text_buffer_get_bounds(b, &s, &e);
  return g_strstrip(gtk_text_buffer_get_text(b, &s, &e, FALSE));
}

static void stop(Chat *c) {
  if (!od_agent_busy(c->agent)) return;
  close_cards(c);
  od_agent_stop(c->agent);
  finish_turn(c, NULL, OD_FAIL_NONE);
}

static gboolean consent(Chat *c, OdService *s) {
  OdPlace p = od_place(s->url);
  if (p == OD_PLACE_DEVICE || s->consent) return TRUE;
  char *h = od_url_host(s->url);
  char *t = od_service_is_cli(s) ? g_strdup_printf(_("%s запустится на этом компьютере в папке проекта и сможет читать её файлы. Текст документа и файлов уйдёт на сервер модели, которую вы там выбрали. Не отправляйте так секретные файлы."), s->name)
                                 : g_strdup_printf(p == OD_PLACE_LAN ? _("Текст открытых документов будет уходить по домашней сети на %s. Подключайте только свой сервер.")
                                              : _("Текст открытых документов будет уходить через интернет на %s. Владелец сервера сможет его прочитать. Не отправляйте так секретные файлы."), h);
  const char *labels[] = {_("Разрешить"), _("Отмена")};
  gboolean ok = od_confirm(c->root, _("Отправлять документы этому сервису?"), t, labels, 2) == 0;
  g_free(h); g_free(t);
  if (ok) { s->consent = TRUE; od_services_save(); }
  return ok;
}

static gboolean folder_consent(Chat *c, OdService *s) {
  if (!c->folder || od_place(s->url) == OD_PLACE_DEVICE) return TRUE;
  char *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, od_folder_path(c->folder), -1), *key = g_strdup_printf("ai_folder_ok_%s_%.12s", s->id, sum), *base = g_path_get_basename(od_folder_path(c->folder));
  gboolean ok = od_setting_bool(key, FALSE);
  if (!ok) {
    char *h = od_service_is_cli(s) ? g_strdup_printf(_("модели, с которой работает %s"), s->name) : od_url_host(s->url);
    char *title = g_strdup_printf(_("Искать ответы в папке «%s»?"), base);
    char *t = g_strdup_printf(_("Файлы читает и просматривает сам Docs на этом компьютере. Но отрывки, из которых складывается ответ, уйдут на сервер %s. Если в папке есть секретные документы, выберите другую."), h);
    const char *labels[] = {_("Разрешить"), _("Отмена")};
    ok = od_confirm(c->root, title, t, labels, 2) == 0;
    if (ok) od_setting_set_bool(key, TRUE);
    g_free(h); g_free(t); g_free(title);
  }
  g_free(sum); g_free(key); g_free(base);
  return ok;
}

static void send_text(Chat *c, const char *text) {
  OdService *s = od_service_current();
  if (!*text) return;
  if (!s || !s->model || !*s->model) { c->ops.settings(!s, c->ops.data); return; }
  if (needs_net(s) && !od_service_is_cli(s) && od_net_offline()) {
    offline_show(c);
    od_toast(c->root, _("Нет сети: вопрос не отправлен, он остался в поле"));
    return;
  }
  if (!consent(c, s) || !folder_consent(c, s)) return;
  if (od_agent_busy(c->agent)) stop(c);
  char *sel = c->sel_off ? NULL : g_strdup(c->selection), *first = sel ? g_strndup(sel, strcspn(sel, "\n")) : NULL;
  gtk_stack_set_visible_child_name(GTK_STACK(c->stack), "list");
  Note *n = note_add(c, TRUE, text, NULL);
  add_user(c, n, first, TRUE);
  turn_start(c);
  c->stick = TRUE;
  od_agent_send(c->agent, text, sel);
  update_send(c);
  follow(c);
  g_free(sel); g_free(first);
}

static void send_entry(Chat *c) {
  char *t = entry_text(c);
  if (*t) {
    OdService *s = od_service_current();
    char *copy = g_strdup(t);
    guint before = c->notes->len;
    send_text(c, copy);
    if (s && c->notes->len > before) gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->entry)), "", 0);
    g_free(copy);
  }
  g_free(t);
}

static void on_send(GtkWidget *b, Chat *c) { if (od_agent_busy(c->agent)) stop(c); else send_entry(c); }

static void on_retry(GtkWidget *b, Chat *c) {
  if (od_agent_busy(c->agent)) return;
  if (c->notes->len && !((Note *)c->notes->pdata[c->notes->len - 1])->user) g_ptr_array_set_size(c->notes, c->notes->len - 1);
  GList *k = gtk_container_get_children(GTK_CONTAINER(c->list)), *l = g_list_last(k);
  if (l && gtk_style_context_has_class(gtk_widget_get_style_context(l->data), "od-ai-turn")) gtk_widget_destroy(l->data);
  g_list_free(k);
  turn_start(c);
  c->stick = TRUE;
  od_agent_retry(c->agent);
  update_send(c);
}

static void update_send(Chat *c) {
  gboolean busy = od_agent_busy(c->agent);
  char *t = entry_text(c);
  od_icon_set_name(od_button_get_icon(c->send), busy ? "player-stop" : "arrow-up");
  gtk_widget_set_sensitive(c->send, busy || *t);
  gtk_widget_set_visible(c->hint, gtk_text_buffer_get_char_count(gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->entry))) == 0);
  g_free(t);
}
static gboolean entry_top(gpointer data) { Chat *c = data; c->fit_id = 0; gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(c->entry_sw)), 0); return G_SOURCE_REMOVE; }

static gboolean entry_fit(gpointer data) {
  Chat *c = data;
  GtkTextIter e;
  GdkRectangle r;
  c->fit_id = 0;
  gtk_text_buffer_get_end_iter(gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->entry)), &e);
  gtk_text_view_get_iter_location(GTK_TEXT_VIEW(c->entry), &e, &r);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(c->entry_sw), CLAMP(r.y + r.height, 24, 168));
  if (r.y + r.height <= 168) c->fit_id = g_idle_add(entry_top, c);
  return G_SOURCE_REMOVE;
}
static void on_typed(GtkTextBuffer *b, Chat *c) { update_send(c); if (!c->fit_id) c->fit_id = g_idle_add(entry_fit, c); }

static gboolean on_entry_key(GtkWidget *w, GdkEventKey *e, Chat *c) {
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  if ((e->keyval == GDK_KEY_Return || e->keyval == GDK_KEY_KP_Enter) && !(mods & GDK_SHIFT_MASK)) {
    if (gtk_text_view_im_context_filter_keypress(GTK_TEXT_VIEW(w), e)) return TRUE;
    if (od_agent_waiting(c->agent)) { char *t = entry_text(c); gboolean none = !*t; g_free(t); if (none) { if (c->permit_buttons) permitted(c, OD_CLI_YES); else decide(c, TRUE); return TRUE; } }
    if (!od_agent_busy(c->agent) || od_agent_waiting(c->agent)) send_entry(c);
    return TRUE;
  }
  if (e->keyval == GDK_KEY_Up && !mods && !gtk_text_buffer_get_char_count(gtk_text_view_get_buffer(GTK_TEXT_VIEW(w))))
    for (int i = c->notes->len - 1; i >= 0; i--) {
      Note *n = c->notes->pdata[i];
      if (n->user) { gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(w)), n->text, -1); return TRUE; }
    }
  return FALSE;
}

gboolean od_chat_key(GtkWidget *w, GdkEventKey *e) {
  Chat *c = chat_of(w);
  if (e->keyval == GDK_KEY_Escape) {
    if (c->past_on) past_leave(c);
    else if (od_agent_busy(c->agent)) stop(c); else c->ops.close(c->ops.data);
    return TRUE;
  }
  return gtk_window_propagate_key_event(GTK_WINDOW(gtk_widget_get_toplevel(w)), e);
}

#define GLASS_STEP 4
#define GLASS_GAP 10
#define GLASS_R 13
#define PANEL_R (GLASS_R + GLASS_GAP + 1)

static void field_shape(cairo_t *cr, double w, double h) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, w - GLASS_R, GLASS_R, GLASS_R, -G_PI / 2, 0);
  cairo_arc(cr, w - GLASS_R, h - GLASS_R, GLASS_R, 0, G_PI / 2);
  cairo_arc(cr, GLASS_R, h - GLASS_R, GLASS_R, G_PI / 2, G_PI);
  cairo_arc(cr, GLASS_R, GLASS_R, GLASS_R, G_PI, G_PI * 1.5);
  cairo_close_path(cr);
}

static void glass_make(Chat *c, int w, int h, int x, int y) {
  int gw = w / GLASS_STEP + 1, gh = h / GLASS_STEP + 1;
  if (c->glass && (cairo_image_surface_get_width(c->glass) != gw || cairo_image_surface_get_height(c->glass) != gh)) g_clear_pointer(&c->glass, cairo_surface_destroy);
  if (!c->glass) c->glass = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, gw, gh);
  cairo_t *cr = cairo_create(c->glass);
  od_src_hex(cr, 0x0b0b0b, 1);
  cairo_paint(cr);
  cairo_scale(cr, 1. / GLASS_STEP, 1. / GLASS_STEP);
  cairo_translate(cr, -x, -y);
  c->glass_busy = TRUE;
  gtk_widget_draw(c->stack, cr);
  c->glass_busy = FALSE;
  cairo_destroy(cr);
  cairo_surface_flush(c->glass);
  guint32 *d = (guint32 *)cairo_image_surface_get_data(c->glass), *tmp = g_new(guint32, (gsize)gw * gh);
  for (int i = 0; i < 2; i++) px_soften(d, gw, gh, 3, tmp);
  guint32 base = od_theme_hex(0x0b0b0b);
  for (int i = 0; i < gw * gh; i++) {
    int p[3] = {d[i] >> 16 & 255, d[i] >> 8 & 255, d[i] & 255}, l = (p[0] * 3 + p[1] * 5 + p[2] * 2) / 10;
    for (int k = 0; k < 3; k++) p[k] = CLAMP(l + (p[k] - l) * 19 / 10 + (p[k] - (int)(base >> (16 - 8 * k) & 255)) * 6 / 10, 0, 255);
    d[i] = 0xff000000u | (guint32)p[0] << 16 | (guint32)p[1] << 8 | (guint32)p[2];
  }
  g_free(tmp);
  cairo_surface_mark_dirty(c->glass);
  c->glass_old = FALSE;
}

static gboolean field_draw(GtkWidget *w, cairo_t *cr, Chat *c) {
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), x, y;
  if (!gtk_widget_translate_coordinates(w, c->stack, 0, 0, &x, &y)) return FALSE;
  if (c->glass_old || !c->glass) glass_make(c, W, H, x, y);
  cairo_save(cr);
  field_shape(cr, W, H);
  cairo_clip(cr);
  cairo_scale(cr, GLASS_STEP, GLASS_STEP);
  cairo_set_source_surface(cr, c->glass, 0, 0);
  cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
  cairo_paint(cr);
  cairo_restore(cr);
  return FALSE;
}

static gboolean behind_draw(GtkWidget *w, cairo_t *cr, Chat *c) {
  if (c->glass_busy) return FALSE;
  GdkRectangle clip, all;
  int x, y;
  if (!gdk_cairo_get_clip_rectangle(cr, &clip) || !gtk_widget_translate_coordinates(c->composer, w, 0, 0, &x, &y)) return FALSE;
  all = (GdkRectangle){x, y, gtk_widget_get_allocated_width(c->composer), gtk_widget_get_allocated_height(c->composer)};
  GdkRectangle near = {all.x - 12, all.y - 12, all.width + 24, all.height + 24}, both;
  if (!gdk_rectangle_intersect(&clip, &near, &both)) return FALSE;
  c->glass_old = TRUE;
  if (!gdk_rectangle_intersect(&clip, &all, &both) || both.width < all.width || both.height < all.height) gtk_widget_queue_draw(c->composer);
  return FALSE;
}

static gboolean fade_draw(GtkWidget *w, cairo_t *cr, Chat *c) {
  int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w), from = H - gtk_widget_get_allocated_height(c->composer) / 2 - GLASS_GAP;
  if (c->glass_busy || gtk_stack_get_visible_child(GTK_STACK(c->stack)) == c->past_page) return FALSE;
  cairo_pattern_t *g = cairo_pattern_create_linear(0, from, 0, H - GLASS_GAP);
  GdkRGBA q = od_theme_rgba(0x0b0b0b);
  cairo_pattern_add_color_stop_rgba(g, 0, q.red, q.green, q.blue, 0);
  cairo_pattern_add_color_stop_rgba(g, 1, q.red, q.green, q.blue, 1);
  cairo_set_source(cr, g);
  double r = PANEL_R - 1;
  cairo_new_sub_path(cr);
  cairo_move_to(cr, 0, from);
  cairo_line_to(cr, W, from);
  cairo_arc(cr, W - r, H - r, r, 0, G_PI / 2);
  cairo_arc(cr, r, H - r, r, G_PI / 2, G_PI);
  cairo_close_path(cr);
  cairo_fill(cr);
  cairo_pattern_destroy(g);
  return FALSE;
}

static gboolean pad_idle(gpointer w) {
  Chat *c = chat_of(w);
  if (!c) return G_SOURCE_REMOVE;
  gtk_widget_set_margin_bottom(c->list, c->pad);
  gtk_widget_set_margin_bottom(c->empty, c->pad);
  gtk_widget_set_margin_bottom(gtk_scrolled_window_get_vscrollbar(GTK_SCROLLED_WINDOW(c->scroll)), c->pad);
  return G_SOURCE_REMOVE;
}
static void field_size(GtkWidget *w, GdkRectangle *a, Chat *c) {
  int pad = a->height + GLASS_GAP;
  if (pad == c->pad) return;
  c->pad = pad;
  g_idle_add_full(G_PRIORITY_HIGH_IDLE, pad_idle, g_object_ref(c->root), g_object_unref);
}

static gboolean limit_now(OdLimit *l) { return od_cli_limit(od_service_current(), l); }
static char *window_name(int minutes) {
  if (minutes == 300) return g_strdup(_("Лимит на 5 часов"));
  if (minutes == 10080) return g_strdup(_("Лимит на неделю"));
  if (minutes >= 60 && minutes % 60 == 0) return g_strdup_printf(_("Лимит на %d ч"), minutes / 60);
  return g_strdup(_("Лимит подписки"));
}
static char *reset_text(gint64 at) {
  gint64 left = at - g_get_real_time() / G_USEC_PER_SEC;
  if (!at || left <= 0) return NULL;
  GDateTime *d = g_date_time_new_from_unix_local(at), *now = g_date_time_new_now_local();
  char *clock = g_date_time_format(d, od_setting_int("clock12", 0) ? "%l:%M %p" : "%H:%M"), *in, *r;
  int h = (int)(left / 3600), m = (int)((left % 3600 + 59) / 60);
  if (m == 60) { h++; m = 0; }
  in = h ? m ? g_strdup_printf(_("через %d ч %d мин"), h, m) : g_strdup_printf(_("через %d ч"), h) : g_strdup_printf(_("через %d мин"), MAX(m, 1));
  if (g_date_time_get_day_of_year(d) == g_date_time_get_day_of_year(now)) r = g_strdup_printf(_("Обновится в %s, %s"), g_strstrip(clock), in);
  else { char *day = g_date_time_format(d, "%d.%m"); r = g_strdup_printf(_("Обновится %s в %s, %s"), day, g_strstrip(clock), in); g_free(day); }
  g_free(clock); g_free(in);
  g_date_time_unref(d); g_date_time_unref(now);
  return r;
}
static void ring_paint(cairo_t *cr, double x, double y, double r, double width, int percent) {
  double v = CLAMP(percent / 100.0, 0, 1);
  cairo_set_line_width(cr, width);
  od_src(cr, .2, 1);
  cairo_arc(cr, x, y, r, 0, 2 * G_PI);
  cairo_stroke(cr);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  if (v >= .9) cairo_set_source_rgb(cr, 1, .42, .32); else if (v >= .7) cairo_set_source_rgb(cr, 1, .62, .25); else od_src(cr, .82, 1);
  if (v > 0) { cairo_arc(cr, x, y, r, -G_PI / 2, -G_PI / 2 + 2 * G_PI * MAX(v, .02)); cairo_stroke(cr); }
}
static gboolean ring_draw(GtkWidget *w, cairo_t *cr, Chat *c) {
  OdLimit l;
  if (!limit_now(&l)) return FALSE;
  ring_paint(cr, gtk_widget_get_allocated_width(w) / 2.0, gtk_widget_get_allocated_height(w) / 2.0, 6.5, 2.2, l.percent);
  return FALSE;
}
static void ring_update(Chat *c) {
  OdLimit l;
  gboolean on = limit_now(&l);
  gtk_widget_set_visible(c->ring, on);
  if (on) {
    char *name = window_name(l.minutes), *n = g_strdup_printf(_("%s: %d%%"), name, l.percent), *more = reset_text(l.resets);
    od_hint_set(c->ring, n, NULL, more);
    g_free(name); g_free(n); g_free(more);
  }
  gtk_widget_queue_draw(c->ring);
}
static void on_ring(GtkWidget *b, Chat *c) { ring_update(c); od_hint_now(b); }

static gboolean selection_idle(gpointer data) {
  Chat *c = data;
  c->sel_id = 0;
  char *s = c->doc && c->doc->ai && c->doc->ai->selection ? c->doc->ai->selection(c->doc) : NULL;
  if (g_strcmp0(s, c->selection)) c->sel_off = FALSE;
  g_free(c->selection);
  c->selection = s;
  gtk_widget_set_visible(c->sel_chip, s && !c->sel_off);
  if (s) {
    char *flat = g_strdup(s);
    g_strdelimit(flat, "\n\t", ' ');
    gtk_label_set_text(GTK_LABEL(c->sel_label), flat);
    g_free(flat);
  }
  return G_SOURCE_REMOVE;
}
void od_chat_doc_changed(GtkWidget *w) {
  Chat *c = chat_of(w);
  if (!c->sel_id && gtk_widget_get_mapped(w)) c->sel_id = g_timeout_add(120, selection_idle, c);
}
static void on_sel_off(GtkWidget *b, Chat *c) { c->sel_off = TRUE; gtk_widget_hide(c->sel_chip); }
static gboolean on_entry_focus(GtkWidget *w, GdkEventFocus *e, Chat *c) {
  od_chat_doc_changed(c->root);
  if (e->in) od_css(c->composer, "od-on"); else gtk_style_context_remove_class(gtk_widget_get_style_context(c->composer), "od-on");
  return FALSE;
}

static void on_pick_model(GtkWidget *row, Chat *c) {
  OdService *s = od_service_by_id(g_object_get_data(G_OBJECT(row), "od-service"));
  const char *m = g_object_get_data(G_OBJECT(row), "od-model");
  if (!s) return;
  if (g_strcmp0(s->model, m)) s->text_tools = FALSE;
  char *copy = g_strdup(m);
  g_free(s->model);
  s->model = copy;
  od_service_set_current(s);
}

static void on_pick_settings(GtkWidget *row, Chat *c) { c->ops.settings(FALSE, c->ops.data); }

static void filter_models(GtkEntry *e, GtkWidget *box) {
  char *q = g_utf8_casefold(gtk_entry_get_text(e), -1);
  GList *k = gtk_container_get_children(GTK_CONTAINER(box));
  for (GList *l = k; l; l = l->next) {
    const char *m = g_object_get_data(G_OBJECT(l->data), "od-model");
    char *f = m ? g_utf8_casefold(m, -1) : NULL;
    gtk_widget_set_visible(l->data, !*q || (f && strstr(f, q)));
    g_free(f);
  }
  g_list_free(k);
  g_free(q);
}

static void pick_extra(Chat *c, char **to, GPtrArray *l, int i) {
  g_free(*to);
  *to = g_strdup(i > 0 ? ((OdModel *)l->pdata[i - 1])->id : NULL);
  od_services_save();
  od_services_changed();
}
static void pick_agent(GtkWidget *w, int i, gpointer c) { OdService *s = od_service_current(); if (s) pick_extra(c, &s->agent, s->agents, i); }
static void pick_effort(GtkWidget *w, int i, gpointer c) { OdService *s = od_service_current(); if (s) pick_extra(c, &s->effort, s->efforts, i); }

static void extra_row(Chat *c, GtkWidget *box, const char *icon, const char *title, GPtrArray *l, const char *now, void (*cb)(GtkWidget *, int, gpointer)) {
  if (!l->len) return;
  const char **n = g_new0(const char *, l->len + 1);
  int at = 0;
  n[0] = _("Авто");
  for (guint i = 0; i < l->len; i++) { OdModel *m = l->pdata[i]; n[i + 1] = m->name ? m->name : m->id; if (!g_strcmp0(m->id, now)) at = i + 1; }
  GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *t = lab(title, "od-ai-meta");
  od_css(h, "od-ai-extra");
  gtk_box_pack_start(GTK_BOX(h), od_icon_new(icon, 16), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), t, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(h), od_dropdown_new(n, l->len + 1, at, cb, c), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
  g_free(n);
}

static void on_models(GtkWidget *b, Chat *c) {
  GPtrArray *all = od_services();
  if (!all->len) { c->ops.settings(TRUE, c->ops.data); return; }
  GtkWidget *p = od_popover_new(b), *list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *sw = gtk_scrolled_window_new(NULL, NULL);
  guint total = 0;
  for (guint i = 0; i < all->len; i++) total += ((OdService *)all->pdata[i])->models->len;
  if (total > 12) {
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(e), _("Найти модель"));
    g_signal_connect(e, "changed", G_CALLBACK(filter_models), list);
    gtk_widget_set_margin_bottom(e, 4);
    gtk_box_pack_start(GTK_BOX(od_popover_box(p)), e, FALSE, FALSE, 0);
  }
  OdService *cur = od_service_current();
  if (od_service_is_cli(cur) && (cur->agents->len || cur->efforts->len)) {
    extra_row(c, od_popover_box(p), "brain", _("Агент"), cur->agents, cur->agent, pick_agent);
    extra_row(c, od_popover_box(p), "bolt", _("Усилие"), cur->efforts, cur->effort, pick_effort);
    od_popover_add_separator(p);
  }
  for (guint i = 0; i < all->len; i++) {
    OdService *s = all->pdata[i];
    GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
    od_css(h, "od-ai-menuhead");
    gtk_box_pack_start(GTK_BOX(h), od_service_logo_new(s, 15), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(h), lab(s->name, "od-ai-meta"), FALSE, FALSE, 0);
    if (od_place(s->url) == OD_PLACE_INTERNET) gtk_box_pack_start(GTK_BOX(h), od_icon_new("world", 13), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(list), h, FALSE, FALSE, 0);
    for (guint k = 0; k < MAX(1, s->models->len); k++) {
      OdModel *m = s->models->len ? s->models->pdata[k] : NULL;
      const char *id = m ? m->id : s->model;
      if (!id) continue;
      GtkWidget *r = od_menu_row_new(NULL, m && m->name ? m->name : id, NULL);
      if (s == cur && !g_strcmp0(id, s->model)) od_css(r, "od-current");
      g_object_set_data_full(G_OBJECT(r), "od-service", g_strdup(s->id), g_free);
      g_object_set_data_full(G_OBJECT(r), "od-model", g_strdup(id), g_free);
      g_signal_connect(r, "clicked", G_CALLBACK(on_pick_model), c);
      g_signal_connect_swapped(r, "clicked", G_CALLBACK(gtk_popover_popdown), p);
      gtk_box_pack_start(GTK_BOX(list), r, FALSE, FALSE, 0);
    }
  }
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 360);
  od_css(sw, "od-ai-hscroll");
  gtk_container_add(GTK_CONTAINER(sw), list);
  gtk_box_pack_start(GTK_BOX(od_popover_box(p)), od_fog_wrap(sw, 0x101010, OD_FOG_TOP | OD_FOG_BOTTOM), FALSE, FALSE, 0);
  od_popover_add_separator(p);
  od_popover_add_row(p, od_menu_row_new("settings", _("Настройки ИИ"), NULL), G_CALLBACK(on_pick_settings), c);
  gtk_widget_show_all(od_popover_box(p));
  od_popover_once(p);
  gtk_popover_popup(GTK_POPOVER(p));
}

static void folder_label(Chat *c) {
  gboolean on = c->folder != NULL;
  gtk_widget_set_visible(c->f_label, on);
  if (on) od_css(c->f_chip, "od-on"); else gtk_style_context_remove_class(gtk_widget_get_style_context(c->f_chip), "od-on");
  if (!on) return;
  int done, total;
  gboolean busy = od_folder_state(c->folder, &done, &total);
  char *base = g_path_get_basename(od_folder_path(c->folder)), *t = busy && total ? g_strdup_printf("%d %%", 100 * done / total) : g_strdup(base);
  if (strcmp(gtk_label_get_text(GTK_LABEL(c->f_label)), t)) gtk_label_set_text(GTK_LABEL(c->f_label), t);
  g_free(base); g_free(t);
}
static void folder_changed(gpointer data) { folder_label(data); }

static void talk_load(Chat *c) {
  g_free(c->key);
  c->key = key_for(c, c->doc);
  g_free(c->id);
  c->id = latest_for(c->key);
  od_agent_clear(c->agent);
  clear_list(c);
  history_load(c);
  c->stick = TRUE;
  refresh(c);
  update_send(c);
  ring_update(c);
  follow(c);
}

static void set_folder(Chat *c, const char *path) {
  if (c->folder && path && !strcmp(path, od_folder_path(c->folder))) return;
  if (!c->folder && !path) return;
  stop(c);
  g_clear_pointer(&c->folder, od_folder_free);
  if (path) {
    c->folder = od_folder_new(path, folder_changed, c);
    char *old = od_setting_string("ai_folders", ""), **l = g_strsplit(old, "\n", -1);
    GString *s = g_string_new(od_folder_path(c->folder));
    for (int i = 0, n = 1; l[i] && n < 4; i++) if (*l[i] && strcmp(l[i], od_folder_path(c->folder))) { g_string_append_printf(s, "\n%s", l[i]); n++; }
    od_setting_set_string("ai_folders", s->str);
    g_string_free(s, TRUE);
    g_strfreev(l);
    g_free(old);
  }
  folder_label(c);
  talk_load(c);
  od_chat_focus(c->root);
}

static void on_folder_pick(GtkWidget *row, Chat *c) {
  char *p = g_strdup(g_object_get_data(G_OBJECT(row), "od-path"));
  set_folder(c, p);
  g_free(p);
}

static gboolean choose_folder(gpointer data) {
  Chat *c = data;
  GtkWidget *top = gtk_widget_get_toplevel(c->root);
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Папка для поиска"), GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL, GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, _("Выбрать"), _("Отмена"));
  char *dir = c->folder ? g_strdup(od_folder_path(c->folder)) : c->doc ? g_path_get_dirname(c->doc->path) : g_strdup(g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS));
  if (dir) gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(n), dir);
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) {
    char *f = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
    if (f) set_folder(c, f);
    g_free(f);
  }
  g_object_unref(n);
  g_free(dir);
  return G_SOURCE_REMOVE;
}
static void on_folder_other(GtkWidget *row, Chat *c) { g_timeout_add_full(G_PRIORITY_DEFAULT, 120, choose_folder, c, NULL); }

static gboolean folder_row(Chat *c, GtkWidget *p, GHashTable *seen, const char *path) {
  if (!path || !*path || g_hash_table_contains(seen, path) || !g_file_test(path, G_FILE_TEST_IS_DIR)) return FALSE;
  g_hash_table_add(seen, g_strdup(path));
  char *base = g_path_get_basename(path);
  GtkWidget *r = od_menu_row_new("folder", base, NULL);
  if (c->folder && !strcmp(path, od_folder_path(c->folder))) od_css(r, "od-current");
  g_object_set_data_full(G_OBJECT(r), "od-path", g_strdup(path), g_free);
  od_popover_add_row(p, r, G_CALLBACK(on_folder_pick), c);
  g_free(base);
  return TRUE;
}

static void on_folder(GtkWidget *b, Chat *c) {
  GtkWidget *p = od_popover_new(b), *box = od_popover_box(p);
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GtkWidget *h = lab(_("Где искать ответы"), "od-ai-meta");
  od_css(h, "od-ai-menuhead");
  gtk_box_pack_start(GTK_BOX(box), h, FALSE, FALSE, 0);
  GtkWidget *r = od_menu_row_new(c->doc ? "file" : "home", c->doc ? _("Только открытый документ") : _("Без папки"), NULL);
  if (!c->folder) od_css(r, "od-current");
  od_popover_add_row(p, r, G_CALLBACK(on_folder_pick), c);
  od_popover_add_separator(p);
  if (c->folder) folder_row(c, p, seen, od_folder_path(c->folder));
  char *dir = c->doc ? g_path_get_dirname(c->doc->path) : NULL, *drafts = g_build_filename(g_get_user_cache_dir(), "docs", "new", NULL);
  if (dir && !g_str_has_prefix(dir, drafts) && strcmp(dir, g_get_home_dir())) folder_row(c, p, seen, dir);
  char *old = od_setting_string("ai_folders", ""), **l = g_strsplit(old, "\n", -1);
  for (int i = 0; l[i]; i++) folder_row(c, p, seen, l[i]);
  const char *docs = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
  if (docs && strcmp(docs, g_get_home_dir())) folder_row(c, p, seen, docs);
  if (g_hash_table_size(seen)) od_popover_add_separator(p);
  od_popover_add_row(p, od_menu_row_new("folder-open", _("Другая папка…"), NULL), G_CALLBACK(on_folder_other), c);
  if (c->folder) {
    int done, total;
    gboolean busy = od_folder_state(c->folder, &done, &total);
    char *t = busy ? g_strdup_printf(_("Прочитано %d из %d"), done, total) : g_strdup_printf("%d %s", total, od_plural(total, "документ", "документа", "документов", "document", "documents"));
    GtkWidget *s = lab(t, "od-ai-meta");
    od_css(s, "od-ai-menuhead");
    gtk_box_pack_start(GTK_BOX(box), s, FALSE, FALSE, 0);
    g_free(t);
  }
  g_strfreev(l);
  g_free(old); g_free(dir); g_free(drafts);
  g_hash_table_unref(seen);
  gtk_widget_show_all(box);
  od_popover_once(p);
  gtk_popover_popup(GTK_POPOVER(p));
}

typedef struct { const char *kind, *icon, *q; } Idea;
static const Idea ideas[] = {
  {"home", "file-plus", N_("Создай таблицу расходов на месяц")}, {"home", "folder", N_("Найди ответ в папке документов")},
  {"home", "bulb", N_("Что умеет Docs?")}, {"home", "highlight", N_("Как выделить текст маркером в PDF?")},
  {"home", "presentation", N_("Сделай презентацию на пять слайдов о моём проекте")}, {"home", "file-text", N_("Напиши заявление на отпуск")},
  {"home", "lock", N_("Как поставить пароль на документ?")}, {"home", "file-type-pdf", N_("Как сохранить документ в PDF?")},
  {"home", "calendar", N_("Сделай план дел на неделю в таблице")}, {"home", "palette", N_("Как сменить тему оформления?")},
  {"home", "file-text", N_("Составь резюме: я расскажу о себе")}, {"home", "keyboard", N_("Какие горячие клавиши самые полезные?")},
  {"doc", "list", N_("Перескажи документ коротко")}, {"doc", "search", N_("Где говорится о сроках и деньгах?")},
  {"doc", "writing", N_("Найди и исправь ошибки в тексте")}, {"doc", "bulb", N_("Сделай текст проще и понятнее")},
  {"doc", "language", N_("Переведи документ на английский")}, {"doc", "list-numbers", N_("Составь план по заголовкам")},
  {"doc", "arrows-horizontal", N_("Сделай страницы альбомными")}, {"doc", "message-question", N_("Какие главные мысли в документе?")},
  {"read", "list", N_("Перескажи документ коротко")}, {"read", "search", N_("Где говорится о сроках и деньгах?")},
  {"read", "bulb", N_("Объясни эту страницу простыми словами")}, {"read", "calendar", N_("Найди все даты и суммы")},
  {"read", "book-2", N_("Составь список главных терминов")}, {"read", "message-question", N_("Задай мне пять вопросов по тексту")},
  {"sheet", "chart-bar", N_("Какие главные выводы из этой таблицы?")}, {"sheet", "math-function", N_("Добавь строку с итогами")},
  {"sheet", "alert-triangle", N_("Найди ошибки и странные значения")}, {"sheet", "chart-bar", N_("Построй диаграмму по этим данным")},
  {"sheet", "sort-descending", N_("Отсортируй по самому большому значению")}, {"sheet", "math-function", N_("Посчитай среднее по каждому столбцу")},
  {"sheet", "table", N_("Закрепи первую строку")},
  {"slides", "list", N_("О чём эта презентация?")}, {"slides", "pencil", N_("Сделай заголовки короче и ярче")},
  {"slides", "notes", N_("Напиши, что говорить на каждом слайде")}, {"slides", "file-plus", N_("Добавь слайд с выводами")},
  {"slides", "writing", N_("Проверь ошибки на всех слайдах")}, {"slides", "message-question", N_("Как показать презентацию на весь экран?")},
  {"folder", "list", N_("Какие документы здесь лежат и о чём они?")}, {"folder", "search", N_("Где в этих документах говорится о сроках?")},
  {"folder", "math-function", N_("Собери все суммы из документов в одну таблицу")}, {"folder", "alert-triangle", N_("Найди противоречия между документами")},
  {"folder", "calendar", N_("Какие сроки истекают скоро?")},
};
enum { SHOWN = 3 };

typedef struct { Chat *c; const char *kind; GtkWidget *row[SHOWN]; int now[SHOWN], next_slot; guint timer; gint64 fade; int fading; gboolean swapped; } Ideas;

static void on_suggest(GtkWidget *b, Chat *c);
static int idea_pick(Ideas *d) {
  int pool[G_N_ELEMENTS(ideas)], n = 0;
  for (guint i = 0; i < G_N_ELEMENTS(ideas); i++) {
    if (strcmp(ideas[i].kind, d->kind)) continue;
    gboolean shown = FALSE;
    for (int k = 0; k < SHOWN; k++) shown |= d->now[k] == (int)i || (d->now[k] >= 0 && !strcmp(_(ideas[d->now[k]].q), _(ideas[i].q)));
    if (!shown) pool[n++] = i;
  }
  return n ? pool[g_random_int_range(0, n)] : -1;
}

static void idea_set(Ideas *d, int k, int i) {
  GtkWidget *b = d->row[k];
  d->now[k] = i;
  od_icon_set_name(od_button_get_icon(b), ideas[i].icon);
  gtk_label_set_text(g_object_get_data(G_OBJECT(b), "od-label"), _(ideas[i].q));
  g_object_set_data(G_OBJECT(b), "od-q", (gpointer)_(ideas[i].q));
  g_object_set_data(G_OBJECT(b), "od-folder", GINT_TO_POINTER(!strcmp(ideas[i].kind, "home") && !strcmp(ideas[i].icon, "folder")));
}

static gboolean idea_fade(GtkWidget *w, GdkFrameClock *f, gpointer data) {
  Ideas *d = data;
  double t = (g_get_monotonic_time() - d->fade) / 1e6;
  GtkWidget *b = d->row[d->fading];
  if (t < .25) gtk_widget_set_opacity(b, 1 - t / .25);
  else {
    if (!d->swapped) { int i = idea_pick(d); if (i >= 0) idea_set(d, d->fading, i); d->swapped = TRUE; }
    gtk_widget_set_opacity(b, MIN(1, (t - .25) / .35));
    if (t >= .6) { gtk_widget_set_opacity(b, 1); return G_SOURCE_REMOVE; }
  }
  return G_SOURCE_CONTINUE;
}

static gboolean idea_turn(gpointer data) {
  Ideas *d = data;
  GtkWidget *box = gtk_widget_get_parent(d->row[0]);
  if (!gtk_widget_get_mapped(box)) return G_SOURCE_CONTINUE;
  for (int k = 0; k < SHOWN; k++) if (gtk_widget_get_state_flags(d->row[k]) & GTK_STATE_FLAG_PRELIGHT) return G_SOURCE_CONTINUE;
  d->fading = d->next_slot;
  d->next_slot = (d->next_slot + 1) % SHOWN;
  d->fade = g_get_monotonic_time();
  d->swapped = FALSE;
  gtk_widget_add_tick_callback(box, idea_fade, d, NULL);
  return G_SOURCE_CONTINUE;
}

static void ideas_free(gpointer p) { Ideas *d = p; if (d->timer) g_source_remove(d->timer); g_free(d); }

static void on_idea(GtkWidget *b, Chat *c) {
  if (g_object_get_data(G_OBJECT(b), "od-folder")) on_folder(b, c);
  else on_suggest(b, c);
}

static GtkWidget *ideas_new(Chat *c, const char *kind) {
  Ideas *d = g_new0(Ideas, 1);
  d->c = c; d->kind = kind;
  for (int k = 0; k < SHOWN; k++) d->now[k] = -1;
  GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  od_css(v, "od-ai-ideas");
  gtk_widget_set_margin_top(v, 16);
  gtk_widget_set_halign(v, GTK_ALIGN_CENTER);
  for (int k = 0; k < SHOWN; k++) {
    GtkWidget *b = od_button_new_with_label("bulb", "");
    od_css(b, "od-ai-idea");
    GList *l = gtk_container_get_children(GTK_CONTAINER(gtk_bin_get_child(GTK_BIN(b))));
    GtkWidget *label = g_list_last(l)->data;
    g_list_free(l);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 32);
    g_object_set_data(G_OBJECT(b), "od-label", label);
    g_signal_connect(b, "clicked", G_CALLBACK(on_idea), c);
    d->row[k] = b;
    int i = idea_pick(d);
    if (i < 0) break;
    idea_set(d, k, i);
    gtk_box_pack_start(GTK_BOX(v), b, FALSE, FALSE, 0);
  }
  g_object_set_data_full(G_OBJECT(v), "od-ideas", d, ideas_free);
  if (od_animations_enabled(c->root)) d->timer = g_timeout_add_seconds(6, idea_turn, d);
  return v;
}

static void on_suggest(GtkWidget *b, Chat *c) { send_text(c, g_object_get_data(G_OBJECT(b), "od-q")); }
static void on_connect(GtkWidget *b, Chat *c) { c->ops.settings(TRUE, c->ops.data); }

static void build_empty(Chat *c) {
  gtk_container_foreach(GTK_CONTAINER(c->empty), (GtkCallback)gtk_widget_destroy, NULL);
  OdService *s = od_service_current();
  GtkWidget *st = od_figure_new(OD_FIG_HELLO), *t, *d;
  gtk_widget_set_halign(st, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(c->empty), st, FALSE, FALSE, 4);
  t = gtk_label_new(s ? od_pixels_on() ? _("Привет, я Листик") : _("Чем помочь?") : _("Подключите свой ИИ"));
  od_css(t, "od-ai-hello");
  gtk_box_pack_start(GTK_BOX(c->empty), t, FALSE, FALSE, 0);
  char *base = c->folder ? g_path_get_basename(od_folder_path(c->folder)) : NULL, *all = base ? g_strdup_printf(_("Спросите сразу обо всех документах папки «%s»"), base) : NULL;
  d = gtk_label_new(s ? all ? all : c->doc ? _("Спросите о документе, попросите что-то найти или изменить") : _("Спросите, как что-то сделать в Docs, или попросите создать документ")
                      : _("Ollama, LM Studio и другие программы на этом компьютере работают без интернета. Ещё можно подключить свой сервер или сервис с ключом."));
  g_free(base); g_free(all);
  gtk_label_set_line_wrap(GTK_LABEL(d), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(d), 34);
  gtk_label_set_justify(GTK_LABEL(d), GTK_JUSTIFY_CENTER);
  od_css(d, "od-ai-sub");
  gtk_box_pack_start(GTK_BOX(c->empty), d, FALSE, FALSE, 0);
  if (!s) {
    GtkWidget *b = od_primary_button_new(_("Подключить"));
    gtk_widget_set_halign(b, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(b, 12);
    g_signal_connect(b, "clicked", G_CALLBACK(on_connect), c);
    gtk_box_pack_start(GTK_BOX(c->empty), b, FALSE, FALSE, 0);
  } else {
    const char *kind = "home";
    if (c->folder) kind = "folder";
    else if (c->doc) {
      char *e = g_ascii_strdown(strrchr(c->doc->path, '.') ? strrchr(c->doc->path, '.') + 1 : "", -1);
      kind = strstr("xlsx xlsm xls ods csv tsv xlsb xltx fods ots", e) ? "sheet" : strstr("pptx ppt odp pptm ppsx potx fodp otp pps pot", e) ? "slides" : c->doc->ai && c->doc->ai->apply && !(c->doc->caps & OD_CAP_SIDEBAR && strstr("pdf djvu epub", e)) ? "doc" : "read";
      g_free(e);
    }
    GtkWidget *v = ideas_new(c, kind);
    gtk_box_pack_start(GTK_BOX(c->empty), v, FALSE, FALSE, 0);
  }
  gtk_widget_show_all(c->empty);
}

static gboolean needs_net(OdService *s) { return s && (od_place(s->url) != OD_PLACE_DEVICE || od_service_is_cli(s)); }

static void offline_show(Chat *c) {
  if (!c->offline) return;
  OdService *s = od_service_current();
  gboolean portal = needs_net(s) && !od_service_is_cli(s) && od_place(s->url) == OD_PLACE_INTERNET && od_net_portal();
  gboolean show = needs_net(s) && od_net_offline();
  if (portal && !show) gtk_label_set_text(GTK_LABEL(c->offline_label), _("Сеть просит сначала войти: откройте браузер и пройдите страницу входа Wi-Fi."));
  show = show || portal;
  if (show && !portal) {
    char *t = od_service_is_cli(s) ? g_strdup_printf(_("Нет сети. %s обычно работает через интернет и сейчас может не ответить."), s->name)
            : od_place(s->url) == OD_PLACE_LAN ? g_strdup_printf(_("Нет сети. %s в домашней сети сейчас недоступен."), s->name)
            : g_strdup_printf(_("Нет сети. %s работает через интернет: отправить вопрос можно, когда сеть вернётся."), s->name);
    gtk_label_set_text(GTK_LABEL(c->offline_label), t);
    g_free(t);
  }
  gtk_widget_set_visible(c->offline, show);
}
static void on_network(GNetworkMonitor *m, gboolean up, Chat *c) { offline_show(c); }

static void refresh(Chat *c) {
  OdService *s = od_service_current();
  OdModel *m = od_service_model(s);
  gtk_label_set_text(GTK_LABEL(c->model_name), !s ? _("Подключить ИИ") : od_service_is_cli(s) && !g_strcmp0(s->model, "default") ? s->name : m && m->name ? m->name : s->model && *s->model ? s->model : _("Выбрать модель"));
  gtk_container_foreach(GTK_CONTAINER(c->model_logo), (GtkCallback)gtk_widget_destroy, NULL);
  GtkWidget *l = s ? od_model_logo_new(s, s->model, 17) : od_icon_new("plug", 17);
  gtk_container_add(GTK_CONTAINER(c->model_logo), l);
  gtk_widget_show_all(c->model_logo);
  offline_show(c);
  ring_update(c);
  if (c->past_on) return;
  if (!c->notes->len && !od_agent_busy(c->agent)) { build_empty(c); gtk_stack_set_visible_child_name(GTK_STACK(c->stack), "empty"); }
  else gtk_stack_set_visible_child_name(GTK_STACK(c->stack), "list");
}
static void on_services(gpointer data) { refresh(data); }

static void on_new(GtkWidget *b, Chat *c) {
  stop(c);
  od_agent_clear(c->agent);
  clear_list(c);
  g_clear_pointer(&c->id, g_free);
  g_clear_pointer(&c->named, g_free);
  if (c->doc && c->doc->ai) c->doc->ai->clear_marks(c->doc);
  refresh(c);
  update_send(c);
  ring_update(c);
  od_chat_focus(c->root);
}

static void on_close(GtkWidget *b, Chat *c) { c->ops.close(c->ops.data); }

static void past_fill(Chat *c);

static void past_load(Chat *c, const char *id, const char *key) {
  if (!id_ok(id) || !g_strcmp0(id, c->id)) return;
  stop(c);
  od_agent_clear(c->agent);
  clear_list(c);
  if (c->doc && c->doc->ai) c->doc->ai->clear_marks(c->doc);
  g_free(c->id); c->id = g_strdup(id);
  if (key && *key && !c->folder) { g_free(c->key); c->key = g_strdup(key); }
  history_load(c);
  c->stick = TRUE;
}

static void past_leave(Chat *c) {
  if (!c->past_on) return;
  c->past_on = FALSE;
  if (c->past_wait) { g_source_remove(c->past_wait); c->past_wait = 0; }
  gtk_style_context_remove_class(gtk_widget_get_style_context(c->past), "od-on");
  gtk_widget_show(c->composer);
  refresh(c);
  update_send(c);
  ring_update(c);
  follow(c);
  od_chat_focus(c->root);
}

static void past_show(Chat *c) {
  history_save(c);
  c->past_on = TRUE;
  od_css(c->past, "od-on");
  gtk_entry_set_text(GTK_ENTRY(c->past_find), "");
  past_fill(c);
  gtk_widget_hide(c->composer);
  gtk_stack_set_visible_child_name(GTK_STACK(c->stack), "past");
  gtk_widget_grab_focus(c->past_find);
}

static void on_past(GtkWidget *b, Chat *c) { if (c->past_on) past_leave(c); else past_show(c); }

static void past_open(GtkListBox *list, GtkListBoxRow *row, Chat *c) {
  const char *id = g_object_get_data(G_OBJECT(row), "od-id");
  if (!id) return;
  past_load(c, id, g_object_get_data(G_OBJECT(row), "od-key"));
  past_leave(c);
}

static void past_remove(Chat *c, const char *id) {
  if (!id_ok(id)) return;
  char *f = chat_file(id);
  remove(f);
  g_free(f);
  index_drop(id);
  if (!g_strcmp0(id, c->id)) {
    stop(c);
    od_agent_clear(c->agent);
    clear_list(c);
    g_clear_pointer(&c->id, g_free);
    g_clear_pointer(&c->named, g_free);
  }
}

typedef struct { GtkWidget *acts, *ask; guint back; } PastAsk;
static gboolean ask_back(gpointer data) {
  PastAsk *a = data;
  a->back = 0;
  gtk_widget_hide(a->ask);
  gtk_widget_show(a->acts);
  return G_SOURCE_REMOVE;
}
static void ask_free(gpointer data) { PastAsk *a = data; if (a->back) g_source_remove(a->back); g_free(a); }
static void past_trash(GtkWidget *b, GtkWidget *row) {
  PastAsk *a = g_object_get_data(G_OBJECT(row), "od-ask");
  gtk_widget_hide(a->acts);
  gtk_widget_show(a->ask);
  if (a->back) g_source_remove(a->back);
  a->back = g_timeout_add(4000, ask_back, a);
}
static void past_keep(GtkWidget *b, GtkWidget *row) { PastAsk *a = g_object_get_data(G_OBJECT(row), "od-ask"); if (a->back) g_source_remove(a->back); ask_back(a); }
static void past_drop(GtkWidget *b, GtkWidget *row) {
  Chat *c = g_object_get_data(G_OBJECT(row), "od-chat");
  past_remove(c, g_object_get_data(G_OBJECT(row), "od-id"));
  past_fill(c);
}

static void name_done(GtkWidget *e, GtkWidget *row) {
  Chat *c = g_object_get_data(G_OBJECT(row), "od-chat");
  const char *id = g_object_get_data(G_OBJECT(row), "od-id");
  char *t = one_line(gtk_entry_get_text(GTK_ENTRY(e)), 120);
  if (*t && id_ok(id)) {
    if (!g_strcmp0(id, c->id)) { g_free(c->named); c->named = g_strdup(t); history_save(c); }
    else {
      char *f = chat_file(id);
      JsonParser *p = json_parser_new();
      JsonNode *root = json_parser_load_from_file(p, f, NULL) ? json_parser_get_root(p) : NULL;
      if (root && JSON_NODE_HOLDS_OBJECT(root)) {
        JsonObject *o = json_node_get_object(root);
        json_object_set_string_member(o, "title", t);
        json_object_set_boolean_member(o, "named", TRUE);
        char *text = json_to_string(root, FALSE);
        g_file_set_contents_full(f, text, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
        g_free(text);
        JsonArray *a = od_js_arr(o, "notes");
        index_put(id, od_js_str(o, "key", ""), t, od_js_str(o, "where", NULL), od_js_int(o, "time", 0), a ? json_array_get_length(a) : 0, TRUE);
      }
      g_object_unref(p);
      g_free(f);
    }
  }
  g_free(t);
  past_fill(c);
}
static gboolean name_key(GtkWidget *e, GdkEventKey *k, GtkWidget *row) {
  if (k->keyval != GDK_KEY_Escape) return FALSE;
  past_fill(g_object_get_data(G_OBJECT(row), "od-chat"));
  return TRUE;
}
static void past_name(GtkWidget *b, GtkWidget *row) {
  GtkWidget *title = g_object_get_data(G_OBJECT(row), "od-title"), *box = gtk_widget_get_parent(title), *e = gtk_entry_new();
  gtk_entry_set_text(GTK_ENTRY(e), gtk_label_get_text(GTK_LABEL(title)));
  od_css(e, "od-ai-pastname");
  gtk_widget_hide(title);
  gtk_box_pack_start(GTK_BOX(box), e, FALSE, FALSE, 0);
  gtk_box_reorder_child(GTK_BOX(box), e, 0);
  g_signal_connect(e, "activate", G_CALLBACK(name_done), row);
  g_signal_connect(e, "key-press-event", G_CALLBACK(name_key), row);
  gtk_widget_show(e);
  gtk_widget_grab_focus(e);
}

static char *group_of(gint64 t, GDateTime *today) {
  GDateTime *d = g_date_time_new_from_unix_local(t);
  GDateTime *day = g_date_time_new_local(g_date_time_get_year(d), g_date_time_get_month(d), g_date_time_get_day_of_month(d), 0, 0, 0);
  int ago = (int)(g_date_time_difference(today, day) / G_TIME_SPAN_DAY);
  char *r = ago <= 0 ? g_strdup(_("Сегодня")) : ago == 1 ? g_strdup(_("Вчера")) : ago < 7 ? g_strdup(_("Последние 7 дней")) : ago < 30 ? g_strdup(_("Последние 30 дней"))
          : g_date_time_get_year(d) == g_date_time_get_year(today) ? g_strdup(od_calendar_name("months", g_date_time_get_month(d) - 1))
          : g_strdup_printf("%s %d", od_calendar_name("months", g_date_time_get_month(d) - 1), g_date_time_get_year(d));
  g_date_time_unref(d); g_date_time_unref(day);
  return r;
}

static char *when_text(gint64 t, GDateTime *today) {
  GDateTime *d = g_date_time_new_from_unix_local(t);
  char *r = g_date_time_get_year(d) == g_date_time_get_year(today) && g_date_time_get_day_of_year(d) == g_date_time_get_day_of_year(today) ? od_format_clock(d) : od_format_date(t, TRUE);
  g_date_time_unref(d);
  return r;
}

static gboolean past_has(JsonObject *o, const char *q) {
  if (!*q) return TRUE;
  char *head = g_strconcat(od_js_str(o, "title", ""), " ", od_js_str(o, "where", ""), NULL), *fold = g_utf8_casefold(head, -1);
  gboolean yes = strstr(fold, q) != NULL;
  g_free(head); g_free(fold);
  const char *id = od_js_str(o, "id", NULL);
  if (yes || !id_ok(id)) return yes;
  char *f = chat_file(id);
  JsonParser *p = json_parser_new();
  JsonNode *root = json_parser_load_from_file(p, f, NULL) ? json_parser_get_root(p) : NULL;
  JsonArray *a = root && JSON_NODE_HOLDS_OBJECT(root) ? od_js_arr(json_node_get_object(root), "notes") : NULL;
  for (guint i = 0; a && !yes && i < json_array_get_length(a); i++) {
    char *t = g_utf8_casefold(od_js_str(od_js_at(a, i), "text", ""), -1);
    yes = strstr(t, q) != NULL;
    g_free(t);
  }
  g_object_unref(p);
  g_free(f);
  return yes;
}

static GtkWidget *past_row(Chat *c, JsonObject *o, GDateTime *today) {
  const char *id = od_js_str(o, "id", NULL), *where = od_js_str(o, "where", ""), *key = od_js_str(o, "key", "");
  int count = od_js_int(o, "count", 0);
  GtkWidget *row = gtk_list_box_row_new(), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 3);
  od_css(row, "od-ai-pastrow");
  gboolean now = !g_strcmp0(id, c->id);
  if (now) od_css(row, "od-on");
  char *title = one_line(od_js_str(o, "title", ""), 120), *when = when_text(od_js_int(o, "time", 0), today);
  GtkWidget *t = lab(*title ? title : _("Без названия"), "od-ai-pasttitle");
  gtk_label_set_line_wrap(GTK_LABEL(t), TRUE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(t), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines(GTK_LABEL(t), 2);
  gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(t), 10);
  gtk_box_pack_start(GTK_BOX(v), t, FALSE, FALSE, 0);
  GtkWidget *meta = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  char *place = g_strdup(*where ? where : !strcmp(key, "new") ? _("Новый документ") : _("Главная"));
  GtkWidget *pl = lab(place, "od-ai-meta");
  gtk_label_set_ellipsize(GTK_LABEL(pl), PANGO_ELLIPSIZE_MIDDLE);
  gtk_box_pack_start(GTK_BOX(meta), pl, FALSE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(meta), lab("·", "od-ai-meta"), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(meta), lab(when, "od-ai-meta"), FALSE, FALSE, 0);
  if (count > 0) {
    char n[16];
    g_snprintf(n, sizeof n, "%d", count);
    gtk_box_pack_start(GTK_BOX(meta), lab("·", "od-ai-meta"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(meta), od_icon_new("message", 13), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(meta), lab(n, "od-ai-meta"), FALSE, FALSE, 0);
  }
  if (now) gtk_box_pack_start(GTK_BOX(meta), lab(_("сейчас открыт"), "od-ai-pastnow"), FALSE, FALSE, 4);
  gtk_box_pack_start(GTK_BOX(v), meta, FALSE, FALSE, 0);
  GtkWidget *icon = od_icon_new(g_str_has_prefix(key, "folder") || (*where && !strchr(where, '.')) ? "folder" : *where ? "file-text" : "home", 18);
  gtk_widget_set_valign(icon, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(h), icon, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(h), v, TRUE, TRUE, 0);
  PastAsk *a = g_new0(PastAsk, 1);
  a->acts = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  a->ask = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  od_css(a->acts, "od-ai-pastacts");
  GtkWidget *ren = od_button_new("pencil", 15), *del = od_button_new("trash", 15), *yes = gtk_button_new_with_label(_("Удалить")), *no = od_button_new("x", 15);
  od_css(ren, "od-ai-pastx"); od_css(del, "od-ai-pastx"); od_css(no, "od-ai-pastx");
  od_css(yes, "od-ai-pastdel");
  od_hint_set(ren, _("Переименовать"), NULL, NULL);
  od_hint_set(del, _("Удалить чат"), NULL, _("Спросит ещё раз прямо в строке"));
  g_signal_connect(ren, "clicked", G_CALLBACK(past_name), row);
  g_signal_connect(del, "clicked", G_CALLBACK(past_trash), row);
  g_signal_connect(yes, "clicked", G_CALLBACK(past_drop), row);
  g_signal_connect(no, "clicked", G_CALLBACK(past_keep), row);
  gtk_box_pack_start(GTK_BOX(a->acts), ren, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(a->acts), del, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(a->ask), yes, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(a->ask), no, FALSE, FALSE, 0);
  gtk_widget_set_valign(a->acts, GTK_ALIGN_START);
  gtk_widget_set_valign(a->ask, GTK_ALIGN_CENTER);
  gtk_box_pack_end(GTK_BOX(h), a->ask, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(h), a->acts, FALSE, FALSE, 0);
  gtk_widget_set_no_show_all(a->ask, TRUE);
  gtk_widget_show(yes);
  gtk_widget_show(no);
  gtk_container_add(GTK_CONTAINER(row), h);
  g_object_set_data_full(G_OBJECT(row), "od-ask", a, ask_free);
  g_object_set_data(G_OBJECT(row), "od-chat", c);
  g_object_set_data(G_OBJECT(row), "od-title", t);
  g_object_set_data_full(G_OBJECT(row), "od-id", g_strdup(id), g_free);
  g_object_set_data_full(G_OBJECT(row), "od-key", g_strdup(key), g_free);
  g_free(title); g_free(when); g_free(place);
  return row;
}

static void past_note(Chat *c, GtkWidget *w) {
  GtkWidget *row = gtk_list_box_row_new();
  gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
  gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(row), FALSE);
  gtk_widget_set_can_focus(row, FALSE);
  od_css(row, "od-ai-pastnote");
  gtk_container_add(GTK_CONTAINER(row), w);
  gtk_container_add(GTK_CONTAINER(c->past_list), row);
}

static void past_fill(Chat *c) {
  gtk_container_foreach(GTK_CONTAINER(c->past_list), (GtkCallback)gtk_widget_destroy, NULL);
  char *q = g_utf8_casefold(g_strstrip(g_strdup(gtk_entry_get_text(GTK_ENTRY(c->past_find)))), -1);
  JsonArray *a = index_list();
  GDateTime *now = g_date_time_new_now_local(), *today = g_date_time_new_local(g_date_time_get_year(now), g_date_time_get_month(now), g_date_time_get_day_of_month(now), 0, 0, 0);
  char *group = NULL;
  int shown = 0, all = json_array_get_length(a);
  for (int i = 0; i < all; i++) {
    JsonObject *o = od_js_at(a, i);
    if (!past_has(o, q)) continue;
    char *g = group_of(od_js_int(o, "time", 0), today);
    if (g_strcmp0(g, group)) { past_note(c, lab(g, "od-ai-pastgroup")); g_free(group); group = g; }
    else g_free(g);
    gtk_container_add(GTK_CONTAINER(c->past_list), past_row(c, o, today));
    shown++;
  }
  if (!shown) {
    const char *say = *q ? _("Ничего не нашлось") : od_setting_bool("ai_history", TRUE) ? _("Здесь появятся ваши разговоры с ИИ") : _("Чаты не сохраняются: так выбрано в настройках");
    GtkWidget *e = lab(say, "od-ai-sub");
    gtk_label_set_line_wrap(GTK_LABEL(e), TRUE);
    gtk_label_set_xalign(GTK_LABEL(e), .5);
    gtk_label_set_justify(GTK_LABEL(e), GTK_JUSTIFY_CENTER);
    gtk_widget_set_margin_top(e, 40);
    past_note(c, e);
  }
  char *cnt = !all ? g_strdup("") : *q ? g_strdup_printf("%d / %d", shown, all) : g_strdup_printf("%d", all);
  gtk_label_set_text(GTK_LABEL(c->past_count), cnt);
  g_free(cnt);
  gtk_widget_set_sensitive(g_object_get_data(G_OBJECT(c->past_page), "od-all"), all > 0);
  gtk_widget_show_all(c->past_list);
  g_free(group); g_free(q);
  g_date_time_unref(now); g_date_time_unref(today);
  json_array_unref(a);
}

static gboolean past_search(gpointer data) { Chat *c = data; c->past_wait = 0; past_fill(c); return G_SOURCE_REMOVE; }
static void past_typed(GtkEditable *e, Chat *c) { if (c->past_wait) g_source_remove(c->past_wait); c->past_wait = g_timeout_add(180, past_search, c); }

static void past_clear(GtkWidget *b, Chat *c) {
  const char *labels[] = {_("Удалить все"), _("Отмена")};
  if (od_confirm(c->root, _("Удалить все чаты?"), _("Все разговоры с ИИ будут удалены с этого компьютера. Вернуть их будет нельзя."), labels, 2) != 0) return;
  JsonArray *a = index_list();
  for (guint i = 0; i < json_array_get_length(a); i++) past_remove(c, od_js_str(od_js_at(a, i), "id", NULL));
  json_array_unref(a);
  past_fill(c);
}

static GtkWidget *past_page_new(Chat *c) {
  GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  od_css(page, "od-ai-pastpage");
  GtkWidget *back = od_button_new("arrow-left", 18);
  od_hint_set(back, _("Назад к чату"), "Esc", NULL);
  g_signal_connect_swapped(back, "clicked", G_CALLBACK(past_leave), c);
  gtk_box_pack_start(GTK_BOX(top), back, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(top), lab(_("История чатов"), "od-ai-pasthead"), FALSE, FALSE, 0);
  c->past_count = lab("", "od-ai-meta");
  gtk_box_pack_end(GTK_BOX(top), c->past_count, FALSE, FALSE, 4);
  od_css(top, "od-ai-pasttop");
  gtk_box_pack_start(GTK_BOX(page), top, FALSE, FALSE, 0);
  c->past_find = gtk_search_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(c->past_find), _("Поиск по чатам"));
  od_css(c->past_find, "od-ai-pastfind");
  g_signal_connect(c->past_find, "changed", G_CALLBACK(past_typed), c);
  gtk_box_pack_start(GTK_BOX(page), c->past_find, FALSE, FALSE, 0);
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  od_css(sw, "od-ai-scroll");
  c->past_list = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(c->past_list), GTK_SELECTION_NONE);
  gtk_list_box_set_activate_on_single_click(GTK_LIST_BOX(c->past_list), TRUE);
  g_signal_connect(c->past_list, "row-activated", G_CALLBACK(past_open), c);
  od_css(c->past_list, "od-ai-pastlist");
  gtk_container_add(GTK_CONTAINER(sw), c->past_list);
  GtkWidget *fb = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(fb), sw);
  od_fog_add(fb, sw, GTK_POS_TOP, 0x0b0b0b);
  od_fog_add(fb, sw, GTK_POS_BOTTOM, 0x0b0b0b);
  gtk_widget_set_vexpand(fb, TRUE);
  gtk_box_pack_start(GTK_BOX(page), fb, TRUE, TRUE, 0);
  GtkWidget *foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *all = gtk_button_new_with_label(_("Удалить все"));
  od_css(foot, "od-ai-pastfoot");
  od_css(all, "od-ai-pastall");
  g_signal_connect(all, "clicked", G_CALLBACK(past_clear), c);
  GtkWidget *note = lab(_("Чаты хранятся только на этом компьютере"), "od-ai-meta");
  gtk_label_set_ellipsize(GTK_LABEL(note), PANGO_ELLIPSIZE_END);
  gtk_box_pack_start(GTK_BOX(foot), od_icon_new("shield-lock", 14), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(foot), note, TRUE, TRUE, 0);
  gtk_box_pack_end(GTK_BOX(foot), all, FALSE, FALSE, 0);
  g_object_set_data(G_OBJECT(page), "od-all", all);
  gtk_box_pack_start(GTK_BOX(page), foot, FALSE, FALSE, 0);
  return page;
}

void od_chat_doc_closing(GtkWidget *w) {
  Chat *c = chat_of(w);
  if (!c->creating && !c->folder) stop(c);
  c->doc = NULL;
  g_clear_pointer(&c->selection, g_free);
  gtk_widget_hide(c->sel_chip);
}

static gboolean focus_idle(gpointer w);
void od_chat_doc_opened(GtkWidget *w) {
  Chat *c = chat_of(w);
  OdDoc *d = c->ops.doc(c->ops.data);
  char *key = key_for(c, d);
  c->doc = d;
  if (d && c->go_path && !strcmp(d->path, c->go_path) && !c->go_id) c->go_id = g_timeout_add(350, go_now, c);
  if (c->creating) g_timeout_add_full(G_PRIORITY_DEFAULT, 350, focus_idle, g_object_ref(w), g_object_unref);
  c->creating = FALSE;
  gboolean same = c->folder && !g_strcmp0(key, c->key);
  if (same && !c->notes->len) refresh(c);
  if (same || od_agent_busy(c->agent)) { g_free(c->key); c->key = key; return; }
  g_free(key);
  talk_load(c);
}

static gboolean focus_idle(gpointer w) {
  Chat *c = chat_of(w);
  if (c && gtk_widget_get_mapped(c->entry)) gtk_widget_grab_focus(c->entry);
  return G_SOURCE_REMOVE;
}
void od_chat_focus(GtkWidget *w) {
  Chat *c = chat_of(w);
  c->want_focus = TRUE;
  if (gtk_widget_get_mapped(c->entry)) { c->want_focus = FALSE; gtk_widget_grab_focus(c->entry); }
}
void od_chat_ask(GtkWidget *w, const char *text) { send_text(chat_of(w), text); }
gboolean od_chat_busy(GtkWidget *w) { return od_agent_busy(chat_of(w)->agent); }

static void chat_free(gpointer p) {
  Chat *c = p;
  if (c->sel_id) g_source_remove(c->sel_id);
  if (c->go_id) g_source_remove(c->go_id);
  if (c->fit_id) g_source_remove(c->fit_id);
  if (c->past_wait) g_source_remove(c->past_wait);
  if (c->net_id) g_signal_handler_disconnect(g_network_monitor_get_default(), c->net_id);
  od_agent_free(c->agent);
  od_folder_free(c->folder);
  g_free(c->go_path); g_free(c->go_at);
  if (c->glass) cairo_surface_destroy(c->glass);
  g_ptr_array_unref(c->notes);
  g_string_free(c->think, TRUE);
  g_string_free(c->answer, TRUE);
  g_free(c->key); g_free(c->id); g_free(c->round_text); g_free(c->selection); g_free(c->pointed); g_free(c->named);
  g_free(c);
}

static void on_map(GtkWidget *w, Chat *c) {
  od_chat_doc_changed(w);
  follow(c);
  if (c->want_focus) g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, focus_idle, g_object_ref(w), g_object_unref);
  c->want_focus = FALSE;
}

GtkWidget *od_chat_new(const OdChatOps *ops) {
  Chat *c = g_new0(Chat, 1);
  c->ops = *ops;
  c->notes = g_ptr_array_new_with_free_func(note_free);
  c->think = g_string_new(NULL);
  c->answer = g_string_new(NULL);
  c->agent = od_agent_new(&agent_ops, c);
  c->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  od_css(c->root, "od-ai-panel");
  g_object_set_data_full(G_OBJECT(c->root), "od-chat", c, chat_free);
  g_signal_connect_after(c->root, "map", G_CALLBACK(on_map), c);

  GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  od_css(head, "od-ai-head");
  c->stars = od_pixels_on() ? od_figure_new(OD_FIG_FACE) : gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  if (!od_pixels_on()) gtk_widget_set_no_show_all(c->stars, TRUE);
  gtk_box_pack_start(GTK_BOX(head), c->stars, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(head), lab(od_pixels_on() ? _("Листик") : _("Помощник"), "od-ai-title"), FALSE, FALSE, 5);
  GtkWidget *x = od_button_new("x", 20), *nw = od_button_new("plus", 20);
  c->past = od_button_new("history", 20);
  g_signal_connect(x, "clicked", G_CALLBACK(on_close), c);
  g_signal_connect(nw, "clicked", G_CALLBACK(on_new), c);
  g_signal_connect(c->past, "clicked", G_CALLBACK(on_past), c);
  gtk_box_pack_end(GTK_BOX(head), x, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(head), nw, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(head), c->past, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->root), head, FALSE, FALSE, 0);

  c->stack = gtk_stack_new();
  gtk_stack_set_transition_type(GTK_STACK(c->stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
  gtk_stack_set_transition_duration(GTK_STACK(c->stack), 160);
  c->empty = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_widget_set_valign(c->empty, GTK_ALIGN_CENTER);
  od_css(c->empty, "od-ai-empty");
  GtkWidget *es = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(es), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  od_css(es, "od-ai-scroll");
  gtk_container_add(GTK_CONTAINER(es), c->empty);
  c->list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 16);
  od_css(c->list, "od-ai-list");
  c->scroll = gtk_scrolled_window_new(NULL, NULL);
  g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(c->scroll)), "changed", G_CALLBACK(on_height), c);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(c->scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  od_css(c->scroll, "od-ai-scroll");
  gtk_container_add(GTK_CONTAINER(c->scroll), c->list);
  gtk_widget_add_events(c->scroll, GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
  g_signal_connect(c->scroll, "scroll-event", G_CALLBACK(on_wheel), c);
  gtk_stack_add_named(GTK_STACK(c->stack), es, "empty");
  gtk_stack_add_named(GTK_STACK(c->stack), c->scroll, "list");
  c->past_page = past_page_new(c);
  gtk_stack_add_named(GTK_STACK(c->stack), c->past_page, "past");
  GtkWidget *layers = gtk_overlay_new();
  gtk_container_add(GTK_CONTAINER(layers), c->stack);
  gtk_box_pack_start(GTK_BOX(c->root), layers, TRUE, TRUE, 0);
  od_fog_add(layers, c->scroll, GTK_POS_TOP, 0x0b0b0b);
  g_signal_connect(c->stack, "draw", G_CALLBACK(behind_draw), c);
  g_signal_connect_after(c->stack, "draw", G_CALLBACK(fade_draw), c);

  c->composer = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
  od_css(c->composer, "od-ai-composer");
  c->sel_chip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  od_css(c->sel_chip, "od-ai-sel");
  c->sel_label = lab("", "od-ai-meta");
  gtk_label_set_ellipsize(GTK_LABEL(c->sel_label), PANGO_ELLIPSIZE_END);
  GtkWidget *so = od_button_new("x", 14);
  g_signal_connect(so, "clicked", G_CALLBACK(on_sel_off), c);
  gtk_box_pack_start(GTK_BOX(c->sel_chip), od_icon_new("cursor-text", 15), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->sel_chip), c->sel_label, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(c->sel_chip), so, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->composer), c->sel_chip, FALSE, FALSE, 0);
  c->offline = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  od_css(c->offline, "od-ai-offline");
  c->offline_label = lab("", "od-ai-meta");
  gtk_label_set_line_wrap(GTK_LABEL(c->offline_label), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(c->offline_label), 10);
  GtkWidget *oi = od_icon_new("wifi-off", 15);
  gtk_widget_set_valign(oi, GTK_ALIGN_START);
  gtk_box_pack_start(GTK_BOX(c->offline), oi, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->offline), c->offline_label, TRUE, TRUE, 0);
  gtk_widget_set_no_show_all(c->offline, TRUE);
  gtk_widget_show(oi); gtk_widget_show(c->offline_label);
  gtk_box_pack_start(GTK_BOX(c->composer), c->offline, FALSE, FALSE, 0);
  c->net_id = g_signal_connect(g_network_monitor_get_default(), "network-changed", G_CALLBACK(on_network), c);
  GtkWidget *ov = gtk_overlay_new(), *sw = gtk_scrolled_window_new(NULL, NULL);
  c->entry = gtk_text_view_new();
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(c->entry), GTK_WRAP_WORD_CHAR);
  gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(c->entry), FALSE);
  od_css(c->entry, "od-ai-entry");
  g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(c->entry)), "changed", G_CALLBACK(on_typed), c);
  g_signal_connect(c->entry, "key-press-event", G_CALLBACK(on_entry_key), c);
  g_signal_connect(c->entry, "focus-in-event", G_CALLBACK(on_entry_focus), c);
  g_signal_connect(c->entry, "focus-out-event", G_CALLBACK(on_entry_focus), c);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), 24);
  c->entry_sw = sw;
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 168);
  od_css(sw, "od-ai-scroll");
  gtk_container_add(GTK_CONTAINER(sw), c->entry);
  gtk_container_add(GTK_CONTAINER(ov), sw);
  c->hint = lab(_("Спросите что-нибудь"), "od-ai-hint");
  gtk_widget_set_halign(c->hint, GTK_ALIGN_START);
  gtk_widget_set_valign(c->hint, GTK_ALIGN_START);
  gtk_overlay_add_overlay(GTK_OVERLAY(ov), c->hint);
  gtk_overlay_set_overlay_pass_through(GTK_OVERLAY(ov), c->hint, TRUE);
  gtk_box_pack_start(GTK_BOX(c->composer), ov, TRUE, TRUE, 0);

  GtkWidget *foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  c->chip = gtk_button_new();
  gtk_widget_set_can_focus(c->chip, FALSE);
  od_css(c->chip, "od-ai-model");
  GtkWidget *ch = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 7);
  c->model_logo = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  c->model_name = gtk_label_new("");
  gtk_label_set_ellipsize(GTK_LABEL(c->model_name), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_max_width_chars(GTK_LABEL(c->model_name), 24);
  gtk_box_pack_start(GTK_BOX(ch), c->model_logo, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(ch), c->model_name, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(ch), od_icon_new("chevron-down", 14), FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(c->chip), ch);
  g_signal_connect(c->chip, "clicked", G_CALLBACK(on_models), c);
  c->f_chip = gtk_button_new();
  gtk_widget_set_can_focus(c->f_chip, FALSE);
  od_css(c->f_chip, "od-ai-model");
  od_css(c->f_chip, "od-ai-folder");
  GtkWidget *fh = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  c->f_label = gtk_label_new("");
  gtk_label_set_ellipsize(GTK_LABEL(c->f_label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_max_width_chars(GTK_LABEL(c->f_label), 13);
  gtk_box_pack_start(GTK_BOX(fh), od_icon_new("folder", 17), FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(fh), c->f_label, FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(c->f_chip), fh);
  g_signal_connect(c->f_chip, "clicked", G_CALLBACK(on_folder), c);
  c->ring = gtk_button_new();
  GtkWidget *rd = gtk_drawing_area_new();
  gtk_widget_set_size_request(rd, 18, 18);
  g_signal_connect(rd, "draw", G_CALLBACK(ring_draw), c);
  gtk_container_add(GTK_CONTAINER(c->ring), rd);
  od_css(c->ring, "od-bare");
  gtk_widget_set_can_focus(c->ring, FALSE);
  gtk_widget_set_valign(c->ring, GTK_ALIGN_CENTER);
  g_signal_connect(c->ring, "clicked", G_CALLBACK(on_ring), c);
  gtk_widget_set_no_show_all(c->ring, TRUE);
  gtk_widget_show(rd);
  c->send = od_button_new("arrow-up", 19);
  od_css(c->send, "od-ai-send");
  g_signal_connect(c->send, "clicked", G_CALLBACK(on_send), c);
  gtk_box_pack_start(GTK_BOX(foot), c->chip, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(foot), c->f_chip, FALSE, FALSE, 4);
  gtk_box_pack_end(GTK_BOX(foot), c->send, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(foot), c->ring, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(c->composer), foot, FALSE, FALSE, 0);
  gtk_widget_set_valign(c->composer, GTK_ALIGN_END);
  gtk_widget_set_margin_start(c->composer, GLASS_GAP);
  gtk_widget_set_margin_end(c->composer, GLASS_GAP);
  gtk_widget_set_margin_bottom(c->composer, GLASS_GAP);
  g_signal_connect(c->composer, "draw", G_CALLBACK(field_draw), c);
  g_signal_connect(c->composer, "size-allocate", G_CALLBACK(field_size), c);
  gtk_overlay_add_overlay(GTK_OVERLAY(layers), c->composer);

  gtk_widget_show_all(c->root);
  gtk_widget_hide(c->f_label);
  gtk_widget_set_no_show_all(c->sel_chip, TRUE);
  gtk_widget_hide(c->sel_chip);
  od_services_watch(c->root, on_services, c);
  c->doc = ops->doc(ops->data);
  c->key = key_for(c, c->doc);
  c->id = latest_for(c->key);
  c->stick = TRUE;
  history_load(c);
  refresh(c);
  update_send(c);
  return c->root;
}
