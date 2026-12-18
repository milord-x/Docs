#pragma once
#include "psrc.h"

GArray *pwords_new(void);
void    pwords_add(GArray *words, PRect r, const char *text, int line);
int     pwords_find(GArray *words, const char *needle, int flags, PRect *hits, int *marks, int max);
int     pwords_select(GArray *words, double ax, double ay, double bx, double by, PRect *rects, int max);
char   *pwords_copy(GArray *words, double ax, double ay, double bx, double by);
char   *pwords_text(GArray *words);
