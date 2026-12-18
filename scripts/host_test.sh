#!/usr/bin/env bash
# Builds and runs the host DSP tests (UBSan + ASan). Usage: scripts/host_test.sh [--wav]
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build/host
for t in host/test_*.cpp; do
  n=$(basename "$t" .cpp)
  g++ -std=c++17 -O1 -g -Wall -Wextra -Wshadow -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
      -o "build/host/$n" "$t"
  (cd build/host && "./$n" ${1:+wav})
done
