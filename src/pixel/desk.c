#include "desk.h"
#include <math.h>
#include <string.h>

typedef enum { L_IDLE, L_WALK, L_WAIT , L_ACT, L_REACT, L_TALK, L_SLEEP, L_CHEER, L_FRIGHT } Doing;
#define REACT 1.7
enum { WAYS = 5 };
typedef struct { double born, x, y; int way; } Heart;

struct Desk {
  double now; gboolean begun;
  int land;
  int anchor;
  guint32 dice;
  Doing st;
  double at, until;
  double x, gone;
  gboolean flip;
  int goal;
  PxAct act, next, last[7];
  gboolean flip_act;
  int way, pokes, fall;
  double touched;
  gboolean away, bed;
  char *say;
  PxBubble *bubble;
  CatDo cat;
  double cat_at, cat_until, purr, stroked, next_heart;
  int cat_next;
  Heart heart[12]; int hearts;
  double bloom;
};

Desk *desk_new(void) {
  Desk *d = g_new0(Desk, 1);
  d->dice = g_random_int();
  d->cat_next = -1;
  d->bloom = d->purr = d->stroked = d->touched = -1e9;
  return d;
}
void desk_free(Desk *d) { if (!d) return; px_bubble_free(d->bubble); g_free(d->say); g_free(d); }

static guint32 dice(Desk *d) { d->dice = px_hash((int)d->dice, 97) + 0x9e3779b9u; return d->dice >> 4; }
static double some(Desk *d, double a, double b) { return a + (b - a) * (dice(d) % 4096) / 4096.; }
static gboolean luck(Desk *d, double p) { return some(d, 0, 1) < p; }

static gboolean with_cat(PxAct a) { return a == ACT_PET || a == ACT_YARN || a == ACT_FEED; }
static gboolean busy_with_cat(const Desk *d) { return (d->st == L_WALK || d->st == L_WAIT || d->st == L_ACT) && with_cat(d->st == L_ACT ? d->act : d->next); }

static void cat_do(Desk *d, CatDo what, double time, double t) { d->cat = what; d->cat_at = t; d->cat_until = t + time; d->cat_next = -1; }

static gboolean lies(CatDo c) { return c == CAT_LIE || c == CAT_SLEEP; }

static int cat_wanted(const Desk *d, double t) {
  if (!busy_with_cat(d)) return -1;
  PxAct a = d->st == L_ACT ? d->act : d->next;
  if (a == ACT_PET) return CAT_LIE;
  if (d->st != L_ACT) return CAT_SIT;
  double s = t - d->at;
  if (a == ACT_FEED) return s > 2.4 && s < 5.4 ? CAT_EAT : CAT_SIT;
  double u = fmod(s, YARN_ROUND) / YARN_ROUND;
  return u > .36 && u < .66 && s < YARN_ROUND * 4 ? CAT_PAT : CAT_SIT;
}

static void cat_step(Desk *d, const Place *pl, double t) {
  int want = cat_wanted(d, t);
  if (want >= 0) {
    if (d->cat == (CatDo)want || (d->st != L_ACT && t - d->cat_at < .8)) return;
    if (d->cat == CAT_SLEEP) { cat_do(d, CAT_YAWN, 1.8, t); return; }
    if (d->st != L_ACT && (d->cat == CAT_YAWN || d->cat == CAT_STRETCH) && t < d->cat_until) return;
    cat_do(d, want, 30, t);
    return;
  }
  if (t - d->purr < 1.2) {
    if (d->cat != CAT_SIT && d->cat != CAT_LIE) cat_do(d, d->cat == CAT_SLEEP ? CAT_LIE : CAT_SIT, 6, t);
    d->cat_until = MAX(d->cat_until, t + 3);
    return;
  }
  if (d->cat == CAT_PAT || d->cat == CAT_EAT) { cat_do(d, d->cat == CAT_EAT ? CAT_WASH : CAT_SIT, d->cat == CAT_EAT ? 5.4 : 4, t); return; }
  if (t < d->cat_until) return;
  if (d->cat_next >= 0) { int n = d->cat_next; cat_do(d, n, n == CAT_STRETCH ? 2.6 : some(d, 8, 16), t); return; }
  double r = some(d, 0, 1);
  switch (d->cat) {
  case CAT_LIE:
    if (pl->night ? r < .9 : r < .5) cat_do(d, CAT_SLEEP, pl->night ? some(d, 90, 240) : some(d, 35, 90), t);
    else if (r < .7) { cat_do(d, CAT_YAWN, 1.8, t); d->cat_next = CAT_LIE; }
    else { cat_do(d, CAT_STRETCH, 2.6, t); d->cat_next = CAT_SIT; }
    break;
  case CAT_SLEEP: cat_do(d, CAT_STRETCH, 2.6, t); d->cat_next = pl->night && luck(d, .7) ? CAT_LIE : CAT_SIT; break;
  case CAT_SIT:
    if (pl->night && r < .5) cat_do(d, CAT_LIE, some(d, 5, 12), t);
    else if (r < .26) cat_do(d, CAT_WASH, 7.2, t);
    else if (r < .46) cat_do(d, CAT_LICK, some(d, 4, 6.5), t);
    else if (r < .62) cat_do(d, CAT_WATCH, some(d, 4, 8), t);
    else if (r < .72) { cat_do(d, CAT_YAWN, 1.8, t); d->cat_next = CAT_LIE; }
    else cat_do(d, CAT_LIE, some(d, 16, 34), t);
    break;
  default: cat_do(d, CAT_SIT, some(d, 7, 16), t);
  }
}

static void heart(Desk *d, double x, double y, double t) { d->heart[d->hearts % G_N_ELEMENTS(d->heart)] = (Heart){t, x, y, d->hearts}; d->hearts++; }

void desk_stroke(Desk *d, double cells, double t) {
  d->stroked = t - d->purr > 1.2 ? cells : d->stroked + cells;
  if (d->stroked < 2.5) return;
  d->purr = t;
  if (t > d->next_heart) { d->next_heart = t + .32; heart(d, some(d, 2, 16), lies(d->cat) ? -9 : -14, t); }
}

static int spot(Desk *d, const Place *pl, PxAct a, gboolean *flip) {
  *flip = FALSE;
  switch (a) {
  case ACT_PET: *flip = TRUE; return pl->cat && d->cat != CAT_SLEEP ? pl->cat - PM_W - 1 : -1;
  case ACT_YARN: *flip = TRUE; return pl->cat && d->cat != CAT_SLEEP ? pl->cat - PM_W - 23 : -1;
  case ACT_FEED: *flip = TRUE; return pl->cat && d->cat != CAT_SLEEP ? pl->cat - PM_W - 8 : -1;
  case ACT_WATER: return pl->plant && !pl->tree ? pl->plant + 17 : -1;
  case ACT_TOY: return pl->tree ? pl->tree + 13 : -1;
  case ACT_DUST: return pl->lamp ? pl->lamp + 17 : -1;
  case ACT_WIPE: return pl->screen_w ? pl->screen_x + pl->screen_w + 1 : -1;
  case ACT_SIP: return pl->cup ? pl->cup + 11 : -1;
  default: {
    int a0 = MAX(pl->home, pl->left + 18), a1 = (pl->cat ? pl->cat - 8 : pl->right) - PM_W - 9;
    int b0 = pl->plant ? pl->plant + 36 : pl->left + 20, b1 = (pl->lamp ? pl->lamp : pl->screen_x) - PM_W - 8;
    int na = MAX(0, a1 - a0 + 1), nb = MAX(0, b1 - b0 + 1);
    if (na + nb < 2) return pl->home;
    int k = some(d, 0, na + nb);
    return k < na ? a0 + k : b0 + k - na;
  }
  }
}

static gboolean fits(const Place *pl, PxAct a) {
  switch (a) {
  case ACT_UMBRELLA: return pl->rain;
  case ACT_SCARF: return pl->cold;
  case ACT_SNOWMAN: return pl->snow;
  case ACT_SHADES: return pl->summer;
  case ACT_SCOPE: return pl->dark_clear;
  case ACT_SPARKLER: return pl->feast;
  case ACT_GHOST: case ACT_CANDY: return pl->spook;
  case ACT_DOMBRA: return pl->nauryz;
  default: return TRUE;
  }
}

static PxAct choose(Desk *d, const Place *pl, int *goal, gboolean *flip) {
  int w[ACT_N] = {0}, sum = 0;
  for (int a = ACT_IDEA; a < ACT_N; a++) {
    gboolean f;
    if (!fits(pl, a) || spot(d, pl, a, &f) < 0) continue;
    gboolean late = FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(d->last); i++) late |= d->last[i] == (PxAct)a;
    if (late) continue;
    w[a] = a >= ACT_PET ? 2 : a >= ACT_WATER ? 4 : a >= ACT_SCOPE ? 3 : 2;
    if (pl->night && (a == ACT_ROPE || a == ACT_GUITAR || a == ACT_DANCE)) w[a] = 0;
    if (a == ACT_DOMBRA) w[a] = pl->night ? 0 : 6;
    sum += w[a];
  }
  if (!sum) return ACT_NONE;
  int k = some(d, 0, sum), a = 0;
  while (k >= w[a]) k -= w[a++];
  *goal = spot(d, pl, a, flip);
  return a;
}

static void rest(Desk *d, const Place *pl, double t, double least) {
  d->st = L_IDLE; d->act = d->next = ACT_NONE; d->at = t; d->bed = FALSE;
  double a = pl->busy > 1 ? some(d, 4, 8) : pl->busy ? some(d, 8, 17) : some(d, 22, 48);
  d->until = t + MAX(least, a);
}

static void walk(Desk *d, int goal, PxAct next, double t) { d->goal = goal; d->next = next; d->st = L_WALK; d->at = t; }

static void remember(Desk *d, PxAct a) { memmove(d->last + 1, d->last, sizeof d->last - sizeof *d->last); d->last[0] = a; }

static void begin(Desk *d, PxAct a, double t) {
  d->st = L_ACT; d->act = a; d->at = t; d->until = t + px_act_time(a); d->flip = d->flip_act;
  remember(d, a);
}

static void stop(Desk *d, double t) {
  if (d->st == L_ACT) { d->fall = px_act_lift(d->act, t - d->at); if (with_cat(d->act)) { d->cat_until = t + 2; if (d->cat == CAT_PAT || d->cat == CAT_EAT) cat_do(d, CAT_SIT, 4, t); } }
  else d->fall = 0;
  d->act = d->next = ACT_NONE;
  d->bed = FALSE;
}

static double page_time(const Desk *d) { const PxBubble *b = d->bubble; return px_bubble_letters(b, b->from) * .045 + (b->from + b->per < b->n ? 1.5 : 4.2); }
static gboolean next_page(Desk *d, double t) {
  PxBubble *b = d->bubble;
  if (b->from + b->per >= b->n) return FALSE;
  b->from += b->per; d->at = t; d->until = t + page_time(d);
  return TRUE;
}

static void talk(Desk *d, const Place *pl, double t) {
  px_bubble_free(d->bubble);
  d->bubble = px_bubble_new(d->say, CLAMP(pl->width - 40, 60, 140));
  px_bubble_room(d->bubble, pl->y - PM_H - 8);
  g_clear_pointer(&d->say, g_free);
  d->st = L_TALK; d->at = t; d->until = t + page_time(d); d->act = d->next = ACT_NONE;
}

void desk_say(Desk *d, const char *text) {
  g_free(d->say);
  d->say = g_strdup(text);
  if (!text && d->st == L_TALK) d->until = d->now;
}

static gboolean at_thing(PxAct a) {
  return a == ACT_PET || a == ACT_YARN || a == ACT_FEED || a == ACT_WATER || a == ACT_TOY || a == ACT_DUST || a == ACT_WIPE || a == ACT_SIP;
}

static void moved(Desk *d, const Place *pl, int dx, int most, double t) {
  d->x += dx;
  d->goal += dx;
  gboolean flip;
  if (d->st == L_WALK && d->bed) d->goal = pl->cat ? pl->cat - PM_W - 2 : pl->home;
  else if (d->st == L_WALK && at_thing(d->next)) {
    int g = spot(d, pl, d->next, &flip);
    if (g < 0) { stop(d, t); rest(d, pl, t, 0); } else { d->goal = g; d->flip_act = flip; }
  } else if ((d->st == L_ACT && at_thing(d->act)) || (d->st == L_WAIT && at_thing(d->next))) {
    int g = spot(d, pl, d->st == L_ACT ? d->act : d->next, &flip);
    if (g < 0) { stop(d, t); rest(d, pl, t, 0); } else d->x = g;
  }
  d->goal = CLAMP(d->goal, pl->left + 2, most);
}

void desk_step(Desk *d, const Place *pl, double t) {
  if (!d->begun) {
    d->begun = TRUE; d->now = t; d->x = d->land > 0 ? d->land : pl->home;
    d->land = 0;
    rest(d, pl, t, 5);
    if (pl->night) cat_do(d, CAT_SLEEP, some(d, 60, 160), t); else cat_do(d, luck(d, .6) ? CAT_SIT : CAT_LIE, some(d, 5, 12), t);
  }
  double dt = CLAMP(t - d->now, 0, .25);
  if (t - d->now > 1) { double skip = t - d->now - .1; d->at += skip; d->until += skip; d->cat_at += skip; d->cat_until += skip; }
  d->now = t;
  int most = (pl->cat ? pl->cat : pl->right + 2) - PM_W - 1;
  if (most < pl->left + 2) most = pl->left + 2;
  if (d->anchor && pl->screen_x && pl->screen_x != d->anchor) moved(d, pl, pl->screen_x - d->anchor, most, t);
  if (pl->screen_x) d->anchor = pl->screen_x;
  d->x = CLAMP(d->x, pl->left + 2, most);
  if (d->st == L_WALK) d->goal = CLAMP(d->goal, pl->left + 2, most);
  if (d->cat_until < t - 400) d->cat_until = t;
  if (pl->cat) cat_step(d, pl, t);
  if (d->away) return;

  if (pl->cheers && d->st != L_CHEER) { stop(d, t); d->st = L_CHEER; d->at = t; }
  if (pl->bang && (d->st == L_IDLE || d->st == L_WALK || d->st == L_WAIT || d->st == L_ACT)) { stop(d, t); d->st = L_FRIGHT; d->at = t; d->until = t + 1.7; }
  if (d->say && (d->st == L_IDLE || d->st == L_WALK || d->st == L_SLEEP)) { if (d->st != L_IDLE) stop(d, t); talk(d, pl, t); }

  switch (d->st) {
  case L_CHEER: if (!pl->cheers) rest(d, pl, t, 3); break;
  case L_FRIGHT: case L_REACT: case L_TALK:
    if (d->fall > 0 && t - d->at > .07 * (d->way + 1)) { d->fall--; d->way++; }
    if (d->st == L_TALK && t > d->until && next_page(d, t)) break;
    if (t > d->until) { if (d->st == L_TALK) g_clear_pointer(&d->bubble, px_bubble_free); rest(d, pl, t, 4); }
    break;
  case L_SLEEP: if (!pl->night) { d->flip_act = FALSE; begin(d, ACT_STRETCH, t); } break;
  case L_WAIT: if (cat_wanted(d, t) == (int)d->cat || t - d->at > 4) begin(d, d->next, t); break;
  case L_WALK: {
    double way = d->goal - d->x, go = MIN(fabs(way), dt * 7.6);
    if (fabs(way) > .01) { d->flip = way < 0; d->x += way < 0 ? -go : go; d->gone += go; break; }
    d->x = d->goal;
    if (d->bed) { d->st = L_SLEEP; d->at = t; d->flip = FALSE; break; }
    if (!d->next) { rest(d, pl, t, 0); break; }
    d->flip = with_cat(d->next) ? FALSE : d->flip;
    if (with_cat(d->next)) { d->st = L_WAIT; d->at = t; } else begin(d, d->next, t);
    break;
  }
  case L_ACT:
    if (d->act == ACT_WATER && t - d->at > 4 && d->bloom < d->at) d->bloom = t;
    if (d->act == ACT_PET && t - d->at > .6 && t > d->next_heart) { d->next_heart = t + 1.1; heart(d, some(d, 1, 9), -10, t); }
    if (d->act == ACT_FEED && t - d->at > 5.2 && t > d->next_heart) { d->next_heart = t + .7; heart(d, some(d, 1, 9), -15, t); }
    if (t > d->until) { if (with_cat(d->act)) d->cat_until = t + some(d, 3, 7); rest(d, pl, t, 0); }
    break;
  case L_IDLE:
    if (pl->night && pl->busy < 2 && t - d->touched > 25 && t - d->at > 6) { walk(d, pl->cat ? pl->cat - PM_W - 2 : pl->home, ACT_NONE, t); d->bed = TRUE; break; }
    if (t < d->until) break;
    if (luck(d, pl->busy ? .58 : .5)) {
      int goal; gboolean flip;
      PxAct a = choose(d, pl, &goal, &flip);
      if (a) { d->flip_act = flip; walk(d, CLAMP(goal, pl->left + 2, most), a, t); break; }
    }
    { gboolean flip; int goal = luck(d, .5) ? spot(d, pl, ACT_IDEA, &flip) : (int)some(d, pl->left + 3, most); walk(d, CLAMP(goal, pl->left + 2, most), ACT_NONE, t); }
    break;
  }
}

void desk_away(Desk *d, gboolean away, double t) {
  d->away = away;
  if (away) { d->begun = d->begun && d->x > 0; return; }
  if (!d->begun) return;
  if (d->land > 0) { d->x = d->land; d->land = 0; }
  stop(d, t);
  d->fall = 0; d->flip = d->flip_act = FALSE;
  if (d->st != L_TALK) { d->st = L_ACT; d->act = ACT_WAVE; d->at = t + .25; d->until = t + 2; }
}

void desk_land(Desk *d, int x) { d->land = x; }

int desk_spot(const Place *pl, gboolean left) {
  if (left) {
    int b0 = pl->plant ? pl->plant + 36 : pl->left + 20, b1 = (pl->lamp ? pl->lamp : pl->screen_x) - PM_W - 8;
    if (b1 >= b0) return (b0 + b1) / 2;
  }
  return pl->home;
}

void desk_poke(Desk *d, double t) {
  d->touched = t;
  if (d->st == L_CHEER || d->away) return;
  if (d->st == L_TALK) {
    double all = d->at + px_bubble_letters(d->bubble, d->bubble->from) * .045;
    if (t < all) d->at -= all - t; else d->until = t;
    return;
  }
  if (d->st == L_REACT && t - d->at < .8) return;
  gboolean slept = d->st == L_SLEEP;
  stop(d, t);
  if (slept) { d->flip_act = FALSE; begin(d, ACT_STRETCH, t); return; }
  d->st = L_REACT; d->at = t; d->way = 0; d->until = t + REACT + d->fall * .07;
  d->pokes++;
}

gboolean desk_hit(Desk *d, const Place *pl, int x, int y) { return !d->away && x >= d->x - 2 && x < d->x + PM_W + 2 && y >= pl->y - PM_H - 4 - (d->st == L_ACT ? px_act_lift(d->act, d->now - d->at) : 0) && y <= pl->y; }
gboolean desk_hit_cat(Desk *d, const Place *pl, int x, int y) { return pl->cat && cat_hit(pl->cat, pl->y, d->cat, x, y); }
gboolean desk_near_cat(const Place *pl, int x, int y) { return pl->cat && x >= pl->cat - 6 && x < pl->cat + CAT_W + 6 && y >= pl->y - CAT_H - 7 && y <= pl->y + 3; }
gboolean desk_moves(const Desk *d) { return d->st == L_WALK || d->st == L_REACT || d->st == L_ACT || d->st == L_TALK || d->now - d->purr < 1.5; }
gboolean desk_has_cup(const Desk *d) { return d->st == L_ACT && d->act == ACT_SIP; }
double desk_bloom(const Desk *d, double t) { double a = t - d->bloom; return a < 0 || a > 240 ? 0 : MIN(1, a / 1.6) * CLAMP((240 - a) / 3, 0, 1); }

static void small(Px *p, int x, int y, guint32 c) {
  static const char a[] = "#.#\n###\n.#.";
  const PxPal pal[] = {{'#', c}, {0}};
  px_art(p, x, y, a, pal, FALSE, NULL, NULL);
}

static void ease_eyes(const Desk *d, const Place *pl, int X, int Y, int *lx, int *ly) {
  if (pl->look_x < 0) {
    int f = (int)(d->now / 1.9);
    guint32 h = px_hash(f, 31);
    *lx = h % 5 == 0 ? -1 : h % 5 == 1 ? 1 : 0; *ly = h % 11 == 3 ? -1 : 0;
    return;
  }
  *lx = pl->look_x < X - 2 ? -1 : pl->look_x > X + PM_W + 1 ? 1 : 0;
  *ly = pl->look_y > pl->y + 2 ? 1 : pl->look_y < Y - 4 ? -1 : 0;
}

void desk_draw(Desk *d, Px *p, const Place *pl, double t, PxLight light, gpointer data) {
  if (pl->cat) {
    gboolean hers = t - d->purr < 1.2, his = d->st == L_ACT && d->act == ACT_PET && t - d->at > .5;
    CatLook l = {.purr = hers || his, .eye = pl->spook ? HEX(0x7dff3a) : HEX(0xffd400), .edge = pl->edge, .cap = FALSE, .takiya = pl->nauryz};
    if (pl->look_x >= 0) { l.look_x = pl->look_x < pl->cat - 6 ? -1 : pl->look_x > pl->cat + 14 ? 1 : 0; l.look_y = pl->look_y < pl->y - 24 ? -1 : 0; }
    if (busy_with_cat(d)) l.look_x = -1;
    if (hers && !his) l.press = -((int)(t * 3) & 1);
    cat_draw(p, pl->cat, pl->y, d->cat, t, t - d->cat_at, &l);
    if (d->cat == CAT_SLEEP) { double q = fmod(t * .3, 1); int zx = pl->cat + 8 + q * 5, zy = pl->y - 12 - q * 8; guint32 was = px_get(p, zx, zy); if (was) { static const char z[] = "zzz\n.z.\nzzz"; const PxPal zp[] = {{'z', px_pack(px_mix(px_rgb(was), px_rgb(0xffffff), .9f - q * .8f))}, {0}}; px_art(p, zx, zy, z, zp, FALSE, NULL, NULL); } }
  }
  if (!d->away) {
    int X = (int)floor(d->x + .5), lift = d->st == L_ACT ? px_act_lift(d->act, t - d->at) : d->fall, Y = pl->y - PM_H - lift, lx = 0, ly = 0;
    double a = MAX(0, t - d->at);
    gboolean flip = FALSE;
    PxRig r;
    ease_eyes(d, pl, X, Y, &lx, &ly);
    switch (d->st) {
    case L_WALK: r = px_rig(PM_WALK, floor(d->gone) / 8 + .001, 0, 0); flip = d->flip; break;
    case L_ACT: flip = d->flip; r = px_act_rig(d->act, a, t, flip ? -lx : lx, ly); break;
    case L_SLEEP: r = px_rig(PM_SLEEP, t, 0, 0); break;
    case L_CHEER: r = px_rig(PM_JOY, a, 0, 0); break;
    case L_FRIGHT: r = px_rig(PM_SCARED, t, 0, 0); break;
    case L_TALK: {
      gboolean speaks = d->bubble && a * 22 < px_bubble_letters(d->bubble, d->bubble->from);
      r = px_rig(a < 1.7 ? PM_WAVE : PM_STAND, t, 0, 0); r.lips = speaks && ((int)(t * 8) & 1) ? PL_O : PL_LAUGH;
      break;
    }
    case L_REACT:
      if (d->fall) { r = px_rig(PM_SCARED, t, 0, 0); r.eye = PE_WIDE; break; }
      switch (d->pokes % WAYS) {
      case 3:
        r = px_rig(PM_STAND, t, 0, 0); r.up = -((int)(a * 9) & 1); r.lean = (int)(a * 9) & 1 ? 1 : -1; r.eye = PE_TIGHT; r.lips = PL_LAUGH;
        r.hand[0][0] = 2; r.hand[0][1] = 10; r.hand[1][0] = 8; r.hand[1][1] = 11; break;
      case 2: r = px_rig(PM_JOY, a, 0, 0); flip = (int)(a * 10) & 1; break;
      case 0:
        r = px_rig(PM_STAND, 0, 0, 0); r.up = a < .3 ? 0 : a < .5 ? 1 : 0; r.lips = PL_SMILE; r.hand[0][0] = 1; r.hand[0][1] = a < .2 ? 7 : 3; break;
      default: r = px_rig(PM_JOY, a, 0, 0);
      }
      break;
    default: r = px_rig(PM_STAND, t, lx, ly); if (t - d->touched < 12 || (int)(t / 5) % 3 == 0) r.lips = PL_SMILE;
    }
    if (d->st == L_WAIT) { r = px_rig(PM_STAND, t, 1, 0); r.turn = 1; }
    if (r.up > 0 && Y - r.up < (px_hat ? 5 : 0)) r.up = 0;
    px_rig_draw(p, X, Y, &r, flip, light, data);
    if (d->st == L_ACT && d->act) px_act(p, X, Y, d->act, a, &r, flip, light, data);
    if (d->st == L_SLEEP) for (int k = 0; k < 2; k++) {
      double q = fmod(t * .35 + k * .5, 1);
      int zx = X + 12 + q * 7, zy = Y - 1 - q * 9;
      static const char z[] = "zzz\n.z.\nzzz";
      const PxPal zp[] = {{'z', px_pack(px_mix(px_rgb(px_get(p, zx, zy)), px_rgb(0xffffff), 1 - q * .8f))}, {0}};
      px_art(p, zx, zy, z, zp, FALSE, NULL, NULL);
    }
    if (d->st == L_REACT && !d->fall) {
      double q = a / REACT;
      if (d->pokes % WAYS == 4) for (int k = 0; k < 4; k++) { double v = q - k * .12; if (v > 0) small(p, X - 5 + k * 6 + lround(sin(v * 7 + k)), Y - 1 - v * 14, px_brand[(k + 3) & 3]); }
      else if (d->pokes % WAYS == 1 || d->pokes % WAYS == 2) for (int k = 0; k < 4; k++) { double g = k * G_PI / 2.4 + .55 + G_PI; px_set(p, X + 5 + cos(g) * (6 + q * 11), Y + 4 + sin(g) * (5 + q * 9) + q * q * 6, px_brand[k]); }
    }
  }
  for (guint i = 0; i < G_N_ELEMENTS(d->heart); i++) {
    const Heart *h = &d->heart[i];
    double q = (t - h->born) / 1.7;
    if (!pl->cat || !h->born || q < 0 || q > 1) continue;
    int hx = pl->cat + h->x + lround(sin(q * 7 + h->way) * 1.5), hy = pl->y + h->y - lround(q * 16);
    if (q < .12 || q > .9) small(p, hx + 1, hy + 1, h->way % 3 ? HEX(0xff2d3f) : HEX(0xff8fa8));
    else { static const char big[] = ".r.r.\nrwrrr\nrrrrr\n.rrr.\n..r.."; const PxPal hp[] = {{'r', h->way % 3 ? HEX(0xff2d3f) : HEX(0xff6f8a)}, {'w', HEX(0xffffff)}, {0}}; px_art(p, hx, hy, big, hp, FALSE, NULL, NULL); }
  }
  if (d->st == L_TALK && d->bubble && !d->away) px_bubble(p, d->bubble, (int)d->x + 5, pl->y - PM_H - (px_hat ? 5 : 2), (t - d->at) * 22, 4, pl->width - 4);
}

void desk_order(Desk *d, const Place *pl, PxAct act, double t) {
  gboolean flip;
  int goal = spot(d, pl, act, &flip);
  stop(d, t);
  if (goal < 0) { rest(d, pl, t, 0); return; }
  d->flip_act = flip; d->x = goal; d->next = act;
  if (with_cat(act)) { d->st = L_WAIT; d->at = t; d->flip = FALSE; } else begin(d, act, t);
}
void desk_order_cat(Desk *d, CatDo what, double t) { cat_do(d, what, 8, t); }
