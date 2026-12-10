#include "lottie_raster.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <vector>

// image_store.cpp compiles nanosvg's rasterizer for hosts only. This private
// copy has internal linkage, so every target gets one and hosts see no clash.
#define NANOSVG_CPLUSPLUS
#define NANOSVGRAST_CPLUSPLUS
#define NANOSVGRAST_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
namespace {
#include "vendor/nanosvg/nanosvgrast.h"
}
#pragma GCC diagnostic pop

namespace gea::framework::lottie {

namespace {

namespace pixel = graphics::pixel;

NSVGrasterizer *createRasterizer()
{
	NSVGrasterizer *rasterizer = nsvgCreateRasterizer();
	// The default 0.25 flattens curves up to ~0.1 px inside their true edge,
	// which shows on every long curved edge against lottie-web.
	if (rasterizer) rasterizer->tessTol = 0.02f;
	return rasterizer;
}

// Reused by every draw, so buffers only grow during warm-up. Callers must not
// run drawFrame on two threads at once.
struct Scratch {
	NSVGrasterizer *rasterizer = createRasterizer();
	std::vector<float> points;
	std::vector<NSVGpath> paths;
	std::vector<unsigned char> rgba;
	std::vector<std::uint8_t> coverage;
};

Scratch &scratch()
{
	static Scratch s;
	return s;
}

// Builds `path` in canvas space as nanosvg sub-paths, which hold cubic segments only.
void buildPath(Scratch &s, const Path &path, const Matrix &m)
{
	s.points.clear();
	s.paths.clear();
	const auto append = [&](float px, float py) {
		s.points.push_back(px);
		s.points.push_back(py);
	};
	const auto appendMapped = [&](const float *point) {
		append(m.a * point[0] + m.c * point[1] + m.e, m.b * point[0] + m.d * point[1] + m.f);
	};

	const float *p = path.points;
	float startX = 0.0f, startY = 0.0f;
	bool open = false;
	for (std::uint16_t i = 0; i < path.commandCount; i++) {
		const auto command = static_cast<PathCommand>(path.commands[i]);
		if (command == PathCommand::Close) {
			if (open) s.paths.back().closed = 1;
			open = false;
			continue;
		}

		if (command == PathCommand::Move) {
			startX = m.a * p[0] + m.c * p[1] + m.e;
			startY = m.b * p[0] + m.d * p[1] + m.f;
			p += 2;
		}

		// Drawing on after a close starts a new sub-path at the closed one's start, as on a canvas.
		if (command == PathCommand::Move || !open) {
			s.paths.push_back(NSVGpath{});
			s.paths.back().npts = 1;
			append(startX, startY);
			open = true;
		}

		if (command == PathCommand::Line) {
			// A straight cubic: control points on the ends.
			const float lastX = s.points[s.points.size() - 2];
			const float lastY = s.points.back();
			append(lastX, lastY);
			appendMapped(p);
			appendMapped(p);
			p += 2;
		} else if (command == PathCommand::Cubic) {
			for (int k = 0; k < 3; k++, p += 2) appendMapped(p);
		} else {
			continue;
		}
		s.paths.back().npts += 3;
	}

	float *pts = s.points.data();
	for (std::size_t i = 0; i < s.paths.size(); i++) {
		s.paths[i].pts = pts;
		s.paths[i].next = i + 1 < s.paths.size() ? &s.paths[i + 1] : nullptr;
		pts += s.paths[i].npts * 2;
	}
}

NSVGshape shapeOf(const Paint &paint, const Op &op, float transformScale)
{
	NSVGshape shape{};
	NSVGpaint &target = paint.kind == PaintKind::Fill ? shape.fill : shape.stroke;
	target.type = NSVG_PAINT_COLOR;
	target.color = 0xFFFFFFFFu;  // opaque white: the rasterized alpha is the coverage
	shape.opacity = static_cast<float>(paint.a * op.alpha) / (255.0f * 255.0f);
	shape.flags = NSVG_FLAGS_VISIBLE;
	shape.paintOrder = NSVG_PAINT_FILL | NSVG_PAINT_STROKE << 2 | NSVG_PAINT_MARKERS << 4;
	if (paint.kind == PaintKind::Fill) {
		shape.fillRule = static_cast<char>(paint.ruleOrCap);
	} else {
		shape.strokeWidth = paint.width * transformScale;
		shape.strokeLineCap = static_cast<char>(paint.ruleOrCap);
		shape.strokeLineJoin = static_cast<char>(paint.join);
		shape.miterLimit = paint.miterLimit;
	}
	return shape;
}

// How far past its points a shape can paint: anti-aliasing, then half the
// stroke reaching out by the miter or the corner of a square cap.
float paddingOf(const NSVGshape &shape)
{
	if (shape.fill.type == NSVG_PAINT_COLOR) return 1.0f;

	float reach = shape.strokeLineCap == NSVG_CAP_SQUARE ? 1.5f : 1.0f;
	if (shape.strokeLineJoin == NSVG_JOIN_MITER) reach = std::max(reach, shape.miterLimit);
	return shape.strokeWidth * 0.5f * reach + 1.0f;
}

}  // namespace

void drawFrame(graphics::Canvas &canvas, const Program &program, std::uint16_t frame, float x, float y, float scale)
{
	if (!program.valid() || canvas.globalAlpha() == 0) return;

	Scratch &s = scratch();
	if (!s.rasterizer) return;

	int clipX0, clipY0, clipX1, clipY1;
	canvas.currentClip(&clipX0, &clipY0, &clipX1, &clipY1);
	int dirtyX0 = INT_MAX, dirtyY0 = INT_MAX, dirtyX1 = INT_MIN, dirtyY1 = INT_MIN;

	const Frame f = program.frame(frame);
	for (std::uint16_t i = 0; i < f.opCount; i++) {
		const Op &op = f.ops[i];
		const Paint paint = program.paint(op.paint);
		Matrix m = program.matrix(op.matrix);
		m = {m.a * scale, m.b * scale, m.c * scale, m.d * scale, m.e * scale + x, m.f * scale + y};
		buildPath(s, program.path(op.path), m);
		if (s.paths.empty()) continue;

		NSVGshape shape = shapeOf(paint, op, std::sqrt(std::fabs(m.a * m.d - m.b * m.c)));
		shape.paths = s.paths.data();

		float minX = s.points[0], minY = s.points[1], maxX = minX, maxY = minY;
		for (std::size_t k = 2; k < s.points.size(); k += 2) {
			minX = std::min(minX, s.points[k]);
			maxX = std::max(maxX, s.points[k]);
			minY = std::min(minY, s.points[k + 1]);
			maxY = std::max(maxY, s.points[k + 1]);
		}
		const float pad = paddingOf(shape);
		const int x0 = std::max(clipX0, static_cast<int>(std::floor(minX - pad)));
		const int y0 = std::max(clipY0, static_cast<int>(std::floor(minY - pad)));
		const int x1 = std::min(clipX1 + 1, static_cast<int>(std::ceil(maxX + pad)));
		const int y1 = std::min(clipY1 + 1, static_cast<int>(std::ceil(maxY + pad)));
		const int w = x1 - x0, h = y1 - y0;
		if (w <= 0 || h <= 0) continue;

		s.rgba.resize(static_cast<std::size_t>(w) * h * 4);
		s.coverage.resize(w);
		NSVGimage image{static_cast<float>(w), static_cast<float>(h), &shape};
		nsvgRasterize(s.rasterizer, &image, static_cast<float>(-x0), static_cast<float>(-y0), 1.0f, s.rgba.data(), w, h, w * 4);

		const pixel::native_t color = pixel::nativeColor(paint.r, paint.g, paint.b);
		for (int row = 0; row < h; row++) {
			const unsigned char *alpha = &s.rgba[static_cast<std::size_t>(row) * w * 4 + 3];
			int first = w, last = -1;
			for (int k = 0; k < w; k++) {
				s.coverage[k] = alpha[k * 4];
				if (!s.coverage[k]) continue;
				first = std::min(first, k);
				last = k;
			}
			if (last < 0) continue;

			canvas.blendCoverageRow(y0 + row, x0 + first, last - first + 1, &s.coverage[first], color, false);
			dirtyX0 = std::min(dirtyX0, x0 + first);
			dirtyX1 = std::max(dirtyX1, x0 + last);
			dirtyY0 = std::min(dirtyY0, y0 + row);
			dirtyY1 = std::max(dirtyY1, y0 + row);
		}
	}

	if (dirtyX0 <= dirtyX1) canvas.markDirty(dirtyX0, dirtyY0, dirtyX1, dirtyY1);
}

}  // namespace gea::framework::lottie
