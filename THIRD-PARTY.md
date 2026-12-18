# Third-party components

Docs is licensed under the GNU Affero General Public License, version 3 or later (see `LICENSE`).
It is free software: anyone may download, use, study, change and share it, also commercially,
as long as changed versions are shared under the same license with their source code.
The AGPL is required because Docs links MuPDF, which is licensed under the AGPL.

## Libraries Docs links to

Builds for Windows and macOS ship these libraries next to the program; their license texts are in the `licenses` folder of such a build,
and their source code is available from the addresses below.

| Component | Used for | License | Source |
| --- | --- | --- | --- |
| MuPDF | PDF, EPUB, FB2, MOBI, XPS | AGPL-3.0-or-later | https://mupdf.com |
| DjVuLibre | DjVu | GPL-2.0-or-later | https://djvu.sourceforge.net |
| GTK 3, GLib, GDK-Pixbuf | window and controls | LGPL-2.1-or-later | https://gtk.org |
| Pango, Cairo, HarfBuzz, FreeType, Fontconfig | text and drawing | LGPL, MPL-1.1, MIT, FTL, HPND | https://pango.org |
| librsvg | vector pictures | LGPL-2.1-or-later | https://gitlab.gnome.org/GNOME/librsvg |
| libxml2 | office formats | MIT | https://gitlab.gnome.org/GNOME/libxml2 |
| libarchive | archives, office formats | BSD-2-Clause | https://libarchive.org |
| libgsf | old office formats | LGPL-2.1 | https://gitlab.gnome.org/GNOME/libgsf |
| MD4C | Markdown | MIT | https://github.com/mity/md4c |
| JSON-GLib, libsoup, libsecret | assistant, keys | LGPL-2.1-or-later | https://gitlab.gnome.org/GNOME |
| OpenSSL (libcrypto) | password-protected files | Apache-2.0 | https://openssl.org |
| Enchant, Hunspell | spelling | LGPL-2.1-or-later, MPL-1.1 | https://github.com/rrthomas/enchant |
| FFmpeg | video and sound in presentations (`docs-media`) | LGPL-2.1-or-later or GPL, by build | https://ffmpeg.org |
| PulseAudio client library | sound (`docs-media`, Linux) | LGPL-2.1-or-later | https://www.freedesktop.org/wiki/Software/PulseAudio |
| miniaudio 0.11.26 (`src/media/miniaudio.h`, inside Docs) | sound (`docs-media`, Windows) | public domain or MIT-0 | https://miniaud.io |

## Data inside Docs

| Component | Where | License |
| --- | --- | --- |
| Tabler Icons, Copyright (c) 2020-2025 Paweł Kuna | `data/icons`, `data/elements`, `data/motion` (drawn on top of them) | MIT, text below |
| Lobe Icons, Copyright (c) LobeHub | `data/logos` | MIT, text below. The logos are trademarks of their owners. |
| Fusion Pixel Font, X.Org misc-fixed | `data/pixel.font` | OFL-1.1, public domain; see `pixel.font.LICENSE` |
| hunspell-kk | `data/hunspell` | GPL-3.0-or-later; see `data/hunspell/COPYING` |
| Natural Earth | `data/map/world.txt` | public domain |
| Preset shape definitions, ECMA-376 via Apache POI | `src/slides/presets.h` | Apache-2.0 |
| Table style ids from LibreOffice | `src/slides` | MPL-2.0 |
| Open-Meteo weather and GeoNames places (fetched only after a city is chosen) | network | CC BY 4.0 |

## Programs Docs can start, not shipped with it

Tesseract (OCR), LibreOffice (old binary formats), Ghostscript, local model servers and agent programs.
They keep their own licenses.

## Packages for Windows, macOS and Flatpak

The Windows package carries the libraries above and their own dependencies as built by [MSYS2](https://www.msys2.org) (UCRT64),
except FFmpeg: it is built from the sources of ffmpeg.org with decoders only, under LGPL-2.1-or-later (`packaging/ffmpeg.sh`);
the license of each is in `share/licenses/` of the installed folder. Its installer is made with [Inno Setup](https://jrsoftware.org/isinfo.php),
Copyright (C) 1997-2026 Jordan Russell, Portions Copyright (C) 2000-2026 Martijn Laan.
The Flatpak builds MuPDF, DjVuLibre, md4c and libgsf from their sources (`packaging/flatpak`) and takes the rest from the GNOME runtime.
The macOS package carries the libraries above as built by [Homebrew](https://brew.sh), except MuPDF, enchant and FFmpeg, built from
their sources (`packaging/macos/deps.sh`, FFmpeg as for Windows); the license of each is in `Docs.app/Contents/Resources/share/licenses/`.
It also carries the fonts Carlito and Caladea (SIL Open Font License 1.1, from [Google Fonts](https://github.com/google/fonts)),
the certificates of Mozilla (MPL-2.0, Homebrew's ca-certificates) for when the Keychain cannot be read, and
[miniaudio](https://miniaud.io) for sound (MIT-0).

## Website

The website in `site/` is built with [Vite](https://vite.dev) (MIT). Its pixel pictures are `src/pixel` of the program, built to
WebAssembly by `site/wasm/build.sh` with a small stand-in for GLib of our own. It uses the font [Onest](https://github.com/simpals/onest)
(SIL Open Font License 1.1, `site/public/fonts/onest-OFL.txt`), the pixel font of the app and some of its Tabler icons and service logos (Lobe Icons)
(MIT, see above; `site/tools/sprite.py` puts them in the page).
The pages in other languages are written during the build with [linkedom](https://github.com/WebReflection/linkedom) (ISC), which is not shipped with the site.
