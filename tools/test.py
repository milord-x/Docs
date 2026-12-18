#!/usr/bin/env python3
import argparse, collections, threading, concurrent.futures as cf, hashlib, json, os, pathlib, re, shutil, subprocess, sys, tempfile, time, zipfile
import xml.etree.ElementTree as ET
A = argparse.ArgumentParser(); A.add_argument('binary'); A.add_argument('folder', nargs='+'); A.add_argument('-k', default=''); A.add_argument('-j', type=int, default=max(2, (os.cpu_count() or 4) - 3))
A.add_argument('--accept', action='store_true'); A.add_argument('--keep', action='store_true'); A.add_argument('--time', type=int, default=60)
A.add_argument('--xsd', help='folder with the schemas of OOXML (python-docx has them in ref/xsd)'); A.add_argument('--office', action='store_true', help='LibreOffice reads the files written, too')
a = A.parse_args()
EXT = set('docx docm dotx doc odt rtf xlsx xlsm xltx xlsb xls ods csv pptx pptm ppsx potx ppt odp pdf djvu epub fb2 md txt eml ipynb'.split())
GOLD = pathlib.Path.home()/'.cache/docs-test.json'
work = pathlib.Path(tempfile.mkdtemp(prefix='docs-test-', dir=pathlib.Path.home()/'.cache'))
env = {k: v for k, v in os.environ.items() if k not in ('WAYLAND_DISPLAY', 'DBUS_SESSION_BUS_ADDRESS')}
env.update(GDK_BACKEND='x11', NO_AT_BRIDGE='1', OD_LANG='en', CUPS_SERVER='/nowhere', GIO_USE_VFS='local', XDG_CONFIG_HOME=str(work/'cfg'), XDG_STATE_HOME=str(work/'state'), XDG_CACHE_HOME=str(work/'cache'), ASAN_OPTIONS='detect_leaks=0:allocator_may_return_null=1')
FREE = re.compile(r'docProps/|calcChain|thumbnail|\.rels$|printerSettings|customXml/|\[trash\]|^META-INF|Thumbnails|/$|layout-cache|Configurations', re.I)

def parts(f):
    try:
        with zipfile.ZipFile(f) as z:
            bad = []
            for n in z.namelist():
                if n.endswith(('.xml', '.rels')):
                    try: ET.fromstring(z.read(n))
                    except ET.ParseError as e: bad.append(f'{n}: {e}')
                    except Exception: pass
            return set(z.namelist()), bad
    except Exception: return None, []

def office(f, out, name):
    d = out/name; d.mkdir(); c = d/('x' + f.suffix.lower()); shutil.copyfile(f, c)
    try:
        subprocess.run(['soffice', f'-env:UserInstallation=file://{work}/lo-{threading.get_ident()}', '--headless', '--convert-to', 'pdf', '--outdir', str(d), str(c)], env=env, capture_output=True, timeout=90)
        return subprocess.run(['pdftotext', str(d/'x.pdf'), '-'], capture_output=True, text=True, errors='replace', timeout=30).stdout.split() if (d/'x.pdf').exists() else None
    except subprocess.TimeoutExpired: return None

def one(f):
    out = work/hashlib.md5(str(f).encode()).hexdigest()[:12]; out.mkdir()
    t = time.time(); r = {'find': []}
    try:
        p = subprocess.run([a.binary, '--probe', str(f), str(out)], env=env, capture_output=True, text=True, errors='replace', timeout=a.time)
        line = next((l for l in p.stdout.splitlines() if l.startswith('state=')), '')
        kv = dict(x.split('=', 1) for x in line.split() if '=' in x)
        r.update(state=kv.get('state', 'crash'), pages=kv.get('pages'), text=kv.get('text'))
        if p.returncode or not line:
            s = re.search(r'ERROR: AddressSanitizer: (\S+)', p.stderr); at = re.findall(r'#\d+ 0x\w+ in (\w+) (?:\.\./)?(src/\S+)', p.stderr)
            r['state'] = 'crash'; r['find'].append(f'crash {p.returncode} {s[1] if s else ""} ' + ' < '.join(f'{n} {w}' for n, w in at[:3]))
        for k in ('again', 'edit'):
            if kv.get(k) in ('differs', 'failed'): r['find'].append(f'{k} {kv[k]}' + (' ' + p.stderr.strip().splitlines()[-1][:120] if kv[k] == 'failed' and p.stderr.strip() else ''))
        if kv.get('save', '-') != '-':
            was, _ = parts(f); now, bad = parts(out/kv['save'])
            if was is not None and now is not None and kv['save'].rsplit('.')[-1] == f.suffix[1:].lower():
                lost = sorted(n for n in was - now if not FREE.search(n))
                if lost: r['find'].append('lost ' + ', '.join(lost[:5]))
            if bad: r['find'].append('xml ' + bad[0])
            w = out/('again' + f.suffix.lower())
            if a.xsd and w.exists() and was:
                import ooxml
                for k in {w, out/kv['save']}: r['find'] += ['schema ' + x for x in ooxml.fresh(a.xsd, f, k)[:4]]
            if a.office and w.exists():
                x, y = office(f, out, 'was'), office(w, out, 'now')
                if x is not None and x != y: r['find'].append('office ' + ('cannot open it' if y is None else f'reads other words: {len(x)}→{len(y)} {sorted((collections.Counter(x) - collections.Counter(y)))[:4]} {sorted((collections.Counter(y) - collections.Counter(x)))[:4]}'))
    except subprocess.TimeoutExpired: r.update(state='hang'); r['find'].append('hang')
    r['s'] = round(time.time() - t, 1)
    if not a.keep: shutil.rmtree(out, ignore_errors=True)
    else: r['dir'] = str(out)
    return str(f), r

files = sorted({f for d in a.folder for f in ([pathlib.Path(d)] if pathlib.Path(d).is_file() else pathlib.Path(d).rglob('*')) if f.is_file() and f.suffix[1:].lower() in EXT and a.k in str(f)})
disp = None
if not os.environ.get('DOCS_TEST_DISPLAY'):
    rd, wr = os.pipe()
    disp = subprocess.Popen(['Xvfb', '-displayfd', str(wr), '-screen', '0', '1280x900x24'], pass_fds=[wr], stderr=subprocess.DEVNULL); os.close(wr)
    env['DISPLAY'] = ':' + os.read(rd, 16).decode().strip()
gold = json.loads(GOLD.read_text()) if GOLD.exists() else {}
t0 = time.time()
try:
    with cf.ThreadPoolExecutor(a.j) as ex: res = dict(ex.map(one, files))
finally:
    if disp: disp.terminate()
kinds = collections.Counter(); new = 0
for f, r in res.items():
    g = gold.get(f)
    if g and r['state'] == 'ok' and (g.get('pages'), g.get('text')) != (r['pages'], r['text']): r['find'].append(f"changed pages {g.get('pages')}→{r['pages']} text {g.get('text')}→{r['text']}")
    if g and g.get('state') != r['state'] and r['state'] not in ('crash', 'hang'): r['find'].append(f"changed {g.get('state')}→{r['state']}")
    for x in r['find']: kinds[x.split()[0]] += 1
    fresh = [x for x in r['find'] if not g or x not in g.get('find', [])]
    if fresh: new += 1; print(os.path.basename(f), '|', ' | '.join(fresh), r.get('dir', ''))
print(f"{len(res)} files, {time.time() - t0:.0f} s:", dict(collections.Counter(r['state'] for r in res.values())), dict(kinds), f'{new} files with something new')
if a.accept: gold.update({f: {k: v for k, v in r.items() if k != 'dir'} for f, r in res.items()}); GOLD.write_text(json.dumps(gold))
if not a.keep: shutil.rmtree(work, ignore_errors=True)
sys.exit(bool(new))
