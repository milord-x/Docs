#pragma once
#include <gtk/gtk.h>
#include "theme.h"

typedef struct OdMermaid OdMermaid;

enum { OD_MERMAID_OK, OD_MERMAID_UNKNOWN, OD_MERMAID_SYNTAX, OD_MERMAID_TOO_BIG, OD_MERMAID_EMPTY };

OdMermaid *od_mermaid_new(const char *src, int len, int *why, int *line);
void       od_mermaid_free(OdMermaid *d);
void       od_mermaid_size(const OdMermaid *d, double px, double *w, double *h);
void       od_mermaid_draw(const OdMermaid *d, cairo_t *cr, double x, double y, double px, const OdTheme *theme, guint32 ground);
char      *od_mermaid_why(int why, int line);

struct TprDrawn *od_mermaid_tpr_fence(const char *lang, const char *body, gsize len, double width, double size);

GtkWidget *od_mermaid_view_new(const char *src, int len, double px, int *why, int *line);
void       od_mermaid_view_set_px(GtkWidget *view, double px);
gboolean   od_mermaid_view_fit(GtkWidget *view, int max_width);
