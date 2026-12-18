#!/usr/bin/env python3
import pathlib
OUT = pathlib.Path(__file__).resolve().parent.parent / 'data/brand'
X0, Y0, S, R, K, STEP, GAP = 78, 112, 84, 144, 40, 32, 13
COL = {'w': ('#ffffff', '#dcdfe5'), 'b': ('#55b0ff', '#1b7df0'), 'g': ('#62dd7e', '#21a54a'),
       'y': ('#ffdf52', '#f6b300'), 'r': ('#ff7d6e', '#ea3b2f')}
def d(x, c, gap=GAP):
    p = (f'M{x+K} {Y0}h{S-K}a{R} {R} 0 0 1 0 {2*R}h{K-S}a{K} {K} 0 0 1 {-K} {-K}v{2*K-2*R}a{K} {K} 0 0 1 {K} {-K}z')
    return f'<path d="{p}" fill="{c}" stroke="#000" stroke-width="{2*gap}" paint-order="stroke"/>'
grads = ''.join(f'<linearGradient id="{k}" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="{a}"/><stop offset="1" stop-color="{b}"/></linearGradient>' for k, (a, b) in COL.items())
lines = ''.join(f'<rect x="{X0+40}" y="{y}" width="{w}" height="24" rx="12"/>' for y, w in ((188, 112), (244, 138), (300, 78)))
mark = ''.join(d(X0 + STEP*i, f'url(#{k})') for i, k in ((4, 'r'), (3, 'y'), (2, 'g'), (1, 'b'), (0, 'w'))) + lines
bg = '<radialGradient id="bg" cx=".5" cy=".1" r="1"><stop offset="0" stop-color="#262629"/><stop offset=".5" stop-color="#0c0c0d"/><stop offset="1" stop-color="#000"/></radialGradient><linearGradient id="rim" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#fff" stop-opacity=".28"/><stop offset=".4" stop-color="#fff" stop-opacity=".06"/><stop offset="1" stop-color="#fff" stop-opacity=".1"/></linearGradient>'
head = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" width="512" height="512">'
(OUT/'io.github.milord_x.Docs.svg').write_text(f'{head}<defs>{grads}{bg}</defs><rect x="8" y="8" width="496" height="496" rx="116" fill="url(#bg)"/><rect x="10" y="10" width="492" height="492" rx="114" fill="none" stroke="url(#rim)" stroke-width="4"/><g transform="translate(256 256) scale(.9) translate(-256 -256)">{mark}</g></svg>\n')
def sym(x, extra=''): return f'<path d="M{x} 2.5h2.5a5.5 5.5 0 0 1 0 11H{x}z"/>'
(OUT/'io.github.milord_x.Docs-symbolic.svg').write_text('<svg xmlns="http://www.w3.org/2000/svg" width="16" height="16" viewBox="0 0 16 16"><path fill="#bebebe" fill-rule="evenodd" d="M2.5 2H6a6 6 0 0 1 0 12H2.5A1.5 1.5 0 0 1 1 12.500v-9A1.5 1.5 0 0 1 2.500 2zM3.500 5.500v1h4v-1zm0 2.500v1h5V8zm0 2.500v1h3v-1zM10.500 2.600a6.500 6.500 0 0 1 0 10.800 8 8 0 0 0 0-10.800zM13 3.600a6.200 6.200 0 0 1 0 8.800 9 9 0 0 0 0-8.800z"/></svg>\n')
