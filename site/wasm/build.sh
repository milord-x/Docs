#!/bin/sh
set -e
cd "$(dirname "$0")"
ROOT=../..
ZIG=${ZIG:-zig}
B=$(mktemp -d)
trap 'rm -rf "$B"' EXIT
mkdir -p "$B/pixel"
cp "$ROOT"/src/pixel/*.c "$ROOT"/src/pixel/*.h "$B/pixel/"
cp stub/theme.h "$B/"
sed -i 's/float hmin = layer ? .10f : .20f, hadd = layer ? .24f : .28f;/float hmin = layer ? .10f : .13f, hadd = layer ? .24f : .15f;/' "$B/pixel/scene.c"
sed -i 's/for (int range = 0; range < 2; range++) for (int x = 0; x < w->w; x++) {/for (int range = 0; range < 0; range++) for (int x = 0; x < w->w; x++) {/' "$B/pixel/scene.c"
grep -q 'range < 0; range++' "$B/pixel/scene.c" || { echo "scene.c changed: update the mountains line in build.sh"; exit 1; }
grep -q 'layer ? .10f : .13f' "$B/pixel/scene.c" || { echo "scene.c changed: update the far houses line in build.sh"; exit 1; }
sed -i 's/  if (s->sky.feast || s->sky.spook) feast_lights(s, p, t);/  if (FALSE) feast_lights(s, p, t);/' "$B/pixel/scene.c"
grep -q 'if (FALSE) feast_lights' "$B/pixel/scene.c" || { echo "scene.c changed: update the garland line in build.sh"; exit 1; }
sed -i 's|^  if (cold > 0) for (int x = 0; x < g->w; x++) {$|  if (FALSE) for (int x = 0; x < g->w; x++) {|; s|^  if (drip > 0) for (int k = 0; k \* 4 < g->w; k++) {$|  if (FALSE) for (int k = 0; k * 4 < g->w; k++) {|' "$B/pixel/weather.c"
[ "$(grep -c 'if (FALSE) for' "$B/pixel/weather.c")" = 2 ] || { echo "weather.c changed: update the frost lines in build.sh"; exit 1; }
cat street.c >> "$B/pixel/scene.c"
cat desk-extra.c >> "$B/pixel/desk.c"
python3 font.py "$ROOT/data/pixel.font" "$B/font.c"
python3 figures.py "$ROOT/src/pixel/figure.c" figure-extra.c "$B/pixel/figure.c"
cd "$B/pixel"
"$ZIG" cc -target wasm32-wasi -mexec-model=reactor -O2 -flto -std=gnu11 -w \
  -I"$B" -I"$OLDPWD/stub" -I. \
  px.c mascot.c acts.c cat.c desk.c weather.c life.c words.c scene.c figure.c "$OLDPWD/stub/glib.c" "$B/font.c" \
  -Wl,--export=malloc -Wl,--export=free -Wl,--strip-all \
  -o "$OLDPWD/../public/pixel.wasm"
ls -la "$OLDPWD/../public/pixel.wasm"
