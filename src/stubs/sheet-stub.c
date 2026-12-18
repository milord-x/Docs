#include "doc.h"
OdDoc *od_sheet_open(const char *path, GError **error) {
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Module not built");
  return NULL;
}
