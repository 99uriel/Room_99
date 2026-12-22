// Que protagonice: mientras suena esta toma, lo demás se baja solo y luego regresa.
import { call } from './bridge.js';
import { hooks, clipById } from './store.js';
import { esc, MINUS } from './kit.js';

const ROWS = [
  ['mine', 'Tus otras pistas', 'tu voz y lo demás que grabaste'],
  ['voice', 'La voz original', 'acompaña desde atrás'],
  ['guitars', 'Las guitarras originales', 'ahí viene el solo de la canción'],
  ['band', 'Bajo, batería y lo demás', 'la base; bájala poco'],
];
const START = { mine: -5, voice: -8, guitars: -12, band: -1 };
const label = (v) => (v < 0 ? MINUS + Math.abs(v) + ' dB' : 'igual');

export function openSpotlight(clipId) {
  const c = clipById(clipId)?.clip;
  if (!c || document.querySelector('.spdlg')) return;
  const was = c.spotlight || null, v = { ...START, ...was };
  const dlg = document.createElement('div');
  dlg.className = 'clipdlg vdlg spdlg';
  dlg.innerHTML = `<div class="clipbox vbox"><h4>Que protagonice · ${esc(c.name)}</h4>
    <p class="msub">Mientras suena esta toma, lo demás se baja. Al terminar todo regresa solo.</p>
    ${ROWS.map(([k, l, d]) => `<div class="vopt"><span>${l}<small>${d}</small></span><input type="range" class="mx-amt sprng" min="-18" max="0" step="0.5" value="${v[k]}" data-k="${k}" aria-label="${l}"><b class="num spv">${label(v[k])}</b></div>`).join('')}
    <div class="vbtns">${was ? '<button type="button" class="btn" id="spOff">Quitar</button>' : '<span></span>'}
      <button type="button" class="btn" id="spNo">Cancelar</button><button type="button" class="btn pri" id="spOk">Aplicar</button></div></div>`;
  document.body.appendChild(dlg);
  const fill = (r) => r.style.setProperty('--v', (+r.value + 18) / 18 * 100 + '%');
  dlg.querySelectorAll('.sprng').forEach((r) => { fill(r); r.addEventListener('input', () => { v[r.dataset.k] = +r.value; r.nextElementSibling.textContent = label(+r.value); fill(r); }); });
  const send = async (x) => { dlg.remove(); const st = await call('setSpotlight', clipId, x); if (st && !st.error) hooks.applyState(st); };
  dlg.querySelector('#spNo').addEventListener('click', () => dlg.remove());
  dlg.querySelector('#spOk').addEventListener('click', () => send(v));
  dlg.querySelector('#spOff')?.addEventListener('click', () => send(null));
}
