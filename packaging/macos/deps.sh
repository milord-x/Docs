#!/bin/sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
DEPS=${DEPS:-$HOME/docs-deps}; WORK=${WORK:-$HOME/docs-work}
mkdir -p "$DEPS" "$WORK"
JOBS=$(sysctl -n hw.ncpu)

brew install --quiet meson ninja groff pkgconf python@3 librsvg gtk+3 adwaita-icon-theme hicolor-icon-theme \
  glib-networking gsettings-desktop-schemas djvulibre libarchive libxml2 md4c libgsf json-glib libsoup openssl@3 \
  hunspell fontconfig freetype harfbuzz gettext ca-certificates autoconf automake libtool nasm
HB=$(brew --prefix)
PKG_CONFIG_PATH="$DEPS/lib/pkgconfig"
for k in libarchive libxml2 openssl@3 icu4c libffi; do
  [ -d "$HB/opt/$k/lib/pkgconfig" ] && PKG_CONFIG_PATH="$PKG_CONFIG_PATH:$HB/opt/$k/lib/pkgconfig"
done
export PKG_CONFIG_PATH

get() {
  [ -f "$WORK/$3" ] || curl -sSfL -o "$WORK/$3" "$1"
  echo "$2  $WORK/$3" | shasum -a 256 -c -
}

if [ ! -f "$DEPS/lib/pkgconfig/mupdf.pc" ]; then
  get https://mupdf.com/downloads/archive/mupdf-1.28.5-source.tar.gz 98a5c10cda20c3992cdf76ff6b2a1149c32bd79cc796d3f703230b1185b7e934 mupdf.tgz
  rm -rf "$WORK/mupdf"; mkdir "$WORK/mupdf"; tar -xzf "$WORK/mupdf.tgz" -C "$WORK/mupdf" --strip-components 1
  make -C "$WORK/mupdf" -j"$JOBS" build=release shared=yes HAVE_X11=no HAVE_GLUT=no HAVE_CURL=no HAVE_WEBVIEW=no \
    XLIB_LDFLAGS="-install_name @rpath/libmupdf.dylib -headerpad_max_install_names" prefix="$DEPS" install-libs
  rm -f "$DEPS/lib/libmupdf.dylib"; cp "$WORK/mupdf/build/shared-release/libmupdf.dylib" "$DEPS/lib/libmupdf.dylib"
  mkdir -p "$DEPS/lib/pkgconfig"
  cat > "$DEPS/lib/pkgconfig/mupdf.pc" <<PC
prefix=$DEPS
libdir=\${prefix}/lib
includedir=\${prefix}/include
Name: mupdf
Description: Library for rendering PDF documents
Version: 1.28.5
Libs: -L\${libdir} -lmupdf
Cflags: -I\${includedir}
PC
  mkdir -p "$DEPS/share/licenses/mupdf"; cp "$WORK/mupdf/COPYING" "$DEPS/share/licenses/mupdf/"
fi

if [ ! -f "$DEPS/lib/pkgconfig/enchant-2.pc" ]; then
  get https://github.com/rrthomas/enchant/releases/download/v2.8.22/enchant-2.8.22.tar.gz f3e79415f72d9a164093fda774f38744549ce7ce8203e644e3034d858204b32d enchant.tgz
  rm -rf "$WORK/enchant"; mkdir "$WORK/enchant"; tar -xzf "$WORK/enchant.tgz" -C "$WORK/enchant" --strip-components 1
  (cd "$WORK/enchant" && ./configure --prefix="$DEPS" --enable-relocatable --disable-static --with-hunspell --with-applespell \
     --without-aspell --without-nuspell --without-hspell --without-voikko --without-zemberek && make -j"$JOBS" && make install)
  mkdir -p "$DEPS/share/licenses/enchant"; cp "$WORK/enchant/COPYING.LIB" "$DEPS/share/licenses/enchant/"
fi

if [ ! -f "$DEPS/lib/pkgconfig/libavcodec.pc" ]; then
  get https://ffmpeg.org/releases/ffmpeg-9.1.tar.xz 1a4d394ae63d190a526cd052eb4415c156b5c5e2df37efab41a7de0b8fde2433 ffmpeg.tar.xz
  rm -rf "$WORK/ffmpeg"; mkdir "$WORK/ffmpeg"; tar -xJf "$WORK/ffmpeg.tar.xz" -C "$WORK/ffmpeg" --strip-components 1
  "$HERE/../ffmpeg.sh" "$WORK/ffmpeg" "$DEPS"
  mkdir -p "$DEPS/share/licenses/ffmpeg"; cp "$WORK/ffmpeg/COPYING.LGPLv2.1" "$WORK/ffmpeg/LICENSE.md" "$DEPS/share/licenses/ffmpeg/"
fi

C=ff5f6bca9517e1875f133deba6cc680c1212a936
mkdir -p "$DEPS/share/fonts/docs"
while read -r sum f; do
  out="$DEPS/share/fonts/docs/$(echo "$f" | tr / -)"
  [ -f "$out" ] || curl -sSfL -o "$out" "https://raw.githubusercontent.com/google/fonts/$C/ofl/$f"
  echo "$sum  $out" | shasum -a 256 -c -
done <<FONTS
f6418f708baede9789daef5d458c0f53d2a888af9820e8062934e504fedc6595 carlito/Carlito-Regular.ttf
bb5d20f79b82599ec72983597437373a80f2d2085fa91fc144fd74e876a594db carlito/Carlito-Bold.ttf
0b019225e58d702bfedcbd35c21696769f8ee115cb6343f84c2f240312450d1c carlito/Carlito-Italic.ttf
b32928186c119599e03ca6a1ffc680fdcb7fac95772f4b95d989cf6cd3861517 carlito/Carlito-BoldItalic.ttf
58402f82a7c332a700294988fe7554fbb0a63a8d27ccc1ee3bbc640311990a00 carlito/OFL.txt
f1e899278b7b4491aba5b6a8253c4b04c050cc59b21865be5c37559a775153cd caladea/Caladea-Regular.ttf
ae3cb2dcbc925809dd29d2a44e9802211cab66be541bacbfc9c08c74b27c3742 caladea/Caladea-Bold.ttf
4359a8e24f748b6447b1ff6d7a174febe70961d29f8bb8634b56dacd740a3deb caladea/Caladea-Italic.ttf
ccabaa7b7e2fdf253d2b1a5fa699dd8a3df8d835a9eb285ad82631a677eb76c0 caladea/Caladea-BoldItalic.ttf
ccdab61d371d8c8683a128a92cd7d498dbdb1d37689f7cb21f1bf6b16658d213 caladea/OFL.txt
FONTS
echo "deps in $DEPS"
