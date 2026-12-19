// Baterista Room 99: estilo, propuestas A/B/C y partes de la canción con su intensidad.
// Cada cambio vuelve a tocar la batería (menos los compases bloqueados) y se oye al momento.
import { call } from './bridge.js';
import { store, hooks, trackById } from './store.js';
import { esc, toast } from './kit.js';
import { STYLES, VARIANTS, TYPES, typeName, typeInt, defaultPlan, readPlan, totalBars, sectionStart, barHits, applyPlan } from './drumgen.js';
import { openDrums } from './drums.js';
import { sectionsFromSong } from './drumsong.js';
import { on } from './bridge.js';

let dlg = null, tid = null, plan = null, sel = 0, writing = null, again = false;
let song = null;   // { state: 'idle'|'busy'|'done'|'error', progress, msg }
on('drumProgress', (m) => {
  if (!dlg || !song || song.state !== 'busy') return;
  song.progress = m.progress;
  const el = dlg.querySelector('.bsong .bpg i');
  if (el) el.style.width = Math.round(m.progress * 100) + '%';
});

let sep = null;    // la IA separando la batería: { progress } (sigue aunque cierres el diálogo)
on('separateProgress', (m) => {
  if (!sep) return;
  sep.progress = m.progress;
  const el = dlg?.querySelector('.bsong .bpg i');
  if (el) el.style.width = Math.round(m.progress * 100) + '%';
});

const metro = () => store.state?.metronome || { bpm: 120, beats: 4 };
const barSec = () => (60 / metro().bpm) * metro().beats;
const clipStart = () => trackById(tid)?.clips[0]?.start || 0;
const hasOriginal = () => (store.state?.tracks || []).some((t) => t.kind === 'original' && t.clips.length);
// ya hay batería aparte: separada por la IA o importada como pista propia
const hasDrumStem = () => (store.state?.tracks || []).some((t) => t.kind === 'original' && t.clips.length &&
  (t.stem === 'drums' || /bater|drum|perc/i.test(t.name)));

export function openDrummer(trackId, { fresh = false, atSec = null } = {}) {
  if (dlg) return;
  const t = trackById(trackId);
  if (!t || !t.drums) return;
  tid = trackId;
  plan = readPlan(t);
  const clip = t.clips[0];
  if (!plan) { plan = defaultPlan(Math.max(1, Math.round((clip ? clip.length : 32) / barSec()))); fresh = true; }
  sel = 0;
  song = { state: 'idle' };
  if (atSec != null) {
    const bar = Math.floor((atSec - clipStart()) / barSec());
    let b = 0;
    plan.sections.forEach((s, i) => { if (bar >= b && bar < b + s.bars) sel = i; b += s.bars; });
  }
  dlg = document.createElement('div');
  dlg.className = 'clipdlg bdlg';
  dlg.addEventListener('pointerdown', (e) => { if (e.target === dlg) close(); });
  document.body.appendChild(dlg);
  document.addEventListener('keydown', onKey, true);
  render();
  if (fresh) { if (hasOriginal()) listenSong(); else write(); }
}

function close() {
  document.removeEventListener('keydown', onKey, true);
  dlg?.remove();
  dlg = null;
}

function onKey(e) {
  if (!dlg || store.editing) return;
  if (e.key === 'Escape') { e.preventDefault(); e.stopPropagation(); close(); }
}

// una escritura a la vez; si cambias algo mientras escribe, se escribe otra vez al terminar
async function write() {
  if (writing) { again = true; return writing; }
  writing = (async () => {
    do {
      again = false;
      try { await applyPlan(tid, plan); } catch (e) { toast('No se pudo escribir la batería', 'error'); }
    } while (again);
    writing = null;
    if (dlg) drawOverview();
  })();
  return writing;
}

const pct = (x) => Math.round(x * 100);

function songHtml() {
  if (!hasOriginal()) return `<div class="bsong"><span>Importa la canción original y el baterista sacará el tempo y las partes él solo.</span></div>`;
  if (sep) return `<div class="bsong"><span>La IA está separando la batería de la canción… tarda como la mitad de lo que dura.</span><div class="bpg"><i style="width:${Math.round((sep.progress || 0) * 100)}%"></i></div></div>`;
  if (song.state === 'busy') return `<div class="bsong"><span>Escuchando la canción…</span><div class="bpg"><i style="width:${Math.round((song.progress || 0) * 100)}%"></i></div></div>`;
  const msg = song.state === 'done' || song.state === 'error' ? `<span class="${song.state === 'error' ? 'err' : ''}">${esc(song.msg)}</span>` :
    plan.bpm ? `<span>Siguiendo la original: ${plan.bpm} BPM, empieza en ${plan.start.toFixed(1)} s.</span>` :
    '<span>Que el baterista escuche la original para sacar el tempo, dónde empieza y las partes.</span>';
  const ai = hasDrumStem() ? '' : `<button class="btn" data-a="sep" title="Saca la batería de la canción para seguirla mejor y poder copiarla">🤖 Separar la batería con IA</button>`;
  return `<div class="bsong">${msg}${ai}<button class="btn pri" data-a="song">🎧 ${plan.bpm ? 'Volver a escuchar' : 'Escuchar la original'}</button></div>`;
}

async function separate() {
  if (sep) return;
  sep = { progress: 0 };
  render();
  const r = await call('separateDrums').catch(() => ({ error: 'No pude separar la batería.' }));
  sep = null;
  if (!r || r.error) {
    toast(r?.error || 'No pude separar la batería.', 'error');
    if (dlg) { song = { state: 'error', msg: r?.error || 'No pude separar la batería.' }; render(); }
    return;
  }
  hooks.applyState(r);
  toast('Listo: la batería separada quedó en la pista «Batería (IA)», silenciada');
  if (dlg) { song = { state: 'idle' }; listenSong(); }
}

async function listenSong() {
  if (song.state === 'busy') return;
  const locked = plan.locks.length || plan.sections.some((s) => s.lock);
  song = { state: 'busy', progress: 0 };
  render();
  const [a, lyr] = await Promise.all([call('analyzeSong'), call('getLyrics').catch(() => ({ text: '' }))]);
  if (!dlg) return;
  if (!a || a.error || a.cancelled) { song = { state: 'error', msg: a?.error || 'No pude escuchar la canción.' }; render(); return; }
  const { sections, fromLyrics, lyricCount } = sectionsFromSong(a, lyr?.text || '');
  // el tempo de la canción manda: el metrónomo también lo sigue
  const st = await call('setMetronome', { bpm: a.bpm });
  hooks.applyState(st);
  plan.bpm = a.bpm;
  plan.start = Math.max(0, a.start);
  plan.sections = sections;
  plan.locks = [];
  const hits = a.hits || [];
  if (hits.length) {
    plan.orig = {};
    for (let i = 0; i + 4 < hits.length; i += 5) (plan.orig[hits[i]] ??= []).push([hits[i + 1], hits[i + 2], hits[i + 3], hits[i + 4]]);
    fillHats(plan.orig, metro().beats * 4);
  } else { delete plan.orig; if (plan.style === 'original') plan.style = 'indie'; }
  sel = 0;
  const where = fromLyrics ? `${sections.length} partes (con los nombres de tu letra)` : `${sections.length} partes por cómo sube y baja la música` + (lyricCount ? ' (la letra no cuadró con la música)' : '');
  song = { state: 'done', msg: `${a.bpm} BPM · empieza en ${plan.start.toFixed(1)} s · ${where}.${plan.orig ? ' Puedes copiar la batería original.' : ''}${locked ? ' Se quitaron los bloqueos.' : ''}` };
  render();
  write();
}

// el hi-hat que tapan la tarola o el crash: si suena antes y después, también suena ahí
function fillHats(orig, steps) {
  const hat = (bar, s) => {
    while (s < 0) { bar--; s += steps; }
    while (s >= steps) { bar++; s -= steps; }
    return (orig[bar] || []).find((h) => h[0] === s && (h[1] === 42 || h[1] === 46));
  };
  for (const [k, hs] of Object.entries(orig)) {
    const bar = +k;
    for (const [s, n] of hs.slice()) {
      if ((n !== 38 && n !== 49) || hat(bar, s)) continue;
      for (const gap of [1, 2]) {
        const a = hat(bar, s - gap), b = hat(bar, s + gap);
        if (a && b) { hs.push([s, 42, Math.round((a[2] + b[2]) / 2), 0]); break; }
      }
    }
  }
}

function miniHtml(v) {
  const steps = metro().beats * 4;
  const sec = plan.sections[sel];
  let h = '';
  for (let b = 0; b < Math.min(2, sec.bars); b++) {
    const hits = barHits(plan, sel, b, steps, v);
    for (let s = 0; s < steps; s++) {
      const at = hits.filter((x) => x[0] === s);
      const hgt = at.some((x) => x[1] === 38 || x[1] === 37) ? 14 : at.some((x) => x[1] === 36) ? 10 : at.some((x) => [48, 45, 43].includes(x[1])) ? 12 : at.length ? 5 : 2;
      h += `<i style="height:${hgt}px"></i>`;
    }
  }
  return h;
}

function render() {
  const t = trackById(tid);
  const m = metro();
  const total = totalBars(plan);
  const sec = plan.sections[sel];
  const start = sectionStart(plan, sel);
  const usedV = sec.variant || plan.variant;
  dlg.innerHTML = `<div class="clipbox bbox">
  <div class="bhd"><h4>Baterista Room 99</h4><span>${esc(t?.name || 'Batería')} · ${m.bpm} BPM · ${total} compases</span><button class="bx" data-a="close" title="Cerrar (Esc)">×</button></div>
  <div class="bmain">
    <div class="bleft">
      ${songHtml()}
      <div class="vlab">PARTES DE LA CANCIÓN · TOCA UNA PARA AJUSTARLA</div>
      <div class="bsecs">${plan.sections.map((s, i) => `<button class="bsec${i === sel ? ' sel' : ''}" data-sec="${i}" style="flex:${s.bars}">
        ${s.lock ? '<span class="lk">🔒</span>' : ''}<b>${esc(typeName(s.type))}</b><small>${s.bars} comp.</small><div class="int"><i style="width:${pct(s.intensity)}%"></i></div></button>`).join('')}
        <button class="bsec add" data-a="addsec" title="Agregar una parte al final">+</button></div>
      <canvas class="bov"></canvas>
      <div class="bpart">
        <div class="bph"><b>${esc(typeName(sec.type))}</b><small>compases ${start + 1} a ${start + sec.bars} · ${sec.variant ? 'propuesta ' + sec.variant : 'igual que toda la canción (' + plan.variant + ')'}</small></div>
        <div class="brow"><span>Qué parte es</span><div class="bchips">${TYPES.map(([id, n]) => `<button class="bchip${id === sec.type ? ' on' : ''}" data-type="${id}">${n}</button>`).join('')}</div></div>
        <div class="brow"><span>Compases</span><div class="bstep"><button class="btn" data-a="less">−</button><b>${sec.bars}</b><button class="btn" data-a="more">+</button></div></div>
        <div class="brow"><span>Intensidad<small>${sec.intensity < 0.05 ? 'en 0: sin batería en esta parte' : ''}</small></span><div><input type="range" class="brange" data-r="intensity" min="0" max="100" value="${pct(sec.intensity)}"><div class="bscale"><span>Suave</span><span>Explota</span></div></div></div>
        <div class="brow"><span>Relleno al final<small>${sel < plan.sections.length - 1 ? 'entrada a ' + esc(typeName(plan.sections[sel + 1].type).toLowerCase()) : 'la canción termina con un golpe'}</small></span><button class="btn" data-a="fill" ${sel < plan.sections.length - 1 ? '' : 'disabled'}>Otro relleno ↻</button></div>
        <div class="brow"><span>En esta parte usar</span><div class="bchips">${['', 'A', 'B', 'C'].map((v) => `<button class="bchip${(sec.variant || '') === v ? ' on' : ''}" data-pv="${v}">${v || 'Igual'}</button>`).join('')}</div></div>
        <div class="bbtns">
          <button class="btn" data-a="listen">▶ Escuchar esta parte</button>
          <button class="btn" data-a="lock">${sec.lock ? '🔓 Desbloquear' : '🔒 Bloquear parte'}</button>
          <button class="btn" data-a="hand">Editar a mano</button>
          <span class="sp"></span>
          <button class="btn dangerish" data-a="delsec" ${plan.sections.length > 1 ? '' : 'disabled'}>Quitar parte</button>
        </div>
      </div>
    </div>
    <div class="bright">
      <div class="vlab">ESTILO</div>
      <div class="bchips">${STYLES.map(([id, n]) => `<button class="bchip${id === plan.style ? ' on' : ''}" data-style="${id}">${n}</button>`).join('')}${plan.orig ? `<button class="bchip${plan.style === 'original' ? ' on' : ''}" data-style="original" title="Toca lo que toca el baterista de la canción">Copiar la original</button>` : ''}</div>
      ${plan.style === 'original' ? '<p class="bnote">Copiando la batería original golpe por golpe. Las propuestas, la intensidad y humanizar no aplican; puedes bloquear y editar compases.</p>' : ''}
      <div class="vlab" style="margin-top:16px">PROPUESTAS</div>
      ${Object.entries(VARIANTS).map(([v, [n, sub]]) => `<div class="bprop${v === plan.variant ? ' on' : ''}" data-v="${v}">
        <span class="l">${v}</span><div><b>${n}</b><small>${sub}</small><div class="mini">${miniHtml(v)}</div></div>
        <button class="play" data-a="pv" data-v="${v}" title="Usar y escuchar esta parte">▶</button></div>`).join('')}
      <div class="brow" style="margin-top:12px"><span>Humanizar<small>pequeñas imperfecciones de tiempo y fuerza</small></span><div><input type="range" class="brange" data-r="humanize" min="0" max="100" value="${pct(plan.humanize)}"><div class="bscale"><span>Máquina</span><span>Persona</span></div></div></div>
      <div class="brow"><span>Con qué toca</span><div class="dseg"><button data-a="sticks" class="${t?.drums?.brushes ? '' : 'on'}">Baquetas</button><button data-a="brushes" class="${t?.drums?.brushes ? 'on' : ''}">Escobillas</button></div></div>
      <div class="bbtns" style="margin-top:14px"><button class="btn w" data-a="regen" title="Otra versión con el mismo estilo; no toca lo bloqueado">Regenerar todo</button><span class="sp"></span><button class="btn pri" data-a="close">Listo</button></div>
    </div>
  </div></div>`;
  dlg.querySelector('.bbox').addEventListener('click', onClick);
  for (const r of dlg.querySelectorAll('.brange')) {
    r.style.setProperty('--v', r.value + '%');
    r.addEventListener('input', () => { r.style.setProperty('--v', r.value + '%'); onRange(r, false); });
    r.addEventListener('change', () => onRange(r, true));
  }
  drawOverview();
}

function onRange(r, commit) {
  const v = r.value / 100;
  if (r.dataset.r === 'intensity') {
    plan.sections[sel].intensity = v;
    const bar = dlg.querySelector(`.bsec[data-sec="${sel}"] .int i`);
    if (bar) bar.style.width = r.value + '%';
  } else plan.humanize = v;
  if (commit) { write(); refreshMinis(); }
}

function refreshMinis() {
  for (const el of dlg.querySelectorAll('.bprop')) el.querySelector('.mini').innerHTML = miniHtml(el.dataset.v);
}

async function listen() {
  const s = clipStart() + sectionStart(plan, sel) * barSec(), e = s + plan.sections[sel].bars * barSec();
  await writing;
  hooks.applyTransport(await call('transport', 'loop', true, s, e));
  hooks.seek(s);
  if (!store.tick.playing) hooks.applyTransport(await call('transport', 'play'));
}

async function onClick(e) {
  const el = e.target.closest('[data-a],[data-sec],[data-type],[data-pv],[data-style],[data-v]');
  if (!el) return;
  const d = el.dataset, sec = plan.sections[sel];
  let change = true;
  if (d.a === 'close') { close(); return; }
  if (d.sec != null) { sel = +d.sec; change = false; }
  else if (d.type) { sec.type = d.type; sec.intensity = typeInt(d.type); }
  else if (d.pv != null) sec.variant = d.pv || null;
  else if (d.style) plan.style = d.style;
  else if (d.a === 'pv') { plan.variant = d.v; render(); await write(); listen(); return; }
  else if (d.v && !d.a) plan.variant = d.v;
  else if (d.a === 'less') { if (sec.bars > 1) sec.bars--; else change = false; }
  else if (d.a === 'more') { if (totalBars(plan) < 2000) sec.bars++; }
  else if (d.a === 'fill') sec.fill = (sec.fill || 0) + 1;
  else if (d.a === 'lock') sec.lock = !sec.lock;
  else if (d.a === 'regen') plan.seed = (plan.seed || 1) + 1;
  else if (d.a === 'addsec') { plan.sections.push({ type: 'coro', bars: 8, intensity: typeInt('coro'), variant: null, fill: 0, lock: false }); sel = plan.sections.length - 1; }
  else if (d.a === 'delsec') { plan.sections.splice(sel, 1); sel = Math.min(sel, plan.sections.length - 1); }
  else if (d.a === 'listen') { listen(); return; }
  else if (d.a === 'hand') { const bar = sectionStart(plan, sel); close(); openDrums(tid, clipStart() + bar * barSec() + 0.001); return; }
  else if (d.a === 'song') { listenSong(); return; }
  else if (d.a === 'sep') { separate(); return; }
  else if (d.a === 'sticks' || d.a === 'brushes') { hooks.applyState(await call('setDrumBrushes', tid, d.a === 'brushes')); change = false; }
  else return;
  // al cambiar el largo, los bloqueos de compases sueltos más allá del final se van
  const tot = totalBars(plan);
  plan.locks = plan.locks.filter((b) => b < tot);
  render();
  if (change) write();
}

// toda la batería en 5 renglones, con las partes marcadas
function drawOverview() {
  const cv = dlg?.querySelector('.bov');
  const t = trackById(tid);
  if (!cv || !t) return;
  const w = cv.clientWidth, h = cv.clientHeight, dpr = window.devicePixelRatio || 1;
  cv.width = Math.round(w * dpr); cv.height = Math.round(h * dpr);
  const x = cv.getContext('2d');
  x.setTransform(dpr, 0, 0, dpr, 0, 0);
  const total = totalBars(plan), len = total * barSec(), padL = 74;
  const rows = [['PLATILLOS', [49, 57, 51, 53]], ['HI-HAT', [42, 46, 44]], ['TAROLA', [38, 37]], ['TOMS', [48, 45, 43]], ['BOMBO', [36]]];
  const rh = (h - 10) / rows.length, lw = w - padL - 6;
  x.font = '700 9px Rockwell, Georgia, serif';
  rows.forEach(([n], i) => {
    x.fillStyle = '#6b5a45'; x.fillText(n, 6, 8 + rh * i + rh / 2 + 3);
    x.fillStyle = '#1f1713'; x.fillRect(padL, 5 + rh * (i + 1), lw, 1);
  });
  let b = 0;
  plan.sections.forEach((s, i) => {
    const x0 = padL + (b / total) * lw, x1 = padL + ((b + s.bars) / total) * lw;
    if (i === sel) { x.fillStyle = 'rgba(187,121,53,.09)'; x.fillRect(x0, 0, x1 - x0, h); }
    if (s.lock) { x.fillStyle = 'rgba(106,117,104,.12)'; x.fillRect(x0, 0, x1 - x0, h); }
    x.fillStyle = '#3a2c22'; x.fillRect(Math.round(x0), 0, 1, h);
    b += s.bars;
  });
  const hits = t.drums.hits;
  for (let i = 0; i + 2 < hits.length; i += 3) {
    const tt = hits[i], n = hits[i + 1], v = hits[i + 2];
    const r = rows.findIndex(([, ns]) => ns.includes(n));
    if (r < 0 || tt > len) continue;
    x.globalAlpha = 0.3 + 0.7 * (v / 127);
    x.fillStyle = r === 0 ? '#ecd8b8' : '#BB7935';
    const cx = padL + (tt / len) * lw, cy = 5 + rh * r + rh / 2;
    x.fillRect(cx, cy - (r === 0 ? 3 : 2), r === 0 ? 3 : 2, r === 0 ? 6 : 4);
  }
  x.globalAlpha = 1;
}
