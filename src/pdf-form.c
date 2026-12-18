#include "pdf-form.h"
#include "i18n.h"
#include "pdf-out.h"
#include "pdf-sign.h"
#include "theme.h"
#include "ui.h"
#include <math.h>
#include <string.h>

typedef struct {
  int num;
  int type, flags, max, align;
  PRect r;
  gboolean fixed;
  gboolean empty;
} Field;

struct PdfForm {
  PageView *pv;
  PSrc *src;
  MuSrc *mu;
  GHashTable *pages;
  gboolean allowed;
  int page;
  Field cur;
  GtkWidget *entry, *popover;
  gboolean multi;
  char *before;
  GtkCssProvider *css;
  double size;
  char *family;
  gboolean told;
};

static char *script_of(fz_context *ctx, pdf_obj *field, pdf_obj *event) {
  pdf_obj *js = pdf_dict_get(ctx, pdf_dict_get(ctx, pdf_dict_get_inheritable(ctx, field, PDF_NAME(AA)), event), PDF_NAME(JS));
  char *s = NULL, *r;
  fz_var(s);
  if (!js) return NULL;
  fz_try(ctx) s = pdf_load_stream_or_string_as_utf8(ctx, js);
  fz_catch(ctx) return NULL;
  r = g_utf8_make_valid(s, strnlen(s, 65536));
  fz_free(ctx, s);
  return r;
}

static double to_number(const char *s) {
  GString *o = g_string_new(NULL);
  const char *dot = strrchr(s, '.'), *comma = strrchr(s, ',');
  char point = dot && comma ? (dot > comma ? '.' : ',') : comma && strlen(comma) != 4 ? ',' : '.';
  for (; *s; s++) {
    if (g_ascii_isdigit(*s) || (*s == '-' && !o->len)) g_string_append_c(o, *s);
    else if (*s == point) g_string_append_c(o, '.');
  }
  double v = g_ascii_strtod(o->str, NULL);
  g_string_free(o, TRUE);
  return v;
}

static double field_number(fz_context *ctx, pdf_obj *form, const char *name, gboolean *has) {
  pdf_obj *f = pdf_lookup_field(ctx, form, name);
  const char *v = f ? pdf_field_value(ctx, f) : "";
  *has = v && *v;
  return *has ? to_number(v) : 0;
}

typedef struct { fz_context *ctx; pdf_obj *form; const char *p; int depth; gboolean bad; } Expr;
static double ex_sum(Expr *e);
static void ex_space(Expr *e) { while (*e->p && g_ascii_isspace(*e->p)) e->p++; }

static double ex_atom(Expr *e) {
  ex_space(e);
  if (e->depth > 60) { e->bad = TRUE; return 0; }
  if (*e->p == '-') { e->p++; e->depth++; double v = -ex_atom(e); e->depth--; return v; }
  if (*e->p == '(') {
    e->p++;
    e->depth++;
    double v = ex_sum(e);
    e->depth--;
    ex_space(e);
    if (*e->p == ')') e->p++; else e->bad = TRUE;
    return v;
  }
  if (g_ascii_isdigit(*e->p) || *e->p == '.') {
    char *end;
    double v = g_ascii_strtod(e->p, &end);
    e->p = end;
    return v;
  }
  GString *n = g_string_new(NULL);
  while (*e->p && !strchr("+-*/() \t\r\n", *e->p)) {
    if (*e->p == '\\' && e->p[1]) e->p++;
    g_string_append_c(n, *e->p++);
  }
  gboolean has;
  double v = 0;
  if (n->len) v = field_number(e->ctx, e->form, n->str, &has); else e->bad = TRUE;
  g_string_free(n, TRUE);
  return v;
}

static double ex_product(Expr *e) {
  double v = ex_atom(e);
  for (;;) {
    ex_space(e);
    if (e->bad || (*e->p != '*' && *e->p != '/')) return v;
    char op = *e->p++;
    double w = ex_atom(e);
    v = op == '*' ? v * w : w != 0 ? v / w : 0;
  }
}

static double ex_sum(Expr *e) {
  double v = ex_product(e);
  for (;;) {
    ex_space(e);
    if (e->bad || (*e->p != '+' && *e->p != '-')) return v;
    char op = *e->p++;
    double w = ex_product(e);
    v = op == '+' ? v + w : v - w;
  }
}

static gboolean calculate(fz_context *ctx, pdf_obj *form, const char *js, double *out) {
  const char *a = strstr(js, "BVCALC"), *b = a ? strstr(a, "EVCALC") : NULL;
  if (b) {
    char *t = g_strndup(a + 6, b - a - 6);
    Expr e = {ctx, form, t, 0, FALSE};
    *out = ex_sum(&e);
    ex_space(&e);
    gboolean ok = !e.bad && !*e.p;
    g_free(t);
    return ok;
  }
  a = strstr(js, "AFSimple_Calculate");
  if (!a || !(a = strchr(a, '('))) return FALSE;
  GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
  for (const char *p = a; *p && names->len < 2000;) {
    if (*p != '"' && *p != '\'') { if (*p == ';') break; p++; continue; }
    char q = *p++;
    GString *s = g_string_new(NULL);
    while (*p && *p != q) { if (*p == '\\' && p[1]) p++; g_string_append_c(s, *p++); }
    if (*p) p++;
    char **part = g_strsplit(s->str, ",", -1);
    for (int i = 0; part[i]; i++) g_ptr_array_add(names, g_strdup(g_strstrip(part[i])));
    g_strfreev(part);
    g_string_free(s, TRUE);
  }
  gboolean ok = names->len > 1;
  if (ok) {
    const char *op = names->pdata[0];
    double v = !strcmp(op, "PRD") ? 1 : 0;
    int n = 0;
    for (guint i = 1; i < names->len; i++) {
      gboolean has;
      double x = field_number(ctx, form, names->pdata[i], &has);
      if (!strcmp(op, "PRD")) v *= x;
      else if (!strcmp(op, "MIN")) v = has && (!n || x < v) ? x : v;
      else if (!strcmp(op, "MAX")) v = has && (!n || x > v) ? x : v;
      else v += x;
      n += has;
    }
    if (!strcmp(op, "AVG")) v /= names->len - 1;
    else if (strcmp(op, "SUM") && strcmp(op, "PRD") && strcmp(op, "MIN") && strcmp(op, "MAX")) ok = FALSE;
    *out = v;
  }
  g_ptr_array_unref(names);
  return ok;
}

static int decimals(const char *js, gboolean *percent) {
  const char *p = js ? strstr(js, "AFNumber_") : NULL;
  if (percent) *percent = FALSE;
  if (!p && js && (p = strstr(js, "AFPercent_")) && percent) *percent = TRUE;
  if (!p || !(p = strchr(p, '('))) return -1;
  return CLAMP(atoi(p + 1), 0, 10);
}

static char *number_text(double v, int dec) {
  char b[64], f[16];
  if (dec < 0) g_ascii_formatd(b, sizeof b, "%.10g", v);
  else { g_snprintf(f, sizeof f, "%%.%df", dec); g_ascii_formatd(b, sizeof b, f, v); }
  return g_strdup(b);
}

static char *date_pattern(const char *js) {
  static const char *const old[] = {"m/d", "m/d/yy", "mm/dd/yy", "mm/yy", "d-mmm", "d-mmm-yy", "dd-mmm-yy", "yy-mm-dd", "mmm-yy", "mmmm-yy", "mmm d, yyyy", "mmmm d, yyyy", "m/d/yy h:MM tt", "m/d/yy HH:MM"};
  const char *p = js ? strstr(js, "AFDate_") : NULL;
  if (!p || !(p = strchr(p, '('))) return NULL;
  for (p++; *p == ' '; p++) {}
  if (*p == '"' || *p == '\'') { const char *e = strchr(p + 1, *p); return e && e - p < 40 ? g_strndup(p + 1, e - p - 1) : NULL; }
  return g_ascii_isdigit(*p) ? g_strdup(old[CLAMP(atoi(p), 0, (int)G_N_ELEMENTS(old) - 1)]) : NULL;
}

static char *date_text(const char *t, const char *pattern) {
  if (strstr(pattern, "mmm") || strchr(pattern, 'h') || strchr(pattern, 'H')) return g_strdup(t);
  int v[3] = {0}, n = 0, d = 1, m = 1, y = 2000, k = 0;
  for (const char *p = t; *p && n < 3;) {
    if (!g_ascii_isdigit(*p)) { p++; continue; }
    v[n++] = strtol(p, (char **)&p, 10) % 100000;
  }
  for (const char *p = pattern; *p; ) {
    char c = *p;
    if (c == 'd' || c == 'm' || c == 'y') {
      int x = k < n ? v[k] : -1;
      if (x < 0) return NULL;
      if (c == 'd') d = x; else if (c == 'm') m = x; else y = x < 100 ? 2000 + x - (x > 60 ? 100 : 0) : x;
      k++;
    }
    while (*p == c) p++;
  }
  if (k != n || !g_date_valid_dmy(CLAMP(d, 0, 255), CLAMP(m, 0, 13), y)) return NULL;
  GString *o = g_string_new(NULL);
  for (const char *p = pattern; *p;) {
    char c = *p;
    int len = 0;
    while (*p == c) { p++; len++; }
    if (c == 'd' || c == 'm') g_string_append_printf(o, len > 1 ? "%02d" : "%d", c == 'd' ? d : m);
    else if (c == 'y') g_string_append_printf(o, "%0*d", len > 2 ? 4 : 2, len > 2 ? y : y % 100);
    else while (len--) g_string_append_c(o, c);
  }
  return g_string_free(o, FALSE);
}

static pdf_annot *widget_by_num(fz_context *ctx, pdf_page *pp, int num) {
  for (pdf_annot *w = pdf_first_widget(ctx, pp); w; w = pdf_next_widget(ctx, w))
    if (pdf_to_num(ctx, pdf_annot_obj(ctx, w)) == num) return w;
  return NULL;
}

static GArray *fields_of(PdfForm *f, int page) {
  GArray *a = g_hash_table_lookup(f->pages, GINT_TO_POINTER(page));
  if (a) return a;
  a = g_array_new(FALSE, TRUE, sizeof(Field));
  g_hash_table_insert(f->pages, GINT_TO_POINTER(page), a);
  fz_context *ctx = f->mu->ctx;
  pdf_page *pp = NULL;
  fz_var(pp);
  g_mutex_lock(&f->src->lock);
  fz_try(ctx) {
    pp = pdf_load_page(ctx, f->mu->pdf, page);
    for (pdf_annot *w = pdf_first_widget(ctx, pp); w && a->len < 5000; w = pdf_next_widget(ctx, w)) {
      fz_rect r = pdf_bound_widget(ctx, w);
      pdf_obj *o = pdf_annot_obj(ctx, w);
      Field x = {.num = pdf_to_num(ctx, o), .type = pdf_widget_type(ctx, w), .flags = pdf_annot_field_flags(ctx, w), .r = {r.x0, r.y0, r.x1, r.y1}};
      if (!x.num || fz_is_empty_rect(r) || (pdf_annot_flags(ctx, w) & (PDF_ANNOT_IS_HIDDEN | PDF_ANNOT_IS_NO_VIEW))) continue;
      const char *v = pdf_annot_field_value(ctx, w);
      x.empty = !v || !*v || !strcmp(v, "Off");
      x.max = x.type == PDF_WIDGET_TYPE_TEXT ? pdf_text_widget_max_len(ctx, w) : 0;
      x.align = pdf_to_int(ctx, pdf_dict_get_inheritable(ctx, o, PDF_NAME(Q)));
      x.fixed = !f->allowed || pdf_widget_is_readonly(ctx, w);
      g_array_append_val(a, x);
    }
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) {}
  g_mutex_unlock(&f->src->lock);
  return a;
}

static Field *field_at(PdfForm *f, double x, double y, int *page) {
  double px, py;
  *page = pv_page_at(f->pv, x, y, &px, &py);
  if (*page < 0 || pv_fullscreen(f->pv)) return NULL;
  GArray *a = fields_of(f, *page);
  for (guint i = a->len; i-- > 0;) {
    Field *d = &g_array_index(a, Field, i);
    if (px >= d->r.x0 && px <= d->r.x1 && py >= d->r.y0 && py <= d->r.y1) return d;
  }
  return NULL;
}

static gboolean usable(const Field *d) {
  return d->num && !d->fixed && d->type != PDF_WIDGET_TYPE_UNKNOWN && !(d->type == PDF_WIDGET_TYPE_SIGNATURE && !d->empty);
}

static void recalculate(PdfForm *f, GHashTable *touched, int *unknown) {
  fz_context *ctx = f->mu->ctx;
  pdf_document *doc = f->mu->pdf;
  pdf_obj *form = pdf_dict_getp(ctx, pdf_trailer(ctx, doc), "Root/AcroForm"), *co = pdf_dict_get(ctx, form, PDF_NAME(CO)), *fields = pdf_dict_get(ctx, form, PDF_NAME(Fields));
  for (int i = 0; i < MIN(pdf_array_len(ctx, co), 5000); i++) {
    pdf_obj *o = pdf_array_get(ctx, co, i);
    char *js = script_of(ctx, o, PDF_NAME(C));
    if (!js) continue;
    double v;
    gboolean ok = FALSE;
    char *shape = script_of(ctx, o, PDF_NAME(F));
    fz_try(ctx) {
      if (calculate(ctx, fields, js, &v)) {
        char *t = number_text(v, decimals(shape, NULL));
        const char *old = pdf_field_value(ctx, o);
        if (g_strcmp0(old, t)) {
          pdf_set_field_value(ctx, doc, o, t, 1);
          pdf_obj *kids = pdf_dict_get(ctx, o, PDF_NAME(Kids));
          for (int k = 0; k < MAX(1, pdf_array_len(ctx, kids)); k++) {
            pdf_obj *w = kids ? pdf_array_get(ctx, kids, k) : o;
            int p = pdf_lookup_page_number(ctx, doc, pdf_dict_get(ctx, w, PDF_NAME(P)));
            if (p >= 0) g_hash_table_add(touched, GINT_TO_POINTER(p));
          }
        }
        g_free(t);
        ok = TRUE;
      }
    }
    fz_always(ctx) { g_free(js); g_free(shape); }
    fz_catch(ctx) {}
    if (!ok) (*unknown)++;
  }
}

static void choose(fz_context *ctx, pdf_document *doc, pdf_annot *w, const char *const *values, int n) {
  pdf_obj *o = pdf_annot_obj(ctx, w), *opt = pdf_dict_get_inheritable(ctx, o, PDF_NAME(Opt)), *v;
  int count = pdf_array_len(ctx, opt), type = pdf_widget_type(ctx, w);
  if (type == PDF_WIDGET_TYPE_COMBOBOX) {
    const char *shown = values[0];
    for (int i = 0; i < count; i++) if (!g_strcmp0(pdf_choice_field_option(ctx, o, 1, i), values[0])) shown = pdf_choice_field_option(ctx, o, 0, i);
    char *copy = g_strdup(shown);
    fz_try(ctx) {
      pdf_set_choice_field_value(ctx, w, copy);
      pdf_update_annot(ctx, w);
    }
    fz_always(ctx) g_free(copy);
    fz_catch(ctx) fz_rethrow(ctx);
    for (v = o; v && !pdf_dict_get(ctx, v, PDF_NAME(V)); v = pdf_dict_get(ctx, v, PDF_NAME(Parent))) {}
    if (v) pdf_dict_put_text_string(ctx, v, PDF_NAME(V), values[0]);
    return;
  }
  if (n == 1) pdf_set_choice_field_value(ctx, w, values[0]); else pdf_choice_widget_set_value(ctx, w, n, (const char **)values);
  pdf_update_annot(ctx, w);
  pdf_obj *ap = pdf_dict_getp(ctx, o, "AP/N");
  if (!pdf_is_stream(ctx, ap)) return;
  fz_buffer *b = pdf_load_stream(ctx, ap), *out = NULL;
  char *text = NULL;
  fz_var(out); fz_var(text);
  fz_try(ctx) {
    size_t len = fz_buffer_storage(ctx, b, NULL);
    text = g_strndup((const char *)b->data, len);
    char *bt = strstr(text, "\nBT\n"), *td = bt ? strstr(bt, " Td\n") : NULL, *td2 = td ? strstr(td + 1, " Td\n") : NULL, *tf = td ? strstr(td, " Tf\n") : NULL;
    if (td2 && tf) {
      while (td > bt && td[-1] != ' ') td--;
      while (td2 > bt && td2[-1] != ' ') td2--;
      while (tf > bt && tf[-1] != ' ') tf--;
      double top = g_ascii_strtod(td, NULL), row = -g_ascii_strtod(td2, NULL), size = g_ascii_strtod(tf, NULL), wide = 0;
      fz_rect box = pdf_dict_get_rect(ctx, ap, PDF_NAME(BBox));
      wide = box.x1 - box.x0;
      out = fz_new_buffer(ctx, len + 256);
      fz_append_data(ctx, out, text, bt - text);
      fz_append_string(ctx, out, "\nq\n.6 .757 .855 rg\n");
      for (int i = 0; i < MIN(count, 5000); i++) {
        gboolean on = FALSE;
        for (int k = 0; k < n; k++) on |= !g_strcmp0(pdf_choice_field_option(ctx, o, 1, i), values[k]);
        if (on) fz_append_printf(ctx, out, "1 %g %g %g re\nf\n", top - row * (i + 1) - size * .26, wide - 2, row);
      }
      fz_append_string(ctx, out, "Q");
      fz_append_string(ctx, out, bt);
      pdf_update_stream(ctx, doc, ap, out, 0);
    }
  }
  fz_always(ctx) { fz_drop_buffer(ctx, b); fz_drop_buffer(ctx, out); g_free(text); }
  fz_catch(ctx) fz_rethrow(ctx);
}

typedef enum { DO_TEXT, DO_TOGGLE, DO_CHOICE } What;

static gboolean put(PdfForm *f, int page, int num, What what, const char *const *values, int n) {
  fz_context *ctx = f->mu->ctx;
  pdf_page *pp = NULL;
  gboolean ok = FALSE, began = FALSE;
  int unknown = 0;
  GHashTable *touched = g_hash_table_new(NULL, NULL);
  g_hash_table_add(touched, GINT_TO_POINTER(page));
  fz_var(pp); fz_var(ok); fz_var(began); fz_var(unknown);
  g_mutex_lock(&f->src->lock);
  fz_try(ctx) {
    pdf_begin_operation(ctx, f->mu->pdf, _("Поле формы"));
    began = TRUE;
    pp = pdf_load_page(ctx, f->mu->pdf, page);
    pdf_annot *w = widget_by_num(ctx, pp, num);
    if (!w) fz_throw(ctx, FZ_ERROR_GENERIC, "no field");
    if (what == DO_TOGGLE) pdf_toggle_widget(ctx, w);
    else if (what == DO_TEXT) pdf_set_text_field_value(ctx, w, values[0]);
    else if (n > 0 || pdf_widget_type(ctx, w) == PDF_WIDGET_TYPE_LISTBOX) choose(ctx, f->mu->pdf, w, values, n);
    recalculate(f, touched, &unknown);
    GHashTableIter it;
    gpointer k;
    pdf_update_page(ctx, pp);
    g_hash_table_iter_init(&it, touched);
    while (g_hash_table_iter_next(&it, &k, NULL)) {
      if (GPOINTER_TO_INT(k) == page) continue;
      fz_drop_page(ctx, (fz_page *)pp);
      pp = NULL;
      pp = pdf_load_page(ctx, f->mu->pdf, GPOINTER_TO_INT(k));
      pdf_update_page(ctx, pp);
    }
    pdf_end_operation(ctx, f->mu->pdf);
    ok = TRUE;
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) if (began) pdf_abandon_operation(ctx, f->mu->pdf);
  mu_invalidate(f->src, -1);
  g_mutex_unlock(&f->src->lock);
  if (ok) {
    g_hash_table_remove_all(f->pages);
    GList *l = g_hash_table_get_keys(touched);
    for (GList *i = l; i; i = i->next) pdfedit_changed(pv_edit(f->pv), GPOINTER_TO_INT(i->data), FALSE);
    g_list_free(l);
    if (unknown && !f->told) {
      f->told = TRUE;
      od_toast(pv_canvas(f->pv), _("Часть полей считает сценарий, который Docs не запускает: проверьте итоги"));
    }
  } else od_toast(pv_canvas(f->pv), _("Это поле не получилось изменить"));
  g_hash_table_unref(touched);
  return ok;
}

typedef struct { char *value, *key, *format; GPtrArray *names, *values, *chosen; char *uri; gboolean reset; } Detail;

static void detail_clear(Detail *d) {
  g_free(d->value); g_free(d->key); g_free(d->format); g_free(d->uri);
  if (d->names) g_ptr_array_unref(d->names);
  if (d->values) g_ptr_array_unref(d->values);
  if (d->chosen) g_ptr_array_unref(d->chosen);
}

static void detail(PdfForm *f, int page, int num, Detail *d) {
  fz_context *ctx = f->mu->ctx;
  pdf_page *pp = NULL;
  *d = (Detail){0};
  d->names = g_ptr_array_new_with_free_func(g_free);
  d->values = g_ptr_array_new_with_free_func(g_free);
  d->chosen = g_ptr_array_new_with_free_func(g_free);
  fz_var(pp);
  g_mutex_lock(&f->src->lock);
  fz_try(ctx) {
    pp = pdf_load_page(ctx, f->mu->pdf, page);
    pdf_annot *w = widget_by_num(ctx, pp, num);
    if (w) {
      pdf_obj *o = pdf_annot_obj(ctx, w);
      int type = pdf_widget_type(ctx, w);
      const char *v = pdf_annot_field_value(ctx, w);
      d->value = g_utf8_make_valid(v ? v : "", -1);
      for (char *p = d->value; *p; p++) if (*p == '\r') { if (p[1] == '\n') memmove(p, p + 1, strlen(p)); else *p = '\n'; }
      d->key = script_of(ctx, o, PDF_NAME(K));
      d->format = script_of(ctx, o, PDF_NAME(F));
      if (type == PDF_WIDGET_TYPE_COMBOBOX || type == PDF_WIDGET_TYPE_LISTBOX) {
        int n = MIN(pdf_choice_widget_options(ctx, w, 0, NULL), 5000);
        pdf_obj *opt = pdf_dict_get_inheritable(ctx, o, PDF_NAME(Opt));
        n = MIN(n, pdf_array_len(ctx, opt));
        for (int i = 0; i < n; i++) {
          const char *a = pdf_choice_field_option(ctx, o, 0, i), *b = pdf_choice_field_option(ctx, o, 1, i);
          g_ptr_array_add(d->names, g_utf8_make_valid(a ? a : "", -1));
          g_ptr_array_add(d->values, g_strdup(b ? b : ""));
        }
        pdf_obj *val = pdf_dict_get_inheritable(ctx, o, PDF_NAME(V));
        if (pdf_is_array(ctx, val)) for (int i = 0; i < pdf_array_len(ctx, val); i++) g_ptr_array_add(d->chosen, g_strdup(pdf_array_get_text_string(ctx, val, i)));
        else if (*d->value) g_ptr_array_add(d->chosen, g_strdup(d->value));
      }
      const char *font;
      float size = 0, c[4];
      int nc;
      if (type != PDF_WIDGET_TYPE_BUTTON && type != PDF_WIDGET_TYPE_SIGNATURE) {
        fz_try(ctx) {
          pdf_annot_default_appearance(ctx, w, &font, &size, &nc, c);
          g_free(f->family);
          f->family = g_strdup(font && g_str_has_prefix(font, "Co") ? "monospace" : font && (g_str_has_prefix(font, "Ti") || g_str_has_prefix(font, "Tm")) ? "serif" : "sans-serif");
        }
        fz_catch(ctx) size = 0;
      }
      f->size = size;
      pdf_obj *act = pdf_dict_get(ctx, o, PDF_NAME(A)), *s = pdf_dict_get(ctx, act, PDF_NAME(S));
      if (pdf_name_eq(ctx, s, PDF_NAME(URI))) d->uri = g_strdup(pdf_dict_get_text_string(ctx, act, PDF_NAME(URI)));
      d->reset = pdf_name_eq(ctx, s, PDF_NAME(ResetForm));
      if (!strcmp(pdf_to_name(ctx, s), "SubmitForm")) d->uri = g_strdup("");
    }
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) {}
  g_mutex_unlock(&f->src->lock);
  if (!d->value) d->value = g_strdup("");
}

static void use(PdfForm *f, int page, const Field *d);
static void step(PdfForm *f, gboolean back);

static char *entry_text(PdfForm *f) {
  if (!f->multi) return g_strdup(gtk_entry_get_text(GTK_ENTRY(f->entry)));
  GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(gtk_bin_get_child(GTK_BIN(f->entry))));
  GtkTextIter i, j;
  gtk_text_buffer_get_bounds(b, &i, &j);
  return gtk_text_buffer_get_text(b, &i, &j, FALSE);
}

static void entry_drop(PdfForm *f) {
  GtkWidget *w = f->entry;
  f->entry = NULL;
  g_clear_pointer(&f->before, g_free);
  if (w) gtk_widget_destroy(w);
  gtk_widget_grab_focus(pv_canvas(f->pv));
}

static gboolean entry_done(PdfForm *f, gboolean force) {
  if (!f->entry) return TRUE;
  char *t = entry_text(f);
  if (g_strcmp0(t, f->before)) {
    Detail d;
    detail(f, f->page, f->cur.num, &d);
    char *js = g_strdup_printf("%s\n%s", d.key ? d.key : "", d.format ? d.format : ""), *pattern = date_pattern(js), *say = NULL;
    gboolean pct;
    int dec = decimals(js, &pct);
    if (*t && pattern) {
      char *n = date_text(t, pattern);
      if (n) { g_free(t); t = n; } else say = g_strdup_printf(_("Дата нужна в виде %s"), pattern);
    } else if (*t && dec >= 0) {
      if (strpbrk(t, "0123456789")) { char *n = number_text(to_number(t), pct ? -1 : dec); g_free(t); t = n; }
      else say = g_strdup(_("Здесь нужно число"));
    }
    g_free(pattern);
    g_free(js);
    detail_clear(&d);
    if (say) {
      od_toast(pv_canvas(f->pv), say);
      g_free(say);
      if (!force) { g_free(t); return FALSE; }
    } else {
      int page = f->page, num = f->cur.num;
      GtkWidget *w = f->entry;
      f->entry = NULL;
      put(f, page, num, DO_TEXT, (const char *const[]){t}, 1);
      f->entry = w;
    }
  }
  g_free(t);
  entry_drop(f);
  return TRUE;
}

static void entry_style(PdfForm *f) {
  double s = pv_scale(f->pv), w = (f->cur.r.x1 - f->cur.r.x0), h = (f->cur.r.y1 - f->cur.r.y0), x, y;
  gboolean comb = (f->cur.flags & PDF_TX_FIELD_IS_COMB) && f->cur.max > 0 && !f->multi;
  double size = f->size > 0 ? f->size : f->multi ? 12 : CLAMP(h * .68, 4, 12 * 3);
  if (f->multi && f->size <= 0) size = MIN(12, h * .68);
  char px[G_ASCII_DTOSTR_BUF_SIZE], pad[G_ASCII_DTOSTR_BUF_SIZE];
  double cell = comb ? w * s / f->cur.max : 0;
  if (comb) size = MIN(size, h * .8);
  g_ascii_formatd(px, sizeof px, "%.2f", MAX(5, size * s));
  g_ascii_formatd(pad, sizeof pad, "%.2f", comb ? MAX(0, (cell - size * s * .6) / 2) : 2 * s);
  char *css = g_strdup_printf("entry, textview, textview text { font-family: %s; font-weight: 400; font-size: %spx; color: #111; background: #fff;"
                              " caret-color: #007aff; } entry, scrolledwindow { min-height: 0; border: 0; border-radius: 2px; background: #fff; box-shadow: 0 0 0 2px #007aff; }"
                              "entry { padding: 0 %spx; } textview { padding: %spx; } selection { background: rgba(0,122,255,.3); color: #111; } entry image, entry placeholder { color: #888; }",
                              comb ? "monospace" : f->family ? f->family : "sans-serif", px, pad, comb ? "0" : pad);
  gtk_css_provider_load_from_data(f->css, css, -1, NULL);
  g_free(css);
  if (comb) {
    PangoAttrList *l = pango_attr_list_new();
    pango_attr_list_insert(l, pango_attr_letter_spacing_new(MAX(0, cell - size * s * .6) * PANGO_SCALE));
    gtk_entry_set_attributes(GTK_ENTRY(f->entry), l);
    pango_attr_list_unref(l);
  }
  gtk_widget_set_size_request(f->entry, MAX(20, w * s), MAX(12, h * s));
  pv_to_canvas(f->pv, f->page, f->cur.r.x0, f->cur.r.y0, &x, &y);
  GtkWidget *layout = pv_canvas(f->pv);
  if (gtk_widget_get_parent(f->entry)) gtk_layout_move(GTK_LAYOUT(layout), f->entry, floor(x), floor(y));
  else gtk_layout_put(GTK_LAYOUT(layout), f->entry, floor(x), floor(y));
}

static gboolean entry_key(GtkWidget *w, GdkEventKey *ev, PdfForm *f) {
  guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
  if (ev->keyval == GDK_KEY_Escape) { entry_drop(f); return TRUE; }
  if (ev->keyval == GDK_KEY_Tab || ev->keyval == GDK_KEY_ISO_Left_Tab) { step(f, (mods & GDK_SHIFT_MASK) != 0); return TRUE; }
  if ((ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter) && (!f->multi || (mods & GDK_CONTROL_MASK))) { entry_done(f, FALSE); return TRUE; }
  return FALSE;
}

static void entry_changed(GObject *b, PdfForm *f) {
  if (!f->entry) return;
  od_doc_set_modified(pv_doc(f->pv), TRUE);
  if (f->multi && f->cur.max > 0) {
    GtkTextBuffer *t = GTK_TEXT_BUFFER(b);
    if (gtk_text_buffer_get_char_count(t) > f->cur.max) {
      GtkTextIter i, j;
      gtk_text_buffer_get_iter_at_offset(t, &i, f->cur.max);
      gtk_text_buffer_get_end_iter(t, &j);
      gtk_text_buffer_delete(t, &i, &j);
    }
  }
}

static void style_child(GtkWidget *w, gpointer css) {
  gtk_style_context_add_provider(gtk_widget_get_style_context(w), css, GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 5);
  if (GTK_IS_CONTAINER(w)) gtk_container_forall(GTK_CONTAINER(w), style_child, css);
}

static void entry_open(PdfForm *f, const Detail *d) {
  f->multi = f->cur.type == PDF_WIDGET_TYPE_TEXT && (f->cur.flags & PDF_TX_FIELD_IS_MULTILINE);
  GtkWidget *in;
  static const GtkJustification just[] = {GTK_JUSTIFY_LEFT, GTK_JUSTIFY_CENTER, GTK_JUSTIFY_RIGHT};
  int q = CLAMP(f->cur.align, 0, 2);
  if (f->multi) {
    in = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(in), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_justification(GTK_TEXT_VIEW(in), just[q]);
    gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(in), FALSE);
    f->entry = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(f->entry), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(f->entry), in);
    GtkTextBuffer *b = gtk_text_view_get_buffer(GTK_TEXT_VIEW(in));
    gtk_text_buffer_set_text(b, d->value, -1);
    g_signal_connect(b, "changed", G_CALLBACK(entry_changed), f);
  } else {
    in = f->entry = gtk_entry_new();
    gtk_entry_set_has_frame(GTK_ENTRY(in), FALSE);
    gtk_entry_set_width_chars(GTK_ENTRY(in), 1);
    gtk_entry_set_max_length(GTK_ENTRY(in), CLAMP(f->cur.max, 0, 60000));
    if (!(f->cur.flags & PDF_TX_FIELD_IS_COMB)) gtk_entry_set_alignment(GTK_ENTRY(in), q / 2.0);
    if (f->cur.type == PDF_WIDGET_TYPE_TEXT && (f->cur.flags & PDF_TX_FIELD_IS_PASSWORD)) gtk_entry_set_visibility(GTK_ENTRY(in), FALSE);
    gtk_entry_set_text(GTK_ENTRY(in), d->value);
    char *js = g_strdup_printf("%s\n%s", d->key ? d->key : "", d->format ? d->format : ""), *p = date_pattern(js);
    if (p) gtk_entry_set_placeholder_text(GTK_ENTRY(in), p);
    g_free(p);
    g_free(js);
    g_signal_connect(in, "changed", G_CALLBACK(entry_changed), f);
  }
  g_object_set_data(G_OBJECT(in), "od-text-input", in);
  g_free(f->before);
  f->before = entry_text(f);
  f->css = gtk_css_provider_new();
  g_object_set_data_full(G_OBJECT(f->entry), "od-css", f->css, g_object_unref);
  style_child(f->entry, f->css);
  g_signal_connect(in, "key-press-event", G_CALLBACK(entry_key), f);
  entry_style(f);
  gtk_widget_show_all(f->entry);
  gtk_widget_grab_focus(in);
}

typedef struct { PdfForm *f; int page, num; GPtrArray *values; gboolean multi; GtkWidget *box; } List;
static void list_free(gpointer p, GClosure *c) { List *l = p; g_ptr_array_unref(l->values); g_free(l); }

static void list_row(GtkListBox *box, GtkListBoxRow *row, List *l) {
  PdfForm *f = l->f;
  GPtrArray *v = g_ptr_array_new();
  if (l->multi) {
    GtkWidget *mark = g_object_get_data(G_OBJECT(row), "od-mark");
    gtk_widget_set_opacity(mark, gtk_widget_get_opacity(mark) > .5 ? 0 : 1);
    GList *rows = gtk_container_get_children(GTK_CONTAINER(box));
    int i = 0;
    for (GList *r = rows; r; r = r->next, i++)
      if (gtk_widget_get_opacity(g_object_get_data(r->data, "od-mark")) > .5) g_ptr_array_add(v, l->values->pdata[i]);
    g_list_free(rows);
  } else g_ptr_array_add(v, l->values->pdata[gtk_list_box_row_get_index(row)]);
  put(f, l->page, l->num, DO_CHOICE, (const char *const *)v->pdata, v->len);
  g_ptr_array_unref(v);
  if (!l->multi) gtk_popover_popdown(GTK_POPOVER(f->popover));
}

static void list_closed(GtkWidget *p, PdfForm *f) {
  if (f->popover == p) f->popover = NULL;
  gtk_widget_grab_focus(pv_canvas(f->pv));
}

static void list_open(PdfForm *f, const Detail *d) {
  List *l = g_new0(List, 1);
  *l = (List){f, f->page, f->cur.num, g_ptr_array_ref(d->values), f->cur.type == PDF_WIDGET_TYPE_LISTBOX && (f->cur.flags & PDF_CH_FIELD_IS_MULTI_SELECT), NULL};
  GtkWidget *canvas = pv_canvas(f->pv), *p = f->popover = od_popover_new(canvas), *sc = gtk_scrolled_window_new(NULL, NULL), *box = l->box = gtk_list_box_new();
  od_css_add("popover .od-form-list, popover .od-form-list row { background: transparent; color: #f2f2f2; }"
             "popover .od-form-list row { border-radius: 7px; outline: none; } popover .od-form-list row:hover { background: #1c1c1c; }"
             "popover .od-form-list row:selected { background: #2a2a2a; color: #fff; }");
  gtk_style_context_add_class(gtk_widget_get_style_context(box), "od-form-list");
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(box), GTK_SELECTION_BROWSE);
  GtkListBoxRow *now = NULL;
  for (guint i = 0; i < d->names->len; i++) {
    GtkWidget *row = gtk_list_box_row_new(), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *t = gtk_label_new(d->names->pdata[i]), *mark = od_icon_new("check", OD_ICON_SMALL);
    gtk_label_set_xalign(GTK_LABEL(t), 0);
    gtk_label_set_ellipsize(GTK_LABEL(t), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(t), 46);
    gtk_box_pack_start(GTK_BOX(line), t, TRUE, TRUE, 0);
    gtk_box_pack_end(GTK_BOX(line), mark, FALSE, FALSE, 0);
    gtk_container_set_border_width(GTK_CONTAINER(line), 5);
    gtk_container_add(GTK_CONTAINER(row), line);
    gboolean on = FALSE;
    for (guint k = 0; k < d->chosen->len; k++) on |= !strcmp(d->chosen->pdata[k], d->values->pdata[i]) || !strcmp(d->chosen->pdata[k], d->names->pdata[i]);
    gtk_widget_set_opacity(mark, on);
    if (on && !now) now = GTK_LIST_BOX_ROW(row);
    g_object_set_data(G_OBJECT(row), "od-mark", mark);
    gtk_container_add(GTK_CONTAINER(box), row);
  }
  g_signal_connect_data(box, "row-activated", G_CALLBACK(list_row), l, list_free, 0);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sc), od_ui(280));
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sc), TRUE);
  gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(sc), TRUE);
  gtk_container_add(GTK_CONTAINER(sc), box);
  gtk_box_pack_start(GTK_BOX(od_popover_box(p)), sc, TRUE, TRUE, 0);
  double x, y, s = pv_scale(f->pv);
  pv_to_canvas(f->pv, f->page, f->cur.r.x0, f->cur.r.y0, &x, &y);
  x -= gtk_adjustment_get_value(gtk_scrollable_get_hadjustment(GTK_SCROLLABLE(canvas)));
  y -= gtk_adjustment_get_value(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(canvas)));
  GdkRectangle at = {x, y, MAX(1, (f->cur.r.x1 - f->cur.r.x0) * s), MAX(1, (f->cur.r.y1 - f->cur.r.y0) * s)};
  gtk_popover_set_pointing_to(GTK_POPOVER(p), &at);
  gtk_popover_set_position(GTK_POPOVER(p), GTK_POS_BOTTOM);
  g_signal_connect(p, "closed", G_CALLBACK(list_closed), f);
  od_popover_once(p);
  gtk_widget_show_all(sc);
  gtk_popover_popup(GTK_POPOVER(p));
  if (!now) now = gtk_list_box_get_row_at_index(GTK_LIST_BOX(box), 0);
  if (now) { gtk_list_box_select_row(GTK_LIST_BOX(box), now); gtk_widget_grab_focus(GTK_WIDGET(now)); }
}

static void reset(PdfForm *f);

static void activate(PdfForm *f) {
  Detail d;
  Field c = f->cur;
  detail(f, f->page, c.num, &d);
  switch (c.type) {
  case PDF_WIDGET_TYPE_TEXT: entry_open(f, &d); break;
  case PDF_WIDGET_TYPE_COMBOBOX: if ((c.flags & PDF_CH_FIELD_IS_EDIT) && !d.names->len) { entry_open(f, &d); break; } __attribute__((fallthrough));
  case PDF_WIDGET_TYPE_LISTBOX: if (d.names->len) list_open(f, &d); break;
  case PDF_WIDGET_TYPE_CHECKBOX:
  case PDF_WIDGET_TYPE_RADIOBUTTON: put(f, f->page, c.num, DO_TOGGLE, NULL, 0); break;
  case PDF_WIDGET_TYPE_SIGNATURE: {
    int page = f->page;
    GdkPixbuf *p = pdfsign_pick(pv_canvas(f->pv));
    if (p) { pdfedit_place(pv_edit(f->pv), p, page, &c.r); g_object_unref(p); }
    break;
  }
  case PDF_WIDGET_TYPE_BUTTON:
    if (d.reset) reset(f);
    else if (d.uri && *d.uri) od_open_link(pv_canvas(f->pv), d.uri);
    else if (d.uri) od_toast(pv_canvas(f->pv), _("Docs не отправляет формы в сеть: сохраните файл и передайте его сами"));
    break;
  default: break;
  }
  detail_clear(&d);
}

static void use(PdfForm *f, int page, const Field *d) {
  f->page = page;
  f->cur = *d;
  pv_goto(f->pv, page, d->r.y0);
  pv_redraw(f->pv);
}

static gboolean stops(const Field *d) { return usable(d) && d->type != PDF_WIDGET_TYPE_BUTTON && d->type != PDF_WIDGET_TYPE_SIGNATURE; }

static void step(PdfForm *f, gboolean back) {
  if (!entry_done(f, FALSE)) return;
  int n = f->src->n, p = f->cur.num ? f->page : pv_doc(f->pv)->ops->get_page(pv_doc(f->pv)), from = -1;
  GArray *a = fields_of(f, p);
  for (guint i = 0; f->cur.num && i < a->len; i++) if (g_array_index(a, Field, i).num == f->cur.num) from = i;
  for (int k = 0; k <= n; k++) {
    int i = k ? (back ? (int)a->len - 1 : 0) : from < 0 ? (back ? (int)a->len - 1 : 0) : from + (back ? -1 : 1);
    for (; i >= 0 && i < (int)a->len; i += back ? -1 : 1) {
      Field d = g_array_index(a, Field, i);
      if (!stops(&d)) continue;
      use(f, p, &d);
      if (d.type == PDF_WIDGET_TYPE_TEXT) activate(f);
      return;
    }
    p = (p + (back ? n - 1 : 1)) % n;
    a = fields_of(f, p);
  }
}

gboolean pdfform_press(PdfForm *f, GdkEventButton *ev) {
  if (f->entry && !entry_done(f, FALSE)) return TRUE;
  if (ev->button != 1 || !pdfedit_selecting(pv_edit(f->pv))) return FALSE;
  int page;
  Field *d = field_at(f, ev->x, ev->y, &page);
  if (!d || ev->type != GDK_BUTTON_PRESS) {
    if (f->cur.num && !d) { f->cur.num = 0; pv_redraw(f->pv); }
    return d != NULL;
  }
  if (!usable(d)) {
    if (!f->allowed) od_toast(pv_canvas(f->pv), _("Автор файла запретил заполнять форму"));
    else if (d->type == PDF_WIDGET_TYPE_SIGNATURE) od_toast(pv_canvas(f->pv), _("Здесь уже есть цифровая подпись"));
    return d->type != PDF_WIDGET_TYPE_UNKNOWN && d->type != PDF_WIDGET_TYPE_TEXT;
  }
  Field copy = *d;
  use(f, page, &copy);
  activate(f);
  return TRUE;
}

const char *pdfform_hover(PdfForm *f, double x, double y) {
  int page;
  if (!pdfedit_selecting(pv_edit(f->pv))) return NULL;
  Field *d = field_at(f, x, y, &page);
  if (!d || !usable(d)) return NULL;
  return d->type == PDF_WIDGET_TYPE_TEXT ? "text" : "pointer";
}

gboolean pdfform_key(PdfForm *f, GdkEventKey *ev) {
  guint mods = ev->state & gtk_accelerator_get_default_mod_mask();
  if (mods & ~GDK_SHIFT_MASK) return FALSE;
  if (ev->keyval == GDK_KEY_Tab || ev->keyval == GDK_KEY_ISO_Left_Tab) { if (f->allowed) step(f, (mods & GDK_SHIFT_MASK) != 0); return f->allowed; }
  if (!f->cur.num) return FALSE;
  if (ev->keyval == GDK_KEY_Escape) { f->cur.num = 0; pv_redraw(f->pv); return TRUE; }
  if (ev->keyval == GDK_KEY_space || ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter) { activate(f); return TRUE; }
  return FALSE;
}

gboolean pdfform_typing(PdfForm *f) { return f && f->entry; }
void pdfform_moved(PdfForm *f) { if (f && f->entry) entry_style(f); }
void pdfform_commit(PdfForm *f) { if (f && f->entry) entry_done(f, TRUE); }

void pdfform_changed(PdfForm *f, int page) {
  if (!f) return;
  if (page < 0) {
    if (f->entry) entry_drop(f);
    f->cur.num = 0;
    g_hash_table_remove_all(f->pages);
  } else g_hash_table_remove(f->pages, GINT_TO_POINTER(page));
}

void pdfform_draw(PdfForm *f, cairo_t *cr, int from, int to) {
  if (pv_fullscreen(f->pv) || !f->allowed) return;
  double s = pv_scale(f->pv);
  for (int p = MAX(0, from); p <= to && p < f->src->n; p++) {
    GArray *a = fields_of(f, p);
    for (guint i = 0; i < a->len; i++) {
      Field *d = &g_array_index(a, Field, i);
      if (!usable(d) || d->type == PDF_WIDGET_TYPE_BUTTON) continue;
      double x, y, w = (d->r.x1 - d->r.x0) * s, h = (d->r.y1 - d->r.y0) * s;
      pv_to_canvas(f->pv, p, d->r.x0, d->r.y0, &x, &y);
      cairo_rectangle(cr, x, y, w, h);
      cairo_set_source_rgba(cr, 0, .48, 1, .08);
      cairo_fill(cr);
      if ((d->flags & PDF_FIELD_IS_REQUIRED) && d->empty) {
        cairo_rectangle(cr, x + .5, y + .5, w - 1, h - 1);
        cairo_set_source_rgba(cr, .85, .15, .15, .6);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
      }
      if (f->cur.num == d->num && f->page == p && !f->entry) {
        cairo_rectangle(cr, x - 1, y - 1, w + 2, h + 2);
        cairo_set_source_rgb(cr, 0, .48, 1);
        cairo_set_line_width(cr, 2);
        cairo_stroke(cr);
      }
    }
  }
}

static void reset(PdfForm *f) {
  const char *labels[] = {_("Очистить"), _("Отмена")};
  if (od_confirm(pv_canvas(f->pv), _("Очистить форму?"), _("Все поля станут такими, как в пустом бланке. Это можно отменить: Ctrl+Z."), labels, 2) != 0) return;
  if (f->entry) entry_drop(f);
  fz_context *ctx = f->mu->ctx;
  gboolean ok = FALSE;
  pdf_page *pp = NULL;
  fz_var(ok); fz_var(pp);
  g_mutex_lock(&f->src->lock);
  fz_try(ctx) {
    pdf_begin_operation(ctx, f->mu->pdf, _("Очистить форму"));
    pdf_reset_form(ctx, f->mu->pdf, NULL, 0);
    for (int i = 0; i < f->src->n; i++) {
      pp = pdf_load_page(ctx, f->mu->pdf, i);
      pdf_update_page(ctx, pp);
      fz_drop_page(ctx, (fz_page *)pp);
      pp = NULL;
    }
    pdf_end_operation(ctx, f->mu->pdf);
    ok = TRUE;
  }
  fz_always(ctx) fz_drop_page(ctx, (fz_page *)pp);
  fz_catch(ctx) pdf_abandon_operation(ctx, f->mu->pdf);
  mu_invalidate(f->src, -1);
  g_mutex_unlock(&f->src->lock);
  f->cur.num = 0;
  g_hash_table_remove_all(f->pages);
  if (ok) for (int i = 0; i < f->src->n; i++) pv_invalidate_page(f->pv, i);
  if (ok) pdfedit_changed(pv_edit(f->pv), -1, FALSE);
}

static void flat_copy(PdfForm *f) {
  if (!entry_done(f, FALSE)) return;
  char *base = g_path_get_basename(pv_doc(f->pv)->path), *dot = strrchr(base, '.');
  if (dot) *dot = 0;
  char *name = g_strdup_printf(_("%s (заполнено)"), base), *path = pv_ask_new_file(f->pv, NULL, _("Сохранить копию без полей"), name);
  g_free(base);
  g_free(name);
  if (!path) return;
  GError *error = NULL;
  PdfCopy *c = pdfcopy_new(f->src, NULL, 0, NULL, NULL, &error);
  gboolean ok = FALSE;
  fz_var(ok);
  if (c) {
    fz_try(c->ctx) { pdf_bake_document(c->ctx, c->doc, 0, 1); ok = TRUE; }
    fz_catch(c->ctx) g_set_error(&error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", fz_caught_message(c->ctx));
    ok = ok && pdfcopy_save(c, path, &error);
    pdfcopy_free(c);
  }
  if (ok) od_toast(pv_canvas(f->pv), _("Копия сохранена: поля стали обычным текстом"));
  else {
    const char *labels[] = {"OK"};
    od_confirm(pv_canvas(f->pv), _("Не удалось сохранить"), error ? error->message : NULL, labels, 1);
  }
  g_clear_error(&error);
  g_free(path);
}

static void on_fill(GtkWidget *b, PdfForm *f) { gtk_widget_grab_focus(pv_canvas(f->pv)); step(f, FALSE); }
static void on_clear(GtkWidget *b, PdfForm *f) { reset(f); }
static void on_flat(GtkWidget *b, PdfForm *f) { flat_copy(f); }
static void on_close(GtkWidget *b, PageView *pv) { pv_note_drop(pv, "form"); }

static void add_button(GtkWidget *box, GtkWidget *b, GCallback cb, gpointer data) {
  g_signal_connect(b, "clicked", cb, data);
  gtk_box_pack_start(GTK_BOX(box), b, FALSE, FALSE, 0);
  gtk_widget_show_all(b);
}

static gboolean offer(gpointer data) {
  PdfForm *f = data;
  GtkWidget *b = pv_note(f->pv, "form", "forms", f->allowed ? _("В документе есть поля для заполнения") : _("В документе есть форма, но автор файла запретил её заполнять"));
  if (f->allowed) {
    add_button(b, od_button_new_with_label(NULL, _("Заполнить")), G_CALLBACK(on_fill), f);
    add_button(b, od_button_new_with_label(NULL, _("Очистить")), G_CALLBACK(on_clear), f);
    add_button(b, od_button_new_with_label(NULL, _("Копия без полей")), G_CALLBACK(on_flat), f);
  }
  add_button(b, od_button_new("x", OD_ICON_SMALL), G_CALLBACK(on_close), f->pv);
  return G_SOURCE_REMOVE;
}

static gboolean offer_xfa(gpointer pv) {
  GtkWidget *b = pv_note(pv, "form", "forms", _("Это форма XFA: она работает только в Adobe Acrobat. Здесь видна лишь страница-заглушка. Попросите у автора обычный PDF."));
  add_button(b, od_button_new("x", OD_ICON_SMALL), G_CALLBACK(on_close), pv);
  return G_SOURCE_REMOVE;
}

PdfForm *pdfform_new(PageView *pv) {
  MuSrc *mu = mu_impl(pv_src(pv));
  fz_context *ctx = mu->ctx;
  int fields = 0, allowed = 1;
  gboolean xfa = FALSE;
  fz_var(fields); fz_var(xfa); fz_var(allowed);
  g_mutex_lock(&pv_src(pv)->lock);
  fz_try(ctx) {
    pdf_obj *form = pdf_dict_getp(ctx, pdf_trailer(ctx, mu->pdf), "Root/AcroForm");
    fields = pdf_array_len(ctx, pdf_dict_get(ctx, form, PDF_NAME(Fields)));
    xfa = pdf_dict_get(ctx, form, PDF_NAME(XFA)) != NULL;
    allowed = fz_has_permission(ctx, mu->doc, FZ_PERMISSION_FORM) || fz_has_permission(ctx, mu->doc, FZ_PERMISSION_ANNOTATE) || fz_has_permission(ctx, mu->doc, FZ_PERMISSION_EDIT);
  }
  fz_catch(ctx) fields = 0;
  g_mutex_unlock(&pv_src(pv)->lock);
  if (!fields) {
    if (xfa && !od_quiet) g_idle_add(offer_xfa, pv);
    return NULL;
  }
  PdfForm *f = g_new0(PdfForm, 1);
  f->pv = pv;
  f->src = pv_src(pv);
  f->mu = mu;
  f->allowed = allowed;
  f->pages = g_hash_table_new_full(NULL, NULL, NULL, (GDestroyNotify)g_array_unref);
  if (!od_quiet) g_idle_add(offer, f);
  return f;
}

void pdfform_free(PdfForm *f) {
  if (!f) return;
  g_source_remove_by_user_data(f);
  g_hash_table_unref(f->pages);
  g_free(f->before);
  g_free(f->family);
  g_free(f);
}
