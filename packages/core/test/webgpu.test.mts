import assert from 'node:assert/strict'
import { test } from 'node:test'
import { compile } from '@geastack/compiler'
import { fileURLToPath } from 'node:url'
import { lowerNavigatorGPU, webgpuPlugin } from '../scripts/webgpu.mts'

test('only global navigator.gpu resolves to the native host', () => {
  for (const text of [
    'const note = "navigator.gpu" // navigator.gpu',
    'function f(navigator: Device) { return navigator.gpu }',
    'import navigator from "./mock"; navigator.gpu',
    'const navigator = { gpu: 1 }; navigator.gpu',
    'window.navigator.gpu',
    'navigator.userAgent',
  ]) assert.equal(lowerNavigatorGPU('app.ts', text), null, text)
  const output = lowerNavigatorGPU('app.ts', `
    declare const navigator: { gpu: GPU }
    const __geaNavigatorGPU = 1
    function f(navigator: Device) { return navigator.gpu }
    navigator.gpu.requestAdapter()
    navigator?.['gpu'].getPreferredCanvasFormat()
  `)
  assert.ok(output)
  assert.match(output, /return navigator\.gpu/)
  assert.match(output, /__geaNavigatorGPU_\.requestAdapter/)
  assert.match(output, /__geaNavigatorGPU_\.getPreferredCanvasFormat/)
  assert.equal(output.match(/import \{ gpu as /g)?.length, 1)
})

test('native queue array reads preserve Object.assign on callable shader handles', () => {
  const entry = fileURLToPath(new URL('./webgpu-upload.ts', import.meta.url))
  const declarations = fileURLToPath(new URL('../runtime/webgpu/gea-native-types.d.ts', import.meta.url))
  const source = `
    function shader() {
      const invoke = (value: number) => value * 2
      const members = { isFn: true, once() { return fn } }
      const fn = Object.assign(invoke, members)
      return fn
    }
    const data = new Float32Array(4)
    webgpuQueueWriteBuffer(1, 2, 0, 1, data)
    webgpuQueueWriteTexture(1, 2, 0, 0, 0, 0, 0, 16, 1, 4, 1, 1, 1, data)
    webgpuQueueSubmitBatch(1, new Float64Array(1))
    console.log(shader()(4))
  `
  const result = compile({
    rootFileNames: [entry, declarations],
    sourceOverlay: new Map([[entry, source]]),
    plugins: [webgpuPlugin],
  })
  assert.ok(result.certificate, JSON.stringify(result.refusals.filter(row => row.stage === 'certify')))
  assert.ok(result.source)
  for (const carrier of result.representations.plan.selected.values()) assert.notEqual(carrier.kind, 'dynamic')
})
