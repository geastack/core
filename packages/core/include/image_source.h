// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "pixel.h"
#include <cstddef>
#include <cstdint>

namespace gea::framework::graphics {

// Borrowed for the lifetime of the image slot. Every scanline is contiguous,
// even when adjacent scanlines belong to different allocations.
struct ImageRow {
	const pixel::native_t *pixels;
	const std::uint8_t *alpha;

	std::uint8_t opacity(int x) const { return alpha ? alpha[x] : 255; }
};

struct ImageSource {
	const pixel::native_t *pixels;
	const std::uint8_t *alpha;
	const ImageRow *rows;

	explicit operator bool() const { return pixels || rows; }
	bool hasAlpha() const { return pixels ? alpha != nullptr : rows && rows[0].alpha; }
	const pixel::native_t *identity() const { return pixels || !rows ? pixels : rows[0].pixels; }
	ImageRow row(int y, int width) const
	{
		if (!pixels) return rows[y];
		auto offset = std::size_t(y) * width;
		return {pixels + offset, alpha ? alpha + offset : nullptr};
	}
};

}  // namespace gea::framework::graphics
