/* ---------- App: microwave UI with live video in the window, keyboard, audio ---------- */
(() => {
  const $ = id => document.getElementById(id);
  const N = Core.TABLE_SIZE, CAPS = Core.LEVEL_CAPS, L = CAPS.length;
  const GLIDE = 0.07;                                  // legato glide time, seconds
  const state = { running: true, vol: 0.7, dist: 0.25, legato: true, oct: 1 };
  let scanning = false, modelName = 'NO VIDEO', modelInfo = 'OPEN SETUP';
  let cur = null, tgt = null, capsNow = CAPS.slice(), needSend = false, tau = 0.06;   // the wavetable being played, and the one it glides to

  /* ----- LCD ----- */
  const lcd = $('lcdWave').getContext('2d');
  function setLcd(name, info) { $('lcdName').textContent = name; $('lcdInfo').textContent = info; }
  function drawLcd() {
    const W = 160, H = 40;
    lcd.clearRect(0, 0, W, H); lcd.fillStyle = '#ffb347';
    if (!cur) { lcd.fillRect(0, H / 2, W, 1); return; }
    let prevY = null;
    for (let x = 0; x < W; x++) {
      const v = cur[(x * N / W) | 0] / 0.95;
      const y = Math.round(H / 2 - v * (H / 2 - 2)), y0 = prevY === null ? y : prevY;
      lcd.fillRect(x, Math.min(y, y0), 1, Math.abs(y - y0) + 1);
      prevY = y;
    }
  }

@@ENGINE@@

  /* ----- controls ----- */
  const morphMs = v => 5 * Math.pow(100, v);          // slider 0..1 -> 5..500 ms
  function updateMorph() {
    const ms = morphMs(+$('fMorph').value); tau = ms / 1000;
    $('oMorph').textContent = Math.round(ms) + 'MS';
  }
  function updateVol() { state.vol = +$('fVol').value; $('oVol').textContent = Math.round(state.vol * 100) + '%'; engine.send({ vol: state.vol }); }
  function updateDist() { state.dist = +$('fDist').value; $('oDist').textContent = Math.round(state.dist * 100) + '%'; engine.send({ dist: state.dist }); }
  $('fMorph').addEventListener('input', updateMorph);
  $('fVol').addEventListener('input', updateVol);
  $('fDist').addEventListener('input', updateDist);

  $('btnGo').addEventListener('click', () => {
    state.running = !state.running;
    $('btnGo').textContent = state.running ? 'HOLD' : 'SCAN';
    $('btnGo').classList.toggle('on', state.running);
    $('micro').classList.toggle('running', state.running);
    modelInfo = state.running ? modelInfo : 'WAVETABLE HELD'; refreshInfo();
  });
  $('btnGo').classList.add('on'); $('micro').classList.add('running');
  $('btnLegato').addEventListener('click', () => {
    state.legato = !state.legato;
    $('btnLegato').setAttribute('aria-pressed', String(state.legato));
  });

@@KEYBOARD@@

  /* ----- detection settings ----- */
  const outs = { rThresh: v => v, rWin: v => v + ' PX', rMin: v => v + ' PX', rHarm: v => v };
  const outId = { rThresh: 'oThresh', rWin: 'oWin', rMin: 'oMin', rHarm: 'oHarm' };
  for (const id in outs) { const el = $(id); const upd = () => { $(outId[id]).textContent = outs[id](el.value); }; el.addEventListener('input', upd); upd(); }
  const opts = () => ({
    dir: $('selDir').value, channel: $('selChan').value, thresh: +$('rThresh').value, win: +$('rWin').value,
    minPts: +$('rMin').value, seam: $('selSeam').value, level: $('selLevel').value, maxHarm: +$('rHarm').value,
  });

  /* settings are remembered between visits */
  const KEEP = ['selDir', 'selChan', 'rThresh', 'rWin', 'rMin', 'rHarm', 'selSeam', 'selLevel', 'urlIn', 'fVol', 'fDist', 'fMorph'];
  const store = { get() { try { return JSON.parse(localStorage.getItem('micro-wavetable-rig') || '{}'); } catch (e) { return {}; } },
                  set(o) { try { localStorage.setItem('micro-wavetable-rig', JSON.stringify(o)); } catch (e) { /* storage can be unavailable */ } } };
  (() => { const s = store.get(); KEEP.forEach(id => { if (id in s && $(id)) $(id).value = s[id]; }); })();
  KEEP.forEach(id => $(id).addEventListener('input', () => { const s = {}; KEEP.forEach(k => { s[k] = $(k).value; }); store.set(s); }));
  KEEP.forEach(id => $(id).addEventListener('change', () => { const s = {}; KEEP.forEach(k => { s[k] = $(k).value; }); store.set(s); }));
  for (const id in outs) $(outId[id]).textContent = outs[id]($(id).value);
  updateMorph(); updateVol(); updateDist();

  /* ----- video sources: webcam, MJPEG stream address, or a video file ----- */
  const video = document.createElement('video');
  video.muted = true; video.playsInline = true; video.loop = true;
  const img = new Image(); img.decoding = 'async'; img.crossOrigin = 'anonymous';
  let active = null, kind = 'cam', stream = null, fileUrl = null, lastFile = null, srcToken = 0, watch = 0;
  const KIND_NAME = { cam: 'CAM', url: 'URL', file: 'FILE' };
  const cap = s => (s || '').toUpperCase().replace(/[^A-Z0-9 ._:-]/g, '').slice(0, 18);

  function setMsg(text) { $('srcMsg').textContent = text || ''; }
  function setKind(k) {
    kind = k;
    ['cam', 'url', 'file'].forEach(x => {
      const X = x[0].toUpperCase() + x.slice(1);
      $('src' + X).hidden = x !== k; $('k' + X).setAttribute('aria-pressed', String(x === k));
    });
    $('btnUp').textContent = 'SRC: ' + KIND_NAME[k];
  }
  function stopSource() {
    srcToken++; clearInterval(watch);
    if (stream) { stream.getTracks().forEach(t => t.stop()); stream = null; }
    video.pause(); video.srcObject = null; video.removeAttribute('src'); video.load();
    if (fileUrl) { URL.revokeObjectURL(fileUrl); fileUrl = null; }
    img.onload = img.onerror = null; img.removeAttribute('src');
    active = null; $('btnPause').hidden = true; setMsg('');
  }
  const sourceReady = () => active === img ? img.naturalWidth > 0 : active === video && video.readyState >= 2 && video.videoWidth > 0;
  function named(label) { modelName = label || 'VIDEO'; modelInfo = 'WAITING FOR A LINE'; refreshInfo(); }

  async function listCameras(current) {
    try {
      const devs = (await navigator.mediaDevices.enumerateDevices()).filter(d => d.kind === 'videoinput');
      const sel = $('camSel'); sel.innerHTML = '';
      devs.forEach((d, i) => {
        const o = document.createElement('option');
        o.value = d.deviceId; o.textContent = (d.label || 'Camera ' + (i + 1)).toUpperCase();
        if (d.deviceId === current) o.selected = true; sel.appendChild(o);
      });
      sel.hidden = devs.length < 2;
    } catch (e) { /* the device list is optional */ }
  }
  async function startCamera(deviceId) {
    stopSource(); setKind('cam');
    try {
      stream = await navigator.mediaDevices.getUserMedia({
        video: deviceId ? { deviceId: { exact: deviceId } } : { width: { ideal: 640 }, height: { ideal: 480 }, frameRate: { ideal: 30 } },
        audio: false,
      });
    } catch (e) {
      setMsg(e && e.name === 'NotFoundError' ? 'NO CAMERA FOUND. PLUG ONE IN, OR USE A STREAM OR A VIDEO FILE.'
        : 'THE CAMERA IS UNAVAILABLE HERE. ALLOW CAMERA ACCESS, OR USE A STREAM OR A VIDEO FILE.');
      return;
    }
    video.srcObject = stream; active = video;
    try { await video.play(); } catch (e) { /* autoplay can wait for the next frame */ }
    $('btnCam').textContent = 'RESTART CAMERA';
    const track = stream.getVideoTracks()[0];
    named(cap(track && track.label) || 'WEBCAM');
    listCameras(track && track.getSettings().deviceId);
  }
  async function startFile(f) {
    if (!f) return;
    stopSource(); setKind('file'); lastFile = f;
    fileUrl = URL.createObjectURL(f); video.src = fileUrl; active = video;
    $('fileName').textContent = cap(f.name) || 'VIDEO';
    try { await video.play(); } catch (err) {
      active = null;
      setMsg(video.error && video.error.code === 4
        ? 'THIS BROWSER CANNOT DECODE THAT VIDEO, USUALLY BECAUSE OF ITS CODEC. RE-ENCODE IT AS H.264 MP4: ffmpeg -i in.mp4 -c:v libx264 -pix_fmt yuv420p out.mp4'
        : 'THIS BROWSER COULD NOT PLAY THAT VIDEO FILE.');
      return;
    }
    $('btnPause').hidden = false; $('btnPause').textContent = 'PAUSE';
    named(cap(f.name.replace(/\.[^.]+$/, '')) || 'VIDEO');
  }
  /* A stream is read straight from the camera server. The browser only lets a page read the pixels of a picture
     from another address if that server sends "Access-Control-Allow-Origin", so when loading fails we find out which
     problem it is: try the same address as a plain picture, which needs no permission to be shown. */
  function diagnose(url, token) {
    const probe = new Image(); let done = false;
    const end = text => { if (done || token !== srcToken) return; done = true; probe.onload = probe.onerror = null; probe.removeAttribute('src'); stopSource(); setKind('url'); setMsg(text); };
    probe.onload = () => end('THE STREAM IS REACHABLE, BUT ITS SERVER DOES NOT ALLOW THIS PAGE TO READ THE PICTURE. ADD THE HEADER Access-Control-Allow-Origin: * TO THE STREAM SERVER\'S RESPONSES (SEE rig/canon-relay.py).');
    probe.onerror = () => end('CANNOT REACH THE STREAM. CHECK THE ADDRESS, THAT THE CAMERA SERVER IS RUNNING, AND THAT IT IS REACHABLE FROM THIS COMPUTER.');
    setTimeout(() => end('NO ANSWER FROM THE STREAM. CHECK THE ADDRESS AND THAT THE CAMERA SERVER IS RUNNING.'), 5000);
    probe.src = url;
  }
  function startUrl(url) {
    url = (url || '').trim();
    if (!url) { setMsg('TYPE THE STREAM ADDRESS FIRST.'); return; }
    if (!/^https?:\/\//i.test(url)) url = 'http://' + url;
    stopSource(); setKind('url');
    $('urlIn').value = url;
    const token = srcToken; let host = url; try { host = new URL(url).host; } catch (e) { /* keep the raw text */ }
    setMsg('CONNECTING...');
    let everLoaded = false;
    const fail = () => {
      if (token !== srcToken) return;
      if (everLoaded) { setMsg('STREAM LOST. RECONNECTING...'); setTimeout(() => { if (token === srcToken) startUrl(url); }, 1500); return; }
      clearInterval(watch); setMsg('CONNECTING...'); diagnose(url, token);
    };
    const isVideo = /\.(mp4|webm|ogv|m4v|mov)(\?|#|$)/i.test(url);
    if (isVideo) { video.crossOrigin = 'anonymous'; video.src = url; active = video; video.play().catch(fail); }
    else { active = img; img.onerror = fail; img.src = url; }
    let waited = 0;
    watch = setInterval(() => {
      if (token !== srcToken) { clearInterval(watch); return; }
      if (sourceReady()) { everLoaded = true; clearInterval(watch); setMsg(''); named(cap(host)); $('btnPause').hidden = !isVideo; return; }
      waited += 250; if (waited > 8000) { clearInterval(watch); fail(); }
    }, 250);
  }
  function startKind(k) {
    if (k === 'cam') startCamera();
    else if (k === 'url') { setKind('url'); if ($('urlIn').value.trim()) startUrl($('urlIn').value); else pan(true); }
    else { setKind('file'); if (lastFile) startFile(lastFile); else $('videoFile').click(); }
  }

  ['cam', 'url', 'file'].forEach(k => $('k' + k[0].toUpperCase() + k.slice(1)).addEventListener('click', () => setKind(k)));
  $('btnCam').addEventListener('click', () => startCamera());
  $('camSel').addEventListener('change', e => startCamera(e.target.value));
  $('btnUrl').addEventListener('click', () => startUrl($('urlIn').value));
  $('urlIn').addEventListener('keydown', e => { if (e.key === 'Enter') startUrl($('urlIn').value); });
  $('btnFile').addEventListener('click', () => $('videoFile').click());
  $('videoFile').addEventListener('change', e => { startFile(e.target.files && e.target.files[0]); e.target.value = ''; });
  $('btnPause').addEventListener('click', () => {
    if (video.paused) { video.play(); $('btnPause').textContent = 'PAUSE'; } else { video.pause(); $('btnPause').textContent = 'PLAY'; }
  });
  $('btnUp').addEventListener('click', () => startKind(kind === 'cam' ? 'url' : kind === 'url' ? 'file' : 'cam'));
  const win = $('win');
  ['dragenter', 'dragover'].forEach(t => document.addEventListener(t, e => { e.preventDefault(); win.classList.add('drag'); }));
  ['dragleave', 'drop'].forEach(t => document.addEventListener(t, e => {
    if (t === 'dragleave' && e.relatedTarget) return;
    e.preventDefault(); win.classList.remove('drag');
    if (t === 'drop') startFile(e.dataTransfer && e.dataTransfer.files && e.dataTransfer.files[0]);
  }));

  /* ----- the door and the pan between the microwave and the scanner setup ----- */
  const cam = $('cam'), room = $('room'), pantry = $('pantry');
  function pan(toSetup) {
    cam.classList.toggle('open', toSetup);
    room.inert = toSetup; pantry.inert = !toSetup;
    $(toSetup ? 'noteBack' : 'noteOpen').focus({ preventScroll: true });
  }
  $('noteOpen').addEventListener('click', () => pan(true));
  $('cupDoor').addEventListener('click', () => pan(true));      // the whole door is a big button for the note
  $('noteBack').addEventListener('click', () => pan(false));
  $('btnOpen').addEventListener('click', () => pan(true));
  $('winIdle').addEventListener('click', () => pan(true));
  window.addEventListener('keydown', e => { if (e.key === 'Escape' && cam.classList.contains('open')) pan(false); });
  cam.addEventListener('scroll', () => { cam.scrollLeft = 0; });     // focus must never drag the camera sideways
@@FITDOOR@@

  /* ----- the scan area: only this part of the picture is searched for the line ----- */
  const MINC = 0.05, clamp = (v, a, b) => Math.min(b, Math.max(a, v));
  let crop = { x: 0, y: 0, w: 1, h: 1 };
  try { const c = JSON.parse(localStorage.getItem('micro-wavetable-rig-crop') || 'null'); if (c && c.w >= MINC && c.h >= MINC) crop = { x: clamp(c.x, 0, 1 - c.w), y: clamp(c.y, 0, 1 - c.h), w: c.w, h: c.h }; } catch (e) { /* no saved area */ }
  const cropFull = () => crop.x === 0 && crop.y === 0 && crop.w === 1 && crop.h === 1;
  function layoutCrop() {
    const b = $('cropBox').style;
    b.left = crop.x * 100 + '%'; b.top = crop.y * 100 + '%'; b.width = crop.w * 100 + '%'; b.height = crop.h * 100 + '%';
    $('cropInfo').textContent = cropFull() ? 'SCANNING THE WHOLE PICTURE' : `SCAN AREA ${Math.round(crop.w * 100)}% BY ${Math.round(crop.h * 100)}%`;
    $('btnCrop').disabled = cropFull();
  }
  function setCrop(c, save) {
    const w = clamp(c.w, MINC, 1), h = clamp(c.h, MINC, 1);
    crop = { x: clamp(c.x, 0, 1 - w), y: clamp(c.y, 0, 1 - h), w, h }; layoutCrop();
    if (save !== false) { try { localStorage.setItem('micro-wavetable-rig-crop', JSON.stringify(crop)); } catch (e) { /* storage can be unavailable */ } }
  }
  let drag = null;
  const pvEl = document.querySelector('.pv');
  const fracOf = (e, r) => ({ x: clamp((e.clientX - r.left) / r.width, 0, 1), y: clamp((e.clientY - r.top) / r.height, 0, 1) });
  pvEl.addEventListener('pointerdown', e => {
    if (e.pointerType === 'mouse' && e.button !== 0) return;
    const r = pvEl.getBoundingClientRect(), onBox = e.target.closest && e.target.closest('#cropBox');
    drag = { id: e.pointerId, r, from: crop, h: onBox ? (e.target.dataset.h || 'move') : 'new', at: fracOf(e, r) };
    pvEl.setPointerCapture(e.pointerId); e.preventDefault();
    if (onBox) $('cropBox').focus({ preventScroll: true });
  });
  pvEl.addEventListener('pointermove', e => {
    if (!drag || e.pointerId !== drag.id) return;
    const p = fracOf(e, drag.r), dx = p.x - drag.at.x, dy = p.y - drag.at.y;
    let { x, y, w, h } = drag.from;
    if (drag.h === 'new') { x = Math.min(p.x, drag.at.x); y = Math.min(p.y, drag.at.y); w = Math.abs(p.x - drag.at.x); h = Math.abs(p.y - drag.at.y); }
    else if (drag.h === 'move') { x = clamp(x + dx, 0, 1 - w); y = clamp(y + dy, 0, 1 - h); }
    else {
      if (drag.h.includes('w')) { const nx = clamp(x + dx, 0, x + w - MINC); w = x + w - nx; x = nx; }
      if (drag.h.includes('e')) w = clamp(w + dx, MINC, 1 - x);
      if (drag.h.includes('n')) { const ny = clamp(y + dy, 0, y + h - MINC); h = y + h - ny; y = ny; }
      if (drag.h.includes('s')) h = clamp(h + dy, MINC, 1 - y);
    }
    setCrop({ x, y, w: Math.max(w, MINC), h: Math.max(h, MINC) }, false);
  });
  const endDrag = e => { if (drag && e.pointerId === drag.id) { drag = null; setCrop(crop); } };
  pvEl.addEventListener('pointerup', endDrag); pvEl.addEventListener('pointercancel', endDrag);
  $('cropBox').addEventListener('keydown', e => {
    const d = { ArrowLeft: [-1, 0], ArrowRight: [1, 0], ArrowUp: [0, -1], ArrowDown: [0, 1] }[e.key]; if (!d) return;
    e.preventDefault(); const st = 0.01;
    setCrop(e.shiftKey ? { ...crop, w: crop.w + d[0] * st, h: crop.h + d[1] * st } : { ...crop, x: crop.x + d[0] * st, y: crop.y + d[1] * st });
  });
  $('btnCrop').addEventListener('click', () => setCrop({ x: 0, y: 0, w: 1, h: 1 }));
  layoutCrop();

  /* ----- finding the line, 30 times a second ----- */
  const scan = document.createElement('canvas'), sctx = scan.getContext('2d', { willReadFrequently: true });
  const gl = $('gl'), gctx = gl.getContext('2d'), pv = $('pv'), pctx = pv.getContext('2d');
  const pw = $('pvWave').getContext('2d'), ps = $('pvSpec').getContext('2d');
  let frames = 0, misses = 0, coverage = 0, lastTab = null, lastInfo = '', fps = 0;

  function dots(g, ex, o, ox, oy) {
    g.fillStyle = '#ff8a3d';
    for (let i = 0; i < ex.along; i++) {
      if (!ex.valid[i]) continue;
      const p = ex.pos[i];
      if (o.dir === 'h') g.fillRect(ox + i - 1, oy + Math.round(p) - 1, 3, 3); else g.fillRect(ox + Math.round(p) - 1, oy + i - 1, 3, 3);
    }
  }
  function plots(tab) {
    let W = 640, H = 150;
    pw.clearRect(0, 0, W, H); pw.lineWidth = 1; pw.strokeStyle = 'rgba(255,255,255,.12)';
    [0.25, 0.5, 0.75].forEach(f => { pw.beginPath(); pw.moveTo(0, f * H); pw.lineTo(W, f * H); pw.stroke(); });
    if (tab && tab.levels) {
      const amp = H * 0.43;
      pw.strokeStyle = '#8f8670'; pw.lineWidth = 2; pw.beginPath();
      for (let i = 0; i < tab.n; i++) { const x = i / (tab.n - 1) * W, y = H / 2 - tab.raw[i] * amp; i ? pw.lineTo(x, y) : pw.moveTo(x, y); }
      pw.stroke();
      pw.strokeStyle = '#ffb347'; pw.lineWidth = 3; pw.beginPath();
      for (let j = 0; j <= N; j++) { const x = j / N * W, y = H / 2 - tab.levels[j % N] / 0.95 * amp; j ? pw.lineTo(x, y) : pw.moveTo(x, y); }
      pw.stroke();
    } else { pw.fillStyle = '#8f8670'; pw.font = '700 16px Silkscreen, monospace'; pw.textAlign = 'center'; pw.fillText('NO LINE', W / 2, H / 2 + 6); }
    W = 640; H = 70; ps.clearRect(0, 0, W, H);
    if (tab && tab.spec) {
      const bw = W / 64;
      for (let k = 0; k < 64; k++) {
        const db = 20 * Math.log10(Math.max(tab.spec[k], 1e-6)), h = Math.max(0, Math.min(1, (db + 60) / 60)) * (H - 4);
        ps.fillStyle = k + 1 <= tab.harmonics ? '#ffb347' : '#5b5444'; ps.fillRect(k * bw + 1, H - h, bw - 2, h);
      }
    }
  }
  function shade(g, w, h, r, edge) {                 // dim everything outside the scan area
    if (cropFull()) return;
    g.fillStyle = 'rgba(0,0,0,.6)';
    g.fillRect(0, 0, w, r.y); g.fillRect(0, r.y + r.h, w, h - r.y - r.h);
    g.fillRect(0, r.y, r.x, r.h); g.fillRect(r.x + r.w, r.y, w - r.x - r.w, r.h);
    if (edge) { g.strokeStyle = '#ffb347'; g.lineWidth = 1; g.strokeRect(r.x + .5, r.y + .5, r.w - 1, r.h - 1); }
  }
  function tainted() {
    stopSource();
    setMsg('THE BROWSER WILL NOT LET THIS PAGE READ THAT VIDEO. THE SERVER MUST SEND Access-Control-Allow-Origin: *.');
  }
  function analyze() {
    if (!sourceReady()) return;
    const vw = active === img ? img.naturalWidth : video.videoWidth, vh = active === img ? img.naturalHeight : video.videoHeight;
    const w = Math.min(640, vw), h = Math.max(2, Math.round(w * vh / vw));
    if (scan.width !== w || scan.height !== h) { scan.width = w; scan.height = h; gl.width = pv.width = w; gl.height = pv.height = h; pvEl.style.aspectRatio = w + ' / ' + h; }
    const r = { x: Math.min(w - 8, Math.round(crop.x * w)), y: Math.min(h - 8, Math.round(crop.y * h)), w: 0, h: 0 };
    r.w = clamp(Math.round(crop.w * w), 8, w - r.x); r.h = clamp(Math.round(crop.h * h), 8, h - r.y);
    sctx.drawImage(active, 0, 0, w, h);
    const open = cam.classList.contains('open');
    gctx.drawImage(scan, 0, 0); if (open) pctx.drawImage(scan, 0, 0);
    if (!state.running) { shade(gctx, w, h, r, true); if (open) shade(pctx, w, h, r, false); return; }
    let data;
    try { data = sctx.getImageData(r.x, r.y, r.w, r.h); } catch (e) { tainted(); return; }
    const o = opts(), ex = extractLine(data.data, r.w, r.h, o);
    capsNow = CAPS.map(c => Math.min(c, o.maxHarm));
    const tab = buildLive(ex, o, capsNow);
    dots(gctx, ex, o, r.x, r.y); if (open) dots(pctx, ex, o, r.x, r.y);
    shade(gctx, w, h, r, true); if (open) shade(pctx, w, h, r, false);
    frames++; coverage = tab.coverage; lastTab = tab;
    if (tab.levels) { tgt = tab.levels; misses = 0; needSend = true; } else misses++;
    if (open) plots(tab);
    const info = tab.levels ? 'LINE ' + Math.round(tab.coverage * 100) + '%' : misses > 4 ? 'NO LINE' : lastInfo || 'LOOKING';
    $('readout').textContent = tab.levels
      ? `${tab.n} PX LINE  ${Math.round(tab.coverage * 100)}% LIT  ${tab.harmonics} HARMONICS  ${fps} FPS`
      : 'NO USABLE LINE. LOWER THE BRIGHTNESS FLOOR, CHECK THE COLOR AND THE DIRECTION, OR RAISE THE CAMERA EXPOSURE.';
    if (info !== lastInfo) { lastInfo = info; modelInfo = info; refreshInfo(); }
  }

  /* ----- main loop: glide the wavetable towards the newest one, draw the LCD ----- */
  let last = performance.now(), lcdAt = 0, anAt = 0;
  function frame(now) {
    requestAnimationFrame(frame);
    const dt = Math.min(0.1, (now - last) / 1000); last = now;
    if (now - anAt >= 30) { anAt = now; analyze(); }
    if (tgt) {
      if (!cur) { cur = tgt.slice(); needSend = true; }
      else {
        const k = 1 - Math.exp(-dt / Math.max(0.002, tau)); let moved = 0;
        for (let i = 0; i < cur.length; i++) { const d = tgt[i] - cur[i]; cur[i] += d * k; moved += d < 0 ? -d : d; }
        if (moved > 1e-3) needSend = true;
      }
      if (needSend) { needSend = false; engine.sendBank(); }
    }
    if (now - lcdAt > 33) { lcdAt = now; drawLcd(); }
  }
  requestAnimationFrame(frame);
  setInterval(() => {
    fps = frames * 2; frames = 0;
    const ready = sourceReady();
    $('win').classList.toggle('idle', !ready);
    $('pvMsg').hidden = ready; $('pvMsg').textContent = $('srcMsg').textContent || 'NO VIDEO SOURCE';
    $('setupStat').textContent = !ready ? 'NO SOURCE' : state.running ? (misses > 4 ? 'NO LINE' : 'LINE ' + Math.round(coverage * 100) + '%  ' + fps + ' FPS') : 'HELD';
    if (!ready && !tgt) { modelName = 'NO VIDEO'; modelInfo = 'OPEN SETUP'; if (!held.length) setLcd(modelName, modelInfo); }
  }, 500);

  /* ----- start: a stream address in the page address (?stream=http://...) connects at once */
  setKind('cam');
  const qs = new URLSearchParams(location.search);
  if (qs.get('stream')) startUrl(qs.get('stream'));
  window.__rig = { state, held, engine, opts, get crop() { return crop; }, setCrop, startUrl, startFile, startCamera, pan, get cur() { return cur; }, get tab() { return lastTab; }, get active() { return active; }, get kind() { return kind; } };
})();
