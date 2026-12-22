// Room 99 · Letra y acordes: el cuaderno. Abre su propia columna a la derecha; pistas y pedales se hacen a un lado.
// La letra se guarda como texto ChordPro:  [Am]Hoy [F]vuelvo a [C]casa
// Entrada: initLyrics({ button, shortcut }). Ver docs/LETRA.md.

import { call, on } from './bridge.js';
import { lyricsChanged } from './song.js';
import { store, hooks } from './store.js';
import { toast, fmtTime } from './kit.js';

// ───────────────────────── acordes ─────────────────────────
const LET = 'CDEFGAB';
const NAT = { C: 0, D: 2, E: 4, F: 5, G: 7, A: 9, B: 11 };
const SOLF = { Do: 'C', Re: 'D', Mi: 'E', Fa: 'F', Sol: 'G', La: 'A', Si: 'B' };
const ES = { C: 'Do', D: 'Re', E: 'Mi', F: 'Fa', G: 'Sol', A: 'La', B: 'Si' };
const SHARP = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const FLAT = ['C', 'Db', 'D', 'Eb', 'E', 'F', 'Gb', 'G', 'Ab', 'A', 'Bb', 'B'];
const MIXED = ['C', 'C#', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'Ab', 'A', 'Bb', 'B'];   // sin tonalidad conocida
const TONIC_MAJ = ['C', 'Db', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'Ab', 'A', 'Bb', 'B'];
const TONIC_MIN = ['C', 'C#', 'D', 'Eb', 'E', 'F', 'F#', 'G', 'G#', 'A', 'Bb', 'B'];
const STEP = [0, 1, 1, 2, 2, 3, 3, 4, 5, 5, 6, 6];   // semitonos desde la tónica → letras (b2 b3 #4 b6 b7, #3 #6 #7 en menor)

const ROOT = '(?:Sol|SOL|Do|DO|Re|RE|Mi|MI|Fa|FA|La|LA|Si|SI|[A-G])(?:#|b|♯|♭)?';
const SUF = '(?:maj|min|m|M|dim|aug|sus|add|no|alt|°|ø|\\+|-|\\d{1,2}|#|b|♯|♭|/\\d{1,2}|\\([^()]*\\))*';
const CHORD_RE = new RegExp(`^(${ROOT})(${SUF})(?:/(${ROOT}))?$`);
const NC_RE = /^N\.?C\.?$/i;
export const isChord = (s) => CHORD_RE.test(s) || NC_RE.test(s);

function rootInfo(r) {
  const acc = r.length > 1 && /[#b♯♭]$/.test(r) ? r.slice(-1) : '';
  const base = r.slice(0, r.length - acc.length);
  const es = base.length > 1;
  const letter = es ? SOLF[base[0] + base.slice(1).toLowerCase()] : base;
  return { pc: (NAT[letter] + (acc === '#' || acc === '♯' ? 1 : acc ? 11 : 0)) % 12, es, caps: es && base === base.toUpperCase() };
}

// nombre en inglés de una nota, escrito como se acostumbra en la tonalidad `key` ({ pc, minor })
function spell(pc, key) {
  if (!key) return MIXED[pc];
  const tonic = (key.minor ? TONIC_MIN : TONIC_MAJ)[key.pc];
  const letter = LET[(LET.indexOf(tonic[0]) + STEP[(pc - key.pc + 12) % 12]) % 7];
  const d = ((pc - NAT[letter] + 18) % 12) - 6;
  const name = letter + (d === 1 ? '#' : d === -1 ? 'b' : '');
  if (Math.abs(d) <= 1 && !/^(E#|B#|Cb|Fb)$/.test(name)) return name;
  return (/b/.test(tonic) || (key.minor ? [0, 2, 5, 7] : [5]).includes(key.pc) ? FLAT : SHARP)[pc];
}
const styled = (en, i) => (i.es ? (i.caps ? ES[en[0]].toUpperCase() : ES[en[0]]) + en.slice(1) : en);

// Am, +2, tonalidad destino → Bm. Lo que no es acorde se queda igual. Respeta Do/Re/Mi si venía así.
export function transposeChord(name, n, key = null) {
  const c = CHORD_RE.exec(name);
  const s = ((n % 12) + 12) % 12;
  if (!c || !s) return name;
  const t = (r) => { const i = rootInfo(r); return styled(spell((i.pc + s) % 12, key), i); };
  return t(c[1]) + c[2] + (c[3] ? '/' + t(c[3]) : '');
}

// Am → Lam, F#m7/C# → Fa#m7/Do# (solo para mostrar)
export function toSpanish(name) {
  const c = CHORD_RE.exec(name);
  if (!c) return name;
  const t = (r) => (rootInfo(r).es ? r : ES[r[0]] + r.slice(1));
  return t(c[1]) + c[2] + (c[3] ? '/' + t(c[3]) : '');
}

const quality = (suf) => (/^(dim|°|ø|m7b5|m7\(b5\))/.test(suf) ? 'd' : /^(m(?!aj)|min|-)/.test(suf) ? 'm' : 'M');

export function parseKey(s) {
  if (!s) return null;
  const c = CHORD_RE.exec(String(s).trim().replace(/\s*(menor|minor)$/i, 'm').replace(/\s*(mayor|major)$/i, ''));
  return c ? { pc: rootInfo(c[1]).pc, minor: quality(c[2]) === 'm' } : null;
}
export const keyName = (k) => (k.minor ? TONIC_MIN : TONIC_MAJ)[k.pc] + (k.minor ? 'm' : '');
const shiftKey = (k, n) => k && { pc: (((k.pc + n) % 12) + 12) % 12, minor: k.minor };

// Adivina la tonalidad por los acordes: la escala mayor que más acordes explica (+ cómo empieza y termina).
const DIA = { 0: 'M', 2: 'm', 4: 'm', 5: 'M', 7: 'M', 9: 'm', 11: 'd' };
export function guessKey(names) {
  const cs = [];
  for (const n of names) { const c = CHORD_RE.exec(n); if (c) cs.push({ pc: rootInfo(c[1]).pc, q: quality(c[2]) }); }
  if (!cs.length) return null;
  const ends = [cs[0], cs[cs.length - 1]];
  let best = 0, bs = -1;
  for (let k = 0; k < 12; k++) {
    let s = 0;
    for (const c of cs) { const w = DIA[(c.pc - k + 12) % 12]; s += w === c.q ? 1 : w ? 0.25 : 0; }
    for (const c of ends) if ((c.pc === k && c.q === 'M') || (c.pc === (k + 9) % 12 && c.q === 'm')) s += 0.5;
    if (s > bs) { bs = s; best = k; }
  }
  const vi = (c) => c.pc === (best + 9) % 12 && c.q === 'm';
  const minor = !(cs[0].pc === best && cs[0].q === 'M') && (vi(cs[0]) || vi(cs[cs.length - 1]));
  return minor ? { pc: (best + 9) % 12, minor: true } : { pc: best, minor: false };
}

function diatonic(k) {
  const n = (d, q) => spell((k.pc + d) % 12, k) + q;
  return k.minor ? [n(0, 'm'), n(3, ''), n(5, 'm'), n(7, 'm'), n(7, ''), n(8, ''), n(10, '')]
    : [n(0, ''), n(2, 'm'), n(4, 'm'), n(5, ''), n(7, ''), n(9, 'm')];
}

// ───────────────────────── ChordPro ─────────────────────────
const DIR_RE = /^\s*\{\s*([A-Za-z_]+)\s*(?::\s*(.*?))?\s*\}\s*$/;
const HEAD_RE = /^\s*(intro|verso|estrofa|pre-?coro|coro|estribillo|puente|interludio|instrumental|solo|final|outro|verse|pre-?chorus|chorus|bridge|refr[aá]n|ending)(\s+\d+)?\s*:?\s*(\([^)]*\))?\s*$/i;
const BRACKET_LINE = /^\s*\[([^\]]+)\]\s*$/;
const isHeader = (raw) => { const h = BRACKET_LINE.exec(raw); return h ? !isChord(h[1].trim()) : HEAD_RE.test(raw); };

// Marca de tiempo al inicio del renglón, como en las letras sincronizadas (LRC): [01:23.45]Hoy vuelvo a casa
const TIME_RE = /^\s*\[(\d{1,3}):(\d{1,2}(?:[.:]\d{1,3})?)\]/;
const fmtMark = (t) => { const c = Math.max(0, Math.round(t * 100)); return `[${String(Math.floor(c / 6000)).padStart(2, '0')}:${((c % 6000) / 100).toFixed(2).padStart(5, '0')}]`; };

export function splitLine(raw) {
  const tm = TIME_RE.exec(raw), time = tm ? tm[1] * 60 + +tm[2].replace(':', '.') : null;
  if (tm) raw = raw.slice(tm[0].length);
  const chords = [], re = /\[([^\]]*)\]/g;
  let text = '', i = 0, m;
  while ((m = re.exec(raw))) { text += raw.slice(i, m.index); chords.push({ at: text.length, name: m[1].trim() }); i = re.lastIndex; }
  return { text: text + raw.slice(i), chords, time };
}
export function joinLine(text, chords, time = null) {
  const cs = chords.map((c, k) => ({ ...c, k })).sort((a, b) => a.at - b.at || a.k - b.k);
  let s = time == null ? '' : fmtMark(time), i = 0;
  for (const c of cs) { s += text.slice(i, c.at) + '[' + c.name + ']'; i = Math.max(i, c.at); }
  return s + text.slice(i);
}

export function parseSong(text) {
  const meta = { title: '', artist: '', key: '', capo: 0 }, items = [];
  let sec = null;
  String(text || '').split('\n').forEach((raw, ln) => {
    const d = DIR_RE.exec(raw);
    if (d) {
      const k = d[1].toLowerCase(), v = (d[2] || '').trim();
      if (k === 'title' || k === 't') meta.title = v;
      else if (k === 'subtitle' || k === 'st' || k === 'artist') meta.artist = v;
      else if (k === 'key') meta.key = v;
      else if (k === 'capo') meta.capo = Math.max(0, Math.min(11, parseInt(v, 10) || 0));
      else if (k === 'soc' || k === 'start_of_chorus') { sec = 'ch'; items.push({ t: 'head', ln, text: v || 'Coro', sec }); }
      else if (k === 'sob' || k === 'start_of_bridge') { sec = 'br'; items.push({ t: 'head', ln, text: v || 'Puente' }); }
      else if (k === 'sov' || k === 'start_of_verse') { sec = 've'; if (v) items.push({ t: 'head', ln, text: v }); }
      else if (/^(eoc|eov|eob|end_of_\w+)$/.test(k)) sec = null;
      else if (/^(c|ci|comment|comment_italic|highlight)$/.test(k)) items.push({ t: 'note', ln, text: v });
      return;
    }
    if (/^\s*#/.test(raw)) return;
    if (!raw.replace(TIME_RE, '').trim()) { items.push({ t: 'gap', ln }); return; }
    if (isHeader(raw)) { items.push({ t: 'head', ln, text: (BRACKET_LINE.exec(raw)?.[1] ?? raw).trim().replace(/:$/, '') }); return; }
    const { text: tx, chords, time } = splitLine(raw);
    items.push({ t: 'lyr', ln, text: tx, chords, time, sec, only: chords.length > 0 && /^[\s|/.\-x×\d()%:]*$/i.test(tx) });
  });
  return { meta, items };
}

const chordsOf = (text) => [...String(text).matchAll(/\[([^\]]*)\]/g)].map((m) => m[1].trim());

// Reescribe todos los acordes n semitonos (y el {key:} si hay). n múltiplo de 12 → el mismo texto.
export function transposeSong(text, n, key = null) {
  n = ((n % 12) + 12) % 12;
  if (!n) return text;
  const base = key || parseKey(parseSong(text).meta.key) || guessKey(chordsOf(text));
  const tk = shiftKey(base, n);
  return text.split('\n').map((raw) => {
    const d = DIR_RE.exec(raw);
    if (d) {
      const k = /^key$/i.test(d[1]) && parseKey(d[2]);
      return k ? raw.replace(d[2], CHORD_RE.test(d[2].trim()) ? transposeChord(d[2].trim(), n, shiftKey(k, n)) : keyName(shiftKey(k, n))) : raw;
    }
    if (/^\s*#/.test(raw) || isHeader(raw)) return raw;
    return raw.replace(/\[([^\]]*)\]/g, (m, c) => '[' + transposeChord(c.trim(), n, tk) + ']');
  }).join('\n');
}

// ── "acordes arriba de la letra" (como en las páginas de acordes) → ChordPro ──
const FILL_RE = /^(\|+|\/+|-+|%|\.{2,}|…|[x×]\d+|\([x×]?\d+[x×]?\)|\d+[x×])$/i;
function chordLine(line) {
  const toks = [...line.matchAll(/\S+/g)].map((m) => ({ at: m.index, raw: m[0] }));
  if (!toks.length) return null;
  let label = null;
  const j = toks.slice(0, 3).findIndex((t) => /:$/.test(t.raw));
  if (j >= 0 && toks.length > j + 1) label = toks.splice(0, j + 1).map((t) => t.raw).join(' ').slice(0, -1);
  else if (toks.length > 1 && HEAD_RE.test(toks[0].raw)) label = toks.shift().raw;
  let n = 0;
  for (const t of toks) {
    const inner = t.raw.replace(/^\((.+)\)$/, '$1');
    if (isChord(inner)) { t.chord = inner; t.col = t.at + (inner !== t.raw ? 1 : 0); n++; } else if (!FILL_RE.test(t.raw)) return null;
  }
  return n ? { label, toks } : null;
}
export const hasChordLines = (text) => String(text).replace(/\r/g, '').split('\n').some((l) => chordLine(l.replace(/\t/g, '    ')));

function merge(lyr, toks) {
  let s = lyr, tail = '';
  const cs = toks.filter((t) => t.chord);
  for (let j = cs.length - 1; j >= 0; j--) {
    let p = cs[j].col;
    const tag = '[' + cs[j].chord + ']';
    if (p >= lyr.length) { tail = ' ' + tag + tail; continue; }       // acorde después del final de la línea
    if (lyr[p] === ' ' && lyr[p + 1] && lyr[p + 1] !== ' ') p++;       // cayó en el espacio justo antes de una palabra
    s = s.slice(0, p) + tag + s.slice(p);
  }
  return s + tail;
}
function chordsOnly(toks) {
  let s = '', end = -1;
  for (const t of toks) {
    s += (end < 0 ? '' : ' '.repeat(Math.max(1, t.at - end))) + (t.chord ? '[' + t.chord + ']' : t.raw);
    end = t.at + t.raw.length;
  }
  return s;
}
export function toChordPro(src) {
  const lines = String(src).replace(/\r\n?/g, '\n').replace(/\t/g, '    ').replace(/\u00a0/g, ' ').split('\n').map((l) => l.replace(/\s+$/, ''));
  const out = [];
  for (let i = 0; i < lines.length; i++) {
    const cl = chordLine(lines[i]);
    if (!cl) { out.push(lines[i]); continue; }
    if (cl.label) out.push('[' + cl.label + ']');
    const nx = lines[i + 1] ?? '';
    if (nx.trim() && !chordLine(nx) && !/^\s*[{#]/.test(nx) && !/\[[^\]]*\]/.test(nx) && !isHeader(nx)) { out.push(merge(nx, cl.toks)); i++; }
    else out.push(chordsOnly(cl.toks));
  }
  return out.join('\n');
}

function setDirective(text, name, value) {
  const lines = text.split('\n');
  const re = new RegExp(`^\\s*\\{\\s*${name}\\s*[:}]`, 'i');
  const i = lines.findIndex((l) => re.test(l));
  if (value == null) { if (i >= 0) lines.splice(i, 1); } else if (i >= 0) lines[i] = `{${name}: ${value}}`;
  else {
    let at = 0;
    while (at < lines.length && /^\s*\{\s*(title|t|subtitle|st|artist|key)\b/i.test(lines[at])) at++;
    lines.splice(at, 0, `{${name}: ${value}}`);
  }
  return lines.join('\n');
}

// Canción de ejemplo para la simulación (letra original escrita para Room 99).
export const SAMPLE = `{title: Cuarto 99}
{artist: Canción de prueba}
{key: Am}

[Intro]
[Am]   [F]   [C]   [G]

[Verso 1]
[Am]Dejo la ventana a[F]bierta por la noche
[C]para que la luna [G]sepa regresar,
[Am]cuento las canciones [F]que dejé a medias
y [C]todas me piden [E]volver a empezar.

{soc: Coro}
[F]Suena, cuarto [G]mío, suena,
[C]que la madru[G/B]gada es [Am]nuestra,
[F]una voz y seis [G]cuer[G/B]das
[E7]bastan para volver a em[Am]pezar.
{eoc}

[Verso 2]
[Am]Me pongo los audí[F]fonos, cierro los ojos,
[C]capa sobre capa [G]crece la canción,
[Am]si me tiembla el pulso, [F]que se quede grabado:
[C]también la duda [E]tiene su razón.

{c: Repite el coro}

[Final]
[Am]   [F]   [E7]   [Am]   (x2)`;

// ───────────────────────── panel ─────────────────────────
const LS_UI = 'room99.letra.ui', LS_TEXT = 'room99.letra.texto';
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const clean = (v) => String(v).replace(/[[\]{}\r\n]/g, '').trim().slice(0, 16);
const MINUS = '−';

const WIDE = 590;
let ui = { open: false, es: false, auto: false, speed: 3, face: 'sheet' };
try { Object.assign(ui, JSON.parse(localStorage.getItem(LS_UI) || '{}')); } catch (_) { /* nada */ }
if (!ui.v) Object.assign(ui, { v: 2, w: WIDE, fs: 22, chords: true, tune: false });
if (ui.follow === undefined) ui.follow = true;   // medidas del cuaderno (antes era un panel)
const saveUi = () => { try { localStorage.setItem(LS_UI, JSON.stringify(ui)); } catch (_) { /* nada */ } };

const S = {
  text: '', song: parseSong(''), items: new Map(), mode: 'ver', pend: 0,
  local: false, dirty: false, saveT: 0, undo: [], snap: null, sug: null, sugKey: null, playing: false, recording: false, shut: false,
  pos: 0, at: 0, tl: [], rate: 0.08, cur: -1, mk: -1, one: false, hold: 0, sure: false,   // marcador: ver "el marcador"
};
let P = null, pop = null;

const TEMPLATE = `
<div class="lyr-grip" title="Arrastra para cambiar el ancho · doble clic: ancho normal"></div>
<div class="lyr-rings"></div>
<div class="lyr-page">
<header class="lyr-h">
  <b>Letra</b>
  <div class="lyr-tv">
    <button type="button" data-a="fs-" title="Letra más chica">A${MINUS}</button><button type="button" data-a="fs+" title="Letra más grande">A+</button>
    <button type="button" data-a="chords" title="Mostrar u ocultar los acordes">Acordes</button>
    <button type="button" data-a="tune" data-v="capo" title="Capo, tono y nombres de los acordes">Capo 0</button>
    <button type="button" data-a="auto" title="La letra baja sola mientras la canción suena">Auto</button>
    <button type="button" data-mode="edit">Editar</button>
  </div>
  <div class="lyr-te">
    <button type="button" data-a="paste" title="Pega una canción copiada de una página de acordes">Pegar de internet</button>
    <button type="button" data-a="undo">Deshacer</button>
    <button type="button" class="on" data-mode="ver">Listo</button>
  </div>
  <div class="lyr-tm">
    <button type="button" data-a="mkclear">Borrar marcas</button>
    <button type="button" class="on" data-mode="ver">Listo</button>
  </div>
  <button type="button" class="lyr-x" data-a="close" title="Cerrar el cuaderno (Y)">×</button>
</header>
<div class="lyr-tools lyr-tune">
  <span class="lg" title="Cejilla: muestra las posiciones para tocar con capo"><small>Capo</small><button type="button" data-a="capo-">${MINUS}</button><span class="lv" data-v="capon">0</span><button type="button" data-a="capo+">+</button></span>
  <span class="lg" title="Transportar: se ve al momento y solo se guarda si confirmas"><small>Tono</small><button type="button" data-a="tr-">${MINUS}1</button><span class="lv" data-v="key">–</span><button type="button" data-a="tr+">+1</button></span>
  <button type="button" data-a="es" title="Nombres en español (solo cambia cómo se ven)">Do Re Mi</button>
</div>
<div class="lyr-tools lyr-speed">
  <span class="lg"><small>Qué tan rápido baja</small><button type="button" data-a="sp-">${MINUS}</button><span class="lv" data-v="speed">3</span><button type="button" data-a="sp+">+</button></span>
</div>
<div class="lyr-tools lyr-face"><span class="lg"><button type="button" data-face="sheet">Sobre la letra</button><button type="button" data-face="text">Texto</button></span></div>
<div class="lyr-tools lyr-markbar">
  <button type="button" class="on" data-a="mktap" data-v="mkbtn">Marcar</button><span data-v="mktxt"></span>
  <button type="button" data-a="mkback" title="Vuelve al renglón anterior (Retroceso)">Atrás</button>
</div>
<div class="lyr-pend" hidden><span data-v="pend"></span><button type="button" class="pri" data-a="trsave">Guardar en la letra</button><button type="button" data-a="trcancel">Volver</button></div>
<div class="lyr-body">
  <div class="lyr-sheet"></div>
  <textarea class="lyr-ta" spellcheck="false" placeholder="Escribe la letra con los acordes entre corchetes, justo antes de la sílaba:&#10;[Am]Hoy [F]vuelvo a [C]casa&#10;&#10;O copia una canción de una página de acordes (acordes arriba de la letra) y pégala aquí con Ctrl+V: los acordes se acomodan solos."></textarea>
  <div class="lyr-mark" hidden></div>
</div>
<div class="lyr-dock"></div>
<div class="lyr-hint"></div>
<div class="lyr-foot" hidden><span data-v="foot"></span><button type="button" data-a="mark" data-v="footbtn"></button></div>
</div>`;

/**
 * Crea el panel de letra. Llamar una vez, después de que exista el DOM de index.html.
 *   button   botón que lo abre y cierra
 *   shortcut tecla para abrir/cerrar (no funciona mientras escribes). Por defecto "t"
 */
export function initLyrics({ button, shortcut = 't' } = {}) {
  if (P) return api;
  const root = document.createElement('aside');
  root.className = 'lyr m-ver';
  root.setAttribute('aria-label', 'Letra y acordes');
  root.innerHTML = TEMPLATE;
  document.body.insertBefore(root, document.querySelector('.toasts'));
  const q = (s) => root.querySelector(s);
  P = { root, sheet: q('.lyr-sheet'), ta: q('.lyr-ta'), body: q('.lyr-body'), mark: q('.lyr-mark'), dock: q('.lyr-dock'), grip: q('.lyr-grip') };
  P.btn = button;
  if (P.btn) P.btn.addEventListener('click', () => openLyrics());

  root.addEventListener('click', onToolClick);
  P.sheet.addEventListener('pointerdown', onSheetDown);
  P.sheet.addEventListener('mousedown', (e) => { if (S.mode === 'edit') e.preventDefault(); });   // sin selección de texto
  P.sheet.addEventListener('pointermove', onSheetHover);
  P.sheet.addEventListener('pointerleave', () => { if (!pop) hideMark(); });
  P.sheet.addEventListener('scroll', () => { if (pop) closePop(); }, { passive: true });
  P.sheet.addEventListener('click', onSheetClick);
  new ResizeObserver(() => { S.cur = -2; follow(); }).observe(P.sheet);   // otro ancho: medir de nuevo el renglón resaltado
  P.sheet.addEventListener('wheel', () => { S.hold = performance.now() + 4000; }, { passive: true });   // si la mueves tú, espera antes de seguir
  P.ta.addEventListener('input', () => { S.text = P.ta.value; S.dirty = true; scheduleSave(); });
  P.ta.addEventListener('paste', onPaste);
  P.dock.addEventListener('mousedown', (e) => { if (e.target.closest('button')) e.preventDefault(); });   // el cursor se queda en el texto
  P.dock.addEventListener('click', (e) => { const b = e.target.closest('[data-ch]'); if (b) insertAtCursor('[' + b.dataset.ch + ']'); });
  P.dock.addEventListener('keydown', (e) => {
    if (e.key !== 'Enter' || !e.target.matches('input')) return;
    e.preventDefault();
    const v = clean(e.target.value);
    if (v) { e.target.value = ''; insertAtCursor('[' + v + ']'); }
  });
  P.grip.addEventListener('pointerdown', onGripDown);
  P.grip.addEventListener('dblclick', () => { setWidth(WIDE); saveUi(); });

  const key = String(shortcut || '').toLowerCase();
  addEventListener('keydown', (e) => {
    const tg = e.target;
    if (tg && (tg.isContentEditable || /^(INPUT|TEXTAREA|SELECT)$/.test(tg.tagName))) return;
    if ((e.ctrlKey || e.metaKey) && !e.altKey && e.key.toLowerCase() === 'z' && ui.open && S.mode === 'edit' && ui.face === 'sheet') { e.preventDefault(); undo(); return; }
    if (e.ctrlKey || e.metaKey || e.altKey || e.repeat || !key) return;
    if (e.key.toLowerCase() === key) { e.preventDefault(); openLyrics(); }
  });
  addEventListener('keydown', onMarkKey, true);   // antes que los atajos de app.js: al marcar, Espacio marca
  addEventListener('pagehide', flush);
  on('tick', (t) => {
    const p = !!(t && t.playing), r = !!(t && t.recording);
    S.pos = Math.max(0, +(t && t.position) || 0);
    S.at = performance.now();
    if (p !== S.playing) { S.playing = p; autoLoop(); paintMark(); }
    follow();
    if (r === S.recording) return;
    S.recording = r;
    paintMark();
    if (r && !ui.open && !S.shut && S.text.trim()) openLyrics(true);   // al grabar se abre solo, salvo que ya lo hayas cerrado tú
  });
  on('lyrics', (m) => { if (m && typeof m.text === 'string') { S.local = false; useText(m.text); } });   // el motor abrió otra sesión

  setWidth(ui.w);
  setSize();
  document.body.classList.toggle('nb', ui.open);
  if (P.btn) P.btn.classList.toggle('on', ui.open);
  render();
  reloadLyrics();
  return api;
}

/** Abre (true), cierra (false) o alterna (sin argumento) el panel. */
export function openLyrics(v = !ui.open) {
  if (!P) return;
  ui.open = !!v;
  S.shut = !ui.open;
  saveUi();
  document.body.classList.toggle('nb', ui.open);
  if (P.btn) { P.btn.classList.toggle('on', ui.open); P.btn.setAttribute('aria-pressed', String(ui.open)); }
  if (!ui.open) { closePop(); flush(); if (S.mode === 'mark') setMode('ver'); }
  S.cur = -2;
  follow();
  autoLoop();
}

/**
 * La tonalidad detectada (ui/key.js) avisa aquí qué acordes sugerir en la paleta.
 *   setSuggestedChords(['Am','Dm','Em','F','G','C'], 'Am')   · null para volver a los de la canción
 * La tonalidad (opcional) también decide si los acordes transportados se escriben con # o con b.
 */
export function setSuggestedChords(chords, key = null) {
  S.sug = Array.isArray(chords) ? chords.filter((c) => typeof c === 'string' && c.trim()).map((c) => c.trim()) : null;
  S.sugKey = parseKey(key) || (S.sug && S.sug.length ? guessKey(S.sug) : null);
  if (P) render();
}

/** Vuelve a leer la letra del motor (por ejemplo, al abrir otra sesión). */
export async function reloadLyrics() {
  clearTimeout(S.saveT);
  S.dirty = false;
  let text = null;
  if (!S.local) {
    const r = await Promise.race([call('getLyrics').catch(() => undefined), new Promise((ok) => setTimeout(() => ok(undefined), 2500))]);
    if (r === undefined) {
      S.local = true;
      console.warn('Room 99: el motor no tiene getLyrics; la letra se guarda en este equipo (localStorage).');
    } else text = r && typeof r.text === 'string' ? r.text : '';
  }
  if (S.local) {
    text = localStorage.getItem(LS_TEXT);
    if (text == null) text = SAMPLE;
  }
  useText(text);
}

function useText(text) {
  clearTimeout(S.saveT);
  S.dirty = false;
  S.text = String(text).replace(/\r\n?/g, '\n');
  S.undo = [];
  S.pend = 0;
  if (P) { P.ta.value = S.text; render(); }
}

export const api = { open: openLyrics, setSuggestedChords, reload: reloadLyrics, flush: () => flush() };

// ── guardar ──
function scheduleSave() { clearTimeout(S.saveT); S.saveT = setTimeout(flush, 1000); }
function flush() {
  clearTimeout(S.saveT);
  S.saveT = 0;
  if (!S.dirty) return;
  S.dirty = false;
  if (S.local) { try { localStorage.setItem(LS_TEXT, S.text); } catch (e) { console.error(e); } return; }
  call('setLyrics', S.text).then(() => lyricsChanged(S.text)).catch((e) => { console.error(e); S.dirty = true; toast('No se pudo guardar la letra', 'error'); });
}
function setText(t, pushUndo = true) {
  if (t === S.text) return;
  if (pushUndo) { S.undo.push(S.text); if (S.undo.length > 80) S.undo.shift(); }
  S.text = t;
  S.dirty = true;
  scheduleSave();
  if (P.ta.value !== t) P.ta.value = t;
  render();
}
function undo() {
  if (!S.undo.length) { toast('No hay nada que deshacer'); return; }
  setText(S.undo.pop(), false);
}

// ── modos ──
function setMode(m) {
  if (m === S.mode) return;
  if (S.mode === 'edit' && ui.face === 'text') leaveText();
  if (S.mode === 'mark') leaveText();   // toda la pasada de marcas se deshace de un jalón
  S.mode = m;
  if (m === 'mark') { S.snap = S.text; startMarks(); }
  closePop();
  if (m === 'edit' && !S.text.trim()) { ui.face = 'text'; saveUi(); }
  if (m === 'edit' && ui.face === 'text') enterText();
  render();
  autoLoop();
}
function setFace(f) {
  if (f === ui.face) return;
  if (ui.face === 'text') leaveText();
  ui.face = f;
  saveUi();
  closePop();
  if (f === 'text') enterText();
  render();
}
function enterText() { S.snap = S.text; P.ta.value = S.text; requestAnimationFrame(() => P.ta.focus({ preventScroll: true })); }
function leaveText() {
  if (S.snap != null && S.snap !== S.text) { S.undo.push(S.snap); flush(); }
  S.snap = null;
}

function onToolClick(e) {
  const b = e.target.closest('button');
  if (!b || !P.root.contains(b)) return;
  if (b.dataset.mode) return setMode(b.dataset.mode);
  if (b.dataset.face) return setFace(b.dataset.face);
  const capo = S.song.meta.capo || 0;
  switch (b.dataset.a) {
    case 'close': openLyrics(false); break;
    case 'fs-': case 'fs+':
      ui.fs = clamp(ui.fs + (b.dataset.a === 'fs+' ? 2 : -2), 16, 48);
      setSize();
      S.cur = -2;
      follow();
      saveUi();
      break;
    case 'tr-': case 'tr+': S.pend = clamp(S.pend + (b.dataset.a === 'tr+' ? 1 : -1), -11, 11); render(); break;
    case 'trcancel': S.pend = 0; render(); break;
    case 'trsave': {
      const k = songKey(), n = S.pend, t = transposeSong(S.text, n, k);
      S.pend = 0;
      setText(t);
      toast(k ? `Acordes guardados en ${shown(keyName(shiftKey(k, n)))}` : 'Acordes transportados');
      break;
    }
    case 'capo-': case 'capo+': {
      const c = clamp(capo + (b.dataset.a === 'capo+' ? 1 : -1), 0, 11);
      if (c !== capo) setText(setDirective(S.text, 'capo', c ? String(c) : null));
      break;
    }
    case 'es': ui.es = !ui.es; saveUi(); render(); break;
    case 'chords': ui.chords = !ui.chords; saveUi(); paintChrome(); break;
    case 'tune': ui.tune = !ui.tune; saveUi(); paintChrome(); break;
    case 'auto': if (S.tl.length) ui.follow = !ui.follow; else ui.auto = !ui.auto; S.hold = 0; S.cur = -2; saveUi(); follow(); paintChrome(); autoLoop(); break;
    case 'sp-': case 'sp+': ui.speed = clamp(ui.speed + (b.dataset.a === 'sp+' ? 1 : -1), 1, 10); saveUi(); paintChrome(); break;
    case 'mark': setMode('mark'); break;
    case 'mktap': markTap(); break;
    case 'mkback': markBack(); break;
    case 'mkclear':
      if (!S.sure) { S.sure = true; b.textContent = '¿Borrar todas?'; break; }
      setText(S.text.split('\n').map((l) => l.replace(TIME_RE, '')).join('\n'), false);
      startMarks();
      render();
      break;
    case 'paste': pasteFromWeb(); break;
    case 'undo': undo(); break;
    default:
  }
}

// ── pintar ──
const shown = (c) => (ui.es ? toSpanish(c) : c);
function songKey() {
  return parseKey(S.song.meta.key) || S.sugKey || guessKey(S.song.items.flatMap((it) => (it.t === 'lyr' ? it.chords.map((c) => c.name) : [])));
}
// En Ver: transporte pendiente menos la cejilla. En Editar: los acordes tal como están guardados.
function shower() {
  const n = S.mode !== 'edit' ? S.pend - (S.song.meta.capo || 0) : 0;
  const k = shiftKey(songKey(), n);
  return (c) => {
    if (c[0] === '*') return c.slice(1);
    return shown(n ? transposeChord(c, n, k) : c);
  };
}
function palette() {
  const k = songKey();
  const base = S.sug && S.sug.length ? S.sug : k ? diatonic(k) : ['C', 'Dm', 'Em', 'F', 'G', 'Am'];
  const used = S.song.items.flatMap((it) => (it.t === 'lyr' ? it.chords.map((c) => c.name) : []));
  const out = [];
  for (const c of [...base, ...used]) if (c && isChord(c) && !out.includes(c) && out.length < 16) out.push(c);
  return out;
}

function paintChrome() {
  const R = P.root, m = S.song.meta, k = songKey(), capo = m.capo || 0;
  R.classList.toggle('m-ver', S.mode === 'ver');
  R.classList.toggle('m-edit', S.mode === 'edit');
  R.classList.toggle('m-mark', S.mode === 'mark');
  R.classList.toggle('f-text', ui.face === 'text');
  R.classList.toggle('noch', !ui.chords);
  R.classList.toggle('tune', ui.tune);
  R.classList.toggle('auto', ui.auto && !S.tl.length);   // con marcas no hace falta la velocidad
  R.classList.toggle('timed', S.tl.length > 0);
  const set = (v, t) => { const el = R.querySelector(`[data-v="${v}"]`); if (el) el.textContent = t; };
  set('key', k ? shown(keyName(shiftKey(k, S.pend))) : '–');
  set('capo', 'Capo ' + capo);
  set('capon', String(capo));
  set('speed', String(ui.speed));
  for (const b of R.querySelectorAll('[data-face]')) b.classList.toggle('on', b.dataset.face === ui.face);
  for (const k of ['es', 'chords', 'tune']) R.querySelector(`[data-a="${k}"]`).classList.toggle('on', ui[k]);
  R.querySelector('[data-a="auto"]').classList.toggle('on', S.tl.length ? ui.follow : ui.auto);
  paintMark();
  R.querySelector('[data-a="undo"]').disabled = !S.undo.length;
  const pend = R.querySelector('.lyr-pend');
  pend.hidden = !S.pend;
  if (S.pend) {
    const sg = (S.pend > 0 ? '+' : MINUS) + Math.abs(S.pend);
    set('pend', k ? `Vista ${sg}: ${shown(keyName(k))} → ${shown(keyName(shiftKey(k, S.pend)))}` : `Vista ${sg} semitonos`);
  }
  const hint = R.querySelector('.lyr-hint');
  if (S.mode !== 'edit') {
    hint.textContent = S.mode === 'ver' && capo && k ? `Capo ${capo}: tocas como ${shown(keyName(shiftKey(k, S.pend - capo)))} y suena en ${shown(keyName(shiftKey(k, S.pend)))}.` : '';
  } else {
    hint.textContent = ui.face === 'text'
      ? 'El acorde va entre corchetes justo antes de la sílaba: [Am]Hoy. Ctrl+V acomoda solos los acordes copiados de internet.' + (S.tl.length ? ' Los [00:12.50] son tus marcas de tiempo.' : '')
      : 'Toca una letra para ponerle acorde. Toca un acorde para cambiarlo o quitarlo; arrástralo para moverlo.';
  }
}

function render() {
  if (!P) return;
  S.song = parseSong(S.text);
  S.items = new Map(S.song.items.filter((i) => i.t === 'lyr').map((i) => [i.ln, i]));
  readMarks();
  paintChrome();
  hideMark();
  if (S.mode === 'edit' && ui.face === 'text') { renderDock(); return; }
  const show = shower();
  let h = '', gap = true;
  for (const it of S.song.items) {
    if (it.t === 'gap') { if (!gap) h += '<div class="ll gap"></div>'; gap = true; continue; }
    gap = false;
    if (it.t === 'head') h += `<div class="lh${it.sec === 'ch' ? ' ch' : ''}"><span>${esc(it.text)}</span></div>`;
    else if (it.t === 'note') h += `<div class="lnote">${esc(it.text)}</div>`;
    else h += `<div class="ll${it.only ? ' co' : it.chords.length ? ' hc' : ''}${it.sec === 'ch' ? ' ch' : ''}${it.time != null ? ' tm' : ''}" data-ln="${it.ln}"${it.time != null ? ` data-t="${fmtTime(fromSong(it.time))}"` : ''}>${it.only ? onlyHtml(it, show) : lineHtml(it, show)}</div>`;
  }
  P.sheet.innerHTML = h || `<div class="lyr-empty"><b>Todavía no hay letra</b><span>Toca <em>Editar</em> para escribirla, o cópiala de una página de acordes y pégala.</span></div>`;
  S.cur = -2;
  follow();
}

// Una línea: cada palabra en un bloque que no se parte; cada acorde en una pieza (acorde arriba, sílaba abajo).
function lineHtml(it, show) {
  const { text, chords } = it, L = text.length, byAt = new Map();
  chords.forEach((c, k) => { if (!c.name) return; const a = Math.min(c.at, L); if (!byAt.has(a)) byAt.set(a, []); byAt.get(a).push(k); });
  const cuts = new Set([0, L, ...byAt.keys()]);
  for (let i = 1; i < L; i++) if ((text[i] === ' ') !== (text[i - 1] === ' ')) cuts.add(i);
  const pts = [...cuts].sort((a, b) => a - b);
  const chordB = (k) => `<b class="lc" data-c="${k}">${esc(show(chords[k].name))}</b>`;
  let html = '', word = '';
  const flush = () => { if (word) html += `<span class="lw">${word}</span>`; word = ''; };
  for (let j = 0; j < pts.length; j++) {
    const a = pts[j], seg = text.slice(a, pts[j + 1] ?? a), ks = byAt.get(a) || [];
    const sp = seg[0] === ' ';
    if (sp && !ks.length) { flush(); html += `<span class="lp" data-i="${a}">${seg}</span>`; continue; }
    let p = '';
    ks.forEach((k, n) => {
      const last = n === ks.length - 1;
      p += `<span class="lp k" data-i="${a}">${chordB(k)}${!last || !seg ? '\u200b' : sp ? '\u00a0' : esc(seg)}</span>`;
    });
    if (!ks.length && seg) p = `<span class="lp" data-i="${a}">${esc(seg)}</span>`;
    if (sp) { flush(); html += `<span class="lw">${p}</span>`; } else word += p;
  }
  flush();
  return html;
}
function onlyHtml(it, show) {
  const cs = it.chords.map((c, k) => ({ ...c, k })).sort((a, b) => a.at - b.at || a.k - b.k);
  let html = '', i = 0;
  for (const c of cs) {
    const between = it.text.slice(i, c.at).trim();
    if (between) html += `<i class="lx">${esc(between)}</i>`;
    if (c.name) html += `<b class="lc" data-c="${c.k}">${esc(show(c.name))}</b>`;
    i = Math.max(i, c.at);
  }
  const rest = it.text.slice(i).trim();
  return html + (rest ? `<i class="lx">${esc(rest)}</i>` : '');
}
function renderDock() {
  P.dock.innerHTML = palette().map((c) => `<button type="button" class="lyr-ch" data-ch="${esc(c)}" title="Poner [${esc(c)}] donde está el cursor">${esc(shown(c))}</button>`).join('') +
    '<input class="lyr-in" type="text" maxlength="16" spellcheck="false" placeholder="Otro acorde y Enter">';
}

// ── texto ──
function insertAtCursor(s) {
  const ta = P.ta;
  ta.focus();
  if (!document.execCommand('insertText', false, s)) {   // execCommand deja que Ctrl+Z lo deshaga
    ta.setRangeText(s, ta.selectionStart, ta.selectionEnd, 'end');
    ta.dispatchEvent(new Event('input'));
  }
}
function onPaste(e) {
  const t = e.clipboardData && e.clipboardData.getData('text/plain');
  if (!t || !hasChordLines(t)) return;
  e.preventDefault();
  insertAtCursor(toChordPro(t));
  toast('Listo: los acordes quedaron encima de su sílaba');
}
async function pasteFromWeb() {
  setMode('edit');
  setFace('text');
  let t = '';
  try { t = await navigator.clipboard.readText(); } catch (_) {
    toast('Pega con Ctrl+V dentro del texto: los acordes se acomodan solos');
    P.ta.focus();
    return;
  }
  if (!t.trim()) { toast('No hay nada copiado'); return; }
  P.ta.focus();
  if (!P.ta.value.trim()) P.ta.select();
  const conv = hasChordLines(t);
  insertAtCursor(conv ? toChordPro(t) : t.replace(/\r\n?/g, '\n'));
  if (conv) toast('Listo: los acordes quedaron encima de su sílaba');
}

// ── Editar sobre la letra: tocar una letra, tocar o arrastrar un acorde ──
function boxOf(tn, o) {
  const rg = document.createRange();
  rg.setStart(tn, o);
  rg.setEnd(tn, Math.min(o + 1, tn.length));
  const r = rg.getBoundingClientRect();
  return { x: r.left, right: r.right, top: r.top, h: r.height };
}
function posRect(ll, at) {
  let lastTn = null;
  for (const lp of ll.querySelectorAll('.lp')) {
    const tn = lp.lastChild;
    if (!tn || tn.nodeType !== 3) continue;
    const i = +lp.dataset.i, n = tn.data === '\u200b' ? 0 : tn.data.length;
    if ((at >= i && at < i + n) || (!n && at === i)) return boxOf(tn, Math.max(0, at - i));
    lastTn = tn;
  }
  if (!lastTn) return null;
  const r = boxOf(lastTn, Math.max(0, lastTn.length - 1));
  return { x: r.right + 2, right: r.right + 2, top: r.top, h: r.h };
}
// ¿Qué posición del texto (línea, índice) está bajo el puntero?
function hit(x, y) {
  const t = document.elementFromPoint(x, y);
  const ll = t && t.closest('.lyr-sheet .ll');
  if (!ll || ll.classList.contains('gap')) return null;
  const ln = +ll.dataset.ln, it = S.items.get(ln);
  if (!it) return null;
  if (it.only) {
    const last = (ll.lastElementChild || ll).getBoundingClientRect();
    return { ln, at: it.text.length, x: last.right + 8, top: last.top + rowU(), h: last.height - rowU() };
  }
  const cr = document.caretRangeFromPoint ? document.caretRangeFromPoint(x, y) : null;
  let tn = cr && cr.startContainer, off = cr ? cr.startOffset : 0;
  if (tn && tn.nodeType === 3 && tn.parentElement.classList.contains('lc')) { tn = tn.parentElement.parentElement.lastChild; off = 0; }
  let at = it.text.length;
  if (tn && tn.nodeType === 3 && ll.contains(tn) && tn.parentElement.classList.contains('lp')) {
    const n = tn.data === '\u200b' ? 0 : tn.data.length;
    if (off > 0 && off <= n && x < boxOf(tn, off - 1).right) off--;   // la letra bajo el puntero, no el hueco más cercano
    at = +tn.parentElement.dataset.i + Math.min(off, n);
  }
  at = Math.min(at, it.text.length);
  if (it.text[at] === ' ' && /\S/.test(it.text[at + 1] || '') && !it.chords.some((c) => c.at === at)) at++;
  const r = posRect(ll, at);
  return r ? { ln, at, x: r.x, top: r.top, h: r.h } : null;
}
function showMark(h) {
  if (!h) { hideMark(); return; }
  const b = P.body.getBoundingClientRect(), up = rowU();
  P.mark.hidden = false;
  P.mark.style.left = Math.round(h.x - b.left - 1) + 'px';
  P.mark.style.top = Math.round(h.top - b.top - up) + 'px';
  P.mark.style.height = Math.max(8, Math.round(h.h + up)) + 'px';
}
function hideMark() { if (P) P.mark.hidden = true; }

function onSheetHover(e) {
  if (S.mode !== 'edit' || ui.face === 'text' || e.buttons || pop) return;
  if (e.target.closest('.lc')) { hideMark(); return; }
  showMark(hit(e.clientX, e.clientY));
}
function onSheetDown(e) {
  if (S.mode !== 'edit' || e.button !== 0) return;
  const ll = e.target.closest('.ll');
  if (!ll || ll.classList.contains('gap')) return;
  e.preventDefault();
  const lc = e.target.closest('.lc');
  if (lc) { dragChord(e, +ll.dataset.ln, +lc.dataset.c, lc); return; }
  const h = hit(e.clientX, e.clientY);
  if (!h) return;
  const it = S.items.get(h.ln), k = it.chords.findIndex((c) => c.at === h.at);
  if (k >= 0) chordPop(h.ln, k, e.clientX, h.top + h.h);
  else {
    const word = (it.text.slice(h.at).match(/^\S+/) || [''])[0];
    openPop(e.clientX, h.top + h.h, {
      title: word ? `Acorde sobre <b>${esc(word)}</b>` : 'Acorde al final de la línea',
      pick: (name) => editLine(h.ln, (cs) => { cs.push({ at: h.at, name }); }),
    });
  }
  showMark(h);   // la marca se queda donde irá el acorde mientras eliges
}
function chordPop(ln, k, x, y) {
  const c = S.items.get(ln).chords[k];
  openPop(x, y, {
    cur: c.name,
    title: `Cambiar <b>${esc(shown(c.name))}</b>`,
    pick: (name) => editLine(ln, (cs) => { cs[k].name = name; }),
    remove: () => editLine(ln, (cs) => { cs.splice(k, 1); }),
  });
}
function dragChord(e, ln, k, lc) {
  const x0 = e.clientX, y0 = e.clientY, sheet = P.sheet;
  let ghost = null, tgt = null;
  try { sheet.setPointerCapture(e.pointerId); } catch (_) { /* nada */ }
  const mv = (ev) => {
    if (!ghost) {
      if (Math.abs(ev.clientX - x0) + Math.abs(ev.clientY - y0) < 5) return;
      closePop();
      ghost = document.createElement('div');
      ghost.className = 'lyr-ghost';
      ghost.textContent = lc.textContent;
      document.body.appendChild(ghost);
      lc.classList.add('drag');
    }
    ghost.style.transform = `translate(${Math.round(ev.clientX - ghost.offsetWidth / 2)}px,${Math.round(ev.clientY - ghost.offsetHeight - 12)}px)`;
    tgt = hit(ev.clientX, ev.clientY);
    showMark(tgt);
  };
  const up = (ev) => {
    sheet.removeEventListener('pointermove', mv);
    sheet.removeEventListener('pointerup', up);
    sheet.removeEventListener('pointercancel', up);
    if (!ghost) { const r = lc.getBoundingClientRect(); chordPop(ln, k, r.left, r.bottom); return; }
    ghost.remove();
    lc.classList.remove('drag');
    hideMark();
    const from = S.items.get(ln).chords[k];
    if (tgt && ev.type === 'pointerup' && !(tgt.ln === ln && tgt.at === from.at)) moveChord(ln, k, tgt.ln, tgt.at);
  };
  sheet.addEventListener('pointermove', mv);
  sheet.addEventListener('pointerup', up);
  sheet.addEventListener('pointercancel', up);
}
function editLine(ln, fn) {
  const lines = S.text.split('\n'), l = splitLine(lines[ln] ?? '');
  fn(l.chords);
  lines[ln] = joinLine(l.text, l.chords, l.time);
  setText(lines.join('\n'));
}
function moveChord(ln, k, ln2, at) {
  const lines = S.text.split('\n');
  const a = splitLine(lines[ln]);
  const [c] = a.chords.splice(k, 1);
  lines[ln] = joinLine(a.text, a.chords, a.time);
  const b = splitLine(lines[ln2]);
  b.chords.push({ at, name: c.name });
  lines[ln2] = joinLine(b.text, b.chords, b.time);
  setText(lines.join('\n'));
}

// ── ventanita con la paleta de acordes ──
function openPop(x, y, o) {
  closePop();
  const pal = palette();
  const el = document.createElement('div');
  el.className = 'lyr-pop';
  el.innerHTML = `<div class="pt">${o.title}</div><div class="pg">` +
    pal.map((c) => `<button type="button" data-ch="${esc(c)}"${c === o.cur ? ' class="on"' : ''}>${esc(shown(c))}</button>`).join('') + '</div>' +
    `<div class="pf"><input type="text" maxlength="16" spellcheck="false" placeholder="Otro: F#m7, G/B…" value="${o.cur && !pal.includes(o.cur) ? esc(o.cur) : ''}"><button type="button" class="ok">Poner</button></div>` +
    (o.remove ? '<button type="button" class="rm">Quitar acorde</button>' : '');
  document.body.appendChild(el);
  const inp = el.querySelector('input');
  const done = (fn) => { closePop(); fn(); };
  const pickInput = () => { const v = clean(inp.value); if (v) done(() => o.pick(v)); else inp.focus(); };
  el.addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    if (b.dataset.ch) done(() => o.pick(b.dataset.ch));
    else if (b.classList.contains('ok')) pickInput();
    else if (b.classList.contains('rm')) done(o.remove);
  });
  inp.addEventListener('keydown', (e) => { if (e.key === 'Enter') { e.preventDefault(); pickInput(); } });
  const w = el.offsetWidth, h = el.offsetHeight;
  let top = y + 8;
  if (top + h > innerHeight - 8) top = Math.max(8, y - h - ui.fs * 2.4);
  el.style.left = Math.round(clamp(x - 24, 8, innerWidth - w - 8)) + 'px';
  el.style.top = Math.round(top) + 'px';
  const outside = (e) => { if (!el.contains(e.target)) closePop(); };
  const key = (e) => { if (e.key === 'Escape') { e.stopPropagation(); e.preventDefault(); closePop(); } };
  setTimeout(() => { if (pop && pop.el === el) document.addEventListener('pointerdown', outside, true); }, 0);
  document.addEventListener('keydown', key, true);
  pop = { el, off: () => { document.removeEventListener('pointerdown', outside, true); document.removeEventListener('keydown', key, true); } };
  inp.focus({ preventScroll: true });
}
function closePop() {
  if (!pop) return;
  pop.off();
  pop.el.remove();
  pop = null;
  hideMark();
}

// ── ancho ──
function setWidth(w) {
  ui.w = Math.round(clamp(w, 420, Math.max(420, innerWidth - 624)));   // el CSS también lo limita si la ventana se encoge
  document.body.style.setProperty('--lyr-w', ui.w + 'px');
}
const rowU = () => Math.round(ui.fs * 1.2);   // alto de un renglón de la hoja
function setSize() {
  P.root.style.setProperty('--lyr-fs', ui.fs + 'px');
  P.root.style.setProperty('--u', rowU() + 'px');
}
function onGripDown(e) {
  if (e.button !== 0) return;
  e.preventDefault();
  const x0 = e.clientX, w0 = P.root.getBoundingClientRect().width, g = P.grip;
  try { g.setPointerCapture(e.pointerId); } catch (_) { /* nada */ }
  P.root.classList.add('rs');
  const mv = (ev) => setWidth(w0 + x0 - ev.clientX);
  const up = () => {
    g.removeEventListener('pointermove', mv);
    g.removeEventListener('pointerup', up);
    g.removeEventListener('pointercancel', up);
    P.root.classList.remove('rs');
    saveUi();
  };
  g.addEventListener('pointermove', mv);
  g.addEventListener('pointerup', up);
  g.addEventListener('pointercancel', up);
}

// ── desplazamiento automático: solo en Ver, con Auto encendido y la canción sonando ──
let raf = 0;
function autoLoop() {
  const run = P && ui.open && ui.auto && !S.tl.length && S.mode === 'ver' && S.playing;
  if (!run) { cancelAnimationFrame(raf); raf = 0; return; }
  if (raf) return;
  let last = performance.now(), sy = P.sheet.scrollTop, seen = sy;
  const step = (now) => {
    raf = requestAnimationFrame(step);
    const dt = Math.min(0.1, (now - last) / 1000), el = P.sheet;
    last = now;
    if (Math.abs(el.scrollTop - seen) > 2) sy = el.scrollTop;   // la persona movió la letra: seguir desde ahí
    sy += ui.speed * 4 * (ui.fs / 24) * dt;
    el.scrollTop = sy;
    seen = el.scrollTop;
  };
  raf = requestAnimationFrame(step);
}

// ── el marcador: cada renglón cantado guarda el segundo en que empieza y la hoja sigue a la canción ──
const LEAD = 0.3;          // se resalta un poco antes, para alcanzar a leer
const RUNUP = 4;           // al corregir, la canción arranca estos segundos antes
// Las marcas se guardan a velocidad normal; si la maqueta va más lenta, se estiran igual que ella.
const speed = () => +store.state?.original?.speed || 1;
const origin = () => store.state?.tracks.find((t) => t.kind === 'original' && t.clips.length)?.clips[0].start || 0;
const toSong = (p) => origin() + (p - origin()) * speed();
const fromSong = (t) => origin() + (t - origin()) / speed();
const nowPos = () => S.pos + (S.playing ? Math.min(0.2, (performance.now() - S.at) / 1000) : 0);
const sung = () => S.song.items.filter((it) => it.t === 'lyr' && !it.only && it.text.trim());   // los de puros acordes no se marcan
const lineEl = (ln) => P.sheet.querySelector(`.ll[data-ln="${ln}"]`);

function readMarks() {
  S.tl = sung().filter((it) => it.time != null).map((it) => ({ ln: it.ln, t: it.time, n: it.text.length })).sort((a, b) => a.t - b.t);
  // cuánto tarda una letra en esta canción (mediana): así el avance no se estira durante un solo
  const per = S.tl.slice(1).map((x, i) => (x.t - S.tl[i].t) / Math.max(4, S.tl[i].n)).sort((a, b) => a - b);
  S.rate = per.length ? per[per.length >> 1] : 0.08;
}
function seekTo(t) { if (!S.recording) hooks.seek(Math.max(0, t)); }

// En cada tick: qué renglón toca y cuánto va cantado.
let lit = null;            // { el, pieces, done, from, dur, n }
function follow() {
  if (!P || !ui.open || S.mode === 'edit') return;
  const p = toSong(nowPos() + LEAD);
  const target = S.mode === 'mark' ? sung()[S.mk] : null;
  let k = -1;
  if (!target) while (k + 1 < S.tl.length && S.tl[k + 1].t <= p) k++;
  const ln = target ? target.ln : k >= 0 ? S.tl[k].ln : -1;
  if (ln !== S.cur) light(ln, target ? null : S.tl[k], S.tl[k + 1]);
  if (!lit || !lit.pieces) return;
  const c = ((p - LEAD - lit.from) / lit.dur) * lit.n;
  while (lit.done < lit.pieces.length && lit.pieces[lit.done].i < c) lit.pieces[lit.done++].el.classList.add('sg');
  while (lit.done > 0 && lit.pieces[lit.done - 1].i >= c) lit.pieces[--lit.done].el.classList.remove('sg');
}
function light(ln, mark, next) {
  const jump = S.cur !== -2;
  S.cur = ln;
  lit = null;
  let past = ln >= 0;
  for (const el of P.sheet.querySelectorAll('.ll[data-ln]')) {
    if (+el.dataset.ln === ln) past = false;
    el.classList.toggle('past', past && S.mode === 'ver');
    if (!el.classList.contains('now')) continue;
    el.classList.remove('now');
    el.style.removeProperty('--z');
    for (const x of el.querySelectorAll('.sg')) x.classList.remove('sg');
  }
  const el = ln >= 0 && lineEl(ln);
  if (el) {
    const rg = document.createRange();
    rg.selectNodeContents(el);
    el.style.setProperty('--z', clamp((el.clientWidth - 6) / rg.getBoundingClientRect().width, 1, 1.18).toFixed(3));   // crece lo que quepa, sin mover lo demás
    el.classList.add('now');
    if (mark) {
      const pieces = [...el.querySelectorAll('.lp')].map((x) => ({ el: x, i: +x.dataset.i }));
      lit = { pieces, done: 0, from: mark.t, n: mark.n, dur: Math.max(0.3, Math.min(next ? next.t - mark.t : Infinity, mark.n * S.rate)) };
    }
  }
  if ((S.mode === 'ver' && !ui.follow) || performance.now() < S.hold || !(S.tl.length || S.mode === 'mark')) return;
  if (!el && !(ln < 0 && jump)) return;
  const top = Math.max(0, el ? el.offsetTop - P.sheet.clientHeight * 0.32 : 0);
  P.sheet.scrollTo({ top, behavior: Math.abs(top - P.sheet.scrollTop) < P.sheet.clientHeight ? 'smooth' : 'auto' });
}

// Marcar: Espacio arranca la canción y después cada Espacio es "aquí empieza este renglón".
function startMarks() {
  const list = sung();
  S.mk = list.findIndex((it) => it.time == null);
  S.one = S.sure = false;
  S.hold = 0;
  if (S.mk === 0) seekTo(0);
  else if (S.mk > 0) seekTo(fromSong(list[S.mk - 1].time) - 1);   // retomar donde se quedó
}
function markTap() {
  const list = sung(), it = list[S.mk];
  if (!S.playing || !it) { call('transport', S.playing ? 'stop' : 'play').then(hooks.applyTransport); return; }
  const lines = S.text.split('\n'), l = splitLine(lines[it.ln]), one = S.one;
  lines[it.ln] = joinLine(l.text, l.chords, toSong(nowPos()));
  S.one = S.sure = false;
  S.mk = one ? -1 : list.findIndex((x, i) => i > S.mk && x.time == null);
  if (S.mk < 0) S.mk = sung().findIndex((x) => x.time == null && x.ln !== it.ln);
  setText(lines.join('\n'), false);
  if (S.mk >= 0) return;
  if (one) toast('Renglón corregido');
  else { setMode('ver'); toast('Listo: la letra ya te sigue'); }
}
function markBack() {
  const list = sung(), i = S.mk < 0 ? list.length - 1 : S.mk - 1, it = list[i];
  if (!it) return;
  const lines = S.text.split('\n'), t = it.time;
  lines[it.ln] = lines[it.ln].replace(TIME_RE, '');
  S.mk = i;
  S.one = false;
  setText(lines.join('\n'), false);
  render();
  if (t != null) seekTo(fromSong(t) - RUNUP);
}
function onMarkKey(e) {
  if (!P || S.mode !== 'mark' || !ui.open || e.ctrlKey || e.metaKey || e.altKey || /^(INPUT|TEXTAREA)$/.test(e.target?.tagName)) return;
  const act = { ' ': markTap, Backspace: markBack, Escape: () => setMode('ver') }[e.key];
  if (!act) return;
  e.preventDefault();
  e.stopImmediatePropagation();
  if (!e.repeat) act();
}
// Tocar un renglón: en Ver lleva la canción ahí; al marcar, lo elige para corregirlo.
function onSheetClick(e) {
  const ll = e.target.closest('.ll[data-ln]'), it = ll && S.items.get(+ll.dataset.ln);
  if (!it || S.mode === 'edit' || S.recording) return;
  S.hold = 0;
  if (S.mode === 'ver') { if (it.time != null) seekTo(fromSong(it.time) - 1); return; }
  const list = sung(), i = list.findIndex((x) => x.ln === it.ln);
  if (i < 0) return;
  S.mk = i;
  S.one = it.time != null;
  const t = it.time != null ? fromSong(it.time) - RUNUP : i && list[i - 1].time != null ? fromSong(list[i - 1].time) - 1 : null;
  if (t != null) seekTo(t);
  paintMark();
  follow();
}
function paintMark() {
  if (!P) return;
  const set = (v, t) => { P.root.querySelector(`[data-v="${v}"]`).textContent = t; };
  const list = sung(), left = list.filter((it) => it.time == null).length;
  P.root.querySelector('.lyr-foot').hidden = S.mode !== 'ver' || !list.length || S.recording;
  set('foot', !S.tl.length ? 'La hoja te puede seguir sola mientras cantas.' : left ? `Te faltan ${left} renglones por marcar.` : 'Toca un renglón para ir a esa parte.');
  set('footbtn', !S.tl.length ? 'Marcar renglones' : left ? 'Seguir marcando' : 'Corregir marcas');
  if (S.mode !== 'mark') return;
  const it = list[S.mk];
  set('mkbtn', !S.playing ? 'Reproducir' : it ? 'Marcar' : 'Detener');
  set('mktxt', !it ? 'Toca el renglón que quieras corregir.' : !S.playing ? 'Espacio arranca la canción.' : `Espacio justo cuando empiece · ${S.mk + 1} de ${list.length}`);
  if (!S.sure) P.root.querySelector('[data-a="mkclear"]').textContent = 'Borrar marcas';
}
