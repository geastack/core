// SPDX-License-Identifier: Apache-2.0
import assert from 'node:assert/strict'
import { execFileSync, spawnSync } from 'node:child_process'
import { readFileSync, existsSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { resolve } from 'node:path'
import * as manifest from '../gea_sources.mjs'
const core = fileURLToPath(new URL('../../../', import.meta.url))
const workspace = resolve(core, '..')
// The Apple and Linux target build scripts live in other repos: @geastack/apple
// (GEA_APPLE_ROOT, or an apple checkout next to core) and geastack/linux (a
// checkout next to core). Their halves of this test skip when they are absent.
const apple = process.env.GEA_APPLE_ROOT ? resolve(process.env.GEA_APPLE_ROOT) : resolve(workspace, 'apple/packages/geastack-apple')
const linux = resolve(workspace, 'linux')
const env = {
  ...process.env,
  GEA_CORE: resolve(core, 'packages/core'), GEA_HOST_DIR: resolve(core, 'packages/host'),
  GEA_ENGINE_DIR: resolve(core, 'packages/engine'), GEA_ELEMENTS_DIR: resolve(core, 'packages/elements'),
  GEA_DESKTOP_WEBSOCKET_CURL: ''
}
// The manifest joins its package directories with `/` on every host (see
// gea_sources.mjs), so a Windows directory keeps its backslashes up to there.
const curl = `${env.GEA_HOST_DIR}/host/websocket_curl.cpp`
const nativeApple = `${env.GEA_HOST_DIR}/host/websocket_apple.mm`
const count = (list, name) => list.filter(p => p === name).length
assert.equal(count(manifest.cxxSources(env), curl), 0, 'unrelated framework/browser/unit builds must not acquire libcurl')
assert.equal(count(manifest.cxxSources({ ...env, GEA_DESKTOP_WEBSOCKET_CURL: '1' }), curl), 1,
  'native Linux source selection must link the real curl provider exactly once')
assert.equal(typeof manifest.objcxxSources, 'function', 'Apple has a shared framework provider manifest')
const appleSources = [nativeApple, ...['bluetooth_central_apple', 'crypto_apple', 'opus_apple', 'files_apple', 'menu_apple', 'menu_bar_apple']
  .map((name) => `${env.GEA_HOST_DIR}/host/${name}.mm`)]
assert.deepEqual(manifest.objcxxSources(env), appleSources)
assert.ok(existsSync(nativeApple) && existsSync(curl))
const shell = (body, extra = {}) => execFileSync('bash', ['-c', body], {
  encoding: 'utf8', timeout: 15000, env: { ...env, ...extra }
}).trim().split('\n').filter(Boolean)
const setup = '. "$GEA_CORE/gea_sources.sh"\n'
assert.deepEqual(shell(setup + 'gea_fw_objcxx_sources'), appleSources, 'real shell consumer emits Apple sources')
assert.equal(count(shell(setup + 'GEA_DESKTOP_WEBSOCKET_CURL=1 gea_fw_cxx_sources'), curl), 1)
// Execute the actual target array-selection blocks, not an authored stand-in.
if (!existsSync(resolve(apple, 'targets/macos/build-macos.sh'))) {
  console.error('SKIP: Apple target source arrays: set GEA_APPLE_ROOT to the @geastack/apple package root, or clone geastack/apple next to core')
} else {
const appleBuild = readFileSync(resolve(apple, 'targets/macos/build-macos.sh'), 'utf8')
const appleStart = appleBuild.indexOf('\nMM_SOURCES=(')
const appleEnd = appleBuild.indexOf('\nif [[ "${GEA_NATIVE_DEBUGGER:-0}"', appleStart)
assert.ok(appleStart >= 0 && appleEnd > appleStart)
const selectedApple = shell(setup + appleBuild.slice(appleStart, appleEnd) + '\nprintf "%s\\n" "${MM_SOURCES[@]}"', { ROOT_DIR: apple })
assert.equal(count(selectedApple, nativeApple), 1, 'actual Apple compile array includes the strong provider')
assert.equal(count(selectedApple, curl), 0)
for (const replacement of ['return 1', 'return 0']) {
  const refused = spawnSync('bash', ['-c', setup + `gea_fw_objcxx_sources() { ${replacement}; }\n` + appleBuild.slice(appleStart, appleEnd) + '\nprintf "UNREACHABLE\n"'], {
    encoding: 'utf8', timeout: 15000, env: { ...env, ROOT_DIR: apple }
  })
  assert.ifError(refused.error)
  assert.equal(refused.signal, null)
  assert.equal(refused.status, 1, 'failed/empty source query must stop Apple build')
  assert.ok(!refused.stdout.includes('UNREACHABLE'))
}
}

if (!existsSync(resolve(linux, 'targets/raspberry-pi-os/build-raspberry-pi-os.sh'))) {
  console.error('SKIP: Linux target source arrays: clone geastack/linux next to core')
} else {
const linuxBuild = readFileSync(resolve(linux, 'targets/raspberry-pi-os/build-raspberry-pi-os.sh'), 'utf8')
const linuxStart = linuxBuild.indexOf('\nCXX_SOURCES=()')
const linuxEnd = linuxBuild.indexOf('\nCXX_SOURCES+=(', linuxStart)
assert.ok(linuxStart >= 0 && linuxEnd > linuxStart)
const selectedLinux = shell(setup + linuxBuild.slice(linuxStart, linuxEnd) + '\nprintf "%s\\n" "${CXX_SOURCES[@]}"')
assert.equal(count(selectedLinux, curl), 1, 'actual Raspberry Pi compile array opts into curl provider')
const oldCore = spawnSync('bash', ['-c', setup + 'gea_fw_cxx_sources() { printf "/old/host/websocket.cpp\\n"; }\n' + linuxBuild.slice(linuxStart, linuxEnd) + '\nprintf "UNREACHABLE\n"'], {
  encoding: 'utf8', timeout: 15000, env
})
assert.ifError(oldCore.error)
assert.equal(oldCore.signal, null)
assert.equal(oldCore.status, 1, 'old core without provider must not produce an app with weak hooks')
assert.match(oldCore.stderr, /Missing framework Linux WebSocket transport source/)
assert.ok(!oldCore.stdout.includes('UNREACHABLE'))

assert.match(linuxBuild, /source "\$GEA_CORE\/gea_sources\.sh"/, 'Raspberry Pi uses the current package manifest path')
assert.match(linuxBuild, /export GEA_CORE GEA_HOST_DIR GEA_ENGINE_DIR GEA_ELEMENTS_DIR\b/)
// GeaOS is opt-in (GEA_GEAOS=1): a single-app build never compiles, includes or
// links the system shell. Run the script's own gate with the variable unset...
const gateStart = linuxBuild.indexOf('\nGEAOS_BUILD=0\n')
const gateEnd = linuxBuild.indexOf('\nfi\n', linuxBuild.indexOf('\nif [[ "${GEA_GEAOS:-0}" == 1 ]]; then\n', gateStart))
assert.ok(gateStart >= 0 && gateEnd > gateStart, 'Raspberry Pi build declares its GeaOS opt-in gate')
const { GEA_GEAOS: _unset, ...singleAppEnv } = env
assert.deepEqual(execFileSync('bash', ['-c', linuxBuild.slice(gateStart, gateEnd + 4)
  + 'printf "%s\\n" "$GEAOS_BUILD" "${#GEAOS_CXXFLAGS[@]}"'], { encoding: 'utf8', timeout: 15000, env: singleAppEnv })
  .trim().split('\n'), ['0', '0'], 'without GEA_GEAOS=1 the build neither enables GeaOS nor defines GEA_GEAOS')
// ...and require every other mention to sit behind that gate: a comment, the
// off defaults, the (empty by default) flag expansion, or an `if` that the
// gate opens. Nested `if`s inside a gated block stay gated.
const gateOpeners = [/^if \[\[ "\$\{GEA_GEAOS:-0\}" == 1 \]\]; then$/, /^if \(\( GEAOS_BUILD \)\); then$/]
const ungated = []
let depth = 0
let gatedDepth = 0
linuxBuild.split('\n').forEach((raw, index) => {
  const line = raw.trim()
  if (/^if\b.*;\s*then$/.test(line)) {
    depth += 1
    if (!gatedDepth && gateOpeners.some(re => re.test(line))) gatedDepth = depth
    return
  }
  if (line === 'fi') {
    if (gatedDepth === depth) gatedDepth = 0
    depth -= 1
    return
  }
  if (gatedDepth || !/geaos/i.test(line) || line.startsWith('#')) return
  if (line === 'GEAOS_BUILD=0' || line === 'GEAOS_CXXFLAGS=()') return
  if (line.replace('${GEAOS_CXXFLAGS[@]+"${GEAOS_CXXFLAGS[@]}"}', '').search(/geaos/i) < 0) return
  ungated.push(`${index + 1}: ${line}`)
})
assert.equal(depth, 0, 'Raspberry Pi build if/fi blocks balance')
assert.deepEqual(ungated, [], 'GeaOS appears in the Raspberry Pi build only behind GEA_GEAOS=1')
// Sailfish stages source files before calling the same opt-in manifest.
const sailfish = readFileSync(resolve(linux, 'targets/sailfish-os/prepare.mjs'), 'utf8')
assert.match(sailfish, /cxxSources\(\{\s*\.\.\.env,\s*GEA_DESKTOP_WEBSOCKET_CURL:\s*'1'\s*\}\)/)
const cmake = readFileSync(resolve(linux, 'targets/sailfish-os/CMakeLists.txt'), 'utf8')
assert.match(cmake, /PkgConfig::CURL/, 'Sailfish real target links curl')
assert.match(linuxBuild, /-lcurl/, 'Raspberry Pi real target links curl')
}
console.log('PASS native Apple/Linux provider manifests and the available target source arrays; unrelated default sources unchanged')
