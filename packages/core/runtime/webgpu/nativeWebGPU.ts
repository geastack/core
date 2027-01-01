// SPDX-License-Identifier: Apache-2.0
// The WebGPU API, as the classes a natively compiled program calls.
//
// A program written against this file is the program that would run in a
// browser: the same objects, the same descriptor records, the same string
// enums, the same promises. What differs is underneath -- every method here
// lowers to a call in webgpu_host.h and from there to `webgpu.h` --
// and two things the native side cannot honestly pretend about, both noted
// where they appear: a mapped buffer is read through typed accessors rather
// than an ArrayBuffer that aliases driver memory, and the promises resolve
// before they are returned because the host already waited.
//
//   const gpu = navigator.gpu
//
//   const adapter = await gpu.requestAdapter()
//   const device = await adapter.requestDevice()
//   const canvas = gpu.createCanvas(view.handle, 1280, 800)
//   const context = canvas.getContext('webgpu')
//   context.configure({ device, format: gpu.getPreferredCanvasFormat() })

/// <reference path="./gea-native-types.d.ts" />

import {
  addressModes,
  blendFactors,
  blendOperations,
  bufferBindingTypes,
  compareFunctions,
  compositeAlphaModes,
  cullModes,
  featureNames,
  filterModes,
  frontFaces,
  indexFormats,
  limitNames,
  loadOps,
  mipmapFilterModes,
  powerPreferences,
  presentModes,
  primitiveTopologies,
  samplerBindingTypes,
  stencilOperations,
  storageTextureAccesses,
  storeOps,
  textureAspects,
  textureDimensions,
  textureFormats,
  textureSampleTypes,
  textureViewDimensions,
  vertexFormats,
  vertexStepModes,
} from './enums'

// --- the specification's bitflag namespaces --------------------------------------------

import { GPUColorWrite, GPUTextureUsage } from './flags'
export * from './flags'

// --- descriptor records ------------------------------------------------------------------

export interface GPUColorDict {
  r: number
  g: number
  b: number
  a: number
}

export interface GPUExtent3DDict {
  width: number
  height?: number
  depthOrArrayLayers?: number
}

export interface GPUOrigin3DDict {
  x?: number
  y?: number
  z?: number
}

export interface GPUBufferDescriptor {
  size: number
  usage: number
  mappedAtCreation?: boolean
  label?: string
}

export interface GPUTextureDescriptor {
  size: GPUExtent3DDict
  format: string
  usage: number
  mipLevelCount?: number
  sampleCount?: number
  dimension?: string
  label?: string
}

export interface GPUTextureViewDescriptor {
  format?: string
  dimension?: string
  aspect?: string
  baseMipLevel?: number
  mipLevelCount?: number
  baseArrayLayer?: number
  arrayLayerCount?: number
  label?: string
}

export interface GPUSamplerDescriptor {
  addressModeU?: string
  addressModeV?: string
  addressModeW?: string
  magFilter?: string
  minFilter?: string
  mipmapFilter?: string
  lodMinClamp?: number
  lodMaxClamp?: number
  compare?: string
  maxAnisotropy?: number
  label?: string
}

export interface GPUShaderModuleDescriptor {
  code: string
  label?: string
}

export interface GPUBufferBindingLayout {
  type?: string
  hasDynamicOffset?: boolean
  minBindingSize?: number
}

export interface GPUSamplerBindingLayout {
  type?: string
}

export interface GPUTextureBindingLayout {
  sampleType?: string
  viewDimension?: string
  multisampled?: boolean
}

export interface GPUStorageTextureBindingLayout {
  access?: string
  format: string
  viewDimension?: string
}

export interface GPUBindGroupLayoutEntry {
  binding: number
  visibility: number
  buffer?: GPUBufferBindingLayout
  sampler?: GPUSamplerBindingLayout
  texture?: GPUTextureBindingLayout
  storageTexture?: GPUStorageTextureBindingLayout
}

export interface GPUBindGroupLayoutDescriptor {
  entries: GPUBindGroupLayoutEntry[]
  label?: string
}

export interface GPUBufferBinding {
  buffer: GPUBuffer
  offset?: number
  size?: number
}

export interface GPUBindGroupEntry {
  binding: number
  resource: GPUBufferBinding | GPUSampler | GPUTextureView
}

export interface GPUBindGroupDescriptor {
  layout: GPUBindGroupLayout
  entries: GPUBindGroupEntry[]
  label?: string
}

export interface GPUPipelineLayoutDescriptor {
  bindGroupLayouts: GPUBindGroupLayout[]
  label?: string
}

export interface GPUVertexAttribute {
  format: string
  offset: number
  shaderLocation: number
}

export interface GPUVertexBufferLayout {
  arrayStride: number
  stepMode?: string
  attributes: GPUVertexAttribute[]
}

export interface GPUVertexState {
  module: GPUShaderModule
  entryPoint?: string
  buffers?: GPUVertexBufferLayout[]
  constants?: Record<string, number>
}

export interface GPUPrimitiveState {
  topology?: string
  stripIndexFormat?: string
  frontFace?: string
  cullMode?: string
  unclippedDepth?: boolean
}

export interface GPUStencilFaceState {
  compare?: string
  failOp?: string
  depthFailOp?: string
  passOp?: string
}

export interface GPUDepthStencilState {
  format: string
  depthWriteEnabled?: boolean
  depthCompare?: string
  stencilFront?: GPUStencilFaceState
  stencilBack?: GPUStencilFaceState
  stencilReadMask?: number
  stencilWriteMask?: number
  depthBias?: number
  depthBiasSlopeScale?: number
  depthBiasClamp?: number
}

export interface GPUMultisampleState {
  count?: number
  mask?: number
  alphaToCoverageEnabled?: boolean
}

export interface GPUBlendComponent {
  operation?: string
  srcFactor?: string
  dstFactor?: string
}

export interface GPUBlendState {
  color: GPUBlendComponent
  alpha: GPUBlendComponent
}

export interface GPUColorTargetState {
  format: string
  blend?: GPUBlendState
  writeMask?: number
}

export interface GPUFragmentState {
  module: GPUShaderModule
  entryPoint?: string
  targets: GPUColorTargetState[]
  constants?: Record<string, number>
}

export interface GPURenderPipelineDescriptor {
  layout?: GPUPipelineLayout | 'auto'
  vertex: GPUVertexState
  primitive?: GPUPrimitiveState
  depthStencil?: GPUDepthStencilState
  multisample?: GPUMultisampleState
  fragment?: GPUFragmentState
  label?: string
}

export interface GPUProgrammableStage {
  module: GPUShaderModule
  entryPoint?: string
  constants?: Record<string, number>
}

export interface GPUComputePipelineDescriptor {
  layout?: GPUPipelineLayout | 'auto'
  compute: GPUProgrammableStage
  label?: string
}

export interface GPURenderPassColorAttachment {
  view: GPUTextureView
  resolveTarget?: GPUTextureView
  loadOp: string
  storeOp: string
  clearValue?: GPUColorDict | number[]
  depthSlice?: number
}

export interface GPURenderPassDepthStencilAttachment {
  view: GPUTextureView
  depthLoadOp?: string
  depthStoreOp?: string
  depthClearValue?: number
  depthReadOnly?: boolean
  stencilLoadOp?: string
  stencilStoreOp?: string
  stencilClearValue?: number
  stencilReadOnly?: boolean
}

export interface GPURenderPassDescriptor {
  colorAttachments: GPURenderPassColorAttachment[]
  depthStencilAttachment?: GPURenderPassDepthStencilAttachment
  label?: string
}

export interface GPUCanvasConfiguration {
  device: GPUDevice
  format: string
  usage?: number
  alphaMode?: string
  presentMode?: string
  width?: number
  height?: number
}

export interface GPUDeviceDescriptor {
  requiredFeatures?: string[]
  requiredLimits?: Record<string, number>
  label?: string
}

export interface GPURequestAdapterOptions {
  compatibleSurface?: NativeGPUCanvas
  powerPreference?: string
  forceFallbackAdapter?: boolean
}

export interface GPUTexelCopyBufferLayout {
  offset?: number
  bytesPerRow: number
  rowsPerImage?: number
}

export interface GPUTexelCopyTextureInfo {
  texture: GPUTexture
  mipLevel?: number
  origin?: GPUOrigin3DDict
  aspect?: string
}

export interface GPUTexelCopyBufferInfo {
  buffer: GPUBuffer
  offset?: number
  bytesPerRow: number
  rowsPerImage?: number
}

// --- enum lookup -----------------------------------------------------------------------------
//
// A name the specification does not define is a mistake in the program, not
// something to pass through as a number the driver will reject later with a
// message about an integer.

function enumValue(table: Record<string, number>, name: string, what: string): number {
  const value = table[name]
  if (value === undefined) throw new TypeError(`WebGPU: '${name}' is not a valid ${what}`)
  return value
}

function optionalEnum(table: Record<string, number>, name: string | undefined, what: string, fallback: number): number {
  if (name === undefined) return fallback
  return enumValue(table, name, what)
}

function flag(value: boolean | undefined): number {
  return value === true ? 1 : 0
}

// The element kinds the host's upload templates dispatch on.
const ELEMENT_F32 = 1
const ELEMENT_U16 = 2
const ELEMENT_U32 = 3
const ELEMENT_U8 = 4
const ELEMENT_I8 = 5
const ELEMENT_I16 = 6
const ELEMENT_I32 = 7
const ELEMENT_F64 = 8

export type GPUNumericArray = Float32Array | Float64Array | Uint32Array | Uint16Array | Uint8Array | Int32Array | Int16Array | Int8Array | number[]

// --- objects ---------------------------------------------------------------------------------------
//
// Each is a handle and the methods the specification gives it. `destroy` and
// the implicit release both go through `gea_webgpu_release`, so an object
// dropped without either is a leak in the handle table and in the driver --
// the same as in a browser before garbage collection runs, except that nothing
// here collects. Long-lived objects are created once; per-frame ones
// (encoders, passes, command buffers, surface textures) are released by the
// methods that end them.

export class GPUObjectBase {
  /** The host handle. Public because the target's own code passes it back. */
  readonly handle: number
  label: string

  constructor(handle: number, label: string) {
    this.handle = handle
    this.label = label
  }

  /** Releases the native object. Using the wrapper afterwards is an error. */
  release(): void {
    webgpuRelease(this.handle)
  }
}

export class GPUAdapter extends GPUObjectBase {
  readonly vendor: string
  readonly architecture: string
  readonly device: string
  readonly description: string

  constructor(handle: number) {
    super(handle, 'adapter')
    const info = webgpuAdapterInfo(handle).split('|')
    this.vendor = info.length > 0 ? info[0] : ''
    this.architecture = info.length > 1 ? info[1] : ''
    this.device = info.length > 2 ? info[2] : ''
    this.description = info.length > 3 ? info[3] : ''
  }

  get info(): { vendor: string; architecture: string; device: string; description: string } {
    return { vendor: this.vendor, architecture: this.architecture, device: this.device, description: this.description }
  }

  get features(): GPUSupportedFeatures {
    return new GPUSupportedFeatures((feature: number) => webgpuAdapterHasFeature(this.handle, feature))
  }

  get limits(): GPUSupportedLimits {
    return new GPUSupportedLimits((index: number) => webgpuAdapterLimit(this.handle, index))
  }

  /**
   * Resolved by the time it is returned: the host waited for the driver.
   * Returning a promise keeps a program that also runs in a browser the same
   * program.
   */
  requestDevice(descriptor?: GPUDeviceDescriptor): Promise<GPUDevice> {
    webgpuDeviceDescBegin()
    if (descriptor !== undefined && descriptor.requiredFeatures !== undefined) {
      for (const feature of descriptor.requiredFeatures) webgpuDeviceDescRequireFeature(enumValue(featureNames, feature, 'feature name'))
    }
    if (descriptor !== undefined && descriptor.requiredLimits !== undefined) {
      for (const name of Object.keys(descriptor.requiredLimits)) {
        const index = limitNames.indexOf(name)
        if (index < 0) throw new TypeError(`WebGPU: '${name}' is not a limit this implementation reports`)
        webgpuDeviceDescSetLimit(index, descriptor.requiredLimits[name])
      }
    }
    const label = descriptor !== undefined && descriptor.label !== undefined ? descriptor.label : ''
    const handle = webgpuAdapterRequestDevice(this.handle, label)
    if (handle === 0) throw new Error(`WebGPU: requestDevice failed${describeError()}`)
    return Promise.resolve(new GPUDevice(handle, label))
  }
}

/** Set-like, as the specification's `GPUSupportedFeatures` is. */
export class GPUSupportedFeatures {
  private readonly probe: (feature: number) => boolean

  constructor(probe: (feature: number) => boolean) {
    this.probe = probe
  }

  has(name: string): boolean {
    const value = featureNames[name]
    return value === undefined ? false : this.probe(value)
  }
}

export class GPUSupportedLimits {
  private readonly probe: (index: number) => number

  constructor(probe: (index: number) => number) {
    this.probe = probe
  }

  get(name: string): number {
    const index = limitNames.indexOf(name)
    return index < 0 ? -1 : this.probe(index)
  }
}

function describeError(): string {
  const error = webgpuTakeError()
  return error === '' ? '' : `: ${error}`
}

export class GPUDevice extends GPUObjectBase {
  readonly queue: GPUQueue

  constructor(handle: number, label: string) {
    super(handle, label)
    this.queue = new GPUQueue(webgpuDeviceGetQueue(handle))
  }

  get features(): GPUSupportedFeatures {
    return new GPUSupportedFeatures((feature: number) => webgpuDeviceHasFeature(this.handle, feature))
  }

  get limits(): GPUSupportedLimits {
    return new GPUSupportedLimits((index: number) => webgpuDeviceLimit(this.handle, index))
  }

  /**
   * Lets the implementation run its own callbacks. A browser does this between
   * tasks; a native frame loop calls it once a frame.
   */
  tick(): void {
    webgpuDeviceTick(this.handle)
  }

  /** The oldest message from the driver's error callbacks, or '' when none. */
  takeError(): string {
    return webgpuTakeError()
  }

  createBuffer(descriptor: GPUBufferDescriptor): GPUBuffer {
    const label = descriptor.label !== undefined ? descriptor.label : ''
    const handle = webgpuDeviceCreateBuffer(this.handle, descriptor.size, descriptor.usage, flag(descriptor.mappedAtCreation), label)
    if (handle === 0) throw new Error(`WebGPU: createBuffer failed${describeError()}`)
    return new GPUBuffer(handle, label, descriptor.size)
  }

  createTexture(descriptor: GPUTextureDescriptor): GPUTexture {
    const label = descriptor.label !== undefined ? descriptor.label : ''
    const size = descriptor.size
    const handle = webgpuDeviceCreateTexture(
      this.handle,
      enumValue(textureFormats, descriptor.format, 'texture format'),
      descriptor.usage,
      size.width,
      size.height !== undefined ? size.height : 1,
      size.depthOrArrayLayers !== undefined ? size.depthOrArrayLayers : 1,
      descriptor.mipLevelCount !== undefined ? descriptor.mipLevelCount : 1,
      descriptor.sampleCount !== undefined ? descriptor.sampleCount : 1,
      optionalEnum(textureDimensions, descriptor.dimension, 'texture dimension', textureDimensions['2d']),
      label,
    )
    if (handle === 0) throw new Error(`WebGPU: createTexture failed${describeError()}`)
    return new GPUTexture(handle, label)
  }

  createSampler(descriptor?: GPUSamplerDescriptor): GPUSampler {
    const given: GPUSamplerDescriptor = descriptor !== undefined ? descriptor : {}
    const label = given.label !== undefined ? given.label : ''
    const clampToEdge = addressModes['clamp-to-edge']
    const nearest = filterModes['nearest']
    const handle = webgpuDeviceCreateSampler(
      this.handle,
      optionalEnum(addressModes, given.addressModeU, 'address mode', clampToEdge),
      optionalEnum(addressModes, given.addressModeV, 'address mode', clampToEdge),
      optionalEnum(addressModes, given.addressModeW, 'address mode', clampToEdge),
      optionalEnum(filterModes, given.magFilter, 'filter mode', nearest),
      optionalEnum(filterModes, given.minFilter, 'filter mode', nearest),
      optionalEnum(mipmapFilterModes, given.mipmapFilter, 'mipmap filter mode', mipmapFilterModes['nearest']),
      given.lodMinClamp !== undefined ? given.lodMinClamp : 0,
      given.lodMaxClamp !== undefined ? given.lodMaxClamp : 32,
      optionalEnum(compareFunctions, given.compare, 'compare function', 0),
      given.maxAnisotropy !== undefined ? given.maxAnisotropy : 1,
      label,
    )
    if (handle === 0) throw new Error(`WebGPU: createSampler failed${describeError()}`)
    return new GPUSampler(handle, label)
  }

  createShaderModule(descriptor: GPUShaderModuleDescriptor): GPUShaderModule {
    const label = descriptor.label !== undefined ? descriptor.label : ''
    const handle = webgpuDeviceCreateShaderModule(this.handle, descriptor.code, label)
    if (handle === 0) throw new Error(`WebGPU: createShaderModule failed${describeError()}`)
    return new GPUShaderModule(handle, label)
  }

  createBindGroupLayout(descriptor: GPUBindGroupLayoutDescriptor): GPUBindGroupLayout {
    const label = descriptor.label !== undefined ? descriptor.label : ''
    webgpuBglBegin()
    for (const entry of descriptor.entries) {
      if (entry.buffer !== undefined) {
        const buffer = entry.buffer
        webgpuBglBuffer(
          entry.binding,
          entry.visibility,
          optionalEnum(bufferBindingTypes, buffer.type, 'buffer binding type', bufferBindingTypes['uniform']),
          flag(buffer.hasDynamicOffset),
          buffer.minBindingSize !== undefined ? buffer.minBindingSize : 0,
        )
      } else if (entry.sampler !== undefined) {
        webgpuBglSampler(
          entry.binding,
          entry.visibility,
          optionalEnum(samplerBindingTypes, entry.sampler.type, 'sampler binding type', samplerBindingTypes['filtering']),
        )
      } else if (entry.texture !== undefined) {
        const texture = entry.texture
        webgpuBglTexture(
          entry.binding,
          entry.visibility,
          optionalEnum(textureSampleTypes, texture.sampleType, 'texture sample type', textureSampleTypes['float']),
          optionalEnum(textureViewDimensions, texture.viewDimension, 'texture view dimension', textureViewDimensions['2d']),
          flag(texture.multisampled),
        )
      } else if (entry.storageTexture !== undefined) {
        const storage = entry.storageTexture
        webgpuBglStorageTexture(
          entry.binding,
          entry.visibility,
          optionalEnum(storageTextureAccesses, storage.access, 'storage texture access', storageTextureAccesses['write-only']),
          enumValue(textureFormats, storage.format, 'texture format'),
          optionalEnum(textureViewDimensions, storage.viewDimension, 'texture view dimension', textureViewDimensions['2d']),
        )
      } else {
        throw new TypeError(`WebGPU: bind group layout entry ${entry.binding} names no resource kind`)
      }
    }
    const handle = webgpuDeviceCreateBindGroupLayout(this.handle, label)
    if (handle === 0) throw new Error(`WebGPU: createBindGroupLayout failed${describeError()}`)
    return new GPUBindGroupLayout(handle, label)
  }

  createBindGroup(descriptor: GPUBindGroupDescriptor): GPUBindGroup {
    const label = descriptor.label !== undefined ? descriptor.label : ''
    webgpuBgBegin()
    for (const entry of descriptor.entries) {
      const resource = entry.resource
      if (resource instanceof GPUSampler) {
        webgpuBgSampler(entry.binding, resource.handle)
      } else if (resource instanceof GPUTextureView) {
        webgpuBgTextureView(entry.binding, resource.handle)
      } else {
        const binding = resource as GPUBufferBinding
        webgpuBgBuffer(
          entry.binding,
          binding.buffer.handle,
          binding.offset !== undefined ? binding.offset : 0,
          binding.size !== undefined ? binding.size : -1,
        )
      }
    }
    const handle = webgpuDeviceCreateBindGroup(this.handle, descriptor.layout.handle, label)
    if (handle === 0) throw new Error(`WebGPU: createBindGroup failed${describeError()}`)
    return new GPUBindGroup(handle, label)
  }

  createPipelineLayout(descriptor: GPUPipelineLayoutDescriptor): GPUPipelineLayout {
    const label = descriptor.label !== undefined ? descriptor.label : ''
    webgpuPlBegin()
    for (const layout of descriptor.bindGroupLayouts) webgpuPlAdd(layout.handle)
    const handle = webgpuDeviceCreatePipelineLayout(this.handle, label)
    if (handle === 0) throw new Error(`WebGPU: createPipelineLayout failed${describeError()}`)
    return new GPUPipelineLayout(handle, label)
  }

  createRenderPipeline(descriptor: GPURenderPipelineDescriptor): GPURenderPipeline {
    const label = descriptor.label !== undefined ? descriptor.label : ''
    webgpuRplBegin()

    const vertex = descriptor.vertex
    webgpuRplVertex(vertex.module.handle, vertex.entryPoint !== undefined ? vertex.entryPoint : '')
    if (vertex.constants !== undefined) {
      for (const key of Object.keys(vertex.constants)) webgpuRplConstant(key, vertex.constants[key])
    }
    if (vertex.buffers !== undefined) {
      for (const buffer of vertex.buffers) {
        webgpuRplVertexBuffer(buffer.arrayStride, optionalEnum(vertexStepModes, buffer.stepMode, 'vertex step mode', vertexStepModes['vertex']))
        for (const attribute of buffer.attributes) {
          webgpuRplVertexAttribute(enumValue(vertexFormats, attribute.format, 'vertex format'), attribute.offset, attribute.shaderLocation)
        }
      }
    }

    const primitive: GPUPrimitiveState = descriptor.primitive !== undefined ? descriptor.primitive : {}
    webgpuRplPrimitive(
      optionalEnum(primitiveTopologies, primitive.topology, 'primitive topology', primitiveTopologies['triangle-list']),
      optionalEnum(indexFormats, primitive.stripIndexFormat, 'index format', 0),
      optionalEnum(frontFaces, primitive.frontFace, 'front face', frontFaces['ccw']),
      optionalEnum(cullModes, primitive.cullMode, 'cull mode', cullModes['none']),
      flag(primitive.unclippedDepth),
    )

    if (descriptor.depthStencil !== undefined) {
      const depth = descriptor.depthStencil
      webgpuRplDepthStencil(
        enumValue(textureFormats, depth.format, 'texture format'),
        flag(depth.depthWriteEnabled),
        optionalEnum(compareFunctions, depth.depthCompare, 'compare function', compareFunctions['always']),
        depth.stencilReadMask !== undefined ? depth.stencilReadMask : 0xffffffff,
        depth.stencilWriteMask !== undefined ? depth.stencilWriteMask : 0xffffffff,
        depth.depthBias !== undefined ? depth.depthBias : 0,
        depth.depthBiasSlopeScale !== undefined ? depth.depthBiasSlopeScale : 0,
        depth.depthBiasClamp !== undefined ? depth.depthBiasClamp : 0,
      )
      stageStencilFace(0, depth.stencilFront)
      stageStencilFace(1, depth.stencilBack)
    }

    const multisample: GPUMultisampleState = descriptor.multisample !== undefined ? descriptor.multisample : {}
    webgpuRplMultisample(
      multisample.count !== undefined ? multisample.count : 1,
      multisample.mask !== undefined ? multisample.mask : -1,
      flag(multisample.alphaToCoverageEnabled),
    )

    if (descriptor.fragment !== undefined) {
      const fragment = descriptor.fragment
      webgpuRplFragment(fragment.module.handle, fragment.entryPoint !== undefined ? fragment.entryPoint : '')
      for (const target of fragment.targets) {
        const blend = target.blend
        const color: GPUBlendComponent = blend !== undefined ? blend.color : {}
        const alpha: GPUBlendComponent = blend !== undefined ? blend.alpha : {}
        webgpuRplColorTarget(
          enumValue(textureFormats, target.format, 'texture format'),
          target.writeMask !== undefined ? target.writeMask : GPUColorWrite.ALL,
          blend !== undefined ? 1 : 0,
          optionalEnum(blendOperations, color.operation, 'blend operation', blendOperations['add']),
          optionalEnum(blendFactors, color.srcFactor, 'blend factor', blendFactors['one']),
          optionalEnum(blendFactors, color.dstFactor, 'blend factor', blendFactors['zero']),
          optionalEnum(blendOperations, alpha.operation, 'blend operation', blendOperations['add']),
          optionalEnum(blendFactors, alpha.srcFactor, 'blend factor', blendFactors['one']),
          optionalEnum(blendFactors, alpha.dstFactor, 'blend factor', blendFactors['zero']),
        )
      }
      if (fragment.constants !== undefined) {
        for (const key of Object.keys(fragment.constants)) webgpuRplConstant(key, fragment.constants[key])
      }
    }

    const layout = descriptor.layout !== undefined && descriptor.layout !== 'auto' ? (descriptor.layout as GPUPipelineLayout).handle : 0
    const handle = webgpuDeviceCreateRenderPipeline(this.handle, layout, label)
    if (handle === 0) throw new Error(`WebGPU: createRenderPipeline failed${describeError()}`)
    return new GPURenderPipeline(handle, label)
  }

  createComputePipeline(descriptor: GPUComputePipelineDescriptor): GPUComputePipeline {
    const label = descriptor.label !== undefined ? descriptor.label : ''
    webgpuCplBegin()
    webgpuCplCompute(descriptor.compute.module.handle, descriptor.compute.entryPoint !== undefined ? descriptor.compute.entryPoint : '')
    if (descriptor.compute.constants !== undefined) {
      for (const key of Object.keys(descriptor.compute.constants)) webgpuCplConstant(key, descriptor.compute.constants[key])
    }
    const layout = descriptor.layout !== undefined && descriptor.layout !== 'auto' ? (descriptor.layout as GPUPipelineLayout).handle : 0
    const handle = webgpuDeviceCreateComputePipeline(this.handle, layout, label)
    if (handle === 0) throw new Error(`WebGPU: createComputePipeline failed${describeError()}`)
    return new GPUComputePipeline(handle, label)
  }

  createCommandEncoder(descriptor?: { label?: string }): GPUCommandEncoder {
    const label = descriptor !== undefined && descriptor.label !== undefined ? descriptor.label : ''
    const handle = webgpuDeviceCreateCommandEncoder(this.handle, label)
    if (handle === 0) throw new Error(`WebGPU: createCommandEncoder failed${describeError()}`)
    return new GPUCommandEncoder(handle, label)
  }

  destroy(): void {
    this.queue.release()
    this.release()
  }
}

function stageStencilFace(face: number, state: GPUStencilFaceState | undefined): void {
  const given: GPUStencilFaceState = state !== undefined ? state : {}
  webgpuRplStencilFace(
    face,
    optionalEnum(compareFunctions, given.compare, 'compare function', compareFunctions['always']),
    optionalEnum(stencilOperations, given.failOp, 'stencil operation', stencilOperations['keep']),
    optionalEnum(stencilOperations, given.depthFailOp, 'stencil operation', stencilOperations['keep']),
    optionalEnum(stencilOperations, given.passOp, 'stencil operation', stencilOperations['keep']),
  )
}

export class GPUQueue extends GPUObjectBase {
  constructor(handle: number) {
    super(handle, 'queue')
  }

  /**
   * One branch per array kind rather than one call with the union, because the
   * compiler keeps an array as a native carrier only where its type at the
   * call site is one concrete kind. Passing the union through would box every
   * element on the way to the driver -- the whole cost this package exists to
   * avoid -- so the narrowing is the optimisation, not the ceremony it looks
   * like.
   */
  writeBuffer(buffer: GPUBuffer, bufferOffset: number, data: GPUNumericArray): void {
    const queue = this.handle
    const target = buffer.handle
    if (data instanceof Float32Array) webgpuQueueWriteBuffer(queue, target, bufferOffset, ELEMENT_F32, data)
    else if (data instanceof Uint32Array) webgpuQueueWriteBuffer(queue, target, bufferOffset, ELEMENT_U32, data)
    else if (data instanceof Uint16Array) webgpuQueueWriteBuffer(queue, target, bufferOffset, ELEMENT_U16, data)
    else if (data instanceof Uint8Array) webgpuQueueWriteBuffer(queue, target, bufferOffset, ELEMENT_U8, data)
    else if (data instanceof Int32Array) webgpuQueueWriteBuffer(queue, target, bufferOffset, ELEMENT_I32, data)
    else if (data instanceof Int16Array) webgpuQueueWriteBuffer(queue, target, bufferOffset, ELEMENT_I16, data)
    else if (data instanceof Int8Array) webgpuQueueWriteBuffer(queue, target, bufferOffset, ELEMENT_I8, data)
    else if (data instanceof Float64Array) webgpuQueueWriteBuffer(queue, target, bufferOffset, ELEMENT_F64, data)
    else webgpuQueueWriteBuffer(queue, target, bufferOffset, ELEMENT_F32, data)
  }

  /** Narrowed per array kind for the reason `writeBuffer` explains. */
  writeTexture(destination: GPUTexelCopyTextureInfo, data: GPUNumericArray, layout: GPUTexelCopyBufferLayout, size: GPUExtent3DDict): void {
    const origin: GPUOrigin3DDict = destination.origin !== undefined ? destination.origin : {}
    const queue = this.handle
    const texture = destination.texture.handle
    const mipLevel = destination.mipLevel !== undefined ? destination.mipLevel : 0
    const x = origin.x !== undefined ? origin.x : 0
    const y = origin.y !== undefined ? origin.y : 0
    const z = origin.z !== undefined ? origin.z : 0
    const aspect = optionalEnum(textureAspects, destination.aspect, 'texture aspect', textureAspects['all'])
    const bytesPerRow = layout.bytesPerRow
    const rowsPerImage = layout.rowsPerImage !== undefined ? layout.rowsPerImage : 0
    const width = size.width
    const height = size.height !== undefined ? size.height : 1
    const depth = size.depthOrArrayLayers !== undefined ? size.depthOrArrayLayers : 1
    if (data instanceof Float32Array) {
      webgpuQueueWriteTexture(queue, texture, mipLevel, x, y, z, aspect, bytesPerRow, rowsPerImage, width, height, depth, ELEMENT_F32, data)
    } else if (data instanceof Uint32Array) {
      webgpuQueueWriteTexture(queue, texture, mipLevel, x, y, z, aspect, bytesPerRow, rowsPerImage, width, height, depth, ELEMENT_U32, data)
    } else if (data instanceof Uint16Array) {
      webgpuQueueWriteTexture(queue, texture, mipLevel, x, y, z, aspect, bytesPerRow, rowsPerImage, width, height, depth, ELEMENT_U16, data)
    } else if (data instanceof Uint8Array) {
      webgpuQueueWriteTexture(queue, texture, mipLevel, x, y, z, aspect, bytesPerRow, rowsPerImage, width, height, depth, ELEMENT_U8, data)
    } else if (data instanceof Int32Array) {
      webgpuQueueWriteTexture(queue, texture, mipLevel, x, y, z, aspect, bytesPerRow, rowsPerImage, width, height, depth, ELEMENT_I32, data)
    } else if (data instanceof Int16Array) {
      webgpuQueueWriteTexture(queue, texture, mipLevel, x, y, z, aspect, bytesPerRow, rowsPerImage, width, height, depth, ELEMENT_I16, data)
    } else if (data instanceof Int8Array) {
      webgpuQueueWriteTexture(queue, texture, mipLevel, x, y, z, aspect, bytesPerRow, rowsPerImage, width, height, depth, ELEMENT_I8, data)
    } else if (data instanceof Float64Array) {
      webgpuQueueWriteTexture(queue, texture, mipLevel, x, y, z, aspect, bytesPerRow, rowsPerImage, width, height, depth, ELEMENT_F64, data)
    } else {
      webgpuQueueWriteTexture(queue, texture, mipLevel, x, y, z, aspect, bytesPerRow, rowsPerImage, width, height, depth, ELEMENT_F32, data)
    }
  }

  submit(commandBuffers: GPUCommandBuffer[]): void {
    if (commandBuffers.length === 1) {
      const commands = commandBuffers[0]
      if (!webgpuQueueSubmit(this.handle, commands.handle)) throw new Error('WebGPU: invalid or already submitted command buffer')
      commands.release()
      return
    }
    const handles = new Float64Array(commandBuffers.length)
    for (let i = 0; i < commandBuffers.length; ++i) handles[i] = commandBuffers[i].handle
    if (!webgpuQueueSubmitBatch(this.handle, handles)) throw new Error('WebGPU: invalid command buffer batch')
    for (const commands of commandBuffers) commands.release()
  }

  /** Resolved: the host waited for the submitted work to finish. */
  onSubmittedWorkDone(): Promise<void> {
    webgpuQueueWorkDone(this.handle)
    return Promise.resolve()
  }
}

export class GPUBuffer extends GPUObjectBase {
  readonly size: number

  constructor(handle: number, label: string, size: number) {
    super(handle, label)
    this.size = size
  }

  get usage(): number {
    return webgpuBufferUsage(this.handle)
  }

  /**
   * Resolved: the host mapped and waited. The range is then read and written
   * through the typed accessors below rather than through `getMappedRange`,
   * which hands a browser an ArrayBuffer aliasing driver memory -- a thing a
   * program whose arrays are owned values has no way to be handed.
   */
  mapAsync(mode: number, offset?: number, size?: number): Promise<void> {
    const ok = webgpuBufferMapSync(this.handle, mode, offset !== undefined ? offset : 0, size !== undefined ? size : -1)
    if (!ok) throw new Error(`WebGPU: mapAsync failed${describeError()}`)
    return Promise.resolve()
  }

  readFloat32(index: number): number {
    return webgpuBufferMappedRead(this.handle, ELEMENT_F32, index)
  }

  readUint32(index: number): number {
    return webgpuBufferMappedRead(this.handle, ELEMENT_U32, index)
  }

  readInt32(index: number): number {
    return webgpuBufferMappedRead(this.handle, ELEMENT_I32, index)
  }

  readUint8(index: number): number {
    return webgpuBufferMappedRead(this.handle, ELEMENT_U8, index)
  }

  writeFloat32(index: number, value: number): void {
    webgpuBufferMappedWrite(this.handle, ELEMENT_F32, index, value)
  }

  writeUint32(index: number, value: number): void {
    webgpuBufferMappedWrite(this.handle, ELEMENT_U32, index, value)
  }

  /** The mapped range as a plain array of `count` 32-bit floats. */
  readFloat32Array(count: number): number[] {
    const values: number[] = []
    for (let index = 0; index < count; index++) values.push(webgpuBufferMappedRead(this.handle, ELEMENT_F32, index))
    return values
  }

  /** The mapped range as a plain array of `count` 32-bit unsigned integers. */
  readUint32Array(count: number): number[] {
    const values: number[] = []
    for (let index = 0; index < count; index++) values.push(webgpuBufferMappedRead(this.handle, ELEMENT_U32, index))
    return values
  }

  unmap(): void {
    webgpuBufferUnmap(this.handle)
  }

  destroy(): void {
    webgpuBufferDestroy(this.handle)
    this.release()
  }
}

export class GPUTexture extends GPUObjectBase {
  get width(): number {
    return webgpuTextureWidth(this.handle)
  }

  get height(): number {
    return webgpuTextureHeight(this.handle)
  }

  get depthOrArrayLayers(): number {
    return webgpuTextureDepthOrArrayLayers(this.handle)
  }

  get mipLevelCount(): number {
    return webgpuTextureMipLevelCount(this.handle)
  }

  get sampleCount(): number {
    return webgpuTextureSampleCount(this.handle)
  }

  createView(descriptor?: GPUTextureViewDescriptor): GPUTextureView {
    const given: GPUTextureViewDescriptor = descriptor !== undefined ? descriptor : {}
    const label = given.label !== undefined ? given.label : ''
    const handle = webgpuTextureCreateView(
      this.handle,
      optionalEnum(textureFormats, given.format, 'texture format', 0),
      optionalEnum(textureViewDimensions, given.dimension, 'texture view dimension', 0),
      optionalEnum(textureAspects, given.aspect, 'texture aspect', textureAspects['all']),
      given.baseMipLevel !== undefined ? given.baseMipLevel : 0,
      given.mipLevelCount !== undefined ? given.mipLevelCount : -1,
      given.baseArrayLayer !== undefined ? given.baseArrayLayer : 0,
      given.arrayLayerCount !== undefined ? given.arrayLayerCount : -1,
      label,
    )
    if (handle === 0) throw new Error(`WebGPU: createView failed${describeError()}`)
    return new GPUTextureView(handle, label)
  }

  destroy(): void {
    webgpuTextureDestroy(this.handle)
    this.release()
  }
}

export class GPUTextureView extends GPUObjectBase {}
export class GPUSampler extends GPUObjectBase {}
export class GPUBindGroupLayout extends GPUObjectBase {}
export class GPUBindGroup extends GPUObjectBase {}
export class GPUPipelineLayout extends GPUObjectBase {}
export class GPUCommandBuffer extends GPUObjectBase {}

export class GPUShaderModule extends GPUObjectBase {
  /**
   * The driver's diagnostics for this module, '' when it had none. An
   * implementation that does not answer for compiled modules reports a WGSL
   * error through the device instead; `GPUDevice.takeError` has it.
   */
  get messages(): string {
    return webgpuShaderModuleMessages(this.handle)
  }
}

export class GPURenderPipeline extends GPUObjectBase {
  getBindGroupLayout(index: number): GPUBindGroupLayout {
    const handle = webgpuRenderPipelineBindGroupLayout(this.handle, index)
    if (handle === 0) throw new Error(`WebGPU: getBindGroupLayout(${index}) failed${describeError()}`)
    return new GPUBindGroupLayout(handle, `${this.label} layout ${index}`)
  }
}

export class GPUComputePipeline extends GPUObjectBase {
  getBindGroupLayout(index: number): GPUBindGroupLayout {
    const handle = webgpuComputePipelineBindGroupLayout(this.handle, index)
    if (handle === 0) throw new Error(`WebGPU: getBindGroupLayout(${index}) failed${describeError()}`)
    return new GPUBindGroupLayout(handle, `${this.label} layout ${index}`)
  }
}

export class GPUCommandEncoder extends GPUObjectBase {
  beginRenderPass(descriptor: GPURenderPassDescriptor): GPURenderPassEncoder {
    const label = descriptor.label !== undefined ? descriptor.label : ''
    webgpuPassBegin()
    for (const attachment of descriptor.colorAttachments) {
      const clear = attachment.clearValue
      let r = 0
      let g = 0
      let b = 0
      let a = 1
      if (clear !== undefined) {
        if (Array.isArray(clear)) {
          r = clear.length > 0 ? clear[0] : 0
          g = clear.length > 1 ? clear[1] : 0
          b = clear.length > 2 ? clear[2] : 0
          a = clear.length > 3 ? clear[3] : 1
        } else {
          r = clear.r
          g = clear.g
          b = clear.b
          a = clear.a
        }
      }
      webgpuPassColorAttachment(
        attachment.view.handle,
        attachment.resolveTarget !== undefined ? attachment.resolveTarget.handle : 0,
        enumValue(loadOps, attachment.loadOp, 'load op'),
        enumValue(storeOps, attachment.storeOp, 'store op'),
        r,
        g,
        b,
        a,
        attachment.depthSlice !== undefined ? attachment.depthSlice : -1,
      )
    }
    if (descriptor.depthStencilAttachment !== undefined) {
      const depth = descriptor.depthStencilAttachment
      webgpuPassDepthAttachment(
        depth.view.handle,
        optionalEnum(loadOps, depth.depthLoadOp, 'load op', 0),
        optionalEnum(storeOps, depth.depthStoreOp, 'store op', 0),
        depth.depthClearValue !== undefined ? depth.depthClearValue : 1,
        flag(depth.depthReadOnly),
        optionalEnum(loadOps, depth.stencilLoadOp, 'load op', 0),
        optionalEnum(storeOps, depth.stencilStoreOp, 'store op', 0),
        depth.stencilClearValue !== undefined ? depth.stencilClearValue : 0,
        flag(depth.stencilReadOnly),
      )
    }
    const handle = webgpuEncoderBeginRenderPass(this.handle, label)
    if (handle === 0) throw new Error(`WebGPU: beginRenderPass failed${describeError()}`)
    return new GPURenderPassEncoder(handle, label)
  }

  beginComputePass(descriptor?: { label?: string }): GPUComputePassEncoder {
    const label = descriptor !== undefined && descriptor.label !== undefined ? descriptor.label : ''
    const handle = webgpuEncoderBeginComputePass(this.handle, label)
    if (handle === 0) throw new Error(`WebGPU: beginComputePass failed${describeError()}`)
    return new GPUComputePassEncoder(handle, label)
  }

  copyBufferToBuffer(source: GPUBuffer, sourceOffset: number, destination: GPUBuffer, destinationOffset: number, size: number): void {
    webgpuEncoderCopyBufferToBuffer(this.handle, source.handle, sourceOffset, destination.handle, destinationOffset, size)
  }

  copyBufferToTexture(source: GPUTexelCopyBufferInfo, destination: GPUTexelCopyTextureInfo, size: GPUExtent3DDict): void {
    const origin: GPUOrigin3DDict = destination.origin !== undefined ? destination.origin : {}
    webgpuEncoderCopyBufferToTexture(
      this.handle,
      source.buffer.handle,
      source.offset !== undefined ? source.offset : 0,
      source.bytesPerRow,
      source.rowsPerImage !== undefined ? source.rowsPerImage : 0,
      destination.texture.handle,
      destination.mipLevel !== undefined ? destination.mipLevel : 0,
      origin.x !== undefined ? origin.x : 0,
      origin.y !== undefined ? origin.y : 0,
      origin.z !== undefined ? origin.z : 0,
      optionalEnum(textureAspects, destination.aspect, 'texture aspect', textureAspects['all']),
      size.width,
      size.height !== undefined ? size.height : 1,
      size.depthOrArrayLayers !== undefined ? size.depthOrArrayLayers : 1,
    )
  }

  copyTextureToBuffer(source: GPUTexelCopyTextureInfo, destination: GPUTexelCopyBufferInfo, size: GPUExtent3DDict): void {
    const origin: GPUOrigin3DDict = source.origin !== undefined ? source.origin : {}
    webgpuEncoderCopyTextureToBuffer(
      this.handle,
      source.texture.handle,
      source.mipLevel !== undefined ? source.mipLevel : 0,
      origin.x !== undefined ? origin.x : 0,
      origin.y !== undefined ? origin.y : 0,
      origin.z !== undefined ? origin.z : 0,
      optionalEnum(textureAspects, source.aspect, 'texture aspect', textureAspects['all']),
      destination.buffer.handle,
      destination.offset !== undefined ? destination.offset : 0,
      destination.bytesPerRow,
      destination.rowsPerImage !== undefined ? destination.rowsPerImage : 0,
      size.width,
      size.height !== undefined ? size.height : 1,
      size.depthOrArrayLayers !== undefined ? size.depthOrArrayLayers : 1,
    )
  }

  finish(descriptor?: { label?: string }): GPUCommandBuffer {
    const label = descriptor !== undefined && descriptor.label !== undefined ? descriptor.label : ''
    const handle = webgpuEncoderFinish(this.handle, label)
    if (handle === 0) throw new Error(`WebGPU: finish failed${describeError()}`)
    // The encoder is spent once it has been finished.
    this.release()
    return new GPUCommandBuffer(handle, label)
  }
}

export class GPURenderPassEncoder extends GPUObjectBase {
  setPipeline(pipeline: GPURenderPipeline): void {
    webgpuRenderPassSetPipeline(this.handle, pipeline.handle)
  }

  setBindGroup(index: number, bindGroup: GPUBindGroup): void {
    webgpuRenderPassSetBindGroup(this.handle, index, bindGroup.handle)
  }

  setVertexBuffer(slot: number, buffer: GPUBuffer, offset?: number, size?: number): void {
    webgpuRenderPassSetVertexBuffer(this.handle, slot, buffer.handle, offset !== undefined ? offset : 0, size !== undefined ? size : -1)
  }

  setIndexBuffer(buffer: GPUBuffer, format: string, offset?: number, size?: number): void {
    webgpuRenderPassSetIndexBuffer(
      this.handle,
      buffer.handle,
      enumValue(indexFormats, format, 'index format'),
      offset !== undefined ? offset : 0,
      size !== undefined ? size : -1,
    )
  }

  draw(vertexCount: number, instanceCount?: number, firstVertex?: number, firstInstance?: number): void {
    webgpuRenderPassDraw(
      this.handle,
      vertexCount,
      instanceCount !== undefined ? instanceCount : 1,
      firstVertex !== undefined ? firstVertex : 0,
      firstInstance !== undefined ? firstInstance : 0,
    )
  }

  drawIndexed(indexCount: number, instanceCount?: number, firstIndex?: number, baseVertex?: number, firstInstance?: number): void {
    webgpuRenderPassDrawIndexed(
      this.handle,
      indexCount,
      instanceCount !== undefined ? instanceCount : 1,
      firstIndex !== undefined ? firstIndex : 0,
      baseVertex !== undefined ? baseVertex : 0,
      firstInstance !== undefined ? firstInstance : 0,
    )
  }

  setViewport(x: number, y: number, width: number, height: number, minDepth: number, maxDepth: number): void {
    webgpuRenderPassSetViewport(this.handle, x, y, width, height, minDepth, maxDepth)
  }

  setScissorRect(x: number, y: number, width: number, height: number): void {
    webgpuRenderPassSetScissorRect(this.handle, x, y, width, height)
  }

  setBlendConstant(color: GPUColorDict): void {
    webgpuRenderPassSetBlendConstant(this.handle, color.r, color.g, color.b, color.a)
  }

  setStencilReference(reference: number): void {
    webgpuRenderPassSetStencilReference(this.handle, reference)
  }

  end(): void {
    webgpuRenderPassEnd(this.handle)
    this.release()
  }
}

export class GPUComputePassEncoder extends GPUObjectBase {
  setPipeline(pipeline: GPUComputePipeline): void {
    webgpuComputePassSetPipeline(this.handle, pipeline.handle)
  }

  setBindGroup(index: number, bindGroup: GPUBindGroup): void {
    webgpuComputePassSetBindGroup(this.handle, index, bindGroup.handle)
  }

  dispatchWorkgroups(x: number, y?: number, z?: number): void {
    webgpuComputePassDispatchWorkgroups(this.handle, x, y !== undefined ? y : 1, z !== undefined ? z : 1)
  }

  end(): void {
    webgpuComputePassEnd(this.handle)
    this.release()
  }
}

// --- the canvas and its context ------------------------------------------------------------------
//
// A browser gets its surface from a canvas element. A native program gets it
// from the window it already has: `WinView.handle` on the Windows target, the
// CAMetalLayer on Apple's. `createNativeWebGPUCanvas` is the only call in this
// file with no counterpart on the web, and it is the only one a program has to
// write differently.

function requireHandle(value: number): void {
  if (!Number.isSafeInteger(value) || value <= 0) throw new RangeError('WebGPU: invalid native handle')
}

function checkSize(width: number, height: number): void {
  if (!Number.isInteger(width) || !Number.isInteger(height) || width <= 0 || height <= 0 ||
      width > 0xffffffff || height > 0xffffffff) throw new RangeError('WebGPU: invalid surface dimensions')
}

export class GPUCanvasContext {
  private surface: number
  private surfaceWidth: number
  private surfaceHeight: number
  private device: GPUDevice | null = null
  private configuredFormat = 0
  private usage = 0
  private alphaMode = 0
  private presentMode = 0
  private currentTexture: GPUTexture | null = null

  constructor(surface: number, width: number = 1, height: number = 1) {
    requireHandle(surface)
    checkSize(width, height)
    this.surface = surface
    this.surfaceWidth = width
    this.surfaceHeight = height
  }

  get disposed(): boolean { return this.surface === 0 }
  get width(): number { return this.surfaceWidth }
  get height(): number { return this.surfaceHeight }

  get handle(): number {
    if (this.disposed) throw new Error('WebGPU: canvas has been disposed')
    return this.surface
  }

  configure(configuration: GPUCanvasConfiguration): void {
    this.applyConfiguration(
      configuration.device,
      enumValue(textureFormats, configuration.format, 'texture format'),
      configuration.usage !== undefined ? configuration.usage : GPUTextureUsage.RENDER_ATTACHMENT,
      configuration.width !== undefined ? configuration.width : this.surfaceWidth,
      configuration.height !== undefined ? configuration.height : this.surfaceHeight,
      optionalEnum(compositeAlphaModes, configuration.alphaMode, 'alpha mode', compositeAlphaModes['opaque']),
      optionalEnum(presentModes, configuration.presentMode, 'present mode', presentModes['fifo']),
    )
  }

  private applyConfiguration(device: GPUDevice, format: number, usage: number, width: number,
                             height: number, alphaMode: number, presentMode: number): void {
    const surface = this.handle
    requireHandle(device.handle)
    checkSize(width, height)
    this.unconfigure()
    if (!webgpuSurfaceConfigure(surface, device.handle, format, usage, width, height, alphaMode, presentMode)) {
      throw new Error('WebGPU: surface configuration failed')
    }
    this.device = device
    this.configuredFormat = format
    this.usage = usage
    this.surfaceWidth = width
    this.surfaceHeight = height
    this.alphaMode = alphaMode
    this.presentMode = presentMode
  }

  private releaseTexture(): void {
    if (this.currentTexture !== null) {
      this.currentTexture.release()
      this.currentTexture = null
    }
  }

  unconfigure(): void {
    const surface = this.handle
    if (this.device === null) return
    this.releaseTexture()
    this.device = null
    webgpuSurfaceUnconfigure(surface)
  }

  resize(width: number, height: number): void {
    if (this.disposed) throw new Error('WebGPU: canvas has been disposed')
    checkSize(width, height)
    if (this.device === null) {
      this.surfaceWidth = width
      this.surfaceHeight = height
      return
    }
    this.applyConfiguration(this.device, this.configuredFormat, this.usage, width, height, this.alphaMode, this.presentMode)
  }

  getCurrentTexture(): GPUTexture {
    const surface = this.handle
    if (this.device === null) throw new Error('WebGPU: surface is not configured')
    if (this.currentTexture !== null) return this.currentTexture
    const handle = webgpuSurfaceCurrentTexture(surface)
    if (handle === 0) throw new Error('WebGPU: the surface has no current texture; it needs reconfiguring')
    requireHandle(handle)
    this.currentTexture = new GPUTexture(handle, 'surface')
    return this.currentTexture
  }

  present(): void {
    const surface = this.handle
    if (this.currentTexture === null) throw new Error('WebGPU: no current texture to present')
    const presented = webgpuSurfacePresent(surface)
    this.releaseTexture()
    if (!presented) throw new Error('WebGPU: surface presentation failed')
  }

  dispose(): void {
    if (this.disposed) return
    this.unconfigure()
    webgpuRelease(this.surface)
    this.surface = 0
  }
}

export class NativeGPUCanvas {
  private readonly context: GPUCanvasContext

  constructor(surface: number, width: number, height: number) {
    this.context = new GPUCanvasContext(surface, width, height)
  }

  get width(): number { return this.context.width }
  get height(): number { return this.context.height }
  set width(value: number) { this.context.resize(value, this.context.height) }
  set height(value: number) { this.context.resize(this.context.width, value) }
  get disposed(): boolean { return this.context.disposed }
  get handle(): number { return this.context.handle }

  getContext(kind: string): GPUCanvasContext | null {
    if (this.disposed) throw new Error('WebGPU: canvas has been disposed')
    return kind === 'webgpu' ? this.context : null
  }

  dispose(): void { this.context.dispose() }
}

// --- the entry point -------------------------------------------------------------------------------

let sharedInstance = 0

function instance(): number {
  if (sharedInstance === 0) {
    sharedInstance = webgpuCreateInstance()
    if (sharedInstance === 0) throw new Error('WebGPU: no implementation could be created')
  }
  return sharedInstance
}

/** `navigator.gpu`, for a program that has no navigator. */
export class GPU {
  createCanvas(windowHandle: number, width: number, height: number): NativeGPUCanvas {
    return createNativeWebGPUCanvas(windowHandle, width, height)
  }

  /** Whether this build has a WebGPU implementation at all. */
  get available(): boolean {
    return webgpuAvailable()
  }

  requestAdapter(options?: GPURequestAdapterOptions): Promise<GPUAdapter | null> {
    const preference = options !== undefined ? options.powerPreference : undefined
    const canvas = options !== undefined ? options.compatibleSurface : undefined
    const surface = canvas !== undefined ? canvas.handle : 0
    const handle = webgpuInstanceRequestAdapter(
      instance(),
      surface,
      optionalEnum(powerPreferences, preference, 'power preference', 0),
      flag(options !== undefined ? options.forceFallbackAdapter : false),
    )
    return Promise.resolve(handle === 0 ? null : new GPUAdapter(handle))
  }

  /**
   * The format a surface prefers. The web's version takes no argument because
   * the browser knows the one display; a native program may have a canvas on
   * any of several, so passing one answers for that canvas.
   */
  getPreferredCanvasFormat(canvas?: NativeGPUCanvas, adapter?: GPUAdapter): string {
    if (canvas === undefined && adapter === undefined) return 'bgra8unorm'
    if (canvas === undefined || adapter === undefined) throw new TypeError('WebGPU: supply both canvas and adapter')
    requireHandle(adapter.handle)
    const value = webgpuSurfacePreferredFormat(canvas.handle, adapter.handle)
    for (const name of Object.keys(textureFormats)) {
      if (textureFormats[name] === value) return name
    }
    throw new Error('WebGPU: surface has no supported preferred format')
  }
}

export const gpu = new GPU()

/**
 * A canvas for a native window. `windowHandle` is what the platform view
 * reports: `WinView.handle` (an HWND) on the Windows target, the CAMetalLayer
 * on Apple's.
 */
export function createNativeWebGPUCanvas(windowHandle: number, width: number, height: number): NativeGPUCanvas {
  requireHandle(windowHandle)
  checkSize(width, height)
  const surface = webgpuInstanceCreateSurface(instance(), windowHandle)
  if (surface === 0) throw new Error('WebGPU: could not create a surface for that window handle')
  return new NativeGPUCanvas(surface, width, height)
}
