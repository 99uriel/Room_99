// El mapa de la canción: tempo y partes (intro, estrofa, coro…), sacados solos de la original.
import { call } from './bridge.js';
import { store, hooks } from './store.js';
import { toast } from './kit.js';
import { TYPES } from './drumgen.js';
import { sectionsFromSong, lyricParts } from './drumsong.js';

let busy = false, again = false;
const tried = new Set();          // proyecto + originales que ya se intentaron: si no se pudo, no insiste
const project = () => store.state?.session.folder;

/** Escucha la original y guarda sus partes. `by`: por qué ('nueva', 'letra' o 'pedido'). */
export async function detectSong(by = 'pedido') {
  if (busy) { again = true; return; }
  busy = true;
  const where = project();
  try {
    if (by === 'pedido') toast('Escuchando la canción…');
    const [a, lyr] = await Promise.all([call('analyzeSong'), call('getLyrics').catch(() => null)]);
    if (project() !== where) return;
    if (!a || a.error || a.cancelled) { if (by === 'pedido') toast(a?.error || 'No pude escuchar la canción', 'error'); return; }
    const text = lyr?.text || '', { sections } = sectionsFromSong(a, text);
    const song = { bpm: a.bpm, start: a.start, beats: a.beats, bars: sections.reduce((n, s) => n + s.bars, 0),
      sections: sections.map(({ type, bars }) => ({ type, bars })), words: lyricParts(text).join() };
    hooks.applyState(await call('setSong', song));
    toast('Encontré las partes de la canción · clic derecho en una para corregirla');
  } catch (e) {
    console.error(e);
    if (by === 'pedido') toast('No pude escuchar la canción', 'error');
  } finally {
    busy = false;
    if (again) { again = false; detectSong('nueva'); }
  }
}

/** Con cada estado: si la canción aún no tiene mapa, lo saca (menos mientras grabas). */
export function watchSong(st) {
  if (st.song || busy || store.tick.recording) return;
  const orig = st.tracks.filter((t) => t.kind === 'original' && t.clips.length);
  const key = st.session.folder + '|' + orig.map((t) => t.id).join();
  if (!orig.length || tried.has(key)) return;
  tried.add(key);
  detectSong('nueva');
}

/** Al guardar la letra: si cambiaron los nombres de sus partes, vuelve a acomodarlas (salvo que las hayas corregido tú). */
export function lyricsChanged(text) {
  const s = store.state?.song, words = lyricParts(text).join();
  if (s && !s.mine && s.words !== undefined && s.words !== words) detectSong('letra');
}

async function save(sections) {
  const { bpm, start, beats, bars, words } = store.state.song;
  hooks.applyState(await call('setSong', { bpm, start, beats, bars, words, sections, mine: true }));
}

/** Menú de una parte de la regla; `at` = segundos de la línea de tiempo. */
export function partMenu(i, at) {
  const { sections, bpm, start, beats } = store.state.song;
  const from = sections.slice(0, i).reduce((n, s) => n + s.bars, 0), bar = Math.round((at - start) / (beats * 60 / bpm));
  const cut = bar - from, prev = sections[i - 1], set = (fn) => { const s = sections.map((x) => ({ ...x })); fn(s); save(s); };
  return [
    { head: 'Esta parte es…' },
    ...TYPES.map(([type, label]) => ({ label: (type === sections[i].type ? '✓ ' : '') + label, onClick: () => set((s) => { s[i].type = type; }) })),
    { sep: true },
    ...(cut > 0 && cut < sections[i].bars ? [
      ...(prev ? [{ label: 'Empieza aquí', sub: 'compás ' + (bar + 1), onClick: () => set((s) => { s[i - 1].bars += cut; s[i].bars -= cut; }) }] : []),
      { label: 'Partir aquí en dos', sub: 'compás ' + (bar + 1), onClick: () => set((s) => { s.splice(i, 1, { ...s[i], bars: cut }, { ...s[i], bars: s[i].bars - cut }); }) }] : []),
    ...(prev ? [{ label: 'Juntar con la anterior', onClick: () => set((s) => { s[i - 1].bars += s[i].bars; s.splice(i, 1); }) }] : []),
    { label: 'Detectar otra vez', onClick: () => detectSong() },
  ];
}
