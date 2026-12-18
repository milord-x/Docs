#pragma once
#include <glib.h>

typedef enum { OD_LANG_EN, OD_LANG_RU, OD_LANG_KK, OD_LANG_UK, OD_LANG_UZ, OD_LANG_TR, OD_LANG_DE, OD_LANG_FR, OD_LANG_ES, OD_LANG_PT,
               OD_LANG_IT, OD_LANG_PL, OD_LANG_ZH, OD_LANG_JA, OD_LANG_KO, OD_LANG_N } OdLang;
typedef struct {
  const char *code, *name, *english;
  char decimal; const char *thousands;
  int date;
  const char *currency; gboolean before;
  int plural;
} OdLangInfo;
const OdLangInfo *od_lang_info(OdLang lang);
OdLang      od_lang_of_system(void);

OdLang      od_lang(void);
gboolean    od_lang_auto(void);
void        od_lang_set(int lang);
const char *od_calendar_name(const char *kind, int i);
void        od_lang_apply_gtk(void);
const char *od_tr(const char *ru) G_GNUC_FORMAT(1);
const char *od_plural(long n, const char *ru1, const char *ru2, const char *ru5, const char *en1, const char *en2);

char        od_decimal_point(void);
const char *od_thousands_sep(void);
char       *od_format_clock(GDateTime *d);
char       *od_format_date(gint64 unix_time, gboolean with_time);

#define _(s)  od_tr(s)
#define N_(s) s

char    *od_setting_string(const char *key, const char *fallback);
void     od_setting_set_string(const char *key, const char *value);
gboolean od_setting_bool(const char *key, gboolean fallback);
void     od_setting_set_bool(const char *key, gboolean value);
int      od_setting_int(const char *key, int fallback);
void     od_setting_set_int(const char *key, int value);
