#!/bin/sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/../.." && pwd)
export DEPS=${DEPS:-$HOME/docs-deps} WORK=${WORK:-$HOME/docs-work}
OUT=${1:-$HOME/docs-dist}
export MACOSX_DEPLOYMENT_TARGET=${MACOSX_DEPLOYMENT_TARGET:-$(sw_vers -productVersion | cut -d. -f1).0}
export LDFLAGS="${LDFLAGS} -headerpad_max_install_names"
"$HERE/deps.sh"
HB=$(brew --prefix)
PKG_CONFIG_PATH="$DEPS/lib/pkgconfig"
for k in libarchive libxml2 openssl@3 icu4c libffi; do
  [ -d "$HB/opt/$k/lib/pkgconfig" ] && PKG_CONFIG_PATH="$PKG_CONFIG_PATH:$HB/opt/$k/lib/pkgconfig"
done
export PKG_CONFIG_PATH
VERSION=$(sed -n "s/^  version: '\(.*\)',$/\1/p" "$SRC/meson.build")
B=$WORK/build; I=$WORK/install
[ -f "$B/build.ninja" ] || meson setup "$B" "$SRC" --prefix=/ -Dbuildtype=release -Db_ndebug=true \
  -Dc_link_args=-headerpad_max_install_names
ninja -C "$B"
rm -rf "$I"; DESTDIR="$I" meson install -C "$B" --quiet
mkdir -p "$OUT"
python3 "$HERE/bundle.py" "$I" "$DEPS" "$OUT" "$VERSION"
plutil -lint "$OUT/Docs.app/Contents/Info.plist"
T=$(mktemp -d); bad=0
for f in "$SRC"/tests/plan.* "$SRC/tests/sales.xlsx" "$SRC/tests/list.md"; do
  r=$(env -i HOME="$T" PATH=/usr/bin:/bin XDG_CONFIG_HOME="$T/cfg" XDG_CACHE_HOME="$T/cache" OD_LANG=en \
    "$OUT/Docs.app/Contents/MacOS/docs" --probe "$f" "$T" 2>"$T/err" | grep '^state=' || true)
  echo "$(basename "$f"): ${r:-crash}"
  case $r in state=ok*) ;; *) bad=1; tail -5 "$T/err" ;; esac
done
rm -rf "$T"
[ $bad = 0 ] || { echo "Docs.app failed on a document"; exit 1; }
