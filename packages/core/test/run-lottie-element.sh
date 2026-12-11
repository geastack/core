#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build/lottie-element"
CXX_BIN="${CXX:-clang++}"
export GEA_NATIVE_JOBS="${GEA_NATIVE_JOBS:-2}"
mkdir -p "$BUILD_DIR"
export TMPDIR="$BUILD_DIR"
source "$ROOT/packages/core/test/native-test-common.sh"
cat > "$BUILD_DIR/program.cpp" <<'CPP'
void __gea_top_level() {}
CPP
gea_build_native_test "$BUILD_DIR" "$BUILD_DIR/lottie-element" \
  "$ROOT/packages/core/test/test_lottie_element_main.cpp" \
  "$ROOT/packages/host/host/image.cpp" \
  -DGEA_NATIVE_TEST_REAL_IMAGE_HOST=1
"$BUILD_DIR/lottie-element" "$ROOT/packages/core/test/fixtures/lottie"
