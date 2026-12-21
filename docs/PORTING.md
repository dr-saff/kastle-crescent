# Architecture & Porting Notes (v1.0)

This document explains the relationship between **Kastle Crescent** and **[Crescent](https://github.com/dr-saff/crescent)**
(for the Sonicware LIVEN FM-1), how the DSP was ported to the RP2040, and how the firmware is structured and built.

## Filiation with Crescent (FM-1)

Kastle Crescent shares Crescent's DSP designs, parameter laws, physical-modelling material tables, and musical
character, but is a dedicated Kastle 2 firmware built on the [Bastl Kastle 2 SDK](https://github.com/bastl-instruments/kastle2)
(MIT, Pico SDK, C++23, CMake):

- **Different arithmetic target:** Crescent's FM-1 runs on a Cortex-M4F with a hardware single-precision FPU. Kastle 2's
  RP2040 is a **dual Cortex-M0+ @ 176 MHz with no FPU** — software float emulation costs ~50–100 cycles per operation,
  and at 44 kHz each core has ~4,000 cycles per stereo sample.
- **More RAM, no FPU:** RP2040 offers 264 KB SRAM (vs. ~96 KB per Crescent FX slot on FM-1) and 8 MB flash. The
  firmware exploits this with a **128 KB shared audio pool** (re-initialised on effect change, since only one effect
  runs at a time), pure fixed-point (Q15/Q31/Q23) audio loops placed in RAM (`FASTCODE`), and **Core 1** dedicated to
  the global stereo reverb.
- **Crescent as golden reference:** every engine in [`dsp/`](../dsp/) is a header-only, SDK-independent fixed-point
  implementation verified on the host via [`host/`](../host/) tests against Crescent's algorithms and parameter curves.

## Implemented DSP Engines (`dsp/`)

| Header | Crescent origin | v1.0 implementation notes |
|---|---|---|
| [`dsp/beady.hpp`](../dsp/beady.hpp) | `crescent/fx.c` (Beady) | Q15 granular + tempo-synced delay in the shared 128 KB pool; 4 qualities (`COLD`, `SUNNY`, `TAPE`, `SCORCH`), reverse/forward grain sizing, bipolar density & randomizer |
| [`dsp/cloudy.hpp`](../dsp/cloudy.hpp) | `crescent/cloudy_wrap.cc` → MI Clouds (MIT) | Fixed-point `GRANULAR` (reusing Beady's grain core), WSOLA `STRETCH`, and mirrored synced/free `LOOP DLY`, each in 16-bit HI-FI and 8-bit µ-law LO-FI, plus Clouds stereo diffuser |
| [`dsp/ringy.hpp`](../dsp/ringy.hpp) | `crescent/rings_wrap.cc` → MI Rings (MIT) | 16-mode fixed-point modal bank (single voice, partials < `fs/4`, Q ≤ 20,000), odd/even stereo width blend, internal strum |
| [`dsp/coupled.hpp`](../dsp/coupled.hpp) | `lib/osc_dryad.h`, `lib/osc_tryad.h` | Unified templated pure-integer engine for both **Dryads** (15 body pairs) and **Tryads** (17 body triples): Q16 fractional waveguides, Q23 TPT SVF Twin-T, integer CdS vactrol sag governors |
| [`dsp/bark.hpp`](../dsp/bark.hpp) | `crescent/fx.c` (Bark drive/crush) | 7 pure-integer shapers (`S-CURVE`, `HARD`, `FOLD`, `TRI`, `SHRED`, `CRUSH`, `DRYAD` triode+fold with rail sag), 2× oversampled half-band FIR, DC blocker, block-rate AGC |
| [`dsp/sap.hpp`](../dsp/sap.hpp) | `lib/fx_sap.h` (Sap) | Pure-integer Q15/Q23 port of all 5 modes (`LATEX`, `WOUND`, `CONE`, `SLICE`, `BURL`) placement-constructed inside the 128 KB pool (~22 KB total incl. delay lines & LUTs, 0 B extra static RAM) |
| [`dsp/delay.hpp`](../dsp/delay.hpp) | `crescent/fx.c` (Tape / Ping Pong) | Pure 32-bit fixed-point in the 128 KB pool: 64 Ki-sample mono-core varispeed (`0.25×`–`4×`) TAPE with independent `DRIVE` & `WEAR`, or dual 32 Ki-sample PING PONG with bipolar `SKEW` and lossless freeze |
| [`dsp/reverb.hpp`](../dsp/reverb.hpp) | `lib/clouds_reverb.h` → MI Clouds (MIT) | Fixed-point Clouds reverb (4 allpass diffusers + 2 delay loops) running on **Core 1** at half rate (22 kHz, `[1 2 1]/4` decimation in, linear interp out, 11/16 scaled lines) with its own 32 KB buffer |

*Deferred from v1.0:* **Cloudy Spectral** (phase vocoder).

## RP2040 Footprint (v1.0)

Measured from the Release build (`arm-none-eabi-gcc` 14.2, Pico SDK 2.x):

| Region | Used | Capacity | Usage |
|---|---|---|---|
| **FLASH** | ~392 KB | 512 KB | ~75 % |
| **RAM** | ~234 KB | 240 KB | ~95 % *(includes 128 KB shared audio pool + 32 KB reverb buffer)* |
| **FASTCODE** | ~11.5 KB | 16 KB | ~71 % |

## Kastle 2 SDK & Patch Stack (`patches/`)

The vendored SDK submodule (`vendor/kastle2/`) is **never modified directly**. [`scripts/build.sh`](../scripts/build.sh)
copies it into `build/sdk/`, drops `app/KastleCrescent/` and `dsp/` into place, and applies 5 small patches:

1. `0001-shift-mode-layer.patch` — Adds a `SHIFT_MODE` pot layer to `Base::LayersHandling` (for `SHIFT + MODE + POT_4`)
   and moves Base settings entry from 2 s to 5 s (freeing 2 s for effect switching).
2. `0003-reset-jack-no-lfo-reset.patch` — Stops the `RESET` CV jack from resetting the LFO so it can serve as
   `FEEDBACK` CV.
3. `0004-tap-tempo-suppress.patch` — Suppresses tap tempo while `SHIFT` remains held for rapid effect cycling.
4. `0005-param2-jack-no-lfo-mod.patch` — Disables Base's internal `lfo_mod_` on `PARAM_2` (`LFO MOD` jack) so it
   cleanly drives `PITCH / TUNE / SPEED` CV (1 V/oct).
5. `0006-fancypot-pickup.patch` — Adds pickup (catch) mode to `FancyPot` across all 4 performance layers (`NORMAL`,
   `SHIFT`, `MODE`, `SHIFT_MODE`), keeping direct selection in `SETTINGS`.

## Build & Host Tests

- **Firmware build:** `./scripts/build.sh` produces `dist/kastle-crescent.uf2` and stamps
  `firmware/kastle-crescent-<short-sha>.uf2` from the current source commit.
- **Host tests:** `./scripts/host_test.sh` compiles and runs the desktop test harnesses in [`host/`](../host/)
  (`test_beady`, `test_cloudy`, `test_ringy`, `test_coupled`, `test_bark`, `test_sap`, `test_delay`, `test_reverb`)
  with sanitizers enabled.

## Licensing

- **Kastle Crescent** repo: **MIT** ([LICENSE](../LICENSE)).
- **Bastl Kastle 2 SDK** and **Mutable Instruments** (Clouds / Rings) components: **MIT**.
- **[Crescent](https://github.com/dr-saff/crescent)** (FM-1): **MPL-2.0** (file-level copyleft). Any file copied from
  Crescent retains its MPL-2.0 header; fixed-point rewrites in `dsp/` credit their Crescent origins.
