// gea extensions to the WebGPU API: names three.js r187 and the WebGPU specification do not have. Not an
// upstream module. The Direct3D 12 WebGPU layer (desktop/d3d12/webgpu-types.mts) implements them; WebGPUTypes.ts
// stays the specification's API, and these types extend it without changing it.
//
// - feature names 'gea-ray-query', 'gea-dlss' and 'gea-multi-draw-indirect';
// - gea-ray-query: an acceleration structure, its bind group layout entry (`accelerationStructure`) and its binding
//   resource, traced in WGSL with `enable wgpu_ray_query;` (`acceleration_structure`, `ray_query`);
// - the device descriptor and adapter view WebGPUBackend requests a device with when the application names gea
//   features (`geaRequiredFeatures`).

import type {
	GPUBindGroupEntry, GPUBindGroupLayoutEntry, GPUBindingResource, GPUDevice, GPUDeviceDescriptor, GPUFeatureName,
	GPUObjectBase
} from './WebGPUTypes.js';

/** gea extension: the non-standard features of the Direct3D 12 WebGPU layer. */
export type GeaGPUFeatureName = 'gea-ray-query' | 'gea-dlss' | 'gea-multi-draw-indirect';

/** A feature an application may require of the device: the specification's names and the gea ones. */
export type GeaRequiredFeatureName = GPUFeatureName | GeaGPUFeatureName;

/**
 * gea-ray-query: a top-level acceleration structure (an HLSL RaytracingAccelerationStructure on Direct3D 12),
 * created with the device's `createAccelerationStructure()`. Bound as `accelerationStructure`.
 */
export interface GeaGPUAccelerationStructure extends GPUObjectBase {
	/** Rebuild from the same buffers, for geometry that changed. */
	rebuild(): void;
	destroy(): void;
}

/** gea-ray-query: the layout of an acceleration-structure binding (no members, like GPUExternalTextureBindingLayout). */
export interface GeaGPUAccelerationStructureBindingLayout {}

/** A bind group layout entry that may hold a gea-ray-query `accelerationStructure`. */
export interface GeaGPUBindGroupLayoutEntry extends GPUBindGroupLayoutEntry {
	accelerationStructure?: GeaGPUAccelerationStructureBindingLayout;
}

/** A binding resource, or a gea-ray-query acceleration structure. */
export type GeaGPUBindingResource = GPUBindingResource | GeaGPUAccelerationStructure;

/** A bind group entry whose resource may be a gea-ray-query acceleration structure. */
export interface GeaGPUBindGroupEntry extends Omit<GPUBindGroupEntry, 'resource'> {
	resource: GeaGPUBindingResource;
}

/** A device descriptor whose required features may name gea features. */
export interface GeaGPUDeviceDescriptor extends Omit<GPUDeviceDescriptor, 'requiredFeatures'> {
	requiredFeatures?: Iterable<GeaRequiredFeatureName>;
}

/**
 * The view of GPUAdapter.requestDevice() WebGPUBackend requests a device through. A specification GPUAdapter is
 * assignable to it (a method parameter is compared both ways); a host that does not know a gea name rejects the
 * request, as the specification has it for any unknown feature.
 */
export interface GeaGPUAdapterRequest {
	requestDevice( descriptor?: GeaGPUDeviceDescriptor ): Promise<GPUDevice>;
}
