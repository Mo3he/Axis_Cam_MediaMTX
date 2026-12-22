// Tests of app/html/configured.js: what the Cameras page shows of mediamtx.yml.
'use strict';
const assert = require('assert');
const fs = require('fs');
const { configured, diskOf } = require('../app/html/configured.js');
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
same(configured(text), { keep: '14d', days: 14, cameras: [
  { name: 'Lounge', address: '127.0.0.1:8654', user: 'Some one', record: true, onDemand: false },
  { name: 'yard', address: '[fe80::1]:554', user: '', record: false, onDemand: true },
  { name: 'door', address: 'Sent to this device', user: '', record: false, onDemand: false }] });
same(configured(text).cameras.some((c) => JSON.stringify(c).includes('kept')), false);

const keep = (v) => { const { keep, days } = configured(`pathDefaults:\n  recordDeleteAfter: ${v}\n`); return [keep, days]; };
same(keep('48h'), ['48h', 2]);
same(keep('24h0m0s'), ['24h0m0s', 1]);
same(keep('36h'), ['36h', null]);
same(keep('90m'), ['90m', null]);
same(keep('0s'), ['0s', 0]);
same(keep('1d12h'), ['1d12h', null]);
same(configured('recordDeleteAfter: 3d\nrecord: yes\npaths:\n  a:\n'), // a file as older versions had it
  { keep: '3d', days: 3, cameras: [{ name: 'a', address: 'Sent to this device', user: '', record: true, onDemand: false }] });
same(configured('paths:\n'), { keep: '1d', days: 1, cameras: [] });
same(configured(fs.readFileSync(__dirname + '/../app/mediamtx.defaults.yml', 'utf8')), { keep: '1d', days: 1, cameras: [] });

same(diskOf('/var/spool/storage/HDD_DISK/MediaMTX/recordings'), 'HDD_DISK');
same(diskOf('/var/spool/storage/areas/SD_DISK/root/x'), 'SD_DISK');
same(diskOf('/var/spool/storage/HDD_DISK'), 'HDD_DISK');
same(diskOf('./recordings'), '');
console.log('configured.js: all checks passed');
