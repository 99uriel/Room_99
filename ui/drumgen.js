// El baterista: arma la batería de toda la canción a partir de un "plan"
// (estilo, propuesta A/B/C, partes con su intensidad, compases bloqueados).
// Todo es determinista: el mismo plan da siempre los mismos golpes.
import { call } from './bridge.js';
import { store, hooks } from './store.js';

export const STYLES = [
  ['indie', 'Indie soñador'], ['rock', 'Rock alternativo'], ['balada', 'Balada'], ['pop', 'Pop'], ['medio', 'Medio tiempo'],
];
export const VARIANTS = {
  A: ['Sencilla', 'bombo y tarola, hi-hat parejo'],
  B: ['Con más movimiento', 'golpes fantasma, rellenos cortos'],
  C: ['Elaborada', 'toms, ride en el coro, rellenos largos'],
};
export const TYPES = [
  ['intro', 'Intro', 0.25], ['verso', 'Estrofa', 0.4], ['precoro', 'Pre-coro', 0.55],
  ['coro', 'Coro', 0.75], ['puente', 'Puente', 0.35], ['final', 'Final', 0.9],
];
export const typeName = (id) => (TYPES.find((t) => t[0] === id) || TYPES[1])[1];
export const typeInt = (id) => (TYPES.find((t) => t[0] === id) || TYPES[1])[2];

const K = 36, SN = 38, RIM = 37, HH = 42, HO = 46, HF = 44, RD = 51, BELL = 53, CR1 = 49, CR2 = 57, T1 = 48, T2 = 45, T3 = 43;

// ── números al azar con semilla ──
function hash(...xs) {
  let h = 2166136261 >>> 0;
  for (const x of xs) for (const ch of String(x)) { h ^= ch.charCodeAt(0); h = Math.imul(h, 16777619) >>> 0; }
  return h;
}
function rng(...xs) {
  let a = hash(...xs);
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}

// ── el plan ──
export function defaultSections(total) {
  const tpl = [['intro', 4], ['verso', 8], ['coro', 8], ['verso', 8], ['coro', 8], ['puente', 4], ['coro', 8], ['final', 4]];
  while (tpl.reduce((a, x) => a + x[1], 0) < total) tpl.splice(tpl.length - 2, 0, ['verso', 8], ['coro', 8]);
  const out = [];
  let left = total;
  for (const [type, bars] of tpl) {
    if (left <= 0) break;
    const n = Math.min(bars, left);
    out.push({ type, bars: n, intensity: typeInt(type), variant: null, fill: 0, lock: false });
    left -= n;
  }
  const last = out[out.length - 1];
  if (last && last.type !== 'final' && total >= 16) {
    if (last.bars > 4) { last.bars -= 4; out.push({ type: 'final', bars: 4, intensity: typeInt('final'), variant: null, fill: 0, lock: false }); }
    else { last.type = 'final'; last.intensity = typeInt('final'); }
  }
  return out;
}

export function defaultPlan(total) {
  return { v: 1, style: 'indie', variant: 'B', humanize: 0.5, seed: 1, sections: defaultSections(Math.max(1, total)), locks: [] };
}

export function readPlan(track) {
  try {
    const p = JSON.parse(track?.drums?.plan || '');
    if (p && p.v === 1 && Array.isArray(p.sections) && p.sections.length) return p;
  } catch {}
  return null;
}

export const totalBars = (plan) => plan.sections.reduce((a, s) => a + s.bars, 0);
export function sectionStart(plan, i) {
  let b = 0;
  for (let k = 0; k < i; k++) b += plan.sections[k].bars;
  return b;
}
export function sectionAtBar(plan, bar) {
  let b = 0;
  for (let i = 0; i < plan.sections.length; i++) {
    if (bar < b + plan.sections[i].bars) return i;
    b += plan.sections[i].bars;
  }
  return plan.sections.length - 1;
}
export function isLocked(plan, bar) {
  return plan.locks.includes(bar) || !!plan.sections[sectionAtBar(plan, bar)]?.lock;
}

// ── un compás ──
const KICKS = {
  rock:   [[0, 8], [0, 8, 10], [0, 2, 8, 10], [0, 2, 7, 8, 10]],
  pop:    [[0, 8], [0, 8, 10], [0, 4, 8, 12], [0, 4, 8, 10, 12]],
  indie:  [[0, 10], [0, 7, 10], [0, 3, 7, 10], [0, 3, 6, 10, 14]],
  balada: [[0], [0, 10], [0, 6, 10], [0, 3, 6, 10]],
  medio:  [[0, 10], [0, 6, 10], [0, 6, 10, 13], [0, 3, 6, 10, 13]],
};
const VLEVEL = { A: 0, B: 1, C: 2 };

/** Golpes de un compás: [[paso, nota, fuerza]]. */
function grooveBar(o) {
  const { style, v, type, I, b, steps, sr, secIdx } = o;
  const out = [];
  const add = (s, note, vel) => { if (s >= 0 && s < steps) out.push([s, note, Math.max(1, Math.min(127, Math.round(vel)))]); };
  const base = 48 + I * 70;                   // fuerza general
  const lvl = VLEVEL[v];
  const halfTime = (style === 'balada' && type !== 'coro' && type !== 'final') || (type === 'intro' && I < 0.3) || (style === 'indie' && type === 'puente');
  const beats = steps / 4;
  const back = [];
  for (let k = 1; k < beats; k += 2) back.push(k * 4);
  const snareSteps = halfTime ? [Math.floor(beats / 2) * 4] : back;

  // ── quién lleva el tiempo ──
  let keeper = HH, every = 2;                 // corcheas de hi-hat
  if (I < 0.2) every = 4;
  if ((style === 'pop' && lvl >= 1 && (type === 'coro' || type === 'final')) || (style === 'medio' && lvl === 2 && I > 0.5)) every = 1;
  if (type === 'coro' || type === 'final') {
    if (lvl === 2 && style !== 'pop') keeper = RD;
    else if (style === 'rock' && lvl >= 1 && I >= 0.65) keeper = HO;
  }
  if (type === 'puente' && lvl === 2) { keeper = style === 'rock' ? T3 : RD; every = style === 'rock' ? 2 : 4; }
  if (type === 'final' && I >= 0.85 && style === 'rock') keeper = HO;
  for (let s = 0; s < steps; s += every) {
    const down = s % 4 === 0;
    let vel = (keeper === HO ? base * 0.8 : base * 0.82) * (down ? 1 : every === 1 && s % 2 ? 0.55 : 0.72);
    if (keeper === RD && down && lvl === 2 && style === 'rock') add(s, BELL, base * 0.8);
    else add(s, keeper, vel);
  }
  if (keeper === RD || keeper === T3) for (let s = 4; s < steps; s += 8) add(s, HF, base * 0.6);   // pie del hi-hat en 2 y 4
  // hi-hat abierto en el "4 y" cada dos compases, para respirar
  if (keeper === HH && lvl >= 1 && I > 0.45 && b % 2 === 1 && steps === 16) {
    for (let i = out.length - 1; i >= 0; i--) if (out[i][0] === 14 && out[i][1] === HH) out.splice(i, 1);
    add(14, HO, base * 0.8);
  }

  // ── tarola ──
  const verseRim = (style === 'balada' || style === 'indie') && (type === 'verso' || type === 'intro') && I < 0.5 && lvl <= 1;
  if (!(type === 'intro' && I < 0.15)) for (const s of snareSteps) add(s, verseRim ? RIM : SN, verseRim ? base * 0.95 : base + 10);
  if (lvl >= 1 && I > 0.28 && I < 0.9 && !verseRim) {
    for (const s of [3, 7, 9, 15]) if (s < steps && sr() < 0.18 * lvl) add(s, SN, 22 + sr() * 16);   // golpes fantasma
  }

  // ── bombo ──
  const pats = KICKS[style];
  let k = Math.min(3, lvl + (I > 0.7 ? 1 : 0) - (I < 0.25 ? 1 : 0));
  k = Math.max(0, k);
  let kp = pats[k];
  if (b % 2 === 1 && lvl >= 1 && k < 3) kp = [...new Set([...kp, ...pats[k + 1].filter((x) => x >= 8)])];   // el segundo compás contesta
  for (let s = 0; s < steps; s++) if (kp.includes(s % 16) && !(halfTime && s % 16 === 8 && style !== 'rock')) add(s, K, base + (s % 16 === 0 ? 12 : 4));

  // ── platillos ──
  const crashNote = secIdx % 2 ? CR2 : CR1;
  if (b === 0 && (I >= 0.5 || type === 'coro' || type === 'final') && !(o.first && I < 0.3)) { add(0, crashNote, base + 18); if (!kp.includes(0)) add(0, K, base + 10); }
  else if (lvl === 2 && (type === 'coro' || type === 'final') && b % 4 === 0) add(0, crashNote, base + 8);

  return out;
}

/** Relleno al final de una parte: [[paso, nota, fuerza]] en los últimos `len` pasos. */
function fillHits(o, len, fr) {
  const { style, steps, I, nextI } = o;
  const st = steps - len;
  const out = [];
  const v0 = 55 + I * 50, v1 = 70 + Math.max(I, nextI) * 50;
  const vel = (i) => v0 + ((v1 - v0) * i) / Math.max(1, len - 1);
  const soft = style === 'balada' || (style === 'indie' && I < 0.5);
  const kinds = soft ? ['tomsSoft', 'snareTom', 'pickup'] : ['snareRun', 'tomsDown', 'snareTom', 'unison'];
  const kind = len <= 2 ? 'pickup' : kinds[Math.floor(fr() * kinds.length)];
  for (let i = 0; i < len; i++) {
    const s = st + i;
    switch (kind) {
      case 'snareRun': out.push([s, SN, vel(i)]); break;
      case 'tomsDown': out.push([s, [T1, T1, T2, T2, T3, T3, T3, SN][Math.floor((i * 8) / len)], vel(i)]); break;
      case 'snareTom': out.push([s, [SN, SN, T1, T2, SN, T2, T3, T3][Math.floor((i * 8) / len)], vel(i)]); break;
      case 'unison': if (i % 2 === 0) { out.push([s, SN, vel(i)]); out.push([s, K, vel(i) - 5]); } break;
      case 'tomsSoft': if (i % 2 === 0) out.push([s, [T1, T2, T3, T3][Math.floor((i * 4) / len)], vel(i) * 0.85]); break;
      case 'pickup': if (i >= len - 2) out.push([s, SN, vel(i) * 0.9]); break;
    }
  }
  if (kind !== 'unison') out.push([st, K, v0]);
  return out;
}

/** Los golpes de un compás de una parte, ya con relleno. */
export function barHits(plan, secIdx, b, steps, variantOverride) {
  const sec = plan.sections[secIdx];
  if (sec.intensity < 0.05) return [];   // "sin batería" en esta parte
  if (plan.style === 'original' && plan.orig) {
    const abs = sectionStart(plan, secIdx) + b;
    return (plan.orig[abs] || []).map(([s, n, v]) => [s, n, v]);
  }
  const next = plan.sections[secIdx + 1];
  const v = variantOverride || sec.variant || plan.variant;
  const o = {
    style: plan.style, v, type: sec.type, I: sec.intensity, b, n: sec.bars, steps, secIdx,
    nextI: next ? next.intensity : 0, first: secIdx === 0,
    sr: rng(plan.seed, sec.type, v, b % 4),
  };
  // la última parte termina con un golpe final
  if (!next && sec.type === 'final' && b === sec.bars - 1 && sec.bars >= 2) return [[0, CR1, 120], [0, CR2, 112], [0, K, 120]];
  let hits = grooveBar(o);
  const lastBar = b === sec.bars - 1;
  if (lastBar && next) {
    const fr = rng(plan.seed, 'fill', secIdx, sec.fill || 0);
    const lvl = VLEVEL[v];
    const drop = next.intensity < sec.intensity - 0.2;
    let len = drop ? 2 : [4, fr() < 0.5 ? 4 : 8, 8][lvl];
    if (lvl === 2 && sec.bars >= 8 && (next.type === 'coro' || next.type === 'final') && fr() < 0.45) len = steps;
    if (sec.type === 'precoro') len = Math.max(len, 8);
    len = Math.min(len, steps);
    const st = steps - len;
    hits = hits.filter(([s, n]) => s < st || n === HF);
    hits.push(...fillHits(o, len, fr));
  } else if (VLEVEL[v] >= 1 && b % 4 === 3 && !lastBar && sec.intensity > 0.35 && steps === 16) {
    // pequeño adorno al cerrar cada frase de 4 compases
    const fr = rng(plan.seed, 'orn', secIdx, b);
    if (fr() < 0.6) { hits = hits.filter(([s, n]) => s < 14 || n === K); hits.push([14, SN, 60 + sec.intensity * 30], [15, fr() < 0.5 ? SN : T1, 70 + sec.intensity * 30]); }
  }
  return hits;
}

/** Notas de toda la canción para los compases no bloqueados: { bars, notes:[beat, nota, fuerza, …] } */
export function generate(plan, bpb, bpm) {
  const steps = bpb * 4;
  const bars = [], notes = [];
  const beatPerMs = (bpm || 120) / 60000;
  let bar = 0;
  plan.sections.forEach((sec, si) => {
    for (let b = 0; b < sec.bars; b++, bar++) {
      if (isLocked(plan, bar)) continue;
      bars.push(bar);
      const hr = rng(plan.seed, 'h', bar);
      if (plan.style === 'original' && plan.orig && sec.intensity >= 0.05) {
        // la batería de la original, con su propio "swing" (lo que se adelanta o atrasa cada golpe)
        for (const [s, n, v, off] of plan.orig[bar] || []) notes.push(Math.max(0, bar * bpb + (s + (off || 0) / 100) / 4), n, v);
        continue;
      }
      for (const [s, n, v] of barHits(plan, si, b, steps)) {
        const g = (hr() + hr() + hr() - 1.5) * 1.4;   // más o menos normal
        const dt = plan.humanize * g * 7 * beatPerMs; // hasta ~±10 ms
        const dv = plan.humanize * (hr() - 0.5) * 16;
        notes.push(Math.max(0, bar * bpb + s / 4 + dt), n, Math.max(1, Math.min(127, Math.round(v + dv))));
      }
    }
  });
  return { bars, notes };
}

// ── guardar y escribir en el motor ──
const metro = () => store.state?.metronome || { bpm: 120, beats: 4 };

export async function applyPlan(trackId, plan) {
  const { beats, bpm } = metro();
  const { bars, notes } = generate(plan, beats, bpm);
  await call('setDrumPlan', trackId, JSON.stringify(plan));
  const st = await call('writeDrumBars', trackId, totalBars(plan), bars, notes, plan.start ?? -1);
  hooks.applyState(st);
  return st;
}

export async function savePlan(trackId, plan) {
  await call('setDrumPlan', trackId, JSON.stringify(plan));
}
