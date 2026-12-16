import assert from 'node:assert/strict'
import { touch as publicTouch } from '../runtime/host.ts'

// The facade must read the native namespace on each call, including
// after finger-up. Loading the module without a host remains supported.
assert.deepEqual(publicTouch.read(), { touching: false, x: 0, y: 0 })
let current = { touching: true, x: 330, y: 160 }
globalThis.touch = { read: () => current }
try {
  assert.deepEqual(publicTouch.read(), current)
  current = { touching: true, x: 12, y: 471 }
  assert.deepEqual(publicTouch.read(), current)
  current = { ...current, touching: false }
  assert.deepEqual(publicTouch.read(), current)
} finally {
  delete globalThis.touch
}
