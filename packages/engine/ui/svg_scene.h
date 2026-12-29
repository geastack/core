// SPDX-License-Identifier: Apache-2.0
#pragma once

// The SVG scene's geometry and paint pipeline. Both the DOM walker and
// compiled animation tracks feed device-space paths to these operations.
#include "svg_paint.h"

namespace gea::embedded::ui::svg {

// A linearGradient paint: its vector (svg-local pixels, or fractions of the
// shape's box with bboxUnits) and up to kMaxStops stops, opacity folded in.
struct GradientPaint {
	static constexpr int kMaxStops = 8;
	bool bboxUnits = true;
	float x1 = 0, y1 = 0, x2 = 1, y2 = 0;
	int stops = 0;
	float offset[kMaxStops] = {};
	Color color[kMaxStops];
	float alpha[kMaxStops] = {};
};

struct ResolvedPaint {
	bool on = false;
	gea::framework::graphics::pixel::native_t color = 0;
	float alpha = 1.0f;
	bool gradient = false;
	GradientPaint grad;
};

struct Item {
	int node = -1;
	Path geometry;
	EdgeList fillEdges, strokeEdges;  // what paint rasterizes, built once per scene
	ResolvedPaint fill, stroke;
	bool evenOdd = false;
	bool hittable = true;
	float halfStroke = 0.0f;
	StrokeStyle strokeStyle;
	Bounds fillBounds, strokeBounds;
	// Everything the geometry and edges depend on (attributes, transform,
	// stroke style): an unchanged item keeps them across scene rebuilds, so a
	// frame that moves one shape re-flattens only that shape.
	std::uint64_t geometryKey = 0;
	// The key without the node's attributes: two builds of one node with the
	// same styleKey differ only in their path, so damage is the path's diff.
	std::uint64_t styleKey = 0;
	// The transform's translation when the geometry was built. The key leaves
	// translation out, so a shape that only moved (a scrolling chart) shifts
	// its edges instead of re-flattening and re-stroking.
	float tx = 0.0f, ty = 0.0f;
	// Inline SVG <text> payload. Stored in the same `Scene::items` list so
	// text paints, hit-tests, and damages in exact document order alongside
	// shapes. Note: arbitrary-angle rotated SVG <text> is not supported yet
	// (`Canvas::drawText*` is axis-aligned); scale and translation are honored.
	bool isText = false;
	std::string text;
	float textX = 0.0f, textY = 0.0f;
	int fontSizePx = 12;
	int fontFamilyId = -1;
};


template <class Builder, class Scratch, class Trim>
inline void buildItemEdges(Item &item, const Path &path, Builder &builder, Scratch &scratch, Trim &&trim)
{
	item.fillBounds = {};
	item.strokeBounds = {};
	item.fillEdges.clear();
	item.strokeEdges.clear();
	if (item.stroke.on && item.strokeStyle.width > 0) {
		strokePathEdges(path, item.strokeStyle, item.strokeEdges, item.strokeBounds, builder, scratch, trim);
		item.halfStroke = item.strokeStyle.width / 2;
	}
	if (item.fill.on) {
		item.fillBounds.add(path.contours);
		buildEdges(path.contours, item.fillEdges, builder);
	}
}

GEA_SVG_HOT inline void paintCoverage(gea::framework::graphics::Canvas *canvas, int bank, bool markDirty, const EdgeList &edges,
                   const Bounds &bounds, bool evenOdd, const ResolvedPaint &paint, int ox, int oy, int cx0, int cy0,
                   int cx1, int cy1)
{
	if (!canvas || bounds.empty()) return;
	// Pixel rectangle in svg-local coordinates, clipped to the canvas clip.
	const int x0 = std::max(static_cast<int>(std::floor(bounds.x0)) - 1, cx0 - ox);
	const int y0 = std::max(static_cast<int>(std::floor(bounds.y0)) - 1, cy0 - oy);
	const int x1 = std::min(static_cast<int>(std::ceil(bounds.x1)) + 1, cx1 - ox);
	const int y1 = std::min(static_cast<int>(std::ceil(bounds.y1)) + 1, cy1 - oy);
	Rasterizer &raster = rasterBank(bank).raster;
	ScratchVector<std::uint8_t> &row = rasterBank(bank).row;
	RowSink sink{canvas, paint.color, ox, oy};
	if (paint.gradient) {
		// A 256-step table along the gradient vector: colour and alpha per step.
		const GradientPaint &g = paint.grad;
		float gx1 = g.x1, gy1 = g.y1, gx2 = g.x2, gy2 = g.y2;
		if (g.bboxUnits) {
			const float bw = bounds.x1 - bounds.x0, bh = bounds.y1 - bounds.y0;
			gx1 = bounds.x0 + g.x1 * bw; gx2 = bounds.x0 + g.x2 * bw;
			gy1 = bounds.y0 + g.y1 * bh; gy2 = bounds.y0 + g.y2 * bh;
		}
		const float vx = gx2 - gx1, vy = gy2 - gy1;
		const float len2 = vx * vx + vy * vy;
		RowSink::Pixel lutColor[256];
		std::uint8_t lutAlpha[256];
		for (int i = 0; i < 256; ++i) {
			const float t = i / 255.0f;
			int k = 0;
			while (k + 1 < g.stops && g.offset[k + 1] <= t) ++k;
			float r, gg, b, a;
			if (k + 1 >= g.stops || t <= g.offset[0]) {
				const int s = t <= g.offset[0] ? 0 : k;
				r = g.color[s].r; gg = g.color[s].g; b = g.color[s].b; a = g.alpha[s];
			} else {
				const float span = g.offset[k + 1] - g.offset[k];
				const float f = span > 0 ? (t - g.offset[k]) / span : 1.0f;
				r = g.color[k].r + (g.color[k + 1].r - g.color[k].r) * f;
				gg = g.color[k].g + (g.color[k + 1].g - g.color[k].g) * f;
				b = g.color[k].b + (g.color[k + 1].b - g.color[k].b) * f;
				a = g.alpha[k] + (g.alpha[k + 1] - g.alpha[k]) * f;
			}
			lutColor[i] = gea::framework::graphics::pixel::nativeColor(static_cast<std::uint8_t>(r + 0.5f), static_cast<std::uint8_t>(gg + 0.5f),
			                                                         static_cast<std::uint8_t>(b + 0.5f));
			lutAlpha[i] = static_cast<std::uint8_t>(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f);
		}
		auto stepAt = [&](float px, float py) {
			if (len2 <= 1e-6f) return 255;
			const float t = std::clamp(((px - gx1) * vx + (py - gy1) * vy) / len2, 0.0f, 1.0f);
			return static_cast<int>(t * 255.0f + 0.5f);
		};
		// A vertical vector (LVGL's chart fade) is one step per row; any other
		// direction is evaluated per pixel.
		const bool perRow = std::fabs(vx) * 64.0f <= std::fabs(vy);
		auto use = [&](int step) {
			if (sink.color != lutColor[step]) { sink.color = lutColor[step]; sink.lastA = -1; }
			return lutAlpha[step];
		};
		static ScratchVector<std::uint8_t> scaled[3];
		ScratchVector<std::uint8_t> &tmp = scaled[bank];
		fillCoverage(
		    raster, row, edges, x0, y0, x1, y1, evenOdd, 1.0f,
		    [&](int y, int x, const std::uint8_t *cov, int count) {
			    if (perRow) {
				    const int a = use(stepAt(gx1, y + 0.5f));
				    if (a == 0) return;
				    if (tmp.size() < static_cast<std::size_t>(count)) tmp.resize(count);
				    for (int i = 0; i < count; ++i) tmp[i] = static_cast<std::uint8_t>((cov[i] * a + 127) / 255);
				    sink.coverage(y, x, tmp.data(), count);
				    return;
			    }
			    for (int i = 0; i < count; ++i) {
				    if (!cov[i]) continue;
				    const int a = use(stepAt(x + i + 0.5f, y + 0.5f));
				    const int c = (cov[i] * a + 127) / 255;
				    if (c) sink.span(y, x + i, 1, static_cast<std::uint8_t>(c));
			    }
		    },
		    [&](int y, int x, int count, std::uint8_t cov) {
			    if (perRow) {
				    const int a = use(stepAt(gx1, y + 0.5f));
				    const int c = (cov * a + 127) / 255;
				    if (c) sink.span(y, x, count, static_cast<std::uint8_t>(c));
				    return;
			    }
			    for (int i = 0; i < count; ++i) {
				    const int a = use(stepAt(x + i + 0.5f, y + 0.5f));
				    const int c = (cov * a + 127) / 255;
				    if (c) sink.span(y, x + i, 1, static_cast<std::uint8_t>(c));
			    }
		    });
		if (markDirty) sink.markDirty();
		return;
	}
	paintSolid(sink, bank, edges, x0, y0, x1, y1, evenOdd, std::min(1.0f, paint.alpha));
	if (markDirty) sink.markDirty();
}

inline void paintItem(const Item &item, gea::framework::graphics::Canvas *canvas, int bank, bool markDirty,
                      int ox, int oy, int x0, int y0, int x1, int y1)
{
	if (item.isText) {
		if (!canvas || item.text.empty() || !item.fill.on || item.fillBounds.empty()) return;
		const int bx0 = ox + static_cast<int>(std::floor(item.fillBounds.x0)) - 1;
		const int by0 = oy + static_cast<int>(std::floor(item.fillBounds.y0)) - 1;
		const int bx1 = ox + static_cast<int>(std::ceil(item.fillBounds.x1)) + 1;
		const int by1 = oy + static_cast<int>(std::ceil(item.fillBounds.y1)) + 1;
		if (bx1 <= x0 || bx0 >= x1 || by1 <= y0 || by0 >= y1) return;
		const int alphaByte = std::clamp(static_cast<int>(std::lround(item.fill.alpha * 255.0f)), 0, 255);
		if (alphaByte <= 0) return;
		const std::uint8_t prevAlpha = canvas->globalAlpha();
		const std::uint8_t combinedAlpha = static_cast<std::uint8_t>((static_cast<int>(prevAlpha) * alphaByte) / 255);
		if (combinedAlpha == 0) return;
		canvas->pushClip(x0, y0, x1 - x0, y1 - y0);
		canvas->setGlobalAlpha(combinedAlpha);
		const int dx = ox + static_cast<int>(std::round(item.textX));
		const int dy = oy + static_cast<int>(std::round(item.textY));
		if (item.fontFamilyId >= 0) {
			canvas->drawTextFontFamily(item.text.c_str(), dx, dy, item.fill.color, item.fontFamilyId, item.fontSizePx);
		} else {
			const float scale = std::max(0.5f, static_cast<float>(item.fontSizePx) / 16.0f);
			canvas->drawText(item.text.c_str(), dx, dy, item.fill.color, scale);
		}
		canvas->setGlobalAlpha(prevAlpha);
		canvas->popClip();
		if (markDirty) {
			const int dx0 = std::max(x0, bx0);
			const int dy0 = std::max(y0, by0);
			const int dx1 = std::min(x1, bx1) - 1;
			const int dy1 = std::min(y1, by1) - 1;
			if (dx0 <= dx1 && dy0 <= dy1) canvas->markDirty(dx0, dy0, dx1, dy1);
		}
		return;
	}
	if (item.fill.on)
		paintCoverage(canvas, bank, markDirty, item.fillEdges, item.fillBounds, item.evenOdd, item.fill, ox, oy, x0, y0, x1, y1);
	if (!item.strokeEdges.empty())
		paintCoverage(canvas, bank, markDirty, item.strokeEdges, item.strokeBounds, false, item.stroke, ox, oy, x0, y0, x1, y1);
}


// Compiled paths use the same scene items as DOM paths, with coordinates
// supplied by a decoder instead of the SVG text parser. A paint worker owns
// its scratch and reuses a single edge buffer across fills and strokes.
class ScenePainter {
	struct Workspace {
		Path path;
		std::vector<Contour> pool;
		BasicEdgeBuilder<ExternalAllocator> builder;
		StrokeScratch<ExternalAllocator> stroke;
		Item transient;
	};
	static Workspace &workspace(int bank)
	{
		static Workspace banks[2];
		return banks[bank];
	}
	gea::framework::graphics::Canvas &canvas_;
	int bank_ = scratchBank();
	Workspace &scratch_ = workspace(bank_);
	int x0_, y0_, x1_, y1_;

public:
	explicit ScenePainter(gea::framework::graphics::Canvas &canvas) : canvas_(canvas)
	{
		canvas.currentClip(&x0_, &y0_, &x1_, &y1_);
		++x1_;
		++y1_;
	}

	template <class Decode, class Trim>
	void path(const StrokeStyle &style, bool stroke, bool evenOdd,
	          gea::framework::graphics::pixel::native_t color, float alpha, float tolerance, Decode decode, Trim trim)
	{
		Item &item = scratch_.transient;
		if (item.stroke.on != stroke)
			item.strokeEdges.swap(item.fillEdges);
		item.stroke.on = stroke;
		item.fill.on = !stroke;
		auto &paint = stroke ? item.stroke : item.fill;
		paint.color = color;
		paint.alpha = alpha;
		item.evenOdd = evenOdd;
		item.strokeStyle = style;
		PathBuilder builder(scratch_.path, Matrix{}, tolerance);
		builder.reuseDeviceContours(scratch_.pool);
		decode(builder);
		builder.finish();
		buildItemEdges(item, scratch_.path, scratch_.builder, scratch_.stroke, trim);
		const auto &bounds = stroke ? item.strokeBounds : item.fillBounds;
		if (bounds.empty() || bounds.x1 < x0_ - 1 || bounds.y1 < y0_ - 1 ||
		    bounds.x0 > x1_ + 1 || bounds.y0 > y1_ + 1) return;
		// Rasterize relative to the full canvas. The row sink clips writes.
		paintItem(item, &canvas_, bank_, true, 0, 0, 0, 0, canvas_.width(), canvas_.height());
	}
};

}  // namespace gea::embedded::ui::svg
