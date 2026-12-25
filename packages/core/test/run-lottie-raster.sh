#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build/lottie-raster"
CXX_BIN="${CXX:-clang++}"
source "$ROOT/packages/core/test/native-host.sh"

mkdir -p "$BUILD_DIR"

# lottie-web's own frames, the reference the test compares against. Rendered
# into the build dir (git-ignored) rather than committed.
node "$ROOT/packages/core/test/lottie-reference-frames.mjs" \
  "$ROOT/packages/core/test/fixtures/lottie" "$BUILD_DIR/reference" loader heart check

# -O2 so the timing it prints is meaningful.
"$CXX_BIN" -std=c++20 -O2 -Wall \
  -DGEA_EMBEDDED_PIXEL_PANEL_ENDIAN=1 \
  -DGEA_SVG_SCRATCH_STATS=1 \
  -Wno-deprecated \
  -ffunction-sections \
  -fdata-sections \
  -I "$ROOT/packages/core" \
  -I "$ROOT/packages/core/include" \
  -I "$ROOT/packages/engine" \
  -I "$ROOT/packages/engine/vendor/stb" \
  "$ROOT/packages/engine/canvas.cpp" \
  "$ROOT/packages/engine/bitmap_font.cpp" \
  "$ROOT/packages/engine/rasterized_font.cpp" \
  "$ROOT/packages/engine/lottie_player.cpp" \
  "$ROOT/packages/core/test/test_lottie_raster_main.cpp" \
  "${GEA_HOST_LINK_GC[@]}" ${GEA_HOST_CXXFLAGS[@]+"${GEA_HOST_CXXFLAGS[@]}"} \
  -o "$BUILD_DIR/lottie-raster-test"

"$BUILD_DIR/lottie-raster-test" "$ROOT/packages/core/test/fixtures/lottie" "$BUILD_DIR"
# One process per fixture, so each starts with empty scratch.
for name in loader heart check; do
  "$BUILD_DIR/lottie-raster-test" "$ROOT/packages/core/test/fixtures/lottie" "$BUILD_DIR" "$name"
done
