// SPDX-License-Identifier: Apache-2.0
// The implementation of webgpu_host.h over the standard `webgpu.h` C
// API. Nothing here is specific to one implementation of it: the file builds
// and runs against wgpu-native and against Dawn, which is the point of writing
// to the C header rather than to either project's C++ wrapper.
//
// The target supplies window validation and surface creation in webgpu_surface.h.

#include "webgpu_host.h"

#include <webgpu/webgpu.h>

#include <chrono>
#include <cmath>
#include <memory>
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>
#include <thread>
#include <vector>
#include <unordered_set>

#if defined(GEA_WEBGPU_HEADLESS)
static bool validWindow(std::uintptr_t) { return false; }
static WGPUSurface createSurface(WGPUInstance, std::uintptr_t) { return nullptr; }
#else
#include "webgpu_surface.h"
#endif

namespace {

// --- handles -------------------------------------------------------------------------
//
// Each double stores an exact 53-bit integer: a one-based slot index in the
// low 32 bits and a generation in the high 21. Zero remains null. The tag
// says which `wgpu*Release` frees the slot, which is what lets the facade have
// a single `gea_webgpu_release` for every object kind.

enum class Kind : int {
	None = 0,
	Instance,
	Surface,
	Adapter,
	Device,
	Queue,
	Buffer,
	Texture,
	TextureView,
	Sampler,
	ShaderModule,
	BindGroupLayout,
	BindGroup,
	PipelineLayout,
	RenderPipeline,
	ComputePipeline,
	CommandEncoder,
	CommandBuffer,
	RenderPass,
	ComputePass,
};

// A single C API range covers the mapping. Element indices in the facade
// are relative to its start, not to the underlying GPU buffer.
struct Mapping {
	const void *bytes = nullptr;
	void *writable = nullptr;
	std::size_t length = 0;
};

struct SurfaceState {
	std::uintptr_t window = 0;
	double current = 0;
	bool configured = false;
};

struct Slot {
	Kind kind = Kind::None;
	void *object = nullptr;
	std::uint32_t generation = 0;
	double device = 0;
	bool consumed = false;
	std::unique_ptr<Mapping> mapped;
	std::unique_ptr<SurfaceState> surface;
	double instance = 0;
	WGPUAdapter deviceAdapter = nullptr;
};

constexpr std::uint64_t kSlotMask = 0xffffffffULL;
constexpr std::uint32_t kLastGeneration = (1u << 21) - 1;

std::vector<Slot> g_slots;
std::vector<std::size_t> g_free;

// The instance whose event loop drives the blocking waits below. WebGPU allows
// several instances; a program that renders has one, and pumping the one that
// owns the pending future is what the callbacks need.
WGPUInstance g_instance = nullptr;
std::deque<std::string> g_errors;
std::uint64_t g_errorSerial = 0;

double store(Kind kind, void *object, double device = 0)
{
	if (!object) return 0;
	if (!g_free.empty()) {
		const std::size_t index = g_free.back();
		g_free.pop_back();
		Slot &slot = g_slots[index];
		slot = Slot{kind, object, slot.generation, device};
		return static_cast<double>((std::uint64_t{slot.generation} << 32) | (index + 1));
	}
	g_slots.push_back(Slot{kind, object, 0, device});
	return static_cast<double>(g_slots.size());
}

std::size_t liveIndex(double handle)
{
	if (!(handle >= 1 && handle <= 9007199254740991.0)) return 0;
	const auto bits = static_cast<std::uint64_t>(handle);
	const auto index = static_cast<std::size_t>(bits & kSlotMask);
	if (static_cast<double>(bits) != handle || index == 0 || index > g_slots.size()) return 0;
	const Slot &slot = g_slots[index - 1];
	return slot.object && slot.generation == (bits >> 32) ? index : 0;
}

void *lookup(double handle, Kind kind)
{
	const auto index = liveIndex(handle);
	if (!index) return nullptr;
	const Slot &slot = g_slots[index - 1];
	return slot.kind == kind ? slot.object : nullptr;
}

#define GEA_WGPU_ACCESSOR(name, type, tag)                          \
	type name(double handle) { return static_cast<type>(lookup(handle, Kind::tag)); }

GEA_WGPU_ACCESSOR(instanceOf, WGPUInstance, Instance)
GEA_WGPU_ACCESSOR(surfaceOf, WGPUSurface, Surface)
GEA_WGPU_ACCESSOR(adapterOf, WGPUAdapter, Adapter)
GEA_WGPU_ACCESSOR(deviceOf, WGPUDevice, Device)
GEA_WGPU_ACCESSOR(queueOf, WGPUQueue, Queue)
GEA_WGPU_ACCESSOR(bufferOf, WGPUBuffer, Buffer)
GEA_WGPU_ACCESSOR(textureOf, WGPUTexture, Texture)
GEA_WGPU_ACCESSOR(viewOf, WGPUTextureView, TextureView)
GEA_WGPU_ACCESSOR(samplerOf, WGPUSampler, Sampler)
GEA_WGPU_ACCESSOR(moduleOf, WGPUShaderModule, ShaderModule)
GEA_WGPU_ACCESSOR(bglOf, WGPUBindGroupLayout, BindGroupLayout)
GEA_WGPU_ACCESSOR(bindGroupOf, WGPUBindGroup, BindGroup)
GEA_WGPU_ACCESSOR(pipelineLayoutOf, WGPUPipelineLayout, PipelineLayout)
GEA_WGPU_ACCESSOR(renderPipelineOf, WGPURenderPipeline, RenderPipeline)
GEA_WGPU_ACCESSOR(computePipelineOf, WGPUComputePipeline, ComputePipeline)
GEA_WGPU_ACCESSOR(encoderOf, WGPUCommandEncoder, CommandEncoder)
GEA_WGPU_ACCESSOR(commandBufferOf, WGPUCommandBuffer, CommandBuffer)
GEA_WGPU_ACCESSOR(renderPassOf, WGPURenderPassEncoder, RenderPass)
GEA_WGPU_ACCESSOR(computePassOf, WGPUComputePassEncoder, ComputePass)

#undef GEA_WGPU_ACCESSOR

// --- strings --------------------------------------------------------------------------

WGPUStringView view(const std::string &text)
{
	return WGPUStringView{text.c_str(), text.size()};
}

WGPUStringView nullView()
{
	return WGPUStringView{nullptr, WGPU_STRLEN};
}

WGPUStringView labelView(const std::string &label)
{
	return label.empty() ? nullView() : view(label);
}

std::string toString(WGPUStringView text)
{
	if (!text.data) return std::string();
	return text.length == WGPU_STRLEN ? std::string(text.data) : std::string(text.data, text.length);
}

// --- blocking on a future ----------------------------------------------------------------
//
// The WebGPU spec is asynchronous because a browser's main thread may not
// block. A native frame loop may, and the alternative -- a callback arriving
// on a driver thread that then has to enter the program's microtask queue --
// buys nothing here and costs a whole concurrency model. `AllowProcessEvents`
// is the callback mode every implementation supports for this.

void pumpUntil(const bool &done)
{
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	while (!done) {
		if (g_instance) wgpuInstanceProcessEvents(g_instance);
		if (done) break;
		if (std::chrono::steady_clock::now() > deadline) break;
		std::this_thread::sleep_for(std::chrono::microseconds(200));
	}
}

// --- staged descriptors --------------------------------------------------------------------
//
// One staging area per descriptor family, reset by its `_begin`. Vectors keep
// their capacity between descriptors, so a program that builds a pipeline per
// frame is not allocating for it.

struct DeviceStage {
	std::vector<WGPUFeatureName> features;
	WGPULimits limits = WGPU_LIMITS_INIT;
	bool hasLimits = false;
	bool invalidLimit = false;
} g_deviceStage;

struct BindGroupLayoutStage {
	std::vector<WGPUBindGroupLayoutEntry> entries;
} g_bglStage;

struct BindGroupStage {
	std::vector<WGPUBindGroupEntry> entries;
} g_bgStage;

struct PipelineLayoutStage {
	std::vector<WGPUBindGroupLayout> layouts;
} g_plStage;

// A staged constant keeps its key alive until the create call reads it.
struct StagedConstant {
	std::string key;
	double value = 0;
};

struct RenderPipelineStage {
	WGPUShaderModule vertexModule = nullptr;
	std::string vertexEntry;
	std::vector<WGPUVertexBufferLayout> buffers;
	// Attributes are gathered per buffer and flattened at create time: the
	// per-buffer vectors may reallocate while staging, so the pointers the
	// descriptor needs cannot be taken until the last one has arrived.
	std::vector<std::vector<WGPUVertexAttribute>> attributes;
	WGPUPrimitiveState primitive = WGPU_PRIMITIVE_STATE_INIT;
	WGPUDepthStencilState depthStencil = WGPU_DEPTH_STENCIL_STATE_INIT;
	bool hasDepthStencil = false;
	WGPUMultisampleState multisample = WGPU_MULTISAMPLE_STATE_INIT;
	WGPUShaderModule fragmentModule = nullptr;
	std::string fragmentEntry;
	std::vector<WGPUColorTargetState> targets;
	std::vector<WGPUBlendState> blends;
	std::vector<StagedConstant> vertexConstants;
	std::vector<StagedConstant> fragmentConstants;
	bool fragmentStaged = false;
} g_rplStage;

struct ComputePipelineStage {
	WGPUShaderModule module = nullptr;
	std::string entry;
	std::vector<StagedConstant> constants;
} g_cplStage;

struct RenderPassStage {
	std::vector<WGPURenderPassColorAttachment> colors;
	WGPURenderPassDepthStencilAttachment depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
	bool hasDepth = false;
} g_passStage;

std::vector<WGPUConstantEntry> materialize(const std::vector<StagedConstant> &staged)
{
	std::vector<WGPUConstantEntry> entries;
	entries.reserve(staged.size());
	for (const StagedConstant &constant : staged) {
		WGPUConstantEntry entry = WGPU_CONSTANT_ENTRY_INIT;
		entry.key = view(constant.key);
		entry.value = constant.value;
		entries.push_back(entry);
	}
	return entries;
}

// --- numeric conversions ----------------------------------------------------------------------

std::uint32_t u32(double value)
{
	return value <= 0 ? 0u : static_cast<std::uint32_t>(value);
}

std::uint64_t u64(double value)
{
	return value <= 0 ? 0ull : static_cast<std::uint64_t>(value);
}

bool flag(double value)
{
	return value != 0;
}

// The buffer-size sentinel: the facade sends -1 for the spec's `undefined`,
// which means "to the end of the buffer".
std::uint64_t sizeOrWhole(double value)
{
	return value < 0 ? WGPU_WHOLE_SIZE : static_cast<std::uint64_t>(value);
}

std::uint32_t countOrUndefined(double value)
{
	return value < 0 ? WGPU_MIP_LEVEL_COUNT_UNDEFINED : static_cast<std::uint32_t>(value);
}

// Element kinds shared with the facade's typed arrays and with the WebGL
// package's upload dispatch: 1 f32, 2 u16, 3 u32, 4 u8, 5 i8, 6 i16, 7 i32,
// 8 f64. Anything else reads as f32.
std::size_t elementSize(int kind)
{
	switch (kind) {
	case 2: return 2;
	case 3: return 4;
	case 4: return 1;
	case 5: return 1;
	case 6: return 2;
	case 7: return 4;
	case 8: return 8;
	default: return 4;
	}
}

double readElement(const void *bytes, int kind, std::size_t index)
{
	const auto *base = static_cast<const unsigned char *>(bytes) + index * elementSize(kind);
	switch (kind) {
	case 2: { std::uint16_t value; std::memcpy(&value, base, sizeof(value)); return value; }
	case 3: { std::uint32_t value; std::memcpy(&value, base, sizeof(value)); return value; }
	case 4: return *base;
	case 5: return *reinterpret_cast<const std::int8_t *>(base);
	case 6: { std::int16_t value; std::memcpy(&value, base, sizeof(value)); return value; }
	case 7: { std::int32_t value; std::memcpy(&value, base, sizeof(value)); return value; }
	case 8: { double value; std::memcpy(&value, base, sizeof(value)); return value; }
	default: { float value; std::memcpy(&value, base, sizeof(value)); return value; }
	}
}

// JS integer typed arrays truncate and wrap, including for negative inputs.
// Casting a non-finite or out-of-range double directly to an integer is undefined.
std::uint32_t integerBits(double value)
{
	if (value >= 0 && value < 4294967296.0) return static_cast<std::uint32_t>(value);
	if (!std::isfinite(value)) return 0;
	const double bits = std::fmod(std::trunc(value), 4294967296.0);
	return static_cast<std::uint32_t>(bits < 0 ? bits + 4294967296.0 : bits);
}

void writeElement(void *bytes, int kind, std::size_t index, double value)
{
	auto *base = static_cast<unsigned char *>(bytes) + index * elementSize(kind);
	switch (kind) {
	case 2: case 6: { const auto narrowed = static_cast<std::uint16_t>(integerBits(value)); std::memcpy(base, &narrowed, sizeof(narrowed)); break; }
	case 3: case 7: { const auto narrowed = integerBits(value); std::memcpy(base, &narrowed, sizeof(narrowed)); break; }
	case 4: case 5: *base = static_cast<unsigned char>(integerBits(value)); break;
	case 8: std::memcpy(base, &value, sizeof(value)); break;
	default: { const auto narrowed = static_cast<float>(value); std::memcpy(base, &narrowed, sizeof(narrowed)); break; }
	}
}

// --- limits -----------------------------------------------------------------------------------
//
// Indexed rather than named so the facade can ask for one without a string
// crossing the boundary. The order is the order of WGPULimits' own fields and
// is mirrored by `limitNames` in enums.ts; a build whose header lacks a
// field simply never reports it.

constexpr int kLimitCount = 31;

bool validLimitIndex(double index)
{
	return index >= 0 && index < kLimitCount && std::trunc(index) == index;
}

bool wideLimit(int index)
{
	return index == 14 || index == 15 || index == 19;
}

double rawLimitByIndex(const WGPULimits &limits, int index)
{
	switch (index) {
	case 0: return limits.maxTextureDimension1D;
	case 1: return limits.maxTextureDimension2D;
	case 2: return limits.maxTextureDimension3D;
	case 3: return limits.maxTextureArrayLayers;
	case 4: return limits.maxBindGroups;
	case 5: return limits.maxBindGroupsPlusVertexBuffers;
	case 6: return limits.maxBindingsPerBindGroup;
	case 7: return limits.maxDynamicUniformBuffersPerPipelineLayout;
	case 8: return limits.maxDynamicStorageBuffersPerPipelineLayout;
	case 9: return limits.maxSampledTexturesPerShaderStage;
	case 10: return limits.maxSamplersPerShaderStage;
	case 11: return limits.maxStorageBuffersPerShaderStage;
	case 12: return limits.maxStorageTexturesPerShaderStage;
	case 13: return limits.maxUniformBuffersPerShaderStage;
	case 14: return static_cast<double>(limits.maxUniformBufferBindingSize);
	case 15: return static_cast<double>(limits.maxStorageBufferBindingSize);
	case 16: return limits.minUniformBufferOffsetAlignment;
	case 17: return limits.minStorageBufferOffsetAlignment;
	case 18: return limits.maxVertexBuffers;
	case 19: return static_cast<double>(limits.maxBufferSize);
	case 20: return limits.maxVertexAttributes;
	case 21: return limits.maxVertexBufferArrayStride;
	case 22: return limits.maxInterStageShaderVariables;
	case 23: return limits.maxColorAttachments;
	case 24: return limits.maxColorAttachmentBytesPerSample;
	case 25: return limits.maxComputeWorkgroupStorageSize;
	case 26: return limits.maxComputeInvocationsPerWorkgroup;
	case 27: return limits.maxComputeWorkgroupSizeX;
	case 28: return limits.maxComputeWorkgroupSizeY;
	case 29: return limits.maxComputeWorkgroupSizeZ;
	case 30: return limits.maxComputeWorkgroupsPerDimension;
	default: return -1;
	}
}

double limitByIndex(const WGPULimits &limits, int index)
{
	const double value = rawLimitByIndex(limits, index);
	const double unset = wideLimit(index) ? static_cast<double>(WGPU_LIMIT_U64_UNDEFINED) : WGPU_LIMIT_U32_UNDEFINED;
	return value == unset ? -1 : value;
}

bool supportsRequiredLimits(WGPUAdapter adapter, const WGPULimits &required)
{
	WGPULimits supported = WGPU_LIMITS_INIT;
	if (wgpuAdapterGetLimits(adapter, &supported) != WGPUStatus_Success) return false;
	for (int index = 0; index < kLimitCount; ++index) {
		const double requested = limitByIndex(required, index);
		if (requested < 0) continue;
		const double available = limitByIndex(supported, index);
		if (available < 0) return false;
		// Lower offsets are a stronger capability for the two alignment minima.
		const bool minimum = index == 16 || index == 17;
		if (minimum ? requested < available : requested > available) return false;
	}
	return true;
}

void setLimitByIndex(WGPULimits &limits, int index, double value)
{
	switch (index) {
	case 0: limits.maxTextureDimension1D = u32(value); break;
	case 1: limits.maxTextureDimension2D = u32(value); break;
	case 2: limits.maxTextureDimension3D = u32(value); break;
	case 3: limits.maxTextureArrayLayers = u32(value); break;
	case 4: limits.maxBindGroups = u32(value); break;
	case 5: limits.maxBindGroupsPlusVertexBuffers = u32(value); break;
	case 6: limits.maxBindingsPerBindGroup = u32(value); break;
	case 7: limits.maxDynamicUniformBuffersPerPipelineLayout = u32(value); break;
	case 8: limits.maxDynamicStorageBuffersPerPipelineLayout = u32(value); break;
	case 9: limits.maxSampledTexturesPerShaderStage = u32(value); break;
	case 10: limits.maxSamplersPerShaderStage = u32(value); break;
	case 11: limits.maxStorageBuffersPerShaderStage = u32(value); break;
	case 12: limits.maxStorageTexturesPerShaderStage = u32(value); break;
	case 13: limits.maxUniformBuffersPerShaderStage = u32(value); break;
	case 14: limits.maxUniformBufferBindingSize = u64(value); break;
	case 15: limits.maxStorageBufferBindingSize = u64(value); break;
	case 16: limits.minUniformBufferOffsetAlignment = u32(value); break;
	case 17: limits.minStorageBufferOffsetAlignment = u32(value); break;
	case 18: limits.maxVertexBuffers = u32(value); break;
	case 19: limits.maxBufferSize = u64(value); break;
	case 20: limits.maxVertexAttributes = u32(value); break;
	case 21: limits.maxVertexBufferArrayStride = u32(value); break;
	case 22: limits.maxInterStageShaderVariables = u32(value); break;
	case 23: limits.maxColorAttachments = u32(value); break;
	case 24: limits.maxColorAttachmentBytesPerSample = u32(value); break;
	case 25: limits.maxComputeWorkgroupStorageSize = u32(value); break;
	case 26: limits.maxComputeInvocationsPerWorkgroup = u32(value); break;
	case 27: limits.maxComputeWorkgroupSizeX = u32(value); break;
	case 28: limits.maxComputeWorkgroupSizeY = u32(value); break;
	case 29: limits.maxComputeWorkgroupSizeZ = u32(value); break;
	case 30: limits.maxComputeWorkgroupsPerDimension = u32(value); break;
	default: break;
	}
}

void recordError(const char *prefix, WGPUStringView message)
{
	++g_errorSerial;
	std::string text = prefix;
	const std::string detail = toString(message);
	if (!detail.empty()) {
		text += ": ";
		text += detail;
	}
	// A program that never drains errors must not grow without bound.
	if (g_errors.size() >= 64) g_errors.pop_front();
	g_errors.push_back(text);
}

void handleUncapturedError(WGPUDevice const *, WGPUErrorType type, WGPUStringView message, void *, void *)
{
	switch (type) {
	case WGPUErrorType_Validation: recordError("validation", message); break;
	case WGPUErrorType_OutOfMemory: recordError("out-of-memory", message); break;
	case WGPUErrorType_Internal: recordError("internal", message); break;
	default: recordError("error", message); break;
	}
}

void handleDeviceLost(WGPUDevice const *, WGPUDeviceLostReason reason, WGPUStringView message, void *, void *)
{
	if (reason == WGPUDeviceLostReason_Destroyed) return;
	recordError("device-lost", message);
}

}  // namespace

// --- instance, adapter, device ---------------------------------------------------------------

extern "C" bool gea_webgpu_available()
{
#if defined(GEA_WEBGPU_UNAVAILABLE)
	return false;
#else
	return true;
#endif
}

extern "C" double gea_webgpu_create_instance()
{
	WGPUInstanceDescriptor descriptor = WGPU_INSTANCE_DESCRIPTOR_INIT;
	WGPUInstance instance = wgpuCreateInstance(&descriptor);
	if (!instance) return 0;
	if (!g_instance) g_instance = instance;
	return store(Kind::Instance, instance);
}

extern "C" double gea_webgpu_instance_create_surface(double instanceHandle, double windowHandle)
{
	WGPUInstance instance = instanceOf(instanceHandle);
	if (!instance || !(windowHandle > 0 && windowHandle <= 9007199254740991.0 && windowHandle <= static_cast<double>(UINTPTR_MAX)) ||
	    std::trunc(windowHandle) != windowHandle) return 0;
	const auto window = static_cast<std::uintptr_t>(windowHandle);
	if (!validWindow(window)) return 0;
	const double handle = store(Kind::Surface, createSurface(instance, window));
	if (handle) {
		auto &slot = g_slots[liveIndex(handle) - 1];
		slot.instance = instanceHandle;
		slot.surface = std::make_unique<SurfaceState>();
		slot.surface->window = window;
	}
	return handle;
}

extern "C" double gea_webgpu_instance_request_adapter(double instanceHandle, double surfaceHandle, double powerPreference, double forceFallbackAdapter)
{
	WGPUInstance instance = instanceOf(instanceHandle);
	if (!instance) return 0;
	WGPURequestAdapterOptions options = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
	options.compatibleSurface = surfaceOf(surfaceHandle);
	if (surfaceHandle != 0) {
		if (!options.compatibleSurface) return 0;
		const Slot &surface = g_slots[liveIndex(surfaceHandle) - 1];
		if (surface.instance != instanceHandle || !validWindow(surface.surface->window)) return 0;
	}
	options.powerPreference = static_cast<WGPUPowerPreference>(static_cast<int>(powerPreference));
	options.forceFallbackAdapter = flag(forceFallbackAdapter);

	struct Result {
		bool done = false;
		WGPUAdapter adapter = nullptr;
	} result;

	WGPURequestAdapterCallbackInfo info = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
	info.mode = WGPUCallbackMode_AllowProcessEvents;
	info.userdata1 = &result;
	info.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message, void *userdata1, void *) {
		auto *out = static_cast<Result *>(userdata1);
		if (status == WGPURequestAdapterStatus_Success) out->adapter = adapter;
		else recordError("requestAdapter", message);
		out->done = true;
	};
	wgpuInstanceRequestAdapter(instance, &options, info);
	pumpUntil(result.done);
	const double handle = store(Kind::Adapter, result.adapter);
	if (handle) g_slots[liveIndex(handle) - 1].instance = instanceHandle;
	return handle;
}

extern "C" std::string gea_webgpu_adapter_info(double adapterHandle)
{
	WGPUAdapter adapter = adapterOf(adapterHandle);
	if (!adapter) return std::string();
	WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
	if (wgpuAdapterGetInfo(adapter, &info) != WGPUStatus_Success) return std::string();
	std::string text = toString(info.vendor) + "|" + toString(info.architecture) + "|" + toString(info.device) + "|" + toString(info.description) + "|" +
	                   std::to_string(static_cast<int>(info.backendType)) + "|" + std::to_string(static_cast<int>(info.adapterType)) + "|" +
	                   std::to_string(info.vendorID) + "|" + std::to_string(info.deviceID);
	wgpuAdapterInfoFreeMembers(info);
	return text;
}

extern "C" bool gea_webgpu_adapter_has_feature(double adapterHandle, double feature)
{
	WGPUAdapter adapter = adapterOf(adapterHandle);
	return adapter && wgpuAdapterHasFeature(adapter, static_cast<WGPUFeatureName>(static_cast<int>(feature)));
}

extern "C" double gea_webgpu_adapter_limit(double adapterHandle, double limitIndex)
{
	WGPUAdapter adapter = adapterOf(adapterHandle);
	if (!adapter || !validLimitIndex(limitIndex)) return -1;
	WGPULimits limits = WGPU_LIMITS_INIT;
	if (wgpuAdapterGetLimits(adapter, &limits) != WGPUStatus_Success) return -1;
	return limitByIndex(limits, static_cast<int>(limitIndex));
}

extern "C" void gea_webgpu_device_desc_begin()
{
	g_deviceStage.features.clear();
	g_deviceStage.limits = WGPU_LIMITS_INIT;
	g_deviceStage.hasLimits = false;
	g_deviceStage.invalidLimit = false;
}

extern "C" void gea_webgpu_device_desc_require_feature(double feature)
{
	g_deviceStage.features.push_back(static_cast<WGPUFeatureName>(static_cast<int>(feature)));
}

extern "C" void gea_webgpu_device_desc_set_limit(double limitIndex, double value)
{
	if (!validLimitIndex(limitIndex)) {
		g_deviceStage.invalidLimit = true;
		return;
	}
	const int index = static_cast<int>(limitIndex);
	// Never silently convert a requested limit to an undefined sentinel.
	// The facade passes doubles, so 64-bit requests must also be JS-safe.
	const double maximum = wideLimit(index) ? 9007199254740991.0 : WGPU_LIMIT_U32_UNDEFINED - 1.0;
	if (!(value >= 0 && value <= maximum) || std::trunc(value) != value) {
		g_deviceStage.invalidLimit = true;
		return;
	}
	setLimitByIndex(g_deviceStage.limits, index, value);
	g_deviceStage.hasLimits = true;
}

extern "C" double gea_webgpu_adapter_request_device(double adapterHandle, std::string label)
{
	WGPUAdapter adapter = adapterOf(adapterHandle);
	if (!adapter) return 0;
	if (g_deviceStage.invalidLimit || (g_deviceStage.hasLimits && !supportsRequiredLimits(adapter, g_deviceStage.limits))) {
		recordError("requestDevice", view("invalid or unsupported required limit"));
		return 0;
	}
	WGPUDeviceDescriptor descriptor = WGPU_DEVICE_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.requiredFeatureCount = g_deviceStage.features.size();
	descriptor.requiredFeatures = g_deviceStage.features.empty() ? nullptr : g_deviceStage.features.data();
	descriptor.requiredLimits = g_deviceStage.hasLimits ? &g_deviceStage.limits : nullptr;
	descriptor.uncapturedErrorCallbackInfo.callback = handleUncapturedError;
	descriptor.deviceLostCallbackInfo.mode = WGPUCallbackMode_AllowProcessEvents;
	descriptor.deviceLostCallbackInfo.callback = handleDeviceLost;

	struct Result {
		bool done = false;
		WGPUDevice device = nullptr;
	} result;

	WGPURequestDeviceCallbackInfo info = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
	info.mode = WGPUCallbackMode_AllowProcessEvents;
	info.userdata1 = &result;
	info.callback = [](WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message, void *userdata1, void *) {
		auto *out = static_cast<Result *>(userdata1);
		if (status == WGPURequestDeviceStatus_Success) out->device = device;
		else recordError("requestDevice", message);
		out->done = true;
	};
	wgpuAdapterRequestDevice(adapter, &descriptor, info);
	pumpUntil(result.done);
	const double handle = store(Kind::Device, result.device);
	if (handle) {
		// The facade may release its adapter handle before configuring a canvas.
		auto &slot = g_slots[liveIndex(handle) - 1];
		slot.instance = g_slots[liveIndex(adapterHandle) - 1].instance;
		wgpuAdapterAddRef(adapter);
		slot.deviceAdapter = adapter;
	}
	return handle;
}

extern "C" double gea_webgpu_device_get_queue(double deviceHandle)
{
	WGPUDevice device = deviceOf(deviceHandle);
	return device ? store(Kind::Queue, wgpuDeviceGetQueue(device), deviceHandle) : 0;
}

extern "C" bool gea_webgpu_device_has_feature(double deviceHandle, double feature)
{
	WGPUDevice device = deviceOf(deviceHandle);
	return device && wgpuDeviceHasFeature(device, static_cast<WGPUFeatureName>(static_cast<int>(feature)));
}

extern "C" double gea_webgpu_device_limit(double deviceHandle, double limitIndex)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device || !validLimitIndex(limitIndex)) return -1;
	WGPULimits limits = WGPU_LIMITS_INIT;
	if (wgpuDeviceGetLimits(device, &limits) != WGPUStatus_Success) return -1;
	return limitByIndex(limits, static_cast<int>(limitIndex));
}

extern "C" std::string gea_webgpu_take_error()
{
	if (g_errors.empty()) return std::string();
	std::string text = std::move(g_errors.front());
	g_errors.pop_front();
	return text;
}

extern "C" void gea_webgpu_device_tick(double deviceHandle)
{
	(void)deviceHandle;
	if (g_instance) wgpuInstanceProcessEvents(g_instance);
}

// --- surface ---------------------------------------------------------------------------------

extern "C" double gea_webgpu_surface_preferred_format(double surfaceHandle, double adapterHandle)
{
	WGPUSurface surface = surfaceOf(surfaceHandle);
	WGPUAdapter adapter = adapterOf(adapterHandle);
	if (!surface || !adapter) return 0;
	const Slot &slot = g_slots[liveIndex(surfaceHandle) - 1];
	if (slot.instance != g_slots[liveIndex(adapterHandle) - 1].instance || !validWindow(slot.surface->window)) return 0;
	WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
	if (wgpuSurfaceGetCapabilities(surface, adapter, &capabilities) != WGPUStatus_Success) return 0;
	const double format = capabilities.formatCount ? static_cast<double>(capabilities.formats[0]) : 0;
	wgpuSurfaceCapabilitiesFreeMembers(capabilities);
	return format;
}

template<typename T>
static bool supportedMode(const T *choices, std::size_t count, double value)
{
	for (std::size_t i = 0; i < count; ++i) if (static_cast<double>(choices[i]) == value) return true;
	return false;
}

extern "C" bool gea_webgpu_surface_configure(double surfaceHandle, double deviceHandle, double format, double usage, double width, double height,
                                             double alphaMode, double presentMode)
{
	WGPUSurface surface = surfaceOf(surfaceHandle);
	WGPUDevice device = deviceOf(deviceHandle);
	if (!surface || !device) return false;
	auto &slot = g_slots[liveIndex(surfaceHandle) - 1];
	const auto &owner = g_slots[liveIndex(deviceHandle) - 1];
	if (owner.instance != slot.instance || !validWindow(slot.surface->window) || slot.surface->current) return false;
	if (!(usage > 0 && usage <= UINT32_MAX) || std::trunc(usage) != usage) return false;
	WGPULimits limits = WGPU_LIMITS_INIT;
	if (wgpuDeviceGetLimits(device, &limits) != WGPUStatus_Success) return false;
	const auto max = limits.maxTextureDimension2D;
	if (!(width >= 1 && height >= 1 && width <= max && height <= max) ||
	    std::trunc(width) != width || std::trunc(height) != height) return false;
	WGPUSurfaceCapabilities caps = WGPU_SURFACE_CAPABILITIES_INIT;
	if (wgpuSurfaceGetCapabilities(surface, owner.deviceAdapter, &caps) != WGPUStatus_Success) return false;
	const bool supported = supportedMode(caps.formats, caps.formatCount, format) &&
	                       (u64(usage) & ~caps.usages) == 0 &&
	                       (alphaMode == static_cast<double>(WGPUCompositeAlphaMode_Auto) || supportedMode(caps.alphaModes, caps.alphaModeCount, alphaMode)) &&
	                       supportedMode(caps.presentModes, caps.presentModeCount, presentMode);
	wgpuSurfaceCapabilitiesFreeMembers(caps);
	if (!supported) return false;
	WGPUSurfaceConfiguration configuration = WGPU_SURFACE_CONFIGURATION_INIT;
	configuration.device = device;
	configuration.format = static_cast<WGPUTextureFormat>(static_cast<int>(format));
	configuration.usage = static_cast<WGPUTextureUsage>(u64(usage));
	configuration.width = u32(width);
	configuration.height = u32(height);
	configuration.alphaMode = static_cast<WGPUCompositeAlphaMode>(static_cast<int>(alphaMode));
	configuration.presentMode = static_cast<WGPUPresentMode>(static_cast<int>(presentMode));
	const auto before = g_errorSerial;
	wgpuSurfaceConfigure(surface, &configuration);
	slot.surface->configured = before == g_errorSerial;
	return slot.surface->configured;
}

extern "C" void gea_webgpu_surface_unconfigure(double surfaceHandle)
{
	if (WGPUSurface surface = surfaceOf(surfaceHandle)) {
		auto &state = *g_slots[liveIndex(surfaceHandle) - 1].surface;
		if (!state.configured) return;
		if (state.current) gea_webgpu_release(state.current);
		state.current = 0;
		state.configured = false;
		wgpuSurfaceUnconfigure(surface);
	}
}

extern "C" double gea_webgpu_surface_current_texture(double surfaceHandle)
{
	WGPUSurface surface = surfaceOf(surfaceHandle);
	if (!surface) return 0;
	auto &state = *g_slots[liveIndex(surfaceHandle) - 1].surface;
	if (!state.configured || !validWindow(state.window)) return 0;
	if (state.current) return textureOf(state.current) ? state.current : 0;
	WGPUSurfaceTexture texture = WGPU_SURFACE_TEXTURE_INIT;
	wgpuSurfaceGetCurrentTexture(surface, &texture);
	const bool usable = texture.status == WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal ||
	                    texture.status == WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal;
	if (!usable) {
		if (texture.texture) wgpuTextureRelease(texture.texture);
		return 0;
	}
	state.current = store(Kind::Texture, texture.texture);
	return state.current;
}

extern "C" bool gea_webgpu_surface_present(double surfaceHandle)
{
	WGPUSurface surface = surfaceOf(surfaceHandle);
	if (!surface) return false;
	auto &state = *g_slots[liveIndex(surfaceHandle) - 1].surface;
	if (!state.configured || !validWindow(state.window) || !textureOf(state.current)) return false;
	state.current = 0;
	return wgpuSurfacePresent(surface) == WGPUStatus_Success;
}

// --- buffers ------------------------------------------------------------------------------------

namespace {

bool validByteCount(double n)
{
	return n >= 0 && n <= 9007199254740991.0 && n <= static_cast<double>(SIZE_MAX) && std::trunc(n) == n;
}

bool rememberMapping(double handle, WGPUBuffer buffer, std::size_t offset, std::size_t size, bool write)
{
	auto range = std::make_unique<Mapping>();
	range->length = size;
	if (size) {
		if (write) {
			range->writable = wgpuBufferGetMappedRange(buffer, offset, size);
			range->bytes = range->writable;
		} else {
			range->bytes = wgpuBufferGetConstMappedRange(buffer, offset, size);
		}
		if (!range->bytes) {
			wgpuBufferUnmap(buffer);
			return false;
		}
	}
	g_slots[liveIndex(handle) - 1].mapped = std::move(range);
	return true;
}

const Mapping *mappedElement(double handle, double typeCode, double index)
{
	const auto slot = liveIndex(handle);
	if (!slot || !(typeCode >= 1 && typeCode <= 8) || std::trunc(typeCode) != typeCode || !validByteCount(index)) return nullptr;
	const auto *range = g_slots[slot - 1].mapped.get();
	if (!range || static_cast<std::size_t>(index) >= range->length / elementSize(static_cast<int>(typeCode))) return nullptr;
	return range;
}

}  // namespace

extern "C" double gea_webgpu_device_create_buffer(double deviceHandle, double size, double usage, double mappedAtCreation, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device || !validByteCount(size) || !validByteCount(usage) || (flag(mappedAtCreation) && u64(size) % 4 != 0)) return 0;
	WGPUBufferDescriptor descriptor = WGPU_BUFFER_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.size = u64(size);
	descriptor.usage = static_cast<WGPUBufferUsage>(u64(usage));
	descriptor.mappedAtCreation = flag(mappedAtCreation);
	WGPUBuffer buffer = wgpuDeviceCreateBuffer(device, &descriptor);
	const double handle = store(Kind::Buffer, buffer, deviceHandle);
	if (buffer && descriptor.mappedAtCreation && !rememberMapping(handle, buffer, 0, static_cast<std::size_t>(size), true)) {
		gea_webgpu_release(handle);
		return 0;
	}
	return handle;
}

extern "C" void gea_webgpu_buffer_destroy(double bufferHandle)
{
	if (WGPUBuffer buffer = bufferOf(bufferHandle)) {
		auto &slot = g_slots[liveIndex(bufferHandle) - 1];
		if (slot.consumed) return;
		slot.mapped.reset();
		slot.consumed = true;
		wgpuBufferDestroy(buffer);
	}
}

extern "C" double gea_webgpu_buffer_size(double bufferHandle)
{
	WGPUBuffer buffer = bufferOf(bufferHandle);
	return buffer ? static_cast<double>(wgpuBufferGetSize(buffer)) : 0;
}

extern "C" double gea_webgpu_buffer_usage(double bufferHandle)
{
	WGPUBuffer buffer = bufferOf(bufferHandle);
	return buffer ? static_cast<double>(wgpuBufferGetUsage(buffer)) : 0;
}

extern "C" void gea_webgpu_queue_write_buffer_bytes(double queueHandle, double bufferHandle, double bufferOffset, const void *bytes, double byteLength)
{
	WGPUQueue queue = queueOf(queueHandle);
	WGPUBuffer buffer = bufferOf(bufferHandle);
	if (!queue || !buffer || !bytes || byteLength <= 0) return;
	wgpuQueueWriteBuffer(queue, buffer, u64(bufferOffset), bytes, static_cast<std::size_t>(byteLength));
}

extern "C" void gea_webgpu_queue_write_texture_bytes(double queueHandle, double textureHandle, double mipLevel, double originX, double originY, double originZ,
                                                     double aspect, double bytesPerRow, double rowsPerImage, double width, double height,
                                                     double depthOrArrayLayers, const void *bytes, double byteLength)
{
	WGPUQueue queue = queueOf(queueHandle);
	WGPUTexture texture = textureOf(textureHandle);
	if (!queue || !texture || !bytes || byteLength <= 0) return;
	WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	destination.texture = texture;
	destination.mipLevel = u32(mipLevel);
	destination.origin = WGPUOrigin3D{u32(originX), u32(originY), u32(originZ)};
	destination.aspect = static_cast<WGPUTextureAspect>(static_cast<int>(aspect));
	WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
	layout.offset = 0;
	layout.bytesPerRow = u32(bytesPerRow);
	layout.rowsPerImage = rowsPerImage <= 0 ? WGPU_COPY_STRIDE_UNDEFINED : u32(rowsPerImage);
	const WGPUExtent3D extent{u32(width), u32(height), u32(depthOrArrayLayers)};
	wgpuQueueWriteTexture(queue, &destination, bytes, static_cast<std::size_t>(byteLength), &layout, &extent);
}

extern "C" bool gea_webgpu_buffer_map_sync(double bufferHandle, double mode, double offset, double size)
{
	WGPUBuffer buffer = bufferOf(bufferHandle);
	if (!buffer) return false;
	const Slot &slot = g_slots[liveIndex(bufferHandle) - 1];
	if (slot.consumed || slot.mapped || !g_instance || !validByteCount(offset) || u64(offset) % 8 != 0) return false;
	if (mode != WGPUMapMode_Read && mode != WGPUMapMode_Write) return false;
	const bool write = mode == WGPUMapMode_Write;
	if (!(wgpuBufferGetUsage(buffer) & (write ? WGPUBufferUsage_MapWrite : WGPUBufferUsage_MapRead))) return false;
	const auto capacity = wgpuBufferGetSize(buffer);
	if (u64(offset) > capacity || (size != -1 && !validByteCount(size))) return false;
	const auto remaining = capacity - u64(offset);
	const auto mapSize = size == -1 ? remaining : u64(size);
	if (mapSize > remaining || mapSize % 4 != 0 || mapSize > SIZE_MAX) return false;

	struct Result {
		bool done = false;
		bool ok = false;
		bool abandoned = false;
	};
	auto result = std::make_unique<Result>();

	WGPUBufferMapCallbackInfo info = WGPU_BUFFER_MAP_CALLBACK_INFO_INIT;
	info.mode = WGPUCallbackMode_AllowProcessEvents;
	info.userdata1 = result.get();
	info.callback = [](WGPUMapAsyncStatus status, WGPUStringView message, void *userdata1, void *) {
		auto *out = static_cast<Result *>(userdata1);
		if (out->abandoned) { delete out; return; }
		out->ok = status == WGPUMapAsyncStatus_Success;
		if (!out->ok) recordError("mapAsync", message);
		out->done = true;
	};
	wgpuBufferMapAsync(buffer, static_cast<WGPUMapMode>(u64(mode)), static_cast<std::size_t>(u64(offset)), static_cast<std::size_t>(mapSize), info);
	pumpUntil(result->done);
	if (!result->done) {
		// The cancellation callback can run in a later processEvents call.
		result.release()->abandoned = true;
		wgpuBufferUnmap(buffer);
		return false;
	}
	return result->ok && rememberMapping(bufferHandle, buffer, static_cast<std::size_t>(offset), static_cast<std::size_t>(mapSize), write);
}

extern "C" double gea_webgpu_buffer_mapped_read(double bufferHandle, double typeCode, double elementIndex)
{
	const auto *range = mappedElement(bufferHandle, typeCode, elementIndex);
	if (!range) return 0;
	return readElement(range->bytes, static_cast<int>(typeCode), static_cast<std::size_t>(elementIndex));
}

extern "C" void gea_webgpu_buffer_mapped_write(double bufferHandle, double typeCode, double elementIndex, double value)
{
	const auto *range = mappedElement(bufferHandle, typeCode, elementIndex);
	if (!range || !range->writable) return;
	writeElement(range->writable, static_cast<int>(typeCode), static_cast<std::size_t>(elementIndex), value);
}

extern "C" void gea_webgpu_buffer_unmap(double bufferHandle)
{
	if (WGPUBuffer buffer = bufferOf(bufferHandle)) {
		auto &slot = g_slots[liveIndex(bufferHandle) - 1];
		if (!slot.mapped) return;
		slot.mapped.reset();
		wgpuBufferUnmap(buffer);
	}
}

// --- textures, views, samplers ---------------------------------------------------------------------

extern "C" double gea_webgpu_device_create_texture(double deviceHandle, double format, double usage, double width, double height, double depthOrArrayLayers,
                                                   double mipLevelCount, double sampleCount, double dimension, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device) return 0;
	WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.usage = static_cast<WGPUTextureUsage>(u64(usage));
	descriptor.dimension = static_cast<WGPUTextureDimension>(static_cast<int>(dimension));
	descriptor.size = WGPUExtent3D{u32(width), u32(height), depthOrArrayLayers <= 0 ? 1u : u32(depthOrArrayLayers)};
	descriptor.format = static_cast<WGPUTextureFormat>(static_cast<int>(format));
	descriptor.mipLevelCount = mipLevelCount <= 0 ? 1u : u32(mipLevelCount);
	descriptor.sampleCount = sampleCount <= 0 ? 1u : u32(sampleCount);
	return store(Kind::Texture, wgpuDeviceCreateTexture(device, &descriptor));
}

extern "C" void gea_webgpu_texture_destroy(double textureHandle)
{
	if (WGPUTexture texture = textureOf(textureHandle)) wgpuTextureDestroy(texture);
}

extern "C" double gea_webgpu_texture_width(double textureHandle)
{
	WGPUTexture texture = textureOf(textureHandle);
	return texture ? wgpuTextureGetWidth(texture) : 0;
}

extern "C" double gea_webgpu_texture_height(double textureHandle)
{
	WGPUTexture texture = textureOf(textureHandle);
	return texture ? wgpuTextureGetHeight(texture) : 0;
}

extern "C" double gea_webgpu_texture_depth_or_array_layers(double textureHandle)
{
	WGPUTexture texture = textureOf(textureHandle);
	return texture ? wgpuTextureGetDepthOrArrayLayers(texture) : 0;
}

extern "C" double gea_webgpu_texture_format(double textureHandle)
{
	WGPUTexture texture = textureOf(textureHandle);
	return texture ? static_cast<double>(wgpuTextureGetFormat(texture)) : 0;
}

extern "C" double gea_webgpu_texture_mip_level_count(double textureHandle)
{
	WGPUTexture texture = textureOf(textureHandle);
	return texture ? wgpuTextureGetMipLevelCount(texture) : 0;
}

extern "C" double gea_webgpu_texture_sample_count(double textureHandle)
{
	WGPUTexture texture = textureOf(textureHandle);
	return texture ? wgpuTextureGetSampleCount(texture) : 0;
}

extern "C" double gea_webgpu_texture_create_view(double textureHandle, double format, double dimension, double aspect, double baseMipLevel,
                                                 double mipLevelCount, double baseArrayLayer, double arrayLayerCount, std::string label)
{
	WGPUTexture texture = textureOf(textureHandle);
	if (!texture) return 0;
	WGPUTextureViewDescriptor descriptor = WGPU_TEXTURE_VIEW_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.format = static_cast<WGPUTextureFormat>(static_cast<int>(format));
	descriptor.dimension = static_cast<WGPUTextureViewDimension>(static_cast<int>(dimension));
	descriptor.aspect = static_cast<WGPUTextureAspect>(static_cast<int>(aspect));
	descriptor.baseMipLevel = u32(baseMipLevel);
	descriptor.mipLevelCount = countOrUndefined(mipLevelCount);
	descriptor.baseArrayLayer = u32(baseArrayLayer);
	descriptor.arrayLayerCount = arrayLayerCount < 0 ? WGPU_ARRAY_LAYER_COUNT_UNDEFINED : u32(arrayLayerCount);
	return store(Kind::TextureView, wgpuTextureCreateView(texture, &descriptor));
}

extern "C" double gea_webgpu_device_create_sampler(double deviceHandle, double addressModeU, double addressModeV, double addressModeW, double magFilter,
                                                   double minFilter, double mipmapFilter, double lodMinClamp, double lodMaxClamp, double compare,
                                                   double maxAnisotropy, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device) return 0;
	WGPUSamplerDescriptor descriptor = WGPU_SAMPLER_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.addressModeU = static_cast<WGPUAddressMode>(static_cast<int>(addressModeU));
	descriptor.addressModeV = static_cast<WGPUAddressMode>(static_cast<int>(addressModeV));
	descriptor.addressModeW = static_cast<WGPUAddressMode>(static_cast<int>(addressModeW));
	descriptor.magFilter = static_cast<WGPUFilterMode>(static_cast<int>(magFilter));
	descriptor.minFilter = static_cast<WGPUFilterMode>(static_cast<int>(minFilter));
	descriptor.mipmapFilter = static_cast<WGPUMipmapFilterMode>(static_cast<int>(mipmapFilter));
	descriptor.lodMinClamp = static_cast<float>(lodMinClamp);
	descriptor.lodMaxClamp = static_cast<float>(lodMaxClamp);
	descriptor.compare = static_cast<WGPUCompareFunction>(static_cast<int>(compare));
	descriptor.maxAnisotropy = maxAnisotropy <= 0 ? 1 : static_cast<std::uint16_t>(maxAnisotropy);
	return store(Kind::Sampler, wgpuDeviceCreateSampler(device, &descriptor));
}

// --- shader modules -------------------------------------------------------------------------------

extern "C" double gea_webgpu_device_create_shader_module(double deviceHandle, std::string code, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device) return 0;
	WGPUShaderSourceWGSL source = WGPU_SHADER_SOURCE_WGSL_INIT;
	source.code = view(code);
	WGPUShaderModuleDescriptor descriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
	descriptor.nextInChain = &source.chain;
	descriptor.label = labelView(label);
	return store(Kind::ShaderModule, wgpuDeviceCreateShaderModule(device, &descriptor));
}

extern "C" std::string gea_webgpu_shader_module_messages(double moduleHandle)
{
#if !defined(GEA_WEBGPU_HAS_COMPILATION_INFO)
	// wgpu-native answers `wgpuShaderModuleGetCompilationInfo` with a Rust
	// `unimplemented!()`, which aborts the process rather than returning an
	// error a caller could handle, so it is opt-in and off by default. Both
	// implementations report a WGSL error through the device's uncaptured
	// error callback when the module is created, which is where the facade
	// reads it from; what this function adds is warnings on a module that
	// compiled. Build with -DGEA_WEBGPU_HAS_COMPILATION_INFO on Dawn to get
	// them.
	(void)moduleHandle;
	return std::string();
#else
	WGPUShaderModule module = moduleOf(moduleHandle);
	if (!module) return std::string();

	struct Result {
		bool done = false;
		std::string text;
	} result;

	WGPUCompilationInfoCallbackInfo info = WGPU_COMPILATION_INFO_CALLBACK_INFO_INIT;
	info.mode = WGPUCallbackMode_AllowProcessEvents;
	info.userdata1 = &result;
	info.callback = [](WGPUCompilationInfoRequestStatus status, WGPUCompilationInfo const *compilationInfo, void *userdata1, void *) {
		auto *out = static_cast<Result *>(userdata1);
		if (status == WGPUCompilationInfoRequestStatus_Success && compilationInfo) {
			for (std::size_t i = 0; i < compilationInfo->messageCount; ++i) {
				const WGPUCompilationMessage &message = compilationInfo->messages[i];
				if (!out->text.empty()) out->text += "\n";
				out->text += std::to_string(static_cast<int>(message.type)) + "|" + std::to_string(static_cast<long long>(message.lineNum)) + "|" +
				             std::to_string(static_cast<long long>(message.linePos)) + "|" + toString(message.message);
			}
		}
		out->done = true;
	};
	wgpuShaderModuleGetCompilationInfo(module, info);
	pumpUntil(result.done);
	return result.text;
#endif
}

// --- bind group layouts ------------------------------------------------------------------------------

extern "C" void gea_webgpu_bgl_begin()
{
	g_bglStage.entries.clear();
}

extern "C" void gea_webgpu_bgl_buffer(double binding, double visibility, double type, double hasDynamicOffset, double minBindingSize)
{
	WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
	entry.binding = u32(binding);
	entry.visibility = static_cast<WGPUShaderStage>(u64(visibility));
	entry.buffer.type = static_cast<WGPUBufferBindingType>(static_cast<int>(type));
	entry.buffer.hasDynamicOffset = flag(hasDynamicOffset);
	entry.buffer.minBindingSize = u64(minBindingSize);
	g_bglStage.entries.push_back(entry);
}

extern "C" void gea_webgpu_bgl_sampler(double binding, double visibility, double type)
{
	WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
	entry.binding = u32(binding);
	entry.visibility = static_cast<WGPUShaderStage>(u64(visibility));
	entry.sampler.type = static_cast<WGPUSamplerBindingType>(static_cast<int>(type));
	g_bglStage.entries.push_back(entry);
}

extern "C" void gea_webgpu_bgl_texture(double binding, double visibility, double sampleType, double viewDimension, double multisampled)
{
	WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
	entry.binding = u32(binding);
	entry.visibility = static_cast<WGPUShaderStage>(u64(visibility));
	entry.texture.sampleType = static_cast<WGPUTextureSampleType>(static_cast<int>(sampleType));
	entry.texture.viewDimension = static_cast<WGPUTextureViewDimension>(static_cast<int>(viewDimension));
	entry.texture.multisampled = flag(multisampled);
	g_bglStage.entries.push_back(entry);
}

extern "C" void gea_webgpu_bgl_storage_texture(double binding, double visibility, double access, double format, double viewDimension)
{
	WGPUBindGroupLayoutEntry entry = WGPU_BIND_GROUP_LAYOUT_ENTRY_INIT;
	entry.binding = u32(binding);
	entry.visibility = static_cast<WGPUShaderStage>(u64(visibility));
	entry.storageTexture.access = static_cast<WGPUStorageTextureAccess>(static_cast<int>(access));
	entry.storageTexture.format = static_cast<WGPUTextureFormat>(static_cast<int>(format));
	entry.storageTexture.viewDimension = static_cast<WGPUTextureViewDimension>(static_cast<int>(viewDimension));
	g_bglStage.entries.push_back(entry);
}

extern "C" double gea_webgpu_device_create_bind_group_layout(double deviceHandle, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device) return 0;
	WGPUBindGroupLayoutDescriptor descriptor = WGPU_BIND_GROUP_LAYOUT_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.entryCount = g_bglStage.entries.size();
	descriptor.entries = g_bglStage.entries.empty() ? nullptr : g_bglStage.entries.data();
	return store(Kind::BindGroupLayout, wgpuDeviceCreateBindGroupLayout(device, &descriptor));
}

// --- bind groups --------------------------------------------------------------------------------------

extern "C" void gea_webgpu_bg_begin()
{
	g_bgStage.entries.clear();
}

extern "C" void gea_webgpu_bg_buffer(double binding, double bufferHandle, double offset, double size)
{
	WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
	entry.binding = u32(binding);
	entry.buffer = bufferOf(bufferHandle);
	entry.offset = u64(offset);
	entry.size = sizeOrWhole(size);
	g_bgStage.entries.push_back(entry);
}

extern "C" void gea_webgpu_bg_sampler(double binding, double samplerHandle)
{
	WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
	entry.binding = u32(binding);
	entry.sampler = samplerOf(samplerHandle);
	g_bgStage.entries.push_back(entry);
}

extern "C" void gea_webgpu_bg_texture_view(double binding, double viewHandle)
{
	WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
	entry.binding = u32(binding);
	entry.textureView = viewOf(viewHandle);
	g_bgStage.entries.push_back(entry);
}

extern "C" double gea_webgpu_device_create_bind_group(double deviceHandle, double layoutHandle, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	WGPUBindGroupLayout layout = bglOf(layoutHandle);
	if (!device || !layout) return 0;
	WGPUBindGroupDescriptor descriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.layout = layout;
	descriptor.entryCount = g_bgStage.entries.size();
	descriptor.entries = g_bgStage.entries.empty() ? nullptr : g_bgStage.entries.data();
	return store(Kind::BindGroup, wgpuDeviceCreateBindGroup(device, &descriptor));
}

// --- pipeline layouts ------------------------------------------------------------------------------------

extern "C" void gea_webgpu_pl_begin()
{
	g_plStage.layouts.clear();
}

extern "C" void gea_webgpu_pl_add(double layoutHandle)
{
	if (WGPUBindGroupLayout layout = bglOf(layoutHandle)) g_plStage.layouts.push_back(layout);
}

extern "C" double gea_webgpu_device_create_pipeline_layout(double deviceHandle, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device) return 0;
	WGPUPipelineLayoutDescriptor descriptor = WGPU_PIPELINE_LAYOUT_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.bindGroupLayoutCount = g_plStage.layouts.size();
	descriptor.bindGroupLayouts = g_plStage.layouts.empty() ? nullptr : g_plStage.layouts.data();
	return store(Kind::PipelineLayout, wgpuDeviceCreatePipelineLayout(device, &descriptor));
}

// --- render pipelines -------------------------------------------------------------------------------------

extern "C" void gea_webgpu_rpl_begin()
{
	g_rplStage.vertexModule = nullptr;
	g_rplStage.vertexEntry.clear();
	g_rplStage.buffers.clear();
	g_rplStage.attributes.clear();
	g_rplStage.primitive = WGPU_PRIMITIVE_STATE_INIT;
	g_rplStage.depthStencil = WGPU_DEPTH_STENCIL_STATE_INIT;
	g_rplStage.hasDepthStencil = false;
	g_rplStage.multisample = WGPU_MULTISAMPLE_STATE_INIT;
	g_rplStage.fragmentModule = nullptr;
	g_rplStage.fragmentEntry.clear();
	g_rplStage.targets.clear();
	g_rplStage.blends.clear();
	g_rplStage.vertexConstants.clear();
	g_rplStage.fragmentConstants.clear();
	g_rplStage.fragmentStaged = false;
}

extern "C" void gea_webgpu_rpl_vertex(double moduleHandle, std::string entryPoint)
{
	g_rplStage.vertexModule = moduleOf(moduleHandle);
	g_rplStage.vertexEntry = std::move(entryPoint);
	g_rplStage.fragmentStaged = false;
}

extern "C" void gea_webgpu_rpl_vertex_buffer(double arrayStride, double stepMode)
{
	WGPUVertexBufferLayout layout = WGPU_VERTEX_BUFFER_LAYOUT_INIT;
	layout.arrayStride = u64(arrayStride);
	layout.stepMode = static_cast<WGPUVertexStepMode>(static_cast<int>(stepMode));
	g_rplStage.buffers.push_back(layout);
	g_rplStage.attributes.emplace_back();
}

extern "C" void gea_webgpu_rpl_vertex_attribute(double format, double offset, double shaderLocation)
{
	if (g_rplStage.attributes.empty()) return;
	WGPUVertexAttribute attribute = WGPU_VERTEX_ATTRIBUTE_INIT;
	attribute.format = static_cast<WGPUVertexFormat>(static_cast<int>(format));
	attribute.offset = u64(offset);
	attribute.shaderLocation = u32(shaderLocation);
	g_rplStage.attributes.back().push_back(attribute);
}

extern "C" void gea_webgpu_rpl_primitive(double topology, double stripIndexFormat, double frontFace, double cullMode, double unclippedDepth)
{
	g_rplStage.primitive.topology = static_cast<WGPUPrimitiveTopology>(static_cast<int>(topology));
	g_rplStage.primitive.stripIndexFormat = static_cast<WGPUIndexFormat>(static_cast<int>(stripIndexFormat));
	g_rplStage.primitive.frontFace = static_cast<WGPUFrontFace>(static_cast<int>(frontFace));
	g_rplStage.primitive.cullMode = static_cast<WGPUCullMode>(static_cast<int>(cullMode));
	g_rplStage.primitive.unclippedDepth = flag(unclippedDepth);
}

extern "C" void gea_webgpu_rpl_depth_stencil(double format, double depthWriteEnabled, double depthCompare, double stencilReadMask, double stencilWriteMask,
                                             double depthBias, double depthBiasSlopeScale, double depthBiasClamp)
{
	g_rplStage.hasDepthStencil = true;
	g_rplStage.depthStencil.format = static_cast<WGPUTextureFormat>(static_cast<int>(format));
	g_rplStage.depthStencil.depthWriteEnabled = flag(depthWriteEnabled) ? WGPUOptionalBool_True : WGPUOptionalBool_False;
	g_rplStage.depthStencil.depthCompare = static_cast<WGPUCompareFunction>(static_cast<int>(depthCompare));
	g_rplStage.depthStencil.stencilReadMask = u32(stencilReadMask);
	g_rplStage.depthStencil.stencilWriteMask = u32(stencilWriteMask);
	g_rplStage.depthStencil.depthBias = static_cast<std::int32_t>(depthBias);
	g_rplStage.depthStencil.depthBiasSlopeScale = static_cast<float>(depthBiasSlopeScale);
	g_rplStage.depthStencil.depthBiasClamp = static_cast<float>(depthBiasClamp);
}

extern "C" void gea_webgpu_rpl_stencil_face(double face, double compare, double failOp, double depthFailOp, double passOp)
{
	WGPUStencilFaceState &state = face == 0 ? g_rplStage.depthStencil.stencilFront : g_rplStage.depthStencil.stencilBack;
	state.compare = static_cast<WGPUCompareFunction>(static_cast<int>(compare));
	state.failOp = static_cast<WGPUStencilOperation>(static_cast<int>(failOp));
	state.depthFailOp = static_cast<WGPUStencilOperation>(static_cast<int>(depthFailOp));
	state.passOp = static_cast<WGPUStencilOperation>(static_cast<int>(passOp));
}

extern "C" void gea_webgpu_rpl_multisample(double count, double mask, double alphaToCoverageEnabled)
{
	g_rplStage.multisample.count = count <= 0 ? 1u : u32(count);
	g_rplStage.multisample.mask = mask < 0 ? 0xFFFFFFFFu : u32(mask);
	g_rplStage.multisample.alphaToCoverageEnabled = flag(alphaToCoverageEnabled);
}

extern "C" void gea_webgpu_rpl_fragment(double moduleHandle, std::string entryPoint)
{
	g_rplStage.fragmentModule = moduleOf(moduleHandle);
	g_rplStage.fragmentEntry = std::move(entryPoint);
	g_rplStage.fragmentStaged = true;
}

extern "C" void gea_webgpu_rpl_color_target(double format, double writeMask, double blendEnabled, double colorOperation, double colorSrcFactor,
                                            double colorDstFactor, double alphaOperation, double alphaSrcFactor, double alphaDstFactor)
{
	WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
	target.format = static_cast<WGPUTextureFormat>(static_cast<int>(format));
	target.writeMask = static_cast<WGPUColorWriteMask>(u64(writeMask));
	WGPUBlendState blend = WGPU_BLEND_STATE_INIT;
	blend.color.operation = static_cast<WGPUBlendOperation>(static_cast<int>(colorOperation));
	blend.color.srcFactor = static_cast<WGPUBlendFactor>(static_cast<int>(colorSrcFactor));
	blend.color.dstFactor = static_cast<WGPUBlendFactor>(static_cast<int>(colorDstFactor));
	blend.alpha.operation = static_cast<WGPUBlendOperation>(static_cast<int>(alphaOperation));
	blend.alpha.srcFactor = static_cast<WGPUBlendFactor>(static_cast<int>(alphaSrcFactor));
	blend.alpha.dstFactor = static_cast<WGPUBlendFactor>(static_cast<int>(alphaDstFactor));
	// The blends vector is sized with the targets vector so the pointer each
	// target keeps is stable once both are complete; they are only read after
	// the last target has been staged.
	g_rplStage.targets.push_back(target);
	g_rplStage.blends.push_back(blend);
	if (!flag(blendEnabled)) g_rplStage.blends.back().color.operation = static_cast<WGPUBlendOperation>(-1);
}

extern "C" void gea_webgpu_rpl_constant(std::string key, double value)
{
	auto &constants = g_rplStage.fragmentStaged ? g_rplStage.fragmentConstants : g_rplStage.vertexConstants;
	constants.push_back(StagedConstant{std::move(key), value});
}

extern "C" double gea_webgpu_device_create_render_pipeline(double deviceHandle, double layoutHandle, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device || !g_rplStage.vertexModule) return 0;

	// Attributes are flattened into one array now that no more can arrive, so
	// each buffer layout can point at a slice of it. The offsets are collected
	// first and resolved to pointers second: `attributes` reallocates while it
	// is being filled, and a pointer taken before the last insert would dangle.
	std::vector<WGPUVertexAttribute> attributes;
	std::vector<std::size_t> offsets;
	std::size_t total = 0;
	for (const auto &group : g_rplStage.attributes) total += group.size();
	attributes.reserve(total);
	offsets.reserve(g_rplStage.buffers.size());
	for (std::size_t i = 0; i < g_rplStage.buffers.size(); ++i) {
		const auto &group = g_rplStage.attributes[i];
		offsets.push_back(attributes.size());
		g_rplStage.buffers[i].attributeCount = group.size();
		attributes.insert(attributes.end(), group.begin(), group.end());
	}
	for (std::size_t i = 0; i < g_rplStage.buffers.size(); ++i) {
		g_rplStage.buffers[i].attributes = g_rplStage.buffers[i].attributeCount == 0 ? nullptr : attributes.data() + offsets[i];
	}

	const std::vector<WGPUConstantEntry> vertexConstants = materialize(g_rplStage.vertexConstants);
	const std::vector<WGPUConstantEntry> fragmentConstants = materialize(g_rplStage.fragmentConstants);

	WGPURenderPipelineDescriptor descriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.layout = pipelineLayoutOf(layoutHandle);
	descriptor.vertex.module = g_rplStage.vertexModule;
	descriptor.vertex.entryPoint = g_rplStage.vertexEntry.empty() ? nullView() : view(g_rplStage.vertexEntry);
	descriptor.vertex.bufferCount = g_rplStage.buffers.size();
	descriptor.vertex.buffers = g_rplStage.buffers.empty() ? nullptr : g_rplStage.buffers.data();
	descriptor.vertex.constantCount = vertexConstants.size();
	descriptor.vertex.constants = vertexConstants.empty() ? nullptr : vertexConstants.data();
	descriptor.primitive = g_rplStage.primitive;
	descriptor.depthStencil = g_rplStage.hasDepthStencil ? &g_rplStage.depthStencil : nullptr;
	descriptor.multisample = g_rplStage.multisample;

	// A target whose blend was staged as disabled carries a null blend, which
	// is how the spec spells "no blending" and what the sentinel above marks.
	for (std::size_t i = 0; i < g_rplStage.targets.size(); ++i) {
		const bool disabled = static_cast<int>(g_rplStage.blends[i].color.operation) == -1;
		g_rplStage.targets[i].blend = disabled ? nullptr : &g_rplStage.blends[i];
	}

	WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
	if (g_rplStage.fragmentModule) {
		fragment.module = g_rplStage.fragmentModule;
		fragment.entryPoint = g_rplStage.fragmentEntry.empty() ? nullView() : view(g_rplStage.fragmentEntry);
		fragment.targetCount = g_rplStage.targets.size();
		fragment.targets = g_rplStage.targets.empty() ? nullptr : g_rplStage.targets.data();
		fragment.constantCount = fragmentConstants.size();
		fragment.constants = fragmentConstants.empty() ? nullptr : fragmentConstants.data();
		descriptor.fragment = &fragment;
	}
	return store(Kind::RenderPipeline, wgpuDeviceCreateRenderPipeline(device, &descriptor));
}

extern "C" double gea_webgpu_render_pipeline_bind_group_layout(double pipelineHandle, double index)
{
	WGPURenderPipeline pipeline = renderPipelineOf(pipelineHandle);
	return pipeline ? store(Kind::BindGroupLayout, wgpuRenderPipelineGetBindGroupLayout(pipeline, u32(index))) : 0;
}

// --- compute pipelines ---------------------------------------------------------------------------------------

extern "C" void gea_webgpu_cpl_begin()
{
	g_cplStage.module = nullptr;
	g_cplStage.entry.clear();
	g_cplStage.constants.clear();
}

extern "C" void gea_webgpu_cpl_compute(double moduleHandle, std::string entryPoint)
{
	g_cplStage.module = moduleOf(moduleHandle);
	g_cplStage.entry = std::move(entryPoint);
}

extern "C" void gea_webgpu_cpl_constant(std::string key, double value)
{
	g_cplStage.constants.push_back(StagedConstant{std::move(key), value});
}

extern "C" double gea_webgpu_device_create_compute_pipeline(double deviceHandle, double layoutHandle, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device || !g_cplStage.module) return 0;
	const std::vector<WGPUConstantEntry> constants = materialize(g_cplStage.constants);
	WGPUComputePipelineDescriptor descriptor = WGPU_COMPUTE_PIPELINE_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.layout = pipelineLayoutOf(layoutHandle);
	descriptor.compute.module = g_cplStage.module;
	descriptor.compute.entryPoint = g_cplStage.entry.empty() ? nullView() : view(g_cplStage.entry);
	descriptor.compute.constantCount = constants.size();
	descriptor.compute.constants = constants.empty() ? nullptr : constants.data();
	return store(Kind::ComputePipeline, wgpuDeviceCreateComputePipeline(device, &descriptor));
}

extern "C" double gea_webgpu_compute_pipeline_bind_group_layout(double pipelineHandle, double index)
{
	WGPUComputePipeline pipeline = computePipelineOf(pipelineHandle);
	return pipeline ? store(Kind::BindGroupLayout, wgpuComputePipelineGetBindGroupLayout(pipeline, u32(index))) : 0;
}

// --- command encoding ------------------------------------------------------------------------------------------

extern "C" double gea_webgpu_device_create_command_encoder(double deviceHandle, std::string label)
{
	WGPUDevice device = deviceOf(deviceHandle);
	if (!device) return 0;
	WGPUCommandEncoderDescriptor descriptor = WGPU_COMMAND_ENCODER_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	return store(Kind::CommandEncoder, wgpuDeviceCreateCommandEncoder(device, &descriptor), deviceHandle);
}

extern "C" void gea_webgpu_pass_begin()
{
	g_passStage.colors.clear();
	g_passStage.depth = WGPU_RENDER_PASS_DEPTH_STENCIL_ATTACHMENT_INIT;
	g_passStage.hasDepth = false;
}

extern "C" void gea_webgpu_pass_color_attachment(double viewHandle, double resolveTargetHandle, double loadOp, double storeOp, double clearR, double clearG,
                                                 double clearB, double clearA, double depthSlice)
{
	WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
	attachment.view = viewOf(viewHandle);
	attachment.resolveTarget = viewOf(resolveTargetHandle);
	attachment.loadOp = static_cast<WGPULoadOp>(static_cast<int>(loadOp));
	attachment.storeOp = static_cast<WGPUStoreOp>(static_cast<int>(storeOp));
	attachment.clearValue = WGPUColor{clearR, clearG, clearB, clearA};
	attachment.depthSlice = depthSlice < 0 ? WGPU_DEPTH_SLICE_UNDEFINED : u32(depthSlice);
	g_passStage.colors.push_back(attachment);
}

extern "C" void gea_webgpu_pass_depth_attachment(double viewHandle, double depthLoadOp, double depthStoreOp, double depthClearValue, double depthReadOnly,
                                                 double stencilLoadOp, double stencilStoreOp, double stencilClearValue, double stencilReadOnly)
{
	g_passStage.hasDepth = true;
	g_passStage.depth.view = viewOf(viewHandle);
	g_passStage.depth.depthLoadOp = static_cast<WGPULoadOp>(static_cast<int>(depthLoadOp));
	g_passStage.depth.depthStoreOp = static_cast<WGPUStoreOp>(static_cast<int>(depthStoreOp));
	g_passStage.depth.depthClearValue = static_cast<float>(depthClearValue);
	g_passStage.depth.depthReadOnly = flag(depthReadOnly);
	g_passStage.depth.stencilLoadOp = static_cast<WGPULoadOp>(static_cast<int>(stencilLoadOp));
	g_passStage.depth.stencilStoreOp = static_cast<WGPUStoreOp>(static_cast<int>(stencilStoreOp));
	g_passStage.depth.stencilClearValue = u32(stencilClearValue);
	g_passStage.depth.stencilReadOnly = flag(stencilReadOnly);
}

extern "C" double gea_webgpu_encoder_begin_render_pass(double encoderHandle, std::string label)
{
	WGPUCommandEncoder encoder = encoderOf(encoderHandle);
	if (!encoder) return 0;
	WGPURenderPassDescriptor descriptor = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	descriptor.colorAttachmentCount = g_passStage.colors.size();
	descriptor.colorAttachments = g_passStage.colors.empty() ? nullptr : g_passStage.colors.data();
	descriptor.depthStencilAttachment = g_passStage.hasDepth ? &g_passStage.depth : nullptr;
	return store(Kind::RenderPass, wgpuCommandEncoderBeginRenderPass(encoder, &descriptor));
}

extern "C" double gea_webgpu_encoder_begin_compute_pass(double encoderHandle, std::string label)
{
	WGPUCommandEncoder encoder = encoderOf(encoderHandle);
	if (!encoder) return 0;
	WGPUComputePassDescriptor descriptor = WGPU_COMPUTE_PASS_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	return store(Kind::ComputePass, wgpuCommandEncoderBeginComputePass(encoder, &descriptor));
}

extern "C" void gea_webgpu_encoder_copy_buffer_to_buffer(double encoderHandle, double source, double sourceOffset, double destination,
                                                         double destinationOffset, double size)
{
	WGPUCommandEncoder encoder = encoderOf(encoderHandle);
	WGPUBuffer from = bufferOf(source);
	WGPUBuffer to = bufferOf(destination);
	if (!encoder || !from || !to) return;
	wgpuCommandEncoderCopyBufferToBuffer(encoder, from, u64(sourceOffset), to, u64(destinationOffset), u64(size));
}

extern "C" void gea_webgpu_encoder_copy_buffer_to_texture(double encoderHandle, double bufferHandle, double offset, double bytesPerRow, double rowsPerImage,
                                                          double textureHandle, double mipLevel, double originX, double originY, double originZ, double aspect,
                                                          double width, double height, double depthOrArrayLayers)
{
	WGPUCommandEncoder encoder = encoderOf(encoderHandle);
	WGPUBuffer buffer = bufferOf(bufferHandle);
	WGPUTexture texture = textureOf(textureHandle);
	if (!encoder || !buffer || !texture) return;
	WGPUTexelCopyBufferInfo source = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
	source.buffer = buffer;
	source.layout.offset = u64(offset);
	source.layout.bytesPerRow = u32(bytesPerRow);
	source.layout.rowsPerImage = rowsPerImage <= 0 ? WGPU_COPY_STRIDE_UNDEFINED : u32(rowsPerImage);
	WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	destination.texture = texture;
	destination.mipLevel = u32(mipLevel);
	destination.origin = WGPUOrigin3D{u32(originX), u32(originY), u32(originZ)};
	destination.aspect = static_cast<WGPUTextureAspect>(static_cast<int>(aspect));
	const WGPUExtent3D extent{u32(width), u32(height), depthOrArrayLayers <= 0 ? 1u : u32(depthOrArrayLayers)};
	wgpuCommandEncoderCopyBufferToTexture(encoder, &source, &destination, &extent);
}

extern "C" void gea_webgpu_encoder_copy_texture_to_buffer(double encoderHandle, double textureHandle, double mipLevel, double originX, double originY,
                                                          double originZ, double aspect, double bufferHandle, double offset, double bytesPerRow,
                                                          double rowsPerImage, double width, double height, double depthOrArrayLayers)
{
	WGPUCommandEncoder encoder = encoderOf(encoderHandle);
	WGPUBuffer buffer = bufferOf(bufferHandle);
	WGPUTexture texture = textureOf(textureHandle);
	if (!encoder || !buffer || !texture) return;
	WGPUTexelCopyTextureInfo source = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
	source.texture = texture;
	source.mipLevel = u32(mipLevel);
	source.origin = WGPUOrigin3D{u32(originX), u32(originY), u32(originZ)};
	source.aspect = static_cast<WGPUTextureAspect>(static_cast<int>(aspect));
	WGPUTexelCopyBufferInfo destination = WGPU_TEXEL_COPY_BUFFER_INFO_INIT;
	destination.buffer = buffer;
	destination.layout.offset = u64(offset);
	destination.layout.bytesPerRow = u32(bytesPerRow);
	destination.layout.rowsPerImage = rowsPerImage <= 0 ? WGPU_COPY_STRIDE_UNDEFINED : u32(rowsPerImage);
	const WGPUExtent3D extent{u32(width), u32(height), depthOrArrayLayers <= 0 ? 1u : u32(depthOrArrayLayers)};
	wgpuCommandEncoderCopyTextureToBuffer(encoder, &source, &destination, &extent);
}

extern "C" double gea_webgpu_encoder_finish(double encoderHandle, std::string label)
{
	WGPUCommandEncoder encoder = encoderOf(encoderHandle);
	if (!encoder) return 0;
	WGPUCommandBufferDescriptor descriptor = WGPU_COMMAND_BUFFER_DESCRIPTOR_INIT;
	descriptor.label = labelView(label);
	Slot &slot = g_slots[liveIndex(encoderHandle) - 1];
	if (slot.consumed) return 0;
	slot.consumed = true;
	const double owner = slot.device;
	return store(Kind::CommandBuffer, wgpuCommandEncoderFinish(encoder, &descriptor), owner);
}

// --- render pass ---------------------------------------------------------------------------------------------------

extern "C" void gea_webgpu_render_pass_set_pipeline(double passHandle, double pipelineHandle)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	WGPURenderPipeline pipeline = renderPipelineOf(pipelineHandle);
	if (pass && pipeline) wgpuRenderPassEncoderSetPipeline(pass, pipeline);
}

extern "C" void gea_webgpu_render_pass_set_bind_group(double passHandle, double index, double bindGroupHandle)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	if (pass) wgpuRenderPassEncoderSetBindGroup(pass, u32(index), bindGroupOf(bindGroupHandle), 0, nullptr);
}

extern "C" void gea_webgpu_render_pass_set_vertex_buffer(double passHandle, double slot, double bufferHandle, double offset, double size)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	if (pass) wgpuRenderPassEncoderSetVertexBuffer(pass, u32(slot), bufferOf(bufferHandle), u64(offset), sizeOrWhole(size));
}

extern "C" void gea_webgpu_render_pass_set_index_buffer(double passHandle, double bufferHandle, double format, double offset, double size)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	WGPUBuffer buffer = bufferOf(bufferHandle);
	if (pass && buffer) {
		wgpuRenderPassEncoderSetIndexBuffer(pass, buffer, static_cast<WGPUIndexFormat>(static_cast<int>(format)), u64(offset), sizeOrWhole(size));
	}
}

extern "C" void gea_webgpu_render_pass_draw(double passHandle, double vertexCount, double instanceCount, double firstVertex, double firstInstance)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	if (pass) wgpuRenderPassEncoderDraw(pass, u32(vertexCount), instanceCount <= 0 ? 1u : u32(instanceCount), u32(firstVertex), u32(firstInstance));
}

extern "C" void gea_webgpu_render_pass_draw_indexed(double passHandle, double indexCount, double instanceCount, double firstIndex, double baseVertex,
                                                    double firstInstance)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	if (pass) {
		wgpuRenderPassEncoderDrawIndexed(pass, u32(indexCount), instanceCount <= 0 ? 1u : u32(instanceCount), u32(firstIndex),
		                                 static_cast<std::int32_t>(baseVertex), u32(firstInstance));
	}
}

extern "C" void gea_webgpu_render_pass_set_viewport(double passHandle, double x, double y, double width, double height, double minDepth, double maxDepth)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	if (pass) {
		wgpuRenderPassEncoderSetViewport(pass, static_cast<float>(x), static_cast<float>(y), static_cast<float>(width), static_cast<float>(height),
		                                 static_cast<float>(minDepth), static_cast<float>(maxDepth));
	}
}

extern "C" void gea_webgpu_render_pass_set_scissor_rect(double passHandle, double x, double y, double width, double height)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	if (pass) wgpuRenderPassEncoderSetScissorRect(pass, u32(x), u32(y), u32(width), u32(height));
}

extern "C" void gea_webgpu_render_pass_set_blend_constant(double passHandle, double r, double g, double b, double a)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	if (!pass) return;
	const WGPUColor color{r, g, b, a};
	wgpuRenderPassEncoderSetBlendConstant(pass, &color);
}

extern "C" void gea_webgpu_render_pass_set_stencil_reference(double passHandle, double reference)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	if (pass) wgpuRenderPassEncoderSetStencilReference(pass, u32(reference));
}

extern "C" void gea_webgpu_render_pass_end(double passHandle)
{
	WGPURenderPassEncoder pass = renderPassOf(passHandle);
	if (pass) wgpuRenderPassEncoderEnd(pass);
}

// --- compute pass ---------------------------------------------------------------------------------------------------

extern "C" void gea_webgpu_compute_pass_set_pipeline(double passHandle, double pipelineHandle)
{
	WGPUComputePassEncoder pass = computePassOf(passHandle);
	WGPUComputePipeline pipeline = computePipelineOf(pipelineHandle);
	if (pass && pipeline) wgpuComputePassEncoderSetPipeline(pass, pipeline);
}

extern "C" void gea_webgpu_compute_pass_set_bind_group(double passHandle, double index, double bindGroupHandle)
{
	WGPUComputePassEncoder pass = computePassOf(passHandle);
	if (pass) wgpuComputePassEncoderSetBindGroup(pass, u32(index), bindGroupOf(bindGroupHandle), 0, nullptr);
}

extern "C" void gea_webgpu_compute_pass_dispatch_workgroups(double passHandle, double x, double y, double z)
{
	WGPUComputePassEncoder pass = computePassOf(passHandle);
	if (pass) wgpuComputePassEncoderDispatchWorkgroups(pass, u32(x), y <= 0 ? 1u : u32(y), z <= 0 ? 1u : u32(z));
}

extern "C" void gea_webgpu_compute_pass_end(double passHandle)
{
	WGPUComputePassEncoder pass = computePassOf(passHandle);
	if (pass) wgpuComputePassEncoderEnd(pass);
}

// --- queue -------------------------------------------------------------------------------------------------------------

extern "C" bool gea_webgpu_queue_submit_batch_bytes(double queueHandle, const double *handles, std::size_t count)
{
	WGPUQueue queue = queueOf(queueHandle);
	if (!queue || (count && !handles) || count > g_slots.size()) return false;
	const double owner = g_slots[liveIndex(queueHandle) - 1].device;
	if (!deviceOf(owner)) return false;

	// Validate the full submission before consuming any handle. The common
	// single-buffer path keeps the pointer on the stack.
	WGPUCommandBuffer single = nullptr;
	std::vector<WGPUCommandBuffer> batch;
	std::unordered_set<std::size_t> seen;
	if (count > 1) batch.reserve(count);
	for (std::size_t i = 0; i < count; ++i) {
		const auto index = liveIndex(handles[i]);
		if (!index || (count > 1 && !seen.insert(index).second)) return false;
		const Slot &slot = g_slots[index - 1];
		if (slot.kind != Kind::CommandBuffer || slot.device != owner || slot.consumed) return false;
		single = static_cast<WGPUCommandBuffer>(slot.object);
		if (count > 1) batch.push_back(single);
	}
	for (std::size_t i = 0; i < count; ++i) g_slots[liveIndex(handles[i]) - 1].consumed = true;
	wgpuQueueSubmit(queue, count, count == 1 ? &single : batch.data());
	return true;
}

extern "C" bool gea_webgpu_queue_submit(double queueHandle, double commandBufferHandle)
{
	return gea_webgpu_queue_submit_batch_bytes(queueHandle, &commandBufferHandle, 1);
}

extern "C" bool gea_webgpu_queue_work_done(double queueHandle)
{
	WGPUQueue queue = queueOf(queueHandle);
	if (!queue) return false;

	struct Result {
		bool done = false;
		bool ok = false;
	} result;

	WGPUQueueWorkDoneCallbackInfo info = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
	info.mode = WGPUCallbackMode_AllowProcessEvents;
	info.userdata1 = &result;
	info.callback = [](WGPUQueueWorkDoneStatus status, WGPUStringView message, void *userdata1, void *) {
		auto *out = static_cast<Result *>(userdata1);
		out->ok = status == WGPUQueueWorkDoneStatus_Success;
		if (!out->ok) recordError("onSubmittedWorkDone", message);
		out->done = true;
	};
	wgpuQueueOnSubmittedWorkDone(queue, info);
	pumpUntil(result.done);
	return result.ok;
}

// --- lifetime ------------------------------------------------------------------------------------------------------------

extern "C" void gea_webgpu_release(double handle)
{
	const auto index = liveIndex(handle);
	if (!index) return;
	Slot &slot = g_slots[index - 1];
	switch (slot.kind) {
	case Kind::Instance:
		if (slot.object == g_instance) g_instance = nullptr;
		wgpuInstanceRelease(static_cast<WGPUInstance>(slot.object));
		break;
	case Kind::Surface:
		gea_webgpu_surface_unconfigure(handle);
		slot.surface.reset();
		wgpuSurfaceRelease(static_cast<WGPUSurface>(slot.object));
		break;
	case Kind::Adapter: wgpuAdapterRelease(static_cast<WGPUAdapter>(slot.object)); break;
	case Kind::Device:
		wgpuDeviceRelease(static_cast<WGPUDevice>(slot.object));
		wgpuAdapterRelease(slot.deviceAdapter);
		slot.deviceAdapter = nullptr;
		break;
	case Kind::Queue: wgpuQueueRelease(static_cast<WGPUQueue>(slot.object)); break;
	case Kind::Buffer:
		slot.mapped.reset();
		wgpuBufferRelease(static_cast<WGPUBuffer>(slot.object));
		break;
	case Kind::Texture: wgpuTextureRelease(static_cast<WGPUTexture>(slot.object)); break;
	case Kind::TextureView: wgpuTextureViewRelease(static_cast<WGPUTextureView>(slot.object)); break;
	case Kind::Sampler: wgpuSamplerRelease(static_cast<WGPUSampler>(slot.object)); break;
	case Kind::ShaderModule: wgpuShaderModuleRelease(static_cast<WGPUShaderModule>(slot.object)); break;
	case Kind::BindGroupLayout: wgpuBindGroupLayoutRelease(static_cast<WGPUBindGroupLayout>(slot.object)); break;
	case Kind::BindGroup: wgpuBindGroupRelease(static_cast<WGPUBindGroup>(slot.object)); break;
	case Kind::PipelineLayout: wgpuPipelineLayoutRelease(static_cast<WGPUPipelineLayout>(slot.object)); break;
	case Kind::RenderPipeline: wgpuRenderPipelineRelease(static_cast<WGPURenderPipeline>(slot.object)); break;
	case Kind::ComputePipeline: wgpuComputePipelineRelease(static_cast<WGPUComputePipeline>(slot.object)); break;
	case Kind::CommandEncoder: wgpuCommandEncoderRelease(static_cast<WGPUCommandEncoder>(slot.object)); break;
	case Kind::CommandBuffer: wgpuCommandBufferRelease(static_cast<WGPUCommandBuffer>(slot.object)); break;
	case Kind::RenderPass: wgpuRenderPassEncoderRelease(static_cast<WGPURenderPassEncoder>(slot.object)); break;
	case Kind::ComputePass: wgpuComputePassEncoderRelease(static_cast<WGPUComputePassEncoder>(slot.object)); break;
	case Kind::None: break;
	}
	slot.object = nullptr;
	slot.kind = Kind::None;
	// Never wrap a generation back to a previously issued handle.
	if (slot.generation < kLastGeneration) {
		++slot.generation;
		g_free.push_back(index - 1);
	}
}
