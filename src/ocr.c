#include "pixel/figure.h"
#include "ocr.h"
#include "i18n.h"
#include "pdf-out.h"
#include "pdf-sign.h"
#include "settings.h"
#include "theme.h"
#include "ui.h"
#include "util.h"
#include "words.h"
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <math.h>
#include <string.h>

#define OWNER "ocr"
#define ENOUGH 12

typedef struct { int page, num, turn; GArray *words; } Read;

struct OdOcr {
  PageView *pv;
  PSrc *src;
  guint start_id, poll_id;
  GThread *probe, *work;
  gint probed;
  gint done, all, finished;
  GCancellable *stop;
  char *program, *langs;
  gboolean osd, offered, partial;
  int threads, only;
  int *pages, *nums, n;
  GMutex lock;
  GPtrArray *ready;
  GError *error;
  GThread *save;
  char *save_path;
  gint saved;
  gboolean save_ok;
  int found;
};

static void read_free(gpointer p) { Read *r = p; if (r->words) g_array_unref(r->words); g_free(r); }

static const char *const tongues[][3] = {
  {"eng", "en", "English"}, {"rus", "ru", "Русский"}, {"kaz", "kk", "Қазақша"}, {"ukr", "uk", "Українська"}, {"bel", "be", "Беларуская"},
  {"kir", "ky", "Кыргызча"}, {"uzb", "uz", "Oʻzbekcha"}, {"uzb_cyrl", "uz@cyrillic", "Ўзбекча"}, {"tgk", "tg", "Тоҷикӣ"}, {"tat", "tt", "Татарча"},
  {"aze", "az", "Azərbaycanca"}, {"aze_cyrl", "az@cyrillic", "Азәрбајҹанҹа"}, {"hye", "hy", "Հայերեն"}, {"kat", "ka", "ქართული"}, {"mon", "mn", "Монгол"},
  {"deu", "de", "Deutsch"}, {"fra", "fr", "Français"}, {"spa", "es", "Español"}, {"por", "pt", "Português"}, {"ita", "it", "Italiano"}, {"nld", "nl", "Nederlands"},
  {"pol", "pl", "Polski"}, {"ces", "cs", "Čeština"}, {"slk", "sk", "Slovenčina"}, {"slv", "sl", "Slovenščina"}, {"hrv", "hr", "Hrvatski"}, {"bos", "bs", "Bosanski"},
  {"srp", "sr", "Српски"}, {"srp_latn", "sr@latin", "Srpski"}, {"mkd", "mk", "Македонски"}, {"bul", "bg", "Български"}, {"ron", "ro", "Română"}, {"hun", "hu", "Magyar"},
  {"ell", "el", "Ελληνικά"}, {"tur", "tr", "Türkçe"}, {"fin", "fi", "Suomi"}, {"swe", "sv", "Svenska"}, {"nor", "nb", "Norsk"}, {"nor", "no", "Norsk"}, {"nor", "nn", "Norsk"}, {"dan", "da", "Dansk"},
  {"isl", "is", "Íslenska"}, {"est", "et", "Eesti"}, {"lav", "lv", "Latviešu"}, {"lit", "lt", "Lietuvių"}, {"gle", "ga", "Gaeilge"}, {"cym", "cy", "Cymraeg"},
  {"cat", "ca", "Català"}, {"glg", "gl", "Galego"}, {"eus", "eu", "Euskara"}, {"sqi", "sq", "Shqip"}, {"ara", "ar", "العربية"}, {"heb", "he", "עברית"}, {"fas", "fa", "فارسی"},
  {"urd", "ur", "اردو"}, {"hin", "hi", "हिन्दी"}, {"ben", "bn", "বাংলা"}, {"tam", "ta", "தமிழ்"}, {"tel", "te", "తెలుగు"}, {"mar", "mr", "मराठी"}, {"tha", "th", "ไทย"}, {"vie", "vi", "Tiếng Việt"},
  {"ind", "id", "Bahasa Indonesia"}, {"msa", "ms", "Bahasa Melayu"}, {"fil", "fil", "Filipino"}, {"chi_sim", "zh_CN", "简体中文"}, {"chi_sim", "zh_SG", "简体中文"}, {"chi_tra", "zh", "繁體中文"}, {"jpn", "ja", "日本語"}, {"kor", "ko", "한국어"},
  {"epo", "eo", "Esperanto"}, {"lat", "la", "Latina"}, {"afr", "af", "Afrikaans"}, {"swa", "sw", "Kiswahili"},
};

static const char *tongue_name(const char *code) {
  for (guint i = 0; i < G_N_ELEMENTS(tongues); i++) if (!strcmp(code, tongues[i][0])) return tongues[i][2];
  return g_str_has_prefix(code, "script/") ? code + 7 : code;
}

static GPtrArray *wanted(void) {
  GPtrArray *a = g_ptr_array_new();
  const char *const *l = g_get_language_names();
  const char *shown = od_lang() == OD_LANG_EN ? NULL : od_lang() == OD_LANG_ZH ? "zh_CN" : od_lang_info(od_lang())->code;
  for (int k = -1; k < 0 || l[k]; k++) {
    const char *want = k < 0 ? shown : l[k];
    for (guint i = 0; want && i < G_N_ELEMENTS(tongues); i++)
      if (!strcmp(want, tongues[i][1])) { if (!g_ptr_array_find_with_equal_func(a, tongues[i][0], g_str_equal, NULL)) g_ptr_array_add(a, (char *)tongues[i][0]); break; }
  }
  return a;
}

static char **installed(const char *program, gboolean *osd) {
  const char *argv[] = {program, "--list-langs", NULL};
  GSubprocess *s = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE, NULL);
  char *out = NULL;
  GPtrArray *a = g_ptr_array_new();
  if (s) g_subprocess_communicate_utf8(s, NULL, NULL, &out, NULL, NULL);
  char **v = g_strsplit(out ? out : "", "\n", -1);
  *osd = FALSE;
  for (int i = 0; v[i]; i++) {
    char *t = g_strstrip(v[i]);
    if (!*t || strchr(t, ' ') || strchr(t, ':') || strchr(t, '+') || *t == '-') continue;
    if (!strcmp(t, "osd")) *osd = TRUE; else if (strcmp(t, "equ") && strcmp(t, "snum")) g_ptr_array_add(a, g_strdup(t));
  }
  g_ptr_array_add(a, NULL);
  g_strfreev(v);
  g_free(out);
  g_clear_object(&s);
  return (char **)g_ptr_array_free(a, FALSE);
}

static char *how_to_install(const char *lang) {
  char *text = NULL, *os = NULL;
  if (!g_file_get_contents("/etc/os-release", &text, NULL, NULL) && !g_file_get_contents("/usr/lib/os-release", &text, NULL, NULL)) return NULL;
  GString *ids = g_string_new(" ");
  char **v = g_strsplit(text, "\n", -1);
  for (int i = 0; v[i]; i++) if (g_str_has_prefix(v[i], "ID=") || g_str_has_prefix(v[i], "ID_LIKE=")) {
    for (char *c = strchr(v[i], '=') + 1; *c; c++) if (*c != '"' && *c != '\'') g_string_append_c(ids, *c);
    g_string_append_c(ids, ' ');
  }
  g_strfreev(v);
  g_free(text);
  char *l = g_strdup(lang ? lang : "eng");
#define IS(x) strstr(ids->str, " " x " ")
  if (IS("arch")) os = g_strdup_printf("sudo pacman -S tesseract tesseract-data-%s", l);
  else if (IS("debian") || IS("ubuntu")) { g_strdelimit(l, "_", '-'); os = g_strdup_printf("sudo apt install tesseract-ocr tesseract-ocr-%s", l); }
  else if (IS("fedora") || IS("rhel")) os = g_strdup_printf("sudo dnf install tesseract tesseract-langpack-%s", l);
  else if (IS("alpine")) os = g_strdup_printf("sudo apk add tesseract-ocr tesseract-ocr-data-%s", l);
  else if (IS("suse") || IS("opensuse")) os = g_strdup("sudo zypper install tesseract-ocr");
#undef IS
  g_free(l);
  g_string_free(ids, TRUE);
  return os;
}

static int letters(PSrc *s, int page) {
  char *t = s->text ? s->text(s, page) : NULL;
  int n = 0;
  for (const char *c = t ? t : ""; *c && n < 1000; c = g_utf8_next_char(c)) n += g_unichar_isalnum(g_utf8_get_char(c));
  g_free(t);
  return n;
}

static gboolean inked(PSrc *s, int page) {
  cairo_surface_t *p = s->render(s, page, MIN(.4, 300 / MAX(1, MAX(s->w[page], s->h[page]))));
  if (!p) return FALSE;
  int w = cairo_image_surface_get_width(p), h = cairo_image_surface_get_height(p), st = cairo_image_surface_get_stride(p), dark = 0;
  const guint8 *d = cairo_image_surface_get_data(p);
  for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) dark += d[y * st + x * 4 + 1] < 170;
  cairo_surface_destroy(p);
  return dark > w * h / 250;
}

static gboolean has_picture(fz_context *ctx, pdf_obj *res, int depth) {
  pdf_obj *x = pdf_dict_get(ctx, res, PDF_NAME(XObject));
  for (int i = 0; i < MIN(40, pdf_dict_len(ctx, x)); i++) {
    pdf_obj *o = pdf_dict_get_val(ctx, x, i), *sub = pdf_dict_get(ctx, o, PDF_NAME(Subtype));
    if (pdf_name_eq(ctx, sub, PDF_NAME(Image)) && pdf_dict_get_int(ctx, o, PDF_NAME(Width)) >= 300 && pdf_dict_get_int(ctx, o, PDF_NAME(Height)) >= 300) return TRUE;
    if (depth < 3 && pdf_name_eq(ctx, sub, PDF_NAME(Form)) && has_picture(ctx, pdf_dict_get(ctx, o, PDF_NAME(Resources)), depth + 1)) return TRUE;
  }
  return FALSE;
}

static gpointer probe_thread(gpointer data) {
  OdOcr *o = data;
  PSrc *s = o->src;
  int at[] = {0, s->n / 2, s->n - 1, 1}, pictures = 0, plain = 0, seen = 0;
  for (int i = 0; i < 4 && !g_cancellable_is_cancelled(o->stop); i++) if (at[i] < s->n) { seen++; plain += letters(s, at[i]) < ENOUGH; }
  gboolean scan = plain * 2 > seen;
  if (scan && psrc_is_pdf(s)) {
    MuSrc *m = mu_impl(s);
    g_mutex_lock(&s->lock);
    fz_try(m->ctx) for (int i = 0; i < 4; i++) if (at[i] < s->n) pictures += has_picture(m->ctx, pdf_dict_get_inheritable(m->ctx, pdf_lookup_page_obj(m->ctx, m->pdf, at[i]), PDF_NAME(Resources)), 0);
    fz_catch(m->ctx) {}
    g_mutex_unlock(&s->lock);
    scan = pictures > 0;
  }
  g_atomic_int_set(&o->probed, scan ? 1 : 2);
  return NULL;
}

typedef struct { guint8 *d; int w, h; } Grey;

static Grey grey_of(cairo_surface_t *s) {
  Grey g = {NULL, cairo_image_surface_get_width(s), cairo_image_surface_get_height(s)};
  int st = cairo_image_surface_get_stride(s);
  const guint8 *d = cairo_image_surface_get_data(s);
  g.d = g_malloc((gsize)g.w * g.h);
  for (int y = 0; y < g.h; y++) for (int x = 0; x < g.w; x++) {
    guint32 p = *(const guint32 *)(d + (gsize)y * st + x * 4);
    int a = p >> 24, v = ((p >> 16 & 255) * 77 + (p >> 8 & 255) * 151 + (p & 255) * 28) >> 8;
    g.d[(gsize)y * g.w + x] = MIN(255, v + 255 - a);
  }
  return g;
}

static Grey turned(Grey g, int by) {
  if (!by) return (Grey){g_memdup2(g.d, (gsize)g.w * g.h), g.w, g.h};
  Grey r = {g_malloc((gsize)g.w * g.h), by == 180 ? g.w : g.h, by == 180 ? g.h : g.w};
  for (int y = 0; y < g.h; y++) for (int x = 0; x < g.w; x++) {
    int X = by == 90 ? g.h - 1 - y : by == 180 ? g.w - 1 - x : y, Y = by == 90 ? x : by == 180 ? g.h - 1 - y : g.w - 1 - x;
    r.d[(gsize)Y * r.w + X] = g.d[(gsize)y * g.w + x];
  }
  return r;
}

#ifndef G_OS_WIN32
#include <sys/resource.h>
static void be_quiet(gpointer x) { setpriority(PRIO_PROCESS, 0, 12); }
#endif

static char *ask(OdOcr *o, Grey g, int dpi, const char *langs, const char *psm, const char *format, GError **error) {
  char *head = g_strdup_printf("P5\n%d %d\n255\n", g.w, g.h), *res = g_strdup_printf("%d", dpi), *omp = g_strdup_printf("%d", o->threads);
  gsize hl = strlen(head), len = (gsize)g.w * g.h;
  guint8 *all = g_malloc(hl + len);
  memcpy(all, head, hl);
  memcpy(all + hl, g.d, len);
  GBytes *in = g_bytes_new_take(all, hl + len), *out = NULL;
  const char *argv[] = {o->program, "stdin", "stdout", "-l", langs, "--psm", psm, "--dpi", res, format, NULL};
  GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
  g_subprocess_launcher_setenv(l, "OMP_THREAD_LIMIT", omp, TRUE);
#ifndef G_OS_WIN32
  g_subprocess_launcher_set_child_setup(l, be_quiet, NULL, NULL);
#endif
  GSubprocess *p = g_subprocess_launcher_spawnv(l, argv, error);
  char *text = NULL;
  if (p) {
    if (!g_subprocess_communicate(p, in, o->stop, &out, NULL, error)) g_subprocess_force_exit(p);
    else if (g_subprocess_get_successful(p) && out) {
      gsize n = 0;
      const char *d = g_bytes_get_data(out, &n);
      text = d ? g_utf8_make_valid(d, n) : g_strdup("");
    } else g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Программа Tesseract не справилась со страницей"));
    g_object_unref(p);
  }
  if (out) g_bytes_unref(out);
  g_bytes_unref(in);
  g_object_unref(l);
  g_free(head); g_free(res); g_free(omp);
  return text;
}

static int by_line(gconstpointer a, gconstpointer b) { double x = *(const double *)a - *(const double *)b; return x < 0 ? -1 : x > 0; }

static GArray *table(const char *text, int by, double W, double H, double k) {
  GArray *out = pwords_new(), *conf = g_array_new(FALSE, FALSE, sizeof(double));
  char **v = g_strsplit(text, "\n", -1);
  int line = 0;
  double ly = 0, lh = 0;
  for (int i = 1; v[0] && v[i]; i++) {
    char **c = g_strsplit(v[i], "\t", 12);
    if (g_strv_length(c) == 12) {
      double x = g_ascii_strtod(c[6], NULL), y = g_ascii_strtod(c[7], NULL), w = g_ascii_strtod(c[8], NULL), h = g_ascii_strtod(c[9], NULL), sure = g_ascii_strtod(c[10], NULL);
      if (!strcmp(c[0], "4")) { line++; ly = y; lh = h; }
      char *t = g_strstrip(c[11]);
      if (!strcmp(c[0], "5") && *t && sure >= 25 && w > 0 && h > 0) {
        if (lh <= h * 2.4) { y = ly; h = lh; }
        PRect r = by == 90 ? (PRect){y, H - x - w, y + h, H - x} : by == 180 ? (PRect){W - x - w, H - y - h, W - x, H - y}
                : by == 270 ? (PRect){W - y - h, x, W - y, x + w} : (PRect){x, y, x + w, y + h};
        pwords_add(out, (PRect){r.x0 / k, r.y0 / k, r.x1 / k, r.y1 / k}, t, line);
        g_array_append_val(conf, sure);
      }
    }
    g_strfreev(c);
  }
  g_strfreev(v);
  g_array_sort(conf, by_line);
  if (conf->len && g_array_index(conf, double, conf->len / 2) < 40) g_array_set_size(out, 0);
  g_array_unref(conf);
  return out;
}

static int page_now(PSrc *s, int page, int num) {
  if (!num) return page < s->n ? page : -1;
  MuSrc *m = mu_impl(s);
  int at = -1;
  fz_var(at);
  fz_try(m->ctx) {
    if (page < s->n && pdf_to_num(m->ctx, pdf_lookup_page_obj(m->ctx, m->pdf, page)) == num) at = page;
    else for (int i = 0; i < s->n && at < 0; i++) if (pdf_to_num(m->ctx, pdf_lookup_page_obj(m->ctx, m->pdf, i)) == num) at = i;
  }
  fz_catch(m->ctx) at = -1;
  return at;
}

static gpointer work_thread(gpointer data) {
  OdOcr *o = data;
  PSrc *s = o->src;
  for (int i = 0; i < o->n && !g_cancellable_is_cancelled(o->stop); i++) {
    g_atomic_int_set(&o->done, i);
    g_mutex_lock(&s->lock);
    int page = page_now(s, o->pages[i], o->nums[i]);
    double w = page < 0 ? 0 : s->w[page], h = page < 0 ? 0 : s->h[page];
    g_mutex_unlock(&s->lock);
    if (page < 0 || letters(s, page) >= ENOUGH) continue;
    double k = 300 / 72.0, most = 5200 / MAX(1, MAX(w, h));
    k = MIN(k, most);
    cairo_surface_t *p = s->render(s, page, k);
    if (!p) continue;
    Grey g = grey_of(p);
    cairo_surface_destroy(p);
    k = g.w / MAX(1, w);
    int by = 0, dpi = CLAMP((int)(k * 72), 70, 600);
    GError *e = NULL;
    if (o->osd) {
      char *t = ask(o, g, dpi, "osd", "0", "", NULL), *r = t ? strstr(t, "Rotate: ") : NULL, *c = t ? strstr(t, "Orientation confidence: ") : NULL;
      if (r && c && g_ascii_strtod(c + 24, NULL) >= 1.2) by = atoi(r + 8);
      if (by != 90 && by != 180 && by != 270) by = 0;
      g_free(t);
    }
    Grey up = turned(g, by);
    char *t = g_cancellable_is_cancelled(o->stop) ? NULL : ask(o, up, dpi, o->langs, "3", "tsv", &e);
    g_free(up.d);
    g_free(g.d);
    if (!t) {
      if (e && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED) && !o->error) o->error = e; else g_clear_error(&e);
      continue;
    }
    Read *r = g_new0(Read, 1);
    *r = (Read){o->pages[i], o->nums[i], (360 - by) % 360, table(t, by, g.w, g.h, k)};
    g_free(t);
    g_mutex_lock(&o->lock);
    g_ptr_array_add(o->ready, r);
    g_mutex_unlock(&o->lock);
  }
  g_atomic_int_set(&o->finished, 1);
  return NULL;
}

static void save_clicked(GtkWidget *b, OdOcr *o);
static void close_note(GtkWidget *b, OdOcr *o) { pv_note_drop(o->pv, OWNER); }

static GtkWidget *note_button(GtkWidget *box, const char *label, GCallback cb, OdOcr *o) {
  GtkWidget *b = label ? od_button_new_with_label(NULL, label) : od_button_new("x", OD_ICON_SMALL);
  g_signal_connect(b, "clicked", cb, o);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  gtk_widget_show_all(b);
  return b;
}

static int put_into_pdf(OdOcr *o) {
  MuSrc *m = mu_impl(o->src);
  fz_context *ctx = m->ctx;
  pdf_obj *font = NULL;
  int n = 0;
  fz_var(font); fz_var(n);
  g_mutex_lock(&o->src->lock);
  fz_try(ctx) {
    pdf_begin_operation(ctx, m->pdf, _("Распознать текст"));
    for (guint i = 0; i < o->ready->len; i++) {
      Read *r = o->ready->pdata[i];
      int page = r->words->len ? page_now(o->src, r->page, r->num) : -1;
      if (page < 0) continue;
      pdf_text_layer(ctx, m->pdf, page, r->words, r->turn, &font);
      n++;
    }
    pdf_end_operation(ctx, m->pdf);
  }
  fz_always(ctx) pdf_drop_obj(ctx, font);
  fz_catch(ctx) { pdf_abandon_operation(ctx, m->pdf); n = 0; }
  if (n) o->src->has_text = TRUE;
  mu_invalidate(o->src, -1);
  g_mutex_unlock(&o->src->lock);
  if (n) pdfedit_changed(pv_edit(o->pv), -1, FALSE);
  return n;
}

static gboolean work_poll(gpointer data) {
  OdOcr *o = data;
  gboolean pdf = psrc_is_pdf(o->src), end = g_atomic_int_get(&o->finished);
  if (!pdf) {
    g_mutex_lock(&o->lock);
    GPtrArray *now = o->ready;
    o->ready = g_ptr_array_new_with_free_func(read_free);
    g_mutex_unlock(&o->lock);
    int put = 0;
    for (guint i = 0; i < now->len; i++) {
      Read *r = now->pdata[i];
      if (!r->words->len) continue;
      psrc_set_ocr(o->src, r->page, g_steal_pointer(&r->words));
      put++;
    }
    o->found += put;
    g_ptr_array_unref(now);
    if (put) pv_text_changed(o->pv);
  }
  if (!end) {
    char *t = o->n > 1 ? g_strdup_printf(_("Читаю страницу %d из %d"), g_atomic_int_get(&o->done) + 1, o->n) : g_strdup(_("Читаю страницу"));
    pv_note_text(o->pv, OWNER, t);
    g_free(t);
    return G_SOURCE_CONTINUE;
  }
  o->poll_id = 0;
  g_thread_join(g_steal_pointer(&o->work));
  if (pdf) o->found = put_into_pdf(o);
  g_ptr_array_set_size(o->ready, 0);
  if (pdf && o->found) pv_text_changed(o->pv);
  gboolean stopped = g_cancellable_is_cancelled(o->stop);
  char *t;
  if (!o->found) t = g_strdup(stopped ? _("Остановлено") : o->error ? o->error->message : _("Текста на страницах не нашлось"));
  else if (o->n == 1) t = g_strdup(_("Готово: текст можно искать, выделять и копировать"));
  else t = g_strdup_printf(_("Готово, страниц с текстом: %d. Его можно искать, выделять и копировать"), o->found);
  GtkWidget *b = pv_note(o->pv, OWNER, o->found ? "text-recognition" : "scan", t);
  if (o->found && !pdf) note_button(b, _("Сохранить как PDF с текстом"), G_CALLBACK(save_clicked), o);
  note_button(b, NULL, G_CALLBACK(close_note), o);
  g_free(t);
  g_clear_error(&o->error);
  return G_SOURCE_REMOVE;
}

static gboolean save_tick(gpointer data, int done, int all) { return !g_cancellable_is_cancelled(((OdOcr *)data)->stop); }

static gpointer save_thread(gpointer data) {
  OdOcr *o = data;
  PdfCopy *c = pdfcopy_new(o->src, NULL, 0, save_tick, o, &o->error);
  o->save_ok = c && pdfcopy_save(c, o->save_path, &o->error);
  if (c) pdfcopy_free(c);
  g_atomic_int_set(&o->saved, 1);
  return NULL;
}

static gboolean save_poll(gpointer data) {
  OdOcr *o = data;
  if (!g_atomic_int_get(&o->saved)) return G_SOURCE_CONTINUE;
  o->poll_id = 0;
  g_thread_join(g_steal_pointer(&o->save));
  char *n = g_path_get_basename(o->save_path), *t = o->save_ok ? g_strdup_printf(_("Сохранено: %s"), n) : g_strdup(o->error ? o->error->message : _("Не получилось"));
  note_button(pv_note(o->pv, OWNER, o->save_ok ? "check" : "alert-triangle", t), NULL, G_CALLBACK(close_note), o);
  g_free(n);
  g_free(t);
  g_clear_error(&o->error);
  g_clear_pointer(&o->save_path, g_free);
  return G_SOURCE_REMOVE;
}

static void save_clicked(GtkWidget *b, OdOcr *o) {
  if (o->work || o->save || o->poll_id) return;
  char *base = g_path_get_basename(pv_doc(o->pv)->path), *dot = strrchr(base, '.');
  if (dot && dot != base) *dot = 0;
  o->save_path = pv_ask_new_file(o->pv, NULL, _("Сохранить как PDF с текстом"), base);
  g_free(base);
  if (!o->save_path) return;
  g_cancellable_reset(o->stop);
  o->saved = 0;
  pv_note(o->pv, OWNER, "device-floppy", _("Сохраняю…"));
  o->save = g_thread_new("od-ocr-save", save_thread, o);
  o->poll_id = g_timeout_add(120, save_poll, o);
}

static void stop_clicked(GtkWidget *b, OdOcr *o) {
  g_cancellable_cancel(o->stop);
  gtk_widget_set_sensitive(b, FALSE);
}

static void start(OdOcr *o, const char *langs, int only) {
  PSrc *s = o->src;
  g_free(o->langs);
  o->langs = g_strdup(langs);
  g_cancellable_reset(o->stop);
  g_free(o->pages); g_free(o->nums);
  g_mutex_lock(&s->lock);
  o->n = only >= 0 ? 1 : s->n;
  o->pages = g_new0(int, o->n);
  o->nums = g_new0(int, o->n);
  MuSrc *m = psrc_is_pdf(s) ? mu_impl(s) : NULL;
  for (int i = 0; i < o->n; i++) {
    o->pages[i] = only >= 0 ? only : i;
    if (!m) continue;
    fz_try(m->ctx) o->nums[i] = pdf_to_num(m->ctx, pdf_lookup_page_obj(m->ctx, m->pdf, o->pages[i]));
    fz_catch(m->ctx) {}
  }
  g_mutex_unlock(&s->lock);
  o->threads = CLAMP((int)g_get_num_processors() / 2, 1, 4);
  o->done = o->finished = o->found = 0;
  note_button(pv_note(o->pv, OWNER, "scan", _("Читаю страницу")), _("Остановить"), G_CALLBACK(stop_clicked), o);
  o->work = g_thread_new("od-ocr", work_thread, o);
  o->poll_id = g_timeout_add(150, work_poll, o);
}

static GtkWidget *words(const char *text, const char *css) {
  GtkWidget *l = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(l), 46);
  if (css) gtk_style_context_add_class(gtk_widget_get_style_context(l), css);
  return l;
}

static void copy_line(GtkWidget *b, GtkWidget *l) { gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), gtk_label_get_text(GTK_LABEL(l)), -1); }

static void hint(GtkWidget *box, const char *lang) {
  char *cmd = how_to_install(lang);
  if (!cmd) { gtk_box_pack_start(GTK_BOX(box), words(_("Пакет обычно называется tesseract или tesseract-ocr, языки ставятся отдельно."), "od-dialog-body"), FALSE, FALSE, 0); return; }
  gtk_box_pack_start(GTK_BOX(box), words(_("Например, так, в терминале:"), "od-dialog-body"), FALSE, FALSE, 0);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *l = words(cmd, "od-ocr-cmd"), *c = od_button_new("copy", OD_ICON_SMALL);
  gtk_label_set_selectable(GTK_LABEL(l), TRUE);
  gtk_widget_set_can_focus(l, FALSE);
  gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
  g_signal_connect(c, "clicked", G_CALLBACK(copy_line), l);
  gtk_widget_set_valign(c, GTK_ALIGN_CENTER);
  gtk_box_pack_start(GTK_BOX(row), l, TRUE, TRUE, 0);
  gtk_box_pack_start(GTK_BOX(row), c, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(box), row, FALSE, FALSE, 0);
  g_free(cmd);
}

typedef struct { OdOcr *o; GtkWidget *dialog, *flow; GPtrArray *on;  int only; } Ask;

static void lang_toggled(GtkWidget *b, Ask *a) {
  char *code = g_object_get_data(G_OBJECT(b), "od-code");
  guint at;
  gboolean on = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b)), had = g_ptr_array_find(a->on, code, &at);
  if (on && !had) g_ptr_array_add(a->on, code);
  if (!on && had) g_ptr_array_remove_index(a->on, at);
  gtk_widget_set_sensitive(pdf_dialog_button(a->dialog, 0), a->on->len > 0);
}
static void which_pages(int i, gpointer data) { ((Ask *)data)->only = i; }

static int by_tongue(gconstpointer a, gconstpointer b) { return g_utf8_collate(tongue_name(*(char **)a), tongue_name(*(char **)b)); }

void od_ocr_show(OdOcr *o) {
  if (!o || od_quiet) return;
  GtkWidget *top = gtk_widget_get_toplevel(pv_canvas(o->pv)), *v;
  if (o->work || o->save) { od_toast(top, _("Распознавание уже идёт")); return; }
  od_css_add("dialog.od-dialog .od-ocr-cmd { background: #000; border: 1px solid #262626; border-radius: 7px; padding: 8px 10px; font-family: monospace; }"
             "dialog.od-dialog .od-ocr-langs flowboxchild { padding: 0; background: transparent; border: 0; }"
             "dialog.od-dialog .od-ocr-langs button { border: 1px solid #262626; border-radius: 999px; padding: 4px 12px; background: transparent; color: #b4b4b4; }"
             "dialog.od-dialog .od-ocr-langs button:checked { background: #fff; color: #000; border-color: #fff; }");
  g_free(o->program);
  o->program = g_find_program_in_path("tesseract");
  char **langs = o->program ? installed(o->program, &o->osd) : NULL;
  GPtrArray *want = wanted();
  const char *body = _("Docs прочитает скан прямо на этом компьютере, в интернет ничего не уходит.");
  if (!langs || !*langs) {
    const char *labels[] = {_("Понятно")};
    GtkWidget *d = od_dialog_open(top, _("Распознать текст"), body, &v, labels, 1);
    od_dialog_figure(v, OD_FIG_LENS);
    gtk_box_pack_start(GTK_BOX(v), words(o->program ? _("Программа Tesseract есть, но к ней не поставлено ни одного языка.") : _("Читать сканы умеет бесплатная программа Tesseract. На этом компьютере её пока нет."), NULL), FALSE, FALSE, 4);
    hint(v, want->len ? want->pdata[0] : NULL);
    gtk_widget_show_all(d);
    pdf_dialog_run(d);
    gtk_widget_destroy(d);
    g_strfreev(langs);
    g_ptr_array_unref(want);
    return;
  }
  Ask a = {o, NULL, NULL, g_ptr_array_new(), 0};
  const char *labels[] = {_("Распознать"), _("Отмена")};
  a.dialog = od_dialog_open(top, _("Распознать текст"), body, &v, labels, 2);
  od_dialog_figure(v, OD_FIG_LENS);
  int n = g_strv_length(langs);
  qsort(langs, n, sizeof(char *), by_tongue);
  char *kept = od_setting_string("ocr_langs", NULL);
  char **use = kept ? g_strsplit(kept, "+", -1) : NULL;
  for (int i = 0; use && use[i]; i++) for (int k = 0; k < n; k++) if (!strcmp(use[i], langs[k])) g_ptr_array_add(a.on, langs[k]);
  if (!a.on->len) {
    for (guint i = 0; i < want->len; i++) for (int k = 0; k < n; k++) if (!strcmp(want->pdata[i], langs[k])) g_ptr_array_add(a.on, langs[k]);
    for (int k = 0; k < n; k++) if (!strcmp(langs[k], "eng") && !g_ptr_array_find(a.on, langs[k], NULL)) g_ptr_array_add(a.on, langs[k]);
    if (!a.on->len) g_ptr_array_add(a.on, langs[0]);
  }
  g_strfreev(use);
  g_free(kept);
  gtk_box_pack_start(GTK_BOX(v), words(_("Языки в документе"), "od-set-name"), FALSE, FALSE, 4);
  a.flow = gtk_flow_box_new();
  gtk_style_context_add_class(gtk_widget_get_style_context(a.flow), "od-ocr-langs");
  gtk_flow_box_set_selection_mode(GTK_FLOW_BOX(a.flow), GTK_SELECTION_NONE);
  gtk_flow_box_set_homogeneous(GTK_FLOW_BOX(a.flow), FALSE);
  gtk_flow_box_set_column_spacing(GTK_FLOW_BOX(a.flow), 6);
  gtk_flow_box_set_row_spacing(GTK_FLOW_BOX(a.flow), 6);
  gtk_flow_box_set_max_children_per_line(GTK_FLOW_BOX(a.flow), 6);
  gtk_widget_set_valign(a.flow, GTK_ALIGN_START);
  gtk_flow_box_set_min_children_per_line(GTK_FLOW_BOX(a.flow), MIN(n, 3));
  for (int k = 0; k < n; k++) {
    GtkWidget *b = gtk_toggle_button_new_with_label(tongue_name(langs[k]));
    g_object_set_data(G_OBJECT(b), "od-code", langs[k]);
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), g_ptr_array_find(a.on, langs[k], NULL));
    g_signal_connect(b, "toggled", G_CALLBACK(lang_toggled), &a);
    gtk_container_add(GTK_CONTAINER(a.flow), b);
    gtk_widget_set_can_focus(gtk_widget_get_parent(b), FALSE);
  }
  GtkWidget *sc = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sc), TRUE);
  gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sc), 34);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sc), 190);
  gtk_container_add(GTK_CONTAINER(sc), a.flow);
  gtk_box_pack_start(GTK_BOX(v), sc, FALSE, FALSE, 2);
  for (guint i = 0; i < want->len; i++) {
    if (g_strv_contains((const char *const *)langs, want->pdata[i])) continue;
    char *t = g_strdup_printf(_("Язык «%s» к программе Tesseract ещё не поставлен."), tongue_name(want->pdata[i]));
    gtk_box_pack_start(GTK_BOX(v), words(t, "od-dialog-body"), FALSE, FALSE, 4);
    hint(v, want->pdata[i]);
    g_free(t);
    break;
  }
  if (o->src->n > 1) {
    const char *which[] = {_("Все страницы"), _("Только эта")};
    GtkWidget *seg = od_segment_new(which, 2, 0, which_pages, &a);
    gtk_widget_set_halign(seg, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(v), seg, FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(v), words(_("Страницы, где текст уже есть, останутся как были."), "od-dialog-body"), FALSE, FALSE, 0);
  }
  gtk_widget_show_all(a.dialog);
  int r = pdf_dialog_run(a.dialog);
  gtk_widget_destroy(a.dialog);
  if (r == 0 && a.on->len) {
    g_ptr_array_add(a.on, NULL);
    char *l = g_strjoinv("+", (char **)a.on->pdata);
    od_setting_set_string("ocr_langs", l);
    start(o, l, a.only ? pv_doc(o->pv)->ops->get_page(pv_doc(o->pv)) : -1);
    g_free(l);
  }
  g_ptr_array_unref(a.on);
  g_ptr_array_unref(want);
  g_strfreev(langs);
}

static void show_clicked(GtkWidget *b, OdOcr *o) { pv_note_drop(o->pv, OWNER); od_ocr_show(o); }

static void offer(OdOcr *o, const char *text) {
  GtkWidget *b = pv_note(o->pv, OWNER, "scan", text);
  note_button(b, _("Распознать текст"), G_CALLBACK(show_clicked), o);
  note_button(b, NULL, G_CALLBACK(close_note), o);
}

static gboolean first_time(const char *path) {
  char *dir = g_build_filename(g_get_user_cache_dir(), "docs", NULL), *file = g_build_filename(dir, "scans", NULL), *text = NULL;
  char *salted = g_strdup_printf("%s\n%s", g_get_user_name(), path), *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, salted, -1);
  hash[24] = 0;
  g_file_get_contents(file, &text, NULL, NULL);
  gboolean known = text && strstr(text, hash);
  if (!known) {
    const char *tail = text && strlen(text) > 25 * 400 ? text + strlen(text) - 25 * 400 : text ? text : "";
    char *now = g_strdup_printf("%s%s\n", tail, hash);
    g_mkdir_with_parents(dir, 0700);
    g_file_set_contents_full(file, now, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, NULL);
    g_free(now);
  }
  g_free(dir); g_free(file); g_free(text); g_free(salted); g_free(hash);
  return !known;
}

static gboolean probe_poll(gpointer data) {
  OdOcr *o = data;
  if (!o->probe) {
    o->probe = g_thread_new("od-scan", probe_thread, o);
    o->start_id = g_timeout_add(200, probe_poll, o);
    return G_SOURCE_REMOVE;
  }
  int r = g_atomic_int_get(&o->probed);
  if (!r) return G_SOURCE_CONTINUE;
  o->start_id = 0;
  g_thread_join(g_steal_pointer(&o->probe));
  char *program = r == 1 && !pv_note_shown(o->pv, NULL) ? g_find_program_in_path("tesseract") : NULL;
  if (program && !o->work && first_time(pv_doc(o->pv)->path)) offer(o, _("Похоже, это скан: текст в нём пока не выделить и не найти"));
  g_free(program);
  return G_SOURCE_REMOVE;
}

OdOcr *od_ocr_new(PageView *pv) {
  OdOcr *o = g_new0(OdOcr, 1);
  o->pv = pv;
  o->src = pv_src(pv);
  o->stop = g_cancellable_new();
  o->ready = g_ptr_array_new_with_free_func(read_free);
  g_mutex_init(&o->lock);
  if (!od_quiet && !o->src->scan && !o->src->reflowable) o->start_id = g_timeout_add(900, probe_poll, o);
  return o;
}

void od_ocr_searched(OdOcr *o) {
  if (!o || o->work || o->save || o->poll_id || o->offered || od_quiet || o->src->reflowable || pv_note_shown(o->pv, OWNER)) return;
  int page = pv_doc(o->pv)->ops->get_page(pv_doc(o->pv));
  if (letters(o->src, page) >= ENOUGH || !inked(o->src, page)) return;
  o->offered = TRUE;
  offer(o, _("На этой странице нет текста, только картинка: искать в ней пока негде"));
}

void od_ocr_free(OdOcr *o) {
  if (!o) return;
  g_cancellable_cancel(o->stop);
  if (o->start_id) g_source_remove(o->start_id);
  if (o->poll_id) g_source_remove(o->poll_id);
  if (o->probe) g_thread_join(o->probe);
  if (o->work) g_thread_join(o->work);
  if (o->save) g_thread_join(o->save);
  g_ptr_array_unref(o->ready);
  g_object_unref(o->stop);
  g_mutex_clear(&o->lock);
  g_clear_error(&o->error);
  g_free(o->program); g_free(o->langs); g_free(o->pages); g_free(o->nums); g_free(o->save_path);
  g_free(o);
}
