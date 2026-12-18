#include "word.h"
#include "textprint.h"
#include <string.h>

#define PT .75
#define FINE (96 / 300.0)

int wpr_begin(OdDoc *od, OdPrintJob *job, GError **error) {
  WDoc *d = od->priv;
  wv_all(d);
  if (!d->pages->len) g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("В документе нет страниц"));
  return d->pages->len;
}

void wpr_size(OdDoc *od, OdPrintJob *job, int page, double *w, double *h) {
  WDoc *d = od->priv;
  WPage *p = d->pages->pdata[CLAMP(page, 0, (int)d->pages->len - 1)];
  *w = p->w * PT;
  *h = p->h * PT;
}

void wpr_page(OdDoc *od, OdPrintJob *job, int page, cairo_t *cr) {
  WDoc *d = od->priv;
  if (page < 0 || page >= (int)d->pages->len) return;
  wf_trim(d);
  cairo_save(cr);
  cairo_scale(cr, PT, PT);
  wv_paint_page(d, cr, page, FINE);
  cairo_restore(cr);
}

void wpr_end(OdDoc *od, OdPrintJob *job) {
  WDoc *d = od->priv;
  if (d->imgs) g_hash_table_remove_all(d->imgs);
  if (d->view) gtk_widget_queue_draw(d->view);
}

void wpr_links(WFlow *f, cairo_t *cr, int line, int l, double x, double y, double h) {
  if (!tpr_links_wanted(cr)) return;
  GtkTextIter it, e;
  gtk_text_buffer_get_iter_at_line(f->b, &it, line);
  e = it;
  if (!gtk_text_iter_ends_line(&e)) gtk_text_iter_forward_to_line_end(&e);
  int base = gtk_text_iter_get_offset(&it);
  while (gtk_text_iter_compare(&it, &e) < 0) {
    GtkTextIter n = it;
    if (!gtk_text_iter_forward_to_tag_toggle(&n, NULL) || gtk_text_iter_compare(&n, &e) > 0) n = e;
    const char *url = NULL;
    GSList *tags = gtk_text_iter_get_tags(&it);
    for (GSList *t = tags; t; t = t->next) { WTag *w = wt_info(t->data); if (w && w->kind == WK_LINK) url = w->s; }
    g_slist_free(tags);
    double x0, x1;
    gboolean obj;
    if (url && wf_range_box(f, line, l, gtk_text_iter_get_offset(&it) - base, gtk_text_iter_get_offset(&n) - base, &x0, &x1, &obj)) tpr_link(cr, x + x0, y, x1 - x0, h, url);
    it = n;
  }
}

const char *wpr_draft_ext(OdDoc *od) {
  WDoc *d = od->priv;
  return d->src && !od->save_ext ? NULL : "docx";
}

gboolean wpr_draft(OdDoc *od, const char *path, GError **error) {
  WDoc *d = od->priv;
  int view = d->rev_view;
  gboolean was = od->modified;
  wr_show(d, WR_VIEW_ALL);
  gboolean ok = wdocx_draft(d, path, error);
  if (view) wr_show(d, view);
  od->modified = was;
  return ok;
}
