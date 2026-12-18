import { $, $$, h, ic, esc, headerbar, statusbar, FACE, LEAFY } from './engine.js';
import { paper, RISKS2 } from './doc.js';
import { LOGOS } from './logos.js';

const MODEL = 'qwen3-8b';
const logo = (n) => `<svg class="lg" viewBox="0 0 24 24" fill="currentColor" aria-hidden="true">${LOGOS[n]}</svg>`;
const SHIFT = -171;

const NAV = [['adjustments', 'General'], ['palette', 'Appearance'], ['file-text', 'Documents'], ['apps', 'File opening'], ['brain', 'AI assistant'], ['shield-check', 'Privacy']];
const settings = () => `<div class="dw-set" hidden><nav class="dw-nav">
<div class="n bk" data-k="sback">${ic('arrow-left')}Settings</div>
${NAV.map(([i, t]) => `<div class="n${t === 'General' ? ' on' : ''}" data-n="${t}">${ic(i)}${t}</div>`).join('')}<hr>
<div class="n">${ic('keyboard')}Keyboard shortcuts</div><div class="n">${ic('info-circle')}About Docs</div>
<span class="lf">${LEAFY}</span></nav><div class="dw-pane"><div class="in" data-k="pane"></div></div></div>`;

const GENERAL = `<h3>General</h3><p class="sub">How Docs starts and opens your files.</p>
<div class="dw-grp" style="margin-top:22px"><div class="r">${ic('language')}<div class="tx"><div class="nm">Language</div><div class="ds">English</div></div>${ic('chevron-right')}</div>
<div class="r">${ic('home')}<div class="tx"><div class="nm">Start screen</div><div class="ds">Recent files and Leafy</div></div><i class="dw-tog on"></i></div>
<div class="r">${ic('text-spellcheck')}<div class="tx"><div class="nm">Check spelling</div><div class="ds">Underline words that look wrong</div></div><i class="dw-tog on"></i></div></div>`;

const agents = () => `<div class="hd">Programs with agents</div><div class="dw-grp">
<div class="r">${logo('opencode')}<div class="tx"><div class="nm">opencode</div><div class="ds">Installed on this computer</div></div><button class="dw-pbtn">Connect</button></div>
<div class="r">${logo('openai')}<div class="tx"><div class="nm">Codex</div><div class="ds">Installed on this computer</div></div><button class="dw-pbtn">Connect</button></div>
<div class="r">${logo('claude')}<div class="tx"><div class="nm">Claude Code</div><div class="ds">Installed on this computer</div></div><button class="dw-pbtn">Connect</button></div>
<div class="r">${ic('code')}<div class="tx"><div class="nm">Another program</div><div class="ds">opencode, Codex, Claude Code and others: the session opens in the project root and you talk to it here</div></div><span class="dw-soft">${ic('plus')}Add</span></div></div>
<div class="dw-nt bad">${ic('alert-triangle')}They run on your computer but send the text to the server of their model.</div>
<div class="hd">Over the internet or a network</div><div class="dw-grp danger"><div class="r">${ic('cloud')}<div class="tx"><div class="nm">Connect by API</div><div class="ds">An address, a key, a line from .env or a whole curl command. Document text goes to that server.</div></div><span class="dw-soft" data-k="api">${ic('plus')}Add</span></div></div>
<div class="hd">Behaviour</div><div class="dw-grp"><div class="r">${ic('pencil')}<div class="tx"><div class="nm">Ask before editing</div><div class="ds">Show what will change and wait for your consent</div></div><i class="dw-tog on"></i></div></div>`;

const aiPage = (state) => `<div style="display:flex;justify-content:space-between;gap:24px"><div><h3>AI assistant</h3><p class="sub">Docs has no AI of its own. Connect the one you already run: it will search your documents, explain them and edit them.</p></div><span style="width:64px;height:64px;flex:none;color:var(--gff)">${LEAFY}</span></div>
<div class="dw-grp" style="margin-top:18px"><div class="r">${ic('power')}<div class="tx"><div class="nm">AI in the program</div><div class="ds">When off, the chat and every AI button disappear from Docs. Your connections are kept.</div></div><i class="dw-tog on"></i></div></div>
${state === 'on' ? `<div class="hd">Connected</div><div class="dw-grp dw-fade"><div class="r">${logo('lmstudio')}<div class="tx"><div class="nm">LM Studio</div><div class="ds">${MODEL} · 127.0.0.1:1234</div></div><span class="dw-chip">On this device</span>${ic('adjustments')}</div></div>` : ''}
<div class="hd">On this device</div><div class="dw-grp" data-k="local">${state === 'search'
    ? `<div class="r"><span class="dw-spin"></span><div class="tx"><div class="nm dw-shim">Looking for a local AI…</div><div class="ds">Ollama, LM Studio, Jan, llama.cpp</div></div></div>`
    : state === 'on'
      ? `<div class="r">${ic('device-desktop')}<div class="tx"><div class="nm">Every local AI found is already connected</div><div class="ds">Start Ollama, LM Studio, Jan or another app for local models and Docs will find it.</div></div>${ic('refresh')}</div>`
      : `<div class="r dw-fade">${logo('lmstudio')}<div class="tx"><div class="nm">LM Studio</div><div class="ds">127.0.0.1:1234</div></div><button class="dw-pbtn" data-k="lmc">Connect</button></div><div class="r"><div class="tx"><div class="nm">Search again</div></div>${ic('refresh')}</div>`}</div>
<div class="dw-nt good">${ic('lock')}Safest way: documents never leave the computer.</div>
${agents()}`;

const lmPage = () => `<div style="display:flex;align-items:center;gap:14px;margin-bottom:18px">${ic('arrow-left')}<span style="width:34px;height:34px;color:var(--gff)">${logo('lmstudio')}</span><h3 style="margin:0">LM Studio</h3></div>
<div class="dw-grp dw-form"><div class="r"><div class="lb">Address</div><div class="dw-ent">http://127.0.0.1:1234/v1</div></div>
<div class="r"><div class="lb">Key</div><div style="display:flex;align-items:center;gap:14px"><div class="dw-ent ph" style="flex:1">Usually not needed</div>${ic('eye')}</div></div>
<div class="r"><div class="lb">Model</div><div style="display:flex;gap:8px"><div class="dw-ent" style="flex:1">${MODEL}</div><span class="dw-soft">${ic('chevron-down')}List</span></div></div></div>
<div class="dw-nt" data-k="check" style="border:1px solid var(--g2b);background:var(--g10)"><span class="dw-spin"></span><span class="dw-shim">Checking the connection…</span></div>
<div style="display:flex;gap:8px;margin-top:16px"><button class="dw-pbtn" data-k="lmgo">Connect</button><span class="dw-soft">${ic('plug-connected')}Check connection</span></div>
<div style="display:flex;align-items:center;gap:10px;margin-top:18px;font-weight:600">${ic('chevron-right')}Detailed settings</div>`;

const now = '16:58';
const meta = (who = 'a') => who === 'u' ? `<div class="meta r dw-fade">${now}${ic('copy')}</div>` : `<div class="meta dw-fade">${ic('copy')}${ic('refresh')}${now} · ${MODEL}</div>`;

export default function ai() {
  const win = h(`<div class="dw">
${headerbar({ type: 'docx', name: 'Business plan.docx' })}
<div class="dw-body"><div class="dw-scroll">${paper()}</div><i class="dw-bar"></i>
<aside class="dw-ai" aria-label="Leafy, the assistant"><div class="head">${FACE}<b>Leafy</b><button class="dw-b" aria-label="Past chats">${ic('history')}</button><button class="dw-b" aria-label="New chat">${ic('plus')}</button><button class="dw-b" data-k="close" aria-label="Close">${ic('x')}</button></div>
<div class="list"><div class="hello"><h5>Hi, I’m Leafy</h5><p>Ask about the document, or ask to find or change something</p></div><div class="feed" data-k="feed"></div></div>
<div class="comp"><div class="tx ph" data-k="tx">Ask anything</div><div class="bot"><span class="model"><svg viewBox="0 0 24 24" fill="currentColor" aria-hidden="true">${LOGOS.lmstudio}</svg>${MODEL}${ic('chevron-down')}</span><span class="model">${ic('folder')}</span><button class="send" data-k="send" disabled aria-label="Send">${ic('arrow-up')}</button></div></div></aside></div>
${statusbar('Word document · 36.6 KB · Dec 18, 2026, 15:48', '1 page · 186 words')}
${settings()}
</div>`);
  const sc = $(win, '.dw-scroll'), bar = $(win, '.dw-bar'), panel = $(win, '.dw-ai'), feed = $(win, '[data-k=feed]'), tx = $(win, '[data-k=tx]'), send = $(win, '[data-k=send]');
  const set = $(win, '.dw-set'), pane = $(win, '[data-k=pane]');
  let y = 0, x = 0;
  const view = (ny = y, nx = x, anim = true) => {
    y = ny; x = nx;
    sc.style.transition = anim ? '' : 'none';
    sc.style.transform = `translate(${x}px, ${-y}px)`;
    bar.style.transform = `translateY(${y * .5}px)`;
  };
  const openPanel = (on) => { panel.classList.toggle('on', on); $(win, '[data-k=leafy]').classList.toggle('on', on); view(y, on ? SHIFT : 0); };
  const add = (html) => { $(win, '.hello').hidden = true; const e = h(html); e.classList.add('dw-fade'); feed.append(e); return e; };
  const compose = (s) => { tx.textContent = s || 'Ask anything'; tx.classList.toggle('ph', !s); send.disabled = !s; };
  const busy = (on) => { send.innerHTML = ic(on ? 'player-stop' : 'arrow-up'); send.disabled = !on; };
  const flash = (el) => { el.classList.remove('dw-flash'); void el.offsetWidth; el.classList.add('dw-flash'); };
  const nav = (t) => $$(set, '.dw-nav .n[data-n]').forEach((e) => e.classList.toggle('on', e.dataset.n === t));
  const card = (title, place, old, nu) => add(`<div class="card"><div class="ct">${ic('pencil')}${title}</div><span class="place">${place}</span><div class="old">${old}</div><div class="new">${nu}</div>
<div class="acts"><button class="dw-pbtn" data-k="apply">Apply</button><button class="dw-btn2" style="background:none" data-k="reject">Reject</button></div></div>`);
  const applied = (c) => { $(c, '.acts').innerHTML = `<span class="done">${ic('check')}Applied</span><button class="dw-btn2" style="background:none;display:flex;align-items:center;gap:6px">${ic('arrow-back-up')}Undo</button>`; };
  const showRisk = () => {
    const p = $(win, '[data-k=risks]');
    p.innerHTML = `<span>${RISKS2}</span>`;
    flash(p.firstChild);
    $(win, '[data-k=sr]').textContent = '1 page · 172 words';
    win.classList.add('dirty');
  };

  async function connect(r) {
    r.say('Open the menu');
    await r.wait(700);
    await r.click($(win, '[data-k=menu]'));
    const menu = h(`<div class="dw-menu"><div>${ic('folder-open')}Open…<i>Ctrl+O</i></div><div>${ic('device-floppy')}Save as…<i>Ctrl+Shift+S</i></div><div>${ic('printer')}Print…<i>Ctrl+P</i></div><div>${ic('file-type-pdf')}Save as PDF…</div><hr>
<div>${ic('folder')}Show in folder</div><div>${ic('external-link')}Open with another app</div><hr><div>${ic('maximize')}Full screen<i>F11</i></div><div data-k="settings">${ic('settings')}Settings<i>Ctrl+,</i></div><div>${ic('keyboard')}Keyboard shortcuts<i>F1</i></div><div>${ic('info-circle')}About Docs</div></div>`);
    win.append(menu);
    await r.wait(500);
    r.say('Settings');
    const si = $(menu, '[data-k=settings]');
    await r.move(si, { fx: .3 });
    si.classList.add('on');
    await r.click(si, { fx: .3 });
    menu.remove();
    pane.innerHTML = GENERAL; nav('General'); set.hidden = false; set.classList.add('dw-fade');
    await r.wait(900);
    r.say('AI assistant');
    await r.click($(set, '[data-n="AI assistant"]'));
    nav('AI assistant');
    pane.innerHTML = aiPage('search');
    r.say('A local AI is found by itself');
    await r.move([700, 420]);
    await r.wait(1300);
    pane.innerHTML = aiPage('found');
    await r.wait(1300);
    r.say('Connect');
    await r.click($(pane, '[data-k=lmc]'));
    pane.innerHTML = lmPage();
    await r.wait(1500);
    const ck = $(pane, '[data-k=check]');
    ck.className = 'dw-nt good dw-fade';
    ck.innerHTML = `${ic('plug-connected')}It works. Found: 1 model`;
    await r.wait(1100);
    await r.click($(pane, '[data-k=lmgo]'));
    pane.innerHTML = aiPage('on');
    r.say('Now it is connected: on this computer, documents stay here');
    await r.move([760, 300]);
    await r.wait(1600);
    r.say('Agent programs: opencode, Codex, Claude Code');
    pane.style.transform = `translateY(${-($$(pane, '.hd')[3].offsetTop - 70)}px)`;
    await r.move([960, 420]);
    await r.wait(1900);
    r.say('Or any service: an address and a key, or a whole curl command');
    pane.style.transform = `translateY(${-($(pane, '.dw-grp.danger').offsetTop - 300)}px)`;
    await r.wait(700);
    await r.move($(pane, '[data-k=api]'));
    await r.wait(1500);
    await r.click($(set, '[data-k=sback]'));
    set.hidden = true; pane.style.transform = '';
    await r.wait(600);
  }

  async function chat(r) {
    r.say('Open the assistant');
    await r.click($(win, '[data-k=leafy]'));
    openPanel(true);
    view(470);
    await r.wait(900);
    r.say('Ask it to change the document');
    await r.click(tx, { shape: 'text', fx: .3 });
    tx.textContent = ''; tx.classList.remove('ph');
    await r.typeVal(compose, 'Make the Risks section shorter', '', { min: 40, max: 90 });
    await r.wait(200);
    await r.click(send, { shape: 'arrow' });
    compose('');
    add(`<div class="bub">Make the Risks section shorter</div>`); add(meta('u'));
    busy(true);
    const s1 = add(`<div class="step">${ic('eye')}<span class="dw-shim">Reading the document</span></div>`);
    await r.wait(1100);
    $(s1, 'span').className = '';
    const s2 = add(`<div class="step">${ic('wand')}<span class="dw-shim">Preparing an edit</span></div>`);
    await r.wait(1100);
    $(s2, 'span').className = '';
    r.say('See what will change');
    const c = card('Shortened the Risks section', 'B15', 'Flour prices rose by 9 % in 2026. We have agreed a fixed price with Millbrook Farms until September 2027, and we keep a second supplier for rye.', RISKS2);
    busy(false);
    await r.move($(c, '.old'), { fx: .6 });
    await r.wait(1600);
    r.say('Apply: the document changes');
    await r.click($(c, '[data-k=apply]'));
    applied(c);
    showRisk();
    await r.wait(500);
    add(`<div class="ans">Done. The Risks section is now one short sentence.</div>`); add(meta());
    await r.move([500, 470]);
    await r.wait(2200);
    r.say('Ask where something is');
    await r.click(tx, { shape: 'text', fx: .3 });
    tx.textContent = ''; tx.classList.remove('ph');
    await r.typeVal(compose, 'Where is the profit table?', '', { min: 40, max: 90 });
    await r.click(send, { shape: 'arrow' });
    compose('');
    add(`<div class="bub">Where is the profit table?</div>`); add(meta('u'));
    busy(true);
    await r.wait(900);
    add(`<div class="step">${ic('target')}<span>Showing the place</span><span class="place">B11</span></div>`);
    r.say('Leafy shows the place');
    view(300);
    await r.wait(750);
    flash($(win, '[data-k=tbl]'));
    await r.wait(500);
    busy(false);
    add(`<div class="ans">It is in section <b>3. Money</b>: profit grows from $61 000 in 2025 to $122 000 in the 2027 plan.</div>`); add(meta());
    await r.wait(3600);
  }

  async function play(r) {
    await connect(r);
    await chat(r);
  }

  function live() {
    openPanel(true);
    set.hidden = true;
    const inp = h('<input aria-label="Ask Leafy" placeholder="Ask anything" autocomplete="off">');
    tx.classList.remove('ph'); tx.replaceChildren(inp);
    inp.addEventListener('input', () => { send.disabled = !inp.value.trim(); });
    let oven = false;
    const ask = async () => {
      const q = inp.value.trim();
      if (!q) return;
      inp.value = ''; send.disabled = true;
      add(`<div class="bub">${esc(q)}</div>`); add(meta('u'));
      const wait = (ms) => new Promise((ok) => setTimeout(ok, ms));
      await wait(500);
      if (/short|rewrite|simpl|edit|change|oven/i.test(q) && !oven) {
        add(`<div class="step">${ic('wand')}<span>Preparing an edit</span></div>`);
        await wait(600);
        const p = $$(win, '.dw-paper p.gap')[0];
        const nu = 'The new oven ($38 000) pays for itself in about fourteen months.';
        const c = card('Shortened the sentence about the oven', 'B13', p.textContent, nu);
        $(c, '[data-k=apply]').addEventListener('click', () => { oven = true; p.innerHTML = `<span>${nu}</span>`; flash(p.firstChild); applied(c); view(330); add('<div class="ans">Done. The sentence about the oven is shorter now.</div>'); });
        $(c, '[data-k=reject]').addEventListener('click', () => { $(c, '.acts').innerHTML = `<span class="done">${ic('x')}Rejected</span>`; });
        return;
      }
      const spot = /risk|flour/i.test(q) ? ['risksh', 'B14', 520, 'It is section <b>4. Risks</b>, at the end of the page.']
        : /plan|2027|do\b|goal/i.test(q) ? ['ol', 'B6', 150, 'Section <b>2. What we will do in 2027</b> lists four steps.']
          : /where|find|table|profit|money|revenue|cost/i.test(q) ? ['tbl', 'B11', 300, 'It is in section <b>3. Money</b>: profit grows from $61 000 in 2025 to $122 000 in the 2027 plan.'] : null;
      if (spot) {
        add(`<div class="step">${ic('target')}<span>Showing the place</span><span class="place">${spot[1]}</span></div>`);
        view(spot[2]);
        await wait(700);
        flash($(win, `[data-k=${spot[0]}]`));
        add(`<div class="ans">${spot[3]}</div>`); add(meta());
        return;
      }
      add('<div class="ans">This page is a demo, so no AI answers here. In Docs, the AI you connect replies. Try “Where are the risks?” or “Make the oven sentence shorter”.</div>'); add(meta());
    };
    send.addEventListener('click', ask);
    inp.addEventListener('keydown', (e) => { if (e.key === 'Enter') { e.preventDefault(); ask(); } });
    $(win, '[data-k=close]').addEventListener('click', () => openPanel(false));
    $(win, '[data-k=leafy]').addEventListener('click', () => openPanel(!panel.classList.contains('on')));
    const body = $(win, '.dw-body');
    body.addEventListener('wheel', (e) => {
      if (e.target.closest('.dw-ai')) return;
      const max = Math.max(0, sc.offsetHeight + 28 - body.clientHeight), ny = Math.min(max, Math.max(0, y + e.deltaY));
      if (ny === y) return;
      e.preventDefault(); view(ny, x, false);
    }, { passive: false });
    setTimeout(() => inp.focus({ preventScroll: true }));
  }
  return {
    el: win, play, live, title: 'Connect your own AI, then ask it to edit',
    hint: 'Your turn: ask Leafy “Where are the risks?” or “Make the oven sentence shorter”.',
    label: 'Docs with an AI assistant: a local AI (LM Studio) is found and connected in Settings, then Leafy shortens the Risks section after the user applies the change, and shows where the profit table is.',
  };
}
