# Kastle Crescent — UI decisions

Status: **design draft v0.4** (all UI questions resolved). **[D]** = decided, **[P]** = proposal waiting for sign-off, **[Q]** = open question.

## 1. Principles **[D]**

1. **Keep FX Wizard's layout.** Everything that isn't effect-specific stays where FX Wizard has it: the LFO and
   rungler, tempo/rhythm, input/output gain, the patch points.
2. **Every effect uses the same 5 + 3 + 2 controls.** Five effect parameters (TIME, FEEDBACK, AMOUNT, X, Y), all on
   the NORMAL layer; three attenuverters (for TIME, FEEDBACK, AMOUNT), each on **SHIFT + the knob it modulates**;
   and two global controls on MODE (REVERB, DRY/WET). **[D, revamp]**
   Only TIME, FEEDBACK and AMOUNT have CV inputs, so anything worth patching goes there; X and Y are set-and-forget
   (reachable by the LFO-MOD mapping only). The panel prints of POT_1 / POT_2 (TIME MOD / FEEDBACK MOD) and the
   SHIFT prints FILTER / STEREO no longer match: see the table.
3. **Colour = effect, shade = a *discrete* variation.** Shades are used only for things that don't morph
   smoothly (modes, body materials, recording quality). Anything continuous goes on a knob.
4. **No reverb effect.** A Clouds/Beads-style one-knob reverb follows every effect.
5. Controls an effect can't fit get a good fixed default.

## 2. Control map — summary table

"Label" is the existing FX Wizard panel print.

| Pot (label) | NORMAL | SHIFT | MODE (held) |
|---|---|---|---|
| POT_1 (TIME MOD) | **Y**: effect parameter, "stereo / spread / random" family | INPUT GAIN (unchanged) | — (free) |
| POT_2 (FEEDBACK MOD) | **X**: effect parameter, "tone / colour" family | OUTPUT GAIN (moved from SHIFT + POT_5; SDK patch 0002) | **REVERB** (one knob) |
| POT_3 (LFO MOD) | LFO MOD | RHYTHM | — (free) |
| POT_4 (AMOUNT) | **AMOUNT**: effect parameter | **AMOUNT MOD** (attenuverter, AMOUNT CV) | **PITCH / TUNE** (±24 st, noon detent): Beady, Cloudy (GRANULAR, STRETCH), Dryads, Tryads |
| POT_5 (TIME) | **TIME**: effect parameter | **TIME MOD** (attenuverter, PITCH_1 / PITCH_2 S&H) | **SIZE** (Beady, independent of TIME) / **BODY / Z** (Dryads, Tryads: continuous body morph) |
| POT_6 (FEEDBACK) | **FEEDBACK**: effect parameter | **FEEDBACK MOD** (attenuverter, FEEDBACK CV) | **DRY/WET** |
| POT_7 (LFO) | LFO | TEMPO | — (free) |

MODE + POT_7 = SWING (unchanged).

**Naming rule for X and Y [D]:** X is always the effect's **tone / texture / colour** parameter, Y its
**stereo / spread / randomness** parameter whenever the effect has one (they no longer sit on the FILTER / STEREO
prints since the revamp).

### Effect parameters at a glance (with Cloudy Spectral deferred)

| Effect (colour) | TIME | FEEDBACK | AMOUNT | X (POT_2) | Y (POT_1) | Shades | TRIG IN |
|---|---|---|---|---|---|---|---|
| **Beady** (orange) | TIME (how far back); top 15 % = delay mode. SIZE = MODE+TIME, PITCH = MODE+AMOUNT | FEEDBACK | DENSITY | SHAPE (SQR→DECAY→BELL→SWELL) | RANDOM (time/size/pitch/shape jitter + auto-pan) | COLD · SUNNY · TAPE · SCORCH (quality) | Freeze |
| **Cloudy** (white) | POSITION / TIME (Loop) | DENSITY / FEEDBACK (Stretch & Loop) | SIZE | TEXTURE | STEREO spread | GRANULAR · STRETCH · LOOP DLY × HI-FI/LO-FI (6) | Freeze |
| **Ringy** (gold) | DAMPING | POSITION | STRUCTURE | BRIGHTNESS | TUNE (±24 st on top of PITCH_1) | MODAL only (1 shade) | Strum |
| **Dryads** (green) | RATIO | DRIVE | COUPLE | FILTER | CYCLE | none: BODY morph over 15 pairs on **Z** (MODE+TIME) | Kick (noise strike); gate held = sustain |
| **Tryads** (turquoise) | RATIO (11 voicings) | DRIVE | COUPLE | FILTER | CYCLE | none: BODY morph over 17 triples on **Z** (MODE+TIME) | Kick (noise strike); gate held = sustain |
| **Bark** (brown) | RATE (sample-rate reduction, off at CCW) | BIAS (FOLD in DRYAD mode) | DRIVE (BITS in BITCRUSH) | TONE (LP ← flat → HP) | SPREAD (L/R bias opposition) | S-CURVE · HARD CLIP · FOLDBACK · TRI CLIP · SHRED · BITCRUSH · DRYAD | — (unused) |
| **Sap** (purple) | per mode (below) | per mode | per mode | per mode's 4th knob | WIDTH | LATEX · WOUND · CONE · SLICE · BURL | Hold (freeze the internal modulators) |
| **Delay** (red) | TIME (hybrid sync/free) | FEEDBACK | WEAR (Tape) / SKEW (Ping Pong) | TONE | WIDTH | TAPE · PING PONG | Freeze (infinite repeat) |

Global, all effects: **REVERB** = MODE+POT_2, **DRY/WET** = MODE+POT_6.

### Knob response (as implemented)

**U** = unipolar (CCW = none/min → CW = max). **B** = bipolar (noon = neutral, the two sides do opposite or different
things). **N** = two zones split at noon (each half has its own law). **Zones** = more than two regions along the
travel. **S** = stepped. Percentages are of the knob travel.

| Effect | TIME | FEEDBACK | AMOUNT | X | Y |
|---|---|---|---|---|---|
| **Beady** | **Zones**: 0–85 % granular, how far back (U); 85–100 % = delay mode, 8 synced steps (S) | **U** | **B**: noon (±3 %) = one grain per clock; towards CCW = regular grains, faster; towards CW = random grains, faster. *Delay mode:* CCW = clock-div ratio (S), CW = L/R time spread | **U**: grain shape SQUARE → DECAY → BELL → SWELL (no envelope below ~12 %) | **B**: noon = off; CW = steady random spread; CCW = sparse random jumps. *Delay mode:* CCW = darker tone, CW = time/pitch drift |
| **Cloudy** | GRANULAR / STRETCH: **U** (position in the buffer). LOOP: **N**: CCW half = synced note values (longest at CCW), CW half = free time (15 ms → max) | GRANULAR: **B** like Beady's density. STRETCH / LOOP: **U** feedback | **U** (grain size / window / loop length) | **Zones**: 0–37 % low-pass opens; 37–75 % high-pass closes in; 75–100 % diffuser (GRANULAR: grain shape on the lower 75 %) | **U** stereo spread |
| **Ringy** | **U** damping (CW = longer) | **U** position | **U** structure | **U** brightness | **B**: TUNE ±24 st, noon detent; ±1 st fine zone within ±10 % of noon |
| **Dryads** | **N**: CCW → noon = −12 → +7 st, noon → CW = +7 → +24 st (Body B vs A) | **U** | **Zones**: 4 coupling regimes (knots at 25/50/75 %; antiphase near 75 %) | **N** (overlapping): low-pass opens up to ~55 %, high-pass rises from ~45 % | **Zones**: < 34 % pluck/sustain, 34–72 % vactrol sag cycles, > 72 % fast/chaotic |
| **Tryads** | **Zones**: 11 voicings (interpolated) | **U** (per-edge profiles) | **Zones**: 6-knot 3-edge topology | **Zones**: 5-knot per-edge tilt | **Zones**: < 30 % / 30–72 % / > 72 % as Dryads |
| **Bark** | **N**: CCW → noon = off (clean, oversampled); noon → CW = sample-rate reduction 44 kHz → ~1.2 kHz | **U** bias (FOLD on DRYAD) | **U** drive (BITS on BITCRUSH) | **B**: LP ← 45–55 % flat → HP | **U**: 0 = same bias both sides, CW = opposed L/R |

MODE layer: **SIZE** (Beady, MODE+TIME) = **Zones** (Beads law): 0–33 % reverse grains, longest at CCW; 33–100 %
forward grains, 15 ms → ~1 s. **PITCH / TUNE** (MODE+AMOUNT) = **B**: ±24 st, noon detent with a ±1 st fine zone
(Beady: grains only, not delay mode; Cloudy: GRANULAR and STRETCH, not LOOP DLY).

Other knobs: **TIME MOD / FEEDBACK MOD / AMOUNT MOD** = **B** attenuverters (noon ±3 % = off, CW = positive, CCW =
inverted). **REVERB** = **N**: lower half = send 0 → full (decay short), upper half = decay longer and diffusion
denser. **DRY/WET** = **U** crossfade (noon = 50/50). **Z** (Dryads/Tryads) = **U**: continuous BODY morph across 15 / 17 body sets (CW = later sets).

### Attenuverters **[D]**
- Noon = off (±3 % dead zone); clockwise = positive depth; counter-clockwise = inverted.
- The source is FX Wizard's for that knob (internal LFO / rungler + the matching patch input); only the destination changes.
- **X, Y, REVERB and DRY/WET have no attenuverter.** FW 1.7's assignable LFO-MOD destinations could target them later. **[Q]**

### REVERB (MODE+POT_2) **[D]**
A one-knob Beads-style macro. 0 = bypassed (no CPU). Turning up first raises the send, then over the top half
lengthens decay and diffusion. It sits after DRY/WET and is fed by both the dry and the wet signal.
Implementation (`dsp/reverb.hpp`): a fixed-point port of the Clouds reverb (MIT), mixed additively (dry kept at
about −1 dB at full send, wet added; Clouds' own crossfade halved and phase-cancelled the dry). Lower half: send
0 → full, decay 0.5; upper half: decay 0.5 → 0.95 and denser diffusion. Its own 32 KB buffer; ~16–18 % CPU when on. CPU: the reverb core runs at half rate (22 kHz, one iteration per sample pair, [1 2 1]/4 decimation in, linear
interpolation out) with Clouds' line lengths x 11/16, so the room matches Clouds at 32 kHz; the dry path stays at
full rate.

## 3. Buttons

| Gesture | Action | Status |
|---|---|---|
| **MODE tap** (< 1.5 s, no pot touched) | **Next shade** | **[D]** |
| **MODE held, tap SHIFT** | **Previous shade** (MODE pressed first) | **[D]** |
| **SHIFT + MODE held 2 s**, no pot touched | **Next effect**. Each effect remembers its shade. | **[D]** |
| SHIFT held, tap MODE (SHIFT pressed first) | Tap tempo (unchanged) | [D] |
| MODE + POT_2 / POT_5 / POT_6 | REVERB / Z (Dryads, Tryads) / DRY/WET. Touching a pot cancels the MODE-tap shade change. | [D] |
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

**MODE CV input [P]:** selects the shade within the current effect (in FX Wizard it selects the mode). This works well
for stepping through Dryad/Tryad bodies with the LFO.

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
| Dryads | green | 15 |
| Tryads | turquoise | 17 |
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
- **TIME + SIZE macro:** forward grains get longer as TIME increases, and **fully CW crossfades into delay mode**,
  as on Crescent (SIZE ≥ 97 %). Reverse grains (Crescent's SIZE < 33 %) are dropped.
- **DENSITY:** CCW = regular, CW = random. Crescent's noon `NOTE` seeding becomes **one grain per Kastle clock tick**
  (TEMPO / clock input) at the noon detent **[D, v0.1]** — TRIG stays dedicated to freeze (the Kastle can't detect
  whether TRIG is patched).
- **Delay mode (TIME ≥ 85 %)**: tempo-synced, the top of TIME steps through 1/8, 1/4, 3/8, 1/2, 3/4, 1, 1.5, 2 beats
  of the Kastle clock. DENSITY then gives clock-division ratios (CCW) or L/R time spread (CW), X = tap envelope,
  Y = tone (CCW dark) + time/pitch drift (CW). Freeze in delay mode loops the last delay period.
- Changing shade clears the buffer (~25 ms of silence).
- Reverse grains only appear through RANDOM (Y) scatter.
- **Shades = recording quality:** COLD (44 kHz 16-bit), SUNNY (33 kHz 12-bit), TAPE (22 kHz 16-bit soft-clip),
  SCORCH (22 kHz µ-law + wow/flutter). The lower-rate qualities cost less CPU and give longer buffers.
- **SIZE (MODE + TIME)** and **PITCH (MODE + AMOUNT)** are separate knobs again (they were a TIME + SIZE macro and a
  fixed 0 st). Reverse grains are back at SIZE < 33 %. PITCH transposes grains (RANDOM scatters around it); delay
  mode has fixed heads and isn't transposed.

### Cloudy — white (SPECTRAL deferred)
| Shade | TIME | FEEDBACK | AMOUNT |
|---|---|---|---|
| GRANULAR | POSITION | DENSITY | SIZE |
| STRETCH | POSITION | FEEDBACK | SIZE |
| LOOP DLY | TIME | FEEDBACK | SIZE |
- **Shades [D]:** each mode in HI-FI (16-bit) and LO-FI (8-bit µ-law, twice the buffer length): GRANULAR, GRANULAR LO-FI,
  STRETCH, STRETCH LO-FI, LOOP DLY, LOOP DLY LO-FI. The LO-FI shade is the darker one.
- X = TEXTURE, Y = STEREO spread. **PITCH = MODE + AMOUNT** (GRANULAR grains; STRETCH windows read at the pitch ratio
  and are aligned over the pitched span; LOOP DLY has no pitch shifter). Dropped: SMEAR (fixed), GRAIN RND (fixed low),
  Clouds' internal reverb.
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
DAMPING / POSITION / STRUCTURE; X = BRIGHTNESS, Y = TUNE. POSITION is on FEEDBACK so it has a CV input (Rings has
CV on POSITION); BRIGHTNESS takes the tone slot. PITCH_1 = 1 V/oct (C3 when unpatched). TRIG = strum. Polyphony 1.
- **Implementation notes (M4, `dsp/ringy.hpp`):** 16 modes (Rings: up to 64), partials kept below fs/4 so high notes
  have fewer modes; Q capped at 20 000 (longest ring ~1 min). Odd modes → left, even → right (Rings' out/aux).
  On Ringy PITCH_1 is the pitch input, so it no longer modulates TIME (the PITCH_2 stepped S&H still does).
  RESET also drops a strum still in the excitation filter. Estimated ~35–40 % of one core (not yet measured).

### Dryads — green / Tryads — turquoise (separate effects)
- **No shades:** the body materials are on **Z = MODE + TIME**, Crescent's continuous MORPH over Dryads' 15 pairs
  and Tryads' 17 triples of WOOD/SKIN/METAL/REED/TWIN-T; the MODE CV adds to Z. Between two sets the material
  weights interpolate (reed blends in a half-length read; a body between TWIN-T and a waveguide material runs both
  models and crossfades), so turning Z never re-strikes the bodies. Some positions cross a mode-locking jump (as on
  Crescent). CPU: Tryads' worst case is near the top of Z (TWIN-T crossfades, ~79 % emulated).
- TIME = RATIO, FEEDBACK = DRIVE, AMOUNT = COUPLE, X = FILTER, Y = CYCLE amount (pluck → sustain → vactrol → chaos).
- PITCH_1 + **TUNE (MODE + AMOUNT, ±24 st)** = Body A pitch. TRIG = cycle burst (gate high = freeze/sustain).
- **Implementation notes (M5, `dsp/coupled.hpp`, one template for both):** Crescent's FX path, fixed-point per
  sample (waveguides with Q16 fractional length, TWIN-T as a TPT SVF with Q23 states), the vactrol sag governors and
  smoothing in float once per 48-sample block. Levels track Crescent's float reference within a few percent.
  Materials are discrete per shade, so the morph between stops is gone (the old 0..1 MORPH stops become shades).
  TRIG edge = a ~12 ms noise strike into every body (the burst that starts a cycle without input); gate held =
  CYCLE raised to at least 0.9. RESET silences the bodies. As in Crescent, from COUPLE ~0.15 up the bodies sustain
  each other after a single hit, and above ~0.5 thermal noise starts them on its own. The engines live in the shared
  pool (no extra RAM). PITCH_1 is the pitch input here too, so it doesn't modulate RATIO.

### Bark — brown
Crescent's BARK = drive/crush modes + a ring mod page. **The ring mod is dropped.** All 7 drive modes become shades.
- TIME = RATE: a sample-rate reducer before every mode, off from CCW to noon (TIME rests at noon, so the shades
  are heard clean), then down to ~1.2 kHz at CW (Crescent: ~150 Hz, which buried every mode); on BITCRUSH this is its native RATE.
- FEEDBACK = BIAS (FOLD on DRYAD).
- AMOUNT = DRIVE (BITCRUSH: BITS). LEVEL is replaced by automatic gain compensation. Maximum gains are capped
  (S-CURVE 18x, HARD 23x, FOLD 12x, TRI 10x, SHRED 6x; Crescent: 37-90x) so full drive stays around -40 dB of
  aliasing on a 1 kHz tone (2x oversampled); SHRED's saw wrap aliases by nature (~-20 dB).
- X = TONE (bipolar LP ← flat → HP). **[D]**
- Y = SPREAD: amount of L/R opposing bias (Crescent's BIAS is already stereo-opposed; this separates depth from spread).
- **Implementation notes (M6, `dsp/bark.hpp`):** integer shapers (tanh LUT, fold, tri, shred, quantiser, DRYAD
  triode+fold with input sag). The rate reducer is a sample & hold in front of the shaper, the TONE LP after it.
  Automatic gain compensation: a ~35 ms follower sets the wet level to the input level, capped at unity (never
  boosts). BITCRUSH: FEEDBACK = a bias that shifts the quantiser grid (the quantised offset is subtracted, so
  silence stays silent). SPREAD 1 = Crescent's opposed stereo bias, 0 = the same bias on both channels.
  A DC blocker (~7 Hz) follows, since asymmetric curves make DC. RESET clears the filter states.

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
| Shade | TIME | FEEDBACK | AMOUNT | X | Y |
|---|---|---|---|---|---|
| TAPE | TIME | FEEDBACK (0–110 %) | WEAR (drive rises with it) | TONE | WIDTH |
| PING PONG | TIME | FEEDBACK | SKEW (L/R time offset, new) **[D]** | TONE | WIDTH |
TIME uses Crescent's mirrored hybrid law: tempo-synced divisions on the left of noon, free time on the right.

## 6. Trigger input (TRIG IN)
The trigger input's default meaning is **freeze** (gate high = frozen). Some effects have no buffer to freeze, so they get the closest equivalent:
- **Freeze** (Beady, Cloudy): stop writing to the buffer; grains keep playing from the frozen audio.
- **Freeze on Delay** = infinite repeat: feedback is locked at 100 % with no loss and the input is muted. Lift the gate and the
  repeats decay normally again.
- **Strum** (Ringy): a trigger *plucks* the resonator. Rings excites its modes with an internal impulse, so
  it rings at the PITCH_1 pitch even without input audio (like Rings' STRUM jack).
- **Cycle burst** (Dryads/Tryads): kicks the vactrol feedback cycle; holding the gate sustains it.
- **Hold** (Sap): freezes the internal modulators (LFO phase / chaos state), so the sweep stops where it is.
- **RESET input = buffer clear [D]:** a trigger instantly erases the delay/grain memory (Beady, Cloudy, Delay) so all
  echoes stop at once. On the resonators (Ringy, Dryads, Tryads) it damps all ringing. On Sap it resets the modulator phase.
  RESET **also keeps its FX Wizard/Base role** (resetting the rungler/sequencer): one pulse does both. **[D]**
- Bark: TRIG is unused (nothing to freeze). **[D]**

## 7. Persistence
Effect, shade per effect, and pot catch-up in the 256-byte EEPROM via FX Wizard's save logic; MIDI CCs follow
FX Wizard's `cc.hpp`, plus CCs for shade, X, Y, REVERB and DRY/WET. **[P]**

## 8. Open questions
None for the UI. Next step: M0 skeleton (see PORTING.md).
