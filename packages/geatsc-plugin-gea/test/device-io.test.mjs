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
  runInNewContext(outputText, { exports, ...host })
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
  assert.equal(sensor.writeRead(bytes.subarray(1, 2), bytes.subarray(2)), 1)
  assert.deepEqual([...bytes], [0, 0xd0, 96])
  sensor.write(bytes.subarray(0, 1))
  assert.equal(sensor.read(bytes), 3)
  assert.throws(() => sensor.write(bytes, false), /writeRead/)
  assert.deepEqual([...new Uint8Array(sensor.read(2))], [96, 96])
  assert.deepEqual([...new Uint8Array(sensor.writeRead(new Uint8Array([9]), 1))], [96])
  sensor.close()
  sensor.close()
  assert.throws(() => sensor.read(bytes), /closed/)
  assert.deepEqual(calls, [[118, -1, -1, 100000], [5, 208, 1], [5, 0, 0], [5, 3], [5, 2], [5, 9, 1], [5]])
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
    [118, -1, -1, 100000], [7, [208], 1], [7, [247], 3], [7, [244, 39], 0],
    [7, [255], 1], [7], [118, 39, 38, 400000], [7],
  ])
})
