// SPDX-License-Identifier: MIT
// Host test harness for kc::Delay (Tape Delay + Ping Pong Delay).
#include "../dsp/delay.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

static constexpr float kSr = 44100.0f;
static constexpr size_t kBlock = 64;
alignas(4) static uint8_t g_pool[kc::Delay::kBufBytes];

static int g_fail = 0;
#define CHECK(cond, msg)                                                           \
    do                                                                             \
    {                                                                              \
        if (!(cond))                                                               \
        {                                                                          \
            std::fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
            ++g_fail;                                                              \
        }                                                                          \
    } while (0)

static void Run(kc::Delay &d, const std::vector<int16_t> &in_l, const std::vector<int16_t> &in_r,
                std::vector<int16_t> &out_l, std::vector<int16_t> &out_r)
{
    const size_t n = in_l.size();
    out_l.assign(n, 0);
    out_r.assign(n, 0);
    for (size_t i = 0; i < n; i += kBlock)
    {
        const size_t m = (i + kBlock <= n) ? kBlock : (n - i);
        d.ApplyPending();
        d.Process(in_l.data() + i, in_r.data() + i, out_l.data() + i, out_r.data() + i, m);
    }
}

static double Rms(const std::vector<int16_t> &v, size_t a, size_t b)
{
    double s = 0.0;
    for (size_t i = a; i < b; ++i)
        s += (double)v[i] * (double)v[i];
    return std::sqrt(s / (double)(b - a)) / 32768.0;
}

static size_t PeakIdx(const std::vector<int16_t> &v, size_t a, size_t b)
{
    size_t idx = a;
    int32_t best = -1;
    for (size_t i = a; i < b; ++i)
    {
        int32_t av = std::abs((int32_t)v[i]);
        if (av > best)
        {
            best = av;
            idx = i;
        }
    }
    return idx;
}

int main()
{
    kc::Delay d;

    // 1. Default shade is TAPE
    {
        d.Init(g_pool, kSr);
        CHECK(d.CurrentMode() == kc::Delay::TAPE, "default shade must be TAPE");
    }

    // 2. Silence -> silence (Tape at max wear + max feedback, Ping Pong at max feedback)
    for (uint8_t mode = 0; mode < kc::Delay::kModes; ++mode)
    {
        d.Init(g_pool, kSr);
        kc::Delay::Controls c;
        c.mode = mode;
        c.feedback = 1.0f;
        c.amount = 1.0f;
        c.tone = 0.5f;
        c.width = 1.0f;
        d.SetControls(c);
        std::vector<int16_t> z(44100, 0), ol, orr;
        Run(d, z, z, ol, orr);
        int32_t pk = 0;
        for (size_t i = 0; i < ol.size(); ++i)
            pk = std::max(pk, std::max(std::abs((int32_t)ol[i]), std::abs((int32_t)orr[i])));
        CHECK(pk == 0, mode == 0 ? "tape silence -> silence" : "pingpong silence -> silence");
    }

    // 3. Tape Delay: impulse timing (free & synced), WIDTH=0 mono vs WIDTH=1 stereo
    {
        d.Init(g_pool, kSr);
        kc::Delay::Controls c;
        c.mode = kc::Delay::TAPE;
        c.time = 0.5f; // free min = 25 ms (~1102 samples)
        c.feedback = 0.5f;
        c.amount = 0.0f; // clean (no wear)
        c.tone = 0.7f;
        c.width = 0.0f; // exact mono
        d.SetControls(c);
        d.ApplyPending();
        // Let slew settle
        std::vector<int16_t> z(12000, 0), ol, orr;
        Run(d, z, z, ol, orr);

        std::vector<int16_t> imp(8000, 0);
        for (size_t i = 0; i < 32; ++i)
            imp[i] = (int16_t)(16000.0 * std::sin(2.0 * 3.14159265 * (double)i / 32.0));
        Run(d, imp, imp, ol, orr);

        const int32_t expected = d.TapeDelaySamples();
        const size_t pk = PeakIdx(ol, 500, 2000);
        CHECK(std::abs((int32_t)pk - expected) < 60, "tape free 25ms echo timing");

        int32_t max_lr_diff = 0;
        for (size_t i = 0; i < ol.size(); ++i)
            max_lr_diff = std::max(max_lr_diff, std::abs((int32_t)ol[i] - (int32_t)orr[i]));
        CHECK(max_lr_diff == 0, "tape WIDTH=0 must be exact mono");

        // Now WIDTH = 1.0 -> stereo spread (R tap is ~3.9% shorter)
        c.width = 1.0f;
        d.SetControls(c);
        Run(d, imp, imp, ol, orr);
        int32_t stereo_diff = 0;
        for (size_t i = 500; i < 3000; ++i)
            stereo_diff = std::max(stereo_diff, std::abs((int32_t)ol[i] - (int32_t)orr[i]));
        CHECK(stereo_diff > 1000, "tape WIDTH=1 must produce stereo spread");
    }

    // 4. Tape Delay: synced timing (CCW half)
    {
        d.Init(g_pool, kSr);
        kc::Delay::Controls c;
        c.mode = kc::Delay::TAPE;
        c.time = 0.0f; // CCW = longest synced = 2 beats = 2 * 0.25s = 0.50s (22050 samples)
        c.beat_s = 0.25f;
        c.feedback = 0.3f;
        c.amount = 0.0f;
        c.tone = 0.7f;
        d.SetControls(c);
        std::vector<int16_t> z(24000, 0), ol, orr;
        Run(d, z, z, ol, orr);
        CHECK(std::abs(d.TapeDelaySamples() - 22050) < 20, "tape synced 2 beats @ 240bpm = 0.50s");
    }

    // 5. Tape Delay: 110% feedback + max wear + max drive self-oscillates hot and saturated without DC rail
    {
        d.Init(g_pool, kSr);
        kc::Delay::Controls c;
        c.mode = kc::Delay::TAPE;
        c.time = 0.55f;
        c.feedback = 1.0f;
        c.amount = 1.0f; // max wear
        c.drive = 1.0f;  // max drive
        c.tone = 0.5f;
        c.width = 0.8f;
        d.SetControls(c);
        std::vector<int16_t> in(88200, 0), ol, orr;
        for (size_t i = 0; i < 2000; ++i)
            in[i] = (int16_t)(12000.0 * std::sin(2.0 * 3.14159265 * 440.0 * (double)i / kSr));
        Run(d, in, in, ol, orr);
        double late_rms = Rms(ol, 44100, 88200);
        double mean = 0.0;
        for (size_t i = 44100; i < 88200; ++i)
            mean += (double)ol[i];
        mean /= 44100.0 * 32768.0;
        CHECK(late_rms > 0.25 && late_rms < 0.98, "tape max fb+wear+drive sustains hot saturated self-oscillation");
        CHECK(std::fabs(mean) < 0.15, "tape self-oscillation has no DC rail");
    }

    // 6. Tape Delay: TONE darkens at CCW vs CW
    {
        auto measure_hf = [&](float tone) {
            d.Init(g_pool, kSr);
            kc::Delay::Controls c;
            c.mode = kc::Delay::TAPE;
            c.time = 0.5f;
            c.feedback = 0.4f;
            c.amount = 0.0f;
            c.tone = tone;
            c.width = 0.0f;
            d.SetControls(c);
            std::vector<int16_t> z(12000, 0), ol, orr;
            Run(d, z, z, ol, orr);
            std::vector<int16_t> in(8000, 0);
            for (size_t i = 0; i < 1000; ++i)
                in[i] = (int16_t)(10000.0 * std::sin(2.0 * 3.14159265 * 4000.0 * (double)i / kSr));
            Run(d, in, in, ol, orr);
            return Rms(ol, 1000, 6000);
        };
        double dark = measure_hf(0.05f);
        double bright = measure_hf(0.85f);
        CHECK(bright > dark * 2.5, "tape TONE CCW darkens 4kHz vs CW");
    }

    // 7. Tape Delay: Freeze = infinite repeat (holds level with silence in, decays after unfreeze)
    {
        d.Init(g_pool, kSr);
        kc::Delay::Controls c;
        c.mode = kc::Delay::TAPE;
        c.time = 0.55f; // ~50 ms
        c.feedback = 0.35f;
        c.amount = 0.0f;
        c.tone = 0.7f;
        c.width = 0.5f;
        d.SetControls(c);
        std::vector<int16_t> z(12000, 0), ol, orr;
        Run(d, z, z, ol, orr);

        std::vector<int16_t> burst(2048, 0);
        for (size_t i = 0; i < burst.size(); ++i)
            burst[i] = (int16_t)(14000.0 * std::sin(2.0 * 3.14159265 * 330.0 * (double)i / kSr));
        Run(d, burst, burst, ol, orr);

        // Freeze with silence input for 2 seconds
        d.SetFreeze(true);
        std::vector<int16_t> sil(88200, 0);
        Run(d, sil, sil, ol, orr);
        double r_early = Rms(ol, 4096, 22050);
        double r_late = Rms(ol, 66150, 88200);
        CHECK(r_early > 0.05, "tape freeze holds audio");
        CHECK(std::fabs(r_late - r_early) / r_early < 0.05, "tape freeze is lossless over 2 s");

        // Unfreeze -> decays away
        d.SetFreeze(false);
        Run(d, sil, sil, ol, orr);
        double r_after = Rms(ol, 66150, 88200);
        CHECK(r_after < r_late * 0.02, "tape decays cleanly after unfreeze");
    }

    // 8. Ping Pong: L -> R -> L bounce, WIDTH=0 mono, SKEW bipolar L/R offset
    {
        d.Init(g_pool, kSr);
        kc::Delay::Controls c;
        c.mode = kc::Delay::PING_PONG;
        c.time = 0.55f;
        c.feedback = 0.6f;
        c.amount = 0.5f; // noon = symmetric SKEW
        c.tone = 0.9f;
        c.width = 1.0f; // full ping-pong (input into L only)
        d.SetControls(c);
        std::vector<int16_t> z(24000, 0), ol, orr;
        Run(d, z, z, ol, orr);
        CHECK(d.PingPongDelayL() == d.PingPongDelayR(), "pingpong noon SKEW is symmetric");

        const int32_t dly = d.PingPongDelayL();
        std::vector<int16_t> imp((size_t)(dly * 4), 0);
        for (size_t i = 0; i < 32; ++i)
            imp[i] = (int16_t)(18000.0 * std::sin(2.0 * 3.14159265 * (double)i / 32.0));
        Run(d, imp, imp, ol, orr);

        // Echo 1 at ~dly should be in L, silent in R
        double e1_l = Rms(ol, (size_t)(dly - 64), (size_t)(dly + 128));
        double e1_r = Rms(orr, (size_t)(dly - 64), (size_t)(dly + 128));
        // Echo 2 at ~2*dly should be in R, silent in L
        double e2_l = Rms(ol, (size_t)(2 * dly - 64), (size_t)(2 * dly + 128));
        double e2_r = Rms(orr, (size_t)(2 * dly - 64), (size_t)(2 * dly + 128));
        CHECK(e1_l > 0.05 && e1_r < 0.002, "pingpong echo 1 on L only");
        CHECK(e2_r > 0.02 && e2_l < 0.002, "pingpong echo 2 bounces to R only");

        // WIDTH = 0 -> exact mono when SKEW = noon (fresh buffer so no leftover WIDTH=1 tail)
        d.Init(g_pool, kSr);
        c.width = 0.0f;
        d.SetControls(c);
        Run(d, z, z, ol, orr);
        Run(d, imp, imp, ol, orr);
        int32_t max_diff = 0;
        for (size_t i = 0; i < ol.size(); ++i)
            max_diff = std::max(max_diff, std::abs((int32_t)ol[i] - (int32_t)orr[i]));
        CHECK(max_diff == 0, "pingpong WIDTH=0 symmetric is exact mono");

        // SKEW CW shortens R; SKEW CCW shortens L
        c.amount = 1.0f;
        d.SetControls(c);
        Run(d, z, z, ol, orr);
        CHECK(d.PingPongDelayR() < (d.PingPongDelayL() * 6) / 10, "pingpong CW SKEW shortens R");

        c.amount = 0.0f;
        d.SetControls(c);
        Run(d, z, z, ol, orr);
        CHECK(d.PingPongDelayL() < (d.PingPongDelayR() * 6) / 10, "pingpong CCW SKEW shortens L");
    }

    // 9. Ping Pong: Freeze = infinite cross-fed repeat
    {
        d.Init(g_pool, kSr);
        kc::Delay::Controls c;
        c.mode = kc::Delay::PING_PONG;
        c.time = 0.55f;
        c.feedback = 0.4f;
        c.amount = 0.5f;
        c.tone = 0.85f;
        c.width = 1.0f;
        d.SetControls(c);
        std::vector<int16_t> z(24000, 0), ol, orr;
        Run(d, z, z, ol, orr);

        std::vector<int16_t> burst(2048, 0);
        for (size_t i = 0; i < burst.size(); ++i)
            burst[i] = (int16_t)(16000.0 * std::sin(2.0 * 3.14159265 * 440.0 * (double)i / kSr));
        Run(d, burst, burst, ol, orr);

        d.SetFreeze(true);
        std::vector<int16_t> sil(88200, 0);
        Run(d, sil, sil, ol, orr);
        double r_early = Rms(ol, 4096, 22050) + Rms(orr, 4096, 22050);
        double r_late = Rms(ol, 66150, 88200) + Rms(orr, 66150, 88200);
        CHECK(r_early > 0.05, "pingpong freeze holds audio");
        CHECK(std::fabs(r_late - r_early) / r_early < 0.08, "pingpong freeze is lossless over 2 s");

        d.SetFreeze(false);
        Run(d, sil, sil, ol, orr);
        double r_after = Rms(ol, 66150, 88200) + Rms(orr, 66150, 88200);
        CHECK(r_after < r_late * 0.02, "pingpong decays cleanly after unfreeze");
        c.drive = 1.0f;
        d.SetControls(c);
        Run(d, sil, sil, ol, orr);
    }

    // 9b. Tape Delay: independent DRIVE saturates cleanly with WEAR=0
    {
        auto run_drive = [&](float drv) {
            d.Init(g_pool, kSr);
            kc::Delay::Controls c;
            c.mode = kc::Delay::TAPE;
            c.time = 0.5f;
            c.feedback = 0.3f;
            c.amount = 0.0f; // zero wear
            c.drive = drv;
            c.tone = 0.8f;
            c.width = 0.0f;
            d.SetControls(c);
            std::vector<int16_t> z(12000, 0), ol, orr;
            Run(d, z, z, ol, orr);
            std::vector<int16_t> in(8000, 0);
            for (size_t i = 0; i < 4000; ++i)
                in[i] = (int16_t)(8000.0 * std::sin(2.0 * 3.14159265 * 220.0 * (double)i / kSr));
            Run(d, in, in, ol, orr);
            // Measure 3rd harmonic (660 Hz) relative to fundamental (220 Hz) on echo
            double re1 = 0, im1 = 0, re3 = 0, im3 = 0;
            const size_t st = 1500, len = 2400;
            for (size_t i = 0; i < len; ++i)
            {
                double v = (double)ol[st + i];
                re1 += v * std::cos(2.0 * 3.14159265 * 220.0 * (double)i / kSr);
                im1 += v * std::sin(2.0 * 3.14159265 * 220.0 * (double)i / kSr);
                re3 += v * std::cos(2.0 * 3.14159265 * 660.0 * (double)i / kSr);
                im3 += v * std::sin(2.0 * 3.14159265 * 660.0 * (double)i / kSr);
            }
            return std::hypot(re3, im3) / (std::hypot(re1, im1) + 1e-6);
        };
        double clean_h3 = run_drive(0.0f);
        double hot_h3 = run_drive(1.0f);
        CHECK(hot_h3 > clean_h3 * 4.0 && hot_h3 > 0.15, "tape independent DRIVE adds saturation harmonics with WEAR=0");
    }

    // 9c. Varispeed SPEED (SHIFT+POT_4): +-12 st shifts frozen 440 Hz tape loop to 880 Hz / 220 Hz
    {
        auto measure_freq = [&](float pitch_st) {
            d.Init(g_pool, kSr);
            kc::Delay::Controls c;
            c.mode = kc::Delay::TAPE;
            c.time = 0.65f; // ~100 ms loop
            c.feedback = 0.3f;
            c.amount = 0.0f;
            c.drive = 0.0f;
            c.tone = 0.85f;
            c.width = 1.0f;
            c.pitch_st = 0.0f;
            d.SetControls(c);
            std::vector<int16_t> z(12000, 0), ol, orr;
            Run(d, z, z, ol, orr);

            // Record a clean 440 Hz sine at 1x speed
            std::vector<int16_t> rec(8192, 0);
            for (size_t i = 0; i < rec.size(); ++i)
                rec[i] = (int16_t)(16000.0 * std::sin(2.0 * 3.14159265 * 440.0 * (double)i / kSr));
            Run(d, rec, rec, ol, orr);

            // Freeze and set varispeed pitch_st
            d.SetFreeze(true);
            c.pitch_st = pitch_st;
            d.SetControls(c);
            std::vector<int16_t> sil(16384, 0);
            Run(d, sil, sil, ol, orr);

            // Find strongest frequency via coarse DFT scan (immune to loop-seam wrap)
            double best_f = 0.0, best_mag = -1.0;
            const size_t st = 6000, len = 4096;
            for (double f = 180.0; f <= 950.0; f += 5.0)
            {
                double re = 0.0, im = 0.0;
                for (size_t i = 0; i < len; ++i)
                {
                    double ang = 2.0 * 3.14159265 * f * (double)i / kSr;
                    re += (double)ol[st + i] * std::cos(ang);
                    im += (double)ol[st + i] * std::sin(ang);
                }
                double mag = re * re + im * im;
                if (mag > best_mag)
                {
                    best_mag = mag;
                    best_f = f;
                }
            }
            return best_f;
        };
        double f0 = measure_freq(0.0f);
        double f_up = measure_freq(12.0f);
        double f_dn = measure_freq(-12.0f);
        CHECK(std::fabs(f0 - 440.0) < 15.0, "varispeed 0 st stays at 440 Hz");
        CHECK(std::fabs(f_up - 880.0) < 20.0, "varispeed +12 st shifts frozen loop to 880 Hz");
        CHECK(std::fabs(f_dn - 220.0) < 15.0, "varispeed -12 st shifts frozen loop to 220 Hz");
    }

    // 10. Mode switch clears incrementally + random control sweep under ASan/UBSan
    {
        d.Init(g_pool, kSr);
        uint32_t rng = 0x12345678u;
        auto rnd01 = [&]() {
            rng ^= rng << 13;
            rng ^= rng >> 17;
            rng ^= rng << 5;
            return (float)(rng & 0xFFFFu) / 65535.0f;
        };
        int16_t il[kBlock], ir[kBlock], ol[kBlock], orr[kBlock];
        for (int blk = 0; blk < 1000; ++blk)
        {
            if (blk % 50 == 0)
            {
                kc::Delay::Controls c;
                c.time = rnd01();
                c.feedback = rnd01();
                c.amount = rnd01();
                c.tone = rnd01();
                c.width = rnd01();
                c.drive = rnd01();
                c.pitch_st = (rnd01() * 2.0f - 1.0f) * 24.0f;
                c.mode = (uint8_t)(blk / 250 % 2);
                c.beat_s = 0.15f + 0.8f * rnd01();
                d.SetControls(c);
                d.SetFreeze((blk % 150) == 100);
            }
            for (size_t i = 0; i < kBlock; ++i)
            {
                il[i] = (int16_t)((rnd01() * 2.0f - 1.0f) * 20000.0f);
                ir[i] = (int16_t)((rnd01() * 2.0f - 1.0f) * 20000.0f);
            }
            d.ApplyPending();
            d.Process(il, ir, ol, orr, kBlock);
        }
        CHECK(true, "random sweep completed cleanly");
    }

    if (g_fail)
    {
        std::fprintf(stderr, "test_delay: %d FAILED\n", g_fail);
        return 1;
    }
    std::printf("test_delay: all checks passed\n");
    return 0;
}
