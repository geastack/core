// SPDX-License-Identifier: Apache-2.0
// Builds and runs test_canvas_transform_clip_main.cpp in RGB565 and RGBA8888: against the
// element-tree canvas, and with GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT=1 (the
// direct display context of canvas-mode apps). Each build has its own
// directory: the defines change every engine object.
import { spawnSync } from 'node:child_process'
import { mkdirSync, writeFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const here = dirname(fileURLToPath(import.meta.url))
const root = join(here, '..', '..', '..')
const main = join(here, 'test_canvas_transform_clip_main.cpp')

const variants = [
  { name: 'canvas-transform-clip-rgba', defines: ['-DGEA_EMBEDDED_PIXEL_FORMAT=1'] },
  { name: 'canvas-transform-clip', defines: [] },
  { name: 'canvas-transform-clip-direct', defines: ['-DGEA_EMBEDDED_DIRECT_CANVAS_CONTEXT=1'] },
]

const script = 'set -euo pipefail; source "$1"; build="$2"; binary="$3"; main="$4"; shift 4; gea_build_native_test "$build" "$binary" "$main" "$@"; "$binary"'

for (const variant of variants) {
  const buildDir = join(here, '.build', variant.name)
  const binary = join(buildDir, variant.name)
  mkdirSync(buildDir, { recursive: true })
  writeFileSync(join(buildDir, 'program.cpp'), 'void __gea_top_level() {}\n')
  const result = spawnSync(
    'bash',
    ['-c', script, 'bash', join(here, 'native-test-common.sh'), buildDir, binary, main, ...variant.defines],
    {
      stdio: 'inherit',
      env: {
        ...process.env,
        ROOT: root,
        CXX_BIN: process.env.CXX ?? 'clang++',
        GEA_NATIVE_JOBS: process.env.GEA_NATIVE_JOBS ?? '2',
        TMPDIR: buildDir,
      },
    },
  )
  if (result.status !== 0) process.exit(result.status ?? 1)
}
