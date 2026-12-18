#include "theme.h"
#include "i18n.h"
#include "doc.h"
#include "ai/aidoc.h"
#include "ai/find.h"
#include "shell.h"
#include "textimport.h"
#include "ui.h"
#include "util.h"
#include "spell.h"
#include "word/match.h"
#include "word/textprint.h"
#include "mathtex.h"
#include "mdmath.h"
#include "mermaid.h"
#include "hint.h"
#include <md4c.h>
#include <math.h>
#include <string.h>

#define MAX_BYTES (48u << 20)

typedef struct {
  gboolean insert; int offset; char *text; gint64 time; gboolean chain;
  char *fmt_old, *fmt_new;
} Edit;

typedef struct {
  OdDoc *doc;
  GtkWidget *scroll, *view, *bar, *style_dd, *preview_btn, *wrap_btn, *mono_btn, *undo_btn, *redo_btn, *format_btn;
  GtkTextBuffer *buf;
  GtkCssProvider *css;
  gboolean md, editing, preview, loading, applying, wrap, mono;
  char *source;
  char *encoding;
  gboolean crlf, bom;
  double zoom;
  guint look;
  int column;
  GPtrArray *wide;
  GPtrArray *undo, *redo;
  guint hl_timer;
  int last_width;
  gboolean checking_lines;
  GPtrArray *panels;
  int margin;
  OdAiMark *mark;
  GtkTextMark *ma, *mz;
  GtkWidget *mark_cell;
  char *ai_before, *ai_after;
  char *ai_fmt_before, *ai_fmt_after;
  int show_a, show_b;
  guint show_id;
  GArray *found;
  char *found_key;
  char *find_last;
  GtkWidget *found_cell;
  gboolean found_tags;
  gboolean prose;
  GHashTable *spell;
  guint spell_age;
  int typed_at;
  GtkWidget *menu, *menu_for;
  GPtrArray *maths;
  GHashTable *anchors;
  const char *lang;
  guint code_idle, code_timer;
  char *code_text;
  const char *code_p;
  int code_off;
  GtkTextMark *code_a, *code_z;
  gboolean folded;
  GArray *fold_at;
  gboolean primary_off;
} TextDoc;

typedef struct { GtkWidget *w; GtkTextTag *rise; double scale; gboolean display; } MathRef;

typedef struct { int s, e; GtkWidget *cell; } Match;

typedef struct { GtkTextMark *a, *z; gboolean quote; int depth, indent, alert; } Panel;

static void render_markdown(TextDoc *t);
static void update_status(TextDoc *t);
static void drop_mark(TextDoc *t);
static void find_stale(TextDoc *t);
static gboolean in_source(TextDoc *t);
static gboolean on_cell_press(GtkWidget *w, GdkEventButton *e, TextDoc *t);

static gboolean utf8_mostly(const char *s, gsize len) {
  gsize good = 0, bad = 0;
  const char *end = s + len;
  while (s < end) {
    if (!((guchar)*s & 0x80)) { s++; continue; }
    gunichar c = g_utf8_get_char_validated(s, end - s);
    if (c == (gunichar)-1 || c == (gunichar)-2) { bad++; s++; }
    else { good++; s = g_utf8_next_char(s); }
  }
  return good >= 8 && bad * 20 <= good;
}

static double words_score(const char *s) {
  double sc = 0;
  gunichar prev = ' ';
  for (const char *p = s; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (c < 0x80) { if (g_unichar_isalpha(c) && prev >= 0x80 && g_unichar_isalpha(prev) && g_unichar_get_script(prev) != G_UNICODE_SCRIPT_LATIN) sc -= 2; prev = c; continue; }
    if (g_unichar_islower(c)) sc += 1;
    else if (g_unichar_isupper(c)) sc += g_unichar_isalpha(prev) && g_unichar_islower(prev) ? -1.5 : .3;
    else if (g_unichar_iscntrl(c) || g_unichar_type(c) == G_UNICODE_UNASSIGNED) sc -= 3;
    else if (!g_unichar_isspace(c) && !g_unichar_ispunct(c)) sc -= .5;
    if (g_unichar_isalpha(c) && g_unichar_isalpha(prev) && prev < 0x80 && g_unichar_get_script(c) != G_UNICODE_SCRIPT_LATIN) sc -= 2;
    prev = c;
  }
  return sc;
}

static char *decode(const char *data, gsize len, TextDoc *t, GError **error) {
  if (len >= 3 && (guchar)data[0] == 0xEF && (guchar)data[1] == 0xBB && (guchar)data[2] == 0xBF) {
    t->bom = TRUE;
    data += 3; len -= 3;
  } else if (len >= 2 && (((guchar)data[0] == 0xFF && (guchar)data[1] == 0xFE) || ((guchar)data[0] == 0xFE && (guchar)data[1] == 0xFF))) {
    t->encoding = g_strdup((guchar)data[0] == 0xFF ? "UTF-16LE" : "UTF-16BE");
    t->bom = TRUE;
    return g_convert(data + 2, len - 2, "UTF-8", t->encoding, NULL, NULL, error);
  }
  char *clean = NULL;
  gboolean nul = memchr(data, 0, len) != NULL && !memchr(data, 0x1A, len);
  if (nul) {
    clean = g_memdup2(data, len);
    for (gsize i = 0; i < len; i++) if (!clean[i]) clean[i] = 0x1A;
    data = clean;
  }
  char *r = NULL;
  if (g_utf8_validate(data, len, NULL)) r = g_strndup(data, len);
  else if (utf8_mostly(data, len)) r = g_utf8_make_valid(data, len);
  else {
    const char *fallbacks[] = {"WINDOWS-1251", "KOI8-R", "WINDOWS-1252", "ISO-8859-1"};
    double score[4];
    gsize sample = MIN(len, 512 * 1024);
    for (guint i = 0; i < 4; i++) {
      char *x = g_convert(data, sample, "UTF-8", fallbacks[i], NULL, NULL, NULL);
      score[i] = x ? words_score(x) : -1e18;
      g_free(x);
    }
    for (int round = 0; round < 4 && !r; round++) {
      int best = -1;
      for (int i = 0; i < 4; i++) if (score[i] > -1e17 && (best < 0 || score[i] > score[best])) best = i;
      if (best < 0) break;
      r = g_convert(data, len, "UTF-8", fallbacks[best], NULL, NULL, NULL);
      if (r) { g_free(t->encoding); t->encoding = g_strdup(fallbacks[best]); }
      score[best] = -1e18;
    }
    if (!r) r = g_utf8_make_valid(data, len);
  }
  g_free(clean);
  if (nul && strchr(r, 0x1A)) {
    char **parts = g_strsplit(r, "\x1a", -1);
    g_free(r);
    r = g_strjoinv("\xe2\x90\x80", parts);
    g_strfreev(parts);
  }
  return r;
}

static char *normalize_newlines(char *s, gboolean *crlf) {
  *crlf = strstr(s, "\r\n") != NULL;
  char *w = s;
  for (char *r = s; *r; r++) {
    if (*r == '\r') { if (r[1] != '\n') *w++ = '\n'; continue; }
    *w++ = *r;
  }
  *w = 0;
  return s;
}

static void edit_free(gpointer p) { Edit *e = p; g_free(e->text); g_free(e->fmt_old); g_free(e->fmt_new); g_free(e); }

static const struct { const char *label, *enc; gboolean bom; const char *ai; } formats[] = {
  {"UTF-8", NULL, FALSE, "UTF-8"}, {N_("UTF-8 с BOM"), NULL, TRUE, "UTF-8 BOM"}, {"UTF-16", "UTF-16LE", TRUE, "UTF-16"},
  {"Windows-1251", "WINDOWS-1251", FALSE, "Windows-1251"}, {"KOI8-R", "KOI8-R", FALSE, "KOI8-R"}, {"Latin-1 (ISO-8859-1)", "ISO-8859-1", FALSE, "Latin-1"},
  {"Windows-1252", "WINDOWS-1252", FALSE, "Windows-1252"}};

static int format_index(const char *enc, gboolean bom) {
  if (!enc) return bom ? 1 : 0;
  if (!g_ascii_strncasecmp(enc, "UTF-16", 6)) return 2;
  for (guint i = 3; i < G_N_ELEMENTS(formats); i++) if (!g_ascii_strcasecmp(formats[i].enc, enc)) return i;
  return -1;
}

static char *fmt_now(TextDoc *t) { return g_strdup_printf("%s|%d|%d", t->encoding ? t->encoding : "", t->bom, t->crlf); }

static char *fmt_label(TextDoc *t) {
  int i = format_index(t->encoding, t->bom);
  return g_strdup_printf("%s · %s", i >= 0 ? (formats[i].enc || !formats[i].bom ? formats[i].label : _(formats[i].label)) : t->encoding, t->crlf ? "CRLF" : "LF");
}

static void update_status(TextDoc *t);
static void fmt_set(TextDoc *t, const char *f) {
  char **p = g_strsplit(f, "|", 3);
  if (g_strv_length(p) == 3) {
    g_free(t->encoding);
    t->encoding = *p[0] ? g_strdup(p[0]) : NULL;
    t->bom = atoi(p[1]);
    t->crlf = atoi(p[2]);
  }
  g_strfreev(p);
  if (t->format_btn) {
    GList *k = gtk_container_get_children(GTK_CONTAINER(gtk_bin_get_child(GTK_BIN(t->format_btn))));
    for (GList *l = k; l; l = l->next) if (GTK_IS_LABEL(l->data)) { char *s = fmt_label(t); gtk_label_set_text(l->data, s); g_free(s); }
    g_list_free(k);
  }
  update_status(t);
}

static void sync_undo(TextDoc *t) {
  if (!t->undo_btn) return;
  gtk_widget_set_sensitive(t->undo_btn, t->undo->len > 0);
  gtk_widget_set_sensitive(t->redo_btn, t->redo->len > 0);
}

static void trim_undo(TextDoc *t) {
  if (t->undo->len <= 500) return;
  do g_ptr_array_remove_index(t->undo, 0); while (t->undo->len && ((Edit *)t->undo->pdata[0])->chain);
}

static void record(TextDoc *t, gboolean insert, int offset, const char *text) {
  if (t->loading || t->applying || !t->editing || t->preview) return;
  g_ptr_array_set_size(t->redo, 0);
  gint64 now = g_get_monotonic_time();
  Edit *last = t->undo->len ? t->undo->pdata[t->undo->len - 1] : NULL;
  int len = g_utf8_strlen(text, -1);
  gboolean word_break = strchr(text, '\n') || strchr(text, ' ');
  if (last && last->insert && insert && now - last->time < 1500000 && !word_break && len == 1 &&
      last->offset + g_utf8_strlen(last->text, -1) == offset) {
    char *n = g_strconcat(last->text, text, NULL);
    g_free(last->text);
    last->text = n;
    last->time = now;
  } else if (last && !last->insert && !insert && now - last->time < 1500000 && len == 1 && offset + 1 == last->offset) {
    char *n = g_strconcat(text, last->text, NULL);
    g_free(last->text);
    last->text = n;
    last->offset = offset;
    last->time = now;
  } else {
    Edit *e = g_new0(Edit, 1);
    e->insert = insert;
    e->offset = offset;
    e->text = g_strdup(text);
    e->time = now;
    g_ptr_array_add(t->undo, e);
    trim_undo(t);
  }
  sync_undo(t);
}

static void code_touch(TextDoc *t, GtkTextIter *a, GtkTextIter *z);
static char *fold_text(TextDoc *t, const GtkTextIter *a, const GtkTextIter *z, gboolean keep);
static void fold_insert(TextDoc *t, GtkTextIter *at, const char *text);
static void on_insert(GtkTextBuffer *b, GtkTextIter *at, const char *text, int len, TextDoc *t) {
  code_touch(t, at, at);
  char *s = g_strndup(text, len);
  record(t, TRUE, gtk_text_iter_get_offset(at), s);
  if (!t->loading && !t->applying) t->typed_at = gtk_text_iter_get_offset(at) + g_utf8_strlen(s, -1);
  g_free(s);
}

static void on_delete(GtkTextBuffer *b, GtkTextIter *a, GtkTextIter *z, TextDoc *t) {
  code_touch(t, a, z);
  char *s = fold_text(t, a, z, TRUE);
  record(t, FALSE, gtk_text_iter_get_offset(a), s);
  if (!t->loading && !t->applying) t->typed_at = gtk_text_iter_get_offset(a);
  g_free(s);
}

static void apply_edit(TextDoc *t, Edit *e, gboolean invert) {
  if (e->fmt_old) { fmt_set(t, invert ? e->fmt_old : e->fmt_new); od_doc_set_modified(t->doc, TRUE); return; }
  gboolean insert = invert ? !e->insert : e->insert;
  GtkTextIter a, z;
  t->applying = TRUE;
  gtk_text_buffer_get_iter_at_offset(t->buf, &a, e->offset);
  if (insert) {
    fold_insert(t, &a, e->text);
    gtk_text_buffer_get_iter_at_offset(t->buf, &z, e->offset + g_utf8_strlen(e->text, -1));
    gtk_text_buffer_place_cursor(t->buf, &z);
  } else {
    gtk_text_buffer_get_iter_at_offset(t->buf, &z, e->offset + g_utf8_strlen(e->text, -1));
    gtk_text_buffer_delete(t->buf, &a, &z);
    gtk_text_buffer_place_cursor(t->buf, &a);
  }
  t->applying = FALSE;
  gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(t->view), gtk_text_buffer_get_insert(t->buf));
}

static void undo(TextDoc *t) {
  if (!t->undo->len) return;
  Edit *e = g_ptr_array_steal_index(t->undo, t->undo->len - 1);
  apply_edit(t, e, TRUE);
  g_ptr_array_add(t->redo, e);
  if (e->chain) { undo(t); return; }
  sync_undo(t);
}

static void redo(TextDoc *t) {
  if (!t->redo->len) return;
  Edit *e = g_ptr_array_steal_index(t->redo, t->redo->len - 1);
  apply_edit(t, e, FALSE);
  g_ptr_array_add(t->undo, e);
  if (t->redo->len && ((Edit *)t->redo->pdata[t->redo->len - 1])->chain) { redo(t); return; }
  sync_undo(t);
}

static void apply_css(TextDoc *t) {
  double base = t->md && !t->editing ? 15.5 : 14;
  if (t->md && t->editing && !t->preview) base = 15;
  base *= CLAMP(od_setting_int("doc_size", 100), 70, 200) / 100.;
  gboolean mono = (!t->md && t->mono) || (t->md && t->editing && !t->preview && t->mono);
  char *chosen = od_setting_string(mono ? "mono_font" : "doc_font", "");
  if (strpbrk(chosen, "\"\\;{}")) *chosen = 0;
  char *family = g_strdup_printf("%s%s%s%s", *chosen ? "\"" : "", chosen, *chosen ? "\", " : "",
                                 mono ? "\"JetBrains Mono\", \"Noto Sans Mono\", monospace" : "\"Noto Sans\", sans-serif");
  g_free(chosen);
  int air = od_setting_int("doc_lines", 1);
  gtk_text_view_set_pixels_inside_wrap(GTK_TEXT_VIEW(t->view), (int)((air == 2 ? 8 : air == 1 ? 2 : 0) * t->zoom));
  gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(t->view), t->md ? (air == 2 ? 4 : 0) : air == 2 ? 7 : air == 1 ? 2 : 0);
  char *css = g_strdup_printf("textview { font-family: %s; font-size: %.1fpx; } label.od-md-cell { font-size: %.1fpx; }",
                              family, base * t->zoom, base * t->zoom * .86);
  gtk_css_provider_load_from_data(t->css, css, -1, NULL);
  g_free(css);
  g_free(family);
  for (guint i = 0; t->maths && i < t->maths->len; i++) {
    MathRef *r = t->maths->pdata[i];
    od_math_view_set_px(r->w, base * t->zoom * r->scale);
    od_mermaid_view_set_px(r->w, base * t->zoom * r->scale);
    if (r->rise) g_object_set(r->rise, "rise", -od_math_view_descent(r->w) * PANGO_SCALE, NULL);
  }
}

static double text_px(TextDoc *t) { return 15.5 * CLAMP(od_setting_int("doc_size", 100), 70, 200) / 100. * t->zoom; }

static void tint_tags(GtkTextBuffer *b) {
  static const struct { const char *name; int fg, bg; } c[] = {
    {"b", 0xffffff, -1},
    {"s", 0x9a9a9a, -1},
    {"code", 0xf0f0f0, 0x1c1c1c},
    {"pre", 0xe2e2e2, -1},
    {"quote", 0xc4c4c4, -1},
    {"link", 0x3fa2ff, -1},
    {"bullet", 0x1e90ff, -1},
    {"task-done", 0x8a8a8a, -1},
    {"dim", 0x8a8a8a, -1},
    {"kbd", 0xf0f0f0, 0x262626},
    {"foot", 0xa8a8a8, -1},
    {"sh1", 0xffffff, -1},
    {"sh2", 0xffffff, -1},
    {"sh3", 0xffffff, -1},
    {"smark", 0x1e90ff, -1},
    {"sbold", 0xffffff, -1},
    {"scode", -1, 0x181818},
    {"slink", 0x3fa2ff, -1},
    {"smath", 0xc792ea, -1},
    {"hl-kw", 0xc792ea, -1},
    {"hl-str", 0x9ccc65, -1},
    {"hl-num", 0xf78c6c, -1},
    {"hl-com", 0x7f7f7f, -1},
    {"alert1", 0x4493f8, -1},
    {"alert2", 0x3fb950, -1},
    {"alert3", 0xab7df8, -1},
    {"alert4", 0xd29922, -1},
    {"alert5", 0xf85149, -1},
    {"squote", 0xb0b0b0, -1},
    {"h1", 0xffffff, -1},
    {"h2", 0xffffff, -1},
    {"h3", 0xffffff, -1},
    {"h4", 0xffffff, -1},
    {"h5", 0xcfcfcf, -1},
    {"h6", 0xcfcfcf, -1}};
  GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(b);
  static const char *const code[] = {"code", "pre", "pre-edge", "scode", "sfence", "smath", "kbd"};
  char *own = od_setting_string("mono_font", ""), *mono = g_strdup_printf("%s%sJetBrains Mono,Noto Sans Mono,monospace", own, *own ? "," : "");
  for (guint i = 0; i < G_N_ELEMENTS(code); i++) g_object_set(gtk_text_tag_table_lookup(tt, code[i]), "family", mono, NULL);
  g_free(own);
  g_free(mono);
  for (guint i = 0; i < G_N_ELEMENTS(c); i++) {
    GtkTextTag *t = gtk_text_tag_table_lookup(tt, c[i].name);
    if (c[i].fg >= 0) g_object_set(t, "foreground", od_theme_str(c[i].fg), NULL);
    if (c[i].bg >= 0) g_object_set(t, "background", od_theme_str(c[i].bg), NULL);
  }
}

static void ensure_tags(GtkTextBuffer *b) {
  GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(b);
  if (gtk_text_tag_table_lookup(tt, "h1")) return;
  const double hs[] = {2.0, 1.6, 1.32, 1.15, 1.0, 0.95};
  for (int i = 0; i < 6; i++) {
    char name[8];
    g_snprintf(name, sizeof name, "h%d", i + 1);
    gtk_text_buffer_create_tag(b, name, "scale", hs[i], "weight", i < 2 ? 800 : 700, "pixels-above-lines", i < 2 ? 22 : 14,
                               "pixels-below-lines", i == 0 ? 12 : 8, NULL);
  }
  gtk_text_buffer_create_tag(b, "p", "pixels-below-lines", 12, NULL);
  gtk_text_buffer_create_tag(b, "gap", "size-points", 6.0, "pixels-below-lines", 2, NULL);
  gtk_text_buffer_create_tag(b, "hl-kw", NULL);
  gtk_text_buffer_create_tag(b, "hl-str", NULL);
  gtk_text_buffer_create_tag(b, "hl-num", NULL);
  gtk_text_buffer_create_tag(b, "hl-com", "style", PANGO_STYLE_ITALIC, NULL);
  for (int i = 1; i <= 5; i++) { char n[12]; g_snprintf(n, sizeof n, "alert%d", i); gtk_text_buffer_create_tag(b, n, "weight", 700, NULL); }
  gtk_text_buffer_create_tag(b, "tight", "pixels-below-lines", 4, NULL);
  gtk_text_buffer_create_tag(b, "b", "weight", 700, NULL);
  gtk_text_buffer_create_tag(b, "i", "style", PANGO_STYLE_ITALIC, NULL);
  gtk_text_buffer_create_tag(b, "s", "strikethrough", TRUE, NULL);
  gtk_text_buffer_create_tag(b, "u", "underline", PANGO_UNDERLINE_SINGLE, NULL);
  gtk_text_buffer_create_tag(b, "mark", "background", "#ffd500", "foreground", "#000000", NULL);
  gtk_text_buffer_create_tag(b, "code", "family", "JetBrains Mono,Noto Sans Mono,monospace", "scale", 0.9, NULL);
  gtk_text_buffer_create_tag(b, "pre", "family", "JetBrains Mono,Noto Sans Mono,monospace", "scale", 0.88, "wrap-mode", GTK_WRAP_CHAR, "pixels-above-lines", 0, "pixels-below-lines", 0, NULL);
  gtk_text_buffer_create_tag(b, "pre-edge", "family", "JetBrains Mono,Noto Sans Mono,monospace", "scale", 0.5, NULL);
  gtk_text_buffer_create_tag(b, "quote", "style", PANGO_STYLE_ITALIC, "pixels-above-lines", 4,
                             "pixels-below-lines", 4, NULL);
  gtk_text_buffer_create_tag(b, "link", "underline", PANGO_UNDERLINE_SINGLE, NULL);
  gtk_text_buffer_create_tag(b, "bullet", "weight", 700, NULL);
  gtk_text_buffer_create_tag(b, "task-done", "strikethrough", TRUE, NULL);
  gtk_text_buffer_create_tag(b, "dim", NULL);
  GdkRGBA soft = {1, .77, 0, .34};
  gtk_text_buffer_create_tag(b, "found", "background-rgba", &soft, NULL);
  gtk_text_buffer_create_tag(b, "find", "background", "#ffc400", "foreground", "#000000", NULL);
  for (int i = 1; i <= 6; i++) {
    char name[12];
    g_snprintf(name, sizeof name, "li%d", i);
    gtk_text_buffer_create_tag(b, name, "indent", -20, NULL);
    g_snprintf(name, sizeof name, "lic%d", i);
    gtk_text_buffer_create_tag(b, name, "indent", 0, NULL);
  }
  for (int i = 1; i <= 6; i++) {
    char name[12];
    g_snprintf(name, sizeof name, "prein%d", i);
    gtk_text_buffer_create_tag(b, name, NULL);
  }
  gtk_text_buffer_create_tag(b, "quote2", NULL);
  gtk_text_buffer_create_tag(b, "quote3", NULL);
  gtk_text_buffer_create_tag(b, "sub", "scale", .75, "rise", -3 * PANGO_SCALE, NULL);
  gtk_text_buffer_create_tag(b, "sup", "scale", .75, "rise", 6 * PANGO_SCALE, NULL);
  gtk_text_buffer_create_tag(b, "small", "scale", .85, NULL);
  gtk_text_buffer_create_tag(b, "kbd", "family", "JetBrains Mono,Noto Sans Mono,monospace", "scale", .85, NULL);
  gtk_text_buffer_create_tag(b, "center", "justification", GTK_JUSTIFY_CENTER, NULL);
  gtk_text_buffer_create_tag(b, "foot", "scale", .88, NULL);
  gtk_text_buffer_create_tag(b, "sh1", "scale", 1.45, "weight", 800, NULL);
  gtk_text_buffer_create_tag(b, "sh2", "scale", 1.25, "weight", 800, NULL);
  gtk_text_buffer_create_tag(b, "sh3", "scale", 1.1, "weight", 700, NULL);
  gtk_text_buffer_create_tag(b, "smark", NULL);
  gtk_text_buffer_create_tag(b, "sbold", "weight", 700, NULL);
  gtk_text_buffer_create_tag(b, "sital", "style", PANGO_STYLE_ITALIC, NULL);
  gtk_text_buffer_create_tag(b, "scode", "family", "JetBrains Mono,Noto Sans Mono,monospace", NULL);
  gtk_text_buffer_create_tag(b, "slink", NULL);
  gtk_text_buffer_create_tag(b, "squote", "style", PANGO_STYLE_ITALIC, NULL);
  gtk_text_buffer_create_tag(b, "sfence", "family", "JetBrains Mono,Noto Sans Mono,monospace", NULL);
  gtk_text_buffer_create_tag(b, "smath", "family", "JetBrains Mono,Noto Sans Mono,monospace", NULL);
  static const char *const top[] = {"hl-kw", "hl-str", "hl-num", "hl-com", "alert1", "alert2", "alert3", "alert4", "alert5"};
  for (guint i = 0; i < G_N_ELEMENTS(top); i++)
    gtk_text_tag_set_priority(gtk_text_tag_table_lookup(tt, top[i]), gtk_text_tag_table_get_size(tt) - 1);
  tint_tags(b);
}

typedef struct {
  TextDoc *t;
  GtkTextBuffer *b;
  GPtrArray *tags;
  int list_depth;
  GArray *ol_index;
  GArray *li_paras;
  gboolean in_li_start, in_img, tight;
  GString *img_alt;
  char *img_src;
  GtkWidget *grid;
  GString *cell;
  int row, col, head, cols;
  MD_ALIGN align;
  char *dir;
  int quote_depth;
  GPtrArray *open_panels;
  GPtrArray *maths;
  GString *math_fence;
  GString *mermaid;
  gboolean mermaid_raw;
  GString *html;
  GtkTextTag *html_link;
  int h_start;
  GHashTable *slugs;
  gboolean foot, foot_now;
  int foot_n;
  char *code_lang;
  int code_start;
  int alert;
  int alert_at;
} MdState;

static void tag_push(MdState *m, const char *name) {
  GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(m->b), name);
  if (tag) g_ptr_array_add(m->tags, tag);
}

static void tag_pop(MdState *m, const char *name) {
  GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(m->b), name);
  for (int i = m->tags->len - 1; i >= 0; i--)
    if (m->tags->pdata[i] == tag) { g_ptr_array_remove_index(m->tags, i); return; }
}

static gboolean tag_on(MdState *m, const char *name) {
  GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(m->b), name);
  for (guint i = 0; i < m->tags->len; i++) if (m->tags->pdata[i] == tag) return TRUE;
  return FALSE;
}

static void tags_apply(MdState *m, int from) {
  GtkTextIter a, z;
  gtk_text_buffer_get_iter_at_offset(m->b, &a, from);
  gtk_text_buffer_get_end_iter(m->b, &z);
  for (guint i = 0; i < m->tags->len; i++) gtk_text_buffer_apply_tag(m->b, m->tags->pdata[i], &a, &z);
}

static void put(MdState *m, const char *text, int len) {
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(m->b, &end);
  int start = gtk_text_iter_get_offset(&end);
  gtk_text_buffer_insert(m->b, &end, text, len);
  tags_apply(m, start);
}

static gboolean ends_with_newline(GtkTextBuffer *b) {
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(b, &end);
  if (gtk_text_iter_is_start(&end)) return TRUE;
  gtk_text_iter_backward_char(&end);
  return gtk_text_iter_get_char(&end) == '\n';
}

static int end_offset(MdState *m) {
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(m->b, &end);
  return gtk_text_iter_get_offset(&end);
}

static void panel_begin(MdState *m, gboolean quote) {
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(m->b, &end);
  Panel *p = g_new0(Panel, 1);
  p->quote = quote;
  p->depth = quote ? ++m->quote_depth : m->quote_depth;
  p->indent = quote ? 0 : MIN(m->list_depth, 6);
  p->a = gtk_text_buffer_create_mark(m->b, NULL, &end, TRUE);
  g_ptr_array_add(m->t->panels, p);
  g_ptr_array_add(m->open_panels, p);
}

static void panel_end(MdState *m) {
  if (!m->open_panels->len) return;
  Panel *p = m->open_panels->pdata[m->open_panels->len - 1];
  g_ptr_array_remove_index(m->open_panels, m->open_panels->len - 1);
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(m->b, &end);
  if (!p->z) p->z = gtk_text_buffer_create_mark(m->b, NULL, &end, TRUE);
  if (p->quote) m->quote_depth--;
}

static void newline(MdState *m) {
  if (!ends_with_newline(m->b)) put(m, "\n", 1);
}

static void gap(MdState *m) {
  if (m->list_depth || m->quote_depth) return;
  newline(m);
  tag_push(m, "gap"); put(m, " \n", 2); tag_pop(m, "gap");
}

static GtkWidget *column_child(MdState *m, GtkWidget *w) {
  GtkTextIter end;
  newline(m);
  gtk_text_buffer_get_end_iter(m->b, &end);
  GtkTextChildAnchor *anchor = gtk_text_buffer_create_child_anchor(m->b, &end);
  gtk_text_view_add_child_at_anchor(GTK_TEXT_VIEW(m->t->view), w, anchor);
  gtk_widget_show_all(w);
  put(m, "\n", 1);
  return w;
}

static gboolean hr_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
  int wd = gtk_widget_get_allocated_width(w), ht = gtk_widget_get_allocated_height(w);
  od_src(cr, .2, 1);
  cairo_rectangle(cr, 0, ht / 2, wd, 1);
  cairo_fill(cr);
  return FALSE;
}

static void put_rule(MdState *m) {
  GtkWidget *da = gtk_drawing_area_new();
  gtk_widget_set_size_request(da, m->t->column, 24);
  g_signal_connect(da, "draw", G_CALLBACK(hr_draw), NULL);
  g_ptr_array_add(m->t->wide, da);
  column_child(m, da);
}

char *od_md_entity(const char *s, int len) {
  char *e = g_strndup(s, len);
  char *r = NULL;
  if (e[1] == '#') {
    gunichar c = e[2] == 'x' || e[2] == 'X' ? strtoul(e + 3, NULL, 16) : strtoul(e + 2, NULL, 10);
    char buf[8] = {0};
    if (g_unichar_validate(c)) g_unichar_to_utf8(c, buf);
    r = g_strdup(buf);
  } else {
    static const char *map[][2] = {{"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&nbsp;", " "},
                                   {"&apos;", "'"}, {"&mdash;", "—"}, {"&ndash;", "–"}, {"&laquo;", "«"}, {"&raquo;", "»"},
                                   {"&copy;", "©"}, {"&hellip;", "…"}, {"&reg;", "®"}, {"&trade;", "™"}, {"&times;", "×"},
                                   {"&divide;", "÷"}, {"&plusmn;", "±"}, {"&deg;", "°"}, {"&euro;", "€"}, {"&pound;", "£"},
                                   {"&larr;", "←"}, {"&rarr;", "→"}, {"&uarr;", "↑"}, {"&darr;", "↓"}, {"&middot;", "·"},
                                   {"&bull;", "•"}, {"&le;", "≤"}, {"&ge;", "≥"}, {"&ne;", "≠"}, {"&check;", "✓"},
                                   {"&emsp;", " "}, {"&ensp;", " "}, {"&thinsp;", " "}, {"&sect;", "§"}};
    for (guint i = 0; i < G_N_ELEMENTS(map) && !r; i++) if (!strcmp(e, map[i][0])) r = g_strdup(map[i][1]);
    if (!r) r = g_strdup(e);
  }
  g_free(e);
  return r;
}

static void cell_append(MdState *m, const char *text, int len) {
  char *esc = g_markup_escape_text(text, len);
  g_string_append(m->cell, esc);
  g_free(esc);
}

static double tags_scale(MdState *m) {
  double s = 1;
  for (guint i = 0; i < m->tags->len; i++) {
    gboolean set = FALSE;
    double v = 1;
    g_object_get(m->tags->pdata[i], "scale-set", &set, "scale", &v, NULL);
    if (set) s *= v;
  }
  return s;
}

static guint32 tags_ink(MdState *m) {
  if (tag_on(m, "link")) return 0x3fa2ff;
  if (tag_on(m, "foot")) return 0xa8a8a8;
  if (tag_on(m, "quote")) return 0xc4c4c4;
  for (int i = 1; i <= 6; i++) { char n[4] = {'h', '0' + i, 0}; if (tag_on(m, n)) return i >= 5 ? 0xcfcfcf : 0xffffff; }
  return 0xededed;
}

static void anchor_widget(MdState *m, GtkWidget *w, GtkTextTag *extra) {
  GtkTextIter end;
  gtk_text_buffer_get_end_iter(m->b, &end);
  int at = gtk_text_iter_get_offset(&end);
  GtkTextChildAnchor *a = gtk_text_buffer_create_child_anchor(m->b, &end);
  gtk_text_view_add_child_at_anchor(GTK_TEXT_VIEW(m->t->view), w, a);
  gtk_widget_show(w);
  tags_apply(m, at);
  if (extra) {
    GtkTextIter x, y;
    gtk_text_buffer_get_iter_at_offset(m->b, &x, at);
    gtk_text_buffer_get_end_iter(m->b, &y);
    gtk_text_buffer_apply_tag(m->b, extra, &x, &y);
  }
}

static void put_formula(MdState *m, const char *tex, int len, gboolean display) {
  if (m->cell) {
    char *mk = od_math_markup(tex, len);
    g_string_append_printf(m->cell, "<i>%s</i>", mk);
    g_free(mk);
    return;
  }
  if (m->in_img) { g_string_append_c(m->img_alt, '$'); g_string_append_len(m->img_alt, tex, len); g_string_append_c(m->img_alt, '$'); return; }
  MathRef *r = g_new0(MathRef, 1);
  r->scale = tags_scale(m);
  r->display = display;
  r->w = od_math_view_new(tex, len, display, text_px(m->t) * r->scale, tags_ink(m));
  g_ptr_array_add(m->t->maths, r);
  if (display) {
    newline(m);
    anchor_widget(m, r->w, gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(m->b), "center"));
    put(m, "\n", 1);
  } else {
    r->rise = gtk_text_buffer_create_tag(m->b, NULL, "rise", -od_math_view_descent(r->w) * PANGO_SCALE, NULL);
    anchor_widget(m, r->w, r->rise);
  }
  m->in_li_start = FALSE;
}

static void put_note(MdState *m, int n) {
  char num[16];
  g_snprintf(num, sizeof num, "%d", n);
  if (m->cell) { g_string_append_printf(m->cell, "<sup>%s</sup>", num); return; }
  GtkTextTag *tag = gtk_text_buffer_create_tag(m->b, NULL, NULL);
  g_object_set_data_full(G_OBJECT(tag), "od-url", g_strdup_printf("#fn-%d", n), g_free);
  g_ptr_array_add(m->tags, tag);
  tag_push(m, "sup");
  tag_push(m, "link");
  put(m, num, -1);
  tag_pop(m, "link");
  tag_pop(m, "sup");
  g_ptr_array_remove(m->tags, tag);
}

static const guint32 alert_ink[] = {0, 0x4493f8, 0x3fb950, 0xab7df8, 0xd29922, 0xf85149};

static void put_alert(MdState *m, int k) {
  static const char *const icons[] = {NULL, "info-circle", "bulb", "message-report", "alert-triangle", "alert-octagon"};
  static const char *const names[] = {NULL, N_("Примечание"), N_("Совет"), N_("Важно"), N_("Внимание"), N_("Осторожно")};
  if (k < 1 || k > 5 || m->cell) return;
  for (int i = m->open_panels->len - 1; i >= 0; i--) {
    Panel *p = m->open_panels->pdata[i];
    if (p->quote) { p->alert = k; break; }
  }
  GtkWidget *ic = od_icon_new(icons[k], (int)(16 * m->t->zoom));
  GtkCssProvider *css = gtk_css_provider_new();
  char *rule = g_strdup_printf("* { color: %s; }", od_theme_str(alert_ink[k]));
  gtk_css_provider_load_from_data(css, rule, -1, NULL);
  gtk_style_context_add_provider(gtk_widget_get_style_context(ic), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2);
  g_object_unref(css);
  g_free(rule);
  anchor_widget(m, ic, NULL);
  char tag[12];
  g_snprintf(tag, sizeof tag, "alert%d", k);
  tag_push(m, tag);
  put(m, "  ", 2);
  put(m, _(names[k]), -1);
  tag_pop(m, tag);
  put(m, "\xe2\x80\xa8", 3);
  m->alert = -2;
}

static void put_text(MdState *m, const char *s, int len) {
  int from = 0;
  for (int i = 0; i < len; i++) {
    int bytes, kind, v;
    if ((guchar)s[i] == 0xEE && i + 3 < len && (guchar)s[i + 1] == 0x80 && (guchar)s[i + 2] == 0x84 && s[i + 3] >= '1' && s[i + 3] <= '5') {
      if (i > from) { if (m->cell) cell_append(m, s + from, i - from); else put(m, s + from, i - from); }
      put_alert(m, s[i + 3] - '0');
      i += 3;
      from = i + 1;
      continue;
    }
    if ((guchar)s[i] == 0xEE && (v = od_md_mark_at(s + i, len - i, &bytes, &kind)) >= 0) {
      if (i > from) { if (m->cell) cell_append(m, s + from, i - from); else put(m, s + from, i - from); }
      if (kind == 'm' && m->maths && v < (int)m->maths->len) {
        OdMdMath *x = m->maths->pdata[v];
        put_formula(m, x->tex, -1, x->display);
      } else if (kind == 'n') put_note(m, v);
      i += bytes - 1;
      from = i + 1;
      continue;
    }
    if (s[i] == ':' && i + 2 < len) {
      int j = i + 1;
      while (j < len && j - i <= 40 && (g_ascii_isalnum(s[j]) || s[j] == '_' || s[j] == '+' || s[j] == '-')) j++;
      const char *e = j < len && s[j] == ':' ? od_md_emoji(s + i + 1, j - i - 1) : NULL;
      if (e) {
        if (i > from) { if (m->cell) cell_append(m, s + from, i - from); else put(m, s + from, i - from); }
        if (m->cell) g_string_append(m->cell, e); else put(m, e, -1);
        i = j;
        from = j + 1;
        continue;
      }
    }
  }
  if (len > from) { if (m->cell) cell_append(m, s + from, len - from); else put(m, s + from, len - from); }
}

static void put_image(MdState *m, const char *src, const char *alt, int want_w) {
  GdkPixbuf *pb = NULL;
  if (src && *src && !strstr(src, "://") && !g_str_has_prefix(src, "data:")) {
    char *bare = g_strndup(src, strcspn(src, "?#")), *unesc = g_uri_unescape_string(bare, NULL);
    const char *name = unesc ? unesc : bare;
    char *path = g_path_is_absolute(name) ? g_strdup(name) : g_build_filename(m->dir, name, NULL);
    int maxw = (int)(m->t->column * m->t->zoom);
    pb = gdk_pixbuf_new_from_file(path, NULL);
    if (pb) {
      int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
      int tw = want_w > 0 ? want_w : (int)(w * m->t->zoom);
      tw = MIN(tw, maxw);
      if (tw != w && w > 0) {
        GdkPixbuf *s = gdk_pixbuf_scale_simple(pb, MAX(1, tw), MAX(1, (int)((gint64)h * tw / w)), GDK_INTERP_BILINEAR);
        g_object_unref(pb);
        pb = s;
      }
    }
    g_free(path);
    g_free(unesc);
    g_free(bare);
  }
  if (pb) {
    GtkTextIter end;
    gtk_text_buffer_get_end_iter(m->b, &end);
    int at = gtk_text_iter_get_offset(&end);
    gtk_text_buffer_insert_pixbuf(m->b, &end, pb);
    tags_apply(m, at);
    g_object_unref(pb);
  } else {
    tag_push(m, "dim");
    char *a = g_strdup_printf("🖼 %s", alt && *alt ? alt : src ? src : "");
    put(m, a, -1);
    g_free(a);
    tag_pop(m, "dim");
  }
}

static char *html_attr(const char *tag, int len, const char *name) {
  char *t = g_strndup(tag, len), *r = NULL;
  size_t n = strlen(name);
  for (char *p = t; (p = strstr(p, name)); p += n) {
    if (p > t && (g_ascii_isalnum(p[-1]) || p[-1] == '-')) continue;
    char *q = p + n;
    while (*q == ' ') q++;
    if (*q != '=') continue;
    q++;
    while (*q == ' ') q++;
    char quote = (*q == '"' || *q == '\'') ? *q++ : 0;
    char *e = q;
    while (*e && (quote ? *e != quote : !g_ascii_isspace(*e) && *e != '>' && *e != '/')) e++;
    r = g_strndup(q, e - q);
    break;
  }
  g_free(t);
  return r;
}

static const struct { const char *html, *tag; } html_inline[] = {
  {"b", "b"}, {"strong", "b"}, {"i", "i"}, {"em", "i"}, {"cite", "i"}, {"u", "u"}, {"ins", "u"}, {"s", "s"},
  {"del", "s"}, {"strike", "s"}, {"code", "code"}, {"tt", "code"}, {"samp", "code"}, {"var", "i"}, {"kbd", "kbd"},
  {"sub", "sub"}, {"sup", "sup"}, {"mark", "mark"}, {"small", "small"}, {"big", "h5"}};

static void html_tag(MdState *m, const char *s, int n, gboolean block) {
  if (n < 3 || s[0] != '<' || s[1] == '!' || s[1] == '?') return;
  gboolean close = s[1] == '/';
  const char *a = s + (close ? 2 : 1), *z = a;
  while (z < s + n && (g_ascii_isalnum(*z))) z++;
  char *name = g_ascii_strdown(a, z - a);
  if (m->cell) {
    if (!strcmp(name, "br")) g_string_append_c(m->cell, '\n');
    else {
      static const char *ok[] = {"b", "i", "u", "s", "sub", "sup", "tt", "small", "big", NULL};
      const char *as = !strcmp(name, "strong") ? "b" : !strcmp(name, "em") ? "i" : !strcmp(name, "code") || !strcmp(name, "kbd") ? "tt"
                     : !strcmp(name, "del") ? "s" : g_strv_contains(ok, name) ? name : NULL;
      if (as) g_string_append_printf(m->cell, close ? "</%s>" : "<%s>", as);
    }
    g_free(name);
    return;
  }
  for (guint i = 0; i < G_N_ELEMENTS(html_inline); i++)
    if (!strcmp(name, html_inline[i].html)) {
      if (close) tag_pop(m, html_inline[i].tag); else tag_push(m, html_inline[i].tag);
      g_free(name);
      return;
    }
  if (!strcmp(name, "br")) put(m, block ? "\n" : " ", -1);
  else if (!strcmp(name, "a")) {
    if (close && m->html_link) { tag_pop(m, "link"); g_ptr_array_remove(m->tags, m->html_link); m->html_link = NULL; }
    else if (!close && !m->html_link) {
      char *href = html_attr(s, n, "href");
      if (href) {
        m->html_link = gtk_text_buffer_create_tag(m->b, NULL, NULL);
        g_object_set_data_full(G_OBJECT(m->html_link), "od-url", href, g_free);
        g_ptr_array_add(m->tags, m->html_link);
        tag_push(m, "link");
      }
    }
  } else if (!strcmp(name, "img")) {
    char *src = html_attr(s, n, "src"), *alt = html_attr(s, n, "alt"), *w = html_attr(s, n, "width");
    int want = w && !strchr(w, '%') ? atoi(w) : 0;
    put_image(m, src, alt, want > 0 ? (int)(want * m->t->zoom) : 0);
    g_free(src); g_free(alt); g_free(w);
  } else if (!strcmp(name, "hr")) put_rule(m);
  else if (block) {
    static const char *blocks[] = {"p", "div", "center", "section", "article", "header", "footer", "figure", "figcaption",
                                   "details", "summary", "ul", "ol", "li", "table", "tr", "blockquote", "pre", "dl", "dt", "dd",
                                   "h1", "h2", "h3", "h4", "h5", "h6", "picture", "nav", "main", "aside", NULL};
    if (g_strv_contains(blocks, name)) {
      newline(m);
      char *align = close ? NULL : html_attr(s, n, "align");
      gboolean heading = name[0] == 'h' && name[1] >= '1' && name[1] <= '6' && !name[2];
      if (!strcmp(name, "center") || (align && !g_ascii_strcasecmp(align, "center"))) {
        if (close) tag_pop(m, "center"); else tag_push(m, "center");
      } else if (close && (!strcmp(name, "p") || !strcmp(name, "div"))) tag_pop(m, "center");
      g_free(align);
      if (heading) { if (close) tag_pop(m, name); else tag_push(m, name); }
      if (!strcmp(name, "summary")) {
        if (close) tag_pop(m, "b"); else { tag_push(m, "b"); put(m, "▸ ", -1); }
      }
      if (!strcmp(name, "li") && !close) put(m, "•  ", -1);
    } else if ((!strcmp(name, "td") || !strcmp(name, "th")) && !close && !ends_with_newline(m->b)) put(m, "    ", -1);
  }
  g_free(name);
}

static void html_render(MdState *m, const char *s, gsize n) {
  const char *p = s, *e = s + n;
  GString *run = g_string_new(NULL);
  while (p < e) {
    if (*p == '<') {
      if (!strncmp(p, "<!--", 4)) { const char *c = g_strstr_len(p, e - p, "-->"); p = c ? c + 3 : e; continue; }
      const char *z = p + 1;
      while (z < e && *z != '>') z++;
      if (z < e && (g_ascii_isalpha(p[1]) || p[1] == '/')) {
        if (run->len) { put_text(m, run->str, run->len); g_string_truncate(run, 0); }
        html_tag(m, p, z + 1 - p, TRUE);
        p = z + 1;
        continue;
      }
    }
    if (*p == '&') {
      const char *z = p + 1;
      while (z < e && z - p < 12 && (g_ascii_isalnum(*z) || *z == '#')) z++;
      if (z < e && *z == ';') { char *ent = od_md_entity(p, z + 1 - p); g_string_append(run, ent); g_free(ent); p = z + 1; continue; }
    }
    if (g_ascii_isspace(*p)) {
      gboolean line_start = !run->len && ends_with_newline(m->b);
      if (!line_start && (!run->len || run->str[run->len - 1] != ' ')) g_string_append_c(run, ' ');
      p++;
      continue;
    }
    g_string_append_c(run, *p++);
  }
  if (run->len) put_text(m, run->str, run->len);
  g_string_free(run, TRUE);
  newline(m);
  static const char *opened[] = {"center", "b", "h1", "h2", "h3", "h4", "h5", "h6", "i", "code", "kbd", "sub", "sup", "mark", "s", "u", "small"};
  for (guint i = 0; i < G_N_ELEMENTS(opened); i++) while (tag_on(m, opened[i])) tag_pop(m, opened[i]);
  if (m->html_link) { tag_pop(m, "link"); g_ptr_array_remove(m->tags, m->html_link); m->html_link = NULL; }
}

static char *slug_of(const char *text) {
  GString *s = g_string_new(NULL);
  for (const char *p = text; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (g_unichar_isalnum(c) || c == '_' || c == '-') g_string_append_unichar(s, g_unichar_tolower(c));
    else if (c == ' ') g_string_append_c(s, '-');
  }
  return g_string_free(s, FALSE);
}

static void anchor_add(MdState *m, const char *name, int offset) {
  if (g_hash_table_contains(m->t->anchors, name)) return;
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(m->b, &it, offset);
  g_hash_table_insert(m->t->anchors, g_strdup(name), gtk_text_buffer_create_mark(m->b, NULL, &it, TRUE));
}

static const char *const hl_words =
  " if else elif for while do switch case default break continue return goto try catch except finally throw throws raise"
  " function func fn def lambda class struct enum union interface trait impl type typedef namespace module package import from"
  " export use using include require as in is not and or new delete this self super static const let var val mut pub private"
  " protected public final abstract virtual override async await yield with pass end then fi done esac local global extern"
  " inline volatile register unsigned signed void int char short long float double bool boolean string auto sizeof typeof"
  " instanceof true false null nil None True False undefined NULL select where order by group insert update values into create"
  " table drop alter join on match loop until unless begin elsif defer go chan map range when of echo ";

static int hl_comment(const char *lang) {
  static const char *const hash[] = {"py", "python", "sh", "bash", "zsh", "shell", "console", "yaml", "yml", "toml", "ruby", "rb", "r",
                                     "perl", "pl", "conf", "ini", "dockerfile", "makefile", "make", "cmake", "fish", "powershell", "ps1", "nix", "elixir", NULL};
  static const char *const dash[] = {"sql", "lua", "haskell", "hs", "elm", "ada", NULL};
  for (int i = 0; hash[i]; i++) if (!strcmp(lang, hash[i])) return 2;
  for (int i = 0; dash[i]; i++) if (!strcmp(lang, dash[i])) return 3 + (strcmp(lang, "sql") ? 0 : 8);
  if (!strcmp(lang, "html") || !strcmp(lang, "xml") || !strcmp(lang, "svg") || !strcmp(lang, "vue")) return 4;
  if (!strcmp(lang, "css") || !strcmp(lang, "scss") || !strcmp(lang, "less")) return 8;
  if (!strcmp(lang, "json") || !strcmp(lang, "diff")) return 0;
  return 1 + 8;
}

typedef struct { GtkTextBuffer *b; const char *p; int off; } HlAt;

static void hl_tag(HlAt *h, const char *tag, const char *a, const char *z) {
  h->off += g_utf8_pointer_to_offset(h->p, a);
  h->p = a;
  GtkTextIter x, y;
  gtk_text_buffer_get_iter_at_offset(h->b, &x, h->off);
  y = x;
  gtk_text_iter_forward_chars(&y, g_utf8_pointer_to_offset(a, z));
  gtk_text_buffer_apply_tag_by_name(h->b, tag, &x, &y);
}

static const char *hl_lex(GtkTextBuffer *b, const char *lang, int base, const char *text, const char *from, const char *stop) {
  int cm = hl_comment(lang);
  gboolean diff = !strcmp(lang, "diff"), ini = !strcmp(lang, "ini") || !strcmp(lang, "conf");
  gboolean words = strcmp(lang, "json") && !diff && cm != 4 && cm != 8;
  HlAt h = {b, text, base};
  const char *p = from;
  while (*p && p < stop) {
    const char *q = p;
    gboolean line0 = p == text || p[-1] == '\n';
    if (diff) {
      while (*q && *q != '\n') q++;
      const char *tag = !strncmp(p, "+++", 3) || !strncmp(p, "---", 3) || !strncmp(p, "@@", 2) || !strncmp(p, "diff ", 5) ? "hl-kw"
                      : *p == '+' ? "hl-str" : *p == '-' ? "hl-num" : NULL;
      if (tag && q > p) hl_tag(&h, tag, p, q);
      p = *q ? q + 1 : q;
      continue;
    }
    if (((cm & 7) == 1 && p[0] == '/' && p[1] == '/') || ((cm & 7) == 2 && p[0] == '#' && p[1] != '!' && p[1] != '{') ||
        ((cm & 7) == 3 && p[0] == '-' && p[1] == '-') || (ini && line0 && *p == ';')) {
      while (*q && *q != '\n') q++;
      hl_tag(&h, "hl-com", p, q);
    } else if ((cm & 8) && p[0] == '/' && p[1] == '*') {
      const char *e = strstr(p + 2, "*/");
      q = e ? e + 2 : p + strlen(p);
      hl_tag(&h, "hl-com", p, q);
    } else if (cm == 4 && !strncmp(p, "<!--", 4)) {
      const char *e = strstr(p + 4, "-->");
      q = e ? e + 3 : p + strlen(p);
      hl_tag(&h, "hl-com", p, q);
    } else if ((cm & 7) == 2 && (!strncmp(p, "\"\"\"", 3) || !strncmp(p, "'''", 3))) {
      char end[4] = {p[0], p[0], p[0], 0};
      const char *e = strstr(p + 3, end);
      q = e ? e + 3 : p + strlen(p);
      hl_tag(&h, "hl-str", p, q);
    } else if (*p == '"' || *p == '\'' || (*p == '`' && cm != 2)) {
      if (*p == '\'' && p > text && g_ascii_isalnum(p[-1])) { p++; continue; }
      char quote = *p;
      for (q = p + 1; *q && *q != quote && (*q != '\n' || quote == '`'); q++) if (*q == '\\' && q[1]) q++;
      if (*q == quote) q++;
      hl_tag(&h, "hl-str", p, q);
    } else if (g_ascii_isdigit(*p) && (p == text || !(g_ascii_isalnum(p[-1]) || p[-1] == '_'))) {
      while (g_ascii_isalnum(*q) || *q == '.' || *q == '_') q++;
      hl_tag(&h, "hl-num", p, q);
    } else if (words && (g_ascii_isalpha(*p) || *p == '_') && (p == text || !(g_ascii_isalnum(p[-1]) || p[-1] == '_' || p[-1] == '$'))) {
      while (g_ascii_isalnum(*q) || *q == '_') q++;
      if (q - p < 14) {
        char w[18];
        g_snprintf(w, sizeof w, " %.*s ", (int)(q - p), p);
        if (strstr(hl_words, w)) hl_tag(&h, "hl-kw", p, q);
      }
    } else if (ini && line0 && *p == '[') {
      while (*q && *q != '\n' && *q != ']') q++;
      if (*q == ']') q++;
      hl_tag(&h, "hl-kw", p, q);
    } else if (cm == 4 && *p == '<') {
      q = p + 1;
      if (*q == '/') q++;
      while (g_ascii_isalnum(*q) || *q == '-' || *q == ':') q++;
      if (q > p + 1) hl_tag(&h, "hl-kw", p, q);
      else q = p + 1;
    } else if (cm == 8 && *p == '#' && g_ascii_isxdigit(p[1])) {
      while (g_ascii_isalnum(*++q)) {}
      hl_tag(&h, "hl-num", p, q);
    }
    p = q > p ? q : g_utf8_next_char(p);
  }
  return p;
}

static void highlight_code(MdState *m) {
  if (!m->code_lang || !*m->code_lang || !strcmp(m->code_lang, "text") || !strcmp(m->code_lang, "txt") || !strcmp(m->code_lang, "plain")) return;
  GtkTextIter a, z;
  gtk_text_buffer_get_iter_at_offset(m->b, &a, m->code_start);
  gtk_text_buffer_get_end_iter(m->b, &z);
  char *text = gtk_text_buffer_get_text(m->b, &a, &z, TRUE);
  gsize n = strlen(text);
  if (n <= 200000) hl_lex(m->b, m->code_lang, m->code_start, text, text, text + n);
  g_free(text);
}

#define CODE_MAX (1u << 20)

static const char *code_lang_of(const char *path, const char *text) {
  static const struct { const char *ext, *lang; } map[] = {
    {"c", "c"}, {"h", "c"}, {"cc", "c"}, {"cpp", "c"}, {"cxx", "c"}, {"hpp", "c"}, {"hh", "c"}, {"hxx", "c"}, {"m", "c"}, {"mm", "c"},
    {"cs", "c"}, {"java", "c"}, {"kt", "c"}, {"kts", "c"}, {"scala", "c"}, {"swift", "c"}, {"dart", "c"}, {"go", "c"}, {"rs", "c"},
    {"js", "c"}, {"mjs", "c"}, {"cjs", "c"}, {"jsx", "c"}, {"ts", "c"}, {"tsx", "c"}, {"php", "c"}, {"groovy", "c"}, {"gradle", "c"},
    {"vala", "c"}, {"zig", "c"}, {"glsl", "c"}, {"proto", "c"}, {"jsonc", "c"}, {"json5", "c"},
    {"py", "python"}, {"pyw", "python"}, {"pyi", "python"}, {"rb", "ruby"}, {"sh", "sh"}, {"bash", "sh"}, {"zsh", "sh"}, {"ksh", "sh"},
    {"fish", "fish"}, {"pl", "perl"}, {"pm", "perl"}, {"r", "r"}, {"lua", "lua"}, {"sql", "sql"}, {"hs", "haskell"}, {"ps1", "ps1"},
    {"nix", "nix"}, {"ex", "elixir"}, {"exs", "elixir"}, {"cmake", "cmake"}, {"mk", "make"},
    {"json", "json"}, {"yaml", "yaml"}, {"yml", "yaml"}, {"toml", "toml"}, {"ini", "ini"}, {"cfg", "ini"}, {"conf", "ini"},
    {"properties", "ini"}, {"desktop", "ini"}, {"service", "ini"}, {"css", "css"}, {"scss", "css"}, {"less", "css"},
    {"html", "html"}, {"htm", "html"}, {"xhtml", "html"}, {"xml", "html"}, {"svg", "html"}, {"xsl", "html"}, {"xsd", "html"},
    {"plist", "html"}, {"vue", "html"}, {"diff", "diff"}, {"patch", "diff"}};
  char *base = g_path_get_basename(path);
  const char *lang = NULL;
  if (!strcmp(base, "Makefile") || !strcmp(base, "makefile") || !strcmp(base, "GNUmakefile")) lang = "make";
  else if (!strcmp(base, "Dockerfile") || g_str_has_prefix(base, "Dockerfile.")) lang = "dockerfile";
  else if (!strcmp(base, "CMakeLists.txt")) lang = "cmake";
  g_free(base);
  if (lang) return lang;
  char *ext = od_ext(path);
  for (guint i = 0; i < G_N_ELEMENTS(map) && !lang; i++) if (!strcmp(ext, map[i].ext)) lang = map[i].lang;
  g_free(ext);
  if (lang || !text || strncmp(text, "#!", 2)) return lang;
  const char *e = strchr(text, '\n');
  char *first = g_strndup(text, e ? (gsize)(e - text) : strlen(text));
  if (strstr(first, "python")) lang = "python";
  else if (strstr(first, "node") || strstr(first, "deno")) lang = "c";
  else if (strstr(first, "perl")) lang = "perl";
  else if (strstr(first, "ruby")) lang = "ruby";
  else if (strstr(first, "lua")) lang = "lua";
  else if (strstr(first, "fish")) lang = "fish";
  else if (strstr(first, "sh")) lang = "sh";
  g_free(first);
  return lang;
}

static const char *const hl_names[] = {"hl-kw", "hl-str", "hl-num", "hl-com"};

static void code_untag(TextDoc *t, GtkTextIter *a, GtkTextIter *z) {
  for (guint i = 0; i < G_N_ELEMENTS(hl_names); i++) gtk_text_buffer_remove_tag_by_name(t->buf, hl_names[i], a, z);
}

static void code_stop(TextDoc *t) {
  if (t->code_idle) g_source_remove(t->code_idle);
  t->code_idle = 0;
  g_clear_pointer(&t->code_text, g_free);
}

static gboolean code_step(gpointer data) {
  TextDoc *t = data;
  const char *was = t->code_p;
  t->code_p = hl_lex(t->buf, t->lang, t->code_off, t->code_p, t->code_p, t->code_p + 64 * 1024);
  t->code_off += g_utf8_pointer_to_offset(was, t->code_p);
  if (*t->code_p) return G_SOURCE_CONTINUE;
  t->code_idle = 0;
  g_clear_pointer(&t->code_text, g_free);
  return G_SOURCE_REMOVE;
}

static gboolean code_on(TextDoc *t) {
  return t->lang && !t->md && !t->folded && gtk_text_buffer_get_char_count(t->buf) <= (int)CODE_MAX;
}

static void code_colour_all(TextDoc *t) {
  code_stop(t);
  if (t->code_a) { gtk_text_buffer_delete_mark(t->buf, t->code_a); gtk_text_buffer_delete_mark(t->buf, t->code_z); t->code_a = t->code_z = NULL; }
  GtkTextIter a, z;
  gtk_text_buffer_get_bounds(t->buf, &a, &z);
  code_untag(t, &a, &z);
  if (!code_on(t)) return;
  t->code_text = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
  t->code_p = t->code_text;
  t->code_off = 0;
  if (code_step(t)) t->code_idle = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE + 20, code_step, t, NULL);
}

static void code_touch(TextDoc *t, GtkTextIter *a, GtkTextIter *z) {
  if (!t->lang || t->md || t->loading) return;
  if (!t->code_a) {
    t->code_a = gtk_text_buffer_create_mark(t->buf, NULL, a, TRUE);
    t->code_z = gtk_text_buffer_create_mark(t->buf, NULL, z, FALSE);
    return;
  }
  GtkTextIter x, y;
  gtk_text_buffer_get_iter_at_mark(t->buf, &x, t->code_a);
  gtk_text_buffer_get_iter_at_mark(t->buf, &y, t->code_z);
  if (gtk_text_iter_compare(a, &x) < 0) gtk_text_buffer_move_mark(t->buf, t->code_a, a);
  if (gtk_text_iter_compare(z, &y) > 0) gtk_text_buffer_move_mark(t->buf, t->code_z, z);
}

static gboolean in_long_token(GtkTextIter *it) {
  GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(gtk_text_iter_get_buffer(it));
  return gtk_text_iter_has_tag(it, gtk_text_tag_table_lookup(tt, "hl-com")) || gtk_text_iter_has_tag(it, gtk_text_tag_table_lookup(tt, "hl-str"));
}

static gboolean code_redo(gpointer data) {
  TextDoc *t = data;
  t->code_timer = 0;
  if (!t->code_a) return G_SOURCE_REMOVE;
  if (t->code_idle || !code_on(t)) { code_colour_all(t); return G_SOURCE_REMOVE; }
  GtkTextIter a, z, end;
  gtk_text_buffer_get_iter_at_mark(t->buf, &a, t->code_a);
  gtk_text_buffer_get_iter_at_mark(t->buf, &z, t->code_z);
  gtk_text_buffer_delete_mark(t->buf, t->code_a);
  gtk_text_buffer_delete_mark(t->buf, t->code_z);
  t->code_a = t->code_z = NULL;
  gtk_text_iter_set_line_offset(&a, 0);
  gtk_text_iter_backward_line(&a);
  GtkTextIter before = a;
  if (gtk_text_iter_backward_char(&before) && in_long_token(&before)) {
    GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(t->buf);
    GtkTextTag *tag = gtk_text_iter_has_tag(&before, gtk_text_tag_table_lookup(tt, "hl-com")) ? gtk_text_tag_table_lookup(tt, "hl-com") : gtk_text_tag_table_lookup(tt, "hl-str");
    if (!gtk_text_iter_starts_tag(&before, tag)) gtk_text_iter_backward_to_tag_toggle(&before, tag);
    a = before;
  }
  gtk_text_iter_forward_line(&z);
  if (!gtk_text_iter_ends_line(&z)) gtk_text_iter_forward_to_line_end(&z);
  gtk_text_buffer_get_end_iter(t->buf, &end);
  char *text = gtk_text_buffer_get_text(t->buf, &a, &end, TRUE);
  int base = gtk_text_iter_get_offset(&a);
  for (int round = 0; round < 8; round++) {
    gtk_text_buffer_get_iter_at_offset(t->buf, &a, base);
    code_untag(t, &a, &z);
    int zo = gtk_text_iter_get_offset(&z);
    const char *stop = g_utf8_offset_to_pointer(text, zo - base);
    const char *p = hl_lex(t->buf, t->lang, base, text, text, stop);
    int po = base + g_utf8_pointer_to_offset(text, p);
    if (po > zo) { gtk_text_buffer_get_iter_at_offset(t->buf, &z, po); continue; }
    if (!gtk_text_iter_is_end(&z) && in_long_token(&z)) {
      GtkTextIter q = z;
      gtk_text_iter_forward_char(&q);
      GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(t->buf);
      gtk_text_iter_forward_to_tag_toggle(&q, gtk_text_tag_table_lookup(tt, "hl-com"));
      GtkTextIter r = z;
      gtk_text_iter_forward_char(&r);
      gtk_text_iter_forward_to_tag_toggle(&r, gtk_text_tag_table_lookup(tt, "hl-str"));
      z = gtk_text_iter_compare(&q, &r) > 0 ? q : r;
      if (!gtk_text_iter_ends_line(&z)) gtk_text_iter_forward_to_line_end(&z);
      continue;
    }
    break;
  }
  g_free(text);
  return G_SOURCE_REMOVE;
}

static int md_enter_block(MD_BLOCKTYPE type, void *detail, void *ud) {
  MdState *m = ud;
  if (m->math_fence || m->mermaid) return 0;
  switch (type) {
  case MD_BLOCK_H: {
    char name[8];
    g_snprintf(name, sizeof name, "h%u", ((MD_BLOCK_H_DETAIL *)detail)->level);
    newline(m);
    m->h_start = end_offset(m);
    tag_push(m, name);
    break;
  }
  case MD_BLOCK_P:
    if (!m->list_depth) { newline(m); tag_push(m, "p"); }
    else if (!m->in_li_start) {
      newline(m);
      int *paras = &g_array_index(m->li_paras, int, m->li_paras->len - 1);
      if ((*paras)++) {
        char name[8];
        g_snprintf(name, sizeof name, "lic%d", MIN(m->list_depth, 6));
        tag_push(m, name);
      }
    } else g_array_index(m->li_paras, int, m->li_paras->len - 1)++;
    break;
  case MD_BLOCK_QUOTE:
    newline(m);
    tag_push(m, m->quote_depth == 0 ? "quote" : m->quote_depth == 1 ? "quote2" : "quote3");
    panel_begin(m, TRUE);
    break;
  case MD_BLOCK_CODE: {
    MD_BLOCK_CODE_DETAIL *c = detail;
    if (c->lang.size == 4 && !g_ascii_strncasecmp(c->lang.text, "math", 4)) { m->math_fence = g_string_new(NULL); break; }
    if (c->lang.size == 7 && !g_ascii_strncasecmp(c->lang.text, "mermaid", 7) && !m->mermaid_raw) { m->mermaid = g_string_new(NULL); break; }
    newline(m);
    panel_begin(m, FALSE);
    g_free(m->code_lang);
    m->code_lang = NULL;
    if (c->lang.size) {
      char *l = g_ascii_strdown(c->lang.text, MIN(c->lang.size, 24));
      l[strcspn(l, " {,")] = 0;
      m->code_lang = l;
    }
    if (m->list_depth) { char name[12]; g_snprintf(name, sizeof name, "prein%d", MIN(m->list_depth, 6)); tag_push(m, name); }
    tag_push(m, "pre-edge"); put(m, " \n", 2); tag_pop(m, "pre-edge");
    tag_push(m, "pre");
    m->code_start = end_offset(m);
    break;
  }
  case MD_BLOCK_HTML: newline(m); m->html = g_string_new(NULL); break;
  case MD_BLOCK_UL:
  case MD_BLOCK_OL: {
    int start = type == MD_BLOCK_OL ? (int)((MD_BLOCK_OL_DETAIL *)detail)->start : -1;
    m->tight = type == MD_BLOCK_OL ? ((MD_BLOCK_OL_DETAIL *)detail)->is_tight : ((MD_BLOCK_UL_DETAIL *)detail)->is_tight;
    g_array_append_val(m->ol_index, start);
    int zero = 0;
    g_array_append_val(m->li_paras, zero);
    m->list_depth++;
    newline(m);
    break;
  }
  case MD_BLOCK_LI: {
    MD_BLOCK_LI_DETAIL *li = detail;
    newline(m);
    g_array_index(m->li_paras, int, m->li_paras->len - 1) = 0;
    if (m->foot) { char id[16]; g_snprintf(id, sizeof id, "fn-%d", ++m->foot_n); anchor_add(m, id, end_offset(m)); }
    char name[8];
    g_snprintf(name, sizeof name, "li%d", MIN(m->list_depth, 6));
    tag_push(m, name);
    tag_push(m, m->tight ? "tight" : "p");
    int *idx = &g_array_index(m->ol_index, int, m->ol_index->len - 1);
    char marker[32];
    if (li->is_task) g_snprintf(marker, sizeof marker, "%s\t", (li->task_mark == 'x' || li->task_mark == 'X') ? "☑" : "☐");
    else if (*idx >= 0) g_snprintf(marker, sizeof marker, "%d.\t", (*idx)++);
    else g_snprintf(marker, sizeof marker, "%s\t", m->list_depth == 1 ? "•" : m->list_depth == 2 ? "◦" : "▪");
    tag_push(m, "bullet");
    put(m, marker, -1);
    tag_pop(m, "bullet");
    if (li->is_task && (li->task_mark == 'x' || li->task_mark == 'X')) tag_push(m, "task-done");
    m->in_li_start = TRUE;
    break;
  }
  case MD_BLOCK_HR: put_rule(m); break;
  case MD_BLOCK_TABLE:
    m->grid = gtk_grid_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(m->grid), "od-md-table");
    m->row = 0;
    m->cols = 0;
    break;
  case MD_BLOCK_THEAD: m->head = 1; break;
  case MD_BLOCK_TBODY: m->head = 0; break;
  case MD_BLOCK_TR: m->col = 0; break;
  case MD_BLOCK_TH:
  case MD_BLOCK_TD:
    m->cell = g_string_new(NULL);
    m->align = ((MD_BLOCK_TD_DETAIL *)detail)->align;
    break;
  default: break;
  }
  return 0;
}

static gboolean on_cell_link(GtkLabel *l, const char *uri, TextDoc *t);
static void table_fit(GtkWidget *grid, GdkRectangle *a, GtkWidget *sw);

static int md_text(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *ud);
static int md_leave_block(MD_BLOCKTYPE type, void *detail, void *ud) {
  MdState *m = ud;
  if ((m->math_fence || m->mermaid) && type != MD_BLOCK_CODE) return 0;
  switch (type) {
  case MD_BLOCK_H: {
    char name[8];
    g_snprintf(name, sizeof name, "h%u", ((MD_BLOCK_H_DETAIL *)detail)->level);
    GtkTextIter a, z;
    gtk_text_buffer_get_iter_at_offset(m->b, &a, m->h_start);
    gtk_text_buffer_get_end_iter(m->b, &z);
    char *words = gtk_text_buffer_get_text(m->b, &a, &z, FALSE), *slug = slug_of(words);
    int used = GPOINTER_TO_INT(g_hash_table_lookup(m->slugs, slug));
    char *id = used ? g_strdup_printf("%s-%d", slug, used) : g_strdup(slug);
    g_hash_table_insert(m->slugs, g_strdup(slug), GINT_TO_POINTER(used + 1));
    anchor_add(m, id, m->h_start);
    g_free(id); g_free(slug); g_free(words);
    put(m, "\n", 1);
    tag_pop(m, name);
    break;
  }
  case MD_BLOCK_P:
    if (m->foot_now) {
      m->foot_now = FALSE;
      m->foot = TRUE;
      tag_pop(m, "p");
      put_rule(m);
      tag_push(m, "foot");
      break;
    }
    if (!m->list_depth) { if (!ends_with_newline(m->b)) put(m, "\n", 1); tag_pop(m, "p"); }
    else for (int i = 1; i <= 6; i++) { char name[8]; g_snprintf(name, sizeof name, "lic%d", i); tag_pop(m, name); }
    m->in_li_start = FALSE;
    break;
  case MD_BLOCK_QUOTE:
    newline(m);
    tag_pop(m, m->quote_depth <= 1 ? "quote" : m->quote_depth == 2 ? "quote2" : "quote3");
    panel_end(m);
    gap(m);
    break;
  case MD_BLOCK_CODE:
    if (m->math_fence) {
      GString *f = m->math_fence;
      m->math_fence = NULL;
      newline(m);
      if (!m->list_depth) tag_push(m, "p");
      put_formula(m, f->str, f->len, TRUE);
      if (!m->list_depth) tag_pop(m, "p");
      g_string_free(f, TRUE);
      break;
    }
    char *mermaid_note = NULL;
    if (m->mermaid) {
      GString *f = m->mermaid;
      m->mermaid = NULL;
      int why, line;
      GtkWidget *w = od_mermaid_view_new(f->str, f->len, text_px(m->t), &why, &line);
      if (w) {
        MathRef *r = g_new0(MathRef, 1);
        r->w = w;
        r->scale = 1;
        r->display = TRUE;
        g_ptr_array_add(m->t->maths, r);
        newline(m);
        anchor_widget(m, w, gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(m->b), "center"));
        put(m, "\n", 1);
        tag_push(m, "gap"); put(m, " \n", 2); tag_pop(m, "gap");
        g_string_free(f, TRUE);
        break;
      }
      m->mermaid_raw = TRUE;
      md_enter_block(MD_BLOCK_CODE, detail, ud);
      md_text(MD_TEXT_CODE, f->str, f->len, ud);
      m->mermaid_raw = FALSE;
      mermaid_note = od_mermaid_why(why, line);
      g_string_free(f, TRUE);
    }
    highlight_code(m);
    tag_pop(m, "pre");
    tag_push(m, "pre-edge"); put(m, " \n", 2); tag_pop(m, "pre-edge");
    for (int i = 1; i <= 6; i++) { char name[12]; g_snprintf(name, sizeof name, "prein%d", i); tag_pop(m, name); }
    panel_end(m);
    if (mermaid_note) { tag_push(m, "foot"); put(m, mermaid_note, -1); put(m, "\n", 1); tag_pop(m, "foot"); g_free(mermaid_note); }
    tag_push(m, "gap"); put(m, " \n", 2); tag_pop(m, "gap");
    break;
  case MD_BLOCK_HTML:
    if (m->html) { html_render(m, m->html->str, m->html->len); g_string_free(m->html, TRUE); m->html = NULL; }
    if (!m->list_depth && !m->quote_depth) { tag_push(m, "gap"); put(m, " \n", 2); tag_pop(m, "gap"); }
    break;
  case MD_BLOCK_UL:
  case MD_BLOCK_OL:
    g_array_set_size(m->ol_index, m->ol_index->len - 1);
    g_array_set_size(m->li_paras, m->li_paras->len - 1);
    m->list_depth--;
    if (!m->list_depth) { tag_push(m, "tight"); newline(m); tag_pop(m, "tight"); gap(m); }
    break;
  case MD_BLOCK_LI: {
    char name[8];
    g_snprintf(name, sizeof name, "li%d", MIN(m->list_depth, 6));
    newline(m);
    tag_pop(m, "task-done");
    tag_pop(m, m->tight ? "tight" : "p");
    tag_pop(m, name);
    m->in_li_start = FALSE;
    break;
  }
  case MD_BLOCK_TH:
  case MD_BLOCK_TD: {
    GtkWidget *l = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(l), m->cell->str);
    if (!*gtk_label_get_text(GTK_LABEL(l)) && m->cell->len) gtk_label_set_text(GTK_LABEL(l), m->cell->str);
    gtk_label_set_line_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_line_wrap_mode(GTK_LABEL(l), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 48);
    gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_widget_set_can_focus(l, FALSE);
    g_signal_connect(l, "button-press-event", G_CALLBACK(on_cell_press), m->t);
    g_signal_connect(l, "activate-link", G_CALLBACK(on_cell_link), m->t);
    gtk_label_set_xalign(GTK_LABEL(l), m->align == MD_ALIGN_CENTER ? 0.5 : m->align == MD_ALIGN_RIGHT ? 1 : 0);
    GtkStyleContext *sc = gtk_widget_get_style_context(l);
    gtk_style_context_add_provider(sc, GTK_STYLE_PROVIDER(m->t->css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
    gtk_style_context_add_class(sc, "od-md-cell");
    if (type == MD_BLOCK_TH) gtk_style_context_add_class(sc, "od-md-head");
    else if (m->row % 2 == 0) gtk_style_context_add_class(sc, "od-md-alt");
    gtk_grid_attach(GTK_GRID(m->grid), l, m->col++, m->row, 1, 1);
    m->cols = MAX(m->cols, m->col);
    g_string_free(m->cell, TRUE);
    m->cell = NULL;
    break;
  }
  case MD_BLOCK_TR: m->row++; break;
  case MD_BLOCK_TABLE: {
    static const char *corner[] = {"od-md-tl", "od-md-tr", "od-md-bl", "od-md-br"};
    for (int k = 0; k < 4; k++) {
      GtkWidget *c = gtk_grid_get_child_at(GTK_GRID(m->grid), k % 2 ? m->cols - 1 : 0, k < 2 ? 0 : m->row - 1);
      if (c) gtk_style_context_add_class(gtk_widget_get_style_context(c), corner[k]);
    }
    for (int c = 0; c < m->cols; c++) {
      for (int r = 0; r < m->row; r++) {
        GtkWidget *w = gtk_grid_get_child_at(GTK_GRID(m->grid), c, r);
        if (!w) continue;
        if (c == m->cols - 1) gtk_style_context_add_class(gtk_widget_get_style_context(w), "od-md-last-col");
        if (r == m->row - 1) gtk_style_context_add_class(gtk_widget_get_style_context(w), "od-md-last-row");
      }
    }
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_AUTOMATIC, GTK_POLICY_EXTERNAL);
    gtk_style_context_add_class(gtk_widget_get_style_context(sw), "od-md-table-scroll");
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_set_valign(m->grid, GTK_ALIGN_START);
    gtk_widget_set_halign(m->grid, GTK_ALIGN_START);
    gtk_box_pack_start(GTK_BOX(box), m->grid, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(sw), box);
    g_signal_connect(m->grid, "size-allocate", G_CALLBACK(table_fit), sw);
    gtk_widget_set_size_request(sw, m->t->column, -1);
    g_ptr_array_add(m->t->wide, sw);
    tag_push(m, "p");
    column_child(m, sw);
    tag_pop(m, "p");
    gap(m);
    m->grid = NULL;
    break;
  }
  default: break;
  }
  return 0;
}

static const char *span_tag(MD_SPANTYPE type) {
  switch (type) {
  case MD_SPAN_EM: return "i";
  case MD_SPAN_STRONG: return "b";
  case MD_SPAN_CODE: return "code";
  case MD_SPAN_DEL: return "s";
  case MD_SPAN_U: return "u";
  case MD_SPAN_MARK: return "mark";
  default: return NULL;
  }
}

static int md_enter_span(MD_SPANTYPE type, void *detail, void *ud) {
  MdState *m = ud;
  if (m->cell) {
    if (type == MD_SPAN_A) {
      MD_SPAN_A_DETAIL *a = detail;
      char *href = g_strndup(a->href.text, a->href.size), *esc = g_markup_escape_text(href, -1);
      g_string_append_printf(m->cell, "<a href=\"%s\">", esc);
      g_free(esc);
      g_free(href);
      return 0;
    }
    if (type == MD_SPAN_CODE) { g_string_append_printf(m->cell, "<span font_family=\"monospace\" background=\"%s\">", od_theme_str(0x1c1c1c)); return 0; }
    static const char *open[] = {[MD_SPAN_EM] = "<i>", [MD_SPAN_STRONG] = "<b>", [MD_SPAN_DEL] = "<s>", [MD_SPAN_U] = "<u>"};
    if (type < G_N_ELEMENTS(open) && open[type]) g_string_append(m->cell, open[type]);
    return 0;
  }
  if (type == MD_SPAN_A) {
    MD_SPAN_A_DETAIL *a = detail;
    GtkTextTag *tag = gtk_text_buffer_create_tag(m->b, NULL, NULL);
    g_object_set_data_full(G_OBJECT(tag), "od-url", g_strndup(a->href.text, a->href.size), g_free);
    g_ptr_array_add(m->tags, tag);
    tag_push(m, "link");
    return 0;
  }
  if (type == MD_SPAN_IMG) {
    MD_SPAN_IMG_DETAIL *img = detail;
    m->in_img = TRUE;
    m->img_alt = g_string_new(NULL);
    m->img_src = g_strndup(img->src.text, img->src.size);
    return 0;
  }
  const char *t = span_tag(type);
  if (t) tag_push(m, t);
  return 0;
}

static int md_leave_span(MD_SPANTYPE type, void *detail, void *ud) {
  MdState *m = ud;
  if (m->cell) {
    if (type == MD_SPAN_A) { g_string_append(m->cell, "</a>"); return 0; }
    if (type == MD_SPAN_CODE) { g_string_append(m->cell, "</span>"); return 0; }
    static const char *close[] = {[MD_SPAN_EM] = "</i>", [MD_SPAN_STRONG] = "</b>", [MD_SPAN_DEL] = "</s>", [MD_SPAN_U] = "</u>"};
    if (type < G_N_ELEMENTS(close) && close[type]) g_string_append(m->cell, close[type]);
    return 0;
  }
  if (type == MD_SPAN_A) {
    tag_pop(m, "link");
    if (m->tags->len) g_ptr_array_remove_index(m->tags, m->tags->len - 1);
    return 0;
  }
  if (type == MD_SPAN_IMG) {
    m->in_img = FALSE;
    put_image(m, m->img_src, m->img_alt->str, 0);
    g_string_free(m->img_alt, TRUE);
    g_clear_pointer(&m->img_src, g_free);
    return 0;
  }
  const char *t = span_tag(type);
  if (t) tag_pop(m, t);
  return 0;
}

static int md_text(MD_TEXTTYPE type, const MD_CHAR *text, MD_SIZE size, void *ud) {
  MdState *m = ud;
  if (m->math_fence) { g_string_append_len(m->math_fence, text, size); return 0; }
  if (m->mermaid) { if (m->mermaid->len < (1u << 20)) g_string_append_len(m->mermaid, text, size); return 0; }
  if (m->html) { g_string_append_len(m->html, text, size); return 0; }
  if (m->in_img) { g_string_append_len(m->img_alt, text, size); return 0; }
  if (m->cell) {
    if (type == MD_TEXT_ENTITY) { char *e = od_md_entity(text, size); cell_append(m, e, -1); g_free(e); }
    else if (type == MD_TEXT_BR || type == MD_TEXT_SOFTBR) g_string_append_c(m->cell, type == MD_TEXT_BR ? '\n' : ' ');
    else if (type == MD_TEXT_HTML) html_tag(m, text, size, FALSE);
    else if (type == MD_TEXT_NORMAL) put_text(m, text, size);
    else cell_append(m, text, size);
    return 0;
  }
  switch (type) {
  case MD_TEXT_BR: put(m, " ", -1); break;
  case MD_TEXT_SOFTBR: if (m->alert == -2) m->alert = 0; else put(m, " ", 1); break;
  case MD_TEXT_ENTITY: { char *e = od_md_entity(text, size); put(m, e, -1); g_free(e); break; }
  case MD_TEXT_NULLCHAR: put(m, "\xEF\xBF\xBD", 3); break;
  case MD_TEXT_HTML: html_tag(m, text, size, FALSE); break;
  case MD_TEXT_NORMAL:
    if (size == 3 && !memcmp(text, "\xEE\x80\x83", 3)) { m->foot_now = TRUE; break; }
    put_text(m, text, size);
    break;
  default: put(m, text, size); break;
  }
  m->in_li_start = FALSE;
  return 0;
}

static void panel_free(gpointer p) { g_free(p);  }

static void clear_wide(TextDoc *t) {
  find_stale(t);
  g_ptr_array_set_size(t->wide, 0);
  for (guint i = 0; i < t->panels->len; i++) {
    Panel *p = t->panels->pdata[i];
    if (p->a) gtk_text_buffer_delete_mark(t->buf, p->a);
    if (p->z) gtk_text_buffer_delete_mark(t->buf, p->z);
  }
  g_ptr_array_set_size(t->panels, 0);
  g_ptr_array_set_size(t->maths, 0);
  GHashTableIter it;
  gpointer v;
  g_hash_table_iter_init(&it, t->anchors);
  while (g_hash_table_iter_next(&it, NULL, &v)) gtk_text_buffer_delete_mark(t->buf, v);
  g_hash_table_remove_all(t->anchors);
}

static void put_front_matter(MdState *m, const char *src, gsize len) {
  char *body = g_strndup(src + 4, len > 8 ? len - 8 : 0);
  char **lines = g_strsplit(body, "\n", -1);
  GPtrArray *keys = g_ptr_array_new_with_free_func(g_free), *vals = g_ptr_array_new_with_free_func(g_free);
  for (char **l = lines; *l; l++) {
    char *colon = strchr(*l, ':');
    if (**l && !g_ascii_isspace(**l) && **l != '-' && **l != '#' && colon && keys->len < 40) {
      g_ptr_array_add(keys, g_strstrip(g_strndup(*l, colon - *l)));
      g_ptr_array_add(vals, g_strstrip(g_strdup(colon + 1)));
    } else if (vals->len && **l && **l != '#') {
      char *v = vals->pdata[vals->len - 1], *item = g_strstrip(g_strdup(*l));
      char *n = g_strdup_printf("%s%s%s", v, *v ? ", " : "", item[0] == '-' ? g_strchug(item + 1) : item);
      g_free(item);
      vals->pdata[vals->len - 1] = n;
      g_free(v);
    }
  }
  g_strfreev(lines);
  g_free(body);
  if (keys->len) {
    md_enter_block(MD_BLOCK_TABLE, NULL, m);
    for (int r = 0; r < 2; r++) {
      md_enter_block(r ? MD_BLOCK_TBODY : MD_BLOCK_THEAD, NULL, m);
      md_enter_block(MD_BLOCK_TR, NULL, m);
      for (guint i = 0; i < keys->len; i++) {
        MD_BLOCK_TD_DETAIL d = {MD_ALIGN_DEFAULT};
        m->cell = g_string_new(NULL);
        m->align = MD_ALIGN_DEFAULT;
        const char *v = (r ? vals : keys)->pdata[i];
        cell_append(m, v, -1);
        md_leave_block(r ? MD_BLOCK_TD : MD_BLOCK_TH, &d, m);
      }
      md_leave_block(MD_BLOCK_TR, NULL, m);
    }
    md_leave_block(MD_BLOCK_TABLE, NULL, m);
  }
  g_ptr_array_unref(keys);
  g_ptr_array_unref(vals);
}

static void render_markdown(TextDoc *t) {
  t->loading = TRUE;
  drop_mark(t);
  gtk_text_buffer_set_text(t->buf, "", 0);
  clear_wide(t);
  ensure_tags(t->buf);
  MdState m = {0};
  m.t = t;
  m.b = t->buf;
  m.tags = g_ptr_array_new();
  m.ol_index = g_array_new(FALSE, FALSE, sizeof(int));
  m.li_paras = g_array_new(FALSE, FALSE, sizeof(int));
  m.open_panels = g_ptr_array_new();
  m.slugs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  m.dir = g_path_get_dirname(t->doc->path);
  gsize fm = od_md_front_matter(t->source);
  char *notes = od_md_footnotes(t->source + fm);
  const char *text = notes ? notes : t->source + fm;
  char *alerts = od_md_alerts(text);
  if (alerts) text = alerts;
  GPtrArray *maths = NULL;
  char *prepared = od_md_math_prepare(text, &maths);
  if (prepared) text = prepared;
  m.maths = maths;
  if (fm) put_front_matter(&m, t->source, fm);
  MD_PARSER p = {0};
  p.flags = MD_FLAG_TABLES | MD_FLAG_STRIKETHROUGH | MD_FLAG_TASKLISTS | MD_FLAG_PERMISSIVEURLAUTOLINKS |
            MD_FLAG_PERMISSIVEWWWAUTOLINKS | MD_FLAG_PERMISSIVEEMAILAUTOLINKS | MD_FLAG_UNDERLINE * 0;
  p.enter_block = md_enter_block;
  p.leave_block = md_leave_block;
  p.enter_span = md_enter_span;
  p.leave_span = md_leave_span;
  p.text = md_text;
  md_parse(text, strlen(text), &p, &m);
  GtkTextIter a, z;
  gtk_text_buffer_get_end_iter(t->buf, &z);
  a = z;
  while (gtk_text_iter_backward_char(&a) && gtk_text_iter_get_char(&a) == '\n') {}
  if (!gtk_text_iter_is_end(&a)) gtk_text_iter_forward_char(&a);
  gtk_text_buffer_delete(t->buf, &a, &z);
  gtk_text_buffer_get_start_iter(t->buf, &a);
  gtk_text_buffer_place_cursor(t->buf, &a);
  if (m.math_fence) g_string_free(m.math_fence, TRUE);
  if (m.mermaid) g_string_free(m.mermaid, TRUE);
  if (m.html) g_string_free(m.html, TRUE);
  g_ptr_array_free(m.tags, TRUE);
  g_ptr_array_free(m.open_panels, TRUE);
  g_array_free(m.ol_index, TRUE);
  g_array_free(m.li_paras, TRUE);
  g_hash_table_unref(m.slugs);
  g_free(m.code_lang);
  g_free(alerts);
  if (maths) g_ptr_array_unref(maths);
  g_free(prepared);
  g_free(notes);
  g_free(m.dir);
  t->loading = FALSE;
}

static gboolean table_fit_now(gpointer data) {
  GtkWidget *sw = data, *grid = g_object_get_data(G_OBJECT(sw), "od-grid");
  if (grid && gtk_widget_get_mapped(sw)) {
    int h = gtk_widget_get_allocated_height(grid);
    if (gtk_scrolled_window_get_min_content_height(GTK_SCROLLED_WINDOW(sw)) != h) {
      gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), -1);
      gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(sw), h);
      gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sw), h);
    }
  }
  g_object_set_data(G_OBJECT(sw), "od-fit", NULL);
  g_object_unref(sw);
  return G_SOURCE_REMOVE;
}

static void table_fit(GtkWidget *grid, GdkRectangle *a, GtkWidget *sw) {
  if (gtk_scrolled_window_get_min_content_height(GTK_SCROLLED_WINDOW(sw)) == a->height || g_object_get_data(G_OBJECT(sw), "od-fit")) return;
  g_object_set_data(G_OBJECT(sw), "od-grid", grid);
  g_object_set_data(G_OBJECT(sw), "od-fit", GINT_TO_POINTER(1));
  g_idle_add(table_fit_now, g_object_ref(sw));
}

static void highlight_source(TextDoc *t) {
  if (!t->md || !t->editing || t->preview) return;
  GtkTextIter a, z;
  gtk_text_buffer_get_bounds(t->buf, &a, &z);
  const char *names[] = {"sh1", "sh2", "sh3", "smark", "sbold", "sital", "scode", "slink", "squote", "sfence", "smath"};
  GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(t->buf);
  for (guint i = 0; i < G_N_ELEMENTS(names); i++)
    gtk_text_buffer_remove_tag(t->buf, gtk_text_tag_table_lookup(tt, names[i]), &a, &z);
  char *text = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
  static GRegex *re_bold, *re_ital, *re_code, *re_link;
  if (!re_bold) {
    re_bold = g_regex_new("(\\*\\*|__)(?=\\S)(.+?)(?<=\\S)\\1", G_REGEX_OPTIMIZE, 0, NULL);
    re_ital = g_regex_new("(?<![*_\\w])([*_])(?=\\S)([^*_\\n]+?)(?<=\\S)\\1(?![*_\\w])", G_REGEX_OPTIMIZE, 0, NULL);
    re_code = g_regex_new("`[^`\\n]+`", G_REGEX_OPTIMIZE, 0, NULL);
    re_link = g_regex_new("!?\\[[^\\]\\n]*\\]\\([^)\\n]*\\)|https?://\\S+", G_REGEX_OPTIMIZE, 0, NULL);
  }
  gboolean fence = FALSE;
  int line_off = 0;
  for (char *line = text; line;) {
    char *nl = strchr(line, '\n');
    int blen = nl ? nl - line : (int)strlen(line);
    int clen = g_utf8_strlen(line, blen);
    char *l = g_strndup(line, blen);
    GtkTextIter ls, le;
    gtk_text_buffer_get_iter_at_offset(t->buf, &ls, line_off);
    gtk_text_buffer_get_iter_at_offset(t->buf, &le, line_off + clen);
    const char *s = l;
    while (*s == ' ') s++;
    if (g_str_has_prefix(s, "```") || g_str_has_prefix(s, "~~~")) {
      gtk_text_buffer_apply_tag_by_name(t->buf, "sfence", &ls, &le);
      gtk_text_buffer_apply_tag_by_name(t->buf, "smark", &ls, &le);
      fence = !fence;
    } else if (fence) {
      gtk_text_buffer_apply_tag_by_name(t->buf, "sfence", &ls, &le);
    } else {
      int hashes = 0;
      while (s[hashes] == '#') hashes++;
      if (hashes && hashes <= 6 && (s[hashes] == ' ' || !s[hashes])) {
        gtk_text_buffer_apply_tag_by_name(t->buf, hashes == 1 ? "sh1" : hashes == 2 ? "sh2" : "sh3", &ls, &le);
        GtkTextIter me;
        gtk_text_buffer_get_iter_at_offset(t->buf, &me, line_off + g_utf8_strlen(l, s - l) + hashes);
        gtk_text_buffer_apply_tag_by_name(t->buf, "smark", &ls, &me);
      } else if (*s == '>') {
        gtk_text_buffer_apply_tag_by_name(t->buf, "squote", &ls, &le);
      }
      const char *p = s;
      int mlen = 0;
      if ((p[0] == '-' || p[0] == '*' || p[0] == '+') && p[1] == ' ') mlen = 2;
      else if (g_ascii_isdigit(p[0])) { while (g_ascii_isdigit(p[mlen])) mlen++; if (p[mlen] == '.' && p[mlen + 1] == ' ') mlen += 2; else mlen = 0; }
      if (mlen) {
        if (g_str_has_prefix(p + mlen, "[ ] ") || g_str_has_prefix(p + mlen, "[x] ")) mlen += 4;
        GtkTextIter ms, me;
        int o = line_off + g_utf8_strlen(l, s - l);
        gtk_text_buffer_get_iter_at_offset(t->buf, &ms, o);
        gtk_text_buffer_get_iter_at_offset(t->buf, &me, o + mlen);
        gtk_text_buffer_apply_tag_by_name(t->buf, "smark", &ms, &me);
      }
      struct { GRegex *re; const char *tag; gboolean marks; } rules[] = {
        {re_bold, "sbold", TRUE}, {re_ital, "sital", TRUE}, {re_code, "scode", FALSE}, {re_link, "slink", FALSE}};
      for (guint r = 0; r < G_N_ELEMENTS(rules); r++) {
        GMatchInfo *mi;
        g_regex_match(rules[r].re, l, 0, &mi);
        while (g_match_info_matches(mi)) {
          int bs, be;
          g_match_info_fetch_pos(mi, 0, &bs, &be);
          GtkTextIter x, y;
          gtk_text_buffer_get_iter_at_offset(t->buf, &x, line_off + g_utf8_strlen(l, bs));
          gtk_text_buffer_get_iter_at_offset(t->buf, &y, line_off + g_utf8_strlen(l, be));
          gtk_text_buffer_apply_tag_by_name(t->buf, rules[r].tag, &x, &y);
          if (rules[r].marks) {
            int ms, me;
            g_match_info_fetch_pos(mi, 1, &ms, &me);
            int ml = me - ms;
            GtkTextIter x2 = x, y2 = y;
            gtk_text_iter_forward_chars(&x2, ml);
            gtk_text_iter_backward_chars(&y2, ml);
            gtk_text_buffer_apply_tag_by_name(t->buf, "smark", &x, &x2);
            gtk_text_buffer_apply_tag_by_name(t->buf, "smark", &y2, &y);
          }
          g_match_info_next(mi, NULL);
        }
        g_match_info_free(mi);
      }
    }
    g_free(l);
    line_off += clen + (nl ? 1 : 0);
    line = nl ? nl + 1 : NULL;
  }
  GPtrArray *maths = NULL;
  char *prep = strlen(text) < (4u << 20) ? od_md_math_prepare(text, &maths) : NULL;
  for (guint i = 0; maths && i < maths->len; i++) {
    OdMdMath *x = maths->pdata[i];
    GtkTextIter ma, mz;
    gtk_text_buffer_get_iter_at_offset(t->buf, &ma, g_utf8_pointer_to_offset(text, text + x->a));
    gtk_text_buffer_get_iter_at_offset(t->buf, &mz, g_utf8_pointer_to_offset(text, text + x->z));
    gtk_text_buffer_apply_tag_by_name(t->buf, "smath", &ma, &mz);
  }
  if (maths) g_ptr_array_unref(maths);
  g_free(prep);
  g_free(text);
}

static gboolean hl_timeout(gpointer data) {
  TextDoc *t = data;
  t->hl_timer = 0;
  highlight_source(t);
  return G_SOURCE_REMOVE;
}

static int column_px(TextDoc *t) {
  int w = od_setting_int("doc_width", 1);
  return w == 3 ? G_MAXINT / 4 : (int)(t->column * t->zoom * (w == 0 ? .8 : w == 2 ? 1.3 : 1));
}

static gboolean relook(gpointer w) {
  TextDoc *t = g_object_get_data(G_OBJECT(w), "od-text");
  if (t) { tint_tags(t->buf); apply_css(t); t->last_width = 0; gtk_widget_queue_resize(w); }
  return G_SOURCE_REMOVE;
}
static void on_look(GtkWidget *w, TextDoc *t) {
  if (t->look == od_theme_age()) return;
  t->look = od_theme_age();
  g_idle_add_full(G_PRIORITY_HIGH_IDLE, relook, g_object_ref(w), g_object_unref);
}

static int marker_w(TextDoc *t) { return (int)(26 * t->zoom); }
static int list_x(TextDoc *t, int level) { return t->margin + 4 + level * (int)(22 * t->zoom) + marker_w(t); }

static void relayout(TextDoc *t, int width) {
  int col = column_px(t);
  int margin = MAX(28, (width - col) / 2);
  int inner = MAX(200, width - 2 * margin);
  t->margin = margin;
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(t->view), margin);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(t->view), margin);
  GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(t->buf);
  int z = (int)(22 * t->zoom), mw = marker_w(t);
  PangoTabArray *tabs = pango_tab_array_new_with_positions(1, TRUE, PANGO_TAB_LEFT, mw);
  for (int i = 1; i <= 6; i++) {
    char name[12];
    g_snprintf(name, sizeof name, "li%d", i);
    g_object_set(gtk_text_tag_table_lookup(tt, name), "left-margin", margin + 4 + i * z, "indent", -mw, "tabs", tabs, NULL);
    g_snprintf(name, sizeof name, "lic%d", i);
    g_object_set(gtk_text_tag_table_lookup(tt, name), "left-margin", list_x(t, i), NULL);
    g_snprintf(name, sizeof name, "prein%d", i);
    g_object_set(gtk_text_tag_table_lookup(tt, name), "left-margin", list_x(t, i) + 18, NULL);
  }
  pango_tab_array_free(tabs);
  g_object_set(gtk_text_tag_table_lookup(tt, "quote"), "left-margin", margin + z, "right-margin", margin + 12, NULL);
  g_object_set(gtk_text_tag_table_lookup(tt, "quote2"), "left-margin", margin + 2 * z, NULL);
  g_object_set(gtk_text_tag_table_lookup(tt, "quote3"), "left-margin", margin + 3 * z, NULL);
  g_object_set(gtk_text_tag_table_lookup(tt, "pre"), "left-margin", margin + 18, "right-margin", margin + 18, NULL);
  g_object_set(gtk_text_tag_table_lookup(tt, "sup"), "rise", (int)(6 * t->zoom) * PANGO_SCALE, NULL);
  g_object_set(gtk_text_tag_table_lookup(tt, "sub"), "rise", -(int)(3 * t->zoom) * PANGO_SCALE, NULL);
  for (guint i = 0; i < t->wide->len; i++)
    gtk_widget_set_size_request(t->wide->pdata[i], inner, GTK_IS_DRAWING_AREA(t->wide->pdata[i]) ? (int)(24 * t->zoom) : -1);
  for (guint i = 0; t->maths && i < t->maths->len; i++) {
    MathRef *r = t->maths->pdata[i];
    if (!r->display || od_mermaid_view_fit(r->w, inner - 8)) continue;
    int h;
    gtk_widget_get_size_request(r->w, NULL, &h);
    gtk_widget_set_size_request(r->w, MIN(od_math_view_width(r->w), inner - 8), h);
  }
}

static void on_size(GtkWidget *w, GdkRectangle *a, TextDoc *t) {
  if (a->width == t->last_width) return;
  t->last_width = a->width;
  relayout(t, a->width);
}

static gboolean draw_panels(GtkWidget *w, cairo_t *cr, TextDoc *t) {
  if (!t->panels->len || (t->editing && !t->preview)) return FALSE;
  int width = gtk_widget_get_allocated_width(w);
  GdkRectangle vis;
  gtk_text_view_get_visible_rect(GTK_TEXT_VIEW(w), &vis);
  for (guint i = 0; i < t->panels->len; i++) {
    Panel *p = t->panels->pdata[i];
    if (!p->a || !p->z) continue;
    GtkTextIter a, z;
    gtk_text_buffer_get_iter_at_mark(t->buf, &a, p->a);
    gtk_text_buffer_get_iter_at_mark(t->buf, &z, p->z);
    if (gtk_text_iter_get_offset(&z) > gtk_text_iter_get_offset(&a)) gtk_text_iter_backward_char(&z);
    int y0, h0, y1, h1;
    gtk_text_view_get_line_yrange(GTK_TEXT_VIEW(w), &a, &y0, &h0);
    gtk_text_view_get_line_yrange(GTK_TEXT_VIEW(w), &z, &y1, &h1);
    if (y1 + h1 < vis.y || y0 > vis.y + vis.height) continue;
    int wx, wy0, wy1;
    gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_WIDGET, 0, y0, &wx, &wy0);
    gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_WIDGET, 0, y1 + h1, &wx, &wy1);
    double x = t->margin, wd = width - 2 * t->margin, r = 8;
    double top = wy0, ht = wy1 - wy0;
    if (p->quote && p->alert > 0 && p->alert <= 5) {
      od_src_hex(cr, alert_ink[p->alert], 0.07);
      cairo_rectangle(cr, x + (MIN(p->depth, 3) - 1) * (int)(22 * t->zoom), top, wd - (MIN(p->depth, 3) - 1) * (int)(22 * t->zoom), ht);
      cairo_fill(cr);
      od_src_hex(cr, alert_ink[p->alert], 1);
      cairo_rectangle(cr, x + (MIN(p->depth, 3) - 1) * (int)(22 * t->zoom), top, 3, ht);
      cairo_fill(cr);
    } else if (p->quote) {
      if (p->depth <= 1) {
        od_src(cr, 1, 0.035);
        cairo_rectangle(cr, x, top, wd, ht);
        cairo_fill(cr);
      }
      od_src(cr, 1, 0.28);
      cairo_rectangle(cr, x + (MIN(p->depth, 3) - 1) * (int)(22 * t->zoom), top, 3, ht);
      cairo_fill(cr);
    } else {
      if (p->indent) {
        x = list_x(t, p->indent);
        wd = width - t->margin - x;
      }
      x = floor(x) + .5, top = floor(top) + .5, wd = floor(wd) - 1, ht = floor(ht) - 1;
      cairo_new_sub_path(cr);
      cairo_arc(cr, x + wd - r, top + r, r, -G_PI / 2, 0);
      cairo_arc(cr, x + wd - r, top + ht - r, r, 0, G_PI / 2);
      cairo_arc(cr, x + r, top + ht - r, r, G_PI / 2, G_PI);
      cairo_arc(cr, x + r, top + r, r, G_PI, 3 * G_PI / 2);
      cairo_close_path(cr);
      od_src(cr, 1, 0.05);
      cairo_fill_preserve(cr);
      od_src(cr, 1, 0.08);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
    }
  }
  return FALSE;
}

static const char *url_at(TextDoc *t, int x, int y) {
  int bx, by;
  gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(t->view), GTK_TEXT_WINDOW_WIDGET, x, y, &bx, &by);
  GtkTextIter it;
  if (!gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(t->view), &it, bx, by)) return NULL;
  GSList *tags = gtk_text_iter_get_tags(&it);
  const char *url = NULL;
  for (GSList *l = tags; l && !url; l = l->next) url = g_object_get_data(l->data, "od-url");
  g_slist_free(tags);
  return url;
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *e, TextDoc *t) {
  if (t->editing && !t->preview) return FALSE;
  GdkWindow *win = gtk_text_view_get_window(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_TEXT);
  const char *url = url_at(t, e->x, e->y);
  GdkCursor *c = gdk_cursor_new_from_name(gtk_widget_get_display(w), url ? "pointer" : "text");
  gdk_window_set_cursor(win, c);
  g_object_unref(c);
  return FALSE;
}

static void go_anchor(TextDoc *t, const char *name) {
  char *un = g_uri_unescape_string(name, NULL), *low = g_utf8_strdown(un ? un : name, -1);
  GtkTextMark *mk = g_hash_table_lookup(t->anchors, low);
  if (!mk) { char *s = g_strdelimit(g_strdup(low), " ", '-'); mk = g_hash_table_lookup(t->anchors, s); g_free(s); }
  if (mk) gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(t->view), mk, 0, TRUE, 0, 0.05);
  g_free(low);
  g_free(un);
}

static gboolean on_cell_link(GtkLabel *l, const char *uri, TextDoc *t) {
  if (uri[0] == '#') { go_anchor(t, uri + 1); return TRUE; }
  if (strstr(uri, "://") || g_str_has_prefix(uri, "mailto:")) { od_open_link(GTK_WIDGET(l), uri); return TRUE; }
  od_toast(GTK_WIDGET(l), _("Такую ссылку Docs не открывает"));
  return TRUE;
}

static gboolean on_release(GtkWidget *w, GdkEventButton *e, TextDoc *t) {
  if (e->button != 1 || (t->editing && !t->preview)) return FALSE;
  GtkTextIter a, z;
  if (gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) return FALSE;
  const char *url = url_at(t, e->x, e->y);
  if (!url) return FALSE;
  if (url[0] == '#') { go_anchor(t, url + 1); return TRUE; }
  if (strstr(url, "://") || g_str_has_prefix(url, "mailto:")) { od_open_link(w, url); return TRUE; }
  char *dir = g_path_get_dirname(t->doc->path), *bare = g_strndup(url, strcspn(url, "#?")), *un = g_uri_unescape_string(bare, NULL), *p = g_build_filename(dir, un ? un : bare, NULL);
  GtkWidget *top = gtk_widget_get_toplevel(w);
  if (g_file_test(p, G_FILE_TEST_IS_REGULAR) && od_shell_backend_for(p)) od_shell_open(top, p);
  else od_toast(w, _("Такую ссылку Docs не открывает"));
  g_free(p); g_free(un); g_free(bare); g_free(dir);
  return TRUE;
}

static void current_lines(TextDoc *t, GtkTextIter *a, GtkTextIter *z) {
  gtk_text_buffer_get_selection_bounds(t->buf, a, z);
  gtk_text_iter_set_line_offset(a, 0);
  if (!gtk_text_iter_ends_line(z)) gtk_text_iter_forward_to_line_end(z);
}

static void begin(TextDoc *t) { gtk_text_buffer_begin_user_action(t->buf); }
static void end(TextDoc *t) {
  gtk_text_buffer_end_user_action(t->buf);
  gtk_widget_grab_focus(t->view);
}

static void replace_range(TextDoc *t, GtkTextIter *a, GtkTextIter *z, const char *text) {
  int off = gtk_text_iter_get_offset(a);
  gtk_text_buffer_delete(t->buf, a, z);
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(t->buf, &it, off);
  gtk_text_buffer_insert(t->buf, &it, text, -1);
}

static void wrap_inline(TextDoc *t, const char *mark) {
  GtkTextIter a, z;
  begin(t);
  int ml = strlen(mark);
  if (gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) {
    char *sel = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
    int sl = strlen(sel);
    int off = gtk_text_iter_get_offset(&a);
    char *repl;
    if (sl >= 2 * ml && g_str_has_prefix(sel, mark) && g_str_has_suffix(sel, mark)) repl = g_strndup(sel + ml, sl - 2 * ml);
    else repl = g_strconcat(mark, sel, mark, NULL);
    replace_range(t, &a, &z, repl);
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(t->buf, &s, off);
    gtk_text_buffer_get_iter_at_offset(t->buf, &e, off + g_utf8_strlen(repl, -1));
    gtk_text_buffer_select_range(t->buf, &s, &e);
    g_free(repl);
    g_free(sel);
  } else {
    gtk_text_buffer_get_iter_at_mark(t->buf, &a, gtk_text_buffer_get_insert(t->buf));
    int off = gtk_text_iter_get_offset(&a);
    char *pair = g_strconcat(mark, mark, NULL);
    gtk_text_buffer_insert(t->buf, &a, pair, -1);
    g_free(pair);
    gtk_text_buffer_get_iter_at_offset(t->buf, &a, off + ml);
    gtk_text_buffer_place_cursor(t->buf, &a);
  }
  end(t);
}

static void line_prefix(TextDoc *t, int kind) {
  GtkTextIter a, z;
  current_lines(t, &a, &z);
  char *text = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
  char **lines = g_strsplit(text, "\n", -1);
  GString *out = g_string_new(NULL);
  static GRegex *strip;
  if (!strip) strip = g_regex_new("^(\\s*)(#{1,6} |> |[-*+] \\[[ xX]\\] |[-*+] |\\d+[.)] )", 0, 0, NULL);
  gboolean all = TRUE;
  for (int i = 0; lines[i]; i++) {
    const char *l = lines[i];
    gboolean has = kind == 'b' ? (g_str_has_prefix(l, "- ") && !g_str_has_prefix(l, "- [")) :
                   kind == 't' ? g_str_has_prefix(l, "- [") :
                   kind == 'q' ? g_str_has_prefix(l, "> ") :
                   kind == 'n' ? (g_ascii_isdigit(l[0]) && strstr(l, ". ") != NULL) : FALSE;
    if (!has && (*l || !lines[1])) all = FALSE;
  }
  for (int i = 0, n = 1; lines[i]; i++) {
    char *bare = g_regex_replace(strip, lines[i], -1, 0, "\\1", 0, NULL);
    if (i) g_string_append_c(out, '\n');
    if (!*bare && lines[1]) { g_free(bare); continue; }
    if (!all) {
      if (kind >= 1 && kind <= 3) for (int k = 0; k < kind; k++) g_string_append_c(out, '#');
      if (kind >= 1 && kind <= 3) g_string_append_c(out, ' ');
      if (kind == 'b') g_string_append(out, "- ");
      if (kind == 't') g_string_append(out, "- [ ] ");
      if (kind == 'q') g_string_append(out, "> ");
      if (kind == 'n') g_string_append_printf(out, "%d. ", n++);
    }
    g_string_append(out, bare);
    g_free(bare);
  }
  begin(t);
  replace_range(t, &a, &z, out->str);
  end(t);
  g_string_free(out, TRUE);
  g_strfreev(lines);
  g_free(text);
}

static gboolean continue_list(TextDoc *t) {
  GtkTextIter cur, ls;
  gtk_text_buffer_get_iter_at_mark(t->buf, &cur, gtk_text_buffer_get_insert(t->buf));
  ls = cur;
  gtk_text_iter_set_line_offset(&ls, 0);
  char *line = gtk_text_buffer_get_text(t->buf, &ls, &cur, TRUE);
  static GRegex *re;
  if (!re) re = g_regex_new("^(\\s*)([-*+] \\[[ xX]\\] |[-*+] |(\\d+)([.)]) |> )", 0, 0, NULL);
  GMatchInfo *mi;
  gboolean handled = FALSE;
  if (g_regex_match(re, line, 0, &mi)) {
    char *whole = g_match_info_fetch(mi, 0), *indent = g_match_info_fetch(mi, 1), *marker = g_match_info_fetch(mi, 2);
    char *num = g_match_info_fetch(mi, 3), *delim = g_match_info_fetch(mi, 4);
    begin(t);
    if (!strcmp(whole, line)) {
      gtk_text_buffer_delete(t->buf, &ls, &cur);
    } else {
      char *next;
      if (num && *num) next = g_strdup_printf("\n%s%d%s ", indent, atoi(num) + 1, delim);
      else if (g_str_has_prefix(marker + 1, " [")) next = g_strdup_printf("\n%s%c [ ] ", indent, marker[0]);
      else next = g_strdup_printf("\n%s%s", indent, marker);
      gtk_text_buffer_insert(t->buf, &cur, next, -1);
      g_free(next);
    }
    end(t);
    gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(t->view), gtk_text_buffer_get_insert(t->buf));
    handled = TRUE;
    g_free(whole); g_free(indent); g_free(marker); g_free(num); g_free(delim);
  }
  g_match_info_free(mi);
  g_free(line);
  return handled;
}

static void insert_link(TextDoc *t) {
  char *url = od_prompt(t->view, _("Ссылка"), "https://");
  if (!url) return;
  GtkTextIter a, z;
  begin(t);
  if (gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) {
    char *sel = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
    char *md = g_strdup_printf("[%s](%s)", sel, url);
    replace_range(t, &a, &z, md);
    g_free(md); g_free(sel);
  } else {
    gtk_text_buffer_get_iter_at_mark(t->buf, &a, gtk_text_buffer_get_insert(t->buf));
    char *md = g_strdup_printf("[%s](%s)", _("текст ссылки"), url);
    gtk_text_buffer_insert(t->buf, &a, md, -1);
    g_free(md);
  }
  end(t);
  g_free(url);
}

static void insert_block(TextDoc *t, const char *block) {
  GtkTextIter it;
  begin(t);
  gtk_text_buffer_get_iter_at_mark(t->buf, &it, gtk_text_buffer_get_insert(t->buf));
  if (!gtk_text_iter_starts_line(&it)) { gtk_text_iter_forward_to_line_end(&it); gtk_text_buffer_insert(t->buf, &it, "\n", -1); }
  gtk_text_buffer_insert(t->buf, &it, block, -1);
  end(t);
}

static void on_bold(GtkWidget *b, TextDoc *t) { wrap_inline(t, "**"); }
static void on_italic(GtkWidget *b, TextDoc *t) { wrap_inline(t, "*"); }
static void on_strike(GtkWidget *b, TextDoc *t) { wrap_inline(t, "~~"); }
static void on_link(GtkWidget *b, TextDoc *t) { insert_link(t); }
static void on_bullets(GtkWidget *b, TextDoc *t) { line_prefix(t, 'b'); }
static void on_numbers(GtkWidget *b, TextDoc *t) { line_prefix(t, 'n'); }
static void on_tasks(GtkWidget *b, TextDoc *t) { line_prefix(t, 't'); }
static void on_quote(GtkWidget *b, TextDoc *t) { line_prefix(t, 'q'); }
static void on_table(GtkWidget *b, TextDoc *t) {
  insert_block(t, _("| Столбец 1 | Столбец 2 | Столбец 3 |\n| --- | --- | --- |\n|  |  |  |\n|  |  |  |\n"));
}
static void on_hr(GtkWidget *b, TextDoc *t) { insert_block(t, "\n---\n\n"); }

static void on_code_smart(GtkWidget *b, TextDoc *t) {
  GtkTextIter a, z;
  if (gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) {
    char *sel = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
    gboolean lines = strchr(sel, '\n') != NULL;
    g_free(sel);
    if (!lines) { wrap_inline(t, "`"); return; }
    current_lines(t, &a, &z);
    char *text = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE), *block;
    if (g_str_has_prefix(text, "```") && g_str_has_suffix(text, "```") && strlen(text) >= 7) {
      const char *in = strchr(text, '\n');
      char *e = strrchr(text, '\n');
      block = in && e && e > in ? g_strndup(in + 1, e - in - 1) : g_strdup(text);
    } else block = g_strdup_printf("```\n%s\n```", text);
    begin(t);
    replace_range(t, &a, &z, block);
    end(t);
    g_free(block);
    g_free(text);
    return;
  }
  gtk_text_buffer_get_iter_at_mark(t->buf, &a, gtk_text_buffer_get_insert(t->buf));
  z = a;
  gtk_text_iter_set_line_offset(&a, 0);
  if (!gtk_text_iter_ends_line(&z)) gtk_text_iter_forward_to_line_end(&z);
  char *line = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
  gboolean empty = !*g_strstrip(line);
  g_free(line);
  if (!empty) { wrap_inline(t, "`"); return; }
  begin(t);
  int off = gtk_text_iter_get_offset(&a);
  gtk_text_buffer_delete(t->buf, &a, &z);
  gtk_text_buffer_get_iter_at_offset(t->buf, &a, off);
  gtk_text_buffer_insert(t->buf, &a, "```\n\n```", -1);
  gtk_text_buffer_get_iter_at_offset(t->buf, &a, off + 4);
  gtk_text_buffer_place_cursor(t->buf, &a);
  end(t);
}

static void on_math(GtkWidget *b, TextDoc *t) {
  GtkTextIter a, z;
  if (gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) {
    char *sel = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
    gboolean lines = strchr(sel, '\n') != NULL;
    g_free(sel);
    if (!lines) {
      while (gtk_text_iter_compare(&a, &z) < 0 && g_unichar_isspace(gtk_text_iter_get_char(&a))) gtk_text_iter_forward_char(&a);
      GtkTextIter p = z;
      while (gtk_text_iter_compare(&a, &z) < 0 && gtk_text_iter_backward_char(&p) && g_unichar_isspace(gtk_text_iter_get_char(&p))) z = p;
      if (gtk_text_iter_compare(&a, &z) < 0) gtk_text_buffer_select_range(t->buf, &a, &z);
      wrap_inline(t, "$");
      return;
    }
    current_lines(t, &a, &z);
    char *text = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE), *block;
    if (g_str_has_prefix(text, "$$\n") && g_str_has_suffix(text, "\n$$") && strlen(text) >= 6) block = g_strndup(text + 3, strlen(text) - 6);
    else block = g_strdup_printf("$$\n%s\n$$", text);
    begin(t);
    replace_range(t, &a, &z, block);
    end(t);
    g_free(block);
    g_free(text);
    return;
  }
  gtk_text_buffer_get_iter_at_mark(t->buf, &a, gtk_text_buffer_get_insert(t->buf));
  z = a;
  gtk_text_iter_set_line_offset(&a, 0);
  if (!gtk_text_iter_ends_line(&z)) gtk_text_iter_forward_to_line_end(&z);
  char *line = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
  gboolean empty = !*g_strstrip(line);
  g_free(line);
  if (!empty) { wrap_inline(t, "$"); return; }
  begin(t);
  int off = gtk_text_iter_get_offset(&a);
  gtk_text_buffer_delete(t->buf, &a, &z);
  gtk_text_buffer_get_iter_at_offset(t->buf, &a, off);
  gtk_text_buffer_insert(t->buf, &a, "$$\n\n$$", -1);
  gtk_text_buffer_get_iter_at_offset(t->buf, &a, off + 3);
  gtk_text_buffer_place_cursor(t->buf, &a);
  end(t);
}

static void on_image(GtkWidget *b, TextDoc *t) {
  GtkWidget *top = gtk_widget_get_toplevel(t->view);
  GtkFileChooserNative *n = gtk_file_chooser_native_new(_("Вставить изображение"), GTK_IS_WINDOW(top) ? GTK_WINDOW(top) : NULL,
                                                        GTK_FILE_CHOOSER_ACTION_OPEN, _("Открыть"), _("Отмена"));
  GtkFileFilter *f = gtk_file_filter_new();
  gtk_file_filter_set_name(f, _("Изображения"));
  gtk_file_filter_add_mime_type(f, "image/png"); gtk_file_filter_add_mime_type(f, "image/jpeg");
  gtk_file_filter_add_mime_type(f, "image/gif"); gtk_file_filter_add_mime_type(f, "image/webp"); gtk_file_filter_add_mime_type(f, "image/svg+xml");
  gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(n), f);
  char *dir = g_path_get_dirname(t->doc->path);
  gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(n), dir);
  char *path = NULL;
  if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(n)) == GTK_RESPONSE_ACCEPT) path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(n));
  g_object_unref(n);
  if (path) {
    char *in = g_strconcat(dir, G_DIR_SEPARATOR_S, NULL), *name = g_path_get_basename(path), *dot = strrchr(name, '.');
    const char *rel = g_str_has_prefix(path, in) ? path + strlen(in) : path;
    if (dot && dot != name) *dot = 0;
    for (char *c = name; *c; c++) if (*c == '[' || *c == ']') *c = ' ';
    char *md = strpbrk(rel, " ()<>") ? g_strdup_printf("![%s](<%s>)", name, rel) : g_strdup_printf("![%s](%s)", name, rel);
    GtkTextIter a, z;
    begin(t);
    if (gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) gtk_text_buffer_delete(t->buf, &a, &z);
    gtk_text_buffer_get_iter_at_mark(t->buf, &a, gtk_text_buffer_get_insert(t->buf));
    gtk_text_buffer_insert(t->buf, &a, md, -1);
    end(t);
    g_free(md); g_free(name); g_free(in); g_free(path);
  }
  g_free(dir);
}

static gboolean set_format(TextDoc *t, int index, int crlf , gboolean chain, GError **error) {
  char *old = fmt_now(t);
  const char *enc = index >= 0 ? formats[index].enc : t->encoding;
  gboolean bom = index >= 0 ? formats[index].bom : t->bom;
  if (crlf < 0) crlf = t->crlf;
  char *new = g_strdup_printf("%s|%d|%d", enc ? enc : "", bom, crlf);
  gboolean ok = TRUE;
  if (strcmp(old, new)) {
    if (enc) {
      GtkTextIter a, z;
      gtk_text_buffer_get_bounds(t->buf, &a, &z);
      char *text = !in_source(t) ? g_strdup(t->source) : gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
      gsize len = 0;
      char *test = g_convert(text, -1, enc, "UTF-8", NULL, &len, NULL);
      ok = test != NULL;
      g_free(test);
      g_free(text);
      if (!ok) g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("В кодировке %s нет некоторых букв этого текста"), formats[index].label);
    }
    if (ok) {
      Edit *e = g_new0(Edit, 1);
      e->text = g_strdup("");
      e->fmt_old = g_strdup(old);
      e->fmt_new = g_strdup(new);
      e->chain = chain;
      g_ptr_array_set_size(t->redo, 0);
      g_ptr_array_add(t->undo, e);
      trim_undo(t);
      fmt_set(t, new);
      sync_undo(t);
      od_doc_set_modified(t->doc, TRUE);
    }
  }
  g_free(old);
  g_free(new);
  return ok;
}

static void format_pick(GtkWidget *row, TextDoc *t) {
  int i = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "od-format")), crlf = -1;
  if (i >= 100) { crlf = i - 100; i = -1; }
  GError *e = NULL;
  if (!set_format(t, i, crlf, FALSE, &e)) { od_toast(t->view, e->message); g_error_free(e); }
}

static void format_heading(GtkWidget *pop, const char *text) {
  GtkWidget *l = gtk_label_new(NULL);
  char *m = g_markup_printf_escaped("<span size=\"small\" alpha=\"60%%\">%s</span>", text);
  gtk_label_set_markup(GTK_LABEL(l), m);
  g_free(m);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  g_object_set(l, "margin-start", 12, "margin-end", 12, "margin-top", 6, "margin-bottom", 2, NULL);
  gtk_box_pack_start(GTK_BOX(od_popover_box(pop)), l, FALSE, FALSE, 0);
  gtk_widget_show(l);
}

static GtkWidget *tick_row(const char *label, gboolean on) {
  GtkWidget *row = od_menu_row_new("check", label, NULL);
  if (!on) {
    GList *k = gtk_container_get_children(GTK_CONTAINER(gtk_bin_get_child(GTK_BIN(row))));
    if (k) gtk_widget_set_opacity(k->data, 0);
    g_list_free(k);
  }
  return row;
}

static void on_format(GtkWidget *b, TextDoc *t) {
  GtkWidget *pop = od_popover_new(b);
  od_popover_once(pop);
  int now = format_index(t->encoding, t->bom);
  format_heading(pop, _("Кодировка при сохранении"));
  for (guint i = 0; i < G_N_ELEMENTS(formats); i++) {
    GtkWidget *row = tick_row(formats[i].enc || !formats[i].bom ? formats[i].label : _(formats[i].label), (int)i == now);
    g_object_set_data(G_OBJECT(row), "od-format", GINT_TO_POINTER(i));
    od_popover_add_row(pop, row, G_CALLBACK(format_pick), t);
  }
  od_popover_add_separator(pop);
  format_heading(pop, _("Концы строк"));
  const char *ends[] = {N_("LF — Linux и macOS"), N_("CRLF — Windows")};
  for (int i = 0; i < 2; i++) {
    GtkWidget *row = tick_row(_(ends[i]), i == t->crlf);
    g_object_set_data(G_OBJECT(row), "od-format", GINT_TO_POINTER(100 + i));
    od_popover_add_row(pop, row, G_CALLBACK(format_pick), t);
  }
  gtk_popover_popup(GTK_POPOVER(pop));
}
static void on_style(GtkWidget *d, int index, gpointer data) { line_prefix(data, index); }
static void on_undo(GtkWidget *b, TextDoc *t) { undo(t); }
static void on_redo(GtkWidget *b, TextDoc *t) { redo(t); }

#define FOLD_OVER 20000
#define FOLD_PIECE 4000
#define FOLD_CHAR "\xF4\x8F\xBF\xBD"
#define FOLD_UNI 0x10FFFD

static GtkTextTag *fold_tag(TextDoc *t) {
  GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(t->buf);
  GtkTextTag *tag = gtk_text_tag_table_lookup(tt, "fold");
  return tag ? tag : gtk_text_buffer_create_tag(t->buf, "fold", NULL);
}

static char *fold_long(const char *text) {
  gboolean any = FALSE;
  for (const char *p = text; *p;) {
    const char *e = strchr(p, '\n');
    gsize n = e ? (gsize)(e - p) : strlen(p);
    if (n > FOLD_OVER) { any = TRUE; break; }
    p += n + (e ? 1 : 0);
  }
  if (!any) return NULL;
  GString *o = g_string_sized_new(strlen(text) + strlen(text) / FOLD_PIECE + 16);
  for (const char *p = text; *p;) {
    const char *e = strchr(p, '\n');
    gsize n = e ? (gsize)(e - p) : strlen(p);
    const char *end = p + n;
    while ((gsize)(end - p) > FOLD_OVER || (n > FOLD_OVER && end - p > FOLD_PIECE)) {
      const char *cut = p + FOLD_PIECE;
      while (cut > p && ((guchar)*cut & 0xC0) == 0x80) cut--;
      const char *sp = cut;
      while (sp > cut - 300 && sp > p && *sp != ' ') sp--;
      if (*sp == ' ' && sp > p) cut = sp + 1;
      g_string_append_len(o, p, cut - p);
      g_string_append_c(o, '\n');
      p = cut;
    }
    g_string_append_len(o, p, end - p);
    if (e) g_string_append_c(o, '\n');
    p = e ? e + 1 : end;
  }
  return g_string_free(o, FALSE);
}

static void fold_mark(TextDoc *t, const char *text, const char *folded) {
  GtkTextTag *tag = fold_tag(t);
  int off = 0;
  for (const char *p = folded, *q = text; *p; p = g_utf8_next_char(p), off++) {
    if (*p == '\n' && *q != '\n') {
      GtkTextIter a, z;
      gtk_text_buffer_get_iter_at_offset(t->buf, &a, off);
      z = a;
      gtk_text_iter_forward_char(&z);
      gtk_text_buffer_apply_tag(t->buf, tag, &a, &z);
      t->folded = TRUE;
      continue;
    }
    q = g_utf8_next_char(q);
  }
  g_clear_pointer(&t->fold_at, g_array_unref);
}

static GArray *fold_list(TextDoc *t) {
  if (t->fold_at) return t->fold_at;
  t->fold_at = g_array_new(FALSE, FALSE, sizeof(int));
  if (!t->folded) return t->fold_at;
  GtkTextTag *tag = fold_tag(t);
  GtkTextIter x;
  gtk_text_buffer_get_start_iter(t->buf, &x);
  do {
    while (gtk_text_iter_has_tag(&x, tag)) {
      int o = gtk_text_iter_get_offset(&x);
      g_array_append_val(t->fold_at, o);
      if (!gtk_text_iter_forward_char(&x)) break;
    }
  } while (gtk_text_iter_forward_to_tag_toggle(&x, tag));
  return t->fold_at;
}

static int fold_before(TextDoc *t, int off) {
  GArray *f = fold_list(t);
  int lo = 0, hi = f->len;
  while (lo < hi) { int m = (lo + hi) / 2; if (g_array_index(f, int, m) < off) lo = m + 1; else hi = m; }
  return lo;
}

static int fold_real(TextDoc *t, int off) { return off - fold_before(t, off); }
static int fold_buf(TextDoc *t, int real) {
  GArray *f = fold_list(t);
  int lo = 0, hi = f->len;
  while (lo < hi) { int m = (lo + hi) / 2; if (g_array_index(f, int, m) - m <= real) lo = m + 1; else hi = m; }
  return real + lo;
}
static int fold_buf_end(TextDoc *t, int real_start, int real_end) {
  return real_end > real_start ? fold_buf(t, real_end - 1) + 1 : fold_buf(t, real_start);
}

static int fold_line(TextDoc *t, const GtkTextIter *it, int *col) {
  GtkTextIter s = *it;
  gtk_text_iter_set_line_offset(&s, 0);
  int line = gtk_text_iter_get_line(it) - fold_before(t, gtk_text_iter_get_offset(&s));
  if (col) {
    *col = gtk_text_iter_get_line_offset(it);
    if (t->folded) {
      GtkTextIter b = s;
      while (gtk_text_iter_backward_char(&b) && gtk_text_iter_has_tag(&b, fold_tag(t))) {
        gtk_text_iter_set_line_offset(&b, 0);
        *col += gtk_text_iter_get_chars_in_line(&b) - 1;
      }
    }
  }
  return line;
}

static void fold_iter_at_line(TextDoc *t, GtkTextIter *it, int line) {
  int n = gtk_text_buffer_get_line_count(t->buf), lo = MIN(line, n - 1), hi = n - 1;
  if (t->folded) {
    hi = MIN(n - 1, line + (int)fold_list(t)->len);
    while (lo < hi) {
      int m = (lo + hi) / 2;
      gtk_text_buffer_get_iter_at_line(t->buf, it, m);
      if (m - fold_before(t, gtk_text_iter_get_offset(it)) < line) lo = m + 1; else hi = m;
    }
  }
  gtk_text_buffer_get_iter_at_line(t->buf, it, lo);
}

static void fold_line_end(TextDoc *t, GtkTextIter *it) {
  if (!gtk_text_iter_ends_line(it)) gtk_text_iter_forward_to_line_end(it);
  while (t->folded && gtk_text_iter_has_tag(it, fold_tag(t)) && gtk_text_iter_forward_char(it))
    if (!gtk_text_iter_ends_line(it)) gtk_text_iter_forward_to_line_end(it);
}

static char *fold_text(TextDoc *t, const GtkTextIter *a, const GtkTextIter *z, gboolean keep) {
  if (!t->folded) return gtk_text_buffer_get_text(t->buf, a, z, TRUE);
  GtkTextTag *tag = fold_tag(t);
  GString *o = g_string_new(NULL);
  GtkTextIter x = *a;
  while (gtk_text_iter_compare(&x, z) < 0) {
    if (gtk_text_iter_has_tag(&x, tag)) {
      if (keep) g_string_append(o, FOLD_CHAR);
      gtk_text_iter_forward_char(&x);
      continue;
    }
    GtkTextIter y = x;
    gtk_text_iter_forward_to_tag_toggle(&y, tag);
    if (gtk_text_iter_compare(&y, z) > 0) y = *z;
    char *piece = gtk_text_iter_get_text(&x, &y);
    g_string_append(o, piece);
    g_free(piece);
    x = y;
  }
  return g_string_free(o, FALSE);
}

static void fold_insert(TextDoc *t, GtkTextIter *at, const char *text) {
  const char *f = strstr(text, FOLD_CHAR);
  if (!f) { gtk_text_buffer_insert(t->buf, at, text, -1); return; }
  GtkTextTag *tag = fold_tag(t);
  for (const char *p = text; *p;) {
    f = strstr(p, FOLD_CHAR);
    gtk_text_buffer_insert(t->buf, at, p, f ? f - p : -1);
    if (!f) break;
    gtk_text_buffer_insert(t->buf, at, "\n", 1);
    GtkTextIter b = *at;
    gtk_text_iter_backward_char(&b);
    gtk_text_buffer_apply_tag(t->buf, tag, &b, at);
    t->folded = TRUE;
    p = f + strlen(FOLD_CHAR);
  }
  g_clear_pointer(&t->fold_at, g_array_unref);
}

static void code_colour_all(TextDoc *t);
static void fold_sync_primary(TextDoc *t, gboolean leaving);
static void set_buffer_text(TextDoc *t, const char *text) {
  t->loading = TRUE;
  t->folded = FALSE;
  g_clear_pointer(&t->fold_at, g_array_unref);
  drop_mark(t);
  clear_wide(t);
  char *folded = t->md ? NULL : fold_long(text);
  gtk_text_buffer_set_text(t->buf, folded ? folded : text, -1);
  if (folded) fold_mark(t, text, folded);
  g_free(folded);
  GtkTextIter s;
  gtk_text_buffer_get_start_iter(t->buf, &s);
  gtk_text_buffer_place_cursor(t->buf, &s);
  t->loading = FALSE;
  if (t->view) fold_sync_primary(t, FALSE);
  if (t->lang) code_colour_all(t);
}

static char *buffer_text(TextDoc *t) {
  GtkTextIter a, z;
  gtk_text_buffer_get_bounds(t->buf, &a, &z);
  return fold_text(t, &a, &z, FALSE);
}

static void show_mode(TextDoc *t) {
  gboolean source = t->editing && !t->preview;
  gtk_text_view_set_editable(GTK_TEXT_VIEW(t->view), source);
  gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(t->view), source);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(t->view), (!t->md && !t->wrap) ? GTK_WRAP_NONE : GTK_WRAP_WORD_CHAR);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(t->scroll), (!t->md && !t->wrap) ? GTK_POLICY_AUTOMATIC : GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  GtkStyleContext *sc = gtk_widget_get_style_context(t->view);
  if (source) gtk_style_context_add_class(sc, "od-source"); else gtk_style_context_remove_class(sc, "od-source");
  t->column = t->md && !source ? 760 : t->md ? 820 : 980;
  apply_css(t);
  if (t->md) {
    if (source) {
      set_buffer_text(t, t->source);
      highlight_source(t);
    } else render_markdown(t);
  }
  relayout(t, gtk_widget_get_allocated_width(t->view));
  if (t->style_dd) {
    gtk_widget_set_sensitive(t->bar, TRUE);
    GList *kids = gtk_container_get_children(GTK_CONTAINER(t->bar));
    for (GList *l = kids; l; l = l->next)
      if (l->data != t->preview_btn && GTK_IS_WIDGET(l->data)) gtk_widget_set_sensitive(l->data, !t->preview);
    g_list_free(kids);
  }
  update_status(t);
}

static void on_preview(GtkWidget *b, TextDoc *t) {
  gboolean p = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b));
  if (p == t->preview) return;
  if (p) { g_free(t->source); t->source = buffer_text(t); }
  t->preview = p;
  show_mode(t);
}

static void on_wrap(GtkWidget *b, TextDoc *t) {
  t->wrap = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b));
  show_mode(t);
}

static void on_mono(GtkWidget *b, TextDoc *t) {
  t->mono = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(b));
  apply_css(t);
}

static void update_status(TextDoc *t) {
  int fi = format_index(t->encoding, t->bom);
  const char *enc = fi >= 0 ? (formats[fi].enc || !formats[fi].bom ? formats[fi].label : _(formats[fi].label)) : t->encoding;
  if (t->editing && !t->preview) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(t->buf, &it, gtk_text_buffer_get_insert(t->buf));
    int col, line = fold_line(t, &it, &col);
    od_doc_set_status(t->doc, _("Строка %d, столбец %d  ·  %s  ·  %s"), line + 1, col + 1, enc, t->crlf ? "CRLF" : "LF");
    return;
  }
  if (!t->md) {
    int lines = gtk_text_buffer_get_line_count(t->buf);
    lines -= t->folded ? (int)fold_list(t)->len : 0;
    od_doc_set_status(t->doc, "%d %s  ·  %s  ·  %s", lines, od_plural(lines, "строка", "строки", "строк", "line", "lines"), enc, t->crlf ? "CRLF" : "LF");
    return;
  }
  const char *src = t->source;
  char *owned = NULL;
  if (!src) src = owned = buffer_text(t);
  int words = 0, lines = 1;
  gboolean in = FALSE;
  for (const char *p = src; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    if (c == '\n') lines++;
    gboolean w = g_unichar_isalnum(c);
    if (w && !in) words++;
    in = w;
  }
  if (t->md) od_doc_set_status(t->doc, _("%d %s  ·  ≈ %d мин чтения"), words, od_plural(words, "слово", "слова", "слов", "word", "words"),
                             MAX(1, (words + 199) / 200));
  else od_doc_set_status(t->doc, "%d %s  ·  %s  ·  %s", lines, od_plural(lines, "строка", "строки", "строк", "line", "lines"), enc, t->crlf ? "CRLF" : "LF");
  g_free(owned);
}

static void on_cursor_moved(GObject *b, GParamSpec *ps, TextDoc *t) {
  if (t->editing && !t->preview) update_status(t);
}

static void fold_primary(TextDoc *t);
static void on_mark_set_after(GtkTextBuffer *b, GtkTextIter *it, GtkTextMark *mark, TextDoc *t) {
  if (t->primary_off && (mark == gtk_text_buffer_get_insert(b) || mark == gtk_text_buffer_get_selection_bound(b))) fold_primary(t);
}
static void on_mark_set(GtkTextBuffer *b, GtkTextIter *it, GtkTextMark *mark, TextDoc *t) {
  if (mark == gtk_text_buffer_get_insert(b) && t->editing && !t->preview) update_status(t);
}

static void on_changed(GtkTextBuffer *b, TextDoc *t) {
  find_stale(t);
  g_clear_pointer(&t->fold_at, g_array_unref);
  if (t->code_a && !t->loading && !t->md) {
    if (t->code_timer) g_source_remove(t->code_timer);
    t->code_timer = g_timeout_add(90, code_redo, t);
  }
  if (t->loading || !t->editing || t->preview) return;
  od_doc_set_modified(t->doc, TRUE);
  if (t->md) {
    if (t->hl_timer) g_source_remove(t->hl_timer);
    t->hl_timer = g_timeout_add(140, hl_timeout, t);
  }
}

static void op_zoom(OdDoc *doc, OdZoom how) {
  TextDoc *t = doc->priv;
  if (how == OD_ZOOM_IN) t->zoom = MIN(3.0, t->zoom * 1.1);
  else if (how == OD_ZOOM_OUT) t->zoom = MAX(0.5, t->zoom / 1.1);
  else t->zoom = 1.0;
  apply_css(t);
  relayout(t, gtk_widget_get_allocated_width(t->view));
  od_doc_changed(doc);
}

static double op_get_zoom(OdDoc *doc) { return ((TextDoc *)doc->priv)->zoom; }

static void op_set_editing(OdDoc *doc, gboolean editing) {
  TextDoc *t = doc->priv;
  if (t->editing == editing) return;
  if (!editing && t->md && !t->preview) { g_free(t->source); t->source = buffer_text(t); }
  t->editing = editing;
  if (!editing && t->preview_btn) {
    t->preview = FALSE;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(t->preview_btn), FALSE);
  }
  show_mode(t);
  sync_undo(t);
  if (editing) gtk_widget_grab_focus(t->view);
}

static gboolean write_text(TextDoc *t, const char *path, gboolean draft, GError **error) {
  char *text = !in_source(t) ? g_strdup(t->source) : buffer_text(t);
  if (t->crlf) {
    char **parts = g_strsplit(text, "\n", -1);
    g_free(text);
    text = g_strjoinv("\r\n", parts);
    g_strfreev(parts);
  }
  gsize len = strlen(text);
  char *data = text;
  const char *enc = t->encoding;
  if (enc) {
    data = g_convert(text, len, enc, "UTF-8", NULL, &len, draft ? NULL : error);
    if (!data && !draft) { g_free(text); return FALSE; }
    if (!data) { data = text; len = strlen(text); enc = NULL; }
  }
  GByteArray *out = g_byte_array_new();
  if (t->bom) {
    if (!enc) g_byte_array_append(out, (guint8 *)"\xEF\xBB\xBF", 3);
    else if (!strcmp(enc, "UTF-16LE")) g_byte_array_append(out, (guint8 *)"\xFF\xFE", 2);
    else if (!strcmp(enc, "UTF-16BE")) g_byte_array_append(out, (guint8 *)"\xFE\xFF", 2);
  }
  g_byte_array_append(out, (guint8 *)data, len);
  GFile *f = g_file_new_for_path(path);
  gboolean ok = g_file_replace_contents(f, (char *)out->data, out->len, NULL, FALSE, G_FILE_CREATE_NONE, NULL, NULL, error);
  g_object_unref(f);
  g_byte_array_free(out, TRUE);
  if (data != text) g_free(data);
  g_free(text);
  return ok;
}

static gboolean op_save(OdDoc *doc, const char *path, GError **error) {
  TextDoc *t = doc->priv;
  if (t->md && t->editing && !t->preview) { g_free(t->source); t->source = buffer_text(t); }
  gboolean ok = write_text(t, path, FALSE, error);
  if (ok) doc->modified = FALSE;
  return ok;
}

static gboolean op_draft(OdDoc *doc, const char *path, GError **error) { return write_text(doc->priv, path, TRUE, error); }

static int op_print_begin(OdDoc *doc, OdPrintJob *job, GError **error) {
  TextDoc *t = doc->priv;
  char *text = !in_source(t) ? g_strdup(t->source) : buffer_text(t), *dir = g_path_get_dirname(doc->path);
  const char *p = text;
  while (g_ascii_isspace(*p)) p++;
  int n = 0;
  if (!*p) g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Текст пуст, печатать нечего"));
  else {
    TextPrintSetup s = {text, t->md, t->mono, dir, job->paper_w, job->paper_h, job->margin};
    tpr_add_fence("mermaid", od_mermaid_tpr_fence);
    job->priv = tpr_new(&s);
    n = tpr_pages(job->priv);
  }
  g_free(dir);
  g_free(text);
  return n;
}
static void op_print_size(OdDoc *doc, OdPrintJob *job, int page, double *w, double *h) { *w = job->paper_w; *h = job->paper_h; }
static void op_print_page(OdDoc *doc, OdPrintJob *job, int page, cairo_t *cr) { if (job->priv) tpr_page(job->priv, page, cr); }
static void op_print_end(OdDoc *doc, OdPrintJob *job) { tpr_free(job->priv); job->priv = NULL; }

#define MARKED 4000

static void find_stale(TextDoc *t) {
  g_clear_pointer(&t->found_key, g_free);
  if (t->found) g_array_set_size(t->found, 0);
  t->found_cell = NULL;
}

static void find_unmark(TextDoc *t) {
  if (!t->found_tags) return;
  GtkTextIter a, z;
  gtk_text_buffer_get_bounds(t->buf, &a, &z);
  gtk_text_buffer_remove_tag_by_name(t->buf, "find", &a, &z);
  gtk_text_buffer_remove_tag_by_name(t->buf, "found", &a, &z);
  t->found_tags = FALSE;
}

static void find_line(GArray *out, const WMatcher *m, GArray *buf, const char *s, const char *e, int off, GtkWidget *cell) {
  g_array_set_size(buf, 0);
  for (const char *p = s; p < e; p = g_utf8_next_char(p)) { gunichar c = wm_fold(m, g_utf8_get_char(p)); g_array_append_val(buf, c); }
  const gunichar *t = (const gunichar *)buf->data;
  for (int i = 0; i < (int)buf->len; )
    if (wm_at(m, t, buf->len, i)) { Match q = {off + i, off + i + m->n, cell}; g_array_append_val(out, q); i += m->n; }
    else i++;
}

static void find_cells(GtkWidget *w, GPtrArray *out) {
  if (GTK_IS_LABEL(w)) g_ptr_array_add(out, w);
  else if (GTK_IS_CONTAINER(w)) {
    GList *k = gtk_container_get_children(GTK_CONTAINER(w));
    if (GTK_IS_GRID(w)) k = g_list_reverse(k);
    for (GList *l = k; l; l = l->next) find_cells(l->data, out);
    g_list_free(k);
  }
}

static char *find_key(TextDoc *t, const char *text) { return g_strdup_printf("%d%d%s", t->doc->find_case, t->doc->find_word, text); }

static void find_look(TextDoc *t, const char *text) {
  char *key = find_key(t, text);
  if (!g_strcmp0(key, t->found_key)) { g_free(key); return; }
  find_stale(t);
  find_unmark(t);
  if (!t->found) t->found = g_array_new(FALSE, FALSE, sizeof(Match));
  t->found_key = key;
  WMatcher m;
  wm_init(&m, text, t->doc->find_case, t->doc->find_word, !in_source(t));
  GArray *buf = g_array_new(FALSE, FALSE, sizeof(gunichar));
  GtkTextIter a, z;
  gtk_text_buffer_get_bounds(t->buf, &a, &z);
  char *all = t->folded && in_source(t) ? fold_text(t, &a, &z, FALSE) : gtk_text_buffer_get_slice(t->buf, &a, &z, TRUE);
  int off = 0;
  for (const char *s = all; *s; ) {
    const char *e = strchr(s, '\n');
    if (!e) e = s + strlen(s);
    if (!in_source(t) && g_str_has_prefix(s, "\xEF\xBF\xBC")) {
      gtk_text_buffer_get_iter_at_offset(t->buf, &a, off);
      GtkTextChildAnchor *c = gtk_text_iter_get_child_anchor(&a);
      GList *w = c ? gtk_text_child_anchor_get_widgets(c) : NULL;
      GPtrArray *cells = g_ptr_array_new();
      for (GList *l = w; l; l = l->next) find_cells(l->data, cells);
      for (guint i = 0; i < cells->len; i++) { const char *x = gtk_label_get_text(cells->pdata[i]); find_line(t->found, &m, buf, x, x + strlen(x), 0, cells->pdata[i]); }
      g_ptr_array_unref(cells);
      g_list_free(w);
    }
    find_line(t->found, &m, buf, s, e, off, NULL);
    off += g_utf8_strlen(s, e - s) + (*e ? 1 : 0);
    s = *e ? e + 1 : e;
  }
  g_free(all);
  g_array_unref(buf);
  wm_clear(&m);
  if (t->folded && in_source(t)) for (guint i = 0; i < t->found->len; i++) {
    Match *q = &g_array_index(t->found, Match, i);
    int s = q->s;
    q->s = fold_buf(t, s);
    q->e = fold_buf_end(t, s, q->e);
  }
  for (guint i = 0; i < t->found->len && i < MARKED; i++) {
    Match *q = &g_array_index(t->found, Match, i);
    if (q->cell) continue;
    gtk_text_buffer_get_iter_at_offset(t->buf, &a, q->s);
    z = a;
    gtk_text_iter_forward_chars(&z, q->e - q->s);
    gtk_text_buffer_apply_tag_by_name(t->buf, "found", &a, &z);
    t->found_tags = TRUE;
  }
}

static int place_of(TextDoc *t, Match *q) {
  if (!q->cell) return q->s;
  GtkWidget *w = q->cell, *up;
  while ((up = gtk_widget_get_parent(w)) && up != t->view) w = up;
  GtkTextIter a, z;
  gtk_text_buffer_get_bounds(t->buf, &a, &z);
  do {
    GtkTextChildAnchor *c = gtk_text_iter_get_child_anchor(&a);
    GList *l = c ? gtk_text_child_anchor_get_widgets(c) : NULL;
    gboolean hit = g_list_find(l, w) != NULL;
    g_list_free(l);
    if (hit) return gtk_text_iter_get_offset(&a);
  } while (gtk_text_iter_forward_char(&a));
  return 0;
}

static int find_current(TextDoc *t) {
  GtkTextIter a, z;
  if (t->found_cell) {
    int s, e;
    if (gtk_label_get_selection_bounds(GTK_LABEL(t->found_cell), &s, &e))
      for (guint i = 0; i < t->found->len; i++) { Match *q = &g_array_index(t->found, Match, i); if (q->cell == t->found_cell && q->s == s && q->e == e) return i; }
    return -1;
  }
  if (!gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) {
    GtkTextTag *tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(t->buf), "find");
    if (!tag || !gtk_text_iter_ends_tag(&z, tag)) return -1;
    gtk_text_iter_backward_to_tag_toggle(&a, tag);
  }
  int s = gtk_text_iter_get_offset(&a), e = gtk_text_iter_get_offset(&z);
  for (guint i = 0; i < t->found->len; i++) { Match *q = &g_array_index(t->found, Match, i); if (!q->cell && q->s == s && q->e == e) return i; }
  return -1;
}

static void find_show(TextDoc *t, Match *q) {
  GtkTextIter a, z;
  if (t->found_cell) gtk_label_select_region(GTK_LABEL(t->found_cell), 0, 0);
  t->found_cell = q->cell;
  gtk_text_buffer_get_bounds(t->buf, &a, &z);
  gtk_text_buffer_remove_tag_by_name(t->buf, "find", &a, &z);
  gtk_text_buffer_get_iter_at_offset(t->buf, &a, place_of(t, q));
  if (q->cell) {
    gtk_text_buffer_place_cursor(t->buf, &a);
    gtk_label_select_region(GTK_LABEL(q->cell), q->s, q->e);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(t->view), &a, 0.1, TRUE, 0.5, 0.2);
    int y, top;
    GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(t->scroll));
    double h = gtk_adjustment_get_page_size(v);
    if (gtk_widget_translate_coordinates(q->cell, t->view, 0, 0, &top, &y) && y > h * .8) gtk_adjustment_set_value(v, gtk_adjustment_get_value(v) + y - h * .35);
    return;
  }
  z = a;
  gtk_text_iter_forward_chars(&z, q->e - q->s);
  gtk_text_buffer_select_range(t->buf, &z, &a);
  gtk_text_buffer_apply_tag_by_name(t->buf, "find", &a, &z);
  t->found_tags = TRUE;
  gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(t->view), &a, 0.1, TRUE, 0.5, 0.35);
}

static gboolean op_find(OdDoc *doc, const char *text, gboolean back) {
  TextDoc *t = doc->priv;
  if (!text || !*text) {
    if (t->found_cell) gtk_label_select_region(GTK_LABEL(t->found_cell), 0, 0);
    find_stale(t);
    find_unmark(t);
    g_clear_pointer(&t->find_last, g_free);
    return FALSE;
  }
  find_look(t, text);
  gboolean fresh = g_strcmp0(t->find_last, t->found_key);
  g_free(t->find_last);
  t->find_last = g_strdup(t->found_key);
  int n = t->found->len, i = n && !fresh ? find_current(t) : -1;
  if (!n) return FALSE;
  if (i >= 0) i = (i + (back ? n - 1 : 1)) % n;
  else {
    GtkTextIter a, z;
    gtk_text_buffer_get_selection_bounds(t->buf, &a, &z);
    int at = gtk_text_iter_get_offset(&a);
    for (i = 0; i < n; i++) {
      Match *q = &g_array_index(t->found, Match, i);
      if (q->cell && i && g_array_index(t->found, Match, i - 1).cell) { GtkWidget *x = gtk_widget_get_parent(q->cell), *y = gtk_widget_get_parent(g_array_index(t->found, Match, i - 1).cell); if (x == y) continue; }
      if (place_of(t, q) >= at) break;
    }
    i %= n;
    if (back) i = (i + n - 1) % n;
  }
  find_show(t, &g_array_index(t->found, Match, i));
  return TRUE;
}

static int op_find_count(OdDoc *doc, const char *text, int *current) {
  TextDoc *t = doc->priv;
  if (current) *current = 0;
  if (!text || !*text) return 0;
  find_look(t, text);
  if (current) *current = find_current(t) + 1;
  return t->found->len;
}

static void push(TextDoc *t, gboolean insert, int offset, const char *text, gboolean chain);

static void put_over(TextDoc *t, int s, int e, const char *with) {
  GtkTextIter a, z;
  t->applying = TRUE;
  gtk_text_buffer_get_iter_at_offset(t->buf, &a, s);
  gtk_text_buffer_get_iter_at_offset(t->buf, &z, e);
  gtk_text_buffer_delete(t->buf, &a, &z);
  fold_insert(t, &a, with);
  t->applying = FALSE;
}

static void replace_step(TextDoc *t, int s, int e, const char *with) {
  GtkTextIter a, z;
  gtk_text_buffer_get_iter_at_offset(t->buf, &a, s);
  gtk_text_buffer_get_iter_at_offset(t->buf, &z, e);
  char *was = fold_text(t, &a, &z, TRUE);
  g_ptr_array_set_size(t->redo, 0);
  push(t, FALSE, s, was, FALSE);
  if (*with) push(t, TRUE, s, with, TRUE);
  trim_undo(t);
  put_over(t, s, e, with);
  gtk_text_buffer_get_iter_at_offset(t->buf, &a, s + g_utf8_strlen(with, -1));
  gtk_text_buffer_place_cursor(t->buf, &a);
  g_free(was);
  sync_undo(t);
}

static int op_replace(OdDoc *doc, const char *text, const char *with_in, gboolean all) {
  TextDoc *t = doc->priv;
  if (!t->editing || t->preview || !text || !*text) return 0;
  char *with = g_strdelimit(g_strdup(with_in ? with_in : ""), "\r\n", ' ');
  int done = 0, wl = g_utf8_strlen(with, -1);
  find_look(t, text);
  if (!all) {
    int i = find_current(t);
    if (i >= 0) { Match q = g_array_index(t->found, Match, i); replace_step(t, q.s, q.e, with); done = 1; }
    op_find(doc, text, FALSE);
  } else if (t->found->len) {
    GArray *m = t->found;
    t->found = NULL;
    done = m->len;
#define Q(i) (&g_array_index(m, Match, i))
    int s0 = Q(0)->s, e0 = Q(done - 1)->e, caret;
    GtkTextIter a, z;
    gtk_text_buffer_get_iter_at_mark(t->buf, &a, gtk_text_buffer_get_insert(t->buf));
    caret = gtk_text_iter_get_offset(&a);
    gtk_text_buffer_get_iter_at_offset(t->buf, &a, s0);
    gtk_text_buffer_get_iter_at_offset(t->buf, &z, e0);
    char *was = fold_text(t, &a, &z, TRUE), *p = was;
    GString *now = g_string_new(NULL);
    int at = s0, shift = 0;
    for (int i = 0; i < done; i++) {
      char *q = g_utf8_offset_to_pointer(p, Q(i)->s - at);
      g_string_append_len(now, p, q - p);
      g_string_append(now, with);
      p = g_utf8_offset_to_pointer(q, Q(i)->e - Q(i)->s);
      at = Q(i)->e;
      if (at <= caret) shift += wl - (Q(i)->e - Q(i)->s);
    }
    g_ptr_array_set_size(t->redo, 0);
    push(t, FALSE, s0, was, FALSE);
    if (now->len) push(t, TRUE, s0, now->str, TRUE);
    trim_undo(t);
    if (done <= 2000) for (int i = done - 1; i >= 0; i--) put_over(t, Q(i)->s, Q(i)->e, with);
    else {
      put_over(t, s0, e0, now->str);
      gtk_text_buffer_get_iter_at_offset(t->buf, &a, MAX(0, caret + shift));
      gtk_text_buffer_place_cursor(t->buf, &a);
      gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(t->view), gtk_text_buffer_get_insert(t->buf), 0.1, TRUE, 0.5, 0.35);
    }
#undef Q
    g_array_unref(m);
    g_free(was);
    g_string_free(now, TRUE);
    sync_undo(t);
    highlight_source(t);
    find_look(t, text);
    update_status(t);
  }
  t->typed_at = -1;
  g_free(with);
  return done;
}

static void spell_found(int from, int to, gpointer data) { int v[2] = {from, to}; g_array_append_vals(data, v, 2); }

static GArray *spell_line(TextDoc *t, const char *line) {
  GArray *r = g_hash_table_lookup(t->spell, line);
  if (r) return r;
  if (g_hash_table_size(t->spell) > 3000) g_hash_table_remove_all(t->spell);
  r = g_array_new(FALSE, FALSE, sizeof(int));
  char *s = g_strdup(line);
  if (t->md) {
    static GRegex *re;
    if (!re) re = g_regex_new("</?[A-Za-z!][^>]*>|&#?\\w+;", G_REGEX_OPTIMIZE, 0, NULL);
    GMatchInfo *mi;
    g_regex_match(re, line, 0, &mi);
    for (; g_match_info_matches(mi); g_match_info_next(mi, NULL)) { int a, z; g_match_info_fetch_pos(mi, 0, &a, &z); memset(s + a, ' ', z - a); }
    g_match_info_free(mi);
  }
  od_spell_each(s, -1, spell_found, r);
  g_free(s);
  g_hash_table_insert(t->spell, g_strdup(line), r);
  return r;
}

static gboolean spell_ready(TextDoc *t) {
  if (!t->prose || !t->editing || t->preview || !od_spell_on()) return FALSE;
  if (!t->spell) t->spell = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_array_unref);
  if (t->spell_age != od_spell_age()) { t->spell_age = od_spell_age(); g_hash_table_remove_all(t->spell); }
  return TRUE;
}

static gboolean markup_at(TextDoc *t, const GtkTextIter *it) {
  static const char *const names[] = {"scode", "sfence", "slink"};
  GtkTextTagTable *tt = gtk_text_buffer_get_tag_table(t->buf);
  for (guint i = 0; i < G_N_ELEMENTS(names); i++) if (gtk_text_iter_has_tag(it, gtk_text_tag_table_lookup(tt, names[i]))) return TRUE;
  return FALSE;
}

typedef void (*SpellFn)(TextDoc *t, GtkTextIter *a, GtkTextIter *z, gpointer data);

static void spell_each(TextDoc *t, GtkTextIter line, SpellFn fn, gpointer data) {
  gtk_text_iter_set_line_offset(&line, 0);
  if (gtk_text_iter_ends_line(&line) || gtk_text_iter_get_chars_in_line(&line) > 20000) return;
  GtkTextIter e = line;
  gtk_text_iter_forward_to_line_end(&e);
  char *s = gtk_text_buffer_get_slice(t->buf, &line, &e, TRUE);
  GArray *w = spell_line(t, s);
  int base = gtk_text_iter_get_offset(&line), caret = -1;
  if (t->typed_at >= 0) {
    GtkTextIter c;
    gtk_text_buffer_get_iter_at_mark(t->buf, &c, gtk_text_buffer_get_insert(t->buf));
    caret = gtk_text_iter_get_offset(&c);
    if (caret != t->typed_at) caret = t->typed_at = -1;
  }
  for (guint i = 0; i + 1 < w->len; i += 2) {
    int a = g_utf8_pointer_to_offset(s, s + g_array_index(w, int, i)), z = g_utf8_pointer_to_offset(s, s + g_array_index(w, int, i + 1));
    if (caret >= base + a && caret <= base + z) continue;
    GtkTextIter x, y;
    gtk_text_buffer_get_iter_at_offset(t->buf, &x, base + a);
    gtk_text_buffer_get_iter_at_offset(t->buf, &y, base + z);
    if (!markup_at(t, &x)) fn(t, &x, &y, data);
  }
  g_free(s);
}

typedef struct { cairo_t *cr; double drop; } Wave;

static void wave(TextDoc *t, GtkTextIter *a, GtkTextIter *z, gpointer data) {
  Wave *w = data;
  GtkTextView *v = GTK_TEXT_VIEW(t->view);
  for (GtkTextIter s = *a; gtk_text_iter_compare(&s, z) < 0; ) {
    GtkTextIter e = s, next;
    GdkRectangle p, q;
    gtk_text_view_get_iter_location(v, &s, &p);
    q = p;
    for (next = e; gtk_text_iter_forward_char(&next) && gtk_text_iter_compare(&next, z) < 0; e = next) {
      GdkRectangle n;
      gtk_text_view_get_iter_location(v, &next, &n);
      if (n.y != p.y) break;
      q = n;
    }
    int x0 = MIN(p.x, q.x), x1 = MAX(p.x + p.width, q.x + q.width), x, y;
    gtk_text_view_buffer_to_window_coords(v, GTK_TEXT_WINDOW_WIDGET, x0, p.y, &x, &y);
    od_spell_wave(w->cr, x, y + p.height * w->drop, x1 - x0, 1);
    s = e;
    if (!gtk_text_iter_forward_char(&s)) break;
  }
}

static gboolean draw_spell(GtkWidget *w, cairo_t *cr, TextDoc *t) {
  if (!spell_ready(t)) return FALSE;
  PangoContext *pc = gtk_widget_get_pango_context(w);
  PangoFontMetrics *fm = pango_context_get_metrics(pc, pango_context_get_font_description(pc), NULL);
  double up = pango_font_metrics_get_ascent(fm), down = pango_font_metrics_get_descent(fm);
  pango_font_metrics_unref(fm);
  Wave v = {cr, up / MAX(1, up + down)};
  GdkRectangle vis;
  gtk_text_view_get_visible_rect(GTK_TEXT_VIEW(w), &vis);
  GtkTextIter it;
  gtk_text_view_get_line_at_y(GTK_TEXT_VIEW(w), &it, vis.y, NULL);
  do {
    int y, h;
    gtk_text_view_get_line_yrange(GTK_TEXT_VIEW(w), &it, &y, &h);
    if (y > vis.y + vis.height) break;
    spell_each(t, it, wave, &v);
  } while (gtk_text_iter_forward_line(&it));
  return FALSE;
}

typedef struct { TextDoc *t; int at, a, z; char *word; } Wrong;

static void wrong_free(gpointer p) { Wrong *w = p; g_free(w->word); g_free(w); }
static void wrong_at(TextDoc *t, GtkTextIter *a, GtkTextIter *z, gpointer data) {
  Wrong *w = data;
  int s = gtk_text_iter_get_offset(a), e = gtk_text_iter_get_offset(z);
  if (w->at < s || w->at > e || w->word) return;
  w->a = s;
  w->z = e;
  w->word = gtk_text_buffer_get_text(t->buf, a, z, TRUE);
}

static void wrong_pick(const char *word, gpointer data) {
  Wrong *w = data;
  TextDoc *t = w->t;
  if (word && t->editing && !t->preview && w->z <= gtk_text_buffer_get_char_count(t->buf)) {
    GtkTextIter a, z;
    gtk_text_buffer_get_iter_at_offset(t->buf, &a, w->a);
    gtk_text_buffer_get_iter_at_offset(t->buf, &z, w->z);
    char *now = gtk_text_buffer_get_text(t->buf, &a, &z, TRUE);
    if (!strcmp(now, w->word)) replace_step(t, w->a, w->z, word);
    g_free(now);
    t->typed_at = -1;
  }
  gtk_widget_queue_draw(t->view);
}

static void menu_cut(GtkWidget *r, TextDoc *t) { g_signal_emit_by_name(t->menu_for, "cut-clipboard"); }
static void menu_copy(GtkWidget *r, TextDoc *t) { g_signal_emit_by_name(t->menu_for, "copy-clipboard"); }
static void menu_paste(GtkWidget *r, TextDoc *t) { g_signal_emit_by_name(t->menu_for, "paste-clipboard"); }
static void menu_all(GtkWidget *r, TextDoc *t) {
  if (GTK_IS_LABEL(t->menu_for)) gtk_label_select_region(GTK_LABEL(t->menu_for), 0, -1);
  else g_signal_emit_by_name(t->view, "select-all", TRUE);
}
static gboolean menu_gone(gpointer w) { gtk_widget_destroy(w); return G_SOURCE_REMOVE; }
static void menu_closed(GtkWidget *w, TextDoc *t) { if (t->menu == w) t->menu = NULL; g_idle_add(menu_gone, w); }

static void text_menu(TextDoc *t, GdkRectangle *at) {
  if (t->menu) gtk_popover_popdown(GTK_POPOVER(t->menu));
  GtkWidget *pop = od_popover_new(t->view);
  t->menu = pop;
  t->menu_for = t->view;
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), at);
  GtkTextIter a, z, c;
  gboolean sel = gtk_text_buffer_get_selection_bounds(t->buf, &a, &z), edit = t->editing && !t->preview;
  if (!sel && spell_ready(t)) {
    gtk_text_buffer_get_iter_at_mark(t->buf, &c, gtk_text_buffer_get_insert(t->buf));
    Wrong *w = g_new0(Wrong, 1);
    w->t = t;
    w->at = gtk_text_iter_get_offset(&c);
    spell_each(t, c, wrong_at, w);
    if (w->word) od_spell_menu(pop, w->word, wrong_pick, w, wrong_free); else wrong_free(w);
  }
  if (sel && edit) od_popover_add_row(pop, od_menu_row_new("cut", _("Вырезать"), "Ctrl+X"), G_CALLBACK(menu_cut), t);
  if (sel) od_popover_add_row(pop, od_menu_row_new("copy", _("Копировать"), "Ctrl+C"), G_CALLBACK(menu_copy), t);
  if (edit) od_popover_add_row(pop, od_menu_row_new("clipboard", _("Вставить"), "Ctrl+V"), G_CALLBACK(menu_paste), t);
  od_popover_add_row(pop, od_menu_row_new("cursor-text", _("Выделить всё"), "Ctrl+A"), G_CALLBACK(menu_all), t);
  g_signal_connect(pop, "closed", G_CALLBACK(menu_closed), t);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
}

static gboolean on_cell_press(GtkWidget *w, GdkEventButton *e, TextDoc *t) {
  if (e->type != GDK_BUTTON_PRESS || e->button != 3) return FALSE;
  if (t->menu) gtk_popover_popdown(GTK_POPOVER(t->menu));
  GtkWidget *pop = od_popover_new(w);
  t->menu = pop;
  t->menu_for = w;
  gtk_popover_set_pointing_to(GTK_POPOVER(pop), &(GdkRectangle){e->x, e->y, 1, 1});
  if (gtk_label_get_selection_bounds(GTK_LABEL(w), NULL, NULL)) od_popover_add_row(pop, od_menu_row_new("copy", _("Копировать"), "Ctrl+C"), G_CALLBACK(menu_copy), t);
  od_popover_add_row(pop, od_menu_row_new("cursor-text", _("Выделить всё"), "Ctrl+A"), G_CALLBACK(menu_all), t);
  g_signal_connect(pop, "closed", G_CALLBACK(menu_closed), t);
  gtk_widget_show_all(od_popover_box(pop));
  gtk_popover_popup(GTK_POPOVER(pop));
  return TRUE;
}

static gboolean on_press(GtkWidget *w, GdkEventButton *e, TextDoc *t) {
  if (e->type != GDK_BUTTON_PRESS || e->button != 3) return FALSE;
  gtk_widget_grab_focus(w);
  int x, y;
  GtkTextIter it, a, z;
  gtk_text_view_window_to_buffer_coords(GTK_TEXT_VIEW(w), gtk_text_view_get_window_type(GTK_TEXT_VIEW(w), e->window), e->x, e->y, &x, &y);
  gtk_text_view_get_iter_at_location(GTK_TEXT_VIEW(w), &it, x, y);
  if (!gtk_text_buffer_get_selection_bounds(t->buf, &a, &z) || !gtk_text_iter_in_range(&it, &a, &z)) { t->typed_at = -1; gtk_text_buffer_place_cursor(t->buf, &it); }
  gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_WIDGET, x, y, &x, &y);
  text_menu(t, &(GdkRectangle){x, y, 1, 1});
  return TRUE;
}

static gboolean on_popup_key(GtkWidget *w, TextDoc *t) {
  GtkTextIter it;
  GdkRectangle r;
  gtk_text_buffer_get_iter_at_mark(t->buf, &it, gtk_text_buffer_get_insert(t->buf));
  gtk_text_view_get_iter_location(GTK_TEXT_VIEW(w), &it, &r);
  gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_WIDGET, r.x, r.y, &r.x, &r.y);
  r.width = MAX(1, r.width);
  t->typed_at = -1;
  text_menu(t, &r);
  return TRUE;
}

static gboolean fold_key(TextDoc *t, guint key) {
  GtkTextIter a, z;
  if (!t->folded || gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) return FALSE;
  GtkTextTag *tag = fold_tag(t);
  if (key == GDK_KEY_BackSpace) {
    if (!gtk_text_iter_backward_char(&a) || !gtk_text_iter_has_tag(&a, tag)) return FALSE;
    z = a;
    if (!gtk_text_iter_backward_char(&a)) return TRUE;
  } else {
    if (!gtk_text_iter_has_tag(&a, tag)) return FALSE;
    gtk_text_iter_forward_char(&a);
    z = a;
    if (!gtk_text_iter_forward_char(&z)) return TRUE;
  }
  gtk_text_buffer_begin_user_action(t->buf);
  gtk_text_buffer_delete_interactive(t->buf, &a, &z, TRUE);
  gtk_text_buffer_end_user_action(t->buf);
  gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(t->view), gtk_text_buffer_get_insert(t->buf));
  return TRUE;
}

static void copy_folded(GtkTextView *v, TextDoc *t) {
  GtkTextIter a, z;
  if (!gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) return;
  char *s = fold_text(t, &a, &z, FALSE);
  gtk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(v), GDK_SELECTION_CLIPBOARD), s, -1);
  g_free(s);
}

static void on_copy(GtkTextView *v, TextDoc *t) {
  if (!t->folded) return;
  g_signal_stop_emission_by_name(v, "copy-clipboard");
  copy_folded(v, t);
}

static void on_cut(GtkTextView *v, TextDoc *t) {
  if (!t->folded) return;
  g_signal_stop_emission_by_name(v, "cut-clipboard");
  copy_folded(v, t);
  gtk_text_buffer_delete_selection(t->buf, TRUE, gtk_text_view_get_editable(v));
  gtk_text_view_scroll_mark_onscreen(v, gtk_text_buffer_get_insert(t->buf));
}

static void primary_get(GtkClipboard *c, GtkSelectionData *d, guint info, gpointer owner) {
  TextDoc *t = g_object_get_data(owner, "textdoc");
  GtkTextIter a, z;
  if (!t || !gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) return;
  char *s = fold_text(t, &a, &z, FALSE);
  gtk_selection_data_set_text(d, s, -1);
  g_free(s);
}
static void primary_clear(GtkClipboard *c, gpointer owner) {}

static void fold_sync_primary(TextDoc *t, gboolean leaving) {
  gboolean off = t->folded && !leaving && gtk_widget_get_realized(t->view);
  if (off == t->primary_off) return;
  GtkClipboard *c = gtk_widget_get_clipboard(t->view, GDK_SELECTION_PRIMARY);
  if (off) gtk_text_buffer_remove_selection_clipboard(t->buf, c);
  else gtk_text_buffer_add_selection_clipboard(t->buf, c);
  t->primary_off = off;
}
static void on_view_realize(GtkWidget *v, TextDoc *t) { fold_sync_primary(t, FALSE); }
static void on_view_unrealize(GtkWidget *v, TextDoc *t) { fold_sync_primary(t, TRUE); }

static void fold_primary(TextDoc *t) {
  GtkTextIter a, z;
  if (!gtk_widget_has_screen(t->view) || !gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) return;
  GtkClipboard *c = gtk_widget_get_clipboard(t->view, GDK_SELECTION_PRIMARY);
  GtkTargetList *l = gtk_target_list_new(NULL, 0);
  gtk_target_list_add_text_targets(l, 0);
  int n;
  GtkTargetEntry *e = gtk_target_table_new_from_list(l, &n);
  gtk_clipboard_set_with_owner(c, e, n, primary_get, primary_clear, G_OBJECT(t->view));
  gtk_target_table_free(e, n);
  gtk_target_list_unref(l);
}

static void on_drag_get(GtkWidget *v, GdkDragContext *ctx, GtkSelectionData *d, guint info, guint time, TextDoc *t) {
  if (!t->folded || gtk_selection_data_get_target(d) == gdk_atom_intern_static_string("GTK_TEXT_BUFFER_CONTENTS")) return;
  GtkTextIter a, z;
  if (!gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) return;
  char *s = fold_text(t, &a, &z, FALSE);
  gtk_selection_data_set_text(d, s, -1);
  g_free(s);
}

static gboolean op_key(OdDoc *doc, GdkEventKey *e) {
  TextDoc *t = doc->priv;
  if (!gtk_widget_has_focus(t->view)) return FALSE;
  guint mods = e->state & gtk_accelerator_get_default_mod_mask();
  guint k = gdk_keyval_to_lower(e->keyval);
  if (!t->editing || t->preview) {
    if (!mods && (k == GDK_KEY_space || k == GDK_KEY_Page_Down)) {
      GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(t->scroll));
      gtk_adjustment_set_value(v, gtk_adjustment_get_value(v) + gtk_adjustment_get_page_size(v) * 0.9);
      return TRUE;
    }
    return FALSE;
  }
  if (mods == GDK_CONTROL_MASK) {
    switch (k) {
    case GDK_KEY_z: undo(t); return TRUE;
    case GDK_KEY_y: redo(t); return TRUE;
    case GDK_KEY_b: if (t->md) { wrap_inline(t, "**"); return TRUE; } break;
    case GDK_KEY_i: if (t->md) { wrap_inline(t, "*"); return TRUE; } break;
    case GDK_KEY_k: if (t->md) { insert_link(t); return TRUE; } break;
    default: break;
    }
  }
  if (mods == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && k == GDK_KEY_z) { redo(t); return TRUE; }
  if (!mods && (e->keyval == GDK_KEY_BackSpace || e->keyval == GDK_KEY_Delete || e->keyval == GDK_KEY_KP_Delete) &&
      fold_key(t, e->keyval == GDK_KEY_BackSpace ? GDK_KEY_BackSpace : GDK_KEY_Delete)) return TRUE;
  if (mods == (GDK_CONTROL_MASK | GDK_MOD1_MASK) && t->md && k >= GDK_KEY_1 && k <= GDK_KEY_3) { line_prefix(t, k - GDK_KEY_0); return TRUE; }
  if (!mods && (e->keyval == GDK_KEY_Return || e->keyval == GDK_KEY_KP_Enter) && t->md) return continue_list(t);
  if (!mods && e->keyval == GDK_KEY_Tab && !t->md) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(t->buf, &it, gtk_text_buffer_get_insert(t->buf));
    gtk_text_buffer_insert(t->buf, &it, "\t", 1);
    return TRUE;
  }
  return FALSE;
}

static void op_free(OdDoc *doc) {
  TextDoc *t = doc->priv;
  if (t->hl_timer) g_source_remove(t->hl_timer);
  if (t->code_timer) g_source_remove(t->code_timer);
  code_stop(t);
  if (t->fold_at) g_array_unref(t->fold_at);
  if (gtk_widget_has_screen(t->view) && gtk_clipboard_get_owner(gtk_widget_get_clipboard(t->view, GDK_SELECTION_PRIMARY)) == G_OBJECT(t->view))
    gtk_clipboard_clear(gtk_widget_get_clipboard(t->view, GDK_SELECTION_PRIMARY));
  g_object_set_data(G_OBJECT(t->view), "textdoc", NULL);
  g_ptr_array_unref(t->undo);
  g_ptr_array_unref(t->redo);
  g_ptr_array_unref(t->wide);
  g_ptr_array_unref(t->panels);
  g_ptr_array_unref(t->maths);
  g_hash_table_unref(t->anchors);
  g_object_unref(t->css);
  if (t->show_id) g_source_remove(t->show_id);
  od_ai_mark_free(t->mark);
  g_free(t->ai_before); g_free(t->ai_after);
  g_free(t->ai_fmt_before); g_free(t->ai_fmt_after);
  if (t->found) g_array_unref(t->found);
  if (t->spell) g_hash_table_unref(t->spell);
  g_free(t->found_key);
  g_free(t->find_last);
  g_free(t->source);
  g_free(t->encoding);
  g_free(t);
}

gboolean od_text_sniff(const char *path) {
  char *ext = od_ext(path);
  gboolean bare = !*ext;
  g_free(ext);
  FILE *f = fopen(path, "rb");
  if (!f) return FALSE;
  char buf[8192];
  size_t n = fread(buf, 1, sizeof buf, f);
  fclose(f);
  if (!n || memchr(buf, 0, n)) return FALSE;
  if (!bare && !(n > 2 && buf[0] == '#' && buf[1] == '!')) return FALSE;
  const char *end;
  if (!g_utf8_validate(buf, n, &end) && (n < sizeof buf || (size_t)(end - buf) < n - 4)) return FALSE;
  int ctrl = 0;
  for (size_t i = 0; i < n; i++) { guchar c = buf[i]; if (c < 32 && c != '\n' && c != '\r' && c != '\t' && c != '\f' && c != 27) ctrl++; }
  return ctrl * 100 <= (int)n;
}

static const OdDocOps text_ops = {
  .zoom = op_zoom,
  .get_zoom = op_get_zoom,
  .set_editing = op_set_editing,
  .save = op_save,
  .find = op_find,
  .find_count = op_find_count,
  .replace = op_replace,
  .print_begin = op_print_begin,
  .print_size = op_print_size,
  .print_page = op_print_page,
  .print_end = op_print_end,
  .draft = op_draft,
  .key_press = op_key,
  .free = op_free,
};

static void drop_mark(TextDoc *t) {
  if (t->ma) gtk_text_buffer_delete_mark(t->buf, t->ma);
  if (t->mz) gtk_text_buffer_delete_mark(t->buf, t->mz);
  t->ma = t->mz = NULL;
  t->mark_cell = NULL;
  if (t->mark) od_ai_mark_clear(t->mark);
}

static gboolean draw_mark(GtkWidget *w, cairo_t *cr, TextDoc *t) {
  if (!od_ai_mark_visible(t->mark)) return FALSE;
  GdkRectangle r[40];
  int n = 0;
  if (t->mark_cell) {
    int x, y;
    if (!gtk_widget_translate_coordinates(t->mark_cell, w, 0, 0, &x, &y)) return FALSE;
    r[n++] = (GdkRectangle){x + 3, y + 3, gtk_widget_get_allocated_width(t->mark_cell) - 6, gtk_widget_get_allocated_height(t->mark_cell) - 6};
  } else if (t->ma) {
    GtkTextIter a, z, e;
    gtk_text_buffer_get_iter_at_mark(t->buf, &a, t->ma);
    gtk_text_buffer_get_iter_at_mark(t->buf, &z, t->mz);
    while (n < 40 && gtk_text_iter_compare(&a, &z) < 0) {
      GdkRectangle p, q;
      e = a;
      if (!gtk_text_view_forward_display_line_end(GTK_TEXT_VIEW(w), &e) && gtk_text_iter_equal(&e, &a)) gtk_text_iter_forward_to_line_end(&e);
      if (gtk_text_iter_compare(&e, &z) > 0) e = z;
      gtk_text_view_get_iter_location(GTK_TEXT_VIEW(w), &a, &p);
      gtk_text_view_get_iter_location(GTK_TEXT_VIEW(w), &e, &q);
      int x, y;
      gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(w), GTK_TEXT_WINDOW_WIDGET, p.x, p.y, &x, &y);
      int wd = q.y == p.y ? q.x - p.x : 0;
      if (wd > 0) r[n++] = (GdkRectangle){x, y, wd, p.height};
      a = e;
      GtkTextIter next = a;
      if (!gtk_text_view_forward_display_line(GTK_TEXT_VIEW(w), &next)) break;
      gtk_text_view_backward_display_line_start(GTK_TEXT_VIEW(w), &next);
      if (gtk_text_iter_compare(&next, &a) <= 0) { if (!gtk_text_iter_forward_char(&a)) break; } else a = next;
    }
  }
  od_ai_mark_draw(t->mark, cr, r, n, TRUE, 1);
  return FALSE;
}

static gboolean in_source(TextDoc *t) { return !t->md || (t->editing && !t->preview); }
static char *ai_source(TextDoc *t) { return in_source(t) ? buffer_text(t) : g_strdup(t->source); }

static gboolean ai_lines(const char *at, int count, int *a, int *b, GError **error) {
  const char *p = at;
  char *e;
  while (*p == ' ') p++;
  if (*p == 'L' || *p == 'l') p++;
  long x = strtol(p, &e, 10), y = x;
  if (e != p) {
    while (*e == ' ') e++;
    if (*e == '-') {
      p = e + 1;
      while (*p == ' ') p++;
      if (*p == 'L' || *p == 'l') p++;
      y = strtol(p, &e, 10);
      if (e == p) y = x;
    }
  }
  if (x < 1 || x > count || y < x) { g_set_error(error, OD_AI_ERROR, 0, "No line \"%s\"; lines are L1 to L%d.", at, count); return FALSE; }
  *a = x - 1;
  *b = MIN(y, count) - 1;
  return TRUE;
}

static char *ai_overview(OdDoc *doc) {
  TextDoc *t = doc->priv;
  char *src = ai_source(t), **l = g_strsplit(src, "\n", -1);
  int n = g_strv_length(l), shown = 0;
  GString *s = g_string_new(NULL);
  g_string_append_printf(s, "Kind: %s, %d lines (L1-L%d), %d characters.\n", t->md ? "Markdown text (LaTeX math in $…$ and $$…$$ is shown typeset)" : "plain text", n, n, (int)g_utf8_strlen(src, -1));
  int fi = format_index(t->encoding, t->bom);
  g_string_append_printf(s, "File format: %s, %s line ends. No pages: paper size and orientation are chosen when printing or saving as PDF (menu > Print).\n",
                         fi >= 0 ? formats[fi].ai : t->encoding, t->crlf ? "CRLF" : "LF");
  if (t->editing && !t->preview) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(t->buf, &it, gtk_text_buffer_get_insert(t->buf));
    g_string_append_printf(s, "The caret is on L%d.\n", fold_line(t, &it, NULL) + 1);
  }
  gboolean fence = FALSE;
  for (int i = 0; t->md && i < n && s->len < OD_AI_OVERVIEW_MAX - 400; i++) {
    if (g_str_has_prefix(l[i], "```")) fence = !fence;
    if (fence || l[i][0] != '#') continue;
    if (!shown++) g_string_append(s, "Headings:\n");
    g_string_append_printf(s, "L%d %.160s\n", i + 1, l[i]);
  }
  if (!shown) {
    g_string_append(s, "It begins:\n");
    for (int i = 0; i < n && i < 12 && s->len < 1500; i++) { char *c = od_find_context(l[i], 0, 80); g_string_append_printf(s, "L%d\t%s\n", i + 1, c); g_free(c); }
  }
  g_strfreev(l);
  g_free(src);
  char *r = g_utf8_make_valid(s->str, s->len);
  g_string_free(s, TRUE);
  return r;
}

static char *ai_read(OdDoc *doc, const char *at, int max, GError **error) {
  TextDoc *t = doc->priv;
  char *src = ai_source(t), **l = g_strsplit(src, "\n", -1);
  g_free(src);
  int n = g_strv_length(l), a = 0, b = n - 1, i;
  if (at && *at && !ai_lines(at, n, &a, &b, error)) { g_strfreev(l); return NULL; }
  GString *s = g_string_new(NULL);
  for (i = a; i <= b; i++) {
    int room = max - (int)s->len - 120;
    if ((int)strlen(l[i]) > room && i > a) break;
    if ((int)strlen(l[i]) > room) { char *c = g_utf8_make_valid(l[i], MAX(0, room)); g_string_append_printf(s, "L%d\t%s… (long line cut)\n", i + 1, c); g_free(c); }
    else g_string_append_printf(s, "L%d\t%s\n", i + 1, l[i]);
  }
  if (i <= b) g_string_append_printf(s, "… %d more lines, read \"L%d-L%d\"", b - i + 1, i + 1, b + 1);
  g_strfreev(l);
  return g_string_free(s, FALSE);
}

static char *ai_search(OdDoc *doc, const char *q, GError **error) {
  TextDoc *t = doc->priv;
  char *src = ai_source(t), **l = g_strsplit(src, "\n", -1);
  g_free(src);
  GString *s = g_string_new(NULL);
  OdFind *f = od_find_new(q);
  int hits = 0;
  for (int level = 0; level < 2 && !hits; level++) {
    for (int i = 0; l[i] && hits < OD_AI_HITS_MAX; i++) {
      int at = od_find_in(f, l[i], 0, level);
      if (at < 0) continue;
      char *c = od_find_context(l[i], at, 70);
      g_string_append_printf(s, "L%d\t%s\n", i + 1, c);
      g_free(c);
      hits++;
    }
    if (hits && level) g_string_prepend(s, "The exact phrase is not there; lines with all these words (other endings allowed):\n");
  }
  if (!hits) g_string_append(s, "Nothing found. Try other words, or read the text.");
  else if (hits >= OD_AI_HITS_MAX) g_string_append(s, "… more places exist; search for something more specific.\n");
  od_find_free(f);
  g_strfreev(l);
  return g_string_free(s, FALSE);
}

static char *plain_line(const char *l) {
  static GRegex *lead, *link, *mark;
  if (!lead) {
    lead = g_regex_new("^\\s*(?:#{1,6}\\s+|>\\s*|[-*+]\\s+(?:\\[[ xX]\\]\\s+)?|\\d+[.)]\\s+)*", 0, 0, NULL);
    link = g_regex_new("!?\\[([^\\]]*)\\]\\([^)]*\\)", 0, 0, NULL);
    mark = g_regex_new("\\*\\*|__|~~|`|(?<!\\w)[*_]|[*_](?!\\w)|\\\\(?=[\\\\`*_\\[\\]<>#|~!+=-])", 0, 0, NULL);
  }
  char *a = g_regex_replace_literal(lead, l, -1, 0, "", 0, NULL), *b = g_regex_replace(link, a, -1, 0, "\\1", 0, NULL), *c = g_regex_replace_literal(mark, b, -1, 0, "", 0, NULL);
  g_free(a); g_free(b);
  return g_strstrip(c);
}

static GtkWidget *find_cell(TextDoc *t, OdFind *f) {
  for (guint i = 0; i < t->wide->len; i++) {
    GtkWidget *sw = t->wide->pdata[i], *g = GTK_IS_BIN(sw) ? gtk_bin_get_child(GTK_BIN(sw)) : NULL;
    if (GTK_IS_VIEWPORT(g)) g = gtk_bin_get_child(GTK_BIN(g));
    if (!GTK_IS_GRID(g)) continue;
    GList *k = gtk_container_get_children(GTK_CONTAINER(g));
    GtkWidget *hit = NULL;
    for (GList *l = g_list_last(k); l && !hit; l = l->prev) if (od_find_in(f, gtk_label_get_text(l->data), 0, 0) >= 0) hit = l->data;
    g_list_free(k);
    if (hit) return hit;
  }
  return NULL;
}

static gboolean locate(TextDoc *t, char **l, int a, int b, const char *quote, GtkTextIter *x, GtkTextIter *y) {
  if (quote && !*quote) quote = NULL;
  OdFind *f = quote ? od_find_new(quote) : NULL;
  gboolean ok = FALSE;
  if (in_source(t)) {
    fold_iter_at_line(t, x, a);
    fold_iter_at_line(t, y, b);
    fold_line_end(t, y);
    ok = TRUE;
    if (f) {
      char *s = fold_text(t, x, y, FALSE);
      int at = od_find_in(f, s, 0, 0);
      if (at >= 0) {
        int off = fold_real(t, gtk_text_iter_get_offset(x)) + g_utf8_strlen(s, at), end = off + (int)g_utf8_strlen(quote, -1);
        int ye = gtk_text_iter_get_offset(y);
        gtk_text_buffer_get_iter_at_offset(t->buf, x, fold_buf(t, off));
        gtk_text_buffer_get_iter_at_offset(t->buf, y, MIN(ye, fold_buf_end(t, off, end)));
      }
      g_free(s);
    }
  } else {
    GtkTextIter p0, p1;
    gtk_text_buffer_get_bounds(t->buf, &p0, &p1);
    char *page = gtk_text_buffer_get_slice(t->buf, &p0, &p1, FALSE), *want = NULL;
    int line = a;
    while (line <= b && !want) { char *p = plain_line(l[line]); if (*p && !g_str_has_prefix(p, "```")) want = p; else { g_free(p); line++; } }
    if (want && strchr(want, '|') && l[line][0] == '|') {
      char **cells = g_strsplit(l[line] + 1, "|", -1);
      for (char **c = cells; *c && !t->mark_cell; c++) {
        char *p = quote ? g_strdup(quote) : plain_line(*c);
        OdFind *g = od_find_new(p);
        if (*p) t->mark_cell = find_cell(t, g);
        od_find_free(g); g_free(p);
      }
      g_strfreev(cells);
    } else if (want) {
      int before = 0;
      OdFind *w = od_find_new(want);
      for (int i = 0; i < line; i++) { char *p = plain_line(l[i]); if (od_find_in(w, p, 0, 0) >= 0) before++; g_free(p); }
      int at = -1;
      for (int i = 0, from = 0; i <= before; i++) { int n = od_find_in(w, page, from, 0); if (n < 0) break; at = n; from = n + 1; }
      if (at >= 0) {
        int off = g_utf8_strlen(page, at), len = g_utf8_strlen(want, -1);
        gtk_text_buffer_get_iter_at_offset(t->buf, x, off);
        *y = *x;
        if (b > line) {
          for (int i = b; i > line; i--) {
            char *p = plain_line(l[i]);
            OdFind *g = od_find_new(p);
            int n = *p ? od_find_in(g, page, at + 1, 0) : -1;
            if (n >= 0) { gtk_text_buffer_get_iter_at_offset(t->buf, y, g_utf8_strlen(page, n) + g_utf8_strlen(p, -1)); i = 0; }
            od_find_free(g); g_free(p);
          }
          if (gtk_text_iter_equal(x, y)) gtk_text_iter_forward_chars(y, len);
        } else gtk_text_iter_forward_chars(y, len);
        int q = f ? od_find_in(f, page, at, 0) : -1;
        if (q >= 0 && g_utf8_strlen(page, q) < gtk_text_iter_get_offset(y) + 200) {
          gtk_text_buffer_get_iter_at_offset(t->buf, x, g_utf8_strlen(page, q));
          *y = *x;
          gtk_text_iter_forward_chars(y, g_utf8_strlen(quote, -1));
        }
        ok = TRUE;
      }
      od_find_free(w);
    }
    g_free(want); g_free(page);
  }
  od_find_free(f);
  return ok;
}

static void reveal(TextDoc *t, GtkTextIter *x, GtkTextIter *y) {
  GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(t->scroll));
  double top, h;
  if (t->mark_cell) {
    int cx, cy;
    gtk_widget_translate_coordinates(t->mark_cell, t->view, 0, 0, &cx, &cy);
    top = cy + gtk_adjustment_get_value(v);
    h = gtk_widget_get_allocated_height(t->mark_cell);
  } else {
    t->ma = gtk_text_buffer_create_mark(t->buf, NULL, x, TRUE);
    t->mz = gtk_text_buffer_create_mark(t->buf, NULL, y, FALSE);
    GdkRectangle p, q;
    gtk_text_view_get_iter_location(GTK_TEXT_VIEW(t->view), x, &p);
    gtk_text_view_get_iter_location(GTK_TEXT_VIEW(t->view), y, &q);
    top = p.y + gtk_text_view_get_top_margin(GTK_TEXT_VIEW(t->view));
    h = q.y + q.height - p.y;
  }
  double ps = gtk_adjustment_get_page_size(v);
  od_ai_scroll(t->view, v, h > ps * .7 ? top - 40 : top + h / 2 - ps * .42);
  od_ai_mark_start(t->mark);
}

static gboolean ai_show(OdDoc *doc, const char *at, const char *quote, GError **error) {
  TextDoc *t = doc->priv;
  char *src = ai_source(t), **l = g_strsplit(src, "\n", -1);
  int a, b;
  g_free(src);
  gboolean ok = ai_lines(at, g_strv_length(l), &a, &b, error);
  if (ok) {
    GtkTextIter x, y;
    drop_mark(t);
    if (locate(t, l, a, b, quote, &x, &y) || t->mark_cell) reveal(t, &x, &y);
    else { g_set_error(error, OD_AI_ERROR, 0, "That line is not visible on the page (empty or markup only). Choose a line with text."); ok = FALSE; }
  }
  g_strfreev(l);
  return ok;
}

static void ai_clear(OdDoc *doc) { od_ai_mark_clear(((TextDoc *)doc->priv)->mark); }

static char *ai_selection(OdDoc *doc) {
  TextDoc *t = doc->priv;
  GtkTextIter a, z;
  if (!gtk_text_buffer_get_selection_bounds(t->buf, &a, &z)) return NULL;
  char *s = t->folded ? fold_text(t, &a, &z, FALSE) : gtk_text_buffer_get_text(t->buf, &a, &z, FALSE), *r;
  if (g_utf8_strlen(s, -1) > OD_AI_READ_MAX / 4) { char *c = g_utf8_substring(s, 0, OD_AI_READ_MAX / 4); g_free(s); s = c; }
  if (in_source(t)) r = g_strdup_printf("L%d-L%d\n%s", fold_line(t, &a, NULL) + 1, fold_line(t, &z, NULL) + 1, s);
  else r = g_strdup_printf("(search for these words to get the line)\n%s", s);
  g_free(s);
  return r;
}

static char *ai_edit(TextDoc *t, JsonArray *ops, JsonArray *changes, int *first, int *format, int *crlf, GError **error) {
  char *src = ai_source(t), **l = g_strsplit(src, "\n", -1);
  int n = g_strv_length(l);
  char **body = g_new0(char *, n), **after = g_new0(char *, n + 1);
  gboolean *gone = g_new0(gboolean, n), *used = g_new0(gboolean, n), ok = TRUE;
  *first = n;
  *format = *crlf = -1;
  for (guint i = 0; ok && i < json_array_get_length(ops); i++) {
    JsonObject *o = od_js_at(ops, i);
    const char *op = od_js_str(o, "op", ""), *at = od_js_str(o, "at", ""), *text = od_js_str(o, "text", NULL);
    GError *e = NULL;
    int a = 0, b = 0;
    char anchor[48];
    ok = FALSE;
    if (!strcmp(op, "set") || !strcmp(op, "delete")) {
      if (!ai_lines(at, n, &a, &b, &e)) { g_set_error(error, OD_AI_ERROR, 0, "op %u: %s", i + 1, e->message); g_error_free(e); break; }
      if (*op == 's' && !text) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"text\" is needed", i + 1); break; }
      gboolean clash = FALSE;
      for (int k = a; k <= b; k++) clash |= used[k];
      if (clash) { g_set_error(error, OD_AI_ERROR, 0, "op %u: these lines are already changed by an earlier operation; combine them", i + 1); break; }
      GString *old = g_string_new(NULL);
      for (int k = a; k <= b; k++) { used[k] = gone[k] = TRUE; g_string_append_printf(old, "%s%s", k > a ? "\n" : "", l[k]); }
      if (*op == 's') { gone[a] = FALSE; body[a] = g_strdup(text); if (g_str_has_suffix(body[a], "\n")) body[a][strlen(body[a]) - 1] = 0; }
      g_snprintf(anchor, sizeof anchor, a == b ? "L%d" : "L%d-L%d", a + 1, b + 1);
      if (changes) od_ai_change(changes, anchor, old->str, *op == 's' ? text : NULL);
      g_string_free(old, TRUE);
      *first = MIN(*first, a);
    } else if (!strcmp(op, "insert")) {
      const char *where = od_js_str(o, "after", at);
      if (!text) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"text\" is needed", i + 1); break; }
      if (!g_ascii_strcasecmp(where, "L0") || !strcmp(where, "0")) b = -1;
      else if (!g_ascii_strcasecmp(where, "end") || !*where) b = n - 1;
      else if (!ai_lines(where, n, &a, &b, &e)) { g_set_error(error, OD_AI_ERROR, 0, "op %u: %s L0 = before the first line, \"end\" = at the end.", i + 1, e->message); g_error_free(e); break; }
      char *was = after[b + 1];
      after[b + 1] = was ? g_strconcat(was, "\n", text, NULL) : g_strdup(text);
      g_free(was);
      g_snprintf(anchor, sizeof anchor, "L%d", MAX(1, b + 1));
      if (changes) od_ai_change(changes, anchor, NULL, text);
      *first = MIN(*first, b + 1);
    } else if (!strcmp(op, "replace")) {
      const char *find = od_js_str(o, "find", ""), *with = od_js_str(o, "with", "");
      if (!*find) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"find\" is needed", i + 1); break; }
      if (strchr(find, '\n')) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"find\" must be within one line; use \"set\" for several lines", i + 1); break; }
      b = n - 1;
      if (*at && !ai_lines(at, n, &a, &b, &e)) { g_set_error(error, OD_AI_ERROR, 0, "op %u: %s", i + 1, e->message); g_error_free(e); break; }
      int count = 0;
      for (int k = a; k <= b; k++) {
        const char *cur = body[k] ? body[k] : l[k];
        if (gone[k] || !strstr(cur, find)) continue;
        char **p = g_strsplit(cur, find, -1), *now = g_strjoinv(with, p);
        g_strfreev(p);
        g_snprintf(anchor, sizeof anchor, "L%d", k + 1);
        if (changes && count < 200) od_ai_change(changes, anchor, cur, now);
        g_free(body[k]);
        body[k] = now;
        used[k] = TRUE;
        *first = MIN(*first, k);
        count++;
      }
      if (!count) { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"%s\" was not found; copy it exactly, capitals matter", i + 1, find); break; }
    } else if (!strcmp(op, "file_format")) {
      const char *enc = od_js_str(o, "encoding", NULL), *ends = od_js_str(o, "line_endings", NULL);
      if (!enc && !ends) { g_set_error(error, OD_AI_ERROR, 0, "op %u: give \"encoding\" and/or \"line_endings\"", i + 1); break; }
      if (enc) {
        int k = -1;
        for (guint j = 0; j < G_N_ELEMENTS(formats); j++) if (!g_ascii_strcasecmp(enc, formats[j].ai)) k = j;
        if (k < 0 && (!g_ascii_strcasecmp(enc, "UTF8"))) k = 0;
        if (k < 0 && (!g_ascii_strcasecmp(enc, "cp1251") || !g_ascii_strcasecmp(enc, "windows1251"))) k = 3;
        if (k < 0 && !g_ascii_strcasecmp(enc, "ISO-8859-1")) k = 5;
        if (k < 0 && (!g_ascii_strcasecmp(enc, "cp1252") || !g_ascii_strcasecmp(enc, "windows1252"))) k = 6;
        if (k < 0) { g_set_error(error, OD_AI_ERROR, 0, "op %u: unknown encoding \"%s\"; use UTF-8, UTF-8 BOM, UTF-16, Windows-1251, KOI8-R, Latin-1 or Windows-1252", i + 1, enc); break; }
        *format = k;
      }
      if (ends) {
        if (!g_ascii_strcasecmp(ends, "LF")) *crlf = 0;
        else if (!g_ascii_strcasecmp(ends, "CRLF")) *crlf = 1;
        else { g_set_error(error, OD_AI_ERROR, 0, "op %u: \"line_endings\" must be \"LF\" or \"CRLF\"", i + 1); break; }
      }
      if (changes) {
        int fi = format_index(t->encoding, t->bom);
        char *before = g_strdup_printf("%s, %s", fi >= 0 ? formats[fi].ai : t->encoding, t->crlf ? "CRLF" : "LF");
        char *after = g_strdup_printf("%s, %s", *format >= 0 ? formats[*format].ai : fi >= 0 ? formats[fi].ai : t->encoding, *crlf >= 0 ? (*crlf ? "CRLF" : "LF") : t->crlf ? "CRLF" : "LF");
        od_ai_change(changes, _("Файл"), before, after);
        g_free(before); g_free(after);
      }
    } else { g_set_error(error, OD_AI_ERROR, 0, "op %u: unknown op \"%s\"; use set, insert, delete, replace or file_format", i + 1, op); break; }
    ok = TRUE;
  }
  char *r = NULL;
  if (ok) {
    GString *s = g_string_new(NULL);
    gboolean any = FALSE;
    for (int i = -1; i < n; i++) {
      if (i >= 0 && !gone[i]) { if (any) g_string_append_c(s, '\n'); g_string_append(s, body[i] ? body[i] : l[i]); any = TRUE; }
      if (after[i + 1]) { if (any) g_string_append_c(s, '\n'); g_string_append(s, after[i + 1]); any = TRUE; }
    }
    r = g_string_free(s, FALSE);
    if (!g_utf8_validate(r, -1, NULL)) { char *v = g_utf8_make_valid(r, -1); g_free(r); r = v; }
  }
  for (int i = 0; i < n; i++) g_free(body[i]);
  for (int i = 0; i <= n; i++) g_free(after[i]);
  g_free(body); g_free(after); g_free(gone); g_free(used); g_free(src);
  g_strfreev(l);
  return r;
}

static JsonArray *ai_preview(OdDoc *doc, JsonArray *ops, GError **error) {
  JsonArray *c = json_array_new();
  int first, format, crlf;
  TextDoc *t = doc->priv;
  char *r = ai_edit(t, ops, c, &first, &format, &crlf, error);
  if (!r) { json_array_unref(c); return NULL; }
  if (format > 0 && formats[format].enc) {
    char *test = g_convert(r, -1, formats[format].enc, "UTF-8", NULL, NULL, NULL);
    if (!test) { g_set_error(error, OD_AI_ERROR, 0, "the text has characters that %s cannot store; keep UTF-8", formats[format].ai); g_free(r); json_array_unref(c); return NULL; }
    g_free(test);
  }
  g_free(r);
  return c;
}

static void push(TextDoc *t, gboolean insert, int offset, const char *text, gboolean chain) {
  Edit *e = g_new0(Edit, 1);
  *e = (Edit){insert, offset, g_strdup(text), 0, chain};
  g_ptr_array_add(t->undo, e);
}

static void swap_source(TextDoc *t, const char *old, const char *new, gboolean keep_undo) {
  const char *a = old, *b = new, *ea = old + strlen(old), *eb = new + strlen(new);
  while (*a && *a == *b) { a++; b++; }
  while (a > old && ((guchar)*a & 0xC0) == 0x80) { a--; b--; }
  while (ea > a && eb > b && ea[-1] == eb[-1]) { ea--; eb--; }
  while (*ea && ((guchar)*ea & 0xC0) == 0x80) { ea++; eb++; }
  char *del = g_strndup(a, ea - a), *ins = g_strndup(b, eb - b);
  int off = g_utf8_strlen(old, a - old), bo = off, be = off + g_utf8_strlen(del, -1);
  if (t->folded && in_source(t)) {
    be = fold_buf_end(t, off, be);
    bo = fold_buf(t, off);
    GtkTextIter x, y;
    gtk_text_buffer_get_iter_at_offset(t->buf, &x, bo);
    gtk_text_buffer_get_iter_at_offset(t->buf, &y, be);
    g_free(del);
    del = fold_text(t, &x, &y, TRUE);
  }
  if (keep_undo) {
    g_ptr_array_set_size(t->redo, 0);
    if (*del) push(t, FALSE, bo, del, FALSE);
    if (*ins) push(t, TRUE, bo, ins, *del != 0);
  }
  if (in_source(t)) {
    GtkTextIter x, y;
    t->applying = TRUE;
    gtk_text_buffer_get_iter_at_offset(t->buf, &x, bo);
    gtk_text_buffer_get_iter_at_offset(t->buf, &y, be);
    gtk_text_buffer_delete(t->buf, &x, &y);
    gtk_text_buffer_insert(t->buf, &x, ins, -1);
    t->applying = FALSE;
    highlight_source(t);
  }
  if (t->md) { g_free(t->source); t->source = g_strdup(new); }
  if (!in_source(t)) {
    GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(t->scroll));
    double at = gtk_adjustment_get_value(v);
    render_markdown(t);
    relayout(t, gtk_widget_get_allocated_width(t->view));
    GtkTextIter top;
    gtk_text_buffer_get_start_iter(t->buf, &top);
    gtk_text_buffer_place_cursor(t->buf, &top);
    gtk_adjustment_set_value(v, at);
  }
  g_free(del); g_free(ins);
  sync_undo(t);
  od_doc_set_modified(t->doc, TRUE);
  update_status(t);
}

static gboolean show_change(gpointer data) {
  TextDoc *t = data;
  t->show_id = 0;
  char *src = ai_source(t), **l = g_strsplit(src, "\n", -1);
  int n = g_strv_length(l);
  GtkTextIter x, y;
  drop_mark(t);
  if (t->show_b < n && (locate(t, l, t->show_a, t->show_b, NULL, &x, &y) || t->mark_cell)) reveal(t, &x, &y);
  g_strfreev(l);
  g_free(src);
  return G_SOURCE_REMOVE;
}

static gboolean ai_apply(OdDoc *doc, JsonArray *ops, GError **error) {
  TextDoc *t = doc->priv;
  JsonArray *c = json_array_new();
  int first, format, crlf;
  char *old = ai_source(t), *new = ai_edit(t, ops, c, &first, &format, &crlf, error);
  if (!new) { g_free(old); json_array_unref(c); return FALSE; }
  if (format > 0 && formats[format].enc) {
    char *test = g_convert(new, -1, formats[format].enc, "UTF-8", NULL, NULL, NULL);
    if (!test) { g_set_error(error, OD_AI_ERROR, 0, "the text has characters that %s cannot store; keep UTF-8", formats[format].ai); g_free(old); g_free(new); json_array_unref(c); return FALSE; }
    g_free(test);
  }
  const char *after = NULL;
  for (guint i = 0; i < json_array_get_length(c) && !after; i++) { const char *s = od_js_str(od_js_at(c, i), "after", ""); if (*s) after = s; }
  drop_mark(t);
  gboolean text = strcmp(old, new) != 0;
  if (text) swap_source(t, old, new, TRUE);
  g_free(t->ai_before); g_free(t->ai_after);
  g_clear_pointer(&t->ai_fmt_before, g_free);
  g_clear_pointer(&t->ai_fmt_after, g_free);
  if (format >= 0 || crlf >= 0) {
    char *was = fmt_now(t);
    set_format(t, format, crlf, text, NULL);
    t->ai_fmt_after = fmt_now(t);
    if (strcmp(was, t->ai_fmt_after)) t->ai_fmt_before = was;
    else { g_free(was); g_clear_pointer(&t->ai_fmt_after, g_free); }
  }
  t->ai_before = old;
  t->ai_after = new;
  char **l = g_strsplit(new, "\n", -1);
  int n = g_strv_length(l), a = CLAMP(first, 0, n - 1), lines = 0;
  for (const char *p = after; p && *p; p++) lines += *p == '\n';
  t->show_a = a;
  t->show_b = MIN(n - 1, a + lines);
  if (!t->show_id) t->show_id = g_timeout_add(90, show_change, t);
  g_strfreev(l);
  json_array_unref(c);
  return TRUE;
}

static gboolean ai_undo(OdDoc *doc) {
  TextDoc *t = doc->priv;
  if (!t->ai_after) return FALSE;
  char *now = ai_source(t), *fmt = fmt_now(t);
  gboolean same = !strcmp(now, t->ai_after) && (!t->ai_fmt_after || !strcmp(fmt, t->ai_fmt_after));
  g_free(now);
  g_free(fmt);
  if (!same) return FALSE;
  drop_mark(t);
  if (t->ai_fmt_before) {
    fmt_set(t, t->ai_fmt_before);
    if (t->undo->len && ((Edit *)t->undo->pdata[t->undo->len - 1])->fmt_old) g_ptr_array_set_size(t->undo, t->undo->len - 1);
  }
  if (strcmp(t->ai_after, t->ai_before)) {
    swap_source(t, t->ai_after, t->ai_before, FALSE);
    if (t->undo->len) {
      Edit *e = t->undo->pdata[t->undo->len - 1];
      gboolean two = e->chain && !e->fmt_old;
      g_ptr_array_set_size(t->undo, t->undo->len - (two ? 2 : 1));
    }
  }
  sync_undo(t);
  g_clear_pointer(&t->ai_after, g_free);
  g_clear_pointer(&t->ai_before, g_free);
  g_clear_pointer(&t->ai_fmt_before, g_free);
  g_clear_pointer(&t->ai_fmt_after, g_free);
  return TRUE;
}

static const OdAiOps read_ai = {ai_overview, ai_read, ai_search, ai_show, ai_clear, ai_selection};
static const OdAiOps text_ai = {ai_overview, ai_read, ai_search, ai_show, ai_clear, ai_selection,
  "Line numbers refer to the text before this call. In Markdown files write Markdown.\n"
  "{\"op\":\"set\",\"at\":\"L3-L5\",\"text\":\"new text for these lines, may have several lines\"}\n"
  "{\"op\":\"insert\",\"after\":\"L5\",\"text\":\"new lines\"} (after L0 = at the top, \"end\" = at the end)\n"
  "{\"op\":\"delete\",\"at\":\"L7-L9\"}\n"
  "{\"op\":\"replace\",\"find\":\"exact words\",\"with\":\"other words\"} (everywhere, or only inside \"at\")\n"
  "In Markdown: a picture is ![name](relative/path.png); a code block is fenced with ``` lines.\n"
  "Math (LaTeX) is shown typeset: $x^2$ or \\(x^2\\) inside a line, $$…$$, \\[…\\] or a ```math block for a formula on its own line "
  "(fractions, roots, sums, integrals, Greek, matrices, cases, aligned). Write a dollar sign that is not math as \\$. "
  "Footnotes [^1] with a line \"[^1]: text\", YAML front matter, emoji :smile: and HTML like <sub>, <kbd>, <br> are shown too.\n"
  "{\"op\":\"file_format\",\"encoding\":\"UTF-8\",\"line_endings\":\"LF\"} (how the file is written when saved; encodings: UTF-8, UTF-8 BOM, UTF-16, "
  "Windows-1251, KOI8-R, Latin-1, Windows-1252; line_endings: LF or CRLF; either may be left out; the overview shows the current ones)",
  ai_preview, ai_apply, ai_undo};

static GtkWidget *bar_button(GtkWidget *bar, const char *icon, GCallback cb, TextDoc *t) {
  GtkWidget *b = od_button_new(icon, OD_ICON_EDIT);
  g_signal_connect(b, "clicked", cb, t);
  gtk_box_pack_start(GTK_BOX(bar), b, FALSE, FALSE, 0);
  return b;
}

static GtkWidget *build_bar(TextDoc *t) {
  GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  t->bar = bar;
  t->undo_btn = bar_button(bar, "arrow-back-up", G_CALLBACK(on_undo), t);
  t->redo_btn = bar_button(bar, "arrow-forward-up", G_CALLBACK(on_redo), t);
  gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
  if (t->md) {
    const char *styles[] = {_("Обычный текст"), _("Заголовок 1"), _("Заголовок 2"), _("Заголовок 3")};
    t->style_dd = od_dropdown_new(styles, 4, 0, on_style, t);
    gtk_widget_set_size_request(t->style_dd, 150, -1);
    gtk_box_pack_start(GTK_BOX(bar), t->style_dd, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
    bar_button(bar, "bold", G_CALLBACK(on_bold), t);
    bar_button(bar, "italic", G_CALLBACK(on_italic), t);
    bar_button(bar, "strikethrough", G_CALLBACK(on_strike), t);
    bar_button(bar, "code", G_CALLBACK(on_code_smart), t);
    od_hint_set(bar_button(bar, "math-function", G_CALLBACK(on_math), t), _("Формула"), NULL, _("$x^2$ внутри строки, $$ … $$ отдельной строкой"));
    bar_button(bar, "link", G_CALLBACK(on_link), t);
    bar_button(bar, "photo-plus", G_CALLBACK(on_image), t);
    gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
    bar_button(bar, "list", G_CALLBACK(on_bullets), t);
    bar_button(bar, "list-numbers", G_CALLBACK(on_numbers), t);
    bar_button(bar, "list-check", G_CALLBACK(on_tasks), t);
    bar_button(bar, "quote", G_CALLBACK(on_quote), t);
    gtk_box_pack_start(GTK_BOX(bar), od_separator_new(), FALSE, FALSE, 0);
    bar_button(bar, "table", G_CALLBACK(on_table), t);
    bar_button(bar, "separator-horizontal", G_CALLBACK(on_hr), t);
    GtkWidget *spacer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(bar), spacer, TRUE, TRUE, 0);
    t->preview_btn = od_toggle_new_with_label("eye", _("Просмотр"));
    g_signal_connect(t->preview_btn, "toggled", G_CALLBACK(on_preview), t);
    gtk_box_pack_end(GTK_BOX(bar), t->preview_btn, FALSE, FALSE, 0);
  } else {
    t->wrap_btn = od_toggle_new_with_label("text-wrap", _("Перенос строк"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(t->wrap_btn), t->wrap);
    g_signal_connect(t->wrap_btn, "toggled", G_CALLBACK(on_wrap), t);
    gtk_box_pack_start(GTK_BOX(bar), t->wrap_btn, FALSE, FALSE, 0);
    t->mono_btn = od_toggle_new_with_label("typography", _("Моноширинный"));
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(t->mono_btn), t->mono);
    g_signal_connect(t->mono_btn, "toggled", G_CALLBACK(on_mono), t);
    gtk_box_pack_start(GTK_BOX(bar), t->mono_btn, FALSE, FALSE, 0);
  }
  char *label = fmt_label(t);
  t->format_btn = od_button_new_with_label("file-text", label);
  g_free(label);
  g_signal_connect(t->format_btn, "clicked", G_CALLBACK(on_format), t);
  gtk_box_pack_end(GTK_BOX(bar), t->format_btn, FALSE, FALSE, 0);
  gtk_widget_show_all(bar);
  return bar;
}

static const char *text_css =
  "textview.od-text, textview.od-text text { background: #000; color: #ededed; }"
  "textview.od-text text selection { background: #fff; color: #000; }"
  "textview.od-text.od-source text { caret-color: #fff; }"
  ".od-md-table-scroll, .od-md-table-scroll viewport { background: transparent; border: 0; }"
  ".od-md-table { background: #0b0b0b; border: 1px solid #262626; border-radius: 8px; }"
  "label.od-md-cell { background: #0b0b0b; color: #dedede; font-size: 13px; font-weight: 500;"
  "  padding: 8px 10px; border-bottom: 1px solid #222; border-right: 1px solid #222; }"
  "label.od-md-head { background: #1d1d1d; color: #fff; font-weight: 700; border-bottom-color: #3a3a3a; }"
  "label.od-md-alt { background: #111; }"
  "label.od-md-last-col { border-right-width: 0; } label.od-md-last-row { border-bottom-width: 0; }"
  "label.od-md-tl { border-top-left-radius: 7px; } label.od-md-tr { border-top-right-radius: 7px; }"
  "label.od-md-bl { border-bottom-left-radius: 7px; } label.od-md-br { border-bottom-right-radius: 7px; }";

OdDoc *od_text_open(const char *path, GError **error) {
  gsize len;
  char *data;
  GFile *f = g_file_new_for_path(path);
  GFileInfo *info = g_file_query_info(f, G_FILE_ATTRIBUTE_STANDARD_SIZE, 0, NULL, NULL);
  goffset size = info ? g_file_info_get_size(info) : 0;
  if (info) g_object_unref(info);
  g_object_unref(f);
  if (size > MAX_BYTES) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_TOO_MANY_OPEN_FILES, _("Файл слишком большой для текстового режима (%s)"), od_human_size(size));
    return NULL;
  }
  if (!g_file_get_contents(path, &data, &len, error)) return NULL;
  static gboolean css_done;
  if (!css_done) {
    css_done = TRUE;
    od_css_add(text_css);
  }
  TextDoc *t = g_new0(TextDoc, 1);
  char *ext = od_ext(path);
  t->md = !strcmp(ext, "md") || !strcmp(ext, "markdown") || !strcmp(ext, "mdown") || !strcmp(ext, "mkd");
  char *import = od_text_import(ext, data, len, error), *text = import ? import : !strcmp(ext, "ipynb") ? NULL : decode(data, len, t, error);
  if (import) t->md = TRUE;
  gboolean mail = !strcmp(ext, "eml");
  static const char *const prose[] = {"txt", "text", "srt", "vtt", "rst", "adoc", "org", "tex", "textile", NULL};
  t->prose = t->md || g_strv_contains(prose, ext);
  t->typed_at = -1;
  g_free(ext);
  g_free(data);
  if (!text) { g_free(t->encoding); g_free(t); return NULL; }
  normalize_newlines(text, &t->crlf);
  t->zoom = 1.0;
  t->wrap = TRUE;
  t->mono = !t->md;
  t->undo = g_ptr_array_new_with_free_func(edit_free);
  t->redo = g_ptr_array_new_with_free_func(edit_free);
  t->wide = g_ptr_array_new();
  t->panels = g_ptr_array_new_with_free_func(panel_free);
  t->maths = g_ptr_array_new_with_free_func(g_free);
  t->anchors = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  OdDoc *doc = od_doc_new(&text_ops, path, import ? mail ? _("Письмо") : _("Блокнот Jupyter") : t->md ? _("Документ Markdown") : _("Текстовый файл"), (import ? 0 : OD_CAP_EDIT) | OD_CAP_ZOOM | OD_CAP_FIND);
  doc->ai = import ? &read_ai : &text_ai;
  doc->priv = t;
  t->doc = doc;
  t->view = gtk_text_view_new();
  t->buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(t->view));
  ensure_tags(t->buf);
  t->look = od_theme_age();
  g_object_set_data(G_OBJECT(t->view), "od-text", t);
  g_signal_connect(t->view, "style-updated", G_CALLBACK(on_look), t);
  gtk_style_context_add_class(gtk_widget_get_style_context(t->view), "od-text");
  t->css = gtk_css_provider_new();
  gtk_style_context_add_provider(gtk_widget_get_style_context(t->view), GTK_STYLE_PROVIDER(t->css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 1);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(t->view), 28);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(t->view), strlen(text) < (1u << 20) ? 48 : 0);
  gtk_text_view_set_pixels_inside_wrap(GTK_TEXT_VIEW(t->view), 2);
  gtk_text_view_set_pixels_below_lines(GTK_TEXT_VIEW(t->view), t->md ? 0 : 2);
  gtk_widget_add_events(t->view, GDK_POINTER_MOTION_MASK);
  g_signal_connect(t->view, "motion-notify-event", G_CALLBACK(on_motion), t);
  g_signal_connect(t->view, "button-press-event", G_CALLBACK(on_press), t);
  g_signal_connect(t->view, "popup-menu", G_CALLBACK(on_popup_key), t);
  g_signal_connect(t->view, "button-release-event", G_CALLBACK(on_release), t);
  g_signal_connect(t->view, "size-allocate", G_CALLBACK(on_size), t);
  g_signal_connect_after(t->view, "draw", G_CALLBACK(draw_panels), t);
  g_signal_connect_after(t->view, "draw", G_CALLBACK(draw_spell), t);
  g_signal_connect(t->buf, "insert-text", G_CALLBACK(on_insert), t);
  g_signal_connect(t->buf, "delete-range", G_CALLBACK(on_delete), t);
  g_signal_connect_after(t->buf, "changed", G_CALLBACK(on_changed), t);
  g_signal_connect(t->buf, "mark-set", G_CALLBACK(on_mark_set), t);
  g_signal_connect_after(t->buf, "mark-set", G_CALLBACK(on_mark_set_after), t);
  g_signal_connect_after(t->view, "realize", G_CALLBACK(on_view_realize), t);
  g_signal_connect(t->view, "unrealize", G_CALLBACK(on_view_unrealize), t);
  g_object_set_data(G_OBJECT(t->view), "textdoc", t);
  g_signal_connect(t->view, "copy-clipboard", G_CALLBACK(on_copy), t);
  g_signal_connect(t->view, "cut-clipboard", G_CALLBACK(on_cut), t);
  g_signal_connect_after(t->view, "drag-data-get", G_CALLBACK(on_drag_get), t);
  g_signal_connect(t->buf, "notify::cursor-position", G_CALLBACK(on_cursor_moved), t);
  if (!t->md && !import) t->lang = code_lang_of(path, text);
  if (t->md) t->source = text;
  else { set_buffer_text(t, text); g_free(text); }
  t->scroll = gtk_scrolled_window_new(NULL, NULL);
  gtk_style_context_add_class(gtk_widget_get_style_context(t->scroll), "od-scroll");
  gtk_container_add(GTK_CONTAINER(t->scroll), t->view);
  gtk_widget_show_all(t->scroll);
  doc->view = g_object_ref_sink(t->scroll);
  if (!import) doc->edit_bar = g_object_ref_sink(build_bar(t));
  t->mark = od_ai_mark_new(t->view);
  g_signal_connect_after(t->view, "draw", G_CALLBACK(draw_mark), t);
  show_mode(t);
  sync_undo(t);
  return doc;
}
