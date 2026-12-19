// Del análisis de la original (y de tu letra) a las partes del Baterista.
import { typeInt } from './drumgen.js';

const WORDS = [
  [/^(intro)/i, 'intro'], [/^(pre-?coro|pre-?chorus)/i, 'precoro'], [/^(coro|estribillo|chorus|refr)/i, 'coro'],
  [/^(verso|estrofa|verse)/i, 'verso'], [/^(puente|bridge|interludio|instrumental|solo)/i, 'puente'], [/^(final|outro|ending)/i, 'final'],
];
const HEAD_RE = /^\s*(intro|verso|estrofa|pre-?coro|coro|estribillo|puente|interludio|instrumental|solo|final|outro|verse|pre-?chorus|chorus|bridge|refr[aá]n|ending)(\s+\d+)?\s*:?\s*(\([^)]*\))?\s*$/i;
const typeOf = (txt) => (WORDS.find(([re]) => re.test(txt.trim())) || [])[1] || null;

/** Partes en el orden de la letra: ['verso', 'coro', …] (vacío si la letra no las marca). */
export function lyricParts(text) {
  const out = [];
  for (const raw of (text || '').split(/\r?\n/)) {
    const ln = raw.trim();
    let m;
    if ((m = /^\[([^\]]+)\]$/.exec(ln)) && typeOf(m[1])) out.push(typeOf(m[1]));
    else if ((m = /^\{\s*(soc|start_of_chorus)\b/i.exec(ln))) out.push('coro');
    else if ((m = /^\{\s*(sob|start_of_bridge)\b/i.exec(ln))) out.push('puente');
    else if ((m = /^\{\s*(sov|start_of_verse)\s*(:\s*(.*))?\}/i.exec(ln))) out.push(typeOf(m[3] || '') || 'verso');
    else if ((m = /^\{\s*(c|comment)\s*:\s*(.*)\}$/i.exec(ln)) && /repit|otra vez|again/i.test(m[2]) && typeOf(m[2].replace(/^.*?(coro|verso|puente)/i, '$1'))) out.push(typeOf(m[2].replace(/^.*?(coro|verso|puente)/i, '$1')));
    else if (HEAD_RE.test(ln)) out.push(typeOf(ln));
  }
  return out.filter(Boolean);
}

/** Corta los compases en `count` partes (o las que pida la música si count es 0), en bloques de 4. */
function segment(energy, count) {
  const n = energy.length;
  const blocks = [];
  for (let b = 0; b < n; b += 4) {
    const e = energy.slice(b, b + 4);
    blocks.push({ bars: e.length, e: e.reduce((a, x) => a + x, 0) / e.length });
  }
  const K = blocks.length;
  const cost = (i, j) => {   // bloques i..j-1
    let w = 0, s = 0;
    for (let k = i; k < j; k++) { w += blocks[k].bars; s += blocks[k].e * blocks[k].bars; }
    const m = s / w;
    let c = 0;
    for (let k = i; k < j; k++) c += (blocks[k].e - m) ** 2 * blocks[k].bars;
    return c;
  };
  const penalty = 60;       // dB² por parte nueva: sin letra, solo corta donde la música cambia de verdad
  const maxSeg = count ? Math.min(count, K) : K;
  // dp[s][j]: mejor costo usando s partes para los primeros j bloques
  const dp = Array.from({ length: maxSeg + 1 }, () => new Array(K + 1).fill(Infinity));
  const from = Array.from({ length: maxSeg + 1 }, () => new Array(K + 1).fill(0));
  dp[0][0] = 0;
  for (let s = 1; s <= maxSeg; s++)
    for (let j = s; j <= K; j++)
      for (let i = s - 1; i < j; i++) {
        if (dp[s - 1][i] === Infinity) continue;
        if (!count && j - i > 4) continue;   // sin letra: partes de 16 compases como mucho
        const c = dp[s - 1][i] + cost(i, j);
        if (c < dp[s][j]) { dp[s][j] = c; from[s][j] = i; }
      }
  let best = count ? Math.min(count, K) : 1, bestC = Infinity;
  if (!count) for (let s = 1; s <= maxSeg; s++) { const c = dp[s][K] + penalty * s; if (c < bestC) { bestC = c; best = s; } }
  const segs = [];
  let j = K;
  for (let s = best; s > 0; s--) {
    const i = from[s][j];
    let bars = 0, sum = 0;
    for (let k = i; k < j; k++) { bars += blocks[k].bars; sum += blocks[k].e * blocks[k].bars; }
    segs.unshift({ bars, e: sum / bars, from: i * 4 });
    j = i;
  }
  return segs;
}

/** Nombres por la energía: lo fuerte es coro, lo suave verso; inicio, final, pre-coro y puente por su lugar. */
function labelByEnergy(segs) {
  const sorted = segs.map((s) => s.e).sort((a, b) => a - b);
  const med = sorted[Math.floor(sorted.length / 2)];
  segs.forEach((s) => { s.type = s.e >= med + 1 ? 'coro' : 'verso'; });
  if (segs.length > 2 && segs[0].bars <= 8 && segs[0].e < med) segs[0].type = 'intro';
  const last = segs[segs.length - 1];
  if (segs.length > 2 && last.bars <= 8) last.type = 'final';
  else if (last.bars > 8) {   // una parte larga al final: sus últimos 4 compases cierran la canción
    last.bars -= 4;
    segs.push({ bars: 4, e: last.e, from: last.from + last.bars, type: 'final' });
  }
  let coros = 0;
  segs.forEach((s, i) => {
    const next = segs[i + 1], prev = segs[i - 1];
    if (s.type === 'coro') coros++;
    if (s.type === 'verso' && next?.type === 'coro' && prev?.type === 'verso' && s.bars <= 8) s.type = 'precoro';
    if (s.type === 'verso' && coros >= 2 && next && next.type === 'coro' && s.bars <= 8) s.type = 'puente';
  });
  return segs;
}

/**
 * Del análisis a las partes del plan.
 * a = { bars, energy:[dB], drumEnergy:[dB]|null }, lyrics = texto de la letra.
 * Devuelve { sections, fromLyrics, lyricCount }.
 */
export function sectionsFromSong(a, lyrics) {
  const parts = lyricParts(lyrics);
  // lo que se oye en cada compás: la mezcla, y si vino la batería aparte, si la batería suena
  let feat = a.energy.map((e, b) => e + (a.drumEnergy ? 0.5 * Math.max(a.drumEnergy[b], -60) : 0));
  // los compases del final donde ya no suena nada no llevan batería
  const loud = Math.max(...a.energy);
  let bars = a.bars;
  const silentEnd = (b) => a.drumEnergy ? a.drumEnergy[b] < -48 && a.energy[b] < loud - 15 : a.energy[b] < loud - 20;
  while (bars > 4 && silentEnd(bars - 1)) bars--;
  feat = feat.slice(0, bars);
  const blocks = Math.ceil(bars / 4);
  // la letra casi nunca dice "intro" ni "final": si la música los tiene, se los agrego
  let wanted = parts.slice();
  const useLyrics = wanted.length >= 2 && wanted.length <= blocks;
  let segs;
  if (useLyrics) {
    const quietStart = feat.slice(0, 4).reduce((x, y) => x + y, 0) / Math.min(4, bars) < median(feat) - 4;
    if (wanted[0] !== 'intro' && quietStart && wanted.length + 1 <= blocks) wanted = ['intro', ...wanted];
    if (wanted[wanted.length - 1] !== 'final' && wanted.length + 1 <= blocks) wanted = [...wanted, 'final'];
    segs = segment(feat, wanted.length);
    segs.forEach((s, i) => { s.type = wanted[i]; });
  } else segs = labelByEnergy(segment(feat, 0));

  const es = segs.map((s) => s.e);
  const lo = Math.min(...es), hi = Math.max(...es);
  const sections = segs.map((s) => {
    const rel = hi - lo > 1 ? (s.e - lo) / (hi - lo) : 0.5;
    let intensity = Math.round((0.6 * (0.25 + 0.65 * rel) + 0.4 * typeInt(s.type)) * 100) / 100;
    if (a.drumEnergy) {
      const d = a.drumEnergy.slice(s.from, s.from + s.bars);
      if (d.length && d.reduce((x, y) => x + y, 0) / d.length < -48) intensity = 0;   // en la original no hay batería aquí
    }
    return { type: s.type, bars: s.bars, intensity, variant: null, fill: 0, lock: false };
  });
  return { sections, fromLyrics: useLyrics, lyricCount: parts.length };
}

function median(v) {
  const s = v.slice().sort((a, b) => a - b);
  return s[Math.floor(s.length / 2)] ?? -60;
}
