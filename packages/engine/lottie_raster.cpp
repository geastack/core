#include "lottie_raster.h"

#include "ui/svg_paint.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <new>
#include <vector>

namespace gea::framework::lottie {

namespace {

namespace svg = gea::embedded::ui::svg;
using svg::Point;

// Largest distance, in device pixels, between a cubic and its chords. Chosen
// against the lottie-web reference frames in run-lottie-raster.sh: at 0.25 px
// the check animation fails, at 0.1 px it passes by a hair.
constexpr float kTolerance = 0.05f;

// Geometry is written and read in order, so it lives in PSRAM; the raster strip
// it feeds is svg's per-core bank in internal RAM.
template <typename T>
using GeometryVector = std::vector<T, svg::ExternalAllocator<T>>;

// One per core, like svg's raster banks: the renderer may draw two bands of a
// frame at once. Buffers only grow, so once they fit the largest op a frame
// allocates nothing.
struct Scratch {
	GeometryVector<Point> mapped;   // the op's path points in device pixels
	GeometryVector<Point> contour;  // the current sub-path, flattened
	svg::StrokeScratch<svg::ExternalAllocator> stroke;
	svg::BasicEdgeBuilder<svg::ExternalAllocator> builder;
	svg::EdgeList edges;
};

Scratch &scratch(int bank)
{
	static Scratch banks[2];
	return banks[bank];
}

struct Clip {
	int x0, y0, x1, y1;  // x1, y1 exclusive
};

// Flattens `path`, whose points are already in device pixels, and hands each
// sub-path to `emit(points, count, closed)`.
template <typename Emit>
void flatten(const Path &path, const Point *p, GeometryVector<Point> &contour, Emit &&emit)
{
	Point start;
	contour.clear();
	const auto finish = [&](bool closed) {
		if (contour.size() > 1) emit(contour.data(), contour.size(), closed);
		contour.clear();
	};

	for (std::uint16_t i = 0; i < path.commandCount; i++) {
		const auto command = static_cast<PathCommand>(path.commands[i]);
		if (command == PathCommand::Close) {
			finish(true);
			continue;
		}

		if (command == PathCommand::Move) {
			finish(false);
			start = *p++;
			contour.push_back(start);
			continue;
		}

		// Drawing on after a close starts a new sub-path at the closed one's start, as on a canvas.
		if (contour.empty()) contour.push_back(start);

		if (command == PathCommand::Line) {
			contour.push_back(*p++);
			continue;
		}

		const Point p0 = contour.back(), c1 = p[0], c2 = p[1], p3 = p[2];
		p += 3;
		const int n = svg::cubicSegments(p0, c1, c2, p3, kTolerance);
		for (int k = 1; k <= n; k++) {
			const float t = static_cast<float>(k) / static_cast<float>(n), u = 1.0f - t;
			const float w0 = u * u * u, w1 = 3.0f * u * u * t, w2 = 3.0f * u * t * t, w3 = t * t * t;
			contour.push_back({w0 * p0.x + w1 * c1.x + w2 * c2.x + w3 * p3.x, w0 * p0.y + w1 * c1.y + w2 * c2.y + w3 * p3.y});
		}
	}
	finish(false);
}

// How far past its points an op can paint: anti-aliasing, then half a stroke
// reaching out by its miter or a square cap's corner.
float reachOf(const Paint &paint, float width)
{
	if (paint.kind == PaintKind::Fill) return 1.0f;

	float reach = paint.ruleOrCap == 2 ? 1.5f : 1.0f;
	if (paint.join == 0) reach = std::max(reach, paint.miterLimit);
	return width * 0.5f * reach + 1.0f;
}

void drawOp(const Program &program, const Op &op, const Matrix &m, const Clip &clip, Scratch &s, svg::RowSink &sink, int bank)
{
	const Paint paint = program.paint(op.paint);
	const float alpha = static_cast<float>(paint.a * op.alpha) * (1.0f / (255.0f * 255.0f));
	if (alpha <= 0.0f) return;

	const Path path = program.path(op.path);
	svg::Bounds hull;
	s.mapped.resize(path.pointCount);
	for (std::uint16_t k = 0; k < path.pointCount; k++) {
		const float *q = path.points + k * 2;
		s.mapped[k] = {m.a * q[0] + m.c * q[1] + m.e, m.b * q[0] + m.d * q[1] + m.f};
		hull.add(s.mapped[k]);
	}

	// A curve stays inside its control points' hull, so an op whose hull misses
	// the clip is dropped before anything is flattened.
	const float width = paint.width * std::sqrt(std::fabs(m.a * m.d - m.b * m.c));
	const float reach = reachOf(paint, width);
	if (hull.empty() || hull.x1 + reach < clip.x0 || hull.x0 - reach >= clip.x1 || hull.y1 + reach < clip.y0 ||
	    hull.y0 - reach >= clip.y1)
		return;

	svg::Bounds bounds;
	s.builder.clear();
	const auto add = [&](const Point *points, int count, bool reversed) {
		for (int k = 0; k < count; k++) bounds.add(points[k]);
		s.builder.add(points, count, reversed);
	};
	if (paint.kind == PaintKind::Fill) {
		flatten(path, s.mapped.data(), s.contour,
		        [&](const Point *points, std::size_t count, bool) { add(points, static_cast<int>(count), false); });
	} else {
		const svg::StrokeStyle style{width, static_cast<svg::LineCap>(paint.ruleOrCap),
		                             static_cast<svg::LineJoin>(paint.join), paint.miterLimit};
		flatten(path, s.mapped.data(), s.contour, [&](const Point *points, std::size_t count, bool closed) {
			svg::strokeContour(points, count, closed, style, s.stroke, add);
		});
	}
	s.builder.finish(s.edges);
	if (bounds.empty()) return;

	// The edges' pixels plus one for anti-aliasing, within the clip.
	const int x0 = std::max(static_cast<int>(std::floor(bounds.x0)) - 1, clip.x0);
	const int y0 = std::max(static_cast<int>(std::floor(bounds.y0)) - 1, clip.y0);
	const int x1 = std::min(static_cast<int>(std::ceil(bounds.x1)) + 1, clip.x1);
	const int y1 = std::min(static_cast<int>(std::ceil(bounds.y1)) + 1, clip.y1);
	sink.color = graphics::pixel::nativeColor(paint.r, paint.g, paint.b);
	sink.lastA = -1;  // the sink's cached blend was for the previous colour
	const bool evenOdd = paint.kind == PaintKind::Fill && paint.ruleOrCap == 1;
	svg::paintSolid(sink, bank, s.edges, x0, y0, x1, y1, evenOdd, alpha);
}

// Once: a frame that does not fit fails again at every tick.
void reportOutOfMemory(const Scratch &s, std::uint16_t points)
{
	static bool reported = false;
	if (reported) return;

	reported = true;
	const std::size_t held = (s.mapped.capacity() + s.contour.capacity()) * sizeof(Point) +
	                         s.edges.capacity() * sizeof(svg::Edge);
	std::printf("[lottie] out of memory: skipped an op of %u path points; Lottie geometry already holds %u bytes of PSRAM, "
	            "the raster strip needs ~9 KB of internal RAM. Free PSRAM or draw the animation smaller.\n",
	            static_cast<unsigned>(points), static_cast<unsigned>(held));
}

}  // namespace

void drawFrame(graphics::Canvas &canvas, const Program &program, std::uint16_t frame, float x, float y, float scale)
{
	if (!program.valid() || canvas.globalAlpha() == 0) return;

	Clip clip;
	canvas.currentClip(&clip.x0, &clip.y0, &clip.x1, &clip.y1);
	clip.x1++;
	clip.y1++;
	const int bank = svg::scratchBank();
	Scratch &s = scratch(bank);
	// Blends straight into the canvas rows; global alpha makes it take the
	// canvas's own blend calls, which apply it.
	svg::RowSink sink{&canvas, 0, 0, 0};

	const Frame f = program.frame(frame);
	for (std::uint16_t i = 0; i < f.opCount; i++) {
		const Op &op = f.ops[i];
		const Matrix m = program.matrix(op.matrix);
		const Matrix placed{m.a * scale, m.b * scale, m.c * scale, m.d * scale, m.e * scale + x, m.f * scale + y};
		try {
			drawOp(program, op, placed, clip, s, sink, bank);
		} catch (const std::bad_alloc &) {
			reportOutOfMemory(s, program.path(op.path).pointCount);
		}
	}
	sink.markDirty();
}

}  // namespace gea::framework::lottie
