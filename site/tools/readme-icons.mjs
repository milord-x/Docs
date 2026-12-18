import { mkdirSync, readFileSync, writeFileSync, rmSync } from 'node:fs';
import { resolve } from 'node:path';

const root = resolve(import.meta.dirname, '../..');
const out = resolve(root, '.github/assets/icons');
const blue = '#1e90ff', green = '#00b848', yellow = '#f5b800', red = '#ff2d3f', grey = '#8b8f99';

const icons = {
  files: ['files', blue],
  edit: ['pencil', green],
  ai: ['sparkles', yellow],
  private: ['shield-lock', red],
  assistant: ['message-circle', blue],
  formats: ['file-text', green],
  details: ['wand', yellow],
  leafy: ['mascot', red],
  install: ['device-desktop', blue],
  privacy: ['shield-check', green],
  contributing: ['message-question', yellow],
  license: ['license', red],
  download: ['arrow-down', blue],
  bug: ['alert-triangle', grey],
  website: ['world', blue],
};

rmSync(out, { recursive: true, force: true });
mkdirSync(out, { recursive: true });
for (const [name, [src, color]] of Object.entries(icons)) {
  const file = resolve(root, 'data/icons', src + '.svg');
  const svg = readFileSync(file, 'utf8').replace(/\s*class="[^"]*"/, '').replace(/\s*id="[^"]*"/g, '').replace(/currentColor/g, color)
    .replace(/<path stroke="none" d="M0 0h24v24H0z" fill="none"\/>\s*/, '').replace(/\n\s*/g, ' ').replace(/>\s+</g, '><').replace(/\s+>/g, '>').trim();
  writeFileSync(resolve(out, name + '.svg'), svg + '\n');
}
console.log(Object.keys(icons).join(' '));
