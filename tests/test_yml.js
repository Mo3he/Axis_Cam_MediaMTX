// Tests of app/html/yml.js, with which the All settings page changes mediamtx.yml:
// only the lines of the changed setting may change, whatever is around them.
'use strict';
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const Yml = require('../app/html/yml.js');

const text = fs.readFileSync(path.join(__dirname, '../app/mediamtx.defaults.yml'), 'utf8');
const TEXT = { type: 'text' }, BOOL = { type: 'bool' }, INT = { type: 'int' }, DURATION = { type: 'duration' };
const USERS = {
  type: 'list',
  fields: [{ name: 'user', type: 'text' }, { name: 'pass', type: 'text' }, { name: 'ips', type: 'list', item: 'text' },
    { name: 'permissions', type: 'list', fields: [{ name: 'action', type: 'text' }, { name: 'path', type: 'text' }] }]
};
const read = (t, at, setting) => { const e = Yml.find(Yml.parse(t), at); return e && Yml.read(e.node, setting); };

// Lines of b that are not in a, and the other way around, in order.
function diff(a, b) {
  a = a.split('\n'); b = b.split('\n');
  while (a.length && b.length && a[0] === b[0]) { a.shift(); b.shift(); }
  while (a.length && b.length && a[a.length - 1] === b[b.length - 1]) { a.pop(); b.pop(); }
  return [a, b];
}

// A value in place, its comment kept.
assert.deepStrictEqual(diff('a: 1\nb: 2 # why\nc: 3\n', Yml.set('a: 1\nb: 2 # why\nc: 3\n', ['b'], 5, INT, ['a', 'b', 'c'])),
  [['b: 2 # why'], ['b: 5 # why']]);
let out = Yml.set(text, ['rtspTransports'], ['tcp'], { type: 'choices', choices: ['udp', 'multicast', 'tcp'] }, []);
assert.deepStrictEqual(read(out, ['rtspTransports'], { type: 'choices' }), ['tcp']);
out = Yml.set(text, ['hlsSegmentDuration'], '2s', DURATION, []);
let [was, is] = diff(text, out);
assert.strictEqual(was.length, 1);
assert.strictEqual(is.length, 1);
assert.strictEqual(read(out, ['hlsSegmentDuration'], DURATION), '2s');

// A user is added; the other entries keep their lines.
const users = read(text, ['authInternalUsers'], USERS);
assert(users.length >= 1);
out = Yml.set(text, ['authInternalUsers'], [...users, { user: 'ui admin', pass: "it's #1: x", permissions: [{ action: 'read', path: '~^cam' }] }], USERS, []);
assert.deepStrictEqual(diff(text, out)[0], []);
const added = read(out, ['authInternalUsers'], USERS).pop();
assert.strictEqual(added.pass, "it's #1: x");
assert.strictEqual(added.permissions[0].path, '~^cam');

// A path is made, changed, and is gone again without a trace.
out = Yml.set(text, ['paths', 'front', 'source'], 'rtsp://a:b@c/d?x=1&y=2#z', TEXT, ['source', 'record']);
out = Yml.set(out, ['paths', 'front', 'record'], true, BOOL, ['source', 'record']);
assert(Yml.paths(Yml.parse(out)).includes('front'));
assert.strictEqual(read(out, ['paths', 'front', 'source'], TEXT), 'rtsp://a:b@c/d?x=1&y=2#z');
assert.deepStrictEqual(diff(text, out)[0], []);
assert.strictEqual(Yml.remove(out, ['paths', 'front']), text);

// Flow style and Windows line ends.
out = Yml.set('paths: {c: {source: x, record: yes}} # hi\n', ['paths', 'c', 'maxReaders'], 3, INT, []);
assert.strictEqual(read(out, ['paths', 'c', 'maxReaders'], INT), 3);
assert(out.startsWith('paths: # hi\n'));
assert.strictEqual(Yml.set('a: 1\r\nb: 2\r\n', ['a'], 3, INT, []), 'a: 3\r\nb: 2\r\n');

// Text that YAML would read as something else is quoted.
for (const s of ['no', '12', '1.5', '::1', ':8554', 'x y', 'a: b', 'a #b', '', '~^a', '0x1f', "it's", 'a:', '-x', '%path', '2026-01-01', '\u00e9'])
  assert.strictEqual(read(Yml.set('k: v\n', ['k'], s, TEXT, []), ['k'], TEXT), s);

// YAML it does not know is refused with the line, never guessed.
for (const [bad, line] of [['a: 1\nb: &x 1', 2], ['a: |\n  b', 1], ['a: b\n  c', 2], ['\ta: b', 1], ['a: 1\na: 2', 2], ['a: [1, 2', 1], ['a: "x', 1]])
  assert.throws(() => Yml.parse(bad), (e) => e instanceof Yml.YmlError && e.line === line, bad);

console.log('yml: all checks passed');
