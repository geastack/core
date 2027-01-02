import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { readFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { dirname, resolve } from 'node:path'
import test from 'node:test'
import { runInNewContext } from 'node:vm'
import ts from 'typescript'

import { createGeaHostShims } from '../dist/host-shims.js'

test('Cryptography passes the AES-GCM options to the host in its order', () => {
  const hostFile = resolve(import.meta.dirname, '../../core/runtime/host.ts')
  const source = ts.createSourceFile(hostFile, readFileSync(hostFile, 'utf8'), ts.ScriptTarget.Latest, true)
  const facade = source.statements.find(statement => ts.isVariableStatement(statement) &&
    statement.declarationList.declarations.some(declaration => declaration.name.getText(source) === 'Cryptography'))
  const code = ts.transpileModule(facade.getText(source).replace('export const Cryptography', 'globalThis.Cryptography'), {
    compilerOptions: { target: ts.ScriptTarget.ES2022, module: ts.ModuleKind.CommonJS },
  }).outputText
  const calls = []
  const context = { Uint8Array, __gea_Cryptography: {
    aesGcmSeal(...args) { calls.push(args); return new Uint8Array(16) },
    aesGcmOpen(...args) { calls.push(args); return null },
  } }
  runInNewContext(code, context)
  const key = new Uint8Array(32), nonce = new Uint8Array(12), bytes = new Uint8Array(20), aad = new Uint8Array(3)
  context.Cryptography.aesGcmSeal(key, bytes, { nonce, aad })
  assert.equal(context.Cryptography.aesGcmOpen(key, bytes, { nonce, aad }), null)
  for (const call of calls) {
    assert.equal(call.length, 4)
    for (const [index, expected] of [key, nonce, bytes, aad].entries()) assert.equal(call[index], expected)
  }
  context.Cryptography.aesGcmSeal(key, bytes, { nonce })
  context.Cryptography.aesGcmOpen(key, bytes, { nonce })
  for (const call of calls.slice(2)) assert.equal(call[3].length, 0)
  assert.equal(calls.length, 4)
})

// Cryptography.aesGcmOpen is `Uint8Array | null`, and an empty plaintext is a
// valid result. The binding's template, compiled against the compiler runtime
// and the real host (host/crypto.cpp with its BearSSL AES-GCM), must hand back
// an empty array for an empty plaintext and null for a failed tag.
test('native Cryptography.aesGcmOpen keeps an empty plaintext apart from a failed tag', () => {
  const packageRoot = resolve(import.meta.dirname, '..')
  const packages = resolve(packageRoot, '..')
  const require = createRequire(resolve(packageRoot, 'package.json'))
  const compilerRoot = process.env.GEATSC_ROOT ?? dirname(require.resolve('@geastack/compiler/package.json'))
  const shims = createGeaHostShims()
  for (const namespace of ['Cryptography', '__gea_Cryptography']) {
    for (const name of ['aesGcmSeal', 'aesGcmOpen']) {
      assert.equal(shims.hostNamespaceMethods[namespace][name], `gea::host::Cryptography.${name}`)
    }
  }
  const open = shims.nativeNamespaceMethods.__gea_Cryptography.aesGcmOpen
  assert.deepEqual(shims.nativeNamespaceMethods.Cryptography.aesGcmOpen, open)
  const expression = open.emit.replaceAll('{args}', 'key, nonce, sealed, aad')

  const host = resolve(packages, 'host')
  const binary = resolve(packageRoot, `dist/native-crypto-aes-gcm-test${process.platform === 'win32' ? '.exe' : ''}`)
  const bearssl = resolve(packageRoot, 'dist/native-crypto-aes-gcm-bearssl.o')
  const bearsslCompiled = spawnSync(
    process.env.CC ?? 'clang',
    ['-O1', '-c', resolve(host, 'host/crypto_bearssl.c'), '-o', bearssl],
    { encoding: 'utf8' }
  )
  assert.equal(bearsslCompiled.status, 0, bearsslCompiled.error?.message ?? bearsslCompiled.stderr)
  const source = String.raw`
#include "host/crypto.h"
#include "gea_runtime.h"
#include <cassert>

using Opened = ${open.returnType};

Opened openSealed(const gea::host::CryptoBytes& key, const gea::host::CryptoBytes& nonce,
                  const gea::host::CryptoBytes& sealed, const gea::host::CryptoBytes& aad) {
  return ${expression};
}

int main() {
  const gea::host::CryptoBytes key(32, 7), nonce(12, 9), aad{1, 2, 3};
  gea::host::CryptoBytes sealed = gea::host::Cryptography.aesGcmSeal(key, nonce, {}, aad);
  assert(sealed.size() == 16);
  const Opened empty = openSealed(key, nonce, sealed, aad);
  assert(empty.has_value() && (*empty)->size() == 0);
  sealed[0] ^= 1;
  assert(!openSealed(key, nonce, sealed, aad).has_value());

  const gea::host::CryptoBytes plaintext{10, 20, 30, 40};
  const gea::host::CryptoBytes full = gea::host::Cryptography.aesGcmSeal(key, nonce, plaintext, aad);
  const Opened opened = openSealed(key, nonce, full, aad);
  assert(opened.has_value() && (*opened)->size() == 4 && (*opened)->data()[3] == 40);
  assert(!openSealed(key, nonce, full, {}).has_value());
}
`
  const compiled = spawnSync(
    process.env.CXX ?? 'clang++',
    [
      '-std=c++20',
      `-I${resolve(host, 'include')}`,
      `-I${resolve(compilerRoot, 'src/targets/cpp/runtime')}`,
      '-x', 'c++', '-',
      '-x', 'c++', resolve(host, 'host/crypto.cpp'),
      '-x', 'none', bearssl,
      '-o', binary
    ],
    { input: source, encoding: 'utf8' }
  )
  assert.equal(compiled.status, 0, compiled.error?.message ?? compiled.stderr)
  const executed = spawnSync(binary, [], { encoding: 'utf8' })
  assert.equal(executed.status, 0, executed.error?.message ?? executed.stderr)
})
