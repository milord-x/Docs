#pragma once
#include <glib.h>

typedef struct {
  int a, z;
  char *tex;
  gboolean display;
} OdMdMath;

char *od_md_math_prepare(const char *src, GPtrArray **maths);

int od_md_mark_at(const char *s, gsize len, int *bytes, int *kind);

gsize od_md_front_matter(const char *src);

char *od_md_footnotes(const char *src);

char *od_md_alerts(const char *src);

const char *od_md_emoji(const char *name, gsize len);
