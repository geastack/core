#!/usr/bin/env bash
# The `Cryptography` host API against published test vectors; on Apple hosts
# also the Security.framework P-256 path.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build"
CXX_BIN="${CXX:-clang++}"
mkdir -p "$BUILD_DIR"
SOURCES=("$ROOT/packages/core/test/test_crypto.cpp" "$ROOT/packages/host/host/crypto.cpp")
EXTRA=()
if [[ "$(uname)" == "Darwin" ]]; then
  SOURCES+=("$ROOT/packages/host/host/crypto_apple.mm")
  EXTRA+=(-fobjc-arc)
fi
"$CXX_BIN" -std=c++20 -O1 -I"$ROOT/packages/host/include" "${EXTRA[@]}" "${SOURCES[@]}" -o "$BUILD_DIR/crypto"
"$BUILD_DIR/crypto"
