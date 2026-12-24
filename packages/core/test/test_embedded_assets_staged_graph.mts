import assert from 'node:assert/strict'
import { execFileSync } from 'node:child_process'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import test from 'node:test'
import { fileURLToPath } from 'node:url'

// The static-asset helper is JavaScript; this is the part of its surface the test uses.
interface StaticAssetModule { describeStaticAsset( source: string ): { url: string } }
const staticAssetModule = '../scripts/gea-static-asset.mjs'
const { describeStaticAsset }: StaticAssetModule = await import( staticAssetModule )

const core = path.resolve( path.dirname( fileURLToPath( import.meta.url ) ), '..' )
const generator = path.join( core, 'scripts', 'generate-gea-embedded-assets.mjs' )

function escapeRegExp( text: string ): string {
	return text.replace( /[.*+?^${}()|[\]\\/]/g, '\\$&' )
}

// A compat build stages the app (copying most files, linking compile-time-only
// ones) and its module graph names assets by their staged paths. The
// generator maps them back to the app, so gea.embeddedAssets.compileTimeOnly
// still leaves them out, and loading one reports the setting.
test( 'staged module graph assets honour compile-time-only folders', () => {
	const fixture = fs.mkdtempSync( path.join( os.tmpdir(), 'gea-assets-staged-' ) )
	try {
		const app = path.join( fixture, 'app' )
		const staged = path.join( fixture, 'build', 'compat-src', 'app' )
		const write = ( root: string, rel: string, contents: string ): string => {
			const file = path.join( root, ...rel.split( '/' ) )
			fs.mkdirSync( path.dirname( file ), { recursive: true } )
			fs.writeFileSync( file, contents )
			return file
		}
		write( app, 'package.json', JSON.stringify( { gea: { id: 'staged-test', embeddedAssets: { compileTimeOnly: [ 'large/' ] } } } ) )
		const bigSource = write( app, 'large/model.glb', 'large model bytes' )
		write( app, 'small/model.glb', 'small model bytes' )
		// The compile-time-only file is staged as a link where the platform
		// allows one, else as a copy (Windows without symlink rights).
		const bigStaged = path.join( staged, 'large', 'model.glb' )
		fs.mkdirSync( path.dirname( bigStaged ), { recursive: true } )
		try {
			fs.symlinkSync( bigSource, bigStaged )
		} catch {
			fs.copyFileSync( bigSource, bigStaged )
		}
		const smallStaged = write( staged, 'small/model.glb', 'small model bytes' )
		const graph = path.join( fixture, 'build', 'gea-module-graph.json' )
		const entry = ( file: string ): { source: string; url: string } => ( { source: file, url: describeStaticAsset( file ).url } )
		fs.writeFileSync( graph, JSON.stringify( { assets: [ entry( bigStaged ), entry( smallStaged ) ] } ) )
		const outCpp = path.join( fixture, 'build', 'assets.cpp' )
		const run = (): void => {
			execFileSync( process.execPath, [ generator, '--app-dir', app, '--out-cpp', outCpp, '--module-graph', graph, '--staged-app-dir', staged ], { stdio: 'pipe' } )
		}

		run()
		const cpp = fs.readFileSync( outCpp, 'utf8' )
		// The small asset is embedded under its app-relative name.
		assert.match( cpp, /gea_asset_small_model_glb\[\] = \{/ )
		assert.match( cpp, new RegExp( escapeRegExp( describeStaticAsset( smallStaged ).url ) ) )
		// The compile-time-only asset is not embedded, under any name.
		assert.doesNotMatch( cpp, /gea_asset_large_model_glb|sha256_[0-9a-f]+_model_glb/ )
		// Its path and URL report the setting instead of a silent miss.
		assert.match( cpp, /#include <cstdio>/ )
		assert.match( cpp, /std::strcmp\(path, "large\/model.glb"\)/ )
		assert.match( cpp, new RegExp( escapeRegExp( describeStaticAsset( bigSource ).url ) ) )
		assert.match( cpp, /gea: asset %s is not embedded in this build \(package\.json gea\.embeddedAssets\.compileTimeOnly\)/ )

		// Unchanged output leaves the file alone.
		const before = fs.statSync( outCpp ).mtimeMs
		run()
		assert.equal( fs.statSync( outCpp ).mtimeMs, before )
	} finally {
		fs.rmSync( fixture, { recursive: true, force: true } )
	}
} )

// The C++ is streamed: its byte arrays keep the one-string layout.
test( 'streamed byte arrays keep the initializer layout', () => {
	const fixture = fs.mkdtempSync( path.join( os.tmpdir(), 'gea-assets-stream-' ) )
	try {
		const app = path.join( fixture, 'app' )
		fs.mkdirSync( path.join( app, 'public' ), { recursive: true } )
		fs.writeFileSync( path.join( app, 'package.json' ), JSON.stringify( { gea: { id: 'stream-test' } } ) )
		// Larger than one streamed block (64 KiB) and not a multiple of 16.
		const bytes = Buffer.alloc( ( 1 << 16 ) * 2 + 21 )
		for ( let i = 0; i < bytes.length; i ++ ) bytes[ i ] = ( i * 7 ) & 255
		fs.writeFileSync( path.join( app, 'public', 'data.png' ), bytes )
		const outCpp = path.join( fixture, 'assets.cpp' )
		execFileSync( process.execPath, [ generator, '--app-dir', app, '--out-cpp', outCpp ], { stdio: 'pipe' } )
		const cpp = fs.readFileSync( outCpp, 'utf8' )
		const after = cpp.split( 'gea_asset_data_png[] = {\n' )[ 1 ]
		assert.ok( after !== undefined, 'the asset array is emitted' )
		const body = after.split( '\n};' )[ 0 ] ?? ''
		const lines = body.split( '\n' )
		assert.equal( lines.length, Math.ceil( bytes.length / 16 ) )
		const values = lines.flatMap( ( line ) => line.trim().replace( /,$/, '' ).split( ', ' ).map( Number ) )
		assert.deepEqual( values, [ ...bytes ] )
		const last = lines[ lines.length - 1 ] ?? ''
		assert.ok( lines.slice( 0, - 1 ).every( ( line ) => line.endsWith( ',' ) ) && ! last.endsWith( ',' ) )
	} finally {
		fs.rmSync( fixture, { recursive: true, force: true } )
	}
} )
