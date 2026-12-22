// Estado de la interfaz. `state` es el State del motor; lo demás es solo de la UI.

export const store = {
  state: null,              // último State recibido
  tick: { playing: false, recording: false, position: 0, looping: false, loopStart: 0, loopEnd: 0, inputDb: -100, outL: -100, outR: -100 },
  selTrack: null,           // pista elegida (la pedalera muestra su cadena)
  selClip: null,            // clip elegido
  pendingState: null,       // State que llegó mientras arrastrabas o escribías
  editing: false,           // renombrando una pista
  recStart: null,           // posición donde empezó la grabación en curso
  loopDrag: null,           // { a, b } mientras arrastras un bucle sobre la regla
};

// app.js los llena; los demás módulos los usan sin importarse entre sí.
export const hooks = {
  applyState: () => {},
  applyTransport: () => {},
  selectTrack: () => {},
  seek: () => {},
  trackChanged: () => {},
  flushPending: () => {},
};

export function trackById(id) {
  const st = store.state;
  if (!st || id == null) return null;
  return st.tracks.find((t) => t.id === id) || st.tracks.find((t) => t.maqueta)?.stems?.find((t) => t.id === id) || null;
}

export function clipById(id) {
  const st = store.state;
  if (!st || id == null) return null;
  for (const t of st.tracks) for (const c of t.clips) if (c.id === id) return { track: t, clip: c };
  return null;
}
