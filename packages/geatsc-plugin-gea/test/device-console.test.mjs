import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { runInNewContext } from 'node:vm'
import test from 'node:test'
import ts from 'typescript'

function runtime(name, host) {
  const source = readFileSync(new URL('../../core/runtime/' + name + '.ts', import.meta.url), 'utf8')
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.CommonJS },
  })
  const exports = {}
  runInNewContext(outputText, { exports, RangeError, ...host })
  return exports
}

// A stand-in for the native facade: requests arrive through `deliver`, replies
// collect in `lines`.
function fakeConsole({ supported = true, capacity = 16 } = {}) {
  const handlers = new Map()
  const pending = new Map()
  const lines = []
  let next = 1
  const host = {
    supported: () => supported,
    add(verb, handler) {
      if (handlers.size >= capacity && !handlers.has(verb.toUpperCase())) return false
      handlers.set(verb.toUpperCase(), { verb, handler })
      return true
    },
    verb: (request) => pending.get(request)?.verb ?? '',
    args: (request) => pending.get(request)?.args ?? '',
    reply(request, line) {
      if (!pending.has(request)) return false
      pending.delete(request)
      lines.push(line)
      return true
    },
  }
  function deliver(spelled, args) {
    const command = handlers.get(spelled.toUpperCase())
    const id = next++
    pending.set(id, { verb: command.verb, args })
    command.handler(id)
    return id
  }
  return { host, lines, deliver }
}

test('a handler answers with whole lines in the console format, now or later', () => {
  const console = fakeConsole()
  const { DeviceConsole } = runtime('device-console', { __gea_DeviceConsole: console.host })
  assert.equal(DeviceConsole.supported(), true)
  assert.equal(DeviceConsole.addCommand('MYAPP-STATUS', (request) => {
    request.ok('id=' + request.param('id') + ' app=myapp firmware=1.2.3')
  }), true)
  const waiting = []
  DeviceConsole.addCommand('MYAPP-WIFI', (request) => waiting.push(request))

  console.deliver('myapp-status', 'id=3')
  console.deliver('MYAPP-WIFI', 'id=4 ssid=c3NpZA password=cGFzcw')
  assert.deepEqual(console.lines, ['GEADEV:OK MYAPP-STATUS id=3 app=myapp firmware=1.2.3'])

  // The reply can come later, from a callback, exactly once.
  const request = waiting[0]
  assert.equal(request.verb, 'MYAPP-WIFI')
  assert.equal(request.args, 'id=4 ssid=c3NpZA password=cGFzcw')
  assert.equal(request.param('ssid'), 'c3NpZA')
  assert.equal(request.param('missing'), '')
  assert.equal(request.replied, false)
  assert.equal(request.error('wrong-password', 'id=' + request.param('id')), true)
  assert.equal(request.replied, true)
  assert.equal(request.ok('id=4'), false, 'a second answer is refused')
  assert.deepEqual(console.lines.slice(1), ['GEADEV:ERR MYAPP-WIFI wrong-password id=4'])
})

test('a bare ok and an error without fields are whole lines too', () => {
  const console = fakeConsole()
  const { DeviceConsole } = runtime('device-console', { __gea_DeviceConsole: console.host })
  DeviceConsole.addCommand('MYAPP-FORGET', (request) => request.ok())
  DeviceConsole.addCommand('MYAPP-KEYS', (request) => request.error('not-linked'))
  console.deliver('MYAPP-FORGET', '')
  console.deliver('MYAPP-KEYS', '')
  assert.deepEqual(console.lines, ['GEADEV:OK MYAPP-FORGET', 'GEADEV:ERR MYAPP-KEYS not-linked'])
})

test('malformed verbs, codes and fields are refused before reaching the console', () => {
  const console = fakeConsole()
  const { DeviceConsole } = runtime('device-console', { __gea_DeviceConsole: console.host })
  for (const verb of ['', '1ABC', 'HAS SPACE', 'A'.repeat(32), 'BAD!'])
    assert.throws(() => DeviceConsole.addCommand(verb, () => {}), /Invalid console verb/)
  let request
  DeviceConsole.addCommand('PROBE', (r) => { request = r })
  console.deliver('PROBE', '')
  assert.throws(() => request.ok('novalue'), /fields/)
  assert.throws(() => request.ok('=x'), /fields/)
  assert.throws(() => request.ok('key=two words'), /fields/)
  assert.throws(() => request.ok('key=line\nbreak'), /fields/)
  assert.throws(() => request.error('Wrong Password'), /code/)
  assert.throws(() => request.ok('blob=' + 'x'.repeat(1100)), /1023/)
  assert.equal(request.replied, false, 'a refused reply leaves the request open')
  assert.equal(request.ok('id=1'), true)
})

test('a handler that throws before answering still sends one error line', () => {
  const console = fakeConsole()
  const { DeviceConsole } = runtime('device-console', { __gea_DeviceConsole: console.host })
  DeviceConsole.addCommand('BOOM', () => { throw new RangeError('Key too long') })
  DeviceConsole.addCommand('LATE-BOOM', (request) => {
    request.ok('id=1')
    throw new Error('after the reply')
  })
  assert.throws(() => console.deliver('BOOM', 'id=1'), /Key too long/, 'the error still reaches the app')
  assert.throws(() => console.deliver('LATE-BOOM', ''), /after the reply/)
  assert.deepEqual(console.lines, ['GEADEV:ERR BOOM internal-error', 'GEADEV:OK LATE-BOOM id=1'])
})

test('without a device console the class reports it and adds nothing', () => {
  const { DeviceConsole } = runtime('device-console', {})
  assert.equal(DeviceConsole.supported(), false)
  assert.equal(DeviceConsole.addCommand('MYAPP-STATUS', () => {}), false)
  const unsupported = runtime('device-console', { __gea_DeviceConsole: fakeConsole({ supported: false }).host })
  assert.equal(unsupported.DeviceConsole.addCommand('MYAPP-STATUS', () => {}), false)
})

test('a full command table makes addCommand return false', () => {
  const console = fakeConsole({ capacity: 1 })
  const { DeviceConsole } = runtime('device-console', { __gea_DeviceConsole: console.host })
  assert.equal(DeviceConsole.addCommand('ONE', () => {}), true)
  assert.equal(DeviceConsole.addCommand('TWO', () => {}), false)
  assert.equal(DeviceConsole.addCommand('one', () => {}), true, 'adding a verb again replaces its handler')
})
