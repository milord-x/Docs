#include "func.h"

static const char *sub(Ctx *x, const char *from, const char *to) { return x_strndup(x, from, to - from); }
static const char *at(const char *s, double n) {
  while (n >= 1 && *s) { s = g_utf8_next_char(s); n--; }
  return s;
}
static V own(Ctx *x, char *s) { V v = v_s(x_strndup(x, s, strlen(s))); g_free(s); return v; }

typedef struct { GString *g; const char *err; } Cat;

static gboolean cat_each(Ctx *x, const V *v, int from, gpointer data) {
  Cat *k = data;
  const char *s = to_str(x, v, &k->err);
  if (!k->err) g_string_append(k->g, s);
  return !k->err;
}
static V cat_done(Ctx *x, Cat *k) {
  const char *s = x_take(x, k->g);
  return k->err ? v_e(k->err) : strlen(s) > 32767 * 4 || g_utf8_strlen(s, -1) > 32767 ? v_e(E_VALUE) : v_s(s);
}
FN(f_concat) {
  Cat k = {g_string_new(NULL), NULL};
  for (int i = 0; i < n && !k.err; i++) x_each(x, &a[i], cat_each, &k);
  *o = cat_done(x, &k);
}
FN(f_textjoin) {
  FLAG(1, skip, TRUE);
  Arr *d = x_matrix(x, &a[0], o);
  if (!d) return;
  Cat k = {g_string_new(NULL), NULL};
  int cnt = 0;
  for (int i = 2; i < n && !k.err && !x->abort; i++) {
    Src s;
    if (a[i].t == SH_ERR) { k.err = a[i].s; break; }
    if (!src_init(x, &a[i], &s, o)) { k.err = o->s; break; }
    for (int r = 0; r < (skip ? s.urows : s.rows) && r < MAX(1, s.urows) && !k.err; r++)
      for (int c = 0; c < s.ucols && !k.err; c++) {
        V v = src_at(&s, r, c);
        const char *t = to_str(x, &v, &k.err);
        if (k.err || (skip && !*t)) continue;
        if (cnt) cat_each(x, &d->v[(cnt - 1) % (d->rows * d->cols)], FROM_ARR, &k);
        g_string_append(k.g, t);
        cnt++;
      }
  }
  *o = cat_done(x, &k);
}
FN(f_rept) {
  STR(0, s); NUM(1, k);
  k = trunc(k);
  FAIL_IF(k < 0 || k * g_utf8_strlen(s, -1) > 32767, E_VALUE);
  GString *g = g_string_new(NULL);
  if (*s) for (int i = 0; i < k; i++) g_string_append(g, s);
  *o = v_s(x_take(x, g));
}

FN(f_len) { STR(0, s); *o = v_n(g_utf8_strlen(s, -1)); }
FN(f_left) { STR(0, s); OPT(1, k, 1); FAIL_IF(k < 0, E_VALUE); *o = v_s(sub(x, s, at(s, trunc(k)))); }
FN(f_right) {
  STR(0, s); OPT(1, k, 1);
  FAIL_IF(k < 0, E_VALUE);
  *o = v_s(at(s, g_utf8_strlen(s, -1) - trunc(k)));
}
FN(f_mid) {
  STR(0, s); NUM(1, p); NUM(2, k);
  FAIL_IF(p < 1 || k < 0, E_VALUE);
  s = at(s, trunc(p) - 1);
  *o = v_s(sub(x, s, at(s, trunc(k))));
}
FN(f_replace) {
  STR(0, s); NUM(1, p); NUM(2, k); STR(3, t);
  FAIL_IF(p < 1 || k < 0, E_VALUE);
  const char *b = at(s, trunc(p) - 1);
  *o = v_s(x_printf(x, "%.*s%s%s", (int)(b - s), s, t, at(b, trunc(k))));
}
FN(f_substitute) {
  STR(0, s); STR(1, old); STR(2, new); OPT(3, which, 0);
  FAIL_IF(GIVEN(3) && which < 1, E_VALUE);
  if (!*old) RET(v_s(s));
  GString *g = g_string_new(NULL);
  int i = 0;
  for (const char *p; (p = strstr(s, old)); s = p + strlen(old)) {
    g_string_append_len(g, s, p - s);
    g_string_append(g, !GIVEN(3) || ++i == (int)which ? new : old);
  }
  g_string_append(g, s);
  *o = v_s(x_take(x, g));
}
FN(f_find) {
  STR(0, f); STR(1, s); OPT(2, p, 1);
  FAIL_IF(p < 1 || p > g_utf8_strlen(s, -1) + 1, E_VALUE);
  const char *h = strstr(at(s, trunc(p) - 1), f);
  *o = h ? v_n(g_utf8_strlen(s, h - s) + 1) : v_e(E_VALUE);
}
FN(f_search) {
  STR(0, f); STR(1, s); OPT(2, p, 1);
  FAIL_IF(p < 1 || p > g_utf8_strlen(s, -1) + 1, E_VALUE);
  const char *h = wild_find(f, at(s, trunc(p) - 1));
  *o = h ? v_n(g_utf8_strlen(s, h - s) + 1) : v_e(E_VALUE);
}
FN(f_exact) { STR(0, p); STR(1, q); *o = v_b(!strcmp(p, q)); }

FN(f_upper) { STR(0, s); *o = own(x, g_utf8_strup(s, -1)); }
FN(f_lower) { STR(0, s); *o = own(x, g_utf8_strdown(s, -1)); }
FN(f_proper) {
  STR(0, s);
  GString *g = g_string_new(NULL);
  for (gboolean in = FALSE; *s; s = g_utf8_next_char(s)) {
    gunichar u = g_utf8_get_char(s);
    gboolean al = g_unichar_isalpha(u);
    g_string_append_unichar(g, !al ? u : in ? g_unichar_tolower(u) : g_unichar_totitle(u));
    in = al;
  }
  *o = v_s(x_take(x, g));
}
FN(f_trim) {
  STR(0, s);
  GString *g = g_string_new(NULL);
  for (; *s; s++) if (*s != ' ' || (g->len && s[1] && s[1] != ' ')) g_string_append_c(g, *s);
  *o = v_s(x_take(x, g));
}
FN(f_clean) {
  STR(0, s);
  GString *g = g_string_new(NULL);
  for (; *s; s++) if ((guchar)*s >= 32) g_string_append_c(g, *s);
  *o = v_s(x_take(x, g));
}
FN(f_char) {
  NUM(0, d);
  FAIL_IF(d < 1 || d >= 256, E_VALUE);
  char b[2] = {(char)(int)d, 0};
  char *s = g_convert(b, 1, "UTF-8", "CP1251", NULL, NULL, NULL);
  *o = s ? own(x, s) : v_s("");
}
FN(f_code) {
  STR(0, s);
  FAIL_IF(!*s, E_VALUE);
  char *t = g_convert(s, g_utf8_next_char(s) - s, "CP1251", "UTF-8", NULL, NULL, NULL);
  *o = v_n(t && *t ? (guchar)*t : '?');
  g_free(t);
}
FN(f_unichar) {
  NUM(0, d);
  FAIL_IF(d < 1 || d >= 1114112, E_VALUE);
  gunichar u = (gunichar)d;
  FAIL_IF(u >= 0xD800 && u < 0xE000, E_NA);
  char b[8] = "";
  g_unichar_to_utf8(u, b);
  *o = v_s(x_strndup(x, b, strlen(b)));
}
FN(f_unicode) { STR(0, s); FAIL_IF(!*s, E_VALUE); *o = v_n(g_utf8_get_char(s)); }

static const char *format_code(Ctx *x, const char *f) {
  static const struct { const char *ru; char en; } map[] = {{"Д", 'D'}, {"М", 'M'}, {"Г", 'Y'}, {"Ч", 'h'}, {"С", 's'},
                                                            {"д", 'd'}, {"м", 'm'}, {"г", 'y'}, {"ч", 'h'}, {"с", 's'}};
  GString *g = g_string_new(NULL);
  gboolean dot = strchr(f, '.') != NULL, comma = od_decimal_point() == ',';
  for (const char *p = f; *p;) {
    if (*p == '"' || *p == '[') {
      const char *e = strchr(p + 1, *p == '"' ? '"' : ']');
      e = e ? e + 1 : p + strlen(p);
      g_string_append_len(g, p, e - p);
      p = e;
      continue;
    }
    if ((*p == '\\' || *p == '_' || *p == '*') && p[1]) {
      const char *e = g_utf8_next_char(p + 1);
      g_string_append_len(g, p, e - p);
      p = e;
      continue;
    }
    guint i = 0;
    while (i < G_N_ELEMENTS(map) && !g_str_has_prefix(p, map[i].ru)) i++;
    if (i < G_N_ELEMENTS(map)) { g_string_append_c(g, map[i].en); p += strlen(map[i].ru); continue; }
    int sp = *p == ' ' ? 1 : g_str_has_prefix(p, "\xc2\xa0") ? 2 : 0;
    if (sp && p > f && strchr("#0", p[-1]) && p[sp] && strchr("#0", p[sp])) { g_string_append_c(g, ','); p += sp; comma = TRUE; continue; }
    if (*p == ',' && !dot && comma) {
      int k = strspn(p + 1, "0#?");
      if (k && k != 3) { g_string_append_c(g, '.'); p++; continue; }
    }
    g_string_append_c(g, *p++);
  }
  return x_take(x, g);
}

FN(f_text) {
  V v = a[0];
  if (v.t == SH_ERR) RET(v);
  STR(1, f);
  double d = 0;
  if (v.t == SH_BOOL || to_num(&v, x->book->date1904, &d)) { STR(0, s); RET(v_s(s)); }
  if (!*f) RET(v_s(""));
  f = format_code(x, f);
  if (!strcmp(f, "@") || !g_ascii_strcasecmp(f, "General") || text_eq(f, "Основной")) { v = v_n(d); RET(v_s(fx_str(x, &v, o))); }
  FAIL_IF(sh_numfmt_is_date(f) && (d < 0 || d >= 2958466), E_VALUE);
  *o = own(x, sh_format_number(f, d, x->book->date1904, NULL));
}
static void fixed(Ctx *x, V *o, double v, double dec, gboolean group, const char *unit) {
  int d = (int)CLAMP(trunc(dec), -300, 127);
  v = fx_round(v, d, 0);
  GString *g = g_string_new(group ? "#,##0" : "0");
  for (int i = 0; i < d; i++) g_string_append(g, i ? "0" : ".0");
  if (*unit == '$') {
    g_string_prepend(g, "\\$");
    char *neg = g_strdup_printf(";(%s)", g->str);
    g_string_append(g, neg);
    g_free(neg);
  } else g_string_append(g, unit);
  *o = own(x, sh_format_number(g->str, v, FALSE, NULL));
  g_string_free(g, TRUE);
}
FN(f_fixed) { NUM(0, v); OPT(1, d, 2); FLAG(2, plain, FALSE); fixed(x, o, v, d, !plain, ""); }
FN(f_dollar) { NUM(0, v); OPT(1, d, 2); fixed(x, o, v, d, TRUE, sh_currency_text()); }
FN(f_value) { NUM(0, v); *o = v_n(v); }
FN(f_numbervalue) {
  STR(0, s); OPTS(1, dec, ""); OPTS(2, grp, "");
  GString *g = g_string_new(NULL);
  for (; *s; s = g_utf8_next_char(s)) {
    gunichar u = g_utf8_get_char(s);
    if (!g_unichar_isspace(u)) g_string_append_unichar(g, u);
  }
  if (GIVEN(1) || GIVEN(2)) {
    gunichar d = *dec ? g_utf8_get_char(dec) : (guchar)od_decimal_point(), q = g_utf8_get_char(*grp ? grp : od_thousands_sep());
    GString *t = g_string_new(NULL);
    gboolean seen = FALSE, bad = FALSE;
    for (const char *p = g->str; *p; p = g_utf8_next_char(p)) {
      gunichar u = g_utf8_get_char(p);
      if (u == d) { bad |= seen; seen = TRUE; g_string_append_c(t, '.'); }
      else if (u == q) bad |= seen;
      else if (u == '.' || u == ',') bad = TRUE;
      else g_string_append_unichar(t, u);
    }
    g_string_free(g, TRUE);
    g = t;
    if (bad) { g_string_free(g, TRUE); RET(v_e(E_VALUE)); }
  }
  double k = 1, v = 0;
  while (g->len && g->str[g->len - 1] == '%') { g_string_truncate(g, g->len - 1); k /= 100; }
  gboolean ok = !g->len || str_to_num(g->str, x->book->date1904, &v);
  g_string_free(g, TRUE);
  *o = ok ? v_n(v * k) : v_e(E_VALUE);
}

typedef struct { const char **v; int n; gboolean ci; } Delims;

static gboolean delims(Ctx *x, const V *v, gboolean ci, Delims *d, V *o) {
  Arr *m = x_matrix(x, v, o);
  if (!m) return FALSE;
  d->n = m->rows * m->cols;
  d->ci = ci;
  d->v = X_NEW(x, const char *, d->n);
  for (int i = 0; i < d->n; i++) if (!(d->v[i] = fx_str(x, &m->v[i], o))) return FALSE;
  return TRUE;
}
static int delim_at(const Delims *d, const char *s) {
  int best = -1;
  for (int i = 0; i < d->n; i++) {
    const char *p = s, *q = d->v[i];
    for (; *q && *p; p = g_utf8_next_char(p), q = g_utf8_next_char(q)) {
      gunichar u = g_utf8_get_char(p), w = g_utf8_get_char(q);
      if (d->ci ? g_unichar_tolower(u) != g_unichar_tolower(w) : u != w) break;
    }
    if (!*q) best = MAX(best, (int)(p - s));
  }
  return best;
}
static void before_after(Ctx *x, int n, V *a, V *o, gboolean after) {
  STR(0, s); OPT(2, inst, 1); FLAG(3, ci, FALSE); FLAG(4, to_end, FALSE);
  Delims d;
  if (!delims(x, &a[1], ci, &d, o)) return;
  int k = (int)CLAMP(trunc(inst), -100000, 100000), len = -1;
  FAIL_IF(!k || abs(k) > MAX(1, g_utf8_strlen(s, -1)), E_VALUE);
  const char *hit = NULL, *end = s + strlen(s);
  if (k > 0) {
    for (const char *p = s; *p || !*s; ) {
      len = delim_at(&d, p);
      if (len >= 0 && !--k) { hit = p; break; }
      if (!*p) break;
      p = len > 0 ? p + len : g_utf8_next_char(p);
    }
    if (!hit && to_end && k == 1) { hit = end; len = 0; }
  } else {
    const char *limit = end;
    for (const char *p = end;;) {
      len = delim_at(&d, p);
      if (len >= 0 && p + len <= limit) { limit = p; if (!++k) { hit = p; break; } }
      if (p == s) break;
      p = g_utf8_prev_char(p);
    }
    if (!hit && to_end && k == -1) { hit = s; len = 0; }
  }
  if (!hit) RET(GIVEN(5) ? a[5] : v_e(E_NA));
  *o = v_s(after ? hit + len : sub(x, s, hit));
}
FN(f_textbefore) { before_after(x, n, a, o, FALSE); }
FN(f_textafter) { before_after(x, n, a, o, TRUE); }

FN(f_textsplit) {
  STR(0, s);
  FLAG(3, skip, FALSE); FLAG(4, ci, FALSE);
  Delims c = {0}, r = {0};
  if (GIVEN(1) && !delims(x, &a[1], ci, &c, o)) return;
  if (GIVEN(2) && !delims(x, &a[2], ci, &r, o)) return;
  FAIL_IF(!c.n && !r.n, E_VALUE);
  for (int i = 0; i < c.n; i++) FAIL_IF(!*c.v[i], E_VALUE);
  for (int i = 0; i < r.n; i++) FAIL_IF(!*r.v[i], E_VALUE);
  typedef struct { int row, col; const char *s; } Part;
  GArray *v = g_array_new(FALSE, FALSE, sizeof(Part));
  int row = 0, col = 0, cols = 0;
  for (const char *p = s, *from = s;;) {
    int lr = *p ? delim_at(&r, p) : 0, lc = *p && lr < 0 ? delim_at(&c, p) : -1;
    if (lr < 0 && lc < 0) { p = g_utf8_next_char(p); continue; }
    if (p > from || !skip) {
      Part k = {row, col++, sub(x, from, p)};
      g_array_append_val(v, k);
      cols = MAX(cols, col);
    }
    if (!*p) break;
    if (lr >= 0 && (col || !skip)) { row++; col = 0; }
    p += MAX(lr, lc);
    from = p;
  }
  V pad = GIVEN(5) ? x_scalar(x, a[5]) : v_e(E_NA);
  Arr *m = x_arr(x, v->len ? g_array_index(v, Part, v->len - 1).row + 1 : 0, cols);
  for (int i = 0; i < m->rows * m->cols; i++) m->v[i] = pad;
  for (guint i = 0; i < v->len; i++) { Part *k = &g_array_index(v, Part, i); m->v[k->row * cols + k->col] = v_s(k->s); }
  g_array_free(v, TRUE);
  *o = v_arr(m);
}

#define S(name, fn, lo, hi) {name, fn, lo, hi, "s", 0}
const FnDef fx_text[] = {
  {"CONCAT", f_concat, 1, 254, "r", FX_XLFN}, S("CONCATENATE", f_concat, 1, 255), {"TEXTJOIN", f_textjoin, 3, 254, "rsr", FX_XLFN},
  S("TEXT", f_text, 2, 2), S("VALUE", f_value, 1, 1), {"NUMBERVALUE", f_numbervalue, 1, 3, "s", FX_XLFN}, S("FIXED", f_fixed, 1, 3),
  S("DOLLAR", f_dollar, 1, 2), S("LEN", f_len, 1, 1), S("LEFT", f_left, 1, 2), S("RIGHT", f_right, 1, 2), S("MID", f_mid, 3, 3),
  S("UPPER", f_upper, 1, 1), S("LOWER", f_lower, 1, 1), S("PROPER", f_proper, 1, 1), S("TRIM", f_trim, 1, 1),
  S("CLEAN", f_clean, 1, 1), S("FIND", f_find, 2, 3), S("SEARCH", f_search, 2, 3), S("SUBSTITUTE", f_substitute, 3, 4),
  S("REPLACE", f_replace, 4, 4), S("REPT", f_rept, 2, 2), S("EXACT", f_exact, 2, 2), S("CHAR", f_char, 1, 1), S("CODE", f_code, 1, 1),
  {"UNICHAR", f_unichar, 1, 1, "s", FX_XLFN}, {"UNICODE", f_unicode, 1, 1, "s", FX_XLFN},
  {"TEXTBEFORE", f_textbefore, 2, 6, "srssss", FX_XLFN}, {"TEXTAFTER", f_textafter, 2, 6, "srssss", FX_XLFN},
  {"TEXTSPLIT", f_textsplit, 2, 6, "srrssr", FX_XLFN | FX_DYN},
  {NULL}};
