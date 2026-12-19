// Pedalera: cadena de pedales de la pista elegida + "Salida de la pista".

import { call } from './bridge.js';
import { store, trackById } from './store.js';
import { $, esc, clamp, fmtDb, dbToPos, panHtml, setPan, startDrag, sendLatest, hasNext, openMenu, menuIsFor, closeMenu, toast } from './kit.js';
import { bindWheel, syncTrack } from './controls.js';

const board = $('#board');
let pedals = [];          // Pedal[] de la pista mostrada
let pedalsFor = null;     // id de esa pista
let req = 0;
let shownFor;             // pista que muestra la pedalera ahora (undefined = nada pintado)
let meterL = null, meterR = null, meterTxt = '';

// crema, Willow, Ochre, Heath, Oil claro, Night (en ese orden, cíclico)
const COLORS = [
  { bg: '#ead7b7', fg: '#59150E', dk: false },
  { bg: '#6A7568', fg: '#08080A', dk: false },
  { bg: '#BB7935', fg: '#59150E', dk: false },
  { bg: '#59150E', fg: '#f0c48a', dk: true },
  { bg: '#3a2a21', fg: '#a9b5a5', dk: true },
  { bg: '#08080A', fg: '#BB7935', dk: true },
];
// "−2.00 dB" → "−2 dB", "12% wet" → "12 %", "0.5" queda igual
const pretty = (t) => String(t ?? '').replace(/\s*wet\b/i, '').replace(/(\d+)\.(\d+)/g, (m, a, b) => {
  const r = (Math.round(parseFloat(a + '.' + b) * 10) / 10).toString(); return r;
}).replace(/(\d)%/, '$1 %').replace(/-(?=\d)/g, '−').replace(/^\+?0 dB$/, '0 dB');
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
  meterL = meterR = null;
  meterTxt = '';
  if (!t) {
    board.innerHTML = '<div class="bh"><small>CADENA DE</small><b>—</b></div>' +
      '<div class="peds"><div class="nopeds">Elige una pista para ver su cadena de pedales.</div></div>';
    pedals = []; pedalsFor = null;
    return;
  }
  board.innerHTML = `<div class="bh"><small>CADENA DE</small><b id="chainName">${esc(t.name)}</b><button class="chip chainbtn" id="chainPreset" title="Pone una cadena de pedales lista para tu instrumento">Cadena lista ▾</button><span class="hint" id="chainHint"></span></div>
<div class="peds">
  <span class="jack"></span><div class="cable"></div>
  <div class="pscroll" id="pscroll"></div>
  <div class="outb" data-tid="${esc(t.id)}">
    <span class="cap">SALIDA DE LA PISTA</span>
    <div class="orow"><span>Volumen</span><b class="num vt">${fmtDb(t.volume)}</b></div>
    <div class="vol" title="Volumen · doble clic = 0 dB"><div style="width:${(dbToPos(t.volume) * 100).toFixed(2)}%"></div></div>
    <div class="orow"><span>Paneo</span><span class="pan3" title="Paneo · arrastra arriba o abajo · doble clic = centro">${panHtml()}</span></div>
    <div class="omtr" title="Nivel de salida (L / R)"><div><i class="ml"></i></div><div><i class="mr"></i></div></div>
  </div>
</div>`;
  setPan(board.querySelector('.outb .pan3'), t.pan);
  bindWheel(board);
  meterL = board.querySelector('.omtr .ml');
  meterR = board.querySelector('.omtr .mr');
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

function pedalHtml(p, i) {
  const c = COLORS[i % COLORS.length];
  const k = (p.params || []).slice(0, 3);
  const knobs = k.length
    ? `<div class="pk${k.length > 2 ? ' k3' : ''}">${k.map((prm) =>
      `<div class="kw" data-param="${esc(prm.id)}"><span class="kn" style="--a:${knobDeg(prm.value)}deg" title="${esc(prm.name)}: ${esc(pretty(prm.text))} · arrastra arriba o abajo"></span></div>`).join('')}</div>`
    : `<div class="vst">${p.isExternal ? 'VST3' : ''}</div>`;
  return `<div class="ped${c.dk ? ' dk' : ''}${p.enabled ? '' : ' off'}" data-pid="${esc(p.id)}" data-ci="${i}" ` +
    `style="background:${c.bg};color:${c.fg}" title="Toca el pedal para verlo en grande">` +
    `<div class="pn" draggable="true" title="Arrastra para cambiar el orden"><em>${i + 1}</em><span class="pname">${esc(p.name)}</span><span class="pled${p.enabled ? '' : ' off'}"></span></div>` +
    `${knobs}<span class="popen">ver en grande</span><button class="fs" title="${p.enabled ? 'Apagar' : 'Encender'} pedal"></button><button class="px" title="Quitar pedal">×</button></div>`;
}

function drawPedals() {
  const ps = $('#pscroll');
  if (!ps) return;
  const scroll = ps.scrollLeft;
  ps.innerHTML = pedals.map(pedalHtml).join('') +
    '<button class="addp" id="addPedal" title="Agregar pedal">+</button>' +
    (pedals.length ? '' : '<div class="nopeds">Sin pedales todavía · toca + para agregar uno</div>');
  ps.scrollLeft = scroll;
  for (const kn of ps.querySelectorAll('.kn')) kn.addEventListener('wheel', onKnobWheel, { passive: false });
  const hint = $('#chainHint');
  if (hint) hint.textContent = pedals.length ? 'Toca un pedal para verlo en grande' : '';
  if (big) renderBig();
}

export function updateChainName() {
  const t = trackById(store.selTrack);
  const b = $('#chainName');
  if (t && b) b.textContent = t.name;
}

// medidor de salida (0..1 por canal); usa transform para no recalcular el layout y solo escribe si cambió
export function setOutMeter(l, r) {
  if (!meterL) return;
  const a = (1 - l).toFixed(3), b = (1 - r).toFixed(3);
  if (a + b === meterTxt) return;
  meterTxt = a + b;
  meterL.style.transform = `scaleX(${a})`;
  meterR.style.transform = `scaleX(${b})`;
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
    if (small) { small.style.setProperty('--a', knobDeg(prm.value) + 'deg'); small.title = `${prm.name}: ${pretty(np.text)} · arrastra arriba o abajo`; }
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
  if (ped && !ev.target.closest('.kn')) openBig(ped.dataset.pid, +ped.dataset.ci);
});

// ── pedal en grande ──
let big = null;   // { el, pid, ci }
function openBig(pid, ci) {
  closeBig();
  const el = document.createElement('div');
  el.className = 'clipdlg pdlg';
  el.addEventListener('pointerdown', (e) => { if (e.target === el) closeBig(); else knobDown(e); });
  el.addEventListener('click', onBigClick);
  document.body.appendChild(el);
  big = { el, pid, ci };
  renderBig();
}
function closeBig() { big?.el.remove(); big = null; }
function renderBig() {
  const p = pedals.find((x) => x.id === big.pid);
  if (!p) { closeBig(); return; }
  const c = COLORS[big.ci % COLORS.length];
  const ks = p.params || [];
  big.el.innerHTML = `<div class="pbig${c.dk ? ' dk' : ''}${p.enabled ? '' : ' off'}" data-pid="${esc(p.id)}" style="background:${c.bg};color:${c.fg}">
    <div class="pbh"><em>${big.ci + 1}</em><b>${esc(p.name)}</b><button type="button" class="pbx" title="Cerrar (Esc)">×</button></div>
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
  ['voz', 'Voz', 'puerta · EQ · compresor · reverb'],
  ['w2e', 'Guitarra limpia', 'estilo wave to earth', true],
  ['nbt', 'Guitarra con distorsión', 'estilo Nothing But Thieves', true],
  ['acustica', 'Guitarra acústica', 'o eléctrica con ampli'],
  ['bajo', 'Bajo', 'directo · Ampli 99 bajo'],
  ['bateria', 'Batería', 'EQ · compresor · reverb'],
  ['piano', 'Piano', 'EQ · compresor · reverb'],
];
const low = (l) => l.charAt(0).toLowerCase() + l.slice(1);
function openChains(btn, tid) {
  if (menuIsFor(btn)) { closeMenu(); return; }
  const at = (() => { const r = btn.getBoundingClientRect(); return { x: r.left, y: r.bottom }; })();
  const put = (k, l) => call('applyChain', tid, k).then((list) => { setPedals(tid, list); toast(`Listo: cadena de ${low(l)}`); });
  const pick = (k, l) => {
    if (!pedals.length) { put(k, l); return; }
    openMenu(btn, [
      { text: pedals.length === 1 ? 'Se quita el pedal que tienes ahora en esta pista.' : `Se quitan los ${pedals.length} pedales que tienes ahora en esta pista.` },
      { label: `Sí, poner cadena de ${low(l)}`, onClick: () => put(k, l) },
      { label: 'Cancelar' },
    ], { at });
  };
  const guitar = (k, l) => openMenu(btn, [{ head: '¿CON QUÉ GUITARRA?' },
    ...[['strat', 'Stratocaster'], ['lespaul', 'Les Paul'], ['tele', 'Telecaster']].map(([g, gl]) => ({ label: gl, onClick: () => pick(`${k}:${g}`, `${l} (${gl})`) }))], { at });
  openMenu(btn, [{ head: 'CADENA LISTA PARA…' }, ...CHAINS.map(([k, l, d, g]) => ({ label: l, sub: d, keepOpen: !!g, onClick: () => (g ? guitar(k, l) : pick(k, l)) }))], { at });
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

