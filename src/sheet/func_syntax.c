#include "func.h"

static gboolean is_ident(guchar ch) {
  return g_ascii_isalnum(ch) || ch == '_' || ch == '.' || ch == '?' || ch == '\\' || (ch & 0x80);
}

static int parse_cell(const char *s, int *r, int *c, int *ac, int *ar) {
  const char *p = s;
  *ac = *ar = 0;
  if (*p == '$') { *ac = 1; p++; }
  int col = 0, nl = 0;
  while (g_ascii_isalpha(*p)) {
    if (++nl > 3) return 0;
    col = col * 26 + (g_ascii_toupper(*p) - 'A' + 1);
    p++;
  }
  if (!nl) return 0;
  if (*p == '$') { *ar = 1; p++; }
  if (!g_ascii_isdigit(*p)) return 0;
  long row = 0;
  while (g_ascii_isdigit(*p)) {
    row = row * 10 + (*p - '0');
    if (row > SH_MAX_ROWS) return 0;
    p++;
  }
  if (row < 1 || col > SH_MAX_COLS) return 0;
  *r = (int)row - 1;
  *c = col - 1;
  return p - s;
}

static int parse_col(const char *s, int *c, int *ac) {
  const char *p = s;
  *ac = 0;
  if (*p == '$') { *ac = 1; p++; }
  int col = 0, nl = 0;
  while (g_ascii_isalpha(*p)) {
    if (++nl > 3) return 0;
    col = col * 26 + (g_ascii_toupper(*p) - 'A' + 1);
    p++;
  }
  if (!nl || col > SH_MAX_COLS || g_ascii_isdigit(*p) || *p == '$') return 0;
  *c = col - 1;
  return p - s;
}

static int parse_rownum(const char *s, int *r, int *ar) {
  const char *p = s;
  *ar = 0;
  if (*p == '$') { *ar = 1; p++; }
  long row = 0;
  int nd = 0;
  while (g_ascii_isdigit(*p)) {
    row = row * 10 + (*p - '0');
    if (row > SH_MAX_ROWS) return 0;
    p++; nd++;
  }
  if (!nd || row < 1) return 0;
  *r = (int)row - 1;
  return p - s;
}

static void ref_normalize(FxRef *f) {
  if (f->r1 > f->r2) {
    int t = f->r1; f->r1 = f->r2; f->r2 = t;
    int a = (f->abs & A_R1) ? A_R2 : 0, b = (f->abs & A_R2) ? A_R1 : 0;
    f->abs = (f->abs & ~(A_R1 | A_R2)) | a | b;
  }
  if (f->c1 > f->c2) {
    int t = f->c1; f->c1 = f->c2; f->c2 = t;
    int a = (f->abs & A_C1) ? A_C2 : 0, b = (f->abs & A_C2) ? A_C1 : 0;
    f->abs = (f->abs & ~(A_C1 | A_C2)) | a | b;
  }
}

int fx_parse_refpart(const char *s, FxRef *f) {
  int r1, c1, r2, c2, a, b, m;
  int n = parse_cell(s, &r1, &c1, &a, &b);
  memset(f, 0, sizeof *f);
  if (n) {
    f->kind = R_CELL;
    f->r1 = f->r2 = r1; f->c1 = f->c2 = c1;
    f->abs = (a ? A_C1 | A_C2 : 0) | (b ? A_R1 | A_R2 : 0);
    if (s[n] == ':' && (m = parse_cell(s + n + 1, &r2, &c2, &a, &b)) && !is_ident(s[n + 1 + m]) &&
        s[n + 1 + m] != '(' && s[n + 1 + m] != '!') {
      f->kind = R_RANGE;
      f->r2 = r2; f->c2 = c2;
      f->abs = (f->abs & (A_C1 | A_R1)) | (a ? A_C2 : 0) | (b ? A_R2 : 0);
      n += 1 + m;
      ref_normalize(f);
    }
    return n;
  }
  if ((n = parse_col(s, &c1, &a)) && s[n] == ':' && (m = parse_col(s + n + 1, &c2, &b))) {
    *f = (FxRef){.kind = R_COLS, 0, c1, SH_MAX_ROWS - 1, c2, (a ? A_C1 : 0) | (b ? A_C2 : 0) | A_R1 | A_R2, NULL, NULL, FALSE};
    ref_normalize(f);
    return n + 1 + m;
  }
  if ((n = parse_rownum(s, &r1, &a)) && s[n] == ':' && (m = parse_rownum(s + n + 1, &r2, &b))) {
    *f = (FxRef){.kind = R_ROWS, r1, 0, r2, SH_MAX_COLS - 1, (a ? A_R1 : 0) | (b ? A_R2 : 0) | A_C1 | A_C2, NULL, NULL, FALSE};
    ref_normalize(f);
    return n + 1 + m;
  }
  return 0;
}

static gboolean ref_at(const char *s, FxRef *f, int *len) {
  int n = fx_parse_refpart(s, f);
  *len = n;
  return n && !is_ident(s[n]) && s[n] != '(' && s[n] != '!' && s[n] != '[';
}

static const char *const err_lits[] = {"#DIV/0!", "#VALUE!", "#REF!", "#NAME?", "#NUM!", "#N/A", "#NULL!",
                                       "#GETTING_DATA", "#SPILL!", "#CALC!", "#FIELD!", "#BLOCKED!", "#CONNECT!",
                                       "#UNKNOWN!", "#BUSY!", "#EXTERNAL!", "#PYTHON!", "#TIMEOUT!"};

static int parse_err(const char *s, const char **lit) {
  for (guint i = 0; i < G_N_ELEMENTS(err_lits); i++) {
    size_t n = strlen(err_lits[i]);
    if (!g_ascii_strncasecmp(s, err_lits[i], n)) { *lit = err_lits[i]; return n; }
  }
  return 0;
}

static int quoted(Arena *ar, const char *f, int p, const char **out) {
  char q = f[p];
  int e = p + 1, n = 0;
  for (; f[e]; e++) if (f[e] == q) { if (f[e + 1] == q) e++; else break; }
  if (!f[e]) return -1;
  if (out) {
    char *s = ar_alloc(ar, e - p);
    for (int i = p + 1; i < e; i++) { s[n++] = f[i]; if (f[i] == q) i++; }
    *out = s;
  }
  return e + 1;
}

static int bracketed(const char *f, int p) {
  int depth = 0;
  for (int i = p; f[i]; i++) {
    if (f[i] == '\'' && f[i + 1] && i > p) { i++; continue; }
    if (f[i] == '[') depth++;
    else if (f[i] == ']' && !--depth) return i + 1;
  }
  return -1;
}

static int lex_ref_body(Arena *ar, const char *f, int p, FxTok *t) {
  const char *lit, *sheet = t->ref.sheet, *sheet2 = t->ref.sheet2;
  gboolean ext = t->ref.ext;
  int n;
  t->body = p;
  if (f[p] == '#' && (n = parse_err(f + p, &lit))) {
    t->type = T_ERR;
    t->str = lit;
    return p + n;
  }
  gboolean ok = ref_at(f + p, &t->ref, &n);
  t->ref.sheet = sheet; t->ref.sheet2 = sheet2; t->ref.ext = ext;
  if (ok) { t->type = T_REF; return p + n; }
  int q = p;
  while (is_ident(f[q])) q++;
  if (q == p || f[q] == '(') { t->type = T_OTHER; return q; }
  t->type = T_NAME;
  t->str = ar_strndup(ar, f + p, q - p);
  return q;
}

static void set_sheet(Arena *ar, FxTok *t, const char *s) {
  const char *colon = strchr(s, ':');
  if (strchr(s, '[')) { t->ref.ext = TRUE; t->ref.sheet = s; }
  else if (colon) {
    t->ref.sheet = ar_strndup(ar, s, colon - s);
    t->ref.sheet2 = colon + 1;
  } else t->ref.sheet = s;
}

static int lex_ident(Arena *ar, const char *f, int p, FxTok *t) {
  int q = p, n, r, c, a, b;
  while (is_ident(f[q])) q++;
  if (f[q] == '!' && q > p) {
    set_sheet(ar, t, ar_strndup(ar, f + p, q - p));
    return lex_ref_body(ar, f, q + 1, t);
  }
  if (f[q] == ':' && q > p && parse_cell(f + p, &r, &c, &a, &b) != q - p) {
    int e = q + 1;
    while (is_ident(f[e])) e++;
    if (f[e] == '!' && e > q + 1) {
      set_sheet(ar, t, ar_strndup(ar, f + p, e - p));
      return lex_ref_body(ar, f, e + 1, t);
    }
  }
  if (ref_at(f + p, &t->ref, &n)) { t->type = T_REF; t->body = p; return p + n; }
  memset(&t->ref, 0, sizeof t->ref);
  if (g_ascii_isdigit(f[p]) || f[p] == '.') {
    int e = p;
    while (g_ascii_isdigit(f[e])) e++;
    if (f[e] == '.') { e++; while (g_ascii_isdigit(f[e])) e++; }
    if ((f[e] == 'e' || f[e] == 'E') &&
        (g_ascii_isdigit(f[e + 1]) || ((f[e + 1] == '+' || f[e + 1] == '-') && g_ascii_isdigit(f[e + 2])))) {
      e += 2;
      while (g_ascii_isdigit(f[e])) e++;
    }
    if (e == p + 1 && f[p] == '.') { t->type = T_OTHER; return e; }
    t->type = T_NUM;
    t->num = g_ascii_strtod(f + p, NULL);
    return e;
  }
  if (q == p) { t->type = T_OTHER; return p + 1; }
  if (f[q] == '[') {
    int e = bracketed(f, q);
    if (e > 0) {
      t->type = T_TABLE;
      t->str = ar_strndup(ar, f + p, q - p);
      t->spec = ar_strndup(ar, f + q + 1, e - q - 2);
      return e;
    }
  }
  char *name = ar_strndup(ar, f + p, q - p);
  if (f[q] == '(') {
    t->type = T_FUNC;
    for (char *s = name; *s; s++) *s = g_ascii_toupper(*s);
    for (gboolean more = TRUE; more;) {
      more = FALSE;
      static const char *const pre[] = {"_XLFN.", "_XLWS.", "_XLL.", "_XLPM.", "_XLOP.", "_XLUDF."};
      for (guint i = 0; i < G_N_ELEMENTS(pre); i++)
        if (g_str_has_prefix(name, pre[i])) { name += strlen(pre[i]); more = TRUE; }
    }
    t->str = name;
  } else if (!g_ascii_strcasecmp(name, "TRUE") || !g_ascii_strcasecmp(name, "FALSE")) {
    t->type = T_BOOL;
    t->num = g_ascii_toupper(name[0]) == 'T';
  } else {
    t->type = T_NAME;
    if (!g_ascii_strncasecmp(name, "_xlpm.", 6) || !g_ascii_strncasecmp(name, "_xlop.", 6)) name += 6;
    else if (!g_ascii_strncasecmp(name, "_xleta.", 7)) name += 7;
    t->str = name;
  }
  return q;
}

FxTok *fx_tokens(Arena *ar, const char *f, int *count) {
  int cap = 16, cnt = 0, p = 0;
  FxTok *v = ar_alloc(ar, cap * sizeof *v);
  gboolean ws = FALSE;
  for (;;) {
    guchar ch = f[p];
    if (g_ascii_isspace(ch)) { p++; ws = TRUE; continue; }
    if (cnt == cap) {
      FxTok *w = ar_alloc(ar, 2 * cap * sizeof *w);
      memcpy(w, v, cnt * sizeof *w);
      v = w;
      cap *= 2;
    }
    FxTok *t = &v[cnt++];
    t->start = t->body = t->end = p;
    t->ws = ws;
    ws = FALSE;
    if (!ch) break;
    const char *lit;
    int n;
    if (ch == '"') {
      n = quoted(ar, f, p, &t->str);
      t->type = n < 0 ? T_OTHER : T_STR;
      p = n < 0 ? p + (int)strlen(f + p) : n;
    } else if (ch == '#') {
      if ((n = parse_err(f + p, &lit))) { t->type = T_ERR; t->str = lit; p += n; }
      else { t->type = T_OP; t->op = '#'; p++; }
    } else if (ch == '\'') {
      const char *s;
      n = quoted(ar, f, p, &s);
      if (n > 0 && f[n] == '!') { set_sheet(ar, t, s); p = lex_ref_body(ar, f, n + 1, t); }
      else { t->type = T_OTHER; p = n < 0 ? p + (int)strlen(f + p) : n; }
    } else if (ch == '[') {
      n = bracketed(f, p);
      if (n < 0) { t->type = T_OTHER; p += strlen(f + p); goto next; }
      int q = n;
      while (is_ident(f[q])) q++;
      if (f[q] == '!') {
        t->ref.ext = TRUE;
        t->ref.sheet = ar_strndup(ar, f + p, q - p);
        p = lex_ref_body(ar, f, q + 1, t);
      } else {
        t->type = T_TABLE;
        t->spec = ar_strndup(ar, f + p + 1, n - p - 2);
        p = n;
      }
    } else if (is_ident(ch) || ch == '$') {
      p = lex_ident(ar, f, p, t);
    } else if ((ch == '<' && (f[p + 1] == '>' || f[p + 1] == '=')) || (ch == '>' && f[p + 1] == '=')) {
      t->type = T_OP;
      t->op = ch == '>' ? 'g' : f[p + 1] == '>' ? 'n' : 'l';
      p += 2;
    } else if (strchr("+-*/^&=<>%@:", ch)) { t->type = T_OP; t->op = ch; p++; }
    else {
      const char *k = strchr("(){},;", ch);
      static const int ty[] = {T_LP, T_RP, T_LB, T_RB, T_COMMA, T_SEMI};
      t->type = k ? ty[k - "(){},;"] : T_OTHER;
      p++;
    }
  next:
    t->end = p;
  }
  *count = cnt;
  return v;
}

static const char *unescape_col(Arena *ar, const char *s, int n) {
  char *o = ar_alloc(ar, n + 1);
  int k = 0;
  for (int i = 0; i < n; i++) {
    if (s[i] == '\'' && i + 1 < n) i++;
    o[k++] = s[i];
  }
  return g_strstrip(o);
}

static int table_item(const char *s, int n) {
  static const struct { const char *name; int bit; } items[] = {
    {"#All", TB_ALL}, {"#Data", TB_DATA}, {"#Headers", TB_HEAD}, {"#Totals", TB_TOTALS}, {"#This Row", TB_THIS}};
  for (guint i = 0; i < G_N_ELEMENTS(items); i++)
    if ((int)strlen(items[i].name) == n && !g_ascii_strncasecmp(s, items[i].name, n)) return items[i].bit;
  return 0;
}

gboolean fx_table_spec(Arena *ar, const char *s, TableSpec *t) {
  *t = (TableSpec){0};
  while (*s == ' ') s++;
  if (*s == '@') { t->items = TB_THIS; s++; }
  while (*s == ' ') s++;
  if (!*s) return TRUE;
  if (*s != '[') {
    int n = strlen(s);
    while (n && s[n - 1] == ' ') n--;
    if (*s == '#') return !t->items && (t->items = table_item(s, n));
    t->c1 = t->c2 = unescape_col(ar, s, n);
    return TRUE;
  }
  char sep = ',';
  while (*s) {
    int e = *s == '[' ? bracketed(s, 0) : -1;
    if (e < 0) return FALSE;
    const char *in = s + 1;
    int n = e - 2;
    if (*in == '#') {
      int b = sep == ',' ? table_item(in, n) : 0;
      if (!b) return FALSE;
      t->items |= b;
    } else if (sep == ':') {
      if (!t->c1) return FALSE;
      t->c2 = unescape_col(ar, in, n);
    } else if (t->c1) return FALSE;
    else t->c1 = t->c2 = unescape_col(ar, in, n);
    s += e;
    while (*s == ' ') s++;
    if (!*s) break;
    if (*s != ',' && *s != ':') return FALSE;
    sep = *s++;
    while (*s == ' ') s++;
    if (!*s) return FALSE;
  }
  return TRUE;
}

static void put_cell(GString *g, int r, int c, gboolean ar, gboolean ac, gboolean row, gboolean col) {
  if (col) {
    char b[8];
    sh_col_name(c, b);
    if (ac) g_string_append_c(g, '$');
    g_string_append(g, b);
  }
  if (row) {
    if (ar) g_string_append_c(g, '$');
    g_string_append_printf(g, "%d", r + 1);
  }
}

static void put_ref(GString *g, const FxRef *f) {
  gboolean row = f->kind != R_COLS, col = f->kind != R_ROWS;
  put_cell(g, f->r1, f->c1, f->abs & A_R1, f->abs & A_C1, row, col);
  if (f->kind == R_CELL) return;
  g_string_append_c(g, ':');
  put_cell(g, f->r2, f->c2, f->abs & A_R2, f->abs & A_C2, row, col);
}

typedef gboolean (*RefEdit)(FxRef *f, gpointer data);

static char *rewrite(const char *formula, RefEdit edit, gpointer data) {
  if (!formula) return NULL;
  Arena ar = {0};
  int n, pos = 0;
  FxTok *t = fx_tokens(&ar, formula, &n);
  GString *g = g_string_new(NULL);
  for (; t->type != T_END; t++) {
    if (t->type != T_REF) continue;
    g_string_append_len(g, formula + pos, t->body - pos);
    FxRef f = t->ref;
    if (edit(&f, data)) put_ref(g, &f);
    else g_string_append(g, E_REF);
    pos = t->end;
  }
  g_string_append(g, formula + pos);
  ar_free(&ar);
  return g_string_free(g, FALSE);
}

static gboolean edit_offset(FxRef *f, gpointer data) {
  const int *d = data;
  if (f->kind != R_COLS) {
    if (!(f->abs & A_R1)) f->r1 += d[0];
    if (!(f->abs & A_R2)) f->r2 += d[0];
  }
  if (f->kind != R_ROWS) {
    if (!(f->abs & A_C1)) f->c1 += d[1];
    if (!(f->abs & A_C2)) f->c2 += d[1];
  }
  if (f->kind != R_CELL) ref_normalize(f);
  return f->r1 >= 0 && f->r2 < SH_MAX_ROWS && f->c1 >= 0 && f->c2 < SH_MAX_COLS &&
         f->r2 >= 0 && f->r1 < SH_MAX_ROWS && f->c2 >= 0 && f->c1 < SH_MAX_COLS;
}

char *sh_formula_offset(const char *formula, int dr, int dc) {
  int d[2] = {dr, dc};
  return rewrite(formula, edit_offset, d);
}

typedef struct { const char *target; gboolean home, rows; int at, n; } Adjust;

static gboolean adj_span(int *a, int *b, int at, int n, int max) {
  if (n > 0) {
    if (*a >= at) *a += n;
    if (*b >= at) *b += n;
    if (*a >= max) return FALSE;
    if (*b >= max) *b = max - 1;
    return TRUE;
  }
  int d = -n, e = at + d - 1;
  if (*a >= at && *b <= e) return FALSE;
  int na = *a < at ? *a : *a > e ? *a - d : at;
  int nb = *b < at ? *b : *b > e ? *b - d : at - 1;
  *a = na; *b = nb;
  return TRUE;
}

static gboolean edit_adjust(FxRef *f, gpointer data) {
  Adjust *j = data;
  if (f->ext || (f->sheet2 && !text_eq(f->sheet, f->sheet2))) return TRUE;
  if (f->sheet ? !text_eq(f->sheet, j->target) : !j->home) return TRUE;
  if (j->rows ? f->r1 == 0 && f->r2 == SH_MAX_ROWS - 1 : f->c1 == 0 && f->c2 == SH_MAX_COLS - 1) return TRUE;
  if (j->rows) return f->kind == R_COLS || adj_span(&f->r1, &f->r2, j->at, j->n, SH_MAX_ROWS);
  return f->kind == R_ROWS || adj_span(&f->c1, &f->c2, j->at, j->n, SH_MAX_COLS);
}

char *sh_formula_adjust(const char *formula, const char *target, gboolean home_is_target,
                        gboolean rows, int at, int n) {
  Adjust j = {target ? target : "", home_is_target, rows, at, n};
  if (!n) return g_strdup(formula);
  return rewrite(formula, edit_adjust, &j);
}

static void put_sheet(GString *g, const char *a, const char *b) {
  gboolean q = fx_sheet_needs_quotes(a) || (b && fx_sheet_needs_quotes(b));
  if (q) g_string_append_c(g, '\'');
  for (int k = 0; k < 2; k++) {
    const char *s = k ? b : a;
    if (!s) break;
    if (k) g_string_append_c(g, ':');
    for (; *s; s++) { if (*s == '\'') g_string_append_c(g, '\''); g_string_append_c(g, *s); }
  }
  g_string_append(g, q ? "'!" : "!");
}

char *sh_formula_rename(const char *formula, const char *from, const char *to) {
  if (!formula) return NULL;
  Arena ar = {0};
  int n, pos = 0;
  FxTok *t = fx_tokens(&ar, formula, &n);
  GString *g = g_string_new(NULL);
  for (; t->type != T_END; t++) {
    const FxRef *f = &t->ref;
    if (!f->sheet || f->ext || t->body <= t->start) continue;
    gboolean a = text_eq(f->sheet, from), b = f->sheet2 && text_eq(f->sheet2, from);
    if (!a && !b) continue;
    g_string_append_len(g, formula + pos, t->start - pos);
    put_sheet(g, a ? to : f->sheet, b ? to : f->sheet2);
    pos = t->body;
  }
  g_string_append(g, formula + pos);
  ar_free(&ar);
  return g_string_free(g, FALSE);
}

char *sh_sheet_quoted(const char *name) {
  GString *g = g_string_new(NULL);
  put_sheet(g, name, NULL);
  g_string_truncate(g, g->len - 1);
  return g_string_free(g, FALSE);
}

gboolean fx_sheet_needs_quotes(const char *name) {
  if (!*name || g_ascii_isdigit(*name) || *name == '.') return TRUE;
  for (const char *p = name; *p; p = g_utf8_next_char(p)) {
    gunichar u = g_utf8_get_char(p);
    if (!g_unichar_isalnum(u) && u != '_' && u != '.') return TRUE;
  }
  int r, c, n = sh_parse_ref(name, &r, &c);
  if (n && !name[n]) return TRUE;
  const char *p = name;
  if (g_ascii_toupper(*p) == 'R') { p++; while (g_ascii_isdigit(*p)) p++; }
  if (g_ascii_toupper(*p) == 'C') { p++; while (g_ascii_isdigit(*p)) p++; }
  return !*p;
}

typedef struct { const char *f; FxTok *t; int n; GString *g; gboolean write; const char *const *params; } Conv;

static int match_paren(const FxTok *t, int i) {
  for (int d = 0; t[i].type != T_END; i++) {
    if (t[i].type == T_LP) d++;
    else if (t[i].type == T_RP && !--d) return i + 1;
  }
  return i;
}

static gboolean is_op(const FxTok *t, char op) { return t->type == T_OP && t->op == op; }

static int operand_end(const FxTok *t, int i, gboolean hash) {
  for (;;) {
    int e = i;
    if (t[i].type == T_FUNC) e = match_paren(t, i + 1);
    else if (t[i].type == T_LP) e = match_paren(t, i);
    else if (t[i].type == T_REF || t[i].type == T_NAME || t[i].type == T_TABLE) e = i + 1;
    if (e == i) return i;
    if (hash && is_op(&t[e], '#')) e++;
    if (!hash || !is_op(&t[e], ':') || operand_end(t, e + 1, FALSE) == e + 1) return e;
    i = e + 1;
  }
}

const char *const *fx_params(Arena *ar, const FxTok *t, int n) {
  const char **v = ar_alloc(ar, (n + 1) * sizeof *v);
  int cnt = 0;
  for (int i = 0; i < n; i++) {
    if (t[i].type != T_FUNC) continue;
    gboolean let = !strcmp(t[i].str, "LET");
    if (!let && strcmp(t[i].str, "LAMBDA")) continue;
    int end = match_paren(t, i + 1), arg = 0, depth = 0;
    for (int k = i + 1; k < end; k++) {
      if (t[k].type == T_LP || t[k].type == T_LB) depth++;
      else if (t[k].type == T_RP || t[k].type == T_RB) depth--;
      else if (t[k].type == T_COMMA && depth == 1) arg++;
      else if (t[k].type == T_NAME && depth == 1 && t[k + 1].type == T_COMMA && (!let || arg % 2 == 0) &&
               (t[k - 1].type == T_COMMA || t[k - 1].type == T_LP)) v[cnt++] = t[k].str;
      else if (t[k].type == T_TABLE && !t[k].str && !let && depth == 1 && t[k + 1].type == T_COMMA &&
               (t[k - 1].type == T_COMMA || t[k - 1].type == T_LP)) v[cnt++] = t[k].spec;
    }
  }
  return cnt ? (const char *const *)v : NULL;
}

static gboolean is_param(const Conv *k, const char *s) {
  if (k->params) for (int i = 0; k->params[i]; i++) if (text_eq(k->params[i], s)) return TRUE;
  return FALSE;
}

static void conv_table(Conv *k, const FxTok *t) {
  static const char this_row[] = "[#This Row]";
  const char *s = t->spec;
  if (t->str) g_string_append(k->g, t->str);
  if (k->write && *s == '@') {
    for (s++; *s == ' '; s++) ;
    if (!*s) g_string_append(k->g, this_row);
    else if (*s == '[') g_string_append_printf(k->g, "[%s,%s]", this_row, s);
    else g_string_append_printf(k->g, "[%s,[%s]]", this_row, s);
  } else if (!k->write && !g_ascii_strcasecmp(s, "#This Row")) {
    g_string_append(k->g, "[@]");
  } else if (!k->write && !g_ascii_strncasecmp(s, this_row, sizeof this_row - 1) && s[sizeof this_row - 1] == ',' &&
             !strstr(s + sizeof this_row, "[#")) {
    s += sizeof this_row;
    while (*s == ' ') s++;
    int n = strlen(s);
    gboolean simple = n > 2 && *s == '[' && bracketed(s, 0) == n;
    for (int i = 1; simple && i < n - 1; i++)
      if (!g_ascii_isalnum(s[i]) && s[i] != '_' && !(s[i] & 0x80)) simple = FALSE;
    g_string_append_printf(k->g, simple ? "[@%.*s]" : "[@%.*s]", simple ? n - 2 : n, simple ? s + 1 : s);
  } else g_string_append_printf(k->g, "[%s]", s);
}

static gboolean fn_argument(const FxTok *t, int i) {
  if (t[i + 1].type != T_COMMA && t[i + 1].type != T_RP) return FALSE;
  char *up = g_ascii_strup(t[i].str, -1);
  gboolean fn = fx_find(up) != NULL;
  g_free(up);
  if (!fn || !i || (t[i - 1].type != T_COMMA && t[i - 1].type != T_LP)) return FALSE;
  for (int depth = 0, k = i - 1; k > 0; k--) {
    if (t[k].type == T_RP || t[k].type == T_RB) depth++;
    else if ((t[k].type == T_LP || t[k].type == T_LB) && depth-- == 0) {
      const FnDef *f = t[k - 1].type == T_FUNC ? fx_find(t[k - 1].str) : NULL;
      return f && f->flags & FX_HOF;
    }
  }
  return FALSE;
}

static void conv(Conv *k, int i, int end, int pos) {
  const FxTok *t = k->t;
  while (i < end) {
    g_string_append_len(k->g, k->f + pos, t[i].start - pos);
    if (k->write && is_op(&t[i], '@')) {
      int e = operand_end(t, i + 1, TRUE);
      if (e > i + 1) {
        gboolean paren = t[i + 1].type == T_LP && match_paren(t, i + 1) == e;
        g_string_append(k->g, "_xlfn.SINGLE(");
        conv(k, i + 1 + paren, e - paren, t[i + 1 + paren].start);
        g_string_append_c(k->g, ')');
        i = e;
        pos = t[e - 1].end;
        continue;
      }
    }
    if (k->write) {
      int e = operand_end(t, i, FALSE);
      if (e > i && is_op(&t[e], '#')) {
        g_string_append(k->g, "_xlfn.ANCHORARRAY(");
        const FxTok save = t[e];
        k->t[e].type = T_OTHER;
        conv(k, i, e, t[i].start);
        k->t[e] = save;
        g_string_append_c(k->g, ')');
        i = e + 1;
        pos = t[e].end;
        continue;
      }
    }
    pos = t[i].end;
    switch (t[i].type) {
    case T_FUNC:
      if (!k->write && (!strcmp(t[i].str, "SINGLE") || !strcmp(t[i].str, "ANCHORARRAY"))) {
        gboolean at = t[i].str[0] == 'S';
        int e = match_paren(t, i + 1), last = t[e - 1].type == T_RP ? e - 1 : e;
        gboolean bare = operand_end(t, i + 2, TRUE) == last && last > i + 2;
        if (at) g_string_append_c(k->g, '@');
        if (!bare) g_string_append_c(k->g, '(');
        conv(k, i + 2, last, t[i + 1].end);
        if (!bare) g_string_append_c(k->g, ')');
        if (!at) g_string_append_c(k->g, '#');
        i = e;
        pos = t[e - 1].end;
        continue;
      }
      if (k->write) g_string_append(k->g, is_param(k, t[i].str) ? "_xlpm." : fx_prefix(t[i].str));
      g_string_append_len(k->g, k->f + t[i].end - strlen(t[i].str), strlen(t[i].str));
      break;
    case T_NAME:
      if (t[i].ref.sheet) goto plain;
      if (!k->write && !g_ascii_strncasecmp(k->f + t[i].start, "_xlop.", 6)) { g_string_append_printf(k->g, "[%s]", t[i].str); break; }
      if (k->write && is_param(k, t[i].str)) g_string_append(k->g, "_xlpm.");
      else if (k->write && fn_argument(t, i)) g_string_append(k->g, "_xleta.");
      g_string_append(k->g, t[i].str);
      break;
    case T_TABLE:
      if (k->write && !t[i].str && is_param(k, t[i].spec)) g_string_append_printf(k->g, "_xlop.%s", t[i].spec);
      else conv_table(k, &t[i]);
      break;
    default:
    plain:
      g_string_append_len(k->g, k->f + t[i].start, t[i].end - t[i].start);
    }
    i++;
  }
}

static char *convert(const char *formula, gboolean write) {
  Arena ar = {0};
  Conv k = {.f = formula, .g = g_string_new(NULL), .write = write};
  k.t = fx_tokens(&ar, formula, &k.n);
  if (write) k.params = fx_params(&ar, k.t, k.n);
  conv(&k, 0, k.n - 1, 0);
  if (k.n > 1) g_string_append(k.g, formula + k.t[k.n - 2].end);
  ar_free(&ar);
  return g_string_free(k.g, FALSE);
}

char *sh_formula_from_xlsx(const char *formula) {
  if (!formula) return NULL;
  if (*formula == '=') formula++;
  if (!strstr(formula, "_xl") && !strstr(formula, "#This Row")) return g_strdup(formula);
  return convert(formula, FALSE);
}

char *sh_formula_to_xlsx(const char *formula) {
  if (!formula) return NULL;
  if (*formula == '=') formula++;
  return convert(formula, TRUE);
}

static const struct { const char *ru, *en; } ru_errors[] = {
  {"#ДЕЛ/0!", "#DIV/0!"}, {"#ЗНАЧ!", "#VALUE!"}, {"#ССЫЛКА!", "#REF!"}, {"#ИМЯ?", "#NAME?"}, {"#ЧИСЛО!", "#NUM!"},
  {"#Н/Д", "#N/A"}, {"#ПУСТО!", "#NULL!"}, {"#ПЕРЕНОС!", "#SPILL!"}, {"#ВЫЧИСЛ!", "#CALC!"}};
static const struct { const char *ru, *en; } ru_items[] = {
  {"#Все", "#All"}, {"#Данные", "#Data"}, {"#Заголовки", "#Headers"}, {"#Итоги", "#Totals"}, {"#Эта строка", "#This Row"}};

static gboolean has_prefix_ci(const char *s, const char *pre) {
  char *a = g_utf8_strup(s, MIN(strlen(s), strlen(pre))), *b = g_utf8_strup(pre, -1);
  gboolean r = !strcmp(a, b);
  g_free(a); g_free(b);
  return r;
}

static void put_brackets(GString *g, const char *s, int n) {
  for (int i = 0; i < n; i++) {
    if (s[i] == '\'' && i + 1 < n) { g_string_append_len(g, s + i++, 2); continue; }
    if (s[i] == ';' && i && s[i - 1] == ']') { g_string_append_c(g, ','); continue; }
    if (s[i] == '#') {
      guint k = 0;
      for (; k < G_N_ELEMENTS(ru_items); k++) {
        int len = strlen(ru_items[k].ru);
        if (i + len < n && s[i + len] == ']' && has_prefix_ci(s + i, ru_items[k].ru)) {
          g_string_append(g, ru_items[k].en);
          i += len - 1;
          break;
        }
      }
      if (k < G_N_ELEMENTS(ru_items)) continue;
    }
    g_string_append_c(g, s[i]);
  }
}

static int skip_verbatim(const char *s, int p) {
  int e = s[p] == '[' ? bracketed(s, p) : quoted(NULL, s, p, NULL);
  return e < 0 ? p + (int)strlen(s + p) : e;
}

static char *from_input(const char *text, gboolean ru) {
  if (!text || !g_utf8_validate(text, -1, NULL)) return g_strdup(text ? text : "");
  while (g_ascii_isspace(*text)) text++;
  if (*text == '=') text++;
  char *s = g_strchomp(g_strdup(text));
  gboolean semi = FALSE;
  for (int p = 0, br = 0; s[p]; p++) {
    if (s[p] == '"' || s[p] == '\'' || s[p] == '[') { p = skip_verbatim(s, p) - 1; continue; }
    if (s[p] == '{') br++;
    else if (s[p] == '}') br--;
    else if (s[p] == ';' && br <= 0) semi = TRUE;
  }
  GString *g = g_string_new(NULL);
  int depth = 0;
  int brace = 0;
  for (int p = 0; s[p];) {
    guchar ch = s[p];
    if (ch == '"' || ch == '\'' || ch == '[') {
      int e = skip_verbatim(s, p);
      if (ch == '[') put_brackets(g, s + p, e - p);
      else g_string_append_len(g, s + p, e - p);
      if (ch == '"' && quoted(NULL, s, p, NULL) < 0) g_string_append_c(g, '"');
      p = e;
    } else if (ch == '{') {
      brace = ru ? 2 : 1;
      for (int q = p; s[q] && s[q] != '}'; q++) {
        if (s[q] == '"') q = skip_verbatim(s, q) - 1;
        else if (s[q] == ':') brace = 2;
      }
      g_string_append_c(g, s[p++]);
    } else if (ch == '}') { brace = 0; g_string_append_c(g, s[p++]); }
    else if (ch == '(') {
      depth++;
      g_string_append_c(g, s[p++]);
    } else if (ch == ')') {
      if (depth) depth--;
      g_string_append_c(g, s[p++]);
    } else if (ch == ';') { g_string_append_c(g, brace == 1 ? ';' : ','); p++; }
    else if (ch == ':' && brace == 2) { g_string_append_c(g, ';'); p++; }
    else if (ch == 0xC2 && (guchar)s[p + 1] == 0xA0) { g_string_append_c(g, ' '); p += 2; }
    else if (ch == '#') {
      guint i = 0;
      for (; i < G_N_ELEMENTS(ru_errors); i++)
        if (has_prefix_ci(s + p, ru_errors[i].ru)) break;
      const char *lit;
      int n;
      if (i < G_N_ELEMENTS(ru_errors)) { g_string_append(g, ru_errors[i].en); p += strlen(ru_errors[i].ru); }
      else if ((n = parse_err(s + p, &lit))) { g_string_append(g, lit); p += n; }
      else g_string_append_c(g, s[p++]);
    } else if (is_ident(ch)) {
      int q = p;
      while (is_ident(s[q]) && !((guchar)s[q] == 0xC2 && (guchar)s[q + 1] == 0xA0)) q++;
      int sp = q;
      while (s[sp] == ' ') sp++;
      char *id = g_strndup(s + p, q - p);
      char before = p ? s[p - 1] : 0;
      if ((g_ascii_isdigit(ch) || ch == '.') && before != '$' && s[q] != '!') {
        gboolean dec = brace ? brace == 2 : before != ':' && (ru || semi);
        const char *e;
        g_string_append(g, id);
        if (dec && s[q] == ',' && g_ascii_isdigit(s[q + 1]) && strspn(id, "0123456789") == strlen(id)) {
          for (e = s + q + 1; g_ascii_isdigit(*e); e++) ;
          if (*e == 'e' || *e == 'E') {
            const char *d = e + 1;
            if (*d == '+' || *d == '-') d++;
            if (g_ascii_isdigit(*d)) { while (g_ascii_isdigit(*d)) d++; e = d; }
          }
          if (!is_ident(*e)) {
            g_string_append_c(g, '.');
            g_string_append_len(g, s + q + 1, e - (s + q + 1));
            q = e - s;
          }
        }
      } else if (s[q] == '!' || s[q] == '[') g_string_append(g, id);
      else if (s[sp] == '(' && (sp == q || fx_en_name(id))) {
        const char *bare = id;
        for (const char *pre = "_xlfn."; !g_ascii_strncasecmp(bare, pre, 6) || !g_ascii_strncasecmp(bare, "_xlws.", 6);)
          bare += 6;
        const char *en = fx_en_name(bare);
        if (en) g_string_append(g, en);
        else g_string_append(g, bare);
        q = sp;
      } else if (text_eq(id, "ИСТИНА") || text_eq(id, "TRUE")) g_string_append(g, "TRUE");
      else if (text_eq(id, "ЛОЖЬ") || text_eq(id, "FALSE")) g_string_append(g, "FALSE");
      else {
        FxRef f;
        int c, a;
        if (s[q] == '$' || fx_parse_refpart(id, &f) == q - p ||
            (parse_col(id, &c, &a) == q - p && (s[q] == ':' || before == ':' || before == '$')))
          for (char *u = id; *u; u++) *u = g_ascii_toupper(*u);
        g_string_append(g, id);
      }
      g_free(id);
      p = q;
    } else g_string_append_c(g, s[p++]);
  }
  while (depth-- > 0) g_string_append_c(g, ')');
  g_free(s);
  return g_string_free(g, FALSE);
}

char *sh_formula_from_input(const char *text) { return from_input(text, od_decimal_point() == ','); }
char *sh_formula_from_neutral(const char *text) { return from_input(text, FALSE); }

char *sh_formula_to_input(const char *formula) {
  if (!formula) return NULL;
  if (od_decimal_point() != ',') return g_strdup(formula);
  Arena ar = {0};
  int n, pos = 0;
  FxTok *t = fx_tokens(&ar, formula, &n);
  GString *g = g_string_new(NULL);
  for (int i = 0; i < n; i++) {
    const char *s = formula + t[i].start;
    int len = t[i].end - t[i].start;
    g_string_append_len(g, formula + pos, t[i].start - pos);
    pos = t[i].end;
    switch (t[i].type) {
    case T_COMMA: g_string_append_c(g, ';'); break;
    case T_SEMI: g_string_append_c(g, ':'); break;
    case T_BOOL: g_string_append(g, sh_bool_text(t[i].num != 0)); break;
    case T_NUM:
      for (int k = 0; k < len; k++) {
        if (s[k] != '.') g_string_append_c(g, s[k]);
        else if (k + 1 < len && g_ascii_isdigit(s[k + 1])) g_string_append(g, k ? "," : "0,");
      }
      break;
    default: g_string_append_len(g, s, len); break;
    }
  }
  ar_free(&ar);
  return g_string_free(g, FALSE);
}

char *sh_formula_qualify(ShSheet *sheet, int r, int c, const char *formula) {
  if (!formula) return NULL;
  const ShTable *tb = NULL;
  for (guint i = 0; i < sheet->x->tables->len && !tb; i++) {
    const ShTable *k = sheet->x->tables->pdata[i];
    if (r >= k->range.r1 && r <= k->range.r2 && c >= k->range.c1 && c <= k->range.c2) tb = k;
  }
  if (!tb || !strchr(formula, '[')) return g_strdup(formula);
  Arena ar = {0};
  int n, pos = 0;
  FxTok *t = fx_tokens(&ar, formula, &n);
  Conv k = {.params = fx_params(&ar, t, n)};
  GString *g = g_string_new(NULL);
  for (int i = 0; i < n; i++) {
    if (t[i].type != T_TABLE || t[i].str || is_param(&k, t[i].spec)) continue;
    g_string_append_len(g, formula + pos, t[i].start - pos);
    g_string_append(g, tb->name);
    pos = t[i].start;
  }
  g_string_append(g, formula + pos);
  ar_free(&ar);
  return g_string_free(g, FALSE);
}
