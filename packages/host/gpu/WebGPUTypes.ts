// The WebGPU API, written from the WebGPU specification's IDL (W3C,
// https://www.w3.org/TR/webgpu/). This is the package's one definition of it:
// three.js r187's WebGPU renderer (src/gpu) is typed against it, and the
// Direct3D 12 layer (desktop/d3d12/webgpu-types.mts) re-exports it, adding only
// its own non-standard extensions. The package compiles against lib ES2022
// without the DOM and without @webgpu/types, so the interfaces are declared
// here as module types, not globals: a browser's `navigator.gpu` and the
// Direct3D 12 layer both satisfy them structurally.
//
// Differences from the IDL: enumerations are string-literal unions; the
// bit-flag namespaces (GPUBufferUsage, GPUTextureUsage, GPUShaderStage,
// GPUMapMode, GPUColorWrite) are exported constants with the specification's
// values, so a host without those globals still works; image sources are
// `object`, as in WebGL2Types; the EventTarget and Event bases of GPUDevice
// and GPUUncapturedErrorEvent are left out (they are DOM types); undefined
// return values are `void`.

export type GPUSize32 = number;
export type GPUSize64 = number;
export type GPUIndex32 = number;
export type GPUIntegerCoordinate = number;
export type GPUSignedOffset32 = number;
export type GPUStencilValue = number;
export type GPUSampleMask = number;
export type GPUDepthBias = number;
export type GPUFlagsConstant = number;
export type GPUBufferUsageFlags = number;
export type GPUTextureUsageFlags = number;
export type GPUShaderStageFlags = number;
export type GPUMapModeFlags = number;
export type GPUColorWriteFlags = number;
export type GPUBufferDynamicOffset = number;
export type GPUSize64Out = number;
export type GPUIntegerCoordinateOut = number;
export type GPUSize32Out = number;
export type GPUPipelineConstantValue = number;

export const GPUBufferUsage = {
	MAP_READ: 0x0001,
	MAP_WRITE: 0x0002,
	COPY_SRC: 0x0004,
	COPY_DST: 0x0008,
	INDEX: 0x0010,
	VERTEX: 0x0020,
	UNIFORM: 0x0040,
	STORAGE: 0x0080,
	INDIRECT: 0x0100,
	QUERY_RESOLVE: 0x0200
} as const;

export const GPUTextureUsage = {
	COPY_SRC: 0x01,
	COPY_DST: 0x02,
	TEXTURE_BINDING: 0x04,
	STORAGE_BINDING: 0x08,
	RENDER_ATTACHMENT: 0x10
} as const;

export const GPUShaderStage = {
	VERTEX: 0x1,
	FRAGMENT: 0x2,
	COMPUTE: 0x4
} as const;

export const GPUMapMode = {
	READ: 0x0001,
	WRITE: 0x0002
} as const;

export const GPUColorWrite = {
	RED: 0x1,
	GREEN: 0x2,
	BLUE: 0x4,
	ALPHA: 0x8,
	ALL: 0xF
} as const;

export type GPUPowerPreference = 'low-power' | 'high-performance';
export type GPUFeatureName =
	| 'core-features-and-limits' | 'depth-clip-control' | 'depth32float-stencil8'
	| 'texture-compression-bc' | 'texture-compression-bc-sliced-3d'
	| 'texture-compression-etc2' | 'texture-compression-astc' | 'texture-compression-astc-sliced-3d'
	| 'timestamp-query' | 'indirect-first-instance' | 'shader-f16' | 'rg11b10ufloat-renderable'
	| 'bgra8unorm-storage' | 'float32-filterable' | 'float32-blendable' | 'clip-distances' | 'dual-source-blending'
	| 'subgroups' | 'texture-formats-tier1' | 'texture-formats-tier2' | 'primitive-index';
export type GPUBufferMapState = 'unmapped' | 'pending' | 'mapped';
export type GPUTextureDimension = '1d' | '2d' | '3d';
export type GPUTextureViewDimension = '1d' | '2d' | '2d-array' | 'cube' | 'cube-array' | '3d';
export type GPUTextureAspect = 'all' | 'stencil-only' | 'depth-only';
export type GPUTextureFormat =
	// 8-bit formats
	| 'r8unorm' | 'r8snorm' | 'r8uint' | 'r8sint'
	// 16-bit formats
	| 'r16unorm' | 'r16snorm' | 'r16uint' | 'r16sint' | 'r16float'
	| 'rg8unorm' | 'rg8snorm' | 'rg8uint' | 'rg8sint'
	// 32-bit formats
	| 'r32uint' | 'r32sint' | 'r32float'
	| 'rg16unorm' | 'rg16snorm' | 'rg16uint' | 'rg16sint' | 'rg16float'
	| 'rgba8unorm' | 'rgba8unorm-srgb' | 'rgba8snorm' | 'rgba8uint' | 'rgba8sint'
	| 'bgra8unorm' | 'bgra8unorm-srgb'
	// packed 32-bit formats
	| 'rgb9e5ufloat' | 'rgb10a2uint' | 'rgb10a2unorm' | 'rg11b10ufloat'
	// 64-bit formats
	| 'rg32uint' | 'rg32sint' | 'rg32float'
	| 'rgba16unorm' | 'rgba16snorm' | 'rgba16uint' | 'rgba16sint' | 'rgba16float'
	// 128-bit formats
	| 'rgba32uint' | 'rgba32sint' | 'rgba32float'
	// depth and stencil formats
	| 'stencil8' | 'depth16unorm' | 'depth24plus' | 'depth24plus-stencil8' | 'depth32float' | 'depth32float-stencil8'
	// BC compressed formats ('texture-compression-bc')
	| 'bc1-rgba-unorm' | 'bc1-rgba-unorm-srgb' | 'bc2-rgba-unorm' | 'bc2-rgba-unorm-srgb'
	| 'bc3-rgba-unorm' | 'bc3-rgba-unorm-srgb' | 'bc4-r-unorm' | 'bc4-r-snorm' | 'bc5-rg-unorm' | 'bc5-rg-snorm'
	| 'bc6h-rgb-ufloat' | 'bc6h-rgb-float' | 'bc7-rgba-unorm' | 'bc7-rgba-unorm-srgb'
	// ETC2 compressed formats ('texture-compression-etc2')
	| 'etc2-rgb8unorm' | 'etc2-rgb8unorm-srgb' | 'etc2-rgb8a1unorm' | 'etc2-rgb8a1unorm-srgb'
	| 'etc2-rgba8unorm' | 'etc2-rgba8unorm-srgb' | 'eac-r11unorm' | 'eac-r11snorm' | 'eac-rg11unorm' | 'eac-rg11snorm'
	// ASTC compressed formats ('texture-compression-astc')
	| `astc-${ GPUASTCBlockSize }-unorm` | `astc-${ GPUASTCBlockSize }-unorm-srgb`;
/** The ASTC block footprints of GPUTextureFormat (a helper for the union, not in the IDL). */
export type GPUASTCBlockSize = '4x4' | '5x4' | '5x5' | '6x5' | '6x6' | '8x5' | '8x6' | '8x8' | '10x5' | '10x6' | '10x8' | '10x10' | '12x10' | '12x12';
export type GPUAddressMode = 'clamp-to-edge' | 'repeat' | 'mirror-repeat';
export type GPUFilterMode = 'nearest' | 'linear';
export type GPUMipmapFilterMode = 'nearest' | 'linear';
export type GPUCompareFunction = 'never' | 'less' | 'equal' | 'less-equal' | 'greater' | 'not-equal' | 'greater-equal' | 'always';
export type GPUBufferBindingType = 'uniform' | 'storage' | 'read-only-storage';
export type GPUSamplerBindingType = 'filtering' | 'non-filtering' | 'comparison';
export type GPUTextureSampleType = 'float' | 'unfilterable-float' | 'depth' | 'sint' | 'uint';
export type GPUStorageTextureAccess = 'write-only' | 'read-only' | 'read-write';
export type GPUCompilationMessageType = 'error' | 'warning' | 'info';
export type GPUAutoLayoutMode = 'auto';
export type GPUPrimitiveTopology = 'point-list' | 'line-list' | 'line-strip' | 'triangle-list' | 'triangle-strip';
export type GPUFrontFace = 'ccw' | 'cw';
export type GPUCullMode = 'none' | 'front' | 'back';
export type GPUBlendFactor = 'zero' | 'one' | 'src' | 'one-minus-src' | 'src-alpha' | 'one-minus-src-alpha' | 'dst' | 'one-minus-dst' | 'dst-alpha' | 'one-minus-dst-alpha' | 'src-alpha-saturated' | 'constant' | 'one-minus-constant' | 'src1' | 'one-minus-src1' | 'src1-alpha' | 'one-minus-src1-alpha';
export type GPUBlendOperation = 'add' | 'subtract' | 'reverse-subtract' | 'min' | 'max';
export type GPUStencilOperation = 'keep' | 'zero' | 'replace' | 'invert' | 'increment-clamp' | 'decrement-clamp' | 'increment-wrap' | 'decrement-wrap';
export type GPUIndexFormat = 'uint16' | 'uint32';
export type GPUVertexFormat =
	| 'uint8' | 'uint8x2' | 'uint8x4' | 'sint8' | 'sint8x2' | 'sint8x4'
	| 'unorm8' | 'unorm8x2' | 'unorm8x4' | 'snorm8' | 'snorm8x2' | 'snorm8x4'
	| 'uint16' | 'uint16x2' | 'uint16x4' | 'sint16' | 'sint16x2' | 'sint16x4'
	| 'unorm16' | 'unorm16x2' | 'unorm16x4' | 'snorm16' | 'snorm16x2' | 'snorm16x4'
	| 'float16' | 'float16x2' | 'float16x4'
	| 'float32' | 'float32x2' | 'float32x3' | 'float32x4'
	| 'uint32' | 'uint32x2' | 'uint32x3' | 'uint32x4'
	| 'sint32' | 'sint32x2' | 'sint32x3' | 'sint32x4'
	| 'unorm10-10-10-2' | 'unorm8x4-bgra';
export type GPUVertexStepMode = 'vertex' | 'instance';
export type GPULoadOp = 'load' | 'clear';
export type GPUStoreOp = 'store' | 'discard';
export type GPUQueryType = 'occlusion' | 'timestamp';
export type GPUCanvasAlphaMode = 'opaque' | 'premultiplied';
export type GPUCanvasToneMappingMode = 'standard' | 'extended';
export type GPUDeviceLostReason = 'unknown' | 'destroyed';
export type GPUErrorFilter = 'validation' | 'out-of-memory' | 'internal';
export type PredefinedColorSpace = 'srgb' | 'display-p3';

export interface GPUObjectBase {
	label: string;
}

export interface GPUObjectDescriptorBase {
	label?: string;
}

export interface GPUSupportedLimits {
	readonly maxTextureDimension1D: number;
	readonly maxTextureDimension2D: number;
	readonly maxTextureDimension3D: number;
	readonly maxTextureArrayLayers: number;
	readonly maxBindGroups: number;
	readonly maxBindGroupsPlusVertexBuffers: number;
	readonly maxBindingsPerBindGroup: number;
	readonly maxDynamicUniformBuffersPerPipelineLayout: number;
	readonly maxDynamicStorageBuffersPerPipelineLayout: number;
	readonly maxSampledTexturesPerShaderStage: number;
	readonly maxSamplersPerShaderStage: number;
	readonly maxStorageBuffersPerShaderStage: number;
	readonly maxStorageTexturesPerShaderStage: number;
	readonly maxUniformBuffersPerShaderStage: number;
	readonly maxUniformBufferBindingSize: number;
	readonly maxStorageBufferBindingSize: number;
	readonly minUniformBufferOffsetAlignment: number;
	readonly minStorageBufferOffsetAlignment: number;
	readonly maxVertexBuffers: number;
	readonly maxBufferSize: number;
	readonly maxVertexAttributes: number;
	readonly maxVertexBufferArrayStride: number;
	readonly maxInterStageShaderVariables: number;
	readonly maxColorAttachments: number;
	readonly maxColorAttachmentBytesPerSample: number;
	readonly maxComputeWorkgroupStorageSize: number;
	readonly maxComputeInvocationsPerWorkgroup: number;
	readonly maxComputeWorkgroupSizeX: number;
	readonly maxComputeWorkgroupSizeY: number;
	readonly maxComputeWorkgroupSizeZ: number;
	readonly maxComputeWorkgroupsPerDimension: number;
	readonly maxStorageBuffersInVertexStage: number;
	readonly maxStorageBuffersInFragmentStage: number;
	readonly maxStorageTexturesInVertexStage: number;
	readonly maxStorageTexturesInFragmentStage: number;
}

/** The names of the limits (the keys of `requiredLimits`). */
export type GPULimitName = keyof GPUSupportedLimits;

/** A setlike of feature names (the IDL's `setlike<DOMString>`). */
export interface GPUSupportedFeatures extends ReadonlySet<string> {}

/** A setlike of WGSL language extension names (the IDL's `setlike<DOMString>`). */
export interface WGSLLanguageFeatures extends ReadonlySet<string> {}

export interface GPUAdapterInfo {
	readonly vendor: string;
	readonly architecture: string;
	readonly device: string;
	readonly description: string;
	readonly subgroupMinSize: number;
	readonly subgroupMaxSize: number;
	readonly isFallbackAdapter: boolean;
}

export interface GPURequestAdapterOptions {
	featureLevel?: string;
	powerPreference?: GPUPowerPreference;
	forceFallbackAdapter?: boolean;
	xrCompatible?: boolean;
}

export interface GPUQueueDescriptor extends GPUObjectDescriptorBase {}

export interface GPUDeviceDescriptor extends GPUObjectDescriptorBase {
	requiredFeatures?: Iterable<GPUFeatureName>;
	requiredLimits?: Record<string, number | undefined>;
	defaultQueue?: GPUQueueDescriptor;
}

export interface GPU {
	requestAdapter( options?: GPURequestAdapterOptions ): Promise<GPUAdapter | null>;
	getPreferredCanvasFormat(): GPUTextureFormat;
	readonly wgslLanguageFeatures: WGSLLanguageFeatures;
}

export interface GPUAdapter {
	readonly features: GPUSupportedFeatures;
	readonly limits: GPUSupportedLimits;
	readonly info: GPUAdapterInfo;
	/** Deprecated: moved to `info.isFallbackAdapter`; still present in some browsers. */
	readonly isFallbackAdapter?: boolean;
	requestDevice( descriptor?: GPUDeviceDescriptor ): Promise<GPUDevice>;
}

export interface GPUDeviceLostInfo {
	readonly reason: GPUDeviceLostReason;
	readonly message: string;
}

export interface GPUError {
	readonly message: string;
}

/** The IDL's `GPUUncapturedErrorEvent : Event`, without the DOM Event base. */
export interface GPUUncapturedErrorEvent {
	readonly error: GPUError;
}

export interface GPUDevice extends GPUObjectBase {
	readonly features: GPUSupportedFeatures;
	readonly limits: GPUSupportedLimits;
	readonly adapterInfo: GPUAdapterInfo;
	readonly queue: GPUQueue;
	readonly lost: Promise<GPUDeviceLostInfo>;
	onuncapturederror: ( ( event: GPUUncapturedErrorEvent ) => void ) | null;
	destroy(): void;
	createBuffer( descriptor: GPUBufferDescriptor ): GPUBuffer;
	createTexture( descriptor: GPUTextureDescriptor ): GPUTexture;
	createSampler( descriptor?: GPUSamplerDescriptor ): GPUSampler;
	importExternalTexture( descriptor: GPUExternalTextureDescriptor ): GPUExternalTexture;
	createBindGroupLayout( descriptor: GPUBindGroupLayoutDescriptor ): GPUBindGroupLayout;
	createPipelineLayout( descriptor: GPUPipelineLayoutDescriptor ): GPUPipelineLayout;
	createBindGroup( descriptor: GPUBindGroupDescriptor ): GPUBindGroup;
	createShaderModule( descriptor: GPUShaderModuleDescriptor ): GPUShaderModule;
	createComputePipeline( descriptor: GPUComputePipelineDescriptor ): GPUComputePipeline;
	createRenderPipeline( descriptor: GPURenderPipelineDescriptor ): GPURenderPipeline;
	createComputePipelineAsync( descriptor: GPUComputePipelineDescriptor ): Promise<GPUComputePipeline>;
	createRenderPipelineAsync( descriptor: GPURenderPipelineDescriptor ): Promise<GPURenderPipeline>;
	createCommandEncoder( descriptor?: GPUCommandEncoderDescriptor ): GPUCommandEncoder;
	createRenderBundleEncoder( descriptor: GPURenderBundleEncoderDescriptor ): GPURenderBundleEncoder;
	createQuerySet( descriptor: GPUQuerySetDescriptor ): GPUQuerySet;
	pushErrorScope( filter: GPUErrorFilter ): void;
	popErrorScope(): Promise<GPUError | null>;
}

export interface GPUBuffer extends GPUObjectBase {
	readonly size: GPUSize64Out;
	readonly usage: GPUBufferUsageFlags;
	readonly mapState: GPUBufferMapState;
	mapAsync( mode: GPUMapModeFlags, offset?: GPUSize64, size?: GPUSize64 ): Promise<void>;
	getMappedRange( offset?: GPUSize64, size?: GPUSize64 ): ArrayBuffer;
	unmap(): void;
	destroy(): void;
}

export interface GPUBufferDescriptor extends GPUObjectDescriptorBase {
	size: GPUSize64;
	usage: GPUBufferUsageFlags;
	mappedAtCreation?: boolean;
}

export interface GPUExtent3DDict {
	width: GPUIntegerCoordinate;
	height?: GPUIntegerCoordinate;
	depthOrArrayLayers?: GPUIntegerCoordinate;
}
export type GPUExtent3D = readonly GPUIntegerCoordinate[] | GPUExtent3DDict;

export interface GPUOrigin3DDict {
	x?: GPUIntegerCoordinate;
	y?: GPUIntegerCoordinate;
	z?: GPUIntegerCoordinate;
}
export type GPUOrigin3D = readonly GPUIntegerCoordinate[] | GPUOrigin3DDict;

export interface GPUOrigin2DDict {
	x?: GPUIntegerCoordinate;
	y?: GPUIntegerCoordinate;
}
export type GPUOrigin2D = readonly GPUIntegerCoordinate[] | GPUOrigin2DDict;

export interface GPUColorDict {
	r: number;
	g: number;
	b: number;
	a: number;
}
export type GPUColor = readonly number[] | GPUColorDict;

export interface GPUTexture extends GPUObjectBase {
	createView( descriptor?: GPUTextureViewDescriptor ): GPUTextureView;
	destroy(): void;
	readonly width: GPUIntegerCoordinateOut;
	readonly height: GPUIntegerCoordinateOut;
	readonly depthOrArrayLayers: GPUIntegerCoordinateOut;
	readonly mipLevelCount: GPUIntegerCoordinateOut;
	readonly sampleCount: GPUSize32Out;
	readonly dimension: GPUTextureDimension;
	readonly format: GPUTextureFormat;
	readonly usage: GPUTextureUsageFlags;
	/** Compatibility mode: the view dimension the texture is bound with (absent in core WebGPU). */
	readonly textureBindingViewDimension?: GPUTextureViewDimension;
}

export interface GPUTextureDescriptor extends GPUObjectDescriptorBase {
	size: GPUExtent3D;
	mipLevelCount?: GPUIntegerCoordinate;
	sampleCount?: GPUSize32;
	dimension?: GPUTextureDimension;
	format: GPUTextureFormat;
	usage: GPUTextureUsageFlags;
	viewFormats?: GPUTextureFormat[];
	textureBindingViewDimension?: GPUTextureViewDimension;
}

export interface GPUTextureView extends GPUObjectBase {}

export interface GPUTextureViewDescriptor extends GPUObjectDescriptorBase {
	format?: GPUTextureFormat;
	dimension?: GPUTextureViewDimension;
	usage?: GPUTextureUsageFlags;
	aspect?: GPUTextureAspect;
	baseMipLevel?: GPUIntegerCoordinate;
	mipLevelCount?: GPUIntegerCoordinate;
	baseArrayLayer?: GPUIntegerCoordinate;
	arrayLayerCount?: GPUIntegerCoordinate;
}

export interface GPUExternalTexture extends GPUObjectBase {}

export interface GPUExternalTextureDescriptor extends GPUObjectDescriptorBase {
	source: object;
	colorSpace?: PredefinedColorSpace;
}

export interface GPUSampler extends GPUObjectBase {}

export interface GPUSamplerDescriptor extends GPUObjectDescriptorBase {
	addressModeU?: GPUAddressMode;
	addressModeV?: GPUAddressMode;
	addressModeW?: GPUAddressMode;
	magFilter?: GPUFilterMode;
	minFilter?: GPUFilterMode;
	mipmapFilter?: GPUMipmapFilterMode;
	lodMinClamp?: number;
	lodMaxClamp?: number;
	compare?: GPUCompareFunction;
	maxAnisotropy?: number;
}

export interface GPUBindGroupLayout extends GPUObjectBase {}

export interface GPUBufferBindingLayout {
	type?: GPUBufferBindingType;
	hasDynamicOffset?: boolean;
	minBindingSize?: GPUSize64;
}

export interface GPUSamplerBindingLayout {
	type?: GPUSamplerBindingType;
}

export interface GPUTextureBindingLayout {
	sampleType?: GPUTextureSampleType;
	viewDimension?: GPUTextureViewDimension;
	multisampled?: boolean;
}

export interface GPUStorageTextureBindingLayout {
	access?: GPUStorageTextureAccess;
	format: GPUTextureFormat;
	viewDimension?: GPUTextureViewDimension;
}

export interface GPUExternalTextureBindingLayout {}

export interface GPUBindGroupLayoutEntry {
	binding: GPUIndex32;
	visibility: GPUShaderStageFlags;
	buffer?: GPUBufferBindingLayout;
	sampler?: GPUSamplerBindingLayout;
	texture?: GPUTextureBindingLayout;
	storageTexture?: GPUStorageTextureBindingLayout;
	externalTexture?: GPUExternalTextureBindingLayout;
}

export interface GPUBindGroupLayoutDescriptor extends GPUObjectDescriptorBase {
	entries: Iterable<GPUBindGroupLayoutEntry>;
}

export interface GPUBufferBinding {
	buffer: GPUBuffer;
	offset?: GPUSize64;
	size?: GPUSize64;
}

export type GPUBindingResource = GPUSampler | GPUTextureView | GPUBuffer | GPUBufferBinding | GPUExternalTexture;

export interface GPUBindGroupEntry {
	binding: GPUIndex32;
	resource: GPUBindingResource;
}

export interface GPUBindGroup extends GPUObjectBase {}

export interface GPUBindGroupDescriptor extends GPUObjectDescriptorBase {
	layout: GPUBindGroupLayout;
	entries: Iterable<GPUBindGroupEntry>;
}

export interface GPUPipelineLayout extends GPUObjectBase {}

export interface GPUPipelineLayoutDescriptor extends GPUObjectDescriptorBase {
	bindGroupLayouts: Iterable<GPUBindGroupLayout | null | undefined>;
}

export interface GPUCompilationMessage {
	readonly message: string;
	readonly type: GPUCompilationMessageType;
	readonly lineNum: number;
	readonly linePos: number;
	readonly offset: number;
	readonly length: number;
}

export interface GPUCompilationInfo {
	readonly messages: ReadonlyArray<GPUCompilationMessage>;
}

export interface GPUShaderModule extends GPUObjectBase {
	getCompilationInfo(): Promise<GPUCompilationInfo>;
}

export interface GPUShaderModuleCompilationHint {
	entryPoint: string;
	layout?: GPUPipelineLayout | GPUAutoLayoutMode;
}

export interface GPUShaderModuleDescriptor extends GPUObjectDescriptorBase {
	code: string;
	compilationHints?: Iterable<GPUShaderModuleCompilationHint>;
}

export interface GPUPipelineDescriptorBase extends GPUObjectDescriptorBase {
	layout: GPUPipelineLayout | GPUAutoLayoutMode;
}

export interface GPUProgrammableStage {
	module: GPUShaderModule;
	entryPoint?: string;
	constants?: Record<string, GPUPipelineConstantValue>;
}

export interface GPUPipelineBase {
	getBindGroupLayout( index: number ): GPUBindGroupLayout;
}

export interface GPUComputePipeline extends GPUObjectBase, GPUPipelineBase {}

export interface GPUComputePipelineDescriptor extends GPUPipelineDescriptorBase {
	compute: GPUProgrammableStage;
}

export interface GPURenderPipeline extends GPUObjectBase, GPUPipelineBase {}

export interface GPUVertexAttribute {
	format: GPUVertexFormat;
	offset: GPUSize64;
	shaderLocation: GPUIndex32;
}

export interface GPUVertexBufferLayout {
	arrayStride: GPUSize64;
	stepMode?: GPUVertexStepMode;
	attributes: Iterable<GPUVertexAttribute>;
}

export interface GPUVertexState extends GPUProgrammableStage {
	buffers?: Iterable<GPUVertexBufferLayout | null | undefined>;
}

export interface GPUPrimitiveState {
	topology?: GPUPrimitiveTopology;
	stripIndexFormat?: GPUIndexFormat;
	frontFace?: GPUFrontFace;
	cullMode?: GPUCullMode;
	unclippedDepth?: boolean;
}

export interface GPUStencilFaceState {
	compare?: GPUCompareFunction;
	failOp?: GPUStencilOperation;
	depthFailOp?: GPUStencilOperation;
	passOp?: GPUStencilOperation;
}

export interface GPUDepthStencilState {
	format: GPUTextureFormat;
	depthWriteEnabled?: boolean;
	depthCompare?: GPUCompareFunction;
	stencilFront?: GPUStencilFaceState;
	stencilBack?: GPUStencilFaceState;
	stencilReadMask?: GPUStencilValue;
	stencilWriteMask?: GPUStencilValue;
	depthBias?: GPUDepthBias;
	depthBiasSlopeScale?: number;
	depthBiasClamp?: number;
}

export interface GPUMultisampleState {
	count?: GPUSize32;
	mask?: GPUSampleMask;
	alphaToCoverageEnabled?: boolean;
}

export interface GPUBlendComponent {
	operation?: GPUBlendOperation;
	srcFactor?: GPUBlendFactor;
	dstFactor?: GPUBlendFactor;
}

export interface GPUBlendState {
	color: GPUBlendComponent;
	alpha: GPUBlendComponent;
}

export interface GPUColorTargetState {
	format: GPUTextureFormat;
	blend?: GPUBlendState;
	writeMask?: GPUColorWriteFlags;
}

export interface GPUFragmentState extends GPUProgrammableStage {
	targets: Iterable<GPUColorTargetState | null | undefined>;
}

export interface GPURenderPipelineDescriptor extends GPUPipelineDescriptorBase {
	vertex: GPUVertexState;
	primitive?: GPUPrimitiveState;
	depthStencil?: GPUDepthStencilState;
	multisample?: GPUMultisampleState;
	fragment?: GPUFragmentState;
}

export interface GPUCommandBuffer extends GPUObjectBase {}

export interface GPUCommandBufferDescriptor extends GPUObjectDescriptorBase {}

export interface GPUCommandEncoderDescriptor extends GPUObjectDescriptorBase {}

export interface GPUTexelCopyBufferLayout {
	offset?: GPUSize64;
	bytesPerRow?: GPUSize32;
	rowsPerImage?: GPUSize32;
}

export interface GPUTexelCopyBufferInfo extends GPUTexelCopyBufferLayout {
	buffer: GPUBuffer;
}

export interface GPUTexelCopyTextureInfo {
	texture: GPUTexture;
	mipLevel?: GPUIntegerCoordinate;
	origin?: GPUOrigin3D;
	aspect?: GPUTextureAspect;
}

export interface GPUCopyExternalImageDestInfo extends GPUTexelCopyTextureInfo {
	colorSpace?: PredefinedColorSpace;
	premultipliedAlpha?: boolean;
}

export interface GPUCopyExternalImageSourceInfo {
	source: object;
	origin?: GPUOrigin2D;
	flipY?: boolean;
}

export interface GPUComputePassTimestampWrites {
	querySet: GPUQuerySet;
	beginningOfPassWriteIndex?: GPUSize32;
	endOfPassWriteIndex?: GPUSize32;
}

export interface GPUComputePassDescriptor extends GPUObjectDescriptorBase {
	timestampWrites?: GPUComputePassTimestampWrites;
}

export interface GPURenderPassTimestampWrites {
	querySet: GPUQuerySet;
	beginningOfPassWriteIndex?: GPUSize32;
	endOfPassWriteIndex?: GPUSize32;
}

export interface GPURenderPassColorAttachment {
	view: GPUTextureView | GPUTexture;
	depthSlice?: GPUIntegerCoordinate;
	resolveTarget?: GPUTextureView | GPUTexture;
	clearValue?: GPUColor;
	loadOp: GPULoadOp;
	storeOp: GPUStoreOp;
}

export interface GPURenderPassDepthStencilAttachment {
	view: GPUTextureView | GPUTexture;
	depthClearValue?: number;
	depthLoadOp?: GPULoadOp;
	depthStoreOp?: GPUStoreOp;
	depthReadOnly?: boolean;
	stencilClearValue?: GPUStencilValue;
	stencilLoadOp?: GPULoadOp;
	stencilStoreOp?: GPUStoreOp;
	stencilReadOnly?: boolean;
}

export interface GPURenderPassDescriptor extends GPUObjectDescriptorBase {
	colorAttachments: Iterable<GPURenderPassColorAttachment | null | undefined>;
	depthStencilAttachment?: GPURenderPassDepthStencilAttachment;
	occlusionQuerySet?: GPUQuerySet;
	timestampWrites?: GPURenderPassTimestampWrites;
	maxDrawCount?: GPUSize64;
}

export interface GPUCommandEncoder extends GPUObjectBase {
	beginRenderPass( descriptor: GPURenderPassDescriptor ): GPURenderPassEncoder;
	beginComputePass( descriptor?: GPUComputePassDescriptor ): GPUComputePassEncoder;
	copyBufferToBuffer( source: GPUBuffer, sourceOffset: GPUSize64, destination: GPUBuffer, destinationOffset: GPUSize64, size?: GPUSize64 ): void;
	copyBufferToBuffer( source: GPUBuffer, destination: GPUBuffer, size?: GPUSize64 ): void;
	copyBufferToTexture( source: GPUTexelCopyBufferInfo, destination: GPUTexelCopyTextureInfo, copySize: GPUExtent3D ): void;
	copyTextureToBuffer( source: GPUTexelCopyTextureInfo, destination: GPUTexelCopyBufferInfo, copySize: GPUExtent3D ): void;
	copyTextureToTexture( source: GPUTexelCopyTextureInfo, destination: GPUTexelCopyTextureInfo, copySize: GPUExtent3D ): void;
	clearBuffer( buffer: GPUBuffer, offset?: GPUSize64, size?: GPUSize64 ): void;
	resolveQuerySet( querySet: GPUQuerySet, firstQuery: GPUSize32, queryCount: GPUSize32, destination: GPUBuffer, destinationOffset: GPUSize64 ): void;
	finish( descriptor?: GPUCommandBufferDescriptor ): GPUCommandBuffer;
	pushDebugGroup( groupLabel: string ): void;
	popDebugGroup(): void;
	insertDebugMarker( markerLabel: string ): void;
}

export interface GPUBindingCommandsMixin {
	setBindGroup( index: GPUIndex32, bindGroup: GPUBindGroup | null, dynamicOffsets?: Iterable<GPUBufferDynamicOffset> ): void;
	setBindGroup( index: GPUIndex32, bindGroup: GPUBindGroup | null, dynamicOffsetsData: Uint32Array, dynamicOffsetsDataStart: GPUSize64, dynamicOffsetsDataLength: GPUSize32 ): void;
}

export interface GPUDebugCommandsMixin {
	pushDebugGroup( groupLabel: string ): void;
	popDebugGroup(): void;
	insertDebugMarker( markerLabel: string ): void;
}

export interface GPUComputePassEncoder extends GPUObjectBase, GPUBindingCommandsMixin, GPUDebugCommandsMixin {
	setPipeline( pipeline: GPUComputePipeline ): void;
	dispatchWorkgroups( workgroupCountX: GPUSize32, workgroupCountY?: GPUSize32, workgroupCountZ?: GPUSize32 ): void;
	dispatchWorkgroupsIndirect( indirectBuffer: GPUBuffer, indirectOffset: GPUSize64 ): void;
	end(): void;
}

export interface GPURenderCommandsMixin {
	setPipeline( pipeline: GPURenderPipeline ): void;
	setIndexBuffer( buffer: GPUBuffer, indexFormat: GPUIndexFormat, offset?: GPUSize64, size?: GPUSize64 ): void;
	setVertexBuffer( slot: GPUIndex32, buffer: GPUBuffer | null, offset?: GPUSize64, size?: GPUSize64 ): void;
	draw( vertexCount: GPUSize32, instanceCount?: GPUSize32, firstVertex?: GPUSize32, firstInstance?: GPUSize32 ): void;
	drawIndexed( indexCount: GPUSize32, instanceCount?: GPUSize32, firstIndex?: GPUSize32, baseVertex?: GPUSignedOffset32, firstInstance?: GPUSize32 ): void;
	drawIndirect( indirectBuffer: GPUBuffer, indirectOffset: GPUSize64 ): void;
	drawIndexedIndirect( indirectBuffer: GPUBuffer, indirectOffset: GPUSize64 ): void;
}

export interface GPURenderPassEncoder extends GPUObjectBase, GPUBindingCommandsMixin, GPUDebugCommandsMixin, GPURenderCommandsMixin {
	setViewport( x: number, y: number, width: number, height: number, minDepth: number, maxDepth: number ): void;
	setScissorRect( x: GPUIntegerCoordinate, y: GPUIntegerCoordinate, width: GPUIntegerCoordinate, height: GPUIntegerCoordinate ): void;
	setBlendConstant( color: GPUColor ): void;
	setStencilReference( reference: GPUStencilValue ): void;
	beginOcclusionQuery( queryIndex: GPUSize32 ): void;
	endOcclusionQuery(): void;
	executeBundles( bundles: Iterable<GPURenderBundle> ): void;
	end(): void;
}

export interface GPURenderBundle extends GPUObjectBase {}

export interface GPURenderBundleDescriptor extends GPUObjectDescriptorBase {}

export interface GPURenderPassLayout extends GPUObjectDescriptorBase {
	colorFormats: Iterable<GPUTextureFormat | null | undefined>;
	depthStencilFormat?: GPUTextureFormat;
	sampleCount?: GPUSize32;
}

export interface GPURenderBundleEncoderDescriptor extends GPURenderPassLayout {
	depthReadOnly?: boolean;
	stencilReadOnly?: boolean;
}

export interface GPURenderBundleEncoder extends GPUObjectBase, GPUBindingCommandsMixin, GPUDebugCommandsMixin, GPURenderCommandsMixin {
	/** A bundle encoder has no blend constant (the backend tests `setBlendConstant !== undefined`). */
	readonly setBlendConstant?: undefined;
	finish( descriptor?: GPURenderBundleDescriptor ): GPURenderBundle;
}

export interface GPUQueue extends GPUObjectBase {
	/** HTML-in-canvas (experimental, Chrome): copies a painted element into a texture. Absent elsewhere. */
	copyElementImageToTexture?: GPUCopyElementImageToTexture;
	submit( commandBuffers: Iterable<GPUCommandBuffer> ): void;
	onSubmittedWorkDone(): Promise<void>;
	writeBuffer( buffer: GPUBuffer, bufferOffset: GPUSize64, data: ArrayBufferView | ArrayBufferLike, dataOffset?: GPUSize64, size?: GPUSize64 ): void;
	writeTexture( destination: GPUTexelCopyTextureInfo, data: ArrayBufferView | ArrayBufferLike, dataLayout: GPUTexelCopyBufferLayout, size: GPUExtent3D ): void;
	copyExternalImageToTexture( source: GPUCopyExternalImageSourceInfo, destination: GPUCopyExternalImageDestInfo, copySize: GPUExtent3D ): void;
}

/** The two shapes Chrome has shipped of `GPUQueue.copyElementImageToTexture` (150+, and 138 - 149). */
export interface GPUCopyElementImageToTexture {
	( source: { source: object }, destination: { destination: GPUTexelCopyTextureInfo; width: number; height: number } ): void;
	( source: object, width: number, height: number, destination: GPUTexelCopyTextureInfo ): void;
}
export interface GPUQuerySet extends GPUObjectBase {
	destroy(): void;
	readonly type: GPUQueryType;
	readonly count: GPUSize32Out;
}

export interface GPUQuerySetDescriptor extends GPUObjectDescriptorBase {
	type: GPUQueryType;
	count: GPUSize32;
}

export interface GPUCanvasToneMapping {
	mode?: GPUCanvasToneMappingMode;
}

export interface GPUCanvasConfiguration {
	device: GPUDevice;
	format: GPUTextureFormat;
	usage?: GPUTextureUsageFlags;
	viewFormats?: Iterable<GPUTextureFormat>;
	colorSpace?: PredefinedColorSpace;
	toneMapping?: GPUCanvasToneMapping;
	alphaMode?: GPUCanvasAlphaMode;
}

export interface GPUCanvasContext {
	readonly canvas: object;
	configure( configuration: GPUCanvasConfiguration ): void;
	unconfigure(): void;
	getConfiguration(): GPUCanvasConfiguration | null;
	getCurrentTexture(): GPUTexture;
}

// The host's navigator, where it has one (the package declares no DOM globals).
declare const navigator: { readonly gpu?: unknown };

/**
 * `navigator.gpu` when the host defines it, undefined otherwise.
 */
export function getNavigatorGPU(): GPU | undefined {

	if ( typeof navigator !== 'object' || navigator === null ) return undefined;
	const gpu = navigator.gpu;
	if ( typeof gpu !== 'object' || gpu === null ) return undefined;
	return isGPU( gpu ) ? gpu : undefined;

}

function isGPU( value: object ): value is GPU {

	return 'requestAdapter' in value && typeof value.requestAdapter === 'function';

}
