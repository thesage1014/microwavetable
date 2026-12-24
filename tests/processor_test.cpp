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

    // ---- turntable position control (MIDI CC, knob/automation, hold, span, offset, invert, resume) ----
    {
        auto setP = [&] (const char* id, float real) { auto* a = p.apvts.getParameter (id); a->setValueNotifyingHost (a->convertTo0to1 (real)); };
        auto cc = [&] (int num, int val, int ch = 1) { MidiBuffer m; m.addEvent (MidiMessage::controllerEvent (ch, num, val), 0); process (m); };
        auto run = [&] (int blocks) { for (int i = 0; i < blocks; ++i) process (none); };
        auto angDiff = [] (double a, double b) { double d = a - b; d -= std::round (d); return std::abs (d); };
        setP ("run", 1.f); setP ("speed", 0.296f); setP ("posSmooth", 0.f); setP ("posHold", 1.f); setP ("midiPos", 1.f);
        run (600);
        CHECK (! p.uiHold.load() && p.uiVel.load() > 0.05, "spinning normally before any position input (vel %.3f)", p.uiVel.load());

        cc (1, 100); run (30);
        CHECK (p.uiHold.load() && p.uiVel.load() == 0.0, "CC1 takes over: held, not spinning");
        CHECK (angDiff (p.uiSpin.load(), 100 / 127.0) < 0.01 && std::abs (p.uiPos.load() - 100 / 127.0) < 1e-6, "CC 100 puts the turntable at %.3f (at %.3f)", 100 / 127.0, p.uiSpin.load());
        cc (1, 64); run (30);
        CHECK (angDiff (p.uiSpin.load(), 64 / 127.0) < 0.01, "CC 64 moves it to %.3f (at %.3f)", 64 / 127.0, p.uiSpin.load());
        const double held0 = p.uiSpin.load(); run (200);
        CHECK (p.uiSpin.load() == held0, "it stays put with no further input");

        cc (7, 10); cc (1, 20, 3); run (30);                              // other CC, and all channels listened to while omni
        CHECK (angDiff (p.uiSpin.load(), 20 / 127.0) < 0.01, "other controllers are ignored, any channel accepted while omni (%.3f)", p.uiSpin.load());
        setP ("posCh", 2.f); cc (1, 100, 3); run (20);
        CHECK (angDiff (p.uiSpin.load(), 20 / 127.0) < 0.01, "a different channel is ignored when one is chosen");
        cc (1, 100, 2); run (20);
        CHECK (angDiff (p.uiSpin.load(), 100 / 127.0) < 0.01, "the chosen channel is heard");
        setP ("posCh", 0.f);
        setP ("posCC", 74.f); cc (1, 5); run (20);
        CHECK (angDiff (p.uiSpin.load(), 100 / 127.0) < 0.01, "CC number is configurable (old number now ignored)");
        cc (74, 127); run (20);
        CHECK (angDiff (p.uiSpin.load(), 1.0) < 0.01, "and the new number works");
        setP ("posCC", 1.f);

        setP ("posSpan", 2.f); cc (1, 127); run (30);
        CHECK (angDiff (p.uiSpin.load(), 2.0) < 0.01 && std::abs (p.uiPos.load() - 1.0) < 1e-6, "span 2 turns: full CC is two revolutions (back at start) (%.3f)", p.uiSpin.load());
        setP ("posSpan", 0.5f); setP ("posOffset", 90.f); cc (1, 127); run (30);
        CHECK (angDiff (p.uiSpin.load(), 0.75) < 0.01, "offset 90deg + half a turn lands at %.3f (at %.3f)", 0.75, p.uiSpin.load());
        setP ("posInvert", 1.f); cc (1, 127); run (30);
        CHECK (angDiff (p.uiSpin.load(), 0.25 - 0.5) < 0.01, "invert: 0.25 - 0.5 = %.3f, at %.3f", std::fmod (0.25 - 0.5 + 1.0, 1.0), p.uiSpin.load());
        setP ("posInvert", 0.f); setP ("posSpan", 1.f); setP ("posOffset", 0.f);

        // smoothing: with 300 ms the turntable is still travelling a little later, and arrives in the end
        setP ("posSmooth", 300.f); cc (1, 0); run (6);
        CHECK (angDiff (p.uiSpin.load(), 0.0) > 0.05, "smoothing: not there yet after ~30 ms (at %.3f)", p.uiSpin.load());
        run (400);
        CHECK (angDiff (p.uiSpin.load(), 0.0) < 0.01, "smoothing: it gets there (at %.3f)", p.uiSpin.load());
        setP ("posSmooth", 0.f);

        // the position parameter itself (knob, host automation) does the same as the CC
        setP ("position", 0.5f); run (30);
        CHECK (p.uiHold.load() && angDiff (p.uiSpin.load(), 0.5) < 0.01, "position parameter 0.5 puts it at half a turn (%.3f)", p.uiSpin.load());

        // getting out of hold: Free command, and run toggles
        p.pushCommand ({ MicrowaveProcessor::Command::Free, 0, 0, 0.0 }); run (300);
        CHECK (! p.uiHold.load() && p.uiVel.load() > 0.05, "Free sets the turntable spinning again (vel %.3f)", p.uiVel.load());
        cc (1, 50); run (20); CHECK (p.uiHold.load(), "held again");
        setP ("run", 0.f); run (20); CHECK (! p.uiHold.load(), "pressing STOP leaves hold too");
        setP ("run", 1.f); run (300);
        cc (1, 50); run (20);
        p.pushCommand ({ MicrowaveProcessor::Command::Grab, 0, 0, 0.3 }); run (20);
        CHECK (! p.uiHold.load(), "grabbing the turntable leaves hold");
        cc (1, 120); run (20);
        CHECK (angDiff (p.uiSpin.load(), 0.3) < 0.01, "and CC is ignored while a hand is on it (%.3f)", p.uiSpin.load());
        p.pushCommand ({ MicrowaveProcessor::Command::Release, 0, 0, 0.0 }); run (600);

        // resume after N seconds without input
        setP ("posResume", 0.3f); cc (1, 40); run (20);
        CHECK (p.uiHold.load(), "held right after input");
        run (150);                                                         // ~0.8 s at 256/48000
        CHECK (! p.uiHold.load(), "resumes spinning after the resume time");
        run (200);
        CHECK (p.uiVel.load() > 0.05, "and is turning (vel %.3f)", p.uiVel.load());
        setP ("posResume", 0.f);

        // the controller can be switched off
        setP ("midiPos", 0.f); cc (1, 90); run (20);
        CHECK (! p.uiHold.load(), "with MIDI control switched off, CCs do nothing");
        setP ("midiPos", 1.f);

        // without hold: sets the angle, keeps turning
        setP ("posHold", 0.f); cc (1, 0); run (20);
        const double a0 = p.uiSpin.load(); run (100);
        CHECK (! p.uiHold.load() && p.uiVel.load() > 0.05 && p.uiSpin.load() != a0, "hold off: still turns after a CC (vel %.3f)", p.uiVel.load());
        cc (1, 64); run (10);
        CHECK (angDiff (p.uiSpin.load(), 64 / 127.0) < 0.05, "hold off: CC sets the angle (%.3f)", p.uiSpin.load());
        setP ("posHold", 1.f);

        // a note with restart on does not fight a held position
        setP ("restart", 1.f); cc (1, 100); run (20);
        { MidiBuffer m; m.addEvent (MidiMessage::noteOn (1, 48, (uint8) 100), 0); process (m); }
        run (20);
        CHECK (angDiff (p.uiSpin.load(), 100 / 127.0) < 0.01, "restart-on-note leaves a held position alone (%.3f)", p.uiSpin.load());
        { MidiBuffer m; m.addEvent (MidiMessage::noteOff (1, 48), 0); process (m); }
        setP ("restart", 0.f);
        p.pushCommand ({ MicrowaveProcessor::Command::Free, 0, 0, 0.0 }); run (50);

        // saved and restored: the parameters come back, and loading is not mistaken for a move
        setP ("posCC", 21.f); setP ("posSpan", 1.5f); setP ("posHold", 0.f);
        MemoryBlock st; p.getStateInformation (st);
        MicrowaveProcessor r2; r2.setPlayConfigDetails (0, 2, sr, bs); r2.prepareToPlay (sr, bs);
        r2.setStateInformation (st.getData(), (int) st.getSize());
        CHECK (std::abs (r2.apvts.getRawParameterValue ("posCC")->load() - 21.f) < 1e-3f && std::abs (r2.apvts.getRawParameterValue ("posSpan")->load() - 1.5f) < 1e-3f
               && r2.apvts.getRawParameterValue ("posHold")->load() < 0.5f, "position settings restored from saved state");
        AudioBuffer<float> b2 (2, bs); MidiBuffer m2; for (int i = 0; i < 5; ++i) { b2.clear(); r2.processBlock (b2, m2); }
        CHECK (! r2.uiHold.load(), "a restored song does not start held");
        setP ("posCC", 1.f); setP ("posSpan", 1.f); setP ("posHold", 1.f);
    }

    // saved state round trip
    p.apvts.getParameter ("distort")->setValueNotifyingHost (0.8f);
    p.apvts.getParameter ("speed")->setValueNotifyingHost (p.apvts.getParameter ("speed")->convertTo0to1 (-0.5f));
    { std::vector<float> tmp; for (int k = 0; k < 400; ++k) for (int c = 0; c < 9; ++c) tmp.push_back (std::sin ((float) (k * 9 + c) * 0.37f) * 0.5f + 0.001f * (float) c);
      p.setMesh (tmp, 'x', "SAVED THING", "saved"); }                      // not the start object, so a restore that silently falls back to the bunny is caught
    MemoryBlock state; p.getStateInformation (state);
    MicrowaveProcessor q; q.setPlayConfigDetails (0, 2, sr, bs); q.prepareToPlay (sr, bs);
    q.setStateInformation (state.getData(), (int) state.getSize());
    CHECK (std::abs (q.apvts.getRawParameterValue ("distort")->load() - 0.8f) < 1e-4f, "distortion restored");
    CHECK (std::abs (q.apvts.getRawParameterValue ("speed")->load() + 0.5f) < 1e-3f, "negative speed restored");
    CHECK (q.getMesh().name == "SAVED THING" && q.getMesh().up == 'x' && q.getMesh().shape == "saved", "object name, shape and up axis restored");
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
