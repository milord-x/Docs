#include "chart-priv.h"
#include "i18n.h"
#include <string.h>

#define TICK 3.5
enum { MAX_TICKS = 200 };

static void set_color(cairo_t *cr, const GdkRGBA *c) { cairo_set_source_rgba(cr, c->red, c->green, c->blue, c->alpha); }

const char *ch_keep(ChDraw *d, char *s) {
  g_ptr_array_add(d->tmp, s);
  return s;
}

static PangoFontDescription *font_desc(const ChTx *tx) {
  PangoFontDescription *f = pango_font_description_new();
  pango_font_description_set_family(f, tx->font ? tx->font : "Calibri");
  pango_font_description_set_absolute_size(f, (tx->size > 0 ? tx->size : 10) * PANGO_SCALE);
  if (tx->bold > 0) pango_font_description_set_weight(f, PANGO_WEIGHT_BOLD);
  if (tx->italic > 0) pango_font_description_set_style(f, PANGO_STYLE_ITALIC);
  return f;
}

static void set_width(PangoLayout *l, double width) {
  if (width <= 0) return;
  pango_layout_set_width(l, (int)(MIN(width, 10000) * PANGO_SCALE));
  pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
}

PangoLayout *ch_text(ChDraw *d, const char *text, const ChTx *tx, double width) {
  PangoLayout *l = pango_layout_new(d->pc);
  PangoFontDescription *f = font_desc(tx);
  pango_layout_set_font_description(l, f);
  pango_font_description_free(f);
  pango_layout_set_text(l, text ? text : "", -1);
  if (tx->underline > 0) {
    PangoAttrList *al = pango_attr_list_new();
    pango_attr_list_insert(al, pango_attr_underline_new(PANGO_UNDERLINE_SINGLE));
    pango_layout_set_attributes(l, al);
    pango_attr_list_unref(al);
  }
  set_width(l, width);
  return l;
}

static void layout_size(PangoLayout *l, double *w, double *h) {
  PangoRectangle r;
  pango_layout_get_extents(l, NULL, &r);
  if (w) *w = r.width / (double)PANGO_SCALE;
  if (h) *h = r.height / (double)PANGO_SCALE;
}

void ch_text_size(ChDraw *d, const char *text, const ChTx *tx, double width, double *w, double *h) {
  PangoLayout *l = ch_text(d, text, tx, width);
  layout_size(l, w, h);
  g_object_unref(l);
}

void ch_show(ChDraw *d, PangoLayout *l, const ChTx *tx, double x, double y) {
  PangoRectangle r;
  pango_layout_get_extents(l, NULL, &r);
  set_color(d->cr, &tx->color);
  cairo_move_to(d->cr, x - r.x / (double)PANGO_SCALE, y);
  pango_cairo_show_layout(d->cr, l);
}

static PangoLayout *rich_layout(ChDraw *d, const ChRich *rich, const ChTx *base, double width) {
  PangoLayout *l = ch_text(d, "", base, width);
  GString *s = g_string_new(NULL);
  PangoAttrList *al = pango_attr_list_new();
  for (int i = 0; i < rich->n; i++) {
    guint a = s->len;
    g_string_append(s, rich->runs[i].text);
    ChTx t = ch_tx_merge(*base, &rich->runs[i].tx);
    PangoFontDescription *f = font_desc(&t);
    PangoAttribute *at[4] = {pango_attr_font_desc_new(f),
      pango_attr_foreground_new(t.color.red * 65535, t.color.green * 65535, t.color.blue * 65535),
      pango_attr_foreground_alpha_new(MAX(1, t.color.alpha * 65535)),
      pango_attr_underline_new(t.underline > 0 ? PANGO_UNDERLINE_SINGLE : PANGO_UNDERLINE_NONE)};
    pango_font_description_free(f);
    for (int k = 0; k < 4; k++) {
      at[k]->start_index = a;
      at[k]->end_index = s->len;
      pango_attr_list_insert(al, at[k]);
    }
  }
  while (s->len && s->str[s->len - 1] == '\n') g_string_truncate(s, s->len - 1);
  pango_layout_set_text(l, s->str, s->len);
  pango_layout_set_attributes(l, al);
  pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
  pango_attr_list_unref(al);
  g_string_free(s, TRUE);
  return l;
}

void ch_fill_path(ChDraw *d, const ChFill *f, const GdkRGBA *autoc, ChRect r) {
  if (f->type == CH_FILL_NONE || (f->type == CH_FILL_AUTO && !autoc)) return;
  if (f->type == CH_FILL_GRAD) {
    double cx = r.x + r.w / 2, cy = r.y + r.h / 2, a = f->angle * G_PI / 180;
    double half = (fabs(r.w * cos(a)) + fabs(r.h * sin(a))) / 2;
    cairo_pattern_t *p = f->radial ? cairo_pattern_create_radial(cx, cy, 0, cx, cy, hypot(r.w, r.h) / 2)
                                   : cairo_pattern_create_linear(cx - half * cos(a), cy - half * sin(a), cx + half * cos(a), cy + half * sin(a));
    for (int i = 0; i < f->n_stops; i++)
      cairo_pattern_add_color_stop_rgba(p, f->stops[i].pos, f->stops[i].c.red, f->stops[i].c.green, f->stops[i].c.blue, f->stops[i].c.alpha);
    cairo_set_source(d->cr, p);
    cairo_pattern_destroy(p);
  } else set_color(d->cr, f->type == CH_FILL_SOLID ? &f->c : autoc);
  cairo_fill_preserve(d->cr);
}

void ch_stroke(ChDraw *d, const ChLine *l, const GdkRGBA *autoc, double autow) {
  const GdkRGBA *c = l->type == CH_FILL_SOLID ? &l->c : l->type == CH_FILL_AUTO ? autoc : NULL;
  if (!c) { cairo_new_path(d->cr); return; }
  double w = l->w > 0 ? l->w : autow > 0 ? autow : .75;
  static const double pat[6][4] = {{0}, {4, 3}, {1, 1.6}, {4, 3, 1, 3}, {8, 3}, {3, 1.2}};
  cairo_save(d->cr);
  if (l->dash) {
    double p[4];
    int n = l->dash == 3 ? 4 : 2;
    for (int i = 0; i < n; i++) p[i] = pat[l->dash][i] * w;
    cairo_set_dash(d->cr, p, n, 0);
    cairo_set_line_cap(d->cr, CAIRO_LINE_CAP_BUTT);
  }
  cairo_set_line_width(d->cr, w);
  set_color(d->cr, c);
  cairo_stroke(d->cr);
  cairo_restore(d->cr);
}

GdkRGBA ch_line_gray(const OdChart *c) {
  double t = .47;
  GdkRGBA a = c->tx.color, b = c->style > 40 ? c->dk1 : c->lt1;
  return (GdkRGBA){a.red + (b.red - a.red) * t, a.green + (b.green - a.green) * t, a.blue + (b.blue - a.blue) * t, 1};
}

static void draw_box(ChDraw *d, const ChSp *sp, const GdkRGBA *fill, const GdkRGBA *line, ChRect r, double radius) {
  if (r.w <= 0 || r.h <= 0) return;
  cairo_new_path(d->cr);
  if (radius > 0) {
    cairo_new_sub_path(d->cr);
    cairo_arc(d->cr, r.x + r.w - radius, r.y + radius, radius, -G_PI / 2, 0);
    cairo_arc(d->cr, r.x + r.w - radius, r.y + r.h - radius, radius, 0, G_PI / 2);
    cairo_arc(d->cr, r.x + radius, r.y + r.h - radius, radius, G_PI / 2, G_PI);
    cairo_arc(d->cr, r.x + radius, r.y + radius, radius, G_PI, 1.5 * G_PI);
    cairo_close_path(d->cr);
  } else cairo_rectangle(d->cr, r.x, r.y, r.w, r.h);
  ch_fill_path(d, &sp->fill, fill, r);
  ch_stroke(d, &sp->line, line, .75);
}

int ch_ser_points(const ChSer *s) { return s->val ? s->val->n : 0; }
double ch_val(const ChData *d, int i) { return d && i >= 0 && i < d->n ? d->v[i] : NAN; }

const char *ch_cat_text(ChDraw *d, const ChData *c, int i, const char *fmt) {
  if (!c || i < 0) return ch_keep(d, g_strdup_printf("%d", i + 1));
  if (i >= c->n) return "";
  if (c->live && c->s[i] && (!fmt || !g_ascii_strcasecmp(fmt, "general"))) return c->s[i];
  if (!isnan(c->v[i]) && (c->num || !c->s[i])) {
    const char *f = fmt && g_ascii_strcasecmp(fmt, "general") ? fmt : c->fmt;
    return ch_keep(d, ch_format(c->v[i], f, d->c->date1904));
  }
  return c->s[i] ? c->s[i] : "";
}

static double date_units(const ChDraw *d, double serial, int tu) {
  if (tu == 0) return floor(serial);
  int y, m, dd;
  ch_date_parts(serial, d->c->date1904, &y, &m, &dd);
  return tu == 1 ? y * 12 + m - 1 : y;
}

static double units_date(const ChDraw *d, double u, int tu) {
  if (tu == 0) return u;
  int k = (int)u;
  return tu == 1 ? ch_date_serial(k / 12, k % 12 + 1, 1, d->c->date1904) : ch_date_serial(k, 1, 1, d->c->date1904);
}

static double frac(const ChAxis *a, double v) {
  if (a->kind == CH_AX_VAL) {
    if (a->log_base) {
      if (v <= 0) return -.001;
      v = log10(v);
    }
    return a->hi > a->lo ? (v - a->lo) / (a->hi - a->lo) : 0;
  }
  if (a->tu >= 0) {
    double span = a->d1 - a->d0;
    return a->between ? (v - a->d0 + .5) / (span + 1) : span > 0 ? (v - a->d0) / span : .5;
  }
  return a->between ? (v + .5) / MAX(a->ncat, 1) : a->ncat > 1 ? v / (a->ncat - 1) : .5;
}

double ch_axis_pos(const ChAxis *a, double v) { return a->px0 + CLAMP(frac(a, v), -20, 20) * (a->px1 - a->px0); }

double ch_cat_pos(const ChAxis *a, const ChSer *s, int i) {
  if (a->tu >= 0) {
    double v = ch_val(s->cat ? s->cat : a->cats, i);
    if (isnan(v)) return NAN;
    if (a->tu == 0) return ch_axis_pos(a, floor(v));
    int y, m, dd;
    ch_date_parts(v, a->date1904, &y, &m, &dd);
    return ch_axis_pos(a, a->tu == 1 ? y * 12 + m - 1 : y);
  }
  return ch_axis_pos(a, i);
}

double ch_axis_slot(const ChAxis *a) {
  double n = a->tu >= 0 ? a->d1 - a->d0 + a->between : a->between ? a->ncat : a->ncat - 1;
  return fabs(a->px1 - a->px0) / MAX(n, 1);
}

static double cross_frac(const ChAxis *a) {
  const ChAxis *o = a->cross;
  if (!o) return 0;
  if (a->crosses == CH_CR_MAX) return 1;
  if (a->crosses == CH_CR_MIN) return 0;
  if (o->kind == CH_AX_VAL) {
    double v = a->crosses == CH_CR_AT ? a->crosses_at : 0;
    if (o->log_base && a->crosses == CH_CR_AUTO) return 0;
    return CLAMP(frac(o, v), 0, 1);
  }
  if (a->crosses == CH_CR_AT && o->tu < 0)
    return CLAMP(o->between ? (a->crosses_at - 1) / MAX(o->ncat, 1) : o->ncat > 1 ? (a->crosses_at - 1) / (o->ncat - 1) : 0, 0, 1);
  return 0;
}

double ch_cross_value(const ChAxis *a) {
  const ChAxis *o = a->cross;
  double v = o->lo + cross_frac(a) * (o->hi - o->lo);
  return o->log_base ? pow(10, v) : v;
}

static double cross_px(const ChAxis *a) { return a->cross ? a->cross->px0 + cross_frac(a) * (a->cross->px1 - a->cross->px0) : 0; }

static double nice_step(double raw) {
  if (!(raw > 0) || !isfinite(raw)) return 1;
  double p = pow(10, floor(log10(raw))), f = raw / p;
  return (f <= 1.0000001 ? 1 : f <= 2.0000001 ? 2 : f <= 5.0000001 ? 5 : 10) * p;
}

static void auto_scale(ChAxis *a, double lo, double hi, double max_n) {
  if (!isfinite(lo) || !isfinite(hi)) { lo = 0; hi = 1; }
  gboolean fix_lo = !isnan(a->min), fix_hi = !isnan(a->max);
  if (a->log_base) {
    double base = log10(a->log_base);
    if (!(hi > 0)) hi = 10;
    if (!(lo > 0)) lo = MIN(1, hi / 10);
    double l = fix_lo && a->min > 0 ? log10(a->min) : floor(log10(lo) / base + 1e-9) * base;
    double h = fix_hi && a->max > 0 ? log10(a->max) : ceil(log10(hi) / base - 1e-9) * base;
    if (l > 0 && !fix_lo) l = 0;
    if (h <= l) h = l + base;
    a->lo = l;
    a->hi = h;
    a->step = base * MAX(1, ceil((h - l) / base / max_n));
    return;
  }
  if (fix_lo) lo = a->min;
  if (fix_hi) hi = a->max;
  if (!fix_lo && !fix_hi && lo == hi && lo == 0) hi = 1;
  if (hi < lo) { if (fix_hi && !fix_lo) lo = hi - fabs(hi) - 1; else hi = lo + fabs(lo) + 1; }
  double l = lo, h = hi;
  if (!fix_lo) {
    if (lo >= 0) l = hi > 0 && (hi - lo) / hi < 1 / 6. && hi > lo ? lo - (hi - lo) / 2 : 0;
    else l = lo - .05 * (MAX(hi, 0) - lo);
  }
  if (!fix_hi) {
    if (hi <= 0) h = lo < 0 && (hi - lo) / -lo < 1 / 6. && hi > lo ? hi + (hi - lo) / 2 : 0;
    else h = hi + .05 * (hi - MIN(l, hi));
  }
  if (a->percent) { if (!fix_lo) l = lo < 0 ? -1 : 0; if (!fix_hi) h = hi > 0 ? 1 : 0; }
  if (h <= l) h = l + (l ? fabs(l) * .1 : 1);
  double step = a->major;
  if (step <= 0 || (h - l) / step > MAX_TICKS) step = nice_step((h - l) / MAX(max_n, 1));
  a->lo = fix_lo ? l : floor(l / step + 1e-7) * step;
  a->hi = fix_hi ? h : ceil(h / step - 1e-7) * step;
  if (a->major <= 0 && (a->hi - a->lo) / step > max_n + 1.01) {
    step = nice_step(step * 1.5);
    if (!fix_lo) a->lo = floor(l / step + 1e-7) * step;
    if (!fix_hi) a->hi = ceil(h / step - 1e-7) * step;
  }
  a->step = step;
}

static void value_range(const ChDraw *d, const ChAxis *a, double *lo, double *hi) {
  *lo = INFINITY;
  *hi = -INFINITY;
  for (int k = 0; k < d->c->n_groups; k++) {
    const ChGroup *g = d->c->groups[k];
    gboolean xy = g->type == CH_SCATTER || g->type == CH_BUBBLE;
    if (g->y != a && !(xy && g->x == a)) continue;
    double glo = INFINITY, ghi = -INFINITY;
    if (g->type == CH_BOX && d->c->cx)
      for (int i = 0; i < d->c->cx->n_ser * d->c->cx->n_cat; i++) {
        const ChBox *b = &d->c->cx->box[i];
        if (!b->n) continue;
        glo = MIN(glo, b->v[0]);
        ghi = MAX(ghi, b->v[b->n - 1]);
      }
    for (int s = 0; s < g->n_ser && g->type != CH_BOX; s++) {
      const ChSer *se = g->ser[s];
      int n = ch_ser_points(se);
      for (int i = 0; i < n; i++) {
        double v;
        if (g->x == a) v = se->cat && !isnan(ch_val(se->cat, i)) ? ch_val(se->cat, i) : i + 1;
        else if (g->grouping && !xy && g->type != CH_RADAR) v = isnan(ch_val(se->val, i)) ? NAN : ch_stack(g, s, i, NULL);
        else v = ch_val(se->val, i);
        if (isnan(v) || (a->log_base && v <= 0)) continue;
        if (se->from && g->y == a) { glo = MIN(glo, ch_val(se->from, i)); ghi = MAX(ghi, ch_val(se->from, i)); }
        glo = MIN(glo, v);
        ghi = MAX(ghi, v);
      }
    }
    if (g->type == CH_BUBBLE && ghi >= glo) {
      double m = (ghi - glo) * .12 * MIN(g->bubble_scale, 2);
      if (m == 0) m = fabs(ghi) * .1 + (ghi == 0);
      glo = glo >= 0 && glo - m < 0 ? 0 : glo - m;
      ghi += m;
    }
    *lo = MIN(*lo, glo);
    *hi = MAX(*hi, ghi);
  }
}

static const char *axis_fmt(const ChAxis *a) {
  gboolean general = !a->fmt || !*a->fmt || !g_ascii_strcasecmp(a->fmt, "general");
  if (a->percent && a->kind == CH_AX_VAL) return general || a->linked ? "0%" : a->fmt;
  if (a->linked || !a->fmt) return general ? a->auto_fmt : a->fmt;
  return a->fmt;
}

static const char *value_text(ChDraw *d, const ChAxis *a, double v) {
  if (a->log_base) v = pow(10, v);
  else if (fabs(v) < fabs(a->step) * 1e-9) v = 0;
  return ch_keep(d, ch_format(v / a->unit, axis_fmt(a), d->c->date1904));
}

static int ticks(const ChAxis *a, double step, double *out) {
  int n = 0;
  for (int i = 0; n < MAX_TICKS; i++) {
    double v = a->lo + i * step;
    if (v > a->hi + step * 1e-6) break;
    out[n++] = v;
  }
  return n;
}

static double tick_px(const ChAxis *a, double v) {
  return a->px0 + (a->hi > a->lo ? (v - a->lo) / (a->hi - a->lo) : 0) * (a->px1 - a->px0);
}

static ChTx axis_tx(const ChDraw *d, const ChAxis *a) { return ch_tx_merge(d->c->tx, &a->tx); }

static void axis_data(ChDraw *d, ChAxis *a) {
  OdChart *c = d->c;
  a->cats = NULL;
  a->ncat = 0;
  a->tu = -1;
  a->percent = FALSE;
  a->date1904 = c->date1904;
  a->auto_fmt = NULL;
  if (a->kind != CH_AX_VAL) a->between = a->cross ? a->cross->between : TRUE;
  for (int k = 0; k < c->n_groups; k++) {
    ChGroup *g = c->groups[k];
    if (g->x != a && g->y != a) continue;
    if (g->y == a && g->grouping == CH_GROUP_PERCENT) a->percent = TRUE;
    if (g->x == a && (g->type == CH_BAR || g->type == CH_BOX)) a->between = TRUE;
    for (int s = 0; s < g->n_ser; s++) {
      ChSer *se = g->ser[s];
      ChData *src = g->y == a ? se->val : se->cat;
      if (src && src->fmt && !a->auto_fmt) a->auto_fmt = src->fmt;
      if (g->y == a) continue;
      if (se->cat && se->cat->n && (!a->cats || se->cat->n > a->cats->n)) a->cats = se->cat;
      a->ncat = MAX(a->ncat, MAX(ch_ser_points(se), se->cat ? se->cat->n : 0));
    }
  }
  if (a->kind != CH_AX_DATE || !a->cats) return;
  double lo = INFINITY, hi = -INFINITY, gap = INFINITY, prev = NAN;
  for (int i = 0; i < a->cats->n; i++) {
    double v = a->cats->v[i];
    if (isnan(v)) continue;
    lo = MIN(lo, v);
    hi = MAX(hi, v);
    if (!isnan(prev) && v != prev) gap = MIN(gap, fabs(v - prev));
    prev = v;
  }
  if (lo > hi) return;
  a->tu = a->base_tu >= 0 ? a->base_tu : gap >= 365 && isfinite(gap) ? 2 : gap >= 28 && isfinite(gap) ? 1 : 0;
  if (!isnan(a->min)) lo = a->min;
  if (!isnan(a->max)) hi = MAX(a->max, lo);
  lo = CLAMP(lo, -650000, 2958465);
  hi = CLAMP(hi, lo, 2958465);
  a->d0 = date_units(d, lo, a->tu);
  a->d1 = date_units(d, hi, a->tu);
}

typedef struct { double pos; const char *text; } Lbl;

static GArray *axis_labels(ChDraw *d, ChAxis *a) {
  GArray *r = g_array_new(FALSE, FALSE, sizeof(Lbl));
  if (a->kind == CH_AX_VAL) {
    double t[MAX_TICKS];
    int n = ticks(a, a->step, t);
    for (int i = 0; i < n; i++) {
      Lbl l = {tick_px(a, t[i]), value_text(d, a, t[i])};
      g_array_append_val(r, l);
    }
  } else if (a->tu >= 0) {
    int sk = MAX(a->skip, 1);
    for (double u = a->d0; u <= a->d1 && r->len < 2000; u += sk) {
      const char *f = axis_fmt(a);
      Lbl l = {ch_axis_pos(a, u), ch_keep(d, ch_format(units_date(d, u, a->tu), f ? f : "dd.mm.yyyy", d->c->date1904))};
      g_array_append_val(r, l);
    }
  } else {
    int sk = MAX(a->skip, 1);
    for (int i = 0; i < a->ncat; i += sk) {
      Lbl l = {ch_axis_pos(a, i), a->cats ? ch_cat_text(d, a->cats, i, a->linked ? NULL : a->fmt) : ch_cat_text(d, NULL, i, NULL)};
      g_array_append_val(r, l);
    }
  }
  return r;
}

static double widest_word(ChDraw *d, const char *s, const ChTx *tx) {
  double best = 0;
  char **w = g_strsplit_set(s, " \n\t", -1);
  for (char **p = w; *p; p++) {
    double pw;
    if (!**p) continue;
    ch_text_size(d, *p, tx, 0, &pw, NULL);
    best = MAX(best, pw);
  }
  g_strfreev(w);
  return best;
}

static int n_outer_levels(const ChAxis *a) { return a->kind == CH_AX_CAT && a->cats ? a->cats->n_outer : 0; }

static void axis_measure(ChDraw *d, ChAxis *a) {
  ChTx tx = axis_tx(d, a);
  double em = tx.size > 0 ? tx.size : 10, len = fabs(a->px1 - a->px0), fh;
  ch_text_size(d, "0", &tx, 0, NULL, &fh);
  gboolean shown = !a->deleted && a->lblpos != CH_TL_NONE;
  a->lrot = a->tx.has_rot ? fmod(a->tx.rot, 180) : 0;
  a->lblw = 0;
  a->thick = 0;
  a->skip = 1;
  if (a->kind == CH_AX_VAL) {
    double lo, hi;
    value_range(d, a, &lo, &hi);
    double max_n = CLAMP(a->horiz ? len / (em * 3) : len / (em * 2), 2, 10);
    for (int tries = 0; tries < 6; tries++) {
      auto_scale(a, lo, hi, max_n);
      if (!a->horiz || a->major > 0 || !shown) break;
      GArray *l = axis_labels(d, a);
      double mw = 0;
      for (guint i = 0; i < l->len; i++) { double w; ch_text_size(d, g_array_index(l, Lbl, i).text, &tx, 0, &w, NULL); mw = MAX(mw, w); }
      double pitch = len * a->step / MAX(a->hi - a->lo, 1e-300);
      g_array_unref(l);
      if (a->lrot != 0 || mw + em * .6 <= pitch || max_n <= 2) break;
      max_n = MAX(2, MIN(max_n - 1, len / (mw + em)));
    }
  } else {
    double slot = ch_axis_slot(a);
    double pitch = (a->horiz && a->lrot == 0) || !a->horiz ? fh * .95 : fh * 1.05;
    int fit = MAX(1, (int)ceil(pitch / MAX(slot, 1e-6) - .02));
    int want = a->tu >= 0 ? 0 : a->lbl_skip;
    if (a->tu >= 0 && a->major > 0) {
      int f = a->tu == 0 ? (a->major_tu == 2 ? 365 : a->major_tu == 1 ? 30 : 1) : a->tu == 1 ? (a->major_tu == 2 ? 12 : 1) : 1;
      want = MAX(1, (int)(a->major * f));
    }
    a->skip = want ? want : fit;
    if (a->horiz && shown) {
      double mw = 0, word = 0, hmax = d->full.h * .28;
      GArray *l = axis_labels(d, a);
      guint st = MAX(1, l->len / 300);
      for (guint i = 0; i < l->len; i += st) {
        double w;
        const char *t = g_array_index(l, Lbl, i).text;
        ch_text_size(d, t, &tx, 0, &w, NULL);
        mw = MAX(mw, w);
        word = MAX(word, widest_word(d, t, &tx));
      }
      double room = slot * a->skip - em * .25, lines = 1;
      if (mw > room && word <= room)
        for (guint i = 0; i < l->len; i += st) { double h; ch_text_size(d, g_array_index(l, Lbl, i).text, &tx, room, NULL, &h); lines = MAX(lines, h / fh); }
      g_array_unref(l);
      gboolean level = a->tx.has_rot && a->lrot == 0;
      if (a->lrot != 0) a->lblw = 0;
      else if (mw <= room || (word <= room && lines * fh <= MAX(hmax, fh * 2.1))) a->lblw = MAX(room, 1);
      else if (level || n_outer_levels(a)) {
        if (!want) a->skip = MIN(MAX(a->ncat, 1), MAX(1, (int)ceil((word + em * .3) / MAX(slot, 1e-6))));
        a->lblw = slot * a->skip - em * .2;
      } else if (a->tu >= 0 && !want) a->skip = MAX(1, (int)ceil((mw + em * .8) / MAX(slot, 1e-6)));
      else a->lrot = slot * a->skip >= fh * 1.35 ? -45 : -90;
    }
  }
  if (a->deleted) return;
  double out = a->major_tick == 1 || a->major_tick == 3 ? TICK : 0;
  a->thick = out;
  if (!shown) return;
  double cap = a->horiz ? d->full.h * .35 : d->full.w * .35;
  double r = fabs(a->lrot) * G_PI / 180, mt = 0;
  GArray *l = axis_labels(d, a);
  guint st = a->kind == CH_AX_VAL ? 1 : MAX(1, l->len / 300);
  for (guint i = 0; i < l->len; i += st) {
    double w, h;
    ch_text_size(d, g_array_index(l, Lbl, i).text, &tx, a->horiz ? a->lblw : 0, &w, &h);
    if (a->horiz) mt = MAX(mt, a->lrot ? w * sin(r) + h * cos(r) : h);
    else {
      if (a->kind != CH_AX_VAL && w > cap) ch_text_size(d, g_array_index(l, Lbl, i).text, &tx, cap, &w, &h);
      mt = MAX(mt, w * cos(r) + h * sin(r));
    }
  }
  g_array_unref(l);
  a->thick += MIN(mt, cap) + em * .4 + n_outer_levels(a) * fh * 1.25;
}

static char axis_side(const ChAxis *a) {
  double f = cross_frac(a);
  gboolean far = a->lblpos == CH_TL_HIGH || (a->lblpos != CH_TL_LOW && f > .999);
  const ChAxis *o = a->cross;
  if (a->lblpos == CH_TL_NEXT && a->crosses == CH_CR_AUTO && f > .999 && o && o->hi <= 0 && o->kind == CH_AX_VAL) far = TRUE;
  double p = !o ? 0 : far ? o->px1 - o->px0 : o->px0 - o->px1;
  if (a->horiz) return p > 0 ? 'b' : 't';
  return p > 0 ? 'r' : 'l';
}

static double axis_outside(const ChDraw *d, const ChAxis *a, char side) {
  if (a->deleted || a->lblpos == CH_TL_NONE) return a->thick;
  if (a->lblpos != CH_TL_NEXT) return a->thick;
  double at = cross_px(a);
  double edge = side == 'l' ? d->plot.x : side == 'r' ? d->plot.x + d->plot.w : side == 't' ? d->plot.y : d->plot.y + d->plot.h;
  return MAX(0, a->thick - fabs(at - edge));
}

static const char *title_text(const OdChart *c, const ChTitle *t) { return t->data && t->data->n && t->data->s[0] ? t->data->s[0] : NULL; }

static PangoLayout *title_layout(ChDraw *d, const ChTitle *t, const char *fallback, ChTx *tx, double width) {
  if (t->rich.n) return rich_layout(d, &t->rich, tx, width);
  const char *s = title_text(d->c, t);
  if (!s || !*s) s = fallback;
  if (!s || !*s) return NULL;
  PangoLayout *l = ch_text(d, s, tx, width);
  pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
  return l;
}

static ChTx axis_title_tx(const ChDraw *d, const ChAxis *a) {
  ChTx b = d->c->tx;
  b.bold = TRUE;
  ChTx t = ch_tx_merge(b, &a->title.tx);
  if (!t.has_rot) t.rot = a->horiz ? 0 : -90;
  return t;
}

static PangoLayout *axis_title(ChDraw *d, const ChAxis *a, ChTx *tx, double *bw, double *bh) {
  if (!a->title.present && !(a->unit_label && !a->deleted)) return NULL;
  *tx = axis_title_tx(d, a);
  gboolean along = a->horiz == (fabs(sin(tx->rot * G_PI / 180)) < .5);
  double width = along ? MAX((a->horiz ? d->full.w : d->full.h) * .8, 20) : MAX((a->horiz ? d->full.h : d->full.w) * .25, 20);
  PangoLayout *l = title_layout(d, &a->title, a->title.present ? _("Название оси") : a->unit_label, tx, width);
  if (!l) return NULL;
  double w, h, r = tx->rot * G_PI / 180;
  layout_size(l, &w, &h);
  *bw = fabs(w * cos(r)) + fabs(h * sin(r));
  *bh = fabs(w * sin(r)) + fabs(h * cos(r));
  return l;
}

static void place_axes(ChDraw *d) {
  for (int i = 0; i < d->c->n_groups; i++) {
    ChGroup *g = d->c->groups[i];
    ChAxis *ax[2] = {g->x, g->y};
    for (int k = 0; k < 2; k++) {
      ChAxis *a = ax[k];
      if (!a) continue;
      double s = a->horiz ? d->plot.x : d->plot.y + d->plot.h, e = a->horiz ? d->plot.x + d->plot.w : d->plot.y;
      a->px0 = a->reversed ? e : s;
      a->px1 = a->reversed ? s : e;
    }
  }
}

static GPtrArray *used_axes(OdChart *c) {
  GPtrArray *r = g_ptr_array_new();
  for (int i = 0; i < c->n_groups; i++) {
    ChAxis *ax[2] = {c->groups[i]->x, c->groups[i]->y};
    for (int k = 0; k < 2; k++) if (ax[k] && !g_ptr_array_find(r, ax[k], NULL)) g_ptr_array_add(r, ax[k]);
  }
  return r;
}

static void layout_plot(ChDraw *d, GPtrArray *axes, ChRect area) {
  const ChLayout *m = &d->c->plot_layout;
  gboolean manual = m->set && !isnan(m->x) && !isnan(m->y) && !isnan(m->w) && !isnan(m->h) && m->w > .01 && m->h > .01;
  if (manual) {
    area.x = d->full.x + m->x * d->full.w;
    area.y = d->full.y + m->y * d->full.h;
    area.w = (m->w_edge ? m->w - m->x : m->w) * d->full.w;
    area.h = (m->h_edge ? m->h - m->y : m->h) * d->full.h;
    area.w = CLAMP(area.w, 4, MAX(d->full.x + d->full.w - area.x, 4));
    area.h = CLAMP(area.h, 4, MAX(d->full.y + d->full.h - area.y, 4));
  }
  gboolean inner = manual && m->inner;
  d->plot = area;
  for (guint i = 0; i < axes->len; i++) axis_data(d, axes->pdata[i]);
  for (int pass = 0; pass < (inner ? 2 : 4); pass++) {
    place_axes(d);
    double res[4] = {0};
    for (guint i = 0; i < axes->len; i++) axis_measure(d, axes->pdata[i]);
    if (inner) continue;
    for (guint i = 0; i < axes->len; i++) {
      ChAxis *a = axes->pdata[i];
      char side = axis_side(a);
      int k = side == 'l' ? 0 : side == 't' ? 1 : side == 'r' ? 2 : 3;
      double need = axis_outside(d, a, side);
      ChTx tx;
      double bw = 0, bh = 0;
      PangoLayout *t = axis_title(d, a, &tx, &bw, &bh);
      if (t) {
        g_object_unref(t);
        if (!a->title.overlay && !a->title.layout.set) need += (a->horiz ? bh : bw) + 4;
      }
      res[k] = MAX(res[k], need);
      if (a->deleted || a->lblpos == CH_TL_NONE) continue;
      GArray *l = axis_labels(d, a);
      if (l->len && (a->kind == CH_AX_VAL || !a->between)) {
        ChTx at = axis_tx(d, a);
        double w0, h0, w1, h1;
        ch_text_size(d, g_array_index(l, Lbl, 0).text, &at, a->horiz ? a->lblw : 0, &w0, &h0);
        ch_text_size(d, g_array_index(l, Lbl, l->len - 1).text, &at, a->horiz ? a->lblw : 0, &w1, &h1);
        if (a->horiz && a->lrot == 0) {
          gboolean flip = a->px0 > a->px1;
          res[0] = MAX(res[0], (flip ? w1 : w0) / 2);
          res[2] = MAX(res[2], (flip ? w0 : w1) / 2);
        } else if (!a->horiz) res[1] = MAX(res[1], h1 / 2);
      }
      g_array_unref(l);
    }
    double minw = area.w * .2, minh = area.h * .2;
    ChRect r = {area.x + res[0], area.y + res[1], area.w - res[0] - res[2], area.h - res[1] - res[3]};
    if (r.w < minw) { r.x = area.x + MIN(res[0], area.w - minw); r.w = minw; }
    if (r.h < minh) { r.y = area.y + MIN(res[1], area.h - minh); r.h = minh; }
    d->plot = r;
  }
  place_axes(d);
  for (guint i = 0; i < axes->len; i++) axis_measure(d, axes->pdata[i]);
}

static double snap(const ChDraw *d, double v, gboolean y) {
  cairo_matrix_t m;
  cairo_get_matrix(d->cr, &m);
  double s = y ? m.yy : m.xx, o = y ? m.y0 : m.x0;
  if (m.xy != 0 || m.yx != 0 || fabs(s) < 1e-6) return v;
  return (floor(v * s + o) + .5 - o) / s;
}

static void axis_line_at(ChDraw *d, const ChAxis *a, double pos) {
  cairo_t *cr = d->cr;
  if (a->horiz) { pos = snap(d, pos, FALSE); cairo_move_to(cr, pos, d->plot.y); cairo_line_to(cr, pos, d->plot.y + d->plot.h); }
  else { pos = snap(d, pos, TRUE); cairo_move_to(cr, d->plot.x, pos); cairo_line_to(cr, d->plot.x + d->plot.w, pos); }
}

static int minor_ticks(const ChAxis *a, double *t) {
  if (a->kind != CH_AX_VAL) return 0;
  if (a->log_base) {
    int n = 0;
    for (double e = floor(a->lo); e < a->hi && n < MAX_TICKS - 10; e++)
      for (int k = 2; k < 10; k++) { double v = e + log10(k); if (v > a->lo && v < a->hi) t[n++] = v; }
    return n;
  }
  double st = a->minor > 0 ? a->minor : a->step / 5;
  return (a->hi - a->lo) / st > MAX_TICKS ? 0 : ticks(a, st, t);
}

static int cat_ticks(const ChAxis *a, double *t, int max) {
  int n = 0, count = a->tu >= 0 ? (int)(a->d1 - a->d0) + 1 : a->ncat, sk = MAX(a->mark_skip ? a->mark_skip : a->skip, 1);
  while (count / sk > max - 2) sk *= 2;
  double len = a->px1 - a->px0;
  if (a->between) { for (int i = 0; i <= count && n < max; i += sk) t[n++] = a->px0 + len * i / MAX(count, 1); }
  else for (int i = 0; i < count && n < max; i += sk) t[n++] = a->px0 + (count > 1 ? len * i / (count - 1) : len / 2);
  return n;
}

static void draw_grid(ChDraw *d, const ChAxis *a, gboolean minor) {
  if (minor ? !a->has_minor_grid : !a->has_major_grid) return;
  double t[1024];
  GdkRGBA g = ch_line_gray(d->c);
  g.alpha = minor ? .18 : .34;
  int n;
  cairo_new_path(d->cr);
  if (a->kind != CH_AX_VAL) {
    if (minor) return;
    n = cat_ticks(a, t, G_N_ELEMENTS(t));
    for (int i = 0; i < n; i++) axis_line_at(d, a, t[i]);
  } else {
    n = minor ? minor_ticks(a, t) : ticks(a, a->step, t);
    for (int i = 0; i < n; i++) axis_line_at(d, a, tick_px(a, t[i]));
  }
  ch_stroke(d, minor ? &a->minor_grid : &a->major_grid, &g, .75);
}

static void tick_path(ChDraw *d, const ChAxis *a, double pos, double at, int kind, double out, double len) {
  double p0 = kind == 2 ? at : at + out * len, p1 = kind == 1 ? at : at - out * len;
  if (a->horiz) { pos = snap(d, pos, FALSE); cairo_move_to(d->cr, pos, p0); cairo_line_to(d->cr, pos, p1); }
  else { pos = snap(d, pos, TRUE); cairo_move_to(d->cr, p0, pos); cairo_line_to(d->cr, p1, pos); }
}

static void draw_outer_levels(ChDraw *d, const ChAxis *a, const ChTx *tx, double at, double out, double inner) {
  double fh;
  ch_text_size(d, "0", tx, 0, NULL, &fh);
  GdkRGBA gray = ch_line_gray(d->c);
  for (int k = 0; k < a->cats->n_outer; k++) {
    const ChLevel *lv = &a->cats->outer[k];
    double off = at + out * (inner + fh * 1.25 * k), row = fh * 1.25;
    for (int i = 0; i < lv->n && i < a->ncat; ) {
      int e = i + 1;
      while (e < lv->n && e < a->ncat && !lv->s[e]) e++;
      double p0 = a->px0 + (a->px1 - a->px0) * i / a->ncat, p1 = a->px0 + (a->px1 - a->px0) * e / a->ncat;
      if (lv->s[i]) {
        PangoLayout *l = ch_text(d, lv->s[i], tx, 0);
        pango_layout_set_width(l, (int)(MAX(fabs(p1 - p0) - 2, 1) * PANGO_SCALE));
        pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
        double w, h;
        layout_size(l, &w, &h);
        cairo_save(d->cr);
        if (a->horiz) cairo_translate(d->cr, (p0 + p1) / 2, off + out * row / 2);
        else { cairo_translate(d->cr, off + out * row / 2, (p0 + p1) / 2); cairo_rotate(d->cr, -G_PI / 2); }
        ch_show(d, l, tx, -w / 2, -h / 2);
        cairo_restore(d->cr);
        g_object_unref(l);
      }
      cairo_new_path(d->cr);
      if (a->horiz) { cairo_move_to(d->cr, snap(d, p0, FALSE), at); cairo_line_to(d->cr, snap(d, p0, FALSE), off + out * row); }
      else { cairo_move_to(d->cr, at, snap(d, p0, TRUE)); cairo_line_to(d->cr, off + out * row, snap(d, p0, TRUE)); }
      ch_stroke(d, &a->sp.line, &gray, .75);
      i = e;
    }
  }
}

static void draw_axis(ChDraw *d, ChAxis *a) {
  cairo_t *cr = d->cr;
  char side = axis_side(a);
  double out = side == 'l' || side == 't' ? -1 : 1;
  double edge = side == 'l' ? d->plot.x : side == 'r' ? d->plot.x + d->plot.w : side == 't' ? d->plot.y : d->plot.y + d->plot.h;
  double at = cross_px(a);
  ChTx tx = axis_tx(d, a);
  double em = tx.size > 0 ? tx.size : 10;
  if (!a->deleted) {
    GdkRGBA gray = ch_line_gray(d->c);
    double t[1024];
    int n;
    cairo_new_path(cr);
    double p = snap(d, at, a->horiz);
    if (a->horiz) { cairo_move_to(cr, d->plot.x, p); cairo_line_to(cr, d->plot.x + d->plot.w, p); }
    else { cairo_move_to(cr, p, d->plot.y); cairo_line_to(cr, p, d->plot.y + d->plot.h); }
    if (a->major_tick) {
      n = a->kind == CH_AX_VAL ? ticks(a, a->step, t) : cat_ticks(a, t, G_N_ELEMENTS(t));
      for (int i = 0; i < n; i++) tick_path(d, a, a->kind == CH_AX_VAL ? tick_px(a, t[i]) : t[i], p, a->major_tick, out, TICK);
    }
    if (a->minor_tick) {
      n = minor_ticks(a, t);
      for (int i = 0; i < n; i++) tick_path(d, a, tick_px(a, t[i]), p, a->minor_tick, out, TICK * .6);
    }
    ch_stroke(d, &a->sp.line, &gray, .75);
  }
  double from = a->lblpos == CH_TL_NEXT ? at : edge;
  if (!a->deleted && a->lblpos != CH_TL_NONE) {
    double gap = (a->major_tick == 1 || a->major_tick == 3 ? TICK : 0) + em * .22;
    double base = from + out * gap, cap = (a->horiz ? d->full.h : d->full.w) * .35, r = a->lrot * G_PI / 180, inner = 0;
    GArray *l = axis_labels(d, a);
    for (guint i = 0; i < l->len; i++) {
      Lbl *b = &g_array_index(l, Lbl, i);
      if (!b->text || !*b->text) continue;
      PangoLayout *pl = ch_text(d, b->text, &tx, a->horiz ? a->lblw : 0);
      double w, h;
      layout_size(pl, &w, &h);
      if (!a->horiz && a->kind != CH_AX_VAL && w > cap) {
        set_width(pl, cap);
        pango_layout_set_alignment(pl, side == 'l' ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
        layout_size(pl, &w, &h);
      }
      if (a->horiz && a->lrot != 0 && w * fabs(sin(r)) > cap) {
        pango_layout_set_width(pl, (int)(cap / fabs(sin(r)) * PANGO_SCALE));
        pango_layout_set_ellipsize(pl, PANGO_ELLIPSIZE_END);
        layout_size(pl, &w, &h);
      }
      if (a->horiz && a->lblw > 0) pango_layout_set_alignment(pl, PANGO_ALIGN_CENTER);
      cairo_save(cr);
      if (a->horiz && r == 0) ch_show(d, pl, &tx, b->pos - w / 2, out > 0 ? base : base - h);
      else if (a->horiz) {
        cairo_translate(cr, b->pos, base + out * h / 2 * fabs(cos(r)));
        cairo_rotate(cr, r);
        ch_show(d, pl, &tx, (r < 0) == (out > 0) ? -w : 0, -h / 2);
      } else {
        double bw = fabs(w * cos(r)) + fabs(h * sin(r));
        cairo_translate(cr, base + out * bw / 2, b->pos);
        cairo_rotate(cr, r);
        ch_show(d, pl, &tx, -w / 2, -h / 2);
      }
      cairo_restore(cr);
      inner = MAX(inner, a->horiz ? h : w);
      g_object_unref(pl);
    }
    g_array_unref(l);
    if (n_outer_levels(a)) draw_outer_levels(d, a, &tx, from, out, gap + MIN(inner, cap) + em * .2);
  }
  ChTx tt;
  double bw, bh, w, h;
  PangoLayout *pl = axis_title(d, a, &tt, &bw, &bh);
  if (!pl) return;
  layout_size(pl, &w, &h);
  double off = axis_outside(d, a, side) + 3;
  double cx = a->horiz ? d->plot.x + d->plot.w / 2 : edge + out * (off + bw / 2);
  double cy = a->horiz ? edge + out * (off + bh / 2) : d->plot.y + d->plot.h / 2;
  const ChLayout *m = &a->title.layout;
  if (m->set && !isnan(m->x)) cx = m->x_edge ? d->full.x + m->x * d->full.w + bw / 2 : cx + m->x * d->full.w;
  if (m->set && !isnan(m->y)) cy = m->y_edge ? d->full.y + m->y * d->full.h + bh / 2 : cy + m->y * d->full.h;
  cx = CLAMP(cx, d->full.x + bw / 2, MAX(d->full.x + d->full.w - bw / 2, d->full.x + bw / 2));
  cy = CLAMP(cy, d->full.y + bh / 2, MAX(d->full.y + d->full.h - bh / 2, d->full.y + bh / 2));
  draw_box(d, &a->title.sp, NULL, NULL, (ChRect){cx - bw / 2 - 2, cy - bh / 2 - 1, bw + 4, bh + 2}, 0);
  cairo_save(cr);
  cairo_translate(cr, cx, cy);
  cairo_rotate(cr, tt.rot * G_PI / 180);
  ch_show(d, pl, &tt, -w / 2, -h / 2);
  cairo_restore(cr);
  g_object_unref(pl);
}

typedef struct {
  const char *name;
  ChTx tx;
  gboolean line, area, marker;
  ChFill fill;
  ChLine stroke;
  GdkRGBA autoc, mautoc;
  double autow;
  ChMarker m;
} Key;

static gboolean entry_visible(const OdChart *c, int idx, ChTx *tx) {
  for (int i = 0; i < c->n_leg_entries; i++) {
    if (c->leg_entries[i].idx != idx) continue;
    if (c->leg_entries[i].deleted) return FALSE;
    *tx = ch_tx_merge(*tx, &c->leg_entries[i].tx);
  }
  return TRUE;
}

static const char *ser_name(ChDraw *d, const ChSer *s) {
  if (s->name && s->name->n) {
    GString *g = g_string_new(NULL);
    for (int i = 0; i < s->name->n; i++) {
      const char *t = s->name->s[i] ? s->name->s[i] : "";
      if (*t && g->len) g_string_append_c(g, ' ');
      g_string_append(g, t);
    }
    if (g->len) return ch_keep(d, g_string_free(g, FALSE));
    g_string_free(g, TRUE);
  }
  return ch_keep(d, g_strdup_printf(_("Ряд%d"), s->order + 1));
}

static GArray *legend_keys(ChDraw *d) {
  OdChart *c = d->c;
  GArray *r = g_array_new(FALSE, TRUE, sizeof(Key));
  ChTx base = ch_tx_merge(c->tx, &c->legend_tx);
  int idx = 0;
  gboolean points = c->n_groups == 1 && ch_group_varied(c, c->groups[0]);
  if (points) {
    ChGroup *g = c->groups[0];
    ChSer *s = g->ser[0];
    int n = MAX(ch_ser_points(s), s->cat ? s->cat->n : 0);
    for (int i = 0; i < n && i < 200; i++) {
      Key k = {.tx = base};
      if (!entry_visible(c, i, &k.tx)) continue;
      k.name = ch_cat_text(d, s->cat, i, NULL);
      if (!*k.name) continue;
      ch_point_style(c, g, s, i, &k.fill, &k.stroke, &k.autoc);
      g_array_append_val(r, k);
    }
    return r;
  }
  for (int gi = 0; gi < c->n_groups; gi++) {
    ChGroup *g = c->groups[gi];
    guint first = r->len;
    for (int si = 0; si < g->n_ser; si++) {
      ChSer *s = g->ser[si];
      Key k = {.tx = base};
      int my = idx++;
      if (s->sp.fill.type == CH_FILL_NONE && g->type == CH_BAR && (!s->name || !s->name->n || !s->name->s[0] || !*s->name->s[0])) continue;
      if (!entry_visible(c, my, &k.tx)) continue;
      k.name = ser_name(d, s);
      ch_point_style(c, g, s, -1, &k.fill, &k.stroke, &k.autoc);
      k.area = g->type >= CH_BOX || g->type == CH_BAR || g->type == CH_AREA || g->type == CH_BUBBLE || g->filled;
      k.line = !k.area && k.stroke.type != CH_FILL_NONE && (g->type != CH_SCATTER || g->scatter_line);
      k.marker = !k.area && ch_marker_style(c, g, s, -1, &k.m, &k.mautoc);
      k.autow = 2.25;
      g_array_append_val(r, k);
    }
    if (g->type == CH_BAR && !g->horizontal && g->grouping && strchr("rlc", c->legend_pos))
      for (guint a = first, b = r->len; a + 1 < b; a++) { b--; Key t = g_array_index(r, Key, a); g_array_index(r, Key, a) = g_array_index(r, Key, b); g_array_index(r, Key, b) = t; }
  }
  static const char *const tn[] = {N_("Линейная"), N_("Экспоненциальная"), N_("Логарифмическая"), N_("Степенная"), N_("Полиномиальная"), N_("Линейный фильтр")};
  for (int gi = 0; gi < c->n_groups; gi++)
    for (int si = 0; si < c->groups[gi]->n_ser; si++) {
      ChSer *s = c->groups[gi]->ser[si];
      for (int t = 0; t < s->n_trends; t++) {
        Key k = {.tx = base, .line = TRUE, .autow = 1.5};
        if (!entry_visible(c, idx++, &k.tx)) continue;
        k.name = s->trends[t].name ? s->trends[t].name : ch_keep(d, g_strdup_printf("%s (%s)", _(tn[s->trends[t].type]), ser_name(d, s)));
        k.stroke = s->trends[t].sp.line;
        k.autoc = c->tx.color;
        g_array_append_val(r, k);
      }
    }
  return r;
}

static void draw_legend(ChDraw *d, ChRect *area) {
  OdChart *c = d->c;
  if (!c->has_legend || (c->n_groups && c->groups[0]->type == CH_MAP)) return;
  GArray *keys = legend_keys(d);
  if (!keys->len) { g_array_unref(keys); return; }
  ChTx tx = ch_tx_merge(c->tx, &c->legend_tx);
  double em = tx.size > 0 ? tx.size : 10, kw = em * .6, fh, mw = 0, total = 0;
  ch_text_size(d, "0", &tx, 0, NULL, &fh);
  for (guint i = 0; i < keys->len; i++) if (g_array_index(keys, Key, i).line) kw = em * 2.4;
  const ChLayout *m = &c->legend_layout;
  gboolean row = c->legend_pos == 't' || c->legend_pos == 'b', sized = m->set && m->w > .01 && m->h > .01;
  double gap = em * .35, pad = em * .4, sep = em * 1.1;
  double maxw = sized ? m->w * d->full.w : row ? area->w * .95 : d->full.w * .38;
  double *ws = g_new(double, keys->len);
  double tmax = MAX(maxw - kw - gap - 2 * pad, em * 2);
  for (guint i = 0; i < keys->len; i++) {
    Key *k = &g_array_index(keys, Key, i);
    ch_text_size(d, k->name, &k->tx, 0, &ws[i], NULL);
    ws[i] = MIN(ws[i], tmax);
    mw = MAX(mw, ws[i]);
    total += ws[i] + kw + gap + sep;
  }
  double cell = kw + gap + mw + sep, lh = fh * 1.12;
  int cols = 1;
  gboolean flow = FALSE;
  if (sized) row = maxw > cell * 1.9 && m->h * d->full.h < lh * keys->len;
  if (row) {
    if (total - sep <= maxw - 2 * pad + 1) { flow = TRUE; cols = keys->len; }
    else cols = CLAMP((int)((maxw - 2 * pad + sep) / cell), 1, (int)keys->len);
  }
  int rows = (keys->len + cols - 1) / cols;
  double bw = (flow ? total - sep : cols * cell - sep) + 2 * pad, bh = rows * lh + pad;
  double limit = row && !sized ? area->h * .4 : area->h;
  if (sized) { bw = MAX(bw, m->w * d->full.w); bh = MAX(bh, MIN(m->h * d->full.h, area->h)); limit = m->h * d->full.h + lh * .5; }
  int max_rows = MAX(1, (int)((limit - pad) / lh + .01));
  gboolean cut = rows > max_rows;
  if (cut) { rows = max_rows; bh = rows * lh + pad; }
  ChRect r = {0, 0, bw, bh};
  r.x = c->legend_pos == 'l' ? area->x : row ? d->full.x + (d->full.w - bw) / 2 : area->x + area->w - bw;
  r.y = c->legend_pos == 'b' ? area->y + area->h - bh : c->legend_pos == 't' || c->legend_pos == 'c' ? area->y : area->y + (area->h - bh) / 2;
  if (!row && sized) { r.x = area->x + area->w - bw; }
  if (m->set && !isnan(m->x)) r.x = m->x_edge ? d->full.x + m->x * d->full.w : r.x + m->x * d->full.w;
  if (m->set && !isnan(m->y)) r.y = m->y_edge ? d->full.y + m->y * d->full.h : r.y + m->y * d->full.h;
  r.x = CLAMP(r.x, d->full.x, MAX(d->full.x, d->full.x + d->full.w - r.w));
  r.y = CLAMP(r.y, d->full.y, MAX(d->full.y, d->full.y + d->full.h - r.h));
  if (!c->legend_overlay) {
    double g = em * .5;
    switch (c->legend_pos) {
      case 'l': area->x += bw + g; area->w -= bw + g; break;
      case 't': area->y += bh + g * .5; area->h -= bh + g * .5; break;
      case 'b': area->h -= bh + g * .5; break;
      default: area->w -= bw + g;
    }
  }
  draw_box(d, &c->legend_sp, NULL, NULL, r, 0);
  double x = r.x + pad + (sized && flow ? (bw - 2 * pad - total + sep) / 2 : 0), rowh = (r.h - pad) / rows;
  for (guint i = 0; i < keys->len; i++) {
    int ro = i / cols, co = i % cols;
    if (ro >= rows) break;
    Key *k = &g_array_index(keys, Key, i);
    double kx = flow ? x : r.x + pad + co * cell, cy = r.y + pad / 2 + rowh * (ro + .5);
    if (k->line || k->marker) {
      if (k->line) {
        cairo_new_path(d->cr);
        cairo_move_to(d->cr, kx, cy);
        cairo_line_to(d->cr, kx + kw, cy);
        ch_stroke(d, &k->stroke, &k->autoc, k->autow);
      }
      if (k->marker) {
        k->m.size = MIN(k->m.size, em * .8);
        ch_draw_marker(d, &k->m, &k->mautoc, kx + kw / 2, cy);
      }
    } else {
      double q = em * .6;
      ChRect b = {kx + (kw - q) / 2, cy - q / 2, q, q};
      cairo_new_path(d->cr);
      cairo_rectangle(d->cr, b.x, b.y, b.w, b.h);
      ch_fill_path(d, &k->fill, &k->autoc, b);
      if (k->stroke.type == CH_FILL_SOLID) ch_stroke(d, &k->stroke, NULL, 0);
      cairo_new_path(d->cr);
    }
    PangoLayout *l = ch_text(d, k->name, &k->tx, 0);
    pango_layout_set_width(l, (int)((MAX(ws[i], 1) + .5) * PANGO_SCALE));
    pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
    pango_layout_set_single_paragraph_mode(l, TRUE);
    double h;
    layout_size(l, NULL, &h);
    ch_show(d, l, &k->tx, kx + kw + gap, cy - h / 2);
    g_object_unref(l);
    x += ws[i] + kw + gap + sep;
  }
  g_free(ws);
  g_array_unref(keys);
}

static void draw_title(ChDraw *d, ChRect *area) {
  OdChart *c = d->c;
  const char *fallback = NULL;
  if (!c->title.has_text) {
    if (c->auto_title_deleted) return;
    int n = 0;
    const ChSer *one = NULL;
    for (int i = 0; i < c->n_groups; i++) for (int k = 0; k < c->groups[i]->n_ser; k++) { n++; one = c->groups[i]->ser[k]; }
    if (n == 1 && one->name && one->name->n) fallback = ser_name(d, one);
    else if (c->title.present) fallback = _("Название диаграммы");
    if (!fallback) return;
  }
  ChTx tx = c->tx;
  tx.size = c->tx.size > 0 ? c->tx.size * 1.2 : 18;
  tx.bold = TRUE;
  tx = ch_tx_merge(tx, &c->title.tx);
  PangoLayout *l = title_layout(d, &c->title, fallback, &tx, d->full.w * .92);
  if (!l) return;
  double w, h;
  layout_size(l, &w, &h);
  double x = d->full.x + (d->full.w - w) / 2, y = area->y;
  const ChLayout *m = &c->title.layout;
  if (m->set && !isnan(m->x)) x = m->x_edge ? d->full.x + m->x * d->full.w : x + m->x * d->full.w;
  if (m->set && !isnan(m->y)) y = m->y_edge ? d->full.y + m->y * d->full.h : y + m->y * d->full.h;
  x = CLAMP(x, d->full.x, MAX(d->full.x, d->full.x + d->full.w - w));
  y = CLAMP(y, d->full.y, MAX(d->full.y, d->full.y + d->full.h - h));
  draw_box(d, &c->title.sp, NULL, NULL, (ChRect){x - 4, y - 2, w + 8, h + 4}, 0);
  if (tx.has_rot && tx.rot != 0) {
    cairo_save(d->cr);
    cairo_translate(d->cr, x + w / 2, y + h / 2);
    cairo_rotate(d->cr, tx.rot * G_PI / 180);
    ch_show(d, l, &tx, -w / 2, -h / 2);
    cairo_restore(d->cr);
  } else ch_show(d, l, &tx, x, y);
  g_object_unref(l);
  if (!c->title.overlay) {
    double used = h + MIN(tx.size * .45, d->full.h * .04);
    area->y += used;
    area->h -= used;
  }
}

static void draw_labels(ChDraw *d) {
  for (guint i = 0; i < d->labels->len; i++) {
    ChLabel *b = &g_array_index(d->labels, ChLabel, i);
    PangoLayout *l = rich_layout(d, &b->rich, &b->tx, 0);
    double w, h;
    layout_size(l, &w, &h);
    double maxw = b->maxw > 0 ? b->maxw : d->full.w * .4;
    if (w > maxw) { set_width(l, MAX(maxw, b->tx.size * 2)); layout_size(l, &w, &h); }
    double r = b->tx.has_rot ? b->tx.rot * G_PI / 180 : 0;
    double bw = fabs(w * cos(r)) + fabs(h * sin(r)), bh = fabs(w * sin(r)) + fabs(h * cos(r));
    double x = b->x + b->ax * bw + b->dx, y = b->y + b->ay * bh + b->dy;
    x = CLAMP(x, d->full.x, MAX(d->full.x, d->full.x + d->full.w - bw));
    y = CLAMP(y, d->full.y, MAX(d->full.y, d->full.y + d->full.h - bh));
    if (b->leader && hypot(b->dx, b->dy) > b->tx.size) {
      GdkRGBA g = ch_line_gray(d->c);
      ChLine none = {0};
      cairo_new_path(d->cr);
      cairo_move_to(d->cr, b->lx, b->ly);
      cairo_line_to(d->cr, CLAMP(b->lx, x, x + bw), CLAMP(b->ly, y, y + bh));
      ch_stroke(d, &none, &g, .75);
    }
    draw_box(d, &b->sp, NULL, NULL, (ChRect){x - 2, y - .5, bw + 4, bh + 1}, 0);
    cairo_save(d->cr);
    cairo_translate(d->cr, x + bw / 2, y + bh / 2);
    cairo_rotate(d->cr, r);
    ch_show(d, l, &b->tx, -w / 2, -h / 2);
    cairo_restore(d->cr);
    g_object_unref(l);
  }
}

static int z_order(const ChGroup *g) { return g->type == CH_AREA ? 0 : g->type == CH_BAR ? 1 : g->type == CH_LINE ? 2 : 3; }

void od_chart_render(OdChart *c, cairo_t *cr, double x, double y, double w, double h) {
  if (!c || !(w > 2) || !(h > 2)) return;
  cairo_save(cr);
  cairo_new_path(cr);
  cairo_rectangle(cr, x - .5, y - .5, w + 1, h + 1);
  cairo_clip(cr);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  ChDraw dd = {.cr = cr, .c = c, .full = {x, y, w, h}}, *d = &dd;
  d->tmp = g_ptr_array_new_with_free_func(g_free);
  d->labels = g_array_new(FALSE, TRUE, sizeof(ChLabel));
  d->pc = pango_cairo_create_context(cr);
  cairo_font_options_t *fo = cairo_font_options_create();
  cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
  pango_cairo_context_set_font_options(d->pc, fo);
  cairo_font_options_destroy(fo);
  pango_context_set_round_glyph_positions(d->pc, FALSE);

  double half = .5;
  draw_box(d, &c->sp, c->has_def_bg ? &c->def_bg : NULL, c->has_def_border ? &c->def_border : NULL,
           (ChRect){x + half, y + half, w - 2 * half, h - 2 * half}, c->rounded ? MIN(10, MIN(w, h) / 6) : 0);
  double pad = CLAMP(MIN(w, h) * .03, 2, 8);
  ChRect area = {x + pad, y + pad, w - 2 * pad, h - 2 * pad};
  draw_title(d, &area);
  if (c->note) {
    ChTx tx = c->tx;
    tx.size = tx.size > 0 ? tx.size : 11;
    tx.color = ch_line_gray(c);
    PangoLayout *l = ch_text(d, c->note, &tx, area.w);
    pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
    double tw, th;
    layout_size(l, &tw, &th);
    ch_show(d, l, &tx, area.x + (area.w - tw) / 2, area.y + (area.h - th) / 2);
    g_object_unref(l);
    goto done;
  }
  draw_legend(d, &area);
  if (area.w < 8 || area.h < 8 || !c->n_groups) goto done;

  GPtrArray *pies = g_ptr_array_new(), *radars = g_ptr_array_new(), *xy = g_ptr_array_new();
  for (int i = 0; i < c->n_groups; i++) {
    ChGroup *g = c->groups[i];
    g_ptr_array_add(g->type == CH_PIE || g->type == CH_DOUGHNUT ? pies : g->type == CH_RADAR ? radars : xy, g);
  }
  const ChLayout *m = &c->plot_layout;
  if (c->groups[0]->type >= CH_TREEMAP) {
    d->plot = area;
    draw_box(d, &c->plot_sp, NULL, NULL, area, 0);
    if (c->groups[0]->type == CH_MAP) ch_draw_map(d, c->groups[0], area);
    else ch_draw_tree(d, c->groups[0], area);
    g_ptr_array_set_size(xy, 0);
  }
  if (pies->len || radars->len) {
    ChRect r = area;
    if (m->set && !isnan(m->x) && !isnan(m->y) && m->w > .01 && m->h > .01)
      r = (ChRect){x + m->x * w, y + m->y * h, m->w * w, m->h * h};
    d->plot = r;
    draw_box(d, &c->plot_sp, NULL, NULL, r, 0);
    for (guint i = 0; i < pies->len; i++) ch_draw_pie(d, pies->pdata[i], r);
    if (radars->len) {
      ChGroup *g = radars->pdata[0];
      axis_data(d, g->x);
      axis_data(d, g->y);
      g->y->horiz = FALSE;
      d->plot = (ChRect){r.x, r.y, r.w, r.h / 2};
      place_axes(d);
      axis_measure(d, g->y);
      ch_draw_radar(d, (ChGroup **)radars->pdata, radars->len, r);
      d->plot = r;
    }
  }
  if (xy->len) {
    GPtrArray *axes = used_axes(c);
    layout_plot(d, axes, area);
    draw_box(d, &c->plot_sp, NULL, NULL, d->plot, 0);
    for (int pass = 0; pass < 2; pass++) for (guint i = 0; i < axes->len; i++) draw_grid(d, axes->pdata[i], !pass);
    for (int z = 0; z < 4; z++)
      for (guint i = 0; i < xy->len; i++) if (z_order(xy->pdata[i]) == z) ch_draw_group(d, xy->pdata[i]);
    for (guint i = 0; i < axes->len; i++) draw_axis(d, axes->pdata[i]);
    g_ptr_array_unref(axes);
  }
  draw_labels(d);
  g_ptr_array_unref(pies);
  g_ptr_array_unref(radars);
  g_ptr_array_unref(xy);
done:
  g_object_unref(d->pc);
  g_array_unref(d->labels);
  g_ptr_array_unref(d->tmp);
  cairo_restore(cr);
}
