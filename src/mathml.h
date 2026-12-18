#pragma once
#include <glib.h>
#include <libxml/tree.h>

char *od_mathml_tex(const char *xml, int len, gboolean *display);
char *od_mathml_tex_node(xmlNodePtr math, gboolean *display);
