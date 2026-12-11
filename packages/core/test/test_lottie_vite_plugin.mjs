import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { createHash } from 'node:crypto'
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'
import { build, createServer } from 'vite'

import { compileLottieFile, geaLottieVitePlugin, rewriteLottieSources } from '../scripts/gea-vite-lottie-plugin.mjs'
import { transformGeaEmbeddedCompatSource } from '../scripts/gea-embedded-compat-transform.mjs'
import { geaModuleGraphPlugins } from '../scripts/gea-vite-module-graph-plugin.mjs'

const core = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
const fixtures = path.join(core, 'test/fixtures/lottie')
const golden = (name) => fs.readFileSync(path.join(fixtures, `${name}.bin`))
const scratch = path.join(core, 'test/.build', `lottie-vite-plugin-${process.pid}`)
const appDir = path.join(scratch, 'app')
const appFile = path.join(appDir, 'components/App.tsx')

const APP = `import { Lottie } from '@geastack/core'
import heart from '../animations/heart.json'

export const App = () => (
  <div>
    <Lottie src={heart} loop />
    <Lottie src="check.json" />
  </div>
)
`

fs.rmSync(scratch, { recursive: true, force: true })
try {
  writeApp()
  testRewrite()
  testDomLowering()
  testNativeLowering()
  testErrors()
  testCache()
  await testWebBuild()
  await testDevServer()
  await testNativeEmbedding()
  await testCompileError()
  console.log('Lottie Vite plugin: rewrite, errors, cache, web build, dev server, native embedding and compile errors')
} finally {
  fs.rmSync(scratch, { recursive: true, force: true })
}

function writeApp() {
  fs.mkdirSync(path.join(appDir, 'animations'), { recursive: true })
  fs.mkdirSync(path.join(appDir, 'components'), { recursive: true })
  fs.mkdirSync(path.join(appDir, 'public'), { recursive: true })
  fs.writeFileSync(path.join(appDir, 'package.json'), '{ "name": "lottie-app", "type": "module" }\n')
  fs.copyFileSync(path.join(fixtures, 'heart.json'), path.join(appDir, 'animations/heart.json'))
  fs.copyFileSync(path.join(fixtures, 'check.json'), path.join(appDir, 'public/check.json'))
  fs.writeFileSync(appFile, APP)
}

function testRewrite() {
  const code = rewriteLottieSources(APP, appFile)
  assert.match(code, /import heart from "\.\.\/animations\/heart\.json\?lottie"/)
  assert.match(code, /import _geaLottie from "\.\.\/public\/check\.json\?lottie"/)
  assert.match(code, /<gea-lottie src=\{_geaLottie\} \/>/, 'the web build lowers <Lottie> to <gea-lottie>')
  assert.match(code, /^import "@geastack\/core\/runtime\/lottie-web";/, 'and imports the element')
  assert.doesNotMatch(code, /import \{ Lottie \}/, 'the Lottie import is gone')
  assert.equal(rewriteLottieSources(code, appFile), code, 'the rewrite is idempotent')

  const unrelated = "import data from './data.json'\nexport const x = data.a\n"
  assert.equal(rewriteLottieSources(unrelated, appFile), unrelated, 'other JSON imports are untouched')

  // The same import also read as data keeps its JSON; `src` gets its own `?lottie` import.
  const shared = rewriteLottieSources(
    "import { Lottie } from '@geastack/core'\nimport heart from '../animations/heart.json'\nexport const fps = heart.fr\nexport const a = <Lottie src={heart} />\n",
    appFile
  )
  assert.match(shared, /import heart from '\.\.\/animations\/heart\.json'/)
  assert.match(shared, /import _geaLottie from "\.\.\/animations\/heart\.json\?lottie"/)
  assert.match(shared, /<gea-lottie src=\{_geaLottie\} \/>/)
  assert.match(shared, /fps = heart\.fr/)
  assert.equal(rewriteLottieSources(shared, appFile), shared, 'the shared rewrite is idempotent')
}

// The simulator's DOM build: no Vite plugin, so the program is written in place.
function testDomLowering() {
  const code = rewriteLottieSources(APP, appFile, { target: 'dom', cacheDir: path.join(scratch, 'dom-cache') })
  assert.match(code, /^import "@geastack\/core\/runtime\/lottie-web";/)
  assert.doesNotMatch(code, /\?lottie/, 'no ?lottie import is left for a plugin to load')
  const urls = [...code.matchAll(/const (\w+) = "data:application\/octet-stream;base64,([^"]+)"/g)]
  assert.equal(urls.length, 2)
  const programs = Object.fromEntries(urls.map(([, name, data]) => [name, Buffer.from(data, 'base64')]))
  assert.ok(programs.heart.equals(golden('heart')) && programs._geaLottie.equals(golden('check')), 'the data URLs carry the programs')
  assert.match(code, /<gea-lottie src=\{heart\} loop \/>/)

  const compat = transformGeaEmbeddedCompatSource(APP, appFile)
  assert.match(compat, /<gea-lottie src=\{heart\}/, 'the DOM compat transform lowers <Lottie>')
}

function testNativeLowering() {
  const lower = (element, extra = '') =>
    rewriteLottieSources(
      `import { Lottie, mount } from '@geastack/core'\nimport h from './a.json?lottie'\nexport const a = ${element}\n${extra}`,
      appFile,
      { target: 'native' }
    )
  const cases = [
    ['<Lottie src={h} lottieRef={this.x} />', '<lottie src={h} ref={this.x} />'],
    ['<Lottie src={h} segment={[0, 10]} />', '<lottie src={h} segment-from={0} segment-to={10} />'],
    ['<Lottie src={h} segment={s} />', '<lottie src={h} segment-from={s[0]} segment-to={s[1]} />'],
    [
      '<Lottie src={h} subscriptions={{ complete: f, frame: g, loopCompleted: l }} />',
      '<lottie src={h} oncomplete={f} onframe={g} onloopcompleted={l} />'
    ],
    [
      '<Lottie src={h} subscriptions={{ marker: m, error: (e) => log(e) }} />',
      '<lottie src={h} onmarker={(event) => m(event.detail)} onerror={(event) => ((e) => log(e))(event.detail)} />'
    ],
    [
      '<Lottie src={h} subscriptions={subs} />',
      '<lottie src={h} onready={subs.ready} onerror={(event) => subs.error?.(event.detail)} oncomplete={subs.complete} ' +
        'onloopcompleted={subs.loopCompleted} onframe={subs.frame} onplay={subs.play} onpause={subs.pause} onstop={subs.stop} ' +
        'onmarker={(event) => subs.marker?.(event.detail)} />'
    ],
    [
      '<Lottie src={h} autoplay loop speed={2} direction={-1} class="anim" style={st} data-id="x"></Lottie>',
      '<lottie src={h} autoplay loop speed={2} direction={-1} class="anim" style={st} data-id="x"></lottie>'
    ]
  ]
  for (const [element, expected] of cases) {
    const code = lower(element)
    assert.ok(code.includes(expected), `${element}\n=> ${code}`)
    assert.match(code, /import \{ mount \} from '@geastack\/core'/, 'Lottie is dropped from the import')
  }

  assert.match(lower('<Lottie src={h} />', 'export const L = Lottie\n'), /import \{ Lottie, mount \}/, 'a still-used Lottie import stays')
  // Staged native sources get the program's URL in place of the import, which
  // Vite would otherwise tree-shake before its load() runs.
  const assetDir = path.join(scratch, 'staged-lottie')
  const staged = rewriteLottieSources(APP, appFile, { target: 'native', assetDir, cacheDir: path.join(scratch, 'staged-cache') })
  assert.match(staged, /const heart = "gea-asset:\/\/sha256\/[0-9a-f]{64}\/heart-[0-9a-f]{16}\.bin"/)
  assert.doesNotMatch(staged, /\?lottie/)
  assert.deepEqual(fs.readdirSync(assetDir).map((f) => f.replace(/-[0-9a-f]{16}/, '')), ['check.bin', 'heart.bin'])

  assert.doesNotMatch(staged, /lottie-web/, 'native never imports the DOM element')
  const web = rewriteLottieSources(APP, appFile, { target: 'web' })
  assert.match(web, /<gea-lottie src=\{heart\} loop \/>/, 'the web target lowers to <gea-lottie>')
}

function testErrors() {
  const cases = [
    ['<Lottie src={url} />', 31, /`src` must be a default import of a \.json file or a string path to one/],
    ['<Lottie src={data.heart} />', 31, /`src` must be a default import/],
    ['<Lottie src="https://example.com/a.json" />', 30, /is a runtime URL/],
    ['<Lottie src="missing.json" />', 30, /"missing\.json" was not found in .+ or its public\/ folder/],
    ['<Lottie src="heart.png" />', 30, /must name a \.json file/],
    ['<Lottie animationData={url} />', 26, /`animationData` is not supported; use `src`/],
    ['<Lottie renderer="svg" />', 26, /`renderer` is not supported; remove it/],
    ['<Lottie rendererSettings={{}} />', 26, /`rendererSettings` is not supported; remove it/],
    ['<Lottie assetsPath="/img/" />', 26, /`assetsPath` is not supported; remove it/]
  ]
  for (const [element, column, message] of cases) {
    const code = `import { Lottie } from '@geastack/core'\nconst url = 'a.json'\nexport const a = ${element}\n`
    assert.throws(
      () => rewriteLottieSources(code, appFile),
      (error) => {
        assert.ok(error.message.startsWith(`${appFile}:3:${column}: <Lottie> `), error.message)
        assert.match(error.message, message)
        assert.match(error.message, /> 3 \| export const a = <Lottie/, 'the message carries a code frame')
        return true
      }
    )
  }
}

function testCache() {
  const cacheDir = path.join(scratch, 'cache')
  const heart = fs.realpathSync(path.join(appDir, 'animations/heart.json'))
  // A root reached through a symlink, like macOS's /tmp.
  const linkedRoot = path.join(scratch, 'linked-app')
  fs.symlinkSync(appDir, linkedRoot)
  assert.ok(compileLottieFile(heart, linkedRoot, cacheDir).equals(golden('heart')), 'compile output equals the golden')

  const [entry] = fs.readdirSync(cacheDir)
  fs.writeFileSync(path.join(cacheDir, entry), 'cached')
  assert.equal(compileLottieFile(heart, appDir, cacheDir).toString(), 'cached', 'a second compile reads the cache')
  fs.rmSync(cacheDir, { recursive: true, force: true })
}

async function buildApp(plugins, outDir) {
  return build({
    root: appDir,
    configFile: false,
    logLevel: 'silent',
    plugins,
    build: {
      outDir,
      emptyOutDir: true,
      minify: false,
      rollupOptions: {
        input: appFile,
        preserveEntrySignatures: 'strict',
        external: ['@geastack/core', /^@geastack\/core\//, /^react/],
        output: { entryFileNames: 'index.js' }
      }
    }
  })
}

async function testWebBuild() {
  const outDir = path.join(scratch, 'web-dist')
  await buildApp([geaLottieVitePlugin()], outDir)

  const bundle = fs.readFileSync(path.join(outDir, 'index.js'), 'utf8')
  for (const name of ['heart', 'check']) {
    const asset = fs.readdirSync(path.join(outDir, 'assets')).find((file) => file.startsWith(`${name}-`) && file.endsWith('.bin'))
    assert.ok(asset, `${name}.bin is emitted`)
    assert.ok(fs.readFileSync(path.join(outDir, 'assets', asset)).equals(golden(name)), `${name}.bin equals the golden`)
    assert.ok(bundle.includes(`assets/${asset}`), `the bundle exports the ${name}.bin URL`)
  }
}

async function testDevServer() {
  const stub = path.join(scratch, 'stub.js')
  fs.writeFileSync(stub, 'export const Lottie = 0, jsx = 0, jsxs = 0\n')
  const server = await createServer({
    root: appDir,
    configFile: false,
    logLevel: 'silent',
    plugins: [geaLottieVitePlugin()],
    resolve: { alias: [{ find: /^(@geastack\/core|@geastack\/core\/runtime\/lottie-web|react\/jsx-runtime)$/, replacement: stub }] },
    server: { middlewareMode: true, ws: false, watch: null },
    optimizeDeps: { noDiscovery: true }
  })
  try {
    const app = await server.transformRequest('/components/App.tsx')
    const url = app.code.match(/from ["']([^"']*heart\.json[^"']*)["']/)[1]
    const module = await server.transformRequest(url)
    assert.ok(module.code.includes(`data:application/octet-stream;base64,${golden('heart').toString('base64')}`), 'dev serves a data URL')
  } finally {
    await server.close()
  }
}

async function testNativeEmbedding() {
  const assetDir = path.join(scratch, 'native-lottie')
  const graphDir = path.join(scratch, 'native-graph')
  await buildApp(
    [geaLottieVitePlugin({ target: 'native', assetDir }), ...geaModuleGraphPlugins({ outDir: graphDir })],
    path.join(scratch, 'native-dist')
  )

  const graph = JSON.parse(fs.readFileSync(path.join(graphDir, 'gea-module-graph.json'), 'utf8'))
  const lottieModule = graph.modules.find((module) => module.id.endsWith('heart.json.gealottie.js'))
  assert.ok(lottieModule, 'the module graph carries the Lottie module')
  const snapshot = fs.readFileSync(path.join(graphDir, lottieModule.originalSource), 'utf8')
  const url = JSON.parse(snapshot.match(/^export default (".*")$/m)[1])
  const sha = createHash('sha256').update(golden('heart')).digest('hex')
  assert.match(url, new RegExp(`^gea-asset://sha256/${sha}/heart-[0-9a-f]{16}\\.bin$`))
  const app = graph.modules.find((module) => module.id.endsWith('App.tsx'))
  assert.ok(
    app.imports.some((imported) => imported.resolvedId === lottieModule.id),
    'App.tsx imports resolve to the Lottie module'
  )

  const outCpp = path.join(scratch, 'assets.cpp')
  execFileSync(
    process.execPath,
    [path.join(core, 'scripts/generate-gea-embedded-assets.mjs'), '--app-dir', appDir, '--out-cpp', outCpp, '--lottie-dir', assetDir],
    { stdio: 'pipe' }
  )
  const cpp = fs.readFileSync(outCpp, 'utf8')
  const binName = url.split('/').pop()
  const symbol = `gea_asset_lottie_${binName.replace(/[^A-Za-z0-9]/g, '_')}`
  const bytes = cpp
    .match(new RegExp(`${symbol}\\[\\] = \\{([^}]*)\\}`))[1]
    .split(',')
    .map(Number)
  assert.ok(Buffer.from(bytes).equals(golden('heart')), 'the embedded symbol holds the program bytes')
  assert.ok(cpp.includes(`std::strcmp(path, ${JSON.stringify(url)})`), 'the lookup resolves the exported URL')
  assert.ok(cpp.includes(`*data = ${symbol};`), 'the lookup returns the program symbol')
}

async function testCompileError() {
  // seek(name) matches whole names: one that does not fit the record is refused, not cut short.
  const longMarker = JSON.parse(fs.readFileSync(path.join(fixtures, 'heart.json'), 'utf8'))
  longMarker.markers[0].cm = 'a-marker-name-of-thirty-bytes'
  const longFile = path.join(appDir, 'animations/long-marker.json')
  fs.writeFileSync(longFile, JSON.stringify(longMarker))
  assert.throws(() => compileLottieFile(longFile, appDir, path.join(scratch, 'long-cache')), /marker "a-marker-name-of-thirty-bytes" is longer than 27 bytes/)

  const bad = JSON.parse(fs.readFileSync(path.join(fixtures, 'heart.json'), 'utf8'))
  bad.layers[0] = { ...bad.layers[0], ty: 5, nm: 'Caption' }
  fs.writeFileSync(path.join(appDir, 'animations/heart.json'), JSON.stringify(bad))
  await assert.rejects(
    buildApp([geaLottieVitePlugin()], path.join(scratch, 'bad-dist')),
    /animations\/heart\.json: layer "Caption" is a text layer/
  )
}
