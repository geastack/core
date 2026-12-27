// Restart and factory reset of the device an app runs on.
//
// Neither returns. Where the target has neither (anything but ESP32) they
// throw, and factoryReset() also throws when something could not be erased.

declare const __gea_System: {
  restart(): boolean
  factoryReset(storage: boolean): boolean
}

export interface FactoryResetOptions {
  /** Also format the board's storage partition (its files, not an SD card). */
  storage?: boolean
}

export class System {
  /** Writes pending localStorage changes, then restarts the device. */
  static restart(): void {
    if (typeof __gea_System === 'undefined' || !__gea_System.restart()) throw new Error('Cannot restart this device')
  }

  /**
   * Erases what the device keeps about its user and restarts: everything
   * GeaStack and the app keep in NVS, the stored Wi-Fi network, Bluetooth
   * bonds and localStorage. `storage: true` also formats the storage
   * partition.
   *
   * Throws instead of restarting when an erase failed: credentials or files
   * may still be on the device. The app keeps running with Wi-Fi off,
   * localStorage empty and, until a restart, NVS closed. It can call this
   * again, or restart().
   */
  static factoryReset(options: FactoryResetOptions = {}): void {
    if (typeof __gea_System === 'undefined' || !__gea_System.factoryReset(options.storage ?? false))
      throw new Error('Cannot reset this device: credentials or files may remain')
  }
}
