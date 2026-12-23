#!/usr/bin/env python3
"""Builds ui/index.html (the plugin's face) from tools/microwave_web.html (the standalone web page).

The page keeps all its looks, shapes, 3D turntable and keyboard. What changes is who makes the sound: the plugin does,
so the Web Audio engine, the bank scan and the turntable physics are replaced by a small bridge to the plugin.
Every replacement must match exactly once, so a changed web page fails loudly instead of silently half-patching."""
import base64, re, sys, pathlib
root = pathlib.Path(__file__).resolve().parent.parent
src = (root / 'tools' / 'microwave_web.html').read_text()
fontdir = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else '/tmp/fonts/node_modules/@fontsource')

def rep(old, new, count=1):
    global src
    n = src.count(old)
    if n != count:
        sys.exit(f'patch failed: expected {count} match(es), found {n} for:\n{old[:160]}')
    src = src.replace(old, new)

def between(start, end, new):
    """Replace from the first occurrence of start up to (not including) the first end after it."""
    global src
    a = src.find(start)
    if a < 0: sys.exit('patch failed: start not found: ' + start[:100])
    b = src.find(end, a + len(start))
    if b < 0: sys.exit('patch failed: end not found: ' + end[:100])
    src = src[:a] + new + src[b:]

rep('<title>Microwave synth</title>', '<title>Micro-wavetable</title>')

# ---- offline fonts and three.js
def face(family, weight, f):
    b = base64.b64encode((fontdir / f).read_bytes()).decode()
    return f"@font-face{{font-family:'{family}';font-style:normal;font-weight:{weight};font-display:block;src:url(data:font/woff2;base64,{b}) format('woff2')}}"
fonts = '<style>' + ''.join([
    face('Caveat', 600, 'caveat/files/caveat-latin-600-normal.woff2'),
    face('Silkscreen', 400, 'silkscreen/files/silkscreen-latin-400-normal.woff2'),
    face('Silkscreen', 700, 'silkscreen/files/silkscreen-latin-700-normal.woff2'),
    face('VT323', 400, 'vt323/files/vt323-latin-400-normal.woff2')]) + '</style>'
between('<link rel="preconnect" href="https://fonts.googleapis.com">', '\n', '')           # first link line
rep('<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>\n', '')
rep('<link href="https://fonts.googleapis.com/css2?family=Caveat:wght@600&family=Silkscreen:wght@400;700&family=VT323&display=swap" rel="stylesheet">', fonts)
rep('https://cdnjs.cloudflare.com/ajax/libs/three.js/r128/three.min.js', 'three.min.js')

# ---- EXPORT button: three buttons across the top row of the pad
rep('.pad{display:grid;grid-template-columns:1fr 1fr;gap:1.1cqw}',
    '.pad{display:grid;grid-template-columns:repeat(6,1fr);gap:1.1cqw}.pad .mbtn:not(.wide){grid-column:span 2;padding-left:0;padding-right:0;letter-spacing:.02em;font-size:max(8px,1.1cqw)}')
rep('<button class="mbtn" id="btnUp" type="button" title="Which axis of the STL points up">UP: Z</button>',
    '<button class="mbtn" id="btnUp" type="button" title="Which axis of the STL points up">UP: Z</button>\n            <button class="mbtn" id="btnExport" type="button" title="Save the wavetable as a .wav for Serum, Vital, Surge and others">EXPORT</button>')

# ---- gear beside START, and the MIDI settings drawer under the microwave
ui = root / 'tools' / 'ui'
gear = (ui / 'gear.txt').read_text().strip()
rep('<button class="mbtn go wide" id="btnGo" type="button" title="Start or stop the turntable">STOP</button>',
    (ui / 'settings.html').read_text().replace('@@GEAR@@', gear).strip())
rep('<input type="file" id="stlFile" accept=".stl,model/stl,application/sla,application/octet-stream" hidden>\n        </div>\n      </div>\n',
    '<input type="file" id="stlFile" accept=".stl,model/stl,application/sla,application/octet-stream" hidden>\n        </div>\n      </div>\n' + (ui / 'drawer.html').read_text())
rep('<script src="three.min.js"></script>', (ui / 'settings.css').read_text() + '<script src="three.min.js"></script>')

# ---- state that no longer exists on this side
rep("let vel = 0, coasting = false, tau = 0.9, sentVel = NaN, syncAfter = 0;   // turntable speed in revolutions per second (signed), and how it eases",
    "let vel = 0, syncAfter = 0;   // turntable speed in revolutions per second (signed), as reported by the plugin")
rep("let bank = null, scanToken = 0, scanning = false;",
    "let scanning = false, shapeId = Shapes.list[0].id;\n  const lcdTab = new Float32Array(N);")

# ---- LCD: draw the table the laser is drawing right now
between('  function drawLcd() {', '  /* ----- 3D view (three.js) ----- */', '''  function drawLcd() {
    const W = 160, H = 40;
    lcd.clearRect(0, 0, W, H); lcd.fillStyle = '#ffb347';
    const lv = mesh ? Core.buildLevels({ pos: prof, valid }, { minPts: 16 }, [CAPS[0]]) : null;
    if (!lv) { lcd.fillRect(0, H / 2, W, 1); return; }
    let prevY = null;
    for (let x = 0; x < W; x++) {
      const j = (x * N / W) | 0, v = lv[j] / 0.95;
      const y = Math.round(H / 2 - v * (H / 2 - 2)), y0 = prevY === null ? y : prevY;
      lcd.fillRect(x, Math.min(y, y0), 1, Math.abs(y - y0) + 1);
      prevY = y;
    }
  }

''')

# ---- scanning is the plugin's job; the page shows the object and hands it over
between('  /* ----- scanning a model into a bank of tables, one per turntable angle ----- */', '  async function loadFile(file) {', '''  /* ----- loading models: the plugin scans them into wavetables; this page shows the object and hands it over ----- */
  function f32ToB64(f) {
    const u = new Uint8Array(f.buffer, f.byteOffset, f.byteLength); let s = '';
    for (let i = 0; i < u.length; i += 0x6000) s += String.fromCharCode.apply(null, u.subarray(i, i + 0x6000));
    return btoa(s);
  }
  function b64ToF32(b) {
    const s = atob(b), u = new Uint8Array(s.length);
    for (let i = 0; i < s.length; i++) u[i] = s.charCodeAt(i);
    return new Float32Array(u.buffer, 0, u.length >> 2);
  }
  function showMesh() {
    mesh = Core.orient(raw, up);
    if (three) three.setMesh(mesh.tri);
    const tris = mesh.F >= 1000 ? (mesh.F / 1000).toFixed(1) + 'K' : String(mesh.F);
    modelInfo = `${tris} TRI  UP ${up.toUpperCase()}`;
    $('btnUp').textContent = 'UP: ' + up.toUpperCase();
    $('lcdName').textContent = modelName;
  }
  function applyMesh() {                                   // a new object chosen here: show it, and send it to the plugin to scan
    showMesh();
    bridge.send({ t: 'mesh', b64: f32ToB64(raw), up, name: modelName, shape: shapeId });
    scanning = bridge.live;
    if (!scanning) refreshInfo();
  }
''')
rep("raw = parsed; up = 'z'; $('btnUp').textContent = 'UP: Z'; setTaken(null);", "raw = parsed; up = 'z'; shapeId = ''; $('btnUp').textContent = 'UP: Z'; setTaken(null);")
rep("      await applyMesh();\n    } catch", "      applyMesh();\n    } catch")
rep("  $('btnUp').addEventListener('click', () => {", "  $('btnExport').addEventListener('click', () => bridge.send({ t: 'export' }));\n  $('btnUp').addEventListener('click', () => {")
rep("$('btnOpen').addEventListener('click', () => $('stlFile').click());",
    "$('btnOpen').addEventListener('click', () => { if (bridge.live) bridge.send({ t: 'open' }); else $('stlFile').click(); });   // the plugin shows its own file dialog")

# ---- audio engine -> bridge
between('  /* ----- audio engine ----- */', '  /* ----- controls ----- */', '''  /* ----- the plugin: it makes all the sound; this page sends it what you do and shows what it reports ----- */
  const JB = window.__JUCE__ && window.__JUCE__.backend;
  const bridge = { live: !!JB, send(m) { if (JB) JB.emitEvent('mw', m); } };
  let nat = null, natHeld = new Set(), natTop = -1, natKey = '';     // latest report: turntable angle and speed, notes sounding

''')

# ---- controls
between("  const speedOf = s =>", "  /* ----- keyboard: layout", '''  const speedOf = s => { const v = Math.sign(s) * 5 * Math.pow(Math.abs(s), 3); return Math.abs(v) < 0.005 ? 0 : v; };   // -5 to +5 turntable revolutions per second, fine near the middle
  function updateSpeed() {
    state.speed = speedOf(+$('fSpeed').value);
    const a = Math.abs(state.speed);
    $('oSpeed').textContent = (state.speed < 0 ? '-' : '') + (a < 1 ? a.toFixed(2) : a.toFixed(1)) + '/S';
  }
  function updateVol() { state.vol = +$('fVol').value; $('oVol').textContent = Math.round(state.vol * 100) + '%'; }
  function updateDist() { state.dist = +$('fDist').value; $('oDist').textContent = Math.round(state.dist * 100) + '%'; }
  const setParam = (id, v) => bridge.send({ t: 'param', id, v });
  const touching = new Map();                              // faders being held (or just nudged): the plugin must not move them under the hand
  function bindFader(el, id, apply) {
    let down = false, timer = 0;
    const begin = () => { if (!touching.get(id)) { touching.set(id, true); bridge.send({ t: 'gesture', id, on: true }); } };
    const end = () => { if (touching.get(id)) { touching.set(id, false); bridge.send({ t: 'gesture', id, on: false }); } };
    const release = () => { down = false; end(); };
    el.addEventListener('pointerdown', () => { down = true; begin(); });
    el.addEventListener('pointerup', release); el.addEventListener('pointercancel', release); el.addEventListener('blur', release);
    el.addEventListener('input', () => {
      apply(); begin(); setParam(id, +el.value);
      if (!down) { clearTimeout(timer); timer = setTimeout(end, 350); }          // keyboard nudges have no pointer to let go of
    });
  }
  bindFader($('fSpeed'), 'speed', updateSpeed);
  bindFader($('fVol'), 'volume', updateVol);
  bindFader($('fDist'), 'distort', updateDist);
  updateSpeed(); updateVol(); updateDist();

  let holdNow = false;                                     // the turntable is parked at a MIDI position (so START means "let it spin again")
  function paintGo() {
    const on = state.running && !holdNow;
    $('btnGo').textContent = on ? 'STOP' : 'START';
    $('btnGo').classList.toggle('on', on);
    $('micro').classList.toggle('running', on);
  }
  function showRun(on) { state.running = on; paintGo(); }
  function showLegato(on) { state.legato = on; $('btnLegato').setAttribute('aria-pressed', String(on)); }
  $('btnGo').addEventListener('click', () => {
    if (holdNow) { bridge.send({ t: 'free' }); if (!state.running) { showRun(true); setParam('run', 1); } return; }   // parked by the controller: spin again
    showRun(!state.running); setParam('run', state.running ? 1 : 0);
  });
  $('btnLegato').addEventListener('click', () => { showLegato(!state.legato); setParam('legato', state.legato ? 1 : 0); });
  showRun(true);

  function applyParams(p) {                                // values the plugin reports (host automation, loaded songs, its own generic UI)
    if ('speed' in p && !touching.get('speed')) { $('fSpeed').value = p.speed; updateSpeed(); }
    if ('volume' in p && !touching.get('volume')) { $('fVol').value = p.volume; updateVol(); }
    if ('distort' in p && !touching.get('distort')) { $('fDist').value = p.distort; updateDist(); }
    if ('legato' in p) showLegato(p.legato > 0.5);
    if ('run' in p) showRun(p.run > 0.5);
    syncSettings(p);
  }

@@SETTINGS_JS@@

''')

rep('@@SETTINGS_JS@@\n', (ui / 'settings.js').read_text())

# ---- keyboard: notes go to the plugin
between("  /* Mono voice, last note wins;", "  window.addEventListener('keydown', e => {\n    if (e.ctrlKey", '''  /* Notes go to the plugin, which plays them (mono, last note wins) together with any MIDI coming from the host. */
  const held = [];                                         // notes held from this page: mouse, touch, typing keyboard
  let nid = 0; const idMap = new Map();
  const idOf = id => { if (!idMap.has(id)) idMap.set(id, (nid = nid % 900 + 1)); return idMap.get(id); };
  function noteOn(id, midi) {
    const i = held.findIndex(h => h.id === id); if (i >= 0) held.splice(i, 1);
    held.push({ id, midi });
    bridge.send({ t: 'note', on: true, id: idOf(id), midi });
    paintKeys(); refreshInfo();
  }
  function noteOff(id) {
    const i = held.findIndex(h => h.id === id); if (i < 0) return;
    held.splice(i, 1);
    bridge.send({ t: 'note', on: false, id: idOf(id), midi: 0 });
    paintKeys(); refreshInfo();
  }
  function refreshInfo() {
    if (scanning) return;
    const m = natTop >= 0 ? natTop : held.length ? held[held.length - 1].midi : -1;
    if (m >= 0) setLcd(modelName, `${noteName(m)}  ${mtof(m).toFixed(0)}HZ`);
    else setLcd(modelName, modelInfo);
  }

''')
rep("const b = base(), on = new Set(held.map(h => h.midi - b));", "const b = base(), on = new Set([...natHeld, ...held.map(h => h.midi)].map(m => m - b));")

# ---- grabbing the turntable
rep("    vel = 0; coasting = false; sentVel = NaN;\n    win.setPointerCapture", "    vel = 0;\n    win.setPointerCapture")
rep("engine.send({ run: false, phase: state.phase });        // hold the sound where the turntable is while it is held",
    "bridge.send({ t: 'grab', v: state.phase });             // hold the sound where the turntable is while it is held")
rep("    coasting = true; tau = 0.9; sentVel = NaN; syncAfter = performance.now() + 400;\n    grab = null; win.classList.remove('grabbing');\n    engine.send({ phase: state.phase }); refreshInfo();",
    "    syncAfter = performance.now() + 150;\n    grab = null; win.classList.remove('grabbing');\n    bridge.send({ t: 'phase', v: state.phase }); bridge.send({ t: 'release', vel }); refreshInfo();   // the plugin carries a flick on, and eases it back to the set speed")
rep("syncAfter = performance.now() + 400;\n    engine.send({ phase: state.phase }); showAngle();", "syncAfter = performance.now() + 150;\n    bridge.send({ t: 'phase', v: state.phase }); showAngle();")

# ---- lighter work while the turntable is held (reading layout on every mouse move, and rewriting the live-region text every frame, are slow in embedded web views)
rep("grab = { x: e.clientX, phase: state.phase, id: e.pointerId, hist: [] };", "grab = { x: e.clientX, phase: state.phase, id: e.pointerId, hist: [], w: win.getBoundingClientRect().width * 1.25 };")
rep("const tot = (e.clientX - grab.x) / (win.getBoundingClientRect().width * 1.25), t = performance.now();", "const tot = (e.clientX - grab.x) / grab.w, t = performance.now();")
rep("""    const deg = Math.round(state.phase * 360) % 360;
    win.setAttribute('aria-valuenow', String(deg));
    setLcd(modelName, 'TURNTABLE ' + deg + ' DEG');""", """    const deg = Math.round(state.phase * 360) % 360;
    if (deg === lastDeg) return;
    lastDeg = deg; setLcd(modelName, 'TURNTABLE ' + deg + ' DEG');""")
rep("  function showAngle() {", "  let lastDeg = -1;\n  function showAngle() {")
rep("    grab = null; win.classList.remove('grabbing');", "    win.setAttribute('aria-valuenow', String(Math.round(state.phase * 360) % 360)); lastDeg = -1;\n    grab = null; win.classList.remove('grabbing');")

# ---- picking a shape from the cupboard
rep("raw = Float32Array.from(o.make()); up = 'z'; $('btnUp').textContent = 'UP: Z';\n      modelName = o.name; setTaken(o.id); applyMesh();",
    "raw = Float32Array.from(o.make()); up = 'z'; $('btnUp').textContent = 'UP: Z';\n      modelName = o.name; shapeId = o.id; setTaken(o.id); applyMesh();")

# ---- main loop
rep("""      state.phase = wrap1(state.phase + err * (1 - Math.exp(-dt / 0.035)));
      engine.send({ phase: state.phase }); showAngle();
    }
    if (!grab) {""", """      if (Math.abs(err) > 1e-5) {                                  // nothing to say once the turntable has caught up with the hand
        state.phase = wrap1(state.phase + err * (1 - Math.exp(-dt / 0.035)));
        bridge.send({ t: 'phase', v: state.phase }); showAngle();
      }
    }
    if (!grab) {""")
between("      const target = state.running ? state.speed : 0;", "    if (mesh) {\n      const phi", '''      if (nat && now > syncAfter) {                                // the plugin is the clock: follow where its turntable really is
        vel = nat.vel;
        const est = nat.spin + nat.vel * (now - nat.at) / 1000;
        let err = est - state.phase; err -= Math.round(err);
        state.phase = wrap1(state.phase + err * Math.min(1, dt * 12));
      }
    }
''')
rep("  raw = Float32Array.from(Shapes.list[0].make()); setTaken(Shapes.list[0].id); applyMesh();",
    "  raw = Float32Array.from(Shapes.list[0].make()); setTaken(Shapes.list[0].id); showMesh();")

# ---- messages from the plugin, and the debug hook
between("  window.__microwave = {", "})();\n</script>\n</body>", '''  if (JB) {
    JB.addEventListener('mw', m => {
      if (m.t === 'pos') {
        nat = { spin: m.spin, vel: m.vel, at: performance.now() };
        natTop = m.top; natHeld = new Set(m.held);
        const key = m.held.join(',') + '|' + m.top;
        if (key !== natKey) { natKey = key; paintKeys(); if (!scanning) refreshInfo(); }
        if (m.scan >= 0) { scanning = true; $('lcdInfo').textContent = 'SCANNING ' + Math.round(100 * m.scan) + '%'; }
        else if (scanning) { scanning = false; if (m.res === 2) setLcd('NO LINE', 'LASER HIT NOTHING'); else refreshInfo(); }
        if (m.params) applyParams(m.params);
        syncPos(m.pp, m.hold);
      } else if (m.t === 'hello') {                       // the window has just opened (or the host loaded a song): show what the plugin holds
        applyParams(m.params); syncPos(m.pp, m.hold);
        raw = b64ToF32(m.mesh.b64); up = m.mesh.up; modelName = m.mesh.name; shapeId = m.mesh.shape;
        setTaken(slots.has(shapeId) ? shapeId : null); showMesh();
        state.phase = wrap1(m.spin); syncAfter = 0;
        scanning = false; refreshInfo();
      } else if (m.t === 'error') { scanning = false; setLcd('ERROR', String(m.msg).toUpperCase()); setTimeout(() => { if (!scanning) refreshInfo(); }, 3000); }
      else if (m.t === 'exported') { setLcd('SAVED', String(m.file).toUpperCase().slice(0, 22)); setTimeout(() => { if (!scanning) refreshInfo(); }, 3000); }
    });
    bridge.send({ t: 'ready' });
  } else setLcd(modelName, 'OPEN IN THE PLUGIN');
  window.__microwave = { state, held, bridge, pan, pickShape, slots, frame, get vel() { return vel; }, get mesh() { return mesh; }, get nat() { return nat; } };   // handy for debugging in the console
''')

# nothing from the old engine may remain
for bad in ['engine.', 'coasting', 'sentVel', 'AudioContext', 'scanToken', 'bank']:
    if re.search(r'(?<![A-Za-z_])' + re.escape(bad), src.split('<script id="app">')[1]):
        sys.exit('leftover reference: ' + bad)
(root / 'ui' / 'index.html').write_text(src)
print('ui/index.html', len(src) // 1024, 'KB')
