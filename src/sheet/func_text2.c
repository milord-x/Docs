#include "func.h"
#include <libxml/parser.h>
#include <libxml/xpath.h>

#define AT(m, r, c) ((m)->v[(gsize)(r) * (m)->cols + (c)])

static const gunichar kana_base = 0x30A1;
static const char half_kana[] = "ｧｱｨｲｩｳｪｴｫｵｶ ｷ ｸ ｹ ｺ ｻ ｼ ｽ ｾ ｿ ﾀ ﾁ ｯﾂ ﾃ ﾄ ﾅﾆﾇﾈﾉﾊ  ﾋ  ﾌ  ﾍ  ﾎ  ﾏﾐﾑﾒﾓｬﾔｭﾕｮﾖﾗﾘﾙﾚﾛ ﾜ  ｦﾝ";
static gunichar kana_half(gunichar u, int *mark) {
  *mark = 0;
  if (u < kana_base || u > 0x30F3) return 0;
  int i = (int)(u - kana_base);
  gunichar h = g_utf8_get_char(g_utf8_offset_to_pointer(half_kana, i));
  while (h == ' ' && i > 0) { ++*mark; h = g_utf8_get_char(g_utf8_offset_to_pointer(half_kana, --i)); }
  return *mark > 2 ? 0 : h;
}
FN(f_asc) {
  STR(0, s);
  GString *g = g_string_new(NULL);
  for (; *s; s = g_utf8_next_char(s)) {
    gunichar u = g_utf8_get_char(s), h;
    int mark;
    if (u >= 0xFF01 && u <= 0xFF5E) g_string_append_unichar(g, u - 0xFEE0);
    else if (u == 0x3000) g_string_append_c(g, ' ');
    else if ((h = kana_half(u, &mark))) { g_string_append_unichar(g, h); if (mark) g_string_append_unichar(g, mark == 1 ? 0xFF9E : 0xFF9F); }
    else if (u == 0x30FC) g_string_append_unichar(g, 0xFF70);
    else g_string_append_unichar(g, u);
  }
  *o = v_s(x_take(x, g));
}
FN(f_dbcs) {
  STR(0, s);
  GString *g = g_string_new(NULL);
  for (; *s; s = g_utf8_next_char(s)) {
    gunichar u = g_utf8_get_char(s);
    g_string_append_unichar(g, u == ' ' ? 0x3000 : u > 0x20 && u < 0x7F ? u + 0xFEE0 : u);
  }
  *o = v_s(x_take(x, g));
}
FN(f_phonetic) { V v = a[0].t == V_REF ? x_cell(x, a[0].r->a[0].sheet, a[0].r->a[0].range.r1, a[0].r->a[0].range.c1) : a[0]; *o = v.t == SH_STR ? v : v_s(""); }

static void thai(GString *g, const char *digits) {
  static const char *const num[] = {"", "หนึ่ง", "สอง", "สาม", "สี่", "ห้า", "หก", "เจ็ด", "แปด", "เก้า"};
  static const char *const pos[] = {"", "สิบ", "ร้อย", "พัน", "หมื่น", "แสน"};
  int n = strlen(digits);
  if (n > 6) { char *head = g_strndup(digits, n - 6); thai(g, head); g_free(head); g_string_append(g, "ล้าน"); digits += n - 6; n = 6; }
  gboolean any = FALSE;
  for (int i = 0; i < n; i++) {
    int d = digits[i] - '0', p = n - 1 - i;
    if (!d) continue;
    if (p == 1 && d == 1) ;
    else if (p == 1 && d == 2) g_string_append(g, "ยี่");
    else if (p == 0 && d == 1 && any) g_string_append(g, "เอ็ด");
    else g_string_append(g, num[d]);
    g_string_append(g, pos[p]);
    any = TRUE;
  }
}
FN(f_bahttext) {
  NUM(0, v);
  FAIL_IF(fabs(v) >= 1e15, E_VALUE);
  double c = fx_round(fabs(v) * 100, 0, 0), b = floor(c / 100);
  int st = (int)(c - b * 100);
  char t[40];
  GString *g = g_string_new(v < 0 && c > 0 ? "ลบ" : "");
  if (b > 0 || !st) {
    if (b == 0) g_string_append(g, "ศูนย์");
    else { g_snprintf(t, sizeof t, "%.0f", b); thai(g, t); }
    g_string_append(g, "บาท");
  }
  if (st) { g_snprintf(t, sizeof t, "%d", st); thai(g, t); g_string_append(g, "สตางค์"); }
  else g_string_append(g, "ถ้วน");
  *o = v_s(x_take(x, g));
}

FN(f_encodeurl) {
  STR(0, s);
  char *e = g_uri_escape_string(s, NULL, FALSE);
  *o = v_s(x_strndup(x, e, strlen(e)));
  g_free(e);
}

static void no_message(void *ctx, const char *fmt, ...) {}
FN(f_filterxml) {
  STR(0, s); STR(1, path);
  xmlDocPtr doc = strlen(s) < 10000000 ? xmlReadMemory(s, strlen(s), NULL, "UTF-8", XML_PARSE_NONET | XML_PARSE_NOERROR | XML_PARSE_NOWARNING) : NULL;
  FAIL_IF(!doc, E_VALUE);
  xmlXPathContextPtr ctx = xmlXPathNewContext(doc);
  ctx->error = NULL;
  xmlSetGenericErrorFunc(NULL, no_message);
  xmlXPathObjectPtr r = xmlXPathEvalExpression((const xmlChar *)path, ctx);
  xmlSetGenericErrorFunc(NULL, NULL);
  *o = v_e(E_VALUE);
  if (r && r->type == XPATH_NODESET && r->nodesetval && r->nodesetval->nodeNr) {
    Arr *t = x_arr(x, r->nodesetval->nodeNr, 1);
    for (int i = 0; i < t->rows; i++) {
      xmlChar *c = xmlNodeGetContent(r->nodesetval->nodeTab[i]);
      double d;
      const char *k = c ? (const char *)c : "";
      t->v[i] = str_to_num(k, x->book->date1904, &d) ? v_n(d) : v_s(x_strndup(x, k, strlen(k)));
      xmlFree(c);
    }
    *o = v_arr(t);
  } else if (r && r->type == XPATH_NUMBER) *o = v_n(r->floatval);
  else if (r && r->type == XPATH_STRING) *o = v_s(x_strndup(x, (const char *)r->stringval, strlen((const char *)r->stringval)));
  else if (r && r->type == XPATH_BOOLEAN) *o = v_b(r->boolval);
  xmlXPathFreeObject(r);
  xmlXPathFreeContext(ctx);
  xmlFreeDoc(doc);
}

static void put_strict(Ctx *x, GString *g, const V *v, gboolean strict) {
  const char *e = NULL, *s = v->t == SH_ERR ? v->s : to_str(x, v, &e);
  if (!strict || v->t != SH_STR) { g_string_append(g, s); return; }
  g_string_append_c(g, '"');
  for (; *s; s++) { if (*s == '"') g_string_append_c(g, '"'); g_string_append_c(g, *s); }
  g_string_append_c(g, '"');
}
FN(f_valuetotext) {
  OPT(1, f, 0);
  FAIL_IF(f != 0 && f != 1, E_VALUE);
  GString *g = g_string_new(NULL);
  put_strict(x, g, &a[0], f == 1);
  *o = v_s(x_take(x, g));
}
FN(f_arraytotext) {
  Arr *m = x_matrix(x, &a[0], o);
  if (!m) return;
  OPT(1, f, 0);
  FAIL_IF(f != 0 && f != 1, E_VALUE);
  GString *g = g_string_new(f ? "{" : "");
  for (int r = 0; r < m->rows && g->len < 40000; r++)
    for (int c = 0; c < m->cols; c++) {
      if (r || c) g_string_append(g, f ? c ? "," : ";" : ", ");
      put_strict(x, g, &AT(m, r, c), f == 1);
    }
  if (f) g_string_append_c(g, '}');
  *o = g->len > 32767 * 4 ? v_e(E_CALC) : v_s(g->str ? x_strndup(x, g->str, g->len) : "");
  g_string_free(g, TRUE);
}

static GRegex *regex(const char *pat, gboolean ci) {
  static GRegex *last;
  static char *key;
  static gboolean last_ci;
  if (key && last_ci == ci && !strcmp(key, pat)) return last;
  if (last) g_regex_unref(last);
  g_free(key);
  key = g_strdup(pat);
  last_ci = ci;
  last = g_regex_new(pat, G_REGEX_OPTIMIZE | (ci ? G_REGEX_CASELESS : 0), 0, NULL);
  return last;
}
static gboolean regex_args(Ctx *x, const V *pat, const V *ci, GRegex **re, V *o) {
  const char *p = fx_str(x, pat, o);
  double c = 0;
  if (!p || (ci && ci->t != V_MISS && !fx_num(x, ci, &c, o))) return FALSE;
  if (c != 0 && c != 1) { *o = v_e(E_VALUE); return FALSE; }
  if (!(*re = regex(p, c == 1))) { *o = v_e(E_VALUE); return FALSE; }
  return TRUE;
}
FN(f_regextest) {
  STR(0, s);
  GRegex *re;
  if (regex_args(x, &a[1], n > 2 ? &a[2] : NULL, &re, o)) *o = v_b(g_regex_match(re, s, 0, NULL));
}
FN(f_regexextract) {
  STR(0, s);
  GRegex *re;
  if (!regex_args(x, &a[1], n > 3 ? &a[3] : NULL, &re, o)) return;
  OPT(2, mode, 0);
  FAIL_IF(mode != 0 && mode != 1 && mode != 2, E_VALUE);
  GMatchInfo *mi = NULL;
  GPtrArray *l = g_ptr_array_new_with_free_func(g_free);
  if (g_regex_match(re, s, 0, &mi)) {
    if (mode == 2) {
      int cnt = g_match_info_get_match_count(mi);
      for (int i = cnt > 1 ? 1 : 0; i < cnt; i++) g_ptr_array_add(l, g_match_info_fetch(mi, i));
    } else while (g_match_info_matches(mi) && l->len < 100000) {
      g_ptr_array_add(l, g_match_info_fetch(mi, 0));
      if (mode == 0 || !g_match_info_next(mi, NULL)) break;
    }
  }
  if (!l->len) *o = v_e(E_NA);
  else {
    Arr *t = x_arr(x, mode == 2 ? 1 : l->len, mode == 2 ? l->len : 1);
    for (guint i = 0; i < l->len; i++) { const char *k = l->pdata[i] ? l->pdata[i] : ""; t->v[i] = v_s(x_strndup(x, k, strlen(k))); }
    *o = v_arr(t);
  }
  g_match_info_free(mi);
  g_ptr_array_unref(l);
}
static void put_replacement(GString *g, const char *r, GMatchInfo *mi) {
  for (; *r; r++) {
    if (*r != '$') { g_string_append_c(g, *r); continue; }
    gboolean br = r[1] == '{';
    if (r[1] == '$') { g_string_append_c(g, '$'); r++; }
    else if (r[1] == '&') { char *t = g_match_info_fetch(mi, 0); g_string_append(g, t ? t : ""); g_free(t); r++; }
    else if (g_ascii_isdigit(r[1 + br])) {
      int k = r[1 + br] - '0', len = 1;
      if (g_ascii_isdigit(r[2 + br]) && k * 10 + r[2 + br] - '0' < g_match_info_get_match_count(mi)) { k = k * 10 + r[2 + br] - '0'; len = 2; }
      char *t = g_match_info_fetch(mi, k);
      g_string_append(g, t ? t : "");
      g_free(t);
      r += br + len + (br && r[1 + br + len] == '}');
    } else g_string_append_c(g, '$');
  }
}
FN(f_regexreplace) {
  STR(0, s); STR(2, rep);
  GRegex *re;
  if (!regex_args(x, &a[1], n > 4 ? &a[4] : NULL, &re, o)) return;
  OPT(3, occ, 0);
  occ = trunc(occ);
  int total = 0, want = (int)CLAMP(occ, -1e9, 1e9), i = 0, from = 0;
  GMatchInfo *mi = NULL;
  if (want < 0) {
    for (g_regex_match(re, s, 0, &mi); g_match_info_matches(mi); g_match_info_next(mi, NULL)) total++;
    g_match_info_free(mi);
    want = total + want + 1;
    if (want <= 0) RET(v_s(s));
  }
  GString *g = g_string_new(NULL);
  for (g_regex_match(re, s, 0, &mi); g_match_info_matches(mi) && g->len < (1u << 20); g_match_info_next(mi, NULL)) {
    int b, e;
    if (!g_match_info_fetch_pos(mi, 0, &b, &e)) break;
    if (want && ++i != want) continue;
    g_string_append_len(g, s + from, b - from);
    put_replacement(g, rep, mi);
    from = e;
  }
  g_string_append(g, s + from);
  g_match_info_free(mi);
  FAIL_IF(g->len > 32767 * 4 && (g_string_free(g, TRUE), TRUE), E_VALUE);
  *o = v_s(x_take(x, g));
}

FN(f_trimrange) {
  OPT(1, rows, 3); OPT(2, cols, 3);
  FAIL_IF(rows < 0 || rows > 3 || cols < 0 || cols > 3, E_VALUE);
  Src s;
  if (!src_init(x, &a[0], &s, o)) return;
  int r1 = s.rows, r2 = -1, c1 = s.cols, c2 = -1;
  for (int r = 0; r < s.urows; r++)
    for (int c = 0; c < s.ucols; c++) {
      if (src_at(&s, r, c).t == SH_EMPTY) continue;
      r1 = MIN(r1, r); r2 = MAX(r2, r); c1 = MIN(c1, c); c2 = MAX(c2, c);
    }
  if (x->abort) return;
  FAIL_IF(r2 < 0, E_REF);
  if (!((int)rows & 1)) r1 = 0;
  if (!((int)rows & 2)) r2 = s.rows - 1;
  if (!((int)cols & 1)) c1 = 0;
  if (!((int)cols & 2)) c2 = s.cols - 1;
  if (a[0].t == V_REF) {
    const ShArea *q = &a[0].r->a[0];
    RET(x_ref(x, q->sheet, (ShRange){q->range.r1 + r1, q->range.c1 + c1, q->range.r1 + r2, q->range.c1 + c2}));
  }
  Arr *t = x_arr(x, r2 - r1 + 1, c2 - c1 + 1);
  for (int r = 0; r < t->rows; r++) for (int c = 0; c < t->cols; c++) AT(t, r, c) = src_at(&s, r + r1, c + c1);
  *o = v_arr(t);
}
FN(f_info) {
  STR(0, t);
  if (!g_ascii_strcasecmp(t, "numfile")) RET(v_n(x->book->sheets->len));
  if (!g_ascii_strcasecmp(t, "origin")) RET(v_s("$A:$A$1"));
  if (!g_ascii_strcasecmp(t, "osversion")) RET(v_s("Linux"));
  if (!g_ascii_strcasecmp(t, "recalc")) RET(v_s("Automatic"));
  if (!g_ascii_strcasecmp(t, "release")) RET(v_s("16.0"));
  if (!g_ascii_strcasecmp(t, "system")) RET(v_s("pcdos"));
  if (!g_ascii_strcasecmp(t, "directory")) RET(v_s(""));
  *o = v_e(!g_ascii_strcasecmp(t, "memavail") || !g_ascii_strcasecmp(t, "memused") || !g_ascii_strcasecmp(t, "totmem") ? E_NA : E_VALUE);
}

const FnDef fx_text2[] = {
  {"ASC", f_asc, 1, 1, "s"}, {"DBCS", f_dbcs, 1, 1, "s"}, {"JIS", f_dbcs, 1, 1, "s"}, {"PHONETIC", f_phonetic, 1, 1, "r"}, {"BAHTTEXT", f_bahttext, 1, 1, "s"},
  {"ENCODEURL", f_encodeurl, 1, 1, "s", FX_XLFN}, {"FILTERXML", f_filterxml, 2, 2, "s", FX_XLFN}, {"VALUETOTEXT", f_valuetotext, 1, 2, "s", FX_XLFN},
  {"ARRAYTOTEXT", f_arraytotext, 1, 2, "as", FX_XLFN}, {"REGEXTEST", f_regextest, 2, 3, "s", FX_XLFN}, {"REGEXEXTRACT", f_regexextract, 2, 4, "s", FX_XLFN | FX_DYN},
  {"REGEXREPLACE", f_regexreplace, 3, 5, "s", FX_XLFN}, {"TRIMRANGE", f_trimrange, 1, 3, "rss", FX_XLFN | FX_DYN}, {"INFO", f_info, 1, 1, "s"}, {NULL}};
