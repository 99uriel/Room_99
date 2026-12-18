// Pantalla de carga (animación del pedal 99) e Inicio: + Nuevo proyecto y proyectos guardados.
import { call } from './bridge.js';
import { toast } from './kit.js';

const PEDAL = `<svg class="pd" viewBox="0 0 256 256" aria-hidden="true">
  <rect x="54" y="12" width="148" height="232" rx="32" fill="#261B15"/>
  <rect x="60" y="18" width="136" height="220" rx="26" fill="#BB7935"/>
  <g class="k k1"><path fill="#08080A" fill-rule="evenodd" d="M126,72 A26,26 0 1 0 89.01,95.56 C96.88,103.2 97.92,116.2 94.28,125.3 C116.12,120.1 126,101.9 126,72 Z M91.16,72 A8.84,8.84 0 1 0 108.84,72 A8.84,8.84 0 1 0 91.16,72 Z"/></g>
  <g class="k k2"><path fill="#08080A" fill-rule="evenodd" d="M183,72 A26,26 0 1 0 146.01,95.56 C153.88,103.2 154.92,116.2 151.28,125.3 C173.12,120.1 183,101.9 183,72 Z M148.16,72 A8.84,8.84 0 1 0 165.84,72 A8.84,8.84 0 1 0 148.16,72 Z"/></g>
  <circle class="led" cx="128" cy="36" r="7"/>
  <g class="fs"><circle cx="128" cy="192" r="27" fill="#ECD8B8"/><circle cx="128" cy="192" r="15" fill="none" stroke="#BB7935" stroke-width="5"/></g>
</svg>`;

const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

function when(ms) {
  const d = new Date(ms), mins = (Date.now() - ms) / 60000;
  if (mins < 1) return 'hace un momento';
  if (mins < 60) return `hace ${Math.round(mins)} min`;
  if (mins < 24 * 60) return `hace ${Math.round(mins / 60)} h`;
  if (mins < 48 * 60) return 'ayer';
  return d.toLocaleDateString('es-MX', { day: 'numeric', month: 'short', year: 'numeric' });
}

export function initHome({ onState }) {
  document.body.insertAdjacentHTML('beforeend', `
    <div class="splash" id="splash">${PEDAL}<b>ROOM 99</b><i class="bar"><i></i></i></div>
    <div class="home" id="home" hidden>
      <div class="hm-in">
        <div class="hm-top">${PEDAL}<div><b>ROOM 99</b><small>Tu cuarto para grabar covers</small></div>
          <button class="hm-x" id="hmClose" title="Volver al proyecto (Esc)" hidden>Volver al proyecto</button></div>
        <button class="hm-new" id="hmNew"><span>+</span><div><b>Nuevo proyecto</b><small>Empieza un cover desde cero</small></div></button>
        <form class="hm-form" id="hmForm" hidden>
          <input id="hmName" maxlength="60" placeholder="Nombre de la canción" autocomplete="off">
          <button class="btn pri" type="submit">Crear</button><button class="btn" type="button" id="hmCancel">Cancelar</button>
        </form>
        <h3>Proyectos guardados</h3>
        <div class="hm-list" id="hmList"></div>
      </div>
    </div>`);

  const home = document.getElementById('home'), list = document.getElementById('hmList');
  const form = document.getElementById('hmForm'), name = document.getElementById('hmName');
  const closeBtn = document.getElementById('hmClose');
  let opened = false;   // ya hay un proyecto abierto desde Inicio (se puede volver con Esc)

  async function show(given) {
    const projects = Array.isArray(given) ? given : await call('listProjects').catch(() => []);
    list.innerHTML = projects.length ? projects.map((p) => `
      <button class="hm-card${p.current ? ' cur' : ''}" data-name="${esc(p.name)}">
        <svg viewBox="0 0 40 24" preserveAspectRatio="none" class="wv"><path d="M0 12h4l2-7 3 14 3-10 3 6 2-3h3l2-8 3 16 3-11 2 5 3-2h7"/></svg>
        <b>${esc(p.name)}</b><small>${p.current ? 'Abierto · ' : ''}${when(p.modified)}</small>
        ${p.current ? '' : `<span class="hm-del" role="button" title="Borrar proyecto"><svg viewBox="0 0 16 16" fill="none" stroke="currentColor" stroke-width="1.6" stroke-linecap="round"><path d="M3 4.5h10M6.5 4.5V3h3v1.5M4.5 4.5l.6 8.5h5.8l.6-8.5"/></svg></span>`}
        <span class="hm-ask">¿Borrar? Se va a la papelera <span class="btn pri" data-act="yes">Borrar</span><span class="btn" data-act="no">No</span></span>
      </button>`).join('') : '<p class="hm-empty">Aún no tienes proyectos. Crea el primero.</p>';
    closeBtn.hidden = !opened;
    home.hidden = false;
  }
  const hide = () => { home.hidden = true; form.hidden = true; };

  async function open(fn, arg) {
    const r = await call(fn, arg);
    if (!r || r.error) { toast(r ? r.error : 'No se pudo abrir el proyecto', 'error'); return; }
    onState(r);
    opened = true;
    hide();
  }

  list.addEventListener('click', async (e) => {
    const c = e.target.closest('.hm-card');
    if (!c) return;
    if (e.target.closest('.hm-del')) { list.querySelectorAll('.ask').forEach((x) => x.classList.remove('ask')); c.classList.add('ask'); return; }
    const act = e.target.closest('[data-act]');
    if (act) {
      c.classList.remove('ask');
      if (act.dataset.act === 'yes') {
        const r = await call('deleteProject', c.dataset.name);
        if (r && r.error) toast(r.error, 'error'); else { toast(`"${c.dataset.name}" se mandó a la papelera`); show(r); }
      }
      return;
    }
    if (!c.classList.contains('ask')) open('openProject', c.dataset.name);
  });
  document.getElementById('hmNew').addEventListener('click', () => { form.hidden = false; name.value = ''; name.focus(); });
  document.getElementById('hmCancel').addEventListener('click', () => { form.hidden = true; });
  form.addEventListener('submit', (e) => { e.preventDefault(); open('newProject', name.value.trim()); });
  closeBtn.addEventListener('click', hide);
  document.querySelector('.top .logo').addEventListener('click', show);
  document.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' && !home.hidden && opened) { e.stopPropagation(); hide(); }
  }, true);

  // La animación dura lo mismo aunque el motor ya esté listo, para que no parpadee.
  const splash = document.getElementById('splash');
  setTimeout(() => { show(); splash.classList.add('out'); setTimeout(() => splash.remove(), 450); }, 2100);
}
