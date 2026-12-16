import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { runInNewContext } from 'node:vm'
import test from 'node:test'
import ts from 'typescript'

function runtime(name, host) {
  const source = readFileSync(new URL('../../core/runtime/' + name + '.ts', import.meta.url), 'utf8')
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.CommonJS },
  })
  const exports = {}
  runInNewContext(outputText, { exports, Uint8Array, Int8Array, ArrayBuffer, SharedArrayBuffer, DataView, ...host })
  return exports
}

test('I2C shares defaults and does a single repeated-start transfer into the requested view', () => {
  const calls = []
  const { I2C } = runtime('i2c', { __gea_I2C: {
    open(...args) { calls.push(args); return 5 },
    transfer(id, tx, rx) {
      calls.push([id, ...tx, rx.length])
      rx.fill(96)
      return true
    },
    close(id) { calls.push([id]) },
  } })
  for (const bad of [{ address: 128 }, { address: 1.5 }, { data: 2 }, { clock: 1 }, { hz: 0 }])
    assert.throws(() => new I2C({ address: 0x76, ...bad }), /Invalid/)
  const sensor = new I2C({ address: 0x76 })
  const bytes = new Uint8Array([0, 0xd0, 0])
  const destination = bytes.subarray(2)
  assert.equal(sensor.writeRead(bytes.subarray(1, 2), destination), destination)
  assert.deepEqual([...bytes], [0, 0xd0, 96])
  sensor.write(bytes.subarray(0, 1))
  assert.equal(sensor.read(bytes), 3)
  assert.deepEqual([...new Uint8Array(sensor.read(2))], [96, 96])
  assert.deepEqual([...new Uint8Array(sensor.writeRead(new Uint8Array([9]), 1))], [96])
  sensor.close()
  sensor.close()
  assert.throws(() => sensor.read(bytes), /closed/)
  assert.deepEqual(calls, [[118, -1, -1, 100000, -1], [5, 208, 1], [5, 0, 0], [5, 3], [5, 2], [5, 9, 1], [5]])
})

test('timer, GPIO and combined wake sources are validated before shutdown', () => {
  const calls = []
  const { Power } = runtime('device-power', { __gea_DevicePower: {
    sleep(...args) { calls.push(args); return true },
    reason() { return 2 },
    external(on) { return on },
    radioSleep() { return false },
  } })
  for (const bad of [{}, { seconds: -1 }, { seconds: NaN }, { wakePin: 64 }, { wakePin: 1.2 }])
    assert.throws(() => Power.deepSleep(bad), /Invalid/)
  Power.deepSleep({ seconds: 3 })
  Power.deepSleep({ wakePin: 0 })
  Power.deepSleep({ seconds: 60, wakePin: 21, wakeHigh: true })
  assert.deepEqual(calls, [[3, -1, false], [0, 0, false], [60, 21, true]])
  assert.equal(Power.wakeReason(), 'gpio')
  assert.equal(Power.sleepRadio(), false)
  assert.equal(Power.setExternalPower(true), true)
})

test('register helpers use the same I2C bus and enforce byte boundaries', () => {
  const calls = []
  const { I2C } = runtime('i2c', { __gea_I2C: {
    open(...args) { calls.push(args); return 7 },
    transfer(id, tx, rx) {
      calls.push([id, [...tx], rx.length])
      if (tx[0] === 0xff) return false
      for (let i = 0; i < rx.length; i++) rx[i] = 96 + i
      return true
    },
    close(id) { calls.push([id]) },
  } })
  assert.throws(() => new I2C(128), /Invalid/)
  const sensor = new I2C(0x76)
  assert.equal(sensor.readRegister(0xd0), 96)
  assert.deepEqual([...sensor.readRegisters(0xf7, 3)], [96, 97, 98])
  sensor.writeRegister(0xf4, 0x27)
  for (const bad of [-1, 0.1, 256, NaN]) {
    assert.throws(() => sensor.readRegister(bad), /byte/)
    assert.throws(() => sensor.writeRegister(0, bad), /byte/)
  }
  assert.throws(() => sensor.readRegisters(0, 0), /count/)
  assert.throws(() => sensor.readRegister(255), /transfer failed/)
  sensor.close()
  assert.throws(() => sensor.writeRegister(1, 2), /closed/)
  const explicit = new I2C({ address: 0x76, data: 39, clock: 38, hz: 400000 })
  explicit.close()
  assert.deepEqual(calls, [
    [118, -1, -1, 100000, -1], [7, [208], 1], [7, [247], 3], [7, [244, 39], 0],
    [7, [255], 1], [7], [118, 39, 38, 400000, -1], [7],
  ])
})

test('I2C.Async queues transfers, preserves views and drains before closing', async () => {
  const queue = []
  const closed = []
  const { I2C } = runtime('i2c', { __gea_I2C: {
    open: () => 7,
    submit(id, tx, rx, done) {
      if (queue.length === 3) return false
      queue.push({ id, tx: [...tx], rx, done })
      return true
    },
    close(id) { closed.push(id) }
  } })
  const bus = new I2C.Async(0x76)
  const bytes = new Uint8Array([9, 0, 9])
  const first = bus.readRegister(0xd0)
  const second = bus.writeRead(new Uint8Array([0xf3]), bytes.subarray(1, 2))
  const third = bus.writeRegister(4, 5)
  assert.deepEqual(queue.map(q => q.tx), [[208], [243], [4, 5]])
  await assert.rejects(bus.read(1), /queue full/)
  await assert.rejects(bus.writeRegister(-1, 2), /unsigned/)
  bus.close()
  bus.close()
  await assert.rejects(bus.write(new Uint8Array()), /closed/)
  queue[0].rx.fill(96)
  queue[0].done(0)
  assert.equal(await first, 96)
  queue[1].rx.fill(42)
  queue[1].done(0)
  assert.equal(await second, 1)
  assert.deepEqual([...bytes], [9, 42, 9])
  assert.deepEqual(closed, [])
  queue[2].done(-1)
  await assert.rejects(third, /transfer failed/)
  assert.deepEqual(closed, [7])
})

test('I2C.Async callbacks receive error-first results and promise reads return buffers', async () => {
  const { I2C } = runtime('i2c', { __gea_I2C: {
    open: () => 2, close() {},
    submit(id, tx, rx, done) {
      rx.fill(17)
      queueMicrotask(() => done(tx[0] === 255 ? -1 : 0))
      return true
    }
  } })
  const device = new I2C.Async({ address: 0x76 })
  const results = []
  assert.equal(device.read(1, (err, buf) => results.push([err, ...new Uint8Array(buf)])), undefined)
  device.read(new Uint8Array(2), true, (err, size) => results.push([err, size]))
  device.write(new Uint8Array([255]), err => results.push(err.message))
  device.writeRead(new Uint8Array([1]), 1, (err, buf) => results.push([err, ...new Uint8Array(buf)]))
  assert.deepEqual(results, [])
  assert.deepEqual([...new Uint8Array(await device.read(2))], [17, 17])
  assert.deepEqual(results, [[null, 17], [null, 2], 'I2C transfer failed', [null, 17]])
  device.close()
})

for (const asyncMode of [false, true]) {
  test('I2C' + (asyncMode ? '.Async' : '') + ' accepts Byte Buffers and propagates STOP per transaction', async () => {
    const calls = []
    function transfer(id, tx, rx, stop) {
      assert.equal(id, 1)
      assert.ok(tx instanceof Uint8Array && rx instanceof Uint8Array)
      calls.push([[...tx], rx.length, stop])
      rx.fill(0xfe)
      return true
    }
    const { I2C } = runtime('i2c', { __gea_I2C: {
      open: () => 1, close() {}, transfer,
      submit(id, tx, rx, done, stop) {
        queueMicrotask(() => done(transfer(id, tx, rx, stop) ? 0 : -1))
        return true
      }
    } })
    const bus = asyncMode ? new I2C.Async(0x76) : new I2C(0x76)
    const raw = new ArrayBuffer(4)
    const shared = new SharedArrayBuffer(4)
    new Uint8Array(raw).set([9, 0xd0, 0x7f, 9])
    const view = new DataView(raw, 1, 2)
    const signed = new Int8Array(shared, 1, 2)
    await bus.write(view, false)
    assert.equal(await bus.read(signed, false), 2)
    assert.deepEqual([...new Uint8Array(shared)], [0, 254, 254, 0])
    assert.equal(await bus.writeRead(signed, view), asyncMode ? 2 : view)
    assert.deepEqual([...new Uint8Array(raw)], [9, 254, 254, 9])
    await bus.write(raw, false)
    assert.equal(await bus.read(shared), 4)
    assert.equal(await bus.writeRead(shared, raw), asyncMode ? 4 : raw)
    assert.deepEqual(calls, [
      [[208, 127], 0, false], [[], 2, false], [[254, 254], 2, true],
      [[9, 254, 254, 9], 0, false], [[], 4, true], [[254, 254, 254, 254], 4, true]
    ])
    assert.throws(() => bus.write(new Uint16Array(2)), /byte buffer/)
    if (asyncMode) {
      await new Promise((resolve, reject) => bus.write(view, false, err => err ? reject(err) : resolve()))
      await new Promise((resolve, reject) => bus.read(view, false, err => err ? reject(err) : resolve()))
      assert.deepEqual(calls.slice(-2), [[[254, 254], 0, false], [[], 2, false]])
    }
    bus.close()
  })
}
