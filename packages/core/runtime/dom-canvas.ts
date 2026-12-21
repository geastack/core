// SPDX-License-Identifier: Apache-2.0
// The compiled DOM canvas uses the same NodeHandle and dom::Canvas2D as the Node DOM.
// The embedded CanvasRenderingContext2D API remains available for direct device drawing.
declare function geaDomCanvasNew(): number
declare function geaDomCanvasFind(name: string): number
declare function geaDomCanvasDimension(id: number, width: boolean): number
declare function geaDomCanvasResize(id: number, width: number, height: number): void
declare function geaDomCanvasSetFillStyle(id: number, value: string): void
declare function geaDomCanvasSetStrokeStyle(id: number, value: string): void
declare function geaDomCanvasFillStyle(id: number): string
declare function geaDomCanvasStrokeStyle(id: number): string
// Gradient stops are copied into native paint storage.
/** @gea-host-no-property-writes */
declare function geaDomCanvasSetGradient(id: number, stroke: boolean, kind: number, parameters: Float64Array, offsets: number[], colors: string[]): void
declare function geaDomCanvasSetFont(id: number, value: string): void
declare function geaDomCanvasFont(id: number): string
declare function geaDomCanvasSetTextAlign(id: number, value: string): void
declare function geaDomCanvasTextAlign(id: number): string
declare function geaDomCanvasSetTextBaseline(id: number, value: string): void
declare function geaDomCanvasTextBaseline(id: number): string
declare function geaDomCanvasSetLineJoin(id: number, value: string): void
declare function geaDomCanvasLineJoin(id: number): string
declare function geaDomCanvasSetLineCap(id: number, value: string): void
declare function geaDomCanvasLineCap(id: number): string
declare function geaDomCanvasSetGlobalAlpha(id: number, value: number): void
declare function geaDomCanvasGlobalAlpha(id: number): number
declare function geaDomCanvasSetLineWidth(id: number, value: number): void
declare function geaDomCanvasLineWidth(id: number): number
declare function geaDomCanvasSetCompositeOperation(id: number, value: string): void
declare function geaDomCanvasCompositeOperation(id: number): string
declare function geaDomCanvasSetImageSmoothing(id: number, value: boolean): void
declare function geaDomCanvasImageSmoothing(id: number): boolean
declare function geaDomCanvasSave(id: number): void
declare function geaDomCanvasRestore(id: number): void
declare function geaDomCanvasTranslate(id: number, x: number, y: number): void
declare function geaDomCanvasScale(id: number, x: number, y: number): void
declare function geaDomCanvasRotate(id: number, radians: number): void
declare function geaDomCanvasSetTransform(id: number, a: number, b: number, c: number, d: number, e: number, f: number): void
declare function geaDomCanvasTransform(id: number, a: number, b: number, c: number, d: number, e: number, f: number): void
// The native transform is copied into six caller-owned elements.
/** @gea-host-typed-array-element-writes */
declare function geaDomCanvasGetTransform(id: number, matrix: Float64Array): void
declare function geaDomCanvasResetTransform(id: number): void
declare function geaDomCanvasClearRect(id: number, x: number, y: number, width: number, height: number): void
declare function geaDomCanvasFillRect(id: number, x: number, y: number, width: number, height: number): void
declare function geaDomCanvasStrokeRect(id: number, x: number, y: number, width: number, height: number): void
declare function geaDomCanvasBeginPath(id: number): void
declare function geaDomCanvasClosePath(id: number): void
declare function geaDomCanvasMoveTo(id: number, x: number, y: number): void
declare function geaDomCanvasLineTo(id: number, x: number, y: number): void
declare function geaDomCanvasRect(id: number, x: number, y: number, width: number, height: number): void
declare function geaDomCanvasArc(id: number, x: number, y: number, radius: number, start: number, end: number, ccw: boolean): void
declare function geaDomCanvasEllipse(id: number, x: number, y: number, rx: number, ry: number, rotation: number, start: number, end: number, ccw: boolean): void
declare function geaDomCanvasQuadraticCurveTo(id: number, cx: number, cy: number, x: number, y: number): void
declare function geaDomCanvasBezierCurveTo(id: number, cx: number, cy: number, cx2: number, cy2: number, x: number, y: number): void
declare function geaDomCanvasFill(id: number, evenOdd: boolean): void
declare function geaDomCanvasStroke(id: number): void
declare function geaDomCanvasClip(id: number, evenOdd: boolean): void
declare function geaDomCanvasFillText(id: number, text: string, x: number, y: number): void
declare function geaDomCanvasStrokeText(id: number, text: string, x: number, y: number): void
// Text metrics and pixel reads fill caller buffers. Pixel uploads only read their inputs.
/** @gea-host-typed-array-element-writes */
declare function geaDomCanvasMeasure(id: number, text: string, metrics: Float64Array): void
/** @gea-host-typed-array-element-writes */
declare function geaDomCanvasRead(id: number, x: number, y: number, width: number, height: number, bytes: Uint8Array): boolean
/** @gea-host-no-property-writes */
declare function geaDomCanvasWrite(id: number, bytes: Uint8Array, width: number, height: number, x: number, y: number): boolean
/** @gea-host-no-property-writes */
declare function geaDomCanvasDraw(id: number, bytes: Uint8Array, width: number, height: number, x: number, y: number, dw: number, dh: number): boolean

export type DomCanvasTextAlign = 'start' | 'end' | 'left' | 'right' | 'center'
export interface DomCanvasImageSource {
  readonly data: Uint8Array | Uint8ClampedArray
  readonly width: number
  readonly height: number
}

export class DomImageData implements DomCanvasImageSource {
  readonly data: Uint8ClampedArray
  readonly width: number
  readonly height: number

  constructor(width: number, height: number) {
    this.width = Math.abs(Math.trunc(width))
    this.height = Math.abs(Math.trunc(height))
    if (!(this.width > 0 && this.height > 0)) throw new RangeError('ImageData requires non-zero dimensions')
    this.data = new Uint8ClampedArray(this.width * this.height * 4)
  }
}

function bytesOf(data: Uint8Array | Uint8ClampedArray): Uint8Array {
  return new Uint8Array(data.buffer, data.byteOffset, data.byteLength)
}

export class DomCanvasGradient {
  private readonly kind: number
  private readonly parameters: Float64Array
  private readonly colors: string[] = []
  private readonly offsets: number[] = []

  constructor(kind: number, values: number[]) {
    this.kind = kind
    this.parameters = new Float64Array(6)
    this.parameters.set(values)
  }

  addColorStop(offset: number, color: string): void {
    if (!(offset >= 0 && offset <= 1)) throw new RangeError('Gradient stop outside the interval [0,1]')
    this.offsets.push(offset)
    this.colors.push(color)
  }

  // A gradient can gain stops after it is assigned, including across save/restore.
  bind(id: number, stroke: boolean): void {
    geaDomCanvasSetGradient(id, stroke, this.kind, this.parameters, this.offsets, this.colors)
  }
}

type Paint = string | DomCanvasGradient
type FillRule = 'evenodd' | 'nonzero'

class ContextState {
  fill: DomCanvasGradient | null = null
  stroke: DomCanvasGradient | null = null
  spacing = 0
  shadowColor = 'rgba(0, 0, 0, 0)'
  shadowBlur = 0
  shadowOffsetX = 0
  shadowOffsetY = 0

  clone(): ContextState {
    const next = new ContextState()
    next.fill = this.fill
    next.stroke = this.stroke
    next.spacing = this.spacing
    next.shadowColor = this.shadowColor
    next.shadowBlur = this.shadowBlur
    next.shadowOffsetX = this.shadowOffsetX
    next.shadowOffsetY = this.shadowOffsetY
    return next
  }
}

// Parsed paths keep their coordinates in user space until painted. Calls
// building the context's own path instead capture the transform at the time
// of each command, so drawing a separate Path2D never discards that path.
class PathPart {
  readonly op: string
  readonly args: number[]
  readonly matrix: Float64Array | null

  constructor(op: string, args: number[], matrix: Float64Array | null) {
    this.op = op
    this.args = args
    this.matrix = matrix
  }

  apply(id: number): void {
    const m = this.matrix, v = this.args
    if (m !== null) geaDomCanvasSetTransform(id, m[0], m[1], m[2], m[3], m[4], m[5])
    switch (this.op) {
      case 'M': geaDomCanvasMoveTo(id, v[0], v[1]); break
      case 'L': geaDomCanvasLineTo(id, v[0], v[1]); break
      case 'Q': geaDomCanvasQuadraticCurveTo(id, v[0], v[1], v[2], v[3]); break
      case 'C': geaDomCanvasBezierCurveTo(id, v[0], v[1], v[2], v[3], v[4], v[5]); break
      case 'Z': geaDomCanvasClosePath(id); break
      case 'rect': geaDomCanvasRect(id, v[0], v[1], v[2], v[3]); break
      case 'arc': geaDomCanvasArc(id, v[0], v[1], v[2], v[3], v[4], v[5] !== 0); break
      case 'ellipse': geaDomCanvasEllipse(id, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7] !== 0); break
    }
  }
}

class PathReader {
  private readonly value: string
  private index = 0

  constructor(value: string) { this.value = value }
  next(): string {
    while (this.index < this.value.length && ' ,\r\n\t'.includes(this.value[this.index])) this.index++
    return this.index < this.value.length ? this.value[this.index] : ''
  }
  advance(): void { this.index++ }
  number(): number {
    this.next()
    const start = this.index
    if (this.value[this.index] === '-' || this.value[this.index] === '+') this.index++
    this.digits()
    if (this.value[this.index] === '.') {
      this.index++
      this.digits()
    }
    if (this.value[this.index] === 'e' || this.value[this.index] === 'E') {
      this.index++
      if (this.value[this.index] === '-' || this.value[this.index] === '+') this.index++
      this.digits()
    }
    const n = Number(this.value.slice(start, this.index))
    if (start === this.index || !Number.isFinite(n)) throw new Error('Invalid SVG coordinate')
    return n
  }
  private digits(): void {
    while (this.index < this.value.length && this.value.charCodeAt(this.index) >= 48 && this.value.charCodeAt(this.index) <= 57) this.index++
  }
}

export class DomPath2D {
  private readonly parts: PathPart[] = []

  constructor(svg = '') {
    const input = new PathReader(svg)
    let op = '', x = 0, y = 0, sx = 0, sy = 0
    while (input.next() !== '') {
      const first = input.next()
      if (!'0123456789+-.'.includes(first)) {
        op = first
        input.advance()
      }
      const code = op.toUpperCase()
      const a = code === op ? 0 : x, b = code === op ? 0 : y
      if (code === 'Z') {
        this.parts.push(new PathPart('Z', [], null))
        x = sx
        y = sy
        op = ''
        continue
      }
      if (code === 'H') {
        x = input.number() + a
        this.parts.push(new PathPart('L', [x, y], null))
        continue
      }
      if (code === 'V') {
        y = input.number() + b
        this.parts.push(new PathPart('L', [x, y], null))
        continue
      }
      if (code !== 'M' && code !== 'L' && code !== 'Q' && code !== 'C') throw new Error('Unsupported SVG path command ' + op)
      const args: number[] = []
      const pairs = code === 'C' ? 3 : code === 'Q' ? 2 : 1
      for (let i = 0; i < pairs; i++) {
        x = input.number() + a
        y = input.number() + b
        args.push(x, y)
      }
      this.parts.push(new PathPart(code, args, null))
      if (code === 'M') {
        sx = x
        sy = y
        op = op === 'M' ? 'L' : 'l'
      }
    }
  }
  clear(): void { this.parts.length = 0 }
  record(id: number, op: string, args: number[]): void {
    const matrix = new Float64Array(6)
    geaDomCanvasGetTransform(id, matrix)
    this.parts.push(new PathPart(op, args, matrix))
  }
  apply(id: number): void {
    geaDomCanvasBeginPath(id)
    geaDomCanvasSave(id)
    for (const part of this.parts) part.apply(id)
    geaDomCanvasRestore(id)
  }
}

export class DomCanvasRenderingContext2D {
  private readonly path = new DomPath2D()
  readonly canvas: DomCanvas
  private readonly id: number
  private readonly stack: ContextState[] = []
  private state = new ContextState()

  constructor(canvas: DomCanvas, id: number) {
    this.canvas = canvas
    this.id = id
  }

  resetState(): void {
    this.state = new ContextState()
    this.stack.length = 0
    this.path.clear()
  }

  get fillStyle(): Paint { return this.state.fill ?? geaDomCanvasFillStyle(this.id) }
  set fillStyle(value: Paint) {
    if (typeof value === 'string') {
      geaDomCanvasSetFillStyle(this.id, value)
      this.state.fill = null
    } else this.state.fill = value
  }
  get strokeStyle(): Paint { return this.state.stroke ?? geaDomCanvasStrokeStyle(this.id) }
  set strokeStyle(value: Paint) {
    if (typeof value === 'string') {
      geaDomCanvasSetStrokeStyle(this.id, value)
      this.state.stroke = null
    } else this.state.stroke = value
  }
  get font(): string { return geaDomCanvasFont(this.id) }
  set font(value: string) { geaDomCanvasSetFont(this.id, value) }
  get textAlign(): string { return geaDomCanvasTextAlign(this.id) }
  set textAlign(value: string) { geaDomCanvasSetTextAlign(this.id, value) }
  get textBaseline(): string { return geaDomCanvasTextBaseline(this.id) }
  set textBaseline(value: string) { geaDomCanvasSetTextBaseline(this.id, value) }
  get lineCap(): string { return geaDomCanvasLineCap(this.id) }
  set lineCap(value: string) { geaDomCanvasSetLineCap(this.id, value) }
  get lineJoin(): string { return geaDomCanvasLineJoin(this.id) }
  set lineJoin(value: string) { geaDomCanvasSetLineJoin(this.id, value) }
  get lineWidth(): number { return geaDomCanvasLineWidth(this.id) }
  set lineWidth(value: number) { geaDomCanvasSetLineWidth(this.id, value) }
  get globalAlpha(): number { return geaDomCanvasGlobalAlpha(this.id) }
  set globalAlpha(value: number) { geaDomCanvasSetGlobalAlpha(this.id, value) }
  get globalCompositeOperation(): string { return geaDomCanvasCompositeOperation(this.id) }
  set globalCompositeOperation(value: string) { geaDomCanvasSetCompositeOperation(this.id, value) }
  get imageSmoothingEnabled(): boolean { return geaDomCanvasImageSmoothing(this.id) }
  set imageSmoothingEnabled(value: boolean) { geaDomCanvasSetImageSmoothing(this.id, value) }
  get letterSpacing(): string { return this.state.spacing + 'px' }
  set letterSpacing(value: string) {
    const pixels = Number(value.slice(0, -2))
    if (value.endsWith('px') && Number.isFinite(pixels)) this.state.spacing = pixels
  }
  get shadowColor(): string { return this.state.shadowColor }
  set shadowColor(value: string) { this.state.shadowColor = value }
  get shadowBlur(): number { return this.state.shadowBlur }
  set shadowBlur(value: number) { if (Number.isFinite(value) && value >= 0) this.state.shadowBlur = value }
  get shadowOffsetX(): number { return this.state.shadowOffsetX }
  set shadowOffsetX(value: number) { if (Number.isFinite(value)) this.state.shadowOffsetX = value }
  get shadowOffsetY(): number { return this.state.shadowOffsetY }
  set shadowOffsetY(value: number) { if (Number.isFinite(value)) this.state.shadowOffsetY = value }

  save(): void {
    geaDomCanvasSave(this.id)
    this.stack.push(this.state.clone())
  }
  restore(): void {
    const saved = this.stack.pop()
    if (!saved) return
    this.state = saved
    geaDomCanvasRestore(this.id)
  }
  translate(x: number, y: number): void { geaDomCanvasTranslate(this.id, x, y) }
  scale(x: number, y: number): void { geaDomCanvasScale(this.id, x, y) }
  rotate(radians: number): void { geaDomCanvasRotate(this.id, radians) }
  transform(a: number, b: number, c: number, d: number, e: number, f: number): void { geaDomCanvasTransform(this.id, a,b,c,d,e,f) }
  setTransform(a: number, b: number, c: number, d: number, e: number, f: number): void { geaDomCanvasSetTransform(this.id, a,b,c,d,e,f) }
  resetTransform(): void { geaDomCanvasResetTransform(this.id) }
  clearRect(x: number, y: number, width: number, height: number): void { geaDomCanvasClearRect(this.id, x,y,width,height) }
  fillRect(x: number, y: number, width: number, height: number): void {
    this.requireUnshadowed()
    this.state.fill?.bind(this.id, false)
    geaDomCanvasFillRect(this.id, x,y,width,height)
  }
  strokeRect(x: number, y: number, width: number, height: number): void {
    this.requireUnshadowed()
    this.state.stroke?.bind(this.id, true)
    geaDomCanvasStrokeRect(this.id, x,y,width,height)
  }
  beginPath(): void { this.path.clear() }
  closePath(): void { this.path.record(this.id, 'Z', []) }
  moveTo(x: number, y: number): void { this.path.record(this.id, 'M', [x, y]) }
  lineTo(x: number, y: number): void { this.path.record(this.id, 'L', [x, y]) }
  rect(x: number, y: number, width: number, height: number): void { this.path.record(this.id, 'rect', [x, y, width, height]) }
  arc(x: number, y: number, radius: number, start: number, end: number, ccw = false): void {
    if (radius < 0) throw new RangeError('Negative arc radius')
    this.path.record(this.id, 'arc', [x, y, radius, start, end, ccw ? 1 : 0])
  }
  ellipse(x: number, y: number, rx: number, ry: number, rotation: number, start: number, end: number, ccw = false): void {
    if (rx < 0 || ry < 0) throw new RangeError('Negative ellipse radius')
    this.path.record(this.id, 'ellipse', [x, y, rx, ry, rotation, start, end, ccw ? 1 : 0])
  }
  quadraticCurveTo(cx: number, cy: number, x: number, y: number): void { this.path.record(this.id, 'Q', [cx, cy, x, y]) }
  bezierCurveTo(cx: number, cy: number, cx2: number, cy2: number, x: number, y: number): void {
    this.path.record(this.id, 'C', [cx, cy, cx2, cy2, x, y])
  }
  roundRect(x: number, y: number, width: number, height: number, radius = 0): void {
    if (radius < 0) throw new RangeError('Negative corner radius')
    const r = Math.min(radius, Math.abs(width) / 2, Math.abs(height) / 2)
    if (!r) { this.rect(x, y, width, height); return }
    // The four quarter arcs join the straight edges in the current path.
    const sx = Math.sign(width), sy = Math.sign(height), reverse = sx !== sy
    this.moveTo(x + sx * r, y)
    for (let i = 0; i < 4; i++) {
      const first = i === 0 || i === 1, top = i === 0 || i === 3
      const cx = x + (first ? width - sx * r : sx * r)
      const cy = y + (top ? sy * r : height - sy * r)
      const angle = Math.atan2(sy * Math.sin(i * Math.PI / 2), sx * Math.cos(i * Math.PI / 2))
      this.arc(cx, cy, r, angle + (reverse ? Math.PI / 2 : -Math.PI / 2), angle, reverse)
    }
    this.closePath()
  }
  fill(path: DomPath2D | FillRule = 'nonzero', rule: FillRule = 'nonzero'): void {
    this.requireUnshadowed()
    this.state.fill?.bind(this.id, false)
    if (typeof path === 'string') {
      this.path.apply(this.id)
      geaDomCanvasFill(this.id, path === 'evenodd')
    } else {
      path.apply(this.id)
      geaDomCanvasFill(this.id, rule === 'evenodd')
    }
  }
  stroke(path: DomPath2D = this.path): void {
    this.requireUnshadowed()
    this.state.stroke?.bind(this.id, true)
    path.apply(this.id)
    geaDomCanvasStroke(this.id)
  }
  clip(path: DomPath2D | FillRule = 'nonzero', rule: FillRule = 'nonzero'): void {
    if (typeof path === 'string') {
      this.path.apply(this.id)
      geaDomCanvasClip(this.id, path === 'evenodd')
    } else {
      path.apply(this.id)
      geaDomCanvasClip(this.id, rule === 'evenodd')
    }
  }

  createLinearGradient(x0: number, y0: number, x1: number, y1: number): DomCanvasGradient {
    return new DomCanvasGradient(1, [x0, y0, x1, y1])
  }
  createRadialGradient(x0: number, y0: number, r0: number, x1: number, y1: number, r1: number): DomCanvasGradient {
    if (r0 < 0 || r1 < 0) throw new RangeError('Negative gradient radius')
    return new DomCanvasGradient(2, [x0, y0, r0, x1, y1, r1])
  }
  createConicGradient(startAngle: number, x: number, y: number): DomCanvasGradient {
    return new DomCanvasGradient(3, [startAngle, x, y])
  }

  measureText(text: string): DomTextMetrics {
    const metrics = new Float64Array(7)
    geaDomCanvasMeasure(this.id, text, metrics)
    let width = metrics[0]
    if (this.state.spacing !== 0) {
      // The spaced run is drawn one glyph at a time, without pair kerning.
      const advance = new Float64Array(7)
      width = 0
      for (const glyph of text) {
        geaDomCanvasMeasure(this.id, glyph, advance)
        width += advance[0] + this.state.spacing
      }
    }
    const align = this.textAlign
    const left = align === 'center' ? width / 2 : align === 'end' || align === 'right' ? width : 0
    return {
      width, actualBoundingBoxLeft: left, actualBoundingBoxRight: width - left,
      actualBoundingBoxAscent: metrics[3], actualBoundingBoxDescent: metrics[4],
      fontBoundingBoxAscent: metrics[5], fontBoundingBoxDescent: metrics[6]
    }
  }

  fillText(text: string, x: number, y: number, maxWidth = Infinity): void {
    this.state.fill?.bind(this.id, false)
    this.drawText(text, x, y, maxWidth, false)
  }
  strokeText(text: string, x: number, y: number, maxWidth = Infinity): void {
    this.state.stroke?.bind(this.id, true)
    this.drawText(text, x, y, maxWidth, true)
  }
  private drawText(text: string, x: number, y: number, maxWidth: number, stroke: boolean): void {
    if (!(maxWidth > 0) || text.length === 0) return
    const shadow = this.hasShadow()
    if (!shadow && this.state.spacing === 0 && maxWidth === Infinity) {
      this.paintText(text, x, y, stroke)
      return
    }
    const metrics = this.measureText(text)
    const scale = metrics.width > maxWidth ? maxWidth / metrics.width : 1
    if (shadow) this.drawTextLayer(text, x, y, scale, metrics, stroke, true)
    if (scale < 1) {
      this.drawTextLayer(text, x, y, scale, metrics, stroke, false)
      return
    }
    if (this.state.spacing === 0) {
      this.paintText(text, x, y, stroke)
      return
    }
    geaDomCanvasSave(this.id)
    this.translate(x - metrics.actualBoundingBoxLeft, y)
    this.textAlign = 'left'
    this.paintText(text, 0, 0, stroke)
    geaDomCanvasRestore(this.id)
  }
  private paintText(text: string, x: number, y: number, stroke: boolean): void {
    if (this.state.spacing === 0) {
      if (stroke) geaDomCanvasStrokeText(this.id, text, x, y)
      else geaDomCanvasFillText(this.id, text, x, y)
      return
    }
    const advance = new Float64Array(7)
    for (const glyph of text) {
      if (stroke) geaDomCanvasStrokeText(this.id, glyph, x, y)
      else geaDomCanvasFillText(this.id, glyph, x, y)
      geaDomCanvasMeasure(this.id, glyph, advance)
      x += advance[0] + this.state.spacing
    }
  }

  private hasShadow(): boolean {
    return this.state.shadowColor !== 'rgba(0, 0, 0, 0)' &&
      (this.state.shadowBlur > 0 || this.state.shadowOffsetX !== 0 || this.state.shadowOffsetY !== 0)
  }
  private requireUnshadowed(): void {
    if (this.hasShadow()) throw new Error('DOM canvas supports shadows only on text')
  }
  private drawTextLayer(text: string, x: number, y: number, scale: number, metrics: DomTextMetrics, stroke: boolean, shadow: boolean): void {
    // Canvas2D sizes glyphs by sqrt(abs(det(matrix))). Applying scaleX to
    // that transform would also change the text height and exceed maxWidth.
    // Instead fit the rasterized line horizontally, keeping the anchor fixed.
    // This same padded line box gives shadows their device-space alpha mask.
    const m = new Float64Array(6)
    geaDomCanvasGetTransform(this.id, m)
    const k = Math.sqrt(Math.abs(m[0] * m[3] - m[1] * m[2]))
    if (k === 0) return
    const sigma = shadow ? this.shadowBlur / 2 : 0
    const pad = Math.ceil((metrics.fontBoundingBoxAscent + metrics.fontBoundingBoxDescent) * k * 1.5 + sigma * 3) + 2
    const w = Math.ceil(metrics.width * k) + pad * 2, h = pad * 2
    if (shadowSurface === null) shadowSurface = new DomCanvas(w, h)
    const layer = shadowSurface
    if (layer.width < w || layer.height < h) layer.resize(Math.max(w, layer.width), Math.max(h, layer.height))
    const ctx = layer.getContext('2d')
    ctx.clearRect(0, 0, w, h)
    ctx.save()
    ctx.font = this.font
    ctx.textAlign = this.textAlign
    ctx.textBaseline = this.textBaseline
    ctx.state.spacing = this.state.spacing
    ctx.scale(k, k)
    const anchor = metrics.actualBoundingBoxLeft
    if (stroke) {
      ctx.strokeStyle = shadow ? this.shadowColor : this.strokeStyle
      ctx.strokeText(text, pad / k + anchor, pad / k)
    } else {
      ctx.fillStyle = shadow ? this.shadowColor : this.fillStyle
      ctx.fillText(text, pad / k + anchor, pad / k)
    }
    ctx.restore()
    const mask = ctx.getImageData(0, 0, w, h)
    if (sigma > 0) blurAlpha(mask, sigma)
    const dx = m[0] * x + m[2] * y + m[4] + (shadow ? this.shadowOffsetX : 0) - (pad + anchor * k) * scale
    const dy = m[1] * x + m[3] * y + m[5] + (shadow ? this.shadowOffsetY : 0) - pad
    geaDomCanvasSave(this.id)
    this.resetTransform()
    const drawn = geaDomCanvasDraw(this.id, bytesOf(mask.data), w, h, dx, dy, w * scale, h)
    geaDomCanvasRestore(this.id)
    if (!drawn) throw new Error('Could not composite the text bitmap')
  }

  createImageData(width: number, height: number): DomImageData {
    return new DomImageData(width, height)
  }
  getImageData(x: number, y: number, width: number, height: number): DomImageData {
    const image = new DomImageData(width, height)
    if (width < 0) x -= image.width
    if (height < 0) y -= image.height
    if (!geaDomCanvasRead(this.id, Math.trunc(x), Math.trunc(y), image.width, image.height, bytesOf(image.data))) {
      throw new Error('Could not read the DOM canvas bitmap')
    }
    return image
  }
  putImageData(image: DomImageData, x: number, y: number): void {
    if (image.data.length !== image.width * image.height * 4) throw new RangeError('Invalid ImageData buffer')
    if (!geaDomCanvasWrite(this.id, bytesOf(image.data), image.width, image.height, Math.trunc(x), Math.trunc(y))) {
      throw new Error('Could not write the DOM canvas bitmap')
    }
  }

  drawImage(source: DomCanvasImageSource, dx: number, dy: number): void
  drawImage(source: DomCanvasImageSource, dx: number, dy: number, dw: number, dh: number): void
  drawImage(source: DomCanvasImageSource, sx: number, sy: number, sw: number, sh: number, dx: number, dy: number, dw: number, dh: number): void
  drawImage(source: DomCanvasImageSource, x: number, y: number, w = source.width, h = source.height,
    destX?: number, destY?: number, destW?: number, destH?: number): void {
    this.requireUnshadowed()
    const width = source.width, height = source.height
    const pixels = bytesOf(source.data)
    if (!Number.isInteger(width) || !Number.isInteger(height) || width <= 0 || height <= 0 ||
        width * height * 4 !== pixels.length) throw new RangeError('Expected a packed RGBA8 image')
    let dx = x, dy = y, dw = w, dh = h
    let sw = width, sh = height, bytes = pixels
    if (destX !== undefined && destY !== undefined && destW !== undefined && destH !== undefined) {
      if (w < 0) { x += w; w = -w }
      if (h < 0) { y += h; h = -h }
      if (destW < 0) { destX += destW; destW = -destW }
      if (destH < 0) { destY += destH; destH = -destH }
      if (!(Number.isInteger(x) && Number.isInteger(y) && Number.isInteger(w) && Number.isInteger(h))) {
        throw new RangeError('DOM canvas requires integer image crop coordinates')
      }
      const left = Math.max(0, x), top = Math.max(0, y)
      sw = Math.min(width, x + w) - left
      sh = Math.min(height, y + h) - top
      if (sw <= 0 || sh <= 0) return
      dx = destX + (left - x) * destW / w
      dy = destY + (top - y) * destH / h
      dw = sw * destW / w
      dh = sh * destH / h
      if (sw !== width || sh !== height) {
        bytes = new Uint8Array(sw * sh * 4)
        for (let row = 0; row < sh; row++) {
          const start = ((top + row) * width + left) * 4
          bytes.set(pixels.subarray(start, start + sw * 4), row * sw * 4)
        }
      }
    }
    if (dw < 0) { dx += dw; dw = -dw }
    if (dh < 0) { dy += dh; dh = -dh }
    if (dw === 0 || dh === 0) return
    if (!geaDomCanvasDraw(this.id, bytes, sw, sh, dx, dy, dw, dh)) throw new Error('Could not draw the image')
  }
}

export interface DomTextMetrics {
  width: number
  actualBoundingBoxLeft: number
  actualBoundingBoxRight: number
  actualBoundingBoxAscent: number
  actualBoundingBoxDescent: number
  fontBoundingBoxAscent: number
  fontBoundingBoxDescent: number
}

function blurAlpha(mask: DomImageData, sigma: number): void {
  const width = mask.width, height = mask.height, bytes = mask.data
  let color = 0
  while (color < bytes.length && bytes[color + 3] === 0) color += 4
  if (color === bytes.length) return
  const red = bytes[color], green = bytes[color + 1], blue = bytes[color + 2]
  const radius = Math.ceil(3 * sigma)
  const weights = new Float32Array(2 * radius + 1)
  let sum = 0
  for (let k = -radius; k <= radius; k++) {
    weights[k + radius] = Math.exp(-0.5 * (k / sigma) ** 2)
    sum += weights[k + radius]
  }
  const row = new Float32Array(width * height)
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      let alpha = 0
      for (let k = Math.max(-x, -radius); k <= Math.min(radius, width - x - 1); k++) {
        alpha += weights[k + radius] * bytes[(y * width + x + k) * 4 + 3]
      }
      row[y * width + x] = alpha / sum
    }
  }
  for (let y = 0; y < height; y++) {
    for (let x = 0; x < width; x++) {
      let alpha = 0
      for (let k = Math.max(-y, -radius); k <= Math.min(radius, height - y - 1); k++) {
        alpha += weights[k + radius] * row[(y + k) * width + x]
      }
      const p = (y * width + x) * 4
      bytes[p] = red
      bytes[p + 1] = green
      bytes[p + 2] = blue
      bytes[p + 3] = Math.round(alpha / sum)
    }
  }
}

export class DomCanvas implements DomCanvasImageSource {
  private readonly id: number
  private readonly context: DomCanvasRenderingContext2D

  constructor(width = 300, height = 150, element = -1) {
    this.id = element < 0 ? geaDomCanvasNew() : element
    if (this.id < 0) throw new Error('Could not create a DOM canvas')
    this.context = new DomCanvasRenderingContext2D(this, this.id)
    if (element < 0) this.resize(width, height)
  }
  resize(width: number, height: number): void {
    geaDomCanvasResize(this.id, Math.max(0, Math.trunc(width)), Math.max(0, Math.trunc(height)))
    this.context.resetState()
  }
  get width(): number { return geaDomCanvasDimension(this.id, true) }
  set width(value: number) { this.resize(value, this.height) }
  get height(): number { return geaDomCanvasDimension(this.id, false) }
  set height(value: number) { this.resize(this.width, value) }
  // The host bitmap is CPU-backed and always directly readable.
  getContext(kind: '2d', _options?: { willReadFrequently?: boolean }): DomCanvasRenderingContext2D {
    if (kind !== '2d') throw new TypeError('Expected a 2D context')
    return this.context
  }
  get data(): Uint8ClampedArray {
    return this.context.getImageData(0, 0, this.width, this.height).data
  }
}

let shadowSurface: DomCanvas | null = null
const namedCanvases = new Map<number, DomCanvas>()

export function domCanvasById(name: string): DomCanvas | null {
  const id = geaDomCanvasFind(name)
  if (id < 0) return null
  let canvas = namedCanvases.get(id)
  if (canvas === undefined) {
    canvas = new DomCanvas(300, 150, id)
    namedCanvases.set(id, canvas)
  }
  return canvas
}
