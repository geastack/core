#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build/lottie-program"
CXX_BIN="${CXX:-clang++}"
source "$ROOT/packages/core/test/native-host.sh"

mkdir -p "$BUILD_DIR"

"$CXX_BIN" -std=c++20 -Wall -Wno-deprecated \
  -I "$ROOT/packages/engine" \
  "$ROOT/packages/core/test/test_lottie_program_main.cpp" \
  ${GEA_HOST_CXXFLAGS[@]+"${GEA_HOST_CXXFLAGS[@]}"} \
  -o "$BUILD_DIR/lottie-program-test"

"$BUILD_DIR/lottie-program-test" "$ROOT/packages/core/test/fixtures/lottie"
