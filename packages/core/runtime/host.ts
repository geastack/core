// These names ALSO exist as lib.dom globals, so leaving them unimported does
// not fail to compile — it silently binds the DOM interfaces instead of ours.
// That is not cosmetic: lib.dom's GeolocationCoordinates/GeolocationPosition
// carry `toJSON(): any`, a callable member, so geatsc's record identity
// declines the shape and every method returning one seals `unresolved`, which
// fails the representation coverage guard for the whole `Geolocation` literal
// below. lib.dom's GeolocationPositionError also carries PERMISSION_DENIED /
// POSITION_UNAVAILABLE / TIMEOUT, which our host object never sets.
import type {
  LoRaRawOptions, LoRaSecureOptions, LoRaPacket, LoRaWANPacket, LoRaWANOptions,
  Ieee802154Options, Ieee802154SendStatus,
  UartOptions,
  AesGcmOptions,
  MagnetometerReading,
  CanvasRenderingContext2D,
  GeolocationCoordinates,
  GeolocationPosition,
  GeolocationPositionError,
  PositionOptions,
  TouchSample,
  CameraCaptureOptions,
  CameraClip,
  CameraDevice,
  CameraExposureMode,
  CameraExposureOptions,
  CameraFacing,
  CameraFlashMode,
  CameraFocusMode,
  CameraFocusOptions,
  CameraOpenOptions,
  CameraPhoto,
  CameraRecordOptions,
  CameraWhiteBalanceMode,
  CameraWhiteBalanceOptions,
  EmbeddedMemoryConfig,
  EmbeddedMemoryStats,
  HttpReply,
  IncomingMessage,
  HttpModule,
  HttpServer,
  AudioContext,
  WiFiController,
} from '../index'
import type { Menu } from './menu'

// These 17 used to be declared HERE as well as in `../index`, byte for byte.
// A duplicate is not free: the record-alias candidate registry is keyed by
// NAME across every file in the program and the last writer wins, so one
// declaration silently shadowed the other and the struct emitted for a literal
// stopped matching the struct emitted for its annotation. Re-exported so
// existing `from './runtime/host'` importers keep working.
export type {
  CameraCaptureOptions,
  CameraClip,
  CameraDevice,
  CameraExposureMode,
  CameraExposureOptions,
  CameraFacing,
  CameraFlashMode,
  CameraFocusMode,
  CameraFocusOptions,
  CameraOpenOptions,
  CameraPhoto,
  CameraRecordOptions,
  CameraWhiteBalanceMode,
  CameraWhiteBalanceOptions,
  EmbeddedMemoryConfig,
  EmbeddedMemoryStats,
  HttpReply,
} from '../index'

declare const apps: {
  launch(appId: string): number
}

declare const image: {
  loadBytes(bytes: Uint8Array): number
  loadBytesOpaque(bytes: Uint8Array): number
  width(id: number): number
  height(id: number): number
  frameCount(id: number): number
  isAnimated(id: number): boolean
  setPlaying(id: number, playing: number): void
  seek(id: number, frame: number): void
  dispose(id: number): void
}

declare const navigator: {
  geolocation: {
    hasFix(): boolean
    currentPosition(): GeolocationPosition
    coords(): GeolocationCoordinates
    latitude(): number
    longitude(): number
    accuracy(): number
    getCurrentPosition(
      success: (position: GeolocationPosition) => void,
      error?: (error: GeolocationPositionError) => void,
      options?: PositionOptions,
    ): void
    watchPosition(
      success: (position: GeolocationPosition) => void,
      error?: (error: GeolocationPositionError) => void,
      options?: PositionOptions,
    ): number
    clearWatch(id: number): void
  }
  wifi: WiFiController
  bluetooth: {
    keyboard: {
      tap(hidCode: number): void
      down(modifier: number, hidCode: number): void
      up(): void
    }
    mouse: {
      move(dx: number, dy: number, buttons?: number, wheel?: number): void
      click(button: number): void
    }
    midi: {
      enable(): void
      bound(): boolean
      send(bytes: number[]): void
      startScan(): void
      stopScan(): void
      scanning(): boolean
      scanCount(): number
      scanNameAt(index: number): string
      connect(index: number): void
      disconnect(): void
    }
    hidHost: {
      startScan(): void
      stopScan(): void
      scanning(): boolean
      scanCount(): number
      scanNameAt(index: number): string
      connect(index: number): void
      disconnect(): void
      bound(): boolean
      reportCount(): number
      reportIdAt(index: number): number
      reportLenAt(index: number): number
      reportByteAt(index: number, byteIndex: number): number
      clearReports(): void
    }
    connections: {
      count(): number
      kindAt(index: number): number
      nameAt(index: number): string
    }
    config: {
      setDocument(bytes: number[]): void
      pendingLength(): number
      pendingByteAt(index: number): number
      consumePending(): void
      pairing(): boolean
      pairCode(): string
      dismissPairing(): void
      pushActivity(index: number): void
    }
    central: {
      state(): string
      startScan(services: string): void
      stopScan(): void
      scanning(): boolean
      scanCount(): number
      scanIdAt(index: number): string
      scanNameAt(index: number): string
      scanRssiAt(index: number): number
      scanServicesAt(index: number): string
      scanManufacturerDataAt(index: number): Uint8Array
      clearScan(): void
      select(slot: string): void
      connect(id: string, services: string): void
      link(): string
      linkError(): string
      subscribe(service: string, characteristic: string): void
      subscribed(service: string, characteristic: string): boolean
      write(service: string, characteristic: string, bytes: Uint8Array): boolean
      read(service: string, characteristic: string): Uint8Array
      requestRead(service: string, characteristic: string): void
      disconnect(): void
    }
    peripheral: {
      channel: {
        open(service: string, notify: string, write: string, options: { security: 'open' | 'encrypted' | 'authenticated' }): boolean
        close(): void
        bound(): boolean
        send(bytes: Uint8Array): boolean
        read(): Uint8Array
      }
    }
    enabled(): boolean
    setEnabled(enabled: boolean): void
    connected(): boolean
    bound(): boolean
    batteryLevel(): number
    mac(): string
    deviceName(): string
    init(deviceName: string, appearance?: number, macAddress?: string): void
    startAdvertising(): void
    stopAdvertising(): void
  }
}

declare const __gea_Accelerometer: {
  readonly attitudeX: number
  readonly attitudeY: number
  readonly attitudeZ: number
  readonly attitudeW: number
  readonly x: number
  readonly y: number
  readonly z: number
  readonly accelerationX: number
  readonly accelerationY: number
  readonly accelerationZ: number
  readonly gyroscopeX: number
  readonly gyroscopeY: number
  readonly gyroscopeZ: number
  readonly tiltX: number
  readonly tiltY: number
  start(): void
  close(): void
  calibrateBias(): void
}

declare const __gea_Camera: {
  readonly width: number
  readonly height: number
  readonly orientation: number
  readonly facing: string
  readonly deviceCount: number
  isAvailable(): boolean
  hasPermission(): boolean
  requestPermission(): boolean
  open(facing: string, width: number, height: number): boolean
  close(): void
  isOpen(): boolean
  draw(x: number, y: number, destWidth: number, destHeight: number): void
  capture(): number
  captureMirrored(): number
  captureFrame(): string
  startRecording(path: string, fps: number): boolean
  stopRecording(): number
  isRecording(): boolean
  setFlash(mode: string): void
  setZoom(factor: number): void
  setMirror(mirror: boolean): void
  setExposure(mode: string, bias: number, iso: number, durationMs: number): void
  setWhiteBalance(mode: string, temperature: number, tint: number): void
  setFocus(mode: string, pointX: number, pointY: number): void
  setTorch(mode: string, level: number): void
  deviceIdAt(index: number): string
  deviceFacingAt(index: number): string
}

// The audio surface is NATIVE. The geatsc gea plugin maps `AudioContext`,
// `AudioDestinationNode`, `AudioParam` and `OscillatorNode` to
// `gea::host::…` handles by NAME (host-shims.ts `nativeTypes`), so the
// `Embedded`-prefixed copies that used to live here matched nothing and were
// lowered as ordinary records instead. `AudioDestinationNode` is an EMPTY
// interface, and an empty record mints no shape at all — its field reached
// emission with no frozen representation and the whole build failed closed.
// Use the published names so the native mapping applies.
export type { AudioContext as EmbeddedAudioContext } from '../index'

declare const __gea_audioContext: AudioContext
declare const __gea_Audio: {
  getVolume(): number
  setVolume(volume: number): void
}

type EmbeddedDisplayOrientation =
  'portrait-primary' | 'portrait-secondary' | 'landscape-primary' | 'landscape-secondary'

type EmbeddedDisplayOrientationSupport =
  EmbeddedDisplayOrientation | 'portrait' | 'landscape' | 'all'

interface EmbeddedSafeAreaInsets {
  readonly top: number
  readonly right: number
  readonly bottom: number
  readonly left: number
}

type EmbeddedDisplayPixelFormat = 'rgb565' | 'rgb888' | 'rgb8888' | 'argb8888'

declare const __gea_Display: {
  readonly ctx: CanvasRenderingContext2D
  readonly width: number
  readonly height: number
  readonly nativeWidth: number
  readonly nativeHeight: number
  orientation: EmbeddedDisplayOrientation
  supportedOrientations: EmbeddedDisplayOrientationSupport[]
  autoRotate: boolean
  pixelFormat: EmbeddedDisplayPixelFormat
  /** Physical panel corner radius in pixels, independent of safe-area insets. */
  readonly cornerRadius: number
  /** Nominal #rrggbb panel colors. Empty for continuous color. */
  readonly palette: string[]
  /** Typical full refresh time in milliseconds, or zero when unspecified. */
  readonly refreshTime: number
  readonly panelPixelFormat: EmbeddedDisplayPixelFormat
  readonly supportedPixelFormats: EmbeddedDisplayPixelFormat[]
  readonly safeAreaInsets: EmbeddedSafeAreaInsets
  getBrightness(): number
  setBrightness(brightness: number): void
  getOrientation(): EmbeddedDisplayOrientation
  setOrientation(orientation: EmbeddedDisplayOrientation): void
  getSupportedOrientations(): EmbeddedDisplayOrientationSupport[]
  setSupportedOrientations(
    orientations: EmbeddedDisplayOrientationSupport | EmbeddedDisplayOrientationSupport[],
  ): void
  getAutoRotate(): boolean
  setAutoRotate(enabled: boolean): void
  setVSync(on: boolean): void
  setTextRasterCache(on: boolean): void
  // Declare that text always draws over ONE solid color (0xRRGGBB). On packed
  // 4-bit grayscale targets (e-paper) each glyph is then pre-blended against
  // that backdrop once and stamped as straight byte copies -- no per-pixel
  // framebuffer read or blend. Glyphs whose color equals the backdrop (e.g.
  // inverted rows) automatically fall back to the true blend. Pass a negative
  // value to disable. No-op on full-color targets.
  //
  // Declared in `index.d.ts` and implemented by the engine
  // (`packages/host/include/host/display.h`, `packages/engine/canvas.cpp`)
  // since it was added; this surface -- the one a real build type-checks
  // against -- had been left out, so `e-reader`'s own `index.tsx` did not
  // compile against the framework it ships with.
  setTextSolidBackdrop(rrggbb: number): void
  // Mark the next present as a full-screen change ("damage-all"). The present
  // then skips the dirty-rect diff and its persistent previous-frame copy --
  // both exist only to flush less when little changed, which is pure waste
  // during a full-screen pan (the diff would conclude "everything changed"
  // and full-flush anyway). Call it once per frame while actively
  // panning/animating the whole screen; stop calling it when motion settles
  // so idle gets the cheap diff back.
  invalidate(): void
  getPixelFormat(): EmbeddedDisplayPixelFormat
  setPixelFormat(format: EmbeddedDisplayPixelFormat): void
  getPanelPixelFormat(): EmbeddedDisplayPixelFormat
  getSupportedPixelFormats(): EmbeddedDisplayPixelFormat[]
  getDevicePixelRatio(): number
  setDevicePixelRatio(devicePixelRatio: number): void
  getFrameIntervalMs(): number
  setFrameIntervalMs(intervalMs: number): void
  getFrameRate(): number
  setFrameRate(fps: number): void
  setAA(samples: number): void
  setFlushConfig(config: { rows: number; depth: number }): void
  setMemoryConfig(config: { commandBufferCommands?: number; backgroundCache?: boolean }): void
  // E-paper boards only (no-op elsewhere): refresh policy + custom waveforms.
  // LUTs are the panel's raw 159-byte waveform tables; [] restores the vendor
  // default. fastStreakWindowMs: 0 disables the fast waveform entirely.
  setEpaperRefreshConfig(config: {
    fullRefreshEveryPartials?: number
    fullRefreshHardCapPartials?: number
    fastStreakWindowMs?: number
    partialLut?: number[]
    fastLut?: number[]
    // 4-level grayscale on supported e-paper panels (SSD1681): full refresh,
    // 4 reflectance levels instead of 1-bit dither. Omit to leave unchanged.
    grayscale?: boolean
    // Whether a full-screen-covering partial (an e-reader page turn) is
    // promoted to a flashing full refresh. Omit to leave unchanged.
    fullOnCover?: boolean
    // Per-pixel drive (SSD1681): only changed pixels are driven, in ~20 ms
    // scans; analog supply off when idle. Omit to leave unchanged.
    pixelDrive?: boolean
    // Pixel drive's cleaning flash: after pixelDriveCleanScans scans once the
    // screen is idle, and after pixelDriveHardCapScans even mid-animation.
    // 0 turns either trigger off. Omit to leave unchanged. Whole scans: a
    // fraction rounds up, a negative or non-finite value is ignored.
    pixelDriveCleanScans?: number
    pixelDriveHardCapScans?: number
  }): void
  // Force a full (flashing, anti-ghost) refresh of the current frame now.
  epaperFullRefresh(): void
  // Panel power: sleep() turns the panel off and stops presenting, wake()
  // brings it back. awake() is false between the two.
  sleep(): void
  wake(): void
  awake(): boolean
}
declare const __gea_Memory: {
  internalFree(): number
  internalLargestFreeBlock(): number
  internalMinimumFree(): number
  psramFree(): number
  currentTaskStackHighWaterMark(): number
  geaMainStackBytes(): number
  geaInitStackBytes(): number
  appFrameStackWords(): number
  appFrameStackBytes(): number
  displayFlushConfiguredRows(): number
  displayFlushConfiguredDepth(): number
  displayFlushBufferMaxBytes(): number
  displayFlushRows(): number
  displayFlushDepth(): number
  displayFlushBufferBytes(): number
  allocationSramCount(): number
  allocationPsramCount(): number
  allocationSramBytes(): number
  allocationPsramBytes(): number
  allocationSramPeakBytes(): number
  allocationPsramPeakBytes(): number
  beginInternal(bytes: number): void
  endInternal(): void
}
declare const __gea_Input: {
  // Reads-and-clears the one-shot back-button-pressed flag. Set by the
  // platform launcher-button task (BOOT short press on ESP32). Apps that own
  // UI overlays (Settings panel) poll this in their rAF loop and dismiss the
  // overlay if visible.
  consumeBackButton(): boolean
}
declare const __gea_Buttons: {
  // The board's named physical buttons (presses arrive as key events whose
  // `code` is the name). Index-based so a list reads without a boxed array.
  count(): number
  code(index: number): string
  key(index: number): string
  pin(index: number): number
  pressed(code: string): boolean
}
declare const __gea_Magnetometer: {
  open(): boolean
  close(): void
  count(): number
  read(index: number, values: Float64Array): boolean
}
declare const __gea_Uart: {
  open(port: number, tx: number, rx: number, baud: number, rxBytes: number, txBytes: number): boolean
  isOpen(port: number): boolean
  close(port: number): void
  read(port: number, buffer: Uint8Array): number
  write(port: number, buffer: Uint8Array): number
  available(port: number): number
  writable(port: number): number
}
declare const __gea_LoRaWAN: {
  join(joinEui: Uint8Array, devEui: Uint8Array, appKey: Uint8Array, nwkKey: Uint8Array, region: string, subBand: number): boolean
  joined(): boolean
  send(port: number, bytes: Uint8Array, confirmed: boolean): boolean
  receive(bytes: Uint8Array): number
  downlinkPort(): number
  close(): boolean
  complete(callback: (status: number) => void): void
  listen(callback: () => void): number
  unsubscribe(id: number): void
}
declare const __gea_LoRa: {
  available(): boolean
  open(frequencyHz: number, sf: number, bandwidth: number, rate: number, power: number, preamble: number, sync: number, crc: boolean): boolean
  openSecure(frequencyHz: number, address: string, key: Uint8Array, sf: number, bandwidth: number, rate: number, power: number, preamble: number, sync: number, crc: boolean): boolean
  sendTo(address: string, bytes: Uint8Array): boolean
  sender(): string
  send(bytes: Uint8Array): boolean
  receive(bytes: Uint8Array): number
  rssi(): number
  snr(): number
  close(): boolean
  complete(callback: (status: number) => void): void
  listen(callback: () => void): number
  unsubscribe(id: number): void
}
declare const __gea_EspNow: {
  open(channel: number, rate: number): boolean
  setMaxTxPower(quarterDbm: number): boolean
  getMaxTxPower(): number
  isOpen(): boolean
  canSend(): boolean
  close(): void
  addPeer(address: Uint8Array, key: Uint8Array): boolean
  send(address: Uint8Array, bytes: Uint8Array): number
  receive(source: Uint8Array, bytes: Uint8Array): number
}
declare const __gea_Ieee802154: {
  available(): boolean
  open(channel: number, panId: number, address: number, transmitPower: number, promiscuous: boolean): boolean
  isOpen(): boolean
  close(): void
  setChannel(channel: number): boolean
  extendedAddress(address: Uint8Array): boolean
  send(frame: Uint8Array): number
  sent(): number
  receive(buffer: Uint8Array): number
  rssi(): number
  lqi(): number
  dropped(): number
  measure(milliseconds: number): boolean
  energy(): number
}
declare const __gea_UsbDrive: {
  available(): boolean
  start(): boolean
  stop(): void
  isRunning(): boolean
  connected(): boolean
}
declare const __gea_BluetoothSpeaker: {
  available(): boolean
  start(name: string): boolean
  stop(): void
  isRunning(): boolean
  connected(): boolean
  playing(): boolean
  device(): string
  title(): string
  artist(): string
  album(): string
  play(): boolean
  pause(): boolean
  next(): boolean
  previous(): boolean
  volume(): number
  setVolume(percent: number): void
  seq(): number
}
declare const __gea_Led: {
  // A WS2812/NeoPixel strand on one pin — what "the onboard LED" is on most
  // modern ESP32 modules. set() is the one-call default (attach if needed,
  // write, transmit); off() is set() with black. show() returns once the strand
  // has latched the buffer, so a true means the LED is showing what was asked
  // for rather than that the write was queued.
  set(pin: number, r: number, g: number, b: number): boolean
  off(pin: number): boolean
  attach(pin: number, count: number): boolean
  setPixel(index: number, r: number, g: number, b: number): boolean
  show(): boolean
  detach(): void
}
declare const __gea_Clock: {
  setEpochMs(timestamp: number): boolean
  // Milliseconds since the Unix epoch from the platform real-time clock
  // (gettimeofday). Reflects a host-set time (GEADEV SETTIME); unlike
  // Date.now() — monotonic on this ESP32 build — it tracks real wall-clock
  // time once synced. Returns a small value before the clock is ever set.
  epochMs(): number
}
declare const __gea_Profiler: {
  // Monotonic microseconds from the platform high-resolution timer.
  nowUs(): number
  // Hardware cycle count on ESP32; nanoseconds on desktop hosts.
  nowCycles(): number
}
declare const __gea_Cryptography: {
  sha256(data: Uint8Array): Uint8Array
  hmacSha256(key: Uint8Array, data: Uint8Array): Uint8Array
  hkdfSha256(keyMaterial: Uint8Array, salt: Uint8Array, info: Uint8Array, length: number): Uint8Array
  aesCtr(key: Uint8Array, counter: Uint8Array, data: Uint8Array): Uint8Array
  aesGcmSeal(key: Uint8Array, nonce: Uint8Array, plaintext: Uint8Array, aad: Uint8Array): Uint8Array
  aesGcmOpen(key: Uint8Array, nonce: Uint8Array, sealed: Uint8Array, aad: Uint8Array): Uint8Array | null
  randomBytes(length: number): Uint8Array
  p256GenerateKey(): Uint8Array
  p256SharedSecret(privateKey: Uint8Array, peerPublicKey: Uint8Array): Uint8Array
  p256Supported(): boolean
}
declare const __gea_Opus: {
  supported(): boolean
  createDecoder(sampleRate: number, channels: number): number
  decode(decoder: number, packets: Uint8Array): Uint8Array
  destroyDecoder(decoder: number): void
}
declare const __gea_Files: {
  dataDirectory(): string
  makeDirectory(path: string): boolean
  exists(path: string): boolean
  size(path: string): number
  read(path: string, offset: number, length: number): Uint8Array
  append(path: string, bytes: Uint8Array): boolean
  writeAt(path: string, offset: number, bytes: Uint8Array): boolean
  truncate(path: string, size: number): boolean
  remove(path: string): boolean
  rename(from: string, to: string): boolean
}
declare const __gea_MenuBar: {
  supported(): boolean
  install(symbol: string): boolean
  setSymbol(symbol: string): void
  shown(): boolean
  show(): void
  hide(): void
  setMenu(menu: number): void
  setAppMenu(title: string, menu: number): void
  showHelp(anchor: string): void
}
declare const __gea_Haptics: {
  vibrate(durationMs: number, strength: number): boolean
}
declare const __gea_BackgroundSession: {
  start(type: string): boolean
  stop(): void
  state(): string
  active(): boolean
}
declare const __gea_Battery: {
  charging(): boolean
  // Battery charge percentage (0-100) from the platform PMU.
  level(): number
}
declare const __gea_Simd: {
  lanes(length: i32): Int16Array
  sumWindowsU8(
    dst: Uint8Array,
    dstStart: number,
    dstStride: number,
    src: Uint8Array,
    offsets: Int32Array,
    windows: number,
    srcStride: number,
    width: number,
    rows: number,
    multiplier: number,
    shift: number,
  ): void
  interleave(
    out: Uint8Array | Int16Array | Uint16Array,
    outStart: i32,
    outRow: i32,
    lanes: Int16Array,
    start: i32,
    row: i32,
    step: i32,
    skip: i32,
    planes: i32,
    groups: i32,
    rows: i32,
  ): void
  enlarge565(out: Uint16Array, outStart: i32, from: Uint16Array, above: i32, below: i32, count: i32): void
  enlarge(out: Uint16Array, outStart: i32, from: Uint16Array, above: i32, below: i32, count: i32): void
  blend565(
    out: Uint16Array,
    outStart: i32,
    over: Uint16Array,
    overStart: i32,
    opacity: Uint16Array,
    opacityStart: i32,
    count: i32,
  ): void
}
declare const __gea_Notify: {
  // Transient host->app notification channel. text() is the latest message;
  // seq() increments on each post so an app can detect a new one.
  text(): string
  seq(): number
}
declare const __gea_PhoneLink: {
  start(name: string): void
  stop(): void
  state(): string
  platform(): string
  peerName(): string
  passkey(): string
  forget(): void
  phoneTime(): number
  seq(): number
  next(): boolean
  kind(): string
  uid(): number
  appId(): string
  appName(): string
  title(): string
  subtitle(): string
  message(): string
  time(): number
  category(): number
  flags(): number
  positiveLabel(): string
  negativeLabel(): string
  performAction(uid: number, positive: boolean): void
}
declare const __gea_LocalNotifications: {
  permission(): string
  requestPermission(): void
  post(title: string, body: string, delaySeconds: number): number
  cancelAll(): void
}
declare const __gea_NotificationRelay: {
  supported(): boolean
  listenerEnabled(): boolean
  openListenerSettings(): void
  pair(): void
  paired(): boolean
  deviceName(): string
  forget(): void
  link(): string
  enabled(): boolean
  setEnabled(enabled: boolean): void
  mutedApps(): string
  setMutedApps(packagesCsv: string): void
  forwardedCount(): number
  lastForwarded(): string
  appCount(): number
  appIdAt(index: number): string
  appNameAt(index: number): string
  sendTest(): void
}
declare const __gea_DeviceControl: {
  // Run a host shell command, return combined stdout+stderr (macOS companion).
  exec(command: string): string
}

// The embedded host exposes touch.read() as a native namespace. Keep
// its ambient name separate from the public export, as for apps.launch.
// On non-device runtimes with no touch host, retain the idle sample.
declare const touch: { read(): TouchSample }

export const defaults = {}

const panelTouch = {
  read(): TouchSample {
    if (typeof touch !== 'undefined') return touch.read()
    return { touching: false, x: 0, y: 0 }
  },
}
export { panelTouch as touch }
export const Apps = {
  launch(appId: string): number {
    return apps.launch(appId)
  },
}

// Case-variant aliases for host accessors. Keep these lazy: direct top-level
// `navigator.*` aliases survive bundling as bare reads even in Display-only
// apps, which bloats embedded canvas demos.
export const BLE: typeof navigator.bluetooth = {
  keyboard: {
    tap(hidCode: number): void {
      navigator.bluetooth.keyboard.tap(hidCode)
    },
    down(modifier: number, hidCode: number): void {
      navigator.bluetooth.keyboard.down(modifier, hidCode)
    },
    up(): void {
      navigator.bluetooth.keyboard.up()
    },
  },
  mouse: {
    move(dx: number, dy: number, buttons?: number, wheel?: number): void {
      navigator.bluetooth.mouse.move(dx, dy, buttons, wheel)
    },
    click(button: number): void {
      navigator.bluetooth.mouse.click(button)
    },
  },
  // BLE-MIDI (MIDI over GATT). `enable()` registers the MIDI service +
  // advertises its UUID; `send()` transmits ONE already-framed BLE-MIDI
  // packet (header + timestamp + MIDI bytes) as a notification.
  midi: {
    enable(): void {
      navigator.bluetooth.midi.enable()
    },
    bound(): boolean {
      return navigator.bluetooth.midi.bound()
    },
    send(bytes: number[]): void {
      navigator.bluetooth.midi.send(bytes)
    },
    // Central role (scan for WIDI adapters / BLE-MIDI pedals and connect as
    // a GATT client). Scan results follow the WiFi scan polling idiom.
    startScan(): void {
      navigator.bluetooth.midi.startScan()
    },
    stopScan(): void {
      navigator.bluetooth.midi.stopScan()
    },
    scanning(): boolean {
      return navigator.bluetooth.midi.scanning()
    },
    scanCount(): number {
      return navigator.bluetooth.midi.scanCount()
    },
    scanNameAt(index: number): string {
      return navigator.bluetooth.midi.scanNameAt(index)
    },
    connect(index: number): void {
      navigator.bluetooth.midi.connect(index)
    },
    disconnect(): void {
      navigator.bluetooth.midi.disconnect()
    },
  },
  // HID host role: this device is the central; a remote HID peripheral (a
  // keyboard/macro pad like the XPPen ACK05) is the input source. Raw input
  // reports queue driver-side; the app polls and decodes them itself.
  hidHost: {
    startScan(): void {
      navigator.bluetooth.hidHost.startScan()
    },
    stopScan(): void {
      navigator.bluetooth.hidHost.stopScan()
    },
    scanning(): boolean {
      return navigator.bluetooth.hidHost.scanning()
    },
    scanCount(): number {
      return navigator.bluetooth.hidHost.scanCount()
    },
    scanNameAt(index: number): string {
      return navigator.bluetooth.hidHost.scanNameAt(index)
    },
    connect(index: number): void {
      navigator.bluetooth.hidHost.connect(index)
    },
    disconnect(): void {
      navigator.bluetooth.hidHost.disconnect()
    },
    bound(): boolean {
      return navigator.bluetooth.hidHost.bound()
    },
    reportCount(): number {
      return navigator.bluetooth.hidHost.reportCount()
    },
    reportIdAt(index: number): number {
      return navigator.bluetooth.hidHost.reportIdAt(index)
    },
    reportLenAt(index: number): number {
      return navigator.bluetooth.hidHost.reportLenAt(index)
    },
    reportByteAt(index: number, byteIndex: number): number {
      return navigator.bluetooth.hidHost.reportByteAt(index, byteIndex)
    },
    clearReports(): void {
      navigator.bluetooth.hidHost.clearReports()
    },
  },
  // Live connection registry across every concurrent BLE role. kind: 0 =
  // HID central peer (desktop), 1 = MIDI central peer (DAW), 2 = HID
  // peripheral we host (macro pad), 3 = BLE-MIDI peripheral we drive
  // (pedal/WIDI adapter).
  connections: {
    count(): number {
      return navigator.bluetooth.connections.count()
    },
    kindAt(index: number): number {
      return navigator.bluetooth.connections.kindAt(index)
    },
    nameAt(index: number): string {
      return navigator.bluetooth.connections.nameAt(index)
    },
  },
  // Config service (custom GATT). A Web Bluetooth portal live-programs the
  // device: it reads the app's current config blob and, once paired with the
  // 4-digit code shown on-device, writes a new one. `setDocument` publishes
  // the blob the portal reads back; the app polls `pendingLength` each frame
  // and drains a committed inbound blob via `pendingByteAt`/`consumePending`.
  // The pairing trio drives the on-device pairing overlay.
  config: {
    setDocument(bytes: number[]): void {
      navigator.bluetooth.config.setDocument(bytes)
    },
    pendingLength(): number {
      return navigator.bluetooth.config.pendingLength()
    },
    pendingByteAt(index: number): number {
      return navigator.bluetooth.config.pendingByteAt(index)
    },
    consumePending(): void {
      navigator.bluetooth.config.consumePending()
    },
    pairing(): boolean {
      return navigator.bluetooth.config.pairing()
    },
    pairCode(): string {
      return navigator.bluetooth.config.pairCode()
    },
    dismissPairing(): void {
      navigator.bluetooth.config.dismissPairing()
    },
    // Device -> portal activity push: when a control fires on the device, tell
    // any subscribed portal which control (by index) lit up, so the portal can
    // highlight it live. No-op on the device when no portal is subscribed.
    pushActivity(index: number): void {
      navigator.bluetooth.config.pushActivity(index)
    },
  },
  // Generic GATT central: this device connects to any BLE peripheral and
  // talks to its services directly (CoreBluetooth on macOS/iOS). Scan results,
  // the link state and queued notifications are polled each frame.
  central: {
    state(): string {
      return navigator.bluetooth.central.state()
    },
    startScan(services: string): void {
      navigator.bluetooth.central.startScan(services)
    },
    stopScan(): void {
      navigator.bluetooth.central.stopScan()
    },
    scanning(): boolean {
      return navigator.bluetooth.central.scanning()
    },
    scanCount(): number {
      return navigator.bluetooth.central.scanCount()
    },
    scanIdAt(index: number): string {
      return navigator.bluetooth.central.scanIdAt(index)
    },
    scanNameAt(index: number): string {
      return navigator.bluetooth.central.scanNameAt(index)
    },
    scanRssiAt(index: number): number {
      return navigator.bluetooth.central.scanRssiAt(index)
    },
    scanServicesAt(index: number): string {
      return navigator.bluetooth.central.scanServicesAt(index)
    },
    scanManufacturerDataAt(index: number): Uint8Array {
      return navigator.bluetooth.central.scanManufacturerDataAt(index)
    },
    clearScan(): void {
      navigator.bluetooth.central.clearScan()
    },
    connect(id: string, services: string): void {
      navigator.bluetooth.central.connect(id, services)
    },
    select(slot: string): void {
      navigator.bluetooth.central.select(slot)
    },
    link(): string {
      return navigator.bluetooth.central.link()
    },
    linkError(): string {
      return navigator.bluetooth.central.linkError()
    },
    subscribe(service: string, characteristic: string): void {
      navigator.bluetooth.central.subscribe(service, characteristic)
    },
    subscribed(service: string, characteristic: string): boolean {
      return navigator.bluetooth.central.subscribed(service, characteristic)
    },
    write(service: string, characteristic: string, bytes: Uint8Array): boolean {
      return navigator.bluetooth.central.write(service, characteristic, bytes)
    },
    read(service: string, characteristic: string): Uint8Array {
      return navigator.bluetooth.central.read(service, characteristic)
    },
    requestRead(service: string, characteristic: string): void {
      navigator.bluetooth.central.requestRead(service, characteristic)
    },
    disconnect(): void {
      navigator.bluetooth.central.disconnect()
    },
  },
  // Local GATT server role (a Gea extension: Web Bluetooth is central-only).
  // The data channel is one service of the app's own, with a notify
  // characteristic out and a write characteristic in.
  peripheral: {
    channel: {
      open(service: string, notify: string, write: string, options: { security: 'open' | 'encrypted' | 'authenticated' }): boolean {
        return navigator.bluetooth.peripheral.channel.open(service, notify, write, options)
      },
      close(): void {
        navigator.bluetooth.peripheral.channel.close()
      },
      bound(): boolean {
        return navigator.bluetooth.peripheral.channel.bound()
      },
      send(bytes: Uint8Array): boolean {
        return navigator.bluetooth.peripheral.channel.send(bytes)
      },
      read(): Uint8Array {
        return navigator.bluetooth.peripheral.channel.read()
      },
    },
  },
  enabled(): boolean {
    return navigator.bluetooth.enabled()
  },
  setEnabled(enabled: boolean): void {
    navigator.bluetooth.setEnabled(enabled)
  },
  connected(): boolean {
    return navigator.bluetooth.connected()
  },
  bound(): boolean {
    return navigator.bluetooth.bound()
  },
  batteryLevel(): number {
    return navigator.bluetooth.batteryLevel()
  },
  mac(): string {
    return navigator.bluetooth.mac()
  },
  deviceName(): string {
    return navigator.bluetooth.deviceName()
  },
  init(deviceName: string, appearance?: number, macAddress?: string): void {
    navigator.bluetooth.init(deviceName, appearance, macAddress)
  },
  startAdvertising(): void {
    navigator.bluetooth.startAdvertising()
  },
  stopAdvertising(): void {
    navigator.bluetooth.stopAdvertising()
  },
}
export const bluetooth = BLE
export const WiFi: typeof navigator.wifi = {
  accessPointMac(): string {
    return navigator.wifi.accessPointMac()
  },

  startCaptivePortal(): boolean {
    return navigator.wifi.startCaptivePortal()
  },

  stopCaptivePortal(): void {
    navigator.wifi.stopCaptivePortal()
  },

  startAccessPoint(ssid: string, password = ''): boolean {
    return navigator.wifi.startAccessPoint(ssid, password)
  },

  stopAccessPoint(): void {
    navigator.wifi.stopAccessPoint()
  },
  enabled(): boolean {
    return navigator.wifi.enabled()
  },
  setEnabled(enabled: boolean): void {
    navigator.wifi.setEnabled(enabled)
  },
  connected(): boolean {
    return navigator.wifi.connected()
  },
  rssi(): number {
    return navigator.wifi.rssi()
  },
  ssid(): string {
    return navigator.wifi.ssid()
  },
  ip(): string {
    return navigator.wifi.ip()
  },
  mac(): string {
    return navigator.wifi.mac()
  },
  configure(ssid: string, password: string): void {
    navigator.wifi.configure(ssid, password)
  },
  waitForConnection(timeoutMs: number): boolean {
    return navigator.wifi.waitForConnection(timeoutMs)
  },
  startScan(): void {
    navigator.wifi.startScan()
  },
  scanning(): boolean {
    return navigator.wifi.scanning()
  },
  scanCount(): number {
    return navigator.wifi.scanCount()
  },
  scanSsidAt(index: number): string {
    return navigator.wifi.scanSsidAt(index)
  },
  scanRssiAt(index: number): number {
    return navigator.wifi.scanRssiAt(index)
  },
  scanSecuredAt(index: number): boolean {
    return navigator.wifi.scanSecuredAt(index)
  },
}
export const wifi = WiFi

// Device-hosted HTTP server. On hardware, geatsc lowers `http.createServer(...)`
// to the native esp_http_server facade (packages/core/host/http.cpp); this JS
// fallback reports unsupported use because browsers cannot open a listening socket.
export type HttpIncomingMessage = IncomingMessage
export interface HttpServerInstance {
  listen(port: number): boolean
  close(): void
  id(): number
}
declare const __gea_http: HttpModule

export const http = {
  createServer(handler: (req: HttpIncomingMessage) => HttpReply): HttpServer {
    if (typeof __gea_http !== 'undefined') {
      return __gea_http.createServer(handler)
    }
    throw new Error('HTTP servers are unavailable in this browser runtime')
  },
  close(handle: number): void {
    if (typeof __gea_http !== 'undefined') __gea_http.close(handle)
  },
}

export const Geolocation: typeof navigator.geolocation = {
  hasFix(): boolean {
    return navigator.geolocation.hasFix()
  },
  currentPosition(): GeolocationPosition {
    return navigator.geolocation.currentPosition()
  },
  coords(): GeolocationCoordinates {
    return navigator.geolocation.coords()
  },
  latitude(): number {
    return navigator.geolocation.latitude()
  },
  longitude(): number {
    return navigator.geolocation.longitude()
  },
  accuracy(): number {
    return navigator.geolocation.accuracy()
  },
  getCurrentPosition(
    success: (position: GeolocationPosition) => void,
    error?: (error: GeolocationPositionError) => void,
    options?: PositionOptions,
  ): void {
    navigator.geolocation.getCurrentPosition(success, error, options)
  },
  watchPosition(
    success: (position: GeolocationPosition) => void,
    error?: (error: GeolocationPositionError) => void,
    options?: PositionOptions,
  ): number {
    return navigator.geolocation.watchPosition(success, error, options)
  },
  clearWatch(id: number): void {
    navigator.geolocation.clearWatch(id)
  },
}
export const geolocation = Geolocation
// `__gea_Accelerometer` is only injected by the vite plugin when an app actually
// uses the accelerometer (the imu-capability gate keys on `Accelerometer.` calls).
// Referencing it unconditionally here threw `ReferenceError: __gea_Accelerometer
// is not defined` at module load for every app that doesn't use it — blanking the
// whole page in the browser runtime. `typeof` on the bare identifier is safe
// whether or not the global was injected, and apps that do use it still get the
// real binding.
export const Accelerometer =
  typeof __gea_Accelerometer !== 'undefined'
    ? __gea_Accelerometer
    : (undefined as unknown as typeof __gea_Accelerometer)

// Remembers the most recent recording sink so stopRecording can report it on
// the resolved CameraClip (the host only returns a duration).
let cameraRecordingPath = ''

// Live preview + still-capture + recording + controls API. Same shape on every
// target that ships a Camera backend (esp32-p4, geaos; iOS follows). The
// `<camera>` JSX element provides the matching CSS-sized preview surface; the
// optional <CameraView /> wrapper lives in @geastack/elements.
export const Camera = {
  isAvailable(): boolean {
    return __gea_Camera.isAvailable()
  },
  hasPermission(): boolean {
    return __gea_Camera.hasPermission()
  },
  requestPermission(): Promise<boolean> {
    return Promise.resolve(__gea_Camera.requestPermission())
  },
  open(options?: CameraOpenOptions | CameraFacing): boolean {
    if (typeof options === 'string') return __gea_Camera.open(options, 0, 0)
    if (!options) return __gea_Camera.open('back', 0, 0)
    const facing = options.facing ?? 'back'
    const width = options.width ?? 0
    const height = options.height ?? 0
    return __gea_Camera.open(facing, width, height)
  },
  close(): void {
    __gea_Camera.close()
  },
  isOpen(): boolean {
    return __gea_Camera.isOpen()
  },
  get facing(): CameraFacing {
    return __gea_Camera.facing as CameraFacing
  },
  get width(): number {
    return __gea_Camera.width
  },
  get height(): number {
    return __gea_Camera.height
  },
  get orientation(): number {
    return __gea_Camera.orientation
  },
  draw(x: number, y: number, destWidth?: number, destHeight?: number): void {
    __gea_Camera.draw(x, y, destWidth ?? 0, destHeight ?? 0)
  },
  capture(options?: CameraCaptureOptions): Promise<CameraPhoto> {
    const id = options?.mirror ? __gea_Camera.captureMirrored() : __gea_Camera.capture()
    const photo: CameraPhoto = {
      imageId: id,
      width: __gea_Camera.width,
      height: __gea_Camera.height,
      orientation: __gea_Camera.orientation,
      dispose(): void {
        image.dispose(id)
      },
    }
    return Promise.resolve(photo)
  },
  capturePhoto(options?: CameraCaptureOptions): Promise<CameraPhoto> {
    return this.capture(options)
  },
  captureFrame(): string {
    return __gea_Camera.captureFrame()
  },
  startRecording(options: CameraRecordOptions): Promise<void> {
    cameraRecordingPath = options.path
    __gea_Camera.startRecording(options.path, options.fps ?? 0)
    return Promise.resolve()
  },
  stopRecording(): Promise<CameraClip> {
    // durationMs is -1 when no recording was active; callers can check it.
    const durationMs = __gea_Camera.stopRecording()
    const clip: CameraClip = { durationMs, path: cameraRecordingPath }
    return Promise.resolve(clip)
  },
  isRecording(): boolean {
    return __gea_Camera.isRecording()
  },
  setFlash(mode: CameraFlashMode): void {
    __gea_Camera.setFlash(mode)
  },
  setZoom(factor: number): void {
    __gea_Camera.setZoom(factor)
  },
  setMirror(mirror: boolean): void {
    __gea_Camera.setMirror(mirror)
  },
  setExposure(options: CameraExposureOptions): void {
    __gea_Camera.setExposure(
      options.mode ?? 'continuous',
      options.bias ?? 0,
      options.iso ?? 0,
      options.durationMs ?? 0,
    )
  },
  setWhiteBalance(options: CameraWhiteBalanceOptions): void {
    __gea_Camera.setWhiteBalance(
      options.mode ?? 'auto',
      options.temperature ?? 0,
      options.tint ?? 0,
    )
  },
  setFocus(options: CameraFocusOptions): void {
    __gea_Camera.setFocus(
      options.mode ?? 'continuous',
      options.point?.x ?? 0,
      options.point?.y ?? 0,
    )
  },
  setTorch(mode: 'off' | 'on' | 'auto', level?: number): void {
    __gea_Camera.setTorch(mode, level ?? 0)
  },
  switchCamera(target: CameraFacing | string): boolean {
    if (this.isOpen()) __gea_Camera.close()
    return __gea_Camera.open(target, 0, 0)
  },
  getDevices(): CameraDevice[] {
    const count = __gea_Camera.deviceCount
    const out: CameraDevice[] = []
    for (let i = 0; i < count; i++) {
      out.push({
        id: __gea_Camera.deviceIdAt(i),
        facing: __gea_Camera.deviceFacingAt(i) as CameraFacing,
      })
    }
    return out
  },
}

// Same guard as Accelerometer above: these embedded host globals are not injected
// in the browser runtime (which renders via real web APIs), so a bare top-level
// reference ReferenceErrors at module load and blanks the page. `typeof` keeps the
// real binding on embedded targets where the plugin injects them.
export const audioContext: AudioContext =
  typeof __gea_audioContext !== 'undefined'
    ? __gea_audioContext
    : (undefined as unknown as AudioContext)
// Method wrapper, NOT the `typeof … ? … : undefined as …` guard the
// property-bearing host objects above use. Two reasons. (1) The guard exists
// only to stop a bare top-level reference from ReferenceError-ing at module
// load in the browser runtime; a reference inside a method body is evaluated
// on call, so it needs no guard — which is why `Memory`/`Input`/`Clock` below
// are already written this way. (2) `typeof __gea_Audio` is an object whose
// every member is callable, and the conditional over it has no plannable
// representation ("coverage gap for ConditionalExpression"). The plugin cannot
// paper over that with a `hostNamespaces` entry either: the name `Audio` is
// already claimed by `embeddedHostClasses` for the DOM `new Audio()`
// constructor (gea::host::HTMLAudioElement).
export const Audio = {
  getVolume(): number {
    return __gea_Audio.getVolume()
  },
  setVolume(volume: number): void {
    __gea_Audio.setVolume(volume)
  },
}
export const Display =
  typeof __gea_Display !== 'undefined'
    ? __gea_Display
    : (undefined as unknown as typeof __gea_Display)
export const Memory = {
  internalFree(): number {
    return __gea_Memory.internalFree()
  },
  internalLargestFreeBlock(): number {
    return __gea_Memory.internalLargestFreeBlock()
  },
  internalMinimumFree(): number {
    return __gea_Memory.internalMinimumFree()
  },
  psramFree(): number {
    return __gea_Memory.psramFree()
  },
  currentTaskStackHighWaterMark(): number {
    return __gea_Memory.currentTaskStackHighWaterMark()
  },
  geaMainStackBytes(): number {
    return __gea_Memory.geaMainStackBytes()
  },
  geaInitStackBytes(): number {
    return __gea_Memory.geaInitStackBytes()
  },
  appFrameStackWords(): number {
    return __gea_Memory.appFrameStackWords()
  },
  appFrameStackBytes(): number {
    return __gea_Memory.appFrameStackBytes()
  },
  displayFlushConfiguredRows(): number {
    return __gea_Memory.displayFlushConfiguredRows()
  },
  displayFlushConfiguredDepth(): number {
    return __gea_Memory.displayFlushConfiguredDepth()
  },
  displayFlushBufferMaxBytes(): number {
    return __gea_Memory.displayFlushBufferMaxBytes()
  },
  displayFlushRows(): number {
    return __gea_Memory.displayFlushRows()
  },
  displayFlushDepth(): number {
    return __gea_Memory.displayFlushDepth()
  },
  displayFlushBufferBytes(): number {
    return __gea_Memory.displayFlushBufferBytes()
  },
  allocationSramCount(): number {
    return __gea_Memory.allocationSramCount()
  },
  allocationPsramCount(): number {
    return __gea_Memory.allocationPsramCount()
  },
  allocationSramBytes(): number {
    return __gea_Memory.allocationSramBytes()
  },
  allocationPsramBytes(): number {
    return __gea_Memory.allocationPsramBytes()
  },
  allocationSramPeakBytes(): number {
    return __gea_Memory.allocationSramPeakBytes()
  },
  allocationPsramPeakBytes(): number {
    return __gea_Memory.allocationPsramPeakBytes()
  },
  beginInternal(bytes: number): void {
    __gea_Memory.beginInternal(bytes)
  },
  endInternal(): void {
    __gea_Memory.endInternal()
  },
  stats(): EmbeddedMemoryStats {
    return {
      internalFree: __gea_Memory.internalFree(),
      internalLargestFreeBlock: __gea_Memory.internalLargestFreeBlock(),
      internalMinimumFree: __gea_Memory.internalMinimumFree(),
      psramFree: __gea_Memory.psramFree(),
      currentTaskStackHighWaterMark: __gea_Memory.currentTaskStackHighWaterMark(),
      allocationSramCount: __gea_Memory.allocationSramCount(),
      allocationPsramCount: __gea_Memory.allocationPsramCount(),
      allocationSramBytes: __gea_Memory.allocationSramBytes(),
      allocationPsramBytes: __gea_Memory.allocationPsramBytes(),
      allocationSramPeakBytes: __gea_Memory.allocationSramPeakBytes(),
      allocationPsramPeakBytes: __gea_Memory.allocationPsramPeakBytes(),
    }
  },
  config(): EmbeddedMemoryConfig {
    return {
      geaMainStackBytes: __gea_Memory.geaMainStackBytes(),
      geaInitStackBytes: __gea_Memory.geaInitStackBytes(),
      appFrameStackWords: __gea_Memory.appFrameStackWords(),
      appFrameStackBytes: __gea_Memory.appFrameStackBytes(),
      displayFlushConfiguredRows: __gea_Memory.displayFlushConfiguredRows(),
      displayFlushConfiguredDepth: __gea_Memory.displayFlushConfiguredDepth(),
      displayFlushBufferMaxBytes: __gea_Memory.displayFlushBufferMaxBytes(),
      displayFlushRows: __gea_Memory.displayFlushRows(),
      displayFlushDepth: __gea_Memory.displayFlushDepth(),
      displayFlushBufferBytes: __gea_Memory.displayFlushBufferBytes(),
    }
  },
}
export const Input = {
  consumeBackButton(): boolean {
    return __gea_Input.consumeBackButton()
  },
}
export const Buttons = {
  count(): number {
    return __gea_Buttons.count()
  },
  code(index: number): string {
    return __gea_Buttons.code(index)
  },
  key(index: number): string {
    return __gea_Buttons.key(index)
  },
  pin(index: number): number {
    return __gea_Buttons.pin(index)
  },
  pressed(code: string): boolean {
    return __gea_Buttons.pressed(code)
  },
}
export const Uart = {
  open(port: number, options: UartOptions): boolean {
    if (typeof __gea_Uart === 'undefined') return false
    return __gea_Uart.open(port, options.tx, options.rx, options.baudRate,
      options.rxBufferSize ?? 4096, options.txBufferSize ?? 4096)
  },
  isOpen(port: number): boolean {
    return typeof __gea_Uart !== 'undefined' && __gea_Uart.isOpen(port)
  },
  close(port: number): void {
    if (typeof __gea_Uart !== 'undefined') __gea_Uart.close(port)
  },
  read(port: number, buffer: Uint8Array): number {
    return typeof __gea_Uart !== 'undefined' ? __gea_Uart.read(port, buffer) : -1
  },
  write(port: number, buffer: Uint8Array): number {
    return typeof __gea_Uart !== 'undefined' ? __gea_Uart.write(port, buffer) : -1
  },
  available(port: number): number {
    return typeof __gea_Uart !== 'undefined' ? __gea_Uart.available(port) : -1
  },
  writable(port: number): number {
    return typeof __gea_Uart !== 'undefined' ? __gea_Uart.writable(port) : -1
  },
}
export const Magnetometer = {
  open(): boolean {
    return typeof __gea_Magnetometer !== 'undefined' && __gea_Magnetometer.open()
  },
  close(): void {
    if (typeof __gea_Magnetometer !== 'undefined') __gea_Magnetometer.close()
  },
  count(): number {
    return typeof __gea_Magnetometer !== 'undefined' ? __gea_Magnetometer.count() : 0
  },
  read(index: number): MagnetometerReading {
    const values = new Float64Array(5)
    const valid = typeof __gea_Magnetometer !== 'undefined' && __gea_Magnetometer.read(index, values)
    return { x: values[0], y: values[1], z: values[2], valid, saturatedAxes: values[3], timestampUs: values[4] }
  },
}

// The driver snapshots each request before returning. Only promise callbacks
// live on this thread. Count outstanding slots to distinguish overflow from
// invalid input without scheduling any radio work from a frame callback.
let radioOutstanding = 0

function enqueueRadio(wan: boolean, start: () => boolean): Promise<void> {
  if (radioOutstanding >= 9) return Promise.reject(new Error('Radio queue full'))
  const name = wan ? 'LoRaWAN' : 'LoRa'
  return new Promise<void>((resolve, reject) => {
    if (!start()) {
      reject(new Error(name + ' unavailable or invalid request'))
      return
    }
    radioOutstanding++
    const complete = (status: number) => {
      radioOutstanding--
      if (status === 0) resolve()
      else reject(new Error(name + ' error ' + status))
    }
    if (wan) __gea_LoRaWAN.complete(complete)
    else __gea_LoRa.complete(complete)
  })
}

export const LoRaWAN = {
  joined(): boolean { return typeof __gea_LoRaWAN !== 'undefined' && __gea_LoRaWAN.joined() },
  join(options: LoRaWANOptions): Promise<void> {
    if (typeof __gea_LoRaWAN === 'undefined') return Promise.reject(new Error('LoRaWAN unavailable'))
    const join = options.joinEui
    const dev = options.devEui
    const app = options.appKey
    const nwk = options.nwkKey ?? new Uint8Array(0)
    const region = options.region
    const bank = options.subBand ?? 0
    return enqueueRadio(true, () => __gea_LoRaWAN.join(join, dev, app, nwk, region, bank))
  },
  send(port: number, bytes: Uint8Array, confirmed = false): Promise<void> {
    if (bytes.length > 255) return Promise.reject(new Error('Radio packet too large'))
    return enqueueRadio(true, () => typeof __gea_LoRaWAN !== 'undefined' && __gea_LoRaWAN.send(port, bytes, confirmed))
  },
  close(): Promise<void> {
    return enqueueRadio(true, () => typeof __gea_LoRaWAN !== 'undefined' && __gea_LoRaWAN.close())
  },
  onMessage(handler: (packet: LoRaWANPacket) => void): () => void {
    if (typeof __gea_LoRaWAN === 'undefined') return () => {}
    const buffer = new Uint8Array(255)
    const id = __gea_LoRaWAN.listen(() => {
      const length = __gea_LoRaWAN.receive(buffer)
      if (length > 0) handler({ data: buffer.slice(0, length), port: __gea_LoRaWAN.downlinkPort() })
    })
    return () => __gea_LoRaWAN.unsubscribe(id)
  },
}

export const LoRa = {
  available(): boolean { return typeof __gea_LoRa !== 'undefined' && __gea_LoRa.available() },
  open(options: number | LoRaRawOptions | LoRaSecureOptions): Promise<void> {
    if (typeof __gea_LoRa === 'undefined') return Promise.reject(new Error('LoRa unavailable or invalid credentials'))
    const frequency = typeof options === 'number' ? options : options.frequency
    if (typeof options === 'number') return enqueueRadio(false, () => __gea_LoRa.open(frequency, 7, 125000, 5, 10, 8, 0x12, true))
    const sf = options.spreadingFactor ?? 7
    const bandwidth = options.bandwidth ?? 125000
    const rate = options.codingRate ?? 5
    const power = options.transmitPower ?? 10
    const preamble = options.preambleLength ?? (sf < 7 ? 12 : 8)
    const sync = options.syncWord ?? 0x12
    const crc = options.crc ?? true
    if (options.address === undefined && options.key === undefined)
      return enqueueRadio(false, () => __gea_LoRa.open(frequency, sf, bandwidth, rate, power, preamble, sync, crc))
    if (options.address == null || options.key == null) return Promise.reject(new Error('LoRa unavailable or invalid credentials'))
    const address = options.address
    const key = options.key
    return enqueueRadio(false, () => __gea_LoRa.openSecure(frequency, address, key, sf, bandwidth, rate, power, preamble, sync, crc))
  },
  sendTo(address: string, bytes: Uint8Array): Promise<void> {
    if (bytes.length > 255) return Promise.reject(new Error('Radio packet too large'))
    return enqueueRadio(false, () => typeof __gea_LoRa !== 'undefined' && __gea_LoRa.sendTo(address, bytes))
  },
  send(bytes: Uint8Array): Promise<void> {
    if (bytes.length > 255) return Promise.reject(new Error('Radio packet too large'))
    return enqueueRadio(false, () => typeof __gea_LoRa !== 'undefined' && __gea_LoRa.send(bytes))
  },
  close(): Promise<void> {
    return enqueueRadio(false, () => typeof __gea_LoRa !== 'undefined' && __gea_LoRa.close())
  },
  onMessage(handler: (packet: LoRaPacket) => void): () => void {
    if (typeof __gea_LoRa === 'undefined') return () => {}
    const buffer = new Uint8Array(255)
    const id = __gea_LoRa.listen(() => {
      const length = __gea_LoRa.receive(buffer)
      if (length > 0) handler({ data: buffer.slice(0, length), from: __gea_LoRa.sender(), rssi: __gea_LoRa.rssi(), snr: __gea_LoRa.snr() })
    })
    return () => __gea_LoRa.unsubscribe(id)
  },
}

export const EspNow = {
  // 115 selects S31 HE20 MCS9 short GI (114.7 Mbps); target validation owns
  // availability. Other rates and the default retain their existing meaning.
  open(channel: number, rateMbps: number = 54): boolean {
    return typeof __gea_EspNow !== 'undefined' && __gea_EspNow.open(channel, rateMbps)
  },
  setMaxTxPower(quarterDbm: number): boolean {
    return typeof __gea_EspNow !== 'undefined' && __gea_EspNow.setMaxTxPower(quarterDbm)
  },
  getMaxTxPower(): number {
    return typeof __gea_EspNow !== 'undefined' ? __gea_EspNow.getMaxTxPower() : -1
  },
  isOpen(): boolean { return typeof __gea_EspNow !== 'undefined' && __gea_EspNow.isOpen() },
  canSend(): boolean { return typeof __gea_EspNow !== 'undefined' && __gea_EspNow.canSend() },
  close(): void { if (typeof __gea_EspNow !== 'undefined') __gea_EspNow.close() },
  addPeer(address: Uint8Array, key: Uint8Array = new Uint8Array(0)): boolean {
    return typeof __gea_EspNow !== 'undefined' && __gea_EspNow.addPeer(address, key)
  },
  send(address: Uint8Array, bytes: Uint8Array): number {
    return typeof __gea_EspNow !== 'undefined' ? __gea_EspNow.send(address, bytes) : -1
  },
  receive(source: Uint8Array, bytes: Uint8Array): number {
    return typeof __gea_EspNow !== 'undefined' ? __gea_EspNow.receive(source, bytes) : -1
  },
}

// The order of gea::platform::ieee802154::Sent.
const ieee802154SendStatuses: Ieee802154SendStatus[] = ['none', 'pending', 'sent', 'acknowledged', 'busy', 'unacknowledged', 'failed']

export const Ieee802154 = {
  available(): boolean { return typeof __gea_Ieee802154 !== 'undefined' && __gea_Ieee802154.available() },
  open(options: Ieee802154Options): boolean {
    if (typeof __gea_Ieee802154 === 'undefined') return false
    const panId = options.panId ?? 0xffff
    const address = options.address ?? 0xffff
    const power = options.transmitPower ?? 10
    const promiscuous = options.promiscuous ?? false
    return __gea_Ieee802154.open(options.channel, panId, address, power, promiscuous)
  },
  isOpen(): boolean { return typeof __gea_Ieee802154 !== 'undefined' && __gea_Ieee802154.isOpen() },
  close(): void { if (typeof __gea_Ieee802154 !== 'undefined') __gea_Ieee802154.close() },
  setChannel(channel: number): boolean {
    return typeof __gea_Ieee802154 !== 'undefined' && __gea_Ieee802154.setChannel(channel)
  },
  extendedAddress(): Uint8Array {
    const address = new Uint8Array(8)
    if (typeof __gea_Ieee802154 === 'undefined' || !__gea_Ieee802154.extendedAddress(address)) return new Uint8Array(0)
    return address
  },
  send(frame: Uint8Array): number {
    return typeof __gea_Ieee802154 !== 'undefined' ? __gea_Ieee802154.send(frame) : -1
  },
  sendStatus(): Ieee802154SendStatus {
    return typeof __gea_Ieee802154 !== 'undefined' ? ieee802154SendStatuses[__gea_Ieee802154.sent()] : 'none'
  },
  receive(buffer: Uint8Array): number {
    return typeof __gea_Ieee802154 !== 'undefined' ? __gea_Ieee802154.receive(buffer) : -1
  },
  rssi(): number { return typeof __gea_Ieee802154 !== 'undefined' ? __gea_Ieee802154.rssi() : 0 },
  lqi(): number { return typeof __gea_Ieee802154 !== 'undefined' ? __gea_Ieee802154.lqi() : 0 },
  dropped(): number { return typeof __gea_Ieee802154 !== 'undefined' ? __gea_Ieee802154.dropped() : 0 },
  measureEnergy(milliseconds: number = 10): boolean {
    return typeof __gea_Ieee802154 !== 'undefined' && __gea_Ieee802154.measure(milliseconds)
  },
  energy(): number { return typeof __gea_Ieee802154 !== 'undefined' ? __gea_Ieee802154.energy() : NaN },
}

export const UsbDrive = {
  available(): boolean { return typeof __gea_UsbDrive !== 'undefined' && __gea_UsbDrive.available() },
  start(): boolean { return typeof __gea_UsbDrive !== 'undefined' && __gea_UsbDrive.start() },
  stop(): void { if (typeof __gea_UsbDrive !== 'undefined') __gea_UsbDrive.stop() },
  isRunning(): boolean { return typeof __gea_UsbDrive !== 'undefined' && __gea_UsbDrive.isRunning() },
  connected(): boolean { return typeof __gea_UsbDrive !== 'undefined' && __gea_UsbDrive.connected() },
}

export const BluetoothSpeaker = {
  available(): boolean { return typeof __gea_BluetoothSpeaker !== 'undefined' && __gea_BluetoothSpeaker.available() },
  start(name: string): boolean { return typeof __gea_BluetoothSpeaker !== 'undefined' && __gea_BluetoothSpeaker.start(name) },
  stop(): void { if (typeof __gea_BluetoothSpeaker !== 'undefined') __gea_BluetoothSpeaker.stop() },
  isRunning(): boolean { return typeof __gea_BluetoothSpeaker !== 'undefined' && __gea_BluetoothSpeaker.isRunning() },
  connected(): boolean { return typeof __gea_BluetoothSpeaker !== 'undefined' && __gea_BluetoothSpeaker.connected() },
  playing(): boolean { return typeof __gea_BluetoothSpeaker !== 'undefined' && __gea_BluetoothSpeaker.playing() },
  device(): string { return typeof __gea_BluetoothSpeaker !== 'undefined' ? __gea_BluetoothSpeaker.device() : '' },
  title(): string { return typeof __gea_BluetoothSpeaker !== 'undefined' ? __gea_BluetoothSpeaker.title() : '' },
  artist(): string { return typeof __gea_BluetoothSpeaker !== 'undefined' ? __gea_BluetoothSpeaker.artist() : '' },
  album(): string { return typeof __gea_BluetoothSpeaker !== 'undefined' ? __gea_BluetoothSpeaker.album() : '' },
  play(): boolean { return typeof __gea_BluetoothSpeaker !== 'undefined' && __gea_BluetoothSpeaker.play() },
  pause(): boolean { return typeof __gea_BluetoothSpeaker !== 'undefined' && __gea_BluetoothSpeaker.pause() },
  next(): boolean { return typeof __gea_BluetoothSpeaker !== 'undefined' && __gea_BluetoothSpeaker.next() },
  previous(): boolean { return typeof __gea_BluetoothSpeaker !== 'undefined' && __gea_BluetoothSpeaker.previous() },
  volume(): number { return typeof __gea_BluetoothSpeaker !== 'undefined' ? __gea_BluetoothSpeaker.volume() : 0 },
  setVolume(percent: number): void { if (typeof __gea_BluetoothSpeaker !== 'undefined') __gea_BluetoothSpeaker.setVolume(percent) },
  seq(): number { return typeof __gea_BluetoothSpeaker !== 'undefined' ? __gea_BluetoothSpeaker.seq() : 0 },
}
export const Led = {
  set(pin: number, r: number, g: number, b: number): boolean {
    return __gea_Led.set(pin, r, g, b)
  },
  off(pin: number): boolean {
    return __gea_Led.off(pin)
  },
  attach(pin: number, count: number): boolean {
    return __gea_Led.attach(pin, count)
  },
  setPixel(index: number, r: number, g: number, b: number): boolean {
    return __gea_Led.setPixel(index, r, g, b)
  },
  show(): boolean {
    return __gea_Led.show()
  },
  detach(): void {
    __gea_Led.detach()
  },
}
export const Clock = {
  setEpochMs(timestamp: number): boolean {
    return __gea_Clock.setEpochMs(timestamp)
  },

  epochMs(): number {
    return __gea_Clock.epochMs()
  },
}
// Same method-wrapper reasoning as `Audio` above: the host global is only
// touched when the method runs, and the conditional form has no plannable
// representation. The `Date.now()` fallback is preserved for the runtimes that
// do not inject the global.
export const Profiler = {
  nowUs(): number {
    if (typeof __gea_Profiler === 'undefined') return Date.now() * 1000
    return __gea_Profiler.nowUs()
  },

  nowCycles(): number {
    // Desktop native hosts also expose nanoseconds instead of CPU cycles.
    if (typeof __gea_Profiler === 'undefined') return Date.now() * 1000000
    return __gea_Profiler.nowCycles()
  },
}
export const Cryptography = {
  sha256(data: Uint8Array): Uint8Array {
    return __gea_Cryptography.sha256(data)
  },
  hmacSha256(key: Uint8Array, data: Uint8Array): Uint8Array {
    return __gea_Cryptography.hmacSha256(key, data)
  },
  hkdfSha256(keyMaterial: Uint8Array, salt: Uint8Array, info: Uint8Array, length: number): Uint8Array {
    return __gea_Cryptography.hkdfSha256(keyMaterial, salt, info, length)
  },
  aesCtr(key: Uint8Array, counter: Uint8Array, data: Uint8Array): Uint8Array {
    return __gea_Cryptography.aesCtr(key, counter, data)
  },
  aesGcmSeal(key: Uint8Array, plaintext: Uint8Array, options: AesGcmOptions): Uint8Array {
    return __gea_Cryptography.aesGcmSeal(key, options.nonce, plaintext, options.aad ?? new Uint8Array(0))
  },
  aesGcmOpen(key: Uint8Array, sealed: Uint8Array, options: AesGcmOptions): Uint8Array | null {
    return __gea_Cryptography.aesGcmOpen(key, options.nonce, sealed, options.aad ?? new Uint8Array(0))
  },
  randomBytes(length: number): Uint8Array {
    return __gea_Cryptography.randomBytes(length)
  },
  p256GenerateKey(): Uint8Array {
    return __gea_Cryptography.p256GenerateKey()
  },
  p256SharedSecret(privateKey: Uint8Array, peerPublicKey: Uint8Array): Uint8Array {
    return __gea_Cryptography.p256SharedSecret(privateKey, peerPublicKey)
  },
  p256Supported(): boolean {
    return __gea_Cryptography.p256Supported()
  },
}
export const Opus = {
  supported(): boolean {
    return __gea_Opus.supported()
  },
  createDecoder(sampleRate: number, channels: number): number {
    return __gea_Opus.createDecoder(sampleRate, channels)
  },
  decode(decoder: number, packets: Uint8Array): Uint8Array {
    return __gea_Opus.decode(decoder, packets)
  },
  destroyDecoder(decoder: number): void {
    __gea_Opus.destroyDecoder(decoder)
  },
}
export const Files = {
  dataDirectory(): string {
    return __gea_Files.dataDirectory()
  },
  makeDirectory(path: string): boolean {
    return __gea_Files.makeDirectory(path)
  },
  exists(path: string): boolean {
    return __gea_Files.exists(path)
  },
  size(path: string): number {
    return __gea_Files.size(path)
  },
  read(path: string, offset: number, length: number): Uint8Array {
    return __gea_Files.read(path, offset, length)
  },
  append(path: string, bytes: Uint8Array): boolean {
    return __gea_Files.append(path, bytes)
  },
  writeAt(path: string, offset: number, bytes: Uint8Array): boolean {
    return __gea_Files.writeAt(path, offset, bytes)
  },
  truncate(path: string, size: number): boolean {
    return __gea_Files.truncate(path, size)
  },
  remove(path: string): boolean {
    return __gea_Files.remove(path)
  },
  rename(from: string, to: string): boolean {
    return __gea_Files.rename(from, to)
  },
}
export const MenuBar = {
  supported(): boolean {
    return __gea_MenuBar.supported()
  },
  install(symbol: string): boolean {
    return __gea_MenuBar.install(symbol)
  },
  setSymbol(symbol: string): void {
    __gea_MenuBar.setSymbol(symbol)
  },
  shown(): boolean {
    return __gea_MenuBar.shown()
  },
  show(): void {
    __gea_MenuBar.show()
  },
  hide(): void {
    __gea_MenuBar.hide()
  },
  /** The right-click menu; null restores the built-in "Quit <App>" menu. */
  setMenu(menu: Menu | null): void {
    __gea_MenuBar.setMenu(menu === null ? -1 : menu.nativeHandle())
  },
  /** A top-level menu `title` in the app's own menu bar (before Window); null removes it. */
  setAppMenu(title: string, menu: Menu | null): void {
    __gea_MenuBar.setAppMenu(title, menu === null ? -1 : menu.nativeHandle())
  },
  /** Opens the app's help book at `anchor` (its start page when omitted). */
  showHelp(anchor = ''): void {
    __gea_MenuBar.showHelp(anchor)
  },
}
export const Haptics = {
  vibrate(durationMs: number, strength = 100): boolean {
    return __gea_Haptics.vibrate(durationMs, strength)
  },
}
export const BackgroundSession = {
  start(type: string): boolean {
    return __gea_BackgroundSession.start(type)
  },
  stop(): void {
    __gea_BackgroundSession.stop()
  },
  state(): string {
    return __gea_BackgroundSession.state()
  },
  active(): boolean {
    return __gea_BackgroundSession.active()
  },
}
export const Battery = {
  charging(): boolean {
    return __gea_Battery.charging()
  },

  level(): number {
    return __gea_Battery.level()
  },
}
export const Simd = {
  lanes(length: i32): Int16Array {
    return __gea_Simd.lanes(length)
  },
  sumWindowsU8(
    dst: Uint8Array,
    dstStart: number,
    dstStride: number,
    src: Uint8Array,
    offsets: Int32Array,
    windows: number,
    srcStride: number,
    width: number,
    rows: number,
    multiplier: number,
    shift: number,
  ): void {
    __gea_Simd.sumWindowsU8(dst, dstStart, dstStride, src, offsets, windows, srcStride, width, rows, multiplier, shift)
  },
  interleave(
    out: Uint8Array | Int16Array | Uint16Array,
    outStart: i32,
    outRow: i32,
    lanes: Int16Array,
    start: i32,
    row: i32,
    step: i32,
    skip: i32,
    planes: i32,
    groups: i32,
    rows: i32,
  ): void {
    __gea_Simd.interleave(out, outStart, outRow, lanes, start, row, step, skip, planes, groups, rows)
  },
  enlarge565(out: Uint16Array, outStart: i32, from: Uint16Array, above: i32, below: i32, count: i32): void {
    __gea_Simd.enlarge565(out, outStart, from, above, below, count)
  },
  enlarge(out: Uint16Array, outStart: i32, from: Uint16Array, above: i32, below: i32, count: i32): void {
    __gea_Simd.enlarge(out, outStart, from, above, below, count)
  },
  blend565(
    out: Uint16Array,
    outStart: i32,
    over: Uint16Array,
    overStart: i32,
    opacity: Uint16Array,
    opacityStart: i32,
    count: i32,
  ): void {
    __gea_Simd.blend565(out, outStart, over, overStart, opacity, opacityStart, count)
  },
}
export const Notify = {
  text(): string {
    return __gea_Notify.text()
  },
  seq(): number {
    return __gea_Notify.seq()
  },
}
export const PhoneLink = {
  start(name: string): void {
    __gea_PhoneLink.start(name)
  },
  stop(): void {
    __gea_PhoneLink.stop()
  },
  state(): string {
    return __gea_PhoneLink.state()
  },
  platform(): string {
    return __gea_PhoneLink.platform()
  },
  peerName(): string {
    return __gea_PhoneLink.peerName()
  },
  passkey(): string {
    return __gea_PhoneLink.passkey()
  },
  forget(): void {
    __gea_PhoneLink.forget()
  },
  phoneTime(): number {
    return __gea_PhoneLink.phoneTime()
  },
  seq(): number {
    return __gea_PhoneLink.seq()
  },
  next(): boolean {
    return __gea_PhoneLink.next()
  },
  kind(): string {
    return __gea_PhoneLink.kind()
  },
  uid(): number {
    return __gea_PhoneLink.uid()
  },
  appId(): string {
    return __gea_PhoneLink.appId()
  },
  appName(): string {
    return __gea_PhoneLink.appName()
  },
  title(): string {
    return __gea_PhoneLink.title()
  },
  subtitle(): string {
    return __gea_PhoneLink.subtitle()
  },
  message(): string {
    return __gea_PhoneLink.message()
  },
  time(): number {
    return __gea_PhoneLink.time()
  },
  category(): number {
    return __gea_PhoneLink.category()
  },
  flags(): number {
    return __gea_PhoneLink.flags()
  },
  positiveLabel(): string {
    return __gea_PhoneLink.positiveLabel()
  },
  negativeLabel(): string {
    return __gea_PhoneLink.negativeLabel()
  },
  performAction(uid: number, positive: boolean): void {
    __gea_PhoneLink.performAction(uid, positive)
  },
}
export const LocalNotifications = {
  permission(): string {
    return __gea_LocalNotifications.permission()
  },
  requestPermission(): void {
    __gea_LocalNotifications.requestPermission()
  },
  post(title: string, body: string, delaySeconds = 0): number {
    return __gea_LocalNotifications.post(title, body, delaySeconds)
  },
  cancelAll(): void {
    __gea_LocalNotifications.cancelAll()
  },
}
export const NotificationRelay = {
  supported(): boolean {
    return __gea_NotificationRelay.supported()
  },
  listenerEnabled(): boolean {
    return __gea_NotificationRelay.listenerEnabled()
  },
  openListenerSettings(): void {
    __gea_NotificationRelay.openListenerSettings()
  },
  pair(): void {
    __gea_NotificationRelay.pair()
  },
  paired(): boolean {
    return __gea_NotificationRelay.paired()
  },
  deviceName(): string {
    return __gea_NotificationRelay.deviceName()
  },
  forget(): void {
    __gea_NotificationRelay.forget()
  },
  link(): string {
    return __gea_NotificationRelay.link()
  },
  enabled(): boolean {
    return __gea_NotificationRelay.enabled()
  },
  setEnabled(enabled: boolean): void {
    __gea_NotificationRelay.setEnabled(enabled)
  },
  mutedApps(): string {
    return __gea_NotificationRelay.mutedApps()
  },
  setMutedApps(packagesCsv: string): void {
    __gea_NotificationRelay.setMutedApps(packagesCsv)
  },
  forwardedCount(): number {
    return __gea_NotificationRelay.forwardedCount()
  },
  lastForwarded(): string {
    return __gea_NotificationRelay.lastForwarded()
  },
  appCount(): number {
    return __gea_NotificationRelay.appCount()
  },
  appIdAt(index: number): string {
    return __gea_NotificationRelay.appIdAt(index)
  },
  appNameAt(index: number): string {
    return __gea_NotificationRelay.appNameAt(index)
  },
  sendTest(): void {
    __gea_NotificationRelay.sendTest()
  },
}
export const DeviceControl = {
  exec(command: string): string {
    return __gea_DeviceControl.exec(command)
  },
}
// Method wrapper for the same two reasons as `Audio`/`Profiler` above: a
// reference inside a method body cannot ReferenceError at module load, and the
// `typeof … ? … : undefined as …` conditional over an all-callable object type
// has no plannable representation.
export const imageHost = {
  loadBytes(bytes: Uint8Array): number {
    return image.loadBytes(bytes)
  },
  loadBytesOpaque(bytes: Uint8Array): number {
    return image.loadBytesOpaque(bytes)
  },
  width(id: number): number {
    return image.width(id)
  },
  height(id: number): number {
    return image.height(id)
  },
  frameCount(id: number): number {
    return image.frameCount(id)
  },
  isAnimated(id: number): boolean {
    return image.isAnimated(id)
  },
  setPlaying(id: number, playing: number): void {
    image.setPlaying(id, playing)
  },
  seek(id: number, frame: number): void {
    image.seek(id, frame)
  },
  dispose(id: number): void {
    image.dispose(id)
  },
}
