#pragma once
#include <gtk/gtk.h>

#define OD_ICON_TOOLBAR 24
#define OD_ICON_EDIT    20
#define OD_ICON_SMALL   16

GtkWidget *od_icon_new(const char *name, int size);
const char *od_icon_get_name(GtkWidget *icon);
void       od_icon_set_name(GtkWidget *icon, const char *name);
void       od_icon_play(GtkWidget *icon);

GtkWidget *od_button_new_at(const char *icon, int size, const char *file);
GtkWidget *od_toggle_new_at(const char *icon, int size, const char *file);
#define od_button_new(icon, size) od_button_new_at(icon, size, __FILE__)
#define od_toggle_new(icon, size) od_toggle_new_at(icon, size, __FILE__)
GtkWidget *od_button_new_with_label(const char *icon, const char *label);
GtkWidget *od_toggle_new_with_label(const char *icon, const char *label);
GtkWidget *od_primary_button_new(const char *label);
GtkWidget *od_button_get_icon(GtkWidget *button);
GtkWidget *od_separator_new(void);

GtkWidget *od_popover_new(GtkWidget *relative_to);
GtkWidget *od_popover_box(GtkWidget *popover);
GtkWidget *od_menu_row_new(const char *icon, const char *label, const char *accel);
void       od_popover_add_row(GtkWidget *popover, GtkWidget *row, GCallback cb, gpointer data);
void       od_popover_add_separator(GtkWidget *popover);
void       od_popover_once(GtkWidget *popover);
GtkWidget *od_menu_button_new(const char *icon, const char *label, GtkWidget **popover_out);

typedef void (*OdDropdownCb)(GtkWidget *dropdown, int index, gpointer data);
GtkWidget *od_dropdown_new(const char *const *items, int n_items, int active, OdDropdownCb cb, gpointer data);
void       od_dropdown_set_active(GtkWidget *dropdown, int index);
int        od_dropdown_get_active(GtkWidget *dropdown);
void       od_dropdown_set_text(GtkWidget *dropdown, const char *text);

typedef void (*OdStepperCb)(GtkWidget *stepper, double value, gpointer data);
GtkWidget *od_stepper_new(double value, double min, double max, OdStepperCb cb, gpointer data);
void       od_stepper_set_value(GtkWidget *stepper, double value);
double     od_stepper_get_value(GtkWidget *stepper);

typedef void (*OdColorCb)(GtkWidget *button, const GdkRGBA *color, gpointer data);
GtkWidget *od_color_button_new(const char *icon, const GdkRGBA *initial, gboolean allow_none, OdColorCb cb, gpointer data);
void       od_color_button_set(GtkWidget *button, const GdkRGBA *color);

void od_toast(GtkWidget *any_widget_in_window, const char *message);
GtkWidget *od_toast_show(GtkWidget *any, const char *message);

int  od_confirm(GtkWidget *parent, const char *title, const char *body, const char *const *labels, int n_labels);
int       od_confirm_with(GtkWidget *parent, int figure, const char *title, const char *body, const char *const *labels, int n_labels);

int  od_dialog(GtkWidget *parent, const char *title, GtkWidget *content, const char *const *labels, int n_labels);

GtkWidget *od_dialog_open(GtkWidget *parent, const char *title, const char *body, GtkWidget **content, const char *const *labels, int n_labels);
void od_dialog_figure(GtkWidget *content, int figure);

char *od_prompt(GtkWidget *parent, const char *title, const char *initial);

extern gboolean od_quiet;

double od_ease_out_cubic(double t);
double od_ease_in_out(double t);
gboolean od_animations_enabled(GtkWidget *widget);

void od_open_link(GtkWidget *any_widget_in_window, const char *uri);
gboolean od_resize_once(gpointer widget);

void od_scroll_start(void);
void od_scroll_inset(GtkWidget *area, GtkWidget *cover);
void od_icon_edge(cairo_t *cr, cairo_surface_t *icon, double x, double y);
void od_file_image_edge(GtkWidget *image);
#define OD_FOG 18
GtkWidget *od_fog_add(GtkWidget *overlay, GtkWidget *sw, GtkPositionType edge, guint32 ground);
enum { OD_FOG_TOP = 1, OD_FOG_BOTTOM = 2 };
GtkWidget *od_fog_wrap(GtkWidget *sw, guint32 ground, int edges);
void od_clip_inside(cairo_t *cr, GtkWidget *w, GtkWidget *frame);
