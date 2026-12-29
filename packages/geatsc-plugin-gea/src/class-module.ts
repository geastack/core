import path from 'node:path'
import { parseTemplateRoot, type TemplateElement } from './cpp-template-renderer.js'
import { loadIr } from './load-ir.js'
import { isRecord } from './utils.js'
import type { GeaIrBundleV1, GeaIrStoreValueShape } from './types.js'

export interface StaticView {
  classes: string[]
  children: StaticView[]
  text?: string
  label?: string
  click?: string
  key?: string
}

function unsupported(detail: string): never {
  throw new Error('Gea class module: ' + detail)
}

function fieldType(shape?: GeaIrStoreValueShape): string {
  if (shape?.kind === 'literal' && shape.valueType !== 'null') return shape.valueType
  if (shape?.kind === 'array') return fieldType(shape.element) + '[]'
  if (shape?.kind === 'object')
    return '{' + shape.fields.map((f) => JSON.stringify(f.name) + ': ' + fieldType(f.shape)).join(', ') + '}'
  return unsupported('missing or nullable field type')
}

// The Vite producer owns TSX, module selection, field declarations and method
// bodies. Project only the typed class surface the host calls. The ordinary
// geatsc frontend checks these methods, including all their control flow.
export function projectClassModule(ir: GeaIrBundleV1) {
  const component = ir.components[0]
  if (
    !component?.reactiveState ||
    component.runtimeBase !== 'reactive' ||
    ir.components.length !== 1 ||
    ir.stores.length
  )
    unsupported('expected one self-contained ReactiveComponent')
  const state = component.reactiveState
  if (state.constants?.length || state.getters?.length) unsupported('class constants or accessors')
  const methods = new Map((state.methods ?? []).map((method) => [method.name, method]))
  const members: string[] = []
  for (const field of state.fields) {
    if (field.initializer === undefined) unsupported('uninitialized field ' + field.name)
    members.push(`${field.name}: ${fieldType(field.shape)} = ${field.initializer};`)
  }
  for (const method of methods.values()) {
    const params = method.params.map((p) => {
      if (!p.valueType) unsupported('untyped parameter ' + p.name)
      return p.name + ': ' + p.valueType
    })
    members.push(`${method.name}(${params.join(', ')}) ${method.body}`)
  }

  const root = parseTemplateRoot(component.template.html) ?? unsupported('invalid template')
  const views = new Map<TemplateElement, StaticView>()
  function visit(element: TemplateElement): StaticView {
    if (!['div', 'span'].includes(element.tag) || Object.keys(element.attrs ?? {}).some((key) => key !== 'class'))
      unsupported('element or attributes on ' + element.tag)
    const view: StaticView = { classes: element.className?.split(/\s+/) ?? [], children: [] }
    views.set(element, view)
    for (const child of element.children) {
      if (child.kind === 'element') view.children.push(visit(child))
      else if (child.kind === 'text' && element.children.length === 1) view.text = child.text
      else unsupported('mixed or dynamic template structure')
    }
    return view
  }
  const tree = visit(root)
  for (const slot of component.template.slots) {
    let node = root
    const steps = slot.walkKinds
    if (!steps || steps.length !== slot.walk.length) unsupported('missing slot walk ' + slot.index)
    const text = slot.kind === 'text'
    for (const step of text ? steps.slice(0, -1) : steps) {
      const next =
        'elem' in step
          ? node.children.filter((child) => child.kind === 'element')[step.elem]
          : node.children[step.child]
      if (next?.kind !== 'element') unsupported('invalid walk for slot ' + slot.index)
      node = next
    }
    const view = views.get(node)!
    if (text) {
      const last = steps.at(-1)
      if (!last || !('child' in last) || last.child !== 0 || view.text === undefined || !slot.expr)
        unsupported('invalid text slot ' + slot.index)
      delete view.text
      view.label = '__geaText' + slot.index
      members.push(`${view.label}() { return (${slot.expr}); }`)
      continue
    }
    if (slot.kind !== 'event' || !isRecord(slot.payload)) unsupported('binding ' + slot.kind)
    // v1 publishes event expressions as strings. Admit only complete direct
    // method references with a known ABI, never evaluate JS to bind an event.
    const handler = slot.expr ?? ''
    const click = /^\(\)\s*=>\s*this\.([\w$]+)\(\)$/.exec(handler)
    const key = /^([\w$]+)\s*=>\s*this\.([\w$]+)\(\1\.code,\s*\1\.key\)$/.exec(handler)
    if (slot.payload.attrName === 'onClick' && click && methods.get(click[1])?.params.length === 0 && !view.click)
      view.click = click[1]
    else if (
      slot.payload.attrName === 'onKeyDown' &&
      view === tree &&
      key &&
      !view.key &&
      methods
        .get(key[2])
        ?.params.map((p) => p.valueType)
        .join(',') === 'string,string'
    )
      view.key = key[2]
    else unsupported('event ' + handler)
  }
  return { tree, source: `class ${component.exportName} {\n${members.join('\n')}\n}\nnew ${component.exportName}()\n` }
}

export function loadClassModule(file: string) {
  return projectClassModule(loadSceneIr(file))
}

// Scene targets consume the same validated slots and template walks as
// the class and native renderers, including keyed row subtemplates.
export { parseTemplateRoot }
export function loadSceneIr(file: string) {
  const result = loadIr({ 'gea.ir': path.resolve(file) }, file)
  return result.ir ?? unsupported(result.error ?? 'missing IR')
}
