// SPDX-License-Identifier: Apache-2.0
import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { test } from 'node:test'
import { DomCanvas, DomPath2D, domCanvasById } from '../../core/runtime/dom-canvas.ts'
import plugin, { transformSource } from '../src/dom-canvas.mts'

const transform = (text: string): string | null => transformSource({ fileName: 'game.ts', text })

test('all host declarations have typed bindings, including the native typed-array ABI', () => {
  const { hostFunctions, hostPreambles, hostNativeArrayFunctions } = plugin.instantiate().capabilities
  const source = readFileSync(new URL('../../core/runtime/dom-canvas.ts', import.meta.url), 'utf8')
  const names = [...source.matchAll(/^declare function (\w+)\((.*)\)/gm)]
  assert.deepEqual([...hostFunctions.keys()], names.map(match => match[1]))
  for (const [, name, params] of names) {
    const native = hostFunctions.get(name)
    assert.ok(native)
    const preamble = hostPreambles.get(native)
    assert.ok(preamble)
    assert.ok(preamble.includes('#include "ui/canvas_element.h"'))
    assert.ok(preamble.every(line => !line.includes('dom_extras') && !line.includes('dom::Canvas2D')))
    assert.ok(preamble.some(line => line.includes(native + '(')))
    assert.equal(hostNativeArrayFunctions.has(native), params.includes('Array') || params.includes('[]'))
  }
  assert.equal(plugin.instantiate().capabilities.ambientTypeRealizations.get('HTMLCanvasElement')?.type, 'DomCanvas')
})

test('native 2D factories and lookups bind to the right handles across source substitutions', () => {
  const game = transform("const canvas=document.createElement('canvas');const c=canvas.getContext('2d')!")
  assert.match(game ?? '', /const canvas=new __gea_DomCanvas\(\)/)
  const hud = transform("const canvas=document.getElementById('hud') as DomCanvas | null")
  assert.match(hud ?? '', /const canvas=__gea_domCanvasById\('hud'\) as DomCanvas \| null/)
  const native = transform("function paint(doc:typeof document):HTMLCanvasElement{return doc.createElement('canvas')}")
  assert.match(native ?? '', /:__gea_DomCanvas\{return new __gea_DomCanvas\(\)\}/)
  const offscreen = transform("const c=new OffscreenCanvas(3,4);c.getContext('2d')!.fill(new Path2D('M0 1L2 3'))")
  assert.match(offscreen ?? '', /new __gea_DomCanvas\(3,4\)/)
  assert.match(offscreen ?? '', /new __gea_DomPath2D\('M0 1L2 3'\)/)
  assert.equal(transform("const e=document.createElement('canvas');e.setAttribute('id','hud')"), null)
  assert.equal(transform("const e=document.createElement('canvas');e.getContext('webgl2')"), null)
  assert.equal(transform("function f(document:Local){return document.createElement('canvas').getContext('2d')}"), null)
  assert.equal(transform("class Path2D{};new Path2D()"), null)
  assert.equal(transform("// document.createElement('canvas').getContext('2d')"), null)
})

function withHost(bindings: Record<string, (...args: never[]) => unknown>, run: () => void): void {
  for (const name of Object.keys(bindings)) {
    assert.equal(Object.hasOwn(globalThis, name), false)
    Object.defineProperty(globalThis, name, { value: bindings[name], configurable: true })
  }
  try {
    run()
  } finally {
    for (const name of Object.keys(bindings)) Reflect.deleteProperty(globalThis, name)
  }
}

test('repeated HUD lookup keeps the same context and resize clears its state', () => {
  const dimensions = [20, 10]
  const gradients: string[][] = []
  const saved: string[][] = []
  let active: string[] = []
  const draws: number[] = []
  withHost({
    geaDomCanvasFind: (name: string) => name === 'hud' ? 77 : -1,
    geaDomCanvasDimension: (id: number, width: boolean) => { assert.equal(id, 77); return dimensions[width ? 0 : 1] },
    geaDomCanvasResize: (id: number, w: number, h: number) => { assert.equal(id, 77); dimensions[0] = w; dimensions[1] = h; active = [] },
    geaDomCanvasGradient: (kind: number, params: Float64Array) => {
      if (kind === 1) assert.deepEqual([...params], [0, 0, 20, 10, 0, 0])
      else {
        assert.equal(kind, 2)
        assert.deepEqual([...params], [0, 0, 0, 0, 0, 10])
      }
      return []
    },
    geaDomCanvasColorStop: (colors: string[], offset: number, color: string) => {
      assert.equal(offset, colors.length)
      colors.push(color)
    },
    geaDomCanvasSetGradient: (id: number, stroke: boolean, colors: string[]) => {
      assert.equal(id, 77)
      assert.equal(stroke, false)
      active = colors
    },
    geaDomCanvasFillRect: (id: number) => {
      draws.push(id)
      if (active.length > 0) gradients.push([...active])
    },
    geaDomCanvasSave: (id: number) => { assert.equal(id, 77); saved.push(active) },
    geaDomCanvasRestore: (id: number) => { assert.equal(id, 77); active = saved.pop() ?? [] }
  }, () => {
    assert.equal(domCanvasById('missing'), null)
    const hud = domCanvasById('hud')
    assert.ok(hud)
    const ctx = hud.getContext('2d')
    assert.equal(domCanvasById('hud')?.getContext('2d'), ctx)
    const g = ctx.createLinearGradient(0, 0, 20, 10)
    g.addColorStop(0, 'black')
    ctx.fillStyle = g
    ctx.fillRect(0, 0, 20, 10)
    ctx.save()
    ctx.fillStyle = ctx.createRadialGradient(0, 0, 0, 0, 0, 10)
    g.addColorStop(1, 'white')
    ctx.restore()
    assert.equal(ctx.fillStyle, g)
    ctx.fillRect(0, 0, 20, 10)
    hud.width = 25
    assert.deepEqual(dimensions, [25, 10])
    ctx.fillRect(0, 0, 25, 10)
    assert.deepEqual(draws, [77, 77, 77])
    assert.deepEqual(gradients, [['black'], ['black', 'white']])
    assert.throws(() => g.addColorStop(2, 'blue'), RangeError)
  })
})

test('straight RGBA read/write shares the clamped byte view and source crops preserve row offsets', () => {
  const rows = new Uint8Array(24)
  for (let i = 0; i < rows.length; i++) rows[i] = i
  withHost({
    geaDomCanvasRead: (id: number, x: number, y: number, w: number, h: number, bytes: Uint8Array) => {
      assert.deepEqual([id, x, y, w, h], [4, 2, 1, 3, 2])
      bytes.set(rows)
      return true
    },
    geaDomCanvasWrite: (id: number, bytes: Uint8Array, w: number, h: number, x: number, y: number) => {
      assert.deepEqual([id, w, h, x, y], [4, 3, 2, 1, 2])
      assert.equal(bytes[0], 255)
      assert.equal(bytes[1], 0)
      return true
    },
    geaDomCanvasDraw: (id: number, bytes: Uint8Array, w: number, h: number, x: number, y: number, dw: number, dh: number) => {
      assert.deepEqual([id, w, h, x, y, dw, dh], [4, 1, 2, 4, 8, 2, 5])
      assert.deepEqual([...bytes], [4, 5, 6, 7, 16, 17, 18, 19])
      return true
    }
  }, () => {
    const ctx = new DomCanvas(3, 2, 4).getContext('2d', { willReadFrequently: true })
    const image = ctx.getImageData(5, 3, -3, -2)
    assert.deepEqual([...image.data], [...rows])
    image.data[0] = 1000
    image.data[1] = -1
    ctx.putImageData(image, 1, 2)
    ctx.drawImage(image, 1, 0, 1, 2, 4, 8, 2, 5)
    assert.throws(() => ctx.drawImage({ width: 2, height: 2, data: rows }, 0, 0), RangeError)
  })
})

test('drawing selects the saved sampling mode and resize restores smoothing', () => {
  const draws: boolean[] = []
  withHost({
    geaDomCanvasCompositeOperation: () => 'multiply',
    geaDomCanvasDraw: (id: number, _bytes: Uint8Array, _w: number, _h: number, _x: number, _y: number,
      _dw: number, _dh: number, smooth: boolean) => {
      assert.equal(id, 17)
      draws.push(smooth)
      return true
    },
    geaDomCanvasResize: (id: number) => assert.equal(id, 17),
    geaDomCanvasSave: (id: number) => assert.equal(id, 17),
    geaDomCanvasRestore: (id: number) => assert.equal(id, 17)
  }, () => {
    const canvas = new DomCanvas(4, 4, 17)
    const ctx = canvas.getContext('2d')
    const image = ctx.createImageData(1, 1)
    ctx.imageSmoothingEnabled = false
    ctx.save()
    ctx.imageSmoothingEnabled = true
    ctx.drawImage(image, 0, 0, 2, 2)
    ctx.restore()
    ctx.drawImage(image, 0, 0, 2, 2)
    canvas.resize(4, 4)
    ctx.drawImage(image, 0, 0, 2, 2)
    assert.deepEqual(draws, [true, false, true])
  })
})

test('standalone SVG paths pass native handles without replaying or discarding the current path', () => {
  const calls: string[] = []
  const svg = 'M0 13H57Q76 24 57 36L0 36Z m4 -2c1 2 3 4 5 6v.5Z'
  const nativePath = { svg }
  const trace = (op: string) => (id: number, ...args: number[]) => {
    assert.equal(id, 4)
    calls.push(op + args.join(','))
  }
  withHost({
    geaDomCanvasPath: (data: string) => { assert.equal(data, svg); calls.push('parse'); return nativePath },
    geaDomCanvasBeginPath: trace('begin'),
    geaDomCanvasMoveTo: trace('M'),
    geaDomCanvasLineTo: trace('L'),
    geaDomCanvasArcTo: trace('arcTo'),
    geaDomCanvasRoundRect: trace('roundRect'),
    geaDomCanvasStroke: trace('stroke'),
    geaDomCanvasFillPath: (id: number, path: object, evenOdd: boolean) => {
      assert.equal(id, 4)
      assert.equal(path, nativePath)
      calls.push(evenOdd ? 'even' : 'nonzero')
    },
    geaDomCanvasClipPath: (id: number, path: object, evenOdd: boolean) => {
      assert.equal(id, 4)
      assert.equal(path, nativePath)
      assert.equal(evenOdd, false)
      calls.push('clip')
    },
    geaDomCanvasStrokePath: (id: number, path: object) => {
      assert.equal(id, 4)
      assert.equal(path, nativePath)
      calls.push('standalone stroke')
    }
  }, () => {
    const ctx = new DomCanvas(3, 2, 4).getContext('2d')
    ctx.beginPath()
    ctx.moveTo(6, 8)
    ctx.lineTo(7, 9)
    const path = new DomPath2D(svg)
    ctx.fill(path, 'evenodd')
    ctx.stroke(path)
    ctx.clip(path)
    ctx.stroke()
    assert.deepEqual(calls, ['begin', 'M6,8', 'L7,9', 'parse', 'even', 'standalone stroke', 'clip', 'stroke'])
    calls.length = 0
    ctx.beginPath()
    ctx.moveTo(2, 1)
    ctx.arcTo(6, 1, 6, 9, 2)
    ctx.roundRect(2, 3, -8, 6, 10)
    assert.throws(() => ctx.arcTo(1, 1, 2, 2, -1), RangeError)
    assert.throws(() => ctx.roundRect(1, 1, 2, 2, -1), RangeError)
    ctx.stroke()
    assert.deepEqual(calls, ['begin', 'M2,1', 'arcTo6,1,6,9,2', 'roundRect2,3,-8,6,10', 'stroke'])
  })
})

test('text spacing preserves native shadows and maxWidth fits the measured glyphs', () => {
  const painted: string[] = []
  let w = 0, h = 0
  const shadows: number[] = []
  let compressed = false
  withHost({
    geaDomCanvasSetShadowColor: (id: number, value: string) => assert.deepEqual([id, value], [4, '#101010']),
    geaDomCanvasSetShadowBlur: (id: number, value: number) => { assert.equal(id, 4); shadows.push(value) },
    geaDomCanvasNew: () => 11,
    geaDomCanvasResize: (_id: number, width: number, height: number) => { w = width; h = height },
    geaDomCanvasDimension: (_id: number, width: boolean) => width ? w : h,
    geaDomCanvasGetTransform: (_id: number, m: Float64Array) => m.set([1, 0, 0, 1, 0, 0]),
    geaDomCanvasMeasure: (_id: number, s: string, m: Float64Array) => m.set([s.length * 5, 0, s.length * 5, 4, 1, 4, 1]),
    geaDomCanvasTextAlign: () => 'left',
    geaDomCanvasTextBaseline: () => 'top',
    geaDomCanvasFont: () => '5px serif',
    geaDomCanvasSetFont: (_id: number, font: string) => assert.equal(font, '5px serif'),
    geaDomCanvasSetTextBaseline: (_id: number, baseline: string) => assert.equal(baseline, 'top'),
    geaDomCanvasSetTextAlign: (_id: number, align: string) => assert.equal(align, 'left'),
    geaDomCanvasFillStyle: (id: number) => { assert.equal(id, 4); return '#101010' },
    geaDomCanvasSetFillStyle: (_id: number, color: string) => assert.equal(color, '#101010'),
    geaDomCanvasSetStrokeStyle: (_id: number, color: string) => assert.equal(color, '#101010'),
    geaDomCanvasSave: (id: number) => assert.ok(id === 4 || id === 11),
    geaDomCanvasRestore: (id: number) => assert.ok(id === 4 || id === 11),
    geaDomCanvasScale: (_id: number, sx: number, sy: number) => assert.deepEqual([sx, sy], [1, 1]),
    geaDomCanvasResetTransform: (id: number) => assert.equal(id, 4),
    geaDomCanvasClearRect: (id: number) => assert.equal(id, 11),
    geaDomCanvasTranslate: (id: number) => assert.ok(id === 4 || id === 11),
    geaDomCanvasFillText: (id: number, text: string, x: number) => painted.push([id, text, x].join(',')),
    geaDomCanvasRead: (id: number, _x: number, _y: number, width: number, height: number, bytes: Uint8Array) => {
      assert.equal(id, 11)
      assert.ok(width <= w && height <= h)
      bytes.set([16, 16, 16, 255], 4 * (width + 1))
      return true
    },
    geaDomCanvasDraw: (id: number, bytes: Uint8Array, width: number, height: number, x: number, y: number, dw: number, dh: number) => {
      const pad = height / 2
      assert.deepEqual([id, width, height], [4, w, h])
      assert.deepEqual([id, x, y, dw, dh], [4, 5 - pad / 2, 10 - pad, width / 2, height])
      assert.equal(dw - pad, 6)
      const offset = (width + 1) * 4
      assert.equal(bytes[offset], 16)
      assert.equal(bytes[offset + 3], 255)
      assert.equal(bytes[offset + 7], 0)
      compressed = true
      return true
    }
  }, () => {
    const ctx = new DomCanvas(3, 2, 4).getContext('2d')
    ctx.letterSpacing = '1px'
    ctx.shadowColor = '#101010'
    ctx.shadowBlur = 2
    assert.equal(ctx.measureText('ab').width, 12)
    ctx.fillText('ab', 5, 10)
    assert.deepEqual(shadows, [2])
    assert.deepEqual(painted, ['4,a,0', '4,b,6'])
    ctx.shadowBlur = 0
    ctx.fillText('ab', 5, 10, 6)
    assert.equal(compressed, true)
    assert.deepEqual(shadows, [2, 0])
    assert.deepEqual(painted.slice(2), ['11,a,0', '11,b,6'])
  })
})
