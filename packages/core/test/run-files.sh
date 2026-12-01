#!/usr/bin/env bash
# The `Files` host API against a scratch directory under the test build
# output. XDG_DATA_HOME points the fallback data directory there too; Apple
# hosts resolve Application Support/files, removed again when the test made it.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build"
CXX_BIN="${CXX:-clang++}"
mkdir -p "$BUILD_DIR"
SOURCES=("$ROOT/packages/core/test/test_files.cpp" "$ROOT/packages/host/host/files.cpp")
EXTRA=()
if [[ "$(uname)" == "Darwin" ]]; then
  SOURCES+=("$ROOT/packages/host/host/files_apple.mm")
  EXTRA+=(-fobjc-arc)
fi
"$CXX_BIN" -std=c++20 -O1 -I"$ROOT/packages/host/include" -I"$ROOT/packages/core/include" "${EXTRA[@]}" "${SOURCES[@]}" -o "$BUILD_DIR/files"
APPLE_DATA="$HOME/Library/Application Support/files"
APPLE_DATA_EXISTED=0
[[ -d "$APPLE_DATA" ]] && APPLE_DATA_EXISTED=1
rm -rf "$BUILD_DIR/files-home"
XDG_DATA_HOME="$BUILD_DIR/files-home" "$BUILD_DIR/files" "$BUILD_DIR"
rm -rf "$BUILD_DIR/files-home" "$BUILD_DIR/files-test"
if [[ "$(uname)" == "Darwin" && "$APPLE_DATA_EXISTED" == 0 ]]; then rmdir "$APPLE_DATA" 2>/dev/null || true; fi
