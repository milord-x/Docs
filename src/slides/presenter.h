#pragma once
#include "slides.h"

typedef struct SlPresenter SlPresenter;

void     sl_presenter_begin(Sl *sl);
void     sl_presenter_end(Sl *sl);
void     sl_presenter_quit(Sl *sl);
void     sl_presenter_toggle(Sl *sl);
gboolean sl_presenter_key(Sl *sl, GdkEventKey *e);
