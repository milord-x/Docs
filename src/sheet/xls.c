#include "xls_priv.h"
#include "ods_priv.h"
#include "crypt/crypt.h"
#include <gio/gio.h>
#include <gsf/gsf-utils.h>
#include <gsf/gsf-input-stdio.h>
#include <gsf/gsf-infile.h>
#include <gsf/gsf-infile-msole.h>
#include <gsf/gsf-output-stdio.h>
#include <gsf/gsf-output-memory.h>
#include <gsf/gsf-outfile.h>
#include <gsf/gsf-outfile-msole.h>
#include <math.h>

static const guint32 default_palette[56] = {
  0x000000, 0xFFFFFF, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0xFF00FF, 0x00FFFF,
  0x800000, 0x008000, 0x000080, 0x808000, 0x800080, 0x008080, 0xC0C0C0, 0x808080,
  0x9999FF, 0x993366, 0xFFFFCC, 0xCCFFFF, 0x660066, 0xFF8080, 0x0066CC, 0xCCCCFF,
  0x000080, 0xFF00FF, 0xFFFF00, 0x00FFFF, 0x800080, 0x800000, 0x008080, 0x0000FF,
  0x00CCFF, 0xCCFFFF, 0xCCFFCC, 0xFFFF99, 0x99CCFF, 0xFF99CC, 0xCC99FF, 0xFFCC99,
  0x3366FF, 0x33CCCC, 0x99CC00, 0xFFCC00, 0xFF9900, 0xFF6600, 0x666699, 0x969696,
  0x003366, 0x339966, 0x003300, 0x333300, 0x993300, 0x993366, 0x333399, 0x333333,
};

void xls_units(GString *out, const guint16 *u, gsize n) {
  for (gsize i = 0; i < n; i++) {
    gunichar c = u[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] <= 0xDFFF) {
      c = 0x10000 + ((c - 0xD800) << 10) + (u[i + 1] - 0xDC00);
      i++;
    } else if (c >= 0xD800 && c <= 0xDFFF) c = 0xFFFD;
    g_string_append_unichar(out, c);
  }
}

static gboolean next_rec(Ld *ld, gsize *pos, guint16 *type, const guint8 **data, guint *len) {
  if (*pos + 4 > ld->size) return FALSE;
  *type = u16(ld->buf + *pos);
  *len = u16(ld->buf + *pos + 2);
  if (*pos + 4 + *len > ld->size) return FALSE;
  *data = ld->buf + *pos + 4;
  *pos += 4 + *len;
  return TRUE;
}

static gboolean peek_type(Ld *ld, gsize pos, guint16 *type) {
  if (pos + 4 > ld->size) return FALSE;
  *type = u16(ld->buf + pos);
  return TRUE;
}

static char *bytes_to_utf8(Ld *ld, const guint8 *p, gsize n, gboolean codepage) {
  if (codepage && ld->codepage && ld->codepage != 1200 && ld->codepage != 1252) {
    char cp[16];
    if (ld->codepage == 32768) g_strlcpy(cp, "MACINTOSH", sizeof cp);
    else if (ld->codepage == 367) g_strlcpy(cp, "ASCII", sizeof cp);
    else g_snprintf(cp, sizeof cp, "CP%d", ld->codepage);
    char *r = g_convert((const char *)p, n, "UTF-8", cp, NULL, NULL, NULL);
    if (r) return r;
  }
  if (codepage && ld->codepage == 1252) {
    char *r = g_convert((const char *)p, n, "UTF-8", "CP1252", NULL, NULL, NULL);
    if (r) return r;
  }
  GString *s = g_string_sized_new(n + 8);
  for (gsize i = 0; i < n; i++) g_string_append_unichar(s, p[i]);
  return g_string_free(s, FALSE);
}

char *xls_chars(Ld *ld, const guint8 *p, guint n, gboolean high) {
  if (!high) return bytes_to_utf8(ld, p, n, !ld->biff8);
  guint16 *u = g_new(guint16, n + 1);
  for (guint i = 0; i < n; i++) u[i] = u16(p + 2 * i);
  GString *s = g_string_sized_new(n + 8);
  xls_units(s, u, n);
  g_free(u);
  return g_string_free(s, FALSE);
}

char *xls_rec_string(Ld *ld, const guint8 *p, guint avail, gboolean len16, guint *used) {
  guint hdr = len16 ? 2 : 1;
  if (avail < hdr) { *used = avail; return g_strdup(""); }
  guint cch = len16 ? u16(p) : p[0];
  if (!ld->biff8) {
    guint n = MIN(cch, avail - hdr);
    *used = hdr + n;
    return bytes_to_utf8(ld, p + hdr, n, TRUE);
  }
  if (avail < hdr + 1) { *used = avail; return g_strdup(""); }
  guint8 flags = p[hdr];
  guint off = hdr + 1, runs = 0, ext = 0;
  if ((flags & 0x08) && off + 2 <= avail) { runs = u16(p + off); off += 2; }
  if ((flags & 0x04) && off + 4 <= avail) { ext = u32(p + off); off += 4; }
  gboolean high = flags & 1;
  guint bytes = MIN(cch * (high ? 2 : 1), avail > off ? avail - off : 0);
  char *r;
  r = xls_chars(ld, p + off, high ? bytes / 2 : bytes, high);
  *used = (guint)MIN((guint64)off + bytes + runs * 4 + ext, (guint64)avail);
  return r;
}

typedef struct { const guint8 *p; guint len; } Seg;
typedef struct { Seg *segs; guint n, si, pos; } SstR;

static gboolean sr_fix(SstR *r) {
  while (r->si < r->n && r->pos >= r->segs[r->si].len) { r->si++; r->pos = 0; }
  return r->si < r->n;
}

static int sr_u8(SstR *r) {
  if (!sr_fix(r)) return -1;
  return r->segs[r->si].p[r->pos++];
}

static gboolean sr_bytes(SstR *r, guint8 *out, guint n) {
  for (guint i = 0; i < n; i++) {
    int b = sr_u8(r);
    if (b < 0) return FALSE;
    out[i] = b;
  }
  return TRUE;
}

static void sr_skip(SstR *r, guint32 n) {
  while (n && sr_fix(r)) {
    guint take = MIN(n, r->segs[r->si].len - r->pos);
    r->pos += take;
    n -= take;
  }
}

static char *sst_string(SstR *r, guint8 **pr, guint *npr) {
  guint8 h[3];
  if (!sr_bytes(r, h, 3)) return NULL;
  guint cch = u16(h);
  guint8 flags = h[2];
  guint8 tmp[4];
  guint runs = 0;
  guint32 ext = 0;
  if (flags & 0x08) { if (!sr_bytes(r, tmp, 2)) return NULL; runs = u16(tmp); }
  if (flags & 0x04) { if (!sr_bytes(r, tmp, 4)) return NULL; ext = u32(tmp); }
  gboolean high = flags & 1;
  guint16 *u = g_new(guint16, cch + 1);
  guint got = 0;
  while (got < cch) {
    if (r->si >= r->n) break;
    if (r->pos >= r->segs[r->si].len) {
      r->si++;
      r->pos = 0;
      if (r->si >= r->n) break;
      if (r->segs[r->si].len == 0) continue;
      high = r->segs[r->si].p[r->pos++] & 1;
      continue;
    }
    const Seg *s = &r->segs[r->si];
    guint left = s->len - r->pos;
    if (high) {
      guint take = MIN(cch - got, left / 2);
      for (guint i = 0; i < take; i++) u[got++] = u16(s->p + r->pos + 2 * i);
      r->pos += take * 2;
      if (take == 0) r->pos = s->len;
    } else {
      guint take = MIN(cch - got, left);
      for (guint i = 0; i < take; i++) u[got++] = s->p[r->pos + i];
      r->pos += take;
    }
  }
  GString *str = g_string_sized_new(got + 8);
  xls_units(str, u, got);
  g_free(u);
  *pr = NULL;
  *npr = 0;
  if (runs) {
    *pr = g_malloc0(runs * 4u);
    if (sr_bytes(r, *pr, runs * 4u)) *npr = runs;
  }
  sr_skip(r, ext);
  return g_string_free(str, FALSE);
}

static guint32 font_color(Ld *ld, const XFont *f) { return f->icv == 0x7FFF ? 0 : xls_icv(ld, f->icv); }

static const XFont *font_at(Ld *ld, guint ix) {
  if (ix >= 4) ix--;
  return ix < ld->fonts->len ? &g_array_index(ld->fonts, XFont, ix) : NULL;
}

static const char *rich_string(Ld *ld, const char *s, const guint8 *pr, guint npr) {
  GArray *runs = g_array_new(FALSE, TRUE, sizeof(ShRun));
  const char *p = s;
  guint unit = 0, len = strlen(s);
  ShRun cur = {.plain = TRUE};
  for (guint i = 0; i <= npr; i++) {
    guint at = i < npr ? u16(pr + 4 * i) : G_MAXUINT;
    while (*p && unit < at) { unit += g_utf8_get_char(p) > 0xFFFF ? 2 : 1; p = g_utf8_next_char(p); }
    cur.len = (guint)(p - s) - cur.start;
    if (cur.len) g_array_append_val(runs, cur);
    if (i == npr || (guint)(p - s) >= len) break;
    const XFont *f = font_at(ld, u16(pr + 4 * i + 2));
    cur = (ShRun){.start = p - s, .plain = !f};
    if (f) {
      cur.bold = f->bold; cur.italic = f->italic; cur.underline = f->underline; cur.strike = f->strike;
      cur.script = f->script; cur.size = f->size; cur.font = f->name; cur.color = font_color(ld, f);
    }
  }
  gboolean rich = FALSE;
  for (guint i = 0; i < runs->len; i++) rich |= !g_array_index(runs, ShRun, i).plain;
  const char *r = rich ? sh_intern_rich(ld->book, s, (ShRun *)runs->data, runs->len) : sh_intern(ld->book, s);
  g_array_free(runs, TRUE);
  return r;
}

static void parse_sst(Ld *ld, GArray *segs) {
  if (!segs->len || ((Seg *)segs->data)[0].len < 8) return;
  Seg *first = &g_array_index(segs, Seg, 0);
  guint32 unique = u32(first->p + 4);
  first->p += 8;
  first->len -= 8;
  SstR r = {(Seg *)segs->data, segs->len, 0, 0};
  unique = MIN(unique, 4000000u);
  for (guint32 i = 0; i < unique; i++) {
    guint8 *pr = NULL;
    guint npr = 0;
    char *s = sst_string(&r, &pr, &npr);
    if (!s) break;
    g_ptr_array_add(ld->sst, (gpointer)(npr ? rich_string(ld, s, pr, npr) : sh_intern(ld->book, s)));
    g_free(s);
    g_free(pr);
  }
}

guint32 xls_icv(Ld *ld, guint icv) {
  if (icv < 64) return SH_RGB(ld->palette[icv]);
  return 0;
}

guint8 xls_border_in(guint dg) {
  static const guint8 m[14] = {SH_B_NONE, SH_B_THIN, SH_B_MEDIUM, SH_B_DASHED, SH_B_DOTTED, SH_B_THICK,
                               SH_B_DOUBLE, SH_B_HAIR, SH_B_DASHED, SH_B_DASHED, SH_B_DASHED,
                               SH_B_DASHED, SH_B_DASHED, SH_B_DASHED};
  return dg < 14 ? m[dg] : SH_B_THIN;
}

static guint32 mix(guint32 a, guint32 b) {
  guint32 r = 0;
  for (int sh = 0; sh < 24; sh += 8) r |= ((((a >> sh) & 0xFF) + ((b >> sh) & 0xFF)) / 2) << sh;
  return SH_RGB(r);
}

static guint32 xf_style(Ld *ld, guint ixfe) {
  if (ixfe >= ld->xfs->len) return 0;
  XXf *x = &g_array_index(ld->xfs, XXf, ixfe);
  if (x->mapped) return x->style;
  ShStyle st;
  sh_style_init(&st);
  const XFont *f = font_at(ld, x->ifnt);
  if (f) {
    st.font = f->name == ld->book->def_font ? NULL : f->name;
    st.size = fabsf(f->size - ld->book->def_size) < 0.01f ? 0 : f->size;
    st.bold = f->bold;
    st.italic = f->italic;
    st.underline = f->underline;
    st.strike = f->strike;
    st.color = font_color(ld, f);
  }
  if (x->ifmt) {
    const char *code = x->ifmt == 14 || x->ifmt == 22 ? NULL : g_hash_table_lookup(ld->formats, GUINT_TO_POINTER(x->ifmt));
    if (!code && x->ifmt < G_N_ELEMENTS(ld->keep->sys_fmt)) code = ld->keep->sys_fmt[x->ifmt] = sh_intern(ld->book, sh_builtin_numfmt(x->ifmt));
    if (code && g_ascii_strcasecmp(code, "General")) st.numfmt = sh_intern(ld->book, code);
  }
  st.halign = x->halign <= 6 ? x->halign : SH_HA_JUSTIFY;
  st.valign = x->valign == 0 ? SH_VA_TOP : x->valign == 1 ? SH_VA_CENTER : x->valign == 2 ? SH_VA_BOTTOM : SH_VA_CENTER;
  st.wrap = x->wrap;
  st.indent = x->indent;
  st.rotation = x->rot;
  for (int i = 0; i < 4; i++) {
    st.border[i] = xls_border_in(x->border[i]);
    if (st.border[i]) st.bcolor[i] = xls_icv(ld, x->bicv[i]);
  }
  if (x->fls == 1) st.fill = xls_icv(ld, x->fore);
  else if (x->fls > 1 && x->fore < 64) {
    guint32 b = x->back < 64 ? ld->palette[x->back] : 0xFFFFFF;
    st.fill = mix(ld->palette[x->fore], b);
  }
  x->style = sh_book_style(ld->book, &st);
  x->mapped = TRUE;
  return x->style;
}

static void parse_font(Ld *ld, const guint8 *d, guint len) {
  if (len < 14) return;
  XFont f = {0};
  f.size = u16(d) / 20.0f;
  guint16 grbit = u16(d + 2);
  f.italic = (grbit & 0x02) != 0;
  f.strike = (grbit & 0x08) != 0;
  f.icv = u16(d + 4);
  f.bold = u16(d + 6) >= 700;
  f.script = u16(d + 8) == 1 ? 1 : u16(d + 8) == 2 ? -1 : 0;
  f.underline = d[10] != 0;
  guint used;
  char *name = xls_rec_string(ld, d + 14, len - 14, FALSE, &used);
  f.name = sh_intern(ld->book, name);
  g_free(name);
  if (ld->fonts->len == 0) {
    ld->book->def_font = f.name;
    if (f.size > 0) ld->book->def_size = f.size;
  }
  g_array_append_val(ld->fonts, f);
}

static void parse_xf(Ld *ld, const guint8 *d, guint len) {
  XXf x = {0};
  if (ld->biff8 && len >= 20) {
    x.ifnt = u16(d);
    x.ifmt = u16(d + 2);
    x.halign = d[6] & 7;
    x.wrap = (d[6] >> 3) & 1;
    x.valign = (d[6] >> 4) & 7;
    x.rot = d[7];
    x.indent = d[8] & 0x0F;
    guint32 b1 = u32(d + 10), b2 = u32(d + 14);
    x.border[SH_SIDE_L] = b1 & 0xF;
    x.border[SH_SIDE_R] = (b1 >> 4) & 0xF;
    x.border[SH_SIDE_T] = (b1 >> 8) & 0xF;
    x.border[SH_SIDE_B] = (b1 >> 12) & 0xF;
    x.bicv[SH_SIDE_L] = (b1 >> 16) & 0x7F;
    x.bicv[SH_SIDE_R] = (b1 >> 23) & 0x7F;
    x.bicv[SH_SIDE_T] = b2 & 0x7F;
    x.bicv[SH_SIDE_B] = (b2 >> 7) & 0x7F;
    x.fls = (b2 >> 26) & 0x3F;
    guint16 c = u16(d + 18);
    x.fore = c & 0x7F;
    x.back = (c >> 7) & 0x7F;
  } else if (!ld->biff8 && len >= 16) {
    x.ifnt = u16(d);
    x.ifmt = u16(d + 2);
    x.halign = d[6] & 7;
    x.wrap = (d[6] >> 3) & 1;
    x.valign = (d[6] >> 4) & 7;
    guint32 a = u32(d + 8), b = u32(d + 12);
    x.fore = a & 0x7F;
    x.back = (a >> 7) & 0x7F;
    x.fls = (a >> 16) & 0x3F;
    x.border[SH_SIDE_B] = (a >> 22) & 7;
    x.bicv[SH_SIDE_B] = (a >> 25) & 0x7F;
    x.border[SH_SIDE_T] = b & 7;
    x.border[SH_SIDE_L] = (b >> 3) & 7;
    x.border[SH_SIDE_R] = (b >> 6) & 7;
    x.bicv[SH_SIDE_T] = (b >> 9) & 0x7F;
    x.bicv[SH_SIDE_L] = (b >> 16) & 0x7F;
    x.bicv[SH_SIDE_R] = (b >> 23) & 0x7F;
  } else return;
  g_array_append_val(ld->xfs, x);
}

typedef struct {
  int r1, r2, c1, c2;
  guint8 *rgce;
  guint cce;
} XShared;

typedef struct { int r, c, mr, mc; } XPending;

static void put_str_ptr(ShSheet *sh, int r, int c, const char *pooled, guint32 style) {
  ShCell *cell = sh_cell_ensure(sh, r, c);
  cell->type = SH_STR;
  cell->v.str = pooled;
  cell->style = style;
}

static double rk_value(guint32 rk) {
  double v;
  if (rk & 2) v = (double)((gint32)rk >> 2);
  else {
    guint64 bits = (guint64)(rk & 0xFFFFFFFCu) << 32;
    memcpy(&v, &bits, 8);
  }
  return (rk & 1) ? v / 100 : v;
}

static gboolean blank_matters(ShSheet *sh, int r, int c, guint32 style) {
  return c < XLS_COLS && sh_style_at(sh, r, c) != style;
}

static void keep_rec(GByteArray **to, guint16 type, const guint8 *d, guint len) {
  if (!*to) *to = g_byte_array_new();
  w16(*to, type); w16(*to, len);
  g_byte_array_append(*to, d, len);
}

static void keep_free(gpointer p) {
  XlsKeep *k = p;
  if (k->setup) g_byte_array_unref(k->setup);
  if (k->protect) g_byte_array_unref(k->protect);
  if (k->zoom) g_byte_array_unref(k->zoom);
  g_free(k);
}

static void parse_sheet(Ld *ld, XSheet *xs) {
  ShSheet *sh = sh_book_sheet(ld->book, xs->sheet);
  gsize pos = xs->pos;
  guint16 type;
  const guint8 *d;
  guint len;
  if (!next_rec(ld, &pos, &type, &d, &len) || type != R_BOF) return;
  int depth = 0;
  gboolean frozen = FALSE;
  int fs_r = -1, fs_c = -1;
  guint32 fs_style = 0;
  GArray *shared = g_array_new(FALSE, FALSE, sizeof(XShared));
  GArray *pending = g_array_new(FALSE, FALSE, sizeof(XPending));
  GArray *arrays = g_array_new(FALSE, FALSE, sizeof(ShRange));
  XlsKeep *kept = g_new0(XlsKeep, 1);
  g_hash_table_insert(ld->keep->sheets, sh, kept);
  XDraw dr = {g_byte_array_new(), g_array_new(FALSE, FALSE, sizeof(XRec)), g_array_new(FALSE, FALSE, sizeof(XTxo)),
              g_array_new(FALSE, FALSE, sizeof(XRec)), g_array_new(FALSE, FALSE, sizeof(XRec))};
  XCond cond = {g_array_new(FALSE, FALSE, sizeof(ShRange)), 0, 0};
  gboolean has_filter = FALSE, filtering = FALSE;
  guint16 prev = 0;

  while (next_rec(ld, &pos, &type, &d, &len)) {
    if (type == R_BOF) {
      depth++;
      if (len >= 4 && u16(d + 2) == 0x20) ld->keep->loss |= XLS_L_CHARTS;
      continue;
    }
    if (type == R_EOF) { if (depth-- == 0) break; continue; }
    if (depth > 0) continue;
    if (type != R_CONTINUE) prev = type;
    switch (type) {
    case R_NUMBER: case R_RK: case R_LABELSST: case R_LABEL: case R_RSTRING: case R_BOOLERR: case R_BLANK: case R_FORMULA: case R_MULRK: case R_MULBLANK:
      if (len < 6 || u16(d + 2) >= XLS_COLS) continue;
      break;
    default: break;
    }
    if (type != R_STRING && type != R_SHRFMLA && type != R_ARRAY && type != R_CONTINUE) fs_r = -1;
    switch (type) {
    case R_NUMBER:
      if (len >= 14) sh_set_num(sh, u16(d), u16(d + 2), f64(d + 6), xf_style(ld, u16(d + 4)));
      break;
    case R_RK:
      if (len >= 10) sh_set_num(sh, u16(d), u16(d + 2), rk_value(u32(d + 6)), xf_style(ld, u16(d + 4)));
      break;
    case R_MULRK:
      if (len >= 6) {
        int r = u16(d), c = u16(d + 2);
        for (guint o = 4; o + 8 <= len && c < XLS_COLS; o += 6, c++)
          sh_set_num(sh, r, c, rk_value(u32(d + o + 2)), xf_style(ld, u16(d + o)));
      }
      break;
    case R_LABELSST:
      if (len >= 10) {
        guint32 k = u32(d + 6);
        put_str_ptr(sh, u16(d), u16(d + 2), k < ld->sst->len ? ld->sst->pdata[k] : sh_intern(ld->book, ""),
                    xf_style(ld, u16(d + 4)));
      }
      break;
    case R_LABEL: case R_RSTRING:
      if (len >= 8) {
        guint used;
        char *s = xls_rec_string(ld, d + 6, len - 6, TRUE, &used);
        sh_set_str(ld->book, sh, u16(d), u16(d + 2), s, xf_style(ld, u16(d + 4)));
        g_free(s);
      }
      break;
    case R_BOOLERR:
      if (len >= 8) {
        guint32 stl = xf_style(ld, u16(d + 4));
        if (d[7]) sh_set_err(ld->book, sh, u16(d), u16(d + 2), xls_error_text(d[6]), stl);
        else sh_set_bool(sh, u16(d), u16(d + 2), d[6] != 0, stl);
      }
      break;
    case R_BLANK: {
      guint32 stl = xf_style(ld, u16(d + 4));
      if (blank_matters(sh, u16(d), u16(d + 2), stl)) sh_cell_ensure(sh, u16(d), u16(d + 2))->style = stl;
      break;
    }
    case R_MULBLANK: {
      int r = u16(d), c = u16(d + 2);
      for (guint o = 4; o + 4 <= len; o += 2, c++) {
        guint32 stl = xf_style(ld, u16(d + o));
        if (blank_matters(sh, r, c, stl)) sh_cell_ensure(sh, r, c)->style = stl;
      }
      break;
    }
    case R_FORMULA: {
      if (len < 22) break;
      int r = u16(d), c = u16(d + 2);
      guint32 stl = xf_style(ld, u16(d + 4));
      const guint8 *res = d + 6;
      if (u16(res + 6) == 0xFFFF) {
        switch (res[0]) {
        case 0: sh_set_str(ld->book, sh, r, c, "", stl); fs_r = r; fs_c = c; fs_style = stl; break;
        case 1: sh_set_bool(sh, r, c, res[2] != 0, stl); break;
        case 2: sh_set_err(ld->book, sh, r, c, xls_error_text(res[2]), stl); break;
        default: sh_set_str(ld->book, sh, r, c, "", stl); break;
        }
      } else sh_set_num(sh, r, c, f64(res), stl);
      if (!ld->biff8) { ld->keep->loss |= XLS_L_FORMULAS; break; }
      guint cce = MIN((guint)u16(d + 20), len - 22);
      const guint8 *rgce = d + 22;
      if (cce >= 5 && rgce[0] == 0x01) {
        XPending pd = {r, c, u16(rgce + 1), u16(rgce + 3)};
        gboolean done = FALSE;
        for (guint k = 0; k < shared->len && !done; k++) {
          XShared *s = &g_array_index(shared, XShared, k);
          if (s->r1 == pd.mr && s->c1 == pd.mc && r >= s->r1 && r <= s->r2 && c >= s->c1 && c <= s->c2) {
            char *f = xls_decode(ld, s->rgce, s->cce, s->cce, r, c, TRUE);
            if (f) sh_set_formula(sh, r, c, f);
            g_free(f);
            done = TRUE;
          }
        }
        if (!done) g_array_append_val(pending, pd);
      } else {
        char *f = xls_decode(ld, rgce, cce, len - 22, r, c, FALSE);
        if (f) sh_set_formula(sh, r, c, f);
        else ld->keep->loss |= XLS_L_FORMULAS;
        g_free(f);
      }
      break;
    }
    case R_SHRFMLA:
      if (len >= 10) {
        XShared s = {u16(d), u16(d + 2), d[4], d[5], NULL, 0};
        s.cce = MIN((guint)u16(d + 8), len - 10);
        s.rgce = g_memdup2(d + 10, s.cce);
        g_array_append_val(shared, s);
        for (guint k = 0; k < pending->len; k++) {
          XPending *pd = &g_array_index(pending, XPending, k);
          if (pd->mr == s.r1 && pd->mc == s.c1 && pd->r >= s.r1 && pd->r <= s.r2 && pd->c >= s.c1 && pd->c <= s.c2) {
            char *f = xls_decode(ld, s.rgce, s.cce, s.cce, pd->r, pd->c, TRUE);
            if (f) sh_set_formula(sh, pd->r, pd->c, f);
            g_free(f);
            g_array_remove_index_fast(pending, k--);
          }
        }
      }
      break;
    case R_ARRAY:
      if (ld->biff8 && len >= 14) {
        ShRange a = {u16(d), d[4], u16(d + 2), d[5]};
        if (a.r2 < a.r1 || a.c2 < a.c1) break;
        char *f = xls_decode(ld, d + 14, u16(d + 12), len - 14, a.r1, a.c1, FALSE);
        if (f) {
          sh_set_formula(sh, a.r1, a.c1, f);
          sh_set_array(sh, a.r1, a.c1, a);
        } else ld->keep->loss |= XLS_L_FORMULAS;
        g_free(f);
        g_array_append_val(arrays, a);
      }
      break;
    case R_STRING:
      if (fs_r >= 0 && len >= 2) {
        guint used;
        char *s = xls_rec_string(ld, d, len, TRUE, &used);
        sh_set_str(ld->book, sh, fs_r, fs_c, s, fs_style);
        g_free(s);
      }
      fs_r = -1;
      break;
    case R_ROW:
      if (len >= 16) {
        guint16 grbit = u16(d + 12);
        guint16 h = u16(d + 6) & 0x7FFF;
        gboolean custom = (grbit & 0x40) != 0, hidden = (grbit & 0x20) != 0;
        guint32 stl = grbit & 0x80 ? xf_style(ld, u16(d + 14) & 0xFFF) : 0;
        if (custom || hidden || !(u16(d + 6) & 0x8000) || (grbit & 0x17) || stl) {
          ShRow *row = sh_row_ensure(sh, u16(d));
          row->style = stl;
          row->outline = (grbit & 7) | (grbit & 0x10 ? 0x80 : 0);
          if (h && (custom || !(u16(d + 6) & 0x8000))) row->height = h / 20.0f * 96 / 72;
          row->custom = custom;
          row->hidden = hidden;
        }
      }
      break;
    case R_DEFAULTROWHEIGHT:
      if (len >= 4 && u16(d + 2)) sh->def_row_h = u16(d + 2) / 20.0f * 96 / 72;
      break;
    case R_DEFCOLWIDTH:
      if (len >= 2) sh->def_col_w = u16(d) * 7 + 8;
      break;
    case R_STANDARDWIDTH:
      if (len >= 2 && u16(d)) sh->def_col_w = u16(d) * 7.0f / 256;
      break;
    case R_COLINFO:
      if (len >= 10) {
        int c1 = u16(d), c2 = MIN(u16(d + 2), 255);
        float w = u16(d + 4) * 7.0f / 256;
        guint16 grbit = u16(d + 8);
        guint32 stl = xf_style(ld, u16(d + 6));
        for (int c = c1; c <= c2; c++) {
          ShCol *col = sh_col_ensure(sh, c);
          col->width = w;
          col->hidden = (grbit & 1) != 0 || !w;
          col->style = stl;
          col->outline = ((grbit >> 8) & 7) | (grbit & 0x1000 ? 0x80 : 0);
        }
      }
      break;
    case R_MERGEDCELLS:
      if (len >= 2) {
        guint n = u16(d);
        for (guint k = 0; k < n && 2 + k * 8 + 8 <= len; k++) {
          const guint8 *m = d + 2 + k * 8;
          ShRange rg = {u16(m), u16(m + 4), u16(m + 2), u16(m + 6)};
          if (rg.r2 >= rg.r1 && rg.c2 >= rg.c1 && (rg.r2 > rg.r1 || rg.c2 > rg.c1)) g_array_append_val(sh->merges, rg);
        }
      }
      break;
    case R_WINDOW2:
      if (len >= 2) {
        guint16 g = u16(d);
        sh->show_grid = (g & 0x02) != 0;
        frozen = (g & 0x08) != 0;
      }
      break;
    case R_PANE:
      if (frozen && len >= 4) {
        sh->freeze_cols = u16(d);
        sh->freeze_rows = u16(d + 2);
      }
      break;
    case R_SELECTION:
      if (len >= 5) { sh->sel_r = u16(d + 1); sh->sel_c = MIN(u16(d + 3), XLS_COLS - 1); }
      break;
    case R_HBREAKS: case R_VBREAKS: case R_HCENTER: case R_VCENTER: case R_PRINTGRID: case R_SETUP:
      if (type == R_SETUP && len >= 16 && !(u16(d + 10) & 4)) {
        sh->paper.scale = CLAMP(u16(d + 2), 10, 400) / 100.0f;
        sh->paper.fit_w = u16(d + 6); sh->paper.fit_h = u16(d + 8);
        sh->paper.size = u16(d) < 1000 ? u16(d) : 0;
        sh->paper.orient = u16(d + 10) & 2 ? SH_ORIENT_PORTRAIT : SH_ORIENT_LANDSCAPE;
        if (len >= 32) {
          double hm = f64(d + 16), fm = f64(d + 24);
          if (isfinite(hm) && isfinite(fm)) { sh->paper.margin[SH_M_HEADER] = CLAMP(hm, 0, 20); sh->paper.margin[SH_M_FOOTER] = CLAMP(fm, 0, 20); }
        }
      } else if (type == R_HBREAKS || type == R_VBREAKS) {
        for (guint k = 0, n = len >= 2 ? u16(d) : 0; k < n && 2 + (k + 1) * (ld->biff8 ? 6 : 2) <= len; k++) sh_paper_break(sh, type == R_HBREAKS, u16(d + 2 + k * (ld->biff8 ? 6 : 2)));
      } else if (len >= 2) *(type == R_PRINTGRID ? &sh->paper.grid : type == R_HCENTER ? &sh->paper.hcenter : &sh->paper.vcenter) = u16(d) != 0;
      if (ld->biff8) keep_rec(&kept->setup, type, d, len);
      break;
    case R_LEFTMARGIN: case R_RIGHTMARGIN: case R_TOPMARGIN: case R_BOTTOMMARGIN:
      if (len >= 8 && isfinite(f64(d))) {
        if (!sh->paper.has_margins) { double hf[2] = {sh->paper.margin[SH_M_HEADER], sh->paper.margin[SH_M_FOOTER]}; sh_paper_margins(0, sh->paper.margin); if (hf[0] > 0) { sh->paper.margin[SH_M_HEADER] = hf[0]; sh->paper.margin[SH_M_FOOTER] = hf[1]; } }
        sh->paper.has_margins = TRUE;
        sh->paper.margin[type - R_LEFTMARGIN] = CLAMP(f64(d), 0, 20);
      }
      if (ld->biff8) keep_rec(&kept->setup, type, d, len);
      break;
    case R_CALCMODE: case R_CALCCOUNT: case R_REFMODE: case R_ITERATION: case R_DELTA: case R_SAVERECALC: case R_GRIDSET:
    case R_PRINTHEADERS: case R_HEADER: case R_FOOTER:
      if (ld->biff8) keep_rec(&kept->setup, type, d, len);
      break;
    case R_PROTECT: case R_SCENPROTECT: case R_OBJPROTECT: case R_PASSWORD: keep_rec(&kept->protect, type, d, len); break;
    case R_SCL: if (len >= 4) keep_rec(&kept->zoom, type, d, len); break;
    case R_WSBOOL: if (len >= 2) { kept->wsbool = u16(d); kept->has_wsbool = TRUE; sh->paper.fit = (kept->wsbool & 0x100) != 0; } break;
    case R_SHEETEXT:
      if (len >= 20) { guint icv = u32(d + 16) & 0x7F; if (icv >= 8 && icv < 64) sh->tab_color = xls_icv(ld, icv); }
      break;
    case R_MSODRAWING: g_byte_array_append(dr.escher, d, len); break;
    case R_OBJ: { XRec o = {d, len}; g_array_append_val(dr.objs, o); break; }
    case R_TXO: { XTxo t = {{d, len}, dr.conts->len, 0}; g_array_append_val(dr.txos, t); break; }
    case R_CONTINUE:
      if (prev == R_TXO && dr.txos->len) {
        XRec o = {d, len};
        g_array_append_val(dr.conts, o);
        g_array_index(dr.txos, XTxo, dr.txos->len - 1).n++;
      } else if (prev == R_MSODRAWING || prev == R_OBJ) g_byte_array_append(dr.escher, d, len);
      break;
    case R_NOTE: if (ld->biff8) { XRec o = {d, len}; g_array_append_val(dr.notes, o); } break;
    case R_HLINK: xls_hlink_in(ld, sh, d, len); break;
    case R_HLINKTOOLTIP: xls_hltip_in(ld, sh, d, len); break;
    case R_CONDFMT: if (ld->biff8) xls_condfmt_in(ld, &cond, d, len); break;
    case R_CF: if (ld->biff8) xls_cf_in(ld, sh, &cond, d, len); break;
    case R_DV: if (ld->biff8) xls_dv_in(ld, sh, d, len); break;
    case R_AUTOFILTERINFO: has_filter = TRUE; break;
    case R_FILTERMODE: filtering = TRUE; break;
    case R_AUTOFILTER: if (ld->biff8) xls_autofilter_in(ld, sh, d, len); break;
    case R_SXVIEW: ld->keep->loss |= XLS_L_PIVOT; break;
    case R_SCENARIOS: if (len >= 2 && u16(d)) ld->keep->loss |= XLS_L_SCENARIOS; break;
    case R_QUERYTABLE: ld->keep->loss |= XLS_L_QUERIES; break;
    case R_CF12: ld->keep->loss |= XLS_L_CF12; break;
    case R_AUTOFILTER12: ld->keep->loss |= XLS_L_FILTER; break;
    case 0x01AA: ld->keep->loss |= XLS_L_VIEWS; break;
    case 0x0236: ld->keep->loss |= XLS_L_FORMULAS; break;
    default: break;
    }
  }
  for (guint k = 0; k < shared->len; k++) g_free(g_array_index(shared, XShared, k).rgce);
  g_array_free(shared, TRUE);
  g_array_free(pending, TRUE);
  for (guint k = 0; k < arrays->len; k++) {
    const ShRange a = g_array_index(arrays, ShRange, k);
    for (int r = a.r1; r <= a.r2 && r < (int)sh->rows->len; r++) {
      ShRow *row = &g_array_index(sh->rows, ShRow, r);
      for (guint i = 0; i < row->n; i++)
        if (row->cells[i].col >= a.c1 && row->cells[i].col <= a.c2 && (r != a.r1 || row->cells[i].col != a.c1) && !(row->cells[i].flags & SH_CELL_FORMULA))
          row->cells[i].flags |= SH_CELL_SPILL;
    }
  }
  g_array_free(arrays, TRUE);
  if (!has_filter) g_clear_pointer(&sh->x->filter, sh_filter_free);
  const ShFilter *ft = sh->x->filter;
  if (ft && (filtering || ft->cols->len))
    for (int r = ft->range.r1 + 1; r <= ft->range.r2 && r < (int)sh->rows->len; r++) {
      ShRow *row = &g_array_index(sh->rows, ShRow, r);
      row->filtered = row->hidden && !(row->outline & 7);
    }
  if (ld->biff8) xls_draw_in(ld, sh, &dr);
  g_byte_array_free(dr.escher, TRUE);
  g_array_free(dr.objs, TRUE);
  g_array_free(dr.txos, TRUE);
  g_array_free(dr.conts, TRUE);
  g_array_free(dr.notes, TRUE);
  g_array_free(cond.ranges, TRUE);
  sh_sheet_compact(sh);
}

static void ld_free(Ld *ld) {
  for (guint i = 0; i < ld->bsheets->len; i++) g_free(g_array_index(ld->bsheets, XSheet, i).name);
  g_array_free(ld->bsheets, TRUE);
  g_array_free(ld->fonts, TRUE);
  g_array_free(ld->xfs, TRUE);
  g_array_free(ld->xti, TRUE);
  for (guint i = 0; i < ld->sups->len; i++) g_ptr_array_free(g_array_index(ld->sups, XSup, i).names, TRUE);
  g_array_free(ld->sups, TRUE);
  for (guint i = 0; i < ld->names->len; i++) g_free(g_array_index(ld->names, XName, i).name);
  g_array_free(ld->names, TRUE);
  if (ld->dgg) g_byte_array_free(ld->dgg, TRUE);
  if (ld->blips) g_ptr_array_free(ld->blips, TRUE);
  g_hash_table_destroy(ld->formats);
  g_ptr_array_free(ld->sst, TRUE);
}

static void data_free(gpointer p) {
  XlsData *k = p;
  g_hash_table_destroy(k->sheets);
  if (k->summary) g_bytes_unref(k->summary);
  if (k->doc_summary) g_bytes_unref(k->doc_summary);
  if (k->protect) g_byte_array_unref(k->protect);
  g_free(k);
}

static GBytes *small_stream(GsfInfile *ole, const char *name) {
  GsfInput *in = gsf_infile_child_by_name(ole, name);
  if (!in) return NULL;
  gsf_off_t n = gsf_input_size(in);
  guint8 *buf = n > 0 && n < (1 << 20) ? g_malloc(n) : NULL;
  if (buf && !gsf_input_read(in, n, buf)) g_clear_pointer(&buf, g_free);
  g_object_unref(in);
  return buf ? g_bytes_new_take(buf, n) : NULL;
}

static guint8 *read_stream(const char *path, gsize *size, XlsData *keep, GError **error) {
  GError *e = NULL;
  GsfInput *in = gsf_input_stdio_new(od_plain_path(path), &e);
  if (!in) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Не удалось открыть файл: %s"), e ? e->message : "");
    g_clear_error(&e);
    return NULL;
  }
  GsfInfile *ole = gsf_infile_msole_new(in, &e);
  g_object_unref(in);
  if (!ole) {
    g_clear_error(&e);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Это не файл Excel 97–2003 (повреждён или другой формат)"));
    return NULL;
  }
  GsfInput *wb = gsf_infile_child_by_name(ole, "Workbook");
  if (!wb) wb = gsf_infile_child_by_name(ole, "Book");
  if (!wb) wb = gsf_infile_child_by_name(ole, "WORKBOOK");
  for (int i = 0; i < gsf_infile_num_children(ole); i++) {
    const char *n = gsf_infile_name_by_index(ole, i);
    if (!n) continue;
    if (!strcmp(n, "_VBA_PROJECT_CUR") || !strcmp(n, "VBA")) keep->loss |= XLS_L_MACROS;
    else if (!strcmp(n, "_SX_DB_CUR")) keep->loss |= XLS_L_PIVOT;
    else if (g_str_has_prefix(n, "MBD") || g_str_has_prefix(n, "LNK")) keep->loss |= XLS_L_OLE;
    else if (!strcmp(n, "_signatures") || !strcmp(n, "_xmlsignatures")) keep->loss |= XLS_L_SIGNATURE;
  }
  keep->summary = small_stream(ole, "\005SummaryInformation");
  keep->doc_summary = small_stream(ole, "\005DocumentSummaryInformation");
  g_object_unref(ole);
  if (!wb) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В файле нет книги Excel"));
    return NULL;
  }
  gsf_off_t n = gsf_input_size(wb);
  guint8 *buf = NULL;
  if (n > 0 && n < ((gsf_off_t)1 << 31)) {
    buf = g_malloc(n);
    if (!gsf_input_read(wb, n, buf)) { g_free(buf); buf = NULL; }
  }
  g_object_unref(wb);
  if (!buf) g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Не удалось прочитать книгу Excel"));
  *size = n;
  return buf;
}

ShBook *sh_xls_load(const char *path, GError **error) {
  gsize size = 0;
  XlsData *keep = g_new0(XlsData, 1);
  keep->sheets = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, keep_free);
  guint8 *buf = read_stream(path, &size, keep, error);
  if (!buf) { data_free(keep); return NULL; }
  Ld ld = {0};
  ld.keep = keep;
  ld.buf = buf;
  ld.size = size;
  ld.fonts = g_array_new(FALSE, FALSE, sizeof(XFont));
  ld.xfs = g_array_new(FALSE, FALSE, sizeof(XXf));
  ld.bsheets = g_array_new(FALSE, FALSE, sizeof(XSheet));
  ld.xti = g_array_new(FALSE, FALSE, sizeof(XTi));
  ld.sups = g_array_new(FALSE, FALSE, sizeof(XSup));
  ld.names = g_array_new(FALSE, FALSE, sizeof(XName));
  ld.formats = g_hash_table_new(g_direct_hash, g_direct_equal);
  ld.sst = g_ptr_array_new();
  for (int i = 0; i < 8; i++) ld.palette[i] = default_palette[i];
  for (int i = 0; i < 56; i++) ld.palette[8 + i] = default_palette[i];

  gsize pos = 0;
  guint16 type;
  const guint8 *d;
  guint len;
  const char *err = NULL;
  int active_tab = 0;
  if (!next_rec(&ld, &pos, &type, &d, &len) || type != R_BOF || len < 4) err = _("Это не файл Excel 97–2003");
  else {
    guint16 vers = u16(d);
    if (vers == 0x0600) ld.biff8 = TRUE;
    else if (vers == 0x0500) ld.biff8 = FALSE;
    else err = _("Файлы Excel 2.x–4.x не поддерживаются");
  }
  ld.book = sh_book_new(SH_FMT_XLS);
  ShBook *book = ld.book;
  book->fmt_data = keep;
  book->fmt_free = data_free;
  guint16 before = 0;
  if (!ld.biff8) ld.codepage = 1252;
  while (!err && next_rec(&ld, &pos, &type, &d, &len) && type != R_EOF) {
    switch (type) {
    case R_FILEPASS: err = _("Файл защищён паролем"); break;
    case R_CODEPAGE: if (len >= 2) ld.codepage = u16(d); break;
    case R_DATEMODE: if (len >= 2) book->date1904 = u16(d) != 0; break;
    case R_WINDOW1: if (len >= 12) active_tab = u16(d + 10); break;
    case R_FONT: parse_font(&ld, d, len); break;
    case R_XF: parse_xf(&ld, d, len); break;
    case R_FORMAT:
      if (len >= 3) {
        guint used;
        char *code = ld.biff8 ? xls_rec_string(&ld, d + 2, len - 2, TRUE, &used)
                              : xls_rec_string(&ld, d + 2, len - 2, FALSE, &used);
        g_hash_table_insert(ld.formats, GUINT_TO_POINTER(u16(d)), (gpointer)sh_intern(book, code));
        g_free(code);
      }
      break;
    case R_PALETTE:
      if (len >= 2) {
        guint n = MIN(u16(d), 56u);
        for (guint i = 0; i < n && 2 + i * 4 + 3 <= len; i++) {
          const guint8 *c = d + 2 + i * 4;
          ld.palette[8 + i] = (c[0] << 16) | (c[1] << 8) | c[2];
        }
      }
      break;
    case R_BOUNDSHEET:
      if (len >= 7) {
        XSheet xs = {u32(d), d[4] & 3, d[5], NULL, -1};
        guint used;
        xs.name = xls_rec_string(&ld, d + 6, len - 6, FALSE, &used);
        g_array_append_val(ld.bsheets, xs);
      }
      break;
    case R_SUPBOOK: {
      XSup x = {len == 4 && u16(d + 2) == 0x0401 ? SUP_INTERNAL : len == 4 && u16(d + 2) == 0x3A01 ? SUP_ADDIN : SUP_OTHER, g_ptr_array_new_with_free_func(g_free)};
      g_array_append_val(ld.sups, x);
      break;
    }
    case R_EXTERNNAME:
      if (ld.biff8 && ld.sups->len) {
        guint used;
        char *n = len > 7 ? xls_rec_string(&ld, d + 6, len - 6, FALSE, &used) : g_strdup("");
        for (const char *const pre[] = {"_xlfn.", "_xlws.", NULL}, *const *k = pre; *k; k++)
          if (!g_ascii_strncasecmp(n, *k, 6)) memmove(n, n + 6, strlen(n + 6) + 1);
        g_ptr_array_add(g_array_index(ld.sups, XSup, ld.sups->len - 1).names, n);
      }
      break;
    case R_CONTINUE:
      if (before == R_MSODRAWINGGROUP && ld.dgg) g_byte_array_append(ld.dgg, d, len);
      if (before != R_EXTERNSHEET) break; __attribute__((fallthrough));
    case R_EXTERNSHEET:
      if (ld.biff8)
        for (guint i = type == R_EXTERNSHEET ? 2 : 0; i + 6 <= len; i += 6) {
          XTi t = {u16(d + i), u16(d + i + 2), u16(d + i + 4)};
          g_array_append_val(ld.xti, t);
        }
      break;
    case R_NAME:
      if (ld.biff8 && len >= 15) {
        XName n = {NULL, u16(d + 8) ? u16(d + 8) - 1 : -1, u16(d), NULL, u16(d + 4), 0};
        guint cch = d[3], high = d[14] & 1, at = 15 + cch * (high ? 2 : 1);
        if (at > len) { n.name = g_strdup(""); n.cce = 0; g_array_append_val(ld.names, n); break; }
        if ((n.flags & 0x20) && cch == 1) {
          static const char *const std[] = {"Consolidate_Area", "Auto_Open", "Auto_Close", "Extract", "Database", "Criteria", "Print_Area",
            "Print_Titles", "Recorder", "Data_Form", "Auto_Activate", "Auto_Deactivate", "Sheet_Title", "_FilterDatabase"};
          guint code = d[15];
          n.name = code < G_N_ELEMENTS(std) ? g_strconcat("_xlnm.", std[code], NULL) : g_strdup("");
        } else n.name = xls_chars(&ld, d + 15, cch, high);
        n.f = d + at;
        n.avail = len - at;
        g_array_append_val(ld.names, n);
      }
      break;
    case R_MSODRAWINGGROUP:
      if (!ld.dgg) ld.dgg = g_byte_array_new();
      g_byte_array_append(ld.dgg, d, len);
      break;
    case R_PROTECT: case R_PASSWORD: case 0x0019: keep_rec(&keep->protect, type, d, len); break;
    case R_SST: {
      GArray *segs = g_array_new(FALSE, FALSE, sizeof(Seg));
      Seg s = {d, len};
      g_array_append_val(segs, s);
      guint16 nt;
      while (peek_type(&ld, pos, &nt) && nt == R_CONTINUE && next_rec(&ld, &pos, &type, &d, &len)) {
        Seg c = {d, len};
        g_array_append_val(segs, c);
      }
      parse_sst(&ld, segs);
      g_array_free(segs, TRUE);
      break;
    }
    default: break;
    }
    if (type != R_CONTINUE) before = type;
  }
  if (!err) {
    xls_dgg_in(&ld);
    for (guint i = 0; i < ld.bsheets->len; i++) {
      XSheet *xs = &g_array_index(ld.bsheets, XSheet, i);
      if (xs->type != 0) { keep->loss |= xs->type == 2 ? XLS_L_CHARTSHEETS : XLS_L_MACROS; continue; }
      ShSheet *sh = sh_book_add_sheet(book, xs->name);
      sh->hidden = xs->hidden != 0;
      xs->sheet = book->sheets->len - 1;
      if ((int)i == active_tab) book->active = xs->sheet;
    }
    xls_names_in(&ld);
    for (guint i = 0; i < ld.bsheets->len; i++) {
      XSheet *xs = &g_array_index(ld.bsheets, XSheet, i);
      if (xs->sheet >= 0) parse_sheet(&ld, xs);
    }
    if (!book->sheets->len) sh_book_add_sheet(book, _("Лист1"));
    ShSheet *act = sh_book_sheet(book, book->active);
    if (!act || act->hidden) book->active = 0;
  }
  ld_free(&ld);
  g_free(buf);
  if (err) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, err);
    sh_book_free(book);
    return NULL;
  }
  return book;
}

void w8(Buf *b, guint8 v) { g_byte_array_append(b, &v, 1); }
void w16(Buf *b, guint16 v) { guint8 x[2] = {v & 0xFF, v >> 8}; g_byte_array_append(b, x, 2); }
void w32(Buf *b, guint32 v) { w16(b, v & 0xFFFF); w16(b, v >> 16); }
void wf64(Buf *b, double d) {
  guint64 v;
  memcpy(&v, &d, 8);
  for (int i = 0; i < 8; i++) w8(b, (v >> (8 * i)) & 0xFF);
}
void set16(Buf *b, guint off, guint16 v) { b->data[off] = v & 0xFF; b->data[off + 1] = v >> 8; }
void set32(Buf *b, guint off, guint32 v) { set16(b, off, v & 0xFFFF); set16(b, off + 2, v >> 16); }

guint rec_begin(Buf *b, guint16 type) { w16(b, type); w16(b, 0); return b->len; }
void rec_end(Buf *b, guint start) { set16(b, start - 2, b->len - start); }

guint16 *xls_to_units(const char *s, guint max, guint *n) {
  glong len = 0;
  gunichar2 *u = g_utf8_to_utf16(s ? s : "", -1, NULL, &len, NULL);
  if (!u) {
    char *v = g_utf8_make_valid(s ? s : "", -1);
    u = g_utf8_to_utf16(v, -1, NULL, &len, NULL);
    g_free(v);
  }
  if (!u) { u = g_new0(gunichar2, 1); len = 0; }
  if ((guint)len > max) {
    len = max;
    if (len && u[len - 1] >= 0xD800 && u[len - 1] <= 0xDBFF) len--;
  }
  *n = len;
  return (guint16 *)u;
}

void wstr(Buf *b, const char *s, gboolean len16, guint max) {
  guint n;
  guint16 *u = xls_to_units(s, max, &n);
  if (len16) w16(b, n); else w8(b, n);
  w8(b, 1);
  for (guint i = 0; i < n; i++) w16(b, u[i]);
  g_free(u);
}

static void rec_simple16(Buf *b, guint16 type, guint16 v) {
  guint s = rec_begin(b, type);
  w16(b, v);
  rec_end(b, s);
}

static void write_bof(Buf *b, guint16 dt) {
  guint s = rec_begin(b, R_BOF);
  w16(b, 0x0600); w16(b, dt); w16(b, 0x0DBB); w16(b, 0x07CC); w32(b, 0x41); w32(b, 0x06);
  rec_end(b, s);
}

static void write_eof(Buf *b) { rec_begin(b, R_EOF); }

static int pal_exact(Pal *p, guint32 rgb) {
  for (int i = 0; i < 56; i++) if (p->pal[i] == rgb && p->claimed[i]) return i;
  return -1;
}

static void pal_build(Pal *p, GHashTable *colors) {
  memcpy(p->pal, default_palette, sizeof p->pal);
  memset(p->claimed, 0, sizeof p->claimed);
  GPtrArray *rest = g_ptr_array_new();
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, colors);
  while (g_hash_table_iter_next(&it, &k, NULL)) {
    guint32 rgb = GPOINTER_TO_UINT(k) & 0xFFFFFF;
    gboolean found = FALSE;
    for (int i = 0; i < 56 && !found; i++)
      if (default_palette[i] == rgb) { p->claimed[i] = TRUE; found = TRUE; }
    if (!found) g_ptr_array_add(rest, k);
  }
  int slot = 55;
  for (guint i = 0; i < rest->len; i++) {
    while (slot >= 0 && p->claimed[slot]) slot--;
    if (slot < 0) break;
    p->pal[slot] = GPOINTER_TO_UINT(rest->pdata[i]) & 0xFFFFFF;
    p->claimed[slot] = TRUE;
  }
  g_ptr_array_free(rest, TRUE);
}

guint16 xls_pal(Wr *w, guint32 rgb) {
  Pal *p = &w->pal;
  rgb &= 0xFFFFFF;
  int i = pal_exact(p, rgb);
  if (i >= 0) return 8 + i;
  int best = 0;
  long bd = G_MAXLONG;
  for (int j = 0; j < 56; j++) {
    long dr = (long)((p->pal[j] >> 16) & 0xFF) - ((rgb >> 16) & 0xFF);
    long dg = (long)((p->pal[j] >> 8) & 0xFF) - ((rgb >> 8) & 0xFF);
    long db = (long)(p->pal[j] & 0xFF) - (rgb & 0xFF);
    long dist = dr * dr * 3 + dg * dg * 4 + db * db * 2;
    if (dist < bd) { bd = dist; best = j; }
  }
  return 8 + best;
}

static void font_payload(Buf *b, const char *name, float size, gboolean bold, gboolean italic,
                         gboolean ul, gboolean strike, int script, guint16 icv) {
  w16(b, (guint16)CLAMP(lroundf(size * 20), 20, 8180));
  w16(b, (bold ? 0x01 : 0) | (italic ? 0x02 : 0) | (strike ? 0x08 : 0));
  w16(b, icv);
  w16(b, bold ? 700 : 400);
  w16(b, script > 0 ? 1 : script < 0 ? 2 : 0);
  w8(b, ul ? 1 : 0);
  w8(b, 0);
  w8(b, 1);
  w8(b, 0);
  wstr(b, name, FALSE, 255);
}

guint16 xls_font(Wr *w, const ShStyle *st, const ShRun *run) {
  if (run && run->plain) run = NULL;
  const char *name = run && run->font ? run->font : st->font ? st->font : w->book->def_font ? w->book->def_font : "Arial";
  float size = run && run->size > 0 ? run->size : st->size > 0 ? st->size : w->book->def_size > 0 ? w->book->def_size : 10;
  guint32 color = run ? run->color : st->color;
  gboolean bold = run ? run->bold : st->bold, italic = run ? run->italic : st->italic, ul = (run ? run->underline : st->underline) != 0,
           strike = run ? run->strike : st->strike;
  int script = run ? run->script : 0;
  guint16 icv = color ? xls_pal(w, color) : 0x7FFF;
  char num[32], *key = g_strdup_printf("%s|%s|%d%d%d%d%d|%u", name, g_ascii_formatd(num, sizeof num, "%.2f", size), bold, italic, ul, strike, script, icv);
  gpointer v;
  if (g_hash_table_lookup_extended(w->font_ix, key, NULL, &v)) { g_free(key); return GPOINTER_TO_UINT(v); }
  if (w->font_recs->len >= 500) { g_free(key); return 0; }
  Buf *b = g_byte_array_new();
  font_payload(b, name, size, bold, italic, ul, strike, script, icv);
  g_ptr_array_add(w->font_recs, b);
  guint16 ix = 4 + w->font_recs->len;
  g_hash_table_insert(w->font_ix, key, GUINT_TO_POINTER(ix));
  return ix;
}

static guint16 wr_fmt(Wr *w, const char *code) {
  if (!code || !*code || !g_ascii_strcasecmp(code, "General")) return 0;
  static const guint8 fixed_ids[] = {1, 2, 3, 4, 9, 10, 11, 12, 13, 37, 38, 39, 40, 48, 49};
  for (guint k = 0; k < G_N_ELEMENTS(fixed_ids); k++) {
    int id = fixed_ids[k];
    const char *b = sh_builtin_numfmt(id);
    if (b && !strcmp(b, code)) return id;
  }
  const XlsData *data = w->book->format == SH_FMT_XLS ? w->book->fmt_data : NULL;
  for (guint k = 0; data && k < G_N_ELEMENTS(data->sys_fmt); k++)
    if (data->sys_fmt[k] && !strcmp(data->sys_fmt[k], code)) return k;
  gpointer v;
  if (g_hash_table_lookup_extended(w->fmt_ix, code, NULL, &v)) return GPOINTER_TO_UINT(v);
  guint16 id = 164 + w->fmt_codes->len;
  g_ptr_array_add(w->fmt_codes, (gpointer)code);
  g_hash_table_insert(w->fmt_ix, (gpointer)code, GUINT_TO_POINTER(id));
  return id;
}

guint8 xls_border_out(guint8 b) {
  switch (b) {
  case SH_B_THIN: return 1; case SH_B_MEDIUM: return 2; case SH_B_DASHED: return 3; case SH_B_DOTTED: return 4;
  case SH_B_THICK: return 5; case SH_B_DOUBLE: return 6; case SH_B_HAIR: return 7; default: return 0;
  }
}

static void xf_payload(Wr *w, Buf *b, const ShStyle *st) {
  w16(b, xls_font(w, st, NULL));
  w16(b, wr_fmt(w, st->numfmt));
  w16(b, 0x0001);
  guint8 va = st->valign == SH_VA_TOP ? 0 : st->valign == SH_VA_CENTER ? 1 : 2;
  w8(b, (st->halign & 7) | (st->wrap ? 0x08 : 0) | (va << 4));
  w8(b, (st->rotation >= 0 && st->rotation <= 180) || st->rotation == 255 ? st->rotation : 0);
  w8(b, MIN(st->indent, 15));
  w8(b, 0xFC);
  guint16 bi[4];
  for (int i = 0; i < 4; i++)
    bi[i] = st->border[i] ? (st->bcolor[i] ? xls_pal(w, st->bcolor[i]) : 64) : 0;
  guint32 b1 = xls_border_out(st->border[SH_SIDE_L]) | (xls_border_out(st->border[SH_SIDE_R]) << 4) |
               (xls_border_out(st->border[SH_SIDE_T]) << 8) | (xls_border_out(st->border[SH_SIDE_B]) << 12) |
               ((guint32)bi[SH_SIDE_L] << 16) | ((guint32)bi[SH_SIDE_R] << 23);
  guint32 fls = st->fill ? 1 : 0;
  guint32 b2 = bi[SH_SIDE_T] | (bi[SH_SIDE_B] << 7) | (fls << 26);
  w32(b, b1);
  w32(b, b2);
  guint16 fore = st->fill ? xls_pal(w, st->fill) : 64;
  w16(b, fore | (65 << 7));
}

static guint16 wr_xf(Wr *w, guint32 style) {
  if (style == 0 || style >= w->book->styles->len) return 15;
  if (w->style_xf[style]) return w->style_xf[style];
  if (w->xf_recs->len >= 4000) return 15;
  Buf *b = g_byte_array_new();
  xf_payload(w, b, sh_book_get_style(w->book, style));
  g_ptr_array_add(w->xf_recs, b);
  w->style_xf[style] = 15 + w->xf_recs->len;
  return w->style_xf[style];
}

static guint32 wr_sst(Wr *w, const char *s, guint32 style) {
  const ShRich *rich = sh_rich(w->book, s);
  guint16 font = rich ? xls_font(w, sh_book_get_style(w->book, style), NULL) : 0;
  char *key = rich ? g_strdup_printf("\001%p|%u", (gconstpointer)s, font) : NULL;
  w->sst_total++;
  gpointer v;
  if (g_hash_table_lookup_extended(w->sst_ix, key ? key : s, NULL, &v)) { g_free(key); return GPOINTER_TO_UINT(v); }
  guint32 ix = w->sst->len;
  g_ptr_array_add(w->sst, (gpointer)s);
  g_array_append_val(w->sst_style, style);
  g_hash_table_insert(w->sst_ix, key ? key : g_strdup(s), GUINT_TO_POINTER(ix));
  return ix;
}

static void add_color(GHashTable *colors, guint32 c) { if (c) g_hash_table_add(colors, GUINT_TO_POINTER(c & 0xFFFFFF)); }

static void collect_colors(ShBook *book, GHashTable *colors) {
  for (guint i = 1; i < book->styles->len; i++) {
    const ShStyle *st = sh_book_get_style(book, i);
    add_color(colors, st->color);
    add_color(colors, st->fill);
    for (int k = 0; k < 4; k++) if (st->border[k]) add_color(colors, st->bcolor[k]);
  }
  for (guint i = 0; i < book->sheets->len; i++) {
    const ShSheet *sh = book->sheets->pdata[i];
    add_color(colors, sh->tab_color);
    for (guint k = 0; k < sh->x->conds->len; k++) {
      const ShDxf *d = &((ShCond *)sh->x->conds->pdata[k])->dxf;
      if (d->mask & SH_DX_COLOR) add_color(colors, d->color);
      if (d->mask & SH_DX_FILL) add_color(colors, d->fill);
      for (int z = 0; z < 4 && (d->mask & SH_DX_BORDER); z++) add_color(colors, d->bcolor[z]);
    }
  }
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, book->rich);
  while (g_hash_table_iter_next(&it, NULL, &v))
    for (guint i = 0; i < ((ShRich *)v)->n; i++) if (!((ShRich *)v)->runs[i].plain) add_color(colors, ((ShRich *)v)->runs[i].color);
}

static void write_sst(Wr *w, Buf *b, Buf *extsst) {
  guint n = w->sst->len;
  guint dsst = MAX(8u, (n + 127) / 128);
  guint rec = rec_begin(b, R_SST);
  w32(b, w->sst_total);
  w32(b, n);
  guint ext = rec_begin(extsst, R_EXTSST);
  w16(extsst, dsst);
  for (guint i = 0; i < n; i++) {
    guint cnt;
    const char *str = w->sst->pdata[i];
    guint16 *u = xls_to_units(str, 32767, &cnt);
    const ShRich *rich = sh_rich(w->book, str);
    GArray *runs = NULL;
    if (rich && rich->n) {
      const ShStyle *st = sh_book_get_style(w->book, g_array_index(w->sst_style, guint32, i));
      const char *p = str;
      guint unit = 0, len = strlen(str);
      runs = g_array_new(FALSE, FALSE, sizeof(guint16));
      for (guint q = 0; q < rich->n; q++) {
        const ShRun *x = &rich->runs[q];
        for (; p < str + MIN(x->start, len); p = g_utf8_next_char(p)) unit += g_utf8_get_char(p) > 0xFFFF ? 2 : 1;
        guint16 at = MIN(unit, 0xFFFF), f = xls_font(w, st, x);
        if (at >= cnt) break;
        if (!q && x->plain) continue;
        g_array_append_val(runs, at);
        g_array_append_val(runs, f);
      }
      if (!runs->len) { g_array_free(runs, TRUE); runs = NULL; }
    }
    guint head = runs ? 5 : 3;
    gboolean high = FALSE;
    for (guint k = 0; k < cnt && !high; k++) high = u[k] > 0xFF;
    guint csz = high ? 2 : 1;
    if (b->len - rec + head + (cnt ? csz : 0) > XLS_REC) { rec_end(b, rec); rec = rec_begin(b, R_CONTINUE); }
    if (i % dsst == 0) {
      w32(extsst, b->len);
      w16(extsst, b->len - rec + 4);
      w16(extsst, 0);
    }
    w16(b, cnt);
    w8(b, (high ? 1 : 0) | (runs ? 8 : 0));
    if (runs) w16(b, runs->len / 2);
    guint k = 0;
    while (k < cnt) {
      guint room = (XLS_REC - (b->len - rec)) / csz;
      if (room == 0) {
        rec_end(b, rec);
        rec = rec_begin(b, R_CONTINUE);
        w8(b, high ? 1 : 0);
        continue;
      }
      guint take = MIN(room, cnt - k);
      if (take < cnt - k && take > 1 && u[k + take - 1] >= 0xD800 && u[k + take - 1] <= 0xDBFF) take--;
      for (guint j = 0; j < take; j++) { if (high) w16(b, u[k + j]); else w8(b, (guint8)u[k + j]); }
      k += take;
      if (k < cnt) {
        rec_end(b, rec);
        rec = rec_begin(b, R_CONTINUE);
        w8(b, high ? 1 : 0);
      }
    }
    for (guint q = 0; runs && q < runs->len; q += 2) {
      if (b->len - rec + 4 > XLS_REC) { rec_end(b, rec); rec = rec_begin(b, R_CONTINUE); }
      w16(b, g_array_index(runs, guint16, q));
      w16(b, g_array_index(runs, guint16, q + 1));
    }
    if (runs) g_array_free(runs, TRUE);
    g_free(u);
  }
  rec_end(b, rec);
  rec_end(extsst, ext);
}

static void put_kept(Buf *b, const GByteArray *k, const guint16 *types, guint n) {
  for (guint t = 0; t < n; t++)
    for (guint i = 0; k && i + 4 <= k->len; i += 4 + u16(k->data + i + 2))
      if (u16(k->data + i) == types[t]) g_byte_array_append(b, k->data + i, 4 + u16(k->data + i + 2));
}

static void put_or(Buf *b, const GByteArray *kept, guint16 type, const void *data, guint n) {
  guint before = b->len;
  put_kept(b, kept, &type, 1);
  if (b->len != before) return;
  guint s = rec_begin(b, type);
  if (n) g_byte_array_append(b, data, n);
  rec_end(b, s);
}

static void cached(Buf *b, const ShCell *cell) {
  guint8 v[6] = {3};
  if (cell && cell->type == SH_NUM && isfinite(cell->v.num)) { wf64(b, cell->v.num); return; }
  if (cell && cell->type == SH_STR) v[0] = *cell->v.str ? 0 : 3;
  else if (cell && cell->type == SH_BOOL) { v[0] = 1; v[2] = cell->v.num != 0; }
  else if (cell && cell->type == SH_ERR) { int code = xls_error_code(cell->v.str); v[0] = 2; v[2] = code < 0 ? 0x0F : code; }
  g_byte_array_append(b, v, 6);
  w16(b, 0xFFFF);
}

static void write_formula(Wr *w, Buf *b, int r, int c, guint16 xf, const ShCell *cell, const Buf *f, guint cce, const ShRange *array) {
  guint s = rec_begin(b, R_FORMULA);
  w16(b, r); w16(b, c); w16(b, xf);
  cached(b, cell);
  w16(b, 0x0002);
  w32(b, 0);
  if (array) { w16(b, 5); w8(b, 1); w16(b, array->r1); w16(b, array->c1); }
  else { w16(b, cce); g_byte_array_append(b, f->data, f->len); }
  rec_end(b, s);
  if (array && f) {
    s = rec_begin(b, R_ARRAY);
    w16(b, array->r1); w16(b, array->r2); w8(b, array->c1); w8(b, array->c2);
    w16(b, 0x0002); w32(b, 0); w16(b, cce);
    g_byte_array_append(b, f->data, f->len);
    rec_end(b, s);
  }
  if (cell && cell->type == SH_STR && *cell->v.str) {
    s = rec_begin(b, R_STRING);
    wstr(b, cell->v.str, TRUE, 4000);
    rec_end(b, s);
  }
}

static void write_value(Wr *w, Buf *b, int r, const ShCell *cell) {
  guint16 xf = wr_xf(w, cell->style);
  static const guint16 types[] = {R_BLANK, R_NUMBER, R_LABELSST, R_BOOLERR, R_BOOLERR};
  ShType t = cell->type;
  if (t == SH_NUM && !isfinite(cell->v.num)) t = SH_EMPTY;
  guint s = rec_begin(b, types[t]);
  w16(b, r); w16(b, cell->col); w16(b, xf);
  switch (t) {
  case SH_NUM: wf64(b, cell->v.num); break;
  case SH_STR: w32(b, wr_sst(w, cell->v.str, cell->style)); break;
  case SH_BOOL: w8(b, cell->v.num != 0); w8(b, 0); break;
  case SH_ERR: { int code = xls_error_code(cell->v.str); w8(b, code < 0 ? 0x0F : code); w8(b, 1); break; }
  default: break;
  }
  rec_end(b, s);
}

typedef struct { ShRange ref; Buf *f; guint cce; } WArr;

static void write_sheet(Wr *w, Buf *b, ShSheet *sh, int index) {
  static const guint16 breaks[] = {R_HBREAKS, R_VBREAKS};
  static const guint16 margins[] = {R_LEFTMARGIN, R_RIGHTMARGIN, R_TOPMARGIN, R_BOTTOMMARGIN};
  static const guint16 prot[] = {R_PROTECT, R_SCENPROTECT, R_OBJPROTECT, R_PASSWORD};
  const XlsData *data = w->book->format == SH_FMT_XLS ? w->book->fmt_data : NULL;
  const XlsKeep *kept = data ? g_hash_table_lookup(data->sheets, sh) : NULL;
  gboolean active = index == w->book->active;
  write_bof(b, 0x0010);
  int nr, nc;
  sh_sheet_used(sh, &nr, &nc);
  nr = MIN(nr, XLS_ROWS);
  nc = MIN(nc, XLS_COLS);
  guint s, nrows = MIN(sh->rows->len, (guint)XLS_ROWS), rlev = 0, clev = 0;
  const GByteArray *setup = kept ? kept->setup : NULL;
  static const guint8 one[2] = {1, 0}, zero[2] = {0, 0}, hundred[2] = {100, 0}, delta[8] = {0xFC, 0xA9, 0xF1, 0xD2, 0x4D, 0x62, 0x50, 0x3F};
  put_or(b, setup, R_CALCMODE, one, 2);
  put_or(b, setup, R_CALCCOUNT, hundred, 2);
  put_or(b, setup, R_REFMODE, one, 2);
  put_or(b, setup, R_ITERATION, zero, 2);
  put_or(b, setup, R_DELTA, delta, 8);
  put_or(b, setup, R_SAVERECALC, one, 2);
  put_or(b, setup, R_PRINTHEADERS, zero, 2);
  gboolean own = sh->paper.changed || !setup;
  if (own) rec_simple16(b, R_PRINTGRID, sh->paper.grid);
  else put_or(b, setup, R_PRINTGRID, zero, 2);
  put_or(b, setup, R_GRIDSET, one, 2);
  for (guint r = 0; r < nrows; r++) rlev = MAX(rlev, g_array_index(sh->rows, ShRow, r).outline & 7u);
  for (guint c = 0; c < MIN(sh->cols->len, 256u); c++) clev = MAX(clev, g_array_index(sh->cols, ShCol, c).outline & 7u);
  s = rec_begin(b, R_GUTS);
  w16(b, rlev ? 17 + 12 * rlev : 0); w16(b, clev ? 17 + 12 * clev : 0); w16(b, rlev ? rlev + 1 : 0); w16(b, clev ? clev + 1 : 0);
  rec_end(b, s);
  s = rec_begin(b, R_DEFAULTROWHEIGHT);
  w16(b, 0);
  w16(b, (guint16)CLAMP(lroundf(sh->def_row_h * 15), 20, 8190));
  rec_end(b, s);
  guint16 wsb = kept && kept->has_wsbool ? kept->wsbool : 0x04C1;
  if (own) wsb = (wsb & ~0x100) | (sh->paper.fit ? 0x100 : 0);
  rec_simple16(b, R_WSBOOL, wsb);
  if (kept) {
    gboolean moved = FALSE;
    for (guint i = 0; i < w->book->ops->len; i++) moved |= g_array_index(w->book->ops, ShShift, i).sheet == sh;
    if (!moved) put_kept(b, kept->setup, breaks, G_N_ELEMENTS(breaks));
  }
  static const guint8 page[34] = {0, 0, 100, 0, 1, 0, 1, 0, 1, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xE0, 0x3F, 0, 0, 0, 0, 0, 0, 0xE0, 0x3F, 1, 0};
  put_or(b, setup, R_HEADER, NULL, 0);
  put_or(b, setup, R_FOOTER, NULL, 0);
  const ShPaper *pp = &sh->paper;
  if (own) {
    rec_simple16(b, R_HCENTER, pp->hcenter);
    rec_simple16(b, R_VCENTER, pp->vcenter);
    double m[6];
    if (pp->has_margins) memcpy(m, pp->margin, sizeof m); else sh_paper_margins(0, m);
    for (int i = 0; i < 4; i++) { s = rec_begin(b, margins[i]); wf64(b, m[i]); rec_end(b, s); }
    s = rec_begin(b, R_SETUP);
    w16(b, pp->size > 0 ? pp->size : 0);
    w16(b, (guint16)CLAMP(lround((pp->scale > 0 ? pp->scale : 1) * 100), 10, 400));
    w16(b, 1);
    w16(b, pp->fit ? pp->fit_w : 1); w16(b, pp->fit ? pp->fit_h : 1);
    w16(b, (pp->orient != SH_ORIENT_LANDSCAPE ? 2 : 0) | (pp->size > 0 || pp->orient ? 0 : 4));
    w16(b, 600); w16(b, 600);
    wf64(b, m[SH_M_HEADER] > 0 ? m[SH_M_HEADER] : 0.3); wf64(b, m[SH_M_FOOTER] > 0 ? m[SH_M_FOOTER] : 0.3);
    w16(b, 1);
    rec_end(b, s);
  } else {
    put_or(b, setup, R_HCENTER, zero, 2);
    put_or(b, setup, R_VCENTER, zero, 2);
    put_kept(b, setup, margins, G_N_ELEMENTS(margins));
    put_or(b, setup, R_SETUP, page, sizeof page);
  }
  if (kept) put_kept(b, kept->protect, prot, G_N_ELEMENTS(prot));
  rec_simple16(b, R_DEFCOLWIDTH, (guint16)MAX(1, lroundf((sh->def_col_w - 8) / 7)));
  for (guint c = 0; c < MIN(sh->cols->len, 256u); c++) {
    ShCol *col = &g_array_index(sh->cols, ShCol, c);
    if (col->width <= 0 && !col->hidden && !col->style && !col->outline) continue;
    float px = col->width > 0 ? col->width : sh->def_col_w;
    s = rec_begin(b, R_COLINFO);
    w16(b, c); w16(b, c);
    w16(b, (guint16)CLAMP(lroundf(px * 256 / 7), 0, 65535));
    w16(b, wr_xf(w, col->style));
    w16(b, (col->hidden ? 1 : 0) | ((col->outline & 7) << 8) | (col->outline & 0x80 ? 0x1000 : 0));
    w16(b, 0);
    rec_end(b, s);
  }
  xls_filter_out(w, b, sh);
  s = rec_begin(b, R_DIMENSIONS);
  w32(b, 0); w32(b, nr); w16(b, 0); w16(b, nc); w16(b, 0);
  rec_end(b, s);

  GArray *arrays = g_array_new(FALSE, FALSE, sizeof(WArr));
  for (guint r = 0; r < MIN(sh->rows->len, (guint)XLS_ROWS); r++) {
    ShRow *row = &g_array_index(sh->rows, ShRow, r);
    for (guint i = 0; i < row->n && row->cells[i].col < XLS_COLS; i++) {
      if (!(row->cells[i].flags & SH_CELL_ARRAY) || !(row->cells[i].flags & SH_CELL_FORMULA)) continue;
      const ShRange *ref = sh_array_ref(sh, r, row->cells[i].col);
      const char *f = sh_formula(sh, r, row->cells[i].col);
      if (!ref || !f || ref->r2 >= XLS_ROWS || ref->c2 >= XLS_COLS || (gint64)(ref->r2 - ref->r1 + 1) * (ref->c2 - ref->c1 + 1) > 1000000) continue;
      gboolean clash = FALSE;
      for (guint k = 0; k < arrays->len && !clash; k++) {
        const ShRange *o = &g_array_index(arrays, WArr, k).ref;
        clash = ref->r1 <= o->r2 && ref->r2 >= o->r1 && ref->c1 <= o->c2 && ref->c2 >= o->c1;
      }
      WArr a = {*ref, NULL, 0};
      if (!clash && (a.f = xls_encode(w, index, f, XF_ARRAY, ref->r1, ref->c1, &a.cce))) {
        g_array_append_val(arrays, a);
        nrows = MAX(nrows, (guint)ref->r2 + 1);
      }
    }
  }

  guint live = 0;
  for (guint blk = 0; blk < nrows; blk += 32) {
    guint end = MIN(blk + 32, nrows);
    for (guint r = blk; r < end; r++) {
      ShRow *row = r < sh->rows->len ? &g_array_index(sh->rows, ShRow, r) : NULL;
      if (!row || (!row->n && row->height <= 0 && !row->hidden && !row->outline && !row->style)) continue;
      int c1 = 0, c2 = 0;
      if (row->n) { c1 = MIN(row->cells[0].col, 255); c2 = MIN(row->cells[row->n - 1].col + 1, 256); }
      float h = row->height > 0 ? row->height : row->auto_h > 0 ? row->auto_h : 0;
      s = rec_begin(b, R_ROW);
      w16(b, r); w16(b, c1); w16(b, c2);
      w16(b, (guint16)CLAMP(lroundf((h > 0 ? h : sh->def_row_h) * 15), 2, 8190) | (h > 0 ? 0 : 0x8000));
      w16(b, 0); w16(b, 0);
      w16(b, 0x0100 | (row->outline & 7) | (row->outline & 0x80 ? 0x10 : 0) | (row->hidden ? 0x20 : 0) | (row->custom ? 0x40 : 0) | (row->style ? 0x80 : 0));
      w16(b, wr_xf(w, row->style));
      rec_end(b, s);
    }
    for (guint r = blk; r < end; r++) {
      ShRow *row = r < sh->rows->len ? &g_array_index(sh->rows, ShRow, r) : NULL;
      while (live < arrays->len && g_array_index(arrays, WArr, live).ref.r2 < (int)r) live++;
      guint i = 0;
      int c = 0;
      while (c < XLS_COLS) {
        const ShCell *cell = row && i < row->n ? &row->cells[i] : NULL;
        int next = cell ? cell->col : XLS_COLS;
        const WArr *in = NULL;
        for (guint k = live; k < arrays->len && g_array_index(arrays, WArr, k).ref.r1 <= (int)r; k++) {
          const WArr *a = &g_array_index(arrays, WArr, k);
          if (a->ref.r2 < (int)r || a->ref.c2 < c || MAX(a->ref.c1, c) > next) continue;
          if (!in || MAX(a->ref.c1, c) < MAX(in->ref.c1, c)) in = a;
        }
        int at = in ? MAX(in->ref.c1, c) : next;
        if (at >= XLS_COLS) break;
        if (cell && cell->col == at) i++; else cell = NULL;
        c = at + 1;
        if (in) {
          write_formula(w, b, r, at, wr_xf(w, cell ? cell->style : sh_style_at(sh, r, at)), cell, (int)r == in->ref.r1 && at == in->ref.c1 ? in->f : NULL, in->cce, &in->ref);
          continue;
        }
        const char *f = cell->flags & SH_CELL_FORMULA ? sh_formula(sh, r, at) : NULL;
        guint cce = 0;
        Buf *rgce = f ? xls_encode(w, index, f, XF_CELL, r, at, &cce) : NULL;
        if (rgce) { write_formula(w, b, r, at, wr_xf(w, cell->style), cell, rgce, cce, NULL); g_byte_array_unref(rgce); }
        else {
          if (f) w->loss |= XLS_L_FORMULAS;
          if (cell->type != SH_EMPTY || cell->style || row->style || ((guint)at < sh->cols->len && g_array_index(sh->cols, ShCol, at).style)) write_value(w, b, r, cell);
        }
      }
    }
  }
  for (guint k = 0; k < arrays->len; k++) g_byte_array_unref(g_array_index(arrays, WArr, k).f);
  g_array_free(arrays, TRUE);
  xls_draw_out(w, b, sh, index);

  gboolean frozen = sh->freeze_rows > 0 || sh->freeze_cols > 0;
  s = rec_begin(b, R_WINDOW2);
  guint16 g = 0x0004 | 0x0010 | 0x0020 | 0x0080 | (sh->show_grid ? 0x0002 : 0) | (frozen ? 0x0108 : 0) |
              (active ? 0x0600 : 0);
  w16(b, g); w16(b, 0); w16(b, 0); w32(b, 64); w16(b, 0); w16(b, 0); w32(b, 0);
  rec_end(b, s);
  static const guint16 scl[] = {R_SCL};
  if (kept) put_kept(b, kept->zoom, scl, 1);
  if (frozen) {
    int fr = MIN(sh->freeze_rows, 65535), fc = MIN(sh->freeze_cols, 255);
    s = rec_begin(b, R_PANE);
    w16(b, fc); w16(b, fr); w16(b, fr); w16(b, fc);
    w8(b, fr && fc ? 0 : fr ? 2 : 1); w8(b, 0);
    rec_end(b, s);
  }
  if (sh->sel_r >= 0 && sh->sel_r < XLS_ROWS && sh->sel_c >= 0 && sh->sel_c < XLS_COLS) {
    int pane = !frozen ? 3 : sh->freeze_rows > 0 && sh->freeze_cols > 0 ? 0 : sh->freeze_rows > 0 ? 2 : 1;
    s = rec_begin(b, R_SELECTION);
    w8(b, pane); w16(b, sh->sel_r); w16(b, sh->sel_c); w16(b, 0); w16(b, 1);
    w16(b, sh->sel_r); w16(b, sh->sel_r); w8(b, sh->sel_c); w8(b, sh->sel_c);
    rec_end(b, s);
  }
  if (fabsf((guint16)MAX(1, lroundf((sh->def_col_w - 8) / 7)) * 7 + 8 - sh->def_col_w) > 0.02f) rec_simple16(b, 0x0099, (guint16)CLAMP(lroundf(sh->def_col_w * 256 / 7), 1, 65535));
  guint nm = 0;
  for (guint i = 0; i < sh->merges->len; i++) {
    ShRange *m = &g_array_index(sh->merges, ShRange, i);
    if (m->r1 >= XLS_ROWS || m->c1 >= XLS_COLS) continue;
    if (nm % 1026 == 0) {
      if (nm) rec_end(b, s);
      s = rec_begin(b, R_MERGEDCELLS);
      w16(b, 0);
    }
    w16(b, m->r1); w16(b, MIN(m->r2, XLS_ROWS - 1)); w16(b, m->c1); w16(b, MIN(m->c2, XLS_COLS - 1));
    nm++;
    set16(b, s, (nm - 1) % 1026 + 1);
  }
  if (nm) rec_end(b, s);
  xls_conds_out(w, b, sh, index);
  xls_hlinks_out(b, sh);
  xls_valids_out(w, b, sh, index);
  if (sh->tab_color) {
    s = rec_begin(b, R_SHEETEXT);
    w16(b, R_SHEETEXT); w16(b, 0); w32(b, 0); w32(b, 0);
    w32(b, 20); w32(b, xls_pal(w, sh->tab_color));
    rec_end(b, s);
  }
  write_eof(b);
}

static void wname_free(gpointer p) { WName *n = p; g_free(n->name); g_free(n->formula); if (n->rgce) g_byte_array_unref(n->rgce); g_free(n); }

static void wr_init(Wr *w, ShBook *book) {
  *w = (Wr){.book = book};
  w->font_ix = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  w->font_recs = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
  w->fmt_ix = g_hash_table_new(g_str_hash, g_str_equal);
  w->fmt_codes = g_ptr_array_new();
  w->style_xf = g_new0(guint16, book->styles->len);
  w->xf_recs = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
  w->sst_ix = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  w->sst = g_ptr_array_new();
  w->sst_style = g_array_new(FALSE, FALSE, sizeof(guint32));
  w->names = g_ptr_array_new_with_free_func(wname_free);
  w->xti = g_array_new(FALSE, FALSE, sizeof(XTi));
  w->addins = g_ptr_array_new_with_free_func(g_free);
  w->blips = g_ptr_array_new_with_free_func(xls_blip_free);
  w->blip_ix = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  w->drawings = g_array_new(FALSE, FALSE, sizeof(WDg));
  xls_names_out(w);
}

static void wr_clear(Wr *w) {
  g_hash_table_destroy(w->font_ix);
  g_ptr_array_free(w->font_recs, TRUE);
  g_hash_table_destroy(w->fmt_ix);
  g_ptr_array_free(w->fmt_codes, TRUE);
  g_free(w->style_xf);
  g_ptr_array_free(w->xf_recs, TRUE);
  g_hash_table_destroy(w->sst_ix);
  g_ptr_array_free(w->sst, TRUE);
  g_array_free(w->sst_style, TRUE);
  g_ptr_array_free(w->names, TRUE);
  g_array_free(w->xti, TRUE);
  g_ptr_array_free(w->addins, TRUE);
  g_ptr_array_free(w->blips, TRUE);
  g_hash_table_destroy(w->blip_ix);
  g_array_free(w->drawings, TRUE);
}

static gboolean put_stream(GsfOutfile *ole, const char *name, GBytes *bytes) {
  if (!bytes) return TRUE;
  GsfOutput *o = gsf_outfile_new_child(ole, name, FALSE);
  if (!o) return FALSE;
  gboolean ok = gsf_output_write(o, g_bytes_get_size(bytes), g_bytes_get_data(bytes, NULL));
  ok = gsf_output_close(o) && ok;
  g_object_unref(o);
  return ok;
}

static char *sheet_name(ShBook *book, guint index, GHashTable *used) {
  ShSheet *sh = book->sheets->pdata[index];
  GString *g = g_string_new(NULL);
  guint units = 0;
  char *valid = g_utf8_make_valid(sh->name, -1);
  for (const char *p = valid; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if ((units += c > 0xFFFF ? 2 : 1) > 31) break;
    g_string_append_unichar(g, c < 0x80 && strchr("\\/?*[]:", c) ? '_' : c);
  }
  g_free(valid);
  if (!g->len) g_string_assign(g, "_");
  for (guint n = 2;; n++) {
    char *key = g_utf8_casefold(g->str, -1);
    if (g_hash_table_add(used, key)) break;
    char tail[16];
    int tl = g_snprintf(tail, sizeof tail, "_%u", n);
    while (g_utf8_strlen(g->str, -1) > 31 - tl) g_string_truncate(g, g_utf8_find_prev_char(g->str, g->str + g->len) - g->str);
    g_string_append(g, tail);
  }
  return g_string_free(g, FALSE);
}

gboolean sh_xls_save(ShBook *book, const char *path, GError **error) {
  for (guint i = 0; i < book->sheets->len; i++)
    if (!sh_book_ensure_loaded(book, book->sheets->pdata[i], error)) return FALSE;
  const XlsData *data = book->format == SH_FMT_XLS ? book->fmt_data : NULL;
  Wr w;
  wr_init(&w, book);
  GHashTable *colors = g_hash_table_new(g_direct_hash, g_direct_equal);
  collect_colors(book, colors);
  pal_build(&w.pal, colors);
  g_hash_table_destroy(colors);

  const char *dfont = book->def_font ? book->def_font : "Arial";
  float dsize = book->def_size > 0 ? book->def_size : 10;
  char num[32];
  g_hash_table_insert(w.font_ix, g_strdup_printf("%s|%s|00000|%u", dfont, g_ascii_formatd(num, sizeof num, "%.2f", dsize), 0x7FFF), GUINT_TO_POINTER(0));

  GPtrArray *sheet_bufs = g_ptr_array_new_with_free_func((GDestroyNotify)g_byte_array_unref);
  for (guint i = 0; i < book->sheets->len; i++) {
    Buf *sb = g_byte_array_new();
    write_sheet(&w, sb, book->sheets->pdata[i], i);
    g_ptr_array_add(sheet_bufs, sb);
  }

  Buf *def_xf = g_byte_array_new();
  xf_payload(&w, def_xf, sh_book_get_style(book, 0));

  Buf *sst = g_byte_array_new(), *ext = g_byte_array_new(), *links = g_byte_array_new();
  xls_links_out(&w, links);
  write_sst(&w, sst, ext);

  Buf *g = g_byte_array_new();
  write_bof(g, 0x0005);
  const GByteArray *prot = data ? data->protect : NULL;
  rec_simple16(g, 0x00E1, 0x04B0);
  rec_simple16(g, 0x00C1, 0);
  guint s = rec_begin(g, 0x00E2);
  rec_end(g, s);
  s = rec_begin(g, 0x005C);
  w16(g, 1); w8(g, 0);
  for (int i = 0; i < 109; i++) w8(g, ' ');
  rec_end(g, s);
  rec_simple16(g, R_CODEPAGE, 1200);
  rec_simple16(g, 0x0161, 0);
  s = rec_begin(g, 0x013D);
  for (guint i = 0; i < book->sheets->len; i++) w16(g, i + 1);
  rec_end(g, s);
  rec_simple16(g, 0x009C, 14);
  put_or(g, prot, 0x0019, "\0", 2);
  put_or(g, prot, R_PROTECT, "\0", 2);
  put_or(g, prot, R_PASSWORD, "\0", 2);
  rec_simple16(g, 0x01AF, 0);
  rec_simple16(g, 0x01BC, 0);
  s = rec_begin(g, R_WINDOW1);
  w16(g, 0x0168); w16(g, 0x001E); w16(g, 0x4000); w16(g, 0x2000); w16(g, 0x0038);
  w16(g, MAX(book->active, 0)); w16(g, 0); w16(g, 1); w16(g, 0x0258);
  rec_end(g, s);
  rec_simple16(g, 0x0040, 0);
  rec_simple16(g, 0x008D, 0);
  rec_simple16(g, R_DATEMODE, book->date1904 ? 1 : 0);
  rec_simple16(g, 0x000E, 1);
  rec_simple16(g, 0x01B7, 0);
  rec_simple16(g, 0x00DA, 0);
  for (int i = 0; i < 4; i++) {
    s = rec_begin(g, R_FONT);
    font_payload(g, dfont, dsize, FALSE, FALSE, FALSE, FALSE, 0, 0x7FFF);
    rec_end(g, s);
  }
  for (guint i = 0; i < w.font_recs->len; i++) {
    Buf *f = w.font_recs->pdata[i];
    s = rec_begin(g, R_FONT);
    g_byte_array_append(g, f->data, f->len);
    rec_end(g, s);
  }
  for (guint i = 0; i < w.fmt_codes->len; i++) {
    s = rec_begin(g, R_FORMAT);
    w16(g, 164 + i);
    wstr(g, w.fmt_codes->pdata[i], TRUE, 255);
    rec_end(g, s);
  }
  static const guint8 style_xf[20] = {0, 0, 0, 0, 0xF5, 0xFF, 0x20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xC0, 0x20};
  for (int i = 0; i < 15; i++) {
    s = rec_begin(g, R_XF);
    g_byte_array_append(g, style_xf, 20);
    if (i) g->data[s + 9] = 0xF4;
    rec_end(g, s);
  }
  s = rec_begin(g, R_XF);
  g_byte_array_append(g, def_xf->data, def_xf->len);
  rec_end(g, s);
  for (guint i = 0; i < w.xf_recs->len; i++) {
    Buf *x = w.xf_recs->pdata[i];
    s = rec_begin(g, R_XF);
    g_byte_array_append(g, x->data, x->len);
    rec_end(g, s);
  }
  s = rec_begin(g, R_STYLE);
  w16(g, 0x8000); w8(g, 0); w8(g, 0xFF);
  rec_end(g, s);
  s = rec_begin(g, R_PALETTE);
  w16(g, 56);
  for (int i = 0; i < 56; i++) { w8(g, w.pal.pal[i] >> 16); w8(g, (w.pal.pal[i] >> 8) & 0xFF); w8(g, w.pal.pal[i] & 0xFF); w8(g, 0); }
  rec_end(g, s);
  guint *bs_off = g_new(guint, book->sheets->len);
  GHashTable *used = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    s = rec_begin(g, R_BOUNDSHEET);
    bs_off[i] = g->len;
    w32(g, 0);
    w8(g, sh->hidden ? 1 : 0);
    w8(g, 0);
    char *name = sheet_name(book, i, used);
    wstr(g, name, FALSE, 31);
    g_free(name);
    rec_end(g, s);
  }
  g_hash_table_destroy(used);
  g_byte_array_append(g, links->data, links->len);
  g_byte_array_free(links, TRUE);
  xls_dgg_out(&w, g);
  guint base = g->len;
  for (guint i = 4 + 2; i + 8 <= ext->len; i += 8) set32(ext, i, u32(ext->data + i) + base);
  g_byte_array_append(g, sst->data, sst->len);
  g_byte_array_append(g, ext->data, ext->len);
  g_byte_array_free(sst, TRUE);
  g_byte_array_free(ext, TRUE);
  write_eof(g);

  guint off = g->len;
  for (guint i = 0; i < book->sheets->len; i++) {
    set32(g, bs_off[i], off);
    off += ((Buf *)sheet_bufs->pdata[i])->len;
  }
  g_free(bs_off);

  gboolean ok = FALSE;
  GError *e = NULL;
  gboolean locked = od_safe_password(path) != NULL;
  GsfOutput *out = locked ? gsf_output_memory_new() : gsf_output_stdio_new(path, &e);
  if (out) {
    GsfOutfile *ole = gsf_outfile_msole_new(out);
    GsfOutput *wb = gsf_outfile_new_child(ole, "Workbook", FALSE);
    ok = gsf_output_write(wb, g->len, g->data);
    for (guint i = 0; ok && i < sheet_bufs->len; i++) {
      Buf *sb = sheet_bufs->pdata[i];
      ok = gsf_output_write(wb, sb->len, sb->data);
    }
    if (ok && off < 4096) {
      guint8 *pad = g_new0(guint8, 4096 - off);
      ok = gsf_output_write(wb, 4096 - off, pad);
      g_free(pad);
    }
    ok = gsf_output_close(wb) && ok;
    g_object_unref(wb);
    if (data) ok = put_stream(ole, "\005SummaryInformation", data->summary) && put_stream(ole, "\005DocumentSummaryInformation", data->doc_summary) && ok;
    ok = gsf_output_close(GSF_OUTPUT(ole)) && ok;
    g_object_unref(ole);
    if (!gsf_output_is_closed(out)) ok = gsf_output_close(out) && ok;
    if (!ok && gsf_output_error(out))
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Ошибка записи: %s"), gsf_output_error(out)->message);
    else if (!ok) g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Ошибка записи файла"));
    else if (locked) ok = od_safe_write(path, gsf_output_memory_get_bytes(GSF_OUTPUT_MEMORY(out)), gsf_output_size(out), error);
    else od_safe_written(path);
    g_object_unref(out);
  } else {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Нельзя записать файл: %s"), e ? e->message : path);
    g_clear_error(&e);
  }

  g_byte_array_free(g, TRUE);
  g_ptr_array_free(sheet_bufs, TRUE);
  g_byte_array_free(def_xf, TRUE);
  wr_clear(&w);
  return ok;
}

static const struct { guint bit; const char *what; } loss_names[] = {
  {XLS_L_MACROS, N_("макросы")}, {XLS_L_CHARTS, N_("диаграммы")}, {XLS_L_CHARTSHEETS, N_("листы-диаграммы")}, {XLS_L_PIVOT, N_("сводные таблицы")},
  {XLS_L_CONTROLS, N_("элементы управления")}, {XLS_L_OLE, N_("вложенные объекты")}, {XLS_L_SHAPES, N_("часть фигур")},
  {XLS_L_IMAGES, N_("часть изображений")}, {XLS_L_FORMULAS, N_("часть формул (останутся значения)")}, {XLS_L_EXTERN, N_("ссылки на другие файлы")},
  {XLS_L_CF12, N_("шкалы и значки условного форматирования")}, {XLS_L_FILTER, N_("часть условий фильтра")}, {XLS_L_VALIDS, N_("часть проверок данных")}, {XLS_L_TABLES, N_("оформление таблиц")},
 
  {XLS_L_SIZE, N_("строки после 65536-й и столбцы после IV")}, {XLS_L_SCENARIOS, N_("сценарии")}, {XLS_L_QUERIES, N_("внешние запросы")},
  {XLS_L_VIEWS, N_("представления листов")}, {XLS_L_SIGNATURE, N_("цифровая подпись")},
};

gboolean sh_xls_lossy(ShBook *book, const char **what) {
  const XlsData *data = book->format == SH_FMT_XLS ? book->fmt_data : NULL;
  guint loss = data ? data->loss : 0;
  gboolean pictures = FALSE;
  Wr w;
  wr_init(&w, book);
  Buf *sink = g_byte_array_new();
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    if (!sh_book_ensure_loaded(book, sh, NULL)) continue;
    int nr, nc;
    sh_sheet_used(sh, &nr, &nc);
    if (nr > XLS_ROWS || nc > XLS_COLS) w.loss |= XLS_L_SIZE;
    if (sh->x->tables->len) w.loss |= XLS_L_TABLES;
    for (guint k = 0; k < sh->x->objects->len; k++) pictures |= ((ShObject *)sh->x->objects->pdata[k])->kind == SH_OBJ_CHART;
    xls_filter_out(&w, sink, sh);
    xls_conds_out(&w, sink, sh, i);
    xls_valids_out(&w, sink, sh, i);
    GHashTableIter it;
    gpointer k, f;
    g_hash_table_iter_init(&it, sh->formulas);
    while (!(w.loss & XLS_L_FORMULAS) && g_hash_table_iter_next(&it, &k, &f)) {
      guint cce;
      int r = *(guint64 *)k >> 16, c = *(guint64 *)k & 0xFFFF;
      Buf *b = r < XLS_ROWS && c < XLS_COLS ? xls_encode(&w, i, f, XF_CELL, r, c, &cce) : NULL;
      if (b) g_byte_array_unref(b); else w.loss |= XLS_L_FORMULAS;
    }
  }
  xls_links_out(&w, sink);
  loss |= w.loss;
  g_byte_array_free(sink, TRUE);
  wr_clear(&w);
  GString *o = g_string_new(NULL);
  if (pictures && !(loss & XLS_L_CHARTS)) g_string_append(o, _("диаграммы (станут картинками)"));
  for (guint i = 0; i < G_N_ELEMENTS(loss_names); i++)
    if (loss & loss_names[i].bit) g_string_append_printf(o, "%s%s", o->len ? ", " : "", _(loss_names[i].what));
  if (sh_book_has_cell_pictures(book)) g_string_append_printf(o, "%s%s", o->len ? ", " : "", _("рисунки внутри ячеек"));
  if (sh_book_has_data_tables(book)) g_string_append_printf(o, "%s%s", o->len ? ", " : "", _("таблицы данных «что если» (останутся значения)"));
  gboolean lossy = o->len > 0;
  if (what) *what = lossy ? g_intern_string(o->str) : NULL;
  g_string_free(o, TRUE);
  return lossy;
}
