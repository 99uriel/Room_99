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
    const fill = root.querySelector('.vol > div');
    if (fill) fill.style.width = (dbToPos(t.volume) * 100).toFixed(2) + '%';
    const vt = root.querySelector('.vt');
    if (vt) vt.textContent = fmtDb(t.volume);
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
    const { clips, ...rest } = res;
    Object.assign(cur, rest);
    if (Array.isArray(clips)) cur.clips = clips;
    syncTrack(id);
  }).catch((e) => { console.error(e); toast('El motor no aceptó el cambio', 'error'); }));
}

function tidOf(el) {
  const r = el.closest('[data-tid]');
  return r ? r.dataset.tid : null;
}

// fader: clic para saltar, arrastre horizontal, doble clic = 0 dB, rueda = ±0.5 dB
document.addEventListener('pointerdown', (ev) => {
  const vol = ev.target.closest('.vol');
  if (vol) {
    const id = tidOf(vol);
    if (!id) return;
    ev.preventDefault();
    hooks.selectTrack(id);
    const r = vol.getBoundingClientRect();
    const apply = (x) => setTrackProp(id, 'volume', posToDb((x - r.left) / r.width));
    apply(ev.clientX);
    const target = vol;
    startDrag({ button: ev.button, currentTarget: target, pointerId: ev.pointerId, clientX: ev.clientX, clientY: ev.clientY },
      (dx, dy, e) => apply(e.clientX), null);
    return;
  }
  const pan = ev.target.closest('.pan3');
  if (pan) {
    const id = tidOf(pan);
    const t = trackById(id);
    if (!t) return;
    ev.preventDefault();
    hooks.selectTrack(id);
    const p0 = t.pan || 0;
    startDrag({ button: ev.button, currentTarget: pan, pointerId: ev.pointerId, clientX: ev.clientX, clientY: ev.clientY },
      (dx, dy) => {
        let p = clamp(p0 - dy / 120, -1, 1);
        p = Math.round(p * 100) / 100;
        if (Math.abs(p) < 0.025) p = 0;
        if (p !== trackById(id)?.pan) setTrackProp(id, 'pan', p);
      }, null);
  }
});

document.addEventListener('dblclick', (ev) => {
  const vol = ev.target.closest('.vol');
  if (vol && tidOf(vol)) { setTrackProp(tidOf(vol), 'volume', 0); return; }
  const pan = ev.target.closest('.pan3');
  if (pan && tidOf(pan)) setTrackProp(tidOf(pan), 'pan', 0);
});

document.addEventListener('wheel', (ev) => {
  const vol = ev.target.closest('.vol');
  const pan = vol ? null : ev.target.closest('.pan3');
  const el = vol || pan;
  if (!el) return;
  const t = trackById(tidOf(el));
  if (!t) return;
  ev.preventDefault();
  const dir = ev.deltaY < 0 ? 1 : -1;
  if (vol) setTrackProp(t.id, 'volume', clamp(Math.round((t.volume + dir * 0.5) * 2) / 2, -60, 6));
  else {
    let p = clamp(Math.round((t.pan + dir * 0.05) * 100) / 100, -1, 1);
    if (Math.abs(p) < 0.025) p = 0;
    setTrackProp(t.id, 'pan', p);
  }
}, { passive: false });
