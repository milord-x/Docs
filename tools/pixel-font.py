#!/usr/bin/env python3
import pathlib, struct, sys
def load(f):
    g = {}; rows = None; A = 7
    for l in open(f, encoding='utf8', errors='replace'):
        w = l.split()
        if not w: continue
        if rows is not None:
            if w[0] == 'ENDCHAR': g[code] = (dw, bb, rows, A); rows = None
            else: rows.append(bin(int(w[0], 16))[2:].zfill(4*len(w[0])))
        elif w[0] == 'FONT_ASCENT': A = int(w[1])
        elif w[0] == 'ENCODING': code = int(w[1])
        elif w[0] == 'DWIDTH': dw = int(w[1])
        elif w[0] == 'BBX': bb = [int(x) for x in w[1:5]]
        elif w[0] == 'BITMAP': rows = []
    return g
def grid(e, trim):
    dw, (w, h, ox, oy), rows, A = e; cells = {(i + ox, 7 - oy - h + j) for j, r in enumerate(rows) for i in range(w) if r[i] == '1'}
    cells = {(i, j) for i, j in cells if 0 <= j < 12}
    if not cells: return dw if not trim else 3, [0]*12
    if trim: l = min(i for i, _ in cells); cells = {(i - l, j) for i, j in cells}; dw = max(i for i, _ in cells) + 2
    return dw, [sum(1 << i for i, q in cells if q == j and 0 <= i < 16) for j in range(12)]
def has(c, codec):
    try: return len(chr(c).encode(codec)) == 2
    except UnicodeEncodeError: return False
fixed, hans, ja, ko = [load(f) for f in sys.argv[1:5]]; out = {}
for c, e in ko.items():
    if 0x3130 <= c < 0x3190 or 0xac00 <= c < 0xd7a4 and has(c, 'euc_kr'): out[c] = grid(e, False)
for c, e in ja.items():
    if 0x3000 <= c < 0x3100 or 0xff00 <= c < 0xff61 or 0x4e00 <= c < 0xa000 and has(c, 'euc_jp'): out[c] = grid(e, False)
for c, e in hans.items():
    if 0x4e00 <= c < 0xa000 and has(c, 'gb2312'): out[c] = grid(e, False)
for c, e in fixed.items():
    if 32 <= c < 0x530 and c not in range(0x7f, 0xa1) or 0x1e00 <= c < 0x2040: out[c] = grid(e, True)
def tail(c): w, r = out[ord(c)]; r = r[:]; r[6] |= 1 << w - 1; r[7] |= 1 << w - 1; r[8] |= 1 << w - 1; return w + 1, r
out[ord('ң')] = tail('н'); out[ord('Ң')] = tail('Н')
out[0x2bb] = out[0x2018]; out[0x2bc] = out[0x2019]
out[ord('.')] = (2, [0]*6 + [1] + [0]*5)
out[0x2026] = (6, [0]*6 + [0b10101] + [0]*5)
f = pathlib.Path(__file__).resolve().parent.parent/'data/pixel.font'
f.write_bytes(struct.pack('<I', len(out)) + b''.join(struct.pack('<I12H', c | w << 24, *r) for c, (w, r) in sorted(out.items())))
print(len(out), 'glyphs,', f.stat().st_size, 'bytes')
