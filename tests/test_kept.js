// Tests of app/html/kept.js: dots in a field become the right saved secret again, or an error.
'use strict';
const assert = require('assert');
const { DOTS, show, putBack, putBackLines } = require('../app/html/kept.js');
const same = assert.deepStrictEqual, refused = (v) => assert(v instanceof Error, JSON.stringify(v));
const [A, B, C] = ['__kept_0a__', '__kept_1p__', '__kept_2s__'];

const cmd = `ffmpeg -i rtsp://u:${A}@h/x rtsp://v:${B}@k/y`;
assert(!show(cmd).includes('kept'));
same(putBack(show(cmd), cmd), cmd);
same(putBack(show(cmd).replace('h/x', 'h/z'), cmd), cmd.replace('h/x', 'h/z'));
same(putBack('echo', cmd), 'echo');
refused(putBack(show(cmd).replace('\u2022', ''), cmd));           // one dot gone
refused(putBack(show(cmd) + '\u2022', cmd));
refused(putBack(`rtsp://v:${DOTS}@k/y`, cmd));                    // which of the two?
refused(putBack(DOTS, 'no secret'));

const list = [`turn:a:${A}:h1:1`, 'stun:x', `turn:b:${B}:h2:1`];
const shown = list.map(show);
same(putBackLines(shown, list), list);
same(putBackLines(shown.slice(1), list), list.slice(1));          // the first line gone: b keeps its own
same(putBackLines([shown[2], shown[0]], list), [list[2], list[0]]);
same(putBackLines(['stun:new', ...shown], list), ['stun:new', ...list]);
same(putBackLines([shown[0].replace('h1', 'h9'), shown[1], shown[2]], list), [list[0].replace('h1', 'h9'), list[1], list[2]]);
refused(putBackLines([shown[2].replace('h2', 'h9')], list));      // changed and moved
refused(putBackLines([shown[2].replace('h2', 'h9'), 'stun:x', 'stun:new'], list));
refused(putBackLines([shown[0].slice(0, -1).replace('\u2022', ''), shown[1], shown[2]], list));
const twins = [`turn:a:${A}:h:1`, `turn:a:${C}:h:1`];             // look the same, hide different passwords
same(putBackLines(twins.map(show), twins), twins);
refused(putBackLines([show(twins[0])], twins));
same(putBackLines([], list), []);
console.log('kept: all checks passed');
