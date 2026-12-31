// The compiled Direct3D 12 front end's host functions: every export of
// gea-d3d12.dll and gea-shaders.dll in native-signatures.mts becomes a
// `declare function` the program may call (gea/native.ts declares the ones it
// uses), implemented by an inline C++ adapter that converts the compiler's
// carriers (numbers as double, strings, typed arrays) to the export's C types
// and calls it through gea_d3d12_proc (d3d12_host.cpp). A typed-array
// parameter is a template, so one export serves every array type a caller
// passes; gea/native.ts names such variants with a suffix (dxPixelsF32), all
// mapped to the export's one adapter.
import { contextSignatures, shaderCompilerSignatures, type Code } from './native-signatures.mts'

/** A host function: the export it calls, which DLL, and its signature (return code first). */
interface Entry { readonly ts: string, readonly cpp: string, readonly exported: string, readonly library: number, readonly signature: string }

/** TypeScript names that call one export with another typed-array type. */
export const variants: Readonly<Record<string, string>> = {
  dxPixelsU16: 'Pixels', dxPixelsU32: 'Pixels', dxPixelsI8: 'Pixels', dxPixelsI16: 'Pixels', dxPixelsI32: 'Pixels', dxPixelsF32: 'Pixels', dxPixelsC8: 'Pixels',
  dxBufferF32: 'Buffer', dxBufferU16: 'Buffer', dxBufferU32: 'Buffer', dxBufferI8: 'Buffer', dxBufferI16: 'Buffer', dxBufferI32: 'Buffer',
  dxSubBufferF32: 'SubBuffer', dxSubBufferU16: 'SubBuffer', dxSubBufferU32: 'SubBuffer', dxSubBufferI8: 'SubBuffer', dxSubBufferI16: 'SubBuffer', dxSubBufferI32: 'SubBuffer',
  dxReadPixelsF32: 'ReadPixels', dxReadPixelsU16: 'ReadPixels', dxReadPixelsU32: 'ReadPixels', dxReadPixelsI32: 'ReadPixels',
  dxClearMaskedI32: 'ClearMasked', dxClearMaskedU32: 'ClearMasked',
  dxBufferReadF32: 'BufferRead', dxBufferReadU16: 'BufferRead', dxBufferReadU32: 'BufferRead', dxBufferReadI32: 'BufferRead'
}

const snake = (name: string): string => name.replace(/[A-Z]/g, (c, i: number) => (i ? '_' : '') + c.toLowerCase())

function entries(): Entry[] {
  const list: Entry[] = []
  for (const [name, signature] of Object.entries(contextSignatures)) {
    list.push({ ts: 'dx' + name, cpp: 'gea_d3d12_dx_' + snake(name), exported: 'dx' + name, library: 0, signature })
  }
  for (const [name, signature] of Object.entries(shaderCompilerSignatures)) {
    list.push({ ts: 'geaShader' + name, cpp: 'gea_d3d12_shader_' + snake(name), exported: 'geaShader' + name, library: 1, signature })
  }
  return list
}

const cType: Record<Code, string> = { i: 'int', u: 'unsigned', p: 'void*', f: 'float', d: 'double', s: 'const char*', b: 'void*', l: 'unsigned long long', v: 'void' }
const isCode = (c: string): c is Code => c in cType

/** The adapter's parameter declaration and the argument it passes to the export. */
function parameter(code: Code, index: number): { declaration: string, argument: string } {
  const name = 'a' + index
  switch (code) {
    case 'i': return { declaration: 'double ' + name, argument: 'static_cast<int>(static_cast<long long>(' + name + '))' }
    case 'u': return { declaration: 'double ' + name, argument: 'static_cast<unsigned>(static_cast<long long>(' + name + '))' }
    case 'l': return { declaration: 'double ' + name, argument: 'static_cast<unsigned long long>(' + name + ')' }
    case 'f': return { declaration: 'double ' + name, argument: 'static_cast<float>(' + name + ')' }
    case 'd': return { declaration: 'double ' + name, argument: name }
    case 's': return { declaration: 'const std::string& ' + name, argument: name + '.c_str()' }
    case 'p': case 'b': return { declaration: 'const auto& ' + name, argument: 'gea_d3d12_bytes(' + name + ')' }
    case 'v': throw Error('void parameter')
  }
}

const prelude = [
  '#include "gea_runtime.h"',
  '#include <string>',
  'extern "C" void* gea_d3d12_proc(int library, const char* name);',
  'extern "C" void* gea_d3d12_window();',
  'extern "C" void gea_d3d12_prepare();',
  'template<class T> inline void* gea_d3d12_bytes(const gea::Ref<gea::TypedArray<T>>& a) {',
  '  return a ? const_cast<void*>(static_cast<const void*>(a->data())) : nullptr; }'
]

function adapter(entry: Entry): string[] {
  const codes = Array.from(entry.signature, c => {
    if (!isCode(c)) throw Error('Unknown native signature code ' + c + ' in ' + entry.exported)
    return c
  })
  const [result, ...args] = codes
  // dxInit's window: the TypeScript passes 1 for the main window, 0 for none.
  const windowArgument = entry.exported === 'dxInit' || entry.exported === 'dxInitAsync'
  const params = args.map((code, i) => windowArgument && i === 0 ? { declaration: 'double a0', argument: '(a0 != 0 ? gea_d3d12_window() : nullptr)' } : parameter(code, i))
  const returns = result === 'v' ? 'void' : result === 'p' ? 'std::string' : 'double'
  const pointer = 'using F = ' + cType[result] + '(*)(' + args.map(code => cType[code]).join(',') + ');'
  const lookup = 'static const F f = reinterpret_cast<F>(gea_d3d12_proc(' + entry.library + ', "' + entry.exported + '"));'
  const call = 'f(' + params.map(p => p.argument).join(',') + ')'
  const prepare = windowArgument ? 'gea_d3d12_prepare(); ' : ''
  const body = result === 'v' ? prepare + call + ';'
    : result === 'p' ? 'const char* s = static_cast<const char*>(' + call + '); return s ? std::string(s) : std::string();'
    : prepare + 'return static_cast<double>(' + call + ');'
  return [...prelude, 'inline ' + returns + ' ' + entry.cpp + '(' + params.map(p => p.declaration).join(',') + ') { ' + pointer + ' ' + lookup + ' ' + body + ' }']
}

/** The host functions, their adapters and which take typed arrays: merged into gea-threejs's own plugin for a D3D12 build. */
export interface D3D12HostCapabilities {
  readonly hostFunctions: ReadonlyMap<string, string>
  readonly hostPreambles: ReadonlyMap<string, readonly string[]>
  readonly hostNativeArrayFunctions: ReadonlySet<string>
}

export function d3d12HostCapabilities(): D3D12HostCapabilities {
  const list = entries()
  const byExport = new Map(list.map(entry => [entry.exported, entry]))
  const hostFunctions = new Map(list.map(entry => [entry.ts, entry.cpp]))
  for (const [ts, exported] of Object.entries(variants)) {
    const entry = byExport.get('dx' + exported)
    if (!entry) throw Error('Unknown export for variant ' + ts)
    hostFunctions.set(ts, entry.cpp)
  }
  const arrays = list.filter(entry => /[pb]/.test(entry.signature.slice(1))).map(entry => entry.cpp)
  return {
    hostFunctions,
    hostPreambles: new Map(list.map(entry => [entry.cpp, adapter(entry)])),
    hostNativeArrayFunctions: new Set(arrays)
  }
}
