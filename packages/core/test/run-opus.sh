#!/usr/bin/env bash
# The `Opus` host API: AudioToolbox decoding on Apple hosts, the unsupported
# fallback elsewhere.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build"
CXX_BIN="${CXX:-clang++}"
mkdir -p "$BUILD_DIR"
SOURCES=("$ROOT/packages/core/test/test_opus.cpp" "$ROOT/packages/host/host/opus.cpp")
EXTRA=()
if [[ "$(uname)" == "Darwin" ]]; then
  SOURCES+=("$ROOT/packages/host/host/opus_apple.mm")
  EXTRA+=(-fobjc-arc)
fi
"$CXX_BIN" -std=c++20 -O1 -I"$ROOT/packages/host/include" "${EXTRA[@]}" "${SOURCES[@]}" -o "$BUILD_DIR/opus"
"$BUILD_DIR/opus"
