// SPDX-License-Identifier: MIT
#include "AppKastleCrescent.hpp"

#include "apps/FxWizard/cc.hpp"
#include "common/core/Kastle2.hpp"
#include "common/utils.hpp"
#include "pico/time.h"

#include <new>

namespace kastle2
{

namespace
{
alignas(4) uint8_t g_pool[kc::Beady::kBufBytes]; // shared audio memory pool (one effect runs at a time)
static_assert(kc::Cloudy::kBufBytes <= sizeof(g_pool));
static_assert(sizeof(kc::Dryads) <= sizeof(g_pool) && sizeof(kc::Tryads) <= sizeof(g_pool));
alignas(4) int16_t g_reverb[kc::Reverb::kSize]; // global reverb (its own memory: it runs after every effect)

inline float pot01(int32_t v) { return static_cast<float>(constrain(v, POT_MIN, POT_MAX)) / static_cast<float>(POT_MAX); }
inline uint32_t now_ms() { return to_ms_since_boot(get_absolute_time()); }
} // namespace

void AppKastleCrescent::Init()
{
    inited_ = false;

    Kastle2::base.SetFeatureEnabled(Base::Feature::AUDIO_CHAIN, false);
    Kastle2::base.SetLfoModDefaultSelectionEnabled();
    Kastle2::base.SetLfoModSelectionEnabled(false, LfoMod::Destination::MODE_1, LfoMod::Destination::MODE_2,
                                            LfoMod::Destination::MODE_3, LfoMod::Destination::MODE_5,
                                            LfoMod::Destination::MODE_6);
    Kastle2::base.GetFakeBlinker().SetEnabled(true);
    Kastle2::base.GetFakeBlinker().SetTempoThreshold(30);
    Kastle2::base.GetFakeBlinker().SetLfoThreshold(q31(0.05f));

    using L = Hardware::Layer;
    using HP = Hardware::Pot;
    auto mk = [](HP pot, L layer, int32_t init, uint8_t midi, bool deadzone = false, bool freeze = false) {
        return FancyPot::Create({.pot = pot, .layer = layer, .initial_value = init, .midi_cc = midi,
                                 .deadzone = deadzone, .freeze = freeze});
    };
    // docs/UI.md §2: every effect parameter on NORMAL; MODE + a parameter knob = its modulation amount (for the jack
    // next to it); SHIFT keeps the stock Kastle gains / rhythm / tempo and carries the globals
    pots_[static_cast<size_t>(Pot::Y)] = mk(HP::POT_1, L::NORMAL, POT_HALF, cc::STEREO, true, true);
    pots_[static_cast<size_t>(Pot::X)] = mk(HP::POT_2, L::NORMAL, POT_HALF, cc::FILTER);
    pots_[static_cast<size_t>(Pot::AMOUNT)] = mk(HP::POT_4, L::NORMAL, POT_HALF, cc::AMOUNT);
    pots_[static_cast<size_t>(Pot::TIME)] = mk(HP::POT_5, L::NORMAL, POT_HALF, cc::TIME, false, true);
    pots_[static_cast<size_t>(Pot::FEEDBACK)] = mk(HP::POT_6, L::NORMAL, POT_HALF / 2, cc::FEEDBACK);
    pots_[static_cast<size_t>(Pot::Y_MOD)] = mk(HP::POT_1, L::MODE, POT_HALF, FancyPot::NO_MIDI, true);
    pots_[static_cast<size_t>(Pot::X_MOD)] = mk(HP::POT_2, L::MODE, POT_HALF, FancyPot::NO_MIDI, true);
    pots_[static_cast<size_t>(Pot::SIZE_BODY)] = mk(HP::POT_3, L::MODE, POT_MAX * 13 / 20, FancyPot::NO_MIDI);
    pots_[static_cast<size_t>(Pot::AMOUNT_MOD)] = mk(HP::POT_4, L::MODE, POT_HALF, cc::AMOUNT_MOD, true);
    pots_[static_cast<size_t>(Pot::TIME_MOD)] = mk(HP::POT_5, L::MODE, POT_HALF, cc::TIME_MOD, true);
    pots_[static_cast<size_t>(Pot::FEEDBACK_MOD)] = mk(HP::POT_6, L::MODE, POT_HALF, cc::FEEDBACK_MOD, true);
    pots_[static_cast<size_t>(Pot::REVERB)] = mk(HP::POT_2, L::SHIFT, POT_MIN, FancyPot::NO_MIDI);
    pots_[static_cast<size_t>(Pot::PITCH)] = mk(HP::POT_4, L::SHIFT, POT_HALF, FancyPot::NO_MIDI, true);
    pots_[static_cast<size_t>(Pot::DRY_WET)] = mk(HP::POT_6, L::SHIFT, POT_HALF, FancyPot::NO_MIDI);
    for (auto &pot : pots_)
        pot->Init(AUDIO_LOOP_RATE);

    // Restore effect + per-effect shade
    uint8_t v = 0;
    if (Kastle2::memory.Read8(kMemEffect, &v) && v < static_cast<uint8_t>(Effect::COUNT))
        effect_ = static_cast<Effect>(v);
    for (size_t e = 0; e < shades_.size(); ++e)
    {
        uint8_t s = 0;
        shades_[e] = (Kastle2::memory.Read8(kMemShade0 + e, &s) && s < kEffects[e].shades) ? s : 0;
    }
    shade_ = shades_[static_cast<size_t>(effect_)];

    reverb_.Init(g_reverb, SAMPLE_RATE);
    StartEffect(effect_);
    prev_layer_ = Kastle2::hw.GetLayer();
    inited_ = true;
}

FASTCODE void AppKastleCrescent::AudioLoop(q15_t *input, q15_t *output, size_t size)
{
    // load meter: time this block, and the gap since the previous one (a late block = an overrun)
    const uint32_t t_start = time_us_32();
    const uint32_t budget_us = (static_cast<uint32_t>(size) * 1000000u) / static_cast<uint32_t>(SAMPLE_RATE);
    if (audio_t_prev_ && t_start - audio_t_prev_ > budget_us + budget_us / 2)
        overload_ = true;
    audio_t_prev_ = t_start;
    struct LoadMeter
    {
        uint32_t t0, budget;
        volatile bool &flag;
        ~LoadMeter()
        {
            if (time_us_32() - t0 > budget - budget / 10)
                flag = true;
        }
    } meter{t_start, budget_us, overload_};
    if (!inited_)
    {
        for (size_t i = 0; i < 2 * size; ++i)
            output[i] = 0;
        return;
    }
    for (auto &pot : pots_)
        pot->Process();

    const bool clock = Kastle2::base.GetClock().IsNowTrigger();
    if (clock)
        clock_trigger_ = true;
    if (Kastle2::base.GetClock().GetCurrentTicks() == 6) // ~5 ms after the clock: S&H of PITCH_2
        time_sh_trigger_ = true;
    const bool reset = false;  // the RESET jack is FEEDBACK's CV input (docs/UI.md §2); RESET actions are unused
    const bool trig = Kastle2::hw.GetTriggerIn();
    const bool trig_edge = trig_detect_.Process(trig);
    freeze_gate_ = trig;

    // De-interleave, process, mix
    static int16_t il[AUDIO_BUFFER_SIZE], ir[AUDIO_BUFFER_SIZE], ol[AUDIO_BUFFER_SIZE], orr[AUDIO_BUFFER_SIZE];
    for (size_t i = 0; i < size; ++i)
    {
        il[i] = input[2 * i];
        ir[i] = input[2 * i + 1];
    }
    // DRY/WET ramps across the block (a per-block step crackles while the knob turns), and the wet signal fades
    // out/in over ~2 ms around an effect change (a hard cut to dry and back clicked)
    const int32_t w0 = w_cur_, w1 = dry_wet_q15_;
    w_cur_ = w1;
    const int32_t dw_q8 = ((w1 - w0) * 256) / static_cast<int32_t>(size ? size : 1); // per-sample step, Q8
    const int32_t g0 = wet_gain_;
    const int32_t g_tgt = (switching_ || fade_out_req_) ? 0 : 32767;
    const int32_t g_step = g_tgt > g0 ? kWetFadeStep : -kWetFadeStep;
    if (switching_) // effect change in progress: dry signal only, at the DRY/WET dry level
    {
        for (size_t i = 0; i < size; ++i)
        {
            const int32_t d = 32767 - (w0 + ((dw_q8 * static_cast<int32_t>(i)) >> 8));
            output[2 * i] = static_cast<q15_t>((input[2 * i] * d) >> 15);
            output[2 * i + 1] = static_cast<q15_t>((input[2 * i + 1] * d) >> 15);
        }
        wet_gain_ = 0;
        faded_out_ = true;
        ReverbBlock(output, size); // keeps ringing across the switch
        return;
    }
    std::atomic_signal_fence(std::memory_order_acquire);
    if (audio_effect_ == Effect::BARK)
    {
        if (reset)
            bark_.Clear();
        bark_.ApplyPending();
        bark_.Process(il, ir, ol, orr, size);
    }
    else if (audio_effect_ == Effect::DRYADS || audio_effect_ == Effect::TRYADS)
    {
        if (audio_effect_ == Effect::DRYADS)
            RunCoupled(*dryads_, trig_edge, reset, il, ir, ol, orr, size);
        else
            RunCoupled(*tryads_, trig_edge, reset, il, ir, ol, orr, size);
    }
    else if (audio_effect_ == Effect::RINGY)
    {
        if (trig_edge)
            ringy_.Strum();
        if (reset)
            ringy_.Damp();
        ringy_.ApplyPending();
        ringy_.Process(il, ir, ol, orr, size);
    }
    else if (audio_effect_ == Effect::CLOUDY)
    {
        if (clock)
            cloudy_.ClockTick();
        if (reset)
            cloudy_.Clear();
        cloudy_.SetFreeze(trig);
        cloudy_.ApplyPending();
        cloudy_.Process(il, ir, ol, orr, size);
    }
    else
    {
        if (clock)
            beady_.ClockTick();
        if (reset)
            beady_.Clear();
        beady_.SetFreeze(trig);
        beady_.ApplyPending();
        beady_.Process(il, ir, ol, orr, size);
    }
    int32_t g = g0;
    for (size_t i = 0; i < size; ++i)
    {
        const int32_t w = w0 + ((dw_q8 * static_cast<int32_t>(i)) >> 8);
        const int32_t d = 32767 - w;
        if (g != g_tgt)
            g = (g_step > 0) ? (g + g_step > g_tgt ? g_tgt : g + g_step) : (g + g_step < g_tgt ? g_tgt : g + g_step);
        const int32_t wg = (w * g) >> 15;
        output[2 * i] = static_cast<q15_t>((il[i] * d + ol[i] * wg) >> 15);
        output[2 * i + 1] = static_cast<q15_t>((ir[i] * d + orr[i] * wg) >> 15);
    }
    wet_gain_ = g;
    faded_out_ = g == 0 && g_tgt == 0;
    // global reverb after DRY/WET: fed by the dry and the wet signal (bypassed at 0)
    ReverbBlock(output, size);
}

// The global reverb runs on the otherwise idle second core, so it costs the audio core almost nothing: each block,
// the wet signal computed from the previous block's mix is added (the tail is 1 block = ~1 ms late, the dry path is
// not delayed) and this block's mix is handed over. Signalled through the SIO FIFO (nothing else uses it here).
FASTCODE void AppKastleCrescent::ReverbBlock(q15_t *out, size_t size)
{
    if (rv_busy_)
    {
        while (!(sio_hw->fifo_st & SIO_FIFO_ST_VLD_BITS))
        {
        }
        (void)sio_hw->fifo_rd;
        rv_busy_ = false;
    }
    const int32_t duck = reverb_.Duck();
    const size_t m = rv_n_ < size ? rv_n_ : size;
    if (duck != 0 || reverb_.Active())
    {
        for (size_t i = 0; i < 2 * m; ++i)
        {
            const q15_t x = out[i];
            rv_in_[i] = x;
            out[i] = static_cast<q15_t>(kc::Reverb::Mix(x, duck, rv_wet_[i]));
        }
        for (size_t i = 2 * m; i < 2 * size; ++i)
            rv_in_[i] = out[i];
    }
    else
    {
        for (size_t i = 0; i < 2 * size; ++i)
            rv_in_[i] = out[i];
    }
    rv_n_ = size;
    rv_busy_ = true;
    while (!(sio_hw->fifo_st & SIO_FIFO_ST_RDY_BITS))
    {
    }
    sio_hw->fifo_wr = static_cast<uint32_t>(size);
    __sev();
}

FASTCODE void AppKastleCrescent::SecondCoreWorker()
{
    for (;;)
    {
        while (!(sio_hw->fifo_st & SIO_FIFO_ST_VLD_BITS))
            __wfe();
        const uint32_t n = sio_hw->fifo_rd;
        reverb_.ProcessWet(rv_in_, rv_wet_, n);
        while (!(sio_hw->fifo_st & SIO_FIFO_ST_RDY_BITS))
        {
        }
        sio_hw->fifo_wr = n;
        __sev();
    }
}

void AppKastleCrescent::UiLoop()
{
    for (auto &pot : pots_)
        pot->ReadValue();
    Kastle2::codec.SetZeroCrossUpdate(Kastle2::base.GetInputEnvelopeFollower().GetEnvelope() > q15(0.05f));

    const uint32_t now = now_ms();
    const Hardware::Layer layer = Kastle2::hw.GetLayer();

    // ---- Gestures (docs/UI.md §2) ----
    if (layer != prev_layer_)
    {
        using L = Hardware::Layer;
        if (prev_layer_ == L::NORMAL && layer == L::MODE)
        {
            tap_armed_ = true; // MODE pressed alone
            tap_t0_ = now;
            SnapshotPots();
            moved_ = false;
        }
        else if (prev_layer_ == L::MODE && layer == L::NORMAL)
        {
            if (tap_armed_ && !moved_ && now - tap_t0_ < kTapMaxMs)
                SelectShade(static_cast<uint8_t>((shades_[static_cast<size_t>(effect_)] + 1) % ShadeCount()));
            tap_armed_ = false;
        }
        if (fx_cycle_ && layer == L::SHIFT_MODE)
        {
            NextEffect();  // SHIFT still held after an effect change: each MODE press = next effect
            combo_active_ = false;
        }
        else if (layer == L::SHIFT_MODE && !combo_active_)
        {
            combo_active_ = true;
            combo_from_shift_ = Kastle2::base.IsShiftModeFromShift();
            combo_t0_ = now;
            tap_armed_ = false;
            SnapshotPots();
            moved_ = false;
        }
        else if (prev_layer_ == L::SHIFT_MODE && layer != L::SHIFT_MODE && combo_active_)
        {
            combo_active_ = false;
            const uint32_t held = now - combo_t0_;
            if (!moved_ && layer != L::SETTINGS)
            {
                if (held >= kEffectHoldMs && held < kSettingsHoldMs)
                {
                    NextEffect();
                    fx_cycle_ = layer == L::SHIFT;  // MODE released, SHIFT kept: quick cycling armed
                }
                else if (!combo_from_shift_ && layer == L::MODE && held < kTapMaxMs)
                {
                    const uint8_t n = ShadeCount();
                    SelectShade(static_cast<uint8_t>((shades_[static_cast<size_t>(effect_)] + n - 1) % n));
                }
            }
        }
        if (fx_cycle_ && layer != L::SHIFT && layer != L::SHIFT_MODE)
            fx_cycle_ = false;  // SHIFT released
        Kastle2::base.SetTapTempoSuppressed(fx_cycle_);
        prev_layer_ = layer;
    }
    if ((layer == Hardware::Layer::MODE || layer == Hardware::Layer::SHIFT_MODE) && !moved_ && PotsMoved())
        moved_ = true;

    shade_ = shades_[static_cast<size_t>(effect_)];  // (the MODE jack no longer offsets the shade)

    // ---- Modulation: every knob takes the jack next to it (docs/UI.md §2) ----
    //   TIME     <- MODE jack x TIME MOD          FEEDBACK <- RESET jack x FEEDBACK MOD
    //   AMOUNT   <- AMOUNT jack x AMOUNT MOD      X        <- FEEDBACK (PARAM_1) jack x X MOD
    //   Y        <- PITCH_1 + PITCH_2 (stepped S&H at the clock) x Y MOD; on Ringy (Y = TUNE) both are 1 V/oct
    //   (the MOD amounts are MODE + the knob)
    if (time_sh_trigger_)
    {
        time_sh_trigger_ = false;
        cv_step_ = Kastle2::hw.GetAnalogValue(CV_STEP);
    }
    clock_trigger_ = false;

    int32_t time = P(Pot::TIME)->GetValue();
    time += apply_pot_mod_attenuvert(Kastle2::hw.GetAnalogValue(CV_TIME), P(Pot::TIME_MOD)->GetValue());

    int32_t feedback = P(Pot::FEEDBACK)->GetValue();
    feedback += apply_pot_mod_attenuvert(Kastle2::hw.GetAnalogValue(CV_FB), P(Pot::FEEDBACK_MOD)->GetValue());

    int32_t amount = P(Pot::AMOUNT)->GetValue();
    amount += apply_pot_mod_attenuvert(Kastle2::hw.GetAnalogValue(CV_AMOUNT),
                                       Kastle2::base.GetLfoMod().AdjustedPotValue(P(Pot::AMOUNT_MOD)));

    const int32_t x = Kastle2::base.GetLfoMod().AdjustedPotValue(P(Pot::X)) +
                      apply_pot_mod_attenuvert(Kastle2::hw.GetAnalogValue(CV_X), P(Pot::X_MOD)->GetValue());
    const int32_t cv_free = Kastle2::hw.GetAnalogValue(CV_FREE);
    int32_t y = Kastle2::base.GetLfoMod().AdjustedPotValue(P(Pot::Y));
    if (effect_ != Effect::RINGY)  // Ringy: Y = TUNE, so the PITCH jacks go to its pitch at 1 V/oct instead
        y += apply_pot_mod_attenuvert(cv_free + cv_step_, P(Pot::Y_MOD)->GetValue());
    dry_wet_q15_ = (constrain(P(Pot::DRY_WET)->GetValue(), POT_MIN, POT_MAX) * 32767) / POT_MAX;
    reverb_.SetAmount(pot01(P(Pot::REVERB)->GetValue())); // retried next loop if the audio thread hasn't consumed it

    // ---- Effect controls (dropped if the audio thread hasn't consumed the previous update: retried next loop) ----
    const float beat_s = static_cast<float>(Kastle2::base.GetClock().GetTargetTicks()) / AUDIO_LOOP_RATE;
    // MODE + AMOUNT: PITCH / TUNE, +-24 st with a noon detent (Ringy's TUNE law); MODE + TIME: SIZE / Z
    const float pitch_st = kc::ringy_detail::TuneSemitones(pot01(P(Pot::PITCH)->GetValue()));
    const float mode_time = pot01(P(Pot::SIZE_BODY)->GetValue());  // SIZE (Beady) / BODY (Dryads, Tryads)
    // PITCH_1: 1 V/oct around C3 (0 V / unpatched)
    // Ringy: PITCH_1 + PITCH_2 (S&H) at 1 V/oct around C3; Dryads / Tryads: C3 + TUNE (MODE + AMOUNT) only
    const float note =
        effect_ == Effect::RINGY ? 48.0f + 12.0f * static_cast<float>(cv_free + cv_step_) / static_cast<float>(ADC_1V)
                                 : 48.0f;
    if (effect_ == Effect::BARK)
    {
        kc::Bark::Controls c;
        c.rate = pot01(time);       // RATE (sample-rate reducer, off at CCW)
        c.bias = pot01(feedback);   // BIAS (FOLD on DRYAD)
        c.drive = pot01(amount);    // DRIVE (BITS on BITCRUSH)
        c.tone = pot01(x);          // TONE (LP <- flat -> HP)
        c.spread = pot01(y);        // SPREAD (L/R bias opposition)
        c.mode = shade_;
        bark_.SetControls(c);
    }
    else if (effect_ == Effect::DRYADS || effect_ == Effect::TRYADS)
    {
        // BODY (Z = MODE + TIME): continuous morph across the body sets (Crescent's MORPH)
        const float body = mode_time;
        kc::Dryads::Controls c; // same layout for both
        c.ratio = pot01(time);      // RATIO
        c.drive = pot01(feedback);  // DRIVE
        c.couple = pot01(amount);   // COUPLE
        c.filter = pot01(x);        // FILTER (loop tilt)
        c.cycle = pot01(y);         // CYCLE
        c.morph = body;             // body materials (Z), continuous
        c.note = note + pitch_st;   // Body A pitch: C3 + TUNE (MODE + AMOUNT)
        c.hold = freeze_gate_;      // TRIG gate high: sustain the cycle
        if (effect_ == Effect::DRYADS)
            dryads_->SetControls(c);
        else
        {
            kc::Tryads::Controls t;
            t.ratio = c.ratio, t.drive = c.drive, t.couple = c.couple, t.filter = c.filter, t.cycle = c.cycle;
            t.morph = c.morph, t.note = c.note, t.hold = c.hold;
            tryads_->SetControls(t);
        }
    }
    else if (effect_ == Effect::RINGY)
    {
        kc::Ringy::Controls c;
        c.damping = pot01(time);      // DAMPING
        c.position = pot01(feedback); // POSITION (on a CV-modulatable knob)
        c.structure = pot01(amount);  // STRUCTURE
        c.brightness = pot01(x);      // BRIGHTNESS (X = tone / colour)
        c.tune = pot01(y);            // TUNE (+-24 st, noon detent)
        c.note = note;                // PITCH_1 + PITCH_2, 1 V/oct
        ringy_.SetControls(c);
    }
    else if (effect_ == Effect::CLOUDY)
    {
        kc::Cloudy::Controls c;
        c.time = pot01(time);         // POSITION / delay TIME
        c.feedback = pot01(feedback); // DENSITY (GRANULAR) / FEEDBACK
        c.size = pot01(amount);       // SIZE
        c.texture = pot01(x);         // TEXTURE
        c.stereo = pot01(y);          // STEREO spread
        c.shade = shade_;
        c.beat_s = beat_s;
        c.pitch_st = pitch_st;        // PITCH (MODE + AMOUNT): GRANULAR, STRETCH
        cloudy_.SetControls(c);
    }
    else
    {
        kc::Beady::Controls c;
        c.time = pot01(time);
        c.feedback = pot01(feedback);
        c.density = pot01(amount);
        c.shape = pot01(x);
        c.random = pot01(y) * 2.0f - 1.0f;
        c.quality = shade_;
        c.beat_s = beat_s;
        c.size = mode_time;           // SIZE (MODE + TIME), independent of TIME; < 1/3 = reverse grains
        c.pitch_st = pitch_st;        // PITCH (MODE + AMOUNT), grains only (not delay mode)
        beady_.SetControls(c);
    }

    UpdateLeds(now);
}

void AppKastleCrescent::SelectShade(uint8_t shade)
{
    const size_t e = static_cast<size_t>(effect_);
    shades_[e] = shade;
    Kastle2::memory.QueueUpdate8(static_cast<uint16_t>(kMemShade0 + e), shade);
    flash_count_ = static_cast<uint8_t>(shade + 1);
    flash_t0_ = now_ms();
}

void AppKastleCrescent::StartEffect(Effect e)
{
    // First fade the wet signal out (~2 ms, done by the audio thread), so the change doesn't click.
    // The audio IRQ preempts this (UI) thread: once switching_ is set it no longer touches either engine, so the
    // shared pool can be re-initialised here. Init() zeroes the pool (~0.3 ms) and builds the engine's tables.
    if (inited_)
    {
        faded_out_ = false;
        fade_out_req_ = true;
        const uint32_t t0 = now_ms();
        while (!faded_out_ && now_ms() - t0 < 20)
            sleep_us(100);
    }
    switching_ = true;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    if (e == Effect::BARK)
        bark_.Init(SAMPLE_RATE);
    else if (e == Effect::DRYADS)
    {
        dryads_ = new (g_pool) kc::Dryads();
        dryads_->Init(SAMPLE_RATE);
    }
    else if (e == Effect::TRYADS)
    {
        tryads_ = new (g_pool) kc::Tryads();
        tryads_->Init(SAMPLE_RATE);
    }
    else if (e == Effect::RINGY)
        ringy_.Init(SAMPLE_RATE);
    else if (e == Effect::CLOUDY)
        cloudy_.Init(g_pool, SAMPLE_RATE);
    else
        beady_.Init(g_pool, SAMPLE_RATE);
    audio_effect_ = e;
    std::atomic_signal_fence(std::memory_order_seq_cst);
    switching_ = false;
    fade_out_req_ = false; // the wet signal fades back in
}

void AppKastleCrescent::NextEffect()
{
    effect_ = static_cast<Effect>((static_cast<uint8_t>(effect_) + 1) % static_cast<uint8_t>(Effect::COUNT));
    shade_ = shades_[static_cast<size_t>(effect_)];
    StartEffect(effect_);
    Kastle2::memory.QueueUpdate8(kMemEffect, static_cast<uint8_t>(effect_));
    flash_count_ = 0;
    flash_until_ = now_ms() + 600; // effect change: bright hue flash
}

void AppKastleCrescent::SnapshotPots()
{
    for (size_t i = 0; i < pot_snap_.size(); ++i)
        pot_snap_[i] = Kastle2::hw.GetRawPotValue(static_cast<Hardware::Pot>(i));
}

bool AppKastleCrescent::PotsMoved()
{
    for (size_t i = 0; i < pot_snap_.size(); ++i)
        if (static_cast<int32_t>(diff(Kastle2::hw.GetRawPotValue(static_cast<Hardware::Pot>(i)), pot_snap_[i])) > kPotMovedThreshold)
            return true;
    return false;
}

void AppKastleCrescent::UpdateLeds(uint32_t now)
{
    const Hardware::Layer layer = Kastle2::hw.GetLayer();
    const bool combo = layer == Hardware::Layer::SHIFT_MODE;
    if (layer != Hardware::Layer::NORMAL && layer != Hardware::Layer::MODE && !combo)
        return; // Base owns the LEDs in SHIFT / SETTINGS
    uint32_t color = kEffects[static_cast<size_t>(effect_)].colors[shade_];

    if (combo)
    {
        const uint32_t held = now - combo_t0_;
        if (!moved_ && held >= kEffectHoldMs && held < kSettingsHoldMs)
            color = ((now / 80) & 1) ? color : 0; // armed: release to change effect
    }
    else if (now < flash_until_)
    {
        color = ((now / 100) & 1) ? 0xFFFFFF : color;
    }
    else if (flash_count_ > 0)
    {
        // flash the (1-based) shade number: 150 ms off / 200 ms on per count, after a 150 ms gap
        const uint32_t t = now - flash_t0_;
        if (t < 150 + flash_count_ * 350u)
        {
            if (t >= 150 && ((t - 150) % 350) < 150)
                color = 0;
        }
        else
            flash_count_ = 0;
    }

    if (overload_)
    {
        overload_ = false;
        overload_until_ = now + 250;
    }
    if (freeze_gate_)
        trig_blink_until_ = now + 30;
    if (now < trig_blink_until_)
        color = WS2812::ApplyBrightness(color, 128);

    Kastle2::hw.SetLed(Hardware::Led::LED_1, color);
    Kastle2::hw.SetLed(Hardware::Led::LED_2, now < overload_until_ ? 0xFF0000 : color); // red = CPU overload
}

void AppKastleCrescent::MemoryInitialization()
{
    Kastle2::memory.Write8(kMemEffect, 0);
    for (size_t e = 0; e < static_cast<size_t>(Effect::COUNT); ++e)
        Kastle2::memory.Write8(static_cast<uint16_t>(kMemShade0 + e), 0);
}

void AppKastleCrescent::MidiCallback(midi::Message *msg)
{
    for (auto &pot : pots_)
        pot->MidiCallback(msg);
}

} // namespace kastle2
