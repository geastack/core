// gea-d3d12.dll's and gea-shaders.dll's exports as the compiled front end
// calls them: host functions gea/geatsc-plugin.ts implements from
// native-signatures.mts. Numbers cross as doubles; a typed array crosses as
// its own storage. A name with a suffix (dxPixelsF32) is the same export for
// another array type. Every result but a string is the export's status: zero
// is a failure whose message dxError() returns.

/** @gea-host-inert */ export declare function dxInit(window: number, width: number, height: number, flags: number): number
/** @gea-host-inert */ export declare function dxResize(width: number, height: number): number
/** @gea-host-inert */ export declare function dxClose(): number
/** @gea-host-inert */ export declare function dxName(): string
/** @gea-host-inert */ export declare function dxCompiler(): string
/** @gea-host-inert */ export declare function dxError(): string
/** @gea-host-inert */ export declare function dxGpuMs(): number
/** @gea-host-inert */ export declare function dxGpuFrames(): number
/** @gea-host-inert */ export declare function dxGpuTotalMs(): number
/** @gea-host-inert */ export declare function dxResetGpuStats(): number
/** @gea-host-inert */ export declare function dxCacheHits(): number
/** Fence waits, their total ms, submits, flushes, reads and the longest wait. @gea-host-inert */
export declare function dxCounters(out: Float64Array): number

/** @gea-host-inert */ export declare function dxProgram(id: number, vs: string, ps: string): number
/** @gea-host-inert */ export declare function dxPointProgram(id: number, vs: string, ps: string, gs: string): number
/** @gea-host-inert */ export declare function dxDeleteProgram(id: number): number

/** @gea-host-inert */ export declare function dxBuffer(id: number, size: number, data: Uint8Array): number
/** @gea-host-inert */ export declare function dxBufferF32(id: number, size: number, data: Float32Array): number
/** @gea-host-inert */ export declare function dxBufferU16(id: number, size: number, data: Uint16Array): number
/** @gea-host-inert */ export declare function dxBufferU32(id: number, size: number, data: Uint32Array): number
/** @gea-host-inert */ export declare function dxBufferI8(id: number, size: number, data: Int8Array): number
/** @gea-host-inert */ export declare function dxBufferI16(id: number, size: number, data: Int16Array): number
/** @gea-host-inert */ export declare function dxBufferI32(id: number, size: number, data: Int32Array): number
/** @gea-host-inert */ export declare function dxSubBuffer(id: number, offset: number, size: number, data: Uint8Array): number
/** @gea-host-inert */ export declare function dxSubBufferF32(id: number, offset: number, size: number, data: Float32Array): number
/** @gea-host-inert */ export declare function dxSubBufferU16(id: number, offset: number, size: number, data: Uint16Array): number
/** @gea-host-inert */ export declare function dxSubBufferU32(id: number, offset: number, size: number, data: Uint32Array): number
/** @gea-host-inert */ export declare function dxSubBufferI8(id: number, offset: number, size: number, data: Int8Array): number
/** @gea-host-inert */ export declare function dxSubBufferI16(id: number, offset: number, size: number, data: Int16Array): number
/** @gea-host-inert */ export declare function dxSubBufferI32(id: number, offset: number, size: number, data: Int32Array): number
/** @gea-host-inert */ export declare function dxDeleteBuffer(id: number): number
/** @gea-host-inert */ export declare function dxCopyBuffer(source: number, sourceOffset: number, target: number, targetOffset: number, size: number): number
/** @gea-host-inert */ export declare function dxBufferRead(id: number, offset: number, size: number, out: Uint8Array): number
/** @gea-host-inert */ export declare function dxBufferReadF32(id: number, offset: number, size: number, out: Float32Array): number
/** @gea-host-inert */ export declare function dxBufferReadU16(id: number, offset: number, size: number, out: Uint16Array): number
/** @gea-host-inert */ export declare function dxBufferReadU32(id: number, offset: number, size: number, out: Uint32Array): number
/** @gea-host-inert */ export declare function dxBufferReadI32(id: number, offset: number, size: number, out: Int32Array): number

/**
 * One draw: the Renderer::State words, the vertex array's attribute words,
 * the constant attributes, the program's constants (the same bytes for both
 * stages) and the texture slots. @gea-host-inert
 */
export declare function dxDraw(state: Uint32Array, attributes: Uint32Array, defaults: Float32Array, vsConstants: Uint8Array, vsBytes: number,
  psConstants: Uint8Array, psBytes: number, textures: Int32Array): number
/** @gea-host-inert */ export declare function dxFlush(): number
/** @gea-host-inert */ export declare function dxWait(): number
/** @gea-host-inert */ export declare function dxPresent(): number
/** @gea-host-inert */ export declare function dxFence(): number
/** @gea-host-inert */ export declare function dxComplete(value: number, block: number): number

/** @gea-host-inert */ export declare function dxStorage(id: number, target: number, levels: number, internal: number, width: number, height: number, depth: number, samples: number): number
/** @gea-host-inert */ export declare function dxPixels(id: number, level: number, x: number, y: number, z: number, width: number, height: number, depth: number, format: number, type: number, alignment: number, data: Uint8Array): number
/** @gea-host-inert */ export declare function dxPixelsC8(id: number, level: number, x: number, y: number, z: number, width: number, height: number, depth: number, format: number, type: number, alignment: number, data: Uint8ClampedArray): number
/** @gea-host-inert */ export declare function dxPixelsU16(id: number, level: number, x: number, y: number, z: number, width: number, height: number, depth: number, format: number, type: number, alignment: number, data: Uint16Array): number
/** @gea-host-inert */ export declare function dxPixelsU32(id: number, level: number, x: number, y: number, z: number, width: number, height: number, depth: number, format: number, type: number, alignment: number, data: Uint32Array): number
/** @gea-host-inert */ export declare function dxPixelsI8(id: number, level: number, x: number, y: number, z: number, width: number, height: number, depth: number, format: number, type: number, alignment: number, data: Int8Array): number
/** @gea-host-inert */ export declare function dxPixelsI16(id: number, level: number, x: number, y: number, z: number, width: number, height: number, depth: number, format: number, type: number, alignment: number, data: Int16Array): number
/** @gea-host-inert */ export declare function dxPixelsI32(id: number, level: number, x: number, y: number, z: number, width: number, height: number, depth: number, format: number, type: number, alignment: number, data: Int32Array): number
/** @gea-host-inert */ export declare function dxPixelsF32(id: number, level: number, x: number, y: number, z: number, width: number, height: number, depth: number, format: number, type: number, alignment: number, data: Float32Array): number
/** @gea-host-inert */ export declare function dxCompressed(id: number, level: number, x: number, y: number, z: number, width: number, height: number, depth: number, size: number, data: Uint8Array): number
/** @gea-host-inert */ export declare function dxGenerateMipmaps(id: number): number
/** @gea-host-inert */ export declare function dxTexParameter(id: number, name: number, value: number): number
/** @gea-host-inert */ export declare function dxDeleteTexture(id: number): number
/** @gea-host-inert */ export declare function dxBindFramebuffer(target: number, id: number): number
/** @gea-host-inert */ export declare function dxAttach(target: number, attachment: number, id: number, level: number, layer: number): number
/** @gea-host-inert */ export declare function dxDrawBuffers(count: number, list: Uint32Array): number
/** @gea-host-inert */ export declare function dxReadBuffer(source: number): number
/** @gea-host-inert */ export declare function dxDeleteFramebuffer(id: number): number
/** @gea-host-inert */ export declare function dxCheckFramebuffer(target: number): number
/** @gea-host-inert */ export declare function dxSamples(format: number): number
/** @gea-host-inert */ export declare function dxClear(mask: number, r: number, g: number, b: number, a: number, depth: number, stencil: number, index: number,
  x: number, y: number, width: number, height: number): number
/** @gea-host-inert */ export declare function dxClearMasked(mask: number, rgba: Float32Array, type: number, depth: number, stencil: number, index: number,
  x: number, y: number, width: number, height: number, colorMask: number, stencilMask: number): number
/** @gea-host-inert */ export declare function dxClearMaskedI32(mask: number, rgba: Int32Array, type: number, depth: number, stencil: number, index: number,
  x: number, y: number, width: number, height: number, colorMask: number, stencilMask: number): number
/** @gea-host-inert */ export declare function dxClearMaskedU32(mask: number, rgba: Uint32Array, type: number, depth: number, stencil: number, index: number,
  x: number, y: number, width: number, height: number, colorMask: number, stencilMask: number): number
/** @gea-host-inert */ export declare function dxBlit(x0: number, y0: number, x1: number, y1: number, dx0: number, dy0: number, dx1: number, dy1: number, mask: number, filter: number): number
/** @gea-host-inert */ export declare function dxBlitScissor(x0: number, y0: number, x1: number, y1: number, dx0: number, dy0: number, dx1: number, dy1: number, mask: number, filter: number,
  sx: number, sy: number, sw: number, sh: number): number
/** @gea-host-inert */ export declare function dxCopyTexture(id: number, level: number, x: number, y: number, z: number, sx: number, sy: number, width: number, height: number): number
/** @gea-host-inert */ export declare function dxReadPixels(x: number, y: number, width: number, height: number, format: number, type: number, alignment: number, out: Uint8Array): number
/** @gea-host-inert */ export declare function dxReadPixelsF32(x: number, y: number, width: number, height: number, format: number, type: number, alignment: number, out: Float32Array): number
/** @gea-host-inert */ export declare function dxReadPixelsU16(x: number, y: number, width: number, height: number, format: number, type: number, alignment: number, out: Uint16Array): number
/** @gea-host-inert */ export declare function dxReadPixelsU32(x: number, y: number, width: number, height: number, format: number, type: number, alignment: number, out: Uint32Array): number
/** @gea-host-inert */ export declare function dxReadPixelsI32(x: number, y: number, width: number, height: number, format: number, type: number, alignment: number, out: Int32Array): number
/** @gea-host-inert */ export declare function dxQueueRead(id: number, x: number, y: number, width: number, height: number, format: number, type: number, stride: number, offset: number): number
/** @gea-host-inert */ export declare function dxResolveRead(id: number, bytes: number, out: Uint8Array): number
/** @gea-host-inert */ export declare function dxDropRead(id: number): number

/** @gea-host-inert */ export declare function dxQuerySupport(): number
/** @gea-host-inert */ export declare function dxQueryBegin(id: number, kind: number): number
/** @gea-host-inert */ export declare function dxQueryEnd(id: number): number
/** @gea-host-inert */ export declare function dxQueryCounter(id: number): number
/** @gea-host-inert */ export declare function dxQueryResult(id: number, block: number, out: Float64Array): number
/** @gea-host-inert */ export declare function dxQueryDelete(id: number): number

/** GLSL ES vertex and fragment source plus attribute bindings ("name location" lines) to HLSL. @gea-host-inert */
export declare function geaShaderCompile(vs: string, fs: string, bindings: string): number
/** 0: reflection JSON or the error, 1: vertex HLSL, 2: pixel HLSL. @gea-host-inert */
export declare function geaShaderText(index: number): string

// Transform feedback (feedback.inl): the bound ranges as id, offset, size triples.
/** @gea-host-inert */ export declare function dxBeginFeedback(mode: number, slots: Uint32Array, count: number): number
/** @gea-host-inert */ export declare function dxPauseFeedback(paused: number): number
/** @gea-host-inert */ export declare function dxEndFeedback(): number
/** @gea-host-inert */ export declare function dxRasterizerDiscard(on: number): number
/** GPU timestamp in nanoseconds (negative: unavailable). @gea-host-inert */
export declare function dxQueryClock(): number
/** @gea-host-inert */ export declare function dxQueryDisjoint(): number

// GEA_ray_query (ray.inl).
/** @gea-host-inert */ export declare function dxRaySupport(): number
/** @gea-host-inert */ export declare function dxRayBuild(id: number, vertices: number, positions: Float32Array, indexCount: number, indices: Uint32Array): number
/** @gea-host-inert */ export declare function dxRayBind(id: number): number
/** @gea-host-inert */ export declare function dxRayDelete(id: number): number

// GEA_dlss (dlss.inl): ids and data laid out as DlssFrame reads them.
/** The support record as JSON. @gea-host-inert */ export declare function dxDlssInfo(): string
/** @gea-host-inert */ export declare function dxDlssRenderSize(width: number, height: number, mode: number, denoise: number, out: Uint32Array): number
/** @gea-host-inert */ export declare function dxDlssConfigure(mode: number, width: number, height: number, hdr: number, rayReconstruction: number): number
/** @gea-host-inert */ export declare function dxDlssEvaluate(ids: Int32Array, data: Float32Array): number
/** @gea-host-inert */ export declare function dxDlssConstants(ids: Int32Array, data: Float32Array): number
/** @gea-host-inert */ export declare function dxDlssFrameGeneration(enabled: number, frames: number): number
/** @gea-host-inert */ export declare function dxDlssHudless(): number
/** @gea-host-inert */ export declare function dxDlssReflex(mode: number): number
/** @gea-host-inert */ export declare function dxDlssMarker(marker: number): number
/** Presented and generated frames. @gea-host-inert */ export declare function dxDlssStatistics(out: Float64Array): number
