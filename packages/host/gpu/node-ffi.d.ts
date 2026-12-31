// Node 26's experimental node:ffi ships no declarations. This is the only
// place the module is typed; native-abi.mts derives every signature from it.
declare module 'node:ffi' {
  export type FfiType = 'void' | 'pointer' | 'buffer' | 'arraybuffer' | 'function' | 'bool' | 'char' | 'string' |
    'float' | 'double' | 'int8' | 'uint8' | 'int16' | 'uint16' | 'int32' | 'uint32' | 'int64' | 'uint64' |
    'float32' | 'float64'
  export interface FfiDefinition {
    readonly return: FfiType
    readonly arguments: readonly FfiType[]
  }
  /** The JavaScript value node:ffi passes or returns for a native type. */
  export type FfiValue<T extends FfiType> =
    T extends 'void' ? void :
    T extends 'pointer' | 'int64' | 'uint64' ? bigint :
    T extends 'string' ? string :
    T extends 'bool' ? boolean :
    T extends 'buffer' | 'arraybuffer' ? ArrayBufferView | ArrayBuffer :
    T extends 'function' ? bigint :
    number
  export type FfiParameters<A extends readonly FfiType[]> = {-readonly [I in keyof A]: FfiValue<A[I]>}
  export type FfiFunctions<D extends Readonly<Record<string, FfiDefinition>>> = {
    readonly [K in keyof D]: (...args: FfiParameters<D[K]['arguments']>) => FfiValue<D[K]['return']>
  }
  export interface DynamicLibrary<D extends Readonly<Record<string, FfiDefinition>>> {
    readonly functions: FfiFunctions<D>
  }
  export function dlopen<const D extends Record<string, FfiDefinition>>(path: string, definitions: D): DynamicLibrary<D>
  export function dlclose(library: DynamicLibrary<Readonly<Record<string, FfiDefinition>>>): void
  /** Address of a typed array's or buffer's backing store. */
  export function getRawPointer(view: ArrayBufferView | ArrayBuffer): bigint
  /** Reads a NUL-terminated UTF-8 string. */
  export function toString(pointer: bigint): string
  /** Views native memory; copy=false aliases it without copying. */
  export function toArrayBuffer(pointer: bigint, length: number, copy?: boolean): ArrayBuffer
}
