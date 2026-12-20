// Los carretes de la barra de arriba. Giran solo mientras suena o graba (los anima el compositor,
// sin repintar) y alrededor llevan el nivel de lo que entra (izquierda) y lo que sale (derecha).

const R = 79, RING = 88, SEGS = 21;
const rad = (a) => (a * Math.PI) / 180;

// disco de metal con tres ventanas: un solo trazo (evenodd) para que se vea la cinta de atrás
function discPath() {
  const k = R / 73;
  const win = [0, 120, 240].map((a) => {
    const p = (x, y) => `${(k * (x * Math.cos(rad(a)) - y * Math.sin(rad(a)))).toFixed(2)} ${(k * (x * Math.sin(rad(a)) + y * Math.cos(rad(a)))).toFixed(2)}`;
    return `M${p(-19, -25)}L${p(-30, -54)}Q${p(0, -71)} ${p(30, -54)}L${p(19, -25)}Q${p(0, -33)} ${p(-19, -25)}Z`;
  }).join('');
  return `M${-R} 0A${R} ${R} 0 1 0 ${R} 0A${R} ${R} 0 1 0 ${-R} 0Z${win}`;
}
const DISC = `<svg viewBox="${-R} ${-R} ${2 * R} ${2 * R}"><path fill="#9ba494" fill-rule="evenodd" d="${discPath()}"/>` +
  `<circle r="${R - 1}" fill="none" stroke="#fff6e6" stroke-opacity=".5" stroke-width="1.5"/>` +
  '<circle r="20.5" fill="#BB7935" stroke="#7d4d1e" stroke-width="2"/>' +
  [0, 120, 240].map((a) => `<rect x="-2.7" y="-15" width="5.4" height="11" rx="2.2" fill="#2b0a06" transform="rotate(${a})"/>`).join('') +
  '<circle r="4.4" fill="#2b0a06"/></svg>';

function ringSvg(flip) {
  const pt = (a) => `${(95 + RING * Math.sin(rad(a))).toFixed(2)} ${(-RING * Math.cos(rad(a))).toFixed(2)}`;
  let s = '';
  for (let i = 0; i < SEGS; i++) {
    const a = flip ? 98 + i * 8 : 256.5 - i * 8;
    s += `<path d="M${pt(a)}A${RING} ${RING} 0 0 1 ${pt(a + 5.5)}"/>`;
  }
  return `<svg class="ring" viewBox="0 0 190 95">${s}</svg>`;
}

const reels = {};
for (const [id, flip] of [['inputChip', false], ['reelOut', true]]) {
  const el = document.getElementById(id);
  el.insertAdjacentHTML('afterbegin', `<span class="pack"></span><span class="disc">${DISC}</span><span class="sheen"></span>${ringSvg(flip)}`);
  const segs = [...el.querySelectorAll('.ring path')];
  segs.forEach((p, i) => { if (i > 17) p.setAttribute('class', 'h'); });
  reels[id] = { segs, pack: el.querySelector('.pack'), cls: segs.map((_, i) => (i > 17 ? 'h' : '')), scale: '' };
}
const colorOf = (i) => (i > 17 ? 'h on' : i > 13 ? 'on mid' : 'on');

// v y peak: 0..1 (−60..0 dB)
function setRing(r, v, peak) {
  const lit = Math.round(v * SEGS), pk = Math.round(peak * SEGS) - 1;
  for (let i = 0; i < SEGS; i++) {
    const c = i < lit || (i === pk && pk >= lit) ? colorOf(i) : i > 17 ? 'h' : '';
    if (c !== r.cls[i]) { r.cls[i] = c; r.segs[i].setAttribute('class', c); }
  }
}
export const setLevels = (inp, inPeak, out, outPeak) => { setRing(reels.inputChip, inp, inPeak); setRing(reels.reelOut, out, outPeak); };

// la cinta pasa de un carrete al otro conforme avanza la canción (f: 0..1)
export function setTape(f) {
  const put = (r, x) => { const s = `scale(${x.toFixed(3)})`; if (s !== r.scale) { r.scale = s; r.pack.style.transform = s; } };
  put(reels.inputChip, 1 - 0.4 * f);
  put(reels.reelOut, 0.6 + 0.4 * f);
}
