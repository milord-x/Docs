#include "xls_priv.h"
#include "formula.h"
#include <math.h>
#include <stdlib.h>

static gboolean get_ref8(const guint8 *p, ShRange *r) {
  *r = (ShRange){u16(p), u16(p + 4), u16(p + 2), u16(p + 6)};
  r->c2 = MIN(r->c2, XLS_COLS - 1);
  return r->r1 <= r->r2 && r->c1 <= r->c2;
}

static void put_ref8(Buf *b, const ShRange *r) {
  w16(b, r->r1); w16(b, MIN(r->r2, XLS_ROWS - 1)); w16(b, r->c1); w16(b, MIN(r->c2, XLS_COLS - 1));
}

static gboolean fits(const ShRange *r) { return r->r1 < XLS_ROWS && r->c1 < XLS_COLS; }

static guint get_sqref(const guint8 *p, guint avail, GArray *out) {
  if (avail < 2) return avail;
  guint n = u16(p), at = 2;
  for (guint i = 0; i < n && at + 8 <= avail; i++, at += 8) {
    ShRange r;
    if (get_ref8(p + at, &r)) g_array_append_val(out, r);
  }
  return at;
}

static char *from_units(const guint8 *p, guint n) {
  guint16 *u = g_new(guint16, n + 1);
  guint k = 0;
  for (; k < n && u16(p + 2 * k); k++) u[k] = u16(p + 2 * k);
  GString *s = g_string_new(NULL);
  xls_units(s, u, k);
  g_free(u);
  return g_string_free(s, FALSE);
}

static const char *const builtin_names[] = {
  "Consolidate_Area", "Auto_Open", "Auto_Close", "Extract", "Database", "Criteria", "Print_Area", "Print_Titles",
  "Recorder", "Data_Form", "Auto_Activate", "Auto_Deactivate", "Sheet_Title", "_FilterDatabase",
};

static int model_sheet(Ld *ld, int tab) {
  return tab >= 0 && tab < (int)ld->bsheets->len ? g_array_index(ld->bsheets, XSheet, tab).sheet : -1;
}

void xls_names_in(Ld *ld) {
  for (guint i = 0; i < ld->names->len; i++) {
    const XName *n = &g_array_index(ld->names, XName, i);
    if ((n->flags & 0x0A) || !n->cce || g_str_has_prefix(n->name, XLS_HELPER)) continue;
    int sheet = n->sheet < 0 ? -1 : model_sheet(ld, n->sheet);
    if (n->sheet >= 0 && sheet < 0) continue;
    if (!g_ascii_strcasecmp(n->name, "_xlnm._FilterDatabase")) {
      ShSheet *sh = sh_book_sheet(ld->book, sheet);
      if (sh && !sh->x->filter && MIN(n->cce, n->avail) >= 11 && (n->f[0] & 0x1F) == 0x1B) {
        ShRange r = {u16(n->f + 3), u16(n->f + 7) & 0xFF, u16(n->f + 5), u16(n->f + 9) & 0xFF};
        if (r.r1 <= r.r2 && r.c1 <= r.c2) sh->x->filter = sh_filter_new(r);
      }
      continue;
    }
    char *f = xls_decode(ld, n->f, n->cce, n->avail, 0, 0, TRUE);
    if (f) {
      ShName *m = sh_name_add(ld->book->names, n->name, f, sheet);
      if (m) m->hidden = (n->flags & 1) != 0;
    } else ld->keep->loss |= XLS_L_FORMULAS;
    g_free(f);
  }
}

void xls_names_out(Wr *w) {
  ShBook *b = w->book;
  for (guint i = 0; i < b->names->len; i++) {
    const ShName *n = b->names->pdata[i];
    if (!n->formula || !*n->formula || !*n->name) continue;
    WName *x = g_new0(WName, 1);
    x->sheet = n->sheet;
    x->flags = n->hidden ? 1 : 0;
    x->builtin = -1;
    const char *name = n->name;
    if (!g_ascii_strncasecmp(name, "_xlnm.", 6)) {
      name += 6;
      for (guint k = 0; k < G_N_ELEMENTS(builtin_names); k++) if (!g_ascii_strcasecmp(name, builtin_names[k])) x->builtin = k;
      if (x->builtin == 13) { g_free(x); continue; }
    }
    x->name = g_strdup(name);
    x->formula = g_strdup(n->formula);
    g_ptr_array_add(w->names, x);
  }
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *sh = b->sheets->pdata[i];
    if (!sh->x->filter || !fits(&sh->x->filter->range)) continue;
    const ShRange *r = &sh->x->filter->range;
    WName *x = g_new0(WName, 1);
    x->sheet = i;
    x->flags = 1;
    x->builtin = 13;
    x->name = g_strdup("_FilterDatabase");
    char c1[8], c2[8];
    sh_col_name(r->c1, c1);
    sh_col_name(MIN(r->c2, XLS_COLS - 1), c2);
    x->formula = g_strdup_printf("$%s$%d:$%s$%d", c1, r->r1 + 1, c2, MIN(r->r2, XLS_ROWS - 1) + 1);
    g_ptr_array_add(w->names, x);
  }
}

void xls_links_out(Wr *w, Buf *g) {
  Buf *names = g_byte_array_new();
  for (guint i = 0; i < w->names->len; i++) {
    WName *n = w->names->pdata[i];
    guint cce = 0;
    Buf *f = n->formula ? xls_encode(w, n->sheet, n->formula, XF_NAME, 0, 0, &cce) : NULL;
    if (n->rgce) { f = g_byte_array_ref(n->rgce); cce = n->cce; }
    if (n->formula && !f) {
      static const guint8 ref[2] = {0x1C, 0x17};
      f = g_byte_array_append(g_byte_array_new(), ref, 2);
      cce = 2;
      w->loss |= XLS_L_FORMULAS;
    }
    if (!f && !strncmp(n->name, "_xlfn.", 6)) {
      static const guint8 name_err[2] = {0x1C, 0x1D};
      f = g_byte_array_append(g_byte_array_new(), name_err, 2);
      cce = 2;
    }
    guint len, s = rec_begin(names, R_NAME);
    guint16 *u = xls_to_units(n->name, 255, &len);
    if (n->builtin >= 0) len = 1;
    w16(names, n->flags | (n->builtin >= 0 ? 0x20 : 0));
    w8(names, 0);
    w8(names, len);
    w16(names, cce);
    w16(names, 0);
    w16(names, n->sheet + 1);
    w32(names, 0);
    if (n->builtin >= 0) { w8(names, 0); w8(names, n->builtin); }
    else { w8(names, 1); for (guint k = 0; k < len; k++) w16(names, u[k]); }
    if (f) { g_byte_array_append(names, f->data, f->len); g_byte_array_unref(f); }
    rec_end(names, s);
    g_free(u);
  }
  if (w->xti->len || w->names->len) {
    guint s = rec_begin(g, R_SUPBOOK);
    w16(g, w->book->sheets->len); w16(g, 0x0401);
    rec_end(g, s);
    if (w->addins->len) {
      s = rec_begin(g, R_SUPBOOK);
      w16(g, 1); w16(g, 0x3A01);
      rec_end(g, s);
      for (guint i = 0; i < w->addins->len; i++) {
        s = rec_begin(g, R_EXTERNNAME);
        w16(g, 0); w32(g, 0);
        wstr(g, w->addins->pdata[i], FALSE, 255);
        w16(g, 2); w8(g, 0x1C); w8(g, 0x17);
        rec_end(g, s);
      }
    }
    for (guint i = 0; i < w->xti->len || !i;) {
      guint n = MIN(w->xti->len - i, (XLS_REC - 2) / 6u);
      s = rec_begin(g, i ? R_CONTINUE : R_EXTERNSHEET);
      if (!i) w16(g, w->xti->len);
      for (guint k = 0; k < n; k++) {
        const XTi *t = &g_array_index(w->xti, XTi, i + k);
        w16(g, t->supbook); w16(g, t->first); w16(g, t->last);
      }
      rec_end(g, s);
      i += MAX(n, 1u);
    }
  }
  g_byte_array_append(g, names->data, names->len);
  g_byte_array_free(names, TRUE);
}

static const guint8 clsid_std[16] = {0xD0, 0xC9, 0xEA, 0x79, 0xF9, 0xBA, 0xCE, 0x11, 0x8C, 0x82, 0x00, 0xAA, 0x00, 0x4B, 0xA9, 0x0B};
static const guint8 clsid_url[16] = {0xE0, 0xC9, 0xEA, 0x79, 0xF9, 0xBA, 0xCE, 0x11, 0x8C, 0x82, 0x00, 0xAA, 0x00, 0x4B, 0xA9, 0x0B};
static const guint8 clsid_file[16] = {0x03, 0x03, 0, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46};

void xls_hlink_in(Ld *ld, ShSheet *sh, const guint8 *d, guint len) {
  ShRange r;
  if (len < 32 || !get_ref8(d, &r) || memcmp(d + 8, clsid_std, 16)) return;
  guint32 fl = u32(d + 28);
  guint at = 32;
  char *url = NULL, *loc = NULL;
#define CHARS(n) do { if (at + 4 > len || u32(d + at) > (len - at - 4) / 2) goto done; n = u32(d + at); at += 4; } while (0)
  guint n;
  if (fl & 0x10) { CHARS(n); at += 2 * n; }
  if (fl & 0x80) { CHARS(n); at += 2 * n; }
  if ((fl & 1) && (fl & 0x100)) { CHARS(n); url = from_units(d + at, n); at += 2 * n; }
  else if (fl & 1) {
    if (at + 16 > len) goto done;
    const guint8 *id = d + at;
    at += 16;
    if (!memcmp(id, clsid_url, 16)) {
      if (at + 4 > len || u32(d + at) > len - at - 4) goto done;
      n = u32(d + at);
      at += 4;
      url = from_units(d + at, n / 2);
      at += n;
    } else if (!memcmp(id, clsid_file, 16)) {
      if (at + 6 > len || u32(d + at + 2) > len - at - 6) goto done;
      guint up = u16(d + at);
      n = u32(d + at + 2);
      at += 6;
      char *path = xls_chars(ld, d + at, strnlen((const char *)d + at, n), FALSE);
      at += n + 24;
      if (at + 4 <= len) {
        guint cb = u32(d + at);
        at += 4;
        if (cb >= 6 && at + cb <= len) {
          guint m = MIN(u32(d + at), cb - 6);
          g_free(path);
          path = from_units(d + at + 6, m / 2);
        }
        at += MIN(cb, len - at);
      }
      GString *s = g_string_new(NULL);
      for (guint i = 0; i < MIN(up, 32u); i++) g_string_append(s, "..\\");
      g_string_append(s, path);
      g_free(path);
      if (g_ascii_isalpha(s->str[0]) && s->str[1] == ':') g_string_prepend(s, "file:///");
      else if (g_str_has_prefix(s->str, "\\\\")) g_string_prepend(s, "file:");
      for (char *q = s->str; *q; q++) if (*q == '\\') *q = '/';
      url = g_string_free(s, FALSE);
    } else goto done;
  }
  if (fl & 0x08) { CHARS(n); loc = from_units(d + at, n); }
#undef CHARS
done:
  if ((url && *url) || (loc && *loc)) {
    ShLink *l = sh_link_new(sh->x, r, url && *url ? url : NULL, loc && *loc ? loc : NULL);
    if (l->url && l->location) {
      char *t = strchr(l->url, '#') ? g_strdup(l->url) : g_strconcat(l->url, "#", l->location, NULL);
      g_free(l->url);
      l->url = t;
      g_clear_pointer(&l->location, g_free);
    }
  }
  g_free(url);
  g_free(loc);
}

void xls_hltip_in(Ld *ld, ShSheet *sh, const guint8 *d, guint len) {
  ShRange r;
  if (len < 12 || !get_ref8(d + 2, &r) || !sh->x->links->len) return;
  ShLink *l = sh->x->links->pdata[sh->x->links->len - 1];
  if (memcmp(&l->range, &r, sizeof r)) return;
  g_free(l->tip);
  l->tip = from_units(d + 10, (len - 10) / 2);
}

static void hl_string(Buf *b, const char *s) {
  guint n;
  guint16 *u = xls_to_units(s, 2000, &n);
  w32(b, n + 1);
  for (guint i = 0; i < n; i++) w16(b, u[i]);
  w16(b, 0);
  g_free(u);
}

void xls_hlinks_out(Buf *b, ShSheet *sh) {
  for (guint i = 0; i < MIN(sh->x->links->len, 65530u); i++) {
    const ShLink *l = sh->x->links->pdata[i];
    if (!fits(&l->range)) continue;
    const char *loc = l->location, *url = l->url && *l->url ? l->url : NULL;
    if (url && *url == '#') { loc = url + 1; url = NULL; }
    if (!url && (!loc || !*loc)) continue;
    char *scheme = url ? g_uri_parse_scheme(url) : NULL;
    gboolean file = url && (!scheme || !g_ascii_strcasecmp(scheme, "file"));
    const char *hash = file ? strchr(url, '#') : NULL;
    char *base = hash ? g_strndup(url, hash - url) : g_strdup(url);
    if (hash) loc = hash + 1;
    guint s = rec_begin(b, R_HLINK);
    put_ref8(b, &l->range);
    g_byte_array_append(b, clsid_std, 16);
    w32(b, 2);
    w32(b, (url ? 1 | (scheme ? 2 : 0) : 0) | (loc && *loc ? 0x08 : 0));
    if (url && !file) {
      guint n;
      guint16 *u = xls_to_units(base, 2000, &n);
      g_byte_array_append(b, clsid_url, 16);
      w32(b, (n + 1) * 2);
      for (guint k = 0; k < n; k++) w16(b, u[k]);
      w16(b, 0);
      g_free(u);
    } else if (url) {
      const char *p = base;
      if (scheme) {
        p += 5;
        if (g_str_has_prefix(p, "///")) p += g_ascii_isalpha(p[3]) && p[4] == ':' ? 3 : 2;
      }
      guint up = 0, n;
      while (g_str_has_prefix(p, "../") || g_str_has_prefix(p, "..\\")) { up++; p += 3; }
      char *path = g_strdup(p);
      for (char *q = path; *q; q++) if (*q == '/') *q = '\\';
      guint16 *u = xls_to_units(path, 1000, &n);
      g_byte_array_append(b, clsid_file, 16);
      w16(b, up);
      w32(b, n + 1);
      gboolean wide = FALSE;
      for (guint k = 0; k < n; k++) { w8(b, u[k] < 0x80 ? u[k] : '_'); wide |= u[k] >= 0x80; }
      w8(b, 0);
      w16(b, 0xFFFF); w16(b, 0xDEAD);
      for (int k = 0; k < 20; k++) w8(b, 0);
      w32(b, wide ? n * 2 + 6 : 0);
      if (wide) { w32(b, n * 2); w16(b, 3); for (guint k = 0; k < n; k++) w16(b, u[k]); }
      g_free(u);
      g_free(path);
    }
    if (loc && *loc) hl_string(b, loc);
    rec_end(b, s);
    if (l->tip && *l->tip) {
      guint n;
      guint16 *u = xls_to_units(l->tip, 255, &n);
      s = rec_begin(b, R_HLINKTOOLTIP);
      w16(b, R_HLINKTOOLTIP);
      put_ref8(b, &l->range);
      for (guint k = 0; k < n; k++) w16(b, u[k]);
      w16(b, 0);
      rec_end(b, s);
      g_free(u);
    }
    g_free(scheme);
    g_free(base);
  }
}

void xls_condfmt_in(Ld *ld, XCond *c, const guint8 *d, guint len) {
  g_array_set_size(c->ranges, 0);
  c->left = 0;
  if (len < 14) return;
  c->left = u16(d);
  get_sqref(d + 12, len - 12, c->ranges);
}

static guint32 dx_color(Ld *ld, guint32 icv) { return xls_icv(ld, icv); }

void xls_cf_in(Ld *ld, ShSheet *sh, XCond *c, const guint8 *d, guint len) {
  if (c->left <= 0 || !c->ranges->len || len < 12) return;
  c->left--;
  guint c1 = u16(d + 2), c2 = u16(d + 4), at = 12;
  guint32 fl = u32(d + 6);
  guint16 fl2 = u16(d + 10);
  if (d[0] != 1 && d[0] != 2) return;
  ShDxf x = {0};
#define TAKE(n) const guint8 *q = d + at; at += (n); if (at > len) goto bad
  if (fl & (1u << 25)) {
    if (fl2 & 1) {
      if (at + 2 > len) goto bad;
      guint n = u16(d + at), used;
      if (n < 2 || at + n > len) goto bad;
      x.numfmt = xls_rec_string(ld, d + at + 2, n - 2, TRUE, &used);
      at += n;
    } else {
      TAKE(2);
      const char *code = g_hash_table_lookup(ld->formats, GUINT_TO_POINTER((guint)q[1]));
      x.numfmt = g_strdup(code ? code : sh_builtin_numfmt(q[1]));
    }
    if (x.numfmt) x.mask |= SH_DX_NUMFMT;
  }
  if (fl & (1u << 26)) {
    TAKE(118);
    guint32 ts = u32(q + 68), tn = u32(q + 88);
    if (!(tn & 2)) {
      if (u16(q + 72) != 0xFFFF && u16(q + 72)) { x.bold = u16(q + 72) >= 600; x.mask |= SH_DX_BOLD; }
      if (ts != 0xFFFFFFFF) { x.italic = (ts & 2) != 0; x.mask |= SH_DX_ITALIC; }
    }
    if (!(tn & 0x80) && ts != 0xFFFFFFFF) { x.strike = (ts & 0x80) != 0; x.mask |= SH_DX_STRIKE; }
    if (!(u32(q + 96) & 1)) { x.underline = q[76] != 0; x.mask |= SH_DX_UNDERLINE; }
    if (u32(q + 80) != 0xFFFFFFFF) { x.color = dx_color(ld, u32(q + 80)); if (x.color) x.mask |= SH_DX_COLOR; }
  }
  if (fl & (1u << 27)) { TAKE(8); (void)q; }
  if (fl & (1u << 28)) {
    TAKE(8);
    guint32 a = u32(q), b = u32(q + 4);
    const guint dg[4] = {a & 15, (a >> 8) & 15, (a >> 4) & 15, (a >> 12) & 15};
    const guint icv[4] = {(a >> 16) & 0x7F, b & 0x7F, (a >> 23) & 0x7F, (b >> 7) & 0x7F};
    static const guint8 skip[4] = {10, 12, 11, 13};
    for (int i = 0; i < 4; i++) {
      if (fl & (1u << skip[i])) continue;
      x.border[i] = xls_border_in(dg[i]);
      if (x.border[i]) { x.bcolor[i] = dx_color(ld, icv[i]); x.mask |= SH_DX_BORDER; }
    }
  }
  if (fl & (1u << 29)) {
    TAKE(4);
    guint fls = u16(q) >> 10, fore = u16(q + 2) & 0x7F, back = (u16(q + 2) >> 7) & 0x7F;
    gboolean has_fls = !(fl & (1u << 16)), has_fore = !(fl & (1u << 17)), has_back = !(fl & (1u << 18));
    guint32 color = 0;
    if (!has_fls || fls <= 1) color = has_back ? dx_color(ld, back) : has_fore && has_fls ? dx_color(ld, fore) : 0;
    else color = has_fore ? dx_color(ld, fore) : has_back ? dx_color(ld, back) : 0;
    if (color && !(has_fls && !fls && !has_back)) { x.fill = color; x.mask |= SH_DX_FILL; }
  }
  if (fl & (1u << 30)) { TAKE(2); (void)q; }
#undef TAKE
  if (at + c1 + c2 > len || !c1) goto bad;
  int r0, c0;
  sh_ranges_origin(c->ranges, &r0, &c0);
  char *f1 = xls_decode(ld, d + at, c1, c1, r0, c0, TRUE);
  char *f2 = c2 ? xls_decode(ld, d + at + c1, c2, c2, r0, c0, TRUE) : NULL;
  if (!f1 || (c2 && !f2)) { g_free(f1); g_free(f2); ld->keep->loss |= XLS_L_FORMULAS; goto bad; }
  ShCond *k = sh_cond_new(sh->x, d[0] == 1 ? SH_CF_CELL_IS : SH_CF_EXPRESSION);
  g_array_append_vals(k->ranges, c->ranges->data, c->ranges->len);
  static const ShOp ops[] = {SH_OP_EQ, SH_OP_BETWEEN, SH_OP_NOT_BETWEEN, SH_OP_EQ, SH_OP_NE, SH_OP_GT, SH_OP_LT, SH_OP_GE, SH_OP_LE};
  k->op = ops[d[1] < G_N_ELEMENTS(ops) ? d[1] : 0];
  k->f[0] = f1;
  k->f[1] = f2;
  k->priority = ++c->priority;
  k->stop = TRUE;
  k->dxf = x;
  return;
bad:
  g_free(x.numfmt);
}

static void write_dxf(Wr *w, Buf *b, const ShDxf *x) {
  guint at = b->len;
  guint32 fl = 0x803FFFFF;
  w32(b, 0); w16(b, 0);
  if ((x->mask & SH_DX_NUMFMT) && x->numfmt && *x->numfmt) {
    fl = (fl & ~(1u << 19)) | (1u << 25);
    set16(b, at + 4, 1);
    guint s = b->len;
    w16(b, 0);
    wstr(b, x->numfmt, TRUE, 255);
    set16(b, s, b->len - s);
  }
  if (x->mask & (SH_DX_BOLD | SH_DX_ITALIC | SH_DX_UNDERLINE | SH_DX_STRIKE | SH_DX_COLOR)) {
    fl |= 1u << 26;
    gboolean bi = (x->mask & (SH_DX_BOLD | SH_DX_ITALIC)) != 0;
    for (int i = 0; i < 64; i++) w8(b, 0);
    w32(b, 0xFFFFFFFF);
    w32(b, (x->italic ? 2 : 0) | (x->strike ? 0x80 : 0));
    w16(b, bi && x->bold ? 700 : 400); w16(b, 0);
    w8(b, x->underline ? 1 : 0); w8(b, 0); w8(b, 0); w8(b, 0);
    w32(b, (x->mask & SH_DX_COLOR) && x->color ? xls_pal(w, x->color) : 0xFFFFFFFF);
    w32(b, 0);
    w32(b, (bi ? 0 : 2) | (x->mask & SH_DX_STRIKE ? 0 : 0x80) | 0x18);
    w32(b, 1);
    w32(b, x->mask & SH_DX_UNDERLINE ? 0 : 1);
    w32(b, 0); w32(b, 0); w32(b, 0xFFFFFFFF); w32(b, 0); w16(b, 1);
  }
  if (x->mask & SH_DX_BORDER) {
    static const guint8 skip[4] = {10, 12, 11, 13};
    guint dg[4], icv[4];
    fl |= 1u << 28;
    for (int i = 0; i < 4; i++) {
      dg[i] = xls_border_out(x->border[i]);
      icv[i] = dg[i] ? x->bcolor[i] ? xls_pal(w, x->bcolor[i]) : 64 : 0;
      if (dg[i]) fl &= ~(1u << skip[i]);
    }
    w32(b, dg[0] | (dg[2] << 4) | (dg[1] << 8) | (dg[3] << 12) | (icv[0] << 16) | (icv[2] << 23));
    w32(b, icv[1] | (icv[3] << 7));
  }
  if ((x->mask & SH_DX_FILL) && x->fill) {
    fl = (fl & ~((1u << 16) | (1u << 18))) | (1u << 29);
    w16(b, 1 << 10);
    w16(b, 64 | (xls_pal(w, x->fill) << 7));
  }
  set32(b, at, fl);
}

static char *quoted(const char *s) {
  char **p = g_strsplit(s ? s : "", "\"", -1), *j = g_strjoinv("\"\"", p), *r = g_strdup_printf("\"%s\"", j);
  g_strfreev(p);
  g_free(j);
  return r;
}

static char *as_formula(const ShCond *c) {
  int r0, c0;
  sh_ranges_origin(c->ranges, &r0, &c0);
  char *a = sh_ref_name(r0, c0), *f = NULL, *q = quoted(c->text);
  GString *all = g_string_new(NULL);
  for (guint i = 0; i < c->ranges->len; i++) {
    const ShRange *r = &g_array_index(c->ranges, ShRange, i);
    char c1[8], c2[8];
    sh_col_name(r->c1, c1);
    sh_col_name(r->c2, c2);
    g_string_append_printf(all, "%s$%s$%d:$%s$%d", i ? "," : "", c1, r->r1 + 1, c2, r->r2 + 1);
  }
  gboolean one = c->ranges->len == 1;
  glong len = g_utf8_strlen(c->text ? c->text : "", -1);
  switch (c->type) {
  case SH_CF_CONTAINS: f = g_strdup_printf("NOT(ISERROR(SEARCH(%s,%s)))", q, a); break;
  case SH_CF_NOT_CONTAINS: f = g_strdup_printf("ISERROR(SEARCH(%s,%s))", q, a); break;
  case SH_CF_BEGINS: f = g_strdup_printf("LEFT(%s,%ld)=%s", a, len, q); break;
  case SH_CF_ENDS: f = g_strdup_printf("RIGHT(%s,%ld)=%s", a, len, q); break;
  case SH_CF_BLANKS: f = g_strdup_printf("LEN(TRIM(%s))=0", a); break;
  case SH_CF_NOT_BLANKS: f = g_strdup_printf("LEN(TRIM(%s))>0", a); break;
  case SH_CF_ERRORS: f = g_strdup_printf("ISERROR(%s)", a); break;
  case SH_CF_NOT_ERRORS: f = g_strdup_printf("NOT(ISERROR(%s))", a); break;
  case SH_CF_DUPLICATE: if (one) f = g_strdup_printf("COUNTIF(%s,%s)>1", all->str, a); break;
  case SH_CF_UNIQUE: if (one) f = g_strdup_printf("COUNTIF(%s,%s)=1", all->str, a); break;
  case SH_CF_TOP10:
    if (!one) break;
    if (c->percent) f = g_strdup_printf("AND(ISNUMBER(%s),%s%s%s(%s,MAX(1,INT(COUNT(%s)*%d/100))))", a, a, c->bottom ? "<=" : ">=", c->bottom ? "SMALL" : "LARGE", all->str, all->str, c->rank);
    else f = g_strdup_printf("AND(ISNUMBER(%s),%s%s%s(%s,MIN(%d,COUNT(%s))))", a, a, c->bottom ? "<=" : ">=", c->bottom ? "SMALL" : "LARGE", all->str, MAX(c->rank, 1), all->str);
    break;
  case SH_CF_ABOVE_AVERAGE:
    if (!one) break;
    if (c->stddev) f = g_strdup_printf("AND(ISNUMBER(%s),%s%sAVERAGE(%s)%sSTDEV(%s)*%d)", a, a, c->below ? "<" : ">", all->str, c->below ? "-" : "+", all->str, c->stddev);
    else f = g_strdup_printf("AND(ISNUMBER(%s),%s%s%sAVERAGE(%s))", a, a, c->below ? "<" : ">", c->equal ? "=" : "", all->str);
    break;
  case SH_CF_TIME_PERIOD: {
    static const char *const p[][2] = {
      {"today", "FLOOR(@,1)=TODAY()"}, {"yesterday", "FLOOR(@,1)=TODAY()-1"}, {"tomorrow", "FLOOR(@,1)=TODAY()+1"},
      {"last7Days", "AND(TODAY()-FLOOR(@,1)<=6,FLOOR(@,1)<=TODAY())"},
      {"thisMonth", "AND(MONTH(@)=MONTH(TODAY()),YEAR(@)=YEAR(TODAY()))"},
      {"lastMonth", "AND(MONTH(@)=MONTH(TODAY()-DAY(TODAY())),YEAR(@)=YEAR(TODAY()-DAY(TODAY())))"},
      {"nextMonth", "AND(MONTH(@)=MONTH(DATE(YEAR(TODAY()),MONTH(TODAY())+1,1)),YEAR(@)=YEAR(DATE(YEAR(TODAY()),MONTH(TODAY())+1,1)))"},
      {"thisWeek", "AND(TODAY()-ROUNDDOWN(@,0)<=WEEKDAY(TODAY())-1,ROUNDDOWN(@,0)-TODAY()<=7-WEEKDAY(TODAY()))"},
      {"lastWeek", "AND(TODAY()-ROUNDDOWN(@,0)>=WEEKDAY(TODAY()),TODAY()-ROUNDDOWN(@,0)<WEEKDAY(TODAY())+7)"},
      {"nextWeek", "AND(ROUNDDOWN(@,0)-TODAY()>7-WEEKDAY(TODAY()),ROUNDDOWN(@,0)-TODAY()<=14-WEEKDAY(TODAY()))"}};
    for (guint i = 0; i < G_N_ELEMENTS(p) && !f; i++)
      if (!g_strcmp0(p[i][0], c->text)) {
        char **s = g_strsplit(p[i][1], "@", -1);
        f = g_strjoinv(a, s);
        g_strfreev(s);
      }
    break;
  }
  default: break;
  }
  g_free(a);
  g_free(q);
  g_string_free(all, TRUE);
  return f;
}

static gint cond_order(gconstpointer a, gconstpointer b) {
  const ShCond *x = *(ShCond *const *)a, *y = *(ShCond *const *)b;
  return (x->priority > y->priority) - (x->priority < y->priority);
}

static void write_sqref(Buf *b, const GArray *ranges, guint max) {
  guint at = b->len, n = 0;
  w16(b, 0);
  for (guint i = 0; i < ranges->len && n < max; i++) {
    const ShRange *r = &g_array_index(ranges, ShRange, i);
    if (fits(r)) { put_ref8(b, r); n++; }
  }
  set16(b, at, n);
}

static gboolean any_fits(const GArray *ranges) {
  for (guint i = 0; i < ranges->len; i++) if (fits(&g_array_index(ranges, ShRange, i))) return TRUE;
  return FALSE;
}

void xls_conds_out(Wr *w, Buf *b, ShSheet *sh, int index) {
  GPtrArray *list = g_ptr_array_new();
  for (guint i = 0; i < sh->x->conds->len; i++) g_ptr_array_add(list, sh->x->conds->pdata[i]);
  g_ptr_array_sort(list, cond_order);
  guint id = 1, in_block = 0, block = 0;
  const ShCond *prev = NULL;
  for (guint i = 0; i < list->len; i++) {
    const ShCond *c = list->pdata[i];
    if (!any_fits(c->ranges)) continue;
    int r0, c0;
    sh_ranges_origin(c->ranges, &r0, &c0);
    char *made = c->type > SH_CF_EXPRESSION ? as_formula(c) : NULL;
    const char *f1 = c->type > SH_CF_EXPRESSION ? made : c->f[0];
    gboolean two = c->type == SH_CF_CELL_IS && (c->op == SH_OP_BETWEEN || c->op == SH_OP_NOT_BETWEEN);
    guint n1 = 0, n2 = 0;
    Buf *a = f1 ? xls_encode(w, index, f1, XF_REL, r0, c0, &n1) : NULL, *z = two && c->f[1] ? xls_encode(w, index, c->f[1], XF_REL, r0, c0, &n2) : NULL;
    g_free(made);
    if (!a || (two && !z)) {
      w->loss |= XLS_L_CF12;
      if (a) g_byte_array_unref(a);
      if (z) g_byte_array_unref(z);
      continue;
    }
    gboolean same = prev && in_block < 3 && prev->ranges->len == c->ranges->len && !memcmp(prev->ranges->data, c->ranges->data, c->ranges->len * sizeof(ShRange));
    if (!same) {
      ShRange u = {XLS_ROWS, XLS_COLS, 0, 0};
      for (guint k = 0; k < c->ranges->len; k++) {
        const ShRange *r = &g_array_index(c->ranges, ShRange, k);
        if (!fits(r)) continue;
        u.r1 = MIN(u.r1, r->r1); u.c1 = MIN(u.c1, r->c1); u.r2 = MAX(u.r2, r->r2); u.c2 = MAX(u.c2, r->c2);
      }
      guint s = rec_begin(b, R_CONDFMT);
      block = s;
      w16(b, 0);
      w16(b, 1 | (MIN(id, 0x7FFFu) << 1));
      id++;
      put_ref8(b, &u);
      write_sqref(b, c->ranges, 1026);
      rec_end(b, s);
      in_block = 0;
      prev = c;
    }
    set16(b, block, ++in_block);
    static const guint8 ops[] = {1, 2, 3, 4, 5, 6, 7, 8};
    guint s = rec_begin(b, R_CF);
    w8(b, c->type == SH_CF_CELL_IS ? 1 : 2);
    w8(b, c->type == SH_CF_CELL_IS ? ops[c->op & 7] : 0);
    w16(b, n1); w16(b, n2);
    write_dxf(w, b, &c->dxf);
    g_byte_array_append(b, a->data, a->len);
    if (z) g_byte_array_append(b, z->data, z->len);
    rec_end(b, s);
    g_byte_array_unref(a);
    if (z) g_byte_array_unref(z);
  }
  g_ptr_array_free(list, TRUE);
}

void xls_dv_in(Ld *ld, ShSheet *sh, const guint8 *d, guint len) {
  if (len < 4) return;
  guint32 fl = u32(d);
  guint at = 4;
  char *t[4] = {NULL}, *f[2] = {NULL};
  const guint8 *fp[2] = {NULL};
  guint cce[2] = {0};
  GArray *ranges = g_array_new(FALSE, FALSE, sizeof(ShRange));
  gboolean bad = FALSE;
  for (int i = 0; i < 4; i++) {
    guint used;
    if (at >= len) goto out;
    t[i] = xls_rec_string(ld, d + at, len - at, TRUE, &used);
    at += used;
  }
  for (int i = 0; i < 2; i++) {
    if (at + 4 > len) goto out;
    cce[i] = u16(d + at);
    fp[i] = d + at + 4;
    at += 4 + cce[i];
    if (at > len) goto out;
  }
  get_sqref(d + at, len - at, ranges);
  if (!ranges->len || (fl & 15) > SH_DV_CUSTOM) goto out;
  int r0, c0;
  sh_ranges_origin(ranges, &r0, &c0);
  for (int i = 0; i < 2; i++) {
    if (!cce[i]) continue;
    if (i == 0 && (fl & 0x80) && cce[0] > 2 && fp[0][0] == 0x17) {
      guint n = fp[0][1], high = fp[0][2] & 1;
      GString *s = g_string_new(NULL);
      guint16 *u = g_new(guint16, n + 1);
      for (guint k = 0; k < n; k++) {
        guint o = 3 + (high ? 2 * k : k);
        if (o + high >= cce[0]) { n = k; break; }
        u[k] = high ? u16(fp[0] + o) : fp[0][o];
        if (!u[k]) u[k] = ',';
      }
      xls_units(s, u, n);
      g_free(u);
      f[0] = quoted(s->str);
      g_string_free(s, TRUE);
    } else f[i] = xls_decode(ld, fp[i], cce[i], cce[i], r0, c0, TRUE);
    bad |= !f[i];
  }
  if (bad) { ld->keep->loss |= XLS_L_VALIDS; goto out; }
  ShValid *v = sh_valid_new(sh->x, fl & 15);
  g_array_append_vals(v->ranges, ranges->data, ranges->len);
  v->op = MIN((fl >> 20) & 15, 7u);
  v->error_style = MIN((fl >> 4) & 7, 2u);
  v->allow_blank = (fl & 0x100) != 0;
  v->no_dropdown = (fl & 0x200) != 0;
  v->show_prompt = (fl & (1u << 18)) != 0;
  v->show_error = (fl & (1u << 19)) != 0;
  char **to[4] = {&v->prompt_title, &v->error_title, &v->prompt, &v->error};
  for (int i = 0; i < 4; i++) if (*t[i]) { g_free(*to[i]); *to[i] = g_steal_pointer(&t[i]); }
  for (int i = 0; i < 2; i++) v->f[i] = g_steal_pointer(&f[i]);
out:
  for (int i = 0; i < 4; i++) g_free(t[i]);
  g_free(f[0]);
  g_free(f[1]);
  g_array_free(ranges, TRUE);
}

static void dv_text(Buf *b, const char *s, guint max) {
  if (s && *s) wstr(b, s, TRUE, max);
  else { w16(b, 1); w8(b, 0); w8(b, 0); }
}

void xls_valids_out(Wr *w, Buf *b, ShSheet *sh, int index) {
  Buf *o = g_byte_array_new();
  guint n = 0;
  for (guint i = 0; i < sh->x->valids->len; i++) {
    const ShValid *v = sh->x->valids->pdata[i];
    if (!any_fits(v->ranges)) continue;
    int r0, c0;
    sh_ranges_origin(v->ranges, &r0, &c0);
    Buf *f[2] = {NULL};
    guint cce[2] = {0};
    gboolean items = v->type == SH_DV_LIST && v->f[0] && *v->f[0] == '"', bad = FALSE;
    for (int k = 0; k < 2; k++) {
      const char *t = v->f[k];
      if (!t || !*t || v->type == SH_DV_ANY || (k && v->op != SH_OP_BETWEEN && v->op != SH_OP_NOT_BETWEEN)) continue;
      if (k && (v->type == SH_DV_LIST || v->type == SH_DV_CUSTOM)) continue;
      f[k] = xls_encode(w, index, t, v->type == SH_DV_LIST ? XF_LIST : XF_REL, r0, c0, &cce[k]);
      bad |= !f[k];
    }
    if (v->type != SH_DV_ANY && (!f[0] || (!f[1] && v->type != SH_DV_LIST && v->type != SH_DV_CUSTOM && (v->op == SH_OP_BETWEEN || v->op == SH_OP_NOT_BETWEEN)))) bad = TRUE;
    if (items && f[0] && f[0]->len > 2)
      for (guint k = 3; k + 1 < f[0]->len; k += 2) if (u16(f[0]->data + k) == ',') set16(f[0], k, 0);
    if (bad) w->loss |= XLS_L_VALIDS;
    else {
      guint s = rec_begin(o, R_DV);
      w32(o, v->type | (MIN(v->error_style, 2) << 4) | (items ? 0x80 : 0) | (v->allow_blank ? 0x100 : 0) | (v->no_dropdown ? 0x200 : 0) |
             (v->show_prompt ? 1u << 18 : 0) | (v->show_error ? 1u << 19 : 0) | ((guint32)v->op << 20));
      dv_text(o, v->prompt_title, 32);
      dv_text(o, v->error_title, 32);
      dv_text(o, v->prompt, 255);
      dv_text(o, v->error, 225);
      for (int k = 0; k < 2; k++) {
        w16(o, cce[k]);
        w16(o, 0);
        if (f[k]) g_byte_array_append(o, f[k]->data, f[k]->len);
      }
      write_sqref(o, v->ranges, 432);
      rec_end(o, s);
      n++;
    }
    for (int k = 0; k < 2; k++) if (f[k]) g_byte_array_unref(f[k]);
  }
  if (n) {
    guint s = rec_begin(b, R_DVAL);
    w16(b, 0); w32(b, 0); w32(b, 0); w32(b, 0xFFFFFFFF); w32(b, n);
    rec_end(b, s);
    g_byte_array_append(b, o->data, o->len);
  }
  g_byte_array_free(o, TRUE);
}

static const ShOp doper_ops[] = {SH_OP_EQ, SH_OP_LT, SH_OP_EQ, SH_OP_LE, SH_OP_GT, SH_OP_NE, SH_OP_GE};

static char *number_text(double v) {
  char buf[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(buf, sizeof buf, "%.15g", v);
  return g_strdup(buf);
}

void xls_autofilter_in(Ld *ld, ShSheet *sh, const guint8 *d, guint len) {
  ShFilter *f = sh->x->filter;
  if (!f || len < 24) return;
  int col = f->range.c1 + u16(d);
  guint16 g = u16(d + 2);
  if (col > f->range.c2) return;
  if (g & 0x10) { ld->keep->loss |= XLS_L_FILTER; return; }
  char *val[2] = {NULL};
  gboolean blank[2] = {FALSE}, nonblank[2] = {FALSE};
  ShOp op[2] = {SH_OP_EQ, SH_OP_EQ};
  guint at = 24;
  for (int i = 0; i < 2; i++) {
    const guint8 *q = d + 4 + 10 * i;
    op[i] = doper_ops[q[1] < G_N_ELEMENTS(doper_ops) ? q[1] : 0];
    switch (q[0]) {
    case 2: case 4: {
      double v;
      if (q[0] == 4) v = f64(q + 2);
      else {
        guint32 rk = u32(q + 2);
        guint64 bits = (guint64)(rk & 0xFFFFFFFCu) << 32;
        if (rk & 2) v = (gint32)rk >> 2; else memcpy(&v, &bits, 8);
        if (rk & 1) v /= 100;
      }
      if (isfinite(v)) val[i] = number_text(v);
      break;
    }
    case 6: {
      guint n = q[6];
      if (at >= len) break;
      gboolean high = d[at] & 1;
      guint bytes = MIN(high ? 2 * n : n, len - at - 1);
      val[i] = xls_chars(ld, d + at + 1, high ? bytes / 2 : bytes, high);
      at += 1 + bytes;
      break;
    }
    case 8: val[i] = g_strdup(q[3] ? xls_error_text(q[2]) : q[2] ? "TRUE" : "FALSE"); break;
    case 12: blank[i] = TRUE; break;
    case 14: nonblank[i] = TRUE; break;
    default: break;
    }
  }
  ShFilterCol *c = sh_filter_col(f, col, TRUE);
  if (blank[0] || nonblank[0]) {
    c->n_custom = 1;
    c->op[0] = blank[0] ? SH_OP_EQ : SH_OP_NE;
    c->val[0] = g_strdup("");
  } else {
    for (int i = 0; i < 2; i++) if (val[i]) { c->op[c->n_custom] = op[i]; c->val[c->n_custom++] = g_steal_pointer(&val[i]); }
    c->and_ = !(g & 3);
    if (!c->n_custom) sh_filter_col_remove(f, col);
  }
  g_free(val[0]);
  g_free(val[1]);
}

typedef struct { guint8 vt, op; double num; char *str; } Doper;

static Doper doper_of(const char *val, ShOp op) {
  static const guint8 codes[] = {2, 2, 2, 5, 4, 1, 6, 3};
  Doper x = {0, codes[op & 7], 0, NULL};
  double v;
  if (!val || !*val) { x.vt = op == SH_OP_NE ? 14 : 12; x.op = op == SH_OP_NE ? 5 : 2; return x; }
  if (!strcmp(val, "TRUE") || !strcmp(val, "FALSE")) { x.vt = 8; x.num = *val == 'T'; return x; }
  ShInputKind k = sh_parse_neutral(val, FALSE, &v);
  if (k != SH_IN_TEXT && k != SH_IN_BOOL) { x.vt = 4; x.num = v; return x; }
  x.vt = 6;
  x.str = g_strdup(val);
  return x;
}

void xls_filter_out(Wr *w, Buf *b, ShSheet *sh) {
  const ShFilter *f = sh->x->filter;
  if (!f || !fits(&f->range)) return;
  gboolean on = f->cols->len > 0;
  for (int r = f->range.r1; r <= f->range.r2 && r < (int)sh->rows->len && !on; r++) on = g_array_index(sh->rows, ShRow, r).filtered;
  if (on) { guint s = rec_begin(b, R_FILTERMODE); rec_end(b, s); }
  guint s = rec_begin(b, R_AUTOFILTERINFO);
  w16(b, MIN(f->range.c2, XLS_COLS - 1) - f->range.c1 + 1);
  rec_end(b, s);
  for (guint i = 0; i < f->cols->len; i++) {
    const ShFilterCol *c = f->cols->pdata[i];
    Doper d[2] = {{0}};
    gboolean any = TRUE;
    if (c->n_custom) {
      for (int k = 0; k < MIN(c->n_custom, 2); k++) d[k] = doper_of(c->val[k], c->op[k]);
      any = !c->and_;
    } else if (c->values) {
      guint n = g_hash_table_size(c->values) + (c->blanks ? 1 : 0), k = 0;
      GHashTableIter it;
      gpointer key;
      if (n > 2 || !n) { w->loss |= XLS_L_FILTER; continue; }
      g_hash_table_iter_init(&it, c->values);
      while (g_hash_table_iter_next(&it, &key, NULL) && k < 2) d[k++] = doper_of(key, SH_OP_EQ);
      if (c->blanks && k < 2) d[k] = doper_of("", SH_OP_EQ);
    } else { if (c->raw) w->loss |= XLS_L_FILTER; continue; }
    int col = c->col - f->range.c1;
    if (col < 0 || c->col >= XLS_COLS) continue;
    s = rec_begin(b, R_AUTOFILTER);
    w16(b, col);
    w16(b, (d[1].vt && any ? 1 : 0) | (d[0].op == 2 && d[0].vt != 12 ? 4 : 0) | (d[1].vt && d[1].op == 2 && d[1].vt != 12 ? 8 : 0));
    guint16 *u[2] = {NULL};
    guint n[2] = {0};
    for (int k = 0; k < 2; k++) {
      w8(b, d[k].vt);
      w8(b, d[k].vt ? d[k].op : 0);
      if (d[k].vt == 4) wf64(b, d[k].num);
      else if (d[k].vt == 8) { w8(b, d[k].num != 0); for (int z = 0; z < 7; z++) w8(b, 0); }
      else if (d[k].vt == 6) {
        u[k] = xls_to_units(d[k].str, 255, &n[k]);
        w32(b, 0); w8(b, n[k]); w8(b, !strpbrk(d[k].str, "*?")); w16(b, 0);
      } else { w32(b, 0); w32(b, 0); }
    }
    for (int k = 0; k < 2; k++) if (u[k]) { w8(b, 1); for (guint z = 0; z < n[k]; z++) w16(b, u[k][z]); }
    rec_end(b, s);
    for (int k = 0; k < 2; k++) { g_free(u[k]); g_free(d[k].str); }
  }
}
