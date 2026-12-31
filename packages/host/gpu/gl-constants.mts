// Writes GLConstants.ts: the WebGL 2 enums the port's
// WebGL2RenderingContext declares (WebGL2Types.ts), as fields.
import fs from 'node:fs'
import path from 'node:path'
const root = path.resolve(import.meta.dirname) + '/'
const source = fs.readFileSync(root + 'WebGL2Types.ts', 'utf8')
const begin = source.indexOf('export interface WebGLRenderingContextBase {')
const seen = new Map<string, string>()
for (const m of source.slice(begin).matchAll(/^ {4}readonly ([A-Z][A-Z0-9_x]*): (-?(?:0x[0-9A-Fa-f]+|\d+));$/gm)) {
  const [, name = '', value = ''] = m
  const prior = seen.get(name)
  if (prior !== undefined && prior !== value) throw new Error('conflicting ' + name)
  seen.set(name, value)
}
const lines = [
  '// SPDX-License-Identifier: Apache-2.0',
  '// The WebGL 2 enums as the port\'s WebGL2RenderingContext declares them',
  '// (WebGL2Types.ts), as the fields GLContext.ts inherits.',
  '// Generated from that file by scripts/gl-constants.mts; regenerate rather than edit.',
  'export class GLConstants {',
  ...[...seen].map(([name, value]) => '\treadonly ' + name + ' = ' + value + ';'),
  '}',
  ''
]
fs.writeFileSync(root + 'GLConstants.ts', lines.join('\n'))
console.log(seen.size + ' constants')
