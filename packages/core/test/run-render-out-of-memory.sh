#!/usr/bin/env bash
set -euo pipefail

# With allocations capped below the layout scratch and the display list, the
# frame is blank and each of the two failures is reported exactly once: callers
# drop the nullptr, so without the messages the screen just stays empty.

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build/render-out-of-memory"
CXX_BIN="${CXX:-clang++}"

mkdir -p "$BUILD_DIR"
export TMPDIR="$BUILD_DIR"
source "$ROOT/packages/core/test/native-test-common.sh"

cat > "$BUILD_DIR/program.cpp" <<'CPP'
void __gea_top_level() {}
CPP

gea_build_native_test \
  "$BUILD_DIR" \
  "$BUILD_DIR/render-out-of-memory" \
  "$ROOT/packages/core/test/test_render_out_of_memory_main.cpp"

output="$("$BUILD_DIR/render-out-of-memory")"
expect_once() {
  local count
  count="$(grep -c "$1" <<<"$output" || true)"
  if [[ "$count" != "1" ]]; then
    echo "FAIL: expected one '$1' report, got $count" >&2
    printf '%s\n' "$output" >&2
    exit 1
  fi
}
expect_once '^\[layout\] scratch: no memory for the children (16384 bytes)'
expect_once '^\[render\] display list: no memory for 2048 commands'
echo "PASS: layout scratch and display list failures are reported once"
