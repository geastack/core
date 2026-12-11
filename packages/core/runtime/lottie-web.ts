/**
 * `<gea-lottie>`: the web counterpart of the native `<lottie>` element.
 *
 * On a DOM build the Lottie rewrite (scripts/gea-vite-lottie-plugin.mjs) turns
 * every `<Lottie>` into `<gea-lottie>` with the same attributes the native
 * element reads, and imports this module, which registers the element. It
 * plays the compiled program of docs/lottie-format.md, read with a DataView
 * and drawn on a 2D canvas: no Lottie runtime ships to the browser either.
 *
 * Playback follows engine/ui/lottie_element.cpp rule for rule (segments with
 * exclusive ends, loop counts repeats, seek stops, queued segments, events),
 * so an app behaves the same on the watch and in the browser.
 *
 * DOM only: the native pipeline lowers `<Lottie>` to `<lottie>` and never
 * imports this file, so the browser globals below never reach geatsc.
 */

declare const HTMLElement: { new (): DomElement; prototype: DomElement }
declare const customElements: {
  get(name: string): unknown
  define(name: string, constructor: unknown): void
}
declare const document: {
  createElement(tag: string): DomElement
  head: DomElement
  querySelector(selector: string): unknown
}
declare const window: {
  devicePixelRatio?: number
  matchMedia?(query: string): { matches: boolean }
}
declare function requestAnimationFrame(callback: (time: number) => void): number
declare function cancelAnimationFrame(handle: number): void
declare function queueMicrotask(callback: () => void): void
declare function fetch(url: string): Promise<{ ok: boolean; status: number; arrayBuffer(): Promise<ArrayBuffer> }>
declare const ResizeObserver: { new (callback: () => void): { observe(target: unknown): void; disconnect(): void } }
declare const CustomEvent: { new (type: string, init: { bubbles: boolean; detail?: string }): DomEvent }
declare const Path2D: { new (): DomPath }

interface DomEvent {
  readonly type: string
}
interface DomPath {
  moveTo(x: number, y: number): void
  lineTo(x: number, y: number): void
  bezierCurveTo(a: number, b: number, c: number, d: number, e: number, f: number): void
  closePath(): void
}
interface Context2D {
  setTransform(a: number, b: number, c: number, d: number, e: number, f: number): void
  clearRect(x: number, y: number, w: number, h: number): void
  fill(path: DomPath, rule: string): void
  stroke(path: DomPath): void
  fillStyle: string
  strokeStyle: string
  globalAlpha: number
  lineWidth: number
  lineCap: string
  lineJoin: string
  miterLimit: number
}
interface DomElement {
  style: { setProperty(name: string, value: string): void; cssText: string }
  textContent: string | null
  width: number
  height: number
  clientWidth: number
  clientHeight: number
  appendChild(child: DomElement): void
  getAttribute(name: string): string | null
  hasAttribute(name: string): boolean
  setAttribute(name: string, value: string): void
  dispatchEvent(event: DomEvent): boolean
  getContext(kind: '2d'): Context2D | null
}

const MAGIC = 0x544f4c47
const SAME = 0xffff
const STATES = ['loading', 'playing', 'paused', 'stopped', 'completed', 'error'] as const
type State = (typeof STATES)[number]
const CAPS = ['butt', 'round', 'square']
const JOINS = ['miter', 'round', 'bevel']
const OBSERVED = ['src', 'autoplay', 'loop', 'speed', 'direction', 'segment-from', 'segment-to']

interface Segment {
  from: number
  to: number // inclusive
}

// Read-only view over a compiled program, as engine/lottie_program.h.
class Program {
  private readonly view: DataView
  private readonly paths = new Map<number, DomPath>()

  constructor(buffer: ArrayBuffer) {
    const view = new DataView(buffer)
    const size = buffer.byteLength
    const ok =
      size >= 48 &&
      view.getUint32(0, true) === MAGIC &&
      view.getUint16(4, true) === 1 &&
      view.getUint32(44, true) === size &&
      view.getUint16(6, true) > 0 &&
      view.getUint16(12, true) > 0 &&
      view.getUint16(14, true) > 0 &&
      view.getFloat32(8, true) > 0
    if (!ok) throw new Error('not a version 1 Lottie program')
    for (let at = 24; at < 44; at += 4) if (view.getUint32(at, true) > size) throw new Error('truncated Lottie program')
    this.view = view
  }

  get frameCount(): number {
    return this.view.getUint16(6, true)
  }
  get fps(): number {
    return this.view.getFloat32(8, true)
  }
  get width(): number {
    return this.view.getUint16(12, true)
  }
  get height(): number {
    return this.view.getUint16(14, true)
  }

  markers(): { name: string; from: number; to: number }[] {
    const v = this.view
    const out = []
    const at = v.getUint32(40, true)
    for (let i = 0; i < v.getUint16(22, true); i++) {
      const m = at + i * 32
      const bytes: number[] = []
      for (let k = 0; k < 28 && v.getUint8(m + 4 + k) !== 0; k++) bytes.push(v.getUint8(m + 4 + k))
      out.push({ name: decodeUtf8(bytes), from: v.getUint16(m, true), to: v.getUint16(m + 2, true) })
    }
    return out
  }

  // The stored frame `index` draws; equal results draw the same pixels.
  resolve(index: number): number {
    const v = this.view
    const record = v.getUint32(v.getUint32(36, true) + index * 4, true)
    return v.getUint16(record, true) === SAME ? v.getUint16(record + 2, true) : index
  }

  draw(ctx: Context2D, index: number, x: number, y: number, scale: number): void {
    const v = this.view
    const record = v.getUint32(v.getUint32(36, true) + this.resolve(index) * 4, true)
    const count = v.getUint16(record, true)
    for (let i = 0; i < count; i++) {
      const op = record + 12 + i * 8
      const paintAt = v.getUint32(28, true) + v.getUint16(op + 2, true) * 16
      const matrixAt = v.getUint32(32, true) + v.getUint16(op + 4, true) * 24
      const alpha = (v.getUint8(paintAt + 7) * v.getUint8(op + 6)) / (255 * 255)
      if (alpha <= 0) continue
      const m = [0, 1, 2, 3, 4, 5].map((k) => v.getFloat32(matrixAt + k * 4, true))
      ctx.setTransform(m[0] * scale, m[1] * scale, m[2] * scale, m[3] * scale, m[4] * scale + x, m[5] * scale + y)
      ctx.globalAlpha = alpha
      const color = `rgb(${v.getUint8(paintAt + 4)},${v.getUint8(paintAt + 5)},${v.getUint8(paintAt + 6)})`
      const path = this.path(v.getUint16(op, true))
      if (v.getUint8(paintAt) === 0) {
        ctx.fillStyle = color
        ctx.fill(path, v.getUint8(paintAt + 1) === 1 ? 'evenodd' : 'nonzero')
      } else {
        ctx.strokeStyle = color
        ctx.lineWidth = v.getFloat32(paintAt + 8, true)
        ctx.lineCap = CAPS[v.getUint8(paintAt + 1)] ?? 'butt'
        ctx.lineJoin = JOINS[v.getUint8(paintAt + 2)] ?? 'miter'
        ctx.miterLimit = v.getFloat32(paintAt + 12, true)
        ctx.stroke(path)
      }
    }
  }

  // Paths are shared across frames, so each is built once.
  private path(index: number): DomPath {
    const cached = this.paths.get(index)
    if (cached) return cached
    const v = this.view
    const record = v.getUint32(v.getUint32(24, true) + index * 4, true)
    const commands = v.getUint16(record, true)
    let point = record + ((4 + commands + 3) & ~3)
    const next = () => {
      const value = v.getFloat32(point, true)
      point += 4
      return value
    }
    const path = new Path2D()
    for (let i = 0; i < commands; i++) {
      const command = v.getUint8(record + 4 + i)
      if (command === 0) path.moveTo(next(), next())
      else if (command === 1) path.lineTo(next(), next())
      else if (command === 2) path.bezierCurveTo(next(), next(), next(), next(), next(), next())
      else path.closePath()
    }
    this.paths.set(index, path)
    return path
  }
}

function decodeUtf8(bytes: number[]): string {
  let encoded = ''
  for (const b of bytes) encoded += `%${b.toString(16).padStart(2, '0')}`
  try {
    return decodeURIComponent(encoded)
  } catch {
    return String.fromCharCode(...bytes)
  }
}

// A null value is a removed attribute.
function enabled(value: string | null): boolean {
  return value !== null && (value === '' || value === 'true')
}

// A number counts repeats after the first play, as in lottie-web; 0 plays forever.
function playsOf(value: string | null): number {
  if (value === null || value === 'false') return 1
  if (value === '' || value === 'true') return 0
  return Math.max(0, Math.trunc(Number(value)) || 0) + 1
}

function reducedMotion(): boolean {
  return Boolean(window.matchMedia?.('(prefers-reduced-motion: reduce)').matches)
}

let styled = false
// Intrinsic size: the program's, through custom properties an app's own
// width/height override; the canvas fills the content box.
function installStyle(): void {
  if (styled) return
  styled = true
  const style = document.createElement('style')
  style.textContent =
    ':where(gea-lottie){display:inline-block;width:var(--gea-lottie-width,auto);height:var(--gea-lottie-height,auto)}' +
    ':where(gea-lottie)>canvas{display:block;width:100%;height:100%}'
  document.head.appendChild(style)
}

class GeaLottieElement extends HTMLElement {
  static get observedAttributes(): string[] {
    return OBSERVED
  }

  private program: Program | null = null
  private loadedSrc: string | null = null
  private status: State = 'loading'
  private plays = 1
  private speed = 1
  private reverse = false
  private segment: Segment = { from: 0, to: 0 }
  private queue: Segment[] = []
  private index = 0
  private phase = 0
  private playsDone = 0
  private lastTime = -1
  private shownFrame = -1
  private raf = 0
  private canvas: DomElement | null = null
  private resize: { observe(target: unknown): void; disconnect(): void } | null = null
  private loads = 0

  connectedCallback(): void {
    installStyle()
    if (!this.canvas) {
      this.canvas = document.createElement('canvas')
      this.appendChild(this.canvas)
    }
    this.resize ??= new ResizeObserver(() => this.paint())
    this.resize.observe(this)
    const src = this.getAttribute('src')
    if (src !== null && src !== this.loadedSrc) void this.load(src)
    this.schedule()
  }

  disconnectedCallback(): void {
    this.resize?.disconnect()
    cancelAnimationFrame(this.raf)
    this.raf = 0
  }

  attributeChangedCallback(name: string, _old: string | null, value: string | null): void {
    if (name === 'src') {
      if (value === null) {
        this.program = null
        this.loadedSrc = null
        this.status = 'loading'
        this.paint()
      } else if (value !== this.loadedSrc) void this.load(value)
      return
    }
    if (!this.program) return
    if (name === 'loop') this.plays = playsOf(value)
    else if (name === 'speed') this.turn(this.reverse, value === null ? 1 : Number(value))
    else if (name === 'direction') this.turn(value === 'reverse', this.speed)
    else if (name === 'segment-from' || name === 'segment-to') {
      this.segment = this.baseSegment()
      this.index = Math.min(this.index, this.length() - 1)
      this.paint()
    } else if (name === 'autoplay' && enabled(value) && this.status === 'stopped' && !reducedMotion()) {
      this.start(this.segment)
    }
  }

  // --- LottieHandle -------------------------------------------------------

  play(): void {
    if (!this.program || this.status === 'playing') return
    if (this.status === 'completed') return this.start(this.segment)
    this.lastTime = -1
    this.setState('playing')
  }

  pause(): void {
    if (this.program && this.status === 'playing') this.setState('paused')
  }

  stop(): void {
    if (!this.program) return
    this.queue = []
    this.index = 0
    this.phase = 0
    this.setState('stopped')
    this.paint()
  }

  // Jumps and stops, like lottie-web goToAndStop: a frame counts from the
  // current segment's start; also `{ seconds }` or a marker name.
  seek(target: number | string | { seconds: number }): void {
    const program = this.program
    if (!program) return
    if (typeof target === 'string') {
      const marker = program.markers().find((m) => m.name === target)
      if (marker) this.seek(marker.from)
      return
    }
    const frame = typeof target === 'number' ? target : target.seconds * program.fps
    const at = Math.min(Math.max(this.segment.from + Math.round(frame), this.segment.from), this.segment.to)
    this.queue = []
    this.index = this.backward() ? this.segment.to - at : at - this.segment.from
    this.phase = 0
    if (this.status === 'playing') this.raise('pause')
    this.status = 'paused'
    this.paint()
  }

  playSegments(segments: readonly [number, number] | readonly (readonly [number, number])[], options?: { queue?: boolean }): void {
    if (!this.program) return
    const list = (typeof segments[0] === 'number' ? [segments] : segments) as readonly (readonly [number, number])[]
    const parsed = list.map(([from, to]) => this.segmentOf(from, to))
    if (parsed.length === 0) return
    if (options?.queue && this.status === 'playing') {
      this.queue.push(...parsed)
      return
    }
    this.queue = parsed.slice(1)
    this.start(parsed[0])
  }

  setSpeed(speed: number): void {
    if (this.program) this.turn(this.reverse, speed)
  }

  setDirection(direction: 'forward' | 'reverse'): void {
    if (this.program) this.turn(direction === 'reverse', this.speed)
  }

  setLoop(loop: boolean | number): void {
    if (!this.program) return
    this.plays = typeof loop === 'number' ? Math.max(0, Math.trunc(loop)) + 1 : loop ? 0 : 1
  }

  get state(): State {
    return this.status
  }

  get playableFrames(): number {
    return this.program ? this.length() : 0
  }

  get playableDuration(): number {
    return this.program ? this.length() / this.program.fps : 0
  }

  // --- playback ------------------------------------------------------------

  private async load(src: string): Promise<void> {
    const load = ++this.loads
    this.loadedSrc = src
    this.program = null
    this.status = 'loading'
    let program: Program
    try {
      const response = await fetch(src)
      if (!response.ok) throw new Error(`HTTP ${response.status}`)
      program = new Program(await response.arrayBuffer())
    } catch (error) {
      if (load !== this.loads) return
      this.status = 'error'
      this.raise('error', `cannot load Lottie program ${src}: ${(error as Error).message}`)
      return
    }
    if (load !== this.loads) return
    this.program = program
    this.status = 'stopped'
    this.queue = []
    this.index = 0
    this.phase = 0
    this.plays = playsOf(this.getAttribute('loop'))
    this.speed = this.hasAttribute('speed') ? Number(this.getAttribute('speed')) : 1
    this.reverse = this.getAttribute('direction') === 'reverse'
    this.segment = this.baseSegment()
    this.shownFrame = this.frameNow()
    this.style.setProperty('--gea-lottie-width', `${program.width}px`)
    this.style.setProperty('--gea-lottie-height', `${program.height}px`)
    this.raise('ready')
    if (enabled(this.getAttribute('autoplay')) && !reducedMotion()) this.start(this.segment)
    this.paint()
  }

  private length(): number {
    return this.segment.to - this.segment.from + 1
  }

  // Toward the segment's start: reverse direction, or a negative speed.
  private backward(): boolean {
    return this.reverse !== this.speed < 0
  }

  private frameNow(): number {
    return this.backward() ? this.segment.to - this.index : this.segment.from + this.index
  }

  // Keeps the frame on screen when playback turns around.
  private turn(reverse: boolean, speed: number): void {
    const was = this.backward()
    this.reverse = reverse
    this.speed = Number.isFinite(speed) ? speed : 1
    if (this.backward() !== was) this.index = this.length() - 1 - this.index
  }

  // A segment's end is exclusive, like lottie-web's playSegments.
  private segmentOf(from: number, to: number): Segment {
    const count = this.program!.frameCount
    let a = Math.min(Math.max(Math.round(from), 0), count - 1)
    let b = Math.min(Math.max(Math.round(to), 0), count)
    if (a > b) [a, b] = [b, a]
    return { from: a, to: Math.max(a, b - 1) }
  }

  private baseSegment(): Segment {
    const from = this.hasAttribute('segment-from') ? Number(this.getAttribute('segment-from')) : 0
    const to = this.hasAttribute('segment-to') ? Number(this.getAttribute('segment-to')) : this.program!.frameCount
    return this.segmentOf(from || 0, Number.isFinite(to) ? to : this.program!.frameCount)
  }

  private setState(state: State): void {
    if (this.status === state) return
    this.status = state
    if (state === 'playing' || state === 'paused' || state === 'stopped') {
      this.raise(state === 'playing' ? 'play' : state === 'paused' ? 'pause' : 'stop')
    }
    this.schedule()
  }

  private start(segment: Segment): void {
    this.segment = segment
    this.index = 0
    this.phase = 0
    this.playsDone = 0
    this.lastTime = -1
    this.setState('playing')
    this.raiseMarkers(-1)
    this.paint()
  }

  private step(): void {
    const previous = this.frameNow()
    if (this.index + 1 < this.length()) {
      this.index++
    } else if (this.queue.length) {
      this.segment = this.queue.shift()!
      this.index = 0
      this.playsDone = 0
    } else if (this.plays === 0 || ++this.playsDone < this.plays) {
      this.index = 0
      this.raise('loopcompleted')
    } else {
      this.status = 'completed'
      this.raise('complete')
      return
    }
    this.raiseMarkers(previous)
  }

  private raiseMarkers(previous: number): void {
    const frame = this.frameNow()
    for (const marker of this.program!.markers()) {
      const inside = (f: number) => f >= marker.from && f < marker.to
      if (inside(frame) && !inside(previous)) this.raise('marker', marker.name)
    }
  }

  private schedule(): void {
    if (this.raf || this.status !== 'playing') return
    this.raf = requestAnimationFrame((time) => this.tick(time))
  }

  private tick(time: number): void {
    this.raf = 0
    const program = this.program
    if (!program || this.status !== 'playing') return
    if (this.lastTime < 0) this.lastTime = time
    this.phase += ((time - this.lastTime) / 1000) * program.fps * Math.abs(this.speed)
    this.lastTime = time
    const frames = Math.floor(this.phase)
    this.phase -= frames
    // At most one pass per tick, as on the device: a hidden tab does not
    // replay every loop it missed.
    for (let i = Math.min(frames, this.length()); i > 0 && this.status === 'playing'; i--) this.step()
    this.paint()
    this.schedule()
  }

  private paint(): void {
    const program = this.program
    if (program && this.frameNow() !== this.shownFrame) {
      this.shownFrame = this.frameNow()
      this.raise('frame')
    }
    const canvas = this.canvas
    if (!canvas) return
    const ratio = window.devicePixelRatio || 1
    const width = Math.max(0, Math.round(canvas.clientWidth * ratio))
    const height = Math.max(0, Math.round(canvas.clientHeight * ratio))
    if (canvas.width !== width) canvas.width = width
    if (canvas.height !== height) canvas.height = height
    const ctx = canvas.getContext('2d')
    if (!ctx) return
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    ctx.clearRect(0, 0, width, height)
    if (!program || width === 0 || height === 0) return
    const scale = Math.min(width / program.width, height / program.height)
    program.draw(ctx, this.frameNow(), (width - program.width * scale) / 2, (height - program.height * scale) / 2, scale)
  }

  // Dispatched after the current task, so handlers never run inside playback
  // bookkeeping; bubbles, since the Gea DOM runtime delegates from document.
  private raise(type: string, detail?: string): void {
    const frame = this.program ? this.frameNow() : 0
    queueMicrotask(() => {
      const event = new CustomEvent(type, { bubbles: true, detail: detail ?? '' })
      Object.defineProperty(event, 'currentFrame', { value: frame })
      this.dispatchEvent(event)
    })
  }
}

if (!customElements.get('gea-lottie')) customElements.define('gea-lottie', GeaLottieElement)

export {}
