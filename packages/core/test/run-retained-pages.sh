#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build/retained-pages"
CXX_BIN="${CXX:-clang++}"

mkdir -p "$BUILD_DIR"
source "$ROOT/packages/core/test/native-test-common.sh"
echo 'void __gea_top_level() {}' > "$BUILD_DIR/program.cpp"

gea_build_native_test "$BUILD_DIR" "$BUILD_DIR/retained-pages-test" \
  "$ROOT/packages/core/test/test_retained_pages_main.cpp" \
  -DGEA_EMBEDDED_RETAINED_PAGES=1 -DGEA_EMBEDDED_SUBTREE_REVEAL_CHECK=0
"$BUILD_DIR/retained-pages-test"
