/* The All settings page. What there is to set comes from settings.json, made from
 * MediaMTX's sources when the app is built; what is set comes from mediamtx.yml
 * without its secrets, which is changed line by line (yml.js) and sent back. */
(function () {
  'use strict';

  const $ = (id) => document.getElementById(id);
  const make = (tag, props, ...children) => {
    const el = Object.assign(document.createElement(tag), props);
    el.append(...children.filter((c) => c));
    return el;
  };

  // What the app's own pages rely on. Everything else follows the configuration.
  const FOR_CAMERAS_PAGE = 'The Cameras page asks MediaMTX through it which cameras deliver video.';
  const FOR_RECORDINGS_PAGE = 'The Recordings page plays through it.';
  const MANAGED = {
    api: FOR_CAMERAS_PAGE, apiAddress: FOR_CAMERAS_PAGE, apiEncryption: FOR_CAMERAS_PAGE,
    playback: FOR_RECORDINGS_PAGE, playbackAddress: FOR_RECORDINGS_PAGE, playbackEncryption: FOR_RECORDINGS_PAGE
  };
  // Given to MediaMTX by the app for each camera of the Cameras page.
  const FROM_CAMERA = ['source', 'rtspTransport', 'record', 'recordPath', 'recordDeleteAfter'];
  const STORAGE = ['recordPath', 'recordDeleteAfter'];

  const DURATION = /^(\d+d)?(\d+(\.\d+)?(ns|us|ms|s|m|h))*$/;
  const SIZE = /^\d+(\.\d+)?\s*([KMGT](i?B)?|B)$/i;

  let sections = [];       // of settings.json
  let saved = '';          // the file as it was loaded, secrets left out
  let current = '';        // the same with the changes made here
  let version = '';
  let cameras = [];        // names from the Cameras page
  let where = 'global';    // 'global', 'defaults' or 'path:<name>'
  let invalid = new Map(); // field -> what is wrong with it

  const isPath = () => where.startsWith('path:');
  const pathName = () => where.slice(5);
  const scopeOf = (w) => (w === 'global' ? 'global' : 'path');
  const prefix = (w) => (w === 'global' ? [] : w === 'defaults' ? ['pathDefaults'] : ['paths', w.slice(5)]);
  const orders = {};
  const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

  function setStatus(msg, kind) {
    $('status').textContent = msg;
    $('status').className = kind || '';
  }

  function notice(msg, link) {
    $('notice').hidden = !msg;
    $('notice').textContent = msg || '';
    if (link) $('notice').append(' ', make('a', { href: 'index.html#config', textContent: 'Open the Configuration page' }));
  }

  // --- values ---------------------------------------------------------------------

  let parsed = { text: null, doc: null };
  function doc() {
    if (parsed.text !== current) parsed = { text: current, doc: Yml.parse(current) };
    return parsed.doc;
  }

  const ownValue = (setting, w) => {
    const entry = Yml.find(doc(), [...prefix(w), setting.name]);
    return entry && Yml.read(entry.node, setting);
  };
  // The app's default configuration differs from MediaMTX's own in a few places.
  const defaultOf = (setting) => (setting.appDefault !== undefined ? setting.appDefault : setting.default);

  function valueOf(setting, w) {
    const own = ownValue(setting, w);
    if (own !== undefined) return own;
    return w.startsWith('path:') ? valueOf(setting, 'defaults') : setting.default;
  }

  // Lists of entries leave out what is empty, so that is no difference.
  const compact = (v) => (Array.isArray(v) ? v.map(compact) : v && typeof v === 'object'
    ? Object.fromEntries(Object.entries(v).filter(([, x]) => x !== '' && !(Array.isArray(x) && !x.length)).map(([k, x]) => [k, compact(x)]).sort())
    : v);

  function isChanged(setting, w) {
    if (w.startsWith('path:')) return ownValue(setting, w) !== undefined;
    if (setting.deprecated) return true;
    return !same(compact(valueOf(setting, w)), compact(defaultOf(setting)));
  }

  const isManaged = (setting, w) => (w === 'global' && !!MANAGED[setting.name] && !setting.deprecated) ||
    (w.startsWith('path:') && cameras.includes(w.slice(5)) && FROM_CAMERA.includes(setting.name));

  // Old settings are only there when the file still has them.
  const isShown = (setting, w) => !setting.deprecated || Yml.find(doc(), [...prefix(w), setting.name]) !== undefined;

  const describe = (v) => (v === undefined || v === '' ? 'empty' : v === true ? 'on' : v === false ? 'off'
    : Array.isArray(v) ? (v.length ? (typeof v[0] === 'object' ? v.length + (v.length === 1 ? ' entry' : ' entries') : v.join(', ')) : 'an empty list') : String(v));

  function change(setting, value) {
    const path = [...prefix(where), setting.name];
    if (setting.fields && value) value = compact(value);
    if (value === undefined || (!isPath() && same(compact(value), compact(setting.default)) && !Yml.find(Yml.parse(saved), path)))
      current = Yml.remove(current, path);
    else
      current = Yml.set(current, path, value, setting, orders[scopeOf(where)]);
    updateButtons();
  }

  // --- fields ---------------------------------------------------------------------
  // Each makes the element for a value and calls onChange with the new value, or
  // with an Error when what was typed does not fit.

  const showKept = Kept.show;

  function selectField(options, value, onChange) {
    const el = make('select', { onchange: () => onChange(options[el.selectedIndex][0]) });
    for (const [v, text] of options) el.add(new Option(text, '', false, same(v, value)));
    if (!options.some(([v]) => same(v, value))) {
      options.push([value, showKept(value) + ' (not a known value)']);
      el.add(new Option(options[options.length - 1][1], '', false, true));
    }
    return el;
  }

  function textField(setting, value, onChange, inEntry) {
    const number = setting.type === 'int' || setting.type === 'number';
    const el = make('input', { type: number ? 'number' : 'text', value: showKept(value), autocomplete: 'off', spellcheck: false });
    el.setAttribute('autocapitalize', 'off');
    if (number) el.step = setting.type === 'int' ? 1 : 'any';
    if (setting.min !== undefined) el.min = setting.min;
    if (setting.type === 'duration') el.placeholder = 'such as 10s, 5m, 24h or 7d';
    if (setting.type === 'size') el.placeholder = 'such as 50M';
    el.oninput = () => {
      const typed = el.value.trim();
      // In an entry of a list an empty field is a value that is not set.
      const wrong = inEntry && typed === '' ? '' : number ? (el.validity.valid && typed !== '' ? '' : 'Type a ' + (setting.type === 'int' ? 'whole ' : '') + 'number' + (setting.min === 0 ? ', 0 or more.' : '.'))
        : setting.type === 'duration' && !(typed === '0' || (typed && DURATION.test(typed))) ? 'Type a time with its unit, such as 10s, 5m, 24h or 7d.'
          : setting.type === 'size' && !SIZE.test(typed) ? 'Type a size with its unit, such as 50M.' : '';
      onChange(wrong ? new Error(wrong) : number && typed !== '' ? Number(typed) : Kept.putBack(typed, value));
    };
    return el;
  }

  function secretField(value, onChange) {
    const has = value !== undefined && value !== '';
    const el = make('input', { type: 'password', autocomplete: 'new-password', placeholder: has ? 'Saved, not shown. Type to replace it.' : 'Not set' });
    el.oninput = () => onChange(el.value === '' && has ? value : el.value);
    const clear = make('button', { type: 'button', textContent: 'Remove', hidden: !has });
    clear.onclick = () => {
      el.value = '';
      el.placeholder = 'Not set';
      clear.hidden = true;
      onChange('');
    };
    return make('div', { className: 'secret' }, el, clear);
  }

  function linesField(setting, value, onChange) {
    const number = setting.item === 'int' || setting.item === 'number';
    const el = make('textarea', { value: value.map(showKept).join('\n'), rows: Math.min(8, value.length + 1), placeholder: 'One on each line', spellcheck: false });
    el.oninput = () => {
      const items = Kept.putBackLines(el.value.split('\n').map((s) => s.trim()).filter((s) => s), value.map(String));
      if (items instanceof Error) onChange(items);
      else if (number && items.some((s) => isNaN(s))) onChange(new Error('Type one number on each line.'));
      else onChange(number ? items.map(Number) : items);
    };
    return el;
  }

  function choicesField(setting, value, onChange) {
    const el = make('div', { className: 'choices' });
    const chosen = new Set(value);
    for (const c of setting.choices) {
      const box = make('input', { type: 'checkbox', checked: chosen.has(c) });
      box.onchange = () => {
        if (box.checked) chosen.add(c); else chosen.delete(c);
        onChange(setting.choices.filter((x) => chosen.has(x)));
      };
      el.append(make('label', {}, box, ' ' + c));
    }
    return el;
  }

  // A list of entries with fields, such as users with permissions.
  function entriesField(setting, value, onChange) {
    const el = make('div');
    let items = value.map((v) => ({ ...v }));
    const errors = new Map();
    const report = () => onChange([...errors.values()][0] || items.map((v) => ({ ...v })));
    const draw = () => {
      el.textContent = '';
      errors.clear();
      items.forEach((item, i) => {
        const box = make('div', { className: 'entry' });
        for (const field of setting.fields) {
          const nested = !!field.fields || field.type === 'choices';
          const input = fieldFor(field, item[field.name] === undefined ? emptyOf(field) : item[field.name], (v) => {
            errors.delete(input);
            if (v instanceof Error) errors.set(input, v);
            else if (v === '' || (Array.isArray(v) && !v.length)) delete item[field.name];
            else item[field.name] = v;
            report();
          }, true);
          box.append(nested ? make('div', { className: 'wide' }, make('div', { className: 'title', textContent: field.name, title: field.help || '' }), input)
            : make('label', { title: field.help || '' }, field.name, input));
        }
        box.append(make('button', { type: 'button', textContent: 'Remove from ' + setting.name, onclick: () => { items.splice(i, 1); draw(); report(); } }));
        el.append(box);
      });
      el.append(make('button', { type: 'button', textContent: 'Add to ' + setting.name, onclick: () => { items.push(newEntry(setting)); draw(); report(); } }));
    };
    draw();
    return el;
  }

  const emptyOf = (field) => (field.type === 'bool' ? undefined : field.type === 'list' || field.type === 'choices' ? [] : field.type === 'choice' ? undefined : '');
  // A choice has no empty value, so a new entry starts with the first.
  const newEntry = (setting) => Object.fromEntries(setting.fields.filter((f) => f.type === 'choice').slice(0, 1).map((f) => [f.name, f.choices[0]]));

  function fieldFor(setting, value, onChange, inEntry) {
    const optional = inEntry && value === undefined ? [[undefined, 'Not set']] : [];
    if (setting.type === 'bool') return selectField([...optional, [true, 'On'], [false, 'Off']], value, onChange);
    if (setting.type === 'choice') return selectField([...optional, ...setting.choices.map((c) => [c, c || '(none)'])], value, onChange);
    if (setting.type === 'choices') return choicesField(setting, value, onChange);
    if (setting.type === 'list') return setting.fields ? entriesField(setting, value, onChange) : linesField(setting, value, onChange);
    if (setting.secret) return secretField(value, onChange);
    return textField(setting, value, onChange, inEntry);
  }

  // --- rows and sections -------------------------------------------------------------

  function row(setting) {
    const w = where;
    const el = make('div', { className: setting.fields ? 'row entries' : 'row' });
    el.dataset.name = setting.name;
    const title = make('h3', { textContent: setting.name });
    const help = make('div', { className: 'help short', textContent: setting.help });
    const more = make('button', { type: 'button', className: 'link help', textContent: 'more', hidden: setting.help.length < 200 && setting.help.split('\n').length < 4 });
    more.onclick = () => { more.textContent = help.classList.toggle('short') ? 'more' : 'less'; };
    const field = make('div', { className: 'field' });
    const under = make('div', { className: 'under' });
    const problem = make('div', { className: 'err under', hidden: true });
    el.append(make('div', {}, title, help, more), make('div', { className: 'field' }, field, problem, under));

    const apply = (value) => {
      invalid.delete(el);
      try {
        if (value instanceof Error) throw value;
        change(setting, value);
      } catch (e) {
        invalid.set(el, e.message);
        updateButtons();
      }
      problem.textContent = invalid.get(el) || '';
      problem.hidden = !invalid.has(el);
      marks();
    };
    const redraw = (value) => { apply(value); draw(); };

    function marks() {
      const changed = isChanged(setting, w), managed = isManaged(setting, w);
      el.classList.toggle('changed', changed);
      title.querySelectorAll('.badge').forEach((b) => b.remove());
      if (managed) title.append(make('span', { className: 'badge managed', textContent: 'Managed by the app' }));
      else if (changed) title.append(make('span', { className: 'badge', textContent: setting.deprecated ? 'Deprecated' : isPath() ? 'Set for this path' : 'Changed' }));

      under.textContent = '';
      if (managed && isPath()) {
        under.append('Comes from the ', make('a', { href: 'cameras.html', textContent: 'Cameras page' }), '.');
        if (changed) under.append(' mediamtx.yml has a value too, which is not used.', make('button', { type: 'button', textContent: 'Remove it', onclick: () => redraw(undefined) }));
        return;
      }
      if (managed) under.append(MANAGED[setting.name] + ' To change it anyway, use the ', make('a', { href: 'index.html#config', textContent: 'Configuration page' }), '. ');
      if (setting.deprecated) {
        under.append('MediaMTX has replaced this setting.', make('button', { type: 'button', textContent: 'Remove', onclick: () => { redraw(undefined); render(); } }));
        return;
      }
      const standard = isPath() ? valueOf(setting, 'defaults') : defaultOf(setting);
      under.append((isPath() ? 'Path defaults: ' : 'Default: ') + (setting.secret && standard ? 'saved, not shown' : showKept(describe(standard))));
      if (!isPath() && setting.appDefault !== undefined) under.append(' (MediaMTX\u2019s own: ' + describe(setting.default) + ')');
      if (changed || invalid.has(el))
        under.append(make('button', { type: 'button', textContent: isPath() ? 'Use path defaults' : 'Back to default', onclick: () => redraw(isPath() ? undefined : defaultOf(setting)) }));
      if (!isPath() && w === 'defaults' && STORAGE.includes(setting.name))
        under.append(make('div', {}, 'For cameras with Record on, see Recording storage on the ', make('a', { href: 'cameras.html', textContent: 'Cameras page' }), '.'));
    }

    function draw() {
      field.textContent = '';
      const known = valueOf(setting, w);
      const value = known === undefined ? emptyOf(setting) : known;
      if (isManaged(setting, w)) {
        if (!isPath()) field.append(make('span', { textContent: showKept(describe(value)) }));
      } else if (isPath() && ownValue(setting, w) === undefined) {
        field.append(make('button', { type: 'button', textContent: 'Set for this path', onclick: () => redraw(value) }));
      } else {
        const input = fieldFor(setting, value, apply);
        const target = input.matches('input, select, textarea') ? input : input.querySelector('input, select, textarea');
        if (target && !setting.fields) target.setAttribute('aria-label', setting.name);
        field.append(input);
      }
      marks();
    }
    draw();
    return el;
  }

  const matches = (setting, words) => {
    const text = (setting.name + ' ' + setting.help + ' ' + (setting.fields || []).map((f) => f.name + ' ' + (f.help || '')).join(' ')).toLowerCase();
    return words.every((w) => text.includes(w));
  };

  function found(section, w, words) {
    return section.settings.filter((s) => isShown(s, w) && (matches(s, words) || matches({ name: section.title, help: '' }, words)) &&
      (!$('onlyChanged').checked || isChanged(s, w)));
  }

  function render() {
    const words = $('search').value.toLowerCase().split(/\s+/).filter((w) => w);
    const open = new Set([...document.querySelectorAll('details.section[open]')].map((d) => d.dataset.title));
    const all = words.length || $('onlyChanged').checked;
    const box = $('sections');
    box.textContent = '';
    invalid = new Map();
    for (const section of sections.filter((s) => s.scope === scopeOf(where))) {
      const settings = found(section, where, words);
      if (!settings.length) continue;
      const changed = settings.filter((s) => isChanged(s, where)).length;
      const el = make('details', { className: 'section' }, make('summary', {}, section.title,
        make('small', { textContent: settings.length + (settings.length === 1 ? ' setting' : ' settings') + (changed ? ', ' + changed + (isPath() ? ' set for this path' : ' changed') : '') })));
      el.dataset.title = section.title;
      const fill = () => { if (el.open && el.children.length === 1) el.append(...settings.map(row)); };
      el.addEventListener('toggle', fill);
      el.open = !!all || open.has(section.title);
      fill();
      box.append(el);
    }
    $('empty').hidden = box.children.length > 0;

    // The same search in the other half, so nothing seems to be missing.
    const other = where === 'global' ? 'defaults' : 'global';
    const n = words.length ? sections.filter((s) => s.scope === scopeOf(other)).reduce((sum, s) => sum + found(s, other, words).length, 0) : 0;
    $('elsewhere').textContent = '';
    if (n) $('elsewhere').append(make('button', { type: 'button', className: 'link', textContent: n + ' more under ' + (other === 'global' ? 'Server' : 'Path defaults'), onclick: () => go(other) }));

    $('about').textContent = where === 'global' ? 'Settings of the whole server.'
      : where === 'defaults' ? 'Settings of every path (stream), unless the path has its own.'
        : 'Settings of the path ' + pathName() + ' only.' + (cameras.includes(pathName()) ? ' It is a camera of the Cameras page, which has its address, login and recording.' : '');
    updateButtons();
  }

  function fillScopes() {
    const names = [...new Set([...cameras, ...Yml.paths(doc())])].sort();
    if (isPath() && !names.includes(pathName())) where = 'defaults';
    $('scope').textContent = '';
    $('scope').add(new Option('Server', 'global'));
    $('scope').add(new Option('Path defaults (every stream)', 'defaults'));
    for (const n of names) $('scope').add(new Option('Path ' + n, 'path:' + n));
    $('scope').value = where;
  }

  function go(w) {
    where = w;
    $('scope').value = w;
    render();
  }

  function updateButtons() {
    const dirty = current !== saved;
    $('save').disabled = !dirty || invalid.size > 0;
    $('discard').disabled = !dirty && !invalid.size;
    $('restart').disabled = dirty;
    $('removePath').hidden = !isPath() || !Yml.find(doc(), prefix(where));
    if (dirty || invalid.size) setStatus(invalid.size ? 'Not saved: correct the marked field' : 'Not saved yet', invalid.size ? 'err' : '');
  }

  // --- loading and saving ---------------------------------------------------------------

  async function answer(res) {
    const body = await res.json().catch(() => ({}));
    if (!res.ok || !body.ok) throw new Error(body.error || 'HTTP ' + res.status);
    return body;
  }
  const get = (what) => fetch(what, { cache: 'no-store' });

  async function load() {
    const [file, list] = await Promise.all([
      get('config.cgi?action=settings').then(answer),
      get('config.cgi?action=cameras').then(answer).catch(() => ({ cameras: [] }))
    ]);
    cameras = list.cameras.map((c) => c.name);
    version = file.version;
    saved = current = file.text;
    try {
      doc();
      // Everything must be readable before anything can be changed.
      for (const w of ['global', 'defaults', ...Yml.paths(doc()).map((n) => 'path:' + n)])
        for (const s of sections) if (s.scope === scopeOf(w)) for (const setting of s.settings) ownValue(setting, w);
    } catch (e) {
      saved = current = '';
      throw Object.assign(new Error('This page cannot read mediamtx.yml, ' + e.message + '.'), { link: true });
    }
    fillScopes();
    render();
  }

  async function save() {
    $('save').disabled = true;
    notice('');
    setStatus('MediaMTX checks the settings...');
    try {
      const res = await fetch('config.cgi?action=settings-save&version=' + encodeURIComponent(version),
        { method: 'POST', headers: { 'Content-Type': 'text/plain', 'X-App-Page': '1' }, body: current });
      await answer(res);
    } catch (e) {
      notice('Not saved. ' + e.message);
      updateButtons();
      return;
    }
    await load();
    setStatus('Saved. MediaMTX reads the changes now; streams they concern start again.', 'ok');
    await new Promise((r) => setTimeout(r, 4000));
    watch(false);
  }

  // The configuration was checked, but a port can still be in use, for example.
  async function watch(restarted) {
    for (let i = 0; i < 8; i++) {
      const st = await get('config.cgi?action=status').then(answer).catch(() => null);
      if (st && st.failures >= 2) {
        notice('MediaMTX does not start with these settings. The log on the Configuration page says why; Load backup there has the settings from before the last save.', true);
        return;
      }
      if (st && st.running && (!restarted || i > 0)) {
        if (current === saved) setStatus(restarted ? 'MediaMTX has restarted' : 'Saved, MediaMTX is running', 'ok');
        return;
      }
      await new Promise((r) => setTimeout(r, 1000));
    }
    setStatus('MediaMTX is not running yet: see the log on the Configuration page', 'err');
  }

  async function start() {
    try {
      sections = (await get('settings.json').then((r) => { if (!r.ok) throw new Error('settings.json: HTTP ' + r.status); return r.json(); })).sections;
      for (const scope of ['global', 'path'])
        orders[scope] = sections.filter((s) => s.scope === scope).flatMap((s) => s.settings.map((x) => x.name));
      // The Cameras page links to one path: settings.html#path:name
      if (location.hash.startsWith('#path:')) where = decodeURIComponent(location.hash.slice(1));
      await load();
      setStatus('');
    } catch (e) {
      notice(e.message, e.link);
      for (const el of document.querySelectorAll('.toolbar input, .toolbar select, .toolbar button')) el.disabled = true;
    }
  }

  $('search').oninput = render;
  $('onlyChanged').onchange = render;
  $('scope').onchange = () => go($('scope').value);
  $('save').onclick = () => save().catch((e) => notice(e.message, e.link));
  $('discard').onclick = () => {
    current = saved;
    notice('');
    setStatus('');
    fillScopes();
    render();
  };
  $('addPath').onclick = () => {
    const name = (prompt('Name of the new path. It is the last part of the stream\u2019s address, such as front in rtsp://<device>:8554/front') || '').trim();
    if (!name) return;
    try {
      if (cameras.includes(name)) throw new Error('The Cameras page already has a camera with this name.');
      current = Yml.addPath(current, name);
      where = 'path:' + name;
      fillScopes();
      render();
    } catch (e) {
      setStatus(e.message, 'err');
    }
  };
  // Without a path of its own, MediaMTX goes by all_others and the path defaults.
  function whatHappensToRecordings() {
    const setting = sections.filter((s) => s.scope === 'path').flatMap((s) => s.settings).find((s) => s.name === 'recordDeleteAfter');
    const at = [['paths', 'all_others'], ['pathDefaults']].map((p) => Yml.find(doc(), [...p, setting.name])).find((e) => e);
    const after = at ? Yml.read(at.node, setting) : setting.default;
    return /^0[a-z]*$/.test(String(after)) ? 'Its recordings are kept.'
      : 'Its recordings are then deleted when they are older than ' + after + ' (recordDeleteAfter under the path defaults). Save them first if you need them.';
  }

  $('removePath').onclick = () => {
    const camera = cameras.includes(pathName());
    if (!confirm(camera ? 'Remove the extra settings of ' + pathName() + '? The camera itself stays on the Cameras page.' : 'Remove the path ' + pathName() + ' and its settings? ' + whatHappensToRecordings())) return;
    try {
      current = Yml.remove(current, prefix(where));
      fillScopes();
      render();
    } catch (e) {
      setStatus(e.message, 'err');
    }
  };
  $('restart').onclick = async () => {
    setStatus('Restarting...');
    try {
      await fetch('config.cgi?action=restart', { method: 'POST', headers: { 'X-App-Page': '1' } }).then(answer);
      await new Promise((r) => setTimeout(r, 1500));
      await watch(true);
    } catch (e) {
      setStatus('Restart failed: ' + e.message, 'err');
    }
  };
  window.addEventListener('beforeunload', (e) => { if (current !== saved) e.preventDefault(); });
  ready.then(start);
})();
