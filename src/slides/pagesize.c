#include "model.h"
#include "i18n.h"
#include <math.h>

static const SlSizePreset presets[] = {
  {"16:9", N_("Широкоэкранный 16:9"), 960, 540, NULL},
  {"4:3", N_("Стандартный 4:3"), 720, 540, "screen4x3"},
  {"16:10", N_("Экран 16:10"), 720, 450, "screen16x10"},
  {"A4", N_("Лист A4"), 780, 540, "A4"},
};

const SlSizePreset *sl_size_presets(int *n) {
  *n = G_N_ELEMENTS(presets);
  return presets;
}

const SlSizePreset *sl_size_preset_of(double w, double h) {
  if (w <= 0 || h <= 0) return NULL;
  double r = MAX(w, h) / MIN(w, h);
  for (guint i = 0; i < G_N_ELEMENTS(presets); i++)
    if (fabs(r - presets[i].w / presets[i].h) < 0.004) return &presets[i];
  return NULL;
}

char *sl_size_words(double w, double h) {
  const SlSizePreset *p = sl_size_preset_of(w, h);
  return g_strdup_printf("%s%s%s, %.2f × %.2f cm (%.0f × %.0f pt)", p ? p->id : "custom", fabs(w - h) < 0.5 ? "" : ", ",
                         fabs(w - h) < 0.5 ? "" : w > h ? "landscape" : "portrait", w / 72 * 2.54, h / 72 * 2.54, w, h);
}

void sl_resize_params(double ow, double oh, double nw, double nh, gboolean scale, double *k, double *dx, double *dy) {
  if (!scale || ow <= 0 || oh <= 0) { *k = 1; *dx = *dy = 0; return; }
  *k = MIN(nw / ow, nh / oh);
  *dx = (nw - ow * *k) / 2;
  *dy = (nh - oh * *k) / 2;
}

static double fsize(double v, double k) { return MAX(round(v * k * 100) / 100, 1); }

static void text_rescale(SlText *t, double k) {
  if (!t || fabs(k - 1) < 1e-6) return;
  for (int i = 0; i < t->n_paras; i++) {
    SlPara *p = &t->paras[i];
    if (p->end_size > 0) p->end_size = fsize(p->end_size, k);
    for (int r = 0; r < p->n_runs; r++) {
      p->runs[r].size = fsize(p->runs[r].size, k);
      p->runs[r].dirty |= SL_RUN_SIZE;
    }
  }
}

static void fonts_rescale(SlShape *sh, double k) {
  if (fabs(k - 1) < 1e-6 || sh->locked) return;
  if (sh->text) {
    text_rescale(sh->text, k);
    sh->dirty |= SL_DIRTY_TEXT;
  }
  if (sh->table) {
    for (int i = 0; i < sh->table->rows * sh->table->cols; i++) {
      SlCell *c = &sh->table->cells[i];
      if (c->merged || !c->text) continue;
      text_rescale(c->text, k);
      c->dirty |= SL_DIRTY_TEXT;
    }
    sh->dirty |= SL_DIRTY_TABLE;
  }
  for (int i = 0; i < sh->n_children; i++) fonts_rescale(sh->children[i], k);
}

void sl_shape_rescale(SlShape *sh, double k, double dx, double dy) {
  sh->x = sh->x * k + dx;
  sh->y = sh->y * k + dy;
  sh->w *= k;
  sh->h *= k;
  sh->dirty |= SL_DIRTY_XFRM;
  if (sh->table && fabs(k - 1) > 1e-6) {
    for (int i = 0; i < sh->table->cols; i++) sh->table->col_w[i] *= k;
    for (int i = 0; i < sh->table->rows; i++) sh->table->row_h[i] *= k;
    sh->dirty |= SL_DIRTY_TABLE;
  }
  fonts_rescale(sh, k);
}

SlLayer *sl_layer_rescaled(const SlLayer *l, double k, double dx, double dy) {
  SlLayer *n = sl_layer_new();
  sl_fill_clear(&n->bg);
  sl_fill_copy(&n->bg, &l->bg);
  n->part = g_strdup(l->part);
  n->name = g_strdup(l->name);
  for (int i = 0; i < l->n_shapes; i++) {
    SlShape *sh = sl_shape_copy(l->shapes[i]);
    sl_shape_rescale(sh, k, dx, dy);
    sl_layer_add(n, sh);
  }
  return n;
}

void sl_slide_rescale(SlSlide *s, double k, double dx, double dy, GHashTable *layers) {
  for (int i = 0; i < s->n_shapes; i++) sl_shape_rescale(s->shapes[i], k, dx, dy);
  if (s->layer) {
    SlLayer *n = g_hash_table_lookup(layers, s->layer);
    if (!n) {
      n = sl_layer_rescaled(s->layer, k, dx, dy);
      g_hash_table_insert(layers, sl_layer_ref(s->layer), n);
    }
    sl_layer_unref(s->layer);
    s->layer = sl_layer_ref(n);
  }
  s->dirty = TRUE;
  sl_slide_touch(s);
}

GHashTable *sl_layer_map_new(void) { return g_hash_table_new_full(NULL, NULL, (GDestroyNotify)sl_layer_unref, (GDestroyNotify)sl_layer_unref); }

void sl_pres_resized(SlPres *p, double nw, double nh, double k, double dx, double dy) {
  p->width = nw;
  p->height = nh;
  p->xf_k *= k;
  p->xf_dx = p->xf_dx * k + dx;
  p->xf_dy = p->xf_dy * k + dy;
}
