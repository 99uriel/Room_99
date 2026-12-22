// La maqueta: la canción con la que trabajas, fija arriba. La IA la separa en 7 partes
// (pistas originales que suenan a través de la maqueta) y aquí eliges cuáles oír.
import { call, on } from './bridge.js';
import { store, hooks } from './store.js';
import { esc, toast, dbToPos, fmtDb, panHtml, setPan } from './kit.js';
import { bindWheel } from './controls.js';
import { detectSong } from './song.js';

const PARTS = {
  voz: ['Voz', '#ecd8b8'], guitarra_ritmica: ['Guitarra rítmica', '#BB7935'], guitarra_lead: ['Guitarra lead', '#d9a066'],
  bajo: ['Bajo', '#8a9a86'], bateria: ['Batería', '#c0553f'], piano: ['Piano', '#b9a98f'], otros: ['Otros', '#6A7568'],
};

export const maqueta = () => (store.state?.tracks || []).find((t) => t.maqueta) || null;
export const stemsOf = (m = maqueta()) => m?.stems || [];

// ── la separación (una a la vez; sigue aunque se cierren los cuadros) ──
let sep = null;          // { progress }
const watchers = new Set();
export const separation = () => sep;
export const onSeparation = (fn) => { watchers.add(fn); return () => watchers.delete(fn); };
const notify = () => watchers.forEach((fn) => { try { fn(sep); } catch (e) { console.error(e); } });
on('separateProgress', (m) => { if (sep) { sep.progress = m.progress; notify(); } });

export async function separate() {
  if (sep) return null;
  sep = { progress: 0 };
  notify();
  const r = await call('separateSong').catch(() => ({ error: 'No pude separar la canción.' }));
  sep = null;
  if (!r || r.error) { toast(r?.error || 'No pude separar la canción.', 'error'); notify(); return r; }
  hooks.applyState(r);
  const ls = r.leadShare ?? 0.5;
  toast(ls < 0.08 || ls > 0.92
    ? 'Listo: la canción quedó separada. Las guitarras salieron juntas en una sola parte'
    : 'Listo: la canción quedó separada en 7 partes');
  notify();
  if (!store.state.song?.mine) detectSong('nueva');   // con la voz aparte se distinguen mejor la estrofa y el coro
  return r;
}

// ── qué se oye ──
const isOn = (s) => !s.mute;
async function setOn(wanted) {          // wanted: Set de nombres que suenan
  const stems = stemsOf();
  const changes = stems.filter((s) => isOn(s) !== wanted.has(s.stem));
  changes.forEach((s) => { s.mute = !wanted.has(s.stem); });
  draw();
  await Promise.all(changes.map((s) => call('setTrack', s.id, 'mute', s.mute).catch(() => null)));
  hooks.applyState(await call('getState'));
  draw();
}

// "Sin lo que grabo": lo que ya tienes en tus pistas
function mineParts() {
  const out = new Set();
  for (const t of store.state?.tracks || []) {
    if (t.drums) { out.add('bateria'); continue; }
    if (t.kind !== 'mine' || !t.clips.length) continue;
    const n = t.name.toLowerCase();
    if (/voz|vocal|cant|coro/.test(n)) out.add('voz');
    if (/guit/.test(n)) { out.add('guitarra_lead'); out.add('guitarra_ritmica'); }
    if (/bajo|bass/.test(n)) out.add('bajo');
    if (/piano|tecla|key/.test(n)) out.add('piano');
    if (/bater|drum/.test(n)) out.add('bateria');
  }
  return out;
}

function presets() {
  const all = stemsOf().map((s) => s.stem);
  const mine = mineParts();
  return [
    ['todo', 'Todo', 'Oír la canción completa', all],
    ['sinvoz', 'Sin voz', 'Karaoke: para cantar encima', all.filter((s) => s !== 'voz')],
    ['sinmio', 'Sin lo que grabo', mine.size ? 'Apaga ' + [...mine].map((s) => PARTS[s]?.[0]).join(', ') : 'Aún no grabas nada', all.filter((s) => !mine.has(s))],
    ['bat', 'Solo batería', 'Para seguir el ritmo', all.filter((s) => s === 'bateria')],
  ];
}

// ── el cuadro ──
let pop = null, anchor = null, before = null, stopWatch = null;

export function openQueOir(el) {
  if (pop) { closeQueOir(); if (anchor === el) return; }
  anchor = el;
  pop = document.createElement('div');
  pop.className = 'qpop';
  document.body.appendChild(pop);
  pop.addEventListener('click', onClick);
  setTimeout(() => document.addEventListener('pointerdown', onOutside, true));
  document.addEventListener('keydown', onKey, true);
  stopWatch = onSeparation(() => draw());
  draw();
}

export function closeQueOir() {
  pop?.remove();
  pop = null;
  stopWatch?.();
  document.removeEventListener('pointerdown', onOutside, true);
  document.removeEventListener('keydown', onKey, true);
}

function onOutside(e) { if (pop && !pop.contains(e.target) && !anchor?.contains(e.target)) closeQueOir(); }
function onKey(e) { if (e.key === 'Escape' && pop) { e.preventDefault(); e.stopPropagation(); closeQueOir(); } }

function place() {
  if (!anchor?.isConnected) anchor = document.querySelector('[data-act="queoir"]');   // la pista se volvió a dibujar
  const r = anchor?.isConnected ? anchor.getBoundingClientRect() : null;
  const top = r ? Math.max(8, Math.min(r.top - 40, innerHeight - pop.offsetHeight - 8)) : 120;
  pop.style.left = (r ? r.right + 18 : 270) + 'px';
  pop.style.top = top + 'px';
  pop.style.setProperty('--ay', (r ? r.top + r.height / 2 - top - 7 : 40) + 'px');
}

function draw() {
  if (!pop) return;
  const m = maqueta();
  const stems = stemsOf(m);
  let html = '<h3>¿Qué oír de la maqueta?</h3>';
  if (sep) {
    html += `<div class="sub">La IA está separando la canción en voz, guitarras, bajo, batería, piano y lo demás. Tarda más o menos lo que dura la canción.</div>
<div class="bpg"><i style="width:${Math.round((sep.progress || 0) * 100)}%"></i></div>`;
  } else if (!stems.length) {
    html += store.state?.separator
      ? `<div class="sub">La IA separa <b>${esc(m?.name || 'la canción')}</b> en 7 partes para que prendas o apagues cada una: cantar sin la voz original, oír solo la batería, quitar la guitarra que vas a grabar…</div>
<button class="btn pri qsep" data-q="sep">🤖 Separar la canción con IA</button><div class="qnote">Funciona sin internet. Tarda más o menos lo que dura la canción.</div>`
      : '<div class="sub">Para separar la canción hace falta la IA (Demucs) en la carpeta herramientas.</div>';
  } else {
    const on = new Set(stems.filter(isOn).map((s) => s.stem));
    const same = (list) => list.length === on.size && list.every((s) => on.has(s));
    html += `<div class="sub">Volumen y paneo de cada parte · doble clic los regresa · S = oír solo esa</div>
<div class="qpre">${presets().map(([id, n, tip, list]) => `<button class="${same(list) ? 'on' : ''}" data-q="pre" data-id="${id}" title="${esc(tip)}">${n}</button>`).join('')}</div>
${stems.map((s) => {
  const [n, c] = PARTS[s.stem] || [s.name, '#6A7568'];
  const only = on.size === 1 && on.has(s.stem);
  return `<div class="qrow${isOn(s) ? '' : ' off'}" data-tid="${esc(s.id)}"><span class="dot" style="background:${c}"></span><span class="n" data-q="tog" data-s="${esc(s.stem)}">${esc(n)}</span>` +
    `<div class="vol" title="Volumen · doble clic = 0 dB"><div style="width:${(dbToPos(s.volume) * 100).toFixed(2)}%"></div></div><span class="num vt">${fmtDb(s.volume)}</span>` +
    `<span class="pan3" title="Paneo · arrastra arriba o abajo · doble clic = centro">${panHtml()}</span>` +
    `<button class="qs${only ? ' on' : ''}" data-q="solo" data-s="${esc(s.stem)}" title="Oír solo esta parte">S</button><span class="sw${isOn(s) ? ' on' : ''}" data-q="tog" data-s="${esc(s.stem)}"></span></div>`;
}).join('')}
<div class="qfoot"><span class="qnote">La rítmica y la lead se reparten por su lugar en el estéreo: en algunas canciones salen juntas.</span><button class="qlink" data-q="undo" title="Quita las partes y vuelve a la canción tal cual">Volver a la canción completa</button></div>`;
  }
  pop.innerHTML = html;
  for (const s of stems) { const el = pop.querySelector(`[data-tid="${CSS.escape(s.id)}"] .pan3`); if (el) setPan(el, s.pan); }
  bindWheel(pop);
  place();
}

async function onClick(e) {
  const b = e.target.closest('[data-q]');
  if (!b) return;
  const q = b.dataset.q;
  const stems = stemsOf();
  const on = new Set(stems.filter(isOn).map((s) => s.stem));
  if (q === 'sep') { separate(); draw(); return; }
  if (q === 'undo') { closeQueOir(); hooks.applyState(await call('removeStems')); return; }
  if (q === 'pre') { before = null; const p = presets().find((x) => x[0] === b.dataset.id); if (p) setOn(new Set(p[3])); return; }
  if (q === 'solo') {
    e.stopPropagation();
    const s = b.dataset.s;
    if (on.size === 1 && on.has(s)) { setOn(before || new Set(stems.map((x) => x.stem))); before = null; }
    else { before = on; setOn(new Set([s])); }
    return;
  }
  if (q === 'tog') {
    const s = b.dataset.s;
    on.has(s) ? on.delete(s) : on.add(s);
    before = null;
    setOn(on);
  }
}

// la etiqueta del botón en la pista
export function queOirLabel(t) {
  const st = t.stems || [];
  if (sep) return 'separando ' + Math.round((sep.progress || 0) * 100) + ' %';
  if (!st.length) return store.state?.separator ? 'separar con IA ▾' : '';
  return `oyes ${st.filter(isOn).length} de ${st.length} ▾`;
}
