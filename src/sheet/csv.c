#include "model.h"
#include <gio/gio.h>
#include <math.h>
#include <string.h>
#include <stdio.h>

static char *decode(const char *data, gsize len, int *enc, GError **error) {
  if (len >= 3 && !memcmp(data, "\xEF\xBB\xBF", 3)) {
    *enc = SH_ENC_UTF8_BOM;
    data += 3; len -= 3;
  } else if (len >= 2 && (!memcmp(data, "\xFF\xFE", 2) || !memcmp(data, "\xFE\xFF", 2))) {
    gboolean le = data[0] == '\xFF';
    *enc = le ? SH_ENC_UTF16LE : SH_ENC_UTF16BE;
    char *s = g_convert(data + 2, len - 2, "UTF-8", le ? "UTF-16LE" : "UTF-16BE", NULL, NULL, error);
    return s;
  } else *enc = SH_ENC_UTF8;
  if (g_utf8_validate(data, len, NULL)) return g_strndup(data, len);
  char *s = g_convert(data, len, "UTF-8", "CP1251", NULL, NULL, NULL);
  if (s) { *enc = SH_ENC_CP1251; return s; }
  return g_utf8_make_valid(data, len);
}

static char sniff(const char *s, const char *ext) {
  if (!g_strcmp0(ext, "tsv") || !g_strcmp0(ext, "tab")) return '\t';
  static const char cand[] = {',', ';', '\t', '|'};
  int counts[4][32];
  memset(counts, 0, sizeof counts);
  int lines = 0;
  gboolean q = FALSE;
  for (const char *p = s; *p && lines < 32; p++) {
    if (*p == '"') q = !q;
    else if (!q && *p == '\n') lines++;
    else if (!q) for (int k = 0; k < 4; k++) if (*p == cand[k]) counts[k][lines]++;
  }
  if (!lines || s[strlen(s) - 1] != '\n') lines++;
  lines = MIN(lines, 32);
  int best = 0;
  double best_score = -1;
  for (int k = 0; k < 4; k++) {
    int first = counts[k][0];
    if (!first) continue;
    int same = 0;
    for (int l = 0; l < lines; l++) if (counts[k][l] == first) same++;
    double score = same * 10.0 + first;
    if (score > best_score) { best_score = score; best = k; }
  }
  return best_score < 0 ? ',' : cand[best];
}

static char sniff_decimal(const char *s, char delim) {
  int comma = 0, dot = 0;
  const char *p = s, *end = s + MIN(strlen(s), 256 * 1024);
  while (p < end) {
    const char *q = p;
    while (q < end && *q != delim && *q != '\n' && *q != '"') q++;
    const char *f = p;
    if (f < q && *f == '-') f++;
    const char *d = f;
    while (d < q && g_ascii_isdigit(*d)) d++;
    if (d > f && d < q && (*d == ',' || *d == '.')) {
      const char *e = d + 1;
      while (e < q && g_ascii_isdigit(*e)) e++;
      if (e == q && e > d + 1) { if (*d == ',') comma++; else dot++; }
    }
    p = q + 1;
  }
  return comma > dot ? ',' : '.';
}

typedef struct { guint32 general, text, pct0, pct1, pct2, dec[7], date_iso, date_ru, datetime_iso, datetime_ru, time; } Styles;

static guint32 fmt_style(ShBook *b, const char *code) {
  ShStyle st;
  sh_style_init(&st);
  st.numfmt = sh_intern(b, code);
  return sh_book_style(b, &st);
}

static void typed_cell(ShBook *b, ShSheet *sh, int r, int c, const char *t, gsize len, Styles *S) {
  if (!len) return;
  char buf[64];
  if (len < sizeof buf && len) {
    memcpy(buf, t, len);
    buf[len] = 0;
    const char *d = buf + (buf[0] == '-');
    int digits = 0;
    for (const char *p = d; *p; p++) if (g_ascii_isdigit(*p)) digits++;
    gboolean leading_zero = d[0] == '0' && g_ascii_isdigit(d[1]) && (int)strspn(d, "0123456789") == (int)strlen(d);
    gboolean spacey = buf[0] == ' ' || buf[len - 1] == ' ';
    if (!leading_zero && digits <= 15 && !spacey && buf[0] != '+') {
      double v;
      ShInputKind k = sh_parse_neutral(buf, b->date1904, &v);
      if (k == SH_IN_NUMBER) {
        if (strchr(buf, ' ') || strchr(buf, '\'')) goto text;
        const char *sep = strpbrk(buf, ".,");
        if (sep && (strchr(sep + 1, '.') || strchr(sep + 1, ','))) goto text;
        if (sep && *sep != b->csv_decimal) goto text;
        int decs = 0;
        if (sep) for (const char *p = sep + 1; g_ascii_isdigit(*p); p++) decs++;
        gboolean trailing0 = sep && decs && sep[decs] == '0';
        guint32 st = S->general;
        if (trailing0 && decs <= 6) st = S->dec[decs];
        sh_set_num(sh, r, c, v, st);
        return;
      }
      if (k == SH_IN_PERCENT) {
        const char *sep = strpbrk(buf, ".,");
        int decs = 0;
        if (sep) for (const char *p = sep + 1; g_ascii_isdigit(*p); p++) decs++;
        sh_set_num(sh, r, c, v, decs == 0 ? S->pct0 : decs == 1 ? S->pct1 : S->pct2);
        return;
      }
      if (k == SH_IN_DATE) {
        gboolean iso = len >= 10 && buf[4] == '-' && g_ascii_isdigit(buf[0]);
        gboolean ru = len >= 10 && buf[2] == '.' && buf[5] == '.';
        gboolean has_time = strchr(buf, ':') != NULL;
        guint32 st = 0;
        if (!has_time && iso && len == 10) st = S->date_iso;
        else if (!has_time && ru && len == 10) st = S->date_ru;
        else if (has_time && iso && len == 19 && buf[10] == ' ') st = S->datetime_iso;
        else if (has_time && ru && len == 19 && buf[10] == ' ') st = S->datetime_ru;
        else if (has_time && len == 5 && buf[2] == ':') st = S->time;
        if (st) { sh_set_num(sh, r, c, v, st); return; }
      }
    }
  }
text:
  {
    ShCell *cell = sh_cell_ensure(sh, r, c);
    cell->type = SH_STR;
    cell->v.str = sh_intern_len(b, t, len);
  }
}

ShBook *sh_csv_load(const char *path, GError **error) {
  char *raw = NULL;
  gsize rawlen = 0;
  if (!g_file_get_contents(path, &raw, &rawlen, error)) return NULL;
  int enc;
  char *s = decode(raw, rawlen, &enc, error);
  g_free(raw);
  if (!s) return NULL;
  char *ext = NULL;
  {
    const char *dot = strrchr(path, '.');
    ext = g_ascii_strdown(dot ? dot + 1 : "", -1);
  }
  ShBook *b = sh_book_new(SH_FMT_CSV);
  b->csv_encoding = enc;
  b->csv_delim = sniff(s, ext);
  b->csv_crlf = strstr(s, "\r\n") != NULL;
  b->csv_decimal = b->csv_delim == ',' ? '.' : sniff_decimal(s, b->csv_delim);
  g_free(ext);
  char *base = g_path_get_basename(path);
  char *dot = strrchr(base, '.');
  if (dot && dot != base) *dot = 0;
  ShSheet *sh = sh_book_add_sheet(b, base);
  g_free(base);

  Styles S;
  S.general = 0;
  S.text = 0;
  S.pct0 = fmt_style(b, "0%");
  S.pct1 = fmt_style(b, "0.0%");
  S.pct2 = fmt_style(b, "0.00%");
  for (int i = 1; i <= 6; i++) {
    char code[16] = "0.";
    for (int k = 0; k < i; k++) strcat(code, "0");
    S.dec[i] = fmt_style(b, code);
  }
  S.dec[0] = 0;
  S.date_iso = fmt_style(b, "YYYY-MM-DD");
  S.date_ru = fmt_style(b, "DD.MM.YYYY");
  S.datetime_iso = fmt_style(b, "YYYY-MM-DD hh:mm:ss");
  S.datetime_ru = fmt_style(b, "DD.MM.YYYY hh:mm:ss");
  S.time = fmt_style(b, "hh:mm");

  GArray *maxlen = g_array_new(FALSE, TRUE, sizeof(int));
  char delim = b->csv_delim;
  GString *field = g_string_new(NULL);
  int r = 0, c = 0, q_full = 0, q_empty = 0, p_full = 0, p_empty = 0;
  GArray *widths = g_array_new(FALSE, FALSE, sizeof(int));
  const char *p = s;
  while (*p) {
    g_string_truncate(field, 0);
    gboolean quoted = FALSE;
    if (*p == '"') {
      quoted = TRUE;
      p++;
      for (;;) {
        const char *q = p;
        while (*q && *q != '"') q++;
        g_string_append_len(field, p, q - p);
        if (!*q) { p = q; break; }
        if (q[1] == '"') { g_string_append_c(field, '"'); p = q + 2; continue; }
        p = q + 1;
        break;
      }
      while (*p && *p != delim && *p != '\n' && *p != '\r') g_string_append_c(field, *p++);
    } else {
      const char *q = p;
      while (*q && *q != delim && *q != '\n' && *q != '\r') q++;
      g_string_append_len(field, p, q - p);
      p = q;
    }
    if (c < SH_MAX_COLS && r < SH_MAX_ROWS) {
      typed_cell(b, sh, r, c, field->str, field->len, &S);
      if (quoted) {
        if (field->len) { q_full++; sh_cell(sh, r, c)->flags |= SH_CELL_QUOTED; } else q_empty++;
      } else if (field->len) { p_full++; sh_cell(sh, r, c)->flags |= SH_CELL_BARE; }
      else if (c || *p == delim) p_empty++;
      if (r < 2000 && field->len) {
        if (c >= (int)maxlen->len) g_array_set_size(maxlen, c + 1);
        int chars = 0;
        const char *nl = strchr(field->str, '\n');
        chars = g_utf8_strlen(field->str, nl ? nl - field->str : -1);
        int *m = &g_array_index(maxlen, int, c);
        if (chars > *m) *m = chars;
      }
    }
    if (*p == delim) { p++; c++; continue; }
    c++;
    b->csv_cols = MAX(b->csv_cols, c);
    g_array_append_val(widths, c);
    b->csv_no_eol = !*p;
    if (*p == '\r') p++;
    if (*p == '\n') p++;
    r++;
    c = 0;
  }
  if (c) { c++; b->csv_cols = MAX(b->csv_cols, c); g_array_append_val(widths, c); b->csv_no_eol = TRUE; }
  b->csv_rows = widths->len;
  b->csv_quote = q_full > p_full;
  b->csv_quote_empty = q_empty > 0 && !p_empty;
  for (guint i = 0; i < widths->len && i < SH_MAX_ROWS; i++) {
    int n = b->csv_cols - g_array_index(widths, int, i);
    if (n > 0) sh_row_ensure(sh, i)->csv_short = MIN(n, 65535);
  }
  g_array_free(widths, TRUE);
  g_string_free(field, TRUE);
  g_free(s);
  for (guint i = 0; i < maxlen->len; i++) {
    int n = g_array_index(maxlen, int, i);
    if (n > 8) sh_set_col_width(sh, i, MIN(n * 7.2f + 14, 420));
  }
  g_array_free(maxlen, TRUE);
  sh_sheet_compact(sh);
  return b;
}

static int fmt_decimals(const char *code) {
  const char *d = code ? strchr(code, '.') : NULL;
  int n = 0;
  if (d) for (d++; *d == '0'; d++) n++;
  return n;
}

static void number_text(GString *out, ShBook *b, const ShCell *cell) {
  const ShStyle *st = sh_book_get_style(b, cell->style);
  double v = cell->v.num;
  char buf[64];
  char dec = b->csv_decimal ? b->csv_decimal : '.';
  if (sh_numfmt_is_date(st->numfmt)) {
    char *s = sh_format_number(st->numfmt, v, b->date1904, NULL);
    g_string_append(out, s);
    g_free(s);
    return;
  }
  gboolean pct = st->numfmt && strchr(st->numfmt, '%');
  if (pct) v *= 100;
  int decs = fmt_decimals(st->numfmt);
  if (decs) g_snprintf(buf, sizeof buf, "%.*f", decs, v);
  else if (v == floor(v) && fabs(v) < 1e15) g_snprintf(buf, sizeof buf, "%.0f", v);
  else g_snprintf(buf, sizeof buf, "%.15g", v);
  for (char *p = buf; *p; p++) if (*p == '.') *p = dec;
  g_string_append(out, buf);
  if (pct) g_string_append_c(out, '%');
}

static void put_field(GString *out, const char *s, char delim, gboolean quoted) {
  gboolean need = quoted || *s == ' ' || (*s && s[strlen(s) - 1] == ' ');
  for (const char *p = s; *p && !need; p++)
    if (*p == delim || *p == '"' || *p == '\n' || *p == '\r') need = TRUE;
  if (!need) { g_string_append(out, s); return; }
  g_string_append_c(out, '"');
  for (const char *p = s; *p; p++) {
    if (*p == '"') g_string_append_c(out, '"');
    g_string_append_c(out, *p);
  }
  g_string_append_c(out, '"');
}

gboolean sh_csv_save(ShBook *book, ShSheet *sh, const char *path, char delim, GError **error) {
  if (!delim) delim = book->csv_delim ? book->csv_delim : ',';
  const char *eol = book->csv_crlf ? "\r\n" : "\n";
  int rows, cols;
  sh_sheet_used(sh, &rows, &cols);
  GString *out = g_string_sized_new(64 * 1024);
  GString *tmp = g_string_new(NULL);
  gboolean csv = book->format == SH_FMT_CSV;
  const char *gap = csv && book->csv_quote_empty ? "\"\"" : "";
  int wide = cols;
  if (csv) {
    int dc = 0, dr = 0;
    for (guint i = 0; i < book->ops->len; i++) {
      const ShShift *o = &g_array_index(book->ops, ShShift, i);
      if (o->rows) dr += o->n; else dc += o->n;
    }
    wide = MAX(cols, book->csv_cols + dc);
    rows = MAX(rows, book->csv_rows + dr);
  }
  for (int r = 0; r < rows; r++) {
    ShRow *row = sh_row(sh, r);
    int c = 0, fields = csv && row ? MAX(wide - row->csv_short, 1) : wide, written = 0;
    if (row) for (guint i = 0; i < row->n; i++) {
      ShCell *cell = &row->cells[i];
      if (cell->type == SH_EMPTY) continue;
      if (cell->col >= cols) break;
      for (; c < cell->col; c++) { if (c >= written) g_string_append(out, gap); g_string_append_c(out, delim); }
      g_string_truncate(tmp, 0);
      switch (cell->type) {
      case SH_NUM: number_text(tmp, book, cell); break;
      case SH_STR: case SH_ERR: g_string_append(tmp, cell->v.str); break;
      case SH_BOOL: g_string_append(tmp, cell->v.num != 0 ? "TRUE" : "FALSE"); break;
      default: break;
      }
      put_field(out, tmp->str, delim, csv && ((cell->flags & SH_CELL_QUOTED) || (book->csv_quote && cell->type == SH_STR && !(cell->flags & SH_CELL_BARE))));
      written = cell->col + 1;
    }
    for (; c < fields; c++) {
      if (c >= written && fields > 1) g_string_append(out, gap);
      if (c < fields - 1) g_string_append_c(out, delim);
    }
    if (r < rows - 1 || !csv || !book->csv_no_eol) g_string_append(out, eol);
  }
  g_string_free(tmp, TRUE);

  gboolean ok;
  int enc = book->csv_encoding;
  char *conv = NULL;
  gsize conv_len = 0;
  const char *bom = "";
  gsize bom_len = 0;
  if (enc == SH_ENC_CP1251) {
    conv = g_convert(out->str, out->len, "CP1251", "UTF-8", NULL, &conv_len, NULL);
    if (!conv) { enc = SH_ENC_UTF8_BOM; }
  } else if (enc == SH_ENC_UTF16LE || enc == SH_ENC_UTF16BE) {
    conv = g_convert(out->str, out->len, enc == SH_ENC_UTF16LE ? "UTF-16LE" : "UTF-16BE", "UTF-8", NULL, &conv_len, error);
    if (!conv) { g_string_free(out, TRUE); return FALSE; }
    bom = enc == SH_ENC_UTF16LE ? "\xFF\xFE" : "\xFE\xFF";
    bom_len = 2;
  }
  if (enc == SH_ENC_UTF8_BOM) { bom = "\xEF\xBB\xBF"; bom_len = 3; }
  GString *file = g_string_sized_new((conv ? conv_len : out->len) + bom_len);
  g_string_append_len(file, bom, bom_len);
  if (conv) g_string_append_len(file, conv, conv_len);
  else g_string_append_len(file, out->str, out->len);
  ok = g_file_set_contents(path, file->str, file->len, error);
  g_string_free(file, TRUE);
  g_string_free(out, TRUE);
  g_free(conv);
  return ok;
}
