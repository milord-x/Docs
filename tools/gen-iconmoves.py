#!/usr/bin/env python3
import math, pathlib, re, sys
R = pathlib.Path(__file__).resolve().parent.parent
CH = 'x y r k X Y o f w d m'.split()
REST = dict(x=0, y=0, r=0, k=0, X=1, Y=1, o=1, f=1, d=0, m=0)
EASE = {'linear': (0, 0, 1, 1), 'ease': (.25, .1, .25, 1), 'ease-in': (.42, 0, 1, 1), 'ease-out': (0, 0, .58, 1), 'ease-in-out': (.42, 0, .58, 1)}
OF = {'opacity': 'o', 'fill-opacity': 'f', 'stroke-width': 'w', 'stroke-dashoffset': 'd', 'd': 'm', 'transform': 'xyrkXY'}
NUM = r'-?\d*\.?\d+(?:e-?\d+)?'

def die(n, m): sys.exit(f'{n}.svg: {m}')

def transform(n, s):
    out, rank = {}, -1
    for f, a in re.findall(r'(\w+)\(([^)]*)\)', s):
        v = [float(x) for x in re.findall(NUM, a)]
        t = {'translate': 0, 'translateX': 0, 'translateY': 0, 'rotate': 1, 'skewX': 2, 'scale': 3, 'scaleX': 3, 'scaleY': 3}.get(f)
        if t is None or t < rank: die(n, 'transform must be translate, rotate, skewX, scale: ' + s)
        rank = t
        if f == 'translate': out.update(x=v[0], y=v[1] if len(v) > 1 else 0)
        elif f == 'translateX': out['x'] = v[0]
        elif f == 'translateY': out['y'] = v[0]
        elif f == 'rotate': out['r'] = v[0]
        elif f == 'skewX': out['k'] = v[0]
        elif f == 'scale': out.update(X=v[0], Y=v[-1])
        elif f == 'scaleX': out['X'] = v[0]
        else: out['Y'] = v[0]
    return out

def values(n, d):
    out = {}
    for k, v in d.items():
        if k == 'transform': out.update({c: REST[c] for c in 'xyrkXY'}); out.update(transform(n, v))
        elif k == 'd': out['m'] = re.search(r'path\("([^"]*)"\)', v)[1]
        elif k in OF: out[OF[k]] = float(v.replace('px', ''))
        elif k not in ('transition', 'animation', 'transform-origin', 'stroke-dasharray'): die(n, 'unknown property ' + k)
    return out

split = lambda s: [x.strip() for x in re.split(r',(?![^(]*\))', s)]

def timing(s):
    e = re.search(r'cubic-bezier\(([^)]*)\)', s)
    ease = tuple(float(x) for x in e[1].split(',')) if e else EASE['ease']
    s = re.sub(r'cubic-bezier\([^)]*\)', '', s)
    ms, name = [], None
    for w in s.split():
        m = re.fullmatch(r'([\d.]+)(ms|s)', w)
        if m: ms.append(float(m[1]) * (1 if m[2] == 'ms' else 1000))
        elif w in EASE: ease = EASE[w]
        elif w not in ('both', 'forwards'): name = w
    return name, (ms + [0])[0], ease, (ms + [0, 0])[1]

def transitions(s):
    out = {}
    for t in split(s or ''):
        if not t or t == 'none': continue
        name, dur, ease, delay = timing(t)
        for c in (''.join(OF.values()) if name == 'all' else OF.get(name, '')): out[c] = (dur, ease, delay)
    return out

INHERIT = ('stroke-width', 'fill-opacity')
def merge(k, parent, b, h):
    out = []
    for p, c in zip(parent, (b, h)):
        c = dict(c)
        if k in p: c[k] = p[k]
        t = [x for x in split(p.get('transition', '')) if x.split()[0] == k]
        if t:
            have = [x for x in split(c.get('transition', '')) if x and x != 'none']
            c['transition'] = ','.join(have + t)
        if p.get('animation'): c['animation'] = ','.join(x for x in (c.get('animation'), *[y for y in split(p['animation'])  if k in FRAMES[y.split()[0]]]) if x)
        out.append(c)
    return out

def bake(n, d, t):
    m = (1, 0, 0, 1, 0, 0)
    def mul(a, b): return (a[0]*b[0]+a[2]*b[1], a[1]*b[0]+a[3]*b[1], a[0]*b[2]+a[2]*b[3], a[1]*b[2]+a[3]*b[3], a[0]*b[4]+a[2]*b[5]+a[4], a[1]*b[4]+a[3]*b[5]+a[5])
    for f, a in re.findall(r'(\w+)\(([^)]*)\)', t):
        v = [float(x) for x in re.findall(NUM, a)]
        if f == 'translate': m = mul(m, (1, 0, 0, 1, *v))
        elif f == 'scale': m = mul(m, (v[0], 0, 0, v[-1], 0, 0))
        elif f == 'rotate':
            c, s = math.cos(math.radians(v[0])), math.sin(math.radians(v[0]))
            m = mul(m, mul(mul((1, 0, 0, 1, v[1], v[2]), (c, s, -s, c, 0, 0)), (1, 0, 0, 1, -v[1], -v[2])))
        else: die(n, 'transform ' + f)
    k, out = math.hypot(m[0], m[1]), []
    pt = lambda x, y: f'{m[0]*x+m[2]*y+m[4]:.4g} {m[1]*x+m[3]*y+m[5]:.4g}'
    for op, a in re.findall(r'([A-Za-z])([^A-Za-z]*)', d):
        v = [float(x) for x in re.findall(NUM, a)]
        if op in 'MLC': out.append(op + ' '.join(pt(*v[i:i+2]) for i in range(0, len(v), 2)))
        elif op == 'A': out.append('A' + ' '.join(f'{v[i]*k:.4g} {v[i+1]*k:.4g} {v[i+2]:g} {v[i+3]:g} {v[i+4]:g} ' + pt(v[i+5], v[i+6]) for i in range(0, len(v), 7)))
        elif op == 'Z': out.append('Z')
        else: die(n, 'transform on relative path data')
    return ''.join(out)

NODES, TRACKS, KEYS, ICONS = [], [], [], []
FRAMES = {}
f = lambda v: f'{v:.5g}'.replace('-0.', '-.').removeprefix('0') if 0 < abs(v) < 1 else f'{v:.5g}'
q = lambda s: 'NULL' if s is None else '"' + s + '"'

def icon(path):
    n = path.stem
    s = re.sub(r'<!--.*?-->', '', path.read_text(), flags=re.S)
    css = '\n'.join(re.findall(r'<style>(.*?)</style>', s, re.S))
    body = re.sub(r'<style>.*?</style>', '', s, flags=re.S)
    frames = {}
    def kf(m):
        frames[m[1]] = [(float(p), dict(x.split(':', 1) for x in d.split(';') if x)) for p, d in re.findall(r'([\d.]+)%\{([^}]*)\}', m[2])]
        return ''
    css = re.sub(r'@keyframes ([\w-]+)\{((?:[^{}]*\{[^}]*\})*)\s*\}', kf, css)
    css = re.sub(r'@media[^{]*\{', '', css)
    FRAMES.clear(); FRAMES.update({k: {x for _, d in v for x in d} for k, v in frames.items()})
    base, hover = [], []
    for sel, d in re.findall(r'([^{}]+)\{([^{}]*)\}', css):
        decl = {k.strip(): v.strip() for k, v in (x.split(':', 1) for x in re.split(r';(?![^(]*\))', d) if x.strip())}
        m = re.match(r'\s*(?:\.[\w-]+:hover\s+)?\.([\w-]+)', sel)
        (hover if ':hover' in sel else base).append((m[1], decl))
    def cascade(rules, cls):
        out = {}
        for c, d in rules:
            if c in cls: out.update(d)
        return out
    n0, t0, stack, root, inherit = len(NODES), len(TRACKS), [-1], {}, [{}]
    for close, tag, at, end in re.findall(r'<(/?)(\w+)((?:\s+[\w:-]+="[^"]*")*)\s*(/?)>', body):
        a = dict(re.findall(r'([\w:-]+)="([^"]*)"', at))
        if tag == 'svg':
            if not close: root = a
            continue
        if close: stack.pop(); inherit.pop(); continue
        if tag not in ('g', 'path'): die(n, 'element ' + tag)
        if tag == 'path' and a.get('fill') == 'none' and a.get('stroke') == 'none': continue
        cls = a.get('class', '').split()
        b, h = cascade(base, cls), cascade(hover, cls)
        own = {k for k in INHERIT if k in b or k in h or k in a}
        for k in INHERIT:
            if k not in own and inherit[-1].get(k): b, h = merge(k, inherit[-1][k], b, h)
        if tag == 'g' and not end:
            inherit.append({k: (b, h) if k in b or k in h else None for k in INHERIT})
            b, h = ({k: v for k, v in d.items() if k not in INHERIT} for d in (b, h))
        full = {**b, **h}
        rest = {**REST, 'w': float(a.get('stroke-width', root.get('stroke-width', 1)))}
        rv = values(n, b); d = a.get('d'); d2 = None
        if 'transform' in a and d: d = bake(n, d, a['transform'])
        elif 'transform' in a: die(n, 'transform attribute on g')
        if 'm' in rv: d = rv.pop('m')
        rest.update(rv)
        hv = values(n, full)
        if 'm' in hv:
            d2 = hv['m'] if hv['m'] != d else None
            hv['m'] = 1 if d2 else 0
        ti, to = transitions(full.get('transition')), transitions(b.get('transition'))
        anim = {}
        for x in split(full.get('animation', '')):
            if not x: continue
            name, dur, ease, delay = timing(x)
            ks = [(p, values(n, {k: v for k, v in z.items() if k != 'animation-timing-function'})) for p, z in frames[name]]
            for c in ks[0][1]:
                if tag == 'g' and c in 'wf': continue
                anim[c] = (dur, ease, delay, [(p, z[c]) for p, z in ks if c in z])
        idx = len(NODES) - n0
        for c in CH:
            r0, r1 = rest.get(c), hv.get(c, rest.get(c))
            od, oe, ol = to.get(c, (0, EASE['linear'], 0))
            if c in anim:
                dur, ease, delay, ks = anim[c]
                if all(v == r0 for _, v in ks) and r1 == r0: continue
                if ks[0][0] != 0 or ks[-1][0] != 100: die(n, 'keyframes must go from 0% to 100%')
                k0 = len(KEYS); KEYS.extend((p / 100, v) for p, v in ks)
                TRACKS.append((idx, c, r0, r1, delay, dur, ol, od, ease, oe, k0, len(ks)))
            elif r1 != r0:
                dur, ease, delay = ti.get(c, (0, EASE['linear'], 0))
                TRACKS.append((idx, c, r0, r1, delay, dur, ol, od, ease, oe, 0, 0))
        fill, stroke = a.get('fill', root.get('fill', 'currentColor')), a.get('stroke', root.get('stroke', 'none'))
        flags = (fill == 'currentColor') | (stroke == 'currentColor') << 1 | (a.get('fill-rule') == 'evenodd') << 2 | (a.get('stroke-linecap', root.get('stroke-linecap')) == 'round') << 3
        org = [float(x) for x in re.findall(NUM, full.get('transform-origin', '0 0'))]
        dash = [float(x) for x in re.findall(NUM, full.get('stroke-dasharray', '0 0'))]
        if dash[0] and a.get('pathLength') != '1': die(n, 'dashes need pathLength="1"')
        for c in 'xyrkXY':
            if rest[c] != REST[c] and not any(t[0] == idx and t[1] == c for t in TRACKS[t0:]):
                TRACKS.append((idx, c, rest[c], rest[c], 0, 0, 0, 0, EASE['linear'], EASE['linear'], 0, 0))
        NODES.append((d if tag == 'path' else None, d2, stack[-1], flags, rest['w'], rest['o'], rest['f'], rest['d'], *org, *dash))
        if tag == 'g' and not end: stack.append(idx)
    if root.get('viewBox') != '0 0 24 24': die(n, 'viewBox')
    ICONS.append((n, n0, len(NODES) - n0, t0, len(TRACKS) - t0, int(root.get('shape-rendering') == 'crispEdges')))

for p in sorted((R/'data/motion').glob('*.svg'), key=lambda p: p.stem): icon(p)
e = lambda t: '{' + ','.join(map(f, t)) + '}'
o = ['#include "iconmotion.h"', '',
     'const OdMoveKey od_move_keys[] = {'] + [f'  {{{f(a)}, {f(b)}}},' for a, b in KEYS or [(0, 0)]] + ['};', '', 'const OdMoveTrack od_move_tracks[] = {']
for t in TRACKS: o.append(f"  {{{t[0]}, OD_CH_{CH.index(t[1])}, {f(t[2])}, {f(t[3])}, {t[4]:.0f}, {t[5]:.0f}, {t[6]:.0f}, {t[7]:.0f}, {e(t[8])}, {e(t[9])}, {t[10]}, {t[11]}}},")
o += ['};', '', 'const OdMoveNode od_move_nodes[] = {'] + [f'  {{{q(x[0])}, {q(x[1])}, {x[2]}, {x[3]}, ' + ', '.join(map(f, x[4:])) + '},' for x in NODES]
o += ['};', '', 'const OdMove od_moves[] = {'] + [f'  {{"{a}", {b}, {c}, {d}, {g}, {h}}},' for a, b, c, d, g, h in ICONS]
o += ['};', 'const guint od_n_moves = G_N_ELEMENTS(od_moves);',
      f'G_STATIC_ASSERT(OD_ART_TRACKS >= {max(i[4] for i in ICONS)});', f'G_STATIC_ASSERT(OD_ART_NODES >= {max(i[2] for i in ICONS)});', '']
(R/'src/iconmoves.c').write_text('\n'.join(o).replace('OD_CH_', ''))
print(len(ICONS), 'icons,', len(NODES), 'nodes,', len(TRACKS), 'tracks,', len(KEYS), 'keys; at most', max(i[4] for i in ICONS), 'tracks and', max(i[2] for i in ICONS), 'nodes; longest', max(t[4] + t[5] for t in TRACKS), 'ms')
