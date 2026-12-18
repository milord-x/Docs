#include "xlsb_priv.h"
#include "xlsb_func.h"
#include <math.h>
#include <string.h>

#define MAX_TEXT 65536

static char *pop(GPtrArray *st) { return st->len ? g_ptr_array_steal_index(st, st->len - 1) : NULL; }

static void put_quoted(GString *s, const char *t) {
  for (; *t; t++) { if (*t == '\'') g_string_append_c(s, '\''); g_string_append_c(s, *t); }
}

static gboolean plain_name(const char *n) {
  int r, c;
  if (g_ascii_isdigit(*n) || *n == '.') return FALSE;
  for (const char *p = n; *p; p = g_utf8_next_char(p)) if (*p != '_' && *p != '.' && !g_unichar_isalnum(g_utf8_get_char(p))) return FALSE;
  return sh_parse_ref(n, &r, &c) != (int)strlen(n) && g_ascii_strcasecmp(n, "R") && g_ascii_strcasecmp(n, "C") && g_ascii_strcasecmp(n, "RC");
}

static gboolean put_sheet(Xb *b, GString *s, guint ix, gboolean *gone) {
  *gone = FALSE;
  if (ix >= b->xti->len) return FALSE;
  const XbXti *t = &g_array_index(b->xti, XbXti, ix);
  const XbSup *sup = t->sup < b->sups->len ? b->sups->pdata[t->sup] : NULL;
  if (!sup || sup->kind == SUP_ADD) return FALSE;
  if (t->first == -2) {
    if (sup->kind == SUP_BOOK) g_string_append_printf(s, "[%d]!", sup->ext);
    return TRUE;
  }
  if (t->first < 0 || t->last < 0) { *gone = TRUE; return TRUE; }
  const char *a, *z;
  if (sup->kind == SUP_SELF) {
    if ((guint)t->first >= b->sheets->len || (guint)t->last >= b->sheets->len) return FALSE;
    a = ((XbSheet *)b->sheets->pdata[t->first])->name;
    z = ((XbSheet *)b->sheets->pdata[t->last])->name;
  } else {
    if ((guint)t->first >= sup->sheets->len || (guint)t->last >= sup->sheets->len) return FALSE;
    a = sup->sheets->pdata[t->first];
    z = sup->sheets->pdata[t->last];
  }
  gboolean q = !plain_name(a) || !plain_name(z);
  if (q) g_string_append_c(s, '\'');
  if (sup->kind == SUP_BOOK) g_string_append_printf(s, "[%d]", sup->ext);
  put_quoted(s, a);
  if (t->first != t->last) { g_string_append_c(s, ':'); put_quoted(s, z); }
  if (q) g_string_append_c(s, '\'');
  g_string_append_c(s, '!');
  return TRUE;
}

typedef struct { int r, c; gboolean rr, cr; } Ref;

static Ref ref_in(guint32 rw, guint16 cf, gboolean rel, int br, int bc) {
  Ref x = {rw & (XB_ROWS - 1), cf & 0x3FFF, (cf & 0x8000) != 0, (cf & 0x4000) != 0};
  if (rel && x.rr) x.r = (x.r + br) & (XB_ROWS - 1);
  if (rel && x.cr) x.c = (x.c + bc) & (XB_COLS - 1);
  return x;
}
static void put_col(GString *s, Ref x) {
  char col[8];
  sh_col_name(x.c, col);
  if (!x.cr) g_string_append_c(s, '$');
  g_string_append(s, col);
}
static void put_row(GString *s, Ref x) { g_string_append_printf(s, "%s%d", x.rr ? "" : "$", x.r + 1); }
static void put_area(GString *s, Ref a, Ref b) {
  gboolean cols = a.r == 0 && b.r == XB_ROWS - 1, rows = !cols && a.c == 0 && b.c == XB_COLS - 1;
  if (!rows) put_col(s, a);
  if (!cols) put_row(s, a);
  g_string_append_c(s, ':');
  if (!rows) put_col(s, b);
  if (!cols) put_row(s, b);
}

static void put_string(GString *s, const char *t) {
  g_string_append_c(s, '"');
  for (; *t; t++) { if (*t == '"') g_string_append_c(s, '"'); g_string_append_c(s, *t); }
  g_string_append_c(s, '"');
}

static gboolean put_array(GString *s, Rd *x) {
  guint32 rows = rd_32(x), cols = rd_32(x);
  if (x->bad || !rows || !cols || rows > XB_ROWS || cols > XB_COLS || (guint64)rows * cols > (gsize)(x->e - x->p)) return FALSE;
  g_string_append_c(s, '{');
  for (guint32 r = 0; r < rows; r++)
    for (guint32 c = 0; c < cols; c++) {
      if (r || c) g_string_append_c(s, c ? ',' : ';');
      guint8 t = rd_8(x);
      if (t == 0) { double v = rd_f(x); if (!isfinite(v)) return FALSE; xl_number(s, v); }
      else if (t == 1) { char *v = rd_utf16(x, rd_16(x)); put_string(s, v); g_free(v); }
      else if (t == 2) g_string_append(s, rd_8(x) ? "TRUE" : "FALSE");
      else if (t == 4) { g_string_append(s, xls_error_text(rd_8(x))); x->p = MIN(x->p + 3, x->e); }
      else return FALSE;
      if (x->bad || s->len > MAX_TEXT) return FALSE;
    }
  g_string_append_c(s, '}');
  return TRUE;
}

static void put_column(GString *s, const char *n) {
  g_string_append_c(s, '[');
  for (; *n; n++) {
    if (strchr("[]#'@", *n)) g_string_append_c(s, '\'');
    if (*n == '\n') { g_string_append(s, "_x000a_"); continue; }
    g_string_append_c(s, *n);
  }
  g_string_append_c(s, ']');
}

static gboolean put_table(Xb *b, GString *s, guint flags, guint32 id, int c1, int c2) {
  static const struct { int type; const char *a, *b; } rows[] = {
    {0x01, "#All", NULL}, {0x02, "#Headers", NULL}, {0x06, "#Headers", "#Data"}, {0x08, "#Totals", NULL},
    {0x0C, "#Data", "#Totals"}, {0x10, "#This Row", NULL},
  };
  if (flags & 0x1000) { g_string_append(s, "#REF!"); return TRUE; }
  const XbTable *t = g_hash_table_lookup(b->tables, GUINT_TO_POINTER(id));
  int n = flags & 3, type = (flags >> 2) & 31;
  if (!t || (flags & 0x2000) || n == 3) return FALSE;
  if (n && (c1 >= (int)t->cols->len || (n == 2 && c2 >= (int)t->cols->len))) return FALSE;
  const char *a = NULL, *z = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(rows); i++) if (rows[i].type == type) { a = rows[i].a; z = rows[i].b; }
  g_string_append(s, t->name);
  if (!n && !a) { g_string_append(s, "[]"); return TRUE; }
  if (!n && !z) { g_string_append_printf(s, "[%s]", a); return TRUE; }
  if (n == 1 && !a) { put_column(s, t->cols->pdata[c1]); return TRUE; }
  g_string_append_c(s, '[');
  if (a) g_string_append_printf(s, "[%s]", a);
  if (z) g_string_append_printf(s, ",[%s]", z);
  if (n) {
    if (a) g_string_append_c(s, ',');
    put_column(s, t->cols->pdata[c1]);
    if (n == 2) { g_string_append_c(s, ':'); put_column(s, t->cols->pdata[c2]); }
  }
  g_string_append_c(s, ']');
  return TRUE;
}

static gboolean put_name(Xb *b, GString *s, guint32 ix) {
  if (!ix || ix > b->names->len || !*(char *)b->names->pdata[ix - 1]) return FALSE;
  g_string_append(s, b->names->pdata[ix - 1]);
  return TRUE;
}

static gboolean put_name_x(Xb *b, GString *s, guint xt, guint32 ix) {
  gboolean gone;
  if (xt >= b->xti->len) return FALSE;
  const XbXti *t = &g_array_index(b->xti, XbXti, xt);
  const XbSup *sup = t->sup < b->sups->len ? b->sups->pdata[t->sup] : NULL;
  if (!sup) return FALSE;
  if (sup->kind != SUP_SELF && sup->names->len) {
    if (!ix || ix > sup->names->len) return FALSE;
    if (sup->kind == SUP_BOOK && (!put_sheet(b, s, xt, &gone) || gone)) return FALSE;
    g_string_append(s, sup->names->pdata[ix - 1]);
    return TRUE;
  }
  return sup->kind == SUP_SELF && put_sheet(b, s, xt, &gone) && !gone && put_name(b, s, ix);
}

char *xb_formula(Xb *b, const guint8 *p, gsize cce, const guint8 *x, gsize cb, int br, int bc, gboolean rel) {
  static const char *const ops[] = {NULL, NULL, NULL, "+", "-", "*", "/", "^", "&", "<", "<=", "=", ">=", ">", "<>", " ", ",", ":"};
  if (!cce || b->work <= 0) { if (cce) b->loss |= XB_L_FORMULA; return NULL; }
  GPtrArray *st = g_ptr_array_new_with_free_func(g_free);
  Rd r = {p, p + cce}, ex = {x, x + cb};
  GString *s = NULL;
  gboolean ok = TRUE, gone;
  while (ok && r.p < r.e && !r.bad) {
    guint8 ptg = rd_8(&r), base = ptg < 0x20 ? ptg : ((ptg & 0x1F) | 0x20);
    s = g_string_new(NULL);
    gboolean push = TRUE;
    if (ptg >= 0x03 && ptg <= 0x11) {
      char *z = pop(st), *a = pop(st);
      if (a && z) { g_string_append(s, a); g_string_append(s, ops[ptg]); g_string_append(s, z); } else ok = FALSE;
      g_free(a); g_free(z);
    } else switch (base) {
    case 0x12: case 0x13: case 0x14: case 0x15: {
      char *a = pop(st);
      if (a) g_string_append_printf(s, base == 0x12 ? "+%s" : base == 0x13 ? "-%s" : base == 0x14 ? "%s%%" : "(%s)", a); else ok = FALSE;
      g_free(a);
      break;
    }
    case 0x16: break;
    case 0x17: { char *t = rd_utf16(&r, rd_16(&r)); put_string(s, t); g_free(t); break; }
    case 0x18: {
      guint8 e = rd_8(&r);
      if (e != 0x19) { ok = FALSE; break; }
      rd_16(&r);
      guint flags = rd_16(&r);
      guint32 id = rd_32(&r);
      int c1 = rd_16(&r), c2 = rd_16(&r);
      ok = put_table(b, s, flags, id, c1, c2);
      break;
    }
    case 0x19: {
      guint8 g = rd_8(&r);
      guint w = rd_16(&r);
      push = FALSE;
      if (g & 0x04) { gsize n = 2 * ((gsize)w + 1); if (n > (gsize)(r.e - r.p)) ok = FALSE; else r.p += n; }
      if (g & 0x10) {
        char *a = pop(st);
        if (a) g_string_append_printf(s, "SUM(%s)", a); else ok = FALSE;
        g_free(a);
        push = TRUE;
      }
      break;
    }
    case 0x1C: g_string_append(s, xls_error_text(rd_8(&r))); break;
    case 0x1D: g_string_append(s, rd_8(&r) ? "TRUE" : "FALSE"); break;
    case 0x1E: g_string_append_printf(s, "%u", rd_16(&r)); break;
    case 0x1F: { double v = rd_f(&r); if (isfinite(v)) xl_number(s, v); else ok = FALSE; break; }
    case 0x20: if (r.e - r.p < 14) ok = FALSE; else { r.p += 14; ok = put_array(s, &ex); } break;
    case 0x21: case 0x22: {
      int n = base == 0x22 ? rd_8(&r) & 0x7F : -1;
      guint id = rd_16(&r);
      const char *name = id < G_N_ELEMENTS(xb_funcs) ? xb_funcs[id].name : NULL;
      char *own = NULL;
      if (n < 0) n = name ? xb_funcs[id].args : -1;
      if (id == 255 && n >= 1 && (guint)n <= st->len) name = own = g_ptr_array_steal_index(st, st->len - n--);
      if (!name || !*name || n < 0 || (guint)n > st->len) ok = FALSE;
      else {
        g_string_append(s, name);
        g_string_append_c(s, '(');
        for (int i = 0; i < n; i++) {
          if (i) g_string_append_c(s, ',');
          g_string_append(s, st->pdata[st->len - n + i]);
        }
        g_string_append_c(s, ')');
        g_ptr_array_set_size(st, st->len - n);
      }
      g_free(own);
      break;
    }
    case 0x23: ok = put_name(b, s, rd_32(&r)); break;
    case 0x39: { guint xt = rd_16(&r); ok = put_name_x(b, s, xt, rd_32(&r)); break; }
    case 0x24: case 0x2C: {
      guint32 rw = rd_32(&r);
      Ref a = ref_in(rw, rd_16(&r), rel && base == 0x2C, br, bc);
      put_col(s, a); put_row(s, a);
      break;
    }
    case 0x25: case 0x2D: {
      guint32 r1 = rd_32(&r), r2 = rd_32(&r);
      guint c1 = rd_16(&r), c2 = rd_16(&r);
      gboolean n = rel && base == 0x2D;
      put_area(s, ref_in(r1, c1, n, br, bc), ref_in(r2, c2, n, br, bc));
      break;
    }
    case 0x26: case 0x27: case 0x28: {
      rd_32(&r); rd_16(&r);
      push = FALSE;
      if (base == 0x26) { gsize n = rd_32(&ex); if (n > (gsize)(ex.e - ex.p) / 16) ok = FALSE; else ex.p += 16 * n; }
      break;
    }
    case 0x29: rd_16(&r); push = FALSE; break;
    case 0x2A: rd_32(&r); rd_16(&r); g_string_append(s, "#REF!"); break;
    case 0x2B: rd_f(&r); rd_32(&r); g_string_append(s, "#REF!"); break;
    case 0x3A: case 0x3B: case 0x3C: case 0x3D: {
      gboolean area = base == 0x3B || base == 0x3D;
      ok = put_sheet(b, s, rd_16(&r), &gone);
      if (gone) g_string_truncate(s, 0);
      guint32 r1 = rd_32(&r), r2 = area ? rd_32(&r) : 0;
      guint c1 = rd_16(&r), c2 = area ? rd_16(&r) : 0;
      if (gone || base >= 0x3C) g_string_append(s, "#REF!");
      else if (area) put_area(s, ref_in(r1, c1, rel, br, bc), ref_in(r2, c2, rel, br, bc));
      else { Ref a = ref_in(r1, c1, rel, br, bc); put_col(s, a); put_row(s, a); }
      break;
    }
    default: ok = FALSE;
    }
    b->work -= s->len + 16;
    if (s->len > MAX_TEXT || b->work <= 0) ok = FALSE;
    if (push) g_ptr_array_add(st, g_string_free(s, FALSE)); else g_string_free(s, TRUE);
  }
  char *out = ok && !r.bad && st->len == 1 ? pop(st) : NULL;
  g_ptr_array_unref(st);
  if (!out) b->loss |= XB_L_FORMULA;
  return out;
}

char *xb_parsed(Xb *b, Rd *r, int row, int col, gboolean rel) {
  guint32 cce = rd_32(r);
  if (r->bad || cce > (gsize)(r->e - r->p)) { r->bad = TRUE; return NULL; }
  const guint8 *p = r->p;
  r->p += cce;
  guint32 cb = rd_32(r);
  if (r->bad) cb = 0;
  if (cb > (gsize)(r->e - r->p)) { r->bad = TRUE; return NULL; }
  const guint8 *x = r->p;
  r->p += cb;
  return xb_formula(b, p, cce, x, cb, row, col, rel);
}
