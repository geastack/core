// The one definition of gea-d3d12.dll's and gea-shaders.dll's exports, free of
// any loader: native-abi.mts binds them through node:ffi, and the compiled
// front end's compiler plugin (gea/geatsc-plugin.ts) turns them into host
// functions. Signatures are compact strings, return type first: i int32,
// u uint32, p pointer, f float, d double, s string, b typed array passed by
// address, l uint64, v void.
export const codes = {i: 'int32', u: 'uint32', p: 'pointer', f: 'float', d: 'double', s: 'string', b: 'buffer', l: 'uint64', v: 'void'} as const
export type Code = keyof typeof codes

/** WebGL2-shaped context, DLSS, ray queries and the shared renderer. */
export const contextSignatures = {
  Init: 'ipiii', InitAsync: 'ipiii', InitPoll: 'i', RemoveDevice: 'i', Resize: 'iii', Close: 'i', CloseAtExit: 'i', Name: 'p', Compiler: 'p', Error: 'p', GpuMs: 'd',
  GpuFrames: 'd', GpuTotalMs: 'd', ResetGpuStats: 'i', CacheHits: 'u', Counters: 'ip',
  RaySupport: 'u', RayBuild: 'iiipip', RayBind: 'ii', RayDelete: 'ii',
  Program: 'iiss', PointProgram: 'iisss', DeleteProgram: 'ii',
  Buffer: 'iiip', SubBuffer: 'iiiip', DeleteBuffer: 'ii',
  Draw: 'ippppipip', Flush: 'i', Wait: 'i', Present: 'i', Fence: 'u', Complete: 'iui',
  Storage: 'iiiiiiiii', Pixels: 'iiiiiiiiiiiip', Compressed: 'iiiiiiiiiip', GenerateMipmaps: 'ii',
  TexParameter: 'iiif', DeleteTexture: 'ii', BindFramebuffer: 'iii', Attach: 'iiiiii',
  DrawBuffers: 'iip', ReadBuffer: 'ii', DeleteFramebuffer: 'ii', CheckFramebuffer: 'ui', Samples: 'ui',
  Clear: 'iifffffuiiiii', ClearMasked: 'iipufuiiiiiuu', Blit: 'iiiiiiiiiii', BlitScissor: 'iiiiiiiiiiiiiii',
  CopyTexture: 'iiiiiiiiii', ReadPixels: 'iiiiiiiip',
  QueueRead: 'iuiiuuuuuu', ResolveRead: 'iuup', DropRead: 'iu',
  ProgramFeedback: 'iis', BeginFeedback: 'iupu', PauseFeedback: 'ii', EndFeedback: 'i', RasterizerDiscard: 'ii',
  CopyBuffer: 'iididd', BufferRead: 'iiddp',
  QuerySupport: 'u', QueryBegin: 'iiu', QueryEnd: 'ii', QueryCounter: 'ii', QueryResult: 'iiip', QueryDelete: 'ii', QueryClock: 'd', QueryDisjoint: 'u',
  DlssInfo: 'p', DlssRenderSize: 'iiiiip', DlssConfigure: 'iiiiii', DlssEvaluate: 'ipp', DlssConstants: 'ipp',
  DlssFrameGeneration: 'iii', DlssHudless: 'i', DlssReflex: 'ii', DlssMarker: 'ii', DlssStatistics: 'ip'
} as const

/** WebGPU-shaped layer (webgpu.inl). Ids are allocated by the caller. */
export const webgpuSignatures = {
  Attach: 'i', Info: 'p', Stats: 'p', Release: 'iii', Error: 'p',
  CreateBuffer: 'iidui', BufferAddress: 'pi', WriteBuffer: 'iidbd', MapWait: 'iii',
  CreateTexture: 'iib', CreateView: 'iiib', CreateSampler: 'iib',
  CreateShaderModule: 'iisi', ShaderInfo: 'pi',
  CreateBindGroupLayout: 'iibi', CreatePipelineLayout: 'iibi', CreateBindGroup: 'iiibi',
  CreateRenderPipeline: 'iibis', CreateComputePipeline: 'iiiiis', CreateAccelerationStructure: 'iibi', DlssEvaluate: 'ibb', DlssConstants: 'ibb',
  CreateQuerySet: 'iiii', WriteTexture: 'iibbd', CopyImage: 'dbbd', Submit: 'ibi', Fence: 'd', Wait: 'id', Signal: 'd', Completed: 'd', EntryStats: 'ii',
  Configure: 'iiii', CurrentTexture: 'ii', Present: 'ii',
  CreateRenderPipelineAsync: 'iibis', CreateComputePipelineAsync: 'iiiiis', PollPipeline: 'ii', CacheDirectory: 'p', CacheRecord: 'vid'
} as const

/** gea-wgsl.dll: WGSL to HLSL plus reflection (wgsl/src/lib.rs). */
export const wgslSignatures = {
  translate: 'pblu', specialize: 'pblubl', free: 'vp', version: 'p'
} as const

/** gea-shaders.dll: GLSL ES to HLSL (shader/compiler.cpp). */
export const shaderCompilerSignatures = {
  Compile: 'isss', Text: 'pu'
} as const
