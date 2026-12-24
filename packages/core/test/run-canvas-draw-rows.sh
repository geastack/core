#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
CXX_BIN="${CXX:-clang++}"
export GEA_NATIVE_JOBS="${GEA_NATIVE_JOBS:-2}"
source "$ROOT/packages/core/test/native-test-common.sh"

run_format() {
  local format="$1"
  local swapped="$2"
  local build_dir="$ROOT/packages/core/test/.build/canvas-draw-rows/$format-$swapped"
  mkdir -p "$build_dir"
  printf 'void __gea_top_level() {}\n' > "$build_dir/program.cpp"
  TMPDIR="$build_dir" GEA_EMBEDDED_NATIVE_PIXEL_PANEL_ENDIAN="$swapped" gea_build_native_test \
    "$build_dir" "$build_dir/canvas-draw-rows" \
    "$ROOT/packages/core/test/test_canvas_draw_rows_main.cpp" "-DGEA_EMBEDDED_PIXEL_FORMAT=$format"
  "$build_dir/canvas-draw-rows"
}

# Standard and high-byte-first RGB565, 32-bit colour, and a packed grayscale.
pids=()
for flags in "0 0" "0 1" "1 0" "3 1"; do
  read -r format swapped <<< "$flags"
  run_format "$format" "$swapped" &
  pids+=("$!")
done
for pid in "${pids[@]}"; do wait "$pid"; done
