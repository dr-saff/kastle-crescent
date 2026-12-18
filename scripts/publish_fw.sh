#!/usr/bin/env bash
# Uploads dist/kastle-crescent.uf2 to the rolling GitHub pre-release "firmware-latest" (replacing the previous file),
# so the latest build is downloadable without committing binaries. Run after scripts/build.sh and a push.
set -euo pipefail
cd "$(dirname "$0")/.."
UF2=dist/kastle-crescent.uf2
TAG=firmware-latest
SHA=$(git rev-parse --short HEAD)
NOTES="Latest development build of main (commit ${SHA}, $(date -u +%Y-%m-%d\ %H:%M) UTC). Replaced on every push.
Work in progress: not every effect has been tried on hardware yet.

Flash: put the Kastle 2 in its USB bootloader as in Bastl's firmware-update instructions (an RPI-RP2 drive appears),
then copy kastle-crescent.uf2 onto it."
if gh release view "$TAG" >/dev/null 2>&1; then
  gh release upload "$TAG" "$UF2" --clobber
  gh release edit "$TAG" --notes "$NOTES" --target main >/dev/null
else
  gh release create "$TAG" "$UF2" --prerelease --target main --title "Latest firmware (development build)" --notes "$NOTES"
fi
gh release view "$TAG" --json url -q .url
