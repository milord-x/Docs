#!/usr/bin/env python3
import pathlib, re, zipfile, io
ACC = {'accent1': '1677FF', 'accent2': 'FF2D3F', 'accent3': '00C853', 'accent4': '8B3DFF', 'accent5': '00BFD1', 'accent6': 'FF9500', 'dk2': '0B2E66', 'hlink': '0A66FF', 'folHlink': '8B3DFF'}
def shade(h, sh, ti):
    c = [int(h[i:i + 2], 16) for i in (0, 2, 4)]
    if sh: c = [x * int(sh, 16) / 255 for x in c]
    if ti: c = [255 - (255 - x) * int(ti, 16) / 255 for x in c]
    return '%02X%02X%02X' % tuple(round(x) for x in c)
def theme(t):
    for k, v in ACC.items(): t = re.sub(rf'(<a:{k}>\s*<a:srgbClr val=")[0-9A-Fa-f]{{6}}', rf'\g<1>{v}', t)
    return t
def styles(t):
    def tag(m):
        s = m.group(0)
        for val, ref in (('w:val', 'w:theme'), ('w:color', 'w:theme'), ('w:fill', 'w:themeFill')):
            r = re.search(ref + r'(?:Color)?="(accent\d|text2)"', s)
            if not r or not re.search(val + r'="[0-9A-Fa-f]{6}"', s): continue
            g = lambda n: (re.search(ref + n + '="(..)"', s) or [0, None])[1]
            new = shade(ACC['dk2' if r[1] == 'text2' else r[1]], g('Shade'), g('Tint'))
            s = re.sub(val + '="[0-9A-Fa-f]{6}"', f'{val}="{new}"', s)
            if val == 'w:val': break
        return s
    return re.sub(r'<w:(?:color|shd|top|left|bottom|right|insideH|insideV|start|end)\b[^>]*>', tag, t)
for f in (pathlib.Path(__file__).resolve().parent.parent / 'data/templates').glob('blank*'):
    b = io.BytesIO()
    with zipfile.ZipFile(f) as z, zipfile.ZipFile(b, 'w', zipfile.ZIP_DEFLATED) as o:
        for i in z.infolist():
            d = z.read(i)
            if 'theme/theme' in i.filename: d = theme(d.decode()).encode()
            if i.filename == 'word/styles.xml': d = styles(d.decode()).encode()
            o.writestr(i, d)
    f.write_bytes(b.getvalue())
