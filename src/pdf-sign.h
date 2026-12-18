#pragma once
#include <gtk/gtk.h>

GdkPixbuf *pdfsign_pick(GtkWidget *parent);

int        pdf_dialog_run(GtkWidget *dialog);
void       pdf_dialog_end(GtkWidget *dialog, int result);
GtkWidget *pdf_dialog_button(GtkWidget *dialog, int index);
