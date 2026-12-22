/* Hidden secrets in the fields of the All settings page. The server sends
 * __kept_<n><style>__ for each; a field shows dots, and putBack() turns the dots
 * of what was typed into the same words again. When it is not sure which secret
 * some dots stand for, it returns an Error: a guess could give one server the
 * password of another, or save the dots as text.
 * Used by settings.html and tested by tests/test_kept.js. */
(function (root) {
  'use strict';

  const DOT = '\u2022', DOTS = DOT.repeat(8);
  const KEPT = /__kept_\d+[apsd]__/g;
  const show = (s) => String(s).replace(KEPT, DOTS);
  const PARTLY = 'A saved password in this field (shown as dots) was changed in part. Type it whole, or undo the change.';

  function putBack(typed, before) {
    const kept = String(before).match(KEPT) || [];
    const parts = typed.split(DOTS);
    // As many dots as there were, whole and in their order, or none at all.
    if (parts.some((p) => p.includes(DOT)) || (parts.length > 1 && parts.length - 1 !== kept.length)) return new Error(PARTLY);
    return parts.map((p, i) => (i ? kept[i - 1] : '') + p).join('');
  }

  // The same for a list with a value on each line, of which some may be gone or new.
  function putBackLines(typed, before) {
    const free = before.map((b, i) => i);
    const shown = before.map(show);
    const out = [];
    const open = [];
    typed.forEach((line, at) => {
      if (!line.includes(DOT)) {
        out[at] = line;
        const i = free.find((n) => before[n] === line);
        if (i !== undefined) free.splice(free.indexOf(i), 1);
        return;
      }
      const like = free.filter((n) => shown[n] === line);
      // Lines that look the same can hide different passwords: none may be missing.
      const same = new Set(like.map((n) => before[n]));
      const wanted = typed.filter((l) => l === line).length;
      if (like.length && (same.size === 1 || shown.filter((s) => s === line).length === wanted)) {
        out[at] = before[like[0]];
        free.splice(free.indexOf(like[0]), 1);
      } else {
        open.push(at);
      }
    });
    for (const at of open) {
      // A changed line is matched by its place, which is sure only when no other line changed.
      const back = typed.length === before.length && typed.every((l, i) => i === at || l === shown[i]) ? putBack(typed[at], before[at]) : new Error(PARTLY);
      if (back instanceof Error) return back;
      out[at] = back;
    }
    return out;
  }

  const api = { DOTS, show, putBack, putBackLines };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.Kept = api;
})(this);
