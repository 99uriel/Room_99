// Limpiar voz: crea una toma limpia encima de la original (la original queda, silenciada).
import { call } from './bridge.js';
import { store, hooks, clipById } from './store.js';
import { esc, toast } from './kit.js';

const OPTS = [
  ['noise', 'Quitar ruido de fondo', 'ventilador, zumbido, soplido del micro'],
  ['echo', 'Quitar eco del cuarto', 'la voz más seca y cercana'],
  ['level', 'Emparejar la voz', 'partes bajitas suben, gritos bajan, más claridad'],
];
const LEVELS = ['Suave', 'Media', 'Fuerte'];

let dlg = null, orig = null, clean = null, busy = false, playing = 'clean', dirty = false;
const o = { noise: true, echo: true, level: true, strength: 1 };

const apply = (st) => { if (st && !st.error) hooks.applyState(st); return st; };

export function openCleaner(clipId) {
  if (dlg) return;
  orig = clipId; clean = null; busy = false; dirty = false; playing = 'clean';
  dlg = document.createElement('div');
  dlg.className = 'clipdlg vdlg';
  document.body.appendChild(dlg);
  render();
}

function close() { dlg?.remove(); dlg = null; }

async function cancel() {
  if (busy) return;
  if (clean) apply(await call('discardCleaned', clean, orig));
  close();
}

async function run() {
  if (busy) return;
  busy = true; render();
  if (clean) { apply(await call('discardCleaned', clean, orig)); clean = null; }
  const st = await call('cleanVoice', orig, { ...o });
  busy = false;
  if (!dlg) { if (st?.clip) call('discardCleaned', st.clip, orig).then(apply); return; }
  if (st?.error) { toast(st.error, 'error'); render(); return; }
  apply(st);
  clean = st.clip; playing = 'clean'; dirty = false;
  render();
}

async function listen(which) {
  if (!clean || busy) return;
  playing = which;
  apply(await call('selectTake', which === 'clean' ? clean : orig));
  render();
}

function wave(id, el) {
  const c = clipById(id);
  if (!c || !el) return;
  call('getPeaks', id, 90).then((p) => {
    if (!Array.isArray(p) || !dlg) return;
    const max = Math.max(0.001, ...p);
    el.innerHTML = p.map((v) => `<i style="height:${Math.max(4, Math.round(v / max * 100))}%"></i>`).join('');
  });
}

function render() {
  if (!dlg) return;
  const c = clipById(orig)?.clip;
  const done = !!clean && !busy;
  dlg.innerHTML = `<div class="clipbox vbox">
    <h4>Limpiar voz · ${esc(c?.name || 'toma')}</h4>
    <p class="msub">Se crea una copia limpia; tu toma original no se toca.</p>
    <small class="vlab">ANTES</small><div class="vwave" id="vBefore"></div>
    <small class="vlab">DESPUÉS</small><div class="vwave after" id="vAfter">${busy ? '<span>Limpiando con IA… puede tardar unos segundos</span>' : clean ? '' : '<span>Pícale a “Limpiar” para escuchar el resultado</span>'}</div>
    ${OPTS.map(([k, l, d]) => `<div class="vopt"><span>${l}<small>${d}</small></span><button type="button" class="vsw ${o[k] ? 'on' : ''}" data-o="${k}" aria-pressed="${o[k]}"><i></i></button></div>`).join('')}
    <div class="vopt"><span>Intensidad</span><div class="mseg">${LEVELS.map((l, i) => `<button type="button" data-s="${i}" class="${o.strength === i ? 'on' : ''}">${l}</button>`).join('')}</div></div>
    <div class="vbtns">
      ${done ? `<div class="mab"><button type="button" data-l="orig" class="${playing === 'orig' ? 'on' : ''}">Original</button><button type="button" data-l="clean" class="${playing === 'clean' ? 'on' : ''}">Limpia</button></div>` : '<span></span>'}
      <button type="button" class="btn" id="vCancel">Cancelar</button>
      <button type="button" class="btn pri" id="vGo" ${busy ? 'disabled' : ''}>${busy ? 'Limpiando…' : !clean ? 'Limpiar' : dirty ? 'Limpiar otra vez' : 'Aplicar'}</button>
    </div></div>`;

  const box = dlg.querySelector('.vbox');
  box.querySelectorAll('[data-o]').forEach((b) => b.addEventListener('click', () => { o[b.dataset.o] = !o[b.dataset.o]; dirty = !!clean; render(); }));
  box.querySelectorAll('[data-s]').forEach((b) => b.addEventListener('click', () => { o.strength = +b.dataset.s; dirty = !!clean; render(); }));
  box.querySelectorAll('[data-l]').forEach((b) => b.addEventListener('click', () => listen(b.dataset.l)));
  box.querySelector('#vCancel').addEventListener('click', cancel);
  box.querySelector('#vGo').addEventListener('click', () => {
    if (!clean || dirty) run();
    else { if (playing === 'orig') listen('clean'); toast('Listo: tu voz limpia quedó como una toma nueva.'); close(); }
  });
  wave(orig, box.querySelector('#vBefore'));
  if (done) wave(clean, box.querySelector('#vAfter'));
}

document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && dlg) { e.stopPropagation(); cancel(); } }, true);
