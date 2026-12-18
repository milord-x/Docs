#include "mermaid-int.h"
#include <math.h>
#include <string.h>

enum { G_GANTT, G_JOURNEY, G_TIMELINE };
enum { T_DONE = 1, T_ACTIVE = 2, T_CRIT = 4, T_MILE = 8 };

typedef struct {
  MmText *label;
  char *id;
  int section, flags, score;
  double t0, t1;
  GPtrArray *who;
  GPtrArray *events;
  double x, y, w, h;
} Task;

typedef struct { MmText *label; double y0, y1, x0, x1; } Section;

struct MmGantt {
  int kind;
  MmText *title;
  GPtrArray *tasks, *sections, *actors;
  char *axis;
  double t0, t1, w, h, left, row, top, scale;
  double tick;
  char *tick_fmt;
};

static void task_free(gpointer p) {
  Task *t = p;
  mm_text_free(t->label);
  g_free(t->id);
  if (t->who) g_ptr_array_unref(t->who);
  if (t->events) g_ptr_array_unref(t->events);
  g_free(t);
}
static void section_free(gpointer p) { Section *s = p; mm_text_free(s->label); g_free(s); }

static gboolean parse_date(const char *fmt, const char *s, double *out) {
  int Y = 1970, M = 1, D = 1, h = 0, m = 0;
  double sec = 0;
  const char *p = s;
  while (*p == ' ') p++;
  for (const char *f = fmt; *f;) {
    int want = 0;
    if (!strncmp(f, "YYYY", 4)) want = 4;
    else if (!strncmp(f, "YY", 2)) want = 2;
    else if (!strncmp(f, "MM", 2) || !strncmp(f, "DD", 2) || !strncmp(f, "HH", 2) || !strncmp(f, "mm", 2) || !strncmp(f, "ss", 2)) want = 2;
    else if (*f == 'M' || *f == 'D' || *f == 'H' || *f == 'X' || *f == 'x') want = 1;
    if (!want) {
      if (*p != *f) return FALSE;
      p++;
      f++;
      continue;
    }
    if (*f == 'X' || *f == 'x') {
      char *e;
      double v = g_ascii_strtod(p, &e);
      if (e == p) return FALSE;
      *out = *f == 'x' ? v / 1000 : v;
      return isfinite(*out) && fabs(*out) < 1e12;
    }
    int max = want == 1 ? 2 : want, v = 0, n = 0;
    while (n < max && g_ascii_isdigit(p[n])) v = v * 10 + p[n++] - '0';
    if (!n) return FALSE;
    p += n;
    char c = *f;
    if (want == 4 || (c == 'Y' && want == 2)) Y = want == 2 ? 2000 + v : v;
    else if (c == 'M') M = v;
    else if (c == 'D') D = v;
    else if (c == 'H') h = v;
    else if (c == 'm') m = v;
    else if (c == 's') sec = v;
    f += want == 1 ? 1 : want;
  }
  while (*p == ' ') p++;
  if (*p || M < 1 || M > 12 || D < 1 || D > 31 || Y < 1 || Y > 9999 || h > 24 || m > 59) return FALSE;
  GDateTime *t = g_date_time_new_utc(Y, M, D, h, m, sec);
  if (!t) return FALSE;
  *out = (double)g_date_time_to_unix(t);
  g_date_time_unref(t);
  return TRUE;
}

static gboolean parse_dur(const char *s, double *out) {
  while (*s == ' ') s++;
  char *e;
  double v = g_ascii_strtod(s, &e);
  if (e == s || !isfinite(v) || v < 0 || v > 1e6) return FALSE;
  const char *u = e;
  double k;
  if (!strcmp(u, "ms")) k = .001;
  else if (!strcmp(u, "s")) k = 1;
  else if (!strcmp(u, "m")) k = 60;
  else if (!strcmp(u, "h")) k = 3600;
  else if (!strcmp(u, "d")) k = 86400;
  else if (!strcmp(u, "w")) k = 7 * 86400;
  else if (!strcmp(u, "M")) k = 30 * 86400;
  else if (!strcmp(u, "y")) k = 365 * 86400;
  else return FALSE;
  *out = v * k;
  return TRUE;
}

static Task *task_by_id(MmGantt *g, const char *id) {
  for (guint i = 0; i < g->tasks->len; i++) { Task *t = g->tasks->pdata[i]; if (t->id && !strcmp(t->id, id)) return t; }
  return NULL;
}

static gboolean gantt_task(MmGantt *g, const char *name, const char *meta, const char *fmt, double *last_end, int section) {
  Task *t = g_new0(Task, 1);
  t->label = mm_text(name, -1, FALSE, MM_BASE * .9);
  t->section = section;
  char **items = g_strsplit(meta, ",", 8);
  GPtrArray *rest = g_ptr_array_new();
  for (char **it = items; *it; it++) {
    char *v = g_strstrip(*it);
    if (!strcmp(v, "done")) t->flags |= T_DONE;
    else if (!strcmp(v, "active")) t->flags |= T_ACTIVE;
    else if (!strcmp(v, "crit")) t->flags |= T_CRIT;
    else if (!strcmp(v, "milestone")) t->flags |= T_MILE;
    else if (*v) g_ptr_array_add(rest, v);
  }
  gboolean ok = TRUE;
  const char *start = NULL, *end = NULL;
  if (rest->len == 1) end = rest->pdata[0];
  else if (rest->len == 2) { start = rest->pdata[0]; end = rest->pdata[1]; }
  else if (rest->len >= 3) { t->id = g_strdup(rest->pdata[0]); start = rest->pdata[1]; end = rest->pdata[2]; }
  t->t0 = *last_end;
  if (start) {
    if (g_str_has_prefix(start, "after ")) {
      char **ids = g_strsplit(start + 6, " ", 8);
      double m = -G_MAXDOUBLE;
      for (char **x = ids; *x; x++) { Task *o = **x ? task_by_id(g, *x) : NULL; if (o) m = MAX(m, o->t1); }
      g_strfreev(ids);
      t->t0 = m > -G_MAXDOUBLE ? m : *last_end;
    } else if (!parse_date(fmt, start, &t->t0)) {
      double d;
      if (rest->len == 2 && parse_dur(end, &d)) { t->id = g_strdup(start); t->t0 = *last_end; }
      else ok = FALSE;
    }
  }
  double d;
  if (!end) t->t1 = t->t0 + 86400;
  else if (parse_dur(end, &d)) t->t1 = t->t0 + d;
  else if (g_str_has_prefix(end, "until ")) { Task *o = task_by_id(g, g_strstrip((char *)end + 6)); t->t1 = o ? o->t0 : t->t0 + 86400; }
  else if (!parse_date(fmt, end, &t->t1)) ok = FALSE;
  if (t->t1 < t->t0) t->t1 = t->t0;
  g_ptr_array_unref(rest);
  g_strfreev(items);
  if (!ok) { task_free(t); return FALSE; }
  *last_end = t->t1;
  g_ptr_array_add(g->tasks, t);
  return TRUE;
}

static int score_of(const char *s) { int v = atoi(s); return CLAMP(v, 1, 5); }

MmGantt *mm_gantt_parse(MmSrc *s, int kind, MmErr *err) {
  MmGantt *g = g_new0(MmGantt, 1);
  MmLine *first = s->lines->pdata[0];
  g->kind = kind == MM_JOURNEY ? G_JOURNEY : g_str_has_prefix(first->s, "timeline") ? G_TIMELINE : G_GANTT;
  g->tasks = g_ptr_array_new_with_free_func(task_free);
  g->sections = g_ptr_array_new_with_free_func(section_free);
  g->actors = g_ptr_array_new_with_free_func((GDestroyNotify)mm_text_free);
  char *fmt = g_strdup("YYYY-MM-DD"), *title = s->title ? g_strdup(s->title) : NULL;
  GPtrArray *actor_names = g_ptr_array_new_with_free_func(g_free);
  double last = -1e18;
  int section = -1;
  for (guint i = 1; i < s->lines->len; i++) {
    MmLine *l = s->lines->pdata[i];
    const char *t = l->s;
    err->line = l->line;
    if (g_str_has_prefix(t, "title ")) { g_free(title); title = g_strdup(t + 6); continue; }
    if (g_str_has_prefix(t, "dateFormat ")) { g_free(fmt); fmt = g_strstrip(g_strdup(t + 11)); continue; }
    if (g_str_has_prefix(t, "axisFormat ")) { g_free(g->axis); g->axis = g_strstrip(g_strdup(t + 11)); continue; }
    if (g_str_has_prefix(t, "excludes") || g_str_has_prefix(t, "includes") || g_str_has_prefix(t, "todayMarker") ||
        g_str_has_prefix(t, "tickInterval") || g_str_has_prefix(t, "weekday") || g_str_has_prefix(t, "inclusiveEndDates") ||
        g_str_has_prefix(t, "topAxis") || g_str_has_prefix(t, "displayMode") || g_str_has_prefix(t, "accTitle") ||
        g_str_has_prefix(t, "accDescr") || g_str_has_prefix(t, "click ")) continue;
    if (g_str_has_prefix(t, "section ") || !strcmp(t, "section")) {
      if (g->sections->len >= 200) { err->why = OD_MERMAID_TOO_BIG; goto bad; }
      Section *sc = g_new0(Section, 1);
      sc->label = mm_text(t[7] ? t + 8 : "", -1, FALSE, MM_BASE * .9);
      g_ptr_array_add(g->sections, sc);
      section = g->sections->len - 1;
      continue;
    }
    if (g->tasks->len >= MM_MAX_ITEMS) { err->why = OD_MERMAID_TOO_BIG; goto bad; }
    if (g->kind == G_TIMELINE) {
      char **parts = g_strsplit(t, ":", 40);
      Task *k = NULL;
      if (*t == ':' && g->tasks->len) k = g->tasks->pdata[g->tasks->len - 1];
      else {
        k = g_new0(Task, 1);
        k->label = mm_text(g_strstrip(parts[0]), -1, FALSE, MM_BASE * .93);
        k->section = section;
        g_ptr_array_add(g->tasks, k);
      }
      if (!k->events) k->events = g_ptr_array_new_with_free_func((GDestroyNotify)mm_text_free);
      for (int p = 1; parts[p]; p++) if (*g_strstrip(parts[p]) && k->events->len < 30) g_ptr_array_add(k->events, mm_text(parts[p], -1, FALSE, MM_BASE * .86));
      g_strfreev(parts);
      continue;
    }
    const char *colon = strchr(t, ':');
    if (!colon) { err->why = OD_MERMAID_SYNTAX; goto bad; }
    char *name = g_strstrip(g_strndup(t, colon - t));
    if (g->kind == G_JOURNEY) {
      Task *k = g_new0(Task, 1);
      k->label = mm_text(name, -1, FALSE, MM_BASE * .9);
      k->section = section;
      const char *c2 = strchr(colon + 1, ':');
      k->score = score_of(colon + 1);
      k->who = g_ptr_array_new();
      if (c2) {
        char **who = g_strsplit(c2 + 1, ",", 20);
        for (char **w = who; *w; w++) {
          char *a = g_strstrip(*w);
          if (!*a) continue;
          int idx = -1;
          for (guint j = 0; j < actor_names->len; j++) if (!strcmp(actor_names->pdata[j], a)) idx = j;
          if (idx < 0 && actor_names->len < 12) { g_ptr_array_add(actor_names, g_strdup(a)); g_ptr_array_add(g->actors, mm_text(a, -1, FALSE, MM_BASE * .86)); idx = actor_names->len - 1; }
          if (idx >= 0) g_ptr_array_add(k->who, GINT_TO_POINTER(idx));
        }
        g_strfreev(who);
      }
      g_ptr_array_add(g->tasks, k);
    } else if (!gantt_task(g, name, colon + 1, fmt, &last, section)) { g_free(name); err->why = OD_MERMAID_SYNTAX; goto bad; }
    g_free(name);
  }
  err->line = 0;
  if (!g->tasks->len) { err->why = OD_MERMAID_EMPTY; goto bad; }
  if (title && *title) { char *b = g_markup_printf_escaped("<b>%s</b>", title); g->title = mm_text_markup(b, MM_BASE * 1.15); g_free(b); }
  g->top = g->title ? g->title->h + 14 : 0;
  if (g->kind == G_GANTT) {
    g->t0 = G_MAXDOUBLE;
    g->t1 = -G_MAXDOUBLE;
    for (guint i = 0; i < g->tasks->len; i++) { Task *t = g->tasks->pdata[i]; g->t0 = MIN(g->t0, t->t0); g->t1 = MAX(g->t1, t->t1); }
    if (g->t1 - g->t0 < 3600) g->t1 = g->t0 + 86400;
    g->left = 0;
    for (guint i = 0; i < g->sections->len; i++) g->left = MAX(g->left, ((Section *)g->sections->pdata[i])->label->w + 20);
    double maxlabel = 0;
    for (guint i = 0; i < g->tasks->len; i++) maxlabel = MAX(maxlabel, ((Task *)g->tasks->pdata[i])->label->w);
    double area = CLAMP(maxlabel * 3, 520, 900);
    g->scale = area / (g->t1 - g->t0);
    g->row = 26;
    static const double steps[] = {3600, 3 * 3600, 6 * 3600, 12 * 3600, 86400, 2 * 86400, 7 * 86400, 14 * 86400, 30.44 * 86400,
                                   91.3 * 86400, 182.6 * 86400, 365.25 * 86400, 2 * 365.25 * 86400, 5 * 365.25 * 86400, 10 * 365.25 * 86400};
    const char *f = g->axis ? g->axis : "%Y-%m-%d";
    MmText *probe = mm_text("2024-12-31", -1, FALSE, MM_BASE * .8);
    double lw = probe->w;
    mm_text_free(probe);
    if (g->axis) { GDateTime *d = g_date_time_new_utc(2024, 12, 28, 23, 59, 0); char *x = g_date_time_format(d, f); if (x) { MmText *p = mm_text(x, -1, FALSE, MM_BASE * .8); lw = p->w; mm_text_free(p); } g_free(x); g_date_time_unref(d); }
    g->tick = steps[G_N_ELEMENTS(steps) - 1];
    for (guint i = 0; i < G_N_ELEMENTS(steps); i++) if (steps[i] * g->scale > lw + 16) { g->tick = steps[i]; break; }
    g->tick_fmt = g_strdup(f);
    double y = g->top;
    int sec = -2;
    for (guint i = 0; i < g->tasks->len; i++) {
      Task *t = g->tasks->pdata[i];
      if (t->section != sec) {
        if (sec >= 0) ((Section *)g->sections->pdata[sec])->y1 = y;
        sec = t->section;
        if (sec >= 0) ((Section *)g->sections->pdata[sec])->y0 = y;
      }
      t->y = y;
      t->x = g->left + (t->t0 - g->t0) * g->scale;
      t->w = (t->t1 - t->t0) * g->scale;
      y += g->row;
    }
    if (sec >= 0) ((Section *)g->sections->pdata[sec])->y1 = y;
    g->h = y + 26;
    g->w = g->left + area + 10;
    for (guint i = 0; i < g->tasks->len; i++) {
      Task *t = g->tasks->pdata[i];
      if (t->label->w + 12 > t->w) g->w = MAX(g->w, t->x + t->w + 8 + t->label->w + 4);
    }
    if (g->title) g->w = MAX(g->w, g->title->w);
  } else if (g->kind == G_JOURNEY) {
    double cw = 0;
    for (guint i = 0; i < g->tasks->len; i++) cw = MAX(cw, MIN(((Task *)g->tasks->pdata[i])->label->w, 150) + 24);
    cw = MAX(cw, 110);
    double x = 0, ah = 0;
    for (guint i = 0; i < g->actors->len; i++) ah += ((MmText *)g->actors->pdata[i])->h + 4;
    g->left = 0;
    for (guint i = 0; i < g->actors->len; i++) g->left = MAX(g->left, ((MmText *)g->actors->pdata[i])->w + 30);
    x = g->left;
    int sec = -2;
    for (guint i = 0; i < g->tasks->len; i++) {
      Task *t = g->tasks->pdata[i];
      if (t->section != sec) {
        if (sec >= 0) ((Section *)g->sections->pdata[sec])->x1 = x - 6;
        sec = t->section;
        if (sec >= 0) ((Section *)g->sections->pdata[sec])->x0 = x;
      }
      t->x = x;
      t->w = cw;
      x += cw + 10;
    }
    if (sec >= 0) ((Section *)g->sections->pdata[sec])->x1 = x - 10;
    g->w = MAX(x, g->title ? g->title->w : 0) + 4;
    g->row = 0;
    for (guint i = 0; i < g->tasks->len; i++) g->row = MAX(g->row, ((Task *)g->tasks->pdata[i])->label->h + 16);
    g->h = g->top + 30 + g->row + 10 + 5 * 22 + 20 + MAX(ah - 4 * 22, 0);
  } else {
    double x = 0, colw = 0, evh = 0;
    for (guint i = 0; i < g->tasks->len; i++) {
      Task *t = g->tasks->pdata[i];
      double w = t->label->w + 24, h = 0;
      for (guint j = 0; t->events && j < t->events->len; j++) { MmText *e = t->events->pdata[j]; w = MAX(w, e->w + 20); h += e->h + 14; }
      colw = MAX(colw, MIN(w, 220));
      evh = MAX(evh, h);
    }
    for (guint i = 0; i < g->tasks->len; i++) { Task *t = g->tasks->pdata[i]; t->x = x; t->w = colw; x += colw + 14; }
    g->row = 0;
    for (guint i = 0; i < g->tasks->len; i++) g->row = MAX(g->row, ((Task *)g->tasks->pdata[i])->label->h + 16);
    gboolean secs = g->sections->len > 0;
    g->left = secs ? 30 : 0;
    g->w = MAX(x, g->title ? g->title->w : 0) + 4;
    g->h = g->top + g->left + g->row + 30 + evh + 10;
    int sec = -2;
    for (guint i = 0; i < g->tasks->len; i++) {
      Task *t = g->tasks->pdata[i];
      if (t->section != sec) {
        if (sec >= 0) ((Section *)g->sections->pdata[sec])->x1 = t->x - 14;
        sec = t->section;
        if (sec >= 0) ((Section *)g->sections->pdata[sec])->x0 = t->x;
      }
    }
    if (sec >= 0) ((Section *)g->sections->pdata[sec])->x1 = x - 14;
  }
  g_free(fmt);
  g_free(title);
  g_ptr_array_unref(actor_names);
  return g;
bad:
  g_free(fmt);
  g_free(title);
  g_ptr_array_unref(actor_names);
  mm_gantt_free(g);
  return NULL;
}

void mm_gantt_size(MmGantt *g, double *w, double *h) { *w = g->w; *h = g->h; }

static void face(cairo_t *cr, double x, double y, int score, guint32 fill, guint32 ink) {
  cairo_new_sub_path(cr);
  cairo_arc(cr, x, y, 11, 0, 2 * G_PI);
  mm_set(cr, fill, 1);
  cairo_fill_preserve(cr);
  mm_set(cr, ink, 1);
  cairo_set_line_width(cr, 1.2);
  cairo_stroke(cr);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x - 4, y - 3, 1.3, 0, 2 * G_PI);
  cairo_new_sub_path(cr);
  cairo_arc(cr, x + 4, y - 3, 1.3, 0, 2 * G_PI);
  cairo_fill(cr);
  if (score >= 4) { cairo_arc(cr, x, y + 1, 5, .2 * G_PI, .8 * G_PI); }
  else if (score <= 2) { cairo_arc(cr, x, y + 8, 5, 1.2 * G_PI, 1.8 * G_PI); }
  else { cairo_move_to(cr, x - 4, y + 4.5); cairo_line_to(cr, x + 4, y + 4.5); }
  cairo_stroke(cr);
}

void mm_gantt_draw(MmGantt *g, cairo_t *cr, const MmInk *k) {
  guint32 ink = mm_c(k, MM_INK), soft = mm_c(k, MM_SOFT);
  int nc;
  const guint32 *col = mm_series(&nc);
  if (g->title) mm_text_draw(cr, g->title, g->w / 2, g->title->h / 2, ink);
  if (g->kind == G_GANTT) {
    double bottom = g->h - 26, x1 = g->w - 10;
    for (guint i = 0; i < g->sections->len; i++) {
      Section *s = g->sections->pdata[i];
      if (s->y1 <= s->y0) continue;
      cairo_rectangle(cr, 0, s->y0, g->w, s->y1 - s->y0);
      mm_set(cr, mm_c(k, i & 1 ? MM_GROUP : MM_BOX), 1);
      cairo_fill(cr);
      mm_text_draw_at(cr, s->label, 8, (s->y0 + s->y1) / 2 - s->label->h / 2, ink, 0);
    }
    GDateTime *start = g_date_time_new_from_unix_utc((gint64)g->t0);
    double t = g->t0;
    if (start) {
      gint64 day = (gint64)floor(g->t0 / 86400) * 86400;
      t = g->tick >= 86400 ? (double)day : floor(g->t0 / g->tick) * g->tick;
      if (t < g->t0) t += g->tick >= 86400 ? 86400 * ceil((g->t0 - t) / 86400) : g->tick;
      g_date_time_unref(start);
    }
    cairo_set_line_width(cr, 1);
    for (int n = 0; t <= g->t1 + 1 && n < 400; n++, t += g->tick) {
      double x = g->left + (t - g->t0) * g->scale;
      cairo_move_to(cr, x, g->top);
      cairo_line_to(cr, x, bottom);
      mm_set(cr, mm_c(k, 0x2a2a2a), 1);
      cairo_stroke(cr);
      GDateTime *d = g_date_time_new_from_unix_utc((gint64)t);
      char *s = d ? g_date_time_format(d, g->tick_fmt) : NULL;
      if (s) { MmText *l = mm_text(s, -1, FALSE, MM_BASE * .8); mm_text_draw(cr, l, x, bottom + 12, soft); mm_text_free(l); }
      g_free(s);
      if (d) g_date_time_unref(d);
    }
    (void)x1;
    for (guint i = 0; i < g->tasks->len; i++) {
      Task *k2 = g->tasks->pdata[i];
      double y = k2->y + 4, h = g->row - 8;
      guint32 c = mm_c(k, col[0]);
      if (k2->flags & T_CRIT) c = mm_c(k, col[3]);
      if (k2->flags & T_DONE) c = mm_c(k, 0x5a5a5a);
      if (k2->flags & T_MILE) {
        double cx = k2->x + k2->w / 2, cy = y + h / 2, r = h / 2 + 1;
        cairo_move_to(cr, cx, cy - r); cairo_line_to(cr, cx + r, cy); cairo_line_to(cr, cx, cy + r); cairo_line_to(cr, cx - r, cy); cairo_close_path(cr);
        mm_set(cr, c, 1);
        cairo_fill(cr);
        mm_text_draw_at(cr, k2->label, cx + r + 6, cy - k2->label->h / 2, ink, 0);
        continue;
      }
      mm_round_rect(cr, k2->x, y, MAX(k2->w, 2), h, 3);
      if (k2->flags & T_ACTIVE) {
        mm_set(cr, c, .35);
        cairo_fill_preserve(cr);
        mm_set(cr, c, 1);
        cairo_set_line_width(cr, 1.4);
        cairo_stroke(cr);
      } else { mm_set(cr, c, 1); cairo_fill(cr); }
      if (k2->label->w + 12 <= k2->w) mm_text_draw(cr, k2->label, k2->x + k2->w / 2, y + h / 2, k2->flags & T_ACTIVE ? ink : mm_on(c));
      else mm_text_draw_at(cr, k2->label, k2->x + k2->w + 8, y + h / 2 - k2->label->h / 2, ink, 0);
    }
    return;
  }
  if (g->kind == G_JOURNEY) {
    double y0 = g->top;
    for (guint i = 0; i < g->sections->len; i++) {
      Section *s = g->sections->pdata[i];
      if (s->x1 <= s->x0) continue;
      guint32 c = mm_c(k, col[i % nc]);
      mm_round_rect(cr, s->x0, y0, s->x1 - s->x0, 24, 4);
      mm_set(cr, c, 1);
      cairo_fill(cr);
      mm_text_draw(cr, s->label, (s->x0 + s->x1) / 2, y0 + 12, mm_on(c));
    }
    double ty = y0 + 30, fy = ty + g->row + 10;
    for (guint i = 0; i < g->actors->len; i++) {
      MmText *a = g->actors->pdata[i];
      double y = fy + 10 + i * (a->h + 4);
      cairo_new_sub_path(cr);
      cairo_arc(cr, 8, y + a->h / 2, 5, 0, 2 * G_PI);
      mm_set(cr, mm_c(k, col[(i + 4) % nc]), 1);
      cairo_fill(cr);
      mm_text_draw_at(cr, a, 18, y, soft, 0);
    }
    for (guint i = 0; i < g->tasks->len; i++) {
      Task *t = g->tasks->pdata[i];
      guint32 c = mm_c(k, col[(t->section < 0 ? 0 : t->section) % nc]);
      mm_round_rect(cr, t->x, ty, t->w, g->row, 4);
      mm_set(cr, mm_c(k, MM_FILL), 1);
      cairo_fill_preserve(cr);
      mm_set(cr, c, 1);
      cairo_set_line_width(cr, 1.4);
      cairo_stroke(cr);
      mm_text_draw(cr, t->label, t->x + t->w / 2, ty + g->row / 2, ink);
      double cx = t->x + t->w / 2, fyy = fy + (5 - t->score) * 22 + 12;
      cairo_save(cr);
      double d[] = {3, 3};
      cairo_set_dash(cr, d, 2, 0);
      cairo_set_line_width(cr, 1);
      cairo_move_to(cr, cx, ty + g->row);
      cairo_line_to(cr, cx, g->h - 4);
      mm_set(cr, mm_c(k, MM_GROUPE), 1);
      cairo_stroke(cr);
      cairo_restore(cr);
      static const guint32 moods[] = {0xe5626f, 0xe5626f, 0xf2a43b, 0x45c08a, 0x45c08a};
      face(cr, cx, fyy, t->score, mm_c(k, moods[t->score - 1]), mm_c(k, 0x141414));
      for (guint j = 0; t->who && j < t->who->len; j++) {
        int a = GPOINTER_TO_INT(t->who->pdata[j]);
        cairo_new_sub_path(cr);
        cairo_arc(cr, t->x + 10 + j * 12, ty + g->row - 2, 4.5, 0, 2 * G_PI);
        mm_set(cr, mm_c(k, col[(a + 4) % nc]), 1);
        cairo_fill_preserve(cr);
        mm_set(cr, k->ground, 1);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
      }
    }
    return;
  }
  double y = g->top;
  for (guint i = 0; i < g->sections->len; i++) {
    Section *s = g->sections->pdata[i];
    if (s->x1 <= s->x0) continue;
    guint32 c = mm_c(k, col[i % nc]);
    mm_round_rect(cr, s->x0, y, s->x1 - s->x0, 24, 4);
    mm_set(cr, c, 1);
    cairo_fill(cr);
    mm_text_draw(cr, s->label, (s->x0 + s->x1) / 2, y + 12, mm_on(c));
  }
  y += g->left;
  double line_y = y + g->row + 14;
  cairo_set_line_width(cr, 2);
  cairo_move_to(cr, 0, line_y);
  cairo_line_to(cr, g->w - 4, line_y);
  mm_set(cr, mm_c(k, MM_LINE), 1);
  cairo_stroke(cr);
  mm_arrow_head(cr, g->w - 2, line_y, 1, 0, 10, 1);
  for (guint i = 0; i < g->tasks->len; i++) {
    Task *t = g->tasks->pdata[i];
    guint32 c = mm_c(k, col[(g->sections->len ? MAX(t->section, 0) : (int)i) % nc]);
    mm_round_rect(cr, t->x, y, t->w, g->row, 5);
    mm_set(cr, c, 1);
    cairo_fill(cr);
    mm_text_draw(cr, t->label, t->x + t->w / 2, y + g->row / 2, mm_on(c));
    double cx = t->x + t->w / 2;
    cairo_new_sub_path(cr);
    cairo_arc(cr, cx, line_y, 5, 0, 2 * G_PI);
    mm_set(cr, c, 1);
    cairo_fill(cr);
    double ey = line_y + 16;
    for (guint j = 0; t->events && j < t->events->len; j++) {
      MmText *e = t->events->pdata[j];
      double h = e->h + 10;
      cairo_set_line_width(cr, 1);
      cairo_move_to(cr, cx, ey - 6);
      cairo_line_to(cr, cx, ey);
      mm_set(cr, mm_c(k, MM_GROUPE), 1);
      cairo_stroke(cr);
      mm_round_rect(cr, t->x + 4, ey, t->w - 8, h, 4);
      mm_set(cr, mm_c(k, MM_FILL), 1);
      cairo_fill_preserve(cr);
      mm_set(cr, c, 1);
      cairo_stroke(cr);
      mm_text_draw(cr, e, cx, ey + h / 2, ink);
      ey += h + 4;
    }
  }
}

void mm_gantt_free(MmGantt *g) {
  if (!g) return;
  mm_text_free(g->title);
  g_ptr_array_unref(g->tasks);
  g_ptr_array_unref(g->sections);
  g_ptr_array_unref(g->actors);
  g_free(g->axis);
  g_free(g->tick_fmt);
  g_free(g);
}

enum { MS_PLAIN, MS_SQUARE, MS_ROUND, MS_CIRCLE, MS_BANG, MS_CLOUD, MS_HEX };

typedef struct MNode {
  MmText *label;
  int shape, depth, branch, indent;
  struct MNode *parent;
  GPtrArray *kids;
  double x, y, w, h, span;
  int side;
} MNode;

struct MmMind {
  MNode *root;
  GPtrArray *all;
  double w, h;
};

static void mnode_free(gpointer p) { MNode *n = p; mm_text_free(n->label); if (n->kids) g_ptr_array_unref(n->kids); g_free(n); }

static MNode *mind_node(const char *s) {
  MNode *n = g_new0(MNode, 1);
  n->kids = g_ptr_array_new();
  static const struct { const char *o, *c; int shape; } sh[] = {{"((", "))", MS_CIRCLE}, {"))", "((", MS_BANG}, {")", "(", MS_CLOUD},
                                                                  {"{{", "}}", MS_HEX}, {"[", "]", MS_SQUARE}, {"(", ")", MS_ROUND}};
  const char *id_end = s;
  while (*id_end && !strchr("[({)", *id_end)) id_end++;
  const char *text = s;
  int len = strlen(s);
  for (guint i = 0; i < G_N_ELEMENTS(sh) && *id_end; i++) {
    size_t ol = strlen(sh[i].o), cl = strlen(sh[i].c);
    if (strncmp(id_end, sh[i].o, ol)) continue;
    size_t rest = strlen(id_end + ol);
    if (rest < cl || strcmp(id_end + ol + rest - cl, sh[i].c)) continue;
    text = id_end + ol;
    len = rest - cl;
    n->shape = sh[i].shape;
    break;
  }
  gboolean md;
  char *t = mm_unquote(text, len, &md);
  n->label = mm_text(t, -1, md, MM_BASE * .93);
  g_free(t);
  return n;
}

static void mind_measure(MNode *n) {
  double tw = n->label->w, th = n->label->h;
  if (n->depth == 0) { n->w = MAX(hypot(tw, th) + 26, 70); n->h = n->shape == MS_CIRCLE || n->shape == MS_PLAIN ? n->w : th + 26; if (n->shape != MS_CIRCLE && n->shape != MS_PLAIN) n->w = tw + 36; }
  else if (n->shape == MS_CIRCLE) n->w = n->h = hypot(tw, th) + 16;
  else { n->w = tw + (n->depth == 1 || n->shape != MS_PLAIN ? 26 : 10); n->h = th + (n->depth == 1 || n->shape != MS_PLAIN ? 14 : 8); }
  for (guint i = 0; i < n->kids->len; i++) mind_measure(n->kids->pdata[i]);
}

static double mind_span(MNode *n) {
  double s = 0;
  for (guint i = 0; i < n->kids->len; i++) s += mind_span(n->kids->pdata[i]) + (i ? 8 : 0);
  n->span = MAX(s, n->h);
  return n->span;
}

static void mind_place(MNode *n, double x, double top, int side) {
  n->side = side;
  n->y = top + n->span / 2;
  n->x = x + side * n->w / 2;
  double kids = 0;
  for (guint i = 0; i < n->kids->len; i++) kids += ((MNode *)n->kids->pdata[i])->span + (i ? 8 : 0);
  double y = n->y - kids / 2;
  for (guint i = 0; i < n->kids->len; i++) {
    MNode *c = n->kids->pdata[i];
    mind_place(c, x + side * (n->w + 40), y, side);
    y += c->span + 8;
  }
}

MmMind *mm_mind_parse(MmSrc *s, MmErr *err) {
  MmMind *m = g_new0(MmMind, 1);
  m->all = g_ptr_array_new_with_free_func(mnode_free);
  MNode *last = NULL;
  for (guint i = 1; i < s->lines->len; i++) {
    MmLine *l = s->lines->pdata[i];
    if (g_str_has_prefix(l->s, "::icon(") || g_str_has_prefix(l->s, ":::")) continue;
    if (m->all->len >= MM_MAX_NODES) { err->why = OD_MERMAID_TOO_BIG; goto bad; }
    MNode *n = mind_node(l->s);
    n->indent = l->indent;
    g_ptr_array_add(m->all, n);
    if (!m->root) { m->root = n; last = n; continue; }
    MNode *p = last;
    while (p && p != m->root && p->indent >= n->indent) p = p->parent;
    if (!p) p = m->root;
    if (p == m->root && n->indent <= m->root->indent) { err->line = l->line; err->why = OD_MERMAID_SYNTAX; goto bad; }
    if (p->depth >= MM_MAX_DEPTH) { err->why = OD_MERMAID_TOO_BIG; goto bad; }
    n->parent = p;
    n->depth = p->depth + 1;
    n->branch = n->depth == 1 ? (int)p->kids->len : p->branch;
    g_ptr_array_add(p->kids, n);
    last = n;
  }
  if (!m->root) { err->why = OD_MERMAID_EMPTY; goto bad; }
  mind_measure(m->root);
  MNode *r = m->root;
  double total = 0;
  for (guint i = 0; i < r->kids->len; i++) total += mind_span(r->kids->pdata[i]);
  GPtrArray *right = g_ptr_array_new(), *left = g_ptr_array_new();
  double acc = 0;
  for (guint i = 0; i < r->kids->len; i++) {
    MNode *c = r->kids->pdata[i];
    if (acc < total / 2 || r->kids->len < 3) { g_ptr_array_add(right, c); acc += c->span; }
    else g_ptr_array_add(left, c);
  }
  double hr = 0, hl = 0;
  for (guint i = 0; i < right->len; i++) hr += ((MNode *)right->pdata[i])->span + (i ? 14 : 0);
  for (guint i = 0; i < left->len; i++) hl += ((MNode *)left->pdata[i])->span + (i ? 14 : 0);
  double H = MAX(MAX(hr, hl), r->h);
  r->x = 0;
  r->y = H / 2;
  for (int side = -1; side <= 1; side += 2) {
    GPtrArray *a = side > 0 ? right : left;
    double h = side > 0 ? hr : hl, y = r->y - h / 2;
    for (guint i = 0; i < a->len; i++) {
      MNode *c = a->pdata[i];
      mind_place(c, r->x + side * (r->w / 2 + 50), y, side);
      y += c->span + 14;
    }
  }
  g_ptr_array_unref(right);
  g_ptr_array_unref(left);
  double x0 = G_MAXDOUBLE, x1 = -G_MAXDOUBLE, y0 = G_MAXDOUBLE, y1 = -G_MAXDOUBLE;
  for (guint i = 0; i < m->all->len; i++) {
    MNode *n = m->all->pdata[i];
    x0 = MIN(x0, n->x - n->w / 2); x1 = MAX(x1, n->x + n->w / 2);
    y0 = MIN(y0, n->y - n->h / 2); y1 = MAX(y1, n->y + n->h / 2);
  }
  for (guint i = 0; i < m->all->len; i++) { MNode *n = m->all->pdata[i]; n->x -= x0 - 4; n->y -= y0 - 4; }
  m->w = x1 - x0 + 8;
  m->h = y1 - y0 + 8;
  return m;
bad:
  mm_mind_free(m);
  return NULL;
}

void mm_mind_size(MmMind *m, double *w, double *h) { *w = m->w; *h = m->h; }

static void mind_shape(cairo_t *cr, MNode *n) {
  double x = n->x - n->w / 2, y = n->y - n->h / 2;
  switch (n->shape) {
  case MS_SQUARE: cairo_rectangle(cr, x, y, n->w, n->h); break;
  case MS_CIRCLE: cairo_new_sub_path(cr); cairo_arc(cr, n->x, n->y, n->w / 2, 0, 2 * G_PI); break;
  case MS_HEX: { double s = n->h / 3; cairo_move_to(cr, x + s, y); cairo_line_to(cr, x + n->w - s, y); cairo_line_to(cr, x + n->w, n->y);
    cairo_line_to(cr, x + n->w - s, y + n->h); cairo_line_to(cr, x + s, y + n->h); cairo_line_to(cr, x, n->y); cairo_close_path(cr); break; }
  case MS_BANG: case MS_CLOUD: {
    int bumps = MAX(6, (int)(n->w / 18));
    cairo_new_sub_path(cr);
    for (int i = 0; i <= bumps; i++) {
      double a = 2 * G_PI * i / bumps;
      double rx = n->w / 2, ry = n->h / 2, f = n->shape == MS_BANG ? (i & 1 ? .82 : 1.08) : 1;
      if (n->shape == MS_CLOUD) { cairo_arc(cr, n->x + rx * .86 * cos(a), n->y + ry * .8 * sin(a), MIN(rx, ry) * .42, 0, 2 * G_PI); cairo_new_sub_path(cr); }
      else if (i == 0) cairo_move_to(cr, n->x + rx * f * cos(a), n->y + ry * f * sin(a));
      else cairo_line_to(cr, n->x + rx * f * cos(a), n->y + ry * f * sin(a));
    }
    if (n->shape == MS_CLOUD) { cairo_new_sub_path(cr); cairo_rectangle(cr, x + n->w * .18, y + n->h * .2, n->w * .64, n->h * .6); }
    else cairo_close_path(cr);
    break; }
  default: mm_round_rect(cr, x, y, n->w, n->h, MIN(n->h / 2, 10));
  }
}

void mm_mind_draw(MmMind *m, cairo_t *cr, const MmInk *k) {
  int nc;
  const guint32 *col = mm_series(&nc);
  for (guint i = 0; i < m->all->len; i++) {
    MNode *n = m->all->pdata[i];
    if (!n->parent) continue;
    MNode *p = n->parent;
    double sx = p->x + n->side * p->w / 2, sy = p->y, ex = n->x - n->side * n->w / 2, ey = n->y;
    if (n->depth >= 2 && n->shape == MS_PLAIN) ey = n->y + n->h / 2;
    if (p->depth >= 2 && p->shape == MS_PLAIN) sy = p->y + p->h / 2;
    if (!p->parent) { sx = p->x + n->side * p->w / 2 * .8; }
    double mx = (sx + ex) / 2;
    cairo_move_to(cr, sx, sy);
    cairo_curve_to(cr, mx, sy, mx, ey, ex, ey);
    mm_set(cr, mm_c(k, col[n->branch % nc]), 1);
    cairo_set_line_width(cr, MAX(1.3, 4.2 - n->depth * .9));
    cairo_stroke(cr);
  }
  for (guint i = 0; i < m->all->len; i++) {
    MNode *n = m->all->pdata[i];
    guint32 c = n->depth ? mm_c(k, col[n->branch % nc]) : mm_c(k, MM_EDGE);
    if (n->depth <= 1 || n->shape != MS_PLAIN) {
      mind_shape(cr, n);
      if (n->depth <= 1) { mm_set(cr, c, 1); cairo_fill(cr); mm_text_draw(cr, n->label, n->x, n->y, mm_on(c)); }
      else {
        mm_set(cr, mm_c(k, MM_FILL), 1);
        cairo_fill_preserve(cr);
        mm_set(cr, c, 1);
        cairo_set_line_width(cr, 1.3);
        cairo_stroke(cr);
        mm_text_draw(cr, n->label, n->x, n->y, mm_c(k, MM_INK));
      }
    } else {
      mm_text_draw(cr, n->label, n->x, n->y - 1, mm_c(k, MM_INK));
      cairo_move_to(cr, n->x - n->w / 2, n->y + n->h / 2);
      cairo_line_to(cr, n->x + n->w / 2, n->y + n->h / 2);
      mm_set(cr, c, 1);
      cairo_set_line_width(cr, 1.6);
      cairo_stroke(cr);
    }
  }
}

void mm_mind_free(MmMind *m) {
  if (!m) return;
  g_ptr_array_unref(m->all);
  g_free(m);
}
