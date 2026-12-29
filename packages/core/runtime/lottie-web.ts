/**
 * `<gea-lottie>`: the web counterpart of the native `<lottie>` element.
 *
 * On a DOM build the Lottie rewrite (scripts/gea-vite-lottie-plugin.mjs) turns
 * every `<Lottie>` into `<gea-lottie>` with the same attributes the native
 * element reads, and imports this module, which registers the element. It
 * plays the compiled program of docs/lottie-format.md, read with a DataView
 * and drawn as inline SVG: no Lottie runtime ships to the browser either.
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
  createElementNS(namespace: string, tag: string): DomElement
  head: DomElement
  querySelector(selector: string): unknown
}
declare const window: {
  matchMedia?(query: string): { matches: boolean }
}
declare function requestAnimationFrame(callback: (time: number) => void): number
declare function cancelAnimationFrame(handle: number): void
declare function queueMicrotask(callback: () => void): void
declare function fetch(url: string): Promise<{ ok: boolean; status: number; arrayBuffer(): Promise<ArrayBuffer> }>
declare const CustomEvent: { new (type: string, init: { bubbles: boolean; detail?: string }): DomEvent }
interface DomEvent {
  readonly type: string
}
interface DomElement {
  style: { setProperty(name: string, value: string): void; cssText: string }
  textContent: string | null
  appendChild(child: DomElement): void
  getAttribute(name: string): string | null
  hasAttribute(name: string): boolean
  setAttribute(name: string, value: string): void
  dispatchEvent(event: DomEvent): boolean
  replaceChildren(...children: DomElement[]): void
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
  private readonly nodes: DomElement[] = []
  private readonly paths = new Map<number, string>()
  private readonly tracks: ((frame: number) => number)[] = []
  private readonly values: number[] = []

  constructor(buffer: ArrayBuffer) {
    const view = new DataView(buffer)
    const size = buffer.byteLength
    const ok =
      size >= 48 &&
      view.getUint32(0, true) === MAGIC &&
      [1, 2].includes(view.getUint16(4, true)) &&
      view.getUint32(44, true) === size &&
      view.getUint16(6, true) > 0 &&
      view.getUint16(12, true) > 0 &&
      view.getUint16(14, true) > 0 &&
      view.getFloat32(8, true) > 0
    if (!ok) throw new Error('invalid Lottie program')
    for (let at = 24; at < 44; at += 4) if (view.getUint32(at, true) > size) throw new Error('truncated Lottie program')
    this.view = view
    if (view.getUint16(4, true) === 2) this.readScene()
  }

  get interpolates(): boolean {
    return this.u(4) === 2 && this.fps >= 30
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

  private u(at: number) {
    return this.view.getUint16(at, true)
  }
  private offset(at: number) {
    return this.view.getUint32(at, true)
  }
  private float(at: number) {
    return this.view.getFloat32(at, true)
  }

  private readScene() {
    const n = this.u(18)
    const validTrack = (at: number) => {
      if (this.u(at) >= n) throw new Error('invalid track reference')
    }
    for (let i = 0; i < this.u(16); i++) {
      const tagged = this.offset(this.offset(24) + 4 * i),
        literal = tagged % 2,
        path = tagged - literal,
        commands = this.u(path)
      let points = 0
      for (let j = 0; j < commands; j++) {
        const cmd = this.view.getUint8(path + 4 + j)
        if (cmd > 3 || (!j && cmd !== 0)) throw new Error('invalid path command')
        points += cmd === 3 ? 0 : cmd === 2 ? 3 : 1
      }
      const pos = path + ((commands + 7) & ~3)
      if (
        path % 4 ||
        path < this.offset(24) + 4 * this.u(16) ||
        !commands ||
        points !== this.u(path + 2) ||
        pos + (literal ? 8 : 4) * points > this.offset(28)
      )
        throw new Error('invalid path')
      for (let j = 0; j < 2 * points; j++) {
        if (!literal) validTrack(pos + j * 2)
        else if (!Number.isFinite(this.float(pos + 4 * j))) throw new Error('invalid path coordinate')
      }
    }
    for (let i = 0; i < n; ++i) {
      const base = this.offset(this.offset(28) + i * 4),
        count = this.offset(base)
      if (count > 65535 || base + 4 + Math.max(4, 24 * count) > this.offset(32)) throw new Error('invalid animation track')
      if (!count) {
        this.values[i] = this.float(base + 4)
        continue
      }
      const keys = Array.from({ length: count }, (_, j) => {
        const at = base + 4 + j * 24
        return {
          t: this.float(at),
          value: this.float(at + 4),
          x1: this.float(at + 8),
          y1: this.float(at + 12),
          x2: this.float(at + 16),
          y2: this.float(at + 20)
        }
      })
      this.tracks[i] = (frame) => {
        if (frame <= keys[0].t) return keys[0].value
        let lo = 0,
          hi = count
        while (hi - lo > 1) {
          const mid = (lo + hi) >> 1
          if (keys[mid].t <= frame) lo = mid
          else hi = mid
        }
        const k = keys[lo]
        if (frame === k.t || hi === count || k.x1 < 0 || keys[hi].value === k.value) return k.value
        const progress = (frame - k.t) / (keys[hi].t - k.t)
        const axis = (a: number, b: number, t: number) => 3 * t * (1 - t) * ((1 - t) * a + t * b) + t * t * t
        let left = 0,
          right = 1
        for (let step = 0; step < 22; step++) {
          const mid = (left + right) / 2
          if (axis(k.x1, k.x2, mid) < progress) left = mid
          else right = mid
        }
        return k.value + (keys[hi].value - k.value) * axis(k.y1, k.y2, (left + right) / 2)
      }
    }
    const transforms = (this.offset(36) - this.offset(32)) / 20
    if (!Number.isInteger(transforms) || transforms < 0 || this.offset(36) + 32 * this.u(20) !== this.offset(40))
      throw new Error('invalid scene')
    for (let i = 0; i < transforms; i++) {
      const parent = this.u(this.offset(32) + 20 * i)
      if (parent !== SAME && parent >= i) throw new Error('invalid transform parent')
      for (let j = 1; j <= 8; j++) validTrack(this.offset(32) + 20 * i + 2 * j)
    }
    for (let i = 0; i < this.u(20); i++) {
      const at = this.offset(36) + 32 * i
      if (this.u(at) >= this.u(16) || (this.u(at + 2) !== SAME && this.u(at + 2) >= transforms)) throw new Error('invalid shape')
      for (let j = 7; j < 16; j++) validTrack(at + 2 * j)
    }
  }

  private path(index: number, scene: boolean): string {
    const cached = this.paths.get(index)
    if (cached !== undefined) return cached
    const tagged = this.offset(this.offset(24) + 4 * index),
      base = tagged - (tagged % 2),
      count = this.u(base)
    let pos = base + ((count + 7) & ~3),
      fixed = true,
      d = ''
    for (let i = 0; i < count; ++i) {
      const cmd = this.view.getUint8(base + 4 + i)
      d += 'MLCZ'[cmd]
      const n = cmd === 3 ? 0 : cmd === 2 ? 6 : 2
      for (let j = 0; j < n; j++) {
        if (j) d += ' '
        if (scene && tagged % 2 === 0) {
          const id = this.u(pos)
          pos += 2
          if (this.tracks[id]) fixed = false
          d += this.values[id]
        } else {
          d += this.float(pos)
          pos += 4
        }
      }
    }
    if (fixed) this.paths.set(index, d)
    return d
  }

  // Paths survive seeks, ticks and resizes. Only changed attributes reach the DOM.
  draw(svg: DomElement, index: number): void {
    const scene = this.u(4) === 2
    this.tracks.forEach((sample, i) => {
      this.values[i] = sample(index)
    })
    const record = scene ? 0 : this.offset(this.offset(36) + 4 * index)
    const resolved = scene ? 0 : this.u(record) === SAME ? this.offset(this.offset(36) + 4 * this.u(record + 2)) : record
    const count = scene ? this.u(20) : this.u(resolved)
    for (let i = 0; i < count; i++) {
      let node = this.nodes[i]
      if (!node) {
        node = document.createElementNS('http://www.w3.org/2000/svg', 'path')
        this.nodes.push(node)
        svg.appendChild(node)
      }
      const set = (name: string, value: string | number) => {
        const text = String(value)
        if (node.getAttribute(name) !== text) node.setAttribute(name, text)
      }
      const at = scene ? this.offset(36) + 32 * i : resolved + 12 + 8 * i
      const value = (j: number) => this.values[this.u(at + 2 * j)]
      const paint = scene ? at + 8 : this.offset(28) + 16 * this.u(at + 2)
      const stroke = this.view.getUint8(paint) === 1
      const rule = this.view.getUint8(paint + (scene ? 2 : 1))
      const join = this.view.getUint8(paint + (scene ? 4 : 2))
      let alpha = 1,
        transform = '',
        width = 0,
        miter = 0,
        color = ''
      if (scene) {
        if (index < this.u(at + 4) || index >= this.u(at + 6)) {
          set('display', 'none')
          continue
        }
        alpha = value(11) / 100
        for (let id = this.u(at + 2); id !== SAME;) {
          const tr = this.offset(32) + 20 * id
          if (tr + 20 > this.offset(36)) throw new Error('invalid transform')
          const v = (j: number) => this.values[this.u(tr + 2 * j)]
          alpha *= v(8) / 100
          transform =
            `translate(${v(1)} ${v(2)}) rotate(${v(7)}) scale(${v(5) / 100} ${v(6) / 100}) translate(${-v(3)} ${-v(4)}) ` +
            transform
          id = this.u(tr)
        }
        color = 'rgb(' + [8, 9, 10].map((j) => Math.round(value(j) * 255)).join(',') + ')'
        width = value(12)
        miter = value(7)
        if (stroke) {
          const a = Math.max(0, Math.min(1, value(13) / 100)),
            b = Math.max(0, Math.min(1, value(14) / 100))
          const span = Math.abs(b - a)
          if (!span) alpha = 0
          set('pathLength', 1)
          set('stroke-dasharray', span === 1 ? 'none' : span + ' ' + (1 - span))
          set('stroke-dashoffset', -(Math.min(a, b) + value(15) / 360))
        }
      } else {
        const m = this.offset(32) + 24 * this.u(at + 4)
        transform = 'matrix(' + [0, 1, 2, 3, 4, 5].map((j) => this.float(m + 4 * j)).join(' ') + ')'
        alpha = (this.view.getUint8(paint + 7) * this.view.getUint8(at + 6)) / (255 * 255)
        color = 'rgb(' + [4, 5, 6].map((j) => this.view.getUint8(paint + j)).join(',') + ')'
        width = this.float(paint + 8)
        miter = this.float(paint + 12)
      }
      set('display', alpha <= 0 ? 'none' : 'inline')
      if (alpha <= 0) continue
      set('transform', transform)
      set('opacity', alpha)
      set('d', this.path(this.u(at), scene))
      set('fill', stroke ? 'none' : color)
      set('stroke', stroke ? color : 'none')
      if (stroke) {
        set('stroke-width', width)
        set('stroke-linecap', CAPS[rule])
        set('stroke-linejoin', JOINS[join])
        set('stroke-miterlimit', miter)
      } else set('fill-rule', rule === 1 ? 'evenodd' : 'nonzero')
    }
    for (let i = count; i < this.nodes.length; i++) this.nodes[i].setAttribute('display', 'none')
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
// width/height override; the SVG fills the content box.
function installStyle(): void {
  if (styled) return
  styled = true
  const style = document.createElement('style')
  style.textContent =
    ':where(gea-lottie){display:inline-block;width:var(--gea-lottie-width,auto);height:var(--gea-lottie-height,auto)}' +
    ':where(gea-lottie)>svg{display:block;width:100%;height:100%}'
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
  private svg: DomElement | null = null
  private loads = 0

  connectedCallback(): void {
    installStyle()
    if (!this.svg) {
      this.svg = document.createElementNS('http://www.w3.org/2000/svg', 'svg')
      this.appendChild(this.svg)
    }
    this.paint()
    const src = this.getAttribute('src')
    if (src !== null && src !== this.loadedSrc) void this.load(src)
    this.schedule()
  }

  disconnectedCallback(): void {
    cancelAnimationFrame(this.raf)
    this.raf = 0
  }

  attributeChangedCallback(name: string, _old: string | null, value: string | null): void {
    if (name === 'src') {
      if (value === null) {
        this.loads++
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

  playSegments(
    segments: readonly [number, number] | readonly (readonly [number, number])[],
    options?: { queue?: boolean }
  ): void {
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
    this.svg?.replaceChildren()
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
    if (this.backward() === was) return
    const phase = this.index + 1 < this.length() ? this.phase : 0
    this.index = this.length() - 1 - this.index
    if (this.program?.interpolates) {
      if (phase > 0) this.index--
      this.phase = phase > 0 ? 1 - phase : 0
    }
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
    if (!this.svg) return
    if (!program) {
      this.svg.replaceChildren()
      return
    }
    const viewBox = `0 0 ${program.width} ${program.height}`
    if (this.svg.getAttribute('viewBox') !== viewBox) this.svg.setAttribute('viewBox', viewBox)
    // Sample the current presentation time without crossing a segment boundary.
    const phase = program.interpolates && this.index + 1 < this.length() ? this.phase : 0
    program.draw(this.svg, this.frameNow() + (this.backward() ? -phase : phase))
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
