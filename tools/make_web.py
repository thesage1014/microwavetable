#!/usr/bin/env python3
"""Builds web/index.html: the standalone web version (with its own Web Audio engine) from tools/microwave_web.html,
with the fonts embedded and three.js loaded from the neighbouring file, so it works offline and from a plain static host."""
import base64, sys, pathlib
root = pathlib.Path(__file__).resolve().parent.parent
src = (root / 'tools' / 'microwave_web.html').read_text()
fontdir = pathlib.Path(sys.argv[1] if len(sys.argv) > 1 else '/tmp/fonts/node_modules/@fontsource')

def rep(old, new):
    global src
    if src.count(old) != 1: sys.exit(f'patch failed ({src.count(old)} matches): {old[:100]}')
    src = src.replace(old, new)

def face(family, weight, f):
    b = base64.b64encode((fontdir / f).read_bytes()).decode()
    return f"@font-face{{font-family:'{family}';font-style:normal;font-weight:{weight};font-display:block;src:url(data:font/woff2;base64,{b}) format('woff2')}}"
fonts = '<style>' + ''.join([
    face('Caveat', 600, 'caveat/files/caveat-latin-600-normal.woff2'),
    face('Silkscreen', 400, 'silkscreen/files/silkscreen-latin-400-normal.woff2'),
    face('Silkscreen', 700, 'silkscreen/files/silkscreen-latin-700-normal.woff2'),
    face('VT323', 400, 'vt323/files/vt323-latin-400-normal.woff2')]) + '</style>'
a = src.index('<link rel="preconnect" href="https://fonts.googleapis.com">'); b = src.index('\n', a)
src = src[:a] + src[b + 1:]
rep('<link rel="preconnect" href="https://fonts.gstatic.com" crossorigin>\n', '')
rep('<link href="https://fonts.googleapis.com/css2?family=Caveat:wght@600&family=Silkscreen:wght@400;700&family=VT323&display=swap" rel="stylesheet">', fonts)
rep('https://cdnjs.cloudflare.com/ajax/libs/three.js/r128/three.min.js', 'three.min.js')
rep('<title>Microwave synth</title>', '<title>Micro-wavetable</title>')
rep('<!DOCTYPE html>', '<!DOCTYPE html>\n<!-- Micro-wavetable web version. Copyright (c) 2026 Eric Pugh. All rights reserved except as granted in LICENSE. -->')
(root / 'web' / 'index.html').write_text(src)
print('web/index.html', len(src) // 1024, 'KB')
