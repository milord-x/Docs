#include "print.h"
#include <math.h>
#include <string.h>

#define PT 0.75
#define SMALLEST 0.6
#define FOOT 13.0

typedef struct { int a, b; double p, q; } Band;

typedef struct {
  ShSheet *sheet;
  ShGrid *grid;
  ShRange range;
  double k;
  double head_w, head_h;
  Band hr, hc;
  GArray *rows, *cols;
  double W, H;
  double ml, mr, mt, mb, foot;
} Area;

typedef struct { int area, row, col; } Page;

typedef struct { GPtrArray *areas, *grids; GArray *pages; const OdPrintJob *job; } Job;

static gboolean inked(const ShStyle *st) { return st->fill || st->border[0] || st->border[1] || st->border[2] || st->border[3]; }

static gboolean content(ShBook *b, ShGrid *g, ShSheet *sh, ShRange lim, ShRange *out) {
  int nr, nc;
  const double *ry = sh_grid_print_pos(g, TRUE, &nr), *cx = sh_grid_print_pos(g, FALSE, &nc);
  ShRange o = {G_MAXINT, G_MAXINT, -1, -1};
  double right = 0;
  for (int r = lim.r1; r <= MIN(lim.r2, (int)sh->rows->len - 1); r++) {
    const ShRow *row = sh_row(sh, r);
    if (!row || ry[r + 1] <= ry[r]) continue;
    const ShCell *last = NULL;
    for (guint i = 0; i < row->n; i++) {
      const ShCell *c = &row->cells[i];
      if (c->col < lim.c1) continue;
      if (c->col > lim.c2 || c->col >= nc) break;
      if (c->type == SH_EMPTY && !inked(sh_book_get_style(b, c->style))) continue;
      o.r1 = MIN(o.r1, r); o.c1 = MIN(o.c1, c->col);
      o.r2 = MAX(o.r2, r); o.c2 = MAX(o.c2, c->col);
      if (c->type != SH_EMPTY) last = c;
    }
    if (last && last->type == SH_STR && cx[last->col] + 4.0 * strlen(last->v.str) > right && cx[last->col] + 30.0 * strlen(last->v.str) > cx[last->col + 1])
      right = MAX(right, sh_grid_print_spill(g, r, last));
  }
  for (guint i = 0; i < sh->merges->len; i++) {
    const ShRange *m = &g_array_index(sh->merges, ShRange, i);
    if (m->r1 < o.r1 || m->c1 < o.c1 || m->r1 > o.r2 || m->c1 > o.c2) continue;
    o.r2 = MAX(o.r2, MIN(m->r2, lim.r2)); o.c2 = MAX(o.c2, MIN(m->c2, lim.c2));
  }
  for (guint i = 0; i < sh->x->objects->len; i++) {
    double q[4];
    sh_grid_object_box(g, i, q);
    if (q[2] - q[0] < 1 && q[3] - q[1] < 1) continue;
    int r1 = lim.r1, r2 = lim.r1, c1 = lim.c1, c2 = lim.c1;
    while (r1 < nr - 1 && ry[r1 + 1] <= q[1]) r1++;
    while (c1 < nc - 1 && cx[c1 + 1] <= q[0]) c1++;
    if (r1 > lim.r2 || c1 > lim.c2 || q[2] <= cx[lim.c1] || q[3] <= ry[lim.r1]) continue;
    r2 = r1; c2 = c1;
    while (r2 < MIN(lim.r2, nr - 1) && ry[r2 + 1] < q[3] - .5) r2++;
    while (c2 < MIN(lim.c2, nc - 1) && cx[c2 + 1] < q[2] - .5) c2++;
    o.r1 = MIN(o.r1, r1); o.c1 = MIN(o.c1, c1); o.r2 = MAX(o.r2, r2); o.c2 = MAX(o.c2, c2);
  }
  if (o.r2 < 0) return FALSE;
  while (o.c2 < MIN(lim.c2, nc - 1) && cx[o.c2 + 1] + 1 < right) o.c2++;
  *out = o;
  return TRUE;
}

typedef struct { double a, b; } Keep;

static int by_start(gconstpointer a, gconstpointer b) { double x = ((const Keep *)a)->a, y = ((const Keep *)b)->a; return x < y ? -1 : x > y; }

static GArray *keeps(ShGrid *g, ShSheet *sh, const ShRange *rg, gboolean rows, double room) {
  const double *pos = sh_grid_print_pos(g, rows, NULL);
  GArray *k = g_array_new(FALSE, FALSE, sizeof(Keep));
  for (guint i = 0; i < sh->merges->len; i++) {
    const ShRange *m = &g_array_index(sh->merges, ShRange, i);
    int a = rows ? m->r1 : m->c1, b = rows ? m->r2 : m->c2;
    if (a == b || a < (rows ? rg->r1 : rg->c1) || b > (rows ? rg->r2 : rg->c2)) continue;
    Keep q = {pos[a], pos[b + 1]};
    if (q.b - q.a <= room * .6) g_array_append_val(k, q);
  }
  for (guint i = 0; i < sh->x->objects->len; i++) {
    double q[4];
    sh_grid_object_box(g, i, q);
    Keep p = {rows ? q[1] : q[0], rows ? q[3] : q[2]};
    if (p.b - p.a <= room) g_array_append_val(k, p);
  }
  g_array_sort(k, by_start);
  return k;
}

static GArray *split(const double *pos, int first, int last, double room, double lead, GArray *keep, const GArray *breaks) {
  GArray *out = g_array_new(FALSE, FALSE, sizeof(Band));
  int a = first;
  double from = pos[first];
  while (a <= last) {
    double max = from + room + (out->len ? 0 : lead), end;
    int b = a;
    while (b <= last && pos[b + 1] <= max + .01) b++;
    gboolean cut = b <= a && pos[b + 1] > max + .01;
    if (cut) { Band q = {a, a, from, max}; g_array_append_val(out, q); from = max; continue; }
    for (guint i = 0; breaks && i < breaks->len; i++) { int at = g_array_index(breaks, int, i); if (at > a && at < b) b = at; }
    if (b <= last)
      for (gboolean again = TRUE; again;) {
        again = FALSE;
        for (guint i = 0; i < keep->len; i++) {
          const Keep *k = &g_array_index(keep, Keep, i);
          if (k->a >= pos[b]) break;
          if (k->b <= pos[b] + .5 || k->a <= from + .5) continue;
          int to = b;
          while (to > a && pos[to] > k->a + .01) to--;
          if (to > a) { b = to; again = TRUE; break; }
        }
      }
    end = pos[b];
    if (end > from) { Band q = {a, b - 1, from, end}; g_array_append_val(out, q); }
    a = b;
    from = pos[MIN(b, last + 1)];
  }
  if (!out->len) { Band q = {first, last, pos[first], pos[last + 1]}; g_array_append_val(out, q); }
  return out;
}

static GArray *moved(ShBook *b, ShSheet *sh, gboolean rows) {
  const GArray *src = sh->paper.breaks[rows];
  if (!src || !src->len) return NULL;
  GArray *o = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint i = 0; i < src->len; i++) {
    int at = g_array_index(src, int, i);
    double off = 0;
    for (guint k = 0; k < b->ops->len; k++) {
      const ShShift *op = &g_array_index(b->ops, ShShift, k);
      if (op->sheet == sh && !op->rows == !rows) sh_anchor_shift(&at, &off, op->at, op->n);
    }
    g_array_append_val(o, at);
  }
  return o;
}

static const ShName *builtin(ShBook *b, ShSheet *sh, const char *name) {
  for (guint i = 0; i < b->names->len; i++) {
    const ShName *n = b->names->pdata[i];
    if (sh_book_sheet(b, n->sheet) == sh && !g_ascii_strcasecmp(n->name, name)) return n;
  }
  return NULL;
}

static GArray *areas_of(ShBook *b, ShSheet *sh, const ShName *n) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(ShArea));
  if (!n || sh_ref_areas(b, sh, n->formula, a)) return a;
  g_array_set_size(a, 0);
  char *t = g_strdup_printf("(%s)", n->formula);
  if (!sh_ref_areas(b, sh, t, a)) g_array_set_size(a, 0);
  g_free(t);
  return a;
}

static void titles(ShBook *b, ShSheet *sh, Band *rows, Band *cols) {
  GArray *a = areas_of(b, sh, builtin(b, sh, "_xlnm.Print_Titles"));
  for (guint i = 0; i < a->len; i++) {
    const ShArea *t = &g_array_index(a, ShArea, i);
    if (t->sheet != sh) continue;
    int h = t->range.r2 - t->range.r1, w = t->range.c2 - t->range.c1;
    if (h > w * 4 || h >= 1000) { if (w < 100) { cols->a = t->range.c1; cols->b = t->range.c2; } }
    else if (h < 100) { rows->a = t->range.r1; rows->b = t->range.r2; }
  }
  g_array_free(a, TRUE);
}

static void area_free(gpointer p) {
  Area *a = p;
  if (a->rows) g_array_free(a->rows, TRUE);
  if (a->cols) g_array_free(a->cols, TRUE);
  g_free(a);
}

static gboolean nothing_there(ShBook *b, const Area *a, const Band *r, const Band *c) {
  ShSheet *sh = a->sheet;
  for (int i = r->a; i <= r->b; i++) {
    const ShRow *row = sh_row(sh, i);
    for (guint k = 0; row && k < row->n; k++) {
      const ShCell *q = &row->cells[k];
      if (q->col > c->b) break;
      if (q->type != SH_EMPTY && (q->col >= c->a || (q->type == SH_STR && sh_grid_print_spill(a->grid, i, q) > c->p))) return FALSE;
      if (q->col >= c->a && q->style && inked(sh_book_get_style(b, q->style))) return FALSE;
    }
  }
  for (guint i = 0; i < sh->merges->len; i++) {
    const ShRange *m = &g_array_index(sh->merges, ShRange, i);
    if (m->r1 <= r->b && m->r2 >= r->a && m->c1 <= c->b && m->c2 >= c->a) return FALSE;
  }
  for (guint i = 0; i < sh->x->objects->len; i++) {
    double q[4];
    sh_grid_object_box(a->grid, i, q);
    if (q[0] < c->q && q[2] > c->p && q[1] < r->q && q[3] > r->p) return FALSE;
  }
  return TRUE;
}

static void paper_of(const OdPrintJob *job, const ShPaper *pp, Area *a) {
  double w = MIN(job->paper_w, job->paper_h), h = MAX(job->paper_w, job->paper_h), pw, ph;
  gboolean wide = job->paper_w > job->paper_h + 1 || (job->paper_w <= job->paper_h + 1 && pp->orient == SH_ORIENT_LANDSCAPE);
  if (sh_paper_mm(pp->size, &pw, &ph)) { w = pw * 72 / 25.4; h = ph * 72 / 25.4; }
  a->W = wide ? h : w; a->H = wide ? w : h;
  double m = CLAMP(job->margin, 0, MIN(a->W, a->H) / 4);
  a->ml = a->mr = a->mt = a->mb = m;
  if (pp->has_margins) {
    a->ml = CLAMP(pp->margin[SH_M_LEFT] * 72, 0, a->W / 3); a->mr = CLAMP(pp->margin[SH_M_RIGHT] * 72, 0, a->W / 3);
    a->mt = CLAMP(pp->margin[SH_M_TOP] * 72, 0, a->H / 3); a->mb = CLAMP(pp->margin[SH_M_BOTTOM] * 72, 0, a->H / 3);
  }
  a->foot = a->mb >= 2 * FOOT ? 0 : FOOT + 4;
}

static gboolean frozen_titles(ShSheet *sh) { return !sh->paper.titles_changed && !sh->paper.orient; }

void sh_print_titles(ShBook *b, ShSheet *sh, int rows[2], int cols[2]) {
  Band hr = {-1, -1}, hc = {-1, -1};
  titles(b, sh, &hr, &hc);
  if (frozen_titles(sh)) {
    if (hr.a < 0 && sh->freeze_rows > 0) { hr.a = 0; hr.b = sh->freeze_rows - 1; }
    if (hc.a < 0 && sh->freeze_cols > 0) { hc.a = 0; hc.b = sh->freeze_cols - 1; }
  }
  rows[0] = hr.a; rows[1] = hr.b; cols[0] = hc.a; cols[1] = hc.b;
}

static void add_area(Job *j, ShBook *b, ShSheet *sh, ShGrid *g, ShRange rg, gboolean selection) {
  const double *ry = sh_grid_print_pos(g, TRUE, NULL), *cx = sh_grid_print_pos(g, FALSE, NULL);
  double w = cx[rg.c2 + 1] - cx[rg.c1], h = ry[rg.r2 + 1] - ry[rg.r1];
  if (w < 1 || h < 1) return;
  Area *a = g_new0(Area, 1);
  paper_of(j->job, &sh->paper, a);
  double room_w = a->W - a->ml - a->mr, room_h = a->H - a->mt - a->mb - a->foot;
  if (room_w < 40 || room_h < 40) { room_w = MAX(room_w, 40); room_h = MAX(room_h, 40); }
  a->sheet = sh; a->grid = g; a->range = rg;
  a->hr.a = a->hc.a = -1;
  if (!selection) {
    titles(b, sh, &a->hr, &a->hc);
    if (frozen_titles(sh)) {
      if (a->hr.a < 0 && sh->freeze_rows > rg.r1 && sh->freeze_rows <= rg.r2) { a->hr.a = rg.r1; a->hr.b = sh->freeze_rows - 1; }
      if (a->hc.a < 0 && sh->freeze_cols > rg.c1 && sh->freeze_cols <= rg.c2) { a->hc.a = rg.c1; a->hc.b = sh->freeze_cols - 1; }
    }
  }
  if (a->hr.a >= 0) { a->hr.p = ry[a->hr.a]; a->hr.q = ry[a->hr.b + 1]; a->head_h = a->hr.q - a->hr.p; }
  if (a->hc.a >= 0) { a->hc.p = cx[a->hc.a]; a->hc.q = cx[a->hc.b + 1]; a->head_w = a->hc.q - a->hc.p; }

  const ShPaper *pp = &sh->paper;
  double scale = 1;
  if (pp->fit && !selection) {
    if (pp->fit_w) scale = MIN(scale, room_w * pp->fit_w / (w * PT));
    if (pp->fit_h) scale = MIN(scale, room_h * pp->fit_h / (h * PT));
    scale = MAX(scale, .1);
  } else if (pp->scale > 0 && fabs(pp->scale - 1) > .005 && !selection) scale = pp->scale;
  else if (w * PT > room_w) {
    scale = room_w / (w * PT);
    GArray *brk = moved(b, sh, FALSE);
    if (brk || scale < SMALLEST) {
      GArray *none = g_array_new(FALSE, FALSE, sizeof(Keep));
      GArray *t = split(cx, rg.c1, rg.c2, room_w / PT / SMALLEST - a->head_w, a->head_w, none, brk);
      guint n = t->len;
      g_array_free(t, TRUE);
      double lo = SMALLEST, hi = 1;
      for (int i = 0; i < 7; i++) {
        double mid = i ? (lo + hi) / 2 : 1;
        t = split(cx, rg.c1, rg.c2, MAX(room_w / PT / mid - a->head_w, 20), a->head_w, none, brk);
        if (t->len <= n) lo = mid; else hi = mid;
        g_array_free(t, TRUE);
        if (lo >= 1) break;
      }
      scale = lo;
      g_array_free(none, TRUE);
    }
    if (brk) g_array_free(brk, TRUE);
  }
  for (int turn = 0;; turn++) {
    a->k = PT * scale;
    double pw = room_w / a->k, ph = room_h / a->k;
    if (a->head_h > ph * .4) { a->hr.a = -1; a->head_h = 0; }
    if (a->head_w > pw * .5) { a->hc.a = -1; a->head_w = 0; }
    double lead_h = a->hr.a >= 0 && rg.r1 <= a->hr.b ? a->head_h : 0, lead_w = a->hc.a >= 0 && rg.c1 <= a->hc.b ? a->head_w : 0;
    GArray *kr = keeps(g, sh, &rg, TRUE, ph - a->head_h), *kc = keeps(g, sh, &rg, FALSE, pw - a->head_w);
    GArray *br = pp->fit && !selection ? NULL : moved(b, sh, TRUE), *bc = pp->fit && !selection ? NULL : moved(b, sh, FALSE);
    if (a->rows) { g_array_free(a->rows, TRUE); g_array_free(a->cols, TRUE); }
    a->rows = split(ry, rg.r1, rg.r2, ph - a->head_h, lead_h, kr, br);
    a->cols = split(cx, rg.c1, rg.c2, pw - a->head_w, lead_w, kc, bc);
    g_array_free(kr, TRUE); g_array_free(kc, TRUE);
    if (br) g_array_free(br, TRUE);
    if (bc) g_array_free(bc, TRUE);
    if (!pp->fit || selection || turn > 25 || scale < .1) break;
    if ((!pp->fit_h || (int)a->rows->len <= pp->fit_h) && (!pp->fit_w || (int)a->cols->len <= pp->fit_w)) break;
    scale *= .97;
  }
  g_ptr_array_add(j->areas, a);
  for (guint c = 0; c < a->cols->len; c++)
    for (guint r = 0; r < a->rows->len; r++) {
      Page p = {j->areas->len - 1, r, c};
      if (a->rows->len * a->cols->len > 1 && nothing_there(b, a, &g_array_index(a->rows, Band, r), &g_array_index(a->cols, Band, c))) continue;
      g_array_append_val(j->pages, p);
    }
}

static gboolean selected(Sheet *s, ShRange *out) {
  ShGrid *g = sh_doc_grid(s);
  ShRange r = sh_grid_get_range(g);
  const ShRange *m = sh_merge_at(s->sheet, r.r1, r.c1);
  if ((r.r1 == r.r2 && r.c1 == r.c2) || (m && !memcmp(m, &r, sizeof r))) return FALSE;
  if (r.r1 == 0 && r.c1 == 0 && r.r2 >= sh_grid_n_rows(g) - 1 && r.c2 >= sh_grid_n_cols(g) - 1) return FALSE;
  *out = r;
  return TRUE;
}

static int shown_sheets(ShBook *b) {
  int n = 0;
  for (guint i = 0; i < b->sheets->len; i++) n += !((ShSheet *)b->sheets->pdata[i])->hidden;
  return n;
}

enum { P_SHEET, P_BOOK, P_SEL };
static int choices(Sheet *s, int out[3]) {
  ShRange r;
  int n = 0;
  out[n++] = P_SHEET;
  if (shown_sheets(s->book) > 1) out[n++] = P_BOOK;
  if (selected(s, &r)) out[n++] = P_SEL;
  return n;
}

const char *const *sh_print_choices(OdDoc *doc, int *first) {
  static const char *list[4];
  const char *const names[] = {_("Этот лист"), _("Вся книга"), _("Выделенные ячейки")};
  int c[3], n = choices(doc->priv, c);
  for (int i = 0; i < n; i++) list[i] = names[c[i]];
  list[n] = NULL;
  if (first) *first = 0;
  return list;
}

static void job_free(Job *j) {
  g_ptr_array_free(j->areas, TRUE);
  g_ptr_array_free(j->grids, TRUE);
  g_array_free(j->pages, TRUE);
  g_free(j);
}

int sh_print_begin(OdDoc *doc, OdPrintJob *job, GError **error) {
  Sheet *s = doc->priv;
  ShBook *b = s->book;
  int c[3], n = choices(s, c), what = c[CLAMP(job->choice, 0, n - 1)];
  sh_doc_commit(s);
  Job *j = g_new0(Job, 1);
  j->job = job;
  j->areas = g_ptr_array_new_with_free_func(area_free);
  j->grids = g_ptr_array_new_with_free_func(g_object_unref);
  j->pages = g_array_new(FALSE, FALSE, sizeof(Page));
  for (guint i = 0; i < b->sheets->len; i++) {
    ShSheet *sh = b->sheets->pdata[i];
    if (what == P_BOOK ? sh->hidden : sh != s->sheet) continue;
    if (!sh_book_ensure_loaded(b, sh, error)) { job_free(j); return 0; }
    sh_doc_values(s, sh);
    ShGrid *g = sh_grid_new_print(b, sh);
    g_ptr_array_add(j->grids, g);
    int nr, nc;
    sh_grid_print_pos(g, TRUE, &nr);
    sh_grid_print_pos(g, FALSE, &nc);
    ShRange all = {0, 0, nr - 1, nc - 1}, rg;
    if (what == P_SEL) {
      selected(s, &rg);
      rg.r2 = MIN(rg.r2, nr - 1); rg.c2 = MIN(rg.c2, nc - 1);
      if (rg.r2 - rg.r1 > 500 || rg.c2 - rg.c1 > 50) { ShRange t; if (!content(b, g, sh, rg, &t)) continue; rg.r2 = MIN(rg.r2, t.r2); rg.c2 = MIN(rg.c2, t.c2); }
      add_area(j, b, sh, g, rg, TRUE);
      continue;
    }
    GArray *a = areas_of(b, sh, builtin(b, sh, "_xlnm.Print_Area"));
    guint before = j->areas->len;
    for (guint k = 0; k < a->len; k++) {
      const ShArea *t = &g_array_index(a, ShArea, k);
      if (t->sheet != sh) continue;
      ShRange q = {t->range.r1, t->range.c1, MIN(t->range.r2, nr - 1), MIN(t->range.c2, nc - 1)}, f;
      if (q.r1 > q.r2 || q.c1 > q.c2) continue;
      if (t->range.r2 >= nr || t->range.c2 >= nc) { if (!content(b, g, sh, q, &f)) continue; q.r2 = MIN(q.r2, f.r2); q.c2 = MIN(q.c2, f.c2); }
      add_area(j, b, sh, g, q, FALSE);
    }
    g_array_free(a, TRUE);
    if (j->areas->len == before && content(b, g, sh, all, &rg)) add_area(j, b, sh, g, rg, FALSE);
  }
  n = j->pages->len;
  if (!n) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "%s", what == P_BOOK ? _("В книге ничего нет") : _("На этом листе ничего нет"));
    job_free(j);
    return 0;
  }
  job->priv = j;
  return n;
}

void sh_print_size(OdDoc *doc, OdPrintJob *job, int page, double *w, double *h) {
  const Job *j = job->priv;
  const Area *a = j && j->pages->len ? j->areas->pdata[g_array_index(j->pages, Page, CLAMP(page, 0, (int)j->pages->len - 1)).area] : NULL;
  *w = a ? a->W : job->paper_w; *h = a ? a->H : job->paper_h;
}

static void foot_text(cairo_t *cr, const char *text, double x, double y, double w, PangoAlignment al) {
  PangoLayout *l = pango_cairo_create_layout(cr);
  PangoFontDescription *fd = pango_font_description_from_string("Carlito,Liberation Sans,Noto Sans,sans-serif");
  pango_font_description_set_absolute_size(fd, 8 * PANGO_SCALE);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  pango_layout_set_width(l, MAX(w, 1) * PANGO_SCALE);
  pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
  pango_layout_set_alignment(l, al);
  pango_layout_set_text(l, text, -1);
  cairo_set_source_rgb(cr, .5, .5, .5);
  cairo_move_to(cr, x, y);
  pango_cairo_show_layout(cr, l);
  g_object_unref(l);
}

void sh_print_page(OdDoc *doc, OdPrintJob *job, int page, cairo_t *cr) {
  const Job *j = job->priv;
  if (page < 0 || page >= (int)j->pages->len) return;
  const Page *p = &g_array_index(j->pages, Page, page);
  const Area *a = j->areas->pdata[p->area];
  const Band *r = &g_array_index(a->rows, Band, p->row), *c = &g_array_index(a->cols, Band, p->col);
  const ShPaper *pp = &a->sheet->paper;
  gboolean top = a->hr.a >= 0 && r->a > a->hr.b, left = a->hc.a >= 0 && c->a > a->hc.b;
  double hh = top ? a->head_h : 0, hw = left ? a->head_w : 0, x = a->ml, y = a->mt;
  double w = (hw + c->q - c->p) * a->k, h = (hh + r->q - r->p) * a->k;
  if (pp->hcenter) x += MAX(0, (a->W - a->ml - a->mr - w) / 2);
  if (pp->vcenter) y += MAX(0, (a->H - a->mt - a->mb - a->foot - h) / 2);
  cairo_save(cr);
  cairo_translate(cr, x, y);
  cairo_scale(cr, a->k, a->k);
  for (int i = 0; i < 4; i++) {
    gboolean tr = i & 1, tc = i & 2;
    if ((tr && !top) || (tc && !left)) continue;
    const Band *br = tr ? &a->hr : r, *bc = tc ? &a->hc : c;
    ShRange q = {br->a, bc->a, br->b, bc->b};
    cairo_save(cr);
    cairo_translate(cr, (tc ? 0 : hw) - bc->p, (tr ? 0 : hh) - br->p);
    sh_grid_print(a->grid, cr, q, br->p, br->q, bc->p, bc->q, pp->grid, !tr && !tc);
    cairo_restore(cr);
  }
  cairo_restore(cr);
  double fy = a->H - MAX(a->mb / 2 + 4, FOOT);
  if (a->foot) fy = a->H - a->mb - FOOT + 2;
  double room = a->W - a->ml - a->mr;
  char *t = j->pages->len > 1 ? g_strdup_printf("%d / %u", page + 1, j->pages->len) : g_strdup("");
  foot_text(cr, a->sheet->name, a->ml, fy, room - 70, PANGO_ALIGN_LEFT);
  foot_text(cr, t, a->W - a->mr - 66, fy, 66, PANGO_ALIGN_RIGHT);
  g_free(t);
}

void sh_print_end(OdDoc *doc, OdPrintJob *job) {
  if (job->priv) job_free(job->priv);
  job->priv = NULL;
}
