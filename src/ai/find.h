#pragma once
#include <glib.h>
typedef struct OdFind OdFind;
OdFind  *od_find_new(const char *query);
void     od_find_free(OdFind *f);
int      od_find_in(OdFind *f, const char *text, int from, int level);
char    *od_find_context(const char *text, int at, int around);
