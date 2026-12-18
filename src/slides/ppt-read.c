#include "model.h"
#include "i18n.h"
#include "crypt/crypt.h"
#include <gsf/gsf.h>
#include <string.h>

#define MAX_STREAM   (512u << 20)
#define MAX_DEPTH    24
#define MAX_EDITS    4096
#define MU_PER_PT    8.0

enum {
  RT_DOCUMENT = 0x03E8, RT_DOCUMENT_ATOM = 0x03E9, RT_SLIDE = 0x03EE, RT_SLIDE_ATOM = 0x03EF,
  RT_NOTES = 0x03F0, RT_NOTES_ATOM = 0x03F1, RT_SLIDE_PERSIST = 0x03F3, RT_DRAWING_GROUP = 0x040B,
  RT_DRAWING = 0x040C, RT_COLOR_SCHEME = 0x07F0, RT_OUTLINE_TEXT_REF = 0x0F9E, RT_TEXT_HEADER = 0x0F9F,
  RT_TEXT_CHARS = 0x0FA0, RT_STYLE_TEXT_PROP = 0x0FA1, RT_TEXT_BYTES = 0x0FA8, RT_SLWT = 0x0FF0,
  RT_USER_EDIT = 0x0FF5, RT_PLACEHOLDER = 0x0BC3, RT_PERSIST_DIR = 0x1772,
  RT_DGG = 0xF000, RT_BSTORE = 0xF001, RT_DG = 0xF002, RT_SPGR = 0xF003, RT_SP = 0xF004,
  RT_BSE = 0xF007, RT_FSPGR = 0xF009, RT_FSP = 0xF00A, RT_FOPT = 0xF00B, RT_TEXTBOX = 0xF00D,
  RT_CHILD_ANCHOR = 0xF00F, RT_CLIENT_ANCHOR = 0xF010, RT_CLIENT_DATA = 0xF011,
  RT_BLIP_JPEG = 0xF01D, RT_BLIP_PNG = 0xF01E, RT_BLIP_DIB = 0xF01F, RT_BLIP_JPEG_CMYK = 0xF02A,
};

enum { TT_TITLE = 0, TT_BODY = 1, TT_NOTES = 2, TT_OTHER = 4, TT_CENTER_BODY = 5, TT_CENTER_TITLE = 6,
       TT_HALF_BODY = 7, TT_QUARTER_BODY = 8 };

typedef struct {
  guint16 inst, type;
  guint8 ver;
  gsize body, len;
} Rec;

typedef struct { const guint8 *d; gsize n; } Buf;

static guint16 u16(Buf b, gsize o) { return o + 2 <= b.n ? (guint16)(b.d[o] | b.d[o + 1] << 8) : 0; }
static guint32 u32(Buf b, gsize o) {
  return o + 4 <= b.n ? (guint32)b.d[o] | (guint32)b.d[o + 1] << 8 | (guint32)b.d[o + 2] << 16 | (guint32)b.d[o + 3] << 24 : 0;
}

static gboolean rec_at(Buf b, gsize o, gsize end, Rec *r) {
  end = MIN(end, b.n);
  if (o >= end || end - o < 8) return FALSE;
  guint16 vi = u16(b, o);
  r->ver = vi & 0xF;
  r->inst = vi >> 4;
  r->type = u16(b, o + 2);
  r->body = o + 8;
  r->len = MIN((gsize)u32(b, o + 4), end - r->body);
  return TRUE;
}

#define FOR_CHILDREN(b, start, end, r) \
  for (gsize _o = (start); rec_at((b), _o, (end), &(r)); _o = (r).body + (r).len)

static gboolean find_child(Buf b, gsize start, gsize end, guint16 type, Rec *out) {
  Rec r;
  FOR_CHILDREN(b, start, end, r) if (r.type == type) { *out = r; return TRUE; }
  return FALSE;
}

typedef struct { int len, level, align; gboolean bul_set, bullet; } PFRun;
typedef struct { int len; gboolean bold, italic, underline; float size; } CFRun;

typedef struct {
  int type;
  gunichar2 *u;
  int n;
  GArray *pf, *cf;
  gboolean used;
} TextBlock;

static void text_block_free(gpointer p) {
  TextBlock *t = p;
  if (!t) return;
  g_free(t->u);
  if (t->pf) g_array_unref(t->pf);
  if (t->cf) g_array_unref(t->cf);
  g_free(t);
}

static void parse_style(Buf b, Rec r, TextBlock *t) {
  gsize o = r.body, end = r.body + r.len;
  int total = t->n + 1, got = 0;
  t->pf = g_array_new(FALSE, TRUE, sizeof(PFRun));
  t->cf = g_array_new(FALSE, TRUE, sizeof(CFRun));
  while (got < total && o + 10 <= end) {
    PFRun pr = {.align = -1};
    pr.len = (int)MIN(u32(b, o), (guint32)total);
    pr.level = MIN(u16(b, o + 4), 4);
    guint32 m = u32(b, o + 6);
    o += 10;
    gsize need = 0;
    if (m & 0x0F) {
      guint16 fl = u16(b, o);
      if (m & 0x1) { pr.bul_set = TRUE; pr.bullet = fl & 1; }
      need += 2;
    }
    if (m & 0x80) need += 2;
    if (m & 0x10) need += 2;
    if (m & 0x40) need += 2;
    if (m & 0x20) need += 4;
    if (m & 0x800) { pr.align = u16(b, o + need); need += 2; }
    if (m & 0x1000) need += 2;
    if (m & 0x2000) need += 2;
    if (m & 0x4000) need += 2;
    if (m & 0x100) need += 2;
    if (m & 0x400) need += 2;
    if (m & 0x8000) need += 2;
    if (m & 0x100000) need += 2 + 4 * (gsize)u16(b, o + need);
    if (m & 0x10000) need += 2;
    if (m & 0xE0000) need += 2;
    if (m & 0x200000) need += 2;
    if (o + need > end || pr.len <= 0) return;
    o += need;
    g_array_append_val(t->pf, pr);
    got += pr.len;
  }
  got = 0;
  while (got < total && o + 8 <= end) {
    CFRun cr = {0};
    cr.len = (int)MIN(u32(b, o), (guint32)total);
    guint32 m = u32(b, o + 4);
    o += 8;
    gsize need = 0;
    if (m & 0xFFFF) {
      guint16 st = u16(b, o);
      if (m & 0x1) cr.bold = st & 1;
      if (m & 0x2) cr.italic = (st >> 1) & 1;
      if (m & 0x4) cr.underline = (st >> 2) & 1;
      need += 2;
    }
    if (m & 0x10000) need += 2;
    if (m & 0x200000) need += 2;
    if (m & 0x400000) need += 2;
    if (m & 0x800000) need += 2;
    if (m & 0x20000) { cr.size = u16(b, o + need); need += 2; }
    if (m & 0x40000) need += 4;
    if (m & 0x80000) need += 2;
    if (m & 0x100000) need += 4;
    if (m & 0x1000000) need += 2;
    if (m & 0x2000000) need += 2;
    if (m & 0x4000000) need += 4;
    if (o + need > end || cr.len <= 0) return;
    o += need;
    if (cr.size < 1 || cr.size > 400) cr.size = 0;
    g_array_append_val(t->cf, cr);
    got += cr.len;
  }
}

static void set_text(Buf b, Rec r, TextBlock *t) {
  g_free(t->u);
  if (r.type == RT_TEXT_CHARS) {
    t->n = (int)MIN(r.len / 2, (gsize)G_MAXINT / 4);
    t->u = g_new(gunichar2, t->n + 1);
    for (int i = 0; i < t->n; i++) t->u[i] = u16(b, r.body + 2 * (gsize)i);
  } else {
    t->n = (int)MIN(r.len, (gsize)G_MAXINT / 4);
    t->u = g_new(gunichar2, t->n + 1);
    for (int i = 0; i < t->n; i++) t->u[i] = b.d[r.body + i];
  }
}

static void collect_texts(Buf b, gsize start, gsize end, GPtrArray *out, gboolean stop_at_persist) {
  TextBlock *cur = NULL;
  Rec r;
  FOR_CHILDREN(b, start, end, r) {
    if (stop_at_persist && r.type == RT_SLIDE_PERSIST) break;
    if (r.type == RT_TEXT_HEADER) {
      cur = g_new0(TextBlock, 1);
      cur->type = r.len >= 4 ? (int)u32(b, r.body) : TT_OTHER;
      g_ptr_array_add(out, cur);
    } else if (cur && (r.type == RT_TEXT_CHARS || r.type == RT_TEXT_BYTES)) {
      set_text(b, r, cur);
    } else if (cur && r.type == RT_STYLE_TEXT_PROP && cur->u && !cur->pf) {
      parse_style(b, r, cur);
    }
  }
}

static gboolean text_blank(const TextBlock *t) {
  for (int i = 0; t && i < t->n; i++)
    if (t->u[i] > 0x20 && t->u[i] != 0xA0) return FALSE;
  return TRUE;
}

static void append_utf16(GString *s, const gunichar2 *u, int n) {
  for (int i = 0; i < n; i++) {
    gunichar c = u[i];
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < n && u[i + 1] >= 0xDC00 && u[i + 1] < 0xE000) {
      c = 0x10000 + ((c - 0xD800) << 10) + (u[i + 1] - 0xDC00);
      i++;
    } else if (c >= 0xD800 && c < 0xE000) continue;
    if (c == '\t') c = ' ';
    if (c < 0x20 || c == 0x7F || c == 0xFFFE || c == 0xFFFF) continue;
    g_string_append_unichar(s, c);
  }
}

static gpointer run_lookup(GArray *a, int pos, gsize elt, int *run_end) {
  int acc = 0;
  for (guint i = 0; a && i < a->len; i++) {
    int len = *(int *)(a->data + i * elt);
    if (pos < acc + len) {
      *run_end = acc + len;
      return a->data + i * elt;
    }
    acc += len;
  }
  *run_end = G_MAXINT;
  return NULL;
}

typedef struct {
  float size, level_step;
  gboolean bold, bullets;
  SlAlign align;
  SlAnchor anchor;
  guint32 color;
} Style;

static Style style_for(int type) {
  switch (type) {
    case TT_TITLE: return (Style){32, 0, TRUE, FALSE, SL_ALIGN_LEFT, SL_ANCHOR_MIDDLE, 0x1f2937};
    case TT_CENTER_TITLE: return (Style){40, 0, TRUE, FALSE, SL_ALIGN_CENTER, SL_ANCHOR_BOTTOM, 0x1f2937};
    case TT_BODY: return (Style){22, 2, FALSE, TRUE, SL_ALIGN_LEFT, SL_ANCHOR_TOP, 0x374151};
    case TT_HALF_BODY: return (Style){20, 2, FALSE, TRUE, SL_ALIGN_LEFT, SL_ANCHOR_TOP, 0x374151};
    case TT_QUARTER_BODY: return (Style){18, 2, FALSE, TRUE, SL_ALIGN_LEFT, SL_ANCHOR_TOP, 0x374151};
    case TT_CENTER_BODY: return (Style){22, 0, FALSE, FALSE, SL_ALIGN_CENTER, SL_ANCHOR_TOP, 0x4b5563};
    default: return (Style){16, 0, FALSE, FALSE, SL_ALIGN_LEFT, SL_ANCHOR_TOP, 0x374151};
  }
}

static gboolean color_dark(SlColor c) { return 0.299 * c.r + 0.587 * c.g + 0.114 * c.b < 0.5; }

static SlText *build_text(const TextBlock *tb, const SlFill *fill, gboolean keep_sizes) {
  Style st = style_for(tb->type);
  SlColor col = sl_rgb(st.color);
  if (fill && fill->type == SL_FILL_SOLID && color_dark(fill->color)) col = sl_rgb(0xf9fafb);
  SlText *t = sl_text_new();
  t->anchor = st.anchor;
  t->autofit = SL_AUTOFIT_SHRINK;
  int start = 0;
  for (int i = 0; i <= tb->n; i++) {
    if (i < tb->n && tb->u[i] != '\r') continue;
    int pf_end;
    const PFRun *pf = run_lookup(tb->pf, start, sizeof(PFRun), &pf_end);
    int p0 = start, tabs = 0;
    while (p0 < i && tb->u[p0] == '\t') { p0++; tabs++; }
    SlPara *p = sl_text_add_para(t);
    p->level = pf && pf->level > 0 ? pf->level : MIN(tabs, 4);
    p->align = st.align;
    if (pf && pf->align >= 0 && pf->align <= 3)
      p->align = pf->align == 1 ? SL_ALIGN_CENTER : pf->align == 2 ? SL_ALIGN_RIGHT : pf->align == 3 ? SL_ALIGN_JUSTIFY : SL_ALIGN_LEFT;
    float size = MAX(st.size - st.level_step * p->level, 14);
    gboolean bullet = st.bullets && (!pf || !pf->bul_set || pf->bullet);
    if (!st.bullets && pf && pf->bul_set && pf->bullet && tb->type == TT_OTHER) bullet = TRUE;
    p->end_size = size;
    if (tb->type == TT_BODY || tb->type == TT_HALF_BODY || tb->type == TT_QUARTER_BODY) p->spc_bef = size * 0.35f;
    if (bullet && !text_blank(&(TextBlock){.u = tb->u + p0, .n = i - p0})) {
      p->bullet = SL_BULLET_CHAR;
      p->bu_char = g_strdup(p->level ? "–" : "•");
      p->bu_has_color = TRUE;
      p->bu_color = sl_rgb(0x2563eb);
      p->mar_l = 24 + 24 * p->level;
      p->indent = -20;
    } else if (p->level) {
      p->mar_l = 24.f * p->level;
    }
    int s = p0;
    while (s < i) {
      int cf_end;
      const CFRun *cf = run_lookup(tb->cf, s, sizeof(CFRun), &cf_end);
      int e = s;
      while (e < i && e < cf_end && tb->u[e] != 0x0B) e++;
      if (e > s) {
        GString *g = g_string_new(NULL);
        append_utf16(g, tb->u + s, e - s);
        if (g->len) {
          SlRun *r = sl_para_add_run(p, g->str);
          r->size = keep_sizes && cf && cf->size ? CLAMP(cf->size, 8, 72) : size;
          r->bold = st.bold || (cf && cf->bold);
          r->italic = cf && cf->italic;
          r->underline = cf && cf->underline;
          r->color = col;
          p->end_size = r->size;
        }
        g_string_free(g, TRUE);
      }
      if (e < i && tb->u[e] == 0x0B) {
        SlRun *r = sl_para_add_run(p, "");
        r->kind = SL_RUN_BREAK;
        r->size = size;
        e++;
      }
      s = e;
    }
    start = i + 1;
  }
  while (t->n_paras > 1 && t->paras[t->n_paras - 1].n_runs == 0) sl_para_clear(&t->paras[--t->n_paras]);
  return t;
}

typedef struct {
  Buf doc, pics;
  GHashTable *persist;
  GArray *bstore;
  GHashTable *pib_media;
  SlPres *pres;
  guint32 scheme[8];
  GPtrArray *texts;
  int n_pics;
} Ctx;

static gsize persist_off(Ctx *c, guint32 id) {
  gpointer v = g_hash_table_lookup(c->persist, GUINT_TO_POINTER(id));
  return v ? GPOINTER_TO_SIZE(v) - 1 : G_MAXSIZE;
}

static guint32 load_persist(Ctx *c, gsize edit) {
  guint32 doc_ref = 0;
  GHashTable *seen = g_hash_table_new(NULL, NULL);
  for (int n = 0; n < MAX_EDITS; n++) {
    Rec r;
    if (g_hash_table_contains(seen, GSIZE_TO_POINTER(edit + 1))) break;
    g_hash_table_add(seen, GSIZE_TO_POINTER(edit + 1));
    if (!rec_at(c->doc, edit, c->doc.n, &r) || r.type != RT_USER_EDIT || r.len < 28) break;
    if (!doc_ref) doc_ref = u32(c->doc, r.body + 16);
    guint32 last = u32(c->doc, r.body + 8), dir = u32(c->doc, r.body + 12);
    Rec d;
    if (rec_at(c->doc, dir, c->doc.n, &d) && d.type == RT_PERSIST_DIR) {
      gsize o = d.body, end = d.body + d.len;
      while (o + 4 <= end) {
        guint32 h = u32(c->doc, o), id = h & 0xFFFFF, cnt = h >> 20;
        o += 4;
        for (guint32 k = 0; k < cnt && o + 4 <= end; k++, o += 4) {
          gpointer key = GUINT_TO_POINTER(id + k);
          if (!g_hash_table_contains(c->persist, key))
            g_hash_table_insert(c->persist, key, GSIZE_TO_POINTER((gsize)u32(c->doc, o) + 1));
        }
      }
    }
    if (!last || last == edit) break;
    edit = last;
  }
  g_hash_table_destroy(seen);
  return doc_ref;
}

static void load_bstore(Ctx *c, Rec dg) {
  Rec dgg, bs, r;
  if (!find_child(c->doc, dg.body, dg.body + dg.len, RT_DGG, &dgg)) return;
  if (!find_child(c->doc, dgg.body, dgg.body + dgg.len, RT_BSTORE, &bs)) return;
  FOR_CHILDREN(c->doc, bs.body, bs.body + bs.len, r) {
    guint32 off = 0;
    if (r.type == RT_BSE && r.len >= 36) off = u32(c->doc, r.body + 28) + 1;
    g_array_append_val(c->bstore, off);
  }
}

static const char *picture(Ctx *c, guint32 pib) {
  if (!pib || pib > c->bstore->len) return NULL;
  const char *name = g_hash_table_lookup(c->pib_media, GUINT_TO_POINTER(pib));
  if (name) return name;
  guint32 off = g_array_index(c->bstore, guint32, pib - 1);
  Rec r;
  if (!off || !rec_at(c->pics, off - 1, c->pics.n, &r)) return NULL;
  gsize hdr;
  const char *ext;
  switch (r.type) {
    case RT_BLIP_PNG: hdr = r.inst == 0x6E1 ? 33 : 17; ext = "png"; break;
    case RT_BLIP_JPEG: hdr = (r.inst == 0x46B || r.inst == 0x6E3) ? 33 : 17; ext = "jpeg"; break;
    case RT_BLIP_JPEG_CMYK: hdr = r.inst == 0x6E3 ? 33 : 17; ext = "jpeg"; break;
    case RT_BLIP_DIB: hdr = r.inst == 0x7A9 ? 33 : 17; ext = "bmp"; break;
    default: return NULL;
  }
  if (r.len <= hdr) return NULL;
  const guint8 *d = c->pics.d + r.body + hdr;
  gsize n = r.len - hdr;
  GBytes *bytes;
  if (r.type == RT_BLIP_DIB) {
    if (n < 40) return NULL;
    guint32 hsz = u32((Buf){d, n}, 0), bpp = u16((Buf){d, n}, 14), used = u32((Buf){d, n}, 32);
    guint32 pal = bpp <= 8 ? (used ? used : 1u << bpp) * 4 : 0;
    if (u32((Buf){d, n}, 16) == 3 && hsz == 40) pal = 12;
    guint8 *buf = g_malloc(n + 14);
    guint32 total = (guint32)(n + 14), bits = 14 + hsz + pal;
    buf[0] = 'B'; buf[1] = 'M';
    for (int i = 0; i < 4; i++) { buf[2 + i] = total >> (8 * i); buf[10 + i] = bits >> (8 * i); }
    memset(buf + 6, 0, 4);
    memcpy(buf + 14, d, n);
    bytes = g_bytes_new_take(buf, n + 14);
  } else bytes = g_bytes_new(d, n);
  char *nm = g_strdup_printf("ppt-pic-%u.%s", pib, ext);
  sl_pres_add_media(c->pres, nm, bytes);
  g_bytes_unref(bytes);
  g_hash_table_insert(c->pib_media, GUINT_TO_POINTER(pib), nm);
  c->n_pics++;
  return nm;
}

static gboolean resolve_color(Ctx *c, guint32 v, SlColor *out) {
  guint8 fl = v >> 24;
  if (fl & 0x08) {
    if ((v & 0xFF) >= 8) return FALSE;
    v = c->scheme[v & 0xFF];
  } else if (fl & 0x17) return FALSE;
  *out = sl_rgb((v & 0xFF) << 16 | (v & 0xFF00) | ((v >> 16) & 0xFF));
  return TRUE;
}

typedef struct {
  int spt;
  guint32 flags, spid;
  gboolean has_anchor, has_fspgr;
  double x, y, w, h;
  double cx, cy, cw, ch;
  guint32 props[0x400];
  guint8 has_prop[0x400];
  int ph;
  TextBlock *text;
  gboolean text_borrowed;
} ShapeInfo;

static void read_rect(Buf b, Rec r, gboolean client, double *x, double *y, double *w, double *h) {
  double l, t, rr, bb;
  if (client && r.len >= 8 && r.len < 16) {
    t = (gint16)u16(b, r.body); l = (gint16)u16(b, r.body + 2);
    rr = (gint16)u16(b, r.body + 4); bb = (gint16)u16(b, r.body + 6);
  } else if (client) {
    t = (gint32)u32(b, r.body); l = (gint32)u32(b, r.body + 4);
    rr = (gint32)u32(b, r.body + 8); bb = (gint32)u32(b, r.body + 12);
  } else {
    l = (gint32)u32(b, r.body); t = (gint32)u32(b, r.body + 4);
    rr = (gint32)u32(b, r.body + 8); bb = (gint32)u32(b, r.body + 12);
  }
  *x = l / MU_PER_PT; *y = t / MU_PER_PT;
  *w = MAX(rr - l, 0) / MU_PER_PT; *h = MAX(bb - t, 0) / MU_PER_PT;
}

static void parse_sp(Ctx *c, Rec sp, ShapeInfo *si) {
  Buf b = c->doc;
  Rec r;
  memset(si, 0, sizeof *si);
  si->ph = -1;
  FOR_CHILDREN(b, sp.body, sp.body + sp.len, r) {
    switch (r.type) {
      case RT_FSP:
        si->spt = r.inst;
        si->spid = u32(b, r.body);
        si->flags = r.len >= 8 ? u32(b, r.body + 4) : 0;
        break;
      case RT_FSPGR:
        if (r.len >= 16) {
          read_rect(b, r, FALSE, &si->cx, &si->cy, &si->cw, &si->ch);
          si->has_fspgr = TRUE;
        }
        break;
      case RT_FOPT:
        for (guint i = 0; i < r.inst && (gsize)(i + 1) * 6 <= r.len; i++) {
          guint16 id = u16(b, r.body + i * 6) & 0x3FFF;
          if (id < 0x400 && !(u16(b, r.body + i * 6) & 0x8000)) {
            si->props[id] = u32(b, r.body + i * 6 + 2);
            si->has_prop[id] = 1;
          }
        }
        break;
      case RT_CLIENT_ANCHOR:
      case RT_CHILD_ANCHOR:
        if (r.len >= 8 && (r.type == RT_CLIENT_ANCHOR || r.len >= 16)) {
          read_rect(b, r, r.type == RT_CLIENT_ANCHOR, &si->x, &si->y, &si->w, &si->h);
          si->has_anchor = TRUE;
        }
        break;
      case RT_CLIENT_DATA: {
        Rec p;
        if (find_child(b, r.body, r.body + r.len, RT_PLACEHOLDER, &p) && p.len >= 6) si->ph = b.d[p.body + 4];
        break;
      }
      case RT_TEXTBOX: {
        Rec ref;
        if (find_child(b, r.body, r.body + r.len, RT_OUTLINE_TEXT_REF, &ref) && ref.len >= 4) {
          guint32 idx = u32(b, ref.body);
          if (c->texts && idx < c->texts->len) {
            si->text = g_ptr_array_index(c->texts, idx);
            si->text->used = TRUE;
            si->text_borrowed = TRUE;
          }
        } else {
          GPtrArray *tmp = g_ptr_array_new_with_free_func(text_block_free);
          collect_texts(b, r.body, r.body + r.len, tmp, FALSE);
          if (tmp->len) si->text = g_ptr_array_steal_index(tmp, 0);
          g_ptr_array_unref(tmp);
        }
        break;
      }
      default: break;
    }
  }
}

static void shape_info_clear(ShapeInfo *si) {
  if (!si->text_borrowed) text_block_free(si->text);
  si->text = NULL;
}

static SlPhType ph_type(int ph) {
  switch (ph) {
    case 0x0D: case 0x11: return SL_PH_TITLE;
    case 0x0F: return SL_PH_CTR_TITLE;
    case 0x10: return SL_PH_SUBTITLE;
    case 0x0E: case 0x12: return SL_PH_BODY;
    case 0x13: return SL_PH_OBJ;
    case -1: case 0: return SL_PH_NONE;
    default: return SL_PH_OTHER;
  }
}

static void fit_title(Ctx *c, SlShape *s, int type) {
  if (type != TT_TITLE && type != TT_CENTER_TITLE) return;
  double W = c->pres->width, H = c->pres->height, size = style_for(type).size;
  if (s->w < W * 0.6) {
    double cx = s->x + s->w / 2, w = W * 0.86;
    s->x = CLAMP(cx - w / 2, W * 0.03, W * 0.97 - w);
    s->w = w;
  }
  if (s->h < size * 1.8) {
    double cy = s->y + s->h / 2, h = size * 1.8;
    s->y = CLAMP(cy - h / 2, 0, H - h);
    s->h = h;
  }
}

static SlShape *make_shape(Ctx *c, ShapeInfo *si) {
  if (si->flags & (0x4 | 0x8 | 0x400)) return NULL;
  if (!si->has_anchor || si->w <= 0 || si->h <= 0) {
    if (!(si->spt == 20 && si->has_anchor)) return NULL;
  }
  if (si->ph >= 0x07 && si->ph <= 0x0A) return NULL;
  if (si->has_prop[0x3BF] && (si->props[0x3BF] & 0x20002) == 0x20002) return NULL;
  guint32 pib = si->has_prop[0x104] ? si->props[0x104] : 0;
  const char *img = pib ? picture(c, pib) : NULL;
  gboolean has_text = si->text && !text_blank(si->text);

  gboolean ole = (si->flags & 0x10) && !img && !has_text;
  SlShape *s = sl_shape_new(img ? SL_SHAPE_PIC : ole ? SL_SHAPE_CHART : SL_SHAPE_SP);
  s->id = (int)si->spid;
  s->x = si->x; s->y = si->y; s->w = si->w; s->h = si->h;
  s->flip_h = (si->flags & 0x40) != 0;
  s->flip_v = (si->flags & 0x80) != 0;
  s->ph = ph_type(si->ph);
  if (si->has_prop[0x04]) s->rot = (gint32)si->props[0x04] / 65536.0;
  if (img) s->image = g_strdup(img);
  switch (si->spt) {
    case 2: s->prst = g_strdup("roundRect"); break;
    case 3: s->prst = g_strdup("ellipse"); break;
    case 20: s->prst = g_strdup("line"); s->is_line = TRUE; break;
    default: break;
  }

  gboolean filled = si->has_prop[0x1BF] ? (si->props[0x1BF] & 0x10) != 0 : TRUE;
  guint32 ftype = si->has_prop[0x180] ? si->props[0x180] : 0;
  SlColor col, col2;
  if (!s->is_line && !img && filled) {
    const char *tex = (ftype == 2 || ftype == 3) && si->has_prop[0x186] ? picture(c, si->props[0x186]) : NULL;
    if (tex) {
      s->fill.type = SL_FILL_IMAGE;
      s->fill.image = g_strdup(tex);
      s->fill.image_alpha = 1;
      s->fill.tile = ftype == 2;
    } else if (si->has_prop[0x181] && resolve_color(c, si->props[0x181], &col)) {
      if (si->has_prop[0x182]) col.a = MIN(si->props[0x182], 65536u) / 65536.f;
      sl_fill_solid(&s->fill, col);
      if (ftype >= 4 && ftype <= 7 && si->has_prop[0x183] && resolve_color(c, si->props[0x183], &col2)) {
        s->fill.type = SL_FILL_GRAD;
        s->fill.n_stops = 2;
        s->fill.stops = g_new(SlStop, 2);
        s->fill.stops[0] = (SlStop){0, col};
        s->fill.stops[1] = (SlStop){1, col2};
        s->fill.angle = si->has_prop[0x18B] ? 90 - (gint32)si->props[0x18B] / 65536.f : 90;
        s->fill.radial = ftype >= 5;
      }
    }
  }
  gboolean lined = si->has_prop[0x1FF] ? (si->props[0x1FF] & 0x8) != 0
                                       : (si->has_prop[0x1C0] && si->spt != 202 && si->ph < 0) || s->is_line;
  if (lined) {
    if (!si->has_prop[0x1C0] || !resolve_color(c, si->props[0x1C0], &col)) col = sl_rgb(0x6b7280);
    sl_fill_solid(&s->line.fill, col);
    s->line.width = si->has_prop[0x1CB] ? CLAMP(si->props[0x1CB] / 12700.0, 0.25, 20) : 0.75f;
    s->line.dash = si->has_prop[0x1CE] && si->props[0x1CE] ? 1 : 0;
  }

  if (has_text) {
    gboolean keep = si->text->type == TT_OTHER;
    s->text = build_text(si->text, &s->fill, keep);
    if (si->has_prop[0x87] && si->props[0x87] != 0)
      s->text->anchor = (si->props[0x87] % 3 == 1) ? SL_ANCHOR_MIDDLE : (si->props[0x87] % 3 == 2) ? SL_ANCHOR_BOTTOM : SL_ANCHOR_TOP;
    if (si->props[0x87] >= 3 && si->has_prop[0x87]) s->text->anchor_ctr = TRUE;
    if (s->ph != SL_PH_NONE) fit_title(c, s, si->text->type);
  } else if (!img && !ole && s->fill.type == SL_FILL_NONE && s->line.fill.type == SL_FILL_NONE) {
    sl_shape_free(s);
    return NULL;
  }
  return s;
}

static void parse_spgr(Ctx *c, Rec gr, SlSlide *slide, SlShape *group, int depth) {
  if (depth > MAX_DEPTH) return;
  Rec r;
  gboolean first = TRUE;
  FOR_CHILDREN(c->doc, gr.body, gr.body + gr.len, r) {
    if (r.type == RT_SP) {
      ShapeInfo *si = g_new(ShapeInfo, 1);
      parse_sp(c, r, si);
      SlShape *s = first ? NULL : make_shape(c, si);
      shape_info_clear(si);
      g_free(si);
      if (s) {
        if (group) sl_shape_add_child(group, s);
        else sl_slide_add(slide, s);
      }
    } else if (r.type == RT_SPGR) {
      Rec sp;
      if (!find_child(c->doc, r.body, r.body + r.len, RT_SP, &sp)) continue;
      ShapeInfo *si = g_new(ShapeInfo, 1);
      parse_sp(c, sp, si);
      if (si->has_anchor && si->has_fspgr && si->w > 0 && si->h > 0 && si->cw > 0 && si->ch > 0) {
        SlShape *g = sl_shape_new(SL_SHAPE_GROUP);
        g->x = si->x; g->y = si->y; g->w = si->w; g->h = si->h;
        g->ch_x = si->cx; g->ch_y = si->cy; g->ch_w = si->cw; g->ch_h = si->ch;
        g->flip_h = (si->flags & 0x40) != 0;
        g->flip_v = (si->flags & 0x80) != 0;
        parse_spgr(c, r, slide, g, depth + 1);
        if (g->n_children == 0) sl_shape_free(g);
        else if (group) sl_shape_add_child(group, g);
        else sl_slide_add(slide, g);
      }
      shape_info_clear(si);
      g_free(si);
    }
    first = FALSE;
  }
}

static void parse_drawing(Ctx *c, Rec cont, SlSlide *slide) {
  Rec dr, dg, gr;
  if (!find_child(c->doc, cont.body, cont.body + cont.len, RT_DRAWING, &dr)) return;
  if (!find_child(c->doc, dr.body, dr.body + dr.len, RT_DG, &dg)) return;
  if (!find_child(c->doc, dg.body, dg.body + dg.len, RT_SPGR, &gr)) return;
  parse_spgr(c, gr, slide, NULL, 0);
}

static void fallback_layout(Ctx *c, SlSlide *slide, GPtrArray *texts) {
  double W = c->pres->width, H = c->pres->height;
  gboolean have_title = FALSE;
  double body_y = 0.26;
  for (guint i = 0; i < texts->len; i++) {
    TextBlock *tb = g_ptr_array_index(texts, i);
    if (tb->used || text_blank(tb) || tb->type == TT_NOTES) continue;
    gboolean title = tb->type == TT_TITLE || tb->type == TT_CENTER_TITLE;
    if (title && have_title) title = FALSE;
    SlShape *s = sl_shape_new(SL_SHAPE_SP);
    s->x = W * 0.07;
    s->w = W * 0.86;
    if (title) {
      s->y = H * 0.06; s->h = H * 0.16;
      have_title = TRUE;
      s->ph = SL_PH_TITLE;
    } else {
      s->y = H * body_y; s->h = H * (0.92 - body_y);
      s->ph = SL_PH_BODY;
      body_y = MIN(body_y + 0.33, 0.6);
    }
    s->text = build_text(tb, NULL, FALSE);
    if (tb->type == TT_CENTER_TITLE) s->text->anchor = SL_ANCHOR_MIDDLE;
    sl_slide_add(slide, s);
    tb->used = TRUE;
  }
}

static void load_scheme(Ctx *c, Rec cont) {
  static const guint32 def[8] = {0xFFFFFF, 0x000000, 0x808080, 0x000000, 0xCCFFFF, 0xFF9933, 0x009999, 0x993333};
  for (int i = 0; i < 8; i++)
    c->scheme[i] = (def[i] >> 16 & 0xFF) | (def[i] & 0xFF00) | (def[i] & 0xFF) << 16;
  Rec r;
  if (find_child(c->doc, cont.body, cont.body + cont.len, RT_COLOR_SCHEME, &r) && r.len >= 32)
    for (int i = 0; i < 8; i++) c->scheme[i] = u32(c->doc, r.body + 4 * i) & 0xFFFFFF;
}

typedef struct { guint32 persist, id; GPtrArray *texts; gsize off; } SlideRef;

static void slide_ref_clear(gpointer p) {
  SlideRef *s = p;
  if (s->texts) g_ptr_array_unref(s->texts);
}

static SlSlide *build_slide(Ctx *c, SlideRef *ref) {
  SlSlide *slide = sl_slide_new();
  SlShape *bar = sl_shape_new(SL_SHAPE_SP);
  bar->w = c->pres->width;
  bar->h = MAX(c->pres->height * 0.008, 3);
  bar->locked = TRUE;
  bar->name = g_strdup("accent");
  sl_fill_solid(&bar->fill, sl_rgb(0x2563eb));
  sl_slide_add(slide, bar);

  c->texts = ref->texts;
  Rec r;
  if (ref->off != G_MAXSIZE && rec_at(c->doc, ref->off, c->doc.n, &r) && r.type == RT_SLIDE && r.ver == 0xF) {
    load_scheme(c, r);
    parse_drawing(c, r, slide);
  }
  gboolean any_text = FALSE;
  for (int i = 0; i < slide->n_shapes; i++) any_text |= slide->shapes[i]->text != NULL;
  if (!any_text && ref->texts) fallback_layout(c, slide, ref->texts);
  c->texts = NULL;
  return slide;
}

static char *notes_text(Ctx *c, Rec cont) {
  Rec dr, dg, gr, r;
  if (!find_child(c->doc, cont.body, cont.body + cont.len, RT_DRAWING, &dr) ||
      !find_child(c->doc, dr.body, dr.body + dr.len, RT_DG, &dg) ||
      !find_child(c->doc, dg.body, dg.body + dg.len, RT_SPGR, &gr)) return NULL;
  GString *s = g_string_new(NULL);
  FOR_CHILDREN(c->doc, gr.body, gr.body + gr.len, r) {
    if (r.type != RT_SP) continue;
    ShapeInfo *si = g_new(ShapeInfo, 1);
    parse_sp(c, r, si);
    if (si->text && (si->text->type == TT_NOTES || si->text->type == TT_BODY) && !text_blank(si->text)) {
      SlText *t = build_text(si->text, NULL, FALSE);
      char *p = sl_text_plain(t);
      if (s->len) g_string_append_c(s, '\n');
      g_string_append(s, p);
      g_free(p);
      sl_text_free(t);
    }
    shape_info_clear(si);
    g_free(si);
  }
  return g_string_free(s, s->len == 0);
}

static GArray *slide_list(Ctx *c, Rec doc, int inst) {
  GArray *a = g_array_new(FALSE, TRUE, sizeof(SlideRef));
  g_array_set_clear_func(a, slide_ref_clear);
  Rec l, r;
  FOR_CHILDREN(c->doc, doc.body, doc.body + doc.len, l) {
    if (l.type != RT_SLWT || l.inst != inst) continue;
    FOR_CHILDREN(c->doc, l.body, l.body + l.len, r) {
      if (r.type != RT_SLIDE_PERSIST || r.len < 16) continue;
      SlideRef s = {u32(c->doc, r.body), u32(c->doc, r.body + 12), NULL, G_MAXSIZE};
      s.off = persist_off(c, s.persist);
      if (inst == 0) {
        s.texts = g_ptr_array_new_with_free_func(text_block_free);
        collect_texts(c->doc, r.body + r.len, l.body + l.len, s.texts, TRUE);
      }
      g_array_append_val(a, s);
    }
    break;
  }
  return a;
}

static GArray *scan_stream(Ctx *c, guint16 type) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(gsize));
  Rec r;
  FOR_CHILDREN(c->doc, 0, c->doc.n, r) if (r.type == type && r.ver == 0xF) {
    gsize o = r.body - 8;
    g_array_append_val(a, o);
  }
  return a;
}

static guint8 *read_stream(GsfInfile *ole, const char *name, gsize *n) {
  GsfInput *in = gsf_infile_child_by_name(ole, name);
  *n = 0;
  if (!in) return NULL;
  gsf_off_t sz = gsf_input_size(in);
  guint8 *buf = NULL;
  if (sz > 0 && sz <= MAX_STREAM) {
    buf = g_malloc((gsize)sz);
    if (gsf_input_read(in, (size_t)sz, buf)) *n = (gsize)sz;
    else g_clear_pointer(&buf, g_free);
  }
  g_object_unref(in);
  return buf;
}

SlPres *sl_ppt_read(const char *path, GError **error) {
  GsfInput *src = gsf_input_stdio_new(od_plain_path(path), error);
  if (!src) return NULL;
  GsfInfile *ole = gsf_infile_msole_new(src, NULL);
  g_object_unref(src);
  if (!ole) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Это не презентация PowerPoint"));
    return NULL;
  }
  gsize n_doc, n_pics, n_cu;
  guint8 *doc = read_stream(ole, "PowerPoint Document", &n_doc);
  guint8 *pics = read_stream(ole, "Pictures", &n_pics);
  guint8 *cu = read_stream(ole, "Current User", &n_cu);
  g_object_unref(ole);
  if (!doc) {
    g_free(pics);
    g_free(cu);
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Это не презентация PowerPoint"));
    return NULL;
  }

  Ctx c = {.doc = {doc, n_doc}, .pics = {pics, n_pics}};
  c.persist = g_hash_table_new(NULL, NULL);
  c.bstore = g_array_new(FALSE, TRUE, sizeof(guint32));
  c.pib_media = g_hash_table_new_full(NULL, NULL, NULL, g_free);
  SlPres *pres = NULL;

  Buf cub = {cu, n_cu};
  guint32 doc_ref = 0;
  if (n_cu >= 20 && u16(cub, 2) == 0x0FF6) {
    if (u32(cub, 12) == 0xF3D1C4DF) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Презентация защищена паролем"));
      goto out;
    }
    doc_ref = load_persist(&c, u32(cub, 16));
  }
  gsize doc_off = doc_ref ? persist_off(&c, doc_ref) : G_MAXSIZE;
  Rec d;
  if (doc_off == G_MAXSIZE || !rec_at(c.doc, doc_off, n_doc, &d) || d.type != RT_DOCUMENT) {
    GArray *docs = scan_stream(&c, RT_DOCUMENT);
    gboolean ok = docs->len && rec_at(c.doc, g_array_index(docs, gsize, docs->len - 1), n_doc, &d);
    g_array_unref(docs);
    if (!ok) {
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Это не презентация PowerPoint"));
      goto out;
    }
    g_hash_table_remove_all(c.persist);
  }

  Rec r;
  double W = 720, H = 540;
  if (find_child(c.doc, d.body, d.body + d.len, RT_DOCUMENT_ATOM, &r) && r.len >= 8) {
    double w = (gint32)u32(c.doc, r.body) / MU_PER_PT, h = (gint32)u32(c.doc, r.body + 4) / MU_PER_PT;
    if (w >= 72 && h >= 72 && w <= 7200 && h <= 7200) { W = w; H = h; }
  }
  pres = c.pres = sl_pres_new(SL_FORMAT_PPT, W, H);
  if (find_child(c.doc, d.body, d.body + d.len, RT_DRAWING_GROUP, &r)) load_bstore(&c, r);

  GArray *slides = slide_list(&c, d, 0);
  if (!g_hash_table_size(c.persist)) {
    GArray *conts = scan_stream(&c, RT_SLIDE);
    for (guint i = 0; i < conts->len; i++) {
      if (i < slides->len) g_array_index(slides, SlideRef, i).off = g_array_index(conts, gsize, i);
      else {
        SlideRef s = {0, 0, NULL, g_array_index(conts, gsize, i)};
        g_array_append_val(slides, s);
      }
    }
    g_array_unref(conts);
  }
  GHashTable *by_id = g_hash_table_new(NULL, NULL);
  for (guint i = 0; i < slides->len; i++) {
    SlideRef *s = &g_array_index(slides, SlideRef, i);
    SlSlide *sl = build_slide(&c, s);
    g_ptr_array_add(pres->slides, sl);
    if (s->id) g_hash_table_insert(by_id, GUINT_TO_POINTER(s->id), sl);
  }
  g_array_unref(slides);

  GArray *notes = slide_list(&c, d, 2);
  for (guint i = 0; i < notes->len; i++) {
    SlideRef *nr = &g_array_index(notes, SlideRef, i);
    Rec nc, na;
    if (nr->off == G_MAXSIZE || !rec_at(c.doc, nr->off, n_doc, &nc) || nc.type != RT_NOTES) continue;
    if (!find_child(c.doc, nc.body, nc.body + nc.len, RT_NOTES_ATOM, &na) || na.len < 4) continue;
    SlSlide *sl = g_hash_table_lookup(by_id, GUINT_TO_POINTER(u32(c.doc, na.body)));
    if (!sl || sl->notes) continue;
    sl->notes = notes_text(&c, nc);
  }
  g_array_unref(notes);
  g_hash_table_destroy(by_id);

  pres->notice = g_strdup(c.n_pics
    ? _("Старый формат .ppt: показаны текст, фигуры и рисунки без оформления. Установите LibreOffice для точного отображения.")
    : _("Старый формат .ppt: показан только текст слайдов. Установите LibreOffice для точного отображения."));

out:
  g_hash_table_destroy(c.persist);
  g_array_unref(c.bstore);
  g_hash_table_destroy(c.pib_media);
  g_free(doc);
  g_free(pics);
  g_free(cu);
  return pres;
}
