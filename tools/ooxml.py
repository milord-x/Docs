import pathlib, re, threading, zipfile
from lxml import etree as E
MC = '{http://schemas.openxmlformats.org/markup-compatibility/2006}'
ROOTS = {'document': 'wml', 'styles:w': 'wml', 'hdr': 'wml', 'ftr': 'wml', 'footnotes': 'wml', 'endnotes': 'wml', 'comments:w': 'wml', 'numbering': 'wml', 'settings': 'wml', 'fonts': 'wml',
         'workbook': 'sml', 'worksheet': 'sml', 'sst': 'sml', 'styleSheet': 'sml', 'table': 'sml', 'comments:x': 'sml', 'presentation': 'pml', 'sld': 'pml', 'sldLayout': 'pml', 'sldMaster': 'pml', 'notes': 'pml', 'notesMaster': 'pml',
         'chartSpace': 'dml-chart', 'theme': 'dml-main', 'wsDr': 'dml-spreadsheetDrawing'}
local = threading.local()

def schema(d, name):
    c = local.__dict__.setdefault('c', {})
    if name not in c:
        try: c[name] = E.XMLSchema(E.parse(str(pathlib.Path(d)/f'{name}.xsd')))
        except Exception as e: c[name] = None; print('schema', name, e)
    return c[name]

def plain(root):
    skip = set()
    for e in root.iter():
        for p in (e.get(MC + 'Ignorable') or '').split() if isinstance(e.tag, str) else (): skip.add(e.nsmap.get(p))
    for a in list(root.iter(MC + 'AlternateContent')):
        f = a.find(MC + 'Fallback'); up = a.getparent(); i = up.index(a); kids = list(f) if f is not None else []
        up.remove(a)
        for k in reversed(kids): up.insert(i, k)
    for e in list(root.iter()):
        if not isinstance(e.tag, str): continue
        for k in list(e.attrib):
            if k.startswith(MC) or k[0] == '{' and k[1:].split('}')[0] in skip: del e.attrib[k]
        if E.QName(e).namespace in skip and e.getparent() is not None: e.getparent().remove(e)
    return root

def errors(d, f):
    out = {}
    with zipfile.ZipFile(f) as z:
        for n in z.namelist():
            if not n.endswith('.xml') or z.getinfo(n).file_size > 8_000_000: continue
            try: r = E.fromstring(z.read(n), E.XMLParser(resolve_entities=False, no_network=True))
            except Exception: continue
            q = E.QName(r); ns = q.namespace or ''; l = q.localname
            s = ROOTS.get(l) or ROOTS.get(l + (':w' if 'wordprocessing' in ns else ':x' if 'spreadsheet' in ns else ''))
            if not s or 'purl.oclc.org' in ns or not (x := schema(d, s)): continue
            try: r = E.fromstring(E.tostring(plain(r)))
            except E.XMLSyntaxError: continue
            if not x.validate(r):
                for e in x.error_log:
                    m = re.sub(r'\{[^}]*\}', '', e.message); m = re.sub(r"value '[^']*'", 'value', m)
                    out.setdefault((s, m[:230]), n)
    return out

def fresh(d, was, now):
    try: a, b = errors(d, was), errors(d, now)
    except (OSError, zipfile.BadZipFile): return []
    return [f'{n}: {m}' for (s, m), n in b.items() if (s, m) not in a]
