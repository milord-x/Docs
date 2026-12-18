void desk_trick(Desk *d, int act, double t);
int desk_x(const Desk *d);

#define EXPORT(name) __attribute__((export_name(#name)))
enum { GROUND = 22 };

static Scene *street;
static int posts[16], nposts;
static guint32 *rgba;

static Rgb street_light_at(const Scene *s, int x, int y) {
  Rgb l = s->ambient;
  if (s->lamp > .05f) for (int i = 0; i < nposts; i++) {
    float w = .95f * cone(x - posts[i], y - (s->desk - 33), 1.0f);
    l.r += w * s->lamp * 1.06f; l.g += w * s->lamp * .80f; l.b += w * s->lamp * .46f;
  }
  return l;
}

static guint32 street_tint(guint32 c, int x, int y, gpointer data) {
  Rgb l = street_light_at(data, x, y);
  l.r = .58f + l.r * .50f; l.g = .57f + l.g * .50f; l.b = .60f + l.b * .46f;
  Rgb v = px_rgb(c);
  return px_pack((Rgb){MIN(1, v.r * l.r), MIN(1, v.g * l.g), MIN(1, v.b * l.b)});
}

static void ground_put(Scene *s, int x, int y, guint32 c, gboolean grain) {
  if (x < 0 || y < 0 || x >= s->w || y >= s->h) return;
  px_set(s->room, x, y, lit(px_rgb(c), street_light_at(s, x, y), x, y, grain));
}

static void post(Scene *s, int x) {
  int g = s->desk;
  for (int y = g - 32; y < g; y++) { ground_put(s, x, y, 0x3a4152, FALSE); ground_put(s, x + 1, y, 0x2a303e, FALSE); }
  for (int i = -2; i < 4; i++) ground_put(s, x + i, g - 1, 0x2a303e, FALSE);
  for (int i = -1; i < 3; i++) ground_put(s, x + i, g - 2, 0x3a4152, FALSE);
  for (int i = -3; i < 5; i++) ground_put(s, x + i, g - 34, 0x2a303e, FALSE);
  for (int i = -2; i < 4; i++) ground_put(s, x + i, g - 35, 0x3a4152, FALSE);
  gboolean on = s->lamp > .5f;
  for (int j = 0; j < 2; j++) for (int i = -2; i < 4; i++) {
    if (on) px_set(s->room, x + i, g - 33 + j, HEX(j ? 0xffd27a : 0xfff1c4));
    else ground_put(s, x + i, g - 33 + j, 0xc9d2e3, FALSE);
  }
}

static void street_draw(Scene *s) {
  px_clear(s->room, 0);
  int g = s->desk, W = s->w, H = s->h;
  float caps = s->now.v[WX_CAPS], wet = s->now.v[WX_RAIN];
  for (int y = g; y < H; y++) for (int x = 0; x < W; x++) {
    int r = y - g;
    guint32 c;
    if (r == 0) c = 0x9aa3b4;
    else if (r < 9) {
      gboolean joint = (r % 4 == 0) || ((x + (r / 4) * 8) % 16 == 0);
      c = joint ? 0x9098a8 : (px_hash(x / 16 + (r / 4) * 7, 5) & 3) ? 0xc4cad6 : 0xbcc3d0;
    } else if (r < 11) c = r == 9 ? 0xdde1e8 : 0x7d8597;
    else {
      c = 0x3b414f;
      if (r == 16 && (x / 9) % 2 == 0) c = 0xe9e3cf;
      if ((px_hash(x, y) & 31) == 0) c = 0x454b5a;
    }
    if (r > 0 && r < 9 && caps > .3f && px_bayer(x, y) < caps * .9f) c = 0xf4f7fb;
    if (r >= 11 && wet > .2f && ((x + y * 3) % 11 == 0) && r % 3 == 1) c = 0x5b6377;
    ground_put(s, x, y, c, r >= 11);
  }
  for (int i = 0; i < nposts; i++) post(s, posts[i]);
}

static Px *mt;

static float vn(float x, int seed) {
  int i = (int)floorf(x);
  float f = x - i, a = (px_hash(i, seed) & 1023) / 1023.f, b = (px_hash(i + 1, seed) & 1023) / 1023.f;
  f = f * f * (3 - 2 * f);
  return a + (b - a) * f;
}
static float rnd(int k, int seed) { return (px_hash(k, seed) & 4095) / 4095.f; }

typedef struct { float h, x, sl, sr, drift, depth; int id; } Peak;

#define MT_MAX 96
static int peaks_of(int layer, float S, float base, float var, int W, Peak *out) {
  int n = 0;
  for (int sub = 0; sub < 2; sub++) {
    float sp = sub ? S * .5f : S;
    int seed = 900 + layer * 31 + sub * 7;
    for (int k = (int)floorf(-W / 2.f / sp) - 4; k <= (int)ceilf(W / 2.f / sp) + 4 && n < MT_MAX; k++) {
      float px = k * sp + (rnd(k, seed) - .5f) * sp * .7f;
      float h = sub ? (base - var) * (.55f + .3f * rnd(k, seed + 1)) : base + (rnd(k, seed + 1) - .5f) * 2 * var;
      float sl = .62f + .55f * rnd(k, seed + 2), sr = .62f + .55f * rnd(k, seed + 3);
      float depth = rnd(k, seed + 5) + (sub ? .45f : 0);
      out[n++] = (Peak){h, px, sl, sr, (rnd(k, seed + 4) - .5f) * .5f, depth, k * 2 + sub};
    }
  }
  return n;
}
static float peak_at(const Peak *p, float rx) { float dx = rx - p->x; return p->h - fabsf(dx) * (dx < 0 ? p->sl : p->sr); }

static float ridge(int layer, const Peak *pk, int n, float rx) {
  float best = -1e9f;
  for (int i = 0; i < n; i++) best = MAX(best, peak_at(&pk[i], rx));
  float rough = (vn(rx / 7.f, 70 + layer) - .5f) * (3.f - layer * .6f) + (vn(rx / 2.3f, 80 + layer) - .5f) * 2.f;
  return best + rough;
}

static const Peak *owner(const Peak *pk, int n, float rx, float hgt, float *gap) {
  const Peak *o = NULL, *top = &pk[0];
  float tv = -1e9f;
  for (int i = 0; i < n; i++) {
    float v = peak_at(&pk[i], rx);
    if (v > tv) { tv = v; top = &pk[i]; }
    if (hgt <= v && (!o || pk[i].depth > o->depth)) o = &pk[i];
  }
  if (!o) o = top;
  *gap = peak_at(o, rx) - hgt;
  return o;
}

static void mountains(Scene *s) {
  int W = s->w, G = s->desk;
  if (!mt || mt->w != W || mt->h != s->h) { px_free(mt); mt = px_new(W, s->h); }
  px_clear(mt, 0);
  Rgb low = s->low, amb = s->ambient;
  float lum = (amb.r + amb.g + amb.b) / 3, night = 1 - CLAMP(lum * 1.15f, 0, 1);
  float cover = s->now.v[WX_COVER], fog = s->now.v[WX_FOG], caps = s->now.v[WX_CAPS];
  int season = s->sky.season;
  gboolean sun_left = s->sunx < W / 2;
  static const float AIR[3] = {.58f, .36f, .16f};
  static const float TOP[3] = {.56f, .46f, .37f};
  static const float VAR[3] = {.12f, .09f, .07f};
  static const float SP[3] = {.42f, .31f, .25f};
  for (int layer = 0; layer < 3; layer++) {
    float S = SP[layer] * G, base = TOP[layer] * G, var = VAR[layer] * G;
    float line = base * (season == 0 ? .68f : season == 2 ? .90f : .78f) - caps * base * .12f;
    Rgb lit = px_mix(px_rgb(0x7b86a3), px_rgb(0xa08672), .3f), shade = px_rgb(0x3f4b70), deep = px_rgb(0x2c355a);
    Rgb haze = px_mix(s->mids, low, .45f);
    Rgb snow = px_rgb(0xf6f8ff), snow_shade = px_rgb(0xaab8db);
    lit = px_mix(lit, low, .22f + .2f * cover);
    snow = px_mix(snow, low, .16f);
    float flat = .55f * cover;
    shade = px_mix(shade, lit, flat * .6f); snow_shade = px_mix(snow_shade, snow, flat * .5f);
    float air = CLAMP(AIR[layer] + fog * .35f + cover * .08f, 0, .92f);
    Peak P[MT_MAX];
    int np = peaks_of(layer, S, base, var, W, P);
    for (int x = 0; x < W; x++) {
      float rx = x - W / 2.f, top = ridge(layer, P, np, rx);
      int y0 = (int)floorf(G - top);
      if (y0 >= G) continue;
      for (int y = MAX(0, y0); y < G; y++) {
        float hgt = G - y, gap;
        const Peak *o = owner(P, np, rx, hgt, &gap);
        Peak pk = *o;
        float off = rx - pk.x, down = pk.h - hgt;
        gboolean front = gap < 1.6f && hgt < top - 2;
        float edge = (vn(y / 4.f, 300 + pk.id) - .5f) * 4 + down * pk.drift;
        gboolean sunny = sun_left ? off < edge : off > edge;
        float e = fabsf(off - edge);
        if (e < 1.5f && px_bayer(x, y) < .5f) sunny = !sunny;
        float slant = off < 0 ? -.7f : .7f, gully = vn((x + (y - y0) * slant) / 2.6f, 400 + layer);
        Rgb c = sunny ? lit : shade;
        if (gully > .7f) c = px_mix(c, deep, sunny ? .35f : .55f);
        else if (gully < .2f && sunny) c = px_mix(c, px_rgb(0xffffff), .06f);
        float sl = line + (vn(x / 5.f, 500 + layer) - .5f) * 7 - (gully > .62f ? (gully - .62f) * 40 : 0);
        if (hgt > sl && !(gully < .25f && hgt < sl + 3)) c = sunny ? snow : snow_shade;
        if (y == y0 || y == y0 + 1) {
          if (sunny) c = px_mix(c, px_rgb(0xffffff), y == y0 ? .22f : .08f);
        }
        else if (front) c = sunny ? px_mix(c, px_rgb(0xffffff), .14f) : px_mix(c, deep, .45f);
        float foot = CLAMP((float)(y - (G - base * .55f)) / (base * .55f), 0, 1);
        float a = air + (1 - air) * floorf((foot * foot * .55f) * 4 + px_bayer(x, y)) / 4;
        c = px_mix(c, haze, CLAMP(a, 0, 1));
        c = px_mix(c, px_mix(px_rgb(0x0b1230), low, .25f), night * (.78f - layer * .04f));
        px_set(mt, x, y, px_pack(c));
      }
    }
  }
  for (int i = 0; i < W * s->h; i++) if (mt->d[i] && !s->town->d[i]) s->town->d[i] = mt->d[i];
}

EXPORT(street_new) int street_new(int w, int h) {
  if (street) { drop(street); desk_free(street->desk_life); g_free(street); }
  Scene *s = street = scene_new();
  w = CLAMP(w, 60, 1200); h = CLAMP(h, 60, 600);
  s->room = px_new(w, h); s->out = px_new(w, h); s->town = px_new(w, h); s->still = px_new(w, h); s->frame = px_new(w, h);
  s->w = w; s->h = h; s->mid = w / 2; s->hero = h;
  s->desk = h - GROUND;
  s->win = (Box){0, 0, w, s->desk};
  int half = MIN(w / 2 - 6, 150);
  s->dl = s->mid - half; s->dr = s->mid + half;
  s->cat = s->dr - 26;
  s->m0 = s->m1 = s->mid - 30;
  nposts = 0;
  for (int x = (w % 120) / 2 + 20; x < w - 6 && nposts < 16; x += 120) posts[nposts++] = x;
  free(rgba);
  rgba = calloc((size_t)w * h, 4);
  return w;
}

EXPORT(street_sky) void street_sky(double hour, double rise, double set, double moon, int season, int day, int winter, int feast, double to_new, int spook, int shower) {
  Sky k = {.hour = hour, .rise = rise, .set = set, .moon = moon, .season = season, .day = day, .winter = winter, .feast = feast, .to_new = to_new, .spook = spook, .shower = shower};
  Scene *s = street;
  int a, b;
  float t;
  s->sky = k; s->lit = TRUE; s->fresh = TRUE;
  px_hat = k.feast ? 1 : k.spook ? 2 : 0;
  day_key(&k, &a, &b, &t);
  s->top = key_rgb(a, b, t, 0); s->mids = key_rgb(a, b, t, 1); s->low = key_rgb(a, b, t, 2);
  s->ambient = key_rgb(a, b, t, 3);
  s->dark = s->lamp = K[a].lamp + (K[b].lamp - K[a].lamp) * t;
  s->usual = (Wx){{[WX_COVER] = .3f, [WX_WIND] = .14f, [WX_SNOW] = k.winter && k.day % 5 != 2 ? .5f : 0, [WX_CAPS] = k.winter}};
  if (!s->set) s->now = s->usual;
  if (k.spook) {
    float d = ss(.2f, 1, s->dark);
    s->top = px_mix(s->top, px_rgb(0x1c0a48), .85f * d); s->mids = px_mix(s->mids, px_rgb(0x64209a), .85f * d); s->low = px_mix(s->low, px_rgb(0xe0561c), .7f * d);
  }
  weather_light(s);
  px_clear(s->town, 0);
  sky_draw(s);
  mountains(s);
  street_draw(s);
}

static Wx relit;
EXPORT(street_weather) void street_weather(int code, double cloud, double degrees, double wind, double from, double depth, int soft, double t) {
  Wx w = wx_make(code, cloud, degrees, wind, from, depth);
  scene_weather(street, &w, t, soft);
  if (!soft) settle(street, t);
}
EXPORT(street_relight) int street_relight(double t) {
  (void)relit;
  return scene_turns(street, t);
}

static Place street_place(Scene *s, double t) {
  Place pl = place_of(s, t);
  pl.lamp = pl.cup = pl.plant = pl.tree = pl.screen_x = pl.screen_w = 0;
  pl.home = s->m0;
  pl.cat = 0;
  pl.width = MIN(pl.width, 240);
  pl.edge = px_mix(px_rgb(0x8ea6d8), px_rgb(0x4a4a55), 1 - s->lamp * .6f);
  return pl;
}

EXPORT(street_frame) guint32 *street_frame(double t) {
  Scene *s = street;
  const Box *w = &s->win;
  Px *p = s->frame;
  settle(s, t);
  Glass g = glass_of(s, t);
  if (s->fresh) { s->midnight = t + s->sky.to_new; s->fresh = FALSE; }
  int W = s->w, f8 = (int)(t * 8);
  memcpy(p->d, s->out->d, (size_t)W * s->h * 4);
  float stars = s->dark * (1 - ss(.45f, .95f, s->now.v[WX_COVER])) * (1 - s->now.v[WX_FOG]);
  if (stars > .2f) for (int k = 0; k < w->w * w->h / 70; k++) {
    guint32 r = px_hash(k, 11);
    int x = w->x + r % w->w, y = w->y + (r >> 12) % MAX(1, (int)(w->h * .62f));
    if (hypotf(x - s->sunx, y - s->suny) < 8) continue;
    float tw = .55f + .45f * sinf(t * (.6f + (r >> 24 & 7) * .22f) + k), a = floorf(tw * 4) / 4 * stars * ((r >> 27 & 3) ? .5f : 1);
    inside(s, p, x, y, px_pack(px_mix(px_rgb(px_get(p, x, y)), px_rgb((r >> 29) ? 0xffffff : 0x9fc4ff), a)));
  }
  if (s->sky.spook) spook_sky(&g, &s->now);
  life_sky(&g, &s->now, TRUE);
  wx_sky(&g, &s->now);
  gboolean calm = s->now.v[WX_COVER] < .75f && s->now.v[WX_RAIN] < .05f;
  if (s->dark < .2f && !s->sky.winter && calm) for (int k = 0; k < 3; k++) {
    double c = fmod(t * 5 + k * 9, w->w + 160);
    int x = w->x - 20 + c, y = w->y + w->h * .24 + k * 3 + sin(t * 1.3 + k) * 2, up = (f8 / 2 + k) & 1;
    static const int dx[5] = {-2, -1, 0, 1, 2};
    for (int i = 0; i < 5; i++) inside(s, p, x + dx[i], y - (abs(dx[i]) == (up ? 2 : 1)), HEX(0x1a2440));
  }
  if (s->sky.feast) { sleigh(s, p, t); rockets(s, p, t); }
  for (int y = 0; y < w->h; y++) {
    guint32 *q = p->d + (w->y + y) * W + w->x, *c = s->town->d + (w->y + y) * W + w->x;
    for (int x = 0; x < w->w; x++) if (c[x]) q[x] = c[x];
  }
  life_near(&g, &s->now, &s->scare);
  wx_air(&g, &s->now);
  if (s->sky.spook) spook_near(&g);
  for (int y = 0; y < s->h; y++) {
    guint32 *q = p->d + y * W, *c = s->room->d + y * W;
    if (y >= w->y + w->h) { memcpy(q, c, W * 4); continue; }
    for (int x = 0; x < W; x++) if (c[x]) q[x] = c[x];
  }
  float flash = wx_flash(&g, &s->now);
  if (flash > .05f) for (int y = s->desk; y < s->h; y++) for (int x = 0; x < W; x++) {
    guint32 *q = p->d + y * W + x;
    *q = px_pack(px_mix(px_rgb(*q), px_rgb(0xaebcff), floorf(flash * .30f * 16 + px_bayer(x, y)) / 16));
  }
  Place pl = street_place(s, t);
  desk_step(s->desk_life, &pl, t);
  desk_draw(s->desk_life, p, &pl, t, street_tint, s);
  for (int i = 0; i < W * s->h; i++) {
    guint32 c = p->d[i];
    rgba[i] = 0xff000000u | (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff);
  }
  return rgba;
}

EXPORT(street_pace) int street_pace(void) { return scene_pace(street); }
EXPORT(street_look) void street_look(int x, int y) { scene_look(street, x, y); }
EXPORT(street_hit) int street_hit(int x, int y) {
  Place pl = street_place(street, street->last);
  if (desk_hit(street->desk_life, &pl, x, y)) return 1;
  if (desk_hit_cat(street->desk_life, &pl, x, y)) return 2;
  return 0;
}
EXPORT(street_near_cat) int street_near_cat(int x, int y) { Place pl = street_place(street, street->last); return desk_near_cat(&pl, x, y); }
EXPORT(street_poke) void street_poke(double t) { desk_poke(street->desk_life, t); }
EXPORT(street_stroke) void street_stroke(double cells, double t) { desk_stroke(street->desk_life, cells, t); }
EXPORT(street_trick) void street_trick(int act, double t) { desk_trick(street->desk_life, act, t); }
EXPORT(street_cat) void street_cat(int what, double t) { desk_order_cat(street->desk_life, what, t); }
EXPORT(street_home) void street_home(int x) { street->m0 = street->m1 = CLAMP(x, 8, street->w - 30); }
EXPORT(street_where) int street_where(void) { return desk_x(street->desk_life); }
EXPORT(street_ground) int street_ground(void) { return street->desk; }
static char said[600];
EXPORT(street_text) char *street_text(void) { return said; }
EXPORT(street_say) void street_say(void) { desk_say(street->desk_life, said[0] ? said : NULL); }

void nz_steppe(const NzView *v) { (void)v; }
void nz_sky(const Glass *g, const Wx *w) { (void)g; (void)w; }
void nz_near(const Glass *g, const Wx *w) { (void)g; (void)w; }
void nz_screen(Px *p, int x, int y, int w, int h, double t) { (void)p; (void)x; (void)y; (void)w; (void)h; (void)t; }
void nz_bloom(Px *p, int x, int y, double u, PxLight l, gpointer d) { (void)p; (void)x; (void)y; (void)u; (void)l; (void)d; }
void nz_band(Px *p, int x, int y, int w, double t, gboolean (*skip)(int, int, gpointer), PxLight l, gpointer d) { (void)p; (void)x; (void)y; (void)w; (void)t; (void)skip; (void)l; (void)d; }
void nz_bunting(Px *p, int x, int y, int w, double t, PxLight l, gpointer d) { (void)p; (void)x; (void)y; (void)w; (void)t; (void)l; (void)d; }
void nz_tulips(Px *p, int x, int y, PxLight l, gpointer d) { (void)p; (void)x; (void)y; (void)l; (void)d; }
void nz_treat(Px *p, int x, int y, PxLight l, gpointer d) { (void)p; (void)x; (void)y; (void)l; (void)d; }
void nz_dombra(Px *p, int x, int y, PxLight l, gpointer d) { (void)p; (void)x; (void)y; (void)l; (void)d; }
void nz_emblem(Px *p, int x, int y, double shine, float glow) { (void)p; (void)x; (void)y; (void)shine; (void)glow; }

static Px *alone;
static guint32 *alone_rgba;
EXPORT(pose_frame) guint32 *pose_frame(int kind, double a, double t, int outline, int w, int h) {
  if (!alone || alone->w != w || alone->h != h) { px_free(alone); alone = px_new(w, h); free(alone_rgba); alone_rgba = calloc((size_t)w * h, 4); }
  px_clear(alone, 0);
  int X = (w - PM_W) / 2, lift = kind < 100 ? px_act_lift(kind, a) : 0, Y = h - PM_H - 2 - lift;
  PxRig r = kind < 100 ? px_act_rig(kind, a, t, 0, 0) : px_rig(kind - 100, kind - 100 == PM_WALK ? floor(a * 7.6) / 8 + .001 : a, 0, 0);
  px_rig_draw(alone, X, Y, &r, FALSE, NULL, NULL);
  if (kind < 100 && kind) px_act(alone, X, Y, kind, a, &r, FALSE, NULL, NULL);
  if (outline) px_outline(alone);
  for (int i = 0; i < w * h; i++) {
    guint32 c = alone->d[i];
    alone_rgba[i] = c >> 24 ? 0xff000000u | (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff) : 0;
  }
  return alone_rgba;
}
EXPORT(pose_time) double pose_time(int act) { return px_act_time(act); }
EXPORT(set_hat) void set_hat(int hat) { px_hat = hat; }

static Desk *kit;
static Px *kit_px;
static guint32 *kit_rgba;
static Place kit_place(int night, int lx, int ly) {
  Place pl = {0};
  pl.y = kit_px->h - 1; pl.left = 0; pl.right = kit_px->w - 1; pl.home = 2;
  pl.cat = (kit_px->w - CAT_W) / 2; pl.width = kit_px->w;
  pl.look_x = lx; pl.look_y = ly; pl.night = night; pl.feast = px_hat == 1;
  pl.edge = night ? px_rgb(0x8ea6d8) : px_rgb(0x4a4a55);
  return pl;
}
static int kit_night, kit_lx = -1, kit_ly = -1;
EXPORT(kitty_new) void kitty_new(int w, int h, double t) {
  if (!kit) { kit = desk_new(); desk_away(kit, TRUE, t); }
  if (!kit_px || kit_px->w != w || kit_px->h != h) { px_free(kit_px); kit_px = px_new(w, h); free(kit_rgba); kit_rgba = calloc((size_t)w * h, 4); }
}
EXPORT(kitty_look) void kitty_look(int x, int y, int night) { kit_lx = x; kit_ly = y; kit_night = night; }
EXPORT(kitty_frame) guint32 *kitty_frame(double t) {
  Place pl = kit_place(kit_night, kit_lx, kit_ly);
  desk_step(kit, &pl, t);
  px_clear(kit_px, 0);
  desk_draw(kit, kit_px, &pl, t, NULL, NULL);
  int n = kit_px->w * kit_px->h;
  for (int i = 0; i < n; i++) { guint32 c = kit_px->d[i]; kit_rgba[i] = c >> 24 ? 0xff000000u | (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff) : 0; }
  return kit_rgba;
}
EXPORT(kitty_hit) int kitty_hit(int x, int y) { Place pl = kit_place(kit_night, -1, -1); return desk_hit_cat(kit, &pl, x, y); }
EXPORT(kitty_near) int kitty_near(int x, int y) { Place pl = kit_place(kit_night, -1, -1); return desk_near_cat(&pl, x, y); }
EXPORT(kitty_stroke) void kitty_stroke(double cells, double t) { desk_stroke(kit, cells, t); }
EXPORT(kitty_order) void kitty_order(int what, double t) { desk_order_cat(kit, what, t); }
