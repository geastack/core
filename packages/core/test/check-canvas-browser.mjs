// SPDX-License-Identifier: Apache-2.0
// Run run-canvas-transform-clip.mjs first. PLAYWRIGHT_DIR may point to a shared install.
import { createRequire } from 'node:module'
import { execFileSync } from 'node:child_process'
import { fileURLToPath } from 'node:url'
import assert from 'node:assert/strict'
const { chromium } = createRequire(import.meta.url)(process.env.PLAYWRIGHT_DIR || 'playwright')
const browser = await chromium.launch({ executablePath: process.env.CHROME_BIN })
try {
  const page = await browser.newPage()
  const reference = await page.evaluate(() => {
    const canvas = document.createElement('canvas')
    canvas.width = canvas.height = 96
    const c = canvas.getContext('2d', { willReadFrequently: true })
    const pi = Math.PI
    c.fillStyle = '#000'
    c.fillRect(0, 0, 96, 96)
    c.fillStyle = '#fff'
    c.beginPath()
    c.arc(12, 12, 10, 0, pi)
    c.fill()
    c.beginPath()
    c.ellipse(36, 12, 10, 4, pi / 2, 0, 2 * pi)
    c.fill()
    c.beginPath()
    c.roundRect(50, 2, 20, 20, [8, 2, 4, 0])
    c.fill()
    c.beginPath()
    c.rect(74, 2, 20, 20)
    c.rect(79, 7, 10, 10)
    c.fill()
    c.fillStyle = '#f00'
    c.fill('evenodd')
    c.strokeStyle = '#fff'
    c.lineWidth = 2
    c.beginPath()
    c.moveTo(2, 42)
    c.quadraticCurveTo(12, 14, 22, 42)
    c.bezierCurveTo(22, 22, 46, 22, 46, 42)
    c.stroke()
    c.beginPath()
    c.moveTo(51, 26)
    c.lineTo(68, 26)
    c.lineTo(68, 43)
    c.closePath()
    c.moveTo(75, 26)
    c.lineTo(92, 26)
    c.lineTo(92, 43)
    c.stroke()
    c.save()
    c.translate(12, 60)
    c.rotate(pi / 2)
    c.scale(1.5, 1)
    const p = new Path2D()
    p.addPath(new Path2D('M-6 -4 L6 -4 L6 4 L-6 4Z'))
    c.fill(p)
    c.restore()
    c.save()
    c.setTransform(1, 0, 0, 1, 24, 48)
    const clip = new Path2D()
    clip.roundRect(2, 2, 20, 20, 6)
    c.clip(clip)
    const g = c.createLinearGradient(0, 0, 24, 0)
    g.addColorStop(1, '#0f0')
    c.fillStyle = g
    g.addColorStop(0, '#f00')
    c.fillRect(0, 0, 24, 24)
    c.restore()
    const radial = c.createRadialGradient(60, 60, 0, 60, 60, 12)
    radial.addColorStop(0, 'white')
    radial.addColorStop(1, 'black')
    c.fillStyle = radial
    c.fillRect(48, 48, 24, 24)
    const conic = c.createConicGradient(0, 84, 60)
    conic.addColorStop(0, 'red')
    conic.addColorStop(1, '#0f0')
    c.fillStyle = conic
    c.fillRect(72, 48, 24, 24)
    c.save()
    c.shadowColor = '#f00'
    c.shadowOffsetX = 12
    c.shadowOffsetY = 2
    c.shadowBlur = 2
    c.fillStyle = '#0f0'
    c.fillRect(2, 77, 9, 10)
    c.restore()
    c.strokeStyle = g
    c.beginPath()
    c.moveTo(28, 85)
    c.arcTo(28, 75, 43, 75, 5)
    c.lineTo(45, 75)
    c.stroke()
    c.fillStyle = '#fff'
    c.beginPath()
    c.arc(60, 84, 9, 0, pi, true)
    c.fill()
    const original = new Path2D('M0 0h8v8h-8Z')
    const copy = new Path2D(original)
    original.rect(0, 0, 20, 20)
    c.save()
    c.translate(74, 76)
    c.fill(copy)
    c.restore()
    const frame = Array.from(c.getImageData(0, 0, 96, 96).data)
    const blends = {}
    for (const mode of 'source-over source-in source-out source-atop destination-over destination-in destination-out destination-atop lighter copy xor multiply screen overlay darken lighten color-dodge color-burn hard-light soft-light difference exclusion hue saturation color luminosity'.split(
      ' ',
    )) {
      c.save()
      c.beginPath()
      c.rect(0, 0, 4, 4)
      c.clip()
      c.fillStyle = '#804020'
      c.fillRect(0, 0, 4, 4)
      c.globalCompositeOperation = mode
      c.globalAlpha = 0.6
      c.fillStyle = '#20c080'
      c.fillRect(0, 0, 4, 4)
      blends[mode] = Array.from(c.getImageData(1, 1, 1, 1).data)
      c.restore()
    }
    return { frame, blends }
  })
  for (const name of ['canvas-transform-clip', 'canvas-transform-clip-direct', 'canvas-transform-clip-rgba']) {
    const binary = fileURLToPath(new URL('./.build/' + name + '/' + name, import.meta.url))
    const result = execFileSync(binary, [], { encoding: 'utf8', env: { ...process.env, GEA_CANVAS_COMPARE: '1' } })
    const frame = Buffer.from(/^CANVAS_FRAME (.*)$/m.exec(result)[1], 'hex')
    assert.equal(frame.length, reference.frame.length)
    let sum = 0,
      different = 0,
      large = 0
    for (let i = 0; i < frame.length; i += 4) {
      let delta = 0
      for (let j = 0; j < 4; j++) {
        const d = Math.abs(frame[i + j] - reference.frame[i + j])
        sum += d
        delta = Math.max(delta, d)
      }
      if (delta) different++
      if (delta > 32) large++
    }
    console.log(name, { different, large, mean: sum / frame.length })
    const results = [...result.matchAll(/^CANVAS_BLEND (\S+) (.*)$/gm)]
    assert.equal(results.length, Object.keys(reference.blends).length)
    for (const [, mode, bytes] of results) {
      const actual = bytes.split(' ').map(Number)
      const expected = reference.blends[mode]
      // RGB565 is opaque and quantizes each channel. Compare straight RGB.
      const error = Math.max(...expected.slice(0, name.endsWith('rgba') ? 4 : 3).map((v, i) => Math.abs(v - actual[i])))
      if (error > 12) console.error(mode, expected, actual)
      assert.ok(error <= 12, mode)
    }
    // Chromium and the engine use different antialiasers.
    assert.ok(sum / frame.length < 3 && large < 120)
  }
} finally {
  await browser.close()
}
