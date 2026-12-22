// Tests for app/html/logins.js. Run: node tests/test_logins.js
'use strict';
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const { encodeLogin, findBadLogins, fixLogins } = require('../app/html/logins.js');

const src = (url) => `paths:\n  a:\n    source: ${url}\n`;
const lines = (text) => findBadLogins(text).map((b) => b.line);

// Accepted by MediaMTX as they are.
for (const ok of ['root:pass', "u:a!b$c&d'e(f)g*h+i,j;k=l", 'u:a:b', 'u:a@b', 'u:p%3Fq', 'u:a-b._~'])
  assert.deepStrictEqual(lines(src(`rtsp://${ok}@10.0.0.1/x`)), [], ok);

// Refused by MediaMTX until encoded.
for (const [bad, fixed] of [['a?b', 'a%3Fb'], ['a#b', 'a%23b'], ['a/b', 'a%2Fb'], ['a%b', 'a%25b'], ['a%zz', 'a%25zz'],
  ['a^b', 'a%5Eb'], ['[a]', '%5Ba%5D'], ['é', '%C3%A9'], ['😀', '%F0%9F%98%80'], ['a?b@c', 'a%3Fb@c'], ['a%3F?', 'a%3F%3F']]) {
  const text = src(`rtsp://u:${bad}@10.0.0.1/x?y=1`);
  assert.deepStrictEqual(lines(text), [3], bad);
  assert.strictEqual(fixLogins(text), src(`rtsp://u:${fixed}@10.0.0.1/x?y=1`));
  assert.strictEqual(encodeLogin(bad), fixed);
}
assert.deepStrictEqual(findBadLogins(src('rtsp://u:a?b#c?@h/x'))[0].chars, ['?', '#']);

// Quoted URLs, spaces, several on different lines.
assert.strictEqual(fixLogins(src("'rtsp://u:a b#c@h/x'  # note @ here")), src("'rtsp://u:a%20b%23c@h/x'  # note @ here"));
const two = src('rtsp://u:a?@h/x') + '  b:\n    source: "rtsps://u:b?@h/x"\n';
assert.deepStrictEqual(lines(two), [3, 5]);
assert.deepStrictEqual(findBadLogins(fixLogins(two)), []);

// An @ after the login is part of the path.
for (const ok of ['user:pass@10.0.0.1/path?id=a@b', 'user:pass@cam.lan:554/a@b', 'u:p@[fe80::1]:554/a?b@c', 'u:p@localhost/a@b'])
  assert.deepStrictEqual(lines(src('rtsp://' + ok)), [], ok);
assert.strictEqual(fixLogins(src('rtsp://u:a^b@10.0.0.1/x?id=a@b')), src('rtsp://u:a%5Eb@10.0.0.1/x?id=a@b'));
assert.strictEqual(fixLogins(src('rtsp://u:p@s^s/w@h/x')), src('rtsp://u:p@s%5Es%2Fw@h/x'));
assert.strictEqual(fixLogins(src('rtsp://u:99999?x@h/x')), src('rtsp://u:99999%3Fx@h/x')); // no port

// Two readings: pointed out, not changed.
for (const both of ['root:2024?x@host/y', 'root:2024/x@10.0.0.1/y', 'u:p@ss/w@h/x']) {
  const text = src('rtsp://' + both);
  assert.deepStrictEqual(findBadLogins(text).map((b) => b.unsure), [true], both);
  assert.strictEqual(fixLogins(text), text);
}

// No login, or not a setting.
for (const none of ['rtsp://10.0.0.1/a?b@c', 'http://10.0.0.1:8080/a?b@c', 'publisher', 'rtsp://10.0.0.1/x'])
  assert.deepStrictEqual(lines(src(none)), [], none);
assert.deepStrictEqual(lines('# rtsp://u:a?b@h/x\n    # source: rtsp://u:a?b@h/x\n'), []);
assert.deepStrictEqual(findBadLogins(fs.readFileSync(path.join(__dirname, '../app/mediamtx.defaults.yml'), 'utf8')), []);
console.log('logins.js: all checks passed');
