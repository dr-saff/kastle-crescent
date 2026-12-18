# Kastle Crescent

Custom firmware for **Bastl Kastle 2 / Citadel** with a curated set of effects from
[Crescent](https://github.com/dr-saff/crescent) (the FM-1 firmware), behind an FX-Wizard-style interface.

> **Status: design phase.** No firmware yet. See the design docs below.

## Effects (draft)
| Effect | Colour | Variations (shades) |
|---|---|---|
| Beady | orange | grain shapes: decay, bell, swell, rectangle |
| Cloudy | white | granular, stretch, looping delay, spectral |
| Ringy | gold | excitation positions (or models) |
| Dryad / Tryad | green / turquoise | body-material combinations |
| Bark | brown | 6 distortion/crush curves |
| Sap | purple | LATEX, WOUND, CONE, SLICE, BURL |
| Delay | blue (tbd) | tape, ping pong |

Every effect has the same controls: TIME / FEEDBACK / AMOUNT (meaning depends on the effect) with their three MOD
attenuverters; SHIFT+STEREO = **global one-knob reverb**; SHIFT+FILTER = **dry/wet**. LFO, rungler,
tempo/rhythm, input/output gain and patch points work as in FX Wizard.

## Docs
- [docs/UI.md](docs/UI.md): control map, colours/shades, mappings for each effect, open questions.
- [docs/PORTING.md](docs/PORTING.md): what is reused from Crescent, CPU/RAM budget, build & release plan.

## Hardware notes
RP2040 (2× Cortex-M0+ @ 176 MHz, **no FPU**), 264 KB SRAM, 8 MB flash, 44 kHz stereo codec, 7 pots,
2 buttons, 3 RGB LEDs. The DSP is therefore fixed-point (Q15/Q31), with the reverb on the second core.

## Building (planned)
Built as an app on top of the [Bastl Kastle 2 SDK](https://github.com/bastl-instruments/kastle2) (MIT),
included as a submodule. Releases are published as `.uf2` files and installed with the Kastle's UF2 bootloader.

## License
MIT (see [LICENSE](LICENSE)). Any file copied from Crescent keeps its MPL-2.0 header.
