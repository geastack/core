#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build/lottie-program"
CXX_BIN="${CXX:-clang++}"
source "$ROOT/packages/core/test/native-host.sh"

mkdir -p "$BUILD_DIR"

"$CXX_BIN" -std=c++20 -Wall -Wno-deprecated \
  -I "$ROOT/packages/engine" \
  "$ROOT/packages/core/test/test_lottie_program_main.cpp" \
  ${GEA_HOST_CXXFLAGS[@]+"${GEA_HOST_CXXFLAGS[@]}"} \
  -o "$BUILD_DIR/lottie-program-test"

# Exercise two visibility groups, including a partial final group.
node --input-type=module - "$ROOT/packages/core" "$BUILD_DIR/indexed.bin" <<'JS'
import fs from 'node:fs'
import { pathToFileURL } from 'node:url'
const [, , root, output] = process.argv
const { compileLottie } = await import(pathToFileURL(root + '/scripts/lottie-compile.mjs'))
const data = JSON.parse(fs.readFileSync(root + '/test/fixtures/lottie/heart.json'))
for (const layer of data.layers) {
  layer.ip = 3
  layer.op = 40
}
fs.writeFileSync(output, compileLottie(data))
JS
"$BUILD_DIR/lottie-program-test" "$ROOT/packages/core/test/fixtures/lottie" "$BUILD_DIR/indexed.bin"
