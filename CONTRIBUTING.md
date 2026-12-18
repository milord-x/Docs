# Contributing to Docs

Thank you for wanting to help. Docs is a small, free office program, and every report, translation and fix makes it better
for everyone who uses it.

By taking part you agree to follow the [Code of Conduct](CODE_OF_CONDUCT.md).

## Contents

- [Ways to help](#ways-to-help)
- [Reporting a bug](#reporting-a-bug)
- [Suggesting a feature](#suggesting-a-feature)
- [Security problems](#security-problems)
- [Translating](#translating)
- [Building](#building)
- [Making a change](#making-a-change)
- [Style of the code](#style-of-the-code)
- [Pixel art](#pixel-art)
- [Releasing](#releasing)
- [The website](#the-website)
- [License of contributions](#license-of-contributions)

## Ways to help

- Report a file that Docs opens wrongly, or a crash.
- Improve a translation, or check one in your language.
- Fix a bug or make a small feature.
- Test Docs on a system we do not use every day: another Linux distribution, Windows or macOS.

## Reporting a bug

1. Search the [issues](../../issues) first: it may already be known.
2. Open a new issue and write:
   - the version of Docs (**Settings → About**) and your system;
   - what you did, what you expected, and what happened instead;
   - a screenshot, if the problem is visible.
3. If Docs crashed, the next start shows a report. It holds no file names and no text: copy it into the issue.

**Never attach a private document.** If a file is needed to show the problem, make a small copy that holds nothing personal,
or describe how to make such a file.

## Suggesting a feature

Open an issue that says what you want to do and why, not only how. A short example of a real task helps more than a long list.
Docs aims to stay simple: some good ideas will not fit, and we will say so openly.

## Security problems

Do not open a public issue for a security problem, such as a file that makes Docs run code or read files it should not.
Report it privately through **Security → Report a vulnerability** on GitHub, so it can be fixed before it is known.
More in [SECURITY.md](SECURITY.md).

## Translating

Docs speaks 15 languages: Russian, English, Kazakh, Ukrainian, Uzbek, Turkish, German, French, Spanish, Portuguese, Italian, Polish,
Chinese, Japanese and Korean.

- The strings of the program are written in Russian in the source code. Their translations are in `data/i18n/lang/<code>.tsv`,
  one per line: the Russian text, a tab, the translation. English is in `data/i18n/*.tsv`.
- `python3 tools/i18n.py todo <code>` lists what a language still lacks.
- `meson test -C build translations` checks every file.
- Keep the length close to the original: buttons and menus have little room. Keep `%s`, `%d` and other marks exactly as they are.
- The website has its own translations in `site/src/i18n/<code>.json`.

A new interface string must be added in all 15 languages in the same change.

## Building

Docs is written in C with GTK 3. You need Meson, Ninja, a C compiler, and the development files of GTK 3, librsvg, MuPDF,
DjVuLibre, libarchive, libxml2, MD4C, libgsf, Fontconfig, FFmpeg, PulseAudio, JSON-GLib, libsoup 3, libsecret, OpenSSL and Enchant.

```sh
meson setup build --buildtype=debugoptimized
ninja -C build
./build/docs
```

The modules for spreadsheets, word processing and slides can be left out: `-Dsheet=false`, `-Dword=false`, `-Dslides=false`.
Packages for Windows, macOS and Flatpak are made by the scripts in `packaging/`; see the [README](README.md#install).

## Making a change

1. Open an issue first for anything larger than a small fix, so we can agree on the way before you spend time on it.
2. Make a branch from `main` and keep the change to one subject.
3. Run the tests. They need `Xvfb` and `xdotool` and never use your real screen:

   ```sh
   meson test -C build
   ```

   For a format you changed, more is there:

   ```sh
   tools/test.py build/docs FOLDER --xsd XSD --office
   tools/fuzz.py ASAN_BUILD/docs OUT 600 FOLDER
   ```

   `test.py` opens every document of a folder, draws it, writes it and reads it again. `fuzz.py` feeds damaged files to a build with
   AddressSanitizer. Good folders are the `test-data` of [Apache POI](https://github.com/apache/poi), files made by Microsoft Office;
   the schemas of OOXML are in `ref/xsd` of [python-docx](https://github.com/python-openxml/python-docx).

4. Check what you changed:
   - in all 8 themes: light, dark, black, sepia, dark sepia, blue, dark blue and high contrast;
   - in at least one language other than English or Russian, and in one with long words, such as German;
   - with files made by Microsoft Office and LibreOffice, if you changed how a format is read or written;
     a document Docs saves must still open in both.
5. Open a pull request that says what changed, why, and how you checked it. Add a screenshot for anything visible.

Things to keep in mind:

- **Any computer.** Nothing may depend on one machine: no fixed paths, no assumed programs. Everything that differs between
  Linux, Windows and macOS goes through `src/platform/`.
- **Privacy.** Docs sends nothing anywhere unless the user asked for it. A change must not add statistics, update checks
  or other network use the user did not choose. See the [privacy page](site/privacy.html).
- **Files from strangers.** Every reader of a format must survive damaged files. `tools/fuzz.py` tests a reader against a build
  with AddressSanitizer.
- **Generated files.** Do not edit `src/iconmoves.c` by hand: `tools/gen-iconmoves.py` makes it from `data/motion/*.svg`.
- **Other people's work.** A new library, font, icon or data set must have a license compatible with the AGPL. Add it to
  [THIRD-PARTY.md](THIRD-PARTY.md) and to the list in **Settings → About** (`src/settings.c`).

## Style of the code

- C17 with GNU extensions (`gnu17`), two spaces, braces on the same line, the style of the file you change.
- Names of the program start with `od_`; a function used in one file only is `static`.
- No comments in the code: names and small functions say what it does.
- No new warnings (the build uses `warning_level=2`, that is `-Wall -Wextra`).

## Pixel art

`src/pixel` draws on one grid of 4 × 4 points: the office on the start screen, Leafy and the small figures, the start and his joy after saving.
Two variables help to look at it:

- `OD_CLOCK=SECONDS` shifts the clock, for another time of day or season;
- `OD_WEATHER="3;95,100,19,12,270,0"` pretends an answer of the weather service after 3 seconds:
  WMO code, clouds %, °C, wind m/s, its direction, snow in m.

## The website

The website is in `site/` and is built with [Vite](https://vite.dev):

```sh
cd site
npm install
npm run dev
```

Its pixel pictures are drawn by `src/pixel` of the program, built to WebAssembly by `site/wasm/build.sh`.
The pictures and the demo video of the README are made from the built site by `site/tools/readme-media.mjs` (Playwright and ffmpeg), its icons by `site/tools/readme-icons.mjs`,
the pictures for shared links by `site/tools/og.mjs`.
Check a change in the light and the dark theme, at the width of a phone, and in Firefox and Chromium.

## Releasing

1. Raise the version in `meson.build` and `packaging/PKGBUILD`, and add a `<release>` with what is new to `data/io.github.milord_x.Docs.metainfo.xml`.
2. Commit and push, then build every package from that commit:
   `packaging/flatpak/build.sh`, `packaging/windows/build.sh`, `cd packaging && makepkg -cf`, and on GitHub `gh workflow run macos.yml`.
3. `packaging/release.sh` makes the release `vVERSION` from `packaging/release/notes.md`, with the files of all systems.
   `packaging/release.sh --dry notes.md` only writes the text, to read it first.

## License of contributions

Docs is licensed under the [GNU Affero General Public License, version 3 or later](LICENSE).
By sending a contribution you agree that it is published under the same license.
You keep the copyright of what you wrote.
