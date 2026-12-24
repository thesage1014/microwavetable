# Micro-wavetable

Micro-wavetable synth takes a 3D object and turns its contours into audio. To try it, click this link:

[Try it here!](https://thesage1014.github.io/microwavetable/web)

![Micro-wavetable with the bunny in the microwave](docs/screenshot.png)

This project has 3 main forms. The web toy, the VST plugin, and a version meant for using a real laser to scan real objects, using video.

## How it works

Put an object in the microwave. The turntable spins it while a laser plane draws a line down its side. That line is
the waveform, scaled so it always plays at the key you press. Spin speed is the wobble rate. The distortion is built
for wubby bass sounds.

## 1. The web toy

The link above runs `web/index.html`, the standalone web version with its own Web Audio engine. It needs no install:
the same file also works opened straight from disk in a modern browser, with its `three.min.js` beside it. Pick a shape from the cupboard (click the note on the door), drop in your own `.stl`, play the keyboard on screen
or type it (FL Studio layout), and grab or flick the turntable. It works on phones, upright or sideways. On an iPhone,
sound starts with your first tap (it asks for playback so the silent switch should not mute it, and it recovers if iOS
stops the audio). It does not have EXPORT, since that
button belongs to the plugin.

**Publishing the link.** `.github/workflows/pages.yml` publishes the `web/` folder as a GitHub Pages site. One-time
setup: in the repository open *Settings > Pages* and set *Source* to *GitHub Actions*. After that every push to `main`
that changes `web/` updates the site at https://thesage1014.github.io/microwavetable/web (the bare
https://thesage1014.github.io/microwavetable/ address redirects there).

Rebuild it from `tools/microwave_web.html` with `python3 tools/make_web.py node_modules/@fontsource` (fonts: `npm
install @fontsource/caveat @fontsource/silkscreen @fontsource/vt323`).

## 2. The VST plugin

A VST3 instrument (and a standalone app) built with JUCE. The web toy's page is the plugin's face, shown in the system
web view, and a C++ engine makes all the sound.

### Getting a Windows build

1. Put this folder in a GitHub repository.
2. Open its **Actions** tab. The `build` workflow runs on every push (or press *Run workflow*).
3. When the `windows` job is green, download the `Micro-wavetable-windows-vst3` artifact.
4. Copy the `Micro-wavetable.vst3` **folder** into `C:\Program Files\Common Files\VST3\`, then rescan plugins in your DAW.
   `Micro-wavetable.exe` in the same download is the standalone version.

(If you had the earlier "Microwave" build installed, delete `Microwave.vst3` from that folder. This one is a new plugin
with a new ID, so the two do not replace each other and old projects will not switch over.)

To build it yourself: install Visual Studio 2022 (Desktop C++), CMake and the WebView2 NuGet package
(`nuget install Microsoft.Web.WebView2 -Version 1.0.3485.44 -OutputDirectory webview2`), then

    cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DJUCE_WEBVIEW2_PACKAGE_LOCATION=%CD%\webview2
    cmake --build build --config Release --target MicroWavetable_VST3

JUCE is downloaded automatically (version 9.0.7). **Needs** the Microsoft Edge WebView2 runtime (part of Windows 11 and
current Windows 10). The C++ runtime is linked in, so no Visual C++ redistributable is needed.

### Playing it

- Play it with MIDI like any synth: mono bass voice, last note wins, with a legato glide.
- The on-screen keyboard still works (click, or type with the FL Studio layout while the window has focus), and it also
  lights up for MIDI coming from your DAW. Not every host passes typed keys to plugin windows; clicking always works.
- **OPEN** shows a file dialog for an STL. **UP** picks which axis of the STL points up. The cupboard has the shelf of
  built-in objects. The object is saved inside your project, so a song reopens with the same sound.
- **EXPORT** saves the current wavetable as a `.wav` (144 frames of 2048 samples, 32-bit float, mono, with the frame
  size tagged for Serum, Surge and Vital). One frame per turntable angle, in turning order, so scanning the table
  in another synth gives the same sweep. If a synth asks for the frame size, choose 2048.
- Drag the turntable to dial in a position, or flick it.
- **Turntable position from MIDI.** Move a controller (the mod wheel, CC 1, by default) and the turntable parks at that
  angle, so you can scrub through the wavetable by hand or from a sequencer's CC lane. While it is parked the button
  says START; press it to let the turntable spin again. The gear next to START opens a drawer under the microwave
  with the settings:
  - Knobs: **Position** (the same position by hand or automation), **CC** (which controller number), **Channel**
    (Omni by default), **Span** (how many turns the whole travel covers, 0.25 to 4), **Offset** (where the travel starts,
    in degrees), **Smooth** (how slowly it follows, 0 to 500 ms) and **Resume** (spin again this many seconds after the
    controller stops; Never by default). Double-click a knob to reset it, hold Shift for fine control.
  - Toggles: **MIDI Control** (turn the controller off), **Hold** (off: a CC sets the angle but the turntable keeps
    turning from there), **Invert**, and **Restart On Note** (every note starts the sweep from the same angle, so a
    patch repeats exactly; it leaves a parked position alone).
  - Every one of these is a host parameter, so they save with the project and can be automated. Turntable Position
    is also a parameter ("Turntable Position"), so a knob or automation lane drives the same thing as the CC.
  - Grabbing the turntable with the mouse, or pressing START or STOP, takes it back from the controller.
- Other parameters your host can automate: Speed, Volume, Distort, Legato and Turntable Running.

All sound comes from the plugin, not from the page, so it is the same with the window closed.

#### About the window reloading

Hosts destroy the plugin window whenever you switch away from it and build a new one when you come back, and the
system web view cannot be moved from one window to another, so the page has to load again each time. All your sound
and settings live in the plugin, so nothing is lost. On Windows, Micro-wavetable keeps a tiny blank web view alive
off-screen for ten minutes after you last open the window, so Edge's browser process stays warm and the reload is quicker.

### What was and was not tested

Tested on Linux:
- The C++ engine against the web page's own JavaScript: the audio is bit-identical and the wavetables match to 1e-5.
- The processor with MIDI, pitch, legato, STOP, flick, parameters, saved state and swapping objects mid-note, and the
  turntable position control (CC number and channel, hold and not, span, offset, invert, smoothing, resume, saved state), and saving and
  reloading objects of up to 200,000 triangles (`state_big`).
- The real editor and web view in a window, with the native bridge working both ways.
- pluginval at strictness level 5, including opening and closing the editor.
- The settings drawer in the real window (a CC parks the turntable, the gear opens the drawer) and in Chrome at several window sizes.
- The page against a stand-in for the plugin; the exported `.wav` read back with SciPy (144 frames, `clm ` chunk).

The web toy's phone layouts were checked in Chrome at iPhone-sized screens, portrait and landscape, and the audio
recovery was tested by forcing the browser to stop the audio. It has not been run on a real iPhone.

Not tested: Windows web view (WebView2), the off-screen warm view, a real DAW, macOS, or loading the exported file in
Serum, Vital or Surge. The Windows-only code compiles but has not run here.

## 3. The laser scanner version (rig)

`rig/` is a separate interface for the physical build: a camera watches a real laser line on a real spinning object, and the line
becomes the wavetable live. The web toy in `web/` is untouched. It is the same microwave, keyboard, distortion and legato, but the
window shows the video instead of a 3D object, and there is no STL, turntable or cupboard (the door now opens the
scanner setup).

Open `rig/index.html` in Chrome or Edge, straight from disk. There is no server to run. The video can come from:

- **Webcam:** pick it in the setup and press START CAMERA.
- **Stream address:** an MJPEG URL such as `http://192.168.1.50:8080/feed`, or add `?stream=<address>` to the page address
  to connect on load. The browser only lets a page read the pixels of a stream if the camera server sends the header
  `Access-Control-Allow-Origin: *`; without it the page says so. `rig/canon-relay.py` is the Canon gphoto2 relay with
  that header added (two lines, both marked); other servers need the same header (mjpg-streamer already sends it).
- **Video file:** open one in the setup, or drop it on the page. It must be H.264 MP4 (or WebM) to play in a browser.
  `rig/sample/bunny_laser.mp4` is a test video made with `rig/make_laser_video.py`. To try the stream path without
  hardware, `python3 rig/fake_mjpeg.py rig/sample/bunny_laser.mp4` (needs ffmpeg) serves it at
  `http://localhost:8081/stream`.

Controls: SETUP opens the video source, line detection (the scan area, direction, colour channel, brightness floor,
search window, minimum length) and wavetable options (loop seam, loudness, maximum harmonics). SRC cycles webcam, stream and file.
MORPH is how smoothly the sound follows the video, HOLD freezes the current wavetable (SCAN lets it follow again).
Settings are remembered by the browser. If the line is lost, the last wavetable keeps playing.

Rebuild it with `python3 tools/make_rig.py node_modules/@fontsource`. Its parts are in `tools/rig/`; it takes the
microwave look, keyboard and voice from `tools/microwave_web.html`.

## Layout of this folder

- `Source/Engine.h`: the whole engine (STL parsing, laser slicing, wavetable building, the voice, the .wav writer).
- `Source/PluginProcessor.*`: MIDI, parameters, turntable physics, saved state, the background scanner.
- `Source/PluginEditor.*`: hosts the page and passes messages between it and the processor.
- `web/`: the web toy, generated by `tools/make_web.py`.
- `rig/`: the interface for the physical scanner (video input), generated by `tools/make_rig.py`, with a test video, `fake_mjpeg.py` and the relay script.
- `ui/index.html`: the page, generated by `python3 tools/make_ui.py` from `tools/microwave_web.html` (the standalone
  web version). Change the web version, then run the script again (it needs the fonts: `npm install
  @fontsource/caveat @fontsource/silkscreen @fontsource/vt323`, then pass `node_modules/@fontsource` as its argument).
- `docs/`: the screenshot above.
- `tests/`: engine, processor and window tests. `.github/workflows/build.yml`: the automatic Windows build. `.github/workflows/pages.yml`: publishes the web toy.

## Third-party components

- **JUCE** (https://juce.com) is dual-licensed: AGPLv3, or the JUCE licence. This project's licence limits selling and
  redistributing changes, which AGPLv3 does not allow, so the released plugin and standalone builds have to be made under a
  JUCE licence (JUCE has a free tier below a revenue limit; check the current terms at https://juce.com). If you build the
  plugin yourself you need your own JUCE licence or must follow AGPLv3 yourself. The web toy and the scanner page contain no
  JUCE. `JUCE_DISPLAY_SPLASH_SCREEN` is set to 0 in `CMakeLists.txt`; check your JUCE terms allow that.
- **Fonts** (Caveat, Silkscreen, VT323): SIL Open Font License, embedded in the pages.
- **Objects:** the Stanford bunny and dragon, the Utah teapot (via three.js), and 3DBenchy by CreativeTools (CC BY-ND).
  The Benchy here is a simplified copy, which that licence may not allow for something you distribute, so check it
  or remove it from the shelf before you release.
- **three.js** (MIT) draws the turntable. The VST3 name is a trademark of Steinberg.

## License

Free to use and record with. Only the author may sell it or distribute modified versions. Copyright (c) 2026 Eric Pugh. See `LICENSE`.
