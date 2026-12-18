#!/usr/bin/env python3
import argparse, concurrent.futures as cf, os, pathlib, re, shutil, signal, subprocess, sys, tempfile, time
A = argparse.ArgumentParser(); A.add_argument('binary'); A.add_argument('-k', default=''); A.add_argument('--shots'); A.add_argument('-j', type=int, default=4); a = A.parse_args()
R = pathlib.Path(__file__).resolve().parent.parent; T = R/'tests'; binary = os.path.abspath(a.binary)
work = pathlib.Path(tempfile.mkdtemp(prefix='docs-smoke-', dir=pathlib.Path.home()/'.cache'))
LANGS = ['en', 'ru'] + sorted(f.stem for f in (R/'data/i18n/lang').glob('*.tsv'))
THEMES = ['black', 'dark', 'midnight', 'coffee', 'light', 'paper', 'ice', 'contrast']
PANEL = (307, 477)
ASKS = ('plan.pdf', 'plan.odt')
QUIET = re.compile(r'dbus|portal|Gtk-Message|keyring|control socket|Vulkan|libEGL|at-spi|a11y|session manager', re.I)

class App:
    def __init__(s, name, file=None, lang='en', keep=None, **settings):
        s.name = name; s.d = keep or work/name; s.d.mkdir(exist_ok=True); s.bad = []
        rd, wr = os.pipe(); s.x = subprocess.Popen(['Xvfb', '-displayfd', str(wr), '-screen', '0', '1300x860x24'], pass_fds=[wr], stderr=subprocess.DEVNULL); os.close(wr)
        s.env = {k: v for k, v in os.environ.items() if k not in ('WAYLAND_DISPLAY', 'DBUS_SESSION_BUS_ADDRESS')}
        s.env.update(DISPLAY=':' + os.read(rd, 16).decode().strip(), GDK_BACKEND='x11', NO_AT_BRIDGE='1', OD_LANG=lang, CUPS_SERVER='/nowhere', GIO_USE_VFS='local', ASAN_OPTIONS='detect_leaks=0:abort_on_error=1', XDG_CONFIG_HOME=str(s.d/'cfg'),
                     XDG_STATE_HOME=str(s.d/'state'), XDG_CACHE_HOME=str(s.d/'cache'), XDG_DATA_HOME=str(s.d/'data'), XDG_RUNTIME_DIR=str(s.d/'run'), OD_SIZE='1300x860')
        (s.d/'run').mkdir(mode=0o700, exist_ok=True)
        c = s.d/'cfg/docs'; c.mkdir(parents=True, exist_ok=True)
        if settings or not (c/'settings.ini').exists(): (c/'settings.ini').write_text('[docs]\nsplash=false\n' + ''.join(f'{k}={v}\n' for k, v in settings.items()))
        s.err = open(s.d/'err.txt', 'a+'); s.p = subprocess.Popen([binary] + ([str(file)] if file else []), env=s.env, stderr=s.err, stdout=subprocess.DEVNULL, start_new_session=True)
        for _ in range(60):
            time.sleep(.25); w = s.do('search', '--onlyvisible', '--name', '.').split()
            if w: break
        else: s.bad.append('no window')
        if w: s.do('windowsize', w[0], '1300', '860'); s.do('windowfocus', w[-1])
        time.sleep(1.2)
    def do(s, *c): return subprocess.run(['xdotool', *map(str, c)], env=s.env, capture_output=True, text=True).stdout
    def key(s, *k, wait=.25):
        for x in k: s.do('key', '--clearmodifiers', x); time.sleep(wait)
    def type(s, t): s.do('type', '--delay', '20', t); time.sleep(.3)
    def click(s, x, y): s.do('mousemove', x, y, 'click', 1); time.sleep(.4)
    def write(s, t):
        s.key('ctrl+e', wait=.8)
        if 'pptx' in s.name: s.do('mousemove', 480, 225, 'click', '--repeat', 2, '--delay', 80, 1); time.sleep(.6)
        else: s.click(500, 420)
        s.type(t)
        if 'pptx' in s.name: s.key('Escape')
    def shot(s, n):
        if a.shots: pathlib.Path(a.shots).mkdir(exist_ok=True, parents=True); subprocess.run(['ffmpeg', '-loglevel', 'error', '-y', '-f', 'x11grab', '-draw_mouse', '0', '-video_size', '1300x860', '-i', s.env['DISPLAY'], '-frames:v', '1', f'{a.shots}/{s.name}-{n}.png'])
    def end(s, kill=False):
        if s.p.poll() is not None: s.bad.append(f'ended by itself: {s.p.returncode}')
        else: os.killpg(s.p.pid, signal.SIGKILL if kill else signal.SIGTERM); s.p.wait()
        s.x.terminate(); s.x.wait(); s.err.seek(0)
        for l in dict.fromkeys(re.sub(r'0x\w+|:\d+\)|\d\d:\d\d:[\d.]+', '', l.strip()) for l in s.err if re.search(r'CRITICAL|WARNING|AddressSanitizer|runtime error', l) and not QUIET.search(l)): s.bad.append(l[:200])
        s.err.close()
        return s.bad

def language(l):
    p = App('lang-' + l, lang=l); p.shot('home'); p.key('ctrl+comma', wait=.8); p.shot('settings')
    for y in (130, 162, 194, 258, 305, 337): p.click(90, y)
    return p.end()
def theme(t):
    p = App('theme-' + t, T/'plan.docx', lang='en', theme=t); p.key('ctrl+e', 'ctrl+h', wait=.6); p.type('coffee'); p.shot('find'); p.key('Escape'); p.key('ctrl+p', wait=1.5); p.shot('print'); p.key('Escape'); p.key('ctrl+comma', wait=.8); p.shot('settings')
    return p.end()
def document(f):
    c = work/('copy-' + f); shutil.copyfile(T/f, c)
    p = App('doc-' + f.replace('.', '-'), c); p.write('abc'); p.key('ctrl+z', 'ctrl+shift+z', 'ctrl+f'); p.type('co'); p.key('Return', 'Escape'); p.type('d'); p.shot('edit')
    p.key('ctrl+p', wait=1.5); p.shot('print'); p.key('Escape', 'F11', wait=.8); p.shot('full'); p.key('F11', 'Escape', 'alt+a', wait=.6); p.shot('chat'); p.key('alt+a'); p.key('ctrl+s', wait=1.5)
    if f not in ASKS:
        for _ in range(40):
            if c.read_bytes() != (T/f).read_bytes(): break
            time.sleep(.25)
    if not p.bad and f not in ASKS and c.read_bytes() == (T/f).read_bytes(): p.bad.append('Ctrl+S did not write the file')
    return p.end()
def rescue(f):
    c = work/('lost-' + f); shutil.copyfile(T/f, c); n = 'rescue-' + f.replace('.', '-')
    p = App(n, c); p.write('zzqq ' if f != 'sales.xlsx' else 'zzqq\n'); time.sleep(12); bad = p.end(kill=True)
    d = list((p.d/'state/docs/drafts').glob('*/info'))
    if len(d) != 1: return bad + [f'{len(d)} drafts after it was killed']
    q = App(n, c, keep=p.d); q.shot('ask'); q.key('Return', wait=2); q.shot('back'); q.key('ctrl+s', wait=2); q.shot('saved'); bad += q.end()
    if f in ASKS: return bad
    out = work/'look'/n; out.mkdir(parents=True); r = [x for x in [c, *work.glob('lost-' + f.split('.')[0] + '.*')] if x.exists()]
    x = App.__new__(App); t = ''
    env = {**p.env}; rd, wr = os.pipe(); xv = subprocess.Popen(['Xvfb', '-displayfd', str(wr)], pass_fds=[wr], stderr=subprocess.DEVNULL); os.close(wr); env['DISPLAY'] = ':' + os.read(rd, 16).decode().strip()
    subprocess.run([binary, '--probe', str(c), str(out)], env=env, capture_output=True); xv.terminate()
    if (out/'text0.txt').exists(): t = (out/'text0.txt').read_text()
    if 'zzqq' not in t: bad.append('the words typed before the crash are not in the file saved after it')
    if list((p.d/'state/docs/drafts').glob('*/info')): bad.append('the draft is still there after saving')
    return bad
def panel(_):
    c = work/'panel.xlsx'; shutil.copyfile(T/'sales.xlsx', c); p = App('panel', c); p.key('ctrl+e', wait=.8); p.click(95, 193); p.click(1085, 77); time.sleep(1.2); p.shot('open')
    p.click(PANEL[0], PANEL[1]); p.key('Escape', wait=.6); p.key('ctrl+s', wait=1.5); p.key('alt+Home', wait=1.5); p.shot('home')
    if c.read_bytes() == (T/'sales.xlsx').read_bytes(): p.bad.append('Ctrl+S did not write the file')
    return p.end()
def danger(_):
    c = work/'danger.pdf'; shutil.copyfile(T/'broken.pdf.bad', c); p = App('danger', c); time.sleep(1); p.shot('ask'); return p.end()

jobs = [(language, l) for l in LANGS] + [(theme, t) for t in THEMES] + [(document, f.name) for f in sorted(T.iterdir()) if f.suffix != '.bad'] + [(rescue, f.name) for f in sorted(T.iterdir()) if f.suffix not in ('.bad', '.pdf')] + [(panel, ''), (danger, '')]
jobs = [(f, x) for f, x in jobs if a.k in f'{f.__name__} {x}']; t0 = time.time(); n = 0
with cf.ThreadPoolExecutor(a.j) as ex:
    for (f, x), r in zip(jobs, ex.map(lambda j: j[0](j[1]), jobs)):
        if r: n += 1; print(f.__name__, x, '|', ' | '.join(dict.fromkeys(r)))
print(f'{len(jobs)} walks, {n} with something wrong, {time.time() - t0:.0f} s')
shutil.rmtree(work, ignore_errors=True); sys.exit(bool(n))
