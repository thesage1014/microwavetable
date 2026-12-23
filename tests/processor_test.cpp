// Headless test of the processor: MIDI in, audio out, parameters, saved state. No window involved.
#include "PluginProcessor.h"
#include <cstdio>
using namespace juce;

static int failures = 0;
#define CHECK(cond, ...) do { if (cond) std::printf ("  ok    "); else { std::printf ("  FAIL  "); ++failures; } std::printf (__VA_ARGS__); std::printf ("\n"); } while (0)

static double rmsOf (const std::vector<float>& v, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; ++i) s += (double) v[i] * v[i]; return std::sqrt (s / std::max<size_t> (1, b - a)); }

// pitch by autocorrelation, searching 100..500 Hz: the shortest lag that repeats nearly as well as the best one
static double pitchOf (const std::vector<float>& v, size_t a, size_t n, double sr)
{
    std::vector<double> c; int lo = (int) (sr / 500);
    double best = 0;
    for (int lag = lo; lag < (int) (sr / 100); ++lag)
    {
        double s = 0, e = 0; for (size_t i = a; i < a + n; ++i) { s += (double) v[i] * v[i + lag]; e += (double) v[i] * v[i]; }
        c.push_back (s / std::max (e, 1e-12)); best = std::max (best, c.back());
    }
    for (size_t i = 1; i + 1 < c.size(); ++i) if (c[i] >= 0.97 * best && c[i] >= c[i - 1] && c[i] >= c[i + 1]) return sr / (double) (lo + (int) i);
    return 0;
}

int main()
{
    ScopedJuceInitialiser_GUI init;
    const double sr = 48000; const int bs = 256;
    MicrowaveProcessor p;
    p.setPlayConfigDetails (0, 2, sr, bs);
    p.prepareToPlay (sr, bs);

    for (int i = 0; i < 200 && p.scanResult.load() == 0; ++i) Thread::sleep (25);
    CHECK (p.scanResult.load() == 1, "bunny scanned into a bank (result %d)", p.scanResult.load());

    std::vector<float> rec;
    AudioBuffer<float> buf (2, bs);
    auto process = [&] (MidiBuffer& m) { buf.clear(); p.processBlock (buf, m); rec.insert (rec.end(), buf.getReadPointer (0), buf.getReadPointer (0) + bs); };
    MidiBuffer none, on, off;
    on.addEvent (MidiMessage::noteOn (1, 57, (uint8) 100), 100);          // A3 = 220 Hz, mid-block
    off.addEvent (MidiMessage::noteOff (1, 57), 30);

    process (none);                                                          // first block swaps in the bank
    process (none);
    CHECK (rmsOf (rec, 0, rec.size()) == 0.0, "silent before any note");
    process (on); for (int i = 0; i < 150; ++i) process (none);
    const double r = rmsOf (rec, rec.size() - 4096, rec.size());
    CHECK (r > 0.05 && r < 0.8, "note sounds, rms %.3f", r);
    const double f = pitchOf (rec, rec.size() - 6000, 3000, sr);
    CHECK (std::abs (f - 220.0) < 3.0, "pitch %.1f Hz for A3", f);
    CHECK ((p.heldLo.load() >> 57) & 1ull, "held-note bitmask shows A3");

    // pitch changes to a second held note and back (mono, last note wins)
    MidiBuffer on2; on2.addEvent (MidiMessage::noteOn (1, 64, (uint8) 100), 0);
    process (on2); for (int i = 0; i < 150; ++i) process (none);
    CHECK (std::abs (pitchOf (rec, rec.size() - 6000, 3000, sr) - 329.6) < 4.0, "second note E4 takes over: %.1f Hz", pitchOf (rec, rec.size() - 6000, 3000, sr));
    MidiBuffer off2; off2.addEvent (MidiMessage::noteOff (1, 64), 0);
    process (off2); for (int i = 0; i < 150; ++i) process (none);
    CHECK (std::abs (pitchOf (rec, rec.size() - 6000, 3000, sr) - 220.0) < 3.0, "releasing it returns to A3: %.1f Hz", pitchOf (rec, rec.size() - 6000, 3000, sr));

    process (off); for (int i = 0; i < 200; ++i) process (none);
    CHECK (rmsOf (rec, rec.size() - 2048, rec.size()) < 1e-4, "silent after release");

    // turntable: stops when 'run' is switched off, and the picture-side readout follows
    p.apvts.getParameter ("run")->setValueNotifyingHost (1.f);
    for (int i = 0; i < 50; ++i) process (none);
    const double s0 = p.uiSpin.load(); for (int i = 0; i < 50; ++i) process (none);
    CHECK (std::abs (p.uiVel.load() - 0.13) < 0.02 && p.uiSpin.load() != s0, "turntable turns at the default 0.13/S (vel %.3f)", p.uiVel.load());
    p.apvts.getParameter ("run")->setValueNotifyingHost (0.f);
    for (int i = 0; i < 400; ++i) process (none);
    const double s1 = p.uiSpin.load(); for (int i = 0; i < 50; ++i) process (none);
    CHECK (p.uiVel.load() == 0.0 && p.uiSpin.load() == s1, "STOP brakes the turntable to a standstill");

    // grab and flick commands
    p.pushCommand ({ MicrowaveProcessor::Command::Grab, 0, 0, 0.25 }); for (int i = 0; i < 40; ++i) process (none);
    CHECK (std::abs (p.uiSpin.load() - 0.25) < 0.01, "grabbing sends the turntable to the dial angle (%.3f)", p.uiSpin.load());
    p.apvts.getParameter ("run")->setValueNotifyingHost (1.f);
    p.pushCommand ({ MicrowaveProcessor::Command::Release, 0, 0, 2.0 }); for (int i = 0; i < 20; ++i) process (none);
    CHECK (p.uiVel.load() > 0.3, "a flick spins it (vel %.2f)", p.uiVel.load());
    for (int i = 0; i < 800; ++i) process (none);
    CHECK (std::abs (p.uiVel.load() - 0.13) < 0.02, "and the flick decays back to the set speed (%.3f)", p.uiVel.load());

    // saved state round trip
    p.apvts.getParameter ("distort")->setValueNotifyingHost (0.8f);
    p.apvts.getParameter ("speed")->setValueNotifyingHost (p.apvts.getParameter ("speed")->convertTo0to1 (-0.5f));
    MemoryBlock state; p.getStateInformation (state);
    MicrowaveProcessor q; q.setPlayConfigDetails (0, 2, sr, bs); q.prepareToPlay (sr, bs);
    q.setStateInformation (state.getData(), (int) state.getSize());
    CHECK (std::abs (q.apvts.getRawParameterValue ("distort")->load() - 0.8f) < 1e-4f, "distortion restored");
    CHECK (std::abs (q.apvts.getRawParameterValue ("speed")->load() + 0.5f) < 1e-3f, "negative speed restored");
    CHECK (q.getMesh().raw.size() == p.getMesh().raw.size() && q.getMesh().raw == p.getMesh().raw, "object restored bit for bit (%zu floats, state %zu bytes)", q.getMesh().raw.size(), state.getSize());
    for (int i = 0; i < 200 && q.scanResult.load() == 0; ++i) Thread::sleep (25);
    CHECK (q.scanResult.load() == 1, "restored object is scanned again");
    { MemoryBlock junk; junk.append ("garbage", 7); q.setStateInformation (junk.getData(), (int) junk.getSize()); CHECK (true, "garbage state does not crash"); }

    // swapping object while playing never glitches the process
    std::vector<float> cube; auto tri = [&] (float a,float b,float c,float d,float e,float f_,float g,float h,float i2) { for (float v : { a,b,c,d,e,f_,g,h,i2 }) cube.push_back (v); };
    for (int s = 0; s < 12; ++s) { float a0 = s * 0.5236f, a1 = (s + 1) * 0.5236f; for (int k = 0; k < 4; ++k) { float z0 = k * 0.25f, z1 = z0 + 0.25f, r = 0.3f + 0.1f * (k % 2);
        tri (r*cosf(a0), r*sinf(a0), z0, r*cosf(a1), r*sinf(a1), z0, r*cosf(a0), r*sinf(a0), z1); tri (r*cosf(a1), r*sinf(a1), z0, r*cosf(a1), r*sinf(a1), z1, r*cosf(a0), r*sinf(a0), z1); } }
    p.pushCommand ({ MicrowaveProcessor::Command::NoteOn, 5, 45, 0 });
    for (int i = 0; i < 20; ++i) process (none);
    p.setMesh (cube, 'z', "RING", "ring");
    for (int i = 0; i < 400 && p.scanResult.load() != 1; ++i) { process (none); Thread::sleep (5); }
    for (int i = 0; i < 100; ++i) process (none);
    CHECK (p.scanResult.load() == 1 && rmsOf (rec, rec.size() - 4096, rec.size()) > 0.02, "new object scanned and sounding (rms %.3f)", rmsOf (rec, rec.size() - 4096, rec.size()));
    bool finite = true; for (float x : rec) if (! std::isfinite (x) || std::abs (x) > 1.01f) finite = false;
    CHECK (finite, "every sample finite and within range");

    std::printf (failures ? "\n%d FAILED\n" : "\nall passed\n", failures);
    return failures;
}
