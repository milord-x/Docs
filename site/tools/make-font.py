#!/usr/bin/env python3
import struct, sys
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.ttGlyphPen import TTGlyphPen

CELL, UPM = 125, 1000
src, dst = sys.argv[1], sys.argv[2]
extra = set(map(ord, open(sys.argv[3], encoding='utf-8').read())) if len(sys.argv) > 3 else set()
d = open(src, 'rb').read()
n = struct.unpack_from('<I', d, 0)[0]
glyphs = {}
for k in range(n):
    head = struct.unpack_from('<I', d, 4 + 28 * k)[0]
    rows = struct.unpack_from('<12H', d, 8 + 28 * k)
    code, width = head & 0xffffff, head >> 24
    if 32 <= code < 0x530 or 0x1e00 <= code < 0x2040 or code in extra:
        glyphs[code] = (width, rows)

def outline(width, rows):
    pen = TTGlyphPen(None)
    for j, r in enumerate(rows):
        top, bottom = (7 - j) * CELL, (6 - j) * CELL
        i = 0
        while i < 16:
            if r >> i & 1:
                s = i
                while i < 16 and r >> i & 1: i += 1
                x0, x1 = s * CELL, i * CELL
                pen.moveTo((x0, bottom)); pen.lineTo((x0, top)); pen.lineTo((x1, top)); pen.lineTo((x1, bottom)); pen.closePath()
            else:
                i += 1
    return pen.glyph()

names = ['.notdef'] + [f'u{c:04X}' for c in sorted(glyphs)]
fb = FontBuilder(UPM, isTTF=True)
fb.setupGlyphOrder(names)
fb.setupCharacterMap({c: f'u{c:04X}' for c in glyphs})
empty = TTGlyphPen(None).glyph()
fb.setupGlyf({'.notdef': empty, **{f'u{c:04X}': outline(*glyphs[c]) for c in glyphs}})
fb.setupHorizontalMetrics({'.notdef': (5 * CELL, 0), **{f'u{c:04X}': (glyphs[c][0] * CELL, 0) for c in glyphs}})
fb.setupHorizontalHeader(ascent=7 * CELL, descent=-2 * CELL)
fb.setupNameTable({'familyName': 'Docs Pixel', 'styleName': 'Regular',
                   'copyright': 'Glyphs of X.Org misc-fixed 5x8, public domain'})
fb.setupOS2(sTypoAscender=7 * CELL, sTypoDescender=-2 * CELL, usWinAscent=7 * CELL, usWinDescent=2 * CELL)
fb.setupPost()
fb.font.flavor = 'woff2'
fb.save(dst)
print(len(glyphs), 'glyphs →', dst)
