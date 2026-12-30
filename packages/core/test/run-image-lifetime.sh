#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
BUILD_DIR="$ROOT/packages/core/test/.build"
CXX_BIN="${CXX:-clang++}"
export GEA_NATIVE_JOBS="${GEA_NATIVE_JOBS:-2}"
export TMPDIR="$BUILD_DIR"
mkdir -p "$BUILD_DIR"
source "$ROOT/packages/core/test/native-test-common.sh"
if [[ -n "${GEA_IMAGE_BENCH:-}" ]]; then GEA_HOST_CXXFLAGS+=(-O2); fi
cat > "$BUILD_DIR/program.cpp" <<'CPP'
void __gea_top_level() {}
CPP
gea_build_native_test "$BUILD_DIR" "$BUILD_DIR/image-lifetime" \
  "$ROOT/packages/core/test/test_image_lifetime.cpp" \
  "$ROOT/packages/host/host/image.cpp" \
  -DGEA_NATIVE_TEST_REAL_IMAGE_HOST=1 -DGEA_TEST_IMAGE_PAGES=1 -DGEA_EMBEDDED_ROM_PNG_STREAM=1 \
  -I"$ROOT/packages/core/test/fixtures/rom-png"
node --input-type=module - "$BUILD_DIR" <<'JS'
import { crc32, deflateSync } from 'node:zlib'
import { writeFileSync } from 'node:fs'
function u32(n) { const b = Buffer.alloc(4); b.writeUInt32BE(n); return b }
function chunk(name, bytes) {
  const data = Buffer.concat([Buffer.from(name), bytes])
  return Buffer.concat([u32(bytes.length), data, u32(crc32(data))])
}
for (const channels of [3, 4]) {
  const width = 319, height = 293
  const ihdr = Buffer.concat([u32(width), u32(height), Buffer.from([8, channels === 3 ? 2 : 6, 0, 0, 0])])
  const rows = Buffer.alloc((1 + channels * width) * height)
  for (let y = 0; y < height; ++y) for (let x = 0; x < width; ++x) {
    const i = y * (1 + channels * width) + 1 + x * channels
    rows[i] = x; rows[i + 1] = y; rows[i + 2] = x + y
    if (channels === 4) rows[i + 3] = (y < 102 || y >= 204) && (x + y) % 7 === 0 ? 128 : 255
  }
  writeFileSync(process.argv[2] + '/pages-' + channels + '.png', Buffer.concat([
    Buffer.from('89504e470d0a1a0a', 'hex'), chunk('IHDR', ihdr), chunk('IDAT', deflateSync(rows)), chunk('IEND', Buffer.alloc(0))
  ]))
}
JS
"$BUILD_DIR/image-lifetime" "$BUILD_DIR" "$ROOT/packages/core/test/fixtures/native-jpeg.jpg"
