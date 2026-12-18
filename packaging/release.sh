#!/bin/sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd); SRC=$(cd "$HERE/.." && pwd)
REPO=milord-x/Docs
V=$(sed -n "s/^  version: '\(.*\)',$/\1/p" "$SRC/meson.build")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
python3 -I - "$SRC/data/io.github.milord_x.Docs.metainfo.xml" "$V" "$HERE/release/notes.md" "$T/notes.md" <<'PY'
import sys, re, xml.etree.ElementTree as E
meta, v, tpl, out = sys.argv[1:]
r = next((x for x in E.parse(meta).getroot().iter('release') if x.get('version') == v), None)
if r is None: sys.exit(f'no <release version="{v}"> in the metainfo')
lines = []
for el in r.find('description'):
    if el.tag == 'p': lines.append(' '.join(''.join(el.itertext()).split()))
    else: lines += ['- ' + ' '.join(''.join(li.itertext()).split()) for li in el.iter('li')]
text = open(tpl).read().replace('@VERSION@', v).replace('@NEW@', '\n'.join(lines))
open(out, 'w').write(text)
PY
F="$T/files"; mkdir -p "$F"
cp "${DOCS_DIST:-$HOME/.cache/docs-dist}/Docs-$V-linux-x86_64.flatpak" "$F/"
cp "${DOCS_WIN:-$HOME/.cache/docs-win}/dist/Docs-$V-windows-x64-setup.exe" "$F/"
cp "$HERE/docs-$V-1-x86_64.pkg.tar.zst" "$F/"
SHA=$(git -C "$SRC" rev-parse HEAD)
mkdir -p "$T/mac"
for RUN in $(gh run list -R "$REPO" -w macos.yml -c "$SHA" -L 10 --json databaseId -q '.[].databaseId'); do
  gh run download "$RUN" -R "$REPO" -D "$T/mac" 2>/dev/null && break
done
find "$T/mac" -name '*.dmg' -exec cp {} "$F/" \;
[ -f "$F/Docs-$V-macos-arm64.dmg" ] || { echo "no macOS build for $SHA: gh workflow run macos.yml -R $REPO" >&2; ls "$F" >&2; exit 1; }
ls -la "$F"
if [ "$1" = "--dry" ]; then cp "$T/notes.md" "${2:-./notes-$V.md}"; exit 0; fi
gh release create "v$V" "$F"/* -R "$REPO" --target "$SHA" --title "Docs $V" --notes-file "$T/notes.md" --latest
