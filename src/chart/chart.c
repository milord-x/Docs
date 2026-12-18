#include "chart-priv.h"
#include "util.h"
#include "i18n.h"
#include <string.h>

gpointer ch_alloc(OdChart *c, gsize n) {
  gpointer p = g_malloc0(MAX(n, 1));
  c->arena = g_slist_prepend(c->arena, p);
  return p;
}

char *ch_strdup(OdChart *c, const char *s) {
  if (!s) return NULL;
  char *p = g_strdup(s);
  c->arena = g_slist_prepend(c->arena, p);
  return p;
}

void ch_data_clear(ChData *d) {
  for (int i = 0; i < d->n; i++) g_free(d->s[i]);
  g_free(d->s);
  g_free(d->v);
  d->s = NULL;
  d->v = NULL;
  d->n = 0;
  for (int k = 0; k < d->n_outer; k++) {
    for (int i = 0; i < d->outer[k].n; i++) g_free(d->outer[k].s[i]);
    g_free(d->outer[k].s);
  }
  g_free(d->outer);
  d->outer = NULL;
  d->n_outer = 0;
}

static void data_free(gpointer p) {
  ChData *d = p;
  ch_data_clear(d);
  g_free(d->ref);
  g_free(d->fmt);
  g_free(d);
}

ChData *ch_data_new(OdChart *c, int n) {
  ChData *d = g_new0(ChData, 1);
  d->n = n;
  d->s = g_new0(char *, n + 1);
  d->v = g_new(double, n + 1);
  for (int i = 0; i <= n; i++) d->v[i] = NAN;
  g_ptr_array_add(c->datas, d);
  return d;
}

OdChart *od_chart_parse(GBytes *xml, const OdChartTheme *theme, GError **error) {
  xmlDocPtr doc = od_xml_parse(xml);
  xmlNodePtr root = doc ? xmlDocGetRootElement(doc) : NULL;
  if (!root || !od_xml_is(root, "chartSpace")) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, _("Повреждённая диаграмма"));
    if (doc) xmlFreeDoc(doc);
    return NULL;
  }
  OdChart *c = g_new0(OdChart, 1);
  c->datas = g_ptr_array_new_with_free_func(data_free);
  static const char *const office[] = {"#000000", "#ffffff", "#44546a", "#e7e6e6", "#4472c4", "#ed7d31",
                                       "#a5a5a5", "#ffc000", "#5b9bd5", "#70ad47"};
  GdkRGBA *slots[] = {&c->dk1, &c->lt1, &c->dk2, &c->lt2, &c->accent[0], &c->accent[1], &c->accent[2],
                      &c->accent[3], &c->accent[4], &c->accent[5]};
  for (int i = 0; i < 10; i++) gdk_rgba_parse(slots[i], office[i]);
  if (theme) {
    c->dk1 = theme->dk1; c->lt1 = theme->lt1; c->dk2 = theme->dk2; c->lt2 = theme->lt2;
    memcpy(c->accent, theme->accent, sizeof c->accent);
  }
  c->major_font = g_intern_string(theme && theme->major_font ? theme->major_font : "Calibri");
  c->minor_font = g_intern_string(theme && theme->minor_font ? theme->minor_font : "Calibri");
  gboolean cx = root->ns && root->ns->href && strstr((const char *)root->ns->href, "chartex");
  gboolean ok = cx ? ch_parse_cx(c, root, error) : ch_parse(c, root, error);
  xmlFreeDoc(doc);
  if (!ok) { od_chart_free(c); return NULL; }
  if (c->cx) ch_cx_build(c);
  return c;
}

void od_chart_free(OdChart *c) {
  if (!c) return;
  ch_cx_free(c->cx);
  g_ptr_array_unref(c->datas);
  g_slist_free_full(c->arena, g_free);
  g_free(c);
}

void od_chart_set_background(OdChart *c, const GdkRGBA *fill, const GdkRGBA *border) {
  if (!c) return;
  if ((c->has_def_bg = fill != NULL)) c->def_bg = *fill;
  if ((c->has_def_border = border != NULL)) c->def_border = *border;
}

void od_chart_refresh(OdChart *c, OdChartResolve resolve, gpointer data) {
  if (!c || !resolve) return;
  for (guint i = 0; i < (c->cx ? c->cx->n_datas : c->datas->len); i++) {
    ChData *d = c->datas->pdata[i];
    if (!d->ref || !*d->ref || (d->n_outer && !d->flat)) continue;
    GPtrArray *texts = g_ptr_array_new_with_free_func(g_free);
    GArray *values = g_array_new(FALSE, FALSE, sizeof(double));
    char *fmt = NULL;
    if (resolve(d->ref, texts, values, &fmt, data)) {
      ch_data_clear(d);
      d->live = TRUE;
      if (fmt) { g_free(d->fmt); d->fmt = g_steal_pointer(&fmt); }
      d->n = MAX(texts->len, values->len);
      d->s = g_new0(char *, d->n + 1);
      d->v = g_new(double, d->n + 1);
      for (int k = 0; k <= d->n; k++) {
        d->v[k] = k < (int)values->len ? g_array_index(values, double, k) : NAN;
        if (!(fabs(d->v[k]) < 1e150)) d->v[k] = NAN;
        if (k < (int)texts->len && k < d->n) d->s[k] = g_strdup(texts->pdata[k]);
      }
    }
    g_free(fmt);
    g_ptr_array_unref(texts);
    g_array_unref(values);
  }
  if (c->cx) ch_cx_build(c);
}

static int remap_node(xmlNodePtr n, OdChartRemap remap, gpointer data) {
  int changed = 0;
  for (; n; n = n->next) {
    if (n->type != XML_ELEMENT_NODE) continue;
    if (!strcmp((const char *)n->name, "f")) {
      char *old = od_xml_text(n);
      char *ref = old && *old ? remap(old, data) : NULL;
      if (ref && strcmp(ref, old)) {
        xmlNodeSetContent(n, NULL);
        xmlNodeAddContent(n, (const xmlChar *)ref);
        changed++;
      }
      g_free(ref);
      g_free(old);
    } else changed += remap_node(n->children, remap, data);
  }
  return changed;
}

GBytes *od_chart_remap(GBytes *xml, OdChartRemap remap, gpointer data) {
  if (!remap) return NULL;
  xmlDocPtr doc = od_xml_parse(xml);
  if (!doc) return NULL;
  GBytes *out = remap_node(xmlDocGetRootElement(doc), remap, data) ? od_xml_dump(doc) : NULL;
  xmlFreeDoc(doc);
  return out;
}

static void rich_words(GString *o, const ChTitle *t) {
  GString *s = g_string_new(NULL);
  if (t->rich.n) for (int i = 0; i < t->rich.n; i++) g_string_append(s, t->rich.runs[i].text ? t->rich.runs[i].text : "");
  else if (t->data && t->data->n) g_string_append(s, t->data->s[0] ? t->data->s[0] : "");
  for (char *p = s->str; *p; p++) if (*p == '\n' || *p == '"') *p = ' ';
  if (s->len > 120) { g_string_truncate(s, g_utf8_find_prev_char(s->str, s->str + 120) - s->str); g_string_append(s, "…"); }
  g_string_append(o, s->str);
  g_string_free(s, TRUE);
}

static void axis_words(GString *o, const char *what, const ChAxis *a) {
  if (!a || !a->title.present || !(a->title.rich.n || a->title.data)) return;
  g_string_append_printf(o, ", %s \"", what);
  rich_words(o, &a->title);
  g_string_append_c(o, '"');
}

char *od_chart_describe(OdChart *c) {
  static const char *const kinds[] = {"column", "line", "area", "pie", "doughnut", "scatter", "bubble", "radar",
                                      "box and whisker", "treemap", "sunburst", "map"};
  static const char *const cx[] = {"", "waterfall", "funnel", "histogram", "box and whisker", "treemap", "sunburst", "map"};
  GString *o = g_string_new(NULL);
  if (c->cx) g_string_append(o, c->cx->n_ser && c->cx->ser[0]->pareto ? "pareto" : cx[c->cx->kind]);
  for (int i = 0; i < c->n_groups && !c->cx; i++) {
    const ChGroup *g = c->groups[i];
    const char *k = g->type == CH_BAR && g->horizontal ? "bar" : kinds[g->type];
    g_string_append_printf(o, "%s%s%s", i ? " + " : "", g->grouping == CH_GROUP_PERCENT ? "100% stacked " : g->grouping == CH_GROUP_STACKED ? "stacked " : "", k);
  }
  g_string_append(o, " chart");
  if (c->title.present) { g_string_append(o, " \""); rich_words(o, &c->title); g_string_append_c(o, '"'); }
  if (c->n_groups) { axis_words(o, "x axis", c->groups[0]->x); axis_words(o, "y axis", c->groups[0]->y); }
  int shown = 0, all = 0;
  for (int i = 0; i < c->n_groups; i++) all += c->groups[i]->n_ser;
  for (int i = 0; i < c->n_groups; i++)
    for (int k = 0; k < c->groups[i]->n_ser && shown < 8 && !(c->cx && (c->cx->kind == CX_WATERFALL || c->cx->kind == CX_BOX)); k++, shown++) {
      const ChSer *s = c->groups[i]->ser[k];
      g_string_append(o, shown ? "; " : ": ");
      if (s->name && s->name->n && s->name->s[0]) g_string_append_printf(o, "%.60s ", s->name->s[0]);
      else g_string_append_printf(o, "series %d ", shown + 1);
      if (s->val && s->val->ref) g_string_append_printf(o, "(%.80s)", s->val->ref);
      int lo = -1, hi = -1;
      for (int j = 0; s->val && j < s->val->n; j++) {
        double v = s->val->v[j];
        if (!isfinite(v)) continue;
        if (lo < 0 || v < s->val->v[lo]) lo = j;
        if (hi < 0 || v > s->val->v[hi]) hi = j;
      }
      for (int m = 0; m < 2 && lo >= 0; m++) {
        int j = m ? hi : lo;
        char num[40];
        g_ascii_formatd(num, sizeof num, "%.6g", s->val->v[j]);
        g_string_append_printf(o, " %s %s", m ? "max" : "min", num);
        if (s->cat && j < s->cat->n && s->cat->s[j]) g_string_append_printf(o, " at %.40s", s->cat->s[j]);
      }
    }
  if (c->cx)
    for (int i = 0; i < MIN(c->cx->n_ser, 8); i++) {
      const ChCxSer *s = c->cx->ser[i];
      g_string_append_printf(o, "; data %.80s", s->val && s->val->ref ? s->val->ref : "in the file");
      if (s->cat && s->cat->ref) g_string_append_printf(o, ", categories %.80s", s->cat->ref);
    }
  if (all > shown && !c->cx) g_string_append_printf(o, "; … %d more series", all - shown);
  for (int i = 0; i < c->n_groups && !c->cx; i++)
    if (c->groups[i]->n_ser && c->groups[i]->ser[0]->cat && c->groups[i]->ser[0]->cat->ref) {
      g_string_append_printf(o, "; categories %.80s", c->groups[i]->ser[0]->cat->ref);
      break;
    }
  char *v = g_utf8_make_valid(o->str, -1);
  g_string_free(o, TRUE);
  return v;
}
