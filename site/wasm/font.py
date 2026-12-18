import struct, sys
d = open(sys.argv[1], 'rb').read()
n = struct.unpack_from('<I', d)[0]
keep = []
for i in range(n):
    rec = d[4 + i * 28: 4 + (i + 1) * 28]
    c = struct.unpack_from('<I', rec)[0] & 0xffffff
    if c < 0x530 or 0x2000 <= c < 0x2070 or 0x2190 <= c < 0x2200 or 0x25a0 <= c < 0x2600 or 0x2600 <= c < 0x2700:
        keep.append(rec)
out = struct.pack('<I', len(keep)) + b''.join(keep)
with open(sys.argv[2], 'w') as f:
    f.write('const unsigned char docs_font[] = {')
    f.write(','.join(str(b) for b in out))
    f.write('};\nconst unsigned int docs_font_len = %d;\n' % len(out))
print(len(keep), 'glyphs', len(out), 'bytes')
