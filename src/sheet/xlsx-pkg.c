#include "xlsx-priv.h"
#include <string.h>

static gboolean has_default_ns(xmlNodePtr n) {
  for (; n; n = n->next) {
    if (n->type != XML_ELEMENT_NODE) continue;
    for (xmlNsPtr d = n->nsDef; d; d = d->next) if (!d->prefix) return TRUE;
    if (has_default_ns(n->children)) return TRUE;
  }
  return FALSE;
}

xmlDocPtr xl_xml_parse(GBytes *b) {
  xmlDocPtr doc = od_xml_parse(b);
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;
  xmlNsPtr ns = root ? root->ns : NULL;
  if (ns && ns->prefix && ns->href && !strcmp((const char *)ns->href, "http://schemas.openxmlformats.org/spreadsheetml/2006/main") && !has_default_ns(root)) {
    xmlFree((xmlChar *)ns->prefix);
    ns->prefix = NULL;
  }
  return doc;
}

#define NS_CT  "http://schemas.openxmlformats.org/package/2006/content-types"
#define NS_REL "http://schemas.openxmlformats.org/package/2006/relationships"

static xmlDocPtr new_doc(const char *root, const char *ns) {
  xmlDocPtr d = xmlNewDoc((const xmlChar *)"1.0");
  xmlNodePtr r = xmlNewNode(NULL, (const xmlChar *)root);
  xmlSetNs(r, xmlNewNs(r, (const xmlChar *)ns, NULL));
  xmlDocSetRootElement(d, r);
  return d;
}

static xmlDocPtr parse_part(OdZip *zip, const char *part) {
  GBytes *b = zip ? od_zip_get(zip, part) : NULL;
  xmlDocPtr d = od_xml_parse(b);
  if (b) g_bytes_unref(b);
  return d;
}

void xl_pkg_open(XlPkg *p, OdZip *zip) {
  p->zip = zip;
  p->parts = od_zip_replace_table();
  p->rels = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)xmlFreeDoc);
  p->types = parse_part(zip, "[Content_Types].xml");
  p->types_changed = !p->types;
  if (!p->types) {
    p->types = new_doc("Types", NS_CT);
    xl_pkg_default(p, "rels", "application/vnd.openxmlformats-package.relationships+xml");
    xl_pkg_default(p, "xml", "application/xml");
  }
}

void xl_pkg_close(XlPkg *p) {
  g_hash_table_destroy(p->parts);
  g_hash_table_destroy(p->rels);
  xmlFreeDoc(p->types);
  od_zip_free(p->zip);
}

GBytes *xl_pkg_get(XlPkg *p, const char *part) {
  GBytes *b;
  if (g_hash_table_lookup_extended(p->parts, part, NULL, (gpointer *)&b)) return b ? g_bytes_ref(b) : NULL;
  return p->zip ? od_zip_get(p->zip, part) : NULL;
}

void xl_pkg_put(XlPkg *p, const char *part, GBytes *bytes) {
  if (bytes) g_hash_table_replace(p->parts, g_strdup(part), bytes);
}

static const char *bare(const char *name) { return *name == '/' ? name + 1 : name; }

static xmlNodePtr find_type(XlPkg *p, const char *element, const char *attr, const char *val) {
  OD_XML_FOREACH(n, xmlDocGetRootElement(p->types)) {
    if (!od_xml_is(n, element)) continue;
    char *v = od_xml_attr(n, attr);
    gboolean hit = v && !g_ascii_strcasecmp(bare(v), val);
    g_free(v);
    if (hit) return n;
  }
  return NULL;
}

static void set_type(XlPkg *p, const char *element, const char *attr, const char *val, const char *type) {
  xmlNodePtr n = find_type(p, element, attr, bare(val)), root = xmlDocGetRootElement(p->types);
  if (!n) {
    n = xmlNewNode(root->ns, (const xmlChar *)element);
    xmlSetProp(n, (const xmlChar *)attr, (const xmlChar *)val);
    if (!strcmp(element, "Default") && root->children) xmlAddPrevSibling(root->children, n);
    else xmlAddChild(root, n);
  }
  xmlSetProp(n, (const xmlChar *)"ContentType", (const xmlChar *)type);
  p->types_changed = TRUE;
}

void xl_pkg_type(XlPkg *p, const char *part, const char *type) {
  char *pn = g_strconcat("/", part, NULL);
  set_type(p, "Override", "PartName", pn, type);
  g_free(pn);
}

void xl_pkg_default(XlPkg *p, const char *ext, const char *type) {
  if (!find_type(p, "Default", "Extension", ext)) set_type(p, "Default", "Extension", ext, type);
}

void xl_pkg_drop(XlPkg *p, const char *part) {
  g_hash_table_replace(p->parts, g_strdup(part), NULL);
  xmlNodePtr n = find_type(p, "Override", "PartName", part);
  if (n) { xmlUnlinkNode(n); xmlFreeNode(n); p->types_changed = TRUE; }
}

static xmlDocPtr rels_of(XlPkg *p, const char *from) {
  xmlDocPtr d = g_hash_table_lookup(p->rels, from);
  if (d) return d;
  char *rp = xl_rels_path(from);
  d = parse_part(p->zip, rp);
  g_free(rp);
  if (!d) d = new_doc("Relationships", NS_REL);
  g_hash_table_insert(p->rels, g_strdup(from), d);
  return d;
}

char *xl_pkg_relate(XlPkg *p, const char *from, const char *type, const char *target, gboolean external) {
  xmlNodePtr root = xmlDocGetRootElement(rels_of(p, from));
  char *id = NULL;
  for (int i = 1; !id; i++) {
    id = g_strdup_printf("rId%d", i);
    OD_XML_FOREACH(n, root) {
      char *v = od_xml_attr(n, "Id");
      gboolean used = !g_strcmp0(v, id);
      g_free(v);
      if (used) { g_clear_pointer(&id, g_free); break; }
    }
  }
  xmlNodePtr n = xmlNewNode(root->ns, (const xmlChar *)"Relationship");
  xmlSetProp(n, (const xmlChar *)"Id", (const xmlChar *)id);
  xmlSetProp(n, (const xmlChar *)"Type", (const xmlChar *)type);
  char *t = external ? g_strdup(target) : g_strconcat("/", target, NULL);
  xmlSetProp(n, (const xmlChar *)"Target", (const xmlChar *)t);
  if (external) xmlSetProp(n, (const xmlChar *)"TargetMode", (const xmlChar *)"External");
  g_free(t);
  xmlAddChild(root, n);
  return id;
}

void xl_pkg_unrelate(XlPkg *p, const char *from, const char *type, const char *target) {
  xmlNodePtr root = xmlDocGetRootElement(rels_of(p, from));
  char *dir = g_path_get_dirname(from);
  for (xmlNodePtr n = root->children, next; n; n = next) {
    next = n->next;
    if (n->type != XML_ELEMENT_NODE) continue;
    char *ty = od_xml_attr(n, "Type"), *tg = od_xml_attr(n, "Target"), *full = xl_resolve(dir, tg);
    if ((!type || (ty && g_str_has_suffix(ty, type))) && (!target || !g_strcmp0(full, target))) { xmlUnlinkNode(n); xmlFreeNode(n); }
    g_free(ty); g_free(tg); g_free(full);
  }
  g_free(dir);
}

char *xl_pkg_new_part(XlPkg *p, const char *pattern) {
  char **h = g_strsplit(pattern, "%d", 2);
  char *name = NULL;
  for (int i = 1; !name; i++) {
    name = g_strdup_printf("%s%d%s", h[0], i, h[1]);
    if (g_hash_table_contains(p->parts, name) || (p->zip && od_zip_has(p->zip, name))) g_clear_pointer(&name, g_free);
  }
  g_strfreev(h);
  return name;
}

gboolean xl_pkg_write(XlPkg *p, const char *dst, GError **error) {
  GHashTableIter it;
  gpointer k, v;
  g_hash_table_iter_init(&it, p->rels);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    char *rp = xl_rels_path(k);
    gboolean gone = g_hash_table_contains(p->parts, k) && !g_hash_table_lookup(p->parts, k);
    if (!gone) xl_pkg_put(p, rp, od_xml_dump(v));
    g_free(rp);
  }
  if (p->types_changed) xl_pkg_put(p, "[Content_Types].xml", od_xml_dump(p->types));

  GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
  GHashTable *all = od_zip_replace_table();
  GPtrArray *old = p->zip ? od_zip_names(p->zip) : NULL;
  static const char *const lead[] = {"[Content_Types].xml", "_rels/.rels"};
  for (guint i = 0; i < G_N_ELEMENTS(lead) + (old ? old->len : 0); i++) {
    const char *n = i < G_N_ELEMENTS(lead) ? lead[i] : old->pdata[i - G_N_ELEMENTS(lead)];
    GBytes *b = g_hash_table_contains(all, n) ? NULL : xl_pkg_get(p, n);
    if (!b) continue;
    g_ptr_array_add(names, g_strdup(n));
    g_hash_table_insert(all, g_strdup(n), b);
  }
  g_hash_table_iter_init(&it, p->parts);
  while (g_hash_table_iter_next(&it, &k, &v)) {
    if (!v || g_hash_table_contains(all, k)) continue;
    g_ptr_array_add(names, g_strdup(k));
    g_hash_table_insert(all, g_strdup(k), g_bytes_ref(v));
  }
  gboolean ok = od_zip_write(dst, names, all, error);
  g_hash_table_destroy(all);
  g_ptr_array_unref(names);
  return ok;
}
