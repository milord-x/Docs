#include "platform/platform.h"
#include "spell.h"
#include "i18n.h"
#include "ui.h"
#include <enchant.h>
#include <fontconfig/fontconfig.h>
#include <math.h>
#include <string.h>

typedef struct { char *tag; EnchantDict *dict; FcCharSet *letters; } Lang;
static EnchantBroker *broker;
static GPtrArray *installed;
static GPtrArray *langs;
static GHashTable *known;
static guint age = 1;
static char *state;

void od_spell_start(void) {
  char *was = g_strdup(g_getenv("XDG_DATA_DIRS")), *exe = od_self_exe(), *bin = exe ? g_path_get_dirname(exe) : NULL;
  char *own = bin ? g_build_filename(bin, "..", "share", "docs", NULL) : NULL;
#ifdef __APPLE__
  if (bin && !g_file_test(own, G_FILE_TEST_IS_DIR)) { g_free(own); own = g_build_filename(bin, "..", "Resources", "share", "docs", NULL); }
#endif
  const char *dir = own && g_file_test(own, G_FILE_TEST_IS_DIR) ? own : OD_DATA_DIR;
#ifdef G_OS_WIN32
  char *share = bin ? g_build_filename(bin, "..", "share", NULL) : g_strdup(dir);
  char *all = g_strdup_printf("%s;%s", share, dir);
  g_free(share);
#else
  char *all = g_strdup_printf("%s:%s", was && *was ? was : "/usr/local/share:/usr/share", dir);
#endif
  g_setenv("XDG_DATA_DIRS", all, TRUE);
  g_get_system_data_dirs();
#ifdef __APPLE__
  char *res = bin ? g_build_filename(bin, "..", "Resources", NULL) : NULL;
  if (res && g_str_has_suffix(bin, "/Contents/MacOS") && g_file_test(res, G_FILE_TEST_IS_DIR)) enchant_set_prefix_dir(res);
  g_free(res);
#endif
  if (was) g_setenv("XDG_DATA_DIRS", was, TRUE); else g_unsetenv("XDG_DATA_DIRS");
  g_free(was); g_free(exe); g_free(bin); g_free(own); g_free(all);
}

static void lang_free(gpointer p) { Lang *l = p; enchant_broker_free_dict(broker, l->dict); g_free(l->tag); g_free(l); }
static void list_dict(const char *tag, const char *name, const char *desc, const char *file, void *data) { if (!strchr(tag, '-')) g_ptr_array_add(data, g_strdup(tag)); }
static void hush(const char *domain, GLogLevelFlags level, const char *text, gpointer data) {}
static int by_name(gconstpointer a, gconstpointer b) { return strcmp(*(char **)a, *(char **)b); }

const char *const *od_spell_installed(void) {
  if (!broker) {
    guint quiet = g_log_set_handler("libenchant", G_LOG_LEVEL_WARNING, hush, NULL);
    broker = enchant_broker_init();
    known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    installed = g_ptr_array_new_with_free_func(g_free);
    enchant_broker_list_dicts(broker, list_dict, installed);
    g_log_remove_handler("libenchant", quiet);
    g_ptr_array_sort(installed, by_name);
    g_ptr_array_add(installed, NULL);
  }
  return (const char *const *)installed->pdata;
}

static char *language(const char *tag) { return g_strndup(tag, strcspn(tag, "_.@")); }

static const char *best(const char *want) {
  const char *const *t = od_spell_installed(), *found = NULL;
  char *lang = language(want), *full = g_strndup(want, strcspn(want, ".@"));
  int top = 0;
  for (; *t; t++) {
    char *l = language(*t), *up = g_ascii_strup(l, -1), *home = g_strdup_printf("%s_%s", l, !strcmp(l, "en") ? "US" : up);
    int q = strcmp(l, lang) ? 0 : !strcmp(*t, full) ? 4 : !strcmp(*t, home) ? 3 : !strcmp(*t, l) ? 2 : 1;
    if (q > top) { top = q; found = *t; }
    g_free(l); g_free(up); g_free(home);
  }
  g_free(lang); g_free(full);
  return found;
}

char **od_spell_chosen(void) {
  char *set = od_setting_string("spell_languages", "");
  GPtrArray *out = g_ptr_array_new();
  char **want = *set ? g_strsplit(set, ";", -1) : NULL;
  const char *const *t = od_spell_installed();
  if (want) { for (char **w = want; *w; w++) if (g_strv_contains(t, *w)) g_ptr_array_add(out, g_strdup(*w)); }
  else {
    GPtrArray *ask = g_ptr_array_new();
    for (const char *const *l = g_get_language_names(); *l; l++) if (strcmp(*l, "C")) g_ptr_array_add(ask, (gpointer)*l);
    g_ptr_array_add(ask, (gpointer)od_lang_info(od_lang())->code);
    g_ptr_array_add(ask, "en");
    for (guint i = 0; i < ask->len; i++) {
      const char *d = best(ask->pdata[i]);
      char *l = d ? language(d) : NULL;
      gboolean had = !d;
      for (guint j = 0; j < out->len && !had; j++) { char *o = language(out->pdata[j]); had = !strcmp(o, l); g_free(o); }
      if (!had) g_ptr_array_add(out, g_strdup(d));
      g_free(l);
    }
    g_ptr_array_unref(ask);
  }
  g_strfreev(want);
  g_free(set);
  g_ptr_array_add(out, NULL);
  return (char **)g_ptr_array_free(out, FALSE);
}

gboolean od_spell_on(void) {
  char *set = od_setting_string("spell_languages", ""), *now = g_strdup_printf("%d%d%s", od_setting_bool("spell", TRUE), od_lang(), set);
  g_free(set);
  if (g_strcmp0(now, state)) {
    g_free(state);
    state = g_strdup(now);
    age++;
    if (langs) g_ptr_array_unref(langs);
    langs = g_ptr_array_new_with_free_func(lang_free);
    if (*now == '1') {
      char **tags = od_spell_chosen();
      for (char **t = tags; *t; t++) {
        EnchantDict *d = enchant_broker_request_dict(broker, *t);
        if (!d) continue;
        Lang *l = g_new0(Lang, 1);
        l->tag = g_strdup(*t);
        l->dict = d;
        char *fc = language(*t);
        l->letters = (FcCharSet *)FcLangGetCharSet((const FcChar8 *)fc);
        g_free(fc);
        g_ptr_array_add(langs, l);
      }
      g_strfreev(tags);
      g_hash_table_remove_all(known);
    }
  }
  g_free(now);
  return langs->len > 0;
}

guint od_spell_age(void) { od_spell_on(); return age; }

static gboolean small(gunichar c) { return c == '\'' || c == 0x2019 || c == '-' || c == 0xad || g_unichar_ismark(c); }

static gboolean is_word(const char *w, gsize len) {
  GUnicodeScript script = G_UNICODE_SCRIPT_INVALID_CODE;
  int letters = 0, upper = 0, inside = 0;
  for (const char *p = w; p < w + len; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (small(c)) continue;
    if (!g_unichar_isalpha(c)) return FALSE;
    GUnicodeScript s = g_unichar_get_script(c);
    if (s == G_UNICODE_SCRIPT_HAN || s == G_UNICODE_SCRIPT_HIRAGANA || s == G_UNICODE_SCRIPT_KATAKANA || s == G_UNICODE_SCRIPT_THAI || s == G_UNICODE_SCRIPT_LAO || s == G_UNICODE_SCRIPT_KHMER || s == G_UNICODE_SCRIPT_MYANMAR) return FALSE;
    if (script != G_UNICODE_SCRIPT_INVALID_CODE && s != script) return FALSE;
    script = s;
    letters++;
    if (g_unichar_isupper(c)) { if (letters > 1 && p > w && !small(g_utf8_get_char(g_utf8_prev_char(p)))) inside++; upper++; }
  }
  return letters > 1 && upper < letters && !inside;
}

static gboolean fits(const Lang *l, const char *w) {
  for (const char *p = w; l->letters && *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (!small(c) && !FcCharSetHasChar(l->letters, c) && !FcCharSetHasChar(l->letters, g_unichar_tolower(c))) return FALSE;
  }
  return TRUE;
}

static char *plain(const char *w, gsize len) {
  GString *s = g_string_sized_new(len + 1);
  for (const char *p = w; p < w + len; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (c == 0xad || c == 0x301) continue;
    g_string_append_unichar(s, c == 0x2019 ? '\'' : c);
  }
  char *n = g_utf8_normalize(s->str, -1, G_NORMALIZE_NFC);
  g_string_free(s, TRUE);
  return n;
}

static int look_up(const char *w) {
  int r = -1;
  for (guint i = 0; i < langs->len; i++) {
    Lang *l = langs->pdata[i];
    if (!fits(l, w)) continue;
    if (enchant_dict_check(l->dict, w, strlen(w)) == 0) return 1;
    r = 0;
  }
  return r;
}

gboolean od_spell_ok(const char *word, gssize len) {
  if (!od_spell_on()) return TRUE;
  if (len < 0) len = strlen(word);
  if (len > 120 || !g_utf8_validate(word, len, NULL) || !is_word(word, len)) return TRUE;
  char *w = plain(word, len);
  gpointer was = w ? g_hash_table_lookup(known, w) : GINT_TO_POINTER(1);
  if (was) { g_free(w); return was == GINT_TO_POINTER(1); }
  gboolean ok = look_up(w) != 0;
  if (!ok && strchr(w, '-')) {
    char **part = g_strsplit(w, "-", -1);
    ok = TRUE;
    for (char **p = part; *p && ok; p++) if (g_utf8_strlen(*p, -1) > 1) ok = look_up(*p) != 0;
    g_strfreev(part);
  }
  if (g_hash_table_size(known) > 60000) g_hash_table_remove_all(known);
  g_hash_table_insert(known, w, GINT_TO_POINTER(ok ? 1 : 2));
  return ok;
}

static gboolean joins(const char *p, const char *end) {
  gunichar c = g_utf8_get_char(p);
  if (c == 0xad || g_unichar_ismark(c)) return TRUE;
  if (c != '\'' && c != 0x2019 && c != '-') return FALSE;
  const char *n = g_utf8_next_char(p);
  return n < end && g_unichar_isalpha(g_utf8_get_char(n));
}

static gboolean other_language(const char *p, const char *end) {
  int words = 0, odd = 0;
  while (p < end) {
    while (p < end && !g_unichar_isalpha(g_utf8_get_char(p))) p = g_utf8_next_char(p);
    gboolean strange = FALSE;
    int n = 0;
    for (; p < end && g_unichar_isalpha(g_utf8_get_char(p)); p = g_utf8_next_char(p), n++) {
      gunichar c = g_utf8_get_char(p), low = g_unichar_tolower(c);
      gboolean has = strange;
      for (guint i = 0; i < langs->len && !has; i++) { FcCharSet *l = ((Lang *)langs->pdata[i])->letters; has = !l || FcCharSetHasChar(l, c) || FcCharSetHasChar(l, low); }
      if (!has) strange = TRUE;
    }
    if (n > 1) { words++; odd += strange; }
  }
  return odd >= 2 && odd * 6 >= words;
}

void od_spell_each(const char *text, gssize len, OdSpellFunc found, gpointer data) {
  if (!od_spell_on() || !text) return;
  const char *end = text + (len < 0 ? (gssize)strlen(text) : len), *p = text;
  if (!g_utf8_validate(text, end - text, NULL)) return;
  GArray *bad = g_array_new(FALSE, FALSE, sizeof(int));
  while (p < end) {
    while (p < end && g_unichar_isspace(g_utf8_get_char(p))) p = g_utf8_next_char(p);
    const char *run = p, *stop = p;
    gboolean skip = FALSE;
    for (; stop < end && !g_unichar_isspace(g_utf8_get_char(stop)); stop = g_utf8_next_char(stop)) {
      gunichar c = g_utf8_get_char(stop);
      if (c == '@' || c == '\\' || c == '_' || (c == ':' && stop + 2 < end && stop[1] == '/' && stop[2] == '/')) skip = TRUE;
      if (c == '.' && stop > run && stop + 1 < end) {
        gunichar a = g_utf8_get_char(g_utf8_prev_char(stop)), b = g_utf8_get_char(stop + 1);
        if (g_unichar_isalnum(a) && g_unichar_isalnum(b) && b < 0x80) skip = TRUE;
      }
    }
    while (!skip && p < stop) {
      while (p < stop && !g_unichar_isalnum(g_utf8_get_char(p))) p = g_utf8_next_char(p);
      const char *w = p;
      while (p < stop && (g_unichar_isalnum(g_utf8_get_char(p)) || (p > w && joins(p, stop)))) p = g_utf8_next_char(p);
      if (p > w && !od_spell_ok(w, p - w)) { int at[2] = {w - text, p - text}; g_array_append_vals(bad, at, 2); }
    }
    p = stop;
  }
  if (bad->len && !other_language(text, end)) for (guint k = 0; k < bad->len; k += 2) found(g_array_index(bad, int, k), g_array_index(bad, int, k + 1), data);
  g_array_free(bad, TRUE);
}

void od_spell_wave(cairo_t *cr, double x, double y, double w, double scale) {
  double step = 2 * scale, top = y + 1.6 * scale;
  cairo_save(cr);
  cairo_set_source_rgb(cr, 1, .18, .25);
  cairo_set_line_width(cr, 1.1 * scale);
  cairo_new_path(cr);
  cairo_move_to(cr, x, top);
  for (int i = 1; i * step <= w + step / 2; i++) cairo_line_to(cr, x + MIN(w, i * step), top + (i & 1 ? 1.8 * scale : 0));
  cairo_stroke(cr);
  cairo_restore(cr);
}

typedef struct { char *word; OdSpellPick pick; gpointer data; GDestroyNotify free_data; } Menu;
static void menu_free(gpointer p) { Menu *m = p; if (m->free_data) m->free_data(m->data); g_free(m->word); g_free(m); }
static void chosen(GtkWidget *row, Menu *m) { char *w = g_strdup(g_object_get_data(G_OBJECT(row), "od-word")); m->pick(w, m->data); g_free(w); }
static void learned(Menu *m) { g_hash_table_remove_all(known); age++; m->pick(NULL, m->data); }
static EnchantDict *home_dict(const char *w) { for (guint i = 0; i < langs->len; i++) { Lang *l = langs->pdata[i]; if (fits(l, w)) return l->dict; } return NULL; }
static void learn(GtkWidget *row, Menu *m) { EnchantDict *d = home_dict(m->word); if (d) enchant_dict_add(d, m->word, strlen(m->word)); learned(m); }
static void ignore(GtkWidget *row, Menu *m) { EnchantDict *d = home_dict(m->word); if (d) enchant_dict_add_to_session(d, m->word, strlen(m->word)); learned(m); }

void od_spell_menu(GtkWidget *popover, const char *word, OdSpellPick pick, gpointer data, GDestroyNotify free_data) {
  Menu *m = g_new0(Menu, 1);
  m->word = plain(word, strlen(word));
  m->pick = pick; m->data = data; m->free_data = free_data;
  g_object_set_data_full(G_OBJECT(popover), "od-spell", m, menu_free);
  if (!od_spell_on() || !m->word || !is_word(m->word, strlen(m->word))) return;
  GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  int able = 0, shown = 0;
  for (guint i = 0; i < langs->len; i++) able += fits(langs->pdata[i], m->word);
  for (guint i = 0; i < langs->len && shown < 6; i++) {
    Lang *l = langs->pdata[i];
    if (!fits(l, m->word)) continue;
    size_t count = 0;
    char **s = enchant_dict_suggest(l->dict, m->word, strlen(m->word), &count);
    for (size_t j = 0; j < count && j < (able > 1 ? 3 : 6) && shown < 6; j++) {
      if (!g_hash_table_add(seen, g_strdup(s[j]))) continue;
      GtkWidget *row = od_menu_row_new("text-spellcheck", s[j], NULL);
      g_object_set_data_full(G_OBJECT(row), "od-word", g_strdup(s[j]), g_free);
      od_popover_add_row(popover, row, G_CALLBACK(chosen), m);
      shown++;
    }
    if (s) enchant_dict_free_string_list(l->dict, s);
  }
  g_hash_table_unref(seen);
  if (!shown) {
    GtkWidget *row = od_menu_row_new("text-spellcheck", _("Нет вариантов"), NULL);
    gtk_widget_set_sensitive(row, FALSE);
    od_popover_add_row(popover, row, NULL, NULL);
  }
  od_popover_add_separator(popover);
  od_popover_add_row(popover, od_menu_row_new("book-upload", _("Добавить в словарь"), NULL), G_CALLBACK(learn), m);
  od_popover_add_row(popover, od_menu_row_new("eye-off", _("Пропускать"), NULL), G_CALLBACK(ignore), m);
  od_popover_add_separator(popover);
}
