#include "edit.h"
#include "formula.h"
#include <math.h>
#include <string.h>

#define NAMES_MAX 12

static const char *const lists[][NAMES_MAX + 1] = {
  {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december"},
  {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"},
  {"monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"},
  {"mon", "tue", "wed", "thu", "fri", "sat", "sun"},
  {"январь", "февраль", "март", "апрель", "май", "июнь", "июль", "август", "сентябрь", "октябрь", "ноябрь", "декабрь"},
  {"янв", "фев", "мар", "апр", "май", "июн", "июл", "авг", "сен", "окт", "ноя", "дек"},
  {"января", "февраля", "марта", "апреля", "мая", "июня", "июля", "августа", "сентября", "октября", "ноября", "декабря"},
  {"понедельник", "вторник", "среда", "четверг", "пятница", "суббота", "воскресенье"},
  {"пн", "вт", "ср", "чт", "пт", "сб", "вс"},
};

static int list_len(int list) { int n = 0; while (lists[list][n]) n++; return n; }

static int list_find(int list, const char *text) {
  char *f = g_utf8_strdown(text, -1);
  int at = -1;
  for (int i = 0; lists[list][i] && at < 0; i++) if (!strcmp(lists[list][i], f)) at = i;
  g_free(f);
  return at;
}

static char *like_case(const char *word, const char *like) {
  gunichar a = g_utf8_get_char(like), b = *like ? g_utf8_get_char(g_utf8_next_char(like)) : 0;
  if (!g_unichar_isupper(a)) return g_strdup(word);
  if (g_unichar_isupper(b)) return g_utf8_strup(word, -1);
  char *first = g_utf8_substring(word, 0, 1), *up = g_utf8_strup(first, -1), *res = g_strconcat(up, g_utf8_next_char(word), NULL);
  g_free(first); g_free(up);
  return res;
}

static gboolean trailing_number(const char *s, gsize *prefix, double *num, int *digits) {
  gsize n = strlen(s), k = n;
  while (k > 0 && g_ascii_isdigit(s[k - 1])) k--;
  if (k == n || n - k > 15) return FALSE;
  *prefix = k;
  *digits = (int)(n - k);
  *num = g_ascii_strtod(s + k, NULL);
  return TRUE;
}

typedef enum { K_COPY, K_NUMBER, K_DATE, K_TIME, K_NAME, K_TEXT } Kind;

typedef struct {
  ShCell cell;
  gboolean present, hidden;
  char *f;
  int r, c;
  Kind kind;
  int run, pos;
} Src;

typedef struct {
  Kind kind;
  int n;
  double *v;
  double first, step;
  int months;
  gboolean eom;
  gboolean series;
  int list;
  const char *text;
  gsize prefix;
} Run;

static double tidy(double v) {
  char b[40];
  return g_ascii_strtod(g_ascii_formatd(b, sizeof b, "%.15g", v), NULL);
}

static int month_days(int y, int m) {
  static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m == 2 && ((y % 4 == 0 && y % 100) || y % 400 == 0) ? 29 : d[m - 1];
}

static double add_months(double day, int n, gboolean eom, gboolean d1904) {
  int y, m, d, hh, mm;
  double ss;
  sh_serial_to_ymd(day, d1904, &y, &m, &d, &hh, &mm, &ss);
  int t = y * 12 + m - 1 + n;
  if (t < 1900 * 12 || t >= 10000 * 12) return day;
  y = t / 12; m = t % 12 + 1;
  return sh_ymd_to_serial(y, m, eom ? month_days(y, m) : MIN(d, month_days(y, m)), d1904) + (day - floor(day));
}

static void find_months(Run *u, gboolean d1904) {
  int py = 0, pm = 0, day = 0, step = 0;
  gboolean same = TRUE, eom = TRUE;
  for (int i = 0; i < u->n; i++) {
    int y, m, d, hh, mm;
    double ss;
    sh_serial_to_ymd(u->v[i], d1904, &y, &m, &d, &hh, &mm, &ss);
    eom &= d == month_days(y, m);
    if (!i) day = d; else same &= d == day;
    if (i) {
      int k = (y - py) * 12 + m - pm;
      if (i == 1) step = k;
      else if (k != step) return;
    }
    py = y; pm = m;
  }
  if (!step || (!same && !eom)) return;
  u->months = step;
  u->eom = eom && !same;
}

static void run_plan(Run *u, gboolean forced, gboolean d1904) {
  u->first = u->v[0];
  u->series = TRUE;
  if (u->n == 1) {
    u->step = u->kind == K_TIME ? 1.0 / 24 : 1;
    u->series = u->kind != K_NUMBER || forced;
    return;
  }
  if (u->kind == K_DATE) { find_months(u, d1904); if (u->months) return; }
  gboolean even = TRUE;
  int len = u->kind == K_NAME ? list_len(u->list) : 0;
  u->step = u->v[1] - u->v[0];
  for (int i = 2; i < u->n; i++) {
    double d = u->v[i] - u->v[i - 1] - u->step;
    if (len) even &= fmod(d, len) == 0;
    else even &= fabs(d) <= 1e-9 * MAX(MAX(fabs(u->v[i]), fabs(u->v[i - 1])), 1e-3);
  }
  if (even) return;
  if (u->kind == K_NAME || u->kind == K_TEXT) { u->series = FALSE; return; }
  double sx = 0, sy = 0, sxx = 0, sxy = 0, n = u->n;
  for (int i = 0; i < u->n; i++) { sx += i; sy += u->v[i]; sxx += (double)i * i; sxy += i * u->v[i]; }
  u->step = (n * sxy - sx * sy) / (n * sxx - sx * sx);
  u->first = (sy - u->step * sx) / n;
}

static double run_value(const Run *u, long at, gboolean d1904) {
  if (u->months) return add_months(u->v[0], (int)CLAMP((double)at * u->months, -200000, 200000), u->eom, d1904);
  return tidy(u->first + u->step * at);
}

static int same_list(const char *text, int from) {
  for (int i = from; i < (int)G_N_ELEMENTS(lists); i++) if (list_find(i, text) >= 0) return i;
  return -1;
}

static GArray *plan(ShBook *b, GArray *src, gboolean copy, gboolean forced) {
  GArray *runs = g_array_new(FALSE, TRUE, sizeof(Run));
  int cur = -1;
  for (guint i = 0; i < src->len; i++) {
    Src *s = &g_array_index(src, Src, i);
    s->run = -1;
    if (s->hidden) continue;
    const char *code = sh_book_get_style(b, s->cell.style)->numfmt;
    double v = 0;
    gsize prefix = 0;
    int digits, list = -1;
    s->kind = K_COPY;
    if (copy || s->f || (s->cell.flags & SH_CELL_SPILL)) ;
    else if (s->cell.type == SH_NUM) {
      v = s->cell.v.num;
      s->kind = !sh_numfmt_is_date(code) ? K_NUMBER : v < 1 && v > 0 ? K_TIME : K_DATE;
    } else if (s->cell.type == SH_STR && !sh_rich(b, s->cell.v.str)) {
      if ((list = same_list(s->cell.v.str, 0)) >= 0) { s->kind = K_NAME; v = list_find(list, s->cell.v.str); }
      else if (trailing_number(s->cell.v.str, &prefix, &v, &digits)) s->kind = K_TEXT;
    }
    if (s->kind == K_COPY) { cur = -1; continue; }
    Run *u = cur >= 0 ? &g_array_index(runs, Run, cur) : NULL;
    gboolean joins = u && u->kind == s->kind;
    if (joins && s->kind == K_TEXT) joins = u->prefix == prefix && !strncmp(u->text, s->cell.v.str, prefix);
    if (joins && s->kind == K_NAME && u->list != list) {
      int at = list_find(u->list, s->cell.v.str), l2;
      if (at >= 0) v = at;
      else if ((l2 = same_list(u->text, u->list + 1)) >= 0 && u->n == 1 && (at = list_find(l2, s->cell.v.str)) >= 0) { u->list = l2; u->v[0] = list_find(l2, u->text); v = at; }
      else joins = FALSE;
    }
    if (!joins) {
      Run nu = {.kind = s->kind, .list = list, .prefix = prefix, .text = s->cell.type == SH_STR ? s->cell.v.str : NULL};
      g_array_append_val(runs, nu);
      cur = runs->len - 1;
      u = &g_array_index(runs, Run, cur);
      u->v = g_new(double, src->len);
    }
    s->run = cur;
    s->pos = u->n;
    u->v[u->n++] = v;
  }
  for (guint i = 0; i < runs->len; i++) run_plan(&g_array_index(runs, Run, i), forced, b->date1904);
  return runs;
}

static void put(ShHistory *h, ShSheet *sh, const Src *s, const Run *u, long block, int r, int c) {
  ShBook *b = sh_history_book(h);
  if (!s->present && !sh_cell(sh, r, c)) return;
  sh_undo_cell(h, sh, r, c);
  sh_cell_remove(sh, r, c);
  if (!s->present) { sh_edit_touched(h, sh, r, c); return; }
  ShCell *d = sh_cell_ensure(sh, r, c);
  *d = s->cell;
  d->col = c;
  d->flags = 0;
  if (s->f) {
    char *nf = sh_formula_offset(s->f, r - s->r, c - s->c);
    sh_set_formula(sh, r, c, nf);
    sh_cell(sh, r, c)->flags |= (s->cell.flags & (SH_CELL_DYN | SH_CELL_ARRAY)) ? SH_CELL_DYN : 0;
    g_free(nf);
  } else if (u && u->series) {
    double v = run_value(u, block * u->n + s->pos, b->date1904);
    if (u->kind == K_NAME) {
      int n = list_len(u->list), i = (int)fmod(v, n);
      char *t = like_case(lists[u->list][i < 0 ? i + n : i], s->cell.v.str);
      d->v.str = sh_intern(b, t);
      g_free(t);
    } else if (u->kind == K_TEXT) {
      gsize prefix = 0;
      double old;
      int digits = 1;
      trailing_number(s->cell.v.str, &prefix, &old, &digits);
      if (s->cell.v.str[prefix] != '0') digits = 1;
      char *t = g_strdup_printf("%.*s%0*.0f", (int)prefix, s->cell.v.str, digits, fabs(v));
      d->v.str = sh_intern(b, t);
      g_free(t);
    } else if (u->kind == K_TIME) d->v.num = v - floor(v);
    else if (u->kind == K_DATE && v < 0) d->v.num = s->cell.v.num;
    else d->v.num = v;
  }
  sh_edit_touched(h, sh, r, c);
}

static gboolean covered(ShSheet *sh, int r, int c) {
  const ShRange *m = sh->merges->len ? sh_merge_at(sh, r, c) : NULL;
  return m && (m->r1 != r || m->c1 != c);
}

static gboolean row_filtered(ShSheet *sh, int r) { ShRow *row = sh_row(sh, r); return row && row->filtered; }

static void fill_merges(ShHistory *h, ShSheet *sh, ShRange src, ShRange dst, gboolean rows) {
  GArray *add = g_array_new(FALSE, FALSE, sizeof(ShRange));
  int size = rows ? src.r2 - src.r1 + 1 : src.c2 - src.c1 + 1;
  gboolean hit = FALSE;
  for (guint i = 0; i < sh->merges->len; i++) {
    ShRange m = g_array_index(sh->merges, ShRange, i);
    hit |= m.r1 <= dst.r2 && m.r2 >= dst.r1 && m.c1 <= dst.c2 && m.c2 >= dst.c1;
    if (m.r1 < src.r1 || m.r2 > src.r2 || m.c1 < src.c1 || m.c2 > src.c2) continue;
    int lo = rows ? dst.r1 : dst.c1, hi = rows ? dst.r2 : dst.c2, at = rows ? m.r1 : m.c1, end = rows ? m.r2 : m.c2;
    int k = at > hi ? -((at - lo) / size + 1) : 1;
    for (; at + k * size <= hi; k++) {
      ShRange n = m;
      if (!k || at + k * size < lo || end + k * size > hi) continue;
      if (rows) { n.r1 += k * size; n.r2 += k * size; } else { n.c1 += k * size; n.c2 += k * size; }
      g_array_append_val(add, n);
    }
  }
  if (hit || add->len) {
    sh_undo_snapshot(h, sh);
    for (guint i = sh->merges->len; i > 0; i--) {
      const ShRange *m = &g_array_index(sh->merges, ShRange, i - 1);
      if (m->r1 <= dst.r2 && m->r2 >= dst.r1 && m->c1 <= dst.c2 && m->c2 >= dst.c1) g_array_remove_index(sh->merges, i - 1);
    }
    g_array_append_vals(sh->merges, add->data, add->len);
  }
  g_array_free(add, TRUE);
}

void sh_edit_fill(ShHistory *h, ShSheet *sh, ShRange src, ShRange dst, ShFillMode mode) {
  ShBook *b = sh_history_book(h);
  gboolean rows = dst.r1 > src.r2 || dst.r2 < src.r1;
  gboolean back = rows ? dst.r2 < src.r1 : dst.c2 < src.c1;
  int ur, uc;
  sh_sheet_used(sh, &ur, &uc);
  if (rows) { if (src.c2 - src.c1 > 200) src.c2 = MAX(src.c1, MIN(src.c2, uc - 1)); dst.c1 = src.c1; dst.c2 = src.c2; }
  else { if (src.r2 - src.r1 > 5000) src.r2 = MAX(src.r1, MIN(src.r2, ur - 1)); dst.r1 = src.r1; dst.r2 = src.r2; }
  sh_edit_drop_tables(h, sh, dst);
  int a1 = rows ? src.c1 : src.r1, a2 = rows ? src.c2 : src.r2;
  int s1 = rows ? src.r1 : src.c1, s2 = rows ? src.r2 : src.c2, d1 = rows ? dst.r1 : dst.c1, d2 = rows ? dst.r2 : dst.c2;
  GArray *from = g_array_new(FALSE, FALSE, sizeof(int)), *to = g_array_new(FALSE, FALSE, sizeof(int));
  for (int i = s1; i <= s2; i++) if (!rows || !row_filtered(sh, i)) g_array_append_val(from, i);
  for (int i = back ? d2 : d1; back ? i >= d1 : i <= d2; i += back ? -1 : 1) if (!rows || !row_filtered(sh, i)) g_array_append_val(to, i);
  int n = from->len;
  gboolean merges = sh->merges->len > 0 && n == s2 - s1 + 1 && (int)to->len == d2 - d1 + 1;
  GPtrArray *lines = g_ptr_array_new();
  for (int a = a1; a <= a2 && n; a++) {
    GArray *line = g_array_new(FALSE, TRUE, sizeof(Src));
    for (int i = 0; i < n; i++) {
      int at = g_array_index(from, int, i);
      Src s = {.r = rows ? at : a, .c = rows ? a : at};
      ShCell *cell = sh_cell(sh, s.r, s.c);
      s.present = cell != NULL;
      if (cell) s.cell = *cell;
      const char *f = sh_formula(sh, s.r, s.c);
      s.f = g_strdup(f);
      s.hidden = covered(sh, s.r, s.c);
      g_array_append_val(line, s);
    }
    g_ptr_array_add(lines, line);
  }
  if (merges) fill_merges(h, sh, src, dst, rows);
  for (int a = a1; a <= a2 && n; a++) {
    GArray *line = lines->pdata[a - a1];
    GArray *runs = plan(b, line, mode == SH_FILL_COPY, mode == SH_FILL_SERIES);
    for (guint i = 0; i < to->len; i++) {
      long k = back ? -1 - (long)i : n + (long)i, block = back ? -((-k + n - 1) / n) : k / n;
      const Src *s = &g_array_index(line, Src, k - block * n);
      int at = g_array_index(to, int, i);
      put(h, sh, s, s->run >= 0 ? &g_array_index(runs, Run, s->run) : NULL, block, rows ? at : a, rows ? a : at);
    }
    for (guint i = 0; i < runs->len; i++) g_free(g_array_index(runs, Run, i).v);
    g_array_free(runs, TRUE);
    for (guint i = 0; i < line->len; i++) g_free(g_array_index(line, Src, i).f);
    g_array_free(line, TRUE);
  }
  g_ptr_array_free(lines, TRUE);
  g_array_free(from, TRUE);
  g_array_free(to, TRUE);
}

static gboolean filled(ShSheet *sh, int r, int c) {
  const ShRange *m = sh->merges->len ? sh_merge_at(sh, r, c) : NULL;
  ShCell *cell = m ? sh_cell(sh, m->r1, m->c1) : sh_cell(sh, r, c);
  return cell && (cell->type != SH_EMPTY || (cell->flags & SH_CELL_FORMULA));
}

int sh_fill_depth(ShSheet *sh, ShRange src) {
  for (int side = 0; side < 2; side++) {
    int c = side ? src.c2 + 1 : src.c1 - 1, r = src.r2;
    if (c < 0 || c >= SH_MAX_COLS || !filled(sh, r + 1, c)) continue;
    while (r + 1 < SH_MAX_ROWS && filled(sh, r + 1, c)) r++;
    return r;
  }
  return src.r2;
}
