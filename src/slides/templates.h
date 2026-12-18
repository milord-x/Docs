#pragma once
#include <glib.h>

int         sl_template_count(void);
const char *sl_template_name(int i);
gboolean    sl_template_write(int i, double w, const char *path, GError **error);
