/* What mediamtx.yml says about cameras and recording, for the Cameras page.
 * The text comes without its passwords (action=settings). */
(function (root) {
  'use strict';
  const Yml = typeof module !== 'undefined' && module.exports ? require('./yml.js') : root.Yml;

  // Not a rule for the paths without an entry of their own.
  const isCamera = (name) => name !== 'all_others' && name !== 'all' && name[0] !== '~';

  // scheme://login@rest. A login ends at the last @ before the path.
  function splitUrl(source) {
    const m = /^([a-z][a-z0-9+]*:\/\/)([^/?#]*)([^]*)$/i.exec(source || '');
    if (!m) return null;
    const at = m[2].lastIndexOf('@');
    const login = at < 0 ? '' : m[2].slice(0, at);
    const colon = login.indexOf(':');
    return { scheme: m[1], host: m[2].slice(at + 1), rest: m[3],
      user: colon < 0 ? login : login.slice(0, colon), password: colon < 0 ? '' : login.slice(colon + 1) };
  }
  const plain = (s) => { try { return decodeURIComponent(s); } catch { return s; } };

  function configured(text) {
    const doc = Yml.parse(text);
    const at = (path, type) => {
      const entry = Yml.find(doc, path);
      return entry ? Yml.read(entry.node, { type: type || 'text' }) : undefined;
    };
    // A path without a value of its own takes that of pathDefaults; older files have it at the top.
    const setting = (name, key, type) =>
      [['paths', name, key], ['pathDefaults', key], [key]].map((p) => at(p, type)).find((v) => v !== undefined);

    const camera = (name) => {
      const source = setting(name, 'source') || 'publisher';
      const url = splitUrl(source);
      return {
        name,
        address: url ? url.host : source === 'publisher' ? 'Sent to this device' : source,
        url: url ? url.scheme + url.host + url.rest : '',
        user: url ? plain(url.user) : '',
        hasPassword: !!url && !!url.password,
        record: setting(name, 'record', 'bool') === true,
        keep: setting(name, 'recordDeleteAfter') || '1d',
        onDemand: setting(name, 'sourceOnDemand', 'bool') === true
      };
    };
    const after = at(['pathDefaults', 'recordDeleteAfter']) || at(['recordDeleteAfter']) || '1d';
    const days = /^(?:(\d+)d)?(?:(\d+)h)?(?:0+m)?(?:0+s)?$/.exec(after);
    const hours = days && after ? Number(days[1] || 0) * 24 + Number(days[2] || 0) : /^0+$/.test(after) ? 0 : NaN;
    return {
      cameras: Yml.paths(doc).filter(isCamera).map(camera),
      keep: after,                                     // as it is written, such as 14d
      days: hours % 24 === 0 ? hours / 24 : null       // null: not a number of whole days
    };
  }

  // The text with one camera changed: its address without login, user name, new
  // password (empty: as it was, for the same host and user) and whether it is recorded.
  function changeCamera(text, name, want) {
    const was = configured(text).cameras.find((c) => c.name === name);
    if (!was) throw new Error(name + ' is not in mediamtx.yml anymore.');
    const entry = Yml.find(Yml.parse(text), ['paths', name, 'source']) || Yml.find(Yml.parse(text), ['pathDefaults', 'source']);
    const old = entry ? splitUrl(Yml.read(entry.node, { type: 'text' })) : null;
    const typed = (want.url || '').trim();
    if (typed || old) {
      const to = splitUrl(typed);
      if (!to || !to.host || /\s/.test(typed)) throw new Error('The address must look like rtsp://192.168.1.50/axis-media/media.amp');
      if (to.user || to.password) throw new Error('Type the user name and password in their own fields, not in the address.');
      if (want.password && !want.user) throw new Error('A password needs a user name.');
      const user = old && want.user === plain(old.user) ? old.user : encodeURIComponent(want.user);
      // As in the app's own list: a saved password goes only where it went before.
      if (old && old.password && want.user && !want.password && (to.host !== old.host || want.user !== plain(old.user)))
        throw new Error('Type the password again when you change the address or the user name.');
      const password = want.password ? encodeURIComponent(want.password) : old && user ? old.password : '';
      const source = to.scheme + (user ? user + (password ? ':' + password : '') + '@' : '') + to.host + to.rest;
      if (!old || source !== old.scheme + (old.user ? old.user + (old.password ? ':' + old.password : '') + '@' : '') + old.host + old.rest)
        text = Yml.set(text, ['paths', name, 'source'], source, { name: 'source', type: 'text' }, ['source']);
    }
    if (want.record !== was.record)
      text = Yml.set(text, ['paths', name, 'record'], want.record, { name: 'record', type: 'bool' }, ['source', 'record']);
    return text;
  }

  // The disk a recording folder is on, by the name the device gives it.
  const diskOf = (folder) => (/^\/var\/spool\/storage\/(?:areas\/)?([^/]+)\//.exec(folder + '/') || [])[1] || '';

  const api = { configured, changeCamera, isCamera, diskOf };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else Object.assign(root, api);
})(this);
