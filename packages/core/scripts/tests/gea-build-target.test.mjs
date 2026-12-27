import assert from 'node:assert/strict'
import test from 'node:test'
import { resolveGeaBuildTarget } from '../gea-build-target.mjs'

test('uses the configured target instead of the build host', () => {
  assert.equal(resolveGeaBuildTarget({ configuredPlatform: 'windows' }), 'windows')
  assert.equal(resolveGeaBuildTarget({ configuredPlatform: 'linux' }), 'linux')
  assert.equal(resolveGeaBuildTarget({ configuredPlatform: 'ios' }), 'ios')
})

test('uses the explicit Apple platform when the build config is absent', () => {
  assert.equal(resolveGeaBuildTarget({ applePlatform: 'macos' }), 'macos')
  assert.equal(resolveGeaBuildTarget({ applePlatform: 'ios' }), 'ios')
})

test('requires an explicit target rather than guessing from the host', () => {
  assert.equal(resolveGeaBuildTarget({}), '')
})

test('rejects conflicting Apple and configured targets', () => {
  assert.throws(
    () => resolveGeaBuildTarget({ configuredPlatform: 'macos', applePlatform: 'ios' }),
    /does not match configured target/,
  )
})
