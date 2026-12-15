declare const __gea_DevicePower: {
  sleep(seconds: number, pin: number, high: boolean): boolean
  reason(): number
  external(on: boolean): boolean
  radioSleep(): boolean
}

export interface DeepSleepOptions {
  seconds?: number
  wakePin?: number
  wakeHigh?: boolean
}

export class Power {
  /** Successful sleep restarts the app on wake. Close radio sessions first. */
  static deepSleep(options: DeepSleepOptions): void {
    const seconds = options.seconds ?? 0
    const pin = options.wakePin ?? -1
    if (!Number.isFinite(seconds) || seconds < 0 || seconds > 9007199254 ||
        (seconds > 0 && seconds < 0.000001) || !Number.isInteger(pin) || pin > 63 ||
        (options.wakePin !== undefined && pin < 0) || (!seconds && pin < 0))
      throw new RangeError('Invalid wake source')
    if (typeof __gea_DevicePower === 'undefined' || !__gea_DevicePower.sleep(seconds, pin, options.wakeHigh ?? false))
      throw new Error('Cannot enter deep sleep')
  }

  static wakeReason(): string {
    if (typeof __gea_DevicePower === 'undefined') return 'cold'
    const cause = __gea_DevicePower.reason()
    if (cause === 1) return 'timer'
    if (cause === 2) return 'gpio'
    return cause === 0 ? 'cold' : 'other'
  }

  static setExternalPower(on: boolean): boolean { return typeof __gea_DevicePower !== 'undefined' && __gea_DevicePower.external(on) }
  static sleepRadio(): boolean { return typeof __gea_DevicePower !== 'undefined' && __gea_DevicePower.radioSleep() }
}
