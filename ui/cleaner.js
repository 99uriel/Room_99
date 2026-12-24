// Limpiar voz: crea una toma limpia encima de la original (la original queda, silenciada).
// El cuadro (crear, comparar, cancelar, aplicar) también lo usa Afinar voz (pitchfix.js): openTakeDialog.
import { call } from './bridge.js';
import { store, hooks, clipById } from './store.js';
import { esc, toast } from './kit.js';

const OPTS = [
  ['noise', 'Quitar ruido de fondo', 'ventilador, zumbido, soplido del micro'],
  ['echo', 'Quitar eco del cuarto', 'la voz más seca y cercana'],
  ['level', 'Emparejar la voz', 'partes bajitas suben, gritos bajan, más claridad'],
];
const LEVELS = ['Suave', 'Media', 'Fuerte'];

let dlg = null, spec = null, orig = null, clean = null, result = null, busy = false, playing = 'clean', dirty = false;
const o = { noise: true, echo: true, level: true, strength: 1 };

const apply = (st) => { if (st && !st.error) hooks.applyState(st); return st; };

// spec: { title, note, fn, tab, go, busy, again, done, options(), view({ orig, clean, busy, done, result }) → html,
//         controls() → html, bind(box, changed), paint(box, los mismos datos de view), blocked?() }
export function openTakeDialog(clipId, dialog) {
  if (dlg) return;
  spec = dialog;
  orig = clipId; clean = null; result = null; busy = false; dirty = false; playing = 'clean';
  dlg = document.createElement('div');
  dlg.className = 'clipdlg vdlg';
  document.body.appendChild(dlg);
  render();
}

export const openCleaner = (clipId) => openTakeDialog(clipId, CLEAN);

// Vuelve a pintar el cuadro si sigue abierto (algo de fuera cambió).
export const refreshTakeDialog = (dialog) => { if (dlg && spec === dialog) render(); };

function close() { dlg?.remove(); dlg = null; }

async function cancel() {
  if (busy) return;
  if (clean) apply(await call('discardCleaned', clean, orig));
  close();
}

async function run() {
  if (busy) return;
  busy = true; render();
  if (clean) { apply(await call('discardCleaned', clean, orig)); clean = null; result = null; }
  const st = await call(spec.fn, orig, spec.options());
  busy = false;
  if (!dlg) { if (st?.clip) call('discardCleaned', st.clip, orig).then(apply); return; }
  if (st?.error) { toast(st.error, 'error'); render(); return; }
  apply(st);
  clean = st.clip; result = st.result; playing = 'clean'; dirty = false;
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

const CLEAN = {
  title: 'Limpiar voz', note: 'Se crea una copia limpia; tu toma original no se toca.',
  fn: 'cleanVoice', tab: 'Limpia', go: 'Limpiar', busy: 'Limpiando…', again: 'Limpiar otra vez', done: 'Listo: tu voz limpia quedó como una toma nueva.',
  options: () => ({ ...o }),
  view: (d) => `<small class="vlab">ANTES</small><div class="vwave" id="vBefore"></div>
    <small class="vlab">DESPUÉS</small><div class="vwave after" id="vAfter">${d.busy ? '<span>Limpiando con IA… puede tardar unos segundos</span>' : d.clean ? '' : '<span>Pícale a “Limpiar” para escuchar el resultado</span>'}</div>`,
  controls: () => OPTS.map(([k, l, d]) => `<div class="vopt"><span>${l}<small>${d}</small></span><button type="button" class="vsw ${o[k] ? 'on' : ''}" data-o="${k}" aria-pressed="${o[k]}"><i></i></button></div>`).join('') +
    `<div class="vopt"><span>Intensidad</span>${levelButtons(o.strength)}</div>`,
  bind(box, changed) {
    box.querySelectorAll('[data-o]').forEach((b) => b.addEventListener('click', () => { o[b.dataset.o] = !o[b.dataset.o]; changed(); }));
    box.querySelectorAll('[data-s]').forEach((b) => b.addEventListener('click', () => { o.strength = +b.dataset.s; changed(); }));
  },
  paint(box, d) {
    wave(d.orig, box.querySelector('#vBefore'));
    if (d.done) wave(d.clean, box.querySelector('#vAfter'));
  },
};

export const levelButtons = (strength, more = []) => `<div class="mseg">${[...LEVELS, ...more].map((l, i) => `<button type="button" data-s="${i}" class="${strength === i ? 'on' : ''}">${l}</button>`).join('')}</div>`;

function render() {
  if (!dlg) return;
  const c = clipById(orig)?.clip;
  const done = !!clean && !busy;
  const data = { orig, clean, busy, done, result };
  dlg.innerHTML = `<div class="clipbox vbox">
    <h4>${spec.title} · ${esc(c?.name || 'toma')}</h4>
    <p class="msub">${spec.note}</p>
    ${spec.view(data)}
    ${spec.controls()}
    <div class="vbtns">
      ${done ? `<div class="mab"><button type="button" data-l="orig" class="${playing === 'orig' ? 'on' : ''}">Original</button><button type="button" data-l="clean" class="${playing === 'clean' ? 'on' : ''}">${spec.tab}</button></div>` : '<span></span>'}
      <button type="button" class="btn" id="vCancel">Cancelar</button>
      <button type="button" class="btn pri" id="vGo" ${busy || spec.blocked?.() ? 'disabled' : ''}>${busy ? spec.busy : !clean ? spec.go : dirty ? spec.again : 'Aplicar'}</button>
    </div></div>`;

  const box = dlg.querySelector('.vbox');
  spec.bind(box, () => { dirty = !!clean; render(); });
  box.querySelectorAll('[data-l]').forEach((b) => b.addEventListener('click', () => listen(b.dataset.l)));
  box.querySelector('#vCancel').addEventListener('click', cancel);
  box.querySelector('#vGo').addEventListener('click', async () => {
    if (!clean || dirty) { run(); return; }
    const id = clean, msg = spec.done;
    close();
    apply(await call('keepTake', id));
    toast(msg);
  });
  spec.paint(box, data);
}

document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && dlg) { e.stopPropagation(); cancel(); } }, true);
