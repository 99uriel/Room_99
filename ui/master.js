// Máster de la canción: preajustes, perillas, volumen final y medidor en vivo.
import { call, on } from './bridge.js';
import { store, hooks } from './store.js';
import { toast, startDrag, sendLatest, hasNext, MINUS } from './kit.js';

const PRESETS = [
  ['natural', 'Natural', 'casi sin tocar'], ['calido', 'Cálido', 'acústico, voz y guitarra'],
  ['brillante', 'Brillante', 'más aire y claridad'], ['pop', 'Pop', 'pegado y con cuerpo'],
  ['fuerte', 'Fuerte', 'para redes'], ['suave', 'Suave', 'balada, íntimo'],
];
const TARGETS = [[-14, 'Spotify', '−14'], [-11, 'Redes', '−11'], [-9, 'Fuerte', '−9']];
const KNOBS = [
  // clave, nombre, mín, máx, normal, texto
  ['bass', 'Graves', -6, 6, 0, (v) => sign(v)], ['mid', 'Medios', -6, 6, 0, (v) => sign(v)],
  ['treble', 'Brillo', -6, 6, 0, (v) => sign(v)], ['glue', 'Pegado', 0, 1, 0.2, (v) => Math.round(v * 100) + ' %'],
  ['width', 'Ancho', 0, 1.5, 1, (v) => Math.round(v * 100) + ' %'],
];
const sign = (v) => (v > 0 ? '+' : v < 0 ? MINUS : '') + Math.abs(Math.round(v * 2) / 2);
const n = (v) => String(v).replace('-', MINUS);

const btn = document.createElement('button');
btn.className = 'btn';
btn.id = 'btnMaster';
btn.textContent = 'Máster';
document.getElementById('btnAssist').before(btn);

let dlg = null, m = null, busy = false;

const apply = (st) => { if (st && !st.error) hooks.applyState(st); return st; };

function set(patch) {
  Object.assign(m, patch);
  return call('setMaster', patch).then((st) => {
    if (st?.error) { toast(st.error, 'error'); return; }
    apply(st);
  });
}

export function syncMaster(st) {
  btn.classList.toggle('on', !!st?.master?.on);
  if (dlg && st?.master && !busy && !hasNext('master')) { m = { ...st.master }; render(); }
}

function close() { dlg?.remove(); dlg = null; }

function open() {
  if (dlg) { close(); return; }
  m = { ...(store.state?.master || {}) };
  dlg = document.createElement('div');
  dlg.className = 'clipdlg mdlg';
  dlg.addEventListener('pointerdown', (e) => { if (e.target === dlg) close(); });
  document.body.appendChild(dlg);
  render();
}

function render() {
  if (!dlg) return;
  const on = !!m.on;
  dlg.innerHTML = `<div class="clipbox mbox">
    <h4>Máster de la canción</h4>
    <p class="msub">Se oye en vivo y va en todo lo que exportes.</p>
    <div class="mpres">${PRESETS.map(([k, l, d]) => `<button type="button" data-p="${k}" class="${on && m.preset === k ? 'on' : ''}"><b>${l}</b><small>${d}</small></button>`).join('')}</div>
    <div class="mknobs">${KNOBS.map(([k, l, lo, hi, , f]) => {
      const a = -135 + 270 * ((m[k] ?? 0) - lo) / (hi - lo);
      return `<div class="mk" data-k="${k}" title="Arrastra arriba o abajo · doble clic: normal"><i style="--a:${a}deg"></i><span>${l}</span><b>${f(m[k] ?? 0)}</b></div>`;
    }).join('')}</div>
    <div class="mrow"><span>Volumen final<small>qué tan fuerte sale la canción</small></span>
      <div class="mseg">${TARGETS.map(([v, l, t]) => `<button type="button" data-t="${v}" class="${m.target === v ? 'on' : ''}">${l} <i>${t}</i></button>`).join('')}</div></div>
    <div class="mmeter"><b class="num" id="mLufs">—</b><small>LUFS</small><div class="mbar"><div id="mBar"></div><i style="left:${pos(m.target ?? -14)}%"></i></div><b class="num sm" id="mPeak">—</b><small>pico</small></div>
    <p class="mnote">${on ? (m.calibrated ? 'Volumen medido para esta canción.' : 'Pícale a “Analizar canción” para que el volumen quede exacto.') : 'El máster está apagado: la canción sale tal cual.'}</p>
    <div class="mbtns">
      <div class="mab"><button type="button" data-on="0" class="${on ? '' : 'on'}">Sin máster</button><button type="button" data-on="1" class="${on ? 'on' : ''}">Con máster</button></div>
      <button type="button" class="btn" id="mAnalyze">${busy ? 'Analizando…' : 'Analizar canción'}</button>
    </div></div>`;

  const box = dlg.querySelector('.mbox');
  box.querySelectorAll('[data-p]').forEach((b) => b.addEventListener('click', () => set({ on: true, preset: b.dataset.p })));
  box.querySelectorAll('[data-t]').forEach((b) => b.addEventListener('click', () => set({ target: +b.dataset.t })));
  box.querySelectorAll('[data-on]').forEach((b) => b.addEventListener('click', () => set({ on: b.dataset.on === '1' })));
  box.querySelector('#mAnalyze').addEventListener('click', analyze);
  box.querySelectorAll('.mk').forEach(knob);
}

function knob(el) {
  const [k, , lo, hi, def, f] = KNOBS.find((x) => x[0] === el.dataset.k);
  const show = (v) => {
    el.querySelector('i').style.setProperty('--a', (-135 + 270 * (v - lo) / (hi - lo)) + 'deg');
    el.querySelector('b').textContent = f(v);
  };
  const send = (v) => { m[k] = v; m.on = true; m.preset = 'custom'; show(v); sendLatest('master', () => call('setMaster', { on: true, [k]: v })); };
  el.addEventListener('pointerdown', (ev) => {
    let v = m[k] ?? def;
    startDrag(ev, (dx, dy, e, sx, sy) => {
      const step = (hi - lo) / (e.shiftKey ? 600 : 150);
      v = Math.min(hi, Math.max(lo, v - sy * step));
      send(Math.round(v * 100) / 100);
    }, (moved) => { if (moved) call('setMaster', {}).then(apply); }, el);
  });
  el.addEventListener('dblclick', () => { send(def); call('setMaster', { on: true, [k]: def }).then(apply); });
}

async function analyze() {
  if (busy) return;
  busy = true; render();
  const st = await call('calibrateMaster', true);
  busy = false;
  if (st?.error || st?.result?.error) { toast(st.error || st.result.error, 'error'); render(); return; }
  apply(st);
  m = { ...st.master }; render();
  const name = PRESETS.find((p) => p[0] === st.master.preset)?.[1] || 'tus ajustes';
  if (st.result?.maxed) toast(`Tu mezcla está muy bajita: la subí lo más que se puede (${n(st.result.lufs)} LUFS). Sube un poco tus pistas y vuelve a analizar.`);
  else toast(`Listo: ${name}, a ${n(st.result?.lufs ?? st.master.target)} LUFS`);
}

// ── medidor ──
const pos = (lufs) => Math.min(100, Math.max(0, (lufs + 30) / 25 * 100));   // −30 … −5 LUFS
on('tick', (t) => {
  if (!dlg || !t) return;
  const mt = t.master, l = dlg.querySelector('#mLufs'), p = dlg.querySelector('#mPeak'), bar = dlg.querySelector('#mBar');
  if (!l) return;
  const live = mt && t.playing && mt.lufs > -60;
  l.textContent = live ? n(mt.lufs.toFixed(1)) : '—';
  p.textContent = live ? n(mt.peak.toFixed(1)) : '—';
  bar.style.width = (live ? pos(mt.lufs) : 0) + '%';
});

btn.addEventListener('click', open);
document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && dlg) close(); });
