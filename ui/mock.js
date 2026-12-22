// Motor simulado en memoria, con el mismo contrato que el motor real (docs/CONTRATO.md).
// Lo usa bridge.js cuando la página se abre en un navegador normal (sin window.__JUCE__).
// Opciones por URL (se pueden combinar con comas, ej. ?demo=largo,play):
//   play (arranca reproduciendo) · rec (grabando) · vacio (sin pistas originales)
//   largo (canción de 5 min con 12 pistas, para medir el rendimiento)

const MINUS = '\u2212';
const clamp = (v, a, b) => Math.min(b, Math.max(a, v));
const clone = (o) => (o === undefined ? null : JSON.parse(JSON.stringify(o)));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function rng(a) {
  return function () {
    a |= 0; a = (a + 0x6D2B79F5) | 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a);
    t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
function hash(s) {
  let h = 2166136261;
  for (let i = 0; i < s.length; i++) { h ^= s.charCodeAt(i); h = Math.imul(h, 16777619); }
  return h >>> 0;
}

const sign = (x) => (x < -0.05 ? MINUS : x > 0.05 ? '+' : '');
const fDb = (x) => sign(x) + Math.abs(x).toFixed(0) + ' dB';
const fPct = (v) => Math.round(v * 100) + ' %';

// Pedales internos: 2 o 3 parámetros principales cada uno.
const DEFS = {
  eq: { name: 'EQ', params: [
    { id: 'corte', name: 'Corte', v: 0.43, text: (v) => Math.round(20 + 380 * v * v) + ' Hz' },
    { id: 'brillo', name: 'Brillo', v: 0.58, text: (v) => fDb(-12 + 24 * v) },
  ] },
  compressor: { name: 'Compresor', params: [
    { id: 'umbral', name: 'Umbral', v: 0.7, text: (v) => fDb(-60 + 60 * v) },
    { id: 'ratio', name: 'Ratio', v: 0.3244, text: (v) => (1 + 19 * v * v).toFixed(1).replace(/\.0$/, '') + ':1' },
    { id: 'salida', name: 'Salida', v: 0.17, text: (v) => fDb(18 * v) },
  ] },
  reverb: { name: 'Reverb', params: [
    { id: 'tamano', name: 'Tamaño', v: 0.28, text: (v) => (0.2 + 5.8 * v).toFixed(1) + ' s' },
    { id: 'mezcla', name: 'Mezcla', v: 0.22, text: fPct },
  ] },
  delay: { name: 'Delay', params: [
    { id: 'tiempo', name: 'Tiempo', v: 0.24, text: (v) => Math.round(40 + 1160 * v) + ' ms' },
    { id: 'repite', name: 'Repite', v: 0.35, text: fPct },
    { id: 'mezcla', name: 'Mezcla', v: 0.18, text: fPct },
  ] },
  chorus: { name: 'Chorus', params: [
    { id: 'mezcla', name: 'Mezcla', v: 0.12, text: fPct },
    { id: 'velocidad', name: 'Velocidad', v: 0.15, text: (v) => (0.1 + 4.9 * v).toFixed(1) + ' Hz' },
  ] },
  phaser: { name: 'Phaser', params: [
    { id: 'velocidad', name: 'Velocidad', v: 0.2, text: (v) => (0.05 + 3 * v).toFixed(1) + ' Hz' },
    { id: 'mezcla', name: 'Mezcla', v: 0.5, text: fPct },
  ] },
  doubler: { name: 'Doblador', params: [
    { id: 'level', name: 'Voces', v: 0.6, text: fPct },
    { id: 'width', name: 'Apertura', v: 1, text: fPct },
    { id: 'delay', name: 'Desfase', v: 0.3125, text: (v) => Math.round(8 + 32 * v) + ' ms' },
    { id: 'centre', name: 'Centro', v: 1, text: fPct },
  ] },
  'vst3:RoomAmpSim': { name: 'Amp Sim', ext: true, params: [
    { id: 'gain', name: 'Gain', v: 0.62, text: (v) => (v * 10).toFixed(1) },
    { id: 'tone', name: 'Tono', v: 0.5, text: (v) => (v * 10).toFixed(1) },
  ] },
  'vst3:PitchFix': { name: 'Afinador PF', ext: true, params: [
    { id: 'speed', name: 'Rapidez', v: 0.4, text: fPct },
  ] },
  'vst3:SpaceVerb': { name: 'Space Verb', ext: true, params: [] },
};

const AVAILABLE = [
  { type: 'doubler', name: 'Doblador', category: 'interno' },
  { type: 'eq', name: 'EQ', category: 'interno' },
  { type: 'compressor', name: 'Compresor', category: 'interno' },
  { type: 'reverb', name: 'Reverb', category: 'interno' },
  { type: 'delay', name: 'Delay', category: 'interno' },
  { type: 'chorus', name: 'Chorus', category: 'interno' },
  { type: 'phaser', name: 'Phaser', category: 'interno' },
  { type: 'vst3:RoomAmpSim', name: 'Amp Sim', category: 'vst3' },
  { type: 'vst3:PitchFix', name: 'Afinador PF', category: 'vst3' },
];

export function createMock(emit) {
  const demo = new Set((new URLSearchParams(location.search).get('demo') || '').split(','));
  let idn = 1;
  const nid = (p) => p + idn++;
  const mkTrack = (name, kind, o = {}) => ({ id: nid('t'), name, kind, volume: 0, pan: 0, mute: false, solo: false, armed: false, clips: [], ...o });
  const mkClip = (name, start, length) => ({ id: nid('c'), name, start, length, offset: 0 });

  const LEN = demo.has('largo') ? 300 : 232; // 5:00 o 3:52
  const originals = () => [
    mkTrack('Voz', 'original', { clips: [mkClip('Voz original', 0, LEN)] }),
    mkTrack('Piano', 'original', { pan: 0.2, volume: -2, clips: [mkClip('Piano', 0, LEN)] }),
    mkTrack('Batería', 'original', { pan: -0.1, volume: -1.5, clips: [mkClip('Batería', 14, LEN - 14)] }),
  ];
  const miVoz = mkTrack('Mi voz', 'mine', { volume: -3.5, armed: true, clips: demo.has('vacio') ? [] : [
    mkClip('Verso 1 · T2', 14, 38), { ...mkClip('Coro 1 · T1', 52, 34), muted: true }, { ...mkClip('Coro 1 · T2', 52, 34), muted: true },
    mkClip('Coro 1 · T3', 52, 34), mkClip('Verso 2 · T1', 86, 36)] });
  const miGuit = mkTrack('Mi guitarra', 'mine', { volume: -5, pan: -0.3, clips: [
    mkClip('Guitarra · T2', 0, 122), mkClip('Guitarra · T1', 122, 64)] });

  let tracks;
  if (demo.has('vacio')) tracks = [miVoz];
  else { const o = originals(); tracks = [o[0], miVoz, miGuit, o[1], o[2]]; }
  if (demo.has('largo')) ['Bajo', 'Coros', 'Cuerdas', 'Mi bajo', 'Teclado', 'Mis coros', 'Percusión'].forEach((n, i) => tracks.push(i % 2
    ? mkTrack(n, 'mine', { clips: [0, 1, 2, 3, 4].map((k) => mkClip(n + ' · T' + (k + 1), k * 60, 57)) })
    : mkTrack(n, 'original', { clips: [mkClip(n, 0, LEN)] })));

  const st = {
    session: { name: 'Cover · Luz de mayo', folder: 'C:\\Users\\pc\\Music\\Room 99\\Luz de mayo' },
    length: LEN,
    transport: { playing: false, recording: false, position: 78.4, looping: true, loopStart: 52, loopEnd: 86 },
    tracks,
    inputs: ['Entrada 1', 'Entrada 2', 'Entradas 1 + 2', 'Micrófono de la laptop (Realtek High Definition Audio)'],
    currentInput: 'Entrada 1',
    singMode: true,
    metronome: { mode: 'rec', bpm: 92, beats: 4, countIn: 1 },
    original: { pitch: 0, speed: 1 },
    song: demo.has('vacio') ? null : { bpm: 92, start: 0.8, beats: 4, bars: 88, sections: [['intro', 5], ['verso', 14], ['coro', 13], ['verso', 14], ['coro', 13], ['puente', 8], ['coro', 13], ['final', 8]].map(([type, bars]) => ({ type, bars })) },
    master: { on: false, preset: 'natural', bass: 0, mid: 0, treble: 0, glue: 0.2, width: 1, target: -14, gain: 0, calibrated: false },
    device: { name: demo.has('sinaudio') ? '' : 'Mixer USB', input: 'Micrófono (U-120)', type: 'ASIO', sampleRate: 48000, bufferSize: 128, latencyMs: 9.8 },
  };
  const available = AVAILABLE.slice();

  // pedales por pista
  let chains = [];
  const pedals = new Map();
  function mkPedal(type) {
    const d = DEFS[type];
    if (!d) return null;
    return { id: nid('p'), type, name: d.name, enabled: true, isExternal: !!d.ext,
      params: d.params.map((p) => ({ id: p.id, name: p.name, value: p.v, text: p.text(p.v) })) };
  }
  const chain = (tid) => { if (!pedals.has(tid)) pedals.set(tid, []); return pedals.get(tid); };
  {
    const v = chain(miVoz.id);
    for (const t of ['eq', 'compressor', 'chorus', 'delay', 'reverb']) v.push(mkPedal(t));
    v[2].enabled = false;
    if (!demo.has('vacio')) {
      const g = chain(miGuit.id);
      g.push(mkPedal('vst3:RoomAmpSim'), mkPedal('delay'));
    }
  }

  const T = st.transport;
  if (demo.has('play')) T.playing = true;
  let recStart = 0;
  if (demo.has('rec')) { T.looping = false; T.position = 122; recStart = 122; T.recording = true; T.playing = true; }

  const findTrack = (id) => st.tracks.find((t) => t.id === id);
  function findClip(id) {
    for (const t of st.tracks) for (const c of t.clips) if (c.id === id) return { t, c };
    return null;
  }
  const toast = (message, kind = 'info') => emit('toast', { message, kind });
  const pushState = () => setTimeout(() => emit('state', clone(st)), 0);

  function finishTake() {
    const armed = st.tracks.find((t) => t.armed);
    const a = recStart, b = T.position;
    if (!armed || b - a < 0.3) return;
    const out = [];
    for (const c of armed.clips) {
      const ca = c.start, cb = c.start + c.length;
      if (cb <= a || ca >= b) { out.push(c); continue; }
      if (ca < a) out.push({ ...c, length: a - ca });
      if (cb > b) out.push({ ...c, id: nid('c'), start: b, length: cb - b, offset: c.offset + (b - ca) });
    }
    const n = armed.clips.length + 1;
    out.push(mkClip('Toma ' + n, a, b - a));
    out.sort((x, y) => x.start - y.start);
    armed.clips = out;
    pushState();
    toast('Toma guardada en ' + armed.name);
  }
  const loopValid = () => T.loopEnd - T.loopStart >= 0.5;

  function transport(action, a, b, c) {
    switch (action) {
      case 'toggle':
        if (T.recording) { finishTake(); T.recording = false; T.playing = false; }
        else T.playing = !T.playing;
        break;
      case 'play': T.playing = true; break;
      case 'stop':
        if (T.recording) { finishTake(); T.recording = false; }
        T.playing = false; break;
      case 'record':
        if (T.recording) { finishTake(); T.recording = false; T.playing = false; break; }
        if (!st.tracks.some((t) => t.armed)) { toast('Arma una pista primero: el círculo rojo junto a su nombre.', 'error'); break; }
        recStart = T.position; T.recording = true; T.playing = true;
        break;
      case 'start':
        if (T.recording) { finishTake(); T.recording = false; T.playing = false; }
        T.position = T.looping && loopValid() ? T.loopStart : 0; recStart = T.position;
        break;
      case 'seek':
        if (T.recording) { finishTake(); recStart = clamp(+a || 0, 0, st.length); }
        T.position = clamp(+a || 0, 0, st.length);
        break;
      case 'loop':
        T.looping = !!a;
        if (typeof b === 'number' && typeof c === 'number') {
          T.loopStart = clamp(Math.min(b, c), 0, st.length);
          T.loopEnd = clamp(Math.max(b, c), 0, st.length);
        }
        if (T.looping && !loopValid()) {
          T.loopStart = clamp(T.position, 0, st.length - 20); T.loopEnd = T.loopStart + 20;
        }
        break;
      default: throw new Error('Acción de transporte desconocida: ' + action);
    }
    return T;
  }

  function peaks(clipId, points, from, secs) {
    if (secs) {   // un pedazo, para el zoom: la misma onda con más detalle
      const len = findClip(clipId)?.c.length || 1, all = peaks(clipId, 4000);
      return Array.from({ length: points }, (_, i) => {
        const at = from + (i / points) * secs;
        return all[Math.min(3999, Math.floor((at / len) * 4000))] * (0.55 + 0.45 * Math.abs(Math.sin(Math.floor(at * 50) * 12.9)));
      });
    }
    const f = findClip(clipId);
    const n = Math.max(1, Math.min(4000, points | 0));
    if (!f) return [];
    const { t, c } = f;
    const seed = hash(c.id + c.name);
    const r = rng(seed);
    const vocal = /voz/i.test(t.name);
    const drums = /bater/i.test(t.name);
    const ph = Math.max(2, c.length / 7);
    let env = 0.6;
    const out = new Array(n);
    for (let i = 0; i < n; i++) {
      const p = i / n;
      env = clamp(env + (r() - 0.5) * 0.3, 0.3, 1);
      const phrase = 0.65 + 0.35 * Math.sin(p * Math.PI * ph + (seed % 7));
      let v = (0.45 + r() * 0.55) * env * phrase * 0.9;
      if (vocal && Math.sin(p * Math.PI * ph * 0.5 + (seed % 13)) < -0.55) v = 0.015 + r() * 0.02;
      if (drums) v *= i % 4 === 0 ? 1 : 0.5 + r() * 0.25;
      out[i] = +clamp(v, 0.015, 1).toFixed(3);
    }
    return out;
  }

  const H = 3600e3, projects = [
    { name: st.session.name, modified: Date.now() - 0.2 * H }, { name: 'Mi primer cover', modified: Date.now() - 5 * H },
    { name: 'Te quiero así', modified: Date.now() - 30 * H }, { name: 'Bohemian (acústico)', modified: Date.now() - 200 * H }];
  let exporting = false;
  const api = {
    getState: () => st,
    listProjects: () => projects.map((p) => ({ ...p, current: p.name === st.session.name })),
    openProject(n) { st.session.name = n; return st; },
    renameProject(a, b) { const p = projects.find((x) => x.name === a); if (!p) return { error: 'No encontré ese proyecto.' }; if (a === st.session.name) st.session.name = b; p.name = b; return { list: api.listProjects(), state: st }; },
    deleteProject(n) { const i = projects.findIndex((p) => p.name === n); if (i >= 0) projects.splice(i, 1); return api.listProjects(); },
    newProject(n) { n = n || 'Nuevo cover'; projects.unshift({ name: n, modified: Date.now() }); st.session.name = n; return st; },
    transport,
    setTrack(id, prop, value) {
      const t = findTrack(id);
      if (!t) throw new Error('No existe la pista ' + id);
      switch (prop) {
        case 'volume': t.volume = clamp(+value || 0, -60, 6); break;
        case 'pan': t.pan = clamp(+value || 0, -1, 1); break;
        case 'mute': t.mute = !!value; break;
        case 'solo': t.solo = !!value; break;
        case 'arm':
          if (value) for (const o of st.tracks) o.armed = false;
          t.armed = !!value; pushState(); break;
        case 'name': { const n = String(value || '').trim(); if (n) t.name = n.slice(0, 40); break; }
        default: throw new Error('Propiedad desconocida: ' + prop);
      }
      if (prop === 'volume' || prop === 'pan') return { id, [prop]: t[prop] };
      return t;
    },
    addDrumTrack() { return clone(st); },
    getDrumBar(id, bar) { return { bar, bars: 16, steps: 16, brushes: false, cells: [[36, 0, 100], [42, 0, 90], [38, 4, 100], [42, 4, 80]] }; },
    setDrumHit(id, bar) { return this.getDrumBar(id, bar); },
    copyDrumBar(id, a, b) { return this.getDrumBar(id, b); },
    setDrumBrushes() { return clone(st); },
    addTrack(name) {
      let n = String(name || 'Pista nueva').trim() || 'Pista nueva', k = 2;
      const base = n;
      while (st.tracks.some((t) => t.name === n)) n = base + ' ' + k++;
      st.tracks.push(mkTrack(n, 'mine'));
      return st;
    },
    removeTrack(id) {
      st.tracks = st.tracks.filter((t) => t.id !== id);
      pedals.delete(id);
      return st;
    },
    async importOriginals() {
      await sleep(350);
      const has = st.tracks.some((t) => t.kind === 'original');
      if (!has) {
        st.tracks = [...originals(), ...st.tracks];
        toast('Se importaron 3 pistas originales');
      } else {
        const last = st.tracks.map((t) => t.kind).lastIndexOf('original');
        st.tracks.splice(last + 1, 0, mkTrack('Bajo', 'original', { clips: [mkClip('Bajo', 14, LEN - 14)] }));
        toast('Se importó 1 pista original');
      }
      return st;
    },
    getPeaks: peaks,
    setInput(name) { if (st.inputs.includes(name)) st.currentInput = name; return st; },
    getOutputs: () => (demo.has('sinaudio') ? { outputs: [], current: '' } : { outputs: ['Mixer USB', 'Altavoces (Realtek High Definition Audio)'], current: st.device.name }),
    setOutput(name) { st.device.name = name; return st; },
    setSingMode(b) { st.singMode = !!b; return st; },
    audioSettings() { toast('En la app aquí se abre la ventana de ajustes de audio.'); return null; },
    getPedals: (tid) => chain(tid),
    getAvailablePedals: () => available,
    addPedal(tid, type) {
      const p = mkPedal(type);
      if (!p) throw new Error('Tipo de pedal desconocido: ' + type);
      chain(tid).push(p);
      return chain(tid);
    },
    setPedalParam(tid, pid, paramId, value) {
      const p = chain(tid).find((x) => x.id === pid);
      if (!p) throw new Error('No existe el pedal ' + pid);
      const prm = p.params.find((x) => x.id === paramId);
      const def = DEFS[p.type].params.find((x) => x.id === paramId);
      if (prm && def) { prm.value = clamp(+value || 0, 0, 1); prm.text = def.text(prm.value); }
      return p;
    },
    setPedalEnabled(tid, pid, b) {
      const p = chain(tid).find((x) => x.id === pid);
      if (p) p.enabled = !!b;
      return chain(tid);
    },
    removePedal(tid, pid) {
      pedals.set(tid, chain(tid).filter((x) => x.id !== pid));
      return chain(tid);
    },
    movePedal(tid, pid, newIndex) {
      const c = chain(tid), i = c.findIndex((x) => x.id === pid);
      if (i >= 0) { const [p] = c.splice(i, 1); c.splice(clamp(newIndex | 0, 0, c.length), 0, p); }
      return c;
    },
    openPedalEditor() { toast('En la app aquí se abre la ventana del plugin.'); return null; },
    async scanPlugins() {
      await sleep(1500);
      if (!available.some((a) => a.type === 'vst3:SpaceVerb')) available.push({ type: 'vst3:SpaceVerb', name: 'Space Verb', category: 'vst3' });
      return available;
    },
    undo() { toast('Deshecho (simulación)'); return st; },
    redo() { toast('Rehecho (simulación)'); return st; },
    setMetronome(p) { Object.assign(st.metronome, p); return st; },
    setMaster(p) { Object.assign(st.master, p); if (p.preset) Object.assign(st.master, { calido: { bass: 1.5, mid: 0, treble: -1, glue: .4, width: 1.05 } }[p.preset] || {}); return st; },
    calibrateMaster() { return new Promise((r) => setTimeout(() => { Object.assign(st.master, { on: true, preset: 'calido', bass: 1.5, treble: -1, glue: .4, width: 1.05, calibrated: true }); r({ ...st, result: { lufs: -14 } }); }, 900)); },
    setSong(p) { st.song = clone(p); return st; },
    setOriginal(p) { Object.assign(st.original, p); return st; },
    cleanVoice() { return new Promise((r) => setTimeout(() => r({ error: 'Limpiar voz solo funciona en la app.' }), 600)); },
    tuneVoice() {
      const before = [], after = [];
      for (let i = 0; i < 1500; i++) {
        const k = Math.floor(i / 60), base = [57, 60, 64, 62, 59, 65, 64, 60][k % 8], off = [-0.4, 0.3, -0.25, 0.45, -0.3, 0.2][k % 6];
        const v = base + 0.25 * Math.sin(i / 1.6) * (i % 60 > 25);
        before.push(i % 60 < 6 ? 0 : v + off); after.push(i % 60 < 6 ? 0 : v + off * 0.4);
      }
      return new Promise((r) => setTimeout(() => { const c = st.tracks.find((t) => t.kind === 'mine' && t.clips.length).clips[0]; r({ ...st, clip: c.id, result: { step: 0.02, before, after, centsBefore: 32, centsAfter: 13 } }); }, 600));
    },
    keepTake() { return st; },
    discardCleaned() { return Promise.resolve({ ...st }); },
    listChains: () => chains.map(({ name, pedals }) => ({ name, pedals })),
    saveChain(id, name, over) {
      if (chains.some((c) => c.name === name) && !over) return { exists: true };
      const list = structuredClone(pedals.get(id) || []);
      chains = [...chains.filter((c) => c.name !== name), { name, pedals: list.map((p) => p.name), list }];
      return { list: api.listChains() };
    },
    deleteChain(name) { chains = chains.filter((c) => c.name !== name); return api.listChains(); },
    loadChain(id, name) { const l = structuredClone(chains.find((c) => c.name === name).list); pedals.set(id, l); return l; },
    saveNow: async () => { await sleep(200); return { saved: Date.now() }; },
    moveTrack(id, before) {
      const t = st.tracks.find((x) => x.id === id);
      st.tracks = st.tracks.filter((x) => x !== t);
      const i = before ? st.tracks.findIndex((x) => x.id === before) : -1;
      st.tracks.splice(i < 0 ? st.tracks.length : i, 0, t);
      return st;
    },
    applyChain() { return Promise.resolve([]); },
    selectTake(id) {
      for (const t of st.tracks) {
        const c = t.clips.find((x) => x.id === id);
        if (!c) continue;
        for (const o of t.clips) if (Math.min(o.start + o.length, c.start + c.length) - Math.max(o.start, c.start) > 0.05) o.muted = o !== c;
      }
      return st;
    },
    // igual que el motor: corta las tomas en las orillas, prende la elegida y vuelve a juntar los pedazos
    chooseTake(id, a, b) {
      const t = st.tracks.find((x) => x.clips.some((c) => c.id === id)), me = t.clips.find((x) => x.id === id), end = (c) => c.start + c.length;
      const mine = t.clips.filter((c) => c.name === me.name).map((c) => [Math.max(a, c.start), Math.min(b, end(c))]).filter(([x, y]) => y > x);
      for (const at of mine.flat()) for (const c of [...t.clips]) if (at > c.start + 1e-3 && at < end(c) - 1e-3) api.splitClip(c.id, at);
      for (const [x, y] of mine) for (const c of t.clips) if (c.start < y - 1e-3 && end(c) > x + 1e-3) c.muted = c.name !== me.name;
      for (let i = 0; i < t.clips.length; i++) {
        const c = t.clips[i], n = t.clips.findIndex((o) => o.name === c.name && !!o.muted === !!c.muted && Math.abs(o.start - end(c)) < 1e-4);
        if (n >= 0) { c.length += t.clips[n].length; t.clips.splice(n, 1); i = -1; }
      }
      return st;
    },
    moveClip(id, d, to) {
      let t = st.tracks.find((x) => x.clips.some((c) => c.id === id));
      const c = t.clips.find((x) => x.id === id);
      if (to && to !== t.id) { t.clips = t.clips.filter((x) => x !== c); t = st.tracks.find((x) => x.id === to); t.clips.push(c); }
      const hid = c.start < 1e-4 ? c.offset || 0 : 0, at = c.start - hid + d, nh = Math.max(0, -at);
      c.start = Math.max(0, at); c.offset = (c.offset || 0) - hid + nh; c.length += hid - nh;
      const on = (a, b) => Math.min(a.start + a.length, b.start + b.length) - Math.max(a.start, b.start) > Math.min(2, a.length / 2, b.length / 2);
      for (const o of t.clips) if (o !== c && !o.muted && on(o, c)) o.muted = true;
      for (const o of [...t.clips].reverse()) if (o.muted && !t.clips.some((x) => x !== o && !x.muted && on(x, o))) o.muted = false;
      return st;
    },
    trimClip(id, a, b) {
      const c = st.tracks.flatMap((x) => x.clips).find((x) => x.id === id), o = c.start - (c.offset || 0);
      c.source ??= (c.offset || 0) + c.length;
      a = Math.max(a, o, 0); b = Math.min(b, o + c.source);
      Object.assign(c, { start: a, length: b - a, offset: a - o, trimmed: a - o });
      return st;
    },
    setSpotlight(id, v) {
      st.tracks.flatMap((x) => x.clips).find((x) => x.id === id).spotlight = v || undefined;
      return st;
    },
    setFades(id, a, b) {
      Object.assign(st.tracks.flatMap((x) => x.clips).find((x) => x.id === id), { fadeIn: a, fadeOut: b });
      return st;
    },
    splitClip(id, at) {
      const t = st.tracks.find((x) => x.clips.some((c) => c.id === id)), c = t.clips.find((x) => x.id === id), o = c.start - (c.offset || 0);
      c.source ??= (c.offset || 0) + c.length;
      t.clips.push({ ...c, id: nid('c'), start: at, length: c.start + c.length - at, offset: at - o, trimmed: at - o });
      c.length = at - c.start;
      return st;
    },
    removeClip(id) {
      const t = st.tracks.find((x) => x.clips.some((c) => c.id === id)), c = t.clips.find((x) => x.id === id);
      t.clips = t.clips.filter((x) => x !== c);
      const on = (a, b) => Math.min(a.start + a.length, b.start + b.length) - Math.max(a.start, b.start) > Math.min(2, a.length / 2, b.length / 2);
      const back = t.clips.filter((o) => o.muted && on(o, c) && !t.clips.some((x) => !x.muted && on(x, o))).pop();
      if (back) back.muted = false;
      return st;
    },
    listBackups: () => [0.1, 0.4, 3, 26].map((h) => ({ file: 'sesion ' + h + '.tracktionedit', modified: Date.now() - h * H })),
    restoreBackup: () => ({ list: api.listBackups(), state: st }),
    pickPhoto: () => ({ path: 'C:\\Users\\pc\\Pictures\\yo.jpg', name: 'yo.jpg' }),
    async exportClip(o) { await api.exportWav(); return { file: 'clip.mp4', seconds: o.end - o.start }; },
    async exportWav() {
      if (exporting) return { error: 'Ya hay una exportación en curso' };
      exporting = true;
      for (let i = 1; i <= 20; i++) { await sleep(100); emit('exportProgress', { progress: i / 20 }); }
      exporting = false;
      return { file: st.session.folder + '\\Luz de mayo.wav', seconds: st.length, lufs: -14.2, truePeak: -1.1, samplePeak: -1.4 };
    },
    reloadUi() { setTimeout(() => location.reload(), 50); return null; },
  };

  // transporte simulado + niveles falsos, 30 veces por segundo
  let last = performance.now(), clock = 0, inLvl = -60, oL = -100, oR = -100;
  setInterval(() => {
    const now = performance.now();
    const dt = Math.min(0.2, (now - last) / 1000);
    last = now; clock += dt;
    if (T.playing) {
      T.position += dt;
      if (T.looping && !T.recording && loopValid() && T.position >= T.loopEnd) T.position = T.loopStart + (T.position - T.loopEnd);
      if (T.position >= st.length) {
        T.position = st.length;
        if (T.recording) { finishTake(); T.recording = false; }
        T.playing = false;
      }
    }
    const voice = clamp(0.55 + 0.5 * Math.sin(clock * 1.7) * Math.sin(clock * 0.37 + 1) + (Math.random() - 0.5) * 0.18, 0, 1);
    inLvl = demo.has('mudo') ? -100 : -62 + 54 * voice;
    if (T.playing) {
      const base = -13 + 5 * Math.sin(clock * 2.3) * Math.sin(clock * 0.7) + (Math.random() - 0.5) * 4;
      oL = Math.min(-0.5, base + 1.2 * Math.sin(clock * 5));
      oR = Math.min(-0.5, base - 1.2 * Math.sin(clock * 5));
    } else { oL = -100; oR = -100; }
    emit('tick', { ...T, inputDb: inLvl, outL: oL, outR: oR });
  }, 1000 / 30);

  return {
    async invoke(name, args) {
      const fn = api[name];
      if (!fn) throw new Error('Función nativa desconocida: ' + name);
      await sleep(6); // como el viaje real al motor
      return clone(await fn(...args));
    },
  };
}
