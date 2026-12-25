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
(`host/bluetooth_central_apple.mm`), Security.framework P-256
(`host/crypto_apple.mm`), the AudioToolbox Opus decoder (`host/opus_apple.mm`),
the app data directory (`host/files_apple.mm`), macOS menus
(`host/menu_apple.mm`) and macOS menu bar mode (`host/menu_bar_apple.mm`).
Each links its system framework through a Mach-O linker option, so targets
need no framework list. Other hosts fall back to the weak defaults in
`host/crypto.cpp`, `host/opus.cpp`, `host/files.cpp`, `host/menu.cpp` and
`host/menu_bar.cpp`.

`MediaRecorder` (`host/media.h`) records the PCM a platform's capture pushes
into a track with `media::track_inject_pcm`. With a path, or without a
timeslice, it writes a WAV file as it records. `start(timeslice)` on a
recorder without a path keeps the recording in memory instead: the capture
thread copies samples into timeslice-sized chunks (in PSRAM on a board that has
it) and queues one delivery on the thread that created the recorder, which
hands each full chunk to `ondataavailable`. Capture never waits for the app.
Up to `media::kRecorderBacklogBytes` (1 MiB) of chunks wait for it; past that
the recorder drops samples, counts them (`droppedSamples`) and reports each
gap to `onerror` just before the chunk that follows it. A recorder's handlers
live in a table keyed by its handle, so every copy of a recorder value sees
them.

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
