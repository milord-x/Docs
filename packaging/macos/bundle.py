#!/usr/bin/env python3
import os, pathlib, plistlib, re, shutil, subprocess, sys

inst, deps, out = (pathlib.Path(a).resolve() for a in sys.argv[1:4])
version = sys.argv[4]
here = pathlib.Path(__file__).resolve().parent
src = here.parents[1]
hb = pathlib.Path(subprocess.run(['brew', '--prefix'], capture_output=True, text=True, check=True).stdout.strip())
MIN_MACOS = os.environ.get('MACOSX_DEPLOYMENT_TARGET', '13.0')

app = out / 'Docs.app'
C = app / 'Contents'
macos, fw, res = C / 'MacOS', C / 'Frameworks', C / 'Resources'
if app.exists(): shutil.rmtree(app)
for d in (macos, fw, res): d.mkdir(parents=True)


def run(*a, **k):
    return subprocess.run([str(x) for x in a], check=True, capture_output=True, text=True, **k).stdout


def copy_tree(s, d):
    if s.exists(): shutil.copytree(s, d, dirs_exist_ok=True, symlinks=False)


def is_macho(f):
    try:
        with open(f, 'rb') as h: m = h.read(4)
    except OSError: return False
    return m in (b'\xcf\xfa\xed\xfe', b'\xce\xfa\xed\xfe', b'\xca\xfe\xba\xbe')


shutil.copy2(inst / 'bin/docs', macos / 'docs')
if (inst / 'bin/docs-media').exists(): shutil.copy2(inst / 'bin/docs-media', macos / 'docs-media')
copy_tree(inst / 'share/docs', res / 'share/docs')
copy_tree(inst / 'share/licenses/docs', res / 'share/licenses/docs')
copy_tree(inst / 'share/icons/hicolor', res / 'share/icons/hicolor')

copy_tree(hb / 'share/icons/hicolor', res / 'share/icons/hicolor')
copy_tree(hb / 'share/icons/Adwaita', res / 'share/icons/Adwaita')
for t in ('hicolor', 'Adwaita'):
    for m in (res / 'share/icons' / t).glob('*/mimetypes'): shutil.rmtree(m)
    cache = res / 'share/icons' / t / 'icon-theme.cache'
    if cache.exists(): cache.unlink()
    run(hb / 'bin/gtk3-update-icon-cache', '-q', '-f', '-t', res / 'share/icons' / t)
schemas = res / 'share/glib-2.0/schemas'
schemas.mkdir(parents=True)
for x in (hb / 'share/glib-2.0/schemas').glob('*.xml'):
    if x.name.startswith(('org.gtk.', 'org.gnome.desktop.')): shutil.copy2(x, schemas)
run(hb / 'bin/glib-compile-schemas', schemas)
for mo in (hb / 'share/locale').glob('*/LC_MESSAGES/*.mo'):
    if mo.name in ('gtk30.mo', 'gtk30-properties.mo', 'glib20.mo', 'gdk-pixbuf.mo'):
        d = res / 'share/locale' / mo.parent.parent.name / 'LC_MESSAGES'
        d.mkdir(parents=True, exist_ok=True)
        shutil.copy2(mo, d / mo.name)

PIX = 'lib/gdk-pixbuf-2.0/2.10.0'
IM = 'lib/gtk-3.0/3.0.0'
copy_tree(hb / PIX / 'loaders', res / PIX / 'loaders')
copy_tree(hb / IM / 'immodules', res / IM / 'immodules')
(res / 'lib/gio/modules').mkdir(parents=True)
for m in (hb / 'lib/gio/modules').glob('*'):
    if re.search(r'gnutls|openssl', m.name): shutil.copy2(m, res / 'lib/gio/modules' / m.name)
pix = run(hb / 'bin/gdk-pixbuf-query-loaders', env=dict(os.environ, GDK_PIXBUF_MODULEDIR=str(hb / PIX / 'loaders')))
if 'image/svg' not in pix: raise SystemExit('no SVG loader for gdk-pixbuf (librsvg): GTK would draw no icons')
pix = re.sub(r'"[^"\n]*/loaders/', f'"@RES@/{PIX}/loaders/', pix)
(res / PIX / 'loaders.cache').write_text(pix)
im = run(hb / 'bin/gtk-query-immodules-3.0')
im = re.sub(r'"[^"\n]*/immodules/', f'"@RES@/{IM}/immodules/', im)
im = re.sub(r'"[^"\n]*/share/locale"', '"@RES@/share/locale"', im)
(res / IM / 'immodules.cache').write_text(im)

copy_tree(deps / 'lib/enchant-2', res / 'lib/enchant-2')
for f in (res / 'lib/enchant-2').glob('*.la'): f.unlink()
copy_tree(deps / 'share/enchant-2', res / 'share/enchant-2')

(res / 'etc/fonts').mkdir(parents=True)
shutil.copy2(here / 'fonts.conf', res / 'etc/fonts/fonts.conf')
(res / 'etc/fonts/conf.d').mkdir()
for c in (hb / 'etc/fonts/conf.d').glob('*.conf'):
    shutil.copy2(c.resolve(), res / 'etc/fonts/conf.d' / c.name)
copy_tree(deps / 'share/fonts/docs', res / 'share/fonts/docs')

for pem in (hb / 'share/ca-certificates/cacert.pem', hb / 'etc/ca-certificates/cert.pem', hb / 'etc/openssl@3/cert.pem'):
    if pem.exists():
        (res / 'etc/ssl').mkdir(parents=True, exist_ok=True)
        shutil.copy2(pem.resolve(), res / 'etc/ssl/cert.pem')
        break

for i in (here / 'icons').glob('*.icns'): shutil.copy2(i, res / i.name)
with open(C / 'Info.plist', 'wb') as h:
    h.write(run(sys.executable, here / 'gen-plist.py', version, MIN_MACOS, res).encode())
(C / 'PkgInfo').write_text('APPL????')


SEARCH = [deps / 'lib', hb / 'lib'] + sorted((hb / 'opt').glob('*/lib'))
OURS = (str(hb), str(deps), '/opt/homebrew', '/usr/local')
copied = {}
sources = []


def rpaths(f):
    out, lines = [], run('otool', '-l', f).splitlines()
    for i, l in enumerate(lines):
        if 'cmd LC_RPATH' in l:
            m = re.search(r'path (.*) \(offset', lines[i + 2])
            if m: out.append(m.group(1))
    return out


def find(ref, f):
    name = ref.split('/')[-1]
    if ref.startswith('@rpath/'):
        for r in rpaths(f):
            p = pathlib.Path(r.replace('@loader_path', str(f.parent)).replace('@executable_path', str(macos))) / ref[7:]
            if p.exists(): return p
    elif ref.startswith('@loader_path/'):
        p = f.parent / ref[13:]
        if p.exists(): return p
    elif ref.startswith('/'):
        p = pathlib.Path(ref)
        if p.exists(): return p
    for d in SEARCH:
        if (d / name).exists(): return d / name
    raise SystemExit(f'{f}: {ref} not found')


def deps_of(f):
    lines = run('otool', '-L', f).splitlines()[1:]
    refs = [l.strip().split(' (')[0] for l in lines]
    own = run('otool', '-D', f).splitlines()[1:]
    return [r for r in refs if not own or r != own[0].strip()]


def fix(f):
    os.chmod(f, 0o755)
    args = []
    for ref in deps_of(f):
        if ref.startswith(('/usr/lib/', '/System/')): continue
        if not (ref.startswith(OURS) or ref.startswith('@')): continue
        if ref.startswith('@executable_path/../Frameworks/'): continue
        real = find(ref, f)
        name = ref.split('/')[-1]
        if name not in copied:
            copied[name] = fw / name
            sources.append(real.resolve())
            shutil.copy2(real.resolve(), fw / name)
            todo.append(fw / name)
        args += ['-change', ref, f'@executable_path/../Frameworks/{name}']
    if f.parent == fw: args += ['-id', f'@executable_path/../Frameworks/{f.name}']
    for r in rpaths(f):
        if r.startswith(OURS): args += ['-delete_rpath', r]
    if args: run('install_name_tool', *args, f)


todo = [p for p in C.rglob('*') if p.is_file() and not p.is_symlink() and is_macho(p)]
while todo:
    fix(todo.pop())


lic = res / 'share/licenses'
cellar = (hb / 'Cellar').resolve()
names = set()
for src_lib in sources:
    parts = src_lib.parts
    if str(src_lib).startswith(str(cellar)) and len(parts) > len(cellar.parts) + 1:
        names.add(parts[len(cellar.parts)])
for n in ('gtk+3', 'adwaita-icon-theme', 'hicolor-icon-theme', 'glib', 'glib-networking', 'gdk-pixbuf', 'librsvg', 'fontconfig', 'ca-certificates', 'gsettings-desktop-schemas'):
    names.add(n)
for n in sorted(names):
    for keg in sorted((cellar / n).glob('*'))[-1:]:
        for f in keg.iterdir():
            if f.is_file() and re.match(r'(COPYING|LICEN[CS]E|NOTICE|AUTHORS|COPYRIGHT)', f.name, re.I):
                (lic / n).mkdir(parents=True, exist_ok=True)
                shutil.copy2(f, lic / n / f.name)
copy_tree(deps / 'share/licenses', lic)
for f in (deps / 'share/fonts/docs').glob('*OFL.txt'):
    (lic / 'fonts').mkdir(parents=True, exist_ok=True)
    shutil.copy2(f, lic / 'fonts' / f.name)


inner = [p for p in C.rglob('*') if p.is_file() and is_macho(p) and p != macos / 'docs']
for p in inner: run('codesign', '--force', '--sign', '-', '--timestamp=none', p)
run('codesign', '--force', '--sign', '-', '--timestamp=none', app)
run('codesign', '--verify', '--deep', '--strict', app)
left = [f'{p}: {r}' for p in C.rglob('*') if p.is_file() and is_macho(p) for r in deps_of(p) if r.startswith(OURS)]
if left: raise SystemExit('still outside Docs.app:\n' + '\n'.join(left))

arch = run('uname', '-m').strip()
dmg = out / f'Docs-{version}-macos-{arch}.dmg'
stage = out / 'dmg'
if stage.exists(): shutil.rmtree(stage)
stage.mkdir()
run('ditto', app, stage / 'Docs.app')
os.symlink('/Applications', stage / 'Applications')
if dmg.exists(): dmg.unlink()
run('hdiutil', 'create', '-volname', f'Docs {version}', '-srcfolder', stage, '-fs', 'HFS+', '-format', 'UDZO', '-ov', dmg)
shutil.rmtree(stage)
size = sum(p.stat().st_size for p in app.rglob('*') if p.is_file())
print(f'{app}: {len(copied)} libraries, {size >> 20} MiB\n{dmg}: {dmg.stat().st_size >> 20} MiB')
