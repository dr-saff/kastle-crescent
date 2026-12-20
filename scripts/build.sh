#!/usr/bin/env bash
# Build the Kastle Crescent firmware (.uf2).
#
# The Bastl Kastle 2 SDK (vendor/kastle2, MIT) is copied into build/sdk, our app (app/KastleCrescent)
# is dropped into its apps/ folder and patches/*.patch are applied, so the vendored submodule is never modified.
#
# Env: PICO_SDK_PATH (Pico SDK 2.x), PICO_TOOLCHAIN_PATH (arm-none-eabi-gcc >= 14.2 bin dir), BUILD_TYPE (Release).
# Usage: scripts/build.sh [target]    (default target: kastle-crescent)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TARGET="${1:-kastle-crescent}"
BUILD_TYPE="${BUILD_TYPE:-Release}"
: "${PICO_SDK_PATH:=$HOME/tools/pico-sdk}"
: "${PICO_TOOLCHAIN_PATH:=$HOME/tools/arm-gnu-toolchain-14.2.rel1-x86_64-arm-none-eabi/bin}"
export PICO_SDK_PATH PICO_TOOLCHAIN_PATH
export PATH="$PICO_TOOLCHAIN_PATH:$PATH"

SDK="$ROOT/build/sdk"
mkdir -p "$ROOT/build"
rsync -a --delete --exclude build "$ROOT/vendor/kastle2/" "$SDK/"
for p in "$ROOT"/patches/*.patch; do
    [ -e "$p" ] || continue
    patch -s -p1 -d "$SDK" < "$p"
done
rm -rf "$SDK/code/src/apps/KastleCrescent"
cp -r "$ROOT/app/KastleCrescent" "$SDK/code/src/apps/KastleCrescent"
mkdir -p "$SDK/code/src/apps/KastleCrescent/dsp"
cp -r "$ROOT/dsp/." "$SDK/code/src/apps/KastleCrescent/dsp/"

cmake -S "$SDK/code" -B "$ROOT/build/fw" -G Ninja -DCMAKE_BUILD_TYPE="$BUILD_TYPE" >/dev/null
cmake --build "$ROOT/build/fw" --target "$TARGET" -j"$(getconf _NPROCESSORS_ONLN)"
mkdir -p "$ROOT/dist"
cp "$ROOT/build/fw/output/kastle2-$TARGET.uf2" "$ROOT/dist/$TARGET.uf2"
# tracked copy named with the short git hash so updates are obvious at a glance
mkdir -p "$ROOT/firmware"
SHA="$(git -C "$ROOT" rev-parse --short HEAD 2>/dev/null || echo nogit)"
rm -f "$ROOT/firmware/$TARGET"*.uf2
cp "$ROOT/dist/$TARGET.uf2" "$ROOT/firmware/$TARGET-$SHA.uf2"
ls -la "$ROOT/dist/$TARGET.uf2" "$ROOT/firmware/$TARGET-$SHA.uf2"
