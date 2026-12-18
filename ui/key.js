// Detector de tonalidad: chip en la barra superior + consola desplegable.
// Contrato: docs/TONALIDAD.md (detectKey / keyProgress). Sin el motor simula un resultado.

import { call, on, isMock } from './bridge.js';
import { esc } from './kit.js';

let chip = null, panel = null, state = null;
let result = null, busy = false, progress = 0, stale = false;
const listeners = new Set();

// ♯ / ♭ en una fuente que sí los tiene (Cooper Black no).
const pretty = (s) => esc(s).replace(/#/g, '<i class="acc">♯</i>')
  .replace(/([A-G]|Do|Re|Mi|Fa|Sol|La|Si)b(?![a-z])/g, '$1<i class="acc">♭</i>');

const originals = (st) => (st?.tracks || []).filter((t) => t.kind === 'original');
const signature = (st) => originals(st).map((t) => t.id + ':' + t.clips.map((c) => [c.id, c.start, c.length, c.offset].join(',')).join(';')).join('|');
const cacheKey = (st) => 'room99.key.' + (st?.session?.folder || st?.session?.name || 'sesion');

function mount() {
  if (chip) return;
  const ttl = document.querySelector('.top .ttl');
  if (!ttl) return;
  chip = document.createElement('button');
  chip.className = 'chip keychip';
  chip.title = 'Tonalidad de la canción';
  chip.addEventListener('click', (e) => { e.stopPropagation(); panel ? close() : open(); });
  ttl.after(chip);
  paintChip();
}

// Llamar con cada State (app.js → applyState). Recupera el último resultado de esta sesión.
export function sync(st) {
  state = st;
  mount();
  if (!busy) {
    let saved = null;
    try { saved = JSON.parse(localStorage.getItem(cacheKey(st)) || 'null'); } catch (_) { /* nada */ }
    result = saved?.result || null;
    stale = !!saved && saved.sig !== signature(st);
    if (result) emit();
  }
  paintChip();
  paintPanel();
}

// Para el panel de letra: KEY.onResult((r) => LYRICS.setSuggestedChords(r.chords)).
export function onResult(fn) { listeners.add(fn); if (result) fn(result); }
function emit() { for (const fn of listeners) { try { fn(result); } catch (e) { console.error(e); } } }

export async function detect() {
  if (busy) return;
  busy = true; progress = 0;
  paintChip(); paintPanel();
  let r;
  try { r = isMock ? await simulate() : await call('detectKey'); } catch (e) { r = { error: 'No se pudo analizar.' }; }
  busy = false;
  if (r && r.key) {
    result = r; stale = false;
    try { localStorage.setItem(cacheKey(state), JSON.stringify({ sig: signature(state), result: r })); } catch (_) { /* nada */ }
    emit();
  } else if (r && r.error) {
    showError(r.error);
  }
  paintChip(); paintPanel();
}

on('keyProgress', (m) => { if (busy && m) { progress = +m.progress || 0; paintChip(); paintPanel(); } });

function showError(msg) {
  const box = document.getElementById('toasts');
  if (!box) return;
  const t = document.createElement('div');
  t.className = 'toast error';
  t.textContent = msg;
  box.appendChild(t);
  setTimeout(() => t.remove(), 4200);
}

// ── chip ──
function paintChip() {
  if (!chip) return;
  const pc = Math.round(progress * 100);
  chip.classList.toggle('busy', busy);
  chip.style.setProperty('--p', pc + '%');
  chip.innerHTML = busy ? `<span class="knote">♪</span><span>Escuchando… <b class="num">${pc} %</b></span>`
    : result ? `<span class="knote">♪</span><span class="kk">${pretty(result.key)}</span><span class="ke num">${pretty(result.english)}</span>${stale ? '<span class="kst" title="Cambiaron las pistas originales"></span>' : ''}`
    : '<span class="knote">♪</span><span>Tonalidad</span>';
}

// ── consola ──
function open() {
  if (panel) return;
  panel = document.createElement('div');
  panel.className = 'keycon';
  document.body.appendChild(panel);
  paintPanel();
  setTimeout(() => document.addEventListener('pointerdown', outside, true), 0);
  document.addEventListener('keydown', onKey, true);
}
export { open as openConsole };

function close() {
  if (!panel) return;
  panel.remove(); panel = null;
  document.removeEventListener('pointerdown', outside, true);
  document.removeEventListener('keydown', onKey, true);
}
const outside = (e) => { if (panel && !panel.contains(e.target) && !chip.contains(e.target)) close(); };
const onKey = (e) => { if (e.key === 'Escape') { e.stopPropagation(); close(); } };

const fmt = (s) => { s = Math.max(0, +s || 0); return Math.floor(s / 60) + ':' + String(Math.floor(s % 60)).padStart(2, '0'); };

function paintPanel() {
  if (!panel) return;
  const r = result, pc = Math.round(progress * 100);
  const n = originals(state).length;
  const action = busy
    ? `<button class="btn pri busy kbtn" disabled style="--p:${pc}%">Escuchando ${pc} %</button>`
    : `<button class="btn ${r ? '' : 'pri'} kbtn" id="keyGo">${r ? 'Volver a detectar' : 'Detectar tonalidad'}</button>`;

  if (!r) {
    panel.innerHTML = `<div class="kh">TONALIDAD</div>
      <div class="kempty"><b>¿En qué tono está?</b><span>Escucho las ${n || ''} pista${n === 1 ? '' : 's'} original${n === 1 ? '' : 'es'} y te digo la tonalidad, sus acordes y dónde poner el capo.</span></div>
      <div class="kfoot">${action}</div>`;
  } else {
    const conf = Math.round((+r.confidence || 0) * 100);
    const word = conf >= 70 ? 'segura' : conf >= 40 ? 'probable' : 'dudosa';
    const chords = (r.chords || []).map((c, i) => `<span class="kc${i === 0 ? ' t' : ''}${i === 7 ? ' x' : ''}" title="${esc(r.chordsEs?.[i] || '')}"><b>${pretty(c)}</b><small>${esc(r.degrees?.[i] || '')}</small></span>`).join('');
    const alts = (r.alternatives || []).slice(0, 2).map((a) => `${pretty(a.key)}`).join(' · ');
    const capo = r.capo ? `<div class="krow"><span>Guitarra</span><b>Capo ${r.capo.fret} · figuras de ${pretty(r.capo.shapeEs)}</b></div>` : '';
    const tuning = Math.abs(+r.tuningCents || 0) >= 3
      ? `<div class="krow"><span>Afinación</span><b class="num">A = ${(+r.tuningHz).toFixed(1)} Hz <em>(${r.tuningCents > 0 ? '+' : '−'}${Math.abs(r.tuningCents)} cents)</em></b></div>` : '';
    const secs = (r.sections || []).length > 1
      ? `<div class="ksec"><div class="kh2">CAMBIA DE TONO</div>${r.sections.map((s) => `<div class="ks"><span class="num">${fmt(s.start)}–${fmt(s.end)}</span><b>${pretty(s.key)}</b><em class="num">${pretty(s.english)}</em></div>`).join('')}</div>` : '';
    panel.innerHTML = `<div class="kh">TONALIDAD${stale ? '<span class="kwarn">Cambiaron las pistas: vuelve a detectar</span>' : ''}</div>
      <div class="kbig"><div><b>${pretty(r.key)}</b><span class="kchord num">${pretty(r.english)}</span></div>
        <div class="kmeter" title="Confianza ${conf} %"><div class="km"><i style="width:${conf}%"></i></div><span class="num">${conf} % · ${word}</span></div></div>
      <div class="krow"><span>Relativa</span><b>${pretty(r.relative)} <em class="num">${pretty(r.relativeEnglish || '')}</em></b></div>
      ${alts ? `<div class="krow"><span>También podría ser</span><b class="kalt">${alts}</b></div>` : ''}
      ${capo}${tuning}
      <div class="kh2">ACORDES DE LA TONALIDAD</div>
      <div class="kchips">${chords}</div>
      ${secs}
      <div class="kfoot">${action}</div>`;
  }
  const go = panel.querySelector('#keyGo');
  if (go) go.addEventListener('click', detect);
  const r0 = chip.getBoundingClientRect();
  panel.style.left = Math.max(8, Math.min(r0.left, innerWidth - panel.offsetWidth - 8)) + 'px';
  panel.style.top = (r0.bottom + 8) + 'px';
}

// ── simulación (sin motor) ──
function simulate() {
  return new Promise((resolve) => {
    let p = 0;
    const id = setInterval(() => {
      p = Math.min(1, p + 0.12);
      progress = p; paintChip(); paintPanel();
      if (p >= 1) {
        clearInterval(id);
        resolve({
          key: 'La menor', tonic: 'La', mode: 'menor', english: 'Am', pitchClass: 9, minor: true, confidence: 0.82,
          relative: 'Do mayor', relativeEnglish: 'C',
          alternatives: [{ key: 'Do mayor', english: 'C', score: 0.12 }, { key: 'Mi menor', english: 'Em', score: 0.04 }, { key: 'Re menor', english: 'Dm', score: 0.01 }],
          tuningHz: 440, tuningCents: 0,
          chords: ['Am', 'Bdim', 'C', 'Dm', 'Em', 'F', 'G', 'E'],
          chordsEs: ['Lam', 'Si°', 'Do', 'Rem', 'Mim', 'Fa', 'Sol', 'Mi'],
          degrees: ['i', 'ii°', 'III', 'iv', 'v', 'VI', 'VII', 'V'],
          capo: null,
          sections: [{ start: 0.3, end: 166.2, key: 'La menor', english: 'Am', confidence: 0.8 },
                     { start: 166.2, end: 212.4, key: 'Si menor', english: 'Bm', confidence: 0.71 }],
          seconds: 214.0, clips: 4,
        });
      }
    }, 120);
  });
}
