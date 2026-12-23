// Microwave synth engine: laser slicing, wavetable bank building and the bass voice.
// Plain C++17, no JUCE dependency. A line-for-line port of the web version's DOM-free core,
// so the plugin sounds like the page does.
#pragma once
#include <algorithm>
#include <cctype>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <cstdlib>
#include <vector>

#ifndef M_PI
 #define M_PI 3.14159265358979323846
#endif

namespace mw
{
constexpr int TABLE_SIZE = 2048;
constexpr int BINS       = 512;   // samples along the object's height
constexpr int FRAMES     = 144;   // tables per turntable revolution
constexpr int LEVELS     = 7;
constexpr int LEVEL_CAPS[LEVELS] = { 256, 128, 64, 32, 16, 8, 4 };   // band-limited copies, by highest harmonic

//==============================================================================
struct Accel { int K = 256; std::vector<int> off, ids; };

struct Mesh
{
    std::vector<float> tri;   // 9 floats per triangle, stood on the turntable and scaled into a unit box
    int F = 0;
    float R = 0, H = 0;
    Accel accel;
};

// Read a binary or ASCII STL into 9 floats per triangle. Returns false and sets err on a bad file.
bool parseSTL (const uint8_t* data, size_t size, std::vector<float>& out, const char*& err);

// A wavetable file: mono 32-bit float WAV, one 2048-sample cycle per frame, with the "clm " chunk that Serum, Surge and
// Vital read to learn the frame size. frames points at numFrames * frameSize samples.
std::vector<uint8_t> makeWavetableWav (const float* frames, int numFrames, int frameSize, int sampleRate, const std::string& name);

// Stand the object on the turntable: chosen axis up ('x','y' or 'z'), centred on the spin axis, scaled to fit a unit size.
Mesh orient (const float* raw, int numFloats, char up);

// One laser profile: distance along the laser direction at each height bin, or -infinity where the sheet hits nothing.
void sliceProfile (const Mesh& m, double alpha, float* out);

// Turn one laser profile into one cycle of waveform, as LEVELS band-limited copies (loop seam is the inverted mirror).
// Returns false if there is no usable line. out must hold LEVELS * TABLE_SIZE floats.
bool buildLevels (const float* prof, int minPts, float* out);

// The complete bank: FRAMES tables per revolution, layout bank[(frame * LEVELS + level) * TABLE_SIZE + j].
// progress (0..1) is reported every few frames; return false from it to cancel. Returns an empty vector if cancelled
// or if the laser never hit anything.
std::vector<float> buildBank (const Mesh& m, const std::function<bool (float)>& progress);

//==============================================================================
// Mono bass voice. The turntable angle scrubs through the bank, sample-accurately; distortion runs at 4x oversampling
// and is decimated with a windowed-sinc filter.
class Voice
{
public:
    explicit Voice (double sampleRate);

    void setBank (const float* b) { bank = b; have = false; }
    void setSpeed (double revsPerSecond) { speed = revsPerSecond; }
    void setRun (bool r) { run = r ? 1 : 0; }
    void chaseTo (double phase) { pt = phase; chase = true; }     // glide the turntable to a dial position
    void jumpTo (double phase) { spin = phase - std::floor (phase); chase = false; }
    void setVolume (double v) { vol = v; }
    void setDistortion (double d) { dist = d; }
    void gateOff() { gate = 0; }
    void noteOn (double freq, double glideSeconds, bool retrigger)
    {
        gate = 1; tfreq = freq; glide = glideSeconds;
        if (retrigger) { retrig = true; pfreq = freq; }       // dip to silence, then jump pitch and restart
        else if (glideSeconds <= 0) this->freq = freq;
    }
    double getSpin() const { return spin; }

    void render (float* out, int n);          // any n; internally in chunks of up to 128

private:
    void chunk (float* out, int n);

    double sr; int N = TABLE_SIZE, OS = 4;
    const float* bank = nullptr;
    std::vector<float> tab, tabP;
    double spin = 0, speed = 0.125; int run = 1;
    double sp = 0.125, pt = 0; bool chase = false, have = false;
    double ph = 0, freq = 110, tfreq = 110, pfreq = 110, glide = 0;
    int gate = 0; double env = 0; bool retrig = false;
    double vol = 0.5, vs = 0, dist = 0, ds = 0;
    double dcx = 0, dcy = 0, lp = 0;
    double COMP[5] = { 1, 0.5, 0.31, 0.41, 0.395 };            // loudness make-up at distortion 0, .25, .5, .75, 1 (measured)
    static constexpr int T = 80;
    float taps[T]; float hist[2 * T]; int hi = 0;
};

//==============================================================================
// ---------------------------------------------------------------- implementation
namespace detail
{
inline void fft (double* re, double* im, int n, bool inverse)
{
    for (int i = 1, j = 0; i < n; ++i)
    {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) { std::swap (re[i], re[j]); std::swap (im[i], im[j]); }
    }
    for (int len = 2; len <= n; len <<= 1)
    {
        const double ang = 2 * M_PI / len * (inverse ? 1 : -1);
        const double wr = std::cos (ang), wi = std::sin (ang);
        const int half = len >> 1;
        for (int i = 0; i < n; i += len)
        {
            double cr = 1, ci = 0;
            for (int k = 0; k < half; ++k)
            {
                const int a = i + k, b = a + half;
                const double xr = re[b] * cr - im[b] * ci, xi = re[b] * ci + im[b] * cr;
                re[b] = re[a] - xr; im[b] = im[a] - xi; re[a] += xr; im[a] += xi;
                const double t = cr * wr - ci * wi; ci = cr * wi + ci * wr; cr = t;
            }
        }
    }
    if (inverse) for (int i = 0; i < n; ++i) { re[i] /= n; im[i] /= n; }
}

// Speed-up index: the laser sheet is a plane through the spin axis, so it can only touch triangles whose angle
// around the axis overlaps the sheet's. Triangles go into K angular buckets (angle mod pi).
inline Accel buildAccel (const float* tri, int F, int K = 256)
{
    const double PI = M_PI, w = PI / K;
    auto crosses = [&] (int i, double a)
    {
        const double nx = -std::sin (a), ny = std::cos (a);
        const bool s0 = (double) tri[i] * nx + (double) tri[i + 1] * ny > 0;
        const bool s1 = (double) tri[i + 3] * nx + (double) tri[i + 4] * ny > 0;
        const bool s2 = (double) tri[i + 6] * nx + (double) tri[i + 7] * ny > 0;
        return ! (s0 == s1 && s1 == s2);
    };
    auto visit = [&] (int f, auto&& cb)
    {
        const int i = f * 9;
        double crit[3];
        for (int v = 0; v < 3; ++v)
        {
            const double th = std::atan2 ((double) tri[i + v * 3 + 1], (double) tri[i + v * 3]);
            crit[v] = th - std::floor (th / PI) * PI;
        }
        std::sort (crit, crit + 3);
        for (int arc = 0; arc < 3; ++arc)
        {
            const double lo = crit[arc], hi = arc < 2 ? crit[arc + 1] : crit[0] + PI;
            if (! crosses (i, (lo + hi) / 2)) continue;
            const double a = lo - 1e-6, b = hi + 1e-6;
            if (b <= PI)
            {
                for (int k = std::max (0, (int) std::floor (a / w)); k <= std::min (K - 1, (int) std::floor (b / w)); ++k) cb (k);
            }
            else
            {
                for (int k = std::max (0, (int) std::floor (a / w)); k < K; ++k) cb (k);
                for (int k = 0; k <= std::min (K - 1, (int) std::floor ((b - PI) / w)); ++k) cb (k);
            }
        }
    };
    Accel acc; acc.K = K; acc.off.assign (K + 1, 0);
    for (int f = 0; f < F; ++f) visit (f, [&] (int k) { acc.off[k + 1]++; });
    for (int k = 0; k < K; ++k) acc.off[k + 1] += acc.off[k];
    acc.ids.assign (acc.off[K], 0);
    std::vector<int> fill (acc.off.begin(), acc.off.end() - 1);
    for (int f = 0; f < F; ++f) visit (f, [&] (int k) { acc.ids[fill[k]++] = f; });
    return acc;
}
} // namespace detail


inline bool parseSTL (const uint8_t* d, size_t size, std::vector<float>& out, const char*& err)
{
    out.clear();
    if (size >= 84)
    {
        uint32_t n; std::memcpy (&n, d + 80, 4);                  // little-endian on every platform we build for
        if (n > 0 && 84 + (size_t) n * 50 == size)
        {
            out.resize ((size_t) n * 9);
            for (size_t f = 0, p = 84; f < n; ++f, p += 50) std::memcpy (&out[f * 9], d + p + 12, 36);
            return true;
        }
    }
    const std::string text ((const char*) d, size);
    const auto lower = [] (std::string s) { for (auto& c : s) c = (char) std::tolower ((unsigned char) c); return s; };
    if (lower (text.substr (0, 256)).find ("solid") == std::string::npos && lower (text.substr (0, 1024)).find ("facet") == std::string::npos)
    { err = "NOT A VALID STL"; return false; }
    size_t pos = 0;
    while ((pos = text.find ("vertex", pos)) != std::string::npos)
    {
        const char* s = text.c_str() + pos + 6; char* end = nullptr;
        for (int k = 0; k < 3; ++k) { const double v = std::strtod (s, &end); if (end == s) { err = "DAMAGED STL"; out.clear(); return false; } out.push_back ((float) v); s = end; }
        pos += 6;
    }
    if (out.size() < 9 || out.size() % 9) { err = out.empty() ? "EMPTY MESH" : "DAMAGED STL"; out.clear(); return false; }
    return true;
}

inline std::vector<uint8_t> makeWavetableWav (const float* frames, int numFrames, int frameSize, int sampleRate, const std::string& name)
{
    std::vector<uint8_t> w;
    auto u32 = [&] (uint32_t v) { for (int i = 0; i < 4; ++i) w.push_back ((uint8_t) (v >> (8 * i))); };
    auto u16 = [&] (uint16_t v) { w.push_back ((uint8_t) v); w.push_back ((uint8_t) (v >> 8)); };
    auto tag = [&] (const char* t) { for (int i = 0; i < 4; ++i) w.push_back ((uint8_t) t[i]); };
    std::string clm = "<!>" + std::to_string (frameSize) + " 10000000 " + name;
    for (auto& c : clm) if ((unsigned char) c > 126 || (unsigned char) c < 32) c = '_';
    if (clm.size() % 2) clm.push_back (' ');
    const uint32_t samples = (uint32_t) (numFrames * frameSize), dataBytes = samples * 4;
    tag ("RIFF"); u32 (4 + (8 + 16) + (8 + 4) + (8 + (uint32_t) clm.size()) + (8 + dataBytes)); tag ("WAVE");
    tag ("fmt "); u32 (16); u16 (3); u16 (1); u32 ((uint32_t) sampleRate); u32 ((uint32_t) sampleRate * 4); u16 (4); u16 (32);   // IEEE float, mono
    tag ("fact"); u32 (4); u32 (samples);
    tag ("clm "); u32 ((uint32_t) clm.size()); w.insert (w.end(), clm.begin(), clm.end());
    tag ("data"); u32 (dataBytes);
    const size_t at = w.size(); w.resize (at + dataBytes);
    for (uint32_t i = 0; i < samples; ++i) { uint32_t b; std::memcpy (&b, &frames[i], 4); for (int k = 0; k < 4; ++k) w[at + i * 4 + (size_t) k] = (uint8_t) (b >> (8 * k)); }
    return w;
}

inline Mesh orient (const float* raw, int numFloats, char up)
{
    Mesh m; m.F = numFloats / 9;
    std::vector<float> t ((size_t) numFloats);
    for (int i = 0; i + 2 < numFloats; i += 3)
    {
        const float x = raw[i], y = raw[i + 1], z = raw[i + 2];
        if (up == 'y')      { t[i] = x;  t[i + 1] = -z; t[i + 2] = y; }
        else if (up == 'x') { t[i] = -z; t[i + 1] = y;  t[i + 2] = x; }
        else                { t[i] = x;  t[i + 1] = y;  t[i + 2] = z; }
    }
    double x0 = 1e300, x1 = -1e300, y0 = 1e300, y1 = -1e300, z0 = 1e300, z1 = -1e300;
    for (int i = 0; i < numFloats; i += 3)
    {
        x0 = std::min (x0, (double) t[i]);     x1 = std::max (x1, (double) t[i]);
        y0 = std::min (y0, (double) t[i + 1]); y1 = std::max (y1, (double) t[i + 1]);
        z0 = std::min (z0, (double) t[i + 2]); z1 = std::max (z1, (double) t[i + 2]);
    }
    const double cx = (x0 + x1) / 2, cy = (y0 + y1) / 2;
    double R = 0;
    for (int i = 0; i < numFloats; i += 3) R = std::max (R, std::hypot (t[i] - cx, t[i + 1] - cy));
    const double s = 1 / std::max ({ z1 - z0, 2 * R, 1e-9 });
    for (int i = 0; i < numFloats; i += 3)
    {
        t[i] = (float) ((t[i] - cx) * s); t[i + 1] = (float) ((t[i + 1] - cy) * s); t[i + 2] = (float) ((t[i + 2] - z0) * s);
    }
    m.R = (float) (R * s); m.H = (float) ((z1 - z0) * s);
    m.tri = std::move (t);
    m.accel = detail::buildAccel (m.tri.data(), m.F);
    return m;
}

inline void sliceProfile (const Mesh& m, double alpha, float* out)
{
    const float* tri = m.tri.data();
    const int B = BINS;
    for (int k = 0; k < B; ++k) out[k] = -std::numeric_limits<float>::infinity();
    const double nx = -std::sin (alpha), ny = std::cos (alpha), ux = std::cos (alpha), uy = std::sin (alpha), sc = (B - 1) / (double) m.H;
    const double PI = M_PI;
    const double a0 = alpha - std::floor (alpha / PI) * PI;
    const int bkt = std::min (m.accel.K - 1, (int) std::floor (a0 / PI * m.accel.K));
    const int q0 = m.accel.off[bkt], q1 = m.accel.off[bkt + 1];
    double pu0 = 0, pz0 = 0, pu1 = 0, pz1 = 0;
    for (int q = q0; q < q1; ++q)
    {
        const int i = m.accel.ids[q] * 9;
        const double d0 = (double) tri[i] * nx + (double) tri[i + 1] * ny;
        const double d1 = (double) tri[i + 3] * nx + (double) tri[i + 4] * ny;
        const double d2 = (double) tri[i + 6] * nx + (double) tri[i + 7] * ny;
        const bool s0 = d0 > 0, s1 = d1 > 0, s2 = d2 > 0;
        if (s0 == s1 && s1 == s2) continue;
        int c = 0;
        for (int e = 0; e < 3; ++e)
        {
            const int a = e, b = (e + 1) % 3;
            const double da = e == 0 ? d0 : e == 1 ? d1 : d2, db = e == 0 ? d1 : e == 1 ? d2 : d0;
            if ((da > 0) == (db > 0)) continue;
            const double t = da / (da - db);
            const int ia = i + a * 3, ib = i + b * 3;
            const double x = tri[ia] + t * (tri[ib] - tri[ia]), y = tri[ia + 1] + t * (tri[ib + 1] - tri[ia + 1]), z = tri[ia + 2] + t * (tri[ib + 2] - tri[ia + 2]);
            if (c == 0) { pu0 = x * ux + y * uy; pz0 = z; } else { pu1 = x * ux + y * uy; pz1 = z; }
            ++c;
        }
        double k0 = pz0 * sc, k1 = pz1 * sc, u0 = pu0, u1 = pu1;
        if (k0 > k1) { std::swap (k0, k1); std::swap (u0, u1); }
        const double a = std::ceil (k0), b = std::floor (k1);
        if (a > b)
        {
            const int k = (int) std::floor ((k0 + k1) / 2 + 0.5);      // Math.round
            const double mm = u0 > u1 ? u0 : u1;
            if (k >= 0 && k < B && mm > (double) out[k]) out[k] = (float) mm;
            continue;
        }
        const double du = k1 > k0 ? (u1 - u0) / (k1 - k0) : 0;
        for (int k = (int) a; k <= (int) b; ++k)
        {
            if (k < 0 || k >= B) continue;
            const double u = u0 + du * (k - k0);
            if (u > (double) out[k]) out[k] = (float) u;
        }
    }
}

inline bool buildLevels (const float* prof, int minPts, float* out)
{
    const int Lb = BINS, N = TABLE_SIZE;
    auto valid = [&] (int i) { return prof[i] > -1e30f; };
    int a = -1, b = -1, cnt = 0;
    for (int i = 0; i < Lb; ++i) if (valid (i)) { if (a < 0) a = i; b = i; ++cnt; }
    if (cnt < minPts || b - a < 3) return false;

    const int n = b - a + 1;
    std::vector<double> seg ((size_t) n);                      // profile with gaps filled in
    int prev = a; seg[0] = prof[a];
    for (int i = a + 1; i <= b; ++i)
    {
        if (! valid (i)) continue;
        const double p0 = prof[prev], p1 = prof[i];
        for (int j = prev + 1; j < i; ++j) seg[j - a] = p0 + (p1 - p0) * (j - prev) / (i - prev);
        seg[i - a] = p1; prev = i;
    }
    const double e0 = seg[0], e1 = seg[n - 1];                  // ends must sit at zero for the flipped half to join smoothly
    for (int i = 0; i < n; ++i) seg[i] -= e0 + (e1 - e0) * i / (n - 1);
    const int len = 2 * (n - 1);
    std::vector<double> src ((size_t) len, 0.0);
    for (int i = 0; i < n; ++i) src[i] = seg[i];
    for (int i = 1; i <= n - 2; ++i) src[n - 1 + i] = -seg[n - 1 - i];

    std::vector<double> re (N), im (N, 0.0), tr (N), ti (N);
    for (int j = 0; j < N; ++j)                                 // resample to the fixed table length: this pins the pitch
    {
        const double t = (double) j * len / N; const int i0 = (int) std::floor (t); const double f = t - i0;
        int i1 = i0 + 1; if (i1 >= len) i1 -= len;
        re[j] = src[i0] * (1 - f) + src[i1] * f;
    }
    detail::fft (re.data(), im.data(), N, false);

    double scale = 1;
    for (int l = 0; l < LEVELS; ++l)
    {
        const int H = std::min (LEVEL_CAPS[l], N / 2 - 1);
        tr = re; ti = im;
        tr[0] = 0; ti[0] = 0;
        for (int k = H + 1; k <= N - H - 1; ++k) { tr[k] = 0; ti[k] = 0; }
        detail::fft (tr.data(), ti.data(), N, true);
        if (l == 0)                                              // loudness comes from the fullest copy, so all copies stay in step
        {
            double peak = 1e-12, ss = 0;
            for (int j = 0; j < N; ++j) { peak = std::max (peak, std::abs (tr[j])); ss += tr[j] * tr[j]; }
            const double rms = std::sqrt (ss / N);
            if (rms < 1e-9) return false;
            scale = std::min (0.25 / rms, 0.95 / peak);
        }
        for (int j = 0; j < N; ++j) out[l * N + j] = (float) (tr[j] * scale);
    }
    return true;
}

inline std::vector<float> buildBank (const Mesh& m, const std::function<bool (float)>& progress)
{
    const size_t per = (size_t) LEVELS * TABLE_SIZE;
    std::vector<float> out (FRAMES * per);
    std::vector<uint8_t> ok (FRAMES, 0);
    std::vector<float> p (BINS);
    for (int f = 0; f < FRAMES; ++f)
    {
        sliceProfile (m, -2 * M_PI * f / FRAMES, p.data());
        if (buildLevels (p.data(), 16, out.data() + f * per)) ok[f] = 1;
        if (f % 4 == 3 && progress && ! progress ((float) f / FRAMES)) return {};
    }
    bool any = false; for (auto v : ok) any = any || v;
    if (! any) return {};
    for (int f = 0; f < FRAMES; ++f)                             // angles where the laser saw nothing reuse the nearest earlier angle
    {
        if (ok[f]) continue;
        int s = f; while (! ok[s]) s = (s - 1 + FRAMES) % FRAMES;
        std::memcpy (out.data() + f * per, out.data() + s * per, per * sizeof (float));
    }
    return out;
}

//==============================================================================
inline Voice::Voice (double sampleRate) : sr (sampleRate), tab (TABLE_SIZE, 0.f), tabP (TABLE_SIZE, 0.f)
{
    const double fc = 20000.0 / (sr * OS);                        // low-pass for the 4x -> 1x step, cutoff 20 kHz
    double sum = 0;
    for (int k = 0; k < T; ++k)
    {
        const double m = k - (T - 1) / 2.0;
        const double sinc = m == 0 ? 2 * fc : std::sin (2 * M_PI * fc * m) / (M_PI * m);
        const double w = 0.42 - 0.5 * std::cos (2 * M_PI * k / (T - 1)) + 0.08 * std::cos (4 * M_PI * k / (T - 1));
        taps[k] = (float) (sinc * w); sum += (double) taps[k];
    }
    for (int k = 0; k < T; ++k) taps[k] = (float) ((double) taps[k] / sum);
    std::memset (hist, 0, sizeof (hist));
}

inline void Voice::render (float* out, int n)
{
    for (int off = 0; off < n; off += 128) chunk (out + off, std::min (128, n - off));
}

inline void Voice::chunk (float* out, int n)
{
    if (! bank) { std::fill (out, out + n, 0.f); return; }
    sp += (speed - sp) * 0.2;                                     // speed changes are eased, never stepped
    const double adv = run ? sp * n / sr : 0;
    spin += adv; spin -= std::floor (spin);
    if (chase)                                                    // a jump of the dial is glided to over about 12 ms
    {
        pt += adv; pt -= std::floor (pt);
        double df = pt - spin; df -= std::round (df);
        if (std::abs (df) < 2e-5) { spin = pt; chase = false; } else spin += df * (1 - std::exp (-n / (sr * 0.012)));
        spin -= std::floor (spin);
    }
    if (env < 1e-5 && ! gate && ! retrig) { env = 0; have = false; std::fill (out, out + n, 0.f); return; }

    // morph between the two bank frames either side of the turntable angle
    const double fpos = spin * FRAMES; const int fl = (int) std::floor (fpos); const double fr = fpos - fl;
    const int i0 = fl % FRAMES, i1 = (i0 + 1) % FRAMES;
    const double f0 = freq;
    double f1 = f0;
    if (! retrig) f1 = glide > 0 ? tfreq + (f0 - tfreq) * std::exp (-n / (sr * glide)) : tfreq;
    const int allowed = (int) std::floor (0.45 * sr * OS / std::max ({ f0, f1, 1.0 }));
    int lv = LEVELS - 1;
    for (int l = 0; l < LEVELS; ++l) if (LEVEL_CAPS[l] <= allowed) { lv = l; break; }
    std::swap (tab, tabP);                                        // keep last block's table so this block can fade from it
    float* tb = tab.data(); float* tp = tabP.data();
    const float* A = bank + ((size_t) i0 * LEVELS + lv) * N; const float* Bo = bank + ((size_t) i1 * LEVELS + lv) * N;
    for (int j = 0; j < N; ++j) { const double a = A[j]; tb[j] = (float) (a + ((double) Bo[j] - a) * fr); }
    if (! have) { std::memcpy (tp, tb, sizeof (float) * N); have = true; }

    // distortion: drive, asymmetry (even harmonics), fold amount, loudness make-up, tone
    ds += (dist - ds) * 0.12;
    const double d = ds, drive = 1 + 20 * d * d, bias = 0.35 * d;
    const double fold = std::min (1.0, std::max (0.0, (d - 0.45) / 0.55));
    const double di = std::min (3.999, d * 4); const int ci = (int) std::floor (di);
    const double comp = COMP[ci] + (COMP[ci + 1] - COMP[ci]) * (di - ci);
    const double lpA = 1 - std::exp (-2 * M_PI * (14000 - 10000 * d) / sr);
    const double atk = 1 - std::exp (-1 / (sr * 0.004)), rel = 1 - std::exp (-1 / (sr * 0.09)), fast = 1 - std::exp (-1 / (sr * 0.0015));
    int h = hi; double phase = ph, e = env, f = f0;
    const double df = (f1 - f0) / n, vt = vol * vol;
    for (int j = 0; j < n; ++j)
    {
        if (retrig)
        {
            e += (0 - e) * fast;
            if (e < 0.01) { e = 0; retrig = false; f = pfreq; freq = f; tfreq = f; phase = 0; }
        }
        else e += ((gate ? 1 : 0) - e) * (gate ? atk : rel);
        const double inc = f / (sr * OS), xf = (double) (j + 1) / n;
        for (int q = 0; q < OS; ++q)
        {
            const double x = phase * N; const int k0 = (int) x; const double w = x - k0; const int k1 = (k0 + 1) & (N - 1);
            const double sA = (double) tp[k0] + ((double) tp[k1] - tp[k0]) * w, sB = (double) tb[k0] + ((double) tb[k1] - tb[k0]) * w;
            const double s = sA + (sB - sA) * xf;                 // fade from last block's waveform to this one's: no steps between blocks
            const double y = s * drive + bias, t = std::tanh (y);
            const double z = fold > 0 ? t + (std::sin (y * 1.8) - t) * fold : t;
            hist[h] = (float) z; hist[h + T] = (float) z; ++h; if (h == T) h = 0;
            phase += inc; if (phase >= 1) phase -= 1;
        }
        double acc = 0;
        for (int k = 0; k < T; ++k) acc += (double) hist[h + k] * (double) taps[k];
        const double yd = acc - dcx + 0.9995 * dcy; dcx = acc; dcy = yd;   // remove the DC the bias adds
        lp += lpA * (yd - lp);
        vs += (vt - vs) * 0.0012;
        out[j] = (float) std::tanh (lp * comp * e * vs * 1.5);
        f += df;
    }
    hi = h; ph = phase; env = e; freq = retrig ? f0 : f;
}
} // namespace mw
