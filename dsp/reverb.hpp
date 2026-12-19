// SPDX-License-Identifier: MIT
// Kastle Crescent — global one-knob reverb: a fixed-point port of the Mutable Instruments Clouds reverb
// (clouds/dsp/fx/reverb.h, Copyright 2014 Emilie Gillet, MIT licence — see the notice below).
// Griesinger topology from the Dattorro paper: 4 all-pass diffusers on the input, then a loop of 2 x (2 AP + delay),
// the first diffuser and one long delay modulated by slow LFOs. All delay lines share one 16384-sample circular
// buffer (12-bit-headroom int16 storage, as Clouds' FORMAT_12_BIT).
// CPU: the core runs at half rate (22 kHz, one iteration per sample pair: [1 2 1]/4 decimation in, linear
// interpolation out), with Clouds' line lengths x 11/16 so the room, decay and LFO depths match Clouds at 32 kHz.
// The dry path and the ducking stay at full rate.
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
namespace reverb_detail
{
/// Clouds' delay lengths are for 32 kHz; the core runs at 22 kHz
constexpr uint32_t S(uint32_t clouds_len) { return (clouds_len * 11 + 8) / 16; }
}  // namespace reverb_detail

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
        x_prev_ = wl_ = wr_ = 0;
        sample_rate *= 0.5f;  // the core runs once per sample pair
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
        // Clouds' 0.7 .. 0.6 one-pole at 32 kHz, converted to the same cutoffs at the 22 kHz core rate
        p.klp = (int32_t)((0.826f - 0.089f * hi) * 32767.0f);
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
        Run<T, false>(io, nullptr, n);
    }

    /// Wet only, for running on the second core: reads the interleaved mix `in` (not modified) and writes the
    /// scaled wet signal to `wet` (interleaved, 2n). The caller then outputs Mix(x, Duck(), wet) per sample.
    template <class T>
    KC_FASTCODE void ProcessWet(const T *in, int32_t *wet, size_t n)
    {
        Run<T, true>(const_cast<T *>(in), wet, n);
    }

    /// Ducking of the dry signal (q15) to apply with ProcessWet (0 when bypassed).
    int32_t Duck() const { return p_.on ? p_.duck : 0; }
    /// The output sample from the dry/mix sample x and its wet sample: what Process writes.
    /// |x| <= 32768 and 0 <= duck <= 3277, so x * duck fits in 32 bits with a single MULS.
    static inline int32_t Mix(int32_t x, int32_t duck, int32_t wet)
    {
        return Clamp(x - ((x * duck + 16384) >> 15) + wet);
    }

private:
    template <class T, bool kWet>
    KC_FASTCODE void Run(T *io, int32_t *wet, size_t n)
    {
        using reverb_detail::S;
        ApplyPending();
        if (!p_.on)
        {
            active_ = false;
            if (kWet)
                std::memset(wet, 0, 2 * n * sizeof(int32_t));
            return;
        }
        if (!active_)  // coming out of bypass: start from an empty room, not a stale one
        {
            std::memset(buf_, 0, kBufBytes);
            lp1_ = lp2_ = dc1_ = dc2_ = 0;
            x_prev_ = wl_ = wr_ = 0;
            active_ = true;
        }
        const int32_t kap = p_.kap, krt = p_.krt, klp = p_.klp, gain = p_.gain, amount = p_.amount, duck = p_.duck;
        int32_t lp1 = lp1_, lp2 = lp2_, dc1 = dc1_, dc2 = dc2_;
        int32_t x_prev = x_prev_, wl_prev = wl_, wr_prev = wr_;
        for (size_t i = 0; i < n; i += 2)
        {
            const bool pair = i + 1 < n;
            const int32_t l0 = io[2 * i], r0 = io[2 * i + 1];
            const int32_t l1 = pair ? (int32_t)io[2 * i + 2] : l0, r1 = pair ? (int32_t)io[2 * i + 3] : r0;
            // decimate the mono send: [1 2 1] / 4 across the pair (zero at 22 kHz, -6 dB at 11 kHz)
            const int32_t x0 = l0 + r0, x1 = l1 + r1;
            const int32_t in = (x_prev + 2 * x0 + x1 + 2) >> 2;
            x_prev = x1;

            if ((lfo_count_++ & 31) == 0)
                StepLfos();
            wp_ = (wp_ - 1) & kMask;
            int32_t acc, prev, apout, wl, wr;

            // smear AP1 inside the loop
            acc = Interp(kAp1, S(10), lfo_[0], S(60));
            Write(kAp1 + S(100), acc);

            acc = Mul(in, gain);
            // 4 diffusing all-passes
            acc = AllPass(kAp1, kLenAp1, acc, kap);
            acc = AllPass(kAp2, kLenAp2, acc, kap);
            acc = AllPass(kAp3, kLenAp3, acc, kap);
            acc = AllPass(kAp4, kLenAp4, acc, kap);
            apout = acc;

            // loop, left half
            acc = apout + Mul(Interp(kDel2, S(4680), lfo_[1], S(100)), krt);
            lp1 += Mul(acc - lp1, klp);
            dc1 += Mul(lp1 * 256 - dc1, kDcA);  // ~5 Hz DC blocker in the loop (Q23 state): fixed-point rounding
            acc = lp1 - (dc1 >> 8);             // residue must not build up through the near-unity DC loop gain
            prev = Tail(kDap1a, kLenDap1a);
            acc -= Mul(prev, kap);
            Write(kDap1a, acc);
            acc = Mul(acc, kap) + prev;
            acc = AllPass(kDap1b, kLenDap1b, acc, kap);
            Write(kDel1, acc);
            wl = acc * 2;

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
            wr = acc * 2;

            // back to full rate: linear interpolation of the wet, dry ducked and kept, wet added
            const int32_t wl_mid = (wl_prev + wl) >> 1, wr_mid = (wr_prev + wr) >> 1;
            if (kWet)
            {
                wet[2 * i] = Mul(wl_mid, amount);
                wet[2 * i + 1] = Mul(wr_mid, amount);
                if (pair)
                {
                    wet[2 * i + 2] = Mul(wl, amount);
                    wet[2 * i + 3] = Mul(wr, amount);
                }
            }
            else
            {
                io[2 * i] = (T)Clamp(l0 - Mul(l0, duck) + Mul(wl_mid, amount));
                io[2 * i + 1] = (T)Clamp(r0 - Mul(r0, duck) + Mul(wr_mid, amount));
                if (pair)
                {
                    io[2 * i + 2] = (T)Clamp(l1 - Mul(l1, duck) + Mul(wl, amount));
                    io[2 * i + 3] = (T)Clamp(r1 - Mul(r1, duck) + Mul(wr, amount));
                }
            }
            wl_prev = wl;
            wr_prev = wr;
        }
        x_prev_ = x_prev;
        wl_ = wl_prev;
        wr_ = wr_prev;
        lp1_ = lp1;
        lp2_ = lp2;
        dc1_ = dc1;
        dc2_ = dc2;
    }

public:
    bool Active() const { return active_; }

private:
    struct Params
    {
        bool on = false;
        int32_t amount = 0, duck = 0, gain = 0, krt = 0, kap = 0, klp = 0;
    };

    // Clouds' line lengths (for 32 kHz) scaled to the 22 kHz core, and their bases in the shared buffer (each line
    // reserves length + 1)
    static constexpr uint32_t kLenAp1 = reverb_detail::S(113), kLenAp2 = reverb_detail::S(162), kLenAp3 = reverb_detail::S(241), kLenAp4 = reverb_detail::S(399),
                              kLenDap1a = reverb_detail::S(1653), kLenDap1b = reverb_detail::S(2038), kLenDel1 = reverb_detail::S(3411), kLenDap2a = reverb_detail::S(1913),
                              kLenDap2b = reverb_detail::S(1663), kLenDel2 = reverb_detail::S(4782);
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
    static constexpr int32_t kDcA = 47;  // 2 pi 5 Hz / 22 kHz (core rate), q15
    int32_t x_prev_ = 0, wl_ = 0, wr_ = 0;  // decimator history, previous wet (interpolation)
    uint32_t lfo_ph_[2] = {}, lfo_inc_[2] = {};
    int32_t lfo_[2] = {};
    uint32_t lfo_count_ = 0;
    bool active_ = false;
    Params p_, pending_;
    volatile bool pending_dirty_ = false;
};

}  // namespace kc
