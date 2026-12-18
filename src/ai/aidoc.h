#pragma once
#include <gtk/gtk.h>
#include <json-glib/json-glib.h>
#include "doc.h"

#define OD_AI_OVERVIEW_MAX 5000
#define OD_AI_READ_MAX     24000
#define OD_AI_HITS_MAX     40

typedef struct OdAiOps {
  char *(*overview)(OdDoc *doc);
  char *(*read)(OdDoc *doc, const char *at, int max, GError **error);
  char *(*search)(OdDoc *doc, const char *query, GError **error);
  gboolean (*show)(OdDoc *doc, const char *at, const char *quote, GError **error);
  void (*clear_marks)(OdDoc *doc);
  char *(*selection)(OdDoc *doc);

  const char *edit_help;
  JsonArray *(*preview)(OdDoc *doc, JsonArray *ops, GError **error);
  gboolean (*apply)(OdDoc *doc, JsonArray *ops, GError **error);
  gboolean (*undo)(OdDoc *doc);

  char **(*parts)(OdDoc *doc);
} OdAiOps;

typedef struct OdAiMark OdAiMark;
OdAiMark *od_ai_mark_new(GtkWidget *widget);
void      od_ai_mark_free(OdAiMark *m);
void      od_ai_mark_start(OdAiMark *m);
void      od_ai_mark_clear(OdAiMark *m);
gboolean  od_ai_mark_visible(OdAiMark *m);
extern gint64 od_ai_marked;
void      od_ai_mark_draw(OdAiMark *m, cairo_t *cr, const GdkRectangle *rects, int n, gboolean dark, double unit);

void      od_ai_scroll(GtkWidget *widget, GtkAdjustment *adj, double value);

const char *od_js_str(JsonObject *o, const char *name, const char *fallback);
char       *od_js_text(JsonObject *o, const char *name);
gint64      od_js_int(JsonObject *o, const char *name, gint64 fallback);
double      od_js_num(JsonObject *o, const char *name, double fallback);
gboolean    od_js_bool(JsonObject *o, const char *name, gboolean fallback);
JsonArray  *od_js_arr(JsonObject *o, const char *name);
JsonObject *od_js_obj(JsonObject *o, const char *name);
JsonObject *od_js_at(JsonArray *a, guint i);
void        od_ai_change(JsonArray *out, const char *at, const char *before, const char *after);
#define OD_AI_ERROR (od_ai_error_quark())
GQuark      od_ai_error_quark(void);
