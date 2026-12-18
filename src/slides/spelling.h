#pragma once
#include "slides.h"

void sl_spell_draw(Sl *sl, cairo_t *cr, double ox, double oy, double scale);
void sl_spell_menu_at(Sl *sl, GtkWidget *popover, double x, double y);
void sl_spell_attach(Sl *sl, GtkWidget *text_view);
void sl_spell_free(Sl *sl);
