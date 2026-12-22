// Compases y tiempos de la canción (state.song): cuentas de la regla, las líneas de las pistas y el imán.
// Todo se cuenta en tiempos enteros desde el compás 1 (g.beats tiempos = 1 compás), para no acumular error.
// k = píxeles por segundo · a = segundo en el borde izquierdo.

const EPS = 0.002;   // el motor guarda posiciones al milisegundo: tan cerca, ya está en el tiempo

export function gridOf(song) {
  if (!song || !(song.bpm > 0) || !(song.beats >= 1) || !(song.bars >= 1)) return null;
  const beat = 60 / song.bpm, start = +song.start || 0, total = song.bars * song.beats;
  return { start, beat, beats: song.beats, total, end: start + total * beat };
}
export const timeOf = (g, i) => g.start + i * g.beat;

// cada cuántos tiempos va una marca para que queden al menos a minBar px (o a minBeat px si caben los tiempos)
export function stepOf(g, k, minBar, minBeat) {
  if (g.beat * k >= minBeat) return 1;
  let n = 1;
  while (n * g.beats * g.beat * k < minBar && n < 1024) n *= 2;
  return n * g.beats;
}

// marcas de la regla que se ven entre a y b
export function ticksOf(g, a, b, k) {
  const u = stepOf(g, k, 44, 36), out = [];
  for (let i = Math.max(0, Math.ceil((a - g.start) / g.beat / u - 1e-6)) * u; i < g.total && timeOf(g, i) <= b; i += u) {
    const bar = Math.floor(i / g.beats) + 1, t = i % g.beats;
    out.push({ s: timeOf(g, i), text: t ? `${bar}·${t + 1}` : String(bar), beat: t > 0 });
  }
  return out;
}

// { bar, beat } desde 1, o null antes del compás 1 y después del último
export function placeOf(g, s) {
  const i = Math.floor((s - g.start + EPS) / g.beat);
  return i < 0 || i >= g.total ? null : { bar: Math.floor(i / g.beats) + 1, beat: (i % g.beats) + 1 };
}
export function placeText(g, s) {
  const p = placeOf(g, s);
  return p ? `compás ${p.bar} · ${p.beat}` : s < g.start ? 'antes del compás 1' : 'después del final';
}
// "compases 5 a 8" si el pedazo son compases completos; si no, ''
export function barsText(g, a, b) {
  const bar = g.beat * g.beats, m = Math.round((a - g.start) / bar), n = Math.round((b - g.start) / bar);
  if (m < 0 || n <= m || Math.abs(g.start + m * bar - a) > EPS || Math.abs(g.start + n * bar - b) > EPS) return '';
  return n - m === 1 ? `compás ${n}` : `compases ${m + 1} a ${n}`;
}

// la marca más cercana a s, de u en u tiempos; null fuera de la canción
export function nearest(g, s, u) {
  const i = Math.round((s - g.start) / g.beat / u) * u;
  return i < 0 || i > g.total ? null : timeOf(g, i);
}

// imán de las tomas: el tiempo o compás a pocos píxeles (menos si las líneas están juntas), o null
export function magnet(g, s, k) {
  const u = g.beat * k >= 20 ? 1 : g.beats, m = nearest(g, s, u);
  return m !== null && Math.abs(m - s) * k < Math.min(4, u * g.beat * k * 0.2) ? m : null;
}

// bucle dibujado en la regla: compases completos (de cerca, tiempos). Lo que cae fuera de la canción queda libre.
export function snapLoop(g, a, b, k, length) {
  const u = stepOf(g, k, 0, 36), fit = (s) => (s <= 0 || s >= length ? s : nearest(g, s, u) ?? s);
  const x = fit(a), y = fit(b);
  if (y - x > EPS) return { a: x, b: y };
  const i = Math.floor((a - g.start) / g.beat / u + 1e-6) * u;   // un arrastre corto marca el compás donde está
  return i < 0 || i >= g.total ? { a, b } : { a: timeOf(g, i), b: timeOf(g, i + u) };
}

// Líneas del fondo de las pistas: uno o dos degradados repetidos, sin elementos. Solo cubren lo que se ve de la
// canción; el borde va en píxel entero y la fracción en el degradado, así las líneas no se corren ni se borran.
export function linesOf(g, a, k, w) {
  const px = (s) => (s - a) * k, u = stepOf(g, k, 10, 14), big = Math.max(u, g.beats);
  const i = Math.max(0, Math.floor((a - g.start) / g.beat / big)) * big;
  const x = px(timeOf(g, i)), left = Math.floor(x), f = x - left, width = Math.min(w, Math.ceil(px(g.end)) + 1) - left;
  if (left >= w || width <= 0) return { image: 'none', position: '0 0', size: 'auto' };
  const lines = (n, color) => `repeating-linear-gradient(90deg,${color} ${f.toFixed(3)}px ${(f + 1).toFixed(3)}px,transparent ${(f + 1).toFixed(3)}px ${(f + n * g.beat * k).toFixed(4)}px)`;
  return {
    image: lines(big, 'rgba(236,216,184,.17)') + (u < big ? ',' + lines(u, 'rgba(236,216,184,.07)') : ''),
    position: left + 'px 0', size: width + 'px 100%',
  };
}
