#include "slides.h"
#include "find.h"
#include "spelling.h"
#include "spell.h"
#include "ui.h"
#include "i18n.h"
#include <math.h>
#include <string.h>

#define MAX_WORDS 400
#define WAIT_MS 180

typedef struct { const SlText *text; int shape, para, from, len; SlRect r; gboolean again; } Bad;

struct SlSpell {
  guint stamp, age;
  GArray *bad;
  guint timer;
};

typedef struct { Sl *sl; GArray *out; const SlTextAt *at; int shape, para; } Scan;

static void found(int from, int to, gpointer data) {
  Scan *c = data;
  if (c->out->len >= MAX_WORDS) return;
  GArray *r = g_array_new(FALSE, FALSE, sizeof(SlRect));
  sl_text_rects(c->sl->pres, c->at->top, c->at->text, c->para, from, to - from, r);
  for (guint i = 0; i < r->len; i++) {
    Bad b = {c->at->text, c->shape, c->para, from, to - from, g_array_index(r, SlRect, i), i > 0};
    g_array_append_val(c->out, b);
  }
  g_array_unref(r);
}

static gboolean look(gpointer data) {
  Sl *sl = data;
  SlSpell *p = sl->spell;
  p->timer = 0;
  SlSlide *s = sl_cur_slide(sl);
  if (!s || sl->show || !sl->doc->editing) return G_SOURCE_REMOVE;
  g_array_set_size(p->bad, 0);
  p->stamp = s->stamp;
  p->age = od_spell_age();
  GArray *texts = sl_slide_texts(s);
  for (guint i = 0; i < texts->len; i++) {
    const SlTextAt *t = &g_array_index(texts, SlTextAt, i);
    if ((t->top->locked || t->owner->locked) && !t->top->smart) continue;
    for (int k = 0; k < t->text->n_paras; k++) {
      Scan c = {sl, p->bad, t, (int)i, k};
      char *str = sl_para_plain(&t->text->paras[k]);
      od_spell_each(str, -1, found, &c);
      g_free(str);
    }
  }
  g_array_unref(texts);
  if (p->bad->len) sl_view_redraw(sl);
  return G_SOURCE_REMOVE;
}

static gboolean fresh(Sl *sl) {
  SlSlide *s = sl_cur_slide(sl);
  if (!s || !od_spell_on()) return FALSE;
  if (!sl->spell) { sl->spell = g_new0(SlSpell, 1); sl->spell->bad = g_array_new(FALSE, FALSE, sizeof(Bad)); }
  SlSpell *p = sl->spell;
  if (p->stamp == s->stamp && p->age == od_spell_age()) return TRUE;
  if (p->timer) g_source_remove(p->timer);
  p->timer = g_timeout_add(WAIT_MS, look, sl);
  return FALSE;
}

void sl_spell_draw(Sl *sl, cairo_t *cr, double ox, double oy, double sc) {
  if (!fresh(sl)) return;
  const SlText *typed = sl_editor_hidden_text(sl);
  for (guint i = 0; i < sl->spell->bad->len; i++) {
    const Bad *b = &g_array_index(sl->spell->bad, Bad, i);
    if (b->text != typed) od_spell_wave(cr, ox + b->r.x * sc, oy + b->r.base * sc, b->r.w * sc, 1);
  }
}

typedef struct { Sl *sl; int slide, shape, para, from, len; } Where;

static void pick_on_slide(const char *word, gpointer data) {
  Where *w = data;
  if (!word) { sl_view_redraw(w->sl); return; }
  if (w->slide == w->sl->cur) sl_replace_word(w->sl, w->slide, w->shape, w->para, w->from, w->len, word);
}

void sl_spell_menu_at(Sl *sl, GtkWidget *popover, double x, double y) {
  if (!fresh(sl)) return;
  for (guint i = 0; i < sl->spell->bad->len; i++) {
    const Bad *b = &g_array_index(sl->spell->bad, Bad, i);
    if (x < b->r.x || y < b->r.y || x > b->r.x + b->r.w || y > b->r.y + b->r.h) continue;
    if (b->para >= b->text->n_paras) return;
    char *str = sl_para_plain(&b->text->paras[b->para]), *word = g_strndup(str + b->from, b->len);
    Where *w = g_new(Where, 1);
    *w = (Where){sl, sl->cur, b->shape, b->para, b->from, b->len};
    od_spell_menu(popover, word, pick_on_slide, w, g_free);
    g_free(str);
    g_free(word);
    return;
  }
}

void sl_spell_free(Sl *sl) {
  if (!sl->spell) return;
  if (sl->spell->timer) g_source_remove(sl->spell->timer);
  g_array_unref(sl->spell->bad);
  g_clear_pointer(&sl->spell, g_free);
}

typedef struct { GtkTextView *v; cairo_t *cr; GtkTextIter line; int caret; int at, from, to; } Ln;

static void iter_at(const GtkTextIter *line, int byte, GtkTextIter *out) {
  *out = *line;
  gtk_text_iter_set_line_index(out, MIN(byte, gtk_text_iter_get_bytes_in_line(line)));
}

static void wave_in_view(int from, int to, gpointer data) {
  Ln *l = data;
  if (l->caret == to) return;
  GtkTextIter a, z;
  iter_at(&l->line, from, &a);
  iter_at(&l->line, to, &z);
  while (gtk_text_iter_compare(&a, &z) < 0) {
    GtkTextIter e = a;
    if (!gtk_text_view_forward_display_line(l->v, &e) || gtk_text_iter_compare(&e, &z) > 0) e = z;
    if (gtk_text_iter_compare(&e, &a) <= 0) break;
    GtkTextIter last = e;
    gtk_text_iter_backward_char(&last);
    GdkRectangle r, q;
    gtk_text_view_get_iter_location(l->v, &a, &r);
    gtk_text_view_get_iter_location(l->v, &last, &q);
    int x0 = MIN(r.x, q.x + MIN(q.width, 0)), x1 = MAX(q.x + q.width, r.x + r.width), x, y;
    gtk_text_view_buffer_to_window_coords(l->v, GTK_TEXT_WINDOW_WIDGET, x0, r.y, &x, &y);
    od_spell_wave(l->cr, x, y + r.height * .8, x1 - x0, 1);
    a = e;
  }
}

static gboolean view_draw(GtkWidget *w, cairo_t *cr, Sl *sl) {
  GtkTextView *v = GTK_TEXT_VIEW(w);
  if (!gtk_text_view_get_editable(v) || !od_spell_on()) return FALSE;
  GtkTextBuffer *buf = gtk_text_view_get_buffer(v);
  GdkRectangle see;
  gtk_text_view_get_visible_rect(v, &see);
  GtkTextIter it, end, caret;
  gtk_text_view_get_line_at_y(v, &it, see.y, NULL);
  gtk_text_buffer_get_iter_at_mark(buf, &caret, gtk_text_buffer_get_insert(buf));
  do {
    GdkRectangle r;
    gtk_text_view_get_iter_location(v, &it, &r);
    if (r.y > see.y + see.height) break;
    end = it;
    if (!gtk_text_iter_ends_line(&end)) gtk_text_iter_forward_to_line_end(&end);
    char *t = gtk_text_iter_get_slice(&it, &end);
    Ln l = {.v = v, .cr = cr, .line = it, .caret = -1};
    if (gtk_widget_has_focus(w) && gtk_text_iter_get_line(&caret) == gtk_text_iter_get_line(&it)) l.caret = gtk_text_iter_get_line_index(&caret);
    od_spell_each(t, -1, wave_in_view, &l);
    g_free(t);
  } while (gtk_text_iter_forward_line(&it));
  return FALSE;
}

static void word_here(int from, int to, gpointer data) {
  Ln *l = data;
  if (l->at >= from && l->at <= to) { l->from = from; l->to = to; }
}

typedef struct { GtkWidget *v; GtkTextMark *a, *z; } Spot;

static void spot_free(gpointer p) {
  Spot *s = p;
  GtkTextBuffer *b = gtk_text_mark_get_buffer(s->a);
  if (b) { gtk_text_buffer_delete_mark(b, s->a); gtk_text_buffer_delete_mark(b, s->z); }
  g_object_unref(s->a);
  g_object_unref(s->z);
  g_object_unref(s->v);
  g_free(s);
}

static void pick_in_view(const char *word, gpointer data) {
  Spot *s = data;
  GtkTextBuffer *b = gtk_text_mark_get_buffer(s->a);
  gtk_widget_queue_draw(s->v);
  if (!word || !b) return;
  GtkTextIter a, z;
  gtk_text_buffer_begin_user_action(b);
  gtk_text_buffer_get_iter_at_mark(b, &a, s->a);
  gtk_text_iter_forward_char(&a);
  gtk_text_buffer_insert(b, &a, word, -1);
  gtk_text_buffer_get_iter_at_mark(b, &z, s->z);
  gtk_text_buffer_delete(b, &a, &z);
  gtk_text_buffer_get_iter_at_mark(b, &a, s->a);
  z = a;
  gtk_text_iter_forward_char(&z);
  gtk_text_buffer_delete(b, &a, &z);
  gtk_text_buffer_end_user_action(b);
}

static void row_clicked(GtkWidget *row, GtkWidget *v) {
  const char *sig = g_object_get_data(G_OBJECT(row), "sl-signal");
  if (!strcmp(sig, "select-all")) g_signal_emit_by_name(v, sig, TRUE);
  else g_signal_emit_by_name(v, sig);
}

static gboolean view_press(GtkWidget *w, GdkEventButton *e, Sl *sl) {
  if (e->type != GDK_BUTTON_PRESS || e->button != 3 || e->window != gtk_text_view_get_window(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_TEXT)) return FALSE;
  GtkTextView *v = GTK_TEXT_VIEW(w);
  GtkTextBuffer *buf = gtk_text_view_get_buffer(v);
  gboolean edit = gtk_text_view_get_editable(v);
  int x, y;
  GtkTextIter it, a, z;
  gtk_text_view_window_to_buffer_coords(v, GTK_TEXT_WINDOW_TEXT, (int)e->x, (int)e->y, &x, &y);
  gtk_text_view_get_iter_at_location(v, &it, x, y);
  gtk_widget_grab_focus(w);
  if (!gtk_text_buffer_get_selection_bounds(buf, &a, &z) || !gtk_text_iter_in_range(&it, &a, &z)) gtk_text_buffer_place_cursor(buf, &it);
  GtkWidget *pop = od_popover_new(w);
  int wx, wy;
  gtk_text_view_buffer_to_window_coords(v, GTK_TEXT_WINDOW_WIDGET, x, y, &wx, &wy);
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &(GdkRectangle){wx, wy, 1, 1});
  gtk_popover_set_position(GTK_POPOVER(pop), GTK_POS_BOTTOM);
  if (edit && od_spell_on()) {
    GtkTextIter line = it, end;
    gtk_text_iter_set_line_offset(&line, 0);
    end = line;
    if (!gtk_text_iter_ends_line(&end)) gtk_text_iter_forward_to_line_end(&end);
    char *t = gtk_text_iter_get_slice(&line, &end);
    Ln l = {.at = gtk_text_iter_get_line_index(&it), .from = -1};
    od_spell_each(t, -1, word_here, &l);
    if (l.from >= 0) {
      Spot *s = g_new(Spot, 1);
      iter_at(&line, l.from, &a);
      iter_at(&line, l.to, &z);
      *s = (Spot){g_object_ref(w), g_object_ref(gtk_text_buffer_create_mark(buf, NULL, &a, TRUE)), g_object_ref(gtk_text_buffer_create_mark(buf, NULL, &z, FALSE))};
      char *word = g_strndup(t + l.from, l.to - l.from);
      od_spell_menu(pop, word, pick_in_view, s, spot_free);
      g_free(word);
    }
    g_free(t);
  }
  static const struct { const char *icon, *label, *accel, *sig; gboolean edit, sel; } rows[] = {
    {"cut", N_("Вырезать"), "Ctrl+X", "cut-clipboard", TRUE, TRUE}, {"copy", N_("Копировать"), "Ctrl+C", "copy-clipboard", FALSE, TRUE},
    {"clipboard", N_("Вставить"), "Ctrl+V", "paste-clipboard", TRUE, FALSE}, {"cursor-text", N_("Выделить всё"), "Ctrl+A", "select-all", FALSE, FALSE},
  };
  gboolean sel = gtk_text_buffer_get_has_selection(buf);
  for (guint i = 0; i < G_N_ELEMENTS(rows); i++) {
    if (rows[i].edit && !edit) continue;
    GtkWidget *row = od_menu_row_new(rows[i].icon, _(rows[i].label), rows[i].accel);
    g_object_set_data(G_OBJECT(row), "sl-signal", (gpointer)rows[i].sig);
    gtk_widget_set_sensitive(row, !rows[i].sel || sel);
    od_popover_add_row(pop, row, G_CALLBACK(row_clicked), w);
  }
  g_signal_connect(pop, "closed", G_CALLBACK(sl_popover_closed), NULL);
  gtk_popover_popup(GTK_POPOVER(pop));
  return TRUE;
}

static void moved(GtkTextBuffer *b, GtkTextIter *it, GtkTextMark *m, GtkWidget *v) {
  if (m == gtk_text_buffer_get_insert(b)) gtk_widget_queue_draw(v);
}

void sl_spell_attach(Sl *sl, GtkWidget *view) {
  g_signal_connect_after(view, "draw", G_CALLBACK(view_draw), sl);
  g_signal_connect(view, "button-press-event", G_CALLBACK(view_press), sl);
  g_signal_connect_object(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), "mark-set", G_CALLBACK(moved), view, 0);
}
