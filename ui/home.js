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

const TRASH = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M4 7h16M10 11v6M14 11v6M5.5 7l1 12.5a1.5 1.5 0 0 0 1.5 1.5h8a1.5 1.5 0 0 0 1.5-1.5L18.5 7M9 7V4.5A1.5 1.5 0 0 1 10.5 3h3A1.5 1.5 0 0 1 15 4.5V7"/></svg>';
const PENCIL = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M4 20h4L19 9a2.8 2.8 0 0 0-4-4L4 16v4z"/><path d="M13.5 6.5l4 4"/></svg>';
const CLOCK = '<svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M3.5 12a8.5 8.5 0 1 0 2.5-6"/><path d="M3 4v4.5h4.5"/><path d="M12 7.5V12l3 2"/></svg>';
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
      <div class="hm-dlg" id="hmDlg" hidden></div>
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
        <span class="hm-acts">
          <span class="hm-ic" role="button" data-act="backups" title="Respaldos">${CLOCK}</span>
          <span class="hm-ic" role="button" data-act="rename" title="Renombrar">${PENCIL}</span>
          ${p.current ? '' : `<span class="hm-ic del" role="button" data-act="delete" title="Borrar">${TRASH}</span>`}
        </span>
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

  // Ventana al centro: dice qué proyecto es y resalta su tarjeta detrás.
  const dlg = document.getElementById('hmDlg');
  let dlgCard = null;
  function closeDlg() { dlg.hidden = true; home.classList.remove('dlg'); if (dlgCard) dlgCard.classList.remove('focus'); dlgCard = null; }
  async function ask(card, kind) {
    const n = card.dataset.name;
    const backups = kind === 'backups' ? await call('listBackups', n).catch(() => []) : [];
    dlgCard = card; card.classList.add('focus');
    dlg.innerHTML = kind === 'backups' ? `
      <form class="hm-box"><h4>Respaldos</h4>
        <div class="hm-bk">${backups.length ? backups.map((b, i) => `<label><input type="radio" name="bk" value="${esc(b.file)}"${i ? '' : ' checked'}>
          <span>${new Date(b.modified).toLocaleString('es-MX', { day: 'numeric', month: 'short', hour: '2-digit', minute: '2-digit' })}</span><small>${when(b.modified)}</small></label>`).join('')
          : '<p>Todavía no hay respaldos. Se hace uno al abrir el proyecto y cada 10 minutos.</p>'}</div>
        <div class="hm-btns"><button type="button" class="btn" data-x>Cancelar</button>${backups.length ? '<button class="btn pri">Restaurar</button>' : ''}</div></form>` : kind === 'delete' ? `
      <form class="hm-box"><h4>Borrar este proyecto</h4>
        <div class="hm-btns"><button type="button" class="btn" data-x>Cancelar</button><button class="btn danger">Borrar</button></div></form>` : `
      <form class="hm-box"><h4>Renombrar proyecto</h4>
        <input maxlength="60" value="${esc(n)}" placeholder="Nuevo nombre" autocomplete="off">
        <div class="hm-btns"><button type="button" class="btn" data-x>Cancelar</button><button class="btn pri">Guardar</button></div></form>`;
    dlg.hidden = false; home.classList.add('dlg');
    // Al centro, pero sin encimarse en la tarjeta: debajo de ella, o arriba si no cabe.
    const box = dlg.querySelector('.hm-box'), r = card.getBoundingClientRect(), h = box.offsetHeight, gap = 24;
    let top = (innerHeight - h) / 2;
    if (top < r.bottom + gap && top + h > r.top - gap) top = r.bottom + gap + h <= innerHeight ? r.bottom + gap : Math.max(8, r.top - gap - h);
    box.style.marginTop = top + 'px';
    const inp = dlg.querySelector('input');
    if (inp && kind === 'rename') { inp.focus(); inp.select(); } else (dlg.querySelector('.danger, .pri') || dlg.querySelector('[data-x]')).focus();
    dlg.querySelector('[data-x]').onclick = closeDlg;
    dlg.querySelector('form').onsubmit = async (e) => {
      e.preventDefault();
      if (kind === 'backups') {
        const file = dlg.querySelector('input[name=bk]:checked')?.value;
        if (!file) return;
        const r = await call('restoreBackup', n, file);
        if (!r || r.error) { toast(r ? r.error : 'No se pudo restaurar', 'error'); return; }
        closeDlg();
        if (card.classList.contains('cur')) onState(r.state);
        toast('Respaldo restaurado');
        show();
      } else if (kind === 'delete') {
        const r = await call('deleteProject', n);
        if (r && r.error) { toast(r.error, 'error'); return; }
        closeDlg(); toast(`"${n}" se mandó a la papelera`); show(r);
      } else {
        const to = inp.value.trim();
        if (!to || to === n) { closeDlg(); return; }
        const r = await call('renameProject', n, to);
        if (!r || r.error) { toast(r ? r.error : 'No se pudo renombrar', 'error'); return; }
        closeDlg();
        if (card.classList.contains('cur')) onState(r.state);
        show(r.list);
      }
    };
  }
  dlg.addEventListener('click', (e) => { if (e.target === dlg) closeDlg(); });

  list.addEventListener('click', (e) => {
    const c = e.target.closest('.hm-card');
    if (!c) return;
    const act = e.target.closest('[data-act]');
    if (act) ask(c, act.dataset.act);
    else open('openProject', c.dataset.name);
  });
  document.getElementById('hmNew').addEventListener('click', () => { form.hidden = false; name.value = ''; name.focus(); });
  document.getElementById('hmCancel').addEventListener('click', () => { form.hidden = true; });
  form.addEventListener('submit', (e) => { e.preventDefault(); open('newProject', name.value.trim()); });
  closeBtn.addEventListener('click', hide);
  document.querySelector('.top .logo').addEventListener('click', show);
  document.addEventListener('keydown', (e) => {
    if (e.key === 'Escape' && !dlg.hidden) { e.stopPropagation(); closeDlg(); return; }
    if (e.key === 'Escape' && !home.hidden && opened) { e.stopPropagation(); hide(); }
  }, true);

  // La animación dura lo mismo aunque el motor ya esté listo, para que no parpadee.
  const splash = document.getElementById('splash');
  setTimeout(() => { show(); splash.classList.add('out'); setTimeout(() => splash.remove(), 450); }, 2100);
}
