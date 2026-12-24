import assert from 'node:assert/strict'
import crypto from 'node:crypto'
import fs from 'node:fs'
import path from 'node:path'
import { spawnSync } from 'node:child_process'
import { fileURLToPath } from 'node:url'
import { build } from 'vite'

import { geaAppleNativeModuleAliases, geaModuleGraphPlugins, geaNativeThreePlugin } from '../scripts/gea-vite-module-graph-plugin.mjs'

const packageDir = path.dirname(fileURLToPath(new URL('../package.json', import.meta.url)))
const repoRoot = path.resolve(packageDir, '../..')
// The same gitignored build directory every other test here writes to. It used
// to be a `.scratch/` of its own at the repo root -- a second place for
// throwaway output, invented by this one file.
const scratchRoot = path.join(packageDir, 'test/.build', 'gea-vite-module-graph-' + process.pid)
const processTmpDir = path.join(scratchRoot, 'tmp')

fs.rmSync(scratchRoot, { recursive: true, force: true })
fs.mkdirSync(processTmpDir, { recursive: true })

try {
  await testStaticAssetGraph()
  await testEntryReachableGraph()
  await testAppleNativeAliasGraph()
  await testGeaRootNativeWebGLAliasGraph()
  testStagedCssUrlFiles()
  testPackageFontBuild()
  testStagedPackageFontBuild()
} finally {
  fs.rmSync(scratchRoot, { recursive: true, force: true })
}

async function testEntryReachableGraph() {
  const appDir = path.join(scratchRoot, 'entry-reachable-app')
  const graphDir = path.join(scratchRoot, 'entry-reachable-graph')
  fs.mkdirSync(appDir, { recursive: true })
  const entryPath = path.join(appDir, 'index.js')
  const directPath = path.join(appDir, 'direct.js')
  const virtualDependencyPath = path.join(appDir, 'virtual-dependency.js')
  fs.writeFileSync(entryPath, "import { direct } from './direct.js'\nimport { virtualValue } from 'virtual:test-runtime'\nexport const result = direct + virtualValue\n")
  fs.writeFileSync(directPath, 'export const direct = 1\n')
  fs.writeFileSync(virtualDependencyPath, 'export const virtualValue = 2\n')

  const virtualRuntimePlugin = {
    name: 'test-virtual-runtime',
    resolveId(id) {
      if (id === 'virtual:test-runtime') return '\0virtual:test-runtime'
    },
    load(id) {
      if (id === '\0virtual:test-runtime') {
        return `export { virtualValue } from ${JSON.stringify(virtualDependencyPath)}\n`
      }
    },
  }

  await build({
    root: appDir,
    configFile: false,
    logLevel: 'silent',
    plugins: [virtualRuntimePlugin, ...geaModuleGraphPlugins({ outDir: graphDir, entryReachableOnly: true })],
    build: {
      lib: { entry: entryPath, formats: ['es'], fileName: () => 'index.js' },
      outDir: path.join(scratchRoot, 'entry-reachable-dist'),
      emptyOutDir: true,
      minify: false,
    },
  })

  const graph = JSON.parse(fs.readFileSync(path.join(graphDir, 'gea-module-graph.json'), 'utf8'))
  const ids = graph.modules.map((module) => module.id)
  assert.ok(ids.includes(fs.realpathSync(entryPath)))
  assert.ok(ids.includes(fs.realpathSync(directPath)), 'normal entry dependency must remain compiler-visible')
  assert.ok(!ids.includes(fs.realpathSync(virtualDependencyPath)), 'hybrid bundle owns dependencies behind virtual modules')
}

async function testStaticAssetGraph() {
  const appDir = path.join(scratchRoot, 'asset-app')
  const soundsDir = path.join(appDir, 'sounds')
  const fontsDir = path.join(appDir, 'fonts')
  const imagesDir = path.join(appDir, 'images')
  fs.mkdirSync(soundsDir, { recursive: true })
  fs.mkdirSync(fontsDir, { recursive: true })
  fs.mkdirSync(imagesDir, { recursive: true })

  const audioPath = path.join(soundsDir, 'coin chime.mp3')
  const fontPath = path.join(fontsDir, 'playfair.woff')
  const audioContents = Buffer.from([0x49, 0x44, 0x33, 0x04, 0x00, 0x00, 0x01])
  // A binary-looking wOFF header guards against feeding assets to the JS parser.
  const fontContents = Buffer.from([0x77, 0x4f, 0x46, 0x46, 0x00, 0x01, 0x00, 0x00, 0xff])
  fs.writeFileSync(audioPath, audioContents)
  fs.writeFileSync(fontPath, fontContents)
  fs.writeFileSync(path.join(imagesDir, 'background.png'), Buffer.from([0x89, 0x50, 0x4e, 0x47]))
  fs.writeFileSync(path.join(appDir, 'style.css'), "body { background-image: url('./images/background.png'); }\n")
  fs.writeFileSync(
    path.join(appDir, 'index.js'),
    [
      "import coinUrl from './sounds/coin chime.mp3'",
      "import fontUrl from './fonts/playfair.woff'",
      "import './style.css'",
      'export { coinUrl, fontUrl }',
      '',
    ].join('\n'),
  )

  const first = await buildAssetGraph(appDir, 'first')
  const second = await buildAssetGraph(appDir, 'second')
  assert.deepEqual(stableGraphProjection(first), stableGraphProjection(second))
  assert.equal(first.assetCount, 2)
  assert.equal(first.assets.length, 2)
  assert.deepEqual(
    first.assets.map((asset) => asset.moduleId),
    [...first.assets.map((asset) => asset.moduleId)].sort(),
  )

  for (const [inputPath, contents] of [
    [audioPath, audioContents],
    [fontPath, fontContents],
  ]) {
    const source = fs.realpathSync(inputPath)
    const expectedSha256 = crypto.createHash('sha256').update(contents).digest('hex')
    const asset = first.assets.find((item) => item.source === source)
    assert.ok(asset, 'module graph should describe ' + source)
    assert.equal(asset.relativeFile, path.relative(appDir, source))
    assert.equal(asset.bytes, contents.length)
    assert.equal(asset.sha256, expectedSha256)
    assert.equal(asset.url, 'gea-asset://sha256/' + expectedSha256 + '/' + encodeURIComponent(path.basename(source)))

    const module = first.modules.find((item) => item.id === asset.moduleId)
    assert.ok(module, 'synthetic module should be present for ' + source)
    assert.equal(module.file, source + '.geaassetmodule.js')
    assert.equal(module.assetSource, source)
    assert.equal(module.assetSha256, expectedSha256)
    assert.equal(module.assetUrl, asset.url)
    assert.equal(fs.readFileSync(path.join(scratchRoot, 'first-graph', module.originalSource), 'utf8').trim(), 'export default ' + JSON.stringify(asset.url))
  }

  const entryPath = fs.realpathSync(path.join(appDir, 'index.js'))
  const entry = first.modules.find((item) => item.file === entryPath)
  assert.ok(entry, 'entry module should be captured')
  const assetImports = entry.imports.filter((item) => /\.(?:mp3|woff)$/.test(item.specifier))
  assert.equal(assetImports.length, 2)
  assert.ok(
    assetImports.every((item) => item.tracked),
    'plain assets should resolve to tracked JS modules',
  )
  assert.ok(assetImports.every((item) => item.resolvedId.endsWith('.geaassetmodule.js')))
  assert.equal(first.assetCount, 2, 'CSS url() assets must retain Vite CSS semantics')

  // Native firmware must recognize the same content-addressed URL that
  // Vite places in imported asset modules, not only the source-relative path.
  const embeddedFont = path.join(appDir, 'lookup.ttf')
  fs.writeFileSync(embeddedFont, fontContents)
  const embeddedCpp = path.join(scratchRoot, 'embedded-assets.cpp')
  // A file outside the app with the same bytes: found by its own name, emitted once.
  const outside = path.join(scratchRoot, 'lookup.ttf')
  fs.copyFileSync(embeddedFont, outside)
  const graphPath = path.join(scratchRoot, 'outside-graph.json')
  writeJson(graphPath, { assets: [{ source: outside }] })
  const generate = spawnSync(process.execPath, [path.join(packageDir, 'scripts/generate-gea-embedded-assets.mjs'), '--app-dir', appDir, '--out-cpp', embeddedCpp, '--module-graph', graphPath], { encoding: 'utf8' })
  assert.equal(generate.status, 0, generate.stderr)
  const embeddedUrl = 'gea-asset://sha256/' + crypto.createHash('sha256').update(fontContents).digest('hex') + '/lookup.ttf'
  assert.ok(fs.readFileSync(embeddedCpp, 'utf8').includes(JSON.stringify(embeddedUrl)), 'firmware lookup must include the module graph asset identity')
  const generated = fs.readFileSync(embeddedCpp, 'utf8')
  assert.ok(generated.includes(JSON.stringify(embeddedUrl.slice('gea-asset://'.length))), 'the outside file keeps its own lookup name')
  assert.doesNotMatch(generated, /gea_asset_sha256_\w+_lookup_ttf/, 'its bytes are not emitted a second time')

  const compilerCli = path.join(packageDir, 'node_modules', '@geastack', 'compiler', 'dist', 'cli.js')
  const compile = spawnSync(
    process.execPath,
    [
      compilerCli,
      'compile-module-graph',
      path.join(scratchRoot, 'first-graph', 'gea-module-graph.json'),
      '--out-dir',
      path.join(scratchRoot, 'asset-native'),
    ],
    {
      encoding: 'utf8',
      env: {
        // The Gea host's declarations come from this repo's packages, not
        // from an @geastack/core installed next to the compiler.
        GEA_CORE_DIR: packageDir,
        GEA_HOST_DIR: path.join(repoRoot, 'packages/host'),
        ...process.env,
        GEA_THREE_AUDIO_MUTED: '1',
        TMPDIR: processTmpDir,
      },
    },
  )
  assert.equal(compile.status, 0, compile.stderr)
  assert.doesNotMatch(compile.stderr, /undeclared __gea_global_/, 'asset bindings must be compiler-visible modules')
}

async function buildAssetGraph(appDir, name) {
  const graphDir = path.join(scratchRoot, name + '-graph')
  await build({
    root: appDir,
    configFile: false,
    logLevel: 'silent',
    plugins: geaModuleGraphPlugins({ outDir: graphDir }),
    build: {
      lib: {
        entry: path.join(appDir, 'index.js'),
        formats: ['es'],
        fileName: () => 'index.js',
        cssFileName: 'index',
      },
      outDir: path.join(scratchRoot, name + '-dist'),
      emptyOutDir: true,
      minify: false,
    },
  })
  return JSON.parse(fs.readFileSync(path.join(graphDir, 'gea-module-graph.json'), 'utf8'))
}

async function testAppleNativeAliasGraph() {
  const appDir = path.join(scratchRoot, 'alias-app')
  const nodeModulesDir = path.join(appDir, 'node_modules')
  const sharedConfigDir = path.join(scratchRoot, 'shared-vite-config')
  const sharedNodeModulesDir = path.join(sharedConfigDir, 'node_modules')

  writeJson(path.join(appDir, 'package.json'), { private: true, type: 'module' })
  const threeDir = writeMockThreePackage(nodeModulesDir, 'app')
  const browserTroikaDir = writeMockBrowserTroikaPackage(nodeModulesDir)
  const nativeTroikaDir = writeMockNativeTroikaPackage(nodeModulesDir, 'app')
  writeMockThreeRenderer(threeDir)
  writeMockNativeThreeModules(nativeTroikaDir)

  // The Vite config deliberately lives outside the app and has a complete,
  // conflicting package tree. Native identity must still come from appDir.
  writeJson(path.join(sharedConfigDir, 'package.json'), { private: true, type: 'module' })
  const sharedThreeDir = writeMockThreePackage(sharedNodeModulesDir, 'shared-config')
  const sharedNativeTroikaDir = writeMockNativeTroikaPackage(sharedNodeModulesDir, 'shared-config')

  const entryPath = path.join(appDir, 'index.js')
  fs.writeFileSync(
    entryPath,
    [
      "import { Marker } from 'three/src/Marker.js'",
      "import { Text } from 'troika-three-text'",
      "export { rendererSources } from 'three/src/renderers/WebGLRenderer.js'",
      'export const direct = new Marker()',
      'export const text = new Text()',
      '',
    ].join('\n'),
  )
  const viteConfigPath = path.join(sharedConfigDir, 'vite.config.mjs')
  writeViteConfig(viteConfigPath, entryPath)

  // A copy of three under another name or in a folder of the app is replaced
  // too, but not a folder that only has files of the same names.
  const nativeThree = geaNativeThreePlugin({
    threeSrcDir: path.join(fs.realpathSync(threeDir), 'src'),
    threeUtilsModule: '/native/utils.js', threeWebGLAnimationModule: '/native/animation.js', threeWebXRManagerModule: '/native/xr.js',
  })
  for (const [folder, native] of [['three-copies/node_modules/super-three/src', true], ['three-copies/vendor/three', true], ['three-copies/own', false]]) {
    const src = path.join(scratchRoot, folder)
    fs.cpSync(path.join(threeDir, 'src'), src, { recursive: true })
    if (!native) fs.rmSync(path.join(src, 'Three.js'))
    const renderer = path.join(src, 'renderers', 'WebGLRenderer.js')
    for (const [specifier, module] of [['../utils.js', '/native/utils.js'], ['./webgl/WebGLAnimation.js', '/native/animation.js'], ['./webxr/WebXRManager.js', '/native/xr.js']])
      assert.equal(nativeThree.resolveId.handler(specifier, renderer), native ? module : null, `${folder} ${specifier}`)
  }

  const browserGraphDir = path.join(scratchRoot, 'browser-alias-graph')
  await build({
    root: appDir,
    configFile: false,
    logLevel: 'silent',
    plugins: geaModuleGraphPlugins({ outDir: browserGraphDir }),
    build: {
      lib: { entry: entryPath, formats: ['es'], fileName: () => 'index.js' },
      outDir: path.join(scratchRoot, 'browser-alias-dist'),
      emptyOutDir: true,
      minify: false,
    },
  })
  const browserGraph = JSON.parse(fs.readFileSync(path.join(browserGraphDir, 'gea-module-graph.json'), 'utf8'))
  assert.ok(
    browserGraph.modules.some((module) => module.id === path.join(threeDir, 'build', 'three.module.js')),
    'control graph should contain the browser Three bundle',
  )

  assert.throws(
    () => geaAppleNativeModuleAliases({ troikaThreeTextModule: '@geastack/native-webgl-angle/troika-three-text' }),
    /must be an absolute module resolved from the application package boundary/,
  )
  assert.throws(
    () => geaAppleNativeModuleAliases({ threeWebXRManagerModule: '@geastack/native-webgl-angle/nativeWebXRManager' }),
    /must be an absolute module resolved from the application package boundary/,
  )
  assert.throws(
    () => geaAppleNativeModuleAliases({ threeWebGLAnimationModule: '@geastack/native-webgl-angle/nativeWebGLAnimation' }),
    /must be an absolute module resolved from the application package boundary/,
  )
  assert.throws(
    () => geaAppleNativeModuleAliases({ threeUtilsModule: '@geastack/native-webgl-angle/nativeThreeUtils' }),
    /must be an absolute module resolved from the application package boundary/,
  )
  const noTroikaAliases = geaAppleNativeModuleAliases({ threeSrcDir: path.join(threeDir, 'src') })
  assert.equal(noTroikaAliases.length, 1, 'no bare-specifier Troika fallback may be emitted')
  assert.ok(!noTroikaAliases.some((alias) => alias.find.test('troika-three-text')))

  const nativeTroikaModule = path.join(nativeTroikaDir, 'troika-three-text.js')
  const nativeWebXRManagerModule = path.join(nativeTroikaDir, 'nativeWebXRManager.js')
  const nativeWebGLAnimationModule = path.join(nativeTroikaDir, 'nativeWebGLAnimation.js')
  const nativeThreeUtilsModule = path.join(nativeTroikaDir, 'nativeThreeUtils.js')
  const aliases = geaAppleNativeModuleAliases({
    threeSrcDir: path.join(threeDir, 'src'),
    threeUtilsModule: nativeThreeUtilsModule,
    threeWebGLAnimationModule: nativeWebGLAnimationModule,
    threeWebXRManagerModule: nativeWebXRManagerModule,
    troikaThreeTextModule: nativeTroikaModule,
  })
  assert.equal(aliases.length, 5)
  assert.equal('./webgl/WebGLAnimation.js'.replace(aliases[0].find, aliases[0].replacement), nativeWebGLAnimationModule)
  assert.equal(aliases[1].replacement, nativeWebXRManagerModule)
  assert.equal('./webxr/WebXRManager.js'.replace(aliases[1].find, aliases[1].replacement), nativeWebXRManagerModule)
  assert.equal('../../utils.js'.replace(aliases[2].find, aliases[2].replacement), nativeThreeUtilsModule)
  assert.equal(aliases[3].replacement, nativeTroikaModule)
  assert.equal('three/src/Marker.js'.replace(aliases[4].find, aliases[4].replacement), path.join(threeDir, 'src', 'Marker.js'))

  const dummyTool = path.join(scratchRoot, 'existing-tool.mjs')
  fs.writeFileSync(dummyTool, 'export default {}\n')
  const nativeOutDir = path.join(scratchRoot, 'native-alias-pipeline')
  const buildScript = path.join(packageDir, 'scripts', 'build-gea-vite-geatsc.mjs')
  const viteBin = path.join(packageDir, 'node_modules', 'vite', 'bin', 'vite.js')
  const nativeBuild = runNativeModuleGraphBuild({ buildScript, appDir, outDir: nativeOutDir, viteConfigPath, viteBin, dummyTool })
  assert.equal(nativeBuild.status, 0, nativeBuild.stderr)

  const generatedConfig = fs.readFileSync(path.join(nativeOutDir, 'gea-apple-native.vite.config.mjs'), 'utf8')
  assert.match(generatedConfig, /geaAppleNativeModuleAliases/)
  assert.ok(generatedConfig.includes(JSON.stringify(path.join(threeDir, 'src'))))
  assert.ok(generatedConfig.includes(JSON.stringify(nativeTroikaModule)))
  assert.ok(!generatedConfig.includes(sharedThreeDir))
  assert.ok(!generatedConfig.includes(sharedNativeTroikaDir))
  assert.doesNotMatch(generatedConfig, /createRequire/, 'generated config must contain frozen app-resolved identities')
  const nativeGraphPath = path.join(nativeOutDir, 'module-graph', 'gea-module-graph.json')
  const nativeGraph = JSON.parse(fs.readFileSync(nativeGraphPath, 'utf8'))
  const nativeIds = nativeGraph.modules.map((module) => module.id)
  assert.ok(nativeIds.includes(nativeTroikaModule))
  for (const module of [nativeWebGLAnimationModule, nativeWebXRManagerModule, nativeThreeUtilsModule]) assert.ok(nativeIds.includes(module), module)
  assert.ok(nativeIds.includes(path.join(threeDir, 'src', 'Marker.js')))
  assert.ok(!nativeIds.includes(path.join(browserTroikaDir, 'index.js')))
  assert.ok(!nativeIds.some((id) => id.startsWith(sharedThreeDir + path.sep)))
  assert.ok(!nativeIds.some((id) => id.startsWith(sharedNativeTroikaDir + path.sep)))
  assert.ok(!nativeIds.some((id) => id.includes(path.join('three', 'build') + path.sep)))
  assert.equal(nativeIds.filter((id) => id.endsWith(path.join('three', 'src', 'Marker.js'))).length, 1)

  const entry = nativeGraph.modules.find((module) => module.file === fs.realpathSync(entryPath))
  assert.ok(entry, 'native graph should contain the app entry')
  assert.equal(entry.imports.find((item) => item.specifier === 'troika-three-text')?.resolvedId, nativeTroikaModule)

  const missingNativeAppDir = path.join(scratchRoot, 'missing-native-alias-app')
  const missingNodeModulesDir = path.join(missingNativeAppDir, 'node_modules')
  writeJson(path.join(missingNativeAppDir, 'package.json'), { private: true, type: 'module' })
  writeMockThreePackage(missingNodeModulesDir, 'missing-native-app')
  writeMockBrowserTroikaPackage(missingNodeModulesDir)
  // Node resolution climbs through every ancestor node_modules, so a checkout laid
  // out under a directory that installs @geastack/native-webgl-angle would silently
  // satisfy the lookup. Pin the application boundary: its own scope answers first,
  // and exports nothing, so the native subpath is unresolvable from here wherever
  // the checkout lives.
  const boundaryDir = path.join(missingNodeModulesDir, '@geastack', 'native-webgl-angle')
  fs.mkdirSync(boundaryDir, { recursive: true })
  writeJson(path.join(boundaryDir, 'package.json'), { name: '@geastack/native-webgl-angle', version: '0.0.0', exports: {} })
  const missingEntryPath = path.join(missingNativeAppDir, 'index.js')
  fs.writeFileSync(missingEntryPath, "import { Text } from 'troika-three-text'\nexport const text = new Text()\n")
  const missingViteConfigPath = path.join(sharedConfigDir, 'missing-native.vite.config.mjs')
  writeViteConfig(missingViteConfigPath, missingEntryPath)
  const missingBuild = runNativeModuleGraphBuild({
    buildScript,
    appDir: missingNativeAppDir,
    outDir: path.join(scratchRoot, 'missing-native-alias-pipeline'),
    viteConfigPath: missingViteConfigPath,
    viteBin,
    dummyTool,
  })
  assert.notEqual(missingBuild.status, 0, 'an app with browser Troika but no native package must fail')
  assert.match(missingBuild.stderr, /could not resolve "@geastack\/native-webgl-angle\/troika-three-text" from the same application package boundary/)
  assert.ok(missingBuild.stderr.includes(path.join(missingNativeAppDir, 'package.json')))
}

// An app that mounts a gea root (the staged build, which writes its own Vite
// config) and draws through @geastack/native-webgl-angle must compile three.js
// against the package's native modules, as an apple-native app does. Without
// them the graph keeps three's browser-only WebGLAnimation and utils.
async function testGeaRootNativeWebGLAliasGraph() {
  const dummyTool = path.join(scratchRoot, 'existing-root-tool.mjs')
  fs.writeFileSync(dummyTool, 'export default {}\n')
  const buildScript = path.join(packageDir, 'scripts', 'build-gea-vite-geatsc.mjs')
  const viteBin = path.join(packageDir, 'node_modules', 'vite', 'bin', 'vite.js')
  const run = (appDir, outDir, more = []) => spawnSync(
    process.execPath,
    [
      buildScript, '--app-dir', appDir, '--out-dir', outDir, '--entry', 'index.js', ...more,
      '--vite-bin', viteBin, '--geatsc-bin', dummyTool, '--geatsc-gea-plugin', dummyTool,
      '--gea-embedded-compat', '--no-apple-native', '--module-graph-only',
    ],
    { encoding: 'utf8', env: { ...process.env, TMPDIR: processTmpDir } },
  )
  // `files` are by path from the app's folder; the packages are installed above
  // it, where a folder beside the app finds them too.
  const writeApp = (name, files, gea) => {
    const appDir = path.join(scratchRoot, name, 'app')
    const nodeModulesDir = path.join(scratchRoot, name, 'node_modules')
    writeJson(path.join(appDir, 'package.json'), { private: true, type: 'module', ...(gea ? { gea } : {}) })
    const threeDir = writeMockThreePackage(nodeModulesDir, name)
    writeMockThreeRenderer(threeDir)
    const nativeDir = path.join(nodeModulesDir, '@geastack', 'native-webgl-angle')
    fs.mkdirSync(nativeDir, { recursive: true })
    writeJson(path.join(nativeDir, 'package.json'), {
      name: '@geastack/native-webgl-angle',
      version: '1.0.0-' + name,
      type: 'module',
      exports: {
        './nativeWebGL': './nativeWebGL.js',
        './nativeWebGLAnimation': './nativeWebGLAnimation.js',
        './nativeThreeUtils': './nativeThreeUtils.js',
        './nativeWebXRManager': './nativeWebXRManager.js',
      },
    })
    fs.writeFileSync(path.join(nativeDir, 'nativeWebGL.js'), "export const canvasSource = 'native'\n")
    writeMockNativeThreeModules(nativeDir)
    const portDir = path.join(nodeModulesDir, '@geastack', 'gea-threejs')
    fs.mkdirSync(path.join(portDir, 'src', 'renderers'), { recursive: true })
    writeJson(path.join(portDir, 'package.json'), { name: '@geastack/gea-threejs', version: '1.0.0', type: 'module' })
    fs.writeFileSync(path.join(portDir, 'src', 'renderers', 'WebGLRenderer.ts'), "export const rendererSources = ['port']\n")
    for (const [file, source] of Object.entries(files)) {
      fs.mkdirSync(path.dirname(path.join(appDir, file)), { recursive: true })
      fs.writeFileSync(path.join(appDir, file), source)
    }
    return { portDir: fs.realpathSync(portDir), appDir, threeDir: fs.realpathSync(threeDir), nativeDir: fs.realpathSync(nativeDir) }
  }
  const graphIds = (outDir) => JSON.parse(fs.readFileSync(path.join(outDir, 'module-graph', 'gea-module-graph.json'), 'utf8'))
    .modules.map((module) => module.id)

  const plainSource = "import { rendererSources } from 'three/src/renderers/WebGLRenderer.js'\nexport const sources = rendererSources\n"
  const sceneSource = "import { rendererSources } from 'three/src/renderers/WebGLRenderer.js'\nimport { canvasSource } from '@geastack/native-webgl-angle/nativeWebGL'\nexport const sources = [canvasSource, ...rendererSources]\n"
  const requiredSceneSource = "const { rendererSources } = require('three/src/renderers/WebGLRenderer.js')\nconst { canvasSource } = require('@geastack/native-webgl-angle/nativeWebGL')\nexports.sources = [canvasSource, ...rendererSources]\n"
  // The app has a utils.js of its own, imported just as three imports its one.
  const scene = writeApp('root-webgl-app', {
    'index.js': sceneSource + "export { label } from './ui/panel.js'\n",
    'utils.js': "export const utilsSource = 'app'\nexport const appOnly = 1\n",
    'ui/panel.js': "import { utilsSource, appOnly } from '../utils.js'\nexport const label = [utilsSource, appOnly]\n",
  })
  const sceneOut = path.join(scratchRoot, 'root-webgl-app', 'out')
  const sceneBuild = run(scene.appDir, sceneOut)
  assert.equal(sceneBuild.status, 0, sceneBuild.stderr)
  const sceneIds = graphIds(sceneOut)
  assert.ok(sceneIds.includes(path.join(scene.nativeDir, 'nativeWebGLAnimation.js')), 'a gea-root WebGL app compiles the native animation loop')
  assert.ok(sceneIds.includes(path.join(scene.nativeDir, 'nativeThreeUtils.js')), 'a gea-root WebGL app compiles the native three utils')
  assert.ok(sceneIds.includes(path.join(scene.nativeDir, 'nativeWebXRManager.js')), 'a gea-root WebGL app compiles the native XR manager')
  assert.ok(sceneIds.some((id) => id.endsWith(path.join('gea-embedded-compat-src', 'utils.js'))), "the app's own ../utils.js is not three's")

  // The import can be in a module the entry reaches: beside the app's folder, or
  // behind a dynamic import, or a worker's. One that names a type beside a value
  // counts, and so does one that names nothing. A scene that one module imports
  // for a type and another for its value counts too.
  const reached = {
    'root-shared-scene': { 'index.js': "export * from '../shared/scene.js'\n", '../shared/scene.js': sceneSource },
    'root-mixed-import': { 'index.js': "import './scene.ts'\n" + plainSource, 'scene.ts': "import { type NativeWebGLCanvas, canvasSource } from '@geastack/native-webgl-angle/nativeWebGL'\nexport const canvas: NativeWebGLCanvas = canvasSource\n" },
    'root-side-effect-import': { 'index.js': "import '@geastack/native-webgl-angle/nativeWebGL'\n" + plainSource },
    'root-type-and-value-scene': {
      'index.js': "import './types.ts'\nimport { sources } from './scene.ts'\nexport const all = sources\n",
      'types.ts': "import type { Scene } from './scene.ts'\nexport type Shown = Scene\n",
      'scene.ts': sceneSource + 'export type Scene = typeof sources\n',
    },
    'root-worker-scene': { 'index.js': plainSource + "new Worker(new URL('./worker.js', import.meta.url))\n", 'worker.js': sceneSource },
    'root-lazy-worker-scene': {
      'index.js': plainSource + "export const load = () => import('./renderer.js')\n",
      'renderer.js': "export const worker = new Worker(new URL('./worker.js', import.meta.url))\n",
      'worker.js': sceneSource,
    },
    'root-required-scene': { 'index.js': "export { sources } from './scene.cjs'\n", 'scene.cjs': requiredSceneSource },
    'root-import-equals-scene': { 'index.js': "import './scene.ts'\n" + plainSource, 'scene.ts': "import native = require('@geastack/native-webgl-angle/nativeWebGL')\nexport const canvas = native.canvasSource\n" },
    'root-lazy-scene': { 'index.js': "export const load = () => import('./scene.js')\n", 'scene.js': sceneSource },
  }
  for (const [name, files] of Object.entries(reached)) {
    const app = writeApp(name, files)
    const out = path.join(scratchRoot, name, 'out')
    const result = run(app.appDir, out)
    assert.equal(result.status, 0, result.stderr)
    assert.ok(graphIds(out).includes(path.join(app.nativeDir, 'nativeThreeUtils.js')), name)
  }

  // The import can be in an installed package that wraps the native one, or in
  // one that such a package wraps in turn. The native package is found where it
  // is installed, also when that is inside the wrapper.
  const wrapper = (name, dependency, source) => ({
    [`../node_modules/${name}/package.json`]: JSON.stringify({
      name, version: '1.0.0', type: 'module', exports: { '.': { types: './index.d.ts', import: './index.js' } }, dependencies: { [dependency]: '1.0.0' },
    }),
    [`../node_modules/${name}/index.js`]: "export * from './scene.js'\n",
    [`../node_modules/${name}/scene.js`]: source,
  })
  const commonJsWrapper = (name, source) => ({
    [`../node_modules/${name}/package.json`]: JSON.stringify({ name, version: '1.0.0', main: './index.js', dependencies: { '@geastack/native-webgl-angle': '1.0.0' } }),
    [`../node_modules/${name}/index.js`]: source,
  })
  const dualKit = (imported, required) => ({
    '../node_modules/dual-kit/package.json': JSON.stringify({
      name: 'dual-kit', version: '1.0.0', exports: { '.': { import: './index.mjs', require: './index.cjs' } }, dependencies: { '@geastack/native-webgl-angle': '1.0.0' },
    }),
    '../node_modules/dual-kit/index.mjs': imported,
    '../node_modules/dual-kit/index.cjs': required,
  })
  const nativeWrapper = wrapper('scene-kit', '@geastack/native-webgl-angle', sceneSource)
  const kitSource = "export { sources } from 'scene-kit'\n"
  const wrapped = {
    'root-wrapped-scene': { files: { ...nativeWrapper, 'index.js': kitSource } },
    'root-twice-wrapped-scene': { files: { ...nativeWrapper, ...wrapper('@scope/kit', 'scene-kit', kitSource), 'index.js': "export { sources } from '@scope/kit'\n" } },
    'root-required-wrapper': { files: {
      ...commonJsWrapper('scene-kit', "module.exports = require('./scene')\n"),
      '../node_modules/scene-kit/scene.js': requiredSceneSource,
      'index.js': kitSource,
    } },
    // The package exports a plain file for import and a native one for require().
    'root-require-condition': { files: {
      ...commonJsWrapper('scene-kit', "module.exports = require('dual-kit')\n"),
      ...dualKit(plainSource, requiredSceneSource),
      'index.js': kitSource,
    } },
    // Babel's scopes refuse the type and the value of one name, TypeScript not.
    'root-same-name-scene': { files: {
      ...nativeWrapper,
      '../node_modules/scene-kit/index.js': "export * from './scene.ts'\n",
      '../node_modules/scene-kit/scene.ts': "import { Scene } from './types.ts'\n" + sceneSource + 'export const Scene = 1\n',
      '../node_modules/scene-kit/types.ts': 'export interface Scene { name: string }\n',
      'index.js': kitSource,
    } },
    'root-nested-native-scene': { files: { ...nativeWrapper, 'index.js': kitSource }, nested: true },
    // The app's own module imports it, by an alias to where the wrapper has it.
    'root-nested-native-alias': {
      files: { ...nativeWrapper, 'index.js': plainSource + "export { canvasSource } from 'canvas-host'\n" }, nested: true,
      aliases: { 'canvas-host': '../node_modules/scene-kit/node_modules/@geastack/native-webgl-angle/nativeWebGL.js' },
    },
  }
  for (const [name, { files, aliases, nested }] of Object.entries(wrapped)) {
    const app = writeApp(name, files, aliases && { moduleAliases: aliases })
    let { nativeDir } = app
    if (nested) {
      nativeDir = path.join(fs.realpathSync(path.join(app.appDir, '../node_modules/scene-kit')), 'node_modules/@geastack/native-webgl-angle')
      fs.mkdirSync(path.dirname(nativeDir), { recursive: true })
      fs.renameSync(app.nativeDir, nativeDir)
    }
    const out = path.join(scratchRoot, name, 'out')
    const result = run(app.appDir, out)
    assert.equal(result.status, 0, result.stderr)
    assert.ok(graphIds(out).includes(path.join(nativeDir, 'nativeThreeUtils.js')), name)
  }

  // A package that depends on the native one, for a part the app does not
  // import, turns nothing on.
  const unusedWrapper = writeApp('root-unused-wrapper', {
    ...wrapper('scene-kit', '@geastack/native-webgl-angle', plainSource),
    '../node_modules/scene-kit/native.js': sceneSource,
    'index.js': kitSource,
  })
  const unusedOut = path.join(scratchRoot, 'root-unused-wrapper', 'out')
  const unusedBuild = run(unusedWrapper.appDir, unusedOut)
  assert.equal(unusedBuild.status, 0, unusedBuild.stderr)
  assert.ok(graphIds(unusedOut).includes(path.join(unusedWrapper.threeDir, 'src', 'utils.js')))

  // The build applies the app's `gea.moduleAliases` before anything else, so what
  // counts is the module an import ends at: an alias can bring the native package
  // in, also for an import in a package that does not depend on it, or keep it out.
  const nativeSpecifier = '@geastack/native-webgl-angle/nativeWebGL'
  const aliased = {
    'root-alias-to-scene': { native: true, aliases: { 'app-scene': 'scene.js' }, files: { 'index.js': "export * from 'app-scene'\n", 'scene.js': sceneSource } },
    'root-relative-alias-to-scene': { native: true, aliases: { './view.js': 'scene.js' }, files: { 'index.js': "export * from './view.js'\n", 'view.js': plainSource, 'scene.js': sceneSource } },
    'root-alias-to-native': {
      native: true,
      aliases: { 'canvas-host': '../node_modules/@geastack/native-webgl-angle/nativeWebGL.js' },
      files: { 'index.js': plainSource + "export { canvasSource } from 'canvas-host'\n" },
    },
    'root-alias-in-package': {
      native: true,
      aliases: { 'canvas-host': 'scene.js' },
      files: { ...wrapper('scene-kit', 'canvas-host', "export { sources } from 'canvas-host'\n"), 'index.js': kitSource, 'scene.js': sceneSource },
    },
    'root-relative-alias-in-package': {
      native: true,
      aliases: { './backend.js': 'scene.js' },
      files: { ...wrapper('scene-kit', 'three', "export { sources } from './backend.js'\n"), 'index.js': kitSource, 'scene.js': sceneSource },
    },
    'root-alias-from-native': { native: false, aliases: { [nativeSpecifier]: 'canvas.js' }, files: { 'index.js': sceneSource, 'canvas.js': "export const canvasSource = 'app'\n" } },
    'root-alias-from-scene': { native: false, aliases: { './scene.js': 'view.js' }, files: { 'index.js': "export * from './scene.js'\n", 'view.js': plainSource, 'scene.js': sceneSource } },
    'root-alias-from-wrapper': { native: false, aliases: { 'scene-kit': 'view.js' }, files: { ...nativeWrapper, 'index.js': kitSource, 'view.js': plainSource } },
    'root-alias-in-wrapper': { native: false, aliases: { [nativeSpecifier]: 'canvas.js' }, files: { ...nativeWrapper, 'index.js': kitSource, 'canvas.js': "export const canvasSource = 'app'\n" } },
  }
  for (const [name, { native, aliases, files }] of Object.entries(aliased)) {
    const app = writeApp(name, files, { moduleAliases: aliases })
    const out = path.join(scratchRoot, name, 'out')
    const result = run(app.appDir, out)
    assert.equal(result.status, 0, result.stderr)
    const utils = native ? path.join(app.nativeDir, 'nativeThreeUtils.js') : path.join(app.threeDir, 'src', 'utils.js')
    assert.ok(graphIds(out).includes(utils), name)
  }

  // Nor does the file that a package exports for require(), when it is imported.
  const importedDual = writeApp('root-import-condition', { ...dualKit(plainSource, requiredSceneSource), 'index.js': "export { sources } from 'dual-kit'\n" })
  const importedDualOut = path.join(scratchRoot, 'root-import-condition', 'out')
  const importedDualBuild = run(importedDual.appDir, importedDualOut)
  assert.equal(importedDualBuild.status, 0, importedDualBuild.stderr)
  assert.ok(graphIds(importedDualOut).includes(path.join(importedDual.threeDir, 'src', 'utils.js')))

  // A file that the build appends to the program counts as well, whether it goes
  // into the module graph or onto the bundle. Its imports resolve beside the
  // entry, not beside the file itself.
  const appendNative = "import { canvasSource } from '@geastack/native-webgl-angle/nativeWebGL'\nconsole.log(canvasSource)\n"
  const appended = {
    'root-appended-native': { native: true, source: appendNative },
    'root-appended-to-bundle': { native: true, source: appendNative, more: ['--no-compile-module-graph'] },
    'root-appended-local-scene': { native: true, source: "import { sources as drawn } from './scene.js'\nconsole.log(drawn)\n", files: { 'scene.js': sceneSource, '../driver/scene.js': plainSource } },
    'root-appended-plain': { native: false, source: "import { sources as drawn } from './scene.js'\nconsole.log(drawn)\n", files: { 'scene.js': plainSource, '../driver/scene.js': sceneSource } },
  }
  for (const [name, { native, source, files, more = [] }] of Object.entries(appended)) {
    const app = writeApp(name, { 'index.js': plainSource + 'console.log(sources)\n', '../driver/driver.js': source, ...files })
    const out = path.join(scratchRoot, name, 'out')
    const result = run(app.appDir, out, ['--append-js', path.join(app.appDir, '../driver/driver.js'), ...more])
    assert.equal(result.status, 0, result.stderr)
    const utils = native ? path.join(app.nativeDir, 'nativeThreeUtils.js') : path.join(app.threeDir, 'src', 'utils.js')
    assert.ok(graphIds(out).includes(utils), name)
  }

  // Whatever Vite takes for an import counts, and nothing that it drops.
  const nativeExport = `export { canvasSource } from '${nativeSpecifier}'\n`
  const forms = {
    'root-hash-import': { native: true, files: { 'index.js': plainSource + "export { canvasSource } from '#canvas'\n", 'package.json': JSON.stringify({ private: true, type: 'module', imports: { '#canvas': nativeSpecifier } }) } },
    'root-template-import': { native: true, files: { 'index.js': plainSource + `export const load = () => import(\`${nativeSpecifier}\`)\n` } },
    'root-glob-import': { native: true, files: { 'index.js': plainSource + "export const all = import.meta.glob('./scenes/*.js')\n", 'scenes/a.js': sceneSource } },
    'root-absolute-import': { native: true, files: { 'index.js': plainSource + "export * from '/scene.js'\n", 'scene.js': nativeExport } },
    'root-undeclared-dependency': { native: true, files: {
      'index.js': plainSource + "export * from 'kit'\n",
      '../node_modules/kit/package.json': JSON.stringify({ name: 'kit', version: '1.0.0', type: 'module', main: 'index.js' }),
      '../node_modules/kit/index.js': nativeExport,
    } },
    'root-jsx-preserve': { native: true, files: {
      'index.js': "export * from './view.tsx'\n",
      'view.tsx': "import { sources } from './scene.js'\nexport const View = () => <div>{sources.length}</div>\n",
      'scene.js': sceneSource,
      'tsconfig.json': JSON.stringify({ compilerOptions: { jsx: 'preserve' } }),
    } },
    'root-jsx-in-js': { native: true, files: {
      'index.js': "import { sources } from './scene.js'\nexport const View = () => <div>{sources.length}</div>\n",
      'scene.js': sceneSource,
    } },
    // A worker counts where the program starts it, also from another worker, and
    // not in a module that only a type is imported from.
    'root-worker-in-worker': { native: true, files: {
      'index.js': plainSource + "new Worker(new URL('./outer.js', import.meta.url))\n",
      'outer.js': "new Worker(new URL('./worker.js', import.meta.url))\n",
      'worker.js': sceneSource,
    } },
    'root-worker-behind-type': { native: false, files: {
      'index.js': "import './view.ts'\n" + plainSource,
      'view.ts': "import type { Scene } from './scene.ts'\nexport type Shown = Scene\n",
      'scene.ts': "export interface Scene { name: string }\nexport const worker = new Worker(new URL('./worker.js', import.meta.url))\n",
      'worker.js': sceneSource,
    } },
    // The text or the URL of a module runs nothing in it. Its worker's URL does.
    'root-raw-native': { native: false, files: { 'index.js': plainSource + `export { default as text } from '${nativeSpecifier}?raw'\n` } },
    'root-url-native': { native: false, files: { 'index.js': plainSource + `export { default as url } from '${nativeSpecifier}?url'\n` } },
    'root-raw-worker-starter': { native: false, files: {
      'index.js': "import './view.ts'\n" + plainSource,
      'view.ts': "import type { Scene } from './scene.ts'\nexport { default as text } from './scene.ts?raw'\nexport type Shown = Scene\n",
      'scene.ts': "export interface Scene { name: string }\nexport const worker = new Worker(new URL('./worker.js', import.meta.url))\n",
      'worker.js': sceneSource,
    } },
    'root-raw-and-import': { native: true, files: { 'index.js': plainSource + `export { default as text } from '${nativeSpecifier}?raw'\n` + nativeExport } },
    'root-worker-url': { native: true, files: { 'index.js': plainSource + "export { default as url } from './worker.js?worker&url'\n", 'worker.js': sceneSource } },
    'root-import-used-as-type': { native: false, files: { 'index.js': "import './types.ts'\n" + plainSource, 'types.ts': `import { NativeWebGLCanvas } from '${nativeSpecifier}'\nexport type Canvas = NativeWebGLCanvas\n` } },
  }
  for (const [name, { native, files }] of Object.entries(forms)) {
    const app = writeApp(name, files)
    const out = path.join(scratchRoot, name, 'out')
    const result = run(app.appDir, out)
    assert.equal(result.status, 0, result.stderr)
    assert.doesNotMatch(result.stderr, /could not look for/)
    const utils = native ? path.join(app.nativeDir, 'nativeThreeUtils.js') : path.join(app.threeDir, 'src', 'utils.js')
    assert.ok(graphIds(out).includes(utils), name)
  }

  // An app that chose the three.js port keeps it, though it names the package.
  const port = writeApp('root-port-app', { 'index.js': sceneSource }, { geaThreejs: true })
  const portOut = path.join(scratchRoot, 'root-port-app', 'out')
  const portBuild = run(port.appDir, portOut, ['--native-webgl'])
  assert.equal(portBuild.status, 0, portBuild.stderr)
  assert.ok(graphIds(portOut).includes(path.join(port.portDir, 'src', 'renderers', 'WebGLRenderer.ts')))

  // The same three.js, in an app whose program does not import the package,
  // keeps its own modules: a comment, a type, a scene that only types are imported
  // from or another target's entry is no use.
  const plain = writeApp('root-plain-app', {
    'index.js': "// Not '@geastack/native-webgl-angle/nativeWebGL'.\nimport './types.ts'\n" + plainSource,
    'types.ts': [
      "import type { NativeWebGLCanvas } from '@geastack/native-webgl-angle/nativeWebGL'",
      "import { type NativeWebGLCanvas as Inline } from '@geastack/native-webgl-angle/nativeWebGL'",
      "export { type NativeWebGLCanvas } from '@geastack/native-webgl-angle/nativeWebGL'",
      "import type { Scene } from './scene.ts'",
      "import { type Scene as InlineScene } from './scene.ts'",
      "export { type Scene } from './scene.ts'",
      "export type * from './scene.ts'",
      'export type Canvas = NativeWebGLCanvas | Inline | Scene | InlineScene',
      '',
    ].join('\n'),
    'scene.ts': sceneSource + 'export type Scene = typeof sources\n',
    'index.tvos.js': sceneSource,
  })
  const plainOut = path.join(scratchRoot, 'root-plain-app', 'out')
  const plainBuild = run(plain.appDir, plainOut)
  assert.equal(plainBuild.status, 0, plainBuild.stderr)
  assert.ok(graphIds(plainOut).includes(path.join(plain.threeDir, 'src', 'utils.js')))
}

// The staged build copies the files a stylesheet's url() names. One outside the
// app's folder comes along only that way, also when its url is percent-encoded.
function testStagedCssUrlFiles() {
  const dummyTool = path.join(scratchRoot, 'existing-staging-tool.mjs')
  fs.writeFileSync(dummyTool, 'export default {}\n')
  const root = path.join(scratchRoot, 'staged-css-urls')
  const appDir = path.join(root, 'app')
  const outDir = path.join(root, 'build', 'out')
  fs.mkdirSync(path.join(root, 'shared'), { recursive: true })
  fs.mkdirSync(path.dirname(outDir), { recursive: true })
  writeJson(path.join(appDir, 'package.json'), { private: true, type: 'module' })
  for (const name of ['My Font.ttf', '100%.ttf']) fs.writeFileSync(path.join(root, 'shared', name), name)
  fs.writeFileSync(path.join(appDir, 'fonts.css'), ['My%20Font.ttf', '100%.ttf']
    .map((name, i) => `@font-face { font-family: 'F${i}'; src: url('../shared/${name}'); }\n`).join(''))
  fs.writeFileSync(path.join(appDir, 'index.js'), 'export const value = 1\n')
  const build = spawnSync(process.execPath, [
    path.join(packageDir, 'scripts', 'build-gea-vite-geatsc.mjs'), '--app-dir', appDir, '--out-dir', outDir, '--entry', 'index.js',
    '--vite-bin', path.join(packageDir, 'node_modules', 'vite', 'bin', 'vite.js'), '--geatsc-bin', dummyTool, '--geatsc-gea-plugin', dummyTool,
    '--gea-embedded-compat', '--no-apple-native', '--module-graph-only',
  ], { encoding: 'utf8', env: { ...process.env, TMPDIR: processTmpDir } })
  assert.equal(build.status, 0, build.stderr)
  assert.deepEqual(fs.readdirSync(path.join(outDir, 'shared')).sort(), ['100%.ttf', 'My Font.ttf'])
}

// The build hands the font generator its module graph, the only thing that names
// a package's stylesheet: the package's face reaches the generated source.
function testPackageFontBuild() {
  const dummyTool = path.join(scratchRoot, 'existing-font-tool.mjs')
  fs.writeFileSync(dummyTool, 'export default {}\n')
  const appDir = path.join(scratchRoot, 'package-font-app')
  const outDir = path.join(scratchRoot, 'package-font-pipeline')
  const uiDir = path.join(appDir, 'node_modules', 'ui')
  fs.mkdirSync(uiDir, { recursive: true })
  writeJson(path.join(appDir, 'package.json'), { private: true, type: 'module' })
  writeJson(path.join(uiDir, 'package.json'), { name: 'ui', version: '1.0.0' })
  fs.copyFileSync(path.join(packageDir, 'test', 'website', 'fonts', 'bebas-neue-400.ttf'), path.join(uiDir, 'face.ttf'))
  fs.writeFileSync(path.join(uiDir, 'fonts.css'), "@font-face { font-family: 'Package Face'; src: url('face.ttf'); }\n.title { font-family: 'Package Face'; font-size: 20px; }\n")
  fs.writeFileSync(path.join(appDir, 'index.js'), "import 'ui/fonts.css'\nexport const value = 1\n")
  const build = spawnSync(process.execPath, [
    path.join(packageDir, 'scripts', 'build-gea-vite-geatsc.mjs'), '--app-dir', appDir, '--out-dir', outDir, '--entry', 'index.js',
    '--vite-bin', path.join(packageDir, 'node_modules', 'vite', 'bin', 'vite.js'), '--geatsc-bin', dummyTool, '--geatsc-gea-plugin', dummyTool,
    '--gea-embedded-compat', '--no-apple-native',
  ], { encoding: 'utf8', env: { ...process.env, TMPDIR: processTmpDir } })
  assert.equal(build.status, 0, build.stderr)
  assert.match(fs.readFileSync(path.join(outDir, 'gea_embedded_font_generated.cpp'), 'utf8'), /\{ 0, "Package Face" \}/)
}

// The staged build copies a workspace package beside the app. Its rule for a
// family gives way to the app's own, however regular it is, and still counts for
// a family that the app has no rule for.
function testStagedPackageFontBuild() {
  const dummyTool = path.join(scratchRoot, 'existing-staged-font-tool.mjs')
  fs.writeFileSync(dummyTool, 'export default {}\n')
  const root = path.join(scratchRoot, 'staged-package-font')
  const appDir = path.join(root, 'apps', 'demo')
  const uiDir = path.join(root, 'packages', 'ui')
  const outDir = path.join(root, 'build', 'out')
  for (const dir of [appDir, uiDir, path.dirname(outDir)]) fs.mkdirSync(dir, { recursive: true })
  writeJson(path.join(appDir, 'package.json'), { private: true, type: 'module' })
  const font = path.join(packageDir, 'test', 'website', 'fonts', 'bebas-neue-400.ttf')
  fs.copyFileSync(font, path.join(appDir, 'bold.ttf'))
  fs.copyFileSync(font, path.join(uiDir, 'ui.ttf'))
  // Baking this one would stop the build.
  fs.writeFileSync(path.join(uiDir, 'regular.ttf'), 'not a font')
  fs.writeFileSync(path.join(appDir, 'fonts.css'), "@font-face { font-family: 'Both'; font-weight: 700; src: url('bold.ttf'); }\n.a { font-family: 'Both'; font-size: 20px; }\n")
  fs.writeFileSync(path.join(uiDir, 'fonts.css'), "@font-face { font-family: 'Both'; font-weight: 400; src: url('regular.ttf'); }\n@font-face { font-family: 'Package Only'; src: url('ui.ttf'); }\n.b { font-family: 'Package Only'; font-size: 20px; }\n")
  fs.writeFileSync(path.join(uiDir, 'panel.js'), "import './fonts.css'\nexport const value = 1\n")
  fs.writeFileSync(path.join(appDir, 'index.js'), "import './fonts.css'\nexport { value } from '../../packages/ui/panel.js'\n")
  const build = spawnSync(process.execPath, [
    path.join(packageDir, 'scripts', 'build-gea-vite-geatsc.mjs'), '--app-dir', appDir, '--out-dir', outDir, '--entry', 'index.js',
    '--vite-bin', path.join(packageDir, 'node_modules', 'vite', 'bin', 'vite.js'), '--geatsc-bin', dummyTool, '--geatsc-gea-plugin', dummyTool,
    '--gea-embedded-compat', '--no-apple-native',
  ], { encoding: 'utf8', env: { ...process.env, TMPDIR: processTmpDir } })
  assert.equal(build.status, 0, build.stderr)
  const generated = fs.readFileSync(path.join(outDir, 'gea_embedded_font_generated.cpp'), 'utf8')
  for (const family of ['Both', 'Package Only']) assert.match(generated, new RegExp(`\\{ \\d+, "${family}" \\}`))
}

// A renderer that imports three's browser-only modules the way three's does.
function writeMockThreeRenderer(threeDir) {
  const renderers = path.join(threeDir, 'src', 'renderers')
  fs.mkdirSync(path.join(renderers, 'webgl'), { recursive: true })
  fs.mkdirSync(path.join(renderers, 'webxr'), { recursive: true })
  fs.writeFileSync(path.join(threeDir, 'src', 'utils.js'), "export const utilsSource = 'browser'\n")
  fs.writeFileSync(path.join(renderers, 'webgl', 'WebGLAnimation.js'), "export const animationSource = 'browser'\n")
  fs.writeFileSync(path.join(renderers, 'webxr', 'WebXRManager.js'), "export const xrSource = 'browser'\n")
  fs.writeFileSync(path.join(renderers, 'WebGLRenderer.js'), [
    "import { animationSource } from './webgl/WebGLAnimation.js'",
    "import { xrSource } from './webxr/WebXRManager.js'",
    "import { utilsSource } from '../utils.js'",
    'export const rendererSources = [animationSource, xrSource, utilsSource]',
    '',
  ].join('\n'))
}

// The native modules that replace them.
function writeMockNativeThreeModules(nativeDir) {
  fs.writeFileSync(path.join(nativeDir, 'nativeWebGLAnimation.js'), "export const animationSource = 'native'\n")
  fs.writeFileSync(path.join(nativeDir, 'nativeWebXRManager.js'), "export const xrSource = 'native'\n")
  fs.writeFileSync(path.join(nativeDir, 'nativeThreeUtils.js'), "export const utilsSource = 'native'\n")
}

function writeMockThreePackage(nodeModulesDir, marker) {
  const threeDir = path.join(nodeModulesDir, 'three')
  fs.mkdirSync(path.join(threeDir, 'build'), { recursive: true })
  fs.mkdirSync(path.join(threeDir, 'src'), { recursive: true })
  writeJson(path.join(threeDir, 'package.json'), {
    name: 'three',
    version: '1.0.0-' + marker,
    type: 'module',
    exports: {
      '.': './build/three.module.js',
      './src/*': './src/*',
    },
  })
  fs.writeFileSync(path.join(threeDir, 'src', 'Marker.js'), 'export class Marker { constructor() { this.source = ' + JSON.stringify(marker + '-src') + ' } }\n')
  fs.writeFileSync(path.join(threeDir, 'src', 'Three.js'), "export { Marker } from './Marker.js'\n")
  fs.writeFileSync(
    path.join(threeDir, 'build', 'three.module.js'),
    'export class Marker { constructor() { this.source = ' + JSON.stringify(marker + '-build') + ' } }\n',
  )
  return threeDir
}

function writeMockBrowserTroikaPackage(nodeModulesDir) {
  const browserTroikaDir = path.join(nodeModulesDir, 'troika-three-text')
  fs.mkdirSync(browserTroikaDir, { recursive: true })
  writeJson(path.join(browserTroikaDir, 'package.json'), {
    name: 'troika-three-text',
    version: '1.0.0-test',
    type: 'module',
    exports: './index.js',
  })
  fs.writeFileSync(path.join(browserTroikaDir, 'index.js'), "import { Marker } from 'three'\nexport class Text extends Marker {}\n")
  return browserTroikaDir
}

function writeMockNativeTroikaPackage(nodeModulesDir, marker) {
  const nativeTroikaDir = path.join(nodeModulesDir, '@geastack', 'native-webgl-angle')
  fs.mkdirSync(nativeTroikaDir, { recursive: true })
  writeJson(path.join(nativeTroikaDir, 'package.json'), {
    name: '@geastack/native-webgl-angle',
    version: '1.0.0-' + marker,
    type: 'module',
    exports: {
      './troika-three-text': './troika-three-text.js',
      './nativeWebGLAnimation': './nativeWebGLAnimation.js',
      './nativeWebXRManager': './nativeWebXRManager.js',
      './nativeThreeUtils': './nativeThreeUtils.js',
    },
  })
  fs.writeFileSync(
    path.join(nativeTroikaDir, 'troika-three-text.js'),
    "import { Marker } from 'three/src/Marker.js'\nexport class Text extends Marker { constructor() { super(); this.nativeSource = " +
      JSON.stringify(marker) +
      ' } }\n',
  )
  return nativeTroikaDir
}

function writeViteConfig(configPath, entryPath) {
  fs.writeFileSync(
    configPath,
    [
      'export default {',
      '  build: {',
      '    lib: { entry: ' + JSON.stringify(entryPath) + ", formats: ['es'], fileName: () => 'index.js' },",
      '    minify: false,',
      '  },',
      '}',
      '',
    ].join('\n'),
  )
}

// @geastack/apple is NOT resolvable from this repo and never will be: apple
// sits above core and depends on it. The generator used to fall back to a
// guessed `<repo>/packages/geastack-apple`, so this arm ran against a path
// that did not exist and asserted nothing about apple -- it passed vacuously.
// The generator now fails closed, so the location is stated: a real
// @geastack/apple if the caller has one, otherwise a minimal stand-in, which
// is all `--module-graph-only` needs (it never loads apple's dist).
function appleRootForTest() {
  if (process.env.GEA_APPLE_ROOT) return process.env.GEA_APPLE_ROOT
  const stub = path.join(scratchRoot, 'apple-package-stand-in')
  fs.mkdirSync(stub, { recursive: true })
  fs.writeFileSync(path.join(stub, 'package.json'), JSON.stringify({ name: '@geastack/apple', version: '0.0.0' }) + '\n')
  return stub
}

function runNativeModuleGraphBuild({ buildScript, appDir, outDir, viteConfigPath, viteBin, dummyTool }) {
  return spawnSync(
    process.execPath,
    [
      buildScript,
      '--app-dir',
      appDir,
      '--out-dir',
      outDir,
      '--entry',
      'index.js',
      '--vite-config',
      viteConfigPath,
      '--vite-bin',
      viteBin,
      '--geatsc-bin',
      dummyTool,
      '--geatsc-gea-plugin',
      dummyTool,
      '--geatsc-apple-native-plugin',
      dummyTool,
      '--apple-native',
      '--module-graph-only',
    ],
    {
      encoding: 'utf8',
      env: {
        ...process.env,
        GEA_THREE_AUDIO_MUTED: '1',
        GEA_APPLE_ROOT: appleRootForTest(),
        TMPDIR: processTmpDir,
      },
    },
  )
}

function stableGraphProjection(graph) {
  const { generatedAt: _generatedAt, ...stable } = graph
  return stable
}

function writeJson(file, value) {
  fs.mkdirSync(path.dirname(file), { recursive: true })
  fs.writeFileSync(file, JSON.stringify(value, null, 2) + '\n')
}
