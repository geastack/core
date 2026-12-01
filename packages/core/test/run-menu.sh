#!/usr/bin/env bash
# The `Menu` host API: real NSMenus on macOS (host/menu_apple.mm), the inert
# fallback elsewhere.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build"
CXX_BIN="${CXX:-clang++}"
mkdir -p "$BUILD_DIR"
SOURCES=("$ROOT/packages/host/host/menu.cpp")
if [[ "$(uname)" == "Darwin" ]]; then
  "$CXX_BIN" -std=c++20 -O1 -fobjc-arc -I"$ROOT/packages/host/include" -x objective-c++ \
    "$ROOT/packages/core/test/test_menu.cpp" "$ROOT/packages/host/host/menu_apple.mm" -x c++ "${SOURCES[@]}" -o "$BUILD_DIR/menu"
else
  "$CXX_BIN" -std=c++20 -O1 -I"$ROOT/packages/host/include" "$ROOT/packages/core/test/test_menu.cpp" "${SOURCES[@]}" -o "$BUILD_DIR/menu"
fi
"$BUILD_DIR/menu"
