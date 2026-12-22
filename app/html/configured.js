/* What mediamtx.yml says about cameras and recording, for the Cameras page.
 * The text comes without its passwords (action=settings). */
(function (root) {
  'use strict';
  const Yml = typeof module !== 'undefined' && module.exports ? require('./yml.js') : root.Yml;

  // Not a rule for the paths without an entry of their own.
  const isCamera = (name) => name !== 'all_others' && name !== 'all' && name[0] !== '~';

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
      const url = /^[a-z][a-z0-9+]*:\/\/(?:([^/?#]*)@)?([^/?#]*)/i.exec(source);
      let user = url && url[1] ? url[1].split(':')[0] : '';
      try { user = decodeURIComponent(user); } catch { /* shown as it is written */ }
      return {
        name,
        address: url ? url[2] : source === 'publisher' ? 'Sent to this device' : source,
        user,
        record: setting(name, 'record', 'bool') === true,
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

  // The disk a recording folder is on, by the name the device gives it.
  const diskOf = (folder) => (/^\/var\/spool\/storage\/(?:areas\/)?([^/]+)\//.exec(folder + '/') || [])[1] || '';

  const api = { configured, isCamera, diskOf };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else Object.assign(root, api);
})(this);
