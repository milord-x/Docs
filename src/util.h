#pragma once
#include <gtk/gtk.h>
#include <libxml/tree.h>

typedef struct OdZip OdZip;
guint64 od_unpack_limit(guint64 packed);
OdZip  *od_zip_open(const char *path, GError **error);
OdZip  *od_zip_open_bytes(GBytes *bytes, GError **error);
GBytes *od_zip_get(OdZip *zip, const char *name);
char   *od_zip_get_text(OdZip *zip, const char *name);
gboolean od_zip_has(OdZip *zip, const char *name);
GPtrArray *od_zip_names(OdZip *zip);
void    od_zip_free(OdZip *zip);
gboolean od_zip_rewrite(const char *src, const char *dst, GHashTable *replace, GError **error);
gboolean od_zip_write(const char *dst, GPtrArray *names, GHashTable *contents, GError **error);
GHashTable *od_zip_replace_table(void);

xmlDocPtr  od_xml_parse(GBytes *bytes);
xmlNodePtr od_xml_child(xmlNodePtr node, const char *local_name);
xmlNodePtr od_xml_next(xmlNodePtr node, const char *local_name);
xmlNodePtr od_xml_find(xmlNodePtr node, const char *local_name);
char      *od_xml_attr(xmlNodePtr node, const char *local_name);
gboolean   od_xml_is(xmlNodePtr node, const char *local_name);
char      *od_xml_text(xmlNodePtr node);
GBytes    *od_xml_dump(xmlDocPtr doc);
#define OD_XML_FOREACH(child, parent) \
  for (xmlNodePtr child = (parent) ? (parent)->children : NULL; child; child = child->next) \
    if (child->type == XML_ELEMENT_NODE)

char       *od_ext(const char *path);
GIcon      *od_file_gicon(const char *path);
const char *od_soffice(void);
char       *od_convert(const char *path, const char *format, GError **error);
char       *od_human_size(goffset size);
gboolean    od_write_file_atomic(const char *path, const void *data, gsize len, GError **error);
