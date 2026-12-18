#!/usr/bin/env python3
import pathlib, re, sys
R = pathlib.Path(__file__).resolve().parent.parent
LANG = R/'data/i18n/lang'
FORMS = {'uk': 3, 'pl': 3, 'de': 2, 'fr': 2, 'es': 2, 'pt': 2, 'it': 2}
CAL = {'@months': 12, '@months-of': 12, '@mon': 12, '@days': 7, '@day': 7}
SKIP = {'ИСТИНА', 'ЛОЖЬ'}
conv = lambda s: re.findall(r'%[-+ 0#\d.*]*(?:l|ll|z|h)?[a-zA-Z]', s.replace('%%', ''))

def read(f):
    return dict(l.split('\t', 1) for l in f.read_text().splitlines() if l and l[0] != '#' and '\t' in l) if f.exists() else {}

def base():
    out = {}
    for f in sorted((R/'data/i18n').glob('*.tsv')):
        if f.name == 'sheet-func.tsv': continue
        out.update(read(f))
    for s in SKIP: out.pop(s, None)
    for f in sorted((R/'src').rglob('*.c')):
        for m in re.finditer(r'od_plural\([^"]*' + r'\s*,\s*'.join([r'"((?:[^"\\]|\\.)*)"'] * 5), f.read_text()):
            out['+' + m[1]] = m[4] + '|' + m[5]
    return out

def check(code, t, b):
    bad = []
    for k, v in t.items():
        if k in CAL:
            if v.count('|') + 1 != CAL[k]: bad.append(f'{k}: {v.count("|") + 1} names')
        elif k not in b: bad.append(f'not in the program any more: {k}')
        elif k[0] == '+':
            if v.count('|') + 1 != FORMS.get(code, 1): bad.append(f'{k}: forms {v}')
            if any(conv(x) != conv(k) for x in v.split('|')): bad.append(f'{k}: conversions {v}')
        elif conv(k) != conv(v): bad.append(f'conversions differ: {k} | {v}')
        elif not v.strip(): bad.append(f'empty: {k}')
    return bad

def main(a):
    b = base()
    if not a:
        n = 0
        for f in sorted(LANG.glob('*.tsv')):
            t = read(f); bad = check(f.stem, t, b); n += len(bad)
            print(f'{f.stem}: {sum(k in t for k in b)} of {len(b)}')
            for x in bad[:20]: print('  ', x)
        return bool(n)
    f = LANG/f'{a[1]}.tsv'; t = read(f)
    if a[0] == 'todo':
        for k in list(CAL) + list(b):
            if k not in t: print(k + '\t' + b.get(k, ''))
    else:
        new = read(pathlib.Path(a[2])); bad = check(a[1], new, b)
        for x in bad: print(x)
        if bad: return 1
        t.update(new); LANG.mkdir(exist_ok=True)
        f.write_text(''.join(f'{k}\t{t[k]}\n' for k in list(CAL) + list(b) if k in t))
        print(len(new), 'added')
    return 0
sys.exit(main(sys.argv[1:]))
