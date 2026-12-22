// Asistente de mezcla y máster: panel que se abre con el botón "Asistente".
// Contrato con el motor: docs/ASISTENTE.md (assistantAnalyze, assistantApply, assistantCancel,
// evento "assistantProgress"). Sin window.__JUCE__ usa respuestas simuladas propias (no las de mock.js).

import { call, on, isMock } from './bridge.js';
import { esc, toast, MINUS } from './kit.js';
import { store, hooks } from './store.js';
import { maqueta, stemsOf, separate, separation, onSeparation } from './maqueta.js';

const A = {
  open: false,
  busy: false,
  progress: 0,
  label: '',
  result: null,           // { analysis, report }
  applied: new Map(),     // id de sugerencia -> payload para deshacer (o null)
  working: new Set(),     // sugerencias aplicándose ahora
  hint: '',
  root: null,
  tab: 'match',           // 'match' = Que suene como la original · 'platform' = Para plataformas
  amount: new Map(),      // id de comparación -> "Qué tanto" (0..100)
};

onSeparation(() => { if (A.open && !A.busy) render(); });

const BANDS = [
  ['low', 'Graves', 'debajo de 150 Hz'],
  ['lowMid', 'Cuerpo', '150 a 500 Hz'],
  ['mid', 'Medios', '500 Hz a 2 kHz'],
  ['presence', 'Presencia', '2 a 5 kHz: donde se entienden las palabras'],
  ['air', 'Aire', 'arriba de 8 kHz'],
];

// ── números ──
const num = (x, d = 1) => {
  const r = Math.round(+x * 10 ** d) / 10 ** d;
  return (r < 0 ? MINUS : '') + Math.abs(r).toFixed(d);
};
const sgn = (x, d = 1) => (Math.round(+x * 10 ** d) > 0 ? '+' : '') + num(x, d);

// ── abrir y cerrar ──
export function toggleAssistant() {
  if (A.open) closeAssistant(); else openAssistant();
}

export function openAssistant() {
  build();
  A.open = true;
  A.root.classList.add('on');
  document.getElementById('btnAssist')?.classList.add('on');
  render();
}

export function closeAssistant() {
  if (!A.root) return;
  A.open = false;
  A.root.classList.remove('on');
  document.getElementById('btnAssist')?.classList.remove('on');
}

addEventListener('keydown', (e) => {
  if (e.key === 'Escape' && A.open && !document.querySelector('.menu')) closeAssistant();
});

on('assistantProgress', (m) => { if (A.busy && m) setProgress(m.progress, m.label); });

function build() {
  if (A.root) return;
  const el = document.createElement('aside');
  el.className = 'asis';
  el.setAttribute('aria-label', 'Asistente de mezcla y máster');
  el.innerHTML = `<div class="as-head">
  <div class="as-ttl"><small>MEZCLA Y MÁSTER${isMock ? ' · SIMULACIÓN' : ''}</small><b>Asistente</b></div>
  <button class="as-x" title="Cerrar (Esc)" aria-label="Cerrar">×</button>
</div>
<div class="as-body"></div>
<div class="as-foot"></div>`;
  document.body.appendChild(el);
  A.root = el;
  el.querySelector('.as-x').addEventListener('click', closeAssistant);
  el.addEventListener('click', onClick);
}

// ── dibujo ──
function render() {
  if (!A.root) return;
  const body = A.root.querySelector('.as-body');
  const foot = A.root.querySelector('.as-foot');
  const top = body.scrollTop;

  if (A.busy) {
    body.innerHTML = `<div class="as-intro"><p class="as-lead">Estoy escuchando tu canción pista por pista.</p>
<div class="as-prog"><i style="width:${(A.progress * 100).toFixed(1)}%"></i></div>
<p class="as-plabel"><span class="as-pl">${esc(A.label || 'Preparando…')}</span><b class="num as-pc">${Math.round(A.progress * 100)} %</b></p>
<p class="as-small">Mientras tanto no se puede reproducir ni grabar.</p></div>`;
    foot.innerHTML = '<button class="btn as-ghost" data-act="cancel">Cancelar</button>';
    return;
  }

  const tabs = `<div class="mx-mode" role="tablist">
<button role="tab" data-act="tab" data-tab="match" class="${A.tab === 'match' ? 'on' : ''}">Que suene como la original</button>
<button role="tab" data-act="tab" data-tab="platform" class="${A.tab === 'platform' ? 'on' : ''}">Para plataformas</button></div>`;
  const rep = A.result?.report;
  if (A.tab === 'match') { renderMatch(body, foot, tabs, rep); body.scrollTop = top; return; }
  if (!rep) {
    body.innerHTML = tabs + `<div class="as-intro">
<p class="as-lead">Escucho cada pista y la canción completa, y te digo qué cambiar para que tu cover suene mejor y listo para subir.</p>
<ul class="as-checks">
  <li><b>Volumen de tu voz</b> contra la música, comparado con la voz original.</li>
  <li><b>Tus guitarras y solos</b>: tono, sustain, eco, reverb y volumen.</li>
  <li><b>Claridad</b>: si los instrumentos tapan tu voz.</li>
  <li><b>Graves de más</b>, partes muy desparejas y grabaciones saturadas.</li>
  <li><b>Máster</b>: volumen de plataformas (−14 LUFS) y picos (−1 dBTP).</li>
</ul>
<p class="as-small">No cambio nada hasta que presiones <b>Aplicar</b>. Todo se puede deshacer.</p>
</div>`;
    foot.innerHTML = '<button class="btn pri as-big" data-act="analyze">Analizar mezcla</button>';
    return;
  }

  const order = { master: 0, mine: 1, original: 2 };
  const cards = (rep.cards || []).slice().sort((a, b) => (order[a.kind] ?? 3) - (order[b.kind] ?? 3));
  const pending = pendingSuggestions();
  let html = tabs;
  if (rep.summary?.length) {
    html += `<section class="as-sum"><small>EN RESUMEN</small><ul>${rep.summary.map((s) => `<li>${esc(s)}</li>`).join('')}</ul></section>`;
  }
  let section = '';
  for (const c of cards) {
    const sec = c.kind === 'master' ? '' : c.kind === 'mine' ? 'TUS PISTAS' : 'PISTAS ORIGINALES';
    if (sec && sec !== section) { section = sec; html += `<h4 class="as-sec">${sec}</h4>`; }
    html += cardHtml(c);
  }
  if (A.hint) html += `<p class="as-hint">${esc(A.hint)}</p>`;
  body.innerHTML = html;
  body.scrollTop = top;

  foot.innerHTML = (pending.length
    ? `<button class="btn pri" data-act="all">Aplicar todo <span class="num">(${pending.length})</span></button>`
    : '<span class="as-done">Todo aplicado</span>') +
    '<button class="btn as-ghost" data-act="analyze">Analizar de nuevo</button>';
}

function cardHtml(c) {
  const tag = c.kind === 'master' ? 'MÁSTER' : c.kind === 'mine' ? 'TUYA' : 'ORIGINAL';
  const st = { ok: 'Bien', warn: 'Mejorable', bad: 'Atención' }[c.status] || '';
  let h = `<article class="as-card k-${esc(c.kind)} st-${esc(c.status)}" data-card="${esc(c.id)}">
<header><b class="as-name">${esc(c.title)}</b>${c.kind === 'master' ? '' : `<span class="as-tag">${tag}</span>`}<span class="as-st" title="${st}"><i></i>${st}</span></header>
<p class="as-hl">${esc(c.headline || '')}</p>`;
  if (c.note) h += `<p class="as-note">${esc(c.note)}</p>`;
  if (c.loudness && isFinite(c.loudness.lufs) && c.loudness.lufs > -99) h += gaugeHtml(c.loudness);
  if (c.metrics?.length) {
    h += `<div class="as-mx">${c.metrics.map((m) => `<span><small>${esc(m.label)}</small><b class="num">${esc(m.value)}</b></span>`).join('')}</div>`;
  }
  if (c.bands && c.metrics?.length) h += bandsHtml(c.bands);
  if (c.suggestions?.length) {
    h += `<ul class="as-sugs">${c.suggestions.map((s) => sugHtml(c, s)).join('')}</ul>`;
  }
  return h + '</article>';
}

// Medidor de volumen del máster: de −24 a −6 LUFS, con la meta marcada.
function gaugeHtml(L) {
  const pos = (x) => Math.min(100, Math.max(0, ((x + 24) / 18) * 100)).toFixed(1);
  const near = Math.abs(L.lufs - L.target) <= 1;
  const peakOk = L.truePeak <= L.ceiling;
  return `<div class="as-gauge${near ? ' near' : ''}">
<div class="as-gtrack"><span class="as-gzone" style="left:${pos(L.target - 1)}%;width:${(pos(L.target + 1) - pos(L.target - 1)).toFixed(1)}%"></span>
<span class="as-gtgt" style="left:${pos(L.target)}%"></span><span class="as-gnow" style="left:${pos(L.lufs)}%"></span></div>
<div class="as-gscale num"><span>${MINUS}24</span><span style="left:${pos(L.target)}%">meta ${num(L.target, 0)}</span><span>${MINUS}6 LUFS</span></div>
<p class="as-gpk${peakOk ? '' : ' bad'}">Pico real <b class="num">${sgn(L.truePeak)} dBTP</b> · techo <b class="num">${num(L.ceiling, 0)}</b></p>
</div>`;
}

// Balance de frecuencias: cuánto pesa cada zona en el sonido de la pista (dB contra el total).
function bandsHtml(b) {
  const bars = BANDS.map(([k, label, hz]) => {
    const v = isFinite(b[k]) ? b[k] : -60;
    const hgt = Math.min(100, Math.max(4, ((v + 36) / 36) * 100)).toFixed(0);
    return `<span title="${esc(label)}: ${esc(hz)} · ${num(v)} dB"><i style="height:${hgt}%"></i><small>${label}</small></span>`;
  }).join('');
  return `<div class="as-bands">${bars}</div>`;
}

function sugHtml(c, s) {
  const id = esc(s.id);
  const done = A.applied.has(s.id);
  const busy = A.working.has(s.id);
  let btn = '';
  if (s.apply) {
    btn = done
      ? `<div class="as-did"><span>Aplicado</span>${A.applied.get(s.id) ? `<button class="as-undo" data-act="undo" data-sid="${id}">Deshacer</button>` : ''}</div>`
      : `<button class="as-ap" data-act="apply" data-sid="${id}"${busy ? ' disabled' : ''}>${busy ? 'Aplicando…' : 'Aplicar'}</button>`;
  } else {
    btn = '<span class="as-tip">Consejo</span>';
  }
  return `<li class="as-sug imp-${esc(s.impact)}${done ? ' done' : ''}">
<div class="as-st2"><b>${esc(s.title)}</b><p>${esc(s.text)}</p>${s.reason ? `<small>Por qué: ${esc(s.reason)}</small>` : ''}</div>${btn}</li>`;
}

function setProgress(p, label) {
  A.progress = Math.max(A.progress, Math.min(1, +p || 0));
  if (label) A.label = label;
  if (!A.root) return;
  const bar = A.root.querySelector('.as-prog i');
  if (!bar) return;
  bar.style.width = (A.progress * 100).toFixed(1) + '%';
  A.root.querySelector('.as-pl').textContent = A.label;
  A.root.querySelector('.as-pc').textContent = Math.round(A.progress * 100) + ' %';
}

// ── acciones ──
function findSuggestion(id) {
  for (const c of A.result?.report?.cards || []) for (const s of c.suggestions || []) if (s.id === id) return s;
  return null;
}

function pendingSuggestions() {
  const out = [];
  for (const c of A.result?.report?.cards || []) {
    for (const s of c.suggestions || []) if (s.apply && !A.applied.has(s.id)) out.push(s);
  }
  // el máster al final: su ganancia depende de cómo queden las pistas
  return out.sort((a, b) => (a.apply.op === 'masterChain') - (b.apply.op === 'masterChain'));
}

function onClick(e) {
  const b = e.target.closest('[data-act]');
  if (!b || b.disabled) return;
  const act = b.dataset.act;
  if (act === 'analyze') analyze();
  else if (act === 'cancel') cancel();
  else if (act === 'apply') applyOne(findSuggestion(b.dataset.sid));
  else if (act === 'undo') undo(b.dataset.sid);
  else if (act === 'all') applyAll();
  else if (act === 'tab') { A.tab = b.dataset.tab; render(); }
  else if (act === 'match') matchApply(b.dataset.mid);
  else if (act === 'matchUndo') undo(b.dataset.mid);
  else if (act === 'matchAll') matchAll();
  else if (act === 'separate') separate();
}

// ───────────────────── Que suene como la original ─────────────────────
const LABELS = ['Graves', 'Cuerpo', 'Medios', 'Presencia', 'Brillo', 'Aire'];
const BAND_WORDS = ['graves', 'cuerpo', 'medios', 'presencia', 'brillo', 'aire'];
const MINE_WORDS = { vocal: 'tu voz', guitar: 'tu guitarra', bass: 'tu bajo', drums: 'tu batería', keys: 'tu piano' };
const ORIG_WORDS = { vocal: 'la voz original', guitar: 'la guitarra original', bass: 'el bajo original', drums: 'la batería original', keys: 'el piano original' };
const clamp = (x, a, b) => Math.min(b, Math.max(a, x));
const amountOf = (m) => A.amount.get(m.id) ?? 70;

function renderMatch(body, foot, tabs, rep) {
  const mq = maqueta();
  const parts = stemsOf(mq);
  const sep = separation();
  const list = rep?.match || [];
  let html = tabs;

  if (!mq) {
    html += '<p class="as-lead">Primero importa la canción original: la Maqueta es con la que comparo tus pistas.</p>';
  } else if (!parts.length) {
    html += `<div class="mx-ref">Para comparar instrumento por instrumento necesito la canción separada en partes (voz, guitarras, bajo, batería, piano).</div>
<button class="btn pri as-big" data-act="separate"${sep ? ' disabled' : ''}>${sep ? `Separando… ${Math.round((sep.progress || 0) * 100)} %` : '🤖 Separar la canción con IA'}</button>
<p class="as-small">Tarda más o menos lo que dura la canción y funciona sin internet.</p>`;

  } else if (!rep) {
    html += `<div class="mx-ref">Comparo cada pista tuya con su parte de <b>${esc(mq.name)}</b>: tono, volumen, ambiente (cuánta reverb lleva) y qué tan abierta suena. Así tu cover queda con el mismo carácter de la canción.</div>
<p class="as-small">Nombra tus pistas como Voz, Guitarra (o Guitarra lead), Bajo, Piano o Batería para que sepa con qué parte compararlas. No cambio nada hasta que presiones <b>Igualar</b>.</p>`;
  } else if (!list.length) {
    html += `<div class="mx-ref">No encontré pistas tuyas que comparar con <b>${esc(mq.name)}</b>.</div>
<p class="as-small">Necesito una pista tuya con sonido y con nombre de instrumento (Voz, Guitarra, Bajo, Piano o Batería). Si la grabaste hace poco, analiza de nuevo.</p>`;
  } else {
    html += `<div class="mx-ref">Comparé tus pistas con <b>${esc(mq.name)}</b>, instrumento por instrumento: tono, volumen, ambiente (cuánta reverb lleva) y qué tan abierta suena. Así tu cover queda con el mismo carácter de la canción.</div>`;
    html += list.map(matchCard).join('');
    if (A.hint) html += `<p class="as-hint">${esc(A.hint)}</p>`;
  }
  body.innerHTML = html;
  body.querySelectorAll('input.mx-amt').forEach((r) => r.addEventListener('input', () => {
    A.amount.set(r.dataset.mid, +r.value);
    const card = r.closest('.mx-c');
    card.querySelector('.mx-pc').textContent = r.value + ' %';
    r.style.setProperty('--v', r.value + '%');
    const m = list.find((x) => x.id === r.dataset.mid);
    if (m) card.querySelector('.mx-what').textContent = matchText(m, +r.value / 100);
  }));

  const pending = list.filter((m) => m.changes > 0 && !A.applied.has(m.id));
  foot.innerHTML = !mq || !parts.length ? '' : !rep
    ? '<button class="btn pri as-big" data-act="analyze">Comparar con la original</button>'
    : (pending.length ? `<button class="btn pri" data-act="matchAll">Igualar todo <span class="num">(${pending.length})</span></button>`
      : `<span class="as-done">${list.length ? 'Todo igualado' : ''}</span>`) +
      '<button class="btn as-ghost" data-act="analyze">Analizar de nuevo</button>';
}

function curveSvg(m) {
  const W = 390, H = 74;
  const o = m.curves.original, y0 = m.curves.mine;
  const valid = o.map((v, i) => v > -40 || y0[i] > -40);
  const pts = o.filter((v, i) => valid[i]);
  const centre = pts.length ? pts.reduce((a, b) => a + b, 0) / pts.length : 0;
  const all = o.concat(y0).filter((v, i) => valid[i % 6]).map((v) => Math.abs(v - centre));
  const span = Math.max(8, ...all) * 1.15;
  const x = (i) => 8 + i * (W - 16) / 5;
  const y = (v) => H / 2 - clamp((v - centre) / span, -1, 1) * (H / 2 - 4);
  const path = (a) => a.map((v, i) => (i ? 'L' : 'M') + x(i).toFixed(1) + ',' + y(v).toFixed(1)).join(' ');
  return `<svg viewBox="0 0 ${W} ${H + 14}" width="100%" aria-hidden="true"><line x1="0" x2="${W}" y1="${H / 2}" y2="${H / 2}" stroke="#3a2c22"/>
<path d="${path(o)}" fill="none" stroke="#8fa38a" stroke-width="2.5" stroke-dasharray="5 4"/><path d="${path(y0)}" fill="none" stroke="#BB7935" stroke-width="3"/>
${LABELS.map((l, i) => `<text x="${x(i)}" y="${H + 11}" fill="#ecd8b8" opacity=".55" font-size="9.5" text-anchor="${i === 0 ? 'start' : i === 5 ? 'end' : 'middle'}">${l}</text>`).join('')}</svg>`;
}

function matchCard(m) {
  const id = esc(m.id);
  const done = A.applied.has(m.id);
  const busy = A.working.has(m.id);
  const amt = amountOf(m);
  const st = m.changes ? (m.changes === 1 ? '1 cambio' : `${m.changes} cambios`) : 'Ya se parece';
  let act;
  if (!m.changes) act = '<p class="mx-what">Nada que cambiar: ya suena como la original.</p>';
  else if (done) act = `<div class="mx-do"><span class="as-done">Igualado a ${A.applied.get(m.id)?.amount ?? amt} %</span><button class="as-undo" data-act="matchUndo" data-mid="${id}">Deshacer</button></div>`;
  else {
    act = `<div class="mx-do"><button class="mx-bt" data-act="match" data-mid="${id}"${busy ? ' disabled' : ''}>${busy ? 'Igualando…' : 'Igualar a la original'}</button>
<label class="mx-amt-l">Qué tanto: <b class="num mx-pc">${amt} %</b><input type="range" class="mx-amt" min="10" max="100" step="5" value="${amt}" data-mid="${id}" style="--v:${amt}%" aria-label="Qué tanto igualar"></label></div>
<p class="mx-what">${esc(matchText(m, amt / 100))}</p>`;
  }
  return `<article class="mx-c${done ? ' done' : ''}" data-card="${id}">
<h4>${esc(m.title)} <small>vs ${esc(m.versus)}</small><span class="st${m.changes ? '' : ' ok'}">${st}</span></h4>
<div class="mx-curve">${curveSvg(m)}<div class="mx-lg"><span><i style="background:#BB7935"></i>Tu toma</span><span><i style="background:#8fa38a"></i>La original (separada con IA)</span></div></div>
<div class="mx-m">${m.metrics.map((x) => `<div>${esc(x.label)}<b class="${x.ok ? '' : 'w'}">${esc(x.value)}${x.ok && x.value !== '—' ? ' ✓' : ''}</b></div>`).join('')}</div>
${act}</article>`;
}

// Qué haría con "Qué tanto" = k (0..1), en palabras.
function matchText(m, k) {
  const p = m.plan || {};
  const out = [];
  if (p.eq) {
    const more = [], less = [];
    m.diff.forEach((d, i) => { if (Math.abs(d * k) >= 1.5) (d > 0 ? more : less).push(BAND_WORDS[i]); });
    const w = [less.length ? 'menos ' + less.join(' y ') : '', more.length ? 'más ' + more.join(' y ') : ''].filter(Boolean).join(', ');
    out.push(`pongo un EQ que copia el tono de ${ORIG_WORDS[m.role] || 'la original'}${w ? ` (${w})` : ''}`);
  }
  if (p.volume) {
    const d = p.volume.delta * k;
    out.push(`${d > 0 ? 'subo' : 'bajo'} ${MINE_WORDS[m.role] || 'tu pista'} ${num(Math.abs(d))} dB`);
  }
  if (p.doubler) {
    const lv = Math.round(clamp(p.doubler.base + p.doubler.delta * k, 0, 1) * 100);
    out.push(p.doubler.delta >= 0 ? `la doblo a los lados con un Doblador (voces al ${lv} %)` : `le bajo el Doblador (voces al ${lv} %)`);
  }
  if (p.reverb) {
    const wet = clamp(p.reverb.base + p.reverb.delta * k, 0, 1);
    const room = p.reverb.room >= 0.65 ? 'sala grande' : p.reverb.room >= 0.5 ? 'sala mediana' : 'sala chica';
    out.push(p.reverb.delta >= 0 ? `le pongo el ambiente de la original (reverb de ${room}, al ${Math.round(wet * 100)} %)` : `le bajo la reverb al ${Math.round(wet * 100)} %`);
  }
  if (p.pan) {
    // Se describe dónde queda el sonido (como en la original), no la posición de la perilla.
    const side = p.pan.delta < 0 ? 'izquierda' : 'derecha';
    const pr = m.role === 'bass' || m.role === 'keys' ? 'lo' : 'la';
    if (p.pan.wide) out.push(`${pr} abro a la ${side}, como en la original`);
    else if (p.pan.where === 'centro') out.push(k >= 0.95 ? `${pr} paso al centro, como en la original` : `${pr} acerco al centro`);
    else out.push(`${pr} muevo hacia la ${side}, como en la original`);

  }

  if (!out.length) {
    const rev = m.metrics.find((x) => x.label === 'Reverb' || x.label === 'Ambiente');
    return rev && !rev.ok ? 'Tu toma tiene más reverb que la original: bájale la reverb a tus pedales.' : 'Nada que cambiar.';
  }
  const s = out.length > 1 ? out.slice(0, -1).join(', ') + ' y ' + out[out.length - 1] : out[0];
  return s[0].toUpperCase() + s.slice(1) + '.';
}

function matchPayloads(m, k) {
  const p = m.plan || {};
  const list = [];
  if (p.eq) {
    const v = { ...p.eq.values };
    for (const g of ['loGain', 'midGain1', 'midGain2', 'hiGain']) v[g] = Math.round(clamp(p.eq.base[g] + p.eq.delta[g] * k, -12, 12) * 10) / 10;
    list.push({ op: 'pedal', trackId: m.trackId, type: 'eq', tag: 'match', values: v });
  }
  if (p.volume) list.push({ op: 'setTrack', trackId: m.trackId, prop: 'volume', value: Math.round(clamp(p.volume.now + p.volume.delta * k, -60, 12) * 10) / 10 });
  if (p.doubler) list.push({ op: 'pedal', trackId: m.trackId, type: 'doubler', tag: 'matchdouble', values: { ...p.doubler.values, level: Math.round(clamp(p.doubler.base + p.doubler.delta * k, 0, 1) * 100) / 100 } });
  if (p.reverb) list.push({ op: 'pedal', trackId: m.trackId, type: 'reverb', tag: 'matchverb', values: { room: p.reverb.room, wet: Math.round(clamp(p.reverb.base + p.reverb.delta * k, 0, 1) * 100) / 100 } });
  if (p.pan) list.push({ op: 'setTrack', trackId: m.trackId, prop: 'pan', value: Math.round(clamp(p.pan.now + p.pan.delta * k, -1, 1) * 100) / 100 });
  return list;
}

async function matchApply(id, quiet = false) {
  const m = (A.result?.report?.match || []).find((x) => x.id === id);
  if (!m || A.applied.has(id) || A.working.has(id)) return false;
  const amt = amountOf(m);
  const payloads = matchPayloads(m, amt / 100);
  if (!payloads.length) return false;
  A.working.add(id);
  render();
  let res = null;
  try { res = await send(payloads); } catch (e) { console.error(e); }
  A.working.delete(id);
  if (!res || res.error) { toast(res?.error || 'No se pudo igualar', 'error'); render(); return false; }
  const undoPayload = res.undo ?? null;
  A.applied.set(id, undoPayload ? Object.assign(undoPayload, { amount: amt }) : { amount: amt });
  if (res.state) hooks.applyState(res.state);
  hooks.refreshPedals();
  if (!quiet) toast(`Listo: ${m.title} quedó más parecida a la original.`);
  A.hint = 'Escúchalo y, si te gusta, vuelve a analizar para afinar lo que falte.';
  render();
  return true;
}

async function matchAll() {
  let n = 0;
  for (const m of A.result?.report?.match || []) if (m.changes > 0 && !A.applied.has(m.id) && await matchApply(m.id, true)) n++;
  if (n) toast(n === 1 ? 'Listo: igualé 1 pista.' : `Listo: igualé ${n} pistas.`);
}


async function analyze() {
  if (A.busy) return;
  A.busy = true;
  A.progress = 0;
  A.label = '';
  A.hint = '';
  render();
  let res = null;
  try {
    res = isMock ? await mockAnalyze() : await call('assistantAnalyze');
  } catch (e) {
    console.error(e);
    res = { error: 'No pude analizar la mezcla.' };
  }
  A.busy = false;
  if (res && res.report) {
    A.result = res;
    A.applied.clear();
  } else if (res && res.error) {
    toast(res.error, 'error');
  } else if (res && res.cancelled) {
    toast('Análisis cancelado');
  }
  render();
}

function cancel() {
  if (isMock) { mock.cancelled = true; return; }
  call('assistantCancel');
}

async function send(payload) {
  if (isMock) return mockApply(payload);
  return call('assistantApply', payload);
}

async function applyOne(s, quiet = false) {
  if (!s || !s.apply || A.applied.has(s.id) || A.working.has(s.id)) return false;
  A.working.add(s.id);
  render();
  let res = null;
  try { res = await send(s.apply); } catch (e) { console.error(e); }
  A.working.delete(s.id);
  if (!res || res.error) {
    toast(res?.error || 'No se pudo aplicar', 'error');
    render();
    return false;
  }
  A.applied.set(s.id, res.undo ?? null);
  if (res.state) hooks.applyState(res.state);
  hooks.refreshPedals();
  if (!quiet) toast(res.message || 'Listo');
  A.hint = 'Cuando termines, vuelve a analizar para comprobar cómo quedó.';
  render();
  return true;
}

async function applyAll() {
  const list = pendingSuggestions();
  let n = 0;
  for (const s of list) if (await applyOne(s, true)) n++;
  if (n) toast(n === 1 ? 'Listo: apliqué 1 cambio.' : `Listo: apliqué ${n} cambios.`);
}

async function undo(id) {
  const payload = A.applied.get(id);
  if (!payload) return;
  let res = null;
  try { res = await send(payload); } catch (e) { console.error(e); }
  if (!res || res.error) { toast(res?.error || 'No se pudo deshacer', 'error'); return; }
  A.applied.delete(id);
  if (res.state) hooks.applyState(res.state);
  hooks.refreshPedals();
  toast('Deshecho');
  render();
}

// ───────────────────────── simulación (sin motor) ─────────────────────────
// Respuestas con la misma forma que las del motor, hechas a partir del estado de mock.js.

const mock = { cancelled: false, master: false };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function roleFor(name) {
  const n = String(name).toLowerCase().normalize('NFD').replace(/[\u0300-\u036f]/g, '');
  if (/no_vocal|no vocal|sin voz|instrumental|accompan|acompan|karaoke/.test(n)) return 'other';
  if (/coro|backing|choir|armonia|harmon/.test(n)) return 'backing';
  if (/voz|voces|vocal|voice|vox|canto|cantante/.test(n)) return 'vocal';
  if (/guitar|gtr|requinto/.test(n)) return 'guitar';
  if (/bajo|bass/.test(n)) return 'bass';
  if (/bateria|drum|perc/.test(n)) return 'drums';
  if (/piano|teclado|keys|synth|sinte|organ/.test(n)) return 'keys';
  return 'other';
}

const PROFILE = {
  vocal: { lufs: -19.8, peak: -4.1, crest: 15, bands: { low: -16.5, lowMid: -5.2, mid: -2.9, presence: -8.4, air: -22.0 } },
  guitar: { lufs: -21.3, peak: -5.0, crest: 13, bands: { low: -8.4, lowMid: -3.1, mid: -4.6, presence: -12.2, air: -27.5 } },
  keys: { lufs: -23.1, peak: -7.2, crest: 12, bands: { low: -12.0, lowMid: -3.5, mid: -3.8, presence: -11.0, air: -26.0 } },
  drums: { lufs: -20.4, peak: -2.2, crest: 19, bands: { low: -4.5, lowMid: -6.0, mid: -8.1, presence: -12.0, air: -18.0 } },
  bass: { lufs: -21.0, peak: -6.0, crest: 11, bands: { low: -1.2, lowMid: -7.0, mid: -16.0, presence: -28.0, air: -40.0 } },
  other: { lufs: -22.0, peak: -6.0, crest: 13, bands: { low: -9.0, lowMid: -4.0, mid: -4.5, presence: -11.0, air: -24.0 } },
  backing: { lufs: -24.0, peak: -8.0, crest: 14, bands: { low: -18.0, lowMid: -6.0, mid: -3.0, presence: -8.0, air: -21.0 } },
};

const quoted = (s) => `«${s}»`;
const metric = (label, value) => ({ label, value });
const mmss = (s) => `${Math.floor(s / 60)}:${String(Math.round(s % 60)).padStart(2, '0')}`;

async function mockAnalyze() {
  mock.cancelled = false;
  const st = await call('getState');
  const tracks = (st?.tracks || []).filter((t) => t.clips?.length);
  const steps = tracks.length + 1;
  for (let i = 0; i < tracks.length; i++) {
    for (let k = 0; k < 6; k++) {
      if (mock.cancelled) return { cancelled: true };
      setProgress((i + k / 6) / steps, `Escuchando ${quoted(tracks[i].name)} (${i + 1} de ${tracks.length})`);
      await sleep(55);
    }
  }
  setProgress(tracks.length / steps, 'Midiendo la canción completa');
  await sleep(300);
  setProgress(1, 'Pensando sugerencias');
  const pedals = {};
  for (const t of tracks) pedals[t.id] = await call('getPedals', t.id);
  return { analysis: { version: 1, simulated: true }, report: mockReport(st, tracks, pedals) };
}

function mockReport(st, tracks, pedals) {
  const summary = [];
  const cards = [];
  const myVoice = tracks.find((t) => t.kind === 'mine' && roleFor(t.name) === 'vocal');
  const origVoice = tracks.find((t) => t.kind === 'original' && roleFor(t.name) === 'vocal');
  const presenceHog = tracks.find((t) => roleFor(t.name) === 'keys') || tracks.find((t) => t.kind === 'original' && roleFor(t.name) !== 'vocal');
  const has = (t, type) => (pedals[t.id] || []).some((p) => p.type === type);
  let side = -1;

  for (const t of tracks) {
    const role = roleFor(t.name);
    const P = PROFILE[role] || PROFILE.other;
    const mine = t.kind === 'mine';
    const sugs = [];
    let headline = '';
    const lufs = P.lufs + t.volume;
    const seconds = t.clips.reduce((a, c) => a + c.length, 0);

    if (mine && role === 'vocal') {
      const gap = t.volume - (origVoice ? 0.5 : 1.5);     // la simulación: tu voz quedaría bien en +0.5 dB
      if (Math.abs(gap) < 1.5) headline = 'Tu voz está al nivel de la original.';
      else {
        const amount = num(Math.abs(gap), 0) + ' dB';
        headline = `Tu voz está ${amount} ${gap < 0 ? 'por debajo de' : 'por encima de'} la original.`;
        const nv = Math.min(6, Math.max(-60, Math.round((t.volume - gap) * 2) / 2));
        sugs.push({ id: t.id + ':level', title: (gap < 0 ? 'Súbele ' : 'Bájale ') + amount, impact: Math.abs(gap) >= 4 ? 'alto' : 'medio',
          text: `Cambia el volumen de ${quoted(t.name)} de ${sgn(t.volume)} dB a ${sgn(nv)} dB.`,
          reason: `Comparé ${quoted(t.name)} contra lo que suena con ella, y ${quoted(origVoice?.name || 'Voz')} contra el resto de la canción original. La diferencia es de ${amount}.`,
          apply: { op: 'setTrack', trackId: t.id, prop: 'volume', value: nv } });
        summary.push(headline);
      }
      if (!has(t, 'eq')) {
        sugs.push({ id: t.id + ':lowcut', title: 'Quita el retumbe', impact: 'medio',
          text: 'Agrego un pedal EQ (ecualizador: sube o baja graves y agudos) que baja 12 dB los graves debajo de 90 Hz.',
          reason: 'El 9 % del sonido de tu voz está debajo de 150 Hz: golpes del micrófono, ruido o retumbe que ensucian la mezcla.',
          apply: { op: 'pedal', trackId: t.id, type: 'eq', tag: 'lowcut', values: { loFreq: 90, loGain: -12, loQ: 0.7 } } });
      }
      if (!has(t, 'compressor')) {
        sugs.push({ id: t.id + ':comp', title: 'Empareja tu voz', impact: 'medio',
          text: `Agrego un compresor (empareja lo fuerte y lo suave): umbral ${MINUS}22 dB, 3:1, y le devuelvo 3.0 dB de volumen.`,
          reason: 'Entre tus partes suaves y fuertes hay 15 dB de diferencia: las suaves se pierden y las fuertes saltan.',
          apply: { op: 'pedal', trackId: t.id, type: 'compressor', tag: 'comp', values: { threshold: -22, ratio: 3, attack: 10, release: 120, output: 3 } } });
      }
      if (presenceHog && !has(t, 'eq')) {
        const why = 'La música tapa la zona de presencia de tu voz (2 a 5 kHz, donde se entienden las palabras) el 55 % del tiempo.';
        sugs.push({ id: t.id + ':carve', title: `Abre un hueco en ${quoted(presenceHog.name)}`, impact: 'medio',
          text: `Agrego un EQ a ${quoted(presenceHog.name)} que baja 2.5 dB la zona de 3 kHz, para que tu voz pase por ahí.`,
          reason: why + ' Esa pista es la que más suena en esa zona.',
          apply: { op: 'pedal', trackId: presenceHog.id, type: 'eq', tag: 'carve', values: { midFreq1: 3000, midGain1: -2.5, midQ1: 0.8 } } });
        summary.push('Tu voz pierde claridad: los instrumentos la tapan el 55 % del tiempo.');
      }
    } else if (mine && role === 'guitar') {
      if (!has(t, 'eq')) {
        sugs.push({ id: t.id + ':lowcut', title: 'Limpia los graves de tu guitarra', impact: 'medio',
          text: 'Agrego un pedal EQ que baja 10 dB lo que está debajo de 80 Hz; ahí ya suenan el bajo y la batería.',
          reason: 'El 14 % del sonido de tu guitarra está debajo de 150 Hz y choca con el bajo.',
          apply: { op: 'pedal', trackId: t.id, type: 'eq', tag: 'lowcut', values: { loFreq: 80, loGain: -10, loQ: 0.7 } } });
      }
    }
    if (mine && myVoice && t !== myVoice && !['vocal', 'backing', 'bass', 'drums'].includes(role) && Math.abs(t.pan) < 0.05) {
      const np = 0.3 * side; side = -side;
      sugs.push({ id: t.id + ':pan', title: np < 0 ? 'Muévela un poco a la izquierda' : 'Muévela un poco a la derecha', impact: 'bajo',
        text: `Paneo ${np < 0 ? 'L' : 'R'}30 para ${quoted(t.name)}.`,
        reason: 'Tu voz y esta pista están las dos al centro; separarlas un poco deja oír mejor la letra.',
        apply: { op: 'setTrack', trackId: t.id, prop: 'pan', value: np } });
    }
    if (t === origVoice && myVoice && !t.mute && t.volume > -15) {
      sugs.push({ id: t.id + ':guide', title: 'La voz original también suena', impact: 'medio',
        text: `Bájala a ${MINUS}15 dB para dejarla solo de guía (o silénciala con la M si ya no la necesitas).`,
        reason: 'Dos voces cantando lo mismo se estorban y la tuya se oye menos.',
        apply: { op: 'setTrack', trackId: t.id, prop: 'volume', value: -15 } });
    }
    const sev = sugs.reduce((w, s) => Math.max(w, s.impact === 'alto' ? 2 : s.impact === 'medio' ? 1 : 0), 0);
    cards.push({ id: 'track:' + t.id, trackId: t.id, title: t.name, kind: t.kind, role,
      status: ['ok', 'warn', 'bad'][sev], headline: headline || (sugs[0] ? sugs[0].title + '.' : 'Suena bien.'),
      note: t.mute ? 'Está silenciada: la medí como si sonara, sin sus pedales.' : null,
      metrics: [metric('Volumen percibido', num(lufs) + ' LUFS'), metric('Pico', num(P.peak + t.volume) + ' dB'),
        metric('Dinámica', num(P.crest, 0) + ' dB'), metric('Suena', mmss(seconds * 0.82))],
      bands: P.bands, suggestions: sugs });
  }

  // máster
  const lufs = mock.master ? -14.2 : -18.6, tp = mock.master ? -1.2 : 0.4;
  const ok = Math.abs(lufs + 14) <= 1 && tp <= -1;
  summary.push(ok ? `El volumen de la canción ya está en la meta: ${num(lufs)} LUFS.`
    : `La canción suena a ${num(lufs)} LUFS (volumen percibido); la meta para plataformas es ${MINUS}14.`);
  if (tp > -1) summary.push(`El pico real llega a ${sgn(tp)} dBTP: se puede distorsionar en el celular. La meta es ${MINUS}1.`);
  const master = { id: 'master', title: 'Máster', kind: 'master', status: ok ? 'ok' : 'bad',
    headline: ok ? `Listo para subir: ${num(lufs)} LUFS y ${num(tp)} dBTP.` : `La canción está ${num(Math.abs(lufs + 14))} LU por debajo de la meta.`,
    loudness: { lufs, truePeak: tp, target: -14, ceiling: -1 },
    metrics: [metric('Volumen percibido', num(lufs) + ' LUFS'), metric('Pico real', num(tp) + ' dBTP')],
    bands: { low: -5.1, lowMid: -4.4, mid: -5.6, presence: -12.8, air: -23.5 }, suggestions: [] };
  if (!ok) {
    master.suggestions.push({ id: 'master:chain', title: 'Prepara el máster para plataformas', impact: 'alto',
      text: `Pongo en el máster tres pedales: un EQ suave, un compresor que pega la mezcla y un limitador (no deja pasar los picos) para llegar a ${MINUS}14 LUFS y ${MINUS}1 dBTP. Solo se pone si presionas Aplicar.`,
      reason: `Spotify, YouTube y Apple Music bajan las canciones que pasan de ${MINUS}14 LUFS, y los picos arriba de ${MINUS}1 dBTP se distorsionan al convertir a MP3 o AAC.`,
      apply: { op: 'masterChain', eq: null, glue: { threshold: -20, ratio: 2, attack: 30, release: 150, output: 6.1 },
        limiter: { threshold: -2.5, ratio: 100, attack: 0.3, release: 60, output: 0 } } });
  }
  return { version: 1, engine: 'reglas', summary, cards: [master, ...cards] };
}

async function mockApply(p) {
  await sleep(120);
  const st = () => call('getState');
  switch (p?.op) {
    case 'setTrack': {
      const t = store.state?.tracks.find((x) => x.id === p.trackId);
      const old = t ? (p.prop === 'pan' ? t.pan : t.volume) : 0;
      await call('setTrack', p.trackId, p.prop, p.value);
      const name = t ? quoted(t.name) : 'La pista';
      return { ok: true, message: `Listo: ${name} quedó en ${p.prop === 'pan' ? (p.value < 0 ? 'L' : 'R') + Math.round(Math.abs(p.value) * 100) : sgn(p.value) + ' dB'}.`,
        undo: { op: 'setTrack', trackId: p.trackId, prop: p.prop, value: old }, state: await st() };
    }
    case 'pedal': {
      const list = await call('addPedal', p.trackId, p.type);
      const added = Array.isArray(list) ? list[list.length - 1] : null;
      return { ok: true, message: `Listo: agregué un ${p.type === 'eq' ? 'EQ' : 'compresor'} (simulado).`,
        undo: added ? { op: 'mockRemovePedal', trackId: p.trackId, pedalId: added.id } : null, state: await st() };
    }
    case 'mockRemovePedal':
      await call('removePedal', p.trackId, p.pedalId);
      return { ok: true, message: 'Quité el pedal.', undo: null, state: await st() };
    case 'masterChain':
      mock.master = true;
      return { ok: true, message: 'Listo: el máster tiene su cadena (simulado). Vuelve a analizar para comprobar.', undo: { op: 'removeMasterChain' } };
    case 'removeMasterChain':
      mock.master = false;
      return { ok: true, message: 'Quité la cadena del asistente del máster.', undo: null };
    default:
      return { error: 'Ese cambio no lo sé hacer todavía.' };
  }
}
