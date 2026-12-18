#pragma once
#include "doc.h"
gboolean od_print_can(OdDoc *doc);
void     od_print(GtkWidget *window, OdDoc *doc, const char *title, gboolean pdf);
