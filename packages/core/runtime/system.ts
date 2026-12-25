// Identity and lifecycle of the device an app runs on.
//
// firmwareVersion() is the app's package.json version as the build compiled
// it in, deviceId() the factory MAC address (12 lower-case hex digits, the
// same with Wi-Fi on or off). isReleaseBuild() is true in a `gea build
// --release-image` firmware and constant in the compiled program, so a branch
// on it compiles out. restart() and factoryReset() do not return; where the
// target has neither (anything but ESP32) they throw.

declare const __gea_System: {
  firmwareVersion(): string
  deviceId(): string
  isReleaseBuild(): boolean
  restart(): boolean
  factoryReset(storage: boolean): boolean
}

export interface FactoryResetOptions {
  /** Also format the board's storage partition (its files, not an SD card). */
  storage?: boolean
}

export class System {
  /** "" where the build passed no version (and off ESP32). */
  static firmwareVersion(): string {
    return typeof __gea_System === 'undefined' ? '' : __gea_System.firmwareVersion()
  }

  /** "" where the target has no factory id. */
  static deviceId(): string {
    return typeof __gea_System === 'undefined' ? '' : __gea_System.deviceId()
  }

  static isReleaseBuild(): boolean {
    return typeof __gea_System !== 'undefined' && __gea_System.isReleaseBuild()
  }

  /** Writes pending localStorage changes, then restarts the device. */
  static restart(): void {
    if (typeof __gea_System === 'undefined' || !__gea_System.restart()) throw new Error('Cannot restart this device')
  }

  /**
   * Erases what the device keeps about its user and restarts: everything
   * GeaStack and the app keep in NVS, the stored Wi-Fi network, Bluetooth
   * bonds and localStorage. `storage: true` also formats the storage
   * partition.
   */
  static factoryReset(options: FactoryResetOptions = {}): void {
    if (typeof __gea_System === 'undefined' || !__gea_System.factoryReset(options.storage ?? false))
      throw new Error('Cannot reset this device')
  }
}
