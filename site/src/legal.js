import { mountFont } from './font.js';
import { mountLv } from './lv.js';
import { i18nStart, onLang } from './i18n.js';

const $ = (s) => document.querySelector(s), $$ = (s) => [...document.querySelectorAll(s)];
const REPO = 'https://github.com/milord-x/Docs';
const links = () => { for (const a of $$('[data-repo-path]')) a.href = REPO + a.dataset.repoPath; };
links();

const toc = $('#toc'), parts = $$('.sheet-doc > section[id]').filter((s) => s.querySelector(':scope > h2'));
function contents() {
  toc.textContent = '';
  for (const s of parts) {
    const li = document.createElement('li'), a = document.createElement('a');
    a.href = '#' + s.id; a.textContent = s.querySelector(':scope > h2').textContent; a.dataset.for = s.id;
    li.append(a); toc.append(li);
  }
}
const LINE = 112;
let held = '', queued = false, release = 0;
function stops() {
  const max = Math.max(0, document.documentElement.scrollHeight - document.documentElement.clientHeight);
  const t = parts.map((s) => Math.max(0, s.getBoundingClientRect().top + scrollY - LINE));
  let k = t.findIndex((v) => v > max - 2);
  if (k === -1) return t;
  if (k > 0) k -= 1;
  while (k > 0 && (max - Math.min(t[k], max)) / (t.length - 1 - k) < 80) k -= 1;
  const from = Math.min(t[k], max), n = t.length - 1 - k;
  for (let i = k; i < t.length; i++) t[i] = n ? from + (max - from) * (i - k) / n : max;
  return t;
}
function current() {
  const t = stops();
  let on = parts[0]?.id;
  parts.forEach((s, i) => { if (scrollY >= t[i] - 2) on = s.id; });
  if (parts.length && scrollY >= document.documentElement.scrollHeight - document.documentElement.clientHeight - 2) on = parts.at(-1).id;
  return on;
}
function mark() {
  queued = false;
  const on = held || current();
  let shown = null;
  for (const a of toc.querySelectorAll('a')) {
    const yes = a.dataset.for === on;
    a.toggleAttribute('aria-current', yes);
    if (yes) shown = a;
  }
  const list = toc;
  if (shown && list.scrollHeight > list.clientHeight) {
    const r = shown.getBoundingClientRect(), box = list.getBoundingClientRect();
    if (r.top < box.top + 8 || r.bottom > box.bottom - 8) list.scrollTop += r.top - box.top - list.clientHeight / 2 + r.height / 2;
  }
}
const later = () => { if (!queued) { queued = true; requestAnimationFrame(mark); } };
const unhold = () => { clearTimeout(release); held = ''; later(); };
addEventListener('scroll', () => { if (held) { clearTimeout(release); release = setTimeout(unhold, 180); } later(); }, { passive: true });
addEventListener('resize', later, { passive: true });
function go(id, smooth) {
  const i = parts.findIndex((s) => s.id === id);
  if (i < 0) return false;
  const top = Math.round(stops()[i]);
  held = id; mark();
  clearTimeout(release);
  const still = !smooth || matchMedia('(prefers-reduced-motion: reduce)').matches || document.documentElement.dataset.lvMotion === 'off';
  if (Math.abs(scrollY - top) < 2) release = setTimeout(unhold, 180);
  scrollTo({ top, behavior: still ? 'instant' : 'smooth' });
  const h = parts[i].querySelector(':scope > h2');
  if (h) { h.tabIndex = -1; h.focus({ preventScroll: true }); }
  return true;
}
toc.addEventListener('click', (e) => {
  const a = e.target.closest('a[data-for]');
  if (!a || e.button || e.metaKey || e.ctrlKey || e.shiftKey || e.altKey) return;
  if (go(a.dataset.for, true)) { e.preventDefault(); history.replaceState(null, '', '#' + a.dataset.for); }
});
addEventListener('load', () => { const id = decodeURIComponent(location.hash.slice(1)); if (id && parts.some((s) => s.id === id)) go(id, false); });

const full = $('#full');
if (full) full.addEventListener('toggle', async () => {
  const pre = $('#license-text');
  if (!full.open || pre.textContent) return;
  const { default: text } = await import('../../LICENSE?raw');
  pre.textContent = text;
}, { once: false });

for (const b of $$('button.doc-print')) b.addEventListener('click', () => print());

onLang(() => { links(); contents(); mark(); });
mountFont();
mountLv();
i18nStart().catch((err) => console.warn('language', err)).finally(() => { if (!toc.children.length) contents(); mark(); });
