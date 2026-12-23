# Micro-wavetable

By Eric Pugh. A wavetable synth you cook: put an object in the microwave. The turntable spins it while a laser plane
draws a line down its side. That line is the waveform, scaled so it always plays at the key you press. Spin speed is
the wobble rate.

This is the plugin version of the Microwave web toy: a VST3 instrument (and a standalone app) built with JUCE. The page
is the plugin's face, shown in the system web view, and a C++ engine makes all the sound.

**Licence:** free to use, including for recording and releasing music. Only the author may sell, or earn money from
distributing or modifying, the software. See `LICENSE`.

## Web version

`web/index.html` (with `web/three.min.js` beside it) is the standalone web version, with its own Web Audio engine. It
needs no install and no internet: open the file in Chrome, Edge or Firefox, or put the `web` folder on any static host.
Click the page once so the browser allows sound. You get the same microwave, cupboard, keyboard and sound (it is the
same design the plugin's engine was ported from, so they sound alike). It does not have EXPORT, since that button is
the plugin's. To host it on GitHub Pages, publish the `web` folder (Pages serves the repository root or a `docs`
folder, so either copy `web` to `docs` or deploy it with a workflow).

Rebuild it from `tools/microwave_web.html` with `python3 tools/make_web.py node_modules/@fontsource` (the same fonts
as for the plugin page).

## Rig version (the physical scanner)

`rig/` is a separate interface for the physical build: a camera watches a laser line on a spinning object, and the line
becomes the wavetable live. `web/` is untouched. It is the same microwave, keyboard, distortion and legato, but the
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

## Getting a Windows build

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

## Playing it

- Play it with MIDI like any synth: mono bass voice, last note wins, with a legato glide.
- The on-screen keyboard still works (click, or type with the FL Studio layout while the window has focus), and it also
  lights up for MIDI coming from your DAW. Not every host passes typed keys to plugin windows; clicking always works.
- **OPEN** shows a file dialog for an STL. **UP** picks which axis of the STL points up. The cupboard has the shelf of
  built-in objects. The object is saved inside your project, so a song reopens with the same sound.
- **EXPORT** saves the current wavetable as a `.wav` (144 frames of 2048 samples, 32-bit float, mono, with the frame
  size tagged for Serum, Surge and Vital). One frame per turntable angle, in turning order, so scanning the table
  in another synth gives the same sweep. If a synth asks for the frame size, choose 2048.
- Drag the turntable to dial in a position, or flick it.
- Parameters your host can automate: Speed, Volume, Distort, Legato, Turntable Running, and
  **Restart Turntable On Note** (off by default; no button in the window, so set it from your host's parameter list).
  With it on, every note starts the sweep from the same angle, so a patch repeats exactly.

All sound comes from the plugin, not from the page, so it is the same with the window closed.

### About the window reloading

Hosts destroy the plugin window whenever you switch away from it and build a new one when you come back, and the
system web view cannot be moved from one window to another, so the page has to load again each time. All your sound
and settings live in the plugin, so nothing is lost. On Windows, Micro-wavetable keeps a tiny blank web view alive
off-screen for ten minutes after you last open the window, so Edge's browser process stays warm and the reload is quicker.

## What was and was not tested

Tested on Linux:
- The C++ engine against the web page's own JavaScript: the audio is bit-identical and the wavetables match to 1e-5.
- The processor with MIDI, pitch, legato, STOP, flick, parameters, saved state and swapping objects mid-note.
- The real editor and web view in a window, with the native bridge working both ways.
- pluginval at strictness level 5, including opening and closing the editor.
- The page against a stand-in for the plugin; the exported `.wav` read back with SciPy (144 frames, `clm ` chunk).

Not tested: Windows web view (WebView2), the off-screen warm view, a real DAW, macOS, or loading the exported file in
Serum, Vital or Surge. The Windows-only code compiles but has not run here.

## Layout of this folder

- `Source/Engine.h`: the whole engine (STL parsing, laser slicing, wavetable building, the voice, the .wav writer).
- `Source/PluginProcessor.*`: MIDI, parameters, turntable physics, saved state, the background scanner.
- `Source/PluginEditor.*`: hosts the page and passes messages between it and the processor.
- `web/`: the standalone web version, generated by `tools/make_web.py`.
- `rig/`: the interface for the physical scanner (video input), generated by `tools/make_rig.py`, with a test video, `fake_mjpeg.py` and the relay script.
- `ui/index.html`: the page, generated by `python3 tools/make_ui.py` from `tools/microwave_web.html` (the standalone
  web version). Change the web version, then run the script again (it needs the fonts: `npm install
  @fontsource/caveat @fontsource/silkscreen @fontsource/vt323`, then pass `node_modules/@fontsource` as its argument).
- `tests/`: engine, processor and window tests. `.github/workflows/build.yml`: the automatic build.

## Third-party components

- **JUCE** (https://juce.com) is dual-licensed: AGPLv3, or the JUCE licence. Micro-wavetable's own licence is not AGPL,
  so a binary of it can only be distributed under a JUCE licence tier that allows it. JUCE's free tier is meant for
  this, but check that you qualify at https://juce.com/legal/juce-9-licence/ . Anyone building from source needs
  their own JUCE licence too. `JUCE_DISPLAY_SPLASH_SCREEN` is set to 0 in `CMakeLists.txt`; check your tier allows that.
- **Fonts** (Caveat, Silkscreen, VT323): SIL Open Font License, embedded in the page.
- **Objects:** the Stanford bunny and dragon, the Utah teapot (via three.js), and 3DBenchy by CreativeTools (CC BY-ND).
  The Benchy here is a simplified copy, which that licence may not allow for something you distribute, so check it
  or remove it from the shelf before you release.
- **three.js** (MIT) draws the turntable. The VST3 name is a trademark of Steinberg.
