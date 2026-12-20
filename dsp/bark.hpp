// SPDX-License-Identifier: MIT
// Kastle Crescent — BARK: drive / fold / crush. A fixed-point rewrite of Crescent's FX_DISTORT drive modes (Crescent
// `crescent/fx.c`, BARK page 1; the ring-mod page is dropped). New code from the design; no Crescent source copied.
//
// Shades: S-CURVE · HARD CLIP · FOLDBACK · TRI CLIP · SHRED · BITCRUSH · DRYAD.
// Controls (0..1): rate (TIME: sample-rate reducer before every mode, off from CCW to noon; BITCRUSH's own RATE),
// bias (FEEDBACK: asymmetric bias; FOLD on DRYAD), drive (AMOUNT; BITS on BITCRUSH), tone (X: LP <- flat -> HP),
// spread (Y: how much the right channel's bias opposes the left's; 1 = Crescent's fully opposed stereo bias).
// LEVEL is replaced by automatic gain compensation: the wet level follows the input level (never boosts).
//
// RP2040: integer per-sample path (q15, 32-bit multiplies); controls and the gain follower are float at block rate.
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

#ifndef KC_FASTCODE
#define KC_FASTCODE
#endif
#ifndef KC_FASTDATA
#define KC_FASTDATA
#endif

namespace kc
{

namespace bark_detail
{
static inline int32_t clamp_i(int32_t x, int32_t lo, int32_t hi) { return x < lo ? lo : (x > hi ? hi : x); }
static inline float clamp_f(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
/// (x * a) >> 15 for |x| < 2^30, |a| < 2^16
static inline int32_t mul15(int32_t x, int32_t a) { return (x >> 15) * a + (((x & 0x7FFF) * a) >> 15); }

// tanh on [0, 4) in 256 steps (q15), linear interpolation. Built once (Init).
struct TanhLut
{
    int16_t t[258];
    void Build()
    {
        for (int i = 0; i < 258; ++i)
            t[i] = (int16_t)std::lround(std::tanh(4.0 * i / 256.0) * 32767.0);
    }
};
}  // namespace bark_detail

class Bark
{
public:
    enum Mode : uint8_t
    {
        SCURVE = 0,
        HARD,
        FOLD,
        TRI,
        SHRED,
        CRUSH,
        DRYAD,
        kModes
    };

    struct Controls
    {
        float rate = 0.0f;
        float bias = 0.0f;
        float drive = 0.3f;
        float tone = 0.5f;
        float spread = 1.0f;
        uint8_t mode = SCURVE;
    };

    void Init(float sample_rate)
    {
        sr_ = sample_rate;
        lut_.Build();
        Clear();
        pending_dirty_ = false;
        SetControls(Controls{});
        ApplyPending();
        gain_q15_ = 32767;
        gain_target_q15_ = 32767;
        env_in_q15_ = env_out_q15_ = 0;
    }

    void Clear()
    {
        for (int c = 0; c < 2; ++c)
        {
            hp1_[c] = hp2_[c] = lp_[c] = 0;
            sag_[c] = 0;
            phase_[c] = 0;
            hold_[c] = 0;
            dc_x_[c] = dc_y_[c] = 0;
            for (int k = 0; k < 4 * kOsM; ++k)
                os_x_[c][k] = os_o_[c][k] = 0;
            for (int k = 0; k < kOsM; ++k)
                os_e_[c][k] = 0;
        }
    }

    bool SetControls(const Controls &c)
    {
        using namespace bark_detail;
        if (pending_dirty_)
            return false;
        P p;
        p.mode = c.mode < kModes ? c.mode : (uint8_t)SCURVE;
        const float rate = clamp_f(c.rate, 0.0f, 1.0f);
        const float k0 = clamp_f(c.drive, 0.0f, 1.0f);
        const float k2 = clamp_f(c.bias, 0.0f, 1.0f);
        const float tone = clamp_f(c.tone, 0.0f, 1.0f);
        const float rsign = 1.0f - 2.0f * clamp_f(c.spread, 0.0f, 1.0f);  // right channel's bias factor

        // TIME: off from CCW to noon (the knob's resting place, so the shades are heard clean and oversampled);
        // noon -> CW = 44 kHz down to ~1.2 kHz (Crescent went to ~150 Hz, which buried every mode); Q16 phase step
        const float rr = (rate - 0.52f) * (1.0f / 0.48f);
        p.step = rr <= 0.0f ? 65536 : (int32_t)(65536.0f * std::exp2(-rr * 5.2f));
        p.step = p.step < 1 ? 1 : p.step;

        // X: bipolar tone. < 0.45 post-LP 420 Hz .. 17.7 kHz; 0.45..0.55 flat; > 0.55 pre-HP (2 poles) 30 Hz .. 2.7 kHz
        float fc = 0.0f;
        p.hp = false;
        if (tone < 0.45f)
            fc = 420.0f * std::exp2(tone / 0.45f * 5.4f);
        else if (tone > 0.55f)
            fc = 30.0f * std::exp2((tone - 0.55f) / 0.45f * 6.5f), p.hp = true;
        const float w = 6.2831853f * fc / sr_;
        p.tone_a = fc > 0.0f ? (int32_t)(32768.0f * w / (1.0f + w)) : 0;

        float drive = 1.0f;
        switch (p.mode)
        {
            // Full Crescent drive gains (2x oversampled): enough gain to push normal Kastle line-level inputs
            // (-20..-12 dBFS) well past the clip / fold / shred thresholds.
            case HARD: drive = std::exp2(k0 * 6.5f); break;              // 1x .. 90.5x
            case FOLD: drive = std::exp2(k0 * 5.2f); break;              // 1x .. 36.8x
            case TRI: drive = std::exp2(k0 * 5.5f); break;               // 1x .. 45.3x
            case SHRED: drive = std::exp2(k0 * 5.8f); break;             // 1x .. 55.7x
            case DRYAD: drive = 1.0f + 5.0f * k0 + 18.0f * k0 * k0; break; // 1x .. 24x
            case CRUSH: drive = 1.0f; break;
            default: drive = std::exp2(k0 * 6.0f); break;                // S-CURVE 1x .. 64x
        }
        p.drive_q12 = (int32_t)(drive * 4096.0f);

        if (p.mode == CRUSH)
        {
            // AMOUNT = BITS: 16 -> ~1.15 bits (Crescent); input gain 1 + 3 k
            const float bits = k0 < 0.01f ? 16.0f : 16.0f * std::exp2(-k0 * 3.8f);
            const float levels = std::exp2(bits - 1.0f);
            p.crush_q8 = levels > 8192.0f ? 0 : (int32_t)(32768.0f * 256.0f / levels);  // quantiser step, Q8
            p.crush_gain_q12 = (int32_t)((1.0f + k0 * 3.0f) * 4096.0f);
            const float b = 0.45f * k2;
            p.bias[0] = (int32_t)(b * 32768.0f);
            p.bias[1] = (int32_t)(b * rsign * 32768.0f);
            for (int ch = 0; ch < 2; ++ch)  // the quantised bias, so silence stays silent
                p.dc[ch] = p.crush_q8 ? Quant(p.bias[ch], p.crush_q8) : 0;
        }
        else if (p.mode == DRYAD)
        {
            // FEEDBACK = FOLD (Crescent's k2); bias grows with drive and fold
            p.bypass = k0 < 0.005f && k2 < 0.005f;
            const float d_bias = 0.34f * k0 + 0.14f * k2;
            const float fmix = clamp_f(0.18f * k0 * k0 + 0.72f * k2, 0.0f, 0.85f);
            p.bias[0] = (int32_t)(d_bias * 32768.0f);
            p.bias[1] = (int32_t)(d_bias * rsign * 32768.0f);
            for (int ch = 0; ch < 2; ++ch)
                p.dc[ch] = SoftClip(p.bias[ch]);
            const float norm = 1.0f - 0.28f * SoftClipF(d_bias);
            p.w_tri = (int32_t)((1.0f - 0.52f * fmix) * norm * 32768.0f);
            p.w_fld = (int32_t)(0.78f * fmix * norm * 32768.0f);
            p.has_fld = fmix > 0.005f;
        }
        else
        {
            // asymmetric bias (Crescent: +-0.45 k2, DC of the curve at rest removed)
            p.asym = k2 > 0.005f;
            const float b = 0.45f * k2;
            p.bias[0] = (int32_t)(b * 32768.0f);
            p.bias[1] = (int32_t)(b * rsign * 32768.0f);
            for (int ch = 0; ch < 2; ++ch)
                p.dc[ch] = p.asym ? Curve(p.mode, p.bias[ch]) : 0;
        }
        pending_ = p;
        std::atomic_signal_fence(std::memory_order_release);
        pending_dirty_ = true;
        return true;
    }

    void ApplyPending()
    {
        if (!pending_dirty_)
            return;
        std::atomic_signal_fence(std::memory_order_acquire);
        const P old = p_;
        p_ = pending_;
        std::atomic_signal_fence(std::memory_order_release);
        pending_dirty_ = false;
        if (old.mode != p_.mode || old.hp != p_.hp)
            for (int c = 0; c < 2; ++c)
                hp1_[c] = hp2_[c] = lp_[c] = 0;
    }

    // runs from flash (XIP cache), not RAM: ~9 % CPU, and RAM is tight once the reverb buffer is in
    __attribute__((noinline)) void Process(const int16_t *in_l, const int16_t *in_r, int16_t *out_l, int16_t *out_r, size_t n)
    {
        using namespace bark_detail;
        const P &p = p_;
        const int32_t g = gain_q15_;
        const int32_t g_end = gain_target_q15_;
        const int32_t dg = (g_end - g) / (int32_t)(n ? n : 1);
        int32_t gi = g;
        uint32_t sum_in = 0, sum_out = 0;
        for (size_t i = 0; i < n; ++i)
        {
            gi += dg;
            for (int ch = 0; ch < 2; ++ch)
            {
                const int32_t xin = ch ? in_r[i] : in_l[i];
                sum_in += (uint32_t)(xin < 0 ? -xin : xin);
                // TIME: sample-rate reducer (sample & hold at the reduced rate) before every mode
                int32_t ph = phase_[ch] + p.step;
                const bool take = ph >= 65536;
                if (take)
                    ph -= 65536;
                phase_[ch] = ph;
                if (!take)
                {
                    // held sample: the shaper output is held too (Crescent's crush holds its own output)
                    const int32_t y = Post(ch, hold_[ch]);
                    sum_out += (uint32_t)(y < 0 ? -y : y);
                    Store(ch ? out_r : out_l, i, y, gi);
                    continue;
                }
                int32_t x = xin;
                if (p.hp && p.tone_a)
                {
                    // two one-pole high-passes (states in Q23 so they settle to < 1 LSB)
                    hp1_[ch] += mul15(x * 256 - hp1_[ch], p.tone_a);
                    x -= hp1_[ch] >> 8;
                    hp2_[ch] += mul15(x * 256 - hp2_[ch], p.tone_a);
                    x -= hp2_[ch] >> 8;
                }
                // 2x oversampled shaping (the curves' harmonics would otherwise fold back as aliasing), except
                // BITCRUSH and while the rate reducer runs, whose aliasing is the point
                hold_[ch] = (p.step == 65536 && p.mode != CRUSH) ? Oversampled(ch, x) : Shape(ch, x);
                const int32_t y = Post(ch, hold_[ch]);
                sum_out += (uint32_t)(y < 0 ? -y : y);
                Store(ch ? out_r : out_l, i, y, gi);
            }
        }
        // automatic gain compensation (block rate, pure integer): wet level follows input level, capped at unity
        const uint32_t denom = (uint32_t)(n ? 2u * n : 1u);
        const int32_t a_in = (int32_t)(sum_in / denom);   // Q15
        const int32_t a_out = (int32_t)(sum_out / denom); // Q15
        // env in Q23 so 0.03 (983 in Q15) settles smoothly without quantisation stall
        env_in_q15_ += mul15(a_in * 256 - env_in_q15_, kEnvAQ15);
        env_out_q15_ += mul15(a_out * 256 - env_out_q15_, kEnvAQ15);
        gain_q15_ = gain_target_q15_;
        int32_t tgt = 32767;
        if (env_out_q15_ > 839)  // > 1e-4 in Q23
        {
            const uint32_t ei = env_in_q15_ > 0 ? (uint32_t)env_in_q15_ : 0u;
            const uint32_t eo = (uint32_t)env_out_q15_;
            if (ei < eo)
            {
                // ei * 32767 / eo without 64-bit: shift both down by 8 (back to Q15, <= 32768)
                const uint32_t eo15 = eo >> 8;
                tgt = eo15 ? (int32_t)(((ei >> 8) * 32767u) / eo15) : 32767;
            }
        }
        tgt = clamp_i(tgt, 3277, 32767);  // 0.1 .. 1.0
        gain_target_q15_ += (tgt - gain_target_q15_) >> 2;  // 0.25
    }

    // --- introspection for tests ---
    float Gain() const { return (float)gain_target_q15_ * (1.0f / 32767.0f); }
    int32_t ShapeForTest(int ch, int32_t x) { return Shape(ch, x); }

private:
    struct P
    {
        uint8_t mode = SCURVE;
        bool hp = false, asym = false, bypass = false, has_fld = false;
        int32_t step = 65536, tone_a = 0, drive_q12 = 4096;
        int32_t bias[2] = {0, 0}, dc[2] = {0, 0};
        int32_t crush_q8 = 0, crush_gain_q12 = 4096;
        int32_t w_tri = 32767, w_fld = 0;
    };
    static constexpr int32_t kEnvAQ15 = 983;  // 0.03 per 48-sample block: ~35 ms

    static float SoftClipF(float x)
    {
        const float ax = std::fabs(x);
        if (ax < 2.5f)
            return x * (1.0f - ax * (0.32f - 0.032f * ax));
        return x > 0.0f ? 1.0f : -1.0f;
    }
    /// Crescent's fx_soft_clip: x (1 - |x| (0.32 - 0.032 |x|)), = +-1 from |x| = 2.5. q15 in/out.
    static inline int32_t SoftClip(int32_t x)
    {
        const int32_t ax = x < 0 ? -x : x;
        if (ax >= 81920)
            return x < 0 ? -32767 : 32767;
        const int32_t inner = 10486 - ((ax * 1049) >> 15);  // 0.32 - 0.032 |x|, q15
        int32_t y = ax - ((ax * ((ax * inner) >> 15)) >> 15);
        y = y > 32767 ? 32767 : y;
        return x < 0 ? -y : y;
    }
    inline int32_t Tanh(int32_t v) const
    {
        const int32_t av = v < 0 ? -v : v;
        if (av >= 4 * 32768)
            return v < 0 ? -32767 : 32767;
        const int32_t i = av >> 9, f = av & 511;
        const int32_t y = lut_.t[i] + (((lut_.t[i + 1] - lut_.t[i]) * f) >> 9);
        return v < 0 ? -y : y;
    }
    /// floor(xs / step + 0.5) * step, step in Q8 (the RP2040's hardware divider)
    static inline int32_t Quant(int32_t xs, int32_t step_q8)
    {
        const int32_t num = xs * 256 + (step_q8 >> 1);
        int32_t q = num / step_q8;
        if (num < 0 && q * step_q8 != num)
            --q;
        return (q * step_q8) >> 8;
    }
    /// symmetric triangle fold: unity slope in [-1, 1], period 4 (Crescent FOLDBACK and tri_fold)
    static inline int32_t Fold(int32_t v)
    {
        using bark_detail::clamp_i;
        const int32_t u = (v + 32768) & 0x1FFFF;
        const int32_t d = u - 65536;
        return clamp_i(32768 - (d < 0 ? -d : d), -32767, 32767);
    }
    inline int32_t Curve(uint8_t mode, int32_t v) const
    {
        using bark_detail::clamp_i;
        switch (mode)
        {
            case HARD: return clamp_i(v, -32767, 32767);
            case FOLD: return Fold(v);
            case TRI:
            {
                const int32_t av = v < 0 ? -v : v;
                if (av <= 32767)
                    return v;
                if (av < 65536)
                    return v > 0 ? 65536 - av : av - 65536;
                return 0;
            }
            case SHRED:
            {
                const int32_t av = v < 0 ? -v : v;
                if (av <= 21299)  // 0.65
                    return v;
                const int32_t w = (v >> 1) + 16384;
                const int32_t saw = 2 * (w & 0x7FFF) - 32768;
                const int32_t blend = clamp_i(((av < 45000 ? av - 21299 : 23701) * 45875) >> 15, 0, 32768);  // (|v|-.65)*1.4
                const int32_t bt = (blend * 27853) >> 15;                                 // 0.85 blend
                return (Tanh(v) * (32768 - bt) + saw * bt) >> 15;
            }
            default: return Tanh(v);
        }
    }

    inline int32_t Shape(int ch, int32_t x)
    {
        using namespace bark_detail;
        const P &p = p_;
        const int32_t v = ((x >> 4) * p.drive_q12 >> 8) + (((x & 15) * p.drive_q12) >> 12);  // x * drive, < 2^22
        switch (p.mode)
        {
            case CRUSH:
            {
                if (!p.crush_q8)
                    return clamp_i(x, -32767, 32767);
                const int32_t xs = clamp_i(((x * p.crush_gain_q12) >> 12) + p.bias[ch], -32768, 32767);
                return clamp_i(Quant(xs, p.crush_q8) - p.dc[ch], -32767, 32767);
            }
            case DRYAD:
            {
                if (p.bypass)
                    return x;
                const int32_t ax = x < 0 ? -x : x;
                // input-level sag (Q23 state): 0.012 attack / 0.0005 release per sample
                sag_[ch] += mul15(ax * 256 - sag_[ch], ax * 256 > sag_[ch] ? 393 : 16);
                const int32_t sag_c = clamp_i(sag_[ch] >> 8, 0, 39322);                   // <= 1.2
                const int32_t dr = mul15(v, 32768 - ((sag_c * 9175) >> 15));             // 1 - 0.28 sag
                const int32_t tri = SoftClip(dr + p.bias[ch]) - p.dc[ch];
                int32_t s = mul15(tri, p.w_tri);
                if (p.has_fld)
                {
                    const int32_t fld = SoftClip(mul15(Fold(mul15(dr, 18022)), 47514));  // fold(dr .55) * 1.45
                    s += mul15(fld, p.w_fld);
                }
                return SoftClip(s);
            }
            default:
                if (p.asym)
                    return clamp_i(Curve(p.mode, v + p.bias[ch]) - p.dc[ch], -32767, 32767);
                return Curve(p.mode, v);
        }
    }

    // 19-tap half-band (Kaiser 5): side taps c1..c5 in Q16, centre 0.5. -56 dB from 0.35 fs.
    static constexpr int kOsM = 5;
    static constexpr int32_t kHb[kOsM] = {20301, -5394, 1985, -600, 85};

    /// 2x: interpolate (half-band), shape both phases, decimate (half-band). Latency 9 samples.
    inline int32_t Oversampled(int ch, int32_t x)
    {
        using bark_detail::clamp_i;
        // input history, doubled ring so the last 2M samples are contiguous: h[0] = newest
        int &xi = os_xi_[ch];
        xi = xi == 0 ? 2 * kOsM - 1 : xi - 1;
        os_x_[ch][xi] = os_x_[ch][xi + 2 * kOsM] = x;
        const int32_t *h = &os_x_[ch][xi];  // h[t] = x[N - t]
        const int32_t even = h[kOsM];       // x[N - M]
        int32_t acc = 0;
        for (int j = 1; j <= kOsM; ++j)     // x[N-M+j] + x[N-M-j+1]
            acc += kHb[j - 1] * (h[kOsM - j] + h[kOsM + j - 1]);
        const int32_t odd = clamp_i(acc >> 15, -65536, 65536);
        // shaped history: o ring (2M, doubled), e ring (M)
        int &oi = os_oi_[ch];
        oi = oi == 0 ? 2 * kOsM - 1 : oi - 1;
        const int32_t se = Shape(ch, even), so = Shape(ch, odd);
        os_o_[ch][oi] = os_o_[ch][oi + 2 * kOsM] = so;
        int &ei = os_ei_[ch];
        ei = ei == 0 ? kOsM - 1 : ei - 1;
        os_e_[ch][ei] = se;
        const int32_t *o = &os_o_[ch][oi];          // o[t] = o[K - t]
        const int32_t e_mid = os_e_[ch][ei == 0 ? kOsM - 1 : ei - 1];  // e[K - (M - 1)]
        int32_t dacc = 0;
        for (int j = 1; j <= kOsM; ++j)  // o[K-M+j] + o[K-M+1-j]... = o[t = M - j] + o[t = M - 1 + j]
            dacc += kHb[j - 1] * (o[kOsM - j] + o[kOsM - 1 + j]);
        return clamp_i((e_mid >> 1) + (dacc >> 16), -32767, 32767);
    }

    /// post-LP tone + DC blocker (asymmetric curves make DC)
    inline int32_t Post(int ch, int32_t y)
    {
        using namespace bark_detail;
        const P &p = p_;
        if (!p.hp && p.tone_a)
        {
            lp_[ch] += mul15(y * 256 - lp_[ch], p.tone_a);
            y = lp_[ch] >> 8;
        }
        dc_y_[ch] += (y - dc_x_[ch]) * 256 - (dc_y_[ch] >> 10);  // ~7 Hz
        dc_x_[ch] = y;
        return dc_y_[ch] >> 8;
    }

    static inline void Store(int16_t *out, size_t i, int32_t y, int32_t g)
    {
        out[i] = (int16_t)bark_detail::clamp_i((y * g) >> 15, -32767, 32767);
    }

    float sr_ = 44000.0f;
    bark_detail::TanhLut lut_;
    P p_, pending_;
    volatile bool pending_dirty_ = false;
    int32_t hp1_[2] = {}, hp2_[2] = {}, lp_[2] = {}, sag_[2] = {}, phase_[2] = {}, hold_[2] = {};
    int32_t dc_x_[2] = {}, dc_y_[2] = {};
    int32_t os_x_[2][4 * kOsM] = {}, os_o_[2][4 * kOsM] = {}, os_e_[2][kOsM] = {};
    int os_xi_[2] = {}, os_oi_[2] = {}, os_ei_[2] = {};
    int32_t gain_q15_ = 32767, gain_target_q15_ = 32767, env_in_q15_ = 0, env_out_q15_ = 0;
};

}  // namespace kc
