/// <reference path="./embedded-i2c.d.ts" />
/// <reference path="./css.d.ts" />

export type * from './workers'
export type * from './audio-worklet'
/** Gea-only hardware output cancellation; call from an AudioWorklet message handler. */
export declare function flushAudioWorkletOutput(): void
export type * from './typed-arrays'
import type { AudioContextOptions, AudioWorklet, MediaStreamAudioSourceNode } from './audio-worklet'
export type * from './audio-worklet'

// Opt-in native 64-bit integer. Structurally a `number` (assign/read without
// casts), but where a binding, parameter, field, or return is annotated `int`,
// geatsc lowers it to a C++ `long long` and emits exact integer arithmetic
// instead of `double` — avoiding software-emulated double math on FPU-less
// targets (ESP32-S3/P4) and the 2^53 double-faithfulness analysis. The caller
// takes responsibility for 64-bit (wrapping) integer semantics. Declared GLOBAL
// (like GeaEmbeddedImage) so it needs no import — a type-only import is dropped
// by the gea source transform, leaving `: int` unresolved (it would box).
declare const __gea_int_brand: unique symbol
declare global {
  type int = number & { readonly [__gea_int_brand]?: never }
  type i64 = number & { readonly [__gea_int_brand]?: never }
  type int64 = number & { readonly [__gea_int_brand]?: never }
}

// Opt-in native 32-bit integer: `int` at the width of a 32-bit core, held in an
// `int32_t`. On an ESP32-S3 a 64-bit `int` sum is two instructions and its
// quotient a library call; an `i32` one is a single instruction. Arithmetic
// wraps at 32 bits, `/` landing in an `i32` truncates, and a Number stored into
// one converts by ToInt32 (truncate, wrap, NaN -> 0). Under Node it is a number.
declare const __gea_i32_brand: unique symbol
declare global {
  type i32 = number & { readonly [__gea_i32_brand]?: never }
  type int32 = number & { readonly [__gea_i32_brand]?: never }
}

declare const __gea_fixed_brand: unique symbol
declare global {
  /** Signed Q format. Immutable locals quantize once on initialization.
   * Nearest, ties toward positive infinity, then wrap to 32 bits. */
  type fixed<Width extends 32, Fraction extends number> = number & {
    readonly [__gea_fixed_brand]?: readonly ['gea.fixed.v1', Width, Fraction]
  }
}

// Opt-in single-precision float. Structurally a `number` (assign/read without
// casts), but where a binding, parameter, field, or return is annotated `f32`,
// geatsc lowers it to `gea_f32` (a `float`) and computes on the hardware FPU
// instead of software-emulated `double`. ALWAYS single-precision on every
// target (portable, predictable rounding). Branded (`number & {…}`) so the
// checker keeps it distinct — a plain `type f32 = number` loses its alias
// symbol. Declared GLOBAL (like `int`) so it needs no import.
declare const __gea_f32_brand: unique symbol
declare global {
  type f32 = number & { readonly [__gea_f32_brand]?: never }
  type float32 = number & { readonly [__gea_f32_brand]?: never }

  interface ImportMetaEnv {
    readonly [key: string]: string
  }

  interface ImportMeta {
    readonly env: ImportMetaEnv
  }
}

declare const geaJsxElementBrand: unique symbol

export interface GeaJsxElement {
  readonly [geaJsxElementBrand]: true
}

export interface GeaJsxElementChildrenAttribute {
  children: {}
}

export interface GeaIntrinsicElements {
  body: NativeViewProps
  canvas: CanvasProps
  camera: CameraProps
  lottie: NativeLottieProps
  div: NativeViewProps
  span: TextProps
  // The inline-level tags `LayoutNodePass`/`isInlineLevelTag` (engine/ui/layout.cpp)
  // already classifies. They are ordinary view nodes that the layout flows in a
  // row rather than a column; leaving them undeclared did not stop them
  // rendering, it only made every use of one a checker error.
  a: TextProps
  b: TextProps
  i: TextProps
  em: TextProps
  strong: TextProps
  small: TextProps
  label: TextProps
  code: TextProps
  u: TextProps
  sub: TextProps
  sup: TextProps
  mark: TextProps
  p: NativeViewProps
  h1: NativeViewProps
  h2: NativeViewProps
  h3: NativeViewProps
  h4: NativeViewProps
  h5: NativeViewProps
  h6: NativeViewProps
  aside: NativeViewProps
  header: NativeViewProps
  footer: NativeViewProps
  main: NativeViewProps
  nav: NativeViewProps
  section: NativeViewProps
  article: NativeViewProps
  table: NativeViewProps
  thead: NativeViewProps
  tbody: NativeViewProps
  tfoot: NativeViewProps
  tr: NativeViewProps
  th: TableCellProps
  td: TableCellProps
  audio: AudioProps
  video: VideoProps
  button: NativeButtonProps
  img: ImageProps
  input: NativeInputElementProps
  textarea: NativeTextAreaElementProps
  select: NativeSelectProps
  option: NativeOptionProps
  stepper: NativeStepperProps
  progress: NativeProgressProps
  'virtual-list': NativeVirtualListProps
  window: NativeWindowProps
  // The macOS native shell (macos_native_shell.mm): `<glass-split>` as the
  // window's root (or a `<window>`'s child) becomes an NSSplitViewController
  // with a unified NSToolbar. Elsewhere they are plain containers.
  'glass-split': NativeShellProps
  'glass-pane': NativeShellProps
  toolbar: NativeShellProps
  'toolbar-item': NativeShellProps
  'toolbar-space': NativeShellProps
  'toolbar-search': NativeShellProps
  // A text field in the middle of a window's toolbar: it sets its own `value`,
  // fires `onInput` as the user types and `onKeyDown` (keyCode 13) on Return.
  'toolbar-field': NativeShellProps & { value?: string; placeholder?: string }
  // A window toolbar's tab strip and text field in one: each `<toolbar-tab>` is a
  // pill and the selected one (`data-active="true"`) holds the field.
  'toolbar-tabs': NativeShellProps & { value?: string; placeholder?: string }
  'toolbar-tab': NativeShellProps
  'toolbar-tab-close': NativeShellProps
  // A fixed space in a window toolbar: the buttons either side sit on separate glass.
  'toolbar-gap': NativeShellProps
  // An SF Symbol (`data-symbol="play.fill"`) tinted by the CSS color; on macOS an NSImageView.
  symbol: NativeShellProps | SvgRootProps
  // The system's glass material behind its children; on macOS 26 an
  // NSGlassEffectView (Liquid Glass) whose corner radius is the CSS border-radius.
  glass: NativeShellProps
  // Inline SVG (engine/ui/svg_element.h): every element is a real node, styled
  // by class and inline style and hit-tested by its geometry.
  svg: SvgRootProps
  g: SvgGroupProps
  path: SvgPathProps
  polyline: SvgPolyProps
  polygon: SvgPolyProps
  line: SvgLineProps
  circle: SvgCircleProps
  ellipse: SvgEllipseProps
  rect: SvgRectProps
  text: SvgTextProps
  defs: SvgGroupProps
  use: SvgReferenceProps
  image: SvgReferenceProps
  foreignObject: SvgRectProps
  clipPath: SvgGroupProps & { clipPathUnits?: SvgUnits }
  mask: SvgRectProps & { maskUnits?: SvgUnits; maskContentUnits?: SvgUnits; 'mask-type'?: 'alpha' | 'luminance' }
  marker: SvgRootProps & {
    markerUnits?: 'userSpaceOnUse' | 'strokeWidth'
    markerWidth?: SvgNumber
    markerHeight?: SvgNumber
    refX?: SvgNumber
    refY?: SvgNumber
    orient?: SvgNumber
  }
  pattern: SvgRootProps & SvgRectProps & {
    patternUnits?: SvgUnits
    patternContentUnits?: SvgUnits
    patternTransform?: string
  }
  radialGradient: SvgCircleProps & {
    gradientUnits?: SvgUnits
    gradientTransform?: string
    spreadMethod?: 'pad' | 'repeat' | 'reflect'
    href?: string
  }
  filter: SvgRectProps & { 'color-interpolation-filters'?: 'sRGB' | 'linearRGB' }
  feMerge: SvgFilterProps
  feMergeNode: SvgFilterProps
  feBlend: SvgFilterProps & { mode?: 'normal' | 'multiply' | 'screen' | 'darken' | 'lighten' }
  feComposite: SvgFilterProps & { operator?: 'over' | 'in' | 'out' | 'atop' | 'xor' }
  feFlood: SvgFilterProps & { 'flood-color'?: string; 'flood-opacity'?: SvgNumber }
  feGaussianBlur: SvgFilterProps & { stdDeviation?: SvgNumber }
  feOffset: SvgOffsetProps
  feDropShadow: SvgOffsetProps & { stdDeviation?: SvgNumber; 'flood-color'?: string; 'flood-opacity'?: SvgNumber }
  feColorMatrix: SvgFilterProps & { type?: 'matrix'; values?: string }
  linearGradient: SvgLinearGradientProps
  stop: SvgStopProps
  title: SvgGroupProps
  desc: SvgGroupProps
}

export interface WindowEventListenerOptions {
  capture?: boolean
  once?: boolean
}
export interface GeaWindowEventMap extends GeaEventMap {
  blur: Event
  resize: Event
}
/** Native app-window event authority. No global input posting or browser Window privileges. */
export interface GeaMediaQueryMatch {
  readonly matches: boolean
}

export interface GeaDocumentSelection {
  /** @gea-host-read-ordinary-or-null */
  readonly anchorNode: Node | null
  readonly anchorOffset: number
  /** @gea-host-read-ordinary-or-null */
  readonly focusNode: Node | null
  readonly focusOffset: number
  /** The native selection holds zero or one live range. */
  readonly rangeCount: number
  /** Browser Range mutation operations are not available on the native selection facade. */
  readonly extend?: undefined
  readonly addRange?: undefined
  selectAllChildren(node: Node): void
  removeAllRanges(): void
}

export interface GeaHTMLIFrameElementInterface {
  [Symbol.hasInstance](value: unknown): boolean
}

export interface GeaHTMLInputElementInterface {
  [Symbol.hasInstance](value: unknown): boolean
}

export interface GeaHTMLTextAreaElementInterface {
  [Symbol.hasInstance](value: unknown): boolean
}

export interface GeaHTMLCanvasElementInterface {
  [Symbol.hasInstance](value: unknown): boolean
}

export interface GeaWindow {
  /** @gea-host-call-ordinary-or-null */
  getSelection(this: GeaWindow): GeaDocumentSelection
  /** The native window does not provide the browser ErrorEvent constructor. */
  readonly ErrorEvent?: undefined
  readonly AnimationEvent?: undefined
  readonly TransitionEvent?: undefined
  readonly HTMLIFrameElement: GeaHTMLIFrameElementInterface
  readonly HTMLInputElement: GeaHTMLInputElementInterface
  readonly HTMLTextAreaElement: GeaHTMLTextAreaElementInterface
  readonly HTMLCanvasElement: GeaHTMLCanvasElementInterface
  readonly attachEvent?: undefined
  readonly detachEvent?: undefined
  readonly window: GeaWindow
  readonly document: Document
  /** @gea-host-inert-read */
  readonly event: Event | undefined
  /** The native host has no window-level legacy clipboard data. */
  readonly clipboardData?: never
  readonly innerWidth: number
  readonly innerHeight: number
  readonly scrollX: number
  readonly scrollY: number
  readonly devicePixelRatio: number
  scrollTo(this: GeaWindow, x: number, y: number): void
  setTimeout(callback: () => void, delayMs?: number): number
  setTimeout(callback: (value: undefined) => void, delayMs?: number): number
  clearTimeout(id?: number): void
  setInterval(callback: () => void, delayMs?: number): number
  clearInterval(id?: number): void
  requestAnimationFrame(callback: (timestampMs: int) => void): number
  addEventListener<K extends keyof GeaWindowEventMap>(type: K, listener: (event: GeaWindowEventMap[K]) => void, options?: boolean | WindowEventListenerOptions): void
  removeEventListener<K extends keyof GeaWindowEventMap>(type: K, listener: (event: GeaWindowEventMap[K]) => void, options?: boolean | WindowEventListenerOptions): void
  /** Listener objects are rejected by the native host with TypeError. */
  addEventListener<T extends object>(type: string, listener: T & (T extends (...args: never[]) => unknown ? never : unknown), options?: boolean | object): void
  /** Removing an unsupported listener object has no effect. */
  removeEventListener<T extends object>(type: string, listener: T & (T extends (...args: never[]) => unknown ? never : unknown), options?: boolean | object): void
}

declare global {
  // `const`: the compiler binds a host global only where the program cannot reassign it.
  const document: Document
  const window: GeaWindow
  interface GeaResourceTiming {
    readonly transferSize: number
    readonly initiatorType: string
    readonly duration: number
    readonly startTime: number
    readonly responseEnd: number
  }
  interface GeaPerformance {
    /** @gea-host-inert */
    now(): number
    getEntriesByType(type: string): GeaResourceTiming[]
  }
  const performance: GeaPerformance
  /** Evaluate a media query against the current native document viewport.
   * @gea-host-no-property-writes */
  function matchMedia(query: string): GeaMediaQueryMatch
  /** Read the layout properties exposed by the native CSS engine.
   * @gea-host-no-property-writes
   * @gea-host-borrow-native-argument 0
   * @gea-host-ordinary-argument-no-publication 0 */
  function getComputedStyle(element: Element, pseudoElement?: string | null): NativeComputedStyle
  interface ErrorConstructor {
    /** Optional own property used by libraries that save and restore a stack formatter. */
    prepareStackTrace?: unknown
  }
  /** Current scale from CSS pixels to display pixels. */
  const devicePixelRatio: number
  interface CanvasPattern { setTransform(transform?: CanvasTransform): void }
  interface CanvasGradient {
    addColorStop(offset: number, color: string): void
  }
  class Path2D {
    constructor(path?: Path2D | string)
    addPath(path: Path2D, transform?: CanvasTransform): void
    arc(x: number, y: number, radius: number, startAngle: number, endAngle: number, counterclockwise?: boolean): void
    arcTo(x1: number, y1: number, x2: number, y2: number, radius: number): void
    ellipse(x: number, y: number, radiusX: number, radiusY: number, rotation: number, startAngle: number, endAngle: number, counterclockwise?: boolean): void
    roundRect(x: number, y: number, width: number, height: number, radii?: number | CanvasRadius | readonly (number | CanvasRadius)[]): void
    bezierCurveTo(cp1x: number, cp1y: number, cp2x: number, cp2y: number, x: number, y: number): void
    quadraticCurveTo(cpx: number, cpy: number, x: number, y: number): void
    moveTo(x: number, y: number): void
    lineTo(x: number, y: number): void
    rect(x: number, y: number, width: number, height: number): void
    closePath(): void
  }
  class DOMRect {
    /** @gea-host-fresh-ordinary-result */
    constructor(x?: number, y?: number, width?: number, height?: number)
    x: number
    y: number
    width: number
    height: number
    readonly top: number
    readonly right: number
    readonly bottom: number
    readonly left: number
  }

  namespace CSS {
    function escape(identifier: string): string
  }
  namespace Node {
    const DOCUMENT_POSITION_DISCONNECTED: number
    const DOCUMENT_POSITION_PRECEDING: number
    const DOCUMENT_POSITION_FOLLOWING: number
    const DOCUMENT_POSITION_CONTAINS: number
    const DOCUMENT_POSITION_CONTAINED_BY: number
    const DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC: number
  }

  /**
   * The engine's own console (`gea::host::console`), declared here because the
   * host is what backs it.
   *
   * Four example apps carried this same declaration in their own `env.d.ts` /
   * `css.d.ts`, each with the note that the name comes from gea's engine and
   * not from lib.dom -- which is exactly the argument for declaring it once, in
   * the file that speaks for the framework. A per-app copy also gives the global
   * an anonymous object type, so nothing can recognize it as the host path it
   * is, and a compiler with only that to go on emits a record global nothing
   * defines (`geatsc-plugin-gea/src/host-shims.ts`, the `console` row).
   *
   * `log` and `error` only, because those are the two functions the host
   * namespace actually defines. `warn`/`info`/`debug` would compile and then
   * fail to link, which is worse than not being declared.
   */
  interface Console {
    /** @gea-host-string-coercion-only */
    log(message: string): void
    /** @gea-host-string-coercion-only */
    error(message: string): void
    /** Written to stderr, as `error` is. @gea-host-string-coercion-only */
    warn(message: string): void
  }
  const console: Console

  // Retains the callback and runs it next frame, so it cannot be inert -- but it
  // writes no property on anything, which is all the argument stamp asks.
  // Native frames supply whole milliseconds; the request handle stays numeric.
  /** @gea-host-no-property-writes */
  function requestAnimationFrame(callback: (timestampMs: int) => void): number

  // Shares the native Promise-job FIFO; app replacement retires pending jobs.
  /**
   * @gea-host-no-property-writes
   * @gea-host-deferred-callback
   */
  function queueMicrotask(callback: () => void): void

  // Native one-shot / repeating timers (gea::host::setTimeout/setInterval,
  // engine/../host/include/host/timers.h), NOT Node's `NodeJS.Timeout` (there is
  // no `dom` or `node` lib here, so without this declaration a `setTimeout`
  // call has no ambient type at all). The native id is a plain numeric handle
  // (`double setTimeout(TimerCallback, double)`), so both the id and the delay
  // are `number`. The native scheduler supplies no positional timer arguments.
  /**
   * @gea-host-no-property-writes
   * @gea-host-deferred-callback
   */
  function setTimeout(callback: () => void, delayMs?: number): number
  /**
   * A single required callback slot receives undefined when no timer arguments are supplied.
   * @gea-host-no-property-writes
   * @gea-host-deferred-callback
   */
  function setTimeout(callback: (value: undefined) => void, delayMs?: number): number
  /** @gea-host-inert */
  function clearTimeout(id?: number): void
  /**
   * @gea-host-no-property-writes
   * @gea-host-deferred-callback
   */
  function setInterval(callback: () => void, delayMs?: number): number
  /** @gea-host-no-property-writes */
  function clearInterval(id?: number): void

  /**
   * A colour already in this board's NATIVE pixel format (RGB565 on the amoled,
   * RGBA8888 on an 8888 target) — what `rgb565()` returns. geatsc lowers it to
   * a tiny native-pixel marker. Unlike the `0xRRGGBBAA` number `rgb()` returns,
   * a `Rgb565` carries no 8-8-8-8 form, so the numeric canvas APIs draw it with
   * ZERO conversion (the colour was born native).
   */
  type Rgb565 = number & { readonly __geaRgb565: unique symbol }

  /**
   * Author a colour directly in this board's native pixel format. An ambient host
   * primitive (like `requestAnimationFrame`) — geatsc lowers it to the `constexpr
   * pixel::nativeColorValue(r,g,b)`, so a literal `rgb565(255,0,0)` folds to a
   * native pixel constant AT BUILD TIME (zero runtime cost) and a runtime call
   * runs the one conversion once at the call site. The result is a `Rgb565`
   * (native pixel), so it flows through `fillCircleRgb565`/`fillCirclesRgb565`/
   * `fillStyle` with no per-draw `0xRRGGBBAA -> native` re-pack. Prefer it over
   * `rgb()` for stored palettes drawn every frame (e.g.
   * `const COLORS: Rgb565[] = [rgb565(...), ...]`).
   */
  function rgb565(r: number, g: number, b: number): Rgb565

  /** Convert between standard RGB565 and the native order of an ImageData565. */
  function native565(word: number): i32
  function standard565(word: number): i32
  /** Convert two packed pixels without changing their order in a Uint32Array view. */
  function native565Pair(pair: number): i32
  function standard565Pair(pair: number): i32

  interface CanvasRenderingContext2D {
    drawImage(image: GeaEmbeddedImage, dx: number, dy: number): void
    drawImage(image: GeaEmbeddedImage, dx: number, dy: number, width: number, height: number): void
    drawImage(image: GeaCanvasElement, dx: number, dy: number): void
    drawImage(image: GeaCanvasElement, dx: number, dy: number, width: number, height: number): void
    drawImage(
      image: GeaCanvasElement,
      sx: number,
      sy: number,
      sw: number,
      sh: number,
      dx: number,
      dy: number,
      dw: number,
      dh: number,
    ): void
    // Draw an image masked to a circle inscribed in the destination box. Lets an
    // OPAQUE image (a JPEG, which has no alpha channel) render as a round tile
    // with no alpha plane: the blit skips the pixels outside the shape rather
    // than blending them. A square opaque tile would otherwise paint its
    // corners over whatever it overlaps.
    // Offset from fillText's y anchor to the vertical CENTRE of the text's ink.
    // fillText anchors the top of the line box, which carries ascender and
    // descender the glyphs do not fill, so subtracting half the font size sags.
    measureTextInkCenter(text: string): number
    // Clips every draw that follows to the rectangle (intersected with any clip
    // already pushed) until the matching popClip. flush() drops clips still pushed.
    // A draw under a clip never stands in for the display's backdrop prefill, so a
    // canvas repainted in clipped regions keeps exactly the pixels it left there.
    pushClip(x: number, y: number, width: number, height: number): void
    popClip(): void
    // A second copy of the canvas's pixels, for a picture drawn in layers:
    // storeBackground copies the rectangle (under any clip) into it, and
    // restoreBackground copies it back over the canvas, so a region can be
    // repainted from the layers below without redrawing them.
    storeBackground(x: number, y: number, width: number, height: number): void
    restoreBackground(x: number, y: number, width: number, height: number): void
    drawImageCircle(
      image: GeaEmbeddedImage,
      dx: number,
      dy: number,
      width: number,
      height: number,
    ): void
    drawImageRotated90CW(
      image: GeaEmbeddedImage,
      dx: number,
      dy: number,
      width: number,
      height: number,
    ): void
    drawImageTiledX(image: GeaEmbeddedImage, dx: number, dy: number, width: number): void
  }

  namespace JSX {
    interface Element extends GeaJsxElement {}
    interface ElementChildrenAttribute extends GeaJsxElementChildrenAttribute {}
    interface IntrinsicElements extends GeaIntrinsicElements {}
  }
}

export type StyleLength =
  | number
  | `${number}px`
  | `${number}%`
  | `${number}vw`
  | `${number}vh`
  | `${number}dvw`
  | `${number}dvh`
  | `calc(${string})`
  | `min(${string})`
  | `max(${string})`
  | `clamp(${string})`
export type StyleBox = StyleLength | string
export type StylePreferredSize =
  StyleLength | 'auto' | 'min-content' | 'max-content' | 'fit-content'
export type StyleOverflow = 'visible' | 'hidden' | 'clip' | 'scroll' | 'auto' | 'overlay'
export type ClassMap = Record<string, string | number | boolean | null | undefined>
export type ClassValue = string | ClassMap

export interface EmbeddedDefaults {
  mirror?: boolean
  wifi?: boolean
}

/** Initialize and advertise every BLEServer registered by the application. */
export function initBleServers(): void
/** Register a fully constructed BLEServer before calling initBleServers(). */
export function registerBleServer(server: BLEServer): void

export declare const defaults: EmbeddedDefaults

export interface TouchSample {
  touching: boolean
  x: number
  y: number
}

export interface TouchHost {
  read(): TouchSample
}

export declare const touch: TouchHost

export interface Style {
  [property: `--${string}`]: string | number | undefined
  font?: string
  display?: 'block' | 'flex' | 'grid' | 'none'
  visibility?: 'visible' | 'hidden' | 'collapse'
  flexDirection?: 'row' | 'column' | 'row-reverse' | 'column-reverse'
  flexWrap?: 'nowrap' | 'wrap' | 'wrap-reverse'
  flexFlow?: string
  boxSizing?: 'content-box' | 'border-box'
  float?: 'none' | 'left' | 'right'
  clear?: 'none' | 'left' | 'right' | 'both'
  writingMode?: 'horizontal-tb' | 'vertical-lr' | 'vertical-rl' | 'sideways-lr' | 'sideways-rl'
  direction?: 'ltr' | 'rtl'
  rowGap?: StyleLength
  columnGap?: StyleLength
  order?: number
  alignContent?: 'flex-start' | 'center' | 'flex-end' | 'stretch' | 'space-between' | 'space-around'
  justifyContent?: 'flex-start' | 'center' | 'flex-end' | 'space-between' | 'space-around'
  alignItems?: 'flex-start' | 'center' | 'flex-end' | 'stretch'
  alignSelf?: 'auto' | 'flex-start' | 'center' | 'flex-end' | 'stretch'
  gap?: StyleLength
  width?: StylePreferredSize
  height?: StylePreferredSize
  minWidth?: StyleLength
  minHeight?: StyleLength
  maxWidth?: StyleLength
  maxHeight?: StyleLength
  flex?: number
  padding?: StyleBox
  paddingTop?: StyleLength
  paddingRight?: StyleLength
  paddingBottom?: StyleLength
  paddingLeft?: StyleLength
  margin?: StyleBox
  marginTop?: StyleLength
  marginRight?: StyleLength
  marginBottom?: StyleLength
  marginLeft?: StyleLength
  position?: 'relative' | 'absolute'
  top?: StyleLength
  left?: StyleLength
  right?: StyleLength
  bottom?: StyleLength
  zIndex?: number
  backgroundColor?: string
  objectFit?: 'fill' | 'contain' | 'cover' | 'none' | 'scale-down'
  /** CSS image alignment on web; embedded image fitting currently centers the image. */
  objectPosition?: string
  color?: string
  opacity?: number
  /** SVG paint: a colour, `none` or `currentColor`. Applies to SVG shapes only. */
  fill?: string
  stroke?: string
  strokeWidth?: number | `${number}px`
  fillOpacity?: number
  strokeOpacity?: number
  strokeLinecap?: 'butt' | 'round' | 'square'
  strokeLinejoin?: 'miter' | 'round' | 'bevel'
  fillRule?: 'nonzero' | 'evenodd'
  pointerEvents?: 'auto' | 'none' | 'visiblePainted' | 'painted' | 'fill' | 'stroke' | 'all'
  blinkInterval?: number
  border?: string
  borderTop?: string
  borderRight?: string
  borderBottom?: string
  borderLeft?: string
  borderWidth?: StyleLength
  /** CSS initial value is `none`: a borderWidth without a drawing style takes no space and paints nothing. */
  borderStyle?: 'none' | 'hidden' | 'solid' | 'dashed' | 'dotted' | 'double' | 'groove' | 'ridge' | 'inset' | 'outset'
  borderColor?: string
  borderRadius?: StyleBox
  borderTopLeftRadius?: StyleLength
  borderTopRightRadius?: StyleLength
  borderBottomRightRadius?: StyleLength
  borderBottomLeftRadius?: StyleLength
  fontFamily?: string
  fontSize?: StyleLength
  textAlign?: 'left' | 'center' | 'right'
  whiteSpace?: 'normal' | 'nowrap' | 'pre' | 'pre-wrap' | 'pre-line' | 'break-spaces'
  overflow?: StyleOverflow | `${StyleOverflow} ${StyleOverflow}`
  overflowX?: StyleOverflow
  overflowY?: StyleOverflow
  transform?: string | number
  rotate?: string | number
  scale?: string | number
  translateX?: StyleLength
  translateY?: StyleLength
  transformOrigin?: string
  filter?: string
  boxShadow?: string
}

export interface DataAttributes {
  [name: `data-${string}`]: string | number | boolean | undefined
}

export interface Event {
  readonly defaultPrevented: boolean
  readonly eventPhase: number
  readonly bubbles: boolean
  readonly cancelable: boolean
  readonly type: string
  readonly target: EventTarget
  readonly currentTarget: EventTarget
  preventDefault(): void
  stopPropagation(): void
}

export interface EventTarget {
  /** @gea-host-no-property-writes */
  addEventListener<K extends keyof GeaEventMap>(
    type: K,
    listener: (event: GeaEventMap[K]) => void,
    options?: boolean | WindowEventListenerOptions,
  ): void
  /** @gea-host-no-property-writes */
  addEventListener(type: string, listener: (event: Event) => void, options?: boolean | WindowEventListenerOptions): void
  /** @gea-host-no-property-writes */
  removeEventListener<K extends keyof GeaEventMap>(
    type: K,
    listener: (event: GeaEventMap[K]) => void,
    options?: boolean | WindowEventListenerOptions,
  ): void
  /** @gea-host-no-property-writes */
  removeEventListener(type: string, listener: (event: Event) => void, options?: boolean | WindowEventListenerOptions): void
}

/** Live child collection; iterable and bracket protocols are not published yet. */
export interface NodeList {
  readonly length: number
  item(index: number): Node | null
}

/** Live view of matching elements in document tree order. */
export interface HTMLCollection {
  readonly length: number
  readonly [index: number]: Element | undefined
  item(index: number): Element | null
  namedItem(name: string): Element | null
}

export interface Node extends EventTarget {
  /** True only for a live allocation in the current mounted document subtree. */
  readonly isConnected: boolean
  /** @gea-host-inert-read */
  readonly nodeType: 1 | 3 | 8 | 11
  /** @gea-host-inert-read */
  readonly nodeName: string
  /**
   * @gea-host-inert-read
   * @gea-host-fixed-result-property
   */
  scrollLeft: number
  /**
   * @gea-host-inert-read
   * @gea-host-fixed-result-property
   */
  scrollTop: number
  /** HTML editing state reflected from the attribute; absent on non-HTML nodes. */
  readonly contentEditable?: string
  /**
   * Character data for text/comments, or the concatenated descendant text for elements and fragments.
   * @gea-host-inert-read
   * @gea-host-fixed-result-property
   */
  textContent: string
  /**
   * @gea-host-inert-read
   * @gea-host-fixed-result-property
   */
  readonly data: string | undefined
  /**
   * Character data for text and comment nodes. Other node kinds read as null.
   * @gea-host-inert-read
   * @gea-host-fixed-result-property
   */
  nodeValue: string | null
  /**
   * The native value attribute. A missing attribute reads as the empty string.
   * @gea-host-inert-read
   * @gea-host-fixed-result-property
   */
  value: string
  /** @gea-host-inert-read */
  readonly ownerDocument: Document
  /**
   * @gea-host-read-ordinary-or-null
   * @gea-host-inert-read
   */
  readonly parentNode: Node | null
  /**
   * The current first child, including text/comments; null when empty.
   * @gea-host-read-ordinary-or-null
   * @gea-host-inert-read
   */
  readonly firstChild: Node | null
  /**
   * The current last child, including text and comments. Empty nodes return null.
   * @gea-host-read-ordinary-or-null
   * @gea-host-inert-read
   */
  readonly lastChild: Node | null
  /**
   * @gea-host-read-ordinary-or-null
   * @gea-host-inert-read
   */
  readonly nextSibling: Node | null
  /**
   * @gea-host-read-ordinary-or-null
   * @gea-host-inert-read
   */
  readonly previousSibling: Node | null
  readonly childNodes: NodeList
  compareDocumentPosition(other: Node): number
  appendChild(child: Node): void
  /** Move a live node before a direct child; null appends. Return the inserted node. */
  insertBefore(child: Node, reference: Node | null): Node
  /** Detach a direct live child and return that same allocation, without retiring it. */
  removeChild(child: Node): Node
  remove(): void
}

export interface FocusOptions { preventScroll?: boolean }

export interface ScrollIntoViewOptions {
  behavior?: 'auto' | 'instant' | 'smooth'
  block?: 'start' | 'center' | 'end' | 'nearest'
  inline?: 'start' | 'center' | 'end' | 'nearest'
}

export interface DOMTokenList {
  add(...tokens: string[]): void
  remove(...tokens: string[]): void
  contains(token: string): boolean
  toggle(token: string, force?: boolean): boolean
}

/** The engine's live inline style handle for an element. */
export interface CSSStyleDeclaration {
  setProperty(name: string, value: string): void
  removeProperty(name: string): boolean
}

export interface NativeComputedStyle {
  readonly display: string
  readonly position: string
  readonly overflow: string
  readonly borderRadius: string
  readonly filter: string
  readonly width: string
  readonly height: string
  readonly paddingTop: string
  readonly paddingBottom: string
}

export interface Element extends Node {
  readonly localName: string
  /** @gea-host-inert-read */
  readonly tagName: string
  /** @gea-host-inert-read */
  /** @gea-host-inert-read */
  readonly namespaceURI: string | null
  readonly prefix: string | null
  /**
   * @gea-host-read-ordinary-result
   * @gea-host-inert-read
   */
  readonly style: CSSStyleDeclaration
  readonly lastElementChild: Element | null
  /** Bounded native selector grammar; malformed/unsupported selectors refuse. */
  matches(selector: string): boolean
  closest<E extends Element = Element>(selector: string): E | null
  /** @gea-host-no-property-writes */
  querySelector<E extends Element = Element>(selector: string): E | null
  /** @gea-host-fresh-ordinary-result */
  querySelectorAll<E extends Element = Element>(selector: string): readonly E[]
  className: string
  readonly children: readonly Element[]
  readonly classList: DOMTokenList
  setAttribute(name: string, value: string | number | boolean): void
  // Always a string: the engine answers `""` for an absent attribute, an
  // out-of-range node and a null name alike (`NodeAttributeStore::get` /
  // `Tree::getAttribute`, engine/ui/tree_events.cpp), so there is no absent
  // value for a wider type to carry. Declared `any` it was a dynamic value in
  // every program that read one -- a box for a `const char *`.
  getAttribute(name: string): string
  removeAttribute(name: string): void
  hasAttribute(name: string): boolean
  toggleAttribute(name: string, force?: boolean): boolean
  /** Web Animations API methods have no binding on native elements. */
  readonly animate?: undefined
  readonly getAnimations?: undefined
  getBoundingClientRect(): DOMRect
  scrollIntoView(arg?: boolean | ScrollIntoViewOptions): void
  // Text-input focus: `focus()` makes this element the tree's active input,
  // which is what raises the virtual keyboard and starts the caret blink;
  // `blur()` clears it again (and does nothing when this element was not the
  // one focused). Backed by `NodeHandle::focus()`/`blur()` over
  // `Tree::setActiveInput` (engine/ui/node.cpp).
  focus(options?: FocusOptions): void
  blur(): void
  setPointerCapture(pointerId: number): void
  releasePointerCapture(pointerId: number): void
}

/** Minimal native text input backed by a live NodeHandle allocation.
 * Value uses the native value attribute; HTML dirty-value/defaultValue semantics
 * and checked/selection APIs are not declared by this carrier. */
export interface InputElement extends Element {
  /** Reflects the HTML input type keyword, defaulting to text. */
  readonly type: string
  disabled: boolean
  select(): void
}

/** Native button attributes backed by the live node allocation. */
export interface ButtonElement extends Element {
  disabled: boolean
}

export interface VirtualListElement extends Element {
  /**
   * Fixed item height or the initial average measured by the lazy recycler,
   * in native pixels. Manual lists report their first slot's measured height.
   * Zero before layout.
   */
  readonly rowHeight: number
}

export interface Document {
  /** @gea-host-inert-read */
  readonly nodeType: 9
  /** @gea-host-inert-read */
  readonly nodeName: '#document'
  /** @gea-host-inert-read */
  readonly textContent: null
  /** @gea-host-inert-read */
  readonly ownerDocument: null
  /** Browser Range construction is not available on the native document. */
  readonly createRange?: undefined
  /** The application document belongs to the singleton native window. */
  readonly defaultView: GeaWindow
  /** Native input events are delivered through addEventListener. */
  readonly oninput: null
  /** Legacy browser compatibility mode. The native document has no such mode. */
  readonly documentMode?: number
  /** The native document does not provide browser view transitions. */
  readonly startViewTransition?: undefined
  addEventListener<K extends keyof GeaEventMap>(type: K, listener: (event: GeaEventMap[K]) => void, options?: boolean | WindowEventListenerOptions): void
  removeEventListener<K extends keyof GeaEventMap>(type: K, listener: (event: GeaEventMap[K]) => void, options?: boolean | WindowEventListenerOptions): void
  /** @gea-host-read-ordinary-result */
  readonly body: Element
  /** @gea-host-read-ordinary-or-null */
  readonly documentElement: Element | null
  /** @gea-host-read-ordinary-or-null */
  readonly head: Element | null
  /**
   * Actual connected native focus, null when no owned responder is focused.
   * @gea-host-read-ordinary-or-null
   */
  readonly activeElement: Element | null
  /**
   * @gea-host-call-ordinary-or-null
   * @gea-host-no-property-writes
   */
  getElementById(id: string): globalThis.HTMLElement | null
  /**
   * @gea-host-call-ordinary-or-null
   * @gea-host-no-property-writes
   */
  querySelector(selector: string): Element | null
  /** @gea-host-fresh-ordinary-result */
  querySelectorAll(selector: string): readonly Element[]
  /** @gea-host-fresh-ordinary-result */
  getElementsByTagName(qualifiedName: string): HTMLCollection
  /**
   * @gea-host-fresh-ordinary-result
   * @gea-host-fresh-result-no-enumerable-own-properties
   * @gea-host-fresh-result-default-primitive-coercion
   * @gea-host-fresh-result-absent-property push
   * @gea-host-no-property-writes
   */
  createElement(tag: 'input'): InputElement
  /**
   * @gea-host-fresh-ordinary-result
   * @gea-host-fresh-result-no-enumerable-own-properties
   * @gea-host-fresh-result-default-primitive-coercion
   * @gea-host-fresh-result-absent-property push
   * @gea-host-no-property-writes
   */
  createElement(tag: 'button'): ButtonElement
  /**
   * @gea-host-fresh-ordinary-result
   * @gea-host-fresh-result-no-enumerable-own-properties
   * @gea-host-fresh-result-default-primitive-coercion
   * @gea-host-fresh-result-absent-property push
   * @gea-host-no-property-writes
   */
  createElement(tag: 'canvas'): GeaCanvasElement
  /**
   * @gea-host-fresh-ordinary-result
   * @gea-host-fresh-result-no-enumerable-own-properties
   * @gea-host-fresh-result-default-primitive-coercion
   * @gea-host-fresh-result-absent-property push
   * @gea-host-no-property-writes
   */
  createElement(tag: 'audio'): HTMLAudioElement
  /**
   * @gea-host-fresh-ordinary-result
   * @gea-host-fresh-result-no-enumerable-own-properties
   * @gea-host-fresh-result-default-primitive-coercion
   * @gea-host-fresh-result-absent-property push
   * @gea-host-no-property-writes
   */
  createElement(tag: 'video'): HTMLVideoElement
  /**
   * @gea-host-fresh-ordinary-result
   * @gea-host-fresh-result-no-enumerable-own-properties
   * @gea-host-fresh-result-default-primitive-coercion
   * @gea-host-fresh-result-absent-property push
   * @gea-host-no-property-writes
   */
  createElement(tag: 'virtual-list'): VirtualListElement
  /**
   * @gea-host-fresh-ordinary-result
   * @gea-host-fresh-result-no-enumerable-own-properties
   * @gea-host-fresh-result-default-primitive-coercion
   * @gea-host-fresh-result-absent-property push
   * @gea-host-no-property-writes
   */
  createElement(tag: string): Element
  /**
   * @gea-host-fresh-ordinary-result
   * @gea-host-fresh-result-no-enumerable-own-properties
   * @gea-host-fresh-result-default-primitive-coercion
   * @gea-host-fresh-result-absent-property push
   */
  createElementNS(namespace: string | null, qualifiedName: string): Element
  /**
   * @gea-host-fresh-ordinary-result
   * @gea-host-string-coercion-only
   * @gea-host-fresh-result-absent-property Symbol.toStringTag
   */
  createTextNode(text: string): Node
  /** @gea-host-fresh-ordinary-result */
  createComment(text: string): Node
  /** @gea-host-fresh-ordinary-result */
  createDocumentFragment(): Node
}

export interface PressEventTarget extends Element {
  dataset: Record<string, any>
}

export interface PointerEvent extends Event {
  readonly timeStamp: number
  readonly target: Element
  readonly currentTarget: Element
  // Identifies the finger/contact: the primary pointer is 1, the first extra
  // finger is 2, etc. (web convention, mirrored by the device touch runtime).
  // Multi-touch handlers route gestures by this id.
  readonly pointerId: number
  /** Changed button: primary 0, auxiliary 1, secondary 2; -1 for no known edge. */
  readonly button: number
  /** Held-button bitmask for the producing pointer gesture; zero when released/unknown. */
  readonly buttons: number
  readonly x: number
  readonly y: number
  readonly clientX: number
  readonly clientY: number
  readonly pageX: number
  readonly pageY: number
  readonly screenX: number
  readonly screenY: number
  readonly altKey: boolean
  readonly ctrlKey: boolean
  readonly metaKey: boolean
  readonly shiftKey: boolean
}

export interface PressEvent extends PointerEvent {
  readonly pressId: number
  readonly pressValue: number
  readonly target: PressEventTarget
  readonly currentTarget: PressEventTarget
}

// Native listeners receive the engine event. Numeric press metadata is exposed
// through pressId/pressValue; the event itself is not an arithmetic value.
export type PressEventArgument = PressEvent
export type PressHandler = (event: PressEventArgument) => void

export interface TouchPoint {
  readonly identifier: number
  readonly target: Element
  readonly screenX: number
  readonly screenY: number
  readonly clientX: number
  readonly clientY: number
  readonly pageX: number
  readonly pageY: number
}

export interface TouchEvent extends PointerEvent {
  readonly type: 'touchstart' | 'touchmove' | 'touchend'
  readonly touches: readonly TouchPoint[]
  readonly targetTouches: readonly TouchPoint[]
  readonly changedTouches: readonly TouchPoint[]
}

export interface RotaryEvent extends Event {
  readonly type: 'rotary'
  readonly target: Element
  readonly currentTarget: Element
  readonly delta: number
}

/**
 * Non-standard trackpad gesture phase carried by `WheelEvent.phase` /
 * `WheelEvent.momentumPhase`. `''` means the event is not part of that stream:
 * a notched mouse wheel reports `''` for both, a finger-driven trackpad event
 * reports its `phase` with `momentumPhase: ''`, and an inertial (momentum)
 * event reports `phase: ''` with its `momentumPhase`.
 */
export type WheelPhase = '' | 'mayBegin' | 'began' | 'changed' | 'ended' | 'cancelled'

/**
 * A `wheel` event: a mouse wheel notch or a two-finger trackpad scroll over an
 * element. It bubbles from the element under the pointer like a pointer event.
 *
 * `deltaX`/`deltaY` are in CSS px (`deltaMode` is always 0, DOM_DELTA_PIXEL)
 * with the browser's sign convention: positive `deltaY` means the content
 * should move up (the user scrolls toward what is below), positive `deltaX`
 * means the content should move left (a leftward two-finger swipe with
 * natural scrolling).
 *
 * `preventDefault()` consumes the event: the enclosing native scroll container
 * does not scroll for it. Otherwise it scrolls as usual, with native momentum.
 *
 * `phase` / `momentumPhase` are a gea extension (the web has no gesture phase)
 * so a handler can tell when a trackpad gesture ends without a timer: a swipe
 * is `began`, `changed`..., `ended`, optionally followed by momentum events
 * (`momentumPhase` `began`, `changed`..., `ended`). Targets without phase
 * information report `''` for both; handlers that must also work there should
 * fall back to debouncing.
 */
export interface WheelEvent extends PointerEvent {
  readonly type: 'wheel'
  readonly deltaX: number
  readonly deltaY: number
  readonly deltaZ: number
  readonly deltaMode: number
  readonly phase: WheelPhase
  readonly momentumPhase: WheelPhase
}

/**
 * Every event type `addEventListener` can be given a typed handler for, which
 * is exactly the set the engine's own `eventTypeIndex`
 * (engine/ui/tree_events.cpp) resolves to a listener slot. A type absent here
 * falls to the `(type: string, listener: (event: Event) => void)` overload,
 * where a handler that reads anything more than `Event` no longer typechecks --
 * which is what `sky-hop` hit binding `pointerdown`, and why `maps` had to cast
 * its document to a structural shim to bind pan/zoom at all.
 *
 * The pointer trio is not a web-only spelling: `eventTypeIndex` gives
 * `pointerdown`/`pointermove`/`pointerup` the very slots their `touch*`
 * siblings use, so one handler runs whether a browser raised a pointer event or
 * the device controller synthesized a touch. `NativeTouchEventAttributes`
 * below already says so for the JSX props; this is the same fact for the
 * imperative API.
 *
 * `keydown` is the engine's hardware-button/shortcut event and carries a
 * `KeyEvent`; `input` carries an `InputEvent`. Both are dispatched off-tree by
 * the runtime (`dispatch_key_input`, and `virtual_keyboard.cpp`'s synthetic
 * pair). Hardware button releases dispatch `keyup` with the same KeyEvent.
 * Native cancellation names its event `pointercancel`; `touchcancel` is a listener alias.
 */
export interface GeaEventMap {
  click: PressEvent
  dblclick: PressEvent
  touchstart: TouchEvent
  touchmove: TouchEvent
  touchend: TouchEvent
  pointerdown: PointerEvent
  pointermove: PointerEvent
  pointerup: PointerEvent
  pointercancel: PointerEvent
  touchcancel: PointerEvent
  input: InputEvent
  focusin: Event
  focusout: Event
  change: InputEvent
  keydown: KeyEvent
  keyup: KeyEvent
  rotary: RotaryEvent
  scroll: Event
  wheel: WheelEvent
  close: Event
}

export type TouchEventHandler = (event: TouchEvent) => void
export type PointerEventHandler = (event: PointerEvent) => void
export type RotaryEventHandler = (event: RotaryEvent) => void
export type WheelEventHandler = (event: WheelEvent) => void

export interface NativeTouchEventAttributes {
  /** Bare JSX spellings use the same native listener publication as onX. */
  touchstart?: TouchEventHandler
  touchend?: TouchEventHandler
  touchmove?: TouchEventHandler
  touchcancel?: PointerEventHandler
  pointerdown?: PointerEventHandler
  pointermove?: PointerEventHandler
  pointerup?: PointerEventHandler
  pointercancel?: PointerEventHandler
  onTouchStart?: TouchEventHandler
  onTouchEnd?: TouchEventHandler
  onTouchMove?: TouchEventHandler
  // Pointer events are the engine's cross-platform input API, not a web-only
  // spelling: `eventTypeIndex` (engine/ui/tree_events.cpp:64) gives
  // `pointerdown`/`pointermove`/`pointerup` the very slots their `touch*`
  // siblings use, so the same handler runs whether the browser raised a pointer
  // event or the device controller synthesized a touch. Declaring them here is
  // what makes the pair typeable -- `maps` binds all three and had no prop to
  // bind them to, which reads as an app error for something the engine has
  // supported all along.
  onPointerDown?: PointerEventHandler
  onPointerMove?: PointerEventHandler
  onPointerUp?: PointerEventHandler
  onPointerCancel?: PointerEventHandler
}

export interface NativeEventAttributes extends NativeTouchEventAttributes {
  click?: PressHandler
  dblclick?: PressHandler
  input?: (event: InputEvent) => void
  /** Committed user value change; distinct from intermediate input. */
  change?: (event: InputEvent) => void
  onChange?: (event: InputEvent) => void
  keydown?: (event: KeyEvent) => void
  keyup?: (event: KeyEvent) => void
  scroll?: (event: Event) => void
  /** Text services and app-owned editors may dispatch input on ordinary views. */
  onInput?: (event: InputEvent) => void
  onClick?: PressHandler
  onDblClick?: PressHandler
  onPress?: PressHandler
  onKeyDown?: (event: KeyEvent) => void
  onKeyUp?: (event: KeyEvent) => void
  onRotary?: RotaryEventHandler
  wheel?: WheelEventHandler
  onWheel?: WheelEventHandler
}

export interface InputEventTarget extends Element {
  disabled: boolean
  value: string
}

export interface InputEvent extends Event {
  readonly target: InputEventTarget
  readonly currentTarget: InputEventTarget
}

export interface KeyEvent extends Event {
  readonly target: Element
  readonly currentTarget: Element
  readonly keyCode: number
  readonly which: number
  readonly key: string
  readonly code: string
  readonly altKey: boolean
  readonly ctrlKey: boolean
  readonly metaKey: boolean
  readonly shiftKey: boolean
  readonly repeat: boolean
  readonly isComposing: boolean
}

export interface ViewProps extends DataAttributes {
  id?: string
  class?: ClassValue
  style?: Style
  pressId?: number
  pressValue?: number
  onClick?: PressHandler
  onPress?: PressHandler
  children?: any
}

/** A table cell: the columns and rows it covers in its table's grid. */
export interface TableCellProps extends NativeViewProps {
  colspan?: number | string
  rowspan?: number | string
}

export interface NativeViewProps extends DataAttributes, NativeEventAttributes {
  key?: string | number
  /** Accepted on both targets so a shared component can carry it; the native tree has no accessibility layer and ignores it. */
  role?: string
  title?: string
  id?: string
  class?: ClassValue
  style?: Style
  ref?: GeaElement | null
  pressId?: number
  pressValue?: number
  momentum?: boolean | string
  /**
   * A scroller whose pages are its own width (or height): a released drag
   * settles on the nearest page, or the next one in a fling's direction, and a
   * programmatic `scrollLeft`/`scrollTop` animates there -- LVGL's tabview
   * content. A `scroll` event fires when it settles.
   */
  'snap-page'?: boolean
  onScroll?: (event: Event) => void
  children?: any
}

/**
 * The props of an inline text element (`span`, `b`, `i`, ...).
 *
 * `Document::createElement` builds every one of these with `createView()` --
 * the same node a `div` gets, differing only in the tag name it stores -- so an
 * inline element accepts exactly what a view accepts: an `id`, `data-*`
 * attributes, event handlers, a `ref`. Declaring a narrower set here did not
 * make those unsupported, it only made them untypeable: `<span id="x"
 * data-anim="fade">` is what the CSS animation system reads, and it was a
 * checker error while working perfectly at runtime.
 */
export interface TextProps extends NativeViewProps {}

type SvgNumber = number | string
type SvgUnits = 'userSpaceOnUse' | 'objectBoundingBox'
export interface SvgFilterProps extends SvgPresentationProps { in?: string; in2?: string; result?: string }
export interface SvgOffsetProps extends SvgFilterProps { dx?: SvgNumber; dy?: SvgNumber }
export interface SvgReferenceProps extends SvgRectProps {
  href?: string
  'xlink:href'?: string
  preserveAspectRatio?: string
}
/** Presentation attributes every SVG element accepts; CSS overrides them. */
export interface SvgPresentationProps extends DataAttributes, NativeEventAttributes {
  'clip-path'?: string
  'clip-rule'?: 'nonzero' | 'evenodd'
  mask?: string
  filter?: string
  marker?: string
  'marker-start'?: string
  'marker-mid'?: string
  'marker-end'?: string
  'stroke-dasharray'?: string
  'stroke-dashoffset'?: SvgNumber
  key?: string | number
  id?: string
  class?: ClassValue
  style?: Style
  ref?: GeaElement | null
  children?: any
  transform?: string
  fill?: string
  stroke?: string
  'stroke-width'?: SvgNumber
  'stroke-linecap'?: 'butt' | 'round' | 'square'
  'stroke-linejoin'?: 'miter' | 'round' | 'bevel'
  'stroke-miterlimit'?: SvgNumber
  'fill-rule'?: 'nonzero' | 'evenodd'
  opacity?: SvgNumber
  'fill-opacity'?: SvgNumber
  'stroke-opacity'?: SvgNumber
  color?: string
  visibility?: 'visible' | 'hidden' | 'collapse'
  display?: string
  'pointer-events'?: 'auto' | 'none' | 'visiblePainted' | 'painted' | 'fill' | 'stroke' | 'all'
}
export interface SvgRootProps extends SvgPresentationProps {
  overflow?: 'visible' | 'hidden'
  width?: SvgNumber
  height?: SvgNumber
  viewBox?: string
  preserveAspectRatio?: string
  xmlns?: string
}
export interface SvgGroupProps extends SvgPresentationProps {}
export interface SvgPathProps extends SvgPresentationProps { d?: string }
export interface SvgPolyProps extends SvgPresentationProps { points?: string }
export interface SvgLineProps extends SvgPresentationProps { x1?: SvgNumber; y1?: SvgNumber; x2?: SvgNumber; y2?: SvgNumber }
export interface SvgCircleProps extends SvgPresentationProps { cx?: SvgNumber; cy?: SvgNumber; r?: SvgNumber }
export interface SvgEllipseProps extends SvgPresentationProps { cx?: SvgNumber; cy?: SvgNumber; rx?: SvgNumber; ry?: SvgNumber }
export interface SvgRectProps extends SvgPresentationProps {
  x?: SvgNumber; y?: SvgNumber; width?: SvgNumber; height?: SvgNumber; rx?: SvgNumber; ry?: SvgNumber
}
export interface SvgTextProps extends SvgPresentationProps {
  x?: SvgNumber
  y?: SvgNumber
  dx?: SvgNumber
  dy?: SvgNumber
  'text-anchor'?: 'start' | 'middle' | 'end'
  'dominant-baseline'?: 'auto' | 'middle' | 'central' | 'hanging' | 'alphabetic'
  'font-size'?: SvgNumber
  'font-family'?: string
  'font-weight'?: string | number
}
// A paint server for fill/stroke="url(#id)": x1..y2 are fractions of the
// painted shape's box (objectBoundingBox, the default) or user-space units.
export interface SvgLinearGradientProps extends SvgPresentationProps {
  x1?: SvgNumber; y1?: SvgNumber; x2?: SvgNumber; y2?: SvgNumber
  gradientUnits?: 'objectBoundingBox' | 'userSpaceOnUse'
}
export interface SvgStopProps extends SvgPresentationProps {
  offset?: SvgNumber
  'stop-color'?: string
  'stop-opacity'?: SvgNumber
}

export interface GeaNode extends Node {}
export interface GeaElement extends Element {}

export interface GeaCanvasElement extends globalThis.HTMLElement {
  width: number
  height: number
  getContext(kind: '2d'): CanvasRenderingContext2D
}

export interface CanvasProps extends DataAttributes, NativeEventAttributes {
  id?: string
  title?: string
  class?: ClassValue
  style?: Style
  width?: number | string
  height?: number | string
  ref?: GeaCanvasElement | null
  children?: any
}

/**
 * A live camera preview surface. It is a real native leaf element — size and
 * position it with CSS exactly like a `<canvas>` (full screen or a small
 * rounded sub-rect). Opens the requested camera on first render and streams
 * each frame into its computed box. Pair it with the imperative `Camera` class
 * (capture, record, exposure/white-balance/focus controls) — both operate on
 * the one active camera.
 */
export interface CameraProps extends DataAttributes {
  class?: ClassValue
  style?: Style
  /** Which camera to open. Defaults to "back". */
  facing?: CameraFacing
  /** Specific device id (overrides `facing`); from `Camera.getDevices()`. */
  device?: string
  /** Capture resolution hint; the closest supported size is chosen. */
  width?: number | string
  height?: number | string
  /** Mirror the preview horizontally (default: true when facing="front"). */
  mirror?: boolean
  /** How the frame fills the element box. Defaults to "cover". */
  fit?: 'cover' | 'contain' | 'fill'
  ref?: GeaCameraElement | null
  children?: any
}

export interface GeaCameraElement extends GeaElement {}

export type LottieDirection = 'forward' | 'reverse'
/** Frames `from` to `to - 1`: the end is exclusive, as in lottie-web. */
export type LottieSegment = [from: number, to: number]
export type LottieState = 'loading' | 'playing' | 'paused' | 'stopped' | 'completed' | 'error'

export interface LottieFrameEvent {
  readonly currentFrame: number
}

/** What `<lottie>` hands `onmarker` and `onerror`: the marker name or error message. */
export interface LottieEvent extends LottieFrameEvent {
  readonly detail: string
}

export interface LottieSubscriptions {
  ready?: () => void
  error?: (message: string) => void
  complete?: () => void
  loopCompleted?: () => void
  frame?: (event: LottieFrameEvent) => void
  play?: () => void
  pause?: () => void
  stop?: () => void
  marker?: (name: string) => void
}

export interface LottieHandle extends GeaElement {
  play(): void
  pause(): void
  stop(): void
  /** Jumps and stops, like lottie-web goToAndStop; frames count from the start of the current segment. */
  seek(frame: number): void
  seek(time: { seconds: number }): void
  seek(marker: string): void
  playSegments(segment: LottieSegment, options?: { queue?: boolean }): void
  playSegments(segments: readonly LottieSegment[], options?: { queue?: boolean }): void
  setSpeed(speed: number): void
  setDirection(direction: LottieDirection): void
  /** A number counts repeats after the first play, as in lottie-web. */
  setLoop(loop: boolean | number): void
  readonly state: LottieState
  readonly playableFrames: number
  readonly playableDuration: number
}

/**
 * lottie-react's `<Lottie>`. It exists only at build time: the Lottie rewrite
 * turns it into `<lottie>` on native builds and `<gea-lottie>` on web builds
 * (docs/lottie-format.md), so nothing named `Lottie` is called at run time.
 */
export interface LottieProps extends DataAttributes {
  src: string | object
  autoplay?: boolean
  /** A number counts repeats after the first play, as in lottie-web. */
  loop?: boolean | number
  speed?: number
  direction?: LottieDirection
  segment?: LottieSegment
  class?: ClassValue
  style?: Style
  lottieRef?: LottieHandle | null
  subscriptions?: LottieSubscriptions
}

export declare function Lottie(props: LottieProps): GeaJsxElement

/** The native `<lottie>` element (engine/ui/lottie_element.cpp); docs/lottie-format.md lists its attributes. */
export interface NativeLottieProps extends DataAttributes {
  class?: ClassValue
  style?: Style
  /** The compiled program's asset path. */
  src: string
  autoplay?: boolean
  loop?: boolean | number
  speed?: number
  direction?: LottieDirection
  'segment-from'?: number
  'segment-to'?: number
  ref?: LottieHandle | null
  onready?: () => void
  onerror?: (event: LottieEvent) => void
  oncomplete?: () => void
  onloopcompleted?: () => void
  onframe?: (event: LottieFrameEvent) => void
  onplay?: () => void
  onpause?: () => void
  onstop?: () => void
  onmarker?: (event: LottieEvent) => void
}

export interface AudioProps extends DataAttributes {
  id?: string
  class?: ClassValue
  style?: Style
  src?: string
  autoplay?: boolean | string | number
  controls?: boolean | string | number
  loop?: boolean | string | number
  ref?:
    | HTMLAudioElement
    | (typeof globalThis extends { HTMLAudioElement: { prototype: infer E } } ? E : never)
    | null
  autoPlay?: boolean
  children?: any
}

export interface VideoProps extends DataAttributes {
  id?: string
  class?: ClassValue
  style?: Style
  autoplay?: boolean
  muted?: boolean
  playsinline?: boolean
  autoPlay?: boolean
  playsInline?: boolean
  ref?:
    | HTMLVideoElement
    | (typeof globalThis extends { HTMLVideoElement: { prototype: infer E } } ? E : never)
    | null
}

export type ImageSource = string | ArrayBuffer | Uint8Array | GeaEmbeddedImage

export interface ImageProps extends DataAttributes {
  alt?: string
  key?: string | number
  id?: string
  class?: ClassValue
  // Optional: a static template can leave this unset and apply the source
  // imperatively via `element.setAttribute('src', path)` after mount (see
  // `Document::createImage` / `ImageElement::create` in engine/ui/image.h,
  // which creates a blank image node with no id until one is assigned) — the
  // e-reader's CoverArt does exactly this to stay natively mounted instead of
  // dropping into a reactive-binding bridge.
  src?: ImageSource
  style?: Style
  ref?: GeaElement | null
  fit?: 'contain' | 'cover' | 'fill' | 'none' | 'scale-down'
  playing?: boolean
  loop?: number | 'infinite'
  onLoad?: () => void
  onError?: (error: string) => void
  onFrame?: (frame: number) => void
}

export interface CanvasImageSettings {
  colorSpace?: 'srgb' | 'display-p3'
  pixelFormat?: 'rgba-unorm8' | 'rgba-float16'
}
export interface ImageData {
  readonly colorSpace: string
  readonly pixelFormat: string
  readonly width: number
  readonly height: number
  readonly data: Uint8ClampedArray
}

declare global {
  /** Offscreen pixel upload followed by a scaled draw. */
  interface OffscreenCanvas {
    getContext(kind: '2d'): { putImageData(image: ImageData, dx: number, dy: number): void } | null
  }
  var OffscreenCanvas: { new (width: number, height: number): OffscreenCanvas }
}

export interface ImageData565 {
  readonly width: number
  readonly height: number
  /** Row-major native-order RGB565 words. Use native565 for packed RGB565 input. */
  readonly data16: Uint16Array
}

export interface GeaEmbeddedImage {
  readonly width: number
  readonly height: number
  readonly frameCount: number
  readonly isAnimated: boolean
  /** Decode deferred pixels into the shared image cache; false on failure. */
  decode(): boolean
  play(): void
  pause(): void
  seek(frame: number): void
  dispose(): void
}

export interface LoadImageOptions {
  /**
   * Treat the image as opaque-with-color-key transparency: anti-aliased edges
   * (0 < alpha < 255) are snapped to fully opaque, but pixels with alpha == 0
   * remain transparent. If the source has no alpha == 0 pixels, the alpha
   * buffer is dropped entirely so blits hit a row-memcpy fast path. Use for
   * tile/sprite art where you don't need anti-aliased blending.
   */
  opaque?: boolean
}

// Decoding is synchronous (the bytes are already in memory), so this returns the
// native `GeaEmbeddedImage` handle directly rather than a Promise — `await` still
// works and keeps the value (and any `GeaEmbeddedImage[]` cache) a concrete
// struct instead of a boxed gea_cpp_value.
export declare function loadImage(
  src: string | ArrayBuffer | Uint8Array,
  options?: LoadImageOptions,
): GeaEmbeddedImage
export declare function loadImageWithOpaque(src: Uint8Array, opaque: boolean): GeaEmbeddedImage

// Load + decode an image directly from a persistent-cache file (e.g. a microSD
// tile cache at /sdcard/...). Synchronous; the returned handle has `width === 0`
// when the file is missing or fails to decode, so treat that as a cache miss and
// fetch over the network instead.
export declare function loadImageFile(path: string, options?: LoadImageOptions): GeaEmbeddedImage

// Load + decode a BUILD-EMBEDDED asset by its path relative to the app directory
// (e.g. 'assets/icons/00-music.png') — the same bytes `<img src="...">` uses.
// That JSX path lowers a string LITERAL directly to the generated asset symbol,
// so a canvas app choosing among N bundled images at runtime cannot use it; this
// goes through the generated lookup table instead. Decode is deferred to first
// draw and memoized per asset. `width === 0` means no such asset was bundled.
export declare function loadAssetImage(path: string): GeaEmbeddedImage

// Persist raw bytes to the file cache (creating parent directories). Returns
// false when no writable storage is mounted (so callers can ignore the result).
export declare function writeCacheFile(path: string, bytes: Uint8Array): boolean

// Read a whole file's raw bytes from the persistent cache (e.g. a .pmtiles
// pushed to /sdcard). Empty Uint8Array when the file is absent / no storage.
export declare function readCacheFile(path: string): Uint8Array

/** Delete a persistent-cache file. */
export declare function removeCacheFile(path: string): boolean

// Read a .pmtiles archive flashed into the spare ota_1 partition over USB
// (esptool). Empty Uint8Array when none present (or off-device).
export declare function readMapArchive(): Uint8Array

// Read a byte range [offset, offset+length) from a persistent-cache file
// (e.g. one tile out of a .pmtiles on microSD) without loading the whole file.
export declare function readFileRange(path: string, offset: number, length: number): Uint8Array

// List a directory's regular-file names (non-recursive) from persistent storage
// (e.g. the EPUBs in /sdcard/books). Empty array when the directory is missing
// or no storage is mounted.
export declare function listCacheFiles(path: string): string[]

// Synchronous HTTP GET over WiFi — the body as bytes (e.g. an MVT tile) or text
// (e.g. a TileJSON). Empty when WiFi is down or the request fails.
export declare function fetchBytes(url: string): Uint8Array
export declare function fetchText(url: string): string

// Wrap an already-decoded image-store slot id (e.g. one delivered by the async
// tile loader's poll/imageId) in the native GeaEmbeddedImage handle.
export declare function imageFromId(id: number): GeaEmbeddedImage

export class Store {}

export class BLEServer extends Store {
  constructor(deviceName: string, appearance: number, macAddress: string)
  deviceName: string
  appearance: number
  macAddress: string
  onConnected(): void
  onDisconnected(): void
  onBound(): void
  startAdvertising(): void
  stopAdvertising(): void
}

export class Component<RootElement extends GeaElement = GeaElement, Props = void> {
  readonly el: RootElement | null
  // `Props` is what a `<Tag ... />` hands this component, stated by the
  // component itself -- the same shape React's `Component<Props>` has, and for
  // the same reason. It replaces `template(...args: any[]): any`, a declaration
  // saying the framework does not know what a template takes or produces; a
  // compiler is obliged to believe that, so every component in the corpus
  // carried a boxed argument array and a boxed result.
  //
  // The default is `void` because the overwhelming majority of templates take
  // nothing, and the parameter is OPTIONAL for a physical reason. `void` in a
  // stored position -- which a parameter slot is -- is `undefined`; that is
  // what `representation/primitives.ts`'s `storedCarrier` says, and the ABI
  // projected from the callable's own type applies it. The binding cell the
  // body initializes does not, so a REQUIRED `props: void` is bound as `void`
  // against an ABI declaring `undefined` and the whole translation unit is
  // refused (`parameter 0 is bound as "void" but the ABI declares
  // "undefined"`). Writing `props?: Props` makes the declared type
  // `void | undefined`, which is `undefined` on both sides, and the question
  // never arises. An override that declares no parameter at all is legal
  // either way -- fewer parameters always is -- so `template() {}` needs no
  // type argument and no change.
  //
  // A component that DOES take props states them: `class BookCover extends
  // Component<GeaElement, { book: BookRow }>`. That is not optional -- a method
  // override's parameters are checked bivariantly, and `undefined` is not
  // assignable to a props object nor it to `undefined`, so an unstated props
  // type is a checker error rather than a silent boxing.
  // `gea-embedded-compat-transform` states it for the function components it
  // rewrites into this shape.
  //
  // The result is `GeaJsxElement | null`, not `RootElement`: what a template
  // evaluates to is `JSX.Element`, which this file declares as extending
  // `GeaJsxElement` (line 27) -- an element in the JSX sense, which is NOT the
  // same thing as the mounted host node `el` points at. `null` is the base's
  // own stub answer in `runtime/compiler.ts`.
  template(props?: Props): GeaJsxElement | null
  /** Called after the rendered root is available in el; start loading or drawing here. */
  onAfterRender(): void
}

// The same class as `Component`, kept so existing code compiles. Every
// component's fields are reactive, as on the web: on native the compiler makes
// a field a reactive cell exactly when a template can read it, and leaves every
// other field a plain member, so a component pays only for the state its screen
// shows. Extending this instead of `Component` changes nothing.
export class ReactiveComponent<
  RootElement extends GeaElement = GeaElement,
  Props = void,
> extends Component<RootElement, Props> {}

export interface BluetoothKeyboard {
  tap(hidCode: number): void
  down(modifier: number, hidCode: number): void
  up(): void
}

export interface BluetoothMouse {
  move(dx: number, dy: number, buttons?: number, wheel?: number): void
  click(button: number): void
}

export interface BluetoothMidi {
  /**
   * Register the BLE-MIDI service (MIDI over GATT, service UUID
   * 03B80E5A-EDE8-4B33-A751-6CE34EC4C700) with the BLE host and include it
   * in advertising. Idempotent; call once before startAdvertising().
   */
  enable(): void
  /** True when a connected central has subscribed to MIDI notifications. */
  bound(): boolean
  /**
   * Send one already-framed BLE-MIDI packet (header byte, timestamp byte,
   * then MIDI message bytes). Routed to whichever role is active: as a
   * notification on our MIDI I/O characteristic (peripheral role, DAW
   * connected to us) or as a Write Without Response to the peer's MIDI I/O
   * characteristic (central role, we connected to a pedal/WIDI adapter).
   * Max ATT_MTU-3 bytes.
   */
  send(bytes: number[]): void
  /**
   * Central role: start scanning for BLE-MIDI peripherals (advertised MIDI
   * service UUID, or names starting with WIDI/PuckCC). Stops advertising —
   * one role is active at a time. Poll results with scanCount()/scanNameAt().
   */
  startScan(): void
  stopScan(): void
  scanning(): boolean
  scanCount(): number
  scanNameAt(index: number): string
  /** Connect to scan result `index` as a GATT client and resolve its MIDI characteristic. */
  connect(index: number): void
  disconnect(): void
}

export interface BluetoothHidHost {
  /**
   * HID host role: this device is the central and a remote HID peripheral
   * (a keyboard/macro pad such as the XPPen ACK05) is the input source.
   * Start scanning for HID peripherals (advertised HID service 0x1812).
   * Poll results with scanCount()/scanNameAt().
   */
  startScan(): void
  stopScan(): void
  scanning(): boolean
  scanCount(): number
  scanNameAt(index: number): string
  /**
   * Connect to scan result `index`, discover its HID service, subscribe to
   * every input-report characteristic, and initiate encryption/bonding.
   */
  connect(index: number): void
  disconnect(): void
  /** True while a hosted HID peripheral is connected and subscribed. */
  bound(): boolean
  /**
   * Raw input-report queue, oldest first. Each entry is one notification:
   * reportIdAt() gives the HID report ID it arrived on, reportLenAt()/
   * reportByteAt() expose the payload. Drain with clearReports() after
   * decoding — the queue is bounded and drops oldest on overflow.
   */
  reportCount(): number
  reportIdAt(index: number): number
  reportLenAt(index: number): number
  reportByteAt(index: number, byteIndex: number): number
  clearReports(): void
}

export interface BluetoothConnections {
  /**
   * Live registry of every concurrent BLE link this device holds, across
   * roles. kind: 0 = HID central peer (a desktop using this device as
   * keyboard/mouse), 1 = MIDI central peer (a DAW), 2 = HID peripheral we
   * host (macro pad), 3 = BLE-MIDI peripheral we drive (pedal/WIDI).
   */
  count(): number
  kindAt(index: number): number
  nameAt(index: number): string
}

export interface BluetoothConfig {
  /**
   * Config service (custom GATT, service A1E0F000-1B2C-4D3E-9F80-1234567890AB).
   * A Web Bluetooth portal reads the app's current config blob and, once
   * paired with the 4-digit code shown on-device, writes a new one.
   *
   * Publish the current config blob (opaque UTF-8 JSON, <= 4096 bytes) so the
   * portal can read it back. Bytes are 0..255; call whenever the app's config
   * changes.
   */
  setDocument(bytes: number[]): void
  /**
   * Length of a committed inbound blob the portal wrote, or 0 if none pending.
   * Poll each frame; on a non-zero length, read pendingByteAt(0..len-1), parse,
   * apply, then consumePending().
   */
  pendingLength(): number
  pendingByteAt(index: number): number
  /** Drop the pending inbound blob after the app has read and applied it. */
  consumePending(): void
  /** True while the on-device pairing overlay should be shown. */
  pairing(): boolean
  /** The 4-digit pairing code to display, or "" when not pairing. */
  pairCode(): string
  /** Close the pairing overlay (user backed out / timed out). */
  dismissPairing(): void
  /**
   * Device -> portal activity push. When a control fires on the device, call
   * this with the control's index so a subscribed portal can light up the
   * matching control live (CTRL notify, opcode 0xA0). No-op when no portal is
   * subscribed to the config CTRL characteristic.
   */
  pushActivity(index: number): void
}

export interface BluetoothCentral {
  /**
   * Generic GATT central: connect to any BLE peripheral (a voice recorder, a
   * sensor, a heart-rate strap) and talk to its services directly. Polled from
   * the frame loop like the rest of the BLE surface. Supported on macOS/iOS
   * (CoreBluetooth); elsewhere state() is "unsupported" and calls are no-ops.
   *
   * "on", "off", "unauthorized", "unsupported", "resetting" or "unknown".
   */
  state(): string
  /** Scan for peripherals advertising any of these comma-separated service UUIDs; "" scans for all. */
  startScan(services: string): void
  stopScan(): void
  scanning(): boolean
  /** Peripherals seen since the last clearScan(), one entry each; the latest advert wins. */
  scanCount(): number
  /** The platform's id for the peripheral; pass it to connect(). It can change between launches. */
  scanIdAt(index: number): string
  scanNameAt(index: number): string
  scanRssiAt(index: number): number
  /** Advertised service UUIDs, comma-separated. */
  scanServicesAt(index: number): string
  /** Manufacturer-specific advertising data, company id first (little endian). */
  scanManufacturerDataAt(index: number): Uint8Array
  clearScan(): void
  /**
   * Pick the link slot the link calls act on (connect, link, linkError, subscribe, subscribed, write, read, requestRead, disconnect). Each slot holds its own peripheral, so an app can stay connected to several at once; apps that never call it use the one default slot "".
   */
  select(slot: string): void
  /**
   * Connect to a scanned peripheral (one link per slot, see select()) and discover the given
   * comma-separated services with all their characteristics; link() turns
   * "ready" once they are known.
   */
  connect(id: string, services: string): void
  /** "idle", "connecting", "discovering", "ready" or "closed". */
  link(): string
  /** Why the last link closed; "" while it is up. */
  linkError(): string
  /** Turn on notifications for a characteristic; they queue until read(). */
  subscribe(service: string, characteristic: string): void
  /** True once the peripheral confirmed notifications are on. */
  subscribed(service: string, characteristic: string): boolean
  /** Write to a characteristic; anything longer than one ATT write goes out as consecutive writes. */
  write(service: string, characteristic: string, bytes: Uint8Array): boolean
  /** Drain the notifications (and read responses) that arrived since the last call. */
  read(service: string, characteristic: string): Uint8Array
  /** Ask for the characteristic's current value; it arrives through read(). */
  requestRead(service: string, characteristic: string): void
  disconnect(): void
}

/**
 * What a central's link needs before it may write to a peripheral data
 * channel or subscribe to its notifications:
 *
 * - `"open"`: nothing. Any device in range can connect, read the
 *   notifications and write, without pairing. Fits a public sensor or a game.
 * - `"encrypted"`: an encrypted link. A central that is not paired is refused
 *   with an insufficient-encryption error, and browsers then pair on their
 *   own. Any device in range can still pair (Just Works), so this stops
 *   eavesdropping, not strangers; send no secrets.
 * - `"authenticated"`: an encrypted link with authenticated (MITM-protected)
 *   pairing, such as a passkey the user confirms. On a board that cannot pair
 *   that way (ESP32 today) open() returns false and registers nothing.
 *
 * Whether pairing keys are kept across connections (bonding) is the board's
 * choice, not part of this: ESP32 always bonds.
 */
export type BluetoothPeripheralSecurity = "open" | "encrypted" | "authenticated"
export interface BluetoothPeripheralChannelOptions {
  /** Required: there is no default, so no app ends up with an open channel by accident. */
  security: BluetoothPeripheralSecurity
}

/**
 * A data channel this device serves as a GATT server: one primary service of
 * the app's own with two characteristics, for talking to a companion (a Web
 * Bluetooth page, a phone app) in the app's own byte format. Centrals receive
 * the device's bytes as notifications on the `notify` characteristic and
 * send theirs as writes, with or without response, to the `write`
 * characteristic. Supported on ESP32; elsewhere open() returns false and the
 * other calls do nothing.
 *
 * This is a Gea extension, not a web standard: Web Bluetooth only defines the
 * central role, where the browser connects to a remote GATT server. The
 * companion side of this channel is ordinary Web Bluetooth (`requestDevice`
 * with the service UUID, `startNotifications()` on `notify`,
 * `writeValueWithoutResponse()` on `write`).
 *
 * The app states the security a central's link needs before it may write
 * to the channel or subscribe to its notifications (see
 * BluetoothPeripheralSecurity); the Bluetooth stack enforces it. Writes from
 * every qualifying connection arrive in one stream, so treat what read()
 * returns as untrusted input: validate it, and authenticate the peer in your
 * own protocol before acting on it.
 */
export interface BluetoothPeripheralChannel {
  /**
   * Open the channel for this app, naming three 128-bit UUIDs: the service,
   * its notify characteristic and its write characteristic
   * (`"06A90D01-EC4F-475D-A5B7-72DD7862672E"`). True when the channel is
   * open, or will be as soon as Bluetooth has registered the service; check
   * it, and tell the user when it is false.
   *
   * Called before Bluetooth starts on this boot (before your init()), the
   * service is registered when it starts. Called after (BLE OTA starts
   * Bluetooth at boot, or an earlier app on this boot did), the board
   * rebuilds its GATT table to add the service, which drops every Bluetooth
   * link, an OTA transfer or a bonded keyboard host included; they reconnect,
   * and advertising resumes with the service. Opening again with the same
   * UUIDs and security is free; other security is another service, added the
   * same way.
   *
   * False, and nothing is registered or advertised, when a UUID does not
   * parse, the board cannot enforce `options.security`, or a channel with
   * other UUIDs or security is open (close() it first). If the board then
   * cannot add the service (no room
   * in a phone-link extension's table), it logs why and the channel stays
   * closed: bound() never becomes true.
   *
   * While the channel is open its service UUID is advertised in the scan
   * response, so a central can filter on it; it replaces the BLE-MIDI UUID
   * there when MIDI is enabled too, and is not advertised while a phone-link
   * extension advertises.
   */
  open(service: string, notify: string, write: string, options: BluetoothPeripheralChannelOptions): boolean
  /**
   * Close the channel: unread writes are dropped, the peers that used it are
   * disconnected, and until the next open() the service refuses writes,
   * sends nothing and is not advertised. When an installed app is unloaded
   * (a program switch under Home) its channel is closed for it, so the next
   * app on this boot never inherits its peers or their bytes; it has to
   * open() a channel of its own.
   */
  close(): void
  /** True while the channel is open and at least one central is subscribed to the notify characteristic. */
  bound(): boolean
  /**
   * Send one notification to every subscribed central. The bytes must fit one
   * notification, ATT_MTU - 3 bytes (20 on the default 23-byte MTU, more once
   * the central negotiates a larger one) on every subscriber's link; longer
   * sends are not cut short, they send nothing and return false. Also false
   * when the channel is closed, nobody is subscribed, or the bytes are empty.
   */
  send(bytes: Uint8Array): boolean
  /**
   * Drain what peers wrote since the last call, back to back, with no framing
   * between writes. Up to 256 bytes and 64 writes are kept; a longer single
   * write is refused with an ATT error (Invalid Attribute Value Length). When
   * full, the oldest whole writes are dropped to make room, so you never get
   * part of a write but may miss old ones.
   */
  read(): Uint8Array
}

/**
 * The local GATT server (peripheral) role. Web Bluetooth defines no such
 * role, so this is a Gea extension; today it offers one data channel.
 */
export interface BluetoothPeripheral {
  readonly channel: BluetoothPeripheralChannel
}

export interface BluetoothController {
  readonly keyboard: BluetoothKeyboard
  readonly mouse: BluetoothMouse
  readonly midi: BluetoothMidi
  readonly hidHost: BluetoothHidHost
  readonly connections: BluetoothConnections
  readonly config: BluetoothConfig
  readonly central: BluetoothCentral
  readonly peripheral: BluetoothPeripheral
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

export declare const BLE: BluetoothController
export declare const bluetooth: BluetoothController

export interface AudioController {
  getVolume(): number
  setVolume(volume: number): void
}

export declare const Audio: AudioController

export interface TextMetrics {
  readonly actualBoundingBoxAscent: number
  readonly actualBoundingBoxDescent: number
  readonly actualBoundingBoxLeft: number
  readonly actualBoundingBoxRight: number
  readonly alphabeticBaseline: number
  readonly fontBoundingBoxAscent: number
  readonly fontBoundingBoxDescent: number
  readonly hangingBaseline: number
  readonly ideographicBaseline: number

  readonly width: number
}

export interface CanvasRadius { x?: number; y?: number }

export interface CanvasTransform {
  m11?: number; m12?: number; m21?: number; m22?: number; m41?: number; m42?: number
  a?: number; b?: number; c?: number; d?: number; e?: number; f?: number
}

export interface CanvasMatrix {
  readonly a: number; readonly b: number; readonly c: number; readonly d: number; readonly e: number; readonly f: number
  readonly m11: number; readonly m12: number; readonly m21: number; readonly m22: number; readonly m41: number; readonly m42: number
  readonly is2D: boolean; readonly isIdentity: boolean
}
export interface CanvasAttributes {
  alpha: boolean; desynchronized: boolean; willReadFrequently: boolean; colorSpace: string; colorType: string
}
export interface CanvasRenderingContext2D {
  direction: string
  lang: string
  fontStretch: string
  fontKerning: string
  fontVariantCaps: string
  textRendering: string
  letterSpacing: string
  wordSpacing: string
  imageSmoothingEnabled: boolean
  imageSmoothingQuality: string
  filter: string
  reset(): void
  drawFocusIfNeeded(element: GeaElement): void
  drawFocusIfNeeded(path: Path2D, element: GeaElement): void
  drawElementImage(element: GeaCanvasElement, dx: number, dy: number, options?: object): void
  drawElementImage(element: GeaCanvasElement, dx: number, dy: number, dw: number, dh: number, options?: object): void
  drawElementImage(element: GeaCanvasElement, sx: number, sy: number, sw: number, sh: number, dx: number, dy: number, options?: object): void
  drawElementImage(element: GeaCanvasElement, sx: number, sy: number, sw: number, sh: number, dx: number, dy: number, dw: number, dh: number, options?: object): void
  isContextLost(): boolean
  readonly canvas: GeaCanvasElement
  getContextAttributes(): CanvasAttributes
  getTransform(): CanvasMatrix
  isPointInPath(x: number, y: number, rule?: 'nonzero' | 'evenodd'): boolean
  isPointInPath(path: Path2D, x: number, y: number, rule?: 'nonzero' | 'evenodd'): boolean
  isPointInStroke(x: number, y: number): boolean
  isPointInStroke(path: Path2D, x: number, y: number): boolean
  getImageData(sx: number, sy: number, sw: number, sh: number, settings?: CanvasImageSettings): ImageData
  createPattern(image: GeaCanvasElement | GeaEmbeddedImage | OffscreenCanvas, repetition: string): CanvasPattern | null
  createLinearGradient(x0: number, y0: number, x1: number, y1: number): CanvasGradient
  createRadialGradient(x0: number, y0: number, r0: number, x1: number, y1: number, r1: number): CanvasGradient
  createConicGradient(startAngle: number, x: number, y: number): CanvasGradient
  shadowColor: string
  shadowBlur: number
  shadowOffsetX: number
  shadowOffsetY: number
  globalCompositeOperation: string
  lineCap: 'butt' | 'round' | 'square'
  lineJoin: 'miter' | 'round' | 'bevel'
  lineDashOffset: number
  miterLimit: number
  setTransform(transform?: CanvasTransform): void
  createImageData(image: ImageData): ImageData
  createImageData(width: number, height: number, settings?: CanvasImageSettings): ImageData
  putImageData(image: ImageData, dx: number, dy: number): void
  putImageData(image: ImageData, dx: number, dy: number, dirtyX: number, dirtyY: number, dirtyWidth: number, dirtyHeight: number): void
  drawImage(image: OffscreenCanvas, dx: number, dy: number): void
  drawImage(image: OffscreenCanvas, dx: number, dy: number, width: number, height: number): void
  /** @internal Compiler-only operations for a closed image producer. */
  __createPackedImage(width: number, height: number): ImageData
  /** @internal */
  __storeOpaque(image: ImageData, index: number, r: number, g: number, b: number): void
  /** @internal */
  __drawPixels(image: ImageData, dx: number, dy: number, width: number, height: number): void
  fillStyle: string | number | CanvasGradient | CanvasPattern
  strokeStyle: string | number | CanvasGradient | CanvasPattern
  globalAlpha: number
  lineWidth: number
  font: string
  textBaseline: string
  textAlign: string
  clear(): void
  clearRect(x: number, y: number, width: number, height: number): void
  fillRect(x: number, y: number, width: number, height: number): void
  strokeRect(x: number, y: number, width: number, height: number): void
  fillCircle(x: number, y: number, radius: number, fill?: string | number): void
  strokeCircle(x: number, y: number, radius: number): void
  fillCircleRgb565(x: number, y: number, radius: number, color: number): void
  fillTriangleRgb565(
    x0: number,
    y0: number,
    x1: number,
    y1: number,
    x2: number,
    y2: number,
    color: number,
  ): void
  fillCirclesRgb565(
    xs: ArrayLike<number>,
    ys: ArrayLike<number>,
    radius: number,
    colors: ArrayLike<number>,
    count?: number,
  ): void
  fillCirclesRgb565Uniform(
    xs: ArrayLike<number>,
    ys: ArrayLike<number>,
    radius: number,
    color: number,
  ): void
  /**
   * Batched opaque triangles as ONE recorded present command. `order[0..count)`
   * indexes the coordinate/colour arrays in paint (depth) order; colours are
   * authored 0xRRGGBBAA. Replaces per-triangle fillTriangleRgb565 loops whose
   * per-command record/dispatch overhead dominates at hundreds of triangles.
   */
  fillTrianglesRgb565Sorted(
    x0s: ArrayLike<number>,
    y0s: ArrayLike<number>,
    x1s: ArrayLike<number>,
    y1s: ArrayLike<number>,
    x2s: ArrayLike<number>,
    y2s: ArrayLike<number>,
    colors: ArrayLike<number>,
    order: ArrayLike<number>,
    count?: number,
  ): void
  beginPath(): void
  arc(x: number, y: number, radius: number, startAngle: number, endAngle: number, counterclockwise?: boolean): void
  arcTo(x1: number, y1: number, x2: number, y2: number, radius: number): void
  ellipse(x: number, y: number, radiusX: number, radiusY: number, rotation: number, startAngle: number, endAngle: number, counterclockwise?: boolean): void
  roundRect(x: number, y: number, width: number, height: number, radii?: number | CanvasRadius | readonly (number | CanvasRadius)[]): void
  bezierCurveTo(cp1x: number, cp1y: number, cp2x: number, cp2y: number, x: number, y: number): void
  quadraticCurveTo(cpx: number, cpy: number, x: number, y: number): void
  moveTo(x: number, y: number): void
  lineTo(x: number, y: number): void
  rect(x: number, y: number, width: number, height: number): void
  closePath(): void
  fill(fillRule?: 'nonzero' | 'evenodd'): void
  fill(path: Path2D, fillRule?: 'nonzero' | 'evenodd'): void
  stroke(path?: Path2D): void
  clip(fillRule?: 'nonzero' | 'evenodd'): void
  clip(path: Path2D, fillRule?: 'nonzero' | 'evenodd'): void
  save(): void
  restore(): void
  setTransform(a: number, b: number, c: number, d: number, e: number, f: number): void
  resetTransform(): void
  transform(a: number, b: number, c: number, d: number, e: number, f: number): void
  scale(x: number, y: number): void
  translate(x: number, y: number): void
  rotate(radians: number): void
  setLineDash(segments: readonly number[]): void
  getLineDash(): number[]
  fillText(text: string, x: number, y: number, maxWidth?: number): void
  strokeText(text: string, x: number, y: number, maxWidth?: number): void
  // Width in px of `text` in the context's CURRENT font.
  measureText(text: string): TextMetrics
  // Offset from fillText's y anchor to the vertical CENTRE of the text's ink.
  // fillText anchors the top of the line box, which carries ascender and
  // descender the glyphs do not fill, so subtracting half the font size sags.
  measureTextInkCenter(text: string): number
  // Clips every draw that follows to the rectangle (intersected with any clip
  // already pushed) until the matching popClip. flush() drops clips still pushed.
  // A draw under a clip never stands in for the display's backdrop prefill, so a
  // canvas repainted in clipped regions keeps exactly the pixels it left there.
  pushClip(x: number, y: number, width: number, height: number): void
  popClip(): void
  // A second copy of the canvas's pixels, for a picture drawn in layers:
  // storeBackground copies the rectangle (under any clip) into it, and
  // restoreBackground copies it back over the canvas, so a region can be
  // repainted from the layers below without redrawing them.
  storeBackground(x: number, y: number, width: number, height: number): void
  restoreBackground(x: number, y: number, width: number, height: number): void
  drawImage(image: GeaEmbeddedImage, dx: number, dy: number): void
  drawImage(image: GeaEmbeddedImage, dx: number, dy: number, width: number, height: number): void
  drawImage(image: GeaCanvasElement, dx: number, dy: number): void
  drawImage(image: GeaCanvasElement, dx: number, dy: number, width: number, height: number): void
  drawImage(
    image: GeaCanvasElement | GeaEmbeddedImage | OffscreenCanvas,
    sx: number,
    sy: number,
    sw: number,
    sh: number,
    dx: number,
    dy: number,
    dw: number,
    dh: number,
  ): void
  // Draw an image masked to a circle inscribed in the destination box. Lets an
  // OPAQUE image (a JPEG, which has no alpha channel) render as a round tile
  // with no alpha plane: the blit skips the pixels outside the shape rather
  // than blending them. A square opaque tile would otherwise paint its
  // corners over whatever it overlaps.
  drawImageCircle(
    image: GeaEmbeddedImage,
    dx: number,
    dy: number,
    width: number,
    height: number,
  ): void
  drawImageRotated90CW(
    image: GeaEmbeddedImage,
    dx: number,
    dy: number,
    width: number,
    height: number,
  ): void
  drawImageTiledX(image: GeaEmbeddedImage, dx: number, dy: number, width: number): void
  /**
   * Allocate once and write panel-order RGB565 words directly into data16.
   * For packed assets use native565(word), and standard565(word) before channel arithmetic.
   * Non-RGB565 displays convert the 16-bit image at presentation.
   */
  createImageData565(width: number, height: number): ImageData565
  /**
   * How many display buffers a frame can be rendered into in place; 0 where it
   * cannot (no swap buffers, a non-RGB565 display, the browser).
   */
  panelBufferCount(): number
  /**
   * An `ImageData565` whose `data16` is display buffer `index` itself: write a
   * whole frame there and `putImageData` it at (0, 0) without a copy. Make one
   * per buffer, once; each frame draw into the one `acquirePanelBuffer` names.
   */
  createPanelImageData565(index: number): ImageData565
  /**
   * Waits until the display has released the buffer the next frame draws into
   * and returns its index, or -1 when frames cannot be drawn in place. The
   * frame must repaint every pixel: the buffer holds an older frame.
   */
  acquirePanelBuffer(): number
  /** Draw an `ImageData565` with its top-left corner at (dx, dy): one blit. */
  putImageData(image: ImageData565, dx: number, dy: number): void
  /**
   * Draw a whole `ImageData565` scaled into the (dx, dy, width, height) box,
   * opaque like `putImageData`. At full opacity an exact 2× draw repeats each pixel
   * in a 2×2 block. On a board with a pixel-processing accelerator
   * (the ESP32-P4 / S31 PPA) the scale is done in hardware, so an app can
   * render at a low resolution and present it full size for free.
   *
   * A `globalAlpha` below 1 shows the image at that alpha over a backdrop of
   * the `fillStyle` colour, as a fade to that colour does. The colour is mixed
   * into the image before it is scaled (on the accelerator too), so drawing it
   * again under a clip gives exactly the pixels the whole draw gave there.
   */
  // At 8× and full opacity, bilinearBlocksOnFill selects a hardware resize
  // or bilinear sampling at 2×2 block centres. Clear to the current fillStyle
  // first: flat blocks of that colour may be skipped.
  drawImageData(image: ImageData565, dx: number, dy: number, width: number, height: number, bilinearBlocksOnFill?: boolean): void
  /**
   * Repaint the whole canvas from code, a strip of rows at a time: `paint` is
   * called from the top down with `rows` rows starting at `y`, and fills
   * `pixels` with that many canvas widths of standard RGB565 words. Whatever
   * the batch drew before is covered; what it draws afterwards lands on top.
   *
   * On a display that is sent in strips, a batch's `paint` runs inside
   * `endBatch()`, straight into the transfer buffers, so a full-screen effect
   * needs no frame buffer. `paint` may run again for the same frame (a
   * screenshot does), so it must only read what it draws from, and `pixels` is
   * valid only during the call.
   *
   * `changed` names the rows that differ from the last `drawRows`, as up to four
   * pairs of a first row and the row after the last. A display then sends only
   * those, but `paint` may still be asked for any other row.
   */
  drawRows(paint: (pixels: Uint16Array, y: number, rows: number) => void, changed?: Int32Array): void
  /** Draw only the dirty rectangle of an `ImageData565`, at (dx + dirtyX, dy + dirtyY). */
  putImageData(
    image: ImageData565,
    dx: number,
    dy: number,
    dirtyX: number,
    dirtyY: number,
    dirtyWidth: number,
    dirtyHeight: number,
  ): void
  flush(): void
  beginBatch(): void
  endBatch(): void
}

export interface DisplayFlushConfig {
  rows: number
  depth: number
}

export interface DisplayMemoryConfig {
  commandBufferCommands?: number
  backgroundCache?: boolean
}

// E-paper refresh policy + custom waveforms. All fields optional — omitted
// fields keep their current value. LUTs are the panel controller's raw
// 159-byte waveform tables ([] restores the board's vendor default).
// fastStreakWindowMs: updates arriving within this window of the previous
// refresh use the fast waveform; 0 disables fast mode. No-op on boards
// without an e-paper panel (and on web).
export interface DisplayEpaperRefreshConfig {
  fullRefreshEveryPartials?: number
  fullRefreshHardCapPartials?: number
  fastStreakWindowMs?: number
  partialLut?: number[]
  fastLut?: number[]
  /**
   * Render the framebuffer in 4-level grayscale (white / light grey / dark
   * grey / black) on e-paper panels that support it (e.g. SSD1681). Gray mode
   * trades the fast partial waveform for a slower full refresh (~1 s) that
   * drives 4 reflectance levels instead of 1-bit dithering. No-op on boards
   * without grayscale support. Omit to leave the current mode unchanged.
   */
  grayscale?: boolean
  /**
   * Whether a partial update that covers the whole screen (e.g. an e-reader
   * page turn) is promoted to a flashing full refresh. A reading app that
   * prefers flash-free page turns sets false and relies on
   * fullRefreshEveryPartials to clear ghosting. Omit to leave unchanged.
   */
  fullOnCover?: boolean
  /**
   * Per-pixel drive on e-paper panels that support it (SSD1681). Instead of
   * running the partial waveform over the whole image, only pixels whose
   * value changed are driven, in short ~20 ms scans that repeat until each
   * has had its pulses; the panel's analog supply is off whenever nothing is
   * left to drive. Motion is faster, at the cost of slightly lighter blacks;
   * the board's docs give its measured scan rate. Turning it off finishes
   * the pulses in flight and returns to the waveform without a flash. While
   * it is on, epaperFullRefresh() re-drives every pixel for its full pulse
   * budget, which clears leftover gray without flashing; the driver still
   * runs a flashing full refresh by itself (see pixelDriveCleanScans and
   * pixelDriveHardCapScans). Ignored while grayscale is on.
   * Omit to leave unchanged.
   */
  pixelDrive?: boolean
  /**
   * Pixel drive's cleaning flash, counted in scans: once this many scans have
   * run since the last full refresh, the next moment nothing is left to drive
   * gets a flashing full refresh, which clears the ghosting short drives build
   * up. Continuous animation postpones it; pixelDriveHardCapScans bounds that.
   * 0 turns it off. The board sets the default (2400 on the Waveshare
   * ESP32-S3-ePaper-1.54). Omit to leave unchanged. Counted in whole scans: a
   * fraction rounds up, values above 2147483647 clamp to it, and a negative,
   * NaN or infinite value is ignored.
   */
  pixelDriveCleanScans?: number
  /**
   * The bound on pixelDriveCleanScans: once this many scans have run since the
   * last full refresh, the flash runs even while pixels are still being
   * driven, so a non-stop animation is still cleaned. 0 turns the bound off,
   * so only an idle screen is cleaned. The board sets the default (7200 on the
   * Waveshare ESP32-S3-ePaper-1.54). Omit to leave unchanged. Same whole-scan
   * rules as pixelDriveCleanScans.
   */
  pixelDriveHardCapScans?: number
}

export type DisplayOrientation =
  'portrait-primary' | 'portrait-secondary' | 'landscape-primary' | 'landscape-secondary'

export type DisplayOrientationSupport = DisplayOrientation | 'portrait' | 'landscape' | 'all'

/**
 * How far system UI drawn over the app reaches in from each edge, in CSS px:
 * a status bar, a notch, a home indicator. Lay content out inside these
 * insets. The same values CSS reads as `env(safe-area-inset-*)`; all 0 where
 * nothing overlaps the app.
 */
export interface SafeAreaInsets {
  readonly top: number
  readonly right: number
  readonly bottom: number
  readonly left: number
}

export type DisplayPixelFormat = 'rgb565' | 'rgb888' | 'rgb8888' | 'argb8888'

export interface DisplayController {
  readonly ctx: CanvasRenderingContext2D
  /** Logical viewport width in px after the current display orientation is applied. */
  readonly width: number
  /** Logical viewport height in px after the current display orientation is applied. */
  readonly height: number
  /** Physical panel width in px before display orientation is applied. */
  readonly nativeWidth: number
  /** Physical panel height in px before display orientation is applied. */
  readonly nativeHeight: number
  orientation: DisplayOrientation
  supportedOrientations: DisplayOrientationSupport[]
  autoRotate: boolean
  pixelFormat: DisplayPixelFormat
  /** Physical panel corner radius in pixels, independent of safe-area insets. */
  readonly cornerRadius: number
  /** Nominal #rrggbb panel colors. Empty for continuous color. */
  readonly palette: string[]
  /** Typical full refresh time in milliseconds, or zero when unspecified. */
  readonly refreshTime: number
  readonly panelPixelFormat: DisplayPixelFormat
  readonly supportedPixelFormats: DisplayPixelFormat[]
  /** The current safe-area insets (see SafeAreaInsets). Read it again after the system UI changes. */
  readonly safeAreaInsets: SafeAreaInsets
  getBrightness(): number
  setBrightness(brightness: number): void
  getOrientation(): DisplayOrientation
  setOrientation(orientation: DisplayOrientation): void
  getSupportedOrientations(): DisplayOrientationSupport[]
  setSupportedOrientations(
    orientations: DisplayOrientationSupport | DisplayOrientationSupport[],
  ): void
  getAutoRotate(): boolean
  setAutoRotate(enabled: boolean): void
  /**
   * Opt into tearing sync (TE/VBlank). When enabled on a board that wires a TE
   * line, frames are aligned to the panel's vertical blank so pans and animations
   * present without tearing. No-op on boards without a TE line. Off by default.
   */
  setVSync(on: boolean): void
  /**
   * Opt into the large-static-text raster cache. When enabled, big text
   * (font-size ≳ 40px — HUD badges, clocks, counters) is rasterized to a coverage
   * sprite once and blitted on subsequent frames instead of re-running the glyph
   * rasterizer every frame. Saves CPU/power when large text shares dirty regions
   * with moving content; no effect on small UI text. Off by default.
   */
  setTextRasterCache(on: boolean): void
  /**
   * Declare that text always draws over ONE solid color (0xRRGGBB). On packed
   * 4-bit grayscale targets (e-paper) each glyph is then pre-blended against
   * that backdrop once and stamped as straight byte copies — no per-pixel
   * framebuffer read or blend. Glyphs whose color equals the backdrop (e.g.
   * inverted rows) automatically fall back to the true blend. Pass a negative
   * value to disable. No-op on full-color targets.
   */
  setTextSolidBackdrop(rrggbb: number): void
  /**
   * Mark the next present as a full-screen change ("damage-all"). The present
   * then skips the dirty-rect diff and its persistent previous-frame copy — both
   * exist only to flush less when little changed, which is pure waste during a
   * full-screen pan (the diff would conclude "everything changed" and full-flush
   * anyway). Call it once per frame while actively panning/animating the whole
   * screen; stop calling it when motion settles so idle gets the cheap diff back.
   */
  invalidate(): void
  getPixelFormat(): DisplayPixelFormat
  setPixelFormat(format: DisplayPixelFormat): void
  getPanelPixelFormat(): DisplayPixelFormat
  getSupportedPixelFormats(): DisplayPixelFormat[]
  getDevicePixelRatio(): number
  setDevicePixelRatio(devicePixelRatio: number): void
  getFrameIntervalMs(): number
  setFrameIntervalMs(intervalMs: number): void
  getFrameRate(): number
  setFrameRate(fps: number): void
  setAA(samples: number): void
  setFlushConfig(config: DisplayFlushConfig): void
  setMemoryConfig(config: DisplayMemoryConfig): void
  setEpaperRefreshConfig(config: DisplayEpaperRefreshConfig): void
  epaperFullRefresh(): void
  /**
   * Turn the panel off (display-off + sleep-in on panels that have it, backlight
   * off elsewhere) and stop presenting frames. The app keeps running and still
   * receives input, timers and host events, so it can call wake() on its own.
   * No-op on targets without a controllable panel.
   */
  sleep(): void
  /** Power the panel back on and present the current frame. */
  wake(): void
  /** False between sleep() and wake(). Always true on targets without panel power control. */
  awake(): boolean
}

export declare const Display: DisplayController

export interface EmbeddedMemoryStats {
  internalFree: number
  internalLargestFreeBlock: number
  internalMinimumFree: number
  psramFree: number
  currentTaskStackHighWaterMark: number
  allocationSramCount: number
  allocationPsramCount: number
  allocationSramBytes: number
  allocationPsramBytes: number
  allocationSramPeakBytes: number
  allocationPsramPeakBytes: number
}

export interface EmbeddedMemoryConfig {
  geaMainStackBytes: number
  geaInitStackBytes: number
  appFrameStackWords: number
  appFrameStackBytes: number
  displayFlushConfiguredRows: number
  displayFlushConfiguredDepth: number
  displayFlushBufferMaxBytes: number
  displayFlushRows: number
  displayFlushDepth: number
  displayFlushBufferBytes: number
}

export interface MemoryController {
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
  stats(): EmbeddedMemoryStats
  config(): EmbeddedMemoryConfig
  // Typed arrays and other allocations made between these two calls prefer
  // fast on-chip RAM (ESP32-S3 SRAM instead of PSRAM), for tables read at
  // random per pixel. `bytes` is how much room to make: the display may give
  // up some internal staging for it. No-ops where there is one kind of RAM.
  beginInternal(bytes: number): void
  endInternal(): void
}

export declare const Memory: MemoryController

export interface InputController {
  // Reads-and-clears the one-shot back-button-pressed flag. Set by the
  // platform launcher-button task. Apps poll this in their rAF loop and dismiss overlays.
  consumeBackButton(): boolean
}

export declare const Input: InputController

export type GpioMode = 'input' | 'output' | 'openDrain'
export type GpioPull = 'none' | 'up' | 'down' | 'both'
export type GpioEdge = 'none' | 'rising' | 'falling' | 'both'

export interface GpioOptions {
  /** Defaults to 'input'. */
  mode?: GpioMode
  /** An input's internal pull resistor. Defaults to 'none'. */
  pull?: GpioPull
  /** Which edges call `onChange`. Defaults to 'both' when `onChange` is given. */
  edge?: GpioEdge
  /** Called on the app thread with the level after an edge. */
  onChange?: (value: boolean) => void
  /**
   * Poll every this many milliseconds instead of using the pin's edge
   * interrupt. Leave it out: inputs are interrupt-driven by default.
   */
  poll?: number
}

/**
 * One digital pin. Inputs with an `onChange` are interrupt-driven: the edge
 * interrupt only marks the pin, and `onChange` runs on the app thread at the
 * start of the next frame. Throws when the pin cannot be opened in that mode
 * (a pin the chip does not have, a pin already open, a target with no GPIO).
 *
 * ```ts
 * const led = new Gpio(2, { mode: 'output' })
 * const key = new Gpio(14, { pull: 'up', onChange: (high) => led.write(!high) })
 * ```
 *
 * Shares its native backend with the ECMA-419 `Digital` class. The static
 * pin-number calls are the older API and keep working.
 */
export declare class Gpio {
  constructor(pin: number, options?: GpioOptions)
  readonly pin: number
  /** The pin's level; for an output, the level it drives. */
  read(): boolean
  write(value: boolean): void
  /** Releases the pin and its interrupt. */
  close(): void

  // Each answers "did this board do it": a pin the chip does not have, or a
  // target with no GPIO, reports false rather than throwing.
  static configureOutput(pin: number): boolean
  static configureInput(pin: number, pullUp: boolean): boolean
  static write(pin: number, level: boolean): boolean
  static read(pin: number): boolean
}

export interface DigitalOptions<Target = undefined> {
  pin: number
  /** Digital.Input, InputPullUp, InputPullDown, InputPullUpDown, Output or OutputOpenDrain. */
  mode: number
  /** Digital.Rising, Digital.Falling, or both OR'd; required with onReadable. */
  edge?: number
  /** Called with `this` = the Digital after an edge. */
  onReadable?: (this: Digital<Target>) => void
  /** Any value, kept as `target` for the callback. */
  target?: Target
  /** GeaStack extension: poll every this many milliseconds instead of using the interrupt. */
  poll?: number
  /** Only 'number' is supported. */
  format?: string
}

/**
 * ECMA-419 Digital IO class, as on Moddable: the same native backend as
 * `Gpio`, so an input with an `edge` is interrupt-driven and `onReadable`
 * runs on the app thread.
 *
 * ```ts
 * const button = new Digital({
 *   pin: 0,
 *   mode: Digital.InputPullUp,
 *   edge: Digital.Rising | Digital.Falling,
 *   onReadable() { console.log(this.read()) },
 * })
 * ```
 */
export declare class Digital<Target = undefined> {
  static readonly Input: number
  static readonly InputPullUp: number
  static readonly InputPullDown: number
  static readonly InputPullUpDown: number
  static readonly Output: number
  static readonly OutputOpenDrain: number
  static readonly Rising: number
  static readonly Falling: number
  constructor(options: DigitalOptions<Target>)
  readonly target: Target | undefined
  format: string
  /** 0 or 1. */
  read(): number
  write(value: number): void
  close(): void
}

/**
 * The board's named physical buttons. A press arrives as a `keydown`/`keyup`
 * whose `code` is the button's name and whose `key`/`keyCode` are its default
 * key alias, so `onKeyDown={e => { if (e.code === 'Boot') ... }}` listens to
 * one button, and an app that only knows `Escape`/`Enter` still works. Names
 * are the silkscreen's, in PascalCase: 'Boot', 'Power', 'Key1'. This lists
 * them; a board with no buttons reports count() 0.
 */
export interface ButtonsController {
  count(): number
  /** The button's name ('Boot'), or '' past count(). */
  code(index: number): string
  /** Its default key alias ('Escape'), or '' when it has none. */
  key(index: number): string
  /**
   * Its GPIO, or -1 for a button that is not one (a PMU's power key). A
   * `Gpio` or `Digital` can open this pin as an input next to the key events.
   */
  pin(index: number): number
  /** Whether the named button is held right now; false for an unknown name. */
  pressed(code: string): boolean
}

export declare const Buttons: ButtonsController

export interface UartOptions {
  tx: number
  rx: number
  baudRate: number
  /** Receive/transmit queue bytes. Defaults to 4096 each. */
  rxBufferSize?: number
  txBufferSize?: number
}

/** Hardware UART, 8 data bits, no parity, one stop bit (8N1). */
export interface UartController {
  /** Claims a free controller and pins. False on conflict/invalid configuration. */
  open(port: number, options: UartOptions): boolean
  isOpen(port: number): boolean
  close(port: number): void
  /** Nonblocking read into the supplied view; returns bytes read, or -1 on error. */
  read(port: number, buffer: Uint8Array): number
  /** Nonblocking whole-buffer enqueue; 0 means backpressure, -1 means error. */
  write(port: number, buffer: Uint8Array): number
  /** Queued readable bytes, or -1 when unavailable. */
  available(port: number): number
  /** Writable queue capacity, or -1 when unavailable. */
  writable(port: number): number
}

export declare const Uart: UartController

/** ESP-NOW v2 datagrams; addresses are six-byte MACs. Unsupported targets return false/-1. */
export interface EspNowController {
  /** Integer quarter-dBm cap, 8..84; fails on closed/borrowed radios. The SDK quantizes it. */
  setMaxTxPower(quarterDbm: number): boolean
  /** Actual cap in quarter-dBm, or -1 when unavailable. */
  getMaxTxPower(): number
  /**
   * Channel 0 borrows running Wi-Fi. Other channels claim an idle radio.
   * Default 54; rates 24/36/54 use OFDM, 65 uses HT20 MCS7.
   * ESP32-S31 also accepts 115 for HE20 MCS9 short GI (nominal 114.7 Mbps).
   * Unsupported rates/protocols return false without changing a borrowed radio.
   */
  open(channel: number, rateMbps?: number): boolean
  isOpen(): boolean
  /** True when the previous radio send has completed. */
  canSend(): boolean
  close(): void
  /** Optional key is a 16-byte LMK; omit only for unencrypted traffic. */
  addPeer(address: Uint8Array, key?: Uint8Array): boolean
  /** Whole datagram admission: bytes, 0 when busy, -1 for invalid/unavailable. */
  send(address: Uint8Array, bytes: Uint8Array): number
  /** source must be 6 bytes, buffer at least 1470. Returns received length, 0, or -1. */
  receive(source: Uint8Array, buffer: Uint8Array): number
}
export declare const EspNow: EspNowController

export interface Ieee802154Options {
  /** 11 to 26, in the 2.4 GHz band. */
  channel: number
  /** The network's PAN id. Defaults to 0xffff, the broadcast PAN. */
  panId?: number
  /** This radio's 16-bit address in that PAN. Defaults to 0xffff, none. */
  address?: number
  /** Transmit power in dBm. Defaults to 10. */
  transmitPower?: number
  /** Receive every frame on the channel, not only those for this PAN and address. */
  promiscuous?: boolean
}

/**
 * What became of the frame handed to send(). 'sent' went out without asking
 * for an acknowledgement; 'busy' found the channel taken and was not sent.
 */
export type Ieee802154SendStatus = 'none' | 'pending' | 'sent' | 'acknowledged' | 'busy' | 'unacknowledged' | 'failed'

/**
 * The IEEE 802.15.4 radio Thread and Zigbee run on, at the level of its own
 * frames: a frame is the MAC header and payload, without the two checksum bytes
 * the radio adds and checks. The Thread and Zigbee protocols are not included.
 * Boards without the radio return false/-1.
 */
export interface Ieee802154Controller {
  /** Whether this firmware has the radio. */
  available(): boolean
  open(options: Ieee802154Options): boolean
  isOpen(): boolean
  close(): void
  setChannel(channel: number): boolean
  /** This radio's own 64-bit address, first byte first on the air; empty while closed. */
  extendedAddress(): Uint8Array
  /** Whole frame, at most 125 bytes: its length, 0 while one is still going out, -1 for invalid/closed. */
  send(frame: Uint8Array): number
  sendStatus(): Ieee802154SendStatus
  /** The buffer holds at least 125 bytes. Returns the frame's length, 0 when none is waiting, -1 when closed. */
  receive(buffer: Uint8Array): number
  /** Signal strength in dBm and link quality (0 to 255) of the frame receive() last returned. */
  rssi(): number
  lqi(): number
  /** Frames lost because receive() was not called often enough. */
  dropped(): number
  /** Starts measuring how busy the channel is, for 1 to 1000 ms (default 10). Nothing is received meanwhile. */
  measureEnergy(milliseconds?: number): boolean
  /** The strongest signal of the last measurement in dBm; NaN until it has finished. */
  energy(): number
}
export declare const Ieee802154: Ieee802154Controller

/**
 * The board's memory card as a USB drive on the computer its USB device port is
 * plugged into. While it runs the card belongs to the computer: files under
 * /sdcard cannot be opened, so close them before start().
 */
export interface UsbDriveController {
  /** Whether this board has a USB device port and a card slot. */
  available(): boolean
  /** False when there is no card, or no such port. */
  start(): boolean
  /** Ends the drive and gives the card back to the app. Eject it on the computer first. */
  stop(): void
  isRunning(): boolean
  /** Whether a computer is using the port. */
  connected(): boolean
}
export declare const UsbDrive: UsbDriveController

/**
 * A Bluetooth loudspeaker: a phone or computer pairs with the board and plays
 * through it. This is Classic Bluetooth, which cannot be built together with the
 * Bluetooth LE APIs (`BLE`, `BLEServer`, `PhoneLink`).
 */
export interface BluetoothSpeakerController {
  /** Whether this firmware can be a Bluetooth speaker. */
  available(): boolean
  /** Shows up under this name on phones nearby, which pair without a code. */
  start(name: string): boolean
  stop(): void
  isRunning(): boolean
  connected(): boolean
  playing(): boolean
  /** The connected phone's own name. */
  device(): string
  /** What is playing, where the phone tells; '' otherwise. */
  title(): string
  artist(): string
  album(): string
  /** Asks the phone; false when none is connected. */
  play(): boolean
  pause(): boolean
  next(): boolean
  previous(): boolean
  /** 0 to 100, kept in step with the phone's own volume control. */
  volume(): number
  setVolume(percent: number): void
  /** Changes whenever anything above does, so a screen can poll one number. */
  seq(): number
}
export declare const BluetoothSpeaker: BluetoothSpeakerController

export interface LoRaRadioOptions {
  /** Carrier frequency in Hz. */
  frequency: number
  /** 5–12, default 7. */
  spreadingFactor?: number
  /** Bandwidth in Hz, default 125000. */
  bandwidth?: number
  /** Denominator of 4/5 through 4/8, default 5. */
  codingRate?: number
  /** Output power in dBm, default 10. */
  transmitPower?: number
  /** Symbols, default 8. Use at least 12 for SF5 or SF6. */
  preambleLength?: number
  /** One byte, default 0x12. */
  syncWord?: number
  /** Payload CRC, default true. Independent of secure authentication. */
  crc?: boolean
}
export interface LoRaRawOptions extends LoRaRadioOptions {
  address?: never
  key?: never
}
export interface LoRaSecureOptions extends LoRaRadioOptions {
  /** 1–16 ASCII letters, digits, underscores or hyphens. */
  address: string
  /** Dedicated random 32-byte shared secret. Rotate after erasing counter storage. */
  key: Uint8Array
}
/** from is empty in raw mode. Secure addresses are authenticated by the shared key. */
export interface LoRaPacket { from: string; data: Uint8Array; rssi: number; snr: number }
export interface LoRaWANPacket { data: Uint8Array; port: number }
/** EUIs are 8 bytes, MSB first. Keys are 16 bytes. Supply nwkKey only for 1.1. */
export interface LoRaWANOptions {
  region: 'EU868' | 'US915' | 'AU915' | 'AS923' | 'AS923_2' | 'AS923_3' | 'AS923_4' | 'KR920' | 'IN865'
  /** US915/AU915 channel bank 1–8. Omit for all channels. */
  subBand?: number
  joinEui: Uint8Array
  devEui: Uint8Array
  appKey: Uint8Array
  nwkKey?: Uint8Array
}
/** LoRa and LoRaWAN share a FIFO with one active operation and eight waiting.
 * Each request snapshots its bytes. A full queue rejects the newest request.
 * Close the current mode before switching. Failures do not cancel later requests.
 * onMessage replaces the current handler and returns an unsubscribe function. */
export interface LoRaWANController {
  joined(): boolean
  join(options: LoRaWANOptions): Promise<void>
  send(port: number, bytes: Uint8Array, confirmed?: boolean): Promise<void>
  close(): Promise<void>
  onMessage(handler: (packet: LoRaWANPacket) => void): () => void
}
export declare const LoRaWAN: LoRaWANController

/** LoRa and LoRaWAN share a FIFO with one active operation and eight waiting.
 * Each request snapshots its bytes. A full queue rejects the newest request.
 * Close the current mode before switching. Failures do not cancel later requests.
 * onMessage replaces the current handler and returns an unsubscribe function. */
export interface LoRaController {
  available(): boolean
  open(options: number | LoRaRawOptions | LoRaSecureOptions): Promise<void>
  /** Secure mode only. 1–194 bytes. */
  sendTo(address: string, bytes: Uint8Array): Promise<void>
  send(bytes: Uint8Array): Promise<void>
  close(): Promise<void>
  onMessage(handler: (packet: LoRaPacket) => void): () => void
}
export declare const LoRa: LoRaController

export interface LedController {
  // A WS2812/NeoPixel strand on one pin — what "the onboard LED" is on most
  // modern ESP32 modules.
  //
  // set() is the default and usually the only call an app needs: it attaches
  // the pin if it is not already attached, writes the colour and clocks it out.
  // off() is set() with black, which is what "off" means on a WS2812.
  set(pin: number, r: number, g: number, b: number): boolean
  off(pin: number): boolean
  // The multi-pixel path, for a real strand where one transmit per frame beats
  // one per pixel. show() returns once the strand has latched the buffer.
  attach(pin: number, count: number): boolean
  setPixel(index: number, r: number, g: number, b: number): boolean
  show(): boolean
  // Hand the RMT channel back; the ESP32-S3 has four.
  detach(): void
}

export declare const Led: LedController

export interface ClockController {
  /** Set wall time and persist to the board RTC when present. */
  setEpochMs(timestamp: number): boolean

  // Milliseconds since the Unix epoch from the platform real-time clock
  // (gettimeofday). Reflects a host-set time (GEADEV SETTIME / the companion
  // app on launch). It reads the same system clock as Date.now(), which on
  // ESP32 jumps when the time is set (PhoneLink CTS, SNTP, SETTIME); measure
  // intervals with performance.now(). Returns a small value (< ~1.6e12)
  // before the device clock has ever been set.
  epochMs(): number
}

export declare const Clock: ClockController

export interface ProfilerController {
  // Monotonic microseconds from the platform high-resolution timer. Intended for
  // temporary app/runtime instrumentation; use Date.now() or Clock.epochMs() for
  // user-visible time.
  nowUs(): number
  /** Raw CPU cycle count (single register read; far cheaper than nowUs). 32-bit, wraps ~18s at 240MHz. */
  nowCycles(): number
}

export declare const Profiler: ProfilerController

export interface GeaLocalStorage {
  // Browser-compatible localStorage: a synchronous key/value store that PERSISTS
  // across reboots / power cycles (backed by NVS on device). Reached through the
  // global `localStorage` — no import. Safe to read/write from anywhere,
  // including a store's init(). getItem returns '' for a missing key.
  readonly length: number
  getItem(key: string): string
  setItem(key: string, value: string): void
  removeItem(key: string): void
  clear(): void
  key(index: number): string
}

declare global {
  const localStorage: GeaLocalStorage
}

export interface BatteryController {
  /** External power is present. */
  charging(): boolean

  // Battery charge percentage (0-100) read from the platform PMU.
  level(): number
}

export declare const Battery: BatteryController

/**
 * Cryptography for device protocols and end-to-end links. Hashing, HMAC, HKDF,
 * AES-CTR and random bytes work everywhere; P-256 key agreement needs the
 * platform (macOS/iOS) -- check p256Supported().
 */
export interface CryptographyController {
  /** SHA-256 digest (32 bytes). */
  sha256(data: Uint8Array): Uint8Array
  /** HMAC-SHA-256 (32 bytes). */
  hmacSha256(key: Uint8Array, data: Uint8Array): Uint8Array
  /** HKDF-SHA-256 (RFC 5869), `length` bytes (at most 8160). */
  hkdfSha256(keyMaterial: Uint8Array, salt: Uint8Array, info: Uint8Array, length: number): Uint8Array
  /** AES-128/192/256 in counter mode with a 16-byte big-endian counter block. Encrypting and decrypting are the same call; empty on a bad key or counter. */
  aesCtr(key: Uint8Array, counter: Uint8Array, data: Uint8Array): Uint8Array
  /** Cryptographically secure random bytes. */
  randomBytes(length: number): Uint8Array
  /** A new P-256 key pair: the 65-byte uncompressed public key (0x04 || X || Y) followed by the 32-byte private scalar, 97 bytes in all. Send the first 65 to the peer. Empty where P-256 is unsupported. */
  p256GenerateKey(): Uint8Array
  /** ECDH: the 32-byte shared secret for our 97-byte key and the peer's 65-byte public key. */
  p256SharedSecret(privateKey: Uint8Array, peerPublicKey: Uint8Array): Uint8Array
  p256Supported(): boolean
}

export declare const Cryptography: CryptographyController

/**
 * Opus decoding: 48 kHz Opus packets (Bluetooth voice recorders, WebRTC) to
 * 16-bit PCM. Supported on macOS/iOS; elsewhere supported() is false and
 * createDecoder() returns 0.
 */
export interface OpusController {
  supported(): boolean
  /** A decoder producing PCM at `sampleRate` (8000-48000) with 1 or 2 channels; 0 when unsupported. It keeps its state between decode() calls, so a stream decoded batch by batch has no seams. */
  createDecoder(sampleRate: number, channels: number): number
  /** Decodes length-prefixed packets (each a 16-bit little-endian byte count, then the packet) to little-endian interleaved 16-bit PCM. */
  decode(decoder: number, packets: Uint8Array): Uint8Array
  destroyDecoder(decoder: number): void
}

export declare const Opus: OpusController

/**
 * Byte-level file access: appends, in-place writes and ranged reads for spools,
 * resumable downloads and media files. Paths are plain filesystem paths.
 */
export interface FilesController {
  /** The app's own writable directory, created on first use (Application Support/<app> on macOS, /sdcard on boards). */
  dataDirectory(): string
  /** mkdir -p. */
  makeDirectory(path: string): boolean
  exists(path: string): boolean
  /** Size in bytes, or -1 when there is no such file. */
  size(path: string): number
  /** At most `length` bytes from `offset`. */
  read(path: string, offset: number, length: number): Uint8Array
  /** Appends, creating the file when missing. */
  append(path: string, bytes: Uint8Array): boolean
  /** Overwrites in place from `offset`, creating the file when missing. */
  writeAt(path: string, offset: number, bytes: Uint8Array): boolean
  truncate(path: string, size: number): boolean
  remove(path: string): boolean
  rename(from: string, to: string): boolean
}

export declare const Files: FilesController

export interface MenuItemOptions {
  label?: string
  /** Runs on the app thread at the start of the next frame. */
  onClick?: () => void
  /** Defaults to true. */
  enabled?: boolean
  /** Shows a checkmark; the app owns the state. */
  checked?: boolean
  /** Defaults to true. */
  visible?: boolean
  /** 'Cmd+Q', 'Cmd+Shift+R', 'Alt+Enter' (Cmd, Shift, Alt/Option, Ctrl). */
  shortcut?: string
  /** An SF Symbol name shown beside the label. */
  symbol?: string
  submenu?: Menu
  /** 'quit' terminates the app natively; the label defaults to "Quit <App>". */
  role?: 'quit'
}

/**
 * One native menu item. A click runs the item's current `onClick` on the app
 * thread at the start of the next frame. Each setter crosses to native only
 * when the value changes, so syncing a menu from app state every frame is
 * cheap. Off macOS items are inert.
 */
export declare class MenuItem {
  constructor(options: MenuItemOptions)
  static separator(): MenuItem
  label: string
  enabled: boolean
  checked: boolean
  visible: boolean
  /** The SF Symbol shown beside the label; '' for none. */
  symbol: string
  submenu: Menu | null
  /** Reassignable: a click runs whichever function is set when it arrives. */
  onClick: (() => void) | null
  /** Runs the current onClick, as a click does. */
  fire(): void
}

/**
 * A native menu: today the right-click menu of the menu bar item
 * (`MenuBar.setMenu`). An item lives in one menu at a time.
 *
 * ```ts
 * const record = new MenuItem({ label: 'Start Recording', onClick: toggle })
 * MenuBar.setMenu(new Menu([
 *   new MenuItem({ label: 'Open', onClick: () => MenuBar.show() }),
 *   MenuItem.separator(),
 *   record,
 *   new MenuItem({ role: 'quit', shortcut: 'Cmd+Q' }),
 * ]))
 * record.label = 'Stop Recording'
 * ```
 */
export declare class Menu {
  constructor(items?: MenuItem[])
  readonly items: readonly MenuItem[]
  append(item: MenuItem): void
  /** Removes every item; the items stay usable. */
  clear(): void
  /** Releases the native menu, its items (and their submenus) and their callbacks. */
  destroy(): void
}

/**
 * Menu bar mode (macOS): install() turns the app into a menu bar extra with an
 * SF Symbol icon and no Dock icon; the app window becomes a panel that drops
 * down under the icon. Frames keep running while it is hidden. Elsewhere
 * supported() is false and the calls do nothing.
 */
export interface MenuBarController {
  supported(): boolean
  /** `symbol` is an SF Symbol name, e.g. "waveform". */
  install(symbol: string): boolean
  setSymbol(symbol: string): void
  shown(): boolean
  show(): void
  hide(): void
  /**
   * The right-click (and control-click) menu of the menu bar item; null
   * restores the built-in "Quit <App>" menu. May be called before install().
   * A left click keeps toggling the panel.
   */
  setMenu(menu: Menu | null): void
  /**
   * A top-level menu `title` in the app's own menu bar (macOS), before the
   * Window menu; a menu titled `Help` goes after Window as the system Help
   * menu (with its search field). Calling it again with the same title replaces it; null
   * removes it. Works in a normal windowed app; `install()` is not needed.
   */
  setAppMenu(title: string, menu: Menu | null): void
  /**
   * Opens the app's help book in Help Viewer (macOS) at the page holding
   * `anchor` (`<a name="anchor">`), or at its start page when omitted. The
   * book is the folder macos.json's `helpBook` names. A no-op elsewhere.
   */
  showHelp(anchor?: string): void
}

export declare const MenuBar: MenuBarController

export interface HapticsController {
  vibrate(durationMs: number, strength?: number): boolean
}

export declare const Haptics: HapticsController

export interface BackgroundSessionController {
  /**
   * Keep the app running while it is off screen. On watchOS this starts a
   * WKExtendedRuntimeSession of the given type -- "physical-therapy" (an
   * hour, sensors included), "self-care", "mindfulness" or "alarm" -- which
   * the app's watchos.json must list under infoPlist.WKBackgroundModes. It
   * has to be started while the app is on screen. False where unsupported.
   */
  start(type: string): boolean
  stop(): void
  /** "unsupported", "idle", "starting", "running", "expiring" or "ended". */
  state(): string
  /** True while a session keeps the app running. */
  active(): boolean
}

export declare const BackgroundSession: BackgroundSessionController

export interface NotifyController {
  // Transient host->app notification channel (e.g. pushed from the companion
  // via GEADEV NOTIFY). text() is the latest message; seq() increments on each
  // post so an app can detect a new one and show a transient banner.
  text(): string
  seq(): number
}

export declare const Notify: NotifyController

/**
 * Device side of phone-notification sync. One BLE link to the user's phone:
 *  - iPhone: Apple Notification Center Service (ANCS). Nothing to install; the
 *    user pairs from iOS Settings > Bluetooth and allows notification sharing.
 *  - Android: the Relay companion app forwards notifications over the Relay
 *    GATT service (see examples/apps/notification-center/relay/PROTOCOL.md).
 * Both arrive as the same event stream. Polled from the frame loop: watch
 * seq(), drain with next(), and read the current event through the getters.
 * Supported on ESP32 boards with BLE; elsewhere state() is "unsupported".
 */
export interface PhoneLinkController {
  /** Start advertising as `name` and accept a phone. */
  start(name: string): void
  stop(): void
  /** "unsupported", "off", "advertising", "pairing", "connected" (link up, not yet streaming) or "ready". */
  state(): string
  /** "ios", "android", or "" with no peer. */
  platform(): string
  peerName(): string
  /** Six-digit passkey to show while pairing needs one, "" otherwise. */
  passkey(): string
  /** Delete every stored bond; the phone has to pair again. */
  forget(): void
  /** The phone's wall clock as epoch ms (CTS on iPhone, the companion on Android); 0 while unknown. */
  phoneTime(): number
  /** Increments every time an event is queued. */
  seq(): number
  /** Pop the next queued event into the current slot; false when the queue is empty. */
  next(): boolean
  /** Current event: "added", "modified" or "removed". */
  kind(): string
  /** Phone-side notification id, unique while the notification exists. */
  uid(): number
  /** Bundle id (iOS) or package name (Android). */
  appId(): string
  appName(): string
  title(): string
  subtitle(): string
  message(): string
  /** Epoch ms of the notification in the phone's local time; 0 when unknown. */
  time(): number
  /** ANCS category: 0 other, 1 incoming call, 2 missed call, 3 voicemail, 4 social, 5 schedule, 6 email, 7 news, 8 health, 9 finance, 10 location, 11 entertainment. */
  category(): number
  /** Bit 0 silent, 1 important, 2 pre-existing, 3 has positive action, 4 has negative action. */
  flags(): number
  positiveLabel(): string
  negativeLabel(): string
  /** Run the notification's positive or negative action on the phone (negative dismisses). */
  performAction(uid: number, positive: boolean): void
}

export declare const PhoneLink: PhoneLinkController

/**
 * Post notifications from the app itself (iOS UNUserNotificationCenter,
 * Android NotificationManager). permission() is "unsupported" elsewhere.
 */
export interface LocalNotificationsController {
  /** "granted", "denied", "undetermined" or "unsupported". */
  permission(): string
  /** Show the system permission prompt; the answer shows up in permission(). */
  requestPermission(): void
  /** Deliver a notification after delaySeconds (0 = now). Returns its id, or 0 when it could not be scheduled. */
  post(title: string, body: string, delaySeconds: number): number
  /** Remove pending and delivered notifications this app posted. */
  cancelAll(): void
}

export declare const LocalNotifications: LocalNotificationsController

/**
 * Phone side of Android notification forwarding. A native foreground service
 * (NotificationListenerService + CompanionDeviceManager) keeps forwarding while
 * the app is closed; this facade configures it and reports its state.
 * supported() is false everywhere but Android.
 */
export interface NotificationRelayController {
  supported(): boolean
  /** Notification access granted in Android settings. */
  listenerEnabled(): boolean
  openListenerSettings(): void
  /** Show the system companion-device chooser for nearby Relay devices. */
  pair(): void
  paired(): boolean
  deviceName(): string
  forget(): void
  /** "off", "connecting" or "connected". */
  link(): string
  enabled(): boolean
  setEnabled(enabled: boolean): void
  /** Comma-separated package names that are never forwarded. */
  mutedApps(): string
  setMutedApps(packagesCsv: string): void
  forwardedCount(): number
  /** Title of the last forwarded notification, "" before the first. */
  lastForwarded(): string
  /** Apps seen posting notifications since install, for building the mute list. */
  appCount(): number
  appIdAt(index: number): string
  appNameAt(index: number): string
  /** Forward a test notification to the paired device. */
  sendTest(): void
}

export declare const NotificationRelay: NotificationRelayController

export interface SimdController {
  // Sums byte windows into a clamped byte grid, vectorized where the chip has
  // SIMD (ESP32-S3 PIE) and an exact scalar loop elsewhere:
  //   dst[dstStart + r*dstStride + x] =
  //     min(255, ((sum over k of src[offsets[k] + r*srcStride + x]) * multiplier) >> shift)
  // for r < rows, x < width, k < windows (at most 8). A call that would read
  // or write outside its arrays does nothing.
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

  // The kernels below work on runs of 16-bit values. Positions are indexes into
  // their arrays; runs that start on a multiple of eight use the vector unit
  // where there is one (ESP32-S3), and every other machine computes the same
  // bits with scalar code. A call that would leave its arrays does nothing.

  // An empty array for the working values of a loop, side by side, one run per
  // value, where the chip reaches it fastest: plain loops over such runs are
  // compiled for the vector unit as well. A board that keeps its heap in
  // external RAM lends its own RAM for it while the array lives, which can
  // halve the time of loops that would otherwise wait for the cache. There is
  // little of it, so ask for the runs in flight and not for large tables. It is
  // rarely free in one piece: two arrays may fit where their sum does not, so
  // ask for the more important one first. Where none is free, and on every
  // other machine, this is `new Int16Array(length)`.
  lanes(length: i32): Int16Array

  // Weaves planes of samples back into rows, eight samples of each at a time:
  //   out[outStart + r*outRow + (g*8 + i)*planes + p] =
  //     lanes[start + r*row + g*step + p*skip + i]
  // for r < rows, g < groups, p < planes (at most 16) and i < 8.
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

  // Doubles a row of RGB565 pixels that lies between two rows of `from`: each
  // pixel of the averaged rows, then its average with the next one. Reads
  // count + 1 pixels of either row, which may be the same, and writes twice
  // `count`. Averages round up and down in turn, which keeps dithered pictures
  // free of lines.
  enlarge565(
    out: Uint16Array,
    outStart: i32,
    from: Uint16Array,
    above: i32,
    below: i32,
    count: i32,
  ): void

  // The same for plain values below 32768, such as opacities.
  enlarge(
    out: Uint16Array,
    outStart: i32,
    from: Uint16Array,
    above: i32,
    below: i32,
    count: i32,
  ): void

  // Lays RGB565 pixels over others, each with its own opacity from 0 to 32.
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

export declare const Simd: SimdController

export interface DeviceControlController {
  // Run a host shell command, return combined stdout+stderr. macOS companion
  // only — drives the device-control + install/uninstall scripts over USB.
  exec(command: string): string
}

export declare const DeviceControl: DeviceControlController

export interface AppsController {
  launch(appId: string): number
}

export declare const Apps: AppsController

export type OscillatorType = 'sine' | 'square' | 'sawtooth' | 'triangle'

export interface AudioParam {
  value: number
  setValueAtTime(value: number, startTime: number): void
}

export interface AudioDestinationNode {}

export interface AudioBuffer {
  readonly sampleRate: number
  readonly length: number
  readonly duration: number
  readonly numberOfChannels: number
  copyFromChannel(
    destination: Float32Array<ArrayBufferLike>,
    channelNumber: number,
    bufferOffset?: number,
  ): void
  copyToChannel(
    source: Float32Array<ArrayBufferLike>,
    channelNumber: number,
    bufferOffset?: number,
  ): void
  getChannelData(channel: number): Float32Array<ArrayBufferLike>
}

export interface AudioBufferSourceNode {
  buffer: AudioBuffer
  connect(destination: AudioDestinationNode): AudioDestinationNode
  start(when?: number): void
  stop(when?: number): void
}

export interface OscillatorNode {
  type: OscillatorType
  frequency: AudioParam
  connect(destination: AudioDestinationNode): AudioDestinationNode
  start(when?: number): void
  stop(when?: number): void
}

export interface AudioContext {
  /** Conservative maximum software buffering delay, in seconds. */
  readonly baseLatency: number
  /** Device buffering estimate in seconds; zero when unavailable. */
  readonly outputLatency: number
  readonly sampleRate: number
  readonly state: 'running' | 'suspended' | 'closed'
  readonly audioWorklet: AudioWorklet
  readonly currentTime: number
  readonly destination: AudioDestinationNode
  createOscillator(): OscillatorNode
  createBuffer(numberOfChannels: number, length: number, sampleRate: number): AudioBuffer
  createBufferSource(): AudioBufferSourceNode
  decodeAudioData(audioData: ArrayBuffer | Uint8Array | GeaAudioBlob): Promise<AudioBuffer>
  createMediaStreamSource(stream: MediaStream): MediaStreamAudioSourceNode
  resume(): Promise<void>
  suspend(): Promise<void>
  close(): Promise<void>
}

export interface AudioContextConstructor {
  new (options?: AudioContextOptions): AudioContext
}

export declare const audioContext: AudioContext

export interface AccelerometerReading {
  x: number
  y: number
  z: number
  tiltX: number
  tiltY: number
  gyroscopeX: number
  gyroscopeY: number
  gyroscopeZ: number
  timestamp: number
}

export interface AccelerometerController {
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
  /**
   * Fused orientation as a unit quaternion (x, y, z, w) that turns device axes
   * -- the axes of acceleration and gyroscope* -- into world axes, world Z up.
   * Apple targets use Core Motion's magnetometer-corrected frame, so the
   * heading does not drift; its zero is arbitrary. All four read 0 where the
   * platform has no sensor fusion.
   */
  readonly attitudeX: number
  readonly attitudeY: number
  readonly attitudeZ: number
  readonly attitudeW: number
  start(): void
  close(): void
  calibrateBias(): void
}

export declare const Accelerometer: AccelerometerController

export interface MagnetometerReading {
  /** Compensated whole microtesla; saturated axes retain their sensor sentinel. */
  x: number
  y: number
  z: number
  /** False for an unavailable sensor or failed I2C read. */
  valid: boolean
  /** Saturated-axis bits: X=1, Y=2, Z=4. Those values are not field strength. */
  saturatedAxes: number
  timestampUs: number
}

export interface MagnetometerController {
  /** Initializes the board's sensors. Idempotent; false when unavailable. */
  open(): boolean
  close(): void
  /** Number of board-defined sensors, whether open or closed. */
  count(): number
  /** Board-defined sensor index, 0 to count() - 1. */
  read(index: number): MagnetometerReading
}
export declare const Magnetometer: MagnetometerController

export type CameraFacing = 'front' | 'back' | 'external'
export type CameraFlashMode = 'off' | 'on' | 'auto' | 'torch'

export interface CameraOpenOptions {
  facing?: CameraFacing
  width?: number
  height?: number
}

export interface CameraDevice {
  readonly id: string
  readonly facing: CameraFacing
}

export interface CameraCaptureOptions {
  mirror?: boolean
}

export interface CameraPhoto {
  readonly imageId: number
  readonly width: number
  readonly height: number
  readonly orientation: number
  dispose(): void
}

export type CameraExposureMode = 'auto' | 'continuous' | 'locked' | 'manual'
export type CameraWhiteBalanceMode = 'auto' | 'continuous' | 'locked'
export type CameraFocusMode = 'auto' | 'continuous' | 'locked'

export interface CameraExposureOptions {
  mode?: CameraExposureMode
  /** Exposure compensation in EV stops (auto/continuous modes). */
  bias?: number
  /** ISO / sensor gain (manual mode). */
  iso?: number
  /** Shutter duration in milliseconds (manual mode). */
  durationMs?: number
}

export interface CameraWhiteBalanceOptions {
  mode?: CameraWhiteBalanceMode
  /** Correlated colour temperature in Kelvin (locked mode). */
  temperature?: number
  /** Green/magenta tint (where supported). */
  tint?: number
}

export interface CameraFocusOptions {
  mode?: CameraFocusMode
  /** Normalized focus point of interest [0..1] (where supported). */
  point?: { x: number; y: number }
}

export interface CameraRecordOptions {
  /** Sink path for the clip (esp32-p4 writes Motion-JPEG). */
  path: string
  /** Target frames per second (default 15). */
  fps?: number
}

export interface CameraClip {
  /** Recorded clip duration in milliseconds. */
  readonly durationMs: number
  /** The sink path the clip was written to. */
  readonly path: string
}

export interface CameraController {
  isAvailable(): boolean
  hasPermission(): boolean
  requestPermission(): Promise<boolean>
  open(options?: CameraOpenOptions | CameraFacing): boolean
  close(): void
  isOpen(): boolean
  readonly facing: CameraFacing
  readonly width: number
  readonly height: number
  readonly orientation: number
  draw(x: number, y: number, destWidth?: number, destHeight?: number): void
  /** Capture a still frame. `capturePhoto` is the preferred alias of `capture`. */
  capture(options?: CameraCaptureOptions): Promise<CameraPhoto>
  capturePhoto(options?: CameraCaptureOptions): Promise<CameraPhoto>
  /** Take the newest encoded JPEG data URL without waiting; empty when no fresh frame is ready. */
  captureFrame(): string
  /** Record a video clip (esp32-p4: Motion-JPEG; iOS movie: later). */
  startRecording(options: CameraRecordOptions): Promise<void>
  stopRecording(): Promise<CameraClip>
  isRecording(): boolean
  setFlash(mode: CameraFlashMode): void
  setZoom(factor: number): void
  setMirror(mirror: boolean): void
  /** Exposure / AE controls. */
  setExposure(options: CameraExposureOptions): void
  /** White balance controls. */
  setWhiteBalance(options: CameraWhiteBalanceOptions): void
  /** Focus controls. */
  setFocus(options: CameraFocusOptions): void
  /** Torch / video light. */
  setTorch(mode: 'off' | 'on' | 'auto', level?: number): void
  /** Switch to another camera by facing or device id (reopens the stream). */
  switchCamera(target: CameraFacing | string): boolean
  getDevices(): CameraDevice[]
}

export declare const Camera: CameraController

export interface GeolocationCoordinates {
  readonly latitude: number
  readonly longitude: number
  readonly altitude: number
  readonly accuracy: number
  readonly altitudeAccuracy: number
  readonly heading: number
  readonly speed: number
}

export interface GeolocationPosition {
  readonly coords: GeolocationCoordinates
  readonly timestamp: number
  readonly hasFix: boolean
}

export interface GeolocationPositionError {
  readonly code: number
  readonly message: string
}

export interface PositionOptions {
  enableHighAccuracy?: boolean
  timeout?: number
  maximumAge?: number
}

export interface GeolocationController {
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

export declare const Geolocation: GeolocationController
export declare const geolocation: GeolocationController

export interface WiFiController {
  accessPointMac(): string
  startCaptivePortal(): boolean
  stopCaptivePortal(): void
  startAccessPoint(ssid: string, password?: string): boolean
  stopAccessPoint(): void

  enabled(): boolean
  setEnabled(enabled: boolean): void
  connected(): boolean
  rssi(): number
  ssid(): string
  ip(): string
  mac(): string
  configure(ssid: string, password: string): void
  waitForConnection(timeoutMs: number): boolean
  startScan(): void
  scanning(): boolean
  scanCount(): number
  scanSsidAt(index: number): string
  scanRssiAt(index: number): number
  scanSecuredAt(index: number): boolean
}

export declare const WiFi: WiFiController
export declare const wifi: WiFiController

export interface ButtonProps {
  class?: ClassValue
  style?: Style
  pressId?: number
  pressValue?: number
  onClick?: PressHandler
  onPress?: PressHandler
  children?: any
}

export interface NativeButtonProps extends DataAttributes, NativeEventAttributes {
  id?: string
  title?: string
  type?: 'button' | 'submit' | 'reset'
  disabled?: boolean
  key?: string | number
  class?: ClassValue
  style?: Style
  ref?: GeaElement | null
  pressId?: number
  pressValue?: number
  children?: any
}

/**
 * `<window>`: a separate, ordinary desktop window showing this element's
 * children, in the same process and the same reactive tree as the rest of the
 * app (so it shares its stores).
 *
 * Mounting the element opens and focuses the window; unmounting it closes the
 * window. The children are laid out against the window's content size, not the
 * main window's, and live-resize relays them out. The element itself takes no
 * space and paints nothing in the tree around it.
 *
 * When the user closes the window (the close button, Cmd-W) it is hidden and
 * `onClose` fires; unmount the element there (`onClose={() => store.close()}`).
 * An element that stays mounted stays hidden until `focus` changes. Changing
 * `focus` -- any new value, e.g. a counter -- brings the window to the front
 * (and shows it again if it was closed); `el.focus()` on a ref does the same.
 * `<glass-split>` as the child gives the window the native split view and
 * toolbar, exactly as it does as the main window's root.
 *
 * `chrome="none"` drops the title bar and its buttons so the app draws its own
 * chrome: the children fill the whole window, the title bar is transparent and
 * untitled, the close/minimize/zoom buttons are hidden, and the window keeps
 * its shadow, rounded corners, edge resizing, Cmd-W/Cmd-M and a dark
 * appearance. It can change while the window is open. Two attributes make the
 * app's chrome work:
 * - `data-window-drag` on an element: a mouse-down on it, or on a descendant
 *   that has no event handler of its own and is not a text field, drags the
 *   window; a double-click there zooms (or minimizes, per the system's
 *   title-bar double-click setting).
 * - `data-window-action="close" | "minimize" | "zoom"` on an element: a click
 *   on it does that to its window. Close is the close button's path, so
 *   `onClose` fires.
 *
 * `data-window-cascade="true"` opens the window the size of the window that has
 * the keyboard, 44 points right of and below it, instead of at its own saved
 * frame: what a further document or browser window does.
 *
 * Events inside the window bubble through the element's JSX ancestors as they
 * would anywhere else in the tree (like a React portal): an ancestor's
 * `onPointerDown`/`onKeyDown` sees them, with coordinates in the window's own
 * space. Stop them on the `<window>` element if an ancestor must not.
 *
 * macOS shows the window (and, for a menu bar app, a Dock icon and app menu
 * while any window is open). Other native targets compile it and show nothing.
 * The browser has no such element: there it is an unknown inline element, so
 * guard it with the platform check the app already uses for Mac-only UI.
 */
export interface NativeWindowProps extends DataAttributes, NativeEventAttributes {
  key?: string | number
  id?: string
  class?: ClassValue
  style?: Style
  ref?: GeaElement | null
  /** Title bar text. */
  title?: string
  /** Initial content size in points (default 960 x 640). */
  width?: number
  height?: number
  /** Smallest content size the user can resize to (default 320 x 240). */
  minWidth?: number
  minHeight?: number
  /** Bring the window to the front whenever this value changes. */
  focus?: number | string
  /** "native" (default): the system title bar. "none": the app draws its own chrome. */
  chrome?: 'native' | 'none'
  /** The user closed the window. The window is hidden; unmount the element. */
  onClose?: (event: Event) => void
  close?: (event: Event) => void
  children?: any
}

/**
 * The native shell's structural elements. `<glass-pane data-pane="sidebar">`
 * gets the sidebar material; each pane's in-flow children fill the pane.
 * `<toolbar-item data-symbol="plus" data-label="Add">` is an SF Symbol button
 * that clicks the element whose id is its `data-action`, or fires its own
 * `onClick` without one; `data-role="sidebar-toggle"` collapses the sidebar.
 * `<toolbar-search>` is the toolbar's search field: it sets its own `value`
 * and fires `onInput` as the user types.
 */
export interface NativeShellProps extends DataAttributes, NativeEventAttributes {
  key?: string | number
  id?: string
  class?: ClassValue
  style?: Style
  ref?: GeaElement | null
  value?: string
  placeholder?: string
  onInput?: (event: InputEvent) => void
  children?: any
}

export interface NativeVirtualListProps extends NativeEventAttributes {
  onScroll?: (event: Event) => void
  id?: string
  class?: ClassValue
  style?: Style
  ref?: GeaElement | null
  children?: any
  momentum?: boolean | string
  itemCount?: number | string
  itemHeight?: number | string
  /** Preferred recycling pool size (default 16). */
  slotCount?: number
  'slot-count'?: number
  /** Rows of different heights: the scrolled height, summed by the app (else item-count times the first slot's). */
  contentHeight?: number | string
  labelPrefix?: string
  showPixels?: boolean | string
  'item-count'?: number | string
  'item-height'?: number | string
  'content-height'?: number | string
  'label-prefix'?: string
  'show-pixels'?: boolean | string
}

export interface InputElementProps {
  class?: ClassValue
  style?: Style
  // macOS uses NSSlider for range, NSButton for radio, and NSSwitch for checkbox.
  // Add data-control="checkbox" for an AppKit checkbox button.
  type?: 'text' | 'password' | 'button' | 'range' | 'checkbox' | 'radio'
  // Optional, because the renderer treats it as one: every reader guards with
  // `if (value && value[0])`, and `applySwitchProps` never reads it at all --
  // a switch's state is `checked`. Requiring it made `<input type="checkbox">`
  // impossible to write. The cost is that a text field with a forgotten value
  // no longer fails to typecheck; the union arm that would keep both is a
  // larger change than the drift being fixed here.
  value?: string
  // Read back off the node by the renderer as attributes, hence the string form
  // alongside the natural one -- `min`/`max` bound the slider, `checked` is the
  // switch's state and is written back on toggle.
  min?: number | string
  max?: number | string
  step?: number | string
  checked?: boolean | string
  disabled?: boolean
  readOnly?: boolean
  name?: string
  placeholder?: string
  autoFocus?: boolean | number
  pressId?: number
  pressValue?: number
  onClick?: PressHandler
  onInput?: (event: InputEvent) => void
  onFocus?: () => void
  onBlur?: () => void
  onKeyDown?: (event: KeyEvent) => void
  onKeyUp?: (event: KeyEvent) => void
  input?: (value: string) => void
  focus?: () => void
  blur?: () => void
  keydown?: (keyCode: number) => void
  keyup?: (keyCode: number) => void
}

export interface NativeInputElementProps extends Omit<InputElementProps, 'input' | 'keydown' | 'keyup'>, NativeEventAttributes, DataAttributes {
  id?: string
  ref?: GeaElement | null
}

export interface TextAreaElementProps {
  class?: ClassValue
  style?: Style
  value: string
  placeholder?: string
  onInput?: (event: InputEvent) => void
  onFocus?: () => void
  onBlur?: () => void
}

export interface NativeTextAreaElementProps extends TextAreaElementProps, NativeEventAttributes, DataAttributes {
  id?: string
  disabled?: boolean
  readOnly?: boolean
  ref?: GeaElement | null
}

export interface NativeSelectProps extends NativeViewProps {
  value?: string
  disabled?: boolean
  onInput?: (event: InputEvent) => void
}

export interface NativeOptionProps extends TextProps {
  value?: string
  selected?: boolean
  disabled?: boolean
}

export interface NativeStepperProps extends NativeViewProps {
  value?: string
  min?: number | string
  max?: number | string
  step?: number | string
  disabled?: boolean
  onInput?: (event: InputEvent) => void
}

export interface NativeProgressProps extends NativeViewProps {
  value?: number | string
  max?: number | string
  indeterminate?: boolean
}

export declare function mount(component: new () => Component): void

/**
 * Pack 8-bit channels into the canonical canvas colour number (0xRRGGBBAA, red in
 * the high byte). Pass the result to the numeric canvas colour APIs
 * (`fillCircleRgb565`, `fillTriangleRgb565`, …). geatsc lowers it to this board's
 * native pixel — no per-app pixel packing, and literal calls fold at build time.
 */
export declare function rgb(r: number, g: number, b: number): number
export declare function rgba(r: number, g: number, b: number, a: number): number

export interface FetchHeadersInit {
  [name: string]: string
}

export interface FetchRequestInit {
  method?: string
  headers?: FetchHeadersInit
  body?: string | ArrayBuffer | Uint8Array
}

export interface FetchHeaders {
  get(name: string): string | null
  has(name: string): boolean
}

export interface FetchResponse {
  readonly ok: boolean
  readonly status: number
  readonly statusText: string
  readonly headers: FetchHeaders
  /** Raw response body bytes (binary-safe). */
  readonly body: Uint8Array
  text(): string
  json(): unknown
  /** Binary body — feed straight to `loadImage`. Both spellings are equivalent. */
  arrayBuffer(): Uint8Array
  bytes(): Uint8Array
}

/**
 * `fetch` on a background worker. Returns a job id, polled/collected with fetchReady/fetchResult/fetchRelease.
 *
 * On a board each https request logs one `tls` line: the origin, the worker, whether the request rode an open
 * connection (`kept`) or offered a saved TLS session (`offered`), `connect_ms` and `total_ms`, the status,
 * and internal RAM at the start, once connected and at the end (`int_free`, `fast_free`), with `int_min`
 * and `psram_free`. A request that gets no response logs `tls failed` with esp-tls's error, the TLS error
 * code and the certificate verify flags, which tell an untrusted chain from no network. The lines name the
 * origin only, never a path or query. The workers log their priority and TLS settings once, when they start.
 *
 * On a board an https request resumes the TLS session of the worker's last connection to the same origin
 * (scheme, host and port) when it has one, which skips the key exchange and the certificate checks and saves
 * a round trip. Each worker, and each other task that calls `fetch`, keeps its own session, from its first
 * full handshake to that origin, in RAM only: a restart, a request to another origin, or a connection or TLS
 * error drops it, and a server that refuses it gets a full handshake. Redirects are followed by fetch itself
 * (up to 10), so a session is never offered to another host.
 *
 * On a board a redirect is followed as the Fetch standard says: after a 303 (unless the request is a HEAD), or
 * a 301 or 302 to a POST, the request goes on as a GET without the body and the headers that describe it, such
 * as Content-Type; any other redirect takes the method and body along. Once a redirect leads to another origin,
 * Authorization, Proxy-Authorization, Cookie and a Host header are left out, also when a later one returns to
 * the first.
 *
 * Only the connection and the session carry over between requests. Each request sends its own method, headers
 * and body, and nothing of an earlier one.
 * @gea-host-no-property-writes
 */
export declare function fetchAsync(url: string, init?: FetchRequestInit): number
/** @gea-host-no-property-writes */
export declare function fetchReady(id: number): boolean
/** @gea-host-no-property-writes */
export declare function fetchResult(id: number): FetchResponse
/** @gea-host-no-property-writes */
export declare function fetchRelease(id: number): void

/** The method and extra headers of a `fetchUploadFileAsync` request. */
export interface FetchUploadInit {
  /** 'POST' when absent. Any HTTP method, such as 'PUT' for a presigned upload link. */
  method?: string
  /**
   * Sent after Authorization and Content-Type; a header named here replaces the one `auth` or `contentType`
   * set, and the default User-Agent and Accept. The upload sets Host, Content-Length and Connection itself:
   * headers by those names, and Transfer-Encoding, are left out.
   */
  headers?: FetchHeadersInit
}

/**
 * Streaming file upload. The request body is `prefix` + the file at `filePath` + `suffix`, sent with an
 * exact Content-Length, so a presigned link that signs the length accepts it. `auth` and `contentType` set
 * the Authorization / Content-Type headers (pass '' to skip); `init` sets the method (POST by default) and
 * adds headers. The URL may be http or https, on any port it names.
 * Async: returns a job id, polled/collected with fetchReady/fetchResult/fetchRelease.
 *
 * On a board the file streams from the card in 2 KB reads, never whole in RAM, and an https upload logs the
 * same `tls` lines as `fetchAsync`, with `kind=upload`. It resumes the TLS session the last upload to the
 * same host and port ended with: one per host for the whole app, four hosts at most, in RAM only. Two uploads
 * to one host at the same time share none, and the second makes a full handshake. A desktop host reads the
 * whole file into memory and sends it through its fetch backend. The web target has no device files: the
 * result is an empty response (status 0).
 *
 * A failure before any response is a negative `status`: -13 a URL, method or header it will not send (a
 * scheme other than http or https, credentials in the URL, whitespace or a control character in its host, a
 * header value with CR or LF), -10 no network, -11 the file cannot be opened, -12 no connection to the host,
 * -7 to -9 the body could not be sent, -4 no response after it.
 */
export declare function fetchUploadFileAsync(
  url: string,
  auth: string,
  contentType: string,
  prefix: string,
  filePath: string,
  suffix: string,
  init?: FetchUploadInit,
): number

/**
 * Progress (0..1) of the single in-flight streaming upload, or -1 when no upload
 * is active. Sync uploads one note at a time, so this tracks the current one.
 */
/**
 * Streaming download: GET `url`, writing the response body to `destPath` on the
 * device (SD), in chunks — never buffered whole in RAM (unlike `fetch`, capped
 * at 2 MB). Async: returns a job id, polled with fetchReady/fetchResult/fetchRelease.
 * Progress shares the fetchUploadProgress/fetchUploadSent/fetchUploadTotal counters.
 * Over https it makes a full TLS handshake every time: unlike fetchAsync and fetchUploadFileAsync, it never
 * resumes a session.
 */
export declare function fetchDownloadFileAsync(url: string, auth: string, destPath: string): number
export declare function fetchUploadProgress(id: number): number
/** Bytes streamed / total bytes of the active upload (0 when idle) — for MB and speed readouts. */
export declare function fetchUploadSent(id: number): number
export declare function fetchUploadTotal(id: number): number

declare global {
  /** @gea-host-no-property-writes */
  function fetch(url: string, init?: FetchRequestInit): FetchResponse
  /** @gea-host-no-property-writes */
  function fetchAsync(url: string, init?: FetchRequestInit): number
  function fetchUploadFileAsync(
    url: string,
    auth: string,
    contentType: string,
    prefix: string,
    filePath: string,
    suffix: string,
    init?: FetchUploadInit,
  ): number
  function fetchDownloadFileAsync(url: string, auth: string, destPath: string): number
  function fetchUploadProgress(id: number): number
  function fetchUploadSent(id: number): number
  function fetchUploadTotal(id: number): number
  /** @gea-host-no-property-writes */
  function fetchReady(id: number): boolean
  /** @gea-host-no-property-writes */
  function fetchResult(id: number): FetchResponse
  /** @gea-host-no-property-writes */
  function fetchRelease(id: number): void
  function atob(data: string): string
  /** @gea-host-no-property-writes */
  function btoa(data: string | ArrayBuffer | Uint8Array): string
}

export interface WebSocketMessageEvent {
  readonly data: string
}

export interface WebSocketCloseEvent {
  readonly code: number
  readonly reason: string
  readonly wasClean: boolean
}

export interface WebSocketErrorEvent {
  readonly message: string
}

export interface WebSocketInstance {
  readonly bufferedAmount: number
  readonly url: string
  readonly readyState: number
  onopen: (() => void) | null
  onmessage: ((event: WebSocketMessageEvent) => void) | null
  onclose: ((event: WebSocketCloseEvent) => void) | null
  onerror: ((event: WebSocketErrorEvent) => void) | null
  /** @gea-host-no-property-writes */
  send(data: string): void
  /** Sends a binary frame. */
  send(data: Uint8Array): void
  close(code?: number, reason?: string): void
}

export interface WebSocketConstructor {
  new (url: string, protocols?: string | string[], options?: WebSocketOptions): WebSocketInstance
  readonly CONNECTING: 0
  readonly OPEN: 1
  readonly CLOSING: 2
  readonly CLOSED: 3
}

/** Native connection headers. Browser WebSockets do not support this option. */
export interface WebSocketOptions {
  headers: { name: string; value: string }[]
}

declare global {
  const WebSocket: WebSocketConstructor
}

/**
 * A device-hosted HTTP server, modeled after Node's `http` package. The device
 * connects to Wi-Fi (STA) and serves over its LAN IP, so a phone or laptop on
 * the same network can browse and download from it.
 *
 * Unlike Node, the handler does not get a mutable `res`: it RETURNS a plain
 * reply object. This keeps every request a pure value crossing the JS<->native
 * boundary (like a WebSocket message), and lets large responses stream straight
 * off disk — a reply that sets `file` streams that path on the server worker
 * without ever loading the bytes into JS.
 */
export interface HttpHeader {
  name: string
  value: string
}

export interface IncomingMessage {
  readonly headers: HttpHeader[]
  /** Raw request body, limited to 2 MiB by the native server. */
  readonly body: Uint8Array

  /** "GET", "POST", ... */
  readonly method: string
  /** Full request target including the query string (e.g. "/n/3.wav?x=1"). */
  readonly url: string
  /** Request path with the query stripped (e.g. "/n/3.wav"). */
  readonly path: string
  /** Raw query string after '?', or "" when absent. */
  readonly query: string
}

export interface HttpReply {
  headers?: HttpHeader[]
  /** HTTP status code. Defaults to 200. */
  status?: number
  /** Response Content-Type. Defaults to "text/plain". */
  contentType?: string
  /** Inline response body. Ignored when `file` is set. */
  body?: string
  /** Stream this file path straight from disk; large files never enter JS. */
  file?: string
  /** When set, send as a download with this attachment filename. */
  download?: string
}

export type HttpRequestHandler = (req: IncomingMessage) => HttpReply

export interface HttpServer {
  /** Start listening on `port`. Returns false if the socket could not bind. */
  listen(port: number): boolean
  /** Stop the server and release the port. */
  close(): void
  /** Numeric handle — persist this (not the object) to close later via `http.close`. */
  id(): number
}

export interface HttpModule {
  createServer(handler: HttpRequestHandler): HttpServer
  /** Stop + release a server by the handle from `HttpServer.id()`. */
  close(handle: number): void
}

export declare const http: HttpModule

export interface MediaStreamTrack {
  readonly id: string
  readonly kind: string
  enabled: boolean
  readonly readyState: 'live' | 'ended'
  stop(): void
}

export interface MediaStream {
  readonly id: string
  readonly active: boolean
  getAudioTracks(): MediaStreamTrack[]
  getVideoTracks(): MediaStreamTrack[]
  getTracks(): MediaStreamTrack[]
  getTrackById(id: string): MediaStreamTrack | null
  addTrack(track: MediaStreamTrack): void
  removeTrack(track: MediaStreamTrack): void
}

export interface MediaStreamConstructor {
  new (): MediaStream
  new (stream: MediaStream): MediaStream
  new (tracks: MediaStreamTrack[]): MediaStream
}

/** A device id to capture from: the id itself, or `{ exact }` / `{ ideal }` as in a browser. */
export type ConstrainDeviceId = string | { exact?: string; ideal?: string }

export interface MediaStreamConstraints {
  audio?:
    | boolean
    | {
        /** An `audioinput` id from `enumerateDevices()`; absent or "default" captures the system default input. */
        deviceId?: ConstrainDeviceId
        /** Gea extension: record only this input channel (0-based) of the device; absent mixes every channel. */
        channel?: number
        sampleRate?: number
        channelCount?: number
        echoCancellation?: boolean
      }
  video?: false
}

export type MediaDeviceKind = 'audioinput' | 'audiooutput' | 'videoinput'

/** One capture device, as `navigator.mediaDevices.enumerateDevices()` lists it. */
export interface MediaDeviceInfo {
  readonly deviceId: string
  readonly kind: MediaDeviceKind
  readonly label: string
  readonly groupId: string
  /** Gea extension: the device's input channel count, 0 when the platform cannot tell. */
  readonly channelCount: number
}

export interface MediaDevices {
  getUserMedia(constraints: MediaStreamConstraints): Promise<MediaStream>
  /**
   * The audio inputs this machine has, the system default first (deviceId "default"). Targets without a device
   * list (the boards) return an empty list.
   */
  enumerateDevices(): Promise<MediaDeviceInfo[]>
}

export interface GeaAudioBlob extends Blob {
  readonly path: string
}

export interface MediaRecorderDataAvailableEvent {
  readonly data: GeaAudioBlob
}

export type MediaRecorderState = 'inactive' | 'recording' | 'paused'

export interface MediaRecorderOptions {
  mimeType?: string
  audioBitsPerSecond?: number
  path?: string
}

export interface MediaRecorder {
  readonly stream: MediaStream
  readonly mimeType: string
  readonly state: MediaRecorderState
  ondataavailable: ((event: MediaRecorderDataAvailableEvent) => void) | null
  onstop: (() => void) | null
  start(timeslice?: number): void
  stop(): void
}

export interface MediaRecorderConstructor {
  new (stream: MediaStream, options?: MediaRecorderOptions): MediaRecorder
  isTypeSupported(type: string): boolean
}

export interface HTMLAudioElement extends Element {
  src: string
  srcObject: MediaStream | null
  autoplay: boolean
  /**
   * True before the first play(), after pause(), and once a `src` file has
   * played to its end (with `ended`). play() while already playing is a no-op.
   */
  readonly paused: boolean
  /**
   * Seconds into the `src` file: 0 before the first play(), live while
   * playing, held while paused (play() resumes there). Assigning seeks,
   * clamped to [0, duration]: while playing, playback continues from there;
   * while paused, the next play() starts there; at or past the end the element
   * ends (`paused` and `ended` turn true). A srcObject stream reads 0 and
   * ignores seeks. One file plays at a time per app: an element that starts
   * playing pauses the one playing before it, which keeps its position.
   */
  currentTime: number
  /**
   * Length of the `src` file in seconds, read from the file on first use.
   * NaN while no src is set, when the file cannot be opened, and on backends
   * that cannot measure it; +Infinity for a srcObject stream.
   */
  readonly duration: number
  /**
   * The `src` file played (or was seeked) to its end. play() then restarts
   * from 0; seeking back before the end clears it.
   */
  readonly ended: boolean
  volume: number
  loop: boolean
  play(): Promise<void>
  pause(): void
  /** Freeze the current PCM queue endpoint; later RTP silence is excluded. */
  beginDrain(): void
  /** Discard queued speech while keeping the live output clock running. */
  clearBufferedAudio(): void
  /** Queued PCM has reached the output driver. Hardware DMA drains on capture handoff. */
  readonly drained: boolean
  /** RMS of PCM being pulled for playback, normalized to 0–1. */
  readonly audioLevel: number
}

export interface HTMLVideoElement extends Element {
  /** Native HTTP multipart JPEG streaming; decoded on native network/video workers. */
  src: string
  srcObject: MediaStream | null
  autoplay: boolean
  readonly paused: boolean
  readonly videoWidth: number
  readonly videoHeight: number
  onplaying: (() => void) | null
  play(): Promise<void>
  pause(): void
}

export interface AudioConstructor {
  new (src?: string): HTMLAudioElement
}

declare global {
  interface HTMLAudioElement {
    beginDrain(): void
    clearBufferedAudio(): void
    readonly drained: boolean
    /** RMS of PCM being pulled for playback, normalized to 0–1. */
    readonly audioLevel: number
  }
  interface Blob {
    readonly path: string
  }

  interface MediaRecorderOptions {
    path?: string
  }

  interface MediaRecorderDataAvailableEvent {
    readonly data: GeaAudioBlob
  }

  interface BaseAudioContext {
    decodeAudioData(audioData: Uint8Array | GeaAudioBlob): Promise<AudioBuffer>
  }

  interface GeaNetworkInformation {
    readonly downlink: number
  }

  interface Navigator {
    /** Absent on native hosts that do not report estimated link throughput. */
    readonly connection?: GeaNetworkInformation
    readonly mediaDevices: MediaDevices
    readonly geolocation: GeolocationController
  }
  const navigator: Navigator
  const MediaStream: MediaStreamConstructor
  const MediaRecorder: MediaRecorderConstructor
  const Audio: AudioConstructor
  const AudioContext: AudioContextConstructor
}

export interface RTCSessionDescriptionInit {
  type: 'offer' | 'answer' | 'pranswer' | 'rollback'
  sdp?: string
}

export interface RTCSessionDescription {
  readonly type: RTCSessionDescriptionInit['type']
  readonly sdp: string
  toJSON(): RTCSessionDescriptionInit
}
export interface RTCSessionDescriptionConstructor {
  new (init: RTCSessionDescriptionInit): RTCSessionDescription
}
declare global {
  const RTCSessionDescription: RTCSessionDescriptionConstructor
}

export interface RTCIceCandidateInit {
  candidate?: string
  sdpMid?: string | null
  sdpMLineIndex?: number | null
  usernameFragment?: string | null
}

export interface RTCLocalIceCandidateInit extends RTCIceCandidateInit {
  relayProtocol?: 'udp' | 'tcp' | 'tls' | null
  url?: string | null
}

export interface RTCIceCandidate {
  readonly candidate: string
  readonly sdpMid: string | null
  readonly sdpMLineIndex: number | null
  readonly foundation: string | null
  readonly component: 'rtp' | 'rtcp' | null
  readonly priority: number | null
  readonly address: string | null
  readonly protocol: 'udp' | 'tcp' | null
  readonly port: number | null
  readonly type: 'host' | 'srflx' | 'prflx' | 'relay' | null
  readonly tcpType: 'active' | 'passive' | 'so' | null
  readonly relatedAddress: string | null
  readonly relatedPort: number | null
  readonly usernameFragment: string | null
  readonly relayProtocol: 'udp' | 'tcp' | 'tls' | null
  readonly url: string | null
  toJSON(): RTCIceCandidateInit
}
export interface RTCIceCandidateConstructor {
  new (init?: RTCLocalIceCandidateInit): RTCIceCandidate
}
declare global {
  const RTCIceCandidate: RTCIceCandidateConstructor
}

export interface RTCIceServer {
  urls: string | string[]
  username?: string
  credential?: string
}

export interface RTCConfiguration {
  iceServers?: RTCIceServer[]
  iceTransportPolicy?: 'all' | 'relay'
}

export interface RTCPeerConnectionIceEvent {
  readonly candidate: RTCIceCandidate | null
}

export interface RTCTrackEvent {
  readonly track: MediaStreamTrack
  readonly streams: readonly MediaStream[]
  readonly receiver: RTCRtpReceiver
  readonly transceiver: RTCRtpTransceiver
}

export interface RTCDataChannelInit {
  ordered?: boolean
  maxPacketLifeTime?: number
  maxRetransmits?: number
  protocol?: string
  negotiated?: boolean
  id?: number
}
export interface RTCDataChannelMessageEvent {
  readonly data: string | ArrayBuffer
}
export interface RTCDataChannel {
  readonly label: string
  readonly protocol: string
  readonly ordered: boolean
  readonly id: number | null
  readonly maxPacketLifeTime: number | null
  readonly maxRetransmits: number | null
  readonly readyState: 'connecting' | 'open' | 'closing' | 'closed'
  binaryType: 'arraybuffer'
  readonly bufferedAmount: number
  bufferedAmountLowThreshold: number
  onopen: (() => void) | null
  onclose: (() => void) | null
  onmessage: ((event: RTCDataChannelMessageEvent) => void) | null
  onbufferedamountlow: (() => void) | null
  send(data: string | ArrayBuffer | Uint8Array): void
  close(): void
}
export interface RTCRtpSender {
  readonly track: MediaStreamTrack | null
  replaceTrack(track: MediaStreamTrack | null): Promise<void>
}
export interface RTCRtpReceiver {
  readonly track: MediaStreamTrack | null
}
export interface RTCRtpTransceiverInit {
  direction?: 'sendrecv' | 'sendonly' | 'recvonly' | 'inactive'
}
export interface RTCRtpTransceiver {
  readonly sender: RTCRtpSender
  readonly receiver: RTCRtpReceiver
  readonly mid: string | null
  direction: 'sendrecv' | 'sendonly' | 'recvonly' | 'inactive'
  readonly currentDirection: 'sendrecv' | 'sendonly' | 'recvonly' | 'inactive' | null
  readonly stopped: boolean
  stop(): void
}

export interface RTCPeerConnectionInstance {
  readonly connectionState:
    'new' | 'connecting' | 'connected' | 'disconnected' | 'failed' | 'closed'
  readonly iceConnectionState:
    'new' | 'checking' | 'connected' | 'completed' | 'failed' | 'disconnected' | 'closed'

  onicecandidate: ((event: RTCPeerConnectionIceEvent) => void) | null
  ontrack: ((event: RTCTrackEvent) => void) | null
  onconnectionstatechange: (() => void) | null
  oniceconnectionstatechange: (() => void) | null

  readonly signalingState: 'stable' | 'have-local-offer' | 'have-remote-offer' | 'closed'
  readonly localDescription: RTCSessionDescription | null
  readonly remoteDescription: RTCSessionDescription | null
  onsignalingstatechange: (() => void) | null
  onnegotiationneeded: (() => void) | null
  ondatachannel: ((event: { channel: RTCDataChannel }) => void) | null
  addTrack(track: MediaStreamTrack, stream?: MediaStream): RTCRtpSender
  removeTrack(sender: RTCRtpSender): void
  addTransceiver(
    trackOrKind: MediaStreamTrack | 'audio',
    init?: RTCRtpTransceiverInit,
  ): RTCRtpTransceiver
  getTransceivers(): RTCRtpTransceiver[]
  getSenders(): RTCRtpSender[]
  getReceivers(): RTCRtpReceiver[]
  createDataChannel(label: string, init?: RTCDataChannelInit): RTCDataChannel
  createOffer(): Promise<RTCSessionDescriptionInit>
  createAnswer(): Promise<RTCSessionDescriptionInit>
  setLocalDescription(desc: RTCSessionDescriptionInit): Promise<void>
  setRemoteDescription(desc: RTCSessionDescriptionInit): Promise<void>
  addIceCandidate(candidate: RTCIceCandidateInit): Promise<void>
  close(): void
}

export interface RTCPeerConnectionConstructor {
  new (config?: RTCConfiguration): RTCPeerConnectionInstance
}

declare global {
  const RTCPeerConnection: RTCPeerConnectionConstructor
  function Image(props: ImageProps): GeaJsxElement
}

/** Streaming mono signed PCM16, little endian, carried as base64 text. */
export interface PcmAudioStream {
  setInput(stream: MediaStream): void
  /** Capture and upload on the native socket worker, independently of UI callbacks. */
  pipeTo(socket: WebSocketInstance, prefix: string, suffix: string): void
  /** Decode matching PCM packets on the native receive worker; control messages still reach JS. */
  /** Startup delay defaults to 200 ms; use zero for an upstream A/V playback clock. */
  receiveFrom(socket: WebSocketInstance, prefix: string, suffix: string, startupMs?: number): void
  /** Read the next 20ms capture block, or an empty string if not ready. */
  readBase64(): string
  writeBase64(data: string): void
  resetPlayback(interrupted?: boolean): void
  close(): void
  readonly queuedMs: number
  /** Conservative audible duration, excluding mixer and device DMA latency. */
  readonly playedMs: number
  readonly drained: boolean
  readonly audioLevel: number
  readonly capturePendingMs: number
  readonly captureDroppedSamples: number
  readonly capturePackets: number
}
export interface PcmAudioStreamConstructor {
  new (sampleRate: number): PcmAudioStream
}

export type MouseEvent = PointerEvent
export type KeyboardEvent = KeyEvent
export type HTMLElement = Element
export type HTMLInputElement = InputElement
export type HTMLTextAreaElement = InputElement
export type HTMLCanvasElement = GeaCanvasElement
export type HTMLButtonElement = ButtonElement

declare global {
  const PcmAudioStream: PcmAudioStreamConstructor
}

export * from './runtime/i2c'
export * from './runtime/sensor'
export * from './runtime/device-power'

// The HTML element interfaces for form controls, over the one native element (a
// live NodeHandle). Members reflect the element's attributes as the HTML
// standard defines them, and the handler properties install listeners.
// `value` follows each element: an <output>'s is its text, a <select>'s is its
// selected option's value.
type GeaCoreElement = Element
type GeaCoreEvent = Event
declare global {
  interface HTMLElement extends GeaCoreElement {
    id: string
    title: string
    hidden: boolean
    /** Handler properties replace the listener they installed before (null removes it); natively write-only. */
    onclick: ((event: GeaCoreEvent) => void) | null
    onchange: ((event: GeaCoreEvent) => void) | null
    oninput: ((event: GeaCoreEvent) => void) | null
  }
  interface HTMLInputElement extends HTMLElement {
    readonly type: string
    name: string
    disabled: boolean
    checked: boolean
    min: string
    max: string
    step: string
    /** The value as an HTML valid floating-point number; NaN otherwise. */
    readonly valueAsNumber: number
  }
  interface HTMLOptionElement extends HTMLElement {
    label: string
    disabled: boolean
  }
  interface HTMLSelectElement extends HTMLElement {
    name: string
    disabled: boolean
    /** The option descendants, in tree order: a snapshot, not a live collection. */
    readonly options: readonly HTMLOptionElement[]
    /** @gea-host-no-property-writes */
    add(option: HTMLOptionElement): void
  }
  interface HTMLOutputElement extends HTMLElement {
    name: string
  }
  interface HTMLDetailsElement extends HTMLElement {
    open: boolean
    /** Natively write-only, as the other handler properties. */
    ontoggle: ((event: GeaCoreEvent) => void) | null
  }
  interface OptionConstructor {
    new (text: string, value: string): HTMLOptionElement
  }
  const Option: OptionConstructor
}
