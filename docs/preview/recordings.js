/* The Recordings page. Which days have footage comes from the files (action=days),
 * the parts of a day from MediaMTX's playback server (action=timeline), and so does
 * the video, for any start and length (action=clip). Viewer accounts use only
 * view.cgi, administrators config.cgi; the list of files, with delete, is for administrators. */
(function () {
  'use strict';

  const $ = (id) => document.getElementById(id);
  const { dayKey, dayStart, clock, length } = Footage;
  const MIN_VIEW = 60e3; // the most the timeline zooms in
  const LIST_STEP = 100;

  let stream = '';
  let days = new Set();
  let day = dayKey(Date.now());
  let month = null;      // the month the calendar shows: [year, 0 to 11]
  let parts = [];        // of the day, in order
  let view = [0, 0];     // the times at both ends of the timeline
  let clip = null;       // {from, to} chosen to save
  let playing = null;    // {start, stop, only}: the time the video began, the end of its part
  let fileName = '';     // of the file that plays, when it is not the timeline
  let partsShown = LIST_STEP;
  let loads = 0;         // so an answer that comes too late is dropped
  const codecs = new Map(); // start of a part -> what codecOf found

  const API = VIEWER ? 'view.cgi' : 'config.cgi';

  const make = (tag, props, ...children) => {
    const el = Object.assign(document.createElement(tag), props);
    el.append(...children);
    return el;
  };
  const dayEnds = () => [dayStart(day), dayStart(day, 1)];
  const iso = (ms) => new Date(ms).toISOString();
  const niceDay = (ms) => new Date(ms).toLocaleDateString(undefined, { weekday: 'short', year: 'numeric', month: 'short', day: 'numeric' });

  const clipUrl = (from, to, format) => API + '?action=clip&path=' + encodeURIComponent(stream) +
    '&start=' + encodeURIComponent(iso(from)) + '&duration=' + ((to - from) / 1000).toFixed(3) + '&format=' + format;

  function save(from, to) {
    const a = make('a', { href: clipUrl(from, to, 'mp4') + '&download=1', download: '' });
    document.body.append(a);
    a.click();
    a.remove();
  }

  // --- messages -----------------------------------------------------------------------

  const notes = new Map();
  function note(kind, text, link) {
    if (text) notes.set(kind, [text, link]); else notes.delete(kind);
    $('notes').textContent = '';
    for (const [t, to] of notes.values())
      $('notes').append(make('div', { textContent: t }, ...(to && !VIEWER ? [' ', make('a', { href: to[0], textContent: to[1] })] : [])));
  }

  const CAMERAS_PAGE = ['cameras.html', 'Open the Cameras page'];
  const STORAGE_NOTES = {
    none: ['No disk has been chosen for recordings.', CAMERAS_PAGE],
    missing: ['The SD card or disk for the recordings is not there. It may have been taken out, or it is not ready yet.', CAMERAS_PAGE],
    full: ['The disk for the recordings is full, or nearly. New video may not be recorded.', CAMERAS_PAGE],
    unwritable: ['The app cannot write to the recordings folder, so nothing new is recorded.'],
    folder: ['The app cannot write to the folder of one stream, so that stream is not recorded: ']
  };

  // Black cover over the video, with a reason; null takes it away.
  function cover(text, part) {
    $('cover').hidden = text === null;
    $('coverText').textContent = text || '';
    $('coverSave').hidden = !part;
    $('coverSave').onclick = () => save(part.start, part.end);
  }

  // --- loading ------------------------------------------------------------------------

  const getJson = (url) => fetch(url, { cache: 'no-store' }).then(async (res) => {
    const body = await res.json().catch(() => null);
    if (body === null) throw new Error('HTTP ' + res.status);
    if (res.status === 403) throw new Error(body.error);
    return body;
  });

  async function loadStreams() {
    const names = await getJson(API + '?action=streams');
    names.sort();
    const wanted = stream || new URLSearchParams(location.search).get('path');
    $('stream').textContent = '';
    for (const n of names) $('stream').add(new Option(n));
    stream = names.includes(wanted) ? wanted : names[0] || '';
    $('stream').value = stream;
  }

  async function loadDays() {
    const found = await getJson(API + '?action=days' + (stream ? '&path=' + encodeURIComponent(stream) : ''));
    if (!found.ok) throw new Error(found.error);
    if (found.folder) note('storage', STORAGE_NOTES.folder[0] + found.folder);
    else note('storage', ...(STORAGE_NOTES[found.storage] || ['']));
    days = Footage.daysOf(found.ranges, found.unit);
  }

  async function loadDay(quiet) {
    const turn = ++loads;
    const [from, to] = dayEnds();
    if (!quiet) {
      parts = [];
      view = [from, to];
      partsShown = LIST_STEP;
      $('dayInfo').textContent = stream ? 'Loading ' + niceDay(from) + '...' : '';
    }
    $('day').value = day;
    month = month && quiet ? month : day.split('-').slice(0, 2).map((n, i) => n - i);
    drawCalendar();
    draw();
    if (!stream) {
      cover('There are no recordings yet.');
      return;
    }
    let list, error = '';
    try {
      list = await getJson(API + '?action=timeline&path=' + encodeURIComponent(stream) +
        '&start=' + encodeURIComponent(iso(from)) + '&end=' + encodeURIComponent(iso(to)));
    } catch (e) {
      error = e.message;
    }
    if (turn !== loads) return;
    if (list && !Array.isArray(list)) {
      error = list.error || 'unexpected answer';
      list = null;
    }
    const nothing = /no .*segments/i.test(error);
    note('playback', '');
    if (/disabled|unreachable/.test(error))
      note('playback', VIEWER ? 'Playback is turned off on this device.' : 'The timeline needs MediaMTX\u2019s playback server. Turn on "playback", with playbackAddress 127.0.0.1:9996.', ['settings.html', 'Open All settings']);
    else if (/MPEG-TS/i.test(error))
      note('playback', 'This camera is recorded as MPEG-TS, which the timeline cannot show. Set recordFormat to fmp4 for new recordings.' + (VIEWER ? '' : ' The files are under Recorded files.'), ['settings.html', 'Open All settings']);
    else if (/not configured/.test(error))
      note('playback', 'MediaMTX has no path for ' + stream + ' anymore, so its recordings cannot be played here.' + (VIEWER ? '' : ' The files are under Recorded files.'));
    else if (error && !nothing)
      note('playback', 'The timeline of this day cannot be read: ' + error);
    else if (nothing && days.has(day))
      note('playback', 'There are files on this day that the timeline cannot show. They may be from a path that was removed from the configuration, or recorded with another recordPath, or have only just been started.' + (VIEWER ? '' : ' They are under Recorded files.'));
    parts = list ? Footage.partsOf(list, from, to) : [];
    if (parts.length) days.add(day);
    zoneNote(list || [], from);
    const total = parts.reduce((sum, p) => sum + p.end - p.start, 0);
    $('dayInfo').textContent = niceDay(from) + ': ' + (parts.length ? length(total) + ' recorded in ' + parts.length + (parts.length === 1 ? ' part' : ' parts') : 'no recordings');
    if (!playing && !fileName) cover(parts.length ? 'Click the timeline to watch from that time.' : 'No recordings on this day.');
    drawCalendar();
    draw();
  }

  // Someone looking from another time zone should know whose clock this is.
  function zoneNote(list, from) {
    const own = list.find((e) => Date.parse(e.start) !== from);
    const device = own ? Footage.offsetOf(own.start) : null;
    const here = own ? -new Date(own.start).getTimezoneOffset() : 0;
    const name = (min) => 'UTC' + (min < 0 ? '-' : '+') + Math.floor(Math.abs(min) / 60) + (min % 60 ? ':' + String(Math.abs(min) % 60).padStart(2, '0') : '');
    note('zone', device === null || device === here ? '' :
      'Times are in the time zone of this browser (' + name(here) + '). The device\u2019s clock is on ' + name(device) + '.');
  }

  async function loadStorage() {
    if (VIEWER) return;
    const st = await getJson('config.cgi?action=storage').catch(() => ({}));
    $('storage').textContent = st.ok ? fmtSize(st.free) + ' free of ' + fmtSize(st.total) : '';
  }

  const lastDay = () => [...days].sort().pop() || dayKey(Date.now());

  async function loadAll(toLatest) {
    try {
      await loadStreams();
      await loadDays();
      if (toLatest) day = lastDay();
      month = null;
      await loadDay();
    } catch (e) {
      cover('The recordings cannot be loaded: ' + e.message);
    }
    loadStorage();
    if ($('filesBox').open) loadFiles();
  }

  function go(key, then) {
    if (!/^\d{4}-\d{2}-\d{2}$/.test(key)) return Promise.resolve();
    stop();
    day = key;
    setClip(null);
    return loadDay().then(then);
  }

  // The nearest day with recordings before (-1) or after (1) this one.
  function otherDay(way) {
    const all = [...days].sort();
    return way < 0 ? all.filter((d) => d < day).pop() : all.find((d) => d > day);
  }

  // --- drawing ------------------------------------------------------------------------

  function drawCalendar() {
    const [year, m] = month;
    $('month').textContent = new Date(year, m, 1).toLocaleDateString(undefined, { month: 'long', year: 'numeric' });
    const today = dayKey(Date.now());
    $('weeks').textContent = '';
    for (const week of Footage.weeksOf(year, m)) {
      const tr = make('tr', {});
      for (const key of week) {
        const td = make('td', {});
        if (key) {
          const b = make('button', { textContent: +key.slice(8), onclick: () => go(key) });
          b.classList.toggle('has', days.has(key));
          b.classList.toggle('today', key === today);
          b.classList.toggle('chosen', key === day);
          b.setAttribute('aria-label', niceDay(dayStart(key)) + (days.has(key) ? ', recordings' : ', no recordings'));
          if (key === day) b.setAttribute('aria-current', 'date');
          td.append(b);
        }
        tr.append(td);
      }
      $('weeks').append(tr);
    }
    $('dayBack').disabled = !otherDay(-1);
    $('dayOn').disabled = !otherDay(1);
  }

  const place = (ms) => (ms - view[0]) / (view[1] - view[0]);
  const percent = (f) => (f * 100) + '%';

  function boxes(parent, from, to) {
    parent.querySelectorAll('.part, .tick').forEach((el) => el.remove());
    for (const box of Footage.boxesOf(parts, from, to, 1 / Math.max(300, parent.clientWidth))) {
      const el = make('div', { className: 'part' });
      el.style.left = percent(box.from);
      el.style.width = percent(box.to - box.from);
      parent.prepend(el);
    }
  }

  function draw() {
    const [from, to] = dayEnds();
    boxes($('track'), ...view);
    const ruler = $('ruler');
    ruler.textContent = '';
    for (const t of Footage.ticksOf(view[0], view[1], Math.max(3, Math.floor(ruler.clientWidth / 60)))) {
      const at = place(t.at);
      const label = make('span', { textContent: t.label, className: at < 0.02 ? 'first' : at > 0.98 ? 'last' : '' });
      label.style.left = percent(at);
      ruler.append(label);
      const line = make('div', { className: 'tick' });
      line.style.left = percent(at);
      $('track').append(line);
    }
    const zoomed = view[0] > from || view[1] < to;
    $('overview').hidden = !zoomed;
    if (zoomed) {
      boxes($('overview'), from, to);
      $('window').style.left = percent((view[0] - from) / (to - from));
      $('window').style.width = percent((view[1] - view[0]) / (to - from));
    }
    $('zoomOut').disabled = $('zoomDay').disabled = !zoomed;
    $('zoomIn').disabled = view[1] - view[0] <= MIN_VIEW;
    $('panBack').disabled = view[0] <= from;
    $('panOn').disabled = view[1] >= to;
    drawClip();
    drawHead();
    drawParts();
  }

  function drawParts() {
    $('partsTitle').textContent = 'Parts of this day (' + parts.length + ')';
    if (!$('partsBox').open) return;
    const now = position();
    $('parts').textContent = '';
    for (const p of parts.slice(0, partsShown)) {
      const tr = make('tr', { className: now !== null && now >= p.start && now < p.end ? 'playing' : '' },
        make('td', { textContent: clock(p.start) }), make('td', { textContent: clock(p.end) }), make('td', { textContent: length(p.end - p.start) }),
        make('td', {}, make('button', { textContent: 'Play', onclick: () => play(p.start) }),
          make('a', { href: clipUrl(p.start, p.end, 'mp4') + '&download=1', textContent: 'Download' })));
      $('parts').append(tr);
    }
    $('partsMore').hidden = parts.length <= partsShown;
  }

  // --- timeline -----------------------------------------------------------------------

  // Shows `size` milliseconds with `at` in the place it has now, or in the middle.
  function zoomTo(size, at, middle) {
    const [from, to] = dayEnds();
    size = Math.min(to - from, Math.max(MIN_VIEW, size));
    const f = middle ? 0.5 : place(at);
    const start = Math.min(to - size, Math.max(from, at - f * size));
    view = [start, start + size];
    draw();
  }

  const centre = () => {
    const now = position();
    return now !== null && now >= view[0] && now <= view[1] ? now : (view[0] + view[1]) / 2;
  };
  const zoom = (factor) => zoomTo((view[1] - view[0]) * factor, centre(), true);
  const pan = (f) => zoomTo(view[1] - view[0], (view[0] + view[1]) / 2 + f * (view[1] - view[0]), true);

  const timeAt = (e, el, from, to) => {
    const r = el.getBoundingClientRect();
    return from + Math.min(1, Math.max(0, (e.clientX - r.left) / r.width)) * (to - from);
  };

  let drag = null;
  $('track').addEventListener('pointerdown', (e) => {
    if (e.button) return;
    drag = { x: e.clientX, at: timeAt(e, $('track'), ...view), moved: false };
    $('track').setPointerCapture(e.pointerId);
  });
  $('track').addEventListener('pointermove', (e) => {
    const t = timeAt(e, $('track'), ...view);
    $('pointer').textContent = clock(t);
    if (!drag) return;
    drag.moved = drag.moved || Math.abs(e.clientX - drag.x) > 6;
    if (drag.moved) setClip({ from: Math.min(drag.at, t), to: Math.max(drag.at, t) });
  });
  $('track').addEventListener('pointerup', (e) => {
    if (drag && !drag.moved) play(timeAt(e, $('track'), ...view));
    drag = null;
  });
  $('track').addEventListener('pointercancel', () => { drag = null; });
  $('track').addEventListener('pointerleave', () => { if (!drag) $('pointer').textContent = ''; });
  $('track').addEventListener('wheel', (e) => {
    if (!e.ctrlKey && !e.deltaX && !e.shiftKey) return; // the wheel alone scrolls the page
    e.preventDefault();
    if (e.ctrlKey) zoomTo((view[1] - view[0]) * (e.deltaY > 0 ? 1.4 : 1 / 1.4), timeAt(e, $('track'), ...view));
    else pan((e.deltaX || e.deltaY) / 1000);
  }, { passive: false });
  $('track').addEventListener('keydown', (e) => {
    const step = { ArrowLeft: -10, ArrowRight: 10, PageDown: -60, PageUp: 60 }[e.key];
    if (step) skip(step);
    else if (e.key === '+') zoom(0.5);
    else if (e.key === '-') zoom(2);
    else return;
    e.preventDefault();
  });
  $('overview').addEventListener('pointerdown', (e) => zoomTo(view[1] - view[0], timeAt(e, $('overview'), ...dayEnds()), true));

  // --- playing ------------------------------------------------------------------------

  const position = () => (playing ? playing.start + player.currentTime * 1000 : null);

  function drawHead() {
    const now = position();
    $('now').textContent = now === null ? fileName : niceDay(now) + ', ' + clock(now);
    const f = now === null ? -1 : place(now);
    $('head').hidden = f < 0 || f > 1;
    $('head').style.left = percent(f);
    if (now !== null) {
      $('track').setAttribute('aria-valuenow', Math.round((now - dayStart(day)) / 1000));
      $('track').setAttribute('aria-valuetext', clock(now));
    }
    const at = now === null ? -1 : Footage.partAt(parts, now);
    $('partBack').disabled = !parts.length || (at < 0 && !otherDay(-1));
    $('partOn').disabled = !(at < 0 ? parts.length : at + 1 < parts.length) && !otherDay(1);
    for (const b of document.querySelectorAll('[data-skip]')) b.disabled = now === null;
  }

  function stop() {
    playing = null;
    fileName = '';
    destroyMse();
    player.onended = player.onerror = null;
    player.removeAttribute('src');
    player.load();
    drawHead();
  }

  // Plays from a time to the end of its part, or, with `to`, just that piece.
  function play(t, to) {
    const at = Footage.partAt(parts, t);
    const part = parts[at];
    if (!part) {
      $('pointer').textContent = parts.length ? 'Nothing recorded at or after ' + clock(t) : '';
      return;
    }
    const start = Math.max(t, part.start);
    $('pointer').textContent = start > t ? 'Nothing recorded at ' + clock(t) + ', playing from ' + clock(start) : '';
    const end = to ? Math.min(to, part.end) : part.end;
    stop();
    cover(null);
    const mine = playing = { start, stop: end };
    player.defaultPlaybackRate = +$('speed').value;
    player.src = clipUrl(start, Math.max(end, start + 1000), 'fmp4');
    player.onended = () => {
      if (playing !== mine || to) return;
      const next = parts[at + 1]; // jump over the gap
      if (next) play(next.start);
      else cover('This is the last recording of the day.');
    };
    player.onerror = () => { if (playing === mine) explain(part, true); };
    player.play().catch(() => {});
    explain(part, false);
    if (start < view[0] || start > view[1]) zoomTo(view[1] - view[0], start, true);
    drawHead();
    drawParts();
  }

  // Says why a part does not play. Browsers show H.265 as a black picture or stop
  // without a reason, so the codec is read from the first bytes of the video.
  async function explain(part, failed) {
    const mine = playing;
    if (!codecs.has(part.start)) {
      const codec = await firstBytes(clipUrl(part.start, Math.min(part.end, part.start + 1000), 'fmp4')).then(Footage.codecOf).catch((e) => e);
      if (playing !== mine) return;
      if (codec instanceof Error) {
        if (!failed) return;
        stop();
        cover(codec.message, null);
        return;
      }
      codecs.set(part.start, codec);
    }
    if (playing !== mine) return;
    const codec = codecs.get(part.start);
    const plays = !codec || (window.MediaSource ? MediaSource.isTypeSupported('video/mp4; codecs="' + codec[1] + '"') : player.canPlayType('video/mp4; codecs="' + codec[1] + '"') !== '');
    if (plays && !failed) return;
    stop();
    cover(plays ? 'This part cannot be played. It may just have been deleted, or the file is damaged.'
      : 'This was recorded in ' + codec[0] + ', which this browser cannot play. ' +
        (codec[0] === 'H.265' ? 'Another browser or computer may play it. ' : '') + 'Or download it and open it in a player such as VLC.' +
        (VIEWER ? '' : ' To play new recordings in every browser, record the camera in H.264.'), part);
  }

  async function firstBytes(url) {
    const stopper = new AbortController();
    const res = await fetch(url, { cache: 'no-store', signal: stopper.signal });
    if (res.status === 503) throw new Error('Too many recordings are being watched or saved at the same time. Try again in a moment.');
    if (!res.ok) throw new Error('This part cannot be played. It may just have been deleted, or the file is damaged.');
    const reader = res.body.getReader();
    const bytes = [];
    while (bytes.length < 65536) {
      const { done, value } = await reader.read();
      if (done) break;
      for (const b of value.subarray(0, 65536 - bytes.length)) bytes.push(b);
      if (Footage.codecOf(bytes)) break;
    }
    stopper.abort();
    return bytes;
  }

  function skip(seconds) {
    const now = position();
    if (now === null) return;
    const to = now + seconds * 1000;
    const at = (to - playing.start) / 1000;
    for (let i = 0; i < player.buffered.length; i++)
      if (at >= player.buffered.start(i) && at < player.buffered.end(i) - 0.5) {
        player.currentTime = at;
        return;
      }
    if (seconds > 0) { play(to); return; }
    // Backwards over a gap: into the part before it, not on to the next one.
    const i = Footage.partAt(parts, to);
    if (parts[i] && parts[i].start <= to) play(to);
    else if (i > 0) play(Math.max(parts[i - 1].start, parts[i - 1].end + seconds * 1000));
    else if (parts.length) play(parts[0].start);
  }

  function otherPart(way) {
    const now = position();
    if (now === null) {
      if (parts.length) play(parts[way < 0 ? parts.length - 1 : 0].start);
      else if (otherDay(way)) go(otherDay(way), () => { if (parts.length) play(parts[way < 0 ? parts.length - 1 : 0].start); });
      return;
    }
    const i = Footage.partAt(parts, now);
    if (way < 0 && parts[i] && now - parts[i].start > 5000) { play(parts[i].start); return; }
    if (parts[i + way]) { play(parts[i + way].start); return; }
    const key = otherDay(way);
    if (key) go(key, () => { if (parts.length) play(parts[way < 0 ? parts.length - 1 : 0].start); });
  }

  // --- saving a clip --------------------------------------------------------------------

  function drawClip() {
    $('chosen').hidden = !clip || clip.to <= view[0] || clip.from >= view[1];
    if (!clip) return;
    const a = Math.max(0, place(clip.from)), b = Math.min(1, place(clip.to));
    $('chosen').style.left = percent(a);
    $('chosen').style.width = percent(b - a);
  }

  function setClip(next, typed) {
    clip = next;
    if (!typed) {
      $('from').value = clip ? clock(clip.from) : '';
      $('to').value = clip ? clock(clip.to) : '';
    }
    const pieces = clip ? Footage.piecesOf(parts, clip.from, clip.to) : [];
    $('clipPlay').disabled = !pieces.length;
    $('clipSave').disabled = pieces.length !== 1;
    $('clipClear').disabled = !clip && !$('from').value && !$('to').value;
    const box = $('pieces');
    box.textContent = !clip ? 'Drag on the timeline, or type the times.' : !pieces.length ? 'Nothing is recorded between these times.'
      : pieces.length === 1 ? clock(pieces[0].start) + ' to ' + clock(pieces[0].end) + ', ' + length(pieces[0].end - pieces[0].start)
        : 'There are gaps between these times, so this is ' + pieces.length + ' files:';
    if (pieces.length > 1) {
      for (const p of pieces.slice(0, 20))
        box.append(make('div', {}, clock(p.start) + ' to ' + clock(p.end) + ', ' + length(p.end - p.start),
          make('a', { href: clipUrl(p.start, p.end, 'mp4') + '&download=1', textContent: 'Download' })));
      if (pieces.length > 20) box.append(make('div', { textContent: 'and ' + (pieces.length - 20) + ' more: choose a shorter time.' }));
    }
    drawClip();
  }

  function typedClip() {
    const from = Footage.atClock(day, $('from').value), to = Footage.atClock(day, $('to').value, true);
    const both = !isNaN(from) && !isNaN(to);
    setClip(both && to > from ? { from, to } : null, true);
    if (both && to <= from) $('pieces').textContent = 'The end must be later than the start.';
  }

  function useNow(id) {
    const now = position();
    if (now === null) { $('pieces').textContent = 'Nothing is playing.'; return; }
    $(id).value = clock(now);
    typedClip();
  }

  // --- files, for administrators ----------------------------------------------------------

  let files = [];
  let filesShown = LIST_STEP;

  function fmtSize(n) {
    const u = ['B', 'KB', 'MB', 'GB', 'TB'];
    let i = 0;
    while (n >= 1024 && i < u.length - 1) { n /= 1024; i++; }
    return (i ? n.toFixed(1) : n) + ' ' + u[i];
  }

  const fmtTime = (ms) => (ms ? dayKey(ms) + ' ' + clock(ms) : '-');

  // "stream/sub/2026-06-30_14-30-00-000000.mp4": the name has the start, on the device's
  // clock, and with %z in recordPath its time zone; the last change is the end.
  function parseFile(f) {
    const at = f.path.lastIndexOf('/');
    const m = f.path.slice(at + 1).match(/(\d{4})-(\d{2})-(\d{2})[_T](\d{2})-(\d{2})-(\d{2})(?:-\d{6})?(?:_?(Z|[+-]\d{4}))?/);
    let start = f.mtime * 1000;
    if (m && m[7]) start = Date.parse(m[1] + '-' + m[2] + '-' + m[3] + 'T' + m[4] + ':' + m[5] + ':' + m[6] + (m[7] === 'Z' ? 'Z' : m[7].slice(0, 3) + ':' + m[7].slice(3)));
    else if (m) start = new Date(+m[1], m[2] - 1, +m[3], +m[4], +m[5], +m[6]).getTime();
    return { ...f, stream: f.path.slice(0, Math.max(at, 0)) || '(root)', start, end: f.mtime * 1000 };
  }

  function setStatus(msg, kind) {
    $('status').textContent = msg;
    $('status').className = kind || '';
  }

  async function loadFiles() {
    setStatus('Loading...');
    try {
      files = (await getJson('config.cgi?action=recordings')).map(parseFile).sort((a, b) => b.start - a.start);
      drawFiles();
    } catch (e) {
      setStatus('Load failed: ' + e.message, 'err');
    }
  }

  async function removeFile(f) {
    if (!confirm('Delete this recording?\n\n' + f.path)) return;
    setStatus('Deleting...');
    try {
      const res = await fetch('config.cgi?action=delete&file=' + encodeURIComponent(f.path), {
        method: 'POST', headers: { 'X-App-Page': '1' }
      });
      const out = await res.json().catch(() => null);
      if (!res.ok || !out || !out.ok) throw new Error((out && out.error) || 'HTTP ' + res.status);
      files = files.filter((x) => x !== f);
      drawFiles();
      setStatus('Deleted', 'ok');
      loadStorage();
      await loadDays();
      loadDay(true);
    } catch (e) {
      setStatus('Delete failed: ' + e.message, 'err');
    }
  }

  function drawFiles() {
    const chosen = $('fileStream').value;
    $('fileStream').textContent = '';
    $('fileStream').add(new Option('All', ''));
    for (const n of [...new Set(files.map((f) => f.stream))].sort()) $('fileStream').add(new Option(n));
    $('fileStream').value = chosen;
    if ($('fileStream').selectedIndex < 0) $('fileStream').value = '';
    const only = $('fileStream').value;
    const from = Date.parse($('fileFrom').value) || -Infinity, to = Date.parse($('fileTo').value) || Infinity;
    const list = files.filter((f) => (!only || f.stream === only) && f.end >= from && f.start <= to);
    $('rows').textContent = '';
    for (const f of list.slice(0, filesShown)) {
      const url = 'config.cgi?action=recording&file=' + encodeURIComponent(f.path);
      const ts = /\.ts$/i.test(f.path);
      const watch = () => {
        stop();
        cover(null);
        fileName = f.stream + ', file from ' + fmtTime(f.start);
        drawHead();
        player.onerror = () => { if (fileName) cover('This browser cannot play this file. Download it and open it in a player such as VLC.'); };
        playFile(url, 'config.cgi?action=fragidx&file=' + encodeURIComponent(f.path));
        player.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
      };
      $('rows').append(make('tr', {},
        make('td', { textContent: f.stream }), make('td', { textContent: fmtTime(f.start) }), make('td', { textContent: fmtTime(f.end) }),
        make('td', { textContent: fmtSize(f.size) }),
        make('td', {}, make('button', { textContent: 'Play', disabled: ts, onclick: watch, title: ts ? 'Browsers cannot play MPEG-TS files. Download it, or set recordFormat to fmp4 for new recordings.' : '' }),
          make('a', { href: url, download: f.path.split('/').pop(), textContent: 'Download' }),
          make('button', { textContent: 'Delete', className: 'danger', onclick: () => removeFile(f) }))));
    }
    $('empty').hidden = list.length > 0;
    $('filesMore').hidden = list.length <= filesShown;
    setStatus(list.length + (list.length === 1 ? ' file' : ' files'), 'ok');
  }

  // --- buttons ----------------------------------------------------------------------------

  $('stream').onchange = async () => {
    stop();
    setClip(null);
    stream = $('stream').value;
    try {
      await loadDays();
      if (!days.has(day)) day = lastDay();
      month = null;
      await loadDay();
    } catch (e) {
      cover('The recordings cannot be loaded: ' + e.message);
    }
  };
  $('day').onchange = () => { if ($('day').value) go($('day').value); };
  $('dayBack').onclick = () => go(otherDay(-1));
  $('dayOn').onclick = () => go(otherDay(1));
  $('latest').onclick = () => go(lastDay());
  $('reload').onclick = () => { stop(); setClip(null); loadAll(false); };
  const turnMonth = (n) => {
    const d = new Date(month[0], month[1] + n, 1);
    month = [d.getFullYear(), d.getMonth()];
    drawCalendar();
  };
  $('monthBack').onclick = () => turnMonth(-1);
  $('monthOn').onclick = () => turnMonth(1);
  $('zoomIn').onclick = () => zoom(0.5);
  $('zoomOut').onclick = () => zoom(2);
  $('zoomDay').onclick = () => { view = dayEnds(); draw(); };
  $('panBack').onclick = () => pan(-0.5);
  $('panOn').onclick = () => pan(0.5);
  $('partBack').onclick = () => otherPart(-1);
  $('partOn').onclick = () => otherPart(1);
  for (const b of document.querySelectorAll('[data-skip]')) b.onclick = () => skip(+b.dataset.skip);
  $('speed').onchange = () => { player.playbackRate = player.defaultPlaybackRate = +$('speed').value; };
  player.addEventListener('timeupdate', drawHead);
  $('from').onchange = $('to').onchange = typedClip;
  $('fromNow').onclick = () => useNow('from');
  $('toNow').onclick = () => useNow('to');
  $('clipPlay').onclick = () => { const [p] = Footage.piecesOf(parts, clip.from, clip.to); play(p.start, p.end); };
  $('clipSave').onclick = () => { const [p] = Footage.piecesOf(parts, clip.from, clip.to); save(p.start, p.end); };
  $('clipClear').onclick = () => setClip(null);
  $('partsBox').ontoggle = drawParts;
  $('partsMore').onclick = () => { partsShown += LIST_STEP; drawParts(); };
  $('filesBox').ontoggle = () => { if ($('filesBox').open) loadFiles(); };
  $('filesMore').onclick = () => { filesShown += LIST_STEP; drawFiles(); };
  $('fileStream').onchange = $('fileFrom').onchange = $('fileTo').onchange = drawFiles;
  $('fileClear').onclick = () => { $('fileStream').value = $('fileFrom').value = $('fileTo').value = ''; drawFiles(); };
  window.addEventListener('resize', draw);
  // Today grows while one looks at it.
  setInterval(() => { if (!document.hidden && stream && day === dayKey(Date.now())) loadDay(true); }, 60e3);

  ready.then(() => loadAll(true));
})();
