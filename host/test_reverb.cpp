// Host tests for dsp/reverb.hpp. Build: scripts/host_test.sh
#include "../dsp/reverb.hpp"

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

static int16_t g_buf[kc::Reverb::kSize];

// runs n frames of input f(i) through the reverb (interleaved int32 like the Kastle buffer); rms of the
// output over the last `measure` frames (left, right) and of the difference from the input
template <class F>
static void Run(kc::Reverb &r, size_t frames, F f, size_t measure, double *rms_l, double *rms_r, double *rms_diff,
                int *peak = nullptr)
{
    double sl = 0, sr = 0, sd = 0;
    size_t n = 0;
    int32_t io[96], in[96];
    for (size_t pos = 0; pos < frames; pos += 48)
    {
        for (size_t i = 0; i < 48; ++i)
            io[2 * i] = io[2 * i + 1] = in[2 * i] = in[2 * i + 1] = f(pos + i);
        r.Process(io, 48);
        for (size_t i = 0; i < 48; ++i)
        {
            if (peak)
                *peak = std::max(*peak, std::max(std::abs(io[2 * i]), std::abs(io[2 * i + 1])));
            if (pos + i + measure >= frames)
            {
                sl += (double)io[2 * i] * io[2 * i];
                sr += (double)io[2 * i + 1] * io[2 * i + 1];
                sd += (double)(io[2 * i] - in[2 * i]) * (io[2 * i] - in[2 * i]);
                ++n;
            }
        }
    }
    *rms_l = std::sqrt(sl / n);
    *rms_r = std::sqrt(sr / n);
    *rms_diff = std::sqrt(sd / n);
}

static int Burst(size_t i) { return i < 440 ? (int)((i * 7919u) % 2001u) * 12 - 12000 : 0; }

int main()
{
    static kc::Reverb r;
    double l, rr, d;

    // second-core split: ProcessWet + Mix(x, Duck(), wet) is bit-exact with Process, also across on/off switches
    {
        static int16_t buf2[kc::Reverb::kSize];
        static kc::Reverb a, b;
        a.Init(g_buf, 44000.0f);
        b.Init(buf2, 44000.0f);
        int32_t io[96], in[96], wet[96];
        long mismatches = 0;
        for (size_t pos = 0; pos < 44000 * 3; pos += 48)
        {
            const float amt = pos < 44000 ? 0.7f : (pos < 66000 ? 0.0f : 1.0f);
            a.SetAmount(amt);
            b.SetAmount(amt);
            for (size_t i = 0; i < 96; ++i)
                io[i] = in[i] = Burst((pos + i / 2) % 20000) + (int)(3000 * std::sin((pos * 2 + i) * 0.013));
            a.Process(io, 48);
            b.ProcessWet(in, wet, 48);
            const int32_t duck = b.Duck();
            for (size_t i = 0; i < 96; ++i)
                mismatches += kc::Reverb::Mix(in[i], duck, wet[i]) != io[i];
        }
        CHECK(mismatches == 0, "split reverb differs from Process in %ld samples", mismatches);
    }

    // 0 = bypass: bit-exact passthrough
    r.Init(g_buf, 44000.0f);
    Run(r, 4800, [](size_t i) { return (int)(10000 * std::sin(i * 0.05)); }, 4800, &l, &rr, &d);
    CHECK(d == 0 && !r.Active(), "bypass changed the signal (%.1f)", d);

    // a burst leaves a tail that is longer with more REVERB; the tail is stereo (L != R) and decays
    double tail[3];
    const float amt[3] = {0.25f, 0.5f, 1.0f};
    for (int k = 0; k < 3; ++k)
    {
        r.Init(g_buf, 44000.0f);
        r.SetAmount(amt[k]);
        Run(r, 44000, Burst, 4400, &l, &rr, &d);  // 0.9..1.0 s after the burst
        tail[k] = l;
        std::printf("  reverb %.2f: tail at 1 s rms %.1f / %.1f\n", amt[k], l, rr);
    }
    CHECK(tail[0] > 2 && tail[1] > tail[0] && tail[2] > tail[1] * 2, "tail grows with REVERB: %.1f %.1f %.1f", tail[0],
          tail[1], tail[2]);
    r.Init(g_buf, 44000.0f);
    r.SetAmount(1.0f);
    Run(r, 44000 * 15, Burst, 4400, &l, &rr, &d);
    CHECK(l < 25, "tail after 15 s at max: %.1f", l);

    // the dry signal is kept (additive, not Clouds' crossfade): noise keeps at least its level at 50 % and 100 %
    // (a single sine would land on a comb peak or notch of the room)
    for (float a : {0.5f, 1.0f})
    {
        r.Init(g_buf, 44000.0f);
        r.SetAmount(a);
        auto noise = [](size_t i) { return (int)((uint32_t)(i * 2654435761u) >> 19) - 4096; };  // rms ~2365
        Run(r, 44000, noise, 22000, &l, &rr, &d);
        CHECK(l > 2365 * 0.8 && l < 2365 * 2.0, "dry + wet at %.0f %%: rms %.0f (dry 2365)", a * 100, l);
        std::printf("  noise through reverb %.2f: rms %.0f (dry 2365)\n", a, l);
    }

    // full-scale noise at max: bounded, no overflow (UBSan)
    {
        r.Init(g_buf, 44000.0f);
        r.SetAmount(1.0f);
        int peak = 0;
        Run(r, 44000 * 3, [](size_t i) { return (int)((uint32_t)(i * 2654435761u) >> 16) - 32768; }, 4400, &l, &rr, &d, &peak);
        CHECK(peak <= 32767, "peak %d", peak);
        std::printf("  full-scale noise at max: rms %.0f\n", l);
    }

    // re-enabling after bypass starts from an empty room
    r.Init(g_buf, 44000.0f);
    r.SetAmount(1.0f);
    Run(r, 4400, Burst, 1, &l, &rr, &d);
    r.SetAmount(0.0f);
    Run(r, 480, [](size_t) { return 0; }, 1, &l, &rr, &d);
    r.SetAmount(1.0f);
    Run(r, 480, [](size_t) { return 0; }, 480, &l, &rr, &d);
    CHECK(l == 0, "stale tail after bypass: %.1f", l);

    if (g_fail)
    {
        std::printf("reverb: %d failure(s)\n", g_fail);
        return 1;
    }
    std::printf("reverb: all tests passed\n");
    return 0;
}
