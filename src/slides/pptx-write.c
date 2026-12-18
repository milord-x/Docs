#include "pptx.h"
#include "authoring.h"
#include "corners.h"
#include "geom.h"
#include "util.h"
#include "i18n.h"
#include <libxml/parser.h>
#include <librsvg/rsvg.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NS_P "http://schemas.openxmlformats.org/presentationml/2006/main"
#define NS_A "http://schemas.openxmlformats.org/drawingml/2006/main"
#define NS_R "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
#define NS_PKG_REL "http://schemas.openxmlformats.org/package/2006/relationships"
#define RT_BASE "http://schemas.openxmlformats.org/officeDocument/2006/relationships/"
#define CT_SLIDE "application/vnd.openxmlformats-officedocument.presentationml.slide+xml"

typedef struct {
  OdZip *zip;
  SlPres *pres;
  GHashTable *replace;
  xmlDocPtr ct;
  GHashTable *docs;
  GHashTable *taken;
  GError **error;
  char *pres_part;
  xmlDocPtr pres_doc;
  struct Rels *prels;
  GPtrArray *diagrams;
  GHashTable *linked;
  char *notes_master;
  gboolean failed;
  GPtrArray *masters;
} W;

static gint64 emu(double pt) { return (gint64)llround(pt * SL_EMU_PER_PT); }

typedef struct Rels Rels;

static void set_int(xmlNodePtr n, const char *name, gint64 v) {
  char buf[32];
  g_snprintf(buf, sizeof buf, "%" G_GINT64_FORMAT, v);
  xmlSetProp(n, (const xmlChar *)name, (const xmlChar *)buf);
}

static void set_str(xmlNodePtr n, const char *name, const char *v) { xmlSetProp(n, (const xmlChar *)name, (const xmlChar *)v); }

static void unset(xmlNodePtr n, const char *name) { xmlUnsetProp(n, (const xmlChar *)name); }

static xmlNsPtr ns_for(xmlNodePtr ctx, const char *href, const char *prefix) {
  xmlNodePtr root = xmlDocGetRootElement(ctx->doc);
  xmlNsPtr ns = xmlSearchNsByHref(ctx->doc, ctx, (const xmlChar *)href);
  if (!ns && root) ns = xmlSearchNsByHref(ctx->doc, root, (const xmlChar *)href);
  if (!ns && root) ns = xmlNewNs(root, (const xmlChar *)href, (const xmlChar *)prefix);
  return ns;
}

static xmlNodePtr new_a(xmlNodePtr ctx, const char *name) {
  return xmlNewDocNode(ctx->doc, ns_for(ctx, NS_A, "a"), (const xmlChar *)name, NULL);
}

static xmlNodePtr new_p(xmlNodePtr ctx, const char *name) {
  return xmlNewDocNode(ctx->doc, ns_for(ctx, NS_P, "p"), (const xmlChar *)name, NULL);
}

static xmlNodePtr add_a(xmlNodePtr parent, const char *name) {
  xmlNodePtr n = new_a(parent, name);
  xmlAddChild(parent, n);
  return n;
}

static xmlNodePtr add_p(xmlNodePtr parent, const char *name) {
  xmlNodePtr n = new_p(parent, name);
  xmlAddChild(parent, n);
  return n;
}

static xmlNodePtr parse_fragment(xmlNodePtr ctx, const char *xml) {
  if (!xml || !*xml) return NULL;
  xmlNodePtr list = NULL;
  if (xmlParseInNodeContext(ctx, xml, (int)strlen(xml), XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING, &list) != XML_ERR_OK) {
    if (list) xmlFreeNodeList(list);
    return NULL;
  }
  xmlNodePtr el = NULL;
  for (xmlNodePtr c = list; c; c = c->next)
    if (c->type == XML_ELEMENT_NODE) { el = c; break; }
  if (el) {
    if (el == list) list = el->next;
    else {
      for (xmlNodePtr c = list; c; c = c->next) if (c->next == el) { c->next = el->next; break; }
    }
    if (el->next) el->next->prev = el->prev;
    el->next = el->prev = NULL;
    el->parent = NULL;
  }
  if (list) xmlFreeNodeList(list);
  return el;
}

static void remove_children(xmlNodePtr n, const char *const *names) {
  for (xmlNodePtr c = n ? n->children : NULL, next; c; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    for (int i = 0; names[i]; i++)
      if (!strcmp((const char *)c->name, names[i])) {
        xmlUnlinkNode(c);
        xmlFreeNode(c);
        break;
      }
  }
}

static const char *const fill_names[] = {"noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill", NULL};

static char *hex(SlColor c) {
  return g_strdup_printf("%02X%02X%02X", (int)lround(CLAMP(c.r, 0, 1) * 255), (int)lround(CLAMP(c.g, 0, 1) * 255),
                         (int)lround(CLAMP(c.b, 0, 1) * 255));
}

static xmlNodePtr solid_fill(xmlNodePtr ctx, SlColor c) {
  xmlNodePtr f = new_a(ctx, "solidFill");
  xmlNodePtr clr = add_a(f, "srgbClr");
  char *h = hex(c);
  set_str(clr, "val", h);
  g_free(h);
  if (c.a < 0.999f) set_int(add_a(clr, "alpha"), "val", lround(c.a * 100000));
  return f;
}

static xmlNodePtr full_fill(xmlNodePtr ctx, const SlFill *f, Rels *rels, const char *part);

static xmlNodePtr fill_node(xmlNodePtr ctx, const SlFill *f) {
  if (f->type == SL_FILL_SOLID) return solid_fill(ctx, f->color);
  if (f->type == SL_FILL_GRAD && f->n_stops > 1) return full_fill(ctx, f, NULL, NULL);
  if (f->type == SL_FILL_GRAD && f->n_stops) return solid_fill(ctx, f->stops[0].c);
  return new_a(ctx, "noFill");
}

static void insert_after_any(xmlNodePtr parent, xmlNodePtr n, const char *const *after) {
  xmlNodePtr anchor = NULL;
  for (xmlNodePtr c = parent->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE) continue;
    for (int i = 0; after[i]; i++) if (!strcmp((const char *)c->name, after[i])) anchor = c;
  }
  if (anchor) xmlAddNextSibling(anchor, n);
  else if (parent->children) xmlAddPrevSibling(parent->children, n);
  else xmlAddChild(parent, n);
}

struct Rels {
  char *part;
  xmlDocPtr doc;
  gboolean changed;
};

static GBytes *w_part(W *w, const char *part) {
  GBytes *b = g_hash_table_lookup(w->replace, part);
  if (!b && !(b = od_zip_get(w->zip, part))) b = sl_pres_media(w->pres, part);
  else if (b != g_hash_table_lookup(w->replace, part)) return b;
  return b ? g_bytes_ref(b) : NULL;
}

static Rels *rels_load(W *w, const char *owner, const char *from) {
  Rels *r = g_new0(Rels, 1);
  r->part = sl_part_rels(owner);
  char *src = sl_part_rels(from ? from : owner);
  GBytes *b = w_part(w, src);
  r->doc = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  g_free(src);
  if (!r->doc) {
    r->doc = xmlNewDoc((const xmlChar *)"1.0");
    xmlNodePtr root = xmlNewDocNode(r->doc, NULL, (const xmlChar *)"Relationships", NULL);
    xmlNewNs(root, (const xmlChar *)NS_PKG_REL, NULL);
    xmlSetNs(root, root->nsDef);
    xmlDocSetRootElement(r->doc, root);
  }
  r->changed = from != NULL;
  return r;
}

static void rels_free(Rels *r) {
  xmlFreeDoc(r->doc);
  g_free(r->part);
  g_free(r);
}

static char *rels_new_id(Rels *r) {
  int max = 0;
  OD_XML_FOREACH(c, xmlDocGetRootElement(r->doc)) {
    char *id = od_xml_attr(c, "Id");
    if (id && g_str_has_prefix(id, "rId")) max = MAX(max, atoi(id + 3));
    g_free(id);
  }
  return g_strdup_printf("rId%d", max + 1);
}

static xmlNodePtr rels_find(Rels *r, const char *id) {
  OD_XML_FOREACH(c, xmlDocGetRootElement(r->doc)) {
    char *v = od_xml_attr(c, "Id");
    gboolean m = v && !strcmp(v, id);
    g_free(v);
    if (m) return c;
  }
  return NULL;
}

static char *relative(const char *owner, const char *target) {
  char **a = g_strsplit(owner, "/", -1), **b = g_strsplit(target, "/", -1);
  int na = g_strv_length(a) - 1, nb = g_strv_length(b) - 1, i = 0;
  while (i < na && i < nb && !strcmp(a[i], b[i])) i++;
  GString *s = g_string_new(NULL);
  for (int k = i; k < na; k++) g_string_append(s, "../");
  for (int k = i; k <= nb; k++) {
    g_string_append(s, b[k]);
    if (k < nb) g_string_append_c(s, '/');
  }
  g_strfreev(a);
  g_strfreev(b);
  return g_string_free(s, FALSE);
}

static char *rels_add(Rels *r, const char *owner, const char *type, const char *target_part) {
  char *rel_target = relative(owner, target_part);
  OD_XML_FOREACH(c, xmlDocGetRootElement(r->doc)) {
    char *t = od_xml_attr(c, "Target"), *ty = od_xml_attr(c, "Type");
    gboolean same = t && ty && g_str_has_suffix(ty, type) && (!strcmp(t, rel_target) || !strcmp(t + (t[0] == '/'), target_part));
    g_free(t);
    g_free(ty);
    if (same) {
      g_free(rel_target);
      return od_xml_attr(c, "Id");
    }
  }
  char *id = rels_new_id(r);
  xmlNodePtr root = xmlDocGetRootElement(r->doc);
  xmlNodePtr n = xmlNewChild(root, root->ns, (const xmlChar *)"Relationship", NULL);
  set_str(n, "Id", id);
  char *full = g_strconcat(RT_BASE, type, NULL);
  set_str(n, "Type", full);
  g_free(full);
  set_str(n, "Target", rel_target);
  g_free(rel_target);
  r->changed = TRUE;
  return id;
}

static void rels_remove_type(Rels *r, const char *suffix) {
  xmlNodePtr root = xmlDocGetRootElement(r->doc);
  for (xmlNodePtr c = root->children, next; c; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    char *ty = od_xml_attr(c, "Type");
    if (ty && g_str_has_suffix(ty, suffix)) {
      xmlUnlinkNode(c);
      xmlFreeNode(c);
      r->changed = TRUE;
    }
    g_free(ty);
  }
}

static void put_doc(W *w, const char *part, xmlDocPtr doc) {
  g_hash_table_replace(w->replace, g_strdup(part), od_xml_dump(doc));
  g_hash_table_add(w->taken, g_strdup(part));
}

static void rels_save(W *w, Rels *r) {
  if (r->changed) put_doc(w, r->part, r->doc);
}

static void ct_override(W *w, const char *part, const char *type) {
  xmlNodePtr root = xmlDocGetRootElement(w->ct);
  char *name = g_strconcat("/", part, NULL);
  OD_XML_FOREACH(c, root) {
    char *pn = od_xml_attr(c, "PartName");
    gboolean m = pn && !strcmp(pn, name);
    g_free(pn);
    if (m) { g_free(name); return; }
  }
  xmlNodePtr n = xmlNewChild(root, root->ns, (const xmlChar *)"Override", NULL);
  set_str(n, "PartName", name);
  set_str(n, "ContentType", type);
  g_free(name);
}

static void ct_remove(W *w, const char *part) {
  xmlNodePtr root = xmlDocGetRootElement(w->ct);
  char *name = g_strconcat("/", part, NULL);
  for (xmlNodePtr c = root->children, next; c; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    char *pn = od_xml_attr(c, "PartName");
    if (pn && !strcmp(pn, name)) {
      xmlUnlinkNode(c);
      xmlFreeNode(c);
    }
    g_free(pn);
  }
  g_free(name);
}

static void ct_default(W *w, const char *ext, const char *type) {
  xmlNodePtr root = xmlDocGetRootElement(w->ct);
  OD_XML_FOREACH(c, root) {
    char *e = od_xml_attr(c, "Extension");
    gboolean m = e && !g_ascii_strcasecmp(e, ext);
    g_free(e);
    if (m) return;
  }
  xmlNodePtr n = xmlNewDocNode(w->ct, root->ns, (const xmlChar *)"Default", NULL);
  set_str(n, "Extension", ext);
  set_str(n, "ContentType", type);
  if (root->children) xmlAddPrevSibling(root->children, n);
  else xmlAddChild(root, n);
}

static char *free_part(W *w, const char *dir, const char *stem, const char *ext) {
  for (int n = 1;; n++) {
    char *p = g_strdup_printf("%s/%s%d.%s", dir, stem, n, ext);
    if (!od_zip_has(w->zip, p) && !g_hash_table_contains(w->taken, p)) {
      g_hash_table_add(w->taken, g_strdup(p));
      return p;
    }
    g_free(p);
  }
}

static gboolean owned_rel(const char *type) {
  static const char *const own[] = {"/chart", "/chartEx", "/package", "/oleObject", "/chartStyle", "/chartColorStyle",
    "/chartUserShapes", "/themeOverride", "/diagramData", "/diagramDrawing", "/diagramLayout", "/diagramQuickStyle",
    "/diagramColors", NULL};
  for (int i = 0; own[i]; i++) if (g_str_has_suffix(type, own[i])) return TRUE;
  return FALSE;
}

static void bring_part(W *w, const char *part, int depth);

static char *dup_part(W *w, const char *part, int depth) {
  GBytes *b = w_part(w, part);
  if (!b) return NULL;
  char *dir = g_path_get_dirname(part), *base = g_path_get_basename(part);
  char *dot = strrchr(base, '.');
  const char *ext = "bin";
  if (dot) { *dot = 0; ext = dot + 1; }
  for (gsize n = strlen(base); n > 1 && g_ascii_isdigit(base[n - 1]); n--) base[n - 1] = 0;
  char *np = free_part(w, dir, base, ext);
  g_free(dir);
  g_free(base);
  g_hash_table_replace(w->replace, g_strdup(np), b);
  char *name = g_strconcat("/", part, NULL);
  OD_XML_FOREACH(c, xmlDocGetRootElement(w->ct)) {
    char *pn = od_xml_attr(c, "PartName");
    gboolean m = pn && !strcmp(pn, name);
    g_free(pn);
    if (!m) continue;
    char *ct = od_xml_attr(c, "ContentType");
    if (ct) ct_override(w, np, ct);
    g_free(ct);
    break;
  }
  const char *brought = od_zip_has(w->zip, part) ? NULL : g_hash_table_lookup(w->pres->part_types, part);
  if (brought) ct_override(w, np, brought);
  g_free(name);
  char *rp = sl_part_rels(part);
  GBytes *rb = w_part(w, rp);
  if (rb && depth < 4) {
    Rels *rels = rels_load(w, np, part);
    OD_XML_FOREACH(rel, xmlDocGetRootElement(rels->doc)) {
      char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target"), *mode = od_xml_attr(rel, "TargetMode");
      if (ty && t && !mode && owned_rel(ty)) {
        char *target = sl_part_resolve(part, t), *nt = dup_part(w, target, depth + 1);
        if (nt) {
          char *rt = relative(np, nt);
          set_str(rel, "Target", rt);
          g_free(rt);
        }
        g_free(nt);
        g_free(target);
      } else if (ty && t && !mode) { char *target = sl_part_resolve(part, t); bring_part(w, target, 0); g_free(target); }
      g_free(ty); g_free(t); g_free(mode);
    }
    rels_save(w, rels);
    rels_free(rels);
  }
  if (rb) g_bytes_unref(rb);
  g_free(rp);
  return np;
}

static void dup_notes(W *w, const char *src, const char *part, Rels *rels) {
  Rels *from = rels_load(w, src, NULL);
  char *notes = NULL;
  OD_XML_FOREACH(rel, xmlDocGetRootElement(from->doc)) {
    char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target");
    if (ty && t && !notes && g_str_has_suffix(ty, "/notesSlide")) notes = sl_part_resolve(src, t);
    g_free(ty); g_free(t);
  }
  rels_free(from);
  char *np = notes ? dup_part(w, notes, 0) : NULL;
  if (np) {
    Rels *nr = rels_load(w, np, notes);
    OD_XML_FOREACH(rel, xmlDocGetRootElement(nr->doc)) {
      char *ty = od_xml_attr(rel, "Type");
      if (ty && g_str_has_suffix(ty, "/slide")) {
        char *t = relative(np, part);
        set_str(rel, "Target", t);
        g_free(t);
      }
      g_free(ty);
    }
    rels_save(w, nr);
    rels_free(nr);
    g_free(rels_add(rels, part, "notesSlide", np));
  }
  g_free(np);
  g_free(notes);
}

static void rpr_apply(xmlNodePtr rpr, const SlRun *r) {
  if (r->dirty & SL_RUN_SIZE) set_int(rpr, "sz", lround(r->size * 100));
  if (r->dirty & SL_RUN_BOLD) set_str(rpr, "b", r->bold ? "1" : "0");
  if (r->dirty & SL_RUN_ITALIC) set_str(rpr, "i", r->italic ? "1" : "0");
  if (r->dirty & SL_RUN_UNDERLINE) set_str(rpr, "u", r->underline ? "sng" : "none");
  if (r->dirty & SL_RUN_STRIKE) set_str(rpr, "strike", r->strike ? "sngStrike" : "noStrike");
  if (r->dirty & SL_RUN_COLOR) {
    remove_children(rpr, fill_names);
    xmlNodePtr f = solid_fill(rpr, r->color);
    static const char *const after[] = {"ln", NULL};
    insert_after_any(rpr, f, after);
  }
  if ((r->dirty & SL_RUN_FONT) && r->font) {
    static const char *const latin[] = {"latin", NULL};
    remove_children(rpr, latin);
    xmlNodePtr l = new_a(rpr, "latin");
    set_str(l, "typeface", r->font);
    static const char *const after[] = {"ln", "noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill",
                                        "effectLst", "effectDag", "highlight", "uLnTx", "uLn", "uFillTx", "uFill", NULL};
    insert_after_any(rpr, l, after);
  }
}

static xmlNodePtr make_rpr(xmlNodePtr ctx, const char *xml, const char *name, const SlRun *r) {
  xmlNodePtr n = parse_fragment(ctx, xml);
  if (n) xmlNodeSetName(n, (const xmlChar *)name);
  else {
    n = new_a(ctx, name);
    set_str(n, "lang", "ru-RU");
    set_str(n, "dirty", "0");
  }
  if (r) rpr_apply(n, r);
  return n;
}

static const char *algn_value(SlAlign a) {
  return a == SL_ALIGN_CENTER ? "ctr" : a == SL_ALIGN_RIGHT ? "r" : a == SL_ALIGN_JUSTIFY ? "just" : "l";
}

static const char *anchor_value(SlAnchor a) { return a == SL_ANCHOR_MIDDLE ? "ctr" : a == SL_ANCHOR_BOTTOM ? "b" : "t"; }

static void patch_bullet(xmlNodePtr ppr, const SlPara *pa) {
  static const char *const old[] = {"buNone", "buAutoNum", "buChar", "buBlip", "buFont", "buFontTx", NULL};
  static const char *const after[] = {"lnSpc", "spcBef", "spcAft", "buClrTx", "buClr", "buSzTx", "buSzPct", "buSzPts", "buFontTx", "buFont", NULL};
  static const char *const num[] = {"arabicPeriod", "arabicParenR", "arabicParenBoth", "arabicPlain", "alphaLcPeriod",
                                    "alphaUcPeriod", "alphaLcParenR", "alphaUcParenR", "romanLcPeriod", "romanUcPeriod"};
  remove_children(ppr, old);
  set_int(ppr, "marL", emu(MAX(pa->mar_l, 0)));
  set_int(ppr, "indent", emu(pa->indent));
  xmlNodePtr b;
  if (pa->bullet == SL_BULLET_NONE) b = new_a(ppr, "buNone");
  else if (pa->bullet == SL_BULLET_NUM) {
    b = new_a(ppr, "buAutoNum");
    set_str(b, "type", num[CLAMP(pa->bu_scheme, 0, 9)]);
    if (pa->bu_start > 1) set_int(b, "startAt", pa->bu_start);
  } else {
    b = new_a(ppr, "buChar");
    set_str(b, "char", pa->bu_char ? pa->bu_char : "•");
  }
  insert_after_any(ppr, b, after);
  if (pa->bullet == SL_BULLET_NONE) return;
  gboolean has_clr = FALSE, has_sz = FALSE;
  for (xmlNodePtr c = ppr->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE) continue;
    const char *n = (const char *)c->name;
    if (!strcmp(n, "buClr") || !strcmp(n, "buClrTx")) has_clr = TRUE;
    if (!strcmp(n, "buSzPct") || !strcmp(n, "buSzPts") || !strcmp(n, "buSzTx")) has_sz = TRUE;
  }
  if (pa->bu_has_color && !has_clr) {
    static const char *const before[] = {"lnSpc", "spcBef", "spcAft", NULL};
    xmlNodePtr c = new_a(ppr, "buClr"), sf = solid_fill(c, pa->bu_color), rgb = sf->children;
    xmlUnlinkNode(rgb);
    xmlAddChild(c, rgb);
    xmlFreeNode(sf);
    insert_after_any(ppr, c, before);
  }
  if (pa->bu_size > 0 && fabs(pa->bu_size - 1) > 0.01 && !has_sz) {
    static const char *const before[] = {"lnSpc", "spcBef", "spcAft", "buClrTx", "buClr", NULL};
    xmlNodePtr n = new_a(ppr, "buSzPct");
    set_int(n, "val", CLAMP(lround(pa->bu_size * 100000), 25000, 400000));
    insert_after_any(ppr, n, before);
  }
  xmlNodePtr f = new_a(ppr, "buFont");
  set_str(f, "typeface", pa->bu_font ? pa->bu_font : pa->bullet == SL_BULLET_NUM ? "+mj-lt" : "Arial");
  insert_after_any(ppr, f, after);
}

static void patch_spacing(xmlNodePtr ppr, const SlPara *pa) {
  static const char *const old[] = {"lnSpc", "spcBef", "spcAft", NULL};
  remove_children(ppr, old);
  xmlNodePtr ln = new_a(ppr, "lnSpc"), bef = new_a(ppr, "spcBef"), aft = new_a(ppr, "spcAft");
  if (pa->line_pts > 0) set_int(add_a(ln, "spcPts"), "val", CLAMP(lround(pa->line_pts * 100), 0, 158400));
  else set_int(add_a(ln, "spcPct"), "val", CLAMP(lround((pa->line_pct > 0 ? pa->line_pct : 1) * 100000), 0, 13200000));
  set_int(add_a(bef, "spcPts"), "val", CLAMP(lround(MAX(pa->spc_bef, 0) * 100), 0, 158400));
  set_int(add_a(aft, "spcPts"), "val", CLAMP(lround(MAX(pa->spc_aft, 0) * 100), 0, 158400));
  if (ppr->children) xmlAddPrevSibling(ppr->children, ln);
  else xmlAddChild(ppr, ln);
  xmlAddNextSibling(ln, bef);
  xmlAddNextSibling(bef, aft);
}

static xmlNodePtr make_txbody(xmlNodePtr ctx, const SlText *t, xmlNodePtr orig, gboolean in_p) {
  xmlNodePtr tx = in_p ? new_p(ctx, "txBody") : new_a(ctx, "txBody");
  xmlAddChild(ctx, tx);
  xmlNodePtr bp = orig ? od_xml_child(orig, "bodyPr") : NULL;
  xmlNodePtr ls = orig ? od_xml_child(orig, "lstStyle") : NULL;
  bp = bp ? xmlDocCopyNode(bp, ctx->doc, 1) : parse_fragment(tx, t->bodypr_xml);
  ls = ls ? xmlDocCopyNode(ls, ctx->doc, 1) : parse_fragment(tx, t->lststyle_xml);
  if (!bp) {
    bp = new_a(tx, "bodyPr");
    set_str(bp, "wrap", t->wrap ? "square" : "none");
    set_str(bp, "rtlCol", "0");
    if (t->anchor != SL_ANCHOR_TOP) set_str(bp, "anchor", anchor_value(t->anchor));
    if (t->autofit == SL_AUTOFIT_RESIZE) add_a(bp, "spAutoFit");
  }
  if (t->anchor_dirty && in_p) set_str(bp, "anchor", anchor_value(t->anchor));
  if (t->fit_dirty && t->autofit == SL_AUTOFIT_SHRINK) {
    static const char *const fit[] = {"noAutofit", "normAutofit", "spAutoFit", NULL}, *const warp[] = {"prstTxWarp", NULL};
    remove_children(bp, fit);
    xmlNodePtr n = new_a(bp, "normAutofit");
    if (t->font_scale > 0 && t->font_scale < 1) set_int(n, "fontScale", lround(t->font_scale * 1000) * 100);
    if (t->spc_reduction > 0) set_int(n, "lnSpcReduction", lround(t->spc_reduction * 1000) * 100);
    insert_after_any(bp, n, warp);
  }
  if (!ls) ls = new_a(tx, "lstStyle");
  xmlAddChild(tx, bp);
  xmlAddChild(tx, ls);
  for (int i = 0; i < t->n_paras; i++) {
    const SlPara *pa = &t->paras[i];
    xmlNodePtr p = add_a(tx, "p");
    xmlNodePtr ppr = parse_fragment(tx, pa->ppr_xml);
    if (!ppr && (pa->align_dirty || pa->level || pa->bullet_dirty || pa->spacing_dirty)) ppr = new_a(tx, "pPr");
    if (ppr) {
      if (pa->align_dirty) set_str(ppr, "algn", algn_value(pa->align));
      if (pa->spacing_dirty) patch_spacing(ppr, pa);
      if (pa->level_dirty) {
        unset(ppr, "marL");
        unset(ppr, "indent");
        unset(ppr, "lvl");
      }
      if (pa->level && (!pa->ppr_xml || pa->level_dirty)) set_int(ppr, "lvl", pa->level);
      if (pa->bullet_dirty) patch_bullet(ppr, pa);
      xmlAddChild(p, ppr);
    }
    const SlRun *tpl = NULL;
    for (int k = 0; k < pa->n_runs; k++) {
      const SlRun *r = &pa->runs[k];
      tpl = r;
      if (r->kind == SL_RUN_BREAK) {
        xmlNodePtr br = add_a(p, "br");
        xmlAddChild(br, make_rpr(br, r->rpr_xml, "rPr", r));
        continue;
      }
      if (!r->text || !*r->text) continue;
      gboolean fld = r->kind == SL_RUN_FIELD || r->kind == SL_RUN_FIELD_SLIDENUM;
      xmlNodePtr rn = add_a(p, fld ? "fld" : "r");
      if (fld) {
        char *uuid = g_uuid_string_random(), *up = g_ascii_strup(uuid, -1), *id = g_strdup_printf("{%s}", up);
        set_str(rn, "id", id);
        set_str(rn, "type", r->fld ? r->fld : r->kind == SL_RUN_FIELD_SLIDENUM ? "slidenum" : "datetime1");
        g_free(uuid); g_free(up); g_free(id);
      }
      xmlAddChild(rn, make_rpr(rn, r->rpr_xml, "rPr", r));
      xmlNodePtr tn = add_a(rn, "t");
      xmlNodeAddContent(tn, (const xmlChar *)r->text);
    }
    xmlNodePtr end = parse_fragment(p, pa->endrpr_xml);
    if (end) {
      if (tpl) rpr_apply(end, tpl);
      xmlAddChild(p, end);
    } else if (tpl && (tpl->dirty || (tpl->rpr_xml && pa->n_runs == 1 && tpl->text && !*tpl->text))) {
      xmlNodePtr e = make_rpr(p, tpl->rpr_xml, "endParaRPr", tpl);
      xmlAddChild(p, e);
    }
  }
  if (!t->n_paras) add_a(tx, "p");
  xmlUnlinkNode(tx);
  return tx;
}

static gboolean emu_differs(xmlNodePtr n, const char *name, double pt) {
  char *v = od_xml_attr(n, name);
  gboolean other = !v || fabs(g_ascii_strtod(v, NULL) / SL_EMU_PER_PT - pt) > .01;
  g_free(v);
  return other;
}

static void patch_xfrm_node(xmlNodePtr x, const SlShape *sh) {
  xmlNodePtr off = od_xml_child(x, "off"), ext = od_xml_child(x, "ext");
  if (!off) {
    off = new_a(x, "off");
    if (x->children) xmlAddPrevSibling(x->children, off);
    else xmlAddChild(x, off);
  }
  if (!ext) {
    ext = new_a(x, "ext");
    xmlAddNextSibling(off, ext);
  }
  set_int(off, "x", emu(sh->x));
  set_int(off, "y", emu(sh->y));
  set_int(ext, "cx", emu(MAX(sh->w, 0)));
  set_int(ext, "cy", emu(MAX(sh->h, 0)));
  xmlNodePtr co = sh->kind == SL_SHAPE_GROUP && !sh->locked && sh->ch_w > 0 && sh->ch_h > 0 ? od_xml_child(x, "chOff") : NULL, ce = co ? od_xml_child(x, "chExt") : NULL;
  if (ce && (emu_differs(co, "x", sh->ch_x) || emu_differs(co, "y", sh->ch_y) || emu_differs(ce, "cx", sh->ch_w) || emu_differs(ce, "cy", sh->ch_h))) {
    set_int(co, "x", emu(sh->ch_x));
    set_int(co, "y", emu(sh->ch_y));
    set_int(ce, "cx", emu(sh->ch_w));
    set_int(ce, "cy", emu(sh->ch_h));
  }
  double rot = 0;
  char *old = od_xml_attr(x, "rot");
  if (old) rot = g_ascii_strtod(old, NULL) / 60000;
  g_free(old);
  if (fabs(rot - sh->rot) > 0.01 && fabs(fabs(rot - sh->rot) - 360) > 0.01) { if (fabs(sh->rot) > 0.01) set_int(x, "rot", lround(sh->rot * 60000)); else unset(x, "rot"); }
  if (sh->flip_h) set_str(x, "flipH", "1"); else unset(x, "flipH");
  if (sh->flip_v) set_str(x, "flipV", "1"); else unset(x, "flipV");
}

static void patch_xfrm(xmlNodePtr el, const SlShape *sh) {
  const char *n = (const char *)el->name;
  if (!strcmp(n, "AlternateContent")) {
    OD_XML_FOREACH(branch, el) OD_XML_FOREACH(c, branch) patch_xfrm(c, sh);
    return;
  }
  if (!strcmp(n, "graphicFrame")) {
    xmlNodePtr x = od_xml_child(el, "xfrm");
    if (!x) {
      x = new_p(el, "xfrm");
      static const char *const after[] = {"nvGraphicFramePr", NULL};
      insert_after_any(el, x, after);
    }
    patch_xfrm_node(x, sh);
    return;
  }
  xmlNodePtr pr = od_xml_child(el, !strcmp(n, "grpSp") ? "grpSpPr" : "spPr");
  if (!pr) return;
  xmlNodePtr x = od_xml_child(pr, "xfrm");
  if (!x) {
    x = new_a(pr, "xfrm");
    if (pr->children) xmlAddPrevSibling(pr->children, x);
    else xmlAddChild(pr, x);
  }
  patch_xfrm_node(x, sh);
}

static void patch_fill(xmlNodePtr el, const SlShape *sh) {
  xmlNodePtr pr = od_xml_child(el, "spPr");
  if (!pr) return;
  remove_children(pr, fill_names);
  xmlUnsetProp(el, BAD_CAST "useBgFill");
  static const char *const after[] = {"xfrm", "custGeom", "prstGeom", NULL};
  insert_after_any(pr, fill_node(pr, &sh->fill), after);
}

static void set_dash(xmlNodePtr ln, int dash) {
  static const char *const old[] = {"prstDash", "custDash", NULL}, *const after[] = {"noFill", "solidFill", "gradFill", "pattFill", NULL};
  static const char *const names[] = {"solid", "dash", "sysDot", "dashDot", "lgDash"};
  xmlNodePtr was = od_xml_child(ln, "prstDash");
  if (!dash && !was && !od_xml_child(ln, "custDash")) return;
  char *v = was ? od_xml_attr(was, "val") : NULL;
  if (v) {
    int now = !strcmp(v, "solid") ? 0 : !strcmp(v, "dot") || !strcmp(v, "sysDot") ? 2 : strstr(v, "DashDot") || strstr(v, "dashDot") ? 3 : strstr(v, "lgDash") ? 4 : 1;
    g_free(v);
    if (now == dash) return;
  }
  remove_children(ln, old);
  xmlNodePtr d = new_a(ln, "prstDash");
  set_str(d, "val", names[CLAMP(dash, 0, 4)]);
  insert_after_any(ln, d, after);
}

static void set_ends(xmlNodePtr ln, const SlLine *l) {
  static const char *const names[] = {"none", "triangle", "arrow", "stealth", "oval", "diamond"}, *const sizes[] = {"sm", "med", "lg"};
  for (int i = 0; i < 2; i++) {
    const char *name = i ? "tailEnd" : "headEnd";
    SlArrow a = i ? l->tail : l->head;
    int size = CLAMP(i ? l->tail_size : l->head_size, 0, 2);
    xmlNodePtr e = od_xml_child(ln, name);
    char *t = e ? od_xml_attr(e, "type") : NULL;
    gboolean same = !strcmp(t ? t : "none", names[CLAMP((int)a, 0, 5)]);
    g_free(t);
    if (same) continue;
    const char *const old[] = {name, NULL};
    remove_children(ln, old);
    e = new_a(ln, name);
    set_str(e, "type", names[CLAMP((int)a, 0, 5)]);
    if (a) { set_str(e, "w", sizes[size]); set_str(e, "len", sizes[size]); }
    static const char *const after[2][12] = {
      {"noFill", "solidFill", "gradFill", "pattFill", "prstDash", "custDash", "round", "bevel", "miter", NULL},
      {"noFill", "solidFill", "gradFill", "pattFill", "prstDash", "custDash", "round", "bevel", "miter", "headEnd", NULL}};
    insert_after_any(ln, e, after[i]);
  }
}

static void patch_line(xmlNodePtr el, const SlShape *sh) {
  xmlNodePtr pr = od_xml_child(el, "spPr");
  if (!pr) return;
  xmlNodePtr ln = od_xml_child(pr, "ln");
  if (!ln) {
    ln = new_a(pr, "ln");
    static const char *const after[] = {"xfrm", "custGeom", "prstGeom", "noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill", NULL};
    insert_after_any(pr, ln, after);
  }
  if (sh->line.width > 0) set_int(ln, "w", emu(sh->line.width));
  remove_children(ln, fill_names);
  xmlNodePtr f = fill_node(ln, &sh->line.fill);
  if (ln->children) xmlAddPrevSibling(ln->children, f);
  else xmlAddChild(ln, f);
  set_dash(ln, sh->line.dash);
  if (sh->is_line) set_ends(ln, &sh->line);
}

static xmlNodePtr nv_node(xmlNodePtr el) {
  OD_XML_FOREACH(c, el) if (g_str_has_prefix((const char *)c->name, "nv") && g_str_has_suffix((const char *)c->name, "Pr")) return c;
  return NULL;
}

static xmlNodePtr shadow_node(xmlNodePtr ctx, const SlShadow *s) {
  xmlNodePtr n = new_a(ctx, "outerShdw");
  set_int(n, "blurRad", emu(s->blur));
  set_int(n, "dist", emu(s->dist));
  set_int(n, "dir", lround(fmod(s->dir + 360, 360) * 60000));
  if (s->sx > 0 && fabs(s->sx - 1) > .001) set_int(n, "sx", lround(s->sx * 100000));
  if (s->sy > 0 && fabs(s->sy - 1) > .001) set_int(n, "sy", lround(s->sy * 100000));
  set_str(n, "algn", "ctr");
  set_str(n, "rotWithShape", s->turns ? "1" : "0");
  xmlNodePtr f = solid_fill(n, s->color), c = f->children;
  xmlUnlinkNode(c);
  xmlAddChild(n, c);
  xmlFreeNode(f);
  return n;
}

static void patch_shadow(xmlNodePtr el, const SlShape *sh) {
  xmlNodePtr pr = od_xml_child(el, "spPr"), list = od_xml_child(pr, "effectLst");
  if (!pr) return;
  static const char *const dag[] = {"effectDag", NULL}, *const shdw[] = {"outerShdw", NULL};
  remove_children(pr, dag);
  if (!list) {
    static const char *const after[] = {"xfrm", "custGeom", "prstGeom", "noFill", "solidFill", "gradFill", "blipFill", "pattFill", "grpFill", "ln", NULL};
    list = new_a(pr, "effectLst");
    insert_after_any(pr, list, after);
  }
  remove_children(list, shdw);
  if (!sh->shadow.on) return;
  static const char *const after[] = {"blur", "fillOverlay", "glow", "innerShdw", NULL};
  insert_after_any(list, shadow_node(list, &sh->shadow), after);
}

static void add_gd(xmlNodePtr list, const char *name, double v) {
  xmlNodePtr gd = add_a(list, "gd");
  char *f = g_strdup_printf("val %ld", lround(v));
  set_str(gd, "name", name);
  set_str(gd, "fmla", f);
  g_free(f);
}

static void fill_geom(xmlNodePtr g, const SlShape *sh) {
  set_str(g, "prst", sh->prst ? sh->prst : "rect");
  xmlNodePtr av = add_a(g, "avLst");
  gboolean one = sh->prst && sl_geom_one_adj(sh->prst);
  for (int i = 0; i < 8; i++) {
    if (isnan(sh->adj[i]) || (one && i)) continue;
    char name[8];
    if (one) strcpy(name, "adj"); else g_snprintf(name, sizeof name, "adj%d", i + 1);
    add_gd(av, name, sh->adj[i]);
  }
}

static void cust_geom(xmlNodePtr g, const SlShape *sh) {
  double w = MAX(sh->w, 0.01), h = MAX(sh->h, 0.01), text[4];
  SlGeom *geom = sl_geom_eval(sh, w, h, text);
  xmlNodePtr av = add_a(g, "avLst");
  char name[64];
  if (!sh->geom_src) {
    g_snprintf(name, sizeof name, "odPrst_%s", sh->prst ? sh->prst : "rect");
    add_gd(av, name, 0);
  }
  for (int i = 0; i < 8; i++) if (!isnan(sh->adj[i])) { g_snprintf(name, sizeof name, "odAdj%d", i + 1); add_gd(av, name, sh->adj[i]); }
  for (int i = 0; i < SL_CORNERS_MAX; i++) if (sh->corner[i] > 0) { g_snprintf(name, sizeof name, "odR%d", i); add_gd(av, name, sh->corner[i] * SL_EMU_PER_PT); }
  add_a(g, "gdLst");
  add_a(g, "ahLst");
  add_a(g, "cxnLst");
  xmlNodePtr r = add_a(g, "rect");
  const char *const side[] = {"l", "t", "r", "b"};
  for (int i = 0; i < 4; i++) set_int(r, side[i], lround(text[i] * SL_EMU_PER_PT));
  xmlNodePtr pl = add_a(g, "pathLst");
  for (int i = 0; geom && i < geom->n_paths; i++) {
    const SlPath *p = &geom->paths[i];
    double sx = (p->w > 0 ? w / p->w : 1) * SL_EMU_PER_PT, sy = (p->h > 0 ? h / p->h : 1) * SL_EMU_PER_PT;
    xmlNodePtr x = add_a(pl, "path");
    set_int(x, "w", lround(w * SL_EMU_PER_PT));
    set_int(x, "h", lround(h * SL_EMU_PER_PT));
    if (!p->fill) set_str(x, "fill", "none");
    else if (p->shade) set_str(x, "fill", p->shade > 20 ? "lighten" : p->shade > 0 ? "lightenLess" : p->shade < -20 ? "darken" : "darkenLess");
    if (!p->stroke) set_str(x, "stroke", "0");
    for (int k = 0; k < p->n_cmds; k++) {
      const SlPathCmd *c = &p->cmds[k];
      static const char *const ops[] = {"moveTo", "lnTo", "cubicBezTo", "quadBezTo", "arcTo", "close"};
      xmlNodePtr o = add_a(x, ops[c->op]);
      if (c->op == SL_PATH_ARC) {
        set_int(o, "wR", lround(c->p[0] * sx));
        set_int(o, "hR", lround(c->p[1] * sy));
        set_int(o, "stAng", lround(c->p[2] * 60000));
        set_int(o, "swAng", lround(c->p[3] * 60000));
        continue;
      }
      int n = c->op == SL_PATH_CUBIC ? 3 : c->op == SL_PATH_QUAD ? 2 : c->op == SL_PATH_CLOSE ? 0 : 1;
      for (int j = 0; j < n; j++) {
        xmlNodePtr pt = add_a(o, "pt");
        set_int(pt, "x", lround(c->p[j * 2] * sx));
        set_int(pt, "y", lround(c->p[j * 2 + 1] * sy));
      }
    }
  }
  sl_geom_free(geom);
}

static void geom_out(xmlNodePtr pr, const SlShape *sh) {
  static const char *const old[] = {"custGeom", "prstGeom", NULL}, *const after[] = {"xfrm", NULL};
  remove_children(pr, old);
  gboolean cust = sl_corners_own(sh) || sh->geom_src;
  xmlNodePtr g = new_a(pr, cust ? "custGeom" : "prstGeom");
  insert_after_any(pr, g, after);
  if (cust) cust_geom(g, sh); else fill_geom(g, sh);
}

static void patch_geom(xmlNodePtr el, const SlShape *sh) {
  xmlNodePtr pr = od_xml_child(el, "spPr");
  if (pr) geom_out(pr, sh);
}

static void patch_blip(xmlNodePtr bf, xmlNodePtr blip, const SlShape *sh) {
  static const char *const crop[] = {"srcRect", NULL}, *const alpha[] = {"alphaModFix", NULL}, *const after[] = {"blip", NULL};
  remove_children(bf, crop);
  remove_children(blip, alpha);
  if (fabs(sh->crop_l) + fabs(sh->crop_t) + fabs(sh->crop_r) + fabs(sh->crop_b) > 1e-5) {
    xmlNodePtr r = new_a(bf, "srcRect");
    const struct { const char *n; float v; } side[] = {{"l", sh->crop_l}, {"t", sh->crop_t}, {"r", sh->crop_r}, {"b", sh->crop_b}};
    for (int i = 0; i < 4; i++) if (fabs(side[i].v) > 1e-5) set_int(r, side[i].n, lround(side[i].v * 100000));
    insert_after_any(bf, r, after);
  }
  if (sh->image_alpha < .999f) {
    xmlNodePtr a = new_a(blip, "alphaModFix");
    set_int(a, "amt", lround(CLAMP(sh->image_alpha, 0, 1) * 100000));
    if (blip->children) xmlAddPrevSibling(blip->children, a);
    else xmlAddChild(blip, a);
  }
}

static char *rels_add(Rels *r, const char *owner, const char *type, const char *target_part);

static char *fallback_part(const char *image) { return g_str_has_suffix(image, ".svg") ? g_strconcat(image, ".png", NULL) : NULL; }

static void embed_picture(xmlNodePtr blip, const char *image, Rels *rels, const char *part) {
  char *png = fallback_part(image), *id = rels_add(rels, part, "image", png ? png : image);
  xmlSetNsProp(blip, ns_for(blip, NS_R, "r"), BAD_CAST "embed", BAD_CAST id);
  g_free(id);
  if (!png) return;
  g_free(png);
  id = rels_add(rels, part, "image", image);
  xmlNodePtr ext = add_a(add_a(blip, "extLst"), "ext"), svg = xmlNewChild(ext, NULL, BAD_CAST "svgBlip", NULL);
  set_str(ext, "uri", "{96DAC541-7B7A-43D3-8B79-37D633B846F1}");
  xmlSetNs(svg, xmlNewNs(svg, BAD_CAST "http://schemas.microsoft.com/office/drawing/2016/SVG/main", BAD_CAST "asvg"));
  xmlSetNsProp(svg, ns_for(svg, NS_R, "r"), BAD_CAST "embed", BAD_CAST id);
  g_free(id);
}

static void keep_orig(xmlNodePtr blip, const SlShape *sh, Rels *rels, const char *part) {
  if (!sh->image_orig) return;
  char *id = rels_add(rels, part, "image", sh->image_orig);
  xmlNodePtr lst = od_xml_child(blip, "extLst");
  if (!lst) lst = add_a(blip, "extLst");
  xmlNodePtr ext = add_a(lst, "ext"), o = xmlNewChild(ext, NULL, BAD_CAST "orig", NULL);
  set_str(ext, "uri", "{6F1C2B9E-3D4A-4C57-9E21-0D0C5D0C5A01}");
  xmlSetNs(o, xmlNewNs(o, BAD_CAST "urn:docs:picture-before-cutout", BAD_CAST "od"));
  xmlSetNsProp(o, ns_for(o, NS_R, "r"), BAD_CAST "embed", BAD_CAST id);
  g_free(id);
}

static cairo_status_t png_part(void *a, const unsigned char *d, unsigned n) { g_byte_array_append(a, d, n); return CAIRO_STATUS_SUCCESS; }

static GBytes *svg_to_png(GBytes *b) {
  RsvgHandle *h = rsvg_handle_new_from_data(g_bytes_get_data(b, NULL), g_bytes_get_size(b), NULL);
  if (!h) return NULL;
  double w = 0, hh = 0;
  if (!rsvg_handle_get_intrinsic_size_in_pixels(h, &w, &hh) || w <= 0 || hh <= 0) {
    gboolean a, c, v;
    RsvgLength lw, lh;
    RsvgRectangle box = {0, 0, 1, 1};
    rsvg_handle_get_intrinsic_dimensions(h, &a, &lw, &c, &lh, &v, &box);
    w = v && box.width > 0 ? box.width : 1;
    hh = v && box.height > 0 ? box.height : 1;
  }
  double k = 1024 / MAX(w, hh);
  cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(1, (int)round(w * k)), MAX(1, (int)round(hh * k)));
  cairo_t *cr = cairo_create(s);
  RsvgRectangle vp = {0, 0, cairo_image_surface_get_width(s), cairo_image_surface_get_height(s)};
  rsvg_handle_render_document(h, cr, &vp, NULL);
  cairo_destroy(cr);
  g_object_unref(h);
  GByteArray *a = g_byte_array_new();
  cairo_surface_write_to_png_stream(s, png_part, a);
  cairo_surface_destroy(s);
  return g_byte_array_free_to_bytes(a);
}

static void patch_picture(xmlNodePtr el, const SlShape *sh, Rels *rels, const char *part) {
  xmlNodePtr bf = od_xml_child(el, "blipFill"), blip = od_xml_child(bf, "blip");
  if (!blip) return;
  if ((sh->dirty & SL_DIRTY_IMAGE) && sh->image) {
    static const char *const ext[] = {"extLst", NULL};
    remove_children(blip, ext);
    xmlNsPtr r = ns_for(blip, NS_R, "r");
    xmlUnsetNsProp(blip, r, BAD_CAST "link");
    embed_picture(blip, sh->image, rels, part);
    keep_orig(blip, sh, rels, part);
  }
  patch_blip(bf, blip, sh);
}

static void patch_lock(xmlNodePtr el, gboolean on) {
  if (od_xml_is(el, "AlternateContent")) {
    OD_XML_FOREACH(branch, el) OD_XML_FOREACH(c, branch) patch_lock(c, on);
    return;
  }
  static const char *const kinds[][2] = {{"cNvSpPr", "spLocks"}, {"cNvPicPr", "picLocks"}, {"cNvCxnSpPr", "cxnSpLocks"}, {"cNvGrpSpPr", "grpSpLocks"},
                                         {"cNvGraphicFramePr", "graphicFrameLocks"}};
  for (guint i = 0; i < G_N_ELEMENTS(kinds); i++) {
    xmlNodePtr c = od_xml_child(nv_node(el), kinds[i][0]), l = od_xml_child(c, kinds[i][1]);
    if (!c || (!l && !on)) continue;
    if (!l) {
      l = new_a(c, kinds[i][1]);
      if (c->children) xmlAddPrevSibling(c->children, l);
      else xmlAddChild(c, l);
    }
    static const char *const what[] = {"noMove", "noResize", "noRot"};
    for (int k = 0; k < (i == 4 ? 2 : 3); k++) if (on) set_str(l, what[k], "1"); else unset(l, what[k]);
  }
}

static void strip_ph(xmlNodePtr el, const SlShape *sh) {
  xmlNodePtr x = od_xml_child(od_xml_child(nv_node(el), "nvPr"), "ph");
  if (!x) return;
  xmlUnlinkNode(x);
  xmlFreeNode(x);
  xmlNodePtr pr = od_xml_child(el, "spPr");
  if (!pr || od_xml_child(pr, "prstGeom") || od_xml_child(pr, "custGeom")) return;
  xmlNodePtr g = new_a(pr, "prstGeom");
  static const char *const after[] = {"xfrm", NULL};
  insert_after_any(pr, g, after);
  fill_geom(g, sh);
}

static void patch_text(xmlNodePtr el, const SlShape *sh) {
  if (!sh->text || strcmp((const char *)el->name, "sp")) return;
  xmlNodePtr old = od_xml_child(el, "txBody");
  xmlNodePtr tx = make_txbody(el, sh->text, old, TRUE);
  if (old) {
    xmlReplaceNode(old, tx);
    xmlFreeNode(old);
  } else {
    static const char *const after[] = {"nvSpPr", "spPr", "style", NULL};
    insert_after_any(el, tx, after);
  }
}

static gboolean span_origin(const SlTable *t, int r, int c, int *r0, int *c0) {
  for (int i = r; i >= 0; i--)
    for (int k = c; k >= 0; k--) {
      const SlCell *o = &t->cells[i * t->cols + k];
      if (!o->merged && i + o->row_span > r && k + o->grid_span > c) { *r0 = i; *c0 = k; return TRUE; }
    }
  return FALSE;
}

static void set_len(xmlNodePtr n, const char *name, double pt) {
  char *old = od_xml_attr(n, name);
  gint64 v = emu(pt);
  if (!old || ABS(g_ascii_strtoll(old, NULL, 10) - v) > 8) set_int(n, name, v);
  g_free(old);
}

static void patch_cell(xmlNodePtr tc, const SlTable *t, int r, int c) {
  const SlCell *cell = &t->cells[r * t->cols + c];
  int r0, c0;
  if (!cell->merged) {
    if (cell->grid_span > 1) set_int(tc, "gridSpan", cell->grid_span); else unset(tc, "gridSpan");
    if (cell->row_span > 1) set_int(tc, "rowSpan", cell->row_span); else unset(tc, "rowSpan");
    unset(tc, "hMerge");
    unset(tc, "vMerge");
  } else if (span_origin(t, r, c, &r0, &c0)) {
    const SlCell *o = &t->cells[r0 * t->cols + c0];
    if (r0 == r && o->row_span > 1) set_int(tc, "rowSpan", o->row_span); else unset(tc, "rowSpan");
    if (c0 == c && o->grid_span > 1) set_int(tc, "gridSpan", o->grid_span); else unset(tc, "gridSpan");
    if (c0 < c) set_str(tc, "hMerge", "1"); else unset(tc, "hMerge");
    if (r0 < r) set_str(tc, "vMerge", "1"); else unset(tc, "vMerge");
  }
  if ((cell->dirty & SL_DIRTY_TEXT) && cell->text) {
    xmlNodePtr old = od_xml_child(tc, "txBody"), tx = make_txbody(tc, cell->text, old, FALSE);
    if (old) {
      xmlReplaceNode(old, tx);
      xmlFreeNode(old);
    } else if (tc->children) xmlAddPrevSibling(tc->children, tx);
    else xmlAddChild(tc, tx);
  }
  gboolean anchor = cell->text && cell->text->anchor_dirty;
  if (!(cell->dirty & SL_DIRTY_FILL) && !anchor) return;
  xmlNodePtr pr = od_xml_child(tc, "tcPr");
  if (!pr) {
    pr = new_a(tc, "tcPr");
    static const char *const after[] = {"txBody", NULL};
    insert_after_any(tc, pr, after);
  }
  if (anchor) set_str(pr, "anchor", anchor_value(cell->text->anchor));
  if (cell->dirty & SL_DIRTY_FILL) {
    remove_children(pr, fill_names);
    static const char *const after[] = {"lnL", "lnR", "lnT", "lnB", "lnTlToBr", "lnBlToTr", "cell3D", NULL};
    insert_after_any(pr, fill_node(pr, &cell->fill), after);
  }
}

static void patch_table(xmlNodePtr el, const SlShape *sh) {
  const SlTable *t = sh->table;
  xmlNodePtr tbl = od_xml_find(el, "tbl"), grid = od_xml_child(tbl, "tblGrid");
  if (!t || !grid) return;
  static const char *const ext[] = {"extLst", NULL}, *const tcs[] = {"tc", NULL};
  GPtrArray *cols = g_ptr_array_new(), *rows = g_ptr_array_new();
  OD_XML_FOREACH(c, grid) if (od_xml_is(c, "gridCol")) g_ptr_array_add(cols, c);
  OD_XML_FOREACH(c, tbl) if (od_xml_is(c, "tr")) g_ptr_array_add(rows, c);
  xmlNodePtr last = grid->last;
  while (last && (last->type != XML_ELEMENT_NODE || !od_xml_is(last, "gridCol"))) last = last->prev;
  for (int c = 0; c < t->cols && last; c++) {
    if (t->col_src[c] >= (int)cols->len) continue;
    xmlNodePtr g = xmlDocCopyNode(cols->pdata[t->col_src[c]], el->doc, 1);
    if (t->col_new[c]) remove_children(g, ext);
    set_len(g, "w", t->col_w[c]);
    last = xmlAddNextSibling(last, g);
  }
  xmlNodePtr at = rows->len ? rows->pdata[rows->len - 1] : NULL;
  for (int r = 0; r < t->rows && at; r++) {
    if (t->row_src[r] >= (int)rows->len) continue;
    xmlNodePtr src = rows->pdata[t->row_src[r]], tr = xmlDocCopyNode(src, el->doc, 1);
    if (t->row_new[r]) remove_children(tr, ext);
    remove_children(tr, tcs);
    set_len(tr, "h", t->row_h[r]);
    at = xmlAddNextSibling(at, tr);
    GPtrArray *cells = g_ptr_array_new();
    OD_XML_FOREACH(c, src) if (od_xml_is(c, "tc")) g_ptr_array_add(cells, c);
    xmlNodePtr prev = NULL;
    for (int c = 0; c < t->cols; c++) {
      xmlNodePtr tc = t->col_src[c] < (int)cells->len ? xmlDocCopyNode(cells->pdata[t->col_src[c]], el->doc, 1) : new_a(tr, "tc");
      if (prev) xmlAddNextSibling(prev, tc);
      else if (tr->children) xmlAddPrevSibling(tr->children, tc);
      else xmlAddChild(tr, tc);
      prev = tc;
      patch_cell(tc, t, r, c);
    }
    g_ptr_array_unref(cells);
  }
  for (guint i = 0; i < cols->len; i++) { xmlUnlinkNode(cols->pdata[i]); xmlFreeNode(cols->pdata[i]); }
  for (guint i = 0; i < rows->len; i++) { xmlUnlinkNode(rows->pdata[i]); xmlFreeNode(rows->pdata[i]); }
  g_ptr_array_unref(cols);
  g_ptr_array_unref(rows);
}

static void set_id(xmlNodePtr el, int id) {
  xmlNodePtr c = od_xml_find(el, "cNvPr");
  if (c && id > 0) set_int(c, "id", id);
}

static void set_ids(xmlNodePtr el, const SlShape *sh) {
  set_id(el, sh->id);
  if (sh->kind != SL_SHAPE_GROUP || sh->locked) return;
  for (int i = 0; i < sh->n_children; i++) {
    int k = 0;
    OD_XML_FOREACH(n, el) if (k++ == sh->children[i]->ordinal) { set_ids(n, sh->children[i]); break; }
  }
}

static void apply_patches(xmlNodePtr el, const SlShape *sh, Rels *rels, const char *part) {
  if (sh->kind == SL_SHAPE_GROUP && !sh->locked)
    for (int i = 0; i < sh->n_children; i++) {
      const SlShape *c = sh->children[i];
      int k = 0;
      OD_XML_FOREACH(n, el) if (k++ == c->ordinal) { apply_patches(n, c, rels, part); break; }
    }
  if (sh->ph == SL_PH_NONE && !sh->locked && sh->kind != SL_SHAPE_GROUP) strip_ph(el, sh);
  if (sh->dirty & SL_DIRTY_XFRM) patch_xfrm(el, sh);
  if (sh->dirty & SL_DIRTY_GEOM) patch_geom(el, sh);
  if (sh->dirty & SL_DIRTY_FILL) patch_fill(el, sh);
  if (sh->dirty & SL_DIRTY_LINE) patch_line(el, sh);
  if (sh->dirty & SL_DIRTY_SHADOW) patch_shadow(el, sh);
  if (sh->dirty & (SL_DIRTY_PICTURE | SL_DIRTY_IMAGE)) patch_picture(el, sh, rels, part);
  if (sh->dirty & SL_DIRTY_LOCK) patch_lock(el, sh->pinned);
  if (sh->dirty & SL_DIRTY_TEXT) patch_text(el, sh);
  if (sh->dirty & SL_DIRTY_TABLE) patch_table(el, sh);
}

static const char *ph_name(SlPhType t) {
  switch (t) {
    case SL_PH_TITLE: return "title";
    case SL_PH_CTR_TITLE: return "ctrTitle";
    case SL_PH_SUBTITLE: return "subTitle";
    case SL_PH_BODY: return "body";
    case SL_PH_DATE: return "dt";
    case SL_PH_FOOTER: return "ftr";
    case SL_PH_SLIDENUM: return "sldNum";
    case SL_PH_PIC: return "pic";
    default: return NULL;
  }
}

static xmlNodePtr make_xfrm(xmlNodePtr ctx, const SlShape *sh) {
  xmlNodePtr x = new_a(ctx, "xfrm");
  if (fabs(sh->rot) > 0.001) set_int(x, "rot", lround(sh->rot * 60000));
  patch_xfrm_node(x, sh);
  return x;
}

static void add_geom(xmlNodePtr pr, const SlShape *sh) {
  if (sl_corners_own(sh) || sh->geom_src) cust_geom(add_a(pr, "custGeom"), sh);
  else fill_geom(add_a(pr, "prstGeom"), sh);
}

static const char *media_type(const char *ext, gboolean video) {
  static const struct { const char *ext, *type; } t[] = {
    {"mp4", "video/mp4"}, {"m4v", "video/mp4"}, {"mov", "video/quicktime"}, {"webm", "video/webm"}, {"mkv", "video/x-matroska"}, {"wmv", "video/x-ms-wmv"},
    {"avi", "video/avi"}, {"mpg", "video/mpeg"}, {"mpeg", "video/mpeg"}, {"mp3", "audio/mpeg"}, {"m4a", "audio/mp4"}, {"aac", "audio/aac"}, {"wav", "audio/wav"},
    {"ogg", "audio/ogg"}, {"oga", "audio/ogg"}, {"opus", "audio/ogg"}, {"flac", "audio/flac"}, {"wma", "audio/x-ms-wma"},
  };
  for (guint i = 0; i < G_N_ELEMENTS(t); i++) if (!strcmp(ext, t[i].ext)) return t[i].type;
  return video ? "video/mp4" : "audio/mpeg";
}

static GBytes *read_fd(int fd) {
  struct stat st;
  if (fstat(fd, &st) || st.st_size <= 0 || st.st_size > (gint64)2 << 30) return NULL;
  char *b = g_try_malloc(st.st_size);
  gint64 n = 0;
  for (gssize k; b && n < st.st_size && (k = pread(fd, b + n, MIN(st.st_size - n, 1 << 24), n)) > 0;) n += k;
  if (!b || !n) { g_free(b); return NULL; }
  return g_bytes_new_take(b, n);
}

static char *rels_add_raw(Rels *r, const char *type, const char *target, const char *mode);

static void link_media(W *w, xmlNodePtr cnvpr, xmlNodePtr nvpr, const SlMedia *m, Rels *rels, const char *part) {
  if (m->fd > 0 && !od_zip_has(w->zip, m->part) && !g_hash_table_contains(w->replace, m->part)) {
    GBytes *b = read_fd(m->fd);
    if (!b) {
      if (!w->failed) g_set_error(w->error, G_IO_ERROR, G_IO_ERROR_FAILED, _("Не удалось прочитать вставленное видео или звук"));
      w->failed = TRUE;
      return;
    }
    g_hash_table_replace(w->replace, g_strdup(m->part), b);
    char *ext = od_ext(m->part);
    ct_default(w, ext, media_type(ext, m->video));
    g_free(ext);
  }
  xmlNodePtr hl = add_a(cnvpr, "hlinkClick");
  xmlSetNsProp(hl, ns_for(hl, NS_R, "r"), (const xmlChar *)"id", (const xmlChar *)"");
  set_str(hl, "action", "ppaction://media");
  char *id = rels_add(rels, part, m->video ? "video" : "audio", m->part), *rel = relative(part, m->part);
  char *id2 = rels_add_raw(rels, "http://schemas.microsoft.com/office/2007/relationships/media", rel, NULL);
  xmlNodePtr f = add_a(nvpr, m->video ? "videoFile" : "audioFile");
  xmlSetNsProp(f, ns_for(f, NS_R, "r"), (const xmlChar *)"link", (const xmlChar *)id);
  xmlNodePtr x = add_p(add_p(nvpr, "extLst"), "ext");
  set_str(x, "uri", "{DAA4B4D4-6D71-4841-9C94-3DE7FCFB9230}");
  xmlNodePtr n = xmlNewChild(x, NULL, (const xmlChar *)"media", NULL);
  xmlSetNs(n, xmlNewNs(n, (const xmlChar *)"http://schemas.microsoft.com/office/powerpoint/2010/main", (const xmlChar *)"p14"));
  xmlSetNsProp(n, ns_for(n, NS_R, "r"), (const xmlChar *)"embed", (const xmlChar *)id2);
  g_free(id);
  g_free(id2);
  g_free(rel);
}

static xmlNodePtr make_shape(W *w, xmlNodePtr tree, const SlShape *sh, Rels *rels, const char *part) {
  gboolean pic = sh->kind == SL_SHAPE_PIC;
  xmlNodePtr el = new_p(tree, pic ? "pic" : sh->is_line ? "cxnSp" : "sp");
  xmlAddChild(tree, el);
  xmlNodePtr nv = add_p(el, pic ? "nvPicPr" : sh->is_line ? "nvCxnSpPr" : "nvSpPr");
  xmlNodePtr c = add_p(nv, "cNvPr");
  set_int(c, "id", sh->id > 0 ? sh->id : 2);
  set_str(c, "name", sh->name ? sh->name : pic ? "Picture" : "Shape");
  xmlNodePtr cnv = add_p(nv, pic ? "cNvPicPr" : sh->is_line ? "cNvCxnSpPr" : "cNvSpPr");
  if (pic) set_str(add_a(cnv, "picLocks"), "noChangeAspect", "1");
  else if (sh->ph != SL_PH_NONE) set_str(add_a(cnv, "spLocks"), "noGrp", "1");
  else if (sh->text && sh->fill.type == SL_FILL_NONE && sh->line.fill.type == SL_FILL_NONE && !sh->is_line)
    set_str(cnv, "txBox", "1");
  xmlNodePtr nvpr = add_p(nv, "nvPr");
  if (pic && sh->media && sh->media->part) link_media(w, c, nvpr, sh->media, rels, part);
  if (sh->ph != SL_PH_NONE) {
    xmlNodePtr ph = add_p(nvpr, "ph");
    const char *t = ph_name(sh->ph);
    if (t) set_str(ph, "type", t);
    if (sh->ph_idx > 0) set_int(ph, "idx", sh->ph_idx);
  }
  if (pic) {
    xmlNodePtr bf = add_p(el, "blipFill");
    xmlNodePtr blip = add_a(bf, "blip");
    embed_picture(blip, sh->image, rels, part);
    keep_orig(blip, sh, rels, part);
    patch_blip(bf, blip, sh);
    add_a(add_a(bf, "stretch"), "fillRect");
  }
  xmlNodePtr pr = add_p(el, "spPr");
  if (sh->ph == SL_PH_NONE || (sh->dirty & SL_DIRTY_XFRM)) {
    xmlAddChild(pr, make_xfrm(pr, sh));
    add_geom(pr, sh);
  }
  if (sh->ph == SL_PH_NONE && !pic) {
    xmlAddChild(pr, fill_node(pr, &sh->fill));
    xmlNodePtr ln = add_a(pr, "ln");
    if (sh->line.fill.type != SL_FILL_NONE && sh->line.width > 0) set_int(ln, "w", emu(sh->line.width));
    xmlAddChild(ln, fill_node(ln, &sh->line.fill));
    if (sh->line.dash) set_dash(ln, sh->line.dash);
    if (sh->is_line) set_ends(ln, &sh->line);
  }
  if (pic && sh->line.fill.type != SL_FILL_NONE) patch_line(el, sh);
  if (sh->shadow.on) patch_shadow(el, sh);
  if (sh->pinned) patch_lock(el, TRUE);
  if (sh->text && !pic && !sh->is_line) xmlAddChild(el, make_txbody(el, sh->text, NULL, TRUE));
  xmlUnlinkNode(el);
  return el;
}

static char *rels_add_raw(Rels *r, const char *type, const char *target, const char *mode) {
  char *id = rels_new_id(r);
  xmlNodePtr root = xmlDocGetRootElement(r->doc), n = xmlNewChild(root, root->ns, (const xmlChar *)"Relationship", NULL);
  set_str(n, "Id", id);
  set_str(n, "Type", type);
  set_str(n, "Target", target);
  if (mode) set_str(n, "TargetMode", mode);
  r->changed = TRUE;
  return id;
}

static char *clone_rel(W *w, Rels *from, const char *id, const char *from_part, Rels *to, const char *to_part, gboolean foreign) {
  xmlNodePtr rel = rels_find(from, id);
  if (!rel) return NULL;
  char *t = od_xml_attr(rel, "Target"), *ty = od_xml_attr(rel, "Type"), *mode = od_xml_attr(rel, "TargetMode"), *out = NULL;
  if (t && ty && mode && !strcmp(mode, "External")) {
    if (foreign) out = rels_add_raw(to, ty, t, mode);
  } else if (t && ty) {
    char *target = sl_part_resolve(from_part, t), *np = owned_rel(ty) ? dup_part(w, target, 0) : NULL;
    if (np && g_str_has_suffix(ty, "/diagramData")) {
      GBytes *b = g_hash_table_lookup(w->replace, np);
      xmlDocPtr d = od_xml_parse(b);
      xmlNodePtr ext = d ? od_xml_find(xmlDocGetRootElement(d), "dataModelExt") : NULL;
      char *rid = od_xml_attr(ext, "relId");
      char *nid = rid ? clone_rel(w, from, rid, from_part, to, to_part, foreign) : NULL;
      if (nid) {
        set_str(ext, "relId", nid);
        put_doc(w, np, d);
      }
      g_free(nid);
      g_free(rid);
      if (d) xmlFreeDoc(d);
    }
    if (!np) bring_part(w, target, 0);
    if (np || foreign) {
      char *rt = relative(to_part, np ? np : target);
      out = np ? rels_add_raw(to, ty, rt, NULL) : NULL;
      if (!out) {
        const char *type = strrchr(ty, '/') ? strrchr(ty, '/') + 1 : ty;
        out = g_str_has_prefix(ty, RT_BASE) ? rels_add(to, to_part, type, target) : rels_add_raw(to, ty, rt, NULL);
      }
      g_free(rt);
    }
    g_free(np);
    g_free(target);
  }
  g_free(t); g_free(ty); g_free(mode);
  return out;
}

static xmlNodePtr at_path(xmlNodePtr n, const char *path) {
  while (n && *path) {
    char *end;
    long k = strtol(path, &end, 10);
    if (end == path || (*end && *end != '/')) return NULL;
    xmlNodePtr hit = NULL;
    OD_XML_FOREACH(c, n) if (k-- == 0) { hit = c; break; }
    n = hit;
    path = *end ? end + 1 : end;
  }
  return n;
}

static xmlNodePtr clone_from(W *w, xmlNodePtr tree, const SlShape *sh, Rels *rels, const char *part, const char *own_src) {
  xmlDocPtr d = g_hash_table_lookup(w->docs, sh->clone_part);
  if (!d) {
    GBytes *b = od_zip_get(w->zip, sh->clone_part);
    if (!b && (b = sl_pres_media(w->pres, sh->clone_part))) g_bytes_ref(b);
    d = od_xml_parse(b);
    if (b) g_bytes_unref(b);
    if (!d) return NULL;
    g_hash_table_insert(w->docs, g_strdup(sh->clone_part), d);
  }
  xmlNodePtr st = od_xml_find(xmlDocGetRootElement(d), "spTree");
  int i = 0;
  xmlNodePtr src = sh->src_path ? at_path(st, sh->src_path) : NULL;
  if (!sh->src_path) OD_XML_FOREACH(c, st) if (i++ == sh->clone_ordinal) { src = c; break; }
  if (!src) return NULL;
  xmlNodePtr el = xmlDocCopyNode(src, tree->doc, 1);
  xmlAddChild(tree, el);
  xmlReconciliateNs(tree->doc, el);
  gboolean foreign = g_strcmp0(sh->clone_part, own_src) != 0;
  Rels *src_rels = rels_load(w, sh->clone_part, NULL);
  GHashTable *ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  GPtrArray *stack = g_ptr_array_new();
  g_ptr_array_add(stack, el);
  while (stack->len) {
    xmlNodePtr n = g_ptr_array_steal_index(stack, stack->len - 1);
    for (xmlAttrPtr a = n->properties; a; a = a->next) {
      if (!a->ns || strcmp((const char *)a->ns->href, NS_R)) continue;
      xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
      if (v && !g_hash_table_contains(ids, v)) {
        char *id = clone_rel(w, src_rels, (const char *)v, sh->clone_part, rels, part, foreign);
        if (id) g_hash_table_insert(ids, g_strdup((const char *)v), id);
      }
      const char *id = v ? g_hash_table_lookup(ids, v) : NULL;
      if (id) xmlSetNsProp(n, a->ns, a->name, (const xmlChar *)id);
      xmlFree(v);
    }
    for (xmlNodePtr c = n->children; c; c = c->next) if (c->type == XML_ELEMENT_NODE) g_ptr_array_add(stack, c);
  }
  g_ptr_array_unref(stack);
  g_hash_table_unref(ids);
  rels_free(src_rels);
  xmlUnlinkNode(el);
  return el;
}

static void bring_part(W *w, const char *part, int depth) {
  GBytes *b = sl_pres_media(w->pres, part);
  if (!b || depth > 6 || od_zip_has(w->zip, part) || g_hash_table_contains(w->replace, part)) return;
  g_hash_table_replace(w->replace, g_strdup(part), g_bytes_ref(b));
  const char *type = g_hash_table_lookup(w->pres->part_types, part);
  if (type) ct_override(w, part, type);
  if (type && w->masters && g_str_has_suffix(type, ".slideMaster+xml")) g_ptr_array_add(w->masters, g_strdup(part));
  char *rp = sl_part_rels(part);
  GBytes *rb = sl_pres_media(w->pres, rp);
  if (rb) {
    g_hash_table_replace(w->replace, g_strdup(rp), g_bytes_ref(rb));
    ct_default(w, "rels", "application/vnd.openxmlformats-package.relationships+xml");
    xmlDocPtr d = od_xml_parse(rb);
    OD_XML_FOREACH(rel, d ? xmlDocGetRootElement(d) : NULL) {
      char *t = od_xml_attr(rel, "Target"), *mode = od_xml_attr(rel, "TargetMode");
      if (t && !mode && *t == '/') bring_part(w, t + 1, depth + 1);
      g_free(t);
      g_free(mode);
    }
    if (d) xmlFreeDoc(d);
  }
  g_free(rp);
}

static char *link_one(W *w, const char *value, Rels *rels, const char *part);

static void link_diagram(W *w, const char *data, Rels *rels, const char *part) {
  GBytes *b = w_part(w, data);
  xmlDocPtr d = od_xml_parse(b);
  xmlNodePtr ext = d ? od_xml_find(xmlDocGetRootElement(d), "dataModelExt") : NULL;
  char *rid = od_xml_attr(ext, "relId"), *id = rid && strchr(rid, '|') ? link_one(w, rid, rels, part) : NULL;
  if (id) {
    set_str(ext, "relId", id);
    put_doc(w, data, d);
  }
  g_free(id);
  g_free(rid);
  if (d) xmlFreeDoc(d);
  if (b) g_bytes_unref(b);
}

static char *link_one(W *w, const char *value, Rels *rels, const char *part) {
  const char *bar = strchr(value, '|');
  char *type = g_strndup(value, bar - value), *target = g_strdup(bar + 1), *id, *full = strchr(type, '/') ? g_strdup(type) : g_strconcat(RT_BASE, type, NULL);
  gsize n = strlen(target);
  if (n && target[n - 1] == '|') target[n - 1] = 0;
  if (g_str_has_prefix(target, "ext:")) id = rels_add_raw(rels, full, target + 4, "External");
  else {
    bring_part(w, target, 0);
    if (owned_rel(full)) {
      if (!w->linked) w->linked = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      if (g_hash_table_contains(w->linked, target)) {
        char *np = dup_part(w, target, 0);
        GBytes *fresh = np && g_str_has_suffix(full, "/diagramData") ? sl_pres_media(w->pres, target) : NULL;
        if (fresh) g_hash_table_replace(w->replace, g_strdup(np), g_bytes_ref(fresh));
        if (np) { g_free(target); target = np; }
      } else g_hash_table_add(w->linked, g_strdup(target));
    }
    if (g_str_has_suffix(full, "/diagramData")) link_diagram(w, target, rels, part);
    char *rt = relative(part, target);
    id = rels_add_raw(rels, full, rt, NULL);
    g_free(rt);
  }
  g_free(type); g_free(target); g_free(full);
  return id;
}

static void link_parts(W *w, xmlNodePtr n, Rels *rels, const char *part, int depth) {
  for (xmlAttrPtr a = n->properties; a; a = a->next) {
    if (!a->ns || strcmp((const char *)a->ns->href, NS_R)) continue;
    xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
    if (v && strchr((char *)v, '|')) {
      char *id = link_one(w, (char *)v, rels, part);
      xmlSetNsProp(n, a->ns, a->name, (const xmlChar *)id);
      g_free(id);
    }
    xmlFree(v);
  }
  if (depth < 200) for (xmlNodePtr c = n->children; c; c = c->next) if (c->type == XML_ELEMENT_NODE) link_parts(w, c, rels, part, depth + 1);
}

static xmlNodePtr from_xml(W *w, xmlNodePtr tree, const SlShape *sh, Rels *rels, const char *part) {
  xmlNodePtr el = parse_fragment(tree, sh->xml);
  if (!el) return NULL;
  xmlAddChild(tree, el);
  link_parts(w, el, rels, part, 0);
  set_ids(el, sh);
  apply_patches(el, sh, rels, part);
  xmlUnlinkNode(el);
  return el;
}

#define TAKEN ((void *)1)
#define NEW_GROUP ((void *)2)

static gboolean new_group(const SlShape *sh) {
  return sh->kind == SL_SHAPE_GROUP && !sh->locked && sh->ordinal < 0 && !sh->clone_part && !sh->xml && !sh->src_path;
}

static void find_sources(xmlNodePtr tree, const SlShape *sh, GHashTable *at) {
  if (sh->ordinal < 0 && sh->src_path && !sh->clone_part) {
    xmlNodePtr n = at_path(tree, sh->src_path);
    if (n) g_hash_table_insert(at, (gpointer)sh, n);
  }
  if (new_group(sh)) for (int i = 0; i < sh->n_children; i++) find_sources(tree, sh->children[i], at);
}

static xmlNodePtr build(W *w, xmlNodePtr tree, const SlShape *sh, Rels *rels, const char *part, const char *src, GHashTable *at) {
  if (new_group(sh)) {
    xmlNodePtr el = new_p(tree, "grpSp");
    el->_private = NEW_GROUP;
    xmlAddChild(tree, el);
    xmlNodePtr nv = add_p(el, "nvGrpSpPr"), c = add_p(nv, "cNvPr");
    set_int(c, "id", sh->id > 0 ? sh->id : 2);
    set_str(c, "name", sh->name ? sh->name : "Group");
    add_p(nv, "cNvGrpSpPr");
    add_p(nv, "nvPr");
    xmlNodePtr pr = add_p(el, "grpSpPr"), x = make_xfrm(pr, sh);
    xmlAddChild(pr, x);
    xmlNodePtr off = add_a(x, "chOff"), ext = add_a(x, "chExt");
    set_int(off, "x", emu(sh->ch_x));
    set_int(off, "y", emu(sh->ch_y));
    set_int(ext, "cx", emu(sh->ch_w));
    set_int(ext, "cy", emu(sh->ch_h));
    if (sh->pinned) patch_lock(el, TRUE);
    for (int i = 0; i < sh->n_children; i++) {
      xmlNodePtr k = build(w, tree, sh->children[i], rels, part, src, at);
      if (!k) continue;
      xmlAddChild(el, k);
      xmlReconciliateNs(tree->doc, k);
    }
    xmlUnlinkNode(el);
    return el;
  }
  xmlNodePtr el = NULL, from = at ? g_hash_table_lookup(at, sh) : NULL;
  if (from) {
    if (from->_private == TAKEN) el = xmlDocCopyNode(from, tree->doc, 1);
    else {
      el = from;
      xmlUnlinkNode(el);
      el->_private = TAKEN;
    }
    xmlAddChild(tree, el);
    xmlReconciliateNs(tree->doc, el);
    set_ids(el, sh);
    apply_patches(el, sh, rels, part);
    xmlUnlinkNode(el);
  } else if (sh->clone_part) {
    el = clone_from(w, tree, sh, rels, part, src);
    if (el) {
      xmlAddChild(tree, el);
      set_ids(el, sh);
      apply_patches(el, sh, rels, part);
      xmlUnlinkNode(el);
    }
  } else if (sh->xml) el = from_xml(w, tree, sh, rels, part);
  else if (!sh->src_path) el = make_shape(w, tree, sh, rels, part);
  if (el && od_xml_child(od_xml_child(el, "spPr"), "grpFill")) patch_fill(el, sh);
  return el;
}

static void collect_ids(xmlNodePtr n, GHashTable *ids, int depth) {
  for (xmlAttrPtr a = n->properties; a; a = a->next)
    if (a->ns && !strcmp((const char *)a->ns->href, NS_R)) {
      xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
      if (v) g_hash_table_add(ids, g_strdup((char *)v));
      xmlFree(v);
    }
  if (depth < 200) for (xmlNodePtr c = n->children; c; c = c->next) if (c->type == XML_ELEMENT_NODE) collect_ids(c, ids, depth + 1);
}

static void collect_spids(xmlNodePtr n, GHashTable *ids, int depth) {
  if (depth > 200) return;
  if (od_xml_is(n, "cNvPr")) {
    char *v = od_xml_attr(n, "id");
    if (v) g_hash_table_add(ids, GINT_TO_POINTER((int)g_ascii_strtoll(v, NULL, 10)));
    g_free(v);
  }
  if (n->_private == NEW_GROUP) {
    collect_spids(nv_node(n), ids, depth + 1);
    return;
  }
  OD_XML_FOREACH(c, n) collect_spids(c, ids, depth + 1);
}

static gboolean diagram_rel(const char *ty) { return ty && (g_str_has_suffix(ty, "/diagramData") || g_str_has_suffix(ty, "/diagramDrawing") || g_str_has_suffix(ty, "/diagramLayout") || g_str_has_suffix(ty, "/diagramQuickStyle") || g_str_has_suffix(ty, "/diagramColors")); }

static gboolean diagrams_in(Rels *rels) {
  gboolean any = FALSE;
  OD_XML_FOREACH(rel, xmlDocGetRootElement(rels->doc)) { char *ty = od_xml_attr(rel, "Type"); any |= diagram_rel(ty); g_free(ty); }
  return any;
}

static void prune_diagrams(W *w, const char *part, char *const *slides, int n) {
  GBytes *sb = w_part(w, part);
  xmlDocPtr doc = sb ? od_xml_parse(sb) : NULL;
  if (sb) g_bytes_unref(sb);
  if (!doc) return;
  xmlNodePtr root = xmlDocGetRootElement(doc);
  Rels *rels = rels_load(w, part, NULL);
  xmlNodePtr rr = xmlDocGetRootElement(rels->doc);
  GHashTable *ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL), *gone = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  collect_ids(root, ids, 0);
  OD_XML_FOREACH(rel, rr) {
    char *ty = od_xml_attr(rel, "Type"), *id = od_xml_attr(rel, "Id"), *t = od_xml_attr(rel, "Target");
    if (ty && id && t && g_str_has_suffix(ty, "/diagramData") && g_hash_table_contains(ids, id)) {
      char *target = sl_part_resolve(part, t);
      GBytes *b = w_part(w, target);
      xmlDocPtr d = b ? od_xml_parse(b) : NULL;
      char *rid = d ? od_xml_attr(od_xml_find(xmlDocGetRootElement(d), "dataModelExt"), "relId") : NULL;
      if (rid) g_hash_table_add(ids, rid);
      if (d) xmlFreeDoc(d);
      if (b) g_bytes_unref(b);
      g_free(target);
    }
    g_free(ty); g_free(id); g_free(t);
  }
  for (xmlNodePtr rel = rr->children, next; rel; rel = next) {
    next = rel->next;
    if (rel->type != XML_ELEMENT_NODE) continue;
    char *ty = od_xml_attr(rel, "Type"), *id = od_xml_attr(rel, "Id"), *t = od_xml_attr(rel, "Target");
    if (diagram_rel(ty) && id && t && !g_hash_table_contains(ids, id)) {
      g_hash_table_add(gone, sl_part_resolve(part, t));
      xmlUnlinkNode(rel);
      xmlFreeNode(rel);
      rels->changed = TRUE;
    }
    g_free(ty); g_free(id); g_free(t);
  }
  for (int i = -1; i < n && g_hash_table_size(gone); i++) {
    const char *s = i >= 0 ? slides[i] : NULL;
    if (i >= 0 && (!s || !strcmp(s, part))) continue;
    char *rp = s ? sl_part_rels(s) : NULL;
    GBytes *b = rp ? w_part(w, rp) : NULL;
    xmlDocPtr d = b ? od_xml_parse(b) : NULL;
    OD_XML_FOREACH(rel, s ? d ? xmlDocGetRootElement(d) : NULL : rr) {
      char *t = od_xml_attr(rel, "Target"), *target = t ? sl_part_resolve(s ? s : part, t) : NULL;
      if (target) g_hash_table_remove(gone, target);
      g_free(t); g_free(target);
    }
    if (d) xmlFreeDoc(d);
    if (b) g_bytes_unref(b);
    g_free(rp);
  }
  GHashTableIter it;
  gpointer k;
  g_hash_table_iter_init(&it, gone);
  while (g_hash_table_iter_next(&it, &k, NULL)) {
    char *rp = sl_part_rels(k);
    ct_remove(w, k);
    g_hash_table_replace(w->replace, g_strdup(k), NULL);
    if (od_zip_has(w->zip, rp)) g_hash_table_replace(w->replace, rp, NULL); else g_free(rp);
  }
  g_hash_table_unref(ids);
  g_hash_table_unref(gone);
  rels_save(w, rels);
  rels_free(rels);
  xmlFreeDoc(doc);
}

static char *rels_target(Rels *r, const char *owner, const char *suffix) {
  char *out = NULL;
  OD_XML_FOREACH(rel, xmlDocGetRootElement(r->doc)) {
    char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target");
    if (!out && ty && t && g_str_has_suffix(ty, suffix)) out = sl_part_resolve(owner, t);
    g_free(ty); g_free(t);
  }
  return out;
}

static xmlDocPtr part_doc(W *w, const char *part) {
  GBytes *b = g_hash_table_lookup(w->replace, part);
  b = b ? g_bytes_ref(b) : od_zip_get(w->zip, part);
  xmlDocPtr d = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  return d;
}

#define XMLNS "xmlns:a=\"" NS_A "\" xmlns:r=\"" NS_R "\" xmlns:p=\"" NS_P "\""
#define TREE_HEAD "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr><p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/>" \
  "<a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>"

static void put_text_part(W *w, const char *part, const char *xml) {
  g_hash_table_replace(w->replace, g_strdup(part), g_bytes_new(xml, strlen(xml)));
  g_hash_table_add(w->taken, g_strdup(part));
}

static const char *notes_master(W *w) {
  if (w->notes_master) return w->notes_master;
  if ((w->notes_master = rels_target(w->prels, w->pres_part, "/notesMaster"))) return w->notes_master;
  char *theme = rels_target(w->prels, w->pres_part, "/theme"), *master = rels_target(w->prels, w->pres_part, "/slideMaster");
  if (!theme && master) {
    Rels *mr = rels_load(w, master, NULL);
    theme = rels_target(mr, master, "/theme");
    rels_free(mr);
  }
  char *nt = theme ? dup_part(w, theme, 0) : NULL;
  g_free(theme);
  g_free(master);
  if (!nt) return NULL;
  ct_override(w, nt, "application/vnd.openxmlformats-officedocument.theme+xml");
  char *part = w->notes_master = free_part(w, "ppt/notesMasters", "notesMaster", "xml");
  put_text_part(w, part,
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<p:notesMaster " XMLNS "><p:cSld><p:bg><p:bgRef idx=\"1001\"><a:schemeClr val=\"bg1\"/></p:bgRef></p:bg>"
    "<p:spTree>" TREE_HEAD
    "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"Slide Image\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr>"
    "<p:nvPr><p:ph type=\"sldImg\" idx=\"2\"/></p:nvPr></p:nvSpPr><p:spPr><a:xfrm><a:off x=\"685800\" y=\"1143000\"/><a:ext cx=\"5486400\" cy=\"3086100\"/></a:xfrm>"
    "<a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom><a:noFill/><a:ln w=\"12700\"><a:solidFill><a:prstClr val=\"black\"/></a:solidFill></a:ln></p:spPr></p:sp>"
    "<p:sp><p:nvSpPr><p:cNvPr id=\"3\" name=\"Notes\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" sz=\"quarter\" idx=\"3\"/></p:nvPr></p:nvSpPr>"
    "<p:spPr><a:xfrm><a:off x=\"685800\" y=\"4400550\"/><a:ext cx=\"5486400\" cy=\"3600450\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></p:spPr>"
    "<p:txBody><a:bodyPr vert=\"horz\" lIns=\"91440\" tIns=\"45720\" rIns=\"91440\" bIns=\"45720\" rtlCol=\"0\"/><a:lstStyle/><a:p><a:pPr lvl=\"0\"/><a:endParaRPr lang=\"en-US\"/></a:p></p:txBody></p:sp>"
    "</p:spTree></p:cSld><p:clrMap bg1=\"lt1\" tx1=\"dk1\" bg2=\"lt2\" tx2=\"dk2\" accent1=\"accent1\" accent2=\"accent2\" accent3=\"accent3\" accent4=\"accent4\""
    " accent5=\"accent5\" accent6=\"accent6\" hlink=\"hlink\" folHlink=\"folHlink\"/><p:notesStyle><a:lvl1pPr marL=\"0\" algn=\"l\" defTabSz=\"914400\" rtl=\"0\" eaLnBrk=\"1\" latinLnBrk=\"0\" hangingPunct=\"1\">"
    "<a:defRPr sz=\"1200\" kern=\"1200\"><a:solidFill><a:schemeClr val=\"tx1\"/></a:solidFill><a:latin typeface=\"+mn-lt\"/><a:ea typeface=\"+mn-ea\"/><a:cs typeface=\"+mn-cs\"/></a:defRPr></a:lvl1pPr></p:notesStyle></p:notesMaster>");
  ct_override(w, part, "application/vnd.openxmlformats-officedocument.presentationml.notesMaster+xml");
  Rels *r = rels_load(w, part, NULL);
  g_free(rels_add(r, part, "theme", nt));
  rels_save(w, r);
  rels_free(r);
  g_free(nt);
  char *rid = rels_add(w->prels, w->pres_part, "notesMaster", part);
  xmlNodePtr root = xmlDocGetRootElement(w->pres_doc), lst = od_xml_child(root, "notesMasterIdLst");
  if (!lst) {
    static const char *const after[] = {"sldMasterIdLst", NULL};
    lst = new_p(root, "notesMasterIdLst");
    insert_after_any(root, lst, after);
  }
  xmlSetNsProp(add_p(lst, "notesMasterId"), ns_for(root, NS_R, "r"), (const xmlChar *)"id", (const xmlChar *)rid);
  g_free(rid);
  return part;
}

static void patch_notes_body(xmlNodePtr tx, const char *notes) {
  GPtrArray *old = g_ptr_array_new(), *ot = g_ptr_array_new_with_free_func(g_free);
  OD_XML_FOREACH(p, tx) if (od_xml_is(p, "p")) { g_ptr_array_add(old, p); g_ptr_array_add(ot, sl_xml_para_text(p)); }
  char **nw = g_strsplit(notes ? notes : "", "\n", -1);
  int n = g_strv_length(nw), m = old->len, a = 0, z = 0;
  if (!n) { g_strfreev(nw); nw = g_new0(char *, 2); nw[0] = g_strdup(""); n = 1; }
  while (a < n && a < m && !strcmp(nw[a], ot->pdata[a])) a++;
  while (z < n - a && z < m - a && !strcmp(nw[n - 1 - z], ot->pdata[m - 1 - z])) z++;
  xmlNodePtr tpl = m ? old->pdata[MIN(a, m - 1)] : NULL, ppr = od_xml_child(tpl, "pPr"), rpr = od_xml_child(od_xml_child(tpl, "r"), "rPr");
  char *ppr_s = sl_xml_node_string(ppr), *rpr_s = sl_xml_node_string(rpr);
  xmlNodePtr at = a ? old->pdata[a - 1] : NULL;
  for (int i = a; i < n - z; i++) {
    xmlNodePtr p = new_a(tx, "p");
    if (at) xmlAddNextSibling(at, p);
    else if (m) xmlAddPrevSibling(old->pdata[0], p);
    else xmlAddChild(tx, p);
    at = p;
    xmlNodePtr pp = parse_fragment(tx, ppr_s);
    if (pp) xmlAddChild(p, pp);
    char **lines = g_strsplit(nw[i], "\v", -1);
    for (int k = 0; lines[k]; k++) {
      if (k) add_a(p, "br");
      if (!*lines[k]) continue;
      xmlNodePtr r = add_a(p, "r"), rp = parse_fragment(tx, rpr_s);
      xmlAddChild(r, rp ? rp : new_a(r, "rPr"));
      xmlNodeAddContent(add_a(r, "t"), (const xmlChar *)lines[k]);
    }
    g_strfreev(lines);
  }
  for (int i = a; i < m - z; i++) { xmlUnlinkNode(old->pdata[i]); xmlFreeNode(old->pdata[i]); }
  g_free(ppr_s);
  g_free(rpr_s);
  g_strfreev(nw);
  g_ptr_array_unref(old);
  g_ptr_array_unref(ot);
}

static xmlNodePtr ph_element(xmlNodePtr tree, const char *type) {
  OD_XML_FOREACH(c, tree) {
    if (!od_xml_is(c, "sp")) continue;
    char *t = od_xml_attr(od_xml_find(od_xml_child(c, "nvSpPr"), "ph"), "type");
    gboolean m = t && !strcmp(t, type);
    g_free(t);
    if (m) return c;
  }
  return NULL;
}

static void write_notes(W *w, const SlSlide *s, const char *part, Rels *rels) {
  char *np = rels_target(rels, part, "/notesSlide");
  xmlDocPtr d = np ? part_doc(w, np) : NULL;
  xmlNodePtr tree = d ? od_xml_find(xmlDocGetRootElement(d), "spTree") : NULL, body = ph_element(tree, "body");
  if (!tree) {
    if (d) xmlFreeDoc(d);
    g_free(np);
    const char *master = s->notes && *s->notes ? notes_master(w) : NULL;
    if (!master) return;
    np = free_part(w, "ppt/notesSlides", "notesSlide", "xml");
    static const char *xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n<p:notes " XMLNS "><p:cSld><p:spTree>" TREE_HEAD
      "<p:sp><p:nvSpPr><p:cNvPr id=\"2\" name=\"Slide Image\"/><p:cNvSpPr><a:spLocks noGrp=\"1\" noRot=\"1\" noChangeAspect=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"sldImg\"/></p:nvPr></p:nvSpPr><p:spPr/></p:sp>"
      "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:notes>";
    d = xmlReadMemory(xml, strlen(xml), NULL, NULL, XML_PARSE_NONET);
    tree = od_xml_find(xmlDocGetRootElement(d), "spTree");
    ct_override(w, np, "application/vnd.openxmlformats-officedocument.presentationml.notesSlide+xml");
    Rels *nr = rels_load(w, np, NULL);
    g_free(rels_add(nr, np, "notesMaster", master));
    g_free(rels_add(nr, np, "slide", part));
    rels_save(w, nr);
    rels_free(nr);
    g_free(rels_add(rels, part, "notesSlide", np));
  }
  if (!body) {
    int idx = 1;
    const char *master = notes_master(w);
    xmlDocPtr md = master ? part_doc(w, master) : NULL;
    if (md) {
      char *v = od_xml_attr(od_xml_find(ph_element(od_xml_find(xmlDocGetRootElement(md), "spTree"), "body"), "ph"), "idx");
      if (v) idx = atoi(v);
      g_free(v);
      xmlFreeDoc(md);
    }
    char *xml = g_strdup_printf("<p:sp><p:nvSpPr><p:cNvPr id=\"%d\" name=\"Notes\"/><p:cNvSpPr><a:spLocks noGrp=\"1\"/></p:cNvSpPr><p:nvPr><p:ph type=\"body\" idx=\"%d\"/></p:nvPr></p:nvSpPr>"
                                "<p:spPr/><p:txBody><a:bodyPr/><a:lstStyle/></p:txBody></p:sp>", 100, idx);
    body = parse_fragment(tree, xml);
    g_free(xml);
    if (body) xmlAddChild(tree, body);
  }
  xmlNodePtr tx = od_xml_child(body, "txBody");
  if (tx) {
    patch_notes_body(tx, s->notes);
    put_doc(w, np, d);
  }
  xmlFreeDoc(d);
  g_free(np);
}

static xmlNodePtr full_fill(xmlNodePtr ctx, const SlFill *f, Rels *rels, const char *part) {
  if (f->type == SL_FILL_GRAD && f->n_stops > 1) {
    xmlNodePtr g = new_a(ctx, "gradFill");
    set_str(g, "rotWithShape", "1");
    xmlNodePtr lst = add_a(g, "gsLst");
    for (int i = 0; i < f->n_stops; i++) {
      xmlNodePtr gs = add_a(lst, "gs");
      set_int(gs, "pos", lround(CLAMP(f->stops[i].pos, 0, 1) * 100000));
      xmlNodePtr sf = solid_fill(gs, f->stops[i].c), clr = sf->children;
      xmlUnlinkNode(clr);
      xmlAddChild(gs, clr);
      xmlFreeNode(sf);
    }
    if (f->radial || f->boxed) {
      xmlNodePtr pa = add_a(g, "path");
      set_str(pa, "path", f->boxed ? "rect" : "circle");
      xmlNodePtr r = add_a(pa, "fillToRect");
      double cx = .5 + f->off_x, cy = .5 + f->off_y;
      set_int(r, "l", lround(cx * 100000)); set_int(r, "t", lround(cy * 100000));
      set_int(r, "r", lround((1 - cx) * 100000)); set_int(r, "b", lround((1 - cy) * 100000));
    } else {
      xmlNodePtr lin = add_a(g, "lin");
      set_int(lin, "ang", lround(fmod(f->angle + 360, 360) * 60000));
      set_str(lin, "scaled", "0");
    }
    return g;
  }
  if (f->type == SL_FILL_IMAGE && f->image && rels) {
    xmlNodePtr b = new_a(ctx, "blipFill");
    set_str(b, "dpi", "0");
    set_str(b, "rotWithShape", "1");
    xmlNodePtr blip = add_a(b, "blip");
    if (f->image_alpha > 0 && f->image_alpha < 0.999f) set_int(add_a(blip, "alphaModFix"), "amt", lround(f->image_alpha * 100000));
    embed_picture(blip, f->image, rels, part);
    add_a(b, "srcRect");
    if (f->tile) {
      xmlNodePtr t = add_a(b, "tile");
      set_int(t, "tx", emu(f->tile_tx)); set_int(t, "ty", emu(f->tile_ty));
      set_int(t, "sx", lround((f->tile_sx > 0 ? f->tile_sx : 1) * 100000)); set_int(t, "sy", lround((f->tile_sy > 0 ? f->tile_sy : 1) * 100000));
      set_str(t, "flip", f->tile_fx && f->tile_fy ? "xy" : f->tile_fx ? "x" : f->tile_fy ? "y" : "none");
      set_str(t, "algn", "tl");
    } else add_a(add_a(b, "stretch"), "fillRect");
    return b;
  }
  return fill_node(ctx, f);
}

static void patch_background(xmlNodePtr csld, const SlSlide *s, Rels *rels, const char *part) {
  static const char *const bg[] = {"bg", NULL};
  remove_children(csld, bg);
  if (s->bg_reset) return;
  xmlNodePtr b = new_p(csld, "bg");
  if (csld->children) xmlAddPrevSibling(csld->children, b);
  else xmlAddChild(csld, b);
  xmlNodePtr pr = add_p(b, "bgPr");
  xmlAddChild(pr, full_fill(pr, &s->bg, rels, part));
  add_a(pr, "effectLst");
}

static const char *new_slide_xml =
  "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n"
  "<p:sld xmlns:a=\"" NS_A "\" xmlns:r=\"" NS_R "\" xmlns:p=\"" NS_P "\"><p:cSld><p:spTree>"
  "<p:nvGrpSpPr><p:cNvPr id=\"1\" name=\"\"/><p:cNvGrpSpPr/><p:nvPr/></p:nvGrpSpPr>"
  "<p:grpSpPr><a:xfrm><a:off x=\"0\" y=\"0\"/><a:ext cx=\"0\" cy=\"0\"/><a:chOff x=\"0\" y=\"0\"/><a:chExt cx=\"0\" cy=\"0\"/></a:xfrm></p:grpSpPr>"
  "</p:spTree></p:cSld><p:clrMapOvr><a:masterClrMapping/></p:clrMapOvr></p:sld>";

static xmlNodePtr top_element(xmlNodePtr root, const char *name) {
  OD_XML_FOREACH(c, root) {
    if (od_xml_is(c, name)) return c;
    if (od_xml_is(c, "AlternateContent")) OD_XML_FOREACH(b, c) if (od_xml_child(b, name)) return c;
  }
  return NULL;
}

static void put_top(xmlNodePtr root, xmlNodePtr old, const char *xml, const char *const *after) {
  xmlNodePtr n = xml && *xml ? parse_fragment(root, xml) : NULL;
  if (n && old) xmlAddPrevSibling(old, n);
  else if (n) insert_after_any(root, n, after);
  if (old) { xmlUnlinkNode(old); xmlFreeNode(old); }
}

static void patch_transition(xmlNodePtr root, const SlSlide *s) {
  xmlNodePtr old = top_element(root, "transition");
  char *snd = sl_xml_node_string(od_xml_find(old, "sndAc")), *xml = sl_trans_xml(&s->trans, snd);
  static const char *const after[] = {"cSld", "clrMapOvr", NULL};
  put_top(root, old, xml, after);
  g_free(snd);
  g_free(xml);
}

static void patch_timing(xmlNodePtr root, xmlNodePtr tree, const SlSlide *s) {
  xmlNodePtr old = top_element(root, "timing");
  if (s->timing_dirty) {
    static const char *const after[] = {"cSld", "clrMapOvr", "transition", NULL};
    xmlNodePtr tr = top_element(root, "transition");
    xmlNodePtr n = s->timing ? parse_fragment(root, s->timing->xml) : NULL;
    if (n && old) xmlAddPrevSibling(old, n);
    else if (n && tr) xmlAddNextSibling(tr, n);
    else if (n) insert_after_any(root, n, after);
    if (old) { xmlUnlinkNode(old); xmlFreeNode(old); }
    old = n;
  }
  if (!old) return;
  GHashTable *ids = g_hash_table_new(NULL, NULL);
  collect_spids(tree, ids, 0);
  OD_XML_FOREACH(b, old) {
    gboolean empty;
    xmlNodePtr t = od_xml_is(old, "timing") ? old : od_xml_child(b, "timing");
    if (t && sl_te_prune(t, ids, &empty) && empty) { xmlUnlinkNode(old); xmlFreeNode(old); break; }
    if (t == old) break;
  }
  g_hash_table_unref(ids);
}

static void put_image(W *w, const char *image) {
  if (!image || od_zip_has(w->zip, image) || g_hash_table_contains(w->replace, image)) return;
  GBytes *b = sl_pres_media(w->pres, image);
  if (!b) return;
  g_hash_table_replace(w->replace, g_strdup(image), g_bytes_ref(b));
  char *ext = od_ext(image);
  const char *ct = !strcmp(ext, "png") ? "image/png" : !strcmp(ext, "svg") ? "image/svg+xml" : !strcmp(ext, "gif") ? "image/gif"
                 : !strcmp(ext, "bmp") ? "image/bmp" : "image/jpeg";
  ct_default(w, ext, ct);
  g_free(ext);
  char *png = fallback_part(image);
  GBytes *p = png ? svg_to_png(b) : NULL;
  if (p) { g_hash_table_replace(w->replace, g_strdup(png), p); ct_default(w, "png", "image/png"); }
  g_free(png);
}

static void put_images(W *w, const SlShape *sh) {
  if (sh->kind == SL_SHAPE_PIC) put_image(w, sh->image);
  if (sh->kind == SL_SHAPE_PIC) put_image(w, sh->image_orig);
  if (!sh->locked) for (int i = 0; i < sh->n_children; i++) put_images(w, sh->children[i]);
}

static gboolean write_slide(W *w, const SlSlide *s, const char *part, const char *src) {
  xmlDocPtr doc;
  if (src) {
    GBytes *b = od_zip_get(w->zip, src);
    if (!b && (b = sl_pres_media(w->pres, src))) g_bytes_ref(b);
    doc = od_xml_parse(b);
    if (b) g_bytes_unref(b);
  } else doc = xmlReadMemory(new_slide_xml, strlen(new_slide_xml), NULL, NULL, XML_PARSE_NONET);
  if (!doc) {
    g_set_error(w->error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Повреждённый слайд: %s"), src ? src : part);
    return FALSE;
  }
  gboolean copy_rels = src && strcmp(src, part);
  Rels *rels = rels_load(w, part, copy_rels ? src : NULL);
  if (copy_rels) {
    rels_remove_type(rels, "/notesSlide");
    rels_remove_type(rels, "/comments");
  }
  if (!src && s->layout) {
    bring_part(w, s->layout, 0);
    char *id = rels_add(rels, part, "slideLayout", s->layout);
    g_free(id);
  }
  if (copy_rels) {
    OD_XML_FOREACH(rel, xmlDocGetRootElement(rels->doc)) {
      char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target"), *mode = od_xml_attr(rel, "TargetMode");
      if (ty && t && !mode && owned_rel(ty)) {
        char *target = sl_part_resolve(src, t), *np = dup_part(w, target, 0);
        if (np) {
          char *rel_t = relative(part, np);
          set_str(rel, "Target", rel_t);
          g_free(rel_t);
        }
        g_free(np);
        g_free(target);
      } else if (ty && t && !mode) { char *target = sl_part_resolve(src, t); bring_part(w, target, 0); g_free(target); }
      g_free(ty); g_free(t); g_free(mode);
    }
    dup_notes(w, src, part, rels);
  }
  xmlNodePtr root = xmlDocGetRootElement(doc);
  xmlNodePtr csld = od_xml_child(root, "cSld");
  xmlNodePtr tree = od_xml_child(csld, "spTree");
  if (!tree) {
    xmlFreeDoc(doc);
    rels_free(rels);
    g_set_error(w->error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Повреждённый слайд: %s"), part);
    return FALSE;
  }
  if (s->bg_dirty) patch_background(csld, s, rels, part);
  GPtrArray *orig = g_ptr_array_new();
  OD_XML_FOREACH(c, tree) g_ptr_array_add(orig, c);
  gboolean *used = g_new0(gboolean, orig->len + 1);
  GPtrArray *out = g_ptr_array_new();
  GHashTable *at = g_hash_table_new(NULL, NULL);
  for (int i = 0; i < s->n_shapes; i++) find_sources(tree, s->shapes[i], at);
  for (int i = 0; i < s->n_shapes; i++) {
    SlShape *sh = s->shapes[i];
    xmlNodePtr el = NULL;
    if (sh->ordinal >= 0 && sh->ordinal < (int)orig->len && !used[sh->ordinal]) {
      el = orig->pdata[sh->ordinal];
      used[sh->ordinal] = TRUE;
      apply_patches(el, sh, rels, part);
    } else if (sh->ordinal < 0) el = build(w, tree, sh, rels, part, src, at);
    g_ptr_array_add(out, el);
  }
  g_hash_table_unref(at);
  for (guint i = 0; i < orig->len; i++) {
    xmlNodePtr c = orig->pdata[i];
    if (c->_private == TAKEN || od_xml_is(c, "nvGrpSpPr") || od_xml_is(c, "grpSpPr")) continue;
    xmlUnlinkNode(c);
    if (!used[i]) xmlFreeNode(c);
  }
  for (guint i = 0; i < out->len; i++) if (out->pdata[i]) xmlAddChild(tree, out->pdata[i]);
  g_ptr_array_unref(out);
  g_ptr_array_unref(orig);
  g_free(used);
  if (diagrams_in(rels)) g_ptr_array_add(w->diagrams, g_strdup(part));
  if (s->trans_dirty) patch_transition(root, s);
  patch_timing(root, tree, s);
  if (s->skip_dirty) { if (s->skip) set_str(root, "show", "0"); else unset(root, "show"); }
  put_doc(w, part, doc);
  xmlFreeDoc(doc);
  if (s->notes_dirty) write_notes(w, s, part, rels);
  rels_save(w, rels);
  rels_free(rels);
  if (s->bg_dirty && !s->bg_reset && s->bg.type == SL_FILL_IMAGE) put_image(w, s->bg.image);
  for (int i = 0; i < s->n_shapes; i++) put_images(w, s->shapes[i]);
  return !w->failed;
}

typedef struct { char *rid, *part; guint id; } SldRef;

static void sldref_free(gpointer p) {
  SldRef *r = p;
  g_free(r->rid);
  g_free(r->part);
  g_free(r);
}

static void scale_attr(xmlNodePtr n, const char *name, double k, double d) {
  char *v = n ? od_xml_attr(n, name) : NULL;
  if (v) set_int(n, name, llround(g_ascii_strtod(v, NULL) * k + d));
  g_free(v);
}

static void xf_element(xmlNodePtr el, double k, double dx, double dy, int depth) {
  if (depth > 4) return;
  const char *n = (const char *)el->name;
  if (!strcmp(n, "AlternateContent")) {
    OD_XML_FOREACH(branch, el) OD_XML_FOREACH(c, branch) xf_element(c, k, dx, dy, depth + 1);
    return;
  }
  xmlNodePtr x = NULL;
  if (!strcmp(n, "graphicFrame")) {
    x = od_xml_child(el, "xfrm");
    xmlNodePtr tbl = od_xml_find(el, "tbl");
    OD_XML_FOREACH(c, od_xml_child(tbl, "tblGrid")) if (od_xml_is(c, "gridCol")) scale_attr(c, "w", k, 0);
    OD_XML_FOREACH(c, tbl) if (od_xml_is(c, "tr")) scale_attr(c, "h", k, 0);
  } else x = od_xml_child(od_xml_child(el, !strcmp(n, "grpSp") ? "grpSpPr" : "spPr"), "xfrm");
  if (!x) return;
  xmlNodePtr off = od_xml_child(x, "off"), ext = od_xml_child(x, "ext");
  scale_attr(off, "x", k, dx * SL_EMU_PER_PT);
  scale_attr(off, "y", k, dy * SL_EMU_PER_PT);
  scale_attr(ext, "cx", k, 0);
  scale_attr(ext, "cy", k, 0);
}

static void xf_fonts(xmlNodePtr n, double k, int depth) {
  if (depth > 40) return;
  for (xmlNodePtr c = n->children; c; c = c->next) {
    if (c->type != XML_ELEMENT_NODE) continue;
    if (od_xml_is(c, "rPr") || od_xml_is(c, "defRPr") || od_xml_is(c, "endParaRPr")) {
      char *v = od_xml_attr(c, "sz");
      if (v) set_int(c, "sz", CLAMP(llround(g_ascii_strtod(v, NULL) * k), 100, 400000));
      g_free(v);
    }
    xf_fonts(c, k, depth + 1);
  }
}

void sl_xml_rescale(xmlNodePtr root, double k, double dx, double dy) {
  OD_XML_FOREACH(c, od_xml_child(od_xml_child(root, "cSld"), "spTree")) xf_element(c, k, dx, dy, 0);
  if (fabs(k - 1) > 1e-6) xf_fonts(root, k, 0);
}

static void xf_part(W *w, const char *part, GHashTable *done) {
  if (!part || g_hash_table_contains(done, part)) return;
  g_hash_table_add(done, g_strdup(part));
  xmlDocPtr d = part_doc(w, part);
  if (!d) return;
  SlPres *p = w->pres;
  xmlNodePtr root = xmlDocGetRootElement(d);
  OD_XML_FOREACH(c, od_xml_child(od_xml_child(root, "cSld"), "spTree")) xf_element(c, p->xf_k, p->xf_dx, p->xf_dy, 0);
  if (fabs(p->xf_k - 1) > 1e-6) xf_fonts(root, p->xf_k, 0);
  put_doc(w, part, d);
  xmlFreeDoc(d);
}

static void write_size(W *w, xmlNodePtr proot) {
  SlPres *p = w->pres;
  xmlNodePtr sz = od_xml_child(proot, "sldSz");
  gint64 cx = emu(p->width), cy = emu(p->height);
  char *ox = sz ? od_xml_attr(sz, "cx") : NULL, *oy = sz ? od_xml_attr(sz, "cy") : NULL;
  gboolean same = ox && oy && llabs(g_ascii_strtoll(ox, NULL, 10) - cx) < 64 && llabs(g_ascii_strtoll(oy, NULL, 10) - cy) < 64;
  g_free(ox);
  g_free(oy);
  if (!same) {
    if (!sz) {
      sz = new_p(proot, "sldSz");
      static const char *const after[] = {"sldMasterIdLst", "notesMasterIdLst", "handoutMasterIdLst", "sldIdLst", NULL};
      insert_after_any(proot, sz, after);
    }
    set_int(sz, "cx", cx);
    set_int(sz, "cy", cy);
    const char *type = NULL;
    int n;
    const SlSizePreset *ps = sl_size_presets(&n);
    for (int i = 0; i < n; i++)
      if ((fabs(ps[i].w - p->width) < .5 && fabs(ps[i].h - p->height) < .5) || (fabs(ps[i].h - p->width) < .5 && fabs(ps[i].w - p->height) < .5)) type = ps[i].ooxml;
    if (fabs(p->width - 720) < .5 && fabs(p->height - 405) < .5) type = "screen16x9";
    if (type) set_str(sz, "type", type);
    else unset(sz, "type");
  }
  if (fabs(p->xf_k - 1) < 1e-9 && fabs(p->xf_dx) < 1e-6 && fabs(p->xf_dy) < 1e-6) return;
  GHashTable *done = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  OD_XML_FOREACH(rel, xmlDocGetRootElement(w->prels->doc)) {
    char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target"), *mode = od_xml_attr(rel, "TargetMode");
    if (ty && t && !mode && g_str_has_suffix(ty, "/slideMaster")) {
      char *mp = sl_part_resolve(w->pres_part, t);
      xf_part(w, mp, done);
      Rels *mr = rels_load(w, mp, NULL);
      OD_XML_FOREACH(lr, xmlDocGetRootElement(mr->doc)) {
        char *lty = od_xml_attr(lr, "Type"), *lt = od_xml_attr(lr, "Target"), *lmode = od_xml_attr(lr, "TargetMode");
        if (lty && lt && !lmode && g_str_has_suffix(lty, "/slideLayout")) {
          char *lp = sl_part_resolve(mp, lt);
          xf_part(w, lp, done);
          g_free(lp);
        }
        g_free(lty); g_free(lt); g_free(lmode);
      }
      rels_free(mr);
      g_free(mp);
    }
    g_free(ty); g_free(t); g_free(mode);
  }
  g_hash_table_unref(done);
}

static void max_layout_id(xmlNodePtr list, guint *max) {
  OD_XML_FOREACH(c, list) for (xmlAttrPtr a = c->properties; a; a = a->next) {
    if (a->ns || strcmp((const char *)a->name, "id")) continue;
    xmlChar *v = xmlNodeListGetString(c->doc, a->children, 1);
    *max = MAX(*max, (guint)g_ascii_strtoull((char *)v, NULL, 10));
    xmlFree(v);
  }
}

static void add_masters(W *w, xmlNodePtr proot) {
  if (!w->masters->len) return;
  xmlNodePtr lst = od_xml_child(proot, "sldMasterIdLst");
  if (!lst) {
    lst = new_p(proot, "sldMasterIdLst");
    if (proot->children) xmlAddPrevSibling(proot->children, lst); else xmlAddChild(proot, lst);
  }
  guint id = 2147483647u;
  max_layout_id(lst, &id);
  OD_XML_FOREACH(rel, xmlDocGetRootElement(w->prels->doc)) {
    char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target");
    if (ty && t && g_str_has_suffix(ty, "/slideMaster")) {
      char *mp = sl_part_resolve(w->pres_part, t);
      xmlDocPtr d = part_doc(w, mp);
      if (d) { max_layout_id(od_xml_child(xmlDocGetRootElement(d), "sldLayoutIdLst"), &id); xmlFreeDoc(d); }
      g_free(mp);
    }
    g_free(ty); g_free(t);
  }
  for (guint i = 0; i < w->masters->len; i++) {
    const char *part = w->masters->pdata[i];
    xmlDocPtr d = part_doc(w, part);
    if (!d) continue;
    char *rid = rels_add(w->prels, w->pres_part, "slideMaster", part);
    xmlNodePtr m = add_p(lst, "sldMasterId");
    set_int(m, "id", ++id);
    xmlSetNsProp(m, ns_for(proot, NS_R, "r"), (const xmlChar *)"id", (const xmlChar *)rid);
    OD_XML_FOREACH(l, od_xml_child(xmlDocGetRootElement(d), "sldLayoutIdLst")) {
      char buf[16];
      g_snprintf(buf, sizeof buf, "%u", ++id);
      xmlSetNsProp(l, NULL, (const xmlChar *)"id", (const xmlChar *)buf);
    }
    put_doc(w, part, d);
    g_free(rid);
    xmlFreeDoc(d);
  }
}

static void package_kind(W *w, const char *dst) {
  static const struct { const char *ext, *type; gboolean macros; } kinds[] = {
    {"pptx", "application/vnd.openxmlformats-officedocument.presentationml.presentation.main+xml", FALSE},
    {"ppsx", "application/vnd.openxmlformats-officedocument.presentationml.slideshow.main+xml", FALSE},
    {"potx", "application/vnd.openxmlformats-officedocument.presentationml.template.main+xml", FALSE},
    {"pptm", "application/vnd.ms-powerpoint.presentation.macroEnabled.main+xml", TRUE},
    {"ppsm", "application/vnd.ms-powerpoint.slideshow.macroEnabled.main+xml", TRUE},
    {"potm", "application/vnd.ms-powerpoint.template.macroEnabled.main+xml", TRUE},
  };
  char *ext = od_ext(dst);
  for (guint i = 0; i < G_N_ELEMENTS(kinds); i++) {
    if (strcmp(ext, kinds[i].ext)) continue;
    ct_remove(w, w->pres_part);
    ct_override(w, w->pres_part, kinds[i].type);
    char *vba = kinds[i].macros ? NULL : rels_target(w->prels, w->pres_part, "/vbaProject");
    if (!vba) break;
    Rels *vr = rels_load(w, vba, NULL);
    char *data = rels_target(vr, vba, "/wordVbaData"), *rp = sl_part_rels(vba);
    rels_free(vr);
    if (data) { ct_remove(w, data); g_hash_table_replace(w->replace, data, NULL); }
    ct_remove(w, vba);
    rels_remove_type(w->prels, "/vbaProject");
    g_hash_table_replace(w->replace, rp, NULL);
    g_hash_table_replace(w->replace, vba, NULL);
    break;
  }
  g_free(ext);
}

gboolean sl_pptx_write(SlPres *p, const char *src, const char *dst, GError **error) {
  if (p->format != SL_FORMAT_PPTX) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, _("Сохранение доступно только для .pptx"));
    return FALSE;
  }
  W w = {.diagrams = g_ptr_array_new_with_free_func(g_free), .masters = g_ptr_array_new_with_free_func(g_free)};
  w.pres = p;
  w.error = error;
  w.zip = od_zip_open(src, error);
  if (!w.zip) return FALSE;
  w.replace = od_zip_replace_table();
  w.docs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)xmlFreeDoc);
  w.taken = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  gboolean ok = FALSE;
  xmlDocPtr pres = NULL;
  Rels *prels = NULL;
  GPtrArray *existing = g_ptr_array_new_with_free_func(sldref_free);
  char **parts = NULL, **rids = NULL;
  guint *ids = NULL;
  int n = p->slides->len;

  GBytes *ctb = od_zip_get(w.zip, "[Content_Types].xml");
  w.ct = od_xml_parse(ctb);
  if (ctb) g_bytes_unref(ctb);
  Rels *root_rels = rels_load(&w, "", NULL);
  char *pres_part = NULL;
  OD_XML_FOREACH(c, xmlDocGetRootElement(root_rels->doc)) {
    char *ty = od_xml_attr(c, "Type"), *t = od_xml_attr(c, "Target");
    if (ty && t && g_str_has_suffix(ty, "/officeDocument") && !pres_part) pres_part = sl_part_resolve("", t);
    g_free(ty); g_free(t);
  }
  rels_free(root_rels);
  if (!pres_part) pres_part = g_strdup("ppt/presentation.xml");
  GBytes *pb = od_zip_get(w.zip, pres_part);
  pres = od_xml_parse(pb);
  if (pb) g_bytes_unref(pb);
  if (!pres || !w.ct) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Повреждённый пакет презентации"));
    goto out;
  }
  prels = rels_load(&w, pres_part, NULL);
  w.pres_part = pres_part;
  w.pres_doc = pres;
  w.prels = prels;
  xmlNodePtr proot = xmlDocGetRootElement(pres);
  xmlNodePtr lst = od_xml_child(proot, "sldIdLst");
  guint max_id = 255;
  OD_XML_FOREACH(c, lst) {
    SldRef *r = g_new0(SldRef, 1);
    for (xmlAttrPtr a = c->properties; a; a = a->next) {
      xmlChar *v = xmlNodeListGetString(c->doc, a->children, 1);
      if (a->ns) r->rid = g_strdup((char *)v);
      else if (!strcmp((const char *)a->name, "id")) r->id = (guint)g_ascii_strtoull((char *)v, NULL, 10);
      xmlFree(v);
    }
    xmlNodePtr rel = r->rid ? rels_find(prels, r->rid) : NULL;
    char *t = rel ? od_xml_attr(rel, "Target") : NULL;
    r->part = t ? sl_part_resolve(pres_part, t) : NULL;
    g_free(t);
    max_id = MAX(max_id, r->id);
    g_ptr_array_add(existing, r);
  }
  parts = g_new0(char *, n + 1);
  rids = g_new0(char *, n + 1);
  ids = g_new0(guint, n + 1);
  GHashTable *kept = g_hash_table_new(g_str_hash, g_str_equal);
  for (int i = 0; i < n; i++) {
    SlSlide *s = p->slides->pdata[i];
    gboolean exists = FALSE;
    for (guint k = 0; s->part && k < existing->len; k++) {
      SldRef *r = existing->pdata[k];
      if (r->part && !strcmp(r->part, s->part) && !g_hash_table_contains(kept, r->part)) {
        exists = TRUE;
        parts[i] = g_strdup(r->part);
        rids[i] = g_strdup(r->rid);
        ids[i] = r->id;
        g_hash_table_add(kept, r->part);
      }
    }
    if (exists) {
      if ((s->dirty || s->bg_dirty) && !write_slide(&w, s, parts[i], parts[i])) { g_hash_table_unref(kept); goto out; }
      continue;
    }
    const char *from = s->part ? s->part : s->src_part;
    parts[i] = free_part(&w, "ppt/slides", "slide", "xml");
    if (from && !od_zip_has(w.zip, from) && !sl_pres_media(p, from)) from = NULL;
    if (!write_slide(&w, s, parts[i], from)) { g_hash_table_unref(kept); goto out; }
    rids[i] = rels_add(prels, pres_part, "slide", parts[i]);
    ids[i] = ++max_id;
    ct_override(&w, parts[i], CT_SLIDE);
  }
  for (guint i = 0; i < w.diagrams->len; i++) prune_diagrams(&w, w.diagrams->pdata[i], parts, n);
  for (guint k = 0; k < existing->len; k++) {
    SldRef *r = existing->pdata[k];
    if (!r->part || g_hash_table_contains(kept, r->part)) continue;
    Rels *sr = rels_load(&w, r->part, NULL);
    OD_XML_FOREACH(rel, xmlDocGetRootElement(sr->doc)) {
      char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target");
      if (ty && t && g_str_has_suffix(ty, "/notesSlide")) {
        char *np = sl_part_resolve(r->part, t), *nrp = sl_part_rels(np);
        g_hash_table_replace(w.replace, g_strdup(np), NULL);
        g_hash_table_replace(w.replace, g_strdup(nrp), NULL);
        ct_remove(&w, np);
        g_free(np); g_free(nrp);
      }
      g_free(ty); g_free(t);
    }
    rels_free(sr);
    char *rp = sl_part_rels(r->part);
    g_hash_table_replace(w.replace, g_strdup(r->part), NULL);
    g_hash_table_replace(w.replace, rp, NULL);
    ct_remove(&w, r->part);
    xmlNodePtr rel = rels_find(prels, r->rid);
    if (rel) {
      xmlUnlinkNode(rel);
      xmlFreeNode(rel);
    }
    prels->changed = TRUE;
  }
  g_hash_table_unref(kept);
  if (!lst) {
    lst = new_p(proot, "sldIdLst");
    static const char *const after[] = {"sldMasterIdLst", "notesMasterIdLst", "handoutMasterIdLst", NULL};
    insert_after_any(proot, lst, after);
  }
  while (lst->children) {
    xmlNodePtr c = lst->children;
    xmlUnlinkNode(c);
    xmlFreeNode(c);
  }
  xmlNsPtr rns = ns_for(proot, NS_R, "r");
  for (int i = 0; i < n; i++) {
    xmlNodePtr id = add_p(lst, "sldId");
    set_int(id, "id", ids[i]);
    xmlSetNsProp(id, rns, (const xmlChar *)"id", (const xmlChar *)rids[i]);
  }
  add_masters(&w, proot);
  write_size(&w, proot);
  put_doc(&w, pres_part, pres);
  package_kind(&w, dst);
  prels->changed = TRUE;
  rels_save(&w, prels);
  put_doc(&w, "[Content_Types].xml", w.ct);
  {
    GBytes *ab = od_zip_get(w.zip, "docProps/app.xml");
    xmlDocPtr app = od_xml_parse(ab);
    if (ab) g_bytes_unref(ab);
    xmlNodePtr sc = app ? od_xml_child(xmlDocGetRootElement(app), "Slides") : NULL;
    if (sc) {
      char buf[16];
      g_snprintf(buf, sizeof buf, "%d", n);
      xmlNodeSetContent(sc, (const xmlChar *)buf);
      put_doc(&w, "docProps/app.xml", app);
    }
    if (app) xmlFreeDoc(app);
  }
  od_zip_free(w.zip);
  w.zip = NULL;
  ok = od_zip_rewrite(src, dst, w.replace, error);
out:
  if (w.zip) od_zip_free(w.zip);
  if (pres) xmlFreeDoc(pres);
  if (w.ct) xmlFreeDoc(w.ct);
  if (prels) rels_free(prels);
  g_hash_table_unref(w.replace);
  g_hash_table_unref(w.docs);
  g_hash_table_unref(w.taken);
  g_ptr_array_unref(w.diagrams);
  g_ptr_array_unref(w.masters);
  if (w.linked) g_hash_table_unref(w.linked);
  g_ptr_array_unref(existing);
  g_strfreev(parts);
  g_strfreev(rids);
  g_free(ids);
  g_free(pres_part);
  g_free(w.notes_master);
  return ok;
}

gboolean sl_rel_copied(const char *type) {
  static const char *const no[] = {"/slide", "/slideLayout", "/slideMaster", "/notesSlide", "/notesMaster", "/comments", "/officeDocument", NULL};
  for (int i = 0; no[i]; i++) if (g_str_has_suffix(type, no[i])) return FALSE;
  return TRUE;
}

static char *part_type(W *w, const char *part) {
  const char *ext = strrchr(part, '.');
  char *name = g_strconcat("/", part, NULL), *out = NULL, *def = NULL;
  OD_XML_FOREACH(c, xmlDocGetRootElement(w->ct)) {
    char *pn = od_xml_attr(c, "PartName"), *e = od_xml_attr(c, "Extension");
    if (pn && !out && !strcmp(pn, name)) out = od_xml_attr(c, "ContentType");
    if (e && ext && !def && !g_ascii_strcasecmp(e, ext + 1)) def = od_xml_attr(c, "ContentType");
    g_free(pn);
    g_free(e);
  }
  g_free(name);
  if (!out) out = g_steal_pointer(&def);
  g_free(def);
  if (!out) out = g_strdup(g_hash_table_lookup(w->pres->part_types, part));
  return out ? out : g_strdup("");
}

static void clip_part(W *w, GVariantBuilder *out, GHashTable *done, const char *part, int depth) {
  if (g_hash_table_contains(done, part) || g_hash_table_size(done) > 240 || depth > 6) return;
  GBytes *b = w_part(w, part);
  if (!b) return;
  g_hash_table_add(done, g_strdup(part));
  char *type = part_type(w, part), *rp = sl_part_rels(part);
  g_variant_builder_add(out, "(ss@ay)", part, type, g_variant_new_from_bytes(G_VARIANT_TYPE("ay"), b, TRUE));
  g_bytes_unref(b);
  g_free(type);
  GBytes *rb = w_part(w, rp);
  if (rb) {
    g_bytes_unref(rb);
    Rels *rels = rels_load(w, part, NULL);
    xmlNodePtr root = xmlDocGetRootElement(rels->doc);
    for (xmlNodePtr rel = root->children, next; rel; rel = next) {
      next = rel->next;
      if (rel->type != XML_ELEMENT_NODE) continue;
      char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target"), *mode = od_xml_attr(rel, "TargetMode");
      if (!ty || !t || !sl_rel_copied(ty)) { xmlUnlinkNode(rel); xmlFreeNode(rel); }
      else if (!mode || strcmp(mode, "External")) {
        char *target = sl_part_resolve(part, t), *mark = g_strdup_printf("|%s|", target);
        set_str(rel, "Target", mark);
        unset(rel, "TargetMode");
        clip_part(w, out, done, target, depth + 1);
        g_free(target);
        g_free(mark);
      }
      g_free(ty); g_free(t); g_free(mode);
    }
    xmlChar *txt = NULL;
    int len = 0;
    xmlDocDumpMemory(rels->doc, &txt, &len);
    GBytes *nb = g_bytes_new(txt, len);
    xmlFree(txt);
    g_variant_builder_add(out, "(ss@ay)", rp, "", g_variant_new_from_bytes(G_VARIANT_TYPE("ay"), nb, TRUE));
    g_bytes_unref(nb);
    rels_free(rels);
  }
  g_free(rp);
}

static char *clip_rel(W *w, GVariantBuilder *out, GHashTable *done, Rels *rels, const char *part, const char *id) {
  xmlNodePtr rel = rels_find(rels, id);
  char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target"), *mode = od_xml_attr(rel, "TargetMode"), *r = NULL;
  if (ty && t && mode && !strcmp(mode, "External")) r = g_strdup_printf("%s|ext:%s", ty, t);
  else if (ty && t && sl_rel_copied(ty)) {
    char *target = sl_part_resolve(part, t);
    if (g_str_has_suffix(ty, "/diagramData")) {
      GBytes *b = w_part(w, target);
      xmlDocPtr d = od_xml_parse(b);
      xmlNodePtr ext = d ? od_xml_find(xmlDocGetRootElement(d), "dataModelExt") : NULL;
      char *rid = od_xml_attr(ext, "relId"), *v = rid && !strchr(rid, '|') ? clip_rel(w, out, done, rels, part, rid) : NULL;
      if (v) {
        char *vv = g_strconcat(v, "|", NULL);
        set_str(ext, "relId", vv);
        put_doc(w, target, d);
        g_free(vv);
      }
      g_free(v);
      g_free(rid);
      if (d) xmlFreeDoc(d);
      if (b) g_bytes_unref(b);
    }
    clip_part(w, out, done, target, 0);
    if (g_hash_table_contains(done, target)) r = g_strdup_printf("%s|%s", ty, target);
    g_free(target);
  }
  g_free(ty); g_free(t); g_free(mode);
  return r;
}

static void clip_links(W *w, GVariantBuilder *out, GHashTable *done, xmlNodePtr n, Rels *rels, const char *part, int depth) {
  for (xmlAttrPtr a = n->properties, next; a; a = next) {
    next = a->next;
    if (!a->ns || strcmp((const char *)a->ns->href, NS_R)) continue;
    xmlChar *v = xmlNodeListGetString(n->doc, a->children, 1);
    char *to = v && *v ? clip_rel(w, out, done, rels, part, (char *)v) : NULL;
    if (to) xmlSetNsProp(n, a->ns, a->name, (const xmlChar *)to);
    else if (v && *v) xmlSetNsProp(n, a->ns, a->name, (const xmlChar *)"");
    g_free(to);
    xmlFree(v);
  }
  if (depth > 200) return;
  for (xmlNodePtr c = n->children, next; c; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    clip_links(w, out, done, c, rels, part, depth + 1);
    if (!od_xml_is(c, "hlinkClick") && !od_xml_is(c, "hlinkHover") && !od_xml_is(c, "hlinkMouseOver")) continue;
    char *id = od_xml_attr(c, "id"), *act = od_xml_attr(c, "action");
    if ((!id || !*id) && (!act || strstr(act, "hlinksldjump"))) { xmlUnlinkNode(c); xmlFreeNode(c); }
    g_free(id);
    g_free(act);
  }
}

void sl_shape_flatten(SlShape *sh) {
  SlText *t = sh->text;
  if (sh->ph == SL_PH_NONE || sh->locked) return;
  sh->ph = SL_PH_NONE;
  sh->dirty |= SL_DIRTY_XFRM | (t ? SL_DIRTY_TEXT : 0);
  if (!t) return;
  t->anchor_dirty = TRUE;
  for (int i = 0; i < t->n_paras; i++) {
    SlPara *p = &t->paras[i];
    p->align_dirty = p->bullet_dirty = p->spacing_dirty = TRUE;
    for (int k = 0; k < p->n_runs; k++) p->runs[k].dirty |= SL_RUN_SIZE | SL_RUN_BOLD | SL_RUN_ITALIC | SL_RUN_COLOR | SL_RUN_FONT;
  }
}

GBytes *sl_pptx_clip_make(SlPres *p, const char *src, const SlSlide *slide, int index) {
  if (p->format != SL_FORMAT_PPTX || index < 0 || index >= slide->n_shapes) return NULL;
  W w = {.pres = p};
  w.zip = od_zip_open(src, NULL);
  if (!w.zip) return NULL;
  w.replace = od_zip_replace_table();
  w.docs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)xmlFreeDoc);
  w.taken = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GBytes *ctb = od_zip_get(w.zip, "[Content_Types].xml"), *out = NULL;
  w.ct = od_xml_parse(ctb);
  if (ctb) g_bytes_unref(ctb);
  SlShape *sh = sl_shape_copy(slide->shapes[index]);
  gboolean flat = sh->ph != SL_PH_NONE && !sh->locked;
  sl_shape_flatten(sh);
  const char *part = slide->part ? slide->part : slide->src_part;
  GBytes *sb = part ? w_part(&w, part) : NULL;
  xmlDocPtr doc = sb ? od_xml_parse(sb) : xmlReadMemory(new_slide_xml, strlen(new_slide_xml), NULL, NULL, XML_PARSE_NONET);
  if (sb) g_bytes_unref(sb);
  if (!part) part = "ppt/slides/slide0.xml";
  xmlNodePtr tree = doc ? od_xml_child(od_xml_child(xmlDocGetRootElement(doc), "cSld"), "spTree") : NULL, el = NULL;
  Rels *rels = NULL;
  if (tree && w.ct) {
    rels = rels_load(&w, part, NULL);
    int k = 0;
    if (sh->ordinal >= 0) {
      OD_XML_FOREACH(c, tree) if (k++ == sh->ordinal) { el = c; break; }
      if (el) apply_patches(el, sh, rels, part);
    } else {
      GHashTable *at = g_hash_table_new(NULL, NULL);
      find_sources(tree, sh, at);
      el = build(&w, tree, sh, rels, part, NULL, at);
      g_hash_table_unref(at);
      if (el) xmlAddChild(tree, el);
    }
  }
  if (el) {
    if (flat) strip_ph(el, sh);
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a(ssay)"));
    GHashTable *done = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    clip_links(&w, &b, done, el, rels, part, 0);
    g_hash_table_unref(done);
    xmlDocPtr d = xmlNewDoc((const xmlChar *)"1.0");
    xmlNodePtr c = xmlDocCopyNode(el, d, 1);
    xmlDocSetRootElement(d, c);
    xmlNsPtr *all = xmlGetNsList(doc, el);
    for (int i = 0; all && all[i]; i++) {
      gboolean have = FALSE;
      for (xmlNsPtr n = c->nsDef; n; n = n->next) have |= !xmlStrcmp(n->prefix, all[i]->prefix);
      if (!have) xmlNewNs(c, all[i]->href, all[i]->prefix);
    }
    xmlFree(all);
    char *xml = sl_xml_node_string(c);
    GVariant *v = g_variant_ref_sink(g_variant_new("(s@a(ssay))", xml ? xml : "", g_variant_builder_end(&b)));
    out = g_variant_get_data_as_bytes(v);
    g_variant_unref(v);
    g_free(xml);
    xmlFreeDoc(d);
  }
  if (rels) rels_free(rels);
  if (doc) xmlFreeDoc(doc);
  sl_shape_free(sh);
  if (w.ct) xmlFreeDoc(w.ct);
  g_hash_table_unref(w.replace);
  g_hash_table_unref(w.docs);
  g_hash_table_unref(w.taken);
  if (w.linked) g_hash_table_unref(w.linked);
  od_zip_free(w.zip);
  return out;
}

static void drop_links(xmlNodePtr n, GHashTable *gone, int depth) {
  for (xmlNodePtr c = n->children, next; c; c = next) {
    next = c->next;
    if (c->type != XML_ELEMENT_NODE) continue;
    char *id = g_str_has_prefix((const char *)c->name, "hlink") ? od_xml_attr(c, "id") : NULL;
    if (id && g_hash_table_contains(gone, id)) { xmlUnlinkNode(c); xmlFreeNode(c); }
    else if (depth < 200) drop_links(c, gone, depth + 1);
    g_free(id);
  }
}

static void slides_part(W *w, GVariantBuilder *out, GHashTable *done, const char *part, gboolean alone, gsize *total) {
  if (g_hash_table_contains(done, part) || *total > 512u << 20) return;
  GBytes *b = od_zip_get(w->zip, part);
  if (!b) return;
  g_hash_table_add(done, g_strdup(part));
  *total += g_bytes_get_size(b);
  char *rp = sl_part_rels(part), *type = part_type(w, part);
  GBytes *rb = alone ? NULL : od_zip_get(w->zip, rp);
  if (rb) {
    g_bytes_unref(rb);
    Rels *rels = rels_load(w, part, NULL);
    xmlNodePtr root = xmlDocGetRootElement(rels->doc);
    GHashTable *gone = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (xmlNodePtr rel = root->children, next; rel; rel = next) {
      next = rel->next;
      if (rel->type != XML_ELEMENT_NODE) continue;
      static const char *const no[] = {"/slide", "/notesMaster", "/handoutMaster", "/comments", "/officeDocument", NULL};
      char *ty = od_xml_attr(rel, "Type"), *t = od_xml_attr(rel, "Target"), *mode = od_xml_attr(rel, "TargetMode"), *id = od_xml_attr(rel, "Id");
      gboolean drop = !ty || !t;
      for (int i = 0; !drop && no[i]; i++) drop = g_str_has_suffix(ty, no[i]);
      if (drop) {
        if (id) g_hash_table_add(gone, g_strdup(id));
        xmlUnlinkNode(rel);
        xmlFreeNode(rel);
      } else if (!mode || strcmp(mode, "External")) {
        char *target = sl_part_resolve(part, t);
        set_str(rel, "Target", target);
        slides_part(w, out, done, target, g_str_has_suffix(ty, "/notesSlide"), total);
        g_free(target);
      }
      g_free(ty); g_free(t); g_free(mode); g_free(id);
    }
    xmlDocPtr d = g_hash_table_size(gone) ? od_xml_parse(b) : NULL;
    if (d) {
      drop_links(xmlDocGetRootElement(d), gone, 0);
      xmlChar *txt = NULL;
      int len = 0;
      xmlDocDumpMemory(d, &txt, &len);
      g_bytes_unref(b);
      b = g_bytes_new(txt, len);
      xmlFree(txt);
      xmlFreeDoc(d);
    }
    g_hash_table_unref(gone);
    xmlChar *txt = NULL;
    int len = 0;
    xmlDocDumpMemory(rels->doc, &txt, &len);
    GBytes *nb = g_bytes_new(txt, len);
    xmlFree(txt);
    g_variant_builder_add(out, "(ss@ay)", rp, "", g_variant_new_from_bytes(G_VARIANT_TYPE("ay"), nb, TRUE));
    g_bytes_unref(nb);
    rels_free(rels);
  }
  g_variant_builder_add(out, "(ss@ay)", part, type, g_variant_new_from_bytes(G_VARIANT_TYPE("ay"), b, TRUE));
  g_bytes_unref(b);
  g_free(type);
  g_free(rp);
}

GBytes *sl_pptx_slides_make(SlPres *p, const char *src, GPtrArray *slides) {
  if (p->format != SL_FORMAT_PPTX || !slides->len) return NULL;
  char *path = NULL;
  int fd = g_file_open_tmp("docs-XXXXXX.pptx", &path, NULL);
  if (fd < 0) return NULL;
  close(fd);
  SlPres q = *p;
  q.slides = slides;
  GBytes *out = NULL;
  W w = {.pres = &q};
  if (sl_pptx_write(&q, src, path, NULL) && (w.zip = od_zip_open(path, NULL))) {
    w.replace = od_zip_replace_table();
    GBytes *ctb = od_zip_get(w.zip, "[Content_Types].xml");
    w.ct = od_xml_parse(ctb);
    if (ctb) g_bytes_unref(ctb);
    Rels *rr = rels_load(&w, "", NULL);
    char *pp = rels_target(rr, "", "/officeDocument");
    rels_free(rr);
    xmlDocPtr d = pp ? part_doc(&w, pp) : NULL;
    if (d && w.ct) {
      Rels *pr = rels_load(&w, pp, NULL);
      GVariantBuilder names, parts;
      g_variant_builder_init(&names, G_VARIANT_TYPE("as"));
      g_variant_builder_init(&parts, G_VARIANT_TYPE("a(ssay)"));
      GHashTable *done = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
      gsize total = 0;
      OD_XML_FOREACH(c, od_xml_child(xmlDocGetRootElement(d), "sldIdLst")) {
        char *rid = NULL;
        for (xmlAttrPtr a = c->properties; a; a = a->next) if (a->ns) { xmlChar *v = xmlNodeListGetString(d, a->children, 1); rid = g_strdup((char *)v); xmlFree(v); }
        xmlNodePtr rel = rid ? rels_find(pr, rid) : NULL;
        char *t = rel ? od_xml_attr(rel, "Target") : NULL, *part = t ? sl_part_resolve(pp, t) : NULL;
        if (part) { g_variant_builder_add(&names, "s", part); slides_part(&w, &parts, done, part, FALSE, &total); }
        g_free(rid); g_free(t); g_free(part);
      }
      GVariant *v = g_variant_ref_sink(g_variant_new("(ddasa(ssay))", p->width, p->height, &names, &parts));
      if (total <= 512u << 20) out = g_variant_get_data_as_bytes(v);
      g_variant_unref(v);
      g_hash_table_unref(done);
      rels_free(pr);
    }
    if (d) xmlFreeDoc(d);
    g_free(pp);
    if (w.ct) xmlFreeDoc(w.ct);
    g_hash_table_unref(w.replace);
    od_zip_free(w.zip);
  }
  unlink(path);
  g_free(path);
  return out;
}
