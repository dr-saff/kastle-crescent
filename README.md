# Kastle Crescent

**v1.0** — Custom effects firmware for **Bastl Kastle 2 / Citadel**, bringing a curated suite of 8 stereo DSP
engines and a global dual-core reverb from **[Crescent](https://github.com/dr-saff/crescent)** (the custom firmware
for the Sonicware LIVEN FM-1) to the Kastle 2 hardware.

> **Firmware downloads:** Grab the latest `.uf2` from [`firmware/`](firmware/) (`kastle-crescent-<hash>.uf2`) or from
> [GitHub Releases](../../releases). Flash it via Kastle 2's standard UF2 bootloader.

## What this firmware provides

Kastle Crescent turns Kastle 2 / Citadel into a dedicated multi-effect processor powered by 8 fixed-point stereo
engines — **25 discrete modes/shades** plus continuous multi-body physical-modelling morphing — all feeding a
**global Clouds-style one-knob reverb** running on the RP2040's second core:

| Effect | Colour | Modes / Shades | Character |
|---|---|---|---|
| **Beady** | orange | `COLD` · `SUNNY` · `TAPE` · `SCORCH` | Granular processor & tempo-synced delay with 4 tape/lo-fi recording qualities, reverse/forward grain sizing, clocked/random density, and freeze |
| **Cloudy** | white | `GRANULAR` · `STRETCH` · `LOOP DLY` × `HI-FI` / `LO-FI` | Classic Clouds-inspired granular, WSOLA time-stretch, and mirrored synced/free looping delay with stereo diffuser and freeze |
| **Ringy** | gold | `MODAL` | 16-mode modal resonator with odd/even stereo width, 1 V/oct tuning, and internal strum on `TRIG IN` |
| **Dryads** | green | continuous `BODY` morph (15 pairs) | Dual coupled physical-modelling resonators (Wood / Skin / Metal / Reed / Twin-T) with vactrol sag, chaos, and kick/sustain on `TRIG IN` |
| **Tryads** | turquoise | continuous `BODY` morph (17 triples) | Triple coupled physical-modelling resonators with 3-edge coupling topologies, per-edge tilt/drive, and kick/sustain on `TRIG IN` |
| **Bark** | brown | `S-CURVE` · `HARD` · `FOLD` · `TRI` · `SHRED` · `CRUSH` · `DRYAD` | 2× oversampled waveshaper, bitcrusher, sample-rate reducer, and triode/fold saturation with auto gain compensation and L/R bias spread |
| **Sap** | purple | `LATEX` · `WOUND` · `CONE` · `SLICE` · `BURL` | 5 experimental stereo phase/chorus hybrids: through-zero self-PM flanger, ghost-multiply phaser, 12-stage audio-rate all-pass FM, starved-BBD Lorenz chaos swarm, and Hilbert SSB/wavefold/x-ring whirlpool |
| **Delay** | red | `TAPE` *(default)* · `PING PONG` | True varispeed (`0.25×`–`4×`, 1 V/oct) stereo tape delay with independent drive & wear, or stereo ping-pong delay with skew and lossless freeze |

Every effect retains Kastle 2's stock **LFO, rungler, tempo/rhythm, swing, input/output gain, MIDI, and settings**.

## Filiation with Crescent (FM-1)

Kastle Crescent is the Kastle 2 sibling of **[Crescent](https://github.com/dr-saff/crescent)**, a custom firmware for
the Sonicware LIVEN FM-1. While Crescent runs its effects on a Cortex-M4F with hardware floating point, Kastle 2's
RP2040 has dual Cortex-M0+ cores and **no FPU**.

Every engine in [`dsp/`](dsp/) is a clean-room Q15/Q31 fixed-point port of Crescent's effect designs, knob laws,
material tables, and musical behaviour — verified against host test suites in [`host/`](host/) and paired with a
half-rate stereo Clouds reverb running on Core 1 so the reverb adds almost no CPU load to the active effect.

## UI philosophy: trading front-panel modulation knobs for deeper parameter control

Stock **FX Wizard** dedicates half of its 6 effect knobs (`TIME MOD`, `FEEDBACK MOD`, `LFO MOD`) to front-panel
modulation attenuverters, leaving only 3 knobs (`AMOUNT`, `TIME`, `FEEDBACK`) to shape the effect itself. That works
well for 3-parameter FX, but Crescent's granular, physical-modelling, distortion, and tape engines need deeper hands-on
control to really open up.

Kastle Crescent **refocuses the front panel around sound shaping**:

- **All 6 main knobs (`NORMAL` layer) are effect parameters**, organised consistently across every effect:
  - `POT_1` *(TIME MOD)* → **Y**: shape / stereo / body morph
  - `POT_2` *(FEEDBACK MOD)* → **X**: timbre / tone / texture
  - `POT_3` *(LFO MOD)* → **Z**: extra parameter (`RANDOM` on Beady, `CYCLE` on Dryads/Tryads, `DRIVE` on Tape Delay)
  - `POT_4` *(AMOUNT)* → **AMOUNT**
  - `POT_5` *(TIME)* → **TIME**
  - `POT_6` *(FEEDBACK)* → **FEEDBACK / DRIVE / DAMPING**
- **3 global performance controls on `SHIFT`** (alongside stock Kastle input/output gain, rhythm, and tempo):
  - `SHIFT + POT_2` → **REVERB** (global one-knob Clouds reverb)
  - `SHIFT + POT_4` → **PITCH / TUNE / SPEED** (±24 st with noon detent; 1 V/oct on `PARAM_2`)
  - `SHIFT + POT_6` → **DRY / WET** crossfade
- **Modulation moves off the top layer, not away:** all **7 patchbay CV jacks** are read continuously every UI tick
  (stepped sources like the rungler stay stepped; triangle LFO and 1 V/oct CV track smoothly). Their bipolar
  attenuverters live uniformly on **`MODE + POT_1..6`** and **`SHIFT + MODE + POT_4`** (noon = off). You trade
  instant one-handed modulation-depth tweaking for twice as many live sound-shaping knobs on the panel.
- **Pickup (catch) mode & clean resets:** all performance knobs use pickup mode across layers so parameters never jump
  when switching between `NORMAL`, `SHIFT`, and `MODE`. Booting or changing effects resets all 6 effect knobs,
  `PITCH / TUNE / SPEED`, and all 7 CV mod amounts cleanly to **noon** (preserving global `REVERB` and `DRY/WET`).

### Button gestures at a glance

| Gesture | Action |
|---|---|
| **Tap `MODE`** | Next shade (LED 2/3 flash the shade number) |
| **Hold `MODE`, tap `SHIFT`** | Previous shade |
| **Hold `SHIFT + MODE` (2 s)** | Next effect (keep `SHIFT` held and press `MODE` to cycle rapidly) |
| **Hold `SHIFT`, tap `MODE`** | Tap tempo (unchanged) |
| **Hold `MODE` + turn `POT_1..6`** | Bipolar CV attenuverter for `POT_1..6` (noon = off) |
| **Hold `SHIFT + MODE` + turn `POT_4`** | Bipolar CV attenuverter for `PITCH / TUNE / SPEED` (1 V/oct at full CW) |
| **Hold `SHIFT + MODE` (5 s)** | Kastle 2 Base settings & MIDI learn |
| **Hold `SHIFT + MODE` (10 s)** | Clear EEPROM memory |

## Installing

1. Download `kastle-crescent-<hash>.uf2` from [`firmware/`](firmware/) or [GitHub Releases](../../releases).
2. Connect Kastle 2 / Citadel to your computer over USB while holding the **BOOT** button (inside the enclosure / rear
   access) so it mounts as the `RPI-RP2` USB drive.
3. Drag and drop the `.uf2` file onto `RPI-RP2`. The unit reboots automatically into Kastle Crescent.

You can return to stock Bastl FX Wizard (or any other Kastle 2 firmware) at any time using the same UF2 procedure.

## Documentation

- **[docs/UI.md](docs/UI.md)** — Complete v1.0 user manual: unified control & knob-curve table across all 7 effects,
  CV jack map, gestures, LED codes, per-effect deep dives, and `TRIG IN` behaviour.
- **[docs/PORTING.md](docs/PORTING.md)** — Architecture, Crescent FM-1 porting notes, dual-core & fixed-point design,
  RP2040 resource footprint, and SDK patches.

## Building from source

Built as a standalone app on top of the [Bastl Kastle 2 SDK](https://github.com/bastl-instruments/kastle2) (MIT),
included as a git submodule (`vendor/kastle2`, kept unmodified via `patches/*.patch`).

```bash
git submodule update --init --recursive
./scripts/build.sh        # builds dist/kastle-crescent.uf2 and firmware/kastle-crescent-<hash>.uf2
./scripts/host_test.sh    # runs host-side DSP tests in host/
```

Requires Pico SDK 2.x (`PICO_SDK_PATH`), `arm-none-eabi-gcc >= 14.2` (`PICO_TOOLCHAIN_PATH`), CMake, and Ninja.

## License

MIT (see [LICENSE](LICENSE)). Any code derived from [Crescent](https://github.com/dr-saff/crescent) retains its MPL-2.0
attribution; Mutable Instruments (Clouds / Rings) and Bastl Kastle 2 SDK components are MIT.
