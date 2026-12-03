// NigorOS — Red Velvet: fundo, partículas Red Ember, lente Liquid Glass e componentes comuns.
// Tudo determinístico (semente fixa) para que cada imagem saia sempre igual.
const A = '../../share/';
const ICON = n => `${A}icons/hicolor/scalable/apps/nigor-${n}.svg`;
const EMBLEM = `${A}branding/nigor-emblem.png`;

function rng(seed) { let s = seed >>> 0; return () => ((s = (s * 1664525 + 1013904223) >>> 0) / 4294967296); }

// ---------- glifos de sistema (uma família: traço 1,8, pontas redondas) ----------
const G = {
  wifi: `<svg viewBox="0 0 24 24" class="ic"><path d="M2.5 9a14 14 0 0 1 19 0"/><path class="acc" d="M5.8 12.4a9.2 9.2 0 0 1 12.4 0"/><path class="acc" d="M9.1 15.7a4.6 4.6 0 0 1 5.8 0"/><circle class="fill" style="fill:var(--glow)" cx="12" cy="19" r="1.4"/></svg>`,
  bt: `<svg viewBox="0 0 24 24" class="ic"><path d="M7 7l10 10-5 4V3l5 4L7 17"/></svg>`,
  vol: `<svg viewBox="0 0 24 24" class="ic"><path d="M4 9.5h3.2L12 5.5v13l-4.8-4H4z"/><path class="acc" d="M15.5 9a4.2 4.2 0 0 1 0 6"/><path class="acc" d="M18 6.5a8 8 0 0 1 0 11"/></svg>`,
  bell: `<svg viewBox="0 0 24 24" class="ic"><path d="M6 16.5V11a6 6 0 0 1 12 0v5.5l1.5 2h-15z"/><path d="M10 20.5a2 2 0 0 0 4 0"/></svg>`,
  moon: `<svg viewBox="0 0 24 24" class="ic"><path d="M19 14.5A7.5 7.5 0 0 1 9.5 5a7.5 7.5 0 1 0 9.5 9.5z"/></svg>`,
  sun: `<svg viewBox="0 0 24 24" class="ic"><circle cx="12" cy="12" r="4"/><path d="M12 2.5v2M12 19.5v2M2.5 12h2M19.5 12h2M5.3 5.3l1.4 1.4M17.3 17.3l1.4 1.4M5.3 18.7l1.4-1.4M17.3 6.7l1.4-1.4"/></svg>`,
  power: `<svg viewBox="0 0 24 24" class="ic"><path d="M12 3v8"/><path d="M6.6 6.6a7.5 7.5 0 1 0 10.8 0"/></svg>`,
  restart: `<svg viewBox="0 0 24 24" class="ic"><path d="M4.5 12a7.5 7.5 0 1 0 2.2-5.3"/><path d="M4.5 4v4.5H9"/></svg>`,
  lock: `<svg viewBox="0 0 24 24" class="ic"><rect x="5" y="10.5" width="14" height="10" rx="3"/><path d="M8.5 10.5V8a3.5 3.5 0 0 1 7 0v2.5"/></svg>`,
  search: `<svg viewBox="0 0 24 24" class="ic"><circle cx="11" cy="11" r="6.5"/><path d="M16 16l4.5 4.5"/></svg>`,
  leaf: `<svg viewBox="0 0 24 24" class="ic"><path d="M5 19c0-8 5-13 14-14-1 9-6 14-14 14z"/><path d="M5 19l7-7"/></svg>`,
  plane: `<svg viewBox="0 0 24 24" class="ic"><path d="M10.5 3.5l1.5 0 2.2 7 5.8 1.5v1.8L14 13l-2 6.5h-1.5l.5-6.5-4.5-.8-1.4 2H4l.8-3-.8-3h1.1l1.4 2 4.5-.8z"/></svg>`,
  eye: `<svg viewBox="0 0 24 24" class="ic"><path d="M2.5 12s3.5-6.5 9.5-6.5 9.5 6.5 9.5 6.5-3.5 6.5-9.5 6.5S2.5 12 2.5 12z"/><circle cx="12" cy="12" r="3"/></svg>`,
  screen: `<svg viewBox="0 0 24 24" class="ic"><rect x="3" y="4.5" width="18" height="12" rx="2.5"/><path d="M9 20h6M12 16.5V20"/></svg>`,
  user: `<svg viewBox="0 0 24 24" class="ic"><circle cx="12" cy="8.5" r="3.8"/><path d="M4.5 20a7.5 7.5 0 0 1 15 0"/></svg>`,
  grid: `<svg viewBox="0 0 24 24" class="ic"><rect x="4" y="4" width="6.5" height="6.5" rx="1.6"/><rect x="13.5" y="4" width="6.5" height="6.5" rx="1.6"/><rect x="4" y="13.5" width="6.5" height="6.5" rx="1.6"/><rect x="13.5" y="13.5" width="6.5" height="6.5" rx="1.6"/></svg>`,
  shield: `<svg viewBox="0 0 24 24" class="ic"><path d="M12 3l7.5 3v5.5c0 4.5-3.2 8-7.5 9.5-4.3-1.5-7.5-5-7.5-9.5V6z"/><path class="acc" d="M8.8 12l2.3 2.3 4.2-4.6"/></svg>`,
  sliders: `<svg viewBox="0 0 24 24" class="ic"><path d="M4 7h9M17 7h3M4 17h3M11 17h9"/><circle cx="15" cy="7" r="2"/><circle cx="9" cy="17" r="2"/></svg>`,
  brush: `<svg viewBox="0 0 24 24" class="ic"><path d="M14.5 4.5l5 5-7.5 7.5-5-5z"/><path d="M7 12c-2.5.5-3.5 2.5-3.5 7.5 4 0 6.5-1 7.5-3.5"/></svg>`,
  apps: `<svg viewBox="0 0 24 24" class="ic"><rect x="3.5" y="3.5" width="17" height="17" rx="4"/><path d="M8 12h8M12 8v8"/></svg>`,
  access: `<svg viewBox="0 0 24 24" class="ic"><circle cx="12" cy="4.8" r="1.8"/><path d="M5 8.5l7 1.5 7-1.5M12 10v4.5l-3 6M12 14.5l3 6"/></svg>`,
  net: `<svg viewBox="0 0 24 24" class="ic"><circle cx="12" cy="12" r="8.5"/><path d="M3.5 12h17M12 3.5c2.5 2.5 3.5 5.5 3.5 8.5s-1 6-3.5 8.5c-2.5-2.5-3.5-5.5-3.5-8.5s1-6 3.5-8.5z"/></svg>`,
  chip: `<svg viewBox="0 0 24 24" class="ic"><rect x="6" y="6" width="12" height="12" rx="2.5"/><path d="M9.5 3v3M14.5 3v3M9.5 18v3M14.5 18v3M3 9.5h3M3 14.5h3M18 9.5h3M18 14.5h3"/></svg>`,
  chev: `<svg viewBox="0 0 24 24" class="ic"><path d="M9 6l6 6-6 6"/></svg>`,
  up: `<svg viewBox="0 0 24 24" class="ic"><path d="M6 15l6-6 6 6"/></svg>`,
  left: `<svg viewBox="0 0 24 24" class="ic"><path d="M15 6l-6 6 6 6"/></svg>`,
  plus: `<svg viewBox="0 0 24 24" class="ic"><path d="M12 5v14M5 12h14"/></svg>`,
  dots: `<svg viewBox="0 0 24 24" class="ic"><circle class="fill" cx="6" cy="12" r="1.5"/><circle class="fill" cx="12" cy="12" r="1.5"/><circle class="fill" cx="18" cy="12" r="1.5"/></svg>`,
  play: `<svg viewBox="0 0 24 24" class="ic"><path class="fill" d="M8 5.5v13l10.5-6.5z"/></svg>`,
  next: `<svg viewBox="0 0 24 24" class="ic"><path class="fill" d="M6 6v12l8.5-6z"/><path d="M17.5 6v12"/></svg>`,
  prev: `<svg viewBox="0 0 24 24" class="ic"><path class="fill" d="M18 6v12l-8.5-6z"/><path d="M6.5 6v12"/></svg>`,
  list: `<svg viewBox="0 0 24 24" class="ic"><path d="M8.5 6.5h12M8.5 12h12M8.5 17.5h12"/><circle class="fill" cx="4.5" cy="6.5" r="1.2"/><circle class="fill" cx="4.5" cy="12" r="1.2"/><circle class="fill" cx="4.5" cy="17.5" r="1.2"/></svg>`,
  home: `<svg viewBox="0 0 24 24" class="ic"><path d="M4 11l8-6.5 8 6.5v8.5a1.5 1.5 0 0 1-1.5 1.5h-4v-6h-5v6h-4A1.5 1.5 0 0 1 4 19.5z"/></svg>`,
  down: `<svg viewBox="0 0 24 24" class="ic"><path d="M12 4v11M7.5 10.5L12 15l4.5-4.5M5 19.5h14"/></svg>`,
  image: `<svg viewBox="0 0 24 24" class="ic"><rect x="3.5" y="4.5" width="17" height="15" rx="3"/><circle cx="9" cy="10" r="1.8"/><path d="M20.5 16l-5-5-8.5 8.5"/></svg>`,
  music: `<svg viewBox="0 0 24 24" class="ic"><path d="M9 18V5.5l11-2V16"/><circle cx="6.5" cy="18" r="2.5"/><circle cx="17.5" cy="16" r="2.5"/></svg>`,
  doc: `<svg viewBox="0 0 24 24" class="ic"><path d="M6 3.5h8l4.5 4.5v12.5H6z"/><path d="M14 3.5V8h4.5M9 12.5h6M9 16h6"/></svg>`,
  star: `<svg viewBox="0 0 24 24" class="ic"><path d="M12 3.8l2.5 5.2 5.7.8-4.1 4 1 5.6L12 16.7 6.9 19.4l1-5.6-4.1-4 5.7-.8z"/></svg>`,
  clock: `<svg viewBox="0 0 24 24" class="ic"><circle cx="12" cy="12" r="8.5"/><path d="M12 7.5V12l3 2"/></svg>`,
  trash: `<svg viewBox="0 0 24 24" class="ic"><path d="M4.5 7h15M9.5 7V4.5h5V7M6.5 7l1 13h9l1-13"/></svg>`,
  copy: `<svg viewBox="0 0 24 24" class="ic"><rect x="8.5" y="8.5" width="11" height="11" rx="2.5"/><path d="M15.5 8.5v-3a2 2 0 0 0-2-2h-8a2 2 0 0 0-2 2v8a2 2 0 0 0 2 2h3"/></svg>`,
  cut: `<svg viewBox="0 0 24 24" class="ic"><circle cx="6.5" cy="17.5" r="2.5"/><circle cx="17.5" cy="17.5" r="2.5"/><path d="M8.5 16L18 4M15.5 16L6 4"/></svg>`,
  edit: `<svg viewBox="0 0 24 24" class="ic"><path d="M4 20h4l11-11-4-4L4 16z"/><path d="M13.5 6.5l4 4"/></svg>`,
  share: `<svg viewBox="0 0 24 24" class="ic"><circle cx="17.5" cy="5.5" r="2.5"/><circle cx="6.5" cy="12" r="2.5"/><circle cx="17.5" cy="18.5" r="2.5"/><path d="M8.7 10.7l6.6-3.9M8.7 13.3l6.6 3.9"/></svg>`,
  archive: `<svg viewBox="0 0 24 24" class="ic"><rect x="3.5" y="4" width="17" height="4.5" rx="1.5"/><path d="M5 8.5v10a1.5 1.5 0 0 0 1.5 1.5h11a1.5 1.5 0 0 0 1.5-1.5v-10M10 12.5h4"/></svg>`,
  cloud: `<svg viewBox="0 0 24 24" class="ic"><path d="M7 18.5a4.5 4.5 0 0 1-.6-9 6 6 0 0 1 11.4 1.6 3.8 3.8 0 0 1-.3 7.4z"/></svg>`,
};
const W = { min: `<svg viewBox="0 0 12 12"><path d="M2 6h8"/></svg>`, max: `<svg viewBox="0 0 12 12"><rect x="2" y="2" width="8" height="8" rx="1.5"/></svg>`,
  x: `<svg viewBox="0 0 12 12"><path d="M2.5 2.5l7 7M9.5 2.5l-7 7"/></svg>` };
const winButtons = () => `<div class="wbtns"><span>${W.min}</span><span>${W.max}</span><span class="x">${W.x}</span></div>`;

// Bateria Red Velvet: corpo arredondado em vidro, carga com gradiente e brilho, polo e raio de carga.
function battery(pct = 78, charging = true, w = 34) {
  const h = Math.round(w * 0.56), fillW = (w - 9) * pct / 100;
  return `<svg width="${w}" height="${h}" viewBox="0 0 ${w} ${h}" style="overflow:visible">
    <defs><linearGradient id="bf${w}" x1="0" x2="1"><stop offset="0" stop-color="#7a1835"/><stop offset=".6" stop-color="#D52C55"/><stop offset="1" stop-color="#FF5478"/></linearGradient>
    <linearGradient id="bg${w}" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="rgba(255,255,255,.22)"/><stop offset="1" stop-color="rgba(255,255,255,.04)"/></linearGradient>
    <filter id="bglow${w}" x="-50%" y="-50%" width="200%" height="200%"><feGaussianBlur stdDeviation="2.2"/></filter></defs>
    <rect x=".75" y=".75" width="${w - 5.5}" height="${h - 1.5}" rx="${h * .3}" fill="url(#bg${w})" stroke="rgba(245,237,240,.78)" stroke-width="1.5"/>
    <rect x="3" y="3" width="${fillW}" height="${h - 6}" rx="${h * .18}" fill="url(#bf${w})" filter="url(#bglow${w})" opacity=".7"/>
    <rect x="3" y="3" width="${fillW}" height="${h - 6}" rx="${h * .18}" fill="url(#bf${w})"/>
    <rect x="3.6" y="3.4" width="${Math.max(0, fillW - 1.2)}" height="${(h - 6) * .38}" rx="${h * .12}" fill="rgba(255,255,255,.28)"/>
    <rect x="${w - 3.6}" y="${h * .32}" width="3" height="${h * .36}" rx="1.3" fill="rgba(245,237,240,.78)"/>
    ${charging ? `<path d="M${w * .47} ${h * .14} L${w * .33} ${h * .55} L${w * .45} ${h * .55} L${w * .39} ${h * .88} L${w * .58} ${h * .43} L${w * .46} ${h * .43} Z" fill="#fff" stroke="rgba(87,23,46,.9)" stroke-width=".9" stroke-linejoin="round"/>` : ''}
  </svg>`;
}

// ---------- Dock (cápsula de aplicações) e cápsula de estado ----------
// apps: [{n:'files', run:true, active:false}], hover: índice ampliado (com vizinhos)
function dock(apps, { hover = -1, scale = 1, tip = '' } = {}) {
  const base = 52, mag = [1.62, 1.32, 1.1];
  const items = apps.map((a, i) => {
    if (a === '|') return '<div class="dsep"></div>';
    const d = hover < 0 ? 9 : Math.abs(i - hover);
    const s = d < 3 ? mag[d] : 1, sz = Math.round(base * s);
    return `<div class="ditem" style="width:${sz}px;height:${sz}px">
      <img src="${ICON(a.n)}">${a.run ? `<i class="run${a.active ? ' active' : ''}"></i>` : ''}
      ${i === hover && tip ? `<div class="tip glass light">${tip}</div>` : ''}</div>`;
  }).join('');
  return `<div class="glass dock" style="transform:translateX(-50%) scale(${scale});transform-origin:50% 100%" data-lens="20">
    <div class="logoitem"><img src="${EMBLEM}"></div><div class="dsep"></div>${items}</div>`;
}
function status({ time = '14:33', date = 'qui., 3 dez.', pct = 78 } = {}) {
  return `<div class="glass status" data-lens="16">
    <svg viewBox="0 0 24 24" class="ic" style="width:18px;height:18px"><path d="M6 15l6-6 6 6"/></svg>
    <img src="${ICON('security-center')}" style="width:24px;height:24px">
    ${G.wifi}${G.vol}
    <span style="display:flex;align-items:center;gap:8px">${battery(pct, true, 32)}<span style="font-size:14px">${pct}%</span></span>
    <div class="clock"><b>${time}</b><small>${date}</small></div></div>`;
}
const DOCK_APPS = [
  { n: 'files', run: true }, { n: 'browser', run: true, active: true }, { n: 'terminal', run: true }, { n: 'notes', run: true },
  { n: 'calculator' }, { n: 'appcenter' }, { n: 'settings', run: true }, { n: 'security-center' }, '|', { n: 'trash' }];
const CURSOR = `<svg class="cursor" viewBox="0 0 22 30"><path d="M2 2v22l6-5.5 4 9 3.5-1.6-4-8.8H19z" fill="#fff" stroke="#140a10" stroke-width="1.6" stroke-linejoin="round"/></svg>`;

// ---------- papel de parede: fitas de veludo (o movimento do emblema) ----------
function wallpaper(el, seed = 7, { glowX = 0.5 } = {}) {
  el.innerHTML = `<svg viewBox="0 0 1920 1080" preserveAspectRatio="none">
    <defs>
      <linearGradient id="rb1" x1="0" y1="0" x2="1" y2="1"><stop offset="0" stop-color="#2a0915"/><stop offset=".45" stop-color="#7d1634"/><stop offset=".7" stop-color="#c8284f"/><stop offset="1" stop-color="#3a0b1c"/></linearGradient>
      <linearGradient id="rb2" x1="1" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#160810"/><stop offset=".5" stop-color="#5b1229"/><stop offset=".78" stop-color="#a31f45"/><stop offset="1" stop-color="#1b0910"/></linearGradient>
      <linearGradient id="sheen" x1="0" y1="0" x2="1" y2="0"><stop offset="0" stop-color="#ff7b98" stop-opacity="0"/><stop offset=".5" stop-color="#ff9db2" stop-opacity=".55"/><stop offset="1" stop-color="#ff7b98" stop-opacity="0"/></linearGradient>
      <filter id="soft" x="-20%" y="-20%" width="140%" height="140%"><feGaussianBlur stdDeviation="38"/></filter>
      <filter id="soft2" x="-20%" y="-20%" width="140%" height="140%"><feGaussianBlur stdDeviation="10"/></filter>
      <filter id="grain"><feTurbulence type="fractalNoise" baseFrequency=".9" numOctaves="2" seed="${seed}"/><feColorMatrix values="0 0 0 0 .6  0 0 0 0 .2  0 0 0 0 .3  0 0 0 .05 0"/></filter>
      <radialGradient id="core" cx="${glowX}" cy=".5" r=".35"><stop offset="0" stop-color="#ff3e6c" stop-opacity=".22"/><stop offset="1" stop-color="#ff3e6c" stop-opacity="0"/></radialGradient>
    </defs>
    <rect width="1920" height="1080" fill="url(#core)"/>
    <path d="M-200 820 C 300 560, 620 980, 1040 700 S 1700 300, 2140 520 L 2140 760 C 1700 560, 1300 980, 900 960 S 200 820, -200 1080 Z" fill="url(#rb1)" filter="url(#soft)" opacity=".95"/>
    <path d="M-200 300 C 260 120, 700 460, 1080 360 S 1720 -40, 2140 120 L 2140 260 C 1700 120, 1300 520, 960 520 S 300 260, -200 480 Z" fill="url(#rb2)" filter="url(#soft)" opacity=".85"/>
    <path d="M-100 860 C 380 640, 660 1000, 1060 760 S 1680 380, 2060 560" stroke="url(#sheen)" stroke-width="7" fill="none" filter="url(#soft2)" opacity=".75"/>
    <path d="M-100 360 C 300 200, 720 500, 1080 410 S 1700 60, 2060 190" stroke="url(#sheen)" stroke-width="5" fill="none" filter="url(#soft2)" opacity=".45"/>
    <rect width="1920" height="1080" filter="url(#grain)"/>
  </svg>`;
}

// ---------- partículas Red Ember ----------
function embers(canvas, seed = 11, count = 230, { avoid = null } = {}) {
  const c = canvas.getContext('2d'), r = rng(seed);
  for (let i = 0; i < count; i++) {
    let x = r() * 1920, y = r() * 1080;
    // densidade orgânica: mais junto às fitas de veludo
    const band = Math.min(Math.abs(y - (760 - Math.sin(x / 300) * 160)), Math.abs(y - (330 - Math.sin(x / 340) * 120)));
    if (band > 260 && r() < .6) continue;
    if (avoid && x > avoid[0] && x < avoid[2] && y > avoid[1] && y < avoid[3] && r() < .85) continue;
    const big = r() < .07, size = big ? 3 + r() * 5 : .6 + r() * 1.9, a = big ? .08 + r() * .14 : .25 + r() * .7;
    const hue = r() < .3 ? '255,120,150' : r() < .6 ? '255,84,120' : '213,44,85';
    c.save(); c.globalAlpha = a; c.fillStyle = `rgb(${hue})`;
    c.shadowColor = `rgba(${hue},.9)`; c.shadowBlur = big ? 14 : 6 + size * 3;
    c.beginPath(); c.arc(x, y, size, 0, 7); c.fill(); c.restore();
  }
}

// ---------- lente Liquid Glass: refração só no bisel, com dispersão (um filtro por painel) ----------
let lensN = 0;
function lens(el, scaleRef) {
  const w = Math.round(el.offsetWidth), h = Math.round(el.offsetHeight);
  if (w < 4 || h < 4) return;
  const r = parseFloat(getComputedStyle(el).borderTopLeftRadius) || 20;
  const bevel = Math.max(10, Math.min(22, Math.min(w, h) * 0.21));
  const cv = document.createElement('canvas'); cv.width = w; cv.height = h;
  const cx = cv.getContext('2d'), img = cx.createImageData(w, h), d = img.data;
  const rr = Math.min(r, w / 2, h / 2);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
    const px = x + .5 - w / 2, py = y + .5 - h / 2;
    const qx = Math.abs(px) - (w / 2 - rr), qy = Math.abs(py) - (h / 2 - rr);
    let dist, nx, ny;
    if (qx > 0 && qy > 0) { const l = Math.hypot(qx, qy) || 1; dist = rr - l; nx = qx / l * Math.sign(px); ny = qy / l * Math.sign(py); }
    else if (qx > qy) { dist = rr - qx; nx = Math.sign(px); ny = 0; } else { dist = rr - qy; nx = 0; ny = Math.sign(py); }
    // perfil: zero no centro (vidro limpo), forte junto ao rebordo
    const t = Math.max(0, 1 - dist / bevel), m = t * t * (3 - 2 * t);
    const i = (y * w + x) * 4;
    d[i] = 128 - nx * m * 127; d[i + 1] = 128 - ny * m * 127; d[i + 2] = 128; d[i + 3] = 255;
  }
  cx.putImageData(img, 0, 0);
  const id = 'lens' + (++lensN), url = cv.toDataURL(), s = scaleRef || 26;
  const disp = (k, res) => `<feDisplacementMap in="SourceGraphic" in2="map" scale="${(s * k).toFixed(1)}" xChannelSelector="R" yChannelSelector="G" result="${res}"/>`;
  const only = (src, row, res) => `<feColorMatrix in="${src}" type="matrix" values="${row}" result="${res}"/>`;
  const svg = document.getElementById('lenses');
  svg.insertAdjacentHTML('beforeend', `<filter id="${id}" x="0" y="0" width="${w}" height="${h}" filterUnits="userSpaceOnUse" primitiveUnits="userSpaceOnUse" color-interpolation-filters="sRGB">
    <feImage href="${url}" x="0" y="0" width="${w}" height="${h}" preserveAspectRatio="none" result="map"/>
    ${disp(1.08, 'dr')}${disp(1, 'dg')}${disp(.9, 'db')}
    ${only('dr', '1 0 0 0 0  0 0 0 0 0  0 0 0 0 0  0 0 0 1 0', 'r')}
    ${only('dg', '0 0 0 0 0  0 1 0 0 0  0 0 0 0 0  0 0 0 1 0', 'g')}
    ${only('db', '0 0 0 0 0  0 0 0 0 0  0 0 1 0 0  0 0 0 1 0', 'b')}
    <feBlend in="r" in2="g" mode="screen" result="rg"/><feBlend in="rg" in2="b" mode="screen"/></filter>`);
  const blur = el.dataset.blur || (el.classList.contains('subtle') ? 22 : el.classList.contains('light') ? 14 : 7);
  el.style.backdropFilter = `url(#${id}) blur(${blur}px) saturate(1.55) brightness(.92)`;
}

function render({ seed = 7, glowX = .5, emberCount = 230, avoid = null } = {}) {
  document.body.insertAdjacentHTML('afterbegin', `<div class="wall"></div><canvas class="embers" width="1920" height="1080"></canvas>
    <svg id="lenses" width="0" height="0" style="position:absolute"></svg>`);
  wallpaper(document.querySelector('.wall'), seed, { glowX });
  embers(document.querySelector('.embers'), seed + 4, emberCount, { avoid });
  document.fonts.ready.then(() => {
    document.querySelectorAll('.glass').forEach(g => lens(g, +g.dataset.lens || 0));
    document.body.dataset.ready = '1';
  });
}
