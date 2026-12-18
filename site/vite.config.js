import { defineConfig } from 'vite';
import { resolve } from 'node:path';
import { readFileSync } from 'node:fs';
import languages from './plugins/languages.js';

const page = (name) => resolve(import.meta.dirname, name);
const version = /version:\s*'([^']+)'/.exec(readFileSync(page('../meson.build'), 'utf8'))[1];

const cleanUrls = {
  name: 'clean-urls',
  configureServer(server) {
    server.middlewares.use((req, res, next) => {
      const m = /^\/(privacy|license|faq)\/?(\?.*)?$/.exec(req.url || '');
      if (m) req.url = `/${m[1]}.html${m[2] || ''}`;
      next();
    });
  },
};

export default defineConfig({
  plugins: [cleanUrls, languages({ root: import.meta.dirname, version })],
  build: {
    target: ['es2020', 'safari14', 'firefox90', 'chrome90'],
    rollupOptions: { input: { main: page('index.html'), privacy: page('privacy.html'), license: page('license.html'), faq: page('faq.html'), notfound: page('404.html') } },
  },
  server: { fs: { allow: ['..'] } },
});
