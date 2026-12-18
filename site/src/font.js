const KEY = 'docs-font';
const TARGETS = '.px, .chip-f, .dl h3, .facts b, .show-pick button, .doc-full summary';
const STEP = 340;
const SPREAD = 520;

let running = null;

function visible(el) {
  if (!el.isConnected || el.closest('.font-pick')) return false;
  const r = el.getBoundingClientRect();
  return r.width > 0 && r.height > 0 && r.bottom > 0 && r.top < innerHeight && r.right > 0 && r.left < innerWidth;
}

function look(el) {
  const s = getComputedStyle(el);
  return { family: s.fontFamily, weight: s.fontWeight, spacing: s.letterSpacing, smooth: s.webkitFontSmoothing || '' };
}

function split(el, old) {
  const saved = [...el.childNodes].map((n) => n.cloneNode(true));
  const chars = [];
  const walk = (node) => {
    for (const child of [...node.childNodes]) {
      if (child.nodeType === Node.ELEMENT_NODE) { walk(child); continue; }
      if (child.nodeType !== Node.TEXT_NODE || !child.data.trim()) continue;
      const frag = document.createDocumentFragment();
      for (const part of child.data.split(/(\s+)/)) {
        if (!part) continue;
        if (/^\s+$/.test(part)) { frag.append(part); continue; }
        const word = document.createElement('span');
        word.className = 'fx-w';
        for (const ch of part) {
          const c = document.createElement('span');
          c.className = 'fx-c';
          c.textContent = ch;
          c.style.fontFamily = old.family;
          c.style.fontWeight = old.weight;
          c.style.letterSpacing = old.spacing;
          if (old.smooth) c.style.webkitFontSmoothing = old.smooth;
          word.append(c);
          chars.push(c);
        }
        frag.append(word);
      }
      child.replaceWith(frag);
    }
  };
  walk(el);
  return { el, saved, chars };
}

function finish() {
  if (!running) return;
  const { parts, timers, anims } = running;
  running = null;
  for (const t of timers) clearTimeout(t);
  for (const a of anims) a.cancel();
  for (const p of parts) if (p.el.isConnected) p.el.replaceChildren(...p.saved);
}

function apply(root, pixel) {
  if (pixel) root.dataset.font = 'pixel'; else delete root.dataset.font;
  try { pixel ? localStorage.setItem(KEY, 'pixel') : localStorage.removeItem(KEY); } catch {}
}

async function change(root, pixel) {
  finish();
  if (pixel) { try { await document.fonts.load('16px "Docs Pixel"'); } catch {} }
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches || root.dataset.lvMotion === 'off';
  const seen = still ? [] : [...document.querySelectorAll(TARGETS)].filter(visible).filter((el) => !el.parentElement.closest(TARGETS));
  const before = seen.map(look);
  apply(root, pixel);
  if (!seen.length) return;
  const parts = [];
  seen.forEach((el, i) => { if (look(el).family !== before[i].family) parts.push(split(el, before[i])); });
  if (!parts.length) return;
  const timers = [], anims = [];
  running = { parts, timers, anims };
  let last = 0;
  for (const p of parts) {
    for (const c of p.chars) {
      const r = c.getBoundingClientRect();
      const delay = Math.round(Math.min(1, Math.max(0, r.left / innerWidth)) * SPREAD + Math.min(1, Math.max(0, r.top / innerHeight)) * 90);
      last = Math.max(last, delay);
      timers.push(setTimeout(() => {
        const ch = c.textContent, w0 = c.getBoundingClientRect().width;
        const ghost = document.createElement('span');
        ghost.className = 'fx-g';
        ghost.textContent = ch;
        ghost.style.cssText = c.style.cssText;
        c.style.fontFamily = ''; c.style.fontWeight = ''; c.style.letterSpacing = ''; c.style.webkitFontSmoothing = '';
        const glyph = document.createElement('span');
        glyph.textContent = ch;
        c.replaceChildren(glyph);
        const w1 = c.getBoundingClientRect().width;
        ghost.style.width = w0 + 'px';
        ghost.style.marginLeft = -w0 / 2 + 'px';
        c.append(ghost);
        const ease = 'cubic-bezier(.3, 0, .2, 1)';
        anims.push(
          c.animate([{ width: w0 + 'px' }, { width: w1 + 'px' }], { duration: STEP, easing: ease }),
          glyph.animate([{ opacity: 0, transform: 'translateY(.28em)' }, { opacity: 1, transform: 'none' }], { duration: STEP, easing: ease }),
          ghost.animate([{ opacity: 1, transform: 'none' }, { opacity: 0, transform: 'translateY(-.28em)' }], { duration: STEP * .8, easing: ease, fill: 'forwards' }),
        );
      }, delay));
    }
  }
  const mine = running;
  timers.push(setTimeout(() => { if (running === mine) finish(); }, last + STEP + 40));
}

const REGULAR = [[10, 3], [14, 3], [15.17, 6], [15.17, 6], [21, 21], [17.1, 21], [15.15, 16], [8.85, 16], [6.9, 21], [3, 21], [8.833, 6], [8.833, 6], [12, 6.9], [12, 6.9], [14.25, 12.8], [9.75, 12.8]];
const PIXEL = [[8.5, 3], [15.5, 3], [15.5, 6], [19, 6], [19, 21], [15.5, 21], [15.5, 15], [8.5, 15], [8.5, 21], [5, 21], [5, 6], [8.5, 6], [8.5, 6], [15.5, 6], [15.5, 12], [8.5, 12]];
const MORPH = 480;

function bezier(x1, y1, x2, y2) {
  const at = (a, b, t) => 3 * a * t * (1 - t) ** 2 + 3 * b * t * t * (1 - t) + t ** 3;
  return (x) => {
    let lo = 0, hi = 1, t = x;
    for (let i = 0; i < 24; i++) { t = (lo + hi) / 2; if (at(x1, x2, t) < x) lo = t; else hi = t; }
    return at(y1, y2, t);
  };
}
const SHAPE = bezier(.22, .85, .25, 1);
const SQUASH = [[0, 1, 1], [.15, .96, 1.025], [.78, 1.035, .985], [1, 1, 1]];
const SQ_EASE = [bezier(.25, .65, .4, 1), bezier(.2, .7, .3, 1), bezier(.25, .65, .4, 1)];

const draw = (pts) => {
  const f = (p) => `${+p[0].toFixed(3)} ${+p[1].toFixed(3)}`;
  return `M ${pts.slice(0, 12).map(f).join(' L ')} Z M ${pts.slice(12).map(f).join(' L ')} Z`;
};
const mix = (a, b, k) => a.map((p, i) => [p[0] + (b[i][0] - p[0]) * k, p[1] + (b[i][1] - p[1]) * k]);

function squash(t) {
  for (let i = 0; i < 3; i++) {
    const [t0, x0, y0] = SQUASH[i], [t1, x1, y1] = SQUASH[i + 1];
    if (t <= t1) { const k = SQ_EASE[i]((t - t0) / (t1 - t0)); return [x0 + (x1 - x0) * k, y0 + (y1 - y0) * k]; }
  }
  return [1, 1];
}

function morph(path, pixel, frames) {
  const from = pixel ? REGULAR : PIXEL, to = pixel ? PIXEL : REGULAR;
  if (frames.id) cancelAnimationFrame(frames.id);
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches || document.documentElement.dataset.lvMotion === 'off';
  if (still) { path.setAttribute('d', draw(to)); path.removeAttribute('transform'); return; }
  const start = performance.now();
  const step = (now) => {
    const t = Math.min(1, (now - start) / MORPH);
    const k = t < .12 ? 0 : t > .82 ? 1 : SHAPE((t - .12) / .7);
    const [sx, sy] = squash(t);
    path.setAttribute('d', draw(mix(from, to, k)));
    path.setAttribute('transform', `translate(12 12) scale(${sx.toFixed(4)} ${sy.toFixed(4)}) translate(-12 -12)`);
    if (t < 1) frames.id = requestAnimationFrame(step); else { frames.id = 0; path.removeAttribute('transform'); }
  };
  frames.id = requestAnimationFrame(step);
}

export function mountFont() {
  const root = document.documentElement;
  const buttons = [...document.querySelectorAll('[data-font-pick]')];
  const frames = new Map();
  const show = () => { for (const b of buttons) b.setAttribute('aria-pressed', root.dataset.font === 'pixel' ? 'true' : 'false'); };
  for (const b of buttons) {
    const path = b.querySelector('path');
    frames.set(b, {});
    if (path && root.dataset.font === 'pixel') path.setAttribute('d', draw(PIXEL));
    b.addEventListener('click', async () => {
      const pixel = root.dataset.font !== 'pixel';
      if (path) morph(path, pixel, frames.get(b));
      await change(root, pixel);
      show();
    });
  }
  show();
}
