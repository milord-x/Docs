import hello from './hello.json';
import { pixels, skyNow, pickWeather, cellCanvas, writeText, ACT, POSE, CAT } from './pixel.js';
import { mountMark } from './logo.js';
import { mountFont } from './font.js';
import { i18nStart, t, onLang } from './i18n.js';

const REPO = 'https://github.com/milord-x/Docs';
const RELEASES = REPO + '/releases/latest';

function fail(what) { return (err) => console.warn(what, err); }
const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
const $ = (s, el = document) => el.querySelector(s);
const $$ = (s, el = document) => [...el.querySelectorAll(s)];
const now = () => performance.now() / 1000;

for (const a of $$('[data-repo]')) a.href = REPO;
for (const a of $$('[data-release]')) a.href = RELEASES;
for (const a of $$('[data-repo-path]')) a.href = REPO + a.dataset.repoPath;

const darkQuery = matchMedia('(prefers-color-scheme: dark)');
const isLight = () => (document.documentElement.dataset.theme || (darkQuery.matches ? 'dark' : 'light')) === 'light';
const themeWatchers = [];
function setTheme(pick) {
  if (pick === 'system') delete document.documentElement.dataset.theme; else document.documentElement.dataset.theme = pick;
  try { pick === 'system' ? localStorage.removeItem('docs-theme') : localStorage.setItem('docs-theme', pick); } catch {}
  themeWatchers.forEach((f) => f());
}
darkQuery.addEventListener?.('change', () => themeWatchers.forEach((f) => f()));

function group(buttons, attr, choose) {
  const pick = (b, focus) => {
    for (const o of buttons) { o.setAttribute(attr, String(o === b)); o.tabIndex = o === b ? 0 : -1; }
    if (focus) b.focus();
    choose(b);
  };
  buttons.forEach((b, i) => {
    b.addEventListener('click', () => pick(b));
    b.addEventListener('keydown', (e) => {
      const d = { ArrowRight: 1, ArrowDown: 1, ArrowLeft: -1, ArrowUp: -1 }[e.key];
      if (d) { e.preventDefault(); pick(buttons[(i + d + buttons.length) % buttons.length], true); }
    });
  });
  return pick;
}
const pickTheme = group($$('[data-theme-pick]'), 'aria-checked', (b) => setTheme(b.dataset.themePick));
{
  let saved = 'system';
  try { saved = localStorage.getItem('docs-theme') || 'system'; } catch {}
  const b = $$('[data-theme-pick]').find((o) => o.dataset.themePick === saved);
  if (b) for (const o of $$('[data-theme-pick]')) { o.setAttribute('aria-checked', String(o === b)); o.tabIndex = o === b ? 0 : -1; }
}
void pickTheme;

const bar = $('.bar'), hero = $('.hero');
const onScroll = () => bar.classList.toggle('solid', scrollY > hero.offsetHeight * 0.6);
addEventListener('scroll', onScroll, { passive: true });
onScroll();

const barMark = mountMark($('#mark-bar'), 28, { still, hoverEl: $('.bar .brand'), light: () => bar.classList.contains('solid') && isLight() });
const footMark = mountMark($('#mark-foot'), 28, { still, hoverEl: $('.foot .brand'), light: isLight });
const bigMark = mountMark($('#mark-big'), 128, { still, light: isLight });
addEventListener('scroll', () => barMark.redraw(), { passive: true });
themeWatchers.push(() => { barMark.redraw(); bigMark.redraw(); footMark.redraw(); });

function system() {
  const p = (navigator.userAgentData?.platform || navigator.platform || '').toLowerCase(), ua = navigator.userAgent.toLowerCase();
  if (/iphone|ipad|android/.test(ua)) return null;
  if (p.includes('mac') || ua.includes('mac os')) return 'mac';
  if (p.includes('win') || ua.includes('windows')) return 'windows';
  if (p.includes('linux') || ua.includes('linux') || ua.includes('x11')) return 'linux';
  return null;
}
const os = system(), names = { linux: 'Linux', windows: 'Windows', mac: 'macOS' };
if (os) {
  const osText = () => { $('#dl-main span').textContent = t('Download for {os}').replace('{os}', names[os]); $('#dl-also').textContent = t('Also for {list}').replace('{list}', others.join(' · ')); };
  const others = Object.keys(names).filter((k) => k !== os).map((k) => names[k]);
  $('#dl-icon').outerHTML = `<svg class="os" aria-hidden="true"><use href="#os-${os}"/></svg>`;
  osText(); onLang(osText);
  const row = $(`.dl[data-os="${os}"]`);
  row.classList.add('here');
  $('.dl-rows').prepend(row);
}

const words = (() => {
  for (const l of navigator.languages || [navigator.language || 'en']) {
    const k = l.slice(0, 2).toLowerCase();
    if (hello[k] && !['zh', 'ja', 'ko'].includes(k)) return hello[k];
  }
  return hello.en;
})();
const FUN = [ACT.JUGGLE, ACT.DANCE, ACT.MAGIC, ACT.GUITAR, ACT.YOYO, ACT.BALL, ACT.BUBBLES, ACT.PLANE, ACT.IDEA, ACT.PHOTO, ACT.FLOAT, ACT.ROPE, ACT.TOWER, ACT.LIFT];
const CATS = [CAT.WASH, CAT.YAWN, CAT.STRETCH, CAT.PAT, CAT.LICK, CAT.WATCH, CAT.LIE, CAT.SIT];

async function streetStart() {
  const e = await pixels();
  const host = $('#street'), canvas = $('#street-canvas');
  let W = 0, H = 0, cell = 4, view = null, sky, weather, t0 = now(), last = 0, lastSky = 0, visible = true, raf = 0, pokes = 0, said = false;
  const t = () => now() - t0 + 1000;
  const og = /[?&]og\b/.test(location.search);
  const home = og ? 0.9 : Math.random();
  let avoid = -1;
  try { avoid = +localStorage.getItem('docs-weather'); } catch {}

  function light() {
    sky = skyNow();
    e.street_sky(sky.hour, sky.rise, sky.set, sky.moon, sky.season, sky.day, sky.winter ? 1 : 0, sky.feast, sky.toNew, sky.spook ? 1 : 0, sky.shower ? 1 : 0);
  }
  function setWeather(w, soft) {
    weather = w;
    e.street_weather(w.code, w.cloud, w.degrees, w.wind, w.from, w.depth, soft ? 1 : 0, t());
    if (!soft) light();
    try { localStorage.setItem('docs-weather', String(w.code)); } catch {}
  }
  function size() {
    cell = innerWidth < 600 ? 3 : 4;
    const r = host.getBoundingClientRect();
    const w = Math.ceil(r.width / cell), h = Math.ceil(r.height / cell);
    if (w === W && h === H) return;
    W = w; H = h;
    e.street_new(W, H);
    e.street_home(Math.floor(W * (0.1 + 0.72 * home)));
    view = cellCanvas(canvas, W, H);
    canvas.style.width = W * cell + 'px';
    canvas.style.height = H * cell + 'px';
    light();
    if (!weather) setWeather(og ? { code: 1, cloud: 25, degrees: 22, wind: 2, from: 200, depth: 0 } : pickWeather(sky, avoid), false); else setWeather(weather, false);
    draw(true);
  }
  function draw(force) {
    const tt = t();
    const pace = still ? 0.2 : e.street_pace();
    if (!force && tt - last < 1 / pace) return;
    last = tt;
    if (tt - lastSky > 30) { lastSky = tt; light(); }
    else if (e.street_relight(tt)) light();
    view.put(e, e.street_frame(tt));
  }
  const loop = () => { raf = 0; if (!visible || document.hidden) return; draw(false); raf = requestAnimationFrame(loop); };
  const wake = () => { if (!raf && visible && !document.hidden) raf = requestAnimationFrame(loop); };
  new IntersectionObserver((es) => { visible = es[0].isIntersecting; wake(); }).observe(hero);
  document.addEventListener('visibilitychange', wake);
  let resizeT;
  addEventListener('resize', () => { clearTimeout(resizeT); resizeT = setTimeout(size, 200); });
  size();
  wake();

  const at = (ev) => { const r = canvas.getBoundingClientRect(); return [Math.floor((ev.clientX - r.left) / cell), Math.floor((ev.clientY - r.top) / cell)]; };
  hero.addEventListener('pointermove', (ev) => {
    const [x, y] = at(ev);
    e.street_look(x, y);
    hero.style.cursor = e.street_hit(x, y) && !ev.target.closest('a, button') ? 'pointer' : '';
    if (still) draw(true);
  });
  hero.addEventListener('pointerleave', () => { e.street_look(-1, -1); });
  hero.addEventListener('click', (ev) => {
    if (ev.target.closest('a, button')) return;
    const [x, y] = at(ev), hit = e.street_hit(x, y);
    if (hit === 1) {
      if (pokes++ % 2 === 0) e.street_poke(t());
      else {
        const fits = FUN.concat(weather.code >= 51 && weather.code < 70 || weather.code >= 80 ? [ACT.UMBRELLA] : [], sky.feast ? [ACT.SPARKLER] : [], sky.winter ? [ACT.SNOWMAN, ACT.SCARF] : []);
        e.street_trick(fits[Math.floor(Math.random() * fits.length)], t());
      }
    }
    draw(true);
  });
  if (!og) setTimeout(() => { if (!said) { said = true; writeText(e, words); e.street_say(); wake(); } }, still ? 0 : 1600);
}

{
  const io = new IntersectionObserver((es) => {
    if (!es.some((x) => x.isIntersecting)) return;
    io.disconnect();
    import('./demo/index.js').then((m) => m.startDemos({ still })).catch(fail('demos'));
  }, { rootMargin: '800px 0px' });
  io.observe($('#demo')); io.observe($('#ai'));
}

async function catStart() {
  const e = await pixels();
  const c = $('#cat'), W = 40, H = 36;
  const t0 = now(), t = () => now() - t0 + 1000;
  e.kitty_new(W, H, t());
  const view = cellCanvas(c, W, H);
  let on = false, last = 0, px = -1, py = -1;
  const at = (ev) => { const r = c.getBoundingClientRect(); return [Math.floor(((ev.clientX - r.left) / r.width) * W), Math.floor(((ev.clientY - r.top) / r.height) * H)]; };
  const draw = () => { e.kitty_look(px, py, isLight() ? 0 : 1); view.put(e, e.kitty_frame(t())); };
  c.addEventListener('pointermove', (ev) => {
    const [x, y] = at(ev);
    if (e.kitty_near(x, y) && px >= 0) e.kitty_stroke(Math.hypot(x - px, y - py), t());
    px = x; py = y;
  });
  c.addEventListener('pointerleave', () => { px = py = -1; });
  c.addEventListener('click', (ev) => {
    const [x, y] = at(ev);
    if (!e.kitty_hit(x, y)) return;
    e.kitty_order(CATS[Math.floor(Math.random() * CATS.length)], t());
    e.kitty_stroke(6, t());
  });
  const loop = () => { if (!on) return; if (now() - last > 1 / 10) { last = now(); draw(); } requestAnimationFrame(loop); };
  new IntersectionObserver((es) => { on = es[0].isIntersecting && !still; if (on) requestAnimationFrame(loop); else draw(); }).observe(c);
  themeWatchers.push(draw);
  draw();
}

const SHOW = [[ACT.JUGGLE, 'juggles'], [ACT.GUITAR, 'plays'], [ACT.MAGIC, 'does magic'], [ACT.PAINT, 'paints'], [ACT.BUBBLES, 'blows bubbles'],
  [ACT.PLANE, 'flies a plane'], [ACT.DANCE, 'dances'], [ACT.READ, 'reads'], [ACT.PHOTO, 'takes a photo'], [ACT.COFFEE, 'has coffee']];
const CHIP = ['juggles', 'plays', 'magic', 'paints', 'bubbles', 'plane', 'dances', 'reads', 'photo', 'coffee'];
async function showStart() {
  const e = await pixels();
  const stage = $('#show'), c = $('#show-canvas'), say = $('#show-say'), pick = $('#show-pick');
  const W = 88, H = 66, FH = 60;
  c.width = W; c.height = H;
  const ctx = c.getContext('2d'), img = ctx.createImageData(W, FH);
  let k = 0, start = now(), len = 6, jump = -9, on = false, last = 0;
  const buttons = SHOW.map(([act, label], i) => {
    const b = document.createElement('button');
    const words = () => { b.textContent = t(CHIP[i]); b.title = t(`Leafy ${label}`); };
    words(); onLang(words);
    b.addEventListener('click', () => choose(i));
    pick.append(b);
    return b;
  });
  function choose(i) {
    k = (i + SHOW.length) % SHOW.length; start = now(); len = Math.max(4, e.pose_time(SHOW[k][0]) || 6);
    buttons.forEach((b, j) => b.setAttribute('aria-pressed', String(j === k)));
    say.textContent = t(`Leafy ${SHOW[k][1]}`);
    draw();
  }
  onLang(() => { say.textContent = t(`Leafy ${SHOW[k][1]}`); });
  stage.addEventListener('click', () => { jump = now(); });
  function draw() {
    const tt = now(), a = tt - start;
    if (!still && a > len + 0.8) { choose(k + 1); return; }
    const jumping = tt - jump < 0.7, lift = jumping ? Math.round(Math.sin(((tt - jump) / 0.7) * Math.PI) * 6) : 0;
    const p = jumping ? e.pose_frame(POSE.JOY, tt - jump, tt, isLight() ? 1 : 0, W, FH) : e.pose_frame(SHOW[k][0], Math.min(a, len), tt, isLight() ? 1 : 0, W, FH);
    img.data.set(new Uint8ClampedArray(e.memory.buffer, p, W * FH * 4));
    ctx.clearRect(0, 0, W, H);
    ctx.putImageData(img, 0, -lift);
    const ink = isLight() ? 'rgba(23,24,28,' : 'rgba(236,232,223,';
    ctx.fillStyle = ink + '.12)'; ctx.fillRect(0, FH - 1, W, 1);
    const sw = 9 - Math.round(lift / 2);
    ctx.fillStyle = ink + '.22)'; ctx.fillRect(W / 2 - sw / 2 - 1, FH - 1, sw, 1); ctx.fillRect(W / 2 - sw / 2 + 1, FH, sw - 4, 1);
  }
  const loop = () => { if (!on) return; if (now() - last > 1 / 12) { last = now(); draw(); } requestAnimationFrame(loop); };
  new IntersectionObserver((es) => { on = es[0].isIntersecting && !still; if (on) requestAnimationFrame(loop); else draw(); }).observe(stage);
  themeWatchers.push(draw);
  choose(0);

  figuresStart(e, $$('.scenes canvas'), $('.scenes'));
}

function figuresStart(e, canvases, watch) {
  const items = canvases.map((cv) => {
    const kind = +cv.dataset.fig, w = e.fig_w(kind), h = e.fig_h(kind);
    const it = { kind, view: cellCanvas(cv, w, h), w, h, hover: -1, t0: now() - Math.random() * 5 };
    cv.style.width = w * 3 + 'px'; cv.style.height = h * 3 + 'px';
    const host = cv.closest('figure, .tile') || cv;
    host.addEventListener('pointerenter', () => { it.hover = now(); });
    host.addEventListener('pointerleave', () => { it.hover = -1; });
    return it;
  });
  const draw = () => {
    const tt = now(), light = isLight() ? 1 : 0;
    for (const it of items) it.view.put(e, e.fig_frame(it.kind, tt - it.t0, it.hover < 0 ? -1 : tt - it.hover, light, -1, -1));
  };
  let on = false, last = 0;
  const loop = () => { if (!on) return; if (now() - last > 1 / 12) { last = now(); draw(); } requestAnimationFrame(loop); };
  new IntersectionObserver((es) => { on = es.some((x) => x.isIntersecting) && !still; if (on) requestAnimationFrame(loop); else draw(); }).observe(watch);
  themeWatchers.push(draw);
  draw();
}

const KINDS = {
  blue: 'docx docm dotx dotm doc dot odt ott fodt rtf',
  green: 'xlsx xlsm xltx xltm xlsb xls ods ots fods csv tsv',
  yellow: 'pptx pptm ppsx ppsm potx potm ppt pps pot odp otp fodp',
  red: 'pdf djvu xps epub fb2 mobi azw3 cbz cbr cb7 cbt html',
  'ink-2': 'md txt log rst org adoc tex srt vtt json xml yaml toml ini eml ipynb png jpg tiff webp svg gif bmp',
};
const all = Object.entries(KINDS).flatMap(([c, s]) => s.split(' ').map((x) => [x, c]));
const fmtCount = () => { const c = $('#fmt-count'); if (c) c.textContent = all.length; };
fmtCount(); onLang(fmtCount);
{
  const wall = $('#wall');
  const shuffled = all.map((v, i) => [v, (Math.sin(i * 12.9898) * 43758.5453) % 1]).sort((a, b) => a[1] - b[1]).map((v) => v[0]);
  for (let r = 0; r < 3; r++) {
    const row = document.createElement('div');
    row.className = 'row' + (r % 2 ? ' back' : '');
    const part = shuffled.filter((_, i) => i % 3 === r);
    for (let copy = 0; copy < 2; copy++) for (const [x, c] of part) {
      const s = document.createElement('span');
      s.className = 'chip-f'; s.textContent = '.' + x; s.style.setProperty('--c', `var(--${c})`);
      s.translate = false;
      if (copy) s.setAttribute('aria-hidden', 'true');
      row.append(s);
    }
    wall.append(row);
    requestAnimationFrame(() => row.style.setProperty('--dur', (row.scrollWidth / 2 / (22 + r * 6)).toFixed(1) + 's'));
  }
  new IntersectionObserver((es) => wall.classList.toggle('away', !es[0].isIntersecting)).observe(wall);
}

async function endStart() {
  const e = await pixels();
  const cv = $('#end'), bye = $('#bye'), C = 4, W = 64, H = 52, LW = 22, LH = 36;
  cv.width = W; cv.height = H; cv.style.width = W * C + 'px'; cv.style.height = H * C + 'px';
  const ctx = cv.getContext('2d'), me = document.createElement('canvas');
  me.width = LW; me.height = LH;
  const mctx = me.getContext('2d'), img = mctx.createImageData(LW, LH);
  const PILE = [[6, 50, 0], [9, 46, 1], [5, 50, 3], [8, 47, 0], [6, 49, 2], [9, 46, 0]];
  const TAB = ['--blue', '--green', '--yellow', '--red'];
  let t0 = now(), joy = -9, on = false, last = 0, said = false;
  const css = (n) => getComputedStyle(document.documentElement).getPropertyValue(n).trim();
  const draw = () => {
    const tt = now(), light = isLight(), page = light ? '#ffffff' : css('--ink-2'), edge = light ? css('--ink-3') || '#a9a49a' : css('--bg');
    const shade = light ? '#e4e0d6' : css('--rule');
    ctx.clearRect(0, 0, W, H);
    PILE.forEach(([x, w, tab], i) => {
      const y = H - (i + 1) * 3;
      ctx.fillStyle = edge; ctx.fillRect(x - 1, y, w + 2, 3);
      ctx.fillStyle = page; ctx.fillRect(x, y, w, 2);
      ctx.fillStyle = shade; ctx.fillRect(x, y + 1, w, 1);
      if (tab) { ctx.fillStyle = css(TAB[tab]); ctx.fillRect(x + w - 6 - i % 3 * 4, y - 1, 3, 2); }
    });
    const top = H - PILE.length * 3;
    const a = tt - t0, happy = tt - joy < 1.2;
    const p = e.pose_frame(happy ? POSE.JOY : POSE.WAVE, happy ? tt - joy : a, tt, light ? 1 : 0, LW, LH);
    img.data.set(new Uint8ClampedArray(e.memory.buffer, p, LW * LH * 4));
    mctx.putImageData(img, 0, 0);
    ctx.drawImage(me, 24, top - LH + 1);
  };
  const loop = () => { if (!on) return; if (now() - last > 1 / 10) { last = now(); draw(); } requestAnimationFrame(loop); };
  new IntersectionObserver(([x]) => {
    on = x.isIntersecting && !still;
    if (x.isIntersecting && !said) { said = true; t0 = now(); setTimeout(() => bye.classList.add('on'), 400); setTimeout(() => bye.classList.remove('on'), 4200); }
    if (on) requestAnimationFrame(loop); else draw();
  }, { threshold: .6 }).observe(cv);
  cv.addEventListener('click', () => { joy = now(); bye.classList.add('on'); clearTimeout(cv.hide); cv.hide = setTimeout(() => bye.classList.remove('on'), 2600); });
  themeWatchers.push(draw);
  draw();
}

function slidersStart() {
  for (const [sel, attr] of [['#demo .tabs', 'aria-selected'], ['.theme-switch', 'aria-checked'], ['#show-pick', 'aria-pressed']]) {
    const box = $(sel);
    if (!box) continue;
    box.classList.add('slider');
    const knob = document.createElement('i');
    knob.className = 'knob';
    box.prepend(knob);
    let first = true;
    const place = () => {
      const b = box.querySelector(`[${attr}="true"]`);
      if (!b) return;
      if (first) knob.style.transition = 'none';
      knob.style.width = b.offsetWidth + 'px'; knob.style.height = b.offsetHeight + 'px';
      knob.style.transform = `translate(${b.offsetLeft}px, ${b.offsetTop}px)`;
      if (first) { knob.offsetWidth; knob.style.transition = ''; first = false; }
    };
    new MutationObserver(place).observe(box, { subtree: true, attributes: true, attributeFilter: [attr], childList: true });
    new ResizeObserver(place).observe(box);
    place();
  }
}

const HELLO = ['Hello', 'Привет', 'Сәлем', 'Привіт', 'Salom', 'Merhaba', 'Hallo', 'Bonjour', 'Hola', 'Olá', 'Ciao', 'Cześć', '你好', 'こんにちは', '안녕하세요'];
const THEME_NAME = { light: 'Light', dark: 'Dark', black: 'Black', paper: 'Sepia', coffee: 'Dark sepia', ice: 'Blue', midnight: 'Dark blue', contrast: 'High contrast' };
const THEMES = [
  ['light', 0xf6f6f7, 0xffffff, 0xd9dadd, 0x62656c, 0xe4e5e8], ['dark', 0x1a1b1e, 0x222327, 0x3c3f45, 0x9da1a9, 0x131416],
  ['black', 0x000000, 0x0c0c0c, 0x2a2a2a, 0x8a8a8a, 0x000000], ['paper', 0xf5edde, 0xfcf7ec, 0xdacdb2, 0x6b5d45, 0xe5d9c1],
  ['coffee', 0x1a1411, 0x231b17, 0x443630, 0xae9a8a, 0x120d0b], ['ice', 0xedf2f8, 0xfafdff, 0xc8d5e2, 0x526373, 0xd5dfe9],
  ['midnight', 0x0a1022, 0x111932, 0x2b3862, 0x93a1c9, 0x060a17], ['contrast', 0x000000, 0x000000, 0x8f8f8f, 0xe4e4e4, 0x000000],
];
function moreStart() {
  const hex = (n) => '#' + n.toString(16).padStart(6, '0');
  const mini = $('#mini'), name = $('#mini-name'), hello = $('#hello');
  let ti = 0;
  const theme = (i) => {
    const [n, m0, m1, m3, m5, m8] = THEMES[i];
    for (const [k, v] of [['--m0', m0], ['--m1', m1], ['--m3', m3], ['--m5', m5], ['--m8', m8]]) mini.style.setProperty(k, hex(v));
    name.textContent = t(THEME_NAME[n] || n);
  };
  theme(0);
  let li = 0, shown = HELLO[0].length, wantUp = false, hold = 0;
  let on = false, last = 0, tlast = 0;
  const step = () => {
    const word = [...HELLO[li]];
    if (hold > 0) hold--;
    else if (wantUp) { shown++; if (shown >= word.length) { wantUp = false; hold = 14; } }
    else { shown--; if (shown <= 0) { li = (li + 1) % HELLO.length; wantUp = true; hold = 2; } }
    hello.textContent = [...HELLO[li]].slice(0, Math.max(0, shown)).join('') || ' ';
  };
  const loop = (n) => {
    if (!on) return;
    if (n - last > 110) { last = n; step(); }
    if (n - tlast > 1800) { tlast = n; ti = (ti + 1) % THEMES.length; theme(ti); }
    requestAnimationFrame(loop);
  };
  hold = 14;
  if (!still) new IntersectionObserver((es) => { on = es.some((x) => x.isIntersecting); if (on) requestAnimationFrame(loop); }).observe($('.bento'));
  pixels().then((e) => figuresStart(e, [$('.lifebuoy')], $('.lifebuoy'))).catch(fail('lifebuoy'));
}

const rise = $$('.section-head, .tabs, .facts, .ways, .show, .tile, .dl, .dl-head');
rise.forEach((el) => el.classList.add('rise'));
const seen = new IntersectionObserver((es) => { for (const x of es) if (x.isIntersecting) { x.target.classList.add('seen'); seen.unobserve(x.target); } }, { rootMargin: '0px 0px -8% 0px' });
rise.forEach((el) => seen.observe(el));

streetStart().catch(fail('street'));
catStart().catch(fail('cat'));
showStart().catch(fail('leafy'));
slidersStart();
endStart().catch(fail('end'));
onLang(() => { const p = $('.foot-line > p'); if (!p) return; p.querySelectorAll('.copy').forEach((x) => x.remove()); p.innerHTML = p.innerHTML.replace('©', '<svg class="copy" viewBox="0 0 24 24" aria-hidden="true"><circle cx="12" cy="12" r="9.5"/><path d="M14.6 9.2a4 4 0 1 0 0 5.6"/></svg><span class="vh">©</span>'); });
mountFont();
i18nStart().catch(fail('language'));
moreStart();
