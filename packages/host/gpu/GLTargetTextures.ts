// SPDX-License-Identifier: Apache-2.0
// Borrow a GeaRenderer render target on the engine's own device. The device
// texture id and storage are owned by the renderer until the target is freed.
import { GlTexture } from './GLObjects.js';

/** @gea-host-inert */ declare function geaThreeGlTexture( texture: number, field: number ): number

export class GLTargetTextures {

	private readonly handles = new Map<number, GlTexture>();
	private readonly detach: ( handle: GlTexture ) => void;

	constructor( detach: ( handle: GlTexture ) => void ) {

		this.detach = detach;

	}

	get( texture: number ): GlTexture | null {

		const cached = this.handles.get( texture );
		if ( cached !== undefined ) return cached;

		const id = geaThreeGlTexture( texture, 0 );
		if ( ! id ) return null;

		const handle = new GlTexture( id );
		handle.w = geaThreeGlTexture( texture, 1 );
		handle.h = geaThreeGlTexture( texture, 2 );
		handle.d = 1;
		handle.internal = geaThreeGlTexture( texture, 3 );
		handle.levels = geaThreeGlTexture( texture, 4 );
		handle.allocated = true;
		this.handles.set( texture, handle );
		return handle;

	}

	release( texture: number ): boolean {

		const handle = this.handles.get( texture );
		if ( handle === undefined ) return false;
		this.handles.delete( texture );
		this.detach( handle );
		return true;

	}

	dispose(): void {

		for ( const handle of this.handles.values() ) this.detach( handle );
		this.handles.clear();

	}

}
