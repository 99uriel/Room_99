// Regla, pistas, clips con forma de onda, bucle y cabezal.

import { call } from './bridge.js';
import { store, hooks, trackById, clipById } from './store.js';
import { $, esc, clamp, fmtTime, fmtDb, dbToPos, panHtml, setPan, startDrag, openMenu, menuIsFor, closeMenu, toast } from './kit.js';
import { setTrackProp, bindWheel } from './controls.js';
import { openCleaner } from './cleaner.js';
import { openDrums } from './drums.js';
import { openDrummer } from './drummer.js';
import { openQueOir, queOirLabel, onSeparation } from './maqueta.js';
import { readPlan, STYLES, typeName } from './drumgen.js';
import { ic } from './icons.js';

const rows = $('#rows'), rin = $('#rin'), ruler = $('#ruler'), ticksEl = $('#ticks');
const pill = $('#loopPill'), lstrip = $('#lstrip'), partsEl = $('#parts'), rph = $('#rph'), btnPlus = $('#btnPlus');
let recEl = null;
let laneW = 1, sbw = -1, rowH = 0, ticksHtml = '', partsHtml = '', parts = [];
let trkEls = new Map();        // trackId -> { key, el }: pistas ya construidas; se reutilizan si no cambiaron
const peakCache = new Map();   // "clipId|largo|offset" -> { n, data, pending }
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

// ── partes de la canción (las que armó el Baterista) ──
function songParts() {
  const t = store.state.tracks.find((x) => x.drums && x.clips.length), plan = t && readPlan(t);
  if (!plan) return [];
  const m = store.state.metronome || { bpm: 120, beats: 4 }, bar = (60 / m.bpm) * m.beats;
  const verses = plan.sections.filter((s) => s.type === 'verso').length;
  let at = t.clips[0].start, v = 0;
  return plan.sections.map((s) => {
    const p = { a: at, b: (at += s.bars * bar), name: typeName(s.type) + (s.type === 'verso' && verses > 1 ? ' ' + ++v : '') };
    return p;
  });
}
function renderParts() {
  const L = lengthOf();
  parts = songParts();
  const html = parts.filter((p) => p.a < L).map((p) =>
    `<span class="part" style="left:${((p.a / L) * 100).toFixed(3)}%;width:calc(${(((Math.min(p.b, L) - p.a) / L) * 100).toFixed(3)}% - 2px)">${esc(p.name)}</span>`).join('');
  if (html !== partsHtml) partsEl.innerHTML = partsHtml = html;
}

// ── regla ──
export function renderRuler() {
  const L = lengthOf();
  const maxTicks = Math.max(2, Math.min(12, Math.floor(laneW / 80)));
  const steps = [5, 10, 15, 30, 60, 120, 300, 600];
  const step = steps.find((s) => L / s <= maxTicks) || 600;
  let html = '';
  for (let s = 0; s < L; s += step) {
    const p = (s / L) * 100;
    if (p > 97) break;
    html += `<span class="tick" style="left:${p.toFixed(3)}%">${fmtTime(s)}</span>`;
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

// tomas que comparten el mismo pedazo de la canción (igual que takesOverlap en el motor)
const overlaps = (a, b) => Math.min(a.start + a.length, b.start + b.length) - Math.max(a.start, b.start) > 0.05;
const takesOf = (t, c) => t.clips.filter((o) => overlaps(o, c)).sort((a, b) => a.start - b.start);
const shown = (t, c) => !c.muted || !t.clips.some((o) => o !== c && !o.muted && overlaps(o, c));

function clipHtml(c, t, L) {
  const o = t.kind !== 'mine' && !t.drums;
  const n = o || t.drums ? 1 : takesOf(t, c).length;
  const left = (clamp(c.start, 0, L) / L) * 100;
  const w = (clamp(c.length, 0, L) / L) * 100;
  const s = c.id === store.selClip;
  const q = t.maqueta ? queOirLabel(t) : '';
  const tag = t.drums ? `<button class="cn sub" data-act="drummer" title="Baterista: estilo, propuestas y partes">${esc(subText(t))}</button>`
    : q ? `<button class="cn" data-act="queoir" title="Qué instrumentos de la maqueta oír">Maqueta · ${q}</button>` : `<span class="cn">${esc(o ? subText(t) : c.name)}</span>`;
  return `<div class="clip${t.drums ? ' dr' : ''}${s ? ' s' : ''}" data-cid="${esc(c.id)}" title="${t.drums ? 'Doble clic para editar los golpes' : esc(c.name)}" ` +
    `style="left:${left.toFixed(4)}%;width:calc(${w.toFixed(4)}% - 3px)"><div class="tags">${tag}` +
    `${n > 1 ? `<button class="tk" data-act="takes" title="Elegir qué toma suena aquí">${n} tomas ▾</button>` : ''}</div></div>`;
}

function trackHtml(t, L) {
  const dr = !!t.drums;
  const mine = t.kind === 'mine' || dr;
  const sel = t.id === store.selTrack;
  const clips = t.clips.filter((c) => shown(t, c)).map((c) => clipHtml(c, t, L)).join('');
  const todo = mine && !t.clips.length ? `<div class="todo">${esc(todoText(t))}</div>` : '';
  const [icon, bg, ink, tag] = lookOf(t);
  return `<div class="trk ${dr ? 'mine dr' : mine ? 'mine' : 'o'}${t.maqueta ? ' maq' : ''}${sel ? ' sel' : ''}" data-tid="${esc(t.id)}" style="--b:${bg};--w:${ink};--lc:${tag}">
  <div class="th">
    ${mine && !dr ? `<button class="arm${t.armed ? ' on' : ''}" data-act="arm" title="${t.armed ? 'Pista armada: R graba aquí' : 'Armar para grabar'}"></button>` : '<span></span>'}
    <div class="info">
      <div class="nm">${ic(icon)}<b class="tname" title="${esc(t.name)} · doble clic para renombrar">${esc(t.name)}</b></div>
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
const ovEl = make('<div class="ov"><div class="loopr" hidden></div><div class="ph"></div></div>');
const ph = ovEl.querySelector('.ph'), loopr = ovEl.querySelector('.loopr');

// Con cada State solo se construyen las pistas cuyo contenido cambió; las demás se quedan
// en su lugar (sin volver a calcular su estilo ni su layout, y con sus formas de onda ya pintadas).
onSeparation(() => renderTracks());

export function renderTracks() {
  const st = store.state;
  const L = lengthOf();
  const want = st.tracks.some((t) => t.kind === 'original') ? [] : [emptyEl];
  const next = new Map();
  for (const t of st.tracks) {
    const html = trackHtml(t, L), key = html + t.pan;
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
  measure();
  renderRuler();
  renderParts();
  drawWaves();
  updateLoop(true);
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
const peakKey = (c) => `${c.id}|${c.length}|${c.offset || 0}`;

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
    const sig = `${w}x${h}@${window.devicePixelRatio || 1}|${track.drums.hits.length}|${clip.length}|${track.drums.hits.slice(0, 60).join()}` +
      (track.drums.plan || '').length + (plan ? plan.sections.map((s) => s.bars).join() : '');
    if (sig !== wv.sig) { wv.sig = sig; paintDrums(wv.cv, w, h, track.drums.hits, clip.length, plan); }
    return;
  }
  const key = peakKey(clip);
  const need = Math.max(4, Math.round(w / 4));
  let e = peakCache.get(key);
  if (!e || (!e.pending && e.n < need * 0.8)) {
    e = { n: need, data: e ? e.data : null, pending: true };
    peakCache.set(key, e);
    const entry = e;
    call('getPeaks', clip.id, need).then((data) => {
      entry.pending = false;
      if (Array.isArray(data)) { entry.data = data; entry.n = need; }
      drawWaves([clip.id]);
    }).catch(() => { entry.pending = false; });
  }
  const color = lookOf(track)[2];
  const dpr = window.devicePixelRatio || 1;
  const sig = `${w}x${h}@${dpr}${color}`;
  if (sig === wv.sig && e.data === wv.data) return;
  wv.sig = sig;
  wv.data = e.data;
  paint(wv.cv, w, h, dpr, e.data, color);
}

// golpes de la batería: platillos arriba, tarola en medio, bombo abajo
const ROW = { 49: 0, 57: 0, 51: 0.12, 53: 0.12, 42: 0.25, 46: 0.25, 44: 0.25, 48: 0.5, 45: 0.58, 43: 0.66, 38: 0.42, 37: 0.42, 36: 0.86 };
function paintDrums(cv, w, h, hits, len, plan) {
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
    for (const s of plan.sections) { if (b) x.fillRect(Math.round((b / total) * w), 0, 1, h); b += s.bars; }
  }
  for (let i = 0; i + 2 < hits.length; i += 3) {
    const t = hits[i], n = hits[i + 1], v = hits[i + 2];
    const r = ROW[n] ?? 0.5;
    x.globalAlpha = 0.3 + 0.7 * (v / 127);
    x.fillStyle = n === 36 || n === 38 ? '#59150E' : n === 49 || n === 57 ? '#a3601f' : '#8a7350';
    x.fillRect(Math.round((t / len) * w), r * ih, n === 36 ? 3 : 2, 7);
  }
}

function paint(cv, w, h, dpr, data, color) {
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
  const step = 4, bar = 3, bars = Math.floor(w / step), n = data.length;
  x.beginPath();
  for (let i = 0; i < bars; i++) {
    const i0 = Math.floor((i * n) / bars), i1 = Math.max(i0 + 1, Math.floor(((i + 1) * n) / bars));
    let v = 0;
    for (let k = i0; k < i1 && k < n; k++) if (data[k] > v) v = data[k];
    const bh = Math.max(0.6, clamp(v, 0, 1) * (h / 2));
    if (x.roundRect) x.roundRect(i * step, h / 2 - bh, bar, bh * 2, 1);
    else x.rect(i * step, h / 2 - bh, bar, bh * 2);
  }
  x.fill();
}

// ── cabezal, bucle y toma en curso (los llama cada cuadro; no reconstruyen nada) ──
let lastX = null;
export function updatePlayhead(pos, force) {
  const dpr = window.devicePixelRatio || 1;   // en píxeles enteros del dispositivo: la línea siempre nítida
  const x = Math.round(clamp((pos || 0) / lengthOf(), 0, 1) * laneW * dpr) / dpr;
  if (!force && x === lastX) return;
  lastX = x;
  const tr = `translateX(${x}px)`;
  rph.style.transform = tr;
  ph.style.transform = tr;
}

let lastLoop = '';
export function updateLoop(force) {
  const t = store.tick, d = store.loopDrag, L = lengthOf();
  const a = d ? d.a : +t.loopStart || 0, b = d ? d.b : +t.loopEnd || 0;
  const on = d ? true : !!t.looping;
  const valid = b - a >= 0.05;
  const key = `${a.toFixed(2)}|${b.toFixed(2)}|${on}|${laneW}`;
  if (!force && key === lastLoop) return;
  lastLoop = key;
  const l = (a / L) * 100, w = ((b - a) / L) * 100, px = ((b - a) / L) * laneW;
  if (valid) {
    pill.hidden = false;
    pill.style.left = l.toFixed(4) + '%';
    pill.style.width = `calc(${w.toFixed(4)}% - 2px)`;
    pill.classList.toggle('loop', on);
    const part = parts.find((p) => Math.abs(p.a - a) < 0.2 && Math.abs(p.b - b) < 0.2);
    const times = `${fmtTime(a)} – ${fmtTime(b)}`;
    pill.textContent = !on && parts.length ? '' : px > 170 ? `Bucle · ${part ? part.name : times}` : px > 54 ? 'Bucle' : '';
    pill.title = 'Bucle · ' + times;
    lstrip.textContent = '';
  } else {
    pill.hidden = true;
    lstrip.textContent = parts.length ? '' : 'Arrastra sobre la regla para marcar un bucle';
  }
  loopr.hidden = !(on && valid);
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
  const L = lengthOf(), a = store.recStart, b = Math.max(a, pos);
  const left = Math.round((a / L) * laneW), w = Math.round((b / L) * laneW) - left;
  const box = left + '|' + w;
  if (box === recBox) return;
  recBox = box;
  recEl.style.left = left + 'px';
  recEl.style.width = w + 'px';
}

// ── interacción ──
const secAt = (clientX) => {
  const r = ruler.getBoundingClientRect();
  return clamp((clientX - r.left) / r.width, 0, 1) * lengthOf();
};
const snap = (s) => Math.round(s * 10) / 10;

// regla: clic = ir ahí · arrastrar = marcar bucle
ruler.addEventListener('pointerdown', (ev) => {
  if (ev.button !== 0 || !store.state) return;
  const t0 = secAt(ev.clientX);
  startDrag(ev, (dx, dy, e) => {
    const t1 = secAt(e.clientX);
    store.loopDrag = { a: Math.min(t0, t1), b: Math.max(t0, t1) };
    updateLoop();
  }, (moved) => {
    const d = store.loopDrag;
    store.loopDrag = null;
    if (moved && d && d.b - d.a >= 0.5) {
      const a = snap(d.a), b = snap(d.b);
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

// Supr: una grabación tuya se borra al momento (Ctrl+Z la regresa); una pista importada o la batería pregunta antes.
export function deleteSelected() {
  const hit = clipById(store.selClip);
  // con una ventana abierta encima, la tecla no es para las pistas
  if (!hit || [...document.querySelectorAll('.clipdlg,.menu,#home')].some((e) => e.checkVisibility())) return;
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
    const cid = clipEl.dataset.cid;
    selectClip(cid);
    hooks.selectTrack(tr.id);
    openMenu(clipEl, [
      { label: 'Limpiar voz…', onClick: () => openCleaner(cid) },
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
  const all = t.clips.slice().sort((a, b) => a.start - b.start);
  openMenu(anchor, [
    { head: 'QUÉ TOMA SUENA AQUÍ' },
    ...takesOf(t, c).map((x) => ({
      label: x.name || 'Toma ' + (all.indexOf(x) + 1), sub: fmtTime(x.start), checked: !x.muted,
      onClick: () => call('selectTake', x.id).then(hooks.applyState),
    })),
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
