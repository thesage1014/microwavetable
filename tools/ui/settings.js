  /* ----- MIDI settings drawer: toggles and knobs, all plugin parameters (so the host can automate and save them) ----- */
  const KNOBS = [
    { id: 'position',  lab: 'POSITION', min: 0,   max: 1,   step: 0.005, def: 0, fmt: v => Math.round(v * 100) + '%', tip: 'Where the turntable sits. Moves with the MIDI controller; drag to set it by hand or automate it.' },
    { id: 'posCC',     lab: 'CC',       min: 0,   max: 127, step: 1,     def: 1, fmt: v => 'CC ' + Math.round(v), tip: 'Which MIDI controller number moves the turntable (1 is the mod wheel)' },
    { id: 'posCh',     lab: 'CHANNEL',  min: 0,   max: 16,  step: 1,     def: 0, fmt: v => v < 0.5 ? 'OMNI' : 'CH ' + Math.round(v), tip: 'Only listen on this MIDI channel (OMNI hears all)' },
    { id: 'posSpan',   lab: 'SPAN',     min: 0.25, max: 4,  step: 0.05,  def: 1, fmt: v => v.toFixed(2) + ' REV', tip: 'How many turntable revolutions the whole travel covers' },
    { id: 'posOffset', lab: 'OFFSET',   min: 0,   max: 360, step: 1,     def: 0, fmt: v => Math.round(v) + ' DEG', tip: 'Where the travel starts' },
    { id: 'posSmooth', lab: 'SMOOTH',   min: 0,   max: 500, step: 1,     def: 30, fmt: v => v < 0.5 ? 'OFF' : Math.round(v) + ' MS', tip: 'How slowly the turntable follows the controller' },
    { id: 'posResume', lab: 'RESUME',   min: 0,   max: 10,  step: 0.1,   def: 0, fmt: v => v < 0.05 ? 'NEVER' : v.toFixed(1) + ' S', tip: 'Spin again this long after the controller stops (NEVER: stay put until START)' },
  ];
  const TOGGLES = [
    { id: 'midiPos',   lab: 'MIDI CONTROL', def: 1, tip: 'The MIDI controller moves the turntable' },
    { id: 'posHold',   lab: 'HOLD',         def: 1, tip: 'The turntable stops spinning and sits at the controller position. Off: it jumps there and keeps turning.' },
    { id: 'posInvert', lab: 'INVERT',       def: 0, tip: 'Turn the other way' },
    { id: 'restart',   lab: 'RESTART ON NOTE', def: 0, tip: 'Each new note starts the turntable from the start' },
  ];
  const knobEls = {}, togEls = {};
  const clampTo = (k, v) => { v = Math.min(k.max, Math.max(k.min, v)); return k.step >= 1 ? Math.round(v) : Math.round(v / k.step) * k.step; };
  function knobShow(id, v) {                                   // draw a value without sending it anywhere
    const k = knobEls[id]; if (!k) return;
    k.v = v;
    const t = (v - k.spec.min) / (k.spec.max - k.spec.min);
    k.el.style.setProperty('--a', (-135 + 270 * Math.min(1, Math.max(0, t))) + 'deg');
    const txt = k.spec.fmt(v);
    if (k.out.textContent !== txt) k.out.textContent = txt;
    k.el.setAttribute('aria-valuenow', String(v)); k.el.setAttribute('aria-valuetext', txt);
  }
  function makeKnob(spec) {
    const el = document.createElement('div');
    el.className = 'knob' + (spec.id === 'position' ? ' pos' : '');
    el.tabIndex = 0; el.setAttribute('role', 'slider'); el.setAttribute('aria-label', spec.lab); el.title = spec.tip;
    el.setAttribute('aria-valuemin', String(spec.min)); el.setAttribute('aria-valuemax', String(spec.max));
    el.innerHTML = '<span class="kl">' + spec.lab + '</span><div class="kd"><i></i></div><output></output>';
    const k = { spec, el, out: el.querySelector('output'), v: spec.def };
    knobEls[spec.id] = k;
    let drag = null, timer = 0;
    const begin = () => { if (!touching.get(spec.id)) { touching.set(spec.id, true); bridge.send({ t: 'gesture', id: spec.id, on: true }); } };
    const end = () => { if (touching.get(spec.id)) { touching.set(spec.id, false); bridge.send({ t: 'gesture', id: spec.id, on: false }); } };
    const set = v => { v = clampTo(spec, v); if (v === k.v) return; knobShow(spec.id, v); begin(); setParam(spec.id, v); };
    const nudge = v => { set(v); clearTimeout(timer); timer = setTimeout(end, 350); };   // wheel and keys have no pointer to let go of
    el.addEventListener('pointerdown', e => {
      if (e.button) return;
      drag = { y: e.clientY, v: k.v, id: e.pointerId }; el.setPointerCapture(e.pointerId); begin(); e.preventDefault();
    });
    el.addEventListener('pointermove', e => {
      if (!drag || e.pointerId !== drag.id) return;
      const fine = e.shiftKey ? 0.15 : 1;
      set(drag.v + (drag.y - e.clientY) / 160 * (spec.max - spec.min) * fine);
    });
    const up = e => { if (drag && e.pointerId === drag.id) { drag = null; end(); } };
    el.addEventListener('pointerup', up); el.addEventListener('pointercancel', up); el.addEventListener('lostpointercapture', up);
    el.addEventListener('dblclick', () => { set(spec.def); end(); });
    el.addEventListener('wheel', e => { e.preventDefault(); nudge(k.v + (e.deltaY < 0 ? 1 : -1) * Math.max(spec.step, (spec.max - spec.min) / (e.shiftKey ? 400 : 50))); }, { passive: false });
    el.addEventListener('keydown', e => {
      const big = (spec.max - spec.min) / 10;
      const d = { ArrowUp: spec.step, ArrowRight: spec.step, ArrowDown: -spec.step, ArrowLeft: -spec.step, PageUp: big, PageDown: -big }[e.key];
      if (d !== undefined) { e.preventDefault(); e.stopPropagation(); nudge(k.v + d); }
      else if (e.key === 'Home') { e.preventDefault(); e.stopPropagation(); nudge(spec.min); }
      else if (e.key === 'End') { e.preventDefault(); e.stopPropagation(); nudge(spec.max); }
    });
    el.addEventListener('blur', end);
    knobShow(spec.id, spec.def);
    return el;
  }
  function togShow(id, on) { const b = togEls[id]; if (b) b.setAttribute('aria-pressed', String(on)); }
  function makeToggle(spec) {
    const b = document.createElement('button');
    b.type = 'button'; b.className = 'dtog'; b.textContent = spec.lab; b.title = spec.tip; togEls[spec.id] = b;
    b.addEventListener('click', () => { const on = b.getAttribute('aria-pressed') !== 'true'; togShow(spec.id, on); setParam(spec.id, on ? 1 : 0); });
    togShow(spec.id, !!spec.def);
    return b;
  }
  TOGGLES.forEach(t => $('togs').appendChild(makeToggle(t)));
  KNOBS.forEach(k => $('knobs').appendChild(makeKnob(k)));
  function syncSettings(p) {                                   // values the plugin reports
    for (const k of KNOBS) if (k.id in p && k.id !== 'position' && !touching.get(k.id)) knobShow(k.id, p[k.id]);
    if ('position' in p && !touching.get('position')) knobShow('position', p.position);
    for (const t of TOGGLES) if (t.id in p) togShow(t.id, p[t.id] > 0.5);
  }

  let lastPosTxt = '';
  function syncPos(pp, hold) {                                 // where the turntable is being held by the controller
    if (typeof pp === 'number' && !touching.get('position')) knobShow('position', pp);
    if (!!hold !== holdNow) { holdNow = !!hold; paintGo(); lastPosTxt = ''; if (!holdNow && !scanning) refreshInfo(); }
    if (holdNow && typeof pp === 'number') {
      const txt = 'POSITION ' + Math.round(pp * 100) + '%';
      if (txt !== lastPosTxt && !scanning) { lastPosTxt = txt; setLcd(modelName, txt); }
    }
  }

  let drawerOpen = false;
  function setDrawer(on) {
    drawerOpen = on;
    $('drawer').classList.toggle('open', on);
    $('room').classList.toggle('dopen', on);
    $('btnGear').setAttribute('aria-expanded', String(on));
    $('drawer').setAttribute('aria-hidden', String(!on));
    if (on) $('drawer').removeAttribute('inert'); else $('drawer').setAttribute('inert', '');
    if (typeof queueFit === 'function') { queueFit(); setTimeout(queueFit, 450); }
    if (on) setTimeout(() => { if (drawerOpen) $('drawer').scrollIntoView({ block: 'nearest', behavior: 'smooth' }); }, 450);   // a short window: bring the drawer into view
    try { localStorage.setItem('mw-drawer', on ? '1' : '0'); } catch (e) {}
  }
  $('btnGear').addEventListener('click', () => setDrawer(!drawerOpen));
  document.addEventListener('keydown', e => { if (e.key === 'Escape' && drawerOpen && !e.defaultPrevented) setDrawer(false); });
  try { if (localStorage.getItem('mw-drawer') === '1') setDrawer(true); } catch (e) {}   // the window reloads whenever the host swaps tabs: keep the drawer as it was left
