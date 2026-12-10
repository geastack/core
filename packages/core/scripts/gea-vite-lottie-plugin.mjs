// Turns the JSON behind `<Lottie src>` into the binary draw program of
// docs/lottie-format.md at build time. One source pass marks which JSON is
// Lottie (`./x.json?lottie`), so every other JSON import keeps its usual meaning.
//
// A `?lottie` import evaluates to a URL string:
//   web build   the emitted, hashed .bin asset ('/assets/heart-1a2b3c.bin')
//   vite dev    a base64 data URL of the .bin
//   native      'gea-asset://sha256/<hash>/<name>.bin'; the build passes the same
//               assetDir to generate-gea-embedded-assets.mjs --lottie-dir, which
//               embeds the .bin and resolves that URL in gea_embedded_asset_lookup
import fs from 'node:fs'
import path from 'node:path'
import { createHash } from 'node:crypto'
import { execFileSync } from 'node:child_process'
import { createRequire } from 'node:module'
import { fileURLToPath } from 'node:url'
import { describeStaticAsset } from './gea-static-asset.mjs'

const require = createRequire(import.meta.url)
const parser = require('@babel/parser')
const traverse = require('@babel/traverse').default
const generate = require('@babel/generator').default
const t = require('@babel/types')

const QUERY = '?lottie'
// Ends in .js so the native module graph snapshots it like any other module,
// and so Vite's JSON plugin never parses it.
const MODULE_SUFFIX = '.gealottie.js'
const COMPILER = fileURLToPath(new URL('./lottie-compile.mjs', import.meta.url))
const UNSUPPORTED_PROPS = {
  animationData: '`animationData` is not supported; use `src`',
  renderer: '`renderer` is not supported; remove it',
  rendererSettings: '`rendererSettings` is not supported; remove it',
  assetsPath: '`assetsPath` is not supported; remove it'
}
const LOTTIE_EVENTS = ['ready', 'error', 'complete', 'loopCompleted', 'frame', 'play', 'pause', 'stop', 'marker']
const DETAIL_EVENTS = new Set(['marker', 'error'])

// target 'native' writes programs to `assetDir` for the embedded-asset generator
// (the caller clears it before each build) and lowers `<Lottie>` to `<lottie>`;
// 'web' emits them as assets and keeps the `<Lottie>` component. `cacheDir`
// defaults to Vite's; a native build stages its sources fresh each time, so it
// passes one that outlives the staged tree.
export function geaLottieVitePlugin({ target = 'web', assetDir, cacheDir } = {}) {
  let config

  return {
    name: 'gea-lottie',
    enforce: 'pre',
    configResolved(resolved) {
      config = resolved
    },
    transform(code, id) {
      if (!/\.[jt]sx?$/.test(id) || id.includes('/node_modules/')) return null

      const next = rewriteLottieSources(code, id, { target })
      return next === code ? null : { code: next, map: null }
    },
    async resolveId(source, importer) {
      if (!source.endsWith(QUERY) || !importer) return null

      const json = source.slice(0, -QUERY.length)
      const resolved = await this.resolve(json, importer, { skipSelf: true })
      if (!resolved) this.error(`cannot find Lottie file ${json} imported by ${importer}`)

      return fs.realpathSync(resolved.id) + MODULE_SUFFIX
    },
    load(id) {
      if (!id.endsWith(MODULE_SUFFIX)) return null

      const file = id.slice(0, -MODULE_SUFFIX.length)
      this.addWatchFile(file)
      const cache = cacheDir ?? path.join(config.cacheDir, 'gea-lottie')
      if (target === 'native') return `export default ${JSON.stringify(writeNativeProgram(file, config.root, assetDir, cache))}\n`

      const program = compileLottieFile(file, config.root, cache)
      const name = `${path.basename(file, '.json')}.bin`
      if (config.command === 'serve') {
        return `export default ${JSON.stringify(`data:application/octet-stream;base64,${program.toString('base64')}`)}\n`
      }

      const ref = this.emitFile({ type: 'asset', name, source: program })
      return `export default import.meta.ROLLUP_FILE_URL_${ref}\n`
    }
  }
}

export default geaLottieVitePlugin

// Compiles in a child process because lottie-compile.mjs replaces the window and
// document globals. The cache key includes the compiler and lottie-web, so a fix
// to either recompiles every animation.
export function compileLottieFile(file, root, cacheDir) {
  const json = fs.readFileSync(file)
  const lottieWeb = require('lottie-web/package.json').version
  const key = createHash('sha256').update(fs.readFileSync(COMPILER)).update(lottieWeb).update(json).digest('hex')
  const cached = path.join(cacheDir, `${key}.bin`)
  if (fs.existsSync(cached)) return fs.readFileSync(cached)

  // `file` is a realpath; a symlinked root (macOS /tmp) would make the label climb out.
  const realRoot = fs.realpathSync(root)
  const label = path.relative(realRoot, file)
  const temp = `${cached}.${process.pid}.tmp`
  fs.mkdirSync(cacheDir, { recursive: true })
  try {
    execFileSync(process.execPath, [COMPILER, label, temp], { cwd: realRoot, stdio: 'pipe' })
  } catch (error) {
    const message = String(error.stderr ?? error.message).trim()
    throw new Error(message.startsWith(label) ? message : `${label}: Lottie compile failed\n${message}`)
  }
  fs.renameSync(temp, cached)
  return fs.readFileSync(cached)
}

// Writes the program for a native build into `assetDir` and returns the
// gea-asset:// URL the embedded-asset generator resolves.
function writeNativeProgram(file, root, assetDir, cacheDir) {
  const program = compileLottieFile(file, root, cacheDir)
  const sha = createHash('sha256').update(program).digest('hex')
  const binFile = path.join(assetDir, `${path.basename(file, '.json')}-${sha.slice(0, 16)}.bin`)
  fs.mkdirSync(assetDir, { recursive: true })
  fs.writeFileSync(binFile, program)
  return describeStaticAsset(binFile).url
}

// Rewrites every `<Lottie src>` (Lottie imported from '@geastack/core') to a
// `?lottie` import. Idempotent, so the staged native sources can be rewritten
// before Vite and pass through the plugin's own transform unchanged.
//
// For target 'native' it also lowers each `<Lottie>` to the `<lottie>` element:
// the native inliner is file-local, so a `lottieRef` passed through an imported
// component would never reach the app's field. Given `assetDir`, it also
// compiles each `?lottie` import and replaces it with the program's URL.
export function rewriteLottieSources(code, filename, { target = 'web', assetDir, cacheDir } = {}) {
  if (!code.includes('Lottie')) return code

  let ast
  try {
    ast = parser.parse(code, { sourceType: 'module', plugins: ['jsx', 'typescript'], sourceFilename: filename })
  } catch {
    return code
  }

  const lottieNames = new Set()
  for (const node of ast.program.body) {
    if (!t.isImportDeclaration(node) || node.source.value !== '@geastack/core') continue

    for (const spec of node.specifiers) {
      if (t.isImportSpecifier(spec) && importedName(spec) === 'Lottie') lottieNames.add(spec.local.name)
    }
  }
  if (lottieNames.size === 0) return code

  let changed = false
  const fail = (node, message) => {
    throw sourceError(code, filename, node, message)
  }

  traverse(ast, {
    JSXOpeningElement(elementPath) {
      const name = elementPath.node.name
      if (!t.isJSXIdentifier(name) || !lottieNames.has(name.name)) return

      for (const attribute of elementPath.node.attributes) {
        if (!t.isJSXAttribute(attribute)) continue

        const prop = attribute.name.name
        if (UNSUPPORTED_PROPS[prop]) fail(attribute, `<Lottie> ${UNSUPPORTED_PROPS[prop]}`)
        if (prop === 'src' && rewriteSrc(attribute, elementPath, ast, filename, fail)) changed = true
      }

      if (target === 'native') {
        lowerToElement(elementPath)
        changed = true
      }
    }
  })
  if (!changed) return code

  if (target === 'native') dropUnusedImports(ast, lottieNames)
  if (target === 'native' && assetDir) inlinePrograms(ast, filename, assetDir, cacheDir)
  return generate(ast, { retainLines: true }, code).code
}

function rewriteSrc(attribute, elementPath, ast, filename, fail) {
  const value = t.isJSXExpressionContainer(attribute.value) ? attribute.value.expression : attribute.value
  if (t.isStringLiteral(value)) {
    const local = elementPath.scope.generateUidIdentifier('geaLottie')
    const specifier = `${relativeSpecifier(filename, resolveStringSrc(value, filename, fail))}${QUERY}`
    ast.program.body.unshift(t.importDeclaration([t.importDefaultSpecifier(local)], t.stringLiteral(specifier)))
    attribute.value = t.jsxExpressionContainer(t.identifier(local.name))
    return true
  }

  const binding = t.isIdentifier(value) ? elementPath.scope.getBinding(value.name) : null
  const declaration = binding?.path.isImportDefaultSpecifier() ? binding.path.parent : null
  const source = declaration?.source.value ?? ''
  if (!source.endsWith('.json') && !source.endsWith(`.json${QUERY}`)) {
    fail(value, '<Lottie> `src` must be a default import of a .json file or a string path to one')
  }
  if (!source.endsWith('.json')) return false

  declaration.source = t.stringLiteral(`${source}${QUERY}`)
  return true
}

// Staged native sources need the URL in place: once the component transform
// consumes the binding, Vite tree-shakes the `?lottie` module, so its load()
// never runs and the device compiler finds no module for the import.
function inlinePrograms(ast, filename, assetDir, cacheDir) {
  const root = appRoot(filename)
  ast.program.body = ast.program.body.map((node) => {
    if (!t.isImportDeclaration(node) || !node.source.value.endsWith(QUERY)) return node

    const file = fs.realpathSync(path.resolve(path.dirname(filename), node.source.value.slice(0, -QUERY.length)))
    const url = writeNativeProgram(file, root, assetDir, cacheDir)
    return t.variableDeclaration('const', [t.variableDeclarator(t.identifier(node.specifiers[0].local.name), t.stringLiteral(url))])
  })
}

function lowerToElement(elementPath) {
  elementPath.node.name = t.jsxIdentifier('lottie')
  const closing = elementPath.parent.closingElement
  if (closing) closing.name = t.jsxIdentifier('lottie')

  elementPath.node.attributes = elementPath.node.attributes.flatMap((attribute) => {
    if (!t.isJSXAttribute(attribute) || !t.isJSXExpressionContainer(attribute.value)) return [attribute]

    const value = attribute.value.expression
    switch (attribute.name.name) {
      case 'lottieRef':
        return [jsxAttribute('ref', value)]
      case 'subscriptions':
        return subscriptionEntries(value).map(([key, handler]) => jsxAttribute(`on${key.toLowerCase()}`, handler))
      case 'segment':
        return t.isArrayExpression(value) && value.elements.length === 2
          ? [jsxAttribute('segment-from', value.elements[0]), jsxAttribute('segment-to', value.elements[1])]
          : [jsxAttribute('segment-from', indexed(value, 0)), jsxAttribute('segment-to', indexed(value, 1))]
      default:
        return [attribute]
    }
  })
}

// An object literal maps key by key; any other expression is read once per
// event. Native handlers receive the engine event, so the two subscriptions
// that carry a string get it from `event.detail`.
function subscriptionEntries(value) {
  const literal = t.isObjectExpression(value) && value.properties.every((p) => t.isObjectProperty(p) && !p.computed)
  if (literal) {
    return value.properties.map((p) => {
      const key = t.isIdentifier(p.key) ? p.key.name : String(p.key.value)
      return [key, DETAIL_EVENTS.has(key) ? withDetail(t.callExpression(p.value, [eventDetail()])) : p.value]
    })
  }

  return LOTTIE_EVENTS.map((key) => {
    const handler = t.memberExpression(t.cloneNode(value), t.identifier(key))
    return [key, DETAIL_EVENTS.has(key) ? withDetail(t.optionalCallExpression(handler, [eventDetail()], true)) : handler]
  })
}

function withDetail(call) {
  return t.arrowFunctionExpression([t.identifier('event')], call)
}

function eventDetail() {
  return t.memberExpression(t.identifier('event'), t.identifier('detail'))
}

function indexed(value, index) {
  return t.memberExpression(t.cloneNode(value), t.numericLiteral(index), true)
}

function jsxAttribute(name, expression) {
  return t.jsxAttribute(t.jsxIdentifier(name), t.jsxExpressionContainer(expression))
}

function dropUnusedImports(ast, lottieNames) {
  traverse(ast, {
    Program(programPath) {
      programPath.scope.crawl()
      programPath.traverse({
        ImportSpecifier(specPath) {
          const name = specPath.node.local.name
          if (!lottieNames.has(name) || programPath.scope.getBinding(name)?.referenced) return

          const declaration = specPath.parentPath
          specPath.remove()
          if (declaration.node.specifiers.length === 0) declaration.remove()
        }
      })
      programPath.stop()
    }
  })
}

function importedName(spec) {
  return t.isIdentifier(spec.imported) ? spec.imported.name : spec.imported.value
}

// A string src is a path inside the app, like `<img src>`: relative to the app
// root (its package.json), or to its public/ folder.
function resolveStringSrc(literal, filename, fail) {
  const src = literal.value
  if (/^([a-z][a-z0-9+.-]*:|\/\/)/i.test(src)) {
    fail(literal, `<Lottie> \`src\` "${src}" is a runtime URL; import the .json file or use a path inside the app`)
  }
  if (!src.endsWith('.json')) fail(literal, `<Lottie> \`src\` "${src}" must name a .json file`)

  const root = appRoot(filename)
  const relative = src.replace(/^\/+/, '')
  const file = [path.join(root, relative), path.join(root, 'public', relative)].find((candidate) => fs.existsSync(candidate))
  if (!file) fail(literal, `<Lottie> \`src\` "${src}" was not found in ${root} or its public/ folder`)

  return file
}

function appRoot(filename) {
  let dir = path.dirname(filename)
  while (!fs.existsSync(path.join(dir, 'package.json')) && path.dirname(dir) !== dir) dir = path.dirname(dir)
  return dir
}

function relativeSpecifier(fromFile, toFile) {
  const specifier = path.relative(path.dirname(fromFile), toFile).split(path.sep).join('/')
  return specifier.startsWith('.') ? specifier : `./${specifier}`
}

function sourceError(code, filename, node, message) {
  const { line, column } = node.loc.start
  const gutter = ' '.repeat(String(line).length)
  const frame = `> ${line} | ${code.split('\n')[line - 1]}\n  ${gutter} | ${' '.repeat(column)}^`
  return new Error(`${filename}:${line}:${column + 1}: ${message}\n\n${frame}`)
}
