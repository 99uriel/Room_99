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

// Se reconstruyen al recibir el estado, una vez por edición. El zoom y el arrastre
// consultan cada clip varias veces por cuadro y necesitan los objetos de este estado.
const tracks = new Map(), clips = new Map();
export function setState(st) {
  store.state = st;
  tracks.clear();
  clips.clear();
  for (const track of st.tracks) {
    tracks.set(track.id, track);
    for (const clip of track.clips) clips.set(clip.id, { track, clip });
  }
}

export function trackById(id) { return tracks.get(id) ?? null; }
export function clipById(id) { return clips.get(id) ?? null; }
