/* The Live page: a tile with video for every camera and path. The page sends the
 * browser's WebRTC offer to the app (action=whep), which hands it to MediaMTX; the
 * video then comes from MediaMTX itself. Every tile in sight plays. One that is
 * scrolled away, or in a tab nobody looks at, stops, to spare the device. */
(function () {
  'use strict';

  const API = VIEWER ? 'view.cgi' : 'config.cgi';
  const STARTS = 2;               // videos that are started at the same time
  const LEAVE_MS = 5000;          // out of sight this long: stop
  const PICTURE_MS = 12000;       // connected or not, there should be a picture by now
  const RETRY_MS = [5000, 10000, 30000];

  const $ = (id) => document.getElementById(id);
  const make = (tag, props, ...children) => {
    const el = Object.assign(document.createElement(tag), props);
    el.append(...children.filter((c) => c));
    return el;
  };

  let tiles = [];
  let starting = 0;
  const waiting = [];

  function setStatus(msg, kind) {
    $('status').textContent = msg;
    $('status').className = kind || '';
  }

  const portOf = (addr, fallback) => (String(addr || '').match(/:(\d+)\s*$/) || [0, fallback])[1];
  const enabled = (v) => !/^(no|false|off|0)$/i.test(String(v || 'yes').trim());

  function next() {
    while (starting < STARTS && waiting.length) {
      const tile = waiting.shift();
      if (!tile.wanted) continue;
      starting++;
      tile.start().finally(() => { starting--; next(); });
    }
  }

  // What MediaMTX or the app says, for people.
  function reason(status, error) {
    if (status === 404 || /no (stream|one) is/i.test(error)) return 'No video from this camera right now.';
    if (/codec/i.test(error)) return NO_PICTURE;
    if (status === 401) return 'The configuration asks for a MediaMTX user to watch. Use the links below.';
    return error || 'HTTP ' + status;
  }

  class Tile {
    constructor(name, links) {
      this.name = name;
      this.wanted = false;
      this.tries = 0;
      this.video = make('video', { muted: true, autoplay: true, playsInline: true });
      this.video.setAttribute('aria-label', 'Live video of ' + name);
      this.cover = make('div', { className: 'cover' });
      this.sound = make('button', { textContent: 'Sound on', hidden: true });
      this.sound.onclick = () => {
        this.video.muted = !this.video.muted;
        this.sound.textContent = this.video.muted ? 'Sound on' : 'Sound off';
      };
      const full = make('button', { textContent: 'Full screen' });
      full.onclick = () => (this.video.requestFullscreen ? this.video.requestFullscreen() : this.video.webkitEnterFullscreen());
      this.stage = make('div', { className: 'stage' }, this.video, this.cover);
      this.el = make('section', { className: 'card tile' }, this.stage,
        make('div', { className: 'about' }, make('h2', { textContent: name }), this.sound, full),
        make('div', { className: 'links' }, ...links));
      // A size, not "playing": that also comes for video that cannot be decoded.
      this.video.onresize = () => {
        if (!this.video.videoWidth) return;
        this.tries = 0;
        clearTimeout(this.watch);
        this.say('');
      };
      this.say('');
    }

    say(msg) {
      this.cover.textContent = msg;
      this.cover.hidden = !msg;
    }

    want(yes) {
      clearTimeout(this.leave);
      if (yes && !this.wanted) {
        this.wanted = true;
        this.queue();
      } else if (!yes && this.wanted) {
        this.leave = setTimeout(() => { this.wanted = false; this.stop(); this.say(''); }, LEAVE_MS);
      }
    }

    queue() {
      clearTimeout(this.again);
      if (this.tries === 0) this.say('Connecting...');
      if (!waiting.includes(this)) waiting.push(this);
      next();
    }

    async start() {
      this.stop();
      const pc = this.pc = new RTCPeerConnection();
      const stream = new MediaStream();
      pc.addTransceiver('video', { direction: 'recvonly' });
      pc.addTransceiver('audio', { direction: 'recvonly' });
      pc.ontrack = (e) => {
        stream.addTrack(e.track);
        // There is always a sound track; this comes when there is sound on it.
        if (e.track.kind === 'audio') e.track.onunmute = () => { this.sound.hidden = this.pc !== pc; };
      };
      pc.onconnectionstatechange = () => {
        if (this.pc !== pc) return;
        if (pc.connectionState === 'failed') this.fail(this.video.videoWidth ? 'The connection was lost.' : NO_WAY);
        else if (pc.connectionState === 'closed') this.fail('The connection was lost.');
      };
      try {
        await pc.setLocalDescription(await pc.createOffer());
        const res = await fetch(API + '?action=whep&path=' + encodeURIComponent(this.name), {
          method: 'POST', headers: { 'Content-Type': 'application/sdp', 'X-App-Page': '1' }, body: pc.localDescription.sdp
        });
        const answer = await res.text();
        if (this.pc !== pc) return;
        if (!res.ok) {
          let error = '';
          try { error = JSON.parse(answer).error; } catch (e) { /* not JSON */ }
          if (error === 'busy') this.retry(1000);
          else this.fail(reason(res.status, error));
          return;
        }
        if (/^m=video 0 /m.test(answer)) { // refused: no codec that both know
          this.fail(NO_PICTURE);
          return;
        }
        await pc.setRemoteDescription({ type: 'answer', sdp: answer });
        this.video.srcObject = stream;
        this.watch = setTimeout(() => this.fail(pc.connectionState === 'connected' ? NO_PICTURE : NO_WAY), PICTURE_MS);
      } catch (e) {
        if (this.pc === pc) this.fail('Cannot start the video: ' + e.message);
      }
    }

    fail(msg) {
      this.stop();
      this.say(msg);
      this.retry(RETRY_MS[Math.min(this.tries++, RETRY_MS.length - 1)]);
    }

    retry(ms) {
      clearTimeout(this.again);
      this.again = setTimeout(() => { if (this.wanted) this.queue(); }, ms);
    }

    stop() {
      clearTimeout(this.watch);
      clearTimeout(this.again);
      const pc = this.pc;
      this.pc = null;
      if (pc) pc.close();
      this.video.srcObject = null;
      this.sound.hidden = true;
    }
  }

  const NO_WAY = 'No connection for the video. The browser must be able to reach UDP port 8189 of this device.';

  const NO_PICTURE = 'This browser cannot show the video of this camera. H.264 plays in every browser, H.265 only in some.';

  const inSight = new Set();
  const watcher = new IntersectionObserver((entries) => {
    for (const e of entries) inSight[e.isIntersecting ? 'add' : 'delete'](e.target);
    update();
  }, { rootMargin: '100px' });
  const update = () => { for (const t of tiles) t.want(!document.hidden && inSight.has(t.el)); };
  document.addEventListener('visibilitychange', update);
  // Without this, MediaMTX goes on sending for a while after the page is closed.
  addEventListener('pagehide', () => tiles.forEach((t) => { clearTimeout(t.leave); t.wanted = false; t.stop(); }));
  addEventListener('pageshow', (e) => { if (e.persisted) update(); });

  function linksOf(name, s) {
    const host = location.hostname;
    const out = [];
    const player = (text, on, encryption, addr, port) => {
      if (enabled(on)) out.push(make('a', {
        className: 'btn', target: '_blank', rel: 'noopener', textContent: text,
        href: (enabled(encryption || 'no') ? 'https' : 'http') + '://' + host + ':' + portOf(addr, port) + '/' + name.split('/').map(encodeURIComponent).join('/') + '/'
      }));
    };
    player('HLS', s.hls, s.hlsEncryption, s.hlsAddress, '8888');
    player('WebRTC', s.webrtc, s.webrtcEncryption, s.webrtcAddress, '8889');
    if (enabled(s.rtsp)) {
      const url = 'rtsp://' + host + ':' + portOf(s.rtspAddress, '8554') + '/' + name;
      const copy = make('button', { textContent: 'Copy RTSP URL', title: url });
      copy.onclick = async () => {
        try {
          await navigator.clipboard.writeText(url);
          setStatus('RTSP URL copied', 'ok');
        } catch (e) {
          prompt('Copy this address:', url); // no clipboard on a page opened over HTTP
        }
      };
      out.push(copy);
    }
    return out;
  }

  async function load() {
    setStatus('Loading...');
    try {
      // No source URLs in the answer, so no logins either.
      const res = await fetch(API + '?action=live', { cache: 'no-store' });
      if (!res.ok) throw new Error((await res.json().catch(() => ({}))).error || 'HTTP ' + res.status);
      const cfg = await res.json();
      for (const t of tiles) { clearTimeout(t.leave); t.wanted = false; t.stop(); }
      watcher.disconnect();
      inSight.clear();
      const open = (n) => n === 'all_others' || n.startsWith('~');
      tiles = cfg.paths.filter((n) => !open(n)).map((n) => new Tile(n, linksOf(n, cfg.settings)));
      $('tiles').replaceChildren(...tiles.map((t) => t.el));
      const others = cfg.paths.filter(open);
      $('others').hidden = !others.length;
      $('others').textContent = 'Not shown, because the names of the streams depend on who publishes them: ' + others.join(', ');
      $('empty').hidden = tiles.length > 0;
      setStatus(tiles.length + (tiles.length === 1 ? ' stream' : ' streams'), 'ok');
      if (enabled(cfg.settings.webrtc) && !enabled(cfg.settings.webrtcEncryption || 'no')) tiles.forEach((t) => watcher.observe(t.el));
      else tiles.forEach((t) => t.say(enabled(cfg.settings.webrtc) ? 'No video on this page while webrtcEncryption is on. Use the links below.' : 'WebRTC is turned off in the configuration, so there is no video on this page.'));
    } catch (e) {
      setStatus('Load failed: ' + e.message, 'err');
    }
  }

  $('reload').onclick = load;
  ready.then(load);
})();
