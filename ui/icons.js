// Iconos de línea de Room 99 (24×24, heredan el color del texto).
const I = {
  mic: '<rect x="9" y="3" width="6" height="11" rx="3"/><path d="M5.5 11.5a6.5 6.5 0 0 0 13 0M12 18v3"/>',
  coro: '<rect x="5" y="4" width="5" height="9" rx="2.5"/><rect x="14" y="4" width="5" height="9" rx="2.5"/><path d="M3 11.5c0 3 2 5 4.5 5s4.5-2 4.5-5c0 3 2 5 4.5 5s4.5-2 4.5-5M7.5 16.5V20M16.5 16.5V20"/>',
  gtr: '<path d="M20 4l-7.6 7.6M18.3 2.8l2.9 2.9"/><path d="M12.6 11.4c-1.1-1.1-2.8-1-3.8-.1-.6.5-.8 1.2-1.5 1.5-.9.4-1.9.2-2.9 1.2-1.6 1.6-1.5 4.2.1 5.8s4.1 1.7 5.7.1c1-1 .8-2 1.2-2.9.3-.7 1-.9 1.5-1.5.9-1 .9-2.9-.3-4.1z"/><circle cx="9" cy="15.2" r="1.1"/>',
  bass: '<path d="M20.5 3.5L12.5 11.5M17 3.8l1.2 1.2M19.2 6l1.2 1.2"/><path d="M13 11c-1.4-1.6-3.4-1.2-4.3 0-.7.9-.5 1.7-1.4 2.2-1 .5-2 .3-2.9 1.4-1.3 1.6-1 3.9.4 5.2s3.7 1.5 5.1.1c1-1 .8-2 1.3-2.9.5-1 1.5-.8 2.2-1.6 1-1.2.8-3.2-.4-4.4zM7.5 17l1.5-1.5"/>',
  pno: '<rect x="3" y="5" width="18" height="14" rx="2"/><path d="M9 11.5V19M15 11.5V19M7.8 5v6.5h2.4V5M13.8 5v6.5h2.4V5"/>',
  drm: '<ellipse cx="12" cy="11" rx="8" ry="3.2"/><path d="M4 11v6c0 1.8 3.6 3.2 8 3.2s8-1.4 8-3.2v-6M8 8.2L3.5 3M16 8.2L20.5 3"/>',
  disc: '<circle cx="12" cy="12" r="9"/><circle cx="12" cy="12" r="2.6"/><path d="M12 6a6 6 0 0 1 6 6"/>',
  wave: '<path d="M4 10v4M8 6.5v11M12 9v6M16 4.5v15M20 10v4"/>',
  fork: '<path d="M8 3v6.5a4 4 0 0 0 8 0V3M12 13.5V21"/>',
  note: '<circle cx="7" cy="17.5" r="2.6"/><circle cx="17" cy="15.5" r="2.6"/><path d="M9.6 17.5V6l10-2v11.5"/>',
  spk: '<path d="M11 4l1.7 5.3L18 11l-5.3 1.7L11 18l-1.7-5.3L4 11l5.3-1.7zM18.5 16l.8 2.2 2.2.8-2.2.8-.8 2.2-.8-2.2-2.2-.8 2.2-.8z"/>',
  dial: '<path d="M5.6 18a9 9 0 1 1 12.8 0"/><path d="M12 12l4-4.5"/><circle cx="12" cy="12" r="1.4"/>',
  undo: '<path d="M9 14L4 9l5-5"/><path d="M4 9h10.5a5.5 5.5 0 0 1 0 11H11"/>',
  redo: '<path d="M15 14l5-5-5-5"/><path d="M20 9H9.5a5.5 5.5 0 0 0 0 11H13"/>',
  save: '<path d="M5 4h11l4 4v12H4V5a1 1 0 0 1 1-1z"/><path d="M8 4v5h7V4M8 20v-6h8v6"/>',
  start: '<path fill="currentColor" stroke="none" d="M5 5h2.6v14H5zM19 6v12l-9-6z"/>',
  play: '<path fill="currentColor" d="M8 5.5v13l11-6.5z"/>',
  stop: '<rect x="6" y="6" width="12" height="12" rx="2" fill="currentColor" stroke="none"/>',
  loop: '<path d="M4 11.5V10a3.5 3.5 0 0 1 3.5-3.5H19M16 3.5l3 3-3 3M20 12.5V14a3.5 3.5 0 0 1-3.5 3.5H5M8 20.5l-3-3 3-3"/>',
  metro: '<path d="M9 4h6l3.5 16h-13zM12 15l5-9M7 15h10"/>',
  plus: '<path d="M12 5v14M5 12h14"/>',
  down: '<path d="M6 10l6 6 6-6"/>',
};
export const ic = (n) => `<svg class="ic" viewBox="0 0 24 24" aria-hidden="true">${I[n] || I.wave}</svg>`;

// los botones fijos de index.html traen data-ic="nombre"
for (const el of document.querySelectorAll('[data-ic]')) el.insertAdjacentHTML('afterbegin', ic(el.dataset.ic));
