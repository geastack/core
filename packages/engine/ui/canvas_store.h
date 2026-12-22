// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "canvas.h"

#include <cstdint>

namespace gea::embedded::ui {

enum class CanvasSurfaceMode : std::uint8_t {
	OwnedBitmap,
	DisplayFramebuffer
};

struct CanvasSurfaceState {
	int nodeId = -1;
	CanvasSurfaceMode mode = CanvasSurfaceMode::OwnedBitmap;
	gea::framework::graphics::Canvas localCanvas;
	gea::framework::graphics::Canvas *activeCanvas = nullptr;
	gea::framework::graphics::pixel::native_t *pixels = nullptr;
	int width = 0;
	int height = 0;
	int explicitWidth = 0;
	int explicitHeight = 0;
	std::uint32_t redraws = 0;
	CanvasSurfaceState *next = nullptr;

#if GEA_PIXEL_FORMAT_IS_8888
	const std::uint8_t *syncAlpha(bool full = false)
	{
		if (!ownsPixels()) return nullptr;
		auto *plane = reinterpret_cast<std::uint8_t *>(pixels + std::size_t(width) * height);
		int x0 = 0, y0 = 0, x1 = width - 1, y1 = height - 1;
		if (!full && !localCanvas.dirty(&x0, &y0, &x1, &y1)) return plane;
		for (int y = y0; y <= y1; ++y)
			for (int x = x0; x <= x1; ++x) {
				const auto i = std::size_t(y) * width + x;
				int r, g, b, a;
				gea::framework::graphics::pixel::unpackNative8(pixels[i], &r, &g, &b, &a);
				plane[i] = static_cast<std::uint8_t>(a);
			}
		return plane;
	}
#endif
	bool ownsPixels() const;
	bool displayBacked() const;
	gea::framework::graphics::Canvas *canvas();
	const gea::framework::graphics::Canvas *canvas() const;
};

class CanvasStore {
public:
	CanvasSurfaceState *find(int nodeId);
	const CanvasSurfaceState *find(int nodeId) const;
	CanvasSurfaceState *ensure(int nodeId);
	gea::framework::graphics::Canvas *bindOwned(CanvasSurfaceState &surface, int width, int height);
	void markDisplayFramebuffer(CanvasSurfaceState &surface, int width, int height);
	gea::framework::graphics::Canvas *bindDisplayFramebuffer(CanvasSurfaceState &surface,
	                                                         gea::framework::graphics::Canvas &displayCanvas);
	void remove(int nodeId);
	void clear();

	template <typename Fn>
	void forEach(Fn fn)
	{
		for (auto *surface = head_; surface; surface = surface->next) fn(*surface);
	}

	template <typename Fn>
	void forEach(Fn fn) const
	{
		for (const auto *surface = head_; surface; surface = surface->next) fn(*surface);
	}

private:
	CanvasSurfaceState *head_ = nullptr;
};

}  // namespace gea::embedded::ui
