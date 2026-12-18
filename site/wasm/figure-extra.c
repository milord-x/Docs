#define FIG_EXPORT(name) __attribute__((export_name(#name)))
static Fig figs[OD_FIG_N];
static Px *fig_out;
static guint32 *fig_rgba;

FIG_EXPORT(fig_w) int fig_w(int kind) { return kind >= 0 && kind < OD_FIG_N ? size[kind].w + 2 : 0; }
FIG_EXPORT(fig_h) int fig_h(int kind) { return kind >= 0 && kind < OD_FIG_N ? size[kind].h + 2 : 0; }
FIG_EXPORT(fig_frame) guint32 *fig_frame(int kind, double t, double h, int light, int lx, int ly) {
  if (kind < 0 || kind >= OD_FIG_N) return NULL;
  Fig *f = &figs[kind];
  if (!f->p) { f->kind = kind; f->cell = OD_PX; f->p = px_new(size[kind].w, size[kind].h); }
  render(f, t, h, lx, ly);
  int cw = f->p->w, ch = f->p->h, OW = cw + 2, OH = ch + 2;
  if (!fig_out || fig_out->w != OW || fig_out->h != OH) { px_free(fig_out); fig_out = px_new(OW, OH); free(fig_rgba); fig_rgba = calloc((size_t)OW * OH, 4); }
  px_clear(fig_out, 0);
  guint32 floor_ = HEX(0x202020), line = HEX(0x262626);
  guint32 ink = HEX(0x8f939d), pale = HEX(0xd6d2c8);
#define SOLID(X, Y) ({ guint32 c_ = px_get(f->p, X, Y); c_ && c_ != floor_ && c_ != line; })
  for (int j = -1; j <= ch; j++) for (int i = -1; i <= cw; i++) {
    guint32 c = px_get(f->p, i, j);
    if (light && (c == floor_ || c == line)) c = pale;
    if (c) px_set(fig_out, i + 1, j + 1, c);
    if (light && (!c || c == pale) && (SOLID(i - 1, j) || SOLID(i + 1, j) || SOLID(i, j - 1) || SOLID(i, j + 1))) px_set(fig_out, i + 1, j + 1, ink);
  }
#undef SOLID
  for (int i = 0; i < OW * OH; i++) { guint32 c = fig_out->d[i]; fig_rgba[i] = c >> 24 ? 0xff000000u | (c & 0xff) << 16 | (c & 0xff00) | (c >> 16 & 0xff) : 0; }
  return fig_rgba;
}
