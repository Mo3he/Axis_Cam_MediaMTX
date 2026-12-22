/* Reads mediamtx.yml and changes single values in it, leaving every other line as
 * it is, comments included. It knows the YAML that MediaMTX configurations use:
 * maps, lists, [a, b], {a: b}, quoted and plain values. Anything else (anchors,
 * tags, text over several lines) is refused with the line number, never guessed.
 * After a change the result is read again and compared, so a change that would
 * touch anything else is refused too.
 * Used by settings.html and tested by tests/test_yml.js. */
(function (root) {
  'use strict';

  class YmlError extends Error {
    constructor(line, what) {
      super('line ' + (line + 1) + ': ' + what);
      this.line = line + 1;
    }
  }

  const PLAIN_WORD = /^(null|~|true|false|yes|no|on|off|y|n)$/i;
  const NUMBERLIKE = /^[-+.]?\d/;

  // --- reading ---------------------------------------------------------------
  // Nodes: {t: 'scalar', value, plain, start, end}, {t: 'null'},
  // {t: 'map', flow, entries: [{key, keyStart, keyEnd, colon, line, last, node}]},
  // {t: 'list', flow, items: [node], lasts: [line]}; start and end are offsets in the text.

  function parse(text) {
    const lines = [];
    for (let at = 0; at <= text.length;) {
      let end = text.indexOf('\n', at);
      if (end < 0) end = text.length;
      const raw = text.slice(at, end).replace(/\r$/, '');
      lines.push({ start: at, text: raw, end: at + raw.length });
      at = end + 1;
    }
    const lineAt = (pos) => {
      let lo = 0, hi = lines.length - 1;
      while (lo < hi) {
        const mid = (lo + hi + 1) >> 1;
        if (lines[mid].start <= pos) lo = mid; else hi = mid - 1;
      }
      return lo;
    };

    // The lines that hold something: {line, indent, start} with start behind the indent.
    const rows = [];
    lines.forEach((l, i) => {
      const indent = l.text.match(/^ */)[0].length;
      const rest = l.text.slice(indent);
      if (!rest.trim() || rest.trim()[0] === '#') return;
      if (indent === 0 && /^---\s*(#.*)?$/.test(rest) && !rows.length) return;
      if (indent === 0 && /^(---|\.\.\.|%)/.test(rest)) throw new YmlError(i, 'more than one document');
      if (rest[0] === '\t') throw new YmlError(i, 'a tab before the text');
      rows.push({ line: i, indent, start: l.start + indent });
    });

    let at = 0; // the row being read

    function quoted(pos) {
      const q = text[pos];
      let out = '';
      for (let i = pos + 1; i < text.length; i++) {
        const c = text[i];
        if (c === '\n') break;
        if (c === q) {
          if (q === "'" && text[i + 1] === "'") { out += "'"; i++; continue; }
          return { t: 'scalar', value: out, plain: false, start: pos, end: i + 1 };
        }
        if (q === '"' && c === '\\') {
          const e = text[++i];
          const len = { x: 2, u: 4, U: 8 }[e];
          const simple = { n: '\n', t: '\t', r: '\r', 0: '\0', '"': '"', '\\': '\\', '/': '/', ' ': ' ', a: '\x07', b: '\b', e: '\x1b', f: '\f', v: '\v' }[e];
          if (len && /^[0-9a-f]+$/i.test(text.slice(i + 1, i + 1 + len))) {
            out += String.fromCodePoint(parseInt(text.slice(i + 1, i + 1 + len), 16));
            i += len;
          } else if (simple !== undefined) out += simple;
          else throw new YmlError(lineAt(pos), 'an unknown \\ sequence');
          continue;
        }
        out += c;
      }
      throw new YmlError(lineAt(pos), 'a quoted value over several lines');
    }

    function refuseSpecial(pos) {
      const what = { '&': 'an anchor (&)', '*': 'an alias (*)', '!': 'a tag (!)', '|': 'text over several lines (|)',
        '>': 'text over several lines (>)', '@': 'a value starting with @', '`': 'a value starting with `', '%': 'a value starting with %' }[text[pos]];
      if (what) throw new YmlError(lineAt(pos), what);
    }

    // [ ] and { }, also over several lines.
    function flow(pos) {
      const skip = () => {
        while (pos < text.length) {
          if (/\s/.test(text[pos])) pos++;
          else if (text[pos] === '#' && /\s/.test(text[pos - 1])) while (pos < text.length && text[pos] !== '\n') pos++;
          else break;
        }
      };
      const plain = () => {
        refuseSpecial(pos);
        const start = pos;
        while (pos < text.length && !/[,[\]{}\n]/.test(text[pos]) &&
               !(text[pos] === ':' && /[\s,[\]{}]/.test(text[pos + 1] || ' ')) &&
               !(text[pos] === '#' && /\s/.test(text[pos - 1]))) pos++;
        let end = pos;
        while (end > start && /\s/.test(text[end - 1])) end--;
        if (end === start) throw new YmlError(lineAt(start), 'an empty value in a list');
        return { t: 'scalar', value: text.slice(start, end), plain: true, start, end };
      };
      const value = () => {
        if (text[pos] === '[' || text[pos] === '{') return collection();
        if (text[pos] === '"' || text[pos] === "'") {
          const node = quoted(pos);
          pos = node.end;
          return node;
        }
        return plain();
      };
      const collection = () => {
        const start = pos;
        const list = text[pos] === '[';
        const close = list ? ']' : '}';
        const node = list ? { t: 'list', flow: true, items: [], start } : { t: 'map', flow: true, entries: [], start };
        pos++;
        for (;;) {
          skip();
          if (pos >= text.length) throw new YmlError(lineAt(start), 'a ' + (list ? '[' : '{') + ' that is not closed');
          if (text[pos] === close) break;
          const item = value();
          skip();
          if (list) {
            node.items.push(item);
          } else {
            if (item.t !== 'scalar' || text[pos] !== ':') throw new YmlError(lineAt(pos), 'a { } without "name: value"');
            pos++;
            skip();
            const empty = text[pos] === ',' || text[pos] === '}';
            addEntry(node, { key: item.value, node: empty ? { t: 'null' } : value(), line: lineAt(item.start) });
            skip();
          }
          if (text[pos] === ',') pos++;
          else if (text[pos] !== close) throw new YmlError(lineAt(pos), 'a missing comma or ' + close);
        }
        node.end = ++pos;
        return node;
      };
      return collection();
    }

    function addEntry(map, entry) {
      if (map.entries.some((e) => e.key === entry.key)) throw new YmlError(entry.line, '"' + entry.key + '" is there twice');
      map.entries.push(entry);
    }

    // Nothing but a comment may follow a value.
    function endOfValue(pos) {
      const line = lineAt(pos);
      if (!/^\s*$|^\s+#/.test(text.slice(pos, lines[line].end))) throw new YmlError(line, 'text after the value');
      return line;
    }

    // The value that starts at pos on the current row; parent is the indent of its key.
    function inline(pos, parent) {
      refuseSpecial(pos);
      let node;
      if (text[pos] === '[' || text[pos] === '{') {
        node = flow(pos);
      } else if (text[pos] === '"' || text[pos] === "'") {
        node = quoted(pos);
      } else {
        const rest = text.slice(pos, lines[lineAt(pos)].end);
        const comment = rest.search(/\s#/);
        const value = (comment < 0 ? rest : rest.slice(0, comment)).trimEnd();
        if (/:(\s|$)/.test(value)) throw new YmlError(lineAt(pos), 'a ":" inside a value without quotes');
        node = { t: 'scalar', value, plain: true, start: pos, end: pos + value.length };
        if (/^(~|null)$/i.test(value)) node.t = 'null';
      }
      const last = endOfValue(node.end);
      while (at < rows.length && rows[at].line <= last) at++;
      if (at < rows.length && rows[at].indent > parent) throw new YmlError(rows[at].line, 'an indent that does not fit the line above');
      return node;
    }

    const isItem = (row) => /^-(\s|$)/.test(text.slice(row.start, lines[row.line].end));

    function block(indent) {
      const row = rows[at];
      return isItem(row) ? list(indent) : map(indent);
    }

    function list(indent) {
      const node = { t: 'list', flow: false, items: [], lasts: [], start: rows[at].start };
      const lastLine = () => rows[at - 1].line; // the last line read
      while (at < rows.length && rows[at].indent === indent && isItem(rows[at])) {
        if (node.items.length) node.lasts.push(lastLine());
        const row = rows[at];
        const rest = text.slice(row.start + 1, lines[row.line].end);
        const pad = rest.match(/^\s*/)[0].length;
        if (!rest.trim() || rest.trim()[0] === '#') {
          at++;
          node.items.push(at < rows.length && rows[at].indent > indent ? block(rows[at].indent) : { t: 'null' });
          continue;
        }
        const start = row.start + 1 + pad;
        const inner = { line: row.line, indent: indent + 1 + pad, start };
        if (isItem(inner) || keyAt(inner)) {
          rows[at] = inner; // "- name: value": a map that starts on this line
          node.items.push(block(inner.indent));
        } else {
          node.items.push(inline(start, indent));
        }
      }
      node.lasts.push(lastLine());
      if (at < rows.length && rows[at].indent > indent) throw new YmlError(rows[at].line, 'an indent that does not fit the line above');
      return node;
    }

    // The "name:" a row starts with, or null.
    function keyAt(row) {
      const end = lines[row.line].end;
      const c = text[row.start];
      if (c === '"' || c === "'") {
        const q = quoted(row.start);
        return /^:(\s|$)/.test(text.slice(q.end, end)) ? { key: q.value, end: q.end } : null;
      }
      if (c === '[' || c === '{') return null;
      const m = text.slice(row.start, end).match(/^(.*?)\s*:(?=\s|$)/);
      if (!m || /\s#/.test(m[1])) return null;
      return { key: m[1], end: row.start + m[1].length };
    }

    function map(indent) {
      const node = { t: 'map', flow: false, entries: [], indent, start: rows[at].start };
      while (at < rows.length && rows[at].indent === indent && !isItem(rows[at])) {
        const row = rows[at];
        refuseSpecial(row.start);
        const k = keyAt(row);
        if (!k || !k.key || k.key === '<<' || k.key[0] === '?') throw new YmlError(row.line, 'not a "name: value" line');
        const colon = text.indexOf(':', k.end) + 1;
        const entry = { key: k.key, keyStart: row.start, keyEnd: k.end, colon, line: row.line };
        const rest = text.slice(colon, lines[row.line].end);
        if (!rest.trim() || /^\s+#/.test(rest)) {
          at++;
          const next = rows[at];
          entry.node = next && (next.indent > indent || (next.indent === indent && isItem(next))) ? block(next.indent) : { t: 'null' };
        } else {
          entry.node = inline(colon + rest.match(/^\s*/)[0].length, indent);
        }
        entry.last = at > 0 ? rows[at - 1].line : row.line;
        if (entry.node.flow) entry.last = lineAt(entry.node.end - 1);
        addEntry(node, entry);
      }
      if (at < rows.length && rows[at].indent > indent) throw new YmlError(rows[at].line, 'an indent that does not fit the line above');
      return node;
    }

    let top = { t: 'map', flow: false, entries: [], indent: 0 };
    if (rows.length) {
      if (rows[0].indent !== 0 || isItem(rows[0])) throw new YmlError(rows[0].line, 'not a "name: value" line');
      top = map(0);
      if (at < rows.length) throw new YmlError(rows[at].line, 'an indent that does not fit the lines above');
    }
    return { text, lines, lineAt, root: top };
  }

  const child = (node, key) => (node && node.t === 'map' ? node.entries.find((e) => e.key === key) : undefined);

  function find(doc, path) {
    let node = doc.root, entry;
    for (const key of path) {
      entry = child(node, key);
      if (!entry) return undefined;
      node = entry.node;
    }
    return entry;
  }

  // What a node holds, without its layout. A plain value and a quoted one differ:
  // no is off, "no" is a text.
  function model(node) {
    if (node.t === 'null') return null;
    if (node.t === 'scalar') return node.plain ? { plain: node.value } : { text: node.value };
    if (node.t === 'list') return { list: node.items.map(model) };
    return { map: node.entries.map((e) => [e.key, model(e.node)]) };
  }

  // --- values as the page uses them ---------------------------------------------

  const BOOL = { true: true, yes: true, on: true, false: false, no: false, off: false };

  // The value of a node as the setting's type has it; undefined when nothing is
  // set. A value that does not fit the type comes back as its text.
  function read(node, setting) {
    if (!node || node.t === 'null') return undefined;
    const kind = setting.type;
    if (node.t === 'scalar') {
      if (kind === 'bool' && node.plain && node.value.toLowerCase() in BOOL) return BOOL[node.value.toLowerCase()];
      if ((kind === 'int' || kind === 'number') && node.plain && node.value !== '' && !isNaN(node.value)) return Number(node.value);
      if (kind === 'choice' && node.plain && node.value.toLowerCase() in BOOL && !setting.choices.includes(node.value))
        return BOOL[node.value.toLowerCase()] ? 'yes' : 'no';
      return node.value;
    }
    if (node.t === 'list') {
      if (setting.fields) return node.items.map((n) => readItem(n, setting));
      return node.items.map((n) => { const v = read(n, { type: setting.item || 'text' }); return v === undefined ? '' : v; });
    }
    return readItem(node, setting);
  }

  function readItem(node, setting) {
    const out = {};
    if (node.t !== 'map') return out;
    for (const e of node.entries) {
      const field = (setting.fields || []).find((f) => f.name === e.key);
      if (!field) throw new YmlError(e.line || 0, '"' + e.key + '" is not a field of ' + setting.name);
      const v = read(e.node, field);
      if (v !== undefined) out[e.key] = v;
    }
    return out;
  }

  // --- writing --------------------------------------------------------------------

  // The server sends __kept_3s__ in place of the third saved password. The letter
  // says how it is written in the file: a, fits anywhere; p, plain; s, inside
  // single quotes; d, inside double quotes. It must be written the same way again.
  const KEPT = /__kept_\d+([apsd])__/g;

  // A text as YAML: plain when that is certain to be read back as the same text.
  function scalar(s, inFlow) {
    const styles = [...s.matchAll(KEPT)].map((m) => m[1]).filter((c) => c !== 'a');
    if (styles.length) {
      const text = s.replace(KEPT, 'x');
      const plain = scalar(text, inFlow) === text;
      if (styles.every((c) => c === 's')) return "'" + s.replace(/'/g, "''") + "'";
      if (styles.every((c) => c === 'd')) return '"' + s.replace(/[\\"]/g, '\\$&') + '"';
      if (styles.every((c) => c === 'p') && plain && !inFlow) return s;
      throw new Error('Type the password again to make this change.');
    }
    const safe = inFlow ? /^[A-Za-z0-9_./][A-Za-z0-9_./%-]*$/ : /^([A-Za-z0-9_./]|:(?=\d))(?:[^\s:#\\"'\x00-\x1f\x7f]|:(?=[^\s])|#|["'\\]| (?=[^\s#]))*$/;
    if (safe.test(s) && !/^[-+]?0[xob]/i.test(s) && !PLAIN_WORD.test(s) && !/\s#|:(\s|$)|[\x00-\x1f\x7f\u0085\u2028\u2029]/.test(s) &&
        !(NUMBERLIKE.test(s) && !/[a-zA-Z:/]/.test(s.replace(/^[-+]?0[xob]|e[-+]?\d+$/i, ''))) && !/^\.(nan|inf)$/i.test(s))
      return s;
    if (!/[\x00-\x1f\x7f\u0085\u2028\u2029]/.test(s)) return "'" + s.replace(/'/g, "''") + "'";
    return '"' + s.replace(/[\\"]/g, '\\$&').replace(/[\x00-\x1f\x7f\u0085\u2028\u2029]/g,
      (c) => '\\u' + c.charCodeAt(0).toString(16).padStart(4, '0')) + '"';
  }

  function one(value, setting, inFlow) {
    if (setting.type === 'bool' && typeof value === 'boolean') return String(value);
    if ((setting.type === 'int' || setting.type === 'number') && typeof value === 'number') return String(value);
    return scalar(String(value), inFlow);
  }

  // Lines for a value: the first goes behind "name:", the others below it.
  function emit(value, setting, indent) {
    if (setting.type === 'choices' || (setting.type === 'list' && !setting.fields))
      return [' [' + value.map((v) => one(v, { type: setting.item || 'text' }, true)).join(', ') + ']'];
    if (setting.type !== 'list') return [' ' + one(value, setting)];
    if (!value.length) return [' []'];
    const pad = ' '.repeat(indent + 2);
    const out = [''];
    for (const item of value) {
      const rows = [];
      for (const field of setting.fields) {
        if (item[field.name] === undefined) continue;
        const [first, ...more] = emit(item[field.name], field, indent + 4);
        rows.push(field.name + ':' + first, ...more);
      }
      rows.forEach((row, i) => out.push(i === 0 ? pad + '- ' + row : (/^\s/.test(row) ? row : pad + '  ' + row)));
      if (!rows.length) out.push(pad + '- {}');
    }
    return out;
  }

  const eolOf = (text) => (/\r\n/.test(text) ? '\r\n' : '\n');

  function insertAfterLine(doc, line, rows) {
    const l = doc.lines[line];
    const eol = eolOf(doc.text);
    return doc.text.slice(0, l.end) + eol + rows.join(eol) + doc.text.slice(l.end);
  }

  // The outermost map written as { } that holds this value.
  function foldedAbove(doc, path) {
    for (let n = 1; n < path.length; n++) {
      const entry = find(doc, path.slice(0, n));
      if (entry && entry.node.t === 'map' && entry.node.flow) return entry;
    }
    return undefined;
  }

  // Gives each of its entries a line of its own.
  function unfold(doc, entry) {
    const indent = entry.keyStart - doc.lines[entry.line].start + 2;
    const rows = entry.node.entries.map((e) => {
      const n = e.node;
      return ' '.repeat(indent) + scalar(e.key) + ':' + (n.t === 'null' ? '' : ' ' + doc.text.slice(n.start, n.end));
    });
    const eol = eolOf(doc.text);
    return doc.text.slice(0, entry.node.start).trimEnd() + doc.text.slice(entry.node.end, doc.lines[entry.last].end) +
      rows.map((r) => eol + r).join('') + doc.text.slice(doc.lines[entry.last].end);
  }

  // Changes the model the way the text is about to change, for the comparison.
  function changeModel(m, path, value) {
    const [key, ...rest] = path;
    const map = m && m.map ? m.map.slice() : [];
    const i = map.findIndex((e) => e[0] === key);
    if (!rest.length && value === undefined) {
      if (i >= 0) map.splice(i, 1);
    } else {
      const next = rest.length ? changeModel(i >= 0 ? map[i][1] : null, rest, value) : value;
      if (i >= 0) map[i] = [key, next]; else map.push([key, next]);
    }
    return map.length ? { map } : null;
  }

  // Entries of a list without the names that are empty: the page does not write those.
  const bare = (m) => (m && m.map ? { map: m.map.filter(([, v]) => v !== null && v.text !== '' && !(v.list && !v.list.length)).map(([k, v]) => [k, bare(v)]) }
    : m && m.list ? { list: m.list.map(bare) }
      : m && m.plain !== undefined && m.plain.toLowerCase() in BOOL ? { plain: BOOL[m.plain.toLowerCase()] }
        : m && 'text' in m && scalar(m.text) === m.text ? { plain: m.text } : m);
  const sorted = (m) => (m && m.map ? { map: m.map.map(([k, v]) => [k, sorted(v)]).sort((a, b) => (a[0] < b[0] ? -1 : 1)) }
    : m && m.list ? { list: m.list.map(sorted) } : m);
  const inLists = (m) => (m && m.map ? { map: m.map.map(([k, v]) => [k, inLists(v)]) } : m && m.list ? bare(m) : m);
  const same = (a, b) => JSON.stringify(sorted(inLists(a))) === JSON.stringify(sorted(inLists(b)));

  function checked(before, after, path, value) {
    let ok = false;
    try { ok = same(model(parse(after).root), changeModel(model(before.root), path, value)); } catch (e) { /* not ok */ }
    if (!ok) throw new Error('This change cannot be made safely here. Use the Configuration page for ' + path.join(' > ') + '.');
    return after;
  }

  // Sets one value. path is ['name'], ['pathDefaults', 'name'] or ['paths', path,
  // 'name']; order is the list of names a new line is placed by.
  function set(text, path, value, setting, order) {
    const before = parse(text);
    const rowsAt = (indent) => emit(value, setting, indent);
    const wanted = model(parse('x:' + rowsAt(0).join('\n')).root).map[0][1];
    return checked(before, put(before, path, rowsAt, order || []), path, wanted);
  }

  function put(doc, path, rowsAt, order) {
    const { text } = doc;
    const eol = eolOf(text);
    const entry = find(doc, path);
    const name = path[path.length - 1];
    if (entry && entry.keyStart !== undefined) {
      const indent = entry.keyStart - doc.lines[entry.line].start;
      const rows = rowsAt(indent);
      const n = entry.node;
      if (n.t === 'list' && !n.flow && rows.length > 1) return replaceItems(doc, entry, rows);
      const inlineValue = n.start !== undefined && (n.t === 'scalar' || n.t === 'null' || n.flow);
      const lineEnd = doc.lines[entry.last].end;
      const from = inlineValue ? n.end : entry.colon;
      // What follows on the line, a comment, stays there.
      const comment = text.slice(from, inlineValue ? lineEnd : doc.lines[entry.line].end);
      return text.slice(0, entry.colon) + rows[0] + comment + rows.slice(1).map((r) => eol + r).join('') + text.slice(lineEnd);
    }
    const parentPath = path.slice(0, -1);
    const parent = parentPath.length ? find(doc, parentPath) : { node: doc.root, line: -1 };
    if (!parent) { // the map itself is missing: made with this one entry in it
      return put(doc, parentPath, (indent) => {
        const inner = rowsAt(indent + 2);
        return ['', ' '.repeat(indent + 2) + scalar(name) + ':' + inner[0], ...inner.slice(1)];
      }, []);
    }
    const folded = foldedAbove(doc, path);
    if (folded) return put(parse(unfold(doc, folded)), path, rowsAt, order);
    if (parent.node.t !== 'map') {
      if (parent.node.t !== 'null') throw new Error(parentPath.join(' > ') + ' is not a list of settings.');
      const indent = parent.keyStart - doc.lines[parent.line].start + 2;
      const rows = rowsAt(indent);
      return insertAfterLine(doc, parent.line, [' '.repeat(indent) + scalar(name) + ':' + rows[0], ...rows.slice(1)]);
    }
    const { entries, indent } = parent.node;
    const rows = rowsAt(indent);
    const added = [' '.repeat(indent) + scalar(name) + ':' + rows[0], ...rows.slice(1)];
    if (!entries.length) return text + (text && !text.endsWith('\n') ? eol : '') + added.join(eol) + eol;
    // Behind the nearest setting that comes before it, else at the end.
    let after = entries[entries.length - 1];
    for (let i = order.indexOf(name) - 1; i >= 0; i--) {
      const e = entries.find((x) => x.key === order[i]);
      if (e) { after = e; break; }
    }
    return insertAfterLine(doc, after.last, added);
  }

  // A list of entries: those that stay the same keep their lines, comments included.
  function replaceItems(doc, entry, rows) {
    const { text, lines } = doc;
    const eol = eolOf(text);
    const old = entry.node.items.map((item, i) => {
      const from = i ? entry.node.lasts[i - 1] + 1 : entry.line + 1;
      return { is: JSON.stringify(sorted(bare(model(item)))), raw: text.slice(lines[from].start, lines[entry.node.lasts[i]].end) };
    });
    const added = [];
    const first = rows[1].match(/^ */)[0];
    for (const row of rows.slice(1)) {
      if (row.startsWith(first + '- ')) added.push([row]); else added[added.length - 1].push(row);
    }
    const wanted = parse('x:\n' + rows.slice(1).join('\n')).root.entries[0].node.items.map((n) => JSON.stringify(sorted(bare(model(n)))));
    // An entry can only keep its lines when the new ones have the same indent.
    const indent = entry.node.start - lines[doc.lineAt(entry.node.start)].start;
    let next = 0;
    const out = added.map((item, i) => {
      const at = old.findIndex((o, j) => j >= next && o.is === wanted[i]);
      if (at < 0) return item.map((r) => ' '.repeat(indent) + r.slice(first.length)).join(eol);
      next = at + 1;
      return old[at].raw;
    });
    return text.slice(0, lines[entry.line].end) + out.map((o) => eol + o).join('') + text.slice(lines[entry.last].end);
  }

  // Takes one value, or a whole path, out. Comments above it stay.
  function remove(text, path) {
    const doc = parse(text);
    const entry = find(doc, path);
    if (!entry) return text;
    const folded = foldedAbove(doc, path);
    if (folded) return checked(doc, remove(unfold(doc, folded), path), path, undefined);
    const next = entry.last + 1 < doc.lines.length ? doc.lines[entry.last + 1].start : text.length;
    return checked(doc, text.slice(0, doc.lines[entry.line].start) + text.slice(next), path, undefined);
  }

  // Adds a path without settings.
  function addPath(text, name) {
    if (find(parse(text), ['paths', name])) throw new Error('There is already a path with this name.');
    return checked(parse(text), put(parse(text), ['paths', name], () => [''], []), ['paths', name], null);
  }

  const paths = (doc) => {
    const entry = find(doc, ['paths']);
    return entry && entry.node.t === 'map' ? entry.node.entries.map((e) => e.key) : [];
  };

  const api = { YmlError, parse, find, read, set, remove, addPath, paths, scalar };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.Yml = api;
})(this);
