import { $, $$, h, ic, headerbar, statusbar, editMode, dirty, toast, B, SEP, COMBO, STEP, TC } from './engine.js';

export const P1 = 'We opened on Harbor Street in March 2024 with two ovens and one rule: bread is baked before seven in the morning and sold out before four. In 2026 we sold 61 400 loaves, 18 % more than the year before, and the café corner now brings a third of the revenue.';
export const RISKS = 'Flour prices rose by 9 % in 2026. We have agreed a fixed price with Millbrook Farms until September 2027, and we keep a second supplier for rye.';
export const RISKS2 = 'Flour rose 9 % in 2026, but our price is fixed until September 2027.';

export function paper(cls = '') {
  const rows = [['', '2025', '2026', '2027 plan'], ['Revenue', '$412 000', '$486 500', '$590 000'], ['Costs', '$351 000', '$402 300', '$468 000'], ['Profit', '$61 000', '$84 200', '$122 000']];
  return `<div class="dw-paper ${cls}">
<p class="t">Harbor Street Bakery</p>
<p class="st">Business plan for 2027 · prepared by Lena Ortiz, owner</p>
<p class="h">1. Where we are</p>
<p data-k="p1">${P1}</p>
<p class="h">2. What we will do in 2027</p>
<ol data-k="ol"><li>Open a second counter at the Pier 9 market on weekends.</li><li>Start wholesale to three cafés in the old town.</li><li>Replace oven No. 2, which now needs a repair every month.</li><li>Hire two bakers for the early shift.</li></ol>
<p class="h" data-k="money">3. Money</p>
<table class="dw-tbl" data-k="tbl">${rows.map((r) => `<tr>${r.map((c) => `<td>${c}</td>`).join('')}</tr>`).join('')}</table>
<p class="gap">The new oven costs $38 000. With the wholesale orders it pays for itself in about fourteen months.</p>
<p class="h" data-k="risksh">4. Risks</p>
<p data-k="risks">${RISKS}</p>
</div>`;
}

const words = (el) => (el.textContent.match(/[\p{L}\p{N}$%][\p{L}\p{N}$%.,'’]*/gu) || []).length;

export default function docx() {
  const win = h(`<div class="dw">
${headerbar({ type: 'docx', name: 'Business plan.docx' })}
<div class="dw-eb" hidden>
${B('arrow-back-up', 'Undo')}${B('arrow-forward-up', 'Redo')}${SEP}
${COMBO('Normal text', 148)}${COMBO('Carlito', 124)}${STEP(11)}${SEP}
${B('bold', 'Bold', '', 'b')}${B('italic', 'Italic', '', 'i')}${B('underline', 'Underline', '', 'u')}
${TC('text-color', 'Text colour', 'var(--gff)')}${TC('highlight', 'Highlight', 'var(--g55)')}${SEP}
${B('link', 'Link', 'c-blue')}${B('photo-plus', 'Picture', 'c-blue')}${B('table-plus', 'Table', 'c-green')}${B('page-break', 'Page break', 'c-red')}${SEP}
<button class="dw-b chk" aria-label="Align left">${ic('align-left')}</button>${B('align-center', 'Centre')}${B('align-right', 'Align right')}${B('align-justified', 'Justify')}${SEP}
${B('list', 'Bullets')}${B('list-numbers', 'Numbering')}<span class="gap"></span>${B('clear-formatting', 'Clear formatting', 'c-red')}
</div>
<div class="dw-body"><div class="dw-scroll">${paper()}</div><i class="dw-bar"></i></div>
${statusbar('Word document · 36.6 KB · Dec 18, 2026, 15:48', '1 page · 186 words')}
</div>`);
  const pg = $(win, '.dw-paper'), p1 = $(win, '[data-k=p1]'), bold = $(win, '[data-k=b]');
  const base = words(pg);
  const count = () => { $(win, '[data-k=sr]').textContent = `1 page · ${186 + words(pg) - base} words`; };

  async function play(r) {
    r.say('Click the pencil to edit');
    await r.wait(900);
    await r.click($(win, '[data-k=pencil]'), { shape: 'arrow' });
    editMode(win);
    await r.wait(500);
    r.say('Click into the text and type');
    const end = h('<span></span>');
    p1.append(end);
    await r.click(end, { fx: 1, fy: .55, dx: 3, shape: 'text' });
    const ins = h('<span></span>');
    p1.insertBefore(ins, end);
    await r.wait(250);
    await r.type(ins, ' Weekend sales grew fastest.', { min: 65, max: 150, onChar: () => { dirty(win); count(); } });
    ins.innerHTML = ' Weekend sales grew <span class="w" data-k="fast">fastest</span>.';
    const w = $(ins, '[data-k=fast]');
    await r.wait(600);
    r.say('Double-click a word to select it');
    await r.dbl(w, { fx: .45 });
    w.classList.add('sel');
    await r.wait(500);
    r.say('Make it bold');
    await r.click(bold, { shape: 'arrow' });
    w.style.fontWeight = '700';
    bold.classList.add('chk');
    await r.wait(1100);
    w.classList.remove('sel');
    bold.classList.remove('chk');
    r.say('Save with Ctrl+S');
    await r.move([820, 470], { shape: 'text' });
    await r.key('Ctrl + S', 200);
    dirty(win, false);
    $(win, '[data-k=sl]').textContent = 'Word document · 37.2 KB · Dec 18, 2026, 16:46';
    toast(win, 'Saved', r);
    await r.wait(2400);
  }

  function live() {
    editMode(win);
    $$(win, '.sel').forEach((e) => e.classList.remove('sel'));
    pg.contentEditable = 'true';
    pg.spellcheck = false;
    $(win, '.dw-scroll').style.transform = '';
    const cmds = { b: 'bold', i: 'italic', u: 'underline' };
    for (const [k, c] of Object.entries(cmds)) {
      const btn = $(win, `[data-k=${k}]`);
      btn.addEventListener('mousedown', (e) => e.preventDefault());
      btn.addEventListener('click', () => { pg.focus(); document.execCommand(c); dirty(win); sync(); });
    }
    const sync = () => {
      if (!pg.contains(document.getSelection()?.anchorNode)) return;
      for (const [k, c] of Object.entries(cmds)) $(win, `[data-k=${k}]`).classList.toggle('chk', document.queryCommandState(c));
    };
    document.addEventListener('selectionchange', sync);
    pg.addEventListener('input', () => { dirty(win); count(); });
    pg.addEventListener('keydown', (e) => {
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') { e.preventDefault(); dirty(win, false); toast(win); }
    });
    const sc = $(win, '.dw-scroll'), body = $(win, '.dw-body');
    let y = 0;
    body.addEventListener('wheel', (e) => {
      const max = Math.max(0, sc.offsetHeight + 28 - body.clientHeight);
      const ny = Math.min(max, Math.max(0, y + e.deltaY));
      if (ny === y) return;
      e.preventDefault(); y = ny; sc.style.transition = 'none'; sc.style.transform = `translateY(${-y}px)`;
    }, { passive: false });
    return () => document.removeEventListener('selectionchange', sync);
  }
  return { el: win, play, live, title: 'Edit a Word document', hint: 'Your turn: type in the page, select a word and press B, save with Ctrl+S.', label: 'Docs editing a Word document: the pencil turns on editing, a sentence is typed, a word is made bold, and Ctrl+S saves the file.' };
}
