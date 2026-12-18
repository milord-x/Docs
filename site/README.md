# The Docs website

A static site built with Vite, no framework. Every pixel picture on it is drawn by the program's own code.

```sh
npm install
npm run dev      # http://localhost:5173
npm run build    # into dist/, which Vercel serves (see vercel.json)
```

## Where things come from

- `public/pixel.wasm`: `src/pixel` of the program (the view from the office window, Listik, the cat, the speech bubble),
  built to WebAssembly. `wasm/street.c` and `wasm/desk-extra.c` are appended to copies of `scene.c` and `desk.c`, so the
  program's drawing is used unchanged; `wasm/stub/` stands in for GLib and cairo. Rebuild after changing `src/pixel`:
  `ZIG=/path/to/zig sh wasm/build.sh` (zig 0.13 or newer).
- `src/logo.js`: the mark and how it unfolds, `src/logo.c` moved from cairo to a canvas.
- `src/pixel.js`: the sky of the visitor's day (their clock), a new weather at each visit, feasts as in the program.
- `src/demo/`: the live demos, the window of Docs drawn in HTML with the colours of its themes and its icons; each demo is a script of steps in its own file, and the visitor can take over and edit.
- `public/fonts/docs-pixel.woff2`: the app's `data/pixel.font`, made by `tools/make-font.py` (needs fonttools and brotli).
- `public/fonts/onest.woff2`: Onest, SIL OFL 1.1 (`onest-OFL.txt`).

## Before going public

The GitHub links point to the author's page. When the repository is public, set `REPO`, `RELEASES` and `REPO_PUBLIC` at
the top of `src/main.js`; every button picks them up.
