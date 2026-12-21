# Kastle Crescent — UI decisions

Status: **design draft v0.4** (all UI questions resolved). **[D]** = decided, **[P]** = proposal waiting for sign-off, **[Q]** = open question.

## 1. Principles **[D]**

1. **Keep FX Wizard's layout.** Everything that isn't effect-specific stays where FX Wizard has it: the LFO and
   rungler, tempo/rhythm, input/output gain, the patch points.
2. **Every effect uses the same 6 + 3 controls.** Up to six effect parameters (`POT_1`–`POT_6`: `Y`, `X`, `Z`/extra,
   `AMOUNT`, `TIME`, `FEEDBACK`) on the NORMAL layer; the globals (`REVERB`, `PITCH / TUNE / SPEED`, `DRY/WET`) on SHIFT
   next to the stock Kastle `INPUT GAIN`, `RHYTHM`, `OUTPUT GAIN` and `TEMPO`.
   **All 7 CV jacks are read continuously** (stepped sources like the rungler stay stepped, while continuous sources
   like the triangle LFO or 1 V/oct CV track smoothly): `PITCH_1` (`FREE`) → `POT_1 (Y)`, `PITCH_2` (`STEP`) →
   `POT_2 (X)`, `PARAM_1` (`FEEDBACK`) → `POT_3`, `PARAM_2` (`LFO MOD`) → `SHIFT + POT_4` (`PITCH / TUNE / SPEED`,
   1 V/oct at full CW), `PARAM_3` (`AMOUNT`) → `POT_4`, `MODE` → `POT_5`, `RESET` → `POT_6`. Their attenuverters sit
   uniformly on `MODE + POT_1..6` and `SHIFT + MODE + POT_4`, all defaulting to noon (off). **[D]**
3. **Colour = effect, shade = a *discrete* variation.** Shades are used only for things that don't morph
   smoothly (modes, recording quality). Anything continuous goes on a knob.
4. **No reverb effect.** A Clouds/Beads-style one-knob reverb follows every effect.
5. Controls an effect can't fit get a good fixed default.

## 2. Control map — summary tables

"Label" is the existing FX Wizard panel print.

| Pot (label) | NORMAL | SHIFT | MODE (held) | SHIFT + MODE (held) |
|---|---|---|---|---|
| POT_1 (TIME MOD) | **Y**: shape / stereo family | INPUT GAIN (stock) | **Y MOD** (`PITCH_1` / `FREE` jack) | — |
| POT_2 (FEEDBACK MOD) | **X**: timbre / tone / texture family | **REVERB** (one knob) | **X MOD** (`PITCH_2` / `STEP` jack) | — |
| POT_3 (LFO MOD) | **Z**: **RANDOM** (Beady) / **CYCLE** (Dryads, Tryads) / **DRIVE** (Tape Delay) | RHYTHM (stock) | **Z MOD** (`PARAM_1` / `FEEDBACK` jack) | — |
| POT_4 (AMOUNT) | **AMOUNT**: effect parameter | **PITCH / TUNE / SPEED** (±24 st, noon detent) | **AMOUNT MOD** (`PARAM_3` / `AMOUNT` jack) | **PITCH MOD** (`PARAM_2` / `LFO MOD` jack, 1 V/oct @ CW) |
| POT_5 (TIME) | **TIME**: effect parameter | OUTPUT GAIN (stock) | **TIME MOD** (`MODE` jack) | — |
| POT_6 (FEEDBACK) | **FEEDBACK / DRIVE**: effect parameter | **DRY/WET** | **FEEDBACK MOD** (`RESET` jack) | — |
| POT_7 (LFO) | LFO | TEMPO (stock) | SWING (stock) | — |

**Naming rules [D]:** `POT_2 (X)` is consistently **timbre / tone / texture**; `POT_1 (Y)` is consistently **shape / stereo**;
`POT_6 (FEEDBACK)` carries **FEEDBACK / DAMPING / DRIVE**; `SHIFT + POT_4` carries **PITCH / TUNE / SPEED** on every pitched/varispeed effect.

### Effect parameters & knob curves (knobs as rows, instruments as columns)

**Curves:** **U** = unipolar (CCW = min → CW = max). **B** = bipolar (noon = neutral, two sides do opposite/different
things). **N** = two zones split at noon (each half has its own law). **Zones** = more than two regions along the
travel. **S** = stepped. Percentages are of knob travel.

| Knob | Beady *(orange)* | Cloudy *(white)* | Ringy *(gold)* | Dryads *(green)* | Tryads *(turquoise)* | Bark *(brown)* | Delay *(red)* |
|---|---|---|---|---|---|---|---|
| **POT_5 (TIME)** | **TIME** — **Zones**: 0–85 % granular position (**U**); 85–100 % delay, 8 synced steps (**S**) | **POSITION / TIME** — *Gran/Stretch:* **U** position; *Loop:* **N** (CCW synced, CW free 15 ms → max) | **POSITION** — **U** | **RATIO** — **N**: CCW→noon −12→+7 st, noon→CW +7→+24 st (B vs A) | **RATIO** — **Zones**: 11 voicings (interpolated) | **RATE** — **N**: CCW→noon off (2× OS); noon→CW SRR 44 → ~1.2 kHz | **TIME** — **N**: CCW synced (2 → 1/32 beat); CW free (25 ms–1 s Tape / 10 ms–0.74 s PP) |
| **POT_6 (FEEDBACK)** | **FEEDBACK** — **U** | **DENSITY / FEEDBACK** — *Gran:* **B** density; *Stretch/Loop:* **U** feedback | **DAMPING** — **U** (CW = longer) | **DRIVE** — **U** | **DRIVE** — **U** (per-edge profiles) | **DRIVE / BITS** — **U** drive (1×–90.5×; BITS on CRUSH) | **FEEDBACK** — **U** (0–110 % soft-sat Tape / 0–99 % PP) |
| **POT_4 (AMOUNT)** | **SIZE** — **Zones**: 0–33 % reverse (longest CCW); 33–100 % forward 15 ms → ~1 s | **SIZE** — **U** (grain size / window / loop length) | **STRUCTURE** — **U** | **COUPLE** — **Zones**: 4 coupling regimes (knots 25/50/75 %; antiphase ~75 %) | **COUPLE** — **Zones**: 6-knot 3-edge topology | **BIAS / FOLD** — **U** bias (FOLD on DRYAD) | **WEAR / SKEW** — *Tape:* **U** WEAR; *PP:* **B** SKEW (noon sym; CCW shortens L, CW shortens R) |
| **POT_2 (X — timbre/tone)** | **DENSITY** — **B**: noon (±3 %) 1/clock, CCW regular, CW random (*Delay:* CCW div **S**, CW L/R spread) | **TEXTURE** — **Zones**: 0–37 % LP, 37–75 % HP, 75–100 % diffuser (*Gran:* shape on 0–75 %) | **BRIGHTNESS** — **U** | **FILTER** — **N** (overlapping): LP opens to ~55 %, HP rises from ~45 % | **FILTER** — **Zones**: 5-knot per-edge tilt | **TONE** — **B**: LP ← 45–55 % flat → HP | **TONE** — *Tape:* **N** (LP → warm → airy HP); *PP:* **U** loop LP |
| **POT_1 (Y — shape/stereo)** | **SHAPE** — **U**: SQR → DECAY → BELL → SWELL (*Delay:* tap env > ~12 %) | **STEREO** — **U** stereo spread | **WIDTH** — **U**: 0 = mono, 1 = odd/even stereo | **BODY** — **U** morph across 15 body pairs | **BODY** — **U** morph across 17 body triples | **SPREAD** — **U**: 0 = same bias L/R, CW = opposed L/R | **WIDTH** — **U**: 0 = mono, 1 = full stereo / bounce |
| **POT_3 (Z — extra)** | **RANDOM** — **B**: noon off, CW jitter, CCW outliers (*Delay:* CCW dark, CW drift) | — | — | **CYCLE** — **Zones**: <34 % pluck/sust, 34–72 % vactrol sag, >72 % chaos | **CYCLE** — **Zones**: <30 % / 30–72 % / >72 % as Dryads | — | **DRIVE** *(Tape only)* — **U** (0 → +22 dB preamp/bias sat) |
| **SHIFT + POT_2** | **REVERB** — **N** (0–50 % send, 50–100 % decay + diffusion) | **REVERB** — **N** | **REVERB** — **N** | **REVERB** — **N** | **REVERB** — **N** | **REVERB** — **N** | **REVERB** — **N** |
| **SHIFT + POT_4** | **PITCH** *(grains)* — **B** (±24 st, noon detent) | **PITCH** *(Gran/Stretch)* — **B** (±24 st, noon detent) | **TUNE** — **B** (±24 st, noon detent) | **TUNE** *(Body A)* — **B** (±24 st, noon detent) | **TUNE** *(Body A)* — **B** (±24 st, noon detent) | — | **SPEED** — **B** (±24 st, 0.25×–4× varispeed, 1 V/oct CV) |
| **SHIFT + POT_6** | **DRY / WET** — **U** crossfade | **DRY / WET** — **U** | **DRY / WET** — **U** | **DRY / WET** — **U** | **DRY / WET** — **U** | **DRY / WET** — **U** | **DRY / WET** — **U** |
| **Shades** | COLD · SUNNY · TAPE · SCORCH (4) | GRAN · STRETCH · LOOP × HI/LO-FI (6) | MODAL (1) | none *(BODY on POT_1)* | none *(BODY on POT_1)* | S-CURVE · HARD · FOLD · TRI · SHRED · CRUSH · DRYAD (7) | TAPE *(default)* · PING PONG (2) |
| **TRIG IN** | Freeze | Freeze | Strum | Kick / hold sustain | Kick / hold sustain | — *(unused)* | Freeze *(lossless inf repeat)* |

All 7 **MOD** knobs (`MODE + POT_1..6` and `SHIFT + MODE + POT_4`) are **B** attenuverters (noon ±3 % = off).

### CV jacks (all 7 read continuously)

| Jack (FX Wizard label) | Hardware input | Target parameter | Mod amount (noon = off) |
|---|---|---|---|
| Mid-left top (`FREE`) | `PITCH_1` | **POT_1 (Y)** | `MODE + POT_1` |
| Mid-left bottom (`STEP`) | `PITCH_2` | **POT_2 (X)** | `MODE + POT_2` |
| Bottom-left top (`FEEDBACK`) | `PARAM_1` | **POT_3 (Z)** *(when available)* | `MODE + POT_3` |
| Bottom-left bottom (`LFO MOD`) | `PARAM_2` | **SHIFT + POT_4** *(PITCH / TUNE / SPEED)* | `SHIFT + MODE + POT_4` *(1 V/oct @ CW)* |
| Right top (`AMOUNT`) | `PARAM_3` | **POT_4 (AMOUNT)** | `MODE + POT_4` |
| Right mid (`MODE`) | `MODE` | **POT_5 (TIME)** | `MODE + POT_5` |
| Right bottom (`RESET`) | `RESET` | **POT_6 (FEEDBACK)** | `MODE + POT_6` |

### Attenuverters **[D]**
- Noon = off (±3 % dead zone); clockwise = positive depth; counter-clockwise = inverted.
- All 7 CV jacks are read continuously every UI loop (stepped sources like the rungler remain stepped; triangle LFO and 1 V/oct CV track smoothly).
- **REVERB and DRY/WET have no attenuverter.** **[D]**

### REVERB (SHIFT+POT_2) **[D]**
A one-knob Beads-style macro. 0 = bypassed (no CPU). Turning up first raises the send, then over the top half
lengthens decay and diffusion. It sits after DRY/WET and is fed by both the dry and the wet signal.
Implementation (`dsp/reverb.hpp`): a fixed-point port of the Clouds reverb (MIT), mixed additively (dry kept at
about −1 dB at full send, wet added; Clouds' own crossfade halved and phase-cancelled the dry). Lower half: send
0 → full, decay 0.5; upper half: decay 0.5 → 0.95 and denser diffusion. Its own 32 KB buffer. **It runs on the RP2040's second core** (otherwise idle), one audio block behind:
the audio core hands it each block's mix and adds the wet signal it computed from the previous block (the tail is
~1 ms late; the dry path isn't delayed), so the reverb costs the effects almost no CPU. The reverb core runs at half rate (22 kHz, one iteration per sample pair, [1 2 1]/4 decimation in, linear
interpolation out) with Clouds' line lengths x 11/16, so the room matches Clouds at 32 kHz; the dry path stays at
full rate.

## 3. Buttons

| Gesture | Action | Status |
|---|---|---|
| **MODE tap** (< 1.5 s, no pot touched) | **Next shade** | **[D]** |
| **MODE held, tap SHIFT** | **Previous shade** (MODE pressed first) | **[D]** |
| **SHIFT + MODE held 2 s**, no pot touched | **Next effect**. Each effect remembers its shade. | **[D]** |
| …then **keep SHIFT held** (MODE released) and **press MODE** | **Next effect at each press** (quick cycling; tap tempo is ignored until SHIFT is released; SDK patch 0004) | **[D]** |
| SHIFT held, tap MODE (SHIFT pressed first) | Tap tempo (unchanged) | [D] |
| MODE + POT_1..6 | CV attenuverters for POT_1..6 (Y / X / Z / AMOUNT / TIME / FEEDBACK MOD). Touching a pot cancels the MODE-tap shade change. | [D] |
| SHIFT + MODE + POT_4 | Attenuverter for SHIFT + POT_4 (`PARAM_2` jack, 1 V/oct @ CW). Touching a pot cancels the 2 s effect-change gesture. | [D] |
| SHIFT + POT_2 / POT_4 / POT_6 | REVERB / PITCH-TUNE / DRY/WET (SHIFT + POT_1 / 3 / 5 / 7 = stock INPUT GAIN / RHYTHM / OUTPUT GAIN / TEMPO) | [D] |
| MODE + POT_7 | SWING (unchanged) | [D] |
| SHIFT + MODE held **5 s** | Base settings (moved from 2 s, which now changes the effect) | **[D]** |
| SHIFT + MODE held 10 s | Clear memory (unchanged) | [D] |
| MODE held alone | No action (Base MIDI learn only runs inside the SETTINGS layers, so no change was needed) | **[D]** |

The **press order** tells "previous shade" (MODE first, then SHIFT) apart from tap tempo (SHIFT first,
then MODE).

Implementation notes (from the SDK source): FX Wizard's short-press window is `kModeShortPressUnder` = 1.5 s;
Base enters settings at `kBaseTicksEnterSettings` = 2 s (MIDI learn lives inside SETTINGS). A
**SHIFT+MODE pot layer doesn't exist** in Base (holding both stays in the SHIFT layer), so we need a small patch
to `Base::LayersHandling` that adds a `SHIFT_MODE` layer and moves settings to 5 s ([patches/0001-shift-mode-layer.patch](../patches/0001-shift-mode-layer.patch)). That patch
is kept as a patch file applied to the vendored SDK.

**CV jacks [D]:** all 7 CV jacks are read continuously (stepped sources like the rungler stay stepped; triangle LFO
and 1 V/oct CV track smoothly). `MODE` is TIME's CV input (shades are set from the panel only). `RESET` is FEEDBACK's
CV input (SDK patch 0003 stops it resetting the LFO). `PARAM_2` (`LFO MOD`) is PITCH/TUNE/SPEED's CV input (SDK patch
0005 disables Base `lfo_mod_`).

**Knob pickup (catch) mode [D]:** all knobs across `NORMAL`, `SHIFT`, `MODE`, and `SHIFT+MODE` (both effect
parameters and stock Kastle controls like tempo, rhythm, LFO, and input/output gain) use **pickup mode** instead of
jumping (SDK patch 0006). After switching layers, booting, changing effects, loading from memory, or receiving MIDI CC,
turning a knob holds its stored value until the physical pot reaches (within ~2 %) or crosses that value. `SETTINGS`
layers keep direct selection.

**Reset to noon on boot and effect change [D]:** booting or switching effects (`SHIFT + MODE` 2 s) resets all 6 effect
knobs (`POT_1..6`), `PITCH / TUNE / SPEED` (`SHIFT + POT_4`), and all 7 CV mod amounts (`MODE + POT_1..6`,
`SHIFT + MODE + POT_4`) to **noon** (`POT_HALF`, mod = 0). Global `REVERB` (`SHIFT + POT_2`) and `DRY/WET`
(`SHIFT + POT_6`) are preserved across effect changes.

## 4. LEDs and colours

Three WS2812 RGB LEDs. LED 1 = effect colour at the current shade; LED 2/3 keep FX Wizard's roles (LFO / tempo).
About 4–5 shades per hue can be told apart, so for larger sets the hue is a family hint and **after every
shade change LED 2/3 flash the shade number** (Base's `FlashNumber`, already used for MIDI channels). An effect
change flashes all three LEDs in the new hue.

| Effect | Hue | Shades |
|---|---|---|
| Beady | orange | 4 |
| Cloudy | white | 6 |
| Ringy | gold | 1 |
| Dryads | green | 1 (BODY on POT_1) |
| Tryads | turquoise | 1 (BODY on POT_1) |
| Bark | brown (shown as dim amber/red-orange; hand-tuned against Beady) | 7 |
| Sap | purple | 5 |
| Delay | **red** | 2 |

Red (Delay) and brown (Bark) are close on WS2812s: Bark leans amber, Delay is pure red.

**CPU overload LED (diagnostic):** LED 2 flashes **red** for 250 ms whenever an audio block takes more than 90 %
of its time budget or arrives late (an overrun, heard as a crackle).

**Shade colours [D]:** all shades of an effect stay close to its main colour, even if neighbouring shades are
hard to tell apart; the LED 2/3 number flash identifies the shade.

## 5. Per-effect details

### Beady — orange
- **TIME (`POT_5`):** 0–85 % granular position (how far back); **85–100 % crossfades into tempo-synced delay mode**
  (8 steps: 1/8, 1/4, 3/8, 1/2, 3/4, 1, 1.5, 2 beats of the Kastle clock). Freeze in delay mode loops the last period.
- **SIZE (`POT_4`):** independent Beads SIZE law (0–33 % reverse grains, 33–100 % forward grains 15 ms → ~1 s).
- **DENSITY (`POT_2`):** CCW = regular, CW = random, noon detent = **one grain per Kastle clock tick**. In delay mode:
  CCW = clock-division ratios, CW = L/R time spread.
- **SHAPE (`POT_1`):** SQR → DECAY → BELL → SWELL (delay mode: tap envelope above ~12 %).
- **RANDOM (`POT_3`):** bipolar attenurandomizer (noon = off, CW = scatter, CCW = sparse outliers; delay mode:
  CCW = dark tone, CW = time/pitch drift).
- **PITCH (`SHIFT + POT_4`):** ±24 st grain transposition (not applied in delay mode).
- **Shades = recording quality:** COLD (44 kHz 16-bit), SUNNY (33 kHz 12-bit), TAPE (22 kHz 16-bit soft-clip),
  SCORCH (22 kHz µ-law + wow/flutter). Changing shade clears the buffer (~25 ms of silence).

### Cloudy — white (SPECTRAL deferred)
| Shade | TIME (`POT_5`) | FEEDBACK (`POT_6`) | AMOUNT (`POT_4`) |
|---|---|---|---|
| GRANULAR | POSITION | DENSITY | SIZE |
| STRETCH | POSITION | FEEDBACK | SIZE |
| LOOP DLY | TIME | FEEDBACK | SIZE |
- **Shades [D]:** each mode in HI-FI (16-bit) and LO-FI (8-bit µ-law, twice the buffer length): GRANULAR, GRANULAR LO-FI,
  STRETCH, STRETCH LO-FI, LOOP DLY, LOOP DLY LO-FI. The LO-FI shade is the darker one.
- X (`POT_2`) = TEXTURE, Y (`POT_1`) = STEREO spread. **PITCH = `SHIFT + POT_4`** (GRANULAR grains; STRETCH windows
  read at the pitch ratio and are aligned over the pitched span; LOOP DLY has no pitch shifter). Dropped: SMEAR (fixed),
  GRAIN RND (fixed low), Clouds' internal reverb.
- **Implementation notes (M2, `dsp/cloudy.hpp`):**
  - GRANULAR runs the Beady grain engine in Cloudy mode (as Crescent shares `fx_grain_*`), with a fixed 25 % grain
    jitter, no feedback (FEEDBACK is DENSITY; noon = one grain per clock tick, as on Beady) and Y = pan spread.
    Its LO-FI shade reuses Beady's SCORCH media (half-rate u-law, ~6 s, no wow/flutter).
  - STRETCH / LOOP DLY LO-FI = Clouds-style 2:1 sample-hold into an 8-bit u-law buffer (2.98 s vs 1.49 s HI-FI).
  - Y on STRETCH / LOOP DLY delays the right channel by up to 15 ms (squared law), since their output is mono.
  - X: LP (resonance falls with FEEDBACK) ← flat at 0.375 → HP up to 0.75; the top quarter adds Clouds' stereo diffuser.
  - LOOP DLY TIME uses Crescent's mirrored hybrid law (CCW half: 2 → 1/32 beat synced; CW half: 15 ms → max free);
    the delay glides like tape. Frozen, TIME = loop start and SIZE = loop length (1 %–100 %, cubic).
  - Changing shade or effect clears the buffer (~25 ms of silence).

### Ringy — gold (MODAL only)
`POT_5` = POSITION, `POT_6` = DAMPING, `POT_4` = STRUCTURE, `POT_2` = BRIGHTNESS, `POT_1` = **WIDTH** (0 = mono sum of
odd+even modes, 1 = full odd → L / even → R stereo split), `SHIFT + POT_4` = **TUNE** (±24 st, plus `PARAM_2` CV at
1 V/oct when `SHIFT + MODE + POT_4` is CW). TRIG = strum. Polyphony 1.
- **Implementation notes (M4, `dsp/ringy.hpp`):** 16 modes (Rings: up to 64), partials kept below fs/4 so high notes
  have fewer modes; Q capped at 20 000 (longest ring ~1 min).

### Dryads — green / Tryads — turquoise (separate effects)
- **No shades:** the body materials are on **`POT_1` (BODY)**, Crescent's continuous MORPH over Dryads' 15 pairs
  and Tryads' 17 triples of WOOD/SKIN/METAL/REED/TWIN-T (modulatable by `PITCH_1` via `MODE + POT_1`).
- `POT_5` = RATIO, `POT_6` = DRIVE, `POT_4` = COUPLE, `POT_2` = FILTER, `POT_1` = BODY, **`POT_3` = CYCLE**
  (pluck → sustain → vactrol → chaos; modulatable by `PARAM_1` via `MODE + POT_3`).
- Body A pitch = C3 + **TUNE (`SHIFT + POT_4`, ±24 st + `PARAM_2` CV)**. TRIG = kick (noise strike); gate held = sustain.
- **Implementation notes (M5, `dsp/coupled.hpp`, one template for both):** Crescent's FX path, pure fixed-point integer
  throughout the audio path (waveguides with Q16 fractional length, TWIN-T as a TPT SVF with Q23 states, integer
  vactrol sag governors and ramps in RAM). TRIG edge = a ~12 ms noise strike into every body; gate held = CYCLE raised
  to at least 0.9. The engines live in the shared pool (no extra RAM).

### Bark — brown
Crescent's BARK = drive/crush modes + a ring mod page. **The ring mod is dropped.** All 7 drive modes become shades.
- `POT_5` = RATE: sample-rate reducer before every mode, off from CCW to noon, then down to ~1.2 kHz at CW; on BITCRUSH
  this is its native RATE.
- `POT_6` = **DRIVE** (BITCRUSH: BITS). LEVEL is replaced by automatic gain compensation. Uses full Crescent drive
  gains (S-CURVE 64×, HARD 90.5×, FOLD 36.8×, TRI 45.3×, SHRED 55.7×, DRYAD 90.5× with Tanh triode + direct fold).
- `POT_4` = **BIAS** (FOLD on DRYAD).
- `POT_2` = TONE (bipolar LP ← flat → HP). **[D]**
- `POT_1` = SPREAD: amount of L/R opposing bias.
- **Implementation notes (M6, `dsp/bark.hpp`):** pure-integer shapers and block-rate AGC (tanh LUT, fold, tri, shred,
  quantiser, DRYAD triode+fold with input sag), 2x oversampled half-band FIR, DC blocker (~7 Hz).

### Sap — purple
| Shade | TIME | FEEDBACK | AMOUNT | X |
|---|---|---|---|---|
| LATEX | CENTER | SELF-PM | X-FM | DAMP |
| WOUND | RATE | RESO | GHOST | CENTER |
| CONE | FREQ | BIAS | INDEX | WAVE |
| SLICE | DRIFT | STARVE | CHAOS | SPUTTER |
| BURL | SPIN | VORTEX | MORPH | WHIP |
Rule: TIME = the rate-like control, FEEDBACK = resonance/self-interaction, AMOUNT = depth, X = the remaining
4th knob. Y = WIDTH for all shades.

### Delay — red
| Shade | TIME | FEEDBACK | AMOUNT | X | Y | POT_3 (Z) |
|---|---|---|---|---|---|---|
| TAPE *(default)* | TIME | FEEDBACK (0–110 %) | WEAR | TONE | WIDTH | DRIVE (0 → +22 dB) |
| PING PONG | TIME | FEEDBACK | SKEW (bipolar L/R time offset, noon = symmetric) **[D]** | TONE | WIDTH | — |
- TIME uses Crescent's mirrored hybrid law: tempo-synced divisions on the left of noon, free time on the right.
- **`SHIFT + POT_4` = SPEED** (±24 st, noon detent = `1×`, `0.25×`–`4×` true varispeed motor speed; tracks `PARAM_2` CV at 1 V/oct). Slow speeds stretch the buffer up to 4 s with darker low-ips fidelity and slower wow/flutter; moving speed repitches echoes in real time; when frozen (`TRIG IN`), plays the lossless loop chromatically at 1 V/oct.
- **Implementation notes (`dsp/delay.hpp`):** pure 32-bit fixed-point in the shared 128 KB pool. TAPE uses the full 64 Ki-sample mono ring (up to 1 s at 1×) with slewed time, fractional varispeed transport, independent `DRIVE` (`POT_3`, 1×–12× preamp/bias saturation) and `WEAR` (`POT_4`, wow/flutter, oxide grit, gated hiss/crackle/dropouts, HF erosion), 2-pole LP + 1-pole HP tone stack, and M/S WIDTH spread. PING PONG splits the pool into two 32 Ki-sample lines (0.74 s/side at 1×) with cross-feedback, DC blocker, loop LP, and bipolar SKEW (CCW shortens L down to 0.5×, CW shortens R down to 0.5×). TRIG IN freezes into a lossless varispeed infinite repeat (input muted); changing shade clears incrementally (~35 ms).

## 6. Trigger input (TRIG IN)
The trigger input's default meaning is **freeze** (gate high = frozen). Some effects have no buffer to freeze, so they get the closest equivalent:
- **Freeze** (Beady, Cloudy): stop writing to the buffer; grains keep playing from the frozen audio.
- **Freeze on Delay** = infinite repeat: feedback is locked at 100 % with no loss and the input is muted. Lift the gate and the
  repeats decay normally again.
- **Strum** (Ringy): a trigger *plucks* the resonator. Rings excites its modes with an internal impulse, so
  it rings at its pitch (TUNE + the PITCH jacks) even without input audio (like Rings' STRUM jack).
- **Cycle burst** (Dryads/Tryads): kicks the vactrol feedback cycle; holding the gate sustains it.
- **Hold** (Sap): freezes the internal modulators (LFO phase / chaos state), so the sweep stops where it is.
- **RESET jack = FEEDBACK CV [D, revamp]:** it no longer clears buffers, damps resonators or resets the LFO.
- Bark: TRIG is unused (nothing to freeze). **[D]**

## 7. Persistence
Effect, shade per effect, and pot catch-up in the 256-byte EEPROM via FX Wizard's save logic; MIDI CCs follow
FX Wizard's `cc.hpp`, plus CCs for shade, X, Y, REVERB and DRY/WET. **[P]**

## 8. Open questions
None for the UI. Next step: M0 skeleton (see PORTING.md).
