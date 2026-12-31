import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import { cpSync, existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import path from 'node:path'
import test from 'node:test'

const core = path.resolve(import.meta.dirname, '..')
const driver = path.join(core, 'scripts/build-gea-vite-geatsc.mjs')
const scratch = path.join(import.meta.dirname, '.build')
const read = (file: string) => readFileSync(file, 'utf8')
// Match test-env.sh when running directly with node, including on Windows.
const compiler = path.resolve(process.env.GEA_COMPILER_ROOT ?? path.join(core, '../../../compiler'), 'dist/cli.js')
const env: NodeJS.ProcessEnv = { ...process.env, GEA_TEST_CORE_DIR: core }
if (!env.GEA_GEATSC_BIN) {
  if (env.GEA_COMPILER_CLI) env.GEA_GEATSC_BIN = env.GEA_COMPILER_CLI
  else if (existsSync(compiler)) env.GEA_GEATSC_BIN = compiler
}

interface GraphModule {
  file: string | null
  isEntry: boolean
  compileFromTransformed?: boolean
  transformedSource?: string
}

// A speculative shorthand parse can discard its setup. A later rule using
// the same length must never inherit an undeclared cached expression.
function checkLengths(fragment: string): void {
  const declared = new Set<string>()
  let uses = 0
  for (const match of fragment.matchAll(/(const\s+std::uint16_t\s+)?\b(gea_css_len_expr_\d+)\b/g)) {
    const name = match[2]
    if (match[1]) {
      assert.ok(!declared.has(name), `Duplicate declaration of ${name}`)
      declared.add(name)
    } else {
      assert.ok(declared.has(name), `${name} referenced before declaration`)
      uses++
    }
  }
  assert.ok(uses > 0, 'Expected a compiled length expression for the reused border width')
}

for (const mode of ['custom', 'default', 'forced'] as const) {
  test(`Gea TSX with ${mode} Vite configuration`, () => {
    mkdirSync(scratch, { recursive: true })
    const root = mkdtempSync(path.join(scratch, 'app-vite-'))
    try {
      const app = path.join(root, 'app')
      const output = path.join(root, 'out')
      const custom = mode === 'custom'
      cpSync(path.join(import.meta.dirname, 'app-vite-config'), app, { recursive: true })
      const gea = mode === 'default' ? {} : { useAppViteConfig: true }
      writeFileSync(path.join(app, 'package.json'), JSON.stringify({ name: 'fixture-panel', type: 'module', gea }))

      // Do not request a module graph explicitly. Both Gea paths must select
      // it on their own, and the compiler must consume the entry it records.
      execFileSync(process.execPath, [
        driver, '--app-dir', app, '--entry', 'index.tsx', '--out-dir', output, '--project', path.join(app, 'tsconfig.json'),
        ...(mode === 'forced' ? ['--gea-embedded-compat'] : [])
      ], { cwd: core, env, stdio: 'pipe' })

      const graph = path.join(output, 'module-graph')
      const { modules }: { modules: GraphModule[] } = JSON.parse(read(path.join(graph, 'gea-module-graph.json')))
      const entry = modules.find(m => m.isEntry)
      assert.ok(entry?.file)
      assert.equal(path.basename(entry.file), 'index.tsx')
      if (custom) assert.equal(path.resolve(entry.file), path.join(app, 'index.tsx'))
      else assert.ok(path.resolve(entry.file).startsWith(path.join(output, 'gea-embedded-compat-src') + path.sep))
      const caption = modules.find(m => m.file && path.basename(m.file) === 'caption.ts')
      assert.ok(caption)
      assert.equal(!!caption.compileFromTransformed, custom)
      if (custom) {
        assert.ok(caption.transformedSource)
        const source = read(path.resolve(graph, caption.transformedSource))
        assert.match(source, /CustomCaption/)
        assert.doesNotMatch(source, /__gea_linkObserve/)
      }

      // Verify the compiler output as well as Vite's snapshots. A successful
      // Vite build alone can leave a native screen completely unstyled.
      const native = readdirSync(output).filter(file => /\.(cpp|hpp)$/.test(file))
        .map(file => read(path.join(output, file))).join('\n')
      assert.ok(native.includes(custom ? 'CustomCaption' : 'OriginalCaption'))
      const registration = /"status-panel",\s*gea::embedded::ui::StaticStyleLengthProperty::Width,\s*gea::embedded::ui::StaticStyleLengthUnit::Px,\s*317\)/
      const fragment = read(path.join(output, 'gea-style-registration.cppfrag'))
      assert.match(fragment, registration)
      checkLengths(fragment)
      assert.ok(registration.test(native), 'The native unit must register the panel width')
    } finally {
      rmSync(root, { recursive: true, force: true })
    }
  })
}
