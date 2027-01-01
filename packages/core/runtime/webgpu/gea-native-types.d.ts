// SPDX-License-Identifier: Apache-2.0
// The host functions webgpu_host.h defines, as the program sees them.
//
// geatsc lowers a call to one of these to a direct C call: the plugin maps
// each name here to its `gea_webgpu_*` counterpart and supplies the preamble
// that declares it. Nothing in this file has an implementation, and nothing
// outside a native build may call one -- src/nativeWebGPU.ts is the only
// caller, and it is what a program uses instead.

// The array kinds the upload entry points accept. The compiler keeps one of
// these as a native carrier only when the argument's type at the call site is
// one concrete kind, which is why src/nativeWebGPU.ts narrows before calling
// rather than passing the union through.
type GeaWebGPUArray =
  | Float32Array
  | Float64Array
  | Int8Array
  | Uint8Array
  | Int16Array
  | Uint16Array
  | Int32Array
  | Uint32Array
  | number[]

declare function webgpuAvailable(): boolean
declare function webgpuCreateInstance(): number
declare function webgpuInstanceCreateSurface(instance: number, windowHandle: number): number
declare function webgpuInstanceRequestAdapter(instance: number, surface: number, powerPreference: number, forceFallbackAdapter: number): number
declare function webgpuAdapterInfo(adapter: number): string
declare function webgpuAdapterHasFeature(adapter: number, feature: number): boolean
declare function webgpuAdapterLimit(adapter: number, limitIndex: number): number
declare function webgpuDeviceDescBegin(): void
declare function webgpuDeviceDescRequireFeature(feature: number): void
declare function webgpuDeviceDescSetLimit(limitIndex: number, value: number): void
declare function webgpuAdapterRequestDevice(adapter: number, label: string): number
declare function webgpuDeviceGetQueue(device: number): number
declare function webgpuDeviceHasFeature(device: number, feature: number): boolean
declare function webgpuDeviceLimit(device: number, limitIndex: number): number
declare function webgpuTakeError(): string
declare function webgpuDeviceTick(device: number): void

declare function webgpuSurfacePreferredFormat(surface: number, adapter: number): number
declare function webgpuSurfaceConfigure(
  surface: number,
  device: number,
  format: number,
  usage: number,
  width: number,
  height: number,
  alphaMode: number,
  presentMode: number,
): boolean
declare function webgpuSurfaceUnconfigure(surface: number): void
declare function webgpuSurfaceCurrentTexture(surface: number): number
declare function webgpuSurfacePresent(surface: number): boolean

declare function webgpuDeviceCreateBuffer(device: number, size: number, usage: number, mappedAtCreation: number, label: string): number
declare function webgpuBufferDestroy(buffer: number): void
declare function webgpuBufferSize(buffer: number): number
declare function webgpuBufferUsage(buffer: number): number
// The typed-array entry points. The plugin declares these as templates over
// the program's array carriers, so a Float32Array reaches the driver without
// being copied through a boxed array first. The adapters synchronously read
// the numeric spans. They retain no JS references and never call back into JS.
/** @gea-host-inert */
declare function webgpuQueueWriteBuffer(queue: number, buffer: number, bufferOffset: number, typeCode: number, values: GeaWebGPUArray): void
/** @gea-host-inert */
declare function webgpuQueueWriteTexture(
  queue: number,
  texture: number,
  mipLevel: number,
  originX: number,
  originY: number,
  originZ: number,
  aspect: number,
  bytesPerRow: number,
  rowsPerImage: number,
  width: number,
  height: number,
  depthOrArrayLayers: number,
  typeCode: number,
  values: GeaWebGPUArray,
): void
declare function webgpuBufferMapSync(buffer: number, mode: number, offset: number, size: number): boolean
declare function webgpuBufferMappedRead(buffer: number, typeCode: number, elementIndex: number): number
declare function webgpuBufferMappedWrite(buffer: number, typeCode: number, elementIndex: number, value: number): void
declare function webgpuBufferUnmap(buffer: number): void

declare function webgpuDeviceCreateTexture(
  device: number,
  format: number,
  usage: number,
  width: number,
  height: number,
  depthOrArrayLayers: number,
  mipLevelCount: number,
  sampleCount: number,
  dimension: number,
  label: string,
): number
declare function webgpuTextureDestroy(texture: number): void
declare function webgpuTextureWidth(texture: number): number
declare function webgpuTextureHeight(texture: number): number
declare function webgpuTextureDepthOrArrayLayers(texture: number): number
declare function webgpuTextureFormat(texture: number): number
declare function webgpuTextureMipLevelCount(texture: number): number
declare function webgpuTextureSampleCount(texture: number): number
declare function webgpuTextureCreateView(
  texture: number,
  format: number,
  dimension: number,
  aspect: number,
  baseMipLevel: number,
  mipLevelCount: number,
  baseArrayLayer: number,
  arrayLayerCount: number,
  label: string,
): number
declare function webgpuDeviceCreateSampler(
  device: number,
  addressModeU: number,
  addressModeV: number,
  addressModeW: number,
  magFilter: number,
  minFilter: number,
  mipmapFilter: number,
  lodMinClamp: number,
  lodMaxClamp: number,
  compare: number,
  maxAnisotropy: number,
  label: string,
): number

declare function webgpuDeviceCreateShaderModule(device: number, code: string, label: string): number
declare function webgpuShaderModuleMessages(module: number): string

declare function webgpuBglBegin(): void
declare function webgpuBglBuffer(binding: number, visibility: number, type: number, hasDynamicOffset: number, minBindingSize: number): void
declare function webgpuBglSampler(binding: number, visibility: number, type: number): void
declare function webgpuBglTexture(binding: number, visibility: number, sampleType: number, viewDimension: number, multisampled: number): void
declare function webgpuBglStorageTexture(binding: number, visibility: number, access: number, format: number, viewDimension: number): void
declare function webgpuDeviceCreateBindGroupLayout(device: number, label: string): number

declare function webgpuBgBegin(): void
declare function webgpuBgBuffer(binding: number, buffer: number, offset: number, size: number): void
declare function webgpuBgSampler(binding: number, sampler: number): void
declare function webgpuBgTextureView(binding: number, view: number): void
declare function webgpuDeviceCreateBindGroup(device: number, layout: number, label: string): number

declare function webgpuPlBegin(): void
declare function webgpuPlAdd(bindGroupLayout: number): void
declare function webgpuDeviceCreatePipelineLayout(device: number, label: string): number

declare function webgpuRplBegin(): void
declare function webgpuRplVertex(module: number, entryPoint: string): void
declare function webgpuRplVertexBuffer(arrayStride: number, stepMode: number): void
declare function webgpuRplVertexAttribute(format: number, offset: number, shaderLocation: number): void
declare function webgpuRplPrimitive(topology: number, stripIndexFormat: number, frontFace: number, cullMode: number, unclippedDepth: number): void
declare function webgpuRplDepthStencil(
  format: number,
  depthWriteEnabled: number,
  depthCompare: number,
  stencilReadMask: number,
  stencilWriteMask: number,
  depthBias: number,
  depthBiasSlopeScale: number,
  depthBiasClamp: number,
): void
declare function webgpuRplStencilFace(face: number, compare: number, failOp: number, depthFailOp: number, passOp: number): void
declare function webgpuRplMultisample(count: number, mask: number, alphaToCoverageEnabled: number): void
declare function webgpuRplFragment(module: number, entryPoint: string): void
declare function webgpuRplColorTarget(
  format: number,
  writeMask: number,
  blendEnabled: number,
  colorOperation: number,
  colorSrcFactor: number,
  colorDstFactor: number,
  alphaOperation: number,
  alphaSrcFactor: number,
  alphaDstFactor: number,
): void
declare function webgpuRplConstant(key: string, value: number): void
declare function webgpuDeviceCreateRenderPipeline(device: number, layout: number, label: string): number
declare function webgpuRenderPipelineBindGroupLayout(pipeline: number, index: number): number

declare function webgpuCplBegin(): void
declare function webgpuCplCompute(module: number, entryPoint: string): void
declare function webgpuCplConstant(key: string, value: number): void
declare function webgpuDeviceCreateComputePipeline(device: number, layout: number, label: string): number
declare function webgpuComputePipelineBindGroupLayout(pipeline: number, index: number): number

declare function webgpuDeviceCreateCommandEncoder(device: number, label: string): number
declare function webgpuPassBegin(): void
declare function webgpuPassColorAttachment(
  view: number,
  resolveTarget: number,
  loadOp: number,
  storeOp: number,
  clearR: number,
  clearG: number,
  clearB: number,
  clearA: number,
  depthSlice: number,
): void
declare function webgpuPassDepthAttachment(
  view: number,
  depthLoadOp: number,
  depthStoreOp: number,
  depthClearValue: number,
  depthReadOnly: number,
  stencilLoadOp: number,
  stencilStoreOp: number,
  stencilClearValue: number,
  stencilReadOnly: number,
): void
declare function webgpuEncoderBeginRenderPass(encoder: number, label: string): number
declare function webgpuEncoderBeginComputePass(encoder: number, label: string): number
declare function webgpuEncoderCopyBufferToBuffer(
  encoder: number,
  source: number,
  sourceOffset: number,
  destination: number,
  destinationOffset: number,
  size: number,
): void
declare function webgpuEncoderCopyBufferToTexture(
  encoder: number,
  buffer: number,
  offset: number,
  bytesPerRow: number,
  rowsPerImage: number,
  texture: number,
  mipLevel: number,
  originX: number,
  originY: number,
  originZ: number,
  aspect: number,
  width: number,
  height: number,
  depthOrArrayLayers: number,
): void
declare function webgpuEncoderCopyTextureToBuffer(
  encoder: number,
  texture: number,
  mipLevel: number,
  originX: number,
  originY: number,
  originZ: number,
  aspect: number,
  buffer: number,
  offset: number,
  bytesPerRow: number,
  rowsPerImage: number,
  width: number,
  height: number,
  depthOrArrayLayers: number,
): void
declare function webgpuEncoderFinish(encoder: number, label: string): number

declare function webgpuRenderPassSetPipeline(pass: number, pipeline: number): void
declare function webgpuRenderPassSetBindGroup(pass: number, index: number, bindGroup: number): void
declare function webgpuRenderPassSetVertexBuffer(pass: number, slot: number, buffer: number, offset: number, size: number): void
declare function webgpuRenderPassSetIndexBuffer(pass: number, buffer: number, format: number, offset: number, size: number): void
declare function webgpuRenderPassDraw(pass: number, vertexCount: number, instanceCount: number, firstVertex: number, firstInstance: number): void
declare function webgpuRenderPassDrawIndexed(
  pass: number,
  indexCount: number,
  instanceCount: number,
  firstIndex: number,
  baseVertex: number,
  firstInstance: number,
): void
declare function webgpuRenderPassSetViewport(pass: number, x: number, y: number, width: number, height: number, minDepth: number, maxDepth: number): void
declare function webgpuRenderPassSetScissorRect(pass: number, x: number, y: number, width: number, height: number): void
declare function webgpuRenderPassSetBlendConstant(pass: number, r: number, g: number, b: number, a: number): void
declare function webgpuRenderPassSetStencilReference(pass: number, reference: number): void
declare function webgpuRenderPassEnd(pass: number): void

declare function webgpuComputePassSetPipeline(pass: number, pipeline: number): void
declare function webgpuComputePassSetBindGroup(pass: number, index: number, bindGroup: number): void
declare function webgpuComputePassDispatchWorkgroups(pass: number, x: number, y: number, z: number): void
declare function webgpuComputePassEnd(pass: number): void

declare function webgpuQueueSubmit(queue: number, commandBuffer: number): boolean
/** @gea-host-inert */
declare function webgpuQueueSubmitBatch(queue: number, handles: Float64Array): boolean
declare function webgpuQueueWorkDone(queue: number): boolean

declare function webgpuRelease(handle: number): void
