// Regla, pistas, clips con forma de onda, bucle y cabezal.

import { call } from './bridge.js';
import { store, hooks, trackById, clipById } from './store.js';
import { $, esc, clamp, fmtTime, fmtDb, dbToPos, panHtml, setPan, startDrag, dragState, openMenu, menuIsFor, closeMenu, toast } from './kit.js';
import { setTrackProp, bindWheel } from './controls.js';
import { openCleaner } from './cleaner.js';
import { openTakes, takeOf, inPieces, short } from './takes.js';
import { openPitchFix } from './pitchfix.js';
import { openSpotlight } from './spotlight.js';
import { openDrums } from './drums.js';
import { openDrummer } from './drummer.js';
import { openQueOir, queOirLabel, onSeparation } from './maqueta.js';
import { readPlan, STYLES, typeName } from './drumgen.js';
import { ic } from './icons.js';
import { detectSong, partMenu } from './song.js';
import { gridOf, ticksOf, linesOf, placeText, barsText, magnet, snapLoop } from './grid.js';

const rows = $('#rows'), rin = $('#rin'), ruler = $('#ruler'), ticksEl = $('#ticks');
const zs = $('#zs'), zi = zs.firstElementChild, zAll = $('#zAll');
const pill = $('#loopPill'), lstrip = $('#lstrip'), partsEl = $('#parts'), rph = $('#rph'), btnPlus = $('#btnPlus');
let recEl = null;
let laneW = 1, sbw = -1, rowH = 0, ticksHtml = '', partsHtml = '', parts = [];
let trkEls = new Map();        // trackId -> { key, el }: pistas ya construidas; se reutilizan si no cambiaron
const peakCache = new Map();   // "proyecto|clipId|largo|offset" -> { n, data, pending }
let fv = null;                 // fundido que se está arrastrando: { id, in, out }
const waves = new Map();       // clipId -> { cv, sig, data }: el canvas ya pintado; sobrevive a las reconstrucciones

// cada instrumento con su color, según el nombre de la pista: icono, fondo, onda y texto de la etiqueta
const LOOKS = {
  orig: ['disc', '#6A7568', '#12170f', '#c9d6c2'],
  coro: ['coro', '#7f2d1c', '#f6dcbd', '#7f2d1c'],
  voz: ['mic', '#8f2516', '#f6dcbd', '#8f2516'],
  lead: ['gtr', '#e0a860', '#3a1a10', '#e0a860'],
  guit: ['gtr', '#BB7935', '#3a1008', '#f0b878'],
  bajo: ['bass', '#7a4a2c', '#f3d9b0', '#7a4a2c'],
  piano: ['pno', '#b3a58c', '#2a1a12', '#e6dac2'],
  bat: ['drm', '#e3cfac', '#59150E', '#e3cfac'],
  otra: ['wave', '#8a5f3c', '#f3d9b0', '#7a4a2c'],
};
const NAMES = [[/coro/, 'coro'], [/voz|vocal|cant/, 'voz'], [/lead|solo|punte|requinto/, 'lead'], [/guit/, 'guit'], [/bajo|bass/, 'bajo'],
  [/piano|tecla|key|sint|synth|[oó]rgano/, 'piano'], [/bater|drum|percu|caj[oó]n/, 'bat']];
const kindOf = (t) => (t.drums ? 'bat' : (NAMES.find(([re]) => re.test(t.name.toLowerCase())) || [, 'otra'])[1]);
const lookOf = (t) => {
  const own = LOOKS[kindOf(t)];
  if (t.kind !== 'original') return own;
  return t.maqueta || own === LOOKS.otra ? LOOKS.orig : [own[0], ...LOOKS.orig.slice(1)];   // lo original siempre en verde
};

const lengthOf = () => Math.max(1, store.state?.length || 60);

// ── zoom: qué pedazo de la canción se ve. span = 0 → toda ──
const MIN_SPAN = 2;
const V = { a: 0, span: 0 };
const spanOf = () => (V.span ? Math.min(V.span, lengthOf()) : lengthOf());
const pct = (s) => ((s - V.a) / spanOf()) * 100;
const pps = () => laneW / spanOf();   // píxeles por segundo
const inView = (s) => s >= V.a && s <= V.a + spanOf();
let vraf = 0;
function setView(a, span) {
  const L = lengthOf();
  V.span = span >= L ? 0 : Math.max(MIN_SPAN, span);
  V.a = clamp(a, 0, L - spanOf());
  if (!vraf) vraf = requestAnimationFrame(() => { vraf = 0; refreshView(); });
}
// at: el segundo que se queda quieto en su lugar; si no hay, el cabezal o el centro
export function zoomBy(f, at = inView(lastPos) ? lastPos : V.a + spanOf() / 2) {
  const s0 = spanOf(), s1 = clamp(s0 / f, MIN_SPAN, lengthOf());
  setView(at - (at - V.a) * (s1 / s0), s1);
}
export const zoomAll = () => setView(0, Infinity);

export function refreshView() {
  if (!store.state) return;
  measure();
  placeClips();
  renderRuler();
  renderLines();
  renderParts();
  drawWaves();
  updateLoop(true);
  updatePlayhead(lastPos, true);
  updateRecClip(lastPos, true);
  syncBar();
}

function syncBar() {
  const L = lengthOf(), k = L / spanOf(), w = zs.clientWidth;
  zs.classList.toggle('on', k > 1);
  zAll.disabled = k <= 1;
  zi.style.width = k > 1 ? Math.round(w * k) + 'px' : '100%';
  const x = k > 1 ? (V.a / (L - spanOf())) * (zs.scrollWidth - w) : 0;
  if (Math.abs(zs.scrollLeft - x) >= 1) zs.scrollLeft = x;
}
zs.addEventListener('scroll', () => {
  const L = lengthOf(), room = zs.scrollWidth - zs.clientWidth;
  if (!V.span || room < 1) return;
  const a = (zs.scrollLeft / room) * (L - spanOf());
  if (Math.abs(a - V.a) * pps() >= 1 && Math.abs(a - V.a) / (L - spanOf()) * room >= 1) setView(a, V.span);
});
$('#zIn').addEventListener('click', () => zoomBy(1.6));
$('#zOut').addEventListener('click', () => zoomBy(1 / 1.6));
zAll.addEventListener('click', zoomAll);

// Ctrl+rueda (o pellizcar) acerca las pistas donde está el mouse; nunca agranda la ventana completa.
addEventListener('wheel', (ev) => {
  const over = store.state && ev.target.closest('.arr') && !ev.target.closest('.vol, .pan3');
  if (ev.ctrlKey) {
    ev.preventDefault();
    if (over) zoomBy(Math.exp(Math.abs(ev.deltaY) < 50 ? -ev.deltaY * 0.01 : -Math.sign(ev.deltaY) * 0.25), secAt(ev.clientX));
    return;
  }
  const d = ev.deltaX || (ev.shiftKey || ev.target.closest('.ruler') ? ev.deltaY : 0);
  if (over && V.span && d && !ev.target.closest('.zs')) { ev.preventDefault(); setView(V.a + d / pps(), V.span); }
}, { passive: false });
addEventListener('keydown', (ev) => {
  if (!ev.ctrlKey || ev.altKey || !/^[-+=_0]$/.test(ev.key)) return;
  ev.preventDefault();
  if (ev.key === '0') zoomAll(); else zoomBy(/[-_]/.test(ev.key) ? 1 / 1.6 : 1.6);
}, true);

// ── medidas (solo al cambiar de tamaño o al reconstruir) ──
export function measure() {
  const w = rows.offsetWidth - rows.clientWidth;
  if (w !== sbw) { sbw = w; document.documentElement.style.setProperty('--sbw', w + 'px'); }   // en :root recalcula todo: solo si cambió
  laneW = ruler.clientWidth || 1;
  // las pistas se reparten el alto que haya: 68 px como mínimo, 96 como máximo
  const n = store.state.tracks.length, free = rows.clientHeight - 3 - (emptyEl.isConnected ? emptyEl.offsetHeight + 3 : 0);
  const h = clamp(Math.floor(free / Math.max(1, n)) - 3, 68, 96);
  if (h !== rowH) { rowH = h; rin.style.setProperty('--h', h + 'px'); }
}

// ── partes de la canción (las que se oyeron en la original, o las que armó el Baterista) ──
function songParts() {
  const t = store.state.tracks.find((x) => x.drums && x.clips.length), plan = t && readPlan(t);
  const song = store.state.song;
  if (song && !plan?.bpm) return named(song.sections, song.start, (60 / song.bpm) * song.beats);
  if (!plan) return [];
  const m = store.state.metronome || { bpm: 120, beats: 4 }, bar = (60 / m.bpm) * m.beats;
  return named(plan.sections, t.clips[0].start, bar);
}
function named(sections, at, bar) {
  const verses = sections.filter((s) => s.type === 'verso').length;
  let v = 0;
  return sections.map((s) => {
    const p = { a: at, b: (at += s.bars * bar), name: typeName(s.type) + (s.type === 'verso' && verses > 1 ? ' ' + ++v : '') };
    return p;
  });
}
function renderParts() {
  const L = lengthOf();
  parts = songParts();
  const html = parts.filter((p) => p.a < L && p.b > V.a && pct(p.a) < 100).map((p) => {
    const l = Math.max(0, pct(p.a)), r = Math.min(101, pct(Math.min(p.b, L)));
    return `<span class="part" style="left:${l.toFixed(3)}%;width:calc(${(r - l).toFixed(3)}% - 2px)">${esc(p.name)}</span>`;
  }).join('');
  if (html !== partsHtml) partsEl.innerHTML = partsHtml = html;
}

// ── compases: la regla, las líneas y el imán los siguen mientras no pidas segundos ──
const LS_UNIT = 'room99.regla', zUnit = $('#zUnit');
let useBars = true;
try { useBars = localStorage.getItem(LS_UNIT) !== 'segundos'; } catch (_) { /* nada */ }
const grid = () => (useBars ? gridOf(store.state?.song) : null);
zUnit.addEventListener('click', () => {
  useBars = !useBars;
  try { localStorage.setItem(LS_UNIT, useBars ? 'compases' : 'segundos'); } catch (_) { /* nada */ }
  refreshView();
});
function renderLines() {
  const g = grid(), l = g ? linesOf(g, V.a, pps(), laneW) : { image: '', position: '', size: '' };
  for (const { el } of trkEls.values()) {
    const st = el.lastElementChild.style;
    st.backgroundImage = l.image;
    st.backgroundPosition = l.position;
    st.backgroundSize = l.size;
  }
}

// 0:12.3 (o 0:12.345 con d = 3)
const fmtFine = (s, d) => { const q = Math.round(s * 10 ** d); return fmtTime(Math.floor(q / 10 ** d)) + '.' + String(q % 10 ** d).padStart(d, '0'); };

// ── regla ──
export function renderRuler() {
  const span = spanOf(), g = grid();
  zUnit.hidden = !gridOf(store.state.song);
  zUnit.textContent = g ? 'Regla: compases' : 'Regla: segundos';
  if (g) {
    const html = ticksOf(g, V.a, V.a + span * 0.97, pps()).map((t) => `<span class="tick${t.beat ? ' bt' : ''}" style="left:${pct(t.s).toFixed(3)}%">${t.text}</span>`).join('');
    if (html !== ticksHtml) ticksEl.innerHTML = ticksHtml = html;
    return;
  }
  const maxTicks = Math.max(2, Math.min(12, Math.floor(laneW / 80)));
  const steps = [0.1, 0.2, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600];
  const step = steps.find((s) => span / s <= maxTicks) || 600;
  let html = '';
  for (let i = Math.ceil(V.a / step - 1e-6); ; i++) {
    const p = pct(i * step);
    if (p > 97) break;
    html += `<span class="tick" style="left:${p.toFixed(3)}%">${step < 1 ? fmtFine(i * step, 1) : fmtTime(i * step)}</span>`;
  }
  if (html !== ticksHtml) ticksEl.innerHTML = ticksHtml = html;
}

// ── pistas ──
function subText(t) {
  if (t.drums) {
    const k = store.tick.kit;
    const how = t.drums.brushes ? ' · escobillas' : '';
    const p = readPlan(t);
    const style = p ? (STYLES.find((s) => s[0] === p.style) || [, ''])[1] + ' ' + p.variant : 'Batería virtual';
    return k < 0 ? 'Falta el kit de batería' : k < 1 ? `Preparando la batería… ${Math.round((k || 0) * 100)} %` : `Baterista · ${style}${how}`;
  }
  return t.kind !== 'original' ? '' : t.maqueta ? 'Maqueta' : 'Original';
}
const todoText = (t) => (t.armed ? `Lista para grabar · ${store.state.currentInput || 'sin entrada'} · presiona R` : 'Sin grabar todavía');

// tomas del mismo pedazo de la canción: comparten más de 2 s, o la mitad de la más corta (igual que takesOverlap en el motor)
const overlaps = (a, b) => Math.min(a.start + a.length, b.start + b.length) - Math.max(a.start, b.start) > Math.min(2, a.length / 2, b.length / 2);
// una por toma, aunque esté en pedazos: el que suena, o el primero que se encima
const takesOf = (t, c) => {
  const by = new Map();
  for (const o of t.clips) if (overlaps(o, c) && (!by.has(takeOf(o)) || o === c || (by.get(takeOf(o)) !== c && !o.muted))) by.set(takeOf(o), o);
  return [...by.values()].sort((a, b) => a.start - b.start);
};
// una toma callada solo se ve si ahí no suena casi nada más
const shown = (t, c) => !c.muted || t.clips.reduce((s, o) => s + (o === c || o.muted ? 0 : Math.max(0, Math.min(o.start + o.length, c.start + c.length) - Math.max(o.start, c.start))), 0) <= Math.min(2, c.length / 2);

function clipHtml(c, t) {
  const o = t.kind !== 'mine' && !t.drums;
  const n = o || t.drums ? 1 : takesOf(t, c).length;
  const s = c.id === store.selClip;
  const q = t.maqueta ? queOirLabel(t) : '';
  const tag = t.drums ? `<button class="cn sub" data-act="drummer" title="Baterista: estilo, propuestas y partes">${esc(subText(t))}</button>`
    : q ? `<button class="cn" data-act="queoir" title="Qué instrumentos de la maqueta oír">Maqueta · ${q}</button>` : `<span class="cn">${c.spotlight ? '★ ' : ''}${esc(o ? subText(t) : inPieces(t, c) ? short(c.name, t.name) : c.name)}</span>`;
  return `<div class="clip${t.drums ? ' dr' : ''}${s ? ' s' : ''}" data-cid="${esc(c.id)}" title="${t.drums ? 'Doble clic para editar los golpes' : esc(c.name) + (o ? '' : ' · arrástrala para moverla (con Mayús, sin imán), o usa ← → · S la corta en la línea')}">` +
    `<div class="tags">${tag}` +
    `${n > 1 ? `<button class="tk" data-act="takes" title="${esc(c.name)} · elegir qué toma suena aquí"><span>${n} tomas </span>▾</button>` : ''}</div>` +
    (t.kind === 'mine' && !t.drums ? ['l', 'r'].map((e) => `<i class="eg ${e}" data-eg="${e}" title="Arrastra la orilla para recortar · lo que quitas no se borra: regresa si la jalas de vuelta"></i>`).join('') : '') +
    (t.drums ? '' : ['l', 'r'].map((e) => `<i class="fd ${e}"></i><i class="fh ${e}" data-fd="${e}" title="${e === 'l' ? 'Entrar' : 'Salir'} poco a poco: arrastra el punto · doble clic lo quita"></i>`).join('')) + '</div>';
}

// Pone cada clip en su lugar. De lo que se sale de la vista solo queda un borde (1 %), así nada mide miles de píxeles.
function placeClips() {
  const span = spanOf();
  for (const el of rin.querySelectorAll('.clip[data-cid]')) {
    const wv = waves.get(el.dataset.cid), hit = clipById(el.dataset.cid);
    if (!wv || !hit) continue;
    const c = hit.clip, d = moveOf(c);
    const hidden = c.start < 1e-4 ? Math.max(0, (c.offset || 0) - (c.trimmed || 0)) : 0;   // lo que quedó antes de 0:00 vuelve al mover a la derecha
    const cut = trimOf(c);
    const a = pct(cut ? cut.start : Math.max(0, c.start - (d ? hidden : 0) + d)), b = pct(cut ? cut.end : c.start + c.length + d);
    const l = Math.max(a, -1), r = Math.min(b, 101);
    placeFades(el, c, a, b, l, r);
    wv.rel = V.a + (l / 100) * span - (c.start + d);   // segundos del audio en el borde izquierdo
    const box = r <= l ? '' : `${l.toFixed(4)}|${(r - l).toFixed(4)}`;
    if (box === wv.box && wv.el === el) continue;
    wv.box = box;
    wv.el = el;
    el.hidden = !box;
    el.style.left = l.toFixed(4) + '%';
    el.style.width = `calc(${(r - l).toFixed(4)}% - 3px)`;
    el.firstElementChild.style.marginLeft = a < -1 ? laneW * 0.01 + 'px' : '';
  }
}

function trackHtml(t) {
  const dr = !!t.drums;
  const mine = t.kind === 'mine' || dr;
  const sel = t.id === store.selTrack;
  const clips = t.clips.filter((c) => shown(t, c)).map((c) => clipHtml(c, t)).join('');
  const todo = mine && !t.clips.length ? `<div class="todo">${esc(todoText(t))}</div>` : '';
  const [icon, bg, ink, tag] = lookOf(t);
  return `<div class="trk ${dr ? 'mine dr' : mine ? 'mine' : 'o'}${t.maqueta ? ' maq' : ''}${sel ? ' sel' : ''}" data-tid="${esc(t.id)}" style="--b:${bg};--w:${ink};--lc:${tag}">
  <div class="th">
    ${mine && !dr ? `<button class="arm${t.armed ? ' on' : ''}" data-act="arm" title="${t.armed ? 'Pista armada: R graba aquí' : 'Armar para grabar'}"></button>` : '<span></span>'}
    <div class="info">
      <div class="nm">${ic(icon)}<b class="tname" title="${esc(t.name)} · doble clic para renombrar${t.maqueta ? '' : ' · arrástrala para moverla de lugar'}">${esc(t.name)}</b></div>
      <div class="vol" title="Volumen · doble clic = 0 dB"><div style="width:${(dbToPos(t.volume) * 100).toFixed(2)}%"></div></div><span class="num vt">${fmtDb(t.volume)}</span>
    </div>
    <span class="pan3" title="Paneo · arrastra arriba o abajo · doble clic = centro">${panHtml()}</span>
    <div class="ms2"><button class="msb m${t.mute ? ' on' : ''}" data-act="mute" title="Silenciar">M</button><button class="msb s${t.solo ? ' on' : ''}" data-act="solo" title="Solo">S</button></div>
  </div>
  <div class="lane">${clips}${todo}</div>
</div>`;
}

const IMPORT_ICON = '<svg viewBox="0 0 24 24" width="22" height="22" fill="none" stroke="currentColor" stroke-width="2.2" stroke-linecap="round" stroke-linejoin="round"><path d="M12 4v11"/><path d="M7.5 10.5L12 15l4.5-4.5"/><path d="M5 19.5h14"/></svg>';

const tpl = document.createElement('template');
const make = (html) => { tpl.innerHTML = html; return tpl.content.firstElementChild; };
const emptyEl = make(`<div class="emptyrow"><div class="empty"><span class="ei">${IMPORT_ICON}</span><div><b>Importa la canción original</b>` +
  `<span>Elige las pistas separadas de la canción (voz, piano, batería…) para grabar tus capas encima.</span></div>` +
  `<button class="btn pri" data-act="import">Importar pistas</button></div></div>`);
const ovEl = make('<div class="ov"><div class="loopr" hidden></div><div class="ph"></div><div class="mvl" hidden><b></b></div></div>');
const ph = ovEl.querySelector('.ph'), loopr = ovEl.querySelector('.loopr'), mvl = ovEl.querySelector('.mvl');

// Con cada State solo se construyen las pistas cuyo contenido cambió; las demás se quedan
// en su lugar (sin volver a calcular su estilo ni su layout, y con sus formas de onda ya pintadas).
onSeparation(() => renderTracks());

let viewOf = null;
export function renderTracks() {
  const st = store.state;
  if (st.session.name !== viewOf) { viewOf = st.session.name; V.a = V.span = 0; }   // otro proyecto: se ve completo
  if (V.a > lengthOf() - spanOf()) V.a = lengthOf() - spanOf();
  const want = st.tracks.some((t) => t.kind === 'original') ? [] : [emptyEl];
  const next = new Map();
  for (const t of st.tracks) {
    const html = trackHtml(t), key = html + t.pan;
    let c = trkEls.get(t.id);
    if (!c || c.key !== key) {
      c = { key, el: make(html) };
      setPan(c.el.querySelector('.pan3'), t.pan);
      bindWheel(c.el);
    }
    next.set(t.id, c);
    want.push(c.el);
  }
  trkEls = next;
  want.push(ovEl);
  let cur = rin.firstElementChild;
  for (const node of want) {
    if (node === cur) cur = cur.nextElementSibling;
    else rin.insertBefore(node, cur);
  }
  while (cur) { const n = cur.nextElementSibling; cur.remove(); cur = n; }
  // los canvas ya pintados van (o siguen) en su clip; no se crean ni se repintan si nada cambió
  const live = new Set();
  for (const el of rin.querySelectorAll('.clip[data-cid]')) {
    const id = el.dataset.cid;
    let wv = waves.get(id);
    if (!wv) waves.set(id, (wv = { cv: document.createElement('canvas'), sig: '', data: null }));
    if (wv.cv.parentNode !== el) el.appendChild(wv.cv);
    live.add(id);
  }
  for (const id of waves.keys()) if (!live.has(id)) waves.delete(id);
  updateQuiet();
  refreshView();
}

// pistas apagadas por mute o porque otra está en solo
export function updateQuiet() {
  const tracks = store.state.tracks;
  const anySolo = tracks.some((t) => t.solo);
  for (const el of rin.querySelectorAll('.trk')) {
    const t = trackById(el.dataset.tid);
    el.classList.toggle('quiet', !!t && (t.mute || (anySolo && !t.solo)));
  }
}

export function markSelection() {
  for (const el of rin.querySelectorAll('.trk')) el.classList.toggle('sel', el.dataset.tid === store.selTrack);
}

// ── formas de onda: cada canvas se pinta una vez y solo se repinta si cambia su tamaño, color o picos ──
// (con el proyecto: los ids de clip empiezan igual en todos, y dos versiones de una canción duran lo mismo)
const peakKey = (c) => `${store.state.session.name}|${c.id}|${c.length}|${c.offset || 0}`;

export function drawWaves(only) {
  const items = [];
  for (const id of only || waves.keys()) {
    const wv = waves.get(id);
    if (wv) items.push({ id, wv, w: wv.cv.clientWidth, h: wv.cv.clientHeight });   // primero todas las lecturas
  }
  for (const it of items) drawOne(it);
}

function drawOne({ id, wv, w, h }) {
  const found = clipById(id);
  if (!found || w < 2 || h < 2) return;
  const { clip, track } = found;
  if (track.drums) {
    const plan = readPlan(track);
    const sig = `${w}x${h}@${window.devicePixelRatio || 1}|${wv.rel.toFixed(4)}|${pps().toFixed(3)}|${track.drums.hits.length}|${clip.length}|${track.drums.hits.slice(0, 60).join()}` +
      (track.drums.plan || '').length + (plan ? plan.sections.map((s) => s.bars).join() : '');
    if (sig !== wv.sig) { wv.sig = sig; paintDrums(wv.cv, w, h, track.drums.hits, clip.length, plan, wv.rel); }
    return;
  }
  const key = peakKey(clip), k = pps(), dpr = window.devicePixelRatio || 1;
  const need = Math.max(4, Math.round((laneW * clip.length) / lengthOf() / 4));   // la onda completa, a lo ancho de la pantalla
  let e = peakCache.get(key);
  if (!e || (!e.pending && e.n < need * 0.8)) {
    e = { n: need, data: e ? e.data : null, pending: true };
    peakCache.set(key, e);
    const entry = e;
    call('getPeaks', clip.id, need).then((data) => {
      entry.pending = false;
      if (Array.isArray(data)) { entry.data = data; entry.n = need; }
      else if (peakCache.get(key) === entry) peakCache.delete(key);   // el motor la soltó al cerrar el proyecto: se vuelve a pedir
      drawWaves([clip.id]);
    }).catch(() => { entry.pending = false; });
  }
  // de cerca se pide solo el pedazo que se ve (y un poco a los lados); mientras llega, la onda completa
  const a = Math.max(0, wv.rel), b = Math.min(clip.length, wv.rel + w / k), fine = V.span > 0 && k * clip.length > need * 4 * 1.25;
  let data = e.data, from = 0, len = clip.length;
  const z = wv.zoom && wv.zoom.key === key ? wv.zoom : null;
  if (fine && b > a) {
    if (z && z.a <= a + 1e-3 && z.b >= b - 1e-3 && z.k >= k * 0.8) { data = z.data; from = z.a; len = z.b - z.a; }
    else if (!wv.asking) {
      const za = Math.max(0, a - (b - a) / 2), zb = Math.min(clip.length, b + (b - a) / 2);
      wv.asking = true;
      call('getPeaks', clip.id, Math.max(8, Math.ceil(((zb - za) * k) / 4 * 1.5)), za, zb - za).then((d) => {
        wv.asking = false;
        if (Array.isArray(d) && d.length) { wv.zoom = { key, a: za, b: zb, k, data: d }; drawWaves([clip.id]); }
      }).catch(() => { wv.asking = false; });
    }
  }
  const color = lookOf(track)[2];
  const sig = `${w}x${h}@${dpr}${color}|${wv.rel.toFixed(4)}|${k.toFixed(3)}`;
  if (sig === wv.sig && data === wv.data) return;
  wv.sig = sig;
  wv.data = data;
  paint(wv.cv, w, h, dpr, data, color, wv.rel, from, len);
}

// golpes de la batería: platillos arriba, tarola en medio, bombo abajo
const ROW = { 49: 0, 57: 0, 51: 0.12, 53: 0.12, 42: 0.25, 46: 0.25, 44: 0.25, 48: 0.5, 45: 0.58, 43: 0.66, 38: 0.42, 37: 0.42, 36: 0.86 };
function paintDrums(cv, w, h, hits, len, plan, rel) {
  const k = pps();
  const dpr = window.devicePixelRatio || 1;
  cv.width = Math.max(1, Math.round(w * dpr));
  cv.height = Math.max(1, Math.round(h * dpr));
  const x = cv.getContext('2d', { willReadFrequently: true });
  x.setTransform(dpr, 0, 0, dpr, 0, 0);
  const ih = h - 8;
  if (plan) {
    const total = plan.sections.reduce((a, s) => a + s.bars, 0);
    let b = 0;
    x.fillStyle = 'rgba(89,21,14,.22)';
    for (const s of plan.sections) { if (b) x.fillRect(Math.round(((b / total) * len - rel) * k), 0, 1, h); b += s.bars; }
  }
  for (let i = 0; i + 2 < hits.length; i += 3) {
    const t = hits[i], n = hits[i + 1], v = hits[i + 2];
    const r = ROW[n] ?? 0.5;
    x.globalAlpha = 0.3 + 0.7 * (v / 127);
    x.fillStyle = n === 36 || n === 38 ? '#59150E' : n === 49 || n === 57 ? '#a3601f' : '#8a7350';
    x.fillRect(Math.round((t - rel) * k), r * ih, n === 36 ? 3 : 2, 7);
  }
}

// rel: segundo del audio en el borde izquierdo · data cubre [from, from + len]. Cada barra cae exacta bajo la regla.
function paint(cv, w, h, dpr, data, color, rel, from, len) {
  cv.width = Math.max(1, Math.round(w * dpr));
  cv.height = Math.max(1, Math.round(h * dpr));
  // en memoria (no en la GPU): son dibujos fijos y así no crean una capa por clip
  const x = cv.getContext('2d', { willReadFrequently: true });
  x.setTransform(dpr, 0, 0, dpr, 0, 0);
  x.fillStyle = color;
  if (!data || !data.length) {
    x.globalAlpha = 0.35;
    x.fillRect(0, h / 2 - 0.5, w, 1);
    return;
  }
  const step = 4, bar = 3, n = data.length, k = pps();
  const off = Math.round(rel * k * dpr) / dpr, q = n / len;
  x.beginPath();
  for (let i = Math.max(0, Math.floor(off / step)); i * step - off < w; i++) {
    const i0 = Math.max(0, Math.floor(((i * step) / k - from) * q)), i1 = Math.max(i0 + 1, Math.floor((((i + 1) * step) / k - from) * q));
    if (i0 >= n) break;
    let v = 0;
    for (let k = i0; k < i1 && k < n; k++) if (data[k] > v) v = data[k];
    const bh = Math.max(0.6, clamp(v, 0, 1) * (h / 2));
    if (x.roundRect) x.roundRect(i * step - off, h / 2 - bh, bar, bh * 2, 1);
    else x.rect(i * step - off, h / 2 - bh, bar, bh * 2);
  }
  x.fill();
}

// ── cabezal, bucle y toma en curso (los llama cada cuadro; no reconstruyen nada) ──
let lastX = null, lastPos = 0;
export function updatePlayhead(pos, force) {
  pos = pos || 0;
  // con zoom, la vista sigue al cabezal cuando se sale por la orilla o salta; si tú moviste la vista, la deja en paz
  if (V.span && !inView(pos) && dragState.n === 0 && (inView(lastPos) || Math.abs(pos - lastPos) > 1)) setView(pos - spanOf() * 0.08, V.span);
  lastPos = pos;
  const dpr = window.devicePixelRatio || 1;   // en píxeles enteros del dispositivo: la línea siempre nítida
  const x = Math.round(clamp(pct(Math.min(pos, lengthOf())) / 100, -0.1, 1.1) * laneW * dpr) / dpr;
  if (!force && x === lastX) return;
  lastX = x;
  const tr = `translateX(${x}px)`;
  rph.style.transform = tr;
  ph.style.transform = tr;
}

let lastLoop = '';
export function updateLoop(force) {
  const t = store.tick, d = store.loopDrag;
  const a = d ? d.a : +t.loopStart || 0, b = d ? d.b : +t.loopEnd || 0;
  const on = d ? true : !!t.looping;
  const valid = b - a >= 0.05;
  const key = `${a.toFixed(2)}|${b.toFixed(2)}|${on}|${laneW}`;
  if (!force && key === lastLoop) return;
  lastLoop = key;
  const l = clamp(pct(a), 0, 101), w = clamp(pct(b), 0, 101) - l, px = (w / 100) * laneW;
  if (valid) {
    pill.hidden = w <= 0;
    pill.style.left = l.toFixed(4) + '%';
    pill.style.width = `calc(${w.toFixed(4)}% - 2px)`;
    pill.classList.toggle('loop', on);
    const part = parts.find((p) => Math.abs(p.a - a) < 0.2 && Math.abs(p.b - b) < 0.2);
    const g = grid(), times = (g && barsText(g, a, b)) || `${fmtTime(a)} – ${fmtTime(b)}`;
    pill.textContent = !on && parts.length ? '' : px > 170 ? `Bucle · ${part ? part.name : times}` : px > 54 ? 'Bucle' : '';
    pill.title = 'Bucle · ' + times;
    lstrip.textContent = '';
  } else {
    pill.hidden = true;
    lstrip.textContent = parts.length ? '' : 'Arrastra sobre la regla para marcar un bucle';
  }
  loopr.hidden = !(on && valid && w > 0);
  loopr.style.left = l.toFixed(4) + '%';
  loopr.style.width = w.toFixed(4) + '%';
}

let recBox = '';
export function updateRecClip(pos, force) {
  if (!store.tick.recording || store.recStart == null || !store.state) {
    if (recEl) { recEl.remove(); recEl = null; }
    return;
  }
  if (!recEl || force) {
    const armed = store.state.tracks.find((x) => x.armed);
    const lane = armed && rin.querySelector(`.trk[data-tid="${CSS.escape(armed.id)}"] .lane`);
    if (!lane) return;
    if (!recEl || recEl.parentNode !== lane) {
      if (recEl) recEl.remove();
      recEl = document.createElement('div');
      recEl.className = 'clip recclip';
      recEl.innerHTML = '<span class="cn">Grabando…</span>';
      lane.appendChild(recEl);
    }
    recBox = '';
  }
  // en píxeles enteros: solo toca el estilo cuando la toma creció un píxel
  const a = store.recStart, b = Math.max(a, pos), px = (s) => Math.round(clamp(pct(s) / 100, -0.01, 1.01) * laneW);
  const left = px(a), w = px(b) - left;
  const box = left + '|' + w;
  if (box === recBox) return;
  recBox = box;
  recEl.style.left = left + 'px';
  recEl.style.width = w + 'px';
}

// ── interacción ──
const secAt = (clientX) => {
  const r = ruler.getBoundingClientRect();
  return V.a + clamp((clientX - r.left) / r.width, 0, 1) * spanOf();
};
const snap = (s) => { const q = pps() > 60 ? 1000 : 10; return Math.round(s * q) / q; };   // de cerca, al milisegundo

// regla: clic = ir ahí · arrastrar = marcar bucle (se pega a los compases; con Mayús, libre)
ruler.addEventListener('pointerdown', (ev) => {
  if (ev.button !== 0 || !store.state) return;
  const t0 = secAt(ev.clientX);
  startDrag(ev, (dx, dy, e) => {
    const t1 = secAt(e.clientX);
    const a = Math.min(t0, t1), b = Math.max(t0, t1), g = !e.shiftKey && grid();
    store.loopDrag = g ? snapLoop(g, a, b, pps(), lengthOf()) : { a: snap(a), b: snap(b) };
    updateLoop();
  }, (moved) => {
    const d = store.loopDrag;
    store.loopDrag = null;
    if (moved && d && d.b - d.a >= (V.span ? 0.1 : 0.5)) {
      const { a, b } = d;
      Object.assign(store.tick, { looping: true, loopStart: a, loopEnd: b });
      call('transport', 'loop', true, a, b).then(hooks.applyTransport);
    } else if (!moved) hooks.seek(snap(t0));
    updateLoop(true);
  });
});

function selectClip(id) {
  if (store.selClip === id) return;
  store.selClip = id;
  for (const el of rin.querySelectorAll('.clip.s')) el.classList.remove('s');
  if (id) rin.querySelector(`.clip[data-cid="${CSS.escape(id)}"]`)?.classList.add('s');
}

const askRemoveTrack = (anchor, t, opts) => openMenu(anchor, [
  { text: `¿Eliminar «${t.name}»? Sus tomas salen de la sesión.` },
  { label: 'Sí, eliminar', danger: true, onClick: () => call('removeTrack', t.id).then(hooks.applyState) },
  { label: 'Cancelar' },
], opts);

// con una ventana abierta encima, las teclas no son para las pistas
const covered = () => [...document.querySelectorAll('.clipdlg,.menu,#home')].some((e) => e.checkVisibility());

// Supr: una grabación tuya se borra al momento (Ctrl+Z la regresa); una pista importada o la batería pregunta antes.
export function deleteSelected() {
  const hit = clipById(store.selClip);
  if (!hit || covered()) return;
  const { track, clip } = hit;
  if (track.kind !== 'mine' || track.drums) {
    const el = rin.querySelector(`.clip[data-cid="${CSS.escape(clip.id)}"]`);
    if (el) askRemoveTrack(el, track);
    return;
  }
  call('removeClip', clip.id).then((st) => {
    if (st.error) { toast(st.error, 'error'); return; }
    hooks.applyState(st);
    if (!clipById(clip.id)) toast(`«${clip.name}» borrada · Ctrl+Z la regresa`);
  });
}

// ── cortar una toma en dos: S corta donde está la línea; con clic derecho, donde está el mouse ──
const splits = (hit, at) => movable(hit) && at > hit.clip.start + 0.05 && at < hit.clip.start + hit.clip.length - 0.05;

export function splitAt(at = store.tick.position, id = store.selClip) {
  if (covered() || store.tick.recording) return;
  let hit = clipById(id);
  if (!splits(hit, at)) {
    const t = trackById(store.selTrack), c = t && t.clips.find((x) => !x.muted && splits({ track: t, clip: x }, at));
    hit = c ? { track: t, clip: c } : null;
  }
  if (!hit) { toast('Pon la línea dentro de una toma tuya y pícale S para cortarla ahí'); return; }
  const before = new Set(hit.track.clips.map((c) => c.id)), cid = hit.clip.id;
  call('splitClip', cid, at).then((st) => {
    if (st.error) { toast(st.error, 'error'); return; }
    hooks.applyState(st);
    const piece = trackById(hit.track.id)?.clips.find((c) => !before.has(c.id)), rest = clipById(cid)?.clip;
    if (!piece || !rest) return;
    selectClip(piece.length <= rest.length ? piece.id : cid);   // casi siempre sobra el pedazo corto
    toast('Toma cortada · Supr borra el pedazo marcado');
  });
}

// Doblador: dos copias de la voz, una a cada lado y un poquito después. Es un pedal, así que sigue a cualquier toma de la pista.
async function doubleTrack(t) {
  hooks.selectTrack(t.id);
  const has = (await call('getPedals', t.id)).some((p) => p.type === 'doubler');
  if (!has) { await call('addPedal', t.id, 'doubler'); hooks.refreshPedals(); }
  setTimeout(() => { const ps = document.getElementById('pscroll'); if (ps) ps.scrollLeft = ps.scrollWidth; }, 200);   // que se vea el pedal
  toast(has ? `«${t.name}» ya tiene Doblador: ajústalo abajo, en sus pedales` : `«${t.name}» doblada a los lados · ajústala en el pedal Doblador`);
}

// ── mover una toma: arrastrarla, o ← → de a 10 ms (Mayús: 100 ms) ──
// mv.at recuerda de dónde salió: cuando llega el estado con la toma ya movida, el adelanto deja de aplicarse solo.
let mv = null, nudgeT = 0;
// mv.edge ('l' o 'r') es lo mismo con una orilla: la toma no se mueve, se recorta.
const placeKey = (c) => `${c.start}|${c.offset || 0}|${c.length}`;
const mine = (c) => mv && mv.id === c.id && mv.at === placeKey(c);
// Entrada y salida poco a poco: la sombra del fundido y el punto que se arrastra. Los 5 ms contra el «clic» no se dibujan.
const fades = (c) => (fv && fv.id === c.id ? [fv.in, fv.out] : [c.fadeIn || 0, c.fadeOut || 0]);
function placeFades(el, c, a, b, l, r) {
  const k = pps(), px = laneW / 100, wide = (b - a) * px, room = wide > 46;
  fades(c).forEach((s, i) => {
    const e = i ? 'r' : 'l', side = i ? 'right' : 'left', w = s > 0.006 ? Math.min(s * k, wide) : 0;
    const out = (i ? r - b : a - l) * px;   // la orilla de verdad puede quedar fuera de la vista
    const sh = el.querySelector('.fd.' + e), dot = el.querySelector('.fh.' + e);
    if (!sh) return;
    sh.style[side] = out + 'px';
    sh.style.width = w + 'px';
    dot.hidden = !room;
    dot.classList.toggle('on', w > 0);
    dot.style[side] = out + clamp(w, 12, wide - 12) - 7 + 'px';
  });
}
function setFades(c, a, b) {
  return call('setFades', c.id, a, b).then((st) => { fv = null; if (st.error) toast(st.error, 'error'); else hooks.applyState(st); refreshView(); }).catch(() => { fv = null; refreshView(); });
}

const moveOf = (c) => (mine(c) && !mv.edge ? mv.d : 0);
const trimOf = (c) => (mine(c) && mv.edge ? { start: c.start + (mv.edge === 'l' ? mv.d : 0), end: c.start + c.length + (mv.edge === 'r' ? mv.d : 0) } : null);
const movable = (hit) => hit && hit.track.kind === 'mine' && !hit.track.drums;

const barHint = (s) => { const g = grid(); return g ? placeText(g, s) + ' · ' : ''; };
function previewMove(c, d) {
  if (!mv || mv.id !== c.id) mv = { id: c.id, at: placeKey(c), d: 0 };
  mv.d = Math.max(d, 0.1 - c.start - c.length);   // que siempre quede algo a la vista
  const at = c.start + mv.d, ms = Math.round(mv.d * 1000);
  mvl.hidden = false;
  mvl.style.left = clamp(pct(Math.max(0, at)), 0, 100) + '%';
  mvl.classList.toggle('flip', pct(at) > 75);
  mvl.firstElementChild.textContent = `${barHint(Math.max(0, at))}${fmtFine(Math.max(0, at), 3)} · ${ms < 0 ? '−' : '+'}${Math.abs(ms) < 1000 ? Math.abs(ms) + ' ms' : (Math.abs(ms) / 1000).toFixed(2) + ' s'}`;
  placeClips();
  drawWaves([c.id]);
}
// hasta dónde puede ir cada orilla: lo que dura la grabación, sin pasar de 0:00 ni cerrarse por completo
function previewTrim(c, edge, d) {
  if (!mv || mv.id !== c.id) mv = { id: c.id, at: placeKey(c), d: 0, edge };
  const origin = c.start - (c.offset || 0), end = c.start + c.length;
  const full = origin + Math.max(c.source || 0, (c.offset || 0) + c.length);
  mv.d = edge === 'l' ? clamp(d, Math.max(0, origin) - c.start, c.length - 0.05) : clamp(d, 0.05 - c.length, full - end);
  const at = edge === 'l' ? c.start + mv.d : end + mv.d, off = edge === 'l' ? mv.d : -mv.d, ms = Math.round(Math.abs(off) * 1000);
  mvl.hidden = false;
  mvl.style.left = clamp(pct(at), 0, 100) + '%';
  mvl.classList.toggle('flip', pct(at) > 75);
  mvl.firstElementChild.textContent = `${barHint(at)}${fmtFine(at, 3)} · ${off < 0 ? 'regresa' : 'quita'} ${ms < 1000 ? ms + ' ms' : (ms / 1000).toFixed(2) + ' s'}`;
  placeClips();
  drawWaves([c.id]);
}
function commitMove() {
  clearTimeout(nudgeT);
  nudgeT = 0;
  mvl.hidden = true;
  const m = mv;
  if (!m) return;
  const end = (st) => { if (mv === m) mv = null; if (st) hooks.applyState(st); else refreshView(); };
  if (Math.abs(m.d) < 0.0005 && !m.to) { end(); return; }
  const playing = (m.to ? trackById(m.to) : clipById(m.id)?.track)?.clips.filter((c) => !c.muted && c.id !== m.id) || [];
  const c = clipById(m.id)?.clip, cut = c && trimOf(c);
  (cut ? call('trimClip', m.id, cut.start, cut.end) : call('moveClip', m.id, m.d, m.to || '')).then((st) => {
    if (st.error) { toast(st.error, 'error'); end(); return; }
    end(st);
    if (m.to && clipById(m.id)?.track.id === m.to) { hooks.selectTrack(m.to); toast(`Toma pasada a «${trackById(m.to).name}» · Ctrl+Z la regresa`); }
    const under = playing.find((c) => clipById(c.id)?.clip.muted);
    if (under) toast(`«${under.name}» quedó debajo y ya no suena · la eliges en el botón de tomas`);
  }).catch(() => end());
}
export function nudge(d) {
  const hit = clipById(store.selClip);
  if (!movable(hit) || covered() || store.tick.recording) return;
  previewMove(hit.clip, moveOf(hit.clip) + d);
  clearTimeout(nudgeT);
  nudgeT = setTimeout(commitMove, 500);
}
// ── pasar una toma a otra pista: al arrastrarla arriba o abajo se ve su sombra en la pista de destino ──
const ghost = make('<div class="ghost"><b></b></div>');
const canHost = (t) => t && t.kind === 'mine' && !t.drums;
function trackAt(y) {
  for (const el of rin.querySelectorAll('.trk')) { const r = el.getBoundingClientRect(); if (y >= r.top && y < r.bottom) return trackById(el.dataset.tid); }
  return null;
}
function showGhost(el, to, name) {
  const lane = to && rin.querySelector(`.trk[data-tid="${CSS.escape(to)}"] .lane`);
  el.classList.toggle('away', !!lane);
  if (!lane) { ghost.remove(); return; }
  if (ghost.parentNode !== lane) lane.appendChild(ghost);
  ghost.style.left = el.style.left;
  ghost.style.width = el.style.width;
  ghost.firstElementChild.textContent = name;
}
const sendToTrack = (cid, to) => call('moveClip', cid, 0, to).then((st) => {
  if (st.error) { toast(st.error, 'error'); return; }
  hooks.applyState(st);
  if (clipById(cid)?.track.id === to) { hooks.selectTrack(to); toast(`Toma pasada a «${trackById(to).name}» · Ctrl+Z la regresa`); }
});

// ── acomodar las pistas: se arrastran de su nombre; la maqueta va siempre arriba ──
rin.addEventListener('pointerdown', (ev) => {
  const nm = ev.target.closest('.nm'), trk = nm?.closest('.trk'), t = trk && trackById(trk.dataset.tid);
  if (ev.button !== 0 || !t || t.maqueta || ev.target.closest('input') || store.tick.recording) return;
  const clean = () => { for (const e of rin.querySelectorAll('.ins-a,.ins-b')) e.classList.remove('ins-a', 'ins-b'); };
  let before = null;   // id de la pista que quedará abajo · '' = hasta el final · null = no cambia
  startDrag(ev, (dx, dy, e) => {
    trk.classList.add('lift');
    clean();
    before = null;
    const els = [...rin.querySelectorAll('.trk:not(.maq)')], i = els.indexOf(trk);
    let k = els.findIndex((x) => { const r = x.getBoundingClientRect(); return e.clientY < r.top + r.height / 2; });
    if (k < 0) k = els.length;
    if (k === i || k === i + 1) return;
    before = k < els.length ? els[k].dataset.tid : '';
    (els[k] || els[k - 1]).classList.add(els[k] ? 'ins-b' : 'ins-a');
  }, () => {
    trk.classList.remove('lift');
    clean();
    if (before !== null) call('moveTrack', t.id, before).then((st) => { if (st.error) toast(st.error, 'error'); else hooks.applyState(st); });
  }, ev.target.closest('.tname') || nm);
});

rin.addEventListener('pointerdown', (ev) => {
  const dot = ev.target.closest('.fh'), el = dot && dot.closest('.clip'), c = el && clipById(el.dataset.cid)?.clip;
  if (ev.button !== 0 || !c || store.tick.recording) return;
  const left = dot.dataset.fd === 'l', k = pps(), [a, b] = fades(c), was = left ? a : b;
  const from = Math.max(was, was > 0.006 ? 0 : 12 / k);   // el punto sin usar espera a 12 px de la orilla
  startDrag(ev, (dx) => {
    const s = clamp(from + (left ? dx : -dx) / k, 0, c.length - (left ? b : a)), v = s * k < 13 && was <= from && s <= 12 / k ? 0 : s;
    fv = { id: c.id, in: left ? v : a, out: left ? b : v };
    const at = left ? c.start + v : c.start + c.length - v;
    mvl.hidden = false;
    mvl.style.left = clamp(pct(at), 0, 100) + '%';
    mvl.classList.toggle('flip', pct(at) > 75);
    mvl.firstElementChild.textContent = v ? `${left ? 'entra' : 'sale'} en ${v.toFixed(2)} s` : 'sin fundido';
    placeClips();
  }, (moved) => { mvl.hidden = true; if (moved && fv) setFades(c, fv.in, fv.out); else fv = null; }, dot);
});
rin.addEventListener('dblclick', (ev) => {
  const dot = ev.target.closest('.fh'), c = dot && clipById(dot.closest('.clip').dataset.cid)?.clip;
  if (c) setFades(c, dot.dataset.fd === 'l' ? 0 : c.fadeIn || 0, dot.dataset.fd === 'l' ? c.fadeOut || 0 : 0);
});

rin.addEventListener('pointerdown', (ev) => {
  const el = ev.target.closest('.clip[data-cid]'), hit = el && clipById(el.dataset.cid);
  if (ev.target.closest('.fh') || ev.button !== 0 || !movable(hit) || ev.target.closest('[data-act]') || store.tick.recording) return;
  if (nudgeT) commitMove();
  const c = hit.clip, d0 = moveOf(c), k = pps(), edge = ev.target.closest('.eg')?.dataset.eg;
  const from = edge === 'r' ? c.start + c.length : c.start;   // lo que se acerca al imán: el principio, o la orilla que jalas
  // imán: el cabezal, el bucle y las partes de la canción (6 px), y los compases o tiempos (4 px). Mayús lo suelta.
  const marks = [lastPos, +store.tick.loopStart || 0, +store.tick.loopEnd || 0, ...parts.map((p) => p.a)].filter((m) => Math.abs(m - from) > 0.0005);
  const g = grid();
  startDrag(ev, (dx, dy, e) => {
    el.classList.add('mv');
    selectClip(c.id);
    let d = d0 + dx / k;
    const over = !edge && trackAt(e.clientY), to = canHost(over) && over.id !== hit.track.id ? over.id : null;
    if (to && !e.shiftKey && Math.abs(dx) < 14) d = d0;   // solo cambia de pista: no se mueve en el tiempo
    else if (!e.shiftKey) {
      const beat = g && magnet(g, from + d, k), pulls = marks.filter((m) => Math.abs(m - from - d) * k < 6);
      if (g && beat !== null && Math.abs(beat - from) > 0.0005) pulls.push(beat);
      if (pulls.length) d = pulls.map((m) => m - from).sort((a, b) => Math.abs(a - d) - Math.abs(b - d))[0];
    }
    if (edge) previewTrim(c, edge, d); else { previewMove(c, d); mv.to = to; showGhost(el, to, c.name); }
  }, (moved) => { el.classList.remove('mv'); showGhost(el, null); if (moved) commitMove(); }, el);
});

rin.addEventListener('click', (ev) => {
  const actEl = ev.target.closest('[data-act]');
  const trk = ev.target.closest('.trk');
  const id = trk && trk.dataset.tid;
  if (actEl) {
    const act = actEl.dataset.act;
    if (act === 'import') { importOriginals(); return; }
    const t = trackById(id);
    if (!t) return;
    if (act === 'takes') { chooseTake(actEl, t, actEl.closest('.clip').dataset.cid); return; }
    if (act === 'mute') setTrackProp(id, 'mute', !t.mute);
    else if (act === 'solo') setTrackProp(id, 'solo', !t.solo);
    else if (act === 'arm') setTrackProp(id, 'arm', !t.armed);
    else if (act === 'drummer') openDrummer(id, { atSec: store.tick.position });
    else if (act === 'queoir') openQueOir(actEl);
    return;
  }
  const clipEl = ev.target.closest('.clip[data-cid]');
  if (clipEl) {
    selectClip(clipEl.dataset.cid);
    hooks.selectTrack(id);
    return;
  }
  if (ev.target.closest('.th') || ev.target.closest('.emptyrow')) return;
  // espacio vacío de un carril (o debajo de las pistas): ir a ese punto
  if (ev.clientX >= ruler.getBoundingClientRect().left) {
    selectClip(null);
    hooks.seek(snap(secAt(ev.clientX)));
  }
});

// elegir pista al tocar su encabezado
rin.addEventListener('pointerdown', (ev) => {
  const th = ev.target.closest('.th');
  if (th) hooks.selectTrack(th.closest('.trk').dataset.tid);
});

rin.addEventListener('dblclick', (ev) => {
  const dc = ev.target.closest('.clip.dr');
  if (dc) { openDrums(dc.closest('.trk').dataset.tid, secAt(ev.clientX)); return; }
  const b = ev.target.closest('.tname');
  if (b) startRename(b.closest('.trk').dataset.tid);
});

ruler.addEventListener('contextmenu', (ev) => {
  ev.preventDefault();
  const at = secAt(ev.clientX), i = parts.findIndex((p) => at >= p.a && at < p.b), pos = { at: { x: ev.clientX, y: ev.clientY } };
  if (i >= 0 && parts.length === store.state.song?.sections.length) openMenu(ruler, partMenu(i, at), pos);
  else if (store.state.tracks.some((t) => t.kind === 'original')) openMenu(ruler, [{ label: 'Detectar las partes de la canción', onClick: () => detectSong() }], pos);
});
rin.addEventListener('contextmenu', (ev) => {
  const clipEl = ev.target.closest('.clip[data-cid]');
  if (clipEl) {
    const tr = trackById(clipEl.closest('.trk')?.dataset.tid);
    if (tr && tr.drums) {
      ev.preventDefault();
      const at = secAt(ev.clientX);
      openMenu(clipEl, [
        { label: 'Baterista…', sub: 'estilo y partes', onClick: () => openDrummer(tr.id, { atSec: at }) },
        { label: 'Editar golpes de este compás…', onClick: () => openDrums(tr.id, at) },
      ], { at: { x: ev.clientX, y: ev.clientY } });
      return;
    }
    if (!tr || tr.kind !== 'mine') return;
    ev.preventDefault();
    const cid = clipEl.dataset.cid, at = secAt(ev.clientX);
    selectClip(cid);
    hooks.selectTrack(tr.id);
    openMenu(clipEl, [
      { label: 'Cortar aquí', sub: 'S corta en la línea', onClick: () => splitAt(at, cid) },
      ...(takesOf(tr, clipById(cid).clip).length > 1 ? [{ label: 'Escoger lo mejor…', sub: 'un pedazo de cada toma', onClick: () => openTakes(tr.id, cid, songParts()) }] : []),
      ...[['Entrar', 'fadeIn'], ['Salir', 'fadeOut']].map(([w, f]) => {
        const c = clipById(cid).clip, on = c[f] > 0.006, v = on ? 0 : Math.min(1, c.length / 3);
        return { label: on ? `Quitar «${w.toLowerCase()} poco a poco»` : `${w} poco a poco`, sub: on ? `${c[f].toFixed(1)} s` : '1 s; ajusta con el punto', onClick: () => setFades(c, f === 'fadeIn' ? v : c.fadeIn || 0, f === 'fadeOut' ? v : c.fadeOut || 0) };
      }),
      { label: 'Que protagonice…', sub: 'lo demás se baja mientras suena', onClick: () => openSpotlight(cid) },
      { label: 'Limpiar voz…', onClick: () => openCleaner(cid) },
      { label: 'Afinar voz…', onClick: () => openPitchFix(cid) },
      { label: 'Doblar a los lados', sub: 'más cuerpo', onClick: () => doubleTrack(tr) },
      ...(store.state.tracks.some((t) => canHost(t) && t !== tr) ? [{ label: 'Pasar a otra pista…', sub: 'o arrástrala', onClick: () => openMenu(clipEl, [{ head: 'PASAR A…' },
        ...store.state.tracks.filter((t) => canHost(t) && t.id !== tr.id).map((t) => ({ label: t.name, onClick: () => sendToTrack(cid, t.id) }))], { at: { x: ev.clientX, y: ev.clientY } }) }] : []),
      { sep: true },
      { label: 'Borrar esta toma', sub: 'Supr', danger: true, onClick: deleteSelected },
    ], { at: { x: ev.clientX, y: ev.clientY } });
    return;
  }
  const th = ev.target.closest('.th');
  if (!th) return;
  ev.preventDefault();
  const id = th.closest('.trk').dataset.tid;
  const t = trackById(id);
  if (!t) return;
  hooks.selectTrack(id);
  const at = { x: ev.clientX, y: ev.clientY };
  openMenu(th, [
    { label: 'Renombrar', onClick: () => startRename(id) },
    ...(t.kind === 'mine' && !t.drums ? [{ label: 'Doblar a los lados', sub: 'más cuerpo', onClick: () => doubleTrack(t) }] : []),
    { sep: true },
    { label: 'Eliminar pista…', danger: true, onClick: () => askRemoveTrack(th, t, { at }) },
  ], { at });
});

export function startRename(id) {
  const trk = rin.querySelector(`.trk[data-tid="${CSS.escape(id)}"]`);
  const b = trk && trk.querySelector('.tname');
  const t = trackById(id);
  if (!b || !t) return;
  const inp = document.createElement('input');
  inp.value = t.name;
  inp.maxLength = 40;
  inp.spellcheck = false;
  b.replaceWith(inp);
  store.editing = true;
  inp.focus();
  inp.select();
  let done = false;
  const finish = (commit) => {
    if (done) return;
    done = true;
    store.editing = false;
    const v = inp.value.trim();
    const nb = document.createElement('b');
    nb.className = 'tname';
    if (commit && v && v !== t.name) setTrackProp(id, 'name', v);
    nb.textContent = trackById(id)?.name ?? v;
    inp.replaceWith(nb);
    hooks.flushPending();
  };
  inp.addEventListener('keydown', (e) => {
    e.stopPropagation();
    if (e.key === 'Enter') finish(true);
    else if (e.key === 'Escape') finish(false);
  });
  inp.addEventListener('blur', () => finish(true));
}

function chooseTake(anchor, t, cid) {
  const c = t.clips.find((x) => x.id === cid);
  if (!c) return;
  if (menuIsFor(anchor)) { closeMenu(); return; }
  const all = t.clips.slice().sort((a, b) => a.start - b.start), takes = takesOf(t, c);
  const cut = takes.some((x) => inPieces(t, x));   // ya hay pedazos elegidos: se cambia solo este
  openMenu(anchor, [
    { head: 'QUÉ TOMA SUENA AQUÍ' },
    ...takes.map((x) => ({
      label: x.name || 'Toma ' + (all.indexOf(x) + 1), sub: cut ? '' : fmtTime(x.start), checked: !x.muted,
      onClick: () => (cut ? call('chooseTake', x.id, c.start, c.start + c.length) : call('selectTake', x.id)).then((st) => { if (st.error) toast(st.error, 'error'); else hooks.applyState(st); }),
    })),
    { sep: true },
    { label: 'Escoger lo mejor…', sub: 'un pedazo de cada una', onClick: () => openTakes(t.id, cid, songParts()) },
  ]);
}

// botón + de PISTAS
function importOriginals() {
  call('importOriginals').then(hooks.applyState).catch(() => toast('No se pudieron importar las pistas', 'error'));
}
function addTrack() {
  const before = new Set(store.state.tracks.map((t) => t.id));
  call('addTrack', 'Pista nueva').then((st) => {
    const nt = st && st.tracks && st.tracks.find((t) => !before.has(t.id));
    if (nt) store.selTrack = nt.id;
    hooks.applyState(st);
    if (nt) {
      rin.querySelector(`.trk[data-tid="${CSS.escape(nt.id)}"]`)?.scrollIntoView({ block: 'nearest' });
      startRename(nt.id);
    }
  });
}
function addDrums() {
  const before = new Set(store.state.tracks.map((t) => t.id));
  call('addDrumTrack').then((st) => {
    const nt = st && st.tracks && st.tracks.find((t) => !before.has(t.id));
    if (nt) store.selTrack = nt.id;
    hooks.applyState(st);
    if (nt) {
      rin.querySelector(`.trk[data-tid="${CSS.escape(nt.id)}"]`)?.scrollIntoView({ block: 'nearest' });
      openDrummer(nt.id, { fresh: true });
    }
  });
}
// botón "Baterista" de la barra de arriba: abre el de la canción o crea uno
export function openOrAddDrums() {
  const t = store.state?.tracks.find((x) => x.drums);
  if (t) openDrummer(t.id, { atSec: store.tick.position }); else if (store.state) addDrums();
}
btnPlus.addEventListener('click', () => {
  if (menuIsFor(btnPlus)) { closeMenu(); return; }
  openMenu(btnPlus, [
    { label: 'Nueva pista para grabar', onClick: addTrack },
    { label: 'Batería virtual', sub: 'un baterista que tú diriges', onClick: addDrums },
    { label: 'Importar pistas originales', sub: 'stems', onClick: importOriginals },
  ]);
});

// sub-textos cuando cambia el armado o la entrada
// avance de la carga del kit de batería (llega con cada tick)
let lastKit;
export function updateKit() {
  const k = store.tick.kit;
  if (k === lastKit) return;
  lastKit = k;
  for (const el of rin.querySelectorAll('.trk.dr')) {
    const t = trackById(el.dataset.tid), sub = el.querySelector('.sub');
    if (t && sub) sub.textContent = subText(t);
  }
}

export function refreshSubs() {
  for (const el of rin.querySelectorAll('.trk.mine')) {
    const t = trackById(el.dataset.tid);
    if (!t) continue;
    const arm = el.querySelector('.arm');
    if (arm) { arm.classList.toggle('on', !!t.armed); arm.title = t.armed ? 'Pista armada: R graba aquí' : 'Armar para grabar'; }
    const todo = el.querySelector('.todo');
    if (todo) todo.textContent = todoText(t);
  }
}
