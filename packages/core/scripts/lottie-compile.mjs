#!/usr/bin/env node
// SVG scene importer. Keep authored keyframes, never sample the timeline.
import fs from 'node:fs'
import { pathToFileURL } from 'node:url'

const COMMANDS = { M: 0, L: 1, C: 2, Z: 3 }
const NONE = 65535
const MARKER_NAME_BYTES = 27
class LottieCompileError extends Error {}

function fail(message) {
  throw new LottieCompileError(message)
}

// Lottie stores an expression as a string `x` on an animated property.
function hasExpression(value) {
  if (!value || typeof value != 'object') return false
  if (typeof value.x == 'string') return true
  return Object.values(value).some(hasExpression)
}

function checkLayer(layer) {
  const name = `layer "${layer.nm ?? layer.ind}"`
  if (layer.ty === 2) fail(`${name} is an image layer; images are not supported yet`)
  if (layer.ty === 5) fail(`${name} is a text layer; text is not supported yet`)
  if (layer.hasMask || layer.masksProperties?.length) fail(`${name} has a mask; masks are not supported yet`)
  if (layer.tt) fail(`${name} uses a track matte; mattes are not supported yet`)
  if (hasExpression(layer)) fail(`${name} uses an expression; expressions are not supported`)
  if (/"ty":"g[fs]"/.test(JSON.stringify(layer.shapes ?? []))) fail(`${name} uses a gradient; gradients are not supported yet`)
  if (
    ![0, 3, 4].includes(layer.ty) ||
    layer.ddd ||
    layer.bm ||
    layer.ao ||
    layer.tm ||
    (layer.sr != null && layer.sr !== 1) ||
    layer.ef?.length
  )
    fail(`${name} uses unsupported composition features`)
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
    w.patchU32(start + i * 4, w.offset + (item.literal ? 1 : 0))
    writeItem(item)
  })
  return start
}

function integer(v, name, min = 0, max = 65535) {
  if (!Number.isInteger(v) || v < min || v > max) fail(`invalid ${name}: ${v}`)
  return v
}
function finite(v) {
  if (!Number.isFinite(v) || !Number.isFinite(Math.fround(v))) fail('expected a finite number')
  return v
}
function intern(table, item) {
  const key = JSON.stringify(item)
  if (!table.has(key)) table.set(key, { id: integer(table.size, 'table index', 0, NONE - 1), item })
  return table.get(key).id
}

const component = (v, i) => (Array.isArray(v) ? (v[i] ?? v[0]) : v)
const fixed = (prop, fallback) => {
  if (prop?.a) fail('animated shape parameter is unsupported')
  return prop?.k ?? fallback
}

export function compileLottie(data) {
  if (!Array.isArray(data.layers)) fail('expected Lottie layers')
  const start = finite(data.ip ?? 0)
  const frames = integer(data.op - start, 'duration', 1)
  const paths = new Map(),
    tracks = new Map(),
    transforms = new Map(),
    draws = []
  let origin = start
  // Scalar channels share constants and identical animation curves, including
  // uniform scale and opacity across repeated shapes.
  function channel(prop, i = 0, fallback = 0, map = (x) => x) {
    const read = (v) => finite(map(component(v, i)))
    if (!prop?.a) return intern(tracks, read(prop?.k ?? fallback))
    const keys = prop.k
    if (!keys.length) fail('empty keyframes')
    const rows = keys.map((k, j) => {
      if (k.to?.some(Boolean) || k.ti?.some(Boolean)) fail('spatial tangents are unsupported')
      const t = Math.fround(finite(k.t - origin))
      if (j && t <= Math.fround(keys[j - 1].t - origin)) fail('keyframes must increase')
      const value = read(k.s ?? keys[j - 1]?.e)
      const curve =
        k.h === 1
          ? [-1, 0, 0, 0]
          : [component(k.o?.x, i) ?? 0, component(k.o?.y, i) ?? 0, component(k.i?.x, i) ?? 1, component(k.i?.y, i) ?? 1]
      return [t, value, ...curve.map(finite)]
    })
    return intern(tracks, rows.every((r) => r[1] === rows[0][1]) ? rows[0][1] : rows)
  }
  const constant = (v) => channel(null, 0, v)
  function transform(t, parent) {
    if (!t) return parent
    if (fixed(t.sk, 0)) fail('skew is unsupported')
    const p = t.p
    return intern(transforms, [
      parent,
      p?.s ? channel(p.x) : channel(p),
      p?.s ? channel(p.y) : channel(p, 1),
      channel(t.a),
      channel(t.a, 1),
      channel(t.s, 0, 100),
      channel(t.s, 1, 100),
      channel(t.r ?? t.rz),
      channel(t.o, 0, 100),
      0
    ])
  }
  function geometry(shape) {
    const path = []
    const emit = (cmd, ...xy) => path.push([cmd, ...xy])
    const direction = shape.d === 3 ? -1 : 1
    const [x, y] = shape.p?.a ? [0, 0] : fixed(shape.p, [0, 0])
    if (shape.ty === 'el') {
      const point = (a, b) => [
        channel(shape.s, 0, 0, (w) => x + (direction * a * w) / 2),
        channel(shape.s, 1, 0, (h) => y + (b * h) / 2)
      ]
      const k = 0.5519
      emit('M', ...point(0, -1))
      for (const [a, b] of [
        [0, -1],
        [1, 0],
        [0, 1],
        [-1, 0]
      ])
        emit('C', ...point(a - k * b, b + k * a), ...point(-b + k * a, a + k * b), ...point(-b, a))
      emit('Z')
    } else if (shape.ty === 'rc') {
      const [w, h] = fixed(shape.s)
      const point = (a, b, u, v) => [
        channel(shape.r, 0, 0, (r) => x + a * (w / 2 - u * Math.min(w / 2, h / 2, Math.max(0, r)))),
        channel(shape.r, 0, 0, (r) => y + b * (h / 2 - v * Math.min(w / 2, h / 2, Math.max(0, r))))
      ]
      const k = 1 - 0.5519
      emit('M', ...point(1, -1, 0, 1))
      for (const [a, b] of [
        [1, 1],
        [-1, 1],
        [-1, -1],
        [1, -1]
      ]) {
        const p = (t) => (a === b ? point(a, b, 0, t) : point(a, b, t, 0))
        const q = (t) => (a === b ? point(a, b, t, 0) : point(a, b, 0, t))
        emit('L', ...p(1))
        emit('C', ...p(k), ...q(k), ...q(1))
      }
      emit('Z')
    } else if (shape.ty === 'sr') {
      if (fixed(shape.is, 0) || fixed(shape.os, 0)) fail('rounded stars are unsupported')
      const star = shape.sy === 1,
        n = integer(fixed(shape.pt), 'star points', 2, 10000) * (star ? 2 : 1)
      for (let j = 0; j < n; j++) {
        const angle = ((fixed(shape.r, 0) - 90) * Math.PI) / 180 + (direction * j * Math.PI * 2) / n
        const radius = fixed(star && j % 2 ? shape.ir : shape.or)
        emit(j ? 'L' : 'M', constant(x + radius * Math.cos(angle)), constant(y + radius * Math.sin(angle)))
      }
      emit('Z')
    } else {
      const prop = shape.ks,
        first = prop.a ? prop.k[0].s[0] : prop.k
      const n = integer(first.v.length, 'path vertices', 1)
      const point = (j, handle) =>
        [0, 1].map((axis) =>
          channel(prop, 0, 0, (p) => {
            if (p.v.length !== n || p.c !== first.c) fail('path morph requires matching vertices and closure')
            return p.v[j][axis] + (handle ? p[handle][j][axis] : 0)
          })
        )
      emit('M', ...point(0))
      for (let j = 1; j < n + Number(Boolean(first.c)); j++) {
        const next = j % n
        if (!prop.a && !first.o[j - 1].some(Boolean) && !first.i[next].some(Boolean)) emit('L', ...point(next))
        else emit('C', ...point(j - 1, 'o'), ...point(next, 'i'), ...point(next))
      }
      if (first.c) emit('Z')
    }
    return path
  }
  function group(items, parent, from, to, depth = 0) {
    if (depth > 30) fail('shape nesting exceeds 30')
    items = items.filter((s) => !s.hd)
    const matrix = transform(
      items.find((s) => s.ty === 'tr'),
      parent
    )
    const paints = [],
      trims = []
    for (let index = items.length - 1; index >= 0; index--) {
      const s = items[index]
      if (s.ty === 'gr') group(s.it, matrix, from, to, depth + 1)
      else if (s.ty === 'tr') continue
      else if (s.ty === 'st' || s.ty === 'fl') paints.push(s)
      else if (s.ty === 'tm') trims.push(s)
      else if (['sh', 'el', 'rc', 'sr'].includes(s.ty)) {
        if (trims.length > 1 || !paints.length) fail('unsupported shape paint or trim grouping')
        const trim = trims[0]
        // A fill applies its winding rule to the entire compound path.
        // Separate paints would fill the counters of outlined glyphs.
        const commands = geometry(s)
        if (s.ty === 'sh' && !trim && paints.some((p) => p.ty === 'fl')) {
          while (index > 0 && items[index - 1].ty === 'sh') {
            for (const command of geometry(items[--index])) commands.push(command)
          }
        }
        const path = intern(paths, commands)
        if (trim?.m === 2 && items.filter((v) => ['sh', 'el', 'rc', 'sr'].includes(v.ty)).length > 1)
          fail('sequential trim across paths is unsupported')
        for (const p of paints) {
          const stroke = p.ty === 'st'
          if (p.d?.length || (!stroke && trim)) fail('unsupported dash or trimmed fill')
          draws.push([
            path,
            s.p?.a ? transform({ p: s.p }, matrix) : matrix,
            from,
            to,
            +stroke,
            stroke ? (p.lc ?? 1) - 1 : +(p.r === 2),
            (p.lj ?? 1) - 1,
            channel(null, 0, p.ml ?? 4),
            channel(p.c),
            channel(p.c, 1),
            channel(p.c, 2),
            channel(p.o, 0, 100),
            channel(p.w, 0, 1),
            channel(trim?.s),
            channel(trim?.e, 0, 100),
            channel(trim?.o)
          ])
        }
      } else fail('unsupported shape ' + s.ty)
    }
  }
  // Key times are relative to the containing composition. Layer parenting
  // inherits geometry but not parent opacity. Precomps inherit both.
  function composition(layers, parent, begin, end, localOrigin, depth) {
    if (depth > 30) fail('recursive composition or excessive nesting')
    const byId = new Map(layers.map((l) => [l.ind, l]))
    function ancestors(layer, level = 0) {
      if (layer.parent == null) return parent
      const ancestor = byId.get(layer.parent)
      if (!ancestor || level >= 30) fail('invalid or cyclic layer parent')
      checkLayer(ancestor)
      return transform({ ...ancestor.ks, o: undefined }, ancestors(ancestor, level + 1))
    }
    for (const layer of [...layers].reverse()) {
      if (layer.hd || layer.ty === 3) continue
      checkLayer(layer)
      origin = localOrigin
      const from = Math.max(begin, Math.ceil((layer.ip ?? origin) - origin))
      const to = Math.min(end, Math.ceil((layer.op ?? origin + end) - origin))
      if (to <= from) continue
      const matrix = transform(layer.ks, ancestors(layer))
      if (layer.ty === 0) {
        const asset = data.assets?.find((a) => a.id === layer.refId)
        if (!asset?.layers) fail('missing precomposition ' + layer.refId)
        composition(asset.layers, matrix, from, to, origin - (layer.st ?? 0), depth + 1)
      } else group(layer.shapes, matrix, from, to)
    }
  }
  composition(data.layers, NONE, 0, frames, start, 0)
  // Inline stationary geometry as consecutive floats. Remove constants used
  // only by these paths, retaining shared values for paint and animation.
  const source = [...tracks.values()]
  const packed = new Map()
  const keep = (id) => {
    if (!packed.has(id)) packed.set(id, packed.size)
    return packed.get(id)
  }
  for (const path of paths.values()) {
    const refs = path.item.flatMap(([, ...ids]) => ids)
    path.literal = refs.every((id) => typeof source[id].item === 'number')
    path.values = path.literal ? refs.map((id) => source[id].item) : refs.map(keep)
  }
  for (const { item } of transforms.values()) for (let i = 1; i <= 8; i++) item[i] = keep(item[i])
  for (const row of draws) for (let i = 7; i < row.length; i++) row[i] = keep(row[i])

  const w = new Writer()
  w.u32(0x544f4c47)
  w.u16(2)
  w.u16(frames)
  if (!(Math.fround(finite(data.fr)) > 0)) fail('invalid fps')
  w.f32(data.fr)
  for (const n of [data.w, data.h]) w.u16(integer(n, 'dimension', 1, 32767))
  const markers = data.markers ?? []
  for (const n of [paths.size, packed.size, draws.length, markers.length]) w.u16(integer(n, 'count'))
  for (let i = 0; i < 6; i++) w.u32(0)
  // Optional v2 visibility index. Eight consecutive draws share one time
  // envelope. Absolute offsets let older readers skip this section.
  const ranges = []
  for (let i = 0; i < draws.length; i += 8) {
    const group = draws.slice(i, i + 8)
    ranges.push([Math.min(...group.map((row) => row[2])), Math.max(...group.map((row) => row[3]))])
  }
  if (ranges.some(([from, to]) => from > 0 || to < frames)) {
    for (const [from, to] of ranges) {
      w.u16(from)
      w.u16(to)
    }
  }
  const offsets = []
  offsets.push(
    writeTable(w, [...paths.values()], ({ item, literal, values }) => {
      w.u16(integer(item.length, 'commands', 1))
      w.u16(integer(values.length / 2, 'points', 1))
      for (const [cmd] of item) w.u8(COMMANDS[cmd])
      w.align()
      for (const v of values) literal ? w.f32(v) : w.u16(v)
    })
  )
  offsets.push(
    writeTable(
      w,
      [...packed.keys()].map((id) => source[id]),
      ({ item }) => {
        const n = Array.isArray(item) ? item.length : 0
        w.u32(integer(n, 'keys'))
        if (n) for (const row of item) for (const v of row) w.f32(v)
        else w.f32(item)
      }
    )
  )
  offsets.push(w.offset)
  for (const { item } of transforms.values()) for (const v of item) w.u16(v)
  offsets.push(w.offset)
  for (const row of draws) for (const v of row) w.u16(integer(v, 'draw field'))
  offsets.push(w.offset)
  for (const m of markers) {
    const name = String(m.cm ?? '')
    if (Buffer.byteLength(name) > MARKER_NAME_BYTES) fail(`marker "${name}" is longer than 27 bytes; rename it in the animation`)
    w.u16(integer(Math.round(m.tm - start), 'marker start', 0, frames))
    w.u16(integer(Math.round(m.tm + m.dr - start), 'marker end', 0, frames))
    const bytes = Buffer.from(name)
    for (let i = 0; i < 28; i++) w.u8(bytes[i] ?? 0)
  }
  offsets.push(w.offset)
  offsets.forEach((v, i) => w.patchU32(24 + i * 4, v))
  return Buffer.from(w.bytes)
}
if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  try {
    fs.writeFileSync(process.argv[3], compileLottie(JSON.parse(fs.readFileSync(process.argv[2]))))
  } catch (e) {
    console.error(e.message)
    process.exitCode = 1
  }
}
