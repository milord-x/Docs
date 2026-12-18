#!/bin/sh
set -e
unset WAYLAND_DISPLAY GTK_MODULES; export DISPLAY=:77
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/../.." && pwd)
W=${DOCS_WIN:-$HOME/.cache/docs-win}; export DOCS_WIN_ROOT=$W/root
OUT=${1:-$W/stage}
PKGS="gtk3 librsvg libmupdf djvulibre libarchive libxml2 md4c libgsf json-glib libsoup3 openssl enchant hunspell fontconfig gettext-runtime adwaita-icon-theme hicolor-icon-theme"
mkdir -p "$W/db" "$W/pkgs"
if [ ! -d "$W/db/x" ] || [ -n "$REFRESH" ]; then
  curl -sSfL -o "$W/db/ucrt64.db" https://repo.msys2.org/mingw/ucrt64/ucrt64.db
  rm -rf "$W/db/x"; mkdir -p "$W/db/x"; tar -xf "$W/db/ucrt64.db" -C "$W/db/x"
fi
python3 -I "$HERE/fetch.py" "$W/db" "$W/pkgs" "$W/root" $PKGS
FF=9.1
if [ ! -f "$W/root/ucrt64/lib/pkgconfig/libavcodec.pc" ]; then
  mkdir -p "$W/ffmpeg"
  [ -f "$W/ffmpeg/ffmpeg-$FF.tar.xz" ] || curl -sSfL -o "$W/ffmpeg/ffmpeg-$FF.tar.xz" "https://ffmpeg.org/releases/ffmpeg-$FF.tar.xz"
  echo "1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433  $W/ffmpeg/ffmpeg-$FF.tar.xz" | sha256sum -c -
  tar -xf "$W/ffmpeg/ffmpeg-$FF.tar.xz" -C "$W/ffmpeg"
  FF_TARGET=mingw "$HERE/../ffmpeg.sh" "$W/ffmpeg/ffmpeg-$FF" /ucrt64 "$W/root"
fi
sed "s#@ROOT@#$W/root#; s#@HERE@#$HERE#" "$HERE/cross.ini.in" > "$W/cross.ini"
[ -f "$W/build/build.ninja" ] || meson setup "$W/build" "$SRC" --cross-file "$W/cross.ini" --prefix=/ -Dbuildtype=release
ninja -C "$W/build"
if [ -d "$W/prefix" ]; then
  WINEPREFIX="$W/prefix" WINEDEBUG=-all wine reg add 'HKCU\Software\Wine\Drivers' /v Graphics /d x11 /f >/dev/null 2>&1 || true
  WINEPREFIX="$W/prefix" WINEDEBUG=-all wine reg add 'HKCU\Software\Wine\Drivers' /v Audio /d '' /f >/dev/null 2>&1 || true
fi
python3 -I "$HERE/stage.py" "$W/build" "$W/root" "$OUT"

VERSION=$(sed -n "s/^  version: '\(.*\)',$/\1/p" "$SRC/meson.build")
python3 "$HERE/gen-assoc.py" >/dev/null
if command -v ISCC.exe >/dev/null 2>&1; then
  (cd "$HERE" && ISCC.exe /Q /DVersion="$VERSION" /DStage="$OUT" /DOut="$W/dist" docs.iss)
elif [ -f "$W/prefix/drive_c/InnoSetup/ISCC.exe" ]; then
  mkdir -p "$W/dist"
  (cd "$HERE" && env -u WAYLAND_DISPLAY WINEPREFIX="$W/prefix" WINEDEBUG=-all DISPLAY=:77 wine 'C:\InnoSetup\ISCC.exe' /Q /DVersion="$VERSION" \
    "/DStage=$(WINEPREFIX="$W/prefix" winepath -w "$OUT")" "/DOut=$(WINEPREFIX="$W/prefix" winepath -w "$W/dist")" docs.iss 2>/dev/null)
fi
ls "$W/dist" 2>/dev/null
