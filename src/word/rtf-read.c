#include "word.h"
#include <string.h>
#include <stdlib.h>

enum { D_TEXT, D_SKIP, D_FONTS, D_COLORS, D_STYLES, D_STYLE, D_INST, D_PICT, D_LIST, D_LISTOVR };

typedef struct {
  int dest;
  int uc;
  gboolean b, i, u, strike, caps, hidden;
  int sz, font, cf, hl, cb, valign;
  int jc, li, ri, fi, sb, sa, sl, slmult, ls, ilvl, outline, style;
  gboolean intbl;
  WTab tabs[16], tab;
  int ntab;
  int sub;
  char *link;
} St;

typedef struct {
  WBuild wb;
  gboolean para_open, cell_text;
  WTable *t;
  WRow *row;
  WCell *cell;
  WBuild cb;
  GArray *cellx, *cell_vm, *grid_rows;
  WPart *part;
} Bld;

typedef struct {
  WDoc *d;
  const char *p, *end;
  GArray *stack;
  St st;
  int cp;
  GHashTable *fonts;
  GPtrArray *colors;
  int r, g, b;
  GString *fontname, *stylename, *hex, *inst, *bytes;
  int cur_font, cur_style;
  GHashTable *style_heading;
  GHashTable *lists;
  GHashTable *ls2list;
  GHashTable *ls_num;
  int list_id, list_nfc, list_levels, ovr_list;
  int deff;
  int pic_type, picw, pich, picwgoal, pichgoal, scalex, scaley;
  GPtrArray *links;
  WSectNew def, sect;
  char *pending;
  gboolean facing, chftn;
  GArray *subs;
  WBuild wb;
  gboolean para_open;
  WTable *t;
  WRow *row;
  WCell *cell;
  WBuild cb;
  gboolean cell_text;
  GArray *cellx;
  GArray *cell_vm;
  GArray *grid_rows;
} R;

#define MAXT 24

static GtkTextTag *font_tag(WDoc *d, const char *name) {
  char *e = g_markup_escape_text(name, -1);
  char *raw = g_strdup_printf("<w:rFonts w:ascii=\"%s\" w:hAnsi=\"%s\" w:cs=\"%s\"/>", e, e, e);
  GtkTextTag *t = wt_font(d, raw, g_intern_string(name));
  g_free(raw);
  g_free(e);
  return t;
}

static const char *color(R *r, int idx) { return idx > 0 && idx < (int)r->colors->len ? r->colors->pdata[idx] : NULL; }

static void put_pending(R *r) {
  if (!r->pending || r->subs->len) return;
  char *x = r->pending;
  r->pending = NULL;
  wd_sect_end(r->d, &r->wb, x);
  g_free(x);
}

static WBuild *target(R *r) {
  put_pending(r);
  if (r->st.intbl) {
    if (!r->t) {
      r->t = wtab_new();
      r->grid_rows = g_array_new(FALSE, FALSE, sizeof(GArray *));
    }
    if (!r->row) { r->row = g_new0(WRow, 1); r->row->cells = g_ptr_array_new(); }
    if (!r->cell) {
      r->cell = wtab_cell_new(r->d);
      wb_init(&r->cb, r->d, r->cell->buf);
      r->cell_text = FALSE;
    }
    return &r->cb;
  }
  return &r->wb;
}

static void close_table(R *r);

static int run_tags(R *r, GtkTextTag **t) {
  WDoc *d = r->d;
  St *s = &r->st;
  int n = 0;
  const char *fn = g_hash_table_lookup(r->fonts, GINT_TO_POINTER(s->font));
  if (fn && s->font != r->deff) t[n++] = font_tag(d, fn);
  if (s->b) t[n++] = wt_bool(d, WK_BOLD, TRUE);
  if (s->i) t[n++] = wt_bool(d, WK_ITALIC, TRUE);
  if (s->u) t[n++] = wt_str(d, WK_UNDERLINE, "single");
  if (s->strike) t[n++] = wt_bool(d, WK_STRIKE, TRUE);
  if (s->caps) t[n++] = wt_bool(d, WK_SMALLCAPS, TRUE);
  if (s->hidden) t[n++] = wt_bool(d, WK_HIDDEN, TRUE);
  if (s->sz && s->sz != 24) t[n++] = wt_int(d, WK_SIZE, s->sz);
  if (color(r, s->cf)) t[n++] = wt_str(d, WK_COLOR, color(r, s->cf));
  const char *bg = color(r, s->hl) ? color(r, s->hl) : color(r, s->cb);
  if (bg) t[n++] = wt_str(d, WK_SHADE, bg);
  if (s->valign) t[n++] = wt_int(d, WK_VALIGN, s->valign);
  if (s->link) t[n++] = wt_str(d, WK_LINK, s->link);
  return n;
}

static void flush_bytes(R *r);

static void emit(R *r, const char *text, int len) {
  if (r->st.dest != D_TEXT || !len) return;
  if (!r->st.intbl && r->t) close_table(r);
  WBuild *wb = target(r);
  GtkTextTag *t[MAXT];
  int n = run_tags(r, t);
  wb_text(wb, text, len, t, n);
  if (wb == &r->cb) r->cell_text = TRUE;
  else r->para_open = TRUE;
}

static void emit_obj(R *r, WObj *o) {
  if (!r->st.intbl && r->t) close_table(r);
  WBuild *wb = target(r);
  GtkTextTag *t[MAXT];
  int n = run_tags(r, t);
  wb_obj(wb, o, t, n);
  if (wb == &r->cb) r->cell_text = TRUE;
  else r->para_open = TRUE;
}

static void swap_out(R *r, Bld *b) {
  *b = (Bld){r->wb, r->para_open, r->cell_text, r->t, r->row, r->cell, r->cb, r->cellx, r->cell_vm, r->grid_rows, r->d->build_part};
  r->para_open = r->cell_text = FALSE;
  r->t = NULL; r->row = NULL; r->cell = NULL;
  r->cellx = r->cell_vm = r->grid_rows = NULL;
}

static void swap_in(R *r, Bld *b) {
  if (r->cellx) g_array_unref(r->cellx);
  if (r->cell_vm) g_array_unref(r->cell_vm);
  r->wb = b->wb; r->para_open = b->para_open; r->cell_text = b->cell_text;
  r->t = b->t; r->row = b->row; r->cell = b->cell; r->cb = b->cb;
  r->cellx = b->cellx; r->cell_vm = b->cell_vm; r->grid_rows = b->grid_rows;
  r->d->build_part = b->part;
}

static void reset_char(R *r);
static void reset_para(St *s);

static void sub_state(R *r) {
  reset_char(r);
  reset_para(&r->st);
  r->st.link = NULL;
  r->st.dest = D_TEXT;
  r->st.sub = r->subs->len;
}

static void note_start(R *r) {
  if (!r->st.intbl && r->t) close_table(r);
  while (r->p < r->end && strchr(" \r\n", *r->p)) r->p++;
  gboolean end = r->end - r->p > 7 && !strncmp(r->p, "\\ftnalt", 7);
  WBuild *wb = target(r), nb;
  GtkTextTag *t[MAXT];
  int n = run_tags(r, t);
  WPart *was = r->d->build_part;
  wd_note_start(r->d, wb, &nb, end, !r->chftn, FALSE, t, n);
  r->chftn = FALSE;
  if (wb == &r->cb) r->cell_text = TRUE; else r->para_open = TRUE;
  Bld b;
  swap_out(r, &b);
  b.part = was;
  r->wb = nb;
  g_array_append_val(r->subs, b);
  sub_state(r);
}

static void header_start(R *r, const char *w) {
  gboolean footer = w[0] == 'f';
  char k = w[6];
  if (k == 'l' && !r->facing) { r->st.dest = D_SKIP; return; }
  char *rid;
  WPart *p = wd_part_new(r->d, footer, &rid);
  const char *id = g_intern_string(rid), **to = r->sect.rid + (footer ? 3 : 0);
  g_free(rid);
  if (k == 'l') { to[2] = id; r->d->even_odd = TRUE; }
  else if (k == 'f') to[1] = id;
  else { to[0] = id; if (!k) to[2] = id; }
  Bld b;
  swap_out(r, &b);
  g_array_append_val(r->subs, b);
  r->d->build_part = p;
  wb_init(&r->wb, r->d, p->flow->b);
  sub_state(r);
}

static void para_end(R *r, gboolean force) {
  flush_bytes(r);
  WDoc *d = r->d;
  St *s = &r->st;
  if (!s->intbl && r->t) close_table(r);
  WBuild *wb = target(r);
  GtkTextTag *pt[12];
  int np = 0;
  const char *sid = ws_default_para(d);
  int lvl = s->outline >= 0 ? s->outline + 1 : 0;
  if (!lvl && s->style >= 0) lvl = GPOINTER_TO_INT(g_hash_table_lookup(r->style_heading, GINT_TO_POINTER(s->style)));
  if (lvl) {
    char k[16];
    if (lvl < 0) g_strlcpy(k, "Title", sizeof k);
    else g_snprintf(k, sizeof k, "Heading%d", MIN(lvl, 3));
    WStyle *hs = ws_ensure_builtin(d, k);
    if (hs) sid = hs->id;
  }
  pt[np++] = wt_str(d, WK_PSTYLE, sid);
  if (s->jc) pt[np++] = wt_int(d, WK_JC, s->jc);
  int num = 0;
  if (s->ls > 0) {
    num = GPOINTER_TO_INT(g_hash_table_lookup(r->ls_num, GINT_TO_POINTER(s->ls)));
    if (!num) {
      int lid = GPOINTER_TO_INT(g_hash_table_lookup(r->ls2list, GINT_TO_POINTER(s->ls)));
      int nfc = lid ? GPOINTER_TO_INT(g_hash_table_lookup(r->lists, GINT_TO_POINTER(lid))) - 1 : 23;
      num = wn_new_list(d, nfc == 23 || nfc < 0);
      g_hash_table_insert(r->ls_num, GINT_TO_POINTER(s->ls), GINT_TO_POINTER(num));
    }
    pt[np++] = wt_num(d, num, CLAMP(s->ilvl, 0, 8));
  }
  if (!num && (s->li || s->ri || s->fi)) pt[np++] = wt_ind(d, s->li, s->ri, s->fi);
  if (s->sb || s->sa || s->sl) {
    int line = WUNSET, rule = 0;
    if (s->sl) { if (s->slmult) { line = ABS(s->sl); rule = 0; } else if (s->sl < 0) { line = -s->sl; rule = 1; } else { line = s->sl; rule = 2; } }
    pt[np++] = wt_spacing(d, s->sb, s->sa, line, rule);
  }
  GtkTextTag *tt = wd_tabs_tag(d, s->tabs, s->ntab, 0);
  if (tt) pt[np++] = tt;
  (void)force;
  wb_para(wb, pt, np, NULL, 0);
  if (wb == &r->cb) r->cell_text = TRUE;
  r->para_open = FALSE;
}

static void cell_end(R *r) {
  flush_bytes(r);
  gboolean was = r->st.intbl;
  r->st.intbl = TRUE;
  WBuild *wb = target(r);
  (void)wb;
  if (r->cb.offset > r->cb.para_start || !r->cell_text) para_end(r, TRUE);
  wb_done(&r->cb);
  g_ptr_array_add(r->row->cells, r->cell);
  r->cell = NULL;
  r->st.intbl = was;
}

static void row_end(R *r) {
  if (!r->t) return;
  if (r->cell) cell_end(r);
  if (!r->row) return;
  GArray *b = g_array_new(FALSE, FALSE, sizeof(int));
  if (r->cellx) {
    int left = 0;
    g_array_append_val(b, left);
    for (guint i = 0; i < r->cellx->len; i++) g_array_append_val(b, g_array_index(r->cellx, int, i));
    for (guint i = 0; i < r->row->cells->len && r->cell_vm && i < r->cell_vm->len; i++)
      ((WCell *)r->row->cells->pdata[i])->vmerge = g_array_index(r->cell_vm, int, i);
  }
  g_array_append_val(r->grid_rows, b);
  g_ptr_array_add(r->t->rows, r->row);
  r->row = NULL;
}

static gint icmp(gconstpointer a, gconstpointer b) { return *(const int *)a - *(const int *)b; }

static int near_idx(GArray *grid, int v) {
  int best = 0, bd = G_MAXINT;
  for (guint i = 0; i < grid->len; i++) {
    int dd = ABS(g_array_index(grid, int, i) - v);
    if (dd < bd) { bd = dd; best = i; }
  }
  return best;
}

static void close_table(R *r) {
  WDoc *d = r->d;
  if (!r->t) return;
  if (r->cell || r->row) row_end(r);
  WTable *t = r->t;
  r->t = NULL;
  GArray *grid = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint i = 0; i < r->grid_rows->len; i++) {
    GArray *b = g_array_index(r->grid_rows, GArray *, i);
    for (guint k = 0; k < b->len; k++) {
      int v = g_array_index(b, int, k);
      gboolean have = FALSE;
      for (guint j = 0; j < grid->len; j++) if (ABS(g_array_index(grid, int, j) - v) < 30) have = TRUE;
      if (!have) g_array_append_val(grid, v);
    }
  }
  g_array_sort(grid, icmp);
  int text_w = d->pg_w - d->mar_l - d->mar_r;
  if (grid->len < 2) {
    int ncol = 1;
    for (guint i = 0; i < t->rows->len; i++) ncol = MAX(ncol, (int)((WRow *)t->rows->pdata[i])->cells->len);
    g_array_set_size(grid, 0);
    for (int k = 0; k <= ncol; k++) { int v = text_w * k / ncol; g_array_append_val(grid, v); }
  }
  for (guint k = 0; k + 1 < grid->len; k++) {
    int w = g_array_index(grid, int, k + 1) - g_array_index(grid, int, k);
    g_array_append_val(t->cols, w);
  }
  for (guint i = 0; i < t->rows->len; i++) {
    WRow *row = t->rows->pdata[i];
    GArray *b = i < r->grid_rows->len ? g_array_index(r->grid_rows, GArray *, i) : NULL;
    for (guint k = 0; k < row->cells->len; k++) {
      WCell *cl = row->cells->pdata[k];
      int w = 0;
      if (b && k + 1 < b->len) {
        cl->span = MAX(1, near_idx(grid, g_array_index(b, int, k + 1)) - near_idx(grid, g_array_index(b, int, k)));
        w = g_array_index(b, int, k + 1) - g_array_index(b, int, k);
      }
      GString *x = g_string_new("<w:tcPr>");
      g_string_append_printf(x, "<w:tcW w:w=\"%d\" w:type=\"dxa\"/>", MAX(0, w));
      if (cl->span > 1) g_string_append_printf(x, "<w:gridSpan w:val=\"%d\"/>", cl->span);
      if (cl->vmerge) g_string_append(x, cl->vmerge == 1 ? "<w:vMerge w:val=\"restart\"/>" : "<w:vMerge/>");
      g_string_append(x, "</w:tcPr>");
      cl->tcpr = g_string_free(x, FALSE);
    }
    if (b) g_array_unref(b);
  }
  g_array_unref(r->grid_rows);
  r->grid_rows = NULL;
  g_array_unref(grid);
  for (int i = 0; i < 6; i++) t->bdr[i] = 4;
  t->tblpr = g_strdup("<w:tblPr><w:tblW w:w=\"0\" w:type=\"auto\"/><w:tblBorders>"
                      "<w:top w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                      "<w:left w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                      "<w:bottom w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                      "<w:right w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                      "<w:insideH w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                      "<w:insideV w:val=\"single\" w:sz=\"4\" w:space=\"0\" w:color=\"auto\"/>"
                      "</w:tblBorders><w:tblLayout w:type=\"fixed\"/></w:tblPr>");
  wtab_finish(t);
  WObj *o = wo_new(WO_TABLE);
  o->table = t;
  GtkTextTag *bt = wt_block(d, 0, 0);
  if (r->para_open) para_end(r, TRUE);
  wb_obj(&r->wb, o, &bt, 1);
  wb_para(&r->wb, &bt, 1, NULL, 0);
  wo_unref(o);
}

static void flush_bytes(R *r) {
  if (!r->bytes->len) return;
  char cs[16];
  g_snprintf(cs, sizeof cs, "CP%d", r->cp);
  char *u = g_convert(r->bytes->str, r->bytes->len, "UTF-8", cs, NULL, NULL, NULL);
  if (!u) u = g_convert(r->bytes->str, r->bytes->len, "UTF-8", "CP1252", NULL, NULL, NULL);
  g_string_truncate(r->bytes, 0);
  if (!u) return;
  switch (r->st.dest) {
  case D_TEXT: emit(r, u, strlen(u)); break;
  case D_FONTS: g_string_append(r->fontname, u); break;
  case D_STYLE: g_string_append(r->stylename, u); break;
  case D_INST: g_string_append(r->inst, u); break;
  default: break;
  }
  g_free(u);
}

static void text(R *r, const char *t, int len) {
  flush_bytes(r);
  switch (r->st.dest) {
  case D_TEXT: emit(r, t, len); break;
  case D_FONTS: {
    for (int i = 0; i < len; i++) {
      if (t[i] == ';') {
        char *nm = g_strstrip(g_strdup(r->fontname->str));
        g_hash_table_replace(r->fonts, GINT_TO_POINTER(r->cur_font), nm);
        g_string_truncate(r->fontname, 0);
      } else g_string_append_c(r->fontname, t[i]);
    }
    break;
  }
  case D_COLORS:
    for (int i = 0; i < len; i++)
      if (t[i] == ';') {
        char hx[8];
        g_snprintf(hx, sizeof hx, "%02X%02X%02X", MAX(0, r->r), MAX(0, r->g), MAX(0, r->b));
        g_ptr_array_add(r->colors, r->r < 0 ? NULL : (gpointer)g_intern_string(hx));
        r->r = r->g = r->b = -1;
      }
    break;
  case D_STYLE: g_string_append_len(r->stylename, t, len); break;
  case D_INST: g_string_append_len(r->inst, t, len); break;
  case D_PICT: g_string_append_len(r->hex, t, len); break;
  default: break;
  }
}

static void style_done(R *r) {
  char *nm = g_strstrip(g_strdup(r->stylename->str));
  char *semi = strchr(nm, ';');
  if (semi) *semi = 0;
  int lvl = 0;
  if (!g_ascii_strncasecmp(nm, "heading ", 8)) lvl = atoi(nm + 8);
  else if (g_str_has_prefix(nm, "Заголовок ")) lvl = atoi(nm + strlen("Заголовок "));
  else if (!g_ascii_strcasecmp(nm, "title") || !strcmp(nm, "Название")) lvl = -1;
  if (lvl) g_hash_table_insert(r->style_heading, GINT_TO_POINTER(r->cur_style), GINT_TO_POINTER(lvl));
  g_free(nm);
  g_string_truncate(r->stylename, 0);
}

static void pict_done(R *r) {
  GString *h = r->hex;
  if (!h->len || !r->pic_type) { if (h->len) r->d->lost |= WL_PICTURES; g_string_truncate(h, 0); return; }
  GByteArray *bin = g_byte_array_sized_new(h->len / 2);
  int hi = -1;
  for (gsize i = 0; i < h->len; i++) {
    int v = g_ascii_xdigit_value(h->str[i]);
    if (v < 0) continue;
    if (hi < 0) hi = v;
    else { guint8 b = hi << 4 | v; g_byte_array_append(bin, &b, 1); hi = -1; }
  }
  g_string_truncate(h, 0);
  WObj *o = wo_new(WO_IMAGE);
  o->in_run = TRUE;
  int w = r->picwgoal ? r->picwgoal : r->picw * 15, ht = r->pichgoal ? r->pichgoal : r->pich * 15;
  if (r->pic_type == 4) {
    if (!r->picwgoal) w = (int)(r->picw * 0.567);
    if (!r->pichgoal) ht = (int)(r->pich * 0.567);
    o->img = wo_wmf(bin->data, bin->len, w, ht);
    g_byte_array_unref(bin);
  } else o->img = g_byte_array_free_to_bytes(bin);
  const char *ext = wo_img_ext(o->img);
  o->img_ext = g_strdup(ext ? ext : r->pic_type == 1 ? "png" : "jpeg");
  w = w * (r->scalex ? r->scalex : 100) / 100;
  ht = ht * (r->scaley ? r->scaley : 100) / 100;
  o->g.cx = w > 0 ? w * 635 : 914400;
  o->g.cy = ht > 0 ? ht * 635 : 914400;
  int maxw = (r->d->pg_w - r->d->mar_l - r->d->mar_r) * 635;
  if (o->g.cx > maxw) { o->g.cy = (int)((double)o->g.cy * maxw / o->g.cx); o->g.cx = maxw; }
  St saved = r->st;
  r->st.dest = D_TEXT;
  emit_obj(r, o);
  r->st = saved;
  wo_unref(o);
}

static char *field_url(const char *code) {
  const char *h = strstr(code, "HYPERLINK");
  if (!h) return NULL;
  h += 9;
  const char *q = strchr(h, '"');
  if (q) {
    const char *e = strchr(q + 1, '"');
    if (e) return g_strndup(q + 1, e - q - 1);
  }
  while (*h == ' ') h++;
  const char *e = h;
  while (*e && *e != ' ' && *e != '}') e++;
  return e > h ? g_strndup(h, e - h) : NULL;
}

static void reset_char(R *r) {
  St *s = &r->st;
  s->b = s->i = s->u = s->strike = s->caps = s->hidden = FALSE;
  s->sz = 24; s->font = r->deff; s->cf = s->hl = s->cb = 0; s->valign = 0;
}

static void reset_para(St *s) {
  s->jc = s->li = s->ri = s->fi = s->sb = s->sa = s->sl = s->slmult = 0;
  s->ntab = 0;
  s->tab = (WTab){0, 'l', 0, '0'};
  s->ls = 0; s->ilvl = 0; s->outline = -1; s->style = -1;
  s->intbl = FALSE;
}

static void control(R *r, const char *w, gboolean has, int v, gboolean starred) {
  St *s = &r->st;
  WDoc *d = r->d;
  if (s->dest == D_SKIP) return;
#define IS(x) (!strcmp(w, x))
  if (IS("fonttbl")) { s->dest = D_FONTS; return; }
  if (IS("colortbl")) { s->dest = D_COLORS; r->r = r->g = r->b = -1; return; }
  if (IS("stylesheet")) { s->dest = D_STYLES; return; }
  if (IS("listtable")) { s->dest = D_LIST; return; }
  if (IS("listoverridetable")) { s->dest = D_LISTOVR; return; }
  if (IS("fldinst")) { s->dest = D_INST; g_string_truncate(r->inst, 0); return; }
  if (IS("fldrslt")) {
    int kind = wd_field_kind(r->inst->str);
    if (kind) {
      s->dest = D_TEXT;
      WObj *o = wd_field_new(kind);
      emit_obj(r, o);
      wo_unref(o);
      s->dest = D_SKIP;
      return;
    }
    char *u = field_url(r->inst->str);
    if (u) { g_ptr_array_add(r->links, u); s->link = u; }
    s->dest = D_TEXT;
    return;
  }
  if (IS("field")) return;
  if (IS("pict")) {
    s->dest = D_PICT;
    r->pic_type = 0; r->picw = r->pich = r->picwgoal = r->pichgoal = 0; r->scalex = r->scaley = 100;
    g_string_truncate(r->hex, 0);
    return;
  }
  if (IS("shppict")) return;
  if (IS("header") || IS("headerl") || IS("headerr") || IS("headerf") || IS("footer") || IS("footerl") || IS("footerr") || IS("footerf")) {
    if (r->subs->len || s->dest != D_TEXT) s->dest = D_SKIP; else header_start(r, w);
    return;
  }
  if (IS("footnote")) {
    if (r->subs->len || s->dest != D_TEXT) s->dest = D_SKIP; else note_start(r);
    return;
  }
  if (IS("annotation")) d->lost |= WL_COMMENTS;
  if (IS("shp") || IS("do")) d->lost |= WL_SHAPES;
  if (IS("object")) d->lost |= WL_OBJECTS;
  if (IS("info") || IS("listtext") || IS("pntext") || IS("nonshppict") ||
      IS("annotation") || IS("atnid") || IS("atnauthor") || IS("xe") || IS("tc") || IS("bkmkstart") || IS("bkmkend") ||
      IS("pn") || IS("object") || IS("themedata") || IS("colorschememapping") || IS("latentstyles") ||
      IS("datastore") || IS("rsidtbl") || IS("generator") || IS("revtbl") || IS("ftnsep") || IS("ftnsepc") || IS("ftncn") || IS("aftnsep") || IS("aftnsepc") || IS("aftncn")) {
    if (IS("object")) return;
    s->dest = D_SKIP;
    return;
  }
  if (starred && s->dest != D_PICT && s->dest != D_STYLES && s->dest != D_LIST && s->dest != D_LISTOVR) { s->dest = D_SKIP; return; }
  if (s->dest == D_FONTS) { if (IS("f")) r->cur_font = v; return; }
  if (s->dest == D_COLORS) {
    if (IS("red")) r->r = v; else if (IS("green")) r->g = v; else if (IS("blue")) r->b = v;
    return;
  }
  if (s->dest == D_STYLES || s->dest == D_STYLE) {
    if (IS("s")) { r->cur_style = v; s->dest = D_STYLE; }
    else if (IS("outlinelevel") && s->dest == D_STYLE) g_hash_table_insert(r->style_heading, GINT_TO_POINTER(r->cur_style), GINT_TO_POINTER(v + 1));
    return;
  }
  if (s->dest == D_LIST) {
    if (IS("list")) { r->list_levels = 0; r->list_nfc = 23; }
    else if (IS("levelnfc")) { if (r->list_levels++ == 0) r->list_nfc = v; }
    else if (IS("listid")) g_hash_table_insert(r->lists, GINT_TO_POINTER(v), GINT_TO_POINTER(r->list_nfc + 1));
    return;
  }
  if (s->dest == D_LISTOVR) {
    if (IS("listid")) r->ovr_list = v;
    else if (IS("ls")) g_hash_table_insert(r->ls2list, GINT_TO_POINTER(v), GINT_TO_POINTER(r->ovr_list));
    return;
  }
  if (s->dest == D_PICT) {
    if (IS("pngblip")) r->pic_type = 1;
    else if (IS("jpegblip")) r->pic_type = 2;
    else if (IS("emfblip")) r->pic_type = 3;
    else if (IS("wmetafile")) r->pic_type = 4;
    else if (IS("picw")) r->picw = v;
    else if (IS("pich")) r->pich = v;
    else if (IS("picwgoal")) r->picwgoal = v;
    else if (IS("pichgoal")) r->pichgoal = v;
    else if (IS("picscalex")) r->scalex = v;
    else if (IS("picscaley")) r->scaley = v;
    else if (IS("bin") && has) r->p = MIN(r->end, r->p + MAX(0, v));
    return;
  }
  if (IS("ansicpg")) { r->cp = v; return; }
  if (IS("deff")) { r->deff = v; return; }
  static const struct { const char *doc, *sect; int off; } page[] = {
#define F(a, b, f) {a, b, G_STRUCT_OFFSET(WSectNew, f)}
    F("paperw", "pgwsxn", w), F("paperh", "pghsxn", h), F("margl", "marglsxn", l), F("margr", "margrsxn", r), F("margt", "margtsxn", t),
    F("margb", "margbsxn", b), F("", "headery", hdr), F("", "footery", ftr), F("", "cols", ncol), F("", "colsx", gap), F("", "pgnstarts", start),
#undef F
  };
  if (!r->subs->len && s->dest == D_TEXT) {
    WSectNew *n = &r->sect;
    for (guint i = 0; i < G_N_ELEMENTS(page); i++) {
      gboolean doc = IS(page[i].doc);
      if (!doc && !IS(page[i].sect)) continue;
      G_STRUCT_MEMBER(int, n, page[i].off) = v;
      if (doc) G_STRUCT_MEMBER(int, &r->def, page[i].off) = v;
      if (page[i].off == G_STRUCT_OFFSET(WSectNew, start)) r->def.start = -1;
      WSectNew fit = *n;
      wd_sect_page(d, &fit);
      return;
    }
    if (IS("facingp")) { r->facing = TRUE; return; }
    if (IS("sectd")) {
      WSectNew x = r->def;
      memcpy(x.rid, n->rid, sizeof x.rid);
      *n = x;
      WSectNew fit = x;
      wd_sect_page(d, &fit);
      return;
    }
    if (IS("sbknone")) { n->type = 1; return; }
    if (IS("sbkcol")) { n->type = 4; return; }
    if (IS("sbkpage")) { n->type = 0; return; }
    if (IS("sbkodd")) { n->type = 2; return; }
    if (IS("sbkeven")) { n->type = 3; return; }
    if (IS("linebetcol")) { n->line = TRUE; return; }
    if (IS("titlepg")) { n->title = TRUE; return; }
    if (IS("lndscpsxn")) { n->land = TRUE; return; }
    if (IS("pgnlcrm")) { n->fmt = "lowerRoman"; return; }
    if (IS("pgnucrm")) { n->fmt = "upperRoman"; return; }
    if (IS("pgnlcltr")) { n->fmt = "lowerLetter"; return; }
    if (IS("pgnucltr")) { n->fmt = "upperLetter"; return; }
    if (IS("sect")) {
      flush_bytes(r);
      if (r->t) close_table(r);
      if (r->para_open || r->pending) para_end(r, FALSE);
      r->pending = wd_sect_xml(d, n);
      memset(n->rid, 0, sizeof n->rid);
      n->start = -1;
      return;
    }
  }
  if (IS("chftn")) { if (!r->subs->len) r->chftn = TRUE; return; }
  if (IS("chpgn") && s->dest == D_TEXT) {
    flush_bytes(r);
    WObj *o = wd_field_new(WFLD_PAGE);
    emit_obj(r, o);
    wo_unref(o);
    return;
  }
  if (IS("uc")) { s->uc = v; return; }
  gboolean on = !has || v != 0;
  if (IS("plain")) reset_char(r);
  else if (IS("b")) s->b = on;
  else if (IS("i")) s->i = on;
  else if (IS("ul") || IS("uld") || IS("uldb") || IS("ulw") || IS("ulth")) s->u = on;
  else if (IS("ulnone")) s->u = FALSE;
  else if (IS("strike") || IS("striked")) s->strike = on;
  else if (IS("scaps") || IS("caps")) s->caps = on;
  else if (IS("v")) s->hidden = on;
  else if (IS("fs")) s->sz = has ? v : 24;
  else if (IS("f")) s->font = v;
  else if (IS("cf")) s->cf = v;
  else if (IS("highlight")) s->hl = v;
  else if (IS("cb") || IS("chcbpat")) s->cb = v;
  else if (IS("super")) s->valign = 1;
  else if (IS("sub")) s->valign = 2;
  else if (IS("nosupersub")) s->valign = 0;
  else if (IS("pard")) reset_para(s);
  else if (IS("ql")) s->jc = 0;
  else if (IS("qc")) s->jc = 1;
  else if (IS("qr")) s->jc = 2;
  else if (IS("qj") || IS("qd")) s->jc = 3;
  else if (IS("li") || IS("lin")) s->li = v;
  else if (IS("ri") || IS("rin")) s->ri = v;
  else if (IS("fi")) s->fi = v;
  else if (IS("sb")) s->sb = v;
  else if (IS("sa")) s->sa = v;
  else if (IS("sl")) s->sl = v;
  else if (IS("slmult")) s->slmult = v;
  else if (IS("ls")) s->ls = v;
  else if (IS("ilvl")) s->ilvl = v;
  else if (IS("outlinelevel")) s->outline = v;
  else if (IS("s")) s->style = v;
  else if (IS("intbl")) s->intbl = TRUE;
  else if (IS("tqc")) s->tab.align = 'c';
  else if (IS("tqr")) s->tab.align = 'r';
  else if (IS("tqdec")) s->tab.align = 'd';
  else if (IS("tldot") || IS("tlmdot")) s->tab.leader = '.';
  else if (IS("tlhyph")) s->tab.leader = '-';
  else if (IS("tlul") || IS("tlth")) s->tab.leader = '_';
  else if (IS("tx")) {
    s->tab.pos = v;
    if (s->ntab < 16) s->tabs[s->ntab++] = s->tab;
    s->tab = (WTab){0, 'l', 0, '0'};
  }
  else if (IS("trowd")) {
    if (r->cellx) g_array_set_size(r->cellx, 0); else r->cellx = g_array_new(FALSE, FALSE, sizeof(int));
    if (r->cell_vm) g_array_set_size(r->cell_vm, 0); else r->cell_vm = g_array_new(FALSE, FALSE, sizeof(int));
  }
  else if (IS("clvmgf")) { int m = 1; if (r->cell_vm) g_array_append_val(r->cell_vm, m); }
  else if (IS("clvmrg")) { int m = 2; if (r->cell_vm) g_array_append_val(r->cell_vm, m); }
  else if (IS("cellx")) {
    if (r->cellx) {
      g_array_append_val(r->cellx, v);
      if (r->cell_vm && r->cell_vm->len < r->cellx->len) { int z = 0; g_array_append_val(r->cell_vm, z); }
    }
  }
  else if (IS("cell") || IS("nestcell")) { flush_bytes(r); s->intbl = TRUE; target(r); cell_end(r); }
  else if (IS("row") || IS("nestrow")) { flush_bytes(r); row_end(r); }
  else if (IS("par")) { flush_bytes(r); para_end(r, FALSE); }
  else if (IS("line")) text(r, "\xe2\x80\xa8", 3);
  else if (IS("tab")) text(r, "\t", 1);
  else if (IS("page")) {
    flush_bytes(r);
    if (s->dest == D_TEXT && !s->intbl && !r->subs->len) { if (r->t) close_table(r); wb_pagebreak(&r->wb, 0); }
  }
  else if (IS("emdash")) text(r, "\xe2\x80\x94", 3);
  else if (IS("endash")) text(r, "\xe2\x80\x93", 3);
  else if (IS("bullet")) text(r, "\xe2\x80\xa2", 3);
  else if (IS("lquote")) text(r, "\xe2\x80\x98", 3);
  else if (IS("rquote")) text(r, "\xe2\x80\x99", 3);
  else if (IS("ldblquote")) text(r, "\xe2\x80\x9c", 3);
  else if (IS("rdblquote")) text(r, "\xe2\x80\x9d", 3);
  else if (IS("u") && has) {
    gunichar c = v < 0 ? v + 65536 : v;
    char buf[8];
    int n = g_unichar_to_utf8(c, buf);
    text(r, buf, n);
    for (int k = 0; k < s->uc && r->p < r->end; k++) {
      if (*r->p == '\\' && r->p + 1 < r->end && r->p[1] == '\'') r->p = MIN(r->end, r->p + 4);
      else if (*r->p == '\\') { r->p++; while (r->p < r->end && g_ascii_isalpha(*r->p)) r->p++; while (r->p < r->end && (g_ascii_isdigit(*r->p) || *r->p == '-')) r->p++; if (r->p < r->end && *r->p == ' ') r->p++; }
      else if (*r->p == '{' || *r->p == '}') break;
      else r->p++;
    }
  }
#undef IS
}

static void parse(R *r) {
  while (r->p < r->end) {
    char ch = *r->p;
    if (ch == '{') {
      flush_bytes(r);
      g_array_append_val(r->stack, r->st);
      r->p++;
      continue;
    }
    if (ch == '}') {
      flush_bytes(r);
      int dest = r->st.dest;
      if (dest == D_PICT) pict_done(r);
      if (dest == D_STYLE) style_done(r);
      if (dest == D_FONTS && r->fontname->len) {
        char *nm = g_strstrip(g_strdup(r->fontname->str));
        g_hash_table_replace(r->fonts, GINT_TO_POINTER(r->cur_font), nm);
        g_string_truncate(r->fontname, 0);
      }
      if (r->stack->len) {
        St prev = g_array_index(r->stack, St, r->stack->len - 1);
        g_array_set_size(r->stack, r->stack->len - 1);
        if (r->st.sub != prev.sub && r->subs->len) {
          r->st.dest = D_TEXT;
          if (r->t) { r->st.intbl = FALSE; close_table(r); }
          if (r->para_open || gtk_text_buffer_get_char_count(r->wb.b) == 0) para_end(r, TRUE);
          wb_done(&r->wb);
          swap_in(r, &g_array_index(r->subs, Bld, r->subs->len - 1));
          g_array_set_size(r->subs, r->subs->len - 1);
        }
        r->st = prev;
      }
      r->p++;
      continue;
    }
    if (ch == '\\') {
      r->p++;
      if (r->p >= r->end) break;
      char c = *r->p;
      if (c == '\'') {
        if (r->p + 2 < r->end) {
          int hi = g_ascii_xdigit_value(r->p[1]), lo = g_ascii_xdigit_value(r->p[2]);
          if (hi >= 0 && lo >= 0) {
            char b = (char)(hi << 4 | lo);
            if (r->st.dest == D_TEXT || r->st.dest == D_FONTS || r->st.dest == D_STYLE || r->st.dest == D_INST) g_string_append_c(r->bytes, b);
          }
        }
        r->p += 3;
        continue;
      }
      if (c == '*') {
        r->p++;
        while (r->p < r->end && (*r->p == ' ' || *r->p == '\r' || *r->p == '\n')) r->p++;
        if (r->p < r->end && *r->p == '\\') {
          r->p++;
          const char *s = r->p;
          while (r->p < r->end && g_ascii_isalpha(*r->p)) r->p++;
          char w[32];
          g_strlcpy(w, s, MIN((gsize)(r->p - s + 1), sizeof w));
          gboolean has = FALSE;
          int v = 0;
          const char *ns = r->p;
          if (r->p < r->end && (*r->p == '-' || g_ascii_isdigit(*r->p))) { v = atoi(ns); has = TRUE; r->p++; while (r->p < r->end && g_ascii_isdigit(*r->p)) r->p++; }
          if (r->p < r->end && *r->p == ' ') r->p++;
          flush_bytes(r);
          control(r, w, has, v, TRUE);
        }
        continue;
      }
      if (!g_ascii_isalpha(c)) {
        r->p++;
        switch (c) {
        case '\\': text(r, "\\", 1); break;
        case '{': text(r, "{", 1); break;
        case '}': text(r, "}", 1); break;
        case '~': text(r, "\xc2\xa0", 2); break;
        case '-': text(r, "\xc2\xad", 2); break;
        case '_': text(r, "\xe2\x80\x91", 3); break;
        case '\n': case '\r': flush_bytes(r); para_end(r, FALSE); break;
        default: break;
        }
        continue;
      }
      const char *s = r->p;
      while (r->p < r->end && g_ascii_isalpha(*r->p)) r->p++;
      char w[32];
      g_strlcpy(w, s, MIN((gsize)(r->p - s + 1), sizeof w));
      gboolean has = FALSE;
      int v = 0;
      if (r->p < r->end && (*r->p == '-' || g_ascii_isdigit(*r->p))) {
        v = atoi(r->p);
        has = TRUE;
        r->p++;
        while (r->p < r->end && g_ascii_isdigit(*r->p)) r->p++;
      }
      if (r->p < r->end && *r->p == ' ') r->p++;
      if (strcmp(w, "u")) flush_bytes(r);
      control(r, w, has, v, FALSE);
      continue;
    }
    if (ch == '\r' || ch == '\n') { r->p++; continue; }
    const char *s = r->p;
    while (r->p < r->end && *r->p != '\\' && *r->p != '{' && *r->p != '}' && *r->p != '\r' && *r->p != '\n') r->p++;
    text(r, s, r->p - s);
  }
  flush_bytes(r);
}

static const char *prescan_font(const char *data, gsize len) {
  static char name[64];
  g_strlcpy(name, "Times New Roman", sizeof name);
  const char *end = data + MIN(len, 65536);
  const char *p = g_strstr_len(data, end - data, "\\deff");
  int deff = p ? atoi(p + 5) : 0;
  const char *ft = g_strstr_len(data, end - data, "\\fonttbl");
  if (!ft) return name;
  char key[16];
  g_snprintf(key, sizeof key, "\\f%d", deff);
  for (const char *q = ft; (q = g_strstr_len(q, end - q, key)); q++) {
    if (g_ascii_isdigit(q[strlen(key)])) continue;
    const char *semi = memchr(q, ';', end - q);
    if (!semi) break;
    const char *st = semi;
    while (st > q && st[-1] != ' ' && st[-1] != '}' ) st--;
    const char *w = q;
    const char *last = q;
    while (w < semi) {
      if (*w == '\\') { w++; while (w < semi && (g_ascii_isalnum(*w) || *w == '-')) w++; if (*w == ' ') w++; last = w; }
      else if (*w == '{') { int depth = 1; w++; while (w < semi && depth) { if (*w == '{') depth++; else if (*w == '}') depth--; w++; } last = w; }
      else w++;
    }
    (void)st;
    if (semi > last) {
      char *n = g_strstrip(g_strndup(last, semi - last));
      if (*n) g_strlcpy(name, n, sizeof name);
      g_free(n);
    }
    break;
  }
  return name;
}

gboolean wrtf_read(WDoc *d, const char *path, GError **error) {
  char *data;
  gsize len;
  if (!g_file_get_contents(path, &data, &len, error)) return FALSE;
  if (len < 5 || strncmp(data, "{\\rtf", 5)) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Файл не похож на документ RTF"));
    g_free(data);
    return FALSE;
  }
  d->sp_sum = !g_strstr_len(data, MIN(len, 200000), "\\htmautsp");
  R r;
  memset(&r, 0, sizeof r);
  r.d = d;
  r.p = data;
  r.end = data + len;
  r.cp = 1252;
  r.stack = g_array_new(FALSE, FALSE, sizeof(St));
  r.fonts = g_hash_table_new_full(NULL, NULL, NULL, g_free);
  r.colors = g_ptr_array_new();
  r.fontname = g_string_new(NULL);
  r.stylename = g_string_new(NULL);
  r.hex = g_string_new(NULL);
  r.inst = g_string_new(NULL);
  r.bytes = g_string_new(NULL);
  r.style_heading = g_hash_table_new(NULL, NULL);
  r.lists = g_hash_table_new(NULL, NULL);
  r.ls2list = g_hash_table_new(NULL, NULL);
  r.ls_num = g_hash_table_new(NULL, NULL);
  r.links = g_ptr_array_new_with_free_func(g_free);
  r.st.uc = 1;
  r.st.dest = D_TEXT;
  reset_char(&r);
  reset_para(&r.st);
  r.subs = g_array_new(FALSE, FALSE, sizeof(Bld));
  wd_sect_init(&r.def);
  r.sect = r.def;
  wd_sect_page(d, &r.sect);
  d->defaults.sz = 24;
  d->defaults.font = g_intern_string(prescan_font(data, len));
  ws_ensure_builtin(d, "Normal");
  wb_init(&r.wb, d, d->buf);
  parse(&r);
  while (r.subs->len) {
    if (r.t) { r.st.intbl = FALSE; close_table(&r); }
    if (r.para_open) para_end(&r, TRUE);
    wb_done(&r.wb);
    swap_in(&r, &g_array_index(r.subs, Bld, r.subs->len - 1));
    g_array_set_size(r.subs, r.subs->len - 1);
  }
  r.st.intbl = FALSE;
  if (r.t) close_table(&r);
  if (r.para_open) para_end(&r, TRUE);
  wb_done(&r.wb);
  wd_sect_page(d, &r.sect);
  d->body_sectpr = r.pending ? r.pending : wd_sect_xml(d, &r.sect);
  wd_parts_prune(d);
  g_array_unref(r.subs);
  g_array_unref(r.stack);
  g_hash_table_unref(r.fonts);
  g_ptr_array_unref(r.colors);
  g_string_free(r.fontname, TRUE);
  g_string_free(r.stylename, TRUE);
  g_string_free(r.hex, TRUE);
  g_string_free(r.inst, TRUE);
  g_string_free(r.bytes, TRUE);
  g_hash_table_unref(r.style_heading);
  g_hash_table_unref(r.lists);
  g_hash_table_unref(r.ls2list);
  g_hash_table_unref(r.ls_num);
  g_ptr_array_unref(r.links);
  if (r.cellx) g_array_unref(r.cellx);
  if (r.cell_vm) g_array_unref(r.cell_vm);
  g_free(data);
  return TRUE;
}
