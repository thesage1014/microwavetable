#!/usr/bin/env python3
"""Builds rig/index.html: the interface for the physical (laser scanner) version.

It starts from tools/microwave_web.html, the same page that web/ is built from, and keeps the microwave look,
the keyboard, the voice and the audio engine. The 3D turntable, the STL code and the cupboard are replaced by
live video (webcam, MJPEG stream address, or video file) and the first prototype's line finder, which feeds a
live wavetable to the voice. web/ is not touched.

Sources of the new parts live in tools/rig/ (rig_core.js, rig_app.js, rig_setup.html, rig.css)."""
import base64, sys, pathlib, re
root = pathlib.Path(__file__).resolve().parent.parent
parts = root / 'tools' / 'rig'
src = (root / 'tools' / 'microwave_web.html').read_text()
fontdir = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else '/tmp/fonts/node_modules/@fontsource')

def rep(s, old, new):
    if s.count(old) != 1: sys.exit(f'patch failed ({s.count(old)} matches): {old[:110]}')
    return s.replace(old, new)

def between(s, a, b):
    i = s.index(a); j = s.index(b, i)
    return s[i:j]

# ---- the old page, split into its head/markup and its three scripts
i_three = src.index('<script src="https://cdnjs.cloudflare.com/ajax/libs/three.js')
html = src[:i_three]
core = between(src, '<script id="core">', '</script>')
app = between(src, '<script id="app">', '</script>')

# ---- markup
def face(family, weight, f):
    b = base64.b64encode((fontdir / f).read_bytes()).decode()
    return f"@font-face{{font-family:'{family}';font-style:normal;font-weight:{weight};font-display:block;src:url(data:font/woff2;base64,{b}) format('woff2')}}"
fonts = '<style>' + ''.join([
    face('Caveat', 600, 'caveat/files/caveat-latin-600-normal.woff2'),
    face('Silkscreen', 400, 'silkscreen/files/silkscreen-latin-400-normal.woff2'),
    face('Silkscreen', 700, 'silkscreen/files/silkscreen-latin-700-normal.woff2'),
    face('VT323', 400, 'vt323/files/vt323-latin-400-normal.woff2')]) + '</style>'
a = html.index('<link rel="preconnect" href="https://fonts.googleapis.com">'); b = html.index('\n', a)
html = html[:a] + html[b + 1:]
html = rep(html, '<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>\n', '')
html = rep(html, '<link href="https://fonts.googleapis.com/css2?family=Caveat:wght@600&family=Silkscreen:wght@400;700&family=VT323&display=swap" rel="stylesheet">', fonts)
html = re.sub(r'<meta name="claude:search"[^\n]*\n', '', html)
html = rep(html, '<title>Microwave synth</title>', '<title>Micro-wavetable rig</title>')
html = rep(html, '<!DOCTYPE html>', '<!DOCTYPE html>\n<!-- Micro-wavetable, interface for the physical laser scanner. Copyright (c) 2026 Eric Pugh. All rights reserved except as granted in LICENSE. -->')
html = rep(html, '</style>\n</head>', (parts / 'rig.css').read_text() + '</style>\n</head>')

html = rep(html, '<div class="window" id="win" tabindex="0" role="slider" aria-label="Turntable angle. Drag, or use the left and right arrow keys." aria-valuemin="0" aria-valuemax="360" aria-valuenow="0">',
           '<div class="window idle" id="win" role="img" aria-label="Live video from the scanner, with the detected laser line">')
html = rep(html, '<canvas id="gl" width="320" height="240" aria-label="Object spinning on the turntable with a laser line"></canvas>',
           '<canvas id="gl" width="640" height="480" aria-label="Scanner video with the detected laser line"></canvas>')
html = rep(html, '<div class="winmsg">DROP STL FILE HERE</div>',
           '<div class="winmsg">DROP VIDEO FILE HERE</div><div class="winidle" id="winIdle" role="button" tabindex="0">NO VIDEO<small>CLICK FOR SETUP</small></div>')
html = rep(html, '<div class="l1" id="lcdName">BUNNY</div>', '<div class="l1" id="lcdName">NO VIDEO</div>')
html = rep(html, '<div class="l2" id="lcdInfo">DROP .STL OR OPEN</div>', '<div class="l2" id="lcdInfo">OPEN SETUP</div>')
html = rep(html, '''<div class="fctl"><label for="fSpeed">SPEED</label><output id="oSpeed" for="fSpeed">0.13/S</output>
              <input class="fader" type="range" id="fSpeed" min="-1" max="1" step="0.002" value="0.296"></div>''',
           '''<div class="fctl"><label for="fMorph" title="How smoothly the waveform follows the video">MORPH</label><output id="oMorph" for="fMorph">60MS</output>
              <input class="fader" type="range" id="fMorph" min="0" max="1" step="0.002" value="0.5396"></div>''')
html = rep(html, '<button class="mbtn" id="btnOpen" type="button">OPEN</button>', '<button class="mbtn" id="btnOpen" type="button" title="Video source and line detection">SETUP</button>')
html = rep(html, '<button class="mbtn" id="btnUp" type="button" title="Which axis of the STL points up">UP: Z</button>',
           '<button class="mbtn" id="btnUp" type="button" title="Switch between webcam, stream address and video file">SRC: CAM</button>')
html = rep(html, 'title="Start or stop the turntable">STOP</button>', 'title="Freeze the current wavetable, or let it follow the video again">HOLD</button>')
html = rep(html, '<input type="file" id="stlFile" accept=".stl,model/stl,application/sla,application/octet-stream" hidden>\n', '')
html = rep(html, '<span>Open cupboard</span>', '<span>Scanner setup</span>')
html = rep(html, 'aria-label="Open cupboard"', 'aria-label="Scanner setup"')
a = html.index('<section class="pantry"'); b = html.index('</section>', a) + len('</section>')
html = html[:a] + (parts / 'rig_setup.html').read_text().rstrip('\n') + html[b:]

# ---- core: constants, fft and the voice stay; the STL and slicing code goes; the line finder comes in
c_head = "/* ---------- Core: DOM-free line finding, live wavetable building and the bass voice ---------- */\nconst TABLE_SIZE = 2048;\nconst LEVEL_CAPS = [256, 128, 64, 32, 16, 8, 4];    // band-limited copies of every table, by highest harmonic\n"
c_fft = between(core, 'function fft(re, im, inverse) {', 'function buildLevels(')
c_voice = core[core.index('/* Mono bass voice.'):core.index('const Core = {')]
new_core = '<script id="core">\n' + c_head + c_fft + (parts / 'rig_core.js').read_text() + '\n' + c_voice + \
           'const Core = { TABLE_SIZE, LEVEL_CAPS, Voice, fft, extractLine, buildLive };\n'

# ---- app: engine, keyboard and the door come from the old page, patched
engine = between(app, '  /* ----- audio engine ----- */', '  /* ----- controls ----- */')
engine = rep(engine, 'sendBank() { if (this.ready && bank) this.send({ bank, M: FRAMES, L, caps: CAPS }); },',
             'sendBank() { if (this.ready && cur) this.send({ bank: cur.slice(), M: 1, L, caps: capsNow }); },')
engine = rep(engine, 'this.send({ speed: vel, run: vel !== 0, phase: state.phase, vol: state.vol, dist: state.dist }); sentVel = vel;',
             'this.send({ run: false, vol: state.vol, dist: state.dist });')
keys = between(app, '  /* ----- keyboard: layout, FL Studio typing map, mouse and touch ----- */', '  /* ----- grab the turntable')
keys = rep(keys, "const off = KEYMAP.get(e.code); if (off === undefined) return;",
           "if (e.target.matches && e.target.matches('input[type=text],input[type=url],input[type=number],textarea,select')) return;   // typing in a box is not playing\n    const off = KEYMAP.get(e.code); if (off === undefined) return;")
fit = between(app, "  const stage = document.querySelector('.stage');", '  /* ----- main loop')
new_app = '<script id="app">\n' + (parts / 'rig_app.js').read_text().replace('@@ENGINE@@', engine).replace('@@KEYBOARD@@', keys).replace('@@FITDOOR@@', fit) + '</script>\n'

out = html + new_core + '</script>\n\n' + new_app + '</body></html>\n'
(root / 'rig').mkdir(exist_ok=True)
(root / 'rig' / 'index.html').write_text(out)
print('rig/index.html', len(out) // 1024, 'KB')
