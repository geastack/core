// SPDX-License-Identifier: Apache-2.0
// Builds and runs test_css_attribute_and_not_selectors_main.cpp with the
// native test helpers the other CSS tests use (native-test-common.sh).
import { spawnSync } from 'node:child_process'
import { mkdirSync, writeFileSync } from 'node:fs'
import { dirname, join } from 'node:path'
import { fileURLToPath } from 'node:url'

const here = dirname(fileURLToPath(import.meta.url))
const root = join(here, '..', '..', '..')
const buildDir = join(here, '.build', 'css-attribute-and-not-selectors')
const binary = join(buildDir, 'css-attribute-and-not-selectors')

mkdirSync(buildDir, { recursive: true })
writeFileSync(join(buildDir, 'program.cpp'), 'void __gea_top_level() {}\n')

const script = 'set -euo pipefail; source "$1"; gea_build_native_test "$2" "$3" "$4"; "$3"'
const result = spawnSync(
  'bash',
  ['-c', script, 'bash', join(here, 'native-test-common.sh'), buildDir, binary, join(here, 'test_css_attribute_and_not_selectors_main.cpp')],
  { stdio: 'inherit', env: { ...process.env, ROOT: root, CXX_BIN: process.env.CXX ?? 'clang++' } },
)

process.exit(result.status ?? 1)
