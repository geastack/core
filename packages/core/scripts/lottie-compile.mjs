#!/usr/bin/env node
// Compiles a Lottie JSON file into the binary draw program described in
// docs/lottie-format.md. It runs lottie-web's canvas renderer against a
// recording context, so it replaces window/document globals: run it as its
// own process.
//
//   node lottie-compile.mjs <input.json> <output.bin>
import fs from 'node:fs'
import { createRequire } from 'node:module'
import { pathToFileURL } from 'node:url'

const require = createRequire(import.meta.url)

const IDENTITY = [1, 0, 0, 1, 0, 0]
const STYLE_PROPS = ['fillStyle', 'strokeStyle', 'globalAlpha', 'lineWidth', 'lineCap', 'lineJoin', 'miterLimit']
const COMMANDS = { M: 0, L: 1, C: 2, Z: 3 }
const CAPS = { butt: 0, round: 1, square: 2 }
const JOINS = { miter: 0, round: 1, bevel: 2 }
const SAME = 0xffff
// A marker record holds 28 bytes of name including its NUL.
const MARKER_NAME_BYTES = 27

class LottieCompileError extends Error {}

function fail(message) {
  throw new LottieCompileError(message)
}

function loadLottieWeb() {
  let JSDOM
  try {
    ;({ JSDOM } = require('jsdom'))
    require.resolve('lottie-web/build/player/lottie_light_canvas.js')
  } catch {
    fail('needs the optional dependencies lottie-web and jsdom of @geastack/core: npm install lottie-web jsdom')
  }
  const dom = new JSDOM('<!doctype html><body></body>', { pretendToBeVisual: true })
  globalThis.window = dom.window
  globalThis.document = dom.window.document
  Object.defineProperty(globalThis, 'navigator', { value: dom.window.navigator, configurable: true })
  // jsdom has no 2D canvas; lottie-web only needs one at startup for an image placeholder.
  dom.window.HTMLCanvasElement.prototype.getContext = () => new Proxy({}, { get: () => () => {}, set: () => true })
  // The light build has no expressions plugin, so nothing in the JSON can reach eval.
  return require('lottie-web/build/player/lottie_light_canvas.js')
}

// Lottie stores an expression as a string `x` on an animated property.
function hasExpression(value) {
  if (!value || typeof value != 'object') return false
  if (typeof value.x == 'string') return true
  return Object.values(value).some(hasExpression)
}

// Names the first feature v1 cannot draw, so the error points at a layer.
function checkSupported(data) {
  const visit = (layers, where) => {
    for (const layer of layers || []) {
      const name = `${where}layer "${layer.nm ?? layer.ind}"`
      if (layer.ty == 2) fail(`${name} is an image layer; images are not supported yet`)
      if (layer.ty == 5) fail(`${name} is a text layer; text is not supported yet`)
      if (layer.hasMask || layer.masksProperties?.length) fail(`${name} has a mask; masks are not supported yet`)
      if (layer.tt) fail(`${name} uses a track matte; mattes are not supported yet`)
      if (hasExpression(layer)) fail(`${name} uses an expression; expressions are not supported`)
      if (/"ty":"g[fs]"/.test(JSON.stringify(layer.shapes ?? []))) fail(`${name} uses a gradient; gradients are not supported yet`)
      if (layer.ty == 0) {
        const asset = data.assets?.find((a) => a.id == layer.refId)
        visit(asset?.layers, `${name} > `)
      }
    }
  }
  visit(data.layers, '')
}

function multiply(m, [a, b, c, d, e, f]) {
  return [
    m[0] * a + m[2] * b,
    m[1] * a + m[3] * b,
    m[0] * c + m[2] * d,
    m[1] * c + m[3] * d,
    m[0] * e + m[2] * f + m[4],
    m[1] * e + m[3] * f + m[5]
  ]
}

// A 2D context that keeps the full drawing state itself, so every recorded op
// is complete even when lottie-web skips setting a style it set last frame.
function createRecorder(width, height) {
  let state = {
    matrix: IDENTITY,
    clips: [],
    fillStyle: '#000',
    strokeStyle: '#000',
    globalAlpha: 1,
    lineWidth: 1,
    lineCap: 'butt',
    lineJoin: 'miter',
    miterLimit: 10
  }
  const stack = []
  let path = []
  let ops = []

  const paintOf = (styleProp) => ({ color: state[styleProp], alpha: state.globalAlpha, matrix: state.matrix, clips: state.clips })

  const methods = {
    save: () => stack.push({ ...state, clips: [...state.clips] }),
    restore: () => {
      if (stack.length) state = stack.pop()
    },
    setTransform: (...m) => {
      state.matrix = m
    },
    transform: (...m) => {
      state.matrix = multiply(state.matrix, m)
    },
    beginPath: () => {
      path = []
    },
    moveTo: (x, y) => path.push(['M', x, y]),
    lineTo: (x, y) => path.push(['L', x, y]),
    bezierCurveTo: (...p) => path.push(['C', ...p]),
    closePath: () => path.push(['Z']),
    rect: (x, y, w, h) => path.push(['M', x, y], ['L', x + w, y], ['L', x + w, y + h], ['L', x, y + h], ['Z']),
    clip: () => state.clips.push({ path, matrix: state.matrix }),
    fill: (rule) => ops.push({ op: 'fill', path, rule: rule || 'nonzero', ...paintOf('fillStyle') }),
    stroke: () =>
      ops.push({
        op: 'stroke',
        path,
        ...paintOf('strokeStyle'),
        width: state.lineWidth,
        cap: state.lineCap,
        join: state.lineJoin,
        miter: state.miterLimit
      }),
    clearRect: () => {}
  }

  const ctx = new Proxy(
    { canvas: { width, height } },
    {
      get(target, name) {
        if (name in target) return target[name]
        if (STYLE_PROPS.includes(name)) return state[name]
        if (methods[name]) return methods[name]
        if (typeof name == 'string') return () => fail(`canvas call "${name}" is not supported yet`)
      },
      set(target, name, value) {
        if (!STYLE_PROPS.includes(name)) fail(`canvas property "${String(name)}" is not supported yet`)
        if ((name == 'fillStyle' || name == 'strokeStyle') && typeof value != 'string') fail('gradients and patterns are not supported yet')
        state[name] = value
        return true
      }
    }
  )

  return { ctx, take: () => ops.splice(0) }
}

function trace(lottie, data) {
  const recorder = createRecorder(data.w, data.h)
  const anim = lottie.loadAnimation({
    renderer: 'canvas',
    loop: false,
    autoplay: false,
    animationData: data,
    rendererSettings: { context: recorder.ctx, clearCanvas: true }
  })

  const frames = []
  for (let f = 0; f < data.op - data.ip; f++) {
    anim.goToAndStop(f, true)
    recorder.take()
    // lottie-web skips frames it thinks are unchanged; force a full draw so every frame is complete.
    anim.renderer.renderFrame(anim.currentFrame + anim.firstFrame, true)
    frames.push(recorder.take())
  }
  anim.destroy()
  return frames
}

// lottie-web clips every frame to the composition rectangle; the element's own bounds already do that.
function isCompositionClip({ path, matrix }, data) {
  const corners = path.filter((p) => p.length > 1).map(([, x, y]) => [x, y])
  const identity = matrix.every((v, i) => Math.abs(v - IDENTITY[i]) < 1e-6)
  return identity && corners.length == 4 && corners.every(([x, y]) => (x == 0 || x == data.w) && (y == 0 || y == data.h))
}

function parseColor(css) {
  const hex = /^#([0-9a-f]{6})$/i.exec(css)
  if (hex) return [0, 2, 4].map((i) => parseInt(hex[1].slice(i, i + 2), 16)).concat(255)

  const rgb = /^rgba?\(([^)]+)\)$/.exec(css.replace(/\s/g, ''))
  if (!rgb) fail(`colour "${css}" is not supported`)
  const [r, g, b, a = 1] = rgb[1].split(',').map(Number)
  return [r, g, b, Math.round(a * 255)]
}

function boundsOf(path, [a, b, c, d, e, f], pad) {
  let x0 = Infinity
  let y0 = Infinity
  let x1 = -Infinity
  let y1 = -Infinity
  for (const [, ...p] of path) {
    for (let i = 0; i < p.length; i += 2) {
      const x = a * p[i] + c * p[i + 1] + e
      const y = b * p[i] + d * p[i + 1] + f
      x0 = Math.min(x0, x)
      y0 = Math.min(y0, y)
      x1 = Math.max(x1, x)
      y1 = Math.max(y1, y)
    }
  }
  return [x0 - pad, y0 - pad, x1 + pad, y1 + pad]
}

function union(a, b) {
  if (!a) return b
  return [Math.min(a[0], b[0]), Math.min(a[1], b[1]), Math.max(a[2], b[2]), Math.max(a[3], b[3])]
}

// Turns recorded ops into tables (paths, paints, matrices) and per-frame op lists.
function encode(data, recorded) {
  const tables = { paths: [], paints: [], matrices: [] }
  const index = { paths: new Map(), paints: new Map(), matrices: new Map() }
  const intern = (kind, value) => {
    const key = JSON.stringify(value)
    if (!index[kind].has(key)) {
      index[kind].set(key, tables[kind].length)
      tables[kind].push(value)
    }
    return index[kind].get(key)
  }

  const frames = recorded.map((ops) => {
    let box = null
    const out = []
    for (const op of ops) {
      if (op.clips.some((clip) => !isCompositionClip(clip, data))) fail('clipping paths (masks, mattes) are not supported yet')
      if (op.alpha <= 0 || !op.path.length) continue

      const [r, g, b, a] = parseColor(op.color)
      const fill = op.op == 'fill'
      const paint = fill
        ? [0, op.rule == 'evenodd' ? 1 : 0, 0, r, g, b, a, 0, 0]
        : [1, CAPS[op.cap], JOINS[op.join], r, g, b, a, op.width, op.miter]
      const scale = Math.sqrt(Math.abs(op.matrix[0] * op.matrix[3] - op.matrix[1] * op.matrix[2]))
      // Miter joins reach miterLimit × half the width; square caps reach √2 × half the width.
      const reach = op.join == 'miter' ? Math.max(op.miter, Math.SQRT2) : Math.SQRT2
      box = union(box, boundsOf(op.path, op.matrix, fill ? 1 : (op.width * scale * reach) / 2 + 1))
      out.push([intern('paths', op.path), intern('paints', paint), intern('matrices', op.matrix), Math.round(op.alpha * 255)])
    }
    const clamp = (v, max) => Math.max(0, Math.min(max, v))
    const intBox = box
      ? [
          clamp(Math.floor(box[0]), data.w),
          clamp(Math.floor(box[1]), data.h),
          clamp(Math.ceil(box[2]), data.w),
          clamp(Math.ceil(box[3]), data.h)
        ]
      : [0, 0, 0, 0]
    return { box: intBox, ops: out }
  })

  // A frame equal to the previous one stores the index of the frame it repeats.
  for (let f = 1; f < frames.length; f++) {
    if (JSON.stringify(frames[f].ops) != JSON.stringify(frames[f - 1].ops)) continue
    frames[f].repeats = frames[f - 1].repeats ?? f - 1
  }

  const markers = (data.markers || []).map((m) => {
    const name = String(m.cm ?? '')
    // seek(name) compares the whole name, so a shortened one would never match.
    if (Buffer.byteLength(name, 'utf8') > MARKER_NAME_BYTES) {
      fail(`marker "${name}" is longer than ${MARKER_NAME_BYTES} bytes; rename it in the animation`)
    }
    return { name, from: Math.round(m.tm), to: Math.round(m.tm + m.dr) }
  })
  return { ...tables, frames, markers }
}

class Writer {
  bytes = []
  get offset() {
    return this.bytes.length
  }
  u8(v) {
    this.bytes.push(v & 0xff)
  }
  u16(v) {
    this.u8(v)
    this.u8(v >> 8)
  }
  i16(v) {
    this.u16(v & 0xffff)
  }
  u32(v) {
    this.u16(v & 0xffff)
    this.u16(v >>> 16)
  }
  f32(v) {
    const b = Buffer.alloc(4)
    b.writeFloatLE(v)
    this.bytes.push(...b)
  }
  align() {
    while (this.offset % 4) this.u8(0)
  }
  patchU32(at, v) {
    this.bytes[at] = v & 0xff
    this.bytes[at + 1] = (v >> 8) & 0xff
    this.bytes[at + 2] = (v >> 16) & 0xff
    this.bytes[at + 3] = (v >>> 24) & 0xff
  }
}

// Writes `count` records behind an offset table and returns where the table starts.
function writeTable(w, items, writeItem) {
  w.align()
  const start = w.offset
  for (let i = 0; i < items.length; i++) w.u32(0)
  items.forEach((item, i) => {
    w.align()
    w.patchU32(start + i * 4, w.offset)
    writeItem(item)
  })
  return start
}

function writeBinary(data, program) {
  const frameCount = program.frames.length
  if (frameCount >= SAME) fail(`${frameCount} frames is more than v1 supports`)
  if (data.w > 0xffff || data.h > 0xffff) fail(`composition ${data.w}x${data.h} is too large`)

  const w = new Writer()
  w.u32(0x544f4c47)
  w.u16(1)
  w.u16(frameCount)
  w.f32(data.fr)
  w.u16(data.w)
  w.u16(data.h)
  w.u16(program.paths.length)
  w.u16(program.paints.length)
  w.u16(program.matrices.length)
  w.u16(program.markers.length)
  const offsetsAt = w.offset
  for (let i = 0; i < 6; i++) w.u32(0)

  const pathsOffset = writeTable(w, program.paths, (path) => {
    const points = path.flatMap(([, ...p]) => p)
    w.u16(path.length)
    w.u16(points.length / 2)
    for (const [cmd] of path) w.u8(COMMANDS[cmd])
    w.align()
    for (const v of points) w.f32(v)
  })

  w.align()
  const paintsOffset = w.offset
  for (const [kind, rule, join, r, g, b, a, width, miter] of program.paints) {
    for (const v of [kind, rule, join, 0, r, g, b, a]) w.u8(v)
    w.f32(width)
    w.f32(miter)
  }

  const matricesOffset = w.offset
  for (const m of program.matrices) for (const v of m) w.f32(v)

  const framesOffset = writeTable(w, program.frames, (frame) => {
    if (frame.repeats !== undefined) {
      w.u16(SAME)
      w.u16(frame.repeats)
      return
    }
    w.u16(frame.ops.length)
    w.u16(0)
    for (const v of frame.box) w.i16(v)
    for (const [path, paint, matrix, alpha] of frame.ops) {
      w.u16(path)
      w.u16(paint)
      w.u16(matrix)
      w.u8(alpha)
      w.u8(0)
    }
  })

  w.align()
  const markersOffset = w.offset
  for (const { name, from, to } of program.markers) {
    w.u16(from)
    w.u16(to)
    const bytes = Buffer.from(name, 'utf8')
    for (let i = 0; i < 28; i++) w.u8(i < bytes.length ? bytes[i] : 0)
  }

  const offsets = [pathsOffset, paintsOffset, matricesOffset, framesOffset, markersOffset, w.offset]
  offsets.forEach((v, i) => w.patchU32(offsetsAt + i * 4, v))
  return Buffer.from(w.bytes)
}

export function compileLottie(data) {
  checkSupported(data)
  const program = encode(data, trace(loadLottieWeb(), structuredClone(data)))
  return writeBinary(data, program)
}

if (import.meta.url == pathToFileURL(process.argv[1]).href) {
  const [input, output] = process.argv.slice(2)
  if (!input || !output) {
    console.error('usage: lottie-compile.mjs <input.json> <output.bin>')
    process.exit(2)
  }
  try {
    fs.writeFileSync(output, compileLottie(JSON.parse(fs.readFileSync(input, 'utf8'))))
  } catch (error) {
    if (!(error instanceof LottieCompileError)) throw error
    console.error(`${input}: ${error.message}`)
    process.exit(1)
  }
}
