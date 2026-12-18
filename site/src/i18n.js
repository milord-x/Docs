import { LANGS, TEXT, ATTRS, pathFor } from './i18n-core.js';
export { LANGS };
const files = import.meta.glob('./i18n/*.json', { import: 'default' });

let dict = {}, lang = 'en';
const items = [], attrs = [], watchers = [];
const strip = (el) => { const c = el.cloneNode(true); c.querySelectorAll(':scope > svg').forEach((s) => s.remove()); return c.innerHTML.trim(); };

export const t = (en) => dict[en] || en;
export const onLang = (f) => watchers.push(f);
export const currentLang = () => lang;
window.__strings = () => englishStrings();
export function englishStrings() { return [...new Set([...items.map((i) => i.en), ...attrs.map((a) => a.en)])]; }

function collect() {
  for (const el of document.querySelectorAll(TEXT)) items.push({ el, en: strip(el) });
  for (const el of document.querySelectorAll(`[${ATTRS.join('], [')}]`)) {
    if (el.closest('#demo-root, #ai-root')) continue;
    for (const a of ATTRS) if (el.hasAttribute(a)) attrs.push({ el, a, en: el.getAttribute(a) });
  }
  items.push({ title: true, en: document.title });
  const d = document.querySelector('meta[name="description"]');
  if (d) attrs.push({ el: d, a: 'content', en: d.getAttribute('content') });
}

function apply() {
  document.documentElement.lang = lang;
  for (const it of items) {
    const s = t(it.en);
    if (it.title) { document.title = s; continue; }
    if (strip(it.el) === s) continue;
    [...it.el.childNodes].forEach((n) => { if (n.nodeName.toLowerCase() !== 'svg') n.remove(); });
    it.el.insertAdjacentHTML('beforeend', s);
  }
  for (const it of attrs) it.el.setAttribute(it.a, t(it.en));
  for (const f of watchers) f(lang);
}

export async function setLang(l, save = true) {
  if (!LANGS.some(([c]) => c === l)) l = 'en';
  const load = files[`./i18n/${l}.json`];
  dict = l !== 'en' && load ? await load() : {};
  lang = l;
  if (save) try { localStorage.setItem('docs-lang', l); } catch {}
  apply();
}

function guess() {
  try { const s = localStorage.getItem('docs-lang'); if (s) return s; } catch {}
  for (const n of navigator.languages || [navigator.language || 'en']) {
    const c = n.toLowerCase().split('-')[0];
    if (LANGS.some(([x]) => x === c)) return c;
  }
  return 'en';
}

const built = document.documentElement.dataset.pre;
const PAGES = ['', 'faq', 'privacy', 'license'];
const page = () => { const p = location.pathname.replace(/^\/+(?:[a-z]{2}(?=\/|$))?\/*/, '').replace(/\.html$/, '').replace(/^index$/, ''); return PAGES.includes(p) ? p : ''; };

export function i18nStart() {
  const sel = document.querySelector('#lang');
  if (sel) {
    for (const [c, n] of LANGS) { const o = document.createElement('option'); o.value = c; o.textContent = n; o.lang = c; sel.append(o); }
    sel.addEventListener('change', () => {
      if (!built) return setLang(sel.value);
      try { localStorage.setItem('docs-lang', sel.value); } catch {}
      location.href = pathFor(sel.value, page()) + location.hash;
    });
    onLang((l) => { sel.value = l; });
  }
  if (built) {
    lang = built;
    const load = files[`./i18n/${built}.json`];
    return (built !== 'en' && load ? load() : Promise.resolve({})).then((d) => { dict = d; for (const f of watchers) f(lang); });
  }
  collect();
  const l = guess();
  return l === 'en' ? (apply(), Promise.resolve()) : setLang(l, false);
}
