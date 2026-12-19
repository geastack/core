// Display.setEpaperRefreshConfig({ pixelDrive }) through the production facade:
// true and false reach the backend, an omitted field makes no call, so the
// board keeps its previous setting. Also guards the native test host, which
// replaces host/display.cpp and must define every e-paper backend method.
import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { mkdirSync, readFileSync } from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

// A Windows checkout (core.autocrlf) has CRLF line endings; the markers spell LF.
const read = (rel) => readFileSync(new URL(rel, import.meta.url), 'utf8').replace(/\r\n/g, '\n')
const facade = read('../../host/include/host/display.h')
const backends = read('../../host/include/host/backends.h')
const testHost = read('./native_test_host.cpp')

function slice(source, begin, end) {
  const start = source.indexOf(begin)
  assert.notEqual(start, -1, `missing production section: ${begin}`)
  const stop = source.indexOf(end, start)
  assert.notEqual(stop, -1, `missing end of production section: ${begin}`)
  return source.slice(start, stop + end.length)
}

const epaperMethods = [...backends.matchAll(/static void (setEpaper\w+|epaper\w+)\(/g)].map((m) => m[1])
assert.ok(epaperMethods.includes('setEpaperPixelDrive'))
for (const method of epaperMethods) {
  assert.match(testHost, new RegExp(`DisplayBackend::${method}\\(`), `native_test_host.cpp must define DisplayBackend::${method}`)
}

const program = `
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>
namespace gea::framework::display {
struct DisplayBackend {
  static inline int pixelDriveCalls = 0;
  static inline bool pixelDrive = false;
  static void setEpaperRefreshConfig(double, double, double, const std::vector<std::uint8_t> &, bool,
                                     const std::vector<std::uint8_t> &, bool) {}
  static void setEpaperGrayscale(bool) {}
  static void setEpaperFullOnCover(bool) {}
  static void setEpaperPixelDrive(bool enabled) { ++pixelDriveCalls; pixelDrive = enabled; }
};
}  // namespace gea::framework::display
namespace gea::host {
namespace detail {
${slice(facade, 'template <typename T>\ndecltype(auto) configRecord', '\n}\n')}
${slice(facade, 'template <typename Field>\ndouble epaperConfigNumber', '\n}\n')}
${slice(facade, 'template <typename Field>\nbool epaperConfigLut', '\n}\n')}
}  // namespace detail
struct DisplayFacade {
${slice(facade, '  template <typename ConfigArg>\n  void setEpaperRefreshConfig', '\n  }\n')}
};
}  // namespace gea::host

using gea::framework::display::DisplayBackend;

struct Empty {};
struct Typed { std::optional<bool> pixelDrive; };
struct TypedRef {
  const Typed *record;
  const Typed *operator->() const { return record; }
  const Typed &operator*() const { return *record; }
};
struct Literal {
  std::optional<bool> value;
  bool is_nullish() const { return !value.has_value(); }
  explicit operator double() const { return *value ? 1.0 : 0.0; }
};
struct Record {
  std::optional<bool> pixelDrive;
  Literal record_get_literal(const char *key) const {
    return std::strcmp(key, "pixelDrive") == 0 ? Literal{pixelDrive} : Literal{};
  }
};

template <typename Make>
void exercise(Make make) {
  const gea::host::DisplayFacade display;
  DisplayBackend::pixelDriveCalls = 0;
  DisplayBackend::pixelDrive = false;
  display.setEpaperRefreshConfig(make(true));
  assert(DisplayBackend::pixelDriveCalls == 1 && DisplayBackend::pixelDrive);
  display.setEpaperRefreshConfig(make(std::nullopt));
  assert(DisplayBackend::pixelDriveCalls == 1 && DisplayBackend::pixelDrive);
  display.setEpaperRefreshConfig(make(false));
  assert(DisplayBackend::pixelDriveCalls == 2 && !DisplayBackend::pixelDrive);
  display.setEpaperRefreshConfig(make(std::nullopt));
  assert(DisplayBackend::pixelDriveCalls == 2 && !DisplayBackend::pixelDrive);
}

int main() {
  DisplayBackend::pixelDriveCalls = 0;
  gea::host::DisplayFacade{}.setEpaperRefreshConfig(Empty{});
  assert(DisplayBackend::pixelDriveCalls == 0);
  exercise([](std::optional<bool> v) { return Typed{v}; });
  static Typed shared;
  exercise([](std::optional<bool> v) { shared = Typed{v}; return TypedRef{&shared}; });
  exercise([](std::optional<bool> v) { return Record{v}; });
}
`

const core = process.env.GEA_TEST_CORE_ROOT || fileURLToPath(new URL('..', import.meta.url))
const build = process.env.GEA_TEST_BUILD_DIR || path.join(core, 'build')
mkdirSync(build, { recursive: true })
// Windows has no `c++`, and spawn finds an executable only by its .exe name.
const windows = process.platform === 'win32'
const binary = path.join(build, `epaper-pixel-drive-config${windows ? '.exe' : ''}`)
const compiled = spawnSync(process.env.CXX || (windows ? 'clang++' : 'c++'), [
  '-std=c++20', '-O2', '-g', '-fsanitize=address,undefined', '-x', 'c++', '-', '-o', binary,
], { input: program, encoding: 'utf8', env: { ...process.env, TMPDIR: build } })
assert.ifError(compiled.error)
assert.equal(compiled.status, 0, compiled.stderr)
const ran = spawnSync(binary, [], { encoding: 'utf8', timeout: 15000 })
assert.ifError(ran.error)
assert.equal(ran.status, 0, ran.stderr)
