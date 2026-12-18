#include "word.h"
#include "crypt/crypt.h"
#include <gsf/gsf.h>
#include <string.h>

typedef struct { guint32 fc0, fc1; const guint8 *gp; int len; } Run;
typedef struct { gunichar c; guint32 fc, cp; } Ch;
typedef struct { const guint8 *gp; int len, base; } StyleUpx;
typedef struct { guint32 cp, from, to; gboolean end, own; WNote *n; } Ref;

typedef struct {
  WDoc *d;
  const guint8 *wd, *tb, *data;
  gsize wd_n, tb_n, data_n;
  GArray *chpx, *papx;
  GArray *chars;
  char **fonts;
  int nfonts;
  char **sid;
  int nstd;
  StyleUpx *upx;
  GArray *refs;
  GHashTable *cache;
} Doc;

static guint16 rd16(const guint8 *p) { return p[0] | p[1] << 8; }
static guint32 rd32(const guint8 *p) { return p[0] | p[1] << 8 | p[2] << 16 | (guint32)p[3] << 24; }

static GBytes *stream(GsfInfile *ole, const char *name) {
  GsfInput *in = gsf_infile_child_by_name(ole, name);
  if (!in) return NULL;
  gsf_off_t n = gsf_input_size(in);
  const guint8 *p = n > 0 ? gsf_input_read(in, n, NULL) : NULL;
  GBytes *b = p ? g_bytes_new(p, n) : NULL;
  g_object_unref(in);
  return b;
}

static int sprm_len(guint16 sprm, const guint8 *op, int avail) {
  switch (sprm >> 13) {
  case 0: case 1: return 1;
  case 2: case 4: case 5: return 2;
  case 3: return 4;
  case 7: return 3;
  default:
    if (avail < 1) return avail;
    if (sprm == 0xD608 || sprm == 0xD606) return avail >= 2 ? rd16(op) + 1 : avail;
    return 1 + op[0];
  }
}

typedef void (*SprmFn)(Doc *c, guint16 sprm, const guint8 *op, int len, gpointer data);

static void each_sprm(Doc *c, const guint8 *gp, int len, SprmFn fn, gpointer data) {
  int i = 0;
  while (i + 2 <= len) {
    guint16 s = rd16(gp + i);
    i += 2;
    int l = sprm_len(s, gp + i, len - i);
    if (i + l > len) break;
    fn(c, s, gp + i, l, data);
    i += l;
  }
}

static const char *ico_hex(int ico) {
  static const char *t[] = {NULL, "000000", "0000FF", "00FFFF", "00FF00", "FF00FF", "FF0000", "FFFF00", "FFFFFF",
                            "000080", "008080", "008000", "800080", "800000", "808000", "808080", "C0C0C0"};
  return ico > 0 && ico < 17 ? t[ico] : NULL;
}

static const char *ico_hl(int ico) {
  static const char *t[] = {NULL, "black", "blue", "cyan", "green", "magenta", "red", "yellow", "white", "darkBlue",
                            "darkCyan", "darkGreen", "darkMagenta", "darkRed", "darkYellow", "darkGray", "lightGray"};
  return ico > 0 && ico < 17 ? t[ico] : NULL;
}

typedef struct {
  WProps p;
  const char *font_name, *hl;
  gboolean deleted, special;
  int pic;
  int istd;
  gboolean in_table, ttp, has_ind, has_sp;
  const guint8 *tdef;
  int tdef_len;
  const guint8 *tborders;
  int tborders_len;
  int row_h;
  WTab tabs[32];
  int ntab;
} Props;

static void props_init(Props *p) {
  memset(p, 0, sizeof *p);
  wp_init(&p->p);
  p->pic = -1;
  p->istd = 0;
}

static gint8 toggle(guint8 v, gint8 cur) {
  if (v == 0) return 0;
  if (v == 1 || v == 0x81) return 1;
  return cur;
}

static void tabs_sprm(Doc *c, guint16 s, const guint8 *op, int len, gpointer data) {
  Props *p = data;
  if (s != 0xC60D || len < 3) return;
  const guint8 *q = op + 1, *e = op + len;
  int nd = *q++;
  if (q + nd * 2 + 1 > e) return;
  for (int i = 0; i < nd; i++) {
    int pos = (gint16)rd16(q + i * 2);
    for (int k = p->ntab - 1; k >= 0; k--) if (ABS(p->tabs[k].pos - pos) < 25) { memmove(p->tabs + k, p->tabs + k + 1, (p->ntab - k - 1) * sizeof(WTab)); p->ntab--; }
  }
  q += nd * 2;
  int na = *q++;
  if (q + na * 3 > e) return;
  for (int i = 0; i < na && p->ntab < 32; i++) {
    int f = q[na * 2 + i], at = p->ntab;
    WTab t = {(gint16)rd16(q + i * 2), "lcrdl"[MIN(f & 7, 4)], 0, "0.-_"[MIN((f >> 3) & 7, 3)]};
    while (at > 0 && p->tabs[at - 1].pos > t.pos) at--;
    memmove(p->tabs + at + 1, p->tabs + at, (p->ntab - at) * sizeof(WTab));
    p->tabs[at] = t;
    p->ntab++;
  }
}

static void on_sprm(Doc *c, guint16 s, const guint8 *op, int len, gpointer data) {
  Props *p = data;
  switch (s) {
  case 0xC60D: tabs_sprm(c, s, op, len, p); break;
  case 0x0835: p->p.b = toggle(op[0], p->p.b); break;
  case 0x0836: p->p.i = toggle(op[0], p->p.i); break;
  case 0x0837: case 0x2A53: p->p.strike = toggle(op[0], p->p.strike); break;
  case 0x083A: p->p.smallcaps = toggle(op[0], p->p.smallcaps); break;
  case 0x083C: p->p.hidden = toggle(op[0], p->p.hidden); break;
  case 0x0800: p->deleted = op[0] == 1; break;
  case 0x0855: p->special = op[0] == 1; break;
  case 0x6A03: p->pic = (int)rd32(op); break;
  case 0x2A3E: {
    static const char *u[] = {"none", "single", "words", "double", "dotted", NULL, "thick", "dash"};
    p->p.u = g_intern_string(op[0] < 8 && u[op[0]] ? u[op[0]] : "single");
    break;
  }
  case 0x4A43: p->p.sz = rd16(op); break;
  case 0x2A42: { const char *h = ico_hex(op[0]); if (h) p->p.color = g_intern_string(h); break; }
  case 0x6870:
    if (!(op[3] & 0xFF)) { char h[8]; g_snprintf(h, 8, "%02X%02X%02X", op[0], op[1], op[2]); p->p.color = g_intern_string(h); }
    break;
  case 0x2A48: p->p.valign = op[0] == 1 ? 1 : op[0] == 2 ? 2 : 0; break;
  case 0x2A0C: p->hl = ico_hl(op[0]); break;
  case 0x4A4F: {
    int f = rd16(op);
    if (f < c->nfonts && c->fonts[f]) p->font_name = c->fonts[f];
    break;
  }
  case 0x2403: case 0x2461: p->p.jc = op[0] == 4 ? 3 : MIN(op[0], 3); break;
  case 0x840F: case 0x845E: p->p.ind_l = (gint16)rd16(op); p->has_ind = TRUE; break;
  case 0x840E: case 0x845D: p->p.ind_r = (gint16)rd16(op); p->has_ind = TRUE; break;
  case 0x8411: case 0x8460: p->p.ind_f = (gint16)rd16(op); p->has_ind = TRUE; break;
  case 0xA413: p->p.sb = rd16(op); p->has_sp = TRUE; break;
  case 0xA414: p->p.sa = rd16(op); p->has_sp = TRUE; break;
  case 0x6412: {
    int line = (gint16)rd16(op), mult = rd16(op + 2);
    if (mult) { p->p.line = line; p->p.rule = 0; }
    else if (line < 0) { p->p.line = -line; p->p.rule = 1; }
    else { p->p.line = line; p->p.rule = 2; }
    p->has_sp = TRUE;
    break;
  }
  case 0x2416: p->in_table = op[0] != 0; break;
  case 0x2417: p->ttp = op[0] != 0; break;
  case 0x6649: if (rd32(op) > 0) p->in_table = TRUE; break;
  case 0x260A: p->p.ilvl = op[0]; break;
  case 0x460B: p->p.num_id = rd16(op) == 0x7FF ? 0 : rd16(op); break;
  case 0x2407: p->p.page_before = op[0] != 0; break;
  case 0x4600: p->istd = rd16(op); break;
  case 0xD608: p->tdef = op; p->tdef_len = len; break;
  case 0xD605: case 0xD613: p->tborders = op; p->tborders_len = len; break;
  case 0x9407: p->row_h = (gint16)rd16(op); break;
  default: break;
  }
}

typedef struct { const guint8 *base; int csw, cslw, nfc; const guint8 *lw, *fcl; } Fib;

static gboolean fib_get(Fib *f, int i, guint32 *fc, guint32 *lcb) {
  if (i >= f->nfc) return FALSE;
  *fc = rd32(f->fcl + i * 8);
  *lcb = rd32(f->fcl + i * 8 + 4);
  return *lcb > 0;
}

static void read_fkps(Doc *c, Fib *f, int idx, gboolean para) {
  guint32 fc, lcb;
  GArray *out = para ? c->papx : c->chpx;
  if (!fib_get(f, idx, &fc, &lcb) || fc + lcb > c->tb_n || lcb < 4) return;
  const guint8 *plc = c->tb + fc;
  int n = (lcb - 4) / 8;
  for (int i = 0; i < n; i++) {
    guint32 pn = rd32(plc + (n + 1) * 4 + i * 4) & 0x3FFFFF;
    if ((gsize)(pn + 1) * 512 > c->wd_n) continue;
    const guint8 *page = c->wd + pn * 512;
    int crun = page[511];
    if ((crun + 1) * 4 + crun * (para ? 13 : 1) > 511) continue;
    for (int k = 0; k < crun; k++) {
      Run r = {rd32(page + k * 4), rd32(page + (k + 1) * 4), NULL, 0};
      if (para) {
        int bo = page[(crun + 1) * 4 + k * 13];
        if (bo) {
          const guint8 *p = page + bo * 2;
          if (p[0] == 0) { r.gp = p + 2; r.len = p[1] * 2; }
          else { r.gp = p + 1; r.len = p[0] * 2 - 1; }
          if (r.gp + r.len > page + 512) r.len = MAX(0, (int)(page + 512 - r.gp));
        }
      } else {
        int bo = page[(crun + 1) * 4 + k];
        if (bo) {
          const guint8 *p = page + bo * 2;
          r.gp = p + 1;
          r.len = p[0];
          if (r.gp + r.len > page + 512) r.len = MAX(0, (int)(page + 512 - r.gp));
        }
      }
      g_array_append_val(out, r);
    }
  }
}

static Run *find_run(GArray *a, guint32 fc, guint *hint) {
  if (!a->len) return NULL;
  if (*hint < a->len) {
    Run *r = &g_array_index(a, Run, *hint);
    if (fc >= r->fc0 && fc < r->fc1) return r;
    if (*hint + 1 < a->len) {
      r = &g_array_index(a, Run, *hint + 1);
      if (fc >= r->fc0 && fc < r->fc1) { (*hint)++; return r; }
    }
  }
  guint lo = 0, hi = a->len;
  while (lo < hi) {
    guint mid = (lo + hi) / 2;
    Run *r = &g_array_index(a, Run, mid);
    if (fc < r->fc0) hi = mid;
    else if (fc >= r->fc1) lo = mid + 1;
    else { *hint = mid; return r; }
  }
  return NULL;
}

static void read_fonts(Doc *c, Fib *f) {
  guint32 fc, lcb;
  if (!fib_get(f, 15, &fc, &lcb) || fc + lcb > c->tb_n) return;
  const guint8 *p = c->tb + fc, *end = p + lcb;
  int n = rd16(p), off = 4;
  if (rd16(p) == 0xFFFF) { n = rd16(p + 2); off = 6; }
  c->fonts = g_new0(char *, n + 1);
  c->nfonts = n;
  p += off;
  for (int i = 0; i < n && p < end; i++) {
    int cb = p[0];
    if (cb >= 39 && p + 1 + cb <= end) {
      const guint8 *nm = p + 1 + 39;
      int chars = 0;
      while (nm + chars * 2 + 1 < p + 1 + cb && rd16(nm + chars * 2)) chars++;
      gunichar2 *u = g_new(gunichar2, chars + 1);
      for (int k = 0; k < chars; k++) u[k] = rd16(nm + k * 2);
      c->fonts[i] = g_utf16_to_utf8(u, chars, NULL, NULL, NULL);
      g_free(u);
    }
    p += 1 + cb;
  }
}

static GtkTextTag *font_tag(WDoc *d, const char *name) {
  char *e = g_markup_escape_text(name, -1);
  char *raw = g_strdup_printf("<w:rFonts w:ascii=\"%s\" w:hAnsi=\"%s\" w:cs=\"%s\"/>", e, e, e);
  GtkTextTag *t = wt_font(d, raw, g_intern_string(name));
  g_free(raw);
  g_free(e);
  return t;
}

static void read_styles(Doc *c, Fib *f) {
  WDoc *d = c->d;
  guint32 fc, lcb;
  d->defaults.sz = 20;
  d->defaults.font = g_intern_string("Times New Roman");
  if (!fib_get(f, 1, &fc, &lcb) || fc + lcb > c->tb_n) return;
  const guint8 *p = c->tb + fc, *end = p + lcb;
  int cbStshi = rd16(p);
  int cstd = rd16(p + 2), cbBase = rd16(p + 4);
  if (cbStshi >= 18) {
    int ftc = rd16(p + 2 + 12);
    if (ftc < c->nfonts && c->fonts[ftc]) d->defaults.font = g_intern_string(c->fonts[ftc]);
  }
  c->nstd = cstd;
  c->sid = g_new0(char *, cstd + 1);
  c->upx = g_new0(StyleUpx, cstd + 1);
  int *base = g_new0(int, cstd + 1), *next = g_new0(int, cstd + 1);
  const guint8 *q = p + 2 + cbStshi;
  for (int istd = 0; istd < cstd && q + 2 <= end; istd++) {
    int cb = rd16(q);
    q += 2;
    const guint8 *std = q;
    q += cb;
    if (!cb || q > end || cb < cbBase + 2) continue;
    int sti = rd16(std) & 0x0FFF;
    int stk = rd16(std + 2) & 0xF;
    base[istd] = rd16(std + 2) >> 4;
    next[istd] = rd16(std + 4) >> 4;
    int cupx = rd16(std + 4) & 0xF;
    if (stk != 1) continue;
    const guint8 *nm = std + cbBase;
    int cch = rd16(nm);
    if (nm + 2 + cch * 2 > q) continue;
    gunichar2 *u = g_new(gunichar2, cch + 1);
    for (int k = 0; k < cch; k++) u[k] = rd16(nm + 2 + k * 2);
    char *name = g_utf16_to_utf8(u, cch, NULL, NULL, NULL);
    g_free(u);
    char *id;
    const char *ename = name;
    if (sti == 0) { id = g_strdup("Normal"); ename = "Normal"; }
    else if (sti >= 1 && sti <= 9) { id = g_strdup_printf("Heading%d", sti); }
    else if (sti == 62) { id = g_strdup("Title"); ename = "Title"; }
    else id = g_strdup_printf("s%d", istd);
    char hn[16];
    if (sti >= 1 && sti <= 9) { g_snprintf(hn, sizeof hn, "heading %d", sti); ename = hn; }
    if (g_hash_table_contains(d->styles, id)) { g_free(id); id = g_strdup_printf("s%d", istd); }
    WStyle *st = ws_add(d, id, ename ? ename : id, WS_PARA);
    if (sti == 0) st->is_default = TRUE;
    c->sid[istd] = id;
    Props pr;
    props_init(&pr);
    const guint8 *u2 = nm + 2 + (cch + 1) * 2;
    for (int k = 0; k < cupx && k < 2; k++) {
      if ((u2 - std) & 1) u2++;
      if (u2 + 2 > q) break;
      int cbu = rd16(u2);
      const guint8 *dat = u2 + 2;
      if (dat + cbu > q) break;
      if (k == 0 && cbu >= 2) c->upx[istd] = (StyleUpx){dat + 2, cbu - 2, base[istd]};
      if (k == 0 && cbu >= 2) each_sprm(c, dat + 2, cbu - 2, on_sprm, &pr);
      else if (k == 1) each_sprm(c, dat, cbu, on_sprm, &pr);
      u2 = dat + cbu;
    }
    if (pr.font_name) pr.p.font = g_intern_string(pr.font_name);
    st->own = pr.p;
    if (sti >= 1 && sti <= 3 && !st->own.sz) st->own.sz = sti == 1 ? 32 : sti == 2 ? 28 : 26;
    if (sti >= 1 && sti <= 9 && st->own.b < 0) st->own.b = 1;
    g_free(name);
  }
  for (int istd = 0; istd < cstd; istd++) {
    if (!c->sid[istd]) continue;
    WStyle *st = g_hash_table_lookup(d->styles, c->sid[istd]);
    if (base[istd] < cstd && c->sid[base[istd]] && base[istd] != istd) st->based = g_strdup(c->sid[base[istd]]);
    if (next[istd] < cstd && c->sid[next[istd]]) st->next = g_strdup(c->sid[next[istd]]);
  }
  g_free(base);
  g_free(next);
  if (g_hash_table_contains(d->styles, "Normal")) d->def_pstyle = g_strdup("Normal");
}

static int nfc_fmt(int nfc) {
  switch (nfc) {
  case 0: return NF_DECIMAL;
  case 1: return NF_UROMAN;
  case 2: return NF_LROMAN;
  case 3: return NF_ULETTER;
  case 4: return NF_LLETTER;
  case 22: return NF_DECZERO;
  case 23: return NF_BULLET;
  case 255: return NF_NONE;
  default: return NF_DECIMAL;
  }
}

static void read_lists(Doc *c, Fib *f) {
  WDoc *d = c->d;
  guint32 fc, lcb, fc2, lcb2;
  if (!fib_get(f, 73, &fc, &lcb) || !fib_get(f, 74, &fc2, &lcb2) || fc + lcb > c->tb_n || fc2 + lcb2 > c->tb_n) return;
  if (!d->absnums) { d->absnums = g_hash_table_new(NULL, NULL); d->nums = g_hash_table_new(NULL, NULL); }
  const guint8 *p = c->tb + fc, *end = p + lcb;
  int n = rd16(p);
  const guint8 *lstf = p + 2, *q = lstf + n * 28;
  GHashTable *by_lsid = g_hash_table_new(NULL, NULL);
  for (int i = 0; i < n && q < end; i++) {
    const guint8 *ls = lstf + i * 28;
    if (ls + 28 > end) break;
    guint32 lsid = rd32(ls);
    int nlvl = (ls[26] & 1) ? 1 : 9;
    WAbsNum *a = g_new0(WAbsNum, 1);
    a->id = i + 1;
    for (int l = 0; l < 9; l++) {
      a->lvl[l].start = 1; a->lvl[l].fmt = NF_DECIMAL; a->lvl[l].b = -1;
      a->lvl[l].ind_l = 720 * (l + 1); a->lvl[l].ind_hang = 360;
      a->lvl[l].text = g_strdup_printf("%%%d.", l + 1);
    }
    for (int l = 0; l < nlvl && q + 28 <= end; l++) {
      WLvl *v = &a->lvl[l];
      v->start = (int)rd32(q);
      v->fmt = nfc_fmt(q[4]);
      v->jc = q[5] & 3;
      v->suff = q[15] == 0 ? 0 : q[15] == 1 ? 1 : 2;
      int cbChpx = q[24], cbPapx = q[25];
      const guint8 *gp = q + 28;
      Props pp, cp;
      props_init(&pp);
      props_init(&cp);
      if (gp + cbPapx + cbChpx > end) break;
      each_sprm(c, gp, cbPapx, on_sprm, &pp);
      each_sprm(c, gp + cbPapx, cbChpx, on_sprm, &cp);
      if (pp.p.ind_l != WUNSET) v->ind_l = pp.p.ind_l;
      if (pp.p.ind_f != WUNSET) v->ind_hang = pp.p.ind_f < 0 ? -pp.p.ind_f : 0;
      if (cp.font_name) v->font = g_intern_string(cp.font_name);
      if (cp.p.b >= 0) v->b = cp.p.b;
      const guint8 *xs = gp + cbPapx + cbChpx;
      if (xs + 2 > end) break;
      int cch = rd16(xs);
      if (xs + 2 + cch * 2 > end) break;
      GString *t = g_string_new(NULL);
      for (int k = 0; k < cch; k++) {
        gunichar ch = rd16(xs + 2 + k * 2);
        if (ch < 9) g_string_append_printf(t, "%%%d", ch + 1);
        else g_string_append_unichar(t, ch);
      }
      g_free(v->text);
      v->text = g_string_free(t, FALSE);
      q = xs + 2 + cch * 2;
    }
    g_hash_table_insert(d->absnums, GINT_TO_POINTER(a->id), a);
    g_hash_table_insert(by_lsid, GUINT_TO_POINTER(lsid), a);
    d->next_abs = MAX(d->next_abs, a->id);
  }
  const guint8 *l = c->tb + fc2;
  int nlfo = (int)rd32(l);
  for (int i = 0; i < nlfo && l + 4 + (i + 1) * 16 <= c->tb + fc2 + lcb2; i++) {
    guint32 lsid = rd32(l + 4 + i * 16);
    WAbsNum *a = g_hash_table_lookup(by_lsid, GUINT_TO_POINTER(lsid));
    if (!a) continue;
    WNum *num = g_new0(WNum, 1);
    num->id = i + 1;
    num->abs = a;
    for (int k = 0; k < 9; k++) num->start_override[k] = WUNSET;
    g_hash_table_insert(d->nums, GINT_TO_POINTER(num->id), num);
    d->next_num = MAX(d->next_num, num->id);
  }
  g_hash_table_unref(by_lsid);
}

static void sect_sprm(Doc *c, guint16 s, const guint8 *op, int len, gpointer data) {
  WSectNew *n = data;
  static const char *fmt[] = {NULL, "upperRoman", "lowerRoman", "upperLetter", "lowerLetter"};
  switch (s) {
  case 0xB01F: n->w = rd16(op); break;
  case 0xB020: n->h = rd16(op); break;
  case 0xB021: n->l = rd16(op); break;
  case 0xB022: n->r = rd16(op); break;
  case 0x9023: n->t = ABS((gint16)rd16(op)); break;
  case 0x9024: n->b = ABS((gint16)rd16(op)); break;
  case 0xB017: n->hdr = rd16(op); break;
  case 0xB018: n->ftr = rd16(op); break;
  case 0x3009: n->type = op[0] == 0 ? 1 : op[0] == 1 ? 4 : op[0] == 3 ? 3 : op[0] == 4 ? 2 : 0; break;
  case 0x300A: n->title = op[0] != 0; break;
  case 0x500B: n->ncol = CLAMP(rd16(op) + 1, 1, 12); break;
  case 0x900C: n->gap = rd16(op); break;
  case 0x3019: n->line = op[0] != 0; break;
  case 0x301D: n->land = op[0] == 2; break;
  case 0x300E: n->fmt = op[0] < 5 ? fmt[op[0]] : NULL; break;
  case 0x3011: if (op[0] && n->start < 0) n->start = 1; break;
  case 0x501C: n->start = rd16(op); break;
  default: break;
  }
}

static GArray *read_sections(Doc *c, Fib *f, GArray *ends) {
  GArray *out = g_array_new(FALSE, FALSE, sizeof(WSectNew));
  guint32 fc, lcb;
  int n = fib_get(f, 6, &fc, &lcb) && fc + (gsize)lcb <= c->tb_n && lcb >= 20 ? (lcb - 4) / 16 : 0;
  for (int i = 0; i < MAX(1, n); i++) {
    WSectNew s;
    wd_sect_init(&s);
    guint32 end = G_MAXUINT32;
    if (n) {
      const guint8 *plc = c->tb + fc, *sed = plc + (n + 1) * 4 + i * 12;
      end = rd32(plc + (i + 1) * 4);
      guint32 at = rd32(sed + 2);
      gsize cb = at != 0xFFFFFFFF && (gsize)at + 2 <= c->wd_n ? rd16(c->wd + at) : 0;
      if (cb && at + 2 + cb <= c->wd_n) each_sprm(c, c->wd + at + 2, cb, sect_sprm, &s);
    }
    if (s.start >= 0 && !n) s.start = -1;
    g_array_append_val(out, s);
    g_array_append_val(ends, end);
  }
  return out;
}

static gunichar cp1252(guint8 b) {
  static const guint16 t[32] = {0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
                                0x2039, 0x0152, 0x8D, 0x017D, 0x8F, 0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
                                0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178};
  return b >= 0x80 && b < 0xA0 ? t[b - 0x80] : b;
}

static gboolean read_text(Doc *c, Fib *f, guint32 ccp) {
  guint32 fc, lcb;
  if (!fib_get(f, 33, &fc, &lcb) || fc + lcb > c->tb_n) return FALSE;
  const guint8 *p = c->tb + fc, *end = p + lcb;
  while (p < end && *p == 1) p += 3 + rd16(p + 1);
  if (p >= end || *p != 2) return FALSE;
  guint32 plen = rd32(p + 1);
  const guint8 *plc = p + 5;
  if (plc + plen > end) return FALSE;
  int n = (plen - 4) / 12;
  c->chars = g_array_sized_new(FALSE, FALSE, sizeof(Ch), ccp);
  for (int i = 0; i < n; i++) {
    guint32 cp0 = rd32(plc + i * 4), cp1 = rd32(plc + (i + 1) * 4);
    const guint8 *pcd = plc + (n + 1) * 4 + i * 8;
    guint32 raw = rd32(pcd + 2);
    gboolean comp = (raw & 0x40000000) != 0;
    guint32 pfc = comp ? (raw & 0x3FFFFFFF) / 2 : raw;
    for (guint32 cp = cp0; cp < cp1 && cp < ccp; cp++) {
      Ch ch;
      ch.cp = cp;
      if (comp) {
        ch.fc = pfc + (cp - cp0);
        if (ch.fc >= c->wd_n) break;
        ch.c = cp1252(c->wd[ch.fc]);
      } else {
        ch.fc = pfc + (cp - cp0) * 2;
        if (ch.fc + 1 >= c->wd_n) break;
        ch.c = rd16(c->wd + ch.fc);
        if (ch.c >= 0xD800 && ch.c < 0xDC00 && cp + 1 < cp1 && ch.fc + 3 < c->wd_n) {
          gunichar lo = rd16(c->wd + ch.fc + 2);
          if (lo >= 0xDC00 && lo < 0xE000) {
            ch.c = 0x10000 + ((ch.c - 0xD800) << 10) + (lo - 0xDC00);
            g_array_append_val(c->chars, ch);
            cp++;
            continue;
          }
        }
        if (ch.c >= 0xD800 && ch.c < 0xE000) ch.c = 0xFFFD;
      }
      g_array_append_val(c->chars, ch);
    }
  }
  return TRUE;
}

#define MAXT 24

typedef struct { GtkTextTag *t[MAXT]; int n; Props pr; } TagSet;

static TagSet *run_tags(Doc *c, Run *r) {
  gpointer key = r ? (gpointer)r->gp : NULL;
  GHashTable *cache = c->cache;
  char k2[32];
  g_snprintf(k2, sizeof k2, "%p", key);
  TagSet *ts = g_hash_table_lookup(cache, k2);
  if (ts) return ts;
  ts = g_new0(TagSet, 1);
  props_init(&ts->pr);
  if (r && r->gp) each_sprm(c, r->gp, r->len, on_sprm, &ts->pr);
  WDoc *d = c->d;
  WProps *p = &ts->pr.p;
  if (ts->pr.font_name) ts->t[ts->n++] = font_tag(d, ts->pr.font_name);
  if (p->b >= 0) ts->t[ts->n++] = wt_bool(d, WK_BOLD, p->b);
  if (p->i >= 0) ts->t[ts->n++] = wt_bool(d, WK_ITALIC, p->i);
  if (p->strike >= 0) ts->t[ts->n++] = wt_bool(d, WK_STRIKE, p->strike);
  if (p->smallcaps >= 0) ts->t[ts->n++] = wt_bool(d, WK_SMALLCAPS, p->smallcaps);
  if (p->hidden >= 0) ts->t[ts->n++] = wt_bool(d, WK_HIDDEN, p->hidden);
  if (p->u) ts->t[ts->n++] = wt_str(d, WK_UNDERLINE, p->u);
  if (p->color) ts->t[ts->n++] = wt_str(d, WK_COLOR, p->color);
  if (ts->pr.hl) ts->t[ts->n++] = wt_str(d, WK_HIGHLIGHT, ts->pr.hl);
  if (p->sz) ts->t[ts->n++] = wt_int(d, WK_SIZE, p->sz);
  if (p->valign > 0) ts->t[ts->n++] = wt_int(d, WK_VALIGN, p->valign);
  g_hash_table_insert(cache, g_strdup(k2), ts);
  return ts;
}

static WObj *picture(Doc *c, int off) {
  if (!c->data || off < 0 || (gsize)off + 0x44 > c->data_n) return NULL;
  const guint8 *p = c->data + off;
  guint32 lcb = rd32(p);
  int cbh = rd16(p + 4);
  if (lcb < 0x44 || off + (gsize)lcb > c->data_n) return NULL;
  int dxa = (gint16)rd16(p + 0x1C), dya = (gint16)rd16(p + 0x1E);
  int mx = rd16(p + 0x20), my = rd16(p + 0x22);
  const guint8 *s = p + cbh, *e = p + lcb, *img = NULL;
  const char *ext = NULL;
  for (const guint8 *q = s; q + 8 < e; q++) {
    if (q[0] == 0x89 && !memcmp(q + 1, "PNG\r\n", 5)) { img = q; ext = "png"; break; }
    if (q[0] == 0xFF && q[1] == 0xD8 && q[2] == 0xFF) { img = q; ext = "jpeg"; break; }
  }
  if (!img) return NULL;
  WObj *o = wo_new(WO_IMAGE);
  o->img = g_bytes_new(img, e - img);
  o->img_ext = g_strdup(ext);
  o->in_run = TRUE;
  if (mx <= 0) mx = 1000;
  if (my <= 0) my = 1000;
  o->g.cx = (int)(dxa * (mx / 1000.0) * 635);
  o->g.cy = (int)(dya * (my / 1000.0) * 635);
  if (o->g.cx <= 0 || o->g.cy <= 0) {
    GdkPixbufLoader *l = gdk_pixbuf_loader_new();
    gdk_pixbuf_loader_write(l, img, e - img, NULL);
    gdk_pixbuf_loader_close(l, NULL);
    GdkPixbuf *pb = gdk_pixbuf_loader_get_pixbuf(l);
    o->g.cx = pb ? gdk_pixbuf_get_width(pb) * 9525 : 914400;
    o->g.cy = pb ? gdk_pixbuf_get_height(pb) * 9525 : 914400;
    g_object_unref(l);
  }
  return o;
}

typedef struct { gboolean instr, skip; GString *code; char *link; } Field;

static char *field_link(const char *code) {
  const char *h = strstr(code, "HYPERLINK");
  if (!h) return NULL;
  h += 9;
  const char *q = strchr(h, '"');
  char *url = NULL;
  if (q) {
    const char *e = strchr(q + 1, '"');
    if (e) url = g_strndup(q + 1, e - q - 1);
  } else {
    while (*h == ' ') h++;
    const char *e = h;
    while (*e && *e != ' ') e++;
    if (e > h) url = g_strndup(h, e - h);
  }
  const char *l = strstr(code, "\\l");
  if (!url && l) {
    const char *q2 = strchr(l, '"');
    const char *e = q2 ? strchr(q2 + 1, '"') : NULL;
    if (e) { char *a = g_strndup(q2 + 1, e - q2 - 1); url = g_strdup_printf("#%s", a); g_free(a); }
  }
  return url;
}

static Ref *ref_at(Doc *c, guint32 cp) {
  for (guint i = 0; i < c->refs->len; i++) { Ref *r = &g_array_index(c->refs, Ref, i); if (r->cp == cp) return r; }
  return NULL;
}

static void note_text(Doc *c, WBuild *wb, Ref *r, GtkTextTag **tags, int n);

static void emit_runs(Doc *c, WBuild *wb, guint i0, guint i1, GPtrArray *fields) {
  WDoc *d = c->d;
  guint hint = 0;
  GString *text = g_string_new(NULL);
  TagSet *cur = NULL;
  GtkTextTag *tags[MAXT + 1];
  const char *cur_link = NULL;
  int ntags = 0;
  gboolean main = wb->b == d->buf || (!d->build_part && c->refs->len), ref_marks = FALSE;
  for (guint i = 0; i < c->refs->len; i++) if (g_array_index(c->refs, Ref, i).own) ref_marks = TRUE;
#define FLUSH() if (text->len) { wb_text(wb, text->str, text->len, tags, ntags); g_string_truncate(text, 0); }
  for (guint i = i0; i < i1; i++) {
    Ch *ch = &g_array_index(c->chars, Ch, i);
    gunichar u = ch->c;
    if (u == 0x13) { Field *f = g_new0(Field, 1); f->instr = TRUE; f->code = g_string_new(NULL); g_ptr_array_add(fields, f); continue; }
    if (u == 0x14 && fields->len) {
      Field *f = g_ptr_array_index(fields, fields->len - 1);
      f->instr = FALSE;
      f->link = field_link(f->code->str);
      int kind = wd_field_kind(f->code->str);
      gboolean shown = TRUE;
      for (guint k = 0; k + 1 < fields->len; k++) if (((Field *)fields->pdata[k])->instr || ((Field *)fields->pdata[k])->skip) shown = FALSE;
      if (kind && shown) {
        FLUSH();
        TagSet *ts = run_tags(c, find_run(c->chpx, ch->fc, &hint));
        WObj *o = wd_field_new(kind);
        wb_obj(wb, o, ts->t, ts->n);
        wo_unref(o);
        f->skip = TRUE;
      }
      continue;
    }
    if (u == 0x15 && fields->len) { g_ptr_array_remove_index(fields, fields->len - 1); continue; }
    gboolean skip = FALSE;
    const char *link = NULL;
    for (guint k = 0; k < fields->len; k++) {
      Field *f = fields->pdata[k];
      if (f->skip) skip = TRUE;
      if (f->instr) { skip = TRUE; if (k == fields->len - 1) g_string_append_unichar(f->code, u); }
      if (f->link) link = f->link;
    }
    if (skip) continue;
    Run *r = find_run(c->chpx, ch->fc, &hint);
    TagSet *ts = run_tags(c, r);
    if (ts->pr.deleted) continue;
    if (ts != cur || link != cur_link) {
      FLUSH();
      cur = ts;
      cur_link = link;
      ntags = 0;
      if (link) tags[ntags++] = wt_str(d, WK_LINK, link);
      for (int k = 0; k < ts->n; k++) tags[ntags++] = ts->t[k];
    }
    Ref *ref = main && c->refs->len && (u == 0x02 || ref_marks) ? ref_at(c, ch->cp) : NULL;
    if (ref && !ref->n) { FLUSH(); note_text(c, wb, ref, tags, ntags); }
    switch (u) {
    case 0x08: if (ts->pr.special) d->lost |= WL_SHAPES; break;
    case 0x01:
      if (ts->pr.special && ts->pr.pic >= 0) {
        WObj *o = picture(c, ts->pr.pic);
        if (o) { FLUSH(); wb_obj(wb, o, tags, ntags); wo_unref(o); }
        else d->lost |= WL_PICTURES;
      }
      break;
    case 0x0B: g_string_append(text, "\xe2\x80\xa8"); break;
    case 0x0C:
      if (wb->b == d->buf) { FLUSH(); wb_pagebreak(wb, 0); }
      break;
    case 0x1E: g_string_append(text, "\xe2\x80\x91"); break;
    case 0x1F: g_string_append(text, "\xc2\xad"); break;
    case 0x09: g_string_append_c(text, '\t'); break;
    case 0xA0: g_string_append(text, "\xc2\xa0"); break;
    default:
      if (u >= 0x20 && u != 0xFFFC) g_string_append_unichar(text, u);
    }
  }
  FLUSH();
#undef FLUSH
  g_string_free(text, TRUE);
}

static void para_props(Doc *c, Ch *term, Props *pp) {
  props_init(pp);
  guint hint = 0;
  Run *r = find_run(c->papx, term->fc, &hint);
  if (r && r->gp && r->len >= 2) {
    pp->istd = rd16(r->gp);
    int chain[16], n = 0;
    for (int k = pp->istd; c->upx && k < c->nstd && c->sid[k] && n < 16; k = c->upx[k].base) { chain[n++] = k; if (c->upx[k].base == k) break; }
    while (n-- > 0) if (c->upx[chain[n]].gp) each_sprm(c, c->upx[chain[n]].gp, c->upx[chain[n]].len, tabs_sprm, pp);
    each_sprm(c, r->gp + 2, r->len - 2, on_sprm, pp);
  }
}

static void emit_para(Doc *c, WBuild *wb, guint i0, guint i1, Props *pp, GPtrArray *fields) {
  WDoc *d = c->d;
  GtkTextTag *pt[12];
  int np = 0;
  const char *sid = pp->istd < c->nstd && c->sid[pp->istd] ? c->sid[pp->istd] : ws_default_para(d);
  pt[np++] = wt_str(d, WK_PSTYLE, sid);
  WProps *p = &pp->p;
  if (p->jc >= 0) pt[np++] = wt_int(d, WK_JC, p->jc);
  if (pp->has_ind) pt[np++] = wt_ind(d, p->ind_l, p->ind_r, p->ind_f);
  if (pp->has_sp) pt[np++] = wt_spacing(d, p->sb, p->sa, p->line, p->rule);
  if (p->num_id != WUNSET) pt[np++] = wt_num(d, wn_get(d, p->num_id) ? p->num_id : 0, p->ilvl == WUNSET ? 0 : p->ilvl);
  if (p->page_before == 1) pt[np++] = wt_str(d, WK_PEXTRA, "pageBreakBefore\x02<w:pageBreakBefore/>");
  if (pp->ntab) pt[np++] = wd_tabs_tag(d, pp->tabs, pp->ntab, 0);
  emit_runs(c, wb, i0, i1, fields);
  wb_para(wb, pt, np, NULL, 0);
}

typedef struct {
  WTable *t;
  WRow *row;
  WCell *cell;
  WBuild cb;
  GPtrArray *centers;
  GPtrArray *tcs;
} TB;

static int brc80(const guint8 *b, const char **col) {
  if (rd32(b) == 0xFFFFFFFF) return -1;
  if (!b[1] || b[1] == 0xFF) return 0;
  *col = ico_hex(b[2]);
  return MAX(2, b[0]);
}

static void bdr_xml(GString *s, const char *name, int w, const char *col) {
  if (w < 0) return;
  if (!w) g_string_append_printf(s, "<w:%s w:val=\"nil\"/>", name);
  else g_string_append_printf(s, "<w:%s w:val=\"single\" w:sz=\"%d\" w:space=\"0\" w:color=\"%s\"/>", name, w, col ? col : "auto");
}

static void row_end(Doc *c, TB *tb, Props *pp) {
  if (!tb->row) { tb->row = g_new0(WRow, 1); tb->row->cells = g_ptr_array_new(); }
  if (tb->cell) { wb_done(&tb->cb); g_ptr_array_add(tb->row->cells, tb->cell); tb->cell = NULL; }
  WRow *row = tb->row;
  GArray *ctr = g_array_new(FALSE, FALSE, sizeof(int));
  if (pp->tdef && pp->tdef_len > 3) {
    int itc = pp->tdef[2];
    const guint8 *x = pp->tdef + 3;
    if (3 + (itc + 1) * 2 <= pp->tdef_len) {
      for (int k = 0; k <= itc; k++) { int v = (gint16)rd16(x + k * 2); g_array_append_val(ctr, v); }
      const guint8 *tc = x + (itc + 1) * 2;
      for (int k = 0; k < itc && k < (int)row->cells->len && tc + (k + 1) * 20 <= pp->tdef + pp->tdef_len; k++) {
        WCell *cl = row->cells->pdata[k];
        const guint8 *t = tc + k * 20;
        int fl = rd16(t);
        int vm = (fl >> 5) & 3;
        cl->vmerge = vm == 3 ? 1 : vm == 1 ? 2 : 0;
        cl->valign = (fl >> 7) & 3;
        for (int b = 0; b < 4; b++) cl->bdr[b] = brc80(t + 4 + b * 4, &cl->bdr_col[b]);
      }
    }
  }
  if (pp->tborders && !tb->t->rows->len) {
    for (int b = 0; b < 6 && (b + 1) * 4 <= pp->tborders_len; b++) {
      if (pp->tborders_len >= 48) {
        const guint8 *x = pp->tborders + 1 + b * 8;
        if (x + 8 > pp->tborders + pp->tborders_len) break;
        tb->t->bdr[b] = !x[5] || x[5] == 0xFF ? 0 : MAX(2, x[4]);
        if (!(x[3] & 0xFF)) { char h[8]; g_snprintf(h, 8, "%02X%02X%02X", x[0], x[1], x[2]); tb->t->bdr_col[b] = g_intern_string(h); }
      } else {
        const guint8 *x = pp->tborders + 1 + b * 4;
        if (x + 4 > pp->tborders + pp->tborders_len) break;
        int w = brc80(x, &tb->t->bdr_col[b]);
        tb->t->bdr[b] = MAX(0, w);
      }
    }
  }
  if (pp->row_h) { if (pp->row_h < 0) row->exact_h = -pp->row_h; else row->min_h = pp->row_h; }
  g_ptr_array_add(tb->t->rows, row);
  g_ptr_array_add(tb->centers, ctr);
  tb->row = NULL;
}

static int near_idx(GArray *grid, int v) {
  int best = 0, bd = G_MAXINT;
  for (guint i = 0; i < grid->len; i++) {
    int dd = ABS(g_array_index(grid, int, i) - v);
    if (dd < bd) { bd = dd; best = i; }
  }
  return best;
}

static gint icmp(gconstpointer a, gconstpointer b) { return *(const int *)a - *(const int *)b; }

static void table_end(Doc *c, WBuild *wb, TB *tb) {
  WDoc *d = c->d;
  if (!tb->t) return;
  if (tb->cell || tb->row) { Props pp; props_init(&pp); row_end(c, tb, &pp); }
  WTable *t = tb->t;
  GArray *grid = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint r = 0; r < tb->centers->len; r++) {
    GArray *ctr = tb->centers->pdata[r];
    for (guint k = 0; k < ctr->len; k++) {
      int v = g_array_index(ctr, int, k);
      gboolean have = FALSE;
      for (guint j = 0; j < grid->len; j++) if (ABS(g_array_index(grid, int, j) - v) < 30) have = TRUE;
      if (!have) g_array_append_val(grid, v);
    }
  }
  g_array_sort(grid, icmp);
  int text_w = d->pg_w - d->mar_l - d->mar_r;
  if (grid->len < 2) {
    int ncol = 1;
    for (guint r = 0; r < t->rows->len; r++) ncol = MAX(ncol, (int)((WRow *)t->rows->pdata[r])->cells->len);
    g_array_set_size(grid, 0);
    for (int k = 0; k <= ncol; k++) { int v = text_w * k / ncol; g_array_append_val(grid, v); }
  }
  for (guint k = 0; k + 1 < grid->len; k++) {
    int w = g_array_index(grid, int, k + 1) - g_array_index(grid, int, k);
    g_array_append_val(t->cols, w);
  }
  t->ind = g_array_index(grid, int, 0) + 108;
  gboolean any_bdr = FALSE;
  for (int b = 0; b < 6; b++) if (t->bdr[b]) any_bdr = TRUE;
  for (guint r = 0; r < t->rows->len; r++) {
    WRow *row = t->rows->pdata[r];
    GArray *ctr = r < tb->centers->len ? tb->centers->pdata[r] : NULL;
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *cl = row->cells->pdata[k];
      if (ctr && k + 1 < ctr->len) {
        int a = near_idx(grid, g_array_index(ctr, int, k)), z = near_idx(grid, g_array_index(ctr, int, k + 1));
        cl->span = MAX(1, z - a);
      }
      for (int b = 0; b < 4; b++) if (cl->bdr[b] > 0) any_bdr = TRUE;
      int w = 0;
      if (ctr && k + 1 < ctr->len) w = g_array_index(ctr, int, k + 1) - g_array_index(ctr, int, k);
      GString *x = g_string_new("<w:tcPr>");
      g_string_append_printf(x, "<w:tcW w:w=\"%d\" w:type=\"dxa\"/>", MAX(0, w));
      if (cl->span > 1) g_string_append_printf(x, "<w:gridSpan w:val=\"%d\"/>", cl->span);
      if (cl->vmerge) g_string_append(x, cl->vmerge == 1 ? "<w:vMerge w:val=\"restart\"/>" : "<w:vMerge/>");
      if (cl->bdr[0] >= 0 || cl->bdr[1] >= 0 || cl->bdr[2] >= 0 || cl->bdr[3] >= 0) {
        g_string_append(x, "<w:tcBorders>");
        bdr_xml(x, "top", cl->bdr[0], cl->bdr_col[0]);
        bdr_xml(x, "left", cl->bdr[1], cl->bdr_col[1]);
        bdr_xml(x, "bottom", cl->bdr[2], cl->bdr_col[2]);
        bdr_xml(x, "right", cl->bdr[3], cl->bdr_col[3]);
        g_string_append(x, "</w:tcBorders>");
      }
      if (cl->valign) g_string_append_printf(x, "<w:vAlign w:val=\"%s\"/>", cl->valign == 1 ? "center" : "bottom");
      g_string_append(x, "</w:tcPr>");
      cl->tcpr = g_string_free(x, FALSE);
    }
    if (row->min_h || row->exact_h)
      row->trpr = g_strdup_printf("<w:trPr><w:trHeight w:val=\"%d\" w:hRule=\"%s\"/></w:trPr>", row->exact_h ? row->exact_h : row->min_h,
                                  row->exact_h ? "exact" : "atLeast");
  }
  if (!any_bdr) for (int b = 0; b < 6; b++) t->bdr[b] = 4;
  GString *x = g_string_new("<w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/>");
  g_string_append_printf(x, "<w:tblInd w:w=\"%d\" w:type=\"dxa\"/><w:tblBorders>", t->ind);
  static const char *nm[] = {"top", "left", "bottom", "right", "insideH", "insideV"};
  for (int b = 0; b < 6; b++) bdr_xml(x, nm[b], t->bdr[b], t->bdr_col[b]);
  g_string_append(x, "</w:tblBorders><w:tblLayout w:type=\"fixed\"/></w:tblPr>");
  t->tblpr = g_string_free(x, FALSE);
  g_array_unref(grid);
  g_ptr_array_set_free_func(tb->centers, (GDestroyNotify)g_array_unref);
  g_ptr_array_unref(tb->centers);
  wtab_finish(t);
  WObj *o = wo_new(WO_TABLE);
  o->table = t;
  GtkTextTag *bt = wt_block(d, t->ind, 0);
  wb_obj(wb, o, &bt, 1);
  wb_para(wb, &bt, 1, NULL, 0);
  wo_unref(o);
  memset(tb, 0, sizeof *tb);
}

static void fields_free(GPtrArray *fields) {
  for (guint i = 0; i < fields->len; i++) {
    Field *f = fields->pdata[i];
    g_string_free(f->code, TRUE);
    g_free(f->link);
    g_free(f);
  }
  g_ptr_array_unref(fields);
}

static guint char_at(Doc *c, guint32 cp) {
  guint lo = 0, hi = c->chars->len;
  while (lo < hi) { guint m = (lo + hi) / 2; if (g_array_index(c->chars, Ch, m).cp < cp) lo = m + 1; else hi = m; }
  return lo;
}

static void build(Doc *c, WBuild *wb, guint start, guint n, GArray *sects, GArray *ends) {
  WDoc *d = c->d;
  GPtrArray *fields = g_ptr_array_new();
  guint sect = 0;
  TB tb;
  memset(&tb, 0, sizeof tb);
  for (guint i = start; i < n; i++) {
    Ch *ch = &g_array_index(c->chars, Ch, i);
    gunichar u = ch->c;
    gboolean over = sects && u == 0x0C && sect + 1 < sects->len && ch->cp + 1 == g_array_index(ends, guint32, sect);
    if (u != 0x0D && u != 0x07 && !over) continue;
    Props pp;
    para_props(c, ch, &pp);
    if (pp.in_table && !over) {
      if (!tb.t) { tb.t = wtab_new(); tb.centers = g_ptr_array_new(); }
      if (pp.ttp) row_end(c, &tb, &pp);
      else {
        if (!tb.row) { tb.row = g_new0(WRow, 1); tb.row->cells = g_ptr_array_new(); }
        if (!tb.cell) { tb.cell = wtab_cell_new(d); wb_init(&tb.cb, d, tb.cell->buf); }
        emit_para(c, &tb.cb, start, i, &pp, fields);
        if (u == 0x07) { wb_done(&tb.cb); g_ptr_array_add(tb.row->cells, tb.cell); tb.cell = NULL; }
      }
    } else {
      if (tb.t) table_end(c, wb, &tb);
      emit_para(c, wb, start, i, &pp, fields);
    }
    start = i + 1;
    if (over) {
      char *x = wd_sect_xml(d, &g_array_index(sects, WSectNew, sect));
      wd_sect_end(d, wb, x);
      g_free(x);
      wd_sect_page(d, &g_array_index(sects, WSectNew, ++sect));
    }
  }
  if (tb.t) table_end(c, wb, &tb);
  if (start < n) {
    Props pp;
    props_init(&pp);
    emit_para(c, wb, start, n, &pp, fields);
  }
  fields_free(fields);
}

static void note_text(Doc *c, WBuild *wb, Ref *r, GtkTextTag **tags, int n) {
  WDoc *d = c->d;
  WPart *was = d->build_part;
  WBuild nb;
  r->n = wd_note_start(d, wb, &nb, r->end, r->own, FALSE, tags, n);
  build(c, &nb, char_at(c, r->from), char_at(c, r->to), NULL, NULL);
  wb_done(&nb);
  d->build_part = was;
}

static void read_refs(Doc *c, Fib *f, int idx, guint32 base, guint32 ccp, gboolean end) {
  guint32 fc, lcb, fc2, lcb2;
  if (!ccp || !fib_get(f, idx, &fc, &lcb) || !fib_get(f, idx + 1, &fc2, &lcb2) || (gsize)fc + lcb > c->tb_n || (gsize)fc2 + lcb2 > c->tb_n || lcb < 10) return;
  int n = (lcb - 4) / 6;
  for (int i = 0; i < n && (guint32)(i + 2) * 4 <= lcb2; i++) {
    Ref r = {rd32(c->tb + fc + i * 4), rd32(c->tb + fc2 + i * 4), rd32(c->tb + fc2 + (i + 1) * 4), end, rd16(c->tb + fc + (n + 1) * 4 + i * 2) == 0, NULL};
    if (r.from > r.to || r.to > ccp) continue;
    r.from += base;
    r.to += base;
    g_array_append_val(c->refs, r);
  }
}

static void read_headers(Doc *c, Fib *f, GArray *sects, guint32 base, guint32 ccp) {
  WDoc *d = c->d;
  guint32 fc, lcb;
  if (!ccp || !fib_get(f, 11, &fc, &lcb) || (gsize)fc + lcb > c->tb_n) return;
  static const int kind[] = {2, 0, 5, 3, 1, 4};
  int n = lcb / 4;
  gboolean title = FALSE;
  for (guint i = 0; i < sects->len; i++) if (g_array_index(sects, WSectNew, i).title) title = TRUE;
  for (guint i = 0; i < sects->len; i++) {
    WSectNew *s = &g_array_index(sects, WSectNew, i);
    wd_sect_page(d, s);
    for (int k = 0; k < 6; k++) {
      int at = 6 + i * 6 + k;
      if (at + 1 >= n || (kind[k] % 3 == 1 && !title) || (kind[k] % 3 == 2 && !d->even_odd)) continue;
      guint32 a = rd32(c->tb + fc + at * 4), z = rd32(c->tb + fc + (at + 1) * 4);
      if (z > ccp || a >= z) continue;
      guint from = char_at(c, base + a), to = char_at(c, base + z);
      if (to > from + 1 && g_array_index(c->chars, Ch, to - 1).c == 0x0D) to--;
      char *rid;
      WPart *p = wd_part_new(d, kind[k] > 2, &rid);
      WBuild wb;
      d->build_part = p;
      wb_init(&wb, d, p->flow->b);
      build(c, &wb, from, to, NULL, NULL);
      wb_done(&wb);
      d->build_part = NULL;
      s->rid[kind[k]] = g_intern_string(rid);
      g_free(rid);
    }
  }
}

gboolean wdoc_read(WDoc *d, const char *path, GError **error) {
  d->sp_sum = TRUE;
  d->compat = 14;
  GsfInput *in = gsf_input_stdio_new(od_plain_path(path), error);
  if (!in) return FALSE;
  GsfInfile *ole = gsf_infile_msole_new(in, NULL);
  g_object_unref(in);
  if (!ole) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл не похож на документ Word 97–2003"));
    return FALSE;
  }
  GBytes *wdb = stream(ole, "WordDocument");
  gboolean ok = FALSE;
  Doc c;
  memset(&c, 0, sizeof c);
  c.d = d;
  GBytes *tbb = NULL, *dab = NULL;
  if (!wdb) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В файле нет текста документа"));
    goto out;
  }
  c.wd = g_bytes_get_data(wdb, &c.wd_n);
  if (c.wd_n < 0x200 || rd16(c.wd) != 0xA5EC) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Неизвестный формат документа Word"));
    goto out;
  }
  int nfib = rd16(c.wd + 2), flags = rd16(c.wd + 0x0A);
  if (nfib < 0xC1) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Документы Word 6/95 не поддерживаются без LibreOffice"));
    goto out;
  }
  if (flags & 0x0100) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, _("Документ защищён паролем"));
    goto out;
  }
  tbb = stream(ole, flags & 0x0200 ? "1Table" : "0Table");
  if (!tbb) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Документ повреждён"));
    goto out;
  }
  c.tb = g_bytes_get_data(tbb, &c.tb_n);
  dab = stream(ole, "Data");
  if (dab) c.data = g_bytes_get_data(dab, &c.data_n);
  Fib f = {c.wd};
  f.csw = rd16(c.wd + 32);
  int off = 34 + f.csw * 2;
  f.cslw = rd16(c.wd + off);
  f.lw = c.wd + off + 2;
  off += 2 + f.cslw * 4;
  f.nfc = rd16(c.wd + off);
  f.fcl = c.wd + off + 2;
  if ((gsize)(off + 2 + f.nfc * 8) > c.wd_n) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Документ повреждён"));
    goto out;
  }
  guint32 ccp = rd32(f.lw + 3 * 4), len[6] = {0}, at[6] = {0}, all = 0;
  for (int i = 0; i < 6 && 3 + i < f.cslw; i++) { len[i] = MIN(rd32(f.lw + (3 + i) * 4), 1u << 28); at[i] = all; all += len[i]; }
  c.chpx = g_array_new(FALSE, FALSE, sizeof(Run));
  c.papx = g_array_new(FALSE, FALSE, sizeof(Run));
  c.cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  read_fonts(&c, &f);
  read_styles(&c, &f);
  read_lists(&c, &f);
  GArray *ends = g_array_new(FALSE, FALSE, sizeof(guint32)), *sects = read_sections(&c, &f, ends);
  c.refs = g_array_new(FALSE, FALSE, sizeof(Ref));
  read_fkps(&c, &f, 12, FALSE);
  read_fkps(&c, &f, 13, TRUE);
  if (!read_text(&c, &f, all)) {
    g_array_unref(ends);
    g_array_unref(sects);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Документ повреждён"));
    goto out;
  }
  if (!ws_get(d, ws_default_para(d))) ws_ensure_builtin(d, "Normal");
  guint32 dop, dopn;
  if (fib_get(&f, 31, &dop, &dopn) && dop < c.tb_n) d->even_odd = c.tb[dop] & 1;
  if (len[4]) d->lost |= WL_COMMENTS;
  read_refs(&c, &f, 2, at[1], len[1], FALSE);
  read_refs(&c, &f, 46, at[5], len[5], TRUE);
  read_headers(&c, &f, sects, at[2], len[2]);
  wd_sect_page(d, &g_array_index(sects, WSectNew, 0));
  WBuild wb;
  wb_init(&wb, d, d->buf);
  build(&c, &wb, 0, char_at(&c, ccp), sects, ends);
  wb_done(&wb);
  WSectNew *last = &g_array_index(sects, WSectNew, sects->len - 1);
  wd_sect_page(d, last);
  d->body_sectpr = wd_sect_xml(d, last);
  g_array_unref(ends);
  g_array_unref(sects);
  ok = TRUE;
out:
  if (c.chpx) g_array_unref(c.chpx);
  if (c.papx) g_array_unref(c.papx);
  if (c.chars) g_array_unref(c.chars);
  if (c.cache) g_hash_table_unref(c.cache);
  for (int i = 0; c.fonts && i < c.nfonts; i++) g_free(c.fonts[i]);
  g_free(c.fonts);
  for (int i = 0; c.sid && i < c.nstd; i++) g_free(c.sid[i]);
  g_free(c.sid);
  g_free(c.upx);
  if (c.refs) g_array_unref(c.refs);
  if (wdb) g_bytes_unref(wdb);
  if (tbb) g_bytes_unref(tbb);
  if (dab) g_bytes_unref(dab);
  g_object_unref(ole);
  return ok;
}
