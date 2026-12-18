#include "celledit.h"
#include "formula.h"
#include "ui.h"
#include <string.h>
#include <math.h>

typedef struct { ShBook *book; ShRun base; double zoom; GtkCssProvider *css; } Base;

static void base_free(gpointer p) { Base *b = p; g_object_unref(b->css); g_free(b); }
static Base *base_of(GtkWidget *v) { return g_object_get_data(G_OBJECT(v), "sh-base"); }
static GtkTextBuffer *buf(GtkWidget *v) { return gtk_text_view_get_buffer(GTK_TEXT_VIEW(v)); }

void sh_ce_set_base(GtkWidget *view, ShBook *book, const ShStyle *st, double zoom) {
  Base *b = base_of(view);
  if (!b) {
    b = g_new0(Base, 1);
    b->css = gtk_css_provider_new();
    gtk_style_context_add_provider(gtk_widget_get_style_context(view), GTK_STYLE_PROVIDER(b->css), GTK_STYLE_PROVIDER_PRIORITY_USER);
    g_object_set_data_full(G_OBJECT(view), "sh-base", b, base_free);
  }
  b->book = book;
  b->zoom = zoom;
  b->base = (ShRun){.bold = st->bold, .italic = st->italic, .underline = st->underline, .strike = st->strike,
                    .size = st->size > 0 ? st->size : book->def_size, .color = st->color, .font = st->font ? st->font : book->def_font};
  char px[32];
  g_ascii_formatd(px, sizeof px, "%.2f", b->base.size * 96 / 72 * zoom);
  guint32 fill = st->fill ? st->fill & 0xFFFFFF : 0xFFFFFF, fg = st->color & 0xFFFFFF;
  char *fam = g_strdelimit(g_strdup(b->base.font ? b->base.font : "Calibri"), "\"\\", ' ');
  char *css = g_strdup_printf("textview, textview text { font-family: \"%s\",\"Carlito\",\"Liberation Sans\",\"Noto Sans\"; font-size: %spx; font-weight: %s; font-style: %s;"
                              " color: #%06x; caret-color: #%06x; background: #%06x; }"
                              "textview text selection { background: #a8c7fa; color: #000; }",
                              fam, px, st->bold ? "bold" : "normal", st->italic ? "italic" : "normal", fg, fg, fill);
  gtk_css_provider_load_from_data(b->css, css, -1, NULL);
  g_free(css);
  g_free(fam);
}

static PangoFontDescription *run_font(const Base *b, const ShRun *r) {
  char *fam = g_strdup_printf("%s,Carlito,Liberation Sans,Noto Sans", r->font ? r->font : b->base.font);
  PangoFontDescription *fd = pango_font_description_new();
  pango_font_description_set_family(fd, fam);
  g_free(fam);
  double pt = r->size > 0 ? r->size : b->base.size;
  pango_font_description_set_absolute_size(fd, (r->script ? pt * .67 : pt) * 96 / 72 * b->zoom * PANGO_SCALE);
  pango_font_description_set_weight(fd, r->bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
  pango_font_description_set_style(fd, r->italic ? PANGO_STYLE_ITALIC : PANGO_STYLE_NORMAL);
  return fd;
}

static GtkTextTag *run_tag(GtkWidget *v, const ShRun *r) {
  const Base *b = base_of(v);
  PangoFontDescription *fd = run_font(b, r);
  GdkRGBA c = {((r->color >> 16) & 255) / 255.0, ((r->color >> 8) & 255) / 255.0, (r->color & 255) / 255.0, 1};
  GtkTextTag *t = gtk_text_buffer_create_tag(buf(v), NULL, "font-desc", fd, "underline", r->underline ? PANGO_UNDERLINE_SINGLE : PANGO_UNDERLINE_NONE,
                                             "strikethrough", (gboolean)r->strike, "foreground-rgba", &c,
                                             "rise", (int)(r->script * .33 * b->base.size * PANGO_SCALE), NULL);
  pango_font_description_free(fd);
  g_object_set_data_full(G_OBJECT(t), "sh-run", g_memdup2(r, sizeof *r), g_free);
  return t;
}

static const ShRun *run_at(const GtkTextIter *it, GtkTextTag **tag) {
  GSList *l = gtk_text_iter_get_tags(it);
  const ShRun *r = NULL;
  for (GSList *n = l; n && !r; n = n->next) if ((r = g_object_get_data(n->data, "sh-run")) && tag) *tag = n->data;
  g_slist_free(l);
  return r;
}

char *sh_ce_text(GtkWidget *v) {
  GtkTextIter a, z;
  gtk_text_buffer_get_bounds(buf(v), &a, &z);
  return gtk_text_buffer_get_text(buf(v), &a, &z, TRUE);
}

static void iter_at(GtkWidget *v, const char *text, int byte, GtkTextIter *it) {
  gtk_text_buffer_get_iter_at_offset(buf(v), it, (int)g_utf8_strlen(text, byte));
}

void sh_ce_load(GtkWidget *v, const char *text, const ShRich *rich) {
  gtk_text_buffer_set_text(buf(v), text, -1);
  int len = strlen(text);
  for (guint i = 0; rich && i < rich->n; i++) {
    const ShRun *r = &rich->runs[i];
    if (r->plain || (int)r->start >= len) continue;
    GtkTextIter a, z;
    iter_at(v, text, r->start, &a);
    iter_at(v, text, MIN((int)(r->start + r->len), len), &z);
    gtk_text_buffer_apply_tag(buf(v), run_tag(v, r), &a, &z);
  }
  GtkTextIter e;
  gtk_text_buffer_get_end_iter(buf(v), &e);
  gtk_text_buffer_place_cursor(buf(v), &e);
}

int sh_ce_cursor(GtkWidget *v) {
  GtkTextIter a, c;
  gtk_text_buffer_get_start_iter(buf(v), &a);
  gtk_text_buffer_get_iter_at_mark(buf(v), &c, gtk_text_buffer_get_insert(buf(v)));
  char *t = gtk_text_buffer_get_text(buf(v), &a, &c, TRUE);
  int n = strlen(t);
  g_free(t);
  return n;
}

void sh_ce_splice(GtkWidget *v, int from, int to, const char *text) {
  char *all = sh_ce_text(v);
  GtkTextIter a, z;
  iter_at(v, all, from, &a);
  iter_at(v, all, to, &z);
  GtkTextTag *tag = NULL;
  GtkTextIter p = a;
  if (gtk_text_iter_backward_char(&p)) run_at(&p, &tag);
  gtk_text_buffer_begin_user_action(buf(v));
  gtk_text_buffer_delete(buf(v), &a, &z);
  if (tag) gtk_text_buffer_insert_with_tags(buf(v), &a, text, -1, tag, NULL);
  else gtk_text_buffer_insert(buf(v), &a, text, -1);
  gtk_text_buffer_place_cursor(buf(v), &a);
  gtk_text_buffer_end_user_action(buf(v));
  g_free(all);
}

void sh_ce_update(GtkWidget *v, const char *text) {
  char *old = sh_ce_text(v);
  int a = 0, n = strlen(old), m = strlen(text), e = 0;
  while (a < n && a < m && old[a] == text[a]) a++;
  while (a > 0 && ((guchar)old[a] & 0xC0) == 0x80) a--;
  while (e < n - a && e < m - a && old[n - 1 - e] == text[m - 1 - e]) e++;
  while (e > 0 && ((guchar)old[n - e] & 0xC0) == 0x80) e--;
  if (n != m || a < n) {
    char *mid = g_strndup(text + a, m - e - a);
    sh_ce_splice(v, a, n - e, mid);
    g_free(mid);
  }
  g_free(old);
}

static gboolean same_run(const ShRun *a, const ShRun *b) {
  return a->plain == b->plain && (a->plain || (a->bold == b->bold && a->italic == b->italic && a->underline == b->underline && a->strike == b->strike &&
         a->script == b->script && a->size == b->size && a->color == b->color && !g_strcmp0(a->font, b->font)));
}

GArray *sh_ce_runs(GtkWidget *v) {
  GArray *out = g_array_new(FALSE, TRUE, sizeof(ShRun));
  gboolean any = FALSE;
  GtkTextIter a, z;
  gtk_text_buffer_get_start_iter(buf(v), &a);
  guint pos = 0;
  while (!gtk_text_iter_is_end(&a)) {
    z = a;
    const ShRun *r = run_at(&a, NULL);
    if (!gtk_text_iter_forward_to_tag_toggle(&z, NULL)) gtk_text_buffer_get_end_iter(buf(v), &z);
    char *t = gtk_text_buffer_get_text(buf(v), &a, &z, TRUE);
    ShRun n = r ? *r : (ShRun){.plain = 1};
    any |= r != NULL;
    n.start = pos;
    n.len = strlen(t);
    g_free(t);
    ShRun *last = out->len ? &g_array_index(out, ShRun, out->len - 1) : NULL;
    if (last && same_run(last, &n)) last->len += n.len;
    else g_array_append_val(out, n);
    pos += n.len;
    a = z;
  }
  if (!any) { g_array_free(out, TRUE); return NULL; }
  return out;
}

gboolean sh_ce_format(GtkWidget *v, ShStyleProp prop, ShStyleVal val, gboolean toggle) {
  GtkTextIter s, e, a, z;
  if (prop > SH_SET_COLOR || !gtk_text_buffer_get_selection_bounds(buf(v), &s, &e)) return FALSE;
  const Base *b = base_of(v);
  if (toggle) {
    const ShRun *r = run_at(&s, NULL);
    if (!r) r = &b->base;
    val.ival = !(prop == SH_SET_BOLD ? r->bold : prop == SH_SET_ITALIC ? r->italic : prop == SH_SET_UNDERLINE ? r->underline : r->strike);
  }
  int end = gtk_text_iter_get_offset(&e);
  a = s;
  while (gtk_text_iter_get_offset(&a) < end) {
    z = a;
    if (!gtk_text_iter_forward_to_tag_toggle(&z, NULL) || gtk_text_iter_get_offset(&z) > end) gtk_text_buffer_get_iter_at_offset(buf(v), &z, end);
    GtkTextTag *tag = NULL;
    const ShRun *r = run_at(&a, &tag);
    ShRun n = r ? *r : b->base;
    n.plain = 0;
    switch (prop) {
    case SH_SET_BOLD: n.bold = val.ival; break;
    case SH_SET_ITALIC: n.italic = val.ival; break;
    case SH_SET_UNDERLINE: n.underline = val.ival; break;
    case SH_SET_STRIKE: n.strike = val.ival; break;
    case SH_SET_SIZE: n.size = (float)val.dval; break;
    default: n.color = val.uval; break;
    }
    if (tag) gtk_text_buffer_remove_tag(buf(v), tag, &a, &z);
    gtk_text_buffer_apply_tag(buf(v), run_tag(v, &n), &a, &z);
    a = z;
  }
  return TRUE;
}

void sh_ce_measure(GtkWidget *v, int max_w, int *w, int *h) {
  char *t = sh_ce_text(v);
  const Base *b = base_of(v);
  PangoLayout *l = gtk_widget_create_pango_layout(v, t);
  PangoFontDescription *fd = run_font(b, &b->base);
  pango_layout_set_font_description(l, fd);
  pango_font_description_free(fd);
  GArray *runs = sh_ce_runs(v);
  if (runs) {
    PangoAttrList *al = pango_attr_list_new();
    for (guint i = 0; i < runs->len; i++) {
      const ShRun *r = &g_array_index(runs, ShRun, i);
      if (r->plain) continue;
      PangoFontDescription *rf = run_font(b, r);
      PangoAttribute *a = pango_attr_font_desc_new(rf);
      a->start_index = r->start; a->end_index = r->start + r->len;
      pango_attr_list_insert(al, a);
      pango_font_description_free(rf);
    }
    pango_layout_set_attributes(l, al);
    pango_attr_list_unref(al);
    g_array_free(runs, TRUE);
  }
  pango_layout_get_pixel_size(l, w, h);
  if (max_w > 0 && *w > max_w) {
    int tw;
    pango_layout_set_width(l, max_w * PANGO_SCALE);
    pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
    pango_layout_get_pixel_size(l, &tw, h);
    *w = max_w;
  }
  g_object_unref(l);
  g_free(t);
}

#define MAX_SHOWN 8

struct ShComplete {
  ShCompleteCb cb;
  gpointer data;
  GtkWidget *pop, *box;
  int from, to, n, sel;
  gboolean ru;
  const ShFuncInfo *items[MAX_SHOWN];
};

ShComplete *sh_complete_new(ShCompleteCb cb, gpointer data) {
  ShComplete *c = g_new0(ShComplete, 1);
  c->cb = cb;
  c->data = data;
  return c;
}

void sh_complete_hide(ShComplete *c) {
  c->n = 0;
  if (c->pop) gtk_widget_hide(c->pop);
}

void sh_complete_free(ShComplete *c) {
  if (c->pop) { g_signal_handlers_disconnect_by_data(c->pop, c); gtk_widget_destroy(c->pop); }
  g_free(c);
}

static void accept(ShComplete *c, int i) {
  const ShFuncInfo *f = c->items[i];
  char *t = g_strconcat(c->ru ? f->ru : f->name, "(", NULL);
  int from = c->from, to = c->to;
  sh_complete_hide(c);
  c->cb(from, to, t, c->data);
  g_free(t);
}

static void row_clicked(GtkWidget *b, ShComplete *c) { accept(c, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "sh-i"))); }

static GtkWidget *text_label(const char *t, const char *cls) {
  GtkWidget *l = gtk_label_new(t);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(l), 52);
  gtk_style_context_add_class(gtk_widget_get_style_context(l), cls);
  return l;
}

static void fill(ShComplete *c) {
  GList *k = gtk_container_get_children(GTK_CONTAINER(c->box));
  g_list_free_full(k, (GDestroyNotify)gtk_widget_destroy);
  for (int i = 0; i < c->n; i++) {
    const ShFuncInfo *f = c->items[i];
    const char *name = c->ru ? f->ru : f->name, *other = c->ru ? f->name : od_lang() == OD_LANG_RU ? f->ru : NULL;
    GtkWidget *b = gtk_button_new(), *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 14);
    gtk_widget_set_can_focus(b, FALSE);
    GtkStyleContext *sc = gtk_widget_get_style_context(b);
    gtk_style_context_add_class(sc, "od-row");
    if (i == c->sel) gtk_style_context_add_class(sc, "od-current");
    GtkWidget *l = text_label(name, "sh-fname"), *o = text_label(other && strcmp(other, name) ? other : "", "od-accel");
    gtk_box_pack_start(GTK_BOX(h), l, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(h), o, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(v), h, FALSE, FALSE, 0);
    if (i == c->sel) {
      char *sig = g_strdup_printf("%s(%s)", name, f->args ? _(f->args) : "");
      gtk_box_pack_start(GTK_BOX(v), text_label(sig, "sh-fargs"), FALSE, FALSE, 0);
      if (f->help) gtk_box_pack_start(GTK_BOX(v), text_label(_(f->help), "sh-fhelp"), FALSE, FALSE, 0);
      g_free(sig);
    }
    gtk_container_add(GTK_CONTAINER(b), v);
    g_object_set_data(G_OBJECT(b), "sh-i", GINT_TO_POINTER(i));
    g_signal_connect(b, "clicked", G_CALLBACK(row_clicked), c);
    gtk_box_pack_start(GTK_BOX(c->box), b, FALSE, FALSE, 0);
  }
  gtk_widget_show_all(c->box);
}

static int word_start(const char *t, int cursor) {
  if (*t != '=' && *t != '+') return -1;
  gboolean str = FALSE, quote = FALSE;
  for (int i = 1; i < cursor; i++) {
    if (t[i] == '"' && !quote) str = !str;
    else if (t[i] == '\'' && !str) quote = !quote;
  }
  if (str || quote) return -1;
  int s = cursor;
  while (s > 1) {
    const char *p = g_utf8_prev_char(t + s);
    gunichar u = g_utf8_get_char(p);
    if (!g_unichar_isalnum(u) && u != '.' && u != '_') break;
    s = (int)(p - t);
  }
  if (s == cursor || !g_unichar_isalpha(g_utf8_get_char(t + s))) return -1;
  return strchr("=(;,+-*/^&<>{: \n", t[s - 1]) ? s : -1;
}

void sh_complete_update(ShComplete *c, GtkWidget *rel, const GdkRectangle *at, const char *text, int cursor) {
  int s = word_start(text, cursor);
  if (s < 0 || text[cursor] == '(') { sh_complete_hide(c); return; }
  char *w = g_strndup(text + s, cursor - s), *up = g_utf8_strup(w, -1);
  c->ru = g_unichar_get_script(g_utf8_get_char(up)) == G_UNICODE_SCRIPT_CYRILLIC;
  int total, n = 0;
  const ShFuncInfo *all = sh_func_list(&total);
  for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < total && n < MAX_SHOWN; i++) {
      const char *name = c->ru ? all[i].ru : all[i].name;
      if (name && (pass ? g_str_has_prefix(name, up) && strcmp(name, up) : !strcmp(name, up))) c->items[n++] = &all[i];
    }
  g_free(w); g_free(up);
  c->n = n;
  c->from = s; c->to = cursor; c->sel = 0;
  if (!n) { sh_complete_hide(c); return; }
  if (!c->pop) {
    c->pop = od_popover_new(rel);
    gtk_popover_set_modal(GTK_POPOVER(c->pop), FALSE);
    gtk_popover_set_position(GTK_POPOVER(c->pop), GTK_POS_BOTTOM);
    c->box = od_popover_box(c->pop);
    gtk_widget_set_size_request(c->box, 330, -1);
    g_signal_connect(c->pop, "destroy", G_CALLBACK(gtk_widget_destroyed), &c->pop);
  }
  gtk_popover_set_relative_to(GTK_POPOVER(c->pop), rel);
  gtk_popover_set_pointing_to(GTK_POPOVER(c->pop), at);
  fill(c);
  gtk_widget_show(c->pop);
}

gboolean sh_complete_key(ShComplete *c, guint k) {
  if (!c->n || !c->pop || !gtk_widget_get_visible(c->pop)) return FALSE;
  if (k == GDK_KEY_Escape) { sh_complete_hide(c); return TRUE; }
  if (k == GDK_KEY_Down || k == GDK_KEY_Up) {
    c->sel = (c->sel + (k == GDK_KEY_Down ? 1 : c->n - 1)) % c->n;
    fill(c);
    return TRUE;
  }
  if (k == GDK_KEY_Tab || k == GDK_KEY_Return || k == GDK_KEY_KP_Enter) { accept(c, c->sel); return TRUE; }
  return FALSE;
}

static const char *const cond_items[] = {N_("Без условия"), N_("Содержит"), N_("Не содержит"), N_("Начинается с"), N_("Заканчивается на"),
                                         N_("Равно"), N_("Не равно"), N_("Больше"), N_("Больше или равно"), N_("Меньше"), N_("Меньше или равно")};
static const struct { ShOp op; const char *pre, *post; } conds[] = {
  {0, NULL, NULL}, {SH_OP_EQ, "*", "*"}, {SH_OP_NE, "*", "*"}, {SH_OP_EQ, "", "*"}, {SH_OP_EQ, "*", ""},
  {SH_OP_EQ, "", ""}, {SH_OP_NE, "", ""}, {SH_OP_GT, "", ""}, {SH_OP_GE, "", ""}, {SH_OP_LT, "", ""}, {SH_OP_LE, "", ""},
};
#define SHOWN_VALUES 400

typedef struct {
  GtkWidget *pop, *cond_label, *cond_list, *val, *search, *list, *more;
  GPtrArray *choices;
  GHashTable *on;
  gboolean has_blanks, blanks, filling;
  int cond;
  const ShFilterMenuOps *ops;
  gpointer data;
} Menu;

static void menu_free(gpointer p) {
  Menu *m = p;
  g_ptr_array_unref(m->choices);
  g_hash_table_unref(m->on);
  g_free(m);
}

static void check_toggled(GtkToggleButton *b, Menu *m) {
  if (m->filling) return;
  const char *t = g_object_get_data(G_OBJECT(b), "sh-val");
  gboolean on = gtk_toggle_button_get_active(b);
  if (!t) m->blanks = on;
  else if (on) g_hash_table_add(m->on, g_strdup(t));
  else g_hash_table_remove(m->on, t);
}

static void add_check(Menu *m, const char *t, gboolean on) {
  GtkWidget *b = gtk_check_button_new_with_label(t ? t : _("(Пустые)"));
  GtkWidget *l = gtk_bin_get_child(GTK_BIN(b));
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
  gtk_label_set_max_width_chars(GTK_LABEL(l), 30);
  gtk_label_set_single_line_mode(GTK_LABEL(l), TRUE);
  gtk_style_context_add_class(gtk_widget_get_style_context(b), "sh-check");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(b), on);
  g_object_set_data(G_OBJECT(b), "sh-val", (gpointer)t);
  g_signal_connect(b, "toggled", G_CALLBACK(check_toggled), m);
  gtk_box_pack_start(GTK_BOX(m->list), b, FALSE, FALSE, 0);
}

static gboolean hit(const char *t, const char *needle) {
  if (!*needle) return TRUE;
  char *f = g_utf8_casefold(t, -1);
  gboolean r = strstr(f, needle) != NULL;
  g_free(f);
  return r;
}

static void fill_list(Menu *m) {
  m->filling = TRUE;
  g_list_free_full(gtk_container_get_children(GTK_CONTAINER(m->list)), (GDestroyNotify)gtk_widget_destroy);
  char *needle = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(m->search)), -1);
  int n = 0, total = 0;
  if (m->has_blanks && !*needle) add_check(m, NULL, m->blanks);
  for (guint i = 0; i < m->choices->len; i++) {
    const char *t = m->choices->pdata[i];
    if (!hit(t, needle)) continue;
    total++;
    if (n < SHOWN_VALUES) { add_check(m, t, g_hash_table_contains(m->on, t)); n++; }
  }
  g_free(needle);
  char *t = total > n ? g_strdup_printf(_("Показано %d из %d — уточните поиск"), n, total) : NULL;
  gtk_label_set_text(GTK_LABEL(m->more), t ? t : "");
  gtk_widget_set_visible(m->more, t != NULL);
  g_free(t);
  gtk_widget_show_all(m->list);
  m->filling = FALSE;
}

static void set_all(Menu *m, gboolean on) {
  char *needle = g_utf8_casefold(gtk_entry_get_text(GTK_ENTRY(m->search)), -1);
  if (!*needle) m->blanks = on;
  for (guint i = 0; i < m->choices->len; i++) {
    const char *t = m->choices->pdata[i];
    if (!hit(t, needle)) continue;
    if (on) g_hash_table_add(m->on, g_strdup(t));
    else g_hash_table_remove(m->on, t);
  }
  g_free(needle);
  fill_list(m);
}
static void on_all(GtkWidget *b, Menu *m) { set_all(m, TRUE); }
static void on_none(GtkWidget *b, Menu *m) { set_all(m, FALSE); }
static void on_search(GtkWidget *e, Menu *m) { fill_list(m); }

static void set_cond(Menu *m, int i) {
  m->cond = i;
  gtk_label_set_text(GTK_LABEL(m->cond_label), _(cond_items[i]));
  gtk_widget_set_visible(m->val, i > 0);
}
static void pick_cond(GtkWidget *b, Menu *m) {
  set_cond(m, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "sh-i")));
  gtk_widget_hide(m->cond_list);
  if (m->cond) gtk_widget_grab_focus(m->val);
}
static void toggle_conds(GtkWidget *b, Menu *m) { gtk_widget_set_visible(m->cond_list, !gtk_widget_get_visible(m->cond_list)); }

static void close_menu(Menu *m) { gtk_popover_popdown(GTK_POPOVER(m->pop)); }
static void on_cancel(GtkWidget *b, Menu *m) { close_menu(m); }

static void on_ok(GtkWidget *b, Menu *m) {
  const char *v = gtk_entry_get_text(GTK_ENTRY(m->val));
  if (m->cond && *v) {
    char *t = g_strconcat(conds[m->cond].pre, v, conds[m->cond].post, NULL);
    m->ops->custom(m->data, conds[m->cond].op, t);
    g_free(t);
  } else {
    gboolean all = m->blanks || !m->has_blanks;
    for (guint i = 0; i < m->choices->len && all; i++) all = g_hash_table_contains(m->on, m->choices->pdata[i]);
    m->ops->values(m->data, all ? NULL : m->on, m->blanks);
  }
  close_menu(m);
}

static void on_asc(GtkWidget *b, Menu *m) { m->ops->sort(m->data, FALSE); }
static void on_desc(GtkWidget *b, Menu *m) { m->ops->sort(m->data, TRUE); }

static char *cond_shown(const char *v) {
  char *end;
  double d = g_ascii_strtod(v, &end);
  return *v && !*end && strspn(v, "+-0123456789.eE") == strlen(v) ? sh_format_number(NULL, d, FALSE, NULL) : g_strdup(v);
}

static gboolean destroy_later(gpointer w) { gtk_widget_destroy(w); return G_SOURCE_REMOVE; }
static void on_closed(GtkWidget *p, gpointer d) { g_idle_add_full(G_PRIORITY_LOW, destroy_later, g_object_ref(p), g_object_unref); }

void sh_filter_menu(GtkWidget *grid, const GdkRectangle *at, GPtrArray *choices, gboolean has_blanks,
                    const ShFilterCol *now, gboolean can_sort, const ShFilterMenuOps *ops, gpointer data) {
  Menu *m = g_new0(Menu, 1);
  m->choices = choices;
  m->has_blanks = has_blanks;
  m->ops = ops;
  m->data = data;
  m->on = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  gboolean by_value = now && now->values;
  m->blanks = by_value ? now->blanks : TRUE;
  for (guint i = 0; i < choices->len; i++)
    if (!by_value || g_hash_table_contains(now->values, choices->pdata[i])) g_hash_table_add(m->on, g_strdup(choices->pdata[i]));

  m->pop = od_popover_new(grid);
  g_object_set_data_full(G_OBJECT(m->pop), "sh-menu", m, menu_free);
  gtk_popover_set_pointing_to(GTK_POPOVER(m->pop), at);
  gtk_popover_set_position(GTK_POPOVER(m->pop), GTK_POS_BOTTOM);
  if (can_sort) {
    od_popover_add_row(m->pop, od_menu_row_new("sort-ascending-letters", _("Сортировать от А до Я"), NULL), G_CALLBACK(on_asc), m);
    od_popover_add_row(m->pop, od_menu_row_new("sort-descending-letters", _("Сортировать от Я до А"), NULL), G_CALLBACK(on_desc), m);
    od_popover_add_separator(m->pop);
  }
  GtkWidget *box = od_popover_box(m->pop), *w = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_style_context_add_class(gtk_widget_get_style_context(w), "sh-filter");
  gtk_widget_set_size_request(w, 290, -1);
  gtk_box_pack_start(GTK_BOX(box), w, FALSE, FALSE, 0);

  GtkWidget *cb = gtk_button_new(), *ch = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  gtk_style_context_add_class(gtk_widget_get_style_context(cb), "od-row");
  gtk_box_pack_start(GTK_BOX(ch), od_icon_new("filter", OD_ICON_SMALL), FALSE, FALSE, 0);
  m->cond_label = gtk_label_new("");
  gtk_box_pack_start(GTK_BOX(ch), m->cond_label, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(ch), od_icon_new("chevron-down", OD_ICON_SMALL), FALSE, FALSE, 0);
  gtk_container_add(GTK_CONTAINER(cb), ch);
  g_signal_connect(cb, "clicked", G_CALLBACK(toggle_conds), m);
  gtk_box_pack_start(GTK_BOX(w), cb, FALSE, FALSE, 0);
  m->cond_list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  for (guint i = 0; i < G_N_ELEMENTS(cond_items); i++) {
    GtkWidget *r = od_menu_row_new(NULL, _(cond_items[i]), NULL);
    g_object_set_data(G_OBJECT(r), "sh-i", GINT_TO_POINTER(i));
    g_signal_connect(r, "clicked", G_CALLBACK(pick_cond), m);
    gtk_box_pack_start(GTK_BOX(m->cond_list), r, FALSE, FALSE, 0);
  }
  gtk_box_pack_start(GTK_BOX(w), m->cond_list, FALSE, FALSE, 0);
  m->val = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(m->val), _("Значение"));
  g_signal_connect(m->val, "activate", G_CALLBACK(on_ok), m);
  gtk_box_pack_start(GTK_BOX(w), m->val, FALSE, FALSE, 0);

  m->search = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(m->search), _("Поиск значений"));
  g_signal_connect(m->search, "changed", G_CALLBACK(on_search), m);
  g_signal_connect(m->search, "activate", G_CALLBACK(on_ok), m);
  gtk_box_pack_start(GTK_BOX(w), m->search, FALSE, FALSE, 0);
  GtkWidget *q = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
  GtkWidget *ba = od_button_new_with_label(NULL, _("Выбрать все")), *bn = od_button_new_with_label(NULL, _("Сбросить"));
  g_signal_connect(ba, "clicked", G_CALLBACK(on_all), m);
  g_signal_connect(bn, "clicked", G_CALLBACK(on_none), m);
  gtk_box_pack_start(GTK_BOX(q), ba, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(q), bn, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(w), q, FALSE, FALSE, 0);
  GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), 200);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sw), TRUE);
  m->list = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_container_add(GTK_CONTAINER(sw), m->list);
  gtk_box_pack_start(GTK_BOX(w), sw, FALSE, FALSE, 0);
  m->more = gtk_label_new("");
  gtk_style_context_add_class(gtk_widget_get_style_context(m->more), "sh-fhelp");
  gtk_box_pack_start(GTK_BOX(w), m->more, FALSE, FALSE, 0);
  GtkWidget *f = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *ok = od_primary_button_new(_("Применить")), *no = od_button_new_with_label(NULL, _("Отмена"));
  g_signal_connect(ok, "clicked", G_CALLBACK(on_ok), m);
  g_signal_connect(no, "clicked", G_CALLBACK(on_cancel), m);
  gtk_box_pack_end(GTK_BOX(f), ok, FALSE, FALSE, 0);
  gtk_box_pack_end(GTK_BOX(f), no, FALSE, FALSE, 0);
  gtk_box_pack_start(GTK_BOX(w), f, FALSE, FALSE, 0);

  gtk_widget_show_all(box);
  gtk_widget_hide(m->cond_list);
  int cond = 0;
  if (now && now->n_custom == 1 && now->val[0]) {
    const char *v = now->val[0];
    gsize n = strlen(v);
    gboolean a = n && v[0] == '*', z = n > 1 && v[n - 1] == '*';
    switch (now->op[0]) {
    case SH_OP_EQ: cond = a && z ? 1 : z ? 3 : a ? 4 : 5; break;
    case SH_OP_NE: cond = a && z ? 2 : 6; break;
    case SH_OP_GT: cond = 7; break;
    case SH_OP_GE: cond = 8; break;
    case SH_OP_LT: cond = 9; break;
    default: cond = 10; break;
    }
    char *t = cond <= 4 ? g_strndup(v + a, n - a - (z ? 1 : 0)) : cond_shown(v);
    gtk_entry_set_text(GTK_ENTRY(m->val), t);
    g_free(t);
  }
  set_cond(m, cond);
  fill_list(m);
  g_signal_connect(m->pop, "closed", G_CALLBACK(on_closed), NULL);
  gtk_popover_popup(GTK_POPOVER(m->pop));
}
