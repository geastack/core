// SPDX-License-Identifier: Apache-2.0
// The geatsc plugin for @geastack/core/runtime/webgpu.
//
// It tells the compiler two things. First, that the ambient names
// runtime/webgpu/gea-native-types.d.ts declares are host functions and which C function
// each one is, so a call in the facade lowers to a direct call rather than to
// a dynamic lookup. Second, what to include so that call compiles: the plugin
// writes the package's own native header into the build's generated directory
// and every preamble includes it from there, which is why an app needs no
// include path for this package.
//
// The two upload entry points are declared as templates rather than plain
// functions. `queue.writeBuffer(buffer, 0, positions)` hands over a
// Float32Array the program owns; a plain `extern "C"` taking a vector would
// copy it through boxed doubles first. Registered in `hostNativeArrayFunctions`
// and declared over the carrier, the array's own storage reaches the driver.

import ts from 'typescript'
import fs from 'node:fs'
import path from 'node:path'
import { fileURLToPath } from 'node:url'

import { inertPluginInstance } from '@geastack/compiler/plugin'
import type { CompilerPlugin, PluginCapabilities, PluginInstance, PluginOptions } from '@geastack/compiler/plugin'

const packageRoot = path.dirname(fileURLToPath(import.meta.url))

export const hostHeader = 'gea/webgpu/webgpu_host.h'
export const uploadsHeader = 'gea/webgpu/webgpu_uploads.h'

// tsName -> C name. The C names are ../runtime/webgpu/webgpu_host.h's, and the test
// checks that every one of them is declared there and that every ambient
// declaration in the .d.ts appears here.
export const hostFunctions: ReadonlyMap<string, string> = new Map<string, string>([
  ['webgpuAvailable', 'gea_webgpu_available'],
  ['webgpuCreateInstance', 'gea_webgpu_create_instance'],
  ['webgpuInstanceCreateSurface', 'gea_webgpu_instance_create_surface'],
  ['webgpuInstanceRequestAdapter', 'gea_webgpu_instance_request_adapter'],
  ['webgpuAdapterInfo', 'gea_webgpu_adapter_info'],
  ['webgpuAdapterHasFeature', 'gea_webgpu_adapter_has_feature'],
  ['webgpuAdapterLimit', 'gea_webgpu_adapter_limit'],
  ['webgpuDeviceDescBegin', 'gea_webgpu_device_desc_begin'],
  ['webgpuDeviceDescRequireFeature', 'gea_webgpu_device_desc_require_feature'],
  ['webgpuDeviceDescSetLimit', 'gea_webgpu_device_desc_set_limit'],
  ['webgpuAdapterRequestDevice', 'gea_webgpu_adapter_request_device'],
  ['webgpuDeviceGetQueue', 'gea_webgpu_device_get_queue'],
  ['webgpuDeviceHasFeature', 'gea_webgpu_device_has_feature'],
  ['webgpuDeviceLimit', 'gea_webgpu_device_limit'],
  ['webgpuTakeError', 'gea_webgpu_take_error'],
  ['webgpuDeviceTick', 'gea_webgpu_device_tick'],

  ['webgpuSurfacePreferredFormat', 'gea_webgpu_surface_preferred_format'],
  ['webgpuSurfaceConfigure', 'gea_webgpu_surface_configure'],
  ['webgpuSurfaceUnconfigure', 'gea_webgpu_surface_unconfigure'],
  ['webgpuSurfaceCurrentTexture', 'gea_webgpu_surface_current_texture'],
  ['webgpuSurfacePresent', 'gea_webgpu_surface_present'],

  ['webgpuDeviceCreateBuffer', 'gea_webgpu_device_create_buffer'],
  ['webgpuBufferDestroy', 'gea_webgpu_buffer_destroy'],
  ['webgpuBufferSize', 'gea_webgpu_buffer_size'],
  ['webgpuBufferUsage', 'gea_webgpu_buffer_usage'],
  ['webgpuQueueWriteBuffer', 'gea_webgpu_queue_write_buffer'],
  ['webgpuQueueWriteTexture', 'gea_webgpu_queue_write_texture'],
  ['webgpuBufferMapSync', 'gea_webgpu_buffer_map_sync'],
  ['webgpuBufferMappedRead', 'gea_webgpu_buffer_mapped_read'],
  ['webgpuBufferMappedWrite', 'gea_webgpu_buffer_mapped_write'],
  ['webgpuBufferUnmap', 'gea_webgpu_buffer_unmap'],

  ['webgpuDeviceCreateTexture', 'gea_webgpu_device_create_texture'],
  ['webgpuTextureDestroy', 'gea_webgpu_texture_destroy'],
  ['webgpuTextureWidth', 'gea_webgpu_texture_width'],
  ['webgpuTextureHeight', 'gea_webgpu_texture_height'],
  ['webgpuTextureDepthOrArrayLayers', 'gea_webgpu_texture_depth_or_array_layers'],
  ['webgpuTextureFormat', 'gea_webgpu_texture_format'],
  ['webgpuTextureMipLevelCount', 'gea_webgpu_texture_mip_level_count'],
  ['webgpuTextureSampleCount', 'gea_webgpu_texture_sample_count'],
  ['webgpuTextureCreateView', 'gea_webgpu_texture_create_view'],
  ['webgpuDeviceCreateSampler', 'gea_webgpu_device_create_sampler'],

  ['webgpuDeviceCreateShaderModule', 'gea_webgpu_device_create_shader_module'],
  ['webgpuShaderModuleMessages', 'gea_webgpu_shader_module_messages'],

  ['webgpuBglBegin', 'gea_webgpu_bgl_begin'],
  ['webgpuBglBuffer', 'gea_webgpu_bgl_buffer'],
  ['webgpuBglSampler', 'gea_webgpu_bgl_sampler'],
  ['webgpuBglTexture', 'gea_webgpu_bgl_texture'],
  ['webgpuBglStorageTexture', 'gea_webgpu_bgl_storage_texture'],
  ['webgpuDeviceCreateBindGroupLayout', 'gea_webgpu_device_create_bind_group_layout'],

  ['webgpuBgBegin', 'gea_webgpu_bg_begin'],
  ['webgpuBgBuffer', 'gea_webgpu_bg_buffer'],
  ['webgpuBgSampler', 'gea_webgpu_bg_sampler'],
  ['webgpuBgTextureView', 'gea_webgpu_bg_texture_view'],
  ['webgpuDeviceCreateBindGroup', 'gea_webgpu_device_create_bind_group'],

  ['webgpuPlBegin', 'gea_webgpu_pl_begin'],
  ['webgpuPlAdd', 'gea_webgpu_pl_add'],
  ['webgpuDeviceCreatePipelineLayout', 'gea_webgpu_device_create_pipeline_layout'],

  ['webgpuRplBegin', 'gea_webgpu_rpl_begin'],
  ['webgpuRplVertex', 'gea_webgpu_rpl_vertex'],
  ['webgpuRplVertexBuffer', 'gea_webgpu_rpl_vertex_buffer'],
  ['webgpuRplVertexAttribute', 'gea_webgpu_rpl_vertex_attribute'],
  ['webgpuRplPrimitive', 'gea_webgpu_rpl_primitive'],
  ['webgpuRplDepthStencil', 'gea_webgpu_rpl_depth_stencil'],
  ['webgpuRplStencilFace', 'gea_webgpu_rpl_stencil_face'],
  ['webgpuRplMultisample', 'gea_webgpu_rpl_multisample'],
  ['webgpuRplFragment', 'gea_webgpu_rpl_fragment'],
  ['webgpuRplColorTarget', 'gea_webgpu_rpl_color_target'],
  ['webgpuRplConstant', 'gea_webgpu_rpl_constant'],
  ['webgpuDeviceCreateRenderPipeline', 'gea_webgpu_device_create_render_pipeline'],
  ['webgpuRenderPipelineBindGroupLayout', 'gea_webgpu_render_pipeline_bind_group_layout'],

  ['webgpuCplBegin', 'gea_webgpu_cpl_begin'],
  ['webgpuCplCompute', 'gea_webgpu_cpl_compute'],
  ['webgpuCplConstant', 'gea_webgpu_cpl_constant'],
  ['webgpuDeviceCreateComputePipeline', 'gea_webgpu_device_create_compute_pipeline'],
  ['webgpuComputePipelineBindGroupLayout', 'gea_webgpu_compute_pipeline_bind_group_layout'],

  ['webgpuDeviceCreateCommandEncoder', 'gea_webgpu_device_create_command_encoder'],
  ['webgpuPassBegin', 'gea_webgpu_pass_begin'],
  ['webgpuPassColorAttachment', 'gea_webgpu_pass_color_attachment'],
  ['webgpuPassDepthAttachment', 'gea_webgpu_pass_depth_attachment'],
  ['webgpuEncoderBeginRenderPass', 'gea_webgpu_encoder_begin_render_pass'],
  ['webgpuEncoderBeginComputePass', 'gea_webgpu_encoder_begin_compute_pass'],
  ['webgpuEncoderCopyBufferToBuffer', 'gea_webgpu_encoder_copy_buffer_to_buffer'],
  ['webgpuEncoderCopyBufferToTexture', 'gea_webgpu_encoder_copy_buffer_to_texture'],
  ['webgpuEncoderCopyTextureToBuffer', 'gea_webgpu_encoder_copy_texture_to_buffer'],
  ['webgpuEncoderFinish', 'gea_webgpu_encoder_finish'],

  ['webgpuRenderPassSetPipeline', 'gea_webgpu_render_pass_set_pipeline'],
  ['webgpuRenderPassSetBindGroup', 'gea_webgpu_render_pass_set_bind_group'],
  ['webgpuRenderPassSetVertexBuffer', 'gea_webgpu_render_pass_set_vertex_buffer'],
  ['webgpuRenderPassSetIndexBuffer', 'gea_webgpu_render_pass_set_index_buffer'],
  ['webgpuRenderPassDraw', 'gea_webgpu_render_pass_draw'],
  ['webgpuRenderPassDrawIndexed', 'gea_webgpu_render_pass_draw_indexed'],
  ['webgpuRenderPassSetViewport', 'gea_webgpu_render_pass_set_viewport'],
  ['webgpuRenderPassSetScissorRect', 'gea_webgpu_render_pass_set_scissor_rect'],
  ['webgpuRenderPassSetBlendConstant', 'gea_webgpu_render_pass_set_blend_constant'],
  ['webgpuRenderPassSetStencilReference', 'gea_webgpu_render_pass_set_stencil_reference'],
  ['webgpuRenderPassEnd', 'gea_webgpu_render_pass_end'],

  ['webgpuComputePassSetPipeline', 'gea_webgpu_compute_pass_set_pipeline'],
  ['webgpuComputePassSetBindGroup', 'gea_webgpu_compute_pass_set_bind_group'],
  ['webgpuComputePassDispatchWorkgroups', 'gea_webgpu_compute_pass_dispatch_workgroups'],
  ['webgpuComputePassEnd', 'gea_webgpu_compute_pass_end'],

  ['webgpuQueueSubmit', 'gea_webgpu_queue_submit'],
  ['webgpuQueueSubmitBatch', 'gea_webgpu_queue_submit_batch'],
  ['webgpuQueueWorkDone', 'gea_webgpu_queue_work_done'],

  ['webgpuRelease', 'gea_webgpu_release'],
])

// The two that take an array the program owns.
export const nativeArrayFunctions: ReadonlySet<string> = new Set<string>(['gea_webgpu_queue_write_buffer', 'gea_webgpu_queue_write_texture', 'gea_webgpu_queue_submit_batch'])

// The templates those two are. Each takes the carrier the compiler kept, picks
// the element type from the same code the host reads elsewhere, and hands the
// driver the array's own bytes.
const uploadsSource = `// SPDX-License-Identifier: Apache-2.0
// GENERATED by @geastack/core/runtime/webgpu's geatsc plugin. Do not edit.
#pragma once

#include "${hostHeader}"
#include "gea_runtime.h"

#include <cstddef>
#include <cstdint>

namespace gea::webgpu::detail {

// The element kinds runtime/webgpu/nativeWebGPU.ts sends, and the C++ type each one is.
template <typename Body>
inline void withElementType(int kind, Body &&body) {
  if (kind == 2) body.template operator()<std::uint16_t>();
  else if (kind == 3) body.template operator()<std::uint32_t>();
  else if (kind == 4) body.template operator()<std::uint8_t>();
  else if (kind == 5) body.template operator()<std::int8_t>();
  else if (kind == 6) body.template operator()<std::int16_t>();
  else if (kind == 7) body.template operator()<std::int32_t>();
  else if (kind == 8) body.template operator()<double>();
  else body.template operator()<float>();
}

}  // namespace gea::webgpu::detail

template <typename Source>
inline bool gea_webgpu_queue_submit_batch(double queue, const Source &values) {
  const gea::detail::HostNumericArgument<double> data(values);
  const auto view = data.span();
  return gea_webgpu_queue_submit_batch_bytes(queue, view.data(), view.size());
}

template <typename Source>
inline void gea_webgpu_queue_write_buffer(double queue, double buffer, double bufferOffset, double typeCode, const Source &values) {
  const auto upload = [&]<typename Element>() {
    const gea::detail::HostNumericArgument<Element> data(values);
    const auto view = data.span();
    gea_webgpu_queue_write_buffer_bytes(queue, buffer, bufferOffset, view.size() ? view.data() : nullptr,
                                        static_cast<double>(view.size() * sizeof(Element)));
  };
  gea::webgpu::detail::withElementType(static_cast<int>(typeCode), upload);
}

template <typename Source>
inline void gea_webgpu_queue_write_texture(double queue, double texture, double mipLevel, double originX, double originY, double originZ, double aspect,
                                           double bytesPerRow, double rowsPerImage, double width, double height, double depthOrArrayLayers, double typeCode,
                                           const Source &values) {
  const auto upload = [&]<typename Element>() {
    const gea::detail::HostNumericArgument<Element> data(values);
    const auto view = data.span();
    gea_webgpu_queue_write_texture_bytes(queue, texture, mipLevel, originX, originY, originZ, aspect, bytesPerRow, rowsPerImage, width, height,
                                         depthOrArrayLayers, view.size() ? view.data() : nullptr, static_cast<double>(view.size() * sizeof(Element)));
  };
  gea::webgpu::detail::withElementType(static_cast<int>(typeCode), upload);
}
`

function preambleFor(cppName: string): readonly string[] {
  return nativeArrayFunctions.has(cppName) ? [`#include "${uploadsHeader}"`] : [`#include "${hostHeader}"`]
}

export const hostPreambles: ReadonlyMap<string, readonly string[]> = new Map(
  [...hostFunctions.values()].map((cppName): readonly [string, readonly string[]] => [cppName, preambleFor(cppName)]),
)

function write(file: string, contents: string): void {
  if (fs.existsSync(file) && fs.readFileSync(file, 'utf8') === contents) return
  fs.mkdirSync(path.dirname(file), { recursive: true })
  fs.writeFileSync(file, contents)
}

/**
 * Puts the package's native header where the generated units include it from,
 * next to the templates the upload entry points need. Copying rather than
 * pointing at the package keeps the generated tree self-contained: it compiles
 * with no include path beyond its own directory, which is the one thing every
 * target's build already has.
 */
export function writeWebGPUArtifacts(outDir: string): void {
  write(path.join(outDir, hostHeader), fs.readFileSync(path.join(packageRoot, '../runtime/webgpu/webgpu_host.h'), 'utf8'))
  write(path.join(outDir, uploadsHeader), uploadsSource)
}

// The capabilities this plugin contributes. The fields the compiler's model
// leaves optional are always filled here, so a client that merges them (the
// three.js desktop plugin does) reads them without a presence check.
export interface WebGPUPluginCapabilities extends PluginCapabilities {
  readonly hostFunctions: ReadonlyMap<string, string>
  readonly hostPreambles: ReadonlyMap<string, readonly string[]>
  readonly hostNativeArrayFunctions: ReadonlySet<string>
  readonly declarationModules: ReadonlySet<string>
}

export interface WebGPUPluginInstance extends PluginInstance {
  readonly capabilities: WebGPUPluginCapabilities
  readonly writeArtifacts: (outDir: string) => void
}

export interface WebGPUPlugin extends CompilerPlugin {
  readonly instantiate: (options?: PluginOptions) => WebGPUPluginInstance
}

// The default export: the factory the CLI calls, carrying the plugin's own
// name and instantiate for clients that use it as the plugin directly.
export interface WebGPUPluginFactory extends WebGPUPlugin {
  (): WebGPUPlugin
}

// The module specifiers whose declarations this package's native headers back.
export const declarationModules: ReadonlySet<string> = new Set<string>(['@geastack/core/runtime/webgpu', '@geastack/core/runtime/webgpu/*'])

export const webgpuPlugin: WebGPUPlugin = {
  name: 'native-webgpu',
  instantiate(): WebGPUPluginInstance {
    let enabled = false
    return {
      ...inertPluginInstance,
      transformSource: ({ fileName, text }) => {
        const result = lowerNavigatorGPU(fileName, text)
        if (result !== null) enabled = true
        return result
      },
      writeArtifacts: (outDir) => {
        const marker = path.join(outDir, 'gea/webgpu/enabled')
        if (enabled) {
          writeWebGPUArtifacts(outDir)
          fs.writeFileSync(marker, '1')
        } else fs.rmSync(marker, { force: true })
      },
      capabilities: {
        ...inertPluginInstance.capabilities,
        hostFunctions,
        hostPreambles,
        hostNativeArrayFunctions: nativeArrayFunctions,
        declarationModules,
      },
    }
  },
}

// The CLI loads a factory. Existing build clients also call default.instantiate().
function createWebGPUPlugin(): WebGPUPlugin { return webgpuPlugin }
Object.defineProperty(createWebGPUPlugin, 'name', { value: webgpuPlugin.name })
createWebGPUPlugin.instantiate = webgpuPlugin.instantiate
const factory: WebGPUPluginFactory = createWebGPUPlugin
export default factory

// Bind only the global navigator. Local variables, imports and parameters
// named navigator keep their ordinary lexical semantics.
export function lowerNavigatorGPU(fileName: string, text: string): string | null {
  if (!text.includes('navigator') || !text.includes('gpu') || fileName.endsWith('.d.ts')) return null
  const source = ts.createSourceFile(fileName, text, ts.ScriptTarget.Latest, true)
  const options = { noResolve: true, noLib: true }
  const host = ts.createCompilerHost(options)
  host.getSourceFile = name => name === fileName ? source : undefined
  const checker = ts.createProgram([fileName], options, host).getTypeChecker()
  let alias = '__geaNavigatorGPU'
  while (text.includes(alias)) alias += '_'
  const ranges: [number, number][] = []
  function visit(node: ts.Node): void {
    if ((ts.isPropertyAccessExpression(node) && node.name.text === 'gpu') ||
        (ts.isElementAccessExpression(node) && ts.isStringLiteral(node.argumentExpression) && node.argumentExpression.text === 'gpu')) {
      const owner = node.expression
      if (ts.isIdentifier(owner) && owner.text === 'navigator') {
        const declarations = checker.getSymbolAtLocation(owner)?.declarations ?? []
        if (declarations.every(d => ts.isVariableDeclaration(d) && ts.isVariableStatement(d.parent.parent) &&
            d.parent.parent.modifiers?.some(m => m.kind === ts.SyntaxKind.DeclareKeyword))) {
          ranges.push([node.getStart(source), node.end])
          return
        }
      }
    }
    ts.forEachChild(node, visit)
  }
  visit(source)
  if (!ranges.length) return null
  for (const [start, end] of ranges.reverse()) text = text.slice(0, start) + alias + text.slice(end)
  const modulePath = path.resolve(packageRoot, '../runtime/webgpu/nativeWebGPU').replaceAll('\\', '/')
  return text + '\nimport { gpu as ' + alias + ' } from ' + JSON.stringify(modulePath) + '\n'
}
