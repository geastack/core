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

test('System restarts and passes factory reset options through', () => {
  const calls = []
  const host = {
    restart: () => (calls.push('restart'), true),
    factoryReset: (storage) => (calls.push('reset:' + storage), true),
  }
  const { System } = runtime('system', { __gea_System: host })
  System.restart()
  System.factoryReset()
  System.factoryReset({ storage: true })
  assert.deepEqual(calls, ['restart', 'reset:false', 'reset:true'])
})

test('System without the native facade cannot restart or reset', () => {
  const { System } = runtime('system')
  assert.throws(() => System.restart(), /Cannot restart/)
  assert.throws(() => System.factoryReset({ storage: true }), /Cannot reset/)
  const refusing = runtime('system', { __gea_System: { restart: () => false, factoryReset: () => false } }).System
  assert.throws(() => refusing.restart(), /Cannot restart/)
})
