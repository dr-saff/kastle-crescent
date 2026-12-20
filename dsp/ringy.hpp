// SPDX-License-Identifier: MIT
// Kastle Crescent — RINGY: fixed-point modal resonator after Crescent's Ringy (Crescent `crescent/rings_wrap.cc`,
// MODAL model), itself built on the design of Mutable Instruments Rings' modal Resonator. New code from the design.
//
// Controls (docs/UI.md): damping (TIME), brightness (FEEDBACK), structure (AMOUNT), position (X), tune (Y, +-24 st
// with a noon detent and fine clicks), note (PITCH_1 1 V/oct, C3 unpatched). TRIG = strum (an internal filtered
// impulse, so it rings without input), RESET = damp all modes.
//
// RP2040: 16 Chamberlin state-variable band-passes, integer only. The coefficient products use 32x32->32 partial
// products (single-cycle MULS) instead of 64-bit multiplies. Mode tables are computed at control rate.
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>

#ifndef KC_FASTCODE
#define KC_FASTCODE
#endif

namespace kc
{

namespace ringy_detail
{
static inline int32_t clamp_i(int32_t x, int32_t lo, int32_t hi) { return x < lo ? lo : (x > hi ? hi : x); }
static inline float clamp_f(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

/// (c * x) >> 29 for 0 <= c < 2^30 (Q29 coefficient < 2.0) and |x| < 2^29, with 32-bit multiplies only.
static inline int32_t mul_q29(int32_t c, int32_t x)
{
    const int32_t ch = c >> 15, cl = c & 0x7FFF;
    const int32_t xh = x >> 15, xl = x & 0x7FFF;
    return 2 * ch * xh + ((ch * xl + cl * xh) >> 14) + ((cl * xl) >> 29);
}

/// A coefficient c as a 16-bit mantissa and a shift: c = m / 2^(15 + sh), m in [32768, 65535] when possible.
struct Coef
{
    uint16_t m = 0;
    uint8_t sh = 0;
    static Coef From(float c)
    {
        Coef k;
        if (c <= 0.0f)
            return k;
        int sh = 0;
        while (sh < 16 && c * (float)(1u << (16 + sh)) < 65536.0f)
            ++sh;
        float m = c * (float)(1u << (15 + sh));
        k.m = (uint16_t)(m > 65535.0f ? 65535.0f : m + 0.5f);
        k.sh = (uint8_t)sh;
        return k;
    }
};

/// x * c for |x| < 2^29 with c a Coef: two single-cycle 32-bit multiplies.
static inline int32_t mul_c(int32_t x, uint32_t m, uint32_t sh)
{
    const int32_t hi = (x >> 15) * (int32_t)m;                          // < 2^30
    const int32_t lo = (int32_t)(((uint32_t)(x & 0x7FFF) * m) >> 15);   // < 2^16
    return (hi + lo) >> sh;
}

/// (x * a) >> 15 for |a| <= 32767 and |x| < 2^30, with 32-bit multiplies only.
static inline int32_t mul_q15(int32_t x, int32_t a) { return (x >> 15) * a + (((x & 0x7FFF) * a) >> 15); }

// Crescent fast_soft_limit (cubic, saturates at |x| >= 1.5), q15 in/out
static inline int32_t soft_limit_q15(int32_t x)
{
    const int32_t ax = x < 0 ? -x : x;
    if (ax >= 49152)
        return x < 0 ? -32767 : 32767;
    const int32_t h = ax >> 1;
    const int32_t x2 = (h * h) >> 13;  // x^2, q15
    int32_t y = ax - ((ax * ((x2 * 4855) >> 15)) >> 15);  // x (1 - 4/27 x^2), symmetric, fits 32 bits
    y = y > 32767 ? 32767 : y;
    return x < 0 ? -y : y;
}

// Crescent fx_rings_tune_st: noon detent, 4 fine clicks (5, 12, 25, 50 cents), then 1..24 semitones
static inline float TuneSemitones(float k)
{
    float d = clamp_f(k, 0.0f, 1.0f) - 0.5f;
    float ad = d < 0.0f ? -d : d, sign = d < 0.0f ? -1.0f : 1.0f;
    if (ad <= 0.01f)
        return 0.0f;
    if (ad <= 0.10f)
    {
        static const float kKnots[6] = {0.0f, 0.05f, 0.12f, 0.25f, 0.50f, 1.00f};
        float u = ad * 50.0f;
        int i = (int)u;
        if (i >= 5)
            return sign;
        return sign * (kKnots[i] + (kKnots[i + 1] - kKnots[i]) * (u - (float)i));
    }
    return sign * (1.0f + (ad - 0.10f) * (23.0f / 0.40f));
}

// Rings lut_stiffness (resources/lookup_tables.py), evaluated directly
static inline float Stiffness(float g)
{
    g = clamp_f(g, 0.0f, 1.0f);
    if (g >= 0.996f)
        return 2.0f;
    if (g < 0.25f)
        return -(0.25f - g) * 0.25f;
    if (g < 0.3f)
        return 0.0f;
    if (g < 0.9f)
        return 0.01f * std::pow(10.0f, (g - 0.3f) / 0.6f * 2.005f) - 0.01f;
    float h = (g - 0.9f) / 0.1f;
    return 1.5f - std::cos(h * h * 3.14159265f) * 0.5f;
}
}  // namespace ringy_detail

class Ringy
{
public:
    static constexpr int kModes = 16;
    static constexpr float kMaxPartial = 0.24f;  // Chamberlin SVF stays well-behaved below fs/4
    static constexpr float kMaxQ = 20000.0f;     // bounds the state (headroom) and the longest ring (~1 min)

    struct Controls
    {
        float damping = 0.5f;
        float brightness = 0.5f;
        float structure = 0.25f;
        float position = 0.5f;
        float tune = 0.5f;   // 0..1, noon = unison
        float note = 48.0f;  // MIDI note (C3 = 48)
        float width = 1.0f;  // Y knob 0..1: 0 = mono (odd+even)/2, 1 = full odd->L / even->R split
    };

    void Init(float sample_rate)
    {
        sr_ = sample_rate;
        Damp();
        dc_x_ = dc_y_ = 0;
        exc_lp_ = 0;
        strum_ = false;
        SetControls(Controls{});
        ApplyPending();
    }

    /// Control-rate update (UI loop). Returns false if the previous update hasn't been consumed: retry next loop.
    bool SetControls(const Controls &c)
    {
        using namespace ringy_detail;
        if (pending_dirty_)
            return false;
        Params p;
        const float structure = clamp_f(c.structure, 0.0f, 1.0f);
        const float bright_in = clamp_f(c.brightness, 0.0f, 1.0f);
        const float damping = clamp_f(c.damping, 0.0f, 1.0f);
        p.note = clamp_f(c.note + TuneSemitones(c.tune), 12.0f, 108.0f);
        const float freq = 440.0f * std::exp2((p.note - 69.0f) / 12.0f) / sr_;

        // Rings Resonator::ComputeFilters (brightness squared as in Crescent's MODAL path)
        float stiffness = Stiffness(structure);
        float harmonic = freq, stretch = 1.0f;
        float q = 500.0f * std::pow(10.0f, 4.0f * damping);
        float ba = 1.0f - structure;
        ba *= ba;
        ba *= ba;
        ba *= ba;
        const float brightness = bright_in * bright_in * (1.0f - 0.2f * ba);
        float q_loss = brightness * (2.0f - brightness) * 0.85f + 0.15f;
        const float q_loss_rate = structure * (2.0f - structure) * 0.1f;
        // POSITION: amplitude of mode i = cos(2 pi i pos); X spans 0.12..0.88 to avoid the dead nodes at the ends
        const float pos = 0.12f + 0.76f * clamp_f(c.position, 0.0f, 1.0f);
        p.n = 0;
        for (int i = 0; i < kModes; ++i)
        {
            float pf = harmonic * stretch;
            if (pf >= kMaxPartial || pf <= 0.0f)
                break;
            const float f = 2.0f * std::sin(3.14159265f * pf);
            float Q = clamp_f(1.0f + pf * q, 1.0f, kMaxQ);
            float d = 1.0f / Q;
            if (d > 1.85f - f)  // Chamberlin stability margin at high frequency / low Q
                d = 1.85f - f;
            p.f[i] = Coef::From(f);
            p.d[i] = Coef::From(d);
            p.amp[i] = (int16_t)(std::cos(6.2831853f * pos * (float)i) * 32767.0f);
            p.n = i + 1;
            stretch += stiffness;
            stiffness *= stiffness < 0.0f ? 0.93f : 0.98f;
            q_loss += q_loss_rate * (1.0f - q_loss);
            harmonic += freq;
            q *= q_loss;
        }
        // Strum excitation (Rings modal voice): an impulse low-passed at freq * 2^((brightness - 0.5) * 3 + 2)
        float cutoff = clamp_f(freq * std::exp2((bright_in - 0.5f) * 3.0f + 2.0f), 0.002f, 0.45f);
        float pulse = clamp_f(0.85f * std::exp2(cutoff * cutoff * 2.0f) / (cutoff + 0.04f), 0.0f, 10.0f);
        const float lp_c = 1.0f - std::exp(-6.2831853f * cutoff);
        p.exc_lp_c = (int32_t)(lp_c * 32767.0f);
        // pulse scaled to the FX input path (x 3.8 / 1.4 output gain ratio of Crescent's voice vs FX), x0.125 x4 units
        p.strum_amp = (int32_t)clamp_f(pulse * 2.7f * 0.125f * 4.0f * 32768.0f, 0.0f, 400000.0f);
        p.width_q15 = (int32_t)(clamp_f(c.width, 0.0f, 1.0f) * 32767.0f);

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
        const int old_n = p_.n;
        p_ = pending_;
        std::atomic_signal_fence(std::memory_order_release);
        pending_dirty_ = false;
        for (int i = 0; i < kModes; ++i)
        {
            Mode &m = modes_[i];
            const bool on = i < p_.n;
            m.fm = on ? p_.f[i].m : 0;
            m.fsh = on ? p_.f[i].sh : 0;
            m.dm = on ? p_.d[i].m : 0;
            m.dsh = on ? p_.d[i].sh : 0;
            m.amp = on ? p_.amp[i] : 0;
            if (!on && i < old_n)  // modes that left the range: silence them
                m.lp = m.bp = 0;
        }
    }

    /// TRIG rising edge: pluck the resonator.
    void Strum() { strum_ = true; }

    /// RESET: stop all ringing.
    void Damp()
    {
        for (auto &m : modes_)
            m.lp = m.bp = 0;
        exc_lp_ = exc_imp_ = 0;  // also drop a strum still in the excitation filter
        dc_y_ = 0;               // and the input DC blocker's tail
        strum_ = false;
    }

    KC_FASTCODE void Process(const int16_t *in_l, const int16_t *in_r, int16_t *out_l, int16_t *out_r, size_t n)
    {
        using namespace ringy_detail;
        const int pairs = (p_.n + 1) >> 1;  // modes in odd/even pairs (an unused partner has zero coefficients)
        for (size_t si = 0; si < n; ++si)
        {
            // input: soft limit (x0.7), 15 Hz DC blocker, x0.125 into the modes; state units are q15 x 4
            int32_t x = ((int32_t)in_l[si] + (int32_t)in_r[si]) >> 1;
            x = soft_limit_q15((x * 22938) >> 15);
            int32_t x8 = x * 256;
            int32_t y = x8 - dc_x_ + dc_y_ - ((dc_y_ * 70) >> 15);  // pole 1 - 2 pi 15 / 44000
            dc_x_ = x8;
            dc_y_ = y;
            int32_t exc = y >> 9;  // >> 8, x0.125 (>> 3), x4 units (<< 2)
            if (strum_)
            {
                strum_ = false;
                exc_imp_ = p_.strum_amp;
            }
            exc_lp_ += mul_q15(exc_imp_ - exc_lp_, p_.exc_lp_c);
            exc_imp_ = 0;
            exc += exc_lp_;
            exc = clamp_i(exc, -(1 << 19), 1 << 19);

            int32_t odd = 0, even = 0;
            Mode *m = modes_;
            for (int k = 0; k < pairs; ++k, m += 2)
            {
                odd += Step(m[0], exc);
                even += Step(m[1], exc);
            }
            // width (0..32767): 0 = mono (odd + even)/2 on both sides, 32767 = full odd -> L, even -> R
            const int32_t mid = (odd + even) >> 1;
            const int32_t side = (clamp_i((odd - even) >> 1, -40000, 40000) * p_.width_q15) >> 15;
            // x1.4 then soft limit (Crescent FX path)
            out_l[si] = (int16_t)soft_limit_q15((clamp_i(mid + side, -40000, 40000) * 22938) >> 14);
            out_r[si] = (int16_t)soft_limit_q15((clamp_i(mid - side, -40000, 40000) * 22938) >> 14);
        }
    }

    // --- introspection for tests ---
    int Modes() const { return p_.n; }
    float Note() const { return p_.note; }
    int32_t Energy() const
    {
        int64_t e = 0;
        for (const auto &m : modes_)
            e += (int64_t)(m.bp < 0 ? -m.bp : m.bp);
        return (int32_t)(e > 0x7FFFFFFF ? 0x7FFFFFFF : e);
    }

private:
    struct Params
    {
        int n = 0;
        float note = 48.0f;
        ringy_detail::Coef f[kModes], d[kModes];
        int16_t amp[kModes] = {};
        int32_t exc_lp_c = 16384, strum_amp = 0, width_q15 = 32767;
    };

    struct Mode
    {
        int32_t lp, bp;
        uint16_t fm, dm;
        uint8_t fsh, dsh;
        int16_t amp;
    };

    // One Chamberlin band-pass step; states are q15 x 4 and bounded to 2^27 (|hp| < 2^29 for mul_c).
    static inline int32_t Step(Mode &m, int32_t exc)
    {
        using namespace ringy_detail;
        constexpr int32_t kLim = 1 << 27;
        int32_t bp = m.bp;
        int32_t lp = m.lp + mul_c(bp, m.fm, m.fsh);
        lp = lp > kLim ? kLim : (lp < -kLim ? -kLim : lp);
        const int32_t hp = exc - lp - mul_c(bp, m.dm, m.dsh);
        bp += mul_c(hp, m.fm, m.fsh);
        bp = bp > kLim ? kLim : (bp < -kLim ? -kLim : bp);
        m.lp = lp;
        m.bp = bp;
        return mul_q15(bp, m.amp) >> 2;  // back to q15 units
    }

    float sr_ = 44000.0f;
    Params p_, pending_;
    Mode modes_[kModes] = {};
    volatile bool pending_dirty_ = false;
    volatile bool strum_ = false;
    int32_t dc_x_ = 0, dc_y_ = 0, exc_lp_ = 0, exc_imp_ = 0;
};

}  // namespace kc
