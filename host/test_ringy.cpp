// Host tests for dsp/ringy.hpp. Build: scripts/host_test.sh
#include "../dsp/ringy.hpp"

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
static constexpr size_t kBlock = 48;

struct Stats
{
    double rms = 0;
    int peak = 0;
};

template <class F>
static Stats Run(kc::Ringy &r, size_t frames, F f, size_t measure, std::vector<int16_t> *rec = nullptr,
                 size_t frame0 = 0)
{
    Stats s;
    size_t n = 0;
    int16_t il[kBlock], ir[kBlock], ol[kBlock], orr[kBlock];
    for (size_t pos = 0; pos < frames; pos += kBlock)
    {
        for (size_t i = 0; i < kBlock; ++i)
            il[i] = ir[i] = f(frame0 + pos + i);
        r.ApplyPending();
        r.Process(il, ir, ol, orr, kBlock);
        for (size_t i = 0; i < kBlock; ++i)
        {
            if (rec)
                rec->push_back((int16_t)((ol[i] + orr[i]) / 2));
            if (pos + i >= frames - measure)
            {
                s.rms += (double)ol[i] * ol[i] + (double)orr[i] * orr[i];
                s.peak = std::max({s.peak, std::abs(ol[i]), std::abs(orr[i])});
                ++n;
            }
        }
    }
    s.rms = std::sqrt(s.rms / (2.0 * (n ? n : 1)));
    return s;
}

static int16_t Silence(size_t) { return 0; }
static int16_t Noise(size_t i)
{
    uint32_t x = (uint32_t)i * 2654435761u;
    x ^= x >> 15;
    return (int16_t)(((int32_t)(x & 0xFFFF) - 32768) / 2);
}

static void Set(kc::Ringy &r, const kc::Ringy::Controls &c)
{
    for (int i = 0; i < 4 && !r.SetControls(c); ++i)
        r.ApplyPending();
    r.ApplyPending();
}

// fundamental by autocorrelation over 40..2000 samples lag
static double PitchHz(const std::vector<int16_t> &x)
{
    size_t n = std::min<size_t>(x.size(), 8192);
    double best = -1e300;
    int lag_best = 0;
    double e0 = 0;
    for (size_t i = 0; i < n; ++i)
        e0 += (double)x[i] * x[i];
    if (e0 <= 0)
        return 0;
    for (int lag = 40; lag < 2000; ++lag)
    {
        double acc = 0;
        for (size_t i = 0; i + lag < n; ++i)
            acc += (double)x[i] * x[i + lag];
        acc /= (double)(n - lag);
        if (acc > best * 1.02)  // prefer the first strong peak (shortest period)
        {
            best = acc;
            lag_best = lag;
        }
    }
    return lag_best ? kSr / lag_best : 0;
}

static std::vector<int16_t> Pluck(kc::Ringy &r, size_t frames)
{
    r.Damp();
    r.Strum();
    std::vector<int16_t> rec;
    Run(r, frames, Silence, kBlock, &rec);
    return rec;
}

int main()
{
    using namespace kc::ringy_detail;

    // 1. 32-bit multiply helpers match exact 64-bit products within rounding
    {
        uint32_t s = 12345;
        auto rnd = [&]() {
            s = s * 1664525u + 1013904223u;
            return s;
        };
        int worst29 = 0, worst15 = 0;
        for (int i = 0; i < 2000000; ++i)
        {
            int32_t c = (int32_t)(rnd() & 0x3FFFFFFF);
            int32_t x = (int32_t)(rnd() & 0x3FFFFFFF) - (1 << 29);
            int32_t a = (int32_t)(rnd() % 65535) - 32767;
            int64_t e29 = ((int64_t)c * x) >> 29;
            int64_t e15 = ((int64_t)x * a) >> 15;
            worst29 = std::max(worst29, (int)std::llabs(mul_q29(c, x) - e29));
            worst15 = std::max(worst15, (int)std::llabs(mul_q15(x, a) - e15));
        }
        CHECK(worst29 <= 2 && worst15 <= 1, "mul error q29 %d q15 %d", worst29, worst15);
        // mantissa/shift coefficients: relative error < 2e-5 over the resonator's range, product within rounding
        double worst_rel = 0;
        int worst_c = 0;
        for (int i = 0; i < 200000; ++i)
        {
            float cf = 4e-5f * std::pow(1.4f / 4e-5f,  /* smallest used: 1 / kMaxQ */ (float)(rnd() % 100000) / 100000.0f);
            Coef k = Coef::From(cf);
            double cv = k.m / std::ldexp(1.0, 15 + k.sh);
            worst_rel = std::max(worst_rel, std::fabs(cv / cf - 1.0));
            int32_t x = (int32_t)(rnd() % (1u << 29)) - (1 << 28);
            double exact = std::floor((double)x * cv);
            worst_c = std::max(worst_c, (int)std::fabs(mul_c(x, k.m, k.sh) - exact));
        }
        CHECK(worst_rel < 2e-5 && worst_c <= 1, "coef rel err %.2e, product err %d", worst_rel, worst_c);
        int prev = -40000;
        bool mono = true;
        for (int x = -60000; x <= 60000; x += 7)
        {
            int y = soft_limit_q15(x);
            mono &= y >= prev - 2 && std::abs(y) <= 32767;  // 1-LSB rounding near the knee
            prev = y;
        }
        CHECK(mono && soft_limit_q15(0) == 0 && std::abs(soft_limit_q15(1000) - 1000) < 3, "soft limit shape");
    }

    static kc::Ringy r;
    r.Init(kSr);

    // 2. silence in -> silence out
    {
        Stats s = Run(r, 22000, Silence, 11000);
        CHECK(s.peak == 0, "silence peak %d", s.peak);
    }

    // 3. a strum rings at the note (A3 = 220 Hz, harmonic structure), and TUNE shifts it
    {
        kc::Ringy::Controls c;
        c.note = 57.0f;
        c.structure = 0.27f;  // stiffness 0: harmonic partials
        c.damping = 0.6f;
        c.brightness = 0.5f;
        Set(r, c);
        auto rec = Pluck(r, 22000);
        double hz = PitchHz(rec);
        double rms = 0;
        for (auto v : rec)
            rms += (double)v * v;
        rms = std::sqrt(rms / rec.size());
        CHECK(std::fabs(hz - 220.0) < 6.0 && rms > 300.0, "strum pitch %.1f Hz rms %.0f, want 220", hz, rms);
        std::printf("  strum A3: %.1f Hz, rms %.0f, %d modes\n", hz, rms, r.Modes());

        c.tune = 1.0f;  // +24 st
        Set(r, c);
        double hz2 = PitchHz(Pluck(r, 22000));
        CHECK(std::fabs(hz2 - 880.0) < 25.0, "tune +24 st: %.1f Hz, want 880", hz2);
        c.tune = 0.505f;  // inside the noon detent
        Set(r, c);
        CHECK(std::fabs(r.Note() - 57.0f) < 1e-4f, "noon detent note %.3f", r.Note());
        c.tune = 0.5f;
        c.note = 45.0f;  // one octave down (PITCH_1)
        Set(r, c);
        double hz3 = PitchHz(Pluck(r, 22000));
        CHECK(std::fabs(hz3 - 110.0) < 4.0, "note 45: %.1f Hz, want 110", hz3);
    }

    // 4. DAMPING lengthens the ring
    {
        auto tail = [&](float damping) {
            kc::Ringy::Controls c;
            c.note = 57.0f;
            c.damping = damping;
            Set(r, c);
            r.Damp();
            r.Strum();
            Run(r, 44000, Silence, kBlock);
            return Run(r, 11000, Silence, 11000).rms;
        };
        double lo = tail(0.1f), hi = tail(0.9f);
        CHECK(hi > lo * 10.0 && hi > 100.0, "damping tail lo %.1f hi %.1f", lo, hi);
        std::printf("  tail after 1 s: damping 0.1 -> %.1f, 0.9 -> %.1f\n", lo, hi);
    }

    // 5. RESET (Damp) silences at once
    {
        kc::Ringy::Controls c;
        c.damping = 1.0f;
        Set(r, c);
        r.Strum();
        Run(r, 22000, Noise, 100);
        Run(r, kBlock * 4, Silence, kBlock);  // let the input's last step pass the DC blocker first
        r.Damp();
        Stats s = Run(r, 4800, Silence, 4800);
        CHECK(s.peak <= 2, "after damp peak %d", s.peak);
    }

    // 6. high notes keep fewer modes (partials stop below fs/4); low notes use all 16
    {
        kc::Ringy::Controls c;
        c.note = 36.0f;
        Set(r, c);
        int low = r.Modes();
        c.note = 100.0f;
        Set(r, c);
        int high = r.Modes();
        CHECK(low == kc::Ringy::kModes && high >= 1 && high < 6, "modes low %d high %d", low, high);
    }

    // 7. stability: random settings with loud noise + strums stay bounded, then decay at low damping
    {
        uint32_t s = 99;
        auto rf = [&]() {
            s = s * 1664525u + 1013904223u;
            return (float)(s >> 8) / 16777216.0f;
        };
        for (int it = 0; it < 300; ++it)
        {
            kc::Ringy::Controls c;
            c.damping = rf(), c.brightness = rf(), c.structure = rf(), c.position = rf(), c.tune = rf();
            c.note = 12.0f + rf() * 96.0f;
            r.SetControls(c);
            if (rf() < 0.3f)
                r.Strum();
            Stats st = Run(r, kBlock * 20, Noise, kBlock, nullptr, (size_t)it * 4096);
            CHECK(st.peak <= 32767, "peak");
        }
        kc::Ringy::Controls c;
        c.damping = 0.0f;
        for (float st : {0.0f, 0.2f, 0.5f, 0.8f, 1.0f})
        {
            c.structure = st;
            c.brightness = 1.0f;
            Set(r, c);
            Run(r, 22000, Noise, 100);
            Run(r, 44000, Silence, 100);
            int32_t e = r.Energy();
            CHECK(e < 20000, "structure %.1f: energy %d after 1 s at min damping", st, e);
        }
    }

    // 8. stereo width blend: 0 = mono (L == R), 1 = odd/even stereo split (L != R)
    {
        auto measure_lr_diff = [&](float w) {
            r.Damp();
            kc::Ringy::Controls c;
            c.width = w;
            Set(r, c);
            r.Strum();
            int16_t z[kBlock] = {}, ol[kBlock], orr[kBlock];
            int64_t diff = 0;
            for (int blk = 0; blk < 128; ++blk)
            {
                r.ApplyPending();
                r.Process(z, z, ol, orr, kBlock);
                for (size_t i = 0; i < kBlock; ++i)
                    diff += std::abs((int)ol[i] - (int)orr[i]);
            }
            return diff;
        };
        const int64_t diff_mono = measure_lr_diff(0.0f);
        const int64_t diff_stereo = measure_lr_diff(1.0f);
        CHECK(diff_mono == 0, "width 0 should be mono, diff %lld", (long long)diff_mono);
        CHECK(diff_stereo > 100000, "width 1 should be stereo, diff %lld", (long long)diff_stereo);
    }

    std::printf(g_fail ? "ringy: %d FAILED\n" : "ringy: all tests passed\n", g_fail);
    return g_fail ? 1 : 0;
}
