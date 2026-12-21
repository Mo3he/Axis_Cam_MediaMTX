/* The time arithmetic of the Recordings page: days, parts, gaps and the ruler, in
 * the browser's time zone. A day is from one local midnight to the next, so it
 * has 23 or 25 hours when the clock changes. Times are milliseconds.
 * Used by recordings.html and tested by tests/test_footage.js. */
(function (root) {
  'use strict';

  const pad = (n) => String(n).padStart(2, '0');

  const dayKey = (ms) => {
    const d = new Date(ms);
    return d.getFullYear() + '-' + pad(d.getMonth() + 1) + '-' + pad(d.getDate());
  };

  // Midnight that begins the day "2026-03-29", or the day `add` days later.
  function dayStart(key, add) {
    const [y, m, d] = key.split('-').map(Number);
    return new Date(y, m - 1, d + (add || 0)).getTime();
  }

  const clock = (ms) => {
    const d = new Date(ms);
    return pad(d.getHours()) + ':' + pad(d.getMinutes()) + ':' + pad(d.getSeconds());
  };

  // "14:30" or "14:30:15" on that day; as the end of a clip, 00:00 is the next midnight.
  function atClock(key, text, isEnd) {
    const m = /^(\d{1,2}):(\d{2})(?::(\d{2}))?/.exec(text || '');
    if (!m) return NaN;
    const [y, mo, d] = key.split('-').map(Number);
    const ms = new Date(y, mo - 1, d, +m[1], +m[2], +(m[3] || 0)).getTime();
    return isEnd && ms === dayStart(key) ? dayStart(key, 1) : ms;
  }

  function length(ms) {
    const sec = Math.round(ms / 1000);
    const h = Math.floor(sec / 3600), min = Math.floor((sec % 3600) / 60), s = sec % 60;
    return (h ? h + 'h ' : '') + (h || min ? min + 'm ' : '') + s + 's';
  }

  // The days that action=days found something on: [[from, to], ...] in units of seconds.
  function daysOf(ranges, unit) {
    const days = new Set();
    for (const [from, to] of ranges) {
      const end = to * unit * 1000;
      for (let key = dayKey(from * unit * 1000); dayStart(key) < end; key = dayKey(dayStart(key, 1))) days.add(key);
    }
    return days;
  }

  // What the playback server lists, as parts of the day, in order.
  function partsOf(list, from, to) {
    return list.map((e) => {
      const ms = Date.parse(e.start);
      // Cut to milliseconds it would be before the first picture, where there is nothing.
      const start = /\.\d{3}\d*[1-9]/.test(e.start) ? ms + 1 : ms;
      return { start, end: ms + e.duration * 1000 };
    }).filter((p) => p.end > from && p.start < to && p.end > p.start).sort((a, b) => a.start - b.start);
  }

  // Index of the part that has this time, else of the next one; parts.length after the last.
  function partAt(parts, t) {
    let lo = 0, hi = parts.length;
    while (lo < hi) {
      const mid = (lo + hi) >> 1;
      if (parts[mid].end <= t) lo = mid + 1; else hi = mid;
    }
    return lo;
  }

  // What is recorded between two times. A clip ends at a gap, so each is a file.
  const piecesOf = (parts, from, to) => parts
    .map((p) => ({ start: Math.max(p.start, from), end: Math.min(p.end, to) }))
    .filter((p) => p.end > p.start);

  // Boxes to draw, in fractions of the view. Parts closer than `min` become one, so
  // thousands of them are no more boxes than there are pixels.
  function boxesOf(parts, from, to, min) {
    const out = [];
    for (const p of piecesOf(parts, from, to)) {
      const a = (p.start - from) / (to - from), b = (p.end - from) / (to - from);
      const last = out[out.length - 1];
      if (last && a - last.to < min) last.to = Math.max(last.to, b);
      else out.push({ from: a, to: b });
    }
    for (const box of out) if (box.to - box.from < min) box.to = box.from + min;
    return out;
  }

  const STEPS = [10, 30, 60, 300, 600, 1800, 3600, 7200, 10800, 21600].map((s) => s * 1000);

  // The marks of the ruler: at most `most`, at round times of the local clock.
  function ticksOf(from, to, most) {
    const step = STEPS.find((s) => (to - from) / s <= most) || STEPS[STEPS.length - 1];
    const small = Math.min(step, 900e3);
    const out = [];
    for (let t = Math.ceil(from / small) * small; t <= to; t += small) {
      const d = new Date(t);
      const ofDay = ((d.getHours() * 60 + d.getMinutes()) * 60 + d.getSeconds()) * 1000;
      if (ofDay % step === 0) out.push({ at: t, label: step < 60e3 ? clock(t) : clock(t).slice(0, 5) });
    }
    return out;
  }

  // The weeks of a month, Monday first, with null outside it.
  function weeksOf(year, month) {
    const days = new Date(year, month + 1, 0).getDate();
    const cells = Array((new Date(year, month, 1).getDay() + 6) % 7).fill(null);
    for (let d = 1; d <= days; d++) cells.push(year + '-' + pad(month + 1) + '-' + pad(d));
    while (cells.length % 7) cells.push(null);
    return Array.from({ length: cells.length / 7 }, (_, i) => cells.slice(i * 7, i * 7 + 7));
  }

  // The offset of the device's clock in minutes, from a time it wrote itself.
  function offsetOf(text) {
    const m = /(Z|[+-]\d{2}:\d{2})$/.exec(text);
    if (!m) return null;
    if (m[1] === 'Z') return 0;
    return (m[1][0] === '-' ? -1 : 1) * (+m[1].slice(1, 3) * 60 + +m[1].slice(4));
  }

  // The video codec in the first bytes of an MP4 file, as [name, codec text].
  function codecOf(bytes) {
    const text = Array.from(bytes, (b) => String.fromCharCode(b)).join('');
    const hex = (n) => n.toString(16).padStart(2, '0');
    let at = text.indexOf('avcC');
    if (at >= 0) return ['H.264', 'avc1.' + hex(bytes[at + 5]) + hex(bytes[at + 6]) + hex(bytes[at + 7])];
    at = text.indexOf('hvcC');
    if (at >= 0) return ['H.265', 'hvc1.' + (bytes[at + 5] & 31) + '.6.' + (bytes[at + 5] & 32 ? 'H' : 'L') + bytes[at + 16] + '.B0'];
    if (text.includes('av01')) return ['AV1', 'av01.0.08M.08'];
    if (text.includes('vp09')) return ['VP9', 'vp09.00.10.08'];
    if (text.includes('mp4v')) return ['MPEG-4 or Motion JPEG', 'mp4v.6C'];
    return null;
  }

  const api = { dayKey, dayStart, clock, atClock, length, daysOf, partsOf, partAt, piecesOf, boxesOf, ticksOf, weeksOf, offsetOf, codecOf };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.Footage = api;
})(this);
