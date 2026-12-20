import { Component, mount } from '@geastack/core'

class App extends Component {
  template() {
    return <canvas id="canvas-basic" class="canvas-basic" width="64" height="32" />
  }

  onAfterRender() {
    const canvas = document.getElementById('canvas-basic') as import('@geastack/core').GeaCanvasElement
    const ctx = canvas.getContext('2d')
    ctx.save()
    ctx.setTransform(1, 0, 0, 1, 0, 0)
    const ramp = ctx.createLinearGradient(0, 0, 32, 0)
    ramp.addColorStop(0, '#ff0000')
    ramp.addColorStop(1, '#00ff00')
    ctx.fillStyle = ramp
    ctx.fillRect(0, 0, 32, 12)
    ctx.shadowColor = '#ff0000'
    ctx.shadowBlur = 0
    ctx.shadowOffsetX = 12
    ctx.shadowOffsetY = 0
    ctx.globalCompositeOperation = 'source-over'
    const p = new Path2D()
    p.roundRect(34, 2, 10, 10, { x: 4, y: 2 })
    ctx.fillStyle = '#00ff00'
    ctx.fill(p)
    ctx.restore()
    ctx.save()
    ctx.setTransform({ e: 50, f: 16 })
    const fromSvg = new Path2D('M0 0h6v6h-6Z')
    const copied = new Path2D(fromSvg)
    const combined = new Path2D()
    combined.addPath(copied, { a: 1, d: 1 })
    ctx.fillStyle = '#ff0000'
    const alias = combined
    alias.rect(7, 0, 3, 5)
    ctx.fill(combined, 'evenodd')
    ctx.setTransform()
    ctx.beginPath()
    ctx.roundRect(34, 24, 8, 8, [{ x: 4, y: 4 }, 1, 0, 3])
    ctx.fill()
    ctx.restore()
    ctx.beginPath()
    ctx.moveTo(2, 20)
    ctx.quadraticCurveTo(6, 12, 10, 20)
    ctx.bezierCurveTo(12, 24, 16, 24, 18, 20)
    ctx.ellipse(26, 20, 6, 4, 0, 0, Math.PI * 2)
    ctx.arc(40, 20, 4, 0, Math.PI, true)
    ctx.closePath()
    ctx.strokeStyle = ctx.createRadialGradient(8, 8, 0, 8, 8, 24)
    ctx.stroke()
    const sample = ctx.getImageData(1, 2, 1, 1)
    if (
      sample.data[0] > 200 &&
      sample.data[3] === 255 &&
      ctx.shadowOffsetX === 0 &&
      ctx.globalCompositeOperation === 'source-over'
    ) {
      ctx.fillStyle = '#ffffff'
      ctx.fillRect(58, 24, 4, 4)
    }
  }
}

mount(App)
