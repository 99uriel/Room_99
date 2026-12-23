// Afinar voz: acerca cada nota de una toma a la tonalidad de la canción, en una toma nueva.
// Usa el cuadro de Limpiar voz (cleaner.js); la tonalidad sale del detector (key.js).
import { store, clipById } from './store.js';
import { MINUS } from './kit.js';
import { openTakeDialog, refreshTakeDialog, levelButtons } from './cleaner.js';
import * as KEY from './key.js';

const NOTES = ['Do', 'Do#', 'Re', 'Re#', 'Mi', 'Fa', 'Fa#', 'Sol', 'Sol#', 'La', 'La#', 'Si'];
const SCALES = { mayor: [0, 2, 4, 5, 7, 9, 11], menor: [0, 2, 3, 5, 7, 8, 10] };
const o = { tonic: 0, mode: 'todas', strength: 0 };
let clip = null, touched = false, listening = false, found = null;

export function openPitchFix(clipId) {
  clip = clipId; touched = false; found = null;
  o.mode = 'todas';
  useDetected();
  openTakeDialog(clipId, TUNE);
  if (!found) detect();
}

async function detect() {
  listening = true;
  refreshTakeDialog(TUNE);
  await KEY.detect();   // el resultado llega por onResult
  listening = false;
  refreshTakeDialog(TUNE);
}

KEY.onResult(() => { if (clip && !found && !touched) { useDetected(); if (found) { listening = false; refreshTakeDialog(TUNE); } } });

// La tonalidad donde está la toma (la canción puede cambiar de tono) y como suena ahora: transpuesta igual que la canción.
function useDetected() {
  const r = KEY.current(), c = clipById(clip)?.clip;
  if (!r || touched) return;
  const { pitch = 0, speed = 1 } = store.state.original || {};
  const from = (c?.start || 0) * speed, to = from + (c?.length || 0) * speed;
  const inside = (s) => Math.min(to, s.end) - Math.max(from, s.start);
  const best = [...(r.sections || [])].sort((a, b) => inside(b) - inside(a))[0];
  const english = best && inside(best) > 0 ? best.english : r.english;
  const m = /^([A-G])([#b]?)(m?)/.exec(english || '');
  if (!m) return;
  o.tonic = ({ C: 0, D: 2, E: 4, F: 5, G: 7, A: 9, B: 11 }[m[1]] + (m[2] === '#' ? 1 : m[2] === 'b' ? -1 : 0) + pitch + 24) % 12;
  const mode = m[3] ? 'menor' : 'mayor', sure = (+(best?.confidence ?? r.confidence) || 0) >= 0.4;
  o.mode = sure ? mode : 'todas';   // con una tonalidad dudosa, mejor no jalar notas hacia ella
  found = { pitch, name: `${NOTES[o.tonic]} ${mode}`, sure, tuning: sure ? +r.tuningCents || 0 : 0 };
}

function keyNote() {
  if (listening) return 'Escuchando la canción para saber su tono…';
  if (!found) return 'No pude detectarla: elígela tú, o deja “Todas las notas”.';
  const moved = found.pitch ? `, con sus ${found.pitch > 0 ? '+' : MINUS}${Math.abs(found.pitch)} semitonos` : '';
  if (touched) return 'La elegiste tú.';
  return found.sure ? `Detectada de la canción${moved}.` : `Suena a ${found.name}, pero no es seguro: confírmala.`;
}

const TUNE = {
  title: 'Afinar voz', note: 'Se crea una copia afinada; tu toma original no se toca.',
  fn: 'tuneVoice', tab: 'Afinada', go: 'Afinar', busy: 'Afinando…', again: 'Afinar otra vez', done: 'Listo: tu voz afinada quedó como una toma nueva.',
  options: () => ({ tonic: o.mode === 'todas' ? -1 : o.tonic, minor: o.mode === 'menor', tuningCents: found?.tuning || 0, strength: o.strength }),
  blocked: () => listening,
  view: ({ busy, done, result: r }) => `<div class="vlegend"><span><i></i>Antes</span><span class="after"><i></i>Después</span>${done && r ? `<em>Fuera de nota: ${Math.round(r.centsBefore)} → ${Math.round(r.centsAfter)} cents</em>` : ''}</div>
    <div class="vpitch" id="vPitch">${done && r ? '' : `<span>${busy ? 'Afinando…' : 'Pícale a “Afinar” para ver y escuchar el resultado'}</span>`}</div>`,
  controls: () => `<div class="vkey"><div class="vopt"><span>Tonalidad<small>${keyNote()}</small></span>
      <div class="mseg">${[['mayor', 'Mayor'], ['menor', 'Menor'], ['todas', 'Todas las notas']].map(([k, l]) => `<button type="button" data-m="${k}" class="${o.mode === k ? 'on' : ''}">${l}</button>`).join('')}</div></div>
      <div class="mseg ${o.mode === 'todas' ? 'off' : ''}">${NOTES.map((n, i) => `<button type="button" data-n="${i}" class="n ${o.mode !== 'todas' && o.tonic === i ? 'on' : ''}">${KEY.pretty(n)}</button>`).join('')}</div></div>
    <div class="vopt"><span>Qué tanto<small>${['se oye natural, solo se acerca', 'casi en la nota', 'justo en la nota, se puede notar', 'Auto-Tune duro: sin vibrato ni deslices'][o.strength]}</small></span>${levelButtons(o.strength, ['Robot'])}</div>`,
  bind(box, changed) {
    const set = (values) => { Object.assign(o, values); touched = true; changed(); };
    box.querySelectorAll('[data-m]').forEach((b) => b.addEventListener('click', () => set({ mode: b.dataset.m })));
    box.querySelectorAll('[data-n]').forEach((b) => b.addEventListener('click', () => set({ tonic: +b.dataset.n, ...(o.mode === 'todas' ? { mode: 'mayor' } : {}) })));
    box.querySelectorAll('[data-s]').forEach((b) => b.addEventListener('click', () => { o.strength = +b.dataset.s; changed(); }));
  },
  paint(box, { done, result }) { if (done && result) draw(box.querySelector('#vPitch'), result); },
};

// Las notas cantadas: una raya por cada nota de la escala, y la voz antes y después.
function draw(el, { step, before, after }) {
  const sung = before.filter((v) => v > 0).sort((a, b) => a - b);
  if (!sung.length) return;
  const low = Math.floor(sung[Math.floor(sung.length * 0.04)]) - 1, high = Math.ceil(sung[Math.floor(sung.length * 0.96)]) + 1;
  const h = 206, dpr = Math.min(2, devicePixelRatio || 1);   // abajo queda la barra para recorrerla
  const w = Math.min(16000 / dpr, Math.max(508, before.length * step * 60));
  const y = (n) => h - ((n - low) / (high - low)) * h, x = (i) => (i / before.length) * w;
  const cv = document.createElement('canvas');
  cv.width = Math.round(w * dpr); cv.height = h * dpr;
  cv.style.width = w + 'px'; cv.style.height = h + 'px';
  const g = cv.getContext('2d');
  g.scale(dpr, dpr);
  const each = high - low > 16 ? 0 : 1;   // si hay muchas, solo se nombra la tónica
  let labels = '';
  for (let n = low + 1; n < high; n++) {
    const degree = (((n - (o.mode === 'todas' ? 0 : o.tonic)) % 12) + 12) % 12;
    if (o.mode !== 'todas' && !SCALES[o.mode].includes(degree)) continue;
    g.fillStyle = degree === 0 ? '#5a4636' : '#33251d';
    g.fillRect(0, Math.round(y(n)), w, 1);
    if (each || degree === 0) labels += `<b style="top:${y(n).toFixed(1)}px">${KEY.pretty(NOTES[n % 12])}</b>`;
  }
  const line = (values, color, width) => {
    g.strokeStyle = color; g.lineWidth = width; g.lineJoin = g.lineCap = 'round';
    g.beginPath();
    values.forEach((v, i) => { if (v > 0) g[i && values[i - 1] > 0 && Math.abs(v - values[i - 1]) < 5 ? 'lineTo' : 'moveTo'](x(i), y(v)); });
    g.stroke();
  };
  line(after, '#BB7935', 3);
  line(before, '#ecd8b8', 1);
  el.innerHTML = `<div></div>${labels}`;
  el.firstChild.append(cv);
  // empieza donde más se corrigió, no en el silencio de la entrada
  const near = 25, moved = before.map((v, i) => (v > 0 ? Math.abs(after[i] - v) : 0));
  let sum = 0, most = 0, at = 0;
  moved.forEach((v, i) => { sum += v - (moved[i - 2 * near] || 0); if (sum > most) { most = sum; at = i - near; } });
  el.firstChild.scrollLeft = x(at) - el.clientWidth / 2;
}
