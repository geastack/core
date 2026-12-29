// Runs the `Simd` lane kernels against the reference in
// scripts/simd-reference.mjs: first the scalar code every other machine gets,
// then the ESP32-S3 and ESP32-S31 builds, instruction by instruction, printing
// what each call costs: cycles of the first, instructions of the second.
// Assembling the listing proves that every instruction and operand exists. That
// half needs the compilers of an ESP-IDF installation and the compiler
// repository next to this one.
//
//   node packages/core/test/test_simd_lanes.mjs [--chip=ESP32-S31] [--listing]
import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import { Simd } from '../scripts/simd-reference.mjs'

const here = path.dirname(fileURLToPath(import.meta.url))
const root = path.join(here, '../../..')
const include = path.join(root, 'packages/host/include')
const emulators = path.join(root, '../compiler/scripts')
const LANES = 4096
const BYTES = 1 << 18
const ARGUMENTS = 16

// One entry point per kernel. What they read lies in one array of lanes, what
// they write in a table.
const source = `
#include "host/simd.h"
namespace simd = gea::host::simd;
extern "C" {
void test_interleave(short *l, const int *a, unsigned short *o) {
  simd::interleave(o, ${BYTES / 2}, a[0], a[1], l, ${LANES}, a[2], a[3], a[4], a[5], a[6], a[7], a[8]);
}
void test_enlarge565(short *l, const int *a, unsigned short *o) {
  simd::enlarge(o, ${BYTES / 2}, a[0], (const unsigned short *)l, ${LANES}, a[1], a[2], a[3], simd::kChannels565);
}
void test_enlarge(short *l, const int *a, unsigned short *o) {
  simd::enlarge(o, ${BYTES / 2}, a[0], (const unsigned short *)l, ${LANES}, a[1], a[2], a[3], simd::kWholeLane);
}
void test_blend565(short *l, const int *a, unsigned short *o) {
  const auto *lanes = (const unsigned short *)l;
  simd::blend565(o, ${BYTES / 2}, a[0], lanes, ${LANES}, a[1], lanes, ${LANES}, a[2], a[3]);
}
}
`

let seed = 1
const random = (n) => {
  seed = (Math.imul(seed, 1664525) + 1013904223) | 0

  return (seed >>> 8) % n
}

// [name, arguments]. Starts on a multiple of eight take the vector path, the
// others the scalar one.
function cases() {
  const list = [
    ['interleave', [6, 256, 80, 24, 72, 8, 3, 7, 3]],
    ['interleave', [5, 200, 80, 60, 8, 20, 4, 5, 2]],
    ['interleave', [6, 0, 81, 0, 9, 11, 3, 1, 1]],
    ['interleave', [0, 0, 0, 0, 0, 0, 17, 1, 1]],
    ['enlarge565', [17, 0, 256, 40]],
  ]

  for (const [above, below, count] of [[0, 256, 240], [256, 256, 233], [0, 256, 12], [512, 0, 900], [3, 256, 40]]) {
    list.push(['enlarge565', [16, above, below, count]])
  }

  for (const [out, above, below, count] of [[20, 2, 258, 233], [22, 5, 5, 233], [18, 0, 256, 60]]) {
    list.push(['enlarge565', [out, above, below, count]], ['enlarge', [out, above, below, count]])
  }

  // Opacities are lanes from 2048 on. The last one runs past them.
  for (const [out, over, opacity, count] of [[16, 0, 2048, 240], [21, 5, 2053, 240], [19, 0, 2050, 100], [16, 1, 2048, 13], [16, 0, 4000, 97]]) {
    list.push(['blend565', [out, over, opacity, count]])
  }

  // Half of the random starts are aligned.
  const start = (n) => (random(2) ? random(n >> 3) * 8 : random(n))

  for (let n = 0; n < 12; n++) {
    const planes = 1 + random(16)
    const groups = 1 + random(6)

    list.push(['interleave', [start(900), groups * 8 * planes + random(40), start(300), start(300), start(90), start(90), planes, groups, 1 + random(4)]])
    list.push([random(2) ? 'enlarge565' : 'enlarge', [start(900), start(1500), start(1500), 1 + random(700)]])
    list.push(['blend565', [start(900), start(1500), 2048 + start(900), 1 + random(700)]])
  }

  return list
}

function fill(name) {
  const lanes = new Int16Array(LANES)
  const table = new Uint8Array(BYTES)

  // Whole range, with the extremes well represented; channels stay in theirs.
  for (let i = 0; i < LANES; i++) {
    const value = random(10) === 0 ? [32767, -32768, 0, -1][random(4)] : random(65536) - 32768

    if (name === 'blend565' && i >= 2048) {
      lanes[i] = random(4) === 0 ? 32 * random(2) : random(33)
      continue
    }

    lanes[i] = name === 'enlarge' ? value & 32767 : value
  }

  for (let i = 0; i < BYTES; i++) table[i] = random(256)

  return { lanes, table }
}

function reference(name, args, lanes, table) {
  const words = new Uint16Array(table.buffer)
  const halves = new Uint16Array(lanes.buffer)

  if (name === 'interleave') {
    Simd.interleave(words, args[0], args[1], lanes, ...args.slice(2))
  } else if (name === 'blend565') {
    const [out, over, opacity, count] = args

    Simd.blend565(words, out, halves, over, halves, opacity, count)
  } else {
    Simd[name](words, args[0], halves, ...args.slice(1))
  }
}

// The newest compiler of an installation that has one.
function toolchain(tools, bin) {
  const base = path.join(os.homedir(), '.espressif/tools', tools)

  return (fs.existsSync(base) ? fs.readdirSync(base).sort().reverse() : [])
    .map((version) => path.join(base, version, tools, 'bin', bin))
    .find((compiler) => fs.existsSync(compiler))
}

// Everything goes through pipes; the only file is the object thrown away.
function compile(compiler, args, input) {
  const result = spawnSync(compiler, args, { input, encoding: 'utf8', maxBuffer: 1 << 26 })

  assert.equal(result.status, 0, result.stderr)

  return result.stdout
}

// Every call with its arguments as the entry points take them, and what the
// reference makes of it.
const calls = cases().map(([name, args]) => {
  const { lanes, table } = fill(name)
  const before = { lanes: lanes.slice(), table: table.slice() }
  const words = new Int32Array(ARGUMENTS)

  words.set(args)
  reference(name, args, lanes, table)

  return { name, label: `${name} ${JSON.stringify(args)}`, words, before, after: { lanes, table } }
})

const same = (memory, expected) => Buffer.from(memory).equals(Buffer.from(expected.buffer))

// The scalar half: one program that makes every call it reads.
const names = [...new Set(calls.map((call) => call.name))]
const build = path.join(here, '.build')
const program = path.join(build, 'test_simd_lanes')

fs.mkdirSync(build, { recursive: true })
compile(
  process.env.CXX || 'clang++',
  ['-std=c++20', '-O1', '-Wall', '-fsanitize=address,undefined', '-fno-sanitize-recover=all', `-I${include}`, '-x', 'c++', '-', '-o', program],
  `#include <cstdio>
#include <vector>
${source}
int main() {
  int name;
  int args[${ARGUMENTS}];
  std::vector<short> lanes(${LANES});
  std::vector<unsigned short> table(${BYTES / 2});
  while (std::fread(&name, 4, 1, stdin) == 1) {
    if (std::fread(args, 4, ${ARGUMENTS}, stdin) != ${ARGUMENTS} || std::fread(lanes.data(), 2, ${LANES}, stdin) != ${LANES}) return 1;
    if (std::fread(table.data(), 1, ${BYTES}, stdin) != ${BYTES}) return 1;
    switch (name) {
${names
  .map((name, i) => `      case ${i}: test_${name}(lanes.data(), args, table.data()); break;`)
  .join('\n')}
    }
    std::fwrite(lanes.data(), 2, ${LANES}, stdout);
    std::fwrite(table.data(), 1, ${BYTES}, stdout);
  }
}
`,
)

const answers = spawnSync(program, {
  input: Buffer.concat(
    calls.flatMap(({ name, words, before }) =>
      [Int32Array.of(names.indexOf(name)), words, before.lanes, before.table].map((part) => Buffer.from(part.buffer)),
    ),
  ),
  maxBuffer: 1 << 27,
})

assert.equal(answers.status, 0, String(answers.stderr))
const each = LANES * 2 + BYTES

assert.equal(answers.stdout.length, calls.length * each)
calls.forEach(({ label, after }, i) => {
  const middle = i * each + LANES * 2

  assert.ok(same(answers.stdout.subarray(i * each, middle), after.lanes), `scalar lanes of ${label}`)
  assert.ok(same(answers.stdout.subarray(middle, (i + 1) * each), after.table), `scalar table of ${label}`)
})
if (!process.argv.includes('--listing')) console.log(`${calls.length} scalar calls agree with the reference`)

const chips = [
  {
    chip: 'ESP32-S3',
    compiler: toolchain('xtensa-esp-elf', 'xtensa-esp32s3-elf-g++'),
    options: ['-mlongcalls'],
    async simulate(listing) {
      const { Machine, parseAssembly } = await import(path.join(emulators, 'xtensa-cycles.mjs'))

      return new Machine(parseAssembly(listing), { bytes: 1 << 20 })
    },
  },
  {
    chip: 'ESP32-S31',
    compiler: toolchain('riscv32-esp-elf', 'riscv32-esp-elf-g++'),
    options: ['-march=rv32imafcb_zicsr_zifencei_zcb_zcmp_zcmt_xesploop_xespv', '-mabi=ilp32f', '-mno-cm-popret'],
    async simulate(listing) {
      const { RiscvMachine } = await import(path.join(emulators, 'riscv-machine.mjs'))

      return new RiscvMachine(listing, { bytes: 1 << 20 })
    },
  },
]
const only = process.argv.find((argument) => argument.startsWith('--chip='))?.slice(7)

for (const { chip, compiler, options, simulate } of chips) {
  if (only && only !== chip) continue
  if (!compiler || !fs.existsSync(emulators)) {
    console.log(`skipped the ${chip}: no compiler for it or no compiler repository beside this one`)
    continue
  }

  // Just what the kernels need of the board's headers.
  const board = `#define CONFIG_IDF_TARGET_${chip.replace('-', '')} 1
#define IN_SECTION_(n) __attribute__((section(".iram1." #n)))
#define IN_SECTION(n) IN_SECTION_(n)
#define IRAM_ATTR IN_SECTION(__COUNTER__)
`
  const wrapped = (board + source).replace('#include "host/simd.h"', fs
    .readFileSync(path.join(include, 'host/simd.h'), 'utf8')
    .replaceAll(/#include "(sdkconfig|freertos\/FreeRTOS|esp_attr)\.h"/g, ''))
  const flags = ['-std=gnu++20', '-O2', ...options, '-ffunction-sections', '-fno-exceptions', '-fno-rtti', '-x', 'c++']
  const listing = compile(compiler, [...flags, '-S', '-o', '-', '-'], wrapped)

  compile(compiler, [...options, '-c', '-x', 'assembler', '-o', '/dev/null', '-'], listing)
  if (process.argv.includes('--listing')) {
    await new Promise((done) => process.stdout.write(listing, done))
    continue
  }

  const machine = await simulate(listing)
  const memory = machine.view.buffer
  const at = { lanes: 0x10000, table: 0x20000, arguments: 0x18000, stack: 0xf000 }

  for (const { name, label, words, before, after } of calls) {
    new Int16Array(memory, at.lanes, LANES).set(before.lanes)
    new Uint8Array(memory, at.table, BYTES).set(before.table)
    new Int32Array(memory, at.arguments, words.length).set(words)
    machine.cycles = 0
    machine.call(`test_${name}`, [at.lanes, at.arguments, at.table], at.stack)
    assert.deepEqual(new Int16Array(memory, at.lanes, LANES), after.lanes, `${chip} ${label}`)
    assert.ok(Buffer.from(memory, at.table, BYTES).equals(Buffer.from(after.table.buffer)), `${chip} ${label}`)
    console.log(`${String(machine.cycles).padStart(7)}  ${label}`)
  }

  console.log(`${calls.length} calls agree with the reference on the ${chip}`)
}
