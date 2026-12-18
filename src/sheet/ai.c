#include "ai_priv.h"
#include "newchart.h"
#include "objects.h"
#include "print.h"
#include <math.h>
#include <string.h>

char *sh_ai_at(const char *sheet, AtKind kind, ShRange r) {
  char *q = sh_sheet_quoted(sheet), a[8], b[8], *t;
  sh_col_name(r.c1, a);
  sh_col_name(r.c2, b);
  switch (kind) {
  case AT_SHEET: return q;
  case AT_ROWS: t = r.r1 == r.r2 ? g_strdup_printf("%s!%d", q, r.r1 + 1) : g_strdup_printf("%s!%d:%d", q, r.r1 + 1, r.r2 + 1); break;
  case AT_COLS: t = r.c1 == r.c2 ? g_strdup_printf("%s!%s", q, a) : g_strdup_printf("%s!%s:%s", q, a, b); break;
  default:
    if (r.r1 == r.r2 && r.c1 == r.c2) t = g_strdup_printf("%s!%s%d", q, a, r.r1 + 1);
    else t = g_strdup_printf("%s!%s%d:%s%d", q, a, r.r1 + 1, b, r.r2 + 1);
  }
  g_free(q);
  return t;
}

static char *sheet_list(ShBook *b) {
  GString *o = g_string_new(NULL);
  for (guint i = 0; i < b->sheets->len; i++) {
    if (i == 40) { g_string_append_printf(o, ", … %u more", b->sheets->len - i); break; }
    char *q = sh_sheet_quoted(((ShSheet *)b->sheets->pdata[i])->name);
    g_string_append_printf(o, "%s%s", i ? ", " : "", q);
    g_free(q);
  }
  return g_string_free(o, FALSE);
}

static gboolean same_name(const char *a, const char *b) {
  char *p = g_utf8_casefold(a, -1), *q = g_utf8_casefold(b, -1);
  gboolean eq = !strcmp(p, q);
  g_free(p); g_free(q);
  return eq;
}

static char *unquote(const char *s) {
  gsize n = strlen(s);
  if (n < 2 || s[0] != '\'' || s[n - 1] != '\'') return g_strdup(s);
  GString *o = g_string_new(NULL);
  for (gsize i = 1; i < n - 1; i++) { g_string_append_c(o, s[i]); if (s[i] == '\'' && s[i + 1] == '\'' && i + 1 < n - 1) i++; }
  return g_string_free(o, FALSE);
}

static gboolean find_sheet(Sheet *s, const char *name, const AtNames *names, At *out) {
  for (guint i = 0; names && i + 1 < names->renamed->len; i += 2)
    if (same_name(names->renamed->pdata[i + 1], name)) { out->sh = names->renamed->pdata[i]; return TRUE; }
  int ix = sh_book_sheet_index(s->book, name);
  if (ix >= 0) { out->sh = s->book->sheets->pdata[ix]; return TRUE; }
  for (guint i = 0; names && i < names->added->len; i++)
    if (same_name(names->added->pdata[i], name)) { out->added = i + 1; return TRUE; }
  return FALSE;
}

static int col_of(const char *s, gsize n) {
  int c = 0;
  if (!n || n > 3) return -1;
  for (gsize i = 0; i < n; i++) { if (!g_ascii_isalpha(s[i])) return -1; c = c * 26 + g_ascii_toupper(s[i]) - 'A' + 1; }
  return c <= SH_MAX_COLS ? c - 1 : -1;
}

static int row_of(const char *s, gsize n) {
  long r = 0;
  if (!n || n > 7) return -1;
  for (gsize i = 0; i < n; i++) { if (!g_ascii_isdigit(s[i])) return -1; r = r * 10 + s[i] - '0'; }
  return r >= 1 && r <= SH_MAX_ROWS ? (int)r - 1 : -1;
}

static gboolean parse_cells(const char *text, At *out) {
  char *s = g_strdup(text), *w = s;
  for (const char *p = text; *p; p++) if (*p != '$' && !g_ascii_isspace(*p)) *w++ = *p;
  *w = 0;
  char *colon = strchr(s, ':');
  if (!colon && (colon = strchr(s, '-')) && colon == s) colon = NULL;
  if (colon) *colon = 0;
  const char *part[2] = {s, colon ? colon + 1 : s};
  int r[2], c[2];
  gboolean ok = TRUE;
  for (int i = 0; i < 2; i++) {
    gsize k = strspn(part[i], "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz"), n = strlen(part[i]);
    c[i] = k ? col_of(part[i], k) : -2;
    r[i] = n > k ? row_of(part[i] + k, n - k) : -2;
    ok = ok && c[i] != -1 && r[i] != -1 && n;
  }
  g_free(s);
  if (!ok) return FALSE;
  if (c[0] == -2 && c[1] == -2) out->kind = AT_ROWS;
  else if (r[0] == -2 && r[1] == -2) out->kind = AT_COLS;
  else out->kind = AT_CELLS;
  if (out->kind != AT_ROWS && (c[0] < 0 || c[1] < 0)) return FALSE;
  if (out->kind != AT_COLS && r[0] < 0) return FALSE;
  if (out->kind == AT_ROWS) { c[0] = 0; c[1] = SH_MAX_COLS - 1; }
  if (out->kind == AT_COLS) { r[0] = 0; r[1] = SH_MAX_ROWS - 1; }
  if (r[1] < 0) r[1] = SH_MAX_ROWS - 1;
  out->r = (ShRange){MIN(r[0], r[1]), MIN(c[0], c[1]), MAX(r[0], r[1]), MAX(c[0], c[1])};
  return TRUE;
}

gboolean sh_ai_parse_at(Sheet *s, const char *text, const AtNames *names, At *out, GError **error) {
  *out = (At){s->sheet, AT_SHEET, {0, 0, SH_MAX_ROWS - 1, SH_MAX_COLS - 1}, 0};
  if (text && !g_utf8_validate(text, -1, NULL)) text = "?";
  char *t = g_strstrip(g_strdup(text ? text : ""));
  gsize n = strlen(t);
  if (n > 2 && strchr("`\"", t[0]) && t[n - 1] == t[0]) { t[n - 1] = 0; memmove(t, t + 1, n - 1); }
  gboolean ok = TRUE;
  char *bang = strrchr(t, '!'), *name = NULL;
  if (bang && strchr(bang, '\'')) bang = NULL;
  if (!*t) goto out;
  name = unquote(t);
  if (!bang && find_sheet(s, name, names, out)) { if (out->added) out->sh = NULL; goto out; }
  const char *cells = t;
  if (bang) {
    *bang = 0;
    g_free(name);
    name = g_strstrip(unquote(g_strstrip(t)));
    cells = g_strstrip(bang + 1);
    out->sh = NULL;
    if (!find_sheet(s, name, names, out)) {
      char *l = sheet_list(s->book);
      g_set_error(error, OD_AI_ERROR, 0, "no sheet \"%s\"; sheets: %s", name, l);
      g_free(l);
      ok = FALSE;
      goto out;
    }
    if (!*cells) goto out;
  }
  if (parse_cells(cells, out)) goto out;
  GArray *areas = g_array_new(FALSE, FALSE, sizeof(ShArea));
  char *f = sh_formula_from_neutral(cells);
  if (g_ascii_isalpha(*cells) || (guchar)*cells >= 0x80 || *cells == '_') ok = sh_ref_areas(s->book, out->sh, f, areas) && areas->len;
  else ok = FALSE;
  if (ok) {
    const ShArea *a = &g_array_index(areas, ShArea, 0);
    out->sh = a->sheet;
    out->r = a->range;
    out->kind = AT_CELLS;
  } else if (bang) {
    g_set_error(error, OD_AI_ERROR, 0, "cannot read \"%s\" as cells; write for example \"%s!B7\", \"%s!B7:D9\", \"%s!C:D\" (columns) or \"%s!5:7\" (rows)", cells, t, t, t, t);
  } else {
    char *l = sheet_list(s->book);
    g_set_error(error, OD_AI_ERROR, 0, "\"%s\" is neither a sheet nor cells; sheets: %s; cells are written Sheet!B7, Sheet!B7:D9, Sheet!C:D or Sheet!5:7", t, l);
    g_free(l);
  }
  g_free(f);
  g_array_free(areas, TRUE);
out:
  g_free(name);
  g_free(t);
  if (ok && out->sh) sh_book_ensure_loaded(s->book, out->sh, NULL);
  return ok;
}

static void number(GString *o, double v) {
  char b[48];
  if (fabs(v) < 1e15 && v == floor(v)) g_ascii_formatd(b, sizeof b, "%.0f", v);
  else g_ascii_formatd(b, sizeof b, "%.10g", v);
  g_string_append(o, strcmp(b, "-0") ? b : "0");
}

static void date(GString *o, double v, gboolean d1904) {
  int y, m, d, hh, mm;
  double ss;
  sh_serial_to_ymd(v, d1904, &y, &m, &d, &hh, &mm, &ss);
  if (v >= 1 || v < 0) g_string_append_printf(o, "%04d-%02d-%02d", y, m, d);
  if (v == floor(v) && v >= 1) return;
  g_string_append_printf(o, "%s%02d:%02d", v >= 1 ? " " : "", hh, mm);
  if ((int)ss) g_string_append_printf(o, ":%02d", (int)ss);
}

static gboolean is_date(ShBook *b, const ShCell *cell) {
  const char *code = sh_book_get_style(b, cell->style)->numfmt;
  return code && sh_numfmt_is_date(code) && !strchr(code, '[') && cell->v.num >= 0 && cell->v.num < 2958466;
}

char *sh_ai_value(ShBook *b, const ShCell *cell) {
  if (!cell || cell->type == SH_EMPTY) return g_strdup("");
  if (cell->type == SH_STR || cell->type == SH_ERR) return g_strdup(cell->v.str ? cell->v.str : "");
  if (cell->type == SH_BOOL) return g_strdup(cell->v.num != 0 ? "TRUE" : "FALSE");
  const char *code = sh_book_get_style(b, cell->style)->numfmt;
  GString *o = g_string_new(NULL);
  if (is_date(b, cell)) date(o, cell->v.num, b->date1904);
  else if (code && strchr(code, '%') && fabs(cell->v.num) < 1e12) { number(o, round(cell->v.num * 1e12) / 1e10); g_string_append_c(o, '%'); }
  else if (code && strchr(code, '[') && sh_numfmt_is_date(code)) { g_string_free(o, TRUE); return sh_cell_display(b, cell, NULL); }
  else number(o, cell->v.num);
  return g_string_free(o, FALSE);
}

static void put_text(GString *o, const char *s, int max) {
  gunichar c;
  int n = 0;
  for (; *s; s = g_utf8_next_char(s)) {
    if (n++ >= max) { g_string_append(o, "…"); return; }
    c = g_utf8_get_char(s);
    if (c == '\n' || c == '\r' || c == '\t') g_string_append(o, c == '\r' ? "" : c == '\t' ? " " : " / ");
    else if (c == '|') g_string_append(o, "¦");
    else g_string_append_unichar(o, c);
  }
}

static void put_value(GString *o, ShBook *b, const ShCell *cell, int max) {
  char *t = sh_ai_value(b, cell);
  put_text(o, t, max);
  g_free(t);
}

static gboolean full(const ShCell *c) { return c && c->type != SH_EMPTY; }

static gboolean total_word(const char *s) {
  static const char *const w[] = {"total", "grand total", "subtotal", "sum", "итог", "всего", "сумма", "барлығы", "жиыны", "gesamt", "summe"};
  char *f = g_utf8_casefold(s, -1);
  gboolean hit = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(w); i++) hit |= g_str_has_prefix(f, w[i]);
  g_free(f);
  return hit;
}

gboolean sh_total_row(ShSheet *sh, int r, int col) {
  const ShRow *row = sh_row(sh, r);
  int sums = 0;
  for (guint i = 0; row && i < row->n; i++) {
    const ShCell *c = &row->cells[i];
    const char *f = c->flags & SH_CELL_FORMULA ? sh_formula(sh, r, c->col) : NULL;
    if (c->type == SH_STR && c->col >= col && c->col < col + 3 && total_word(c->v.str)) return TRUE;
    ShRange q;
    const char *p = f && g_str_has_prefix(f, "SUM(") ? f + 4 : NULL;
    if (p && sh_parse_range(p, &q) && q.r2 > q.r1 && q.c1 == c->col) sums++;
  }
  return sums > 0;
}

static int filled(const ShRow *row, int *text, int *nums, int *last) {
  int n = 0;
  *text = *nums = 0;
  for (guint i = 0; i < row->n; i++) {
    if (!full(&row->cells[i])) continue;
    n++;
    *last = row->cells[i].col;
    if (row->cells[i].type == SH_STR) ++*text; else ++*nums;
  }
  return n;
}

void sh_ai_region(ShBook *b, ShSheet *sh, Region *o) {
  *o = (Region){-1, -1, -1, -1, -1, -1, -1, -1};
  for (guint r = 0; r < sh->rows->len; r++) {
    const ShRow *row = &g_array_index(sh->rows, ShRow, r);
    guint a = 0, z = row->n;
    while (a < z && !full(&row->cells[a])) a++;
    while (z > a && !full(&row->cells[z - 1])) z--;
    if (a == z) continue;
    if (o->r1 < 0) { o->r1 = r; o->c1 = row->cells[a].col; }
    o->r2 = r;
    o->c1 = MIN(o->c1, row->cells[a].col);
    o->c2 = MAX(o->c2, row->cells[z - 1].col);
  }
  if (o->r1 < 0) return;
  for (guint i = 0; i < sh->x->tables->len && o->header < 0; i++) {
    const ShTable *t = sh->x->tables->pdata[i];
    if (t->header_rows && t->range.r1 - o->r1 < 10) {
      o->header = t->range.r1;
      o->first = o->header + 1;
      o->last = MIN(t->range.r2, o->r2);
      if (t->totals_rows && o->last > o->first) o->total = o->last--;
      return;
    }
  }
  int most = 0, text, nums, last = 0, best = -1;
  for (int r = o->r1; r <= MIN(o->r2, o->r1 + 30); r++) most = MAX(most, filled(sh_row(sh, r), &text, &nums, &last));
  for (int r = o->r1; r <= MIN(o->r2 - 1, o->r1 + 12); r++) {
    const ShRow *row = sh_row(sh, r);
    int n = filled(row, &text, &nums, &last), t2, n2;
    if (!n || n * 10 < most * 6 || (most > 1 && n < 2)) continue;
    gboolean years = TRUE;
    for (guint i = 0; i < row->n; i++)
      if (row->cells[i].type == SH_NUM && !(is_date(b, &row->cells[i]) || (row->cells[i].v.num >= 1900 && row->cells[i].v.num <= 2100 && row->cells[i].v.num == floor(row->cells[i].v.num)))) years = FALSE;
    int m = filled(sh_row(sh, r + 1), &t2, &n2, &last);
    if (!text || (nums && !years) || !m) break;
    if (most == 1 && !n2) break;
    best = r;
    break;
  }
  o->header = best;
  o->first = best < 0 ? o->r1 : best + 1;
  o->last = o->r2;
  if (o->last <= o->first) return;
  const ShRow *row = sh_row(sh, o->last);
  gboolean sum = FALSE;
  int above = 0;
  for (guint i = 0; i < row->n; i++) {
    const ShCell *c = &row->cells[i];
    const char *f = c->flags & SH_CELL_FORMULA ? sh_formula(sh, o->last, c->col) : NULL;
    if (c->type == SH_STR && i < 3 && total_word(c->v.str)) sum = TRUE;
    if (f && (g_str_has_prefix(f, "SUM(") || g_str_has_prefix(f, "SUBTOTAL("))) {
      ShRange q;
      const char *p = strchr(f, '(') + 1;
      if (f[3] == 'T') { p = strchr(p, ','); p = p ? p + 1 : ""; }
      if (sh_parse_range(p, &q) && q.r2 > q.r1 && q.c1 == c->col) above++;
    }
  }
  if (sum || above) {
    o->total = o->last--;
    while (o->last > o->first) { const ShRow *e = sh_row(sh, o->last); if (filled(e, &text, &nums, &last)) break; o->last--; }
  }
}

typedef struct {
  int n, num, date, pct, text, boolean, err, formula;
  double sum, min, max;
  const char *money;
  char *pattern;
  GHashTable *words;
  GPtrArray *order;
} Col;

static void col_scan(ShBook *b, ShSheet *sh, int c, int r1, int r2, gboolean words, Col *k) {
  memset(k, 0, sizeof *k);
  if (words) { k->words = g_hash_table_new(NULL, NULL); k->order = g_ptr_array_new(); }
  for (int r = r1; r <= MIN(r2, (int)sh->rows->len - 1); r++) {
    const ShCell *cell = sh_cell(sh, r, c);
    if (!full(cell)) continue;
    k->n++;
    if (cell->flags & SH_CELL_FORMULA) { if (!k->formula++ && words) k->pattern = g_strdup(sh_formula(sh, r, c)); }
    switch (cell->type) {
    case SH_NUM: {
      double v = cell->v.num;
      if (is_date(b, cell)) k->date++;
      else {
        const char *code = sh_book_get_style(b, cell->style)->numfmt;
        if (code && strchr(code, '%')) k->pct++;
        else if (code && !k->money) {
          static const char *const cur[] = {"₽", "$", "€", "₸", "£", "¥"};
          for (guint i = 0; i < G_N_ELEMENTS(cur); i++) if (strstr(code, cur[i]) && !strstr(code, "[$-")) k->money = cur[i];
        }
        k->num++;
      }
      k->sum += v;
      if (k->num + k->date == 1) k->min = k->max = v;
      k->min = MIN(k->min, v);
      k->max = MAX(k->max, v);
      break;
    }
    case SH_BOOL: k->boolean++; break;
    case SH_ERR: k->err++; break;
    default:
      k->text++;
      if (words && k->order->len < 20000 && !g_hash_table_contains(k->words, cell->v.str)) {
        g_hash_table_add(k->words, (gpointer)cell->v.str);
        g_ptr_array_add(k->order, (gpointer)cell->v.str);
      }
    }
  }
}

static void col_clear(Col *k) {
  g_free(k->pattern);
  if (k->words) g_hash_table_destroy(k->words);
  if (k->order) g_ptr_array_free(k->order, TRUE);
}

static void col_number(GString *o, const Col *k, double v) {
  if (k->pct && k->pct == k->num) { number(o, round(v * 1e12) / 1e10); g_string_append_c(o, '%'); }
  else number(o, v);
}

static void col_stats(GString *o, ShBook *b, const Col *k) {
  if (k->num && !k->date) {
    if (!(k->pct && k->pct == k->num)) { g_string_append(o, "sum "); number(o, k->sum); g_string_append(o, ", "); }
    g_string_append(o, "min "); col_number(o, k, k->min);
    g_string_append(o, ", max "); col_number(o, k, k->max);
    g_string_append(o, ", avg "); col_number(o, k, k->sum / k->num);
  } else if (k->date && !k->num) {
    date(o, k->min, b->date1904);
    g_string_append(o, " … ");
    date(o, k->max, b->date1904);
  }
}

static void col_describe(GString *o, ShBook *b, const Col *k, int rows) {
  if (!k->n) { g_string_append(o, "empty"); return; }
  int kinds = (k->num > 0) + (k->date > 0) + (k->text > 0) + (k->boolean > 0);
  if (kinds > 1) {
    g_string_append(o, "mixed:");
    if (k->num) g_string_append_printf(o, " %d numbers", k->num);
    if (k->date) g_string_append_printf(o, " %d dates", k->date);
    if (k->text) g_string_append_printf(o, " %d texts", k->text);
    if (k->boolean) g_string_append_printf(o, " %d TRUE/FALSE", k->boolean);
    if (k->num && !k->date) { g_string_append(o, "; numbers: "); col_stats(o, b, k); }
  } else if (k->num) {
    g_string_append_printf(o, "%s%s%s, ", k->pct == k->num ? "percent" : k->money ? "money " : "number", k->money && k->pct != k->num ? k->money : "", "");
    col_stats(o, b, k);
  } else if (k->date) { g_string_append(o, "date, "); col_stats(o, b, k); }
  else if (k->boolean) g_string_append(o, "TRUE/FALSE");
  else if (k->text) {
    guint n = k->order->len;
    gboolean few = n <= 8 && (n < (guint)k->text || n <= 3);
    g_string_append(o, "text, ");
    if ((int)n == k->text && !few) g_string_append(o, "all different, e.g. ");
    else g_string_append_printf(o, "%u different%s", n, few ? ": " : ", e.g. ");
    for (guint i = 0; i < (few ? n : 3); i++) { if (i) g_string_append(o, "; "); put_text(o, k->order->pdata[i], few ? 24 : 30); }
  }
  if (k->err) g_string_append_printf(o, "%s%d errors", k->num || k->date || k->text || k->boolean ? ", " : "", k->err);
  if (rows > k->n) g_string_append_printf(o, ", %d empty", rows - k->n);
  if (k->formula) {
    g_string_append_printf(o, ", %s: =", k->formula == k->n ? "all formulas, first" : "some formulas, first");
    put_text(o, k->pattern, 60);
  }
}

char *sh_ai_cm(double inches) {
  char t[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(t, sizeof t, "%.2f", inches * 2.54);
  char *e = t + strlen(t);
  while (e > t && e[-1] == '0') *--e = 0;
  if (e > t && e[-1] == '.') *--e = 0;
  return g_strdup(t);
}

char *sh_ai_page(ShBook *b, ShSheet *sh) {
  const ShPaper *p = &sh->paper;
  GString *o = g_string_new(NULL);
  const char *paper = sh_paper_name(p->size);
  if (paper) g_string_append(o, paper);
  else if (p->size) g_string_append_printf(o, "paper size %d", p->size);
  else g_string_append(o, "paper of the printer");
  g_string_append(o, p->orient == SH_ORIENT_LANDSCAPE ? " landscape" : p->orient == SH_ORIENT_PORTRAIT ? " portrait" : " portrait (not set)");
  static const char *const preset[] = {"normal", "narrow", "wide"};
  int m = sh_paper_margin_preset(p);
  if (!p->has_margins) g_string_append(o, ", margins not set (normal)");
  else if (m >= 0) g_string_append_printf(o, ", margins %s", preset[m]);
  else {
    char *v[4];
    for (int i = 0; i < 4; i++) v[i] = sh_ai_cm(p->margin[i]);
    g_string_append_printf(o, ", margins cm top %s bottom %s left %s right %s", v[SH_M_TOP], v[SH_M_BOTTOM], v[SH_M_LEFT], v[SH_M_RIGHT]);
    for (int i = 0; i < 4; i++) g_free(v[i]);
  }
  if (p->fit) {
    if (p->fit_w == 1 && p->fit_h == 0) g_string_append(o, ", fit to page width");
    else if (p->fit_w == 0 && p->fit_h == 1) g_string_append(o, ", fit to page height");
    else if (p->fit_w == 1 && p->fit_h == 1) g_string_append(o, ", fit on one page");
    else g_string_append_printf(o, ", fit to %d x %d pages", p->fit_w, p->fit_h);
  } else if (p->scale > 0 && fabs(p->scale - 1) > .005) g_string_append_printf(o, ", scale %d%%", (int)lround(p->scale * 100));
  if (p->grid) g_string_append(o, ", gridlines printed");
  if (p->hcenter || p->vcenter) g_string_append_printf(o, ", centered %s", p->hcenter && p->vcenter ? "both ways" : p->hcenter ? "horizontally" : "vertically");
  int tr[2], tc[2];
  sh_print_titles(b, sh, tr, tc);
  if (tr[0] >= 0 && tr[0] == tr[1]) g_string_append_printf(o, ", row %d repeats on every page", tr[0] + 1);
  else if (tr[0] >= 0) g_string_append_printf(o, ", rows %d-%d repeat on every page", tr[0] + 1, tr[1] + 1);
  if (tc[0] >= 0) {
    char a[8], z[8];
    sh_col_name(tc[0], a); sh_col_name(tc[1], z);
    if (tc[0] == tc[1]) g_string_append_printf(o, ", column %s repeats on every page", a);
    else g_string_append_printf(o, ", columns %s-%s repeat on every page", a, z);
  }
  return g_string_free(o, FALSE);
}

static void hidden_runs(GString *o, ShSheet *sh, gboolean rows) {
  int n = rows ? (int)sh->rows->len : (int)sh->cols->len, runs = 0, count = 0;
  GString *t = g_string_new(NULL);
  for (int i = 0; i < n; i++) {
    gboolean h = rows ? g_array_index(sh->rows, ShRow, i).hidden && !g_array_index(sh->rows, ShRow, i).filtered : g_array_index(sh->cols, ShCol, i).hidden;
    if (!h) continue;
    int j = i;
    while (j + 1 < n && (rows ? g_array_index(sh->rows, ShRow, j + 1).hidden && !g_array_index(sh->rows, ShRow, j + 1).filtered : g_array_index(sh->cols, ShCol, j + 1).hidden)) j++;
    count += j - i + 1;
    if (runs++ < 6) {
      char a[8], z[8];
      if (rows) { g_snprintf(a, sizeof a, "%d", i + 1); g_snprintf(z, sizeof z, "%d", j + 1); }
      else { sh_col_name(i, a); sh_col_name(j, z); }
      g_string_append_printf(t, "%s%s%s%s", t->len ? ", " : "", a, j > i ? "-" : "", j > i ? z : "");
    }
    i = j;
  }
  if (count) g_string_append_printf(o, "  hidden %s: %s%s\n", rows ? "rows" : "columns", t->str, runs > 6 ? " …" : "");
  g_string_free(t, TRUE);
}

static void put_at(GString *o, ShSheet *sh, AtKind kind, ShRange r) {
  char *t = sh_ai_at(sh->name, kind, r);
  g_string_append(o, t);
  g_free(t);
}

static void header_name(GString *o, ShBook *b, ShSheet *sh, const Region *g, int c, int max) {
  if (g->header >= 0 && full(sh_cell(sh, g->header, c))) put_value(o, b, sh_cell(sh, g->header, c), max);
}

static void sheet_objects(GString *o, Sheet *s, ShSheet *sh, gsize max) {
  int images = 0, shapes = 0;
  for (guint i = 0; i < sh->x->objects->len; i++) {
    const ShObject *ob = sh->x->objects->pdata[i];
    if (ob->kind == SH_OBJ_IMAGE) images++;
    else if (ob->kind == SH_OBJ_SHAPE) shapes += ob->text && *ob->text;
    else if (o->len < max && ob->media && ob->media->bytes) {
      OdChart *c = sh_chart_load(s->book, sh, ob->media->bytes);
      if (!c) continue;
      char *d = od_chart_describe(c);
      char *cell = sh_ref_name(ob->r1, ob->c1);
      g_string_append_printf(o, "  chart at %s: %s\n", cell, d);
      g_free(cell); g_free(d);
      od_chart_free(c);
    }
  }
  if (images) g_string_append_printf(o, "  %d picture%s\n", images, images > 1 ? "s" : "");
  for (guint i = 0; shapes && i < sh->x->objects->len && o->len < max; i++) {
    const ShObject *ob = sh->x->objects->pdata[i];
    if (ob->kind != SH_OBJ_SHAPE || !ob->text || !*ob->text) continue;
    g_string_append(o, "  text box: ");
    put_text(o, ob->text, 80);
    g_string_append_c(o, '\n');
  }
}

static void sheet_overview(GString *o, Sheet *s, ShSheet *sh, gboolean active, gsize max) {
  ShBook *b = s->book;
  Region g;
  sh_ai_region(b, sh, &g);
  char *q = sh_sheet_quoted(sh->name);
  g_string_append_printf(o, "\nsheet %s%s%s: ", q, active ? " (open now)" : "", sh->hidden ? " (hidden)" : "");
  g_free(q);
  if (g.r1 < 0) {
    g_string_append(o, "empty\n");
    sheet_objects(o, s, sh, max);
    if (active) { char *pg = sh_ai_page(b, sh); g_string_append_printf(o, "  page setup for printing and PDF: %s\n", pg); g_free(pg); }
    return;
  }
  g_string_append(o, "used ");
  put_at(o, sh, AT_CELLS, (ShRange){g.r1, g.c1, g.r2, g.c2});
  if (g.header >= 0) g_string_append_printf(o, ", header row %d", g.header + 1);
  g_string_append_printf(o, ", data rows %d-%d", g.first + 1, g.last + 1);
  if (g.total >= 0) g_string_append_printf(o, ", totals row %d", g.total + 1);
  if (sh->freeze_rows || sh->freeze_cols) g_string_append_printf(o, ", %d rows and %d columns frozen", sh->freeze_rows, sh->freeze_cols);
  if (sh->x->filter) g_string_append(o, ", has a filter");
  g_string_append_c(o, '\n');
  if (g.header > g.r1 && o->len < max) {
    g_string_append(o, "  above the header: ");
    for (int r = g.r1, n = 0; r < g.header && n < 4; r++)
      for (guint i = 0; i < sh_row(sh, r)->n && n < 4; i++) {
        const ShCell *c = &sh_row(sh, r)->cells[i];
        if (!full(c)) continue;
        char *ref = sh_ref_name(r, c->col);
        g_string_append_printf(o, "%s%s=", n++ ? "; " : "", ref);
        put_value(o, b, c, 60);
        g_free(ref);
      }
    g_string_append_c(o, '\n');
  }
  int rows = g.last - g.first + 1;
  int limit = rows > 200000 ? 12 : 60, shown = 0, skipped = 0;
  for (int c = g.c1; c <= g.c2; c++) {
    if (shown >= limit || o->len > max) { skipped = g.c2 - c + 1; break; }
    Col k;
    col_scan(b, sh, c, g.first, g.last, TRUE, &k);
    if (k.n || (g.header >= 0 && full(sh_cell(sh, g.header, c)))) {
      char name[8];
      sh_col_name(c, name);
      g_string_append_printf(o, "  %s", name);
      GString *h = g_string_new(NULL);
      header_name(h, b, sh, &g, c, 40);
      if (h->len) g_string_append_printf(o, " \"%s\"", h->str);
      g_string_free(h, TRUE);
      g_string_append(o, ": ");
      col_describe(o, b, &k, rows);
      if (g.total >= 0 && full(sh_cell(sh, g.total, c)) && sh_cell(sh, g.total, c)->type == SH_NUM) { g_string_append(o, ", totals row shows "); put_value(o, b, sh_cell(sh, g.total, c), 30); }
      g_string_append_c(o, '\n');
      shown++;
    }
    col_clear(&k);
  }
  if (skipped) g_string_append_printf(o, "  … %d more columns\n", skipped);
  for (guint i = 0; i < sh->x->tables->len && o->len < max; i++) {
    const ShTable *t = sh->x->tables->pdata[i];
    g_string_append_printf(o, "  table \"%s\" at ", t->name);
    put_at(o, sh, AT_CELLS, t->range);
    g_string_append_c(o, '\n');
  }
  sheet_objects(o, s, sh, max);
  if (sh->x->notes->len) g_string_append_printf(o, "  %u cells have notes\n", sh->x->notes->len);
  hidden_runs(o, sh, TRUE);
  hidden_runs(o, sh, FALSE);
  if (sh->merges->len && o->len < max) g_string_append_printf(o, "  %u merged areas (read a range to see them)\n", sh->merges->len);
  if (sh->tab_color) g_string_append_printf(o, "  tab colour #%06X\n", sh->tab_color & 0xFFFFFF);
  if (active || sh->paper.orient || sh->paper.size || sh->paper.has_margins) {
    char *pg = sh_ai_page(b, sh);
    g_string_append_printf(o, "  page setup for printing and PDF: %s\n", pg);
    g_free(pg);
  }
}

static ShRange clamp(ShSheet *sh, ShRange r) {
  int ur, uc;
  sh_sheet_used(sh, &ur, &uc);
  r.r2 = MIN(r.r2, MAX(ur, r.r1 + 1) - 1);
  r.c2 = MIN(r.c2, MAX(uc, r.c1 + 1) - 1);
  return r;
}

static char *overview(OdDoc *doc) {
  Sheet *s = doc->priv;
  ShBook *b = s->book;
  GString *o = g_string_new(NULL);
  char *base = g_path_get_basename(doc->path);
  g_string_append_printf(o, "Spreadsheet \"%s\", %u sheet%s", base, b->sheets->len, b->sheets->len == 1 ? "" : "s");
  g_free(base);
  if (b->format == SH_FMT_CSV) g_string_append(o, ". It is a text table (CSV): one sheet, formatting and formulas are lost when saved unless it is saved as xlsx");
  g_string_append(o, ".\nThe user is at ");
  int r, c;
  sh_grid_get_cursor(sh_doc_grid(s), &r, &c);
  put_at(o, s->sheet, AT_CELLS, (ShRange){r, c, r, c});
  ShRange sel = sh_grid_get_range(sh_doc_grid(s));
  if (sel.r1 != sel.r2 || sel.c1 != sel.c2) {
    g_string_append(o, ", selected ");
    put_at(o, s->sheet, AT_CELLS, clamp(s->sheet, sel));
  }
  g_string_append(o, ".\n");
  sheet_overview(o, s, s->sheet, TRUE, OD_AI_OVERVIEW_MAX * 6 / 10);
  gint64 t0 = g_get_monotonic_time();
  guint left = 0;
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *sh = b->sheets->pdata[i];
    if (sh == s->sheet) continue;
    if (o->len > OD_AI_OVERVIEW_MAX - 900 || g_get_monotonic_time() - t0 > 400000) { left++; continue; }
    sh_book_ensure_loaded(b, sh, NULL);
    sheet_overview(o, s, sh, FALSE, MIN(o->len + 1100, OD_AI_OVERVIEW_MAX - 700));
  }
  if (left) {
    g_string_append(o, "\nNot described here, read them by name: ");
    guint n = 0;
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    for (guint i = b->sheets->len; i > 0 && n < left; i--) {
      ShSheet *sh = b->sheets->pdata[i - 1];
      if (sh == s->sheet) continue;
      g_ptr_array_insert(names, 0, sh_sheet_quoted(sh->name));
      n++;
    }
    for (guint i = 0; i < names->len && o->len < OD_AI_OVERVIEW_MAX - 60; i++) g_string_append_printf(o, "%s%s", i ? ", " : "", (char *)names->pdata[i]);
    g_ptr_array_unref(names);
    g_string_append_c(o, '\n');
  }
  guint shown = 0;
  for (guint i = 0; i < b->names->len && shown < 12 && o->len < OD_AI_OVERVIEW_MAX - 100; i++) {
    const ShName *n = b->names->pdata[i];
    if (n->hidden || g_str_has_prefix(n->name, "_xlnm")) continue;
    g_string_append_printf(o, "%s%s = %.60s", shown++ ? "; " : "\nnames: ", n->name, n->formula);
  }
  if (shown) g_string_append_c(o, '\n');
  if (!g_utf8_validate(o->str, o->len, NULL)) { char *v = g_utf8_make_valid(o->str, o->len); g_string_assign(o, v); g_free(v); }
  return g_string_free(o, FALSE);
}

static gboolean copied(ShSheet *sh, int r, int c, const ShRange *g, const char *f) {
  for (int k = 0; k < 2; k++) {
    int pr = r - !k, pc = c - k;
    if (pr < g->r1 || pc < g->c1) continue;
    const char *p = sh_formula(sh, pr, pc);
    if (!p) continue;
    char *m = sh_formula_offset(p, !k, k);
    gboolean same = !g_strcmp0(m, f);
    g_free(m);
    if (same) return TRUE;
  }
  return FALSE;
}

static void cell_text(GString *o, ShBook *b, ShSheet *sh, int r, int c, const ShRange *g, int max, gboolean *ditto) {
  const ShCell *cell = sh_cell(sh, r, c);
  if (!full(cell) && !(cell && (cell->flags & SH_CELL_FORMULA))) return;
  put_value(o, b, cell, max);
  const char *f = cell->flags & SH_CELL_FORMULA ? sh_formula(sh, r, c) : NULL;
  if (!f) return;
  if (copied(sh, r, c, g, f)) { g_string_append(o, " {\"}"); *ditto = TRUE; return; }
  g_string_append(o, " {=");
  put_text(o, f, 200);
  g_string_append_c(o, '}');
}

static void inputs(GString *o, Sheet *s, ShSheet *home, const char *f) {
  int n = 0;
  for (const char *p = f; *p && n < 14;) {
    if (*p == '"') { p = strchr(p + 1, '"'); if (!p) return; p++; continue; }
    if (!(g_ascii_isalpha(*p) || *p == '$' || *p == '\'' || (guchar)*p >= 0x80)) { p++; continue; }
    const char *e = p;
    if (*e == '\'') { for (e++; *e && !(*e == '\'' && e[1] != '\''); e += *e == '\'' ? 2 : 1) ; if (*e) e++; }
    while (*e && (g_ascii_isalnum(*e) || strchr("$_.!:", *e) || (guchar)*e >= 0x80)) e++;
    char *t = g_strndup(p, e - p);
    GArray *areas = g_array_new(FALSE, FALSE, sizeof(ShArea));
    if (*e != '(' && *e != '[' && strpbrk(t, "0123456789:") && sh_ref_areas(s->book, home, t, areas) && areas->len == 1) {
      ShArea a = g_array_index(areas, ShArea, 0);
      g_string_append_printf(o, "%s%s", n++ ? "; " : "reads: ", t);
      if (a.range.r1 == a.range.r2 && a.range.c1 == a.range.c2) {
        g_string_append(o, " = ");
        const ShCell *cell = sh_cell(a.sheet, a.range.r1, a.range.c1);
        if (full(cell)) put_value(o, s->book, cell, 80); else g_string_append(o, "(empty)");
      } else {
        ShRange r = clamp(a.sheet, a.range);
        Col sum = {0};
        for (int c = r.c1; c <= r.c2; c++) {
          Col k;
          col_scan(s->book, a.sheet, c, r.r1, r.r2, FALSE, &k);
          if (k.num + k.date) {
            if (!(sum.num + sum.date)) { sum.min = k.min; sum.max = k.max; }
            sum.min = MIN(sum.min, k.min); sum.max = MAX(sum.max, k.max);
          }
          sum.n += k.n; sum.num += k.num; sum.date += k.date; sum.text += k.text; sum.sum += k.sum;
        }
        g_string_append_printf(o, " has %d filled cells", sum.n);
        if (sum.num && !sum.date) { g_string_append_printf(o, ", %d numbers, ", sum.num); col_stats(o, s->book, &sum); }
      }
    }
    g_array_free(areas, TRUE);
    g_free(t);
    p = e > p ? e : p + 1;
  }
  if (n) g_string_append_c(o, '\n');
}

static void read_cell(GString *o, Sheet *s, ShSheet *sh, int r, int c, int max) {
  ShBook *b = s->book;
  const ShCell *cell = sh_cell(sh, r, c);
  const ShRange *m = sh_merge_at(sh, r, c);
  if (m && (m->r1 != r || m->c1 != c)) {
    g_string_append(o, "(inside merged cell ");
    put_at(o, sh, AT_CELLS, *m);
    g_string_append(o, ")\n");
    r = m->r1; c = m->c1;
    cell = sh_cell(sh, r, c);
  }
  put_at(o, sh, AT_CELLS, (ShRange){r, c, r, c});
  g_string_append(o, ": ");
  if (!full(cell)) g_string_append(o, "(empty)");
  else if (cell->type == SH_STR) g_string_append_printf(o, "%.*s", (int)(g_utf8_offset_to_pointer(cell->v.str, MIN(g_utf8_strlen(cell->v.str, -1), max / 2)) - cell->v.str), cell->v.str);
  else put_value(o, b, cell, 400);
  g_string_append_c(o, '\n');
  const char *f = cell && (cell->flags & SH_CELL_FORMULA) ? sh_formula(sh, r, c) : NULL;
  if (f) { g_string_append_printf(o, "formula: =%s\n", f); inputs(o, s, sh, f); }
  if (full(cell) && cell->type == SH_NUM) {
    char *d = sh_cell_display(b, cell, NULL), *v = sh_ai_value(b, cell);
    if (strcmp(d, v)) g_string_append_printf(o, "shown as: %s\n", d);
    g_free(d); g_free(v);
  }
  const ShStyle *st = sh_book_get_style(b, sh_style_at(sh, r, c));
  GString *f2 = g_string_new(NULL);
  static const char *const ha[] = {NULL, "left", "center", "right", "fill", "justify", "center across"}, *const bn[] = {NULL, "thin", "medium", "thick", "dashed", "dotted", "double", "hair"};
  static const char *const side[] = {"left", "top", "right", "bottom"};
  if (st->bold) g_string_append(f2, ", bold");
  if (st->italic) g_string_append(f2, ", italic");
  if (st->underline) g_string_append(f2, ", underline");
  if (st->strike) g_string_append(f2, ", strike");
  if (st->size > 0) g_string_append_printf(f2, ", size %g", st->size);
  if (st->color) g_string_append_printf(f2, ", color #%06X", st->color & 0xFFFFFF);
  if (st->fill) g_string_append_printf(f2, ", fill #%06X", st->fill & 0xFFFFFF);
  if (st->halign < G_N_ELEMENTS(ha) && ha[st->halign]) g_string_append_printf(f2, ", align %s", ha[st->halign]);
  if (st->valign == SH_VA_TOP || st->valign == SH_VA_CENTER) g_string_append_printf(f2, ", valign %s", st->valign == SH_VA_TOP ? "top" : "middle");
  if (st->wrap) g_string_append(f2, ", wrap");
  if (st->rotation == 255) g_string_append(f2, ", rotation vertical");
  else if (st->rotation) g_string_append_printf(f2, ", rotation %d", st->rotation <= 90 ? st->rotation : 90 - st->rotation);
  if (st->numfmt) g_string_append_printf(f2, ", number_format \"%s\"", st->numfmt);
  for (int k = 0; k < 4; k++)
    if (st->border[k] && st->border[k] < G_N_ELEMENTS(bn)) {
      g_string_append_printf(f2, ", border %s %s", side[k], bn[st->border[k]]);
      if (st->bcolor[k]) g_string_append_printf(f2, " #%06X", st->bcolor[k] & 0xFFFFFF);
    }
  if (m) { g_string_append(f2, ", merged "); put_at(f2, sh, AT_CELLS, *m); }
  if (f2->len) g_string_append_printf(o, "format: %s\n", f2->str + 2);
  g_string_free(f2, TRUE);
  const ShNote *note = sh_note_at(sh->x, r, c);
  if (note && note->text) { g_string_append(o, "note: "); put_text(o, note->text, 400); g_string_append_c(o, '\n'); }
  const ShLink *l = sh_link_at(sh->x, r, c);
  if (l) g_string_append_printf(o, "link: %s\n", l->url ? l->url : l->location);
  Region g;
  sh_ai_region(b, sh, &g);
  if (g.header >= 0 && r > g.header && full(sh_cell(sh, g.header, c))) { g_string_append(o, "column: "); header_name(o, b, sh, &g, c, 80); g_string_append_c(o, '\n'); }
}

static char *read_at(OdDoc *doc, const char *text, int max, GError **error) {
  Sheet *s = doc->priv;
  ShBook *b = s->book;
  At at;
  if (!sh_ai_parse_at(s, text, NULL, &at, error)) return NULL;
  max = CLAMP(max <= 0 ? OD_AI_READ_MAX : max, 400, 200000);
  ShSheet *sh = at.sh;
  GString *o = g_string_new(NULL);
  Region g;
  sh_ai_region(b, sh, &g);
  ShRange r = at.r;
  if (at.kind == AT_CELLS && r.r1 == r.r2 && r.c1 == r.c2) { read_cell(o, s, sh, r.r1, r.c1, max); return g_string_free(o, FALSE); }
  if (g.r1 < 0) { put_at(o, sh, AT_SHEET, r); g_string_append(o, " is empty"); return g_string_free(o, FALSE); }
  r.r2 = MIN(r.r2, g.r2);
  r.c2 = MIN(r.c2, g.c2);
  if (at.kind != AT_CELLS) { r.r1 = MAX(r.r1, at.kind == AT_ROWS ? r.r1 : g.r1); r.c1 = MAX(r.c1, at.kind == AT_COLS ? r.c1 : g.c1); }
  if (r.r1 > r.r2 || r.c1 > r.c2) {
    put_at(o, sh, at.kind, at.r);
    g_string_append(o, " is empty; the sheet uses ");
    put_at(o, sh, AT_CELLS, (ShRange){g.r1, g.c1, g.r2, g.c2});
    return g_string_free(o, FALSE);
  }
  int all_c2 = r.c2, last = r.r1 - 1;
  r.c2 = MIN(r.c2, r.c1 + 59);
  gsize cells = 0;
  for (int i = r.r1; i <= MIN(r.r2, r.r1 + 200); i++) for (guint k = 0; k < sh_row(sh, i)->n; k++) cells += full(&sh_row(sh, i)->cells[k]) && sh_row(sh, i)->cells[k].col >= r.c1 && sh_row(sh, i)->cells[k].col <= r.c2;
  gboolean sparse = cells * 4 < (gsize)(MIN(r.r2, r.r1 + 200) - r.r1 + 1) * (r.c2 - r.c1 + 1), ditto = FALSE;
  if (g.header >= 0 && (r.r1 > g.header || r.r2 < g.header)) {
    g_string_append_printf(o, "header (row %d): ", g.header + 1);
    for (int c = r.c1; c <= r.c2; c++) {
      char n[8];
      sh_col_name(c, n);
      g_string_append_printf(o, "%s%s=", c > r.c1 ? " | " : "", n);
      header_name(o, b, sh, &g, c, 40);
    }
    g_string_append_c(o, '\n');
  }
  put_at(o, sh, AT_CELLS, r);
  g_string_append(o, sparse ? ", filled cells only\n" : "\nrow");
  for (int c = r.c1; c <= r.c2 && !sparse; c++) { char n[8]; sh_col_name(c, n); g_string_append_printf(o, " | %s", n); }
  if (!sparse) g_string_append_c(o, '\n');
  gsize budget = max - MIN(max / 3, 900);
  int width = cells && (r.c2 - r.c1) > 30 ? 60 : 160;
  for (int i = r.r1; i <= r.r2; i++) {
    gsize before = o->len;
    const ShRow *row = sh_row(sh, i);
    if (sparse) {
      int n = 0;
      for (guint k = 0; k < row->n; k++) {
        int c = row->cells[k].col;
        if (c < r.c1 || c > r.c2 || !full(&row->cells[k])) continue;
        char *ref = sh_ref_name(i, c);
        g_string_append_printf(o, "%s%s: ", n++ ? " | " : "", ref);
        g_free(ref);
        cell_text(o, b, sh, i, c, &r, width, &ditto);
      }
      if (n) g_string_append_c(o, '\n');
    } else {
      g_string_append_printf(o, "%d", i + 1);
      if (row && row->hidden) g_string_append(o, row->filtered ? " (filtered out)" : " (hidden)");
      gsize end = o->len;
      for (int c = r.c1; c <= r.c2; c++) {
        g_string_append(o, " | ");
        cell_text(o, b, sh, i, c, &r, width, &ditto);
        if (full(sh_cell(sh, i, c))) end = o->len;
      }
      g_string_truncate(o, end);
      g_string_append_c(o, '\n');
    }
    if (o->len > budget && i > r.r1) { g_string_truncate(o, before); break; }
    last = i;
    if (o->len > budget) break;
  }
  if (ditto) g_string_append(o, "{\"} = same formula as the cell before it, filled on\n");
  if (last < r.r2) {
    ShRange next = {last + 1, r.c1, MIN(r.r2, last + MAX(last - r.r1 + 1, 1)), r.c2};
    g_string_append_printf(o, "… %d more rows, read \"", r.r2 - last);
    put_at(o, sh, AT_CELLS, next);
    g_string_append(o, "\"\n");
  }
  if (all_c2 > r.c2) {
    g_string_append_printf(o, "… %d more columns, read \"", all_c2 - r.c2);
    put_at(o, sh, AT_CELLS, (ShRange){r.r1, r.c2 + 1, r.r2, MIN(all_c2, r.c2 + 60)});
    g_string_append(o, "\"\n");
  }
  int a = r.r1, z = r.r2, n = 0;
  if (g.header >= a && g.header <= z) a = g.header + 1;
  if (g.total >= a && g.total <= z && a < g.total) z = g.total - 1;
  for (int c = r.c1; c <= r.c2 && z - a >= 2 && o->len < (gsize)max - 200; c++) {
    Col k;
    col_scan(b, sh, c, a, z, FALSE, &k);
    if (k.num < 2 || k.date) continue;
    char name[8];
    sh_col_name(c, name);
    if (!n++) g_string_append_printf(o, "computed over rows %d-%d: ", a + 1, z + 1); else g_string_append(o, "; ");
    g_string_append_printf(o, "%s ", name);
    col_stats(o, b, &k);
    g_string_append_printf(o, " (%d numbers)", k.num);
  }
  if (n) g_string_append_c(o, '\n');
  n = 0;
  for (guint i = 0; i < sh->merges->len && n < 12; i++) {
    const ShRange *m = &g_array_index(sh->merges, ShRange, i);
    if (m->r1 > last || m->r2 < r.r1 || m->c1 > r.c2 || m->c2 < r.c1) continue;
    g_string_append(o, n++ ? ", " : "merged: ");
    char p[8], q[8];
    sh_col_name(m->c1, p); sh_col_name(m->c2, q);
    g_string_append_printf(o, "%s%d:%s%d", p, m->r1 + 1, q, m->r2 + 1);
  }
  if (n) g_string_append_c(o, '\n');
  n = 0;
  for (guint i = 0; i < sh->x->notes->len && n < 12 && o->len < (gsize)max; i++) {
    const ShNote *t = sh->x->notes->pdata[i];
    if (t->r < r.r1 || t->r > last || t->c < r.c1 || t->c > r.c2 || !t->text) continue;
    char *ref = sh_ref_name(t->r, t->c);
    g_string_append_printf(o, "%s%s: ", n++ ? "; " : "notes: ", ref);
    put_text(o, t->text, 120);
    g_free(ref);
  }
  if (n) g_string_append_c(o, '\n');
  return g_string_free(o, FALSE);
}

static char *fold(const char *s) {
  char *n = g_utf8_normalize(s, -1, G_NORMALIZE_ALL);
  if (!n) return g_strdup("");
  GString *o = g_string_sized_new(strlen(n));
  for (const char *p = n; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (g_unichar_ismark(c)) continue;
    if (g_unichar_isspace(c)) c = ' ';
    g_string_append_unichar(o, g_unichar_tolower(c));
  }
  g_free(n);
  return g_string_free(o, FALSE);
}

static gboolean ascii(const char *s) { for (; *s; s++) if ((guchar)*s >= 0x80) return FALSE; return TRUE; }

static char *squeeze(const char *s) {
  GString *o = g_string_new(NULL);
  for (const char *p = s; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (c == ',' ) c = '.';
    if (!g_unichar_isspace(c)) g_string_append_unichar(o, c);
  }
  return g_string_free(o, FALSE);
}

typedef struct { char *f, *num; gboolean ascii, digits; GHashTable *seen; } Needle;

static gboolean text_hit(const Needle *k, const char *s) {
  if (ascii(s)) {
    if (!k->ascii) return FALSE;
    gsize n = strlen(k->f);
    for (; *s; s++) if (g_ascii_tolower(*s) == k->f[0] && !g_ascii_strncasecmp(s, k->f, n)) return TRUE;
    return FALSE;
  }
  char *f = fold(s);
  gboolean hit = strstr(f, k->f) != NULL;
  g_free(f);
  return hit;
}

static gboolean cell_hit(const Needle *k, ShBook *b, const ShCell *cell) {
  if (cell->type == SH_STR || cell->type == SH_ERR) {
    gpointer v;
    if (g_hash_table_lookup_extended(k->seen, cell->v.str, NULL, &v)) return GPOINTER_TO_INT(v);
    gboolean hit = text_hit(k, cell->v.str);
    g_hash_table_insert(k->seen, (gpointer)cell->v.str, GINT_TO_POINTER(hit));
    return hit;
  }
  if (!k->digits && cell->type == SH_NUM && !is_date(b, cell)) return FALSE;
  char *v = sh_ai_value(b, cell), *d = NULL;
  gboolean hit = text_hit(k, v);
  if (!hit && k->digits) {
    char *q = squeeze(v);
    hit = strstr(q, k->num) != NULL;
    g_free(q);
  }
  if (!hit) {
    d = sh_cell_display(b, cell, NULL);
    hit = text_hit(k, d);
    if (!hit && k->digits) { char *q = squeeze(d); hit = strstr(q, k->num) != NULL; g_free(q); }
  }
  g_free(v); g_free(d);
  return hit;
}

static char *search(OdDoc *doc, const char *query, GError **error) {
  Sheet *s = doc->priv;
  ShBook *b = s->book;
  char *q = query && g_utf8_validate(query, -1, NULL) ? g_strstrip(g_strdup(query)) : g_strdup("");
  if (!*q) { g_free(q); g_set_error(error, OD_AI_ERROR, 0, "empty search text"); return NULL; }
  gboolean formula = *q == '=';
  Needle k = {fold(q + formula), NULL, FALSE, FALSE, g_hash_table_new(NULL, NULL)};
  k.num = squeeze(k.f);
  k.ascii = ascii(k.f);
  k.digits = strpbrk(k.f, "0123456789") != NULL;
  GString *o = g_string_new(NULL);
  int hits = 0, start = s->sheet_ix;
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *sh = b->sheets->pdata[(start + i) % b->sheets->len];
    sh_book_ensure_loaded(b, sh, NULL);
    Region g;
    sh_ai_region(b, sh, &g);
    if (!formula && text_hit(&k, sh->name) && hits++ < OD_AI_HITS_MAX) { put_at(o, sh, AT_SHEET, (ShRange){0}); g_string_append(o, "\tsheet name\n"); }
    for (int r = 0; r < (int)sh->rows->len; r++) {
      const ShRow *row = sh_row(sh, r);
      for (guint j = 0; j < row->n; j++) {
        const ShCell *cell = &row->cells[j];
        const char *f = cell->flags & SH_CELL_FORMULA ? sh_formula(sh, r, cell->col) : NULL;
        gboolean in_f = f && text_hit(&k, f);
        if (!in_f && (formula || !full(cell) || !cell_hit(&k, b, cell))) continue;
        if (hits++ >= OD_AI_HITS_MAX) continue;
        put_at(o, sh, AT_CELLS, (ShRange){r, cell->col, r, cell->col});
        g_string_append_c(o, '\t');
        put_value(o, b, cell, 120);
        if (in_f) { g_string_append(o, " {="); put_text(o, f, 80); g_string_append_c(o, '}'); }
        int n = 0;
        for (guint m = 0; m < row->n && n < 8 && r != g.header; m++) {
          const ShCell *e = &row->cells[m];
          if (m == j || !full(e)) continue;
          g_string_append(o, n++ ? " | " : "  — row: ");
          gsize at = o->len;
          header_name(o, b, sh, &g, e->col, 20);
          if (o->len > at) g_string_append_c(o, '=');
          put_value(o, b, e, 30);
        }
        g_string_append_c(o, '\n');
      }
    }
    for (guint j = 0; j < sh->x->notes->len; j++) {
      const ShNote *t = sh->x->notes->pdata[j];
      if (formula || !t->text || !text_hit(&k, t->text) || hits++ >= OD_AI_HITS_MAX) continue;
      put_at(o, sh, AT_CELLS, (ShRange){t->r, t->c, t->r, t->c});
      g_string_append(o, "\tnote: ");
      put_text(o, t->text, 160);
      g_string_append_c(o, '\n');
    }
  }
  if (!hits) g_string_append_printf(o, "nothing found for \"%s\" in %u sheets (cells, formulas, notes)\n", q, b->sheets->len);
  else if (hits > OD_AI_HITS_MAX) g_string_append_printf(o, "… %d more hits, %d in all; search for something more exact\n", hits - OD_AI_HITS_MAX, hits);
  g_free(k.f); g_free(k.num); g_free(q);
  g_hash_table_destroy(k.seen);
  return g_string_free(o, FALSE);
}

void sh_ai_mark(Sheet *s, ShSheet *sh, const ShRange *r, int n) {
  if (sh != s->sheet)
    for (guint i = 0; i < s->book->sheets->len; i++) if (s->book->sheets->pdata[i] == sh) sh_doc_switch(s, i);
  sh_grid_ai_mark(sh_doc_grid(s), sh, r, n);
  if (n) sh_grid_ai_scroll(sh_doc_grid(s), r[0]);
}

static gboolean show(OdDoc *doc, const char *text, const char *quote, GError **error) {
  Sheet *s = doc->priv;
  At at;
  if (!sh_ai_parse_at(s, text, NULL, &at, error)) return FALSE;
  ShRange r = at.r;
  Region g;
  sh_ai_region(s->book, at.sh, &g);
  if (at.kind != AT_CELLS && g.r1 >= 0) {
    if (at.kind != AT_ROWS) { r.r1 = g.r1; r.r2 = g.r2; }
    if (at.kind != AT_COLS) { r.c1 = g.c1; r.c2 = g.c2; }
  } else if (at.kind == AT_SHEET) r = (ShRange){0, 0, 0, 0};
  else if (r.r1 != r.r2 || r.c1 != r.c2) { if (g.r1 >= 0) { r.r2 = MAX(r.r1, MIN(r.r2, g.r2)); r.c2 = MAX(r.c1, MIN(r.c2, g.c2)); } }
  const ShRange *m = sh_merge_at(at.sh, r.r1, r.c1);
  if (m && r.r1 == r.r2 && r.c1 == r.c2) r = *m;
  GArray *marks = g_array_new(FALSE, FALSE, sizeof(ShRange));
  if (quote && *quote && g_utf8_validate(quote, -1, NULL) && (r.r1 != r.r2 || r.c1 != r.c2)) {
    char *f = fold(quote);
    Needle k = {f, squeeze(f), ascii(f), strpbrk(f, "0123456789") != NULL, g_hash_table_new(NULL, NULL)};
    for (int i = r.r1; i <= MIN(r.r2, (int)at.sh->rows->len - 1) && marks->len < 50 && *f; i++)
      for (guint j = 0; j < sh_row(at.sh, i)->n; j++) {
        const ShCell *cell = &sh_row(at.sh, i)->cells[j];
        if (cell->col < r.c1 || cell->col > r.c2 || !full(cell) || !cell_hit(&k, s->book, cell)) continue;
        g_array_append_val(marks, ((ShRange){i, cell->col, i, cell->col}));
      }
    g_hash_table_destroy(k.seen);
    g_free(k.num);
    g_free(f);
  }
  if (!marks->len) g_array_append_val(marks, r);
  sh_ai_mark(s, at.sh, (const ShRange *)(void *)marks->data, marks->len);
  g_array_free(marks, TRUE);
  return TRUE;
}

static void clear_marks(OdDoc *doc) { sh_grid_ai_mark(sh_doc_grid(doc->priv), NULL, NULL, 0); }

static char *selection(OdDoc *doc) {
  Sheet *s = doc->priv;
  ShRange r = sh_grid_get_range(sh_doc_grid(s));
  gboolean rows = sh_grid_whole_rows(sh_doc_grid(s)), cols = sh_grid_whole_cols(sh_doc_grid(s));
  const ShRange *m = sh_merge_at(s->sheet, r.r1, r.c1);
  if (m && m->r2 == r.r2 && m->c2 == r.c2) { r.r2 = r.r1; r.c2 = r.c1; }
  if (r.r1 == r.r2 && r.c1 == r.c2 && !rows && !cols) return NULL;
  if (!rows && !cols) r = clamp(s->sheet, r);
  char *at = sh_ai_at(s->sheet->name, rows ? AT_ROWS : cols ? AT_COLS : AT_CELLS, r);
  char *t = read_at(doc, at, 4000, NULL), *body = t ? t : "";
  gsize n = strlen(at);
  if (!strncmp(body, at, n) && body[n] == '\n') body += n + 1;
  char *res = g_strdup_printf("%s\n%s", at, body);
  g_free(at); g_free(t);
  return res;
}

static char **parts(OdDoc *doc) {
  ShBook *b = ((Sheet *)doc->priv)->book;
  GPtrArray *a = g_ptr_array_new();
  for (guint i = 0; i < b->sheets->len; i++) g_ptr_array_add(a, sh_ai_at(((ShSheet *)b->sheets->pdata[i])->name, AT_SHEET, (ShRange){0}));
  g_ptr_array_add(a, NULL);
  return (char **)g_ptr_array_free(a, FALSE);
}

const OdAiOps sh_ai_ops = {
  .parts = parts,
  .overview = overview,
  .read = read_at,
  .search = search,
  .show = show,
  .clear_marks = clear_marks,
  .selection = selection,
  .edit_help = sh_ai_help,
  .preview = sh_ai_preview,
  .apply = sh_ai_apply,
  .undo = sh_ai_undo,
};
