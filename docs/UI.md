# Kastle Crescent — UI decisions

Status: **design draft v0.1** (nothing implemented yet). Decisions marked **[D]** are settled;
**[P]** are proposals waiting for sign-off; **[Q]** are open questions.

## 1. Principles

1. **FX Wizard muscle memory.** Anything that is not effect-specific stays where FX Wizard puts it:
   the LFO, the rungler/pattern generator, tempo/rhythm, input/output gain, patch points, button gestures. **[D]**
2. **Same 3 + 3 + 2 controls for every effect.** Three effect-specific knobs (TIME, FEEDBACK, AMOUNT),
   three modulation attenuverters (one per knob), and two global controls (REVERB, DRY/WET). **[D]**
3. **Colour = effect, shade = variation.** Fewer effects than FX Wizard's 9; each owns a hue, and its
   variations (modes, grain shapes, bodies…) are shades of that hue. **[D]**
4. **No reverb effect.** One Clouds/Beads-style one-knob reverb sits on the output of every effect. **[D]**
5. Controls an effect cannot fit are **fixed to a good default, folded into a macro, or become a shade**,
   never hidden behind extra button + pot combinations. **[D]**

## 2. Global control map

The panel labels stay FX Wizard's. "A/B/C" are the effect-specific parameters from §5.

| Pot | NORMAL (FX Wizard → Kastle Crescent) | SHIFT (FX Wizard → Kastle Crescent) |
|---|---|---|
| POT_1 | TIME MOD → **A MOD** (attenuverter for TIME) | INPUT GAIN → *unchanged* |
| POT_2 | FEEDBACK MOD → **B MOD** (attenuverter for FEEDBACK) | STEREO → **REVERB** (one-knob global reverb) |
| POT_3 | LFO MOD → *unchanged* | RHYTHM → *unchanged* |
| POT_4 | AMOUNT → **C** (effect parameter, see §5) | AMOUNT MOD → **C MOD** (attenuverter for AMOUNT) |
| POT_5 | TIME → **A** (effect parameter) | OUTPUT GAIN → *unchanged* |
| POT_6 | FEEDBACK → **B** (effect parameter) | FILTER → **DRY/WET** |
| POT_7 | LFO (rate/shape) → *unchanged* | TEMPO → *unchanged* |

MODE layer (MODE held + pot): POT_7 = SWING, unchanged. No other MODE + pot combinations. **[D]**

### Attenuverters **[D]**
- Noon = no modulation; clockwise = positive depth, counter-clockwise = inverted. A centre dead zone
  (about ±3 %) so "off" is easy to find.
- The source is the same one FX Wizard routes to that MOD knob (internal LFO / rungler plus the matching
  patch input). Kastle Crescent changes only the destination.
- Modulation is added to the knob position, then clamped to 0–1, before the parameter's own curve.

### What we give up
- **DRY/WET cannot be modulated** (FX Wizard's AMOUNT could). FW 1.7's assignable LFO MOD destinations
  may bring it back as one of the destinations. **[Q]**
- **STEREO width and FILTER are gone.** Every effect gets a fixed, well-chosen stereo image; the
  reverb provides the space. Bark keeps an internal tone at a fixed setting.

### REVERB (SHIFT + POT_2) **[P]**
One knob, Beads-style macro: 0 = off (bypassed, saves CPU), then send amount rises first, and in the
second half the decay and diffusion lengthen while high damping opens a little. It sits after DRY/WET,
so it also adds space to the dry signal, which is how Beads' reverb works. It is fed from the effect output
**and** the dry path, so a fully dry setting can still have reverb.

## 3. Buttons and effect/shade selection **[P]**

| Gesture | Action |
|---|---|
| MODE tap (< 1.5 s, no pot touched) | Next **shade** of the current effect (wraps). This is the frequent action, so it gets the fast gesture. |
| **SHIFT long press alone** (≥ 0.8 s, released without touching a pot or MODE) | Next **effect** (wraps). Each effect remembers its last shade. |
| MODE CV input | Selects the **shade** within the current effect (FX Wizard's CV selects the mode). Sweeping it with the LFO steps through bodies, grain shapes, etc. |
| MODE held + POT_7 | SWING (unchanged). |
| MODE hold > 1 s | MIDI learn (Base, unchanged). |
| SHIFT held + MODE taps | Tap tempo / MIDI channel taps (Base, unchanged). |
| SHIFT + MODE hold 2 s / 10 s | Settings / clear memory (Base, unchanged). |

Gestures already taken in Base and FX Wizard (checked in the SDK source): MODE tap = next mode (FX Wizard
`kModeShortPressUnder` = 1.5 s); MODE hold > 1 s = MIDI learn; SHIFT + MODE hold 2 s = settings
(`kBaseTicksEnterSettings`). So **"long press SHIFT+MODE" is not available**. **SHIFT pressed on its own and
released without touching anything else is not used by Base**, which leaves it free for switching effects.

Why this split: shade counts can grow (Dryad bodies ≈ 10, Tryad's 17-stop path, Bark 6), and cycling 10 shades
with a "hold" gesture would be tedious. Switching effects is rarer, so it gets the slower gesture.

Alternatives considered: (a) one flat list of all variants (≈ 40, too long to cycle); (b) double-tapping MODE for
the effect (delays every single tap by about 250 ms); (c) a pot range for picking shades (breaks "no mode + pot
combos").

Freeze / trigger actions use the **TRIG input** per effect (§5) and not a button combo.
**[Q]** Is TRIG IN free in FX Wizard's patch-point use, or does it already drive the rungler clock?

## 4. LEDs and colours

Three WS2812 RGB LEDs. **[P]** LED 1 = effect colour at the current shade; LED 2 and LED 3 keep FX
Wizard's roles (LFO / tempo).

**How many shades can you tell apart?** On a WS2812 about **4–5 shades per hue** are reliably distinguishable
(brightness plus a small hue/saturation shift). For larger sets the shade colour is a *family hint* rather
than an exact ID, and the exact index is shown when it changes: **after a shade change, LED 2 and LED 3
flash the shade number** using Base's existing `FlashNumber` (already used for MIDI channels), then
return to LFO/tempo. Effect changes flash all three LEDs in the new effect's hue.

| Effect | Hue **[D]** | Shades |
|---|---|---|
| Beady | orange | 4 |
| Cloudy | white | 4 |
| Ringy | gold | 4 |
| Dryad | green | up to 10 (body pairs) |
| Tryad | turquoise | up to 10 (stops on the 17-stop path) |
| Bark | brown | 6 |
| Sap | purple | 5 |
| Delay | **blue [P]** | 2–3 |

Notes:
- WS2812 LEDs can't show "brown", and dim white looks grey. Shades are therefore done with
  **brightness plus a slight hue/saturation shift**, never brightness alone. Bark's brown is shown as
  dim amber/red-orange. It must look clearly different from Beady's orange, so we hand-tune the colours on real hardware.
- White shades: cool white → neutral → warm white → white with a faint lavender tint.
- Gold and orange are close; gold leans yellow.
- **[Q]** The brief says "7 effects" but lists Dryad and Tryad as separate colours (8 hues). Two options:
  (1) **8 effects**, as in the table; (2) one **Dryad-Tryad** effect whose shades run from green (2-body)
  to turquoise (3-body), which keeps the count at 7. Proposal: (2), because both share the same knob mapping.

## 5. Per-effect mappings

A = TIME (POT_5), B = FEEDBACK (POT_6), C = AMOUNT (POT_4). "Dropped" means the control is fixed at the
default shown, unless noted otherwise.

### Beady — orange
| Pot | Parameter | Note |
|---|---|---|
| A TIME | **TIME + SIZE macro** | Position in the buffer, with grain size scaling along (short times → small grains). |
| B FEEDBACK | **FEEDBACK** **[P]** | The brief had FEEDBACK = DENSITY, which duplicates C. Beady's native 4th knob is FEEDBACK. |
| C AMOUNT | **DENSITY** | Below noon = random grains, above noon = regular (Beads behaviour). |
| Shades | Grain shape: DECAY, BELL, SWELL, RECTANGLE | |
| Dropped | PITCH (0 st), quality fixed to *cold* (clean digital), SIZE as its own control | |
| TRIG IN | Freeze buffer (gate) / trigger a grain in *trigger* density mode | |

**[Q]** In Crescent, Beady's delay mode is reached with SIZE fully clockwise. With SIZE folded into the
TIME macro, should A fully clockwise enter delay mode, or do we drop delay mode (Delay covers it)?

### Cloudy — white
Each shade is one Clouds mode, and the pots follow that mode's own first three controls (K1/K2/K3 in
Crescent), so the knob meanings stay faithful to Clouds.

| Shade | A TIME | B FEEDBACK | C AMOUNT |
|---|---|---|---|
| GRANULAR | POSITION | DENSITY | SIZE |
| STRETCH | POSITION | FEEDBACK | SIZE |
| LOOPING DELAY | TIME | FEEDBACK | SIZE |
| SPECTRAL | SLOT | BLUR | WARP |

- Dropped: PITCH (0 st), TEXTURE (fixed per mode: ~0.5; spectral ~0.3), Clouds' internal reverb (we use
  the global one), BLEND/spread (fixed).
- TRIG IN: **freeze** (gate). In SPECTRAL, a rising edge also captures a new spectral slot.
- **[Q]** SPECTRAL is the most CPU-hungry engine (a fixed-point FFT on core 1). It might ship later, or with a
  smaller FFT (1024 points) — see PORTING.md.

### Ringy — gold
| Pot | Parameter |
|---|---|
| A TIME | **DAMPING** |
| B FEEDBACK | **BRIGHTNESS** |
| C AMOUNT | **STRUCTURE** |
| Shades | **POSITION**: 4 fixed excitation positions (0.1, 0.3, 0.5, 0.75) |
| Dropped | Model fixed to MODAL, polyphony 1 (CPU) |
| PITCH_1 input | 1 V/oct resonator tuning (Kastle's calibrated fast pitch ADC); with nothing patched, tuning = C3 |
| TRIG IN | Strum (excite with the input signal, Rings style) |

**[Q]** Shades as POSITION (as briefed) or as **models** (MODAL / SYMPATHETIC / STRING / FM VOICE)?
The models sound much more different from each other than positions do. Middle ground: 4 shades =
4 models, with POSITION fixed at 0.3 or tied to the LFO.

### Dryad — green / Tryad — turquoise
Coupled 2-body (Dryad) and 3-body (Tryad) physical-model resonators excited by the input.

| Pot | Parameter |
|---|---|
| A TIME | **RATIO** (Body B/A pitch ratio: −12…+24 st, +7 st at noon) |
| B FEEDBACK | **DRIVE** |
| C AMOUNT | **COUPLE + FILTER macro**: coupling rises over the whole range, the body filter opens over the top half |
| Shades | Body combinations (MORPH stops). Dryad: all **10 mixed pairs** of the 5 materials (WOOD, SKIN, METAL, REED, TWIN-T). Tryad: 10 hand-picked stops from its 17-stop 3-material path |
| Dropped | MORPH (as a continuous control, it becomes the shades), CYCLE (fixed ~0.20) |
| PITCH_1 input | Body A fundamental (1 V/oct) |
| TRIG IN | Freeze / CYCLE burst |

### Bark — brown
**[Q] Assumption:** "Bark" is Crescent's **DISTORT** suite (Typhon-inspired distortion + bitcrush).
Please confirm, or tell us which effect it is.

| Pot | Parameter |
|---|---|
| A TIME | **RATE**: sample-rate reduction (period = "time"), off at fully counter-clockwise |
| B FEEDBACK | **BIAS**: asymmetry / even harmonics (new, cheap). On the BITCRUSH shade: **BITS** |
| C AMOUNT | **DRIVE** |
| Shades | S-CURVE, HARD CLIP, FOLDBACK, TRI CLIP, SHRED, BITCRUSH |
| Dropped | TONE (as briefed; a fixed gentle post-LPF stays in), LEVEL (automatic gain compensation) |

### Sap — purple
Five shades = Sap's five modes. The pots map to that mode's first three knobs in Crescent; the 4th knob is
fixed or folded in.

| Shade | A TIME | B FEEDBACK | C AMOUNT | 4th knob |
|---|---|---|---|---|
| LATEX | CENTER | SELF-PM | X-FM | DAMP fixed 0.5 |
| WOUND | RATE (Crescent K4) | RESO | GHOST | CENTER fixed 0.5 (move it with the LFO via A MOD) |
| CONE | FREQ | BIAS | INDEX | WAVE fixed (sine) |
| SLICE | DRIFT | STARVE | CHAOS | SPUTTER = TRIG IN density |
| BURL | SPIN | VORTEX | MORPH | WHIP fixed 0.5 |

Rule of thumb: TIME gets the rate-like control, FEEDBACK the resonance or self-interaction, AMOUNT the depth.
**[Q]** Sap is the effect the brief left open: is this mapping close to what you want?

### Delay — blue [P]
| Shade | A TIME | B FEEDBACK | C AMOUNT |
|---|---|---|---|
| TAPE | TIME (free or synced to tempo) | FEEDBACK | WEAR (wow/flutter + saturation) |
| PING PONG | TIME | FEEDBACK | WIDTH → spread between L/R taps |
| (optional) DUB | TIME | FEEDBACK | DRIVE in the feedback loop + darker filter |

- TIME uses Crescent's unified delay TIME behaviour: synced divisions of the Kastle tempo, with free time
  between the detents.
- TRIG IN: clear buffer (or "infinite hold" gate).
- **[Q]** Colour (blue suggested) and which delay variants.

## 6. Patch points **[D]**
Unchanged from FX Wizard (LFO tri/pulse out, ENV, CV/GATE/SYNC, TRIG, RESET, PITCH inputs, MIDI).
Additions, only where FX Wizard leaves a jack unused:
- **PITCH_1** → resonator pitch for Ringy, Dryad and Tryad (1 V/oct); in the other effects it adds to A via A MOD.
- **ENV out** → envelope follower of the wet signal (useful for ducking or patching back).
- **TRIG IN** → per-effect action (freeze / strum / clear) as listed in §5.

## 7. Persistence
Store effect, shade per effect, and the last pot positions (with pot catch-up/pickup) in the 256-byte
EEPROM, using FX Wizard's save logic. MIDI CC map follows FX Wizard's `cc.hpp`, plus one CC for shade. **[P]**

## 8. Open questions (summary)
1. 7 or 8 effects: merge Dryad and Tryad? (§4)
2. Beady: FEEDBACK instead of the duplicated DENSITY; what happens to delay mode? (§5)
3. Ringy shades: positions or models? (§5)
4. Bark = DISTORT? (§5)
5. Sap mapping sign-off. (§5)
6. Delay colour and variants. (§5)
7. Is TRIG IN free for per-effect actions? (§3)
8. Cloudy SPECTRAL at launch, or later? (PORTING.md)
9. Gestures: MODE tap = shade, SHIFT long press alone = effect, MODE CV = shade. (§3)
