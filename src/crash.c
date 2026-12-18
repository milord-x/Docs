#include "crash.h"
#include "draft.h"
#include "i18n.h"
#include "ui.h"
#include "theme.h"
#include "mode.h"
#include "settings.h"
#include "util.h"
#include "pixel/figure.h"
#include <fcntl.h>
#include <signal.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#ifdef G_OS_WIN32
#include <windows.h>
#else
#include <sys/utsname.h>
#if __has_include(<execinfo.h>)
#include <execinfo.h>
#define OD_BACKTRACE 1
#endif
#endif
#include <glib/gstdio.h>

static char file[512];
static char head[1024];
static volatile char kind[12] = "-";
#ifndef G_OS_WIN32
static const int signals[] = {SIGSEGV, SIGABRT, SIGBUS, SIGFPE, SIGILL};
#endif

static void put(int fd, const char *s) { ssize_t r = write(fd, s, strlen(s)); (void)r; }
static void put_num(int fd, long n) { char b[24], *p = b + 23; *p = 0; do { *--p = '0' + n % 10; n /= 10; } while (n && p > b); put(fd, p); }

G_GNUC_UNUSED static void put_hex(int fd, guint64 n) { char b[20], *p = b + 19; *p = 0; do { *--p = "0123456789abcdef"[n & 15]; n >>= 4; } while (n && p > b); put(fd, "0x"); put(fd, p); }

#ifdef G_OS_WIN32
static LONG WINAPI fallen(EXCEPTION_POINTERS *x) {
  static volatile LONG once;
  if (!InterlockedExchange(&once, 1)) {
    int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd >= 0) {
      put(fd, head);
      put(fd, "Open: "); put(fd, (const char *)kind);
      put(fd, "\nTime: "); put_num(fd, (long)time(NULL));
      put(fd, "\nException: "); put_hex(fd, x->ExceptionRecord->ExceptionCode);
      put(fd, "\n\n");
      void *at[48];
      USHORT n = CaptureStackBackTrace(0, 48, at, NULL);
      for (USHORT i = 0; i < n; i++) {
        HMODULE m = NULL;
        char name[MAX_PATH] = "?";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, at[i], &m)) {
          GetModuleFileNameA(m, name, sizeof name);
          char *b = strrchr(name, '\\');
          put(fd, b ? b + 1 : name); put(fd, "+"); put_hex(fd, (guint64)((char *)at[i] - (char *)m));
        } else put_hex(fd, (guint64)(guintptr)at[i]);
        put(fd, "\n");
      }
      close(fd);
    }
  }
  return EXCEPTION_CONTINUE_SEARCH;
}
#else
static void fallen(int sig, siginfo_t *info, void *ctx) {
  static volatile sig_atomic_t once;
  if (!once) {
    once = 1;
    alarm(5);
    int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd >= 0) {
      put(fd, head);
      put(fd, "Open: "); put(fd, (const char *)kind);
      put(fd, "\nTime: "); put_num(fd, (long)time(NULL));
      put(fd, "\nSignal: "); put_num(fd, sig);
      put(fd, "\n\n");
#ifdef OD_BACKTRACE
      void *at[48];
      backtrace_symbols_fd(at, backtrace(at, 48), fd);
#endif
      close(fd);
    }
  }
  signal(sig, SIG_DFL);
  raise(sig);
}
#endif

static char *report_path(void) { return g_build_filename(g_get_user_state_dir(), "docs", "crash.txt", NULL); }

void od_crash_watch(void) {
  char *p = report_path(), *dir = g_path_get_dirname(p), *os = g_get_os_info(G_OS_INFO_KEY_PRETTY_NAME);
  g_mkdir_with_parents(dir, 0700);
  g_strlcpy(file, p, sizeof file);
  const char *session = g_getenv("XDG_SESSION_TYPE"), *desk = g_getenv("XDG_CURRENT_DESKTOP");
#ifdef G_OS_WIN32
  const char *kernel = "Windows", *release = "", *machine = sizeof(void *) == 8 ? "x86_64" : "x86";
  if (!desk) desk = "Windows";
#else
  struct utsname u;
  gboolean known = !uname(&u);
  const char *kernel = known ? u.sysname : "?", *release = known ? u.release : "?", *machine = known ? u.machine : "?";
#endif
  g_snprintf(head, sizeof head, "Docs %s\nSystem: %s, %s %s, %s\nDesktop: %s, %s\nGTK %u.%u.%u\nLanguage: %s\n", OD_VERSION, os ? os : "?", kernel, release, machine,
             desk ? desk : "?", session ? session : "?", gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version(), od_lang_info(od_lang())->code);
  g_free(p); g_free(dir); g_free(os);
#ifdef G_OS_WIN32
  SetUnhandledExceptionFilter(fallen);
}
#else
#ifdef OD_BACKTRACE
  void *warm[2];
  backtrace(warm, 2);
#endif
  static char stack[64 * 1024];
  stack_t ss = {.ss_sp = stack, .ss_size = sizeof stack};
  sigaltstack(&ss, NULL);
  struct sigaction a = {.sa_sigaction = fallen, .sa_flags = SA_SIGINFO | SA_ONSTACK};
  sigemptyset(&a.sa_mask);
  for (guint i = 0; i < G_N_ELEMENTS(signals); i++) sigaction(signals[i], &a, NULL);
}
#endif

void od_crash_kind(const char *ext) {
  guint i = 0;
  for (; ext && ext[i] && i < sizeof kind - 1 && g_ascii_isalnum(ext[i]); i++) kind[i] = ext[i];
  if (!i) kind[i++] = '-';
  kind[i] = 0;
}

static void copied(GtkWidget *b, const char *text) {
  gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), text, -1);
  gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(b), "od-say")), _("Отчёт скопирован"));
}
static void open_more(GtkWidget *b, GtkWidget *rev) { gtk_revealer_set_reveal_child(GTK_REVEALER(rev), !gtk_revealer_get_reveal_child(GTK_REVEALER(rev))); }

gboolean od_crash_show(GtkWidget *window) {
  char *p = report_path(), *text = NULL;
  gboolean any = g_file_get_contents(p, &text, NULL, NULL) && *text;
  g_unlink(p);
  g_free(p);
  if (!any) { g_free(text); return FALSE; }
  char **cut = g_strsplit(text, g_get_home_dir(), -1);
  g_free(text);
  text = g_utf8_make_valid(g_strjoinv("~", cut), -1);
  g_strfreev(cut);
  GPtrArray *lost = od_drafts_lost();
  int safe = lost->len;
  g_ptr_array_unref(lost);
  od_css_add("dialog.od-dialog .od-crash-title { color: #fff; font-size: 21px; font-weight: 700; }"
             "dialog.od-dialog .od-crash-text { color: #b4b4b4; font-size: 14px; }"
             "dialog.od-dialog .od-crash-safe { color: #00e05a; font-size: 14px; font-weight: 600; }"
             "dialog.od-dialog .od-crash-code { color: #a8a8a8; font-family: monospace; font-size: 11px; }"
             "dialog.od-dialog .od-crash-box { background: #000; border: 1px solid #222; padding: 10px; }");
  const char *labels[] = {_("Продолжить работу")};
  GtkWidget *v, *d = od_dialog_open(window, "", NULL, &v, labels, 1);
  GList *k = gtk_container_get_children(GTK_CONTAINER(v));
  g_list_free_full(k, (GDestroyNotify)gtk_widget_destroy);
  GtkWidget *title = gtk_label_new(od_tr(od_pixels_on() ? N_("Листик упал в обморок") : N_("Docs неожиданно закрылся"))), *body = gtk_label_new(_("В прошлый раз программа сломалась и закрылась. Он уже приходит в себя, можно работать дальше."));
  if (!od_pixels_on()) gtk_label_set_text(GTK_LABEL(body), _("В прошлый раз программа сломалась и закрылась. Можно работать дальше."));
  od_css(title, "od-crash-title"); od_css(body, "od-crash-text");
  gtk_label_set_line_wrap(GTK_LABEL(body), TRUE); gtk_label_set_max_width_chars(GTK_LABEL(body), 44); gtk_label_set_justify(GTK_LABEL(body), GTK_JUSTIFY_CENTER);
  gtk_box_pack_start(GTK_BOX(v), od_figure_new(OD_FIG_FAINT), FALSE, FALSE, 8);
  gtk_box_pack_start(GTK_BOX(v), title, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), body, FALSE, FALSE, 0);
  if (safe) {
    char *t = g_strdup_printf(_("Несохранённое цело: %d %s. Ждёт на главной."), safe, od_plural(safe, "документ", "документа", "документов", "document", "documents"));
    GtkWidget *l = gtk_label_new(t);
    od_css(l, "od-crash-safe");
    gtk_box_pack_start(GTK_BOX(v), l, FALSE, FALSE, 4);
    g_free(t);
  }
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *see = od_button_new_with_label("file-text", _("Что внутри отчёта")), *copy = od_button_new_with_label("copy", _("Скопировать отчёт")), *rev = gtk_revealer_new(),
            *sw = gtk_scrolled_window_new(NULL, NULL), *code = gtk_label_new(text), *say = gtk_label_new(_("Отчёт никуда не отправлен. В нём нет документов, их имён и вашего текста."));
  od_css(see, "od-soft"); od_css(copy, "od-soft"); od_css(code, "od-crash-code"); od_css(sw, "od-crash-box"); od_css(say, "od-crash-text");
  gtk_label_set_line_wrap(GTK_LABEL(say), TRUE); gtk_label_set_max_width_chars(GTK_LABEL(say), 44); gtk_label_set_justify(GTK_LABEL(say), GTK_JUSTIFY_CENTER);
  gtk_label_set_xalign(GTK_LABEL(code), 0); gtk_label_set_yalign(GTK_LABEL(code), 0); gtk_label_set_selectable(GTK_LABEL(code), TRUE); gtk_widget_set_can_focus(code, FALSE);
  g_object_set_data(G_OBJECT(copy), "od-say", say);
  g_signal_connect(see, "clicked", G_CALLBACK(open_more), rev);
  g_signal_connect(copy, "clicked", G_CALLBACK(copied), text);
  gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(row), see, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(row), copy, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), row, FALSE, FALSE, 8);
  gtk_widget_set_size_request(sw, 460, 150);
  gtk_container_add(GTK_CONTAINER(sw), code);
  gtk_container_add(GTK_CONTAINER(rev), sw);
  gtk_box_pack_start(GTK_BOX(v), rev, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(v), say, FALSE, FALSE, 0);
  gtk_widget_show_all(d);
  gtk_dialog_run(GTK_DIALOG(d));
  gtk_widget_destroy(d);
  g_free(text);
  return TRUE;
}
