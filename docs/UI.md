# Kastle Crescent — UI & User Reference (v1.0)

This document describes the complete v1.0 interface of **Kastle Crescent** for **Bastl Kastle 2 / Citadel**, ported
from **[Crescent](https://github.com/dr-saff/crescent)** (FM-1).

## 1. Design Principles & UI Refocus

Stock **FX Wizard** dedicates three of its six main knobs (`TIME MOD`, `FEEDBACK MOD`, `LFO MOD`) to front-panel
modulation attenuverters, leaving only three knobs (`AMOUNT`, `TIME`, `FEEDBACK`) to shape the effect itself.
Crescent's granular, modal, coupled physical-modelling, distortion, and varispeed tape engines need deeper hands-on
control than three knobs can comfortably expose.

Kastle Crescent therefore **refocuses the front panel around direct parameter control**, sacrificing instant
one-handed modulation-depth tweaking on the top layer in exchange for twice as many live sound-shaping knobs:

1. **Keep Kastle 2's stock infrastructure.** Everything that isn't effect-specific stays where FX Wizard has it: the
   LFO and rungler, tempo/rhythm, swing, input/output gain, MIDI, settings, and patchbay layout.
2. **All 6 main knobs (`NORMAL` layer) shape the effect.** Up to six effect parameters (`POT_1`–`POT_6`: `Y`, `X`, `Z`,
   `AMOUNT`, `TIME`, `FEEDBACK`) sit directly on the `NORMAL` layer, following consistent cross-effect roles. The three
   global effect controls (`REVERB`, `PITCH / TUNE / SPEED`, `DRY/WET`) sit on `SHIFT` next to stock Kastle
   `INPUT GAIN`, `RHYTHM`, `OUTPUT GAIN`, and `TEMPO`.
3. **Modulation moves to `MODE + POT` — still full-featured and continuous.** All **7 CV patchbay jacks** are read
   continuously every UI tick (stepped sources like the rungler stay stepped; continuous sources like the triangle LFO
   or 1 V/oct CV track smoothly). Their bipolar attenuverters live uniformly on `MODE + POT_1..6` and
   `SHIFT + MODE + POT_4`, all defaulting to noon (off).
4. **Colour = effect, shade = discrete variation.** Shades are used only for discrete modes or recording qualities that
   don't morph smoothly; anything continuous goes on a knob.
5. **Global reverb instead of a reverb slot.** A Clouds/Beads-style one-knob stereo reverb follows every effect on the
   RP2040's second core.
6. **Pickup mode & clean resets.** All performance knobs use pickup (catch) mode across layers, and booting or
   switching effects resets all 6 effect knobs, `PITCH / TUNE / SPEED`, and all 7 CV mod amounts cleanly to noon.

## 2. Control Map — Summary Tables

"Label" refers to the stock FX Wizard panel print.

| Pot (panel label) | NORMAL | SHIFT | MODE (held) | SHIFT + MODE (held) |
|---|---|---|---|---|
| **POT_1** *(TIME MOD)* | **Y**: shape / stereo / body morph | INPUT GAIN *(stock)* | **Y MOD** (`PITCH_1` / `FREE` jack) | — |
| **POT_2** *(FEEDBACK MOD)* | **X**: timbre / tone / texture | **REVERB** *(global one-knob)* | **X MOD** (`PITCH_2` / `STEP` jack) | — |
| **POT_3** *(LFO MOD)* | **Z**: `RANDOM` (Beady) · `CYCLE` (Dryads, Tryads) · `DRIVE` (Tape Delay) | RHYTHM *(stock)* | **Z MOD** (`PARAM_1` / `FEEDBACK` jack) | — |
| **POT_4** *(AMOUNT)* | **AMOUNT**: effect parameter | **PITCH / TUNE / SPEED** *(±24 st, noon detent)* | **AMOUNT MOD** (`PARAM_3` / `AMOUNT` jack) | **PITCH MOD** (`PARAM_2` / `LFO MOD` jack, 1 V/oct @ CW) |
| **POT_5** *(TIME)* | **TIME**: effect parameter | OUTPUT GAIN *(stock)* | **TIME MOD** (`MODE` jack) | — |
| **POT_6** *(FEEDBACK)* | **FEEDBACK / DRIVE**: effect parameter | **DRY / WET** | **FEEDBACK MOD** (`RESET` jack) | — |
| **POT_7** *(LFO)* | LFO *(stock)* | TEMPO *(stock)* | SWING *(stock)* | — |

**Cross-effect consistency:** `POT_1 (Y)` is always **shape / stereo / body**; `POT_2 (X)` is always
**timbre / tone / texture**; `POT_6 (FEEDBACK)` carries **FEEDBACK / DAMPING / DRIVE**; `SHIFT + POT_4` carries
**PITCH / TUNE / SPEED** on every pitched or varispeed effect.

### Effect Parameters & Knob Curves (knobs as rows, effects as columns)

**Curves:** **U** = unipolar (CCW = min → CW = max). **B** = bipolar (noon = neutral, two sides do opposite/different
things). **N** = two zones split at noon (each half has its own law). **Zones** = more than two regions along the
travel. **S** = stepped. Percentages are of knob travel.

| Knob | Beady *(orange)* | Cloudy *(white)* | Ringy *(gold)* | Dryads *(green)* | Tryads *(turquoise)* | Bark *(brown)* | Sap *(purple)* | Delay *(red)* |
|---|---|---|---|---|---|---|---|---|
| **POT_5 (TIME)** | **TIME** — **Zones**: 0–85 % granular position (**U**); 85–100 % delay, 8 synced steps (**S**) | **POSITION / TIME** — *Gran/Stretch:* **U** position; *Loop:* **N** (CCW synced, CW free 15 ms → max) | **POSITION** — **U** | **RATIO** — **N**: CCW→noon −12→+7 st, noon→CW +7→+24 st (B vs A) | **RATIO** — **Zones**: 11 voicings (interpolated) | **RATE** — **N**: CCW→noon off (2× OS); noon→CW SRR 44 → ~1.2 kHz | **CENTER / RATE / FREQ / DRIFT / SPIN** — **U** (*Burl:* **B** ±89 Hz) | **TIME** — **N**: CCW synced (2 → 1/32 beat); CW free (25 ms–1 s Tape / 10 ms–0.74 s PP) |
| **POT_6 (FEEDBACK)** | **FEEDBACK** — **U** | **DENSITY / FEEDBACK** — *Gran:* **B** density; *Stretch/Loop:* **U** feedback | **DAMPING** — **U** (CW = longer) | **DRIVE** — **U** | **DRIVE** — **U** (per-edge profiles) | **DRIVE / BITS** — **U** drive (1×–90.5×; BITS on CRUSH) | **SELF-PM / RESO / BIAS / STARVE / VORTEX** — *Latex/Slice:* **U**; *Wound/Cone/Burl:* **B** | **FEEDBACK** — **U** (0–110 % soft-sat Tape / 0–99 % PP) |
| **POT_4 (AMOUNT)** | **SIZE** — **Zones**: 0–33 % reverse (longest CCW); 33–100 % forward 15 ms → ~1 s | **SIZE** — **U** (grain size / window / loop length) | **STRUCTURE** — **U** | **COUPLE** — **Zones**: 4 coupling regimes (knots 25/50/75 %; antiphase ~75 %) | **COUPLE** — **Zones**: 6-knot 3-edge topology | **BIAS / FOLD** — **U** bias (FOLD on DRYAD) | **X-FM / GHOST / INDEX / CHAOS / MORPH** — *Latex:* **B**; *others:* **U** | **WEAR / SKEW** — *Tape:* **U** WEAR; *PP:* **B** SKEW (noon sym; CCW shortens L, CW shortens R) |
| **POT_2 (X — timbre/tone)** | **DENSITY** — **B**: noon (±3 %) 1/clock, CCW regular, CW random (*Delay:* CCW div **S**, CW L/R spread) | **TEXTURE** — **Zones**: 0–37 % LP, 37–75 % HP, 75–100 % diffuser (*Gran:* shape on 0–75 %) | **BRIGHTNESS** — **U** | **FILTER** — **N** (overlapping): LP opens to ~55 %, HP rises from ~45 % | **FILTER** — **Zones**: 5-knot per-edge tilt | **TONE** — **B**: LP ← 45–55 % flat → HP | **DAMP / CENTER / WAVE / SPUTTER / WHIP** — *Burl:* **B**; *Cone:* **N** (sine/S&H); *others:* **U** | **TONE** — *Tape:* **N** (LP → warm → airy HP); *PP:* **U** loop LP |
| **POT_1 (Y — shape/stereo)** | **SHAPE** — **U**: SQR → DECAY → BELL → SWELL (*Delay:* tap env > ~12 %) | **STEREO** — **U** stereo spread | **WIDTH** — **U**: 0 = mono, 1 = odd/even stereo | **BODY** — **U** morph across 15 body pairs | **BODY** — **U** morph across 17 body triples | **SPREAD** — **U**: 0 = same bias L/R, CW = opposed L/R | **WIDTH** — **U**: 0 = mono, 1 = full stereo | **WIDTH** — **U**: 0 = mono, 1 = full stereo / bounce |
| **POT_3 (Z — extra)** | **RANDOM** — **B**: noon off, CW jitter, CCW outliers (*Delay:* CCW dark, CW drift) | — | — | **CYCLE** — **Zones**: <34 % pluck/sust, 34–72 % vactrol sag, >72 % chaos | **CYCLE** — **Zones**: <30 % / 30–72 % / >72 % as Dryads | — | — | **DRIVE** *(Tape only)* — **U** (0 → +22 dB preamp/bias sat) |
| **SHIFT + POT_2** | **REVERB** — **N** (0–50 % send, 50–100 % decay + diffusion) | **REVERB** — **N** | **REVERB** — **N** | **REVERB** — **N** | **REVERB** — **N** | **REVERB** — **N** | **REVERB** — **N** | **REVERB** — **N** |
| **SHIFT + POT_4** | **PITCH** *(grains)* — **B** (±24 st, noon detent) | **PITCH** *(Gran/Stretch)* — **B** (±24 st, noon detent) | **TUNE** — **B** (±24 st, noon detent) | **TUNE** *(Body A)* — **B** (±24 st, noon detent) | **TUNE** *(Body A)* — **B** (±24 st, noon detent) | — | — | **SPEED** — **B** (±24 st, 0.25×–4× varispeed, 1 V/oct CV) |
| **SHIFT + POT_6** | **DRY / WET** — **U** crossfade | **DRY / WET** — **U** | **DRY / WET** — **U** | **DRY / WET** — **U** | **DRY / WET** — **U** | **DRY / WET** — **U** | **DRY / WET** — **U** | **DRY / WET** — **U** |
| **Shades** | COLD · SUNNY · TAPE · SCORCH (4) | GRAN · STRETCH · LOOP × HI/LO-FI (6) | MODAL (1) | none *(BODY on POT_1)* | none *(BODY on POT_1)* | S-CURVE · HARD · FOLD · TRI · SHRED · CRUSH · DRYAD (7) | LATEX · WOUND · CONE · SLICE · BURL (5) | TAPE *(default)* · PING PONG (2) |
| **TRIG IN** | Freeze | Freeze | Strum | Kick / hold sustain | Kick / hold sustain | — *(unused)* | Hold *(freeze modulators)* | Freeze *(lossless inf repeat)* |

All 7 **MOD** knobs (`MODE + POT_1..6` and `SHIFT + MODE + POT_4`) are **B** attenuverters (noon ±3 % = off).

### CV Jacks (all 7 read continuously)

| Jack (FX Wizard label) | Hardware input | Target parameter | Mod amount (noon = off) |
|---|---|---|---|
| Mid-left top (`FREE`) | `PITCH_1` | **POT_1 (Y)** | `MODE + POT_1` |
| Mid-left bottom (`STEP`) | `PITCH_2` | **POT_2 (X)** | `MODE + POT_2` |
| Bottom-left top (`FEEDBACK`) | `PARAM_1` | **POT_3 (Z)** *(when available)* | `MODE + POT_3` |
| Bottom-left bottom (`LFO MOD`) | `PARAM_2` | **SHIFT + POT_4** *(PITCH / TUNE / SPEED)* | `SHIFT + MODE + POT_4` *(1 V/oct @ CW)* |
| Right top (`AMOUNT`) | `PARAM_3` | **POT_4 (AMOUNT)** | `MODE + POT_4` |
| Right mid (`MODE`) | `MODE` | **POT_5 (TIME)** | `MODE + POT_5` |
| Right bottom (`RESET`) | `RESET` | **POT_6 (FEEDBACK)** | `MODE + POT_6` |

### Attenuverters
- **Noon = off** (±3 % dead zone) for all 7 CV attenuverters; clockwise = positive depth; counter-clockwise = inverted.
- All 7 CV jacks are read continuously every UI tick (stepped sources like the rungler remain stepped; triangle LFO and
  1 V/oct CV track smoothly).
- `MODE` is `TIME`'s CV input (shades are switched from the panel only). `RESET` is `FEEDBACK`'s CV input (it does not
  reset the LFO or clear buffers). `PARAM_2` (`LFO MOD`) is `PITCH / TUNE / SPEED`'s CV input (Base's internal LFO mod
  is disabled).
- `REVERB` and `DRY/WET` have no CV attenuverter.

### Global REVERB (`SHIFT + POT_2`)
A one-knob Clouds/Beads-style stereo reverb sitting after `DRY/WET` and fed by both the dry and wet signals. At 0 it is
bypassed (no CPU). Turning up through the lower half raises the send (fixed 0.5 decay); the upper half lengthens decay
from 0.5 to 0.95 and increases diffusion.

Implemented in [`dsp/reverb.hpp`](../dsp/reverb.hpp) as a fixed-point port of the Mutable Instruments Clouds reverb
(MIT), mixed additively so the dry signal is preserved. It runs on **RP2040 Core 1** at half rate (22 kHz with
`[1 2 1]/4` decimation in, linear interpolation out, and 11/16 scaled delay lines to match Clouds at 32 kHz), one audio
block behind (~1 ms tail latency, zero dry latency), using its own 32 KB buffer and adding virtually zero CPU load to
Core 0.

## 3. Buttons, Pickup Mode & Resets

| Gesture | Action |
|---|---|
| **MODE tap** (< 1.5 s, no pot touched) | **Next shade** |
| **MODE held, tap SHIFT** | **Previous shade** (`MODE` pressed first) |
| **SHIFT + MODE held 2 s**, no pot touched | **Next effect** (each effect remembers its shade, except Delay always starts on TAPE) |
| …then **keep SHIFT held** (`MODE` released) and **press MODE** | **Next effect at each press** (quick cycling; tap tempo suppressed until `SHIFT` is released) |
| **SHIFT held, tap MODE** (`SHIFT` pressed first) | Tap tempo *(stock)* |
| **MODE + POT_1..6** | CV attenuverters for `POT_1..6` (touching a pot cancels the `MODE`-tap shade change) |
| **SHIFT + MODE + POT_4** | CV attenuverter for `SHIFT + POT_4` (`PARAM_2` jack, 1 V/oct @ CW; touching a pot cancels effect change) |
| **SHIFT + POT_2 / POT_4 / POT_6** | `REVERB` / `PITCH-TUNE-SPEED` / `DRY-WET` (`SHIFT + POT_1/3/5/7` = stock `INPUT GAIN` / `RHYTHM` / `OUTPUT GAIN` / `TEMPO`) |
| **MODE + POT_7** | `SWING` *(stock)* |
| **SHIFT + MODE held 5 s** | Kastle 2 Base settings & MIDI learn *(moved from 2 s)* |
| **SHIFT + MODE held 10 s** | Clear EEPROM memory *(stock)* |

The **press order** distinguishes "previous shade" (`MODE` first, then `SHIFT`) from tap tempo (`SHIFT` first, then
`MODE`).

**Knob pickup (catch) mode:** all knobs across `NORMAL`, `SHIFT`, `MODE`, and `SHIFT+MODE` (both effect parameters and
stock Kastle controls) use **pickup mode** instead of jumping (SDK patch `0006`). After switching layers, booting,
changing effects, loading from memory, or receiving MIDI CC, a knob holds its stored value until the physical pot
reaches (within ~2 %) or crosses that value. `SETTINGS` layers keep direct selection.

**Reset to noon on boot and effect change:** booting or switching effects (`SHIFT + MODE` 2 s) resets all 6 effect
knobs (`POT_1..6`), `PITCH / TUNE / SPEED` (`SHIFT + POT_4`), and all 7 CV mod amounts (`MODE + POT_1..6`,
`SHIFT + MODE + POT_4`) to **noon** (`POT_HALF`, mod = 0). Global `REVERB` (`SHIFT + POT_2`) and `DRY/WET`
(`SHIFT + POT_6`) are preserved across effect changes.

## 4. LEDs & Colours

Three WS2812 RGB LEDs. **LED 1** shows the effect colour at the current shade; **LED 2/3** keep FX Wizard's LFO and
tempo roles. After every shade change, **LED 2/3 flash the shade number** (1-indexed, using Base's `FlashNumber`). An
effect change flashes all three LEDs in the new effect's hue.

| Effect | Hue | Shades |
|---|---|---|
| **Beady** | orange | 4 (`COLD`, `SUNNY`, `TAPE`, `SCORCH`) |
| **Cloudy** | white | 6 (`GRANULAR`, `STRETCH`, `LOOP DLY` × `HI-FI` / `LO-FI`) |
| **Ringy** | gold | 1 (`MODAL`) |
| **Dryads** | green | 1 (`BODY` morph on `POT_1`) |
| **Tryads** | turquoise | 1 (`BODY` morph on `POT_1`) |
| **Bark** | brown *(dim amber/red-orange)* | 7 (`S-CURVE`, `HARD`, `FOLD`, `TRI`, `SHRED`, `CRUSH`, `DRYAD`) |
| **Sap** | purple *(purple / violet / orchid / magenta / indigo)* | 5 (`LATEX`, `WOUND`, `CONE`, `SLICE`, `BURL`) |
| **Delay** | red *(pure red / rose-red)* | 2 (`TAPE`, `PING PONG`) |

**CPU overload indicator:** LED 2 flashes **red** for 250 ms if an audio block exceeds 90 % of its time budget or
arrives late (an overrun).

## 5. Per-Effect Reference

### Beady — orange
- **TIME (`POT_5`):** 0–85 % granular position (how far back); **85–100 % crossfades into tempo-synced delay mode**
  (8 steps: 1/8, 1/4, 3/8, 1/2, 3/4, 1, 1.5, 2 beats of the Kastle clock). Freeze in delay mode loops the last period.
- **SIZE (`POT_4`):** Beads-style SIZE law (0–33 % reverse grains, 33–100 % forward grains 15 ms → ~1 s).
- **DENSITY (`POT_2`):** CCW = regular, CW = random, noon detent = **one grain per Kastle clock tick**. In delay mode:
  CCW = clock-division ratios, CW = L/R time spread.
- **SHAPE (`POT_1`):** `SQR` → `DECAY` → `BELL` → `SWELL` (delay mode: tap envelope above ~12 %).
- **RANDOM (`POT_3`):** bipolar attenurandomizer (noon = off, CW = scatter, CCW = sparse outliers; delay mode: CCW =
  dark tone, CW = time/pitch drift).
- **PITCH (`SHIFT + POT_4`):** ±24 st grain transposition (not applied in delay mode).
- **Shades (recording quality):** `COLD` (44 kHz 16-bit), `SUNNY` (33 kHz 12-bit), `TAPE` (22 kHz 16-bit soft-clip),
  `SCORCH` (22 kHz µ-law + wow/flutter). Changing shade clears the buffer (~25 ms of silence).

### Cloudy — white
| Shade | TIME (`POT_5`) | FEEDBACK (`POT_6`) | AMOUNT (`POT_4`) |
|---|---|---|---|
| **GRANULAR** | POSITION | DENSITY *(bipolar; noon = 1/clock)* | SIZE |
| **STRETCH** | POSITION | FEEDBACK | SIZE |
| **LOOP DLY** | TIME *(CCW synced, CW free)* | FEEDBACK | SIZE *(loop length when frozen)* |

- **Shades:** each mode in **HI-FI** (16-bit) and **LO-FI** (8-bit µ-law, 2:1 sample-hold, twice the buffer length):
  `GRANULAR`, `GRANULAR LO-FI`, `STRETCH`, `STRETCH LO-FI`, `LOOP DLY`, `LOOP DLY LO-FI`. The LO-FI shade is darker.
- **TEXTURE (`POT_2`):** LP (resonance falls with FEEDBACK) ← flat at 37.5 % → HP up to 75 %; 75–100 % adds Clouds'
  stereo diffuser (in GRANULAR, 0–75 % also shapes the grain envelope).
- **STEREO (`POT_1`):** grain pan spread in GRANULAR; up to 15 ms right-channel Haas spread in STRETCH / LOOP DLY.
- **PITCH (`SHIFT + POT_4`):** ±24 st in GRANULAR and STRETCH (unused in LOOP DLY).
- **LOOP DLY TIME** uses Crescent's mirrored hybrid law (CCW half: 2 → 1/32 beat synced; CW half: 15 ms → max free),
  gliding like tape. When frozen, `TIME` = loop start and `SIZE` = loop length (1–100 %, cubic).

### Ringy — gold (MODAL)
- **POSITION (`POT_5`)**, **DAMPING (`POT_6`)**, **STRUCTURE (`POT_4`)**, **BRIGHTNESS (`POT_2`)**, **WIDTH (`POT_1`)**
  (0 = mono sum of odd + even modes, 1 = full odd → L / even → R stereo split), **TUNE (`SHIFT + POT_4`, ±24 st + 1 V/oct
  on `PARAM_2`)**.
- 16 modal filters (partials kept below `fs/4`, Q capped at 20,000 for up to ~1 min decay). `TRIG IN` = internal strum.

### Dryads — green / Tryads — turquoise
- **No shades:** continuous **`BODY` morph (`POT_1`)** sweeps across Crescent's 15 body pairs (Dryads) or 17 body
  triples (Tryads) of Wood, Skin, Metal, Reed, and Twin-T resonators (modulatable by `PITCH_1` via `MODE + POT_1`).
- **RATIO (`POT_5`)**, **DRIVE (`POT_6`)**, **COUPLE (`POT_4`)**, **FILTER (`POT_2`)**, **CYCLE (`POT_3`)** (pluck →
  sustain → vactrol sag → chaos; modulatable by `PARAM_1` via `MODE + POT_3`).
- **TUNE (`SHIFT + POT_4`):** Body A pitch = C3 ± 24 st + `PARAM_2` CV (1 V/oct at full CW).
- **`TRIG IN`:** rising edge injects a ~12 ms noise strike into all bodies; holding the gate sustains the cycle.

### Bark — brown
Seven drive/crush modes from Crescent (the ring-mod page is omitted), each with 2× oversampled half-band FIR, DC
blocker, and block-rate automatic gain compensation:
- **Shades:** `S-CURVE` (64×), `HARD` (90.5×), `FOLD` (36.8×), `TRI` (45.3×), `SHRED` (55.7×), `CRUSH` (bitcrusher),
  `DRYAD` (90.5× Tanh triode + direct fold with input rail sag).
- **RATE (`POT_5`):** sample-rate reducer before every mode — off from CCW to noon, down to ~1.2 kHz at CW.
- **DRIVE / BITS (`POT_6`):** drive gain (bit depth on `CRUSH`).
- **BIAS / FOLD (`POT_4`):** DC bias before the shaper (fold depth on `DRYAD`).
- **TONE (`POT_2`):** bipolar LP ← 45–55 % flat → HP.
- **SPREAD (`POT_1`):** amount of opposing L/R bias for stereo asymmetry.

### Sap — purple
Five experimental stereo phase/chorus/modulation hybrids ported from Crescent's `lib/fx_sap.h` ([`dsp/sap.hpp`](../dsp/sap.hpp),
placement-constructed inside the shared 128 KB pool):

| Shade | TIME (`POT_5`) | FEEDBACK (`POT_6`) | AMOUNT (`POT_4`) | X (`POT_2`) | Y (`POT_1`) |
|---|---|---|---|---|---|
| **LATEX** | CENTER *(0.6–26 ms)* | SELF-PM *(elastic PM + wobble)* | X-FM *(bipolar L/R cross-FM + fb)* | DAMP *(2-pole BBD/tape LP)* | WIDTH *(mono → stereo)* |
| **WOUND** | RATE *(0.25–181 Hz LFO)* | RESO *(bipolar ±resonance)* | GHOST *(dry+AP → dry×AP morph)* | CENTER *(75–3590 Hz formant)* | WIDTH |
| **CONE** | FREQ *(1–776 Hz audio-rate FM)* | BIAS *(bipolar AP center freq)* | INDEX *(FM depth)* | WAVE *(sine/+fb → S&H/−fb)* | WIDTH |
| **SLICE** | DRIFT *(Lorenz speed)* | STARVE *(BBD clock starvation)* | CHAOS *(tap depth 1.5–15.5 ms)* | SPUTTER *(feedback + sputter)* | WIDTH |
| **BURL** | SPIN *(bipolar ±89 Hz SSB shift)* | VORTEX *(bipolar ±feedback)* | MORPH *(SSB → fold → L×R x-ring)* | WHIP *(bipolar env bullwhip)* | WIDTH |

- **`TRIG IN`:** **Hold** — freezes internal modulators (LFO/carrier phase, Lorenz ODE, S&H clock, envelope followers)
  so the sweep or chaos stops in place while audio continues to pass through.

### Delay — red
| Shade | TIME (`POT_5`) | FEEDBACK (`POT_6`) | AMOUNT (`POT_4`) | X (`POT_2`) | Y (`POT_1`) | Z (`POT_3`) |
|---|---|---|---|---|---|---|
| **TAPE** *(default)* | TIME *(CCW synced, CW free 25 ms–1 s)* | FEEDBACK *(0–110 % soft-sat)* | WEAR *(wow/flutter, grit, hiss, dropouts)* | TONE *(LP → warm → airy HP)* | WIDTH *(mono → M/S stereo)* | DRIVE *(0 → +22 dB preamp/bias sat)* |
| **PING PONG** | TIME *(CCW synced, CW free 10 ms–0.74 s)* | FEEDBACK *(0–99 %)* | SKEW *(bipolar L/R offset, noon = sym)* | TONE *(loop LP)* | WIDTH *(mono → full bounce)* | — |

- **SPEED (`SHIFT + POT_4`):** ±24 st (`0.25×`–`4×` true varispeed transport, noon detent = `1×`, 1 V/oct on `PARAM_2`).
  Slow speeds stretch the buffer up to 4 s with darker low-ips fidelity and slower wow/flutter; moving speed repitches
  echoes in real time; when frozen (`TRIG IN`), plays the lossless loop chromatically at 1 V/oct.

## 6. Trigger Input (`TRIG IN`)

- **Beady, Cloudy:** **Freeze** (gate high stops buffer recording; grains/loop keep playing from frozen audio).
- **Delay:** **Lossless freeze** (feedback locked at 100 % with no loss, input muted, varispeed playable at 1 V/oct).
- **Ringy:** **Strum** (excites the modal bank with an internal impulse, even with no audio input).
- **Dryads, Tryads:** **Kick / sustain** (rising edge strikes all bodies; holding the gate sustains the vactrol cycle).
- **Sap:** **Hold** (freezes internal modulators — LFO/carrier phase, Lorenz chaos, S&H, and envelopes — in place).
- **Bark:** unused.

## 7. Persistence & MIDI

- The active effect and per-effect shades are saved to Kastle 2's EEPROM (`Delay` always starts on `TAPE`).
- Stock Kastle 2 Base MIDI learn (`SHIFT + MODE` held 5 s) and CC mappings (`AMOUNT`, `TIME`, `FEEDBACK`, `STEREO`,
  `FILTER`, `AMOUNT_MOD`, `TIME_MOD`, `FEEDBACK_MOD`) are active; receiving MIDI CC disarms pickup on that pot until the
  physical knob crosses the MIDI value.

## 8. Deferred from v1.0

- **Cloudy Spectral** (phase vocoder) is not included in v1.0 and remains a candidate for a future release.
