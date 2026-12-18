# Porting & reuse analysis

**Question:** how much Crescent (FM-1) code can be reused as-is, and how much has to be a new project?

## TL;DR
- **New repo: yes.** The firmware is a Kastle 2 *app* built with Bastl's MIT SDK (Pico SDK, C++23, CMake),
  which outputs a `.uf2`. Crescent's build, BSP, screen UI, sequencer and storage do not apply.
- **Little Crescent C compiles unchanged *and* runs fast enough.** Crescent's DSP is written for a Cortex-M4F with
  single-precision FPU. The Kastle 2's RP2040 is a **dual Cortex-M0+ @ 176 MHz with no FPU**. Floating
  point is emulated in software (the RP2040 ROM float routines take roughly 50–100 cycles per add or
  multiply). At 44 kHz each core has about **4,000 cycles per stereo sample**.
- **What we do reuse:** algorithm designs, parameter curves, mode tables, knob semantics, the stable
  presets — and **Crescent's float DSP as the golden reference** for host tests of the fixed-point ports.
- "Kastle 2 is beefier than FM-1" is true for **RAM** (264 KB SRAM, ~210 KB usable for audio, compared with ~96 KB per
  Crescent FX slot) and for flash (8 MB). It is **not true for arithmetic**: per-sample float math is much slower. The
  plan below copes with this with fixed point (Q15/Q31) plus the second core.

## Reuse matrix

| Component (Crescent) | Source | Reuse on Kastle | Work |
|---|---|---|---|
| Beady / Cloudy Granular (`crescent/fx.c`) | original C99, float + int16 ring | algorithm, grain windows, density law | rewrite in Q15; int16 ring buffer carries over directly |
| Cloudy Stretch / Loop / Spectral (`crescent/cloudy_wrap.cc` → MI Clouds) | MI Clouds (MIT), float | structure; MI code as reference | Q15 port of `LoopingSamplePlayer`, WSOLA `Correlator`, and the phase vocoder with a fixed-point FFT (biggest job) |
| Ringy (`crescent/rings_wrap.cc` → MI Rings) | MI Rings (MIT), float | modal resonator design | Q15/Q31 port of the modal bank (fewer modes: 24 → ~16), single voice |
| Dryads / Tryads (`lib/osc_dryad.h`, `lib/osc_tryad.h`) | original, float | complete design: material tables, CdS vactrol governors, morph path | Q4.27 waveguides + SVF; the most numerically sensitive (high-Q feedback) |
| Sap (`lib/fx_sap.h`) | original, float (~42 KiB state) | 5 mode designs, knob tables | Q15 rewrite; the sin/cos tables become `qmath` LUTs |
| Bark (`crescent/fx.c`: 6 distort/crush modes + DRYAD triode/fold drive; the ring-mod page is dropped) | original, float | transfer curves, mode set | easy: a Q15 waveshaper per mode, using LUTs; the DRYAD mode needs a rail-sag follower |
| Tape Delay / Ping Pong (`crescent/fx.c`) | original | wear/flutter model, unified TIME law | easy; the FX Wizard delay engine already does most of it in q15 |
| Clouds reverb (`lib/clouds_reverb.h` → MI Clouds `Reverb`) | MI (MIT), float | topology (4 allpass diffusers + 2 delay loops), FxEngine | Q15 port; MI's FxEngine already stores 16-bit samples in its buffer |
| `lib/fastmath.h` | original | the approximation ideas | replaced by Kastle's `common/dsp/math/qmath.hpp` |
| Screen visuals (`sap_viz.h`, `plaity_viz.h`, …), app/plock/seq/arp | original | none | — (Kastle has only 3 RGB LEDs) |
| Host test harness (`tests/`) | original | pattern | new `host/` harness: run the fixed-point engine and compare it with the float reference |

From the **Kastle 2 SDK** (MIT) we reuse as-is: the Base app (LFO, rungler, tempo, gains, MIDI, calibration,
EEPROM, LEDs), `qmath`, `MultiCore`, the audio driver, and the **FX Wizard app as the starting template**
(pot/LED handling, delay buffers, settings, the CC map).

## CPU budget (estimates, fixed point, one core = 100 % at 44 kHz stereo)

| Engine | Core 0 | Core 1 | RAM |
|---|---|---|---|
| Base (LFO, rungler, I/O, LEDs) | ~10 % | — | small |
| Global reverb (Clouds topology, Q15) | — | 15–25 % | 32 KB (16k × int16) |
| Beady | 8–12 % | — | shared audio pool |
| Cloudy Granular | 8–14 % | — | pool |
| Cloudy Looping Delay | 5–8 % | — | pool |
| Cloudy Stretch | 12–18 % | — | pool |
| Cloudy Spectral (**deferred**) | 5 % (overlap-add) | 30–45 % (1024–2048-pt FFT) | ~40 KB |
| Ringy (MODAL only, 16 modes, single voice) | 25–40 % | (can split modes onto core 1) | ~8 KB |
| Dryad | 15–20 % | — | ~9 KB |
| Tryad | 22–30 % | — | ~13 KB |
| Sap (worst mode) | 15–25 % | — | ≤ 42 KB |
| Bark | 3–6 % | — | tiny |
| Delay (tape/ping pong) | 5–10 % | — | pool |

**Plan:** the effect runs on core 0 and the reverb (and the FFT work for Cloudy Spectral) on core 1 via the SDK's `MultiCore`
helper. When REVERB = 0 the reverb is bypassed. Hot loops go in RAM with `FASTCODE`; no float in the audio
path except during initialisation and control-rate (~1 kHz) parameter computation.

**Risk ranking** (Cloudy Spectral is deferred): Ringy > Tryad > reverb + heavy effect running together. Mitigations: smaller FFT,
fewer modes, running some engines at 22 kHz with decimation (a Clouds-like lo-fi character, which suits the
"cold" sound).

## RAM plan
264 KB SRAM total. Base + stacks + code in RAM: about 40 KB. Reverb: 32 KB. **Shared audio pool: about 160 KB**,
re-initialised on every effect change (only one effect runs at a time):
- Granular buffers: 160 KB of int16 stereo ≈ **1.8 s** at 44 kHz (or 3.6 s using Clouds-style 8-bit µ-law).
- Delay: ≈ 1.8 s stereo, or more at reduced bandwidth / 12-bit packing.

## Licensing
- Kastle 2 SDK: MIT. Mutable Instruments code: MIT. This repo: **MIT**.
- Crescent is **MPL-2.0** (file-level copyleft). Any Crescent *file* copied over must keep its MPL-2.0 header
  and stay MPL-2.0 (MPL allows it alongside MIT code). Fixed-point rewrites made from the *design* are new files.
  Where Crescent code is wholly owned by the Crescent project, the owner can also relicense it to MIT.
- The Bastl app ID must come from the community range 0x10–0x9F, registered by a PR to `APP_LIST.md`.

## Build & release
- `vendor/kastle2/`: git submodule pinned to a `bastl-instruments/kastle2` release.
- `app/KastleCrescent/`: our app (the same layout as `code/src/apps/FxWizard`), symlinked into the SDK's
  `code/src/apps/` by `scripts/build.sh` (no edits to the vendored SDK).
- `dsp/`: header-only fixed-point engines, with no SDK dependency so that they build on the host as well.
- `host/`: desktop harness: WAV in → engine → WAV out, plus comparisons against Crescent's float reference.
- CI (GitHub Actions): `arm-none-eabi-gcc` + Pico SDK, which produces `kastle-crescent-<ver>.uf2` attached to GitHub
  Releases. Installation is Kastle's normal UF2 bootloader drag-and-drop (or Bastl's web updater, if it accepts
  third-party UF2s).

## Milestones
1. **M0 — Skeleton:** an FX Wizard clone renamed, with the new pot map (including the SHIFT+MODE layer patched into
   Base), shade/effect gestures and LED colours; Delay (reusing FX Wizard's delay) + Bark. Proves the UI on hardware.
2. **M1 — Global reverb** on core 1, with CPU profiling (GPIO toggle / cycle counter).
3. **M2 — Beady + Cloudy Granular/Loop/Stretch** (shared grain pool).
4. **M3 — Sap, Dryad, Tryad.**
5. **M4 — Ringy.**
6. **Later — Cloudy Spectral** (deferred by decision; only if the CPU budget allows).
