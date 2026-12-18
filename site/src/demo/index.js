import './demo.css';
import { ensureSprite, Stage, Run, STOP, W, $, $$, h } from './engine.js';
import docx from './doc.js';
import xlsx from './sheet.js';
import pptx from './slides.js';
import pdf from './pdf.js';
import ai from './ai.js';

const IDLE = 20000, HOLD = 1400;
const REPLAY = '<svg viewBox="0 0 24 24" aria-hidden="true"><path d="M4 12a8 8 0 1 0 2.3-5.6M4 4v4.5h4.5"/></svg>';

class Player {
  constructor(root, demos, { still, label, next }) {
    this.root = root; this.demos = demos; this.still = still; this.next = next;
    this.paused = true; this.waiters = [];
    root.classList.add('dw-host');
    this.frame = h('<div class="dw-frame"></div>');
    this.cap = h(`<div class="dw-cap"><p aria-live="polite"></p><button type="button" aria-label="Replay the demo">${REPLAY}<span>Replay</span></button></div>`);
    this.capText = $(this.cap, 'p');
    root.replaceChildren(this.frame, this.cap);
    $(this.cap, 'button').addEventListener('click', () => this.show(this.id, true));
    $(this.cap, 'button').hidden = still;
    new ResizeObserver(() => this.fit()).observe(this.frame);
    this.seen = false; this.hidden = document.hidden;
    new IntersectionObserver((es) => { this.seen = es[es.length - 1].isIntersecting; this.sync(); }, { threshold: .2 }).observe(this.frame);
    document.addEventListener('visibilitychange', () => { this.hidden = document.hidden; this.sync(); });
    this.label = label;
  }
  sync() {
    const p = !this.seen || this.hidden;
    if (p === this.paused) return;
    this.paused = p;
    if (!p) this.wake();
  }
  wake() { const w = this.waiters; this.waiters = []; w.forEach((f) => f()); }
  resumed() { return new Promise((r) => this.waiters.push(r)); }
  fit() { if (this.d) this.d.el.style.setProperty('--k', this.frame.clientWidth / W); }

  caption(t) {
    const p = this.capText;
    if (p.textContent === t) return;
    if (this.still) { p.textContent = t; return; }
    p.classList.add('out');
    clearTimeout(this.capT);
    this.capT = setTimeout(() => { p.textContent = t; p.classList.remove('out'); }, 180);
  }

  stop() {
    this.run?.kill(); this.run = null;
    clearTimeout(this.idle); clearTimeout(this.holdT);
    this.undo?.(); this.undo = null;
    this.stage?.dispose();
    this.d?.el.remove();
  }

  show(id, play = !this.still) {
    this.stop();
    this.id = id;
    const d = this.d = this.demos[id]();
    const win = d.el;
    win.tabIndex = 0;
    win.setAttribute('role', 'img');
    win.setAttribute('aria-label', d.label);
    this.frame.append(win);
    this.fit();
    const stage = this.stage = new Stage(win);
    const run = this.run = new Run(this, stage, { fast: !play, caption: (t) => this.caption(t) });
    this.mode = play ? 'auto' : 'still';
    if (!play) stage.hideCursor(true);
    const take = (e) => {
      if (this.mode === 'live') return this.poke();
      if (e.type === 'keydown' && e.key !== 'Enter' && e.key !== ' ') return;
      if (e.type === 'keydown') e.preventDefault();
      this.takeover();
    };
    win.addEventListener('pointerdown', take, true);
    win.addEventListener('keydown', take, true);
    win.addEventListener('wheel', () => this.mode === 'live' && this.poke(), { passive: true });
    this.done = d.play(run);
    this.done.then(() => {
      if (run !== this.run || this.mode === 'live') return;
      if (this.mode === 'still') { this.caption(d.title); return; }
      this.holdT = setTimeout(() => this.next(this.id), HOLD);
    }, (e) => { if (e !== STOP) throw e; });
  }

  async takeover() {
    const run = this.run, d = this.d;
    if (!run || !d) return;
    this.mode = 'live';
    clearTimeout(this.holdT);
    run.finish(); this.wake();
    await this.done?.catch(() => {});
    if (this.d !== d) return;
    run.kill();
    this.stage.hideCursor(true);
    $$(d.el, '.dw-toast').forEach((t) => t.classList.remove('show'));
    d.el.classList.add('live');
    d.el.setAttribute('role', 'group');
    d.el.setAttribute('aria-roledescription', 'live demo');
    d.el.setAttribute('aria-label', `${d.title}. ${d.hint || ''}`);
    this.undo = d.live() || null;
    this.caption(d.hint || 'Your turn: try it.');
    this.poke();
  }
  poke() {
    clearTimeout(this.idle);
    if (!this.still) this.idle = setTimeout(() => this.show(this.id, true), IDLE);
  }
}

export function startDemos({ still = false } = {}) {
  if (startDemos.done) return;
  startDemos.done = true;
  ensureSprite();

  const root = document.getElementById('demo-root');
  if (root) {
    const demos = { docx, xlsx, pptx, pdf };
    const tabs = $$(document, '#demo .tabs [role=tab]');
    const order = tabs.map((t) => t.dataset.demo).filter((k) => demos[k]);
    let p;
    const select = (id, focus = false, play) => {
      for (const t of tabs) {
        const on = t.dataset.demo === id;
        t.setAttribute('aria-selected', on);
        t.tabIndex = on ? 0 : -1;
        if (on) { root.setAttribute('aria-labelledby', t.id); if (focus) t.focus(); }
      }
      p.show(id, play);
    };
    p = new Player(root, demos, { still, next: (id) => select(order[(order.indexOf(id) + 1) % order.length]) });
    tabs.forEach((t, i) => {
      t.addEventListener('click', () => select(t.dataset.demo));
      t.addEventListener('keydown', (e) => {
        const n = { ArrowRight: i + 1, ArrowLeft: i - 1, Home: 0, End: tabs.length - 1 }[e.key];
        if (n === undefined) return;
        e.preventDefault();
        select(tabs[(n + tabs.length) % tabs.length].dataset.demo, true);
      });
    });
    const first = tabs.find((t) => t.getAttribute('aria-selected') === 'true')?.dataset.demo || order[0];
    select(first);
  }

  const aiRoot = document.getElementById('ai-root');
  if (aiRoot) {
    const p = new Player(aiRoot, { ai }, { still, next: () => p.show('ai') });
    p.show('ai');
  }
}
