#include "mermaid-int.h"
#include <math.h>
#include <string.h>

enum { EV_MSG, EV_NOTE, EV_OPEN, EV_ELSE, EV_END, EV_ACT, EV_DEACT };
enum { HD_NONE, HD_ARROW, HD_CROSS, HD_ASYNC };

typedef struct {
  char *id;
  MmText *label;
  gboolean actor;
  double x, w, h;
  int box;
} Part;

typedef struct {
  int kind;
  int a, b;
  MmText *text;
  int head, tail;
  gboolean dotted, act_b, deact_a;
  int side;
  char *word;
  guint32 color;
  gboolean has_color;
  int num;
  double y, y2, x0, x1;
} Ev;

typedef struct { MmText *label; guint32 color; gboolean has_color; int first, last; } Box;
typedef struct { int p; double y0, y1; int depth; } Act;

struct MmSeq {
  GPtrArray *parts, *evs, *boxes;
  GArray *acts;
  GHashTable *ids;
  double w, h, top, box_h, pad;
  gboolean numbers;
};

static void part_free(gpointer p) { Part *x = p; g_free(x->id); mm_text_free(x->label); g_free(x); }
static void ev_free(gpointer p) { Ev *e = p; mm_text_free(e->text); g_free(e->word); g_free(e); }
static void box_free(gpointer p) { Box *b = p; mm_text_free(b->label); g_free(b); }

static Part *P(MmSeq *q, int i) { return q->parts->pdata[i]; }
static Ev *EVT(MmSeq *q, int i) { return q->evs->pdata[i]; }

static int part_get(MmSeq *q, const char *id, int len, MmErr *err) {
  while (len > 0 && id[len - 1] == ' ') len--;
  while (len > 0 && *id == ' ') { id++; len--; }
  if (len <= 0) { err->why = OD_MERMAID_SYNTAX; return -1; }
  char *k = g_strndup(id, len);
  int i = GPOINTER_TO_INT(g_hash_table_lookup(q->ids, k)) - 1;
  if (i >= 0) { g_free(k); return i; }
  if (q->parts->len >= 60) { g_free(k); err->why = OD_MERMAID_TOO_BIG; return -1; }
  Part *p = g_new0(Part, 1);
  p->id = k;
  p->box = -1;
  g_ptr_array_add(q->parts, p);
  g_hash_table_insert(q->ids, g_strdup(k), GINT_TO_POINTER(q->parts->len));
  return q->parts->len - 1;
}

static Ev *ev_add(MmSeq *q, int kind, MmErr *err) {
  if (q->evs->len >= MM_MAX_ITEMS) { err->why = OD_MERMAID_TOO_BIG; return NULL; }
  Ev *e = g_new0(Ev, 1);
  e->kind = kind;
  e->a = e->b = -1;
  g_ptr_array_add(q->evs, e);
  return e;
}

static gboolean word(const char *s, const char *w) {
  size_t n = strlen(w);
  return !strncmp(s, w, n) && (!s[n] || s[n] == ' ');
}

static const char *after(const char *s, size_t n) { s += n; while (*s == ' ') s++; return s; }

static gboolean message(MmSeq *q, const char *s, MmErr *err) {
  static const struct { const char *t; int head, tail; gboolean dot; } arrows[] = {
    {"<<-->>", HD_ARROW, HD_ARROW, TRUE}, {"<<->>", HD_ARROW, HD_ARROW, FALSE}, {"-->>", HD_ARROW, 0, TRUE}, {"->>", HD_ARROW, 0, FALSE},
    {"--x", HD_CROSS, 0, TRUE}, {"-x", HD_CROSS, 0, FALSE}, {"--)", HD_ASYNC, 0, TRUE}, {"-)", HD_ASYNC, 0, FALSE},
    {"-->", HD_NONE, 0, TRUE}, {"->", HD_NONE, 0, FALSE}};
  const char *colon = strchr(s, ':');
  const char *lim = colon ? colon : s + strlen(s);
  for (const char *p = s; p < lim; p++) {
    if (*p != '-' && *p != '<') continue;
    for (guint i = 0; i < G_N_ELEMENTS(arrows); i++) {
      size_t n = strlen(arrows[i].t);
      if (strncmp(p, arrows[i].t, n)) continue;
      const char *r = p + n;
      gboolean act = FALSE, deact = FALSE;
      if (*r == '+') { act = TRUE; r++; } else if (*r == '-') { deact = TRUE; r++; }
      int a = part_get(q, s, p - s, err);
      int b = a >= 0 ? part_get(q, r, lim - r, err) : -1;
      if (a < 0 || b < 0) return FALSE;
      Ev *e = ev_add(q, EV_MSG, err);
      if (!e) return FALSE;
      e->a = a;
      e->b = b;
      e->head = arrows[i].head;
      e->tail = arrows[i].tail;
      e->dotted = arrows[i].dot;
      e->act_b = act;
      e->deact_a = deact;
      e->text = mm_text(colon ? after(colon, 1) : "", -1, FALSE, MM_BASE * .93);
      return TRUE;
    }
  }
  return FALSE;
}

MmSeq *mm_seq_parse(MmSrc *s, MmErr *err) {
  MmSeq *q = g_new0(MmSeq, 1);
  q->parts = g_ptr_array_new_with_free_func(part_free);
  q->evs = g_ptr_array_new_with_free_func(ev_free);
  q->boxes = g_ptr_array_new_with_free_func(box_free);
  q->acts = g_array_new(FALSE, FALSE, sizeof(Act));
  q->ids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  int depth = 0, box = -1;
  char opened[MM_MAX_DEPTH + 1];
  err->why = 0;
  for (guint i = 1; i < s->lines->len; i++) {
    MmLine *l = s->lines->pdata[i];
    const char *t = l->s;
    err->line = l->line;
    if (word(t, "participant") || word(t, "actor") || word(t, "create participant") || word(t, "create actor")) {
      gboolean actor = strstr(t, "actor") == t || g_str_has_prefix(t, "create actor");
      const char *r = after(t, g_str_has_prefix(t, "create ") ? 7 : 0);
      r = after(r, word(r, "actor") ? 5 : 11);
      const char *as = strstr(r, " as ");
      const char *at = strstr(r, "@{");
      int id_len = as ? as - r : at ? at - r : (int)strlen(r);
      int p = part_get(q, r, id_len, err);
      if (p < 0) goto bad;
      Part *x = P(q, p);
      x->actor = actor;
      if (at && strstr(at, "actor")) x->actor = TRUE;
      if (as) { mm_text_free(x->label); x->label = mm_text(after(as, 4), -1, FALSE, MM_BASE); }
      if (box >= 0 && x->box < 0) x->box = box;
      continue;
    }
    if (word(t, "destroy") || word(t, "autonumber") || word(t, "title") || g_str_has_prefix(t, "accTitle") || g_str_has_prefix(t, "accDescr") ||
        word(t, "link") || word(t, "links") || word(t, "properties") || word(t, "details")) {
      if (word(t, "autonumber")) q->numbers = !strstr(t, "off");
      continue;
    }
    if (word(t, "box")) {
      if (box >= 0 || depth >= MM_MAX_DEPTH) { err->why = OD_MERMAID_SYNTAX; goto bad; }
      Box *b = g_new0(Box, 1);
      const char *r = after(t, 3);
      guint32 c;
      if (mm_color(r, &c)) {
        b->color = c;
        b->has_color = TRUE;
        if (*r == '#' || !g_ascii_strncasecmp(r, "rgb", 3)) { const char *e = *r == '#' ? strchr(r, ' ') : strchr(r, ')'); r = e ? after(e, 1) : r + strlen(r); }
        else { const char *e = strchr(r, ' '); r = e ? after(e, 0) : r + strlen(r); }
      } else if (word(r, "transparent")) r = after(r, 11);
      if (*r) b->label = mm_text(r, -1, FALSE, MM_BASE * .93);
      b->first = b->last = -1;
      g_ptr_array_add(q->boxes, b);
      box = q->boxes->len - 1;
      opened[depth++] = 'b';
      continue;
    }
    if (word(t, "activate") || word(t, "deactivate")) {
      gboolean on = *t == 'a';
      int p = part_get(q, after(t, on ? 8 : 10), strlen(after(t, on ? 8 : 10)), err);
      if (p < 0) goto bad;
      Ev *e = ev_add(q, on ? EV_ACT : EV_DEACT, err);
      if (!e) goto bad;
      e->a = p;
      continue;
    }
    if (g_ascii_strncasecmp(t, "note ", 5) == 0) {
      const char *r = after(t, 5);
      int side;
      if (g_str_has_prefix(r, "left of ")) { side = 0; r = after(r, 8); }
      else if (g_str_has_prefix(r, "right of ")) { side = 1; r = after(r, 9); }
      else if (g_str_has_prefix(r, "over ")) { side = 2; r = after(r, 5); }
      else { err->why = OD_MERMAID_SYNTAX; goto bad; }
      const char *colon = strchr(r, ':');
      if (!colon) { err->why = OD_MERMAID_SYNTAX; goto bad; }
      const char *comma = memchr(r, ',', colon - r);
      int a = part_get(q, r, (comma ? comma : colon) - r, err), b = a;
      if (a >= 0 && comma) b = part_get(q, comma + 1, colon - comma - 1, err);
      if (a < 0 || b < 0) goto bad;
      Ev *e = ev_add(q, EV_NOTE, err);
      if (!e) goto bad;
      e->a = MIN(a, b);
      e->b = MAX(a, b);
      e->side = side;
      e->text = mm_text(after(colon, 1), -1, FALSE, MM_BASE * .93);
      continue;
    }
    static const char *const opens[] = {"loop", "alt", "opt", "par", "par_over", "critical", "break", "rect"};
    gboolean done = FALSE;
    for (guint k = 0; k < G_N_ELEMENTS(opens) && !done; k++) {
      if (!word(t, opens[k])) continue;
      if (depth >= MM_MAX_DEPTH) { err->why = OD_MERMAID_TOO_BIG; goto bad; }
      Ev *e = ev_add(q, EV_OPEN, err);
      opened[depth] = 'k';
      if (!e) goto bad;
      e->word = g_strdup(k == 4 ? "par" : opens[k]);
      const char *r = after(t, strlen(opens[k]));
      if (k == 7) e->has_color = mm_color(r, &e->color);
      else if (*r) e->text = mm_text(r, -1, FALSE, MM_BASE * .86);
      depth++;
      done = TRUE;
    }
    if (done) continue;
    if (word(t, "else") || word(t, "and") || word(t, "option")) {
      Ev *e = ev_add(q, EV_ELSE, err);
      if (!e) goto bad;
      const char *r = after(t, *t == 'e' ? 4 : *t == 'a' ? 3 : 6);
      if (*r) e->text = mm_text(r, -1, FALSE, MM_BASE * .86);
      continue;
    }
    if (!strcmp(t, "end")) {
      if (!depth) { err->why = OD_MERMAID_SYNTAX; goto bad; }
      depth--;
      if (opened[depth] == 'b') { box = -1; continue; }
      if (!ev_add(q, EV_END, err)) goto bad;
      continue;
    }
    if (!message(q, t, err)) { if (!err->why) err->why = OD_MERMAID_SYNTAX; goto bad; }
  }
  if (!q->parts->len) { err->why = OD_MERMAID_EMPTY; err->line = 0; goto bad; }
  err->line = 0;
  err->why = 0;
  {
    int open = 0;
    for (guint k = 0; k < q->evs->len; k++) open += EVT(q, k)->kind == EV_OPEN ? 1 : EVT(q, k)->kind == EV_END ? -1 : 0;
    while (open-- > 0) if (!ev_add(q, EV_END, err)) goto bad;
  }
  int n = q->parts->len;
  for (int i = 0; i < n; i++) {
    Part *p = P(q, i);
    if (!p->label) p->label = mm_text(p->id, -1, FALSE, MM_BASE);
    p->w = MAX(p->label->w + 28, 84);
    p->h = p->actor ? p->label->h + 46 : p->label->h + 20;
    q->box_h = MAX(q->box_h, p->h);
    if (p->box >= 0) { Box *b = q->boxes->pdata[p->box]; if (b->first < 0) b->first = i; b->last = MAX(b->last, i); }
  }
  double *need = g_new0(double, (size_t)n * n);
  for (int i = 0; i + 1 < n; i++) need[i * n + i + 1] = (P(q, i)->w + P(q, i + 1)->w) / 2 + 24;
  double right = P(q, n - 1)->w / 2, left = P(q, 0)->w / 2;
  int num = 0;
  for (guint k = 0; k < q->evs->len; k++) {
    Ev *e = EVT(q, k);
    if (e->kind == EV_MSG) {
      if (q->numbers) e->num = ++num;
      double tw = e->text->w + 36 + (q->numbers ? 20 : 0);
      if (e->a == e->b) {
        double w = e->text->w + 50;
        if (e->a + 1 < n) need[e->a * n + e->a + 1] = MAX(need[e->a * n + e->a + 1], w + P(q, e->a + 1)->w / 2 * 0);
        else right = MAX(right, w);
      } else {
        int a = MIN(e->a, e->b), b = MAX(e->a, e->b);
        need[a * n + b] = MAX(need[a * n + b], tw);
      }
    } else if (e->kind == EV_NOTE) {
      double w = e->text->w + 24;
      if (e->side == 1) { if (e->a + 1 < n) need[e->a * n + e->a + 1] = MAX(need[e->a * n + e->a + 1], w + 20); else right = MAX(right, w + 14); }
      else if (e->side == 0) { if (e->a > 0) need[(e->a - 1) * n + e->a] = MAX(need[(e->a - 1) * n + e->a], w + 20); else left = MAX(left, w + 14); }
      else if (e->a == e->b) {
        if (e->a + 1 < n) need[e->a * n + e->a + 1] = MAX(need[e->a * n + e->a + 1], w / 2 + 40);
        else right = MAX(right, w / 2 + 8);
        if (e->a > 0) need[(e->a - 1) * n + e->a] = MAX(need[(e->a - 1) * n + e->a], w / 2 + 40);
        else left = MAX(left, w / 2 + 8);
      } else need[e->a * n + e->b] = MAX(need[e->a * n + e->b], w - 40);
    }
  }
  P(q, 0)->x = left + 10;
  for (int j = 1; j < n; j++) {
    double x = P(q, j - 1)->x;
    for (int i = 0; i < j; i++) if (need[i * n + j] > 0) x = MAX(x, P(q, i)->x + need[i * n + j]);
    P(q, j)->x = x;
  }
  g_free(need);
  q->w = P(q, n - 1)->x + right + 10;
  double y = q->box_h + 22;
  int *astack = g_new0(int, n);
  GArray *open = g_array_new(FALSE, FALSE, sizeof(int));
  GPtrArray *actv = g_ptr_array_new_with_free_func(g_free);
  for (guint k = 0; k < q->evs->len; k++) {
    Ev *e = EVT(q, k);
    switch (e->kind) {
    case EV_MSG:
      if (e->a == e->b) {
        y += e->text->h + 4;
        e->y = y;
        y += 30;
        e->x0 = P(q, e->a)->x;
        e->x1 = e->x0 + 40;
      } else {
        y += e->text->h + 6;
        e->y = y;
        y += 16;
        e->x0 = MIN(P(q, e->a)->x, P(q, e->b)->x);
        e->x1 = MAX(P(q, e->a)->x, P(q, e->b)->x);
      }
      if (e->deact_a && astack[e->a] > 0) {
        for (int j = actv->len - 1; j >= 0; j--) { Act *a = actv->pdata[j]; if (a->p == e->a) { a->y1 = e->y; g_array_append_vals(q->acts, a, 1); g_ptr_array_remove_index(actv, j); break; } }
        astack[e->a]--;
      }
      if (e->act_b) { Act *a = g_new0(Act, 1); a->p = e->b; a->y0 = e->y; a->depth = astack[e->b]++; g_ptr_array_add(actv, a); }
      break;
    case EV_ACT: { Act *a = g_new0(Act, 1); a->p = e->a; a->y0 = y; a->depth = astack[e->a]++; g_ptr_array_add(actv, a); break; }
    case EV_DEACT:
      for (int j = actv->len - 1; j >= 0; j--) { Act *a = actv->pdata[j]; if (a->p == e->a) { a->y1 = MAX(y, a->y0 + 8); g_array_append_vals(q->acts, a, 1); g_ptr_array_remove_index(actv, j); astack[e->a]--; break; } }
      break;
    case EV_NOTE: {
      y += 8;
      e->y = y;
      double w = e->text->w + 24;
      Part *a = P(q, e->a), *b = P(q, e->b);
      if (e->side == 0) { e->x1 = a->x - 8; e->x0 = e->x1 - w; }
      else if (e->side == 1) { e->x0 = a->x + 8; e->x1 = e->x0 + w; }
      else if (e->a == e->b) { e->x0 = a->x - w / 2; e->x1 = a->x + w / 2; }
      else { e->x0 = MIN(a->x - 24, (a->x + b->x) / 2 - w / 2); e->x1 = MAX(b->x + 24, (a->x + b->x) / 2 + w / 2); }
      y += e->text->h + 14;
      e->y2 = y;
      y += 8;
      break;
    }
    case EV_OPEN:
      y += 10;
      e->y = y;
      y += (e->text ? e->text->h : 14) + 10;
      g_array_append_val(open, k);
      break;
    case EV_ELSE:
      y += 8;
      e->y = y;
      y += (e->text ? e->text->h : 14) + 8;
      break;
    case EV_END:
      y += 8;
      if (open->len) { EVT(q, g_array_index(open, int, open->len - 1))->y2 = y; g_array_set_size(open, open->len - 1); }
      e->y = y;
      y += 6;
      break;
    }
  }
  y += 14;
  for (guint j = 0; j < actv->len; j++) { Act *a = actv->pdata[j]; a->y1 = y - 8; g_array_append_vals(q->acts, a, 1); }
  g_ptr_array_unref(actv);
  g_free(astack);
  g_array_unref(open);
  q->top = q->box_h;
  q->h = y + q->box_h + 4;
  {
    GArray *st = g_array_new(FALSE, FALSE, sizeof(int));
    for (guint k = 0; k < q->evs->len; k++) {
      Ev *e = EVT(q, k);
      if (e->kind == EV_OPEN) { e->x0 = G_MAXDOUBLE; e->x1 = -G_MAXDOUBLE; g_array_append_val(st, k); continue; }
      if (e->kind == EV_END && st->len) {
        Ev *o = EVT(q, g_array_index(st, int, st->len - 1));
        g_array_set_size(st, st->len - 1);
        if (o->x0 > o->x1) { o->x0 = P(q, 0)->x - 30; o->x1 = P(q, n - 1)->x + 30; }
        double label_w = (o->text ? o->text->w : 0) + 70;
        if (o->x1 - o->x0 < label_w) o->x1 = o->x0 + label_w;
        o->x0 = MAX(o->x0, 2);
        o->x1 = MIN(o->x1, q->w - 2);
        if (st->len) { Ev *p = EVT(q, g_array_index(st, int, st->len - 1)); p->x0 = MIN(p->x0, o->x0 - 8); p->x1 = MAX(p->x1, o->x1 + 8); }
        continue;
      }
      if ((e->kind == EV_MSG || e->kind == EV_NOTE) && st->len) {
        double a = e->kind == EV_MSG ? e->x0 - 24 : e->x0 - 8, b = e->kind == EV_MSG ? e->x1 + 24 : e->x1 + 8;
        if (e->kind == EV_MSG && e->a == e->b) b = e->x0 + 40 + e->text->w + 8;
        for (guint j = 0; j < st->len; j++) {
          Ev *o = EVT(q, g_array_index(st, int, j));
          double inset = (st->len - 1 - j) * 8;
          o->x0 = MIN(o->x0, a - inset);
          o->x1 = MAX(o->x1, b + inset);
        }
      }
    }
    g_array_unref(st);
  }
  for (guint k = 0; k < q->evs->len; k++) {
    Ev *e = EVT(q, k);
    if (e->kind == EV_OPEN) q->w = MAX(q->w, e->x1 + 4);
    if (e->kind == EV_NOTE) q->w = MAX(q->w, e->x1 + 4);
  }
  {
    GArray *st = g_array_new(FALSE, FALSE, sizeof(int));
    for (guint k = 0; k < q->evs->len; k++) {
      Ev *e = EVT(q, k);
      if (e->kind == EV_OPEN) g_array_append_val(st, k);
      else if (e->kind == EV_END && st->len) g_array_set_size(st, st->len - 1);
      else if (e->kind == EV_ELSE && st->len) { Ev *o = EVT(q, g_array_index(st, int, st->len - 1)); e->x0 = o->x0; e->x1 = o->x1; }
    }
    g_array_unref(st);
  }
  double minx = 0;
  for (guint k = 0; k < q->evs->len; k++) { Ev *e = EVT(q, k); if (e->kind == EV_NOTE || e->kind == EV_OPEN) minx = MIN(minx, e->x0 - 4); }
  if (minx < 0) {
    for (int i = 0; i < n; i++) P(q, i)->x -= minx;
    for (guint k = 0; k < q->evs->len; k++) { Ev *e = EVT(q, k); e->x0 -= minx; e->x1 -= minx; }
    q->w -= minx;
  }
  for (guint i = 0; i < q->boxes->len; i++) { Box *b = q->boxes->pdata[i]; if (b->label && b->first >= 0) q->pad = MAX(q->pad, b->label->h + 8); }
  q->h += q->pad;
  return q;
bad:
  mm_seq_free(q);
  return NULL;
}

void mm_seq_size(MmSeq *q, double *w, double *h) { *w = q->w; *h = q->h; }

static void actor_box(MmSeq *q, cairo_t *cr, Part *p, double y, const MmInk *k) {
  double bh = q->box_h;
  if (p->actor) {
    double cx = p->x, top = y + bh - p->h + 4;
    cairo_save(cr);
    cairo_set_line_width(cr, 1.5);
    mm_set(cr, mm_c(k, MM_EDGE), 1);
    cairo_new_sub_path(cr);
    cairo_arc(cr, cx, top + 6, 6, 0, 2 * G_PI);
    cairo_move_to(cr, cx, top + 12); cairo_line_to(cr, cx, top + 26);
    cairo_move_to(cr, cx - 11, top + 17); cairo_line_to(cr, cx + 11, top + 17);
    cairo_move_to(cr, cx - 9, top + 37); cairo_line_to(cr, cx, top + 26); cairo_line_to(cr, cx + 9, top + 37);
    cairo_stroke(cr);
    cairo_restore(cr);
    mm_text_draw(cr, p->label, cx, top + 40 + p->label->h / 2, mm_c(k, MM_INK));
    return;
  }
  double h = p->h;
  mm_round_rect(cr, p->x - p->w / 2, y + (bh - h) / 2, p->w, h, 4);
  mm_set(cr, mm_c(k, MM_FILL), 1);
  cairo_fill_preserve(cr);
  mm_set(cr, mm_c(k, MM_EDGE), 1);
  cairo_set_line_width(cr, 1.4);
  cairo_stroke(cr);
  mm_text_draw(cr, p->label, p->x, y + bh / 2, mm_c(k, MM_INK));
}

static double act_edge(MmSeq *q, int p, double y, int dir) {
  double x = P(q, p)->x;
  int depth = -1;
  for (guint i = 0; i < q->acts->len; i++) {
    Act *a = &g_array_index(q->acts, Act, i);
    if (a->p == p && y >= a->y0 - .5 && y <= a->y1 + .5) depth = MAX(depth, a->depth);
  }
  if (depth < 0) return x;
  return x + depth * 5 + dir * 5;
}

void mm_seq_draw(MmSeq *q, cairo_t *cr, const MmInk *k) {
  int n = q->parts->len;
  guint32 ink = mm_c(k, MM_INK), soft = mm_c(k, MM_SOFT), line = mm_c(k, MM_LINE);
  double bottom = q->h - q->pad - q->box_h - 4;
  for (guint i = 0; i < q->boxes->len; i++) {
    Box *b = q->boxes->pdata[i];
    if (b->first < 0) continue;
    double x0 = P(q, b->first)->x - P(q, b->first)->w / 2 - 8, x1 = P(q, b->last)->x + P(q, b->last)->w / 2 + 8;
    mm_round_rect(cr, x0, 0, x1 - x0, q->h, 6);
    if (b->has_color) mm_set(cr, b->color, k->t->light ? .35 : .16);
    else mm_set(cr, mm_c(k, MM_BOX), 1);
    cairo_fill(cr);
    if (b->label) mm_text_draw(cr, b->label, (x0 + x1) / 2, 4 + b->label->h / 2, soft);
  }
  cairo_save(cr);
  cairo_translate(cr, 0, q->pad);
  GArray *st = g_array_new(FALSE, FALSE, sizeof(int));
  for (guint i = 0; i < q->evs->len; i++) {
    Ev *e = EVT(q, i);
    if (e->kind == EV_OPEN && !strcmp(e->word, "rect")) {
      cairo_rectangle(cr, e->x0, e->y - 4, e->x1 - e->x0, e->y2 - e->y + 4);
      if (e->has_color) mm_set(cr, e->color, k->t->light ? .45 : .2);
      else mm_set(cr, mm_c(k, MM_BOX), 1);
      cairo_fill(cr);
    }
  }
  cairo_save(cr);
  double d[] = {4, 4};
  cairo_set_dash(cr, d, 2, 0);
  cairo_set_line_width(cr, 1);
  for (int i = 0; i < n; i++) {
    cairo_move_to(cr, P(q, i)->x, q->box_h + (P(q, i)->actor ? 4 : 0));
    cairo_line_to(cr, P(q, i)->x, bottom);
  }
  mm_set(cr, mm_c(k, MM_GROUPE), 1);
  cairo_stroke(cr);
  cairo_restore(cr);
  for (guint i = 0; i < q->acts->len; i++) {
    Act *a = &g_array_index(q->acts, Act, i);
    double x = P(q, a->p)->x + a->depth * 5 - 5;
    cairo_rectangle(cr, x, a->y0, 10, MAX(a->y1 - a->y0, 6));
    mm_set(cr, mm_c(k, 0x262626), 1);
    cairo_fill_preserve(cr);
    mm_set(cr, mm_c(k, MM_SOFT), 1);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
  }
  for (guint i = 0; i < q->evs->len; i++) {
    Ev *e = EVT(q, i);
    if (e->kind == EV_OPEN) {
      g_array_append_val(st, i);
      if (!strcmp(e->word, "rect")) continue;
      cairo_save(cr);
      cairo_rectangle(cr, e->x0, e->y - 4, e->x1 - e->x0, e->y2 - e->y + 4);
      mm_set(cr, mm_c(k, MM_GROUPE), 1);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
      MmText *w = mm_text(e->word, -1, FALSE, MM_BASE * .8);
      double tw = w->w + 14, th = w->h + 4;
      cairo_move_to(cr, e->x0, e->y - 4);
      cairo_line_to(cr, e->x0 + tw + 6, e->y - 4);
      cairo_line_to(cr, e->x0 + tw + 6, e->y - 4 + th - 5);
      cairo_line_to(cr, e->x0 + tw + 1, e->y - 4 + th);
      cairo_line_to(cr, e->x0, e->y - 4 + th);
      cairo_close_path(cr);
      mm_set(cr, mm_c(k, MM_GROUPE), 1);
      cairo_fill(cr);
      mm_text_draw_at(cr, w, e->x0 + 7, e->y - 2, mm_on(mm_c(k, MM_GROUPE)), 0);
      if (e->text) mm_text_draw(cr, e->text, (e->x0 + tw + e->x1) / 2, e->y - 4 + th / 2 + 1, soft);
      mm_text_free(w);
      cairo_restore(cr);
    } else if (e->kind == EV_ELSE) {
      cairo_save(cr);
      double dd[] = {4, 3};
      cairo_set_dash(cr, dd, 2, 0);
      cairo_set_line_width(cr, 1);
      cairo_move_to(cr, e->x0, e->y);
      cairo_line_to(cr, e->x1, e->y);
      mm_set(cr, mm_c(k, MM_GROUPE), 1);
      cairo_stroke(cr);
      cairo_restore(cr);
      if (e->text) mm_text_draw(cr, e->text, (e->x0 + e->x1) / 2, e->y + 4 + e->text->h / 2, soft);
    } else if (e->kind == EV_END && st->len) g_array_set_size(st, st->len - 1);
  }
  g_array_unref(st);
  for (guint i = 0; i < q->evs->len; i++) {
    Ev *e = EVT(q, i);
    if (e->kind == EV_NOTE) {
      mm_round_rect(cr, e->x0, e->y, e->x1 - e->x0, e->y2 - e->y, 3);
      mm_set(cr, mm_c(k, MM_NOTE), 1);
      cairo_fill_preserve(cr);
      mm_set(cr, mm_c(k, MM_NOTEE), 1);
      cairo_set_line_width(cr, 1);
      cairo_stroke(cr);
      mm_text_draw(cr, e->text, (e->x0 + e->x1) / 2, (e->y + e->y2) / 2, ink);
      continue;
    }
    if (e->kind != EV_MSG) continue;
    cairo_save(cr);
    cairo_set_line_width(cr, 1.5);
    if (e->dotted) { double dd[] = {4, 4}; cairo_set_dash(cr, dd, 2, 0); }
    mm_set(cr, line, 1);
    double y = e->y;
    if (e->a == e->b) {
      double x = act_edge(q, e->a, y, 1);
      cairo_move_to(cr, x, y);
      cairo_curve_to(cr, x + 46, y - 6, x + 46, y + 26, x + 6, y + 20);
      cairo_stroke(cr);
      cairo_set_dash(cr, NULL, 0, 0);
      if (e->head == HD_ARROW) mm_arrow_head(cr, x, y + 20, -1, -.12, 10, 1);
      else if (e->head == HD_CROSS) mm_arrow_head(cr, x, y + 20, -1, 0, 14, 3);
      else if (e->head == HD_ASYNC) mm_arrow_head(cr, x, y + 20, -1, 0, 10, 4);
      cairo_restore(cr);
      mm_text_draw_at(cr, e->text, x + 8, y - e->text->h - 4, ink, 0);
    } else {
      int dir = P(q, e->b)->x > P(q, e->a)->x ? 1 : -1;
      double xa = act_edge(q, e->a, y, dir), xb = act_edge(q, e->b, y + .1, -dir);
      if (e->act_b) xb = P(q, e->b)->x - dir * 5;
      double ha = e->tail ? 8 : 0, hb = e->head == HD_ARROW ? 8 : e->head == HD_ASYNC ? 2 : 0;
      cairo_move_to(cr, xa + dir * ha, y);
      cairo_line_to(cr, xb - dir * hb, y);
      cairo_stroke(cr);
      cairo_set_dash(cr, NULL, 0, 0);
      if (e->head == HD_ARROW) mm_arrow_head(cr, xb, y, dir, 0, 10, 1);
      else if (e->head == HD_CROSS) mm_arrow_head(cr, xb, y, dir, 0, 14, 3);
      else if (e->head == HD_ASYNC) mm_arrow_head(cr, xb, y, dir, 0, 10, 4);
      if (e->tail) mm_arrow_head(cr, xa, y, -dir, 0, 10, 1);
      cairo_restore(cr);
      mm_text_draw(cr, e->text, (xa + xb) / 2, y - 4 - e->text->h / 2, ink);
      xa = act_edge(q, e->a, y, dir);
    }
    if (e->num) {
      double x = e->a == e->b ? P(q, e->a)->x : P(q, e->a)->x;
      char b[16];
      g_snprintf(b, sizeof b, "%d", e->num);
      MmText *t = mm_text(b, -1, FALSE, MM_BASE * .72);
      double r = MAX(t->w, t->h) / 2 + 2;
      cairo_new_sub_path(cr);
      cairo_arc(cr, x, y, r, 0, 2 * G_PI);
      mm_set(cr, line, 1);
      cairo_fill(cr);
      mm_text_draw(cr, t, x, y, k->ground);
      mm_text_free(t);
    }
  }
  for (int i = 0; i < n; i++) {
    actor_box(q, cr, P(q, i), 0, k);
    actor_box(q, cr, P(q, i), bottom, k);
  }
  cairo_restore(cr);
}

void mm_seq_free(MmSeq *q) {
  if (!q) return;
  g_ptr_array_unref(q->parts);
  g_ptr_array_unref(q->evs);
  g_ptr_array_unref(q->boxes);
  g_array_unref(q->acts);
  g_hash_table_unref(q->ids);
  g_free(q);
}
