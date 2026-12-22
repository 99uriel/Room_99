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

// ── dónde se repite la canción ──
// El coro vuelve con los mismos acordes y la misma melodía; la estrofa también, pero con menos fuerza.
const REPEATS = new Set(['verso', 'precoro', 'coro']);

/** Lo que se mide de cada compás, ya listo para comparar. */
function listen(a, bars) {
  const prep = (c) => {   // sin lo que toda la canción tiene en común (la tonalidad), para que resalte lo que cambia
    const m = new Array(12).fill(0);
    for (let k = 0; k < bars * 24; k++) m[k % 12] += c[k] / (bars * 2);
    return Array.from({ length: bars }, (_, b) => {
      const v = c.slice(b * 24, b * 24 + 24).map((x, k) => x - m[k % 12]);
      const len = Math.hypot(...v) || 1;
      return v.map((x) => x / len);
    });
  };
  const dot = (x, y) => { let s = 0; for (let k = 0; k < 24; k++) s += x[k] * y[k]; return s; };
  const mix = prep(a.chroma), voc = a.voiceChroma ? prep(a.voiceChroma) : mix;
  const sim = Array.from({ length: bars }, (_, i) => Float32Array.from({ length: bars }, (_, j) => (dot(mix[i], mix[j]) + dot(voc[i], voc[j])) / 2));
  // run[i][j]: cuánto se parecen, sumado por la diagonal hasta (i, j); así comparar dos pedazos cuesta una resta
  const run = Array.from({ length: bars + 1 }, () => new Float32Array(bars + 1));
  for (let i = 0; i < bars; i++) for (let j = 0; j < bars; j++) run[i + 1][j + 1] = run[i][j] + sim[i][j];
  const top = Math.max(...(a.voice || a.energy).slice(0, bars));
  const mid = median(a.energy.slice(0, bars));
  const sung = Array.from({ length: bars }, (_, b) => a.voice ? a.voice[b] > top - 12 : a.energy[b] > mid - 2);
  const loud = a.energy.slice(0, bars).map((e, b) => e + (a.voice ? Math.max(a.voice[b], -40) * 0.5 : 0));
  const sum = (v) => v.reduce((o, x) => { o.push(o[o.length - 1] + x); return o; }, [0]);
  const nov = Array.from({ length: bars + 1 }, (_, b) => {   // cuánto cambia la música justo en este compás
    if (b < 2 || b > bars - 2) return 0;
    const w = Math.min(4, b, bars - b);
    const m = (from) => loud.slice(from, from + w).reduce((x, y) => x + y, 0) / w;
    return Math.min(1, Math.abs(m(b) - m(b - w)) / 4) + (sung[b] !== sung[b - 1] ? 1.2 : 0);
  });
  return { bars, run, nov, sungTo: sum(sung.map(Number)), loudTo: sum(loud), mean: loud.reduce((x, y) => x + y, 0) / bars };
}

/** Qué tan bien queda la canción partida en `at` (inicio de cada parte, más el final) con esos nombres. */
function judge(m, types, at) {
  let s = 0;
  const K = types.length;
  for (let i = 0; i < K; i++) {
    const a = at[i], len = at[i + 1] - a, t = types[i], sung = m.sungTo[at[i + 1]] - m.sungTo[a];
    if (len < 2) return -1e9;
    s += m.nov[a] * 1.5 + (len % 4 === 0 ? 0.6 : len % 2 === 0 ? 0.3 : -0.6);
    if (t === 'intro' || t === 'final') s -= sung * 0.9;
    else if (t === 'puente') s -= Math.max(0, len - 8) * 0.5;
    else s -= (len - sung) * 1.5 + Math.max(0, 4 - len) * 0.8 + Math.max(0, len - 16) * 0.8;
    if (t === 'coro') s += Math.max(-1, Math.min(1, ((m.loudTo[at[i + 1]] - m.loudTo[a]) / len - m.mean) / 3)) * 1.5;
    if (!REPEATS.has(t)) continue;
    let like = 0, best = 0, mates = 0;
    for (let j = 0; j < K; j++) {
      if (types[j] !== t || j === i) continue;
      const lj = at[j + 1] - at[j], L = Math.min(len, lj);
      const v = Math.max(0, m.run[a + L][at[j] + L] - m.run[a][at[j]] - 0.4 * L - 0.4 * Math.abs(len - lj));
      like += v;
      best = Math.max(best, v);
      mates++;
    }
    // el coro, contra todos los coros: si se come el final de una estrofa, deja de parecerse a los demás.
    // las estrofas pueden ser distintas entre sí: les basta parecerse a una
    s += !mates ? 0 : t === 'coro' ? (like ? like / mates * 1.5 : -3) : best || -1;
  }
  return s;
}

/** Acomoda los cortes: parte de varios repartos y mueve cada corte mientras mejore. */
function settle(m, types, seeds) {
  const K = types.length;
  let top = { s: -1e9, at: null };
  for (const seed of seeds) {
    const at = seed.slice();
    let s = judge(m, types, at);
    for (let again = true, turns = 0; again && turns < 30; turns++) {
      again = false;
      for (let i = 1; i < K; i++)
        for (const d of [-8, -4, -3, -2, -1, 1, 2, 3, 4, 8])
          for (const both of [0, 1]) {   // mover un corte, o una parte completa
            if (both && i + 1 >= K) continue;
            const x = at[i] + d, y = at[i + 1] + (both ? d : 0);
            if (x <= at[i - 1] || x >= y || (both && y >= at[i + 2])) continue;
            const o = at[i], p = at[i + 1];
            at[i] = x; at[i + 1] = y;
            const v = judge(m, types, at);
            if (v > s + 1e-6) { s = v; again = true; } else { at[i] = o; at[i + 1] = p; }
          }
    }
    if (s > top.s) top = { s, at };
  }
  return top;
}

/** Grupos de pedazos que se repiten: [{ L, at: [inicios] }], los mejores primero. */
function families(m) {
  const out = [];
  for (let L = 4; L <= 16; L++)
    for (let i = 0; i + L <= m.bars; i++) {
      const like = (j) => (m.run[i + L][j + L] - m.run[i][j]) / L;
      const js = [];
      for (let j = 0; j + L <= m.bars; j++) if (j !== i && like(j) > 0.5) js.push(j);
      js.sort((x, y) => like(y) - like(x));
      const at = [i];
      let s = 0;
      for (const j of js) if (at.every((x) => Math.abs(x - j) >= L)) { at.push(j); s += L * (like(j) - 0.4); }
      if (at.length > 1) out.push({ L, s, at: at.sort((x, y) => x - y) });
    }
  out.sort((x, y) => y.s - x.s);
  const seen = new Set();
  return out.filter((f) => { const k = f.L + ':' + f.at.join(); return !seen.has(k) && seen.add(k); }).slice(0, 24);
}

/** Repartos de donde partir: los coros sobre pedazos que se repiten, y lo demás repartido entre ellos. */
function seedsFor(m, types, fams) {
  const K = types.length, chorus = types.map((t, i) => (t === 'coro' ? i : -1)).filter((i) => i >= 0);
  const spread = (fixed) => {   // fixed: { corte: compás }; lo que falta se reparte parejo
    const at = new Array(K + 1).fill(null);
    at[0] = 0; at[K] = m.bars;
    for (const [i, b] of fixed) at[i] = b;
    for (let i = 0; i < K; ) {
      let j = i + 1;
      while (at[j] === null) j++;
      for (let k = i + 1; k < j; k++) at[k] = Math.round(at[i] + (at[j] - at[i]) * (k - i) / (j - i));
      i = j;
    }
    return at.every((x, i) => !i || x > at[i - 1]) ? at : null;
  };
  let first = 0, last = m.bars;
  while (first < m.bars && !(m.sungTo[first + 1] - m.sungTo[first])) first++;
  while (last > first && !(m.sungTo[last] - m.sungTo[last - 1])) last--;
  const ends = [];
  if (types[0] === 'intro' && first >= 2) ends.push([1, first]);
  if (types[K - 1] === 'final' && m.bars - last >= 2) ends.push([K - 1, last]);
  const out = [spread(ends), spread([])];
  for (const f of fams)
    for (let skip = 0; skip + chorus.length <= f.at.length; skip++) {
      const fixed = [];
      chorus.forEach((c, k) => { fixed.push([c, f.at[skip + k]]); if (c + 1 < K && c + 1 !== chorus[k + 1]) fixed.push([c + 1, f.at[skip + k] + f.L]); });
      out.push(spread([...ends, ...fixed]), spread(fixed));
    }
  return out.filter(Boolean);
}

/** Sin letra: prueba las formas comunes de una canción y se queda con la que mejor explica lo que se repite. */
function guessTypes(m, fams) {
  let top = { s: -1e9 };
  const quiet = (a, b) => m.sungTo[b] - m.sungTo[a] === 0;
  const intro = m.bars > 8 && quiet(0, 2), end = m.bars > 8 && quiet(m.bars - 2, m.bars);
  for (let n = 1; n <= 5; n++)
    for (const start of [0, 1])          // empieza con el coro
      for (const mid of [null, 'puente', 'verso'])   // antes del último coro
        for (const twice of [0, 1]) {    // el coro del final va doble
          const t = [];
          if (start) t.push('coro');
          for (let i = 0; i < n; i++) t.push(...(mid === 'puente' && i === n - 1 && n > 1 ? ['puente', 'coro'] : ['verso', 'coro']));
          if (mid === 'verso') t.push('verso');
          if (mid === 'puente' && n < 3) continue;
          if (twice) t.push('coro');
          if (intro) t.unshift('intro');
          if (end) t.push('final');
          if (t.length * 3 > m.bars) continue;
          const r = settle(m, t, seedsFor(m, t, fams.slice(0, 8)));
          const s = r.s - 1.6 * t.length;      // cada parte de más tiene que valer la pena
          if (r.at && s > top.s) top = { s, at: r.at, types: t };
        }
  return top;
}

/**
 * Del análisis a las partes del plan.
 * a = lo que devuelve analyzeSong, lyrics = texto de la letra.
 * Devuelve { sections, fromLyrics, lyricCount }.
 */
export function sectionsFromSong(a, lyrics) {
  const parts = lyricParts(lyrics);
  // los compases del final donde ya no suena nada no llevan partes
  const loudest = Math.max(...a.energy);
  let bars = a.bars;
  while (bars > 4 && a.energy[bars - 1] < loudest - 20) bars--;
  const m = listen(a, bars), fams = families(m);
  const quietStart = bars > 8 && m.sungTo[2] === 0, quietEnd = bars > 8 && m.sungTo[bars] === m.sungTo[bars - 2];
  // la letra casi nunca dice "intro" ni "final": si la música los tiene, se los agrego
  let types = parts.slice();
  if (types.length >= 2) {
    if (types[0] !== 'intro' && quietStart) types.unshift('intro');
    if (types[types.length - 1] !== 'final' && quietEnd) types.push('final');
  }
  const useLyrics = types.length >= 2 && types.length * 2 <= bars;
  let r = useLyrics ? settle(m, types, seedsFor(m, types, fams)) : guessTypes(m, fams);
  if (useLyrics) r.types = types;
  if (!r.at) r = { at: [0, bars], types: ['verso'] };   // canción muy corta

  const segs = r.types.map((type, i) => {
    const from = r.at[i], n = r.at[i + 1] - from;
    return { type, from, bars: n, e: a.energy.slice(from, from + n).reduce((x, y) => x + y, 0) / n };
  });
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
  return v.slice().sort((a, b) => a - b)[v.length >> 1];
}
