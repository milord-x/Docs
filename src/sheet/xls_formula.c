#include "xls_priv.h"
#include "func.h"
#include <math.h>

static const struct { guint8 code; const char *text; } errors[] = {
  {0x00, "#NULL!"}, {0x07, "#DIV/0!"}, {0x0F, "#VALUE!"}, {0x17, "#REF!"}, {0x1D, "#NAME?"}, {0x24, "#NUM!"}, {0x2A, "#N/A"},
};

const char *xls_error_text(guint8 code) {
  for (guint i = 0; i < G_N_ELEMENTS(errors); i++)
    if (errors[i].code == code) return errors[i].text;
  return "#VALUE!";
}

int xls_error_code(const char *text) {
  for (guint i = 0; i < G_N_ELEMENTS(errors); i++)
    if (text && !strcmp(errors[i].text, text)) return errors[i].code;
  return -1;
}

typedef struct { guint16 id; const char *name; guint8 min, max; char ret; const char *args; } BFn;
static const BFn funcs[] = {
  {0, "COUNT", 0, 30, 'V', "R"}, {1, "IF", 2, 3, 'R', "VRR"}, {2, "ISNA", 1, 1, 'V', "V"}, {3, "ISERROR", 1, 1, 'V', "V"},
  {4, "SUM", 0, 30, 'V', "R"}, {5, "AVERAGE", 1, 30, 'V', "R"}, {6, "MIN", 1, 30, 'V', "R"}, {7, "MAX", 1, 30, 'V', "R"},
  {8, "ROW", 0, 1, 'V', "R"}, {9, "COLUMN", 0, 1, 'V', "R"}, {10, "NA", 0, 0, 'V', ""}, {11, "NPV", 2, 30, 'V', "VR"},
  {12, "STDEV", 1, 30, 'V', "R"}, {13, "DOLLAR", 1, 2, 'V', "V"}, {14, "FIXED", 2, 3, 'V', "V"}, {15, "SIN", 1, 1, 'V', "V"},
  {16, "COS", 1, 1, 'V', "V"}, {17, "TAN", 1, 1, 'V', "V"}, {18, "ATAN", 1, 1, 'V', "V"}, {19, "PI", 0, 0, 'V', ""},
  {20, "SQRT", 1, 1, 'V', "V"}, {21, "EXP", 1, 1, 'V', "V"}, {22, "LN", 1, 1, 'V', "V"}, {23, "LOG10", 1, 1, 'V', "V"},
  {24, "ABS", 1, 1, 'V', "V"}, {25, "INT", 1, 1, 'V', "V"}, {26, "SIGN", 1, 1, 'V', "V"}, {27, "ROUND", 2, 2, 'V', "V"},
  {28, "LOOKUP", 2, 3, 'V', "VR"}, {29, "INDEX", 2, 4, 'R', "RV"}, {30, "REPT", 2, 2, 'V', "V"}, {31, "MID", 3, 3, 'V', "V"},
  {32, "LEN", 1, 1, 'V', "V"}, {33, "VALUE", 1, 1, 'V', "V"}, {34, "TRUE", 0, 0, 'V', ""}, {35, "FALSE", 0, 0, 'V', ""},
  {36, "AND", 1, 30, 'V', "R"}, {37, "OR", 1, 30, 'V', "R"}, {38, "NOT", 1, 1, 'V', "V"}, {39, "MOD", 2, 2, 'V', "V"},
  {40, "DCOUNT", 3, 3, 'V', "R"}, {41, "DSUM", 3, 3, 'V', "R"}, {42, "DAVERAGE", 3, 3, 'V', "R"}, {43, "DMIN", 3, 3, 'V', "R"},
  {44, "DMAX", 3, 3, 'V', "R"}, {45, "DSTDEV", 3, 3, 'V', "R"}, {46, "VAR", 1, 30, 'V', "R"}, {47, "DVAR", 3, 3, 'V', "R"},
  {48, "TEXT", 2, 2, 'V', "V"}, {49, "LINEST", 1, 4, 'A', "RRVV"}, {50, "TREND", 1, 4, 'A', "RRRV"},
  {51, "LOGEST", 1, 4, 'A', "RRVV"}, {52, "GROWTH", 1, 4, 'A', "RRRV"}, {56, "PV", 3, 5, 'V', "V"}, {57, "FV", 3, 5, 'V', "V"},
  {58, "NPER", 3, 5, 'V', "V"}, {59, "PMT", 3, 5, 'V', "V"}, {60, "RATE", 3, 6, 'V', "V"}, {61, "MIRR", 3, 3, 'V', "RV"},
  {62, "IRR", 1, 2, 'V', "RV"}, {63, "RAND", 0, 0, 'V', ""}, {64, "MATCH", 2, 3, 'V', "VR"}, {65, "DATE", 3, 3, 'V', "V"},
  {66, "TIME", 3, 3, 'V', "V"}, {67, "DAY", 1, 1, 'V', "V"}, {68, "MONTH", 1, 1, 'V', "V"}, {69, "YEAR", 1, 1, 'V', "V"},
  {70, "WEEKDAY", 1, 2, 'V', "V"}, {71, "HOUR", 1, 1, 'V', "V"}, {72, "MINUTE", 1, 1, 'V', "V"}, {73, "SECOND", 1, 1, 'V', "V"},
  {74, "NOW", 0, 0, 'V', ""}, {75, "AREAS", 1, 1, 'V', "R"}, {76, "ROWS", 1, 1, 'V', "R"}, {77, "COLUMNS", 1, 1, 'V', "R"},
  {78, "OFFSET", 3, 5, 'R', "RV"}, {82, "SEARCH", 2, 3, 'V', "V"}, {83, "TRANSPOSE", 1, 1, 'A', "A"}, {86, "TYPE", 1, 1, 'V', "V"},
  {97, "ATAN2", 2, 2, 'V', "V"}, {98, "ASIN", 1, 1, 'V', "V"}, {99, "ACOS", 1, 1, 'V', "V"}, {100, "CHOOSE", 2, 30, 'R', "VR"},
  {101, "HLOOKUP", 3, 4, 'V', "VRRV"}, {102, "VLOOKUP", 3, 4, 'V', "VRRV"}, {105, "ISREF", 1, 1, 'V', "R"},
  {109, "LOG", 1, 2, 'V', "V"}, {111, "CHAR", 1, 1, 'V', "V"}, {112, "LOWER", 1, 1, 'V', "V"}, {113, "UPPER", 1, 1, 'V', "V"},
  {114, "PROPER", 1, 1, 'V', "V"}, {115, "LEFT", 1, 2, 'V', "V"}, {116, "RIGHT", 1, 2, 'V', "V"}, {117, "EXACT", 2, 2, 'V', "V"},
  {118, "TRIM", 1, 1, 'V', "V"}, {119, "REPLACE", 4, 4, 'V', "V"}, {120, "SUBSTITUTE", 3, 4, 'V', "V"}, {121, "CODE", 1, 1, 'V', "V"},
  {124, "FIND", 2, 3, 'V', "V"}, {125, "CELL", 1, 2, 'V', "VR"}, {126, "ISERR", 1, 1, 'V', "V"}, {127, "ISTEXT", 1, 1, 'V', "V"},
  {128, "ISNUMBER", 1, 1, 'V', "V"}, {129, "ISBLANK", 1, 1, 'V', "V"}, {130, "T", 1, 1, 'V', "R"}, {131, "N", 1, 1, 'V', "R"},
  {140, "DATEVALUE", 1, 1, 'V', "V"}, {141, "TIMEVALUE", 1, 1, 'V', "V"}, {142, "SLN", 3, 3, 'V', "V"}, {143, "SYD", 4, 4, 'V', "V"},
  {144, "DDB", 4, 5, 'V', "V"}, {148, "INDIRECT", 1, 2, 'R', "V"}, {162, "CLEAN", 1, 1, 'V', "V"}, {163, "MDETERM", 1, 1, 'V', "A"},
  {164, "MINVERSE", 1, 1, 'A', "A"}, {165, "MMULT", 2, 2, 'A', "A"}, {167, "IPMT", 4, 6, 'V', "V"}, {168, "PPMT", 4, 6, 'V', "V"},
  {169, "COUNTA", 0, 30, 'V', "R"}, {183, "PRODUCT", 0, 30, 'V', "R"}, {184, "FACT", 1, 1, 'V', "V"}, {189, "DPRODUCT", 3, 3, 'V', "R"},
  {190, "ISNONTEXT", 1, 1, 'V', "V"}, {193, "STDEVP", 1, 30, 'V', "R"}, {194, "VARP", 1, 30, 'V', "R"}, {195, "DSTDEVP", 3, 3, 'V', "R"},
  {196, "DVARP", 3, 3, 'V', "R"}, {197, "TRUNC", 1, 2, 'V', "V"}, {198, "ISLOGICAL", 1, 1, 'V', "V"}, {199, "DCOUNTA", 3, 3, 'V', "R"},
  {204, "USDOLLAR", 1, 2, 'V', "V"}, {205, "FINDB", 2, 3, 'V', "V"}, {206, "SEARCHB", 2, 3, 'V', "V"}, {207, "REPLACEB", 4, 4, 'V', "V"},
  {208, "LEFTB", 1, 2, 'V', "V"}, {209, "RIGHTB", 1, 2, 'V', "V"}, {210, "MIDB", 3, 3, 'V', "V"}, {211, "LENB", 1, 1, 'V', "V"},
  {212, "ROUNDUP", 2, 2, 'V', "V"}, {213, "ROUNDDOWN", 2, 2, 'V', "V"}, {214, "ASC", 1, 1, 'V', "V"}, {215, "DBCS", 1, 1, 'V', "V"},
  {216, "RANK", 2, 3, 'V', "VRV"}, {219, "ADDRESS", 2, 5, 'V', "V"}, {220, "DAYS360", 2, 3, 'V', "V"}, {221, "TODAY", 0, 0, 'V', ""},
  {222, "VDB", 5, 7, 'V', "V"}, {227, "MEDIAN", 1, 30, 'V', "R"}, {228, "SUMPRODUCT", 1, 30, 'V', "A"}, {229, "SINH", 1, 1, 'V', "V"},
  {230, "COSH", 1, 1, 'V', "V"}, {231, "TANH", 1, 1, 'V', "V"}, {232, "ASINH", 1, 1, 'V', "V"}, {233, "ACOSH", 1, 1, 'V', "V"},
  {234, "ATANH", 1, 1, 'V', "V"}, {235, "DGET", 3, 3, 'V', "R"}, {244, "INFO", 1, 1, 'V', "V"}, {247, "DB", 4, 5, 'V', "V"},
  {252, "FREQUENCY", 2, 2, 'A', "R"}, {261, "ERROR.TYPE", 1, 1, 'V', "V"}, {269, "AVEDEV", 1, 30, 'V', "R"},
  {270, "BETADIST", 3, 5, 'V', "V"}, {271, "GAMMALN", 1, 1, 'V', "V"}, {272, "BETAINV", 3, 5, 'V', "V"}, {273, "BINOMDIST", 4, 4, 'V', "V"},
  {274, "CHIDIST", 2, 2, 'V', "V"}, {275, "CHIINV", 2, 2, 'V', "V"}, {276, "COMBIN", 2, 2, 'V', "V"}, {277, "CONFIDENCE", 3, 3, 'V', "V"},
  {278, "CRITBINOM", 3, 3, 'V', "V"}, {279, "EVEN", 1, 1, 'V', "V"}, {280, "EXPONDIST", 3, 3, 'V', "V"}, {281, "FDIST", 3, 3, 'V', "V"},
  {282, "FINV", 3, 3, 'V', "V"}, {283, "FISHER", 1, 1, 'V', "V"}, {284, "FISHERINV", 1, 1, 'V', "V"}, {285, "FLOOR", 2, 2, 'V', "V"},
  {286, "GAMMADIST", 4, 4, 'V', "V"}, {287, "GAMMAINV", 3, 3, 'V', "V"}, {288, "CEILING", 2, 2, 'V', "V"}, {289, "HYPGEOMDIST", 4, 4, 'V', "V"},
  {290, "LOGNORMDIST", 3, 3, 'V', "V"}, {291, "LOGINV", 3, 3, 'V', "V"}, {292, "NEGBINOMDIST", 3, 3, 'V', "V"}, {293, "NORMDIST", 4, 4, 'V', "V"},
  {294, "NORMSDIST", 1, 1, 'V', "V"}, {295, "NORMINV", 3, 3, 'V', "V"}, {296, "NORMSINV", 1, 1, 'V', "V"}, {297, "STANDARDIZE", 3, 3, 'V', "V"},
  {298, "ODD", 1, 1, 'V', "V"}, {299, "PERMUT", 2, 2, 'V', "V"}, {300, "POISSON", 3, 3, 'V', "V"}, {301, "TDIST", 3, 3, 'V', "V"},
  {302, "WEIBULL", 4, 4, 'V', "V"}, {303, "SUMXMY2", 2, 2, 'V', "A"}, {304, "SUMX2MY2", 2, 2, 'V', "A"}, {305, "SUMX2PY2", 2, 2, 'V', "A"},
  {306, "CHITEST", 2, 2, 'V', "A"}, {307, "CORREL", 2, 2, 'V', "A"}, {308, "COVAR", 2, 2, 'V', "A"}, {309, "FORECAST", 3, 3, 'V', "VA"},
  {310, "FTEST", 2, 2, 'V', "A"}, {311, "INTERCEPT", 2, 2, 'V', "A"}, {312, "PEARSON", 2, 2, 'V', "A"}, {313, "RSQ", 2, 2, 'V', "A"},
  {314, "STEYX", 2, 2, 'V', "A"}, {315, "SLOPE", 2, 2, 'V', "A"}, {316, "TTEST", 4, 4, 'V', "AAV"}, {317, "PROB", 3, 4, 'V', "AAV"},
  {318, "DEVSQ", 1, 30, 'V', "R"}, {319, "GEOMEAN", 1, 30, 'V', "R"}, {320, "HARMEAN", 1, 30, 'V', "R"}, {321, "SUMSQ", 0, 30, 'V', "R"},
  {322, "KURT", 1, 30, 'V', "R"}, {323, "SKEW", 1, 30, 'V', "R"}, {324, "ZTEST", 2, 3, 'V', "RV"}, {325, "LARGE", 2, 2, 'V', "RV"},
  {326, "SMALL", 2, 2, 'V', "RV"}, {327, "QUARTILE", 2, 2, 'V', "RV"}, {328, "PERCENTILE", 2, 2, 'V', "RV"},
  {329, "PERCENTRANK", 2, 3, 'V', "RV"}, {330, "MODE", 1, 30, 'V', "A"}, {331, "TRIMMEAN", 2, 2, 'V', "RV"}, {332, "TINV", 2, 2, 'V', "V"},
  {336, "CONCATENATE", 0, 30, 'V', "V"}, {337, "POWER", 2, 2, 'V', "V"}, {342, "RADIANS", 1, 1, 'V', "V"}, {343, "DEGREES", 1, 1, 'V', "V"},
  {344, "SUBTOTAL", 2, 30, 'V', "VR"}, {345, "SUMIF", 2, 3, 'V', "RVR"}, {346, "COUNTIF", 2, 2, 'V', "RV"}, {347, "COUNTBLANK", 1, 1, 'V', "R"},
  {350, "ISPMT", 4, 4, 'V', "V"}, {351, "DATEDIF", 3, 3, 'V', "V"}, {352, "DATESTRING", 1, 1, 'V', "V"}, {353, "NUMBERSTRING", 2, 2, 'V', "V"},
  {354, "ROMAN", 1, 2, 'V', "V"}, {358, "GETPIVOTDATA", 2, 30, 'V', "V"}, {359, "HYPERLINK", 1, 2, 'V', "V"}, {360, "PHONETIC", 1, 1, 'V', "R"},
  {361, "AVERAGEA", 1, 30, 'V', "R"}, {362, "MAXA", 1, 30, 'V', "R"}, {363, "MINA", 1, 30, 'V', "R"}, {364, "STDEVPA", 1, 30, 'V', "R"},
  {368, "BAHTTEXT", 1, 1, 'V', "V"}, {365, "VARPA", 1, 30, 'V', "R"}, {366, "STDEVA", 1, 30, 'V', "R"}, {367, "VARA", 1, 30, 'V', "R"},
};

static const char *const toolpak[] = {
  "ACCRINT", "ACCRINTM", "AMORDEGRC", "AMORLINC", "BESSELI", "BESSELJ", "BESSELK", "BESSELY", "BIN2DEC", "BIN2HEX", "BIN2OCT",
  "COMPLEX", "CONVERT", "COUPDAYBS", "COUPDAYS", "COUPDAYSNC", "COUPNCD", "COUPNUM", "COUPPCD", "CUMIPMT", "CUMPRINC", "DEC2BIN",
  "DEC2HEX", "DEC2OCT", "DELTA", "DISC", "DOLLARDE", "DOLLARFR", "DURATION", "EDATE", "EFFECT", "EOMONTH", "ERF", "ERFC",
  "FACTDOUBLE", "FVSCHEDULE", "GCD", "GESTEP", "HEX2BIN", "HEX2DEC", "HEX2OCT", "IMABS", "IMAGINARY", "IMARGUMENT", "IMCONJUGATE",
  "IMCOS", "IMDIV", "IMEXP", "IMLN", "IMLOG10", "IMLOG2", "IMPOWER", "IMPRODUCT", "IMREAL", "IMSIN", "IMSQRT", "IMSUB", "IMSUM",
  "INTRATE", "ISEVEN", "ISODD", "LCM", "MDURATION", "MROUND", "MULTINOMIAL", "NETWORKDAYS", "NOMINAL", "OCT2BIN", "OCT2DEC",
  "OCT2HEX", "ODDFPRICE", "ODDFYIELD", "ODDLPRICE", "ODDLYIELD", "PRICE", "PRICEDISC", "PRICEMAT", "QUOTIENT", "RANDBETWEEN",
  "RECEIVED", "SERIESSUM", "SQRTPI", "TBILLEQ", "TBILLPRICE", "TBILLYIELD", "WEEKNUM", "WORKDAY", "XIRR", "XNPV", "YEARFRAC",
  "YIELD", "YIELDDISC", "YIELDMAT",
};

static const BFn *fn_by_id(guint id) {
  for (guint i = 0; i < G_N_ELEMENTS(funcs); i++) if (funcs[i].id == id) return &funcs[i];
  return NULL;
}

static const BFn *fn_by_name(const char *name) {
  if (!g_ascii_strcasecmp(name, "CONCAT")) name = "CONCATENATE";
  for (guint i = 0; i < G_N_ELEMENTS(funcs); i++) if (!g_ascii_strcasecmp(funcs[i].name, name)) return &funcs[i];
  return NULL;
}

static void append_sheet(GString *s, const char *name, const char *last) {
  gboolean plain = TRUE;
  for (const char *const n[] = {name, last, NULL}, *const *k = n; *k; k++) {
    int r, c;
    if (!g_ascii_isalpha(**k) && **k != '_') plain = FALSE;
    for (const char *p = *k; *p; p++) if (!g_ascii_isalnum(*p) && *p != '_' && *p != '.') plain = FALSE;
    if (plain && sh_parse_ref(*k, &r, &c) == (int)strlen(*k)) plain = FALSE;
    if (plain && (!g_ascii_strcasecmp(*k, "R") || !g_ascii_strcasecmp(*k, "C"))) plain = FALSE;
  }
  if (!plain) g_string_append_c(s, '\'');
  for (const char *q = name; *q; q++) { if (*q == '\'') g_string_append_c(s, '\''); g_string_append_c(s, *q); }
  if (last) {
    g_string_append_c(s, ':');
    for (const char *q = last; *q; q++) { if (*q == '\'') g_string_append_c(s, '\''); g_string_append_c(s, *q); }
  }
  if (!plain) g_string_append_c(s, '\'');
  g_string_append_c(s, '!');
}

typedef struct { int r, c; gboolean rr, cr; } RRef;

static RRef ref_in(guint16 rw, guint16 cf, gboolean rel, int br, int bc) {
  RRef x = {rw, cf & 0xFF, (cf & 0x8000) != 0, (cf & 0x4000) != 0};
  if (rel) {
    if (x.rr) x.r = (br + (gint16)rw) & 0xFFFF;
    if (x.cr) x.c = (bc + (gint8)(cf & 0xFF)) & 0xFF;
  }
  return x;
}

static void put_col(GString *s, RRef x) {
  char col[8];
  sh_col_name(x.c, col);
  g_string_append_printf(s, "%s%s", x.cr ? "" : "$", col);
}
static void put_row(GString *s, RRef x) { g_string_append_printf(s, "%s%d", x.rr ? "" : "$", x.r + 1); }

static void put_area(GString *s, RRef a, RRef b) {
  if (a.r == 0 && b.r == XLS_ROWS - 1) { put_col(s, a); g_string_append_c(s, ':'); put_col(s, b); }
  else if (a.c == 0 && b.c == XLS_COLS - 1) { put_row(s, a); g_string_append_c(s, ':'); put_row(s, b); }
  else { put_col(s, a); put_row(s, a); g_string_append_c(s, ':'); put_col(s, b); put_row(s, b); }
}

static gboolean put_sheet(Ld *ld, GString *s, guint ixti, gboolean *gone) {
  *gone = FALSE;
  if (ixti >= ld->xti->len) return FALSE;
  const XTi *t = &g_array_index(ld->xti, XTi, ixti);
  if (t->supbook >= ld->sups->len || g_array_index(ld->sups, XSup, t->supbook).kind != SUP_INTERNAL) return FALSE;
  if (t->first == 0xFFFF) { *gone = TRUE; return TRUE; }
  if (t->first == 0xFFFE) return TRUE;
  if (t->first >= ld->bsheets->len || t->last >= ld->bsheets->len) return FALSE;
  append_sheet(s, g_array_index(ld->bsheets, XSheet, t->first).name,
               t->first != t->last ? g_array_index(ld->bsheets, XSheet, t->last).name : NULL);
  return TRUE;
}

static char *pop(GPtrArray *st) { return st->len ? g_ptr_array_steal_index(st, st->len - 1) : NULL; }
static void push(GPtrArray *st, GString *s) { g_ptr_array_add(st, g_string_free(s, FALSE)); }

static void put_number(GString *s, double v) {
  char buf[G_ASCII_DTOSTR_BUF_SIZE];
  g_ascii_formatd(buf, sizeof buf, "%.15g", v);
  if (g_ascii_strtod(buf, NULL) != v) g_ascii_formatd(buf, sizeof buf, "%.17g", v);
  for (char *p = buf; *p; p++) g_string_append_c(s, g_ascii_toupper(*p));
}

static void put_string(GString *s, const char *t) {
  g_string_append_c(s, '"');
  for (; *t; t++) { if (*t == '"') g_string_append_c(s, '"'); g_string_append_c(s, *t); }
  g_string_append_c(s, '"');
}

static char *array_in(Ld *ld, const guint8 *p, guint avail, guint *at) {
  if (*at + 3 > avail) return NULL;
  guint cols = p[*at] + 1, rows = u16(p + *at + 1) + 1;
  *at += 3;
  GString *s = g_string_new("{");
  for (guint r = 0; r < rows; r++)
    for (guint c = 0; c < cols; c++) {
      if (r || c) g_string_append_c(s, c ? ',' : ';');
      if (*at + 1 > avail) goto bad;
      guint8 t = p[(*at)++];
      if (t == 2) {
        guint used;
        if (*at + 3 > avail) goto bad;
        char *x = xls_rec_string(ld, p + *at, avail - *at, TRUE, &used);
        *at += used;
        put_string(s, x);
        g_free(x);
        continue;
      }
      if (*at + 8 > avail) goto bad;
      const guint8 *v = p + *at;
      *at += 8;
      if (t == 1) { if (!isfinite(f64(v))) goto bad; put_number(s, f64(v)); }
      else if (t == 4) g_string_append(s, v[0] ? "TRUE" : "FALSE");
      else if (t == 0x10) g_string_append(s, xls_error_text(v[0]));
      else if (t == 0) g_string_append(s, "\"\"");
      else goto bad;
    }
  g_string_append_c(s, '}');
  return g_string_free(s, FALSE);
bad:
  g_string_free(s, TRUE);
  return NULL;
}

char *xls_decode(Ld *ld, const guint8 *p, guint cce, guint avail, int br, int bc, gboolean rel) {
  static const char *const binops[] = {NULL, NULL, NULL, "+", "-", "*", "/", "^", "&", "<", "<=", "=", ">=", ">", "<>", " ", ",", ":"};
  GPtrArray *st = g_ptr_array_new_with_free_func(g_free);
  guint i = 0, extra = cce;
  gsize total = 0;
  gboolean ok = cce > 0 && cce <= avail;
#define NEED(n) do { if (i + (guint)(n) > cce) { ok = FALSE; goto out; } } while (0)
  while (ok && i < cce) {
    guint8 ptg = p[i++], base = ptg < 0x20 ? ptg : ((ptg & 0x1F) | 0x20);
    if ((total += cce) > 64 * 1024 * 1024) { ok = FALSE; break; }
    if (ptg >= 0x03 && ptg <= 0x11) {
      char *b = pop(st), *a = pop(st);
      if (a && b) g_ptr_array_add(st, g_strconcat(a, binops[ptg], b, NULL));
      else ok = FALSE;
      g_free(a); g_free(b);
      continue;
    }
    switch (base) {
    case 0x12: case 0x13: case 0x14: case 0x15: {
      char *a = pop(st);
      if (!a) { ok = FALSE; break; }
      g_ptr_array_add(st, base == 0x12 ? g_strconcat("+", a, NULL) : base == 0x13 ? g_strconcat("-", a, NULL)
                         : base == 0x14 ? g_strconcat(a, "%", NULL) : g_strconcat("(", a, ")", NULL));
      g_free(a);
      break;
    }
    case 0x16: g_ptr_array_add(st, g_strdup("")); break;
    case 0x17: {
      NEED(2);
      guint used;
      char *t = xls_rec_string(ld, p + i, cce - i, FALSE, &used);
      i += used;
      GString *q = g_string_new(NULL);
      put_string(q, t);
      push(st, q);
      g_free(t);
      break;
    }
    case 0x19: {
      NEED(3);
      guint8 g = p[i];
      guint16 w = u16(p + i + 1);
      i += 3;
      if (g & 0x04) { NEED(2u * (w + 1)); i += 2u * (w + 1); }
      if (g & 0x10) {
        char *a = pop(st);
        if (!a) { ok = FALSE; break; }
        g_ptr_array_add(st, g_strconcat("SUM(", a, ")", NULL));
        g_free(a);
      }
      break;
    }
    case 0x1C: NEED(1); g_ptr_array_add(st, g_strdup(xls_error_text(p[i]))); i++; break;
    case 0x1D: NEED(1); g_ptr_array_add(st, g_strdup(p[i] ? "TRUE" : "FALSE")); i++; break;
    case 0x1E: NEED(2); g_ptr_array_add(st, g_strdup_printf("%u", u16(p + i))); i += 2; break;
    case 0x1F: {
      NEED(8);
      double v = f64(p + i);
      i += 8;
      if (!isfinite(v)) { ok = FALSE; break; }
      GString *s = g_string_new(NULL);
      put_number(s, v);
      push(st, s);
      break;
    }
    case 0x20: {
      NEED(7);
      i += 7;
      char *a = array_in(ld, p, avail, &extra);
      if (a) g_ptr_array_add(st, a); else ok = FALSE;
      break;
    }
    case 0x21: case 0x22: {
      int nargs;
      guint id;
      if (base == 0x21) { NEED(2); id = u16(p + i); i += 2; nargs = -1; }
      else { NEED(3); nargs = p[i] & 0x7F; id = u16(p + i + 1); i += 3; if (id & 0x8000) { ok = FALSE; break; } }
      const BFn *f = fn_by_id(id);
      char *own = NULL;
      const char *name = f ? f->name : NULL;
      if (nargs < 0) { if (!f || f->min != f->max) { ok = FALSE; break; } nargs = f->min; }
      if (id == 255) {
        if (nargs < 1 || (int)st->len < nargs) { ok = FALSE; break; }
        nargs--;
        own = g_ptr_array_steal_index(st, st->len - 1 - nargs);
        for (const char *const pre[] = {"_xlfn.", "_xlws.", NULL}, *const *k = pre; *k; k++)
          if (!g_ascii_strncasecmp(own, *k, 6)) memmove(own, own + 6, strlen(own + 6) + 1);
        name = own;
      }
      if (!name || !*name || (int)st->len < nargs) { g_free(own); ok = FALSE; break; }
      GString *s = g_string_new(name);
      g_free(own);
      g_string_append_c(s, '(');
      for (int k = 0; k < nargs; k++) {
        if (k) g_string_append_c(s, ',');
        g_string_append(s, st->pdata[st->len - nargs + k]);
      }
      g_string_append_c(s, ')');
      g_ptr_array_set_size(st, st->len - nargs);
      push(st, s);
      break;
    }
    case 0x23: {
      NEED(4);
      guint ix = u16(p + i);
      i += 4;
      const XName *n = ix >= 1 && ix <= ld->names->len ? &g_array_index(ld->names, XName, ix - 1) : NULL;
      if (n && g_str_has_prefix(n->name, XLS_HELPER)) {
        int depth = ld->depth;
        char *t = depth < 8 ? (ld->depth++, xls_decode(ld, n->f, n->cce, n->avail, br, bc, TRUE)) : NULL;
        if (t) g_ptr_array_add(st, t); else ok = FALSE;
        ld->depth = depth;
      } else if (n && *n->name) g_ptr_array_add(st, g_strdup(n->name));
      else ok = FALSE;
      break;
    }
    case 0x39: {
      NEED(6);
      guint xt = u16(p + i), ix = u16(p + i + 2);
      i += 6;
      if (xt >= ld->xti->len) { ok = FALSE; break; }
      const XTi *t = &g_array_index(ld->xti, XTi, xt);
      const XSup *sup = t->supbook < ld->sups->len ? &g_array_index(ld->sups, XSup, t->supbook) : NULL;
      gboolean gone;
      if (sup && sup->kind == SUP_ADDIN && ix >= 1 && ix <= sup->names->len) g_ptr_array_add(st, g_strdup(sup->names->pdata[ix - 1]));
      else if (sup && sup->kind == SUP_INTERNAL && ix >= 1 && ix <= ld->names->len && *g_array_index(ld->names, XName, ix - 1).name) {
        GString *s = g_string_new(NULL);
        if (!put_sheet(ld, s, xt, &gone) || gone) { g_string_free(s, TRUE); ok = FALSE; break; }
        g_string_append(s, g_array_index(ld->names, XName, ix - 1).name);
        push(st, s);
      } else {
        if (sup && sup->kind == SUP_OTHER) ld->keep->loss |= XLS_L_EXTERN;
        ok = FALSE;
      }
      break;
    }
    case 0x24: case 0x2C: {
      NEED(4);
      RRef a = ref_in(u16(p + i), u16(p + i + 2), rel && base == 0x2C, br, bc);
      i += 4;
      GString *s = g_string_new(NULL);
      put_col(s, a); put_row(s, a);
      push(st, s);
      break;
    }
    case 0x25: case 0x2D: {
      NEED(8);
      gboolean n = rel && base == 0x2D;
      RRef a = ref_in(u16(p + i), u16(p + i + 4), n, br, bc), b = ref_in(u16(p + i + 2), u16(p + i + 6), n, br, bc);
      i += 8;
      GString *s = g_string_new(NULL);
      put_area(s, a, b);
      push(st, s);
      break;
    }
    case 0x26: case 0x27: {
      NEED(6);
      i += 6;
      if (base == 0x26) { if (extra + 2 > avail) { ok = FALSE; break; } extra += 2 + 8u * u16(p + extra); }
      break;
    }
    case 0x28: NEED(6); i += 6; break;
    case 0x29: case 0x2E: case 0x2F: NEED(2); i += 2; break;
    case 0x2A: NEED(4); i += 4; g_ptr_array_add(st, g_strdup("#REF!")); break;
    case 0x2B: NEED(8); i += 8; g_ptr_array_add(st, g_strdup("#REF!")); break;
    case 0x3A: case 0x3B: case 0x3C: case 0x3D: {
      guint n = base == 0x3A || base == 0x3C ? 4 : 8;
      NEED(2 + n);
      GString *s = g_string_new(NULL);
      gboolean gone;
      if (!put_sheet(ld, s, u16(p + i), &gone)) {
        const XTi *t = u16(p + i) < ld->xti->len ? &g_array_index(ld->xti, XTi, u16(p + i)) : NULL;
        if (t && t->supbook < ld->sups->len && g_array_index(ld->sups, XSup, t->supbook).kind == SUP_OTHER) ld->keep->loss |= XLS_L_EXTERN;
        g_string_free(s, TRUE);
        ok = FALSE;
        break;
      }
      const guint8 *q = p + i + 2;
      i += 2 + n;
      if (gone || base >= 0x3C) g_string_append(g_string_truncate(s, gone ? 0 : s->len), "#REF!");
      else if (n == 4) { RRef a = ref_in(u16(q), u16(q + 2), rel, br, bc); put_col(s, a); put_row(s, a); }
      else put_area(s, ref_in(u16(q), u16(q + 4), rel, br, bc), ref_in(u16(q + 2), u16(q + 6), rel, br, bc));
      push(st, s);
      break;
    }
    default: ok = FALSE; break;
    }
    if (ok && st->len) total += strlen(st->pdata[st->len - 1]);
  }
out:
#undef NEED
  ;
  char *r = ok && st->len == 1 ? pop(st) : NULL;
  g_ptr_array_free(st, TRUE);
  return r;
}

typedef enum { N_NUM, N_STR, N_BOOL, N_ERR, N_MISS, N_REF, N_NAME, N_FUNC, N_OP, N_UNARY, N_ARRAY } NdKind;
typedef struct Nd Nd;
struct Nd {
  NdKind kind;
  double num;
  char *str;
  int op;
  int s1, s2;
  gboolean area;
  RRef a, b;
  GPtrArray *kids;
  int cols;
};

static void nd_free(gpointer p) {
  Nd *n = p;
  if (!n) return;
  g_free(n->str);
  if (n->kids) g_ptr_array_free(n->kids, TRUE);
  g_free(n);
}

static Nd *nd_new(NdKind k) { Nd *n = g_new0(Nd, 1); n->kind = k; n->s1 = n->s2 = -1; return n; }
static Nd *nd_kids(NdKind k, int op, Nd *a, Nd *b) {
  Nd *n = nd_new(k);
  n->op = op;
  n->kids = g_ptr_array_new_with_free_func(nd_free);
  g_ptr_array_add(n->kids, a);
  if (b) g_ptr_array_add(n->kids, b);
  return n;
}

typedef struct { const char *s; ShBook *book; int depth; } Ps;

static void ws(Ps *p) { while (*p->s == ' ' || *p->s == '\n' || *p->s == '\r' || *p->s == '\t') p->s++; }
static Nd *p_expr(Ps *p);
static Nd *p_union(Ps *p);

static gboolean word_char(const char *s) {
  return g_ascii_isalnum(*s) || *s == '_' || *s == '.' || *s == '\\' || *s == '?' || (guint8)*s >= 0x80;
}

static int p_corner(const char *s, RRef *x, int what) {
  const char *p = s;
  int c = 0, r = 0, n = 0;
  *x = (RRef){0, 0, TRUE, TRUE};
  if (what & 1) {
    if (*p == '$') { x->cr = FALSE; p++; }
    for (; g_ascii_isalpha(*p) && n < 4; p++, n++) c = c * 26 + g_ascii_toupper(*p) - 'A' + 1;
    if (!n || n > 3) return 0;
    x->c = c - 1;
  }
  if (what & 2) {
    if (*p == '$') { x->rr = FALSE; p++; }
    for (n = 0; g_ascii_isdigit(*p) && n < 8; p++, n++) r = r * 10 + *p - '0';
    if (!n || n > 7 || !r) return 0;
    x->r = r - 1;
  }
  if (word_char(p) || *p == '(' || *p == '$' || *p == '!') return 0;
  return p - s;
}

static gboolean p_sheet(Ps *p, int *s1, int *s2) {
  *s1 = *s2 = -1;
  const char *s = p->s;
  GString *g = g_string_new(NULL);
  if (*s == '\'') {
    for (s++; *s; s++) {
      if (*s == '\'' && s[1] == '\'') s++;
      else if (*s == '\'') break;
      g_string_append_c(g, *s);
    }
    if (*s) s++;
  } else {
    while (word_char(s)) s++;
    if (*s == ':' && word_char(s + 1)) {
      const char *t = s + 1;
      while (word_char(t)) t++;
      if (*t == '!') s = t;
    }
    g_string_append_len(g, p->s, s - p->s);
  }
  gboolean ok = TRUE;
  if (*s == '!' && s > p->s) {
    *s1 = *s2 = sh_book_sheet_index(p->book, g->str);
    char *colon = strchr(g->str, ':');
    if (*s1 < 0 && colon) {
      *colon = 0;
      *s1 = sh_book_sheet_index(p->book, g->str);
      *s2 = sh_book_sheet_index(p->book, colon + 1);
      if (*s2 < *s1) { int t = *s1; *s1 = *s2; *s2 = t; }
    }
    ok = *s1 >= 0 && *s2 >= 0;
    p->s = s + 1;
  } else if (*p->s == '\'') ok = FALSE;
  g_string_free(g, TRUE);
  return ok;
}

static Nd *p_ref(Ps *p) {
  RRef a, b;
  const char *s = p->s;
  int n;
  Nd *r = NULL;
  if ((n = p_corner(s, &a, 3))) {
    int m = s[n] == ':' ? p_corner(s + n + 1, &b, 3) : 0;
    r = nd_new(N_REF);
    r->a = a;
    r->b = m ? b : a;
    r->area = m > 0;
    p->s += n + (m ? m + 1 : 0);
    return r;
  }
  for (int what = 1; what <= 2; what++)
    if ((n = p_corner(s, &a, what)) && s[n] == ':') {
      int m = p_corner(s + n + 1, &b, what);
      if (!m) continue;
      r = nd_new(N_REF);
      r->area = TRUE;
      if (what == 1) { a.rr = b.rr = FALSE; b.r = SH_MAX_ROWS - 1; }
      else { a.cr = b.cr = FALSE; b.c = SH_MAX_COLS - 1; }
      r->a = a;
      r->b = b;
      p->s += n + 1 + m;
      return r;
    }
  return NULL;
}

static Nd *p_array(Ps *p) {
  Nd *n = nd_new(N_ARRAY);
  n->kids = g_ptr_array_new_with_free_func(nd_free);
  int col = 0;
  for (p->s++;;) {
    ws(p);
    Nd *k = NULL;
    gboolean neg = FALSE;
    if (*p->s == '-' || *p->s == '+') { neg = *p->s == '-'; p->s++; }
    if (*p->s == '"' || *p->s == '#' || g_ascii_isalnum(*p->s) || *p->s == '.') {
      const char *s = p->s;
      if (g_ascii_isalpha(*s)) {
        gboolean t = !g_ascii_strncasecmp(s, "TRUE", 4);
        if (t || !g_ascii_strncasecmp(s, "FALSE", 5)) { k = nd_new(N_BOOL); k->num = t; p->s += t ? 4 : 5; }
      } else k = p_expr(p);
    }
    if (k && neg) k->num = -k->num;
    if (!k || k->kind > N_ERR) { nd_free(k); goto bad; }
    g_ptr_array_add(n->kids, k);
    col++;
    ws(p);
    if (*p->s == ',') { p->s++; continue; }
    if (*p->s != ';' && *p->s != '}') goto bad;
    if (!n->cols) n->cols = col;
    if (col != n->cols) goto bad;
    col = 0;
    if (*p->s++ == '}') break;
  }
  if (n->cols <= 256 && (int)n->kids->len / n->cols <= XLS_ROWS) return n;
bad:
  nd_free(n);
  return NULL;
}

static Nd *p_primary(Ps *p) {
  ws(p);
  const char *s = p->s;
  if (*s == '(') {
    p->s++;
    Nd *a = p_union(p);
    if (!a) return NULL;
    ws(p);
    if (*p->s != ')') { nd_free(a); return NULL; }
    p->s++;
    return nd_kids(N_UNARY, 0x15, a, NULL);
  }
  if (*s == '{') return p_array(p);
  if (*s == '"') {
    GString *g = g_string_new(NULL);
    for (s++;; s++) {
      if (!*s) { g_string_free(g, TRUE); return NULL; }
      if (*s == '"' && *++s != '"') break;
      g_string_append_c(g, *s);
    }
    p->s = s;
    Nd *n = nd_new(N_STR);
    n->str = g_string_free(g, FALSE);
    return n;
  }
  Nd *r = p_ref(p);
  if (r) return r;
  if (g_ascii_isdigit(*s) || (*s == '.' && g_ascii_isdigit(s[1]))) {
    char *end;
    Nd *n = nd_new(N_NUM);
    n->num = g_ascii_strtod(s, &end);
    n->op = strspn(s, "0123456789") == (gsize)(end - s);
    if (!isfinite(n->num)) { nd_free(n); return NULL; }
    p->s = end;
    return n;
  }
  int s1 = -1, s2 = -1;
  if (*s != '#' && !p_sheet(p, &s1, &s2)) return NULL;
  if (*p->s == '#') {
    for (guint i = 0; i < G_N_ELEMENTS(errors); i++) {
      gsize l = strlen(errors[i].text);
      if (g_ascii_strncasecmp(p->s, errors[i].text, l)) continue;
      p->s += l;
      Nd *n = nd_new(N_ERR);
      n->op = errors[i].code;
      return n;
    }
    return NULL;
  }
  if (s1 >= 0 && (r = p_ref(p))) { r->s1 = s1; r->s2 = s2; return r; }
  s = p->s;
  if (g_ascii_isdigit(*s)) return NULL;
  while (word_char(s)) s++;
  if (s == p->s || *s == '[' || *s == '!') return NULL;
  char *name = g_strndup(p->s, s - p->s);
  p->s = s;
  if (*s != '(') {
    gboolean t = !g_ascii_strcasecmp(name, "TRUE");
    Nd *n = nd_new(t || !g_ascii_strcasecmp(name, "FALSE") ? N_BOOL : N_NAME);
    n->num = t;
    n->s1 = s1;
    n->str = name;
    return n;
  }
  Nd *n = nd_new(N_FUNC);
  n->str = name;
  n->kids = g_ptr_array_new_with_free_func(nd_free);
  p->s++;
  ws(p);
  if (*p->s == ')') { p->s++; return n; }
  for (;;) {
    ws(p);
    Nd *a = *p->s == ',' || *p->s == ')' ? nd_new(N_MISS) : p_expr(p);
    if (!a) break;
    g_ptr_array_add(n->kids, a);
    ws(p);
    if (*p->s == ',') { p->s++; continue; }
    if (*p->s != ')') break;
    p->s++;
    if (s1 < 0) return n;
    break;
  }
  nd_free(n);
  return NULL;
}

static gboolean ref_start(const char *s) {
  return g_ascii_isalpha(*s) || *s == '_' || *s == '$' || *s == '\'' || *s == '(' || (guint8)*s >= 0x80;
}

static Nd *p_refop(Ps *p) {
  Nd *a = p_primary(p);
  while (a) {
    const char *s = p->s;
    gboolean gap = *s == ' ';
    ws(p);
    int op = *p->s == ':' ? 0x11 : gap && ref_start(p->s) ? 0x0F : 0;
    if (!op) { p->s = s; break; }
    if (op == 0x11) p->s++;
    Nd *b = p_primary(p);
    if (!b) { nd_free(a); return NULL; }
    a = nd_kids(N_OP, op, a, b);
  }
  return a;
}

static Nd *p_unary(Ps *p) {
  ws(p);
  if (*p->s == '-' || *p->s == '+') {
    int op = *p->s == '-' ? 0x13 : 0x12;
    if (p->depth > 200) return NULL;
    p->depth++;
    p->s++;
    Nd *a = p_unary(p);
    p->depth--;
    return a ? nd_kids(N_UNARY, op, a, NULL) : NULL;
  }
  if (*p->s == '@') p->s++;
  Nd *a = p_refop(p);
  for (ws(p); a && *p->s == '%'; ws(p)) { p->s++; a = nd_kids(N_UNARY, 0x14, a, NULL); }
  return a;
}

static int binary_op(const char *s, int level, int *len) {
  *len = 1;
  switch (level) {
  case 4: return *s == '^' ? 0x07 : 0;
  case 3: return *s == '*' ? 0x05 : *s == '/' ? 0x06 : 0;
  case 2: return *s == '+' ? 0x03 : *s == '-' ? 0x04 : 0;
  case 1: return *s == '&' ? 0x08 : 0;
  default:
    if ((*s == '<' && (s[1] == '=' || s[1] == '>')) || (*s == '>' && s[1] == '=')) { *len = 2; return *s == '>' ? 0x0C : s[1] == '=' ? 0x0A : 0x0E; }
    return *s == '<' ? 0x09 : *s == '>' ? 0x0D : *s == '=' ? 0x0B : 0;
  }
}

static Nd *p_level(Ps *p, int level) {
  if (level > 4) return p_unary(p);
  Nd *a = p_level(p, level + 1);
  while (a) {
    int len, op;
    ws(p);
    if (!(op = binary_op(p->s, level, &len))) break;
    p->s += len;
    Nd *b = p_level(p, level + 1);
    if (!b) { nd_free(a); return NULL; }
    a = nd_kids(N_OP, op, a, b);
  }
  return a;
}

static Nd *p_expr(Ps *p) {
  if (p->depth > 200) return NULL;
  p->depth++;
  Nd *a = p_level(p, 0);
  p->depth--;
  return a;
}

static Nd *p_union(Ps *p) {
  Nd *a = p_expr(p);
  for (ws(p); a && *p->s == ','; ws(p)) {
    p->s++;
    Nd *b = p_expr(p);
    if (!b) { nd_free(a); return NULL; }
    a = nd_kids(N_OP, 0x10, a, b);
  }
  return a;
}

typedef struct { Wr *w; Buf *out, *ext; int mode, br, bc, sheet; gboolean is_volatile; } Em;

static guint8 cls(int base, char c) { return base | (c == 'R' ? 0x20 : c == 'V' ? 0x40 : 0x60); }

static guint name_index(Wr *w, const char *name, int scope, gboolean exact) {
  for (int pass = 0; pass < 2; pass++)
    for (guint i = 0; i < w->names->len; i++) {
      const WName *n = w->names->pdata[i];
      if (exact && pass) return 0;
      if (n->builtin < 0 && n->sheet == (pass ? -1 : scope) && !g_ascii_strcasecmp(n->name, name)) return i + 1;
    }
  return 0;
}

static guint name_add(Wr *w, const char *name, guint16 flags) {
  guint ix = name_index(w, name, -1, FALSE);
  if (ix) return ix;
  WName *n = g_new0(WName, 1);
  n->name = g_strdup(name);
  n->sheet = n->builtin = -1;
  n->flags = flags;
  g_ptr_array_add(w->names, n);
  return w->names->len;
}

guint xls_xti(Wr *w, int supbook, int first, int last) {
  for (guint i = 0; i < w->xti->len; i++) {
    const XTi *t = &g_array_index(w->xti, XTi, i);
    if (t->supbook == supbook && t->first == first && t->last == last) return i;
  }
  XTi t = {supbook, first, last};
  g_array_append_val(w->xti, t);
  return w->xti->len - 1;
}

static gboolean emit(Em *e, const Nd *n, char want);

static gboolean emit_corner(Em *e, RRef *x, gboolean rel) {
  if (x->r >= XLS_ROWS || x->c >= XLS_COLS) return FALSE;
  if (rel && x->rr) x->r = (x->r - e->br) & 0xFFFF;
  if (rel && x->cr) x->c = (x->c - e->bc) & 0xFF;
  return TRUE;
}

static gboolean emit_ref(Em *e, const Nd *n, char want) {
  RRef a = n->a, b = n->b;
  if (n->area) {
    RRef t;
    if (a.r > b.r) { t = a; a.r = b.r; a.rr = b.rr; b.r = t.r; b.rr = t.rr; }
    if (a.c > b.c) { t = a; a.c = b.c; a.cr = b.cr; b.c = t.c; b.cr = t.cr; }
    if (b.r == SH_MAX_ROWS - 1) b.r = XLS_ROWS - 1;
    if (b.c == SH_MAX_COLS - 1) b.c = XLS_COLS - 1;
  }
  gboolean d3 = n->s1 >= 0 && !(e->mode >= XF_REL && n->s1 == e->sheet && n->s2 == e->sheet), rel = e->mode >= XF_REL && (n->a.rr || n->a.cr || n->b.rr || n->b.cr);
  if (!emit_corner(e, &a, e->mode >= XF_NAME) || !emit_corner(e, &b, e->mode >= XF_NAME)) return FALSE;
  int s1 = n->s1, s2 = n->s2;
  if (e->mode == XF_NAME && !d3) { if (e->sheet < 0) return FALSE; s1 = s2 = e->sheet; d3 = TRUE; }
  w8(e->out, cls(d3 ? (n->area ? 0x1B : 0x1A) : rel ? (n->area ? 0x0D : 0x0C) : n->area ? 0x05 : 0x04, want));
  if (d3) w16(e->out, xls_xti(e->w, 0, s1, s2));
  w16(e->out, a.r);
  if (n->area) w16(e->out, b.r);
  w16(e->out, a.c | (a.rr ? 0x8000 : 0) | (a.cr ? 0x4000 : 0));
  if (n->area) w16(e->out, b.c | (b.rr ? 0x8000 : 0) | (b.cr ? 0x4000 : 0));
  return TRUE;
}

static gboolean is_addin(const char *name) {
  for (guint i = 0; i < G_N_ELEMENTS(toolpak); i++) if (!g_ascii_strcasecmp(toolpak[i], name)) return TRUE;
  return FALSE;
}

static gboolean emit_func(Em *e, const Nd *n, char want) {
  static const char *const always[] = {"NOW", "TODAY", "RAND", "OFFSET", "INDIRECT", "CELL", "INFO", "RANDBETWEEN"};
  for (guint i = 0; i < G_N_ELEMENTS(always); i++) if (!g_ascii_strcasecmp(n->str, always[i])) e->is_volatile = TRUE;
  const BFn *f = fn_by_name(n->str);
  guint nargs = n->kids->len;
  if (f && (nargs < f->min || nargs > f->max)) {
    if (!(f->id == 14 && nargs == 1)) return FALSE;
  }
  if (nargs > 29) return FALSE;
  if (!f) {
    char *up = g_ascii_strup(n->str, -1);
    if (is_addin(n->str)) {
      guint ix = 0;
      while (ix < e->w->addins->len && strcmp(e->w->addins->pdata[ix], up)) ix++;
      if (ix == e->w->addins->len) g_ptr_array_add(e->w->addins, g_strdup(up));
      w8(e->out, cls(0x19, 'R'));
      w16(e->out, xls_xti(e->w, 1, 0xFFFE, 0xFFFE));
      w16(e->out, ix + 1);
      w16(e->out, 0);
    } else {
      const char *pre = fx_prefix(up);
      char *full = g_strconcat(pre ? pre : "", pre && *pre ? up : n->str, NULL);
      w8(e->out, cls(0x03, 'R'));
      w16(e->out, name_add(e->w, full, pre && *pre ? 0x000F : 0x000E));
      w16(e->out, 0);
      g_free(full);
    }
    g_free(up);
  }
  for (guint i = 0; i < nargs; i++) {
    char c = !f ? 'R' : f->args[MIN(i, strlen(f->args) - 1)];
    const Nd *k = n->kids->pdata[i];
    if (want == 'A' && (c == 'V' || (c == 'R' && k->kind != N_REF && k->kind != N_NAME))) c = 'A';
    if (!emit(e, k, c)) return FALSE;
  }
  char r = want;
  if (want == 'R' && (!f || f->ret != 'R')) r = f && f->ret == 'A' ? 'A' : 'V';
  if (f && f->min == f->max) { w8(e->out, cls(0x01, r)); w16(e->out, f->id); }
  else { w8(e->out, cls(0x02, r)); w8(e->out, f ? nargs : nargs + 1); w16(e->out, f ? f->id : 255); }
  return TRUE;
}

static gboolean forbidden(const Em *e, const Nd *n) {
  switch (n->kind) {
  case N_REF: return n->s1 >= 0 && (n->s1 != e->sheet || n->s2 != e->sheet);
  case N_NAME: return n->s1 >= 0 && n->s1 != e->sheet;
  case N_ARRAY: return TRUE;
  case N_OP: return n->op == 0x0F || n->op == 0x10;
  case N_FUNC: return is_addin(n->str);
  default: return FALSE;
  }
}

static gboolean hoist(Em *e, const Nd *n, char want) {
  Em h = {e->w, g_byte_array_new(), g_byte_array_new(), XF_NAME, e->br, e->bc, e->sheet, FALSE};
  gboolean ok = emit(&h, n, n->kind == N_REF || n->kind == N_NAME || n->kind == N_OP ? 'R' : 'A') && h.out->len <= 1800 && h.out->len + h.ext->len < XLS_REC - 600;
  guint cce = h.out->len, ix = 0;
  g_byte_array_append(h.out, h.ext->data, h.ext->len);
  g_byte_array_free(h.ext, TRUE);
  if (!ok) { g_byte_array_unref(h.out); return FALSE; }
  for (guint i = 0; i < e->w->names->len && !ix; i++) {
    const WName *x = e->w->names->pdata[i];
    if (x->rgce && x->cce == cce && x->rgce->len == h.out->len && !memcmp(x->rgce->data, h.out->data, h.out->len)) ix = i + 1;
  }
  if (ix) g_byte_array_unref(h.out);
  else {
    char name[32];
    g_snprintf(name, sizeof name, XLS_HELPER "%u", e->w->names->len + 1);
    ix = name_add(e->w, name, 1);
    WName *x = e->w->names->pdata[ix - 1];
    if (x->rgce) g_byte_array_unref(x->rgce);
    x->rgce = h.out;
    x->cce = cce;
  }
  w8(e->out, cls(0x03, want));
  w16(e->out, ix);
  w16(e->out, 0);
  return TRUE;
}

static gboolean emit(Em *e, const Nd *n, char want) {
  Buf *o = e->out;
  if (e->mode >= XF_REL && forbidden(e, n)) return hoist(e, n, want);
  switch (n->kind) {
  case N_MISS: w8(o, 0x16); return TRUE;
  case N_NUM:
    if (n->op && n->num <= 65535) { w8(o, 0x1E); w16(o, (guint16)n->num); }
    else { w8(o, 0x1F); wf64(o, n->num); }
    return TRUE;
  case N_STR: {
    guint len;
    g_free(xls_to_units(n->str, 100000, &len));
    if (len > 255) return FALSE;
    w8(o, 0x17);
    wstr(o, n->str, FALSE, 255);
    return TRUE;
  }
  case N_BOOL: w8(o, 0x1D); w8(o, n->num != 0); return TRUE;
  case N_ERR: w8(o, 0x1C); w8(o, n->op); return TRUE;
  case N_REF: return emit_ref(e, n, want);
  case N_NAME: {
    guint ix = name_index(e->w, n->str, n->s1 >= 0 ? n->s1 : e->sheet, n->s1 >= 0);
    if (!ix) return FALSE;
    if (n->s1 >= 0 && n->s1 != e->sheet) { w8(o, cls(0x19, want)); w16(o, xls_xti(e->w, 0, n->s1, n->s1)); }
    else w8(o, cls(0x03, want));
    w16(o, ix);
    w16(o, 0);
    return TRUE;
  }
  case N_ARRAY: {
    w8(o, cls(0x00, 'A'));
    for (int i = 0; i < 7; i++) w8(o, 0);
    w8(e->ext, n->cols - 1);
    w16(e->ext, n->kids->len / n->cols - 1);
    for (guint i = 0; i < n->kids->len; i++) {
      const Nd *k = n->kids->pdata[i];
      if (k->kind == N_STR) { w8(e->ext, 2); wstr(e->ext, k->str, TRUE, 255); continue; }
      w8(e->ext, k->kind == N_NUM ? 1 : k->kind == N_BOOL ? 4 : 0x10);
      if (k->kind == N_NUM) wf64(e->ext, k->num);
      else { w8(e->ext, k->kind == N_BOOL ? k->num != 0 : k->op); for (int z = 0; z < 7; z++) w8(e->ext, 0); }
    }
    return TRUE;
  }
  case N_UNARY:
    if (!emit(e, n->kids->pdata[0], n->op == 0x15 ? want : want == 'A' ? 'A' : 'V')) return FALSE;
    w8(o, n->op);
    return TRUE;
  case N_OP: {
    guint at = 0;
    if (n->op >= 0x0F) { w8(o, cls(0x09, want)); at = o->len; w16(o, 0); want = 'R'; }
    else want = want == 'A' ? 'A' : 'V';
    if (!emit(e, n->kids->pdata[0], want) || !emit(e, n->kids->pdata[1], want)) return FALSE;
    w8(o, n->op);
    if (at) { if (o->len - at - 2 > 65535) return FALSE; set16(o, at, o->len - at - 2); }
    return TRUE;
  }
  case N_FUNC: return emit_func(e, n, want);
  }
  return FALSE;
}

Buf *xls_encode(Wr *w, int sheet, const char *f, int mode, int br, int bc, guint *cce) {
  Ps p = {f, w->book, 0};
  Nd *n = mode == XF_NAME ? p_union(&p) : p_expr(&p);
  ws(&p);
  if (!n || *p.s) { nd_free(n); return NULL; }
  Em e = {w, g_byte_array_new(), g_byte_array_new(), mode, br, bc, sheet, FALSE};
  char want = mode == XF_ARRAY ? 'A' : mode == XF_NAME || mode == XF_LIST ? 'R' : 'V';
  if (mode == XF_NAME && n->kind != N_REF && !(n->kind == N_OP && n->op >= 0x0F) && n->kind != N_FUNC) want = 'A';
  gboolean ok;
  if (mode == XF_LIST && n->kind == N_REF && n->s1 >= 0 && (n->s1 != sheet || n->s2 != sheet)) {
    n->area = TRUE;
    e.mode = XF_NAME;
  }
  if (mode == XF_REL && n->kind == N_REF && n->area) ok = FALSE;
  else ok = emit(&e, n, want);
  nd_free(n);
  if (ok && e.is_volatile && mode == XF_CELL) {
    static const guint8 vol[4] = {0x19, 0x01, 0, 0};
    g_byte_array_prepend(e.out, vol, 4);
  }
  if (!ok || e.out->len > 1800 || e.out->len + e.ext->len > XLS_REC - 64 || (mode >= XF_REL && e.ext->len)) g_clear_pointer(&e.out, g_byte_array_unref);
  else { *cce = e.out->len; g_byte_array_append(e.out, e.ext->data, e.ext->len); }
  g_byte_array_free(e.ext, TRUE);
  return e.out;
}
