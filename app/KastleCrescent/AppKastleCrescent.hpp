// SPDX-License-Identifier: MIT
// Kastle Crescent — Crescent (FM-1) effects for Bastl Kastle 2 / Citadel. See docs/UI.md.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

#include "common/controls/FancyPot.hpp"
#include "common/core/App.hpp"
#include "common/core/Hardware.hpp"
#include "common/core/Kastle2.hpp"
#include "common/dsp/utility/EdgeDetector.hpp"
#include "common/fastcode.hpp"
#include "common/peripherals/WS2812.hpp"

// Hot DSP code runs from RAM (.time_critical.* is copied to SRAM by the linker script; unique section per function)
#define KC_FASTCODE __attribute__((section(".time_critical.kc_dsp"), noinline))
#define KC_FASTDATA __attribute__((section(".time_critical.kc_lut")))
#include "apps/KastleCrescent/dsp/beady.hpp"
#include "apps/KastleCrescent/dsp/cloudy.hpp"
#include "apps/KastleCrescent/dsp/ringy.hpp"
#include "apps/KastleCrescent/dsp/coupled.hpp"
#include "apps/KastleCrescent/dsp/bark.hpp"
#include "apps/KastleCrescent/dsp/reverb.hpp"

namespace kastle2
{

class AppKastleCrescent : public virtual App
{
public:
    /// Effects in UI order (SHIFT+MODE 2 s cycles through the implemented ones).
    enum class Effect : uint8_t
    {
        BEADY,
        CLOUDY,
        RINGY,
        DRYADS,
        TRYADS,
        BARK,
        COUNT
    };

    struct EffectInfo
    {
        const char *name;
        uint8_t shades;
        std::array<uint32_t, 17> colors; ///< one colour per shade (shades of the effect colour)
    };

    static inline const EffectInfo kEffects[static_cast<size_t>(Effect::COUNT)] = {
        // Shades stay close to the effect's main colour (they may be hard to tell apart: LED 2/3 flash the number).
        // Beady (orange): COLD, SUNNY, TAPE, SCORCH lean slightly paler -> redder
        {"BEADY", 4, {0xFF9020, 0xFF8410, 0xFF7808, 0xFF6C00}},
        // Cloudy (white): GRANULAR, STRETCH (a touch cool), LOOP DLY (a touch warm); each LO-FI shade a bit dimmer
        {"CLOUDY", 6, {0xFFFFFF, 0xC8C8C8, 0xF0F4FF, 0xC0C4D0, 0xFFF8F0, 0xD0C8C0}},
        // Ringy (gold): MODAL only
        {"RINGY", 1, {0xFFD000}},
        // Dryads (green) / Tryads (turquoise): one tint per body set (the hue is the hint, LED 2/3 flash the number)
        {"DRYADS", 1, {0x40FF40}}, // body pairs on Z (MODE + TIME), not shades
        {"TRYADS", 1, {0x00FFC0}}, // body triples on Z
        // Bark (brown, shown as dim amber / red-orange): S-CURVE HARD FOLD TRI SHRED CRUSH DRYAD
        {"BARK", 7, {0x883000, 0x843000, 0x802E00, 0x7C2E00, 0x782C00, 0x742C00, 0x702A00}},
    };

    void Init() override;
    void DeInit() override {}
    void AudioLoop(q15_t *input, q15_t *output, size_t size) override;
    void UiLoop() override;
    void MemoryInitialization() override;
    void MidiCallback(midi::Message *msg) override;
    uint8_t GetId() override { return 0x4B; } // 'K', community app ID range

private:
    enum class Pot
    {
        TIME_MOD,     // NORMAL P1
        FEEDBACK_MOD, // NORMAL P2
        AMOUNT,       // NORMAL P4
        TIME,         // NORMAL P5
        FEEDBACK,     // NORMAL P6
        Y,            // SHIFT P2
        AMOUNT_MOD,   // SHIFT P4
        X,            // SHIFT P6
        REVERB,       // MODE P2
        DRY_WET,      // MODE P6
        MODE_TIME,    // MODE P5: Beady SIZE; Dryads/Tryads Z (body set, stepped)
        MODE_AMOUNT,  // MODE P4: PITCH (Beady, Cloudy) / TUNE (Dryads, Tryads), +-24 st, noon detent
        COUNT
    };

    static constexpr Hardware::AnalogInput CV_FREE = Hardware::AnalogInput::PITCH_1;
    static constexpr Hardware::AnalogInput CV_STEP = Hardware::AnalogInput::PITCH_2;
    static constexpr Hardware::AnalogInput CV_AMOUNT = Hardware::AnalogInput::PARAM_3;
    static constexpr Hardware::AnalogInput CV_FEEDBACK = Hardware::AnalogInput::PARAM_1;
    static constexpr Hardware::AnalogInput CV_MODE = Hardware::AnalogInput::MODE;

    // EEPROM layout (app space)
    static constexpr uint16_t kMemEffect = Memory::ADDR_APP_SPACE + 0;
    static constexpr uint16_t kMemShade0 = Memory::ADDR_APP_SPACE + 1; // + effect index

    // Gestures (ms)
    static constexpr uint32_t kTapMaxMs = 1500;
    static constexpr uint32_t kEffectHoldMs = 2000;
    static constexpr uint32_t kSettingsHoldMs = 5000;
    static constexpr int32_t kPotMovedThreshold = 120;

    void SelectShade(uint8_t shade);
    void NextEffect();
    void StartEffect(Effect e); ///< UI thread: (re)initialises the effect's engine on the shared pool
    /// Audio thread, Dryads/Tryads: TRIG edge = kick (noise strike), RESET = silence the bodies.
    template <class E>
    __attribute__((always_inline)) inline void RunCoupled(E &e, bool kick, bool reset, const int16_t *il,
                                                          const int16_t *ir, int16_t *ol, int16_t *orr, size_t n)
    {
        if (kick)
            e.Kick();
        if (reset)
            e.Clear();
        e.ApplyPending();
        e.Process(il, ir, ol, orr, n);
    }
    void SnapshotPots();
    bool PotsMoved();
    void UpdateLeds(uint32_t now);
    uint8_t ShadeCount() const { return kEffects[static_cast<size_t>(effect_)].shades; }

    bool inited_ = false;
    std::array<std::unique_ptr<FancyPot>, static_cast<size_t>(Pot::COUNT)> pots_;
    FancyPot *P(Pot p) { return pots_[static_cast<size_t>(p)].get(); }

    // DSP
    kc::Beady beady_;
    kc::Cloudy cloudy_;
    kc::Ringy ringy_;
    kc::Bark bark_;
    kc::Reverb reverb_; ///< global, after DRY/WET
    kc::Dryads *dryads_ = nullptr; ///< placement-constructed in g_pool while active
    kc::Tryads *tryads_ = nullptr;
    volatile Effect audio_effect_ = Effect::BEADY; ///< engine the audio thread runs
    volatile bool switching_ = true;               ///< pool being re-initialised: audio passes dry signal
    volatile int32_t dry_wet_q15_ = 16384;
    int32_t w_cur_ = 16384;                ///< audio: DRY/WET at the end of the last block (ramp start)
    int32_t wet_gain_ = 0;                 ///< audio: wet fade gain (q15) around effect changes
    volatile bool fade_out_req_ = false;   ///< UI -> audio: fade the wet out before an effect change
    volatile bool faded_out_ = false;      ///< audio -> UI: wet is silent
    static constexpr int32_t kWetFadeStep = 32767 / 96; ///< ~2.2 ms fade
    volatile bool clock_trigger_ = false;
    volatile bool time_sh_trigger_ = false;
    volatile bool reset_trigger_ = false;
    volatile bool freeze_gate_ = false;
    EdgeDetector reset_detect_ = EdgeDetector(EdgeDetector::Type::RISING);
    EdgeDetector trig_detect_ = EdgeDetector(EdgeDetector::Type::RISING);

    // UI state
    Effect effect_ = Effect::BEADY;
    std::array<uint8_t, static_cast<size_t>(Effect::COUNT)> shades_{};
    uint8_t shade_ = 0;       ///< effective shade (selected + MODE CV offset)
    int32_t cv_shade_off_ = 0;
    uint8_t z_idx_ = 0;      ///< Dryads/Tryads: body set from the Z knob (stepped, with hysteresis)
    int32_t cv_z_off_ = 0;   ///< ... plus the MODE CV offset
    uint8_t body_set_ = 0;   ///< effective body set
    /// stepped selector with hysteresis: value in [0, range] -> 0..n-1, keeps `cur` until clearly past a boundary
    static uint8_t Stepped(int32_t value, int32_t range, int32_t n, uint8_t cur)
    {
        const int32_t step = range / n;
        const int32_t centre = cur * step + step / 2;
        const int32_t d = value > centre ? value - centre : centre - value;
        if (cur < n && d <= step / 2 + step / 8)
            return cur;
        const int32_t i = value / step;
        return static_cast<uint8_t>(i < 0 ? 0 : (i >= n ? n - 1 : i));
    }
    int32_t cv_step_ = 0;
    Hardware::Layer prev_layer_ = Hardware::Layer::NORMAL;
    bool tap_armed_ = false;
    uint32_t tap_t0_ = 0;
    bool combo_active_ = false;
    bool combo_from_shift_ = false;
    uint32_t combo_t0_ = 0;
    bool moved_ = false;
    std::array<int32_t, 7> pot_snap_{};
    uint32_t flash_until_ = 0;    ///< shade number flashing
    // CPU load meter: audio blocks over 90 % of their time budget (or arriving late) flash LED 2 red
    volatile bool overload_ = false;
    uint32_t overload_until_ = 0;
    uint32_t audio_t_prev_ = 0;
    uint8_t flash_count_ = 0;
    uint32_t flash_t0_ = 0;
    uint32_t trig_blink_until_ = 0;
};

} // namespace kastle2
