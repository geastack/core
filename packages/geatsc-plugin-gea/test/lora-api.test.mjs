import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { runInNewContext } from 'node:vm'
import test from 'node:test'
import ts from 'typescript'
import { createGeaHostShims } from '../dist/host-shims.js'

const source = readFileSync(new URL('../../core/runtime/host.ts', import.meta.url), 'utf8')
const declaration = source.slice(source.indexOf('function finishLoRaWAN('), source.indexOf('export const EspNow'))
const code = ts.transpileModule(declaration.replaceAll('export const ', 'globalThis.'), {
  compilerOptions: { target: ts.ScriptTarget.ES2022 }
}).outputText

test('unsupported radios reject operations', async () => {
  const ctx = {}
  runInNewContext(code, ctx)
  assert.equal(ctx.LoRa.available(), false)
  await assert.rejects(ctx.LoRa.open(868500000), /unavailable/)
  await assert.rejects(ctx.LoRaWAN.join({}), /unavailable/)
})

for (const name of ['LoRa', 'LoRaWAN']) {
  test(name + ' settles on completion and copies packet views', async () => {
    const raw = name === 'LoRa'
    let done, listener, value = 42
    const host = {
      open: hz => hz === 868500000,
      join: (j, d, a, n) => n.length === 0,
      send: () => !done,
      complete(cb) { done = cb },
      listen(cb) { listener = cb; return 3 },
      unsubscribe(id) { assert.equal(id, 3); listener = null },
      receive(bytes) { bytes[0] = value++; return 1 },
      sender: () => '', rssi: () => -90, snr: () => 6, downlinkPort: () => 7,
    }
    const ctx = { ['__gea_' + name]: host }
    runInNewContext(code, ctx)
    const radio = ctx[name]
    const opening = raw ? radio.open(868500000) : radio.join({ region: 'EU868' })
    let ready = false
    opening.then(() => { ready = true })
    const send = () => raw ? radio.send(new Uint8Array(1)) : radio.send(7, new Uint8Array(1))
    await assert.rejects(send(), /busy/)
    assert.equal(ready, false)
    done(0)
    done = null
    await opening
    assert.equal(ready, true)
    const sending = send()
    done(-7)
    await assert.rejects(sending, /error -7/)
    const packets = []
    const unsubscribe = radio.onMessage(packet => packets.push(packet))
    listener()
    listener()
    assert.deepEqual([...packets[0].data], [42])
    assert.equal(raw ? packets[0].rssi : packets[0].port, raw ? -90 : 7)
    if (raw) assert.equal(packets[0].snr, 6)
    unsubscribe()
    assert.equal(listener, null)
    const shims = createGeaHostShims()
    for (const method of Object.keys(host)) {
      if (raw ? ['join','downlinkPort'].includes(method) : ['open','rssi','snr','sender'].includes(method)) continue
      assert.equal(shims.hostNamespaceMethods['__gea_' + name][method], 'gea::host::' + name + '.' + method)
    }
  })
}

test('EU868 forwards provisioned keys, confirmed uplinks and close completion', async () => {
  const joinEui = new Uint8Array(8)
  const devEui = new Uint8Array(8)
  devEui[7] = 1
  const appKey = new Uint8Array(16)
  const nwkKey = new Uint8Array(16)
  const data = new Uint8Array([0, 42, 0]).subarray(1, 2)
  const calls = []
  const ctx = { __gea_LoRaWAN: {
    join(...args) { calls.push(args); return true },
    send(...args) { calls.push(args); return true },
    close() { calls.push('close'); return true },
    complete(cb) { queueMicrotask(() => cb(0)) },
  } }
  runInNewContext(code, ctx)
  const options = { region: 'EU868', joinEui, devEui, appKey, nwkKey }
  await assert.rejects(ctx.LoRaWAN.join({ ...options, region: 'US915' }), /invalid/)
  await ctx.LoRaWAN.join(options)
  await ctx.LoRaWAN.send(7, data)
  await ctx.LoRaWAN.send(8, data, true)
  await ctx.LoRaWAN.close()
  assert.deepEqual(calls, [[joinEui, devEui, appKey, nwkKey], [7, data, false], [8, data, true], 'close'])
})

test('secure open and sendTo preserve byte views and report the authenticated address', async () => {
  const calls = []
  let deliver
  const ctx = { __gea_LoRa: {
    openSecure(...args) { calls.push(args); return true },
    sendTo(...args) { calls.push(args); return true },
    send() { return false },
    complete(cb) { queueMicrotask(() => cb(0)) },
    listen(cb) { deliver = cb; return 1 },
    receive(buffer) { buffer[0] = 42; return 1 },
    sender: () => 'garden', rssi: () => -87, snr: () => 6,
  } }
  runInNewContext(code, ctx)
  const key = new Uint8Array(34).subarray(1, 33)
  const bytes = new Uint8Array([0, 42]).subarray(1)
  await ctx.LoRa.open({frequency: 868500000, address: 'dashboard', key})
  await assert.rejects(ctx.LoRa.send(bytes))
  await ctx.LoRa.sendTo('garden', bytes)
  assert.deepEqual(calls, [[868500000, 'dashboard', key, 7, 125000, 5, 10, 8, 0x12, true], ['garden', bytes]])
  let packet
  ctx.LoRa.onMessage(p => { packet = p })
  deliver()
  assert.equal(packet.from, 'garden')
  assert.deepEqual([...packet.data], [42])
})

test('raw and secure opens forward radio settings and reject partial credentials', async () => {
  const calls = []
  const ctx = { __gea_LoRa: {
    open(...args) { calls.push(args); return true },
    openSecure(...args) { calls.push(args); return true },
    complete(cb) { cb(0) },
  } }
  runInNewContext(code, ctx)
  const frequency = 868500000
  const key = new Uint8Array(32)
  const settings = { frequency, spreadingFactor: 9, bandwidth: 250000, codingRate: 6,
    transmitPower: 0, preambleLength: 16, syncWord: 0, crc: false }
  await ctx.LoRa.open(settings)
  await ctx.LoRa.open({ ...settings, address: 'garden', key })
  await ctx.LoRa.open({ frequency, spreadingFactor: 6 })
  await ctx.LoRa.open({ frequency })
  await ctx.LoRa.open(frequency)
  await assert.rejects(ctx.LoRa.open({ frequency, key }))
  await assert.rejects(ctx.LoRa.open({ frequency, address: 'garden' }))
  const defaults = [frequency, 7, 125000, 5, 10, 8, 0x12, true]
  assert.deepEqual(calls, [
    [frequency, 9, 250000, 6, 0, 16, 0, false],
    [frequency, 'garden', key, 9, 250000, 6, 0, 16, 0, false],
    [frequency, 6, 125000, 5, 10, 12, 0x12, true],
    defaults, defaults,
  ])
})
