#!/usr/bin/env node
// Renders every frame of the Lottie test fixtures with lottie-web, as the
// reference run-lottie-raster.sh compares lottie_player.cpp against.
//
//   node lottie-reference-frames.mjs <fixtures dir> <out dir> <name>...
//
// Writes <out dir>/<name>/NNN.png at the composition size. The frames come from
// lottie-web's SVG renderer, rasterized by sharp: a different path from the
// vector importer in lottie-compile.mjs, so the comparison checks the whole
// pipeline (keyframe sampling, encoding, flattening, rasterization) against lottie-web.
// The out dir is build output (test/.build, git-ignored); a fixture whose JSON
// and lottie-web version are unchanged since the last run is not rendered again.
import fs from 'node:fs'
import path from 'node:path'
import { createHash } from 'node:crypto'
import { createRequire } from 'node:module'

const require = createRequire(import.meta.url)

const [fixtures, outDir, ...names] = process.argv.slice(2)
if (!fixtures || !outDir || names.length === 0) {
  console.error('usage: lottie-reference-frames.mjs <fixtures dir> <out dir> <name>...')
  process.exit(2)
}

let sharp
let lottie
try {
  sharp = require('sharp')
  const { JSDOM } = require('jsdom')
  const dom = new JSDOM('<!doctype html><body></body>', { pretendToBeVisual: true })
  globalThis.window = dom.window
  globalThis.document = dom.window.document
  Object.defineProperty(globalThis, 'navigator', { value: dom.window.navigator, configurable: true })
  // lottie-web probes a 2D canvas at startup for its image placeholder; jsdom has none.
  dom.window.HTMLCanvasElement.prototype.getContext = () => new Proxy({}, { get: () => () => {}, set: () => true })
  lottie = require('lottie-web/build/player/lottie_light.js')
} catch (error) {
  console.error(`lottie-reference-frames: needs sharp and the test dependencies jsdom and lottie-web (${error.message})`)
  process.exit(1)
}

const lottieVersion = require('lottie-web/package.json').version

for (const name of names) {
  const json = fs.readFileSync(path.join(fixtures, `${name}.json`))
  const key = createHash('sha256').update(json).update(lottieVersion).digest('hex')
  const dir = path.join(outDir, name)
  const stamp = path.join(dir, '.key')
  if (fs.existsSync(stamp) && fs.readFileSync(stamp, 'utf8') === key) continue

  fs.rmSync(dir, { recursive: true, force: true })
  fs.mkdirSync(dir, { recursive: true })
  const data = JSON.parse(json)
  const container = document.createElement('div')
  document.body.appendChild(container)
  const anim = lottie.loadAnimation({
    container,
    renderer: 'svg',
    loop: false,
    autoplay: false,
    animationData: data,
    rendererSettings: { preserveAspectRatio: 'xMidYMid meet' }
  })
  const frames = Math.round(data.op - data.ip)
  for (let f = 0; f < frames; f++) {
    anim.goToAndStop(f, true)
    const svg = container.querySelector('svg')
    svg.setAttribute('xmlns', 'http://www.w3.org/2000/svg')
    svg.setAttribute('width', String(data.w))
    svg.setAttribute('height', String(data.h))
    const png = await sharp(Buffer.from(svg.outerHTML)).resize(data.w, data.h).png().toBuffer()
    fs.writeFileSync(path.join(dir, `${String(f).padStart(3, '0')}.png`), png)
  }
  anim.destroy()
  container.remove()
  fs.writeFileSync(stamp, key)
}
