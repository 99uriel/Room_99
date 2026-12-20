// Prueba de nivel: mide el ruido del cuarto y lo más fuerte que tocas, y dice cómo mover la perilla GAIN.
import { on } from './bridge.js';
import { store } from './store.js';
import { esc, MINUS } from './kit.js';

const SILENCE_S = 3, PLAY_S = 10;
let dlg = null, phase = 'idle', timer = null, left = 0, quiet = [], loud = [], result = null;

const n = (v) => String(Math.round(v)).replace('-', MINUS);
const pos = (db) => Math.min(100, Math.max(0, (db + 60) / 60 * 100));   // −60 … 0 dB

export function openLevelTest() {
  if (dlg) return;
  phase = 'idle'; result = null;
  dlg = document.createElement('div');
  dlg.className = 'clipdlg ldlg';
  dlg.addEventListener('pointerdown', (e) => { if (e.target === dlg) close(); });
  document.body.appendChild(dlg);
  render();
}

function close() { clearInterval(timer); timer = null; dlg?.remove(); dlg = null; }

function start() {
  quiet = []; loud = []; result = null;
  phase = 'quiet'; left = SILENCE_S;
  clearInterval(timer);
  timer = setInterval(() => {
    if (--left > 0) { render(); return; }
    if (phase === 'quiet') { phase = 'loud'; left = PLAY_S; render(); return; }
    clearInterval(timer); timer = null;
    phase = 'done'; result = judge(); render();
  }, 1000);
  render();
}

// lo más fuerte sin contar un solo golpe aislado: el 3.er pico más alto
function judge() {
  const sorted = loud.slice().sort((a, b) => b - a);
  const peak = sorted[Math.min(2, sorted.length - 1)] ?? -100;
  const q = quiet.slice().sort((a, b) => a - b);
  const floor = q.length ? q[Math.floor(q.length / 2)] : -100;
  const fix = Math.round(-9 - peak);
  let kind, title, text;
  if (peak < -50) {
    kind = 'bad'; title = 'No llega sonido';
    text = 'Revisa el botón de mute del micrófono, que el cable esté conectado, que el canal de la mixer esté subido y que en Room 99 esté elegida la entrada correcta (arriba, en «Input»).';
  } else if (peak >= -1) {
    kind = 'bad'; title = 'Se está saturando';
    text = 'Baja la perilla GAIN de ese canal en la mixer, más o menos un cuarto de vuelta, y vuelve a probar. Lo saturado ya no se puede arreglar después.';
  } else if (peak > -6) {
    kind = 'warn'; title = 'Un poquito alto';
    text = `Baja tantito la perilla GAIN (unos ${-fix} dB) para dejar margen por si tocas más fuerte en la canción.`;
  } else if (peak >= -12) {
    kind = 'ok'; title = '¡Perfecto, así grábalo!';
    text = 'El nivel está en la zona buena: fuerte sin saturar.';
  } else if (peak >= -24) {
    kind = 'warn'; title = 'Un poco bajito';
    text = `Sube la perilla GAIN de ese canal (unos ${fix} dB, como un octavo de vuelta) y vuelve a probar.`;
  } else {
    kind = 'warn'; title = 'Muy bajito';
    text = `Sube bastante la perilla GAIN (unos ${fix} dB). Si ya está casi al máximo, sube el volumen del instrumento o acércate más al micro.`;
  }
  let noise = '';
  if (peak < -50) noise = '';
  else if (floor > -50) noise = `Se oye ruido de fondo (${n(floor)} dB) cuando no tocas. Apaga el ventilador o el aire, aleja los cables de la corriente; en la pedalera, el pedal «Noise Gate» lo quita entre frases.`;
  else if (floor > -65) noise = `Un poquito de ruido de fondo (${n(floor)} dB): normal. El pedal «Noise Gate» lo limpia entre frases.`;
  else noise = 'El cuarto está silencioso. ¡Bien!';
  return { kind, title, text, noise, peak, floor };
}

function render() {
  if (!dlg) return;
  const input = store.state?.currentInput || 'ninguna';
  const step = phase === 'quiet'
    ? `<div class="lstep"><b class="num">${left}</b><span>No toques nada: estoy midiendo el ruido del cuarto.</span></div>`
    : phase === 'loud'
      ? `<div class="lstep go"><b class="num">${left}</b><span>¡Ahora toca o canta lo más fuerte que lo vayas a hacer en la canción!</span></div>`
      : result
        ? `<div class="lres ${result.kind}"><b>${result.title}</b><p>${result.text}</p><small>Tu pico: ${n(result.peak)} dB · la zona buena es de ${MINUS}12 a ${MINUS}6 dB</small></div><p class="lnoise">${result.noise}</p>`
        : '<p class="lintro">Son 13 segundos: 3 en silencio y 10 tocando fuerte. Al final te digo si subir o bajar la perilla <b>GAIN</b> del canal en tu mixer.</p>';
  dlg.innerHTML = `<div class="clipbox lbox">
    <h4>Prueba de nivel</h4>
    <p class="msub">Input: ${esc(input)}${store.state?.device?.input ? ' · ' + esc(store.state.device.input) : ''}</p>
    <div class="lmeter"><div class="lzone"></div><div class="lbar" id="lBar"></div><i id="lPeak"></i></div>
    <div class="lscale"><span>${MINUS}60</span><span>${MINUS}24</span><span class="z">${MINUS}12 · zona buena · ${MINUS}6</span><span>0</span></div>
    ${step}
    <div class="btns"><button type="button" class="btn" id="lClose">Cerrar</button>
      <button type="button" class="btn pri" id="lGo" ${phase === 'quiet' || phase === 'loud' ? 'disabled' : ''}>${result ? 'Probar otra vez' : 'Empezar'}</button></div>
  </div>`;
  dlg.querySelector('#lClose').addEventListener('click', close);
  dlg.querySelector('#lGo').addEventListener('click', start);
}

let hold = -100, holdT = 0;
on('tick', (t) => {
  if (!dlg || !t) return;
  const db = typeof t.inputDb === 'number' ? t.inputDb : -100;
  if (phase === 'quiet') quiet.push(db);
  else if (phase === 'loud') loud.push(db);
  const bar = dlg.querySelector('#lBar'), pk = dlg.querySelector('#lPeak');
  if (!bar) return;
  const now = performance.now();
  if (db > hold || now - holdT > 1500) { hold = db; holdT = now; }
  bar.style.width = pos(db) + '%';
  bar.className = 'lbar' + (db >= -1 ? ' clip' : db > -6 ? ' hot' : '');
  pk.style.left = pos(hold) + '%';
});

document.addEventListener('keydown', (e) => { if (e.key === 'Escape' && dlg) { e.stopPropagation(); close(); } }, true);
