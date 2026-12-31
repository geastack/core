/// <reference path="./node-ffi.d.ts" />
import {dlopen,type FfiDefinition,type FfiFunctions,type FfiType} from 'node:ffi'
import {codes,contextSignatures,webgpuSignatures,wgslSignatures,shaderCompilerSignatures,type Code} from './native-signatures.mts'
type Types<S extends string> = S extends `${infer C extends Code}${infer R}` ? readonly [(typeof codes)[C], ...Types<R>] : readonly []
export type Definition<S extends string> = S extends `${infer R extends Code}${infer A}` ?
  {readonly return: (typeof codes)[R], readonly arguments: Types<A>} : never

type ShaderCompilerDefinitions = {readonly [K in keyof typeof shaderCompilerSignatures as `geaShader${K}`]: Definition<(typeof shaderCompilerSignatures)[K]>}
export type ShaderCompilerApi = FfiFunctions<ShaderCompilerDefinitions>

export function definition<S extends string>(signature: S): Definition<S> {
  const types: FfiType[] = Array.from(signature, c => {
    if (!(c in codes)) throw Error('Unknown native signature code ' + c)
    return codes[c as Code]
  })
  const [result, ...args] = types
  const value: FfiDefinition = {return: result, arguments: args}
  return value as Definition<S>
}
function shaderCompilerDefinitions(): ShaderCompilerDefinitions {
  const out: Record<string, FfiDefinition> = {}
  for (const [name, signature] of Object.entries(shaderCompilerSignatures)) out['geaShader' + name] = definition(signature)
  return out as ShaderCompilerDefinitions
}
/** Binds gea-shaders.dll at an absolute path. */
export function loadShaderCompiler(dll: string): ShaderCompilerApi {
  return dlopen(dll, shaderCompilerDefinitions()).functions
}
