import { ICONS } from './icons.js';

export const STOP = Symbol('stop');
export const W = 1200, H = 750;

export const $ = (r, s) => r.querySelector(s);
export const $$ = (r, s) => [...r.querySelectorAll(s)];
export function h(html) { const t = document.createElement('template'); t.innerHTML = html.trim(); return t.content.firstElementChild; }
export const ic = (n, c = '') => `<svg class="i ${c}" aria-hidden="true"><use href="#di-${n}"/></svg>`;
export const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' })[c]);

let sprite = false;
export function ensureSprite() {
  if (sprite) return;
  sprite = true;
  const s = Object.entries(ICONS).map(([n, b]) => `<symbol id="di-${n}" viewBox="0 0 24 24">${b}</symbol>`).join('');
  const el = document.createElementNS('http://www.w3.org/2000/svg', 'svg');
  el.setAttribute('aria-hidden', 'true');
  el.setAttribute('style', 'position:absolute;width:0;height:0;overflow:hidden');
  el.innerHTML = s;
  document.body.prepend(el);
}

const CURSOR = `<div class="dw-cur" data-shape="arrow">
<svg class="s-arrow" width="24" height="24" viewBox="0 0 24 24"><path d="M3 2.2v17.2l4.3-4.1 2.9 6.6 3-1.3-2.9-6.5h6z" fill="#111" stroke="#fff" stroke-width="1.5" stroke-linejoin="round"/></svg>
<svg class="s-text" width="24" height="24" viewBox="0 0 24 24" style="left:-12px;top:-12px"><path d="M9 3.5h2.2a1 1 0 0 1 .8.5 1 1 0 0 1 .8-.5H15M9 20.5h2.2a1 1 0 0 0 .8-.5 1 1 0 0 0 .8.5H15M12 4v16" fill="none" stroke="#fff" stroke-width="3.6" stroke-linecap="round"/><path d="M9 3.5h2.2a1 1 0 0 1 .8.5 1 1 0 0 1 .8-.5H15M9 20.5h2.2a1 1 0 0 0 .8-.5 1 1 0 0 0 .8.5H15M12 4v16" fill="none" stroke="#111" stroke-width="1.5" stroke-linecap="round"/></svg>
<svg class="s-cross" width="24" height="24" viewBox="0 0 24 24" style="left:-12px;top:-12px"><path d="M12 3v18M3 12h18" stroke="#fff" stroke-width="4" stroke-linecap="round"/><path d="M12 3v18M3 12h18" stroke="#111" stroke-width="1.6" stroke-linecap="round"/></svg>
<svg class="s-pen" width="24" height="24" viewBox="0 0 24 24" style="left:-2px;top:-22px"><path d="M2 22l1.5-5.5L16.8 3.2a2.4 2.4 0 0 1 3.4 0l.6.6a2.4 2.4 0 0 1 0 3.4L7.5 20.5z" fill="#111" stroke="#fff" stroke-width="1.5" stroke-linejoin="round"/></svg>
</div>`;

export class Stage {
  constructor(win) {
    this.win = win;
    this.fx = h('<div class="dw-fx" aria-hidden="true"><div class="dw-keys"></div></div>');
    this.cur = h(CURSOR);
    this.fx.prepend(this.cur);
    win.append(this.fx);
    this.keys = $(this.fx, '.dw-keys');
    this.x = W * .62; this.y = H + 40;
    this.place(this.x, this.y);
  }
  pt(el, fx = .5, fy = .5, dx = 0, dy = 0) {
    if (Array.isArray(el)) return { x: el[0], y: el[1] };
    const r = el.getBoundingClientRect(), w = this.win.getBoundingClientRect(), k = w.width / W || 1;
    return { x: (r.left - w.left + r.width * fx) / k + dx, y: (r.top - w.top + r.height * fy) / k + dy };
  }
  fromClient(cx, cy) { const w = this.win.getBoundingClientRect(), k = w.width / W || 1; return [(cx - w.left) / k, (cy - w.top) / k]; }
  place(x, y, ms = 0) {
    this.x = x; this.y = y;
    const c = this.cur.style;
    c.transitionDuration = ms + 'ms';
    c.setProperty('--x', x + 'px'); c.setProperty('--y', y + 'px');
  }
  shape(s) { this.cur.dataset.shape = s; }
  ripple(x = this.x, y = this.y) {
    const r = document.createElement('i');
    r.className = 'dw-rip';
    r.style.setProperty('--x', x + 'px'); r.style.setProperty('--y', y + 'px');
    r.addEventListener('animationend', () => r.remove());
    this.fx.append(r);
  }
  keycap(label) {
    const k = document.createElement('kbd');
    k.className = 'dw-key';
    k.textContent = label;
    k.addEventListener('animationend', () => k.remove());
    this.keys.append(k);
  }
  hideCursor(on) { this.cur.classList.toggle('gone', on); }
  dispose() { this.fx.remove(); }
}

export class Run {
  constructor(ctl, stage, { fast = false, caption = () => {} } = {}) {
    this.ctl = ctl; this.st = stage; this.fast = fast; this.caption = caption;
    this.dead = false; this.timers = new Map();
  }
  check() { if (this.dead) throw STOP; }
  flush() { for (const [t, r] of this.timers) { clearTimeout(t); r(); } this.timers.clear(); }
  kill() { this.dead = true; for (const t of this.timers.keys()) clearTimeout(t); this.timers.clear(); }
  finish() { this.fast = true; this.flush(); }
  sleep(ms) { return new Promise((r) => { const t = setTimeout(() => { this.timers.delete(t); r(); }, ms); this.timers.set(t, r); }); }
  async gate() { this.check(); while (this.ctl.paused && !this.fast) { await this.ctl.resumed(); this.check(); } }
  async wait(ms) {
    let left = ms;
    while (left > 0 && !this.fast) {
      await this.gate();
      const t0 = performance.now();
      await this.sleep(Math.min(left, 200));
      this.check();
      left -= performance.now() - t0;
    }
    this.check();
  }
  say(text) { if (!this.dead) this.caption(text); }

  async move(to, { fx = .5, fy = .5, dx = 0, dy = 0, ms, shape } = {}) {
    await this.gate();
    if (this.fast) return;
    const p = this.st.pt(to, fx, fy, dx, dy);
    const d = Math.hypot(p.x - this.st.x, p.y - this.st.y);
    const t = ms ?? Math.round(Math.min(820, Math.max(380, 300 + d * .55)));
    if (shape) this.st.shape(shape);
    this.st.place(p.x, p.y, t);
    await this.wait(t + 40);
  }
  press(el) { if (el && el.classList) { el.classList.add('press'); this.sleep(170).then(() => el.classList.remove('press')); } }
  async click(el, o = {}) {
    await this.move(el, o);
    if (this.fast) return;
    this.st.ripple();
    this.press(o.pressEl ?? (Array.isArray(el) ? null : el));
    await this.wait(o.after ?? 260);
  }
  async dbl(el, o = {}) {
    await this.move(el, o);
    if (this.fast) return;
    this.st.ripple();
    await this.wait(110);
    this.st.ripple();
    await this.wait(o.after ?? 260);
  }
  async key(label, after = 380) {
    await this.gate();
    if (this.fast) return;
    this.st.keycap(label);
    await this.wait(after);
  }
  async type(el, text, { caret = true, min = 42, max = 105, onChar } = {}) {
    await this.gate();
    const node = document.createTextNode('');
    const c = caret ? h('<span class="dw-caret"></span>') : null;
    el.append(node);
    if (c) el.append(c);
    if (this.fast) { node.data = text; onChar?.(node.data); c?.remove(); return node; }
    let seed = text.length * 7;
    for (const ch of text) {
      node.data += ch;
      onChar?.(node.data);
      seed = (seed * 9301 + 49297) % 233280;
      await this.wait(ch === ' ' ? max : min + (seed / 233280) * (max - min));
    }
    c?.remove();
    return node;
  }
  async typeVal(set, text, from = '', { min = 45, max = 110 } = {}) {
    await this.gate();
    if (this.fast) { set(from + text); return; }
    let s = from, seed = 11;
    for (const ch of text) {
      s += ch; set(s);
      seed = (seed * 9301 + 49297) % 233280;
      await this.wait(ch === ' ' ? max : min + (seed / 233280) * (max - min));
    }
  }
  async trace(pts, ms, onT) {
    await this.gate();
    if (this.fast) { onT?.(1); return; }
    const t0 = performance.now();
    let paused = 0;
    await new Promise((done) => {
      const tick = (now) => {
        if (this.dead) return done();
        if (this.fast) { onT?.(1); return done(); }
        if (this.ctl.paused) { paused += 16; requestAnimationFrame(tick); return; }
        const t = Math.min(1, (now - t0 - paused) / ms);
        const f = t * (pts.length - 1), i = Math.min(pts.length - 2, Math.floor(f)), u = f - i;
        const a = pts[i], b = pts[i + 1];
        this.st.place(a[0] + (b[0] - a[0]) * u, a[1] + (b[1] - a[1]) * u, 0);
        onT?.(t);
        if (t < 1) requestAnimationFrame(tick); else done();
      };
      requestAnimationFrame(tick);
    });
    this.check();
  }
}

const BRAND = `<svg viewBox="70 104 372 304" aria-hidden="true"><g stroke="var(--g00)" stroke-width="26" paint-order="stroke">
<path d="M246 112h44a144 144 0 0 1 0 288h-44a40 40 0 0 1-40-40V152a40 40 0 0 1 40-40z" fill="#ea3b2f"/>
<path d="M214 112h44a144 144 0 0 1 0 288h-44a40 40 0 0 1-40-40V152a40 40 0 0 1 40-40z" fill="#f6b300"/>
<path d="M182 112h44a144 144 0 0 1 0 288h-44a40 40 0 0 1-40-40V152a40 40 0 0 1 40-40z" fill="#21a54a"/>
<path d="M150 112h44a144 144 0 0 1 0 288h-44a40 40 0 0 1-40-40V152a40 40 0 0 1 40-40z" fill="#1b7df0"/>
<path d="M118 112h44a144 144 0 0 1 0 288h-44a40 40 0 0 1-40-40V152a40 40 0 0 1 40-40z" fill="var(--gff)"/></g>
<g fill="var(--g00)"><rect x="118" y="188" width="112" height="24" rx="12"/><rect x="118" y="244" width="138" height="24" rx="12"/><rect x="118" y="300" width="78" height="24" rx="12"/></g></svg>`;

export const FACE = `<svg class="face" viewBox="0 0 24 24" shape-rendering="crispEdges" aria-hidden="true"><path fill="currentColor" d="M3 2h12v2H5v16h14V9h2v13H3zM15 2h2v2h-2zM17 4h2v2h-2zM19 6h2v3h-2zM8 12h2v2H8zM14 12h2v2h-2z"/><path fill="currentColor" opacity=".45" d="M15 4h2v2h2v3h-4z"/></svg>`;
export const LEAFY = `<svg viewBox="0 0 14 16" shape-rendering="crispEdges" aria-hidden="true"><path fill="#fff" d="M1 1h9v3h3v11H1z"/><path fill="#d9dadd" d="M11 3h1v1h-1z"/><path fill="#ff9aa8" d="M3 11h1v1H3zM10 11h1v1h-1z"/><path fill="#17181c" d="M1 0h9v1H1zM0 1h1v14H0zM1 15h12v1H1zM13 4h1v11h-1zM10 1h1v1h-1zM11 2h1v1h-1zM12 3h1v1h-1zM10 2h1v2h2v1h-3zM4 8h2v2H4zM8 8h2v2H8z"/></svg>`;

const TYPES = { docx: ['#2b78e4', '#5ea2ff'], xlsx: ['#1f9d55', '#4ccf86'], pptx: ['#e0642a', '#ff9a5c'], pdf: ['#e03a3a', '#ff7a6b'] };
function ftype(t) {
  const [a, b] = TYPES[t];
  return `<svg class="ft" viewBox="0 0 16 18" aria-hidden="true"><path d="M2.5 .5h7.5l4.5 4.5v11a1.5 1.5 0 0 1-1.5 1.5h-10.5a1.5 1.5 0 0 1-1.5-1.5v-14a1.5 1.5 0 0 1 1.5-1.5z" fill="var(--g0b)" stroke="var(--g55)"/><path d="M10 .5v4.5h4.5" fill="none" stroke="var(--g55)"/><rect x="3.5" y="8" width="6" height="7" rx="1" fill="${a}"/><rect x="3.5" y="8" width="6" height="3" rx="1" fill="${b}"/></svg>`;
}

export function headerbar({ type, name, page = '1 / 1', zoom = '100%', sidebar = false, extra = '' }) {
  const [p1, p2] = page.split(' / ');
  return `<header class="dw-hb">
<span class="dw-b dw-logo">${BRAND}</span>
<button class="dw-b" data-k="open" aria-label="Open">${ic('folder-open')}</button>
<button class="dw-b" aria-label="Back">${ic('arrow-left')}</button>
<button class="dw-b" aria-label="Forward">${ic('arrow-right')}</button>
<div class="dw-pill">${ftype(type)}<span><span class="dw-dir">~/Documents/ </span><span class="dw-name">${esc(name)}</span></span><span class="sp"></span><i class="dw-dot"></i><button class="dw-b" aria-label="Show in folder">${ic('folder')}</button></div>
${page ? `<div class="dw-pp"><button class="dw-b" aria-label="Previous">${ic('chevron-up')}</button><b data-k="pg">${p1}</b><span>/ ${p2}</span><button class="dw-b" aria-label="Next">${ic('chevron-down')}</button></div>` : ''}
${zoom ? `<button class="dw-b" aria-label="Zoom out">${ic('zoom-out')}</button><span class="dw-zoom">${zoom}</span><button class="dw-b" aria-label="Zoom in">${ic('zoom-in')}</button>` : ''}
${sidebar ? `<button class="dw-b" aria-label="Sidebar">${ic('layout-sidebar')}</button>` : ''}
<button class="dw-b" aria-label="Find">${ic('search')}</button>
<button class="dw-b" data-k="pencil" aria-label="Edit">${ic('pencil')}</button>
<button class="dw-save" data-k="save" disabled hidden>Save</button>
<button class="dw-b" aria-label="Full screen">${ic('maximize')}</button>
<button class="dw-b dw-face" data-k="leafy" aria-label="Assistant">${FACE}</button>
<button class="dw-b" data-k="menu" aria-label="Menu">${ic('dots-vertical')}</button>${extra}
</header>`;
}

export const B = (n, label, c = '', k = '') => `<button class="dw-b" ${k ? `data-k="${k}"` : ''} aria-label="${label}">${ic(n, c)}</button>`;
export const BL = (n, label, c = '', k = '') => `<button class="dw-b lab" ${k ? `data-k="${k}"` : ''}>${ic(n, c)}${label}</button>`;
export const SEP = '<i class="dw-sep"></i>';
export const COMBO = (t, w) => `<span class="dw-combo" style="width:${w}px">${t}${ic('chevron-down')}</span>`;
export const STEP = (v) => `<span class="dw-step"><button class="dw-b" aria-label="Smaller">${ic('minus')}</button><b>${v}</b><button class="dw-b" aria-label="Larger">${ic('plus')}</button></span>`;
export const TC = (n, label, bar, k = '') => `<button class="dw-b dw-tc" ${k ? `data-k="${k}"` : ''} style="--bar:${bar}" aria-label="${label}">${ic(n)}</button>`;

export function statusbar(left, right) { return `<footer class="dw-sb"><span data-k="sl">${left}</span><span data-k="sr">${right}</span></footer>`; }

export function editMode(win, on = true) {
  $(win, '[data-k=pencil]').classList.toggle('on', on);
  const eb = $(win, '.dw-eb'), save = $(win, '[data-k=save]');
  if (eb) eb.hidden = !on;
  $$(win, '[data-edit]').forEach((e) => { e.hidden = !on; });
  if (save) save.hidden = !on;
}
export function dirty(win, on = true) {
  win.classList.toggle('dirty', on);
  const s = $(win, '[data-k=save]');
  if (s) s.disabled = !on;
}
export function toast(win, text = 'Saved', run) {
  let t = $(win, '.dw-toast');
  if (!t) { t = h('<div class="dw-toast" role="status"></div>'); win.append(t); }
  t.textContent = text;
  void t.offsetWidth;
  t.classList.add('show');
  clearTimeout(t._t);
  if (!run || !run.fast) t._t = setTimeout(() => t.classList.remove('show'), 1800);
}
