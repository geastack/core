// SPDX-License-Identifier: Apache-2.0
// The extension objects the compiled WebGL 2 context (GLContext.ts) returns
// from getExtension, as classes: one base, so the name-indexed lookup holds a
// class reference rather than a dynamic record. The behaviour is
// desktop/d3d12's (context.mts, state.mts, queries.mts, dlss.mts, ray-query.mts).

import {
	dxDlssConfigure, dxDlssConstants, dxDlssEvaluate, dxDlssFrameGeneration, dxDlssHudless, dxDlssInfo, dxDlssMarker, dxDlssReflex,
	dxDlssRenderSize, dxDlssStatistics, dxRayBind, dxRayBuild, dxRayDelete
} from './native.js';
import { GlQuery, GlShader, GlTexture } from './GLObjects.js';
// The GEA_dlss contract (../dlss-types.mts, keep in sync), restated: that file
// pulls the DOM library into a program for its WebGLTexture default.
export type DlssMode = 'off' | 'dlaa' | 'quality' | 'balanced' | 'performance' | 'ultra-performance';
export type ReflexMode = 'off' | 'on' | 'boost';
export type ReflexMarker = 'simulation-start' | 'simulation-end' | 'render-submit-start' | 'render-submit-end' | 'present-start' | 'present-end';
export interface DlssSupport {
	superResolution: boolean;
	rayReconstruction: boolean;
	frameGeneration: boolean;
	maxGeneratedFrames: number;
	reflex: boolean;
	reason: string;
	versions: Record<string, string>;
}
export interface DlssSurfaces<T> { diffuseAlbedo: T; specularAlbedo: T; normalRoughness: T; specularHitDistance?: T | null }
export interface DlssFrame<T> {
	color: T;
	depth: T;
	motion: T;
	output: T;
	renderWidth: number;
	renderHeight: number;
	jitterX: number;
	jitterY: number;
	projection: Float32Array;
	view: Float32Array;
	previousProjection: Float32Array;
	previousView: Float32Array;
	near: number;
	far: number;
	fov: number;
	reset?: boolean;
	preExposure?: number;
	exposure?: T | null;
	surfaces?: DlssSurfaces<T>;
}

/** What every extension is: getExtension's result for any name. */
export class GlExtension {

	readonly name: string;
	constructor( name: string ) {

		this.name = name;

	}

}

/** The context services an extension calls back into. */
export interface GlExtensionHost {
	check( result: number ): number;
	isContextLost(): boolean;
	clipControl( origin: number, depth: number ): void;
	clipState(): number;
	queryCounter( query: GlQuery, target: number ): void;
	multiDraw( mode: number, starts: Int32Array | number[], startsOffset: number, counts: Int32Array | number[], countsOffset: number, type: number,
		instances: Int32Array | number[] | null, instancesOffset: number, drawCount: number ): void;
}

export class ClipControlExtension extends GlExtension {

	readonly LOWER_LEFT_EXT = 0x8ca1;
	readonly UPPER_LEFT_EXT = 0x8ca2;
	readonly NEGATIVE_ONE_TO_ONE_EXT = 0x935e;
	readonly ZERO_TO_ONE_EXT = 0x935f;
	readonly CLIP_ORIGIN_EXT = 0x935c;
	readonly CLIP_DEPTH_MODE_EXT = 0x935d;
	private readonly host: GlExtensionHost;
	constructor( host: GlExtensionHost ) {

		super( 'EXT_clip_control' );
		this.host = host;

	}

	clipControlEXT( origin: number, depth: number ): void {

		this.host.clipControl( origin, depth );

	}

}

export class AnisotropyExtension extends GlExtension {

	readonly MAX_TEXTURE_MAX_ANISOTROPY_EXT = 0x84ff;
	readonly TEXTURE_MAX_ANISOTROPY_EXT = 0x84fe;
	constructor() {

		super( 'EXT_texture_filter_anisotropic' );

	}

}

export class DebugRendererInfoExtension extends GlExtension {

	readonly UNMASKED_VENDOR_WEBGL = 0x9245;
	readonly UNMASKED_RENDERER_WEBGL = 0x9246;
	constructor() {

		super( 'WEBGL_debug_renderer_info' );

	}

}

export class ColorBufferHalfFloatExtension extends GlExtension {

	readonly RGBA16F_EXT = 0x881a;
	readonly RGB16F_EXT = 0x881b;
	constructor() {

		super( 'EXT_color_buffer_half_float' );

	}

}

export class ClipCullDistanceExtension extends GlExtension {

	readonly MAX_CLIP_DISTANCES_WEBGL = 0x0d32;
	readonly MAX_CULL_DISTANCES_WEBGL = 0x82f9;
	readonly MAX_COMBINED_CLIP_AND_CULL_DISTANCES_WEBGL = 0x82fa;
	readonly CLIP_DISTANCE0_WEBGL = 0x3000;
	readonly CLIP_DISTANCE1_WEBGL = 0x3001;
	readonly CLIP_DISTANCE2_WEBGL = 0x3002;
	readonly CLIP_DISTANCE3_WEBGL = 0x3003;
	readonly CLIP_DISTANCE4_WEBGL = 0x3004;
	readonly CLIP_DISTANCE5_WEBGL = 0x3005;
	readonly CLIP_DISTANCE6_WEBGL = 0x3006;
	readonly CLIP_DISTANCE7_WEBGL = 0x3007;
	constructor() {

		super( 'WEBGL_clip_cull_distance' );

	}

}

export class Norm16Extension extends GlExtension {

	readonly R16_EXT = 0x822a;
	readonly RG16_EXT = 0x822c;
	readonly RGB16_EXT = 0x8054;
	readonly RGBA16_EXT = 0x805b;
	readonly R16_SNORM_EXT = 0x8f98;
	readonly RG16_SNORM_EXT = 0x8f99;
	readonly RGB16_SNORM_EXT = 0x8f9a;
	readonly RGBA16_SNORM_EXT = 0x8f9b;
	constructor() {

		super( 'EXT_texture_norm16' );

	}

}

export class S3tcExtension extends GlExtension {

	readonly COMPRESSED_RGB_S3TC_DXT1_EXT = 0x83f0;
	readonly COMPRESSED_RGBA_S3TC_DXT1_EXT = 0x83f1;
	readonly COMPRESSED_RGBA_S3TC_DXT3_EXT = 0x83f2;
	readonly COMPRESSED_RGBA_S3TC_DXT5_EXT = 0x83f3;
	constructor() {

		super( 'WEBGL_compressed_texture_s3tc' );

	}

}

export class S3tcSrgbExtension extends GlExtension {

	readonly COMPRESSED_SRGB_S3TC_DXT1_EXT = 0x8c4c;
	readonly COMPRESSED_SRGB_ALPHA_S3TC_DXT1_EXT = 0x8c4d;
	readonly COMPRESSED_SRGB_ALPHA_S3TC_DXT3_EXT = 0x8c4e;
	readonly COMPRESSED_SRGB_ALPHA_S3TC_DXT5_EXT = 0x8c4f;
	constructor() {

		super( 'WEBGL_compressed_texture_s3tc_srgb' );

	}

}

export class BptcExtension extends GlExtension {

	readonly COMPRESSED_RGBA_BPTC_UNORM_EXT = 0x8e8c;
	readonly COMPRESSED_SRGB_ALPHA_BPTC_UNORM_EXT = 0x8e8d;
	readonly COMPRESSED_RGB_BPTC_SIGNED_FLOAT_EXT = 0x8e8e;
	readonly COMPRESSED_RGB_BPTC_UNSIGNED_FLOAT_EXT = 0x8e8f;
	constructor() {

		super( 'EXT_texture_compression_bptc' );

	}

}

export class RgtcExtension extends GlExtension {

	readonly COMPRESSED_RED_RGTC1_EXT = 0x8dbb;
	readonly COMPRESSED_SIGNED_RED_RGTC1_EXT = 0x8dbc;
	readonly COMPRESSED_RED_GREEN_RGTC2_EXT = 0x8dbd;
	readonly COMPRESSED_SIGNED_RED_GREEN_RGTC2_EXT = 0x8dbe;
	constructor() {

		super( 'EXT_texture_compression_rgtc' );

	}

}

/** The compressed formats the context lists in COMPRESSED_TEXTURE_FORMATS. */
export const compressedFormats = [
	0x83f0, 0x83f1, 0x83f2, 0x83f3, 0x8c4c, 0x8c4d, 0x8c4e, 0x8c4f, 0x8e8c, 0x8e8d, 0x8e8e, 0x8e8f, 0x8dbb, 0x8dbc, 0x8dbd, 0x8dbe
];

/** EXT_disjoint_timer_query_webgl2. */
export class TimerQueryExtension extends GlExtension {

	readonly QUERY_COUNTER_BITS_EXT = 0x8864;
	readonly CURRENT_QUERY_EXT = 0x8865;
	readonly QUERY_RESULT_EXT = 0x8866;
	readonly QUERY_RESULT_AVAILABLE_EXT = 0x8867;
	readonly TIME_ELAPSED_EXT = 0x88bf;
	readonly TIMESTAMP_EXT = 0x8e28;
	readonly GPU_DISJOINT_EXT = 0x8fbb;
	private readonly host: GlExtensionHost;
	constructor( host: GlExtensionHost ) {

		super( 'EXT_disjoint_timer_query_webgl2' );
		this.host = host;

	}

	queryCounterEXT( query: GlQuery, target: number ): void {

		this.host.queryCounter( query, target );

	}

}

/** WEBGL_multi_draw: each command drawn as its single draw, with its index as gl_DrawID. */
export class MultiDrawExtension extends GlExtension {

	private readonly host: GlExtensionHost;
	constructor( host: GlExtensionHost ) {

		super( 'WEBGL_multi_draw' );
		this.host = host;

	}

	multiDrawArraysWEBGL( mode: number, firsts: Int32Array | number[], firstsOffset: number, counts: Int32Array | number[], countsOffset: number, drawCount: number ): void {

		this.host.multiDraw( mode, firsts, firstsOffset, counts, countsOffset, 0, null, 0, drawCount );

	}

	multiDrawElementsWEBGL( mode: number, counts: Int32Array | number[], countsOffset: number, type: number, offsets: Int32Array | number[], offsetsOffset: number, drawCount: number ): void {

		this.host.multiDraw( mode, offsets, offsetsOffset, counts, countsOffset, type, null, 0, drawCount );

	}

	multiDrawArraysInstancedWEBGL( mode: number, firsts: Int32Array | number[], firstsOffset: number, counts: Int32Array | number[], countsOffset: number,
		instances: Int32Array | number[], instancesOffset: number, drawCount: number ): void {

		this.host.multiDraw( mode, firsts, firstsOffset, counts, countsOffset, 0, instances, instancesOffset, drawCount );

	}

	multiDrawElementsInstancedWEBGL( mode: number, counts: Int32Array | number[], countsOffset: number, type: number, offsets: Int32Array | number[], offsetsOffset: number,
		instances: Int32Array | number[], instancesOffset: number, drawCount: number ): void {

		this.host.multiDraw( mode, offsets, offsetsOffset, counts, countsOffset, type, instances, instancesOffset, drawCount );

	}

}

/** WEBGL_debug_shaders: the HLSL of the most recent successful link. */
export class DebugShadersExtension extends GlExtension {

	constructor() {

		super( 'WEBGL_debug_shaders' );

	}

	getTranslatedShaderSource( shader: GlShader ): string {

		return shader.translated;

	}

}

// ---- GEA_ray_query (desktop/d3d12/ray-query.mts).

export class RayScene {

	readonly id: number;
	readonly triangleCount: number;
	constructor( id: number, triangleCount: number ) {

		this.id = id;
		this.triangleCount = triangleCount;

	}

}

export class RayQueryExtension extends GlExtension {

	scene: RayScene | null = null;
	private next = 1;
	private readonly scenes = new Set<RayScene>();
	private readonly host: GlExtensionHost;
	constructor( host: GlExtensionHost ) {

		super( 'GEA_ray_query' );
		this.host = host;

	}

	createScene( positions: Float32Array, source: Uint32Array | Uint16Array | Uint8Array | null = null ): RayScene {

		if ( this.host.isContextLost() ) throw new Error( 'D3D12 context closed' );
		if ( positions.length % 3 !== 0 || positions.length === 0 ) throw new TypeError( 'Expected tightly packed Float32 xyz positions' );
		let indices: Uint32Array | null = null;
		if ( source instanceof Uint32Array ) indices = source;
		else if ( source instanceof Uint16Array ) indices = Uint32Array.from( source );
		else if ( source instanceof Uint8Array ) indices = Uint32Array.from( source );
		const n = positions.length / 3, ix = indices ? indices.length : 0;
		if ( n > 0x7fffffff || ix > 0x7fffffff || ( ix || n ) % 3 !== 0 || ( indices !== null && ix === 0 ) ) throw new RangeError( 'Expected a complete triangle list' );
		const id = this.next ++;
		this.host.check( dxRayBuild( id, n, positions, ix, indices ?? new Uint32Array( 0 ) ) );
		const scene = new RayScene( id, ( ix || n ) / 3 );
		this.scenes.add( scene );
		return scene;

	}

	bindScene( scene: RayScene | null ): void {

		if ( this.host.isContextLost() ) throw new Error( 'D3D12 context closed' );
		this.host.check( dxRayBind( scene === null ? 0 : this.own( scene ) ) );
		this.scene = scene;

	}

	deleteScene( scene: RayScene | null ): void {

		if ( ! scene ) return;
		this.host.check( dxRayDelete( this.own( scene ) ) );
		if ( scene === this.scene ) this.scene = null;
		this.scenes.delete( scene );

	}

	private own( scene: RayScene ): number {

		if ( this.host.isContextLost() || ! this.scenes.has( scene ) ) throw new Error( 'Invalid ray scene' );
		return scene.id;

	}

}

// ---- GEA_dlss (desktop/d3d12/dlss.mts).

const dlssModes: readonly DlssMode[] = [ 'off', 'performance', 'balanced', 'quality', 'ultra-performance', 'dlaa' ];
const dlssModeCodes = [ 0, 1, 2, 3, 4, 6 ];
const reflexModes: readonly ReflexMode[] = [ 'off', 'on', 'boost' ];
const reflexMarkers: readonly ReflexMarker[] = [ 'simulation-start', 'simulation-end', 'render-submit-start', 'render-submit-end', 'present-start', 'present-end' ];

// dxDlssInfo's record is flat JSON the DLL writes: its fields are read by name.
function jsonField( text: string, key: string ): string {

	const at = text.indexOf( '"' + key + '":' );
	if ( at < 0 ) return '';
	let i = at + key.length + 3;
	while ( i < text.length && text[ i ] === ' ' ) i ++;
	if ( text[ i ] === '"' ) {

		let out = '';
		for ( i ++; i < text.length && text[ i ] !== '"'; i ++ ) {

			if ( text[ i ] === '\\' && i + 1 < text.length ) i ++;
			out += text[ i ];

		}

		return out;

	}

	let end = i;
	while ( end < text.length && text[ end ] !== ',' && text[ end ] !== '}' ) end ++;
	return text.slice( i, end ).trim();

}

function jsonVersions( text: string ): Record<string, string> {

	const out: Record<string, string> = {};
	const at = text.indexOf( '"versions":{' );
	if ( at < 0 ) return out;
	const body = text.slice( at + 12, text.indexOf( '}', at ) );
	for ( const pair of body.split( ',' ) ) {

		const colon = pair.indexOf( ':' );
		if ( colon < 0 ) continue;
		const strip = ( s: string ): string => s.trim().replace( /^"/, '' ).replace( /"$/, '' );
		out[ strip( pair.slice( 0, colon ) ) ] = strip( pair.slice( colon + 1 ) );

	}

	return out;

}

export class DlssExtension extends GlExtension {

	private mode: DlssMode = 'off';
	private denoise = false;
	private renderWidth = 0;
	private renderHeight = 0;
	private readonly ids = new Int32Array( 9 );
	private readonly data = new Float32Array( 80 );
	private readonly counters = new Float64Array( 2 );
	private readonly size = new Uint32Array( 2 );
	private readonly host: GlExtensionHost;
	constructor( host: GlExtensionHost ) {

		super( 'GEA_dlss' );
		this.host = host;

	}

	get support(): DlssSupport {

		this.live();
		const text = dxDlssInfo();
		return {
			superResolution: jsonField( text, 'superResolution' ) === 'true',
			rayReconstruction: jsonField( text, 'rayReconstruction' ) === 'true',
			frameGeneration: jsonField( text, 'frameGeneration' ) === 'true',
			maxGeneratedFrames: Number( jsonField( text, 'maxGeneratedFrames' ) ) || 0,
			reflex: jsonField( text, 'reflex' ) === 'true',
			reason: jsonField( text, 'reason' ),
			versions: jsonVersions( text )
		};

	}

	renderSize( outputWidth: number, outputHeight: number, mode: DlssMode ): { width: number, height: number } | null {

		this.live();
		this.host.check( dxDlssRenderSize( dimension( outputWidth, 'output width' ), dimension( outputHeight, 'output height' ), modeCode( mode ), this.denoise ? 1 : 0, this.size ) );
		return this.size[ 0 ] && this.size[ 1 ] ? { width: this.size[ 0 ], height: this.size[ 1 ] } : null;

	}

	configure( options: { mode: DlssMode, outputWidth: number, outputHeight: number, hdr?: boolean, rayReconstruction?: boolean } ): void {

		this.live();
		const hdr = options.hdr ?? false, rayReconstruction = options.rayReconstruction ?? false;
		this.host.check( dxDlssConfigure( modeCode( options.mode ), dimension( options.outputWidth, 'output width' ), dimension( options.outputHeight, 'output height' ),
			hdr ? 1 : 0, rayReconstruction ? 1 : 0 ) );
		this.mode = options.mode;
		this.denoise = options.mode !== 'off' && rayReconstruction;
		if ( options.mode === 'off' ) this.renderWidth = this.renderHeight = 0;

	}

	evaluate( frame: DlssFrame<GlTexture> ): void {

		this.live();
		this.pack( frame, frame.color, frame.output );
		this.host.check( dxDlssEvaluate( this.ids, this.data ) );
		this.renderWidth = frame.renderWidth;
		this.renderHeight = frame.renderHeight;

	}

	frameGeneration( options: { enabled: boolean, generatedFrames?: number } ): void {

		this.live();
		const generated = options.generatedFrames ?? 1;
		if ( ! Number.isInteger( generated ) || generated < 1 ) throw new RangeError( 'generatedFrames must be a positive integer' );
		this.host.check( dxDlssFrameGeneration( options.enabled ? 1 : 0, generated ) );

	}

	constants( frame: Omit<DlssFrame<GlTexture>, 'color' | 'output'> ): void {

		this.live();
		this.pack( frame, null, null );
		this.host.check( dxDlssConstants( this.ids, this.data ) );
		this.renderWidth = frame.renderWidth;
		this.renderHeight = frame.renderHeight;

	}

	markHudless(): void {

		this.live();
		this.host.check( dxDlssHudless() );

	}

	reflex( mode: ReflexMode ): void {

		this.live();
		const index = reflexModes.indexOf( mode );
		if ( index < 0 ) throw new TypeError( 'Unknown Reflex mode ' + mode );
		this.host.check( dxDlssReflex( index ) );

	}

	marker( marker: ReflexMarker ): void {

		this.live();
		const index = reflexMarkers.indexOf( marker );
		if ( index < 0 ) throw new TypeError( 'Unknown Reflex marker ' + marker );
		this.host.check( dxDlssMarker( index ) );

	}

	statistics(): { presentedFrames: number, generatedFrames: number, mode: DlssMode, renderWidth: number, renderHeight: number } {

		this.live();
		this.host.check( dxDlssStatistics( this.counters ) );
		return { presentedFrames: this.counters[ 0 ], generatedFrames: this.counters[ 1 ], mode: this.mode, renderWidth: this.renderWidth, renderHeight: this.renderHeight };

	}

	private live(): void {

		if ( this.host.isContextLost() ) throw new Error( 'D3D12 context closed' );

	}

	// The layout DlssFrame reads in dlss.inl.
	private pack( frame: Omit<DlssFrame<GlTexture>, 'color' | 'output'>, color: GlTexture | null, output: GlTexture | null ): void {

		const withColor = color !== null;
		const ids = this.ids, data = this.data;
		ids[ 0 ] = color ? texture( color, 'color', false ) : 0;
		ids[ 1 ] = texture( frame.depth, 'depth', false );
		ids[ 2 ] = texture( frame.motion, 'motion', false );
		ids[ 3 ] = output ? texture( output, 'output', false ) : 0;
		ids[ 4 ] = withColor ? texture( frame.exposure ?? null, 'exposure', true ) : 0;
		const surfaces = withColor && this.denoise ? frame.surfaces ?? null : null;
		if ( withColor && this.denoise && ! surfaces ) {

			throw new TypeError( 'Ray reconstruction is configured: frame.surfaces (diffuseAlbedo, specularAlbedo, normalRoughness) is required' );

		}

		ids[ 5 ] = surfaces ? texture( surfaces.diffuseAlbedo, 'diffuseAlbedo', false ) : 0;
		ids[ 6 ] = surfaces ? texture( surfaces.specularAlbedo, 'specularAlbedo', false ) : 0;
		ids[ 7 ] = surfaces ? texture( surfaces.normalRoughness, 'normalRoughness', false ) : 0;
		ids[ 8 ] = surfaces ? texture( surfaces.specularHitDistance ?? null, 'specularHitDistance', true ) : 0;
		data.fill( 0 );
		data[ 0 ] = dimension( frame.renderWidth, 'render width' );
		data[ 1 ] = dimension( frame.renderHeight, 'render height' );
		data[ 2 ] = frame.jitterX;
		data[ 3 ] = frame.jitterY;
		data[ 4 ] = frame.near;
		data[ 5 ] = frame.far;
		data[ 6 ] = frame.fov;
		data[ 7 ] = frame.reset ? 1 : 0;
		data[ 8 ] = frame.preExposure ?? 1;
		// EXT_clip_control decides how clip space maps to the stored image.
		const clip = this.host.clipState();
		data[ 9 ] = clip & 1 ? 1 : 0;
		data[ 10 ] = clip & 2 ? 1 : 0;
		matrix( data, frame.projection, 'projection', 16 );
		matrix( data, frame.view, 'view', 32 );
		matrix( data, frame.previousProjection, 'previousProjection', 48 );
		matrix( data, frame.previousView, 'previousView', 64 );

	}

}

function modeCode( mode: DlssMode ): number {

	const index = dlssModes.indexOf( mode );
	if ( index < 0 ) throw new TypeError( 'Unknown DLSS mode ' + mode );
	return dlssModeCodes[ index ];

}

function dimension( n: number, what: string ): number {

	if ( ! Number.isInteger( n ) || n < 1 || n > 16384 ) throw new RangeError( 'Invalid ' + what );
	return n;

}

function texture( t: GlTexture | null, what: string, optional: boolean ): number {

	if ( optional && ! t ) return 0;
	if ( ! t || t.deleted ) throw new TypeError( 'DLSS ' + what + ' must be a live texture' );
	return t.id;

}

function matrix( data: Float32Array, m: Float32Array, what: string, offset: number ): void {

	if ( m.length !== 16 ) throw new TypeError( 'DLSS ' + what + ' must be a 16-element matrix' );
	data.set( m, offset );

}
