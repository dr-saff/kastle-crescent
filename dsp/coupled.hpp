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
/// ceil * sat(u / ceil) on Q23 in one step (avoids two mul15 calls around sat23):
///   u - (4/27 / ceil^2) * u^3, clamped to +-ceil for |u| >= 1.5 * ceil.
/// k3 = (4/27 / ceil^2) in Q15 (< 3500), lim23 = 1.5 * ceil * 256, ceil23 = ceil * 256.
static inline int32_t sat23_ceil(int32_t u, int32_t lim23, int32_t ceil23, int32_t k3)
{
    const int32_t au = u < 0 ? -u : u;
    if (au >= lim23)
        return u < 0 ? -ceil23 : ceil23;
    const int32_t a15 = au >> 8;                                               // < 73728
    const int32_t x2 = (int32_t)(((uint32_t)a15 * (uint32_t)a15) >> 15);       // < 165888
    const int32_t c = (int32_t)(((uint32_t)x2 * (uint32_t)k3) >> 15);          // < 17000
    const int32_t y = au - ((a15 * c) >> 15) * 256;
    return u < 0 ? -y : y;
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
            sag1_[b] = sag2_[b] = env_[b] = choke_[b] = 0;
            py_[b] = 0;
        }
        sag_lfo_ = 0;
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
        const float rail_sag = (tri ? 0.030f : 0.032f) * drv;
        s.rail_sag = q15(rail_sag);
        const float out_pre = 1.0f + (tri ? 3.0f : 3.2f) * drv + (tri ? 5.0f : 5.2f) * drv2;
        const float out_bias = (tri ? 0.32f : 0.34f) * drv;
        float out_fold = ((tri ? 0.16f : 0.18f) * drv + (tri ? 0.62f : 0.65f) * drv2) *
                         (1.0f + (tri ? 0.16f : 0.18f) * m_metal + 0.16f * m_twint);
        out_fold = out_fold > (tri ? 0.90f : 0.92f) ? (tri ? 0.90f : 0.92f) : out_fold;
        const float out_comp = 1.0f / (1.0f + 0.12f * drv);
        const float sag_thr = tri ? 0.30f : 0.34f;
        const float sag_lin = cyc > sag_thr ? clamp_f((cyc - sag_thr) / (1.0f - sag_thr), 0.0f, 1.0f) : 0.0f;
        const float sag_depth = sag_lin * ((tri ? 1.70f : 1.72f) - (tri ? 0.70f : 0.72f) * sag_lin);
        s.sag_depth = q15(sag_depth);
        const float fast_z = cyc > 0.72f ? clamp_f((cyc - 0.72f) / 0.28f, 0.0f, 1.0f) : 0.0f;
        const float lr = tri ? (0.00020f + 0.00050f * fast_z) : (0.00022f + 0.00060f * fast_z);
        s.lfo_c = q15(clamp_f(lr * (float)kUpd, 0.001f, 0.28f));
        const float spd = 1.0f - (tri ? 0.72f : 0.76f) * fast_z;
        const float inv_t1a = 1.0f / (((tri ? 0.020f : 0.018f) + 0.022f * sag_lin) * spd);
        const float inv_t1r = 1.0f / (((tri ? 0.045f : 0.042f) + (tri ? 0.145f : 0.140f) * sag_lin) * spd);
        const float inv_t2a = 1.0f / (((tri ? 0.028f : 0.026f) + (tri ? 0.052f : 0.050f) * sag_lin) * spd);
        const float inv_t2r = 1.0f / (((tri ? 0.065f : 0.060f) + (tri ? 0.230f : 0.220f) * sag_lin) * spd);
        const float dt_upd = (float)kUpd * inv_sr;
        static const float kInvSag2[2] = {1.0f / 0.72f, 1.0f / 1.44f};
        static const float kInvSag3[3] = {1.0f, 1.0f / 1.24f, 1.0f / 0.80f};
        const float xfm_depth = ((tri ? 0.46f : 0.50f) * m_twint + (tri ? 0.20f : 0.22f) * m_metal +
                                 (tri ? 0.12f : 0.14f) * m_reed + (tri ? 0.08f : 0.10f)) *
                                (0.18f + 0.82f * kc) * (0.65f + 0.35f * cyc);
        const float wg_xfm = ((tri ? 0.032f : 0.042f) + (tri ? 0.038f : 0.048f) * m_metal + (tri ? 0.0f : 0.032f) * m_skin +
                              (tri ? 0.022f : 0.026f) * m_reed + 0.014f * m_twint) *
                             kc * kc * (0.65f + 0.35f * cyc);
        s.wg_xfm = q15(wg_xfm);
        const float therm = kc > 0.52f ? (kc - 0.52f) * (tri ? 0.0052f : 0.0055f) * (1.0f + 1.4f * sag_depth) : 0.0f;
        s.rev_tgt = q15(rev_tgt);

        for (int b = 0; b < NB; ++b)
        {
            const float ww = w[b][0], ws = w[b][1], wm = w[b][2], wr = w[b][3], wt = w[b][4];
            const float sgn = b == 1 ? -1.0f : 1.0f;
            float base_r, sv_f, duff_f, wg_lp_f, ret_base_f, sv_k_base_f;
            BodyStatic &bs = s.b[b];
            if (tri)
            {
                static const uint8_t kFwd[3] = {2, 0, 1}, kRev[3] = {1, 2, 0};
                base_r = 0.912f * ww + 0.920f * ws + 0.922f * wm + 0.920f * wr + 0.930f * wt;
                duff_f = 0.02f * ww + 0.30f * ws + 0.06f * wm + 0.02f * wr;
                wg_lp_f = 0.36f * ww + 0.52f * ws + 0.80f * wm + 0.54f * wr + 0.62f * wt;
                ret_base_f = base_r + (0.995f - base_r) * sust_zone;
                sv_k_base_f = 0.090f - 0.078f * sust_zone;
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
                duff_f = (b == 0 ? 0.02f : 0.03f) * ww + (b == 0 ? 0.30f : 0.34f) * ws +
                         (b == 0 ? 0.05f : 0.07f) * wm + 0.02f * wr;
                wg_lp_f = (b == 0 ? 0.38f : 0.34f) * ww + (b == 0 ? 0.54f : 0.48f) * ws +
                          (b == 0 ? 0.78f : 0.82f) * wm + (b == 0 ? 0.56f : 0.52f) * wr + 0.62f * wt;
                ret_base_f = base_r + (0.996f - base_r) * sust_zone;
                sv_k_base_f = (b == 0 ? 0.088f : 0.092f) - (b == 0 ? 0.076f : 0.080f) * sust_zone;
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
            const float duff_g_f = tri ? 0.42f : (b == 0 ? 0.45f : 0.50f);
            const float tlen = clamp_f(sr_ / clamp_f(f[b], 44.0f, 5500.0f) - 1.5f, 4.0f, (float)(kDLen - 6));
            const float tg = TptG(sv_f, inv_sr);
            const float inv_sc = dt_upd * (tri ? kInvSag3[b] : kInvSag2[b & 1]);
            s.c1a[b] = q15(clamp_f(inv_sc * inv_t1a, 0.001f, 0.65f));
            s.c1r[b] = q15(clamp_f(inv_sc * inv_t1r, 0.001f, 0.65f));
            s.c2a[b] = q15(clamp_f(inv_sc * inv_t2a, 0.001f, 0.55f));
            s.c2r[b] = q15(clamp_f(inv_sc * inv_t2r, 0.001f, 0.55f));
            s.target_len[b] = (int32_t)(tlen * 65536.0f);
            s.target_g[b] = (int32_t)(tg * 131072.0f);
            s.duff[b] = q15(duff_f);
            s.duff_g[b] = q15(duff_f * duff_g_f);
            s.wg_lp[b] = q15(wg_lp_f);
            s.ret_base[b] = q15(ret_base_f);
            s.sv_k_base[b] = q15(sv_k_base_f);
            s.w_twint[b] = q15(wt);
            s.c_tgt[b] = q12(c_tgt[b]);
            s.b_gain[b] = q12(b_gain[b]);
            const float sgn_fm = tri ? 1.0f : (b == 0 ? 1.0f : -1.0f);
            s.g_fm_scale[b] = q15(sgn_fm * xfm_depth * (tri ? 0.72f : (b == 0 ? 0.72f : 0.78f)));
            bs.body_bias = q15(sgn * body_bias);
            bs.body_dc = sat(q15(sgn * body_bias));
            bs.therm = q15(sgn * therm);
            bs.therm_sv = q15(sgn * therm * 3.2f);
            // Crescent: reed blends in a half-length read; a body between TWIN-T and a waveguide material runs
            // both and crossfades (mode 2)
            bs.w_reed = wr > 0.005f ? q15(wr) : 0;
            bs.svf_blend = q15(wt);
            bs.mode = wt <= 0.005f ? 0 : (wt >= 0.995f ? 1 : 2);
        }
        s.body_scale = q12(body_drv / 1.35f);
        s.body_norm = q12(1.35f / (1.0f + 0.92f * (body_drv - 1.0f)));
        const float sv_ceil = 1.50f / (1.0f + 0.18f * drv);
        s.sv_ceil23 = (int32_t)(sv_ceil * 32768.0f * 256.0f);
        s.sv_lim23 = (int32_t)(1.5f * sv_ceil * 32768.0f * 256.0f);
        s.sv_k3 = q15((4.0f / 27.0f) / (sv_ceil * sv_ceil));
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
        // the control update runs every kUpd samples (split in two halves in different blocks); its per-sample
        // ramps then continue across the following audio blocks
        size_t off = 0;
        while (off < n)
        {
            if (upd_left_ == 0)
            {
                if (snap_)
                    Governors();  // after a reset / shade change: both halves now
                Ramps();
                upd_left_ = kUpd;
                gov_due_ = true;
            }
            else if (gov_due_ && upd_left_ <= kUpd / 2)
            {
                Governors();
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
    float Env(int b) const { return (float)env_[b] * (1.0f / 32768.0f); }
    float Choke(int b) const { return (float)choke_[b] * (1.0f / 32768.0f); }
    float TargetLen(int b) const { return (float)st_.target_len[b] * (1.0f / 65536.0f); }
    bool IsSvf(int b) const { return st_.b[b].mode == 1; }

private:
    struct BodyStatic
    {
        int32_t f_lp_c = 0, f_hp_c = 0, b_bias = 0, b_dc = 0, b_norm = 32767, b_fold = 0;
        int32_t disp = 0, ext_wg = 0, ext_sv = 0, co_wg = 0, body_bias = 0, body_dc = 0, therm = 0, therm_sv = 0;
        uint8_t fwd = 0, rev = 0;
        int32_t w_reed = 0, svf_blend = 0;  // q15
        uint8_t mode = 0;                   // 0 = waveguide, 1 = TWIN-T SVF, 2 = both, crossfaded
    };
    struct Static
    {
        uint8_t shade = 0;
        BodyStatic b[NB];
        int32_t target_len[NB] = {}, target_g[NB] = {}, duff[NB] = {}, duff_g[NB] = {}, wg_lp[NB] = {};
        int32_t ret_base[NB] = {}, sv_k_base[NB] = {}, w_twint[NB] = {}, c_tgt[NB] = {}, b_gain[NB] = {};
        int32_t g_fm_scale[NB] = {}, c1a[NB] = {}, c1r[NB] = {}, c2a[NB] = {}, c2r[NB] = {};
        int32_t rail_sag = 0, sag_depth = 0, lfo_c = 33, wg_xfm = 0, rev_tgt = 0;
        bool fold_on = false;
        int32_t body_scale = 4096, body_norm = 4096, sv_ceil23 = 49152 * 256, sv_lim23 = 73728 * 256, sv_k3 = 2158;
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

    // Crescent's per-block smoothing constants are for 32-sample blocks: rescaled to `blk` samples, Q15.
    struct BlkCoefs
    {
        int32_t a_len, a_g, a_c, att, rel;
    };
    static void BlockCoefs(int blk, BlkCoefs &k)
    {
        using coupled_detail::q15;
        const float r = (float)blk / 32.0f;
        auto per_blk = [r](float a32) { return q15(1.0f - std::pow(1.0f - a32, r)); };
        k.a_len = per_blk(0.48f);
        k.a_g = per_blk(0.60f);
        k.a_c = per_blk(0.384f);
        k.att = per_blk(0.55f);
        k.rel = per_blk(NB == 3 ? 0.052f : 0.055f);
    }

    // Crescent dryad_run_blocks, per kUpd: sag governors, smoothing, per-body ramps (pure integer, RAM)
    KC_FASTCODE void Governors()
    {
        using namespace coupled_detail;
        const bool tri = NB == 3;
        const Static &s = st_;
        if (snap_)
            Snap();
        const int32_t a_len = kUpd_.a_len, a_g = kUpd_.a_g, a_c = kUpd_.a_c;
        if (tri)
        {
            sm_rev_ += ((s.rev_tgt - sm_rev_) * a_c) >> 15;
            rev_mix_ = (sm_rev_ * 18022) >> 15;  // * 0.55
        }
        {
            const int32_t nb = (RandQ15() * (tri ? 15729 : 16384)) >> 15;  // * 0.48 / 0.50
            sag_lfo_ += ((nb - sag_lfo_) * s.lfo_c) >> 15;
        }
        const int32_t avg_env = tri ? (((env_[0] + env_[1] + env_[NB - 1]) * 10923) >> 15) : 0;  // / 3
#ifdef __GNUC__
#pragma GCC unroll 1
#endif
        for (int b = 0; b < NB; ++b)
        {
            const int32_t e_drv = tri ? ((22282 * avg_env + 10486 * env_[b]) >> 15)
                                      : ((20316 * env_[b] + 12452 * env_[b ^ 1]) >> 15);
            const int32_t led = clamp_i(((e_drv - (tri ? 3604 : 3277)) * (tri ? 18842 : 19661)) >> 12, 0, 32768);
            sm_len_[b] += mul15(s.target_len[b] - sm_len_[b], a_len);
            sm_g_[b] += mul15(s.target_g[b] - sm_g_[b], a_g);
            sm_c_[b] += ((s.c_tgt[b] - sm_c_[b]) * a_c) >> 15;
            sag1_[b] += ((led - sag1_[b]) * (led > sag1_[b] ? s.c1a[b] : s.c1r[b])) >> 15;
            sag2_[b] += ((sag1_[b] - sag2_[b]) * (sag1_[b] > sag2_[b] ? s.c2a[b] : s.c2r[b])) >> 15;
            const int32_t t = clamp_i(((sag2_[b] * (tri ? 7578 : 7782)) >> 12) - (tri ? 1638 : 1311), 0, 32768);
            choke_[b] = clamp_i(((t >> 1) * s.sag_depth) >> 14, 0, 32768);
        }
    }

    inline void Snap()
    {
        using coupled_detail::mul12;
        for (int b = 0; b < NB; ++b)
        {
            sm_len_[b] = cur_len_[b] = st_.target_len[b];
            sm_g_[b] = cur_g_[b] = st_.target_g[b];
            sm_c_[b] = st_.c_tgt[b];
            cur_c_[b] = mul12(st_.c_tgt[b], st_.b_gain[b]);
        }
        sm_rev_ = st_.rev_tgt;
        snap_ = false;
    }

    KC_FASTCODE void Ramps()
    {
        using namespace coupled_detail;
        const bool tri = NB == 3;
        const Static &s = st_;
        if (snap_)
            Snap();
        // 0.45 * kUpd samples in Q16; division by kUpd (96) is * 683 >> 16
        constexpr int32_t kMaxDlen = (int32_t)(0.45f * kUpd * 65536.0f);
#ifdef __GNUC__
#pragma GCC unroll 1
#endif
        for (int b = 0; b < NB; ++b)
        {
            const int src = tri ? b : (b ^ 1);
            const int32_t sgn = tri ? 1 : (b == 0 ? 1 : -1);
            const int32_t ch = choke_[b], ch_s = choke_[src];
            const int32_t eb = env_[b] < 37683 ? env_[b] : 37683;  // <= 1.15, Q15
            const int32_t eb2 = (int32_t)(((uint32_t)eb * (uint32_t)eb) >> 15);
            const int32_t len_mod = 32768 - ((s.duff[b] * eb2) >> 15) + ((s.rail_sag * eb) >> 15) +
                                    (((tri ? 721 : 918) * ch) >> 15);
            const int32_t len_tgt = mul15(sm_len_[b], len_mod);
            const int32_t len_end = cur_len_[b] + clamp_i(len_tgt - cur_len_[b], -kMaxDlen, kMaxDlen);

            const int32_t c_raw = (sm_c_[src] * (32768 - (((tri ? 31130 : 31457) * ch_s) >> 15))) >> 15;
            const int32_t lfo_s = (s.sag_depth * sag_lfo_) >> 15;
            const int32_t lfo_m = 32768 + (((tri ? 3932 : -sgn * 4915) * lfo_s) >> 15);
            const int32_t c_end = mul12((c_raw * lfo_m) >> 15, s.b_gain[b]);
            const int32_t c_mag = c_raw < 0 ? -c_raw : c_raw;  // Q12

            const int32_t g_mod = 32768 + ((s.duff_g[b] * eb) >> 15) - ((s.rail_sag * eb) >> 15) -
                                  (((tri ? 918 : 1049) * ch) >> 15);
            const int32_t g_end = mul15(sm_g_[b], g_mod);

            BodyRun &br = run_[b];
            br.len_q16 = cur_len_[b];
            br.d_len_q16 = (((len_end - cur_len_[b]) >> 4) * 683) >> 12;  // / 96
            int32_t len_fm = mul15(sm_len_[b], s.wg_xfm);
            const int32_t max_fm = (tri ? 8 : 10) << 16;
            if (len_fm > max_fm)
                len_fm = max_fm;
            br.len_fm_q16 = sgn > 0 ? len_fm : -len_fm;
            br.g = cur_g_[b];
            br.d_g = ((g_end - cur_g_[b]) * 683) >> 16;  // / 96
            // g_fm = 4 * sm_g (Q17 -> Q15) * g_fm_scale (Q15) = sm_g * g_fm_scale >> 15
            br.g_fm = mul15(sm_g_[b], s.g_fm_scale[b]);
            br.c = cur_c_[b];
            br.d_c = ((c_end - cur_c_[b]) * 683) >> 16;  // / 96
            br.ret = s.ret_base[b] - (((tri ? 7209 : 8192) * ch) >> 15);
            const int32_t sv_k = s.sv_k_base[b] + (((tri ? 14418 : 15073) * ch) >> 15);
            br.sv_k = sv_k;
            br.lp_eff = (s.wg_lp[b] * (32768 - (((tri ? 13107 : 14746) * ch) >> 15))) >> 15;
            // c_mag is Q12 (0.22 = 901); self_g = w_twint * (c_mag - 0.22) * (0.82 / 0.85), Q15
            br.self_g = (s.w_twint[b] > 1638 && c_mag > 901)
                            ? (((s.w_twint[b] * (c_mag - 901)) >> 12) * (tri ? 26870 : 27853)) >> 15
                            : 0;
            br.sv_cg = (tri ? 13763 : 15073) + (((tri ? 19661 : 20316) * sv_k) >> 15);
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
                // |py_| <= 65534, |rev_mix_| <= 18022 -> single-cycle MULS
                const int32_t raw_fb = NB == 3 ? y_fwd + ((py_[bs.rev] * rev_mix_) >> 15) : y_fwd;
                // bridge: loop tilt (LP then HP), drive, bias, fold
                br.c += br.d_c;
                bd.f_lp += mul15(raw_fb - bd.f_lp, bs.f_lp_c);
                const int32_t hp = mul15(bd.f_hp_y + bd.f_lp - bd.f_hp_x, bs.f_hp_c);
                bd.f_hp_x = bd.f_lp;
                bd.f_hp_y = hp;
                int32_t co = ((sat(mul12(clamp_i(hp, -(1 << 20), 1 << 20), br.c) + bs.b_bias) - bs.b_dc) * bs.b_norm) >> 15;
                if (bs.b_fold > 65)
                {
                    const int32_t co2 = (co * co) >> 15;
                    const int32_t cf3 = (((co * (32768 - 2 * co2 > 32767 ? 32767 : 32768 - 2 * co2)) >> 15) * 47514) >> 15;  // *1.45
                    co += (((cf3 - co) >> 1) * bs.b_fold) >> 14;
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
                        rd += (((-rd - rd_h) >> 1) * bs.w_reed) >> 14;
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
                    int32_t wr_raw = mul15(sig, br.ret) + ((ext[b] * bs.ext_wg) >> 15) + ((co * bs.co_wg) >> 15);
                    if (bs.therm)
                        wr_raw += (noise * bs.therm) >> 15;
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
                    // a1 = 1 / den (q15) by one Newton step from the previous sample's value (unsigned: den * a1 <= 2.33e9)
                    int32_t a1 = bd.a1;
                    const int32_t e = (int32_t)(((uint32_t)den * (uint32_t)a1) >> 15);
                    a1 = (a1 * (65536 - e)) >> 15;
                    a1 = a1 > 32767 ? 32767 : (a1 < 8192 ? 8192 : a1);
                    bd.a1 = a1;
                    const int32_t a2 = (int32_t)(((uint32_t)g * (uint32_t)a1) >> 15);
                    int32_t ex = ((ext[b] * bs.ext_sv) >> 12) + ((co * br.sv_cg) >> 15) + ((y_wg * 6554) >> 15);
                    if (bs.therm_sv)
                        ex += (noise * bs.therm_sv) >> 15;
                    const int32_t ic1 = bd.ic1, ic2 = bd.ic2;
                    if (br.self_g)
                        ex += (sat(((ic1 >> 8) * 29491) >> 14) * br.self_g) >> 15;  // tanh(ic1 * 1.8)
                    const int32_t v3 = clamp_i(ex, -(1 << 17), 1 << 17) * 256 - ic2;
                    const int32_t v1 = mul15(ic1, a1) + mul17(v3, a2);
                    const int32_t v2 = ic2 + mul17(v1, g);
                    bd.ic1 = sat23_ceil(2 * v1 - ic1, s.sv_lim23, s.sv_ceil23, s.sv_k3);
                    bd.ic2 = sat23_ceil(2 * v2 - ic2, s.sv_lim23, s.sv_ceil23, s.sv_k3);
                    y_sv = (((v1 >> 8) * 4506) >> 12) + (((v2 >> 8) * 13763) >> 15);  // 1.10 v1 + 0.42 v2
                }
                const int32_t y = bs.mode == 0 ? y_wg : (bs.mode == 1 ? y_sv : y_wg + ((((y_sv - y_wg) >> 1) * bs.svf_blend) >> 14));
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
        // body envelope followers (pure integer, Q15; for blk == 48, / 48 is * 1365 >> 16)
        const int32_t att = k48_.att, rel = k48_.rel;
        for (int b = 0; b < NB; ++b)
        {
            const int32_t avg = blk == (size_t)kBlk ? (int32_t)(((uint32_t)(sum_e[b] >> 1) * 1365u) >> 15)
                                                    : (sum_e[b] / (int32_t)(blk ? blk : 1));
            env_[b] += ((avg - env_[b]) * (avg > env_[b] ? att : rel)) >> 15;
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
            v = ((sat(driven + bias) - dc) * s.w_plain) >> 12;
        else
        {
            v = ((sat(driven + bias) - dc) * s.w_dry) >> 12;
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
            v += (sat((tri * 5939) >> 12) * s.w_fld) >> 12;  // tanh(tri * 1.45)
        }
        return (sat(v) * 15099) >> 15;  // 0.96 * 0.48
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
    int32_t sag1_[NB] = {}, sag2_[NB] = {}, env_[NB] = {}, choke_[NB] = {};
    int32_t sm_len_[NB] = {}, sm_g_[NB] = {}, sm_c_[NB] = {}, cur_len_[NB] = {}, cur_g_[NB] = {}, cur_c_[NB] = {};
    int32_t sag_lfo_ = 0, sm_rev_ = 0;
    uint32_t rng_ = 1;
    int16_t dl_[NB][kDLen];
};

using Dryads = Coupled<2>;
using Tryads = Coupled<3>;

}  // namespace kc
