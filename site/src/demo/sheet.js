import { $, $$, h, ic, esc, headerbar, statusbar, editMode, dirty, toast, B, SEP, COMBO, STEP, TC } from './engine.js';

const RH = 42, CH = 24, ROW = 25;
const COLW = [108, 92, 92, 92, 92, 64, 80, 80, 80, 80, 80, 80, 80, 80];
const COLX = COLW.reduce((a, w) => (a.push(a[a.length - 1] + w), a), [RH]);
const NCOL = COLW.length, NROW = 25;
const L = (c) => String.fromCharCode(65 + c);
const parse = (ref) => { const m = /^([A-Z])(\d+)$/.exec(ref); return m ? [m[1].charCodeAt(0) - 65, +m[2]] : null; };

const START = {
  A1: 'Month', B1: 'Bread', C1: 'Pastry', D1: 'Café', E1: 'Total',
  A2: 'January', B2: '24100', C2: '11800', D2: '9200',
  A3: 'February', B3: '23500', C3: '12400', D3: '9900',
  A4: 'March', B4: '27800', C4: '13900', D4: '11600',
  A5: 'April', B5: '29300', C5: '14600', D5: '12800',
  A6: 'May', B6: '31200', C6: '15900', D6: '14700',
  A7: 'June', B7: '32900', C7: '16400', D7: '16900',
  A8: 'Total', B8: '=SUM(B2:B7)', C8: '=SUM(C2:C7)', D8: '=SUM(D2:D7)', E8: '=SUM(E2:E7)',
};
for (let r = 2; r <= 7; r++) START['E' + r] = `=SUM(B${r}:D${r})`;

function evaluate(src, get) {
  const toks = src.toUpperCase().match(/\d+(?:\.\d+)?|[A-Z]+\d+(?::[A-Z]+\d+)?|[A-Z]+(?=\()|[-+*/(),:]/g) || [];
  let i = 0;
  const peek = () => toks[i], eat = (t) => { if (toks[i] !== t) throw 0; i++; };
  const range = (t) => {
    const [a, b = a] = t.split(':').map(parse);
    if (!a || !b) throw 0;
    const out = [];
    for (let c = Math.min(a[0], b[0]); c <= Math.max(a[0], b[0]); c++)
      for (let r = Math.min(a[1], b[1]); r <= Math.max(a[1], b[1]); r++) out.push(get(L(c) + r));
    return out;
  };
  const FN = {
    SUM: (v) => v.reduce((a, b) => a + b, 0), AVERAGE: (v) => v.reduce((a, b) => a + b, 0) / (v.length || 1),
    MIN: (v) => Math.min(...v), MAX: (v) => Math.max(...v), COUNT: (v) => v.length,
  };
  const factor = () => {
    const t = toks[i++];
    if (t === undefined) throw 0;
    if (t === '-') return -factor();
    if (t === '+') return factor();
    if (t === '(') { const v = expr(); eat(')'); return v; }
    if (/^\d/.test(t)) return +t;
    if (FN[t]) {
      eat('(');
      const vals = [];
      while (peek() !== ')') {
        const n = toks[i];
        if (/^[A-Z]+\d+(:|$)/.test(n) && (toks[i + 1] === ',' || toks[i + 1] === ')')) { i++; vals.push(...range(n).filter((x) => typeof x === 'number')); }
        else vals.push(expr());
        if (peek() === ',') i++;
        else if (peek() !== ')') throw 0;
      }
      eat(')');
      return FN[t](vals);
    }
    if (/^[A-Z]+\d+$/.test(t)) { const v = get(t); return typeof v === 'number' ? v : 0; }
    throw 0;
  };
  const term = () => { let v = factor(); while (peek() === '*' || peek() === '/') v = toks[i++] === '*' ? v * factor() : v / factor(); return v; };
  const expr = () => { let v = term(); while (peek() === '+' || peek() === '-') v = toks[i++] === '+' ? v + term() : v - term(); return v; };
  const v = expr();
  if (i < toks.length || !Number.isFinite(v)) throw 0;
  return v;
}

const fmt = (v) => typeof v === 'number' ? (Number.isInteger(v) ? v.toLocaleString('en-US') : v.toLocaleString('en-US', { maximumFractionDigits: 2 })) : v;

export default function xlsx() {
  const win = h(`<div class="dw">
${headerbar({ type: 'xlsx', name: 'Sales 2026.xlsx', page: '', zoom: '110%' })}
<div class="dw-eb" hidden>
${B('arrow-back-up', 'Undo')}${B('arrow-forward-up', 'Redo')}${SEP}
${COMBO('Number', 128)}${STEP(11)}${SEP}
${B('bold', 'Bold', '', 'b')}${B('italic', 'Italic', '', 'i')}${B('strikethrough', 'Strikethrough')}
${TC('text-color', 'Text colour', 'var(--gff)')}${TC('paint', 'Fill', 'var(--g55)')}${SEP}
${B('align-left', 'Left')}${B('align-center', 'Centre')}${B('align-right', 'Right')}${B('text-wrap', 'Wrap')}${B('layout-align-middle', 'Middle')}${B('border-all', 'Borders')}${SEP}
${B('row-insert-bottom', 'Insert row', 'c-green')}${B('column-insert-right', 'Insert column', 'c-green')}${B('row-remove', 'Delete row', 'c-red')}${B('column-remove', 'Delete column', 'c-red')}${SEP}
${B('sort-ascending', 'Sort A to Z', 'c-yellow')}${B('sort-descending', 'Sort Z to A', 'c-yellow')}${B('filter', 'Filter', 'c-blue')}${SEP}
${B('chart-bar', 'Chart', 'c-green')}
</div>
<div class="dw-fb" data-edit hidden><span class="dw-nb" data-k="nb">A1</span><span class="dw-fx-ic">fx</span><span class="dw-fin" data-k="fin"></span></div>
<div class="dw-body"><div class="dw-grid" data-k="grid"></div>
<div class="dw-tabs">${B('layout-grid', 'Sheets')}<span data-edit hidden>${B('plus', 'New sheet')}</span><span class="tab">Sales</span></div></div>
${statusbar('Excel spreadsheet · 6.8 KB · Dec 18, 2026, 15:48', '<span data-k="where">Sales · A1</span>')}
</div>`);
  const grid = $(win, '[data-k=grid]'), fin = $(win, '[data-k=fin]'), nb = $(win, '[data-k=nb]');
  const raw = { ...START }, val = {}, els = {};

  const width = COLX[NCOL], height = CH + NROW * ROW;
  grid.style.width = width + 'px'; grid.style.height = height + 'px';
  let lines = `<svg class="lines" width="${width}" height="${height}">`;
  for (let c = 0; c <= NCOL; c++) lines += `<path d="M${COLX[c] - .5} 0v${height}" stroke="${c ? '#e1e3e6' : 'var(--g26)'}"/>`;
  for (let r = 0; r <= NROW; r++) lines += `<path d="M0 ${CH + r * ROW - .5}h${width}" stroke="${r ? '#e1e3e6' : 'var(--g26)'}"/>`;
  lines += `<rect width="${RH - 1}" height="${height}" fill="var(--g0d)"/><rect width="${width}" height="${CH - 1}" fill="var(--g0d)"/>`;
  for (let c = 0; c <= NCOL; c++) lines += `<path d="M${COLX[c] - .5} 0v${CH}" stroke="var(--g26)"/>`;
  for (let r = 0; r <= NROW; r++) lines += `<path d="M0 ${CH + r * ROW - .5}h${RH}" stroke="var(--g26)"/>`;
  grid.innerHTML = lines + '</svg>';
  const hc = [], hr = [];
  for (let c = 0; c < NCOL; c++) { const e = h(`<div class="hd hc" style="left:${COLX[c]}px;top:0;width:${COLW[c] - 1}px;height:${CH - 1}px">${L(c)}</div>`); hc.push(e); grid.append(e); }
  for (let r = 1; r <= NROW; r++) { const e = h(`<div class="hd hr" style="left:0;top:${CH + (r - 1) * ROW}px;width:${RH - 1}px;height:${ROW - 1}px">${r}</div>`); hr.push(e); grid.append(e); }
  grid.append(h('<div class="hd" style="left:0;top:0;width:41px;height:23px"></div>'));
  const box = h('<div class="dw-cell-sel"></div>');
  const rng = h('<div class="dw-rng" hidden></div>');
  const hint = h(`<div class="dw-hint"><div>SUM<small>SUM(number1, [number2], ...)</small><small>Adds numbers.</small></div><div>SUMIF</div><div>SUMIFS</div><div>SUMPRODUCT</div><div>SUMSQ</div></div>`);
  grid.append(rng, box, hint);

  const rect = (ref) => { const [c, r] = parse(ref); return { x: COLX[c], y: CH + (r - 1) * ROW, w: COLW[c], hgt: ROW }; };
  function cell(ref) {
    if (els[ref]) return els[ref];
    const { x, y, w } = rect(ref);
    const e = h(`<div class="c" style="left:${x}px;top:${y}px;min-width:${w - 1}px;height:${ROW - 1}px"></div>`);
    const r = parse(ref)[1];
    if (r === 1 && ref <= 'E1') e.classList.add('hdr');
    if (r === 8 && ref <= 'E8') e.classList.add('b');
    grid.insertBefore(e, rng);
    return (els[ref] = e);
  }
  function get(ref, seen = new Set()) {
    if (seen.has(ref)) throw 0;
    const s = raw[ref];
    if (s === undefined || s === '') return '';
    if (s[0] !== '=') return /^-?\d+(\.\d+)?$/.test(s) ? +s : s;
    seen.add(ref);
    const v = evaluate(s.slice(1), (r) => get(r, seen));
    seen.delete(ref);
    return v;
  }
  function recalc(tick = false) {
    for (const ref of Object.keys(raw)) {
      let v;
      try { v = get(ref); } catch { v = '#ERROR'; }
      const e = cell(ref), shown = fmt(v);
      e.classList.toggle('n', typeof v === 'number');
      if (val[ref] !== shown) {
        if (tick && val[ref] !== undefined) { e.classList.remove('tick'); void e.offsetWidth; e.classList.add('tick'); }
        val[ref] = shown; e.textContent = shown;
      }
    }
    chart.update();
  }

  const chart = (() => {
    const X = 600, Y = 49, CW = 580, CHh = 400, px = 72, py = 70, pw = 400, ph = 278;
    const el = h(`<div class="dw-chart" style="left:${X}px;top:${Y}px;width:${CW}px;height:${CHh}px"><svg width="${CW}" height="${CHh}" viewBox="0 0 ${CW} ${CHh}" aria-hidden="true">
<text x="${CW / 2 - 40}" y="38" text-anchor="middle" font-size="23" font-weight="700">Sales by month, $</text><g class="ax"></g>
<g font-size="14">${['Bread', 'Pastry', 'Café'].map((n, i) => `<rect x="${px + pw + 22}" y="${py + 112 + i * 24}" width="11" height="11" fill="${['#4f81bd', '#c0504d', '#9bbb59'][i]}"/><text x="${px + pw + 40}" y="${py + 122 + i * 24}">${n}</text>`).join('')}</g>
<g font-size="13.5" text-anchor="middle">${['January', 'February', 'March', 'April', 'May', 'June'].map((m, i) => `<text x="${px + (i + .5) * pw / 6}" y="${py + ph + 22}">${m}</text>`).join('')}</g></svg></div>`);
    const ax = $(el, '.ax');
    const rects = [];
    for (let m = 0; m < 6; m++) for (let s = 0; s < 3; s++) {
      const gw = pw / 6, bw = 15, x0 = px + m * gw + (gw - bw * 3) / 2 + s * bw;
      const r = h(`<i class="br" style="left:${x0}px;top:${py}px;width:${bw - .5}px;height:${ph}px;background:${['#4f81bd', '#c0504d', '#9bbb59'][s]}"></i>`);
      el.append(r); rects.push([r, L(1 + s) + (m + 2)]);
    }
    let top = 0;
    function update() {
      const vs = rects.map(([, ref]) => { const v = Number(String(val[ref] ?? '').replace(/,/g, '')); return Number.isFinite(v) ? v : 0; });
      const mx = Math.max(5000, Math.ceil(Math.max(...vs) / 5000) * 5000);
      if (mx !== top) {
        top = mx;
        let s = '';
        for (let v = 0; v <= mx; v += 5000) {
          const y = py + ph - v / mx * ph;
          s += `<path d="M${px} ${y.toFixed(1)}h${pw}" stroke="${v ? '#d9d9d9' : '#888'}" shape-rendering="crispEdges"/><text x="${px - 6}" y="${(y + 4.5).toFixed(1)}" text-anchor="end" font-size="13.5">${v.toLocaleString('en-US')}</text>`;
        }
        ax.innerHTML = s;
      }
      rects.forEach(([r], i) => { r.style.transform = `scaleY(${Math.max(0, vs[i] / mx)})`; });
    }
    grid.append(el);
    return { update };
  })();

  let sel = 'A1', editing = null;
  function select(ref) {
    sel = ref;
    const { x, y, w } = rect(ref);
    Object.assign(box.style, { left: x - 1 + 'px', top: y - 1 + 'px', width: w + 1 + 'px', height: ROW + 1 + 'px' });
    const [c, r] = parse(ref);
    hc.forEach((e, i) => e.classList.toggle('on', i === c));
    hr.forEach((e, i) => e.classList.toggle('on', i === r - 1));
    nb.textContent = ref;
    fin.textContent = raw[ref] ?? '';
    $(win, '[data-k=where]').textContent = 'Sales · ' + ref;
    $(win, '[data-k=b]').classList.toggle('chk', cell(ref).classList.contains('b'));
  }
  function begin(text = '') {
    const e = cell(sel);
    editing = sel;
    e.classList.add('ed'); box.classList.add('ed');
    e.textContent = text;
    fin.textContent = text;
    return e;
  }
  function show(text) {
    cell(editing).innerHTML = esc(text) + '<span class="dw-caret"></span>'; fin.textContent = text;
    hint.classList.toggle('show', /^=[A-Z]+$/i.test(text) && 'SUM'.startsWith(text.slice(1).toUpperCase()));
    const m = /([A-Z]\d+):([A-Z]\d+)\)?$/i.exec(text);
    if (m) {
      const a = rect(m[1].toUpperCase()), b = rect(m[2].toUpperCase());
      Object.assign(rng.style, { left: Math.min(a.x, b.x) + 'px', top: Math.min(a.y, b.y) + 'px', width: Math.abs(b.x - a.x) + b.w + 'px', height: Math.abs(b.y - a.y) + ROW + 'px' });
      rng.hidden = false;
    } else rng.hidden = true;
  }
  function commit(text, move = 1) {
    const ref = editing;
    if (!ref) return;
    editing = null;
    cell(ref).classList.remove('ed'); box.classList.remove('ed');
    hint.classList.remove('show'); rng.hidden = true;
    if (text === '') delete raw[ref]; else raw[ref] = text;
    val[ref] = undefined;
    recalc(true);
    if (!raw[ref]) cell(ref).textContent = '';
    dirty(win);
    const [c, r] = parse(ref);
    select(L(c) + Math.min(NROW, r + move));
  }
  recalc(); select('A1');
  hint.style.left = rect('E10').x - 120 + 'px'; hint.style.top = rect('E11').y + 8 + 'px';

  async function play(r) {
    r.say('Click the pencil to edit');
    await r.wait(900);
    await r.click($(win, '[data-k=pencil]'));
    editMode(win);
    await r.wait(500);
    r.say('Click a cell');
    await r.click(cell('B3'), { fx: .55 });
    select('B3');
    await r.wait(600);
    r.say('Type a new number');
    begin('');
    await r.typeVal(show, '34500', '', { min: 120, max: 200 });
    await r.wait(300);
    await r.key('Enter', 120);
    commit('34500');
    r.say('The chart and the totals update');
    await r.move([820, 520]);
    await r.wait(2200);
    r.say('Type a formula');
    await r.click(cell('A10'));
    select('A10');
    begin('');
    await r.typeVal(show, 'Q2 total', '', { min: 70, max: 130 });
    await r.key('Enter', 120);
    commit('Q2 total', 0);
    await r.click(cell('E10'));
    select('E10');
    begin('');
    await r.typeVal(show, '=SUM', '', { min: 140, max: 200 });
    await r.wait(1300);
    await r.typeVal(show, '(E5:E7)', '=SUM', { min: 130, max: 190 });
    await r.wait(700);
    await r.key('Enter', 120);
    commit('=SUM(E5:E7)', 0);
    await r.wait(1200);
    r.say('Save with Ctrl+S');
    await r.key('Ctrl + S', 200);
    dirty(win, false);
    toast(win, 'Saved', r);
    await r.wait(2400);
  }

  function live() {
    editMode(win);
    const pick = (e) => {
      const g = grid.getBoundingClientRect(), k = g.width / grid.offsetWidth;
      const x = (e.clientX - g.left) / k, y = (e.clientY - g.top) / k;
      if (x < RH || y < CH) return null;
      let c = 0;
      while (c < NCOL - 1 && x >= COLX[c + 1]) c++;
      const rr = Math.floor((y - CH) / ROW) + 1;
      return rr >= 1 && rr <= NROW && x < COLX[NCOL] ? L(c) + rr : null;
    };
    let buf = '';
    const inp = h('<input aria-label="Cell" autocomplete="off" spellcheck="false" style="position:absolute;left:-9999px;top:0;opacity:0">');
    win.append(inp);
    const startEdit = (text) => { buf = text; begin(text); show(text); };
    grid.addEventListener('pointerdown', (e) => {
      const ref = pick(e);
      if (!ref || e.target.closest('.dw-chart')) return;
      if (editing) commit(buf, 0);
      select(ref);
      inp.value = ''; setTimeout(() => inp.focus({ preventScroll: true }));
    });
    grid.addEventListener('dblclick', (e) => { const ref = pick(e); if (ref) { select(ref); startEdit(raw[ref] ?? ''); inp.value = buf; inp.focus({ preventScroll: true }); } });
    inp.addEventListener('input', () => {
      if (!editing) startEdit('');
      buf = inp.value; show(buf);
    });
    inp.addEventListener('keydown', (e) => {
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') { e.preventDefault(); if (editing) commit(buf, 0); dirty(win, false); toast(win); return; }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'b') { e.preventDefault(); boldIt(); return; }
      const [c, r] = parse(sel);
      const go = { ArrowUp: [0, -1], ArrowDown: [0, 1], ArrowLeft: [-1, 0], ArrowRight: [1, 0], Enter: [0, 1], Tab: [1, 0] }[e.key];
      if (e.key === 'Escape' && editing) { editing = null; cell(sel).classList.remove('ed'); box.classList.remove('ed'); hint.classList.remove('show'); rng.hidden = true; val[sel] = undefined; recalc(); select(sel); inp.value = ''; return; }
      if (e.key === 'Delete' || (e.key === 'Backspace' && !editing)) { e.preventDefault(); begin(''); commit('', 0); return; }
      if (!go || (editing && (e.key === 'ArrowLeft' || e.key === 'ArrowRight'))) return;
      e.preventDefault();
      if (editing) commit(buf, 0);
      select(L(Math.max(0, Math.min(NCOL - 1, c + go[0]))) + Math.max(1, Math.min(NROW, r + go[1])));
      inp.value = '';
    });
    const boldIt = () => { const e = cell(sel); e.classList.toggle('b'); $(win, '[data-k=b]').classList.toggle('chk', e.classList.contains('b')); dirty(win); };
    $(win, '[data-k=b]').addEventListener('click', boldIt);
    inp.focus({ preventScroll: true });
  }
  return {
    el: win, play, live, title: 'Change a spreadsheet',
    hint: 'Your turn: click a cell and type a number or a formula like =SUM(B2:B7), then press Enter.',
    label: 'Docs editing a spreadsheet: a number is changed, the totals and the bar chart update, and a SUM formula is typed with its hint.',
  };
}
