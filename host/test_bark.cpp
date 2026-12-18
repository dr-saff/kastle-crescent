// Host tests for dsp/bark.hpp. Build: scripts/host_test.sh
#include "../dsp/bark.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

static int g_fail = 0;
#define CHECK(c, ...)                                        \
    do                                                       \
    {                                                        \
        if (!(c))                                            \
        {                                                    \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            std::printf(__VA_ARGS__);                        \
            std::printf("\n");                               \
            ++g_fail;                                        \
        }                                                    \
    } while (0)

static constexpr float kSr = 44000.0f;
static constexpr size_t kBlock = 48;

struct Stats
{
    double rms_l = 0, rms_r = 0, mean_l = 0;
    int peak = 0;
};

template <class F>
static Stats Run(kc::Bark &b, size_t frames, F f, size_t measure, std::vector<int16_t> *rec = nullptr)
{
    Stats s;
    size_t n = 0;
    int16_t il[kBlock], ir[kBlock], ol[kBlock], orr[kBlock];
    for (size_t pos = 0; pos < frames; pos += kBlock)
    {
        for (size_t i = 0; i < kBlock; ++i)
            il[i] = ir[i] = (int16_t)f(pos + i);
        b.ApplyPending();
        b.Process(il, ir, ol, orr, kBlock);
        for (size_t i = 0; i < kBlock; ++i)
        {
            if (rec)
                rec->push_back(ol[i]);
            if (pos + i + measure >= frames)
            {
                s.rms_l += (double)ol[i] * ol[i];
                s.rms_r += (double)orr[i] * orr[i];
                s.mean_l += ol[i];
                ++n;
            }
            s.peak = std::max(s.peak, std::max(std::abs((int)ol[i]), std::abs((int)orr[i])));
        }
    }
    s.rms_l = std::sqrt(s.rms_l / n);
    s.rms_r = std::sqrt(s.rms_r / n);
    s.mean_l /= n;
    return s;
}

static int Sine(size_t i, float hz, float amp) { return (int)(amp * 32767.0f * std::sin(6.2831853f * hz * i / kSr)); }

// magnitude of one frequency (Goertzel-ish DFT bin)
static double Bin(const std::vector<int16_t> &v, size_t start, size_t len, float hz)
{
    double re = 0, im = 0;
    for (size_t i = 0; i < len; ++i)
    {
        re += v[start + i] * std::cos(6.2831853 * hz * i / kSr);
        im += v[start + i] * std::sin(6.2831853 * hz * i / kSr);
    }
    return std::sqrt(re * re + im * im) * 2.0 / len;
}

int main()
{
    static kc::Bark b;
    using C = kc::Bark::Controls;
    const char *names[] = {"S-CURVE", "HARD", "FOLD", "TRI", "SHRED", "CRUSH", "DRYAD"};

    // the shapers: odd (no bias), bounded, near-unity at small signals with drive 0
    b.Init(kSr);
    for (int m = 0; m < kc::Bark::kModes; ++m)
    {
        C c;
        c.mode = (uint8_t)m;
        c.drive = 0.0f;
        b.SetControls(c);
        b.ApplyPending();
        b.Clear();
        for (int x = -32767; x <= 32767; x += 97)
        {
            const int y = b.ShapeForTest(0, x);
            CHECK(y >= -32767 && y <= 32767, "%s bound at %d: %d", names[m], x, y);
            if (m != kc::Bark::DRYAD)  // DRYAD carries a level-dependent sag state
                CHECK(std::abs(y + b.ShapeForTest(0, -x)) <= 2, "%s odd at %d", names[m], x);
        }
        if (m != kc::Bark::CRUSH)
        {
            const int y = b.ShapeForTest(0, 1000);
            CHECK(std::abs(y - 1000) < 40, "%s small-signal gain: 1000 -> %d", names[m], y);
        }
    }

    // every mode: silence in -> silence out; a sine stays bounded; drive adds harmonics; bias makes even ones
    for (int m = 0; m < kc::Bark::kModes; ++m)
    {
        b.Init(kSr);
        C c;
        c.mode = (uint8_t)m;
        c.drive = 0.8f;
        c.bias = 0.5f;
        b.SetControls(c);
        Stats s = Run(b, 8800, [](size_t) { return 0; }, 4400);
        CHECK(s.peak == 0, "%s: silence -> %d", names[m], s.peak);

        std::vector<int16_t> clean, driven, biased;
        c.bias = 0.0f;
        c.drive = 0.0f;
        b.Init(kSr);
        b.SetControls(c);
        Run(b, 22000, [](size_t i) { return Sine(i, 220.0f, 0.5f); }, 1, &clean);
        c.drive = m == kc::Bark::CRUSH ? 0.9f : 0.7f;
        b.Init(kSr);
        b.SetControls(c);
        Run(b, 22000, [](size_t i) { return Sine(i, 220.0f, 0.5f); }, 1, &driven);
        c.bias = 0.6f;
        c.spread = 0.0f;
        c.drive = 0.25f;  // moderate drive: at full drive the sine is nearly a square and a bias barely shows
        b.Init(kSr);
        b.SetControls(c);
        Stats sb = Run(b, 22000, [](size_t i) { return Sine(i, 220.0f, 0.5f); }, 11000, &biased);
        const size_t st = 11000, len = 8800;  // 44 periods
        const double h1c = Bin(clean, st, len, 220), h3c = Bin(clean, st, len, 660);
        const double h1d = Bin(driven, st, len, 220), h3d = Bin(driven, st, len, 660) + Bin(driven, st, len, 1100);
        const double h2b = Bin(biased, st, len, 440), h2d = Bin(clean, st, len, 440);
        CHECK(h3c < h1c * 0.02, "%s clean: h3/h1 %.3f", names[m], h3c / h1c);
        CHECK(h3d > h1d * 0.05, "%s driven: (h3+h5)/h1 %.3f", names[m], h3d / h1d);
        if (m != kc::Bark::CRUSH)  // the crush bias only shifts the quantiser grid
            CHECK(h2b > h2d + 300, "%s bias: h2 %.0f vs %.0f", names[m], h2b, h2d);
        CHECK(std::fabs(sb.mean_l) < 200, "%s bias: DC %.0f", names[m], sb.mean_l);
        // automatic gain compensation: wet level close to the input level (0.5 sine: rms 11585)
        const double in_rms = 0.5 * 32767 / std::sqrt(2.0);
        double rd = 0;
        for (size_t i = st; i < st + len; ++i)
            rd += (double)driven[i] * driven[i];
        rd = std::sqrt(rd / len);
        CHECK(rd < in_rms * 1.35 && rd > in_rms * 0.5, "%s AGC: driven rms %.0f (in %.0f)", names[m], rd, in_rms);
        std::printf("  %-8s h3/h1 %.2f, h2 %5.0f, rms %5.0f, gain %.2f\n", names[m], h3d / h1d, h2b, rd, (double)b.Gain());
    }

    // spread: with bias, spread 0 = same bias on both channels (L == R), spread 1 = opposed (L != R)
    {
        b.Init(kSr);
        C c;
        c.mode = kc::Bark::SCURVE;
        c.drive = 0.5f;
        c.bias = 0.8f;
        c.spread = 0.0f;
        b.SetControls(c);
        Stats s0 = Run(b, 8800, [](size_t i) { return Sine(i, 220.0f, 0.5f); }, 4400);
        int16_t il[48], ol[48], orr[48];
        int diff0 = 0, diff1 = 0;
        for (int i = 0; i < 48; ++i)
            il[i] = (int16_t)Sine(i, 220.0f, 0.5f);
        b.Process(il, il, ol, orr, 48);
        for (int i = 0; i < 48; ++i)
            diff0 = std::max(diff0, std::abs(ol[i] - orr[i]));
        c.spread = 1.0f;
        while (!b.SetControls(c))
            b.ApplyPending();
        b.ApplyPending();
        b.Process(il, il, ol, orr, 48);
        for (int i = 0; i < 48; ++i)
            diff1 = std::max(diff1, std::abs(ol[i] - orr[i]));
        CHECK(diff0 == 0 && diff1 > 1000, "spread: L-R %d (spread 0) / %d (spread 1)", diff0, diff1);
        (void)s0;
    }

    // tone: LP darkens (less 5 kHz), HP removes lows (less 100 Hz)
    {
        auto level = [&](float tone, float hz) {
            b.Init(kSr);
            C c;
            c.mode = kc::Bark::HARD;
            c.drive = 0.0f;
            c.tone = tone;
            b.SetControls(c);
            std::vector<int16_t> r;
            Run(b, 22000, [hz](size_t i) { return Sine(i, hz, 0.3f); }, 1, &r);
            return Bin(r, 11000, 8800, hz);
        };
        const double flat5k = level(0.5f, 5000), dark5k = level(0.0f, 5000);
        const double flat100 = level(0.5f, 100), hp100 = level(1.0f, 100);
        CHECK(dark5k < flat5k * 0.2, "tone LP: 5 kHz %.0f vs %.0f", dark5k, flat5k);
        CHECK(hp100 < flat100 * 0.1, "tone HP: 100 Hz %.0f vs %.0f", hp100, flat100);
    }

    // rate reducer: at 80 % TIME a 5 kHz sine aliases (energy leaves 5 kHz); off from CCW to noon
    {
        auto at = [&](float rate) {
            b.Init(kSr);
            C c;
            c.mode = kc::Bark::HARD;
            c.drive = 0.0f;
            c.rate = rate;
            b.SetControls(c);
            std::vector<int16_t> r;
            Run(b, 22000, [](size_t i) { return Sine(i, 5000, 0.3f); }, 1, &r);
            return Bin(r, 11000, 8800, 5000);
        };
        const double off = at(0.0f), noon = at(0.5f), on = at(0.8f);
        CHECK(off > 9000 && on < off * 0.3, "rate: 5 kHz %.0f (off) vs %.0f (0.8)", off, on);
        CHECK(std::fabs(noon - off) < off * 0.02, "rate: noon must be clean, %.0f vs %.0f", noon, off);
    }

    // aliasing: HARD at high drive on a 7 kHz sine. The 5th harmonic (35 kHz) folds to 9 kHz; 2x oversampling
    // must keep it well below the fundamental (rate reducer off). With the reducer on it is not oversampled.
    {
        auto alias_db = [&](float rate) {
            b.Init(kSr);
            C c;
            c.mode = kc::Bark::HARD;
            c.drive = 0.6f;
            c.rate = rate;
            b.SetControls(c);
            std::vector<int16_t> r;
            Run(b, 22000, [](size_t i) { return Sine(i, 7000, 0.5f); }, 1, &r);
            return 20.0 * std::log10(Bin(r, 11000, 8800, 9000) / Bin(r, 11000, 8800, 7000));
        };
        const double os = alias_db(0.5f);  // noon: reducer off, oversampled
        std::printf("  HARD 7 kHz: 9 kHz alias %.1f dB re fundamental\n", os);
        CHECK(os < -24.0, "oversampled alias %.1f dB", os);
    }

    // crush bits: at full AMOUNT only a few levels are left
    {
        b.Init(kSr);
        C c;
        c.mode = kc::Bark::CRUSH;
        c.drive = 1.0f;
        b.SetControls(c);
        b.ApplyPending();
        int distinct = 0, last = 1 << 30;
        for (int x = -32767; x <= 32767; x += 17)
        {
            const int y = b.ShapeForTest(0, x);
            if (y != last)
                ++distinct, last = y;
        }
        CHECK(distinct <= 6, "crush 1-bit-ish: %d levels", distinct);
    }

    // random sweep: bounded, no UB
    {
        srand(3);
        b.Init(kSr);
        for (int k = 0; k < 300; ++k)
        {
            C c;
            auto u = [] { return (float)rand() / (float)RAND_MAX; };
            c.rate = u(), c.bias = u(), c.drive = u(), c.tone = u(), c.spread = u();
            c.mode = (uint8_t)(rand() % kc::Bark::kModes);
            while (!b.SetControls(c))
                b.ApplyPending();
            const int amp = rand() % 32768;
            Run(b, 480, [amp](size_t i) { return (int)((i * 7919u) % 2001u) * amp / 1000 - amp; }, 1);
        }
    }

    if (g_fail)
    {
        std::printf("bark: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("bark: all tests passed\n");
    return 0;
}
