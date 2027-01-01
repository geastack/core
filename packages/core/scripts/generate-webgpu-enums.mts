#!/usr/bin/env node
// Regenerates Core WebGPU enums from the `webgpu.h` in vendor/.
//
// The facade speaks the WebGPU specification's string enums ('rgba8unorm',
// 'triangle-list') because that is what a program written for the web already
// says, and the host speaks `webgpu.h`'s numbers because that is what crosses
// the boundary for free. The tables between them are mechanical, so they are
// derived from the header rather than transcribed: a hand-written table of a
// hundred texture formats is a hundred chances to be silently wrong about one.
//
//   node scripts/generate-webgpu-enums.mts [path/to/webgpu.h]
//
// Run it after changing the vendored implementation, and commit the result.

import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..')
const headerPath = process.argv[2] ?? path.join(process.env.GEA_WEBGPU_DIR || path.join(process.cwd(), 'vendor/wgpu-native'), 'include/webgpu/webgpu.h')
if (!fs.existsSync(headerPath)) {
  process.stderr.write(`generate-enums: no header at ${headerPath}\nRun scripts/fetch-wgpu.mts first, or pass a path.\n`)
  process.exit(1)
}
const header = fs.readFileSync(headerPath, 'utf8')

// `Undefined`, `BindingNotUsed` and `Force32` are the C API's own sentinels,
// not values the specification names; the facade expresses those as an absent
// field, so they never need a string.
const SENTINELS = new Set(['Undefined', 'Force32', 'BindingNotUsed'])

function readEnum(name: string): Array<readonly [string, number]> {
  const match = header.match(new RegExp(`typedef enum ${name} \\{([\\s\\S]*?)\\} ${name}`))
  if (!match) throw new Error(`generate-enums: ${name} is not in this header`)
  const entries: Array<readonly [string, number]> = []
  for (const line of match[1].split('\n')) {
    const entry = line.match(/^\s*([A-Za-z0-9_]+)_([A-Za-z0-9]+)\s*=\s*(0x[0-9A-Fa-f]+|\d+)/)
    if (entry && !SENTINELS.has(entry[2])) entries.push([entry[2], Number(entry[3])])
  }
  return entries
}

// PascalCase to the specification's kebab-case: 'OneMinusSrcAlpha' is
// 'one-minus-src-alpha', 'LessEqual' is 'less-equal'.
function kebab(name: string): string {
  return name
    .replace(/([a-z0-9])([A-Z])/g, '$1-$2')
    .replace(/([A-Z]+)([A-Z][a-z])/g, '$1-$2')
    .toLowerCase()
}

// The view dimensions are the one family the rule above cannot reach: the
// specification writes '2d-array', not '2-d-array'.
const DIMENSIONS: Readonly<Record<string, string>> = { '1D': '1d', '2D': '2d', '2DArray': '2d-array', '3D': '3d', Cube: 'cube', CubeArray: 'cube-array' }

// Texture formats are mostly one lowercase word ('rgba8unorm'), with hyphens
// only where the specification puts them: after a compression family, before a
// trailing 'srgb', and before a trailing 'stencil8'.
function textureFormat(name: string): string {
  let text = name
  const compressed =
    text.replace(/^BC(\d)(H?)(RGBA|RGB|RG|R)/, (_: string, digit: string, half: string, channels: string) => `bc${digit}${half}-${channels.toLowerCase()}-`) ??
    text
  text = compressed !== text ? compressed : text
  text = text.replace(/^ETC2/, 'etc2-').replace(/^EAC/, 'eac-').replace(/^ASTC(\d+x\d+)/, (_: string, block: string) => `astc-${block}-`)
  text = text.toLowerCase()
  text = text.replace(/([a-z0-9])srgb$/, '$1-srgb')
  text = text.replace(/(.+?)stencil8$/, '$1-stencil8')
  return text
}

// Vertex formats are their names lowercased, apart from the one that names a
// channel order at the end.
function vertexFormat(name: string): string {
  return name.replace(/BGRA$/, '-bgra').toLowerCase()
}

// One generated table: its export name, the C enum it is read from, and how a
// C enumerator becomes the specification's string.
type EnumTable = readonly [tableName: string, enumName: string, toSpec: (name: string) => string]

const TABLES: readonly EnumTable[] = [
  ['textureFormats', 'WGPUTextureFormat', textureFormat],
  ['vertexFormats', 'WGPUVertexFormat', vertexFormat],
  ['primitiveTopologies', 'WGPUPrimitiveTopology', kebab],
  ['indexFormats', 'WGPUIndexFormat', kebab],
  ['frontFaces', 'WGPUFrontFace', kebab],
  ['cullModes', 'WGPUCullMode', kebab],
  ['compareFunctions', 'WGPUCompareFunction', kebab],
  ['stencilOperations', 'WGPUStencilOperation', kebab],
  ['blendFactors', 'WGPUBlendFactor', kebab],
  ['blendOperations', 'WGPUBlendOperation', kebab],
  ['loadOps', 'WGPULoadOp', kebab],
  ['storeOps', 'WGPUStoreOp', kebab],
  ['addressModes', 'WGPUAddressMode', kebab],
  ['filterModes', 'WGPUFilterMode', kebab],
  ['mipmapFilterModes', 'WGPUMipmapFilterMode', kebab],
  ['vertexStepModes', 'WGPUVertexStepMode', kebab],
  ['textureDimensions', 'WGPUTextureDimension', (name) => DIMENSIONS[name] ?? kebab(name)],
  ['textureViewDimensions', 'WGPUTextureViewDimension', (name) => DIMENSIONS[name] ?? kebab(name)],
  ['textureAspects', 'WGPUTextureAspect', kebab],
  ['bufferBindingTypes', 'WGPUBufferBindingType', kebab],
  ['samplerBindingTypes', 'WGPUSamplerBindingType', kebab],
  ['textureSampleTypes', 'WGPUTextureSampleType', kebab],
  ['storageTextureAccesses', 'WGPUStorageTextureAccess', kebab],
  ['compositeAlphaModes', 'WGPUCompositeAlphaMode', kebab],
  ['presentModes', 'WGPUPresentMode', kebab],
  ['powerPreferences', 'WGPUPowerPreference', kebab],
  ['backendTypes', 'WGPUBackendType', kebab],
  ['adapterTypes', 'WGPUAdapterType', kebab],
  ['featureNames', 'WGPUFeatureName', kebab],
]

const lines: string[] = [
  '// SPDX-License-Identifier: Apache-2.0',
  '// GENERATED by scripts/generate-webgpu-enums.mts from webgpu.h. Do not edit.',
  '//',
  "// The WebGPU specification's string enums, and the numbers `webgpu.h` gives",
  '// them. A program says the string the way it would in a browser; the facade',
  '// looks it up once and the number is what crosses the host boundary.',
  '',
]

for (const [tableName, enumName, toSpec] of TABLES) {
  const entries = readEnum(enumName)
  const seen = new Map<string, string>()
  for (const [name, value] of entries) {
    const spec = toSpec(name)
    if (seen.has(spec)) throw new Error(`generate-enums: ${enumName} maps ${seen.get(spec)} and ${name} to the same name '${spec}'`)
    seen.set(spec, name)
  }
  lines.push(`export const ${tableName}: Record<string, number> = {`)
  for (const [name, value] of entries) lines.push(`  '${toSpec(name)}': ${value},`)
  lines.push('}')
  lines.push('')
}

// The limit names, in the order the host indexes them (see limitByIndex in
// webgpu_host.cpp). The two files are checked against each other by
// test/enums.test.mts.
const limitNames: readonly string[] = [
  'maxTextureDimension1D',
  'maxTextureDimension2D',
  'maxTextureDimension3D',
  'maxTextureArrayLayers',
  'maxBindGroups',
  'maxBindGroupsPlusVertexBuffers',
  'maxBindingsPerBindGroup',
  'maxDynamicUniformBuffersPerPipelineLayout',
  'maxDynamicStorageBuffersPerPipelineLayout',
  'maxSampledTexturesPerShaderStage',
  'maxSamplersPerShaderStage',
  'maxStorageBuffersPerShaderStage',
  'maxStorageTexturesPerShaderStage',
  'maxUniformBuffersPerShaderStage',
  'maxUniformBufferBindingSize',
  'maxStorageBufferBindingSize',
  'minUniformBufferOffsetAlignment',
  'minStorageBufferOffsetAlignment',
  'maxVertexBuffers',
  'maxBufferSize',
  'maxVertexAttributes',
  'maxVertexBufferArrayStride',
  'maxInterStageShaderVariables',
  'maxColorAttachments',
  'maxColorAttachmentBytesPerSample',
  'maxComputeWorkgroupStorageSize',
  'maxComputeInvocationsPerWorkgroup',
  'maxComputeWorkgroupSizeX',
  'maxComputeWorkgroupSizeY',
  'maxComputeWorkgroupSizeZ',
  'maxComputeWorkgroupsPerDimension',
]
lines.push('export const limitNames: readonly string[] = [')
for (const name of limitNames) lines.push(`  '${name}',`)
lines.push(']')
lines.push('')

const output = path.join(root, 'runtime/webgpu/enums.ts')
fs.writeFileSync(output, lines.join('\n'))
process.stdout.write(`generate-enums: wrote ${path.relative(root, output)} from ${path.relative(root, headerPath)}\n`)
for (const [tableName, enumName] of TABLES) process.stdout.write(`  ${tableName}: ${readEnum(enumName).length}\n`)
