#pragma once
#include "timing.h"

typedef enum {
  SL_NEW_APPEAR, SL_NEW_FADE, SL_NEW_FLY, SL_NEW_WIPE, SL_NEW_ZOOM,
  SL_NEW_PULSE, SL_NEW_GROW, SL_NEW_SPIN,
  SL_NEW_HIDE, SL_NEW_FADE_OUT, SL_NEW_FLY_OUT, SL_NEW_ZOOM_OUT,
  SL_NEW_PLAY,
  SL_NEW_LAST,
} SlNewEffect;

gboolean   sl_new_effect_info(SlNewEffect e, SlEffectClass *cls, const char **name);
char      *sl_effect_name(const SlEffect *e);

SlTiming  *sl_te_add(SlTiming *t, const SlShape *sh, SlNewEffect e, SlEffectStart start, double dur, gboolean by_para);
SlTiming  *sl_te_remove(SlTiming *t, int id);
SlTiming  *sl_te_start(SlTiming *t, int id, SlEffectStart start);
SlTiming  *sl_te_times(SlTiming *t, int id, double dur, double delay);
SlTiming  *sl_te_move(SlTiming *t, int id, int before);
SlTiming  *sl_te_copy(SlTiming *t, int shape, int as);
SlTiming  *sl_te_media(SlTiming *t, const SlShape *sh);

gboolean   sl_te_prune(xmlNodePtr timing, GHashTable *ids, gboolean *empty);

typedef struct { SlTransType type; const char *name; gboolean dirs; int ms; } SlTransChoice;
const SlTransChoice *sl_trans_choices(int *n);
char      *sl_trans_xml(const SlTransition *t, const char *snd);
