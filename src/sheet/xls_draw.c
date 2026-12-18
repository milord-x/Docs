#include "xls_priv.h"
#include "ods_priv.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>

enum {
  E_DGG_C = 0xF000, E_BSTORE, E_DG_C, E_SPGR_C, E_SP_C, E_DGG = 0xF006, E_BSE, E_DG, E_SPGR, E_SP, E_OPT, E_TEXTBOX = 0xF00D,
  E_CHILDANCHOR = 0xF00F, E_ANCHOR, E_DATA, E_EMF = 0xF01A, E_WMF, E_PICT, E_JPEG, E_PNG, E_DIB, E_TIFF = 0xF029, E_JPEG2, E_SPLIT = 0xF11E,
};

static const struct { guint16 type; const char *geom; } geoms[] = {
  {1, "rect"}, {2, "roundRect"}, {3, "ellipse"}, {4, "diamond"}, {5, "triangle"}, {6, "rtTriangle"}, {7, "parallelogram"},
  {8, "trapezoid"}, {9, "hexagon"}, {10, "octagon"}, {11, "plus"}, {12, "star5"}, {13, "rightArrow"}, {15, "homePlate"},
  {20, "line"}, {32, "straightConnector1"}, {61, "wedgeRectCallout"}, {63, "wedgeEllipseCallout"}, {66, "leftArrow"},
  {67, "downArrow"}, {68, "upArrow"}, {202, "rect"},
};

typedef struct { guint ver, inst, type, len; const guint8 *d; } ERec;

static gboolean e_next(const guint8 *p, gsize n, gsize *at, ERec *r) {
  if (*at + 8 > n) return FALSE;
  const guint8 *q = p + *at;
  r->ver = u16(q) & 15;
  r->inst = u16(q) >> 4;
  r->type = u16(q + 2);
  r->len = MIN((gsize)u32(q + 4), n - *at - 8);
  r->d = q + 8;
  *at += 8 + (gsize)r->len;
  return TRUE;
}

static GBytes *inflate_bytes(const guint8 *d, gsize n, gsize limit) {
  GConverter *z = G_CONVERTER(g_zlib_decompressor_new(G_ZLIB_COMPRESSOR_FORMAT_ZLIB));
  GByteArray *out = g_byte_array_new();
  guint8 buf[16384];
  gsize at = 0;
  for (;;) {
    gsize in = 0, got = 0;
    GError *e = NULL;
    GConverterResult r = g_converter_convert(z, d + at, n - at, buf, sizeof buf, at < n ? G_CONVERTER_NO_FLAGS : G_CONVERTER_INPUT_AT_END, &in, &got, &e);
    g_clear_error(&e);
    at += in;
    g_byte_array_append(out, buf, got);
    if (r == G_CONVERTER_FINISHED || r == G_CONVERTER_ERROR || out->len > limit || (!in && !got)) break;
  }
  g_object_unref(z);
  return g_byte_array_free_to_bytes(out);
}

static ShMedia *blip_in(const ERec *r) {
  guint at = 16 + (r->inst & 1 ? 16 : 0);
  const char *mime = NULL;
  GBytes *b = NULL;
  if (r->type >= E_EMF && r->type <= E_PICT) {
    if (at + 34 > r->len) return NULL;
    const guint8 *h = r->d + at;
    const guint8 *d = h + 34;
    gsize n = r->len - at - 34;
    b = h[32] == 0 ? inflate_bytes(d, n, MIN((gsize)u32(h) + 1024, (gsize)256 << 20)) : g_bytes_new(d, n);
    if (r->type == E_WMF) {
      gsize wn;
      const guint8 *w = g_bytes_get_data(b, &wn);
      GByteArray *a = g_byte_array_new();
      static const guint8 key[6] = {0xD7, 0xCD, 0xC6, 0x9A, 0, 0};
      g_byte_array_append(a, key, 6);
      guint32 bx = u32(h + 4), by = u32(h + 8), ex = u32(h + 12), ey = u32(h + 16);
      double emu = (double)(gint32)u32(h + 20), units = (double)(gint32)ex - (gint32)bx;
      w16(a, bx); w16(a, by); w16(a, ex); w16(a, ey);
      w16(a, emu > 0 && units > 0 ? (guint16)CLAMP(units / (emu / 914400), 1, 65535) : 1440);
      w32(a, 0);
      guint16 sum = 0;
      for (int i = 0; i < 10; i++) sum ^= u16(a->data + 2 * i);
      w16(a, sum);
      g_byte_array_append(a, w, wn);
      g_bytes_unref(b);
      b = g_byte_array_free_to_bytes(a);
    }
    mime = r->type == E_EMF ? "image/x-emf" : r->type == E_WMF ? "image/x-wmf" : "image/x-pict";
  } else {
    if (++at > r->len) return NULL;
    const guint8 *d = r->d + at;
    gsize n = r->len - at;
    switch (r->type) {
    case E_JPEG: case E_JPEG2: mime = "image/jpeg"; break;
    case E_PNG: mime = "image/png"; break;
    case E_TIFF: mime = "image/tiff"; break;
    case E_DIB: {
      if (n < 40) return NULL;
      guint bits = u16(d + 14), used = u32(d + 32), head = u32(d);
      if (bits <= 8 && !used) used = 1u << bits;
      GByteArray *a = g_byte_array_new();
      w16(a, 0x4D42); w32(a, n + 14); w32(a, 0);
      w32(a, 14 + head + MIN(used, 256u) * 4 + (u32(d + 16) == 3 && head == 40 ? 12 : 0));
      g_byte_array_append(a, d, n);
      b = g_byte_array_free_to_bytes(a);
      mime = "image/bmp";
      break;
    }
    default: return NULL;
    }
    if (!b) b = g_bytes_new(d, n);
  }
  ShMedia *m = g_bytes_get_size(b) ? sh_media_new(b, mime) : NULL;
  g_bytes_unref(b);
  return m;
}

static void media_unref0(gpointer p) { if (p) sh_media_unref(p); }

void xls_dgg_in(Ld *ld) {
  ld->blips = g_ptr_array_new_with_free_func(media_unref0);
  if (!ld->dgg) return;
  gsize at = 0;
  ERec c, s, e, b;
  while (e_next(ld->dgg->data, ld->dgg->len, &at, &c)) {
    if (c.type != E_DGG_C) continue;
    gsize i = 0;
    while (e_next(c.d, c.len, &i, &s)) {
      if (s.type != E_BSTORE) continue;
      gsize k = 0;
      while (e_next(s.d, s.len, &k, &e)) {
        ShMedia *m = NULL;
        if (e.type == E_BSE) {
          gsize z = 36 + (gsize)(e.len >= 36 ? e.d[33] : 0);
          if (e.len > z && e_next(e.d, e.len, &z, &b)) m = blip_in(&b);
        } else if (e.type >= E_EMF && e.type <= 0xF117) m = blip_in(&e);
        g_ptr_array_add(ld->blips, m);
      }
    }
  }
}

typedef struct {
  Ld *ld;
  ShSheet *sh;
  XDraw *dr;
  guint obj, txo;
  GHashTable *texts;
  int depth;
} Wk;

typedef struct { gboolean ok; int flags, c1, dx1, r1, dy1, c2, dx2, r2, dy2; } Anc;
typedef struct { double x, y, w, h, l, t, r, b; } Grp;

static char *txo_text(Wk *k, guint i) {
  if (i >= k->dr->txos->len) return NULL;
  const XTxo *t = &g_array_index(k->dr->txos, XTxo, i);
  if (t->head.len < 14) return NULL;
  guint left = u16(t->head.d + 10);
  GString *s = g_string_new(NULL);
  for (guint c = 0; c < t->n && left; c++) {
    const XRec *r = &g_array_index(k->dr->conts, XRec, t->first + c);
    if (!r->len) continue;
    gboolean high = r->d[0] & 1;
    guint n = MIN(left, (r->len - 1) / (high ? 2 : 1));
    char *p = xls_chars(k->ld, r->d + 1, n, high);
    g_string_append(s, p);
    g_free(p);
    left -= n;
  }
  for (char *p = s->str; *p; p++) if (*p == '\r') *p = '\n';
  return g_string_free(s, FALSE);
}

static guint32 opt_color(Wk *k, guint32 v) {
  if (v & 0x08000000) { guint i = v & 0xFFFF; return i < 64 ? xls_icv(k->ld, i) : i == 65 || i == 77 ? SH_RGB(0xFFFFFF) : i == 80 ? SH_RGB(0xFFFFE1) : SH_RGB(0); }
  if (v & 0x10000000) return SH_RGB((v & 0xFF) == 5 ? 0xFFFFFF : 0);
  return SH_RGB(((v & 0xFF) << 16) | (v & 0xFF00) | ((v >> 16) & 0xFF));
}

static void shape_in(Wk *k, const ERec *sp, Anc *anc, Grp *g, gboolean group_head, Grp *inner) {
  guint type = 0, flags = 0, pib = 0, ot = 0xFFFF, id = 0;
  gsize at = 0;
  ERec r;
  Anc own = {0};
  double child[4] = {0};
  gboolean has_child = FALSE, data = FALSE, box = FALSE, ole = FALSE, macro = FALSE;
  guint32 fill = 0xFFFFFF, line = 0, lw = 9525, fill_b = 0x10, line_b = 8, hidden = 0;
  double crop[4] = {0}, rot = 0;
  guint txo = 0;
  while (e_next(sp->d, sp->len, &at, &r)) {
    switch (r.type) {
    case E_SP: type = r.inst; if (r.len >= 8) flags = u32(r.d + 4); break;
    case E_SPGR:
      if (r.len >= 16 && inner) { inner->l = (gint32)u32(r.d); inner->t = (gint32)u32(r.d + 4); inner->r = (gint32)u32(r.d + 8); inner->b = (gint32)u32(r.d + 12); }
      break;
    case E_OPT:
      for (guint i = 0; i < r.inst && 6 * i + 6 <= r.len; i++) {
        guint pid = u16(r.d + 6 * i);
        guint32 v = u32(r.d + 6 * i + 2);
        if (pid & 0x8000) continue;
        switch (pid & 0x3FFF) {
        case 4: rot = (gint32)v / 65536.0; break;
        case 256: crop[1] = (gint32)v / 65536.0; break;
        case 257: crop[3] = (gint32)v / 65536.0; break;
        case 258: crop[0] = (gint32)v / 65536.0; break;
        case 259: crop[2] = (gint32)v / 65536.0; break;
        case 260: pib = v; break;
        case 385: fill = v; break;
        case 447: if (v & 0x100000) fill_b = v & 0x10; break;
        case 448: line = v; break;
        case 459: lw = v; break;
        case 511: if (v & 0x80000) line_b = v & 8; break;
        case 959: if (v & 0x20000) hidden = v & 2; break;
        default: break;
        }
      }
      break;
    case E_ANCHOR:
      if (r.len >= 18) own = (Anc){TRUE, u16(r.d), u16(r.d + 2), u16(r.d + 4), u16(r.d + 6), u16(r.d + 8), u16(r.d + 10), u16(r.d + 12), u16(r.d + 14), u16(r.d + 16)};
      break;
    case E_CHILDANCHOR: if (r.len >= 16) { has_child = TRUE; for (int i = 0; i < 4; i++) child[i] = (gint32)u32(r.d + 4 * i); } break;
    case E_DATA: data = TRUE; break;
    case E_TEXTBOX: box = TRUE; txo = k->txo++; break;
    default: break;
    }
  }
  if (data) {
    const XRec *o = k->obj < k->dr->objs->len ? &g_array_index(k->dr->objs, XRec, k->obj) : NULL;
    k->obj++;
    if (o && o->len >= 8 && u16(o->d) == 0x15) {
      ot = u16(o->d + 4);
      id = u16(o->d + 6);
      for (guint i = 0; i + 4 <= o->len; i += 4 + u16(o->d + i + 2)) {
        guint ft = u16(o->d + i);
        if (ft == 0x09) ole = TRUE;
        if (ft == 0x04) macro = TRUE;
        if (!ft) break;
      }
    }
  }
  if (own.ok) *anc = own;
  Grp me = *g;
  if (has_child && g->r > g->l && g->b > g->t) {
    me.x = g->x + g->w * (child[0] - g->l) / (g->r - g->l);
    me.y = g->y + g->h * (child[1] - g->t) / (g->b - g->t);
    me.w = g->w * (child[2] - child[0]) / (g->r - g->l);
    me.h = g->h * (child[3] - child[1]) / (g->b - g->t);
  }
  if (inner) { inner->x = me.x; inner->y = me.y; inner->w = me.w; inner->h = me.h; }
  if (group_head || (flags & 0x0D)) return;
  char *text = box ? txo_text(k, txo) : NULL;
  if (ot == 0x19) {
    if (text) g_hash_table_insert(k->texts, GUINT_TO_POINTER(id), text);
    return;
  }
  if (ot == 5) { k->ld->keep->loss |= XLS_L_CHARTS; g_free(text); return; }
  if ((ot == 0x14 && !macro) || hidden || !anc->ok) { g_free(text); return; }
  if ((ot >= 0x0B && ot <= 0x14) || ot == 7) k->ld->keep->loss |= XLS_L_CONTROLS;
  if (ole) k->ld->keep->loss |= XLS_L_OLE;
  ShMedia *m = pib >= 1 && pib <= k->ld->blips->len ? k->ld->blips->pdata[pib - 1] : NULL;
  const char *geom = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(geoms); i++) if (geoms[i].type == type) geom = geoms[i].geom;
  if (!m && (type == 75 || (ot >= 0x0B && ot <= 0x14) || (!geom && !(text && *text)))) {
    if (type != 75) k->ld->keep->loss |= XLS_L_SHAPES;
    g_free(text);
    return;
  }
  if (!m && !geom) { geom = "rect"; k->ld->keep->loss |= XLS_L_SHAPES; }
  ShObject *ob = sh_object_new(k->sh->x, m ? SH_OBJ_IMAGE : SH_OBJ_SHAPE);
  ob->anchor = SH_ANCHOR_TWO;
  ob->edit_as = anc->flags & 1 ? 2 : anc->flags & 2 ? 1 : 0;
  ob->c1 = MIN(anc->c1, XLS_COLS - 1); ob->r1 = anc->r1;
  ob->c2 = CLAMP(anc->c2, ob->c1, XLS_COLS - 1); ob->r2 = MAX(anc->r2, ob->r1);
  ob->dx1 = MIN(anc->dx1, 1024) / 1024.0 * sh_col_width(k->sh, ob->c1);
  ob->dx2 = MIN(anc->dx2, 1024) / 1024.0 * sh_col_width(k->sh, ob->c2);
  ob->dy1 = MIN(anc->dy1, 256) / 256.0 * sh_row_height(k->sh, ob->r1);
  ob->dy2 = MIN(anc->dy2, 256) / 256.0 * sh_row_height(k->sh, ob->r2);
  if (me.w < 0) { me.x += me.w; me.w = -me.w; }
  if (me.h < 0) { me.y += me.h; me.h = -me.h; }
  if (has_child && (me.x || me.y || me.w != 1 || me.h != 1)) { ob->sub[0] = me.x; ob->sub[1] = me.y; ob->sub[2] = me.w; ob->sub[3] = me.h; }
  ob->rotation = fmod(rot, 360);
  if (!isfinite(ob->rotation)) ob->rotation = 0;
  ob->flip_h = (flags & 0x40) != 0;
  ob->flip_v = (flags & 0x80) != 0;
  if (m) {
    ob->media = sh_media_ref(m);
    for (int i = 0; i < 4; i++) ob->crop[i] = CLAMP(crop[i], 0, 0.99);
    g_free(text);
    return;
  }
  gboolean is_line = type == 20 || type == 32;
  ob->geom = g_strdup(geom);
  ob->fill = fill_b && !is_line ? opt_color(k, fill) : 0;
  ob->line = line_b ? opt_color(k, line) : 0;
  ob->line_w = CLAMP(lw / 9525.0, 0, 100);
  ob->text = text;
  ob->text_size = 10;
}

static void group_in(Wk *k, const ERec *c, Anc anc, Grp g, gboolean root) {
  if (++k->depth > 32) { k->depth--; return; }
  gsize at = 0;
  ERec r;
  gboolean first = TRUE;
  Grp inner = g;
  while (e_next(c->d, c->len, &at, &r)) {
    if (r.type == E_SP_C) {
      Anc a = root ? (Anc){0} : anc;
      if (first) { shape_in(k, &r, &anc, &g, TRUE, &inner); first = FALSE; if (root) inner = (Grp){0, 0, 1, 1, 0, 0, 0, 0}; }
      else shape_in(k, &r, &a, &inner, FALSE, NULL);
    } else if (r.type == E_SPGR_C) group_in(k, &r, anc, inner, FALSE);
  }
  k->depth--;
}

void xls_draw_in(Ld *ld, ShSheet *sh, XDraw *dr) {
  Wk k = {ld, sh, dr, 0, 0, g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free), 0};
  gsize at = 0;
  ERec c, r;
  while (e_next(dr->escher->data, dr->escher->len, &at, &c)) {
    if (c.type != E_DG_C) continue;
    gsize i = 0;
    while (e_next(c.d, c.len, &i, &r)) if (r.type == E_SPGR_C) group_in(&k, &r, (Anc){0}, (Grp){0, 0, 1, 1, 0, 0, 0, 0}, TRUE);
  }
  for (guint i = 0; i < dr->notes->len; i++) {
    const XRec *n = &g_array_index(dr->notes, XRec, i);
    if (n->len < 8 || u16(n->d + 2) >= XLS_COLS) continue;
    guint used;
    char *author = xls_rec_string(ld, n->d + 8, n->len - 8, TRUE, &used);
    const char *text = g_hash_table_lookup(k.texts, GUINT_TO_POINTER((guint)u16(n->d + 6)));
    if (!sh_note_at(sh->x, u16(n->d), u16(n->d + 2))) sh_note_new(sh->x, u16(n->d), u16(n->d + 2), *author ? author : NULL, text ? text : "");
    g_free(author);
  }
  g_hash_table_destroy(k.texts);
}

void xls_blip_free(gpointer p) { WBlip *b = p; g_bytes_unref(b->bytes); g_free(b); }

static guint e_begin(Buf *b, int ver, int inst, int type) { w16(b, ver | (inst << 4)); w16(b, type); w32(b, 0); return b->len; }
static void e_end(Buf *b, guint at) { set32(b, at - 4, b->len - at); }

typedef struct { guint16 id; guint32 v; } Prop;
static void e_opt(Buf *b, const Prop *p, int n) {
  guint at = e_begin(b, 3, n, E_OPT);
  for (int i = 0; i < n; i++) { w16(b, p[i].id); w32(b, p[i].v); }
  e_end(b, at);
}

static guint blip_out(Wr *w, GBytes *bytes, const char *mime) {
  gsize n;
  const guint8 *d = g_bytes_get_data(bytes, &n);
  int type = n > 8 && !memcmp(d, "\x89PNG", 4) ? 6 : n > 4 && d[0] == 0xFF && d[1] == 0xD8 ? 5
           : n > 88 && u32(d) == 1 && !memcmp(d + 40, " EMF", 4) ? 2 : n > 40 && u32(d) == 0x9AC6CDD7 ? 3 : 0;
  GBytes *own = NULL;
  if (!type) {
    GInputStream *in = g_memory_input_stream_new_from_bytes(bytes);
    GdkPixbuf *p = gdk_pixbuf_new_from_stream(in, NULL, NULL);
    g_object_unref(in);
    gchar *buf = NULL;
    gsize len = 0;
    if (p && gdk_pixbuf_save_to_buffer(p, &buf, &len, "png", NULL, NULL)) own = g_bytes_new_take(buf, len);
    g_clear_object(&p);
    if (!own) { w->loss |= XLS_L_IMAGES; return 0; }
    bytes = own;
    type = 6;
  }
  char *sum = g_compute_checksum_for_bytes(G_CHECKSUM_MD5, bytes);
  guint ix = GPOINTER_TO_UINT(g_hash_table_lookup(w->blip_ix, sum));
  if (!ix) {
    WBlip *x = g_new0(WBlip, 1);
    x->bytes = g_bytes_ref(bytes);
    x->type = type;
    for (int i = 0; i < 16; i++) x->uid[i] = (guint8)g_ascii_xdigit_value(sum[2 * i]) << 4 | g_ascii_xdigit_value(sum[2 * i + 1]);
    g_ptr_array_add(w->blips, x);
    ix = w->blips->len;
    g_hash_table_insert(w->blip_ix, sum, GUINT_TO_POINTER(ix));
  } else g_free(sum);
  ((WBlip *)w->blips->pdata[ix - 1])->refs++;
  if (own) g_bytes_unref(own);
  return ix;
}

static void find_cell(ShSheet *sh, gboolean rows, double px, int *cell, int *off) {
  int max = rows ? XLS_ROWS : XLS_COLS, i = 0;
  double sz = 0;
  for (; i < max; i++) {
    sz = rows ? sh_row_height(sh, i) : sh_col_width(sh, i);
    if (px < sz) break;
    px -= sz;
  }
  if (i == max) { i = max - 1; px = sz; }
  *cell = i;
  *off = sz > 0 ? (int)CLAMP(lround(MAX(px, 0) / sz * (rows ? 256 : 1024)), 0, rows ? 255 : 1023) : 0;
}

static double cell_pos(ShSheet *sh, gboolean rows, int cell, double off) {
  double s = 0;
  for (int i = 0; i < MIN(cell, rows ? XLS_ROWS : XLS_COLS); i++) s += rows ? sh_row_height(sh, i) : sh_col_width(sh, i);
  return s + off;
}

static void object_box(ShSheet *sh, const ShObject *o, double *x, double *y, double *w, double *h) {
  gboolean abs = o->anchor == SH_ANCHOR_ABS, two = o->anchor == SH_ANCHOR_TWO;
  *x = abs ? o->dx1 : cell_pos(sh, FALSE, o->c1, o->dx1);
  *y = abs ? o->dy1 : cell_pos(sh, TRUE, o->r1, o->dy1);
  *w = two ? cell_pos(sh, FALSE, o->c2, o->dx2) - *x : o->w;
  *h = two ? cell_pos(sh, TRUE, o->r2, o->dy2) - *y : o->h;
  if (o->sub[2] > 0 || o->sub[3] > 0) { *x += o->sub[0] * *w; *y += o->sub[1] * *h; *w *= o->sub[2]; *h *= o->sub[3]; }
}

static void e_anchor(Buf *b, ShSheet *sh, const ShObject *o) {
  double x, y, w, h;
  int c, r, dx, dy;
  object_box(sh, o, &x, &y, &w, &h);
  guint at = e_begin(b, 0, 0, E_ANCHOR);
  w16(b, o->edit_as == 2 || o->anchor == SH_ANCHOR_ABS ? 3 : o->edit_as == 1 || o->anchor == SH_ANCHOR_ONE ? 2 : 0);
  for (int i = 0; i < 2; i++) {
    find_cell(sh, FALSE, i ? x + MAX(w, 0) : x, &c, &dx);
    find_cell(sh, TRUE, i ? y + MAX(h, 0) : y, &r, &dy);
    w16(b, c); w16(b, dx); w16(b, r); w16(b, dy);
  }
  e_end(b, at);
}

static guint32 e_color(guint32 rgb) { return ((rgb >> 16) & 0xFF) | (rgb & 0xFF00) | ((rgb & 0xFF) << 16); }

static void flush_drawing(Buf *b, Buf *e, guint *done) {
  guint s = rec_begin(b, R_MSODRAWING);
  g_byte_array_append(b, e->data + *done, e->len - *done);
  rec_end(b, s);
  *done = e->len;
}

static void write_obj(Buf *b, int ot, guint id) {
  guint s = rec_begin(b, R_OBJ);
  w16(b, 0x15); w16(b, 0x12); w16(b, ot); w16(b, id);
  w16(b, ot == 0x19 ? 0x4011 : 0x6011);
  w32(b, 0); w32(b, 0); w32(b, 0);
  if (ot == 8) { w16(b, 7); w16(b, 2); w16(b, 0xFFFF); w16(b, 8); w16(b, 2); w16(b, 1); }
  if (ot == 0x19) { w16(b, 0x0D); w16(b, 0x16); for (int i = 0; i < 22; i++) w8(b, 0); }
  w32(b, 0);
  rec_end(b, s);
}

static void write_txo(Buf *b, const char *text, gboolean center) {
  guint n;
  guint16 *u = xls_to_units(text, 32000, &n);
  guint s = rec_begin(b, R_TXO);
  w16(b, 0x0200 | (center ? 2 << 1 | 2 << 4 : 1 << 1 | 1 << 4));
  w16(b, 0); w32(b, 0); w16(b, 0);
  w16(b, n); w16(b, n ? 16 : 0); w32(b, 0);
  rec_end(b, s);
  for (guint i = 0; i < n;) {
    guint k = MIN(n - i, 4000u);
    s = rec_begin(b, R_CONTINUE);
    w8(b, 1);
    for (guint z = 0; z < k; z++) w16(b, u[i + z]);
    rec_end(b, s);
    i += k;
  }
  if (n) {
    s = rec_begin(b, R_CONTINUE);
    w16(b, 0); w16(b, 0); w32(b, 0);
    w16(b, n); w16(b, 0); w32(b, 0);
    rec_end(b, s);
  }
  g_free(u);
}

void xls_draw_out(Wr *w, Buf *b, ShSheet *sh, int index) {
  const ShExtras *x = sh->x;
  GArray *pics = g_array_new(FALSE, FALSE, sizeof(guint));
  guint count = 0, notes = 0;
  for (guint i = 0; i < x->objects->len; i++) {
    const ShObject *o = x->objects->pdata[i];
    guint p = 0;
    if (o->media && o->media->bytes && o->kind != SH_OBJ_SHAPE) {
      if (o->kind == SH_OBJ_CHART) {
        double px, py, pw, ph;
        object_box(sh, o, &px, &py, &pw, &ph);
        GBytes *png = ods_chart_png(w->book, o, pw, ph);
        if (png) { p = blip_out(w, png, "image/png"); g_bytes_unref(png); }
        else w->loss |= XLS_L_CHARTS;
      } else p = blip_out(w, o->media->bytes, o->media->mime);
    }
    g_array_append_val(pics, p);
    if (p || o->kind == SH_OBJ_SHAPE) count++;
  }
  for (guint i = 0; i < x->notes->len; i++) {
    const ShNote *n = x->notes->pdata[i];
    if (n->r < XLS_ROWS && n->c < XLS_COLS) notes++;
  }
  if (!count && !notes) { g_array_free(pics, TRUE); return; }
  guint cluster = 1;
  for (guint i = 0; i < w->drawings->len; i++) cluster += (g_array_index(w->drawings, WDg, i).shapes + 1023) / 1024;
  WDg dg = {count + notes + 1, cluster * 1024 + count + notes};
  g_array_append_val(w->drawings, dg);
  guint32 id = cluster * 1024;
  guint obj = 0, done = 0;
  Buf *e = g_byte_array_new();
  guint top = e_begin(e, 15, 0, E_DG_C);
  guint at = e_begin(e, 0, w->drawings->len, E_DG);
  w32(e, dg.shapes); w32(e, dg.last);
  e_end(e, at);
  guint tree = e_begin(e, 15, 0, E_SPGR_C), sp = e_begin(e, 15, 0, E_SP_C);
  at = e_begin(e, 1, 0, E_SPGR); w32(e, 0); w32(e, 0); w32(e, 0); w32(e, 0); e_end(e, at);
  at = e_begin(e, 2, 0, E_SP); w32(e, id++); w32(e, 5); e_end(e, at);
  e_end(e, sp);
  typedef struct { guint at; int ot; const char *text; gboolean center; } Cut;
  GArray *cuts = g_array_new(FALSE, FALSE, sizeof(Cut));
  for (guint i = 0; i < x->objects->len; i++) {
    const ShObject *o = x->objects->pdata[i];
    guint pic = g_array_index(pics, guint, i);
    if (!pic && o->kind != SH_OBJ_SHAPE) continue;
    guint type = 75;
    const char *text = o->text && *o->text && !pic ? o->text : NULL;
    if (!pic) {
      type = 1;
      for (guint k = 0; k < G_N_ELEMENTS(geoms); k++) if (!g_strcmp0(geoms[k].geom, o->geom)) { type = geoms[k].type; break; }
    }
    sp = e_begin(e, 15, 0, E_SP_C);
    at = e_begin(e, 2, type, E_SP);
    w32(e, id++);
    w32(e, 0xA00 | (o->flip_h ? 0x40 : 0) | (o->flip_v ? 0x80 : 0));
    e_end(e, at);
    Prop p[12];
    int np = 0;
    double rot = fmod(o->rotation, 360);
    if (rot) p[np++] = (Prop){4, (guint32)(gint32)lround(rot * 65536)};
    if (pic) {
      static const guint8 side[4] = {1, 3, 0, 2};
      p[np++] = (Prop){127, 0x00800080};
      for (int k = 0; k < 4; k++) if (o->kind == SH_OBJ_IMAGE && o->crop[side[k]]) p[np++] = (Prop){256 + k, (guint32)lround(o->crop[side[k]] * 65536)};
      p[np++] = (Prop){260 | 0x4000, pic};
      p[np++] = (Prop){447, 0x00100000};
      p[np++] = (Prop){511, 0x00080000};
    } else {
      if (o->fill) p[np++] = (Prop){385, e_color(o->fill)};
      p[np++] = (Prop){447, 0x00100000 | (o->fill ? 0x10 : 0)};
      if (o->line) p[np++] = (Prop){448, e_color(o->line)};
      if (o->line) p[np++] = (Prop){459, (guint32)CLAMP(lround(o->line_w * 9525), 0, 2000000)};
      p[np++] = (Prop){511, 0x00080000 | (o->line ? 8 : 0)};
    }
    e_opt(e, p, np);
    e_anchor(e, sh, o);
    at = e_begin(e, 0, 0, E_DATA);
    Cut c = {e->len, pic ? 8 : type == 1 ? 2 : type == 3 ? 3 : type == 20 ? 1 : 0x1E, NULL, FALSE};
    g_array_append_val(cuts, c);
    if (text) {
      at = e_begin(e, 0, 0, E_TEXTBOX);
      c = (Cut){e->len, -1, text, o->text_center};
      g_array_append_val(cuts, c);
    }
    e_end(e, sp);
  }
  for (guint i = 0; i < x->notes->len; i++) {
    const ShNote *n = x->notes->pdata[i];
    if (n->r >= XLS_ROWS || n->c >= XLS_COLS) continue;
    static const Prop p[] = {{128, 0}, {191, 0x00080008}, {344, 0}, {385, 0x08000050}, {387, 0x08000050}, {447, 0x00110010}, {959, 0x00020002}};
    sp = e_begin(e, 15, 0, E_SP_C);
    at = e_begin(e, 2, 202, E_SP); w32(e, id++); w32(e, 0xA00); e_end(e, at);
    e_opt(e, p, G_N_ELEMENTS(p));
    int c1 = MIN(n->c + 1, XLS_COLS - 4), r1 = CLAMP(n->r - 1, 0, XLS_ROWS - 7);
    at = e_begin(e, 0, 0, E_ANCHOR);
    w16(e, 3);
    w16(e, c1); w16(e, 240); w16(e, r1); w16(e, 100); w16(e, c1 + 2); w16(e, 480); w16(e, r1 + 5); w16(e, 100);
    e_end(e, at);
    at = e_begin(e, 0, 0, E_DATA);
    Cut c = {e->len, 0x19, NULL, FALSE};
    g_array_append_val(cuts, c);
    at = e_begin(e, 0, 0, E_TEXTBOX);
    c = (Cut){e->len, -1, n->text ? n->text : "", FALSE};
    g_array_append_val(cuts, c);
    e_end(e, sp);
  }
  e_end(e, tree);
  e_end(e, top);
  guint total = e->len;
  for (guint i = 0; i < cuts->len; i++) {
    const Cut *c = &g_array_index(cuts, Cut, i);
    e->len = c->at;
    flush_drawing(b, e, &done);
    if (c->ot >= 0) write_obj(b, c->ot, ++obj);
    else write_txo(b, c->text, c->center);
  }
  e->len = total;
  guint note_id = count;
  for (guint i = 0; i < x->notes->len; i++) {
    const ShNote *n = x->notes->pdata[i];
    if (n->r >= XLS_ROWS || n->c >= XLS_COLS) continue;
    guint s = rec_begin(b, R_NOTE);
    w16(b, n->r); w16(b, n->c); w16(b, 0); w16(b, ++note_id);
    wstr(b, n->author && *n->author ? n->author : " ", TRUE, 54);
    w8(b, 0);
    rec_end(b, s);
  }
  g_array_free(cuts, TRUE);
  g_array_free(pics, TRUE);
  g_byte_array_free(e, TRUE);
}

void xls_dgg_out(Wr *w, Buf *g) {
  if (!w->drawings->len) return;
  Buf *e = g_byte_array_new();
  guint shapes = 0, clusters = 0, last = 0;
  for (guint i = 0; i < w->drawings->len; i++) {
    const WDg *d = &g_array_index(w->drawings, WDg, i);
    shapes += d->shapes;
    clusters += (d->shapes + 1023) / 1024;
    last = d->last + 1;
  }
  guint top = e_begin(e, 15, 0, E_DGG_C), at = e_begin(e, 0, 0, E_DGG);
  w32(e, last); w32(e, clusters + 1); w32(e, shapes); w32(e, w->drawings->len);
  for (guint i = 0; i < w->drawings->len; i++)
    for (guint left = g_array_index(w->drawings, WDg, i).shapes; left;) {
      guint n = MIN(left, 1024u);
      w32(e, i + 1); w32(e, n);
      left -= n;
    }
  e_end(e, at);
  if (w->blips->len) {
    guint store = e_begin(e, 15, w->blips->len, E_BSTORE);
    for (guint i = 0; i < w->blips->len; i++) {
      const WBlip *p = w->blips->pdata[i];
      gsize n;
      const guint8 *d = g_bytes_get_data(p->bytes, &n);
      guint bse = e_begin(e, 2, p->type, E_BSE);
      w8(e, p->type); w8(e, p->type < 4 ? 4 : p->type);
      g_byte_array_append(e, p->uid, 16);
      w16(e, 0xFF);
      guint size = e->len;
      w32(e, 0); w32(e, p->refs); w32(e, 0); w32(e, 0);
      guint blip = e_begin(e, 0, p->type == 6 ? 0x6E0 : p->type == 5 ? 0x46A : p->type == 2 ? 0x3D4 : 0x216, p->type == 6 ? E_PNG : p->type == 5 ? E_JPEG : p->type == 2 ? E_EMF : E_WMF);
      g_byte_array_append(e, p->uid, 16);
      if (p->type >= 5) w8(e, 0xFF);
      else {
        double cx, cy;
        gint32 box[4];
        if (p->type == 2) {
          for (int k = 0; k < 4; k++) box[k] = (gint32)u32(d + 8 + 4 * k);
          cx = ((double)(gint32)u32(d + 32) - (gint32)u32(d + 24)) * 360;
          cy = ((double)(gint32)u32(d + 36) - (gint32)u32(d + 28)) * 360;
        } else {
          for (int k = 0; k < 4; k++) box[k] = (gint16)u16(d + 6 + 2 * k);
          double inch = MAX(u16(d + 14), 1);
          cx = (box[2] - box[0]) / inch * 914400;
          cy = (box[3] - box[1]) / inch * 914400;
          d += 22;
          n -= 22;
        }
        w32(e, n);
        for (int k = 0; k < 4; k++) w32(e, box[k]);
        w32(e, (gint32)CLAMP(cx, 0, 2e9)); w32(e, (gint32)CLAMP(cy, 0, 2e9));
        w32(e, n);
        w8(e, 0xFE); w8(e, 0xFE);
      }
      g_byte_array_append(e, d, n);
      e_end(e, blip);
      set32(e, size, e->len - blip + 8);
      e_end(e, bse);
    }
    e_end(e, store);
  }
  static const Prop p[] = {{191, 0x00080008}, {385, 0x08000041}, {448, 0x08000040}};
  e_opt(e, p, G_N_ELEMENTS(p));
  at = e_begin(e, 0, 4, E_SPLIT);
  w32(e, 0x0800000D); w32(e, 0x0800000C); w32(e, 0x08000017); w32(e, 0x100000F7);
  e_end(e, at);
  e_end(e, top);
  for (guint i = 0; i < e->len; i += XLS_REC) {
    guint s = rec_begin(g, i / XLS_REC < 2 ? R_MSODRAWINGGROUP : R_CONTINUE);
    g_byte_array_append(g, e->data + i, MIN(e->len - i, (guint)XLS_REC));
    rec_end(g, s);
  }
  g_byte_array_free(e, TRUE);
}
