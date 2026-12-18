#pragma once
#include <gtk/gtk.h>

GBytes *pdfnew_ask(GtkWidget *parent);
GBytes *pdfnew_blank(double w, double h, int pages);
