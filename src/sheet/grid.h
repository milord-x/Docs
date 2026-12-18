#pragma once
#include <gtk/gtk.h>
#include "model.h"

#define SH_TYPE_GRID (sh_grid_get_type())
G_DECLARE_FINAL_TYPE(ShGrid, sh_grid, SH, GRID, GtkWidget)

GtkWidget *sh_grid_new(ShBook *book);
void       sh_grid_set_sheet(ShGrid *g, ShSheet *sheet);
ShSheet   *sh_grid_get_sheet(ShGrid *g);
void       sh_grid_invalidate(ShGrid *g);
void       sh_grid_redraw(ShGrid *g);

void       sh_grid_select(ShGrid *g, int r, int c, gboolean extend);
void       sh_grid_select_range(ShGrid *g, int r1, int c1, int r2, int c2);
void       sh_grid_mark_range(ShGrid *g, ShRange r);
void       sh_grid_get_cursor(ShGrid *g, int *r, int *c);
void       sh_grid_get_corner(ShGrid *g, int *r, int *c);
void       sh_grid_set_editable(ShGrid *g, gboolean editable);
gboolean   sh_grid_cell_at(ShGrid *g, double x, double y, int *r, int *c);
void       sh_grid_remeasure(ShGrid *g);
ShRange    sh_grid_get_range(ShGrid *g);
gboolean   sh_grid_whole_cols(ShGrid *g);
gboolean   sh_grid_whole_rows(ShGrid *g);
void       sh_grid_scroll_to(ShGrid *g, int r, int c);
int        sh_grid_page_rows(ShGrid *g);
int        sh_grid_n_rows(ShGrid *g);
int        sh_grid_n_cols(ShGrid *g);

void       sh_grid_cells_area(ShGrid *g, GdkRectangle *a);
double     sh_grid_get_zoom(ShGrid *g);
void       sh_grid_set_zoom(ShGrid *g, double zoom);

gboolean   sh_grid_cell_rect(ShGrid *g, int r, int c, GdkRectangle *out);
void       sh_grid_set_editing_cell(ShGrid *g, int r, int c);
void       sh_grid_set_found(ShGrid *g, int r, int c);
gboolean   sh_grid_get_found(ShGrid *g, ShRange *cell);

void       sh_grid_ai_mark(ShGrid *g, ShSheet *sheet, const ShRange *ranges, int n);
void       sh_grid_set_inset(ShGrid *g, int end);
void       sh_grid_ai_scroll(ShGrid *g, ShRange r);

int        sh_grid_object(ShGrid *g);
void       sh_grid_select_object(ShGrid *g, int index);
void       sh_grid_object_box(ShGrid *g, int index, double box[4]);
void       sh_grid_object_place(ShGrid *g, int index, const double box[4]);
gboolean   sh_grid_object_hit(ShGrid *g, double x, double y);
void       sh_grid_object_rect(ShGrid *g, int index, GdkRectangle *r);
void       sh_grid_view_box(ShGrid *g, double box[4]);
void       sh_grid_cell_pos(ShGrid *g, int r, int c, double at[2]);
void       sh_grid_show_box(ShGrid *g, const double box[4]);
gboolean   sh_grid_cancel_drag(ShGrid *g);

ShGrid    *sh_grid_new_print(ShBook *book, ShSheet *sheet);
const double *sh_grid_print_pos(ShGrid *g, gboolean rows, int *n);
void       sh_grid_print(ShGrid *g, cairo_t *cr, ShRange r, double y0, double y1, double x0, double x1, gboolean lines, gboolean objects);
double     sh_grid_print_spill(ShGrid *g, int r, const ShCell *cell);

