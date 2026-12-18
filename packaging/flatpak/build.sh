#!/bin/sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/../.." && pwd)
W=${DOCS_FLATPAK:-$HOME/.cache/docs-flatpak}; OUT=${1:-$HOME/.cache/docs-dist}
VERSION=$(sed -n "s/^  version: '\(.*\)',$/\1/p" "$SRC/meson.build")
mkdir -p "$W" "$OUT"; cd "$W"
flatpak-builder --user --force-clean --disable-rofiles-fuse --state-dir=state --repo=repo build "$HERE/io.github.milord_x.Docs.yml"
flatpak build-bundle repo "$OUT/Docs-$VERSION-linux-x86_64.flatpak" io.github.milord_x.Docs \
  --runtime-repo=https://dl.flathub.org/repo/flathub.flatpakrepo
ls -la "$OUT/Docs-$VERSION-linux-x86_64.flatpak"
