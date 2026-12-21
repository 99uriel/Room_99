// Node 22.12+ sin dependencias. El motor simulado sigue el mismo contrato que WebView2.
import assert from 'node:assert/strict';
import { setState, trackById, clipById } from '../ui/store.js';
import { createMock } from '../ui/mock.js';

globalThis.location = { search: '?demo=largo' };
const interval = globalThis.setInterval;
globalThis.setInterval = () => 0; // sin el reloj de reproducción del demo
const mock = createMock(() => {});
globalThis.setInterval = interval;

const st = await mock.invoke('getState', []);
setState(st);
const track = st.tracks.find((t) => t.armed), clip = track.clips[0];
assert.equal(trackById(track.id), track);
assert.equal(clipById(clip.id).clip, clip);
assert.equal(clipById(clip.id).track, track);
const change = (...args) => mock.invoke('setTrack', [track.id, ...args]);
const full = await change('volume', 9);
assert.equal(full.volume, 6);
assert.deepEqual(full.clips, track.clips);
const compact = await change('volume', 9, true);
assert.deepEqual(compact, { id: track.id, volume: 6 });
assert.deepEqual(await change('pan', -2, true), { id: track.id, pan: -1 });
assert.equal((await change('arm', false, true)).armed, false);

// El puente nativo puede entregar respuestas en otro orden o cancelar trabajos al cerrar.
const sent = [];
let complete;
globalThis.window = { __JUCE__: { backend: {
  addEventListener(name, cb) { if (name === '__juce__complete') complete = cb; },
  emitEvent(name, payload) { sent.push(payload); },
} } };
globalThis.document = { addEventListener() {}, querySelectorAll() { return []; } };
globalThis.CSS = { escape: (x) => x };
const { call, cancelPeakRequests } = await import('../ui/bridge.js');
const { setTrackProp } = await import('../ui/controls.js');
const peaks = call('getPeaks', clip.id, 90);
setTrackProp(track.id, 'volume', -7);
setTrackProp(track.id, 'pan', 0.5);
await Promise.resolve();
assert.deepEqual(sent[1].params, [track.id, 'volume', -7, true]);
cancelPeakRequests();
assert.deepEqual(await peaks, []);
complete({ promiseId: sent[0].resultId, result: [1] });
complete({ promiseId: sent[2].resultId, result: { id: track.id, pan: 0.45 } });
complete({ promiseId: sent[1].resultId, result: { ...full, volume: -6.9 } });
await Promise.resolve();
assert.equal(track.volume, -6.9);
assert.equal(track.pan, 0.45);
assert.equal(track.clips[0], clip);

const replacement = { ...track, clips: [{ ...clip, offset: 2 }] };
setState({ tracks: [replacement] });
assert.equal(clipById(clip.id).clip, replacement.clips[0]);
assert.equal(clipById(track.clips[1].id), null);
assert.equal(trackById(st.tracks[0].id), null);
console.log('UI tests OK');

if (process.argv.includes('--bench')) {
  const bytes = (o) => Buffer.byteLength(JSON.stringify(o));
  console.log('setTrack (bytes):', bytes(full), '->', bytes(compact));
  const tracks = Array.from({ length: 32 }, (_, i) => ({
    id: 't' + i, clips: Array.from({ length: 32 }, (_, j) => ({ id: 'c' + (i * 32 + j) })),
  }));
  const ids = tracks.flatMap((t) => t.clips.map((c) => c.id));
  function scan(id) {
    for (const t of tracks) for (const c of t.clips) if (c.id === id) return { track: t, clip: c };
    return null;
  }
  for (const lookup of [scan, clipById]) {
    const times = [];
    for (let run = 0; run < 11; run++) {
      const start = performance.now();
      if (lookup === clipById) setState({ tracks }); // incluye construir el índice
      let hits = 0;
      for (let i = 0; i < 2; i++) for (const id of ids) if (lookup(id).clip.id === id) hits++;
      times.push(performance.now() - start);
      assert.equal(hits, 2 * ids.length);
    }
    console.log(lookup.name, times.sort((a, b) => a - b)[5].toFixed(3), 'ms');
  }
}
