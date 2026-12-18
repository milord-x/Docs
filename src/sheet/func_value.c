#include "func.h"

const char E_VALUE[] = "#VALUE!", E_DIV0[] = "#DIV/0!", E_REF[] = "#REF!", E_NUM[] = "#NUM!", E_NA[] = "#N/A",
           E_NAME[] = "#NAME?", E_NULL[] = "#NULL!", E_SPILL[] = "#SPILL!", E_CALC[] = "#CALC!";

struct ArChunk { ArChunk *prev; gsize cap, used; gsize pad; };
#define CHUNK 16384

#if defined(__SANITIZE_ADDRESS__)
#define MIN_CHUNK 0
#else
#define MIN_CHUNK CHUNK
#endif

void *ar_alloc(Arena *a, gsize n) {
  n = (MAX(n, 1) + 15) & ~(gsize)15;
  ArChunk *c = a->top;
  if (!c || c->cap - c->used < n) {
    if (a->spare && a->spare->cap >= n) { c = a->spare; a->spare = NULL; }
    else {
      gsize cap = MAX(n, (gsize)MIN_CHUNK);
      c = g_malloc(sizeof *c + cap);
      c->cap = cap;
    }
    c->used = 0;
    c->prev = a->top;
    a->top = c;
  }
  void *p = (char *)(c + 1) + c->used;
  c->used += n;
  return memset(p, 0, n);
}

char *ar_strndup(Arena *a, const char *s, gsize n) {
  char *p = ar_alloc(a, n + 1);
  memcpy(p, s, n);
  return p;
}

ArMark ar_mark(Arena *a) { return (ArMark){a->top, a->top ? a->top->used : 0}; }

void ar_release(Arena *a, ArMark m) {
  while (a->top != m.c) {
    ArChunk *c = a->top;
    a->top = c->prev;
    if (MIN_CHUNK && !a->spare && c->cap == CHUNK) a->spare = c;
    else g_free(c);
  }
  if (a->top) a->top->used = m.used;
}

void ar_free(Arena *a) {
  ar_release(a, (ArMark){NULL, 0});
  g_free(a->spare);
  a->spare = NULL;
}

void num_to_str(double d, char buf[40]) {
  if (d == 0) { strcpy(buf, "0"); return; }
  if (fabs(d) < 1e15 && d == floor(d)) { g_snprintf(buf, 40, "%.0f", d); return; }
  g_ascii_formatd(buf, 40, "%.15g", d);
  char *dot = strchr(buf, '.'), *e = strchr(buf, 'e');
  if (dot) *dot = od_decimal_point();
  if (e) *e = 'E';
}

static int space_len(const char *s) {
  return *s == ' ' ? 1 : g_str_has_prefix(s, "\xc2\xa0") ? 2 : g_str_has_prefix(s, "\xe2\x80\xaf") ? 3 : 0;
}

static gboolean three_digits(const char *s) {
  return g_ascii_isdigit(s[0]) && g_ascii_isdigit(s[1]) && g_ascii_isdigit(s[2]) && !g_ascii_isdigit(s[3]);
}

static gboolean typed_num(const char *s, double *out) {
  static const char *const units[] = {"₽", "руб.", "руб", "р.", "$", "€", "₸", "£"};
  char b[64];
  int n = 0, sign = 1, digits = 0;
  double scale = 1;
  gboolean ok = TRUE, unit = FALSE, point = FALSE, signed_ = FALSE, exp = FALSE, paren = FALSE;
  const char *comma = strchr(s, ',');
  gboolean dec_comma = od_decimal_point() == ',' && comma && !strpbrk(comma + 1, ",.") && !memchr(s, '.', comma - s);
  while (*s && ok) {
    int sp = space_len(s);
    guint u = 0;
    while (u < G_N_ELEMENTS(units) && !g_str_has_prefix(s, units[u])) u++;
    if (u < G_N_ELEMENTS(units)) { ok = !unit && scale == 1; unit = TRUE; s += strlen(units[u]); }
    else if (sp) {
      if (digits && g_ascii_isdigit(s[sp])) ok = !point && !exp && g_ascii_isdigit(s[-1]) && three_digits(s + sp);
      s += sp;
    } else if (n > 50) ok = FALSE;
    else if (g_ascii_isdigit(*s)) { ok = scale == 1; b[n++] = *s++; digits++; }
    else if (*s == '.' || (*s == ',' && dec_comma)) { ok = !point && !exp; point = TRUE; b[n++] = '.'; s++; }
    else if (*s == ',') { ok = digits && !point && three_digits(s + 1); s++; }
    else if ((*s == '-' || *s == '+') && !digits && !signed_) { if (*s == '-') sign = -1; signed_ = TRUE; s++; }
    else if (*s == '(' && !digits && !signed_) { sign = -1; signed_ = paren = TRUE; s++; }
    else if (*s == ')' && paren && digits) { paren = FALSE; s++; while (*s == ' ') s++; ok = !*s; }
    else if (*s == '%' && digits) { scale /= 100; s++; }
    else if ((*s == 'e' || *s == 'E') && digits && !exp) {
      exp = TRUE;
      b[n++] = *s++;
      if (*s == '-' || *s == '+') b[n++] = *s++;
      ok = g_ascii_isdigit(*s);
    } else ok = FALSE;
  }
  if (!ok || !digits || paren) return FALSE;
  b[n] = 0;
  *out = sign * g_ascii_strtod(b, NULL) * scale;
  return isfinite(*out);
}

gboolean str_to_num(const char *s, gboolean d1904, double *d) {
  if (!strpbrk(s, "0123456789") || strlen(s) > 80) return FALSE;
  return typed_num(s, d) || fx_parse_date(s, d1904, d);
}

const char *to_num(const V *v, gboolean d1904, double *d) {
  switch (v->t) {
  case SH_EMPTY: case V_MISS: *d = 0; return NULL;
  case SH_NUM: case SH_BOOL: *d = v->n; return NULL;
  case SH_STR: return str_to_num(v->s, d1904, d) ? NULL : E_VALUE;
  case SH_ERR: return v->s;
  default: return E_VALUE;
  }
}

const char *to_bool(const V *v, gboolean *b) {
  switch (v->t) {
  case SH_EMPTY: case V_MISS: *b = FALSE; return NULL;
  case SH_NUM: case SH_BOOL: *b = v->n != 0; return NULL;
  case SH_STR:
    if (text_eq(v->s, "TRUE") || text_eq(v->s, "ИСТИНА")) { *b = TRUE; return NULL; }
    if (text_eq(v->s, "FALSE") || text_eq(v->s, "ЛОЖЬ")) { *b = FALSE; return NULL; }
    return E_VALUE;
  case SH_ERR: return v->s;
  default: return E_VALUE;
  }
}

const char *to_str(Ctx *x, const V *v, const char **err) {
  *err = NULL;
  switch (v->t) {
  case SH_EMPTY: case V_MISS: return "";
  case SH_NUM: { char *b = x_alloc(x, 40); num_to_str(v->n, b); return b; }
  case SH_BOOL: return sh_bool_text(v->n != 0);
  case SH_STR: return v->s;
  case SH_ERR: *err = v->s; return "";
  default: *err = E_VALUE; return "";
  }
}

gboolean fx_num(Ctx *x, const V *v, double *d, V *o) {
  if (v->t == SH_NUM) { *d = v->n; return TRUE; }
  const char *e = to_num(v, x->book->date1904, d);
  if (e) *o = v_e(e);
  return !e;
}

gboolean fx_bool(Ctx *x, const V *v, gboolean *b, V *o) {
  const char *e = to_bool(v, b);
  if (e) *o = v_e(e);
  return !e;
}

const char *fx_str(Ctx *x, const V *v, V *o) {
  const char *e, *s = to_str(x, v, &e);
  if (e) { *o = v_e(e); return NULL; }
  return s;
}

static inline gunichar fold_next(const char **p) {
  guchar c = (guchar)**p;
  if (c < 0x80) { (*p)++; return g_ascii_tolower(c); }
  gunichar u = g_utf8_get_char(*p);
  *p = g_utf8_next_char(*p);
  if (u >= 0x430 && u <= 0x44F) return u;
  if (u >= 0x410 && u <= 0x42F) return u + 0x20;
  return g_unichar_tolower(u);
}

gboolean text_eq(const char *a, const char *b) {
  if (a == b) return TRUE;
  while (*a && *b) if (fold_next(&a) != fold_next(&b)) return FALSE;
  return !*a && !*b;
}

guint text_hash(const char *s) {
  guint h = 5381;
  while (*s) h = h * 33 + fold_next(&s);
  return h;
}

static guint weight(gunichar u) {
  static const char punct[] = " _-,;:!?.'\"()[]{}@*/\\&#%`^+<=>|~$";
  if (u < 0x80) {
    if (g_ascii_isalnum(u)) return 400 + u * 2;
    const char *p = u ? strchr(punct, (int)u) : NULL;
    return p ? 100 + (guint)(p - punct) : u;
  }
  return u == 0x451 ? 400 + 0x435 * 2 + 1 : 400 + u * 2;
}

int text_cmp(const char *a, const char *b) {
  while (*a && *b) {
    gunichar p = fold_next(&a), q = fold_next(&b);
    if (p != q) { guint m = weight(p), n = weight(q); return m < n ? -1 : 1; }
  }
  return *a ? 1 : *b ? -1 : 0;
}

gboolean has_wild(const char *s) { return strpbrk(s, "*?~") != NULL; }

static gboolean wild(const char *p, const char *s, gboolean whole) {
  const char *star = NULL, *back = NULL;
  for (;;) {
    if (*p == '*') { star = ++p; back = s; continue; }
    if (!*p && (!whole || !*s)) return TRUE;
    if (*s && *p) {
      const char *pn = p, *sn = s;
      gboolean any = FALSE;
      if (*p == '?') { any = TRUE; pn++; }
      else if (*p == '~' && (p[1] == '*' || p[1] == '?' || p[1] == '~')) pn++;
      gunichar u = fold_next(&sn);
      if (any || fold_next(&pn) == u) { p = pn; s = sn; continue; }
    }
    if (!star || !*back) return FALSE;
    back = g_utf8_next_char(back);
    s = back;
    p = star;
  }
}

gboolean wild_match(const char *pat, const char *s) { return wild(pat, s, TRUE); }

const char *wild_find(const char *pat, const char *s) {
  for (;; s = g_utf8_next_char(s)) {
    if (wild(pat, s, FALSE)) return s;
    if (!*s) return NULL;
  }
}

const char *unwild(Ctx *x, const char *s) {
  if (!strchr(s, '~')) return s;
  GString *g = g_string_new(NULL);
  for (; *s; s++) {
    if (*s == '~' && (s[1] == '*' || s[1] == '?' || s[1] == '~')) s++;
    g_string_append_c(g, *s);
  }
  return x_take(x, g);
}

gboolean num_eq(double a, double b) {
  if (a == b) return TRUE;
  if (fabs(a - b) > fabs(a) * 1e-14) return FALSE;
  char p[40], q[40];
  g_snprintf(p, sizeof p, "%.14e", a);
  g_snprintf(q, sizeof q, "%.14e", b);
  return !strcmp(p, q);
}

int v_cmp(const V *a, const V *b) {
  int ta = a->t, tb = b->t;
  if (ta == V_MISS) ta = SH_EMPTY;
  if (tb == V_MISS) tb = SH_EMPTY;
  if (ta == SH_EMPTY && tb == SH_EMPTY) return 0;
  if (ta == SH_EMPTY) ta = tb;
  if (tb == SH_EMPTY) tb = ta;
  if (ta != tb) {
    static const int rank[] = {[SH_NUM] = 0, [SH_STR] = 1, [SH_BOOL] = 2, [SH_ERR] = 3};
    return rank[ta] - rank[tb];
  }
  if (ta == SH_STR || ta == SH_ERR) return text_cmp(a->t == SH_EMPTY ? "" : a->s, b->t == SH_EMPTY ? "" : b->s);
  double p = a->t == ta ? a->n : 0, q = b->t == tb ? b->n : 0;
  return num_eq(p, q) ? 0 : p < q ? -1 : 1;
}

void crit_init(Ctx *x, Crit *k, const V *v) {
  *k = (Crit){.op = '=', .d1904 = x->book->date1904};
  switch (v->t) {
  case SH_EMPTY: case V_MISS: k->kind = 'n'; return;
  case SH_NUM: k->kind = 'n'; k->num = v->n; return;
  case SH_BOOL: k->kind = 'b'; k->num = v->n; return;
  case SH_ERR: k->kind = 'e'; k->s = v->s; return;
  default: break;
  }
  const char *s = v->s;
  gboolean had = TRUE;
  if (g_str_has_prefix(s, "<=")) { k->op = 'l'; s += 2; }
  else if (g_str_has_prefix(s, ">=")) { k->op = 'g'; s += 2; }
  else if (g_str_has_prefix(s, "<>")) { k->op = 'n'; s += 2; }
  else if (*s == '<' || *s == '>' || *s == '=') k->op = *s++;
  else had = FALSE;
  k->s = s;
  gboolean b;
  V t = v_s(s);
  if (!*s) k->kind = had ? '0' : '1';
  else if (str_to_num(s, k->d1904, &k->num)) k->kind = 'n';
  else if (!to_bool(&t, &b)) { k->kind = 'b'; k->num = b; }
  else if (*s == '#' && strpbrk(s, "!?/")) k->kind = 'e';
  else if ((k->op == '=' || k->op == 'n') && has_wild(s)) k->kind = 'w';
  else k->kind = 's';
}

static gboolean op_holds(char op, int c) {
  switch (op) {
  case '=': return c == 0;
  case 'n': return c != 0;
  case '<': return c < 0;
  case '>': return c > 0;
  case 'l': return c <= 0;
  default: return c >= 0;
  }
}

gboolean crit_match(const Crit *k, const V *v) {
  gboolean eq;
  double d;
  switch (k->kind) {
  case 'n':
    if (v->t == SH_NUM) return op_holds(k->op, (v->n > k->num) - (v->n < k->num));
    if (k->op != '=' && k->op != 'n') return FALSE;
    eq = v->t == SH_STR && str_to_num(v->s, k->d1904, &d) && d == k->num;
    break;
  case 'b':
    if (v->t == SH_BOOL) return op_holds(k->op, (v->n > k->num) - (v->n < k->num));
    eq = FALSE;
    break;
  case 'e': eq = v->t == SH_ERR && text_eq(v->s, k->s); break;
  case 'w': eq = v->t == SH_STR && wild_match(k->s, v->s); break;
  case 's':
    if (k->op != '=' && k->op != 'n') return v->t == SH_STR && op_holds(k->op, text_cmp(v->s, k->s));
    eq = v->t == SH_STR && text_eq(v->s, k->s);
    break;
  case '0': eq = v->t == SH_EMPTY; break;
  default: eq = v->t == SH_EMPTY || (v->t == SH_STR && !*v->s); break;
  }
  return k->op == 'n' ? !eq : k->op == '=' ? eq : FALSE;
}

void nums_add(Ctx *x, Nums *l, double d) {
  if (l->n == l->cap) {
    int cap = l->cap ? l->cap * 2 : 32;
    double *v = X_NEW(x, double, cap);
    if (l->n) memcpy(v, l->v, l->n * sizeof *v);
    l->v = v;
    l->cap = cap;
  }
  l->v[l->n++] = d;
}

typedef struct { Nums *l; const char *err; } NumsAcc;

static gboolean nums_each(Ctx *x, const V *v, int from, gpointer data) {
  NumsAcc *k = data;
  if (v->t == SH_NUM) nums_add(x, k->l, v->n);
  else if (v->t == SH_ERR) k->err = v->s;
  else if (from == FROM_ARG) {
    double d = 0;
    k->err = to_num(v, x->book->date1904, &d);
    if (!k->err) nums_add(x, k->l, d);
  }
  return !k->err;
}

gboolean x_nums(Ctx *x, int n, const V *a, Nums *l, V *o) {
  NumsAcc k = {l, NULL};
  for (int i = 0; i < n && !k.err && !x->abort; i++) {
    if (a[i].t == V_MISS) nums_add(x, l, 0);
    else x_each(x, &a[i], nums_each, &k);
  }
  if (k.err) *o = v_e(k.err);
  return !k.err && !x->abort;
}

char *x_strndup(Ctx *x, const char *s, gsize n) {
  char *p = x_alloc(x, n + 1);
  memcpy(p, s, n);
  return p;
}

const char *x_take(Ctx *x, GString *s) {
  char *p = x_alloc(x, s->len + 1);
  memcpy(p, s->str, s->len);
  g_string_free(s, TRUE);
  return p;
}

const char *x_printf(Ctx *x, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  GString *g = g_string_new(NULL);
  g_string_append_vprintf(g, fmt, ap);
  va_end(ap);
  return x_take(x, g);
}

Arr *x_arr(Ctx *x, int rows, int cols) {
  Arr *a = X_NEW(x, Arr, 1);
  a->rows = rows;
  a->cols = cols;
  a->v = X_NEW(x, V, (gsize)rows * cols);
  return a;
}

V v_arr(Arr *a) {
  if (a->rows <= 0 || a->cols <= 0) return v_e(E_CALC);
  if (a->rows == 1 && a->cols == 1) return a->v[0];
  V v = {.t = V_ARR, .a = a};
  return v;
}
