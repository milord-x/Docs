import { mkdirSync } from 'node:fs';
import { resolve } from 'node:path';
import { LANGS, pathFor } from '../src/i18n-core.js';

const { chromium } = await import(process.env.PLAYWRIGHT || 'playwright');
const base = (process.argv[2] || 'http://localhost:5180').replace(/\/$/, '');
const out = resolve(import.meta.dirname, '../public/og');
mkdirSync(out, { recursive: true });

const CSS = `
  .bar, .hero-text, .hero-foot, .hero::after, .skip { display: none !important; }
  html, body { overflow: hidden !important; }
  .hero { min-height: 630px !important; height: 630px !important; }
  #og { position: fixed; left: 44px; top: 44px; bottom: 44px; width: 780px; z-index: 50; display: flex; flex-direction: column; justify-content: center;
    padding: 0 60px; background: #fbf9f4; color: #17181c; clip-path: polygon(0 8px, 8px 8px, 8px 0, calc(100% - 8px) 0, calc(100% - 8px) 8px, 100% 8px,
    100% calc(100% - 8px), calc(100% - 8px) calc(100% - 8px), calc(100% - 8px) 100%, 8px 100%, 8px calc(100% - 8px), 0 calc(100% - 8px)); }
  #og .brand { display: flex; align-items: center; gap: 14px; font: 700 40px/1 Onest, sans-serif; margin-bottom: 36px; }
  #og .brand img { width: 64px; height: 64px; }
  #og h1 { font: 700 76px/1.04 Onest, sans-serif; margin: 0 0 34px; letter-spacing: -.025em; text-wrap: balance; }
  #og .what { font: 500 31px/1.3 Onest, sans-serif; color: #3d4049; margin: 0 0 10px; }
  #og .free { font: 700 31px/1.3 Onest, sans-serif; color: #17181c; margin: 0 0 10px; }
  #og .sys { margin: 0; }
  #og .free b { display: inline-block; width: 18px; height: 18px; background: #1fb85f; margin-right: 10px; }
  :lang(zh) #og h1, :lang(ja) #og h1, :lang(ko) #og h1 { font: 700 70px/1.2 Onest, system-ui, sans-serif; letter-spacing: 0; word-break: keep-all; }
`;

const browser = await chromium.launch(process.env.CHROME ? { executablePath: process.env.CHROME } : {});
for (const [lang] of LANGS) {
  const ctx = await browser.newContext({ viewport: { width: 1200, height: 630 }, deviceScaleFactor: 1, colorScheme: 'light', locale: lang, timezoneId: 'Europe/Berlin' });
  await ctx.addInitScript((l) => { try { localStorage.setItem('docs-lang', l); localStorage.setItem('docs-theme', 'light'); } catch {} }, lang);
  const page = await ctx.newPage();
  await page.clock.install({ time: new Date('2026-06-20T16:00:00+02:00') });
  await page.goto(base + pathFor(lang, '') + '?og');
  await page.waitForTimeout(2500);
  await page.evaluate((css) => {
    const s = document.createElement('style'); s.textContent = css; document.head.append(s);
    const h1 = document.querySelector('.hero h1').innerHTML;
    const tag = document.querySelector('.hero .tag').textContent.split('·').slice(1).join('·').trim();
    const d = document.createElement('div'); d.id = 'og';
    d.innerHTML = `<div class="brand"><img src="/logo.svg" alt=""><span>Docs</span></div><h1>${h1}</h1>
      <p class="what">Word · Excel · PowerPoint · PDF</p><p class="free"><b></b>${tag}</p><p class="what sys">Linux · Windows · macOS</p>`;
    document.body.append(d); scrollTo(0, 0);
    const h = d.querySelector('h1');
    d.style.justifyContent = 'flex-start';
    const room = d.clientHeight - 24;
    const over = () => { const last = d.lastElementChild.getBoundingClientRect(), first = d.firstElementChild.getBoundingClientRect(); return last.bottom - first.top > room || h.scrollWidth > h.clientWidth + 1; };
    for (let px = parseFloat(getComputedStyle(h).fontSize); over() && px > 40; px -= 2) h.style.fontSize = px - 2 + 'px';
    d.style.justifyContent = '';
  }, CSS);
  await page.waitForTimeout(600);
  await page.screenshot({ path: resolve(out, lang + '.png') });
  console.log(lang);
  await ctx.close();
}
await browser.close();
