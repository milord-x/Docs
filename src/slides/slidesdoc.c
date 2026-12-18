#include "platform/platform.h"
#include "slides.h"
#include "templates.h"
#include "find.h"
#include "handout.h"
#include "spelling.h"
#include "presenter.h"
#include "pptx.h"
#include "fx.h"
#include "scene.h"
#include "ui.h"
#include "util.h"
#include "i18n.h"
#include "crypt/crypt.h"
#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct {
  Sl sl;
  char *src_path;
  int src_fd;
} SlDoc;

void sl_view_flush(Sl *sl);

static int op_get_page(OdDoc *doc) { return ((SlDoc *)doc->priv)->sl.cur; }
static int op_get_n_pages(OdDoc *doc) { return ((SlDoc *)doc->priv)->sl.pres->slides->len; }
static void op_goto_page(OdDoc *doc, int page) { sl_view_goto(&((SlDoc *)doc->priv)->sl, page, TRUE); }
static void op_set_sidebar(OdDoc *doc, gboolean shown) { sl_view_set_sidebar(&((SlDoc *)doc->priv)->sl, shown); }
static void op_set_fullscreen(OdDoc *doc, gboolean fs) { sl_view_set_presenting(&((SlDoc *)doc->priv)->sl, fs); }
Sl *sl_of(OdDoc *doc) { return &((SlDoc *)doc->priv)->sl; }

static gboolean op_key_press(OdDoc *doc, GdkEventKey *e) { return sl_view_key(&((SlDoc *)doc->priv)->sl, e); }

static void op_set_editing(OdDoc *doc, gboolean editing) {
  SlDoc *d = doc->priv;
  if (editing && d->sl.show) sl_presenter_quit(&d->sl);
  sl_editor_set_editing(&d->sl, editing);
  sl_view_flush(&d->sl);
  sl_view_changed(&d->sl);
}

static gboolean writable(const char *path) {
  static const char *const exts[] = {"pptx", "pptm", "ppsx", "ppsm", "potx", "potm"};
  char *ext = od_ext(path);
  gboolean ok = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(exts); i++) ok |= !strcmp(ext, exts[i]);
  g_free(ext);
  return ok;
}

static gboolean op_save(OdDoc *doc, const char *path, GError **error) {
  SlDoc *d = doc->priv;
  Sl *sl = &d->sl;
  sl_editor_commit_text(sl);
  if (!writable(path) || sl->pres->format != SL_FORMAT_PPTX) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Сохранять можно только в формате .pptx"));
    return FALSE;
  }
  char *held = sl_pic_cut_hold(sl);
  gboolean ok = sl_pptx_write(sl->pres, d->src_path, path, error);
  sl_pic_cut_release(sl, held);
  if (!ok) return FALSE;
  doc->kind = _("Презентация PowerPoint");
  doc->modified = FALSE;
  sl_ai_saved(sl);
  sl_view_changed(sl);
  return TRUE;
}

static const char *op_draft_ext(OdDoc *doc) { return doc->path && writable(doc->path) ? NULL : "pptx"; }

static gboolean op_draft(OdDoc *doc, const char *path, GError **error) {
  SlDoc *d = doc->priv;
  Sl *sl = &d->sl;
  if (sl->pres->format != SL_FORMAT_PPTX) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Сохранять можно только в формате .pptx"));
    return FALSE;
  }
  SlSlide *typed = sl_editor_typed_slide(sl);
  gpointer *slot = typed ? &sl->pres->slides->pdata[sl->cur] : NULL, was = slot ? *slot : NULL;
  if (slot) *slot = typed;
  char *held = sl_pic_cut_hold(sl);
  gboolean ok = sl_pptx_write(sl->pres, d->src_path, path, error);
  sl_pic_cut_release(sl, held);
  if (slot) { *slot = was; sl_slide_unref(typed); }
  return ok;
}

static void op_free(OdDoc *doc) {
  g_idle_remove_by_data(doc);
  SlDoc *d = doc->priv;
  sl_ai_free(&d->sl);
  sl_clip_closed(&d->sl);
  sl_editor_free(&d->sl);
  sl_find_free(&d->sl);
  sl_spell_free(&d->sl);
  sl_view_free(&d->sl);
  sl_pres_free(d->sl.pres);
  g_free(d->sl.find_text);
  g_free(d->src_path);
  if (d->src_fd >= 0) od_mem_close(d->src_fd);
  g_free(d);
}

static void op_set_inset(OdDoc *doc, int end) {
  Sl *sl = doc->priv;
  if (sl->inset == end) return;
  sl_editor_commit_text(sl);
  sl->inset = end;
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(sl->notes_view), 16 + end);
  gtk_widget_queue_draw(sl->canvas);
}

static const OdDocOps slides_ops = {
  .set_inset = op_set_inset,
  .get_page = op_get_page,
  .get_n_pages = op_get_n_pages,
  .goto_page = op_goto_page,
  .set_editing = op_set_editing,
  .save = op_save,
  .find = sl_find,
  .find_count = sl_find_count,
  .replace = sl_replace,
  .draft_ext = op_draft_ext,
  .draft = op_draft,
  .print_choices = sl_print_choices,
  .print_begin = sl_print_begin,
  .print_size = sl_print_size,
  .print_page = sl_print_page,
  .print_end = sl_print_end,
  .set_sidebar = op_set_sidebar,
  .set_fullscreen = op_set_fullscreen,
  .key_press = op_key_press,
  .free = op_free,
};

gboolean od_slides_drop(OdDoc *doc, const char *path, GtkWidget *from, int x, int y) {
  if (!doc || doc->ops != &slides_ops || !doc->editing || !gdk_pixbuf_get_file_info(path, NULL, NULL)) return FALSE;
  Sl *sl = sl_of(doc);
  int cx, cy;
  if (!gtk_widget_translate_coordinates(from, sl->canvas, x, y, &cx, &cy) || cx < 0 || cy < 0 ||
      cx > gtk_widget_get_allocated_width(sl->canvas) || cy > gtk_widget_get_allocated_height(sl->canvas)) return FALSE;
  if (!sl_editor_drop_file(sl, path, cx, cy)) return FALSE;
  gtk_widget_grab_focus(sl->canvas);
  return TRUE;
}

static gboolean debug_hooks(gpointer data) {
  OdDoc *doc = data;
  SlDoc *d = doc->priv;
  const char *v;
  if (d->sl.pres->notice) od_toast(d->sl.root, d->sl.pres->notice);
  if ((v = g_getenv("OD_SLIDES_GOTO"))) sl_view_goto(&d->sl, atoi(v) - 1, FALSE);
  if (g_getenv("OD_SLIDES_NOTES")) sl_notes_reveal(&d->sl);
  if ((v = g_getenv("OD_SLIDES_TEMPLATES")))
    for (int i = 0; i < sl_template_count() * 2; i++) {
      char *base = g_strdup_printf("%s/%d-%s", v, i / 2, i % 2 ? "4x3" : "16x9"), *p = g_strconcat(base, ".pptx", NULL);
      SlPres *t = sl_template_write(i / 2, i % 2 ? 720 : 960, p, NULL) ? sl_pptx_read(p, NULL) : NULL;
      for (guint k = 0; t && k < t->slides->len; k++) {
        SlRenderOpts o = {.slide_number = k + 1};
        cairo_surface_t *surf = sl_render_surface(t, t->slides->pdata[k], i % 2 ? 480 : 640, &o);
        char *name = g_strdup_printf("%s-%u.png", base, k + 1);
        cairo_surface_write_to_png(surf, name);
        g_free(name);
        cairo_surface_destroy(surf);
      }
      if (t) sl_pres_free(t);
      g_free(p);
      g_free(base);
    }
  if (g_getenv("OD_SLIDES_DUMP"))
    for (guint i = 0; i < d->sl.pres->slides->len; i++) {
      SlSlide *s = d->sl.pres->slides->pdata[i];
      g_printerr("slide %u part=%s shapes=%d layer=%d\n", i + 1, s->part, s->n_shapes, s->layer ? s->layer->n_shapes : -1);
      for (int k = 0; k < s->n_shapes; k++) {
        SlShape *sh = s->shapes[k];
        char *t = sh->text ? sl_text_plain(sh->text) : NULL;
        g_printerr("  [%d] kind=%d ph=%d %.1f,%.1f %.1fx%.1f prst=%s fill=%d text=%s\n", k, sh->kind, sh->ph, sh->x, sh->y,
                   sh->w, sh->h, sh->prst, sh->fill.type, t ? t : "");
        g_free(t);
      }
    }
  if ((v = g_getenv("OD_SLIDES_PNG"))) {
    gboolean all = strchr(v, '%') != NULL;
    for (guint i = all ? 0 : d->sl.cur; i < (all ? d->sl.pres->slides->len : (guint)d->sl.cur + 1); i++) {
      SlRenderOpts o = {.slide_number = i + 1};
      cairo_surface_t *surf = sl_render_surface(d->sl.pres, d->sl.pres->slides->pdata[i], all ? 800 : 1280, &o);
      char *name = all ? g_strdup_printf(v, i + 1) : g_strdup(v);
      cairo_surface_write_to_png(surf, name);
      g_free(name);
      cairo_surface_destroy(surf);
    }
  }
  if ((v = g_getenv("OD_SLIDES_TRANS")))
    for (guint i = 1; i < d->sl.pres->slides->len; i++) {
      SlSlide *a = d->sl.pres->slides->pdata[i - 1], *b = d->sl.pres->slides->pdata[i];
      SlRenderOpts o = {0};
      cairo_surface_t *sa = sl_render_surface(d->sl.pres, a, 400, &o), *sb = sl_render_surface(d->sl.pres, b, 400, &o);
      int h = cairo_image_surface_get_height(sa);
      cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1600, h);
      cairo_t *cr = cairo_create(out);
      for (int k = 0; k < 4; k++) sl_transition_draw(cr, &b->trans, sa, sb, k * 400, 0, 400, h, (k + 1) / 5.0);
      cairo_destroy(cr);
      char *name = g_strdup_printf(v, i + 1);
      cairo_surface_write_to_png(out, name);
      g_free(name);
      cairo_surface_destroy(out);
      cairo_surface_destroy(sa);
      cairo_surface_destroy(sb);
    }
  if ((v = g_getenv("OD_SLIDES_ANIM")))
    for (guint i = 0; i < d->sl.pres->slides->len; i++) {
      enum { COLS = 7, PW = 320 };
      SlScene *sc = sl_scene_new(d->sl.pres, d->sl.pres->slides->pdata[i], i + 1, PW, (int)round(PW * d->sl.pres->height / d->sl.pres->width));
      GPtrArray *steps = g_ptr_array_new();
      GArray *seq = g_array_new(FALSE, FALSE, sizeof(int)), *runs = g_array_new(FALSE, FALSE, sizeof(SlRun2));
      for (guint k = 0; k < sc->tl->steps->len; k++) { int q = 0; g_ptr_array_add(steps, sc->tl->steps->pdata[k]); g_array_append_val(seq, q); }
      for (guint k = 0; k < sc->tl->seqs->len; k++)
        for (const SlTn *c = ((SlTn *)sc->tl->seqs->pdata[k])->first; c; c = c->next) { int q = k + 1; g_ptr_array_add(steps, (gpointer)c); g_array_append_val(seq, q); }
      g_printerr("slide %u: %u frags, %u steps, %u interactive\n", i + 1, sc->tl->frags->len, sc->tl->steps->len, sc->tl->seqs->len);
      int rows = MIN((int)steps->len, 60);
      if (rows) {
        cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, COLS * (PW + 4), rows * (sc->H + 4));
        cairo_t *cr = cairo_create(out);
        double now = 0;
        for (int r = 0; r < rows; r++) {
          const SlTn *st = steps->pdata[r];
          SlRun2 run = {st, now, g_array_index(seq, int, r)};
          double end = sl_step_end(st);
          if (end <= 0 || sl_step_forever(st)) end = MAX(end, 2);
          g_array_append_val(runs, run);
          g_printerr("  step %d: %.2f s%s%s\n", r + 1, sl_step_end(st), sl_step_forever(st) ? " forever" : "", st->at_begin ? " by itself" : "");
          for (int c = 0; c < COLS; c++) {
            cairo_rectangle_int_t dirty;
            sl_scene_update(sc, (SlRun2 *)runs->data, runs->len, now + end * c / (COLS - 1) + (c == COLS - 1 ? 1e-6 : 0), &dirty);
            cairo_set_source_surface(cr, sc->stage, c * (PW + 4), r * (sc->H + 4));
            cairo_paint(cr);
          }
          now += end + .01;
        }
        cairo_destroy(cr);
        char *name = g_strdup_printf(v, i + 1);
        cairo_surface_write_to_png(out, name);
        g_free(name);
        cairo_surface_destroy(out);
      }
      g_ptr_array_unref(steps);
      g_array_unref(seq);
      g_array_unref(runs);
      sl_scene_free(sc);
    }
  void sl_editor_debug(Sl *sl);
  sl_editor_debug(&d->sl);
  return G_SOURCE_REMOVE;
}

OdDoc *od_slides_open(const char *path, GError **error) {
  if (od_safe_refuse(path, error)) return NULL;
  char *ext = od_ext(path);
  SlPres *pres = NULL;
  char *src = g_strdup(path);
  const char *kind = _("Презентация PowerPoint");
  const char *save_ext = NULL;
  if (!strcmp(ext, "odp") || !strcmp(ext, "otp") || !strcmp(ext, "fodp")) {
    pres = sl_odp_read(path, error);
    kind = _("Презентация OpenDocument");
  } else if (!strcmp(ext, "ppt") || !strcmp(ext, "pps") || !strcmp(ext, "pot")) {
    kind = _("Презентация PowerPoint 97–2003");
    if (od_soffice()) {
      GError *e = NULL;
      char *conv = od_convert(path, "pptx", &e);
      if (conv) {
        pres = sl_pptx_read(conv, NULL);
        if (pres) {
          g_free(src);
          src = conv;
          save_ext = "pptx";
        } else g_free(conv);
      }
      g_clear_error(&e);
    }
    if (!pres) pres = sl_ppt_read(path, error);
  } else pres = sl_pptx_read(path, error);
  g_free(ext);
  if (!pres) {
    g_free(src);
    return NULL;
  }
  if (!pres->slides->len) {
    if (pres->format == SL_FORMAT_PPTX) g_ptr_array_add(pres->slides, sl_pptx_new_slide(pres, NULL));
    else g_ptr_array_add(pres->slides, sl_slide_new());
  }
  guint caps = OD_CAP_PAGES | OD_CAP_FIND | OD_CAP_SIDEBAR;
  if (pres->format == SL_FORMAT_PPTX) caps |= OD_CAP_EDIT;
  OdDoc *doc = od_doc_new(&slides_ops, path, kind, caps);
  doc->save_ext = save_ext;
  SlDoc *d = g_new0(SlDoc, 1);
  d->src_fd = od_mem_hold(od_plain_path(src));
  if (d->src_fd >= 0) {
    g_free(src);
    src = od_mem_path(d->src_fd);
  }
  d->src_path = src;
  doc->priv = d;
  Sl *sl = &d->sl;
  sl->doc = doc;
  sl->pres = pres;
  sl->src_path = d->src_path;
  sl->sel = sl->crop = -1;
  sl->edit_shape = -1;
  sl->cell_r = sl->cell_c = sl->edit_r = sl->edit_c = -1;
  sl_view_build(sl);
  doc->view = g_object_ref_sink(sl->root);
  doc->ai = sl_ai_ops((caps & OD_CAP_EDIT) != 0);
  if (caps & OD_CAP_EDIT) doc->edit_bar = g_object_ref_sink(sl_editor_bar(sl));
  g_idle_add(debug_hooks, doc);
  return doc;
}
