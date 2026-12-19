// Room 99 · interfaz. Arranque, barra superior, transporte, medidores y teclado.

import { call, on, isMock } from './bridge.js';
import { $, clamp, fmtTime, toast, openMenu, closeMenu, menuIsFor, dragState } from './kit.js';
import { store, hooks, trackById, clipById } from './store.js';
import './controls.js';
import * as TL from './timeline.js';
import * as BD from './board.js';
import { initHome } from './home.js';
import { toggleAssistant } from './assistant.js';
import './tuner.js';
import * as KEY from './key.js';
import * as LYRICS from './lyrics.js';
import { undo, redo, syncExtras } from './extras.js';
import { openClipDialog } from './clip.js';
import { syncMaster } from './master.js';
import { openLevelTest } from './level.js';

const el = {};
for (const id of ['sessName', 'sessSub', 'inputChip', 'inputName', 'latChip', 'btnAssist', 'btnExport', 'clkMain', 'clkTenth', 'clkLen',
  'status', 'btnStart', 'btnPlay', 'btnRec', 'btnLoop', 'singMode', 'singTg', 'mtrLabel', 'mtrDb', 'segs', 'rows']) el[id] = document.getElementById(id);

const ICON_PLAY = '<svg viewBox="0 0 24 24" fill="currentColor"><path d="M8 5.6v12.8a1.1 1.1 0 0 0 1.66.95l10.3-6.4a1.1 1.1 0 0 0 0-1.9L9.66 4.65A1.1 1.1 0 0 0 8 5.6z"/></svg>';
const ICON_STOP = '<svg viewBox="0 0 24 24" fill="currentColor"><rect x="6" y="6" width="12" height="12" rx="2.4"/></svg>';

// ── estado ──
function applyState(st) {
  if (!st || typeof st !== 'object' || !Array.isArray(st.tracks)) return;
  if (dragState.n > 0 || store.editing) { store.pendingState = st; return; }
  store.pendingState = null;
  for (const t of st.tracks) if (!Array.isArray(t.clips)) t.clips = [];
  // las partes separadas por la IA viven dentro de la maqueta, que va fija arriba
  const stems = st.tracks.filter((t) => t.stem);
  st.tracks = st.tracks.filter((t) => !t.stem);
  const mq = st.tracks.find((t) => t.id === st.maqueta);
  if (mq) { mq.maqueta = true; mq.stems = stems; st.tracks = [mq, ...st.tracks.filter((t) => t !== mq)]; }
  store.state = st;
  if (st.transport) Object.assign(store.tick, st.transport);
  if (!trackById(store.selTrack)) {
    const t = st.tracks.find((x) => x.armed) || st.tracks.find((x) => x.kind === 'mine') || st.tracks[0];
    store.selTrack = t ? t.id : null;
  }
  if (store.selClip && !clipById(store.selClip)) store.selClip = null;
  renderTop();
  KEY.sync(st);
  syncExtras(st);
  syncMaster(st);
  TL.renderTracks();
  BD.refreshBoard();
  syncClock();
  paint(true);
}
function flushPending() {
  if (store.pendingState && dragState.n === 0 && !store.editing) applyState(store.pendingState);
}
dragState.onIdle = flushPending;

function applyTransport(T) {
  if (!T || typeof T !== 'object') return;
  const { playing, recording, position, looping, loopStart, loopEnd } = T;
  Object.assign(store.tick, { playing, recording, position, looping, loopStart, loopEnd });
  syncClock(true);
  paint();
}

function selectTrack(id) {
  if (!id || id === store.selTrack || !trackById(id)) return;
  store.selTrack = id;
  TL.markSelection();
  BD.renderBoard();
}

function trackChanged(id, prop) {
  if (prop === 'mute' || prop === 'solo') TL.updateQuiet();
  if (prop === 'arm') { TL.refreshSubs(); P.status = null; paint(); }
  if (prop === 'name') { BD.updateChainName(); P.status = null; paint(); }
}

Object.assign(hooks, { applyState, applyTransport, selectTrack, trackChanged, flushPending, seek });

// ── barra superior ──
const setText = (e, v) => { if (e.textContent !== v) e.textContent = v; };   // sin tocar el DOM si no cambió
function renderTop() {
  const st = store.state, d = st.device || {};
  setText(el.sessName, st.session?.name || 'Sesión sin nombre');
  const sr = +d.sampleRate;
  setText(el.sessSub, d.name ? `${d.name}${sr ? ' · ' + (sr / 1000).toFixed(1).replace(/\.0$/, '') + ' kHz' : ''}` : 'Sin dispositivo de audio');
  el.sessSub.title = st.session?.folder || '';
  setText(el.inputName, st.currentInput || 'Sin entrada');
  el.inputChip.title = st.currentInput ? 'Entrada de audio: ' + st.currentInput : 'Entrada de audio';
  setText(el.latChip, d.latencyMs != null && isFinite(d.latencyMs) ? `Latencia ${(+d.latencyMs).toFixed(1)} ms` : 'Ajustes de audio');
  el.singTg.classList.toggle('on', !!st.singMode);
  setText(el.mtrLabel, 'ENTRADA · ' + (st.currentInput || 'ninguna').toLocaleUpperCase('es-MX'));
  el.mtrLabel.title = st.currentInput || '';
  setText(el.clkLen, '/ ' + fmtTime(st.length));
}

el.inputChip.addEventListener('click', () => {
  if (menuIsFor(el.inputChip)) { closeMenu(); return; }
  const st = store.state;
  if (!st) return;
  const items = [{ head: 'ENTRADA DE AUDIO' }];
  if (!st.inputs?.length) items.push({ text: 'No hay entradas disponibles.' });
  for (const name of st.inputs || []) {
    items.push({ label: name, checked: name === st.currentInput, onClick: () => call('setInput', name).then(applyState) });
  }
  items.push({ sep: true }, { label: 'Prueba de nivel…', onClick: openLevelTest }, { label: 'Ajustes de audio…', onClick: () => call('audioSettings') });
  openMenu(el.inputChip, items, { align: 'right' });
});
el.latChip.addEventListener('click', () => call('audioSettings'));
document.querySelector('.scr2').addEventListener('click', openLevelTest);
el.btnAssist.addEventListener('click', toggleAssistant);

// exportar WAV
let exporting = false;
function exportLabel(p) {
  const pc = Math.round(clamp(+p || 0, 0, 1) * 100);
  el.btnExport.textContent = `Exportando ${pc} %`;
  el.btnExport.style.setProperty('--p', pc + '%');
}
const n1 = (x) => (Math.round(+x * 10) / 10).toFixed(1);   // con guion normal
el.btnExport.addEventListener('click', () => {
  if (exporting) return;
  if (menuIsFor(el.btnExport)) { closeMenu(); return; }
  openMenu(el.btnExport, [
    { head: 'EXPORTAR LA CANCIÓN' },
    { label: 'WAV', sub: 'máxima calidad', onClick: () => exportAs('wav') },
    { label: 'MP3', sub: 'para compartir · 320 kbps', onClick: () => exportAs('mp3') },
    { label: 'Clip para redes', sub: 'video vertical', onClick: () => openClipDialog((o) => exportAs('clip', o)) },
  ], { align: 'right' });
});
async function exportAs(fmt, clipOpts) {
  if (exporting) return;
  exporting = true;
  el.btnExport.disabled = true;
  el.btnExport.classList.add('busy');
  exportLabel(0);
  try {
    const res = fmt === 'clip' ? await call('exportClip', clipOpts) : await call('exportWav', fmt);
    if (!res) toast('Exportación cancelada');
    else if (res.error) toast('No se pudo exportar: ' + res.error, 'error');
    else if (fmt === 'clip') toast(`Clip listo: ${Math.round(res.seconds)} s de video`);
    else toast(`Listo: ${n1(res.lufs)} LUFS · pico ${n1(res.truePeak)} dBTP`);
  } catch (e) {
    toast('No se pudo exportar', 'error');
  } finally {
    exporting = false;
    el.btnExport.disabled = false;
    el.btnExport.classList.remove('busy');
    el.btnExport.style.removeProperty('--p');
    el.btnExport.textContent = 'Exportar';
  }
}
document.getElementById('btnUndo').addEventListener('click', undo);
document.getElementById('btnRedo').addEventListener('click', redo);
on('exportProgress', (m) => { if (exporting && m) exportLabel(m.progress); });

// ── transporte ──
function tr(action, ...args) {
  return call('transport', action, ...args).then(applyTransport).catch((e) => console.error(e));
}
// salto local inmediato; hasta que el motor conteste se ignoran los ticks que traen la posición vieja
function jump(sec) {
  store.tick.position = sec;
  syncClock(true);
  C.hold = performance.now() + 400;
  paint();
}
function seek(sec) {
  jump(sec);
  tr('seek', sec);
}
function toStart() {
  const t = store.tick;
  jump(t.looping && t.loopEnd - t.loopStart >= 0.5 ? t.loopStart : 0);
  tr('start');
}
function record() {
  const st = store.state;
  if (!st) return;
  if (!store.tick.recording && !st.tracks.some((t) => t.armed)) {
    toast('Arma una pista primero: el círculo rojo junto a su nombre.', 'error');
    return;
  }
  tr('record');
}
function toggleLoop() {
  const t = store.tick, L = store.state?.length || 60;
  if (t.looping) { t.looping = false; paint(); return tr('loop', false); }
  if (t.loopEnd - t.loopStart >= 0.5) { t.looping = true; paint(); return tr('loop', true); }
  let a = clamp(Math.round((t.position || 0) * 10) / 10, 0, L);
  const b = Math.min(L, a + 20);
  if (b - a < 20) a = Math.max(0, b - 20);
  Object.assign(t, { looping: true, loopStart: a, loopEnd: b });
  paint();
  return tr('loop', true, a, b);
}
el.btnStart.addEventListener('click', toStart);
el.btnPlay.addEventListener('click', () => tr('toggle'));
el.btnRec.addEventListener('click', record);
el.btnLoop.addEventListener('click', toggleLoop);
el.singMode.addEventListener('click', () => {
  const st = store.state;
  if (!st) return;
  st.singMode = !st.singMode;
  el.singTg.classList.toggle('on', st.singMode);
  call('setSingMode', st.singMode).then(applyState);
});

// ── posición: el motor manda ticks a ~30 Hz; entre tick y tick se avanza con el reloj
// del navegador para que el cabezal y el reloj se muevan a la frecuencia de la pantalla ──
const C = { base: 0, at: 0, run: false, hold: 0 };   // posición = base + (ahora − at) mientras run
function posAt(now) {
  if (!C.run) return C.base;
  const t = store.tick, span = t.loopEnd - t.loopStart;
  let p = C.base + Math.max(0, now - C.at) / 1000;
  if (t.looping && !t.recording && span >= 0.5 && C.base < t.loopEnd && p >= t.loopEnd) p = t.loopStart + ((p - t.loopEnd) % span);
  return Math.min(p, store.state ? store.state.length : p);
}
// snap: saltar exacto (seek, play/stop, respuesta del motor). Si no, el error que traiga el tick
// (jitter de entrega) se corrige de a poco, máx. 8 ms por tick: nunca retrocede ni se aleja del motor.
function syncClock(snap) {
  const now = performance.now();
  if (!snap && now < C.hold) return;
  if (snap) C.hold = 0;
  const t = store.tick, pos = Math.max(0, +t.position || 0), run = !!t.playing;
  const cur = posAt(now), err = pos - cur;
  if (snap || !run || !C.run || Math.abs(err) > 0.1) { C.base = pos; C.run = run; }
  else C.base = cur + clamp(err * 0.25, -0.008, 0.008);
  C.at = now;
  kick();
}

// ── medidores: subida inmediata, caída suave (~300 ms) ──
const SEGS = 24;
const segEls = [], segCls = [];
for (let i = 0; i < SEGS; i++) {
  const s = document.createElement('span');
  if (i >= 21) s.className = 'r';
  el.segs.appendChild(s);
  segEls.push(s);
  segCls.push(s.className);
}
const M = { inp: 0, peak: 0, peakT: 0, l: 0, r: 0, last: 0, txtT: 0, txt: '' };
const lvl = (db) => clamp(((isFinite(db) ? db : -100) + 60) / 60, 0, 1);   // −60..0 dB → 0..1

// devuelve true si algo sigue cayendo (hace falta otro cuadro)
function meters(now) {
  const dt = clamp((now - M.last) / 1000, 0, 0.1);
  M.last = now;
  const k = 1 - Math.exp(-dt / 0.1);
  const t = store.tick, tIn = lvl(t.inputDb), tL = lvl(t.outL), tR = lvl(t.outR);
  const ease = (cur, tg) => (tg >= cur ? tg : cur + (tg - cur) * k);
  M.inp = ease(M.inp, tIn);
  M.l = ease(M.l, tL);
  M.r = ease(M.r, tR);
  if (M.inp >= M.peak) { M.peak = M.inp; M.peakT = now; } else if (now - M.peakT > 900) M.peak = Math.max(M.inp, M.peak - 0.5 * dt);
  const lit = Math.round(M.inp * SEGS), pk = Math.round(M.peak * SEGS) - 1;
  for (let i = 0; i < SEGS; i++) {
    const onSeg = i < lit || (i === pk && pk >= lit);
    const c = (i >= 21 ? 'r' : '') + (onSeg ? (i >= 21 ? ' a' : i < 16 ? 'a' : 'b') : '');
    if (c !== segCls[i]) { segCls[i] = c; segEls[i].className = c; }
  }
  if (now - M.txtT > 180) {
    M.txtT = now;
    const db = M.inp * 60 - 60;
    const txt = db <= -59.5 ? '-60 dB' : Math.round(db) + ' dB';   // Cooper Black: guion normal
    if (txt !== M.txt) { M.txt = txt; el.mtrDb.textContent = txt; }
  }
  BD.setOutMeter(M.l, M.r);
  const e = 0.001;
  return M.inp > tIn + e || M.l > tL + e || M.r > tR + e || M.peak > M.inp + e;
}

// ── pintado: solo toca lo que cambió ──
const P = { tenths: null, playing: null, recording: null, looping: null, status: null };
function statusOf(t) {
  let text, cls;
  if (t.recording) {
    const a = store.state.tracks.find((x) => x.armed);
    text = 'GRABANDO' + (a ? ' · ' + a.name.toLocaleUpperCase('es-MX') : '');
    cls = 'rec';
  } else if (t.playing) { text = 'REPRODUCIENDO'; cls = ''; } else { text = 'DETENIDO'; cls = 'stop'; }
  if (t.looping) text += ' · BUCLE';
  return { text, cls };
}
// force: después de reconstruir las pistas o cambiar de tamaño (vuelve a colocar cabezal, bucle y toma)
function paint(force, now = performance.now()) {
  const t = store.tick;
  if (!store.state) return;
  const pos = posAt(now);
  const tenths = Math.floor(pos * 10 + 1e-6);
  if (tenths !== P.tenths) {
    P.tenths = tenths;
    el.clkMain.textContent = fmtTime(pos);
    el.clkTenth.textContent = '.' + (tenths % 10);
  }
  if (t.playing !== P.playing) {
    P.playing = !!t.playing;
    el.btnPlay.innerHTML = t.playing ? ICON_STOP : ICON_PLAY;
    el.btnPlay.classList.toggle('on', !!t.playing);
    el.btnPlay.title = t.playing ? 'Detener (Espacio)' : 'Reproducir (Espacio)';
  }
  if (t.recording !== P.recording) {
    if (t.recording && !P.recording) store.recStart = Math.max(0, +t.position || 0);
    if (!t.recording) store.recStart = null;
    P.recording = !!t.recording;
    el.btnRec.classList.toggle('on', !!t.recording);
    el.btnRec.title = t.recording ? 'Detener grabación (R)' : 'Grabar (R)';
  }
  if (t.looping !== P.looping) {
    P.looping = !!t.looping;
    el.btnLoop.classList.toggle('on', !!t.looping);
  }
  const s = statusOf(t);
  if (s.text !== P.status) {
    P.status = s.text;
    el.status.textContent = s.text;
    el.status.className = s.cls;
  }
  TL.updatePlayhead(pos, force);
  TL.updateLoop(force);
  TL.updateRecClip(pos, force);
}

// un solo bucle de requestAnimationFrame; se apaga solo cuando nada se mueve
let raf = 0;
function kick() { if (!raf) raf = requestAnimationFrame(frame); }
function frame(now) {
  raf = 0;
  paint(false, now);
  if (meters(now) || C.run) kick();
}

on('tick', (t) => {
  if (!t) return;
  Object.assign(store.tick, t);
  TL.updateKit();
  syncClock();
  kick();
});
on('state', applyState);
on('toast', (m) => { if (m && m.message) toast(m.message, m.kind); });

// ── teclado ──
addEventListener('keydown', (e) => {
  const tg = e.target;
  if (tg && (tg.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(tg.tagName))) return;
  if ((e.ctrlKey || e.metaKey) && !e.altKey) {
    const k = e.key.toLowerCase();
    if (k === 'z' && !e.shiftKey) { e.preventDefault(); undo(); }
    else if (k === 'y' || (k === 'z' && e.shiftKey)) { e.preventDefault(); redo(); }
    return;
  }
  if (e.ctrlKey || e.metaKey || e.altKey) return;
  if (tg && tg.tagName === 'BUTTON' && (e.key === ' ' || e.key === 'Enter')) return; // botón con foco de teclado
  switch (e.key) {
    case ' ': e.preventDefault(); if (!e.repeat) tr('toggle'); break;
    case 'r': case 'R': e.preventDefault(); if (!e.repeat) record(); break;
    case 'Home': case 'Enter': e.preventDefault(); if (!e.repeat) toStart(); break;
    case 'l': case 'L': e.preventDefault(); if (!e.repeat) toggleLoop(); break;
    case 'Escape': closeMenu(); break;
    default:
  }
});
// con el mouse, los botones no se quedan con el foco (así Espacio siempre es play/stop)
document.addEventListener('mousedown', (e) => {
  if (e.target.closest('button') && !(document.activeElement && document.activeElement.tagName === 'INPUT')) e.preventDefault();
});

// ── tamaño ──
let rz = 0;
new ResizeObserver(() => {
  if (rz) return;
  rz = requestAnimationFrame(() => {
    rz = 0;
    if (!store.state) return;
    TL.measure();
    TL.renderRuler();
    TL.drawWaves();
    paint(true);
  });
}).observe(el.rows);

// ── arranque ──
if (isMock) console.info('Room 99: sin motor (window.__JUCE__), usando la simulación de mock.js');
initHome({ onState: applyState });
LYRICS.initLyrics({ shortcut: 'y' });   // T es del afinador
KEY.onResult((r) => LYRICS.setSuggestedChords(r.chords, r.english));
call('getState').then(applyState).catch((e) => { console.error(e); toast('No se pudo leer la sesión del motor', 'error'); });

