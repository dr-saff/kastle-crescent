// SPDX-License-Identifier: MIT
// Kastle Crescent — global one-knob reverb: a fixed-point port of the Mutable Instruments Clouds reverb
// (clouds/dsp/fx/reverb.h, Copyright 2014 Emilie Gillet, MIT licence — see the notice below).
// Griesinger topology from the Dattorro paper: 4 all-pass diffusers on the input, then a loop of 2 x (2 AP + delay),
// the first diffuser and one long delay modulated by slow LFOs. All delay lines share one 16384-sample circular
// buffer (12-bit-headroom int16 storage, as Clouds' FORMAT_12_BIT), so the delay lengths are Clouds' own; at 44 kHz
// the room is ~27 % smaller than on Clouds (32 kHz).
//
// It sits after DRY/WET and processes the mixed signal, so it is fed by both the dry and the wet signal.
// Mixing is additive (dry kept, wet added), not Clouds' crossfade.
// One knob (docs/UI.md): 0 = bypassed; the lower half raises the send/mix, the upper half lengthens the decay and
// thickens the diffusion.
//
// Original notice:
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
//   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and
//   to permit persons to whom the Software is furnished to do so, subject to the following conditions: The above
//   copyright notice and this permission notice shall be included in all copies or substantial portions of the
//   Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#ifndef KC_FASTCODE
#define KC_FASTCODE
#endif

namespace kc
{

class Reverb
{
public:
    static constexpr uint32_t kSize = 16384, kMask = kSize - 1;
    static constexpr size_t kBufBytes = kSize * sizeof(int16_t);

    void Init(int16_t *buffer, float sample_rate)
    {
        buf_ = buffer;
        std::memset(buf_, 0, kBufBytes);
        wp_ = 0;
        lp1_ = lp2_ = dc1_ = dc2_ = 0;
        // Clouds: 0.5 Hz / 0.3 Hz LFOs, updated every 32 samples (phase increments in Q32 per 32 samples)
        lfo_inc_[0] = (uint32_t)(0.5f * 32.0f / sample_rate * 4294967296.0f);
        lfo_inc_[1] = (uint32_t)(0.3f * 32.0f / sample_rate * 4294967296.0f);
        lfo_ph_[0] = lfo_ph_[1] = 0;
        lfo_[0] = lfo_[1] = 0;
        lfo_count_ = 0;
        active_ = false;
        pending_dirty_ = false;
        SetAmount(0.0f);
        ApplyPending();
    }

    /// The REVERB knob (0..1). UI thread.
    bool SetAmount(float r)
    {
        if (pending_dirty_)
            return false;
        r = r < 0.0f ? 0.0f : (r > 1.0f ? 1.0f : r);
        const float lo = r < 0.5f ? 2.0f * r : 1.0f;    // send / mix
        const float hi = r > 0.5f ? 2.0f * r - 1.0f : 0.0f;  // decay / diffusion
        Params p;
        p.on = r > 0.01f;
        // additive, unlike Clouds' crossfade (l += (wet - l) * amount), which halves and partly phase-cancels the
        // dry signal: the dry level stays (only -1 dB at full send) and the wet is added on top
        p.amount = (int32_t)(lo * 0.6f * 32767.0f);
        p.duck = (int32_t)(lo * 0.1f * 32767.0f);
        p.gain = (int32_t)(0.2f * 32767.0f);
        p.krt = (int32_t)((0.5f + 0.45f * hi) * 32767.0f);  // Clouds goes to 0.98 (near-endless)
        p.kap = (int32_t)((0.625f + 0.1f * hi) * 32767.0f);
        p.klp = (int32_t)((0.7f - 0.1f * hi) * 32767.0f);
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
        p_ = pending_;
        std::atomic_signal_fence(std::memory_order_release);
        pending_dirty_ = false;
    }

    /// In place on interleaved stereo q15 (int32 per sample, the Kastle audio buffer format).
    template <class T>
    KC_FASTCODE void Process(T *io, size_t n)
    {
        ApplyPending();
        if (!p_.on)
        {
            active_ = false;
            return;
        }
        if (!active_)  // coming out of bypass: start from an empty room, not a stale one
        {
            std::memset(buf_, 0, kBufBytes);
            lp1_ = lp2_ = dc1_ = dc2_ = 0;
            active_ = true;
        }
        const int32_t kap = p_.kap, krt = p_.krt, klp = p_.klp, gain = p_.gain, amount = p_.amount, duck = p_.duck;
        int32_t lp1 = lp1_, lp2 = lp2_, dc1 = dc1_, dc2 = dc2_;
        for (size_t i = 0; i < n; ++i)
        {
            if ((lfo_count_++ & 31) == 0)
                StepLfos();
            wp_ = (wp_ - 1) & kMask;
            int32_t l = io[2 * i], r = io[2 * i + 1];
            int32_t acc, prev, apout, wet;

            // smear AP1 inside the loop
            acc = Interp(kAp1, 10, lfo_[0], 60);
            Write(kAp1 + 100, acc);

            acc = Mul(l + r, gain);
            // 4 diffusing all-passes
            acc = AllPass(kAp1, kLenAp1, acc, kap);
            acc = AllPass(kAp2, kLenAp2, acc, kap);
            acc = AllPass(kAp3, kLenAp3, acc, kap);
            acc = AllPass(kAp4, kLenAp4, acc, kap);
            apout = acc;

            // loop, left half
            acc = apout + Mul(Interp(kDel2, 4680, lfo_[1], 100), krt);
            lp1 += Mul(acc - lp1, klp);
            dc1 += Mul(lp1 * 256 - dc1, kDcA);  // ~5 Hz DC blocker in the loop (Q23 state): fixed-point rounding
            acc = lp1 - (dc1 >> 8);             // residue must not build up through the near-unity DC loop gain
            prev = Tail(kDap1a, kLenDap1a);
            acc -= Mul(prev, kap);
            Write(kDap1a, acc);
            acc = Mul(acc, kap) + prev;
            acc = AllPass(kDap1b, kLenDap1b, acc, kap);
            Write(kDel1, acc);
            wet = acc * 2;
            l = l - Mul(l, duck) + Mul(wet, amount);

            // loop, right half
            acc = apout + Mul(Tail(kDel1, kLenDel1), krt);
            lp2 += Mul(acc - lp2, klp);
            dc2 += Mul(lp2 * 256 - dc2, kDcA);
            acc = lp2 - (dc2 >> 8);
            acc = AllPass(kDap2a, kLenDap2a, acc, kap);
            prev = Tail(kDap2b, kLenDap2b);
            acc -= Mul(prev, kap);
            Write(kDap2b, acc);
            acc = Mul(acc, kap) + prev;
            Write(kDel2, acc);
            wet = acc * 2;
            r = r - Mul(r, duck) + Mul(wet, amount);

            io[2 * i] = (T)Clamp(l);
            io[2 * i + 1] = (T)Clamp(r);
        }
        lp1_ = lp1;
        lp2_ = lp2;
        dc1_ = dc1;
        dc2_ = dc2;
    }

    bool Active() const { return active_; }

private:
    struct Params
    {
        bool on = false;
        int32_t amount = 0, duck = 0, gain = 0, krt = 0, kap = 0, klp = 0;
    };

    // Clouds' line lengths and their bases in the shared buffer (each line reserves length + 1)
    static constexpr uint32_t kLenAp1 = 113, kLenAp2 = 162, kLenAp3 = 241, kLenAp4 = 399, kLenDap1a = 1653,
                              kLenDap1b = 2038, kLenDel1 = 3411, kLenDap2a = 1913, kLenDap2b = 1663, kLenDel2 = 4782;
    static constexpr uint32_t kAp1 = 0, kAp2 = kAp1 + kLenAp1 + 1, kAp3 = kAp2 + kLenAp2 + 1,
                              kAp4 = kAp3 + kLenAp3 + 1, kDap1a = kAp4 + kLenAp4 + 1,
                              kDap1b = kDap1a + kLenDap1a + 1, kDel1 = kDap1b + kLenDap1b + 1,
                              kDap2a = kDel1 + kLenDel1 + 1, kDap2b = kDap2a + kLenDap2a + 1,
                              kDel2 = kDap2b + kLenDap2b + 1;

    // rounded, not floored: the loop passes DC with gain krt^2 (up to ~0.96), so a floor bias in every multiply and
    // store would build up to a large DC offset at long decay times
    static inline int32_t Mul(int32_t x, int32_t a) { return (x >> 15) * a + (((x & 0x7FFF) * a + 16384) >> 15); }
    static inline int32_t Clamp(int32_t x) { return x < -32767 ? -32767 : (x > 32767 ? 32767 : x); }

    // storage: q12 in int16 (x8 headroom), signals q15
    inline int32_t At(uint32_t pos) const { return (int32_t)buf_[(wp_ + pos) & kMask] * 8; }
    inline void Write(uint32_t base, int32_t x)
    {
        x = (x + 4) >> 3;
        buf_[(wp_ + base) & kMask] = (int16_t)(x < -32768 ? -32768 : (x > 32767 ? 32767 : x));
    }
    inline int32_t Tail(uint32_t base, uint32_t len) const { return At(base + len - 1); }
    /// all-pass: acc += tail * k; write acc; acc = acc * -k + tail
    inline int32_t AllPass(uint32_t base, uint32_t len, int32_t acc, int32_t k)
    {
        const int32_t t = Tail(base, len);
        acc += Mul(t, k);
        Write(base, acc);
        return t - Mul(acc, k);
    }
    /// linear-interpolated read at offset + amplitude * lfo (lfo q15, 0..1)
    inline int32_t Interp(uint32_t base, int32_t offset, int32_t lfo, int32_t amplitude) const
    {
        const int32_t pos_q15 = offset * 32768 + lfo * amplitude;
        const uint32_t ip = (uint32_t)(pos_q15 >> 15);
        const int32_t f = pos_q15 & 0x7FFF;
        const int32_t a = At(base + ip), b = At(base + ip + 1);
        return a + (((b - a) * f + 16384) >> 15);  // rounded (a floor here builds DC in the loop)
    }
    void StepLfos()
    {
        for (int k = 0; k < 2; ++k)
        {
            lfo_ph_[k] += lfo_inc_[k];
            // ~0.5 + 0.5 cos(phase) as a smoothstep: 1 at 0, 0 at +-pi, q15
            const int32_t x = (int32_t)(lfo_ph_[k] >> 17) - 16384;  // -16384..16383 = -pi..pi
            const int32_t t = (x < 0 ? -x : x) * 2;                  // |phase| / pi, q15
            const int32_t t2 = (t * t) >> 15, t3 = (t2 * t) >> 15;
            const int32_t v = 32767 - (3 * t2 - 2 * t3);
            lfo_[k] = v < 0 ? 0 : (v > 32767 ? 32767 : v);
        }
    }

    int16_t *buf_ = nullptr;
    uint32_t wp_ = 0;
    int32_t lp1_ = 0, lp2_ = 0, dc1_ = 0, dc2_ = 0;
    static constexpr int32_t kDcA = 23;  // 2 pi 5 Hz / 44 kHz, q15
    uint32_t lfo_ph_[2] = {}, lfo_inc_[2] = {};
    int32_t lfo_[2] = {};
    uint32_t lfo_count_ = 0;
    bool active_ = false;
    Params p_, pending_;
    volatile bool pending_dirty_ = false;
};

}  // namespace kc
