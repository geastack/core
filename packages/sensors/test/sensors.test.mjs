import test from 'node:test'
import assert from 'node:assert/strict'
import { registerHooks } from 'node:module'

const registers = new Uint8Array(256)
let closes = 0
let opens = 0
let saturated = false
let active = 0
globalThis.__gea_I2C = {
  open(...args) { assert.deepEqual(args, [118, -1, -1, 100000, -1]); return 1 },
  transfer(id, tx, rx) {
    if (rx.length) rx.set(registers.subarray(tx[0], tx[0] + rx.length))
    else registers[tx[0]] = tx[1]
    return true
  },
  close() { closes++ }
}
globalThis.board = {
  Accelerometer: {
    accelerationX: 9.81, accelerationY: 0, accelerationZ: 1,
    gyroscopeX: 180, gyroscopeY: 0, gyroscopeZ: 90,
    start() { opens++ }, close() { opens-- }
  },
  Magnetometer: {
    count: () => 1, open: () => true, close() { active++ },
    read: () => ({ valid: true, saturatedAxes: saturated ? 1 : 0, x: 10, y: 20, z: 30 })
  }
}
const bus = new URL('../../core/runtime/i2c.ts', import.meta.url)
const shim = 'data:text/javascript,' + encodeURIComponent(
  'export { PollingSensor } from "' + new URL('sensor.ts', bus) + '"; export { I2C } from "' + bus + '"; export const { Accelerometer, Magnetometer } = globalThis.board')
registerHooks({ resolve(name, context, next) {
  return name === '@geastack/core' ? { url: shim, shortCircuit: true } : next(name, context)
} })
const { BME280, Accelerometer, Magnetometer } = await import('../src/index.ts')

test('motion units, shared ownership and polling lifecycle', t => {
  t.mock.timers.enable({ apis: ['setInterval'] })
  let calls = 0
  const a = new Accelerometer({ onSample() { calls++ } })
  const b = new Accelerometer()
  b.close()
  assert.equal(opens, 1)
  assert.equal(a.sample().gyroscope.x, Math.PI)
  assert.equal(a.sample().accelerometer.x, 9.81)
  assert.notEqual(a.sample().gyroscope, a.sample().gyroscope)
  a.configure({ intervalMs: 20 })
  t.mock.timers.tick(20)
  assert.equal(calls, 1)
  const cancel = a.onChange(m => { assert.equal(m.gyroscopeZ, Math.PI / 2); calls++ }, 10)
  t.mock.timers.tick(10)
  cancel()
  t.mock.timers.tick(20)
  assert.equal(calls, 2)
  assert.throws(() => a.configure({ intervalMs: 0 }))
  a.close()
  a.close()
  assert.equal(opens, 0)
  assert.throws(() => a.read())
})

test('magnetic saturation never escapes as field strength', () => {
  assert.throws(() => new Magnetometer({ index: 1 }))
  let errors = 0
  const m = new Magnetometer({ onError() { errors++ } })
  assert.deepEqual(m.sample(), { x: 10, y: 20, z: 30 })
  saturated = true
  assert.throws(() => m.read())
  assert.throws(() => m.sample())
  assert.equal(errors, 1)
  m.close()
  assert.equal(active, 1)
})

test('BME280 identity, compensation, nested units and sleep', () => {
  assert.throws(() => new BME280(), /Expected/)
  assert.equal(closes, 1)
  registers[0xd0] = 0x60
  const view = new DataView(registers.buffer)
  ;[27504,26435,-1000,36477,-10685,3024,2855,140,-7,15500,-14600,6000]
    .forEach((value,i) => view.setInt16(0x88 + 2*i, value, true))
  view.setInt16(0xe1, 256, true)
  registers.set([0x65,0x5a,0xc0,0x7e,0xed,0,0x32,0], 0xf7)
  const sensor = new BME280()
  assert.equal(registers[0xf4], 0x27)
  const w = sensor.sample()
  assert.equal(w.thermometer.temperature.toFixed(2), '25.08')
  assert.equal(w.barometer.pressure.toFixed(2), '100653.27')
  assert.equal(w.hygrometer.humidity, 50)
  assert.equal(sensor.read().humidity, 50)
  sensor.close()
  sensor.close()
  assert.equal(registers[0xf4], 0)
  assert.equal(closes, 2)
})

test('a terminal polling failure stops delivery and allows cleanup', t => {
  t.mock.timers.enable({ apis: ['setInterval'] })
  let errors = 0
  saturated = true
  const sensor = new Magnetometer({ onError() { errors++; sensor.close() } })
  sensor.onChange(() => assert.fail('invalid field'), 5)
  t.mock.timers.tick(50)
  assert.equal(errors, 1)
  assert.throws(() => sensor.configure({}))
  saturated = false
})

test('old unsubscribe cannot stop replacement and close cancels delivery', t => {
  t.mock.timers.enable({ apis: ['setInterval'] })
  let calls = 0
  const a = new Accelerometer()
  const old = a.onChange(() => assert.fail('replaced'), 1)
  a.onChange(() => calls++, 10)
  old()
  t.mock.timers.tick(10)
  a.close()
  t.mock.timers.tick(50)
  assert.equal(calls, 1)
})
