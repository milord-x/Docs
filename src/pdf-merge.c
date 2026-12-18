#include "pdf-merge.h"
#include <math.h>
#include <string.h>

void pdf_order_pages(fz_context *ctx, pdf_document *doc, const int *pages, int n) {
  pdf_obj **o = g_new0(pdf_obj *, MAX(1, n));
  pdf_obj *top = NULL, *kids = NULL;
  int have = pdf_count_pages(ctx, doc);
  gboolean *used = g_new0(gboolean, MAX(1, have));
  fz_var(top); fz_var(kids);
  fz_try(ctx) {
    pdf_obj *inherit[] = {PDF_NAME(Resources), PDF_NAME(MediaBox), PDF_NAME(CropBox), PDF_NAME(Rotate)};
    for (int i = 0; i < n; i++) {
      pdf_obj *p = pdf_lookup_page_obj(ctx, doc, pages[i]);
      if (used[pages[i]]) {
        pdf_obj *c = pdf_copy_dict(ctx, pdf_resolve_indirect(ctx, p));
        pdf_dict_del(ctx, c, PDF_NAME(Annots));
        o[i] = pdf_add_object_drop(ctx, doc, c);
      } else o[i] = pdf_keep_obj(ctx, p);
      used[pages[i]] = TRUE;
      for (guint k = 0; k < G_N_ELEMENTS(inherit); k++) {
        pdf_obj *v = pdf_dict_get(ctx, o[i], inherit[k]) ? NULL : pdf_dict_get_inheritable(ctx, p, inherit[k]);
        if (v) pdf_dict_put(ctx, o[i], inherit[k], v);
      }
    }
    top = pdf_add_new_dict(ctx, doc, 3);
    kids = pdf_new_array(ctx, doc, n);
    for (int i = 0; i < n; i++) {
      pdf_array_push(ctx, kids, o[i]);
      pdf_dict_put(ctx, o[i], PDF_NAME(Parent), top);
    }
    pdf_dict_put(ctx, top, PDF_NAME(Type), PDF_NAME(Pages));
    pdf_dict_put_int(ctx, top, PDF_NAME(Count), n);
    pdf_dict_put(ctx, top, PDF_NAME(Kids), kids);
    pdf_dict_put(ctx, pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root)), PDF_NAME(Pages), top);
  }
  fz_always(ctx) {
    pdf_drop_page_tree(ctx, doc);
    for (int i = 0; i < n; i++) pdf_drop_obj(ctx, o[i]);
    g_free(o);
    g_free(used);
    pdf_drop_obj(ctx, top);
    pdf_drop_obj(ctx, kids);
  }
  fz_catch(ctx) fz_rethrow(ctx);
}

typedef struct { char *title; int page; double y; int parent; gboolean open; } Mark;

static void mark_clear(gpointer p) { g_free(((Mark *)p)->title); }

static int dest_page(fz_context *ctx, pdf_document *doc, pdf_obj *d) {
  if (pdf_is_string(ctx, d) || pdf_is_name(ctx, d)) d = pdf_lookup_dest(ctx, doc, d);
  if (pdf_is_dict(ctx, d)) d = pdf_dict_get(ctx, d, PDF_NAME(D));
  pdf_obj *p = pdf_array_get(ctx, d, 0);
  int n = pdf_count_pages(ctx, doc), at = pdf_is_int(ctx, p) ? pdf_to_int(ctx, p) : pdf_is_dict(ctx, p) ? pdf_lookup_page_number(ctx, doc, p) : -1;
  return at >= 0 && at < n ? at : -1;
}

static void marks_read(fz_context *ctx, pdf_document *doc, pdf_obj *o, int parent, GArray *out, GHashTable *seen, int depth) {
  for (; pdf_is_dict(ctx, o) && out->len < 20000 && depth < 40; o = pdf_dict_get(ctx, o, PDF_NAME(Next))) {
    if (!g_hash_table_add(seen, GINT_TO_POINTER(pdf_to_num(ctx, o)))) return;
    pdf_obj *d = pdf_dict_get(ctx, o, PDF_NAME(Dest)), *act = pdf_dict_get(ctx, o, PDF_NAME(A));
    if (!d && pdf_name_eq(ctx, pdf_dict_get(ctx, act, PDF_NAME(S)), PDF_NAME(GoTo))) d = pdf_dict_get(ctx, act, PDF_NAME(D));
    Mark m = {g_strdup(pdf_dict_get_text_string(ctx, o, PDF_NAME(Title))), dest_page(ctx, doc, d), NAN, parent, pdf_dict_get_int(ctx, o, PDF_NAME(Count)) > 0};
    if (pdf_is_string(ctx, d) || pdf_is_name(ctx, d)) d = pdf_lookup_dest(ctx, doc, d);
    if (pdf_is_dict(ctx, d)) d = pdf_dict_get(ctx, d, PDF_NAME(D));
    pdf_obj *how = pdf_array_get(ctx, d, 1), *y = pdf_name_eq(ctx, how, PDF_NAME(XYZ)) ? pdf_array_get(ctx, d, 3) : pdf_name_eq(ctx, how, PDF_NAME(FitH)) ? pdf_array_get(ctx, d, 2) : NULL;
    if (pdf_is_number(ctx, y)) m.y = pdf_to_real(ctx, y);
    int at = out->len;
    g_array_append_val(out, m);
    marks_read(ctx, doc, pdf_dict_get(ctx, o, PDF_NAME(First)), at, out, seen, depth + 1);
  }
}

static GArray *marks_of(fz_context *ctx, pdf_document *doc) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(Mark));
  GHashTable *seen = g_hash_table_new(NULL, NULL);
  g_array_set_clear_func(a, mark_clear);
  fz_try(ctx) marks_read(ctx, doc, pdf_dict_getp(ctx, pdf_trailer(ctx, doc), "Root/Outlines/First"), -1, a, seen, 0);
  fz_always(ctx) g_hash_table_unref(seen);
  fz_catch(ctx) {}
  return a;
}

static void marks_write(fz_context *ctx, pdf_document *doc, GArray *a) {
  if (!a->len) return;
  pdf_obj *root = pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root)), *top = pdf_dict_get(ctx, root, PDF_NAME(Outlines));
  if (!pdf_is_dict(ctx, top)) {
    pdf_obj *t = pdf_add_new_dict(ctx, doc, 4);
    pdf_dict_put(ctx, t, PDF_NAME(Type), PDF_NAME(Outlines));
    pdf_dict_put_drop(ctx, root, PDF_NAME(Outlines), t);
    top = pdf_dict_get(ctx, root, PDF_NAME(Outlines));
  } else top = pdf_dict_get(ctx, root, PDF_NAME(Outlines));
  pdf_obj **o = g_new0(pdf_obj *, a->len);
  int *count = g_new0(int, a->len), tops = 0;
  fz_try(ctx) {
    for (guint i = 0; i < a->len; i++) {
      Mark *m = &g_array_index(a, Mark, i);
      o[i] = pdf_add_new_dict(ctx, doc, 6);
      pdf_dict_put_text_string(ctx, o[i], PDF_NAME(Title), m->title);
      if (m->page >= 0) {
        pdf_obj *page = pdf_lookup_page_obj(ctx, doc, m->page), *d = pdf_dict_put_array(ctx, o[i], PDF_NAME(Dest), 5);
        pdf_array_push(ctx, d, page);
        if (!isnan(m->y)) {
          pdf_array_push(ctx, d, PDF_NAME(XYZ));
          pdf_array_push(ctx, d, PDF_NULL);
          pdf_array_push_real(ctx, d, m->y);
          pdf_array_push(ctx, d, PDF_NULL);
        } else pdf_array_push(ctx, d, PDF_NAME(Fit));
      }
      pdf_obj *up = m->parent >= 0 ? o[m->parent] : top, *last = pdf_dict_get(ctx, up, PDF_NAME(Last));
      pdf_dict_put(ctx, o[i], PDF_NAME(Parent), up);
      if (last) {
        pdf_dict_put(ctx, o[i], PDF_NAME(Prev), last);
        pdf_dict_put(ctx, last, PDF_NAME(Next), o[i]);
      } else pdf_dict_put(ctx, up, PDF_NAME(First), o[i]);
      pdf_dict_put(ctx, up, PDF_NAME(Last), o[i]);
      if (m->parent >= 0) count[m->parent]++; else tops++;
    }
    for (guint i = 0; i < a->len; i++)
      if (count[i]) pdf_dict_put_int(ctx, o[i], PDF_NAME(Count), g_array_index(a, Mark, i).open ? count[i] : -count[i]);
    pdf_dict_put_int(ctx, top, PDF_NAME(Count), MAX(0, pdf_dict_get_int(ctx, top, PDF_NAME(Count))) + tops);
  }
  fz_always(ctx) {
    for (guint i = 0; i < a->len; i++) pdf_drop_obj(ctx, o[i]);
    g_free(o);
    g_free(count);
  }
  fz_catch(ctx) fz_rethrow(ctx);
}

gboolean pdf_has_outline(fz_context *ctx, pdf_document *doc) {
  GArray *a = marks_of(ctx, doc);
  gboolean r = a->len > 0;
  g_array_unref(a);
  return r;
}

void pdf_prune_outline(fz_context *ctx, pdf_document *doc) {
  GArray *a = marks_of(ctx, doc);
  int n = a->len, gone = 0;
  gboolean *keep = g_new0(gboolean, n + 1);
  int *first = g_new0(int, n + 1);
  for (int i = n - 1; i >= 0; i--) {
    Mark *m = &g_array_index(a, Mark, i);
    if (m->page < 0 && keep[i]) m->page = first[i];
    keep[i] |= m->page >= 0;
    if (keep[i] && m->parent >= 0) { keep[m->parent] = TRUE; first[m->parent] = m->page; }
    gone += !keep[i];
  }
  g_free(first);
  if (gone) {
    int *now = g_new(int, n);
    GArray *b = g_array_new(FALSE, FALSE, sizeof(Mark));
    for (int i = 0; i < n; i++) {
      Mark m = g_array_index(a, Mark, i);
      now[i] = keep[i] ? (int)b->len : -1;
      if (m.parent >= 0) m.parent = now[m.parent];
      if (keep[i]) g_array_append_val(b, m);
    }
    fz_try(ctx) {
      pdf_dict_del(ctx, pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root)), PDF_NAME(Outlines));
      marks_write(ctx, doc, b);
    }
    fz_always(ctx) { g_array_unref(b); g_free(now); g_free(keep); keep = NULL; g_array_unref(a); a = NULL; }
    fz_catch(ctx) fz_rethrow(ctx);
  }
  g_free(keep);
  if (a) g_array_unref(a);
}

void pdf_import_outline(fz_context *ctx, pdf_document *doc, pdf_document *from, const char *title, int first) {
  GArray *a = marks_of(ctx, from);
  Mark top = {g_strdup(title), first, NAN, -1, FALSE};
  for (guint i = 0; i < a->len; i++) {
    Mark *m = &g_array_index(a, Mark, i);
    m->parent++;
    if (m->page >= 0) m->page += first;
  }
  g_array_insert_val(a, 0, top);
  fz_try(ctx) marks_write(ctx, doc, a);
  fz_always(ctx) g_array_unref(a);
  fz_catch(ctx) fz_rethrow(ctx);
}

static gboolean field_keep(fz_context *ctx, pdf_obj *f, GHashTable *on, int depth) {
  pdf_obj *kids = pdf_dict_get(ctx, f, PDF_NAME(Kids));
  if (!pdf_is_array(ctx, kids)) return g_hash_table_contains(on, GINT_TO_POINTER(pdf_to_num(ctx, f)));
  if (depth > 40) return FALSE;
  for (int i = pdf_array_len(ctx, kids) - 1; i >= 0; i--)
    if (!field_keep(ctx, pdf_array_get(ctx, kids, i), on, depth + 1)) pdf_array_delete(ctx, kids, i);
  return pdf_array_len(ctx, kids) > 0;
}

static void names_collect(fz_context *ctx, pdf_document *doc, pdf_obj *node, pdf_obj *out, int depth) {
  pdf_obj *a = pdf_dict_get(ctx, node, PDF_NAME(Names)), *k = pdf_dict_get(ctx, node, PDF_NAME(Kids));
  for (int i = 0; i + 1 < pdf_array_len(ctx, a); i += 2) {
    pdf_obj *d = pdf_array_get(ctx, a, i + 1);
    if (dest_page(ctx, doc, pdf_is_dict(ctx, d) ? pdf_dict_get(ctx, d, PDF_NAME(D)) : d) < 0) continue;
    pdf_array_push(ctx, out, pdf_array_get(ctx, a, i));
    pdf_array_push(ctx, out, d);
  }
  if (depth < 30) for (int i = 0; i < pdf_array_len(ctx, k); i++) names_collect(ctx, doc, pdf_array_get(ctx, k, i), out, depth + 1);
}

void pdf_prune(fz_context *ctx, pdf_document *doc) {
  pdf_obj *root = pdf_dict_get(ctx, pdf_trailer(ctx, doc), PDF_NAME(Root)), *names = pdf_dict_get(ctx, root, PDF_NAME(Names)), *flat = NULL, *old;
  GHashTable *on = g_hash_table_new(NULL, NULL);
  int n = pdf_count_pages(ctx, doc);
  fz_var(flat);
  fz_try(ctx) {
    pdf_prune_outline(ctx, doc);
    for (int i = 0; i < n; i++) {
      pdf_obj *page = pdf_lookup_page_obj(ctx, doc, i), *an = pdf_dict_get(ctx, page, PDF_NAME(Annots));
      pdf_dict_dels(ctx, page, "B");
      pdf_dict_del(ctx, page, PDF_NAME(StructParents));
      for (int k = pdf_array_len(ctx, an) - 1; k >= 0; k--) {
        pdf_obj *a = pdf_array_get(ctx, an, k), *act = pdf_dict_get(ctx, a, PDF_NAME(A)), *d = pdf_dict_get(ctx, a, PDF_NAME(Dest));
        if (!d && pdf_name_eq(ctx, pdf_dict_get(ctx, act, PDF_NAME(S)), PDF_NAME(GoTo))) d = pdf_dict_get(ctx, act, PDF_NAME(D));
        if (pdf_name_eq(ctx, pdf_dict_get(ctx, a, PDF_NAME(Subtype)), PDF_NAME(Link)) && d && dest_page(ctx, doc, d) < 0) { pdf_array_delete(ctx, an, k); continue; }
        pdf_dict_del(ctx, a, PDF_NAME(StructParent));
        pdf_dict_put(ctx, a, PDF_NAME(P), page);
        g_hash_table_add(on, GINT_TO_POINTER(pdf_to_num(ctx, a)));
      }
    }
    static const char *const drop[] = {"StructTreeRoot", "MarkInfo", "PageLabels", "OpenAction", "Threads", "AA", "PieceInfo", "SpiderInfo", NULL};
    for (int i = 0; drop[i]; i++) pdf_dict_dels(ctx, root, drop[i]);
    if (names) pdf_dict_dels(ctx, names, "JavaScript");
    if ((old = pdf_dict_get(ctx, names, PDF_NAME(Dests)))) {
      flat = pdf_new_array(ctx, doc, 8);
      names_collect(ctx, doc, old, flat, 0);
      pdf_obj *node = pdf_dict_put_dict(ctx, names, PDF_NAME(Dests), 1);
      pdf_dict_put(ctx, node, PDF_NAME(Names), flat);
    }
    old = pdf_dict_get(ctx, root, PDF_NAME(Dests));
    for (int i = pdf_dict_len(ctx, old) - 1; i >= 0; i--)
      if (dest_page(ctx, doc, pdf_dict_get_val(ctx, old, i)) < 0) pdf_dict_del(ctx, old, pdf_dict_get_key(ctx, old, i));
    pdf_obj *form = pdf_dict_get(ctx, root, PDF_NAME(AcroForm)), *fields = pdf_dict_get(ctx, form, PDF_NAME(Fields)), *co = pdf_dict_get(ctx, form, PDF_NAME(CO));
    for (int i = pdf_array_len(ctx, fields) - 1; i >= 0; i--) if (!field_keep(ctx, pdf_array_get(ctx, fields, i), on, 0)) pdf_array_delete(ctx, fields, i);
    for (int i = pdf_array_len(ctx, co) - 1; i >= 0; i--) if (!field_keep(ctx, pdf_array_get(ctx, co, i), on, 0)) pdf_array_delete(ctx, co, i);
    if (form) pdf_dict_del(ctx, form, PDF_NAME(XFA));
    if (form && !pdf_array_len(ctx, fields)) pdf_dict_del(ctx, root, PDF_NAME(AcroForm));
  }
  fz_always(ctx) {
    g_hash_table_unref(on);
    pdf_drop_obj(ctx, flat);
  }
  fz_catch(ctx) fz_rethrow(ctx);
}

typedef struct {
  fz_context *ctx;
  pdf_document *doc, *from;
  pdf_graft_map *map;
  GHashTable *groups;
  GHashTable *pages;
  GPtrArray *made;
  GArray *links;
  pdf_obj *form;
  int serial;
} Imp;
typedef struct { pdf_obj *annot; int page; pdf_obj *dest; } Link;

static pdf_obj *graft(Imp *m, pdf_obj *o) { return pdf_graft_mapped_object(m->ctx, m->map, o); }

static void take(Imp *m, pdf_obj *to, pdf_obj *from, pdf_obj *key, gboolean inherit) {
  pdf_obj *v = inherit ? pdf_dict_get_inheritable(m->ctx, from, key) : pdf_dict_get(m->ctx, from, key);
  if (v) pdf_dict_put_drop(m->ctx, to, key, graft(m, v));
}

static pdf_obj *form_fields(Imp *m) {
  fz_context *ctx = m->ctx;
  pdf_obj *root = pdf_dict_get(ctx, pdf_trailer(ctx, m->doc), PDF_NAME(Root)), *form = pdf_dict_get(ctx, root, PDF_NAME(AcroForm));
  if (!m->form) {
    if (!pdf_is_dict(ctx, form)) {
      pdf_dict_put_drop(ctx, root, PDF_NAME(AcroForm), pdf_add_new_dict(ctx, m->doc, 4));
      form = pdf_dict_get(ctx, root, PDF_NAME(AcroForm));
    }
    m->form = form;
    pdf_obj *theirs = pdf_dict_getp(ctx, pdf_trailer(ctx, m->from), "Root/AcroForm");
    if (!pdf_dict_get(ctx, form, PDF_NAME(DA))) take(m, form, theirs, PDF_NAME(DA), FALSE);
    pdf_obj *dr = pdf_dict_get(ctx, form, PDF_NAME(DR)), *tf = pdf_dict_getp(ctx, theirs, "DR/Font");
    if (!dr) take(m, form, theirs, PDF_NAME(DR), FALSE);
    else {
      pdf_obj *fonts = pdf_dict_get(ctx, dr, PDF_NAME(Font));
      if (!fonts) fonts = pdf_dict_put_dict(ctx, dr, PDF_NAME(Font), 4);
      for (int i = 0; i < pdf_dict_len(ctx, tf); i++) {
        pdf_obj *k = pdf_dict_get_key(ctx, tf, i);
        if (!pdf_dict_get(ctx, fonts, k)) pdf_dict_put_drop(ctx, fonts, k, graft(m, pdf_dict_get_val(ctx, tf, i)));
      }
    }
  }
  pdf_obj *f = pdf_dict_get(ctx, form, PDF_NAME(Fields));
  return f ? f : pdf_dict_put_array(ctx, form, PDF_NAME(Fields), 8);
}

static void add_field(Imp *m, pdf_obj *field, const char *name, gboolean calc) {
  fz_context *ctx = m->ctx;
  pdf_obj *fields = form_fields(m);
  char *t = g_strdup(*name ? name : "field");
  g_strdelimit(t, ".", '_');
  if (pdf_lookup_field(ctx, fields, t)) {
    char *u = NULL;
    do { g_free(u); u = g_strdup_printf("%s %d", t, ++m->serial + 1); } while (pdf_lookup_field(ctx, fields, u) && m->serial < 100000);
    g_free(t);
    t = u;
    pdf_dict_del(ctx, field, PDF_NAME(AA));
    calc = FALSE;
  }
  pdf_dict_put_text_string(ctx, field, PDF_NAME(T), t);
  g_free(t);
  pdf_array_push(ctx, fields, field);
  if (calc) {
    pdf_obj *co = pdf_dict_get(ctx, m->form, PDF_NAME(CO));
    if (!co) co = pdf_dict_put_array(ctx, m->form, PDF_NAME(CO), 4);
    pdf_array_push(ctx, co, field);
  }
}

static void import_widget(Imp *m, pdf_obj *w, pdf_obj *to) {
  fz_context *ctx = m->ctx;
  pdf_obj *keys[] = {PDF_NAME(FT), PDF_NAME(Ff), PDF_NAME(V), PDF_NAME(DV), PDF_NAME(DA), PDF_NAME(Q), PDF_NAME(MaxLen), PDF_NAME(Opt), PDF_NAME(AA)};
  pdf_obj *up = pdf_dict_get(ctx, w, PDF_NAME(Parent));
  gboolean own = pdf_dict_get(ctx, w, PDF_NAME(T)) != NULL, calc = pdf_dict_getp(ctx, w, "AA/C") != NULL;
  if (own || !up) {
    char *name = pdf_load_field_name(ctx, w);
    fz_try(ctx) {
      for (guint i = 0; i < G_N_ELEMENTS(keys); i++) take(m, to, w, keys[i], TRUE);
      add_field(m, to, name ? name : "", calc);
    }
    fz_always(ctx) fz_free(ctx, name);
    fz_catch(ctx) fz_rethrow(ctx);
    return;
  }
  int num = pdf_to_num(ctx, up);
  gpointer at;
  pdf_obj *group;
  if (g_hash_table_lookup_extended(m->groups, GINT_TO_POINTER(num), NULL, &at)) group = m->made->pdata[GPOINTER_TO_INT(at)];
  else {
    group = pdf_add_new_dict(ctx, m->doc, 8);
    g_hash_table_insert(m->groups, GINT_TO_POINTER(num), GINT_TO_POINTER(m->made->len));
    g_ptr_array_add(m->made, group);
    for (guint i = 0; i < G_N_ELEMENTS(keys); i++) take(m, group, up, keys[i], TRUE);
    char *name = pdf_load_field_name(ctx, up);
    fz_try(ctx) add_field(m, group, name ? name : "", pdf_dict_getp(ctx, up, "AA/C") != NULL);
    fz_always(ctx) fz_free(ctx, name);
    fz_catch(ctx) fz_rethrow(ctx);
    pdf_dict_put_array(ctx, group, PDF_NAME(Kids), 4);
  }
  pdf_array_push(ctx, pdf_dict_get(ctx, group, PDF_NAME(Kids)), to);
  pdf_dict_put(ctx, to, PDF_NAME(Parent), group);
}

static void import_annot(Imp *m, pdf_obj *a, pdf_obj *page, pdf_obj *list) {
  fz_context *ctx = m->ctx;
  pdf_obj *sub = pdf_dict_get(ctx, a, PDF_NAME(Subtype)), *act = pdf_dict_get(ctx, a, PDF_NAME(A)), *kind = pdf_dict_get(ctx, act, PDF_NAME(S)), *dest = pdf_dict_get(ctx, a, PDF_NAME(Dest)), *to = NULL;
  gboolean widget = pdf_name_eq(ctx, sub, PDF_NAME(Widget)), link = pdf_name_eq(ctx, sub, PDF_NAME(Link));
  if (!pdf_is_dict(ctx, a) || pdf_name_eq(ctx, sub, PDF_NAME(Popup))) return;
  if (!dest && pdf_name_eq(ctx, kind, PDF_NAME(GoTo))) dest = pdf_dict_get(ctx, act, PDF_NAME(D));
  if (link && !dest && !pdf_name_eq(ctx, kind, PDF_NAME(URI))) return;
  static const char *const skip[] = {"P", "Parent", "Popup", "StructParent", "Dest", "A", "IRT", "Kids", "T", NULL};
  fz_var(to);
  fz_try(ctx) {
    to = pdf_add_new_dict(ctx, m->doc, 12);
    for (int i = 0; i < pdf_dict_len(ctx, a); i++) {
      pdf_obj *k = pdf_dict_get_key(ctx, a, i);
      if (g_strv_contains(skip, pdf_to_name(ctx, k)) && !(!widget && !strcmp(pdf_to_name(ctx, k), "T"))) continue;
      if (!strcmp(pdf_to_name(ctx, k), "AA") && !widget) continue;
      pdf_dict_put_drop(ctx, to, k, graft(m, pdf_dict_get_val(ctx, a, i)));
    }
    if (act && (pdf_name_eq(ctx, kind, PDF_NAME(URI)) || (widget && pdf_name_eq(ctx, kind, PDF_NAME(ResetForm))))) pdf_dict_put_drop(ctx, to, PDF_NAME(A), graft(m, act));
    pdf_dict_put(ctx, to, PDF_NAME(P), page);
    if (widget) import_widget(m, a, to);
    if (link && dest) {
      int p = dest_page(ctx, m->from, dest);
      Link l = {pdf_keep_obj(ctx, to), p, dest};
      g_array_append_val(m->links, l);
    } else pdf_array_push(ctx, list, to);
  }
  fz_always(ctx) pdf_drop_obj(ctx, to);
  fz_catch(ctx) fz_rethrow(ctx);
}

void pdf_import_pages(fz_context *ctx, pdf_document *doc, pdf_document *from, const int *pages, int n) {
  Imp m = {.ctx = ctx, .doc = doc, .from = from};
  pdf_obj *page = NULL;
  fz_var(page);
  m.groups = g_hash_table_new(NULL, NULL);
  m.pages = g_hash_table_new(NULL, NULL);
  m.made = g_ptr_array_new();
  m.links = g_array_new(FALSE, FALSE, sizeof(Link));
  fz_try(ctx) {
    m.map = pdf_new_graft_map(ctx, doc);
    for (int i = 0; i < n; i++) {
      pdf_obj *p = pdf_lookup_page_obj(ctx, from, pages[i]), *inherit[] = {PDF_NAME(Resources), PDF_NAME(MediaBox), PDF_NAME(CropBox), PDF_NAME(Rotate)},
              *plain[] = {PDF_NAME(Contents), PDF_NAME(BleedBox), PDF_NAME(TrimBox), PDF_NAME(ArtBox), PDF_NAME(UserUnit), PDF_NAME(Group)};
      page = pdf_add_new_dict(ctx, doc, 10);
      pdf_dict_put(ctx, page, PDF_NAME(Type), PDF_NAME(Page));
      for (guint k = 0; k < G_N_ELEMENTS(inherit); k++) take(&m, page, p, inherit[k], TRUE);
      for (guint k = 0; k < G_N_ELEMENTS(plain); k++) take(&m, page, p, plain[k], FALSE);
      pdf_obj *an = pdf_dict_get(ctx, p, PDF_NAME(Annots));
      if (pdf_array_len(ctx, an)) {
        pdf_obj *list = pdf_dict_put_array(ctx, page, PDF_NAME(Annots), pdf_array_len(ctx, an));
        for (int k = 0; k < pdf_array_len(ctx, an); k++) import_annot(&m, pdf_array_get(ctx, an, k), page, list);
      }
      pdf_insert_page(ctx, doc, -1, page);
      if (!g_hash_table_contains(m.pages, GINT_TO_POINTER(pages[i]))) g_hash_table_insert(m.pages, GINT_TO_POINTER(pages[i]), GINT_TO_POINTER(pdf_to_num(ctx, page)));
      pdf_drop_obj(ctx, page);
      page = NULL;
    }
    for (guint i = 0; i < m.links->len; i++) {
      Link *l = &g_array_index(m.links, Link, i);
      int num = l->page >= 0 ? GPOINTER_TO_INT(g_hash_table_lookup(m.pages, GINT_TO_POINTER(l->page))) : 0;
      if (!num) continue;
      pdf_obj *d = pdf_is_string(ctx, l->dest) || pdf_is_name(ctx, l->dest) ? pdf_lookup_dest(ctx, from, l->dest) : l->dest;
      if (pdf_is_dict(ctx, d)) d = pdf_dict_get(ctx, d, PDF_NAME(D));
      pdf_obj *out = pdf_dict_put_array(ctx, l->annot, PDF_NAME(Dest), 5);
      pdf_array_push_drop(ctx, out, pdf_new_indirect(ctx, doc, num, 0));
      for (int k = 1; k < MIN(6, pdf_array_len(ctx, d)); k++) {
        pdf_obj *v = pdf_array_get(ctx, d, k);
        if (pdf_is_name(ctx, v)) pdf_array_push_name(ctx, out, pdf_to_name(ctx, v));
        else if (pdf_is_number(ctx, v)) pdf_array_push_real(ctx, out, pdf_to_real(ctx, v));
        else pdf_array_push(ctx, out, PDF_NULL);
      }
      if (pdf_array_len(ctx, d) < 2) pdf_array_push(ctx, out, PDF_NAME(Fit));
      pdf_obj *holder = pdf_dict_get(ctx, l->annot, PDF_NAME(P)), *list = pdf_dict_get(ctx, holder, PDF_NAME(Annots));
      pdf_array_push(ctx, list, l->annot);
    }
  }
  fz_always(ctx) {
    pdf_drop_obj(ctx, page);
    for (guint i = 0; i < m.links->len; i++) pdf_drop_obj(ctx, g_array_index(m.links, Link, i).annot);
    for (guint i = 0; i < m.made->len; i++) pdf_drop_obj(ctx, m.made->pdata[i]);
    g_array_unref(m.links);
    g_ptr_array_unref(m.made);
    g_hash_table_unref(m.groups);
    g_hash_table_unref(m.pages);
    pdf_drop_graft_map(ctx, m.map);
  }
  fz_catch(ctx) fz_rethrow(ctx);
}
