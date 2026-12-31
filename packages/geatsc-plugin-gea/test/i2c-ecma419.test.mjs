import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import { runInNewContext } from 'node:vm'
import test from 'node:test'
import ts from 'typescript'

const source = readFileSync(new URL('../../core/runtime/i2c.ts', import.meta.url), 'utf8')
const { outputText } = ts.transpileModule(source, {
  compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.CommonJS },
})

function fixture(asyncByte = 0) {
  const events = []
  const pending = []
  const exports = {}
  const host = {
    open(...args) { events.push(['open', ...args]); return 3 },
    close(handle) { events.push(['close', handle]) },
    transfer(handle, tx, rx, stop, op) {
      events.push([op, stop, tx.length, rx.length])
      rx.fill(0x61)
      return true
    },
    submit(handle, tx, rx, callback, stop, op) {
      events.push([op, stop, tx.length, rx.length])
      rx.fill(asyncByte)
      pending.push(callback)
      return true
    },
  }
  runInNewContext(outputText, { exports, __gea_I2C: host, Uint8Array, Int8Array, ArrayBuffer, SharedArrayBuffer, DataView })
  return { I2C: exports.default, events, pending }
}

for (const asyncMode of [false, true]) {
  const name = asyncMode ? 'I2C.Async' : 'I2C'
  test(name + ' constructor, port, target, format and close', () => {
    const { I2C, events } = fixture()
    const Device = asyncMode ? I2C.Async : I2C
    const target = { tag: 4 }
    for (const bad of [{ port: -1 }, { port: 0.5 }, { hz: 0 }, { data: 1 }, { format: 'number' }, { onReadable: 5 }])
      assert.throws(() => new Device({ address: 0x76, ...bad }), /Invalid/)
    const bus = new Device({ address: 0x76, data: 39, clock: 38, hz: 400000, port: 0, target, io: 2 })
    assert.deepEqual(events, [['open', 118, 39, 38, 400000, 0]])
    assert.equal(bus.target, target)
    bus.target = 9
    assert.equal(bus.target, 9)
    bus.format = 'buffer'
    assert.equal(bus.format, 'buffer')
    assert.throws(() => { bus.format = 'number' }, /format/)
    for (const bad of [-1, 0.5, NaN, Infinity, undefined, {}, { byteLength: 1 }, null, '1'])
      assert.throws(() => bus.read(bad))
    const detached = new Uint8Array(1)
    structuredClone(detached.buffer, { transfer: [detached.buffer] })
    assert.throws(() => bus.write(detached))
    assert.throws(() => bus.read(1, 'false'))
    assert.throws(() => bus.writeRead(new Uint8Array(1), -1))
    bus.close()
    bus.close()
    assert.deepEqual(events.slice(1), [['close', 3]])
    assert.throws(() => bus.format, /closed/)
    if (asyncMode) assert.throws(() => bus.read(1, () => {}), /closed/)
    else assert.throws(() => bus.read(1), /closed/)
  })
}

test('address-only direction and optional inter-phase STOP survive the native boundary', () => {
  const { I2C, events } = fixture()
  const bus = new I2C(1)
  bus.write(new Uint8Array(0))
  assert.equal(bus.read(0).byteLength, 0)
  const rx = new DataView(new ArrayBuffer(4), 2, 1)
  assert.equal(bus.writeRead(new Int8Array(2), rx), rx)
  assert.equal(rx.getUint8(0), 0x61)
  bus.writeRead(new Uint8Array(0), 0, true)
  assert.deepEqual(events.slice(1), [[0,true,0,0],[1,true,0,0],[2,true,2,1],[3,true,0,0]])
  bus.close()
})

test('callback receivers, counts, error arity and asynchronous close after FIFO drain', async () => {
  const { I2C, events, pending } = fixture()
  const bus = new I2C.Async(1)
  const tx = new Uint8Array([5, 6])
  const rx = new Int8Array(4)
  const calls = []
  function callback(...args) { calls.push([this, ...args]) }
  bus.write(tx, callback)
  bus.read(rx, callback)
  bus.read(2, false, callback)
  bus.writeRead(tx, rx, true, callback)
  bus.read(0, callback)
  bus.close(callback)
  bus.close(callback)
  assert.equal(calls.length, 0)
  assert.deepEqual(events.slice(1), [[0,true,2,0],[1,true,0,4],[1,false,0,2],[3,true,2,4],[1,true,0,0]])
  pending.forEach((done,i) => done(i === 4 ? -1 : 0))
  await Promise.resolve()
  assert.equal(calls.length, 6)
  assert.ok(calls.every(call => call[0] === bus))
  assert.deepEqual(calls[0], [bus, null, tx, 2])
  assert.deepEqual(calls[1], [bus, null, 4, 4])
  assert.deepEqual(calls[2], [bus, null, new ArrayBuffer(2), 2])
  assert.deepEqual(calls[3], [bus, null, rx, 2])
  assert.equal(calls[4].length, 2)
  assert.match(calls[4][1].message, /failed/)
  assert.deepEqual(calls[5], [bus, null])
  assert.deepEqual(events.at(-1), ['close', 3])
})

test('bad callbacks fail before admission and idle close is asynchronous', async () => {
  const { I2C, pending } = fixture()
  const bus = new I2C.Async(1)
  assert.throws(() => bus.read(1, true, 5))
  assert.throws(() => bus.write(new Uint8Array(1), true, {}))
  assert.throws(() => bus.writeRead(new Uint8Array(1), 1, false, 1))
  assert.throws(() => bus.close(1))
  assert.equal(pending.length, 0)
  let called = false
  bus.close(function (err) { assert.equal(this, bus); assert.equal(err, null); called = true })
  assert.equal(called, false)
  await Promise.resolve()
  assert.equal(called, true)
})

test('shrinking a destination during an outstanding read reports an error', async () => {
  const { I2C, pending } = fixture()
  const bus = new I2C.Async(1)
  const data = new ArrayBuffer(8, { maxByteLength: 16 })
  const view = new DataView(data, 4, 4)
  const promise = bus.read(view)
  data.resize(6)
  pending.shift()(0)
  await assert.rejects(promise, /transfer failed/)
  bus.close()
})

test('single register reads return the transferred byte on both APIs', async () => {
  const { I2C, pending } = fixture(0x61)
  const bus = new I2C(1)
  assert.equal(bus.readRegister(0), 0x61)
  assert.throws(() => bus.readRegister(256), /unsigned register byte/)
  bus.close()

  const asyncBus = new I2C.Async(1)
  const value = asyncBus.readRegister(0xff)
  pending.shift()(0)
  assert.equal(await value, 0x61)
  await assert.rejects(asyncBus.readRegister(-1), /Invalid register/)
  asyncBus.close()
})

test('I2C compiles in strict consumers with unchecked indexed access enabled', () => {
  const file = new URL('../../core/runtime/i2c.ts', import.meta.url)
  const program = ts.createProgram([fileURLToPath(file)], {
    target: ts.ScriptTarget.ES2022,
    strict: true,
    noUncheckedIndexedAccess: true,
    noEmit: true,
    types: [],
  })
  const errors = ts.getPreEmitDiagnostics(program)
  assert.deepEqual(errors.map(error => ts.flattenDiagnosticMessageText(error.messageText, '\n')), [])
})
