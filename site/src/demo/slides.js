import { $, $$, h, ic, headerbar, statusbar, editMode, dirty, toast, B, SEP, STEP, TC } from './engine.js';

const SLIDES = [
  ['s-dark', 'Pier 9: a second counter', ['Weekend market, 4 200 visitors a day', 'Opens 3 April 2027', 'Lena, Omar and <span data-k="two">two</span> new bakers']],
  ['s-light', 'Why Pier 9', ['Half of our weekend customers already come from the harbour side.', 'The market charges $640 a month, power included.', 'Same bread, baked on Harbor Street at 5 am, there by 7.']],
  ['s-light', 'First three months', ['April: bread and coffee only', 'May: pastry, cold brew', 'June: decide on a weekday opening']],
];
const slide = ([cls, t, ps]) => `<div class="dw-sl ${cls}"><div class="tt">${t}</div><div class="bd">${ps.map((p) => `<p>${p}</p>`).join('')}</div></div>`;

const BW = 1198, VIEW_H = 667, EDIT_H = 621;
const place = (edit) => {
  if (!edit) { const s = Math.min((BW - 120) / 960, (VIEW_H - 70) / 540); return [(BW - 960 * s) / 2, (VIEW_H - 540 * s) / 2, s]; }
  const s = Math.min((BW - 260) / 960, (EDIT_H - 135 - 56) / 540);
  return [(BW - 960 * s) / 2, (EDIT_H - 135 - 540 * s) / 2, s];
};
const tf = ([x, y, s]) => `translate(${x}px, ${y}px) scale(${s})`;

export default function pptx() {
  const win = h(`<div class="dw">
${headerbar({ type: 'pptx', name: 'Pier 9 launch.pptx', page: '1 / 3', zoom: '', sidebar: true })}
<div class="dw-eb" hidden>
${B('arrow-back-up', 'Undo')}${B('arrow-forward-up', 'Redo')}${SEP}
${B('square-plus', 'New slide', 'c-green')}${B('template', 'Layout', 'c-green')}${B('copy-plus', 'Duplicate', 'c-green')}${B('trash', 'Delete slide', 'c-red')}${SEP}
${B('text-plus', 'Text', 'c-blue')}${B('photo-plus', 'Picture', 'c-blue')}${B('movie', 'Video', 'c-blue')}${B('shape', 'Shape', 'c-yellow')}${B('sitemap', 'Diagram', 'c-yellow')}${SEP}
${STEP(24)}${SEP}
${B('bold', 'Bold', '', 'b')}${B('italic', 'Italic', '', 'i')}${B('underline', 'Underline', '', 'u')}${TC('text-color', 'Text colour', 'var(--gff)')}${SEP}
<button class="dw-b chk" aria-label="Align left">${ic('align-left')}</button>${B('align-center', 'Centre')}${B('align-right', 'Align right')}${B('line-height', 'Line spacing')}${SEP}
${TC('bucket-droplet', 'Fill', 'var(--g55)')}${B('line-dashed', 'Outline')}${B('stack-2', 'Order')}${SEP}
${B('background', 'Background')}${B('aspect-ratio', 'Slide size')}${B('keyframes', 'Transitions')}
</div>
<div class="dw-body">${slide(SLIDES[0])}
<div class="dw-notes" style="transform:translateY(100%)"><b>${ic('chevron-down')}Speaker notes</b><p>Click to add notes</p></div></div>
${statusbar('PowerPoint presentation · 30.0 KB · Dec 18, 2026, 15:48', 'Slide 1 of 3 · 16:9')}
<div class="dw-show" aria-hidden="true"></div>
</div>`);
  const sl = $(win, '.dw-body > .dw-sl'), bd = $(sl, '.bd'), notes = $(win, '.dw-notes'), show = $(win, '.dw-show');
  sl.style.transform = tf(place(false));
  let n = 0;

  function edit() {
    editMode(win);
    const [x, y, s] = place(false);
    sl.style.transition = 'none';
    sl.style.transform = tf([x, y - 46, s]);
    void sl.offsetWidth;
    sl.style.transition = '';
    sl.style.transform = tf(place(true));
    notes.style.transform = '';
  }
  const status = (t) => { $(win, '[data-k=sr]').textContent = t; };

  function present(fast) {
    n = 0;
    show.innerHTML = slide(SLIDES[0]);
    const s0 = $(show, '.dw-sl');
    $(s0, '.bd').replaceChildren(...[...bd.childNodes].map((x) => x.cloneNode(true)));
    $$(s0, '.sel').forEach((e) => e.classList.remove('sel'));
    const [x, y, s] = place(true);
    s0.style.transition = 'none';
    s0.style.transform = tf([x + 1, y + 100, s]);
    show.classList.add('on');
    void s0.offsetWidth;
    s0.style.transition = fast ? 'none' : 'transform 460ms cubic-bezier(.45,0,.2,1)';
    s0.style.transform = tf([0, (748 - 675) / 2, 1198 / 960]);
  }
  function step(d = 1) {
    const to = n + d;
    if (to < 0) return;
    if (to >= SLIDES.length) { leave(); return; }
    n = to;
    const nx = h(slide(SLIDES[n]));
    nx.style.transition = 'none';
    nx.style.transform = tf([0, (748 - 675) / 2, 1198 / 960]);
    nx.classList.add('out');
    show.append(nx);
    void nx.offsetWidth;
    nx.style.transition = '';
    nx.classList.remove('out');
    setTimeout(() => { while (show.children.length > 1) show.firstElementChild.remove(); }, 500);
    $(win, '[data-k=pg]').textContent = n + 1;
  }
  function leave() { show.classList.remove('on'); $(win, '[data-k=pg]').textContent = 1; setTimeout(() => { if (!show.classList.contains('on')) show.innerHTML = ''; }, 300); }

  async function play(r) {
    r.say('Click the pencil to edit');
    await r.wait(900);
    await r.click($(win, '[data-k=pencil]'));
    edit();
    await r.wait(900);
    r.say('Double-click the text on the slide');
    const two = $(bd, '[data-k=two]');
    await r.dbl($(bd, 'p'), { fx: .3, shape: 'text' });
    bd.classList.add('on');
    status('Slide 1 of 3 · 16:9 · Text shape 828 × 288 pt');
    await r.wait(800);
    r.say('Double-click a word and type over it');
    await r.dbl(two);
    two.classList.add('sel');
    await r.wait(700);
    two.classList.remove('sel');
    two.textContent = '';
    dirty(win);
    await r.type(two, 'three', { min: 110, max: 170 });
    await r.wait(900);
    r.say('Start the slide show with F5');
    await r.key('F5', 250);
    bd.classList.remove('on');
    present(r.fast);
    await r.move([1080, 640], { shape: 'arrow' });
    await r.wait(1500);
    r.say('Next slide');
    await r.key('→', 200);
    step();
    await r.wait(2200);
    await r.key('→', 200);
    step();
    await r.wait(2000);
    r.say('Esc returns to editing');
    await r.key('Esc', 200);
    leave();
    status('Slide 1 of 3 · 16:9');
    await r.wait(1200);
    r.say('Save with Ctrl+S');
    await r.key('Ctrl + S', 200);
    dirty(win, false);
    toast(win, 'Saved', r);
    await r.wait(2200);
  }

  function live() {
    if (notes.style.transform) edit();
    $$(win, '.sel').forEach((e) => e.classList.remove('sel'));
    for (const e of $$(sl, '.tt, .bd')) {
      e.contentEditable = 'true'; e.spellcheck = false;
      e.addEventListener('focus', () => { bd.classList.toggle('on', e === bd); });
      e.addEventListener('input', () => dirty(win));
    }
    const cmds = { b: 'bold', i: 'italic', u: 'underline' };
    for (const [k, c] of Object.entries(cmds)) {
      const btn = $(win, `[data-k=${k}]`);
      btn.addEventListener('mousedown', (e) => e.preventDefault());
      btn.addEventListener('click', () => { document.execCommand(c); dirty(win); });
    }
    win.addEventListener('keydown', (e) => {
      const on = show.classList.contains('on');
      if (e.key === 'F5' || (on && e.key === 'Escape')) { e.preventDefault(); if (on) leave(); else present(); return; }
      if (on && ['ArrowRight', ' ', 'PageDown', 'Enter'].includes(e.key)) { e.preventDefault(); step(1); }
      if (on && ['ArrowLeft', 'PageUp', 'Backspace'].includes(e.key)) { e.preventDefault(); step(-1); }
      if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') { e.preventDefault(); dirty(win, false); toast(win); }
    });
    show.addEventListener('click', () => step(1));
  }
  return {
    el: win, play, live, title: 'Edit a slide and present',
    hint: 'Your turn: change the text on the slide, press F5 to present, arrows to move, Esc to come back.',
    label: 'Docs editing a presentation: a word on the slide is retyped, then the slide show plays full screen and Esc returns to editing.',
  };
}
