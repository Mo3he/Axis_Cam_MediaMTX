/* The Live and Recordings pages for viewer accounts: opened with ?view (from
 * view.html) they use only view.cgi and leave out what needs an administrator.
 * This only tidies the page; the web server refuses config.cgi to viewers.
 * A viewer who opens a page without ?view is sent to it: the pages wait for
 * `ready` before they ask config.cgi, which would bring up the login window. */
const VIEWER = new URLSearchParams(location.search).has('view');

if (VIEWER) {
  const css = document.createElement('style');
  css.textContent = '[data-admin], #check-update, #update-notice { display: none !important; }';
  document.head.appendChild(css);
  document.addEventListener('DOMContentLoaded', () => {
    for (const a of document.querySelectorAll('nav a[href$=".html"]:not([data-admin])')) a.setAttribute('href', a.getAttribute('href') + '?view'); // the icons go by the start of href
  });
}

const ready = VIEWER ? Promise.resolve() : fetch('/axis-cgi/usergroup.cgi', { cache: 'no-store' })
  .then((res) => (res.ok ? res.text() : ''))
  .then((text) => { // the name of the account, then its groups on the next line
    const groups = text.split('\n').slice(1).join(' ').split(/\s+/);
    if (!groups.includes('viewer') || groups.includes('admin')) return undefined;
    const to = new URL(/\/(live|recordings)\.html$/.test(location.pathname) ? location.href : 'live.html', location.href);
    to.searchParams.set('view', '');
    location.replace(to);
    return new Promise(() => {}); // the page is on its way out
  })
  .catch(() => {});
