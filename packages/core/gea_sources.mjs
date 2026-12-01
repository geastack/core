#!/usr/bin/env node
// Shared geastack framework source manifest — the SINGLE SOURCE OF TRUTH for the
// always-linked framework C/C++ source set and include roots. Target builds
// (simulator build-web.sh, the ESP32 CMake, the desktop and mobile builds)
// read this instead of hardcoding source lists. As files move between the
// packages (core/host/engine/elements) ONLY this file changes and every target
// follows. See docs/package-architecture-plan.md.
//
// A single app compiles none of GeaOS. GeaOS is its own build: a GeaOS build
// adds geaosCxxSources() and geaosIncludeFlags() to these and defines
// GEA_GEAOS=1; nothing here asks for GEA_GEAOS_PACKAGE_DIR otherwise.
//
// This is Node rather than shell because CMake has to read it on Windows too,
// where there is no bash: `execute_process(COMMAND bash -c ...)` failed
// outright and no ESP32 target could configure. Node is already a hard
// requirement of every path that reaches here (the CLI and geatsc are Node),
// so it costs no new dependency. gea_sources.sh remains as a thin wrapper for
// the shell callers that source it.
//
// Caller must export GEA_CORE = the @geastack/core package dir. In a normal npm
// install the CLI resolves every package through Node's npm layout and exports
// its exact directory before invoking a native build.
// ALL package include roots are on every -I line (flat `ui/…`/`host/…` spellings
// preserved) so a header resolves wherever its package put it.
//
// NOTE: app-specific sources (gea_app_entry and generated program/font/assets)
// and target shims (web_*, esp_*) are NOT here — they stay in the target build.
// This manifest is only the always-linked shared framework.

import path from 'node:path'
import { fileURLToPath } from 'node:url'

// Paths are joined with `/` rather than path.join: the output feeds CMake and
// compiler command lines, which take forward slashes on every platform, and it
// keeps the emitted strings byte-identical to what the shell manifest produced.
const join = (...parts) => parts.join('/')

function read(env, name) {
  const value = env[name]
  if (!value) throw new Error(`${name} unset`)
  return value
}

function packageDirs(env) {
  return {
    core: read(env, 'GEA_CORE'),
    host: read(env, 'GEA_HOST_DIR'),
    engine: read(env, 'GEA_ENGINE_DIR'),
    elements: read(env, 'GEA_ELEMENTS_DIR')
  }
}

export function includeFlags(env = process.env) {
  const { core, host, engine, elements } = packageDirs(env)
  return [
    join(core, 'include'),
    core,
    join(host, 'include'),
    host,
    engine,
    join(engine, 'ui'),
    elements,
    join(elements, 'ui'),
    join(engine, 'vendor/stb'),
    join(engine, 'vendor/AnimatedGIF'),
    ...(env.GEA_COMPILER_RUNTIME ? [env.GEA_COMPILER_RUNTIME] : [])
  ].map((dir) => `-I${dir}`)
}

export function cSources(env = process.env) {
  const { engine } = packageDirs(env)
  return [join(engine, 'vendor/AnimatedGIF/AnimatedGIF.c')]
}

export function cxxSources(env = process.env) {
  const { core, host, engine, elements } = packageDirs(env)
  const cpp = (dir, names) => names.map((name) => join(dir, `${name}.cpp`))
  return [
    // @geastack/engine — machinery + intrinsics + text-input/keyboard runtime
    ...cpp(join(engine, 'ui'), [
      'tree_state', 'node_lifecycle', 'display_invalidation', 'layout_snapshot',
      'absolute_leaf_refresh', 'viewport_region', 'dirty_regions', 'root_scroll_refresh',
      'node', 'view_element', 'text_element', 'image_element', 'style', 'css_atom',
      'document', 'selector', 'core', 'tree_nodes', 'tree_style', 'tree_scroll_mirror', 'tree_render',
      'view', 'text', 'image_node', 'layout', 'render', 'input', 'input_render',
      'virtual_keyboard', 'canvas_element', 'canvas_store', 'tree_events'
    ]),
    ...cpp(engine, ['canvas', 'image_store', 'bitmap_font', 'rasterized_font', 'touch_runtime']),
    // @geastack/elements — optional rich elements (engine still dispatches via NodeType until the behavior-table lands)
    ...cpp(join(elements, 'ui'), ['camera_element', 'virtual_list']),
    // @geastack/host — platform layer + services
    ...cpp(host, ['input', 'wifi', 'bluetooth', 'geolocation']),
    // Only native Linux targets opt into their existing libcurl dependency.
    ...(env.GEA_DESKTOP_WEBSOCKET_CURL === '1' ? [join(host, 'host/websocket_curl.cpp')] : []),
    ...cpp(join(host, 'host'), [
      'timers', 'worker', 'input', 'device', 'display', 'fetch', 'media', 'rtc', 'websocket', 'http', 'wifi',
      'ble', 'audio', 'audio_worklet', 'audio_buffer_runtime', 'video', 'mjpeg', 'image', 'touch', 'imu', 'memory', 'camera', 'geolocation',
      'tile_loader', 'crypto', 'opus', 'files', 'menu', 'menu_bar', 'background',
      // The no-GPIO backend; empty on ESP32, which builds host/gpio.cpp.
      'gpio_unavailable'
    ]),
    // framework services (built on the platform abstraction — no target-specific deps)
    ...cpp(join(host, 'services'), [
      'app_state', 'battery_service', 'bluetooth_service', 'diagnostics',
      'diagnostics_connection', 'diagnostics_server', 'mirror', 'network_services',
      'runtime_log'
    ]),
    // @geastack/core — single-app shell: frame loop + perf + event dispatch
    ...cpp(core, ['app_frame_perf', 'runtime', 'events', 'program'])
  ]
}

// GeaOS builds only: the app model plus the host's `apps` API, which launches
// through it. Compile these with GEA_GEAOS=1 next to cxxSources().
export function geaosIncludeFlags(env = process.env) {
  return [`-I${read(env, 'GEA_GEAOS_PACKAGE_DIR')}`]
}

export function geaosCxxSources(env = process.env) {
  const geaos = read(env, 'GEA_GEAOS_PACKAGE_DIR')
  const { host } = packageDirs(env)
  return [
    ...['geaos_json', 'geaos_manifest', 'geaos_package', 'geaos_fs_posix', 'geaos_registry', 'geaos_install', 'geaos_monitor', 'geaos_launcher', 'geaos_settings', 'geaos_trust', 'geaos_crypto', 'geaos_system', 'geaos_process'].map((name) => join(geaos, `${name}.cpp`)),
    join(host, 'host/apps.cpp')
  ]
}

// Apple targets compile Objective-C++ separately with ARC/Foundation. Keep the
// framework transport provider at the same source authority as C/C++ inputs.
export function objcxxSources(env = process.env) {
  const { host } = packageDirs(env)
  return [
    join(host, 'host/websocket_apple.mm'),
    // CoreBluetooth central, Security P-256, AudioToolbox Opus, the app's data
    // directory and (macOS only) menus and menu bar mode. Each file links its
    // own system framework through a Mach-O linker option.
    ...['bluetooth_central_apple', 'crypto_apple', 'opus_apple', 'files_apple', 'menu_apple', 'menu_bar_apple'].map((name) =>
      join(host, `host/${name}.mm`)
    )
  ]
}

const queries = {
  'include-flags': includeFlags,
  'c-sources': cSources,
  'cxx-sources': cxxSources,
  'objcxx-sources': objcxxSources,
  'geaos-include-flags': geaosIncludeFlags,
  'geaos-cxx-sources': geaosCxxSources
}

const invokedDirectly = process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)
if (invokedDirectly) {
  const query = queries[process.argv[2]]
  if (!query) {
    process.stderr.write(`usage: gea_sources.mjs ${Object.keys(queries).join('|')}\n`)
    process.exit(2)
  }
  try {
    process.stdout.write(`${query().join('\n')}\n`)
  } catch (error) {
    process.stderr.write(`${error.message}\n`)
    process.exit(1)
  }
}
