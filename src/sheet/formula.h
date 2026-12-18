#pragma once
#include "model.h"

typedef struct {
  ShType type;
  double num;
  char *str;
} ShValue;

void sh_value_clear(ShValue *v);

gboolean sh_eval(ShBook *book, ShSheet *sheet, int r, int c, const char *formula, ShValue *out);

void sh_recalc(ShBook *book);

char *sh_formula_offset(const char *formula, int dr, int dc);

char *sh_formula_adjust(const char *formula, const char *target, gboolean home_is_target,
                        gboolean rows, int at, int n);

char *sh_formula_rename(const char *formula, const char *from, const char *to);
char *sh_formula_problem(ShBook *book, ShSheet *sheet, int r, int c, const char *formula);
char *sh_sheet_quoted(const char *name);

char *sh_formula_from_neutral(const char *text);
char *sh_formula_from_input(const char *text);
char *sh_formula_to_input(const char *formula);
char *sh_formula_from_xlsx(const char *formula);
char *sh_formula_to_xlsx(const char *formula);
char *sh_formula_qualify(ShSheet *sheet, int r, int c, const char *formula);

typedef struct {
  const char *name;
  const char *ru;
  const char *args;
  const char *help;
} ShFuncInfo;
const ShFuncInfo *sh_func_list(int *n);

typedef struct { ShSheet *sheet; ShRange range; } ShArea;
gboolean sh_ext_name(ShBook *book, const char *sheet, const char *name, ShArea *out);
gboolean sh_ref_areas(ShBook *book, ShSheet *home, const char *ref, GArray *out);

typedef struct ShExpr ShExpr;
ShExpr  *sh_expr_new(const char *formula);
void     sh_expr_free(ShExpr *e);
gboolean sh_expr_eval(ShExpr *e, ShBook *book, ShSheet *sheet, int r, int c, int dr, int dc, ShValue *out);
