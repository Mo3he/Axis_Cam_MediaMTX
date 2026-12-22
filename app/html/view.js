/* The Live and Recordings pages for viewer accounts: opened with ?view (from
 * view.html) they use only view.cgi and leave out what needs an administrator.
 * This only tidies the page; the web server refuses config.cgi to viewers. */
const VIEWER = new URLSearchParams(location.search).has('view');

if (VIEWER) {
  const css = document.createElement('style');
  css.textContent = '[data-admin] { display: none !important; }';
  document.head.appendChild(css);
  document.addEventListener('DOMContentLoaded', () => {
    for (const a of document.querySelectorAll('nav a[href$=".html"]:not([data-admin])')) a.search = '?view';
  });
}
