const X0 = 78, Y0 = 112, SS = 84, RR = 144, KK = 40, STEP = 32, GAP = 13;
const COL = [
  [1, 1, 1, 0.863, 0.875, 0.898], [0.333, 0.69, 1, 0.106, 0.49, 0.941], [0.384, 0.867, 0.494, 0.129, 0.647, 0.29],
  [1, 0.875, 0.322, 0.965, 0.702, 0], [1, 0.49, 0.431, 0.918, 0.231, 0.184],
];
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const backOut = (t) => { t = clamp(t, 0, 1) - 1; return 1 + 2.1 * t * t * t + 1.1 * t * t; };
const easeOutCubic = (t) => { t = clamp(t, 0, 1) - 1; return t * t * t + 1; };
const rgb = (r, g, b) => `rgb(${Math.round(r * 255)},${Math.round(g * 255)},${Math.round(b * 255)})`;

function dPath(c, x) {
  c.beginPath();
  c.moveTo(x + KK, Y0);
  c.lineTo(x + SS, Y0);
  c.arc(x + SS, Y0 + RR, RR, -Math.PI / 2, Math.PI / 2);
  c.lineTo(x + KK, Y0 + 2 * RR);
  c.arc(x + KK, Y0 + 2 * RR - KK, KK, Math.PI / 2, Math.PI);
  c.arc(x + KK, Y0 + KK, KK, Math.PI, (3 * Math.PI) / 2);
  c.closePath();
}

export function drawMark(ctx, size, t, wave = -1, light = true) {
  const dpr = ctx.canvas.width / size;
  const g = groupCanvas(ctx.canvas.width, ctx.canvas.height), c = g.getContext('2d');
  c.setTransform(1, 0, 0, 1, 0, 0);
  c.clearRect(0, 0, g.width, g.height);
  const small = size <= 48, gap = small ? 7 : GAP;
  const a = clamp(t / 0.25, 0, 1), s = 0.82 + 0.18 * backOut(t / 0.4);
  c.setTransform(dpr * size / 512, 0, 0, dpr * size / 512, 0, 0);
  c.translate(256, 256); c.scale(s, s); c.translate(-256, -256);
  const center = (1 - easeOutCubic((t - 0.25) / 0.6)) * 2 * STEP;
  for (let i = 4; i >= 0; i--) {
    const k = i ? backOut((t - 0.22 - 0.07 * (i - 1)) / 0.5) : 1;
    let px = X0 + center + STEP * i * k;
    if (i && wave >= 0) px += (9 * (1 + Math.sin(wave * 5 - i * 0.75)) * i) / 4;
    dPath(c, px);
    c.globalCompositeOperation = 'destination-out';
    c.lineWidth = 2 * gap;
    c.stroke();
    c.globalCompositeOperation = 'source-over';
    const gr = c.createLinearGradient(0, Y0, 0, Y0 + 2 * RR);
    const q = COL[i];
    if (!i && light) { gr.addColorStop(0, "#4a4d57"); gr.addColorStop(1, "#17181c"); }
    else {
      const m = light ? 0.7 : 0;
      gr.addColorStop(0, rgb(q[0] + (q[3] - q[0]) * m, q[1] + (q[4] - q[1]) * m, q[2] + (q[5] - q[2]) * m));
      gr.addColorStop(1, rgb(q[3], q[4], q[5]));
    }
    c.fillStyle = gr;
    c.fill();
  }
  let ly = [200, 256, 312], thick = 24;
  const lw = [112, 138, 78];
  if (small) {
    const u = 512 / size, n = Math.max(2, Math.round(size / 16)), mid = Math.floor(size / 2), cc = mid + (n & 1 ? 0.5 : 0);
    thick = n * u;
    ly = [0, 1, 2].map((i) => (cc + (i - 1) * 2 * n) * u);
  }
  c.globalCompositeOperation = 'destination-out';
  c.lineWidth = thick; c.lineCap = 'round';
  for (let i = 0; i < 3; i++) {
    const k = easeOutCubic((t - 0.4 - 0.1 * i) / 0.35);
    if (k <= 0) continue;
    c.beginPath(); c.moveTo(X0 + center + 52, ly[i]); c.lineTo(X0 + center + 52 + (lw[i] - 24) * k, ly[i]); c.stroke();
  }
  c.globalCompositeOperation = 'source-over';
  ctx.setTransform(1, 0, 0, 1, 0, 0);
  ctx.clearRect(0, 0, ctx.canvas.width, ctx.canvas.height);
  ctx.globalAlpha = a;
  ctx.drawImage(g, 0, 0);
  ctx.globalAlpha = 1;
}
const groups = new Map();
function groupCanvas(w, h) {
  const k = w + 'x' + h;
  if (!groups.has(k)) { const c = document.createElement('canvas'); c.width = w; c.height = h; groups.set(k, c); }
  return groups.get(k);
}

export function mountMark(canvas, size, { still = false, hoverEl = canvas, light = () => true, busy = false } = {}) {
  const dpr = Math.min(window.devicePixelRatio || 1, 3);
  canvas.width = canvas.height = Math.round(size * dpr);
  canvas.style.width = canvas.style.height = size + 'px';
  const ctx = canvas.getContext('2d');
  let start = 0, t = still ? 1 : 0, raf = 0, wave0 = performance.now();
  const frame = (now) => {
    raf = 0;
    if (start) { t = (now - start) / 900; if (t >= 1) { t = 1; start = 0; wave0 = now; } }
    drawMark(ctx, size, t, busy && t >= 1 ? (now - wave0) / 1000 : -1, light());
    if (start || busy) raf = requestAnimationFrame(frame);
  };
  const play = () => { if (still) { t = 1; frame(performance.now()); return; } if (!start) { start = performance.now(); if (!raf) raf = requestAnimationFrame(frame); } };
  hoverEl.addEventListener('pointerenter', play);
  if (!still) new IntersectionObserver((es, io) => { if (es[0].isIntersecting) { io.disconnect(); setTimeout(play, 200); } }, { threshold: 0.5 }).observe(canvas);
  frame(performance.now());
  return { play, redraw: () => frame(performance.now()), busy(on) { busy = on; if (on && !raf) raf = requestAnimationFrame(frame); } };
}
