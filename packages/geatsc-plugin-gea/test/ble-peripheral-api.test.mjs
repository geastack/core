import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { runInNewContext } from 'node:vm'
import test from 'node:test'
import ts from 'typescript'

import { analyzeSourceHostBindings } from '../dist/analyze.js'
import { createGeaHostShims } from '../dist/host-shims.js'

// The app data service (bluetooth.peripheral) under each spelling an app may
// use: the BLE and bluetooth exports of @geastack/core and navigator.bluetooth.
const spellings = ['BLE.peripheral', 'bluetooth.peripheral', 'navigator.bluetooth.peripheral']

function objectsWithKey(value, key, found = []) {
  if (!value || typeof value !== 'object') return found
  if (Object.hasOwn(value, key)) found.push(value[key])
  for (const child of Object.values(value)) objectsWithKey(child, key, found)
  return found
}

test('every spelling of bluetooth.peripheral lowers to the navigator host calls, read() as bytes', () => {
  const shims = createGeaHostShims()
  for (const spelling of spellings) {
    const rows = objectsWithKey(shims, spelling)
    for (const method of ['enable', 'bound', 'send', 'read']) {
      assert.ok(
        rows.some(row => row[method] === `gea::host::navigator.bluetooth.peripheral.${method}`),
        `${spelling}.${method} lowers to the host call`,
      )
    }
    assert.ok(
      rows.some(row => row.read?.returnType === 'std::vector<std::uint8_t>'),
      `${spelling}.read() returns bytes`,
    )
  }
})

function app(t, text) {
  const root = path.resolve('/virtual-gea-plugin-ble-peripheral')
  const entry = path.join(root, 'index.tsx')
  t.mock.method(fs, 'existsSync', (file) => path.resolve(String(file)) === entry)
  t.mock.method(fs, 'statSync', () => ({ isFile: () => true }))
  t.mock.method(fs, 'readFileSync', () => text)
  return entry
}

// Without the ble binding an ESP32 build leaves the Bluetooth driver out and
// every call quietly answers false.
test('the BLE and bluetooth imports and navigator.bluetooth all bring in Bluetooth', (t) => {
  const sources = [
    "import { BLE } from '@geastack/core'; BLE.peripheral.enable('a', 'b', 'c')",
    "import { bluetooth } from '@geastack/core'; bluetooth.peripheral.enable('a', 'b', 'c')",
    "navigator.bluetooth.peripheral.send(new Uint8Array(1))",
  ]
  for (const text of sources) {
    t.mock.restoreAll()
    assert.ok(analyzeSourceHostBindings(app(t, text)).bindings.includes('ble'), text)
  }
  t.mock.restoreAll()
  assert.ok(!analyzeSourceHostBindings(app(t, 'store.navigator.bluetoothLevel = 1')).bindings.includes('ble'))
})

// The runtime facade passes the calls through to navigator.bluetooth.
const core = path.resolve(import.meta.dirname, '../../core')
const source = ts.createSourceFile('host.ts', fs.readFileSync(path.resolve(core, 'runtime/host.ts'), 'utf8'), ts.ScriptTarget.Latest, true)
const declaration = source.statements.find(statement => ts.isVariableStatement(statement) && statement.declarationList.declarations.some(d => d.name.getText(source) === 'BLE'))

test('the BLE facade forwards peripheral calls to navigator.bluetooth', () => {
  const peripheral = ts.forEachChild(declaration, function find(node) {
    if (ts.isPropertyAssignment(node) && node.name.getText(source) === 'peripheral') return node
    return ts.forEachChild(node, find)
  })
  assert.ok(peripheral, 'the facade has a peripheral member')
  const code = ts.transpileModule(`globalThis.peripheral = ${peripheral.initializer.getText(source)}`, { compilerOptions: { target: ts.ScriptTarget.ES2022 } }).outputText
  const calls = []
  const received = new Uint8Array([7, 8])
  const context = { navigator: { bluetooth: { peripheral: {
    enable(...args) { calls.push(['enable', ...args]); return true },
    bound() { return true },
    send(bytes) { calls.push(['send', bytes]); return true },
    read() { return received },
  } } } }
  runInNewContext(code, context)
  assert.equal(context.peripheral.enable('s', 'n', 'w'), true)
  assert.deepEqual(calls[0], ['enable', 's', 'n', 'w'])
  assert.equal(context.peripheral.bound(), true)
  const bytes = new Uint8Array([1, 2, 3])
  assert.equal(context.peripheral.send(bytes), true)
  assert.equal(calls[1][1], bytes)
  assert.equal(context.peripheral.read(), received)
})
