// Room 99 · interfaz. Arranque, barra superior, transporte, medidores y teclado.

import { call, on, isMock } from './bridge.js';
import { $, clamp, fmtTime, toast, openMenu, closeMenu, menuIsFor, dragState } from './kit.js';
import { store, hooks, trackById, clipById } from './store.js';
import './controls.js';
import * as TL from './timeline.js';
import * as BD from './board.js';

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
  store.state = st;
  if (st.transport) Object.assign(store.tick, st.transport);
  if (!trackById(store.selTrack)) {
    const t = st.tracks.find((x) => x.armed) || st.tracks.find((x) => x.kind === 'mine') || st.tracks[0];
    store.selTrack = t ? t.id : null;
  }
  if (store.selClip && !clipById(store.selClip)) store.selClip = null;
  renderTop();
  TL.measure();
  TL.renderRuler();
  TL.renderTracks();
  BD.renderBoard();
  paintTick(true);
}
function flushPending() {
  if (store.pendingState && dragState.n === 0 && !store.editing) applyState(store.pendingState);
}
dragState.onIdle = flushPending;

function applyTransport(T) {
  if (!T || typeof T !== 'object') return;
  const { playing, recording, position, looping, loopStart, loopEnd } = T;
  Object.assign(store.tick, { playing, recording, position, looping, loopStart, loopEnd });
  paintTick();
}

function selectTrack(id) {
  if (!id || id === store.selTrack || !trackById(id)) return;
  store.selTrack = id;
  TL.markSelection();
  BD.renderBoard();
}

function trackChanged(id, prop) {
  if (prop === 'mute' || prop === 'solo') TL.updateQuiet();
  if (prop === 'arm') { TL.refreshSubs(); P.status = null; paintTick(); }
  if (prop === 'name') { BD.updateChainName(); P.status = null; paintTick(); }
}

Object.assign(hooks, { applyState, applyTransport, selectTrack, trackChanged, flushPending, seek });

// ── barra superior ──
function renderTop() {
  const st = store.state, d = st.device || {};
  el.sessName.textContent = st.session?.name || 'Sesión sin nombre';
  const sr = +d.sampleRate;
  el.sessSub.textContent = d.name ? `${d.name}${sr ? ' · ' + (sr / 1000).toFixed(1).replace(/\.0$/, '') + ' kHz' : ''}` : 'Sin dispositivo de audio';
  el.sessSub.title = st.session?.folder || '';
  el.inputName.textContent = st.currentInput || 'Sin entrada';
  el.latChip.textContent = d.latencyMs != null && isFinite(d.latencyMs) ? `Latencia ${(+d.latencyMs).toFixed(1)} ms` : 'Ajustes de audio';
  el.singTg.classList.toggle('on', !!st.singMode);
  el.mtrLabel.textContent = 'ENTRADA · ' + (st.currentInput || 'ninguna').toLocaleUpperCase('es-MX');
  el.clkLen.textContent = '/ ' + fmtTime(st.length);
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
  items.push({ sep: true }, { label: 'Ajustes de audio…', onClick: () => call('audioSettings') });
  openMenu(el.inputChip, items, { align: 'right' });
});
el.latChip.addEventListener('click', () => call('audioSettings'));
el.btnAssist.addEventListener('click', () => toast('Muy pronto'));

// exportar WAV
let exporting = false;
function exportLabel(p) {
  const pc = Math.round(clamp(+p || 0, 0, 1) * 100);
  el.btnExport.textContent = `Exportando ${pc} %`;
  el.btnExport.style.setProperty('--p', pc + '%');
}
const n1 = (x) => (Math.round(+x * 10) / 10).toFixed(1);   // con guion normal
el.btnExport.addEventListener('click', async () => {
  if (exporting) return;
  exporting = true;
  el.btnExport.disabled = true;
  el.btnExport.classList.add('busy');
  exportLabel(0);
  try {
    const res = await call('exportWav');
    if (!res) toast('Exportación cancelada');
    else if (res.error) toast('No se pudo exportar: ' + res.error, 'error');
    else toast(`Listo: ${n1(res.lufs)} LUFS · pico ${n1(res.truePeak)} dBTP`);
  } catch (e) {
    toast('No se pudo exportar', 'error');
  } finally {
    exporting = false;
    el.btnExport.disabled = false;
    el.btnExport.classList.remove('busy');
    el.btnExport.style.removeProperty('--p');
    el.btnExport.textContent = 'Exportar WAV';
  }
});
on('exportProgress', (m) => { if (exporting && m) exportLabel(m.progress); });

// ── transporte ──
function tr(action, ...args) {
  return call('transport', action, ...args).then(applyTransport).catch((e) => console.error(e));
}
function seek(sec) {
  store.tick.position = sec;
  paintTick();
  tr('seek', sec);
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
  if (t.looping) { t.looping = false; paintTick(); return tr('loop', false); }
  if (t.loopEnd - t.loopStart >= 0.5) { t.looping = true; paintTick(); return tr('loop', true); }
  let a = clamp(Math.round((t.position || 0) * 10) / 10, 0, L);
  const b = Math.min(L, a + 20);
  if (b - a < 20) a = Math.max(0, b - 20);
  Object.assign(t, { looping: true, loopStart: a, loopEnd: b });
  paintTick();
  return tr('loop', true, a, b);
}
el.btnStart.addEventListener('click', () => tr('start'));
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

// ── medidores ──
const SEGS = 24;
const segEls = [], segCls = [];
for (let i = 0; i < SEGS; i++) {
  const s = document.createElement('span');
  if (i >= 21) s.className = 'r';
  el.segs.appendChild(s);
  segEls.push(s);
  segCls.push(s.className);
}
const M = { inDb: -100, peak: -100, peakT: 0, oL: -100, oR: -100, last: performance.now(), txtT: 0, txt: '' };

function meters(t) {
  const now = performance.now();
  const dt = Math.min(0.25, (now - M.last) / 1000);
  M.last = now;
  const fall = 28 * dt;  // dB por tick
  const inDb = isFinite(t.inputDb) ? t.inputDb : -100;
  M.inDb = Math.max(inDb, M.inDb - fall);
  if (inDb >= M.peak) { M.peak = inDb; M.peakT = now; } else if (now - M.peakT > 900) M.peak -= 30 * dt;
  const lit = clamp(Math.round(((M.inDb + 60) / 60) * SEGS), 0, SEGS);
  const pk = Math.round(((M.peak + 60) / 60) * SEGS) - 1;
  for (let i = 0; i < SEGS; i++) {
    const onSeg = i < lit || (i === pk && pk >= lit);
    const c = (i >= 21 ? 'r' : '') + (onSeg ? (i >= 21 ? ' a' : i < 16 ? 'a' : 'b') : '');
    if (c !== segCls[i]) { segCls[i] = c; segEls[i].className = c; }
  }
  if (now - M.txtT > 180) {
    M.txtT = now;
    const txt = M.inDb <= -59.5 ? '-60 dB' : Math.round(M.inDb) + ' dB';   // Cooper Black: guion normal
    if (txt !== M.txt) { M.txt = txt; el.mtrDb.textContent = txt; }
  }
  M.oL = Math.max(isFinite(t.outL) ? t.outL : -100, M.oL - fall);
  M.oR = Math.max(isFinite(t.outR) ? t.outR : -100, M.oR - fall);
  BD.setOutMeter(clamp((M.oL + 60) / 60, 0, 1), clamp((M.oR + 60) / 60, 0, 1));
}

// ── tick: solo toca lo que cambió ──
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
function paintTick(force) {
  const t = store.tick;
  if (!store.state) return;
  const pos = Math.max(0, +t.position || 0);
  const tenths = Math.floor(pos * 10 + 1e-6);
  if (force || tenths !== P.tenths) {
    P.tenths = tenths;
    el.clkMain.textContent = fmtTime(pos);
    el.clkTenth.textContent = '.' + (tenths % 10);
  }
  if (force || t.playing !== P.playing) {
    P.playing = !!t.playing;
    el.btnPlay.innerHTML = t.playing ? ICON_STOP : ICON_PLAY;
    el.btnPlay.classList.toggle('on', !!t.playing);
    el.btnPlay.title = t.playing ? 'Detener (Espacio)' : 'Reproducir (Espacio)';
  }
  if (force || t.recording !== P.recording) {
    if (t.recording && !P.recording) store.recStart = pos;
    if (!t.recording) store.recStart = null;
    P.recording = !!t.recording;
    el.btnRec.classList.toggle('on', !!t.recording);
    el.btnRec.title = t.recording ? 'Detener grabación (R)' : 'Grabar (R)';
  }
  if (force || t.looping !== P.looping) {
    P.looping = !!t.looping;
    el.btnLoop.classList.toggle('on', !!t.looping);
  }
  const s = statusOf(t);
  if (force || s.text !== P.status) {
    P.status = s.text;
    el.status.textContent = s.text;
    el.status.className = s.cls;
  }
  TL.updatePlayhead(pos, force);
  TL.updateLoop(force);
  if (t.recording || force) TL.updateRecClip();
}

on('tick', (t) => {
  if (!t) return;
  Object.assign(store.tick, t);
  paintTick();
  meters(store.tick);
});
on('state', applyState);
on('toast', (m) => { if (m && m.message) toast(m.message, m.kind); });

// ── teclado ──
addEventListener('keydown', (e) => {
  const tg = e.target;
  if (tg && (tg.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(tg.tagName))) return;
  if (e.ctrlKey || e.metaKey || e.altKey) return;
  if (tg && tg.tagName === 'BUTTON' && (e.key === ' ' || e.key === 'Enter')) return; // botón con foco de teclado
  switch (e.key) {
    case ' ': e.preventDefault(); if (!e.repeat) tr('toggle'); break;
    case 'r': case 'R': e.preventDefault(); if (!e.repeat) record(); break;
    case 'Home': case 'Enter': e.preventDefault(); tr('start'); break;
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
    TL.updatePlayhead(store.tick.position, true);
    TL.updateLoop(true);
  });
}).observe(el.rows);

// ── arranque ──
if (isMock) console.info('Room 99: sin motor (window.__JUCE__), usando la simulación de mock.js');
call('getState').then(applyState).catch((e) => { console.error(e); toast('No se pudo leer la sesión del motor', 'error'); });

