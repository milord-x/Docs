#pragma once
#include <gtk/gtk.h>

void     od_spell_start(void);
const char *const *od_spell_installed(void);
char   **od_spell_chosen(void);
gboolean od_spell_on(void);
guint    od_spell_age(void);
gboolean od_spell_ok(const char *word, gssize len);
typedef void (*OdSpellFunc)(int from, int to, gpointer data);
void     od_spell_each(const char *text, gssize len, OdSpellFunc found, gpointer data);
void     od_spell_wave(cairo_t *cr, double x, double y, double w, double scale);
typedef void (*OdSpellPick)(const char *word, gpointer data);
void     od_spell_menu(GtkWidget *popover, const char *word, OdSpellPick pick, gpointer data, GDestroyNotify free_data);
