#!/usr/bin/env python3
import pathlib

OUT = pathlib.Path(__file__).resolve().parent.parent / 'data/filetypes'
PAGE = 'M11 4h19l10 10v28a2 2 0 0 1-2 2H11a2 2 0 0 1-2-2V6a2 2 0 0 1 2-2z'
FOLD = 'M30 4v8a2 2 0 0 0 2 2h8z'
W = 'fill="#fff"'

def lines(n=4, x=15, y=20, w=18, gap=5):
    return ''.join(f'<rect x="{x}" y="{y + i * gap}" width="{w - (6 if i == n - 1 else 0)}" height="2.4" rx="1.2" {W}/>' for i in range(n))

SIGNS = {
    'document': lines(),
    'spreadsheet': f'<path d="M15 19h18v18H15z" fill="none" stroke="#fff" stroke-width="2.2" stroke-linejoin="round"/>'
                   f'<path d="M15 25h18M15 31h18M21 19v18" stroke="#fff" stroke-width="2.2"/>',
    'presentation': f'<rect x="14" y="20" width="20" height="13" rx="1.5" fill="none" stroke="#fff" stroke-width="2.2"/>'
                    f'<path d="M24 33v4M20 38h8" stroke="#fff" stroke-width="2.2" stroke-linecap="round"/>'
                    f'<rect x="18" y="27" width="2.6" height="3.5" {W}/><rect x="22.7" y="24.5" width="2.6" height="6" {W}/><rect x="27.4" y="26" width="2.6" height="4.5" {W}/>',
    'pdf': '<path d="M13.5 35V23h3.6a3.3 3.3 0 0 1 0 6.6h-3.6M21.5 35V23h2.6a5 6 0 0 1 0 12zM30 35V23h5.5M30 29h4.5" '
           'fill="none" stroke="#fff" stroke-width="2.3" stroke-linecap="round" stroke-linejoin="round"/>',
    'text': lines(5, y=18, gap=4.4),
    'markdown': f'<path d="M14 33V22l5 5.5 5-5.5v11" fill="none" stroke="#fff" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>'
                f'<path d="M30 22v10m-3.5-3.5L30 32l3.5-3.5" fill="none" stroke="#fff" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>',
    'image': f'<circle cx="19.5" cy="22.5" r="2.6" {W}/><path d="M14 36l6-7 4 4.5 3.5-4L34 36z" {W}/>',
    'book': f'<path d="M24 22c-2.5-1.8-6-2.2-9-1.5v14c3-.7 6.5-.3 9 1.5 2.5-1.8 6-2.2 9-1.5v-14c-3-.7-6.5-.3-9 1.5zm0 0v14" fill="none" stroke="#fff" stroke-width="2.2" stroke-linejoin="round"/>',
    'comics': f'<path d="M15 20h18v10H25l-5 4v-4h-5z" fill="none" stroke="#fff" stroke-width="2.2" stroke-linejoin="round"/>',
    'mail': f'<rect x="14" y="22" width="20" height="14" rx="1.5" fill="none" stroke="#fff" stroke-width="2.2"/><path d="M14.5 23l9.5 7 9.5-7" fill="none" stroke="#fff" stroke-width="2.2" stroke-linejoin="round"/>',
    'web': f'<path d="M20 22l-5 6 5 6M28 22l5 6-5 6" fill="none" stroke="#fff" stroke-width="2.4" stroke-linecap="round" stroke-linejoin="round"/>',
    'generic': '',
}

KINDS = [
    ('#2f6fd8', 'document', ['x-office-document', 'application-vnd.openxmlformats-officedocument.wordprocessingml.document',
                             'application-msword', 'application-vnd.oasis.opendocument.text', 'application-rtf', 'text-rtf']),
    ('#1e8e4f', 'spreadsheet', ['x-office-spreadsheet', 'application-vnd.openxmlformats-officedocument.spreadsheetml.sheet',
                                'application-vnd.ms-excel', 'application-vnd.oasis.opendocument.spreadsheet', 'text-csv']),
    ('#e0622a', 'presentation', ['x-office-presentation', 'application-vnd.openxmlformats-officedocument.presentationml.presentation',
                                 'application-vnd.ms-powerpoint', 'application-vnd.oasis.opendocument.presentation']),
    ('#d93a3a', 'pdf', ['application-pdf', 'application-x-pdf']),
    ('#6b7280', 'text', ['text-x-generic', 'text-plain']),
    ('#7c4ddb', 'markdown', ['text-markdown', 'text-x-markdown']),
    ('#0f9b9b', 'image', ['image-x-generic', 'image-vnd.djvu', 'image-vnd.djvu+multipage']),
    ('#9a6a3a', 'book', ['application-epub+zip', 'application-x-fictionbook+xml', 'application-x-mobipocket-ebook', 'x-office-book']),
    ('#d9a21b', 'comics', ['application-x-cbr', 'application-vnd.comicbook+zip', 'application-vnd.comicbook-rar']),
    ('#3b82c4', 'mail', ['message-rfc822', 'application-x-ipynb+json']),
    ('#e2802b', 'web', ['text-html', 'application-xhtml+xml']),
    ('#8a8f98', 'generic', ['application-x-generic', 'unknown']),
]

def svg(colour, sign):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="48" height="48" viewBox="0 0 48 48">'
            f'<path d="{PAGE}" fill="{colour}"/><path d="{FOLD}" fill="#000" fill-opacity=".22"/>{SIGNS[sign]}</svg>\n')

if __name__ == '__main__':
    d = OUT
    d.mkdir(parents=True, exist_ok=True)
    for f in d.glob('*.svg'): f.unlink()
    for colour, sign, names in KINDS:
        for n in names: (d / f'{n}.svg').write_text(svg(colour, sign))
    print(sum(len(k[2]) for k in KINDS), 'icons in', d)
