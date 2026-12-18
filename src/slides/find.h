#pragma once
#include "slides.h"

gboolean sl_find(OdDoc *doc, const char *text, gboolean backwards);
int      sl_find_count(OdDoc *doc, const char *text, int *current);
int      sl_replace(OdDoc *doc, const char *text, const char *with, gboolean all);
void     sl_find_free(Sl *sl);
gboolean sl_replace_word(Sl *sl, int slide, int shape, int para, int start, int len, const char *with);

typedef struct { SlText *text; SlShape *top, *owner; int top_i, child, cell; } SlTextAt;
GArray  *sl_slide_texts(const SlSlide *s);
char    *sl_para_plain(const SlPara *p);
