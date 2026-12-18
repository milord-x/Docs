#pragma once
#include <glib.h>
typedef struct { double hour, rise, set, moon; gboolean winter, south; int season;  int day;
  int feast;
  gboolean spook;
  int nauryz;
  gboolean shower;
  double to_new;
} Sky;
void sky_now(Sky *s, double unix_time);
typedef struct { double lat, lon; const char *zone; } SkyPlace;
void sky_at(Sky *s, double unix_time, const SkyPlace *place);
gboolean sky_here(double *lat, double *lon, char **city);
double sky_clock(void);
typedef enum { SKY_PLAIN, SKY_NEW_YEAR, SKY_HALLOWEEN, SKY_NAURYZ } SkyDress;
SkyDress sky_dress(void);
gboolean sky_nauryz_days(void);
void     sky_nauryz_welcome(gboolean on);
