/* Plays one recorded file on the Recordings page, without the playback server.
 * Needs `player`, the video element of the page. */
// MediaMTX's "empty moov" fMP4 has no duration or index, so <video src> must fetch the
// whole file first. Play via MSE instead, appending only what action=fragidx says is needed.

const MSE_CHUNK  = 1 << 20; // 1 MiB fetch granularity
const MSE_AHEAD  = 25;      // seconds of buffer to keep ahead of playhead
const MSE_BEHIND = 30;      // seconds of buffer to keep behind playhead

let mseSession = null;

function destroyMse() {
  const s = mseSession;
  if (!s) return;
  mseSession = null;
  s.stopped = true;
  try { s.abort(); } catch (e) {}
  player.onseeking = null;
  player.ontimeupdate = null;
  if (s.objectUrl) { try { URL.revokeObjectURL(s.objectUrl); } catch (e) {} }
}

function bufferedEndAt(sb, t) {
  for (let i = 0; i < sb.buffered.length; i++) {
    if (t >= sb.buffered.start(i) - 0.25 && t <= sb.buffered.end(i) + 0.25)
      return sb.buffered.end(i);
  }
  return t;
}

function isBuffered(sb, t) {
  for (let i = 0; i < sb.buffered.length; i++) {
    if (t >= sb.buffered.start(i) && t < sb.buffered.end(i) - 0.1) return true;
  }
  return false;
}

function playNative(url) {
  destroyMse();
  player.src = url;
  player.play().catch(() => {});
}

function startMse(url, idx, mime) {
  const ms = new MediaSource();
  const s = {
    url, idx, ms, sb: null,
    fetchOff: idx.init, stopped: false, pumping: false, pumpPromise: null,
    seekToken: 0, opChain: Promise.resolve(), ac: null, objectUrl: null,
  };
  mseSession = s;

  // Byte offset of the last keyframe at or before time t.
  s.offsetForTime = (t) => {
    const fr = idx.frags;
    let lo = 0, hi = fr.length - 1, ans = 0;
    while (lo <= hi) {
      const m = (lo + hi) >> 1;
      if (fr[m][0] <= t) { ans = m; lo = m + 1; } else hi = m - 1;
    }
    return fr[ans][1];
  };

  s.abort = () => { if (s.ac) { try { s.ac.abort(); } catch (e) {} s.ac = null; } };

  s.fetchRange = async (a, b) => {
    s.ac = new AbortController();
    const res = await fetch(url, {
      headers: { Range: 'bytes=' + a + '-' + b },
      signal: s.ac.signal, cache: 'no-store',
    });
    const buf = new Uint8Array(await res.arrayBuffer());
    s.ac = null;
    return buf;
  };

  // Serialise every SourceBuffer mutation: each op waits for the previous
  // to fire updateend so we never touch the buffer while it is updating.
  s.sbOp = (fn) => {
    s.opChain = s.opChain.then(() => new Promise((resolve, reject) => {
      if (s.stopped || !s.sb) return resolve();
      const sb = s.sb;
      const done = () => { sb.removeEventListener('updateend', done); sb.removeEventListener('error', err); resolve(); };
      const err  = () => { sb.removeEventListener('updateend', done); sb.removeEventListener('error', err); reject(new Error('SourceBuffer error')); };
      sb.addEventListener('updateend', done);
      sb.addEventListener('error', err);
      try { fn(sb); } catch (e) { sb.removeEventListener('updateend', done); sb.removeEventListener('error', err); reject(e); }
    }));
    return s.opChain;
  };

  s.objectUrl = URL.createObjectURL(ms);
  player.src = s.objectUrl;

  ms.addEventListener('sourceopen', async () => {
    if (s.stopped) return;
    try {
      s.sb = ms.addSourceBuffer(mime);
      try { s.sb.mode = 'segments'; } catch (e) {}
      if (idx.duration > 0) { try { ms.duration = idx.duration; } catch (e) {} }
      const init = await s.fetchRange(0, idx.init - 1);
      if (s.stopped) return;
      await s.sbOp((sb) => sb.appendBuffer(init));
      s.fetchOff = idx.init;
      pumpMse(s);
      player.play().catch(() => {});
    } catch (e) {
      if (!s.stopped) playNative(url);
    }
  });

  player.onseeking = () => onMseSeek(s);
  player.ontimeupdate = () => { if (!s.pumping) pumpMse(s); };
}

function pumpMse(s) {
  if (s.stopped || s.pumping || !s.sb) return s.pumpPromise || Promise.resolve();
  s.pumping = true;
  const gen = s.seekToken; // a seek bumps seekToken and stops this pump
  s.pumpPromise = (async () => {
    try {
      while (!s.stopped && s.seekToken === gen) {
        const ct = player.currentTime;
        if (bufferedEndAt(s.sb, ct) - ct > MSE_AHEAD) break;
        if (s.fetchOff >= s.idx.size) {
          try { if (s.ms.readyState === 'open') s.ms.endOfStream(); } catch (e) {}
          break;
        }
        const a = s.fetchOff;
        const b = Math.min(s.idx.size - 1, a + MSE_CHUNK - 1);
        let data;
        try { data = await s.fetchRange(a, b); }
        catch (e) { break; } // aborted by a seek, or a network error
        if (s.stopped || s.seekToken !== gen) break;
        try {
          await s.sbOp((sb) => sb.appendBuffer(data));
        } catch (e) {
          if (e && e.name === 'QuotaExceededError') {
            await evictMse(s, true);
            try { await s.sbOp((sb) => sb.appendBuffer(data)); }
            catch (e2) { break; }
          } else { break; }
        }
        s.fetchOff = b + 1;
        await evictMse(s, false);
      }
    } finally {
      s.pumping = false;
    }
  })();
  return s.pumpPromise;
}

async function evictMse(s, aggressive) {
  if (s.stopped || !s.sb || !s.sb.buffered.length) return;
  const ct = player.currentTime;
  const start = s.sb.buffered.start(0);
  const removeEnd = ct - (aggressive ? 5 : MSE_BEHIND);
  if (removeEnd > start + 1) {
    try { await s.sbOp((sb) => sb.remove(start, removeEnd)); } catch (e) {}
  }
}

async function onMseSeek(s) {
  if (s.stopped || !s.sb) return;
  const t = player.currentTime;
  if (isBuffered(s.sb, t)) { pumpMse(s); return; }
  const token = ++s.seekToken;
  s.abort();
  try { await s.pumpPromise; } catch (e) {} // let the pump fully stop
  try { await s.opChain; } catch (e) {}
  if (s.stopped || token !== s.seekToken) return;
  // Reset the parser so the next append starts a fresh coded-frame group at
  // the new fragment instead of trying to continue the previous one.
  try { s.sb.abort(); } catch (e) {}
  if (s.sb.buffered.length) {      // drop stale ranges to free quota
    const a = s.sb.buffered.start(0);
    const b = s.sb.buffered.end(s.sb.buffered.length - 1);
    try { await s.sbOp((sb) => sb.remove(a, b)); } catch (e) {}
  }
  if (s.stopped || token !== s.seekToken) return;
  s.fetchOff = s.offsetForTime(t); // jump straight to the keyframe
  pumpMse(s);
}

// file: the address of the recording; index: the address of its fragment index.
async function playFile(file, index) {
  destroyMse();
  player.removeAttribute('src');
  player.load();
  if (!('MediaSource' in window)) { playNative(file); return; }
  const idx = await fetch(index, { cache: 'no-store' }).then((res) => res.json()).catch(() => null);
  const mime = idx && 'video/mp4; codecs="' + idx.codecs + '"';
  if (!idx || !idx.ok || !idx.codecs || !idx.init || !Array.isArray(idx.frags) || !idx.frags.length ||
      !MediaSource.isTypeSupported(mime)) {
    playNative(file);
    return;
  }
  startMse(file, idx, mime);
}
