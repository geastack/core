// SPDX-License-Identifier: Apache-2.0
// The WebGL 2 context of a Gea-compiled Windows program on the D3D12 engine:
// desktop/d3d12's WebGL2-over-D3D12 layer (context.mts and its installers),
// compiled. Its calls reach gea-d3d12.dll through the host functions
// gea/geatsc-plugin.ts generates (gea/native.ts), on the device the engine
// (native/gea_three_gpu_engine.cpp) made: no second dxInit, ids of its own
// (GLObjects.ts GL_ID_BASE). Programs link through the engine's run-time
// translation (GLSL -> HLSL -> DXIL, the run-time rows' path); one that does
// not translate is logged and its link fails.
//
// GeaRenderer.getContext() returns it natively (src/renderers/webgl-fallback/
// WebGLInterop.d3d12.ts), so a game's raw GL code runs unchanged. A buffer the
// game fills from a BufferAttribute's own array (bufferData(ARRAY_BUFFER,
// attribute.array)) is the attribute's device storage from then on: the
// renderer draws what transform feedback writes into it (deviceBuffer).
//
// Differences from the Node context: image sources (DOM images, canvases) do
// not upload, only typed data; uniform blocks, integer samplers and clip
// distances do not link (the run-time translation refuses them); the default
// framebuffer is the engine's.

import { GLConstants } from './GLConstants.js';
import { deviceLimits } from './GLLimits.js';
import {
	dxAttach, dxBeginFeedback, dxBindFramebuffer, dxBlit, dxBlitScissor, dxBuffer, dxBufferRead, dxCheckFramebuffer, dxClear, dxClearMasked,
	dxClearMaskedI32, dxClearMaskedU32, dxCompressed, dxComplete, dxCopyBuffer, dxCopyTexture, dxDeleteBuffer, dxDeleteFramebuffer, dxDeleteTexture,
	dxDraw, dxDrawBuffers, dxDropRead, dxEndFeedback, dxError, dxFence, dxFlush, dxGenerateMipmaps, dxName, dxPauseFeedback, dxPixels,
	dxQueryBegin, dxQueryClock, dxQueryCounter, dxQueryDelete, dxQueryDisjoint, dxQueryEnd, dxQueryResult, dxQuerySupport, dxQueueRead,
	dxRasterizerDiscard, dxRaySupport, dxReadBuffer, dxReadPixels, dxResolveRead, dxSamples, dxStorage, dxSubBuffer, dxTexParameter, dxWait
} from './native.js';
import {
	GL_ID_BASE, GlActiveInfo, GlAttribute, GlBuffer, GlDeviceBuffers, GlFeedbackRange, GlFramebuffer, GlImage, GlLocation, GlPrecision, GlProgram, GlQuery,
	GlRenderbuffer, GlSampler, GlShader, GlSync, GlTexture, GlTransformFeedback, GlUniform, GlVertexArray, QUERY_ACTIVE, QUERY_ENDED, QUERY_NEW
} from './GLObjects.js';
import {
	AnisotropyExtension, BptcExtension, ClipControlExtension, ClipCullDistanceExtension, ColorBufferHalfFloatExtension, DebugRendererInfoExtension,
	DebugShadersExtension, DlssExtension, GlExtension, MultiDrawExtension, Norm16Extension, RayQueryExtension, RgtcExtension, S3tcExtension,
	S3tcSrgbExtension, TimerQueryExtension, compressedFormats, type GlExtensionHost
} from './GLExtensions.js';
import type { WebGL2RenderingContext, WebGLContextAttributes, WebGLExtensionMap, WebGLExtensionConstants } from './WebGL2Types.js';

// Gea core's timer, stated as core states it (no DOM or Node library here).
declare global {
	/**
	 * @gea-host-no-property-writes
	 * @gea-host-deferred-callback
	 */
	function setTimeout( callback: () => void, delayMs?: number ): number
}
/** @gea-host-inert */ declare function geaThreeGlAttach(): number
/** @gea-host-inert */ declare function geaThreeGlLink( id: number, vertex: string, fragment: string, bindings: string, varyings: string, separate: number ): number
/** @gea-host-inert */ declare function geaThreeGlDelete( id: number ): void
/** @gea-host-inert */ declare function geaThreeGlLog(): string
/** @gea-host-inert */ declare function geaThreeGlInfo( id: number, what: number ): number
/** @gea-host-inert */ declare function geaThreeGlUniform( id: number, index: number, field: number ): number
/** @gea-host-inert */ declare function geaThreeGlUniformName( id: number, index: number ): string
/** @gea-host-inert */ declare function geaThreeGlAttribute( id: number, index: number, field: number ): number
/** @gea-host-inert */ declare function geaThreeGlAttributeName( id: number, index: number ): string
/** @gea-host-inert */ declare function geaThreeGlVarying( id: number, index: number, field: number ): number
/** @gea-host-inert */ declare function geaThreeGlVaryingName( id: number, index: number ): string
/** @gea-host-inert */ declare function geaThreeGlSource( id: number, stage: number ): string

/** Typed data a context call reads or writes. */
export type BinaryView = Float32Array | Float64Array | Uint8Array | Uint8ClampedArray | Uint16Array | Uint32Array | Int8Array | Int16Array | Int32Array;
export type BinarySource = BinaryView | ArrayBuffer;
type FloatList = Float32Array | number[];
type IntList = Int32Array | number[];
type UintList = Uint32Array | number[];
/** An image an app hands texImage2D: RGBA bytes and their size (ImageData's shape). */
export interface PixelImage { readonly width: number; readonly height: number; readonly data: Uint8ClampedArray | Uint8Array }

/** What getParameter returns, by name (WebGL's own result types). */
export type GlParameter = number | boolean | string | Int32Array | Float32Array | Uint32Array | boolean[] | GlProgram | GlBuffer | GlTexture |
	GlFramebuffer | GlRenderbuffer | GlVertexArray | GlTransformFeedback | null;
type StringParameter = 0x1F00 | 0x1F01 | 0x1F02 | 0x8B8C | 0x9245 | 0x9246;
type BooleanParameter = 0x0B72 | 0x0BE2 | 0x0B71 | 0x0B90 | 0x0B44 | 0x0C11 | 0x0BD0 | 0x8037 | 0x809E | 0x8C89 | 0x8E24 | 0x8E23 | 0x8FBB | 0x9240 | 0x9241;
type BufferParameter = 0x8894 | 0x8895 | 0x88ED | 0x88EF | 0x8A28 | 0x8C8F | 0x8F36 | 0x8F37;
type TextureParameter = 0x8069 | 0x8514 | 0x8C1D | 0x806A;
type FramebufferParameter = 0x8CA6 | 0x8CAA;

/** The canvas the context reports: the engine's drawing size. */
export class GlCanvas {

	width: number;
	height: number;
	constructor( width: number, height: number ) {

		this.width = width;
		this.height = height;

	}

}

class Converted {

	id: number;
	buffer: GlBuffer | null = null;
	revision = -1;
	first = -1;
	type = -1;
	count = -1;
	output = 0;
	constructor( id: number ) {

		this.id = id;

	}

}

const channelCount = new Map<number, number>( [
	[ 0x1902, 1 ], [ 0x1903, 1 ], [ 0x1906, 1 ], [ 0x1909, 1 ], [ 0x190a, 2 ], [ 0x8227, 2 ],
	[ 0x1907, 3 ], [ 0x1908, 4 ], [ 0x8d94, 1 ], [ 0x8228, 2 ], [ 0x8d98, 3 ], [ 0x8d99, 4 ], [ 0x84f9, 1 ]
] );

/** desktop/d3d12/images.mts pixelBytes. */
export function pixelBytes( format: number, type: number ): number {

	switch ( type ) {

		case 0x8033: case 0x8034: case 0x8363: return 2;
		case 0x8368: case 0x8c3b: case 0x8c3e: case 0x84fa: return 4;
		case 0x8dad: return 8;

	}

	const n = channelCount.get( format );
	if ( n === undefined ) throw new RangeError( 'Unsupported pixel format 0x' + format.toString( 16 ) );
	switch ( type ) {

		case 0x1400: case 0x1401: return n;
		case 0x1402: case 0x1403: case 0x140b: return n * 2;
		case 0x1404: case 0x1405: case 0x1406: return n * 4;
		default: throw new RangeError( 'Unsupported pixel type 0x' + type.toString( 16 ) );

	}

}

function align( bytes: number, alignment: number ): number {

	return Math.ceil( bytes / alignment ) * alignment;

}

/** The bytes of a view, `offset` and `length` counted in its elements (WebGL's srcOffset / length). */
export function bytesOf( source: BinarySource, offset = 0, length = 0 ): Uint8Array {

	let all: Uint8Array;
	let size = 1;
	if ( source instanceof ArrayBuffer ) all = new Uint8Array( source );
	else if ( source instanceof Uint8Array ) all = source;
	else {

		all = new Uint8Array( source.buffer, source.byteOffset, source.byteLength );
		size = source.BYTES_PER_ELEMENT;

	}

	const start = offset * size, bytes = length ? length * size : all.byteLength - start;
	if ( start < 0 || bytes < 0 || start + bytes > all.byteLength ) throw new RangeError( 'Outside source buffer' );
	return start === 0 && bytes === all.byteLength ? all : all.subarray( start, start + bytes );

}

const messageOf = ( error: unknown ): string => error instanceof Error ? error.message : String( error );

export class D3D12WebGL2Context extends GLConstants implements WebGL2RenderingContext, GlExtensionHost {

	readonly canvas: GlCanvas;
	drawingBufferColorSpace: 'display-p3' | 'srgb' = 'srgb';
	unpackColorSpace: 'display-p3' | 'srgb' = 'srgb';
	private lost = false;
	private next = GL_ID_BASE;
	private readonly rendererName: string;

	// ---- state.mts: Renderer::State in native.cpp, enum values as they are; float fields share its words.
	private readonly s = new Uint32Array( 48 );
	private readonly sf = new Float32Array( this.s.buffer );
	private readonly enabled = new Set<number>();
	private cull = 0x0405;
	private depthFn = 0x0201;
	private blendEq = 0x8006;
	private stencilFn = 0x0207;
	private offsetFactor = 0;
	private offsetUnits = 0;
	private clearDepthValue = 1;
	private clearStencilValue = 0;
	private readonly clearColorValue = new Float32Array( 4 );
	private clipMask = 0;
	private clip = 0;
	private frontFaceMode = 0x0901;
	private clipOrigin = 0x8ca1;
	private clipDepth = 0x935e;
	private lineWidthValue = 1;
	readonly drawStatistics = { submissions: 0, triangles: 0, instances: 0 };

	// ---- buffers.mts.
	private readonly targets = new Map<number, GlBuffer | null>();
	private readonly groups: ( GlBuffer | null )[] = [];
	private readonly defaults = new Float32Array( 32 * 4 );
	private readonly mainArray = new GlVertexArray();
	private array: GlVertexArray;
	private readonly converted = new Map<number, Converted>();
	private listStrips = false;
	/** Buffers filled from a typed array an attribute owns: the renderer streams them in its place. */
	private readonly devices = new GlDeviceBuffers();
	/** Bumped whenever `devices` changes, so the renderer looks again. */
	get deviceGeneration(): number { return this.devices.generation; }

	// ---- images.mts.
	private readonly units: Map<number, GlTexture | null>[] = [];
	private unit = 0;
	private renderbuffer: GlRenderbuffer | null = null;
	private drawFramebuffer: GlFramebuffer | null = null;
	private readFramebuffer: GlFramebuffer | null = null;
	private readonly pixelStore = new Map<number, number>();
	private flipY = false;
	private premultiplyAlpha = false;

	// ---- programs.mts.
	private current: GlProgram | null = null;
	private readonly slots = new Int32Array( 64 );
	private readonly samplerTargets = new Map<number, number>();

	// ---- feedback.mts.
	private readonly fallbackFeedback = new GlTransformFeedback();
	private feedback: GlTransformFeedback;
	private discard = false;
	private readonly feedbackSlots = new Uint32Array( 12 );
	private primitivesWritten = 0;

	// ---- queries.mts.
	private readonly querySupport: number;
	private readonly queryOut = new Float64Array( 1 );
	private readonly activeSamples: GlQuery[] = [];
	private activePrimitives: GlQuery | null = null;
	private activeTime: GlQuery | null = null;
	private epoch = 0;
	private epochScheduled = false;
	private nextQuery = 1;

	// ---- extensions (context.mts).
	private readonly extensions = new Map<string, GlExtension>();
	private readonly clipControlExtension: ClipControlExtension;
	private readonly timerExtension: TimerQueryExtension | null;
	private readonly multiDrawExtension: MultiDrawExtension;
	private readonly rayQuery: RayQueryExtension | null;
	private readonly dlss: DlssExtension;
	private readonly debugShaders = new DebugShadersExtension();

	constructor( width: number, height: number ) {

		super();
		this.canvas = new GlCanvas( width, height );
		if ( ! geaThreeGlAttach() ) throw new Error( 'D3D12 WebGL 2 context: the engine has no Direct3D 12 device: ' + dxError() );
		this.rendererName = 'Direct3D 12 (' + dxName() + ')';
		this.array = this.mainArray;
		this.feedback = this.fallbackFeedback;
		for ( let i = 3; i < this.defaults.length; i += 4 ) this.defaults[ i ] = 1;
		for ( let i = 0; i < 32; i ++ ) this.units.push( new Map<number, GlTexture | null>() );
		this.querySupport = dxQuerySupport();
		for ( const [ target, types ] of [
			[ this.TEXTURE_2D, [ this.SAMPLER_2D, this.SAMPLER_2D_SHADOW, this.INT_SAMPLER_2D, this.UNSIGNED_INT_SAMPLER_2D ] ],
			[ this.TEXTURE_CUBE_MAP, [ this.SAMPLER_CUBE, this.SAMPLER_CUBE_SHADOW, this.INT_SAMPLER_CUBE, this.UNSIGNED_INT_SAMPLER_CUBE ] ],
			[ this.TEXTURE_3D, [ this.SAMPLER_3D, this.INT_SAMPLER_3D, this.UNSIGNED_INT_SAMPLER_3D ] ],
			[ this.TEXTURE_2D_ARRAY, [ this.SAMPLER_2D_ARRAY, this.SAMPLER_2D_ARRAY_SHADOW, this.INT_SAMPLER_2D_ARRAY, this.UNSIGNED_INT_SAMPLER_2D_ARRAY ] ]
		] satisfies [ number, number[] ][] ) for ( const type of types ) this.samplerTargets.set( type, target );
		// Pixel store defaults.
		this.pixelStore.set( this.PACK_ALIGNMENT, 4 );
		this.pixelStore.set( this.UNPACK_ALIGNMENT, 4 );
		this.pixelStore.set( this.UNPACK_COLORSPACE_CONVERSION_WEBGL, this.BROWSER_DEFAULT_WEBGL );
		// Extensions.
		this.clipControlExtension = new ClipControlExtension( this );
		this.multiDrawExtension = new MultiDrawExtension( this );
		this.timerExtension = this.querySupport & 2 ? new TimerQueryExtension( this ) : null;
		this.rayQuery = dxRaySupport() ? new RayQueryExtension( this ) : null;
		this.dlss = new DlssExtension( this );
		const list: GlExtension[] = [ new ClipCullDistanceExtension(), new Norm16Extension(), new GlExtension( 'EXT_color_buffer_float' ),
			new ColorBufferHalfFloatExtension(), new GlExtension( 'OES_texture_float_linear' ), new AnisotropyExtension(), new DebugRendererInfoExtension(),
			new S3tcExtension(), new S3tcSrgbExtension(), new BptcExtension(), new RgtcExtension(), this.clipControlExtension, this.debugShaders,
			this.multiDrawExtension, this.dlss ];
		if ( this.timerExtension ) list.push( this.timerExtension );
		if ( this.rayQuery ) list.push( this.rayQuery );
		for ( const extension of list ) this.extensions.set( extension.name.toLowerCase(), extension );
		// state.mts's initial state.
		this.enabled.add( this.DITHER );
		this.frontFace( this.CCW );
		this.colorMask( true, true, true, true );
		this.depthMask( true );
		this.depthRange( 0, 1 );
		this.stencilFunc( this.ALWAYS, 0, 0xffffffff );
		this.stencilOp( this.KEEP, this.KEEP, this.KEEP );
		this.stencilMask( 0xffffffff );
		this.blendEquation( this.FUNC_ADD );
		this.blendFunc( this.ONE, this.ZERO );
		this.viewport( 0, 0, width, height );
		this.scissor( 0, 0, width, height );

	}

	get drawingBufferWidth(): number {

		return this.canvas.width;

	}

	get drawingBufferHeight(): number {

		return this.canvas.height;

	}

	/** Throws the DLL's message for a zero result. */
	check( result: number ): number {

		if ( ! result ) throw new Error( 'Direct3D 12: ' + dxError() );
		return result;

	}

	private nextId(): number {

		return this.next ++;

	}

	/** The DLL buffer the renderer streams for an attribute's array (0: none). */
	deviceBuffer( array: Float32Array ): number {

		return this.devices.id( array );

	}

	// ------------------------------------------------------------ context

	isContextLost(): boolean {

		return this.lost;

	}

	/** WEBGL_lose_context's effect: calls fail until restore (GeaRenderer.forceContextLoss). */
	lose(): void {

		this.lost = true;

	}

	restore(): void {

		this.lost = false;

	}

	getError(): number {

		return this.lost ? this.CONTEXT_LOST_WEBGL : this.NO_ERROR;

	}

	getContextAttributes(): WebGLContextAttributes | null {

		return { alpha: false, depth: true, stencil: true, antialias: false, preserveDrawingBuffer: true, premultipliedAlpha: true, xrCompatible: false };

	}

	getSupportedExtensions(): string[] | null {

		const names: string[] = [];
		for ( const extension of this.extensions.values() ) names.push( extension.name );
		return names;

	}

	getExtension( name: 'GEA_dlss' ): DlssExtension | null;
	getExtension( name: 'GEA_ray_query' ): RayQueryExtension | null;
	getExtension( name: 'EXT_disjoint_timer_query_webgl2' ): TimerQueryExtension | null;
	getExtension( name: 'EXT_clip_control' ): ClipControlExtension | null;
	getExtension( name: 'WEBGL_debug_renderer_info' ): DebugRendererInfoExtension | null;
	getExtension( name: 'WEBGL_debug_shaders' ): DebugShadersExtension | null;
	getExtension( name: 'WEBGL_multi_draw' ): MultiDrawExtension | null;
	getExtension( name: 'EXT_texture_filter_anisotropic' ): AnisotropyExtension | null;
	getExtension( name: 'EXT_color_buffer_half_float' ): ColorBufferHalfFloatExtension | null;
	getExtension<K extends keyof WebGLExtensionMap>( name: K ): WebGLExtensionMap[ K ] | null;
	getExtension( name: string ): GlExtension | null;
	getExtension( name: string ): GlExtension | null {

		return this.extensions.get( name.toLowerCase() ) ?? null;

	}

	getShaderPrecisionFormat( _shaderType: number, precision: number ): GlPrecision | null {

		return precision === this.HIGH_INT || precision === this.MEDIUM_INT || precision === this.LOW_INT ? new GlPrecision( 31, 30, 0 ) : new GlPrecision( 127, 127, 23 );

	}

	getParameter( pname: StringParameter ): string;
	getParameter( pname: BooleanParameter ): boolean;
	getParameter( pname: 0x0BA2 | 0x0C10 | 0x0D3A ): Int32Array;
	getParameter( pname: 0x846D | 0x846E | 0x0B70 | 0x0C22 | 0x8005 ): Float32Array;
	getParameter( pname: 0x86A3 ): Uint32Array;
	getParameter( pname: 0x0C23 ): boolean[];
	getParameter( pname: 0x8B8D ): GlProgram | null;
	getParameter( pname: BufferParameter ): GlBuffer | null;
	getParameter( pname: TextureParameter ): GlTexture | null;
	getParameter( pname: FramebufferParameter ): GlFramebuffer | null;
	getParameter( pname: 0x8CA7 ): GlRenderbuffer | null;
	getParameter( pname: 0x85B5 ): GlVertexArray | null;
	getParameter( pname: 0x8E25 ): GlTransformFeedback | null;
	getParameter( pname: number ): number;
	getParameter( pname: number ): GlParameter {

		switch ( pname ) {

			case 0x1F00: return 'Geastack';
			case 0x1F01: return this.rendererName;
			case 0x1F02: return 'WebGL 2.0 (Gea Direct3D 12)';
			case 0x8B8C: return 'WebGL GLSL ES 3.00';
			case 0x9245: return 'Geastack';
			case 0x9246: return this.rendererName;
			case 0x0B72: return this.s[ 10 ] !== 0;
			case 0x0C23: return [ ( this.s[ 11 ] & 1 ) !== 0, ( this.s[ 11 ] & 2 ) !== 0, ( this.s[ 11 ] & 4 ) !== 0, ( this.s[ 11 ] & 8 ) !== 0 ];
			case 0x0BE2: case 0x0B71: case 0x0B90: case 0x0B44: case 0x0C11: case 0x0BD0: case 0x8037: case 0x809E: return this.enabled.has( pname );
			case 0x8C89: return this.discard;
			case 0x8E24: return this.feedback.active;
			case 0x8E23: return this.feedback.paused;
			case 0x8FBB: return dxQueryDisjoint() !== 0;
			case 0x9240: return this.flipY;
			case 0x9241: return this.premultiplyAlpha;
			case 0x0BA2: return new Int32Array( [ this.s[ 18 ], this.s[ 19 ], this.s[ 20 ], this.s[ 21 ] ] );
			case 0x0C10: return new Int32Array( [ this.s[ 23 ], this.s[ 24 ], this.s[ 25 ], this.s[ 26 ] ] );
			case 0x0D3A: return new Int32Array( [ 16384, 16384 ] );
			case 0x846D: return new Float32Array( [ 1, 1024 ] );
			case 0x846E: return new Float32Array( [ 1, 1 ] );
			case 0x0B70: return new Float32Array( [ this.sf[ 29 ], this.sf[ 30 ] ] );
			case 0x0C22: return new Float32Array( this.clearColorValue );
			case 0x8005: return new Float32Array( [ this.sf[ 31 ], this.sf[ 32 ], this.sf[ 33 ], this.sf[ 34 ] ] );
			case 0x86A3: return new Uint32Array( compressedFormats );
			case 0x8B8D: return this.current;
			case 0x8894: return this.buffer( this.ARRAY_BUFFER );
			case 0x8895: return this.buffer( this.ELEMENT_ARRAY_BUFFER );
			case 0x88ED: return this.buffer( this.PIXEL_PACK_BUFFER );
			case 0x88EF: return this.buffer( this.PIXEL_UNPACK_BUFFER );
			case 0x8A28: return this.buffer( this.UNIFORM_BUFFER );
			case 0x8C8F: return this.buffer( this.TRANSFORM_FEEDBACK_BUFFER );
			case 0x8F36: return this.buffer( this.COPY_READ_BUFFER );
			case 0x8F37: return this.buffer( this.COPY_WRITE_BUFFER );
			case 0x8069: return this.binding( this.TEXTURE_2D );
			case 0x8514: return this.binding( this.TEXTURE_CUBE_MAP );
			case 0x8C1D: return this.binding( this.TEXTURE_2D_ARRAY );
			case 0x806A: return this.binding( this.TEXTURE_3D );
			case 0x8CA6: return this.drawFramebuffer;
			case 0x8CAA: return this.readFramebuffer;
			case 0x8CA7: return this.renderbuffer;
			case 0x85B5: return this.array === this.mainArray ? null : this.array;
			case 0x8E25: return this.feedback === this.fallbackFeedback ? null : this.feedback;

		}

		if ( pname >= 0x3000 && pname <= 0x3007 ) return this.isEnabled( pname );
		return this.numberParameter( pname );

	}

	private numberParameter( pname: number ): number {

		switch ( pname ) {

			case this.MAX_TEXTURE_IMAGE_UNITS: return deviceLimits.maxTextures;
			case this.MAX_VERTEX_TEXTURE_IMAGE_UNITS: return deviceLimits.maxVertexTextures;
			case this.MAX_COMBINED_TEXTURE_IMAGE_UNITS: return 32;
			case this.MAX_TEXTURE_SIZE: case this.MAX_RENDERBUFFER_SIZE: return deviceLimits.maxTextureSize;
			case this.MAX_CUBE_MAP_TEXTURE_SIZE: return deviceLimits.maxCubemapSize;
			case this.MAX_3D_TEXTURE_SIZE: case this.MAX_ARRAY_TEXTURE_LAYERS: return 2048;
			case this.MAX_VERTEX_ATTRIBS: return deviceLimits.maxAttributes;
			case this.MAX_VARYING_VECTORS: return deviceLimits.maxVaryings;
			case this.MAX_VERTEX_UNIFORM_VECTORS: return deviceLimits.maxVertexUniforms;
			case this.MAX_FRAGMENT_UNIFORM_VECTORS: return deviceLimits.maxFragmentUniforms;
			case this.MAX_VERTEX_UNIFORM_COMPONENTS: case this.MAX_FRAGMENT_UNIFORM_COMPONENTS: return 16384;
			case this.MAX_VERTEX_UNIFORM_BLOCKS: case this.MAX_FRAGMENT_UNIFORM_BLOCKS: return 12;
			case this.MAX_COMBINED_UNIFORM_BLOCKS: case this.MAX_UNIFORM_BUFFER_BINDINGS: return 24;
			case this.MAX_UNIFORM_BLOCK_SIZE: return 65536;
			case this.UNIFORM_BUFFER_OFFSET_ALIGNMENT: return 256;
			case this.MAX_DRAW_BUFFERS: case this.MAX_COLOR_ATTACHMENTS: return 8;
			case this.SAMPLES: case this.SAMPLE_BUFFERS: return 0;
			case this.MAX_SAMPLES: return dxSamples( this.RGBA8 );
			case this.IMPLEMENTATION_COLOR_READ_FORMAT: return this.RGBA;
			case this.IMPLEMENTATION_COLOR_READ_TYPE: return this.UNSIGNED_BYTE;
			case this.RED_BITS: case this.GREEN_BITS: case this.BLUE_BITS: case this.ALPHA_BITS: case this.STENCIL_BITS: return 8;
			case this.DEPTH_BITS: return 24;
			case this.LINE_WIDTH: return this.lineWidthValue;
			case this.ACTIVE_TEXTURE: return this.TEXTURE0 + this.unit;
			case this.FRONT_FACE: return this.frontFaceMode;
			case 0x84ff: return deviceLimits.maxAnisotropy;
			case 0x0d32: case 0x82f9: case 0x82fa: return 8;
			case 0x935c: return this.clipOrigin;
			case 0x935d: return this.clipDepth;
			case this.MAX_TRANSFORM_FEEDBACK_INTERLEAVED_COMPONENTS: return 64;
			case this.MAX_TRANSFORM_FEEDBACK_SEPARATE_ATTRIBS: case this.MAX_TRANSFORM_FEEDBACK_SEPARATE_COMPONENTS: return 4;
			case 0x8e28: {

				const ns = dxQueryClock();
				if ( ns < 0 ) this.check( 0 );
				return ns;

			}

		}

		return this.pixelStore.get( pname ) ?? 0;

	}

	getInternalformatParameter( target: number, format: number, pname: number ): Int32Array | null {

		if ( target !== this.RENDERBUFFER || pname !== this.SAMPLES ) return null;
		const list: number[] = [];
		for ( let n = dxSamples( format ); n > 1; n >>= 1 ) list.push( n );
		return new Int32Array( list );

	}

	hint( _target: number, _mode: number ): void {}

	flush(): void {

		this.check( dxFlush() );

	}

	finish(): void {

		this.check( dxWait() );

	}

	/** The drawing size follows the engine's (GeaRenderer.setSize). */
	resize( width: number, height: number ): void {

		this.canvas.width = Math.max( 1, Math.trunc( width ) );
		this.canvas.height = Math.max( 1, Math.trunc( height ) );

	}

	// ------------------------------------------------------------ sync

	fenceSync( condition: number, flags: number ): GlSync | null {

		if ( condition !== this.SYNC_GPU_COMMANDS_COMPLETE || flags ) throw new Error( 'Invalid fence' );
		return new GlSync( this.check( dxFence() ) );

	}

	clientWaitSync( sync: GlSync, _flags: number, timeout: number ): number {

		if ( ! sync.value ) return this.WAIT_FAILED;
		const status = this.check( dxComplete( sync.value, timeout > 0 ? 1 : 0 ) );
		return status === 1 ? this.CONDITION_SATISFIED : this.TIMEOUT_EXPIRED;

	}

	waitSync( _sync: GlSync, _flags: number, _timeout: number ): void {}

	deleteSync( sync: GlSync | null ): void {

		if ( sync ) sync.value = 0;

	}

	isSync( sync: GlSync | null ): boolean {

		return sync !== null && sync.value !== 0;

	}

	getSyncParameter( sync: GlSync, pname: number ): number {

		if ( pname === this.SYNC_STATUS ) return sync.value && dxComplete( sync.value, 0 ) === 1 ? this.SIGNALED : this.UNSIGNALED;
		if ( pname === this.OBJECT_TYPE ) return this.SYNC_FENCE;
		if ( pname === this.SYNC_CONDITION ) return this.SYNC_GPU_COMMANDS_COMPLETE;
		return 0;

	}

	// ------------------------------------------------------------ state

	private apply( cap: number ): void {

		const on = this.enabled.has( cap );
		if ( cap >= 0x3000 && cap <= 0x3007 ) {

			const bit = 1 << ( cap - 0x3000 );
			this.clipMask = on ? this.clipMask | bit : this.clipMask & ~ bit;
			return;

		}

		const s = this.s, f = this.sf;
		switch ( cap ) {

			case this.CULL_FACE: s[ 7 ] = on ? this.cull : 0; break;
			case this.DEPTH_TEST: s[ 9 ] = on ? this.depthFn : 0; break;
			case this.BLEND: s[ 12 ] = on ? this.blendEq : 0; break;
			case this.SCISSOR_TEST: s[ 22 ] = on ? 1 : 0; break;
			case this.POLYGON_OFFSET_FILL: f[ 27 ] = on ? this.offsetFactor : 0; f[ 28 ] = on ? this.offsetUnits : 0; break;
			case this.STENCIL_TEST: s[ 35 ] = on ? this.stencilFn : 0; break;
			case this.SAMPLE_ALPHA_TO_COVERAGE: s[ 42 ] = on ? 1 : 0; break;

		}

	}

	enable( cap: number ): void {

		// RASTERIZER_DISCARD drops rasterization and Clear/ClearBuffer*.
		if ( cap === this.RASTERIZER_DISCARD ) {

			if ( ! this.discard ) this.check( dxRasterizerDiscard( 1 ) );
			this.discard = true;

		}

		this.enabled.add( cap );
		this.apply( cap );

	}

	disable( cap: number ): void {

		if ( cap === this.RASTERIZER_DISCARD ) {

			if ( this.discard ) this.check( dxRasterizerDiscard( 0 ) );
			this.discard = false;

		}

		this.enabled.delete( cap );
		this.apply( cap );

	}

	isEnabled( cap: number ): boolean {

		return this.enabled.has( cap );

	}

	cullFace( mode: number ): void {

		this.cull = mode;
		this.apply( this.CULL_FACE );

	}

	frontFace( mode: number ): void {

		this.frontFaceMode = mode;
		// The upper-left origin flips window Y and reverses the signed area
		// test, preserving culling and gl_FrontFacing in logical clip space.
		this.s[ 8 ] = this.clip & 1 ? ( mode === this.CW ? this.CCW : this.CW ) : mode;

	}

	clipControl( origin: number, depth: number ): void {

		if ( ( origin !== 0x8ca1 && origin !== 0x8ca2 ) || ( depth !== 0x935e && depth !== 0x935f ) ) throw new RangeError( 'Invalid clip convention' );
		this.clip = ( origin === 0x8ca2 ? 1 : 0 ) | ( depth === 0x935f ? 2 : 0 );
		this.clipOrigin = origin;
		this.clipDepth = depth;
		this.frontFace( this.frontFaceMode );

	}

	clipState(): number {

		return this.clip;

	}

	depthFunc( func: number ): void {

		this.depthFn = func;
		this.apply( this.DEPTH_TEST );

	}

	depthMask( flag: boolean ): void {

		this.s[ 10 ] = flag ? 1 : 0;

	}

	colorMask( red: boolean, green: boolean, blue: boolean, alpha: boolean ): void {

		this.s[ 11 ] = ( red ? 1 : 0 ) | ( green ? 2 : 0 ) | ( blue ? 4 : 0 ) | ( alpha ? 8 : 0 );

	}

	blendEquationSeparate( modeRGB: number, modeAlpha: number ): void {

		this.blendEq = modeRGB;
		this.s[ 13 ] = modeAlpha;
		this.apply( this.BLEND );

	}

	blendEquation( mode: number ): void {

		this.blendEquationSeparate( mode, mode );

	}

	blendFuncSeparate( srcRGB: number, dstRGB: number, srcAlpha: number, dstAlpha: number ): void {

		const s = this.s;
		s[ 14 ] = srcRGB;
		s[ 15 ] = dstRGB;
		s[ 16 ] = srcAlpha;
		s[ 17 ] = dstAlpha;

	}

	blendFunc( sfactor: number, dfactor: number ): void {

		this.blendFuncSeparate( sfactor, dfactor, sfactor, dfactor );

	}

	viewport( x: number, y: number, width: number, height: number ): void {

		const s = this.s;
		s[ 18 ] = x;
		s[ 19 ] = y;
		s[ 20 ] = width;
		s[ 21 ] = height;

	}

	scissor( x: number, y: number, width: number, height: number ): void {

		const s = this.s;
		s[ 23 ] = x;
		s[ 24 ] = y;
		s[ 25 ] = width;
		s[ 26 ] = height;

	}

	polygonOffset( factor: number, units: number ): void {

		this.offsetFactor = factor;
		this.offsetUnits = units;
		this.apply( this.POLYGON_OFFSET_FILL );

	}

	depthRange( zNear: number, zFar: number ): void {

		this.sf[ 29 ] = zNear;
		this.sf[ 30 ] = zFar;

	}

	blendColor( red: number, green: number, blue: number, alpha: number ): void {

		const f = this.sf;
		f[ 31 ] = red;
		f[ 32 ] = green;
		f[ 33 ] = blue;
		f[ 34 ] = alpha;

	}

	stencilFunc( func: number, ref: number, mask: number ): void {

		this.stencilFn = func;
		this.s[ 36 ] = ref;
		this.s[ 37 ] = mask;
		this.apply( this.STENCIL_TEST );

	}

	stencilFuncSeparate( _face: number, func: number, ref: number, mask: number ): void {

		this.stencilFunc( func, ref, mask );

	}

	stencilMask( mask: number ): void {

		this.s[ 38 ] = mask;

	}

	stencilMaskSeparate( _face: number, mask: number ): void {

		this.stencilMask( mask );

	}

	stencilOp( fail: number, zfail: number, zpass: number ): void {

		const s = this.s;
		s[ 39 ] = fail;
		s[ 40 ] = zfail;
		s[ 41 ] = zpass;

	}

	stencilOpSeparate( _face: number, fail: number, zfail: number, zpass: number ): void {

		this.stencilOp( fail, zfail, zpass );

	}

	lineWidth( _width: number ): void {

		this.lineWidthValue = 1;

	}

	sampleCoverage( _value: number, _invert: boolean ): void {}

	clearColor( red: number, green: number, blue: number, alpha: number ): void {

		const c = this.clearColorValue;
		c[ 0 ] = red;
		c[ 1 ] = green;
		c[ 2 ] = blue;
		c[ 3 ] = alpha;

	}

	clearDepth( depth: number ): void {

		this.clearDepthValue = depth;

	}

	clearStencil( s: number ): void {

		this.clearStencilValue = s;

	}

	private masked( mask: number ): number {

		const s = this.s;
		if ( ! s[ 10 ] ) mask &= ~ this.DEPTH_BUFFER_BIT;
		if ( ! s[ 11 ] ) mask &= ~ this.COLOR_BUFFER_BIT;
		if ( ! ( s[ 38 ] & 255 ) ) mask &= ~ this.STENCIL_BUFFER_BIT;
		return this.discard ? 0 : mask;

	}

	private clearRect(): [ number, number, number, number ] {

		const s = this.s;
		return [ s[ 23 ] | 0, s[ 24 ] | 0, s[ 22 ] ? s[ 25 ] : - 1, s[ 22 ] ? s[ 26 ] : - 1 ];

	}

	private clearFloat( mask: number, rgba: Float32Array, depth: number, stencil: number, index: number ): void {

		mask = this.masked( mask );
		if ( ! mask ) return;
		const s = this.s, [ x, y, w, h ] = this.clearRect();
		if ( ( mask & this.COLOR_BUFFER_BIT && s[ 11 ] !== 15 ) || ( mask & this.STENCIL_BUFFER_BIT && ( s[ 38 ] & 255 ) !== 255 ) ) {

			this.check( dxClearMasked( mask, rgba, this.FLOAT, depth, stencil >>> 0, index, x, y, w, h, s[ 11 ], s[ 38 ] ) );
			return;

		}

		this.check( dxClear( mask, rgba[ 0 ], rgba[ 1 ], rgba[ 2 ], rgba[ 3 ], depth, stencil >>> 0, index, x, y, w, h ) );

	}

	clear( mask: number ): void {

		this.clearFloat( mask, this.clearColorValue, this.clearDepthValue, this.clearStencilValue, - 1 );

	}

	clearBufferfv( buffer: number, drawbuffer: number, values: FloatList, srcOffset = 0 ): void {

		if ( buffer === this.DEPTH ) return this.clearFloat( this.DEPTH_BUFFER_BIT, this.clearColorValue, values[ srcOffset ], 0, - 1 );
		const rgba = new Float32Array( 4 );
		for ( let i = 0; i < 4; i ++ ) rgba[ i ] = values[ srcOffset + i ];
		this.clearFloat( this.COLOR_BUFFER_BIT, rgba, 1, 0, drawbuffer );

	}

	clearBufferiv( buffer: number, drawbuffer: number, values: IntList, srcOffset = 0 ): void {

		if ( buffer === this.STENCIL ) return this.clearFloat( this.STENCIL_BUFFER_BIT, this.clearColorValue, 1, values[ srcOffset ], - 1 );
		if ( ! this.masked( this.COLOR_BUFFER_BIT ) ) return;
		const rgba = new Int32Array( 4 ), [ x, y, w, h ] = this.clearRect();
		for ( let i = 0; i < 4; i ++ ) rgba[ i ] = values[ srcOffset + i ];
		this.check( dxClearMaskedI32( this.COLOR_BUFFER_BIT, rgba, this.INT, 1, 0, drawbuffer, x, y, w, h, this.s[ 11 ], this.s[ 38 ] ) );

	}

	clearBufferuiv( _buffer: number, drawbuffer: number, values: UintList, srcOffset = 0 ): void {

		if ( ! this.masked( this.COLOR_BUFFER_BIT ) ) return;
		const rgba = new Uint32Array( 4 ), [ x, y, w, h ] = this.clearRect();
		for ( let i = 0; i < 4; i ++ ) rgba[ i ] = values[ srcOffset + i ];
		this.check( dxClearMaskedU32( this.COLOR_BUFFER_BIT, rgba, this.UNSIGNED_INT, 1, 0, drawbuffer, x, y, w, h, this.s[ 11 ], this.s[ 38 ] ) );

	}

	clearBufferfi( _buffer: number, drawbuffer: number, depth: number, stencil: number ): void {

		this.clearFloat( this.DEPTH_BUFFER_BIT | this.STENCIL_BUFFER_BIT, this.clearColorValue, depth, stencil, drawbuffer );

	}

	blitFramebuffer( srcX0: number, srcY0: number, srcX1: number, srcY1: number, dstX0: number, dstY0: number, dstX1: number, dstY1: number, mask: number, filter: number ): void {

		const s = this.s;
		this.check( s[ 22 ] ? dxBlitScissor( srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter, s[ 23 ] | 0, s[ 24 ] | 0, s[ 25 ], s[ 26 ] )
			: dxBlit( srcX0, srcY0, srcX1, srcY1, dstX0, dstY0, dstX1, dstY1, mask, filter ) );

	}

	// ------------------------------------------------------------ buffers

	createBuffer(): GlBuffer {

		return new GlBuffer( this.nextId() );

	}

	isBuffer( buffer: GlBuffer | null ): boolean {

		return buffer !== null && ! buffer.deleted;

	}

	private buffer( target: number ): GlBuffer | null {

		return ( target === this.ELEMENT_ARRAY_BUFFER ? this.array.element : this.targets.get( target ) ) ?? null;

	}

	private bound( target: number ): GlBuffer {

		const b = this.buffer( target );
		if ( ! b ) throw new Error( 'No buffer bound to target ' + target );
		return b;

	}

	private isGpuTarget( target: number ): boolean {

		return target === this.ARRAY_BUFFER || target === this.ELEMENT_ARRAY_BUFFER || target === this.TRANSFORM_FEEDBACK_BUFFER ||
			target === this.COPY_READ_BUFFER || target === this.COPY_WRITE_BUFFER;

	}

	// Pixel pack writes run on the graphics queue. Only a client read or partial overwrite needs a CPU copy.
	private resolveRead( b: GlBuffer | null ): void {

		if ( ! b ) return;
		if ( b.gpuNewer ) {

			// Transform feedback or a GPU copy wrote it after the CPU shadow.
			if ( b.data && b.size ) this.check( dxBufferRead( b.id, 0, b.size, b.data ) );
			b.gpuNewer = false;
			b.revision ++;

		}

		if ( ! b.pendingRead || ! b.data ) return;
		this.check( dxResolveRead( b.id, b.data.byteLength, b.data ) );
		b.pendingRead = false;
		b.revision ++;

	}

	// Buffers that the GPU writes or copies need device storage whatever target first filled them.
	private ensureGpu( b: GlBuffer ): void {

		if ( b.gpu || ! b.size ) return;
		this.resolveRead( b );
		const v = b.data ?? new Uint8Array( b.size );
		this.check( dxBuffer( b.id, v.byteLength, v ) );
		b.gpu = true;

	}

	private gpuWritten( b: GlBuffer ): void {

		b.gpuNewer = b.data !== null;
		b.revision ++;

	}

	private dropRead( b: GlBuffer ): void {

		if ( ! b.pendingRead ) return;
		this.check( dxDropRead( b.id ) );
		b.pendingRead = false;

	}

	private bindTo( target: number, b: GlBuffer | null ): void {

		if ( target === this.ELEMENT_ARRAY_BUFFER ) this.array.element = b;
		else this.targets.set( target, b );

	}

	bindBuffer( target: number, buffer: GlBuffer | null ): void {

		this.bindTo( target, buffer );

	}

	bindBufferBase( target: number, index: number, buffer: GlBuffer | null ): void {

		if ( target === this.TRANSFORM_FEEDBACK_BUFFER ) return this.bindBufferRange( target, index, buffer, 0, 0 );
		if ( target !== this.UNIFORM_BUFFER ) throw new Error( 'Unsupported indexed buffer target ' + target );
		while ( this.groups.length <= index ) this.groups.push( null );
		this.groups[ index ] = buffer;
		this.bindTo( target, buffer );

	}

	// Indexed transform feedback bindings belong to the bound transform feedback object.
	bindBufferRange( target: number, index: number, buffer: GlBuffer | null, offset: number, size: number ): void {

		if ( target !== this.TRANSFORM_FEEDBACK_BUFFER ) throw new Error( 'Unsupported indexed buffer range target ' + target );
		if ( index < 0 || index >= 4 ) throw new RangeError( 'Transform feedback binding index outside 0-3' );
		if ( this.streaming() ) throw new Error( 'INVALID_OPERATION: transform feedback is active' );
		if ( offset % 4 || size % 4 ) throw new Error( 'INVALID_VALUE: transform feedback range must be 4-byte aligned' );
		this.feedback.bindings[ index ] = buffer ? new GlFeedbackRange( buffer, offset, size ) : null;
		this.bindTo( target, buffer );

	}

	deleteBuffer( buffer: GlBuffer | null ): void {

		if ( ! buffer || buffer.deleted ) return;
		this.dropRead( buffer );
		buffer.deleted = true;
		if ( buffer.gpu ) this.check( dxDeleteBuffer( buffer.id ) );
		for ( const [ target, value ] of this.targets ) if ( value === buffer ) this.targets.set( target, null );
		for ( let i = 0; i < this.groups.length; i ++ ) if ( this.groups[ i ] === buffer ) this.groups[ i ] = null;
		this.devices.associate( buffer, null );
		this.dropFromArray( this.mainArray, buffer );

	}

	private dropFromArray( vao: GlVertexArray, b: GlBuffer ): void {

		if ( vao.element === b ) vao.element = null;
		for ( let i = 0; i < 32; i ++ ) if ( vao.saved[ i ] === b.id ) vao.attrs[ 8 * i ] = vao.saved[ i ] = 0;

	}

	bufferData( target: number, size: number, usage: number ): void;
	bufferData( target: number, srcData: BinarySource | null, usage: number ): void;
	bufferData( target: number, srcData: BinaryView, usage: number, srcOffset: number, length?: number ): void;
	bufferData( target: number, src: number | BinarySource | null, usage: number, srcOffset = 0, length = 0 ): void {

		const b = this.bound( target );
		if ( src === null ) throw new TypeError( 'bufferData needs a size or source data' );
		const sized = typeof src === 'number';
		const v = typeof src === 'number' ? new Uint8Array( src ) : bytesOf( src, srcOffset, length );
		this.dropRead( b );
		b.size = v.byteLength;
		b.usage = usage;
		b.revision ++;
		if ( target !== this.ARRAY_BUFFER ) b.data = sized ? v : v.slice();
		b.gpuNewer = false;
		if ( this.isGpuTarget( target ) || b.gpu ) {

			if ( v.length ) {

				this.check( dxBuffer( b.id, v.length, v ) );
				b.gpu = true;

			}

		}

		// bufferData replaces the entire store. Reallocation by size, partial
		// uploads or non-float data must release any earlier association.
		const whole = target === this.ARRAY_BUFFER && srcOffset === 0 && length === 0;
		this.devices.associate( b, whole && src instanceof Float32Array ? src : null );

	}

	bufferSubData( target: number, dstByteOffset: number, srcData: BinarySource ): void;
	bufferSubData( target: number, dstByteOffset: number, srcData: BinaryView, srcOffset: number, length?: number ): void;
	bufferSubData( target: number, dst: number, src: BinarySource, srcOffset = 0, length = 0 ): void {

		const b = this.bound( target ), v = bytesOf( src, srcOffset, length );
		if ( dst < 0 || dst + v.byteLength > b.size ) throw new RangeError( 'Outside destination buffer' );
		if ( ! dst && v.byteLength === b.size ) {

			this.dropRead( b );
			b.gpuNewer = false;

		} else this.resolveRead( b );
		if ( b.data ) b.data.set( v, dst );
		b.revision ++;
		if ( b.gpu && v.length ) this.check( dxSubBuffer( b.id, dst, v.byteLength, v ) );

	}

	getBufferSubData( target: number, srcByteOffset: number, dstBuffer: BinaryView, dstOffset = 0, length = 0 ): void {

		const b = this.buffer( target ), v = bytesOf( dstBuffer, dstOffset, length );
		if ( ! b || srcByteOffset < 0 || srcByteOffset + v.byteLength > b.size ) throw new RangeError( 'Buffer readback outside the buffer' );
		// Device-only vertex data, stream output and GPU copies read back from
		// the GPU after all queued work, as getBufferSubData requires.
		if ( b.gpu && ( ! b.data || b.gpuNewer ) && ! b.pendingRead ) {

			if ( v.byteLength ) this.check( dxBufferRead( b.id, srcByteOffset, v.byteLength, v ) );
			return;

		}

		const data = b.data;
		if ( ! data ) throw new RangeError( 'Unavailable buffer readback' );
		this.resolveRead( b );
		v.set( data.subarray( srcByteOffset, srcByteOffset + v.byteLength ) );

	}

	getBufferParameter( target: number, pname: number ): number {

		const b = this.buffer( target );
		if ( ! b ) return 0;
		return pname === this.BUFFER_SIZE ? b.size : pname === this.BUFFER_USAGE ? b.usage : 0;

	}

	copyBufferSubData( readTarget: number, writeTarget: number, readOffset: number, writeOffset: number, size: number ): void {

		const src = this.buffer( readTarget ), dst = this.buffer( writeTarget );
		if ( ! src || ! dst ) throw new Error( 'INVALID_OPERATION: copyBufferSubData without bound buffers' );
		if ( readOffset < 0 || writeOffset < 0 || size < 0 || readOffset + size > src.size || writeOffset + size > dst.size ) {

			throw new RangeError( 'INVALID_VALUE: copyBufferSubData range' );

		}

		if ( src === dst && Math.abs( readOffset - writeOffset ) < size ) throw new Error( 'INVALID_VALUE: overlapping copyBufferSubData' );
		if ( ! size ) return;
		this.ensureGpu( src );
		this.ensureGpu( dst );
		if ( dst.pendingRead ) this.resolveRead( dst );
		this.check( dxCopyBuffer( src.id, readOffset, dst.id, writeOffset, size ) );
		// Mirror the copy in the CPU shadow when the source shadow is current.
		const from = src.data, to = dst.data;
		if ( to && from && ! src.gpuNewer && ! src.pendingRead && ! dst.gpuNewer ) {

			to.set( from.subarray( readOffset, readOffset + size ), writeOffset );
			dst.revision ++;

		} else this.gpuWritten( dst );

	}

	// ------------------------------------------------------------ vertex arrays

	createVertexArray(): GlVertexArray {

		return new GlVertexArray();

	}

	deleteVertexArray( vertexArray: GlVertexArray | null ): void {

		if ( ! vertexArray ) return;
		vertexArray.deleted = true;
		if ( this.array === vertexArray ) this.array = this.mainArray;

	}

	isVertexArray( vertexArray: GlVertexArray | null ): boolean {

		return vertexArray !== null && ! vertexArray.deleted;

	}

	bindVertexArray( array: GlVertexArray | null ): void {

		this.array = array ?? this.mainArray;

	}

	enableVertexAttribArray( index: number ): void {

		const a = this.array;
		a.enabled[ index ] = 1;
		a.attrs[ index * 8 ] = a.saved[ index ];

	}

	disableVertexAttribArray( index: number ): void {

		const a = this.array;
		a.enabled[ index ] = 0;
		a.attrs[ index * 8 ] = 0;

	}

	private attribute( i: number, n: number, type: number, normalized: boolean, stride: number, offset: number, integer: number ): void {

		const b = this.buffer( this.ARRAY_BUFFER );
		if ( ! b || ! b.gpu ) throw new Error( 'Missing vertex attribute buffer' );
		const va = this.array, a = va.attrs, k = 8 * i;
		va.saved[ i ] = b.id;
		a[ k ] = va.enabled[ i ] ? b.id : 0;
		a[ k + 1 ] = n;
		a[ k + 2 ] = type;
		a[ k + 3 ] = normalized ? 1 : 0;
		a[ k + 4 ] = stride;
		a[ k + 5 ] = offset;
		a[ k + 7 ] = integer;

	}

	vertexAttribPointer( index: number, size: number, type: number, normalized: boolean, stride: number, offset: number ): void {

		this.attribute( index, size, type, normalized, stride, offset, 0 );

	}

	vertexAttribIPointer( index: number, size: number, type: number, stride: number, offset: number ): void {

		this.attribute( index, size, type, false, stride, offset, 1 );

	}

	vertexAttribDivisor( index: number, divisor: number ): void {

		this.array.attrs[ 8 * index + 6 ] = divisor;

	}

	private constant( i: number, x: number, y: number, z: number, w: number ): void {

		const d = this.defaults, o = 4 * i;
		d[ o ] = x;
		d[ o + 1 ] = y;
		d[ o + 2 ] = z;
		d[ o + 3 ] = w;

	}

	vertexAttrib1f( index: number, x: number ): void {

		this.constant( index, x, 0, 0, 1 );

	}

	vertexAttrib2f( index: number, x: number, y: number ): void {

		this.constant( index, x, y, 0, 1 );

	}

	vertexAttrib3f( index: number, x: number, y: number, z: number ): void {

		this.constant( index, x, y, z, 1 );

	}

	vertexAttrib4f( index: number, x: number, y: number, z: number, w: number ): void {

		this.constant( index, x, y, z, w );

	}

	vertexAttrib1fv( index: number, v: FloatList ): void {

		this.constant( index, v[ 0 ], 0, 0, 1 );

	}

	vertexAttrib2fv( index: number, v: FloatList ): void {

		this.constant( index, v[ 0 ], v[ 1 ], 0, 1 );

	}

	vertexAttrib3fv( index: number, v: FloatList ): void {

		this.constant( index, v[ 0 ], v[ 1 ], v[ 2 ], 1 );

	}

	vertexAttrib4fv( index: number, v: FloatList ): void {

		this.constant( index, v[ 0 ], v[ 1 ], v[ 2 ], v[ 3 ] );

	}

	vertexAttribI4i( index: number, x: number, y: number, z: number, w: number ): void {

		this.constant( index, x, y, z, w );

	}

	vertexAttribI4iv( index: number, v: IntList ): void {

		this.constant( index, v[ 0 ], v[ 1 ], v[ 2 ], v[ 3 ] );

	}

	vertexAttribI4ui( index: number, x: number, y: number, z: number, w: number ): void {

		this.constant( index, x, y, z, w );

	}

	vertexAttribI4uiv( index: number, v: UintList ): void {

		this.constant( index, v[ 0 ], v[ 1 ], v[ 2 ], v[ 3 ] );

	}

	getVertexAttrib( index: number, pname: number ): number {

		const a = this.array.attrs, k = 8 * index;
		switch ( pname ) {

			case this.VERTEX_ATTRIB_ARRAY_ENABLED: return this.array.enabled[ index ];
			case this.VERTEX_ATTRIB_ARRAY_SIZE: return a[ k + 1 ];
			case this.VERTEX_ATTRIB_ARRAY_TYPE: return a[ k + 2 ];
			case this.VERTEX_ATTRIB_ARRAY_NORMALIZED: return a[ k + 3 ];
			case this.VERTEX_ATTRIB_ARRAY_STRIDE: return a[ k + 4 ];
			case this.VERTEX_ATTRIB_ARRAY_DIVISOR: return a[ k + 6 ];
			case this.VERTEX_ATTRIB_ARRAY_INTEGER: return a[ k + 7 ];
			default: return 0;

		}

	}

	getVertexAttribOffset( index: number, _pname: number ): number {

		return this.array.attrs[ 8 * index + 5 ];

	}

	// D3D12 has no triangle fan, line loop or byte-sized index format. A widened
	// topology is cached through unchanged draws of the same range. Transform
	// feedback captures strips as independent triangles in GL's order.
	private topology( mode: number, count: number, first: number, type: number ): void {

		const s = this.s;
		const b = type ? this.array.element : null;
		if ( type && ( ! b || ! b.gpu ) ) throw new Error( 'Missing index buffer' );
		if ( b ) {

			const stride = type === this.UNSIGNED_INT ? 4 : type === this.UNSIGNED_SHORT ? 2 : 1;
			if ( first < 0 || first % stride || first + count * stride > b.size ) throw new RangeError( 'Outside index buffer' );

		}

		const strip = this.listStrips && mode === this.TRIANGLE_STRIP;
		if ( type !== this.UNSIGNED_BYTE && mode !== this.LINE_LOOP && mode !== this.TRIANGLE_FAN && ! strip ) {

			s[ 1 ] = mode;
			s[ 2 ] = count;
			s[ 3 ] = first;
			s[ 4 ] = b ? b.id : 0;
			s[ 5 ] = type;
			return;

		}

		const key = strip ? - mode : mode;
		let record = this.converted.get( key );
		if ( ! record ) {

			record = new Converted( this.nextId() );
			this.converted.set( key, record );

		}

		if ( record.buffer !== b || record.revision !== ( b ? b.revision : - 1 ) || record.first !== first || record.type !== type || record.count !== count ) {

			const data = b ? b.data : null;
			if ( b && ! data ) throw new Error( 'Missing index data' );
			const at = ( i: number ): number => {

				if ( ! data ) return first + i;
				const offset = first + i * ( type === this.UNSIGNED_INT ? 4 : type === this.UNSIGNED_SHORT ? 2 : 1 );
				if ( type === this.UNSIGNED_INT ) return data[ offset ] | ( data[ offset + 1 ] << 8 ) | ( data[ offset + 2 ] << 16 ) | ( data[ offset + 3 ] << 24 );
				if ( type === this.UNSIGNED_SHORT ) return data[ offset ] | ( data[ offset + 1 ] << 8 );
				return data[ offset ];

			};
			const fan = mode === this.TRIANGLE_FAN, loop = mode === this.LINE_LOOP;
			const indices = new Uint32Array( fan || strip ? Math.max( 0, count - 2 ) * 3 : count + ( loop ? 1 : 0 ) );
			if ( strip ) {

				for ( let i = 0, k = 0; i + 2 < count; i ++ ) {

					indices[ k ++ ] = at( i & 1 ? i + 1 : i );
					indices[ k ++ ] = at( i & 1 ? i : i + 1 );
					indices[ k ++ ] = at( i + 2 );

				}

			} else if ( fan ) {

				for ( let i = 2, k = 0; i < count; i ++ ) {

					indices[ k ++ ] = at( 0 );
					indices[ k ++ ] = at( i - 1 );
					indices[ k ++ ] = at( i );

				}

			} else {

				for ( let i = 0; i < count; i ++ ) indices[ i ] = at( i );
				if ( loop ) indices[ count ] = at( 0 );

			}

			if ( indices.length ) this.check( dxBuffer( record.id, indices.byteLength, bytesOf( indices ) ) );
			record.buffer = b;
			record.revision = b ? b.revision : - 1;
			record.first = first;
			record.type = type;
			record.count = count;
			record.output = indices.length;

		}

		s[ 1 ] = mode === this.TRIANGLE_FAN || strip ? this.TRIANGLES : mode === this.LINE_LOOP ? this.LINE_STRIP : mode;
		s[ 2 ] = record.output;
		s[ 3 ] = 0;
		s[ 4 ] = record.id;
		s[ 5 ] = this.UNSIGNED_INT;

	}

	// ------------------------------------------------------------ draws

	private draw( mode: number, count: number, first: number, type: number, instances: number, drawID: number ): void {

		const s = this.s;
		if ( ! count || ! instances || ! s[ 20 ] || ! s[ 21 ] ) return;
		const p = this.prepare();
		s[ 0 ] = p.id;
		this.topology( mode, count, first, type );
		if ( p.firstVertexOffset >= 0 ) p.i[ p.firstVertexOffset / 4 ] = s[ 4 ] ? 0 : s[ 3 ];
		void drawID;
		p.ui[ p.clipOffset / 4 ] = this.clip | ( this.clipMask << 8 );
		s[ 6 ] = instances;
		this.check( dxDraw( s, this.array.attrs, this.defaults, p.bytes, p.byteLength, p.bytes, p.byteLength, this.slots ) );
		const stats = this.drawStatistics;
		stats.submissions ++;
		stats.instances += instances;
		if ( mode === this.TRIANGLES ) stats.triangles += count * instances / 3;
		if ( mode === this.TRIANGLE_STRIP || mode === this.TRIANGLE_FAN ) stats.triangles += Math.max( 0, count - 2 ) * instances;

	}

	drawArrays( mode: number, first: number, count: number ): void {

		this.recordFeedback( mode, count, 1 );
		this.draw( mode, count, first, 0, 1, 0 );

	}

	drawArraysInstanced( mode: number, first: number, count: number, instanceCount: number ): void {

		this.recordFeedback( mode, count, instanceCount );
		this.draw( mode, count, first, 0, instanceCount, 0 );

	}

	drawElements( mode: number, count: number, type: number, offset: number ): void {

		this.indexedFeedback();
		this.draw( mode, count, offset, type, 1, 0 );

	}

	drawElementsInstanced( mode: number, count: number, type: number, offset: number, instanceCount: number ): void {

		this.indexedFeedback();
		this.draw( mode, count, offset, type, instanceCount, 0 );

	}

	drawRangeElements( mode: number, _start: number, _end: number, count: number, type: number, offset: number ): void {

		this.indexedFeedback();
		this.draw( mode, count, offset, type, 1, 0 );

	}

	// Counts and offsets are expressed exactly as in the single draw. A zero-count command still consumes a draw ID.
	multiDraw( mode: number, starts: Int32Array | number[], so: number, counts: Int32Array | number[], co: number, type: number,
		instances: Int32Array | number[] | null, io: number, n: number ): void {

		if ( ! Number.isInteger( n ) || n < 0 ) throw new RangeError( 'Invalid draw count' );
		if ( so < 0 || so + n > starts.length || co < 0 || co + n > counts.length || ( instances && ( io < 0 || io + n > instances.length ) ) ) {

			throw new RangeError( 'Invalid multi-draw range' );

		}

		for ( let i = 0; i < n; i ++ ) this.draw( mode, counts[ co + i ], starts[ so + i ], type, instances ? instances[ io + i ] : 1, i );

	}

	// ------------------------------------------------------------ textures

	createTexture(): GlTexture {

		return new GlTexture( this.nextId() );

	}

	createRenderbuffer(): GlRenderbuffer {

		return new GlRenderbuffer( this.nextId() );

	}

	isTexture( texture: GlTexture | null ): boolean {

		return texture !== null && ! texture.deleted;

	}

	isRenderbuffer( renderbuffer: GlRenderbuffer | null ): boolean {

		return renderbuffer !== null && ! renderbuffer.deleted;

	}

	private removeImage( image: GlImage | null ): void {

		if ( ! image || image.deleted ) return;
		// Lower ids are borrowed engine render targets. Only the renderer
		// destroys their storage, even if raw GL releases its handle first.
		if ( image.id >= GL_ID_BASE ) this.check( dxDeleteTexture( image.id ) );
		image.deleted = true;
		image.allocated = false;
		if ( image === this.renderbuffer ) this.renderbuffer = null;
		for ( const bindings of this.units ) for ( const [ key, value ] of bindings ) if ( value === image ) bindings.set( key, null );

	}

	deleteTexture( texture: GlTexture | null ): void {

		this.removeImage( texture );

	}

	deleteRenderbuffer( renderbuffer: GlRenderbuffer | null ): void {

		this.removeImage( renderbuffer );

	}

	private isFace( t: number ): boolean {

		return t >= this.TEXTURE_CUBE_MAP_POSITIVE_X && t <= this.TEXTURE_CUBE_MAP_NEGATIVE_Z;

	}

	private targetOf( t: number ): number {

		return this.isFace( t ) ? this.TEXTURE_CUBE_MAP : t;

	}

	private binding( target: number ): GlTexture | null {

		return this.units[ this.unit ].get( target ) ?? null;

	}

	private boundImage( t: number ): GlImage {

		const image: GlImage | null = t === this.RENDERBUFFER ? this.renderbuffer : this.binding( this.targetOf( t ) );
		if ( ! image || image.deleted ) throw new Error( 'Missing bound texture or renderbuffer' );
		return image;

	}

	private allocate( t: number, count: number, internal: number, w: number, h: number, d: number, samples: number ): void {

		const image = this.boundImage( t );
		const levels = Math.trunc( count );
		if ( this.targetOf( t ) === this.TEXTURE_CUBE_MAP ) d = 6;
		for ( const n of [ w, h, d, levels, samples ] ) if ( ! Number.isSafeInteger( n ) || n < 1 ) throw new RangeError( 'Invalid texture dimensions' );
		this.check( dxStorage( image.id, this.targetOf( t ), levels, internal, w, h, d, samples ) );
		image.w = w;
		image.h = h;
		image.d = d;
		image.levels = levels;
		image.internal = internal;
		image.allocated = true;

	}

	pixelStorei( pname: number, param: number | boolean ): void {

		if ( pname === this.UNPACK_FLIP_Y_WEBGL ) {

			this.flipY = param === true || param === 1;
			return;

		}

		if ( pname === this.UNPACK_PREMULTIPLY_ALPHA_WEBGL ) {

			this.premultiplyAlpha = param === true || param === 1;
			return;

		}

		const value = typeof param === 'boolean' ? ( param ? 1 : 0 ) : param;
		if ( pname === this.UNPACK_ALIGNMENT || pname === this.PACK_ALIGNMENT ) {

			if ( value !== 1 && value !== 2 && value !== 4 && value !== 8 ) throw new RangeError( 'Invalid pixel alignment' );

		} else if ( ! Number.isInteger( value ) || value < 0 ) throw new RangeError( 'Invalid pixel store setting' );
		this.pixelStore.set( pname, value );

	}

	private store( pname: number ): number {

		return this.pixelStore.get( pname ) ?? 0;

	}

	activeTexture( texture: number ): void {

		const index = texture - this.TEXTURE0;
		if ( index < 0 || index >= this.units.length ) throw new RangeError( 'Invalid texture unit' );
		this.unit = index;

	}

	bindTexture( target: number, texture: GlTexture | null ): void {

		this.units[ this.unit ].set( target, texture );

	}

	getTexParameter( target: number, pname: number ): number {

		const t = this.boundImage( target );
		switch ( pname ) {

			case this.TEXTURE_WRAP_S: return t.wrapS;
			case this.TEXTURE_WRAP_T: return t.wrapT;
			case this.TEXTURE_WRAP_R: return t.wrapR;
			case this.TEXTURE_MIN_FILTER: return t.minFilter;
			case this.TEXTURE_MAG_FILTER: return t.magFilter;
			case this.TEXTURE_BASE_LEVEL: return t.baseLevel;
			case this.TEXTURE_MAX_LEVEL: return t.maxLevel;
			case this.TEXTURE_COMPARE_MODE: return t.compareMode;
			case this.TEXTURE_COMPARE_FUNC: return t.compareFunc;
			case 0x84fe: return t.anisotropy;
			default: return 0;

		}

	}

	private parameter( target: number, pname: number, value: number ): void {

		const t = this.boundImage( target );
		if ( this.getTexParameter( target, pname ) === value && pname !== 0 ) {

			// Unchanged: nothing reaches the DLL (images.mts parameter()).
			if ( pname === this.TEXTURE_WRAP_S || pname === this.TEXTURE_WRAP_T || pname === this.TEXTURE_WRAP_R || pname === this.TEXTURE_MIN_FILTER ||
				pname === this.TEXTURE_MAG_FILTER || pname === this.TEXTURE_BASE_LEVEL || pname === this.TEXTURE_MAX_LEVEL || pname === this.TEXTURE_COMPARE_MODE ||
				pname === this.TEXTURE_COMPARE_FUNC || pname === 0x84fe ) return;

		}

		this.check( dxTexParameter( t.id, pname, value ) );
		switch ( pname ) {

			case this.TEXTURE_WRAP_S: t.wrapS = value; break;
			case this.TEXTURE_WRAP_T: t.wrapT = value; break;
			case this.TEXTURE_WRAP_R: t.wrapR = value; break;
			case this.TEXTURE_MIN_FILTER: t.minFilter = value; break;
			case this.TEXTURE_MAG_FILTER: t.magFilter = value; break;
			case this.TEXTURE_BASE_LEVEL: t.baseLevel = value; break;
			case this.TEXTURE_MAX_LEVEL: t.maxLevel = value; break;
			case this.TEXTURE_COMPARE_MODE: t.compareMode = value; break;
			case this.TEXTURE_COMPARE_FUNC: t.compareFunc = value; break;
			case 0x84fe: t.anisotropy = value; break;

		}

	}

	texParameterf( target: number, pname: number, param: number ): void {

		this.parameter( target, pname, param );

	}

	texParameteri( target: number, pname: number, param: number ): void {

		this.parameter( target, pname, param );

	}

	texStorage2D( target: number, levels: number, internalformat: number, width: number, height: number ): void {

		this.allocate( target, levels, internalformat, width, height, 1, 1 );

	}

	texStorage3D( target: number, levels: number, internalformat: number, width: number, height: number, depth: number ): void {

		this.allocate( target, levels, internalformat, width, height, depth, 1 );

	}

	generateMipmap( target: number ): void {

		this.check( dxGenerateMipmaps( this.boundImage( target ).id ) );

	}

	private define( t: number, level: number, internal: number, w: number, h: number, d: number ): void {

		const image = this.boundImage( t );
		if ( image.allocated && internal === image.internal && w === Math.max( 1, image.w >> level ) && h === Math.max( 1, image.h >> level ) &&
			level < image.levels && ( this.isFace( t ) || d === ( t === this.TEXTURE_3D ? Math.max( 1, image.d >> level ) : image.d ) ) ) return;
		const width = w * 2 ** level, height = h * 2 ** level, depth = t === this.TEXTURE_3D ? d * 2 ** level : d;
		const maxSide = Math.max( width, height, t === this.TEXTURE_3D ? depth : 1 );
		this.allocate( t, Math.floor( Math.log2( maxSide ) ) + 1, internal, width, height, depth, 1 );

	}

	// images.mts unpackImage: validates the byte extents, applies flip and premultiply.
	private unpack( source: Uint8Array, w: number, h: number, d: number, format: number, type: number, rowLength: number, alignment: number ): Uint8Array {

		const size = pixelBytes( format, type ), row = w * size;
		const stride = align( rowLength * size, alignment ), layer = stride * ( this.store( this.UNPACK_IMAGE_HEIGHT ) || h );
		const start = this.store( this.UNPACK_SKIP_IMAGES ) * layer + this.store( this.UNPACK_SKIP_ROWS ) * stride + this.store( this.UNPACK_SKIP_PIXELS ) * size;
		const end = start + ( d - 1 ) * layer + ( h - 1 ) * stride + row;
		if ( w < 1 || h < 1 || d < 1 || row > stride || start < 0 || ! Number.isSafeInteger( end ) || end > source.length ) {

			throw new RangeError( 'Pixel buffer has ' + source.length + ' bytes, need ' + end + ' for ' + w + 'x' + h + 'x' + d );

		}

		const flip = this.flipY, premultiply = this.premultiplyAlpha;
		if ( ! flip && ! premultiply && ( stride === row || h === 1 ) && ( layer === row * h || d === 1 ) ) return source.subarray( start, end );
		const dst = new Uint8Array( row * h * d );
		for ( let z = 0; z < d; z ++ ) for ( let y = 0; y < h; y ++ ) {

			const at = start + layer * z + stride * ( flip ? h - y - 1 : y );
			dst.set( source.subarray( at, at + row ), row * ( h * z + y ) );

		}

		if ( premultiply && format === this.RGBA && type === this.UNSIGNED_BYTE ) {

			for ( let i = 0; i < dst.length; i += 4 ) {

				const alpha = dst[ i + 3 ] / 255;
				for ( let j = i; j < i + 3; j ++ ) dst[ j ] = Math.round( dst[ j ] * alpha );

			}

		}

		return dst;

	}

	private upload( t: number, level: number, x: number, y: number, z: number, w: number, h: number, d: number, format: number, type: number,
		pixels: BinaryView | PixelImage | number | null, offset: number ): void {

		if ( pixels === null || ! w || ! h || ! d ) return;
		let source: Uint8Array;
		let rowLength = this.store( this.UNPACK_ROW_LENGTH ) || w, alignment = this.store( this.UNPACK_ALIGNMENT ) || 4;
		if ( typeof pixels === 'number' ) {

			const buffer = this.buffer( this.PIXEL_UNPACK_BUFFER );
			const data = buffer ? buffer.data : null;
			if ( ! buffer || ! data || ! Number.isSafeInteger( pixels ) || pixels < 0 ) throw new RangeError( 'Missing pixel unpack data' );
			this.resolveRead( buffer );
			source = data.subarray( pixels );

		} else if ( isPixelImage( pixels ) ) {

			if ( format !== this.RGBA || type !== this.UNSIGNED_BYTE ) throw new Error( 'A typed pixel array is required for this texture type' );
			source = bytesOf( pixels.data );
			rowLength = pixels.width;
			alignment = 1;

		} else source = bytesOf( pixels, offset );
		const view = this.unpack( source, w, h, d, format, type, rowLength, alignment );
		this.check( dxPixels( this.boundImage( t ).id, level, x, y, this.isFace( t ) ? t - this.TEXTURE_CUBE_MAP_POSITIVE_X : z, w, h, d, format, type, 1, view ) );

	}

	texImage2D( target: number, level: number, internalformat: number, width: number, height: number, border: number, format: number, type: number, pixels: BinaryView | null ): void;
	texImage2D( target: number, level: number, internalformat: number, format: number, type: number, source: PixelImage ): void;
	texImage2D( target: number, level: number, internalformat: number, width: number, height: number, border: number, format: number, type: number, pboOffset: number ): void;
	texImage2D( target: number, level: number, internalformat: number, width: number, height: number, border: number, format: number, type: number, source: PixelImage ): void;
	texImage2D( target: number, level: number, internalformat: number, width: number, height: number, border: number, format: number, type: number, srcData: BinaryView, srcOffset: number ): void;
	texImage2D( target: number, level: number, internal: number, a: number, b: number, c: number | PixelImage, format = 0, type = 0,
		pixels: BinaryView | PixelImage | number | null = null, offset = 0 ): void {

		if ( typeof c !== 'number' ) {

			this.define( target, level, internal, c.width, c.height, 1 );
			this.upload( target, level, 0, 0, 0, c.width, c.height, 1, a, b, c, 0 );
			return;

		}

		this.define( target, level, internal, a, b, 1 );
		this.upload( target, level, 0, 0, 0, a, b, 1, format, type, pixels, offset );

	}

	texSubImage2D( target: number, level: number, xoffset: number, yoffset: number, width: number, height: number, format: number, type: number, pixels: BinaryView | null ): void;
	texSubImage2D( target: number, level: number, xoffset: number, yoffset: number, format: number, type: number, source: PixelImage ): void;
	texSubImage2D( target: number, level: number, xoffset: number, yoffset: number, width: number, height: number, format: number, type: number, pboOffset: number ): void;
	texSubImage2D( target: number, level: number, xoffset: number, yoffset: number, width: number, height: number, format: number, type: number, source: PixelImage ): void;
	texSubImage2D( target: number, level: number, xoffset: number, yoffset: number, width: number, height: number, format: number, type: number, srcData: BinaryView, srcOffset: number ): void;
	texSubImage2D( target: number, level: number, x: number, y: number, a: number, b: number, c: number | PixelImage, type = 0,
		pixels: BinaryView | PixelImage | number | null = null, offset = 0 ): void {

		if ( typeof c !== 'number' ) {

			this.upload( target, level, x, y, 0, c.width, c.height, 1, a, b, c, 0 );
			return;

		}

		this.upload( target, level, x, y, 0, a, b, 1, c, type, pixels, offset );

	}

	texImage3D( target: number, level: number, internalformat: number, width: number, height: number, depth: number, border: number, format: number, type: number, pboOffset: number ): void;
	texImage3D( target: number, level: number, internalformat: number, width: number, height: number, depth: number, border: number, format: number, type: number, source: PixelImage ): void;
	texImage3D( target: number, level: number, internalformat: number, width: number, height: number, depth: number, border: number, format: number, type: number, srcData: BinaryView | null ): void;
	texImage3D( target: number, level: number, internalformat: number, width: number, height: number, depth: number, border: number, format: number, type: number, srcData: BinaryView, srcOffset: number ): void;
	texImage3D( target: number, level: number, internal: number, w: number, h: number, d: number, _border: number, format: number, type: number,
		pixels: BinaryView | PixelImage | number | null, offset = 0 ): void {

		this.define( target, level, internal, w, h, d );
		this.upload( target, level, 0, 0, 0, w, h, d, format, type, pixels, offset );

	}

	texSubImage3D( target: number, level: number, xoffset: number, yoffset: number, zoffset: number, width: number, height: number, depth: number, format: number, type: number, pboOffset: number ): void;
	texSubImage3D( target: number, level: number, xoffset: number, yoffset: number, zoffset: number, width: number, height: number, depth: number, format: number, type: number, source: PixelImage ): void;
	texSubImage3D( target: number, level: number, xoffset: number, yoffset: number, zoffset: number, width: number, height: number, depth: number, format: number, type: number, srcData: BinaryView | null, srcOffset?: number ): void;
	texSubImage3D( target: number, level: number, x: number, y: number, z: number, w: number, h: number, d: number, format: number, type: number,
		pixels: BinaryView | PixelImage | number | null, offset = 0 ): void {

		this.upload( target, level, x, y, z, w, h, d, format, type, pixels, offset );

	}

	private compressed( t: number, level: number, x: number, y: number, z: number, w: number, h: number, d: number, format: number,
		src: BinaryView | number, offset: number, length: number ): void {

		const image = this.boundImage( t );
		if ( image.internal !== format ) throw new Error( 'Compressed pixel format differs from storage' );
		let view: Uint8Array;
		if ( typeof src === 'number' ) {

			// The buffer overload passes imageSize followed by a byte offset.
			const buffer = this.buffer( this.PIXEL_UNPACK_BUFFER );
			const data = buffer ? buffer.data : null;
			if ( ! buffer || ! data || ! Number.isSafeInteger( src ) || src <= 0 ) throw new RangeError( 'Missing compressed pixel data' );
			this.resolveRead( buffer );
			view = data.subarray( offset, offset + src );

		} else view = bytesOf( src, offset, length );
		this.check( dxCompressed( image.id, level, x, y, this.isFace( t ) ? t - this.TEXTURE_CUBE_MAP_POSITIVE_X : z, w, h, d, view.length, view ) );

	}

	compressedTexImage2D( target: number, level: number, internalformat: number, width: number, height: number, border: number, imageSize: number, offset: number ): void;
	compressedTexImage2D( target: number, level: number, internalformat: number, width: number, height: number, border: number, srcData: BinaryView, srcOffset?: number, srcLengthOverride?: number ): void;
	compressedTexImage2D( target: number, level: number, format: number, w: number, h: number, _border: number, src: BinaryView | number, offset = 0, length = 0 ): void {

		this.define( target, level, format, w, h, 1 );
		this.compressed( target, level, 0, 0, 0, w, h, 1, format, src, offset, length );

	}

	compressedTexSubImage2D( target: number, level: number, xoffset: number, yoffset: number, width: number, height: number, format: number, imageSize: number, offset: number ): void;
	compressedTexSubImage2D( target: number, level: number, xoffset: number, yoffset: number, width: number, height: number, format: number, srcData: BinaryView, srcOffset?: number, srcLengthOverride?: number ): void;
	compressedTexSubImage2D( target: number, level: number, x: number, y: number, w: number, h: number, format: number, src: BinaryView | number, offset = 0, length = 0 ): void {

		this.compressed( target, level, x, y, 0, w, h, 1, format, src, offset, length );

	}

	compressedTexImage3D( target: number, level: number, internalformat: number, width: number, height: number, depth: number, border: number, imageSize: number, offset: number ): void;
	compressedTexImage3D( target: number, level: number, internalformat: number, width: number, height: number, depth: number, border: number, srcData: BinaryView, srcOffset?: number, srcLengthOverride?: number ): void;
	compressedTexImage3D( target: number, level: number, format: number, w: number, h: number, d: number, _border: number, src: BinaryView | number, offset = 0, length = 0 ): void {

		this.define( target, level, format, w, h, d );
		this.compressed( target, level, 0, 0, 0, w, h, d, format, src, offset, length );

	}

	compressedTexSubImage3D( target: number, level: number, xoffset: number, yoffset: number, zoffset: number, width: number, height: number, depth: number, format: number, imageSize: number, offset: number ): void;
	compressedTexSubImage3D( target: number, level: number, xoffset: number, yoffset: number, zoffset: number, width: number, height: number, depth: number, format: number, srcData: BinaryView, srcOffset?: number, srcLengthOverride?: number ): void;
	compressedTexSubImage3D( target: number, level: number, x: number, y: number, z: number, w: number, h: number, d: number, format: number, src: BinaryView | number, offset = 0, length = 0 ): void {

		this.compressed( target, level, x, y, z, w, h, d, format, src, offset, length );

	}

	copyTexImage2D( target: number, level: number, internalformat: number, x: number, y: number, width: number, height: number, _border: number ): void {

		this.define( target, level, internalformat, width, height, 1 );
		this.copyTexSubImage2D( target, level, 0, 0, x, y, width, height );

	}

	copyTexSubImage2D( target: number, level: number, xoffset: number, yoffset: number, x: number, y: number, width: number, height: number ): void {

		this.check( dxCopyTexture( this.boundImage( target ).id, level, xoffset, yoffset, this.isFace( target ) ? target - this.TEXTURE_CUBE_MAP_POSITIVE_X : 0, x, y, width, height ) );

	}

	copyTexSubImage3D( target: number, level: number, xoffset: number, yoffset: number, zoffset: number, x: number, y: number, width: number, height: number ): void {

		this.check( dxCopyTexture( this.boundImage( target ).id, level, xoffset, yoffset, zoffset, x, y, width, height ) );

	}

	// Sampler objects: accepted, and the texture's own parameters sample.
	createSampler(): GlSampler {

		return new GlSampler();

	}

	deleteSampler( sampler: GlSampler | null ): void {

		if ( sampler ) sampler.deleted = true;

	}

	isSampler( sampler: GlSampler | null ): boolean {

		return sampler !== null && ! sampler.deleted;

	}

	bindSampler( _unit: number, _sampler: GlSampler | null ): void {}

	samplerParameterf( sampler: GlSampler, pname: number, param: number ): void {

		sampler.parameters.set( pname, param );

	}

	samplerParameteri( sampler: GlSampler, pname: number, param: number ): void {

		sampler.parameters.set( pname, param );

	}

	getSamplerParameter( sampler: GlSampler, pname: number ): number {

		return sampler.parameters.get( pname ) ?? 0;

	}

	// ------------------------------------------------------------ framebuffers

	bindRenderbuffer( _target: number, renderbuffer: GlRenderbuffer | null ): void {

		this.renderbuffer = renderbuffer;

	}

	renderbufferStorage( target: number, internalformat: number, width: number, height: number ): void {

		this.allocate( target, 1, internalformat, width, height, 1, 1 );

	}

	renderbufferStorageMultisample( target: number, samples: number, internalformat: number, width: number, height: number ): void {

		this.allocate( target, 1, internalformat, width, height, 1, Math.max( 1, samples ) );

	}

	getRenderbufferParameter( _target: number, pname: number ): number {

		const r = this.renderbuffer;
		if ( ! r ) return 0;
		return pname === this.RENDERBUFFER_WIDTH ? r.w : pname === this.RENDERBUFFER_HEIGHT ? r.h : pname === this.RENDERBUFFER_INTERNAL_FORMAT ? r.internal : 0;

	}

	createFramebuffer(): GlFramebuffer {

		return new GlFramebuffer( this.nextId() );

	}

	isFramebuffer( framebuffer: GlFramebuffer | null ): boolean {

		return framebuffer !== null && ! framebuffer.deleted;

	}

	private bindFramebufferTo( target: number, fb: GlFramebuffer | null ): void {

		if ( target !== this.READ_FRAMEBUFFER ) this.drawFramebuffer = fb;
		if ( target !== this.DRAW_FRAMEBUFFER ) this.readFramebuffer = fb;
		this.check( dxBindFramebuffer( target, fb ? fb.id : 0 ) );

	}

	bindFramebuffer( target: number, framebuffer: GlFramebuffer | null | undefined ): void {

		this.bindFramebufferTo( target, framebuffer ?? null );

	}

	deleteFramebuffer( framebuffer: GlFramebuffer | null ): void {

		if ( ! framebuffer || framebuffer.deleted ) return;
		if ( this.readFramebuffer === framebuffer ) this.bindFramebufferTo( this.READ_FRAMEBUFFER, null );
		if ( this.drawFramebuffer === framebuffer ) this.bindFramebufferTo( this.DRAW_FRAMEBUFFER, null );
		this.check( dxDeleteFramebuffer( framebuffer.id ) );
		framebuffer.deleted = true;

	}

	checkFramebufferStatus( target: number ): number {

		return dxCheckFramebuffer( target );

	}

	framebufferRenderbuffer( target: number, attachment: number, _renderbuffertarget: number, renderbuffer: GlRenderbuffer | null ): void {

		this.check( dxAttach( target, attachment, renderbuffer ? renderbuffer.id : 0, 0, 0 ) );

	}

	framebufferTexture2D( target: number, attachment: number, textarget: number, texture: GlTexture | null, level: number ): void {

		this.check( dxAttach( target, attachment, texture ? texture.id : 0, level, this.isFace( textarget ) ? textarget - this.TEXTURE_CUBE_MAP_POSITIVE_X : 0 ) );

	}

	framebufferTextureLayer( target: number, attachment: number, texture: GlTexture | null, level: number, layer: number ): void {

		this.check( dxAttach( target, attachment, texture ? texture.id : 0, level, layer ) );

	}

	getFramebufferAttachmentParameter( _target: number, _attachment: number, _pname: number ): number {

		return 0;

	}

	drawBuffers( buffers: number[] ): void {

		this.check( dxDrawBuffers( buffers.length, Uint32Array.from( buffers ) ) );

	}

	readBuffer( src: number ): void {

		this.check( dxReadBuffer( src ) );

	}

	// Invalidation permits discarding; keeping the contents is legal.
	invalidateFramebuffer( _target: number, _attachments: number[] ): void {}

	invalidateSubFramebuffer( _target: number, _attachments: number[], _x: number, _y: number, _width: number, _height: number ): void {}

	readPixels( x: number, y: number, width: number, height: number, format: number, type: number, dstData: BinaryView | null ): void;
	readPixels( x: number, y: number, width: number, height: number, format: number, type: number, offset: number ): void;
	readPixels( x: number, y: number, width: number, height: number, format: number, type: number, dstData: BinaryView, dstOffset: number ): void;
	readPixels( x: number, y: number, width: number, height: number, format: number, type: number, dst: BinaryView | number | null, offset = 0 ): void {

		const w = Math.trunc( width ), h = Math.trunc( height );
		if ( ! w || ! h ) return;
		const size = pixelBytes( format, type ), row = w * size;
		const stride = align( ( this.store( this.PACK_ROW_LENGTH ) || w ) * size, this.store( this.PACK_ALIGNMENT ) || 4 );
		const start = this.store( this.PACK_SKIP_ROWS ) * stride + this.store( this.PACK_SKIP_PIXELS ) * size;
		const end = start + ( h - 1 ) * stride + row;
		if ( w < 0 || h < 0 || row > stride || ! Number.isSafeInteger( end ) ) throw new RangeError( 'Invalid pixel readback extent' );
		if ( typeof dst === 'number' ) {

			const b = this.buffer( this.PIXEL_PACK_BUFFER );
			const data = b ? b.data : null;
			if ( ! b || ! data || ! Number.isSafeInteger( dst ) || dst < 0 || dst + end > data.byteLength ) throw new RangeError( 'Insufficient pixel pack buffer storage' );
			this.check( dxQueueRead( b.id, x, y, w, h, format, type, stride, dst + start ) );
			b.pendingRead = true;
			return;

		}

		if ( ! dst ) throw new TypeError( 'readPixels needs a destination' );
		const view = bytesOf( dst, offset );
		if ( view.length < end ) throw new RangeError( 'Insufficient pixel readback storage' );
		const data = row === stride ? view.subarray( start, end ) : new Uint8Array( row * h );
		this.check( dxReadPixels( x, y, w, h, format, type, 1, data ) );
		if ( row !== stride ) for ( let i = 0; i < h; i ++ ) view.set( data.subarray( i * row, i * row + row ), start + i * stride );

	}

	// ------------------------------------------------------------ shaders and programs

	createShader( type: number ): GlShader | null {

		return new GlShader( type );

	}

	shaderSource( shader: GlShader, source: string ): void {

		shader.source = source;
		shader.compiled = false;
		shader.translated = '';

	}

	getShaderSource( shader: GlShader ): string | null {

		return shader.source;

	}

	// Stage compilation waits for the link, which has both sources and the
	// attribute bindings: diagnostics go to the program and to both shaders.
	compileShader( shader: GlShader ): void {

		shader.compiled = shader.source.trim().length > 0;
		shader.log = shader.compiled ? '' : 'Missing shader source';

	}

	deleteShader( shader: GlShader | null ): void {

		if ( shader ) shader.deleted = true;

	}

	isShader( shader: GlShader | null ): boolean {

		return shader !== null && ! shader.deleted;

	}

	getShaderParameter( shader: GlShader, pname: 0x8B80 | 0x8B81 ): boolean;
	getShaderParameter( shader: GlShader, pname: number ): number;
	getShaderParameter( shader: GlShader, pname: number ): number | boolean {

		return pname === this.SHADER_TYPE ? shader.type : pname === this.DELETE_STATUS ? shader.deleted : shader.compiled;

	}

	getShaderInfoLog( shader: GlShader ): string | null {

		return shader.log;

	}

	createProgram(): GlProgram {

		return new GlProgram( this.nextId() );

	}

	isProgram( program: GlProgram | null ): boolean {

		return program !== null && ! program.deleted;

	}

	attachShader( program: GlProgram, shader: GlShader ): void {

		if ( program.stages.indexOf( shader ) < 0 ) program.stages.push( shader );

	}

	detachShader( program: GlProgram, shader: GlShader ): void {

		const at = program.stages.indexOf( shader );
		if ( at >= 0 ) program.stages.splice( at, 1 );

	}

	getAttachedShaders( program: GlProgram ): GlShader[] | null {

		return program.stages.slice();

	}

	bindAttribLocation( program: GlProgram, index: number, name: string ): void {

		program.bindings.set( name, index );

	}

	transformFeedbackVaryings( program: GlProgram, varyings: string[], bufferMode: number ): void {

		if ( bufferMode !== this.INTERLEAVED_ATTRIBS && bufferMode !== this.SEPARATE_ATTRIBS ) throw new Error( 'Invalid transform feedback buffer mode' );
		program.feedbackVaryings = varyings.slice();
		program.feedbackMode = bufferMode;

	}

	getTransformFeedbackVarying( program: GlProgram, index: number ): GlActiveInfo | null {

		return program.feedback[ index ] ?? null;

	}

	private stage( program: GlProgram, type: number ): GlShader | null {

		for ( const s of program.stages ) if ( s.type === type ) return s;
		return null;

	}

	// Every program was translated while the application was built
	// (gl-sources.ts, gl-programs.mts): the engine links it from that pack, and
	// one that is not there, or does not link, is a defect of the build or the
	// engine, not a program that may fail. Nothing translates here.
	linkProgram( program: GlProgram ): void {

		const p = program;
		const vertex = this.stage( p, this.VERTEX_SHADER ), fragment = this.stage( p, this.FRAGMENT_SHADER );
		p.linked = false;
		p.log = '';
		if ( ! vertex || ! vertex.compiled || ! fragment || ! fragment.compiled ) throw new Error( 'D3D12 WebGL: linkProgram without a compiled vertex and fragment shader' );
		// gl-sources.ts writes the bindings as these sorted lines.
		const bound: string[] = [];
		for ( const [ name, location ] of p.bindings ) bound.push( name + ' ' + location );
		bound.sort();
		let bindings = '';
		for ( const line of bound ) bindings += line + '\n';
		const varyings = p.feedbackVaryings.join( '\n' );
		const separate = p.feedbackVaryings.length > 0 && p.feedbackMode === this.SEPARATE_ATTRIBS ? 1 : 0;
		if ( ! geaThreeGlLink( p.id, vertex.source, fragment.source, bindings, varyings, separate ) ) throw new Error( 'D3D12 WebGL: ' + geaThreeGlLog() );
		this.reflect( p );
		p.linked = true;
		// WEBGL_debug_shaders: the HLSL the build translated the program to.
		const header = '// Direct3D 12 HLSL\n', gs = geaThreeGlSource( p.id, 2 );
		vertex.translated = header + geaThreeGlSource( p.id, 0 ) + ( gs ? '\n// Point expansion geometry stage\n' + gs : '' );
		fragment.translated = header + geaThreeGlSource( p.id, 1 );

	}

	private reflect( p: GlProgram ): void {

		const id = p.id;
		p.resize( Math.max( 16, geaThreeGlInfo( id, 0 ) ) );
		p.clipOffset = geaThreeGlInfo( id, 1 );
		p.firstVertexOffset = geaThreeGlInfo( id, 2 );
		p.uniforms = [];
		p.samplers = [];
		p.attributes = [];
		p.locations.clear();
		const uniforms = geaThreeGlInfo( id, 3 );
		for ( let k = 0; k < uniforms; k ++ ) {

			const type = geaThreeGlUniform( id, k, 1 );
			const info = new GlActiveInfo( geaThreeGlUniformName( id, k ), geaThreeGlUniform( id, k, 2 ), type );
			const u = new GlUniform( info, geaThreeGlUniform( id, k, 0 ), geaThreeGlUniform( id, k, 3 ), geaThreeGlUniform( id, k, 4 ),
				geaThreeGlUniform( id, k, 5 ), geaThreeGlUniform( id, k, 6 ), this.samplerTargets.get( type ) ?? 0 );
			p.uniforms.push( u );
			if ( u.target ) p.samplers.push( u );
			const array = info.name.endsWith( '[0]' );
			const name = array ? info.name.slice( 0, - 3 ) : info.name;
			const stride = u.stride / 4;
			for ( let i = 0; i < info.size; i ++ ) {

				const location = new GlLocation( p, u, i, u.offset / 4 + i * stride, stride );
				if ( i === 0 ) p.locations.set( name, location );
				if ( array || info.size > 1 ) p.locations.set( name + '[' + i + ']', location );

			}

		}

		const attributes = geaThreeGlInfo( id, 4 );
		for ( let k = 0; k < attributes; k ++ ) {

			p.attributes.push( new GlAttribute( new GlActiveInfo( geaThreeGlAttributeName( id, k ), geaThreeGlAttribute( id, k, 2 ), geaThreeGlAttribute( id, k, 1 ) ),
				geaThreeGlAttribute( id, k, 0 ) ) );

		}

		p.feedback = [];
		p.strides = [];
		const varyings = geaThreeGlInfo( id, 5 ), buffers = geaThreeGlInfo( id, 6 );
		for ( let k = 0; k < varyings; k ++ ) p.feedback.push( new GlActiveInfo( geaThreeGlVaryingName( id, k ), geaThreeGlVarying( id, k, 0 ), geaThreeGlVarying( id, k, 1 ) ) );
		for ( let k = 0; k < buffers; k ++ ) p.strides.push( geaThreeGlVarying( id, k, 2 ) );

	}

	validateProgram( _program: GlProgram ): void {}

	getProgramInfoLog( program: GlProgram ): string | null {

		return program.log;

	}

	getProgramParameter( program: GlProgram, pname: 0x8B80 | 0x8B82 | 0x8B83 ): boolean;
	getProgramParameter( program: GlProgram, pname: number ): number;
	getProgramParameter( program: GlProgram, pname: number ): number | boolean {

		switch ( pname ) {

			case this.LINK_STATUS: case this.VALIDATE_STATUS: return program.linked;
			case this.DELETE_STATUS: return program.deleted;
			case this.ATTACHED_SHADERS: return program.stages.length;
			case this.ACTIVE_ATTRIBUTES: return program.attributes.length;
			case this.ACTIVE_UNIFORMS: return program.uniforms.length;
			case this.ACTIVE_UNIFORM_BLOCKS: return 0;
			case this.TRANSFORM_FEEDBACK_VARYINGS: return program.feedback.length;
			case this.TRANSFORM_FEEDBACK_BUFFER_MODE: return program.feedbackMode || this.INTERLEAVED_ATTRIBS;
			default: throw new Error( 'Unsupported program query ' + pname );

		}

	}

	getActiveUniform( program: GlProgram, index: number ): GlActiveInfo | null {

		const u = program.uniforms[ index ];
		return u ? u.info : null;

	}

	getActiveAttrib( program: GlProgram, index: number ): GlActiveInfo | null {

		const a = program.attributes[ index ];
		return a ? a.info : null;

	}

	getAttribLocation( program: GlProgram, name: string ): number {

		for ( const a of program.attributes ) if ( a.info.name === name ) return a.location;
		return - 1;

	}

	getFragDataLocation( _program: GlProgram, _name: string ): number {

		return - 1;

	}

	getUniformLocation( program: GlProgram, name: string ): GlLocation | null {

		return program.locations.get( name ) ?? null;

	}

	getUniform( program: GlProgram, location: GlLocation ): number {

		return location.uniform.target ? location.uniform.units[ location.index ] : program.f[ location.offset ];

	}

	getUniformIndices( program: GlProgram, uniformNames: string[] ): number[] | null {

		return uniformNames.map( name => {

			for ( let i = 0; i < program.uniforms.length; i ++ ) if ( program.uniforms[ i ].info.name === name ) return i;
			return 0xffffffff;

		} );

	}

	getActiveUniforms( program: GlProgram, uniformIndices: number[], pname: number ): number[] {

		return uniformIndices.map( i => {

			const u = program.uniforms[ i ];
			if ( ! u ) return 0;
			switch ( pname ) {

				case this.UNIFORM_TYPE: return u.info.type;
				case this.UNIFORM_SIZE: return u.info.size;
				case this.UNIFORM_BLOCK_INDEX: return - 1;
				case this.UNIFORM_OFFSET: return u.offset;
				case this.UNIFORM_ARRAY_STRIDE: return u.stride;
				case this.UNIFORM_MATRIX_STRIDE: return u.matrixStride;
				default: return 0;

			}

		} );

	}

	// The run-time translation refuses uniform blocks: a linked program has none.
	getUniformBlockIndex( _program: GlProgram, _uniformBlockName: string ): number {

		return this.INVALID_INDEX;

	}

	getActiveUniformBlockName( _program: GlProgram, _uniformBlockIndex: number ): string | null {

		return null;

	}

	getActiveUniformBlockParameter( _program: GlProgram, _uniformBlockIndex: number, _pname: number ): number {

		return 0;

	}

	uniformBlockBinding( _program: GlProgram, _uniformBlockIndex: number, _uniformBlockBinding: number ): void {}

	useProgram( program: GlProgram | null ): void {

		if ( this.streaming() && program !== this.feedback.program ) throw new Error( 'INVALID_OPERATION: useProgram during transform feedback' );
		if ( program && ! program.linked ) throw new Error( program.log || 'Unlinked program' );
		this.current = program;

	}

	deleteProgram( program: GlProgram | null ): void {

		if ( ! program || program.deleted ) return;
		if ( program.linked ) geaThreeGlDelete( program.id );
		program.deleted = true;
		if ( program === this.current ) this.current = null;

	}

	private location( location: GlLocation | null ): GlLocation | null {

		if ( ! location ) return null;
		if ( location.program !== this.current ) throw new Error( 'Uniform location does not belong to active program' );
		return location;

	}

	private scalar( location: GlLocation | null, kind: number, n: number, a: number, b: number, c: number, d: number ): void {

		const loc = this.location( location );
		if ( ! loc ) return;
		if ( loc.uniform.target ) {

			loc.uniform.units[ loc.index ] = a;
			return;

		}

		const p = loc.program, o = loc.offset;
		if ( kind === 0 ) {

			const f = p.f;
			f[ o ] = a;
			if ( n > 1 ) f[ o + 1 ] = b;
			if ( n > 2 ) f[ o + 2 ] = c;
			if ( n > 3 ) f[ o + 3 ] = d;

		} else if ( kind === 1 ) {

			const i = p.i;
			i[ o ] = a;
			if ( n > 1 ) i[ o + 1 ] = b;
			if ( n > 2 ) i[ o + 2 ] = c;
			if ( n > 3 ) i[ o + 3 ] = d;

		} else {

			const u = p.ui;
			u[ o ] = a;
			if ( n > 1 ) u[ o + 1 ] = b;
			if ( n > 2 ) u[ o + 2 ] = c;
			if ( n > 3 ) u[ o + 3 ] = d;

		}

	}

	// programs.mts upload(): reflection omits inactive array tails, so at most the active elements land.
	private vector( location: GlLocation | null, kind: number, width: number, src: FloatList | IntList | UintList, start: number, len: number, columns: number ): void {

		const loc = this.location( location );
		if ( ! loc ) return;
		const u = loc.uniform;
		const length = len || src.length - start;
		if ( start < 0 || length < 0 || start + length > src.length || length % width !== 0 ) throw new RangeError( 'Uniform length for ' + u.info.name );
		const n = Math.min( length / width, u.info.size - loc.index );
		if ( u.target ) {

			for ( let j = 0; j < n; j ++ ) u.units[ loc.index + j ] = src[ start + j ];
			return;

		}

		const p = loc.program, rows = width / columns, step = ( u.matrixStride || 16 ) / 4;
		let at = start;
		for ( let j = 0; j < n; j ++ ) for ( let col = 0; col < columns; col ++ ) {

			const o = loc.offset + loc.stride * j + ( columns > 1 ? step * col : 0 );
			for ( let k = 0; k < rows; k ++ ) {

				const value = src[ at ++ ];
				if ( kind === 0 ) p.f[ o + k ] = value;
				else if ( kind === 1 ) p.i[ o + k ] = value;
				else p.ui[ o + k ] = value;

			}

		}

	}

	uniform1f( location: GlLocation | null, x: number ): void {

		this.scalar( location, 0, 1, x, 0, 0, 0 );

	}

	uniform2f( location: GlLocation | null, x: number, y: number ): void {

		this.scalar( location, 0, 2, x, y, 0, 0 );

	}

	uniform3f( location: GlLocation | null, x: number, y: number, z: number ): void {

		this.scalar( location, 0, 3, x, y, z, 0 );

	}

	uniform4f( location: GlLocation | null, x: number, y: number, z: number, w: number ): void {

		this.scalar( location, 0, 4, x, y, z, w );

	}

	uniform1i( location: GlLocation | null, x: number ): void {

		this.scalar( location, 1, 1, x, 0, 0, 0 );

	}

	uniform2i( location: GlLocation | null, x: number, y: number ): void {

		this.scalar( location, 1, 2, x, y, 0, 0 );

	}

	uniform3i( location: GlLocation | null, x: number, y: number, z: number ): void {

		this.scalar( location, 1, 3, x, y, z, 0 );

	}

	uniform4i( location: GlLocation | null, x: number, y: number, z: number, w: number ): void {

		this.scalar( location, 1, 4, x, y, z, w );

	}

	uniform1ui( location: GlLocation | null, v0: number ): void {

		this.scalar( location, 2, 1, v0, 0, 0, 0 );

	}

	uniform2ui( location: GlLocation | null, v0: number, v1: number ): void {

		this.scalar( location, 2, 2, v0, v1, 0, 0 );

	}

	uniform3ui( location: GlLocation | null, v0: number, v1: number, v2: number ): void {

		this.scalar( location, 2, 3, v0, v1, v2, 0 );

	}

	uniform4ui( location: GlLocation | null, v0: number, v1: number, v2: number, v3: number ): void {

		this.scalar( location, 2, 4, v0, v1, v2, v3 );

	}

	uniform1fv( location: GlLocation | null, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 0, 1, data, srcOffset, srcLength, 1 );

	}

	uniform2fv( location: GlLocation | null, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 0, 2, data, srcOffset, srcLength, 1 );

	}

	uniform3fv( location: GlLocation | null, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 0, 3, data, srcOffset, srcLength, 1 );

	}

	uniform4fv( location: GlLocation | null, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 0, 4, data, srcOffset, srcLength, 1 );

	}

	uniform1iv( location: GlLocation | null, data: IntList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 1, 1, data, srcOffset, srcLength, 1 );

	}

	uniform2iv( location: GlLocation | null, data: IntList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 1, 2, data, srcOffset, srcLength, 1 );

	}

	uniform3iv( location: GlLocation | null, data: IntList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 1, 3, data, srcOffset, srcLength, 1 );

	}

	uniform4iv( location: GlLocation | null, data: IntList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 1, 4, data, srcOffset, srcLength, 1 );

	}

	uniform1uiv( location: GlLocation | null, data: UintList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 2, 1, data, srcOffset, srcLength, 1 );

	}

	uniform2uiv( location: GlLocation | null, data: UintList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 2, 2, data, srcOffset, srcLength, 1 );

	}

	uniform3uiv( location: GlLocation | null, data: UintList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 2, 3, data, srcOffset, srcLength, 1 );

	}

	uniform4uiv( location: GlLocation | null, data: UintList, srcOffset = 0, srcLength = 0 ): void {

		this.vector( location, 2, 4, data, srcOffset, srcLength, 1 );

	}

	private matrix( location: GlLocation | null, transpose: boolean, columns: number, rows: number, data: FloatList, srcOffset: number, srcLength: number ): void {

		if ( transpose ) throw new Error( 'WebGL matrices require transpose=false' );
		this.vector( location, 0, columns * rows, data, srcOffset, srcLength, columns );

	}

	uniformMatrix2fv( location: GlLocation | null, transpose: boolean, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.matrix( location, transpose, 2, 2, data, srcOffset, srcLength );

	}

	uniformMatrix3fv( location: GlLocation | null, transpose: boolean, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.matrix( location, transpose, 3, 3, data, srcOffset, srcLength );

	}

	uniformMatrix4fv( location: GlLocation | null, transpose: boolean, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.matrix( location, transpose, 4, 4, data, srcOffset, srcLength );

	}

	uniformMatrix2x3fv( location: GlLocation | null, transpose: boolean, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.matrix( location, transpose, 2, 3, data, srcOffset, srcLength );

	}

	uniformMatrix2x4fv( location: GlLocation | null, transpose: boolean, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.matrix( location, transpose, 2, 4, data, srcOffset, srcLength );

	}

	uniformMatrix3x2fv( location: GlLocation | null, transpose: boolean, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.matrix( location, transpose, 3, 2, data, srcOffset, srcLength );

	}

	uniformMatrix3x4fv( location: GlLocation | null, transpose: boolean, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.matrix( location, transpose, 3, 4, data, srcOffset, srcLength );

	}

	uniformMatrix4x2fv( location: GlLocation | null, transpose: boolean, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.matrix( location, transpose, 4, 2, data, srcOffset, srcLength );

	}

	uniformMatrix4x3fv( location: GlLocation | null, transpose: boolean, data: FloatList, srcOffset = 0, srcLength = 0 ): void {

		this.matrix( location, transpose, 4, 3, data, srcOffset, srcLength );

	}

	// Resolves the samplers for a draw (32 textures a stage, gea-d3d12 kStageTextures, the vertex stage's first).
	private prepare(): GlProgram {

		const p = this.current;
		if ( ! p ) throw new Error( 'Draw without a program' );
		const slots = this.slots;
		slots.fill( 0 );
		for ( const sampler of p.samplers ) {

			for ( let j = 0; j < sampler.info.size; j ++ ) {

				const unit = this.units[ sampler.units[ j ] ];
				const texture = unit ? unit.get( sampler.target ) ?? null : null;
				const id = texture && texture.allocated ? texture.id : 0;
				if ( sampler.vsSlot >= 0 ) slots[ sampler.vsSlot + j ] = id;
				if ( sampler.psSlot >= 0 ) slots[ 32 + sampler.psSlot + j ] = id;

			}

		}

		return p;

	}

	// ------------------------------------------------------------ transform feedback

	private streaming(): boolean {

		return this.feedback.active && ! this.feedback.paused;

	}

	createTransformFeedback(): GlTransformFeedback {

		return new GlTransformFeedback();

	}

	isTransformFeedback( tf: GlTransformFeedback | null ): boolean {

		return tf !== null && tf !== this.fallbackFeedback && ! tf.deleted;

	}

	deleteTransformFeedback( tf: GlTransformFeedback | null ): void {

		if ( ! tf || tf.deleted ) return;
		if ( tf.active ) throw new Error( 'INVALID_OPERATION: deleting an active transform feedback' );
		tf.deleted = true;
		if ( this.feedback === tf ) this.feedback = this.fallbackFeedback;

	}

	bindTransformFeedback( target: number, tf: GlTransformFeedback | null ): void {

		if ( target !== this.TRANSFORM_FEEDBACK ) throw new Error( 'Invalid transform feedback target' );
		if ( this.streaming() ) throw new Error( 'INVALID_OPERATION: transform feedback is active' );
		if ( tf && tf.deleted ) throw new Error( 'INVALID_OPERATION: deleted transform feedback' );
		this.feedback = tf ?? this.fallbackFeedback;

	}

	private vertices( mode: number ): number {

		return mode === this.POINTS ? 1 : mode === this.LINES ? 2 : 3;

	}

	private compatible( feedbackMode: number, mode: number ): boolean {

		if ( feedbackMode === this.POINTS ) return mode === this.POINTS;
		if ( feedbackMode === this.LINES ) return mode === this.LINES || mode === this.LINE_LOOP || mode === this.LINE_STRIP;
		return mode === this.TRIANGLES || mode === this.TRIANGLE_STRIP || mode === this.TRIANGLE_FAN;

	}

	beginTransformFeedback( primitiveMode: number ): void {

		const tf = this.feedback;
		if ( tf.active ) throw new Error( 'INVALID_OPERATION: transform feedback already active' );
		if ( primitiveMode !== this.POINTS && primitiveMode !== this.LINES && primitiveMode !== this.TRIANGLES ) throw new Error( 'INVALID_ENUM: transform feedback primitive mode' );
		const p = this.current;
		if ( ! p || ! p.feedback.length ) throw new Error( 'INVALID_OPERATION: program has no transform feedback varyings' );
		const n = p.strides.length, slots = this.feedbackSlots;
		slots.fill( 0 );
		for ( let i = 0; i < n; i ++ ) {

			const binding = tf.bindings[ i ];
			if ( ! binding ) throw new Error( 'INVALID_OPERATION: missing transform feedback buffer ' + i );
			this.ensureGpu( binding.buffer );
			slots[ i * 3 ] = binding.buffer.id;
			slots[ i * 3 + 1 ] = binding.offset;
			slots[ i * 3 + 2 ] = binding.size;
			tf.room[ i ] = binding.size || binding.buffer.size - binding.offset;

		}

		this.check( dxBeginFeedback( primitiveMode, slots, n ) );
		tf.active = true;
		tf.paused = false;
		tf.program = p;
		tf.mode = primitiveMode;
		tf.count = n;
		this.listStrips = true;

	}

	pauseTransformFeedback(): void {

		const tf = this.feedback;
		if ( ! tf.active || tf.paused ) throw new Error( 'INVALID_OPERATION: pauseTransformFeedback' );
		this.check( dxPauseFeedback( 1 ) );
		tf.paused = true;
		this.listStrips = false;

	}

	resumeTransformFeedback(): void {

		const tf = this.feedback;
		if ( ! tf.active || ! tf.paused ) throw new Error( 'INVALID_OPERATION: resumeTransformFeedback' );
		if ( this.current !== tf.program ) throw new Error( 'INVALID_OPERATION: program changed while paused' );
		this.check( dxPauseFeedback( 0 ) );
		tf.paused = false;
		this.listStrips = true;

	}

	endTransformFeedback(): void {

		const tf = this.feedback;
		if ( ! tf.active ) throw new Error( 'INVALID_OPERATION: transform feedback is not active' );
		this.check( dxEndFeedback() );
		this.listStrips = false;
		for ( let i = 0; i < tf.count; i ++ ) {

			const binding = tf.bindings[ i ];
			if ( binding ) this.gpuWritten( binding.buffer );

		}

		tf.active = false;
		tf.paused = false;
		tf.program = null;

	}

	// Draw validation per the WebGL 2 / ES 3.0 rules for active feedback;
	// TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN counts whole primitives that fit.
	private recordFeedback( mode: number, count: number, instances: number ): void {

		if ( ! this.streaming() ) return;
		const tf = this.feedback;
		if ( ! this.compatible( tf.mode, mode ) ) throw new Error( 'INVALID_OPERATION: draw mode does not match transform feedback' );
		const per = this.vertices( tf.mode );
		const primitives = mode === this.TRIANGLE_STRIP || mode === this.TRIANGLE_FAN ? Math.max( 0, count - 2 ) :
			mode === this.LINE_STRIP ? Math.max( 0, count - 1 ) : mode === this.LINE_LOOP ? ( count > 1 ? count : 0 ) : Math.floor( count / per );
		let fit = primitives * instances;
		const strides = tf.program ? tf.program.strides : [];
		for ( let i = 0; i < strides.length; i ++ ) fit = Math.min( fit, Math.floor( tf.room[ i ] / ( strides[ i ] * per ) ) );
		for ( let i = 0; i < strides.length; i ++ ) tf.room[ i ] -= fit * strides[ i ] * per;
		this.primitivesWritten += fit;
		if ( this.activePrimitives ) this.activePrimitives.count += fit;

	}

	private indexedFeedback(): void {

		if ( this.streaming() ) throw new Error( 'INVALID_OPERATION: indexed draws are not allowed during transform feedback' );

	}

	getIndexedParameter( target: number, index: number ): GlBuffer | number | null {

		const binding = this.feedback.bindings[ index ] ?? null;
		switch ( target ) {

			case this.TRANSFORM_FEEDBACK_BUFFER_BINDING: return binding ? binding.buffer : null;
			case this.TRANSFORM_FEEDBACK_BUFFER_START: return binding ? binding.offset : 0;
			case this.TRANSFORM_FEEDBACK_BUFFER_SIZE: return binding ? binding.size : 0;
			case this.UNIFORM_BUFFER_BINDING: return this.groups[ index ] ?? null;
			default: throw new Error( 'Unsupported indexed parameter ' + target );

		}

	}

	// ------------------------------------------------------------ queries (queries.mts)

	createQuery(): GlQuery {

		return new GlQuery( this.nextQuery ++ );

	}

	isQuery( query: GlQuery | null ): boolean {

		return query !== null && ! query.deleted && query.target !== 0;

	}

	deleteQuery( query: GlQuery | null ): void {

		if ( ! query || query.deleted ) return;
		const samples = this.activeSamples.indexOf( query );
		if ( samples >= 0 ) this.activeSamples.splice( samples, 1 );
		if ( this.activePrimitives === query ) this.activePrimitives = null;
		if ( this.activeTime === query ) this.activeTime = null;
		if ( query.target !== this.TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN && query.target ) this.check( dxQueryDelete( query.id ) );
		query.deleted = true;

	}

	// A result never becomes available in the task that ended the query.
	private scheduleEpoch(): void {

		if ( this.epochScheduled ) return;
		this.epochScheduled = true;
		setTimeout( () => {

			this.epochScheduled = false;
			this.epoch ++;

		}, 0 );

	}

	private live( query: GlQuery ): GlQuery {

		if ( query.deleted ) throw new Error( 'INVALID_OPERATION: invalid or deleted WebGLQuery' );
		return query;

	}

	// 0 samples (ANY_SAMPLES_PASSED and its conservative variant share one binding), 1 primitives, 2 time.
	private slotOf( target: number ): number {

		if ( target === this.ANY_SAMPLES_PASSED || target === this.ANY_SAMPLES_PASSED_CONSERVATIVE ) return 0;
		if ( target === this.TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN ) return 1;
		if ( target === 0x88bf && this.querySupport & 2 ) return 2;
		throw new Error( 'INVALID_ENUM: unsupported query target 0x' + target.toString( 16 ) );

	}

	private active( slot: number ): GlQuery | null {

		return slot === 0 ? this.activeSamples[ 0 ] ?? null : slot === 1 ? this.activePrimitives : this.activeTime;

	}

	beginQuery( target: number, query: GlQuery ): void {

		const slot = this.slotOf( target ), r = this.live( query );
		if ( this.active( slot ) ) throw new Error( 'INVALID_OPERATION: a query is already active for this target' );
		if ( r.state === QUERY_ACTIVE ) throw new Error( 'INVALID_OPERATION: query is already active' );
		if ( r.target && r.target !== target ) throw new Error( 'INVALID_OPERATION: query was used with another target' );
		if ( slot === 1 ) r.count = 0;
		else this.check( dxQueryBegin( r.id, slot === 0 ? 1 : 2 ) );
		r.target = target;
		r.state = QUERY_ACTIVE;
		r.hasResult = false;
		if ( slot === 0 ) this.activeSamples.push( r );
		else if ( slot === 1 ) this.activePrimitives = r;
		else this.activeTime = r;

	}

	private ended( r: GlQuery ): void {

		r.state = QUERY_ENDED;
		r.hasResult = false;
		r.endEpoch = this.epoch;
		this.scheduleEpoch();

	}

	endQuery( target: number ): void {

		const slot = this.slotOf( target ), r = this.active( slot );
		if ( ! r || r.target !== target ) throw new Error( 'INVALID_OPERATION: no active query for this target' );
		if ( slot !== 1 ) this.check( dxQueryEnd( r.id ) );
		if ( slot === 0 ) this.activeSamples.length = 0;
		else if ( slot === 1 ) this.activePrimitives = null;
		else this.activeTime = null;
		this.ended( r );
		if ( slot === 1 ) {

			r.result = r.count;
			r.hasResult = true;

		}

	}

	queryCounter( query: GlQuery, target: number ): void {

		if ( target !== 0x8e28 ) throw new Error( 'INVALID_ENUM: queryCounterEXT needs TIMESTAMP_EXT' );
		const r = this.live( query );
		if ( r.state === QUERY_ACTIVE ) throw new Error( 'INVALID_OPERATION: query is active' );
		if ( r.target && r.target !== 0x8e28 ) throw new Error( 'INVALID_OPERATION: query was used with another target' );
		this.check( dxQueryCounter( r.id ) );
		r.target = 0x8e28;
		this.ended( r );

	}

	getQuery( target: number, pname: number ): GlQuery | null {

		if ( pname !== this.CURRENT_QUERY ) throw new Error( 'INVALID_ENUM: unsupported query parameter' );
		if ( target === 0x8e28 ) return null;
		const query = this.active( this.slotOf( target ) );
		return query && query.target === target ? query : null;

	}

	private poll( r: GlQuery, block: boolean ): boolean {

		if ( r.hasResult ) return true;
		let status = this.check( dxQueryResult( r.id, block ? 1 : 0, this.queryOut ) );
		// A browser submits pending work when the task ends: do the same on the first poll after that point.
		if ( status === 3 ) {

			this.check( dxFlush() );
			status = this.check( dxQueryResult( r.id, 0, this.queryOut ) );

		}

		if ( status !== 1 ) return false;
		r.result = this.queryOut[ 0 ];
		r.hasResult = true;
		return true;

	}

	getQueryParameter( query: GlQuery, pname: 0x8867 ): boolean;
	getQueryParameter( query: GlQuery, pname: 0x8866 ): number;
	getQueryParameter( query: GlQuery, pname: number ): number | boolean;
	getQueryParameter( query: GlQuery, pname: number ): number | boolean {

		const r = this.live( query );
		if ( r.state !== QUERY_ENDED ) throw new Error( 'INVALID_OPERATION: query has not ended' );
		if ( pname === this.QUERY_RESULT_AVAILABLE ) return this.epoch > r.endEpoch && this.poll( r, false );
		if ( pname === this.QUERY_RESULT ) {

			this.poll( r, true );
			return r.result;

		}

		throw new Error( 'INVALID_ENUM: unsupported query parameter' );

	}

}

function isPixelImage( value: BinaryView | PixelImage ): value is PixelImage {

	return ! ( value instanceof Float32Array || value instanceof Float64Array || value instanceof Uint8Array || value instanceof Uint8ClampedArray ||
		value instanceof Uint16Array || value instanceof Uint32Array || value instanceof Int8Array || value instanceof Int16Array || value instanceof Int32Array );

}

export { QUERY_NEW };
