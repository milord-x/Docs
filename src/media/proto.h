#pragma once
#include <stdint.h>

#define OD_MEDIA_SLOTS 5

enum {
  OD_M_PLAY = 1, OD_M_PAUSE, OD_M_SEEK , OD_M_VOLUME , OD_M_LOOP , OD_M_SIZE , OD_M_FREE ,
};
enum {
  OD_M_INFO = 100,
  OD_M_BUFFER,
  OD_M_FRAME,
  OD_M_POS,
  OD_M_END,
  OD_M_ERROR,
  OD_M_STATS,
};

typedef struct { int32_t op, a, b, c; double v, w; } OdMediaMsg;
