// SPDX-License-Identifier: MPL-2.0
// Copyright (C) 2026 the Crescent project
// Kastle Crescent: fixed-point (Q15/Q23) port of Crescent's 5-mode SAP stereo phase/chorus hybrid FX engine.
// Header-only, no SDK dependencies, pure integer audio loop (zero float in Process), placement-constructed in g_pool.
//
//   0 LATEX : Self-PM / Cross-FM Through-Zero Tape Flanger
//   1 WOUND : Ghost-Multiply Resonant Formant Phaser (dry + AP/SVF -> dry * AP/SVF)
//   2 CONE  : Kleimola Audio-Rate All-Pass FM (12-stage quadrature sine / stepped S&H)
//   3 SLICE : Starved-BBD Lorenz Chaos Swarm (3D Lorenz ODE + variable-clock BBD aliasing + sputter)
//   4 BURL  : Whirlpool Feber Mashup (env-bent counter-rotating 16th-order Hilbert SSB + wavefold <-> L*R x-ring)
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifndef KC_FASTCODE
#define KC_FASTCODE
#endif
#ifndef KC_FASTDATA
#define KC_FASTDATA
#endif

namespace kc
{

namespace sap_detail
{

static constexpr float kPi = 3.14159265358979323846f;
static constexpr float kTwoPi = 6.28318530717958647692f;

static inline float Clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }
static inline float ClampF(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static inline int32_t ClampI(int32_t v, int32_t lo, int32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }
static inline int16_t Sat16(int32_t v)
{
    return static_cast<int16_t>(v < -32767 ? -32767 : (v > 32767 ? 32767 : v));
}

// Q15 * Q15 -> Q15 (64-bit intermediate, overflow-proof)
static inline int32_t Mul15(int32_t a, int32_t b)
{
    return static_cast<int32_t>((static_cast<int64_t>(a) * b) >> 15);
}

// Q15 * Q15 -> Q15 fast 32-bit path (caller guarantees |a| <= 65535 and |b| <= 32767)
static inline int32_t Mul15Fast(int32_t a, int32_t b)
{
    return (a * b) >> 15;
}

// C1-continuous cubic soft-clipper in Q15: x * (1 - 4/27 * x^2) for |x| < 1.5, else +-1.0
static inline int32_t TanhQ15(int32_t x)
{
    if (x >= 49152)
        return 32767;
    if (x <= -49152)
        return -32767;
    const int32_t x2 = Mul15(x, x);                // max 73728
    const int32_t t = 32768 - ((x2 * 4855) >> 15); // 4855 = (4/27) * 32768
    return Mul15(x, t);
}

// Triangle wavefolder in Q15: maps Q15 x into [-32767, +32767] with unity slope at 0, period 4.0 (131072)
static inline int32_t FoldTriQ15(int32_t x)
{
    const uint32_t p = static_cast<uint32_t>(x + 32768) & 131071u;
    const int32_t y = (p < 65536u) ? (static_cast<int32_t>(p) - 32768) : (98304 - static_cast<int32_t>(p));
    return ClampI(y, -32767, 32767);
}

// LCG PRNG -> Q15 in [-32768, 32767]
static inline int32_t RandQ15(uint32_t &rng)
{
    rng = rng * 1664525u + 1013904223u;
    return static_cast<int32_t>(rng) >> 16;
}

// Smooth monotonic soft delay-offset bounder inside (-lo_lim, +hi_lim): u * lim / (lim + |u|)
static inline int32_t SoftOffQ8(int32_t u, int32_t lo_lim, int32_t hi_lim)
{
    const int32_t lim = (u < 0) ? lo_lim : hi_lim;
    if (lim <= 0)
        return 0;
    const int32_t au = (u < 0) ? -u : u;
    return static_cast<int32_t>((static_cast<int64_t>(u) * lim) / (static_cast<int64_t>(lim) + au + 1));
}

// Linear delay read on int16_t ring buffer; d_q8 in Q8 samples
static inline int32_t ReadLinRaw(const int16_t *buf, uint32_t mask, uint32_t w, int32_t d_q8)
{
    const uint32_t di = static_cast<uint32_t>(d_q8 >> 8);
    const int32_t f = d_q8 & 255;
    const uint32_t i0 = (w - di) & mask;
    const uint32_t i1 = (i0 - 1u) & mask;
    const int32_t y0 = buf[i0];
    const int32_t y1 = buf[i1];
    return y0 + (((y1 - y0) * f) >> 8);
}

// 4-point Catmull-Rom cubic Hermite delay read on int16_t ring buffer; d_q8 in Q8 samples
static inline int32_t ReadCubic(const int16_t *buf, uint32_t mask, uint32_t w, int32_t d_q8)
{
    const int32_t max_d = static_cast<int32_t>((mask - 3u) << 8);
    if (d_q8 < 512)
        d_q8 = 512;
    else if (d_q8 > max_d)
        d_q8 = max_d;
    const uint32_t di = static_cast<uint32_t>(d_q8 >> 8);
    const int32_t f = d_q8 & 255;
    const uint32_t i0 = (w - di) & mask;
    const uint32_t im1 = (i0 + 1u) & mask;
    const uint32_t i1 = (i0 - 1u) & mask;
    const uint32_t i2 = (i0 - 2u) & mask;
    const int32_t ym1 = buf[im1];
    const int32_t y0 = buf[i0];
    const int32_t y1 = buf[i1];
    const int32_t y2 = buf[i2];
    const int32_t c1 = (y1 - ym1) >> 1;
    const int32_t c2 = ym1 - ((5 * y0) >> 1) + 2 * y1 - (y2 >> 1);
    const int32_t c3 = ((y2 - ym1) >> 1) + ((3 * (y0 - y1)) >> 1);
    const int32_t t1 = ((c3 * f) >> 8) + c2;
    const int32_t t2 = ((t1 * f) >> 8) + c1;
    return ((t2 * f) >> 8) + y0;
}

// Olli Niemitalo 16th-order dual-branch IIR Hilbert transformer coefficients in Q15 (a^2 * 32768)
static constexpr int32_t kHilbA[4] = {15709, 28712, 32001, 32686}; // 0.47940, 0.87622, 0.97660, 0.99750
static constexpr int32_t kHilbB[4] = {5300, 24020, 30977, 32460};  // 0.16176, 0.73303, 0.94535, 0.99060

} // namespace sap_detail

class Sap
{
public:
    enum Mode : uint8_t
    {
        LATEX = 0,
        WOUND = 1,
        CONE = 2,
        SLICE = 3,
        BURL = 4,
        MODE_COUNT = 5
    };

    struct Controls
    {
        uint8_t shade = 0;   // 0..4 (LATEX, WOUND, CONE, SLICE, BURL)
        float time = 0.5f;   // POT_5: CENTER / RATE / FREQ / DRIFT / SPIN
        float fb = 0.5f;     // POT_6: SELF-PM / RESO / BIAS / STARVE / VORTEX
        float amount = 0.5f; // POT_4: X-FM / GHOST / INDEX / CHAOS / MORPH
        float x = 0.5f;      // POT_2: DAMP / CENTER / WAVE / SPUTTER / WHIP
        float width = 1.0f;  // POT_1: stereo width (0 = mono, 1 = full stereo)
    };

    static constexpr uint32_t kBufLen = 4096u;
    static constexpr uint32_t kBufMask = kBufLen - 1u;
    static constexpr uint32_t kRefLen = 2048u;
    static constexpr uint32_t kRefMask = kRefLen - 1u;
    static constexpr int kApStages = 12;

    void Init(float sample_rate)
    {
        fs_ = sample_rate > 1000.0f ? sample_rate : 44100.0f;
        BuildTables();
        Clear();
        rng_ = 0x53415021u;
        sh_l_ = 8192;
        sh_r_ = -8192;
        last_mode_ = 0xFFu;
        hold_ = false;
        Controls def{};
        SetControls(def);
        ApplyPending();
    }

    void Clear()
    {
        std::memset(buf_l_, 0, sizeof(buf_l_));
        std::memset(buf_r_, 0, sizeof(buf_r_));
        std::memset(ref_buf_, 0, sizeof(ref_buf_));
        ClearFilters();
        w_ = 0u;
        env_q15_ = 0;
        env_slow_q15_ = 0;
        // Warm-start Lorenz attractor in Q16
        lx_q16_ = 6554; // 0.1
        ly_q16_ = 0;
        lz_q16_ = 20 * 65536;
        for (int i = 0; i < 256; ++i)
        {
            StepLorenz(328); // dt = 0.005 * 65536 = 328
        }
    }

    void SetHold(bool h) { hold_ = h; }

    // UI thread (~1 kHz): precomputes all fixed-point coefficients for the active mode
    void SetControls(const Controls &c)
    {
        if (pending_)
            return;
        Params p{};
        const uint8_t m = c.shade < MODE_COUNT ? c.shade : 0;
        p.mode = m;
        const float time = sap_detail::Clamp01(c.time);
        const float fb = sap_detail::Clamp01(c.fb);
        const float amount = sap_detail::Clamp01(c.amount);
        const float x = sap_detail::Clamp01(c.x);
        p.width_q15 = static_cast<int32_t>(sap_detail::Clamp01(c.width) * 32767.0f + 0.5f);

        const float inv_fs = 1.0f / fs_;
        const float hz_to_ph = 4294967296.0f * inv_fs;

        if (m == LATEX)
        {
            // k0 = CENTER (time), k1 = SELF-PM (fb), k2 = X-FM (amount), k3 = DAMP (x)
            const float k0 = time, k1 = fb, k2 = amount, k3 = x;
            const float ms = 0.6f + k0 * (2.4f + 23.0f * k0 * k0);
            p.target_base_q8 = static_cast<int32_t>(ms * (fs_ * 0.001f) * 256.0f + 0.5f);
            p.k1_q15 = static_cast<int32_t>(k1 * 32767.0f + 0.5f);
            p.k1_sq_q15 = static_cast<int32_t>(k1 * k1 * 32767.0f + 0.5f);
            const float pm_s = k1 * (0.35f + 0.65f * k1);
            p.pm_s_q15 = static_cast<int32_t>(pm_s * 32767.0f + 0.5f);
            const float cross_amt = (k2 - 0.5f) * 2.0f;
            const float abs_x = std::fabs(cross_amt);
            const float x_s = abs_x * (0.40f + 0.60f * abs_x);
            p.x_s_q15 = static_cast<int32_t>(x_s * 32767.0f + 0.5f);
            p.x_sgn = cross_amt >= 0.0f ? 1 : -1;
            p.fb_q15 = static_cast<int32_t>(cross_amt * 1.06f * 32768.0f);
            const float u_damp = 1.0f - k3;
            p.c_lp_q15 = static_cast<int32_t>((0.050f + 0.450f * u_damp * u_damp) * 32768.0f);
            p.mod_c_q15 = static_cast<int32_t>((0.045f + 0.095f * u_damp) * 32768.0f);
            p.in_drv_q12 = static_cast<int32_t>((1.0f + k1 * 1.45f + abs_x * 0.85f) * 4096.0f);
            const float lfo_hz = 0.20f + k0 * 0.55f + k1 * k1 * 3.05f;
            p.dph = static_cast<uint32_t>(lfo_hz * hz_to_ph);
        }
        else if (m == WOUND)
        {
            // k0 = CENTER (x), k1 = GHOST (amount), k2 = RESO (fb), k3 = RATE (time)
            const float k0 = x, k1 = amount, k2 = fb, k3 = time;
            const float base_hz = 75.0f * std::exp2(k0 * 5.58f);
            // Log2 octave relative to 32 Hz in Q8 (range 0..9 octaves -> 0..2304)
            p.base_oct_q8 = static_cast<int32_t>(std::log2(base_hz / 32.0f) * 256.0f);
            p.morph_q15 = static_cast<int32_t>(k1 * 32767.0f + 0.5f);
            const float reso = (k2 - 0.5f) * 2.0f;
            const float abs_r = std::fabs(reso);
            p.fb_q15 = static_cast<int32_t>(reso * 0.97f * 32768.0f);
            const float q_inv = 0.56f - abs_r * 0.47f;
            p.q_inv_q15 = static_cast<int32_t>(q_inv * 32768.0f);
            p.bp_fb_w_q15 = reso > 0.0f ? static_cast<int32_t>(0.55f * abs_r * 32768.0f) : 0;
            const float bp_out_g = (0.34f + 0.66f * q_inv) * (1.0f + k0 * 2.15f) * (1.0f + 0.90f * abs_r);
            p.bp_out_q12 = static_cast<int32_t>(bp_out_g * 4096.0f);
            p.ap_out_q15 = static_cast<int32_t>(0.22f * (1.0f - 0.65f * abs_r) * 32768.0f);
            const float dry_comb = (reso < 0.0f ? -0.22f : 0.22f) * (1.0f - 0.55f * abs_r);
            p.dry_comb_q15 = static_cast<int32_t>(dry_comb * 32768.0f);
            const float rate_hz = 0.25f * std::exp2(k3 * 9.5f);
            p.dph = static_cast<uint32_t>(rate_hz * hz_to_ph);
        }
        else if (m == CONE)
        {
            // k0 = FREQ (time), k1 = INDEX (amount), k2 = BIAS (fb), k3 = WAVE (x)
            const float k0 = time, k1 = amount, k2 = fb, k3 = x;
            const float mod_hz = std::exp2(k0 * 9.6f);
            p.dph = static_cast<uint32_t>(mod_hz * hz_to_ph);
            p.idx_q15 = static_cast<int32_t>(k1 * 0.98f * 32768.0f);
            p.bias_q15 = static_cast<int32_t>((k2 - 0.5f) * 1.40f * 32768.0f);
            const bool is_sh = k3 > 0.58f;
            p.is_sh = is_sh ? 1 : 0;
            const float fbf = !is_sh ? (0.35f + k3 * 1.0f) : -(0.35f + (k3 - 0.58f) * 1.25f);
            p.fb_q15 = static_cast<int32_t>(fbf * 0.82f * 32768.0f);
            p.dry_comb_q15 = fbf < 0.0f ? -14746 : 14746; // +-0.45 * 32768
        }
        else if (m == SLICE)
        {
            // k0 = DRIFT (time), k1 = CHAOS (amount), k2 = STARVE (fb), k3 = SPUTTER (x)
            const float k0 = time, k1 = amount, k2 = fb, k3 = x;
            const float speed = 0.35f + k0 * k0 * 18.0f;
            p.dt4_q16 = static_cast<int32_t>(speed * (4.0f * inv_fs) * 65536.0f + 0.5f);
            if (p.dt4_q16 < 1)
                p.dt4_q16 = 1;
            const float depth_ms = 1.5f + k1 * 14.0f;
            p.depth_q8 = static_cast<int32_t>(depth_ms * (fs_ * 0.001f) * 256.0f + 0.5f);
            p.clk_base_q16 = static_cast<int32_t>((1.0f - k2 * 0.91f) * 65536.0f);
            p.c_lp_q15 = static_cast<int32_t>((0.14f + (1.0f - k2) * 0.35f) * 32768.0f);
            p.in_drv_q12 = static_cast<int32_t>((1.0f + k2 * 1.45f) * 4096.0f);
            p.fb_q15 = static_cast<int32_t>(k3 * 0.65f * 32768.0f);
            p.sput_amt_q15 = static_cast<int32_t>(k3 * k3 * 0.72f * 32768.0f);
        }
        else // BURL
        {
            // k0 = SPIN (time), k1 = VORTEX (fb), k2 = MORPH (amount), k3 = WHIP (x)
            const float k0 = time, k1 = fb, k2 = amount, k3 = x;
            const float s = (k0 - 0.5f) * 2.0f;
            const float a = std::fabs(s);
            float shift_hz = 0.0f;
            if (a >= 0.01f)
            {
                const float mag = std::exp2(a * 6.491853f) - 1.0f;
                shift_hz = s >= 0.0f ? mag : -mag;
            }
            p.base_shift_q8 = static_cast<int32_t>(shift_hz * 256.0f);
            p.hz_q8_to_dph = static_cast<int32_t>(hz_to_ph / 256.0f + 0.5f); // ~380 at 44.1kHz
            p.fb_q15 = static_cast<int32_t>((k1 - 0.5f) * 1.68f * 32768.0f);
            p.morph_q15 = static_cast<int32_t>(k2 * 32767.0f + 0.5f);
            p.fold_drv_q12 = static_cast<int32_t>((1.0f + k2 * 3.5f) * 4096.0f);
            const float whip = (k3 - 0.5f) * 2.0f;
            p.whip_q15 = static_cast<int32_t>(whip * 32767.0f);
            p.abs_whip_q15 = static_cast<int32_t>(std::fabs(whip) * 32767.0f);
        }

        staged_ = p;
        std::atomic_signal_fence(std::memory_order_release);
        pending_ = true;
    }

    void ApplyPending()
    {
        if (!pending_)
            return;
        std::atomic_signal_fence(std::memory_order_acquire);
        p_ = staged_;
        pending_ = false;
    }

    void Process(const int16_t *in_l, const int16_t *in_r, int16_t *out_l, int16_t *out_r, size_t n)
    {
        if (p_.mode != last_mode_)
        {
            ClearFilters();
            last_mode_ = p_.mode;
        }
        switch (p_.mode)
        {
        case LATEX:
            ProcLatex(in_l, in_r, out_l, out_r, n);
            break;
        case WOUND:
            ProcWound(in_l, in_r, out_l, out_r, n);
            break;
        case CONE:
            ProcCone(in_l, in_r, out_l, out_r, n);
            break;
        case SLICE:
            ProcSlice(in_l, in_r, out_l, out_r, n);
            break;
        default:
            ProcBurl(in_l, in_r, out_l, out_r, n);
            break;
        }

        // Output DC blocker + soft clip + stereo WIDTH (POT_1)
        int32_t dx0 = dc_x_[0], dy0 = dc_y_[0];
        int32_t dx1 = dc_x_[1], dy1 = dc_y_[1];
        const int32_t wq = p_.width_q15;
        for (size_t i = 0; i < n; ++i)
        {
            const int32_t il = static_cast<int32_t>(out_l[i]) * 256;
            const int32_t ir = static_cast<int32_t>(out_r[i]) * 256;
            const int32_t nl = il - dx0 + sap_detail::Mul15(32637, dy0); // 0.996 * 32768
            const int32_t nr = ir - dx1 + sap_detail::Mul15(32637, dy1);
            dx0 = il;
            dy0 = nl;
            dx1 = ir;
            dy1 = nr;
            const int32_t cl = sap_detail::TanhQ15(nl >> 8);
            const int32_t cr = sap_detail::TanhQ15(nr >> 8);
            const int32_t mid = (cl + cr) >> 1;
            const int32_t side = sap_detail::Mul15Fast((cl - cr) >> 1, wq);
            out_l[i] = sap_detail::Sat16(mid + side);
            out_r[i] = sap_detail::Sat16(mid - side);
        }
        dc_x_[0] = dx0;
        dc_y_[0] = dy0;
        dc_x_[1] = dx1;
        dc_y_[1] = dy1;
    }

private:
    struct Hilbert
    {
        int32_t ax1[4], ax2[4], ay1[4], ay2[4];
        int32_t bx1[4], bx2[4], by1[4], by2[4];
        int32_t delay_a;
    };

    struct Params
    {
        uint8_t mode = 0;
        uint8_t is_sh = 0;
        int8_t x_sgn = 1;
        int32_t width_q15 = 32767;
        // Shared / mode-specific precomputed fixed-point parameters
        uint32_t dph = 0;
        int32_t fb_q15 = 0;
        int32_t c_lp_q15 = 8192;
        int32_t mod_c_q15 = 2048;
        int32_t in_drv_q12 = 4096;
        // LATEX
        int32_t target_base_q8 = 4096;
        int32_t k1_q15 = 16384;
        int32_t k1_sq_q15 = 8192;
        int32_t pm_s_q15 = 11000;
        int32_t x_s_q15 = 0;
        // WOUND
        int32_t base_oct_q8 = 1024;
        int32_t morph_q15 = 16384;
        int32_t q_inv_q15 = 18350;
        int32_t bp_fb_w_q15 = 0;
        int32_t bp_out_q12 = 4096;
        int32_t ap_out_q15 = 7200;
        int32_t dry_comb_q15 = 7200;
        // CONE
        int32_t idx_q15 = 16000;
        int32_t bias_q15 = 0;
        // SLICE
        int32_t dt4_q16 = 30;
        int32_t depth_q8 = 96000;
        int32_t clk_base_q16 = 35000;
        int32_t sput_amt_q15 = 5900;
        // BURL
        int32_t base_shift_q8 = 0;
        int32_t hz_q8_to_dph = 380;
        int32_t fold_drv_q12 = 11264;
        int32_t whip_q15 = 0;
        int32_t abs_whip_q15 = 0;
    };

    // 256-entry Q15 sine table + 129-entry warm_sat table + 65-entry WOUND (a, f) log-freq table
    // Built once on Init() inside the object (lives in g_pool, ~1.3 KB)
    void BuildTables()
    {
        for (int i = 0; i < 257; ++i)
        {
            const float s = std::sin(sap_detail::kTwoPi * static_cast<float>(i) / 256.0f);
            sin_lut_[i] = sap_detail::Sat16(static_cast<int32_t>(s * 32767.0f + (s >= 0.0f ? 0.5f : -0.5f)));
        }
        for (int i = 0; i < 129; ++i)
        {
            // x in [-4.0, +4.0], step 1/16
            const float x = -4.0f + static_cast<float>(i) * 0.0625f;
            const float b = x + 0.22f;
            const float y = b / std::sqrt(1.0f + b * b) - 0.214862f;
            warm_lut_[i] = sap_detail::Sat16(static_cast<int32_t>(y * 32767.0f + (y >= 0.0f ? 0.5f : -0.5f)));
        }
        for (int i = 0; i < 65; ++i)
        {
            // 9 octaves from 32 Hz to 16384 Hz (step = 9/64 octaves)
            const float hz = sap_detail::ClampF(32.0f * std::exp2(static_cast<float>(i) * (9.0f / 64.0f)), 45.0f, 10500.0f);
            const float w = sap_detail::kPi * hz / fs_;
            const float s = std::sin(w);
            const float c = std::cos(w);
            const float a = (s - c) / (s + c);
            const float f = sap_detail::ClampF(2.0f * s, 0.006f, 1.32f);
            wound_a_lut_[i] = static_cast<int16_t>(sap_detail::ClampI(static_cast<int32_t>(a * 32767.0f), -32767, 32767));
            wound_f_lut_[i] = static_cast<uint16_t>(sap_detail::ClampI(static_cast<int32_t>(f * 32768.0f), 1, 65535));
        }
    }

    inline int32_t SinQ15(uint32_t ph) const
    {
        const uint32_t idx = ph >> 24;
        const int32_t frac = static_cast<int32_t>((ph >> 16) & 255u);
        const int32_t y0 = sin_lut_[idx];
        const int32_t y1 = sin_lut_[idx + 1u];
        return y0 + (((y1 - y0) * frac) >> 8);
    }

    inline int32_t CosQ15(uint32_t ph) const { return SinQ15(ph + 0x40000000u); }

    inline int32_t WarmSatQ15(int32_t x) const
    {
        if (x <= -131072)
            return warm_lut_[0];
        if (x >= 131072)
            return warm_lut_[128];
        const int32_t shifted = x + 131072; // [0, 262144)
        const uint32_t idx = static_cast<uint32_t>(shifted >> 11);
        const int32_t frac = shifted & 2047;
        const int32_t y0 = warm_lut_[idx];
        const int32_t y1 = warm_lut_[idx + 1u];
        return y0 + (((y1 - y0) * frac) >> 11);
    }

    inline void LookupWoundApSvf(int32_t oct_q8, int32_t &a_q15, int32_t &f_q15) const
    {
        // Map oct_q8 in [0, 9*256=2304] -> table index in [0, 64]
        const int32_t clamped = sap_detail::ClampI(oct_q8, 0, 2304);
        // pos_q8 = clamped * 64 / 9 -> use integer mul: (clamped * 7282) >> 10  (64/9 * 1024 = 7281.78)
        const int32_t pos_q8 = (clamped * 7282) >> 10;
        const int32_t idx = sap_detail::ClampI(pos_q8 >> 8, 0, 63);
        const int32_t frac = pos_q8 & 255;
        const int32_t a0 = wound_a_lut_[idx], a1 = wound_a_lut_[idx + 1];
        const int32_t f0 = wound_f_lut_[idx], f1 = wound_f_lut_[idx + 1];
        a_q15 = a0 + (((a1 - a0) * frac) >> 8);
        f_q15 = f0 + (((f1 - f0) * frac) >> 8);
    }

    static inline void HilbertStep(Hilbert &h, int32_t x_q23, int32_t &out_i_q23, int32_t &out_q_q23)
    {
        int32_t a = x_q23;
        int32_t b = x_q23;
        for (int s = 0; s < 4; ++s)
        {
            const int32_t c = sap_detail::kHilbA[s];
            const int32_t y = sap_detail::Mul15(c, h.ay2[s] - a) + h.ax2[s];
            h.ax2[s] = h.ax1[s];
            h.ax1[s] = a;
            h.ay2[s] = h.ay1[s];
            h.ay1[s] = y;
            a = y;
        }
        out_i_q23 = h.delay_a;
        h.delay_a = a;
        for (int s = 0; s < 4; ++s)
        {
            const int32_t c = sap_detail::kHilbB[s];
            const int32_t y = sap_detail::Mul15(c, h.by2[s] - b) + h.bx2[s];
            h.bx2[s] = h.bx1[s];
            h.bx1[s] = b;
            h.by2[s] = h.by1[s];
            h.by1[s] = y;
            b = y;
        }
        out_q_q23 = b;
    }

    inline void StepLorenz(int32_t dt_q16)
    {
        const int32_t dx = 10 * (ly_q16_ - lx_q16_);
        const int32_t dy = static_cast<int32_t>((static_cast<int64_t>(lx_q16_) * (28 * 65536 - lz_q16_)) >> 16) - ly_q16_;
        const int32_t dz = static_cast<int32_t>((static_cast<int64_t>(lx_q16_) * ly_q16_) >> 16) -
                           static_cast<int32_t>((static_cast<int64_t>(lz_q16_) * 174763) >> 16);
        lx_q16_ += static_cast<int32_t>((static_cast<int64_t>(dx) * dt_q16) >> 16);
        ly_q16_ += static_cast<int32_t>((static_cast<int64_t>(dy) * dt_q16) >> 16);
        lz_q16_ += static_cast<int32_t>((static_cast<int64_t>(dz) * dt_q16) >> 16);
        if (lx_q16_ > 45 * 65536 || lx_q16_ < -45 * 65536 || lz_q16_ > 65 * 65536 || lz_q16_ < 0)
        {
            lx_q16_ = 6554;
            ly_q16_ = 0;
            lz_q16_ = 20 * 65536;
        }
    }

    void ClearFilters()
    {
        std::memset(z_l_, 0, sizeof(z_l_));
        std::memset(z_r_, 0, sizeof(z_r_));
        std::memset(&hl_, 0, sizeof(hl_));
        std::memset(&hr_, 0, sizeof(hr_));
        y_l_ = y_r_ = 0;
        lp1_l_ = lp1_r_ = lp2_l_ = lp2_r_ = 0;
        mod1_ = mod2_ = xf_l_ = xf_r_ = ref_lp1_ = ref_lp2_ = 0;
        dc_x_[0] = dc_x_[1] = dc_y_[0] = dc_y_[1] = 0;
        clk_l_ = clk_r_ = 0;
        hold_l_ = hold_r_ = 0;
        ph_ = 0u;
        burl_ph_l_ = burl_ph_r_ = 0u;
        cur_base_q8_ = 0;
    }

    // ---- 0 LATEX: Warm Elastic Self-PM / Cross-FM Through-Zero Tape Flanger ----
    __attribute__((noinline)) void ProcLatex(const int16_t *in_l, const int16_t *in_r,
                                             int16_t *wet_l, int16_t *wet_r, size_t n)
    {
        int32_t cur_base = cur_base_q8_ < 256 ? p_.target_base_q8 : cur_base_q8_;
        const int32_t tgt_base = p_.target_base_q8;
        const int32_t k1 = p_.k1_q15;
        const int32_t k1_sq = p_.k1_sq_q15;
        const int32_t pm_s = p_.pm_s_q15;
        const int32_t x_s = p_.x_s_q15;
        const int32_t x_sgn = p_.x_sgn;
        const int32_t fb = p_.fb_q15;
        const int32_t c_lp = p_.c_lp_q15;
        const int32_t mod_c = p_.mod_c_q15;
        const int32_t in_drv = p_.in_drv_q12;
        const uint32_t dph = hold_ ? 0u : p_.dph;
        const bool held = hold_;

        uint32_t ph = ph_;
        uint32_t w = w_;
        int32_t env = env_q15_;
        int32_t norm_q12 = 4096;
        int32_t y_l = y_l_, y_r = y_r_;
        int32_t lp1_l = lp1_l_, lp1_r = lp1_r_;
        int32_t lp2_l = lp2_l_, lp2_r = lp2_r_;
        int32_t mod1 = mod1_, mod2 = mod2_;
        int32_t xf_l = xf_l_, xf_r = xf_r_;
        int32_t ref_lp1 = ref_lp1_, ref_lp2 = ref_lp2_;

        for (size_t i = 0; i < n; ++i)
        {
            const int32_t xl = in_l[i];
            const int32_t xr = in_r[i];
            const int32_t xm = (xl + xr) >> 1;
            const int32_t ax = ((xl < 0 ? -xl : xl) + (xr < 0 ? -xr : xr) +
                                (y_l < 0 ? -y_l : y_l) + (y_r < 0 ? -y_r : y_r)) >>
                               2;
            ph += dph;
            const int32_t ps = SinQ15(ph);

            cur_base += (tgt_base - cur_base) >> 8;
            if (!held)
            {
                const int32_t ec = (ax > env) ? 492 : 16; // 0.015 / 0.0005 in Q15
                env += sap_detail::Mul15Fast(ax - env, ec);
            }
            if ((i & 15u) == 0u)
            {
                // Smooth AGC matching 1/sqrt(0.030 + 2.2 * env^2)
                norm_q12 = 163840 / (32 + ((env * 140) >> 15));
            }

            // Modulator 2-pole LP in Q23
            const int32_t xm_n = sap_detail::ClampI((xm * norm_q12) >> 12, -65535, 65535) * 256;
            const int32_t yl_n = sap_detail::ClampI((y_l * norm_q12) >> 12, -65535, 65535) * 256;
            const int32_t yr_n = sap_detail::ClampI((y_r * norm_q12) >> 12, -65535, 65535) * 256;
            mod1 += sap_detail::Mul15(mod_c, xm_n - mod1);
            mod2 += sap_detail::Mul15(mod_c, mod1 - mod2);
            xf_l += sap_detail::Mul15(mod_c, yl_n - xf_l);
            xf_r += sap_detail::Mul15(mod_c, yr_n - xf_r);

            // Delay offsets in Q8 samples
            const int32_t slow_g = 23593 + ((k1 * 9175) >> 15); // 0.72 + 0.28 * k1
            const int32_t slow = sap_detail::Mul15(sap_detail::Mul15Fast(ps, slow_g), cur_base);
            const int32_t stretch_span = (95 << 8) + sap_detail::Mul15(cur_base, 26214);
            const int32_t stretch = sap_detail::Mul15(sap_detail::Mul15Fast(k1_sq, env), stretch_span);
            const int32_t pm_depth = sap_detail::Mul15(pm_s, (260 << 8) + cur_base + sap_detail::Mul15(cur_base, 14746));
            const int32_t xfm_depth = sap_detail::Mul15(x_s, (300 << 8) + cur_base + sap_detail::Mul15(cur_base, 11469));

            const int32_t pm_term = sap_detail::Mul15(pm_depth, mod2 >> 8);
            const int32_t xfl_term = sap_detail::Mul15(xfm_depth, xf_r >> 8) * x_sgn;
            const int32_t xfr_term = sap_detail::Mul15(xfm_depth, xf_l >> 8) * x_sgn;

            const int32_t off_l = slow + stretch + pm_term + xfl_term;
            const int32_t off_r = -slow + stretch + pm_term - xfr_term;

            const int32_t lo_lim = cur_base - 640; // cur_base - 2.5 samples
            const int32_t hi_lim = static_cast<int32_t>((kBufLen - 8u) << 8) - cur_base;
            const int32_t d_l = cur_base + sap_detail::SoftOffQ8(off_l, lo_lim, hi_lim);
            const int32_t d_r = cur_base + sap_detail::SoftOffQ8(off_r, lo_lim, hi_lim);

            ref_buf_[w & kRefMask] = static_cast<int16_t>(xm);
            buf_l_[w] = static_cast<int16_t>(WarmSatQ15(((xl * in_drv) >> 12) + sap_detail::Mul15(fb, y_l)));
            buf_r_[w] = static_cast<int16_t>(WarmSatQ15(((xr * in_drv) >> 12) + sap_detail::Mul15(fb, y_r)));

            const int32_t tap_l = sap_detail::ReadCubic(buf_l_, kBufMask, w, d_l) * 256;
            const int32_t tap_r = sap_detail::ReadCubic(buf_r_, kBufMask, w, d_r) * 256;
            const int32_t ref_d = sap_detail::ClampI(cur_base, 256, static_cast<int32_t>((kRefLen - 4u) << 8));
            const int32_t ref_raw = sap_detail::ReadLinRaw(ref_buf_, kRefMask, w & kRefMask, ref_d) * 256;

            lp1_l += sap_detail::Mul15(c_lp, tap_l - lp1_l);
            lp2_l += sap_detail::Mul15(c_lp, lp1_l - lp2_l);
            lp1_r += sap_detail::Mul15(c_lp, tap_r - lp1_r);
            lp2_r += sap_detail::Mul15(c_lp, lp1_r - lp2_r);
            ref_lp1 += sap_detail::Mul15(c_lp, ref_raw - ref_lp1);
            ref_lp2 += sap_detail::Mul15(c_lp, ref_lp1 - ref_lp2);

            y_l = lp2_l >> 8;
            y_r = lp2_r >> 8;
            const int32_t ref_y = ref_lp2 >> 8;
            const int32_t out_l = ((ref_y * 29491) >> 15) - ((y_l * 31621) >> 15);
            const int32_t out_r = ((ref_y * 29491) >> 15) - ((y_r * 31621) >> 15);
            wet_l[i] = sap_detail::Sat16((WarmSatQ15(out_l) * 35062) >> 15); // * 1.07
            wet_r[i] = sap_detail::Sat16((WarmSatQ15(out_r) * 35062) >> 15);
            w = (w + 1u) & kBufMask;
        }

        ph_ = ph;
        w_ = w;
        cur_base_q8_ = cur_base;
        env_q15_ = env;
        y_l_ = y_l;
        y_r_ = y_r;
        lp1_l_ = lp1_l;
        lp1_r_ = lp1_r;
        lp2_l_ = lp2_l;
        lp2_r_ = lp2_r;
        mod1_ = mod1;
        mod2_ = mod2;
        xf_l_ = xf_l;
        xf_r_ = xf_r;
        ref_lp1_ = ref_lp1;
        ref_lp2_ = ref_lp2;
    }

    // ---- 1 WOUND: Ghost-Multiply Resonant Formant Phaser ----
    __attribute__((noinline)) void ProcWound(const int16_t *in_l, const int16_t *in_r,
                                             int16_t *wet_l, int16_t *wet_r, size_t n)
    {
        const int32_t base_oct = p_.base_oct_q8;
        const int32_t morph = p_.morph_q15;
        const bool do_add = morph < 32700;
        const bool do_mul = morph > 65;
        const int32_t fb = p_.fb_q15;
        const int32_t q_inv = p_.q_inv_q15;
        const int32_t bp_fb_w = p_.bp_fb_w_q15;
        const int32_t bp_out_q12 = p_.bp_out_q12;
        const int32_t ap_out = p_.ap_out_q15;
        const int32_t dry_comb = p_.dry_comb_q15;
        const uint32_t dph = hold_ ? 0u : p_.dph;
        const bool held = hold_;

        uint32_t ph = ph_;
        int32_t fb_l = y_l_, fb_r = y_r_;
        int32_t env = env_q15_;
        int32_t a_l = 0, a_r = 0, f_l = 3277, f_r = 3277;
        int32_t norm_q12 = 13107; // 3.2 * 4096
        int32_t sv_lp_l = z_l_[8], sv_bp_l = z_l_[9];
        int32_t sv_lp_r = z_r_[8], sv_bp_r = z_r_[9];

        for (size_t i = 0; i < n; ++i)
        {
            const int32_t xl = in_l[i];
            const int32_t xr = in_r[i];
            const int32_t ax = ((xl < 0 ? -xl : xl) + (xr < 0 ? -xr : xr)) >> 1;
            ph += dph;
            if (!held)
            {
                const int32_t ec = (ax > env) ? 393 : 20; // 0.012 / 0.0006 in Q15
                env += sap_detail::Mul15Fast(ax - env, ec);
            }
            if ((i & 15u) == 0u)
            {
                const int32_t ps = SinQ15(ph);
                const int32_t pc = CosQ15(ph);
                // 0.60 octaves = 154 in Q8; log2(1.16) = 0.214 octaves = 55 in Q8
                LookupWoundApSvf(base_oct + ((ps * 154) >> 15), a_l, f_l);
                LookupWoundApSvf(base_oct + 55 + ((pc * 154) >> 15), a_r, f_r);
                // 3.6 / (0.12 + 1.5 * env) in Q12
                norm_q12 = (36864 * 16) / (12 + ((env * 150) >> 15));
                if (norm_q12 > 122880)
                    norm_q12 = 122880;
            }

            int32_t u_l = WarmSatQ15(xl + sap_detail::Mul15(fb, fb_l)) * 256;
            int32_t u_r = WarmSatQ15(xr + sap_detail::Mul15(fb, fb_r)) * 256;
            for (int s = 0; s < 8; ++s)
            {
                const int32_t yl = sap_detail::Mul15(a_l, u_l) + z_l_[s];
                z_l_[s] = u_l - sap_detail::Mul15(a_l, yl);
                u_l = yl;

                const int32_t yr = sap_detail::Mul15(a_r, u_r) + z_r_[s];
                z_r_[s] = u_r - sap_detail::Mul15(a_r, yr);
                u_r = yr;
            }

            // 2-pole Chamberlin SVF in Q23
            sv_bp_l += sap_detail::Mul15(f_l, u_l - sv_lp_l - sap_detail::Mul15(q_inv, sv_bp_l));
            sv_lp_l += sap_detail::Mul15(f_l, sv_bp_l);
            sv_bp_r += sap_detail::Mul15(f_r, u_r - sv_lp_r - sap_detail::Mul15(q_inv, sv_bp_r));
            sv_lp_r += sap_detail::Mul15(f_r, sv_bp_r);
            // Clamp SVF states to prevent blowup at extreme Q + fast sweep
            sv_bp_l = sap_detail::ClampI(sv_bp_l, -(4 << 23), 4 << 23);
            sv_lp_l = sap_detail::ClampI(sv_lp_l, -(4 << 23), 4 << 23);
            sv_bp_r = sap_detail::ClampI(sv_bp_r, -(4 << 23), 4 << 23);
            sv_lp_r = sap_detail::ClampI(sv_lp_r, -(4 << 23), 4 << 23);

            const int32_t ul15 = u_l >> 8;
            const int32_t ur15 = u_r >> 8;
            const int32_t bpl15 = sv_bp_l >> 8;
            const int32_t bpr15 = sv_bp_r >> 8;
            const int32_t bp_u_l = sap_detail::Mul15(bpl15, q_inv);
            const int32_t bp_u_r = sap_detail::Mul15(bpr15, q_inv);

            fb_l = ul15 + sap_detail::Mul15(bp_u_l - ul15, bp_fb_w);
            fb_r = ur15 + sap_detail::Mul15(bp_u_r - ur15, bp_fb_w);

            const int32_t form_l = sap_detail::Mul15(ul15, ap_out) + static_cast<int32_t>((static_cast<int64_t>(bpl15) * bp_out_q12) >> 12);
            const int32_t form_r = sap_detail::Mul15(ur15, ap_out) + static_cast<int32_t>((static_cast<int64_t>(bpr15) * bp_out_q12) >> 12);

            const int32_t add_l = do_add ? WarmSatQ15(sap_detail::Mul15(xl, dry_comb) + sap_detail::Mul15(form_l, 29491)) : 0;
            const int32_t add_r = do_add ? WarmSatQ15(sap_detail::Mul15(xr, dry_comb) + sap_detail::Mul15(form_r, 29491)) : 0;
            int32_t mul_l = 0, mul_r = 0;
            if (do_mul)
            {
                const int32_t pl = sap_detail::Mul15(xl, form_l);
                const int32_t pr = sap_detail::Mul15(xr, form_r);
                mul_l = WarmSatQ15(static_cast<int32_t>((static_cast<int64_t>(pl) * norm_q12) >> 12));
                mul_r = WarmSatQ15(static_cast<int32_t>((static_cast<int64_t>(pr) * norm_q12) >> 12));
            }
            const int32_t out_l = add_l + sap_detail::Mul15Fast(mul_l - add_l, morph);
            const int32_t out_r = add_r + sap_detail::Mul15Fast(mul_r - add_r, morph);
            wet_l[i] = sap_detail::Sat16((out_l * 35062) >> 15);
            wet_r[i] = sap_detail::Sat16((out_r * 35062) >> 15);
        }

        ph_ = ph;
        y_l_ = fb_l;
        y_r_ = fb_r;
        env_q15_ = env;
        z_l_[8] = sv_lp_l;
        z_l_[9] = sv_bp_l;
        z_r_[8] = sv_lp_r;
        z_r_[9] = sv_bp_r;
    }

    // ---- 2 CONE: Kleimola Audio-Rate All-Pass FM (12-stage quadrature sine / stepped S&H) ----
    __attribute__((noinline)) void ProcCone(const int16_t *in_l, const int16_t *in_r,
                                            int16_t *wet_l, int16_t *wet_r, size_t n)
    {
        const uint32_t dph = hold_ ? 0u : p_.dph;
        const int32_t idx = p_.idx_q15;
        const int32_t bias = p_.bias_q15;
        const bool is_sh = p_.is_sh != 0;
        const int32_t fb = p_.fb_q15;
        const int32_t dry_sign = p_.dry_comb_q15;

        uint32_t ph = ph_;
        int32_t sh_l = sh_l_, sh_r = sh_r_;
        int32_t fb_l = y_l_, fb_r = y_r_;
        uint32_t rng = rng_;

        for (size_t i = 0; i < n; ++i)
        {
            const int32_t xl = in_l[i];
            const int32_t xr = in_r[i];
            const uint32_t prev_ph = ph;
            ph += dph;
            if (ph < prev_ph)
            {
                sh_l = sap_detail::RandQ15(rng);
                sh_r = sap_detail::RandQ15(rng);
            }
            const int32_t ps = SinQ15(ph);
            const int32_t pc = CosQ15(ph);
            const int32_t ml = is_sh ? (sap_detail::Mul15Fast(ps, 6554) + sap_detail::Mul15Fast(sh_l, 26214)) : ps;
            const int32_t mr = is_sh ? (sap_detail::Mul15Fast(pc, 6554) + sap_detail::Mul15Fast(sh_r, 26214)) : pc;

            // Perceptual cubic warp: s = clamp(0.5 + 0.5*(bias + idx*m), 0, 1); a = -0.982 + 1.61*s^3
            int32_t sl = 16384 + ((bias + sap_detail::Mul15Fast(idx, ml)) >> 1);
            int32_t sr = 16384 + ((bias + sap_detail::Mul15Fast(idx, mr)) >> 1);
            sl = sap_detail::ClampI(sl, 0, 32767);
            sr = sap_detail::ClampI(sr, 0, 32767);
            const int32_t sl3 = sap_detail::Mul15Fast(sap_detail::Mul15Fast(sl, sl), sl);
            const int32_t sr3 = sap_detail::Mul15Fast(sap_detail::Mul15Fast(sr, sr), sr);
            const int32_t al = -32178 + sap_detail::Mul15(52756, sl3);
            const int32_t ar = -32178 + sap_detail::Mul15(52756, sr3);

            int32_t u_l = sap_detail::TanhQ15(xl + sap_detail::Mul15(fb, fb_l)) * 256;
            int32_t u_r = sap_detail::TanhQ15(xr + sap_detail::Mul15(fb, fb_r)) * 256;
            constexpr int32_t kApLim = 3 << 23;
            for (int s = 0; s < kApStages; ++s)
            {
                const int32_t yl = sap_detail::Mul15(al, u_l) + z_l_[s];
                z_l_[s] = sap_detail::ClampI(u_l - sap_detail::Mul15(al, yl), -kApLim, kApLim);
                u_l = yl;

                const int32_t yr = sap_detail::Mul15(ar, u_r) + z_r_[s];
                z_r_[s] = sap_detail::ClampI(u_r - sap_detail::Mul15(ar, yr), -kApLim, kApLim);
                u_r = yr;
            }
            fb_l = u_l >> 8;
            fb_r = u_r >> 8;
            const int32_t ol = sap_detail::Mul15(fb_l, 28836) + sap_detail::Mul15Fast(xl, dry_sign);
            const int32_t orr = sap_detail::Mul15(fb_r, 28836) + sap_detail::Mul15Fast(xr, dry_sign);
            wet_l[i] = sap_detail::Sat16(sap_detail::Mul15(ol, 26870)); // * 0.82
            wet_r[i] = sap_detail::Sat16(sap_detail::Mul15(orr, 26870));
        }

        ph_ = ph;
        sh_l_ = sh_l;
        sh_r_ = sh_r;
        y_l_ = fb_l;
        y_r_ = fb_r;
        rng_ = rng;
    }

    // ---- 3 SLICE: Starved-BBD Lorenz Chaos Swarm ----
    __attribute__((noinline)) void ProcSlice(const int16_t *in_l, const int16_t *in_r,
                                             int16_t *wet_l, int16_t *wet_r, size_t n)
    {
        const int32_t dt4 = p_.dt4_q16;
        const int32_t depth_q8 = p_.depth_q8;
        const int32_t clk_base = p_.clk_base_q16;
        const int32_t lpf_g = p_.c_lp_q15;
        const int32_t in_drv = p_.in_drv_q12;
        const int32_t fb_g = p_.fb_q15;
        const int32_t sput_amt = p_.sput_amt_q15;
        const bool held = hold_;

        int32_t clk_l = clk_l_, clk_r = clk_r_;
        int32_t hold_l = hold_l_, hold_r = hold_r_;
        int32_t lp_l = lp1_l_, lp_r = lp1_r_;
        int32_t fb_l = y_l_, fb_r = y_r_;
        uint32_t w = w_;

        int32_t d1l = 90317, d2l = 180634, d1r = 107251, d2r = 208858; // 352.8, 705.6, 418.95, 815.85 in Q8
        int32_t c_inc_l = clk_base, c_inc_r = clk_base;
        int32_t sput = 32768;

        for (size_t i = 0; i < n; ++i)
        {
            if ((i & 3u) == 0u)
            {
                if (!held)
                    StepLorenz(dt4);
                // nx = clamp(lx * 0.05, -1, 1) in Q15; lx_q16 * 0.05 / 2 = lx_q16 / 40
                const int32_t nx = sap_detail::ClampI((lx_q16_ * 819) >> 15, -32767, 32767);
                const int32_t ny = sap_detail::ClampI((ly_q16_ * 655) >> 15, -32767, 32767);
                const int32_t nz = sap_detail::ClampI(((lz_q16_ - 25 * 65536) * 819) >> 15, -32767, 32767);

                c_inc_l = sap_detail::ClampI(clk_base - sap_detail::Mul15(clk_base, sap_detail::Mul15Fast(nx, 11469)), 3277, 65536);
                c_inc_r = sap_detail::ClampI(clk_base - sap_detail::Mul15(clk_base, sap_detail::Mul15Fast(ny, 11469)), 3277, 65536);

                d1l = 90317 + sap_detail::Mul15(depth_q8, 16384 + (nx >> 1));
                d2l = 180634 + sap_detail::Mul15(depth_q8, 16384 + (nz >> 1));
                d1r = 107251 + sap_detail::Mul15(depth_q8, 16384 + (ny >> 1));
                d2r = 208858 + sap_detail::Mul15(depth_q8, 16384 - (nz >> 1));
                sput = 32768 - (nz > 0 ? sap_detail::Mul15Fast(sput_amt, nz) : 0);
            }

            const int32_t xl = in_l[i];
            const int32_t xr = in_r[i];
            const int32_t il = sap_detail::TanhQ15(((xl + sap_detail::Mul15(fb_l, fb_g)) * in_drv) >> 12);
            const int32_t ir = sap_detail::TanhQ15(((xr + sap_detail::Mul15(fb_r, fb_g)) * in_drv) >> 12);

            clk_l += c_inc_l;
            if (clk_l >= 65536)
            {
                clk_l -= 65536;
                hold_l = il;
            }
            clk_r += c_inc_r;
            if (clk_r >= 65536)
            {
                clk_r -= 65536;
                hold_r = ir;
            }

            buf_l_[w] = static_cast<int16_t>(hold_l);
            buf_r_[w] = static_cast<int16_t>(hold_r);

            const int32_t tap_l = (sap_detail::Mul15Fast(19661, sap_detail::ReadLinRaw(buf_l_, kBufMask, w, d1l)) +
                                   sap_detail::Mul15Fast(14746, sap_detail::ReadLinRaw(buf_l_, kBufMask, w, d2l))) *
                                  256;
            const int32_t tap_r = (sap_detail::Mul15Fast(19661, sap_detail::ReadLinRaw(buf_r_, kBufMask, w, d1r)) +
                                   sap_detail::Mul15Fast(14746, sap_detail::ReadLinRaw(buf_r_, kBufMask, w, d2r))) *
                                  256;

            lp_l += sap_detail::Mul15(lpf_g, tap_l - lp_l);
            lp_r += sap_detail::Mul15(lpf_g, tap_r - lp_r);

            const int32_t yl15 = sap_detail::Mul15(lp_l >> 8, sput);
            const int32_t yr15 = sap_detail::Mul15(lp_r >> 8, sput);
            fb_l = yr15;
            fb_r = yl15;

            wet_l[i] = sap_detail::Sat16((yl15 * 36700) >> 15); // * 1.12
            wet_r[i] = sap_detail::Sat16((yr15 * 36700) >> 15);
            w = (w + 1u) & kBufMask;
        }

        clk_l_ = clk_l;
        clk_r_ = clk_r;
        hold_l_ = hold_l;
        hold_r_ = hold_r;
        lp1_l_ = lp_l;
        lp1_r_ = lp_r;
        y_l_ = fb_l;
        y_r_ = fb_r;
        w_ = w;
    }

    // ---- 4 BURL: Whirlpool Feber Mashup (Hilbert SSB + wavefold <-> L*R x-ring) ----
    __attribute__((noinline)) void ProcBurl(const int16_t *in_l, const int16_t *in_r,
                                            int16_t *wet_l, int16_t *wet_r, size_t n)
    {
        const int32_t base_shift_q8 = p_.base_shift_q8;
        const int32_t hz_q8_to_dph = p_.hz_q8_to_dph;
        const int32_t fb_amt = p_.fb_q15;
        const int32_t morph = p_.morph_q15;
        const bool hi_morph = morph >= 16384;
        const int32_t morph_u = hi_morph ? ((morph - 16384) << 1) : (morph << 1);
        const bool need_fold = hi_morph || morph_u > 65;
        const int32_t whip = p_.whip_q15;
        const int32_t abs_whip = p_.abs_whip_q15;
        const int32_t fold_drv = p_.fold_drv_q12;
        const bool held = hold_;

        int32_t lp_l = lp1_l_, lp_r = lp1_r_;
        int32_t env = env_q15_, env_slow = env_slow_q15_;
        uint32_t ph_l = burl_ph_l_, ph_r = burl_ph_r_;
        int32_t dph_l = 0, dph_r = 0;
        int32_t norm_q12 = 8192;
        int32_t fold_eff = fold_drv;
        uint32_t w = w_;

        for (size_t i = 0; i < n; ++i)
        {
            const int32_t xl = in_l[i];
            const int32_t xr = in_r[i];
            const int32_t ax = ((xl < 0 ? -xl : xl) + (xr < 0 ? -xr : xr)) >> 1;
            if (!held)
            {
                const int32_t ec = (ax > env) ? 819 : 15; // 0.025 / 0.00045
                env += sap_detail::Mul15Fast(ax - env, ec);
                const int32_t sc = (env > env_slow) ? 8 : 6; // 0.00024 / 0.00018
                env_slow += sap_detail::Mul15Fast(env - env_slow, sc);
            }

            if ((i & 15u) == 0u)
            {
                // env_n in Q12 [0, 1.5*4096=6144], snap in Q12 [-0.8*4096, 1.5*4096]
                const int32_t env_n = sap_detail::ClampI((env * 13926) >> 15, 0, 6144);
                const int32_t snap = sap_detail::ClampI(((env - env_slow) * 30720) >> 15, -3277, 6144);
                // whip_hz in Q8: whip * (165 * env_n + 420 * snap)
                const int32_t whip_mag_q8 = ((165 * env_n) >> 4) + ((420 * snap) >> 4);
                const int32_t whip_hz_q8 = sap_detail::Mul15(whip, whip_mag_q8);
                const int32_t dyn_shift_q8 = sap_detail::ClampI(base_shift_q8 + whip_hz_q8, -600 * 256, 600 * 256);
                dph_l = dyn_shift_q8 * hz_q8_to_dph;
                // r_mul = -(1.07 + 0.30 * abs_whip * env_n) in Q12
                const int32_t r_mul_q12 = 4383 + sap_detail::Mul15(abs_whip, (env_n * 1229) >> 12);
                dph_r = -static_cast<int32_t>((static_cast<int64_t>(dph_l) * r_mul_q12) >> 12);
                // norm = 2.0 / (0.20 + 1.4 * env) in Q12
                norm_q12 = (20480 * 16) / (20 + ((env * 140) >> 15));
                fold_eff = fold_drv + (snap > 0 ? sap_detail::Mul15(abs_whip, (snap * 6554) >> 12) : 0);
            }

            if (!held)
            {
                ph_l += static_cast<uint32_t>(dph_l);
                ph_r += static_cast<uint32_t>(dph_r);
            }
            const int32_t cl = CosQ15(ph_l), sl = SinQ15(ph_l);
            const int32_t cr = CosQ15(ph_r), sr = SinQ15(ph_r);

            int32_t il_q23, ql_q23, ir_q23, qr_q23;
            HilbertStep(hl_, xl * 256 + sap_detail::Mul15(fb_amt, lp_l), il_q23, ql_q23);
            HilbertStep(hr_, xr * 256 + sap_detail::Mul15(fb_amt, lp_r), ir_q23, qr_q23);

            const int32_t ssb_l = sap_detail::Mul15(il_q23 >> 8, cl) + sap_detail::Mul15(ql_q23 >> 8, sl);
            const int32_t ssb_r = sap_detail::Mul15(ir_q23 >> 8, cr) + sap_detail::Mul15(qr_q23 >> 8, sr);

            int32_t proc_l, proc_r;
            if (!need_fold)
            {
                proc_l = ssb_l;
                proc_r = ssb_r;
            }
            else
            {
                const int32_t fold_l = sap_detail::FoldTriQ15(static_cast<int32_t>((static_cast<int64_t>(ssb_l) * fold_eff) >> 12));
                const int32_t fold_r = sap_detail::FoldTriQ15(static_cast<int32_t>((static_cast<int64_t>(ssb_r) * fold_eff) >> 12));
                if (!hi_morph)
                {
                    proc_l = ssb_l + sap_detail::Mul15(fold_l - ssb_l, morph_u);
                    proc_r = ssb_r + sap_detail::Mul15(fold_r - ssb_r, morph_u);
                }
                else
                {
                    const int32_t p_lr = sap_detail::Mul15(ssb_l, ssb_r);
                    const int32_t p_rl = sap_detail::Mul15(ssb_r, xr - ssb_l);
                    const int32_t xrm_l = sap_detail::TanhQ15(static_cast<int32_t>((static_cast<int64_t>(p_lr) * norm_q12) >> 12) +
                                                              sap_detail::Mul15(ssb_l, 14746));
                    const int32_t xrm_r = sap_detail::TanhQ15(static_cast<int32_t>((static_cast<int64_t>(p_rl) * norm_q12) >> 12) +
                                                              sap_detail::Mul15(ssb_r, 14746));
                    proc_l = fold_l + sap_detail::Mul15(xrm_l - fold_l, morph_u);
                    proc_r = fold_r + sap_detail::Mul15(xrm_r - fold_r, morph_u);
                }
            }

            buf_l_[w] = sap_detail::Sat16(proc_l);
            buf_r_[w] = sap_detail::Sat16(proc_r);
            const int32_t dl = static_cast<int32_t>(buf_l_[(w - 320u) & kBufMask]) * 256;
            const int32_t dr = static_cast<int32_t>(buf_r_[(w - 415u) & kBufMask]) * 256;
            lp_l += sap_detail::Mul15(11469, dl - lp_l); // 0.35 * 32768
            lp_r += sap_detail::Mul15(11469, dr - lp_r);

            wet_l[i] = sap_detail::Sat16(sap_detail::Mul15(proc_l, 28836)); // * 0.88
            wet_r[i] = sap_detail::Sat16(sap_detail::Mul15(proc_r, 28836));
            w = (w + 1u) & kBufMask;
        }

        burl_ph_l_ = ph_l;
        burl_ph_r_ = ph_r;
        lp1_l_ = lp_l;
        lp1_r_ = lp_r;
        env_q15_ = env;
        env_slow_q15_ = env_slow;
        w_ = w;
    }

    float fs_ = 44100.0f;
    Params p_{};
    Params staged_{};
    volatile bool pending_ = false;
    bool hold_ = false;
    uint8_t last_mode_ = 0xFFu;

    uint32_t w_ = 0u;
    uint32_t rng_ = 0x53415021u;
    uint32_t ph_ = 0u;
    uint32_t burl_ph_l_ = 0u, burl_ph_r_ = 0u;
    int32_t cur_base_q8_ = 0;
    int32_t env_q15_ = 0, env_slow_q15_ = 0;
    int32_t y_l_ = 0, y_r_ = 0;
    int32_t lp1_l_ = 0, lp1_r_ = 0, lp2_l_ = 0, lp2_r_ = 0;
    int32_t mod1_ = 0, mod2_ = 0, xf_l_ = 0, xf_r_ = 0, ref_lp1_ = 0, ref_lp2_ = 0;
    int32_t sh_l_ = 8192, sh_r_ = -8192;
    int32_t lx_q16_ = 6554, ly_q16_ = 0, lz_q16_ = 20 * 65536;
    int32_t clk_l_ = 0, clk_r_ = 0, hold_l_ = 0, hold_r_ = 0;
    int32_t dc_x_[2] = {}, dc_y_[2] = {};
    int32_t z_l_[kApStages] = {};
    int32_t z_r_[kApStages] = {};
    Hilbert hl_{};
    Hilbert hr_{};

    // Tables (~1.3 KB)
    int16_t sin_lut_[257] = {};
    int16_t warm_lut_[129] = {};
    int16_t wound_a_lut_[65] = {};
    uint16_t wound_f_lut_[65] = {};

    // Delay lines (20 KB total, all inside g_pool)
    int16_t buf_l_[kBufLen] = {};
    int16_t buf_r_[kBufLen] = {};
    int16_t ref_buf_[kRefLen] = {};
};

} // namespace kc
