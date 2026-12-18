#pragma once
#include <glib.h>
#include "pixel/sun.h"

typedef struct { int code; double degrees, cloud, wind, from, depth; } OdWeather;

gboolean od_outside_on(void);
const SkyPlace *od_outside_place(void);
char *od_outside_city(void);
void  od_outside_set_city(const char *name, double lat, double lon, const char *zone);
const OdWeather *od_outside_weather(void);
gboolean od_outside_remembered(void);
gboolean od_outside_degrees(int *degrees);
void  od_outside_want(void);
guint od_outside_age(void);
void  od_outside_changed(void);

typedef struct { char *name, *where, *zone; double lat, lon; } OdCity;
typedef void (*OdCitiesCb)(GPtrArray *cities, gpointer data);
void  od_outside_find(const char *text, OdCitiesCb cb, gpointer data);
