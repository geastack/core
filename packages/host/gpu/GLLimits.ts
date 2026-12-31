// SPDX-License-Identifier: Apache-2.0

// Exposed by the WebGL 2 context and by GeaRenderer on this same device.
// Multisample support belongs to the individual target implementation.
export const deviceLimits = {
	maxTextures: 16,
	maxVertexTextures: 16,
	maxTextureSize: 16384,
	maxCubemapSize: 16384,
	maxAttributes: 32,
	maxVertexUniforms: 4096,
	maxVaryings: 32,
	maxFragmentUniforms: 4096,
	maxAnisotropy: 16
};
