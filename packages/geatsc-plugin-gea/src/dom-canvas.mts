// SPDX-License-Identifier: Apache-2.0
// One DOM, one bitmap and one native CanvasRenderingContext2D state per
// live engine node, shared with the host's document and embedded drawing.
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
const nativeTypes = new Map([
  ['GeaDomPath', 'gea::embedded::ui::Path2D'],
  ['GeaDomGradient', 'gea::embedded::ui::CanvasGradient']
])
const cppTypes = new Map([
  ...nativeTypes,
  ['void', 'void'], ['string', 'std::string'], ['boolean', 'bool'], ['number', 'double'],
  ['Uint8Array', 'const gea::Ref<gea::TypedArray<std::uint8_t>>&'],
  ['Float64Array', 'const gea::Ref<gea::TypedArray<double>>&'],
])
const cpp = (type: string): string => {
  const resolved = cppTypes.get(type)
  if (resolved === undefined) throw new Error('Unsupported DOM canvas host type ' + type)
  return resolved
}
const lower = (method: string): string => method[0].toLowerCase() + method.slice(1)
const ui = 'gea::embedded::ui::'
const canvas = ui + 'CanvasRenderingContext2D'
const document = ui + 'Document::instance()'
const handle = ui + 'NodeHandle(static_cast<int>(id))'
const state = 'const auto state = ' + canvas + '::stateFor(static_cast<int>(id)); '

// CanvasRenderingContext2D owns advance widths. Use the same rasterized
// family as fillText for line and ink bounds, including the 8x16 fallback.
const measure = state + `
  using namespace gea::framework::graphics;
  double *out = metrics->data();
  out[0] = ctx.measureText(text).width;
  const auto align = ctx.textAlign();
  out[1] = align == "center" ? out[0] * .5 : align == "right" || align == "end" ? out[0] : 0.;
  out[2] = out[0] - out[1];
  double height = std::max(1., std::round(16. * state->fontScale_));
  double ascent = std::round(12. * state->fontScale_);
  if (state->fontFamilyId_ >= 0) {
    const auto face = FontRegistry::rasterizedFamily(state->fontFamilyId_, state->fontSizePx_);
    height = face.valid() ? face.lineHeight() : state->fontSizePx_;
    ascent = face.valid() && face.ascender() > 0 ? face.ascender() : std::round(state->fontSizePx_ * .8);
  }
  const auto baseline = ctx.textBaseline();
  const double anchor = baseline == "top" ? 0. : baseline == "hanging" ? ascent * .2 :
    baseline == "middle" ? state->fontSizePx_ * .5 :
    baseline == "bottom" || baseline == "ideographic" ? state->fontSizePx_ : ascent;
  out[3] = out[5] = anchor;
  out[4] = out[6] = height - anchor;
  int top = 0, bottom = 0;
  if (state->fontFamilyId_ >= 0 && Canvas::measureTextInkY(text.c_str(), state->fontFamilyId_, state->fontSizePx_, top, bottom)) {
    out[3] = anchor - top;
    out[4] = bottom + 1 - anchor;
  }`

// Read and write the caller's typed-array view, including its byte offset.
// Native pixels may differ in channel order or depth from straight RGBA.
const image = `
  if (!(width > 0 && height > 0 && width <= INT_MAX && height <= INT_MAX)) return false;
  const int w = static_cast<int>(width), h = static_cast<int>(height);
  if (width != w || height != h || bytes->size() / 4 / w < std::size_t(h)) return false;
  const std::size_t count = std::size_t(w) * h;
  if (bytes->size() != count * 4) return false;`
const upload = image + `
  using namespace gea::framework::graphics;
  using gea::framework::memory::Allocator;
  std::unique_ptr<pixel::native_t, decltype(&Allocator::free)> pixels(
    static_cast<pixel::native_t *>(Allocator::allocatePreferSpiram(count * sizeof(pixel::native_t), 128)), Allocator::free);
  if (!pixels) return false;
  const auto *p = bytes->data();
  for (std::size_t i = 0; i < count; ++i) {
    pixels.get()[i] = pixel::nativeColor(p[0], p[1], p[2], p[3]);
    p += 4;
  }`

function forward(method: string, args: string[], returns: string): string {
  if (method === 'New') return 'return ' + document + '.createElement("canvas").id();'
  if (method === 'Find') return 'auto node = ' + document + '.getElementById(name); ' +
    'if (!node.valid() || std::string_view(node.tagName()) != "canvas") return -1; ' +
    'if (' + canvas + '::stateFor(node.id())->lastFontStr_.empty()) ' + canvas + '(node.id()).setFont("10px sans-serif"); return node.id();'
  if (method === 'Dimension') return 'auto node = ' + handle + '; return width ? node.canvasWidth() : node.canvasHeight();'
  if (method === 'Resize') {
    // Set both attributes before resizing the backing surface once. Setting
    // even an unchanged dimension resets the bitmap and the drawing state.
    return 'auto node = ' + handle + '; node.setAttribute("width", std::to_string(static_cast<int>(width))); ' +
      'node.setCanvasHeight(height); ' + canvas + '::releaseState(node.id()); ' +
      canvas + '(node.id()).setFont("10px sans-serif");'
  }
  const ctx = canvas + ' ctx{static_cast<int>(id)}; '
  switch (method) {
    case 'Font': return state + 'return state->lastFontStr_;'
    case 'FillStyle':
    case 'StrokeStyle': {
      const field = 'state->' + lower(method) + 'Source_'
      return state + 'return ' + field + '.empty() ? "#000000" : ' + field + ';'
    }
    case 'SetCompositeOperation': return ctx + 'ctx.setGlobalCompositeOperation(value);'
    case 'CompositeOperation': return ctx + 'return ctx.globalCompositeOperation();'
    case 'Path': return 'return ' + ui + 'Path2D::create(svg);'
    case 'Gradient': return 'using ' + ui + 'CanvasGradient; ' + `
      const auto *p = parameters->data();
      return kind == 1 ? CanvasGradient::linear(p[0], p[1], p[2], p[3]) :
        kind == 2 ? CanvasGradient::radial(p[0], p[1], p[2], p[3], p[4], p[5]) :
                    CanvasGradient::conic(p[0], p[1], p[2]);`
    case 'ColorStop': return 'gradient.addColorStop(offset, color);'
    case 'SetGradient': return ctx + 'if (stroke) ctx.setStrokeStyle(gradient); else ctx.setFillStyle(gradient);'
    case 'FillPath': return ctx + 'ctx.fill(path, evenOdd ? "evenodd" : "nonzero");'
    case 'ClipPath': return ctx + 'ctx.clip(path, evenOdd ? "evenodd" : "nonzero");'
    case 'StrokePath': return ctx + 'ctx.stroke(path);'
    case 'GetTransform': return state + 'std::copy_n(state->transform_, 6, matrix->data());'
    case 'Fill':
    case 'Clip': return ctx + 'ctx.' + lower(method) + '(evenOdd ? "evenodd" : "nonzero");'
    // The engine draws glyph coverage with the current fill paint. Use the
    // stroke paint for this call only, as in the DOM canvas text renderer.
    case 'StrokeText': return ctx + state + `
      ctx.save();
      if (state->paint.stroke) ctx.setFillStyle(state->paint.stroke);
      else ctx.setFillStyle(state->strokeStyleSource_.empty() ? "#000000" : state->strokeStyleSource_);
      ctx.fillText(text, x, y);
      ctx.restore();`
    case 'Measure': return ctx + measure
    case 'Read': return ctx + image + 'ctx.readImageData(x, y, w, h, bytes->data()); return true;'
    case 'Write': return ctx + upload + 'ctx.putPixels(pixels.get(), w, h, x, y, 0, 0, w, h); return true;'
    // The source-rectangle overload interpolates premultiplied samples.
    // Non-source-over composites also support an unfiltered full bitmap.
    // Let ImageStore own the pixels. Retiring a referenced slot reclaims it
    // after this call and all retained display commands release their pins.
    case 'Draw': return ctx + upload + `
      auto &images = ImageStore::instance();
      const int slot = images.registerBuffer(pixels.get(), w, h, -1, true);
      if (slot < 0) return false;
      pixels.release();
      const ImageReference pin(slot);
      images.dispose(slot);
      if (smooth) ctx.drawImage(pin.id(), 0., 0., width, height, x, y, dw, dh);
      else ctx.drawImage(pin.id(), x, y, dw, dh);
      return true;`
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
      '#include "gea_runtime.h"', '#include "ui/document.h"', '#include "ui/canvas_element.h"',
      '#include <graphics/font.h>', '#include <image.h>', '#include <algorithm>', '#include <climits>',
      '#include <cmath>', '#include <memory>', '#include <memory.h>', '#include <string_view>',
      'inline ' + result + ' ' + native + '(' + signature.join(', ') + ') { ' + forward(method, args, result).replace(/\s*\n\s*/g, ' ') + ' }'
    ])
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
