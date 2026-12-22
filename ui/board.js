// Pedalera: cadena de pedales de la pista elegida + "Salida de la pista".

import { call } from './bridge.js';
import { store, trackById } from './store.js';
import { $, esc, clamp, fmtDb, dbToPos, panHtml, setPan, startDrag, sendLatest, hasNext, openMenu, menuIsFor, closeMenu, toast } from './kit.js';
import { bindWheel, syncTrack } from './controls.js';
import { ic } from './icons.js';

const board = $('#board');
let pedals = [];          // Pedal[] de la pista mostrada
let pedalsFor = null;     // id de esa pista
let req = 0;
let shownFor;             // pista que muestra la pedalera ahora (undefined = nada pintado)

// cada pedal con su color de siempre: caja, letra y si lleva perillas oscuras
const LOOKS = {
  eq: ['#ead7b7', '#59150E', 0], compressor: ['#6A7568', '#08080A', 0], chorus: ['#BB7935', '#59150E', 0], delay: ['#59150E', '#ecd8b8', 1],
  reverb: ['#33413a', '#ecd8b8', 1], phaser: ['#7a4a2c', '#f3d9b0', 1], gate: ['#2b211b', '#b9c5b3', 1], doubler: ['#6A7568', '#ecd8b8', 1], amp: ['#BB7935', '#3a1008', 1], nam: ['#BB7935', '#3a1008', 1],
};
const VST = ['#14100e', '#d9a464', 1];
function lookOf(p) {
  const [bg, fg, dk] = LOOKS[p.type] || VST;
  return { cls: (dk ? ' dk' : '') + (p.type === 'amp' || p.type === 'nam' ? ' isamp' : '') + (p.enabled ? '' : ' off'), style: `--pb:${bg};--pf:${fg}` };
}
// "−2.00 dB" → "−2 dB", "12% wet" → "12 %", "0.5" queda igual
const pretty = (t) => String(t ?? '').replace(/\s*wet\b/i, '').replace(/(\d+)\.(\d+)/g, (m, a, b) => {
  const r = (Math.round(parseFloat(a + '.' + b) * 10) / 10).toString(); return r;
}).replace(/(\d)%/, '$1 %').replace(/-(?=\d)/g, '−').replace(/^\+?0 dB$/, '0 dB');
const tiny = (t) => pretty(t).replace(/ ms$/, '');   // en el pedal chico no cabe la unidad
const knobDeg = (v) => (-135 + 270 * clamp(+v || 0, 0, 1)).toFixed(1);

// Con un State nuevo de la misma pista basta con refrescar sus valores (sin reconstruir ni pedir pedales).
export function refreshBoard() {
  if (shownFor !== (store.selTrack ?? null) || !trackById(shownFor)) { renderBoard(); return; }
  updateChainName();
  syncTrack(shownFor);
}

export function renderBoard() {
  const t = trackById(store.selTrack);
  shownFor = t ? t.id : null;
  if (!t) {
    board.innerHTML = '<div class="nopeds">Elige una pista para ver su cadena de pedales.</div>';
    pedals = []; pedalsFor = null;
    return;
  }
  board.innerHTML = `<div class="snd"><svg class="cab" viewBox="0 0 232 236" preserveAspectRatio="none"><path d="M0 168C60 168 90 214 150 206C204 198 190 118 234 118"/></svg>
  <div class="bh"><small>Sonido de</small><b id="chainName">${esc(t.name)}</b><button class="chainbtn" id="chainPreset" title="Guarda estos pedales, pon una cadena tuya o una lista para tu instrumento">Cadenas ${ic('down')}</button></div></div>
<div class="pscroll" id="pscroll"></div>
<div class="tail"><svg class="cab" viewBox="0 0 252 236" preserveAspectRatio="none"><path d="M-2 118C54 118 30 206 114 206C202 206 174 118 254 118"/></svg>
  <button class="addp" id="addPedal" title="Agregar pedal">${ic('plus')}</button><div class="nopeds" id="noPeds" hidden>Toca + para poner tu primer pedal</div></div>
<div class="amp" data-tid="${esc(t.id)}">
  <div class="pl"><b>Salida</b><span class="num vt">${fmtDb(t.volume)}</span>
    <div class="vol" title="Volumen de la pista · doble clic = 0 dB"><div style="width:${(dbToPos(t.volume) * 100).toFixed(2)}%"></div></div>
    <span class="pan3" title="Paneo · arrastra arriba o abajo · doble clic = centro">${panHtml()}</span></div>
  <div class="gr"><b>Room 99</b></div>
</div>`;
  setPan(board.querySelector('.amp .pan3'), t.pan);
  bindWheel(board);
  if (pedalsFor !== t.id) pedals = [];
  drawPedals();
  loadPedals(t.id);
}

function loadPedals(tid) {
  const my = ++req;
  call('getPedals', tid).then((list) => {
    if (my !== req || store.selTrack !== tid) return;
    pedals = Array.isArray(list) ? list : [];
    pedalsFor = tid;
    drawPedals();
  }).catch(() => {});
}

function setPedals(tid, list) {
  if (store.selTrack !== tid || !Array.isArray(list)) return;
  pedals = list;
  pedalsFor = tid;
  drawPedals();
}

function pedalHtml(p) {
  const look = lookOf(p);
  const k = (p.params || []).slice(0, 3);
  const knobs = k.length
    ? `<div class="pk${k.length > 2 ? ' k3' : ''}">${k.map((prm) =>
      `<div class="kw" data-param="${esc(prm.id)}"><span class="kn" style="--a:${knobDeg(prm.value)}deg" title="${esc(prm.name)}: ${esc(pretty(prm.text))} · arrastra arriba o abajo"></span><small>${esc(tiny(prm.text))}</small></div>`).join('')}</div>`
    : `<div class="vst">${p.isExternal ? 'VST3' : ''}</div>`;
  return `<div class="ped${look.cls}" data-pid="${esc(p.id)}" style="${look.style}" title="Toca el pedal para verlo en grande">` +
    `<div class="pn" draggable="true" title="${esc(p.name)} · arrastra para cambiar el orden"><span class="pname">${esc(p.name)}</span><span class="pled${p.enabled ? '' : ' off'}"></span></div>` +
    `${knobs}<button class="fs" title="${p.enabled ? 'Apagar' : 'Encender'} pedal"></button><button class="px" title="Quitar pedal">×</button></div>`;
}

function drawPedals() {
  const ps = $('#pscroll');
  if (!ps) return;
  const scroll = ps.scrollLeft;
  ps.innerHTML = pedals.map(pedalHtml).join('');
  $('#noPeds').hidden = pedals.length > 0;
  ps.scrollLeft = scroll;
  for (const kn of ps.querySelectorAll('.kn')) kn.addEventListener('wheel', onKnobWheel, { passive: false });
  if (big) renderBig();
}

export function updateChainName() {
  const t = trackById(store.selTrack);
  const b = $('#chainName');
  if (t && b) b.textContent = t.name;
}

const pedalOf = (el) => {
  const ped = el.closest('[data-pid]');
  return ped ? pedals.find((p) => p.id === ped.dataset.pid) : null;
};

// perillas: arrastre vertical (Mayús = fino) y rueda
function knobOf(kn) {
  const p = pedalOf(kn);
  const kw = kn.closest('.kw');
  const prm = p && p.params.find((x) => x.id === kw.dataset.param);
  return prm ? { tid: store.selTrack, pid: p.id, prm, kn, kw } : null;
}
function setKnob(k, v) {
  const { tid, pid, prm, kn, kw } = k;
  if (v === prm.value) return;
  prm.value = v;
  kn.style.setProperty('--a', knobDeg(v) + 'deg');
  const key = `pp:${pid}:${prm.id}`;
  sendLatest(key, () => call('setPedalParam', tid, pid, prm.id, v).then((res) => {
    if (!res || !Array.isArray(res.params)) return;
    const np = res.params.find((x) => x.id === prm.id);
    if (!np) return;
    prm.text = np.text;
    if (!hasNext(key)) prm.value = np.value;
    const b = kw.querySelector('b');
    if (b && b.textContent !== pretty(np.text)) b.textContent = pretty(np.text);
    const small = document.querySelector(`.ped[data-pid="${CSS.escape(pid)}"] .kw[data-param="${CSS.escape(prm.id)}"] .kn`);
    if (small) {
      small.style.setProperty('--a', knobDeg(prm.value) + 'deg');
      small.title = `${prm.name}: ${pretty(np.text)} · arrastra arriba o abajo`;
      small.nextElementSibling.textContent = tiny(np.text);
    }
  }));
}
function knobDown(ev) {
  const kn = ev.target.closest('.kn');
  const k = kn && knobOf(kn);
  if (!k) return;
  ev.preventDefault();
  let u = k.prm.value;
  startDrag(ev, (dx, dy, e, sx, sy) => {
    u = clamp(u - sy / (e.shiftKey ? 600 : 150), 0, 1);
    setKnob(k, u);
  }, null, kn);
}
board.addEventListener('pointerdown', knobDown);
function onKnobWheel(ev) {
  const k = knobOf(ev.currentTarget);
  if (!k) return;
  ev.preventDefault();
  setKnob(k, clamp(k.prm.value + (ev.deltaY < 0 ? 1 : -1) * (ev.shiftKey ? 0.002 : 0.02), 0, 1));
}

board.addEventListener('click', (ev) => {
  const t = trackById(store.selTrack);
  if (!t) return;
  const tid = t.id;
  if (ev.target.closest('#addPedal')) { openPicker(ev.target.closest('#addPedal'), tid); return; }
  if (ev.target.closest('#chainPreset')) { openChains(ev.target.closest('#chainPreset'), tid); return; }
  const fs = ev.target.closest('.fs');
  if (fs) {
    const p = pedalOf(fs);
    if (!p) return;
    p.enabled = !p.enabled;
    const ped = fs.closest('.ped');
    ped.classList.toggle('off', !p.enabled);
    ped.querySelector('.pled').classList.toggle('off', !p.enabled);
    call('setPedalEnabled', tid, p.id, p.enabled).then((list) => setPedals(tid, list));
    return;
  }
  const px = ev.target.closest('.px');
  if (px) {
    const p = pedalOf(px);
    if (p) call('removePedal', tid, p.id).then((list) => setPedals(tid, list));
    return;
  }
  const ped = ev.target.closest('.ped');
  if (ped && !ev.target.closest('.kn')) openBig(ped.dataset.pid);
});

// ── pedal en grande ──
let big = null;   // { el, pid }
function openBig(pid) {
  closeBig();
  const el = document.createElement('div');
  el.className = 'clipdlg pdlg';
  el.addEventListener('pointerdown', (e) => { if (e.target === el) closeBig(); else knobDown(e); });
  el.addEventListener('click', onBigClick);
  document.body.appendChild(el);
  big = { el, pid };
  renderBig();
}
function closeBig() { big?.el.remove(); big = null; }
function renderBig() {
  const n = pedals.findIndex((x) => x.id === big.pid), p = pedals[n];
  if (!p) { closeBig(); return; }
  const look = lookOf(p);
  const ks = p.params || [];
  big.el.innerHTML = `<div class="pbig${look.cls}" data-pid="${esc(p.id)}" style="${look.style}">
    <div class="pbh"><em>${n + 1}</em><b>${esc(p.name)}</b><button type="button" class="pbx" title="Cerrar (Esc)">×</button></div>
    ${ks.length ? `<div class="pbk">${ks.map((prm) => `<div class="kw" data-param="${esc(prm.id)}"><span class="kn" style="--a:${knobDeg(prm.value)}deg" title="Arrastra arriba o abajo · Mayús = fino"></span><small>${esc(prm.name)}</small><b class="num">${esc(pretty(prm.text))}</b></div>`).join('')}</div>`
      : '<p class="pbnone">Este plugin se ajusta en su propia ventana.</p>'}
    <p class="pbtip">Arrastra las perillas arriba o abajo · con Mayús vas más fino · rueda del mouse también</p>
    <div class="pbf">
      <button type="button" class="fs" data-b="toggle"></button><span>${p.enabled ? 'Encendido' : 'Apagado'}</span>
      ${p.isExternal ? '<button type="button" class="btn" data-b="editor">Abrir ventana del plugin</button>' : ''}
      <button type="button" class="btn" data-b="remove">Quitar pedal</button>
    </div></div>`;
  for (const kn of big.el.querySelectorAll('.kn')) kn.addEventListener('wheel', onKnobWheel, { passive: false });
}
function onBigClick(ev) {
  const tid = store.selTrack, p = big && pedals.find((x) => x.id === big.pid);
  if (!p) return;
  const b = ev.target.closest('[data-b], .pbx');
  if (!b) return;
  if (b.classList.contains('pbx')) closeBig();
  else if (b.dataset.b === 'toggle') call('setPedalEnabled', tid, p.id, !p.enabled).then((list) => setPedals(tid, list));
  else if (b.dataset.b === 'editor') call('openPedalEditor', tid, p.id);
  else if (b.dataset.b === 'remove') { closeBig(); call('removePedal', tid, p.id).then((list) => setPedals(tid, list)); }
}
document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && big) { e.stopPropagation(); closeBig(); } }, true);

// cadenas listas por instrumento
const CHAINS = [
  ['voz', 'Voz', 'noise gate · EQ · compresor · reverb'],
  ['w2e', 'Guitarra limpia', 'estilo wave to earth', true],
  ['nbt', 'Guitarra con distorsión', 'estilo Nothing But Thieves', true],
  ['acustica', 'Guitarra acústica', 'o eléctrica con ampli'],
  ['bajo', 'Bajo', 'directo · Ampli 99 bajo'],
  ['bateria', 'Batería', 'EQ · compresor · reverb'],
  ['piano', 'Piano', 'EQ · compresor · reverb'],
];
const short = (names) => names.slice(0, 3).join(' · ') + (names.length > 3 ? ` y ${names.length - 3} más` : '');

// guardar los pedales de la pista, con sus perillas, para usarlos en otra pista o en otro proyecto
function saveDialog(tid) {
  const el = document.createElement('div');
  el.className = 'clipdlg';
  el.innerHTML = `<form class="clipbox"><h4>Guardar mi cadena</h4><p class="cr">${esc(pedals.map((p) => p.name).join(' · '))}</p>
    <p class="hint">Se guarda con las perillas como están. La encuentras en «Cadenas», en cualquier pista y proyecto.</p>
    <label>Nombre<input maxlength="40" spellcheck="false" value="${esc(trackById(tid)?.name || '')}"></label>
    <p class="hint" hidden></p><div class="btns"><button type="button" class="btn">Cancelar</button><button class="btn pri">Guardar</button></div></form>`;
  document.body.appendChild(el);
  const inp = el.querySelector('input'), msg = el.querySelectorAll('.hint')[1], ok = el.querySelector('.pri');
  let over = false;
  const reset = () => { over = false; msg.hidden = true; ok.textContent = 'Guardar'; };
  inp.addEventListener('input', reset);
  el.addEventListener('keydown', (e) => { e.stopPropagation(); if (e.key === 'Escape') el.remove(); });
  el.querySelector('.btn').onclick = () => el.remove();
  el.firstElementChild.onsubmit = async (e) => {
    e.preventDefault();
    const name = inp.value.trim();
    if (!name) { inp.focus(); return; }
    const r = await call('saveChain', tid, name, over).catch(() => null);
    if (r?.list) { el.remove(); toast(`Cadena «${name}» guardada`); return; }
    msg.hidden = false;
    if (r?.exists) { over = true; msg.textContent = 'Ya tienes una cadena con ese nombre. ¿La reemplazo con estos pedales?'; ok.textContent = 'Reemplazar'; } else msg.textContent = r?.error || 'No se pudo guardar la cadena.';
  };
  inp.focus();
  inp.select();
}
const low = (l) => l.charAt(0).toLowerCase() + l.slice(1);
async function openChains(btn, tid) {
  if (menuIsFor(btn)) { closeMenu(); return; }
  const own = await call('listChains').catch(() => []) || [];
  const at = (() => { const r = btn.getBoundingClientRect(); return { x: r.left, y: r.bottom }; })();
  const put = (k, l, mine) => call(mine ? 'loadChain' : 'applyChain', tid, k).then((list) => {
    if (list?.error) { toast(list.error, 'error'); return; }
    setPedals(tid, list);
    toast(mine ? `Listo: tu cadena «${l}»` : `Listo: cadena de ${low(l)}`);
  });
  const pick = (k, l, mine) => {
    if (!pedals.length) { put(k, l, mine); return; }
    openMenu(btn, [
      { text: pedals.length === 1 ? 'Se quita el pedal que tienes ahora en esta pista.' : `Se quitan los ${pedals.length} pedales que tienes ahora en esta pista.` },
      { label: mine ? `Sí, poner «${l}»` : `Sí, poner cadena de ${low(l)}`, onClick: () => put(k, l, mine) },
      { label: 'Cancelar' },
    ], { at });
  };
  const guitar = (k, l) => openMenu(btn, [{ head: '¿CON QUÉ GUITARRA?' },
    ...[['strat', 'Stratocaster'], ['lespaul', 'Les Paul'], ['tele', 'Telecaster']].map(([g, gl]) => ({ label: gl, onClick: () => pick(`${k}:${g}`, `${l} (${gl})`) }))], { at });
  const erase = (n) => openMenu(btn, [{ text: `¿Borrar tu cadena «${n}»? Las pistas que ya la usan no cambian.` },
    { label: 'Sí, borrar', danger: true, onClick: () => call('deleteChain', n).then(() => toast(`Cadena «${n}» borrada`)) }, { label: 'Cancelar' }], { at });
  openMenu(btn, [
    { label: 'Guardar estos pedales…', act: true, disabled: !pedals.length, onClick: () => saveDialog(tid) },
    ...(own.length ? [{ head: 'MIS CADENAS' }, ...own.map((c) => ({ label: c.name, sub: short(c.pedals), keepOpen: true, onClick: () => { closeMenu(); pick(c.name, c.name, true); } })),
      { label: 'Borrar una de mis cadenas…', keepOpen: true, onClick: () => openMenu(btn, [{ head: '¿CUÁL BORRO?' }, ...own.map((c) => ({ label: c.name, keepOpen: true, onClick: () => erase(c.name) }))], { at }) }] : []),
    { head: 'CADENA LISTA PARA…' }, ...CHAINS.map(([k, l, d, g]) => ({ label: l, sub: d, keepOpen: !!g, onClick: () => (g ? guitar(k, l) : pick(k, l)) }))], { at });
}

// selector de pedales
function openPicker(btn, tid) {
  if (menuIsFor(btn)) { closeMenu(); return; }
  call('getAvailablePedals').then((list) => showPicker(btn, tid, list || [], false));
}
function showPicker(btn, tid, list, scanning) {
  const add = (type) => call('addPedal', tid, type).then((l) => {
    setPedals(tid, l);
    const ps = $('#pscroll');
    if (ps) ps.scrollLeft = ps.scrollWidth;
  }).catch(() => toast('No se pudo agregar el pedal', 'error'));
  const internos = list.filter((p) => p.category !== 'vst3');
  const vst = list.filter((p) => p.category === 'vst3');
  const items = [{ head: 'PEDALES DE ROOM 99' }, ...internos.map((p) => ({ label: p.name, onClick: () => add(p.type) })), { head: 'PLUGINS VST3' }];
  if (vst.length) items.push(...vst.map((p) => ({ label: p.name, sub: 'VST3', onClick: () => add(p.type) })));
  else items.push({ text: 'Todavía no hay plugins. Búscalos abajo.' });
  items.push({ sep: true });
  items.push({
    label: scanning ? 'Buscando plugins… (puede tardar)' : 'Buscar plugins VST3', act: true, disabled: scanning, keepOpen: true,
    onClick: () => {
      showPicker(btn, tid, list, true);
      call('scanPlugins').then((res) => {
        const found = (res || []).filter((p) => p.category === 'vst3').length;
        toast(found === 1 ? 'Se encontró 1 plugin VST3' : `Se encontraron ${found} plugins VST3`);
        if (menuIsFor(btn)) showPicker(btn, tid, res || list, false);
      }).catch(() => toast('No se pudieron buscar plugins', 'error'));
    },
  });
  openMenu(btn, items, { prefer: 'above' });
}

// reordenar arrastrando por el nombre
let dragPid = null;
board.addEventListener('dragstart', (ev) => {
  const pn = ev.target.closest && ev.target.closest('.pn');
  if (!pn) return;
  const ped = pn.closest('.ped');
  dragPid = ped.dataset.pid;
  ev.dataTransfer.effectAllowed = 'move';
  ev.dataTransfer.setData('text/plain', dragPid);
  try { ev.dataTransfer.setDragImage(ped, 75, 20); } catch (_) { /* nada */ }
  ped.classList.add('dragging');
});
board.addEventListener('dragover', (ev) => {
  if (!dragPid) return;
  const ped = ev.target.closest('.ped');
  for (const el of board.querySelectorAll('.ped.drop')) if (el !== ped) el.classList.remove('drop');
  if (!ped || ped.dataset.pid === dragPid) return;
  ev.preventDefault();
  ped.classList.add('drop');
});
board.addEventListener('drop', (ev) => {
  if (!dragPid) return;
  const ped = ev.target.closest('.ped');
  ev.preventDefault();
  const tid = store.selTrack, pid = dragPid;
  const idx = ped ? pedals.findIndex((p) => p.id === ped.dataset.pid) : -1;
  if (idx >= 0 && ped.dataset.pid !== pid) call('movePedal', tid, pid, idx).then((list) => setPedals(tid, list));
});
board.addEventListener('dragend', () => {
  dragPid = null;
  for (const el of board.querySelectorAll('.ped.drop, .ped.dragging')) el.classList.remove('drop', 'dragging');
});

