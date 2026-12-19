// Batería virtual: cuadrícula de un compás para poner y quitar golpes a mano.
import { call } from './bridge.js';
import { store, hooks, trackById } from './store.js';
import { esc, toast } from './kit.js';
import { readPlan, savePlan, applyPlan, isLocked, sectionAtBar, typeName } from './drumgen.js';

// en el orden de la batería vista de frente: platillos arriba, bombo abajo
export const PIECES = [
  [49, 'Crash 1'], [57, 'Crash 2'], [51, 'Ride'], [53, 'Campana'],
  [42, 'Hi-hat'], [46, 'Hi-hat abierto'], [44, 'Hi-hat pie'],
  [38, 'Tarola'], [37, 'Aro'], [48, 'Tom 1'], [45, 'Tom 2'], [43, 'Tom de piso'], [36, 'Bombo'],
];
const DEFAULT_VEL = { 42: 85, 44: 80, 51: 85, 53: 95 };

let dlg = null, tid = null, bar = 0, data = null, drag = null;

const metro = () => store.state?.metronome || { bpm: 120, beats: 4 };
const barSec = () => (60 / metro().bpm) * metro().beats;
const clipStart = () => trackById(tid)?.clips[0]?.start || 0;

export function openDrums(trackId, atSec) {
  if (dlg) return;
  tid = trackId;
  bar = Math.max(0, Math.floor(((atSec || 0) - clipStart()) / barSec()));
  dlg = document.createElement('div');
  dlg.className = 'clipdlg ddlg';
  dlg.addEventListener('pointerdown', (e) => { if (e.target === dlg) close(); });
  document.body.appendChild(dlg);
  document.addEventListener('keydown', onKey, true);
  load();
}

function close() {
  document.removeEventListener('keydown', onKey, true);
  dlg?.remove();
  dlg = null;
}

function onKey(e) {
  if (!dlg || store.editing) return;
  if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); close(); }
  else if (e.key === 'ArrowLeft') { e.preventDefault(); e.stopPropagation(); go(bar - 1); }
  else if (e.key === 'ArrowRight') { e.preventDefault(); e.stopPropagation(); go(bar + 1); }
}

async function load() {
  const r = await call('getDrumBar', tid, bar);
  if (!dlg) return;
  if (r && r.error) { toast(r.error, 'error'); close(); return; }
  data = r;
  render();
}

function go(b) {
  if (!data || b < 0 || b >= data.bars) return;
  bar = b;
  load();
}

const velOf = (note, step) => data.cells.find((c) => c[0] === note && c[1] === step)?.[2] || 0;

function cellHtml(note, step) {
  const v = velOf(note, step);
  const beat = step % 4 === 0 && step ? ' b' : '';
  return `<span class="dc${beat}" data-n="${note}" data-s="${step}">${v ? `<i style="opacity:${(0.25 + 0.75 * v / 127).toFixed(2)}"></i>` : ''}</span>`;
}

// el plan del baterista: si existe, los compases que editas a mano quedan bloqueados
const planOf = () => readPlan(trackById(tid));

function render() {
  const t = trackById(tid);
  const plan = planOf();
  const locked = plan && isLocked(plan, bar);
  const part = plan && bar < plan.sections.reduce((a, s) => a + s.bars, 0) ? typeName(plan.sections[sectionAtBar(plan, bar)].type) : '';
  const steps = data.steps;
  let grid = '';
  for (const [n, name] of PIECES) {
    grid += `<span class="dn">${esc(name)}</span>`;
    for (let s = 0; s < steps; s++) grid += cellHtml(n, s);
  }
  let beats = '<span></span>';
  for (let s = 0; s < steps; s++) beats += `<span class="${s % 4 === 0 && s ? 'b' : ''}">${s % 4 === 0 ? s / 4 + 1 : s % 4 === 2 ? 'y' : ''}</span>`;
  const cols = `86px repeat(${steps},1fr)`;
  dlg.innerHTML = `<div class="clipbox dbox">
    <div class="dhead">
      <h4>${esc(t?.name || 'Batería')}</h4>
      <div class="dnav">
        <button class="btn" data-a="prev" ${bar ? '' : 'disabled'} title="Compás anterior (←)">‹</button>
        <b>Compás ${bar + 1}</b><small>de ${data.bars}${part ? ' · ' + esc(part) : ''}</small>
        <button class="btn" data-a="next" ${bar < data.bars - 1 ? '' : 'disabled'} title="Compás siguiente (→)">›</button>
      </div>
      <div class="dseg" title="Con qué toca el baterista">
        <button data-a="sticks" class="${data.brushes ? '' : 'on'}">Baquetas</button><button data-a="brushes" class="${data.brushes ? 'on' : ''}">Escobillas</button>
      </div>
    </div>
    <p class="hint">Pica para poner o quitar un golpe · arrastra arriba o abajo para golpear más fuerte o más suave</p>
    <div class="dgrid" style="grid-template-columns:${cols}">${grid}</div>
    <div class="dbeat" style="grid-template-columns:${cols}">${beats}</div>
    <div class="dbtns">
      <button class="btn" data-a="listen">▶ Escuchar este compás</button>
      ${plan ? `<button class="btn${locked ? ' on' : ''}" data-a="lock" title="${locked ? 'Al desbloquear, el baterista vuelve a tocar este compás a su manera' : 'El baterista no cambiará este compás'}">${locked ? '🔒 Bloqueado' : '🔓 Bloquear compás'}</button>` : ''}
      <span class="sp"></span>
      <button class="btn" data-a="copy" ${bar < data.bars - 1 ? '' : 'disabled'} title="Copia este compás en el siguiente y te lleva ahí">Copiar al siguiente →</button>
      <button class="btn pri" data-a="close">Listo</button>
    </div>
  </div>`;
  dlg.querySelector('.dbox').addEventListener('click', onClick);
  const g = dlg.querySelector('.dgrid');
  g.addEventListener('pointerdown', onDown);
}

async function onClick(e) {
  const a = e.target.closest('[data-a]')?.dataset.a;
  if (!a) return;
  if (a === 'prev') go(bar - 1);
  else if (a === 'next') go(bar + 1);
  else if (a === 'close') close();
  else if (a === 'lock') {
    const plan = planOf();
    if (!plan) return;
    const sec = plan.sections[sectionAtBar(plan, bar)];
    if (isLocked(plan, bar)) {
      plan.locks = plan.locks.filter((b) => b !== bar);
      if (sec && sec.lock) { toast('Toda esta parte está bloqueada: desbloquéala en el Baterista'); return; }
      await applyPlan(tid, plan);   // vuelve a lo del baterista
    } else { plan.locks.push(bar); await savePlan(tid, plan); hooks.applyState(await call('getState')); }
    load();
  }
  else if (a === 'sticks' || a === 'brushes') {
    hooks.applyState(await call('setDrumBrushes', tid, a === 'brushes'));
    load();
  } else if (a === 'copy') {
    await lockBar(bar + 1);
    data = await call('copyDrumBar', tid, bar, bar + 1);
    bar += 1;
    refreshTrack();
    render();
  } else if (a === 'listen') {
    const s = clipStart() + bar * barSec(), e2 = s + barSec();
    const st = await call('transport', 'loop', true, s, e2);
    hooks.applyTransport(st);
    hooks.seek(s);
    if (!store.tick.playing) hooks.applyTransport(await call('transport', 'play'));
  }
}

// golpe: picar pone o quita; arrastrar cambia la fuerza
function onDown(e) {
  const c = e.target.closest('.dc');
  if (!c) return;
  e.preventDefault();
  const note = +c.dataset.n, step = +c.dataset.s;
  const had = velOf(note, step);
  drag = { c, note, step, y: e.clientY, v: had || DEFAULT_VEL[note] || 100, had, moved: false };
  c.setPointerCapture(e.pointerId);
  c.addEventListener('pointermove', onMove);
  c.addEventListener('pointerup', onUp, { once: true });
}

function onMove(e) {
  if (!drag) return;
  const dy = drag.y - e.clientY;
  if (!drag.moved && Math.abs(dy) < 4) return;
  drag.moved = true;
  const v = Math.max(1, Math.min(127, Math.round(drag.v + dy * 1.5)));
  drag.cur = v;
  drag.c.innerHTML = `<i style="opacity:${(0.25 + 0.75 * v / 127).toFixed(2)}"></i>`;
  drag.c.title = `Fuerza ${Math.round(v / 1.27)} %`;
}

async function onUp() {
  const d = drag;
  drag = null;
  d.c.removeEventListener('pointermove', onMove);
  const vel = d.moved ? d.cur : d.had ? 0 : d.v;
  await lockBar(bar);
  data = await call('setDrumHit', tid, bar, d.step, d.note, vel);
  if (dlg) render();
  refreshTrack();
}

async function lockBar(b) {
  const plan = planOf();
  if (!plan || isLocked(plan, b)) return;
  plan.locks.push(b);
  await savePlan(tid, plan);
  hooks.applyState(await call('getState'));
}

// los golpes también se dibujan en la línea de tiempo
let pend = 0;
function refreshTrack() {
  clearTimeout(pend);
  pend = setTimeout(() => call('getState').then(hooks.applyState), 250);
}
