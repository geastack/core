// SPDX-License-Identifier: Apache-2.0
// Opt in on hosts linking engine/ui/dom_extras.cpp. One DOM, one bitmap and
// one Canvas2D state per live engine node, shared with the host's document.
import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import ts from 'typescript'
import { inertPluginInstance, type CompilerPlugin, type PluginSourceFile } from '@geastack/compiler/plugin'

const runtime = fileURLToPath(new URL('../../core/runtime/dom-canvas.ts', import.meta.url)).replaceAll('\\', '/')
const types = new Map([
  ['HTMLCanvasElement', 'DomCanvas'],
  ['OffscreenCanvas', 'DomCanvas'],
  ['CanvasRenderingContext2D', 'DomCanvasRenderingContext2D'],
  ['OffscreenCanvasRenderingContext2D', 'DomCanvasRenderingContext2D'],
  ['CanvasTextAlign', 'DomCanvasTextAlign'],
  ['CanvasImageSource', 'DomCanvasImageSource'],
  ['ImageData', 'DomImageData'],
  ['CanvasGradient', 'DomCanvasGradient'],
  ['TextMetrics', 'DomTextMetrics'],
  ['Path2D', 'DomPath2D']
])

function isCanvas(type: ts.TypeNode): boolean {
  if (ts.isUnionTypeNode(type)) return type.types.some(isCanvas)
  return ts.isTypeReferenceNode(type) && ts.isIdentifier(type.typeName) &&
    (type.typeName.text === 'DomCanvas' || type.typeName.text === 'HTMLCanvasElement')
}

export function transformSource({ fileName, text }: PluginSourceFile): string | null {
  if (fileName.endsWith('.d.ts') || fileName.replaceAll('\\', '/') === runtime ||
    !/\b(?:document|HTMLCanvasElement|OffscreenCanvas|CanvasRenderingContext2D|CanvasImageSource|CanvasTextAlign|Path2D|ImageData)\b/.test(text)) return null
  const file = ts.createSourceFile(fileName, text, ts.ScriptTarget.Latest, true)
  const bound = new Set<string>()
  const documents = new Set<string>(['document'])
  const edits: { start: number, end: number, value: string }[] = []
  const imports = new Map<string, string>()
  let context2D = false
  const collect = (node: ts.Node): void => {
    if ((ts.isVariableDeclaration(node) || ts.isParameter(node) || ts.isClassDeclaration(node) ||
      ts.isFunctionDeclaration(node) || ts.isImportSpecifier(node) || ts.isImportClause(node) ||
      ts.isInterfaceDeclaration(node) || ts.isTypeAliasDeclaration(node)) && node.name && ts.isIdentifier(node.name)) {
      bound.add(node.name.text)
      if (ts.isParameter(node) && node.type && /\btypeof\s+document\b/.test(node.type.getText(file))) documents.add(node.name.text)
    }
    if (ts.isCallExpression(node) && ts.isPropertyAccessExpression(node.expression) &&
      node.expression.name.text === 'getContext' && node.arguments[0] &&
      ts.isStringLiteralLike(node.arguments[0]) && node.arguments[0].text === '2d') context2D = true
    if (ts.isTypeReferenceNode(node) && ts.isIdentifier(node.typeName) && isCanvas(node)) context2D = true
    ts.forEachChild(node, collect)
  }
  collect(file)
  if (bound.has('document')) documents.delete('document')
  const replace = (node: ts.Node, exported: string, construct = false): void => {
    let local = imports.get(exported)
    if (!local) {
      local = '__gea_' + exported
      while (bound.has(local)) local += '_'
      imports.set(exported, local)
    }
    edits.push({ start: node.getStart(file), end: node.end, value: construct ? 'new ' + local + '()' : local })
  }
  const visit = (node: ts.Node): void => {
    // A platform plugin can supply a replacement module after the compiler's
    // normal ambient type rewrite. Bind its original DOM spellings here too.
    if (ts.isTypeReferenceNode(node) && ts.isIdentifier(node.typeName)) {
      const realized = types.get(node.typeName.text)
      if (realized && !bound.has(node.typeName.text)) replace(node.typeName, realized)
    }
    if (ts.isNewExpression(node) && ts.isIdentifier(node.expression) && !bound.has(node.expression.text)) {
      if (node.expression.text === 'OffscreenCanvas') replace(node.expression, 'DomCanvas')
      if (node.expression.text === 'Path2D') replace(node.expression, 'DomPath2D')
    }
    if (context2D && ts.isCallExpression(node) && ts.isPropertyAccessExpression(node.expression) &&
      ts.isIdentifier(node.expression.expression) && documents.has(node.expression.expression.text) && node.arguments.length === 1) {
      const method = node.expression.name.text
      if (method === 'createElement' && ts.isStringLiteralLike(node.arguments[0]) && node.arguments[0].text === 'canvas') {
        replace(node, 'DomCanvas', true)
        return
      }
      if (method === 'getElementById' && (ts.isAsExpression(node.parent) || ts.isTypeAssertionExpression(node.parent)) && isCanvas(node.parent.type)) {
        replace(node.expression, 'domCanvasById')
      }
    }
    ts.forEachChild(node, visit)
  }
  visit(file)
  if (edits.length === 0) return null
  let code = text
  for (const edit of edits.sort((a, b) => b.start - a.start)) {
    code = code.slice(0, edit.start) + edit.value + code.slice(edit.end)
  }
  return 'import { ' + [...imports].map(([name, local]) => name + ' as ' + local).join(', ') +
    ' } from ' + JSON.stringify(runtime) + '\n' + code
}

// Keep the host ABI in sync with the runtime's typed declarations. Only
// argument adaptation belongs here. The engine does all rasterization.
const cppTypes = new Map([
  ['void', 'void'], ['string', 'std::string'], ['boolean', 'bool'], ['number', 'double'],
  ['Uint8Array', 'const gea::Ref<gea::TypedArray<std::uint8_t>>&'],
  ['Float64Array', 'const gea::Ref<gea::TypedArray<double>>&'],
  ['number[]', 'const gea::Ref<gea::ArrayObject<double>>&'],
  ['string[]', 'const gea::Ref<gea::ArrayObject<std::string>>&']
])
const named = new Map([
  ['TextAlign', ['Start', 'End', 'Left', 'Right', 'Center']],
  ['TextBaseline', ['Alphabetic', 'Top', 'Hanging', 'Middle', 'Ideographic', 'Bottom']],
  ['LineCap', ['Butt', 'Round', 'Square']],
  ['LineJoin', ['Miter', 'Round', 'Bevel']]
])
const cpp = (type: string): string => {
  const resolved = cppTypes.get(type)
  if (resolved === undefined) throw new Error('Unsupported DOM canvas host type ' + type)
  return resolved
}
const lower = (method: string): string => method[0].toLowerCase() + method.slice(1)
const ui = 'gea::embedded::ui::'
const canvas = ui + 'dom::Canvas2D'
const document = ui + 'Document::instance()'
const handle = ui + 'NodeHandle(static_cast<int>(id))'

function forward(method: string, args: string[], returns: string): string {
  if (method === 'New') return 'return ' + document + '.createElement("canvas").id();'
  if (method === 'Find') return 'auto node = ' + document + '.getElementById(name); return ' + canvas + '(node).valid() ? node.id() : -1;'
  if (method === 'Dimension') return 'const char *v = ' + handle + '.getAttribute(width ? "width" : "height"); return v ? std::strtol(v, nullptr, 10) : (width ? 300 : 150);'
  if (method === 'Resize') {
    return 'auto node = ' + handle + '; node.setAttribute("width", std::to_string(static_cast<int>(width))); ' +
      'node.setAttribute("height", std::to_string(static_cast<int>(height))); ' + canvas + ' ctx(node); ctx.reset(); ' +
      'if(width > 0 && height > 0) ctx.clearRect(0, 0, width, height);'
  }
  const ctx = canvas + ' ctx{' + handle + '}; '
  const setting = method.startsWith('Set')
  const prop = setting ? method.slice(3) : method
  const values = named.get(prop)
  if (values) {
    const prefix = canvas + '::' + prop + '::'
    if (setting) return ctx + values.map(value => 'if (value == "' + value.toLowerCase() + '") ctx.' + lower(method) + '(' + prefix + value + ');').join(' else ')
    return ctx + 'switch (ctx.' + lower(method) + '()) { ' +
      values.map(value => 'case ' + prefix + value + ': return "' + value.toLowerCase() + '";').join(' ') + ' } return {};'
  }
  switch (method) {
    case 'SetGradient': return ctx +
      'std::vector<std::pair<double, std::string>> stops; stops.reserve(offsets->size()); ' +
      'for (std::size_t i = 0; i < offsets->size(); ++i) stops.emplace_back(offsets->readElement(i), colors->readElement(i)); ' +
      'ctx.setGradient(stroke ? ' + canvas + '::PaintTarget::Stroke : ' + canvas + '::PaintTarget::Fill, static_cast<int>(kind), parameters->data(), stops);'
    case 'GetTransform': return ctx + 'ctx.getTransform(matrix->data());'
    case 'Measure': return ctx + 'auto m = ctx.measureText(text); double *out = metrics->data(); ' +
      ['width', 'actualBoundingBoxLeft', 'actualBoundingBoxRight', 'actualBoundingBoxAscent', 'actualBoundingBoxDescent',
        'fontBoundingBoxAscent', 'fontBoundingBoxDescent'].map((key, index) => 'out[' + index + '] = m.' + key + ';').join(' ')
    case 'Read': return ctx + 'return ctx.getImageData(x, y, width, height, bytes->data());'
    case 'Write': return ctx + 'return ctx.putImageData(bytes->data(), width, height, x, y);'
    case 'Draw': return ctx + 'return ctx.drawImage(bytes->data(), width, height, x, y, dw, dh);'
    default: return ctx + (returns === 'void' ? '' : 'return ') + 'ctx.' + lower(method) + '(' + args.slice(1).join(', ') + ');'
  }
}

function bindings() {
  const hostFunctions = new Map<string, string>()
  const hostPreambles = new Map<string, string[]>()
  const hostNativeArrayFunctions = new Set<string>()
  const file = ts.createSourceFile(runtime, readFileSync(runtime, 'utf8'), ts.ScriptTarget.Latest, true)
  for (const node of file.statements) {
    if (!ts.isFunctionDeclaration(node) || node.body || !node.type || !node.name || !node.name.text.startsWith('geaDomCanvas')) continue
    const name = node.name.text
    const method = name.slice('geaDomCanvas'.length)
    const native = 'gea_dom_canvas_' + lower(method)
    const result = cpp(node.type.getText(file))
    const args = node.parameters.map(param => param.name.getText(file))
    const signature = node.parameters.map((param, index) => {
      const type = cpp(param.type?.getText(file) ?? '')
      if (type.startsWith('const gea::Ref')) hostNativeArrayFunctions.add(native)
      return (type === 'std::string' ? 'const std::string&' : type) + ' ' + args[index]
    })
    hostFunctions.set(name, native)
    hostPreambles.set(native, [
      '#ifndef GEA_HOST_DECLARED', '#define GEA_HOST_DECLARED 1', '#include "gea/embedded.h"', '#endif',
      '#include "gea_runtime.h"', '#include "ui/document.h"', '#include "ui/dom_extras.h"', '#include <cstdlib>',
      'inline ' + result + ' ' + native + '(' + signature.join(', ') + ') { ' + forward(method, args, result) + ' }'
    ])
  }
  return { hostFunctions, hostPreambles, hostNativeArrayFunctions }
}

export default {
  name: 'gea-dom-canvas',
  instantiate() {
    return {
      ...inertPluginInstance,
      transformSource,
      capabilities: {
        ...inertPluginInstance.capabilities,
        ...bindings(),
        ambientTypeRealizations: new Map([...types].map(([name, type]) => [name, { type, importedFrom: runtime }]))
      }
    }
  }
} satisfies CompilerPlugin
