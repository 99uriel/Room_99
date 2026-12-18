// Clip para redes: elige el pedazo (el bucle), título, texto y foto opcional; el motor arma el MP4 vertical.
import { call } from './bridge.js';
import { store } from './store.js';
import { fmtTime, esc } from './kit.js';

const MAX = 90;

// El pedazo: el bucle si hay uno marcado; si no, 30 s desde el cabezal.
function range() {
  const t = store.tick, L = store.state?.length || 60;
  let a, b, fromLoop = t.loopEnd - t.loopStart >= 3;
  if (fromLoop) { a = t.loopStart; b = t.loopEnd; }
  else { a = Math.max(0, Math.min(+t.position || 0, L - 30)); b = Math.min(L, a + 30); }
  const cut = b - a > MAX;
  if (cut) b = a + MAX;
  return { a, b, fromLoop, cut };
}

export function openClipDialog(run) {
  const r = range();
  let photo = null;
  const wrap = document.createElement('div');
  wrap.className = 'clipdlg';
  wrap.innerHTML = `<form class="clipbox">
    <h4>Clip para redes</h4>
    <p class="cr">Del <b>${fmtTime(r.a)}</b> al <b>${fmtTime(r.b)}</b> · ${Math.round(r.b - r.a)} s${r.cut ? ' (máximo 90 s)' : ''}</p>
    <p class="hint">${r.fromLoop ? 'Es el pedazo del bucle.' : 'No hay bucle: son 30 s desde el cabezal. Para elegir el pedazo, arrastra sobre la regla.'}</p>
    <label>Título<input name="t" maxlength="40" value="${esc(store.state?.session?.name || '')}" autocomplete="off"></label>
    <label>Texto de abajo<input name="s" maxlength="40" value="Cover" autocomplete="off"></label>
    <div class="cph"><span>Fondo: <b class="pn">colores de Room 99</b></span><button type="button" class="btn" data-p>Elegir foto…</button><button type="button" class="btn" data-q hidden>Quitar</button></div>
    <div class="btns"><button type="button" class="btn" data-x>Cancelar</button><button class="btn pri">Crear video</button></div>
  </form>`;
  document.body.appendChild(wrap);
  const f = wrap.querySelector('form'), pn = wrap.querySelector('.pn'), q = wrap.querySelector('[data-q]');
  const close = () => { wrap.remove(); removeEventListener('keydown', key, true); };
  const key = (e) => { if (e.key === 'Escape') { e.stopPropagation(); close(); } else e.stopPropagation(); };
  addEventListener('keydown', key, true);
  wrap.addEventListener('click', (e) => { if (e.target === wrap) close(); });
  wrap.querySelector('[data-x]').onclick = close;
  wrap.querySelector('[data-p]').onclick = async () => {
    const p = await call('pickPhoto');
    if (p && p.path) { photo = p.path; pn.textContent = p.name; q.hidden = false; }
  };
  q.onclick = () => { photo = null; pn.textContent = 'colores de Room 99'; q.hidden = true; };
  f.onsubmit = (e) => {
    e.preventDefault();
    const opts = { start: r.a, end: r.b, title: f.t.value.trim(), subtitle: f.s.value.trim(), photo: photo || '' };
    close();
    run(opts);
  };
  f.t.focus();
  f.t.select();
}
