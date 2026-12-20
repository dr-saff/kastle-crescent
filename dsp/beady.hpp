// SPDX-License-Identifier: MIT
// Kastle Crescent — BEADY: fixed-point port of Crescent's Beady granular / delay engine
// (Crescent `crescent/fx.c`, FX_GRAIN_BEADS, itself a homage to Mutable Instruments Beads).
//
// Runs on an RP2040 Cortex-M0+ (no FPU): the per-sample path is integer only (q15 audio, Q12 buffer positions,
// Q16 phases). Floats are used only at control rate (SetControls) and when a grain is spawned (<= ~130 Hz).
// Header-only, no SDK dependencies, so it also builds on the host for tests.
//
// Controls (all 0..1 floats, see docs/UI.md):
//   time     TIME pot: granular zone [0, kDelayZone) = TIME + SIZE macro; [kDelayZone, 1] = delay mode, tempo-synced
//   feedback FEEDBACK pot
//   density  AMOUNT pot: CCW regular, noon = one grain per clock tick, CW random
//   shape    X: grain envelope SQR -> DECAY -> BELL -> SWELL (tap envelope in delay mode)
//   random   Y: bipolar -1..1 attenurandomizer (CW scatter, CCW sparse outliers);
//            in delay mode CCW = tone (dark), CW = time/pitch drift (noon = clean, open)
//   quality  shade: COLD, SUNNY, TAPE, SCORCH
//
// The same engine also runs Cloudy GRANULAR (Controls::cloud, as Crescent's FX_GRAIN_CLOUD shares fx_grain_*):
//   time = POSITION, density = DENSITY, size = SIZE, shape = TEXTURE (grain shape below 0.75), stereo = pan spread,
//   quality COLD = HI-FI, SCORCH = LO-FI (u-law, double length, no wow/flutter). No delay mode, fixed low grain jitter.
#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <atomic>
#include <cstring>

#ifndef KC_FASTCODE
#define KC_FASTCODE
#endif
#ifndef KC_FASTDATA
#define KC_FASTDATA  // read-only tables read per sample (the firmware places them in RAM)
#endif

namespace kc
{

namespace beady_detail
{
static inline int32_t clamp_i(int32_t x, int32_t lo, int32_t hi) { return x < lo ? lo : (x > hi ? hi : x); }
static inline float clamp_f(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

// Crescent fx_soft_clip in q15 (input may exceed +-1.0): unity slope at 0, smooth knee to +-1.0 at |x| = 2.5.
static inline int32_t soft_clip_q15(int32_t x)
{
    int32_t ax = x < 0 ? -x : x;
    if (ax >= 81920)
        return x > 0 ? 32767 : -32767;
    int32_t inner = 10486 - ((1049 * ax) >> 15);  // 0.32 - 0.032 * ax
    int32_t fac = 32768 - ((ax * inner) >> 15);   // 1 - ax * inner
    int32_t y = (x * fac) >> 15;
    return clamp_i(y, -32767, 32767);
}

// Parabolic sine of a Q16 phase (0..65535 = one cycle), q15 result. Crescent fx_fast_sin01.
static inline int32_t fast_sin_q16(uint32_t ph)
{
    int32_t t = (int32_t)(ph & 0xFFFF) * 2 - 65536;  // -65536..65534 (Q16, -1..1)
    int32_t at = t < 0 ? -t : t;
    // -4 * t * (1 - |t|)  in Q15:  (t>>1) * ((65536 - at)>>1) >> 13, fits 32 bits (<= 2^30)
    return -(((t >> 1) * ((65536 - at) >> 1)) >> 13);
}

/// (x * a) >> 15 with 32-bit multiplies only (0 <= a <= 32767, |x| < 2^30)
static inline int32_t mul15(int32_t x, int32_t a) { return (x >> 15) * a + (((x & 0x7FFF) * a) >> 15); }
/// (x * a) >> 16 with 32-bit multiplies only (0 <= x < 2^30, 0 <= a < 2^19)
static inline int32_t mul16u(uint32_t x, uint32_t a)
{
    return (int32_t)((x >> 16) * a + (((x & 0xFFFFu) * (a >> 16)) + (((x & 0xFFFFu) * (a & 0xFFFFu)) >> 16)));
}

KC_FASTDATA static const uint16_t kUlawDec[128] = {
    0, 16, 33, 49, 66, 84, 101, 119, 137, 155, 174, 193, 212, 232, 252, 272,
    293, 313, 335, 356, 378, 401, 424, 447, 470, 494, 519, 544, 569, 595, 621, 648,
    676, 704, 732, 761, 791, 821, 852, 883, 915, 948, 982, 1016, 1051, 1087, 1123, 1161,
    1199, 1238, 1278, 1319, 1361, 1404, 1448, 1493, 1539, 1587, 1636, 1685, 1737, 1789, 1844, 1899,
    1956, 2015, 2075, 2138, 2202, 2268, 2336, 2406, 2478, 2553, 2630, 2710, 2792, 2877, 2965, 3056,
    3151, 3249, 3350, 3456, 3565, 3679, 3798, 3921, 4050, 4184, 4324, 4470, 4624, 4784, 4952, 5128,
    5314, 5508, 5714, 5930, 6159, 6401, 6658, 6930, 7220, 7529, 7858, 8211, 8589, 8996, 9436, 9910,
    10426, 10987, 11601, 12274, 13017, 13840, 14758, 15787, 16948, 18271, 19790, 21553, 23623, 26088, 29075, 32767};
}  // namespace beady_detail

class Beady
{
public:
    enum Quality : uint8_t
    {
        COLD = 0,   // 16-bit, full rate
        SUNNY = 1,  // 12-bit, 3/4 rate
        TAPE = 2,   // 16-bit, 1/2 rate, warm soft clip
        SCORCH = 3, // 8-bit u-law, 1/2 rate, wow/flutter, hot saturation
        QUALITY_COUNT = 4
    };

    static constexpr int kGrains = 8;
    static constexpr float kDelayZone = 0.85f;  // TIME at/above this = delay mode
    static constexpr uint32_t kBufBytes = 131072; // 64 Ki int16 samples (or 128 Ki u-law bytes)
    static constexpr uint32_t kClearChunk = 4096; // bytes cleared per audio block after a reset

    struct Controls
    {
        float time = 0.4f;
        float feedback = 0.0f;
        float density = 0.3f;
        float shape = 0.5f;
        float random = 0.0f;
        uint8_t quality = COLD;
        float beat_s = 0.5f;  // clock period (one beat) for the synced delay mode
        float pitch_st = 0.0f;   // grain transposition, semitones (-24..24); not applied in delay mode
        // Cloudy GRANULAR
        bool cloud = false;
        float size = 0.65f;      // grain SIZE (both modes): Beady = Beads law (< 1/3 reverse), Cloudy 20 ms .. ~1.07 s
        float stereo = 0.5f;     // pan spread 0..1
        float grain_rnd = 0.25f; // position / size / pitch jitter (Crescent's GRAIN RND default)
    };

    /// @param mem  at least kBufBytes bytes, 4-byte aligned (shared audio pool)
    void Init(void *mem, float sample_rate)
    {
        sr_ = sample_rate;
        buf_ = static_cast<int16_t *>(mem);
        // u-law encoder LUT on |x| >> 6 (0..511)
        for (int i = 0; i < 512; ++i)
        {
            float ax = (float)i / 511.0f;
            float y = (ax * 16.0f) / (1.0f + 15.0f * ax);
            int q = (int)(y * 127.0f + 0.5f);
            ulaw_enc_[i] = (int8_t)(q > 127 ? 127 : q);
        }
        // 1/sqrt(w) for w = 1..16 in 1/8 steps (index = wsum_q15 >> 12), q15
        for (int i = 0; i < 129; ++i)
        {
            float w = (float)i / 8.0f;
            float g = w > 1.0f ? 1.0f / std::sqrt(w) : 1.0f;
            rsqrt_lut_[i] = (int16_t)(g * 32767.0f);
        }
        rng_ = 0x42454144u;
        Reset(COLD);
        std::memset(buf_, 0, kBufBytes);
        clear_pos_ = kBufBytes;
        SetControls(Controls{});
        ApplyPending();
    }

    /// Clears the buffer and all state (RESET input / quality change).
    void Reset(uint8_t quality)
    {
        q_ = quality < QUALITY_COUNT ? quality : (uint8_t)COLD;
        clear_pos_ = 0;  // buffer is cleared incrementally by Process() (keeps the audio IRQ short)
        cap_ = (q_ == SCORCH) ? kBufBytes : kBufBytes / 2;
        mask_ = cap_ - 1;
        wp_ = 0;
        for (auto &g : grains_)
            g.active = false;
        fb_l_ = fb_r_ = 0;
        declick_l_ = declick_r_ = 0;
        dc_x_ = dc_y_ = 0;
        lp_fb_ = 0;
        lim_env_ = 32767;
        aa_in_ = 0;
        aa_out_[0] = aa_out_[1] = 0;
        tone_lp_[0] = tone_lp_[1] = 0;
        gain_ = 32767;
        next_spawn_ = 0;
        phase3_ = 0;
        half_ = 0;
        delay_xfade_ = 0;
        bd_back_ = (int32_t)(4u << 12);
        drift_back_q12_ = bd_back_;
        head_ph_ = 0;
        tap_ph_ = 0;
        wow_ph_ = flut_ph_ = 0;
        rw_[0] = rw_[1] = RandomWalk{};
        pending_reset_ = false;
        frz_ofs_ = 0;
        frz_inc_ = (int32_t)(4096.0f * RateScale(q_));
    }

    /// Control-rate update (UI loop). Float math is fine here. Call ApplyPending() from the audio thread.
    /// Returns false (and does nothing) if the previous update has not been consumed yet: retry next UI loop.
    bool SetControls(const Controls &c)
    {
        using namespace beady_detail;
        if (pending_dirty_)
            return false;
        Params p;
        p.quality = c.quality < QUALITY_COUNT ? c.quality : (uint8_t)COLD;
        const float rscale = RateScale(p.quality);
        const float max_s = MaxSeconds(p.quality);
        const float t = clamp_f(c.time, 0.0f, 1.0f);
        p.cloud = c.cloud;
        p.wow = p.quality == SCORCH && !c.cloud;
        p.delay_mode = !c.cloud && t >= kDelayZone;
        p.pos = t;
        p.cl_size_s = 0.02f * std::exp2(clamp_f(c.size, 0.0f, 1.0f) * 5.75f);
        p.cl_jr = clamp_f(c.grain_rnd, 0.0f, 1.0f);
        p.stereo = clamp_f(c.stereo, 0.0f, 1.0f);
        // Granular zone: TIME = how far back; SIZE independent (MODE + TIME), Beads law: < 1/3 = reverse grains
        float u = clamp_f(t / kDelayZone, 0.0f, 1.0f);
        p.time_n = clamp_f(std::exp2(u * std::log2(max_s / 0.010f)) * 0.010f / max_s, 0.0f, 1.0f);
        p.size_k = clamp_f(c.size, 0.0f, 1.0f) * 0.965f;
        p.pitch_st = clamp_f(c.pitch_st, -24.0f, 24.0f);
        p.pitch_ratio = std::exp2(p.pitch_st / 12.0f);
        // Delay mode: tempo-synced divisions of the beat across the zone
        static const float kDiv[8] = {0.125f, 0.25f, 0.375f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f};
        int di = (int)((t - kDelayZone) / (1.0f - kDelayZone) * 8.0f);
        di = di < 0 ? 0 : (di > 7 ? 7 : di);
        float dly_s = clamp_f(c.beat_s * kDiv[di], 0.010f, max_s * 0.98f);
        // DENSITY: Crescent law (|k - 0.5| * 2, noon detent = clock-seeded grains)
        const float k2 = clamp_f(c.density, 0.0f, 1.0f);
        float d = std::fabs(k2 - 0.5f) * 2.0f;
        p.clock_seed = d < 0.06f;
        p.random_rate = k2 > 0.5f;
        float rate_hz = p.clock_seed ? 0.0f : 0.5f * std::exp2((d - 0.06f) / 0.94f * 8.0f);
        p.spawn_period = rate_hz > 0.01f ? (int32_t)(sr_ / rate_hz) : 0;
        // In delay mode, DENSITY CCW = clock-div ratios, CW = L/R time spread (Crescent)
        static const float kDivR[6] = {0.25f, 0.333333f, 0.5f, 0.666667f, 0.75f, 1.0f};
        float div_r = 1.0f, r_scale = 1.0f;
        if (k2 < 0.47f)
        {
            int i = (int)(k2 * (6.0f / 0.47f));
            div_r = kDivR[i < 0 ? 0 : (i > 5 ? 5 : i)];
        }
        else if (k2 > 0.53f)
        {
            r_scale = 1.0f - (k2 - 0.53f) * 0.78f;
        }
        float tb = dly_s * sr_ * rscale * div_r;
        float maxb = (float)(Capacity(p.quality) - 8u);
        p.target_back_q12 = (int32_t)(clamp_f(tb, 8.0f, maxb) * 4096.0f);
        p.r_scale_q15 = (int32_t)(r_scale * 32767.0f);
        p.base_back_s = dly_s;
        // Feedback
        const float fb = clamp_f(c.feedback, 0.0f, 1.0f);
        p.fb_scale_q12 = (int32_t)(fb * 1.15f * 4096.0f);
        p.fb_sat_w_q15 = (int32_t)((0.45f + 0.55f * fb) * 32767.0f);
        static const float kLp[4] = {0.98f, 0.86f, 0.68f, 0.42f};
        static const float kDrive[4] = {1.00f, 1.20f, 1.40f, 1.75f};
        p.lp_c_q12 = (int32_t)(kLp[p.quality] * 4096.0f);
        p.drive_q12 = (int32_t)(kDrive[p.quality] * 4096.0f);
        p.rc_q12 = (int32_t)((p.quality == SCORCH ? 0.55f : 0.75f) * 4096.0f);
        // Shape / tap envelope
        p.shape = clamp_f(c.shape, 0.0f, 1.0f);
        if (c.cloud)  // TEXTURE: lower 3/4 = grain shape up to BELL (the top quarter is Cloudy's diffuser)
            p.shape = p.shape < 0.75f ? p.shape * (0.66f / 0.75f) : 0.66f;
        float tap_pw = clamp_f(p.shape, 0.12f, 0.95f);
        p.tap_on = p.shape > 0.12f;
        p.tap_pw_q16 = (uint32_t)(tap_pw * 65536.0f);
        p.tap_inv_pw = (int32_t)(32767.0f / tap_pw);          // q15 per Q16-phase unit after >> 16
        p.tap_inv_1mpw = (int32_t)(32767.0f / (1.0f - tap_pw));
        p.tap_depth_q15 = (int32_t)(clamp_f((p.shape - 0.12f) * 1.15f, 0.0f, 1.0f) * 32767.0f);
        // Random (Y): one bipolar knob drives the 4 Beads attenurandomizers (pitch scatter scaled down)
        // noon dead zone (+-3 %) so pot jitter around noon can't toggle the delay-mode drift on and off
        float r = clamp_f(c.random, -1.0f, 1.0f);
        r = r > 0.03f ? (r - 0.03f) / 0.97f : (r < -0.03f ? (r + 0.03f) / 0.97f : 0.0f);
        p.rnd[0] = r;
        p.rnd[1] = r;
        p.rnd[2] = r * 0.25f;
        p.rnd[3] = r;
        // Delay mode (docs/UI.md): Y CCW = tone (noon open -> fully CCW dark), Y CW = time/pitch drift
        float bw = r < 0.0f ? 1.0f + r : 1.0f;
        p.tone_c_q12 = (int32_t)((0.05f + 0.95f * bw * bw) * 4096.0f);
        p.drift_t = r > 0.0f ? r : 0.0f;
        p.drift_p = r > 0.0f ? r * 0.25f : 0.0f;
        p.drift_on = r > 0.0f;
        pending_ = p;
        std::atomic_signal_fence(std::memory_order_release);  // pending_ is complete before the flag is seen
        pending_dirty_ = true;
        return true;
    }

    /// Audio thread: adopt the latest controls (call once per block, before Process()).
    void ApplyPending()
    {
        if (!pending_dirty_)
            return;
        std::atomic_signal_fence(std::memory_order_acquire);
        uint8_t old_q = p_.quality;
        p_ = pending_;
        std::atomic_signal_fence(std::memory_order_release);
        pending_dirty_ = false;
        if (p_.quality != old_q || q_ != p_.quality)
            pending_reset_ = true;
        if (pending_reset_)
        {
            Reset(p_.quality);
            bd_back_ = drift_back_q12_ = p_.target_back_q12;
        }
    }

    /// Clears the buffer (RESET input).
    void Clear() { Reset(q_); }

    /// One clock tick (Kastle tempo): seeds a grain when DENSITY is at its noon detent.
    void ClockTick() { clock_tick_ = true; }

    void SetFreeze(bool f) { freeze_ = f; }

    /// Mono input (q15), stereo wet output (q15). n frames.
    KC_FASTCODE
#ifdef __GNUC__
    __attribute__((optimize("no-unswitch-loops")))
#endif
    void Process(const int16_t *in_l, const int16_t *in_r, int16_t *out_l, int16_t *out_r, size_t n)
    {
        using namespace beady_detail;
        const int32_t cap = (int32_t)cap_;
        const uint32_t mask = mask_;
        const int32_t maxb_q12 = (cap - 6) << 12;
        const bool ulaw = q_ == SCORCH;
        const int32_t tgt_d = p_.delay_mode ? 32767 : 0;
        static const int32_t kRateQ12[4] = {4096, 3072, 2048, 2048};
        static const uint32_t kWinB[4] = {2640u, 1980u, 1320u, 1320u};
        const int32_t rscale_q12 = kRateQ12[q_ & 3];
        const uint32_t win_b = kWinB[q_ & 3];  // pitch window (buffer samp)
        bool clock_now = clock_tick_;
        clock_tick_ = false;
        if (clear_pos_ < kBufBytes)
        {
            std::memset(reinterpret_cast<uint8_t *>(buf_) + clear_pos_, 0, kClearChunk);
            clear_pos_ += kClearChunk;
            for (size_t si = 0; si < n; ++si)
                out_l[si] = out_r[si] = 0;
            return;
        }

        for (size_t si = 0; si < n; ++si)
        {
            const int32_t in_m = ((int32_t)in_l[si] + (int32_t)in_r[si]) >> 1;
            int32_t gl = 0, gr = 0;

            // Control-rate updates every 16 samples: wow/flutter (SCORCH), delay random walks
            if ((ctl_cnt_++ & 15u) == 0u)
            {
                if (p_.wow)
                {
                    wow_ph_ += (uint32_t)(0.95f * 16.0f / 44000.0f * 65536.0f);
                    flut_ph_ += (uint32_t)(6.7f * 16.0f / 44000.0f * 65536.0f);
                    // 28 + 6 buffer samples of modulation, scaled by rate (0.5 for SCORCH), in Q12
                    wow_off_q12_ = (fast_sin_q16(wow_ph_) * 14 + fast_sin_q16(flut_ph_) * 3) >> 3;  // (x/32768)*14*4096
                }
                else
                {
                    wow_off_q12_ = 0;
                }
                if (delay_xfade_ > 32)
                    UpdateDelayWalk();
            }

            // Feedback conditioning: DC blocker + media LPF + saturation + limiter, then write.
            {
                int32_t fb_mono = (fb_l_ + fb_r_) >> 1;
                int32_t x8 = fb_mono * 256;                      // Q23
                int32_t y = x8 - dc_x_ + dc_y_ - (dc_y_ >> 8);   // 0.996 pole
                dc_x_ = x8;
                dc_y_ = y;
                int32_t dc = y >> 8;
                lp_fb_ += ((dc - lp_fb_) * p_.lp_c_q12) >> 12;
                int32_t fb_in = in_m + ((lp_fb_ * p_.fb_scale_q12) >> 12);
                if (p_.drive_q12 > 4137)
                {
                    int32_t sat = soft_clip_q15((fb_in * p_.drive_q12) >> 12);
                    fb_in = in_m + (((sat - in_m) * p_.fb_sat_w_q15) >> 15);
                }
                if ((si & 7u) == 0u)
                {
                    int32_t a = fb_in < 0 ? -fb_in : fb_in;
                    int32_t tgt = a > 30147 ? (int32_t)((30147u * 32767u) / (uint32_t)a) : 32767;  // 0.92 / a
                    int32_t diff = tgt - lim_env_;
                    lim_env_ += tgt < lim_env_ ? ((diff * 15729) >> 15) : (diff >> 8);              // 0.48 / 0.004
                }
                fb_in = (clamp_i(fb_in, -65535, 65535) * lim_env_) >> 15;
                wrote_ = freeze_ ? false : Write(fb_in);
            }
            const uint32_t wp_q12 = wp_ << 12;
            // lower-rate qualities write the buffer every 4/3 or 2 output samples: the delay heads read at the
            // write position plus the time elapsed since the last write (a fixed head on wp_ alone would step,
            // i.e. a zero-order hold at the buffer rate, heard as grit / aliasing)
            uint32_t wp_rd_q12;
            if (q_ == SUNNY)
            {
                // writes at cycle phases 0, 2, 3 (times 0, 1 1/3, 2 2/3): a uniform 0.75-sample read step
                static const int32_t kSunnyOfs[4] = {-4096, -1024, -2048, -3072};
                wp_rd_q12 = wp_q12 + (uint32_t)kSunnyOfs[phase3_ & 3];
            }
            else
            {
                since_w_ = wrote_ ? 0 : (since_w_ < 4 ? since_w_ + 1 : 4);
                const int32_t w_frac = since_w_ * rscale_q12;
                wp_rd_q12 = wp_q12 + (uint32_t)(w_frac > 4095 ? 4095 : w_frac);
            }

            // Granular <-> delay crossfade (~80 ms)
            if (delay_xfade_ != tgt_d)
            {
                int32_t step = (tgt_d - delay_xfade_) >> 9;
                if (step == 0)
                    step = tgt_d > delay_xfade_ ? 1 : -1;
                delay_xfade_ += step;
                if (tgt_d == 0 && delay_xfade_ < 33)
                    delay_xfade_ = 0;
                if (tgt_d == 32767 && delay_xfade_ > 32734)
                    delay_xfade_ = 32767;
            }

            // --- Granular path ---
            if (delay_xfade_ < 32734)
            {
                bool want = false;
                if (p_.clock_seed)
                {
                    if (clock_now && si == 0)
                        want = true;
                }
                else if (p_.spawn_period > 0)
                {
                    if (--next_spawn_ <= 0)
                    {
                        want = true;
                        next_spawn_ = p_.random_rate ? mul16u((uint32_t)p_.spawn_period * 2u, Rand() & 0xFFFFu)
                                                     : p_.spawn_period;
                        if (next_spawn_ < 1)
                            next_spawn_ = 1;
                    }
                }
                if (want)
                    Spawn();

                int32_t wsum = 0;
#ifdef __GNUC__
#pragma GCC unroll 1
#endif
                for (int gi = 0; gi < kGrains; ++gi)
                {
                    Grain &g = grains_[gi];
                    if (!g.active)
                        continue;
                    int32_t env = EnvStep(g);
                    if (!g.active)
                        continue;
                    // distance behind the write head (Q12): if the grain hits the write head or buffer tail,
                    // declick it out smoothly rather than teleporting across the buffer (which clicks)
                    int32_t back = (int32_t)((wp_q12 - g.rp) & ((mask << 12) | 0xFFF));
                    int32_t rb = back + wow_off_q12_;
                    if (rb < (2 << 12) || rb > maxb_q12)
                    {
                        declick_l_ += g.last_l;
                        declick_r_ += g.last_r;
                        g.last_l = g.last_r = 0;
                        g.last_env = 0;
                        g.active = false;
                        continue;
                    }
                    int32_t smp = ReadQ12(wp_q12 - (uint32_t)rb, ulaw, mask);
                    smp = (smp * env) >> 15;
                    const int32_t sl = (smp * g.pan_l) >> 15;
                    const int32_t sr = (smp * g.pan_r) >> 15;
                    g.last_l = sl;
                    g.last_r = sr;
                    g.last_env = env;
                    gl += sl;
                    gr += sr;
                    wsum += env;
                    g.rp += (uint32_t)g.inc;
                }
                if (declick_l_ | declick_r_)
                {
                    gl += declick_l_;
                    gr += declick_r_;
                    // ~2.9 ms exponential decay (x *= 127/128), rounds toward zero so it settles cleanly
                    declick_l_ -= (declick_l_ >> 7) + (declick_l_ > 0 ? 1 : (declick_l_ < 0 ? -1 : 0));
                    declick_r_ -= (declick_r_ >> 7) + (declick_r_ > 0 ? 1 : (declick_r_ < 0 ? -1 : 0));
                }
                if ((si & 7u) == 0u)
                {
                    int32_t wi = wsum >> 12;  // 1/8 steps of 1.0
                    gain_tgt_ = rsqrt_lut_[wi > 128 ? 128 : wi];
                }
                gain_ += (gain_tgt_ - gain_) >> 9;
                int32_t gs = ((gain_ * 27853) >> 15) >> 4;  // 0.85, 11-bit so 8 summed grains can't overflow
                gl = clamp_i((gl * gs) >> 11, -32767, 32767);
                gr = clamp_i((gr * gs) >> 11, -32767, 32767);
            }

            // --- Delay path (TIME in the delay zone) ---
            if (delay_xfade_ > 32)
            {
                const int32_t tgt_back = p_.drift_on ? drift_back_q12_ : p_.target_back_q12;
                bd_back_ += (tgt_back - bd_back_) >> 11;
                int32_t dl, dr;
                // Frozen: the write head stops, so the read heads loop over the last delay period instead
                int32_t floop = 0;
                if (freeze_)
                {
                    frz_ofs_ += frz_inc_;
                    if (frz_ofs_ >= bd_back_)
                        frz_ofs_ -= bd_back_;
                    floop = frz_ofs_;
                }
                else
                    frz_ofs_ = 0;
                int32_t bl = bd_back_ - floop + wow_off_q12_;
                int32_t br = mul15(bd_back_, p_.r_scale_q15) - floop + wow_off_q12_;
                if (!p_.drift_on)
                {
                    dl = ReadQ12(wp_rd_q12 - (uint32_t)clamp_i(bl, 2 << 12, maxb_q12), ulaw, mask);
                    dr = ReadQ12(wp_rd_q12 - (uint32_t)clamp_i(br, 2 << 12, maxb_q12), ulaw, mask);
                }
                else
                {
                    // two crossfaded heads (pitch random walk); used whenever the drift is on (Y CW), even while the
                    // walk passes through 0 st, so the read position never jumps between one and two heads.
                    // Each head's weight is 0 when its offset wraps: w0 peaks (32767) when ph1 wraps, and vice versa.
                    uint32_t ph0 = head_ph_ & 0xFFFF;
                    uint32_t ph1 = (ph0 + 32768) & 0xFFFF;
                    head_ph_ = (head_ph_ + (uint32_t)head_inc_) & 0xFFFF;
                    int32_t w0 = ph0 < 32768 ? (int32_t)ph0 : (int32_t)(65535 - ph0);  // q15 triangle, 0 at ph0 wrap
                    w0 = w0 > 32767 ? 32767 : w0;
                    int32_t w1 = 32767 - w0;                                           // 0 at ph1 wrap
                    int32_t o0 = (int32_t)((ph0 * win_b) >> 4);  // ph (Q16) * win (samples) -> Q12 (<= 1.73e8)
                    int32_t o1 = (int32_t)((ph1 * win_b) >> 4);
                    int32_t a0 = ReadQ12(wp_rd_q12 - (uint32_t)clamp_i(bl + o0, 2 << 12, maxb_q12), ulaw, mask);
                    int32_t a1 = ReadQ12(wp_rd_q12 - (uint32_t)clamp_i(bl + o1, 2 << 12, maxb_q12), ulaw, mask);
                    int32_t b0 = ReadQ12(wp_rd_q12 - (uint32_t)clamp_i(br + o0, 2 << 12, maxb_q12), ulaw, mask);
                    int32_t b1 = ReadQ12(wp_rd_q12 - (uint32_t)clamp_i(br + o1, 2 << 12, maxb_q12), ulaw, mask);
                    dl = (a0 * w0 + a1 * w1) >> 15;
                    dr = (b0 * w0 + b1 * w1) >> 15;
                }
                if (p_.tap_on)
                {
                    tap_ph_ = (tap_ph_ + tap_inc_) & 0xFFFF;
                    int32_t env;
                    if (tap_ph_ < p_.tap_pw_q16)
                        env = mul16u(tap_ph_, (uint32_t)p_.tap_inv_pw);
                    else
                        env = 32767 - mul16u(tap_ph_ - p_.tap_pw_q16, (uint32_t)p_.tap_inv_1mpw);
                    env = clamp_i(env, 0, 32767);
                    env = 32767 + (((env - 32767) * p_.tap_depth_q15) >> 15);
                    dl = (dl * env) >> 15;
                    dr = (dr * env) >> 15;
                }
                tone_lp_[0] += ((dl - tone_lp_[0]) * p_.tone_c_q12) >> 12;
                tone_lp_[1] += ((dr - tone_lp_[1]) * p_.tone_c_q12) >> 12;
                gl += (((tone_lp_[0] - gl) * delay_xfade_) >> 15);
                gr += (((tone_lp_[1] - gr) * delay_xfade_) >> 15);
            }
            else
            {
                // Delay path idle: keep the heads parked on the target so entering delay mode doesn't swoop
                bd_back_ = drift_back_q12_ = p_.target_back_q12;
                tone_lp_[0] = gl;
                tone_lp_[1] = gr;
            }

            if (q_ >= TAPE)
            {
                aa_out_[0] += ((gl - aa_out_[0]) * p_.rc_q12) >> 12;
                aa_out_[1] += ((gr - aa_out_[1]) * p_.rc_q12) >> 12;
                gl = aa_out_[0];
                gr = aa_out_[1];
            }

            gl = clamp_i(gl, -32767, 32767);
            gr = clamp_i(gr, -32767, 32767);
            fb_l_ = gl;
            fb_r_ = gr;
            out_l[si] = (int16_t)gl;
            out_r[si] = (int16_t)gr;
        }
    }

    bool Clearing() const { return clear_pos_ < kBufBytes; }

    // --- introspection for tests / UI ---
    uint32_t Capacity() const { return cap_; }
    uint8_t quality() const { return q_; }
    int ActiveGrains() const
    {
        int n = 0;
        for (auto &g : grains_)
            n += g.active ? 1 : 0;
        return n;
    }
    int32_t DelayXfade() const { return delay_xfade_; }
    static float RateScale(uint8_t q) { return q == SUNNY ? 0.75f : (q >= TAPE ? 0.5f : 1.0f); }
    static uint32_t Capacity(uint8_t q) { return q == SCORCH ? kBufBytes : kBufBytes / 2; }
    float MaxSeconds(uint8_t q) const { return (float)Capacity(q) / (sr_ * RateScale(q)); }

private:
    struct Grain
    {
        uint32_t rp = 0;          // absolute read position, Q12 buffer samples
        int32_t inc = 0;          // per output sample, Q12 (negative = reverse)
        uint32_t env_ph = 0;      // Q16
        uint32_t env_inc[3] = {}; // Q16 per sample
        int32_t smooth = 0;       // q15
        int32_t last_l = 0, last_r = 0, last_env = 0;
        int16_t pan_l = 0, pan_r = 0;
        uint8_t stage = 0;
        bool active = false;
    };

    struct RandomWalk
    {
        float phase = 0.0f, from = 0.0f, to = 0.0f;
    };

    struct Params
    {
        uint8_t quality = COLD;
        bool delay_mode = false;
        bool clock_seed = false;
        bool random_rate = false;
        bool tap_on = false;
        bool cloud = false, wow = false;
        float pos = 0.5f, cl_size_s = 0.1f, cl_jr = 0.25f, stereo = 0.5f;
        float time_n = 0.2f, size_k = 0.5f, shape = 0.5f, base_back_s = 0.5f;
        float pitch_st = 0.0f, pitch_ratio = 1.0f;
        float rnd[4] = {0, 0, 0, 0};
        float drift_t = 0.0f, drift_p = 0.0f;  // delay-mode random walk depths (Y CW)
        bool drift_on = false;                  // drift_t > 0 (no per-sample float compare)
        int32_t spawn_period = 0;
        int32_t target_back_q12 = 4 << 12;
        int32_t r_scale_q15 = 32767;
        int32_t fb_scale_q12 = 0, fb_sat_w_q15 = 0, lp_c_q12 = 4014, drive_q12 = 4096, rc_q12 = 3072;
        uint32_t tap_pw_q16 = 32768;
        int32_t tap_inv_pw = 65534, tap_inv_1mpw = 65534, tap_depth_q15 = 0;
        int32_t tone_c_q12 = 4096;
    };

    float Randf() { return (float)(Rand() & 0xFFFFFFu) * (1.0f / 16777216.0f); }
    uint32_t Rand()
    {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return rng_;
    }

    // Beads attenurandomizer (Crescent fx_bd_rnd_grain)
    float RndGrain(float base, float rnd, float range, bool clamp01)
    {
        if (rnd > -0.005f && rnd < 0.005f)
            return base;
        float blend;
        if (rnd > 0.0f)
            blend = rnd;
        else
        {
            blend = -rnd * Randf() * 3.0f;
            if (blend > 1.0f)
                blend = 1.0f;
            blend = blend * blend * blend;
        }
        float u = clamp01 ? (Randf() * range - base) : ((Randf() * 2.0f - 1.0f) * range);
        float r = base + u * blend;
        return clamp01 ? beady_detail::clamp_f(r, 0.0f, 1.0f) : r;
    }

    static float SizeSeconds(float k2, bool *rev)
    {
        float norm;
        if (k2 < 0.333333f)
        {
            *rev = true;
            norm = 1.0f - k2 * 3.0f;
        }
        else
        {
            *rev = false;
            norm = (k2 - 0.333333f) / (0.97f - 0.333333f);
        }
        norm = beady_detail::clamp_f(norm, 0.0f, 1.0f);
        return 0.015f * std::exp2(norm * 6.1f);
    }

    KC_FASTCODE void Spawn()
    {
        using namespace beady_detail;
        int pick = -1;
        for (int i = 0; i < kGrains; ++i)
        {
            if (!grains_[i].active)
            {
                pick = i;
                break;
            }
        }
        if (pick < 0)
        {
            // steal the quietest grain (preferring ones already in release) and declick its tail
            int32_t best_score = 0x7FFFFFFF;
            for (int i = 0; i < kGrains; ++i)
            {
                int32_t sc = grains_[i].last_env + (grains_[i].stage < 2 ? 65536 : 0);
                if (sc < best_score)
                {
                    best_score = sc;
                    pick = i;
                }
            }
            declick_l_ += grains_[pick].last_l;
            declick_r_ += grains_[pick].last_r;
        }
        Grain &g = grains_[pick];
        g.last_l = g.last_r = g.last_env = 0;
        const float rscale = RateScale(q_);
        const float maxb = (float)cap_ - 6.0f;
        bool rev = false;
        float back_b, size_s, shape, gpitch, spread;
        if (p_.cloud)
        {
            // Crescent fx_grain_spawn_one, Cloudy Granular branch
            const float jr = p_.cl_jr;
            float pos01 = clamp_f(p_.pos + (Randf() * 2.0f - 1.0f) * jr * 0.28f, 0.0f, 1.0f);
            back_b = 24.0f + pos01 * (maxb - 48.0f);
            size_s = p_.cl_size_s * (0.85f + Randf() * 0.30f);
            shape = p_.shape;
            gpitch = p_.pitch_ratio * (1.0f + (Randf() * 2.0f - 1.0f) * jr * 0.04f);
            spread = p_.stereo;
        }
        else
        {
            float sz_k = RndGrain(clamp_f(p_.size_k, 0.0f, 0.965f), p_.rnd[1], 0.65f, true);
            float p_st = RndGrain(0.0f, p_.rnd[2], 24.0f, false);  // scatter around PITCH
            float t_n = RndGrain(p_.time_n, p_.rnd[0], 0.85f, true);
            back_b = 4.0f + t_n * (maxb - 8.0f);
            size_s = SizeSeconds(sz_k, &rev);
            shape = RndGrain(p_.shape, p_.rnd[3], 1.0f, true);
            gpitch = (p_st > -0.02f && p_st < 0.02f) ? p_.pitch_ratio : std::exp2((p_.pitch_st + p_st) * (1.0f / 12.0f));
            spread = std::fabs(p_.rnd[0]) + std::fabs(p_.rnd[1]) + std::fabs(p_.rnd[2]) + std::fabs(p_.rnd[3]) +
                     (p_.random_rate ? 0.35f : 0.12f);
            if (spread > 1.0f)
                spread = 1.0f;
        }
        gpitch = clamp_f(gpitch, 0.125f, 4.0f);
        g.rp = (wp_ << 12) - (uint32_t)(back_b * 4096.0f);
        g.inc = (int32_t)((rev ? -gpitch : gpitch) * rscale * 4096.0f);
        float len = size_s * sr_;
        if (len < 440.0f)
            len = 440.0f;
        EnvStart(g, len, shape);
        float pan = clamp_f(0.5f + (Randf() - 0.5f) * spread, 0.0f, 1.0f);
        g.pan_l = (int16_t)((1.0f - pan) * (1.29f - 0.29f * (1.0f - pan)) * 32767.0f);
        g.pan_r = (int16_t)(pan * (1.29f - 0.29f * pan) * 32767.0f);
        g.active = true;
    }

    // Beads GrainEnvelope (Crescent fx_grain_env_start): 0 = square, 0.33 = decay, 0.66 = bell, 1 = reverse swell
    static void EnvStart(Grain &g, float dur, float shape)
    {
        float s = beady_detail::clamp_f(shape, 0.0f, 1.0f);
        float sus = 1.0f - 3.0f * s;
        float sh = (s - 0.33333333f) * 1.5f;
        if (sus < 0.0f)
            sus = 0.0f;
        if (sh < 0.0f)
            sh = 0.0f;
        else if (sh < 0.5f)
            sh = sh * sh * sh * 4.0f;
        float atk = sh;
        float rel = (1.0f - atk) * (1.0f - sus);
        float d_atk = dur * atk, d_sus = dur * sus, d_rel = dur * rel;
        // >= 3 ms smoothstep attack prevents onset clicks on all shapes/qualities while staying punchy
        float min_atk = 132.0f * (1.0f + 0.5f * sus);
        if (d_atk < min_atk)
            d_atk = min_atk;
        if (d_sus < 2.0f)
            d_sus = 2.0f;
        if (d_rel < 220.0f)
            d_rel = 220.0f;
        g.stage = 0;
        g.env_ph = 0;
        g.env_inc[0] = (uint32_t)(65536.0f / d_atk);
        g.env_inc[1] = (uint32_t)(65536.0f / d_sus);
        g.env_inc[2] = (uint32_t)(65536.0f / d_rel);
        if (g.env_inc[0] == 0) g.env_inc[0] = 1;
        if (g.env_inc[1] == 0) g.env_inc[1] = 1;
        if (g.env_inc[2] == 0) g.env_inc[2] = 1;
        float sm = atk < 0.5f ? 2.0f * atk : 2.0f - 2.0f * atk;
        // short attacks use smoothstep (zero slope at start and peak) so the corner never clicks
        if (d_atk < 512.0f)
        {
            float floor_sm = 1.0f - (d_atk - 132.0f) / 380.0f;
            if (floor_sm > 1.0f) floor_sm = 1.0f;
            if (floor_sm > sm) sm = floor_sm;
        }
        g.smooth = (int32_t)(sm * 32767.0f);
    }

    static inline int32_t EnvStep(Grain &g)
    {
        int32_t v;
        if (g.stage == 1)
            v = 32767;
        else
        {
            int32_t t = (int32_t)(g.env_ph >> 1);  // q15
            if (g.stage == 2)
                t = 32767 - t;
            int32_t t2 = (t * t) >> 15;
            int32_t base = g.stage == 0 ? t : ((t2 * t2) >> 15);
            int32_t ss = (t2 * (98304 - 2 * t)) >> 15;  // t^2 (3 - 2t)
            v = base + (((ss - base) * g.smooth) >> 15);
        }
        g.env_ph += g.env_inc[g.stage];
        if (g.env_ph >= 65536u)
        {
            g.env_ph -= 65536u;
            if (++g.stage >= 3)
            {
                g.active = false;
                return 0;
            }
        }
        return v;
    }

    inline int32_t ReadQ12(uint32_t pos_q12, bool ulaw, uint32_t mask) const
    {
        uint32_t i0 = (pos_q12 >> 12) & mask;
        uint32_t i1 = (i0 + 1) & mask;
        int32_t frac = (int32_t)(pos_q12 & 0xFFF);
        int32_t s0, s1;
        if (ulaw)
        {
            const int8_t *b8 = reinterpret_cast<const int8_t *>(buf_);
            s0 = Ulaw(b8[i0]);
            s1 = Ulaw(b8[i1]);
        }
        else
        {
            s0 = buf_[i0];
            s1 = buf_[i1];
        }
        return s0 + (((s1 - s0) * frac) >> 12);
    }

    static inline int32_t Ulaw(int8_t q)
    {
        int32_t v = beady_detail::kUlawDec[(q < 0 ? -q : q) & 127];
        return q < 0 ? -v : v;
    }

    // Returns true if a buffer sample was written this output sample (rate decimation per quality).
    inline bool Write(int32_t in)
    {
        using namespace beady_detail;
        int32_t x;
        if (q_ == SUNNY)
        {
            // 33 kHz = 3 samples per 4, evenly spaced (times 0, 1 1/3, 2 2/3 of the cycle, linearly interpolated):
            // keeping 3 of every 4 input samples as-is would record with timing jitter
            phase3_ = (phase3_ + 1) & 3;
            const int32_t prev = sunny_prev_;
            sunny_prev_ = in;
            if (phase3_ == 1)
                return false;
            if (phase3_ == 2)
                in = prev + (in - prev) / 3;
            else if (phase3_ == 3)
                in = prev + ((in - prev) * 2) / 3;
            x = soft_clip_q15(in);
            buf_[wp_] = (int16_t)(x & ~15);
        }
        else if (q_ >= TAPE)
        {
            aa_in_ += ((in - aa_in_) * 2540) >> 12;  // 0.62
            half_ ^= 1;
            if (half_)
                return false;
            x = soft_clip_q15(aa_in_);
            if (q_ == SCORCH)
            {
                int32_t ax = x < 0 ? -x : x;
                int8_t e = ulaw_enc_[ax >> 6];
                reinterpret_cast<int8_t *>(buf_)[wp_] = (int8_t)(x < 0 ? -e : e);
            }
            else
                buf_[wp_] = (int16_t)x;
        }
        else
        {
            buf_[wp_] = (int16_t)soft_clip_q15(in);
        }
        wp_ = (wp_ + 1) & mask_;
        return true;
    }

    // Delay-mode random walks of time and pitch (Crescent fx_bd_rw_step), every 16 samples.
    KC_FASTCODE void UpdateDelayWalk()
    {
        using namespace beady_detail;
        // Drift only on Y CW (CCW is the tone filter in delay mode): +-15 % time, +-3 st pitch random walks
        float rw_t = p_.drift_t > 0.0f ? WalkStep(rw_[0], p_.drift_t) : 0.0f;
        float rw_p = p_.drift_p > 0.0f ? WalkStep(rw_[1], p_.drift_p) : 0.0f;
        const int32_t maxb_q12 = ((int32_t)cap_ - 8) << 12;
        drift_back_q12_ = clamp_i((int32_t)((float)p_.target_back_q12 * (1.0f + rw_t * 0.15f)), 8 << 12, maxb_q12);
        float rscale = RateScale(q_);
        float win_b = 2646.0f * 44000.0f / 44100.0f * rscale;
        float p_eff = rw_p != 0.0f ? std::exp2(clamp_f(rw_p * 12.0f, -24.0f, 24.0f) / 12.0f) : 1.0f;
        head_inc_ = (int32_t)((1.0f - p_eff) * rscale / win_b * 65536.0f);
        float period = (float)bd_back_ / 4096.0f / rscale;
        if (period < 882.0f)
            period = 882.0f;
        tap_inc_ = (uint32_t)(65536.0f / period);
    }

    float WalkStep(RandomWalk &w, float rnd)
    {
        float step = (rnd <= 0.0f ? 0.000018f : 0.00014f) * 16.0f;
        w.phase += step;
        if (w.phase >= 1.0f)
        {
            w.phase -= 1.0f;
            w.from = w.to;
            w.to = Randf() * 2.0f - 1.0f;
        }
        float ss = w.phase * w.phase * (3.0f - 2.0f * w.phase);
        return (w.from + (w.to - w.from) * ss) * rnd;
    }

    float sr_ = 44000.0f;
    int16_t *buf_ = nullptr;
    uint32_t cap_ = kBufBytes / 2, mask_ = kBufBytes / 2 - 1, wp_ = 0;
    uint8_t q_ = COLD;
    Grain grains_[kGrains];
    Params p_, pending_;
    volatile bool pending_dirty_ = false;
    bool pending_reset_ = false;
    volatile bool clock_tick_ = false;
    volatile bool freeze_ = false;
    bool wrote_ = false;
    uint32_t rng_ = 1;
    uint32_t ctl_cnt_ = 0;
    int32_t fb_l_ = 0, fb_r_ = 0, dc_x_ = 0, dc_y_ = 0, lp_fb_ = 0, lim_env_ = 32767, aa_in_ = 0;
    int32_t declick_l_ = 0, declick_r_ = 0;
    int32_t aa_out_[2] = {0, 0}, tone_lp_[2] = {0, 0};
    int32_t gain_ = 32767, gain_tgt_ = 32767;
    int32_t next_spawn_ = 0;
    uint8_t phase3_ = 0, half_ = 0;
    int32_t since_w_ = 0;  // output samples since the last buffer write
    int32_t sunny_prev_ = 0;
    int32_t delay_xfade_ = 0;
    int32_t bd_back_ = 4 << 12;
    int32_t drift_back_q12_ = 4 << 12;
    uint32_t head_ph_ = 0;
    int32_t head_inc_ = 0;
    uint32_t tap_ph_ = 0, tap_inc_ = 65536 / 882;
    uint32_t wow_ph_ = 0, flut_ph_ = 0;
    int32_t wow_off_q12_ = 0;
    uint32_t clear_pos_ = kBufBytes;
    int32_t frz_ofs_ = 0, frz_inc_ = 4096;
    RandomWalk rw_[2];
    int8_t ulaw_enc_[512];
    int16_t rsqrt_lut_[129];
};

}  // namespace kc
