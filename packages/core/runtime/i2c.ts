declare const __gea_I2C: {
  open(address: number, data: number, clock: number, hz: number): number
  transfer(handle: number, tx: Uint8Array, rx: Uint8Array): boolean
  close(handle: number): void
}

export interface I2COptions {
  address: number
  data?: number
  clock?: number
  hz?: number
  format?: 'buffer'
}

/** Synchronous ECMA-419 style initiator. Omit both pins for the board bus. */
export class I2C {
  private handle: number
  private empty = new Uint8Array(0)
  get format(): string { return 'buffer' }

  constructor(addressOrOptions: number | I2COptions) {
    const options: I2COptions = typeof addressOrOptions === 'number'
      ? { address: addressOrOptions }
      : addressOrOptions
    const data = options.data ?? -1
    const clock = options.clock ?? -1
    const hz = options.hz ?? 100000
    if ((options.format ?? 'buffer') !== 'buffer' ||
        !Number.isInteger(options.address) || options.address < 0 || options.address > 127 ||
        !Number.isInteger(hz) || hz < 1 || hz > 1000000 ||
        !Number.isInteger(data) || !Number.isInteger(clock) ||
        (options.data !== undefined || options.clock !== undefined) &&
          (data < 0 || clock < 0 || data === clock)) throw new RangeError('Invalid I2C options')
    if (typeof __gea_I2C === 'undefined') throw new Error('I2C unavailable')
    this.handle = __gea_I2C.open(options.address, data, clock, hz)
    if (!this.handle) throw new Error('I2C unavailable')
  }

  private exchange(tx: Uint8Array, rx: Uint8Array, stop: boolean): void {
    if (!this.handle) throw new Error('I2C closed')
    if (!stop) throw new Error('Use writeRead for repeated START')
    if (!__gea_I2C.transfer(this.handle, tx, rx)) throw new Error('I2C transfer failed')
  }

  read(length: number, stop?: boolean): ArrayBuffer
  read(buffer: Uint8Array, stop?: boolean): number
  read(buffer: number | Uint8Array, stop = true): number | ArrayBuffer {
    if (typeof buffer === 'number') {
      const bytes = new Uint8Array(buffer)
      this.exchange(this.empty, bytes, stop)
      return bytes.buffer
    }
    this.exchange(this.empty, buffer, stop)
    return buffer.byteLength
  }

  write(buffer: Uint8Array, stop = true): void {
    this.exchange(buffer, this.empty, stop)
  }

  writeRead(tx: Uint8Array, length: number): ArrayBuffer
  writeRead(tx: Uint8Array, rx: Uint8Array): number
  writeRead(tx: Uint8Array, rx: number | Uint8Array): number | ArrayBuffer {
    if (typeof rx === 'number') {
      const bytes = new Uint8Array(rx)
      this.exchange(tx, bytes, true)
      return bytes.buffer
    }
    this.exchange(tx, rx, true)
    return rx.byteLength
  }

  private checkByte(value: number): void {
    if (!Number.isInteger(value) || value < 0 || value > 255)
      throw new RangeError('Expected an unsigned register byte')
  }

  /** Read an 8-bit register using a repeated START. */
  readRegister(register: number): number {
    return this.readRegisters(register, 1)[0]
  }

  /** One contiguous read. The peripheral controls register auto-increment. */
  readRegisters(register: number, length: number): Uint8Array {
    this.checkByte(register)
    if (!Number.isSafeInteger(length) || length < 1)
      throw new RangeError('Invalid register count')
    const bytes = new Uint8Array(length)
    this.writeRead(new Uint8Array([register]), bytes)
    return bytes
  }

  /** Send an 8-bit register address and value in one transaction. */
  writeRegister(register: number, value: number): void {
    this.checkByte(register)
    this.checkByte(value)
    this.write(new Uint8Array([register, value]))
  }

  close(): void {
    if (this.handle) __gea_I2C.close(this.handle)
    this.handle = 0
  }
}
export default I2C
