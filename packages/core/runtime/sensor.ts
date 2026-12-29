// SPDX-License-Identifier: Apache-2.0
export interface SensorOptions {
  intervalMs?: number
  onSample?: () => void
  onError?: () => void
}

export interface SensorVector { x: number; y: number; z: number }
export interface MotionReading extends SensorVector { gyroscopeX: number; gyroscopeY: number; gyroscopeZ: number }
export interface WeatherReading { temperature: number; pressure: number; humidity: number }
function interval(ms: number): number {
  if (!Number.isInteger(ms) || ms < 1 || ms > 2147483647) throw new RangeError('Invalid interval')
  return ms
}

/** Shared timer ownership and lifecycle for polling sensor drivers. */
export class PollingSensor {
  private timer: ReturnType<typeof setInterval> | undefined
  private generation = 0
  private period: number
  private ready?: () => void
  private error?: () => void
  protected closed = false
  private failed = false

  protected constructor(options: SensorOptions = {}) {
    this.period = interval(options.intervalMs ?? 1000)
    this.ready = options.onSample
    this.error = options.onError
  }

  protected check(): void {
    if (this.closed || this.failed) throw new Error('Sensor unavailable')
  }

  protected fail(): never {
    this.failed = true
    this.stop()
    this.error?.()
    throw new Error('Sensor read failed')
  }

  private stop(): void {
    if (this.timer !== undefined) clearInterval(this.timer)
    this.timer = undefined
  }

  protected watch(tick: () => void, ms: number): () => void {
    this.check()
    interval(ms)
    this.stop()
    const generation = ++this.generation
    const id = setInterval(() => {
      if (this.timer === undefined || generation !== this.generation) return
      try { tick() } catch (error) {
        // A terminal read failure has already stopped polling and notified onError.
        if (!this.failed || !this.error) throw error
      }
    }, ms)
    this.timer = id
    return () => { if (generation === this.generation) this.stop() }
  }

  configure(options: { intervalMs?: number }): void {
    this.check()
    this.period = interval(options.intervalMs ?? this.period)
    if (this.ready) this.watch(() => this.ready?.(), this.period)
  }

  close(): void {
    this.stop()
    this.closed = true
  }
}
