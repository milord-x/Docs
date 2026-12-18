#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "spell.h"
#include "crash.h"
#include "probe.h"
#include "platform/platform.h"
#include "ai/cli.h"
#include "ai/folder.h"
#include "fonts.h"
#include "i18n.h"
#include "mode.h"
#include "shell.h"
#include "slides/pdf-read.h"

static gboolean snapshot(gpointer data) {
  GtkWidget *w = data;
  int wd = gtk_widget_get_allocated_width(w), ht = gtk_widget_get_allocated_height(w);
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, wd, ht);
  cairo_t *cr = cairo_create(s);
  gtk_widget_draw(w, cr);
  cairo_destroy(cr);
  cairo_surface_write_to_png(s, g_getenv("OD_SNAPSHOT"));
  cairo_surface_destroy(s);
  if (g_getenv("OD_KEEP")) return G_SOURCE_REMOVE;
  g_application_quit(g_application_get_default());
  return G_SOURCE_REMOVE;
}

static void debug_setup(GtkWidget *w) {
  const char *size = g_getenv("OD_SIZE");
  int wd, ht;
  if (size && sscanf(size, "%dx%d", &wd, &ht) == 2) gtk_window_set_default_size(GTK_WINDOW(w), wd, ht);
  if (g_getenv("OD_SNAPSHOT")) {
    const char *d = g_getenv("OD_DELAY");
    g_timeout_add(d ? atoi(d) : 1500, snapshot, w);
  }
}

#ifdef __APPLE__
static void command_is_control(GdkModifierType *state) {
  static GdkModifierType cmd;
  if (!cmd) {
    cmd = gdk_keymap_get_modifier_mask(gdk_keymap_get_for_display(gdk_display_get_default()), GDK_MODIFIER_INTENT_PRIMARY_ACCELERATOR);
    if (!cmd || cmd == GDK_CONTROL_MASK) cmd = GDK_MOD2_MASK;
  }
  if (*state & (cmd | GDK_META_MASK)) *state = (*state & ~(cmd | GDK_META_MASK)) | GDK_CONTROL_MASK;
}
#endif

static void events(GdkEvent *e, gpointer data) {
#ifdef __APPLE__
  switch (e->type) {
    case GDK_KEY_PRESS: case GDK_KEY_RELEASE: command_is_control(&e->key.state); break;
    case GDK_BUTTON_PRESS: case GDK_2BUTTON_PRESS: case GDK_3BUTTON_PRESS: case GDK_BUTTON_RELEASE: command_is_control(&e->button.state); break;
    case GDK_SCROLL: command_is_control(&e->scroll.state); break;
    case GDK_MOTION_NOTIFY: command_is_control(&e->motion.state); break;
    default: break;
  }
#endif
  if ((e->type == GDK_KEY_PRESS || e->type == GDK_KEY_RELEASE) && (e->key.state & (GDK_CONTROL_MASK | GDK_MOD1_MASK))
      && gdk_keyval_to_unicode(e->key.keyval) > 0x7f) {
    GdkKeymapKey *keys;
    guint *vals;
    int n;
    if (gdk_keymap_get_entries_for_keycode(gdk_keymap_get_for_display(gdk_display_get_default()), e->key.hardware_keycode, &keys, &vals, &n)) {
      int level = (e->key.state & GDK_SHIFT_MASK) ? 1 : 0;
      for (int i = 0; i < n; i++)
        if (keys[i].level == level && vals[i] > 0x20 && vals[i] < 0x7f) { e->key.keyval = vals[i]; break; }
      g_free(keys);
      g_free(vals);
    }
  }
  gtk_main_do_event(e);
}

#ifdef __APPLE__
static void quit_all(GSimpleAction *a, GVariant *v, gpointer app) {
  GList *ws = g_list_copy(gtk_application_get_windows(GTK_APPLICATION(app)));
  for (GList *l = ws; l; l = l->next) gtk_window_close(l->data);
  g_list_free(ws);
}
#endif

static void startup(GApplication *app, gpointer data) {
  gdk_event_handler_set(events, NULL, NULL);
  od_platform_gtk_ready();
#ifdef __APPLE__
  static const GActionEntry acts[] = {{"quit", quit_all, NULL, NULL, NULL, {0}}};
  g_action_map_add_action_entries(G_ACTION_MAP(app), acts, G_N_ELEMENTS(acts), app);
#endif
  gtk_icon_theme_add_resource_path(gtk_icon_theme_get_default(), "/docs/filetypes");
  gtk_window_set_default_icon_name("io.github.milord_x.Docs");
}

static void activate(GtkApplication *app, gpointer data) {
  GtkWidget *w = od_shell_new(app);
  debug_setup(w);
  gtk_window_present(GTK_WINDOW(w));
  od_shell_open_last(w);
}

#ifdef __APPLE__
static guint later_window;
static gboolean activate_later(gpointer app) {
  later_window = 0;
  g_application_activate(app);
  g_application_release(app);
  return G_SOURCE_REMOVE;
}
#endif

static void open_files(GApplication *app, GFile **files, int n, const char *hint, gpointer data) {
#ifdef __APPLE__
  if (later_window) {
    g_source_remove(later_window);
    later_window = 0;
    g_application_release(app);
  }
#endif
  for (int i = 0; i < n; i++) {
    char *path = g_file_get_path(files[i]);
    GtkWidget *w = od_shell_new(GTK_APPLICATION(app));
    debug_setup(w);
    gtk_window_present(GTK_WINDOW(w));
    if (path) od_shell_open(w, path);
    g_free(path);
  }
}

static int command_line(GApplication *app, GApplicationCommandLine *cl, gpointer data) {
  GVariantDict *opt = g_application_command_line_get_options_dict(cl);
  const char *ext = NULL;
  if (g_variant_dict_lookup(opt, "new", "&s", &ext)) {
    static const char *const known[] = {"docx", "xlsx", "pptx", "md", NULL};
    if (!g_strv_contains(known, ext)) {
      g_application_command_line_printerr(cl, "--new: docx, xlsx, pptx, md\n");
      return 1;
    }
    GtkWidget *w = od_shell_new(GTK_APPLICATION(app));
    debug_setup(w);
    gtk_window_present(GTK_WINDOW(w));
    od_shell_create(w, ext);
    return 0;
  }
  int n = 0;
  char **args = g_application_command_line_get_arguments(cl, &n);
  if (n < 2) {
#ifdef __APPLE__
    if (!g_application_command_line_get_is_remote(cl) && !later_window) {
      g_application_hold(app);
      later_window = g_timeout_add(400, activate_later, app);
    } else if (g_application_command_line_get_is_remote(cl)) g_application_activate(app);
#else
    g_application_activate(app);
#endif
  } else {
    GFile **files = g_new0(GFile *, n - 1);
    for (int i = 1; i < n; i++) files[i - 1] = g_application_command_line_create_file_for_arg(cl, args[i]);
    open_files(app, files, n - 1, "", NULL);
    for (int i = 1; i < n; i++) g_object_unref(files[i - 1]);
    g_free(files);
  }
  g_strfreev(args);
  return 0;
}

static int local_options(GApplication *app, GVariantDict *opt, gpointer data) {
  if (!g_variant_dict_contains(opt, "version")) return -1;
  g_print("Docs %s\n", OD_VERSION);
  return 0;
}

static void moved_from_old_name(void) {
  const char *roots[] = {g_get_user_config_dir(), g_get_user_state_dir(), g_get_user_cache_dir(), g_get_user_data_dir()};
  for (guint i = 0; i < G_N_ELEMENTS(roots); i++) {
    char *old = g_build_filename(roots[i], "oled-docs", NULL), *now = g_build_filename(roots[i], "docs", NULL);
    if (g_file_test(old, G_FILE_TEST_IS_DIR) && !g_file_test(old, G_FILE_TEST_IS_SYMLINK) && !g_file_test(now, G_FILE_TEST_EXISTS) && g_rename(old, now) != 0)
      g_warning("could not move %s to %s", old, now);
    g_free(old); g_free(now);
  }
  char *list = g_build_filename(g_get_user_config_dir(), "mimeapps.list", NULL), *text = NULL;
  if (g_file_get_contents(list, &text, NULL, NULL) && strstr(text, "io.oled.Docs.desktop")) {
    GString *t = g_string_new(text);
    g_string_replace(t, "io.oled.Docs.desktop", "io.github.milord_x.Docs.desktop", 0);
    g_file_set_contents(list, t->str, t->len, NULL);
    g_string_free(t, TRUE);
  }
  g_free(text); g_free(list);
}

int main(int argc, char **argv) {
  od_platform_init();
#ifdef __APPLE__
  for (int i = 1; i < argc; i++)
    if (g_str_has_prefix(argv[i], "-psn_")) { memmove(argv + i, argv + i + 1, (size_t)(argc - i) * sizeof *argv); argc--; i--; }
#endif
  if (argc == 3 && !strcmp(argv[1], "--mcp-bridge")) return od_mcp_bridge(argv[2]);
  if (argc == 3 && !strcmp(argv[1], "--look")) { od_lang_apply_gtk(); od_fonts_init(); return od_look(argv[2]); }
  if (argc >= 3 && !strcmp(argv[1], "--probe")) { od_spell_start(); od_lang_apply_gtk(); od_fonts_init(); return od_probe_file(argc - 2, argv + 2); }
  if (argc >= 4 && !strcmp(argv[1], "--pdf-slides")) { od_lang_apply_gtk(); od_fonts_init(); return sl_pdf_cli(argc - 2, argv + 2); }
  if (argc == 2 && !strcmp(argv[1], "--read-worker")) { od_lang_apply_gtk(); od_fonts_init(); return od_folder_worker(); }
  moved_from_old_name();
  od_crash_watch();
  od_spell_start();
  od_heap_tune();
  g_setenv("GDK_GL", "disable", FALSE);
  g_set_prgname("docs");
  od_lang_apply_gtk();
  od_fonts_init();
  GApplicationFlags flags = G_APPLICATION_HANDLES_OPEN | G_APPLICATION_HANDLES_COMMAND_LINE;
  if (g_getenv("OD_SNAPSHOT") || g_getenv("OD_AI_SCRIPT")) flags |= G_APPLICATION_NON_UNIQUE;
  GtkApplication *app = gtk_application_new("io.github.milord_x.Docs", flags);
  g_signal_connect(app, "startup", G_CALLBACK(startup), NULL);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  g_signal_connect(app, "open", G_CALLBACK(open_files), NULL);
  g_signal_connect(app, "command-line", G_CALLBACK(command_line), NULL);
  g_signal_connect(app, "handle-local-options", G_CALLBACK(local_options), NULL);
  g_application_add_main_option(G_APPLICATION(app), "new", 'n', 0, G_OPTION_ARG_STRING, "Create a document", "docx|xlsx|pptx|md");
  g_application_add_main_option(G_APPLICATION(app), "version", 'v', 0, G_OPTION_ARG_NONE, "Show version", NULL);
  int r = g_application_run(G_APPLICATION(app), argc, argv);
  g_object_unref(app);
  od_cli_flush();
  int n = 0;
  char **files = od_restart_files(&n);
  if (files) {
    char **args = g_new0(char *, n + 2);
    args[0] = argv[0];
    for (int i = 0; i < n; i++) args[i + 1] = files[i];
    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus) { g_dbus_connection_set_exit_on_close(bus, FALSE); g_dbus_connection_close_sync(bus, NULL, NULL); }
    od_restart_self(args);
  }
  return r;
}
