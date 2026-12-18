<div align="center">

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/assets/banner-dark.webp">
  <img src=".github/assets/banner-light.webp" alt="Docs: every office file, one small app" width="100%">
</picture>

<h1>Docs</h1>

Docs opens Word, Excel, PowerPoint, PDF and sixty more formats, edits the ones you work in,<br>
and lets the AI you already use help. Free and open source, for Linux, Windows and macOS.

[![Version](https://img.shields.io/badge/version-1.7.2-1e90ff?style=flat-square&labelColor=17181c)](../../releases/latest)
[![License](https://img.shields.io/badge/license-AGPL--3.0-00b848?style=flat-square&labelColor=17181c)](LICENSE)
[![Platforms](https://img.shields.io/badge/Linux%20·%20Windows%20·%20macOS-ece8df?style=flat-square&labelColor=17181c)](#install)
[![Formats](https://img.shields.io/badge/formats-68-ffc800?style=flat-square&labelColor=17181c)](#formats)
[![Languages](https://img.shields.io/badge/languages-15-ff2d3f?style=flat-square&labelColor=17181c)](#languages)

<a href="https://docs-office.vercel.app"><img src=".github/assets/icons/website.svg" width="16" height="16" align="absmiddle" alt=""> <b>Website</b></a> &nbsp;·&nbsp; <a href="../../releases/latest"><img src=".github/assets/icons/download.svg" width="16" height="16" align="absmiddle" alt=""> <b>Download</b></a> &nbsp;·&nbsp; <a href="#install"><img src=".github/assets/icons/install.svg" width="16" height="16" align="absmiddle" alt=""> Install</a> &nbsp;·&nbsp; <a href="#formats"><img src=".github/assets/icons/formats.svg" width="16" height="16" align="absmiddle" alt=""> Formats</a> &nbsp;·&nbsp; <a href="#privacy"><img src=".github/assets/icons/privacy.svg" width="16" height="16" align="absmiddle" alt=""> Privacy</a> &nbsp;·&nbsp; <a href="CONTRIBUTING.md"><img src=".github/assets/icons/contributing.svg" width="16" height="16" align="absmiddle" alt=""> Contributing</a> &nbsp;·&nbsp; <a href="../../issues/new"><img src=".github/assets/icons/bug.svg" width="16" height="16" align="absmiddle" alt=""> Report a bug</a>

</div>

<br>

<a href=".github/assets/demo-light.webm">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset=".github/assets/demo-dark.webp">
    <img src=".github/assets/demo-light.webp" alt="Docs editing a document, a spreadsheet, slides and a PDF" width="100%">
  </picture>
</a>

<p align="center"><sub>A document, a spreadsheet, slides and a PDF, opened and changed in one window. <a href=".github/assets/demo-light.webm">Watch in full quality</a> (WebM).</sub></p>

## Why Docs

<table>
<tr>
<td width="50%" valign="top">

<img src=".github/assets/icons/files.svg" width="28" height="28" alt=""><br>
<b>One window for every file</b><br>
Word, Excel, PowerPoint, OpenDocument, PDF, DjVu, EPUB, Markdown and more open the way they were made, in the same quiet window.

</td>
<td width="50%" valign="top">

<img src=".github/assets/icons/edit.svg" width="28" height="28" alt=""><br>
<b>Edit, not only read</b><br>
Write in documents, keep formulas and charts working, change slides, highlight, sign and fill in PDF forms.

</td>
</tr>
<tr>
<td valign="top">

<img src=".github/assets/icons/ai.svg" width="28" height="28" alt=""><br>
<b>Your AI, if you want it</b><br>
A model on your computer, an agent program you already have, or any service with your own key. Nothing else is built in.

</td>
<td valign="top">

<img src=".github/assets/icons/private.svg" width="28" height="28" alt=""><br>
<b>Yours, and only yours</b><br>
No account, no statistics, no ads. Works offline, never runs macros, opens strange files in a sandbox first.

</td>
</tr>
</table>

## <img src=".github/assets/icons/assistant.svg" width="26" height="26" align="absmiddle" alt=""> The assistant

Docs has no AI of its own. Connect the one you choose: **Ollama, LM Studio, Jan or llama.cpp** on this computer are found by themselves;
**opencode, Codex, Claude Code and Gemini CLI** talk to you in the side panel; any other service works with an address and a key.
The assistant finds the place in a long file, explains it, searches a whole folder of documents, and rewrites a part when you ask.
Every change waits for your yes.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/assets/ai-dark.webp">
  <img src=".github/assets/ai-light.webp" alt="The assistant panel of Docs next to a document" width="100%">
</picture>

## <img src=".github/assets/icons/formats.svg" width="26" height="26" align="absmiddle" alt=""> Formats

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/assets/formats-dark.webp">
  <img src=".github/assets/formats-light.webp" alt="68 formats Docs opens" width="100%">
</picture>

<details>
<summary><b>All formats, and what can be changed</b></summary>
<br>

| | Opens | Edits |
| --- | --- | --- |
| Documents | docx, docm, dotx, dotm, doc, dot, odt, ott, fodt, rtf | Word files in place, the others are saved as docx |
| Spreadsheets | xlsx, xlsm, xltx, xltm, xlsb, xls, ods, ots, fods, csv, tsv | yes, xlsb is saved as xlsx |
| Presentations | pptx, pptm, ppsx, ppsm, potx, potm, ppt, pps, pot, odp, otp, fodp | PowerPoint files in place, ppt is saved as pptx |
| Text | md, txt, log, rst, org, adoc, tex, srt, vtt, json, xml, yaml, toml, ini | yes |
| Pages and books | pdf, djvu, xps, epub, fb2, mobi, azw3, cbz, cbr, cb7, cbt, html | pdf: highlight, pen, text, notes, pages |
| Other | eml, ipynb, png, jpg, tiff, webp, svg, gif, bmp | view only |

Files with a password open after it is entered and are saved with the same one: docx, xlsx and pptx are written with AES-256.
Everything prints and saves as PDF with a preview. Scans become searchable when [Tesseract](https://github.com/tesseract-ocr/tesseract) is installed.

</details>

## <img src=".github/assets/icons/details.svg" width="26" height="26" align="absmiddle" alt=""> Small things, done right

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/assets/details-dark.webp">
  <img src=".github/assets/details-light.webp" alt="Languages, eight themes, crash recovery, sandbox, no macros, print" width="100%">
</picture>

<a id="languages"></a>
**15 languages**, with spelling and help pages: English, Russian, Kazakh, Ukrainian, Uzbek, Turkish, German, French, Spanish, Portuguese,
Italian, Polish, Chinese, Japanese and Korean. **8 themes**: light, dark, black, sepia, dark sepia, blue, dark blue and high contrast.

## <img src=".github/assets/icons/leafy.svg" width="26" height="26" align="absmiddle" alt=""> Meet Leafy

<picture>
  <source media="(prefers-color-scheme: dark)" srcset=".github/assets/leafy-dark.webp">
  <img src=".github/assets/leafy-light.webp" alt="Leafy, the paper sheet who lives in Docs" width="100%">
</picture>

A sheet of paper who lives in Docs. He is the face of the assistant and keeps you company: he waits at the printer,
floats in a lifebuoy when unsaved work comes back, and knows thirty more tricks of his own.

## <img src=".github/assets/icons/install.svg" width="26" height="26" align="absmiddle" alt=""> Install

| System | Download | |
| --- | --- | --- |
| **Linux**, any distribution with Flatpak | `Docs-1.7.2-linux-x86_64.flatpak` | `flatpak install --user Docs-1.7.2-linux-x86_64.flatpak` |
| **Windows** 10 and 11 | `Docs-1.7.2-windows-x64-setup.exe` | Installs for you alone, without administrator rights |
| **macOS**, Apple Silicon (M1 and later) | `Docs-1.7.2-macos-arm64.dmg` | Drag Docs to Applications |

All files are on the [releases page](../../releases/latest).

<details>
<summary><b>macOS: the first start</b></summary>
<br>

Docs is not signed by Apple yet, so macOS refuses to open it the first time. On macOS 15 and later, try once,
then open System Settings → Privacy & Security → Open Anyway. On earlier versions, Control-click Docs in Applications → Open.

</details>

<details>
<summary><b>Build from source</b></summary>
<br>

```sh
meson setup build --buildtype=release
ninja -C build
./build/docs
```

The libraries it needs, the tests and the packages for every system are described in [CONTRIBUTING.md](CONTRIBUTING.md#building).
On Arch Linux, `cd packaging && makepkg -si` builds and installs the package.

</details>

## <img src=".github/assets/icons/privacy.svg" width="26" height="26" align="absmiddle" alt=""> Privacy

Docs sends nothing anywhere on its own. Your documents stay on your computer; a document leaves it only when you ask an AI service
that you connected yourself. Keys are kept in the password store of your system. A file Docs has never seen opens first in a process
with no network and no access to your other files (Landlock and seccomp on Linux), and macros and scripts inside files never run.

## <img src=".github/assets/icons/contributing.svg" width="26" height="26" align="absmiddle" alt=""> Contributing

Bug reports, translations and fixes are welcome. Read [CONTRIBUTING.md](CONTRIBUTING.md) and the [Code of Conduct](CODE_OF_CONDUCT.md) first.
Security problems are reported privately, through Security → Report a vulnerability.

## <img src=".github/assets/icons/license.svg" width="26" height="26" align="absmiddle" alt=""> License

Docs is free software under the [GNU Affero General Public License 3.0 or later](LICENSE), as MuPDF requires: use it, change it and share it,
also commercially; changed versions are shared under the same license with their source.
The parts made by others and their licenses are listed in [THIRD-PARTY.md](THIRD-PARTY.md).

<div align="center">
<br>
<sub>© 2026 milord-x and the contributors of Docs</sub>
</div>
