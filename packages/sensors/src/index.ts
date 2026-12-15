// SPDX-License-Identifier: GPL-3.0-only
import { Accelerometer as imu, Magnetometer as compass, I2C, PollingSensor } from '@geastack/core'
import type { SensorOptions, SensorVector as Vector, MotionReading as Motion, WeatherReading as Weather } from '@geastack/core'

export type { SensorOptions, Vector, Motion, Weather }

export interface MagneticOptions extends SensorOptions { index?: number }
export interface BME280Options extends SensorOptions {
  address?: number
  data?: number
  clock?: number
  hz?: number
}

let motionUsers = 0
export class Accelerometer extends PollingSensor {
  constructor(options: SensorOptions = {}) {
    super(options)
    if (!motionUsers) imu.start()
    motionUsers++
    this.configure({})
  }

  read(): Motion {
    this.check()
    const scale = Math.PI / 180
    return { x: imu.accelerationX, y: imu.accelerationY, z: imu.accelerationZ,
      gyroscopeX: imu.gyroscopeX * scale, gyroscopeY: imu.gyroscopeY * scale, gyroscopeZ: imu.gyroscopeZ * scale }
  }

  sample() {
    const m = this.read()
    return { accelerometer: { x: m.x, y: m.y, z: m.z },
      gyroscope: { x: m.gyroscopeX, y: m.gyroscopeY, z: m.gyroscopeZ } }
  }

  onChange(callback: (value: Motion) => void, intervalMs = 100): () => void {
    return this.watch(() => callback(this.read()), intervalMs)
  }

  close(): void {
    if (this.closed) return
    super.close()
    if (--motionUsers === 0) imu.close()
  }
}

let magneticUsers = 0
export class Magnetometer extends PollingSensor {
  private index: number
  constructor(options: MagneticOptions = {}) {
    super(options)
    this.index = options.index ?? 0
    if (!Number.isInteger(this.index) || this.index < 0 || this.index >= compass.count() ||
        (!magneticUsers && !compass.open())) throw new Error('Magnetometer unavailable')
    magneticUsers++
    this.configure({})
  }

  read(): Vector {
    this.check()
    const m = compass.read(this.index)
    if (!m.valid || m.saturatedAxes) this.fail()
    return { x: m.x, y: m.y, z: m.z }
  }

  sample(): Vector { return this.read() }

  onChange(callback: (value: Vector) => void, intervalMs = 100): () => void {
    return this.watch(() => callback(this.read()), intervalMs)
  }

  close(): void {
    if (this.closed) return
    super.close()
    if (--magneticUsers === 0) compass.close()
  }
}

// Bosch BST-BME280-DS002, sections 4.2 and 8.2 (floating point).
function signed(n: number, range: number): number {
  return n >= range / 2 ? n - range : n
}

function word(bytes: Uint8Array, offset: number): number {
  return bytes[offset] + bytes[offset + 1] * 256
}

export class BME280 extends PollingSensor {
  private bus: I2C
  private trim: number[] = []

  constructor(options: BME280Options = {}) {
    super(options)
    this.bus = new I2C({ address: options.address ?? 0x76, data: options.data,
      clock: options.clock, hz: options.hz })
    try {
      if (this.bus.readRegister(0xd0) !== 0x60) throw new Error('Expected BME280')
      this.bus.writeRegister(0xf4, 0)
      let attempts = 100
      while (this.bus.readRegister(0xf3) & 9) {
        if (--attempts === 0) throw new Error('BME280 busy')
      }
      const a = this.bus.readRegisters(0x88, 26)
      const b = this.bus.readRegisters(0xe1, 7)
      for (let i = 0; i < 12; i++) {
        const n = word(a, i * 2)
        this.trim.push(i === 0 || i === 3 ? n : signed(n, 65536))
      }
      if (!this.trim[3]) throw new Error('Invalid BME280 trim')
      this.trim.push(a[25], signed(word(b, 0), 65536), b[2],
        signed(b[3] * 16 + (b[4] & 15), 4096),
        signed(b[5] * 16 + (b[4] >> 4), 4096), signed(b[6], 256))
      this.bus.writeRegister(0xf5, 0)
      this.bus.writeRegister(0xf2, 1)
      this.bus.writeRegister(0xf4, 0x27)
      this.configure({})
    } catch (error) {
      this.bus.close()
      throw error
    }
  }

  read(): Weather {
    this.check()
    try {
      return this.compensate(this.bus.readRegisters(0xf7, 8))
    } catch {
      return this.fail()
    }
  }

  private compensate(raw: Uint8Array): Weather {
    const c = this.trim
    const p = raw[0] * 4096 + raw[1] * 16 + (raw[2] >> 4)
    const t = raw[3] * 4096 + raw[4] * 16 + (raw[5] >> 4)
    const h = raw[6] * 256 + raw[7]
    if (p === 524288 || t === 524288 || h === 32768) throw new Error('Missing conversion')
    const delta = t / 131072 - c[0] / 8192
    const fine = (t / 16384 - c[0] / 1024) * c[1] + delta * delta * c[2]
    const x = fine / 2 - 64000
    const offset = (x * x * c[8] / 32768 + x * c[7] * 2) / 4 + c[6] * 65536
    const gain = (1 + (c[5] * x * x / 524288 + c[4] * x) / 524288 / 32768) * c[3]
    if (!gain) throw new Error('Invalid pressure gain')
    const base = (1048576 - p - offset / 4096) * 6250 / gain
    const pressure = base + (c[11] * base * base / 2147483648 + base * c[10] / 32768 + c[9]) / 16
    const y = fine - 76800
    const rh = (h - c[15] * 64 - c[16] * y / 16384) * c[13] / 65536 *
      (1 + c[17] * y / 67108864 * (1 + c[14] * y / 67108864))
    const humidity = Math.min(100, Math.max(0, rh * (1 - c[12] * rh / 524288)))
    return { temperature: fine / 5120, pressure, humidity }
  }

  sample() {
    const w = this.read()
    return { thermometer: { temperature: w.temperature }, barometer: { pressure: w.pressure },
      hygrometer: { humidity: w.humidity } }
  }

  onChange(callback: (value: Weather) => void, intervalMs = 1000): () => void {
    return this.watch(() => callback(this.read()), intervalMs)
  }

  close(): void {
    if (this.closed) return
    super.close()
    try { this.bus.writeRegister(0xf4, 0) } finally { this.bus.close() }
  }
}
