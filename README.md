# Kastle Crescent

Custom firmware for **Bastl Kastle 2 / Citadel** with a curated set of effects from
[Crescent](https://github.com/dr-saff/crescent) (the FM-1 firmware), behind an FX-Wizard-style interface.

> **Status: in progress.** Beady (orange, tested on hardware), Cloudy (white), Ringy (gold), Dryads (green),
> Tryads (turquoise), Bark (brown) and Delay (red: TAPE default, PING PONG) are implemented and
> build to a `.uf2`, with the global reverb (SHIFT + POT_2); Sap is not ported yet. See the design docs below.
>
> **Latest firmware:** [`firmware/`](firmware/) (`kastle-crescent-<hash>.uf2` in the repo, built from that commit),
> or the `kastle-crescent.uf2` asset of the [firmware-latest pre-release](../../releases/tag/firmware-latest),
> rebuilt on every push (`scripts/publish_fw.sh`).

## Effects (draft)
| Effect | Colour | Shades (discrete variations) |
|---|---|---|
| Beady | orange | quality: COLD, SUNNY, TAPE, SCORCH |
| Cloudy | white | GRANULAR, STRETCH, LOOP DLY, each in HI-FI / LO-FI (SPECTRAL deferred) |
| Ringy | gold | MODAL |
| Dryads | green | none (`BODY` continuous morph over 15 pairs on POT_1) |
| Tryads | turquoise | none (`BODY` continuous morph over 17 triples on POT_1) |
| Bark | brown | S-CURVE, HARD CLIP, FOLDBACK, TRI CLIP, SHRED, BITCRUSH, DRYAD |
| Sap | purple | LATEX, WOUND, CONE, SLICE, BURL |
| Delay | red | TAPE, PING PONG |

Every effect puts up to 6 core parameters on the NORMAL layer (`POT_1` = shape/stereo, `POT_2` = timbre/tone/texture,
`POT_3` = `RANDOM` / `CYCLE` / Tape `DRIVE`, `POT_4` = AMOUNT, `POT_5` = TIME, `POT_6` = FEEDBACK/DRIVE).
`SHIFT + POT_2` = **global one-knob reverb**, `SHIFT + POT_4` = **PITCH / TUNE / SPEED**, `SHIFT + POT_6` = **DRY/WET**.
All 7 CV jacks are S&H-stepped on the Kastle clock with attenuverters on `MODE + POT_1..6` and `SHIFT + MODE + POT_4`.
All knobs use **pickup (catch) mode** across performance layers.
MODE / MODE→SHIFT step shades forwards/backwards; holding SHIFT+MODE for 2 s changes the effect (keep SHIFT held and
press MODE to keep cycling). LFO, rungler, tempo/rhythm and input/output gain work as in FX Wizard.

## Docs
- [docs/UI.md](docs/UI.md): control map, colours/shades, mappings for each effect, open questions.
- [docs/PORTING.md](docs/PORTING.md): what is reused from Crescent, CPU/RAM budget, build & release plan.

## Hardware notes
RP2040 (2× Cortex-M0+ @ 176 MHz, **no FPU**), 264 KB SRAM, 8 MB flash, 44 kHz stereo codec, 7 pots,
2 buttons, 3 RGB LEDs. The DSP is therefore fixed-point (Q15/Q31), with the reverb on the second core.

## Building
Built as an app on top of the [Bastl Kastle 2 SDK](https://github.com/bastl-instruments/kastle2) (MIT),
included as a submodule. Releases are published as `.uf2` files and installed with the Kastle's UF2 bootloader.

## License
MIT (see [LICENSE](LICENSE)). Any file copied from Crescent keeps its MPL-2.0 header.
