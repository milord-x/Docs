#include "pixel/workshop.h"
#include "pixel/px.h"
#include "theme.h"
#include "ui.h"
#include <math.h>
#include <string.h>

enum { ME = 5, BOX = 21, BOX_W = 15, BOX_H = 8, HALL = BOX + BOX_W + 3 , LOW = 34 };
#define FALL 95.
#define BOUNCE .62
#define G_HEAD(s) (floor_of(s) - 15.)

typedef enum { RUMMAGE, LIFT, LOOK, THROW, TREASURE, PEEK, HURT, POKED, LAND } Doing;
typedef struct { const char *art; int w, h; gboolean round; } Kind;

static const Kind kinds[] = {
  {"..g.g..\n.ggggg.\nggg.ggg\n.g...g.\nggg.ggg\n.ggggg.\n..g.g..", 7, 7, TRUE},
  {"y.y.y\n.yyy.\nyy.yy\n.yyy.\ny.y.y", 5, 5, TRUE},
  {"sss\nsss\n.d.\n.s.\n.d.\n.s.", 3, 6, FALSE},
  {".ss.\ns..s\ns..s\n.ss.", 4, 4, TRUE},
  {"r..r..r\n.r..r..\n..r..r.", 7, 3, FALSE},
  {"yyyyyyyyy\nykykykyky", 9, 2, FALSE},
  {".ww.\nwwgw\nwgww\n.ww.", 4, 4, TRUE},
  {"s..s\nssss\n.ss.\n.ss.\n.ss.\n.ss.", 4, 6, FALSE},
  {"b.b.b\n.bbb.\nbb.bb\n.bbb.\nb.b.b", 5, 5, TRUE},
  {"pppp\npWWp\npppp\nkkkk", 4, 4, FALSE},
};
enum { BOLT = 2, KINDS = G_N_ELEMENTS(kinds) };
static const char *const treasures[] = {"..yy.\n..yko\ny.yy.\nyyyy.\n.yyy.", ".yyy.\nyWyyy\nyyyyy\n.yyy.\n.sss.", ".rr.rr.\nrWrrrrr\nrrrrrrr\n.rrrrr.\n..rrr..\n...r...", "..b..\n.bWb.\nbWbbb\n.bbb.\n..b.."};
static const PxPal pal[] = {{'g', HEX(0x9aa3b5)}, {'y', HEX(0xffc800)}, {'s', HEX(0xc9d0dc)}, {'d', HEX(0x8a93a5)}, {'r', HEX(0xff2d3f)}, {'b', HEX(0x1e90ff)}, {'w', HEX(0xffffff)}, {'W', HEX(0xffffff)}, {'k', HEX(0x15171c)}, {'p', HEX(0x00c853)}, {'o', HEX(0xff8a1f)}, {0}};

typedef struct { int kind; double x, y, vx, vy, turn, spin, gone; gboolean rests, aimed ; int hits; } Thing;

typedef struct {
  Px *p; guint32 *last;
  guint timer;
  gint64 t0;
  double now;
  gboolean here;
  Doing st; double at, until;
  int item, pokes;
  Thing thing[12]; int n;
  double spark; int spark_y;
  int lx, ly;
} Shop;

static Shop *shop(GtkWidget *w) { return g_object_get_data(G_OBJECT(w), "od-shop"); }
static double some(double a, double b) { return g_random_double_range(a, b); }
static int floor_of(const Shop *s) { return s->p->h - 2; }

static void go(Shop *s, Doing st, double time) { s->st = st; s->at = s->now; s->until = s->now + time; }

static void art_turned(Px *p, double x, double y, const Kind *k, int turn) {
  int i = 0, j = 0;
  turn &= 3;
  int w = turn & 1 ? k->h : k->w, h = turn & 1 ? k->w : k->h, X = lround(x - w / 2.), Y = lround(y - h / 2.);
  for (const char *c = k->art; *c; c++, i++) {
    if (*c == '\n') { j++; i = -1; continue; }
    if (*c == '.') continue;
    int u = turn == 0 ? i : turn == 1 ? k->h - 1 - j : turn == 2 ? k->w - 1 - i : j, v = turn == 0 ? j : turn == 1 ? i : turn == 2 ? k->h - 1 - j : k->w - 1 - i;
    for (const PxPal *q = pal; q->ch; q++) if (q->ch == *c) px_set(p, X + u, Y + v, q->c);
  }
}

static double half(const Thing *t) { const Kind *k = &kinds[t->kind]; return ((int)lround(t->turn) & 1 ? k->w : k->h) / 2.; }
static double wide(const Thing *t) { const Kind *k = &kinds[t->kind]; return ((int)lround(t->turn) & 1 ? k->h : k->w) / 2.; }

static Thing *add(Shop *s, int kind, double x, double y, double vx, double vy) {
  if (s->n == G_N_ELEMENTS(s->thing)) { memmove(s->thing, s->thing + 1, sizeof(Thing) * --s->n); }
  s->thing[s->n] = (Thing){.kind = kind, .x = x, .y = y, .vx = vx, .vy = vy, .spin = some(5, 9)};
  return &s->thing[s->n++];
}

static void throw_it(Shop *s) {
  double x = ME + 15, y = floor_of(s) - 18;
  int W = s->p->w;
  if (s->item == BOLT) {
    double hx = ME + 5.5, hy = G_HEAD(s), wall = W - 1.5, best = -1, bt = 0;
    for (double t1 = .3; t1 < 1.2; t1 += .02) {
      double vx = (wall - x) / t1, t2 = (wall - hx) / (vx * BOUNCE), T = t1 + t2, vy = (hy - y - FALL * T * T / 2) / T;
      double yw = y + vy * t1 + FALL * t1 * t1 / 2, top = vy < 0 ? y - vy * vy / (2 * FALL) : y;
      if (top < 2 || yw > y - 4) continue;
      if (best < 0 || fabs(yw - (y - 10)) < fabs(best - (y - 10))) { best = yw; bt = t1; }
    }
    if (best < 0) bt = .45;
    double vx = (wall - x) / bt, T = bt + (wall - hx) / (vx * BOUNCE);
    Thing *t = add(s, BOLT, x, y, vx, (hy - y - FALL * T * T / 2) / T);
    t->aimed = TRUE;
    return;
  }
  double to = some(HALL + 3, MAX(HALL + 4, W - 5)), vy = -some(22, 34);
  double h = floor_of(s) - 3 - y, time = (-vy + sqrt(vy * vy + 2 * FALL * h)) / FALL;
  if (g_random_int_range(0, 4) == 0) to = 2 * W - to;
  add(s, s->item, x, y, (to - x) / time, vy);
}

static void fly(Shop *s, double dt) {
  int W = s->p->w, G = floor_of(s), lying = 0;
  for (int i = 0; i < s->n; i++) lying += s->thing[i].rests && !s->thing[i].gone;
  for (int i = 0; i < s->n && lying > 5; i++) if (s->thing[i].rests && !s->thing[i].gone) { s->thing[i].gone = s->now; lying--; }
  for (int i = 0; i < s->n; i++) {
    Thing *t = &s->thing[i];
    if (t->gone && s->now - t->gone > .8) { memmove(t, t + 1, sizeof(Thing) * (s->n - i - 1)); s->n--; i--; continue; }
    if (t->rests) continue;
    for (double left = dt; left > 0; left -= .008) {
      double q = MIN(left, .008);
      t->vy += FALL * q; t->x += t->vx * q; t->y += t->vy * q; t->turn += t->spin * q * (t->vx < 0 ? -1 : 1);
      if (t->x + wide(t) > W && t->vx > 0) {
        s->spark = s->now; s->spark_y = t->y;
        t->x = W - wide(t);
        t->vx *= -BOUNCE; t->spin *= -1.4;
      }
      if (t->x - wide(t) < 0 && t->vx < 0) { t->x = wide(t); t->vx *= -.4; }
      if (t->aimed && t->vx < 0 && t->x <= ME + 8 && t->y >= G_HEAD(s) - 2) {
        t->aimed = FALSE; t->vx = -9; t->vy = -20;
        if (s->here && s->st != LAND) go(s, HURT, 3.6);
        continue;
      }
      if (t->y + half(t) >= G && t->vy > 0) {
        t->y = G - half(t);
        t->hits++;
        t->vx *= kinds[t->kind].round ? .72 : .45; t->vy *= -.42; t->spin *= .6;
        if (t->vy > -9 || t->hits > 4) {
          t->turn = lround(t->turn);
          if (!kinds[t->kind].round && half(t) > wide(t)) t->turn++;
          t->y = G - half(t); t->rests = TRUE;
          if (t->x > ME && t->x - wide(t) < HALL - 1) t->x = t->x < BOX ? ME - 3 : HALL - 1 + wide(t);
          t->x = CLAMP(t->x, wide(t), W - wide(t));
          break;
        }
      }
    }
  }
}

static void live(Shop *s, double dt) {
  fly(s, dt);
  if (!s->here || s->now < s->until) return;
  switch (s->st) {
  case RUMMAGE: {
    int q = g_random_int_range(0, 100);
    if (q < 10 && s->p->w > HALL + 10) { s->item = BOLT; go(s, LIFT, .45); }
    else if (q < 25) { s->item = g_random_int_range(0, G_N_ELEMENTS(treasures)); go(s, TREASURE, 3.2); }
    else if (q < 38) go(s, PEEK, 2.2);
    else { do s->item = g_random_int_range(0, KINDS); while (s->item == BOLT); go(s, LIFT, .45); }
    break;
  }
  case LIFT: go(s, LOOK, some(.6, 1.3)); break;
  case LOOK: go(s, THROW, .42); throw_it(s); break;
  default: go(s, RUMMAGE, some(2.2, 4.8));
  }
}

static void render(Shop *s, double t) {
  Px *p = s->p;
  int G = floor_of(s), Y = G - PM_H, f = (int)(t * 8);
  double a = t - s->at;
  px_clear(p, 0);
  static const guint32 card = HEX(0xd9a066), side = HEX(0xb87f48), deep = HEX(0x5a3a1e), lit = HEX(0xf0c48a);
  gboolean shakes = s->here && s->st == RUMMAGE && (int)(t * 9) % 3 == 0;
  int bx = BOX + shakes, top = G - BOX_H;
  art_turned(p, HALL + 3.5, G - 3.5, &kinds[0], 0);
  if (p->w > HALL + 14) art_turned(p, HALL + 9.5, G - 2.5, &kinds[1], 0);
  px_rect(p, bx + 1, top - 2, BOX_W - 2, 3, deep);
  art_turned(p, bx + 10.5, top - 1 - (shakes ? 1 : 0), &kinds[0], f / 6);
  px_rect(p, bx + 3, top - 5, 2, 5, HEX(0xffc800)); px_set(p, bx + 3, top - 4, HEX(0x15171c)); px_set(p, bx + 3, top - 2, HEX(0x15171c));
  for (int i = 0; i < 4; i++) { px_set(p, bx - 1 - i, top - 2 + i / 2, lit); px_set(p, bx - 1 - i, top - 1 + i / 2, side); px_set(p, bx + BOX_W + i, top - 2 + i / 2, lit); px_set(p, bx + BOX_W + i, top - 1 + i / 2, side); }
  const char *held = NULL;
  PxRig r = px_rig(PM_FLOOR, t, 0, 0);
  if (s->here) {
    r.turn = 2; r.ly = 1; r.lips = PL_DOT;
#define HAND(k, i, j) (r.hand[k][0] = (i), r.hand[k][1] = (j))
    switch (s->st) {
    case RUMMAGE: { int q = (int)(a * 5) & 3; r.lean = 1; r.up = q & 1 ? -3 : -4; HAND(1, q < 2 ? 18 : 21, q < 2 ? 8 : 11); HAND(0, 14, q < 2 ? 12 : 9); r.lips = (int)a % 3 == 2 ? PL_WAVY : PL_DOT; break; }
    case LIFT: { double u = CLAMP(a / .45, 0, 1); HAND(1, lround(18 - 3 * u), lround(9 - 8 * u)); r.ly = u < .5; held = "" ; break; }
    case LOOK: HAND(1, 15, 1); r.turn = 1; r.lx = 1; r.ly = -1; r.lips = (int)(a * 3) & 1 ? PL_WAVY : PL_DOT; held = ""; break;
    case THROW: HAND(1, a < .12 ? 15 : 17, a < .12 ? 1 : 5); r.lean = 1; r.ly = 0; r.lips = PL_O; break;
    case TREASURE: {
      double u = a < .5 ? a / .5 : a > 2.7 ? CLAMP((3.2 - a) / .5, 0, 1) : 1;
      HAND(1, lround(18 - 3 * u), lround(9 - 8 * u)); held = treasures[s->item % G_N_ELEMENTS(treasures)];
      if (u >= 1) { r.eye = PE_HAPPY; r.lips = PL_LAUGH; r.turn = 1; r.up = -3 + ((int)(a * 5) & 1); HAND(0, -3, 6 - ((int)(a * 5) & 1)); }
      break;
    }
    case PEEK: if (a < 1.2) { r.lean = 2; HAND(1, 16, 8); HAND(0, 14, 10); } else { r.turn = 0; r.ly = 0; r.lips = PL_WAVY; HAND(1, 13, 3 - ((int)(a * 6) & 1)); } break;
    case HURT:
      r.turn = 0; r.ly = 0; r.lx = 0;
      if (a < .25) { r.up = -5; r.eye = PE_WIDE; r.lips = PL_O; }
      else if (a < 2.4) { r.up = -4; r.eye = PE_TIGHT; r.lips = PL_SAD; r.pale = TRUE; HAND(0, -1, 3); HAND(1, 11, 3); r.lean = (int)(a * 7) & 1 ? 1 : 0; }
      else { r.lips = PL_SAD; r.lean = (int)(a * 8) & 1 ? 1 : -1; r.eye = PE_SHUT; }
      break;
    case POKED: r.turn = 0; r.eye = s->pokes & 1 ? PE_HAPPY : PE_TIGHT; r.lips = PL_LAUGH; r.up = -3 + ((int)(a * 8) & 1); if (s->pokes & 1) { HAND(1, 13 + ((int)(a * 8) & 1), 2); } else { HAND(0, 2, 12); HAND(1, 8, 12); r.lean = (int)(a * 8) & 1 ? 1 : -1; } break;
    case LAND: r.turn = 1; r.up = a < .14 ? -5 : -3; r.eye = PE_HAPPY; r.lips = PL_LAUGH; HAND(0, -3, 9); HAND(1, 13, 9); break;
    }
#undef HAND
    px_rig_draw(p, ME, Y, &r, FALSE, NULL, NULL);
    if (held) {
      int hx = ME + r.hand[1][0], hy = Y + r.hand[1][1];
      if (!*held) art_turned(p, hx + .5, hy - 3, &kinds[s->item], s->st == LOOK ? (int)(a * 2.5) : 0);
      else {
        Kind k = {held, 0, 0, FALSE};
        for (const char *c = held; *c && *c != '\n'; c++) k.w++;
        k.h = 1; for (const char *c = held; *c; c++) k.h += *c == '\n';
        art_turned(p, hx + .5, hy - k.h / 2. - .5, &k, 0);
        if (a > .6 && a < 2.7) for (int i = 0; i < 6; i++) if ((f + i) % 3) { double g = i * G_PI / 3 + a; px_set(p, hx + lround(cos(g) * 6.5), hy - 3 + lround(sin(g) * 6), px_brand[i & 3]); }
      }
      px_rig_arms(p, ME, Y, &r, FALSE, NULL, NULL);
    }
    if (s->st == HURT) {
      for (int i = 0; i < 3 && a < 3; i++) { double g = a * 5 + i * 2 * G_PI / 3; px_set(p, ME + 5 + lround(cos(g) * 7), Y - 1 + lround(sin(g) * 1.6), px_brand[(i + 2) & 3]); px_set(p, ME + 6 + lround(cos(g) * 7), Y - 1 + lround(sin(g) * 1.6), px_brand[(i + 2) & 3]); }
      if (a > .25 && a < 2.4) { px_rect(p, ME + 4, Y + 3, 3, 1, HEX(0xff8fa8)); px_set(p, ME + 5, Y + 2, HEX(0xff8fa8)); }
    }
  }
  px_rect(p, bx, top, BOX_W, BOX_H, card);
  px_rect(p, bx, top, BOX_W, 1, lit); px_rect(p, bx + BOX_W - 2, top + 1, 2, BOX_H - 1, side); px_rect(p, bx, G - 1, BOX_W, 1, side);
  for (int i = 0; i < 4; i++) px_rect(p, bx + 3 + i * 2, top + 3 + (i == 1 || i == 2), 2, 2, px_brand[i]);
  for (int i = 0; i < s->n; i++) { const Thing *q = &s->thing[i]; if (q->gone && ((int)((t - q->gone) * 10) & 1)) continue; art_turned(p, q->x, q->y, &kinds[q->kind], (int)lround(q->turn)); }
  if (t - s->spark < .3) for (int k = 0; k < 5; k++) { double q = (t - s->spark) / .3; px_set(p, p->w - 1 - lround(q * 5 * (k == 2 ? 1.3 : 1)), s->spark_y + lround((k - 2) * (1 + q * 2)), k & 1 ? HEX(0xffc800) : HEX(0xffffff)); }
  if (od_theme_light()) px_outline(p);
  px_rect(p, 0, G, p->w, 1, HEX(od_theme_hex(0x2c2c2c)));
}

static void step(GtkWidget *w, Shop *s) {
  if (!s->p) return;
  double t = od_animations_enabled(w) ? (g_get_monotonic_time() - s->t0) / 1e6 : 1.3;
  if (od_animations_enabled(w)) { double dt = CLAMP(t - s->now, 0, .12); s->now = t; live(s, dt); }
  render(s, t);
  size_t n = (size_t)s->p->w * s->p->h * 4;
  if (memcmp(s->last, s->p->d, n)) { memcpy(s->last, s->p->d, n); gtk_widget_queue_draw(w); }
}

static void fit(GtkWidget *w, GdkRectangle *a, Shop *s) {
  int cw = MAX(HALL + 8, a->width / OD_PX), ch = MAX(LOW, a->height / OD_PX);
  if (s->p && s->p->w == cw && s->p->h == ch) return;
  int dh = s->p ? ch - s->p->h : 0;
  for (int i = 0; i < s->n; i++) { s->thing[i].y += dh; s->thing[i].x = MIN(s->thing[i].x, cw - wide(&s->thing[i])); }
  px_free(s->p); g_free(s->last);
  s->p = px_new(cw, ch);
  s->last = g_new0(guint32, (gsize)cw * ch);
  if (gtk_widget_get_mapped(w)) step(w, s);
}

static int left_of(GtkWidget *w, Shop *s) { return gtk_widget_get_allocated_width(w) - s->p->w * OD_PX; }
static int top_of(GtkWidget *w, Shop *s) { return gtk_widget_get_allocated_height(w) - s->p->h * OD_PX; }
static gboolean draw(GtkWidget *w, cairo_t *cr, Shop *s) { if (s->p) px_paint(cr, s->p, left_of(w, s), top_of(w, s)); return FALSE; }
static gboolean tick(gpointer w) { step(w, shop(w)); return G_SOURCE_CONTINUE; }
static void mapped(GtkWidget *w, Shop *s) { if (!s->timer && od_animations_enabled(w)) s->timer = g_timeout_add(45, tick, w); step(w, s); }
static void unmapped(GtkWidget *w, Shop *s) { if (s->timer) g_source_remove(s->timer); s->timer = 0; }
static void shop_free(gpointer d) { Shop *s = d; if (s->timer) g_source_remove(s->timer); px_free(s->p); g_free(s->last); g_free(s); }

static gboolean over_him(GtkWidget *w, Shop *s, double x, double y) {
  if (!s->p || !s->here) return FALSE;
  int cx = (x - left_of(w, s)) / OD_PX, cy = (y - top_of(w, s)) / OD_PX;
  return cx >= ME - 2 && cx < ME + PM_W + 2 && cy >= floor_of(s) - 15 && cy < floor_of(s);
}
static gboolean press(GtkWidget *w, GdkEventButton *e, Shop *s) {
  if (e->type != GDK_BUTTON_PRESS || e->button != 1 || !over_him(w, s, e->x, e->y)) return FALSE;
  if (s->st == HURT || s->st == LAND || (s->st == POKED && s->now - s->at < .8)) return TRUE;
  s->pokes++;
  go(s, POKED, 1.6);
  return TRUE;
}
static gboolean motion(GtkWidget *w, GdkEventMotion *e, Shop *s) {
  GdkCursor *c = over_him(w, s, e->x, e->y) ? gdk_cursor_new_from_name(gtk_widget_get_display(w), "pointer") : NULL;
  gdk_window_set_cursor(e->window, c);
  g_clear_object(&c);
  return FALSE;
}

GtkWidget *od_workshop_new(void) {
  GtkWidget *w = gtk_event_box_new();
  Shop *s = g_new0(Shop, 1);
  gtk_event_box_set_visible_window(GTK_EVENT_BOX(w), FALSE);
  s->t0 = g_get_monotonic_time() - G_USEC_PER_SEC;
  s->here = TRUE; s->spark = -9; s->now = 1; s->until = 3;
  g_object_set_data_full(G_OBJECT(w), "od-shop", s, shop_free);
  gtk_widget_set_size_request(w, -1, LOW * OD_PX);
  gtk_widget_set_vexpand(w, TRUE);
  gtk_widget_add_events(w, GDK_BUTTON_PRESS_MASK | GDK_POINTER_MOTION_MASK);
  g_signal_connect(w, "size-allocate", G_CALLBACK(fit), s);
  g_signal_connect(w, "draw", G_CALLBACK(draw), s);
  g_signal_connect(w, "map", G_CALLBACK(mapped), s);
  g_signal_connect(w, "unmap", G_CALLBACK(unmapped), s);
  g_signal_connect(w, "button-press-event", G_CALLBACK(press), s);
  g_signal_connect(w, "motion-notify-event", G_CALLBACK(motion), s);
  return w;
}

void od_workshop_here(GtkWidget *w, gboolean here) {
  Shop *s = shop(w);
  if (s->here == here) return;
  s->here = here;
  if (here) go(s, LAND, .5);
  if (gtk_widget_get_mapped(w)) step(w, s);
}

gboolean od_workshop_seat(GtkWidget *w, GtkWidget *rel, int *x, int *y) {
  Shop *s = shop(w);
  return s->p && gtk_widget_get_mapped(w) && gtk_widget_translate_coordinates(w, rel, left_of(w, s) + ME * OD_PX, top_of(w, s) + (floor_of(s) - PM_H + 2) * OD_PX, x, y);
}
