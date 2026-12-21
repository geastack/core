// SPDX-License-Identifier: Apache-2.0
// Compile with src/dom-canvas.mts and --stated-module-set. Use Core's
// test_gea_app_smoke_main with an RGBA8888 display and GEA_SMOKE_MIN_NODES=1.
import { DomCanvas, DomPath2D, domCanvasById } from '../../core/runtime/dom-canvas.ts'

let failed = 0

function check(ok: boolean, label: string): void {
  if (!ok) {
    console.error('Canvas check failed', label)
    failed++
  }
}

const canvas = new DomCanvas(64, 32)
const ctx = canvas.getContext('2d')
check(canvas.width === 64 && canvas.height === 32, 'dimensions')
check(domCanvasById('undefined-canvas-id') === null, 'lookup')
ctx.fillStyle = '#010203'
ctx.fillRect(0, 0, canvas.width, canvas.height)
ctx.save()
ctx.translate(8, 2)
ctx.beginPath()
ctx.rect(0, 0, 32, 24)
ctx.clip()
const grad = ctx.createLinearGradient(0, 0, 0, 24)
grad.addColorStop(0, '#ff0000')
ctx.fillStyle = grad
grad.addColorStop(1, '#0000ff')
ctx.fillRect(-8, -8, 64, 32)
ctx.imageSmoothingEnabled = false
ctx.restore()
check(ctx.imageSmoothingEnabled, 'smoothing')
const p = ctx.getImageData(0, 0, 64, 32)
check(p.data[0] === 1 && p.data[1] === 2 && p.data[2] === 3 && p.data[3] === 255, 'clip')
check(p.data[4 * (3 * 64 + 9)] > 220 && p.data[4 * (24 * 64 + 9) + 2] > 220, 'gradient')

ctx.clearRect(0, 0, 64, 32)
ctx.save()
ctx.scale(2, 2)
ctx.globalAlpha = 0.25
ctx.putImageData(p, 0, 0)
ctx.restore()
check(ctx.getImageData(9, 3, 1, 1).data[0] > 220, 'putImageData ignores transform and alpha')
ctx.drawImage(canvas, 9, 3, 1, 1, 48, 16, 8, 8)
check(ctx.getImageData(49, 17, 1, 1).data[0] > 220, 'self-crop')

ctx.clearRect(0, 0, 64, 32)
ctx.font = '12px serif'
ctx.fillStyle = '#00ff00'
ctx.strokeStyle = '#ff0000'
ctx.textBaseline = 'alphabetic'
ctx.textAlign = 'left'
const metrics = ctx.measureText('Test')
check(metrics.width > 0 && metrics.fontBoundingBoxAscent > 0, 'measure')
ctx.strokeText('Test', 1, 14)
ctx.fillText('Test', 1, 30)
const textPixels = ctx.getImageData(0, 0, 64, 32).data
let red = 0
let green = 0
for (let i = 0; i < textPixels.length; i += 4) {
  if (textPixels[i] > 80) red++
  if (textPixels[i + 1] > 80) green++
}
check(red > 0 && green > 0, 'text')
canvas.width = canvas.width
check(ctx.getImageData(0, 0, 1, 1).data[3] === 0 && ctx.fillStyle === '#000000', 'resize')

const source = ctx.createImageData(2, 1)
source.data[0] = 255
source.data[3] = 255
source.data[6] = 255
source.data[7] = 255
ctx.putImageData(source, 0, 0)
ctx.imageSmoothingEnabled = false
ctx.drawImage(canvas, 0, 0, 2, 1, 0, 1, 8, 1)
const nearest = ctx.getImageData(0, 1, 8, 1).data
check(nearest[12] === 255 && nearest[14] === 0 && nearest[16] === 0 && nearest[18] === 255, 'nearest')
ctx.imageSmoothingEnabled = true
ctx.drawImage(canvas, 0, 0, 2, 1, 0, 2, 8, 1)
const smooth = ctx.getImageData(0, 2, 8, 1).data
check(smooth[12] > 128 && smooth[12] < 255 && smooth[14] > 0 && smooth[16] > 0 && smooth[18] > 128, 'smooth')
const ink = ctx.createImageData(1, 1)
ink.data[2] = 255
ink.data[3] = 87
ctx.putImageData(ink, 15, 0)
const translucent = ctx.getImageData(15, 0, 1, 1)
check(translucent.data[2] === 255 && translucent.data[3] === 87, 'translucent')

ctx.globalCompositeOperation = 'source-over'
ctx.lineCap = 'round'
ctx.lineJoin = 'bevel'
ctx.lineWidth = 3
check(ctx.lineCap === 'round' && ctx.lineJoin === 'bevel' && ctx.lineWidth === 3 &&
  ctx.globalCompositeOperation === 'source-over', 'state')
ctx.beginPath()
ctx.moveTo(20, 10)
ctx.arcTo(30, 10, 30, 20, 4)
ctx.strokeStyle = '#00ff00'
ctx.stroke()
check(ctx.getImageData(23, 10, 1, 1).data[1] > 225, 'arcTo')
const peer = new DomCanvas(4, 4).getContext('2d')
peer.fillStyle = '#ddaa99'
peer.fillRect(0, 0, 4, 4)
check(peer.getImageData(0, 0, 1, 1).data[0] === 221 && ctx.getImageData(0, 0, 1, 1).data[0] === 255, 'independent contexts')
ctx.beginPath()
ctx.roundRect(32, 0, 20, 12, 4)
ctx.fillStyle = '#ffee00'
ctx.fill()
check(ctx.getImageData(39, 5, 1, 1).data[0] === 255, 'roundRect')
ctx.save()
ctx.translate(4, 18)
ctx.rotate(Math.PI / 2)
ctx.beginPath()
ctx.rect(0, 0, 6, 3)
ctx.fillStyle = '#002277'
ctx.fill()
ctx.restore()
check(ctx.getImageData(2, 20, 1, 1).data[2] === 119, 'rotate')
ctx.save()
ctx.transform(1, 0, 0, 1, 44, 21)
ctx.lineWidth = 2
ctx.strokeStyle = '#ff00ff'
ctx.strokeRect(1, 1, 6, 6)
ctx.restore()
check(ctx.getImageData(46, 22, 1, 1).data[2] === 255, 'transformed stroke')

ctx.clearRect(0, 0, 64, 32)
ctx.beginPath()
ctx.rect(1, 1, 5, 5)
const path = new DomPath2D('M0 0h18v18H0Z M4 4h10v10H4Z')
ctx.save()
ctx.translate(20, 2)
ctx.fillStyle = '#00ff00'
ctx.fill(path, 'evenodd')
ctx.stroke(path)
ctx.clip(path, 'evenodd')
ctx.fillRect(6, 6, 3, 3)
ctx.restore()
ctx.fillStyle = '#ff0000'
ctx.fill()
check(ctx.getImageData(3, 3, 1, 1).data[0] === 255, 'current path survives standalone path')
check(ctx.getImageData(22, 4, 1, 1).data[1] > 220 && ctx.getImageData(27, 9, 1, 1).data[3] === 0, 'transformed even-odd SVG path')

ctx.beginPath()
ctx.moveTo(2, 20)
ctx.lineTo(12, 20)
ctx.quadraticCurveTo(16, 20, 16, 25)
ctx.bezierCurveTo(16, 30, 8, 30, 2, 28)
ctx.closePath()
ctx.moveTo(29, 25)
ctx.arc(25, 25, 4, 0, 2 * Math.PI)
ctx.moveTo(53, 25)
ctx.ellipse(45, 25, 8, 4, 0, 0, 2 * Math.PI)
ctx.fillStyle = '#0088ff'
ctx.fill()
check(ctx.getImageData(6, 25, 1, 1).data[2] === 255 &&
  ctx.getImageData(25, 25, 1, 1).data[2] === 255 &&
  ctx.getImageData(45, 25, 1, 1).data[2] === 255, 'closed curves, arc and ellipse')

ctx.clearRect(0, 0, canvas.width, canvas.height)
ctx.resetTransform()
ctx.save()
ctx.globalAlpha = 0.75
ctx.shadowColor = '#111111'
ctx.shadowBlur = 1
ctx.shadowOffsetX = 28
ctx.shadowOffsetY = 2
check(ctx.shadowColor === '#111111' && ctx.shadowBlur === 1 && ctx.shadowOffsetX === 28 &&
  ctx.shadowOffsetY === 2, 'shadow properties')
ctx.letterSpacing = '1px'
ctx.font = '12px serif'
ctx.fillStyle = '#ffffff'
check(ctx.measureText('aa').width === 2 * ctx.measureText('a').width, 'spaced glyph advances')
ctx.fillText('Test', 1, 19, 20)
ctx.restore()
check(ctx.letterSpacing === '0px', 'restored letter spacing')
const shadowText = ctx.getImageData(0, 0, canvas.width, canvas.height).data
let coverage = 0
let shadow = 0
for (let i = 3; i < shadowText.length; i += 4) {
  if (!shadowText[i]) continue
  if (i % (64 * 4) < 24 * 4) coverage++
  if (i % (64 * 4) >= 26 * 4 && shadowText[i] < 190) shadow++
}
check(coverage > 0 && shadow > 0 && ctx.globalAlpha === 1 && ctx.shadowBlur === 0, 'shadow')

ctx.clearRect(0, 0, canvas.width, canvas.height)
ctx.font = '12px serif'
ctx.letterSpacing = '1px'
ctx.fillText('Test', 1, 19, 10)
const fitted = ctx.getImageData(0, 0, canvas.width, canvas.height).data
let right = -1
for (let i = 3; i < fitted.length; i += 4) {
  if (fitted[i]) right = Math.max(right, Math.floor(i / 4) % 64)
}
check(right >= 1 && right <= 11, 'maxWidth fits the glyphs')
if (failed > 0) throw new Error('Canvas checks failed')
console.log('PASS Canvas2D clip, gradients, transforms, RGBA, self-crop, sampling, text, resize')
