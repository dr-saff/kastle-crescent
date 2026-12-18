// Host tests for dsp/coupled.hpp (Dryads / Tryads). Build: scripts/host_test.sh
#include "../dsp/coupled.hpp"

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
    double rms_l = 0, rms_r = 0;
    int peak = 0;
};

// f(frame) -> input sample (both channels); measures the last `measure` frames
template <class E, class F>
static Stats Run(E &e, size_t frames, F f, size_t measure, std::vector<int16_t> *rec = nullptr)
{
    Stats s;
    size_t n = 0;
    int16_t il[kBlock], ir[kBlock], ol[kBlock], orr[kBlock];
    for (size_t pos = 0; pos < frames; pos += kBlock)
    {
        for (size_t i = 0; i < kBlock; ++i)
            il[i] = ir[i] = (int16_t)f(pos + i);
        e.ApplyPending();
        e.Process(il, ir, ol, orr, kBlock);
        for (size_t i = 0; i < kBlock; ++i)
        {
            if (rec)
                rec->push_back(ol[i]);
            if (pos + i + measure >= frames)
            {
                s.rms_l += (double)ol[i] * ol[i];
                s.rms_r += (double)orr[i] * orr[i];
                ++n;
            }
            s.peak = std::max(s.peak, std::max(std::abs((int)ol[i]), std::abs((int)orr[i])));
        }
    }
    if (n)
    {
        s.rms_l = std::sqrt(s.rms_l / n);
        s.rms_r = std::sqrt(s.rms_r / n);
    }
    return s;
}

static int16_t Burst(size_t i, uint32_t seed = 1)  // 20 ms noise burst at the start
{
    if (i >= 880)
        return 0;
    uint32_t x = seed * 2654435761u + (uint32_t)i * 2246822519u;
    x ^= x >> 15;
    x *= 0x2C1B3C6Du;
    x ^= x >> 12;
    return (int16_t)((int32_t)(x >> 16) - 32768) / 2;
}

// fundamental by autocorrelation over [lo, hi] Hz
static float Pitch(const std::vector<int16_t> &v, size_t start, size_t len, float lo, float hi)
{
    int best = 0;
    double bestc = -1e300;
    for (int lag = (int)(kSr / hi); lag <= (int)(kSr / lo); ++lag)
    {
        double c = 0, e0 = 0, e1 = 0;
        for (size_t i = start; i < start + len; ++i)
        {
            c += (double)v[i] * v[i + lag];
            e0 += (double)v[i] * v[i];
            e1 += (double)v[i + lag] * v[i + lag];
        }
        c /= std::sqrt(e0 * e1) + 1e-9;
        if (c > bestc)
            bestc = c, best = lag;
    }
    return kSr / (float)best;
}

template <class E>
static void TestCommon(const char *name)
{
    using C = typename E::Controls;
    static E e;  // big (delay lines)

    // silence in -> silence out (no thermal noise at low COUPLE)
    e.Init(kSr);
    C c;
    c.couple = 0.3f;
    e.SetControls(c);
    Stats s = Run(e, 22000, [](size_t) { return 0; }, 22000);
    CHECK(s.peak == 0, "%s: silence -> peak %d", name, s.peak);

    // a burst rings and then decays with (almost) no coupling, for every shade. From COUPLE ~0.15 up the bodies
    // sustain each other (same in Crescent's float reference), so this only holds near CCW.
    for (int sh = 0; sh < E::kShades; ++sh)
    {
        e.Init(kSr);
        c = C{};
        c.shade = (uint8_t)sh;
        c.couple = 0.05f;
        c.cycle = 0.0f;
        c.drive = 0.2f;
        e.SetControls(c);
        Stats ring = Run(e, 4400, [](size_t i) { return Burst(i); }, 2200);
        Stats tail = Run(e, 44000 * 4, [](size_t) { return 0; }, 4400);
        CHECK(ring.rms_l > 30 || ring.rms_r > 30, "%s shade %d: no ring (%.1f %.1f)", name, sh, ring.rms_l, ring.rms_r);
        CHECK(tail.rms_l < ring.rms_l * 0.2 + 2 && tail.rms_r < ring.rms_r * 0.2 + 2,
              "%s shade %d: no decay (%.1f -> %.1f)", name, sh, ring.rms_l, tail.rms_l);
    }

    // Clear() silences immediately
    e.Init(kSr);
    c = C{};
    c.couple = 0.9f;
    c.cycle = 0.9f;
    e.SetControls(c);
    Run(e, 22000, [](size_t i) { return Burst(i); }, 100);
    e.Clear();
    s = Run(e, 240, [](size_t) { return 0; }, 240);  // thermal noise restarts it later (COUPLE > 0.52)
    CHECK(s.rms_l < 40, "%s: Clear left %.1f", name, s.rms_l);

    // Kick() excites the bodies without input
    e.Init(kSr);
    e.SetControls(C{});
    Run(e, 480, [](size_t) { return 0; }, 1);
    e.Kick();
    s = Run(e, 4400, [](size_t) { return 0; }, 4400);
    CHECK(s.rms_l > 30, "%s: Kick rms %.1f", name, s.rms_l);

    // random sweep: bounded, no state blow-up, recovers to quiet after Clear
    srand(7);
    e.Init(kSr);
    double worst = 0;
    for (int k = 0; k < 120; ++k)
    {
        C r;
        auto u = [] { return (float)rand() / (float)RAND_MAX; };
        r.couple = u(), r.drive = u(), r.ratio = u(), r.filter = u(), r.cycle = u();
        r.shade = (uint8_t)(rand() % E::kShades);
        r.note = 24.0f + 84.0f * u();
        r.hold = (rand() & 3) == 0;
        while (!e.SetControls(r))
            e.ApplyPending();
        if ((k & 7) == 0)
            e.Kick();
        const int amp = rand() % 20000;
        s = Run(e, 4800, [amp](size_t i) { return (int)((i * 7919u) % 2001u) * amp / 1000 - amp; }, 4800);
        worst = std::max(worst, std::max(s.rms_l, s.rms_r));
        CHECK(std::isfinite(e.Env(0)) && e.Env(0) < 4.0f, "%s: sweep %d env %f", name, k, (double)e.Env(0));
    }
    e.Clear();
    e.SetControls(C{});
    s = Run(e, 4800, [](size_t) { return 0; }, 2400);
    CHECK(s.rms_l < 5, "%s: after sweep + Clear %.1f", name, s.rms_l);
    std::printf("  %s: sweep worst rms %.0f\n", name, worst);
}

int main()
{
    using namespace kc::coupled_detail;
    // saturator: odd, monotonic, bounded
    int prev = -40000;
    for (int x = -70000; x <= 70000; x += 7)
    {
        const int y = sat(x);
        CHECK(y == -sat(-x), "sat odd at %d", x);
        CHECK(y >= prev - 2, "sat monotonic (2 LSB) at %d (%d after %d)", x, y, prev);
        CHECK(y <= 32767 && y >= -32767, "sat bound");
        const float ref = tanh_f((float)x / 32768.0f) * 32768.0f;
        CHECK(std::fabs(y - ref) < 40, "sat %d: %d vs %.0f", x, y, ref);
        prev = y;
    }
    CHECK(mul15(1 << 29, 16384) == 1 << 28, "mul15");
    CHECK(mul15(-(1 << 20), 32767) == (int32_t)std::floor(-(double)(1 << 20) * 32767 / 32768), "mul15 neg %d",
          mul15(-(1 << 20), 32767));
    CHECK(mul12(4096 * 100, 8192) == 819200, "mul12");

    // material tables: one body changes per step (Crescent's paths)
    for (int i = 0; i + 1 < kc::Dryads::kShades; ++i)
        CHECK((kc::Dryads::Material(i, 0) != kc::Dryads::Material(i + 1, 0)) +
                      (kc::Dryads::Material(i, 1) != kc::Dryads::Material(i + 1, 1)) ==
                  1,
              "dryads path step %d", i);

    // Dryads WOOD/WOOD: pitch follows the note; noon RATIO = +7 st for body B
    {
        static kc::Dryads d;
        d.Init(kSr);
        kc::Dryads::Controls c;
        c.shade = 0;
        c.note = 57.0f;  // A3 = 220 Hz
        c.couple = 0.0f;
        c.cycle = 0.0f;
        c.drive = 0.0f;
        c.filter = 0.5f;
        c.ratio = 0.5f;
        d.SetControls(c);
        std::vector<int16_t> rec;
        Run(d, 13200, [](size_t i) { return Burst(i, 3); }, 1, &rec);
        const float p = Pitch(rec, 2200, 4400, 150, 400);
        CHECK(std::fabs(p - 220.0f) < 8.0f, "dryads A3 pitch %.1f", p);
        const float ratio = (d.TargetLen(0) + 1.5f) / (d.TargetLen(1) + 1.5f);
        CHECK(std::fabs(ratio - 1.4983f) < 0.01f, "dryads noon ratio %.4f", ratio);
        std::printf("  dryads WOOD/WOOD A3: %.1f Hz, B/A %.4f\n", p, ratio);
    }

    // high COUPLE + CYCLE self-oscillates (autonomous feedback cycles) and the vactrols engage
    {
        static kc::Dryads d;
        d.Init(kSr);
        kc::Dryads::Controls c;
        c.shade = 4;  // METAL/METAL
        c.couple = 1.0f;
        c.cycle = 0.85f;
        c.drive = 0.5f;
        d.SetControls(c);
        Stats s = Run(d, 44000 * 3, [](size_t i) { return Burst(i, 5); }, 44000);
        CHECK(s.rms_l > 100, "dryads self-oscillation rms %.1f", s.rms_l);
        float ch = std::max(d.Choke(0), d.Choke(1));
        std::printf("  dryads couple 1 cycle 0.85: rms %.0f, choke %.2f\n", s.rms_l, (double)ch);
    }

    TestCommon<kc::Dryads>("dryads");
    TestCommon<kc::Tryads>("tryads");

    if (g_fail)
    {
        std::printf("coupled: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("coupled: all tests passed\n");
    return 0;
}
