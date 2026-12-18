#!/usr/bin/env python3
import pathlib, re, sys
R = pathlib.Path(__file__).resolve().parent.parent
tr, bad = {}, 0
for f in sorted((R/'data/i18n').glob('*.tsv')):
    for n, l in enumerate(f.read_text().splitlines(), 1):
        if not l or l[0] == '#': continue
        if l.count('\t') != 1 or not all(l.split('\t')): print(f'{f.name}:{n}: malformed'); bad += 1; continue
        a, b = l.split('\t')
        if re.search('[А-Яа-яЁё]', b): print(f'{f.name}:{n}: Cyrillic in the English text'); bad += 1
        conv = lambda s: re.findall(r'%[-+ 0#\d.*]*(?:l|ll|z|h)?[a-zA-Z]', s.replace('%%', ''))
        if conv(a) != conv(b): print(f'{f.name}:{n}: printf conversions differ: {a} | {b}'); bad += 1
        if tr.get(a, b) != b: print(f'{f.name}:{n}: conflicting translation of {a!r}'); bad += 1
        tr[a] = b
LIT = r'"(?:[^"\\\n]|\\.)*"'
dirs = [R/'src'/d for d in sys.argv[1:]] or [R/'src']
used = set()
for d in dirs:
    for f in sorted(d.rglob('*.[ch]')):
        if f.name in ('i18n.c', 'i18n.h'): continue
        s = f.read_text()
        ignore = {i for i, l in enumerate(s.split('\n'), 1) if 'i18n-ignore' in l}
        s = re.sub(LIT + r"|'(?:[^'\\\n]|\\.)+'|/\*.*?\*/|//[^\n]*", lambda m: m[0] if m[0][0] == '"' else re.sub(r'[^\n]', ' ', m[0]), s, flags=re.S)
        for m in re.finditer(LIT + r'(?:\s*' + LIT + ')*', s):
            text = ''.join(x[1:-1] for x in re.findall(LIT, m[0]))
            line = s.count('\n', 0, m.start()) + 1
            if not re.search('[А-Яа-яЁё]', text) or line in ignore: continue
            before = s[:m.start()].rstrip()
            if re.search(r'od_plural\([^;]*$', before[-400:]): continue
            if not re.search(r'(?<![A-Za-z0-9])N?_\($', before): print(f'{f.relative_to(R)}:{line}: not wrapped: "{text[:60]}"'); bad += 1
            if text.replace('\\"', '"') not in tr and text not in tr: print(f'{f.relative_to(R)}:{line}: no English: "{text[:60]}"'); bad += 1
            used.add(text)
print('OK' if not bad else f'{bad} problems'); sys.exit(bool(bad))
