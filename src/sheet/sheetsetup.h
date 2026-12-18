#pragma once
#include "sheetdoc.h"

GtkWidget *sh_setup_page_button(Sheet *s);
GtkWidget *sh_setup_align_button(Sheet *s);
GtkWidget *sh_setup_border_button(Sheet *s);
GtkWidget *sh_setup_merge_button(Sheet *s);
void       sh_setup_merge(Sheet *s);
void       sh_setup_context(Sheet *s, GtkWidget *pop);
void       sh_setup_tab_menu(Sheet *s, GtkWidget *tab, int index);
void       sh_setup_add_sheet(Sheet *s);
