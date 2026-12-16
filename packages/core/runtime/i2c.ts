declare const __gea_I2C: {
  open(address: number, data: number, clock: number, hz: number): number
  submit(handle: number, tx: Uint8Array, rx: Uint8Array, callback: (status: number) => void): boolean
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

function openDevice(addressOrOptions: number | I2COptions): number {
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
  const handle = __gea_I2C.open(options.address, data, clock, hz)
  if (!handle) throw new Error('I2C unavailable')
  return handle
}

type Completion<T> = { done(error: Error | null, result?: T): void }['done']

/** FIFO transfers. Omitting the ECMA-419 callback returns a Promise. */
export class AsyncI2C {
  private handle: number
  private pending = 0
  private closed = false
  private empty = new Uint8Array(0)
  get format(): string { return 'buffer' }

  constructor(options: number | I2COptions) { this.handle = openDevice(options) }

  private exchange(tx: Uint8Array, rx: Uint8Array, stop: boolean): Promise<void> {
    return new Promise<void>((resolve, reject) => {
      if (this.closed) { reject(new Error('I2C closed')); return }
      if (!stop) { reject(new Error('Use writeRead for repeated START')); return }
      const accepted = __gea_I2C.submit(this.handle, tx, rx, (status: number) => {
        this.pending--
        if (this.closed && this.pending === 0) __gea_I2C.close(this.handle)
        if (status === 0) resolve()
        else reject(new Error('I2C transfer failed'))
      })
      if (accepted) this.pending++
      else reject(new Error('I2C queue full or unavailable'))
    })
  }

  read(length: number, stop?: boolean): Promise<ArrayBuffer>
  read(buffer: Uint8Array, stop?: boolean): Promise<number>
  read(length: number, callback: Completion<ArrayBuffer>): void
  read(buffer: Uint8Array, callback: Completion<number>): void
  read(length: number, stop: boolean, callback: Completion<ArrayBuffer>): void
  read(buffer: Uint8Array, stop: boolean, callback: Completion<number>): void
  read(rx: number | Uint8Array, option: boolean | Completion<ArrayBuffer | number> = true, cb?: Completion<ArrayBuffer | number>): Promise<ArrayBuffer | number> | void {
    return this.receive(this.empty, rx, typeof option === 'boolean' ? option : true, typeof option === 'function' ? option : cb)
  }

  write(tx: Uint8Array, stop?: boolean): Promise<void>
  write(tx: Uint8Array, callback: Completion<void>): void
  write(tx: Uint8Array, stop: boolean, callback: Completion<void>): void
  write(tx: Uint8Array, option: boolean | Completion<void> = true, cb?: Completion<void>): Promise<void> | void {
    const callback = typeof option === 'function' ? option : cb
    const result = this.exchange(tx, this.empty, typeof option === 'boolean' ? option : true)
    if (!callback) return result
    result.then(() => callback(null), (error: Error) => callback(error))
  }

  writeRead(tx: Uint8Array, length: number): Promise<ArrayBuffer>
  writeRead(tx: Uint8Array, rx: Uint8Array): Promise<number>
  writeRead(tx: Uint8Array, length: number, callback: Completion<ArrayBuffer>): void
  writeRead(tx: Uint8Array, rx: Uint8Array, callback: Completion<number>): void
  writeRead(tx: Uint8Array, rx: number | Uint8Array, cb?: Completion<ArrayBuffer | number>): Promise<ArrayBuffer | number> | void {
    return this.receive(tx, rx, true, cb)
  }

  private receive(tx: Uint8Array, rx: number | Uint8Array, stop: boolean, cb?: Completion<ArrayBuffer | number>): Promise<ArrayBuffer | number> | void {
    const bytes = typeof rx === 'number' ? new Uint8Array(rx) : rx
    const result = this.exchange(tx, bytes, stop)
    if (!cb) return result.then(() => typeof rx === 'number' ? bytes.buffer as ArrayBuffer : bytes.byteLength)
    result.then(() => cb(null, typeof rx === 'number' ? bytes.buffer as ArrayBuffer : bytes.byteLength), (error: Error) => cb(error))
  }

  async readRegisters(register: number, length: number): Promise<Uint8Array> {
    if (!Number.isInteger(register) || register < 0 || register > 255 ||
        !Number.isSafeInteger(length) || length < 1) throw new RangeError('Invalid register or count')
    const bytes = new Uint8Array(length)
    await this.exchange(new Uint8Array([register]), bytes, true)
    return bytes
  }

  async readRegister(register: number): Promise<number> {
    const bytes = await this.readRegisters(register, 1)
    return bytes[0]
  }

  async writeRegister(register: number, value: number): Promise<void> {
    if (!Number.isInteger(register) || register < 0 || register > 255 ||
        !Number.isInteger(value) || value < 0 || value > 255) throw new RangeError('Expected unsigned bytes')
    await this.exchange(new Uint8Array([register, value]), this.empty, true)
  }

  close(): void {
    if (this.closed) return
    this.closed = true
    if (!this.pending) __gea_I2C.close(this.handle)
  }
}

/** Synchronous ECMA-419 style initiator. Omit both pins for the board bus. */
export class I2C {
  private handle: number
  private empty = new Uint8Array(0)
  get format(): string { return 'buffer' }

  static readonly Async = AsyncI2C
  constructor(addressOrOptions: number | I2COptions) {
    this.handle = openDevice(addressOrOptions)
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
