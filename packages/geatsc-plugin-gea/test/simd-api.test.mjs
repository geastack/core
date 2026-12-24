import assert from 'node:assert/strict'
import { readFileSync } from 'node:fs'
import { resolve } from 'node:path'
import test from 'node:test'
import ts from 'typescript'
import { createGeaHostShims } from '../dist/host-shims.js'
import { Simd as reference } from '../../core/scripts/simd-reference.mjs'

const core = resolve(import.meta.dirname, '../../core')
const read = (file) => readFileSync(resolve(core, file), 'utf8')
const parse = (file) => ts.createSourceFile(file, read(file), ts.ScriptTarget.Latest, true)
const named = (nodes) => nodes.map((node) => node.name?.getText()).filter(Boolean).sort()

function declared(file, name) {
  let found
  const visit = (node) => {
    if ((ts.isVariableDeclaration(node) || ts.isInterfaceDeclaration(node)) && node.name.getText() === name) found ??= node
    ts.forEachChild(node, visit)
  }
  visit(parse(file))
  return named([...(found.members ?? found.type?.members ?? found.initializer.properties)])
}

// A kernel lives in seven places. One that is missing from any of them fails
// far away: at a native link, in the browser, or in a silent box.
test('every Simd kernel is declared, wrapped, bound and has a reference', () => {
  const kernels = declared('index.d.ts', 'SimdController')
  const bindings = createGeaHostShims()
  const facade = read('../host/include/host/simd.h').split('struct SimdFacade {')[1].split('\n};')[0]
  const native = [...facade.matchAll(/^  (?:void|auto) (\w+)\(/gm)].map((match) => match[1]).sort()

  assert.ok(kernels.includes('lanes') && kernels.includes('interleave'))
  assert.deepEqual(declared('runtime/host.ts', 'Simd'), kernels)
  assert.deepEqual(declared('runtime/host.ts', '__gea_Simd'), kernels)
  assert.deepEqual(native, kernels)
  assert.deepEqual(kernels.filter((name) => !(name in reference)), ['sumWindowsU8'])
  for (const name of ['Simd', '__gea_Simd']) {
    assert.deepEqual(bindings.hostNamespaceMethods[name], Object.fromEntries(kernels.map((kernel) => [kernel, `gea::host::Simd.${kernel}`])))
    assert.deepEqual([...bindings.hostNamespaceNoThrowMethods[name]].sort(), kernels)
  }
})
