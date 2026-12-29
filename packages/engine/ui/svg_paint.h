// SPDX-License-Identifier: Apache-2.0
#pragma once

// Paints svg_geometry.h coverage onto a Canvas: the per-core raster scratch and
// the row blender every vector painter shares (<svg>, Lottie). Header-only, so
// each painter's source file builds it with no manifest change.

#include "canvas.h"
#include "svg_geometry.h"

#include <algorithm>
#include <climits>
#include <cstdint>

#if __has_include("freertos/FreeRTOS.h")
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#define GEA_SVG_HAS_FREERTOS 1
#else
#define GEA_SVG_HAS_FREERTOS 0
#endif
#if __has_include("pico.h")
#include "pico.h"
#define GEA_SVG_HAS_PICO 1
#else
#define GEA_SVG_HAS_PICO 0
#endif

namespace gea::embedded::ui::svg {

inline int scratchBank()
{
#if GEA_SVG_HAS_FREERTOS
	return xPortGetCoreID() & 1;
#elif GEA_SVG_HAS_PICO
	return get_core_num() & 1;
#else
	return 0;
#endif
}

// Raster scratch per bank. Banks 0/1 belong to the two cores' inline paints,
// which may run at once when the renderer replays a large dirty region in two
// bands (canvas.cpp's occlusion banks follow the same rule); bank 2 belongs to
// the svg paint worker. Painters on one core run one after another, so <svg>
// and Lottie share a bank and its ~9 KB of internal RAM.
struct RasterBank {
	Rasterizer raster;
	ScratchVector<std::uint8_t> row;
};

inline RasterBank &rasterBank(int bank)
{
	static RasterBank banks[3];
	return banks[bank];
}

// Blends a shape's coverage straight into the canvas rows. The rasterizer
// hands over many short runs per row (every anti-aliased edge is one), so each
// run is blended here, inline, into a row pointer fetched once per row: on an
// ESP32-S3 one canvas call costs ~250 cycles before it touches a pixel, more
// than a typical edge run. Rows the canvas cannot expose directly (rotated,
// packed, global alpha) go through its per-run entry points instead. Dirty
// marking is one box for the whole shape.
struct RowSink {
	using Pixel = gea::framework::graphics::pixel::native_t;
	gea::framework::graphics::Canvas *canvas;
	Pixel color;
	int ox, oy;
	int rowY = INT_MIN;
	Pixel *row = nullptr;
	int cx0 = 0, cx1 = -1;
	int dx0 = INT_MAX, dy0 = INT_MAX, dx1 = INT_MIN, dy1 = INT_MIN;
	Pixel lastBg = 0, lastOut = 0;
	int lastA = -1;

	bool select(int y)
	{
		if (y != rowY) {
			rowY = y;
			row = canvas->directRow(y, &cx0, &cx1);
		}
		return row != nullptr;
	}
	void touched(int y, int a, int b)
	{
		if (a < dx0) dx0 = a;
		if (b > dx1) dx1 = b;
		if (y < dy0) dy0 = y;
		if (y > dy1) dy1 = y;
	}
	Pixel blendOne(Pixel bg, int a)
	{
		if (bg != lastBg || a != lastA) {
			lastBg = bg;
			lastA = a;
			lastOut = gea::framework::graphics::pixel::blendNative(color, bg, a);
		}
		return lastOut;
	}
	void span(int y, int x, int count, std::uint8_t cov)
	{
		y += oy;
		x += ox;
		if (!select(y)) {
			canvas->blendCoverageSpan(y, x, count, cov, color, false);
			touched(y, x, x + count - 1);
			return;
		}
		const int a = std::max(x, cx0), b = std::min(x + count - 1, cx1);
		if (a > b) return;
		Pixel *p = row + a;
		const int n = b - a + 1;
		if (cov == 255) {
			std::fill_n(p, n, color);
		} else {
			for (int i = 0; i < n; ++i) p[i] = blendOne(p[i], cov);
		}
		touched(y, a, b);
	}
	void coverage(int y, int x, const std::uint8_t *cov, int count)
	{
		y += oy;
		x += ox;
		if (!select(y)) {
			canvas->blendCoverageRow(y, x, count, cov, color, false);
			touched(y, x, x + count - 1);
			return;
		}
		int a = x, b = x + count - 1;
		if (a < cx0) a = cx0;
		if (b > cx1) b = cx1;
		if (a > b) return;
		for (int px = a; px <= b; ++px) {
			const int c = cov[px - x];
			if (c == 0) continue;
			row[px] = c == 255 ? color : blendOne(row[px], c);
		}
		touched(y, a, b);
	}
	void markDirty()
	{
		if (dx0 <= dx1 && dy0 <= dy1) canvas->markDirty(dx0, dy0, dx1, dy1);
	}
};

// Rasterizes `edges` over the pixel rectangle [x0,x1) x [y0,y1), already
// clipped, in the sink's one colour. Not a template, so every painter shares
// one copy of the hot loop (in IRAM on ESP32).
GEA_SVG_HOT inline void paintSolid(RowSink &sink, int bank, const EdgeList &edges, int x0, int y0, int x1, int y1,
                                   bool evenOdd, float alpha)
{
	RasterBank &scratch = rasterBank(bank);
	int top, bottom;
	sink.canvas->currentClip(nullptr, &top, nullptr, &bottom);
	fillCoverage(
	    scratch.raster, scratch.row, edges, x0, y0, x1, y1, evenOdd, alpha,
	    [&](int y, int x, const std::uint8_t *cov, int count) { sink.coverage(y, x, cov, count); },
	    [&](int y, int x, int count, std::uint8_t cov) { sink.span(y, x, count, cov); }, top - sink.oy, bottom + 1 - sink.oy);
}

}  // namespace gea::embedded::ui::svg
