#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
source "$ROOT/packages/core/test/native-test-common.sh"
gea_require_macos
gea_require_companion_app
OUTPUT_DIR="$ROOT/packages/core/test/.build/gea-companion-native-controls"
BUILD_DIR="$OUTPUT_DIR/generated"
CXX_BIN="${CXX:-clang++}"

mkdir -p "$OUTPUT_DIR"
gea_generate_companion_sources "$BUILD_DIR"

gea_build_native_test \
  "$BUILD_DIR" \
  "$OUTPUT_DIR/gea-companion-native-controls-test" \
  "$ROOT/packages/core/test/test_gea_companion_native_controls_main.cpp" \
  "$ROOT/packages/core/test/fake_companion_device_control.cpp" \
  -framework Foundation

"$OUTPUT_DIR/gea-companion-native-controls-test"
