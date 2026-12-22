/* Logins inside source URLs (rtsp://user:password@host/...). MediaMTX refuses a
 * URL whose login holds characters such as ? # / unless they are percent-encoded.
 * Used by index.html and tested by tests/test_logins.js. */
(function (root) {
  'use strict';

  // Characters MediaMTX takes as they are in a login; everything else must be
  // %XX. Checked with MediaMTX 1.23.0.
  const PLAIN = /[A-Za-z0-9\-._~!$&'()*+,;=:@]/;
  const URL_START = /\b[a-z][a-z0-9+]*:\/\//gi;

  // Encodes what has to be; an existing %XX stays as it is.
  function encodeLogin(login) {
    let out = '';
    for (let i = 0; i < login.length;) {
      if (/^%[0-9a-f]{2}/i.test(login.slice(i))) {
        out += login.slice(i, i + 3);
        i += 3;
        continue;
      }
      const ch = String.fromCodePoint(login.codePointAt(i));
      out += PLAIN.test(ch) ? ch : encodeURIComponent(ch);
      i += ch.length;
    }
    return out;
  }

  // The part of the line a URL starting at `from` can take: to the closing
  // quote when it is quoted, else to the first space.
  function urlEnd(line, from) {
    const quote = line[from - 1];
    if (quote === '"' || quote === "'") {
      const end = line.indexOf(quote, from);
      if (end >= 0) return end;
    }
    const space = line.slice(from).search(/\s/);
    return space < 0 ? line.length : from + space;
  }

  const HOST = /^(\[[0-9a-f:.]+\]|[a-z0-9._-]+)(:\d+)?$/i;
  const CLEAR_HOST = /^(\[.*\]|localhost|[a-z0-9_-]+(\.[a-z0-9_-]+)+)(:\d+)?$/i;

  // The login in what follows "://", or null without one. A URL ends its host at
  // the first / ? or #, but a password that is not encoded can hold those too.
  // unsure: the text can be read both ways.
  function loginOf(rest) {
    const authority = rest.split(/[/?#]/, 1)[0];
    const last = rest.lastIndexOf('@');
    const at = authority.lastIndexOf('@');
    if (last < 0) return null;
    if (at >= 0) {
      const host = authority.slice(at + 1);
      // "u:p@10.0.0.1/x?id=a@b" has its login; "u:p@s/w@h" can be a password p@s/w.
      if (last === at || CLEAR_HOST.test(host)) return { login: rest.slice(0, at) };
      return HOST.test(host) ? { login: rest.slice(0, last), unsure: true } : { login: rest.slice(0, last) };
    }
    // "host/a@b" and "host:8080/a@b" have no login, but "root:2024?x@h" can be one.
    if (!authority.includes(':')) return null;
    const port = /^[^:]*:(\d+)$/.exec(authority);
    if (port && Number(port[1]) <= 65535) return CLEAR_HOST.test(authority) ? null : { login: rest.slice(0, last), unsure: true };
    return { login: rest.slice(0, last) };
  }

  // Every login in the text that needs encoding: line number (from 1), the
  // characters to blame, and where it is, so it can be replaced. Those that are
  // unsure are only pointed out.
  function findBadLogins(text) {
    const found = [];
    let offset = 0;
    text.split('\n').forEach((line, i) => {
      if (!/^\s*#/.test(line)) {
        URL_START.lastIndex = 0;
        const m = URL_START.exec(line);
        if (m) {
          const start = m.index + m[0].length;
          const { login, unsure } = loginOf(line.slice(start, urlEnd(line, m.index))) || { login: '' };
          const fixed = encodeLogin(login);
          if (fixed !== login) {
            const bad = [...login.replace(/%[0-9a-f]{2}/gi, '')].filter((c) => !PLAIN.test(c));
            found.push({
              line: i + 1,
              chars: [...new Set(bad)],
              start: offset + start,
              end: offset + start + login.length,
              fixed,
              unsure: !!unsure
            });
          }
        }
      }
      offset += line.length + 1;
    });
    return found;
  }

  function fixLogins(text) {
    for (const b of findBadLogins(text).filter((x) => !x.unsure).reverse())
      text = text.slice(0, b.start) + b.fixed + text.slice(b.end);
    return text;
  }

  const api = { encodeLogin, findBadLogins, fixLogins };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.Logins = api;
})(this);
