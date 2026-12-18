// Host tests for dsp/cloudy.hpp. Build: scripts/host_test.sh
#include "../dsp/cloudy.hpp"

#include <algorithm>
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
static constexpr size_t kBlock = 48;  // Kastle I2S block
alignas(4) static uint8_t g_mem[kc::Cloudy::kBufBytes];

struct Stats
{
    double rms = 0, dc = 0, side = 0;
    int peak = 0, max_step = 0, zc = 0;
    size_t n = 0;
};

template <class F>
static Stats Run(kc::Cloudy &c, size_t frames, F f, size_t measure, std::vector<int16_t> *rec = nullptr,
                 size_t frame0 = 0, int clock_every = 0)
{
    Stats s;
    int16_t il[kBlock], ir[kBlock], ol[kBlock], orr[kBlock];
    int prev = 0;
    bool have_prev = false;
    for (size_t pos = 0; pos < frames; pos += kBlock)
    {
        for (size_t i = 0; i < kBlock; ++i)
            il[i] = ir[i] = f(frame0 + pos + i);
        if (clock_every && ((pos / kBlock) % clock_every) == 0)
            c.ClockTick();
        c.ApplyPending();
        c.Process(il, ir, ol, orr, kBlock);
        for (size_t i = 0; i < kBlock; ++i)
        {
            if (rec)
            {
                rec->push_back(ol[i]);
                rec->push_back(orr[i]);
            }
            if (pos + i >= frames - measure)
            {
                s.rms += (double)ol[i] * ol[i] + (double)orr[i] * orr[i];
                s.side += std::pow((double)ol[i] - orr[i], 2);
                s.dc += ol[i] + orr[i];
                int a = std::max(std::abs(ol[i]), std::abs(orr[i]));
                s.peak = std::max(a, s.peak);
                if (have_prev)
                {
                    s.max_step = std::max(s.max_step, std::abs(ol[i] - prev));
                    s.zc += (ol[i] >= 0) != (prev >= 0);
                }
                prev = ol[i];
                have_prev = true;
                ++s.n;
            }
        }
    }
    s.rms = std::sqrt(s.rms / (2.0 * s.n));
    s.side = std::sqrt(s.side / s.n);
    s.dc /= 2.0 * s.n;
    return s;
}

static int16_t Sine(size_t i) { return (int16_t)(12000.0 * std::sin(2.0 * M_PI * 220.0 * i / kSr)); }
static int16_t Silence(size_t) { return 0; }
static int16_t Noise(size_t i)
{
    uint32_t x = (uint32_t)i * 2654435761u;
    x ^= x >> 15;
    return (int16_t)(((int32_t)(x & 0xFFFF) - 32768) / 3);
}
static int16_t Impulse(size_t i) { return (int16_t)(i < 16 ? 20000 : 0); }

static void Set(kc::Cloudy &c, const kc::Cloudy::Controls &k)
{
    for (int i = 0; i < 4 && !c.SetControls(k); ++i)
        c.ApplyPending();
    c.ApplyPending();
}

static void Settle(kc::Cloudy &c)
{
    for (int i = 0; i < 200 && c.Clearing(); ++i)
        Run(c, kBlock, Silence, kBlock);
}

static size_t PeakAt(const std::vector<int16_t> &rec, size_t from = 0)
{
    size_t best = 0;
    int bv = -1;
    for (size_t i = from; i < rec.size() / 2; ++i)
        if (std::abs(rec[2 * i]) > bv)
            bv = std::abs(rec[2 * i]), best = i;
    return best;
}

int main()
{
    static kc::Cloudy c;
    c.Init(g_mem, kSr);
    const char *names[6] = {"GRANULAR", "GRANULAR LO-FI", "STRETCH", "STRETCH LO-FI", "LOOP DLY", "LOOP DLY LO-FI"};

    // 1. shade -> mode / lofi mapping, and silence in -> silence out
    for (uint8_t sh = 0; sh < 6; ++sh)
    {
        kc::Cloudy::Controls k;
        k.shade = sh;
        k.feedback = 0.8f;
        Set(c, k);
        Settle(c);
        CHECK(c.mode() == sh / 2 && c.lofi() == (sh & 1), "%s mode %d lofi %d", names[sh], c.mode(), c.lofi());
        Stats s = Run(c, 22000, Silence, 11000);
        CHECK(s.peak == 0, "%s silence peak %d", names[sh], s.peak);
    }

    // 2. sine in -> bounded, non-zero, no DC, in every shade
    for (uint8_t sh = 0; sh < 6; ++sh)
    {
        kc::Cloudy::Controls k;
        k.shade = sh;
        k.time = sh < 2 ? 0.2f : 0.6f;       // LO-FI granular holds ~6 s: stay within the 2 s fed here
        k.feedback = sh < 2 ? 0.8f : 0.4f;  // DENSITY in GRANULAR
        Set(c, k);
        Settle(c);
        Stats s = Run(c, 88000, Sine, 44000);
        CHECK(s.rms > 500.0, "%s rms %.1f", names[sh], s.rms);
        CHECK(std::fabs(s.dc) < 400.0, "%s dc %.1f", names[sh], s.dc);
        std::printf("  %-15s rms %7.1f peak %5d dc %6.1f\n", names[sh], s.rms, s.peak, s.dc);
    }

    // 3. max feedback + loud noise stays bounded and doesn't stick to a rail
    for (uint8_t sh = 2; sh < 6; ++sh)
    {
        kc::Cloudy::Controls k;
        k.shade = sh;
        k.feedback = 1.0f;
        k.time = 0.7f;
        k.texture = 0.5f;
        Set(c, k);
        Settle(c);
        Run(c, 44000, Noise, 100);
        Stats s = Run(c, 88000, Silence, 44000);
        CHECK(std::fabs(s.dc) < 2000.0 && s.rms < 25000.0, "%s fb runaway rms %.1f dc %.1f", names[sh], s.rms, s.dc);
    }

    // 4. Clear() zeros the output (after the incremental clear)
    for (uint8_t sh : {0, 2, 4})
    {
        kc::Cloudy::Controls k;
        k.shade = sh;
        k.feedback = sh ? 0.9f : 0.8f;
        Set(c, k);
        Settle(c);
        Run(c, 22000, Sine, 100);
        c.Clear();
        CHECK(c.Clearing(), "%s clearing flag", names[sh]);
        Stats s = Run(c, 44000, Silence, 22000);
        CHECK(s.peak == 0 && !c.Clearing(), "%s after clear peak %d", names[sh], s.peak);
    }

    // 5. LOOP DLY: free (CW half) and synced (CCW half) delay times
    {
        struct Case
        {
            float time, beat;
        } cases[] = {{0.75f, 0.5f}, {0.95f, 0.5f}, {0.0f, 0.2f}, {0.3f, 0.4f}};
        for (auto cs : cases)
        {
            kc::Cloudy::Controls k;
            k.shade = 4;
            k.time = cs.time;
            k.beat_s = cs.beat;
            k.feedback = 0.0f;
            k.stereo = 0.0f;
            Set(c, k);
            c.Clear();
            Settle(c);
            const float max_s = (float)(kc::Cloudy::Capacity(false) - kc::Cloudy::kLoopXfade - 8) / kSr;
            const float want_s = kc::Cloudy::HybridTime(cs.time, cs.beat, 0.015f, max_s);
            const long want = (long)(want_s * kSr) + 4;
            std::vector<int16_t> rec;
            Run(c, (size_t)(want_s * kSr) + 4000, Impulse, 100, &rec);
            long got = (long)PeakAt(rec);
            CHECK(std::labs(got - want) < 8, "loop delay t=%.2f: peak at %ld, want %ld", cs.time, got, want);
        }
        std::printf("  LOOP DLY delay times ok\n");
    }

    // 6. LOOP DLY freeze loops the buffer; release + silence decays to nothing
    {
        kc::Cloudy::Controls k;
        k.shade = 4;
        k.time = 0.4f;
        k.size = 0.3f;
        k.feedback = 0.0f;
        Set(c, k);
        c.Clear();
        Settle(c);
        Run(c, 66000, Sine, 100);
        c.SetFreeze(true);
        Stats f = Run(c, 88000, Silence, 44000);
        CHECK(f.rms > 3000.0, "frozen loop rms %.1f", f.rms);
        CHECK(f.max_step < 2500, "frozen loop seam step %d", f.max_step);
        c.SetFreeze(false);
        Stats u = Run(c, 88000, Silence, 22000);
        CHECK(u.rms < 30.0, "released loop decays, rms %.1f", u.rms);
        std::printf("  LOOP DLY frozen rms %.0f max step %d, released rms %.1f\n", f.rms, f.max_step, u.rms);
    }

    // 7. STRETCH keeps the pitch while frozen (time stretched, not resampled) and splices smoothly
    for (uint8_t sh : {2, 3})
    {
        kc::Cloudy::Controls k;
        k.shade = sh;
        k.time = 0.3f;
        k.size = 0.8f;
        k.feedback = 0.0f;
        k.texture = 0.5f;
        k.stereo = 0.0f;
        Set(c, k);
        c.Clear();
        Settle(c);
        Run(c, 66000, Sine, 100);
        c.SetFreeze(true);
        Stats s = Run(c, 66000, Silence, 44000);
        double hz = s.zc / 2.0 / (44000.0 / kSr);
        CHECK(s.rms > 3000.0, "%s frozen rms %.1f", names[sh], s.rms);
        CHECK(std::fabs(hz - 220.0) < 22.0, "%s frozen pitch %.1f Hz, want 220", names[sh], hz);
        CHECK(s.max_step < (sh == 3 ? 4000 : 1500), "%s splice step %d", names[sh], s.max_step);
        std::printf("  %-15s frozen rms %.0f pitch %.1f Hz max step %d ws %d\n", names[sh], s.rms, hz, s.max_step,
                    c.WindowSize());
        c.SetFreeze(false);
    }

    // 7b. PITCH +12 st: frozen 220 Hz material comes out an octave up (STRETCH windows, GRANULAR grains)
    for (uint8_t sh : {2, 0})
    {
        kc::Cloudy::Controls k;
        k.shade = sh;
        k.time = 0.3f;
        k.size = sh == 0 ? 0.5f : 0.8f;
        k.feedback = sh == 0 ? 0.85f : 0.0f;  // GRANULAR: DENSITY (CW = random grains, fast)
        k.texture = 0.5f;
        k.stereo = 0.0f;
        k.pitch_st = 12.0f;
        Set(c, k);
        c.Clear();
        Settle(c);
        Run(c, 66000, Sine, 100);
        c.SetFreeze(true);
        Stats s = Run(c, 66000, Silence, 44000);
        double hz = s.zc / 2.0 / (44000.0 / kSr);
        CHECK(s.rms > 1000.0, "%s +12 st rms %.1f", names[sh], s.rms);
        CHECK(std::fabs(hz - 440.0) < 66.0, "%s +12 st pitch %.1f Hz, want 440", names[sh], hz);
        std::printf("  %-15s PITCH +12: %.1f Hz (rms %.0f)\n", names[sh], hz, s.rms);
        c.SetFreeze(false);
    }

    // 8. SIZE moves the STRETCH window between 256 and 1024 samples
    {
        kc::Cloudy::Controls k;
        k.shade = 2;
        k.size = 0.0f;
        Set(c, k);
        Run(c, 44000, Noise, 100);
        int32_t small = c.WindowSize();
        k.size = 1.0f;
        Set(c, k);
        Run(c, 44000, Noise, 100);
        int32_t big = c.WindowSize();
        CHECK(small <= 320 && big >= 960, "window size small %d big %d", small, big);
    }

    // 9. Y spreads the stereo image; X top quarter diffuses; X low end darkens
    {
        kc::Cloudy::Controls k;
        k.shade = 4;
        k.time = 0.6f;
        k.stereo = 0.0f;
        Set(c, k);
        c.Clear();
        Settle(c);
        Stats mono = Run(c, 66000, Noise, 22000);
        k.stereo = 1.0f;
        Set(c, k);
        Stats wide = Run(c, 66000, Noise, 22000, nullptr, 66000);
        CHECK(mono.side < 1.0 && wide.side > 1000.0, "stereo side mono %.1f wide %.1f", mono.side, wide.side);

        auto hf = [](const std::vector<int16_t> &r) {
            double e = 0;
            for (size_t i = 2; i < r.size(); i += 2)
                e += std::pow((double)r[i] - r[i - 2], 2);
            return std::sqrt(e / (double)(r.size() / 2));
        };
        k.stereo = 0.0f;
        k.texture = 0.5f;
        Set(c, k);
        std::vector<int16_t> flat, dark;
        Run(c, 44000, Noise, 100, &flat, 200000);
        k.texture = 0.05f;
        Set(c, k);
        Run(c, 22000, Noise, 100, nullptr, 300000);
        Run(c, 44000, Noise, 100, &dark, 400000);
        CHECK(hf(dark) < hf(flat) * 0.25, "X low darkens: hf %.0f vs flat %.0f", hf(dark), hf(flat));

        k.texture = 1.0f;
        Set(c, k);
        Stats diff = Run(c, 66000, Noise, 22000, nullptr, 500000);
        CHECK(diff.side > 1000.0, "X top diffuses into stereo, side %.1f", diff.side);
    }

    // 10. GRANULAR: clock-seeded grains at noon DENSITY, top of X diffuses
    {
        kc::Cloudy::Controls k;
        k.shade = 0;
        k.feedback = 0.5f;
        k.time = 0.2f;
        Set(c, k);
        c.Clear();
        Settle(c);
        Run(c, 44000, Sine, 100);
        Stats none = Run(c, 22000, Sine, 22000, nullptr, 44000);
        Stats clk = Run(c, 22000, Sine, 22000, nullptr, 66000, 60);
        CHECK(clk.rms > 200.0 && clk.rms > none.rms * 2.0, "clock grains %.1f vs %.1f", clk.rms, none.rms);
    }

    // 11. random control sweep with freeze and resets (sanitizer coverage)
    {
        uint32_t r = 7;
        auto rf = [&]() {
            r = r * 1664525u + 1013904223u;
            return (float)(r >> 8) / 16777216.0f;
        };
        for (int it = 0; it < 600; ++it)
        {
            kc::Cloudy::Controls k;
            k.time = rf(), k.feedback = rf(), k.size = rf(), k.texture = rf(), k.stereo = rf();
            k.shade = (uint8_t)((it / 50) % 6);
            k.beat_s = 0.05f + rf() * 2.0f;
            c.SetFreeze(rf() < 0.25f);
            if (rf() < 0.02f)
                c.Clear();
            c.SetControls(k);
            Run(c, 2 * kBlock * (1 + (it % 8)), Noise, kBlock, nullptr, (size_t)it * 4096, 4);
        }
        c.SetFreeze(false);
    }

    std::printf(g_fail ? "cloudy: %d FAILED\n" : "cloudy: all tests passed\n", g_fail);
    return g_fail ? 1 : 0;
}
