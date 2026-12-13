// The same binary feeds the native SVG rasterizer and the browser SVG DOM.
// Only the test environment needs a DOM implementation on Node.
import assert from 'node:assert/strict'
import fs from 'node:fs'
import { JSDOM } from 'jsdom'
import ts from 'typescript'
import { compileLottie } from '../scripts/lottie-compile.mjs'

const read = (name) => fs.readFileSync(new URL('./fixtures/lottie/' + name, import.meta.url))
const data = JSON.parse(read('check.json'))
const program = compileLottie(data)
assert.deepEqual(program, read('check.bin'))
assert.equal(program.readUInt16LE(4), 2)
assert.ok(program.length < read('check.json').length)
// Lengthening a hold must never add another set of drawing commands.
const long = structuredClone(data)
long.op = 60000
for (const layer of long.layers) layer.op = long.op
assert.equal(compileLottie(long).length, program.length)
assert.equal(typeof globalThis.document, 'undefined')

const { window } = new JSDOM('<body></body>', { pretendToBeVisual: true })
for (const key of [
  'window',
  'document',
  'customElements',
  'HTMLElement',
  'CustomEvent',
  'requestAnimationFrame',
  'cancelAnimationFrame'
])
  globalThis[key] = window[key]
const source = fs.readFileSync(new URL('../runtime/lottie-web.ts', import.meta.url), 'utf8')
const js = ts.transpile(source, { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.ESNext })
await import('data:text/javascript;base64,' + Buffer.from(js).toString('base64'))
const el = document.createElement('gea-lottie')
document.body.appendChild(el)
async function load(bytes) {
  await new Promise((resolve, reject) => {
    el.addEventListener('ready', resolve, { once: true })
    el.addEventListener('error', (event) => reject(Error(event.detail)), { once: true })
    el.setAttribute('src', 'data:application/octet-stream;base64,' + bytes.toString('base64'))
  })
}
await load(program)
const svg = el.querySelector('svg')
assert.equal(svg.namespaceURI, 'http://www.w3.org/2000/svg')
assert.equal(svg.getAttribute('viewBox'), '0 0 160 160')
assert.equal(el.querySelector('canvas'), null)
const tick = svg.lastElementChild
assert.equal(tick.getAttribute('display'), 'none')
el.seek(25)
assert.equal(tick.getAttribute('display'), 'inline')
assert.equal(tick.getAttribute('d'), 'M-22 2L-6 18L24 -14')
assert.match(tick.getAttribute('stroke-dasharray'), /^0\./)
el.seek(37)
assert.equal(tick, svg.lastElementChild)
assert.match(tick.getAttribute('transform'), /scale\(1\.12 1\.12\)/)
assert.equal(tick.getAttribute('stroke-dasharray'), 'none')
el.seek(0)
assert.equal(tick.getAttribute('display'), 'none')
// Outlined letters in gea-promo need both contours in a single fill.
const compound = structuredClone(data)
const square = (a, b) => {
  const zero = Array.from({ length: 4 }, () => [0, 0])
  return {
    ty: 'sh',
    ks: {
      a: 0,
      k: {
        c: true,
        v: [
          [a, a],
          [b, a],
          [b, b],
          [a, b]
        ],
        i: zero,
        o: zero
      }
    }
  }
}
compound.layers.length = 1
compound.layers[0].shapes = [square(0, 40), square(10, 30), { ty: 'fl', r: 2, c: { k: [1, 0, 0, 1] }, o: { k: 100 } }]
await load(compileLottie(compound))
const paths = el.querySelectorAll('svg path')
assert.equal(paths.length, 1)
assert.equal(paths[0].getAttribute('d').match(/M/g).length, 2)
assert.equal(paths[0].getAttribute('fill-rule'), 'evenodd')
// A morph must retain track references when surrounding paths are packed.
const morph = square(0, 40)
morph.ks = {
  a: 1,
  k: [
    { t: 0, s: [morph.ks.k], o: { x: 0, y: 0 }, i: { x: 1, y: 1 } },
    { t: 20, s: [square(10, 50).ks.k] }
  ]
}
compound.layers[0].shapes = [morph, compound.layers[0].shapes.at(-1)]
const animated = compileLottie(compound)
assert.equal(animated.readUInt32LE(animated.readUInt32LE(24)) & 1, 0)
await load(animated)
el.seek(20)
assert.match(el.querySelector('svg path').getAttribute('d'), /^M10 10/)
el.seek(0)
assert.match(el.querySelector('svg path').getAttribute('d'), /^M0 0/)
// A 30 fps morph advances halfway on a 60 Hz display, without advancing
// the authored frame counter. Reversing must preserve the fractional pose.
let raf
globalThis.requestAnimationFrame = (cb) => {
  raf = cb
  return 1
}
const x = () => Number(el.querySelector('svg path').getAttribute('d').slice(1).split(' ')[0])
el.play()
raf(0)
raf(1000 / 60)
assert.ok(Math.abs(x() - 0.25) < 0.001)
el.setDirection('reverse')
raf(1000 / 60)
assert.ok(Math.abs(x() - 0.25) < 0.001)
raf(1000 / 30)
assert.ok(Math.abs(x()) < 0.001)
el.pause()
el.setDirection('forward')
// Match effective playback speed across rates. Only authored fps selects interpolation.
for (const fr of [5, 10, 15, 24, 29.97, 30, 60]) {
  const bytes = compileLottie({ ...compound, fr })
  await load(bytes)
  el.seek(0)
  el.setSpeed(30 / bytes.readFloatLE(8))
  el.play()
  raf(0)
  raf(1000 / 60)
  assert.ok(Math.abs(x() - (fr >= 30 ? 0.25 : 0)) < 0.001, String(fr))
  raf(34)
  assert.ok(x() >= 0.49)
  el.pause()
}
await load(read('heart-v1.bin'))
el.seek('burst')
assert.ok(svg.querySelector('path[d]'))
assert.equal(el.playableFrames, 48)
window.close()
console.log('Lottie SVG: compact timeline, retained paths, trim, transforms, reverse seek and legacy playback passed')
