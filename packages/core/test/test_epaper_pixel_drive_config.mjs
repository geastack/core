// Display.setEpaperRefreshConfig({ pixelDrive, pixelDriveCleanScans,
// pixelDriveHardCapScans }) through the production facade: set values reach the
// backend, omitted fields make no call or pass -1, so the board keeps its
// previous setting. The cleaning thresholds run through host/display.cpp's real
// double-to-int conversion under UBSan: NaN, infinities and negatives pass -1,
// fractions round up, huge values clamp. Also guards the native test host, which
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
const backend = read('../../host/host/display.cpp')
const testHost = read('./native_test_host.cpp')

function slice(source, begin, end) {
  const start = source.indexOf(begin)
  assert.notEqual(start, -1, `missing production section: ${begin}`)
  const stop = source.indexOf(end, start)
  assert.notEqual(stop, -1, `missing end of production section: ${begin}`)
  return source.slice(start, stop + end.length)
}

const epaperMethods = [...backends.matchAll(/static void (setEpaper\w+|epaper\w+)\(/g)].map((m) => m[1])
assert.ok(epaperMethods.includes('setEpaperPixelDrive') && epaperMethods.includes('setEpaperPixelDriveCleaning'))
for (const method of epaperMethods) {
  assert.match(testHost, new RegExp(`DisplayBackend::${method}\\(`), `native_test_host.cpp must define DisplayBackend::${method}`)
}

const program = `
#include <cassert>
#include <climits>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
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
  static inline int cleaningCalls = 0;
  static inline int cleanScans = -2;
  static inline int hardCapScans = -2;
  static void setEpaperPixelDriveCleaning(double cleanScans, double hardCapScans);
};
}  // namespace gea::framework::display
extern "C" void gea_epaper_set_pixel_drive_cleaning(int cleanScans, int hardCapScans) {
  using gea::framework::display::DisplayBackend;
  ++DisplayBackend::cleaningCalls;
  DisplayBackend::cleanScans = cleanScans;
  DisplayBackend::hardCapScans = hardCapScans;
}
namespace gea::framework::display {
namespace {
${slice(backend, 'int scanThreshold(double scans)', '\n}\n')}
}  // namespace
${slice(backend, 'void DisplayBackend::setEpaperPixelDriveCleaning(double', '\n}\n')}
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
using Flag = std::optional<bool>;
using Count = std::optional<double>;
constexpr double NaN = std::numeric_limits<double>::quiet_NaN();
constexpr double Inf = std::numeric_limits<double>::infinity();

struct Empty {};
struct Typed { Flag pixelDrive; Count pixelDriveCleanScans; Count pixelDriveHardCapScans; };
struct TypedRef {
  const Typed *record;
  const Typed *operator->() const { return record; }
  const Typed &operator*() const { return *record; }
};
struct Literal {
  Count value;
  bool is_nullish() const { return !value.has_value(); }
  explicit operator double() const { return *value; }
};
struct Record {
  Typed fields;
  Literal record_get_literal(const char *key) const {
    if (std::strcmp(key, "pixelDrive") == 0 && fields.pixelDrive) return Literal{*fields.pixelDrive ? 1.0 : 0.0};
    if (std::strcmp(key, "pixelDriveCleanScans") == 0) return Literal{fields.pixelDriveCleanScans};
    if (std::strcmp(key, "pixelDriveHardCapScans") == 0) return Literal{fields.pixelDriveHardCapScans};
    return Literal{};
  }
};

void expect(int driveCalls, bool drive, int cleaningCalls, int clean, int hardCap) {
  assert(DisplayBackend::pixelDriveCalls == driveCalls && DisplayBackend::pixelDrive == drive);
  assert(DisplayBackend::cleaningCalls == cleaningCalls);
  assert(DisplayBackend::cleanScans == clean && DisplayBackend::hardCapScans == hardCap);
}

template <typename Make>
void exercise(Make make) {
  const gea::host::DisplayFacade display;
  DisplayBackend::pixelDriveCalls = DisplayBackend::cleaningCalls = 0;
  DisplayBackend::pixelDrive = false;
  DisplayBackend::cleanScans = DisplayBackend::hardCapScans = -2;
  display.setEpaperRefreshConfig(make({true, {}, {}}));
  expect(1, true, 0, -2, -2);
  display.setEpaperRefreshConfig(make({{}, {}, {}}));
  expect(1, true, 0, -2, -2);
  display.setEpaperRefreshConfig(make({{}, 1200, {}}));
  expect(1, true, 1, 1200, -1);
  display.setEpaperRefreshConfig(make({{}, {}, 0}));
  expect(1, true, 2, -1, 0);
  display.setEpaperRefreshConfig(make({false, 600, 3600}));
  expect(2, false, 3, 600, 3600);
  display.setEpaperRefreshConfig(make({{}, {}, {}}));
  expect(2, false, 3, 600, 3600);
  // Each threshold is converted on its own: a valid sibling does not let NaN through.
  display.setEpaperRefreshConfig(make({{}, NaN, 600}));
  expect(2, false, 4, -1, 600);
  display.setEpaperRefreshConfig(make({{}, 1e12, 2147483647.5}));
  expect(2, false, 5, INT_MAX, INT_MAX);
  display.setEpaperRefreshConfig(make({{}, 1.5, 0.25}));
  expect(2, false, 6, 2, 1);
  display.setEpaperRefreshConfig(make({{}, Inf, -Inf}));
  expect(2, false, 7, -1, -1);
  display.setEpaperRefreshConfig(make({{}, -1, 0}));
  expect(2, false, 8, -1, 0);
  display.setEpaperRefreshConfig(make({{}, -3, NaN}));
  expect(2, false, 8, -1, 0);
}

int main() {
  gea::host::DisplayFacade{}.setEpaperRefreshConfig(Empty{});
  assert(DisplayBackend::pixelDriveCalls == 0 && DisplayBackend::cleaningCalls == 0);
  exercise([](Typed fields) { return fields; });
  static Typed shared;
  exercise([](Typed fields) { shared = fields; return TypedRef{&shared}; });
  exercise([](Typed fields) { return Record{fields}; });
}
`

const core = process.env.GEA_TEST_CORE_ROOT || fileURLToPath(new URL('..', import.meta.url))
const build = process.env.GEA_TEST_BUILD_DIR || path.join(core, 'build')
mkdirSync(build, { recursive: true })
// Windows has no `c++`, and spawn finds an executable only by its .exe name.
const windows = process.platform === 'win32'
const binary = path.join(build, `epaper-pixel-drive-config${windows ? '.exe' : ''}`)
const compiled = spawnSync(process.env.CXX || (windows ? 'clang++' : 'c++'), [
  '-std=c++20', '-O2', '-g', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', '-x', 'c++', '-', '-o', binary,
], { input: program, encoding: 'utf8', env: { ...process.env, TMPDIR: build } })
assert.ifError(compiled.error)
assert.equal(compiled.status, 0, compiled.stderr)
const ran = spawnSync(binary, [], { encoding: 'utf8', timeout: 15000 })
assert.ifError(ran.error)
assert.equal(ran.status, 0, ran.stderr)
