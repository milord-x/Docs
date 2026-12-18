#!/usr/bin/env python3
import struct, subprocess, sys
kinds = [('icp4', 16), ('icp5', 32), ('ic11', 32), ('icp6', 64), ('ic12', 64), ('ic07', 128), ('ic13', 256), ('ic08', 256), ('ic14', 512), ('ic09', 512), ('ic10', 1024)]
body = b''
for t, s in kinds:
    png = subprocess.run(['rsvg-convert', '-w', str(s), '-h', str(s), sys.argv[1]], capture_output=True, check=True).stdout
    body += t.encode() + struct.pack('>I', len(png) + 8) + png
open(sys.argv[2], 'wb').write(b'icns' + struct.pack('>I', len(body) + 8) + body)
