#pragma once
#include "sheetdoc.h"

gboolean sh_find(OdDoc *doc, const char *text, gboolean backwards);
int      sh_find_count(OdDoc *doc, const char *text, int *current);
int      sh_replace(OdDoc *doc, const char *text, const char *with, gboolean all);
void     sh_find_stale(Sheet *s);
void     sh_find_free(Sheet *s);
