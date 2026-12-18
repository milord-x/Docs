#include "platform/platform.h"
#include "theme.h"
#include "i18n.h"
#include "pixel/sun.h"
#include "settings.h"
#include "util.h"
#include <math.h>
#include <string.h>

static const int at[9] = {0x00, 0x0c, 0x1a, 0x2a, 0x50, 0x8a, 0xb5, 0xe0, 0xff};
static const OdTheme themes[] = {
  {"light", N_("Светлая"), TRUE, {0xf6f6f7, 0xffffff, 0xe9eaec, 0xd9dadd, 0xa3a6ac, 0x62656c, 0x484b51, 0x24262a, 0x0b0c0e}, 0xe4e5e8},
  {"dark", N_("Тёмная"), FALSE, {0x1a1b1e, 0x222327, 0x2d2f34, 0x3c3f45, 0x5f636b, 0x9da1a9, 0xbfc2c8, 0xe2e4e7, 0xf7f8f9}, 0x131416},
  {"black", N_("Чёрная"), FALSE, {0x000000, 0x0c0c0c, 0x1a1a1a, 0x2a2a2a, 0x505050, 0x8a8a8a, 0xb5b5b5, 0xe0e0e0, 0xffffff}, 0x000000},
  {"paper", N_("Сепия"), TRUE, {0xf5edde, 0xfcf7ec, 0xeadfca, 0xdacdb2, 0xab9b7d, 0x6b5d45, 0x544832, 0x352c1d, 0x1f180d}, 0xe5d9c1},
  {"coffee", N_("Тёмная сепия"), FALSE, {0x1a1411, 0x231b17, 0x30261f, 0x443630, 0x6d5a4e, 0xae9a8a, 0xcbbaab, 0xebdfd2, 0xfdf6ee}, 0x120d0b},
  {"ice", N_("Голубая"), TRUE, {0xedf2f8, 0xfafdff, 0xdde7f1, 0xc8d5e2, 0x93a5b7, 0x526373, 0x3c4b5a, 0x1c2936, 0x09131e}, 0xd5dfe9},
  {"midnight", N_("Тёмно-синяя"), FALSE, {0x0a1022, 0x111932, 0x1b2545, 0x2b3862, 0x4a5a8c, 0x93a1c9, 0xb6c1df, 0xdde4f7, 0xf6f9ff}, 0x060a17},
  {"contrast", N_("Высокий контраст"), FALSE, {0x000000, 0x000000, 0x2a2a2a, 0x8f8f8f, 0xa8a8a8, 0xe4e4e4, 0xf2f2f2, 0xffffff, 0xffffff}, 0x000000},
};
const guint32 od_accents[] = {0, 0x1e90ff, 0x00c261, 0xffc400, 0xff8a1f, 0xff3b4e, 0xff5fa8, 0x9b6cff, G_MAXUINT32};

static const OdTheme *cur = &themes[1];
#define BLACK (&themes[2])
static guint age = 1;
static int sys_dark = -1;
static double ui_k = 1;

const OdTheme *od_themes(int *n) { *n = G_N_ELEMENTS(themes); return themes; }
const OdTheme *od_theme(void) { return cur; }
gboolean od_theme_light(void) { return cur->light; }
guint od_theme_age(void) { return age; }
double od_ui(double p) { return round(p * ui_k); }
const OdTheme *od_theme_find(const char *id) {
  if (id && !strcmp(id, "oled")) id = "black";
  for (guint i = 0; i < G_N_ELEMENTS(themes); i++) if (id && !strcmp(themes[i].id, id)) return &themes[i];
  return NULL;
}

guint32 od_accent(void) {
  int i = od_setting_int("accent", 0);
  return i > 0 && i < (int)G_N_ELEMENTS(od_accents) - 1 ? od_accents[i] : 0;
}

typedef struct { double L, C, h; } Lch;

static double lin(double v) { return v <= .04045 ? v / 12.92 : pow((v + .055) / 1.055, 2.4); }
static double gam(double v) { return v <= .0031308 ? v * 12.92 : 1.055 * pow(v, 1 / 2.4) - .055; }

static Lch to_lch(guint32 c) {
  double r = lin((c >> 16 & 255) / 255.), g = lin((c >> 8 & 255) / 255.), b = lin((c & 255) / 255.);
  double l = cbrt(.4122214708 * r + .5363325363 * g + .0514459929 * b), m = cbrt(.2119034982 * r + .6806995451 * g + .1073969566 * b),
         s = cbrt(.0883024619 * r + .2817188376 * g + .6299787005 * b);
  double A = 1.9779984951 * l - 2.4285922050 * m + .4505937099 * s, B = .0259040371 * l + .7827717662 * m - .8086757660 * s;
  return (Lch){.2104542553 * l + .7936177850 * m - .0040720468 * s, hypot(A, B), atan2(B, A)};
}

static guint32 from_lch(Lch q) {
  for (;; q.C *= .94) {
    double A = q.C * cos(q.h), B = q.C * sin(q.h);
    double l = q.L + .3963377774 * A + .2158037573 * B, m = q.L - .1055613458 * A - .0638541728 * B, s = q.L - .0894841775 * A - 1.2914855480 * B;
    l *= l * l; m *= m * m; s *= s * s;
    double v[3] = {4.0767416621 * l - 3.3077115913 * m + .2309699292 * s, -1.2684380046 * l + 2.6097574011 * m - .3413193965 * s, -.0041960863 * l - .7034186147 * m + 1.7076147010 * s};
    gboolean in = TRUE;
    for (int i = 0; i < 3; i++) in &= v[i] > -.002 && v[i] < 1.002;
    if (!in && q.C > .002) continue;
    guint32 o = 0;
    for (int i = 0; i < 3; i++) o = o << 8 | (guint32)lround(255 * CLAMP(gam(CLAMP(v[i], 0, 1)), 0, 1));
    return o;
  }
}

static guint32 mix(guint32 a, guint32 b, double t) {
  guint32 o = 0;
  for (int s = 16; s >= 0; s -= 8) o |= (guint32)lround((a >> s & 255) + ((double)(b >> s & 255) - (a >> s & 255)) * t) << s;
  return o;
}

static guint32 ramp(const OdTheme *t, double g) {
  g = CLAMP(g, 0, 255);
  int i = 0;
  while (i < 7 && g > at[i + 1]) i++;
  return mix(t->ramp[i], t->ramp[i + 1], (g - at[i]) / (at[i + 1] - at[i]));
}

guint32 od_theme_hex_in(const OdTheme *t, guint32 c) {
  int r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255, hi = MAX(r, MAX(g, b)), lo = MIN(r, MIN(g, b));
  if (hi - lo <= 22 && (hi > 48 || hi - lo <= 8)) return ramp(t, (r + g + b) / 3.);
  if (t == BLACK) return c;
  if (!t->light) {
    guint32 o = 0, bg = t->ramp[0];
    for (int s = 16; s >= 0; s -= 8) { double v = (c >> s & 255) / 255., q = (bg >> s & 255) / 255.; o |= (guint32)lround(255 * (1 - (1 - v) * (1 - q * (1 - hi / 255.)))) << s; }
    return o;
  }
  static const double in[] = {0, .24, .44, .62, .74, .86, 1}, out[] = {.97, .94, .80, .56, .50, .42, .30};
  Lch q = to_lch(c);
  int i = 0;
  while (i < 5 && q.L > in[i + 1]) i++;
  q.L = out[i] + (out[i + 1] - out[i]) * (q.L - in[i]) / (in[i + 1] - in[i]);
  q.C = q.L > .9 ? MIN(q.C, .035) : q.L > .7 ? MIN(q.C, .09) : MAX(q.C, .11);
  double deg = q.h * 180 / G_PI;
  if (q.L < .6 && deg > 68 && deg < 115) { q.h = 62 * G_PI / 180; q.L = MAX(q.L, .57); }
  if (q.L < .6 && deg >= 135 && deg < 165) q.L = MAX(q.L, .53);
  return from_lch(q);
}

guint32 od_theme_hex(guint32 c) { return od_theme_hex_in(cur, c); }
GdkRGBA od_theme_rgba(guint32 c) { c = od_theme_hex(c); return (GdkRGBA){(c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255., 1}; }
const char *od_theme_str(guint32 c) { char b[16]; g_snprintf(b, sizeof b, "#%06x", od_theme_hex(c)); return g_intern_string(b); }

static void src(cairo_t *cr, guint32 c, double a) { cairo_set_source_rgba(cr, (c >> 16 & 255) / 255., (c >> 8 & 255) / 255., (c & 255) / 255., a); }
void od_src(cairo_t *cr, double grey, double a) { src(cr, ramp(cur, grey * 255), a); }
void od_src_hex(cairo_t *cr, guint32 c, double a) { src(cr, od_theme_hex(c), a); }
void od_src_canvas(cairo_t *cr) { src(cr, cur->canvas, 1); }

static double luma(guint32 c) { return .2126 * lin((c >> 16 & 255) / 255.) + .7152 * lin((c >> 8 & 255) / 255.) + .0722 * lin((c & 255) / 255.); }
static guint32 on(guint32 fill) { return luma(fill) > .30 ? 0x0a0a0a : 0xffffff; }

static guint32 accented(guint32 c) {
  guint32 a = od_accent();
  if (!a || a == 0x1e90ff || c == 0x2e9bff) return c;
  Lch q = to_lch(c), t = to_lch(a);
  double deg = q.h * 180 / G_PI;
  if (deg < 0) deg += 360;
  if (q.C < .05 || deg < 235 || deg > 270) return c;
  return from_lch((Lch){c == 0x1e90ff ? t.L : q.L, q.C * t.C / .19, t.h});
}

static void put_num(GString *o, double v) { char b[G_ASCII_DTOSTR_BUF_SIZE]; g_string_append(o, g_ascii_formatd(b, sizeof b, "%.1f", v)); }

static guint32 ground_kept(const char *decl, guint32 c) {
  while (g_ascii_isspace(*decl)) decl++;
  if (strcmp(cur->id, "contrast") || !g_str_has_prefix(decl, "background")) return c;
  int r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
  if (MAX(r, MAX(g, b)) - MIN(r, MIN(g, b)) > 40 || (r + g + b) / 3 <= 0x40 || (r + g + b) / 3 >= 0xd0) return c;
  return 0x404040;
}

static char *tuned(const char *css) {
  double text = CLAMP(od_setting_int("text_size", 100), 70, 160) / 100., air = CLAMP(od_setting_int("density", 100), 80, 130) / 100.;
  GString *o = g_string_new(NULL);
  const char *decl = css, *sel = css;
  for (const char *p = css; *p;) {
    if (p[0] == '/' && p[1] == '*') { const char *e = strstr(p, "*/"); e = e ? e + 2 : p + strlen(p); p = e; continue; }
    if (*p == '}' || *p == '{' || *p == ';') { decl = p + 1; if (*p == '}') sel = p + 1; g_string_append_c(o, *p++); continue; }
    if (*p == '"') { const char *e = strchr(p + 1, '"'); e = e ? e + 1 : p + strlen(p); g_string_append_len(o, p, e - p); p = e; continue; }
    if (g_str_has_prefix(p, "@canvas")) { g_string_append_printf(o, "#%06x", cur->canvas); p += 7; continue; }
    if (*p == '#' && g_ascii_isxdigit(p[1])) {
      int n = 0;
      while (g_ascii_isxdigit(p[1 + n])) n++;
      if (n == 3 || n == 6) {
        guint32 c = g_ascii_strtoull(p + 1, NULL, 16);
        if (n == 3) c = (c >> 8 & 15) * 0x110000 | (c >> 4 & 15) * 0x1100 | (c & 15) * 0x11;
        gboolean paper = g_strstr_len(sel, decl - sel, "od-paper") || g_strstr_len(sel, decl - sel, "sh-editor") || g_strstr_len(sel, decl - sel, "sl-textedit");
        g_string_append_printf(o, "#%06x", paper ? c : ground_kept(decl, od_theme_hex(accented(c))));
        p += n + 1;
        continue;
      }
    }
    if (g_str_has_prefix(p, "rgba(")) {
      int r, g, b, n = 0;
      if (sscanf(p, "rgba(%d,%d,%d,%n", &r, &g, &b, &n) == 3 && n) {
        guint32 c = r << 16 | g << 8 | b;
        int hi = MAX(r, MAX(g, b)), lo = MIN(r, MIN(g, b));
        c = hi - lo > 40 ? accented(c) : ground_kept(decl, od_theme_hex(c));
        g_string_append_printf(o, "rgba(%d,%d,%d,", c >> 16 & 255, c >> 8 & 255, c & 255);
        p += n;
        continue;
      }
    }
    if ((g_ascii_isdigit(*p) || (*p == '.' && g_ascii_isdigit(p[1]))) && (p == css || !(g_ascii_isalnum(p[-1]) || p[-1] == '-' || p[-1] == '_') || (p[-1] == '-' && p > css + 1 && (p[-2] == ' ' || p[-2] == ':')))) {
      char *e;
      double v = g_ascii_strtod(p, &e);
      if (e[0] == 'p' && e[1] == 'x') {
        const char *d = decl;
        while (g_ascii_isspace(*d)) d++;
        gboolean reading = g_strstr_len(sel, decl - sel, "textview.od-text") != NULL;
        if (g_str_has_prefix(d, "font-size")) { if (!reading && v > 1) v *= ui_k * text; }
        else if (v > 1.01) {
          v *= ui_k;
          if (g_str_has_prefix(d, "padding") || g_str_has_prefix(d, "min-height")) v *= air;
          v = round(v);
        }
        put_num(o, v);
        g_string_append(o, "px");
        p = e + 2;
        continue;
      }
      g_string_append_len(o, p, e - p);
      p = e;
      continue;
    }
    g_string_append_c(o, *p++);
  }
  return g_string_free(o, FALSE);
}

typedef struct { const char *css; GtkCssProvider *p; } Sheet;
static GArray *sheets;

static void load(GtkCssProvider *p, const char *css) {
  char *t = tuned(css);
  GError *e = NULL;
  if (!gtk_css_provider_load_from_data(p, t, -1, &e)) g_warning("style sheet: %s", e ? e->message : "?");
  g_clear_error(&e);
  g_free(t);
}

static GtkCssProvider *provider(int up) {
  GtkCssProvider *p = gtk_css_provider_new();
  gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + up);
  return p;
}

void od_css_add(const char *css) {
  if (!sheets) sheets = g_array_new(FALSE, FALSE, sizeof(Sheet));
  for (guint i = 0; i < sheets->len; i++) if (g_array_index(sheets, Sheet, i).css == css) return;
  Sheet s = {css, provider(0)};
  g_array_append_val(sheets, s);
  load(s.p, css);
}

static void load_dialogs(void) {
  static GtkCssProvider *p;
  if (!p && cur == BLACK) return;
  if (!p) p = provider(GTK_STYLE_PROVIDER_PRIORITY_USER - GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 20);
  GBytes *b = cur == BLACK ? NULL : g_resources_lookup_data("/docs/dialogs.css", 0, NULL);
  char *css = b ? g_strndup(g_bytes_get_data(b, NULL), g_bytes_get_size(b)) : g_strdup("");
  if (b && cur->light) {
    char *all = g_strconcat(css, "dialog:not(.od-dialog) treeview.view, dialog:not(.od-dialog) placessidebar row image, dialog:not(.od-dialog) combobox button cellview, dialog:not(.od-dialog) combobox arrow"
                                 " { -gtk-icon-shadow: 1px 0 #8c8c8c, -1px 0 #8c8c8c, 0 1px #8c8c8c, 0 -1px #8c8c8c; }\n", NULL);
    g_free(css);
    css = all;
  }
  load(p, css);
  g_free(css);
  if (b) g_bytes_unref(b);
}

static void load_choice(void) {
  static GtkCssProvider *p;
  if (!p) p = provider(1);
  GString *o = g_string_new(NULL);
  char *f = od_setting_string("ui_font", "");
  if (f && *f && !strpbrk(f, "\"\\;{}")) g_string_append_printf(o, "window.od-window, dialog.od-dialog { font-family: \"%s\"; }\n", f);
  g_free(f);
  guint32 a = od_accent();
  if (a) {
    guint32 hover = mix(a, cur->ramp[8], .16), w = on(a);
    g_string_append_printf(o,
      "button.od-primary, .od-segment button:checked, button.od-btn.od-ai-send:not(:disabled), switch.od-switch:checked { background: #%06x; border-color: #%06x; }\n"
      "button.od-primary:disabled { background: #%06x; }\n"
      "button.od-primary:hover, button.od-btn.od-ai-send:hover { background: #%06x; }\n"
      "button.od-primary:not(:disabled) label, .od-segment button:checked, .od-segment button:checked label, button.od-btn.od-ai-send:not(:disabled) { color: #%06x; }\n"
      "switch.od-switch:checked slider { background: #%06x; }\n"
      ".od-radio radio:checked { border-color: #%06x; }\n"
      "window.od-window entry:focus, dialog.od-dialog entry:focus, textview.od-area:focus { border-color: #%06x; }\n"
      "window.od-window entry selection, window.od-window label selection, dialog.od-dialog entry selection { background: #%06x; color: #%06x; }\n",
      a, a, od_theme_hex(0x1b1b1b), hover, w, w, a, a, a, w);
  }
  gtk_css_provider_load_from_data(p, o->str, -1, NULL);
  g_string_free(o, TRUE);
}

static gboolean sun_is_up(void) {
  Sky k;
  sky_now(&k, sky_clock());
  return k.hour >= k.rise && k.hour < k.set;
}

static void maybe(void);

static const OdTheme *wanted(void) {
  int mode = od_setting_int("theme_mode", 0);
  const char *key = "theme";
  if (mode == 1) key = sys_dark ? "theme_dark" : "theme_light";
  if (mode == 2) key = sun_is_up() ? "theme_light" : "theme_dark";
  char *id = od_setting_string(key, "");
  const OdTheme *t = od_theme_find(id);
  g_free(id);
  return t ? t : od_theme_find(!strcmp(key, "theme_light") ? "light" : !strcmp(key, "theme_dark") ? "dark" : od_theme_default());
}

const char *od_theme_default(void) { return sys_dark ? "dark" : "light"; }

static void first_choice(void) {
  char *id = od_setting_string("theme", "");
  if (!*id) { od_setting_set_string("theme", od_theme_default()); maybe(); }
  g_free(id);
}
static gboolean first_late(gpointer d) { first_choice(); return G_SOURCE_REMOVE; }

void od_theme_apply(void) {
  cur = wanted();
  ui_k = CLAMP(od_setting_int("ui_scale", 100), 60, 200) / 100.;
  age++;
  for (guint i = 0; sheets && i < sheets->len; i++) { Sheet *s = &g_array_index(sheets, Sheet, i); load(s->p, s->css); }
  load_choice();
  load_dialogs();
  GList *w = gtk_window_list_toplevels();
  for (GList *l = w; l; l = l->next) { gtk_widget_queue_resize(l->data); gtk_widget_queue_draw(l->data); }
  g_list_free(w);
}

static void maybe(void) { if (wanted() != cur) od_theme_apply(); }
static void system_dark_now(void) {
  int dark = od_system_dark();
  if (dark < 0) return;
  if (dark != sys_dark) { sys_dark = dark; od_setting_set_bool("system_dark", dark); if (od_setting_int("theme_mode", 0) == 1) maybe(); }
  first_choice();
}
static gboolean minute(gpointer d) { system_dark_now(); if (od_setting_int("theme_mode", 0) == 2) maybe(); return G_SOURCE_CONTINUE; }

static void system_says(GVariant *v) {
  GVariant *q = g_variant_ref(v);
  while (g_variant_is_of_type(q, G_VARIANT_TYPE_VARIANT)) { GVariant *in = g_variant_get_variant(q); g_variant_unref(q); q = in; }
  if (g_variant_is_of_type(q, G_VARIANT_TYPE_UINT32)) {
    int dark = g_variant_get_uint32(q) != 2;
    if (dark != sys_dark) { sys_dark = dark; od_setting_set_bool("system_dark", dark); if (od_setting_int("theme_mode", 0) == 1) maybe(); }
    first_choice();
  }
  g_variant_unref(q);
}

static void on_portal(GDBusConnection *c, const char *from, const char *path, const char *iface, const char *sig, GVariant *a, gpointer d) {
  const char *ns, *key;
  GVariant *v;
  if (!g_variant_is_of_type(a, G_VARIANT_TYPE("(ssv)"))) return;
  g_variant_get(a, "(&s&sv)", &ns, &key, &v);
  if (!strcmp(ns, "org.freedesktop.appearance") && !strcmp(key, "color-scheme")) system_says(v);
  g_variant_unref(v);
}

static void on_read(GObject *c, GAsyncResult *r, gpointer d) {
  GVariant *a = g_dbus_connection_call_finish(G_DBUS_CONNECTION(c), r, NULL);
  if (!a) return;
  GVariant *v = g_variant_get_child_value(a, 0);
  system_says(v);
  g_variant_unref(v);
  g_variant_unref(a);
}

G_GNUC_UNUSED static void on_bus(GObject *o, GAsyncResult *r, gpointer d) {
  GDBusConnection *c = g_bus_get_finish(r, NULL);
  if (!c) return;
  static const char *const bus = "org.freedesktop.portal.Desktop", *const path = "/org/freedesktop/portal/desktop", *const iface = "org.freedesktop.portal.Settings";
  g_dbus_connection_signal_subscribe(c, bus, iface, "SettingChanged", path, "org.freedesktop.appearance", G_DBUS_SIGNAL_FLAGS_NONE, on_portal, NULL, NULL);
  g_dbus_connection_call(c, bus, path, iface, "Read", g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"), NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, on_read, NULL);
  g_object_unref(c);
}

static gboolean guess_dark(void) {
  GtkSettings *s = gtk_settings_get_default();
  gboolean dark = FALSE;
  char *name = NULL;
  if (!s) return TRUE;
  g_object_get(s, "gtk-application-prefer-dark-theme", &dark, "gtk-theme-name", &name, NULL);
  if (name) { char *low = g_ascii_strdown(name, -1); dark |= strstr(low, "dark") != NULL; g_free(low); }
  g_free(name);
  return dark;
}

void od_theme_start(void) {
  sys_dark = od_setting_bool("system_dark", guess_dark());
  GBytes *b = g_resources_lookup_data("/docs/style.css", 0, NULL);
  static char *css;
  if (b && !css) css = g_strndup(g_bytes_get_data(b, NULL), g_bytes_get_size(b));
  if (b) g_bytes_unref(b);
  cur = wanted();
  ui_k = CLAMP(od_setting_int("ui_scale", 100), 60, 200) / 100.;
  if (css) od_css_add(css);
  load_choice();
  load_dialogs();
#ifdef G_OS_UNIX
  g_bus_get(G_BUS_TYPE_SESSION, NULL, on_bus, NULL);
#endif
  if (od_system_dark() >= 0) { sys_dark = od_system_dark(); od_setting_set_bool("system_dark", sys_dark); }
  g_timeout_add_seconds(60, minute, NULL);
  g_timeout_add_seconds(4, first_late, NULL);
}
