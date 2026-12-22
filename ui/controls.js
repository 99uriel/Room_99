// Controles de pista que aparecen en dos lugares (encabezado y "Salida de la pista"):
// fader de volumen y perilla de paneo. Cualquier contenedor con data-tid los activa.

import { call } from './bridge.js';
import { store, hooks, trackById } from './store.js';
import { clamp, dbToPos, posToDb, fmtDb, setPan, startDrag, sendLatest, hasNext, toast } from './kit.js';

const PROP_FIELD = { volume: 'volume', pan: 'pan', mute: 'mute', solo: 'solo', arm: 'armed', name: 'name' };

// Pinta los valores de la pista en todos los lugares donde aparece (sin reconstruir nada).
export function syncTrack(id) {
  const t = trackById(id);
  if (!t) return;
  for (const root of document.querySelectorAll(`[data-tid="${CSS.escape(id)}"]`)) {
    const fill = root.querySelector('.vol > div'), w = (dbToPos(t.volume) * 100).toFixed(2) + '%';
    if (fill && fill.style.width !== w) fill.style.width = w;
    const vt = root.querySelector('.vt'), txt = fmtDb(t.volume);
    if (vt && vt.textContent !== txt) vt.textContent = txt;
    const pan = root.querySelector('.pan3');
    if (pan) setPan(pan, t.pan);
    const m = root.querySelector('.msb.m');
    if (m) m.classList.toggle('on', !!t.mute);
    const s = root.querySelector('.msb.s');
    if (s) s.classList.toggle('on', !!t.solo);
  }
}

// Cambia una propiedad: la UI responde al instante y el motor recibe el valor más nuevo.
export function setTrackProp(id, prop, value) {
  const t = trackById(id);
  if (!t) return;
  t[PROP_FIELD[prop]] = value;
  if (prop === 'arm' && value) for (const o of store.state.tracks) if (o !== t) o.armed = false;
  syncTrack(id);
  hooks.trackChanged(id, prop);
  const key = id + ':' + prop;
  sendLatest(key, () => call('setTrack', id, prop, value).then((res) => {
    if (!res || res.id !== id || hasNext(key)) return;
    const cur = trackById(id);
    if (!cur) return;
    // (si ya iba un valor más nuevo en camino, hasNext lo evitó arriba)
    const f = PROP_FIELD[prop];   // solo lo que se cambió: lo demás de la respuesta puede ser más viejo que otro control movido enseguida
    if (f in res) cur[f] = res[f];
    syncTrack(id);
  }).catch((e) => { console.error(e); toast('El motor no aceptó el cambio', 'error'); }));
}

function tidOf(el) {
  const r = el.closest('[data-tid]');
  return r ? r.dataset.tid : null;
}

// paneo redondeado, con retén en el centro salvo en ajuste fino
const panOf = (u, fine) => {
  const p = Math.round(clamp(u, -1, 1) * 100) / 100;
  return !fine && Math.abs(p) < 0.025 ? 0 : p;
};

// fader: clic para saltar, arrastre horizontal (Mayús = fino, sin saltar), doble clic = 0 dB, rueda = ±0.5 dB
// paneo: arrastre vertical (Mayús = fino), doble clic = centro, rueda = ±5
document.addEventListener('pointerdown', (ev) => {
  const vol = ev.target.closest('.vol');
  const pan = vol ? null : ev.target.closest('.pan3');
  const el = vol || pan;
  const id = el && tidOf(el);
  const t = id && trackById(id);
  if (!t || ev.button !== 0) return;
  ev.preventDefault();
  if (!t.stem) hooks.selectTrack(id);   // las partes de la original no tienen pedalera propia
  if (vol) {
    const width = vol.getBoundingClientRect().width || 1;
    let u = dbToPos(t.volume);
    if (!ev.shiftKey) {
      u = (ev.clientX - vol.getBoundingClientRect().left) / width;
      setTrackProp(id, 'volume', posToDb(u));
    }
    // relativo desde aquí (u no se limita, así el fader sigue al puntero al volver de un extremo)
    startDrag(ev, (dx, dy, e, sx) => {
      u += (sx / width) * (e.shiftKey ? 0.15 : 1);
      const db = posToDb(u, e.shiftKey ? 10 : 2);
      if (db !== trackById(id)?.volume) setTrackProp(id, 'volume', db);
    }, null, vol);
    return;
  }
  let u = t.pan || 0;
  startDrag(ev, (dx, dy, e, sx, sy) => {
    u = clamp(u - sy / (e.shiftKey ? 600 : 120), -1, 1);
    const p = panOf(u, e.shiftKey);
    if (p !== trackById(id)?.pan) setTrackProp(id, 'pan', p);
  }, null, pan);
});

document.addEventListener('dblclick', (ev) => {
  const vol = ev.target.closest('.vol');
  if (vol && tidOf(vol)) { setTrackProp(tidOf(vol), 'volume', 0); return; }
  const pan = ev.target.closest('.pan3');
  if (pan && tidOf(pan)) setTrackProp(tidOf(pan), 'pan', 0);
});

// La rueda se escucha en cada control (no en todo el documento) para que el scroll
// de las pistas y de la pedalera no tenga que esperar al hilo principal.
function onWheel(ev) {
  const el = ev.currentTarget;
  const t = trackById(tidOf(el));
  if (!t) return;
  ev.preventDefault();
  const dir = ev.deltaY < 0 ? 1 : -1, fine = ev.shiftKey;
  if (el.classList.contains('vol')) {
    const q = fine ? 10 : 2;   // pasos de 0.1 o 0.5 dB
    setTrackProp(t.id, 'volume', clamp(Math.round((t.volume + dir / q) * q) / q, -60, 6));
  } else setTrackProp(t.id, 'pan', panOf(t.pan + dir * (fine ? 0.01 : 0.05), fine));
}
export function bindWheel(root) {
  for (const el of root.querySelectorAll('.vol, .pan3')) el.addEventListener('wheel', onWheel, { passive: false });
}
