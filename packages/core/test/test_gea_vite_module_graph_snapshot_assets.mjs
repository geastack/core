import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'
import { build } from 'vite'

import { geaModuleGraphPlugins } from '../scripts/gea-vite-module-graph-plugin.mjs'

test('the snapshot graph retains statically resolved CommonJS edges', async () => {
  const entry = fileURLToPath(import.meta.url)
  const root = path.dirname(entry)
  const output = path.join(root, '.build/module-graph')
  const target = path.join(root, 'production.cjs')
  const unloaded = path.join(root, 'unloaded.cjs')
  const plugins = geaModuleGraphPlugins({ outDir: output, entryReachableOnly: true })
  for (const plugin of plugins) plugin.configResolved?.({ root })
  const context = {
    async resolve(specifier, importer, options) {
      assert.equal(importer, entry)
      assert.equal(options.kind, 'require-call')
      return { id: specifier === 'selected' ? target : unloaded }
    },
    getModuleIds: () => [entry, target],
    getModuleInfo: (id) => id === entry ? { isEntry: true, importedIds: [target] } : null,
  }
  const source = "exports.value = require('selected')\n// require('unloaded')\n"
  plugins[1].transform(source, entry)
  await plugins[2].transform.call(context, source, entry)
  const writes = new Map()
  const originals = { rmSync: fs.rmSync, mkdirSync: fs.mkdirSync, writeFileSync: fs.writeFileSync }
  try {
    fs.rmSync = (name) => assert.equal(name, output)
    fs.mkdirSync = (name) => assert.equal(name, path.join(output, 'sources'))
    fs.writeFileSync = (name, contents) => { writes.set(name, contents) }
    plugins[2].generateBundle.call(context, {}, { entry: { type: 'chunk', modules: { [entry]: {}, [target]: {} } } })
  } finally {
    Object.assign(fs, originals)
  }
  const graph = JSON.parse(writes.get(path.join(output, 'gea-module-graph.json')))
  assert.deepEqual(graph.modules.find(module => module.id === entry).imports, [
    { kind: 'require', specifier: 'selected', resolvedId: target, tracked: true },
  ])
})

test('original snapshot asset bindings survive transforms without resurrecting unreachable assets', async () => {
  const testDir = path.dirname(fileURLToPath(import.meta.url))
  const outDir = path.join(testDir, '.build/module-graph')
  const entry = fileURLToPath(import.meta.url)
  const unreachable = path.join(testDir, 'test_embedded_asset_policy.mjs')
  const image = fs.realpathSync(path.join(testDir, 'fixtures/native-jpeg.jpg'))
  // Use real source containing __GEA_IR_KEEP__ as raw data, like a bundled web app.
  const text = fs.realpathSync(path.join(testDir, '../scripts/gea-vite-module-graph-plugin.mjs'))
  const deadText = fs.realpathSync(path.join(testDir, '../LICENSE'))
  const plugins = geaModuleGraphPlugins({ outDir, entryReachableOnly: true })
  for (const plugin of plugins) plugin.configResolved?.({ root: testDir })

  const context = {
    async resolve(specifier, importer, options) {
      if (options?.skipSelf !== true) throw new Error('unexpected recursive resolution')
      const asset = await plugins[0].resolveId.call({
        resolve: async (source) => ({ id: path.resolve(path.dirname(importer), source) }),
      }, specifier, importer)
      return { id: asset ?? path.resolve(path.dirname(importer), specifier) }
    },
    getModuleIds: () => [entry, unreachable],
    getModuleInfo: (id) => id === entry ? { isEntry: true, importedIds: [], moduleSideEffects: false } : null,
  }
  const original = "import image from './fixtures/native-jpeg.jpg'\nimport text from '../scripts/gea-vite-module-graph-plugin.mjs?raw'\nexport const result = image + text\n"
  plugins[1].transform(original, entry)
  // A component transform consumed both bindings. Rollup sees neither module;
  // geatsc still compiles the original snapshot and must resolve both imports.
  await plugins[2].transform.call(context, 'export const result = 1\n', entry)
  plugins[1].transform("import dead from '../LICENSE?raw'\nexport const result = dead\n", unreachable)
  await plugins[2].transform.call(context, 'export const result = 0\n', unreachable)

  const writes = new Map()
  const originals = { rmSync: fs.rmSync, mkdirSync: fs.mkdirSync, writeFileSync: fs.writeFileSync }
  const output = (name) => {
    assert.ok(name === outDir || name.startsWith(outDir + path.sep), 'only graph output is intercepted')
  }
  try {
    fs.rmSync = output
    fs.mkdirSync = output
    fs.writeFileSync = (name, contents) => { output(name); writes.set(name, contents) }
    plugins[2].generateBundle.call(context, {}, { entry: { type: 'chunk', modules: { [entry]: {} } } })
  } finally {
    Object.assign(fs, originals)
  }

  const graph = JSON.parse(writes.get(path.join(outDir, 'gea-module-graph.json')))
  const imageModule = graph.modules.find(module => module.assetSource === image)
  const rawModule = graph.modules.find(module => module.id === text + '.gearawmodule.js')
  assert.ok(imageModule, 'unloaded asset module must remain compiler-visible')
  assert.ok(rawModule, 'unloaded raw module must remain compiler-visible')
  assert.equal(writes.get(path.join(outDir, imageModule.originalSource)).trim(), `export default ${JSON.stringify(imageModule.assetUrl)}`)
  for (const snapshot of [rawModule.originalSource, rawModule.transformedSource]) {
    const code = writes.get(path.join(outDir, snapshot))
    assert.ok(code.startsWith('export default '), 'raw data must survive compiler-marker cleanup')
    assert.equal(JSON.parse(code.slice('export default '.length)), fs.readFileSync(text, 'utf8'))
  }
  assert.ok(!graph.modules.some(module => module.id === deadText + '.gearawmodule.js'), 'unreachable original bindings remain pruned')
  const source = graph.modules.find(module => module.id === entry)
  assert.equal(source.imports.length, 2)
  assert.ok(source.imports.every(imported => imported.tracked && graph.modules.some(module => module.id === imported.resolvedId)))
})

test('Vite preserves a native asset binding consumed before Rollup loads its module', async () => {
  const entry = fileURLToPath(import.meta.url)
  const root = path.dirname(entry)
  const outDir = path.join(root, '.build/module-graph')
  const graphPlugins = geaModuleGraphPlugins({ outDir, entryReachableOnly: true })
  const writes = new Map()
  const originals = { rmSync: fs.rmSync, mkdirSync: fs.mkdirSync, writeFileSync: fs.writeFileSync }
  const output = (name) => assert.ok(name === outDir || name.startsWith(outDir + path.sep))
  // Vite spells module ids with forward slashes on Windows too (a no-op on POSIX).
  const isEntry = (id) => path.normalize(id) === entry
  try {
    fs.rmSync = output
    fs.mkdirSync = output
    fs.writeFileSync = (name, contents) => { output(name); writes.set(name, contents) }
    await build({
      root, configFile: false, logLevel: 'silent',
      plugins: [
        { name: 'snapshot-fixture-source', load: (id) => isEntry(id) ? "import image from './fixtures/native-jpeg.jpg'\nexport const result = image\n" : null },
        graphPlugins[0], graphPlugins[1],
        { name: 'framework-consumes-asset', enforce: 'pre', transform: (_code, id) => isEntry(id) ? 'export const result = 1\n' : null },
        graphPlugins[2],
      ],
      build: { write: false, lib: { entry, formats: ['es'] }, outDir, emptyOutDir: false },
    })
  } finally {
    Object.assign(fs, originals)
  }
  const graph = JSON.parse(writes.get(path.join(outDir, 'gea-module-graph.json')))
  assert.equal(graph.assets.length, 1)
  const source = graph.modules.find(module => module.id === entry)
  assert.equal(source.imports.length, 1)
  assert.equal(source.imports[0].resolvedId, graph.assets[0].moduleId)
  assert.match(writes.get(path.join(outDir, source.originalSource)), /import image/)
  assert.doesNotMatch(writes.get(path.join(outDir, source.transformedSource)), /import image/)
})
