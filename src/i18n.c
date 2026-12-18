#include "i18n.h"
#include <gio/gio.h>
#include <string.h>

static GKeyFile *conf;

static char *conf_path(void) { return g_build_filename(g_get_user_config_dir(), "docs", "settings.ini", NULL); }

static GKeyFile *settings(void) {
  if (!conf) {
    conf = g_key_file_new();
    char *p = conf_path();
    g_key_file_load_from_file(conf, p, G_KEY_FILE_KEEP_COMMENTS, NULL);
    g_free(p);
  }
  return conf;
}

static void settings_save(void) {
  char *p = conf_path(), *dir = g_path_get_dirname(p);
  g_mkdir_with_parents(dir, 0700);
  g_key_file_save_to_file(settings(), p, NULL);
  g_free(p); g_free(dir);
}

char *od_setting_string(const char *key, const char *fallback) {
  char *v = g_key_file_get_string(settings(), "docs", key, NULL);
  return v ? v : g_strdup(fallback);
}
void od_setting_set_string(const char *key, const char *v) { g_key_file_set_string(settings(), "docs", key, v); settings_save(); }

gboolean od_setting_bool(const char *key, gboolean fallback) {
  GError *e = NULL;
  gboolean v = g_key_file_get_boolean(settings(), "docs", key, &e);
  if (e) { g_error_free(e); return fallback; }
  return v;
}
void od_setting_set_bool(const char *key, gboolean v) { g_key_file_set_boolean(settings(), "docs", key, v); settings_save(); }

int od_setting_int(const char *key, int fallback) {
  GError *e = NULL;
  int v = g_key_file_get_integer(settings(), "docs", key, &e);
  if (e) { g_error_free(e); return fallback; }
  return v;
}
void od_setting_set_int(const char *key, int v) { g_key_file_set_integer(settings(), "docs", key, v); settings_save(); }

#define NB "\xc2\xa0"
enum { ONE_OTHER, SLAVIC, POLISH, SAME, FRENCH };
static const OdLangInfo table[OD_LANG_N] = {
  [OD_LANG_EN] = {"en", "English", "English", '.', ",", 2, "$", TRUE, ONE_OTHER},
  [OD_LANG_RU] = {"ru", "Русский", "Russian", ',', NB, 1, "₽", FALSE, SLAVIC},
  [OD_LANG_KK] = {"kk", "Қазақша", "Kazakh", ',', NB, 1, "₸", FALSE, SAME},
  [OD_LANG_UK] = {"uk", "Українська", "Ukrainian", ',', NB, 1, "₴", FALSE, SLAVIC},
  [OD_LANG_UZ] = {"uz", "Oʻzbekcha", "Uzbek", ',', NB, 1, "soʻm", FALSE, SAME},
  [OD_LANG_TR] = {"tr", "Türkçe", "Turkish", ',', ".", 1, "₺", TRUE, SAME},
  [OD_LANG_DE] = {"de", "Deutsch", "German", ',', ".", 1, "€", FALSE, ONE_OTHER},
  [OD_LANG_FR] = {"fr", "Français", "French", ',', NB, 4, "€", FALSE, FRENCH},
  [OD_LANG_ES] = {"es", "Español", "Spanish", ',', ".", 4, "€", FALSE, ONE_OTHER},
  [OD_LANG_PT] = {"pt", "Português", "Brazilian Portuguese", ',', ".", 4, "R$", TRUE, FRENCH},
  [OD_LANG_IT] = {"it", "Italiano", "Italian", ',', ".", 4, "€", FALSE, ONE_OTHER},
  [OD_LANG_PL] = {"pl", "Polski", "Polish", ',', NB, 1, "zł", FALSE, POLISH},
  [OD_LANG_ZH] = {"zh", "简体中文", "Simplified Chinese", '.', ",", 5, "¥", TRUE, SAME},
  [OD_LANG_JA] = {"ja", "日本語", "Japanese", '.', ",", 5, "¥", TRUE, SAME},
  [OD_LANG_KO] = {"ko", "한국어", "Korean", '.', ",", 3, "₩", TRUE, SAME},
};

static int lang = -1;

const OdLangInfo *od_lang_info(OdLang l) { return &table[l < OD_LANG_N ? l : OD_LANG_EN]; }

static int find(const char *tag) {
  if (g_str_has_prefix(tag, "zh_TW") || g_str_has_prefix(tag, "zh_HK") || g_str_has_prefix(tag, "zh-Hant")) return -1;
  for (int i = 0; i < OD_LANG_N; i++) if (g_str_has_prefix(tag, table[i].code) && !g_ascii_isalpha(tag[2])) return i;
  return -1;
}

OdLang od_lang_of_system(void) {
  static int found = -1;
  if (found < 0) {
    found = OD_LANG_EN;
    for (const char *const *t = g_get_language_names(); *t; t++) { int i = find(*t); if (i >= 0) { found = i; break; } }
  }
  return found;
}

gboolean od_lang_auto(void) { char *v = od_setting_string("language", ""); gboolean r = find(v) < 0; g_free(v); return r; }

OdLang od_lang(void) {
  if (lang < 0) {
    OdLang system = od_lang_of_system();
    char *v = g_strdup(g_getenv("OD_LANG"));
    if (!v) v = od_setting_string("language", "");
    lang = find(v);
    if (lang < 0) lang = system;
    g_free(v);
  }
  return lang;
}

void od_lang_apply_gtk(void) {
  extern int _nl_msg_cat_cntr;
  const char *c = table[od_lang()].code;
  g_setenv("LANGUAGE", !strcmp(c, "zh") ? "zh_CN" : !strcmp(c, "pt") ? "pt_BR:pt" : c, TRUE);
  g_setenv("PANGO_LANGUAGE", !strcmp(c, "zh") ? "zh-cn" : c, TRUE);
  _nl_msg_cat_cntr++;
}

void od_lang_set(int l) {
  lang = l < 0 ? od_lang_of_system() : l;
  od_lang_apply_gtk();
  od_setting_set_string("language", l < 0 ? "" : table[l].code);
}

static void load_file(GHashTable *to, const char *path) {
  GBytes *b = g_resources_lookup_data(path, 0, NULL);
  if (!b) return;
  char *text = g_strndup(g_bytes_get_data(b, NULL), g_bytes_get_size(b)), **lines = g_strsplit(text, "\n", -1);
  for (char **l = lines; *l; l++) {
    char *tab = strchr(*l, '\t');
    if (!tab || **l == '#' || !tab[1]) continue;
    *tab = 0;
    g_hash_table_insert(to, g_strcompress(*l), g_strcompress(tab + 1));
  }
  g_strfreev(lines);
  g_free(text);
  g_bytes_unref(b);
}

static GHashTable *texts(OdLang l) {
  static GHashTable *all[OD_LANG_N];
  static GMutex lock;
  GHashTable *t = g_atomic_pointer_get(&all[l]);
  if (t) return t;
  g_mutex_lock(&lock);
  if (!(t = all[l])) {
    t = g_hash_table_new(g_str_hash, g_str_equal);
    if (l == OD_LANG_EN) {
      char **files = g_resources_enumerate_children("/docs/i18n", 0, NULL);
      for (char **f = files; f && *f; f++) { char *path = g_strconcat("/docs/i18n/", *f, NULL); load_file(t, path); g_free(path); }
      g_strfreev(files);
    } else { char *path = g_strdup_printf("/docs/i18n/lang/%s.tsv", table[l].code); load_file(t, path); g_free(path); }
    g_atomic_pointer_set(&all[l], t);
  }
  g_mutex_unlock(&lock);
  return t;
}

const char *od_tr(const char *ru) {
  OdLang l = od_lang();
  if (!ru || l == OD_LANG_RU) return ru;
  const char *t = g_hash_table_lookup(texts(l), ru);
  if (!t && l != OD_LANG_EN) t = g_hash_table_lookup(texts(OD_LANG_EN), ru);
  return t ? t : ru;
}

static const char *part(const char *t, int i) {
  const char *end;
  while (i > 0 && (end = strchr(t, '|'))) { t = end + 1; i--; }
  end = strchr(t, '|');
  if (!end) return t;
  char *s = g_strndup(t, end - t);
  const char *r = g_intern_string(s);
  g_free(s);
  return r;
}

const char *od_plural(long n, const char *ru1, const char *ru2, const char *ru5, const char *en1, const char *en2) {
  if (n < 0) n = -n;
  OdLang l = od_lang();
  if (l == OD_LANG_EN) return n == 1 ? en1 : en2;
  long d = n % 10, h = n % 100;
  gboolean few = d >= 2 && d <= 4 && (h < 12 || h > 14);
  int form = 0;
  switch (table[l].plural) {
  case ONE_OTHER: form = n != 1; break;
  case SLAVIC: form = d == 1 && h != 11 ? 0 : few ? 1 : 2; break;
  case POLISH: form = n == 1 ? 0 : few ? 1 : 2; break;
  case FRENCH: form = n > 1; break;
  default: break;
  }
  if (l == OD_LANG_RU) return form == 0 ? ru1 : form == 1 ? ru2 : ru5;
  char *key = g_strconcat("+", ru1, NULL);
  const char *t = g_hash_table_lookup(texts(l), key);
  g_free(key);
  return t ? part(t, form) : n == 1 ? en1 : en2;
}

const char *od_calendar_name(const char *kind, int i) {
  static const char *const ours[][3] = {
    {"months", "January|February|March|April|May|June|July|August|September|October|November|December", "Январь|Февраль|Март|Апрель|Май|Июнь|Июль|Август|Сентябрь|Октябрь|Ноябрь|Декабрь"},
    {"months-of", "January|February|March|April|May|June|July|August|September|October|November|December", "января|февраля|марта|апреля|мая|июня|июля|августа|сентября|октября|ноября|декабря"},
    {"mon", "Jan|Feb|Mar|Apr|May|Jun|Jul|Aug|Sep|Oct|Nov|Dec", "янв|фев|мар|апр|мая|июн|июл|авг|сен|окт|ноя|дек"},
    {"days", "Sunday|Monday|Tuesday|Wednesday|Thursday|Friday|Saturday", "воскресенье|понедельник|вторник|среда|четверг|пятница|суббота"},
    {"day", "Sun|Mon|Tue|Wed|Thu|Fri|Sat", "Вс|Пн|Вт|Ср|Чт|Пт|Сб"}};
  OdLang l = od_lang();
  char *key = g_strconcat("@", kind, NULL);
  const char *t = l > OD_LANG_RU ? g_hash_table_lookup(texts(l), key) : NULL;
  g_free(key);
  for (guint k = 0; k < G_N_ELEMENTS(ours) && !t; k++) if (!strcmp(ours[k][0], kind)) t = ours[k][l == OD_LANG_RU ? 2 : 1];
  return t ? part(t, i) : "";
}

char od_decimal_point(void) { return table[od_lang()].decimal; }
const char *od_thousands_sep(void) { return table[od_lang()].thousands; }

char *od_format_clock(GDateTime *d) {
  int h = g_date_time_get_hour(d), m = g_date_time_get_minute(d);
  return od_setting_int("clock12", 0) ? g_strdup_printf("%d:%02d %s", (h + 11) % 12 + 1, m, h < 12 ? "AM" : "PM") : g_strdup_printf("%02d:%02d", h, m);
}

char *od_format_date(gint64 t, gboolean with_time) {
  GDateTime *d = g_date_time_new_from_unix_local(t);
  if (!d) return g_strdup("");
  int y, m, dd, kind = od_setting_int("date_format", 0);
  g_date_time_get_ymd(d, &y, &m, &dd);
  char *clock = with_time ? od_format_clock(d) : NULL, *day;
  const char *gap = " ";
  if (!kind) kind = od_lang() == OD_LANG_EN ? 9 : table[od_lang()].date;
  switch (kind) {
  case 1: day = g_strdup_printf("%02d.%02d.%04d", dd, m, y); break;
  case 2: day = g_strdup_printf("%02d/%02d/%04d", m, dd, y); break;
  case 3: day = g_strdup_printf("%04d-%02d-%02d", y, m, dd); break;
  case 4: day = g_strdup_printf("%02d/%02d/%04d", dd, m, y); break;
  case 5: day = g_strdup_printf("%04d/%02d/%02d", y, m, dd); break;
  default: day = g_strdup_printf("%s %d, %d", od_calendar_name("mon", m - 1), dd, y); gap = ", ";
  }
  char *r = clock ? g_strconcat(day, gap, clock, NULL) : g_strdup(day);
  g_free(clock); g_free(day);
  g_date_time_unref(d);
  return r;
}
