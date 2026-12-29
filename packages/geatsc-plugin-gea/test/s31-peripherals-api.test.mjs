import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import { runInNewContext } from 'node:vm'
import test from 'node:test'
import ts from 'typescript'
import { createGeaHostShims } from '../dist/host-shims.js'

const names = ['Ieee802154', 'UsbDrive', 'BluetoothSpeaker']
const source = readFileSync(resolve(import.meta.dirname, '../../core/runtime/host.ts'), 'utf8')
const wrappers = source.slice(source.indexOf('// The order of gea::platform::ieee802154::Sent.'), source.indexOf('export const Led = {'))
const code = ts.transpileModule(wrappers.replaceAll('export const ', 'globalThis.'), {
  compilerOptions: { target: ts.ScriptTarget.ES2022 },
}).outputText

function load(hosts = {}) {
  const context = { Uint8Array, ...hosts }
  runInNewContext(code, context)
  return context
}

test('a board without the hardware says so and does nothing', () => {
  const { Ieee802154, UsbDrive, BluetoothSpeaker } = load()
  assert.equal(Ieee802154.available(), false)
  assert.equal(Ieee802154.open({ channel: 15 }), false)
  assert.equal(Ieee802154.send(new Uint8Array(3)), -1)
  assert.equal(Ieee802154.receive(new Uint8Array(125)), -1)
  assert.equal(Ieee802154.extendedAddress().length, 0)
  assert.equal(Ieee802154.sendStatus(), 'none')
  assert.ok(Number.isNaN(Ieee802154.energy()))
  Ieee802154.close()
  assert.equal(UsbDrive.available(), false)
  assert.equal(UsbDrive.start(), false)
  assert.equal(UsbDrive.connected(), false)
  UsbDrive.stop()
  assert.equal(BluetoothSpeaker.available(), false)
  assert.equal(BluetoothSpeaker.start('Knob'), false)
  assert.equal(BluetoothSpeaker.title(), '')
  assert.equal(BluetoothSpeaker.play(), false)
  BluetoothSpeaker.setVolume(30)
  BluetoothSpeaker.stop()
})

test('the 802.15.4 radio opens on the broadcast PAN unless told otherwise and names each send result', () => {
  const opened = []
  let sent = 0
  const { Ieee802154 } = load({
    __gea_Ieee802154: {
      open: (...args) => opened.push(args) > 0,
      extendedAddress: (address) => address.fill(7) !== undefined,
      sent: () => sent,
      measure: (milliseconds) => milliseconds === 10,
    },
  })
  assert.equal(Ieee802154.open({ channel: 15 }), true)
  assert.equal(Ieee802154.open({ channel: 26, panId: 0x1234, address: 1, transmitPower: 0, promiscuous: true }), true)
  assert.deepEqual(opened, [[15, 0xffff, 0xffff, 10, false], [26, 0x1234, 1, 0, true]])
  assert.deepEqual([...Ieee802154.extendedAddress()], [7, 7, 7, 7, 7, 7, 7, 7])
  assert.equal(Ieee802154.measureEnergy(), true)
  const statuses = []
  for (sent = 0; sent < 7; sent++) statuses.push(Ieee802154.sendStatus())
  assert.deepEqual(statuses, ['none', 'pending', 'sent', 'acknowledged', 'busy', 'unacknowledged', 'failed'])
})

test('every method reaches a native member, and those that take buffers may throw', () => {
  const shims = createGeaHostShims()
  for (const name of names) {
    const host = `__gea_${name}`
    assert.equal(shims.hostNamespaces[host], `gea::host::${name}`)
    const called = new Set([...wrappers.matchAll(new RegExp(`${host}\\.(\\w+)\\(`, 'g'))].map((match) => match[1]))
    assert.deepEqual(new Set(Object.keys(shims.hostNamespaceMethods[host])), called)
    for (const method of called) assert.equal(shims.hostNamespaceMethods[host][method], `gea::host::${name}.${method}`)
  }
  for (const method of ['send', 'receive', 'extendedAddress']) {
    assert.ok(!shims.hostNamespaceNoThrowMethods.__gea_Ieee802154.includes(method))
  }
})
