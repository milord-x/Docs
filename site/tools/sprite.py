#!/usr/bin/env python3
import re, pathlib
HERE = pathlib.Path(__file__).resolve().parent.parent
ICONS = HERE.parent / 'data' / 'icons'
USE = ['cpu', 'code', 'plug-connected', 'file-text', 'table', 'presentation', 'file-type-pdf',
       'language', 'palette', 'lifebuoy', 'shield-lock', 'shield-check', 'printer']

PIXEL = {
  'linux': ('''
......KKKK......
.....KKKKKK.....
....KKKKKKKK....
....KWWKKWWK....
....KWKKKKWK....
....KKYYYYKK....
...KKYYYYYYKK...
...KKWYYYYWKK...
..KKWWWWWWWWKK..
..KWWWWWWWWWWK..
.KKWWWWWWWWWWKK.
.KWWWWWWWWWWWWK.
.KWWWWWWWWWWWWK.
.KWWWWWWWWWWWWK.
.KKWWWWWWWWWWKK.
YYYKWWWWWWWWKYYY
YYYYYKKKKKKYYYYY
.YYYY......YYYY.''', {'K': 'currentColor', 'W': 'var(--os-ground, #fff)', 'Y': '#ffc800'}),
  'windows': ('''
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
................
................
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK
KKKKKKK..KKKKKKK''', {'K': 'currentColor'}),
  'mac': ('''
..........KK....
.........KKK....
........KKK.....
........KK......
...KKKK...KKKK..
.KKKKKKKKKKKKKK.
KKKKKKKKKKKKKKK.
KKKKKKKKKKKKKK..
KKKKKKKKKKKKK...
KKKKKKKKKKKKK...
KKKKKKKKKKKKKK..
KKKKKKKKKKKKKKK.
KKKKKKKKKKKKKKKK
.KKKKKKKKKKKKKK.
.KKKKKKKKKKKKKK.
..KKKKKKKKKKKK..
...KKKK..KKKK...''', {'K': 'currentColor'}),
}

def tabler(name):
  s = (ICONS / f'{name}.svg').read_text()
  body = s[s.index('>', s.index('<svg')) + 1:s.rindex('</svg>')]
  body = re.sub(r'<path stroke="none" d="M0 0h24v24H0z" fill="none"\s*/>', '', body)
  body = re.sub(r'\s(id|class)="[^"]*"', '', body)
  body = re.sub(r'\s+', ' ', body).strip()
  return f'<symbol id="i-{name}" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round">{body}</symbol>'

def pixel(name, art, pal):
  rows = art.strip('\n').split('\n')
  w, h = max(map(len, rows)), len(rows)
  out = []
  for k, colour in pal.items():
    d = ''
    for y, row in enumerate(rows):
      x = 0
      while x < len(row):
        if row[x] == k:
          n = 1
          while x + n < len(row) and row[x + n] == k: n += 1
          d += f'M{x} {y}h{n}v1h-{n}z'
          x += n
        else: x += 1
    out.append(f'<path fill="{colour}" d="{d}"/>')
  return f'<symbol id="os-{name}" viewBox="0 0 {w} {h}" shape-rendering="crispEdges">{"".join(out)}</symbol>'

sprite = '<svg id="sprite" width="0" height="0" style="position:absolute" aria-hidden="true">' + ''.join(tabler(n) for n in USE) + \
         ''.join(pixel(n, *v) for n, v in PIXEL.items()) + '</svg>'
p = HERE / 'index.html'
s = p.read_text()
s = re.sub(r'<svg id="sprite".*?</svg>', lambda m: sprite, s, count=1, flags=re.S)
p.write_text(s)
print(len(sprite), 'bytes')
