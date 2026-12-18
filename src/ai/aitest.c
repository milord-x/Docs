#include "ai/aidoc.h"
#include "ai/aitest.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { GtkWidget *win; OdDoc *doc; char **lines; int i; } Run;

static void out(const char *cmd, char *text, GError *e) {
  printf("## %s\n%s\n", cmd, e ? e->message : text ? text : "(null)");
  fflush(stdout);
  g_free(text);
  if (e) g_error_free(e);
}

static JsonArray *parse_ops(const char *s) {
  JsonNode *n = json_from_string(s, NULL);
  JsonArray *a = n && JSON_NODE_HOLDS_ARRAY(n) ? json_array_ref(json_node_get_array(n)) : json_array_new();
  if (n) json_node_unref(n);
  return a;
}

static gboolean step(gpointer data) {
  Run *r = data;
  const char *l = r->lines[r->i++];
  if (!l) { g_strfreev(r->lines); g_free(r); return G_SOURCE_REMOVE; }
  g_strchomp((char *)l);
  if (!*l || *l == '#') { g_timeout_add(1, step, r); return G_SOURCE_REMOVE; }
  const OdAiOps *ai = r->doc->ai;
  char cmd[32] = "";
  sscanf(l, "%31s", cmd);
  const char *arg = strchr(l, ' ');
  arg = arg ? arg + 1 : "";
  GError *e = NULL;
  int delay = 5;
  if (!strcmp(cmd, "quit")) { g_application_quit(g_application_get_default()); return G_SOURCE_REMOVE; }
  if (!strcmp(cmd, "wait")) delay = atoi(arg);
  else if (!strcmp(cmd, "snap")) {
    int w = gtk_widget_get_allocated_width(r->win), h = gtk_widget_get_allocated_height(r->win);
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    cairo_t *cr = cairo_create(s);
    gtk_widget_draw(r->win, cr);
    cairo_destroy(cr);
    cairo_surface_write_to_png(s, arg);
    cairo_surface_destroy(s);
  } else if (!strcmp(cmd, "save")) {
    gboolean ok = r->doc->ops->save(r->doc, arg, &e);
    out(l, g_strdup(ok ? "ok" : "failed"), e);
  } else if (!ai) out(l, g_strdup("no ai ops"), NULL);
  else if (!strcmp(cmd, "overview")) out(l, ai->overview(r->doc), NULL);
  else if (!strcmp(cmd, "selection")) out(l, ai->selection ? ai->selection(r->doc) : NULL, NULL);
  else if (!strcmp(cmd, "help")) out(l, g_strdup(ai->edit_help), NULL);
  else if (!strcmp(cmd, "clear")) ai->clear_marks(r->doc);
  else if (!strcmp(cmd, "read")) { char *t = ai->read(r->doc, arg, OD_AI_READ_MAX, &e); out(l, t, e); }
  else if (!strcmp(cmd, "search")) { char *t = ai->search(r->doc, arg, &e); out(l, t, e); }
  else if (!strcmp(cmd, "show")) {
    char **p = g_strsplit(arg, "|", 2);
    gboolean ok = ai->show(r->doc, p[0] ? p[0] : "", p[0] ? p[1] : NULL, &e);
    out(l, g_strdup(ok ? "ok" : "failed"), e);
    g_strfreev(p);
  } else if (!strcmp(cmd, "preview") || !strcmp(cmd, "apply")) {
    JsonArray *ops = parse_ops(arg);
    if (*cmd == 'a') { gboolean ok = ai->apply && ai->apply(r->doc, ops, &e); out(l, g_strdup(ok ? "ok" : "failed"), e); }
    else {
      JsonArray *c = ai->preview ? ai->preview(r->doc, ops, &e) : NULL;
      char *t = NULL;
      if (c) {
        JsonNode *n = json_node_new(JSON_NODE_ARRAY);
        json_node_take_array(n, c);
        t = json_to_string(n, TRUE);
        json_node_unref(n);
      }
      out(l, t, e);
    }
    json_array_unref(ops);
  } else if (!strcmp(cmd, "undo")) out(l, g_strdup(ai->undo && ai->undo(r->doc) ? "ok" : "failed"), NULL);
  else out(l, g_strdup("unknown command"), NULL);
  g_timeout_add(MAX(1, delay), step, r);
  return G_SOURCE_REMOVE;
}

void od_ai_test_start(GtkWidget *window, OdDoc *doc) {
  static gboolean once;
  char *text = NULL;
  if (once || !g_file_get_contents(g_getenv("OD_AI_SCRIPT"), &text, NULL, NULL)) return;
  once = TRUE;
  Run *r = g_new0(Run, 1);
  r->win = window;
  r->doc = doc;
  r->lines = g_strsplit(text, "\n", -1);
  g_free(text);
  g_timeout_add(600, step, r);
}
