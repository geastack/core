# @geastack/engine

The GeaStack rendering engine: the intrinsic JSX primitives an app builds its UI
from, and the C++ that lays them out, styles them and paints them on a native
target. It covers the document tree and layout, style resolution and CSS
animation, text and image rendering, canvas 2D, scrolling, the virtual keyboard
and input routing.

```sh
npm install @geastack/engine
```

```tsx
import { View, Text, Image, Button } from '@geastack/engine'

export default () => (
  <View style={{ padding: 16 }}>
    <Text>Hello</Text>
  </View>
)
```

The component prop types live in `@geastack/core`. The C++ sources are
compiled into a target through `@geastack/core`'s source manifest. Vendored
third-party code is listed in the repository's `THIRD_PARTY.md`.

## Renderer cache reachability

ESP32 app builds derive renderer cache storage from the Gea compiler plugin's
source analysis. Circle operations, CSS transforms, linear gradients and radial
gradients each retain their own caches only when used. A video canvas that calls
`clearRect` and `drawImage`, for example, does not reserve circle tables. Ordinary
rounded corners continue to render without them.

The analysis follows source imports, imported CSS and CSS `@import`, JSX style
objects, style assignments and DOM style setters. Unknown styles or opaque
imports conservatively retain the corresponding features. The CLI passes the
result to both the app and the shared engine; no per-app switches are needed.
Position storage is selected independently for each physical edge and for
pixel versus percentage offsets. Unknown/logical insets retain every possible
edge. Native inputs and lists retain the edges they can mutate. The selected
fields remain embedded, aligned members; selection happens at compile time,
with no runtime accessor or extra pointer load. Cached style operations also
omit transform payloads when transforms are absent.

Text and border alpha bytes are omitted only when the complete source graph
proves every reachable color opaque. Literal CSS, custom-color definitions,
immutable local bindings and bounded palette/getter values participate in that
build-time proof. Unknown receivers, writes, escaping objects, palette mutation,
reflection, and native controls retain storage. Background alpha is independent.
The retained values stay inline; omitted fields read as the constant 255.
Node records reuse tail padding while preserving member assignment and reset
semantics, without a pointer lookup or packed-field decoding.

CSS animation support is likewise derived from whole-source reachability.
Animation/transition declarations, keyframes, `data-anim`, imperative animation
APIs and opaque styles/native UI calls retain it. Animation-free apps omit the
compiled animation handle in each CSS rule, active-list storage, priming and
per-frame animation polling. `requestAnimationFrame` is independent and remains
available. Older analysis versions retain the full animation engine; application
defines cannot override the proof. Enabled animation and frame-scheduling tests
run alongside the pruned geometry/pixel checks.

Generated `::before`/`::after` node support is also automatic. Literal selectors,
`content` writes and opaque CSS/native mutation retain it; older analyzers keep
support by default. First-line and animation buckets remain independent. Absent
families reserve no rule-plan buckets or cached bucket counters. CSS resets copy
an immutable default style directly, without constructing a temporary Node or
initializing unrelated text, links, layout and render state.

Cache-size definitions affect only retained features. Older analyzers and native
builds without feature analysis keep the full engine defaults.

Pruned caches have no persistent storage. The engine retains uncached rendering
paths for native or dynamically supplied instructions, preserving pixels and hit
testing even when such instructions are absent from the source analysis.
`packages/core/test/run-renderer-features.sh` compares enabled/pruned rendering
and verifies that pruned cache storage symbols are absent from the binary.

## Image storage and rendering

Use `ImageStore::source(id)` for drawing. Keep an `ImageReference` while a
recorded command holds the view. Read a scanline with `source.row(y, width)`
before the inner pixel loop. Only pass `source.pixels` to a hardware blitter
when it is non-null. Requesting `currentPixels` on a paged image can require a
second, contiguous copy.

On ESP32-S3, the streaming PNG and baseline JPEG decoders first try contiguous
storage. If a pixel or alpha plane cannot be allocated, rendering retries with
whole-row pages of up to 64 KiB. Failed page allocations halve the row count.
Raw pointer requests still require a contiguous buffer. The renderer sees the image only after all pages decode.
The row index costs eight bytes per scanline on this target. Accelerated JPEG
decoding keeps its direct output when the allocation succeeds.

From the repository root, `GEA_IMAGE_BENCH=1 bash packages/core/test/run-image-lifetime.sh`
compares flat and paged output and reports median host CPU time per draw.
These timings exclude decoding and display transfer.

### Decoded still cache

On ESP, deferred images keep their decoded pixels across frames. Before a
deferred decode, Engine budgets for the incoming native pixels and potential
alpha plane plus 768 KiB of free PSRAM. It checks again at the frame boundary.
When less than 1.5 MiB would remain, Engine also checks for a contiguous
512 KiB block to accommodate linear buffers such as canvas pixels. A healthy
block measurement can be reused for 15 frames if free space is unchanged.
Engine releases the longest-idle eligible image of at least 64 KiB first
and rechecks the heap after each release. Smaller images are reclaimed only
if the total reserve is still low. The reserve is a target. Live images cannot be
evicted, and unrelated allocations can consume memory between checks.

Only images that can be reconstructed from their encoded bytes are eligible.
References and pixel reads in the current frame protect both linear and paged
images. Eviction releases scaled variants along with the base image. A later
draw decodes it again. Disposing an image still releases it normally.

### Image counters

On ESP firmware with device control, run `gea devctl imagestats --board <alias>`
before and after the operation. Read deltas between idle samples. Counters are
global since boot and wrap at 32 bits. Cache hits do not count as decodes.

- `flat` and `paged` count successful still decodes by output layout. `retries`
  counts attempts to switch to pages, including attempts that fail. `failed`
  counts unsuccessful still decodes and `evicted` counts idle releases.
- `decode_us` includes allocation and retries. `allocs` and `alloc_us` cover
  ImageMemory allocation calls, including failed requests and scratch buffers.
  These totals overlap and should not be added together.
- `large` and `large_us` count and time successful decodes with a native pixel
  plane of at least 128 KiB. `last_bytes`, `last_us` and `last_end_us` describe
  the latest such decode, with its end timestamp on the device clock.

## Native JPEG decoding

ESP targets that link Espressif's `esp_new_jpeg` component automatically use it
when its `esp_jpeg_dec.h` header is visible and the target stores RGB565 pixels.
The decoder writes directly to the aligned image buffer in the target's byte
order, preserving source dimensions. It does not allocate an intermediate RGBA
frame. Unsupported images fall back to the ESP32-S3 ROM decoder, then stb.
Targets without the component retain their existing decoder fallback.

The S3 ROM path also preserves full colour and source dimensions, converting
individual RGB888 MCU blocks into the final native image with an 8 KiB workspace.
`packages/core/test/run-native-jpeg.sh` checks the backend API contracts, native
pixels, byte order, cleanup and fallback using host mocks. Actual codec speed
and output must be checked on hardware. With `GEA_EMBEDDED_PERF=1`, the optional
Espressif backend reports its result and duration on the first and every tenth
decode.

## License

Apache-2.0. See `LICENSE`.
