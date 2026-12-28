import { join } from 'node:path'
import { readFileSync, readdirSync } from 'node:fs'

export function prepare({ root, build }) {
  build(join(root, 'packages/geatsc-plugin-gea'), 'dist/host-shims.js')
}

export default function register({ workspace, compiler, checkout, first, add, hostOnly }) {
  // The same discovery core's run-tests.sh does -- every test_*.mjs and every
  // run-*.sh except the runner itself and the two it never runs directly -- but
  // each file is its own command, so one failure does not hide the rest.
  const examples = checkout('examples', 'apps')
  const core = checkout('core', 'packages/core/test/run-tests.sh')
  const tests = join(core, 'packages/core/test')
  // Its desktop source-list tests read the Linux targets' build scripts.
  checkout('linux', 'targets/raspberry-pi-os/build-raspberry-pi-os.sh')
  const apple = join(checkout('apple', 'packages/geastack-apple/targets/macos'), 'packages/geastack-apple')
  // The app pipelines compile against the plugin, core and host of this
  // checkout -- the ones released with this compiler -- not whatever copies
  // core's node_modules last installed. A stale plugin has no spellings for
  // host APIs core added since, and every app using one is refused.
  const env = {
    GEA_GEATSC_BIN: join(compiler, 'dist/cli.js'),
    GEA_PLUGIN_DIR: join(core, 'packages/geatsc-plugin-gea'),
    GEA_CORE_DIR: join(core, 'packages/core'),
    GEA_HOST_DIR: join(core, 'packages/host'),
    // Core's native DOM contracts compile their fixtures with this compiler,
    // against its own runtime, and compare with core's installed jsdom.
    GEA_COMPILER_CLI: join(compiler, 'dist/cli.js'),
    GEA_COMPILER_RUNTIME: join(compiler, 'src/targets/cpp/runtime'),
    GEA_TEST_RUNTIME_HEADER: join(compiler, 'src/targets/cpp/runtime/gea_runtime.h'),
    GEA_JSDOM_PACKAGE: join(core, 'packages/core/node_modules/jsdom'),
    GEA_THREE_AUDIO_MUTED: '1',
    GEA_APPLE_ROOT: apple,
    // The UI memory census asserts that a feature-pruned engine renders the
    // same pixels as the full one and reports what pruning saves. Both sides
    // are the engine this release ships: an installed older engine cannot link
    // against this checkout's core headers once they move past it.
    GEA_CENSUS_REFERENCE_ENGINE: join(core, 'packages/engine'),
    GEA_CENSUS_CANDIDATE_ENGINE: join(core, 'packages/engine')
  }
  // The plugin's own suite builds its dist/, which the native tests compile
  // against and write into.
  first('core', 'geatsc-plugin-gea test', join(workspace, 'core/packages/geatsc-plugin-gea'), ['npm', 'test'], {
    GEA_TEST_EXAMPLES_ROOT: examples
  })
  const notDirect = new Set(['run-tests.sh', 'run-gea-native-app-pipeline.sh', 'run-compiled-pcm-worklet.sh'])
  for (const file of readdirSync(tests).sort()) {
    if (/^test_.*\.mjs$/.test(file)) add('core', file, examples, ['node', join(tests, file)], env)
    else if (/^run-.*\.sh$/.test(file) && !notDirect.has(file)) {
      // A test that links a macOS framework cannot build anywhere else. It is
      // not skipped quietly: the summary names every one this host left unrun.
      if (process.platform !== 'darwin' && readFileSync(join(tests, file), 'utf8').includes('-framework'))
        hostOnly.push(`core: ${file} (links a macOS framework)`)
      else add('core', file, examples, ['bash', join(tests, file)], env)
    }
  }
}
