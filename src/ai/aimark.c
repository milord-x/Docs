#include "ai/aidoc.h"
#include "ui.h"
#include <math.h>
#include <string.h>

G_DEFINE_QUARK(od-ai-error, od_ai_error)

struct OdAiMark {
  GtkWidget *w;
  guint tick, end;
  gint64 start, stop;
  gboolean on;
};

#define WAIT 0.12
#define IN 0.5
#define LIFE 3.0
#define OUT 0.35

OdAiMark *od_ai_mark_new(GtkWidget *w) {
  OdAiMark *m = g_new0(OdAiMark, 1);
  m->w = w;
  g_object_add_weak_pointer(G_OBJECT(w), (gpointer *)&m->w);
  return m;
}

static void halt(OdAiMark *m) {
  if (m->tick && m->w) gtk_widget_remove_tick_callback(m->w, m->tick);
  if (m->end) g_source_remove(m->end);
  m->tick = m->end = 0;
}

static void off(OdAiMark *m) {
  halt(m);
  m->on = FALSE;
  m->stop = 0;
  if (m->w) gtk_widget_queue_draw(m->w);
}

void od_ai_mark_free(OdAiMark *m) {
  if (!m) return;
  halt(m);
  if (m->w) g_object_remove_weak_pointer(G_OBJECT(m->w), (gpointer *)&m->w);
  g_free(m);
}

static gboolean tick(GtkWidget *w, GdkFrameClock *c, gpointer data) { gtk_widget_queue_draw(w); return G_SOURCE_CONTINUE; }

static gboolean ended(gpointer data) { OdAiMark *m = data; m->end = 0; off(m); return G_SOURCE_REMOVE; }

gint64 od_ai_marked;

void od_ai_mark_start(OdAiMark *m) {
  od_ai_marked = g_get_monotonic_time();
  halt(m);
  if (!m->w) return;
  m->on = TRUE;
  m->stop = 0;
  m->start = g_get_monotonic_time();
  if (od_animations_enabled(m->w)) m->tick = gtk_widget_add_tick_callback(m->w, tick, m, NULL);
  m->end = g_timeout_add(LIFE * 1000, ended, m);
  gtk_widget_queue_draw(m->w);
}

void od_ai_mark_clear(OdAiMark *m) {
  if (!m->on || m->stop) return;
  if (!m->w || !m->tick || !gtk_widget_get_mapped(m->w)) { off(m); return; }
  gint64 now = g_get_monotonic_time();
  if (now - m->start > (LIFE - OUT) * 1e6) return;
  m->stop = now;
  g_source_remove(m->end);
  m->end = g_timeout_add(OUT * 1000, ended, m);
}

gboolean od_ai_mark_visible(OdAiMark *m) { return m && m->on; }

static void round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
  r = MIN(r, MIN(w, h) / 2);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + w - r, y + r, r, -G_PI / 2, 0);
  cairo_arc(cr, x + w - r, y + h - r, r, 0, G_PI / 2);
  cairo_arc(cr, x + r, y + h - r, r, G_PI / 2, G_PI);
  cairo_arc(cr, x + r, y + r, r, G_PI, 3 * G_PI / 2);
  cairo_close_path(cr);
}

static void shape(cairo_t *cr, const GdkRectangle *r, int n, double g, double u) {
  cairo_new_path(cr);
  for (int i = 0; i < n; i++)
    if (r[i].width > 0 && r[i].height > 0) round_rect(cr, r[i].x - g, r[i].y - g * .8, r[i].width + 2 * g, r[i].height + 1.6 * g, 5 * u + g * .6);
}

static void fill(cairo_t *cr, const GdkRectangle *r, int n, double g, double u, double a) {
  shape(cr, r, n, g, u);
  cairo_set_source_rgba(cr, .22, .52, 1, a);
  cairo_fill(cr);
}

void od_ai_mark_draw(OdAiMark *m, cairo_t *cr, const GdkRectangle *r, int n, gboolean dark, double u) {
  if (!m || !m->on || n < 1) return;
  gint64 now = g_get_monotonic_time();
  double t = (now - m->start) / 1e6, grow = 3, glow = .35, a = 1;
  if (m->tick) {
    double in = CLAMP((t - WAIT) / IN, 0, 1), e = od_ease_out_cubic(in);
    double out = m->stop ? (now - m->stop) / 1e6 / OUT : (t - (LIFE - OUT)) / OUT;
    if (in <= 0) return;
    out = CLAMP(out, 0, 1);
    double beat = CLAMP((t - WAIT - IN) / (LIFE - OUT - WAIT - IN), 0, 1), swell = .5 - .5 * cos(beat * 4 * G_PI);
    grow = 3 + 17 * (1 - e) + 5 * swell + 7 * od_ease_in_out(out);
    glow = .35 + .65 * swell;
    a = MIN(1, in * 2.2) * (1 - od_ease_in_out(out));
  }
  grow *= u;
  double x1 = G_MAXDOUBLE, y1 = G_MAXDOUBLE, x2 = -G_MAXDOUBLE, y2 = -G_MAXDOUBLE, pad = grow + 14 * u;
  for (int i = 0; i < n; i++) {
    x1 = MIN(x1, r[i].x); y1 = MIN(y1, r[i].y);
    x2 = MAX(x2, r[i].x + r[i].width); y2 = MAX(y2, r[i].y + r[i].height);
  }
  cairo_save(cr);
  cairo_rectangle(cr, x1 - pad, y1 - pad, x2 - x1 + 2 * pad, y2 - y1 + 2 * pad);
  cairo_clip(cr);
  cairo_save(cr);
  cairo_set_operator(cr, dark ? CAIRO_OPERATOR_OVER : CAIRO_OPERATOR_MULTIPLY);
  fill(cr, r, n, grow, u, (dark ? .30 : .24) * a);
  cairo_restore(cr);
  cairo_push_group(cr);
  for (int k = 4; k >= 1; k--) fill(cr, r, n, grow + k * 2.2 * u * (.5 + .5 * glow), u, .085 * glow + .02);
  fill(cr, r, n, grow + .9 * u, u, .95);
  cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
  fill(cr, r, n, grow - .9 * u, u, 1);
  if (!dark) {
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    shape(cr, r, n, grow - .9 * u, u);
    cairo_set_source_rgba(cr, 1, 1, 1, .85);
    cairo_fill(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_DEST_OUT);
    fill(cr, r, n, grow - 2 * u, u, 1);
  }
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, a);
  cairo_restore(cr);
}

typedef struct { GtkAdjustment *adj; double from, to, last, dur; gint64 start; } Scroll;

static void scroll_free(gpointer p) {
  Scroll *s = p;
  g_object_set_data(G_OBJECT(s->adj), "od-ai-scroll", NULL);
  g_object_unref(s->adj);
  g_free(s);
}

static gboolean scroll_tick(GtkWidget *w, GdkFrameClock *c, gpointer data) {
  Scroll *s = data;
  if (g_object_get_data(G_OBJECT(s->adj), "od-ai-scroll") != s) return G_SOURCE_REMOVE;
  if (fabs(gtk_adjustment_get_value(s->adj) - s->last) > 1.5) return G_SOURCE_REMOVE;
  double t = (g_get_monotonic_time() - s->start) / 1e6 / s->dur;
  gtk_adjustment_set_value(s->adj, s->from + (s->to - s->from) * od_ease_in_out(t));
  s->last = gtk_adjustment_get_value(s->adj);
  return t < 1 ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

static void scroll_done(gpointer p) {
  Scroll *s = p;
  if (g_object_get_data(G_OBJECT(s->adj), "od-ai-scroll") == s) scroll_free(s);
  else { g_object_unref(s->adj); g_free(s); }
}

void od_ai_scroll(GtkWidget *w, GtkAdjustment *adj, double value) {
  double max = gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj), from = gtk_adjustment_get_value(adj);
  value = CLAMP(value, gtk_adjustment_get_lower(adj), MAX(gtk_adjustment_get_lower(adj), max));
  g_object_set_data(G_OBJECT(adj), "od-ai-scroll", NULL);
  if (fabs(value - from) < 1) return;
  if (!od_animations_enabled(w) || !gtk_widget_get_mapped(w)) { gtk_adjustment_set_value(adj, value); return; }
  Scroll *s = g_new0(Scroll, 1);
  s->adj = g_object_ref(adj);
  s->from = s->last = from;
  s->to = value;
  s->dur = CLAMP(0.34 + fabs(value - from) / 9000, 0.34, 0.85);
  s->start = g_get_monotonic_time();
  g_object_set_data(G_OBJECT(adj), "od-ai-scroll", s);
  gtk_widget_add_tick_callback(w, scroll_tick, s, scroll_done);
}

static JsonNode *value_of(JsonObject *o, const char *name) {
  JsonNode *n = o ? json_object_get_member(o, name) : NULL;
  return n && JSON_NODE_HOLDS_VALUE(n) ? n : NULL;
}

const char *od_js_str(JsonObject *o, const char *name, const char *fallback) {
  JsonNode *n = value_of(o, name);
  return n && json_node_get_value_type(n) == G_TYPE_STRING ? json_node_get_string(n) : fallback;
}

char *od_js_text(JsonObject *o, const char *name) {
  JsonNode *n = value_of(o, name);
  if (!n) return NULL;
  GType t = json_node_get_value_type(n);
  if (t == G_TYPE_STRING) return g_strdup(json_node_get_string(n));
  if (t == G_TYPE_BOOLEAN) return g_strdup(json_node_get_boolean(n) ? "TRUE" : "FALSE");
  if (t == G_TYPE_INT64) return g_strdup_printf("%" G_GINT64_FORMAT, json_node_get_int(n));
  char buf[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(buf, sizeof buf, "%.15g", json_node_get_double(n));
  return g_strdup(buf);
}

double od_js_num(JsonObject *o, const char *name, double fallback) {
  JsonNode *n = value_of(o, name);
  if (!n) return fallback;
  GType t = json_node_get_value_type(n);
  double v = fallback;
  if (t == G_TYPE_STRING) {
    const char *s = json_node_get_string(n);
    char *end;
    v = g_ascii_strtod(s, &end);
    if (end == s || *end) v = fallback;
  } else if (t == G_TYPE_INT64) v = (double)json_node_get_int(n);
  else if (t == G_TYPE_DOUBLE) v = json_node_get_double(n);
  return isfinite(v) ? v : fallback;
}

gint64 od_js_int(JsonObject *o, const char *name, gint64 fallback) {
  double v = od_js_num(o, name, (double)fallback);
  return (gint64)CLAMP(v, -9e15, 9e15);
}

gboolean od_js_bool(JsonObject *o, const char *name, gboolean fallback) {
  JsonNode *n = value_of(o, name);
  if (!n) return fallback;
  if (json_node_get_value_type(n) == G_TYPE_BOOLEAN) return json_node_get_boolean(n);
  if (json_node_get_value_type(n) == G_TYPE_STRING) {
    const char *s = json_node_get_string(n);
    return !g_ascii_strcasecmp(s, "true") || !strcmp(s, "1") ? TRUE : !g_ascii_strcasecmp(s, "false") || !strcmp(s, "0") ? FALSE : fallback;
  }
  return od_js_num(o, name, fallback) != 0;
}

JsonArray *od_js_arr(JsonObject *o, const char *name) {
  JsonNode *n = o ? json_object_get_member(o, name) : NULL;
  return n && JSON_NODE_HOLDS_ARRAY(n) ? json_node_get_array(n) : NULL;
}

JsonObject *od_js_obj(JsonObject *o, const char *name) {
  JsonNode *n = o ? json_object_get_member(o, name) : NULL;
  return n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
}

JsonObject *od_js_at(JsonArray *a, guint i) {
  JsonNode *n = a && i < json_array_get_length(a) ? json_array_get_element(a, i) : NULL;
  return n && JSON_NODE_HOLDS_OBJECT(n) ? json_node_get_object(n) : NULL;
}

void od_ai_change(JsonArray *out, const char *at, const char *before, const char *after) {
  JsonObject *o = json_object_new();
  json_object_set_string_member(o, "at", at ? at : "");
  json_object_set_string_member(o, "before", before ? before : "");
  json_object_set_string_member(o, "after", after ? after : "");
  json_array_add_object_element(out, o);
}
