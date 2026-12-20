// SPDX-License-Identifier: MIT
// Kastle Crescent — DELAY: fixed-point port of Crescent's Tape Delay and Ping Pong Delay
// (Crescent `crescent/fx.c`: fx_tape_delay & fx_pingpong).
//
// Shades (docs/UI.md):
//   0 = TAPE (default): slewed pitch-warble delay (25 ms..1 s free or tempo-synced), 0..110% soft-saturating
//       feedback, WEAR (wow/flutter, oxide grit, hiss, crackle, dropouts, HF erosion), independent DRIVE
//       (MODE+POT_3: 0..+22 dB tape preamp/bias saturation), 2-pole LP + 1-pole HP TONE stack, WIDTH stereo spread.
//   1 = PING PONG: dual cross-fed delay lines (10 ms..0.74 s free or tempo-synced), FEEDBACK, SKEW (bipolar L/R
//       time offset, noon = symmetric), loop LP TONE, WIDTH (0 = symmetric dual mono, 1 = full L->R bounce).
//
// SHIFT + POT_4 = SPEED (+-24 st, 0.25x..4x true varispeed motor speed, tracks PARAM_2 CV at 1 V/oct).
// TRIG IN = Freeze (infinite repeat): locks buffer lossless and plays at SPEED (1 V/oct playable loop).
//
// RP2040 notes: the per-sample path is pure 32-bit fixed-point (no float, no int64_t, no divisions).
// Shares the 128 KiB audio pool (`g_pool`).
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "beady.hpp"
#include "cloudy.hpp"

namespace kc
{

namespace delay_detail
{
using beady_detail::clamp_f;
using beady_detail::clamp_i;
using beady_detail::fast_sin_q16;
using beady_detail::mul15;
using beady_detail::soft_clip_q15;

// Asymmetric magnetic tape saturation in Q15: soft_clip(x + 0.12 * x^2).
// Input x is clamped to [-81920, 81920] (+-2.5 full scale) so x^2 stays within 32-bit signed math.
static inline int32_t tape_sat_q15(int32_t x)
{
    x = clamp_i(x, -81920, 81920);
    const int32_t xs = x >> 2;                   // [-20480, 20480]
    const int32_t sq = (xs * xs) >> 11;          // x^2 / 32768, [0, 204800]
    const int32_t asym = (sq * 3932) >> 15;      // 0.12 * x^2 in Q15, [0, 24576]
    return soft_clip_q15(x + asym);
}

// Linearly interpolated delay-line read at `back_q8` (Q8 tape cells behind fractional write head `wp_i + wp_frac/65536`).
static inline int32_t read_tape_q8(const int16_t *buf, uint32_t mask, uint32_t wp_i, uint32_t wp_frac, int32_t back_q8)
{
    const int32_t rel_q8 = back_q8 - static_cast<int32_t>(wp_frac >> 8);
    const int32_t back_i = rel_q8 >> 8;
    const int32_t frac = rel_q8 & 255;
    const uint32_t i0 = (wp_i - static_cast<uint32_t>(back_i)) & mask;
    const uint32_t i1 = (i0 - 1u) & mask;
    const int32_t a = buf[i0];
    const int32_t b = buf[i1];
    return a + (((b - a) * frac) >> 8);
}

// Linearly interpolated read at absolute fractional tape position `pos_q16` (used for lossless varispeed freeze).
static inline int32_t read_abs_q16(const int16_t *buf, uint32_t mask, uint32_t base_i, uint32_t pos_q16)
{
    const uint32_t idx = (base_i + (pos_q16 >> 16)) & mask;
    const uint32_t idx1 = (idx + 1u) & mask;
    const int32_t frac = static_cast<int32_t>((pos_q16 >> 8) & 255u);
    const int32_t a = buf[idx];
    const int32_t b = buf[idx1];
    return a + (((b - a) * frac) >> 8);
}

// Smooth exponential slew in Q8 samples (~46 ms time constant at 44.1 kHz), converging cleanly to target.
static inline int32_t slew_q8(int32_t cur, int32_t target)
{
    const int32_t diff = target - cur;
    int32_t step = diff >> 11;
    if (step == 0 && diff != 0)
        step = diff > 0 ? 1 : -1;
    return cur + step;
}

// Snappy motor-inertia slew for varispeed (~5.8 ms time constant: click-free, tracks 1 V/oct stepped CV tightly).
static inline int32_t slew_speed_q16(int32_t cur, int32_t target)
{
    const int32_t diff = target - cur;
    int32_t step = diff >> 8;
    if (step == 0 && diff != 0)
        step = diff > 0 ? 1 : -1;
    return cur + step;
}

} // namespace delay_detail

class Delay
{
public:
    static constexpr size_t kBufBytes = 131072; // 128 KiB shared pool
    static constexpr uint32_t kMonoCap = kBufBytes / sizeof(int16_t);     // 65536 (~1.49 s @ 44.1 kHz)
    static constexpr uint32_t kMonoMask = kMonoCap - 1u;
    static constexpr uint32_t kStereoCap = kMonoCap / 2u;                 // 32768 per side (~0.74 s @ 44.1 kHz)
    static constexpr uint32_t kStereoMask = kStereoCap - 1u;
    static constexpr uint32_t kClearChunk = 4096;

    enum Mode : uint8_t
    {
        TAPE = 0,      // default shade
        PING_PONG = 1,
        kModes = 2
    };

    struct Controls
    {
        float time = 0.5f;     // POT_5: hybrid sync (CCW) / free (CW)
        float feedback = 0.35f;// POT_6: 0..110% (Tape) / 0..100% (Ping Pong)
        float amount = 0.5f;   // POT_4: WEAR (Tape) / SKEW (Ping Pong, noon = symmetric)
        float tone = 0.5f;     // POT_2: loop / wet tone
        float width = 0.7f;    // POT_1: stereo width
        float drive = 0.0f;    // MODE+POT_3: DRIVE (Tape preamp/bias saturation 0..+22 dB; unused on Ping Pong)
        float pitch_st = 0.0f; // SHIFT+POT_4: SPEED (+-24 st, 0.25x..4x varispeed motor speed, 1 V/oct CV)
        uint8_t mode = TAPE;   // shade: 0 = TAPE, 1 = PING_PONG
        float beat_s = 0.5f;   // Kastle clock beat duration (s)
    };

    void Init(void *pool, float sr = 44100.0f)
    {
        buf_ = static_cast<int16_t *>(pool);
        sr_ = sr > 8000.0f ? sr : 44100.0f;
        std::memset(buf_, 0, kBufBytes);
        ResetState();
        pending_dirty_ = false;
        Controls def;
        SetControls(def);
        ApplyPending();
        // Snap initial delay times and speed to target so startup doesn't sweep
        td_back_q8_ = p_.td_target_q8;
        pp_back_l_q8_ = p_.pp_target_l_q8;
        pp_back_r_q8_ = p_.pp_target_r_q8;
        cur_speed_q16_ = p_.speed_q16;
    }

    /// Audio thread: incremental buffer clear (~35 ms of silence, zero IRQ stall).
    void Clear()
    {
        clear_pos_ = 0;
        ResetFilters();
    }
    bool Clearing() const { return clear_pos_ < kBufBytes; }

    /// Audio thread: TRIG IN gate high = infinite repeat (lossless buffer, playable at SPEED).
    void SetFreeze(bool frozen)
    {
        if (frozen && !frozen_)
        {
            frz_pos_q16_ = 0;
            frz_base_ = wp_;
        }
        frozen_ = frozen;
    }
    bool Frozen() const { return frozen_; }

    /// UI thread: computes integer params from 0..1 controls. Returns false if audio hasn't consumed previous update.
    bool SetControls(const Controls &c)
    {
        if (pending_dirty_)
            return false;
        using delay_detail::clamp_f;
        using delay_detail::clamp_i;

        Params np;
        np.mode = c.mode < kModes ? static_cast<Mode>(c.mode) : TAPE;

        const float time = clamp_f(c.time, 0.0f, 1.0f);
        const float fbk = clamp_f(c.feedback, 0.0f, 1.0f);
        const float amt = clamp_f(c.amount, 0.0f, 1.0f);
        const float tone = clamp_f(c.tone, 0.0f, 1.0f);
        const float width = clamp_f(c.width, 0.0f, 1.0f);
        const float drv = clamp_f(c.drive, 0.0f, 1.0f);
        const float pitch_st = clamp_f(c.pitch_st, -24.0f, 24.0f);
        const float beat_s = c.beat_s > 0.02f ? c.beat_s : 0.5f;

        np.width_q15 = static_cast<int32_t>(width * 32767.0f + 0.5f);
        const float speed = (pitch_st > -0.02f && pitch_st < 0.02f) ? 1.0f : std::exp2(pitch_st * (1.0f / 12.0f));
        np.speed_q16 = clamp_i(static_cast<int32_t>(speed * 65536.0f + 0.5f), 16384, 262144);

        // ---- Tape Delay parameters (Crescent fx_td_prep: independent WEAR and DRIVE) ----
        {
            const float max_td_s = 1.000f;
            const float td_s = Cloudy::HybridTime(time, beat_s, 0.025f, max_td_s);
            const int32_t max_back = static_cast<int32_t>(kMonoCap - 16u) * 256;
            np.td_target_q8 = clamp_i(static_cast<int32_t>(td_s * sr_ * 256.0f + 0.5f), 32 * 256, max_back);

            const float wear = amt;
            const float eff_tone = tone * (1.0f - 0.18f * wear);
            const float hp_tilt = tone > 0.50f ? (tone - 0.50f) * 2.0f : 0.0f;

            const float fb_gain = fbk * (0.98f + 0.42f * fbk * fbk);
            const float in_drive = 1.0f + 11.0f * drv * drv + 0.35f * wear;
            const float fb_drive = 1.0f + 1.8f * fbk * fbk + 8.0f * drv * drv + 4.5f * wear * wear;
            // Keep saturated feedback ceiling hot (>= 0.58x) so high feedback + drive/wear self-oscillates
            // into thick, degraded tape saturation instead of collapsing to -20 dBFS.
            const float inv_fb_norm = clamp_f(1.0f / (1.0f + 0.25f * (fb_drive - 1.0f)), 0.58f, 1.0f);

            const float c_lp = 0.068f + 0.89f * eff_tone * eff_tone;
            const float c_hp = 0.005f + 0.29f * hp_tilt * hp_tilt + 0.014f * wear;
            const float dark_comp = c_lp < 0.25f ? (0.25f - c_lp) * 3.8f : 0.0f;
            const float out_g = (1.15f + dark_comp + c_hp * 1.4f) / (1.0f + 0.35f * drv * drv);

            np.td_fb_q12 = clamp_i(static_cast<int32_t>(fb_gain * 4096.0f + 0.5f), 0, 6144);
            np.td_in_drv_q10 = clamp_i(static_cast<int32_t>(in_drive * 1024.0f + 0.5f), 1024, 16384);
            np.td_fb_drv_q10 = clamp_i(static_cast<int32_t>(fb_drive * 1024.0f + 0.5f), 1024, 24576);
            np.td_inv_norm_q15 = clamp_i(static_cast<int32_t>(inv_fb_norm * 32768.0f + 0.5f), 512, 32767);
            np.td_bias_q15 = static_cast<int32_t>((0.24f + 0.38f * wear) * 0.35f * 32768.0f + 0.5f);
            np.td_c_lp_q15 = clamp_i(static_cast<int32_t>(c_lp * 32768.0f + 0.5f), 256, 32767);
            np.td_c_hp_q15 = clamp_i(static_cast<int32_t>(c_hp * 32768.0f + 0.5f), 64, 16384);
            np.td_out_g_q12 = clamp_i(static_cast<int32_t>(out_g * 4096.0f + 0.5f), 512, 12288);

            np.wear_q15 = static_cast<int32_t>(wear * 32767.0f + 0.5f);
            np.flut_d_q8 = static_cast<int32_t>(wear * wear * 65.0f * 256.0f + 0.5f);
            np.hiss_g_q15 = static_cast<int32_t>(wear * wear * 0.055f * 32768.0f + 0.5f);
            np.crackle_prob = wear > 0.30f ? static_cast<uint32_t>(wear * wear * 28.0f) : 0u;
            np.crackle_g_q15 = static_cast<int32_t>(0.20f * wear * 32768.0f + 0.5f);
            np.drop_prob = wear > 0.25f ? static_cast<uint32_t>(wear * wear * 55.0f) : 0u;
            np.drop_dip_q15 = clamp_i(static_cast<int32_t>((1.0f - 0.72f * wear) * 32768.0f + 0.5f), 4096, 32767);

            if (wear > 0.25f)
            {
                const float g = (wear - 0.25f) * (1.0f / 0.75f);
                const int32_t steps = clamp_i(static_cast<int32_t>(18.0f - 13.0f * g + 0.5f), 5, 18);
                np.q_steps = steps;
                np.q_inv_q15 = 32768 / steps;
                np.q_mix_q15 = clamp_i(static_cast<int32_t>(0.78f * g * g * 32768.0f + 0.5f), 0, 26000);
            }
            else
            {
                np.q_steps = 1;
                np.q_inv_q15 = 32768;
                np.q_mix_q15 = 0;
            }
        }

        // ---- Ping Pong parameters (Crescent fx_pingpong + Kastle SKEW) ----
        {
            const float max_pp_s = static_cast<float>(kStereoCap - 8u) / sr_;
            const float pp_s = Cloudy::HybridTime(time, beat_s, 0.010f, max_pp_s);
            const float base_samples = pp_s * sr_;
            // Bipolar SKEW: noon (+-4% deadzone) = symmetric; CCW shortens L (down to 0.5x); CW shortens R (down to 0.5x)
            float skew = amt * 2.0f - 1.0f;
            if (skew > -0.04f && skew < 0.04f)
                skew = 0.0f;
            else
                skew = (skew > 0.0f ? (skew - 0.04f) : (skew + 0.04f)) * (1.0f / 0.96f);
            const float scale_l = skew < 0.0f ? (1.0f + 0.5f * skew) : 1.0f;
            const float scale_r = skew > 0.0f ? (1.0f - 0.5f * skew) : 1.0f;
            const int32_t max_pp_q8 = static_cast<int32_t>(kStereoCap - 8u) * 256;
            np.pp_target_l_q8 = clamp_i(static_cast<int32_t>(base_samples * scale_l * 256.0f + 0.5f), 32 * 256, max_pp_q8);
            np.pp_target_r_q8 = clamp_i(static_cast<int32_t>(base_samples * scale_r * 256.0f + 0.5f), 32 * 256, max_pp_q8);

            // Feedback 0..99% (soft-clipped in loop so high feedback sustains cleanly)
            np.pp_fb_q15 = clamp_i(static_cast<int32_t>(fbk * 0.99f * 32768.0f + 0.5f), 0, 32440);
            // Loop LP tone: dark ~350 Hz (0) -> warm ~2.5 kHz (0.5) -> fully open (1.0)
            const float pp_c = tone >= 0.98f ? 1.0f : (0.045f + 0.955f * tone * tone);
            np.pp_c_lp_q15 = clamp_i(static_cast<int32_t>(pp_c * 32768.0f + 0.5f), 1024, 32767);
            np.pp_in_l_q15 = 16384 + (np.width_q15 >> 1);
            np.pp_in_r_q15 = 16384 - (np.width_q15 >> 1);
        }

        // Phase increments for wow (~0.55 Hz) and flutter (~6.8 Hz) in Q32
        np.wow_inc = static_cast<uint32_t>((0.55f / sr_) * 4294967296.0f);
        np.flut_inc = static_cast<uint32_t>((6.8f / sr_) * 4294967296.0f);

        pending_ = np;
        std::atomic_signal_fence(std::memory_order_release);
        pending_dirty_ = true;
        return true;
    }

    /// Audio thread: apply any pending control update from UI thread.
    void ApplyPending()
    {
        if (!pending_dirty_)
            return;
        std::atomic_signal_fence(std::memory_order_acquire);
        const Mode prev_mode = p_.mode;
        p_ = pending_;
        pending_dirty_ = false;
        if (p_.mode != prev_mode)
        {
            Clear();
            td_back_q8_ = p_.td_target_q8;
            pp_back_l_q8_ = p_.pp_target_l_q8;
            pp_back_r_q8_ = p_.pp_target_r_q8;
        }
    }

    /// Audio thread: processes `n` stereo frames (100% wet output in `ol`, `orr`). Pure 32-bit integer.
    KC_FASTCODE void Process(const int16_t *il, const int16_t *ir, int16_t *ol, int16_t *orr, size_t n)
    {
        if (clear_pos_ < kBufBytes)
        {
            const uint32_t chunk = (kBufBytes - clear_pos_) < kClearChunk ? (kBufBytes - clear_pos_) : kClearChunk;
            std::memset(reinterpret_cast<uint8_t *>(buf_) + clear_pos_, 0, chunk);
            clear_pos_ += chunk;
            for (size_t i = 0; i < n; ++i)
                ol[i] = orr[i] = 0;
            return;
        }
        if (p_.mode == PING_PONG)
            ProcessPingPong(il, ir, ol, orr, n);
        else
            ProcessTape(il, ir, ol, orr, n);
    }

    // Accessors for host tests
    Mode CurrentMode() const { return p_.mode; }
    int32_t TapeDelaySamples() const { return td_back_q8_ >> 8; }
    int32_t PingPongDelayL() const { return pp_back_l_q8_ >> 8; }
    int32_t PingPongDelayR() const { return pp_back_r_q8_ >> 8; }

private:
    struct Params
    {
        Mode mode = TAPE;
        int32_t width_q15 = 22937;
        int32_t speed_q16 = 65536;
        // Tape Delay
        int32_t td_target_q8 = 11025 * 256;
        int32_t td_fb_q12 = 1600;
        int32_t td_in_drv_q10 = 1024;
        int32_t td_fb_drv_q10 = 2048;
        int32_t td_inv_norm_q15 = 20000;
        int32_t td_bias_q15 = 3500;
        int32_t td_c_lp_q15 = 9500;
        int32_t td_c_hp_q15 = 300;
        int32_t td_out_g_q12 = 4096;
        int32_t wear_q15 = 16384;
        int32_t flut_d_q8 = 4096;
        int32_t hiss_g_q15 = 340;
        uint32_t crackle_prob = 6;
        int32_t crackle_g_q15 = 2621;
        uint32_t drop_prob = 13;
        int32_t drop_dip_q15 = 20971;
        int32_t q_steps = 16;
        int32_t q_inv_q15 = 2048;
        int32_t q_mix_q15 = 2000;
        uint32_t wow_inc = 53564;
        uint32_t flut_inc = 662244;
        // Ping Pong
        int32_t pp_target_l_q8 = 11025 * 256;
        int32_t pp_target_r_q8 = 11025 * 256;
        int32_t pp_fb_q15 = 11468;
        int32_t pp_c_lp_q15 = 9500;
        int32_t pp_in_l_q15 = 27852;
        int32_t pp_in_r_q15 = 4915;
    };

    void ResetFilters()
    {
        td_lp1_l_ = td_lp2_l_ = td_hp_l_ = 0;
        td_lp1_r_ = td_lp2_r_ = td_hp_r_ = 0;
        td_hiss_lp_ = 0;
        td_drop_env_q15_ = 32767;
        env_act_q15_ = 0;
        pp_lp_l_ = pp_lp_r_ = 0;
        pp_hp_l_ = pp_hp_r_ = 0;
        prev_rec_l_ = prev_rec_r_ = 0;
    }

    void ResetState()
    {
        wp_ = 0;
        wp_frac_ = 0;
        frz_base_ = 0;
        frz_pos_q16_ = 0;
        clear_pos_ = kBufBytes;
        frozen_ = false;
        cur_speed_q16_ = 65536;
        td_back_q8_ = 11025 * 256;
        pp_back_l_q8_ = 11025 * 256;
        pp_back_r_q8_ = 11025 * 256;
        wow_ph_ = 0;
        flut_ph_ = 0;
        rng_ = 0x5EED1234u;
        ResetFilters();
    }

    // Advance fractional tape write head by `speed_q16` and write linearly interpolated cells (0..4 cells/sample).
    static inline void WriteVarispeed(int16_t *buf, uint32_t mask, uint32_t &wp, uint32_t &wp_frac,
                                      int32_t &prev_rec, int32_t rec, int32_t speed_q16)
    {
        static constexpr int32_t kInvAdv[5] = {0, 32768, 16384, 10923, 8192};
        const uint32_t next_frac = wp_frac + static_cast<uint32_t>(speed_q16);
        const uint32_t adv = next_frac >> 16;
        wp_frac = next_frac & 0xFFFFu;
        if (adv == 1u)
        {
            buf[wp] = static_cast<int16_t>(rec);
            wp = (wp + 1u) & mask;
            prev_rec = rec;
        }
        else if (adv > 1u)
        {
            const uint32_t n_adv = adv <= 4u ? adv : 4u;
            const int32_t inv = kInvAdv[n_adv];
            const int32_t dr = rec - prev_rec;
            for (uint32_t k = 1u; k <= n_adv; ++k)
            {
                const int32_t v = prev_rec + (((dr * static_cast<int32_t>(k)) * inv) >> 15);
                buf[wp] = static_cast<int16_t>(v);
                wp = (wp + 1u) & mask;
            }
            prev_rec = rec;
        }
    }

    inline uint32_t NextRng()
    {
        uint32_t x = rng_;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        rng_ = x;
        return x;
    }

    inline int32_t TapeCrunch(int32_t x) const
    {
        using delay_detail::clamp_i;
        using delay_detail::mul15;
        using delay_detail::tape_sat_q15;

        const int32_t d = clamp_i((x * p_.td_fb_drv_q10) >> 10, -131072, 131072);
        const int32_t ds = d >> 3;                          // [-16384, 16384]
        const int32_t ads = ds < 0 ? -ds : ds;
        const int32_t d_absd = (ds * ads) >> 9;             // d * |d| / 32768
        const int32_t bias = mul15(d_absd, p_.td_bias_q15);
        int32_t sat = tape_sat_q15(clamp_i(d + bias, -131072, 131072));
        if (p_.q_mix_q15 > 0)
        {
            const int32_t rnd = sat >= 0 ? 16384 : -16384;
            const int32_t idx = (sat * p_.q_steps + rnd) >> 15;
            const int32_t q = clamp_i(idx * p_.q_inv_q15, -32767, 32767);
            sat += ((q - sat) * p_.q_mix_q15) >> 15;
        }
        return (sat * p_.td_inv_norm_q15) >> 15;
    }

    void ProcessTape(const int16_t *il, const int16_t *ir, int16_t *ol, int16_t *orr, size_t n)
    {
        using delay_detail::clamp_i;
        using delay_detail::fast_sin_q16;
        using delay_detail::mul15;
        using delay_detail::read_abs_q16;
        using delay_detail::read_tape_q8;
        using delay_detail::slew_q8;
        using delay_detail::slew_speed_q16;
        using delay_detail::tape_sat_q15;

        const int32_t max_back_q8 = static_cast<int32_t>(kMonoCap - 16u) * 256;
        const int32_t min_back_q8 = 32 * 256;
        const bool wear_on = p_.wear_q15 > 160;
        const bool frozen = frozen_;

        for (size_t i = 0; i < n; ++i)
        {
            const int32_t in_m = (static_cast<int32_t>(il[i]) + static_cast<int32_t>(ir[i])) >> 1;
            td_back_q8_ = slew_q8(td_back_q8_, p_.td_target_q8);
            cur_speed_q16_ = slew_speed_q16(cur_speed_q16_, p_.speed_q16);
            // Wow & flutter scale with capstan motor speed
            const uint32_t spd_q10 = static_cast<uint32_t>(cur_speed_q16_ >> 6);
            wow_ph_ += (p_.wow_inc >> 10) * spd_q10;
            flut_ph_ += (p_.flut_inc >> 10) * spd_q10;

            int32_t mod_q8 = 0;
            int32_t hiss = 0;
            int32_t crackle = 0;

            if (wear_on && !frozen)
            {
                const int32_t wd = mul15(clamp_i(td_back_q8_ >> 5, 18 * 256, 750 * 256), p_.wear_q15);
                mod_q8 = mul15(wd, fast_sin_q16(wow_ph_ >> 16)) +
                         mul15(p_.flut_d_q8, fast_sin_q16(flut_ph_ >> 16));

                const uint32_t r = NextRng();
                const int32_t noise = static_cast<int32_t>(static_cast<int16_t>(r & 0xFFFFu)); // [-32768, 32767]
                td_hiss_lp_ += ((noise - td_hiss_lp_) * 12452) >> 15; // 0.38 LP -> HP hiss
                const int32_t act = clamp_i(env_act_q15_ * 6, 0, 32767);
                if (act > 0)
                {
                    hiss = (((noise - td_hiss_lp_) * p_.hiss_g_q15) >> 15);
                    hiss = (hiss * act) >> 15;
                    if (p_.crackle_prob > 0 && (r & 0xFFFFu) < p_.crackle_prob)
                    {
                        const int32_t rn = static_cast<int32_t>(static_cast<int16_t>(NextRng() & 0xFFFFu));
                        crackle = (((rn * p_.crackle_g_q15) >> 15) * act) >> 15;
                    }
                }
                if (p_.drop_prob > 0 && (r & 0xFFFFFu) < p_.drop_prob)
                    td_drop_env_q15_ = (td_drop_env_q15_ * p_.drop_dip_q15) >> 15;
                td_drop_env_q15_ += (32767 - td_drop_env_q15_) >> 11;
            }
            else
            {
                td_drop_env_q15_ = 32767;
            }

            int32_t tl, tr;
            if (frozen)
            {
                // Lossless varispeed loop over the frozen tape slice (1 V/oct playable via SPEED)
                const uint32_t back_i = static_cast<uint32_t>(clamp_i(td_back_q8_ >> 8, 32, 65000));
                const uint32_t len_q16 = back_i << 16;
                const uint32_t start_i = (frz_base_ - back_i) & kMonoMask;
                while (frz_pos_q16_ >= len_q16)
                    frz_pos_q16_ -= len_q16;
                const uint32_t r_ofs_q16 = (back_i >> 5) << 16;
                const uint32_t pos_r_q16 = frz_pos_q16_ >= r_ofs_q16
                                               ? (frz_pos_q16_ - r_ofs_q16)
                                               : (frz_pos_q16_ + len_q16 - r_ofs_q16);
                tl = read_abs_q16(buf_, kMonoMask, start_i, frz_pos_q16_);
                tr = read_abs_q16(buf_, kMonoMask, start_i, pos_r_q16);
                frz_pos_q16_ += static_cast<uint32_t>(cur_speed_q16_);
                if (frz_pos_q16_ >= len_q16)
                    frz_pos_q16_ -= len_q16;
            }
            else
            {
                const int32_t back_l = clamp_i(td_back_q8_ + mod_q8, min_back_q8, max_back_q8);
                // R tap is ~3.9% shorter with opposing mod
                const int32_t r_ofs = (td_back_q8_ >> 5) + (td_back_q8_ >> 7);
                const int32_t back_r = clamp_i(td_back_q8_ - r_ofs - mul15(mod_q8, 21299), min_back_q8, max_back_q8);
                tl = read_tape_q8(buf_, kMonoMask, wp_, wp_frac_, back_l);
                tr = read_tape_q8(buf_, kMonoMask, wp_, wp_frac_, back_r);
            }

            const int32_t tl_d = (tl * td_drop_env_q15_) >> 15;
            const int32_t tr_d = (tr * td_drop_env_q15_) >> 15;

            // 2-pole LP + 1-pole HP tone stack on wet stereo outputs
            td_lp1_l_ += ((tl_d - td_lp1_l_) * p_.td_c_lp_q15) >> 15;
            td_lp2_l_ += ((td_lp1_l_ - td_lp2_l_) * p_.td_c_lp_q15) >> 15;
            td_hp_l_ += ((td_lp2_l_ - td_hp_l_) * p_.td_c_hp_q15) >> 15;
            const int32_t wl_f = td_lp2_l_ - td_hp_l_;

            td_lp1_r_ += ((tr_d - td_lp1_r_) * p_.td_c_lp_q15) >> 15;
            td_lp2_r_ += ((td_lp1_r_ - td_lp2_r_) * p_.td_c_lp_q15) >> 15;
            td_hp_r_ += ((td_lp2_r_ - td_hp_r_) * p_.td_c_hp_q15) >> 15;
            const int32_t wr_f = td_lp2_r_ - td_hp_r_;

            if (!frozen)
            {
                // Gentler 1-pole LP + partial HP on feedback so dark dub & airy radio both sustain self-oscillation
                const int32_t fb_in = td_lp1_l_ - ((td_hp_l_ * 18022) >> 15); // 0.55 * td_hp_l_
                const int32_t fb_sig = TapeCrunch(fb_in);
                const int32_t rec_in = ((in_m * p_.td_in_drv_q10) >> 10) + ((fb_sig * p_.td_fb_q12) >> 12) + hiss + crackle;
                const int32_t rec = tape_sat_q15(rec_in);
                WriteVarispeed(buf_, kMonoMask, wp_, wp_frac_, prev_rec_l_, rec, cur_speed_q16_);
            }

            const int32_t wl_raw = ((wl_f * p_.td_out_g_q12) >> 12) + ((hiss * 23593) >> 15) + ((crackle * 18022) >> 15);
            const int32_t wr_raw = ((wr_f * p_.td_out_g_q12) >> 12) - ((hiss * 23593) >> 15) - ((crackle * 18022) >> 15);

            // WIDTH: M/S blend (0 = exact mono, 1 = full stereo tape spread)
            const int32_t mid = (wl_raw + wr_raw) >> 1;
            const int32_t side = ((wl_raw - wr_raw) >> 1);
            const int32_t side_w = (side * p_.width_q15) >> 15;
            const int32_t out_l = clamp_i(mid + side_w, -32767, 32767);
            const int32_t out_r = clamp_i(mid - side_w, -32767, 32767);
            ol[i] = static_cast<int16_t>(out_l);
            orr[i] = static_cast<int16_t>(out_r);

            // Activity envelope for hiss/crackle gating (exact 0 on silence)
            const int32_t ain = in_m < 0 ? -in_m : in_m;
            const int32_t awet = (out_l < 0 ? -out_l : out_l) + (out_r < 0 ? -out_r : out_r);
            const int32_t peak = ain + (awet >> 1);
            if (peak > env_act_q15_)
                env_act_q15_ += (peak - env_act_q15_) >> 6;
            else
                env_act_q15_ -= (env_act_q15_ - peak + 255) >> 10;
            if (env_act_q15_ < 0)
                env_act_q15_ = 0;
        }
    }

    void ProcessPingPong(const int16_t *il, const int16_t *ir, int16_t *ol, int16_t *orr, size_t n)
    {
        using delay_detail::clamp_i;
        using delay_detail::read_abs_q16;
        using delay_detail::read_tape_q8;
        using delay_detail::slew_q8;
        using delay_detail::slew_speed_q16;
        using delay_detail::soft_clip_q15;

        int16_t *const bl = buf_;
        int16_t *const br = buf_ + kStereoCap;
        const bool frozen = frozen_;

        for (size_t i = 0; i < n; ++i)
        {
            const int32_t in_m = (static_cast<int32_t>(il[i]) + static_cast<int32_t>(ir[i])) >> 1;
            pp_back_l_q8_ = slew_q8(pp_back_l_q8_, p_.pp_target_l_q8);
            pp_back_r_q8_ = slew_q8(pp_back_r_q8_, p_.pp_target_r_q8);
            cur_speed_q16_ = slew_speed_q16(cur_speed_q16_, p_.speed_q16);

            const uint32_t wp = wp_ & kStereoMask;
            int32_t dl, dr;
            if (frozen)
            {
                const uint32_t bl_i = static_cast<uint32_t>(clamp_i(pp_back_l_q8_ >> 8, 32, static_cast<int32_t>(kStereoCap - 16u)));
                const uint32_t br_i = static_cast<uint32_t>(clamp_i(pp_back_r_q8_ >> 8, 32, static_cast<int32_t>(kStereoCap - 16u)));
                const uint32_t len_i = bl_i > br_i ? bl_i : br_i;
                const uint32_t len_q16 = len_i << 16;
                while (frz_pos_q16_ >= len_q16)
                    frz_pos_q16_ -= len_q16;
                const uint32_t start_l = (frz_base_ - bl_i) & kStereoMask;
                const uint32_t start_r = (frz_base_ - br_i) & kStereoMask;
                dl = read_abs_q16(bl, kStereoMask, start_l, frz_pos_q16_);
                dr = read_abs_q16(br, kStereoMask, start_r, frz_pos_q16_);
                frz_pos_q16_ += static_cast<uint32_t>(cur_speed_q16_);
                if (frz_pos_q16_ >= len_q16)
                    frz_pos_q16_ -= len_q16;
            }
            else
            {
                dl = read_tape_q8(bl, kStereoMask, wp, wp_frac_, pp_back_l_q8_);
                dr = read_tape_q8(br, kStereoMask, wp, wp_frac_, pp_back_r_q8_);
            }

            // 1-pole LP tone filter on each line
            pp_lp_l_ += ((dl - pp_lp_l_) * p_.pp_c_lp_q15) >> 15;
            pp_lp_r_ += ((dr - pp_lp_r_) * p_.pp_c_lp_q15) >> 15;

            if (!frozen)
            {
                // Gentle ~15 Hz DC blocker in the feedback path so high feedback never drifts
                pp_hp_l_ += (pp_lp_l_ - pp_hp_l_) >> 9;
                pp_hp_r_ += (pp_lp_r_ - pp_hp_r_) >> 9;
                const int32_t fl = pp_lp_l_ - pp_hp_l_;
                const int32_t fr = pp_lp_r_ - pp_hp_r_;

                const int32_t wl = soft_clip_q15(((in_m * p_.pp_in_l_q15) >> 15) + ((fr * p_.pp_fb_q15) >> 15));
                const int32_t wr = soft_clip_q15(((in_m * p_.pp_in_r_q15) >> 15) + ((fl * p_.pp_fb_q15) >> 15));
                uint32_t wp_l = wp, wf_l = wp_frac_;
                uint32_t wp_r = wp, wf_r = wp_frac_;
                WriteVarispeed(bl, kStereoMask, wp_l, wf_l, prev_rec_l_, wl, cur_speed_q16_);
                WriteVarispeed(br, kStereoMask, wp_r, wf_r, prev_rec_r_, wr, cur_speed_q16_);
                wp_ = wp_l;
                wp_frac_ = wf_l;
            }

            ol[i] = static_cast<int16_t>(clamp_i(pp_lp_l_, -32767, 32767));
            orr[i] = static_cast<int16_t>(clamp_i(pp_lp_r_, -32767, 32767));
        }
    }

    int16_t *buf_ = nullptr;
    float sr_ = 44100.0f;
    uint32_t wp_ = 0;
    uint32_t wp_frac_ = 0;
    uint32_t frz_base_ = 0;
    uint32_t frz_pos_q16_ = 0;
    uint32_t clear_pos_ = kBufBytes;
    bool frozen_ = false;
    int32_t cur_speed_q16_ = 65536;
    int32_t prev_rec_l_ = 0, prev_rec_r_ = 0;

    int32_t td_back_q8_ = 11025 * 256;
    int32_t pp_back_l_q8_ = 11025 * 256;
    int32_t pp_back_r_q8_ = 11025 * 256;

    uint32_t wow_ph_ = 0;
    uint32_t flut_ph_ = 0;
    uint32_t rng_ = 0x5EED1234u;

    int32_t td_lp1_l_ = 0, td_lp2_l_ = 0, td_hp_l_ = 0;
    int32_t td_lp1_r_ = 0, td_lp2_r_ = 0, td_hp_r_ = 0;
    int32_t td_hiss_lp_ = 0;
    int32_t td_drop_env_q15_ = 32767;
    int32_t env_act_q15_ = 0;

    int32_t pp_lp_l_ = 0, pp_lp_r_ = 0;
    int32_t pp_hp_l_ = 0, pp_hp_r_ = 0;

    Params p_{};
    Params pending_{};
    volatile bool pending_dirty_ = false;
};

} // namespace kc
