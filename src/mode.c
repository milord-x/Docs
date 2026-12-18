#include "mode.h"
#include "settings.h"
#include "util.h"

static gboolean once(int *known, const char *key) {
  if (!*known) *known = od_setting_bool(key, TRUE) ? 1 : 2;
  return *known == 1;
}
static int ai_k, pixels_k;
gboolean od_ai_on(void) { return once(&ai_k, "ai"); }
gboolean od_pixels_on(void) { return once(&pixels_k, "pixels"); }
void od_mode_reload(void) { ai_k = pixels_k = 0; }
