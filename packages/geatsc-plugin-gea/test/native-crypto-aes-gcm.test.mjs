import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import { readdirSync } from 'node:fs'
import { createRequire } from 'node:module'
import { dirname, resolve } from 'node:path'
import test from 'node:test'

import { createGeaHostShims } from '../dist/host-shims.js'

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
  const objects = [resolve(host, 'host/crypto_bearssl.c')]
    .concat(readdirSync(resolve(host, 'vendor/bearssl')).filter(name => name.endsWith('.c')).map(name => resolve(host, 'vendor/bearssl', name)))
    .map((source, index) => {
      const object = resolve(packageRoot, `dist/native-crypto-aes-gcm-${index}.o`)
      const compiled = spawnSync(process.env.CC ?? 'clang', ['-O1', '-c', source, '-o', object], { encoding: 'utf8' })
      assert.equal(compiled.status, 0, compiled.error?.message ?? compiled.stderr)
      return object
    })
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
      '-x', 'none', ...objects,
      '-o', binary
    ],
    { input: source, encoding: 'utf8' }
  )
  assert.equal(compiled.status, 0, compiled.error?.message ?? compiled.stderr)
  const executed = spawnSync(binary, [], { encoding: 'utf8' })
  assert.equal(executed.status, 0, executed.error?.message ?? executed.stderr)
})
