// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "svg_document.h"
extern "C" int stbi_info_from_memory(const unsigned char *, int, int *, int *, int *);
extern "C" unsigned char *stbi_load_from_memory(const unsigned char *, int, int *, int *, int *, int);
extern "C" void stbi_image_free(void *);

namespace gea::embedded::ui::svg::document {
inline bool decodeBitmap(const std::vector<unsigned char> &bytes, int &width, int &height, Layer &pixels) {
	int components = 0;
	if (bytes.empty() || bytes.size() > 1048576 ||
		!stbi_info_from_memory(bytes.data(), int(bytes.size()), &width, &height, &components) || width <= 0 ||
		height <= 0 || width > 8192 || height > 8192 || width * height > 4194304)
		return false;
	auto *rgba = stbi_load_from_memory(bytes.data(), int(bytes.size()), &width, &height, &components, 4);
	if (!rgba)
		return false;
	static_assert(sizeof(Pixel) == 4);
	pixels.resize(width * height);
	std::memcpy(pixels.data(), rgba, pixels.size() * 4);
	stbi_image_free(rgba);
	return true;
}
} // namespace gea::embedded::ui::svg::document
