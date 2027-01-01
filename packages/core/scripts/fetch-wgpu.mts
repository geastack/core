#!/usr/bin/env node
// Downloads a prebuilt WebGPU implementation into vendor/.
//
// Set GEA_WEBGPU_DIR to the target SDK directory before running this script.
// node scripts/fetch-wgpu.mts [--version v29.0.1.1] [--platform windows-x86_64-msvc]

import { createWriteStream } from 'node:fs'
import fs from 'node:fs'
import os from 'node:os'
import path from 'node:path'
import { pipeline } from 'node:stream/promises'
import { spawnSync, type SpawnSyncReturns } from 'node:child_process'

const root = process.cwd()

function option(name: string, fallback: string): string {
  const index = process.argv.indexOf(`--${name}`)
  return index >= 0 && index + 1 < process.argv.length ? process.argv[index + 1] : fallback
}

const version = option('version', 'v29.0.1.1')

function defaultPlatform(): string {
  const architecture = process.arch === 'arm64' ? 'aarch64' : process.arch === 'ia32' ? 'i686' : 'x86_64'
  if (process.platform === 'win32') return `windows-${architecture}-msvc`
  if (process.platform === 'darwin') return `macos-${architecture}`
  return `linux-${architecture}`
}

const platform = option('platform', defaultPlatform())
const archive = `wgpu-${platform}-release.zip`
const url = `https://github.com/gfx-rs/wgpu-native/releases/download/${version}/${archive}`
const destination = path.resolve(process.env.GEA_WEBGPU_DIR || path.join(root, 'vendor/wgpu-native'))

if (fs.existsSync(path.join(destination, 'include/webgpu/webgpu.h')) && !process.argv.includes('--force')) {
  process.stdout.write(`fetch-wgpu: ${destination} is already present (--force to replace it)\n`)
  process.exit(0)
}

const temporary = fs.mkdtempSync(path.join(os.tmpdir(), 'gea-wgpu-'))
const archivePath = path.join(temporary, archive)

process.stdout.write(`fetch-wgpu: downloading ${url}\n`)
const response = await fetch(url)
// A successful response always has a body; the check is what lets the type say so.
if (!response.ok || response.body === null) {
  process.stderr.write(`fetch-wgpu: ${response.status} ${response.statusText} for ${url}\n`)
  process.exit(1)
}
await pipeline(response.body, createWriteStream(archivePath))

// `tar` reads zip archives on Windows 10+ and on macOS; Linux runners have
// unzip, and a minimal image without it still has python3's zipfile. Either way
// this is one call to a tool that is already there, which beats depending on a
// package to unpack one file.
const unpackers: ReadonlyArray<readonly [command: string, args: readonly string[]]> =
  process.platform === 'linux'
    ? [
        ['unzip', ['-q', '-o', archivePath, '-d', temporary]],
        ['python3', ['-m', 'zipfile', '-e', archivePath, temporary]],
      ]
    : [['tar', ['-xf', archivePath, '-C', temporary]]]
let unpack: SpawnSyncReturns<string> | null = null
for (const [command, args] of unpackers) {
  unpack = spawnSync(command, args, { encoding: 'utf8' })
  if (unpack.status === 0) break
}
if (unpack?.status !== 0) {
  process.stderr.write(
    `fetch-wgpu: could not unpack ${archivePath} with ${unpackers.map(([command]) => command).join(' or ')}: ${unpack?.error?.message ?? unpack?.stderr}\n`,
  )
  process.exit(1)
}

fs.rmSync(destination, { recursive: true, force: true })
fs.mkdirSync(path.dirname(destination), { recursive: true })
for (const name of ['include', 'lib']) {
  const from = path.join(temporary, name)
  if (!fs.existsSync(from)) {
    process.stderr.write(`fetch-wgpu: the archive has no ${name}/\n`)
    process.exit(1)
  }
  fs.cpSync(from, path.join(destination, name), { recursive: true })
}
fs.rmSync(temporary, { recursive: true, force: true })

process.stdout.write(`fetch-wgpu: wgpu-native ${version} (${platform}) is in ${destination}\n`)
