// Compares the C++ engine to data dumped from the web page's JavaScript.
#include "../Source/Engine.h"
#include <chrono>
#include <cstdio>
#include <fstream>
static std::vector<float> readF (const std::string& p) { std::ifstream f (p, std::ios::binary); if (! f) { std::printf ("missing %s\n", p.c_str()); std::exit (2); }
    f.seekg (0, std::ios::end); size_t n = f.tellg() / 4; f.seekg (0); std::vector<float> v (n); f.read ((char*) v.data(), n * 4); return v; }
int main (int argc, char** argv)
{
    int bad = 0;
    for (int a = 2; a < argc; ++a)
    {
        const std::string dir = argv[1], name = argv[a];
        auto raw = readF (dir + "/" + name + ".raw"), refBank = readF (dir + "/" + name + ".bank"), refVoice = readF (dir + "/" + name + ".voice");
        auto t0 = std::chrono::steady_clock::now();
        auto mesh = mw::orient (raw.data(), (int) raw.size(), 'z');
        auto bank = mw::buildBank (mesh, nullptr);
        double ms = std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t0).count();
        if (bank.size() != refBank.size()) { std::printf ("%s: bank size %zu vs %zu\n", name.c_str(), bank.size(), refBank.size()); ++bad; continue; }
        double maxd = 0, sumd = 0; size_t worst = 0;
        for (size_t i = 0; i < bank.size(); ++i) { double d = std::abs ((double) bank[i] - refBank[i]); sumd += d; if (d > maxd) { maxd = d; worst = i; } }
        std::printf ("%s: bank build %.0f ms, max diff %.2e (at frame %zu level %zu), mean diff %.2e\n", name.c_str(), ms,
                     maxd, worst / (mw::LEVELS * mw::TABLE_SIZE), (worst / mw::TABLE_SIZE) % mw::LEVELS, sumd / bank.size());

        // voice, driven with the same script as ref.js, using the JS reference bank so the two are compared alone
        mw::Voice v (48000);
        v.setBank (refBank.data()); v.setSpeed (0.8); v.setRun (true); v.setVolume (0.7); v.setDistortion (0.5);
        std::vector<float> out;
        auto run = [&] (int n, int bs) { for (int o = 0; o < n; o += bs) { int m = std::min (bs, n - o); size_t at = out.size(); out.resize (at + m); v.render (out.data() + at, m); } };
        v.noteOn (110, 0.07, true); run (24000, 256);
        v.noteOn (165, 0.07, false); run (24000, 480);
        v.setDistortion (0.9); v.setSpeed (-1.5); run (12000, 128);
        v.chaseTo (0.3); run (6000, 333);
        v.gateOff(); run (12000, 512);
        if (out.size() != refVoice.size()) { std::printf ("%s: voice length %zu vs %zu\n", name.c_str(), out.size(), refVoice.size()); ++bad; continue; }
        double vmax = 0, vss = 0, rss = 0; for (size_t i = 0; i < out.size(); ++i) { vmax = std::max (vmax, (double) std::abs (out[i] - refVoice[i])); vss += (double) (out[i] - refVoice[i]) * (out[i] - refVoice[i]); rss += (double) refVoice[i] * refVoice[i]; }
        std::printf ("%s: voice max diff %.2e, error rms %.2e vs signal rms %.3f\n", name.c_str(), vmax, std::sqrt (vss / out.size()), std::sqrt (rss / out.size()));
        if (maxd > 2e-3 || vmax > 2e-3) { std::printf ("  TOO FAR APART\n"); ++bad; }

        // wavetable export file: header fields and samples read back
        {
            std::vector<float> table ((size_t) mw::FRAMES * mw::TABLE_SIZE);
            for (int f = 0; f < mw::FRAMES; ++f) std::memcpy (&table[(size_t) f * mw::TABLE_SIZE], &bank[(size_t) f * mw::LEVELS * mw::TABLE_SIZE], sizeof (float) * mw::TABLE_SIZE);
            auto wav = mw::makeWavetableWav (table.data(), mw::FRAMES, mw::TABLE_SIZE, 44100, "BUNNY");
            auto rd32 = [&] (size_t at) { return (uint32_t) wav[at] | (uint32_t) wav[at + 1] << 8 | (uint32_t) wav[at + 2] << 16 | (uint32_t) wav[at + 3] << 24; };
            bool good = std::memcmp (&wav[0], "RIFF", 4) == 0 && rd32 (4) == wav.size() - 8 && std::memcmp (&wav[8], "WAVE", 4) == 0 && std::memcmp (&wav[12], "fmt ", 4) == 0 && wav[20] == 3;
            size_t at = 12; bool sawClm = false, sawData = false; size_t dataAt = 0, dataLen = 0;
            while (at + 8 <= wav.size()) { uint32_t len = rd32 (at + 4); if (! std::memcmp (&wav[at], "clm ", 4)) sawClm = std::string ((char*) &wav[at + 8], 9) == "<!>2048 1";
                if (! std::memcmp (&wav[at], "data", 4)) { sawData = true; dataAt = at + 8; dataLen = len; } at += 8 + len; }
            good = good && sawClm && sawData && dataLen == (size_t) mw::FRAMES * mw::TABLE_SIZE * 4 && at == wav.size() && std::memcmp (&wav[dataAt + 4 * 2048 * 10], &table[2048 * 10], 4) == 0;
            std::printf ("%s: wavetable wav %zu bytes, header %s\n", name.c_str(), wav.size(), good ? "ok" : "BAD"); if (! good) ++bad;
            std::ofstream("/tmp/test_wavetable_" + name + ".wav", std::ios::binary).write ((const char*) wav.data(), (std::streamsize) wav.size());
        }

        // speed: 5 s of audio at the worst case (note high, full distortion)
        mw::Voice w (48000); w.setBank (bank.data()); w.setSpeed (3); w.setVolume (0.7); w.setDistortion (1); w.noteOn (880, 0, true);
        std::vector<float> buf (512); auto t1 = std::chrono::steady_clock::now();
        for (int i = 0; i < 48000 * 5 / 512; ++i) w.render (buf.data(), 512);
        std::printf ("%s: 5 s of audio rendered in %.0f ms\n", name.c_str(), std::chrono::duration<double, std::milli> (std::chrono::steady_clock::now() - t1).count());
    }
    return bad;
}
