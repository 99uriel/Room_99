// Deshacer/rehacer, metrónomo con cuenta antes de grabar, y tono/velocidad del original.
import { call } from './bridge.js';
import { store, hooks } from './store.js';
import { openMenu, closeMenu, menuIsFor, toast, MINUS } from './kit.js';
import { api as lyrics } from './lyrics.js';
import { ic } from './icons.js';

const apply = (st) => hooks.applyState(st);

// ── deshacer / rehacer ──
export const undo = () => call('undo').then(apply).then(() => hooks.refreshPedals());   // también regresa pedales
export const redo = () => call('redo').then(apply).then(() => hooks.refreshPedals());

// ── guardar: escribe el proyecto en el disco ya mismo y dice a qué hora quedó ──
const saveBtn = document.getElementById('btnSave'), saveTxt = saveBtn.querySelector('span');
let saving = false, savedFor = null;
export async function saveProject() {
  if (saving || !store.state) return;
  saving = true;
  saveBtn.classList.remove('ok');
  saveBtn.disabled = true;
  let r;
  try {
    await lyrics.flush();
    r = await call('saveNow');
  } catch (_) { /* abajo */ }
  saving = saveBtn.disabled = false;
  if (!r?.saved) {
    saveTxt.textContent = 'Guardar';
    toast(r?.error || 'No se pudo guardar el proyecto', 'error');
    return;
  }
  const at = new Date(r.saved).toLocaleTimeString('es-MX', { hour: 'numeric', minute: '2-digit' });
  savedFor = store.state.session?.name;
  saveBtn.classList.add('ok');
  saveTxt.textContent = '✓ ' + at.replace(/\s?[ap]\.\s?m\./, '');
  saveBtn.title = `Último guardado: ${at}. Toca para guardar otra vez (Ctrl+S)`;
  toast('Proyecto guardado, con copia de respaldo');
}
saveBtn.addEventListener('click', saveProject);

// ── fila con − valor + dentro de un menú ──
function stepper(menu, { label, value, fmt, step, min, max, onSet, extra }) {
  const row = document.createElement('div');
  row.className = 'mstep';
  row.innerHTML = `<span>${label}</span><button type="button" data-d="-1">${MINUS}</button><b class="num"></b><button type="button" data-d="1">+</button>`;
  const out = row.querySelector('b');
  let v = value;
  const show = () => { out.textContent = fmt(v); };
  show();
  row.addEventListener('click', (e) => {
    const b = e.target.closest('[data-d]');
    if (!b) return;
    e.stopPropagation();
    v = Math.min(max, Math.max(min, Math.round((v + step * +b.dataset.d) * 100) / 100));
    show();
    onSet(v);
  });
  if (extra) row.appendChild(extra((nv) => { v = nv; show(); }));
  menu.insertBefore(row, menu.querySelector('.mstep-at'));
  return row;
}

// ── metrónomo ──
const metroBtn = document.createElement('button');
metroBtn.className = 'k br metro';
metroBtn.title = 'Metrónomo y cuenta';
metroBtn.innerHTML = ic('metro');
document.getElementById('btnLoop').after(metroBtn);

const MODES = [['off', 'Apagado'], ['rec', 'Solo al grabar'], ['always', 'Siempre']];
const COUNTS = [[0, 'Sin cuenta'], [1, '1 compás'], [2, '2 compases']];
let taps = [];

function setMetro(patch) { return call('setMetronome', patch).then(apply); }

metroBtn.addEventListener('click', () => {
  if (menuIsFor(metroBtn)) { closeMenu(); return; }
  const m = store.state?.metronome || { mode: 'off', bpm: 120, countIn: 0 };
  const menu = openMenu(metroBtn, [
    { head: 'METRÓNOMO' },
    ...MODES.map(([k, l]) => ({ label: l, checked: m.mode === k, onClick: () => setMetro({ mode: k }) })),
    { head: 'TEMPO' },
    { sep: true },
    { head: 'CUENTA ANTES DE GRABAR' },
    ...COUNTS.map(([k, l]) => ({ label: l, checked: m.countIn === k, onClick: () => setMetro({ countIn: k }) })),
  ], { prefer: 'below' });
  // la fila del tempo va justo después de su título
  const head = [...menu.querySelectorAll('.mh')][1];
  const mark = document.createElement('i'); mark.className = 'mstep-at'; head.after(mark);
  stepper(menu, {
    label: 'BPM', value: m.bpm, fmt: (v) => String(Math.round(v)), step: 1, min: 40, max: 240,
    onSet: (v) => setMetro({ bpm: v }),
    extra: (set) => {
      const tap = document.createElement('button');
      tap.type = 'button'; tap.className = 'tap'; tap.textContent = 'Tap';
      tap.title = 'Toca al ritmo de la canción';
      tap.addEventListener('click', (e) => {
        e.stopPropagation();
        const now = performance.now();
        taps = taps.filter((t) => now - t < 2500).concat(now);
        if (taps.length < 3) return;
        const gaps = taps.slice(1).map((t, i) => t - taps[i]);
        const bpm = Math.round(60000 / (gaps.reduce((a, b) => a + b, 0) / gaps.length));
        if (bpm >= 40 && bpm <= 240) { set(bpm); setMetro({ bpm }); }
      });
      return tap;
    },
  });
});

// ── tono y velocidad del original ──
export const origChip = document.createElement('button');   // key.js lo pone en la consola de "Tono"
origChip.className = 'chip';
origChip.id = 'origChip';
origChip.title = 'Tono y velocidad de la canción original';

const SPEEDS = [1, 0.9, 0.8, 0.75, 0.7, 0.6, 0.5];
const semis = (p) => (p > 0 ? '+' + p : p < 0 ? MINUS + -p : '0');
function setOrig(patch) { return call('setOriginal', patch).then(apply); }

export function syncExtras(st) {
  if (savedFor && savedFor !== st.session?.name) { savedFor = null; saveBtn.classList.remove('ok'); saveTxt.textContent = 'Guardar'; }   // otro proyecto
  const m = st.metronome, o = st.original || { pitch: 0, speed: 1 };
  metroBtn.classList.toggle('on', !!m && m.mode !== 'off');
  if (m) metroBtn.title = `Metrónomo · ${Math.round(m.bpm)} BPM${m.countIn ? ` · cuenta de ${m.countIn === 1 ? '1 compás' : '2 compases'}` : ''}`;
  const changed = +o.pitch !== 0 || +o.speed !== 1;
  const txt = changed ? `${semis(+o.pitch)} · ${Math.round(o.speed * 100)} %` : 'Normal';
  if (origChip.textContent !== txt) origChip.textContent = txt;
  origChip.classList.toggle('q', !changed);
  origChip.classList.toggle('hot', changed);
  document.getElementById('toolKey').classList.toggle('dot', changed);
}

origChip.addEventListener('click', () => {
  if (menuIsFor(origChip)) { closeMenu(); return; }
  const o = store.state?.original || { pitch: 0, speed: 1 };
  const menu = openMenu(origChip, [
    { head: 'TONO DEL ORIGINAL' },
    { sep: true },
    { head: 'VELOCIDAD (PARA PRACTICAR)' },
    ...SPEEDS.map((s) => ({ label: Math.round(s * 100) + ' %', sub: s === 1 ? 'normal' : '', checked: Math.abs(o.speed - s) < 0.001, onClick: () => setOrig({ speed: s }) })),
  ], { align: 'right' });
  const mark = document.createElement('i'); mark.className = 'mstep-at'; menu.querySelector('.mh').after(mark);
  stepper(menu, {
    label: 'Semitonos', value: +o.pitch || 0, fmt: semis, step: 1, min: -6, max: 6,
    onSet: (v) => setOrig({ pitch: v }),
  });
});
