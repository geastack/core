import { existsSync, readFileSync } from 'node:fs'
import { createRequire } from 'node:module'
import { dirname, join, relative, resolve, sep } from 'node:path'
import { loadConfigFromFile, mergeConfig, transformWithOxc } from 'vite'
import { parseTsx } from './gea-bundle-type-hints.mjs'
import { geaModuleGraphPlugins } from './gea-vite-module-graph-plugin.mjs'

export function isReactApp(appDir) {
  const file = join(appDir, 'package.json')
  if (!existsSync(file)) return false
  const manifest = JSON.parse(readFileSync(file, 'utf8'))
  const dependencies = { ...manifest.peerDependencies, ...manifest.devDependencies, ...manifest.dependencies }
  return Boolean(dependencies.react && dependencies['react-dom'])
}

export function reactViteConfig({ appDir, entry, baseConfigPath }) {
  const entryFile = resolve(appDir, entry)
  const require = createRequire(join(appDir, 'package.json'))
  const production = (specifier, file) => join(dirname(require.resolve(specifier)), 'cjs', file)
  const lowered = new Set()
  const reactEntry = {
    name: 'gea-react-native-entry',
    enforce: 'pre',
    async transform(code, id) {
      const file = relative(appDir, id)
      if (id !== entryFile && (file.startsWith('..') || file.split(sep).includes('node_modules') || !/\.[jt]sx$/.test(file))) return
      const program = parseTsx(code).program
      const imports = program.body.filter((statement) => statement.type === 'ImportDeclaration' && statement.importKind !== 'type')
      const reactImport = imports.find((statement) => statement.source.value === 'react' &&
        statement.specifiers.some((binding) => binding.type === 'ImportSpecifier'))
      const factory = reactImport?.specifiers.find((binding) =>
        binding.type === 'ImportSpecifier' && binding.importKind !== 'type' && binding.imported.name === 'createElement'
      )
      const factoryName = factory?.local.name ?? 'createElement'
      const edits = []
      const insert = (index, text) => edits.push({ start: index, end: index, text })
      if (!factory) {
        const firstNamed = reactImport?.specifiers.find((binding) => binding.type === 'ImportSpecifier')
        if (firstNamed) insert(firstNamed.start, 'createElement, ')
        else insert(0, "import { createElement } from 'react'\n")
      }
      if (id === entryFile && !imports.some((statement) => statement.source.value === 'react-dom/client' || statement.source.value === 'react-dom')) {
        const exported = program.body.find((statement) => statement.type === 'ExportDefaultDeclaration')
        const component = exported?.declaration
        if (component?.type !== 'FunctionDeclaration' || !component.id)
          this.error('The React entry must default-export a named component function or mount itself with React DOM.')
        edits.push({ start: exported.start, end: component.start, text: '' })
        insert(reactImport?.end ?? 0, "\nimport { createRoot } from 'react-dom/client'\n")
        insert(code.length, `
const appRoot = document.getElementById('app')
if (appRoot === null) throw new Error('Missing native app root')
const container = document.createElement('div')
appRoot.appendChild(container)
createRoot(container).render(${factoryName}(${component.id.name}))
`)
      }
      for (const edit of edits.sort((left, right) => right.start - left.start || right.end - left.end))
        code = code.slice(0, edit.start) + edit.text + code.slice(edit.end)
      const result = await transformWithOxc(code, id, {
        jsx: { runtime: 'classic', pragma: factoryName },
        target: 'es2022'
      })
      lowered.add(id)
      return result
    }
  }
  return async (env) => {
    const base = baseConfigPath ? (await loadConfigFromFile(env, baseConfigPath, appDir))?.config ?? {} : {}
    const appPlugins = (base.plugins ?? []).flat(Infinity).filter((plugin) => !plugin?.name?.startsWith('gea-module-graph-'))
    const config = mergeConfig({ ...base, plugins: [] }, {
      root: appDir,
      resolve: {
        alias: [
          { find: /^react$/, replacement: production('react', 'react.production.js') },
          { find: /^react-dom$/, replacement: production('react-dom', 'react-dom.production.js') },
          { find: /^react-dom\/client$/, replacement: production('react-dom/client', 'react-dom-client.production.js') },
          { find: /^scheduler$/, replacement: production('scheduler', 'scheduler.production.js') },
        ]
      },
      build: {
        rollupOptions: { output: { footer: 'export {};' } },
        lib: { entry: entryFile, formats: ['es'], fileName: () => 'index.js' }
      }
    })
    config.plugins = [
      reactEntry,
      ...appPlugins,
      ...geaModuleGraphPlugins({ entryReachableOnly: true, compileFromTransformed: (id) => lowered.has(id) })
    ]
    return config
  }
}
