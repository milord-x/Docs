#include "fonts.h"
#include <fontconfig/fontconfig.h>
#include <glib.h>

static const struct { const char *want, *use; } subst[] = {
  {"Calibri", "Carlito"}, {"Calibri Light", "Carlito"}, {"Candara", "Carlito"}, {"Corbel", "Carlito"},
  {"Aptos", "Arimo,Liberation Sans"}, {"Aptos Display", "Arimo,Liberation Sans"},
  {"Aptos Narrow", "Liberation Sans Narrow,Arimo"}, {"Arial Narrow", "Liberation Sans Narrow,Arimo"},
  {"Arial", "Arimo,Liberation Sans"}, {"Helvetica", "Arimo,Liberation Sans"},
  {"Helvetica Neue", "Arimo,Liberation Sans"}, {"Arial Black", "Arimo,Liberation Sans"},
  {"Times New Roman", "Tinos,Liberation Serif"}, {"Times", "Tinos,Liberation Serif"},
  {"Times New Roman CYR", "Tinos,Liberation Serif"}, {"Arial CYR", "Arimo,Liberation Sans"},
  {"Courier New", "Cousine,Liberation Mono"}, {"Courier", "Cousine,Liberation Mono"},
  {"Courier New CYR", "Cousine,Liberation Mono"},
  {"Cambria", "Caladea,Tinos"}, {"Cambria Math", "Caladea,Tinos"},
  {"Georgia", "Gelasio,Noto Serif"}, {"Garamond", "EB Garamond,Tinos"},
  {"Book Antiqua", "Noto Serif"}, {"Palatino Linotype", "Noto Serif"}, {"Constantia", "Noto Serif"},
  {"Verdana", "DejaVu Sans"}, {"Tahoma", "DejaVu Sans Condensed,DejaVu Sans"},
  {"Segoe UI", "Open Sans"}, {"Segoe UI Light", "Open Sans"}, {"Segoe UI Semibold", "Open Sans"},
  {"Trebuchet MS", "Open Sans"}, {"Century Gothic", "Open Sans"},
  {"Consolas", "Inconsolata,Cousine"}, {"Lucida Console", "DejaVu Sans Mono,Cousine"},
};

void od_fonts_init(void) {
  FcConfig *c = FcInitLoadConfigAndFonts();
  if (!c) return;
  GString *x = g_string_new("<?xml version=\"1.0\"?><!DOCTYPE fontconfig SYSTEM \"fonts.dtd\"><fontconfig>");
  for (guint i = 0; i < G_N_ELEMENTS(subst); i++) {
    g_string_append_printf(x, "<match target=\"pattern\"><test name=\"family\" compare=\"eq\" ignore-blanks=\"true\">"
                              "<string>%s</string></test><edit name=\"family\" mode=\"append\" binding=\"same\">",
                           subst[i].want);
    char **use = g_strsplit(subst[i].use, ",", -1);
    for (char **u = use; *u; u++) g_string_append_printf(x, "<string>%s</string>", *u);
    g_strfreev(use);
    g_string_append(x, "</edit></match>");
  }
  g_string_append(x, "</fontconfig>");
  FcConfigParseAndLoadFromMemory(c, (const FcChar8 *)x->str, FcFalse);
  FcConfigSetCurrent(c);
  FcConfigDestroy(c);
  g_string_free(x, TRUE);
}
