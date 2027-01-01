import assert from 'node:assert/strict'
import { test } from 'node:test'
import { lowerNavigatorGPU } from '../scripts/webgpu.mts'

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
