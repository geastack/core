// SPDX-License-Identifier: Apache-2.0
// The objects the compiled WebGL 2 context (GLContext.ts) hands out: the
// typed counterparts of desktop/d3d12/gl.mts's, each with the DLL id it names
// in gea-d3d12.dll. The context's ids start above the engine's own
// (native/gea_three_gpu_engine.cpp: ABI ids + 1, internal objects from
// 1 << 24), so both draw on the one device without sharing a name.

export const GL_ID_BASE = 1 << 28;

/** WebGLBuffer: its DLL buffer and the CPU shadow kept for reads, copies and index conversion. */
export class GlBuffer {

	readonly isWebGLBuffer = true;
	readonly id: number;
	/** The DLL buffer holds the data (it was uploaded through a GPU target, or written by the GPU). */
	gpu = false;
	/** The whole attribute array whose storage this buffer currently replaces. */
	deviceArray: Float32Array | null = null;
	size = 0;
	usage = 0;
	revision = 0;
	/** CPU shadow, kept for every target but ARRAY_BUFFER. */
	data: Uint8Array | null = null;
	gpuNewer = false;
	pendingRead = false;
	deleted = false;
	constructor( id: number ) {

		this.id = id;

	}

}

/** Device storage shared by WebGL transform feedback and GeaRenderer. */
export class GlDeviceBuffers {

	private readonly owners = new Map<Float32Array, GlBuffer>();
	generation = 0;

	associate( buffer: GlBuffer, array: Float32Array | null ): void {

		if ( buffer.deviceArray === array ) return;
		if ( buffer.deviceArray !== null ) this.owners.delete( buffer.deviceArray );
		if ( array !== null ) {

			// A later bufferData may transfer the same attribute to a new
			// buffer. Deleting the old one must leave the new owner intact.
			const previous = this.owners.get( array );
			if ( previous !== undefined ) previous.deviceArray = null;
			this.owners.set( array, buffer );

		}

		buffer.deviceArray = array;
		this.generation ++;

	}

	id( array: Float32Array ): number {

		const buffer = this.owners.get( array );
		return buffer && ! buffer.deleted && buffer.gpu ? buffer.id : 0;

	}

}

/** WebGLVertexArrayObject: the attribute words dxDraw reads, eight a slot (gea-d3d12 DxAttribute). */
export class GlVertexArray {

	readonly isWebGLVertexArrayObject = true;
	element: GlBuffer | null = null;
	readonly attrs = new Uint32Array( 32 * 8 );
	readonly saved = new Uint32Array( 32 );
	readonly enabled = new Uint8Array( 32 );
	deleted = false;

}

/** WebGLTexture and WebGLRenderbuffer: a DLL texture and its storage. */
export class GlImage {

	readonly id: number;
	readonly renderbuffer: boolean;
	allocated = false;
	deleted = false;
	w = 0;
	h = 0;
	d = 0;
	levels = 0;
	internal = 0;
	wrapS = 0x2901;
	wrapT = 0x2901;
	wrapR = 0x2901;
	minFilter = 0x2702;
	magFilter = 0x2601;
	baseLevel = 0;
	maxLevel = 1000;
	compareMode = 0;
	compareFunc = 0x0203;
	anisotropy = 1;
	constructor( id: number, renderbuffer: boolean ) {

		this.id = id;
		this.renderbuffer = renderbuffer;

	}

}

export class GlTexture extends GlImage {

	readonly isWebGLTexture = true;
	constructor( id: number ) {

		super( id, false );

	}

}

export class GlRenderbuffer extends GlImage {

	readonly isWebGLRenderbuffer = true;
	constructor( id: number ) {

		super( id, true );

	}

}

export class GlFramebuffer {

	readonly isWebGLFramebuffer = true;
	readonly id: number;
	deleted = false;
	constructor( id: number ) {

		this.id = id;

	}

}

export class GlShader {

	readonly isWebGLShader = true;
	readonly type: number;
	source = '';
	compiled = false;
	log = '';
	deleted = false;
	/** HLSL from the most recent successful link (WEBGL_debug_shaders). */
	translated = '';
	constructor( type: number ) {

		this.type = type;

	}

}

/** WebGLActiveInfo. */
export class GlActiveInfo {

	readonly name: string;
	readonly size: number;
	readonly type: number;
	constructor( name: string, size: number, type: number ) {

		this.name = name;
		this.size = size;
		this.type = type;

	}

}

/** A default-block uniform as the engine reflects it (native/gea_three_host.h gea_three_gl_uniform). */
export class GlUniform {

	readonly info: GlActiveInfo;
	readonly offset: number;
	readonly stride: number;
	readonly matrixStride: number;
	readonly vsSlot: number;
	readonly psSlot: number;
	/** A sampler: the texture target it reads and the unit of each element. */
	readonly target: number;
	readonly units: Int32Array;
	constructor( info: GlActiveInfo, offset: number, stride: number, matrixStride: number, vsSlot: number, psSlot: number, target: number ) {

		this.info = info;
		this.offset = offset;
		this.stride = stride;
		this.matrixStride = matrixStride;
		this.vsSlot = vsSlot;
		this.psSlot = psSlot;
		this.target = target;
		this.units = new Int32Array( target ? info.size : 0 );

	}

}

export class GlAttribute {

	readonly info: GlActiveInfo;
	readonly location: number;
	constructor( info: GlActiveInfo, location: number ) {

		this.info = info;
		this.location = location;

	}

}

/** WebGLUniformLocation: one element of a uniform, as a word offset into the program's constants. */
export class GlLocation {

	readonly isWebGLUniformLocation = true;
	readonly program: GlProgram;
	readonly uniform: GlUniform;
	readonly index: number;
	/** In 32-bit words. */
	readonly offset: number;
	readonly stride: number;
	constructor( program: GlProgram, uniform: GlUniform, index: number, offset: number, stride: number ) {

		this.program = program;
		this.uniform = uniform;
		this.index = index;
		this.offset = offset;
		this.stride = stride;

	}

}

export class GlProgram {

	readonly isWebGLProgram = true;
	readonly id: number;
	readonly stages: GlShader[] = [];
	readonly bindings = new Map<string, number>();
	linked = false;
	deleted = false;
	log = '';
	attributes: GlAttribute[] = [];
	uniforms: GlUniform[] = [];
	samplers: GlUniform[] = [];
	readonly locations = new Map<string, GlLocation>();
	firstVertexOffset = -1;
	clipOffset = 0;
	byteLength = 16;
	bytes = new Uint8Array( 16 );
	f = new Float32Array( this.bytes.buffer );
	i = new Int32Array( this.bytes.buffer );
	ui = new Uint32Array( this.bytes.buffer );
	/** transformFeedbackVaryings, applied by the next link. */
	feedbackVaryings: string[] = [];
	feedbackMode = 0;
	/** What the last link captures: the varyings and each buffer's stride. */
	feedback: GlActiveInfo[] = [];
	strides: number[] = [];
	constructor( id: number ) {

		this.id = id;

	}

	resize( byteLength: number ): void {

		this.byteLength = byteLength;
		this.bytes = new Uint8Array( byteLength );
		this.f = new Float32Array( this.bytes.buffer );
		this.i = new Int32Array( this.bytes.buffer );
		this.ui = new Uint32Array( this.bytes.buffer );

	}

}

/** A transform feedback binding: a range of a buffer. */
export class GlFeedbackRange {

	readonly buffer: GlBuffer;
	readonly offset: number;
	readonly size: number;
	constructor( buffer: GlBuffer, offset: number, size: number ) {

		this.buffer = buffer;
		this.offset = offset;
		this.size = size;

	}

}

export class GlTransformFeedback {

	readonly isWebGLTransformFeedback = true;
	readonly bindings: ( GlFeedbackRange | null )[] = [ null, null, null, null ];
	active = false;
	paused = false;
	program: GlProgram | null = null;
	mode = 0;
	count = 0;
	readonly room = [ 0, 0, 0, 0 ];
	deleted = false;

}

export const QUERY_NEW = 0;
export const QUERY_ACTIVE = 1;
export const QUERY_ENDED = 2;

export class GlQuery {

	readonly isWebGLQuery = true;
	readonly id: number;
	target = 0;
	state = QUERY_NEW;
	count = 0;
	result = 0;
	hasResult = false;
	endEpoch = 0;
	deleted = false;
	constructor( id: number ) {

		this.id = id;

	}

}

export class GlSync {

	readonly isWebGLSync = true;
	value: number;
	constructor( value: number ) {

		this.value = value;

	}

}

/** WebGLSampler: sampler objects are accepted and ignored, the texture's own state samples. */
export class GlSampler {

	readonly isWebGLSampler = true;
	deleted = false;
	readonly parameters = new Map<number, number>();

}

/** WebGLShaderPrecisionFormat. */
export class GlPrecision {

	readonly rangeMin: number;
	readonly rangeMax: number;
	readonly precision: number;
	constructor( rangeMin: number, rangeMax: number, precision: number ) {

		this.rangeMin = rangeMin;
		this.rangeMax = rangeMax;
		this.precision = precision;

	}

}
