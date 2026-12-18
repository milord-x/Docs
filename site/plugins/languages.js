import { readFileSync, writeFileSync, mkdirSync, existsSync } from 'node:fs';
import { resolve, dirname } from 'node:path';
import { parseHTML } from 'linkedom';
import { LANGS, TEXT, ATTRS, pathFor } from '../src/i18n-core.js';

const PAGES = [['', 'index.html'], ['faq', 'faq.html'], ['privacy', 'privacy.html'], ['license', 'license.html']];
const LOCALE = { en: 'en_US', ru: 'ru_RU', kk: 'kk_KZ', uk: 'uk_UA', uz: 'uz_UZ', tr: 'tr_TR', de: 'de_DE', fr: 'fr_FR', es: 'es_ES',
  pt: 'pt_BR', it: 'it_IT', pl: 'pl_PL', zh: 'zh_CN', ja: 'ja_JP', ko: 'ko_KR' };

function siteUrl() {
  const u = process.env.SITE_URL || (process.env.VERCEL_PROJECT_PRODUCTION_URL && 'https://' + process.env.VERCEL_PROJECT_PRODUCTION_URL) || '';
  return u.replace(/\/+$/, '');
}

const SEND = `(function(){try{var L=${JSON.stringify(LANGS.map(([c]) => c))},c=localStorage.getItem('docs-lang');` +
  `if(!c){var n=navigator.languages||[navigator.language||'en'];for(var i=0;i<n.length;i++){var x=String(n[i]).toLowerCase().split('-')[0];if(L.indexOf(x)>=0){c=x;break}}}` +
  `if(c&&c!=='en'&&L.indexOf(c)>=0&&!/bot|crawl|spider|slurp|preview|lighthouse/i.test(navigator.userAgent)){` +
  `var p=location.pathname.replace(/^\\/+|\\.html$/g,'').replace(/^index$/,'');location.replace('/'+c+(p?'/'+p:'')+location.search+location.hash)}}catch(e){}})();`;

function strip(el) {
  const c = el.cloneNode(true);
  for (const n of [...c.childNodes]) if (n.nodeType === 1 && n.localName === 'svg') n.remove();
  return c.innerHTML.trim();
}

function translate(document, dict, missing) {
  const t = (en) => { if (dict[en]) return dict[en]; missing.add(en); return en; };
  for (const el of document.querySelectorAll(TEXT)) {
    const en = strip(el);
    if (!en) continue;
    const s = t(en);
    if (s === en) continue;
    for (const n of [...el.childNodes]) if (!(n.nodeType === 1 && n.localName === 'svg')) n.remove();
    el.insertAdjacentHTML('beforeend', s);
  }
  for (const el of document.querySelectorAll(ATTRS.map((a) => `[${a}]`).join(', '))) {
    if (el.closest('#demo-root, #ai-root')) continue;
    for (const a of ATTRS) if (el.hasAttribute(a)) el.setAttribute(a, t(el.getAttribute(a)));
  }
  document.title = t(document.title);
  const d = document.querySelector('meta[name="description"]');
  if (d) d.setAttribute('content', t(d.getAttribute('content')));
}

function localLinks(document, lang) {
  for (const a of document.querySelectorAll('a[href^="/"]')) {
    const m = /^\/(privacy|license|faq)?(#.*)?$/.exec(a.getAttribute('href'));
    if (m) a.setAttribute('href', pathFor(lang, m[1] || '') + (m[2] || ''));
  }
}

function meta(head, attr, key, value) {
  const el = head.ownerDocument.createElement('meta');
  el.setAttribute(attr, key); el.setAttribute('content', value);
  head.append(el);
}

function seoHead(document, { lang, page, site, version }) {
  const head = document.head;
  for (const el of head.querySelectorAll('link[rel="canonical"], link[rel="alternate"][hreflang], meta[property^="og:"], meta[name^="twitter:"], script[type="application/ld+json"]')) el.remove();
  const abs = (p) => site + p;
  const og = abs(`/og/${lang}.png?v=2`);
  const url = abs(pathFor(lang, page));
  const title = document.title, desc = head.querySelector('meta[name="description"]')?.getAttribute('content') || '';
  if (site) {
    const l = document.createElement('link'); l.rel = 'canonical'; l.href = url; head.append(l);
    for (const [c] of LANGS) { const a = document.createElement('link'); a.rel = 'alternate'; a.setAttribute('hreflang', c); a.href = abs(pathFor(c, page)); head.append(a); }
    const x = document.createElement('link'); x.rel = 'alternate'; x.setAttribute('hreflang', 'x-default'); x.href = abs(pathFor('en', page)); head.append(x);
  }
  meta(head, 'property', 'og:type', page ? 'article' : 'website');
  meta(head, 'property', 'og:site_name', 'Docs');
  meta(head, 'property', 'og:title', title);
  meta(head, 'property', 'og:description', desc);
  if (site) meta(head, 'property', 'og:url', url);
  meta(head, 'property', 'og:image', og);
  meta(head, 'property', 'og:image:width', '1200');
  meta(head, 'property', 'og:image:height', '630');
  meta(head, 'property', 'og:image:alt', title);
  meta(head, 'property', 'og:locale', LOCALE[lang]);
  for (const [c] of LANGS) if (c !== lang) meta(head, 'property', 'og:locale:alternate', LOCALE[c]);
  meta(head, 'name', 'twitter:card', 'summary_large_image');
  meta(head, 'name', 'twitter:title', title);
  meta(head, 'name', 'twitter:description', desc);
  meta(head, 'name', 'twitter:image', og);

  if (page === 'faq') {
    const mainEntity = [...document.querySelectorAll('.sheet-doc > section[id]')].map((sec) => ({
      '@type': 'Question', name: sec.querySelector('h2').textContent.trim(),
      acceptedAnswer: { '@type': 'Answer', text: sec.querySelector('p').textContent.trim() },
    }));
    const s = document.createElement('script'); s.type = 'application/ld+json';
    s.textContent = JSON.stringify({ '@context': 'https://schema.org', '@type': 'FAQPage', '@id': url + '#faq', url, inLanguage: lang, mainEntity }).replace(/</g, '\\u003c');
    head.append(s);
    return;
  }
  if (page) return;
  const repo = 'https://github.com/milord-x/Docs';
  const graph = [
    { '@type': 'WebSite', '@id': abs('/#site'), url: abs('/'), name: 'Docs', inLanguage: lang },
    {
      '@type': 'SoftwareApplication', '@id': abs('/#app'), name: 'Docs', url: url, description: desc,
      applicationCategory: 'BusinessApplication', applicationSubCategory: 'Office suite',
      operatingSystem: 'Linux, Windows 10, Windows 11, macOS', softwareVersion: version,
      offers: { '@type': 'Offer', price: '0', priceCurrency: 'USD' },
      license: 'https://www.gnu.org/licenses/agpl-3.0.html', isAccessibleForFree: true,
      downloadUrl: abs(pathFor(lang, '') + '#download'), installUrl: abs(pathFor(lang, '') + '#download'),
      screenshot: og, image: abs('/icon-512.png'),
      inLanguage: LANGS.map(([c]) => c), author: { '@type': 'Person', name: 'milord-x', url: repo },
      fileFormat: ['application/pdf', 'application/vnd.openxmlformats-officedocument.wordprocessingml.document',
        'application/vnd.openxmlformats-officedocument.spreadsheetml.sheet', 'application/vnd.openxmlformats-officedocument.presentationml.presentation',
        'application/vnd.oasis.opendocument.text', 'application/epub+zip', 'image/vnd.djvu', 'text/markdown'],
    },
  ];
  const s = document.createElement('script'); s.type = 'application/ld+json';
  s.textContent = JSON.stringify({ '@context': 'https://schema.org', '@graph': graph }).replace(/</g, '\\u003c');
  head.append(s);
}

export default function languages({ root, version }) {
  let out;
  return {
    name: 'docs-languages',
    apply: 'build',
    configResolved(c) { out = resolve(c.root, c.build.outDir); },
    closeBundle() {
      const site = siteUrl();
      if (!site) this.warn('SITE_URL is not set: canonical addresses, hreflang and the sitemap are left out');
      const urls = [];
      for (const [page, file] of PAGES) {
        const source = readFileSync(resolve(out, file), 'utf8');
        for (const [lang] of LANGS) {
          const dict = lang === 'en' ? {} : JSON.parse(readFileSync(resolve(root, 'src/i18n', lang + '.json'), 'utf8'));
          const { document } = parseHTML(source);
          const missing = new Set();
          if (lang !== 'en') translate(document, dict, missing);
          document.documentElement.setAttribute('lang', lang);
          document.documentElement.dataset.pre = lang;
          localLinks(document, lang);
          seoHead(document, { lang, page, site, version });
          if (lang === 'en') {
            const s = document.createElement('script'); s.setAttribute('src', '/lang.js');
            const cs = document.head.querySelector('meta[charset]');
            if (cs) cs.after(s); else document.head.prepend(s);
          }
          if (missing.size) this.warn(`${lang}/${file}: ${missing.size} strings without translation, e.g. ${JSON.stringify([...missing][0]).slice(0, 80)}`);
          const to = lang === 'en' ? resolve(out, file) : resolve(out, lang, file);
          mkdirSync(dirname(to), { recursive: true });
          writeFileSync(to, '<!doctype html>\n' + document.documentElement.outerHTML);
          urls.push({ lang, page });
        }
      }
      if (site) {
        const day = new Date().toISOString().slice(0, 10);
        const xml = ['<?xml version="1.0" encoding="UTF-8"?>', '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9" xmlns:xhtml="http://www.w3.org/1999/xhtml">'];
        for (const { lang, page } of urls) {
          xml.push(`  <url><loc>${site}${pathFor(lang, page)}</loc><lastmod>${day}</lastmod><priority>${page ? '0.3' : lang === 'en' ? '1.0' : '0.9'}</priority>`);
          for (const [c] of LANGS) xml.push(`    <xhtml:link rel="alternate" hreflang="${c}" href="${site}${pathFor(c, page)}"/>`);
          xml.push(`    <xhtml:link rel="alternate" hreflang="x-default" href="${site}${pathFor('en', page)}"/>`, '  </url>');
        }
        xml.push('</urlset>', '');
        writeFileSync(resolve(out, 'sitemap.xml'), xml.join('\n'));
      }
      writeFileSync(resolve(out, 'robots.txt'), 'User-agent: *\nAllow: /\n' + (site ? `\nSitemap: ${site}/sitemap.xml\n` : ''));
      writeFileSync(resolve(out, 'lang.js'), SEND + '\n');
      if (!existsSync(resolve(out, '404.html'))) this.warn('404.html is missing');
    },
  };
}
