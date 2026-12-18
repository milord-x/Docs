#include "xlsx-priv.h"
#include "../chart/chart.h"
#include <string.h>
#include <stdlib.h>
#include <math.h>

#define EMU_PX 9525.0

typedef struct {
  const ShShift *op;
  const char *name;
  gboolean home;
  int changed;
  ShBook *renames;
} Ctx;

static const char *old_name(const ShSheet *s) { return s->file_name ? s->file_name : s->name; }
static const ShShift no_move = {NULL, TRUE, 0, 0};

static gboolean any_rename(ShBook *b) {
  for (guint i = 0; i < b->sheets->len; i++) {
    const ShSheet *s = b->sheets->pdata[i];
    if (s->file_name && strcmp(s->file_name, s->name)) return TRUE;
  }
  return FALSE;
}

gboolean xl_moved(ShBook *b) { return b->ops->len || any_rename(b); }

static gboolean step(ShBook *b, guint i, const ShSheet *home, Ctx *x) {
  if (i < b->ops->len) {
    const ShShift *op = &g_array_index(b->ops, ShShift, i);
    *x = (Ctx){op, old_name(op->sheet), op->sheet == home, 0, NULL};
    return TRUE;
  }
  *x = (Ctx){&no_move, "", FALSE, 0, b};
  return i == b->ops->len && any_rename(b);
}

static char *rename_all(ShBook *b, const char *f) {
  char *cur = g_strdup(f);
  for (int pass = 0; pass < 2; pass++)
    for (guint i = 0; i < b->sheets->len; i++) {
      const ShSheet *s = b->sheets->pdata[i];
      if (!s->file_name || !strcmp(s->file_name, s->name)) continue;
      char tmp[16];
      g_snprintf(tmp, sizeof tmp, "\001%u", i);
      char *n = sh_formula_rename(cur, pass ? tmp : s->file_name, pass ? s->name : tmp);
      if (n) { g_free(cur); cur = n; }
    }
  return cur;
}

static void set_attr(Ctx *x, xmlNodePtr n, const char *name, const char *old, const char *val) {
  if (!g_strcmp0(old, val)) return;
  xmlSetProp(n, (const xmlChar *)name, (const xmlChar *)val);
  x->changed++;
}

static void set_text(Ctx *x, xmlNodePtr n, const char *old, const char *val) {
  if (!g_strcmp0(old, val)) return;
  xmlNodeSetContent(n, NULL);
  xmlNodeAddContent(n, (const xmlChar *)val);
  x->changed++;
}

static void drop(Ctx *x, xmlNodePtr n) {
  xmlUnlinkNode(n);
  xmlFreeNode(n);
  x->changed++;
}

static char *shift_f(Ctx *x, const char *f) { return x->renames ? (strchr(f, '!') ? rename_all(x->renames, f) : NULL) : sh_formula_adjust(f, x->name, x->home, x->op->rows, x->op->at, x->op->n); }

static void shift_f_node(Ctx *x, xmlNodePtr n) {
  char *old = od_xml_text(n);
  char *f = old && *old ? shift_f(x, old) : NULL;
  if (f) set_text(x, n, old, f);
  g_free(old); g_free(f);
}

static void shift_f_attr(Ctx *x, xmlNodePtr n, const char *name) {
  char *old = od_xml_attr(n, name);
  char *f = old && *old ? shift_f(x, old) : NULL;
  if (f) set_attr(x, n, name, old, f);
  g_free(old); g_free(f);
}

static char *shift_sqref(Ctx *x, const char *sqref) {
  GArray *a = g_array_new(FALSE, FALSE, sizeof(ShRange));
  xl_parse_ranges(sqref, a);
  char *r = NULL;
  if (!a->len) r = g_strdup(sqref);
  else if (sh_ranges_shift(a, NULL, 0, x->name, x->op->rows, x->op->at, x->op->n)) r = xl_ranges_text(a);
  g_array_free(a, TRUE);
  return r;
}

static gboolean shift_ref_attr(Ctx *x, xmlNodePtr n, const char *name) {
  char *old = od_xml_attr(n, name);
  if (!old) return TRUE;
  char *v = shift_sqref(x, old);
  if (v) set_attr(x, n, name, old, v);
  gboolean ok = v != NULL;
  g_free(old); g_free(v);
  return ok;
}

static void collect_formulas(xmlNodePtr n, GPtrArray *out) {
  OD_XML_FOREACH(k, n) {
    if (od_xml_is(k, "formula") || od_xml_is(k, "formula1") || od_xml_is(k, "formula2") || od_xml_is(k, "f")) {
      if (od_xml_child(k, "f")) collect_formulas(k, out);
      else g_ptr_array_add(out, k);
    } else collect_formulas(k, out);
  }
}

static gboolean shift_relative(Ctx *x, xmlNodePtr n) {
  xmlNodePtr sq_node = od_xml_child(n, "sqref");
  char *sq = sq_node ? od_xml_text(sq_node) : od_xml_attr(n, "sqref");
  GArray *ranges = g_array_new(FALSE, FALSE, sizeof(ShRange));
  GPtrArray *nodes = g_ptr_array_new();
  collect_formulas(n, nodes);
  char **f = g_new0(char *, nodes->len + 1), **old = g_new0(char *, nodes->len + 1);
  for (guint i = 0; i < nodes->len; i++) { old[i] = od_xml_text(nodes->pdata[i]); f[i] = g_strdup(old[i]); }
  xl_parse_ranges(sq, ranges);
  gboolean ok = TRUE;
  if (x->home && ranges->len) {
    ok = sh_ranges_shift(ranges, f, nodes->len, x->name, x->op->rows, x->op->at, x->op->n);
    if (ok) {
      char *t = xl_ranges_text(ranges);
      if (sq_node) set_text(x, sq_node, sq, t);
      else set_attr(x, n, "sqref", sq, t);
      g_free(t);
    }
  } else
    for (guint i = 0; i < nodes->len; i++) { char *t = f[i] ? shift_f(x, f[i]) : NULL; if (t) { g_free(f[i]); f[i] = t; } }
  for (guint i = 0; i < nodes->len; i++) {
    if (ok) set_text(x, nodes->pdata[i], old[i], f[i]);
    g_free(old[i]); g_free(f[i]);
  }
  OD_XML_FOREACH(r, n) OD_XML_FOREACH(v, r) OD_XML_FOREACH(c, v) {
    if (!od_xml_is(c, "cfvo")) continue;
    char *t = od_xml_attr(c, "type");
    if (!g_strcmp0(t, "formula")) shift_f_attr(x, c, "val");
    g_free(t);
  }
  g_free(old); g_free(f); g_free(sq);
  g_ptr_array_unref(nodes);
  g_array_free(ranges, TRUE);
  return ok;
}

static void shift_filter_cols(Ctx *x, xmlNodePtr n, const ShRange *old, const ShRange *now) {
  if (x->op->rows) return;
  int at = x->op->at, d = x->op->n;
  for (xmlNodePtr c = n->children, next; c; c = next) {
    next = c->next;
    if (!od_xml_is(c, "filterColumn")) continue;
    int col = old->c1 + (int)xl_attr_num(c, "colId", 0);
    if (d < 0 && col >= at && col < at - d) { drop(x, c); continue; }
    if (col >= at) col += d;
    char *o = od_xml_attr(c, "colId"), t[16];
    g_snprintf(t, sizeof t, "%d", col - now->c1);
    set_attr(x, c, "colId", o, t);
    g_free(o);
  }
}

static gboolean shift_filter(Ctx *x, xmlNodePtr n) {
  char *ref = od_xml_attr(n, "ref");
  ShRange old, now;
  gboolean ok = TRUE;
  if (ref && sh_parse_range(ref, &old)) {
    now = old;
    ok = sh_range_shift(&now, x->op->rows, x->op->at, x->op->n);
    if (ok && x->op->rows && x->op->n < 0 && x->op->at <= old.r1 && x->op->at - x->op->n > old.r1) ok = FALSE;
    if (ok) {
      shift_filter_cols(x, n, &old, &now);
      char *t = xl_range_text(&now);
      set_attr(x, n, "ref", ref, t);
      g_free(t);
    }
  }
  g_free(ref);
  return ok;
}

static int node_int(xmlNodePtr n) {
  char *t = n ? od_xml_text(n) : NULL;
  int v = t ? atoi(t) : 0;
  g_free(t);
  return v;
}

static void set_int(Ctx *x, xmlNodePtr n, int old, int val) {
  if (!n || old == val) return;
  char t[16];
  g_snprintf(t, sizeof t, "%d", val);
  set_text(x, n, NULL, t);
}

static int shift_corner(Ctx *x, xmlNodePtr corner) {
  xmlNodePtr ix = od_xml_child(corner, x->op->rows ? "row" : "col"), off = od_xml_child(corner, x->op->rows ? "rowOff" : "colOff");
  int i = node_int(ix), o = node_int(off), ni = i;
  double d = o;
  sh_anchor_shift(&ni, &d, x->op->at, x->op->n);
  set_int(x, ix, i, ni);
  set_int(x, off, o, (int)d);
  return ni - i;
}

static void shift_anchor(Ctx *x, xmlNodePtr a) {
  char *ea = od_xml_attr(a, "editAs");
  xmlNodePtr from = od_xml_child(a, "from"), to = od_xml_child(a, "to");
  if (g_strcmp0(ea, "absolute") && from) {
    int moved = shift_corner(x, from);
    if (to && !g_strcmp0(ea, "oneCell")) {
      xmlNodePtr ix = od_xml_child(to, x->op->rows ? "row" : "col");
      int i = node_int(ix);
      set_int(x, ix, i, i + moved);
    } else if (to) shift_corner(x, to);
  }
  g_free(ea);
}

static void fix_count(xmlNodePtr n) {
  if (!xmlHasProp(n, (const xmlChar *)"count")) return;
  char t[16];
  g_snprintf(t, sizeof t, "%lu", xmlChildElementCount(n));
  xmlSetProp(n, (const xmlChar *)"count", (const xmlChar *)t);
}

static void shift_breaks(Ctx *x, xmlNodePtr n) {
  if (!x->home || x->op->rows != od_xml_is(n, "rowBreaks")) return;
  for (xmlNodePtr b = n->children, next; b; b = next) {
    next = b->next;
    if (!od_xml_is(b, "brk")) continue;
    int id = (int)xl_attr_num(b, "id", 0), at = x->op->at, d = x->op->n;
    if (id < at || (d < 0 && id == at)) continue;
    if (d < 0 && id < at - d) id = at;
    else id += d;
    if (id <= 0) { drop(x, b); continue; }
    char t[16], *o = od_xml_attr(b, "id");
    g_snprintf(t, sizeof t, "%d", id);
    set_attr(x, b, "id", o, t);
    g_free(o);
  }
  char t[16];
  g_snprintf(t, sizeof t, "%lu", xmlChildElementCount(n));
  if (xmlHasProp(n, (const xmlChar *)"count")) xmlSetProp(n, (const xmlChar *)"count", (const xmlChar *)t);
  if (xmlHasProp(n, (const xmlChar *)"manualBreakCount")) xmlSetProp(n, (const xmlChar *)"manualBreakCount", (const xmlChar *)t);
}

static gboolean shift_node(Ctx *x, xmlNodePtr n) {
  static const char *const skip[] = {"sheetData", "cols", "mergeCells", "dimension", "sheetFormatPr", "tableParts", NULL};
  const char *nm = (const char *)n->name;
  if (g_strv_contains(skip, nm)) return TRUE;
  if (!strcmp(nm, "dataValidation") || (!strcmp(nm, "conditionalFormatting"))) return shift_relative(x, n);
  if (!strcmp(nm, "autoFilter")) {
    if (x->home && !shift_filter(x, n)) return FALSE;
  } else if (!strcmp(nm, "rowBreaks") || !strcmp(nm, "colBreaks")) { shift_breaks(x, n); return xmlChildElementCount(n) > 0; }
  else if (!strcmp(nm, "anchor") && od_xml_child(n, "from")) {
    if (x->home) {
      gboolean size = xl_attr_bool(n, "sizeWithCells", FALSE), move = size || xl_attr_bool(n, "moveWithCells", FALSE);
      int d = move ? shift_corner(x, od_xml_child(n, "from")) : 0;
      xmlNodePtr to = od_xml_child(n, "to"), ix = od_xml_child(to, x->op->rows ? "row" : "col");
      if (size) shift_corner(x, to);
      else if (move) { int i = node_int(ix); set_int(x, ix, i, i + d); }
    }
    return TRUE;
  } else if (!strcmp(nm, "f") || !strcmp(nm, "formula")) { shift_f_node(x, n); return TRUE; }
  if (x->home) {
    gboolean ok = TRUE;
    if (strcmp(nm, "autoFilter")) ok = shift_ref_attr(x, n, "ref");
    ok &= shift_ref_attr(x, n, "sqref");
    shift_ref_attr(x, n, "activeCell");
    if (strcmp(nm, "pane")) shift_ref_attr(x, n, "topLeftCell");
    if (!strcmp(nm, "cellWatch") || !strcmp(nm, "inputCells")) ok &= shift_ref_attr(x, n, "r");
    if (!ok && strcmp(nm, "selection")) return FALSE;
    xmlNodePtr sq = od_xml_child(n, "sqref");
    if (sq) {
      char *old = od_xml_text(sq), *v = shift_sqref(x, old);
      if (v) set_text(x, sq, old, v);
      ok = v != NULL;
      g_free(old); g_free(v);
      if (!ok) return FALSE;
    }
  }
  if (!strcmp(nm, "hyperlink")) shift_f_attr(x, n, "location");
  gboolean had = FALSE, left = FALSE;
  for (xmlNodePtr c = n->children, next; c; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    had = TRUE;
    if (shift_node(x, c)) left = TRUE;
    else drop(x, c);
  }
  static const char *const containers[] = {"hyperlinks", "dataValidations", "conditionalFormattings", "ignoredErrors",
                                           "protectedRanges", "cellWatches", "sparklines", "sparklineGroup", "sparklineGroups",
                                           "ext", "extLst", "sortState", NULL};
  if (g_strv_contains(containers, nm)) {
    if (had && !left) return FALSE;
    fix_count(n);
  }
  return TRUE;
}

gboolean xl_shift_sheet(ShBook *book, ShSheet *sh, xmlNodePtr root) {
  int changed = 0;
  Ctx x;
  for (guint i = 0; step(book, i, sh, &x); i++) {
    for (xmlNodePtr c = root->children, next; c; c = next) {
      next = c->next;
      if (c->type == XML_ELEMENT_NODE && !shift_node(&x, c)) drop(&x, c);
    }
    changed += x.changed;
  }
  return changed > 0;
}

gboolean xl_shift_names(ShBook *book, xmlNodePtr names) {
  int changed = 0;
  Ctx x;
  for (guint i = 0; step(book, i, NULL, &x); i++) {
    OD_XML_FOREACH(n, names) shift_f_node(&x, n);
    changed += x.changed;
  }
  return changed > 0;
}

typedef void (*PartFn)(Ctx *x, xmlNodePtr root);

static GBytes *current(OdZip *zip, GHashTable *rep, const char *part) {
  GBytes *b;
  if (g_hash_table_lookup_extended(rep, part, NULL, (gpointer *)&b)) return b ? g_bytes_ref(b) : NULL;
  return od_zip_get(zip, part);
}

static void patch_part(ShBook *book, OdZip *zip, GHashTable *rep, const char *part, ShSheet *home, gboolean only_home, PartFn fn) {
  GBytes *b = part ? current(zip, rep, part) : NULL;
  xmlDocPtr doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  if (!doc) return;
  int changed = 0;
  Ctx x;
  for (guint i = 0; step(book, i, home, &x); i++) {
    if (only_home && !x.home) continue;
    fn(&x, xmlDocGetRootElement(doc));
    changed += x.changed;
  }
  if (changed) g_hash_table_replace(rep, g_strdup(part), od_xml_dump(doc));
  xmlFreeDoc(doc);
}

static void shift_textlinks(Ctx *x, xmlNodePtr n) {
  OD_XML_FOREACH(c, n) {
    if (od_xml_is(c, "sp")) shift_f_attr(x, c, "textlink");
    shift_textlinks(x, c);
  }
}

static void fn_drawing(Ctx *x, xmlNodePtr root) {
  if (x->home) OD_XML_FOREACH(a, root) if (od_xml_is(a, "twoCellAnchor") || od_xml_is(a, "oneCellAnchor")) shift_anchor(x, a);
  shift_textlinks(x, root);
}

static void sweep_refs(Ctx *x, xmlNodePtr list) {
  for (xmlNodePtr c = list ? list->children : NULL, next; c; c = next) {
    next = c->next;
    if (c->type == XML_ELEMENT_NODE && !shift_ref_attr(x, c, "ref")) drop(x, c);
  }
}

static void fn_comments(Ctx *x, xmlNodePtr root) { sweep_refs(x, od_xml_child(root, "commentList")); }
static void fn_threaded(Ctx *x, xmlNodePtr root) { sweep_refs(x, root); }

static void fn_vml(Ctx *x, xmlNodePtr root) {
  for (xmlNodePtr s = root->children, next; s; s = next) {
    next = s->next;
    xmlNodePtr cd = od_xml_is(s, "shape") ? od_xml_child(s, "ClientData") : NULL;
    if (!cd) continue;
    xmlNodePtr ix = od_xml_child(cd, x->op->rows ? "Row" : "Column"), an = od_xml_child(cd, "Anchor");
    int at = x->op->at, d = x->op->n, v = node_int(ix), moved = 0;
    if (ix && v >= at) {
      if (d < 0 && v < at - d) { drop(x, s); continue; }
      set_int(x, ix, v, v + d);
      moved = d;
    }
    if (!an || !moved) continue;
    char *t = od_xml_text(an), **p = g_strsplit(t ? t : "", ",", -1);
    if (g_strv_length(p) == 8) {
      int k = x->op->rows ? 2 : 0;
      for (int i = k; i < 8; i += 4) { int o = MAX(atoi(p[i]) + moved, 0); g_free(p[i]); p[i] = g_strdup_printf(" %d", o); }
      char *nt = g_strjoinv(",", p);
      set_text(x, an, t, nt);
      g_free(nt);
    }
    g_strfreev(p);
    g_free(t);
  }
}

static gboolean table_gone;

static void fn_table(Ctx *x, xmlNodePtr t) {
  char *ref = od_xml_attr(t, "ref");
  ShRange old, now;
  gboolean rows = x->op->rows;
  int at = x->op->at, d = x->op->n;
  gboolean ok = ref && sh_parse_range(ref, &old);
  xmlNodePtr cols = od_xml_child(t, "tableColumns"), af = od_xml_child(t, "autoFilter"), ss = od_xml_child(t, "sortState");
  if (ok && x->home && !table_gone) {
    now = old;
    if (!sh_range_shift(&now, rows, at, d)) table_gone = TRUE;
    else {
      int hdr = (int)xl_attr_num(t, "headerRowCount", 1), tot = (int)xl_attr_num(t, "totalsRowCount", 0);
      if (rows && d < 0 && at <= old.r1 && at - d > old.r1 && hdr) {
        hdr = 0;
        xmlSetProp(t, (const xmlChar *)"headerRowCount", (const xmlChar *)"0");
        if (af) { drop(x, af); af = NULL; }
      }
      if (rows && d < 0 && at <= old.r2 && at - d > old.r2 && tot) {
        tot = 0;
        xmlUnsetProp(t, (const xmlChar *)"totalsRowCount");
        xmlSetProp(t, (const xmlChar *)"totalsRowShown", (const xmlChar *)"0");
      }
      if (now.r2 - now.r1 + 1 <= hdr + tot) table_gone = TRUE;
      char *s = xl_range_text(&now);
      set_attr(x, t, "ref", ref, s);
      g_free(s);
      if (!rows && cols && d > 0 && at > old.c1 && at <= old.c2) {
        int max = 0, i = 0;
        xmlNodePtr before = NULL;
        OD_XML_FOREACH(c, cols) { max = MAX(max, (int)xl_attr_num(c, "id", 0)); if (i++ == at - old.c1) before = c; }
        for (int k = 0; k < d && before; k++) {
          xmlNodePtr c = xmlNewNode(cols->ns, (const xmlChar *)"tableColumn");
          char id[16], nm[48];
          g_snprintf(id, sizeof id, "%d", ++max);
          g_snprintf(nm, sizeof nm, _("Столбец%d"), max);
          xmlSetProp(c, (const xmlChar *)"id", (const xmlChar *)id);
          xmlSetProp(c, (const xmlChar *)"name", (const xmlChar *)nm);
          xmlAddPrevSibling(before, c);
        }
      } else if (!rows && cols && d < 0) {
        int i = old.c1;
        for (xmlNodePtr c = cols->children, next; c; c = next) {
          next = c->next;
          if (c->type != XML_ELEMENT_NODE) continue;
          if (i >= at && i < at - d) drop(x, c);
          i++;
        }
      }
      if (cols) fix_count(cols);
    }
  }
  if (af && x->home && !shift_filter(x, af)) drop(x, af);
  if (ss && x->home && !shift_node(x, ss)) drop(x, ss);
  OD_XML_FOREACH(c, cols) OD_XML_FOREACH(f, c)
    if (od_xml_is(f, "calculatedColumnFormula") || od_xml_is(f, "totalsRowFormula")) shift_f_node(x, f);
  g_free(ref);
}

static void fn_pivot(Ctx *x, xmlNodePtr root) {
  xmlNodePtr loc = od_xml_child(root, "location");
  if (loc) shift_ref_attr(x, loc, "ref");
}

static void fn_pivot_cache(Ctx *x, xmlNodePtr root) {
  xmlNodePtr ws = od_xml_child(od_xml_child(root, "cacheSource"), "worksheetSource");
  char *s = od_xml_attr(ws, "sheet");
  if (ws && s && x->renames) {
    for (guint i = 0; i < x->renames->sheets->len; i++) {
      const ShSheet *sh = x->renames->sheets->pdata[i];
      if (!strcmp(s, old_name(sh))) { set_attr(x, ws, "sheet", s, sh->name); break; }
    }
  } else if (ws && s && !strcmp(s, x->name)) shift_ref_attr(x, ws, "ref");
  g_free(s);
}

static void fn_chartex(Ctx *x, xmlNodePtr n) {
  OD_XML_FOREACH(c, n) { if (od_xml_is(c, "f")) shift_f_node(x, c); else fn_chartex(x, c); }
}

static char *remap_ref(const char *ref, gpointer data) {
  ShBook *book = data;
  char *cur = g_strdup(ref);
  for (guint i = 0; i < book->ops->len; i++) {
    const ShShift *op = &g_array_index(book->ops, ShShift, i);
    char *n = sh_formula_adjust(cur, old_name(op->sheet), FALSE, op->rows, op->at, op->n);
    if (n) { g_free(cur); cur = n; }
  }
  if (any_rename(book)) { char *n = rename_all(book, cur); g_free(cur); cur = n; }
  if (!strcmp(cur, ref)) g_clear_pointer(&cur, g_free);
  return cur;
}

void xl_shift_parts(ShBook *book, OdZip *zip, GHashTable *rep) {
  if (!xl_moved(book)) return;
  GPtrArray *names = od_zip_names(zip);
  for (guint i = 0; i < names->len; i++) {
    const char *p = names->pdata[i];
    if (!g_str_has_suffix(p, ".xml")) continue;
    if (strstr(p, "charts/chartEx")) patch_part(book, zip, rep, p, NULL, FALSE, fn_chartex);
    else if (strstr(p, "charts/chart")) {
      GBytes *b = current(zip, rep, p), *n = b ? od_chart_remap(b, remap_ref, book) : NULL;
      if (n) g_hash_table_replace(rep, g_strdup(p), n);
      if (b) g_bytes_unref(b);
    } else if (strstr(p, "pivotCache/pivotCacheDefinition")) patch_part(book, zip, rep, p, NULL, FALSE, fn_pivot_cache);
  }
  for (guint i = 0; i < book->sheets->len; i++) {
    ShSheet *sh = book->sheets->pdata[i];
    if (!sh->part) continue;
    char *rp = xl_rels_path(sh->part);
    gboolean has = od_zip_has(zip, rp);
    char *dir = g_path_get_dirname(sh->part);
    GBytes *rb = has ? od_zip_get(zip, rp) : NULL;
    xmlDocPtr rd = od_xml_parse(rb);
    if (rb) g_bytes_unref(rb);
    OD_XML_FOREACH(r, rd ? xmlDocGetRootElement(rd) : NULL) {
      char *type = od_xml_attr(r, "Type"), *target = od_xml_attr(r, "Target"), *part = xl_resolve(dir, target);
      const char *t = type ? strrchr(type, '/') : NULL;
      t = t ? t + 1 : "";
      if (!strcmp(t, "drawing")) patch_part(book, zip, rep, part, sh, FALSE, fn_drawing);
      else if (!strcmp(t, "comments")) patch_part(book, zip, rep, part, sh, TRUE, fn_comments);
      else if (!strcmp(t, "threadedComment")) patch_part(book, zip, rep, part, sh, TRUE, fn_threaded);
      else if (!strcmp(t, "vmlDrawing")) patch_part(book, zip, rep, part, sh, TRUE, fn_vml);
      else if (!strcmp(t, "pivotTable")) patch_part(book, zip, rep, part, sh, TRUE, fn_pivot);
      else if (!strcmp(t, "table")) {
        table_gone = FALSE;
        patch_part(book, zip, rep, part, sh, FALSE, fn_table);
        if (table_gone) g_hash_table_replace(rep, g_strdup(part), NULL);
      }
      g_free(type); g_free(target); g_free(part);
    }
    if (rd) xmlFreeDoc(rd);
    g_free(dir);
    g_free(rp);
  }
}
