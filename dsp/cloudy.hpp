// SPDX-License-Identifier: MIT
// Kastle Crescent — CLOUDY: fixed-point rewrite of Crescent's Cloudy modes (Crescent `crescent/cloudy_wrap.cc` and
// `crescent/fx.c` FX_GRAIN_CLOUD, themselves homages to Mutable Instruments Clouds). New code written from the design;
// no Crescent or MI source is copied.
//
// Shades (docs/UI.md): GRANULAR, GRANULAR LO-FI, STRETCH, STRETCH LO-FI, LOOP DLY, LOOP DLY LO-FI.
//   GRANULAR  the Beady grain engine in Cloudy mode (POSITION / DENSITY / SIZE / TEXTURE, Y = pan spread)
//   STRETCH   WSOLA time stretch: two overlapping windows aligned by a sign-bit cross-correlator (Clouds' Correlator)
//   LOOP DLY  a smoothed (tape-like) delay; frozen, it loops a slice of the buffer with a crossfaded loop point
// HI-FI = 16-bit buffer (1.49 s), LO-FI = 2:1 sample-hold + 8-bit u-law buffer (2.98 s).
//
// Controls (0..1 floats): time (POSITION / delay TIME, hybrid sync/free law in LOOP DLY), feedback (DENSITY in
// GRANULAR), size, texture (X: LP <- flat -> HP over the lower 3/4, diffuser over the top 1/4), stereo (Y: spread).
//
// RP2040 notes: the per-sample path is integer only. PITCH is dropped on the Kastle, so the WSOLA windows and the
// frozen loop read whole samples (no interpolation); only the moving delay read uses a 4-point Hermite.
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "beady.hpp"

namespace kc
{

namespace cloudy_detail
{
using beady_detail::clamp_f;
using beady_detail::clamp_i;
using beady_detail::soft_clip_q15;

// Topology-preserving-transform state-variable filter, 32-bit only (mantissa + shift, stable up to Nyquist).
struct Svf
{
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
            float scale = 32768.0f;
            while (sh < 20 && c * (scale * 2.0f) < 65536.0f)
                ++sh, scale *= 2.0f;
            float m = c * scale;
            k.m = (uint16_t)(m > 65535.0f ? 65535.0f : m + 0.5f);
            k.sh = (uint8_t)sh;
            return k;
        }
        inline int32_t Mul(int32_t x) const
        {
            const int32_t hi = (x >> 15) * (int32_t)m;
            const int32_t lo = (int32_t)(((uint32_t)(x & 0x7FFF) * (uint32_t)m) >> 15);
            return (hi + lo) >> sh;
        }
    };
    Coef a1, a2, a3;
    int32_t k = 0;  // Q15 (<= 2.0 -> <= 65536)
    int32_t ic1[2] = {0, 0}, ic2[2] = {0, 0};

    /// f = cutoff / sample rate (< 0.5), q = resonance (>= 0.5)
    void Set(float f, float q)
    {
        float g = std::tan(3.14159265f * f);
        float kk = 1.0f / q;
        float A1 = 1.0f / (1.0f + g * (g + kk));
        a1 = Coef::From(A1);
        a2 = Coef::From(g * A1);
        a3 = Coef::From(g * g * A1);
        k = (int32_t)(kk * 32768.0f);
    }
    void Reset() { ic1[0] = ic1[1] = ic2[0] = ic2[1] = 0; }

    // x in q15 audio units; states keep 4 extra fraction bits (bounded to < 2^26 so Coef::Mul can't overflow)
    template <bool kHighPass>
    inline int32_t Process(int ch, int32_t x)
    {
        const int32_t x4 = x * 16;
        const int32_t v3 = x4 - ic2[ch];
        const int32_t v1 = a1.Mul(ic1[ch]) + a2.Mul(v3);
        const int32_t v2 = ic2[ch] + a2.Mul(ic1[ch]) + a3.Mul(v3);
        ic1[ch] = clamp_i(2 * v1 - ic1[ch], -(1 << 24), 1 << 24);
        ic2[ch] = clamp_i(2 * v2 - ic2[ch], -(1 << 24), 1 << 24);
        if (kHighPass)
        {
            const int32_t kv1 = (v1 >> 15) * k + (((v1 & 0x7FFF) * k) >> 15);
            return (x4 - kv1 - v2) >> 4;
        }
        return v2 >> 4;
    }
};

// Clouds' stereo diffuser topology: 4 allpasses per side (g = 0.625), int16 delay lines.
class Diffuser
{
public:
    void Clear()
    {
        std::memset(mem_, 0, sizeof(mem_));
        std::memset(pos_, 0, sizeof(pos_));
    }
    // amount q15
    inline void Process(int32_t &l, int32_t &r, int32_t amount)
    {
        l += ((Chain(0, l) - l) * amount) >> 15;
        r += ((Chain(4, r) - r) * amount) >> 15;
    }

private:
    static constexpr uint16_t kLen[8] = {126, 180, 269, 444, 151, 205, 245, 405};
    static constexpr uint16_t kOfs[8] = {0, 126, 306, 575, 1019, 1170, 1375, 1620};
    static constexpr int kTotal = 2025;

    inline int32_t Chain(int first, int32_t x)
    {
        for (int i = first; i < first + 4; ++i)
        {
            int16_t *line = mem_ + kOfs[i];
            uint16_t p = pos_[i];
            int32_t d = line[p];
            int32_t w = clamp_i(x + ((d * 20480) >> 15), -32767, 32767);  // 0.625
            line[p] = (int16_t)w;
            x = d - ((w * 20480) >> 15);
            pos_[i] = (uint16_t)(p + 1 >= kLen[i] ? 0 : p + 1);
        }
        return x;
    }

    int16_t mem_[kTotal];
    uint16_t pos_[8];
};

// Clouds' sign-bit cross-correlator (one bit per sample, XNOR + popcount)
class Correlator
{
public:
    void StartSearch(int32_t size, int32_t offset, int32_t increment)
    {
        offset_ = offset;
        increment_ = increment;
        best_score_ = 0;
        best_match_ = 0;
        candidate_ = 0;
        size_ = size;
        done_ = size <= 0;
    }
    inline int32_t best_match() const { return offset_ + ((best_match_ * (increment_ >> 4)) >> 12); }
    inline bool done() const { return done_; }
    uint32_t *source() { return src_; }
    uint32_t *destination() { return dst_; }

    /// Evaluates candidates until about `word_budget` 32-bit words have been compared (bounded CPU per block).
    void EvaluateSomeCandidates(int32_t word_budget)
    {
        const int32_t words = size_ >> 5;
        do
            EvaluateNextCandidate();
        while (!done_ && (word_budget -= words + 2) > 0);
    }

    void EvaluateNextCandidate()
    {
        if (done_)
            return;
        const uint32_t words = (uint32_t)size_ >> 5;
        const uint32_t ow = (uint32_t)candidate_ >> 5, ob = (uint32_t)candidate_ & 31u;
        const uint32_t *d = &dst_[ow];
        uint32_t xcorr = 0;
        for (uint32_t i = 0; i < words; ++i)
        {
            uint32_t db = ob ? ((d[i] << ob) | (d[i + 1] >> (32u - ob))) : d[i];
            uint32_t c = ~(src_[i] ^ db);
            c = c - ((c >> 1) & 0x55555555u);
            c = (c & 0x33333333u) + ((c >> 2) & 0x33333333u);
            xcorr += (((c + (c >> 4)) & 0x0F0F0F0Fu) * 0x01010101u) >> 24;
        }
        if (xcorr > best_score_)
        {
            best_match_ = candidate_;
            best_score_ = xcorr;
        }
        ++candidate_;
        done_ = candidate_ >= size_;
    }

    static constexpr int kSrcWords = 40, kDstWords = 80;

private:
    uint32_t src_[kSrcWords] = {};
    uint32_t dst_[kDstWords + 1] = {};
    int32_t offset_ = 0, increment_ = 65536, size_ = 0, candidate_ = 0, best_match_ = 0;
    uint32_t best_score_ = 0;
    bool done_ = true;
};
}  // namespace cloudy_detail

class Cloudy
{
public:
    enum Mode : uint8_t
    {
        GRANULAR = 0,
        STRETCH = 1,
        LOOP = 2,
        MODE_COUNT = 3
    };
    static constexpr uint8_t kShades = 6;  // mode * 2 + lofi
    static constexpr uint32_t kBufBytes = Beady::kBufBytes;
    static constexpr uint32_t kClearChunk = 4096;
    static constexpr int32_t kLoopXfade = 64;   // Clouds kCrossfadeDuration
    static constexpr int32_t kTail = 256;       // Clouds kCrossFadeSize (freeze -> record crossfade)
    static constexpr int32_t kMaxWsola = 1024;  // Clouds kMaxWSOLASize

    struct Controls
    {
        float time = 0.5f;
        float feedback = 0.0f;
        float size = 0.5f;
        float texture = 0.5f;
        float stereo = 0.5f;
        uint8_t shade = 0;
        float beat_s = 0.5f;  // one beat (Kastle clock period) for LOOP DLY's synced times
        float pitch_st = 0.0f;  // PITCH, semitones -24..24 (GRANULAR and STRETCH; LOOP DLY has no pitch shifter)
    };

    static Mode ShadeMode(uint8_t shade) { return (Mode)((shade < kShades ? shade : 0) >> 1); }
    static bool ShadeLofi(uint8_t shade) { return (shade < kShades ? shade : 0) & 1; }

    /// @param mem at least kBufBytes bytes, 4-byte aligned (shared audio pool)
    void Init(void *mem, float sample_rate)
    {
        sr_ = sample_rate;
        b16_ = static_cast<int16_t *>(mem);
        b8_ = static_cast<int8_t *>(mem);
        for (int i = 0; i < 512; ++i)
        {
            float ax = (float)i / 511.0f;
            float y = (ax * 16.0f) / (1.0f + 15.0f * ax);
            int q = (int)(y * 127.0f + 0.5f);
            ulaw_enc_[i] = (int8_t)(q > 127 ? 127 : q);
        }
        grain_.Init(mem, sample_rate);  // also zeroes the pool
        mode_ = GRANULAR;
        lofi_ = false;
        clear_pos_ = kBufBytes;
        ResetState();
        SetControls(Controls{});
        ApplyPending();
    }

    /// Control-rate update (UI loop). Returns false if the previous update hasn't been consumed: retry next loop.
    bool SetControls(const Controls &c)
    {
        using namespace cloudy_detail;
        if (pending_dirty_)
            return false;
        Params p;
        p.mode = ShadeMode(c.shade);
        p.lofi = ShadeLofi(c.shade);
        const float t = clamp_f(c.time, 0.0f, 1.0f);
        const float fbk = clamp_f(c.feedback, 0.0f, 1.0f);
        const float sz = clamp_f(c.size, 0.0f, 1.0f);
        const float tex = clamp_f(c.texture, 0.0f, 1.0f);
        const float st = clamp_f(c.stereo, 0.0f, 1.0f);

        if (p.mode == GRANULAR)
        {
            Beady::Controls g;
            g.cloud = true;
            g.time = t;
            g.density = fbk;
            g.size = sz;
            g.shape = tex;
            g.stereo = st;
            g.pitch_st = c.pitch_st;
            g.feedback = 0.0f;  // Crescent's Cloudy FB default (FEEDBACK is DENSITY here)
            g.quality = p.lofi ? Beady::SCORCH : Beady::COLD;
            g.beat_s = c.beat_s;
            if (!grain_.SetControls(g))
                return false;
        }

        // Shared tone / diffuser (Crescent apply_tone_and_diffuser)
        const float fb = fbk * (p.mode == LOOP ? 0.94f : 0.92f);
        float diff = tex > 0.75f ? (tex - 0.75f) * 4.0f : 0.0f;
        p.diff_q15 = (int32_t)(clamp_f(diff, 0.0f, 1.0f) * 0.85f * 32767.0f);
        const float cutoff = tex < 0.75f ? tex * (4.0f / 3.0f) : 0.5f;
        p.lp_on = cutoff < 0.495f;
        p.hp_on = cutoff > 0.505f;
        if (p.lp_on)
        {
            float f = clamp_f(0.5f * std::exp2((cutoff - 0.5f) * 16.0f), 0.002f, 0.47f);
            p.lp.Set(f, 1.0f + 2.2f * (1.0f - fb) * (0.5f - f));
        }
        if (p.hp_on)
            p.hp.Set(clamp_f(0.25f * std::exp2((cutoff - 1.0f) * 16.0f), 0.0005f, 0.45f), 1.0f);

        // Feedback (STRETCH / LOOP): HP-filtered output re-injected through a soft limiter
        p.fb_q15 = (int32_t)(fb * 32767.0f);
        float hp_hz = 25.0f + 90.0f * fb * fb;
        p.fb_hp_c_q15 = (int32_t)(2.0f * 3.14159265f * hp_hz / sr_ * 32768.0f);

        // Stereo spread (STRETCH / LOOP): the right channel reads up to 15 ms behind the left
        p.spread = (int32_t)(st * st * 0.015f * sr_);

        // STRETCH window size from SIZE (Clouds: 2^((size - 1) * 4) * 1024, 256..1024)
        p.ws_target = clamp_i((int32_t)(std::exp2((sz - 1.0f) * 4.0f) * (float)kMaxWsola), 256, kMaxWsola);
        p.position_q16 = (int32_t)(t * 65535.0f);
        // STRETCH PITCH: each window reads the source at this ratio (Clouds' WSOLA pitch); +-24 st
        p.ratio_q16 = (int32_t)(std::exp2(clamp_f(c.pitch_st, -24.0f, 24.0f) / 12.0f) * 65536.0f);

        // LOOP DLY
        const int32_t cap = (int32_t)Capacity(p.lofi);
        const int32_t max_delay = cap - kLoopXfade - 8;
        const float max_s = (float)max_delay / sr_;
        float pos = clamp_f(HybridTime(t, c.beat_s, 0.015f, max_s) / max_s, 0.0f, 1.0f);
        p.delay_q12 = (int32_t)(clamp_f(pos * (float)max_delay, 4.0f, (float)max_delay) * 4096.0f);
        float lp = t * (float)max_delay * 15.0f / 16.0f + (float)kLoopXfade;
        float ld = (0.01f + 0.99f * sz * sz * sz) * (float)max_delay;
        if (lp + ld >= (float)max_delay)
            lp = (float)max_delay - ld;
        p.loop_point = (int32_t)lp;
        p.loop_dur = (int32_t)ld < kLoopXfade * 2 ? kLoopXfade * 2 : (int32_t)ld;

        pending_ = p;
        std::atomic_signal_fence(std::memory_order_release);
        pending_dirty_ = true;
        return true;
    }

    /// Audio thread: adopt the latest controls (once per block, before Process()).
    void ApplyPending()
    {
        if (pending_dirty_)
        {
            std::atomic_signal_fence(std::memory_order_acquire);
            const bool changed = pending_.mode != p_.mode || pending_.lofi != p_.lofi || !params_valid_;
            // keep filter states across coefficient updates
            const cloudy_detail::Svf lp = p_.lp, hp = p_.hp;
            p_ = pending_;
            std::atomic_signal_fence(std::memory_order_release);
            pending_dirty_ = false;
            CopyState(p_.lp, lp);
            CopyState(p_.hp, hp);
            params_valid_ = true;
            if (changed)
            {
                mode_ = p_.mode;
                lofi_ = p_.lofi;
                ResetState();
                if (mode_ == GRANULAR)
                {
                    grain_.ApplyPending();
                    grain_.Clear();
                }
                else
                {
                    clear_pos_ = 0;
                    ws_ = p_.ws_target;
                }
            }
        }
        if (mode_ == GRANULAR)
            grain_.ApplyPending();
    }

    /// RESET input: erase the buffer.
    void Clear()
    {
        if (mode_ == GRANULAR)
            grain_.Clear();
        else
        {
            ResetState();
            clear_pos_ = 0;
        }
    }

    void ClockTick() { grain_.ClockTick(); }

    void SetFreeze(bool f)
    {
        freeze_ = f;
        grain_.SetFreeze(f);
    }

    KC_FASTCODE void Process(const int16_t *in_l, const int16_t *in_r, int16_t *out_l, int16_t *out_r, size_t n)
    {
        using namespace cloudy_detail;
        if (mode_ == GRANULAR)
        {
            grain_.Process(in_l, in_r, out_l, out_r, n);
            if (p_.diff_q15 > 160)
            {
                for (size_t i = 0; i < n; ++i)
                {
                    int32_t l = out_l[i], r = out_r[i];
                    diffuser_.Process(l, r, p_.diff_q15);
                    out_l[i] = (int16_t)clamp_i(l, -32767, 32767);
                    out_r[i] = (int16_t)clamp_i(r, -32767, 32767);
                }
            }
            return;
        }
        if (clear_pos_ < kBufBytes)
        {
            std::memset(reinterpret_cast<uint8_t *>(b16_) + clear_pos_, 0, kClearChunk);
            clear_pos_ += kClearChunk;
            for (size_t i = 0; i < n; ++i)
                out_l[i] = out_r[i] = 0;
            return;
        }

        // Block-rate: freeze smoothing (~50 ms), effective feedback gain, freeze edges
        {
            int32_t tgt = freeze_ ? 32767 : 0;
            freeze_lp_ += ((tgt - freeze_lp_) * (int32_t)(n * 15)) >> 15;  // ~0.015 per 32 samples (Crescent)
            if (freeze_ != was_frozen_)
            {
                if (freeze_)
                {
                    tail_n_ = 0;
                    loop_phase_ = 0;
                    loop_tail_start_ = mode_ == LOOP ? (cur_delay_q12_ >> 12) : 0;
                    loop_tail_n_ = kLoopXfade;
                    loop_started_ = false;
                }
                else
                {
                    xf_len_ = xf_left_ = tail_n_;
                    xf_inv_q15_ = xf_len_ > 0 ? (32768 / xf_len_) : 0;
                }
                was_frozen_ = freeze_;
            }
        }
        const int32_t fb_gain = (p_.fb_q15 * (32767 - freeze_lp_)) >> 15;
        const bool fb_on = fb_gain > 66;

        for (size_t si = 0; si < n; ++si)
        {
            int32_t x = ((int32_t)in_l[si] + (int32_t)in_r[si]) >> 1;
            // feedback: one-pole HP on the last output, soft-limited injection
            {
                int32_t fbs = (fb_l_ + fb_r_) >> 1;
                fb_hp_ += ((fbs * 256 - fb_hp_) >> 8) * p_.fb_hp_c_q15 >> 7;  // Q8 state
                int32_t h = fbs - (fb_hp_ >> 8);
                if (fb_on)
                {
                    int32_t drive = (fb_gain * 45875) >> 15;  // 1.4 * gain
                    int32_t sat = soft_clip_q15(((h * drive) >> 15) + x);
                    x += ((sat - x) * fb_gain) >> 15;
                }
            }
            Write(x);

            int32_t l, r;
            if (mode_ == STRETCH)
                StretchSample(l, r);
            else
                LoopSample(l, r);

            if (p_.diff_q15 > 160)
                diffuser_.Process(l, r, p_.diff_q15);
            if (p_.lp_on)
            {
                l = p_.lp.Process<false>(0, l);
                r = p_.lp.Process<false>(1, r);
            }
            if (p_.hp_on)
            {
                l = p_.hp.Process<true>(0, l);
                r = p_.hp.Process<true>(1, r);
            }
            // output soft limit (x1.15), also the feedback source
            l = soft_clip_q15(clamp_i((l * 37683) >> 15, -81920, 81920));
            r = soft_clip_q15(clamp_i((r * 37683) >> 15, -81920, 81920));
            fb_l_ = l;
            fb_r_ = r;
            out_l[si] = (int16_t)l;
            out_r[si] = (int16_t)r;
        }

        if (mode_ == STRETCH)
        {
            // a window scheduled this block armed a new search: load it, then do bounded work. The budget keeps the
            // worst block well inside the audio deadline (an unbounded search overran it at long windows, which
            // starved the UI loop and dropped audio); an unfinished search keeps its best match so far (as Clouds).
            LoadCorrelator();
            if (!corr_.done())
                corr_.EvaluateSomeCandidates(kCorrWordsPerBlock * (int32_t)n / 48);
        }
    }

    // --- introspection for tests / UI ---
    Mode mode() const { return mode_; }
    bool lofi() const { return lofi_; }
    bool Clearing() const { return mode_ == GRANULAR ? grain_.Clearing() : clear_pos_ < kBufBytes; }
    static uint32_t Capacity(bool lofi) { return lofi ? kBufBytes : kBufBytes / 2; }
    int32_t WindowSize() const { return ws_; }
    const Beady &grain() const { return grain_; }

    /// Crescent's mirrored hybrid TIME law: CCW half = synced note values (longest at CCW), CW half = free time.
    static float HybridTime(float k, float beat_s, float min_s, float max_s)
    {
        static const float kQn[11] = {0.125f, 0.16667f, 0.25f, 0.33333f, 0.375f, 0.5f,
                                      0.66667f, 0.75f, 1.0f, 1.5f, 2.0f};
        if (k < 0.495f)
        {
            int i = (int)((1.0f - cloudy_detail::clamp_f(k / 0.49f, 0.0f, 1.0f)) * 10.0f + 0.5f);
            i = i < 0 ? 0 : (i > 10 ? 10 : i);
            return cloudy_detail::clamp_f(kQn[i] * beat_s, 0.002f, max_s);
        }
        float u = cloudy_detail::clamp_f((k - 0.5f) * 2.0f, 0.0f, 1.0f);
        return min_s * std::exp2(u * std::log2(max_s / min_s));
    }

private:
    struct Params
    {
        Mode mode = GRANULAR;
        bool lofi = false;
        bool lp_on = false, hp_on = false;
        int32_t diff_q15 = 0;
        cloudy_detail::Svf lp, hp;
        int32_t fb_q15 = 0, fb_hp_c_q15 = 120;
        int32_t spread = 0;
        int32_t ws_target = 512;
        int32_t ratio_q16 = 65536;  // STRETCH pitch: source samples per output sample
        int32_t position_q16 = 32768;
        int32_t delay_q12 = 4 << 12;
        int32_t loop_point = kLoopXfade, loop_dur = 4096;
    };

    struct Window
    {
        int32_t first = 0;   // absolute buffer index (wrapped by the mask)
        int32_t pi = 0;      // sample counter
        int32_t ep = 0;      // envelope phase, Q20 (0 .. 2.0)
        uint32_t rp = 0;     // source read offset from `first`, Q16 (advances by the pitch ratio)
        int32_t ratio = 65536;
        int32_t step = 0;    // Q20 per sample
        bool done = true, half = false, regenerated = false;
    };

    static void CopyState(cloudy_detail::Svf &dst, const cloudy_detail::Svf &src)
    {
        dst.ic1[0] = src.ic1[0], dst.ic1[1] = src.ic1[1], dst.ic2[0] = src.ic2[0], dst.ic2[1] = src.ic2[1];
    }

    void ResetState()
    {
        mask_ = Capacity(lofi_) - 1;
        wp_ = 0;
        sh_ = 0;
        sh_phase_ = 0;
        fb_l_ = fb_r_ = fb_hp_ = 0;
        freeze_lp_ = freeze_ ? 32767 : 0;
        was_frozen_ = freeze_;
        tail_n_ = xf_left_ = xf_len_ = 0;
        diffuser_.Clear();
        p_.lp.Reset();
        p_.hp.Reset();
        win_[0] = win_[1] = Window{};
        corr_loaded_ = true;
        search_src_ = search_tgt_ = 0;
        cur_delay_q12_ = p_.delay_q12;
        loop_phase_ = 0;
        loop_point_ = p_.loop_point;
        loop_dur_ = p_.loop_dur;
        loop_tail_start_ = 0;
        loop_tail_n_ = 0;
        loop_started_ = false;
    }

    // --- buffer ---
    inline int32_t Rd(int32_t idx) const
    {
        uint32_t i = (uint32_t)idx & mask_;
        if (lofi_)
        {
            int8_t q = b8_[i];
            int32_t v = beady_detail::kUlawDec[(q < 0 ? -q : q) & 127];
            return q < 0 ? -v : v;
        }
        return b16_[i];
    }

    inline void Write(int32_t x)
    {
        using namespace cloudy_detail;
        x = clamp_i(x, -32767, 32767);
        if (freeze_)
        {
            // keep recording the continuation, to crossfade with when recording resumes
            if (tail_n_ < kTail)
                tail_[tail_n_++] = (int16_t)x;
            return;
        }
        if (xf_left_ > 0)
        {
            int32_t g = xf_left_ * xf_inv_q15_;
            if (g > 32767)
                g = 32767;
            x += ((tail_[xf_len_ - xf_left_] - x) * g) >> 15;
            --xf_left_;
        }
        if (lofi_)
        {
            // Clouds-style LO-FI: 2:1 sample-hold into an 8-bit u-law buffer
            if ((sh_phase_ ^= 1) != 0)
                sh_ = x;
            int32_t ax = sh_ < 0 ? -sh_ : sh_;
            int8_t e = ulaw_enc_[ax >> 6];
            b8_[wp_] = (int8_t)(sh_ < 0 ? -e : e);
        }
        else
            b16_[wp_] = (int16_t)x;
        wp_ = (wp_ + 1) & mask_;
    }

    // --- STRETCH (WSOLA) ---
    inline int32_t OverlapAdd(Window &w, int32_t &r)
    {
        if (w.done)
            return 0;
        int32_t g = w.ep < (1 << 20) ? (w.ep >> 5) : (((2 << 20) - w.ep) >> 5);  // Q15 triangle
        g = g < 0 ? 0 : (g > 32767 ? 32767 : g);
        int32_t s, sr;
        if (w.ratio == 65536)
        {
            const int32_t idx = w.first + w.pi;
            s = Rd(idx);
            sr = p_.spread ? Rd(idx - p_.spread) : s;
        }
        else
        {
            // pitched: linear interpolation at the Q16 read offset
            const int32_t idx = w.first + (int32_t)(w.rp >> 16);
            const int32_t f = (int32_t)((w.rp >> 1) & 0x7FFF);
            const int32_t a = Rd(idx), b = Rd(idx + 1);
            s = a + (((b - a) * f) >> 15);
            if (p_.spread)
            {
                const int32_t c = Rd(idx - p_.spread), d = Rd(idx + 1 - p_.spread);
                sr = c + (((d - c) * f) >> 15);
            }
            else
                sr = s;
            w.rp += (uint32_t)w.ratio;
        }
        s = (s * g) >> 15;
        r += (sr * g) >> 15;
        w.ep += w.step;
        w.done = w.ep >= (2 << 20);
        w.half = w.ep >= (1 << 20);
        ++w.pi;
        return s;
    }

    inline void StretchSample(int32_t &l, int32_t &r)
    {
        if (win_[0].done && win_[1].done)
        {
            win_[1].regenerated = true;
            Schedule(win_[0]);
        }
        l = 0;
        r = 0;
        l += OverlapAdd(win_[0], r);
        l += OverlapAdd(win_[1], r);
        for (int i = 0; i < 2; ++i)
        {
            if (win_[i].half && !win_[i].regenerated)
            {
                win_[i].regenerated = true;
                Schedule(win_[1 - i]);
                l += OverlapAdd(win_[1 - i], r);
            }
        }
    }

    __attribute__((noinline)) void Schedule(Window &w)
    {
        int32_t next = corr_.best_match();
        corr_loaded_ = false;
        // the window plays ws_ output samples, reading ws_ * ratio source samples centred on the match
        w.ratio = p_.ratio_q16;
        const int32_t span = (int32_t)(((int64_t)ws_ * w.ratio) >> 16);
        span_ = span;
        w.first = next - (span >> 1);
        w.rp = 0;
        w.pi = 0;
        w.ep = 0;
        w.step = (2 << 20) / (ws_ > 32 ? ws_ : 32);
        w.done = false;
        w.half = false;
        w.regenerated = false;
        // follow SIZE in steps (Clouds: only when off by more than 64 samples)
        int32_t d = p_.ws_target - ws_;
        if (d > 64 || d < -64)
        {
            ws_ += d >> 3;
            ws_ &= ~3;
        }
        const int32_t size = (int32_t)(mask_ + 1);
        // keep pitched-up windows (reading up to 4x faster) behind the write head and inside the buffer
        const int32_t reach = (int32_t)(((int64_t)ws_ * (p_.ratio_q16 > 65536 ? p_.ratio_q16 : 65536)) >> 16);
        int32_t limit = size - 4 * reach;
        if (limit < 0)
            limit = 0;
        int32_t target = (int32_t)wp_ - (int32_t)(((int64_t)limit * p_.position_q16) >> 16) - reach;
        search_src_ = next;
        search_tgt_ = target;
    }

    __attribute__((noinline)) void LoadCorrelator()
    {
        if (corr_loaded_)
            return;
        corr_loaded_ = true;
        // at least 1.25 samples per bit (Clouds' minimum ratio), and at most ~224 source bits per window so the
        // search (bits x candidates) stays bounded: long windows are matched at a coarser resolution
        // the search runs over the window's source span (ws_ x pitch ratio), so pitched windows splice in phase
        const int32_t span = span_ > 32 ? span_ : 32;
        int32_t inc = (span << 16) / 224;
        inc = inc < 81920 ? 81920 : inc;
        int32_t n = SignBits(inc, search_src_, span, corr_.source(), cloudy_detail::Correlator::kSrcWords);
        SignBits(inc, search_tgt_ - span, span * 2, corr_.destination(), cloudy_detail::Correlator::kDstWords);
        corr_.StartSearch(n, search_tgt_ - span + (span >> 1), inc);
    }

    __attribute__((noinline)) int32_t SignBits(int32_t inc, int32_t src, int32_t size, uint32_t *dst, int max_words)
    {
        int32_t phase = 0, n = 0;
        uint32_t bits = 0, cnt = 0;
        while ((phase >> 16) < size && (int)(cnt >> 5) < max_words)
        {
            bits |= Rd(src + (phase >> 16)) > 0 ? 1u : 0u;
            if ((cnt & 31u) == 31u)
            {
                dst[cnt >> 5] = bits;
                n += 32;
            }
            ++cnt;
            bits <<= 1;
            phase += inc;
        }
        while ((cnt & 31u) && (int)(cnt >> 5) < max_words)
        {
            if ((cnt & 31u) == 31u)
            {
                dst[cnt >> 5] = bits;
                n += 32;
            }
            ++cnt;
            bits <<= 1;
        }
        return n;
    }

    // --- LOOP DLY ---
    inline int32_t Hermite(int32_t pos_q12) const
    {
        // pos is a distance behind the write head, Q12; read x[-1..2] around it
        const int32_t back = pos_q12 >> 12;
        const int32_t t = (4096 - (pos_q12 & 0xFFF)) & 0xFFF;  // fraction towards the newer sample
        const int32_t base = (int32_t)wp_ - back - ((pos_q12 & 0xFFF) ? 1 : 0);
        const int32_t xm1 = Rd(base - 1), x0 = Rd(base), x1 = Rd(base + 1), x2 = Rd(base + 2);
        const int32_t c = (x1 - xm1) >> 1;
        const int32_t v = x0 - x1;
        const int32_t w = c + v;
        const int32_t a = w + v + ((x2 - x0) >> 1);
        const int32_t b_neg = w + a;
        int32_t y = (a * t) >> 12;
        y = ((y - b_neg) * t) >> 12;
        y = ((y + c) * t) >> 12;
        return y + x0;
    }

    inline void LoopSample(int32_t &l, int32_t &r)
    {
        const int32_t head = (int32_t)wp_;
        if (!freeze_)
        {
            int32_t err = p_.delay_q12 - cur_delay_q12_;
            int32_t step = err >> 14;  // ~0.00006 per sample: tape-like glide
            if (step == 0 && err != 0)
                step = err > 0 ? 1 : -1;
            cur_delay_q12_ += step;
            l = Hermite(cur_delay_q12_ + (4 << 12));
            r = p_.spread ? Hermite(cur_delay_q12_ + (4 << 12) + (p_.spread << 12)) : l;
            return;
        }
        // Frozen: loop [loop_point, loop_point + loop_dur] behind the (stopped) head, 64-sample crossfaded seams
        if (!loop_started_ || loop_phase_ >= loop_dur_)
        {
            if (loop_started_)
                loop_tail_start_ = loop_point_;  // tail continues past the old loop end
            loop_started_ = true;
            loop_phase_ = 0;
            loop_point_ = p_.loop_point;
            loop_dur_ = p_.loop_dur;
        }
        ++loop_phase_;
        static_assert(kLoopXfade == 64, "shift assumes 64-sample crossfade");
        int32_t g = loop_phase_ >= kLoopXfade ? 32767 : (loop_phase_ << 9);
        int32_t back = loop_dur_ - loop_phase_ + loop_point_ + 4;
        l = Rd(head - back);
        r = p_.spread ? Rd(head - back - p_.spread) : l;
        if (g < 32767)
        {
            l = (l * g) >> 15;
            r = (r * g) >> 15;
            int32_t tb = loop_tail_start_ - loop_phase_ + 4;
            if (tb < 4)
                tb = 4;
            int32_t tl = Rd(head - tb), tr = p_.spread ? Rd(head - tb - p_.spread) : tl;
            l += (tl * (32767 - g)) >> 15;
            r += (tr * (32767 - g)) >> 15;
        }
    }

    float sr_ = 44000.0f;
    int16_t *b16_ = nullptr;
    int8_t *b8_ = nullptr;
    Beady grain_;
    cloudy_detail::Diffuser diffuser_;
    cloudy_detail::Correlator corr_;
    static constexpr int32_t kCorrWordsPerBlock = 480;  // ~15k cycles per 48-sample block
    Mode mode_ = GRANULAR;
    bool lofi_ = false;
    Params p_, pending_;
    bool params_valid_ = false;
    volatile bool pending_dirty_ = false;
    volatile bool freeze_ = false;
    bool was_frozen_ = false;
    uint32_t mask_ = kBufBytes / 2 - 1, wp_ = 0, clear_pos_ = kBufBytes;
    int32_t sh_ = 0;
    uint8_t sh_phase_ = 0;
    int32_t fb_l_ = 0, fb_r_ = 0, fb_hp_ = 0, freeze_lp_ = 0;
    int16_t tail_[kTail] = {};
    int32_t tail_n_ = 0, xf_left_ = 0, xf_len_ = 0, xf_inv_q15_ = 0;
    // STRETCH
    Window win_[2];
    int32_t span_ = 512;  // source span of the last scheduled window
    int32_t ws_ = 512;
    bool corr_loaded_ = true;
    int32_t search_src_ = 0, search_tgt_ = 0;
    // LOOP
    int32_t cur_delay_q12_ = 4 << 12;
    int32_t loop_phase_ = 0, loop_point_ = kLoopXfade, loop_dur_ = 4096, loop_tail_start_ = 0, loop_tail_n_ = 0;
    bool loop_started_ = false;
    int8_t ulaw_enc_[512] = {};
};

}  // namespace kc
