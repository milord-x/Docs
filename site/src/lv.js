import { t, onLang } from './i18n.js';

const KEY = 'docs-lv';
const GROUPS = [
  { key: 'color', title: 'Colors', options: [['site', 'Site colors'], ['bw', 'Black on white'], ['wb', 'White on black'], ['yb', 'Yellow on black'], ['cream', 'Black on cream']] },
  { key: 'size', title: 'Text size', options: [['100', '100%'], ['150', '150%'], ['200', '200%']] },
  { key: 'space', title: 'Spacing', options: [['0', 'Standard'], ['1', 'Wider'], ['2', 'Widest']] },
  { key: 'motion', title: 'Motion', options: [['on', 'Allow'], ['off', 'Reduce']] },
];
const START = { size: '100', color: 'site', space: '0', motion: 'on' };
const OWN = new Set(['100%', '150%', '200%']);

function read() {
  const out = { ...START };
  try {
    const v = JSON.parse(localStorage.getItem(KEY) || '{}');
    for (const g of GROUPS) if (g.options.some(([k]) => k === v[g.key])) out[g.key] = v[g.key];
  } catch {}
  return out;
}

function apply(v) {
  const root = document.documentElement;
  for (const g of GROUPS) {
    const name = 'lv' + g.key[0].toUpperCase() + g.key.slice(1);
    if (v[g.key] === START[g.key]) delete root.dataset[name]; else root.dataset[name] = v[g.key];
  }
  const on = GROUPS.some((g) => v[g.key] !== START[g.key]);
  if (on) root.dataset.lv = 'on'; else delete root.dataset.lv;
  return on;
}

function save(v) {
  try {
    if (GROUPS.every((g) => v[g.key] === START[g.key])) localStorage.removeItem(KEY);
    else localStorage.setItem(KEY, JSON.stringify(v));
  } catch {}
}

const el = (tag, cls, text) => { const e = document.createElement(tag); if (cls) e.className = cls; if (text != null) e.textContent = text; return e; };

export function mountLv() {
  const bar = document.querySelector('.legal-bar');
  if (!bar) return;
  let v = read();
  apply(v);

  const button = el('button', 'lv-pick');
  button.type = 'button';
  button.setAttribute('aria-expanded', 'false');
  button.setAttribute('aria-controls', 'lv-panel');
  button.innerHTML = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M2 12s3.6-7 10-7 10 7 10 7-3.6 7-10 7S2 12 2 12Z"/><circle cx="12" cy="12" r="3"/></svg><span class="lv-dot" aria-hidden="true"></span>';
  const before = bar.querySelector('.font-pick') || bar.querySelector('.lang-pick');
  bar.insertBefore(button, before);

  const panel = el('section', 'lv-panel');
  panel.id = 'lv-panel';
  panel.hidden = true;
  panel.setAttribute('aria-labelledby', 'lv-title');
  const inner = el('div', 'lv-in');
  const head = el('div', 'lv-head');
  const title = el('h2', 'lv-title');
  title.id = 'lv-title';
  const note = el('p', 'lv-note');
  head.append(title, note);
  const grid = el('div', 'lv-grid');
  const texts = [[title, 'Low vision settings'], [note, 'Your choice is saved in this browser and applies to these pages.']];

  for (const g of GROUPS) {
    const set = el('fieldset', 'lv-set lv-' + g.key);
    const legend = el('legend');
    texts.push([legend, g.title]);
    set.append(legend);
    const row = el('div', 'lv-row');
    for (const [k, label] of g.options) {
      const opt = el('label', 'lv-opt');
      opt.dataset.v = k;
      const input = el('input');
      input.type = 'radio'; input.name = 'lv-' + g.key; input.value = k; input.checked = v[g.key] === k;
      input.addEventListener('change', () => {
        v = { ...v, [g.key]: k };
        save(v); show(apply(v));
      });
      const face = el('span', 'lv-face');
      if (g.key === 'color') face.append(el('span', 'lv-swatch', 'Aa'));
      const name = el('span', 'lv-name');
      if (OWN.has(label)) name.textContent = label; else texts.push([name, label]);
      face.append(name);
      opt.append(input, face);
      row.append(opt);
    }
    set.append(row);
    grid.append(set);
  }

  const actions = el('div', 'lv-actions');
  const reset = el('button', 'lv-btn'); reset.type = 'button';
  const close = el('button', 'lv-btn lv-btn-solid'); close.type = 'button';
  texts.push([reset, 'Reset'], [close, 'Close']);
  actions.append(reset, close);
  inner.append(head, grid, actions);
  panel.append(inner);
  bar.after(panel);

  const words = () => {
    for (const [node, en] of texts) node.textContent = t(en);
    const label = t('Low vision settings');
    button.setAttribute('aria-label', label);
    button.title = label;
  };
  const show = (on) => { button.classList.toggle('on', on); };
  const sync = () => { for (const i of panel.querySelectorAll('input')) i.checked = v[i.name.slice(3)] === i.value; };
  const open = (yes, focus = true) => {
    panel.hidden = !yes;
    button.setAttribute('aria-expanded', String(yes));
    if (yes && focus) (panel.querySelector('input:checked') || panel.querySelector('input')).focus();
    if (!yes && focus) button.focus();
  };

  button.addEventListener('click', () => open(panel.hidden));
  close.addEventListener('click', () => open(false));
  reset.addEventListener('click', () => { v = { ...START }; save(v); show(apply(v)); sync(); });
  panel.addEventListener('keydown', (e) => { if (e.key === 'Escape') { e.stopPropagation(); open(false); } });

  words();
  show(apply(v));
  onLang(words);
}
