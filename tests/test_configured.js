// Tests of app/html/configured.js: what the Cameras page shows of mediamtx.yml.
'use strict';
const assert = require('assert');
const fs = require('fs');
const { configured, changeCamera, diskOf } = require('../app/html/configured.js');
const same = assert.deepStrictEqual;

const text = `pathDefaults:
  record: false
  recordDeleteAfter: 14d
paths:
  all_others:
  "~^x":
    record: yes
  Lounge:
    source: "rtsp://Some%20one:__kept_1d__@127.0.0.1:8654/lounge"
    record: yes
  yard:
    source: rtsp://[fe80::1]:554/axis-media/media.amp?a=b@c
    sourceOnDemand: yes
  door:
`;
let K = '14d';
same(configured(text), { keep: '14d', days: 14, cameras: [
  { name: 'Lounge', address: '127.0.0.1:8654', url: 'rtsp://127.0.0.1:8654/lounge', user: 'Some one', hasPassword: true, record: true, keep: K, onDemand: false },
  { name: 'yard', address: '[fe80::1]:554', url: 'rtsp://[fe80::1]:554/axis-media/media.amp?a=b@c', user: '', hasPassword: false, record: false, keep: K, onDemand: true },
  { name: 'door', address: 'Sent to this device', url: '', user: '', hasPassword: false, record: false, keep: K, onDemand: false }] });
same(configured(text).cameras.some((c) => JSON.stringify(c).includes('kept')), false);

const keep = (v) => { const { keep, days } = configured(`pathDefaults:\n  recordDeleteAfter: ${v}\n`); return [keep, days]; };
same(keep('48h'), ['48h', 2]);
same(keep('24h0m0s'), ['24h0m0s', 1]);
same(keep('36h'), ['36h', null]);
same(keep('90m'), ['90m', null]);
same(keep('0s'), ['0s', 0]);
same(keep('1d12h'), ['1d12h', null]);
K = '3d';
same(configured('recordDeleteAfter: 3d\nrecord: yes\npaths:\n  a:\n'), // a file as older versions had it
  { keep: '3d', days: 3, cameras: [{ name: 'a', address: 'Sent to this device', url: '', user: '', hasPassword: false, record: true, keep: K, onDemand: false }] });
same(configured('paths:\n'), { keep: '1d', days: 1, cameras: [] });
same(configured(fs.readFileSync(__dirname + '/../app/mediamtx.defaults.yml', 'utf8')), { keep: '1d', days: 1, cameras: [] });

// Changing a camera changes its lines only.
K = '14d';
const lounge = { url: 'rtsp://127.0.0.1:8654/lounge', user: 'Some one', password: '', record: true };
const swap = (from, to) => { assert(text.includes(from)); return text.replace(from, to); };
const src = 'rtsp://Some%20one:__kept_1d__@127.0.0.1:8654/lounge';
same(changeCamera(text, 'Lounge', lounge), text);
same(changeCamera(text, 'Lounge', { ...lounge, record: false }), swap('lounge"\n    record: yes', 'lounge"\n    record: false'));
assert(changeCamera(text, 'Lounge', { ...lounge, url: ' rtsp://10.0.0.5/b?x=1 ', password: 'new' }).includes('source: rtsp://Some%20one:new@10.0.0.5/b?x=1\n'));
same(changeCamera(text, 'Lounge', { ...lounge, url: 'rtsp://127.0.0.1:8654/other' }), swap(src, 'rtsp://Some%20one:__kept_1d__@127.0.0.1:8654/other'));
for (const moved of [{ url: 'rtsp://10.0.0.5/lounge' }, { url: 'rtsp://127.0.0.1/lounge' }, { user: 'b:c' }])
  assert.throws(() => changeCamera(text, 'Lounge', { ...lounge, ...moved }), /password again/);
assert(changeCamera(text, 'Lounge', { ...lounge, user: 'b:c', password: 'n' }).includes('source: rtsp://b%3Ac:n@127.0.0.1:8654/lounge\n'));
same(configured(changeCamera(text, 'Lounge', { ...lounge, password: 'p@s/s:"#' })).cameras[0], configured(text).cameras[0]);
assert(changeCamera(text, 'Lounge', { ...lounge, password: 'p@s/s:"#' }).includes('Some%20one:p%40s%2Fs%3A%22%23@127.0.0.1:8654/lounge'));
assert(changeCamera(text, 'Lounge', { ...lounge, user: '' }).includes('source: rtsp://127.0.0.1:8654/lounge\n'));
same(changeCamera(text, 'yard', { url: 'rtsp://[fe80::1]:554/axis-media/media.amp?a=b@c', user: '', password: '', record: false }), text);
same(changeCamera(text, 'door', { url: '', user: '', password: '', record: false }), text);
same(configured(changeCamera(text, 'door', { url: 'rtsp://h/x', user: 'u', password: 'p', record: true })).cameras[2],
  { name: 'door', address: 'h', url: 'rtsp://h/x', user: 'u', hasPassword: true, record: true, keep: K, onDemand: false });
for (const bad of [{ url: '' }, { url: 'camera' }, { url: 'rtsp://' }, { url: 'rtsp://a:b@h/x' }, { url: 'rtsp://h/x y' }, { user: '', password: 'x' }])
  assert.throws(() => changeCamera(text, 'Lounge', { ...lounge, ...bad }), Error, JSON.stringify(bad));
assert.throws(() => changeCamera(text, 'gone', lounge), /not in mediamtx.yml/);

same(diskOf('/var/spool/storage/HDD_DISK/MediaMTX/recordings'), 'HDD_DISK');
same(diskOf('/var/spool/storage/areas/SD_DISK/root/x'), 'SD_DISK');
same(diskOf('/var/spool/storage/HDD_DISK'), 'HDD_DISK');
same(diskOf('./recordings'), '');
console.log('configured.js: all checks passed');
