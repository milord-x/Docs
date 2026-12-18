let compiled = null, shared = null;
const imports = { wasi_snapshot_preview1: new Proxy({}, { get: () => () => 0 }) };
function compile() {
  if (!compiled) compiled = WebAssembly.compileStreaming(fetch('/pixel.wasm')).catch(async () => WebAssembly.compile(await (await fetch('/pixel.wasm')).arrayBuffer()));
  return compiled;
}
export async function pixelsAlone() {
  const e = (await WebAssembly.instantiate(await compile(), imports)).exports;
  e._initialize?.();
  e.px_seed((Math.random() * 4294967295) >>> 0 || 1);
  return e;
}
export function pixels() {
  if (!shared) shared = pixelsAlone();
  return shared;
}

export const ACT = { WAVE: 1, IDEA: 2, COFFEE: 3, READ: 4, JUGGLE: 5, DRAW: 6, PLANE: 7, BUBBLES: 8, DANCE: 9, SIT: 10, FLOAT: 11, LENS: 12,
  STRETCH: 13, GAZE: 14, SWEEP: 15, ROPE: 16, YOYO: 17, GUITAR: 18, TOWER: 19, BALL: 20, LIFT: 21, TYPE: 22, PHOTO: 23, PAINT: 24, MAGIC: 25,
  SCOPE: 26, UMBRELLA: 27, SCARF: 28, SHADES: 29, SNOWMAN: 30, SPARKLER: 31 };
export const POSE = { STAND: 100, WALK: 101, WAVE: 102, JOY: 103, SLEEP: 104, THINK: 106 };
export const CAT = { SIT: 0, WASH: 1, LICK: 2, YAWN: 3, STRETCH: 4, WATCH: 5, PAT: 6, EAT: 7, LIE: 8, SLEEP: 9 };

const DAY = 86400000;
export function skyNow(now = new Date()) {
  const y = now.getFullYear(), start = new Date(y, 0, 1), doy = Math.floor((now - start) / DAY) + 1;
  const hour = now.getHours() + now.getMinutes() / 60 + now.getSeconds() / 3600;
  const len = 12 + 3.6 * Math.sin((2 * Math.PI * (doy - 80)) / 365);
  const jan = new Date(y, 0, 1).getTimezoneOffset(), jul = new Date(y, 6, 1).getTimezoneOffset();
  const noon = 12.4 + (now.getTimezoneOffset() < Math.max(jan, jul) ? 1 : 0);
  const rise = noon - len / 2, set = noon + len / 2;
  const m = now.getMonth(), d = now.getDate();
  const season = m === 11 || m < 2 ? 0 : m < 5 ? 1 : m < 8 ? 2 : 3;
  const moon = (((now - Date.UTC(2000, 0, 6, 18, 14)) / DAY) % 29.530589 + 29.530589) % 29.530589 / 29.530589;
  const feastYear = (m === 11 && d >= 15) ? y + 1 : (m === 0 && d <= 14) ? y : 0;
  const toNew = feastYear ? (new Date(feastYear, 0, 1) - now) / 1000 : 0;
  const spook = (m === 9 && d >= 24) || (m === 10 && d <= 2);
  const shower = (m === 7 && d >= 11 && d <= 13) || (m === 11 && d >= 13 && d <= 14);
  return { hour, rise, set, moon, season, day: doy, winter: season === 0, feast: feastYear, toNew, spook, shower };
}

const WEATHERS = [
  { code: 0, cloud: 5, name: 'Clear' },
  { code: 1, cloud: 25, name: 'Mostly clear' },
  { code: 2, cloud: 55, name: 'Some clouds' },
  { code: 3, cloud: 95, name: 'Overcast' },
  { code: 51, cloud: 90, name: 'Drizzle' },
  { code: 61, cloud: 95, name: 'Rain' },
  { code: 80, cloud: 70, name: 'Showers' },
  { code: 95, cloud: 100, name: 'Thunderstorm' },
  { code: 71, cloud: 90, name: 'Snow', cold: true },
  { code: 75, cloud: 100, name: 'Heavy snow', cold: true },
];
export function pickWeather(sky, avoid) {
  const fits = WEATHERS.filter((w) => (sky.winter ? true : !w.cold) && w.code !== avoid);
  const list = sky.winter ? fits.concat(fits.filter((w) => w.cold)) : fits;
  const w = list[Math.floor(Math.random() * list.length)];
  const cold = sky.winter || w.cold;
  return { ...w, degrees: cold ? -4 - Math.round(Math.random() * 6) : 9 + Math.round(Math.random() * 16), wind: 1 + Math.random() * (w.code === 95 ? 12 : 6), from: Math.random() * 360, depth: cold ? 0.1 : 0 };
}

export function cellCanvas(canvas, w, h) {
  canvas.width = w; canvas.height = h;
  const ctx = canvas.getContext('2d');
  const img = ctx.createImageData(w, h);
  return {
    ctx,
    put(e, ptr) {
      img.data.set(new Uint8ClampedArray(e.memory.buffer, ptr, w * h * 4));
      ctx.putImageData(img, 0, 0);
    },
  };
}

export function writeText(e, text) {
  const ptr = e.street_text(), bytes = new TextEncoder().encode(text || '');
  const mem = new Uint8Array(e.memory.buffer, ptr, 600);
  mem.fill(0);
  mem.set(bytes.subarray(0, 599));
}
