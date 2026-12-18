#!/usr/bin/env python3
import hashlib, os, pathlib, re, subprocess, sys, urllib.request

REPO = 'https://repo.msys2.org/mingw/ucrt64/'
PFX = 'mingw-w64-ucrt-x86_64-'
db, pkgdir, root = (pathlib.Path(a) for a in sys.argv[1:4])
want = sys.argv[4:]

def fields(text):
    out, key = {}, None
    for line in text.splitlines():
        if line.startswith('%') and line.endswith('%'): key = line.strip('%'); out[key] = []
        elif line and key: out[key].append(line)
    return out

pkgs, provides = {}, {}
for d in (db / 'x').iterdir():
    f = fields((d / 'desc').read_text())
    name = f['NAME'][0]
    pkgs[name] = f
    for p in f.get('PROVIDES', []): provides.setdefault(re.split('[<>=]', p)[0], name)

def resolve(n):
    n = re.split('[<>=]', n)[0]
    return n if n in pkgs else provides.get(n)

seen, order, todo = set(), [], [PFX + w for w in want]
while todo:
    n = resolve(todo.pop())
    if not n or n in seen: continue
    seen.add(n); order.append(n)
    todo += pkgs[n].get('DEPENDS', [])

pkgdir.mkdir(parents=True, exist_ok=True); root.mkdir(parents=True, exist_ok=True)
total = 0
for n in sorted(order):
    f = pkgs[n]; fn = f['FILENAME'][0]; path = pkgdir / fn
    if not path.exists():
        with urllib.request.urlopen(REPO + fn) as r, open(str(path) + '.part', 'wb') as o: o.write(r.read())
        os.rename(str(path) + '.part', path)
    if hashlib.sha256(path.read_bytes()).hexdigest() != f['SHA256SUM'][0]:
        path.unlink(); sys.exit('bad checksum: ' + fn)
    subprocess.run(['tar', '--zstd', '-xf', str(path), '-C', str(root), '--exclude=.*'], check=True)
    total += int(f['CSIZE'][0])
print(len(order), 'packages,', total // 2**20, 'MiB')
