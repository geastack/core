// SPDX-License-Identifier: Apache-2.0
// One DOM, one bitmap and one native CanvasRenderingContext2D state per
// live engine node, shared with the host's document and embedded drawing.
import { readFileSync } from 'node:fs'
import { fileURLToPath } from 'node:url'
import ts from 'typescript'
import { inertPluginInstance, type CompilerPlugin, type PluginSourceFile } from '@geastack/compiler/plugin'

const runtime = fileURLToPath(new URL('../runtime/dom-canvas.ts', import.meta.url)).replaceAll('\\', '/')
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
      ts.isBindingElement(node) || ts.isNamespaceImport(node) || ts.isImportEqualsDeclaration(node) ||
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
    // Feature checks and construction must use the same runtime value. An
    // ambient browser constructor has no native binding in a Gea application.
    let ctor = ts.isNewExpression(node) || ts.isTypeOfExpression(node) ? node.expression
      : ts.isTypeQueryNode(node) ? node.exprName
      : ts.isBinaryExpression(node) && node.operatorToken.kind === ts.SyntaxKind.InstanceOfKeyword ? node.right
      : undefined
    while (ctor && ts.isParenthesizedExpression(ctor)) ctor = ctor.expression
    if (ctor && ts.isIdentifier(ctor) && !bound.has(ctor.text)) {
      if (ctor.text === 'OffscreenCanvas') replace(ctor, 'DomCanvas')
      if (ctor.text === 'Path2D') replace(ctor, 'DomPath2D')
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
const nativeTypes = new Map([
  ['GeaDomPath', 'gea::embedded::ui::Path2D'],
  ['GeaDomGradient', 'gea::embedded::ui::CanvasGradient']
])
const lower = (method: string): string => method[0].toLowerCase() + method.slice(1)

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
    if (node.parameters.some(param => /^(?:Uint8|Float64)Array$/.test(param.type?.getText(file) ?? ''))) {
      hostNativeArrayFunctions.add(native)
    }
    hostFunctions.set(name, native)
    hostPreambles.set(native, ['#include "gea/dom_canvas.h"'])
  }
  return { hostFunctions, hostPreambles, hostNativeArrayFunctions, nativeTypes, nativeProtocols: new Set(nativeTypes.values()) }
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
