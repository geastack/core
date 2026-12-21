// SPDX-License-Identifier: Apache-2.0
// DOM handles draw into the same node bitmap and CanvasRenderingContext2D as
// direct embedded callers. Keep DOM object identity and saved options here.
declare function geaDomCanvasNew(): number
declare function geaDomCanvasFind(name: string): number
declare function geaDomCanvasDimension(id: number, width: boolean): number
declare function geaDomCanvasResize(id: number, width: number, height: number): void
declare function geaDomCanvasSetFillStyle(id: number, value: string): void
declare function geaDomCanvasSetStrokeStyle(id: number, value: string): void
declare function geaDomCanvasFillStyle(id: number): string
declare function geaDomCanvasStrokeStyle(id: number): string
// A private constructor alone leaves the instance structurally empty.
// Keep native paths and gradients distinct from plain records and each other.
declare class GeaDomPath {
  private readonly pathBrand: never
  private constructor()
}
declare class GeaDomGradient {
  private readonly gradientBrand: never
  private constructor()
}

declare function geaDomCanvasPath(svg: string): GeaDomPath
/** @gea-host-no-property-writes */
declare function geaDomCanvasGradient(kind: number, parameters: Float64Array): GeaDomGradient
// Adds a stop in the engine's shared paint storage. The JavaScript wrapper
// and its properties remain unchanged.
/** @gea-host-no-property-writes */
declare function geaDomCanvasColorStop(gradient: GeaDomGradient, offset: number, color: string): void
/** @gea-host-no-property-writes */
declare function geaDomCanvasSetGradient(id: number, stroke: boolean, gradient: GeaDomGradient): void
declare function geaDomCanvasSetShadowColor(id: number, value: string): void
declare function geaDomCanvasShadowColor(id: number): string
declare function geaDomCanvasSetShadowBlur(id: number, value: number): void
declare function geaDomCanvasShadowBlur(id: number): number
declare function geaDomCanvasSetShadowOffsetX(id: number, value: number): void
declare function geaDomCanvasShadowOffsetX(id: number): number
declare function geaDomCanvasSetShadowOffsetY(id: number, value: number): void
declare function geaDomCanvasShadowOffsetY(id: number): number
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
declare function geaDomCanvasRoundRect(id: number, x: number, y: number, width: number, height: number, radius: number): void
declare function geaDomCanvasArc(id: number, x: number, y: number, radius: number, start: number, end: number, ccw: boolean): void
declare function geaDomCanvasArcTo(id: number, x1: number, y1: number, x2: number, y2: number, radius: number): void
declare function geaDomCanvasEllipse(id: number, x: number, y: number, rx: number, ry: number, rotation: number, start: number, end: number, ccw: boolean): void
declare function geaDomCanvasQuadraticCurveTo(id: number, cx: number, cy: number, x: number, y: number): void
declare function geaDomCanvasBezierCurveTo(id: number, cx: number, cy: number, cx2: number, cy2: number, x: number, y: number): void
declare function geaDomCanvasFill(id: number, evenOdd: boolean): void
declare function geaDomCanvasStroke(id: number): void
declare function geaDomCanvasClip(id: number, evenOdd: boolean): void
/** @gea-host-no-property-writes */
declare function geaDomCanvasFillPath(id: number, path: GeaDomPath, evenOdd: boolean): void
/** @gea-host-no-property-writes */
declare function geaDomCanvasStrokePath(id: number, path: GeaDomPath): void
/** @gea-host-no-property-writes */
declare function geaDomCanvasClipPath(id: number, path: GeaDomPath, evenOdd: boolean): void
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
declare function geaDomCanvasDraw(id: number, bytes: Uint8Array, width: number, height: number, x: number, y: number, dw: number, dh: number, smooth: boolean): boolean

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

export class DomPath2D {
  readonly path: GeaDomPath

  constructor(svg = '') {
    this.path = geaDomCanvasPath(svg)
  }
}

export class DomCanvasGradient {
  private readonly gradient: GeaDomGradient

  constructor(kind: number, values: number[]) {
    const parameters = new Float64Array(6)
    parameters.set(values)
    this.gradient = geaDomCanvasGradient(kind, parameters)
  }

  addColorStop(offset: number, color: string): void {
    if (!(offset >= 0 && offset <= 1)) throw new RangeError('Gradient stop outside the interval [0,1]')
    geaDomCanvasColorStop(this.gradient, offset, color)
  }

  bind(id: number, stroke: boolean): void {
    geaDomCanvasSetGradient(id, stroke, this.gradient)
  }
}

type Paint = string | DomCanvasGradient
type FillRule = 'evenodd' | 'nonzero'

// Core saves the paint itself. Keep only JS object identity and options
// that aren't fields on the embedded drawing context.
class ContextState {
  fill: DomCanvasGradient | null = null
  stroke: DomCanvasGradient | null = null
  smoothing = true
  spacing = 0

  clone(): ContextState {
    const next = new ContextState()
    next.fill = this.fill
    next.stroke = this.stroke
    next.smoothing = this.smoothing
    next.spacing = this.spacing
    return next
  }
}

export class DomCanvasRenderingContext2D {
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
  }

  get fillStyle(): Paint { return this.state.fill ?? geaDomCanvasFillStyle(this.id) }
  set fillStyle(value: Paint) {
    if (typeof value === 'string') {
      geaDomCanvasSetFillStyle(this.id, value)
      this.state.fill = null
    } else {
      value.bind(this.id, false)
      this.state.fill = value
    }
  }
  get strokeStyle(): Paint { return this.state.stroke ?? geaDomCanvasStrokeStyle(this.id) }
  set strokeStyle(value: Paint) {
    if (typeof value === 'string') {
      geaDomCanvasSetStrokeStyle(this.id, value)
      this.state.stroke = null
    } else {
      value.bind(this.id, true)
      this.state.stroke = value
    }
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
  get imageSmoothingEnabled(): boolean { return this.state.smoothing }
  set imageSmoothingEnabled(value: boolean) { this.state.smoothing = value }
  get letterSpacing(): string { return this.state.spacing + 'px' }
  set letterSpacing(value: string) {
    const pixels = Number(value.slice(0, -2))
    if (value.endsWith('px') && Number.isFinite(pixels)) this.state.spacing = pixels
  }
  get shadowColor(): string { return geaDomCanvasShadowColor(this.id) }
  set shadowColor(value: string) { geaDomCanvasSetShadowColor(this.id, value) }
  get shadowBlur(): number { return geaDomCanvasShadowBlur(this.id) }
  set shadowBlur(value: number) { geaDomCanvasSetShadowBlur(this.id, value) }
  get shadowOffsetX(): number { return geaDomCanvasShadowOffsetX(this.id) }
  set shadowOffsetX(value: number) { geaDomCanvasSetShadowOffsetX(this.id, value) }
  get shadowOffsetY(): number { return geaDomCanvasShadowOffsetY(this.id) }
  set shadowOffsetY(value: number) { geaDomCanvasSetShadowOffsetY(this.id, value) }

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
    geaDomCanvasFillRect(this.id, x,y,width,height)
  }
  strokeRect(x: number, y: number, width: number, height: number): void {
    geaDomCanvasStrokeRect(this.id, x,y,width,height)
  }
  beginPath(): void { geaDomCanvasBeginPath(this.id) }
  closePath(): void { geaDomCanvasClosePath(this.id) }
  moveTo(x: number, y: number): void { geaDomCanvasMoveTo(this.id, x, y) }
  lineTo(x: number, y: number): void { geaDomCanvasLineTo(this.id, x, y) }
  rect(x: number, y: number, width: number, height: number): void { geaDomCanvasRect(this.id, x, y, width, height) }
  arc(x: number, y: number, radius: number, start: number, end: number, ccw = false): void {
    if (radius < 0) throw new RangeError('Negative arc radius')
    geaDomCanvasArc(this.id, x, y, radius, start, end, ccw)
  }
  arcTo(x1: number, y1: number, x2: number, y2: number, radius: number): void {
    if (radius < 0) throw new RangeError('Negative arc radius')
    geaDomCanvasArcTo(this.id, x1, y1, x2, y2, radius)
  }
  ellipse(x: number, y: number, rx: number, ry: number, rotation: number, start: number, end: number, ccw = false): void {
    if (rx < 0 || ry < 0) throw new RangeError('Negative ellipse radius')
    geaDomCanvasEllipse(this.id, x, y, rx, ry, rotation, start, end, ccw)
  }
  quadraticCurveTo(cx: number, cy: number, x: number, y: number): void {
    geaDomCanvasQuadraticCurveTo(this.id, cx, cy, x, y)
  }
  bezierCurveTo(cx: number, cy: number, cx2: number, cy2: number, x: number, y: number): void {
    geaDomCanvasBezierCurveTo(this.id, cx, cy, cx2, cy2, x, y)
  }
  roundRect(x: number, y: number, width: number, height: number, radius = 0): void {
    if (radius < 0) throw new RangeError('Negative corner radius')
    geaDomCanvasRoundRect(this.id, x, y, width, height, radius)
  }
  fill(path: DomPath2D | FillRule = 'nonzero', rule: FillRule = 'nonzero'): void {
    if (typeof path === 'string') geaDomCanvasFill(this.id, path === 'evenodd')
    else geaDomCanvasFillPath(this.id, path.path, rule === 'evenodd')
  }
  stroke(path?: DomPath2D): void {
    if (path === undefined) geaDomCanvasStroke(this.id)
    else geaDomCanvasStrokePath(this.id, path.path)
  }
  clip(path: DomPath2D | FillRule = 'nonzero', rule: FillRule = 'nonzero'): void {
    if (typeof path === 'string') geaDomCanvasClip(this.id, path === 'evenodd')
    else geaDomCanvasClipPath(this.id, path.path, rule === 'evenodd')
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
    this.drawText(text, x, y, maxWidth, false)
  }
  strokeText(text: string, x: number, y: number, maxWidth = Infinity): void {
    this.drawText(text, x, y, maxWidth, true)
  }
  private drawText(text: string, x: number, y: number, maxWidth: number, stroke: boolean): void {
    if (!(maxWidth > 0) || text.length === 0) return
    if (this.state.spacing === 0 && maxWidth === Infinity) {
      this.paintText(text, x, y, stroke)
      return
    }
    const metrics = this.measureText(text)
    if (maxWidth < metrics.width) {
      this.drawFittedText(text, x, y, maxWidth / metrics.width, metrics, stroke)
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

  // The host has no maxWidth parameter. Fit the rasterized line in user
  // space, then let Core apply the active transform, clip and shadow once.
  private drawFittedText(text: string, x: number, y: number, scale: number, metrics: DomTextMetrics, stroke: boolean): void {
    const m = new Float64Array(6)
    geaDomCanvasGetTransform(this.id, m)
    const k = Math.sqrt(Math.abs(m[0] * m[3] - m[1] * m[2]))
    if (k === 0) return
    const pad = Math.ceil((metrics.fontBoundingBoxAscent + metrics.fontBoundingBoxDescent) * k * 1.5) + 2
    const w = Math.ceil(metrics.width * k) + pad * 2, h = pad * 2
    if (textSurface === null) textSurface = new DomCanvas(w, h)
    const layer = textSurface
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
      ctx.strokeStyle = this.strokeStyle
      ctx.strokeText(text, pad / k + anchor, pad / k)
    } else {
      ctx.fillStyle = this.fillStyle
      ctx.fillText(text, pad / k + anchor, pad / k)
    }
    ctx.restore()
    const mask = ctx.getImageData(0, 0, w, h)
    const dx = x - (pad / k + anchor) * scale, dy = y - pad / k
    if (!this.drawBitmap(bytesOf(mask.data), w, h, dx, dy, w * scale / k, h / k)) {
      throw new Error('Could not composite the text bitmap')
    }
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
    if (!this.drawBitmap(bytes, sw, sh, dx, dy, dw, dh)) throw new Error('Could not draw the image')
  }

  private drawBitmap(bytes: Uint8Array, sw: number, sh: number, dx: number, dy: number, dw: number, dh: number): boolean {
    if (this.state.smoothing || this.globalCompositeOperation !== 'source-over') {
      return geaDomCanvasDraw(this.id, bytes, sw, sh, dx, dy, dw, dh, this.state.smoothing)
    }
    // The source-over fast path always filters magnification. Use Core's
    // unfiltered copy operation to place the texels in device space, then
    // composite at 1:1 with the destination's clip, alpha and shadows.
    const w = this.canvas.width, h = this.canvas.height
    if (!w || !h) return true
    if (copySurface === null) copySurface = new DomCanvas(w, h)
    const layer = copySurface
    if (layer.width !== w || layer.height !== h) layer.resize(w, h)
    const ctx = layer.getContext('2d')
    ctx.resetTransform()
    ctx.clearRect(0, 0, w, h)
    ctx.globalCompositeOperation = 'copy'
    const m = new Float64Array(6)
    geaDomCanvasGetTransform(this.id, m)
    ctx.setTransform(m[0], m[1], m[2], m[3], m[4], m[5])
    if (!geaDomCanvasDraw(ctx.id, bytes, sw, sh, dx, dy, dw, dh, false)) return false
    const image = bytesOf(layer.data)
    geaDomCanvasSave(this.id)
    this.resetTransform()
    const drawn = geaDomCanvasDraw(this.id, image, w, h, 0, 0, w, h, true)
    geaDomCanvasRestore(this.id)
    return drawn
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

let textSurface: DomCanvas | null = null
let copySurface: DomCanvas | null = null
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
