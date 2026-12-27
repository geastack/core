# @geastack/host

Platform service sources for GeaStack native targets: the C++ host layer
between the framework runtime and the device. It defines the host contract
(display, touch and input, timers, storage, networking, audio, camera, media,
images, memory, clock, battery, window, notifications) and ships portable
implementations of the services a platform can share, plus the cross-cutting
runtime services such as diagnostics, app state and display mirroring.

```sh
npm install @geastack/host
```

## How it is used

A target build does not list these sources by hand. It points
`@geastack/core`'s source manifest at this package and receives the sources and
include roots for the platform being built. A new target implements the host
headers it cannot satisfy with the portable sources.

There is no JavaScript entry point; the package exists to be compiled.

On ESP32 the native WebSocket client applies the connection headers passed to
the `@geastack/core` WebSocket constructor (since host 0.1.16 and core 0.1.41).
Headers are applied to both the ESP-IDF WebSocket client and its owned
transport, so bearer authentication works on the actual HTTP upgrade request.
Connections opened with only a URL and subprotocol keep their defaults.
Every native transport (ESP-IDF, libcurl, NSURLSession) sends a `Uint8Array`
as a binary frame.

Apple builds also compile the Objective-C++ backends listed by the source
manifest's `objcxxSources()`: the CoreBluetooth GATT central
(`host/bluetooth_central_apple.mm`), the Security.framework random source and
P-256 (`host/crypto_apple.mm`), the AudioToolbox Opus decoder (`host/opus_apple.mm`),
the app data directory (`host/files_apple.mm`), macOS menus
(`host/menu_apple.mm`) and macOS menu bar mode (`host/menu_bar_apple.mm`).
Each links its system framework through a Mach-O linker option, so targets
need no framework list. Other hosts fall back to the weak defaults in
`host/crypto.cpp`, `host/opus.cpp`, `host/files.cpp`, `host/menu.cpp` and
`host/menu_bar.cpp`.

`Cryptography`'s AES-GCM is BearSSL's (`vendor/bearssl`, unmodified, compiled
through `host/crypto_bearssl.c`) on every host but ESP-IDF. There
`host/crypto.cpp` takes AES-GCM and P-256 from mbedTLS's PSA Crypto API when the
component that compiles it requires `mbedtls`, itself or through `esp-tls`.
Without `mbedtls`, AES-GCM is BearSSL's there too and P-256 is unsupported. The
random source is the hardware's in both cases.

`Menu` (`host/menu.h`) is the flat handle API under the TS `Menu` and
`MenuItem` classes: `create`, `item(label, key, modifiers, role, onClick)`,
`separator`, `append`, `clear`, the item setters, `setSubmenu` and `release`.
On macOS each menu is an NSMenu and each item an NSMenuItem; a click queues
the item's handle and `menu::runCallbacks()`, pumped by `Application::frame`
next to the GPIO callbacks, runs its `onClick` on the next frame. Handles are
never reused, so a click for a released item is dropped.
`MenuBar.setMenu(handle)` (-1 for the built-in Quit menu) picks the status
item's right-click menu.

## License

Apache-2.0. See `LICENSE`.
