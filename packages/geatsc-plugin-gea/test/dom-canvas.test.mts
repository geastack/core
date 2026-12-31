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
  const header = readFileSync(new URL('../../core/include/gea/dom_canvas.h', import.meta.url), 'utf8')
  assert.ok(header.includes('#include "ui/canvas_element.h"'))
  assert.ok(!header.includes('dom_extras') && !header.includes('dom::Canvas2D'))
  const names = [...source.matchAll(/^declare function (\w+)\((.*)\)/gm)]
  assert.deepEqual([...hostFunctions.keys()], names.map(match => match[1]))
  for (const [, name, params] of names) {
    const native = hostFunctions.get(name)
    assert.ok(native)
    const preamble = hostPreambles.get(native)
    assert.ok(preamble)
    assert.deepEqual(preamble, ['#include "gea/dom_canvas.h"'])
    assert.ok(header.includes(native + '('))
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

test('canvas constructor checks and construction share the native value', () => {
  for (const [name, native] of [['OffscreenCanvas', 'DomCanvas'], ['Path2D', 'DomPath2D']]) {
    const source = (ctor: string): string => [
      `type Factory = typeof ${ctor}`,
      `if (typeof ${ctor} !== 'undefined') {`,
      `  const canvas = new ${ctor}(${name === 'OffscreenCanvas' ? '3, 4' : ''})`,
      `  console.log(canvas instanceof ${ctor})`,
      '}'
    ].join('\n')
    const output = transform(source(name))
    assert.ok(output?.endsWith('\n' + source('__gea_' + native)))
    assert.ok(transform(`typeof (${name})`)?.endsWith(`typeof (__gea_${native})`))
    assert.equal(transform(`function has(${name}: object) { return typeof ${name} }`), null)
    assert.equal(transform(`const { ${name} } = api; typeof ${name}`), null)
    assert.equal(transform(`typeof api.${name}; typeof other; new api.${name}()`), null)
  }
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
  let imageBuffer: ArrayBufferLike | undefined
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
    geaDomCanvasDraw: (id: number, bytes: Uint8Array, ...rect: number[]) => {
      assert.deepEqual([id, ...rect], [4, 3, 2, 1, 0, 1, 2, 4, 8, 2, 5])
      assert.equal(bytes.buffer, imageBuffer)
      assert.deepEqual([...bytes.slice(4, 8), ...bytes.slice(16, 20)], [4, 5, 6, 7, 16, 17, 18, 19])
      return true
    }
  }, () => {
    const ctx = new DomCanvas(3, 2, 4).getContext('2d', { willReadFrequently: true })
    const image = ctx.getImageData(5, 3, -3, -2)
    imageBuffer = image.data.buffer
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
  let smooth = true, saved = true
  withHost({
    geaDomCanvasSetImageSmoothingEnabled: (id: number, value: boolean) => { assert.equal(id, 17); smooth = value },
    geaDomCanvasImageSmoothingEnabled: (id: number) => { assert.equal(id, 17); return smooth },
    geaDomCanvasDraw: (id: number) => { assert.equal(id, 17); draws.push(smooth); return true },
    geaDomCanvasResize: (id: number) => { assert.equal(id, 17); smooth = true },
    geaDomCanvasSave: (id: number) => { assert.equal(id, 17); saved = smooth },
    geaDomCanvasRestore: (id: number) => { assert.equal(id, 17); smooth = saved }
  }, () => {
    const canvas = new DomCanvas(4, 4, 17)
    const ctx = canvas.getContext('2d')
    const image = ctx.createImageData(1, 1)
    ctx.imageSmoothingEnabled = false
    ctx.save()
    ctx.imageSmoothingEnabled = true
    ctx.drawImage(image, 0, 0, 2, 2)
    ctx.restore()
    assert.equal(ctx.imageSmoothingEnabled, false)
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

test('text spacing and maxWidth reach native drawing without changing shadow state', () => {
  const calls: number[][] = [], shadows: number[] = []
  let spacing = 0
  withHost({
    geaDomCanvasSetLetterSpacing: (id: number, value: number) => { assert.equal(id, 4); spacing = value },
    geaDomCanvasLetterSpacing: (id: number) => { assert.equal(id, 4); return spacing },
    geaDomCanvasSetShadowColor: (id: number, color: string) => assert.deepEqual([id, color], [4, '#101010']),
    geaDomCanvasSetShadowBlur: (id: number, value: number) => { assert.equal(id, 4); shadows.push(value) },
    geaDomCanvasMeasure: (id: number, s: string, m: Float64Array) => {
      assert.equal(id, 4)
      m.set([s.length * (5 + spacing), 0, 12, 4, 1, 4, 1])
    },
    geaDomCanvasFillText: (id: number, text: string, x: number, y: number, limit: number) => {
      assert.equal(text, 'ab')
      calls.push([id, x, y, limit])
    }
  }, () => {
    const ctx = new DomCanvas(3, 2, 4).getContext('2d')
    ctx.letterSpacing = '1px'
    assert.equal(ctx.letterSpacing, '1px')
    ctx.shadowColor = '#101010'
    ctx.shadowBlur = 2
    assert.equal(ctx.measureText('ab').width, 12)
    ctx.fillText('ab', 5, 10)
    assert.deepEqual(shadows, [2])
    ctx.shadowBlur = 0
    ctx.fillText('ab', 5, 10, 6)
    assert.deepEqual(calls, [[4, 5, 10, Infinity], [4, 5, 10, 6]])
    assert.deepEqual(shadows, [2, 0])
  })
})
