import { pixels } from './pixel.js';
import { mountFont } from './font.js';
import { i18nStart, onLang } from './i18n.js';

const $ = (s) => document.querySelector(s);
const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
const darkQuery = matchMedia('(prefers-color-scheme: dark)');
const isLight = () => (document.documentElement.dataset.theme || (darkQuery.matches ? 'dark' : 'light')) === 'light';
const now = () => performance.now() / 1000;
const css = (n) => getComputedStyle(document.documentElement).getPropertyValue(n).trim();
const ease = (x) => 1 - Math.pow(1 - Math.min(1, Math.max(0, x)), 3);

const FOUR = ['10001', '10001', '10001', '11111', '00001', '00001', '00001'];
const SHEET = ['11110', '10011', '10001', '10001', '10001', '10001', '11111'];
const ASK = ['0110', '1001', '0001', '0010', '0100', '0000', '0100'];

function digits() {
  const box = $('#nf-art'), cv = $('#nf-digits'), ctx = cv.getContext('2d');
  const cols = 5 + 2 + 5 + 2 + 5;
  let C = 16, dpr = 1, W = 0, H = 0, blocks = [], sheet = [], ask = [], t0 = now(), mx = -1e4, my = -1e4;
  function layout() {
    const w = Math.min(box.clientWidth, 720);
    C = Math.max(8, Math.floor(w / cols / 4) * 4);
    dpr = Math.min(2, devicePixelRatio || 1);
    W = cols * C; H = 7 * C + C * 2;
    cv.width = W * dpr; cv.height = H * dpr; cv.style.width = W + 'px'; cv.style.height = H + 'px';
    blocks = []; sheet = []; ask = [];
    const add = (rows, ox, list) => rows.forEach((r, y) => [...r].forEach((b, x) => { if (b === '1') list.push({ x: ox + x, y, lift: 0 }); }));
    add(FOUR, 0, blocks); add(FOUR, 14, blocks); add(SHEET, 7, sheet); add(ASK, 0, ask);
    blocks.forEach((b) => { b.at = (b.x < 7 ? 0 : .35) + (6 - b.y) * .05 + (b.x % 5) * .02 + Math.random() * .05; });
  }
  function cell(x, y, c) {
    const X = x * C, Y = y * C + C * 2;
    ctx.fillStyle = c; ctx.fillRect(X, Y, C, C);
  }
  function draw() {
    const t = now() - t0, ink = css('--ink'), shade = css('--rule');
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, W, H);
    for (const b of blocks) {
      const f = still ? 1 : ease((t - b.at) / .45);
      if (f <= 0) continue;
      const fall = (1 - f) * -(H + 40);
      const d = Math.hypot((b.x + .5) * C - mx, (b.y + 2.5) * C - my), want = d < C * 2.5 ? (1 - d / (C * 2.5)) * C * .6 : 0;
      b.lift += (want - b.lift) * .25;
      const up = Math.round((fall - b.lift) / 4) * 4;
      ctx.fillStyle = shade; ctx.fillRect(b.x * C + 4, (b.y + 2) * C + 4, C, C);
      ctx.fillStyle = ink; ctx.fillRect(b.x * C, (b.y + 2) * C + up, C, C);
    }
    const shown = still ? 1 : ease((t - .9) / .5);
    if (shown > 0) {
      const bob = still ? 0 : Math.round(Math.sin(t * 1.4) * 1.5) * 4 - Math.round((1 - shown) * 6) * 4;
      const paper = isLight() ? '#fffdf8' : css('--bg-2');
      ctx.globalAlpha = shown;
      ctx.fillStyle = shade; ctx.fillRect(7 * C + 4, 2 * C + 4 + 8, 5 * C, 7 * C);
      ctx.fillStyle = paper; ctx.fillRect(8 * C, 3 * C + bob, 3 * C, 5 * C); ctx.fillRect(7 * C, 2 * C + bob, 4 * C, 2 * C);
      for (const c of sheet) { ctx.fillStyle = ink; ctx.fillRect(c.x * C, (c.y + 2) * C + bob, C, C); }
      const k = Math.floor(t * .8) % 4, tint = [css('--blue'), css('--green'), css('--yellow'), css('--red')][still ? 0 : k];
      const h = C / 2, ax = 8 * C + h, ay = 3 * C + h;
      for (const q of ask) { ctx.fillStyle = q.y === 6 ? css('--red') : tint; ctx.fillRect(ax + q.x * h, ay + q.y * h + bob, h, h); }
      ctx.globalAlpha = 1;
    }
  }
  layout();
  new ResizeObserver(() => { layout(); draw(); }).observe(box);
  addEventListener('pointermove', (e) => { const r = cv.getBoundingClientRect(); mx = e.clientX - r.left; my = e.clientY - r.top; });
  document.addEventListener('pointerleave', () => { mx = my = -1e4; });
  return draw;
}

function air() {
  const cv = $('#nf-air'), ctx = cv.getContext('2d');
  const P = 4, sheets = [];
  let W = 0, H = 0, dpr = 1;
  function size() {
    dpr = Math.min(2, devicePixelRatio || 1);
    W = cv.clientWidth; H = cv.clientHeight;
    cv.width = W * dpr; cv.height = H * dpr;
    const n = Math.round(Math.min(9, Math.max(4, W / 180)));
    while (sheets.length < n) sheets.push(spawn(true));
    sheets.length = n;
  }
  function spawn(anywhere) {
    return { x: Math.random() * W, y: anywhere ? Math.random() * H : -60 - Math.random() * 200, v: 14 + Math.random() * 16,
      sway: 18 + Math.random() * 30, ph: Math.random() * 6.3, f: .6 + Math.random() * .7, s: 1,
      tab: Math.floor(Math.random() * 5) };
  }
  function sheet(x, y, lean, scale, tab, light) {
    const p = P * scale, paper = light ? '#fffdf8' : '#3a3d46', edge = light ? 'rgba(23,24,28,.22)' : 'rgba(236,232,223,.14)';
    const line = light ? 'rgba(23,24,28,.18)' : 'rgba(236,232,223,.12)';
    const colors = [css('--blue'), css('--green'), css('--yellow'), css('--red'), null];
    for (let j = 0; j < 9; j++) {
      const off = Math.round(lean * (j - 4) / 4) * p;
      const X = Math.round(x / p) * p + off, Y = Math.round(y / p) * p + j * p;
      ctx.fillStyle = edge; ctx.fillRect(X - p, Y, 9 * p, p);
      ctx.fillStyle = paper; ctx.fillRect(X, Y, 7 * p, p);
      if (j === 0) { ctx.fillStyle = edge; ctx.fillRect(X, Y - p, 7 * p, p); }
      if (j === 8) { ctx.fillStyle = edge; ctx.fillRect(X, Y + p, 7 * p, p); }
      if (j % 2 === 0 && j > 1 && j < 8) { ctx.fillStyle = line; ctx.fillRect(X + p, Y, (j === 6 ? 3 : 5) * p, p); }
      if (j === 2 && colors[tab]) { ctx.fillStyle = colors[tab]; ctx.fillRect(X + p, Y, 3 * p, p); }
    }
  }
  let last = now();
  function draw() {
    const t = now(), dt = Math.min(.1, t - last), light = isLight();
    last = t;
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, W, H);
    ctx.globalAlpha = light ? .75 : .5;
    for (const s of sheets) {
      if (!still) s.y += s.v * dt * s.s;
      const turn = Math.sin(t * s.f + s.ph);
      const lean = turn > .45 ? 1 : turn < -.45 ? -1 : 0;
      const x = s.x + Math.sin(t * s.f * .7 + s.ph) * s.sway;
      sheet(x, s.y, lean, s.s, s.tab, light);
      if (s.y > H + 40) Object.assign(s, spawn(false), { x: Math.random() * W });
    }
    ctx.globalAlpha = 1;
  }
  size();
  new ResizeObserver(size).observe(cv);
  return draw;
}

async function leafy() {
  const e = await pixels();
  const cv = $('#nf-leafy'), ctx = cv.getContext('2d');
  const KIND = 19, fw = e.fig_w(KIND), fh = e.fig_h(KIND), C = 4, W = 140, H = fh + 2;
  cv.width = W; cv.height = H; cv.style.width = W * C + 'px'; cv.style.height = H * C + 'px';
  const me = document.createElement('canvas'); me.width = fw; me.height = fh;
  const mctx = me.getContext('2d'), img = mctx.createImageData(fw, fh);
  const LOOSE = [[2, 12, 1], [16, 10, 2], [30, 9, 1], [92, 11, 1], [106, 13, 3], [122, 10, 1]];
  let hover = -1, t0 = now();
  const host = $('.nf-ground');
  cv.addEventListener('pointerenter', () => { hover = now(); });
  cv.addEventListener('pointerleave', () => { hover = -1; });
  cv.addEventListener('click', () => { hover = now(); });
  return () => {
    const t = now(), light = isLight();
    const paper = light ? '#ffffff' : css('--ink-2'), edge = light ? css('--ink-3') : css('--bg'), shade = light ? '#e4e0d6' : css('--rule');
    ctx.clearRect(0, 0, W, H);
    for (const [x, w, n] of LOOSE) for (let i = 0; i < n; i++) {
      const y = H - 2 - (i + 1) * 2, dx = (i % 2) * 2;
      ctx.fillStyle = edge; ctx.fillRect(x + dx - 1, y, w + 2, 2);
      ctx.fillStyle = paper; ctx.fillRect(x + dx, y, w, 1);
      ctx.fillStyle = shade; ctx.fillRect(x + dx, y + 1, w, 1);
    }
    const p = e.fig_frame(KIND, t - t0, hover < 0 ? -1 : t - hover, light ? 1 : 0, -1, -1);
    img.data.set(new Uint8ClampedArray(e.memory.buffer, p, fw * fh * 4));
    mctx.putImageData(img, 0, 0);
    ctx.drawImage(me, Math.round((W - fw) / 2), H - fh - 1);
    host.dataset.ready = '1';
  };
}

const drawDigits = digits(), drawAir = air();
let drawLeafy = null;
leafy().then((d) => { drawLeafy = d; }).catch((err) => console.warn('leafy', err));
let last = 0;
function frame() {
  const t = now();
  drawDigits(); drawAir();
  if (drawLeafy && t - last > 1 / 10) { last = t; drawLeafy(); }
  if (!still) requestAnimationFrame(frame);
}
requestAnimationFrame(frame);
if (still) { setTimeout(() => { drawDigits(); drawAir(); drawLeafy?.(); }, 300); }
darkQuery.addEventListener?.('change', () => { drawDigits(); drawAir(); drawLeafy?.(); });
onLang(() => {});
mountFont();
i18nStart().catch((err) => console.warn('language', err));
