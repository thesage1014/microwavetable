# Micro-wavetable

Micro-wavetable synth takes a 3D object and turns its contours into audio. To try it, click this link:

[Try it here!](https://thesage1014.github.io/microwavetable/web)

![Micro-wavetable with the bunny in the microwave](docs/screenshot.png)

This project has 3 main forms. The web toy, the VST plugin, and a version meant for using a real laser to scan real objects, using video.

## How it works

An object sits in the microwave. The turntable spins it while a laser plane draws a line down its side. That line is the
waveform, scaled to play at the key you press. Spin speed is the wobble rate, and the distortion is made for wubby bass.

## 1. Web toy (`web/`)

Pick a shape from the cupboard (click the note on the door) or drop in an `.stl`. Play the on-screen keyboard or type it
(FL Studio layout), and grab or flick the turntable. It works on phones, upright or sideways. It needs no install, and
`web/index.html` also runs straight from disk. A push to `main` that changes `web/` updates the site through
`.github/workflows/pages.yml` (once: *Settings > Pages > Source: GitHub Actions*).

## 2. VST plugin

A VST3 instrument and standalone app built with JUCE for Windows. It plays like a mono bass synth with legato, and it
saves the chosen object in your project.

- **Build:** push to GitHub and download the artifact from the `build` workflow in *Actions*. Copy the
  `Micro-wavetable.vst3` folder to `C:\Program Files\Common Files\VST3\`. It needs the Edge WebView2 runtime (included in
  Windows 11 and current Windows 10).
- **EXPORT** saves the wavetable as a `.wav` (144 frames of 2048 samples) for Serum, Surge or Vital.
- **Turntable position from MIDI:** a controller (mod wheel, CC 1, by default) parks the turntable at an angle, so you can
  scrub the wavetable by hand or from automation. Press START to let it spin again. The gear next to START opens the
  settings: CC, channel, span, offset, smoothing, resume time, and toggles for hold, invert and restart on note. These
  are all host parameters, as are Turntable Position, Speed, Volume, Distort and Legato.

## 3. Laser scanner (`rig/`)

Open `rig/index.html` in Chrome or Edge, straight from disk, with no server. The same microwave plays a live wavetable
taken from video of a real laser line on a real spinning object. The video source can be:

- a **webcam**;
- an **MJPEG stream address**: the camera server must send `Access-Control-Allow-Origin: *`. `rig/canon-relay.py` is a
  Canon gphoto2 relay with that header added;
- a **video file**: `rig/sample/bunny_laser.mp4` is a test video made by `rig/make_laser_video.py`.

SETUP has the crop box and line detection settings. MORPH sets how smoothly the sound follows the video, and HOLD freezes
the table.

## Building the pages

`tools/microwave_web.html` is the source of the web toy. Install the fonts (`npm install @fontsource/caveat
@fontsource/silkscreen @fontsource/vt323`), then run `python3 tools/make_web.py node_modules/@fontsource`. Use
`tools/make_rig.py` and `tools/make_ui.py` (the plugin's page) the same way.

## Third-party components

- **JUCE** is used under its own licence for the released plugin builds. If you build the plugin yourself you need your own
  JUCE licence, or you must follow AGPLv3. The web toy and the scanner contain no JUCE.
- **Fonts** (Caveat, Silkscreen, VT323): SIL Open Font License. **three.js**: MIT.
- **Objects:** the Stanford bunny and dragon, the Utah teapot, and a simplified 3DBenchy by CreativeTools (CC BY-ND, so
  check its terms before redistributing).

## License and AI Disclosure

Copyright (c) 2026 Eric Pugh. Free to use and record with. Only the author may sell it or distribute modified versions.
See `LICENSE`.

Most of the code was written with Claude, an AI assistant made by Anthropic, and directed and tested by Eric Pugh.
