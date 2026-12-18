#include "model.h"
#include "smart.h"
#include "timing.h"
#include <math.h>
#include <string.h>
#include <unistd.h>

SlColor sl_rgb(guint32 rgb) {
  return (SlColor){((rgb >> 16) & 0xff) / 255.f, ((rgb >> 8) & 0xff) / 255.f, (rgb & 0xff) / 255.f, 1.f};
}

SlColor sl_rgba(float r, float g, float b, float a) { return (SlColor){r, g, b, a}; }

gboolean sl_color_parse(const char *hex, SlColor *out) {
  if (!hex) return FALSE;
  if (*hex == '#') hex++;
  if (strlen(hex) < 6) return FALSE;
  for (int i = 0; i < 6; i++) if (!g_ascii_isxdigit(hex[i])) return FALSE;
  char buf[7];
  memcpy(buf, hex, 6);
  buf[6] = 0;
  *out = sl_rgb((guint32)strtoul(buf, NULL, 16));
  return TRUE;
}

void sl_fill_clear(SlFill *f) {
  g_free(f->stops);
  g_free(f->image);
  g_free(f->fx);
  memset(f, 0, sizeof *f);
}

void sl_fill_solid(SlFill *f, SlColor c) {
  sl_fill_clear(f);
  f->type = SL_FILL_SOLID;
  f->color = c;
}

void sl_fill_copy(SlFill *dst, const SlFill *src) {
  *dst = *src;
  dst->stops = src->n_stops ? g_memdup2(src->stops, sizeof(SlStop) * src->n_stops) : NULL;
  dst->image = g_strdup(src->image);
  dst->fx = g_strdup(src->fx);
}

SlText *sl_text_new(void) {
  SlText *t = g_new0(SlText, 1);
  t->ins_l = t->ins_r = 7.2f;
  t->ins_t = t->ins_b = 3.6f;
  t->wrap = TRUE;
  t->font_scale = 1.f;
  return t;
}

SlPara *sl_text_add_para(SlText *t) {
  t->paras = g_renew(SlPara, t->paras, t->n_paras + 1);
  SlPara *p = &t->paras[t->n_paras++];
  memset(p, 0, sizeof *p);
  p->bu_size = 1.f;
  p->bu_start = 1;
  p->end_size = 18.f;
  return p;
}

SlRun *sl_para_add_run(SlPara *p, const char *text) {
  p->runs = g_renew(SlRun, p->runs, p->n_runs + 1);
  SlRun *r = &p->runs[p->n_runs++];
  memset(r, 0, sizeof *r);
  r->text = g_strdup(text ? text : "");
  r->size = 18.f;
  r->color = sl_rgb(0);
  return r;
}

void sl_run_clear(SlRun *r) {
  g_free(r->text);
  g_free(r->font);
  g_free(r->link);
  g_free(r->fld);
  g_free(r->math);
  g_free(r->rpr_xml);
  memset(r, 0, sizeof *r);
}

void sl_run_copy(SlRun *dst, const SlRun *src) {
  *dst = *src;
  dst->text = g_strdup(src->text);
  dst->font = g_strdup(src->font);
  dst->link = g_strdup(src->link);
  dst->fld = g_strdup(src->fld);
  dst->math = g_strdup(src->math);
  dst->rpr_xml = g_strdup(src->rpr_xml);
}

void sl_para_clear(SlPara *p) {
  for (int i = 0; i < p->n_runs; i++) sl_run_clear(&p->runs[i]);
  g_free(p->runs);
  g_free(p->bu_char);
  g_free(p->bu_font);
  g_free(p->ppr_xml);
  g_free(p->endrpr_xml);
  memset(p, 0, sizeof *p);
}

void sl_para_copy(SlPara *dst, const SlPara *src) {
  *dst = *src;
  dst->runs = src->n_runs ? g_new(SlRun, src->n_runs) : NULL;
  for (int i = 0; i < src->n_runs; i++) sl_run_copy(&dst->runs[i], &src->runs[i]);
  dst->bu_char = g_strdup(src->bu_char);
  dst->bu_font = g_strdup(src->bu_font);
  dst->ppr_xml = g_strdup(src->ppr_xml);
  dst->endrpr_xml = g_strdup(src->endrpr_xml);
}

SlText *sl_text_copy(const SlText *t) {
  if (!t) return NULL;
  SlText *c = g_new(SlText, 1);
  *c = *t;
  c->paras = t->n_paras ? g_new(SlPara, t->n_paras) : NULL;
  for (int i = 0; i < t->n_paras; i++) sl_para_copy(&c->paras[i], &t->paras[i]);
  c->bodypr_xml = g_strdup(t->bodypr_xml);
  c->lststyle_xml = g_strdup(t->lststyle_xml);
  return c;
}

void sl_text_free(SlText *t) {
  if (!t) return;
  for (int i = 0; i < t->n_paras; i++) sl_para_clear(&t->paras[i]);
  g_free(t->paras);
  g_free(t->bodypr_xml);
  g_free(t->lststyle_xml);
  g_free(t);
}

char *sl_text_plain(const SlText *t) {
  GString *s = g_string_new(NULL);
  for (int i = 0; t && i < t->n_paras; i++) {
    if (i) g_string_append_c(s, '\n');
    for (int k = 0; k < t->paras[i].n_runs; k++) {
      const SlRun *r = &t->paras[i].runs[k];
      if (r->kind == SL_RUN_BREAK) g_string_append_c(s, '\n');
      else if (r->text) g_string_append(s, r->text);
    }
  }
  return g_string_free(s, FALSE);
}

static SlGeom *geom_copy(const SlGeom *g) {
  if (!g) return NULL;
  SlGeom *c = g_new(SlGeom, 1);
  c->n_paths = g->n_paths;
  c->paths = g_new(SlPath, g->n_paths);
  for (int i = 0; i < g->n_paths; i++) {
    c->paths[i] = g->paths[i];
    c->paths[i].cmds = g_memdup2(g->paths[i].cmds, sizeof(SlPathCmd) * g->paths[i].n_cmds);
  }
  return c;
}

static void geom_free(SlGeom *g) {
  if (!g) return;
  for (int i = 0; i < g->n_paths; i++) g_free(g->paths[i].cmds);
  g_free(g->paths);
  g_free(g);
}

SlChart *sl_chart_new(OdChart *c) {
  SlChart *s = g_new0(SlChart, 1);
  s->ref = 1;
  s->chart = c;
  return s;
}

SlChart *sl_chart_ref(SlChart *c) {
  if (c) c->ref++;
  return c;
}

void sl_chart_unref(SlChart *c) {
  if (!c || --c->ref > 0) return;
  od_chart_free(c->chart);
  g_free(c);
}

void sl_tbl_style_unref(SlTblStyle *s) {
  if (!s || --s->ref > 0) return;
  for (int i = 0; i < SL_TBL_PARTS; i++) {
    sl_fill_clear(&s->part[i].fill);
    for (int k = 0; k < 6; k++) sl_fill_clear(&s->part[i].border[k].fill);
  }
  g_free(s);
}

SlTable *sl_table_new(int rows, int cols) {
  SlTable *t = g_new0(SlTable, 1);
  t->rows = rows;
  t->cols = cols;
  t->col_w = g_new0(float, cols);
  t->row_h = g_new0(float, rows);
  t->cells = g_new0(SlCell, (gsize)rows * cols);
  t->row_src = g_new(int, rows);
  t->col_src = g_new(int, cols);
  t->row_new = g_new0(gboolean, rows);
  t->col_new = g_new0(gboolean, cols);
  for (int i = 0; i < rows; i++) t->row_src[i] = i;
  for (int i = 0; i < cols; i++) t->col_src[i] = i;
  for (int i = 0; i < rows * cols; i++) t->cells[i].grid_span = t->cells[i].row_span = 1;
  return t;
}

static void cell_clear(SlCell *c) {
  sl_text_free(c->text);
  sl_fill_clear(&c->fill);
  for (int k = 0; k < 4; k++) sl_fill_clear(&c->border[k].fill);
}

static void cell_copy(SlCell *d, const SlCell *s) {
  *d = *s;
  d->text = sl_text_copy(s->text);
  sl_fill_copy(&d->fill, &s->fill);
  for (int k = 0; k < 4; k++) {
    d->border[k] = s->border[k];
    sl_fill_copy(&d->border[k].fill, &s->border[k].fill);
  }
}

void sl_table_free(SlTable *t) {
  if (!t) return;
  for (int i = 0; i < t->rows * t->cols; i++) cell_clear(&t->cells[i]);
  g_free(t->row_src);
  g_free(t->col_src);
  g_free(t->row_new);
  g_free(t->col_new);
  sl_tbl_style_unref(t->style);
  g_free(t->cells);
  g_free(t->col_w);
  g_free(t->row_h);
  g_free(t);
}

static SlTable *table_copy(const SlTable *t) {
  if (!t) return NULL;
  SlTable *c = sl_table_new(t->rows, t->cols);
  memcpy(c->col_w, t->col_w, sizeof(float) * t->cols);
  memcpy(c->row_h, t->row_h, sizeof(float) * t->rows);
  memcpy(c->row_src, t->row_src, sizeof(int) * t->rows);
  memcpy(c->col_src, t->col_src, sizeof(int) * t->cols);
  memcpy(c->row_new, t->row_new, sizeof(gboolean) * t->rows);
  memcpy(c->col_new, t->col_new, sizeof(gboolean) * t->cols);
  c->style = t->style;
  if (c->style) c->style->ref++;
  for (int i = 0; i < t->rows * t->cols; i++) cell_copy(&c->cells[i], &t->cells[i]);
  return c;
}

static void part_apply(const SlTblPart *p, SlTable *t, int r, int c, gboolean *bold, const SlColor **color) {
  SlCell *cell = &t->cells[r * t->cols + c];
  if (p->has_fill && !cell->own_fill) {
    sl_fill_clear(&cell->fill);
    sl_fill_copy(&cell->fill, &p->fill);
  }
  for (int i = 0; i < 4; i++) {
    if (cell->own_border & (1u << i)) continue;
    int src = i;
    if ((i == 0 && c > 0) || (i == 2 && c < t->cols - 1)) src = p->has_border[4] ? 4 : i;
    if ((i == 1 && r > 0) || (i == 3 && r < t->rows - 1)) src = p->has_border[5] ? 5 : i;
    if (!p->has_border[src]) continue;
    sl_fill_clear(&cell->border[i].fill);
    cell->border[i] = p->border[src];
    sl_fill_copy(&cell->border[i].fill, &p->border[src].fill);
  }
  if (p->bold) *bold = TRUE;
  if (p->has_color) *color = &p->color;
}

void sl_table_restyle(SlTable *t) {
  const SlTblStyle *s = t->style;
  if (!s) return;
  for (int r = 0; r < t->rows; r++)
    for (int c = 0; c < t->cols; c++) {
      SlCell *cell = &t->cells[r * t->cols + c];
      if (!cell->own_fill) sl_fill_clear(&cell->fill);
      for (int i = 0; i < 4; i++)
        if (!(cell->own_border & (1u << i))) {
          sl_fill_clear(&cell->border[i].fill);
          memset(&cell->border[i], 0, sizeof cell->border[i]);
        }
      gboolean bold = FALSE;
      const SlColor *color = &s->text_color;
      part_apply(&s->part[SL_TBL_WHOLE], t, r, c, &bold, &color);
      int br = r - (s->first_row ? 1 : 0), bc = c - (s->first_col ? 1 : 0);
      if (s->band_row && br >= 0) part_apply(&s->part[br % 2 ? SL_TBL_BAND2H : SL_TBL_BAND1H], t, r, c, &bold, &color);
      if (s->band_col && bc >= 0) part_apply(&s->part[bc % 2 ? SL_TBL_BAND2V : SL_TBL_BAND1V], t, r, c, &bold, &color);
      if (s->last_col && c == t->cols - 1) part_apply(&s->part[SL_TBL_LAST_COL], t, r, c, &bold, &color);
      if (s->first_col && c == 0) part_apply(&s->part[SL_TBL_FIRST_COL], t, r, c, &bold, &color);
      if (s->last_row && r == t->rows - 1) part_apply(&s->part[SL_TBL_LAST_ROW], t, r, c, &bold, &color);
      if (s->first_row && r == 0) part_apply(&s->part[SL_TBL_FIRST_ROW], t, r, c, &bold, &color);
      for (int i = 0; cell->text && i < cell->text->n_paras; i++)
        for (int k = 0; k < cell->text->paras[i].n_runs; k++) {
          SlRun *run = &cell->text->paras[i].runs[k];
          const char *x = run->rpr_xml ? run->rpr_xml : "";
          const char *end = strchr(x, '>');
          if (!(run->dirty & SL_RUN_COLOR) && !strstr(x, "Fill")) run->color = *color;
          const char *b = strstr(x, " b=\"");
          if (!(run->dirty & SL_RUN_BOLD) && !(b && (!end || b < end))) run->bold = bold;
        }
    }
}

static void cell_blank(SlCell *d, const SlCell *src) {
  cell_copy(d, src);
  d->grid_span = d->row_span = 1;
  d->merged = FALSE;
  d->dirty = SL_DIRTY_TEXT;
  SlText *t = d->text;
  if (!t) return;
  for (int i = 1; i < t->n_paras; i++) sl_para_clear(&t->paras[i]);
  t->n_paras = MIN(t->n_paras, 1);
  if (!t->n_paras) return;
  SlPara *p = &t->paras[0];
  for (int k = 1; k < p->n_runs; k++) sl_run_clear(&p->runs[k]);
  p->n_runs = MIN(p->n_runs, 1);
  if (!p->n_runs) return;
  p->end_size = p->runs[0].size;
  g_free(p->runs[0].text);
  p->runs[0].text = g_strdup("");
  p->runs[0].kind = SL_RUN_TEXT;
  g_clear_pointer(&p->runs[0].link, g_free);
}

#define ARR_INSERT(arr, n, at, val) G_STMT_START { \
    (arr) = g_renew(__typeof__(*(arr)), (arr), (n) + 1); \
    memmove((arr) + (at) + 1, (arr) + (at), sizeof *(arr) * ((n) - (at))); \
    (arr)[at] = (val); \
  } G_STMT_END
#define ARR_DELETE(arr, n, at) memmove((arr) + (at), (arr) + (at) + 1, sizeof *(arr) * ((n) - (at) - 1))

static void cell_origin(const SlTable *t, int *r, int *c) {
  if (!t->cells[*r * t->cols + *c].merged) return;
  for (int i = *r; i >= 0; i--)
    for (int k = *c; k >= 0; k--) {
      const SlCell *o = &t->cells[i * t->cols + k];
      if (!o->merged && i + o->row_span > *r && k + o->grid_span > *c) { *r = i; *c = k; return; }
    }
}

void sl_table_insert_row(SlTable *t, int at, int like) {
  SlCell *cells = g_new0(SlCell, (gsize)(t->rows + 1) * t->cols);
  memcpy(cells, t->cells, sizeof(SlCell) * at * t->cols);
  memcpy(cells + (at + 1) * t->cols, t->cells + at * t->cols, sizeof(SlCell) * (t->rows - at) * t->cols);
  for (int c = 0; c < t->cols; c++) {
    SlCell *d = &cells[at * t->cols + c];
    cell_blank(d, &t->cells[like * t->cols + c]);
    if (at > 0 && at < t->rows && t->cells[at * t->cols + c].merged) {
      int r0 = at, c0 = c;
      cell_origin(t, &r0, &c0);
      if (r0 < at) {
        d->merged = TRUE;
        if (c0 == c) cells[r0 * t->cols + c0].row_span++;
      }
    }
  }
  g_free(t->cells);
  t->cells = cells;
  ARR_INSERT(t->row_h, t->rows, at, t->row_h[like]);
  ARR_INSERT(t->row_src, t->rows, at, t->row_src[like]);
  ARR_INSERT(t->row_new, t->rows, at, TRUE);
  t->rows++;
  sl_table_restyle(t);
}

void sl_table_insert_col(SlTable *t, int at, int like) {
  int n = t->cols + 1;
  SlCell *cells = g_new0(SlCell, (gsize)t->rows * n);
  for (int r = 0; r < t->rows; r++) {
    SlCell *row = &t->cells[r * t->cols], *d = &cells[r * n];
    memcpy(d, row, sizeof(SlCell) * at);
    memcpy(d + at + 1, row + at, sizeof(SlCell) * (t->cols - at));
    cell_blank(&d[at], &row[like]);
  }
  for (int r = 0; at > 0 && at < t->cols && r < t->rows; r++) {
    if (!t->cells[r * t->cols + at].merged) continue;
    int r0 = r, c0 = at;
    cell_origin(t, &r0, &c0);
    if (c0 < at) {
      cells[r * n + at].merged = TRUE;
      if (r0 == r) cells[r0 * n + c0].grid_span++;
    }
  }
  g_free(t->cells);
  t->cells = cells;
  ARR_INSERT(t->col_w, t->cols, at, t->col_w[like]);
  ARR_INSERT(t->col_src, t->cols, at, t->col_src[like]);
  ARR_INSERT(t->col_new, t->cols, at, TRUE);
  t->cols = n;
  sl_table_restyle(t);
}

void sl_table_delete_row(SlTable *t, int r) {
  if (t->rows <= 1) return;
  for (int c = 0; c < t->cols; c++) {
    SlCell *cell = &t->cells[r * t->cols + c];
    if (cell->merged) {
      int r0 = r, c0 = c;
      cell_origin(t, &r0, &c0);
      if (r0 < r && c0 == c) t->cells[r0 * t->cols + c0].row_span--;
    } else if (cell->row_span > 1 && r + 1 < t->rows) {
      SlCell *next = &t->cells[(r + 1) * t->cols + c], keep = *next;
      *next = *cell;
      next->row_span--;
      next->dirty |= SL_DIRTY_TEXT;
      *cell = keep;
    }
  }
  for (int c = 0; c < t->cols; c++) cell_clear(&t->cells[r * t->cols + c]);
  memmove(t->cells + r * t->cols, t->cells + (r + 1) * t->cols, sizeof(SlCell) * (t->rows - r - 1) * t->cols);
  ARR_DELETE(t->row_h, t->rows, r);
  ARR_DELETE(t->row_src, t->rows, r);
  ARR_DELETE(t->row_new, t->rows, r);
  t->rows--;
  sl_table_restyle(t);
}

void sl_table_delete_col(SlTable *t, int c) {
  if (t->cols <= 1) return;
  int n = t->cols - 1;
  for (int r = 0; r < t->rows; r++) {
    SlCell *cell = &t->cells[r * t->cols + c];
    if (cell->merged) {
      int r0 = r, c0 = c;
      cell_origin(t, &r0, &c0);
      if (c0 < c && r0 == r) t->cells[r0 * t->cols + c0].grid_span--;
    } else if (cell->grid_span > 1 && c + 1 < t->cols) {
      SlCell *next = cell + 1, keep = *next;
      *next = *cell;
      next->grid_span--;
      next->dirty |= SL_DIRTY_TEXT;
      *cell = keep;
    }
  }
  SlCell *cells = g_new0(SlCell, (gsize)t->rows * n);
  for (int r = 0; r < t->rows; r++)
    for (int k = 0, o = 0; k < t->cols; k++) {
      if (k == c) cell_clear(&t->cells[r * t->cols + k]);
      else cells[r * n + o++] = t->cells[r * t->cols + k];
    }
  g_free(t->cells);
  t->cells = cells;
  ARR_DELETE(t->col_w, t->cols, c);
  ARR_DELETE(t->col_src, t->cols, c);
  ARR_DELETE(t->col_new, t->cols, c);
  t->cols = n;
  sl_table_restyle(t);
}

SlShape *sl_shape_new(SlKind kind) {
  SlShape *s = g_new0(SlShape, 1);
  s->kind = kind;
  s->ordinal = -1;
  s->image_alpha = 1.f;
  for (guint i = 0; i < G_N_ELEMENTS(s->adj); i++) s->adj[i] = NAN;
  return s;
}

SlShape *sl_shape_copy(const SlShape *s) {
  SlShape *c = g_new(SlShape, 1);
  *c = *s;
  c->name = g_strdup(s->name);
  c->prst = g_strdup(s->prst);
  c->geom = geom_copy(s->geom);
  c->geom_src = g_strdup(s->geom_src);
  sl_fill_copy(&c->fill, &s->fill);
  sl_fill_copy(&c->line.fill, &s->line.fill);
  c->text = sl_text_copy(s->text);
  c->image = g_strdup(s->image);
  c->image_svg = g_strdup(s->image_svg);
  c->image_orig = g_strdup(s->image_orig);
  c->image_fx = g_strdup(s->image_fx);
  c->children = s->n_children ? g_new(SlShape *, s->n_children) : NULL;
  for (int i = 0; i < s->n_children; i++) c->children[i] = sl_shape_copy(s->children[i]);
  c->table = table_copy(s->table);
  sl_chart_ref(c->chart);
  sl_smart_ref(c->smart);
  sl_media_ref(c->media);
  c->action = g_strdup(s->action);
  c->xml = g_strdup(s->xml);
  c->clone_part = g_strdup(s->clone_part);
  c->src_path = g_strdup(s->src_path);
  return c;
}

void sl_shape_free(SlShape *s) {
  if (!s) return;
  g_free(s->name);
  g_free(s->prst);
  geom_free(s->geom);
  g_free(s->geom_src);
  sl_fill_clear(&s->fill);
  sl_fill_clear(&s->line.fill);
  sl_text_free(s->text);
  g_free(s->image);
  g_free(s->image_svg);
  g_free(s->image_orig);
  g_free(s->image_fx);
  for (int i = 0; i < s->n_children; i++) sl_shape_free(s->children[i]);
  g_free(s->children);
  sl_table_free(s->table);
  sl_chart_unref(s->chart);
  sl_smart_unref(s->smart);
  sl_media_unref(s->media);
  g_free(s->action);
  g_free(s->xml);
  g_free(s->clone_part);
  g_free(s->src_path);
  g_free(s);
}

void sl_shape_add_child(SlShape *g, SlShape *child) {
  g->children = g_renew(SlShape *, g->children, g->n_children + 1);
  g->children[g->n_children++] = child;
}

SlMedia *sl_media_new(gboolean video) {
  SlMedia *m = g_new0(SlMedia, 1);
  m->ref = 1;
  m->video = video;
  return m;
}

SlMedia *sl_media_ref(SlMedia *m) {
  if (m) m->ref++;
  return m;
}

void sl_media_unref(SlMedia *m) {
  if (!m || --m->ref > 0) return;
  g_free(m->part);
  g_free(m->url);
  if (m->fd > 0) close(m->fd);
  g_free(m);
}

SlLayer *sl_layer_new(void) {
  SlLayer *l = g_new0(SlLayer, 1);
  l->ref = 1;
  sl_fill_solid(&l->bg, sl_rgb(0xffffff));
  return l;
}

SlLayer *sl_layer_ref(SlLayer *l) {
  if (l) l->ref++;
  return l;
}

void sl_layer_unref(SlLayer *l) {
  if (!l || --l->ref > 0) return;
  for (int i = 0; i < l->n_shapes; i++) sl_shape_free(l->shapes[i]);
  g_free(l->shapes);
  sl_fill_clear(&l->bg);
  g_free(l->part);
  g_free(l->name);
  g_free(l);
}

void sl_layer_add(SlLayer *l, SlShape *s) {
  l->shapes = g_renew(SlShape *, l->shapes, l->n_shapes + 1);
  l->shapes[l->n_shapes++] = s;
}

static guint next_stamp(void) {
  static guint stamp;
  return ++stamp;
}

SlSlide *sl_slide_new(void) {
  SlSlide *s = g_new0(SlSlide, 1);
  s->ref = 1;
  s->stamp = next_stamp();
  s->next_id = 2;
  sl_fill_solid(&s->bg, sl_rgb(0xffffff));
  return s;
}

SlSlide *sl_slide_ref(SlSlide *s) {
  s->ref++;
  return s;
}

void sl_slide_unref(SlSlide *s) {
  if (!s || --s->ref > 0) return;
  sl_fill_clear(&s->bg);
  sl_layer_unref(s->layer);
  for (int i = 0; i < s->n_shapes; i++) sl_shape_free(s->shapes[i]);
  g_free(s->shapes);
  g_free(s->notes);
  g_free(s->part);
  g_free(s->src_part);
  g_free(s->layout);
  g_free(s->rid);
  g_free(s->trans_sound);
  sl_timing_unref(s->timing);
  if (s->new_media) g_hash_table_unref(s->new_media);
  g_free(s);
}

SlSlide *sl_slide_copy(const SlSlide *s) {
  SlSlide *c = g_new(SlSlide, 1);
  *c = *s;
  c->ref = 1;
  c->stamp = next_stamp();
  sl_fill_copy(&c->bg, &s->bg);
  c->layer = sl_layer_ref(s->layer);
  c->shapes = s->n_shapes ? g_new(SlShape *, s->n_shapes) : NULL;
  for (int i = 0; i < s->n_shapes; i++) c->shapes[i] = sl_shape_copy(s->shapes[i]);
  c->notes = g_strdup(s->notes);
  c->part = g_strdup(s->part);
  c->src_part = g_strdup(s->src_part);
  c->layout = g_strdup(s->layout);
  c->rid = g_strdup(s->rid);
  c->trans_sound = g_strdup(s->trans_sound);
  sl_timing_ref(c->timing);
  c->new_media = NULL;
  if (s->new_media) {
    c->new_media = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    GHashTableIter it;
    gpointer k, v;
    g_hash_table_iter_init(&it, s->new_media);
    while (g_hash_table_iter_next(&it, &k, &v)) g_hash_table_insert(c->new_media, g_strdup(k), g_strdup(v));
  }
  return c;
}

void sl_slide_add(SlSlide *s, SlShape *shape) {
  s->shapes = g_renew(SlShape *, s->shapes, s->n_shapes + 1);
  s->shapes[s->n_shapes++] = shape;
  if (shape->id >= s->next_id) s->next_id = shape->id + 1;
}

static SlText *nth_text(SlShape *sh, int *n) {
  if (sh->text && (*n)-- == 0) return sh->text;
  for (int i = 0; i < sh->n_children; i++) {
    SlText *t = nth_text(sh->children[i], n);
    if (t) return t;
  }
  for (int i = 0; sh->table && i < sh->table->rows * sh->table->cols; i++)
    if (sh->table->cells[i].text && (*n)-- == 0) return sh->table->cells[i].text;
  return NULL;
}

SlText *sl_slide_text(const SlSlide *s, int n, SlShape **top) {
  for (int i = 0; n >= 0 && i < s->n_shapes; i++) {
    SlText *t = nth_text(s->shapes[i], &n);
    if (t && top) *top = s->shapes[i];
    if (t) return t;
  }
  return NULL;
}

void sl_slide_touch(SlSlide *s) { s->stamp = next_stamp(); }

SlPres *sl_pres_new(SlFormat format, double width, double height) {
  SlPres *p = g_new0(SlPres, 1);
  p->format = format;
  p->width = width;
  p->height = height;
  p->xf_k = 1;
  p->slides = g_ptr_array_new_with_free_func((GDestroyNotify)sl_slide_unref);
  p->media = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
  p->part_types = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  return p;
}

void sl_render_cache_free(gpointer cache);

void sl_pres_free(SlPres *p) {
  if (!p) return;
  g_ptr_array_unref(p->slides);
  g_hash_table_unref(p->media);
  g_hash_table_destroy(p->part_types);
  if (p->reader && p->reader_free) p->reader_free(p->reader);
  if (p->img_cache) sl_render_cache_free(p->img_cache);
  g_free(p->notice);
  g_free(p);
}

GBytes *sl_pres_media(SlPres *p, const char *part) {
  if (!part) return NULL;
  while (*part == '/') part++;
  return g_hash_table_lookup(p->media, part);
}

void sl_pres_add_media(SlPres *p, const char *part, GBytes *bytes) {
  while (*part == '/') part++;
  g_hash_table_replace(p->media, g_strdup(part), g_bytes_ref(bytes));
}
