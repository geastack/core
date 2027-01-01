// SPDX-License-Identifier: Apache-2.0
//
// The native WebGPU host: the flat C entry points the
// TypeScript WebGPU facade calls, implemented over the standard `webgpu.h`
// C API. Any conforming implementation works; the package is tested against
// wgpu-native and Dawn, which both ship that header.
//
// Shape of the contract, and why it looks like this:
//
//   * Every parameter is a `double` or a `std::string`, and every result is a
//     `double`, `bool` or `std::string`. That is the whole set of value kinds
//     geatsc passes across a host boundary without boxing, so a call from the
//     facade lowers to a plain C call with no allocation.
//
//   * WebGPU objects live in a generation-checked handle table and are `double`s in
//     the program. 0 is null. `gea_webgpu_release` takes any of them.
//
//   * WebGPU is a descriptor API: `device.createRenderPipeline({...})` takes a
//     tree of records. Handing that tree across the boundary would mean boxing
//     every field, so a descriptor is instead STAGED — `..._begin()`, then one
//     call per field or array element, then the `create` call that consumes
//     the staged state. The staging areas are single-threaded and are reset by
//     their `_begin`, so an abandoned descriptor costs nothing and cannot leak
//     into the next one.
//
//   * The asynchronous entry points (`requestAdapter`, `requestDevice`,
//     `mapAsync`, `onSubmittedWorkDone`) block here and the facade wraps the
//     result in an already-resolved promise. The WebGPU API is asynchronous
//     because a browser cannot block its main thread; a native frame loop can,
//     and the alternative is a callback that has to re-enter the program's
//     microtask queue from a driver thread.
//
// Sizes are element counts or bytes as the WebGPU spec defines them. Enum
// parameters are the numeric values of `webgpu.h`'s enums; the facade owns the
// spec's string names and the tables that map them (see enums.ts), so the
// mapping is checked in TypeScript and costs nothing at runtime.

#pragma once

#include <cstddef>
#include <string>

extern "C" {

// --- instance, adapter, device ------------------------------------------------------

// Whether a WebGPU implementation is present and usable in this process.
bool gea_webgpu_available();

// Creates the instance every other object descends from. One per process is
// the norm; a second is legal and independent.
double gea_webgpu_create_instance();

// A surface for a native window handle: an HWND on Windows, a CAMetalLayer on
// Apple platforms, an ANativeWindow on Android. The facade gets the handle
// from the platform view (`WinView.handle` on the Windows target).
double gea_webgpu_instance_create_surface(double instance, double windowHandle);

// Blocks until the adapter request completes. `surface` may be 0; when it is
// not, the adapter is required to be able to present to it. Returns 0 when no
// adapter matches.
double gea_webgpu_instance_request_adapter(double instance, double surface, double powerPreference, double forceFallbackAdapter);

// "vendor|architecture|device|description|backendType|adapterType|vendorID|deviceID",
// the fields of WGPUAdapterInfo in that order.
std::string gea_webgpu_adapter_info(double adapter);
bool gea_webgpu_adapter_has_feature(double adapter, double feature);
// One limit by its index in the facade's limit table (enums.ts); -1 when
// the index is unknown to this build.
double gea_webgpu_adapter_limit(double adapter, double limitIndex);

// Staged device descriptor: required features and limits for the next
// `gea_webgpu_adapter_request_device`.
void gea_webgpu_device_desc_begin();
void gea_webgpu_device_desc_require_feature(double feature);
void gea_webgpu_device_desc_set_limit(double limitIndex, double value);
// Blocks. Returns 0 when the device could not be created; the reason is then
// available from `gea_webgpu_take_error`.
double gea_webgpu_adapter_request_device(double adapter, std::string label);

double gea_webgpu_device_get_queue(double device);
bool gea_webgpu_device_has_feature(double device, double feature);
double gea_webgpu_device_limit(double device, double limitIndex);
// Drains one queued message from the device's uncaptured-error callback and
// the loss callback, oldest first, or "" when there is none. The facade
// reports these the way a browser logs them.
std::string gea_webgpu_take_error();
// Lets the implementation run its own callbacks. Called once per frame.
void gea_webgpu_device_tick(double device);

// --- surface ------------------------------------------------------------------------

// The format the surface prefers, which is what a canvas configures with when
// the program does not name one. Zero indicates an unavailable format.
double gea_webgpu_surface_preferred_format(double surface, double adapter);
// Requires a supported device, nonzero dimensions and no current frame.
bool gea_webgpu_surface_configure(double surface, double device, double format, double usage, double width, double height, double alphaMode,
                                  double presentMode);
// Discards and releases any unpresented frame.
void gea_webgpu_surface_unconfigure(double surface);
// The texture to render this frame into, or 0 when the surface needs
// reconfiguring (a resize, a lost device). Acquisitions share one handle per
// frame. Release the handle after present, even when presentation fails.
double gea_webgpu_surface_current_texture(double surface);
bool gea_webgpu_surface_present(double surface);

// --- buffers ------------------------------------------------------------------------

double gea_webgpu_device_create_buffer(double device, double size, double usage, double mappedAtCreation, std::string label);
void gea_webgpu_buffer_destroy(double buffer);
double gea_webgpu_buffer_size(double buffer);
double gea_webgpu_buffer_usage(double buffer);

// The byte-level half of the queue writes. The facade's typed-array entry
// points are templates over the program's array carriers (see the plugin's
// preamble) and land here with the bytes they own.
void gea_webgpu_queue_write_buffer_bytes(double queue, double buffer, double bufferOffset, const void *bytes, double byteLength);
void gea_webgpu_queue_write_texture_bytes(double queue, double texture, double mipLevel, double originX, double originY, double originZ, double aspect,
                                          double bytesPerRow, double rowsPerImage, double width, double height, double depthOrArrayLayers,
                                          const void *bytes, double byteLength);

// Maps for CPU access and blocks until the mapping is ready. The mapped range
// is then read and written one element at a time: WebGPU's `getMappedRange`
// hands out an ArrayBuffer that aliases driver memory, which has no meaning in
// a program whose arrays are owned values. Readback is normally a few numbers
// (a compute result, a picked id), and a whole-buffer copy is a texture copy.
bool gea_webgpu_buffer_map_sync(double buffer, double mode, double offset, double size);
double gea_webgpu_buffer_mapped_read(double buffer, double typeCode, double elementIndex);
void gea_webgpu_buffer_mapped_write(double buffer, double typeCode, double elementIndex, double value);
void gea_webgpu_buffer_unmap(double buffer);

// --- textures, views, samplers -------------------------------------------------------

double gea_webgpu_device_create_texture(double device, double format, double usage, double width, double height, double depthOrArrayLayers,
                                        double mipLevelCount, double sampleCount, double dimension, std::string label);
void gea_webgpu_texture_destroy(double texture);
double gea_webgpu_texture_width(double texture);
double gea_webgpu_texture_height(double texture);
double gea_webgpu_texture_depth_or_array_layers(double texture);
double gea_webgpu_texture_format(double texture);
double gea_webgpu_texture_mip_level_count(double texture);
double gea_webgpu_texture_sample_count(double texture);
double gea_webgpu_texture_create_view(double texture, double format, double dimension, double aspect, double baseMipLevel, double mipLevelCount,
                                      double baseArrayLayer, double arrayLayerCount, std::string label);

double gea_webgpu_device_create_sampler(double device, double addressModeU, double addressModeV, double addressModeW, double magFilter, double minFilter,
                                        double mipmapFilter, double lodMinClamp, double lodMaxClamp, double compare, double maxAnisotropy,
                                        std::string label);

// --- shader modules ------------------------------------------------------------------

double gea_webgpu_device_create_shader_module(double device, std::string code, std::string label);
// "type|lineNum|linePos|message" per message, newline separated, "" when the
// module compiled without a word from the driver.
std::string gea_webgpu_shader_module_messages(double module);

// --- bind group layouts ---------------------------------------------------------------

void gea_webgpu_bgl_begin();
void gea_webgpu_bgl_buffer(double binding, double visibility, double type, double hasDynamicOffset, double minBindingSize);
void gea_webgpu_bgl_sampler(double binding, double visibility, double type);
void gea_webgpu_bgl_texture(double binding, double visibility, double sampleType, double viewDimension, double multisampled);
void gea_webgpu_bgl_storage_texture(double binding, double visibility, double access, double format, double viewDimension);
double gea_webgpu_device_create_bind_group_layout(double device, std::string label);

// --- bind groups -----------------------------------------------------------------------

void gea_webgpu_bg_begin();
void gea_webgpu_bg_buffer(double binding, double buffer, double offset, double size);
void gea_webgpu_bg_sampler(double binding, double sampler);
void gea_webgpu_bg_texture_view(double binding, double view);
double gea_webgpu_device_create_bind_group(double device, double layout, std::string label);

// --- pipeline layouts --------------------------------------------------------------------

void gea_webgpu_pl_begin();
void gea_webgpu_pl_add(double bindGroupLayout);
double gea_webgpu_device_create_pipeline_layout(double device, std::string label);

// --- render pipelines ---------------------------------------------------------------------
//
// Staged in the order the descriptor reads: vertex state, then its buffers and
// each buffer's attributes, then primitive/depth/multisample, then the
// fragment state and its colour targets.

void gea_webgpu_rpl_begin();
void gea_webgpu_rpl_vertex(double module, std::string entryPoint);
void gea_webgpu_rpl_vertex_buffer(double arrayStride, double stepMode);
// Applies to the vertex buffer most recently added.
void gea_webgpu_rpl_vertex_attribute(double format, double offset, double shaderLocation);
void gea_webgpu_rpl_primitive(double topology, double stripIndexFormat, double frontFace, double cullMode, double unclippedDepth);
void gea_webgpu_rpl_depth_stencil(double format, double depthWriteEnabled, double depthCompare, double stencilReadMask, double stencilWriteMask,
                                  double depthBias, double depthBiasSlopeScale, double depthBiasClamp);
// `face` is 0 for the front face and 1 for the back.
void gea_webgpu_rpl_stencil_face(double face, double compare, double failOp, double depthFailOp, double passOp);
void gea_webgpu_rpl_multisample(double count, double mask, double alphaToCoverageEnabled);
void gea_webgpu_rpl_fragment(double module, std::string entryPoint);
void gea_webgpu_rpl_color_target(double format, double writeMask, double blendEnabled, double colorOperation, double colorSrcFactor, double colorDstFactor,
                                 double alphaOperation, double alphaSrcFactor, double alphaDstFactor);
// An `override` constant, applied to whichever stage was staged last.
void gea_webgpu_rpl_constant(std::string key, double value);
// `layout` is 0 for the spec's "auto" layout.
double gea_webgpu_device_create_render_pipeline(double device, double layout, std::string label);
double gea_webgpu_render_pipeline_bind_group_layout(double pipeline, double index);

// --- compute pipelines ----------------------------------------------------------------------

void gea_webgpu_cpl_begin();
void gea_webgpu_cpl_compute(double module, std::string entryPoint);
void gea_webgpu_cpl_constant(std::string key, double value);
double gea_webgpu_device_create_compute_pipeline(double device, double layout, std::string label);
double gea_webgpu_compute_pipeline_bind_group_layout(double pipeline, double index);

// --- command encoding --------------------------------------------------------------------

double gea_webgpu_device_create_command_encoder(double device, std::string label);

// Staged render-pass descriptor for the next `begin_render_pass`.
void gea_webgpu_pass_begin();
void gea_webgpu_pass_color_attachment(double view, double resolveTarget, double loadOp, double storeOp, double clearR, double clearG, double clearB,
                                      double clearA, double depthSlice);
void gea_webgpu_pass_depth_attachment(double view, double depthLoadOp, double depthStoreOp, double depthClearValue, double depthReadOnly,
                                      double stencilLoadOp, double stencilStoreOp, double stencilClearValue, double stencilReadOnly);
double gea_webgpu_encoder_begin_render_pass(double encoder, std::string label);
double gea_webgpu_encoder_begin_compute_pass(double encoder, std::string label);

void gea_webgpu_encoder_copy_buffer_to_buffer(double encoder, double source, double sourceOffset, double destination, double destinationOffset, double size);
void gea_webgpu_encoder_copy_buffer_to_texture(double encoder, double buffer, double offset, double bytesPerRow, double rowsPerImage, double texture,
                                               double mipLevel, double originX, double originY, double originZ, double aspect, double width, double height,
                                               double depthOrArrayLayers);
void gea_webgpu_encoder_copy_texture_to_buffer(double encoder, double texture, double mipLevel, double originX, double originY, double originZ, double aspect,
                                               double buffer, double offset, double bytesPerRow, double rowsPerImage, double width, double height,
                                               double depthOrArrayLayers);
double gea_webgpu_encoder_finish(double encoder, std::string label);

// --- render pass ------------------------------------------------------------------------------

void gea_webgpu_render_pass_set_pipeline(double pass, double pipeline);
void gea_webgpu_render_pass_set_bind_group(double pass, double index, double bindGroup);
void gea_webgpu_render_pass_set_vertex_buffer(double pass, double slot, double buffer, double offset, double size);
void gea_webgpu_render_pass_set_index_buffer(double pass, double buffer, double format, double offset, double size);
void gea_webgpu_render_pass_draw(double pass, double vertexCount, double instanceCount, double firstVertex, double firstInstance);
void gea_webgpu_render_pass_draw_indexed(double pass, double indexCount, double instanceCount, double firstIndex, double baseVertex, double firstInstance);
void gea_webgpu_render_pass_set_viewport(double pass, double x, double y, double width, double height, double minDepth, double maxDepth);
void gea_webgpu_render_pass_set_scissor_rect(double pass, double x, double y, double width, double height);
void gea_webgpu_render_pass_set_blend_constant(double pass, double r, double g, double b, double a);
void gea_webgpu_render_pass_set_stencil_reference(double pass, double reference);
void gea_webgpu_render_pass_end(double pass);

// --- compute pass ------------------------------------------------------------------------------

void gea_webgpu_compute_pass_set_pipeline(double pass, double pipeline);
void gea_webgpu_compute_pass_set_bind_group(double pass, double index, double bindGroup);
void gea_webgpu_compute_pass_dispatch_workgroups(double pass, double x, double y, double z);
void gea_webgpu_compute_pass_end(double pass);

// --- queue ---------------------------------------------------------------------------------------

bool gea_webgpu_queue_submit(double queue, double commandBuffer);
bool gea_webgpu_queue_submit_batch_bytes(double queue, const double *handles, std::size_t count);
// Blocks until everything submitted before the call has completed.
bool gea_webgpu_queue_work_done(double queue);

// --- lifetime ------------------------------------------------------------------------------------

// Releases the object a handle names and frees the slot. Releasing 0, or a
// slot that was already released, is a no-op.
void gea_webgpu_release(double handle);

}  // extern "C"
