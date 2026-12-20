// Host tests for dsp/beady.hpp. Build: scripts/host_test.sh
#include "../dsp/beady.hpp"

#include <cmath>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <vector>

static int g_fail = 0;
#define CHECK(c, ...)                                     \
    do                                                    \
    {                                                     \
        if (!(c))                                         \
        {                                                 \
            std::printf("FAIL %s:%d: ", __FILE__, __LINE__); \
            std::printf(__VA_ARGS__);                     \
            std::printf("\n");                            \
            ++g_fail;                                     \
        }                                                 \
    } while (0)

static constexpr float kSr = 44000.0f;
static constexpr size_t kBlock = 32;
alignas(4) static uint8_t g_mem[kc::Beady::kBufBytes];

struct Stats
{
    double rms = 0, dc = 0;
    int peak = 0;
    size_t n = 0;
};

// Renders `frames` frames; input generator f(i) -> q15. Returns stats over the last `measure` frames.
template <class F>
static Stats Run(kc::Beady &b, size_t frames, F f, size_t measure, std::vector<int16_t> *rec = nullptr,
                 int clock_every = 0, size_t frame0 = 0)
{
    Stats s;
    int16_t il[kBlock], ir[kBlock], ol[kBlock], orr[kBlock];
    for (size_t pos = 0; pos < frames; pos += kBlock)
    {
        for (size_t i = 0; i < kBlock; ++i)
            il[i] = ir[i] = f(frame0 + pos + i);
        if (clock_every && ((pos / kBlock) % clock_every) == 0)
            b.ClockTick();
        b.ApplyPending();
        b.Process(il, ir, ol, orr, kBlock);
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
                s.dc += ol[i] + orr[i];
                int a = std::abs(ol[i]) > std::abs(orr[i]) ? std::abs(ol[i]) : std::abs(orr[i]);
                s.peak = a > s.peak ? a : s.peak;
                ++s.n;
            }
        }
    }
    s.rms = std::sqrt(s.rms / (2.0 * s.n));
    s.dc /= 2.0 * s.n;
    return s;
}

static int16_t Sine(size_t i) { return (int16_t)(12000.0 * std::sin(2.0 * M_PI * 220.0 * i / kSr)); }
static int16_t Silence(size_t) { return 0; }
static int16_t Noise(size_t i)
{
    uint32_t x = (uint32_t)i * 2654435761u;
    x ^= x >> 15;
    return (int16_t)((int32_t)(x & 0xFFFF) - 32768) / 3;
}

static void Set(kc::Beady &b, const kc::Beady::Controls &c)
{
    // emulate the UI loop retrying until consumed
    for (int i = 0; i < 4 && !b.SetControls(c); ++i)
        b.ApplyPending();
}

static void WriteWav(const char *path, const std::vector<int16_t> &st)
{
    FILE *f = std::fopen(path, "wb");
    if (!f)
        return;
    uint32_t data = (uint32_t)st.size() * 2, sr = (uint32_t)kSr, br = sr * 4;
    auto w32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
    auto w16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f), w32(36 + data), std::fwrite("WAVEfmt ", 1, 8, f), w32(16), w16(1), w16(2), w32(sr),
        w32(br), w16(4), w16(16), std::fwrite("data", 1, 4, f), w32(data);
    std::fwrite(st.data(), 2, st.size(), f);
    std::fclose(f);
}

int main(int argc, char **)
{
    const bool wav = argc > 1;
    static kc::Beady b;
    b.Init(g_mem, kSr);
    const char *qn[4] = {"COLD", "SUNNY", "TAPE", "SCORCH"};

    // 1. silence in -> silence out
    {
        kc::Beady::Controls c;
        c.feedback = 0.8f;
        Set(b, c);
        Stats s = Run(b, 44000, Silence, 22000);
        CHECK(s.peak == 0, "silence peak %d", s.peak);
    }

    // 2. each quality: capacity, sine in -> bounded non-zero wet, no DC
    for (uint8_t q = 0; q < 4; ++q)
    {
        kc::Beady::Controls c;
        c.quality = q;
        c.density = 0.8f;
        c.feedback = 0.5f;
        Set(b, c);
        std::vector<int16_t> rec;
        Stats s = Run(b, 88000, Sine, 44000, wav ? &rec : nullptr);
        uint32_t want = q == 3 ? 131072u : 65536u;
        CHECK(b.quality() == q && b.Capacity() == want, "q%d cap %u", q, b.Capacity());
        CHECK(s.rms > 300.0, "%s rms %.1f", qn[q], s.rms);
        CHECK(s.peak <= 32767, "%s peak", qn[q]);
        CHECK(std::fabs(s.dc) < 400.0, "%s dc %.1f", qn[q], s.dc);
        std::printf("  %-6s rms %7.1f peak %5d dc %6.1f grains %d\n", qn[q], s.rms, s.peak, s.dc, b.ActiveGrains());
        if (wav)
        {
            char p[64];
            std::snprintf(p, sizeof p, "beady_%s.wav", qn[q]);
            WriteWav(p, rec);
        }
    }

    // 3. max feedback + loud noise: stays bounded, doesn't run away to a stuck rail
    for (uint8_t q = 0; q < 4; ++q)
    {
        kc::Beady::Controls c;
        c.quality = q;
        c.feedback = 1.0f;
        c.density = 1.0f;
        c.random = 1.0f;
        Set(b, c);
        Run(b, 44000, Noise, 1000);
        Stats s = Run(b, 88000, Silence, 44000);
        CHECK(std::fabs(s.dc) < 2000.0, "%s fb runaway dc %.1f", qn[q], s.dc);
        CHECK(s.rms < 20000.0, "%s fb runaway rms %.1f", qn[q], s.rms);
    }

    // 4. Clear() zeros the output (after the incremental clear finishes)
    {
        kc::Beady::Controls c;
        c.feedback = 0.9f;
        Set(b, c);
        Run(b, 22000, Sine, 100);
        b.Clear();
        CHECK(b.Clearing(), "clearing flag");
        Stats s = Run(b, 44000, Silence, 44000);
        CHECK(s.peak == 0, "after clear peak %d", s.peak);
        CHECK(!b.Clearing(), "clear done");
    }

    // 5. delay mode: impulse returns at beat * division
    {
        kc::Beady::Controls c;
        c.time = 0.85f + 0.15f * (5.5f / 8.0f);  // division index 5 = 1 beat
        c.beat_s = 0.25f;
        c.density = 0.5f;  // no ratio, no spread
        c.shape = 0.0f;    // tap envelope off
        c.random = 0.0f;
        c.feedback = 0.0f;
        Set(b, c);
        Run(b, 44000, Silence, 100);  // let the crossfade + delay smoothing settle
        CHECK(b.DelayXfade() == 32767, "xfade %d", b.DelayXfade());
        std::vector<int16_t> rec;
        Run(b, 22000, [](size_t i) { return (int16_t)(i < 32 ? 20000 : 0); }, 100, &rec);
        size_t best = 0;
        int bv = 0;
        for (size_t i = 0; i < rec.size() / 2; ++i)
            if (std::abs(rec[2 * i]) > bv)
                bv = std::abs(rec[2 * i]), best = i;
        CHECK(std::labs((long)best - 11000) < 64 && bv > 5000, "delay peak at %zu (%d), want 11000", best, bv);
        std::printf("  delay peak at %zu (want ~11000) amp %d\n", best, bv);
    }

    // 5b. entering delay mode from granular lands on the target time at once (no swoop from a stale head)
    {
        kc::Beady::Controls c;
        c.time = 0.3f;
        c.density = 0.5f;
        Set(b, c);
        Run(b, 22000, Silence, 100);
        c.time = 0.85f + 0.15f * (5.5f / 8.0f);
        c.beat_s = 0.25f;
        c.shape = 0.0f;
        Set(b, c);
        Run(b, 6000, Silence, 100);  // just the ~90 ms crossfade
        std::vector<int16_t> rec;
        Run(b, 22000, [](size_t i) { return (int16_t)(i < 32 ? 20000 : 0); }, 100, &rec);
        size_t best = 0;
        int bv = 0;
        for (size_t i = 0; i < rec.size() / 2; ++i)
            if (std::abs(rec[2 * i]) > bv)
                bv = std::abs(rec[2 * i]), best = i;
        CHECK(std::labs((long)best - 11000) < 64 && bv > 5000, "fresh delay peak at %zu (%d), want 11000", best, bv);
    }

    // 5c. delay mode Y: CCW darkens the repeats, CW adds time drift, noon is clean and open
    {
        auto delayed = [&](float y, std::vector<int16_t> *rec) {
            kc::Beady::Controls c;
            c.time = 0.85f + 0.15f * (5.5f / 8.0f);
            c.beat_s = 0.1f;
            c.density = 0.5f;
            c.shape = 0.0f;
            c.random = y;
            c.feedback = 0.0f;
            Set(b, c);
            b.Clear();
            Run(b, 44000, Silence, 100);
            return Run(b, 88000, Noise, 44000, rec);
        };
        // high-frequency content: RMS of the first difference
        auto hf = [](const std::vector<int16_t> &r) {
            double e = 0;
            for (size_t i = 2; i < r.size(); i += 2)
                e += std::pow((double)r[i] - r[i - 2], 2);
            return std::sqrt(e / (r.size() / 2));
        };
        std::vector<int16_t> r0, rd, rb;
        Stats s0 = delayed(0.0f, &r0);
        Stats sd = delayed(-1.0f, &rd);
        CHECK(hf(rd) < hf(r0) * 0.3, "Y CCW dark: hf %.1f vs noon %.1f", hf(rd), hf(r0));
        CHECK(s0.rms > 3000.0 && sd.rms > 300.0, "delay rms noon %.1f dark %.1f", s0.rms, sd.rms);
        // drift: impulse return time moves with Y CW, is fixed at noon
        auto peak_at = [&](float y, int rounds) {
            long lo = 1 << 30, hi = -1;
            kc::Beady::Controls c;
            c.time = 0.85f + 0.15f * (5.5f / 8.0f);
            c.beat_s = 0.1f;
            c.density = 0.5f;
            c.shape = 0.0f;
            c.random = y;
            Set(b, c);
            b.Clear();
            Run(b, 44000, Silence, 100);
            for (int k = 0; k < rounds; ++k)
            {
                std::vector<int16_t> rec;
                Run(b, 44000, [](size_t i) { return (int16_t)(i < 32 ? 20000 : 0); }, 100, &rec);
                size_t best = 0;
                int bv = 0;
                for (size_t i = 0; i < rec.size() / 2; ++i)
                    if (std::abs(rec[2 * i]) > bv)
                        bv = std::abs(rec[2 * i]), best = i;
                lo = std::min(lo, (long)best), hi = std::max(hi, (long)best);
            }
            return hi - lo;
        };
        long spread0 = peak_at(0.0f, 6), spread1 = peak_at(1.0f, 6);
        CHECK(spread0 < 8, "noon delay time steady, spread %ld", spread0);
        CHECK(spread1 > 40, "Y CW drifts the delay time, spread %ld", spread1);
        std::printf("  delay Y: hf noon %.0f dark %.0f, drift spread noon %ld CW %ld\n", hf(r0), hf(rd), spread0, spread1);
    }

    // 6. freeze: buffer stops recording; frozen delay loops what was there
    {
        kc::Beady::Controls c;
        c.time = 0.95f;
        c.beat_s = 0.1f;
        Set(b, c);
        Run(b, 22000, Sine, 100);
        b.SetFreeze(true);
        Stats s = Run(b, 44000, Silence, 22000);
        CHECK(s.rms > 1000.0, "frozen delay rms %.1f", s.rms);
        b.SetFreeze(false);
        Stats s2 = Run(b, 88000, Silence, 22000);
        CHECK(s2.rms < 50.0, "unfrozen decays rms %.1f", s2.rms);
    }

    // 6b. PITCH: frozen 220 Hz material through grains at +12 / -12 st comes out at ~440 / ~110 Hz (recorded,
    // spectral peak); SIZE < 1/3 = reverse grains still play
    for (float st : {12.0f, -12.0f})
    {
        kc::Beady::Controls c;
        c.time = 0.3f;
        c.size = 0.7f;
        c.density = 0.9f;
        c.shape = 0.5f;
        c.pitch_st = st;
        Set(b, c);
        Run(b, 44000, Sine, 100);
        b.SetFreeze(true);
        std::vector<int16_t> rec;
        Run(b, 44000, Silence, 1, &rec);
        b.SetFreeze(false);
        // spectral peak (overlapping grains make zero-crossing counts unreliable)
        double best = 0, hz = 0;
        for (int f = 50; f < 2000; f += 5)
        {
            double re = 0, im = 0;
            for (size_t i = 22000; 2 * i < rec.size(); ++i)  // rec is interleaved L/R: left channel
                re += rec[2 * i] * std::cos(2 * M_PI * f * i / kSr), im += rec[2 * i] * std::sin(2 * M_PI * f * i / kSr);
            if (re * re + im * im > best)
                best = re * re + im * im, hz = f;
        }
        const double want = 220.0 * std::exp2(st / 12.0);
        CHECK(std::fabs(hz - want) < want * 0.15, "PITCH %+.0f st: %.1f Hz, want %.0f", st, hz, want);
        std::printf("  PITCH %+.0f st: %.1f Hz\n", st, hz);
    }
    {
        kc::Beady::Controls c;
        c.time = 0.3f;
        c.size = 0.1f;  // reverse
        c.density = 0.9f;
        Set(b, c);
        Stats s = Run(b, 44000, Sine, 22000);
        CHECK(s.rms > 500.0, "reverse grains rms %.1f", s.rms);
    }

    // 6c. delay mode is click-free at every quality, with and without the Y drift (two crossfaded heads): the
    // second difference of a delayed 220 Hz sine stays small (was ~15000 with the drift, ~1800 on the lo-fi
    // qualities, whose heads read a buffer written every 4/3 or 2 samples)
    for (uint8_t q = 0; q < 4; ++q)
        for (float rnd : {0.0f, 0.6f})
        {
            kc::Beady::Controls c;
            c.time = 0.95f;
            c.feedback = 0.6f;
            c.shape = 0.0f;
            c.random = rnd;
            c.quality = q;
            c.beat_s = 0.5f;
            Set(b, c);
            b.ApplyPending();
            Run(b, 44000, Silence, 1);  // shade change: let the buffer clear
            std::vector<int16_t> rec;
            Run(b, 4 * 44000, Sine, 1, &rec);
            int worst = 0;
            for (size_t i = 2 * 88000 + 4; i < rec.size(); i += 2)
            {
                const int d2 = std::abs(rec[i] - 2 * rec[i - 2] + rec[i - 4]);
                worst = d2 > worst ? d2 : worst;
            }
            CHECK(worst < (q == kc::Beady::SCORCH ? 1000 : 300), "delay mode q%d Y %.1f: step %d", q, rnd, worst);
            std::printf("  delay mode q%d Y %+.1f: max 2nd diff %d\n", q, rnd, worst);
        }

    // 6c. granular mode: no clicks on grain onsets (all shapes), grain stealing, or buffer-boundary hits
    {
        struct Case { const char *name; float time, size, dens, shape, pitch; int limit; };
        const Case cases[] = {
            {"steal",   0.4f,  0.9f, 0.9f,  0.7f,  0.0f, 350},
            {"head",    0.05f, 0.7f, 0.25f, 0.7f, 12.0f, 350},
            {"tail",    0.8f,  0.1f, 0.25f, 0.7f,  0.0f, 400},
            {"decay",   0.4f,  0.6f, 0.25f, 0.25f, 0.0f, 100},
            {"square",  0.4f,  0.6f, 0.25f, 0.0f,  0.0f, 100},
        };
        for (const auto &tc : cases)
        {
            b.Init(g_mem, kSr);
            kc::Beady::Controls c;
            c.time = tc.time; c.size = tc.size; c.density = tc.dens; c.shape = tc.shape; c.pitch_st = tc.pitch;
            Set(b, c);
            std::vector<int16_t> rec;
            Run(b, 88000, Sine, 1, &rec);
            int worst = 0;
            for (size_t i = 44000 * 2 + 4; i < rec.size(); i += 2)
            {
                const int d2 = std::abs(rec[i] - 2 * rec[i - 2] + rec[i - 4]);
                worst = d2 > worst ? d2 : worst;
            }
            CHECK(worst < tc.limit, "granular %s: max 2nd diff %d (limit %d)", tc.name, worst, tc.limit);
        }
    }

    // 7. clock-seeded grains at noon density
    {
        kc::Beady::Controls c;
        c.density = 0.5f;
        c.time = 0.2f;
        Set(b, c);
        Run(b, 44000, Sine, 100);
        Stats none = Run(b, 22000, Sine, 22000, nullptr, 0, 44000);
        Stats clk = Run(b, 22000, Sine, 22000, nullptr, 100, 66000);
        CHECK(clk.rms > 200.0 && clk.rms > none.rms * 2.0, "clock grains %.1f vs %.1f", clk.rms, none.rms);
    }

    // 8. pending handoff: second SetControls before ApplyPending is rejected
    {
        kc::Beady::Controls c;
        CHECK(b.SetControls(c), "first set");
        CHECK(!b.SetControls(c), "second set rejected");
        b.ApplyPending();
        CHECK(b.SetControls(c), "set after apply");
        b.ApplyPending();
    }

    // 9. sweep every control randomly while running noise (sanitizer coverage)
    {
        uint32_t r = 1;
        auto rf = [&]() { r = r * 1664525u + 1013904223u; return (float)(r >> 8) / 16777216.0f; };
        for (int k = 0; k < 400; ++k)
        {
            kc::Beady::Controls c;
            c.time = rf(), c.feedback = rf(), c.density = rf(), c.shape = rf(), c.random = rf() * 2 - 1;
            c.quality = (uint8_t)(k / 100);
            c.beat_s = 0.05f + rf() * 2.0f;
            b.SetFreeze(rf() < 0.2f);
            Set(b, c);
            Run(b, 2048, Noise, 32, nullptr, 8, (size_t)k * 2048);
        }
        b.SetFreeze(false);
    }

    std::printf(g_fail ? "beady: %d FAILED\n" : "beady: all tests passed\n", g_fail);
    return g_fail ? 1 : 0;
}
