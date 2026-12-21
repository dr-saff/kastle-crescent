// Host test for dsp/sap.hpp (all 5 modes: LATEX, WOUND, CONE, SLICE, BURL).
// Verifies boundedness, stereo width, Hold freeze, stability on silence, and corner-case sweeps under ASan+UBSan.
#include "../dsp/sap.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace
{

constexpr float kFs = 44100.0f;
constexpr size_t kBlk = 64;

static_assert(sizeof(kc::Sap) <= 128 * 1024, "kc::Sap must fit inside 128 KB g_pool");

struct Stats
{
    double rms_l = 0.0;
    double rms_r = 0.0;
    double diff_rms = 0.0;
    int32_t peak = 0;
};

Stats RunMode(kc::Sap &sap, const kc::Sap::Controls &c, size_t total_samples, bool hold = false,
              bool silent_input = false)
{
    sap.SetHold(hold);
    sap.SetControls(c);
    sap.ApplyPending();

    int16_t il[kBlk], ir[kBlk], ol[kBlk], orr[kBlk];
    double sum_l = 0.0, sum_r = 0.0, sum_diff = 0.0;
    int32_t peak = 0;
    uint32_t idx = 0;
    const size_t measure_from = total_samples / 4;
    size_t measured = 0;

    for (size_t off = 0; off < total_samples; off += kBlk)
    {
        const size_t n = (off + kBlk <= total_samples) ? kBlk : (total_samples - off);
        for (size_t i = 0; i < n; ++i, ++idx)
        {
            if (silent_input)
            {
                il[i] = 0;
                ir[i] = 0;
            }
            else
            {
                // Rich saw-like harmonic test signal (220 Hz + 330 Hz)
                const float ph1 = std::fmod(static_cast<float>(idx) * (220.0f / kFs), 1.0f);
                const float ph2 = std::fmod(static_cast<float>(idx) * (330.0f / kFs), 1.0f);
                const float s = 0.45f * (2.0f * ph1 - 1.0f) + 0.25f * std::sin(6.2831853f * ph2);
                const int16_t v = static_cast<int16_t>(s * 24000.0f);
                il[i] = v;
                ir[i] = v;
            }
        }
        sap.Process(il, ir, ol, orr, n);
        for (size_t i = 0; i < n; ++i)
        {
            const int32_t al = ol[i] < 0 ? -ol[i] : ol[i];
            const int32_t ar = orr[i] < 0 ? -orr[i] : orr[i];
            if (al > peak)
                peak = al;
            if (ar > peak)
                peak = ar;
            if (off + i >= measure_from)
            {
                const double fl = static_cast<double>(ol[i]) / 32768.0;
                const double fr = static_cast<double>(orr[i]) / 32768.0;
                sum_l += fl * fl;
                sum_r += fr * fr;
                sum_diff += (fl - fr) * (fl - fr);
                ++measured;
            }
        }
    }
    Stats st;
    if (measured > 0)
    {
        st.rms_l = std::sqrt(sum_l / static_cast<double>(measured));
        st.rms_r = std::sqrt(sum_r / static_cast<double>(measured));
        st.diff_rms = std::sqrt(sum_diff / static_cast<double>(measured));
    }
    st.peak = peak;
    return st;
}

} // namespace

int main()
{
    static kc::Sap sap;
    sap.Init(kFs);
    std::printf("test_sap: sizeof(kc::Sap) = %zu B\n", sizeof(kc::Sap));

    const char *names[kc::Sap::MODE_COUNT] = {"LATEX", "WOUND", "CONE", "SLICE", "BURL"};
    for (uint8_t m = 0; m < kc::Sap::MODE_COUNT; ++m)
    {
        // 1. Nominal stereo test (WIDTH = 1)
        sap.Clear();
        kc::Sap::Controls c{};
        c.shade = m;
        c.time = 0.55f;
        c.fb = 0.65f;
        c.amount = 0.60f;
        c.x = 0.45f;
        c.width = 1.0f;
        const Stats st = RunMode(sap, c, 22050);
        std::printf("  [%u %s] rms=(%.3f, %.3f) stereo_diff=%.3f peak=%d\n",
                    m, names[m], st.rms_l, st.rms_r, st.diff_rms, st.peak);
        if (st.rms_l < 0.02 || st.rms_r < 0.02)
        {
            std::fprintf(stderr, "FAIL: %s produced too little output\n", names[m]);
            return 1;
        }
        if (st.diff_rms < 0.01)
        {
            std::fprintf(stderr, "FAIL: %s produced no stereo width\n", names[m]);
            return 1;
        }

        // 2. Mono width test (WIDTH = 0 -> L == R)
        c.width = 0.0f;
        const Stats mono = RunMode(sap, c, 4096);
        if (mono.diff_rms > 1e-4)
        {
            std::fprintf(stderr, "FAIL: %s WIDTH=0 was not mono (diff=%.6f)\n", names[m], mono.diff_rms);
            return 1;
        }

        // 3. Hold mode (TRIG IN high) still processes audio cleanly
        c.width = 1.0f;
        const Stats held = RunMode(sap, c, 8192, true);
        if (held.rms_l < 0.01 || held.rms_r < 0.01)
        {
            std::fprintf(stderr, "FAIL: %s Hold silenced output\n", names[m]);
            return 1;
        }

        // 4. Extreme corner sweep (0.0 and 1.0 on all knobs) + silence decay check
        const float corners[3] = {0.0f, 0.5f, 1.0f};
        for (float t : corners)
        {
            for (float f : corners)
            {
                kc::Sap::Controls ec{};
                ec.shade = m;
                ec.time = t;
                ec.fb = f;
                ec.amount = (f > 0.5f) ? 1.0f : 0.0f;
                ec.x = (t > 0.5f) ? 1.0f : 0.0f;
                ec.width = 1.0f;
                const Stats es = RunMode(sap, ec, 4096);
                if (es.peak > 32767)
                {
                    std::fprintf(stderr, "FAIL: %s peak out of range\n", names[m]);
                    return 1;
                }
            }
        }

        // 5. Silence decay check (after driving at nominal settings, silence should decay without runaway)
        c.time = 0.5f;
        c.fb = 0.85f;
        c.amount = 0.7f;
        c.x = 0.5f;
        RunMode(sap, c, 8192, false, false);
        const Stats tail = RunMode(sap, c, 44100, false, true);
        if (tail.rms_l > 0.5 || tail.rms_r > 0.5)
        {
            std::fprintf(stderr, "FAIL: %s runaway on silence (rms=%.3f, %.3f)\n",
                         names[m], tail.rms_l, tail.rms_r);
            return 1;
        }
    }

    std::printf("test_sap: ALL PASS\n");
    return 0;
}
