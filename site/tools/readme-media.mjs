import { mkdirSync, rmSync, readdirSync, writeFileSync, existsSync } from 'node:fs';
import { resolve } from 'node:path';
import { execFileSync } from 'node:child_process';

const { chromium } = await import(process.env.PLAYWRIGHT || 'playwright');
const base = (process.argv[2] || 'http://localhost:5180').replace(/\/$/, '');
const only = process.argv[3] || 'all';
const out = resolve(import.meta.dirname, '../../.github/assets');
const tmp = resolve(out, '.raw');
mkdirSync(out, { recursive: true });

const browser = await chromium.launch(process.env.CHROME ? { executablePath: process.env.CHROME, args: ['--use-angle=swiftshader', '--enable-unsafe-swiftshader'] } : {});

function webp(png, to) {
  execFileSync('python3', ['-c', 'import sys; from PIL import Image; Image.open(sys.argv[1]).save(sys.argv[2], "WEBP", lossless=True, method=6, quality=100)', png, to]);
}

async function page({ w, h, theme, clock, scale = 2, still }) {
  const ctx = await browser.newContext({
    viewport: { width: w, height: h }, deviceScaleFactor: scale, colorScheme: theme, locale: 'en-US', timezoneId: 'Europe/Berlin',
    reducedMotion: still ? 'reduce' : 'no-preference',
  });
  await ctx.addInitScript((t) => { try { localStorage.setItem('docs-lang', 'en'); localStorage.setItem('docs-theme', t); } catch {} }, theme);
  const p = await ctx.newPage();
  if (clock) await p.clock.install({ time: new Date(clock) });
  return { ctx, p };
}

const css = (p, text) => p.addStyleTag({ content: text });

async function banner(theme) {
  const dark = theme === 'dark';
  const { ctx, p } = await page({ w: 1280, h: 520, theme, clock: dark ? '2026-06-20T23:10:00+02:00' : '2026-06-20T15:30:00+02:00' });
  await p.goto(base + '/?og');
  await p.waitForTimeout(2500);
  await css(p, `
    .bar, .hero-text, .hero-foot, .hero::after, .skip { display: none !important; }
    html, body { overflow: hidden !important; }
    .hero { min-height: 520px !important; height: 520px !important; }
    #bn { position: fixed; left: 48px; top: 48px; bottom: 48px; width: 560px; z-index: 50; display: flex; flex-direction: column; justify-content: center;
      padding: 0 48px; background: ${dark ? '#1c1d23' : '#fbf9f4'}; color: ${dark ? '#ece8df' : '#17181c'};
      clip-path: polygon(0 8px, 8px 8px, 8px 0, calc(100% - 8px) 0, calc(100% - 8px) 8px, 100% 8px, 100% calc(100% - 8px), calc(100% - 8px) calc(100% - 8px), calc(100% - 8px) 100%, 8px 100%, 8px calc(100% - 8px), 0 calc(100% - 8px)); }
    #bn .brand { display: flex; align-items: center; gap: 12px; font: 700 28px/1 Onest, sans-serif; margin-bottom: 26px; }
    #bn .brand img { width: 44px; height: 44px; }
    #bn h1 { font: 700 54px/1.05 Onest, sans-serif; letter-spacing: -.025em; margin: 0 0 24px; }
    #bn p { font: 500 20px/1.45 Onest, sans-serif; margin: 0 0 8px; color: ${dark ? '#b9b6ae' : '#3d4049'}; }
    #bn p.free { color: inherit; font-weight: 600; }
    #bn p.free b { display: inline-block; width: 11px; height: 11px; background: #1fb85f; margin-right: 10px; }
  `);
  await p.evaluate(() => {
    const d = document.createElement('div'); d.id = 'bn';
    d.innerHTML = '<div class="brand"><img src="/logo.svg" alt=""><span>Docs</span></div><h1>Every office file.<br>One small app.</h1>' +
      '<p>Word · Excel · PowerPoint · PDF · EPUB · DjVu</p><p class="free"><b></b>free and open source</p><p>Linux · Windows · macOS</p>';
    document.body.append(d); scrollTo(0, 0);
  });
  await p.waitForTimeout(600);
  const png = resolve(tmp, `banner-${theme}.png`);
  await p.screenshot({ path: png });
  webp(png, resolve(out, `banner-${theme}.webp`));
  await ctx.close();
}

async function card(name, selector, theme, fix = '', still = true, clear = false) {
  const { ctx, p } = await page({ w: 1200, h: 900, theme, clock: '2026-06-20T15:30:00+02:00', still });
  await p.goto(base + '/?og');
  await p.waitForTimeout(1500);
  await css(p, `.bar { display: none !important; } ${fix}`);
  const el = p.locator(selector).first();
  await el.scrollIntoViewIfNeeded();
  await p.waitForTimeout(3500);
  const png = resolve(tmp, `${name}-${theme}.png`);
  await el.screenshot({ path: png, omitBackground: clear });
  webp(png, resolve(out, `${name}-${theme}.webp`));
  await ctx.close();
}

async function record(theme) {
  const { ctx, p } = await page({ w: 1200, h: 840, theme, scale: 2 });
  await p.goto(base + '/');
  await css(p, `
    body > *:not(main), main > section:not(#demo), #demo .section-head, #demo .facts, .bar, .skip { display: none !important; }
    #demo { padding: 28px 40px 24px !important; margin: 0 !important; }
    html, body { overflow: hidden !important; }
  `);
  await p.evaluate(() => scrollTo(0, 0));
  const dir = resolve(tmp, `frames-${theme}`);
  rmSync(dir, { recursive: true, force: true });
  mkdirSync(dir, { recursive: true });
  const cdp = await ctx.newCDPSession(p);
  const frames = [];
  let busy = Promise.resolve();
  cdp.on('Page.screencastFrame', (f) => {
    const name = `${String(frames.length).padStart(5, '0')}.png`;
    frames.push({ name, t: f.metadata.timestamp });
    writeFileSync(resolve(dir, name), Buffer.from(f.data, 'base64'));
    busy = busy.then(() => cdp.send('Page.screencastFrameAck', { sessionId: f.sessionId }).catch(() => {}));
  });
  await cdp.send('Page.startScreencast', { format: 'png', maxWidth: 2400, maxHeight: 1680, everyNthFrame: 1 });
  const tabs = ['t-xlsx', 't-pptx', 't-pdf', 't-docx'];
  for (const id of tabs) {
    await p.waitForFunction((x) => document.getElementById(x)?.getAttribute('aria-selected') === 'true', id, { timeout: 120000 });
  }
  const end = Date.now() / 1000;
  await cdp.send('Page.stopScreencast');
  await busy;
  await ctx.close();
  const list = frames.map((f, i) => `file '${resolve(dir, f.name)}'\nduration ${Math.max(0.001, (i + 1 < frames.length ? frames[i + 1].t : end) - f.t).toFixed(4)}`);
  list.push(`file '${resolve(dir, frames.at(-1).name)}'`);
  const txt = resolve(tmp, `frames-${theme}.txt`);
  writeFileSync(txt, list.join('\n') + '\n');
  return { txt, sec: end - frames[0].t, count: frames.length };
}

if (only === 'all' || only === 'pictures') {
  rmSync(tmp, { recursive: true, force: true });
  mkdirSync(tmp, { recursive: true });
  for (const theme of ['light', 'dark']) {
    await banner(theme);
    await card('ai', '#ai-stage', theme, 'html, body, main, section, #ai, #ai-stage, #ai-root { background: transparent !important; } #ai-stage { padding: 28px 36px 44px !important; }', true, true);
    await card('leafy', '#leafy', theme, '#leafy { padding-top: 72px !important; padding-bottom: 72px !important; }');
    await card('formats', '#formats', theme, '#formats { padding-top: 72px !important; padding-bottom: 72px !important; }', false);
    await card('details', '.more', theme, '.more { padding-top: 56px !important; padding-bottom: 56px !important; }');
    console.log('pictures', theme);
  }
}

if (only === 'all' || only === 'video') {
  mkdirSync(tmp, { recursive: true });
  for (const theme of ['light', 'dark']) {
    const { txt, sec, count } = await record(theme);
    const input = ['-y', '-loglevel', 'error', '-f', 'concat', '-safe', '0', '-i', txt, '-an'];
    execFileSync('ffmpeg', [...input, '-vf', 'fps=30,scale=1920:-2:flags=lanczos,format=yuv420p', '-c:v', 'libvpx-vp9', '-b:v', '0', '-crf', '30',
      '-row-mt', '1', '-deadline', 'good', '-cpu-used', '1', '-tile-columns', '2', resolve(out, `demo-${theme}.webm`)]);
    execFileSync('ffmpeg', [...input, '-vf', 'fps=15,scale=1200:-2:flags=lanczos', '-c:v', 'libwebp_anim', '-quality', '80', '-compression_level', '6',
      '-loop', '0', resolve(out, `demo-${theme}.webp`)]);
    console.log('video', theme, sec.toFixed(1) + ' s', count + ' frames');
  }
}

await browser.close();
if (existsSync(tmp) && !process.env.KEEP) rmSync(tmp, { recursive: true, force: true });
console.log(readdirSync(out).join(' '));
