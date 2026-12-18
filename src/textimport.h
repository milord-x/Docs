#pragma once
#include <glib.h>
char *od_text_import(const char *ext, const char *data, gsize len, GError **error);
