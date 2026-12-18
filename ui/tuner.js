// Room 99 · afinador cromático (ver docs/AFINADOR.md).
// Vive en el hueco izquierdo de la barra de transporte (#tunerSlot): cerrado es un botón
// "Afinador"; abierto, una pantalla con la nota, la aguja de cents y los Hz.
// Con el motor usa setTuner / setTunerReference y escucha el evento "tuner" (~30 por segundo).
// Sin motor (navegador normal) simula una guitarra que se va afinando, para probar la interfaz.
// Tecla T abre y cierra. Por URL, ?afinador lo abre al cargar.

import { call, on, isMock } from './bridge.js';
import { openMenu, closeMenu, menuIsFor } from './kit.js';

const REF_KEY = 'room99.afinador.la';
const REFS = [430, 432, 435, 438, 439, 440, 441, 442, 443, 444, 445, 450];
const NAMES = ['Do', 'Do#', 'Re', 'Re#', 'Mi', 'Fa', 'Fa#', 'Sol', 'Sol#', 'La', 'La#', 'Si'];
const LETTERS = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const FORK = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M8 2.5v8a4 4 0 0 0 8 0v-8"/><path d="M12 14.5v7"/></svg>';

const el = {};
const P = { note: null, c: null, hz: null, st: null, ref: null };   // lo último pintado
let deck = null, isOpen = false;
let ref = loadRef();
let target = 0, shown = 0, half = 0, raf = 0, lastFrame = 0, lastText = 0;

function loadRef() {
  try { const v = +localStorage.getItem(REF_KEY); return v >= 430 && v <= 450 ? v : 440; } catch { return 440; }
}
function saveRef(v) {
  try { localStorage.setItem(REF_KEY, String(v)); } catch { /* sin almacenamiento */ }
}
const idle = () => ({ active: false, note: '', octave: 0, noteName: '', cents: 0, hz: 0, inTune: false, reference: ref });

// ── armado ──
function host() {
  let s = document.getElementById('tunerSlot');
  if (!s) {
    s = document.querySelector('.tp > div:empty');   // el hueco vacío de la barra de transporte
    if (s) s.classList.add('tun-host');
  }
  return s;
}

function build() {
  const h = host();
  if (!h) return false;
  deck = document.createElement('div');
  deck.className = 'deck tun-deck';
  deck.innerHTML = `
    <button class="tb tun-btn" type="button" title="Afinador (T)">${FORK}</button>
    <div class="tun-lab" title="Afinador (T)"><b>Afinador</b><small>guitarra, piano y voz</small></div>
    <div class="scr tun-scr idle">
      <div class="tun-note"><b>—</b><i></i><sub></sub></div>
      <div class="tun-mid">
        <div class="tun-scale"><div class="tun-zone"></div><div class="tun-fill"></div><div class="tun-ndl"></div></div>
        <div class="tun-row"><div class="tun-st"><span>TOCA UNA NOTA</span></div><button class="tun-ref" type="button" title="La de referencia"></button></div>
      </div>
      <div class="tun-read"><b class="tun-c"></b><span class="tun-hz"></span></div>
    </div>`;
  const q = (s) => deck.querySelector(s);
  Object.assign(el, {
    btn: q('.tun-btn'), lab: q('.tun-lab'), scr: q('.tun-scr'), scale: q('.tun-scale'), ndl: q('.tun-ndl'), fill: q('.tun-fill'),
    noteB: q('.tun-note b'), noteI: q('.tun-note i'), noteSub: q('.tun-note sub'),
    st: q('.tun-st span'), ref: q('.tun-ref'), c: q('.tun-c'), hz: q('.tun-hz'),
  });
  // rayas cada 10 cents, de -50 a +50
  for (let i = 0; i <= 10; i++) {
    const t = document.createElement('i');
    t.className = 'tk' + (i === 5 ? ' c' : i === 0 || i === 10 ? ' e' : '');
    t.style.left = i * 10 + '%';
    el.scale.insertBefore(t, el.scale.firstChild);
  }
  el.btn.addEventListener('click', toggleTuner);
  el.lab.addEventListener('click', toggleTuner);
  el.ref.addEventListener('click', refMenu);
  new ResizeObserver(() => { half = Math.max(0, el.scale.clientWidth / 2 - 2); paintNeedle(); }).observe(el.scale);
  h.appendChild(deck);
  paintRef();
  return true;
}

// ── pintar ──
function statusText(active, ok, cents) {
  if (!active) return 'TOCA UNA NOTA';
  if (ok) return 'AFINADO';
  const far = Math.abs(cents) > 20;
  if (cents < 0) return far ? 'MUY BAJO · SUBE' : 'SUBE UN POCO';
  return far ? 'MUY ALTO · BAJA' : 'BAJA UN POCO';
}

function paintRef() {
  const t = 'LA ' + ref;
  if (el.ref && t !== P.ref) { P.ref = t; el.ref.textContent = t; }
}

function render(r) {
  if (!r || typeof r !== 'object' || !el.scr) return;
  const active = !!r.active;
  const hasNote = typeof r.note === 'string' && r.note !== '';
  const cents = isFinite(+r.cents) ? +r.cents : 0;
  const ok = active && !!r.inTune;
  if (+r.reference >= 430 && +r.reference <= 450) ref = +r.reference;

  el.scr.classList.toggle('ok', ok);
  el.scr.classList.toggle('idle', !active);

  const noteKey = hasNote ? r.note + r.octave : '';
  if (noteKey !== P.note) {
    P.note = noteKey;
    el.noteB.textContent = hasNote ? r.note.replace('#', '') : '—';
    el.noteI.textContent = hasNote && r.note.includes('#') ? '#' : '';
    el.noteSub.textContent = hasNote ? String(r.octave) : '';
  }

  // Los números cambian a lo mucho ~11 veces por segundo (se leen mejor); la aguja va a 60 fps.
  const now = performance.now();
  if (now - lastText > 90 || !active) {
    lastText = now;
    const c = Math.round(cents);
    const ct = active ? (c > 0 ? '+' : c < 0 ? '-' : '') + Math.abs(c) : '';   // Cooper Black: guion normal
    if (ct !== P.c) { P.c = ct; el.c.innerHTML = ct ? `${ct}<em>¢</em>` : ''; }
    const hz = hasNote && +r.hz > 0 ? `${r.noteName} · ${(+r.hz).toFixed(1)} Hz` : '';
    if (hz !== P.hz) { P.hz = hz; el.hz.textContent = hz; }
  }

  const st = statusText(active, ok, cents);
  if (st !== P.st) { P.st = st; el.st.textContent = st; }
  paintRef();

  target = active ? clamp(cents, -50, 50) : 0;
  kick();
}

function paintNeedle() {
  if (!el.ndl) return;
  const k = shown / 50;
  el.ndl.style.transform = `translateX(${(k * half).toFixed(2)}px)`;
  el.fill.style.transform = `scaleX(${k.toFixed(4)})`;
}
function kick() {
  if (raf || !isOpen) return;
  lastFrame = performance.now();
  raf = requestAnimationFrame(frame);
}
function frame(t) {
  raf = 0;
  const dt = clamp((t - lastFrame) / 1000, 0, 0.1);
  lastFrame = t;
  shown += (target - shown) * (1 - Math.exp(-dt / 0.06));   // ~60 ms, sin rebote
  if (Math.abs(target - shown) < 0.02) shown = target;
  paintNeedle();
  if (shown !== target && isOpen) raf = requestAnimationFrame(frame);
}

// ── referencia (La = 440 Hz) ──
function setRef(hz) {
  ref = hz;
  saveRef(hz);
  paintRef();
  if (!isMock) call('setTunerReference', hz).then(render);
}
function refMenu() {
  if (menuIsFor(el.ref)) { closeMenu(); return; }
  const items = [{ head: 'LA DE REFERENCIA' }];
  for (const hz of REFS) items.push({ label: `La = ${hz} Hz`, sub: hz === 440 ? 'estándar' : '', checked: hz === ref, onClick: () => setRef(hz) });
  openMenu(el.ref, items, { align: 'right' });
}

// ── abrir / cerrar ──
export function openTuner() {
  if (isOpen || (!deck && !build())) return;
  isOpen = true;
  deck.classList.add('open');
  el.btn.classList.add('on');
  el.btn.title = 'Cerrar afinador (T)';
  shown = target = 0;
  paintNeedle();
  render(idle());
  if (isMock) { startSim(); return; }
  if (ref !== 440) call('setTunerReference', ref).then(render);
  call('setTuner', true).then(render);
}

export function closeTuner() {
  if (!isOpen) return;
  isOpen = false;
  deck.classList.remove('open');
  el.btn.classList.remove('on');
  el.btn.title = 'Afinador (T)';
  if (menuIsFor(el.ref)) closeMenu();
  if (raf) { cancelAnimationFrame(raf); raf = 0; }
  if (isMock) stopSim();
  else call('setTuner', false);
}

export function toggleTuner() { if (isOpen) closeTuner(); else openTuner(); }
export const isTunerOpen = () => isOpen;

on('tuner', (r) => { if (isOpen) render(r); });

addEventListener('keydown', (e) => {
  const tg = e.target;
  if (tg && (tg.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(tg.tagName))) return;
  if (e.ctrlKey || e.metaKey || e.altKey || e.repeat) return;
  if (e.key === 't' || e.key === 'T') { e.preventDefault(); toggleTuner(); }
});

// ── simulación sin motor: una guitarra que se va afinando, cuerda por cuerda ──
let sim = null;
function rng(a) {
  return () => {
    a |= 0; a = (a + 0x6D2B79F5) | 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
function startSim() {
  const strings = [45, 40, 50, 55, 59, 64];   // La2, Mi2, Re3, Sol3, Si3, Mi4 (MIDI)
  const rnd = rng(99);
  const LEN = 6.2, SOUND = 5.5;               // segundos por cuerda; los últimos 0.7 s en silencio
  let k = 0, t0 = performance.now(), start = -28, inTune = false;
  sim = setInterval(() => {
    let t = (performance.now() - t0) / 1000;
    if (t >= LEN) {
      k = (k + 1) % strings.length;
      t0 = performance.now(); t = 0; inTune = false;
      start = (rnd() < 0.5 ? -1 : 1) * (12 + rnd() * 26);
    }
    if (t >= SOUND) { render({ ...idle(), note: P.note ? NAMES[strings[k] % 12] : '', octave: Math.floor(strings[k] / 12) - 1 }); return; }
    const c = start * Math.exp(-t / 1.4) + 0.9 * Math.sin(t * 2.3) * Math.exp(-t / 2.5) + (rnd() - 0.5) * 0.7;
    inTune = Math.abs(c) < (inTune ? 4 : 3);
    const m = strings[k];
    const name = LETTERS[m % 12] + (Math.floor(m / 12) - 1);
    render({ active: true, note: NAMES[m % 12], octave: Math.floor(m / 12) - 1, noteName: name,
      cents: Math.round(c * 10) / 10, hz: Math.round(ref * Math.pow(2, (m + c / 100 - 69) / 12) * 10) / 10, inTune, reference: ref });
  }, 1000 / 30);
}
function stopSim() { clearInterval(sim); sim = null; }

// ── arranque ──
build();
if (!isMock) call('setTuner', false);   // tras recargar la interfaz, el motor no se queda escuchando
if (new URLSearchParams(location.search).has('afinador')) openTuner();
