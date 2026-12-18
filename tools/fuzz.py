#!/usr/bin/env python3
import io, os, pathlib, random, re, subprocess, sys, threading, time, zipfile
args = sys.argv[1:]; only = ''
if '-k' in args: i = args.index('-k'); only = args[i + 1]; del args[i:i + 2]
binary, out, secs, seeds = args[0], pathlib.Path(args[1]), int(args[2]), args[3:]
EXT = set('docx doc odt rtf xlsx xlsb xls ods pptx ppt odp pdf djvu epub fb2 md eml ipynb'.split())
pool = [f for d in seeds for f in pathlib.Path(d).rglob('*') if f.is_file() and f.suffix[1:].lower() in EXT and f.stat().st_size < 400_000 and f.name.endswith(only)]
by = {}
for f in pool: by.setdefault(f.suffix.lower(), []).append(f)
out.mkdir(parents=True, exist_ok=True)
rd, wr = os.pipe()
disp = subprocess.Popen(['Xvfb', '-displayfd', str(wr), '-screen', '0', '800x600x24'], pass_fds=[wr], stderr=subprocess.DEVNULL); os.close(wr)
env = {k: v for k, v in os.environ.items() if k not in ('WAYLAND_DISPLAY', 'DBUS_SESSION_BUS_ADDRESS')}
env.update(DISPLAY=':' + os.read(rd, 16).decode().strip(), GDK_BACKEND='x11', NO_AT_BRIDGE='1', OD_LANG='en', GIO_USE_VFS='local', OD_PROBE_PAGES='3', XDG_CONFIG_HOME=str(out/'cfg'), XDG_CACHE_HOME=str(out/'cache'), XDG_STATE_HOME=str(out/'state'),
           ASAN_OPTIONS='detect_leaks=0:allocator_may_return_null=1:max_allocation_size_mb=3000:hard_rss_limit_mb=4000')
NUM = [b'0', b'-1', b'1', b'2147483647', b'-2147483648', b'4294967296', b'99999999999999999999', b'1e308', b'nan', b'', b'65536', b'1048577', b'0.0000001', b'x']

def xml(b, r):
    for _ in range(r.choice([1, 1, 2, 4, 9])):
        k = r.random()
        if k < .5:
            m = list(re.finditer(rb'="([^"]*)"', b[:400000]))
            if m: x = r.choice(m); b = b[:x.start(1)] + r.choice(NUM + [x[1] * 2, x[1][::-1], b'A' * 3000]) + b[x.end(1):]
        elif k < .8:
            m = list(re.finditer(rb'<(\w+:?\w*)[^>]*?(/>|>.*?</\1>)', b[:200000], re.S))
            if m:
                x = r.choice(m); y = r.choice(m); q = r.random()
                if q < .35: b = b[:x.start()] + b[x.end():]
                elif q < .7: b = b[:x.start()] + x[0] * r.choice([2, 3, 40]) + b[x.end():]
                else: b = b[:y.start()] + x[0] + b[y.start():]
        elif k < .95:
            m = list(re.finditer(rb'>([^<]+)<', b[:400000]))
            if m: x = r.choice(m); b = b[:x.start(1)] + r.choice(NUM + [b'\xff\xfe', b'&#x1;', x[1] * 50]) + b[x.end(1):]
        else: b = b[:r.randrange(len(b) + 1)]
    return b

def raw(b, r):
    b = bytearray(b)
    if not b: return bytes(b)
    for _ in range(r.choice([1, 2, 5, 20, 80])):
        i = r.randrange(len(b)); k = r.random()
        if k < .5: b[i] = r.choice([0, 255, 127, 128, r.randrange(256)])
        elif k < .75: b[i:i + 4] = r.choice([b'\xff\xff\xff\xff', b'\0\0\0\0', b'\xff\xff\xff\x7f', b'\0\0\0\x80', b'\1\0\0\0'])
        elif k < .9: n = r.randrange(1, 64); j = r.randrange(len(b)); b[i:i + n] = b[j:j + n]
        else: del b[i:i + r.randrange(1, 64)]
        if not b: break
    return bytes(b)

def damage(f, r):
    d = f.read_bytes()
    if d[:2] == b'PK' and r.random() < .93:
        try:
            z = zipfile.ZipFile(io.BytesIO(d)); names = z.namelist(); parts = {n: z.read(n) for n in names}
        except Exception: return raw(d, r)
        good = [n for n in names if n.endswith(('.xml', '.rels', '.bin')) and parts[n] and 'docProps' not in n]
        for _ in range(r.choice([1, 1, 2, 3])):
            if not good: break
            n = r.choice(good)
            if r.random() < .05: parts.pop(n, None); continue
            if n in parts: parts[n] = xml(parts[n], r) if not n.endswith('.bin') else raw(parts[n], r)
        o = io.BytesIO()
        with zipfile.ZipFile(o, 'w', zipfile.ZIP_DEFLATED) as w:
            for n in names:
                if n in parts: w.writestr(n, parts[n])
        return o.getvalue()
    return xml(d, r) if f.suffix in ('.fb2', '.rtf', '.md', '.eml', '.ipynb') and r.random() < .5 else raw(d, r)

end = time.time() + secs; seen = {}; runs = 0; lock = threading.Lock()
def worker(k):
    global runs
    r = random.Random(time.time_ns() + k)
    while time.time() < end:
        f = r.choice(by[r.choice(list(by))]); t = out/f'try{k}{f.suffix}'; t.write_bytes(damage(f, r)); d = out/f'w{k}'; d.mkdir(exist_ok=True); why = None
        try:
            p = subprocess.run([binary, '--probe', str(t), str(d)], env=env, capture_output=True, text=True, errors='replace', timeout=45)
            if p.returncode:
                s = re.search(r'AddressSanitizer: (\S+)', p.stderr); at = re.findall(r'#\d+ 0x\w+ in (\w+) (?:\.\./)?(src/[^\s:]+:\d+)', p.stderr) or re.findall(r'#\d+ 0x\w+ in (\w+)()', p.stderr)[:4]
                why = (s[1] if s else f'exit {p.returncode}') + ' ' + ' < '.join(f'{a} {b}' for a, b in at[:3])
                err = p.stderr
        except subprocess.TimeoutExpired: why = 'hang ' + f.suffix; err = ''
        with lock:
            runs += 1
            if why:
                key = ' '.join(why.split(' < ')[:2])
                if key not in seen:
                    seen[key] = 1; n = out/f'bad{len(seen):02}{f.suffix}'; n.write_bytes(t.read_bytes()); n.with_suffix(n.suffix + '.txt').write_text(why + '\n' + err[:9000])
                    print(n.name, why[:230], flush=True)
                else: seen[key] += 1
T = [threading.Thread(target=worker, args=(k,)) for k in range(max(2, (os.cpu_count() or 4) - 3))]
[t.start() for t in T]; [t.join() for t in T]; disp.terminate()
print(f'{runs} files, {len(seen)} ways to fall:', sorted(seen.values(), reverse=True))
