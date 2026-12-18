// Puente con el motor (ver docs/CONTRATO.md).
// Con window.__JUCE__ usa el protocolo __juce__invoke / __juce__complete.
// Sin él (navegador normal) usa la simulación en memoria de mock.js.

const juce = window.__JUCE__;
export const isMock = !(juce && juce.backend);

const listeners = new Map();          // eventos de la simulación
const pending = new Map();            // promesas esperando __juce__complete
let nextId = 1;
let mock = null;

function emitLocal(event, payload) {
  const set = listeners.get(event);
  if (set) for (const fn of [...set]) {
    try { fn(payload); } catch (e) { console.error(e); }
  }
}

if (!isMock) {
  juce.backend.addEventListener('__juce__complete', (msg) => {
    const { promiseId, result } = msg || {};
    const resolve = pending.get(promiseId);
    if (resolve) { pending.delete(promiseId); resolve(result); }
  });
}

const mockReady = isMock
  ? import('./mock.js').then((m) => { mock = m.createMock(emitLocal); return mock; })
  : null;

// Llama una función nativa. Siempre devuelve una Promise con el resultado.
export function call(name, ...args) {
  if (isMock) return mockReady.then((m) => m.invoke(name, args));
  return new Promise((resolve) => {
    const resultId = nextId++;
    pending.set(resultId, resolve);
    juce.backend.emitEvent('__juce__invoke', { name, params: args, resultId });
  });
}

// Escucha un evento del motor ("tick", "state", "toast", "exportProgress").
export function on(event, fn) {
  if (!isMock) { juce.backend.addEventListener(event, fn); return; }
  if (!listeners.has(event)) listeners.set(event, new Set());
  listeners.get(event).add(fn);
}
