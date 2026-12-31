# @geastack/core

The app-facing GeaStack API: the type declarations for Gea JSX elements,
styles and events, the TypeScript runtime helpers, and the C++ framework
runtime that every native target compiles in.

```sh
npm install @geastack/core
```

## How it is used

Apps import the types and the runtime modules:

```tsx
import type { Style } from "@geastack/core";
import { View, Text } from "@geastack/engine";
```

Everything else in the package is consumed by tooling, not by app code. The
`gea` CLI and each target's build script resolve `@geastack/core` from the
app's `node_modules`, read its source manifest to learn which framework sources
and include roots to compile, and run its build driver, which bundles the app
with Vite, compiles it with `geatsc` and the Gea plugin, and hands the emitted
C++ to the target.

The build driver forwards the CLI-selected target to compiler plugins as the
`gea.target` plugin option (for example, `windows`, `macos`, `ios`, `linux`,
or `esp32`). It comes from the resolved build configuration, not
`process.platform`, so cross-compilation reports the destination target.
Apple target scripts also provide their concrete platform; a disagreement
between the two sources is a build error. Builds without an explicit target
leave the option unset rather than guessing from the host.

### Using an app's Vite configuration

Set `gea.useAppViteConfig` to `true` in the app's `package.json` when its own
Vite plugins must run before native compilation. The driver uses the app's
original entry and Vite configuration, compiles the module graph, and
registers the emitted CSS with the native engine. The config must provide
the Gea transform and module graph plugins. See the [test app](test/app-vite-config/vite.config.mts)
for an example that compiles a custom transform's output.

By default, the driver stages Gea sources and generates a compatibility
configuration. Passing `--gea-embedded-compat` to the build driver forces
that path even when the app has opted in.

## Component startup

Use `@geastack/core` for applications targeting the native GeaStack hosts.
`Component` is the component base; `ReactiveComponent` makes its own fields
reactive, and `Store` holds shared reactive state. The web target supplies the
matching browser runtime. Direct use of `@geajs/core` belongs to the Gea web
framework and is not the native application contract.

A component has two lifecycle hooks, run once each in this order on every
target (native targets since `@geastack/compiler` 1.0.76):

- `created(props?)` runs before the first `template()` call, so state it sets
  is what the first render reads. Start stores, timers and
  `requestAnimationFrame` loops here. A component passed to `mount()` has no
  props, so its `created` takes none.
- `onAfterRender()` runs once the tree is attached. The component's `el` is
  set before it runs, so code that needs a rendered canvas belongs here.

Field initializers and constructors initialize state.

```tsx
import { ReactiveComponent } from "@geastack/core";

class Counter extends ReactiveComponent {
  count = 0;
  created(): void {
    this.count = 1;
  }
  onAfterRender(): void {
    this.count += 1;
  }
  template(): JSX.Element {
    return <div>{this.count}</div>;
  }
}
```

Compiler/runtime regressions should use generic language or framework cases.
Report compiler issues in `geastack/compiler`, host API and application-runtime
issues in `geastack/core`, Apple rendering/bindings in `geastack/apple`, and web
target integration in `geastack/simulator`. Contributions should include a
reproduction and target-specific validation. Lifecycle and representation
changes need to preserve the shared component and native-type contracts.

## Spread attributes

A native build gives a component its props, and an element its attributes, by
name. `{...object}` in JSX is therefore written out when the app is built, from
the keys that the type of the object has:

```tsx
<TaskRow key={task.id} {...task} />
// is built as
<TaskRow key={task.id} label={task.label} note={task.note} />
```

- An object literal gives the keys it has. Any other object gives the keys of
  its type: a prop, a store object, a row of a list, a component's own `props`.
  An object of a class gives its fields, not its methods or getters.
- A key that the component or the element does not take is left out. So is
  `key`, and `children` when something stands between the tags.
- The order means what it means in the browser: an attribute written after a
  spread wins over the object, and the object wins over what stands before it.

The build stops, and says where, when the answer is not known at build time:

- the type does not say which keys the object has (`any`, `unknown`, an index
  signature, a union of types with different keys);
- an optional key, or an object that may be missing, comes after something that
  already gave the same name. Write that name after the spread instead;
- the object would have to be worked out once for each key, as a call would.
  Keep it in a constant, a field or a store and spread that.

## Native WebSocket connection headers

On ESP32 native hosts the WebSocket constructor takes an optional third
argument with connection headers (since `@geastack/core` 0.1.41 and
`@geastack/host` 0.1.16):

```ts
const socket = new WebSocket("wss://api.openai.com/v1/live/sessions", "", {
  headers: [
    { name: "Authorization", value: `Bearer ${process.env.OPENAI_API_KEY}` },
  ],
});
```

Use it when a service requires bearer authentication in the WebSocket
handshake. Header names and values are validated before the
connection starts. This native option is unavailable in browser WebSockets.

Native WebSockets also send binary frames: pass a `Uint8Array` to `send()`.

```ts
socket.send(pcm); // Uint8Array -> one binary frame
```

## Bluetooth LE central

`BLE.central` connects to any BLE peripheral (a voice recorder, a sensor, a
heart-rate strap) and talks to its GATT services directly. It is polled from
the frame loop like the rest of the BLE API. macOS and iOS implement it with
CoreBluetooth; elsewhere `state()` reports `"unsupported"`. An Apple app that
uses it needs `NSBluetoothAlwaysUsageDescription` in its Info.plist (the
target's `macos.json` `infoPlist`).

```ts
import { BLE } from "@geastack/core";

const SERVICE = "180D";
const MEASUREMENT = "2A37";

BLE.central.startScan(SERVICE);

function frame() {
  if (BLE.central.link() === "idle" && BLE.central.scanCount() > 0) {
    BLE.central.stopScan();
    BLE.central.connect(BLE.central.scanIdAt(0), SERVICE);
  }
  if (BLE.central.link() === "ready" && !BLE.central.subscribed(SERVICE, MEASUREMENT)) {
    BLE.central.subscribe(SERVICE, MEASUREMENT);
  }
  const bytes = BLE.central.read(SERVICE, MEASUREMENT); // notifications since the last frame
  requestAnimationFrame(frame);
}
requestAnimationFrame(frame);
```

Scan results stay one entry per peripheral (`scanIdAt`, `scanNameAt`,
`scanRssiAt`, `scanServicesAt`, `scanManufacturerDataAt`) until `clearScan()`.
`write()` splits a long value into consecutive ATT writes. `link()` reports
`"closed"` with the reason in `linkError()` when the peripheral goes away.

## Bluetooth LE peripheral data channel

`BLE.peripheral.channel` lets the device act as a GATT server for a companion
(a Web Bluetooth page, a phone app) that talks to it in the app's own byte
format. The channel is one primary service of the app's own with two
characteristics: centrals receive the device's bytes as notifications on the
notify characteristic and send theirs as writes to the write characteristic.
ESP32 implements it; elsewhere `open()` returns `false` and the other calls do
nothing.

This is a Gea extension, not a web standard. [Web Bluetooth](https://webbluetoothcg.github.io/web-bluetooth/)
only defines the central role, where the browser connects to a remote GATT
server; it has no API for serving one. `BLE.peripheral` is that local server
role, and the channel is a convenience within it, leaving room for a general
API that registers any services and characteristics.

```ts
import { BLE } from "@geastack/core";

const SERVICE = "06A90D01-EC4F-475D-A5B7-72DD7862672E";
const NOTIFY = "06A90D02-EC4F-475D-A5B7-72DD7862672E";
const WRITE = "06A90D03-EC4F-475D-A5B7-72DD7862672E";

// Open it before init() where you can: then the service is registered when
// Bluetooth starts, and nothing has to reconnect.
// security is required: "open", "encrypted" or "authenticated".
const open = BLE.peripheral.channel.open(SERVICE, NOTIFY, WRITE, { security: "encrypted" });
BLE.init("My Device");
if (open) {
  BLE.startAdvertising();
} else {
  console.log("No Bluetooth data channel on this device"); // tell the user
}

function frame() {
  if (BLE.peripheral.channel.bound()) BLE.peripheral.channel.send(new Uint8Array([1, 2, 3]));
  const bytes = BLE.peripheral.channel.read(); // what peers wrote since the last frame
  requestAnimationFrame(frame);
}
requestAnimationFrame(frame);
```

The companion side is plain Web Bluetooth:

```ts
const device = await navigator.bluetooth.requestDevice({ filters: [{ services: [SERVICE.toLowerCase()] }] });
const service = await (await device.gatt!.connect()).getPrimaryService(SERVICE.toLowerCase());
const notify = await service.getCharacteristic(NOTIFY.toLowerCase());
notify.addEventListener("characteristicvaluechanged", () => console.log(new Uint8Array(notify.value!.buffer)));
await notify.startNotifications();
const write = await service.getCharacteristic(WRITE.toLowerCase());
await write.writeValueWithoutResponse(new Uint8Array([4, 5]));
```

- `open()` returns `false`, registering and advertising nothing, when a UUID
  does not parse, the board cannot enforce the requested security, or another
  channel is open. Check it.
- `security` says what a central's link needs before it may write to the
  channel or subscribe to its notifications, and the Bluetooth stack enforces
  it:
  - `"open"`: nothing; any device in range connects without pairing. Fits a
    public sensor or a game.
  - `"encrypted"`: an encrypted link. An unpaired central is refused with an
    insufficient-encryption error, and browsers then pair on their own. Any
    device in range can still pair (Just Works), so this stops eavesdropping,
    not strangers.
  - `"authenticated"`: encrypted with authenticated (MITM-protected) pairing,
    such as a passkey. ESP32 cannot pair that way yet, so there `open()`
    returns `false`.

  Bonding (keeping keys across connections) is separate: ESP32 always bonds.
- Opened before Bluetooth starts on this boot, the service is registered when
  it starts. Opened after (BLE OTA starts Bluetooth at boot, or an earlier
  app did), the board rebuilds its GATT table to add the service, which drops
  every Bluetooth link, an OTA transfer included; they reconnect, and
  advertising resumes with the service. If the service cannot be added the
  board logs why and `bound()` stays `false`.
- `close()` drops the unread writes and disconnects the peers that used the
  channel; until the next `open()` the service refuses writes, sends nothing
  and is not advertised. When an installed app is unloaded (a program switch
  under Home) its channel is closed for it, so the next app on this boot never
  inherits its peers or their bytes.
- While open, the service UUID is advertised in the scan response, in place
  of the BLE-MIDI UUID when MIDI is on too, and not while a phone-link
  extension advertises.
- `send()` notifies every subscribed central. The bytes must fit one
  notification, ATT_MTU - 3 bytes (20 until the central negotiates a larger
  MTU); a longer send sends nothing and returns `false`.
- `read()` returns the writes back to back, with no framing between them. Up
  to 256 bytes and 64 writes are kept; a longer write is refused with an ATT
  error, and when full the oldest whole writes are dropped.
- Writes from every qualifying connection arrive in one stream. Treat what
  `read()` returns as untrusted: validate it, and authenticate the peer in
  your own protocol before acting on it.

## Cryptography, Opus, files and menu bar mode

- `Cryptography`: `sha256`, `hmacSha256`, `hkdfSha256`, `aesCtr` and
  `randomBytes` everywhere; P-256 ECDH (`p256GenerateKey`, `p256SharedSecret`)
  where `p256Supported()` is true (macOS, iOS). All bytes are `Uint8Array`.
- `Opus`: `createDecoder(sampleRate, channels)` and `decode(decoder, packets)`
  turn 48 kHz Opus packets, each prefixed with its 16-bit little-endian length,
  into 16-bit PCM. A decoder keeps its state between calls. macOS and iOS;
  check `Opus.supported()`.
- `Files`: `dataDirectory()` (the app's own writable directory),
  `makeDirectory`, `exists`, `size`, `read(path, offset, length)`, `append`,
  `writeAt`, `truncate`, `remove`, `rename`.
- `MenuBar` (macOS): `install("waveform")` makes the app a menu bar extra with
  an SF Symbol icon and no Dock icon; the window drops down under the icon and
  frames keep running while it is hidden. `setSymbol`, `show`, `hide`,
  `shown`, and `setMenu(menu)` for the icon's right-click menu (`null`
  restores the built-in Quit menu; a left click keeps toggling the panel).
  Elsewhere `MenuBar.supported()` is false and the calls do nothing.
- `Menu` / `MenuItem` (macOS): native menus. An item takes `label`, `onClick`,
  `enabled`, `checked`, `visible`, `shortcut` (`'Cmd+Shift+R'`), `symbol` (an
  SF Symbol), `submenu` and `role: 'quit'`; `MenuItem.separator()` makes a
  divider. A click runs the item's current `onClick` on the app thread at the
  start of the next frame. Setters cross to native only when the value
  changes, so an app can sync its menu from state every frame. `destroy()`
  releases a menu, its items and their callbacks. Elsewhere items are inert.

  ```ts
  import { Menu, MenuBar, MenuItem } from '@geastack/core'

  const record = new MenuItem({ label: 'Start Recording', onClick: toggleRecording })
  MenuBar.setMenu(new Menu([
    new MenuItem({ label: 'Open', onClick: () => MenuBar.show() }),
    MenuItem.separator(),
    record,
    new MenuItem({ role: 'quit', shortcut: 'Cmd+Q' }),
  ]))
  // later, from app state:
  record.label = recording ? 'Stop Recording' : 'Start Recording'
  ```

`navigator.platform` names the host a build runs on: `"macos"`, `"ios"`,
`"web"`, `"windows"`, `"linux"` or `"embedded"`.

## Setting a device up over USB

What a setup page (Web Serial in a browser, or a script on a computer) needs
to provision a board the app runs on.

### Wi-Fi set at runtime

`wifi.configure(ssid, password)` joins and keeps retrying. With an options
object it becomes a join whose outcome the app can wait for:

```ts
import { wifi } from '@geastack/core'

wifi.configure(ssid, password, { store: true, timeoutMs: 20000 })   // both optional: false and 20 s
// poll: 'connecting' until it has an address or has failed
if (wifi.status() === 'connected' && wifi.lastError() === '') { /* joined and stored */ }
if (wifi.status() === 'failed') console.log(wifi.lastError())   // 'wrong-password', 'no-ap-found', 'timeout', 'no-ip', 'unavailable'
```

- Only this first join is bounded. It fails early when the access point keeps
  refusing the handshake (`wrong-password`, a best guess: a bad password often
  only times out) or cannot be found (`no-ap-found`); at the deadline it is
  `no-ip` if the station joined but got no address, otherwise `timeout`;
  `unavailable` when the radio could not start or would not take the network.
  The station then goes back to the network it had before, if any. Once a
  network has connected, later drops reconnect for as long as the radio is on,
  also when the access point itself lets the station go.
- `store`: once the join has an address, the network is kept in GeaStack's
  NVS namespace on ESP32 (encrypted when the app turns NVS encryption on) and
  used at the next start in place of the build-time one from `.env`. Without
  `.env` nothing is compiled in. A failed join stores nothing. Wi-Fi stays
  opt-in: call `wifi.setEnabled(true)` (or `waitForConnection`) to join the
  stored network after a restart.
- `hasStoredNetwork()`, `forget()` (drops the stored network and disconnects),
  `status()` (`off`, `connecting`, `connected`, `failed`) and `lastError()`
  (empty while a join runs and after it succeeded; kept until the next
  `configure()`, `forget()` or `setEnabled(false)`, which all clear it).
  Targets without runtime credentials report `off`/`""`, and `configure` with
  options behaves as the plain call there.
- On ESP32 the Wi-Fi driver's own log tag, `wifi`, is held at warnings for
  every app: at info it prints the network's name on every join, to a console
  anyone with the cable can read. GeaStack's station logs under `gea_wifi`
  instead ("Connected! IP: ..."), and the driver's warnings and errors still
  show.

## Assets a native build leaves out

A native build embeds every image, font and WAV file in the app folder, apart
from hidden folders, `node_modules`, `dist`, `build` and `icons`. List what it
should leave out, such as art only the web build loads, under
`gea.embeddedAssets.compileTimeOnly`: a file by its app-relative path, or a
whole folder with a trailing slash.

```json
{
  "gea": {
    "embeddedAssets": {
      "compileTimeOnly": ["hd/", "assets/print-only.png"]
    }
  }
}
```

## File-backed native assets

Native apps can keep images and baked font atlases on a mounted volume instead
of in the executable. Opt in through the app manifest:

```json
{
  "gea": {
    "embeddedAssets": {
      "storage": { "type": "file", "directory": "/nand" }
    }
  }
}
```

The generators emit content-addressed `.bin` payloads and a `.assets.json`
deployment manifest alongside each generated C++ source. Copy each `local` file
to its `remote` path, for example with `gea devctl push`, before starting the app.
The target must register a mount provider; ESP32 targets also need external BSS
enabled. The runtime reads and validates the entire bundle once into permanent
RAM buffers. Render-time image and font lookups use those buffers, with no file
I/O. Missing, truncated or corrupt bundles are rejected until the next process
start. Retain older content-addressed files when firmware rollback is required.
Apps without this option continue embedding their assets in the executable.

## Physical buttons

A board's buttons reach the app as key events named after the button:

```tsx
<div onKeyDown={e => { if (e.code === 'Boot') openMenu() }}
     onKeyUp={e => { if (e.code === 'Power') confirm() }} />
```

`e.code` is the silkscreen name in PascalCase (`'Boot'`, `'Power'`). `e.key` and
`e.keyCode` are the button's default key alias (BOOT is `Escape`/27 and PWR is
`Enter`/13 on the Waveshare S3 boards), so an app that only handles keys still
works on every board. `Buttons` lists what the board has, before any press:

```ts
import { Buttons } from '@geastack/core'
for (let i = 0; i < Buttons.count(); i++) console.log(Buttons.code(i), Buttons.key(i))
Buttons.pressed('Boot') // held right now?
Buttons.pin(0)           // its GPIO, or -1 for a PMU power key
```

Buttons are declared as JSON. A board lists its own under `buttons`, in its
`targets.json` entry, its composed board definition, or its alias in
`boards.json`:

```json
"buttons": [
  { "code": "Boot",  "pin": 0,  "activeLevel": 0, "key": "Escape" },
  { "code": "Power", "source": "pmu", "key": "Enter" }
]
```

An app adds, changes or removes buttons by name in its `package.json`, for every
board (`gea.targets.esp32.buttons`) or for one
(`gea.targets.esp32.boards.<id>.buttons`). Use this, for example, for a button
wired onto a header pin:

```json
"gea": { "targets": { "esp32": {
  "buttons": [
    { "code": "Fire", "pin": 14, "activeLevel": 0, "key": "Enter" },
    { "code": "Power", "remove": true }
  ]
} } }
```

`pin` is a GPIO number. `activeLevel` is the level the pin reads while the button
is held (default 0); an active-low button gets the internal pull-up, an
active-high one the pull-down. `key` is the web key name the button stands in
for, which also sets `keyCode`; give `keyCode` only for a key outside the common
set. `"source": "pmu"` is the AXP2101 power key. The build checks every entry and
names the field that is wrong.

GPIO buttons are interrupt-driven: one task debounces every edge. A button is
polled only when its entry says `"poll": true`, for example a pin whose
interrupt something else owns. The AXP2101 power key is polled on boards that
leave the PMU's IRQ pin unconnected, because it has no interrupt to wait on. A
RESET key is the chip's enable line, which no software can see.

Presses join the ordered hardware-key queue the frame loop already drains. They
bubble through the UI tree, and focus and `preventDefault` work as for any key.
`code` and `key` are plain native strings on the event, so nothing is boxed.

## Digital pins: `Gpio` and `Digital`

Two classes drive and read pins. Use whichever you prefer; they are two TS
front ends over one native backend in `@geastack/host`
(`packages/host/include/host/gpio.h`, `packages/host/host/gpio.cpp`), which
drives the platform contract in `packages/core/include/gpio.h`, and behave the
same way underneath.

- `Gpio` is the GeaStack class: string options, boolean levels, and an
  `onChange(value)` callback.
- `Digital` is the ECMA-419 Digital IO class with Moddable's mode numbers.
  Code written for another ECMA-419 host runs unchanged.

```ts
import { Digital, Gpio } from '@geastack/core'

// Gpio
const led = new Gpio(2, { mode: 'output' })
const key = new Gpio(14, {
  pull: 'up',
  onChange: (high) => led.write(!high), // pressed pulls the pin low
})

// ECMA-419 Digital
const button = new Digital({
  pin: 15,
  mode: Digital.InputPullUp,
  edge: Digital.Rising | Digital.Falling,
  onReadable() {
    console.log(this.read()) // `this` is the Digital
  },
})
```

### Interrupts by default

An input with a callback is interrupt-driven. The pin's edge interrupt does
nothing but mark the pin. The callback then runs on the app thread at the start
of the next frame: after pending microtasks, before `requestAnimationFrame`
callbacks. State it changes therefore renders in that same frame. Several
edges within one frame give one call. The callback reads the level at that
moment, so it always sees where the pin is now.

To poll instead, pass `poll: <milliseconds>`, for example for a noisy line you
would rather sample than interrupt on. Polling also covers a platform or pin
with no edge interrupt; such a pin is read once per frame.

```ts
new Gpio(14, { pull: 'up', onChange, poll: 20 })
new Digital({ pin: 15, mode: Digital.Input, edge: Digital.Falling, onReadable, poll: 20 })
```

There is no debouncing; the level is read when the callback runs.

- `Gpio` with both edges (the default whenever `onChange` is given) reports
  only real changes, so a bounce that settles back where it started reports
  nothing.
- A pin watching one edge reports when it has settled on that edge's level:
  high for `rising`, low for `falling`.
- `Digital` calls `onReadable` once for each frame that saw an edge it asked
  for, and `this.read()` gives the level.

### `Gpio`

`new Gpio(pin, options?)` opens the pin and throws if it cannot be opened. That
happens for a pin the chip does not have, a pin that is already open, or a
target with no GPIO.

| Option | Values | Default |
| --- | --- | --- |
| `mode` | `'input'`, `'output'`, `'openDrain'` | `'input'` |
| `pull` | `'none'`, `'up'`, `'down'`, `'both'` (inputs) | `'none'` |
| `edge` | `'none'`, `'rising'`, `'falling'`, `'both'` | `'both'` when `onChange` is given, else `'none'` |
| `onChange` | `(value: boolean) => void` | none |
| `poll` | milliseconds | interrupts |

Methods:

- `read()` returns the level; for an output, the level it drives.
- `write(value)` drives an output. It throws on an input.
- `close()` releases the pin and its interrupt. Closing from inside the pin's
  own callback is allowed.
- `pin` holds the pin number.

The older static calls `Gpio.configureOutput(pin)`, `Gpio.configureInput(pin,
pullUp)`, `Gpio.write(pin, level)` and `Gpio.read(pin)` still work. They answer
"did this board do it" with a boolean instead of throwing.

### `Digital` (ECMA-419)

`new Digital({ pin, mode, edge?, onReadable?, target?, format?, poll? })`.

- **Modes:** `Digital.Input`, `InputPullUp`, `InputPullDown`,
  `InputPullUpDown`, `Output` and `OutputOpenDrain`.
- **Edges:** `Digital.Rising` and `Digital.Falling`, OR'd together for both.
  `edge` is required with `onReadable`, and an output takes no edge.
- **Methods:** `read()` returns 0 or 1, `write(0 | 1)` drives an output, and
  `close()` releases the pin.
- **`target`:** kept as `this.target` for the callback. Its type comes from the
  value you pass, so it stays native.
- **`format`:** only `'number'` is supported.
- **`poll`:** a GeaStack extension; see above.

Bad options throw `RangeError`, as the standard says. A pin that cannot be
opened throws `Error`.

### Board buttons

A pin the board declares as a button (see above) can also be opened as an
input, for an app that wants levels rather than key events. The pin then keeps
the button's own setup and interrupt, so key events keep arriving.
`Buttons.pin(i)` tells you which GPIO a button is on. A polled button's pin is
polled by `Gpio`/`Digital` too.

### Where pins work

ESP32 targets drive real pins through ESP-IDF, with up to 32 pins open at once.
On other targets (desktop, mobile, the simulator) there is no GPIO. There,
`new Gpio()` and `new Digital()` throw, and the static calls return false. An
app that wants to run on both should catch the error.

## Related packages

- `@geastack/engine` renders the element tree, `@geastack/host` supplies the
  platform services, `@geastack/elements` adds the non-intrinsic elements.
- `@geastack/geatsc-plugin-gea` is the `geatsc` backend the build driver loads.
- `@geastack/compiler` is `geatsc` itself.

## License

Apache-2.0. See `LICENSE`.
