# Lottie vector animation format

Apps import Lottie JSON through `<Lottie src>`. Core's Vite plugin reads the JSON at build time and emits one GLOT binary per animation. The native player reads the binary directly from flash. The browser builds an inline SVG and updates its path attributes. Both players keep the original timing, markers and playback controls.

## Version 2

The importer in [lottie-compile.mjs](../packages/core/scripts/lottie-compile.mjs) converts vector shapes to SVG path commands and keeps the animation as keyframes. A longer hold costs no additional space. The native player samples keyframes with the engine's CSS cubic Bézier implementation and uses its SVG transforms, stroke builder and rasterizer. The browser uses SVG path length and dash attributes for trim paths. The native player trims flattened contours by length. Native dirty bounds enclose the transformed control points plus stroke reach, so a partially drawn stroke may invalidate more pixels than it paints.

The build runs in process without browser globals. Only Core's reference and DOM tests need `lottie-web` and `jsdom`. The app and its build do not require either package. Deploy the new engine with the new importer. Older engines only understand version 1. Both updated players still read version 1.

### Playback timing

Version 2 samples continuous keyframes at each display tick for assets authored at 30 fps or above. Lower rates, including 29.97 fps, retain their authored steps. Playback speed does not affect this threshold. A 30 fps composition on a 60 Hz display can draw a pose halfway between authored frames without changing its duration. Slower devices sample the current playback time on the next tick. Holds remain discrete, and the final pose stays inside its segment. Frame events, markers and seeks use the original frame numbers. Version 1 has no interpolatable tracks and plays at its authored cadence.

### Binary layout

Numbers are little-endian. The 48-byte header keeps the magic, timing, size, marker fields and file length from version 1. Offsets 16, 18 and 20 hold the counts of paths, scalar tracks and painted shapes. Offsets 24, 28, 32, 36 and 40 point to paths, tracks, transforms, painted shapes and markers respectively. Offsets are absolute byte positions. All sections and variable records start on four-byte boundaries.

- **Visibility index** (optional) starts at byte 48 when the path offset exceeds 48. Each consecutive group of eight painted shapes, including the final partial group, has a pair of u16 values giving the earliest start and latest exclusive end. The importer omits the index when every group spans the full animation. The native player checks that each interval covers its shapes before skipping any groups.
- **Paths** begin with an array of u32 offsets. Bit 0 of each path offset flags literal coordinates. Clear it to obtain the aligned byte position. Each record holds u16 command and point counts, one byte per command (M, L, C, Z as in version 1), alignment padding and pairs of coordinates. A flagged path stores two f32 values per point, ready to read directly from the asset. Other paths use two u16 track indices per point for morphs and earlier version 2 assets.
- **Tracks** begin with an array of u32 offsets. Each record starts with a u32 key count. Zero stores one f32 constant. Otherwise each key is six f32 values giving frame time, value and the outgoing segment's cubic easing controls x1, y1, x2, y2. A negative x1 means hold. Before the first and after the last key, the nearest endpoint applies.
- **Transforms** use ten u16 fields. The parent is an earlier transform index or 65535 for no parent. Eight track references give translation x/y, anchor x/y, scale x/y in percent, rotation in degrees and opacity in percent. The final field is reserved.
- **Painted shapes** use sixteen u16 fields. The first seven are path index, transform index, first frame, exclusive end frame, paint kind, fill rule or line cap, and join. The last nine reference tracks for miter limit, red, green, blue, opacity, stroke width, trim start, trim end and trim offset. Color components range from zero to one. Opacity and trim endpoints use percentages. Offset uses degrees. Shapes paint in file order.
- **Markers** use the version 1 layout below.

### Native playback

[The native player](../packages/engine/lottie_player.cpp) samples animation tracks and sends move, line, cubic and close commands to the SVG path builder. [The SVG scene renderer](../packages/engine/ui/svg_scene.h) builds and paints the same scene items for compiled paths and inline SVG. No XML or tree nodes are generated for individual animation paths.

Each player prepares the visible shapes once per animation frame. Damage calculation and drawing share that pose. Fixed paths retain a local bounding box, and the player reads their points directly from the asset. Animated paths evaluate their coordinates at the requested frame. A bounded cache shares identical Bézier solves across tracks. If the device cannot allocate this cache, playback can evaluate the scene directly. The player compares paint operations in order as it replaces the previous pose. Damage includes the old and new bounds of changed operations, including removed shapes. Morphs always contribute damage. The display workers read the prepared pose and keep separate raster scratch buffers. Workers skip paths outside the repaint rectangle and replay overlapping layers in their original order. Raster strips stay aligned to the full shape so antialiased edges match a full redraw. On multicore FreeRTOS builds with the SVG worker and unpacked pixels, a prepared animation can use the SVG worker for regions at least 96 rows tall and 48,000 pixels in area. The two cores paint disjoint rows with independent clip state and scratch storage. The next split adapts to the time taken by each band. Small updates, existing parallel display replays and unavailable workers use the inline path. On ESP targets the player also stays inline below 16 KiB of free internal byte-addressable memory or 96 KiB of total free byte-addressable memory. These thresholds are checked before either band draws. They are estimates based on the CoreP4X promo, where the additional scratch and worker cost about 12 KiB of internal memory and 66 KiB of PSRAM. Actual costs depend on path complexity.

The native player reuses up to 16 local transforms during each frame without changing the order of matrix multiplication. Each SVG paint worker shares a single transient edge buffer between fills and strokes for animation draws. It retains capacity for reuse without keeping a geometry cache per player.

### Supported input

The importer handles 2D shape layers, nested groups, parent transforms, simple precompositions, paths, ellipses, rounded rectangles, straight-edged stars and polygons, solid fills, strokes and single-path stroke trims. It supports linear, cubic and hold keyframes. Shape morphs need matching vertex counts and closure.

This is a subset of Lottie. Unsupported features include masks, mattes, gradients, images, text, expressions, 3D layers, spatial tangents, skew, time remapping, dashed strokes, trimmed fills and rounded stars. Precompositions do not create an additional clip. Paint groups that rely on compound path winding and nonuniformly scaled strokes may render differently. Test assets against the reference renderer when extending the importer.

## Version 1 (legacy)

Version 1 stores each frame as drawing commands. The updated players interpret these assets without the original JSON.

### Legacy layout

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

## What the legacy importer refused

The old compiler failed the build, naming the layer, for masks, mattes, gradients, image layers, text layers, expressions and any canvas call outside fill and stroke of paths.
