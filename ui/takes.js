// Escoger lo mejor: las tomas encimadas, una por renglón. Lo que arrastras en una toma suena de ahí, y las demás callan.
import { call } from './bridge.js';
import { store, hooks, trackById } from './store.js';
import { esc, clamp, fmtTime, startDrag, toast } from './kit.js';
import { ic } from './icons.js';

export const takeOf = (c) => c.take || c.name;   // los pedazos de una toma traen el mismo
export const inPieces = (t, c) => t.clips.some((o) => o !== c && takeOf(o) === takeOf(c));
const endOf = (c) => c.start + c.length;

const RATE = 50;            // puntos de onda por segundo
const MIN = 3;              // segundos a la vista, lo más cerca
let S = null;               // el cuadro abierto

export function openTakes(trackId, clipId, parts = []) {
  const t = trackById(trackId), c = t && t.clips.find((x) => x.id === clipId);
  if (!c || S) return;
  // el pedazo de canción que abarcan las tomas encimadas con esta
  let a = c.start, b = endOf(c);
  for (let n = -1; n !== b - a;) {
    n = b - a;
    for (const o of t.clips) if (o.start < b - 0.05 && endOf(o) > a + 0.05) { a = Math.min(a, o.start); b = Math.max(b, endOf(o)); }
  }
  const dlg = document.createElement('div');
  dlg.className = 'clipdlg';
  dlg.innerHTML = `<div class="clipbox tkbox">
    <h4>Escoger lo mejor · ${esc(t.name)}</h4>
    <p class="msub">Arrastra sobre la toma que te guste y ahí suena ella. ${parts.length ? 'Con un clic se elige toda esa parte de la canción.' : 'Con un clic se elige todo el tramo, de unión a unión.'}</p>
    <div class="tkhead"><span></span><div class="tkrule${parts.length ? ' parts' : ''}" title="Pícale para oír desde ahí"></div></div>
    <div class="tkrows"></div>
    <div class="tkfoot"><button type="button" class="btn" data-k="play"></button><span class="tkhint">Espacio: oír o detener · Ctrl+Z: deshacer</span>
      <div class="zc"><button type="button" data-k="out" title="Alejar">−</button><button type="button" data-k="all">Ver todo</button><button type="button" data-k="in" title="Acercar (Ctrl + rueda del mouse)">+</button></div>
      <button type="button" class="btn pri" data-k="ok">Listo</button></div></div>`;
  document.body.appendChild(dlg);
  S = { dlg, tid: trackId, W: { a, b }, V: { a, b }, parts, rows: [], waves: new Map(), state: null, hover: null, drag: false,
    rule: dlg.querySelector('.tkrule'), list: dlg.querySelector('.tkrows'), playing: null };
  dlg.addEventListener('click', onClick);
  dlg.addEventListener('pointerdown', onDown);
  dlg.addEventListener('pointermove', onMove);
  dlg.addEventListener('pointerleave', () => hint(null));
  dlg.addEventListener('wheel', onWheel, { passive: false });
  addEventListener('keydown', onKey, true);
  addEventListener('resize', draw);
  loop();
}

function close() {
  S.dlg.remove();
  removeEventListener('keydown', onKey, true);
  removeEventListener('resize', draw);
  S = null;
}

// con el cuadro abierto solo sirven las teclas del transporte y deshacer
function onKey(e) {
  if (e.key === 'Escape') { e.stopPropagation(); close(); return; }
  if (e.ctrlKey ? /^[zy]$/i.test(e.key) : /^( |Enter|Home|l)$/i.test(e.key)) return;
  e.stopPropagation();
}

function loop() {
  if (!S) return;
  requestAnimationFrame(loop);
  if (store.state !== S.state) { S.state = store.state; render(); }
  if (!S) return;
  if (store.tick.playing !== S.playing) {
    S.playing = store.tick.playing;
    S.dlg.querySelector('[data-k=play]').innerHTML = S.playing ? ic('stop') + 'Detener' : ic('play') + 'Oír';
  }
  const p = pos(store.tick.position || 0), key = p.toFixed(3);
  if (key === S.ph) return;
  S.ph = key;
  for (const i of S.dlg.querySelectorAll('.tkph')) { i.hidden = p < 0 || p > 100; i.style.left = p + '%'; }
}

const pos = (s) => ((s - S.V.a) / (S.V.b - S.V.a)) * 100;
const width = () => S.rule.clientWidth || 1;
const secAt = (x) => S.V.a + ((x - S.rule.getBoundingClientRect().left) / width()) * (S.V.b - S.V.a);
const sounding = (at) => S.rows.find((r) => r.clips.some((c) => !c.muted && at >= c.start && at < endOf(c)));
const joins = () => S.rows.flatMap((r) => r.clips.filter((c) => !c.muted).flatMap((c) => [c.start, endOf(c)]));

// ── renglones: uno por toma. Un pedazo que se movió encima de su propia toma va en otro ──
function render() {
  const t = trackById(S.tid), rows = [];
  for (const c of t ? t.clips.slice().sort((x, y) => x.start - y.start || x.length - y.length) : []) {
    if (c.start >= S.W.b - 0.05 || endOf(c) <= S.W.a + 0.05) continue;
    const r = rows.find((x) => x.key === takeOf(c) && x.b <= c.start + 0.02);
    if (r) { r.clips.push(c); r.b = endOf(c); } else rows.push({ key: takeOf(c), name: c.name, clips: [c], a: c.start, b: endOf(c) });
  }
  if (!rows.length) { close(); return; }
  const num = new Intl.Collator('es', { numeric: true });
  rows.sort((x, y) => num.compare(x.name, y.name));
  S.rows = rows;
  S.list.innerHTML = rows.map((r, i) => {
    const on = r.clips.filter((c) => !c.muted), all = on.length === r.clips.length;
    return `<div class="tkrow${on.length ? ' on' : ''}" data-i="${i}"><button type="button" class="tkname" data-k="whole" title="Que suene toda «${esc(r.name)}»">` +
      `<b>${esc(short(r.name, t.name))}</b><small>${all ? 'suena toda' : on.length ? `suena en ${on.length} ${on.length > 1 ? 'pedazos' : 'pedazo'}` : 'callada'}</small></button>` +
      '<div class="tklane"><canvas></canvas><i class="tkpick" hidden><b></b></i><i class="tkph" hidden></i></div></div>';
  }).join('');
  S.ph = null;
  for (const r of rows) loadWave(r);
  draw();
}
export const short = (name, track) => (name.startsWith(track + ' - ') ? name.slice(track.length + 3) : name);

// La onda se pide una vez por toma: escoger pedazos no la cambia.
function loadWave(r) {
  for (const c of r.clips) {
    const key = `${takeOf(c)}|${(c.start - (c.offset || 0)).toFixed(3)}`;
    let w = S.waves.get(key);
    if (!w) S.waves.set(key, (w = { v: new Float32Array(Math.ceil((S.W.b - S.W.a) * RATE) + 1), got: [] }));
    c.wave = w;
    if (w.got.some((g) => g.a < c.start + 0.03 && g.b > endOf(c) - 0.03)) continue;
    w.got.push({ a: c.start, b: endOf(c) });
    for (let f = 0; f < c.length; f += 100) {
      const len = Math.min(100, c.length - f), n = Math.max(8, Math.round(len * RATE)), W = S.W, at = Math.round((c.start + f - W.a) * RATE);
      call('getPeaks', c.id, n, f, len).then((d) => {
        if (!S || S.W !== W || !Array.isArray(d)) return;
        d.forEach((v, i) => { const k = at + Math.floor((i * len * RATE) / n); if (k >= 0 && k < w.v.length) w.v[k] = Math.max(w.v[k], v); });
        draw();
      });
    }
  }
}

function draw() {
  if (!S) return;
  const w = width(), span = S.V.b - S.V.a, k = w / span, dpr = window.devicePixelRatio || 1;
  let top = 0.05;
  for (const x of S.waves.values()) for (const v of x.v) if (v > top) top = v;
  S.list.querySelectorAll('canvas').forEach((cv, i) => {
    const h = cv.clientHeight, x = cv.getContext('2d', { willReadFrequently: true });
    cv.width = Math.round(w * dpr); cv.height = Math.round(h * dpr);
    x.setTransform(dpr, 0, 0, dpr, 0, 0);
    for (const c of S.rows[i].clips) {
      const l = (c.start - S.V.a) * k, r = (endOf(c) - S.V.a) * k;
      if (r < 0 || l > w) continue;
      x.fillStyle = c.muted ? '#241a14' : '#BB7935';
      x.fillRect(l, 0, r - l, h);
      x.fillStyle = c.muted ? '#6d5c4b' : '#2b0f08';
      const off = Math.floor((S.V.a * k) / 4) * 4 - S.V.a * k;   // las barras no brincan al recorrer la vista
      for (let px = off; px < Math.min(w, r); px += 4) {
        if (px + 3 < l) continue;
        const i0 = Math.floor((S.V.a + px / k - S.W.a) * RATE), i1 = Math.max(i0 + 1, Math.floor((S.V.a + (px + 4) / k - S.W.a) * RATE));
        let v = 0;
        for (let q = Math.max(0, i0); q < i1 && q < c.wave.v.length; q++) if (c.wave.v[q] > v) v = c.wave.v[q];
        const a = Math.max(l, px), b = Math.min(r, px + 3), bh = Math.max(0.6, (v / top) * (h / 2 - 4));
        if (b > a) x.fillRect(a, h / 2 - bh, b - a, bh * 2);
      }
      if (!c.muted) { x.fillStyle = '#ecd8b8'; x.fillRect(l, 0, 1.5, h); x.fillRect(r - 1.5, 0, 1.5, h); }
    }
  });
  const step = [0.5, 1, 2, 5, 10, 15, 30, 60, 120].find((s) => s * k >= 60) || 300;
  let html = '';
  for (let s = Math.ceil(S.V.a / step) * step; s < S.V.b; s += step) html += `<span class="tick" style="left:${pos(s)}%">${step < 1 ? fine(s) : fmtTime(s)}</span>`;
  for (const p of S.parts) {
    const l = Math.max(0, pos(p.a)), r = Math.min(100, pos(p.b));
    if (r > l) html += `<span class="part" style="left:${l}%;width:calc(${r - l}% - 2px)">${esc(p.name)}</span>`;
  }
  S.rule.innerHTML = html + '<i class="tkph" hidden></i>';
  S.ph = null;
}
const fine = (s) => fmtTime(Math.round(s * 10) / 10) + '.' + (Math.round(s * 10) % 10);

// ── qué se elige con un clic: la parte de la canción (verso, coro…), o de unión a unión si no hay partes ──
function stretch(row, at) {
  const p = S.parts.find((x) => at >= x.a && at < x.b);
  if (p) return { a: border(row, p.a), b: border(row, p.b), name: p.name };
  const c = sounding(at)?.clips.find((x) => !x.muted && at >= x.start && at < endOf(x));
  if (c) return { a: c.start, b: endOf(c) };
  const edges = joins();   // aquí no suena nada: todo el hueco
  return { a: Math.max(row.a, ...edges.filter((e) => e <= at)), b: Math.min(row.b, ...edges.filter((e) => e > at)) };
}
// La voz casi nunca entra justo en el compás: se corta en una unión que ya esté cerca, o donde haya más silencio.
function border(row, at) {
  const near = joins().sort((x, y) => Math.abs(x - at) - Math.abs(y - at))[0];
  if (near !== undefined && Math.abs(near - at) < 0.6) return near;
  const waves = [row, sounding(at)].filter(Boolean).map((r) => r.clips[0].wave.v), mid = Math.round((at - S.W.a) * RATE);
  let best = at, low = Infinity;
  for (let d = -25; d <= 25; d++) {
    let v = Math.abs(d) * 0.0004;
    for (const w of waves) for (let q = -2; q <= 2; q++) v += w[mid + d + q] || 0;
    if (v < low - 1e-9) { low = v; best = S.W.a + (mid + d + 0.5) / RATE; }
  }
  return best;
}

function hint(row, a, b, text) {
  for (const el of S.list.querySelectorAll('.tkpick')) {
    const on = row && el.closest('.tkrow').dataset.i === String(S.rows.indexOf(row));
    el.hidden = !on;
    if (!on) continue;
    const l = Math.max(0, pos(Math.max(a, row.a))), r = Math.min(100, pos(Math.min(b, row.b)));
    el.style.left = l + '%';
    el.style.width = Math.max(0, r - l) + '%';
    el.firstElementChild.textContent = text;
    el.classList.toggle('flip', l > 85);
  }
}
const rowAt = (el) => { const e = el.closest?.('.tklane'); return e ? S.rows[e.closest('.tkrow').dataset.i] : null; };

function onMove(ev) {
  if (S.drag || ev.buttons) return;
  const row = rowAt(ev.target), at = secAt(ev.clientX);
  if (!row || at < row.a || at > row.b) { hint(null); return; }
  const s = stretch(row, at);
  hint(row, s.a, s.b, s.name || `${fine(Math.max(s.a, row.a))} a ${fine(Math.min(s.b, row.b))}`);
}

function onDown(ev) {
  const row = rowAt(ev.target);
  if (!row || ev.button !== 0) return;
  const x0 = secAt(ev.clientX), i = S.rows.indexOf(row), marks = [...joins(), ...S.parts.flatMap((p) => [p.a, p.b])];
  const snap = (s) => {
    const m = marks.slice().sort((p, q) => Math.abs(p - s) - Math.abs(q - s))[0];
    return clamp(m !== undefined && (Math.abs(m - s) * width()) / (S.V.b - S.V.a) < 6 ? m : s, row.a, row.b);
  };
  let sel = null;
  startDrag(ev, (dx, dy, e) => {
    if (!S) return;
    S.drag = true;
    const p = snap(x0), q = snap(secAt(e.clientX));
    sel = { a: Math.min(p, q), b: Math.max(p, q) };
    hint(row, sel.a, sel.b, `${fine(sel.a)} a ${fine(sel.b)}`);
  }, (moved, e) => {
    if (!S) return;
    S.drag = false;
    hint(null);
    if (e.type === 'pointercancel') return;
    if (!moved) sel = x0 >= row.a && x0 <= row.b ? stretch(row, x0) : null;
    if (sel && sel.b - sel.a >= 0.05) choose(S.rows[i] || row, sel.a, sel.b);
  }, ev.target.closest('.tklane'));
}

function choose(row, a, b) {
  const has = row.clips.filter((c) => c.start < b && endOf(c) > a);
  if (!has.length) return;
  const from = Math.max(a, has[0].start);
  if (has.length === 1 && !has[0].muted) { if (!store.tick.playing) hooks.seek(from); return; }   // ya suena ella
  call('chooseTake', has[0].id, a, b).then((st) => {
    if (st.error) { toast(st.error, 'error'); return; }
    hooks.applyState(st);
    if (!store.tick.playing) hooks.seek(from);   // Espacio lo toca desde ahí
  });
}

function onClick(ev) {
  if (ev.target === S.dlg) { if (!S.drag) close(); return; }
  const k = ev.target.closest('[data-k]')?.dataset.k;
  if (k === 'ok') close();
  else if (k === 'play') call('transport', 'toggle').then(hooks.applyTransport);
  else if (k === 'in') zoom(1.6);
  else if (k === 'out') zoom(1 / 1.6);
  else if (k === 'all') { S.V = { ...S.W }; draw(); }
  else if (k === 'whole') { const r = S.rows[ev.target.closest('.tkrow').dataset.i]; choose(r, r.a, r.b); }
  else if (ev.target.closest('.tkrule')) hooks.seek(clamp(secAt(ev.clientX), S.V.a, S.V.b));
}

// ── acercar y recorrer ──
function view(a, span) {
  const full = S.W.b - S.W.a;
  span = clamp(span, Math.min(MIN, full), full);
  a = clamp(a, S.W.a, S.W.b - span);
  S.V = { a, b: a + span };
  hint(null);
  draw();
}
function zoom(f, at) {
  const { a, b } = S.V, p = store.tick.position;
  at ??= p > a && p < b ? p : (a + b) / 2;
  const span = clamp((b - a) / f, Math.min(MIN, S.W.b - S.W.a), S.W.b - S.W.a);
  view(at - ((at - a) * span) / (b - a), span);
}
function onWheel(ev) {
  if (ev.ctrlKey) { ev.preventDefault(); ev.stopPropagation(); zoom(Math.exp(-Math.sign(ev.deltaY) * 0.25), secAt(ev.clientX)); return; }
  const d = ev.deltaX || (ev.shiftKey || S.list.scrollHeight <= S.list.clientHeight ? ev.deltaY : 0), span = S.V.b - S.V.a;
  if (d && span < S.W.b - S.W.a) { ev.preventDefault(); view(S.V.a + (d / width()) * span, span); }
}
