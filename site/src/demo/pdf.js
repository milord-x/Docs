import { $, $$, h, ic, headerbar, statusbar, editMode, dirty, toast, B, SEP, BL } from './engine.js';
import { paper } from './doc.js';

const SIG = 'M22 92C30 52 44 22 56 30S46 108 52 104 80 36 92 42 82 106 90 100 118 46 130 50 122 102 128 98 156 56 168 60 160 98 166 96 196 64 210 66 206 92 214 90 250 74 280 78';

export default function pdf() {
  const win = h(`<div class="dw">
${headerbar({ type: 'pdf', name: 'Business plan.pdf', sidebar: true })}
<div class="dw-eb" hidden>
${B('arrow-back-up', 'Undo')}${B('arrow-forward-up', 'Redo')}${SEP}
${BL('square-plus', 'Paste', 'c-green')}${SEP}
${BL('cursor-text', 'Edit', '', 'edit')}${BL('highlight', 'Highlighter', 'c-yellow', 'hl')}${BL('ballpen', 'Pen', '', 'pen')}${BL('letter-t', 'Text', '', 'text')}${BL('note', 'Note', '', 'note')}${BL('eraser', 'Eraser', 'c-red', 'eraser')}${BL('signature', 'Signature', '', 'sign')}${SEP}
<button class="dw-b dw-tc" style="--bar:#ffc800" aria-label="Colour">${ic('palette')}</button><span class="gap"></span>
${BL('text-recognition', 'Recognise text')}${BL('files', 'Pages')}${BL('rotate-clockwise', 'Rotate')}
</div>
<div class="dw-body"><div class="dw-scroll">${paper('pdf')}</div><i class="dw-bar"></i></div>
${statusbar('PDF document · 52.0 KB · Dec 18, 2026, 15:48', 'Letter')}
</div>`);
  const pg = $(win, '.dw-paper'), sc = $(win, '.dw-scroll'), body = $(win, '.dw-body'), bar = $(win, '.dw-bar');
  const tool = (k) => { for (const b of $$(win, '.dw-eb .dw-b.lab[data-k]')) b.classList.toggle('chk', b.dataset.k === k); };
  let y = 0;
  const scroll = (to, anim = true) => {
    y = to;
    sc.style.transition = anim ? '' : 'none';
    sc.style.transform = `translateY(${-y}px)`;
    bar.style.transition = sc.style.transition;
    bar.style.transform = `translateY(${y * .55}px)`;
  };
  const local = (cx, cy) => { const r = pg.getBoundingClientRect(), k = r.width / pg.offsetWidth; return [(cx - r.left) / k, (cy - r.top) / k]; };

  function wrapPhrase(el, phrase) {
    const t = el.firstChild, i = t.data.indexOf(phrase);
    const r = document.createRange();
    r.setStart(t, i); r.setEnd(t, i + phrase.length);
    const m = h('<span class="dw-mark"></span>');
    r.surroundContents(m);
    return m;
  }
  function noteAt(x, yy) { const n = h(`<i class="dw-note" style="left:${x}px;top:${yy}px" title="Get two quotes"></i>`); pg.append(n); return n; }
  function notePop(x, yy) {
    const p = h(`<div class="dw-pop" style="left:${x}px;top:${yy}px;width:370px"><h4>Untitled note</h4><div class="ent"></div><div class="rw"><button class="dw-btn2">Cancel</button><button class="dw-btn1">OK</button></div></div>`);
    pg.append(p);
    return p;
  }
  function sigDialog() {
    const d = h(`<div class="dw-dlg dw-fade" style="top:46%;margin-top:-250px"><h4>Signature</h4><p class="sub">This is a picture of your signature, not a certified digital signature: it does not prove who signed the file.</p>
<span class="dw-seg"><span class="on">Draw</span><span>From a picture</span></span>
<div class="dw-pad"><svg viewBox="0 0 300 130" preserveAspectRatio="xMidYMid meet"><path d=""/></svg></div>
<div class="line"><span class="dw-seg"><span class="on">Black</span><span>Blue</span></span><span style="display:flex;align-items:center;gap:6px;font-weight:600;color:var(--gff)">${ic('eraser')}Erase</span></div>
<div class="line"><span>Keep it for other documents. Only on this computer, in a file that only you can read.</span><i class="dw-tog"></i></div>
<div class="rw" style="display:flex;justify-content:flex-end;gap:8px;margin-top:16px"><button class="dw-btn2" data-k="cancel">Cancel</button><button class="dw-btn1" data-k="place" disabled>Place</button></div></div>`);
    win.append(d);
    return d;
  }
  function sigAt(x, yy, d = SIG) {
    const s = h(`<div class="dw-sig on" style="left:${x}px;top:${yy}px;width:250px;height:108px"><svg viewBox="0 0 300 130"><path d="${d}"/></svg>
<i class="hd" style="left:0;top:0"></i><i class="hd" style="left:100%;top:0"></i><i class="hd" style="left:0;top:100%"></i><i class="hd" style="left:100%;top:100%"></i><span class="del">${ic('trash')}</span></div>`);
    pg.append(s);
    return s;
  }

  async function play(r) {
    r.say('Click the pencil to edit');
    await r.wait(800);
    await r.click($(win, '[data-k=pencil]'));
    editMode(win);
    tool('edit');
    await r.wait(500);
    r.say('Highlighter: drag over the text');
    await r.click($(win, '[data-k=hl]'));
    tool('hl');
    const m = wrapPhrase($(win, '[data-k=p1]'), '2026 we sold 61 400 loaves');
    m.style.setProperty('--p', 0);
    await r.move(m, { fx: 0, fy: .55, dx: -1, shape: 'text' });
    const a = r.st.pt(m, 0, .55), b = r.st.pt(m, 1, .55);
    await r.trace([[a.x, a.y], [b.x, b.y]], 1100, (t) => m.style.setProperty('--p', t));
    dirty(win);
    await r.wait(700);
    r.say('Note: click and type');
    await r.click($(win, '[data-k=note]'), { shape: 'arrow' });
    tool('note');
    const li = $$(win, '[data-k=ol] li')[2];
    const spot = h('<span></span>');
    li.append(spot);
    await r.move(spot, { dx: 30, shape: 'cross' });
    r.st.ripple();
    const q = spot.getBoundingClientRect(), [qx, qy] = local(q.left, q.top + q.height / 2), nx = qx + 30, ny = qy - 11;
    await r.wait(300);
    const pop = notePop(nx - 200, ny - 250);
    const ent = $(pop, '.ent');
    await r.wait(400);
    await r.type(ent, 'Get two quotes', { min: 70, max: 130 });
    await r.wait(500);
    await r.click($(pop, '.dw-btn1'), { shape: 'arrow' });
    pop.remove();
    noteAt(nx, ny);
    await r.wait(900);
    r.say('Signature: draw it once');
    scroll(430, !r.fast);
    await r.wait(800);
    await r.click($(win, '[data-k=sign]'));
    tool('sign');
    const dlg = sigDialog();
    const path = $(dlg, '.dw-pad path');
    path.setAttribute('d', SIG);
    const len = path.getTotalLength();
    path.style.strokeDasharray = len;
    path.style.strokeDashoffset = len;
    await r.wait(400);
    const m0 = path.getScreenCTM();
    const pts = [];
    for (let i = 0; i <= 90; i++) {
      const p = path.getPointAtLength(len * i / 90), q = new DOMPoint(p.x, p.y).matrixTransform(m0);
      pts.push(r.st.fromClient(q.x, q.y));
    }
    await r.move(pts[0], { shape: 'pen' });
    await r.trace(pts, 2600, (t) => { path.style.strokeDashoffset = len * (1 - t); });
    path.style.strokeDasharray = '';
    path.style.strokeDashoffset = '';
    $(dlg, '[data-k=place]').disabled = false;
    await r.wait(500);
    r.say('Place it on the page');
    await r.click($(dlg, '[data-k=place]'), { shape: 'arrow' });
    dlg.remove();
    const risks = $(win, '[data-k=risks]');
    const rr = risks.getBoundingClientRect(), [lx, ly] = local(rr.right, rr.bottom);
    await r.move([r.st.x, r.st.y + 1], { ms: 120 });
    const sig = sigAt(lx - 300, ly + 46);
    sig.classList.remove('on');
    sig.classList.add('dw-ghost');
    await r.click(sig, { shape: 'arrow' });
    sig.classList.remove('dw-ghost');
    sig.classList.add('on');
    tool('edit');
    await r.wait(900);
    r.say('Save with Ctrl+S');
    await r.key('Ctrl + S', 200);
    dirty(win, false);
    toast(win, 'Saved', r);
    await r.wait(2400);
  }

  function live() {
    editMode(win);
    let mode = 'edit', sigPath = null;
    const pick = (k) => {
      mode = k; tool(k);
      if (k === 'sign') {
        const d = sigDialog(), path = $(d, '.dw-pad path'), svg = $(d, '.dw-pad svg');
        let pts = [], down = false;
        const at = (e) => { const p = new DOMPoint(e.clientX, e.clientY).matrixTransform(svg.getScreenCTM().inverse()); return `${p.x.toFixed(1)} ${p.y.toFixed(1)}`; };
        svg.parentElement.addEventListener('pointerdown', (e) => { down = true; svg.parentElement.setPointerCapture(e.pointerId); pts.push('M' + at(e)); path.setAttribute('d', pts.join('')); });
        svg.parentElement.addEventListener('pointermove', (e) => { if (!down) return; pts.push('L' + at(e)); path.setAttribute('d', pts.join('')); $(d, '[data-k=place]').disabled = false; });
        svg.parentElement.addEventListener('pointerup', () => { down = false; });
        $(d, '[data-k=cancel]').addEventListener('click', () => { d.remove(); pick('edit'); });
        $(d, '[data-k=place]').addEventListener('click', () => { sigPath = pts.join(''); d.remove(); mode = 'place'; });
      }
    };
    for (const b of $$(win, '.dw-eb .dw-b.lab[data-k]')) b.addEventListener('click', () => pick(b.dataset.k));
    pg.addEventListener('pointerdown', (e) => {
      if (e.target.closest('.dw-pop, .dw-sig')) return;
      const [x, yy] = local(e.clientX, e.clientY);
      $$(pg, '.dw-sig.on').forEach((s) => s.classList.remove('on'));
      if (mode === 'note') {
        const n = noteAt(x - 11, yy - 11), p = notePop(Math.min(x - 180, 420), yy + 20);
        const ent = $(p, '.ent'), inp = h('<input aria-label="Note" placeholder="Write a note">');
        ent.append(inp);
        setTimeout(() => inp.focus({ preventScroll: true }));
        const done = (keep) => { if (!keep || !inp.value) n.remove(); else { n.title = inp.value; dirty(win); } p.remove(); };
        $(p, '.dw-btn1').addEventListener('click', () => done(true));
        $(p, '.dw-btn2').addEventListener('click', () => done(false));
        inp.addEventListener('keydown', (k) => { if (k.key === 'Enter') done(true); if (k.key === 'Escape') done(false); });
        e.preventDefault();
      } else if (mode === 'place' && sigPath) {
        sigAt(x - 125, yy - 54, sigPath); dirty(win); pick('edit');
      }
    });
    pg.addEventListener('pointerup', () => {
      if (mode !== 'hl') return;
      const s = document.getSelection();
      if (!s || s.isCollapsed || !pg.contains(s.anchorNode)) return;
      const rg = s.getRangeAt(0);
      try { rg.surroundContents(h('<span class="dw-mark"></span>')); } catch { const m = h('<span class="dw-mark"></span>'); m.append(rg.extractContents()); rg.insertNode(m); }
      s.removeAllRanges();
      dirty(win);
    });
    pg.addEventListener('click', (e) => { const d = e.target.closest('.del'); if (d) { d.parentElement.remove(); dirty(win); } const s = e.target.closest('.dw-sig'); if (s) s.classList.add('on'); });
    win.addEventListener('keydown', (e) => { if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 's') { e.preventDefault(); dirty(win, false); toast(win); } });
    body.addEventListener('wheel', (e) => {
      const max = Math.max(0, sc.offsetHeight + 28 - body.clientHeight), ny = Math.min(max, Math.max(0, y + e.deltaY));
      if (ny === y) return;
      e.preventDefault(); scroll(ny, false);
    }, { passive: false });
  }
  return {
    el: win, play, live, title: 'Mark up and sign a PDF',
    hint: 'Your turn: pick Highlighter and select text, Note and click the page, or Signature and draw.',
    label: 'Docs marking up a PDF: a phrase is highlighted, a note is added, and a signature is drawn and placed on the page.',
  };
}
