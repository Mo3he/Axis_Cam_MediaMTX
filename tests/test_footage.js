// Tests of app/html/footage.js, the time arithmetic of the Recordings page.
// tests/run.sh runs it in several time zones.
'use strict';
const assert = require('assert');
const F = require('../app/html/footage.js');
const HOUR = 3600e3, same = assert.deepStrictEqual;

// Any day in any zone: from midnight to midnight, the ruler at full hours only.
for (const key of ['2026-03-08', '2026-03-29', '2026-10-25', '2026-11-01', '2026-12-31', '2028-02-29']) {
  const from = F.dayStart(key), to = F.dayStart(key, 1);
  assert(F.dayKey(from) === key && F.dayKey(to - 1) === key && F.dayKey(to) !== key);
  assert.strictEqual(F.clock(from), '00:00:00');
  assert.strictEqual(F.atClock(key, '00:00', true), to); // as the end of a clip
  for (const t of F.ticksOf(from, to, 12)) assert(/^\d\d:00$/.test(t.label) && F.clock(t.at).startsWith(t.label));
}
const hours = (key) => (F.dayStart(key, 1) - F.dayStart(key)) / HOUR;
if (process.env.TZ === 'Europe/Stockholm') same(['2026-03-29', '2026-10-25', '2026-12-20'].map(hours), [23, 25, 24]);
if (process.env.TZ === 'America/New_York') same(['2026-03-08', '2026-11-01', '2026-03-29'].map(hours), [23, 25, 24]);
if (process.env.TZ === 'Asia/Kolkata') same(['2026-03-29', '2026-10-25'].map(hours), [24, 24]);

const day = '2026-12-20', from = F.dayStart(day), to = F.dayStart(day, 1);
const iso = (ms) => new Date(ms).toISOString();
const list = [
  { start: iso(from - 5000), duration: 10 },             // from the day before
  { start: iso(from + HOUR), duration: 60 },
  { start: iso(from + HOUR + 90e3), duration: 30 },
  { start: iso(to - 1000), duration: 10 },               // into the next day
  { start: iso(to + HOUR), duration: 10 }                // of another day
];
const parts = F.partsOf(list, from, to);
assert.strictEqual(parts.length, 4);
// Microseconds: cut to milliseconds it would ask for a time before the part.
same(F.partsOf([{ start: '2026-12-20T10:00:00.123456Z', duration: 1 }], 0, 9e15)[0].start, Date.parse('2026-12-20T10:00:00.124Z'));
same(F.partsOf([{ start: '2026-12-20T10:00:00.123000Z', duration: 1 }], 0, 9e15)[0].start, Date.parse('2026-12-20T10:00:00.123Z'));

same([from, from + HOUR + 10e3, from + HOUR + 70e3, from + 5 * HOUR, to + HOUR].map((t) => F.partAt(parts, t)), [0, 1, 2, 3, 4]);
same(F.piecesOf(parts, from + HOUR + 30e3, from + HOUR + 100e3),
  [{ start: from + HOUR + 30e3, end: from + HOUR + 60e3 }, { start: from + HOUR + 90e3, end: from + HOUR + 100e3 }]);
same(F.piecesOf(parts, from + 2 * HOUR, from + 3 * HOUR), []);

// A part a second for a whole day: still no more boxes than pixels.
const many = Array.from({ length: 43200 }, (_, i) => ({ start: from + i * 2000, end: from + i * 2000 + 1000 }));
assert(F.boxesOf(many, from, to, 1 / 1200).length <= 1200);
assert.strictEqual(F.boxesOf(many, from, from + 60e3, 1 / 1200).length, 30);

// Days of the calendar, from quarters of an hour.
const q = (ms) => Math.floor(ms / 900e3);
same([...F.daysOf([[q(to - HOUR), q(to + HOUR)]], 900)], [day, '2026-12-21']);
same([...F.daysOf([[q(from), q(to)]], 900)], [day]); // up to midnight, not into the next day

assert(F.weeksOf(2026, 1).length === 4 + 1 && F.weeksOf(2026, 1)[0][6] === '2026-02-01');
same(['2026-12-20T10:00:00+05:30', '2026-12-20T10:00:00-05:00', '2026-12-20T10:00:00Z', 'x'].map(F.offsetOf), [330, -300, 0, null]);
same([F.length(5000), F.length(65e3), F.length(3600e3)], ['5s', '1m 5s', '1h 0m 0s']);

const box = (name, ...bytes) => Uint8Array.from([0, 0, 0, 40, ...Buffer.from(name), ...bytes, ...Array(20).fill(0)]);
same(F.codecOf(box('avcC', 1, 0x64, 0, 0x28)), ['H.264', 'avc1.640028']);
assert.strictEqual(F.codecOf(box('hvcC', 1, 1))[0], 'H.265');
assert.strictEqual(F.codecOf(box('free')), null);

console.log('footage (' + (process.env.TZ || 'local time') + '): all checks passed');
