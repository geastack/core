# Compiled Lottie format, version 1

`packages/core/scripts/lottie-compile.mjs` turns a Lottie JSON file into this binary at build time. The device reads it in place from flash (`packages/engine/lottie_program.h`); in the browser `<gea-lottie>` (`packages/core/runtime/lottie-web.ts`) reads the same bytes with a `DataView` and draws them on a 2D canvas. No Lottie runtime ships to either.

Every frame is self-contained: drawing frame N needs nothing from frame N-1.

## Layout

All numbers are little-endian. Every section and every frame record starts on a 4-byte boundary. Offsets count from the start of the file.

### Header (48 bytes)

| Offset | Type | Field |
|---|---|---|
| 0 | u32 | magic `0x544F4C47` (`"GLOT"`) |
| 4 | u16 | version, `1` |
| 6 | u16 | frame count |
| 8 | f32 | frames per second |
| 12 | u16 | width (composition units) |
| 14 | u16 | height |
| 16 | u16 | path count |
| 18 | u16 | paint count |
| 20 | u16 | matrix count |
| 22 | u16 | marker count |
| 24 | u32 | paths offset |
| 28 | u32 | paints offset |
| 32 | u32 | matrices offset |
| 36 | u32 | frames offset |
| 40 | u32 | markers offset |
| 44 | u32 | file size |

### Paths

`u32[pathCount]` offsets, then one record per path:

| Type | Field |
|---|---|
| u16 | command count |
| u16 | point count |
| u8[commandCount] | commands: `0` move, `1` line, `2` cubic, `3` close |
| pad | to 4 bytes |
| f32[pointCount × 2] | points x, y in path space: move and line take 1 point, cubic takes 3 |

### Paints (16 bytes each)

| Offset | Type | Field |
|---|---|---|
| 0 | u8 | kind: `0` fill, `1` stroke |
| 1 | u8 | fill: rule `0` nonzero, `1` evenodd. Stroke: cap `0` butt, `1` round, `2` square |
| 2 | u8 | stroke join: `0` miter, `1` round, `2` bevel (0 for fills) |
| 3 | u8 | reserved, 0 |
| 4 | u8[4] | colour r, g, b, a (straight alpha) |
| 8 | f32 | stroke width in path space (0 for fills) |
| 12 | f32 | miter limit (0 for fills) |

### Matrices (24 bytes each)

`f32 a, b, c, d, e, f`, the canvas `setTransform` order: `x' = a·x + c·y + e`, `y' = b·x + d·y + f`. They map path space to composition space.

### Frames

`u32[frameCount]` offsets, then one record per frame:

| Type | Field |
|---|---|
| u16 | op count, or `0xFFFF` when the frame is identical to the previous one (no box, no ops follow) |
| u16 | `0xFFFF` frames: the index of the earlier frame drawn instead, never itself `0xFFFF`. Otherwise 0 |
| i16[4] | dirty box x0, y0, x1, y1 in composition units, x1/y1 exclusive; all 0 when the frame is empty |
| op[opCount] | 8 bytes each: u16 path, u16 paint, u16 matrix, u8 alpha (0–255), u8 reserved |

An op's alpha multiplies the paint colour's alpha. Ops draw in order, source-over.

### Markers (32 bytes each)

| Type | Field |
|---|---|
| u16 | first frame |
| u16 | end frame (exclusive), like lottie-web segments |
| char[28] | name, NUL-terminated, UTF-8 |

A name longer than 27 bytes fails the build: `seek(name)` compares whole names, so a shortened one could never match.

## `<lottie>` element attributes

`<Lottie>` exists only at build time. The rewrite in `packages/core/scripts/gea-vite-lottie-plugin.mjs` turns it into an element with these attributes (`lottieRef` becomes `ref`, subscriptions become `on<name>` handlers):

- native builds: `<lottie>`, the engine element (`packages/engine/ui/lottie_element.cpp`);
- web builds: `<gea-lottie>`, a custom element registered by `@geastack/core/runtime/lottie-web`, which the rewrite imports. The simulator's DOM build applies the rewrite through the compat transform and writes each program in place as a data URL; a Vite build with the plugin emits it as a hashed `.bin` asset.

Both draw inside the element's content box, scaled to fit and centred; with no CSS size the content box is the composition's size.

| Attribute | Values |
|---|---|
| `src` | asset path of the compiled file (rewritten by the build, `?lottie`) |
| `autoplay` | boolean |
| `loop` | `true`, `false`, or a number of repeats after the first play (lottie-web: `loop={2}` plays three times) |
| `speed` | number, default 1 |
| `direction` | `forward` or `reverse` |
| `segment-from`, `segment-to` | frame numbers, end exclusive like lottie-web's `playSegments`; absent means the whole animation |

## Playback rules (same on device and web, taken from lottie-web)

- A segment `[a, b]` plays frames `a` to `b - 1`; markers are `[tm, tm + dr]` segments.
- A negative speed plays backward, as `direction="reverse"` does; both together play forward. Turning around keeps the frame on screen.
- `seek(frame)` stops playback; the frame counts from the start of the current segment. `seek({ seconds })` and `seek(markerName)` do the same.
- `playSegments(s, { queue: true })` starts at once when nothing is playing.
- `marker` fires when playback enters a marker's range.
- `complete` fires once when the last play ends; `loopCompleted` after each play that repeats.

## What v1 refuses

The compiler fails the build, naming the layer, for masks, mattes, gradients, image layers, text layers, expressions and any canvas call outside fill and stroke of paths.
