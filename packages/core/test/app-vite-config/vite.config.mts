import path from 'node:path'
import { pathToFileURL } from 'node:url'
import { geaPlugin } from '@geajs/vite-plugin'
import type { Plugin, UserConfig } from 'vite'

const core = process.env.GEA_TEST_CORE_DIR
const graph = process.env.GEA_VITE_MODULE_GRAPH_OUT
const ir = process.env.GEA_IR_OUT
if (!core || !graph || !ir) throw new Error('Missing native build paths')
const graphModule = pathToFileURL(path.join(core, 'scripts/gea-vite-module-graph-plugin.mjs')).href
const { geaModuleGraphPlugins }: {
  geaModuleGraphPlugins(options: { outDir: string, entryReachableOnly: boolean, compileFromTransformed(id: string): boolean }): Plugin[]
} = await import(graphModule)

const isCaption = (id: string) => path.basename(id) === 'caption.ts'
const config: UserConfig = {
  root: import.meta.dirname,
  resolve: { alias: { '@geastack/core': path.join(core, 'runtime.ts') } },
  plugins: [
    {
      name: 'fixture-caption',
      enforce: 'pre',
      transform(code, id) {
        return isCaption(id) ? code.replace('OriginalCaption', 'CustomCaption') : null
      }
    },
    geaPlugin({ ir: { enabled: true, outFile: ir } }),
    ...geaModuleGraphPlugins({ outDir: graph, entryReachableOnly: true, compileFromTransformed: isCaption })
  ],
  build: { lib: { entry: 'index.tsx', formats: ['es'], fileName: 'panel' } }
}
export default config
