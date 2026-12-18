#pragma once
#include "sheetdoc.h"

typedef enum { AT_SHEET, AT_CELLS, AT_ROWS, AT_COLS } AtKind;
typedef struct {
  ShSheet *sh;
  AtKind kind;
  ShRange r;
  int added;
} At;

typedef struct { GPtrArray *added, *renamed; } AtNames;

gboolean sh_ai_parse_at(Sheet *s, const char *text, const AtNames *names, At *out, GError **error);
char *sh_ai_at(const char *sheet, AtKind kind, ShRange r);

typedef struct {
  int r1, c1, r2, c2;
  int header;
  int first, last;
  int total;
} Region;
void sh_ai_region(ShBook *b, ShSheet *sh, Region *out);

char *sh_ai_value(ShBook *b, const ShCell *cell);
char *sh_ai_page(ShBook *b, ShSheet *sh);
char *sh_ai_cm(double inches);
void sh_ai_mark(Sheet *s, ShSheet *sh, const ShRange *r, int n);

JsonArray *sh_ai_preview(OdDoc *doc, JsonArray *ops, GError **error);
gboolean   sh_ai_apply(OdDoc *doc, JsonArray *ops, GError **error);
gboolean   sh_ai_undo(OdDoc *doc);
extern const char sh_ai_help[];

#define FAIL(...) do { g_set_error(error, OD_AI_ERROR, 0, __VA_ARGS__); return FALSE; } while (0)
