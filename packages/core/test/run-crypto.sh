#!/usr/bin/env bash
# The `Cryptography` host API against published test vectors, with AES-GCM
# from the vendored BearSSL; on Apple hosts also the Security.framework P-256
# path. First as an ESP-IDF component that doesn't require mbedtls: it has to
# find every hook in host/crypto.cpp too.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build"
CC_BIN="${CC:-clang}"
CXX_BIN="${CXX:-clang++}"
mkdir -p "$BUILD_DIR"
"$CC_BIN" -O1 -c "$ROOT/packages/host/host/crypto_bearssl.c" -o "$BUILD_DIR/crypto_bearssl.o"
SOURCES=("$ROOT/packages/core/test/test_crypto.cpp" "$ROOT/packages/host/host/crypto.cpp" "$BUILD_DIR/crypto_bearssl.o")

if echo '#include "psa/crypto.h"' | "$CXX_BIN" -E -x c++ - >/dev/null 2>&1; then
  echo "SKIP crypto without mbedTLS (this machine has psa/crypto.h)"
else
  ESP_IDF="$BUILD_DIR/crypto-esp-idf"
  mkdir -p "$ESP_IDF"
  cat > "$ESP_IDF/esp_random.h" <<'HEADER'
#pragma once
#include <cstddef>
inline void esp_fill_random(void *bytes, std::size_t length) {
  static unsigned char next = 0;
  for (std::size_t index = 0; index < length; index++) static_cast<unsigned char *>(bytes)[index] = next++;
}
HEADER
  "$CXX_BIN" -std=c++20 -O1 -DESP_PLATFORM -I"$ROOT/packages/host/include" -I"$ESP_IDF" "${SOURCES[@]}" -o "$ESP_IDF/crypto"
  "$ESP_IDF/crypto"
fi

EXTRA=()
if [[ "$(uname)" == "Darwin" ]]; then
  SOURCES+=("$ROOT/packages/host/host/crypto_apple.mm")
  EXTRA+=(-fobjc-arc)
fi
"$CXX_BIN" -std=c++20 -O1 -I"$ROOT/packages/host/include" "${EXTRA[@]}" "${SOURCES[@]}" -o "$BUILD_DIR/crypto"
"$BUILD_DIR/crypto"
