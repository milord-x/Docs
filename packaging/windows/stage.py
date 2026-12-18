#!/usr/bin/env python3
import os, pathlib, re, shutil, subprocess, sys

build, root, out = (pathlib.Path(a) for a in sys.argv[1:4])
OBJDUMP = 'objdump' if os.name == 'nt' else 'x86_64-w64-mingw32-objdump'
ucrt = root / 'ucrt64'
if out.exists(): shutil.rmtree(out)
(out / 'bin').mkdir(parents=True)

def deps(f):
    r = subprocess.run([OBJDUMP, '-p', str(f)], capture_output=True, text=True).stdout
    return re.findall(r'DLL Name: (\S+)', r)

have = {p.name.lower(): p for p in (ucrt / 'bin').glob('*.dll')}
helpers = [f for f in [build / 'src/media/docs-media.exe'] if f.exists()]
tls = [f for f in [ucrt / 'lib/gio/modules/libgioopenssl.dll'] if f.exists()]
todo = [build / 'docs.exe'] + helpers + tls + list((ucrt / 'lib/gdk-pixbuf-2.0/2.10.0/loaders').glob('*.dll'))
seen = set()
while todo:
    f = todo.pop()
    for d in deps(f):
        k = d.lower()
        if k in seen or k not in have: continue
        seen.add(k)
        shutil.copy2(have[k], out / 'bin' / have[k].name)
        todo.append(have[k])
shutil.copy2(build / 'docs.exe', out / 'bin')
for f in helpers: shutil.copy2(f, out / 'bin')
for tool in ['gspawn-win64-helper.exe', 'gspawn-win64-helper-console.exe', 'gdbus.exe']:
    if (ucrt / 'bin' / tool).exists(): shutil.copy2(ucrt / 'bin' / tool, out / 'bin')

def tree(rel, dst=None):
    s = ucrt / rel
    if s.exists(): shutil.copytree(s, out / (dst or rel), dirs_exist_ok=True)

tree('lib/gdk-pixbuf-2.0')
for f in tls:
    (out / 'lib/gio/modules').mkdir(parents=True, exist_ok=True)
    shutil.copy2(f, out / 'lib/gio/modules')
tree('share/glib-2.0/schemas')
tree('share/icons/hicolor')
tree('share/icons/Adwaita')
for d in [out / 'share/icons/Adwaita', out / 'share/icons/hicolor']:
    for m in d.glob('*/mimetypes'): shutil.rmtree(m)
tree('etc/fonts')
tree('share/enchant-2', 'share/enchant-2')
tree('lib/enchant-2', 'lib/enchant-2')
for f in (ucrt / 'lib/enchant-2').glob('*.dll'):
    for d in deps(f):
        if d.lower() in have and d.lower() not in seen:
            seen.add(d.lower()); shutil.copy2(have[d.lower()], out / 'bin')
q = out / 'bin/gdk-pixbuf-query-loaders.exe'
shutil.copy2(ucrt / 'bin/gdk-pixbuf-query-loaders.exe', q)
env = dict(os.environ, WINEDEBUG='-all', WINEPREFIX=str(pathlib.Path.home() / '.cache/docs-win/prefix'))
env.pop('WAYLAND_DISPLAY', None)
env['DISPLAY'] = ':77'
if os.name != 'nt' and subprocess.run(['pgrep', '-f', 'Xvfb :77'], capture_output=True).returncode:
    subprocess.Popen(['Xvfb', ':77', '-screen', '0', '1600x1000x24', '-nolisten', 'tcp'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL); import time; time.sleep(1)
p = subprocess.run(([q.name] if os.name == 'nt' else ['wine', q.name]), capture_output=True, text=True, env=env, cwd=out / 'bin'); r = p.stdout
if not r: print('loaders:', p.returncode, p.stderr[-400:])
q.unlink()
r = re.sub(r'^"[^"]*?lib\\gdk-pixbuf-2.0', '"lib\\\\gdk-pixbuf-2.0', r, flags=re.M)
(out / 'lib/gdk-pixbuf-2.0/2.10.0/loaders.cache').write_text(r)
subprocess.run(['glib-compile-schemas', str(out / 'share/glib-2.0/schemas')])
src = pathlib.Path(__file__).resolve().parents[2]
shutil.copytree(src / 'data/hunspell', out / 'share/docs/hunspell', dirs_exist_ok=True)
(out / 'share/licenses/docs').mkdir(parents=True, exist_ok=True)
for f in ['LICENSE', 'THIRD-PARTY.md', 'data/pixel.font.LICENSE']: shutil.copy2(src / f, out / 'share/licenses/docs')
for d in (ucrt / 'share/licenses').iterdir():
    if d.is_dir(): shutil.copytree(d, out / 'share/licenses' / d.name, dirs_exist_ok=True)
print(len(seen), 'DLLs,', sum(p.stat().st_size for p in out.rglob('*') if p.is_file()) // 2**20, 'MiB')
