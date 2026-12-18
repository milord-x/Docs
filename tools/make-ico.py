#!/usr/bin/env python3
import struct, subprocess, sys
sizes = [16, 24, 32, 48, 64, 256]
pngs = [subprocess.run(['rsvg-convert', '-w', str(s), '-h', str(s), sys.argv[1]], capture_output=True, check=True).stdout for s in sizes]
head = struct.pack('<HHH', 0, 1, len(sizes))
at = 6 + 16 * len(sizes)
dirs = b''
for s, p in zip(sizes, pngs):
    dirs += struct.pack('<BBBBHHII', s % 256, s % 256, 0, 0, 1, 32, len(p), at)
    at += len(p)
open(sys.argv[2], 'wb').write(head + dirs + b''.join(pngs))
