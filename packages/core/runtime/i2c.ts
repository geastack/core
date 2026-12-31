declare const __gea_I2C: {
  open(address: number, data: number, clock: number, hz: number, port: number): number
  submit(handle: number, tx: Uint8Array, rx: Uint8Array, callback: (status: number) => void, stop: boolean, operation: number): boolean
  transfer(handle: number, tx: Uint8Array, rx: Uint8Array, stop: boolean, operation: number): boolean
  close(handle: number): void
}

/** ECMA-419 Byte Buffer. Only the addressed bytes of a view are transferred. */
export type I2CByteBuffer = ArrayBuffer | SharedArrayBuffer | Uint8Array | Int8Array | DataView

function byteView(value: I2CByteBuffer): Uint8Array {
  if (value == null || typeof value !== 'object' || typeof value.byteLength !== 'number')
    throw new TypeError('Expected an I2C byte buffer')
  if (value instanceof Uint8Array) {
    // Constructing even an empty view checks attachment.
    if (!value.byteLength) new Uint8Array(value.buffer, value.byteOffset, 0)
    return value
  }
  if (ArrayBuffer.isView(value)) {
    if ('BYTES_PER_ELEMENT' in value && value.BYTES_PER_ELEMENT !== 1) throw new TypeError('Expected an I2C byte buffer')
    return new Uint8Array(value.buffer, value.byteOffset, value.byteLength)
  }
  const bytes = new Uint8Array(value)
  if (bytes.byteLength !== value.byteLength) throw new TypeError('Expected an I2C byte buffer')
  return bytes
}

export interface I2COptions {
  address: number
  port?: number
  target?: unknown
  io?: unknown
  onReadable?: (() => void) | null
  data?: number
  clock?: number
  hz?: number
  format?: 'buffer'
}

function openDevice(addressOrOptions: number | I2COptions): number {
  const options: I2COptions = typeof addressOrOptions === 'number'
    ? { address: addressOrOptions }
    : addressOrOptions
  if (!options || typeof options !== 'object') throw new TypeError('Invalid I2C options')
  if (options.onReadable != null && typeof options.onReadable !== 'function') throw new TypeError('Invalid onReadable')
  const port = options.port === undefined ? -1 : options.port
  const data = options.data ?? -1
  const clock = options.clock ?? -1
  const hz = options.hz === undefined ? 100000 : options.hz
  if ((options.format !== undefined && options.format !== 'buffer') ||
      (options.port !== undefined && (!Number.isInteger(port) || port < 0 || port > 255)) ||
      !Number.isInteger(options.address) || options.address < 0 || options.address > 127 ||
      !Number.isInteger(hz) || hz < 1 || hz > 1000000 ||
      !Number.isInteger(data) || !Number.isInteger(clock) ||
      (options.data !== undefined || options.clock !== undefined) &&
        (data < 0 || clock < 0 || data === clock)) throw new RangeError('Invalid I2C options')
  if (typeof __gea_I2C === 'undefined') throw new Error('I2C unavailable')
  const handle = __gea_I2C.open(options.address, data, clock, hz, port)
  if (!handle) throw new Error('I2C unavailable')
  return handle
}

function checkStop(stop: boolean): void {
  if (typeof stop !== 'boolean') throw new TypeError('Expected a boolean stop argument')
}

function allocateRead(length: number): Uint8Array {
  // Section 10.5 explicitly permits address-only operations.
  if (!Number.isSafeInteger(length) || length < 0) throw new RangeError('Invalid I2C read length')
  return new Uint8Array(length)
}

type Completion<T> = { done(this: AsyncI2C, error: Error | null, result?: T, count?: number): void }['done']
type CloseCallback = (this: AsyncI2C, error: Error | null) => void

/** FIFO transfers. Omitting the ECMA-419 callback returns a Promise. */
export class AsyncI2C {
  private handle: number
  private pending = 0
  private closed = false
  private empty = new Uint8Array(0)
  target: unknown
  get format(): string {
    if (!this.handle) throw new Error('I2C closed')
    return 'buffer'
  }
  set format(value: string) {
    if (!this.handle) throw new Error('I2C closed')
    if (value !== 'buffer') throw new RangeError('Invalid I2C format')
  }

  private onClose?: CloseCallback

  constructor(options: number | I2COptions) {
    this.handle = openDevice(options)
    if (typeof options !== 'number') this.target = options.target
  }

  private finishClose(): void {
    __gea_I2C.close(this.handle)
    this.handle = 0
    const callback = this.onClose
    this.onClose = undefined
    if (callback) Promise.resolve().then(() => callback.call(this, null))
  }

  private exchange(tx: Uint8Array, rx: Uint8Array, stop: boolean, operation: number): Promise<void> {
    checkStop(stop)
    const capacity = rx.byteLength
    return new Promise<void>((resolve, reject) => {
      if (this.closed) { reject(new Error('I2C closed')); return }
      const accepted = __gea_I2C.submit(this.handle, tx, rx, (status: number) => {
        this.pending--
        if (status === 0 && rx.byteLength >= capacity) resolve()
        else reject(new Error('I2C transfer failed'))
        if (this.closed && this.pending === 0) this.finishClose()
      }, stop, operation)
      if (accepted) this.pending++
      else reject(new Error('I2C queue full or unavailable'))
    })
  }

  read(length: number, stop?: boolean): Promise<ArrayBuffer>
  read(buffer: I2CByteBuffer, stop?: boolean): Promise<number>
  read(length: number, callback: Completion<ArrayBuffer>): void
  read(buffer: I2CByteBuffer, callback: Completion<number>): void
  read(length: number, stop: boolean, callback: Completion<ArrayBuffer>): void
  read(buffer: I2CByteBuffer, stop: boolean, callback: Completion<number>): void
  read(rx: number | I2CByteBuffer, option: boolean | Completion<ArrayBuffer | number> = true, cb?: Completion<ArrayBuffer | number>): Promise<ArrayBuffer | number> | void {
    const callback = typeof option === 'function' ? option : cb
    if (typeof option !== 'function') checkStop(option)
    if (cb !== undefined && (typeof option === 'function' || typeof cb !== 'function')) throw new TypeError('Invalid I2C callback')
    return this.receive(this.empty, rx, typeof option === 'boolean' ? option : true, 1, callback)
  }

  write(tx: I2CByteBuffer, stop?: boolean): Promise<void>
  write(tx: I2CByteBuffer, callback: Completion<I2CByteBuffer>): void
  write(tx: I2CByteBuffer, stop: boolean, callback: Completion<I2CByteBuffer>): void
  write(tx: I2CByteBuffer, option: boolean | Completion<I2CByteBuffer> = true, cb?: Completion<I2CByteBuffer>): Promise<void> | void {
    const callback = typeof option === 'function' ? option : cb
    if (typeof option !== 'function') checkStop(option)
    if (cb !== undefined && (typeof option === 'function' || typeof cb !== 'function')) throw new TypeError('Invalid I2C callback')
    if (callback && this.closed) throw new Error('I2C closed')
    const bytes = byteView(tx)
    const length = bytes.byteLength
    const result = this.exchange(bytes, this.empty, typeof option === 'boolean' ? option : true, 0)
    if (!callback) return result
    result.then(() => callback.call(this, null, tx, length), (error: Error) => callback.call(this, error))
  }

  writeRead(tx: I2CByteBuffer, length: number, stop?: boolean): Promise<ArrayBuffer>
  writeRead(tx: I2CByteBuffer, rx: I2CByteBuffer, stop?: boolean): Promise<number>
  writeRead(tx: I2CByteBuffer, length: number, callback: Completion<ArrayBuffer>): void
  writeRead(tx: I2CByteBuffer, rx: I2CByteBuffer, callback: Completion<I2CByteBuffer>): void
  writeRead(tx: I2CByteBuffer, length: number, stop: boolean, callback: Completion<ArrayBuffer>): void
  writeRead(tx: I2CByteBuffer, rx: I2CByteBuffer, stop: boolean, callback: Completion<I2CByteBuffer>): void
  writeRead(tx: I2CByteBuffer, rx: number | I2CByteBuffer, option: boolean | Completion<I2CByteBuffer> = false, cb?: Completion<I2CByteBuffer>): Promise<ArrayBuffer | number> | void {
    const callback = typeof option === 'function' ? option : cb
    if (typeof option !== 'function') checkStop(option)
    if (cb !== undefined && (typeof option === 'function' || typeof cb !== 'function')) throw new TypeError('Invalid I2C callback')
    return this.receive(tx, rx, true, option === true ? 3 : 2, callback)
  }

  private receive(tx: I2CByteBuffer, rx: number | I2CByteBuffer, stop: boolean, operation: number,
                  cb?: Completion<I2CByteBuffer | number>): Promise<ArrayBuffer | number> | void {
    if (cb && this.closed) throw new Error('I2C closed')
    const bytes = typeof rx === 'number' ? allocateRead(rx) : byteView(rx)
    const length = bytes.byteLength
    const sent = tx.byteLength
    const result = this.exchange(byteView(tx), bytes, stop, operation)
    if (!cb) return result.then(() => typeof rx === 'number' ? bytes.buffer as ArrayBuffer : length)
    result.then(() => {
      if (operation === 1) cb.call(this, null, typeof rx === 'number' ? bytes.buffer : length, length)
      else cb.call(this, null, typeof rx === 'number' ? bytes.buffer : rx, sent)
    }, (error: Error) => cb.call(this, error))
  }

  async readRegisters(register: number, length: number): Promise<Uint8Array> {
    if (!Number.isInteger(register) || register < 0 || register > 255 ||
        !Number.isSafeInteger(length) || length < 1) throw new RangeError('Invalid register or count')
    const bytes = new Uint8Array(length)
    await this.exchange(new Uint8Array([register]), bytes, true, 2)
    return bytes
  }

  async readRegister(register: number): Promise<number> {
    const bytes = await this.readRegisters(register, 1)
    return bytes[0]! // readRegisters allocated exactly one byte or rejected.
  }

  async writeRegister(register: number, value: number): Promise<void> {
    if (!Number.isInteger(register) || register < 0 || register > 255 ||
        !Number.isInteger(value) || value < 0 || value > 255) throw new RangeError('Expected unsigned bytes')
    await this.exchange(new Uint8Array([register, value]), this.empty, true, 0)
  }

  close(callback?: CloseCallback): void {
    if (callback !== undefined && typeof callback !== 'function') throw new TypeError('Invalid I2C callback')
    if (this.closed) return
    this.closed = true
    this.onClose = callback
    if (!this.pending) this.finishClose()
  }
}

/** Synchronous ECMA-419 style initiator. Omit both pins for the board bus. */
export class I2C {
  private handle: number
  private empty = new Uint8Array(0)
  target: unknown
  get format(): string {
    if (!this.handle) throw new Error('I2C closed')
    return 'buffer'
  }
  set format(value: string) {
    if (!this.handle) throw new Error('I2C closed')
    if (value !== 'buffer') throw new RangeError('Invalid I2C format')
  }

  static readonly Async = AsyncI2C
  constructor(addressOrOptions: number | I2COptions) {
    this.handle = openDevice(addressOrOptions)
    if (typeof addressOrOptions !== 'number') this.target = addressOrOptions.target
  }

  private exchange(tx: Uint8Array, rx: Uint8Array, stop: boolean, operation: number): void {
    checkStop(stop)
    if (!this.handle) throw new Error('I2C closed')
    if (!__gea_I2C.transfer(this.handle, tx, rx, stop, operation)) throw new Error('I2C transfer failed')
  }

  read(length: number, stop?: boolean): ArrayBuffer
  read(buffer: I2CByteBuffer, stop?: boolean): number
  read(buffer: number | I2CByteBuffer, stop = true): number | ArrayBuffer {
    if (typeof buffer === 'number') {
      const bytes = allocateRead(buffer)
      this.exchange(this.empty, bytes, stop, 1)
      return bytes.buffer as ArrayBuffer
    }
    this.exchange(this.empty, byteView(buffer), stop, 1)
    return buffer.byteLength
  }

  write(buffer: I2CByteBuffer, stop = true): void {
    this.exchange(byteView(buffer), this.empty, stop, 0)
  }

  writeRead(tx: I2CByteBuffer, length: number, stop?: boolean): ArrayBuffer
  writeRead(tx: I2CByteBuffer, rx: I2CByteBuffer, stop?: boolean): I2CByteBuffer
  writeRead(tx: I2CByteBuffer, rx: number | I2CByteBuffer, stop = false): I2CByteBuffer {
    checkStop(stop)
    const bytes = typeof rx === 'number' ? allocateRead(rx) : byteView(rx)
    this.exchange(byteView(tx), bytes, true, stop ? 3 : 2)
    return typeof rx === 'number' ? bytes.buffer : rx
  }

  private checkByte(value: number): void {
    if (!Number.isInteger(value) || value < 0 || value > 255)
      throw new RangeError('Expected an unsigned register byte')
  }

  /** Read an 8-bit register using a repeated START. */
  readRegister(register: number): number {
    return this.readRegisters(register, 1)[0]! // The requested length is one.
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
