// SPDX-License-Identifier: MIT
// Kastle Crescent — DRYADS / TRYADS: coupled physical-modelling bodies, a fixed-point rewrite of Crescent's FX_DRYAD /
// FX_TRYAD (Crescent `lib/osc_dryad.h`, `lib/osc_tryad.h`, FX path). New code from the design; no Crescent source copied.
//
// NB = 2 (Dryads: Body A -> L, Body B -> R) or 3 (Tryads: A -> L, B -> centre, C -> R). Each body is a waveguide
// (WOOD / SKIN / METAL / REED) or a resonant TPT state-variable filter (TWIN-T). The bodies excite each other through
// a filtered, driven, folded "bridge"; two-pole CdS-vactrol "sag" governors choke the coupling and loop gain as the
// bodies get loud, which makes the autonomous feedback cycles (CYCLE). A triode + wavefold stage colours the output.
//
// Shades (docs/UI.md) = discrete material sets: Dryads 15 pairs, Tryads 17 triples (Crescent's morph stops).
// Controls (0..1): ratio (TIME), drive (FEEDBACK), couple (AMOUNT), filter (X), cycle (Y); note = Body A pitch
// (PITCH_1); TRIG = Kick() (a noise strike) and, while the gate is held, hold pushes CYCLE to at least 0.9.
//
// RP2040: the per-sample path is integer only (q15 signals, 32-bit multiplies). The block-rate dynamics (sag, envelopes,
// smoothing: once per 48 samples) use float with coefficients rescaled from Crescent's 32-sample blocks.
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifndef KC_FASTCODE
#define KC_FASTCODE
#endif

namespace kc
{

namespace coupled_detail
{
static inline int32_t clamp_i(int32_t x, int32_t lo, int32_t hi) { return x < lo ? lo : (x > hi ? hi : x); }
static inline float clamp_f(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

/// (x * a) >> 15, |a| <= 32767, |x| < 2^30 (two 32-bit multiplies)
static inline int32_t mul15(int32_t x, int32_t a) { return (x >> 15) * a + (((x & 0x7FFF) * a) >> 15); }
/// (x * a) >> 12, |a| < 2^17 (gains up to 32), |x| < 2^24
static inline int32_t mul12(int32_t x, int32_t a) { return (x >> 12) * a + (((x & 0xFFF) * a) >> 12); }

/// Crescent dryad_tanh: x (1 - 4/27 x^2), saturating at |x| >= 1.5 -> +-1. q15 in/out, symmetric.
static inline int32_t sat(int32_t x)
{
    const int32_t ax = x < 0 ? -x : x;
    if (ax >= 49152)
        return x < 0 ? -32767 : 32767;
    const int32_t x2 = (int32_t)(((uint32_t)ax * (uint32_t)ax) >> 15);  // < 73728
    int32_t y = ax - ((ax * ((x2 * 4855) >> 15)) >> 15);              // 4855 = 4/27 in q15
    y = y > 32767 ? 32767 : y;
    return x < 0 ? -y : y;
}
/// (x * a) >> 17, 0 <= a < 2^17, |x| < 2^26
static inline int32_t mul17(int32_t x, int32_t a) { return (((x >> 13) * a) >> 4) + (((x & 0x1FFF) * a) >> 17); }
/// sat() on Q23 (q15 * 256): the linear part keeps full precision, only the cubic correction is q15
static inline int32_t sat23(int32_t x)
{
    const int32_t ax = x < 0 ? -x : x;
    if (ax >= 49152 * 256)
        return x < 0 ? -32767 * 256 : 32767 * 256;
    const int32_t a15 = ax >> 8;
    const int32_t x2 = (int32_t)(((uint32_t)a15 * (uint32_t)a15) >> 15);
    int32_t y = ax - ((a15 * ((x2 * 4855) >> 15)) >> 15) * 256;
    return x < 0 ? -y : y;
}
static inline float tanh_f(float x)
{
    if (x > -1.5f && x < 1.5f)
        return x * (1.0f - (4.0f / 27.0f) * x * x);
    return x >= 1.5f ? 1.0f : -1.0f;
}
static inline int32_t q15(float x) { return (int32_t)(clamp_f(x, -65536.0f, 65536.0f) * 32768.0f); }
static inline int32_t q12(float x) { return (int32_t)(clamp_f(x, -500.0f, 500.0f) * 4096.0f); }

enum Material : uint8_t
{
    WOOD = 0,
    SKIN = 1,
    METAL = 2,
    REED = 3,
    TWIN_T = 4
};

// Crescent DRYAD_PAIR_A/B (15 stops) and TRYAD_TRIP_A/B/C (17 stops)
static const uint8_t kPairA[15] = {0, 0, 1, 1, 2, 2, 3, 3, 4, 0, 0, 4, 4, 3, 3};
static const uint8_t kPairB[15] = {0, 1, 1, 2, 2, 3, 3, 4, 4, 4, 2, 2, 1, 1, 0};
static const uint8_t kTripA[17] = {0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 4, 4, 4, 4};
static const uint8_t kTripB[17] = {0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 3, 0, 0, 4};
static const uint8_t kTripC[17] = {0, 0, 2, 2, 1, 1, 3, 3, 2, 2, 4, 4, 3, 3, 3, 4, 4};

static void KnotLerp(const float *tbl, int cols, int knots, float u, float *out)
{
    float p = clamp_f(u, 0.0f, 1.0f) * (float)(knots - 1);
    int i = (int)p;
    i = i < 0 ? 0 : (i > knots - 2 ? knots - 2 : i);
    float f = p - (float)i;
    tbl += i * cols;
    for (int c = 0; c < cols; ++c)
        out[c] = tbl[c] + f * (tbl[cols + c] - tbl[c]);
}

// Crescent dryad_filter_coeffs: loop tilt (one-pole LP coefficient, one-pole HP coefficient) from FILTER
static void FilterCoeffs(float tk, float inv_sr, float *lp_c, float *hp_c)
{
    float w = tk < 0.55f ? 6.2831853f * (280.0f * std::exp2(tk * (5.2f / 0.55f))) * inv_sr
                         : 6.2831853f * 14000.0f * inv_sr;
    *lp_c = clamp_f(w / (1.0f + w), 0.025f, 0.94f);
    if (tk > 0.45f)
    {
        float wh = 6.2831853f * (30.0f * std::exp2((tk - 0.45f) * (5.9f / 0.55f))) * inv_sr;
        *hp_c = clamp_f(1.0f / (1.0f + wh), 0.45f, 0.996f);
    }
    else
        *hp_c = 0.996f;
}

// Crescent dryad_tpt_g: tan(pi f / sr) approximation
static float TptG(float hz, float inv_sr)
{
    float w = clamp_f(hz * inv_sr, 0.0004f, 0.36f);
    float x = 3.14159265f * w, x2 = x * x;
    return x * (1.0f + x2 * (0.3333333f + 0.1333333f * x2));
}
}  // namespace coupled_detail

template <int NB>
class Coupled
{
    static_assert(NB == 2 || NB == 3, "Dryads (2) or Tryads (3)");

public:
    static constexpr int kShades = NB == 2 ? 15 : 17;
    static constexpr uint32_t kDLen = 1024, kDMask = kDLen - 1;
    static constexpr int kBlk = 48;   // audio block (envelope followers)
    static constexpr int kUpd = 96;   // control update period (BlockUpdate, ~460 Hz; ramps span two audio blocks)

    struct Controls
    {
        float couple = 0.45f;
        float drive = 0.3f;
        float ratio = 0.5f;
        float filter = 0.5f;
        float cycle = 0.2f;
        uint8_t shade = 0;   // a body set (used when morph < 0)
        float morph = -1.0f; // BODY (Z), continuous 0..1 across the body sets (Crescent's MORPH); < 0 = use shade
        float note = 48.0f;
        bool hold = false;
    };

    static uint8_t Material(uint8_t shade, int body)
    {
        using namespace coupled_detail;
        shade = shade < kShades ? shade : 0;
        if (NB == 2)
            return body == 0 ? kPairA[shade] : kPairB[shade];
        return body == 0 ? kTripA[shade] : (body == 1 ? kTripB[shade] : kTripC[shade]);
    }

    void Init(float sample_rate)
    {
        sr_ = sample_rate;
        BlockCoefs(kBlk, k48_);
        BlockCoefs(kUpd, kUpd_);
        rng_ = NB == 2 ? 0x44525941u : 0x54525941u;
        Clear();
        SetControls(Controls{});
        ApplyPending();
    }

    /// TRIG rising edge: a short (~12 ms) noise strike into every body, so a cycle can start without input.
    void Kick() { kick_ = 32767; }

    /// RESET: silence all bodies (and re-snap the smoothed targets).
    void Clear()
    {
        std::memset(dl_, 0, sizeof(dl_));
        for (auto &b : body_)
            b = Body{};
        for (int b = 0; b < NB; ++b)
        {
            sag1_[b] = sag2_[b] = env_[b] = 0.0f;
            py_[b] = 0;
        }
        sag_lfo_ = 0.0f;
        kick_ = 0;
        snap_ = true;
        upd_left_ = 0;
    }

    bool SetControls(const Controls &c)
    {
        using namespace coupled_detail;
        if (pending_dirty_)
            return false;
        Static s;
        const float inv_sr = 1.0f / sr_;
        const float kc = clamp_f(c.couple, 0.0f, 1.0f);
        const float cyc = c.hold ? (c.cycle > 0.9f ? clamp_f(c.cycle, 0.0f, 1.0f) : 0.9f) : clamp_f(c.cycle, 0.0f, 1.0f);
        const float note = clamp_f(c.note, 24.0f, 108.0f);
        // material weights: Crescent's morph, linear between neighbouring body sets
        const float morph = c.morph >= 0.0f ? clamp_f(c.morph, 0.0f, 1.0f)
                                             : (float)(c.shade < kShades ? c.shade : 0) / (float)(kShades - 1);
        float w[3][5] = {};
        {
            const float pm = morph * (float)(kShades - 1);
            int idx = (int)pm;
            idx = idx > kShades - 2 ? kShades - 2 : idx;
            const float fr = pm - (float)idx;
            for (int b = 0; b < NB; ++b)
            {
                w[b][Material((uint8_t)idx, b)] += 1.0f - fr;
                w[b][Material((uint8_t)(idx + 1), b)] += fr;
            }
        }
        float m_skin = 0, m_metal = 0, m_reed = 0, m_twint = 0;
        for (int b = 0; b < NB; ++b)
            m_skin += w[b][1], m_metal += w[b][2], m_reed += w[b][3], m_twint += w[b][4];
        m_skin = NB == 2 ? m_skin / NB : 0.0f;  // Tryads ignore skin here (Crescent)
        m_metal /= NB, m_reed /= NB, m_twint /= NB;

        float f[3], c_tgt[4] = {0, 0, 0, 0}, b_gain[3], post_drv;
        f[0] = 440.0f * std::exp2((note - 69.0f) / 12.0f);
        float rev_tgt = 0.0f;
        if (NB == 2)
        {
            static const float kCKnots[5][2] = {{0.00f, 0.00f}, {0.16f, 0.14f}, {0.58f, 0.18f}, {0.78f, -0.68f},
                                                {1.32f, 1.22f}};
            float r = clamp_f(c.ratio, 0.0f, 1.0f);
            float st = r <= 0.5f ? -12.0f + 38.0f * r : 7.0f + 34.0f * (r - 0.5f);
            f[1] = f[0] * std::exp2(st / 12.0f);
            KnotLerp(&kCKnots[0][0], 2, 5, kc, c_tgt);
            const float drv = clamp_f(c.drive, 0.0f, 1.0f), drv2 = drv * drv;
            float lp_c, hp_c;
            FilterCoeffs(clamp_f(c.filter, 0.0f, 1.0f), inv_sr, &lp_c, &hp_c);
            const float bb = 0.38f * drv;
            for (int b = 0; b < 2; ++b)
            {
                const float sgn = b == 0 ? 1.0f : -1.0f;
                b_gain[b] = 1.0f + 2.4f * drv + 5.2f * drv2;
                s.b[b].f_lp_c = q15(lp_c);
                s.b[b].f_hp_c = q15(hp_c);
                s.b[b].b_bias = q15(sgn * bb);
                s.b[b].b_dc = sat(q15(sgn * bb));  // exactly what the bridge's sat() returns at rest
                s.b[b].b_norm = q15(1.0f / (1.0f + 0.55f * drv));
                s.b[b].b_fold = q15((0.30f + 0.42f * m_metal + 0.28f * m_twint) * drv2);
            }
            post_drv = drv;
        }
        else
        {
            static const float kStB[11] = {-12.0f, 0.18f, 3.0f, 5.0f, 6.0f, 7.0f, 3.86f, -7.0f, 6.02f, 9.30f, 12.0f};
            static const float kStC[11] = {7.0f, -0.14f, 7.0f, 12.0f, 11.0f, 14.0f, 9.69f, 13.0f, 14.64f, 19.80f, 24.0f};
            static const float kCKnots[6][4] = {{0.00f, 0.00f, 0.00f, 0.00f},  {0.11f, 0.14f, 0.08f, 0.18f},
                                                {0.34f, 0.40f, 0.10f, 0.48f},  {0.58f, 0.54f, 0.52f, -0.22f},
                                                {0.78f, 0.76f, -0.72f, 0.38f}, {1.15f, 1.08f, 1.18f, 0.65f}};
            static const float kDKnots[5][4] = {{0.00f, 0.00f, 0.00f, 0.00f}, {0.24f, 0.58f, 0.12f, 0.26f},
                                                {0.68f, 0.34f, 0.84f, 0.54f}, {1.00f, 0.88f, 0.56f, 0.78f},
                                                {1.00f, 1.00f, 1.00f, 1.00f}};
            static const float kFKnots[5][3] = {{0.06f, 0.14f, 0.08f}, {0.84f, 0.14f, 0.48f}, {0.50f, 0.52f, 0.48f},
                                                {0.78f, 0.88f, 0.22f}, {0.98f, 0.94f, 1.00f}};
            float p = clamp_f(c.ratio, 0.0f, 1.0f) * 10.0f;
            int i = (int)p;
            i = i > 9 ? 9 : i;
            float fr = p - (float)i;
            f[1] = f[0] * std::exp2((kStB[i] + fr * (kStB[i + 1] - kStB[i])) / 12.0f);
            f[2] = f[0] * std::exp2((kStC[i] + fr * (kStC[i + 1] - kStC[i])) / 12.0f);
            float c_vals[4], d_vals[4], f_vals[3];
            KnotLerp(&kCKnots[0][0], 4, 6, kc, c_vals);
            KnotLerp(&kDKnots[0][0], 4, 5, clamp_f(c.drive, 0.0f, 1.0f), d_vals);
            KnotLerp(&kFKnots[0][0], 3, 5, clamp_f(c.filter, 0.0f, 1.0f), f_vals);
            for (int b = 0; b < 3; ++b)
            {
                const float d = d_vals[b], d2 = d * d, sgn = b == 1 ? -1.0f : 1.0f, bb = 0.36f * d;
                float lp_c, hp_c;
                FilterCoeffs(f_vals[b], inv_sr, &lp_c, &hp_c);
                b_gain[b] = 1.0f + 2.2f * d + 4.8f * d2;
                s.b[b].f_lp_c = q15(lp_c);
                s.b[b].f_hp_c = q15(hp_c);
                s.b[b].b_bias = q15(sgn * bb);
                s.b[b].b_dc = sat(q15(sgn * bb));  // exactly what the bridge's sat() returns at rest
                s.b[b].b_norm = q15(1.0f / (1.0f + 0.55f * d));
                s.b[b].b_fold = q15((0.26f + 0.40f * m_metal + 0.25f * m_twint) * d2);
                c_tgt[b] = c_vals[b];
            }
            rev_tgt = c_vals[3];
            post_drv = d_vals[3];
        }

        // Crescent dryad_finish_and_run (FX path: no bow, no pluck damping, no strike)
        const bool tri = NB == 3;
        const float drv = post_drv, drv2 = drv * drv;
        const float sust_zone = kc * (1.35f - 0.35f * kc);
        const float body_drv = 1.0f + (tri ? 1.4f : 1.5f) * drv2;
        const float body_bias = (tri ? 0.15f : 0.16f) * drv;
        s.rail_sag = (tri ? 0.030f : 0.032f) * drv;
        const float out_pre = 1.0f + (tri ? 3.0f : 3.2f) * drv + (tri ? 5.0f : 5.2f) * drv2;
        const float out_bias = (tri ? 0.32f : 0.34f) * drv;
        float out_fold = ((tri ? 0.16f : 0.18f) * drv + (tri ? 0.62f : 0.65f) * drv2) *
                         (1.0f + (tri ? 0.16f : 0.18f) * m_metal + 0.16f * m_twint);
        out_fold = out_fold > (tri ? 0.90f : 0.92f) ? (tri ? 0.90f : 0.92f) : out_fold;
        const float out_comp = 1.0f / (1.0f + 0.12f * drv);
        const float sag_thr = tri ? 0.30f : 0.34f;
        const float sag_lin = cyc > sag_thr ? clamp_f((cyc - sag_thr) / (1.0f - sag_thr), 0.0f, 1.0f) : 0.0f;
        s.sag_depth = sag_lin * ((tri ? 1.70f : 1.72f) - (tri ? 0.70f : 0.72f) * sag_lin);
        s.fast_z = cyc > 0.72f ? clamp_f((cyc - 0.72f) / 0.28f, 0.0f, 1.0f) : 0.0f;
        const float spd = 1.0f - (tri ? 0.72f : 0.76f) * s.fast_z;
        s.inv_t1a = 1.0f / (((tri ? 0.020f : 0.018f) + 0.022f * sag_lin) * spd);
        s.inv_t1r = 1.0f / (((tri ? 0.045f : 0.042f) + (tri ? 0.145f : 0.140f) * sag_lin) * spd);
        s.inv_t2a = 1.0f / (((tri ? 0.028f : 0.026f) + (tri ? 0.052f : 0.050f) * sag_lin) * spd);
        s.inv_t2r = 1.0f / (((tri ? 0.065f : 0.060f) + (tri ? 0.230f : 0.220f) * sag_lin) * spd);
        s.xfm_depth = ((tri ? 0.46f : 0.50f) * m_twint + (tri ? 0.20f : 0.22f) * m_metal +
                       (tri ? 0.12f : 0.14f) * m_reed + (tri ? 0.08f : 0.10f)) *
                      (0.18f + 0.82f * kc) * (0.65f + 0.35f * cyc);
        s.wg_xfm = ((tri ? 0.032f : 0.042f) + (tri ? 0.038f : 0.048f) * m_metal + (tri ? 0.0f : 0.032f) * m_skin +
                    (tri ? 0.022f : 0.026f) * m_reed + 0.014f * m_twint) *
                   kc * kc * (0.65f + 0.35f * cyc);
        const float therm = kc > 0.52f ? (kc - 0.52f) * (tri ? 0.0052f : 0.0055f) * (1.0f + 1.4f * s.sag_depth) : 0.0f;
        s.rev_tgt = rev_tgt;

        for (int b = 0; b < NB; ++b)
        {
            const float ww = w[b][0], ws = w[b][1], wm = w[b][2], wr = w[b][3], wt = w[b][4];
            const float sgn = b == 1 ? -1.0f : 1.0f;
            float base_r, sv_f;
            BodyStatic &bs = s.b[b];
            if (tri)
            {
                static const uint8_t kFwd[3] = {2, 0, 1}, kRev[3] = {1, 2, 0};
                base_r = 0.912f * ww + 0.920f * ws + 0.922f * wm + 0.920f * wr + 0.930f * wt;
                s.duff[b] = 0.02f * ww + 0.30f * ws + 0.06f * wm + 0.02f * wr;
                s.wg_lp[b] = 0.36f * ww + 0.52f * ws + 0.80f * wm + 0.54f * wr + 0.62f * wt;
                s.ret_base[b] = base_r + (0.995f - base_r) * sust_zone;
                s.sv_k_base[b] = 0.090f - 0.078f * sust_zone;
                sv_f = clamp_f(f[b] * (b == 1 ? (1.0f + 0.10f * ww) : 1.0f), 35.0f, 10500.0f);
                bs.disp = q15(0.05f * ww + 0.42f * ws + 0.58f * wm + 0.06f * wr);
                bs.ext_wg = q15(0.72f);
                bs.ext_sv = q12(1.05f);
                bs.co_wg = q15(0.42f);
                bs.fwd = kFwd[b];
                bs.rev = kRev[b];
            }
            else
            {
                base_r = 0.913f * ww + 0.920f * ws + 0.925f * wm + 0.920f * wr + 0.930f * wt;
                s.duff[b] = (b == 0 ? 0.02f : 0.03f) * ww + (b == 0 ? 0.30f : 0.34f) * ws +
                            (b == 0 ? 0.05f : 0.07f) * wm + 0.02f * wr;
                s.wg_lp[b] = (b == 0 ? 0.38f : 0.34f) * ww + (b == 0 ? 0.54f : 0.48f) * ws +
                             (b == 0 ? 0.78f : 0.82f) * wm + (b == 0 ? 0.56f : 0.52f) * wr + 0.62f * wt;
                s.ret_base[b] = base_r + (0.996f - base_r) * sust_zone;
                s.sv_k_base[b] = (b == 0 ? 0.088f : 0.092f) - (b == 0 ? 0.076f : 0.080f) * sust_zone;
                sv_f = b == 0 ? clamp_f(f[0], 35.0f, 9500.0f)
                              : clamp_f(f[1] * (1.0f + 0.18f * ww + 0.12f * wr), 45.0f, 11000.0f);
                bs.disp = q15((b == 0 ? 0.04f : 0.10f) * ww + (b == 0 ? 0.44f : 0.36f) * ws +
                              (b == 0 ? 0.54f : 0.64f) * wm + (b == 0 ? 0.06f : 0.08f) * wr);
                bs.ext_wg = q15(b == 0 ? 0.78f : 0.74f);
                bs.ext_sv = q12(b == 0 ? 1.15f : 1.05f);
                bs.co_wg = q15(b == 0 ? 0.48f : 0.50f);
                bs.fwd = (uint8_t)(b ^ 1);
                bs.rev = 0;
            }
            s.target_len[b] = clamp_f(sr_ / clamp_f(f[b], 44.0f, 5500.0f) - 1.5f, 4.0f, (float)(kDLen - 6));
            s.target_g[b] = TptG(sv_f, inv_sr);
            s.w_twint[b] = wt;
            s.c_tgt[b] = c_tgt[b];
            s.b_gain[b] = b_gain[b];
            bs.body_bias = q15(sgn * body_bias);
            bs.body_dc = sat(q15(sgn * body_bias));
            bs.therm = q15(sgn * therm);
            // Crescent: reed blends in a half-length read; a body between TWIN-T and a waveguide material runs
            // both and crossfades (mode 2)
            bs.w_reed = wr > 0.005f ? q15(wr) : 0;
            bs.svf_blend = q15(wt);
            bs.mode = wt <= 0.005f ? 0 : (wt >= 0.995f ? 1 : 2);
        }
        s.body_scale = q12(body_drv / 1.35f);
        s.body_norm = q12(1.35f / (1.0f + 0.92f * (body_drv - 1.0f)));
        const float sv_ceil = 1.50f / (1.0f + 0.18f * drv);
        s.sv_ceil = q15(sv_ceil);
        s.inv_sv_ceil = q15(1.0f / sv_ceil);
        s.out_pre = q12(out_pre);
        s.out_bias = q15(out_bias);
        s.out_dc = sat(q15(out_bias));
        s.fold_on = out_fold > 0.001f;
        s.w_plain = q12(out_comp * 1.15f);
        s.w_dry = q12((1.0f - 0.58f * out_fold) * out_comp * 1.15f);
        s.w_fld = q12(0.72f * out_fold * 1.15f);

        pending_ = s;
        std::atomic_signal_fence(std::memory_order_release);
        pending_dirty_ = true;
        return true;
    }

    void ApplyPending()
    {
        if (!pending_dirty_)
            return;
        std::atomic_signal_fence(std::memory_order_acquire);
        st_ = pending_;
        std::atomic_signal_fence(std::memory_order_release);
        pending_dirty_ = false;
        for (int b = 0; b < NB; ++b)  // Crescent: a path a body doesn't run rests at zero (it fades in from there)
        {
            if (st_.b[b].mode == 1)
                body_[b].lp = body_[b].wg_dc = body_[b].ap_x = body_[b].ap_y = 0;
            else if (st_.b[b].mode == 0)
                body_[b].ic1 = body_[b].ic2 = 0;
        }
    }

    KC_FASTCODE void Process(const int16_t *in_l, const int16_t *in_r, int16_t *out_l, int16_t *out_r, size_t n)
    {
        // the control update runs every kUpd samples (its float math is a large share of the CPU); its per-sample
        // ramps then continue across the following audio blocks
        size_t off = 0;
        while (off < n)
        {
            if (upd_left_ == 0)
            {
                if (snap_)
                    Governors(kUpd);  // after a reset / shade change: both halves now
                Ramps(kUpd);
                upd_left_ = kUpd;
                gov_due_ = true;
            }
            else if (gov_due_ && upd_left_ <= kUpd / 2)
            {
                Governors(kUpd);
                gov_due_ = false;
            }
            size_t blk = n - off;
            blk = blk > (size_t)kBlk ? (size_t)kBlk : blk;
            blk = blk > (size_t)upd_left_ ? (size_t)upd_left_ : blk;
            if (gov_due_ && upd_left_ > kUpd / 2 && blk > (size_t)(upd_left_ - kUpd / 2))
                blk = (size_t)(upd_left_ - kUpd / 2);  // stop at mid-period for the governors
            RunBlock(in_l + off, in_r + off, out_l + off, out_r + off, blk);
            upd_left_ -= (int)blk;
            off += blk;
        }
    }

    // --- introspection for tests ---
    float Env(int b) const { return env_[b]; }
    float Choke(int b) const { return choke_[b]; }
    float TargetLen(int b) const { return st_.target_len[b]; }
    bool IsSvf(int b) const { return st_.b[b].mode == 1; }

private:
    struct BodyStatic
    {
        int32_t f_lp_c = 0, f_hp_c = 0, b_bias = 0, b_dc = 0, b_norm = 32767, b_fold = 0;
        int32_t disp = 0, ext_wg = 0, ext_sv = 0, co_wg = 0, body_bias = 0, body_dc = 0, therm = 0;
        uint8_t fwd = 0, rev = 0;
        int32_t w_reed = 0, svf_blend = 0;  // q15
        uint8_t mode = 0;                     // 0 = waveguide, 1 = TWIN-T SVF, 2 = both, crossfaded
    };
    struct Static
    {
        uint8_t shade = 0;
        BodyStatic b[NB];
        float target_len[NB] = {}, target_g[NB] = {}, duff[NB] = {}, wg_lp[NB] = {}, ret_base[NB] = {};
        float sv_k_base[NB] = {}, w_twint[NB] = {}, c_tgt[NB] = {}, b_gain[NB] = {};
        float rail_sag = 0, sag_depth = 0, fast_z = 0, inv_t1a = 1, inv_t1r = 1, inv_t2a = 1, inv_t2r = 1;
        float xfm_depth = 0, wg_xfm = 0, rev_tgt = 0;
        bool fold_on = false;
        int32_t body_scale = 4096, body_norm = 4096, sv_ceil = 49152, inv_sv_ceil = 21845;
        int32_t out_pre = 4096, out_bias = 0, out_dc = 0, w_plain = 4710, w_dry = 4710, w_fld = 0;
    };
    // per-sample (integer) parameters of a body for the current block
    struct BodyRun
    {
        int32_t len_q16, d_len_q16, len_fm_q16;  // delay length (samples Q16) and its ramp / FM depth
        int32_t g, d_g, g_fm;                    // SVF g (Q17) ramp and FM depth
        int32_t c, d_c;                          // bridge gain (Q12) ramp
        int32_t ret, lp_eff, sv_k, self_g, sv_cg;
    };
    struct Body
    {
        uint32_t wr = 0;
        int32_t lp = 0, wg_dc = 0, ap_x = 0, ap_y = 0, ic1 = 0, ic2 = 0;  // ic1/ic2: Q23
        int32_t f_lp = 0, f_hp_x = 0, f_hp_y = 0, dc_x = 0, dc_y = 0 /* Q23 */, fm_lp = 0;  // wg_dc: Q23
        int32_t a1 = 24576;  // TWIN-T 1 / den (q15), refined every sample
    };

    // Crescent's per-block smoothing constants are for 32-sample blocks (and per-32-sample smoothing of the
    // 32-sample-step parameters): rescaled to `blk` samples. Precomputed for 48 (pow is slow in soft float).
    struct BlkCoefs
    {
        float a_len, a_g, a_c, att, rel;
    };
    static void BlockCoefs(int blk, BlkCoefs &k)
    {
        const float r = (float)blk / 32.0f;
        auto per_blk = [r](float a32) { return 1.0f - std::pow(1.0f - a32, r); };
        k.a_len = per_blk(0.48f);
        k.a_g = per_blk(0.60f);
        k.a_c = per_blk(0.384f);
        k.att = per_blk(0.55f);
        k.rel = per_blk(NB == 3 ? 0.052f : 0.055f);
    }

    // Crescent dryad_run_blocks, per block: sag governors, smoothing, per-body ramps (float, ~1 kHz)
    // Split in two halves run in different audio blocks (so no block pays for both): Governors() (sag / smoothing,
    // mid-period) and Ramps() (the next period's per-sample ramps, at the period start).
    __attribute__((noinline)) void Governors(int blk)  // flash
    {
        using namespace coupled_detail;
        const bool tri = NB == 3;
        BlkCoefs kq;
        const BlkCoefs &k = blk == kUpd ? kUpd_ : (blk == kBlk ? k48_ : (BlockCoefs(blk, kq), kq));
        const float dt = (float)blk / sr_;
        if (snap_)
            Snap();
        const float a_len = k.a_len, a_g = k.a_g, a_c = k.a_c;
        if (tri)
        {
            sm_rev_ += a_c * (st_.rev_tgt - sm_rev_);
            rev_mix_ = q15(sm_rev_ * 0.55f);
        }
        {
            float nb = RandF();
            float lr = tri ? (0.00020f + 0.00050f * st_.fast_z) : (0.00022f + 0.00060f * st_.fast_z);
            sag_lfo_ += clamp_f(lr * (float)blk, 0.001f, 0.28f) * (nb * (tri ? 0.48f : 0.50f) - sag_lfo_);
        }
        const float avg_env = tri ? (env_[0] + env_[1] + env_[NB - 1]) / 3.0f : 0.0f;
        static const float kInvSag2[2] = {1.0f / 0.72f, 1.0f / 1.44f};
        static const float kInvSag3[3] = {1.0f, 1.0f / 1.24f, 1.0f / 0.80f};
        for (int b = 0; b < NB; ++b)
        {
            float e_drv = tri ? (0.68f * avg_env + 0.32f * env_[b]) : (0.62f * env_[b] + 0.38f * env_[b ^ 1]);
            float led = clamp_f((e_drv - (tri ? 0.11f : 0.10f)) * (tri ? 4.6f : 4.8f), 0.0f, 1.0f);
            float inv_sc = dt * (tri ? kInvSag3[b] : kInvSag2[b & 1]);
            float c1 = clamp_f(inv_sc * (led > sag1_[b] ? st_.inv_t1a : st_.inv_t1r), 0.001f, 0.65f);
            sm_len_[b] += a_len * (st_.target_len[b] - sm_len_[b]);
            sm_g_[b] += a_g * (st_.target_g[b] - sm_g_[b]);
            sm_c_[b] += a_c * (st_.c_tgt[b] - sm_c_[b]);
            sag1_[b] += c1 * (led - sag1_[b]);
            float c2 = clamp_f(inv_sc * (sag1_[b] > sag2_[b] ? st_.inv_t2a : st_.inv_t2r), 0.001f, 0.55f);
            sag2_[b] += c2 * (sag1_[b] - sag2_[b]);
            float ch = st_.sag_depth * clamp_f(sag2_[b] * (tri ? 1.85f : 1.90f) - (tri ? 0.05f : 0.04f), 0.0f, 1.0f);
            choke_[b] = ch > 1.0f ? 1.0f : ch;
        }
    }

    void Snap()
    {
        for (int b = 0; b < NB; ++b)
        {
            sm_len_[b] = cur_len_[b] = st_.target_len[b];
            sm_g_[b] = cur_g_[b] = st_.target_g[b];
            sm_c_[b] = st_.c_tgt[b];
            cur_c_[b] = st_.c_tgt[b] * st_.b_gain[b];
        }
        sm_rev_ = st_.rev_tgt;
        snap_ = false;
    }

    __attribute__((noinline)) void Ramps(int blk)  // flash
    {
        using namespace coupled_detail;
        const bool tri = NB == 3;
        const float inv_blk = 1.0f / (float)blk;
        if (snap_)
            Snap();
        const float max_dlen = 0.45f * (float)blk;
        for (int b = 0; b < NB; ++b)
        {
            const int src = tri ? b : (b ^ 1);
            const float sgn = tri ? 1.0f : (b == 0 ? 1.0f : -1.0f);
            const float ch = choke_[b], ch_s = choke_[src];
            const float eb = env_[b] < 1.15f ? env_[b] : 1.15f;
            const float len_tgt = sm_len_[b] * (1.0f - st_.duff[b] * eb * eb + st_.rail_sag * eb + (tri ? 0.022f : 0.028f) * ch);
            const float c_raw = sm_c_[src] * (1.0f - (tri ? 0.95f : 0.96f) * ch_s);
            const float lfo_m = tri ? (1.0f + 0.12f * st_.sag_depth * sag_lfo_) : (1.0f - sgn * 0.15f * st_.sag_depth * sag_lfo_);
            const float c_mag = std::fabs(c_raw);
            const float duff_g = tri ? 0.42f : (b == 0 ? 0.45f : 0.50f);
            const float c_end = c_raw * lfo_m * st_.b_gain[b];
            const float len_end = cur_len_[b] + clamp_f(len_tgt - cur_len_[b], -max_dlen, max_dlen);
            const float g_end = sm_g_[b] * (1.0f + st_.duff[b] * duff_g * eb - st_.rail_sag * eb - (tri ? 0.028f : 0.032f) * ch);
            BodyRun &br = run_[b];
            br.len_q16 = (int32_t)(cur_len_[b] * 65536.0f);
            br.d_len_q16 = (int32_t)((len_end - cur_len_[b]) * inv_blk * 65536.0f);
            float len_fm = sm_len_[b] * st_.wg_xfm;
            len_fm = len_fm < (tri ? 8.0f : 10.0f) ? len_fm : (tri ? 8.0f : 10.0f);
            br.len_fm_q16 = (int32_t)(sgn * len_fm * 65536.0f);
            br.g = (int32_t)(cur_g_[b] * 131072.0f);  // Q17
            br.d_g = (int32_t)((g_end - cur_g_[b]) * inv_blk * 131072.0f);
            br.g_fm = q15(4.0f * sgn * sm_g_[b] * st_.xfm_depth * (tri ? 0.72f : (b == 0 ? 0.72f : 0.78f)));  // Q17 out
            br.c = q12(cur_c_[b]);
            br.d_c = q12((c_end - cur_c_[b]) * inv_blk);
            br.ret = q15(st_.ret_base[b] - (tri ? 0.22f : 0.25f) * ch);
            const float sv_k = st_.sv_k_base[b] + (tri ? 0.44f : 0.46f) * ch;
            br.sv_k = q15(sv_k);
            br.lp_eff = q15(st_.wg_lp[b] * (1.0f - (tri ? 0.40f : 0.45f) * ch));
            br.self_g = (st_.w_twint[b] > 0.05f && c_mag > 0.22f) ? q15(st_.w_twint[b] * (c_mag - 0.22f) * (tri ? 0.82f : 0.85f)) : 0;
            br.sv_cg = q15((tri ? 0.42f : 0.46f) + (tri ? 0.60f : 0.62f) * sv_k);
            cur_len_[b] = len_end;
            cur_g_[b] = g_end;
            cur_c_[b] = c_end;
        }
    }

    inline int32_t ReadDelay(const int16_t *d, uint32_t wr, int32_t len_q16) const
    {
        const uint32_t di = (uint32_t)len_q16 >> 16;
        const int32_t frac = (len_q16 & 0xFFFF) >> 1;  // q15
        const uint32_t i0 = (wr - di) & kDMask, i1 = (i0 - 1u) & kDMask;
        const int32_t a = d[i0], b = d[i1];
        return (a + (((b - a) * frac) >> 15)) * 2;  // Q14 storage -> q15
    }

    KC_FASTCODE void RunBlock(const int16_t *in_l, const int16_t *in_r, int16_t *out_l, int16_t *out_r, size_t blk)
    {
        using namespace coupled_detail;
        const Static &s = st_;
        int32_t sum_e[NB] = {};
        for (size_t i = 0; i < blk; ++i)
        {
            const int32_t il = in_l[i], ir = in_r[i];
            int32_t ext[3];
            if (NB == 2)
            {
                ext[0] = (il * 30147 + ir * 5243) >> 15;  // 0.92 / 0.16
                ext[1] = (ir * 30147 + il * 5243) >> 15;
            }
            else
            {
                ext[0] = (il * 29491 + ir * 3932) >> 15;  // 0.90 / 0.12
                ext[1] = ((il + ir) * 18350) >> 15;       // 0.56
                ext[2] = (ir * 29491 + il * 3932) >> 15;
            }
            int32_t noise = 0;
            if (kick_ || s.b[0].therm)  // therm is 0 or non-zero for every body together
                noise = RandQ15();
            if (kick_)
            {
                const int32_t k = (noise * kick_) >> 16;  // 0.5 full scale
                for (int b = 0; b < NB; ++b)
                    ext[b] += k;
                kick_ -= (kick_ >> 9) + 1;
                kick_ = kick_ < 0 ? 0 : kick_;
            }
            int32_t out_b[3];
            for (int b = 0; b < NB; ++b)
            {
                Body &bd = body_[b];
                BodyRun &br = run_[b];
                const BodyStatic &bs = s.b[b];
                const int32_t y_fwd = py_[bs.fwd];
                const int32_t raw_fb = NB == 3 ? y_fwd + mul15(py_[bs.rev], rev_mix_) : y_fwd;
                // bridge: loop tilt (LP then HP), drive, bias, fold
                br.c += br.d_c;
                bd.f_lp += mul15(raw_fb - bd.f_lp, bs.f_lp_c);
                const int32_t hp = mul15(bd.f_hp_y + bd.f_lp - bd.f_hp_x, bs.f_hp_c);
                bd.f_hp_x = bd.f_lp;
                bd.f_hp_y = hp;
                int32_t co = mul15(sat(mul12(clamp_i(hp, -(1 << 20), 1 << 20), br.c) + bs.b_bias) - bs.b_dc, bs.b_norm);
                if (bs.b_fold > 65)
                {
                    const int32_t co2 = (co * co) >> 15;
                    const int32_t cf3 = mul15(co, 32768 - 2 * co2 > 32767 ? 32767 : 32768 - 2 * co2) * 47514 >> 15;  // *1.45
                    co += mul15(cf3 - co, bs.b_fold);
                }
                const int32_t fm_in = clamp_i(y_fwd >> 1, -32767, 32767);
                int32_t y_wg = 0, y_sv = 0;
                if (bs.mode != 1)
                {
                    // waveguide
                    int16_t *d = dl_[b];
                    br.len_q16 += br.d_len_q16;
                    int32_t len = br.len_q16;
                    if (br.len_fm_q16)
                    {
                        bd.fm_lp += ((fm_in - bd.fm_lp) * 4588) >> 15;  // 0.14
                        len += mul15(br.len_fm_q16, bd.fm_lp);
                    }
                    len = clamp_i(len, 4 << 16, (int32_t)(kDLen - 6) << 16);
                    int32_t rd = ReadDelay(d, bd.wr, len);
                    if (bs.w_reed)  // reed (blended): rd += w_reed * (-rd - rd_half)
                    {
                        const int32_t rd_h = ReadDelay(d, bd.wr, len >> 1);
                        rd += mul15(-rd - rd_h, bs.w_reed);
                    }
                    bd.lp += mul15(rd - bd.lp, br.lp_eff);
                    bd.wg_dc += mul15(bd.lp * 256 - bd.wg_dc, 131);  // 0.004; Q23 so it settles to < 1 LSB
                    int32_t sig = bd.lp - (bd.wg_dc >> 8);
                    if (bs.disp > 327)
                    {
                        const int32_t y1 = mul15(sig - bd.ap_y, bs.disp) + bd.ap_x;
                        bd.ap_x = sig;
                        bd.ap_y = y1;
                        sig = y1;
                    }
                    int32_t wr_raw = mul15(sig, br.ret) + mul15(ext[b], bs.ext_wg) + mul15(co, bs.co_wg);
                    if (bs.therm)
                        wr_raw += mul15(noise, bs.therm);
                    wr_raw = mul12(clamp_i(wr_raw, -(1 << 20), 1 << 20), s.body_scale);
                    const int32_t wr_val = mul12(sat(wr_raw + bs.body_bias) - bs.body_dc, s.body_norm);
                    bd.wr = (bd.wr + 1u) & kDMask;
                    d[bd.wr] = (int16_t)clamp_i(wr_val >> 1, -32767, 32767);
                    y_wg = sig;
                }
                if (bs.mode != 0)
                {
                    // TWIN-T: TPT state-variable filter with soft-limited states
                    // states ic1/ic2 in Q23, g / a2 in Q17 (so low bodies keep their damping and don't limit-cycle)
                    br.g += br.d_g;
                    const int32_t g = clamp_i(br.g + mul15(fm_in, br.g_fm), 393, 111411);  // 0.003 .. 0.85
                    const int32_t g15 = g >> 2;
                    const int32_t den = 32768 + ((g15 * (g15 + br.sv_k)) >> 15);
                    // a1 = 1 / den (q15) by one Newton step from the previous sample's value (den moves slowly):
                    // a1 *= 2 - den * a1. den is in [1, ~1.9] and a1 in [~0.5, 1], so den * a1 < 2 always
                    // converges, even after a jump; no division in the audio loop
                    int32_t a1 = bd.a1;
                    const int32_t e = (den * a1) >> 15;  // ~32768
                    a1 = (a1 * (65536 - e)) >> 15;
                    a1 = a1 > 32767 ? 32767 : (a1 < 8192 ? 8192 : a1);
                    bd.a1 = a1;
                    const int32_t a2 = mul15(g, a1);
                    int32_t ex = mul12(ext[b], bs.ext_sv) + mul15(co, br.sv_cg) + mul15(y_wg, 6554);  // + 0.20 y_wg
                    if (bs.therm)
                        ex += mul15(noise, bs.therm) * 3 + (mul15(noise, bs.therm) * 6554 >> 15);  // x3.2
                    const int32_t ic1 = bd.ic1, ic2 = bd.ic2;
                    if (br.self_g)
                        ex += mul15(sat(mul15(ic1 >> 8, 29491) * 2), br.self_g);  // tanh(ic1 * 1.8)
                    const int32_t v3 = clamp_i(ex, -(1 << 17), 1 << 17) * 256 - ic2;
                    const int32_t v1 = mul15(ic1, a1) + mul17(v3, a2);
                    const int32_t v2 = ic2 + mul17(v1, g);
                    bd.ic1 = mul15(sat23(mul15(2 * v1 - ic1, s.inv_sv_ceil)), s.sv_ceil);
                    bd.ic2 = mul15(sat23(mul15(2 * v2 - ic2, s.inv_sv_ceil)), s.sv_ceil);
                    y_sv = (mul12(v1, 4506) + mul15(v2, 13763)) >> 8;  // 1.10 v1 + 0.42 v2
                }
                const int32_t y = bs.mode == 0 ? y_wg : (bs.mode == 1 ? y_sv : y_wg + mul15(y_sv - y_wg, bs.svf_blend));
                // DC blocker (0.996; state in Q23 so the leak doesn't stall below 256 LSB) and the 2 tanh(x / 2) bound
                bd.dc_y += (y - bd.dc_x) * 256 - (bd.dc_y >> 8);
                bd.dc_x = y;
                const int32_t ob = bd.dc_y >> 8;
                const int32_t opy = sat(ob >> 1) * 2;
                sum_e[b] += opy < 0 ? -opy : opy;
                out_b[b] = opy;
            }
            for (int b = 0; b < NB; ++b)
                py_[b] = out_b[b];
            int32_t l, r;
            if (NB == 2)
            {
                l = (py_[0] * 25559 + py_[1] * 7209) >> 15;  // 0.78 / 0.22
                r = (py_[1] * 25559 + py_[0] * 7209) >> 15;
            }
            else
            {
                l = (py_[0] * 20972 + py_[1] * 13107 + py_[NB - 1] * 5243) >> 15;  // 0.64 / 0.40 / 0.16
                r = (py_[NB - 1] * 20972 + py_[1] * 13107 + py_[0] * 5243) >> 15;
            }
            out_l[i] = (int16_t)Drive(l, s.out_bias, s.out_dc);
            out_r[i] = (int16_t)Drive(r, -s.out_bias, -s.out_dc);
        }
        // body envelope followers (Crescent: 0.55 attack / 0.055 release per 32-sample block)
        BlkCoefs kq;
        const BlkCoefs &k = blk == (size_t)kBlk ? k48_ : (BlockCoefs((int)blk, kq), kq);
        const float att = k.att, rel = k.rel;
        for (int b = 0; b < NB; ++b)
        {
            const float avg = (float)sum_e[b] / (32768.0f * (float)blk);
            env_[b] += (avg > env_[b] ? att : rel) * (avg - env_[b]);
        }
    }

    // Crescent dryad_drive_block (FX gain 0.48): triode-ish bias + optional West-coast fold
    inline int32_t Drive(int32_t x, int32_t bias, int32_t dc) const
    {
        using namespace coupled_detail;
        const Static &s = st_;
        const int32_t driven = mul12(clamp_i(x, -(1 << 19), 1 << 19), s.out_pre);
        int32_t v;
        if (!s.fold_on)
            v = mul12(sat(driven + bias) - dc, s.w_plain);
        else
        {
            v = mul12(sat(driven + bias) - dc, s.w_dry);
            int32_t xf = clamp_i(mul15(driven, 17039), -16 * 32768, 16 * 32768);  // x0.52
            int32_t af = xf < 0 ? -xf : xf, tri = xf;
            if (af > 32768)
            {
                const int32_t k = (af + 32768) >> 16;
                const int32_t m = af - k * 65536;
                tri = xf >= 0 ? m : -m;
                if (k & 1)
                    tri = -tri;
            }
            v += mul12(sat(mul12(tri, 5939)), s.w_fld);  // tanh(tri * 1.45)
        }
        return mul15(sat(v), 15099);  // 0.96 * 0.48
    }

    float RandF()
    {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return (float)((int32_t)(rng_ >> 8) - 8388608) * (1.0f / 8388608.0f);
    }
    int32_t RandQ15()
    {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return (int32_t)(rng_ >> 16) - 32768;
    }

    float sr_ = 44000.0f;
    BlkCoefs k48_ = {}, kUpd_ = {};
    int upd_left_ = 0;  // samples left in the current control-update period
    bool gov_due_ = false;
    Static st_, pending_;
    volatile bool pending_dirty_ = false;
    bool snap_ = true;
    Body body_[NB];
    BodyRun run_[NB] = {};
    int32_t py_[NB] = {};
    int32_t rev_mix_ = 0;
    int32_t kick_ = 0;
    float sag1_[NB] = {}, sag2_[NB] = {}, env_[NB] = {}, choke_[NB] = {};
    float sm_len_[NB] = {}, sm_g_[NB] = {}, sm_c_[NB] = {}, cur_len_[NB] = {}, cur_g_[NB] = {}, cur_c_[NB] = {};
    float sag_lfo_ = 0.0f, sm_rev_ = 0.0f;
    uint32_t rng_ = 1;
    int16_t dl_[NB][kDLen];
};

using Dryads = Coupled<2>;
using Tryads = Coupled<3>;

}  // namespace kc
