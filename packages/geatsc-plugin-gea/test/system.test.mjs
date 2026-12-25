import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { runInNewContext } from 'node:vm'
import test from 'node:test'
import ts from 'typescript'

function runtime(name, host = {}) {
  const source = readFileSync(new URL('../../core/runtime/' + name + '.ts', import.meta.url), 'utf8')
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.CommonJS },
  })
  const exports = {}
  runInNewContext(outputText, { exports, RangeError, Error, Uint8Array, ...host })
  return exports
}

test('System reports identity and passes factory reset options through', () => {
  const calls = []
  const host = {
    firmwareVersion: () => '0.3.7',
    deviceId: () => '0123456789ab',
    isReleaseBuild: () => true,
    restart: () => (calls.push('restart'), true),
    factoryReset: (storage) => (calls.push('reset:' + storage), true),
  }
  const { System } = runtime('system', { __gea_System: host })
  assert.equal(System.firmwareVersion(), '0.3.7')
  assert.equal(System.deviceId(), '0123456789ab')
  assert.equal(System.isReleaseBuild(), true)
  System.restart()
  System.factoryReset()
  System.factoryReset({ storage: true })
  assert.deepEqual(calls, ['restart', 'reset:false', 'reset:true'])
})

test('System without the native facade has no identity and cannot restart', () => {
  const { System } = runtime('system')
  assert.equal(System.firmwareVersion(), '')
  assert.equal(System.deviceId(), '')
  assert.equal(System.isReleaseBuild(), false)
  assert.throws(() => System.restart(), /Cannot restart/)
  assert.throws(() => System.factoryReset({ storage: true }), /Cannot reset/)
  const refusing = runtime('system', { __gea_System: { restart: () => false, factoryReset: () => false } }).System
  assert.throws(() => refusing.restart(), /Cannot restart/)
})
