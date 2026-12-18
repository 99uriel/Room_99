// Utilidades compartidas: formatos, perillas, arrastre, menús y avisos.

export const MINUS = '−';   // para textos en Rockwell/Franklin (Cooper Black no lo tiene)
export const $ = (sel, root = document) => root.querySelector(sel);
export const clamp = (v, a, b) => Math.min(b, Math.max(a, v));

export function esc(s) {
  return String(s ?? '').replace(/[&<>"']/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));
}

// m:ss
export function fmtTime(sec) {
  sec = Math.max(0, sec || 0);
  const m = Math.floor(sec / 60), s = Math.floor(sec % 60);
  return m + ':' + String(s).padStart(2, '0');
}

// "−3.5 dB" (Rockwell)
export function fmtDb(db) {
  if (db <= -59.95) return MINUS + '∞ dB';
  const r = Math.round(db * 10) / 10;
  return (r < 0 ? MINUS : r > 0 ? '+' : '') + Math.abs(r).toFixed(1) + ' dB';
}

// C, L30, R20
export function fmtPan(p) {
  const v = Math.round((p || 0) * 100);
  return v === 0 ? 'C' : (v < 0 ? 'L' : 'R') + Math.abs(v);
}

// Curva del fader: 0 dB queda al 75 % del recorrido, +6 dB al final.
export function dbToPos(db) {
  db = clamp(db, -60, 6);
  return db >= 0 ? 0.75 + (db / 6) * 0.25 : 0.75 * Math.pow((db + 60) / 60, 2.5);
}
export function posToDb(p, q = 2) {
  p = clamp(p, 0, 1);
  const db = p >= 0.75 ? ((p - 0.75) / 0.25) * 6 : 60 * Math.pow(p / 0.75, 1 / 2.5) - 60;
  return Math.round(db * q) / q; // pasos de 1/q dB (0.5 por omisión)
}

// ── perilla de paneo (arco + L/R + valor) ──
const CX = 23, CY = 21, R = 19;
function arcPoint(deg) {
  const a = (deg * Math.PI) / 180;
  return [(CX + R * Math.sin(a)).toFixed(2), (CY - R * Math.cos(a)).toFixed(2)];
}
export function panHtml(pan) {
  return `<svg viewBox="0 0 46 46" width="46" height="46"><path class="tk" d="M9.57,34.43 A19,19 0 1 1 36.43,34.43"/><path class="fl" d=""/>` +
    `<line class="ctr" x1="23" y1="0" x2="23" y2="4.5"/><text class="lr" x="7" y="45">L</text><text class="val" x="23" y="45"></text>` +
    `<text class="lr" x="39" y="45">R</text></svg><i></i>`;
}
export function setPan(el, pan) {
  pan = clamp(pan || 0, -1, 1);
  if (el.dataset.pan === String(pan)) return;   // ya muestra ese valor
  el.dataset.pan = pan;
  const deg = pan * 135;
  const [x, y] = arcPoint(deg);
  el.querySelector('.fl').setAttribute('d', Math.abs(deg) < 0.5 ? '' : `M23,2 A19,19 0 0 ${deg > 0 ? 1 : 0} ${x},${y}`);
  el.querySelector('.val').textContent = fmtPan(pan);
  el.querySelector('i').style.setProperty('--a', deg.toFixed(1) + 'deg');
}

// ── arrastre con captura del puntero ──
// onMove(dx, dy, ev, sx, sy): dx/dy desde el inicio, sx/sy desde el movimiento anterior
// (para ajustes relativos, como el fino con Mayús). onEnd(moved, ev).
// Cuenta los arrastres activos en dragState.n
export const dragState = { n: 0, onIdle: null };
export function startDrag(ev, onMove, onEnd, el = ev.currentTarget) {
  if (ev.button !== 0) return;
  const x0 = ev.clientX, y0 = ev.clientY;
  let lx = x0, ly = y0, moved = false;
  dragState.n++;
  try { el.setPointerCapture(ev.pointerId); } catch (_) { /* nada */ }
  const move = (e) => {
    const dx = e.clientX - x0, dy = e.clientY - y0;
    if (!moved && Math.abs(dx) + Math.abs(dy) < 3) return;
    moved = true;
    onMove && onMove(dx, dy, e, e.clientX - lx, e.clientY - ly);
    lx = e.clientX; ly = e.clientY;
  };
  const up = (e) => {
    el.removeEventListener('pointermove', move);
    el.removeEventListener('pointerup', up);
    el.removeEventListener('pointercancel', up);
    dragState.n = Math.max(0, dragState.n - 1);
    onEnd && onEnd(moved, e);
    if (dragState.n === 0 && dragState.onIdle) dragState.onIdle();
  };
  el.addEventListener('pointermove', move);
  el.addEventListener('pointerup', up);
  el.addEventListener('pointercancel', up);
}

// ── envío "el último gana": como mucho una llamada por cuadro y una en camino por clave;
// lo que llega mientras tanto se reemplaza por lo más nuevo, y el último valor siempre se envía ──
const lanes = new Map();
export function sendLatest(key, fn) {
  let l = lanes.get(key);
  if (!l) lanes.set(key, (l = { busy: false, next: null, at: -1e9, raf: 0 }));
  l.next = fn;
  pump(l);
}
function pump(l) {
  if (l.busy || l.raf || !l.next) return;
  const now = performance.now();
  if (now - l.at < 15) { l.raf = requestAnimationFrame(() => { l.raf = 0; pump(l); }); return; }
  const f = l.next;
  l.next = null;
  l.busy = true;
  l.at = now;
  let done = false;
  const finish = () => {
    if (done) return; done = true;
    l.busy = false;
    pump(l);
  };
  const t = setTimeout(finish, 2000); // si el motor no contesta, no nos quedamos trabados
  Promise.resolve().then(f).catch((e) => console.error(e)).finally(() => { clearTimeout(t); finish(); });
}
// ¿hay un valor más nuevo esperando? (entonces no conviene pisar la UI con la respuesta vieja)
export const hasNext = (key) => !!lanes.get(key)?.next;

// ── avisos ──
export function toast(message, kind = 'info') {
  const box = document.getElementById('toasts');
  const t = document.createElement('div');
  t.className = 'toast' + (kind === 'error' ? ' error' : '');
  t.textContent = message;
  box.appendChild(t);
  while (box.children.length > 3) box.firstChild.remove();
  const ms = kind === 'error' ? 4200 : 2600;
  setTimeout(() => { t.classList.add('out'); setTimeout(() => t.remove(), 450); }, ms);
}

// ── menús flotantes ──
// items: { label, sub?, checked?, danger?, act?, disabled?, onClick } | { head } | { text } | { sep:true }
let menuEl = null, menuCleanup = null, menuAnchor = null;
export function closeMenu() {
  if (menuCleanup) menuCleanup();
  menuCleanup = null;
  if (menuEl) menuEl.remove();
  menuEl = null;
  menuAnchor = null;
}
export const menuOpen = () => !!menuEl;
export const menuIsFor = (el) => !!menuEl && menuAnchor === el;
export function openMenu(anchor, items, { at = null, prefer = 'below', align = 'left' } = {}) {
  closeMenu();
  const m = document.createElement('div');
  m.className = 'menu';
  m.setAttribute('role', 'menu');
  for (const it of items) {
    if (it.sep) { m.appendChild(document.createElement('hr')); continue; }
    if (it.head) { const h = document.createElement('div'); h.className = 'mh'; h.textContent = it.head; m.appendChild(h); continue; }
    if (it.text) { const h = document.createElement('div'); h.className = 'mt'; h.textContent = it.text; m.appendChild(h); continue; }
    const b = document.createElement('button');
    b.type = 'button';
    if (it.danger) b.classList.add('danger');
    if (it.act) b.classList.add('act');
    b.disabled = !!it.disabled;
    b.innerHTML = `<span class="ck">${it.checked ? '✓' : ''}</span><span>${esc(it.label)}</span>${it.sub ? `<span class="ms">${esc(it.sub)}</span>` : ''}`;
    b.addEventListener('click', (e) => {
      e.stopPropagation();
      if (it.keepOpen) { it.onClick && it.onClick(b); return; }
      closeMenu();
      it.onClick && it.onClick();
    });
    m.appendChild(b);
  }
  document.body.appendChild(m);
  menuEl = m;
  menuAnchor = anchor;
  // posición
  const r = at ? { left: at.x, right: at.x, top: at.y, bottom: at.y } : anchor.getBoundingClientRect();
  const mw = m.offsetWidth, mh = m.offsetHeight;
  const vw = innerWidth, vh = innerHeight;
  let left = align === 'right' ? r.right - mw : r.left;
  left = clamp(left, 8, vw - mw - 8);
  let top = prefer === 'above' ? r.top - mh - 6 : r.bottom + 6;
  if (top + mh > vh - 8) top = r.top - mh - 6;
  if (top < 8) top = Math.min(r.bottom + 6, vh - mh - 8);
  m.style.left = left + 'px';
  m.style.top = Math.max(8, top) + 'px';
  const outside = (e) => { if (!m.contains(e.target) && !(anchor && anchor.contains(e.target))) closeMenu(); };
  const key = (e) => { if (e.key === 'Escape') { e.stopPropagation(); closeMenu(); } };
  setTimeout(() => document.addEventListener('pointerdown', outside, true), 0);
  document.addEventListener('keydown', key, true);
  addEventListener('resize', closeMenu);
  menuCleanup = () => {
    document.removeEventListener('pointerdown', outside, true);
    document.removeEventListener('keydown', key, true);
    removeEventListener('resize', closeMenu);
  };
  return m;
}
