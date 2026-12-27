import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { readFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { dirname, resolve } from 'node:path'
import { runInNewContext } from 'node:vm'
import test from 'node:test'
import ts from 'typescript'

import { createGeaHostShims } from '../dist/host-shims.js'

function runtime(name, host = {}) {
  const source = readFileSync(new URL('../../core/runtime/' + name + '.ts', import.meta.url), 'utf8')
  const { outputText } = ts.transpileModule(source, {
    compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.CommonJS },
  })
  const exports = {}
  runInNewContext(outputText, { exports, RangeError, Error, Uint8Array, ...host })
  return exports
}

// Both sides check keys: checkKey() in the TypeScript and validKey() in the
// native facade. The tests give both the same keys.
const VALID_KEYS = ['a', ' ', '~', 'a'.repeat(15)]
// The last three have 1, 15 and 8 characters, and 2, 16 and 16 bytes.
const INVALID_KEYS = ['', 'a'.repeat(16), '\x1f', '\x7f', 'é', 'a'.repeat(14) + 'é', 'é'.repeat(8)]

// Every byte is an octal escape, which ends after three digits.
function cppStrings(keys) {
  return keys.map((key) => {
    const bytes = [...Buffer.from(key)]
    const text = bytes.map((byte) => '\\' + byte.toString(8).padStart(3, '0')).join('')
    return `std::string("${text}", ${bytes.length})`
  }).join(', ')
}

// The native binding's contract: get() is null only when nothing is stored
// under the key, and throws for a value it could not read.
function fakeStore({ encrypted = false } = {}) {
  const entries = new Map()
  const unreadable = new Set()
  return {
    entries,
    unreadable,
    host: {
      get(key) {
        if (unreadable.has(key)) throw new Error('SecureStore: the value could not be read')
        return entries.get(key) ?? null
      },
      set(key, value) {
        if (value.length > 4000) return false
        entries.set(key, Uint8Array.from(value))
        return true
      },
      remove(key) {
        entries.delete(key)
        return true
      },
      clear() {
        entries.clear()
        return true
      },
      encrypted: () => encrypted,
    },
  }
}

test('SecureStore keeps bytes, tells an empty value from a missing one and reports failure', () => {
  const store = fakeStore({ encrypted: true })
  const { SecureStore } = runtime('secure-store', { __gea_SecureStore: store.host })
  assert.equal(SecureStore.get('token'), null)
  assert.equal(SecureStore.set('token', Uint8Array.of(1, 2, 3)), true)
  assert.deepEqual([...SecureStore.get('token')], [1, 2, 3])
  assert.equal(SecureStore.set('empty', new Uint8Array(0)), true)
  assert.deepEqual([...SecureStore.get('empty')], [])
  assert.equal(SecureStore.set('big', new Uint8Array(5000)), false)
  assert.equal(SecureStore.remove('token'), true)
  assert.equal(SecureStore.get('token'), null)
  assert.equal(SecureStore.remove('token'), true)
  assert.equal(SecureStore.clear(), true)
  assert.equal(store.entries.size, 0)
  assert.equal(SecureStore.encrypted(), true)
})

test('SecureStore.get throws for a value that could not be read', () => {
  const store = fakeStore()
  const { SecureStore } = runtime('secure-store', { __gea_SecureStore: store.host })
  SecureStore.set('token', Uint8Array.of(1, 2, 3))
  store.unreadable.add('token')
  assert.throws(() => SecureStore.get('token'), /could not be read/)
  assert.equal(SecureStore.get('other'), null)
  store.unreadable.clear()
  assert.deepEqual([...SecureStore.get('token')], [1, 2, 3])
})

// The binding's template, compiled against the compiler runtime and the real
// facade, keeps the three answers of a read apart. Off the device the facade
// fails only for a key that is not valid, so an object that always does takes
// its place for a value that could not be read.
test('native SecureStore keeps absent, empty and unreadable apart, and refuses invalid keys', () => {
  const packageRoot = resolve(import.meta.dirname, '..')
  const packages = resolve(packageRoot, '..')
  const require = createRequire(resolve(packageRoot, 'package.json'))
  const compilerRoot = process.env.GEATSC_ROOT ?? dirname(require.resolve('@geastack/compiler/package.json'))
  const shims = createGeaHostShims()
  const get = shims.nativeNamespaceMethods.__gea_SecureStore.get
  assert.equal(shims.hostNamespaceMethods.__gea_SecureStore.get, 'gea::host::SecureStore.get')
  assert.ok(!shims.hostNamespaceNoThrowMethods.__gea_SecureStore.includes('get'), 'get() may throw')
  const expression = get.emit.replaceAll('{args}', 'key')

  const binary = resolve(packageRoot, `dist/native-secure-store-test${process.platform === 'win32' ? '.exe' : ''}`)
  const source = String.raw`
#include "host/secure_store.h"
#include "gea_runtime.h"
#include <cassert>

using Value = ${get.returnType};

struct FailingStore {
  gea::host::SecureStoreFacade::Read get(const std::string&, std::vector<std::uint8_t>&) const {
    return gea::host::SecureStoreFacade::Read::Failed;
  }
} failing;

Value read(const std::string& key) {
  return ${expression};
}
Value readFailing(const std::string& key) {
  return ${expression.replaceAll('gea::host::SecureStore.get', 'failing.get')};
}

bool throws(Value (*get)(const std::string&), const std::string& key) {
  try {
    get(key);
  } catch (const gea::Value&) {
    return true;
  }
  return false;
}

int main() {
  assert(!read("token").has_value());
  assert(gea::host::SecureStore.set("token", {10, 20, 30}));
  const Value token = read("token");
  assert(token.has_value() && (*token)->size() == 3 && (*token)->data()[2] == 30);
  assert(gea::host::SecureStore.set("empty", {}));
  const Value empty = read("empty");
  assert(empty.has_value() && (*empty)->size() == 0);
  assert(gea::host::SecureStore.remove("token"));
  assert(!read("token").has_value());

  assert(throws(readFailing, "token"));

  for (const std::string& key : {${cppStrings(VALID_KEYS)}}) {
    assert(gea::host::SecureStore.set(key, {1}));
    assert(read(key).has_value());
    assert(gea::host::SecureStore.remove(key));
  }
  gea::host::SecureStore.clear();
  for (const std::string& key : {${cppStrings(INVALID_KEYS)}}) {
    assert(throws(read, key));
    assert(!gea::host::SecureStore.set(key, {1}));
    assert(!gea::host::SecureStore.remove(key));
  }
  assert(gea::host::secure_store::memory().entries.empty());
}
`
  const compiled = spawnSync(
    process.env.CXX ?? 'clang++',
    [
      '-std=c++20',
      '-UNDEBUG',
      `-I${resolve(packages, 'host/include')}`,
      `-I${resolve(packages, 'core/include')}`,
      `-I${resolve(compilerRoot, 'src/targets/cpp/runtime')}`,
      '-x', 'c++', '-',
      '-o', binary,
    ],
    { input: source, encoding: 'utf8' },
  )
  assert.equal(compiled.status, 0, compiled.error?.message ?? compiled.stderr)
  const executed = spawnSync(binary, [], { encoding: 'utf8' })
  assert.equal(executed.status, 0, executed.error?.message ?? executed.stderr)
})

test('SecureStore keys are 1-15 printable ASCII characters, with and without the native store', () => {
  for (const host of [{ __gea_SecureStore: fakeStore().host }, {}]) {
    const { SecureStore } = runtime('secure-store', host)
    for (const key of VALID_KEYS) {
      assert.equal(SecureStore.set(key, Uint8Array.of(1)), true)
      assert.deepEqual([...SecureStore.get(key)], [1])
      assert.equal(SecureStore.remove(key), true)
    }
  }
  // This native store has no methods, so a key that reaches it is a TypeError.
  for (const host of [{ __gea_SecureStore: {} }, {}]) {
    const { SecureStore } = runtime('secure-store', host)
    for (const key of INVALID_KEYS) {
      assert.throws(() => SecureStore.get(key), RangeError)
      assert.throws(() => SecureStore.set(key, Uint8Array.of(1)), RangeError)
      assert.throws(() => SecureStore.remove(key), RangeError)
    }
  }
})

test('SecureStore without the native store lives in memory and is not encrypted', () => {
  const { SecureStore } = runtime('secure-store')
  const value = Uint8Array.of(9, 8)
  assert.equal(SecureStore.set('k', value), true)
  value[0] = 0
  assert.deepEqual([...SecureStore.get('k')], [9, 8])
  assert.equal(SecureStore.remove('k'), true)
  assert.equal(SecureStore.get('k'), null)
  SecureStore.set('a', Uint8Array.of(1))
  assert.equal(SecureStore.clear(), true)
  assert.equal(SecureStore.get('a'), null)
  assert.equal(SecureStore.encrypted(), false)
})
