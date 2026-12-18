export const LANGS = [
  ['en', 'English'], ['ru', 'Русский'], ['kk', 'Қазақша'], ['uk', 'Українська'], ['uz', 'Oʻzbekcha'], ['tr', 'Türkçe'],
  ['de', 'Deutsch'], ['fr', 'Français'], ['es', 'Español'], ['pt', 'Português'], ['it', 'Italiano'], ['pl', 'Polski'],
  ['zh', '中文'], ['ja', '日本語'], ['ko', '한국어'],
];

export const TEXT = [
  '.skip', '.bar-nav a', '.bar-end .btn-solid', '.hero-text .tag', '.hero-text h1', '.lede', '.cta .btn-glass',
  '.section-head .kicker', '.section-head h2', '.section-head > p', '.tabs button', '.facts li', '.ways h3', '.ways p', '.ai-note',
  '.scenes figcaption', '.legend li', '.tile h3', '.tile > p:not(.hello)', '.dl-head h2', '.dl-head p', '.dl-os p', '.file small',
  '.foot-brand p', '.theme-switch button', '.foot nav h3', '.foot nav a:not([translate="no"])', '.foot-line p', '.lang-pick > span', '#bye',
  '.nf-kicker', '.nf-title', '.nf-text', '.nf-actions a', '[data-t]',
].join(', ');
export const ATTRS = ['aria-label', 'title'];

export const pathFor = (lang, page) => (lang === 'en' ? (page ? '/' + page : '/') : '/' + lang + (page ? '/' + page : ''));
