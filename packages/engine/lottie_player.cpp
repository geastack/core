#include "lottie_player.h"

#include "css/easing.h"
#include "ui/svg_scene.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <new>
#include <vector>

namespace gea::framework::lottie
{

namespace
{

namespace svg = gea::embedded::ui::svg;
using svg::Point;

// Largest distance, in device pixels, between a cubic and its chords. Checked
// against lottie-web's own frames in run-lottie-raster.sh (rendered at test
// time by lottie-reference-frames.mjs).
constexpr float kTolerance = 0.05f;

// Geometry is written and read in order, so it lives in PSRAM; the raster strip
// it feeds is svg's per-core bank in internal RAM.
template <typename T> using GeometryVector = std::vector<T, svg::ExternalAllocator<T>>;

// The SVG builder receives binary path commands directly. The player supplies
// only the sampled coordinates and the animated stroke interval.
void decodePath(svg::PathBuilder &builder, const Path &path, auto point)
{
	unsigned k = 0;
	for (unsigned i = 0; i < path.commandCount; ++i) {
		switch (static_cast<PathCommand>(path.commands[i])) {
		case PathCommand::Move: builder.moveTo(point(k++)); break;
		case PathCommand::Line: builder.lineTo(point(k++)); break;
		case PathCommand::Cubic: builder.cubicTo(point(k), point(k+1), point(k+2)); k += 3; break;
		case PathCommand::Close: builder.close(); break;
		}
	}
}

// How far past its points an op can paint: anti-aliasing, then half a stroke
// reaching out by its miter or a square cap's corner.
float reachOf(const Paint &paint, float width)
{
	if (paint.kind == PaintKind::Fill)
		return 1.0f;

	float reach = paint.ruleOrCap == 2 ? 1.5f : 1.0f;
	if (paint.join == 0)
		reach = std::max(reach, paint.miterLimit);
	return width * 0.5f * reach + 1.0f;
}

// Key times are absolute composition frames. No cursor state, so reverse,
// random seeks and drawing two bands concurrently all sample the same pose.
// Tracks often share timing but differ in endpoints. Reuse the exact CSS
// solve without narrowing to float or sharing mutable state across workers.
struct CurveCache {
	struct Entry {
		const std::uint8_t *controls = nullptr;
		float t;
		double y;
	};
	Entry slots[64]{};
	double solve(const std::uint8_t *c, float t)
	{
		unsigned bits;
		std::memcpy(&bits, &t, 4);
		auto &entry = slots[((bits ^ (bits >> 13) ^ Program::u32(c, 0)) * 2654435761u) >> 26];
		if (!entry.controls || entry.t != t || std::memcmp(entry.controls, c, 16)) {
			entry = {c, t,
					 gea::css::detail::solveCubicBezier(Program::f32(c, 0), Program::f32(c, 4), Program::f32(c, 8),
														Program::f32(c, 12), t)};
		}
		return entry.y;
	}
};

// Cache local matrices only. Applying the parent chain in the original
// order preserves rounding, including when a parent has multiple children.
struct TransformCache {
	struct Entry {
		svg::Matrix matrix;
		float opacity;
		unsigned id = Program::kSame;
	};
	Entry slots[16];
};

struct Sample {
	const Program &program;
	float frame;
	CurveCache *curves = nullptr;
	TransformCache *transforms = nullptr;
	float value(unsigned id) const
	{
		const auto *p = program.record(28, id);
		unsigned n = Program::u32(p, 0);
		p += 4;
		if (!n)
			return Program::f32(p, 0);
		if (frame <= Program::f32(p, 0))
			return Program::f32(p, 4);
		unsigned lo = 0, hi = n;
		while (lo + 1 < hi) {
			unsigned mid = (lo + hi) / 2;
			if (Program::f32(p, 24 * mid) <= frame)
				lo = mid;
			else
				hi = mid;
		}
		p += 24 * lo;
		const float v = Program::f32(p, 4);
		if (frame == Program::f32(p, 0) || hi == n || Program::f32(p, 8) < 0 || Program::f32(p, 28) == v)
			return v;
		const float t = Program::f32(p, 0);
		const float progress = (frame - t) / (Program::f32(p, 24) - t);
		const double eased = curves ? curves->solve(p + 8, progress)
									: gea::css::detail::solveCubicBezier(Program::f32(p, 8), Program::f32(p, 12), Program::f32(p, 16),
																		 Program::f32(p, 20), progress);
		return v + (Program::f32(p, 28) - v) * eased;
	}
	float field(const std::uint8_t *p, unsigned i) const { return value(Program::u16(p, i * 2)); }
};

struct Shape {
	svg::Bounds bounds;
	Path path{};
	const std::uint8_t *coordinates = nullptr;
	svg::Matrix m;
	Paint paint{};
	float alpha = 0, start = 0, end = 1;
	// Compare corresponding paint operations. A morph may reuse the same
	// track pointers while its coordinates change, so always repaint it.
	bool unchanged(const Shape &old) const
	{
		return path.points && path.points == old.path.points && alpha == old.alpha && start == old.start && end == old.end &&
		       m.a == old.m.a && m.b == old.m.b && m.c == old.m.c && m.d == old.m.d && m.e == old.m.e && m.f == old.m.f &&
		       paint.kind == old.paint.kind && paint.ruleOrCap == old.paint.ruleOrCap && paint.join == old.paint.join &&
		       paint.r == old.paint.r && paint.g == old.paint.g && paint.b == old.paint.b && paint.a == old.paint.a &&
		       paint.width == old.paint.width && paint.miterLimit == old.paint.miterLimit;
	}

	Point point(const Sample &sample, unsigned i) const
	{
		if (coordinates)
			return {sample.field(coordinates, 2 * i), sample.field(coordinates, 2 * i + 1)};
		return {path.points[2 * i], path.points[2 * i + 1]};
	}
};

bool evaluate(const Sample &sample, unsigned i, Shape &out)
{
	const Program &program = sample.program;
	const auto *s = program.shape(i);
	if (sample.frame < Program::u16(s, 4) || sample.frame >= Program::u16(s, 6))
		return false;
	float alpha = sample.field(s, 11) * .01f;
	for (unsigned id = Program::u16(s, 2); id != Program::kSame;) {
		const auto *t = program.transform(id);
		TransformCache::Entry local;
		auto &entry = sample.transforms ? sample.transforms->slots[id % 16] : local;
		if (entry.id != id) {
			auto v = [&](unsigned k) { return sample.field(t, k); };
			entry.opacity = v(8) * .01f;
			entry.matrix = svg::Matrix::translate(v(1), v(2)) * svg::Matrix::rotate(v(7)) *
			               svg::Matrix::scaling(v(5) * .01f, v(6) * .01f) * svg::Matrix::translate(-v(3), -v(4));
			entry.id = id;
		}
		alpha *= entry.opacity;
		if (alpha <= 0)
			return false;
		out.m = entry.matrix * out.m;
		id = Program::u16(t, 0);
	}
	out.alpha = std::clamp(alpha, 0.f, 1.f);
	if (out.alpha <= 0 || out.m.scale() == 0)
		return false;
	const auto color = [&](unsigned j) {
		return static_cast<std::uint8_t>(std::round(std::clamp(sample.field(s, j), 0.f, 1.f) * 255));
	};
	out.paint = {
		static_cast<PaintKind>(s[8]), s[10], s[12], color(8), color(9), color(10), 255, sample.field(s, 12), sample.field(s, 7)};
	if (out.paint.kind == PaintKind::Stroke && out.paint.width <= 0)
		return false;
	float a = std::clamp(sample.field(s, 13), 0.f, 100.f), b = std::clamp(sample.field(s, 14), 0.f, 100.f);
	if (a == b)
		return false;
	if (a > b)
		std::swap(a, b);
	if (b - a < 100) {
		float offset = sample.field(s, 15) / 360 + a * .01f;
		out.start = offset - std::floor(offset);
		out.end = out.start + (b - a) * .01f;
	}
	const auto *p = program.record(24, Program::u16(s, 0));
	out.path = {p + 4, Program::u16(p, 0), nullptr, Program::u16(p, 2)};
	const auto *points = p + ((out.path.commandCount + 7) & ~3u);
	if (program.literalPath(Program::u16(s, 0)))
		out.path.points = reinterpret_cast<const float *>(points);
	else
		out.coordinates = points;
	return true;
}

// The SVG stroke builder takes an open contour for a partial path. Measure
// length along the flattened curve, cutting both end segments at the exact
// fractional distances. A rotated trim can cross the path origin.
template <class Emit>
void trimStroke(const Point *points, std::size_t count, bool closed, const Shape &shape, GeometryVector<Point> &part, Emit emit)
{
	if (shape.start == 0 && shape.end == 1) {
		emit(points, count, closed);
		return;
	}
	const unsigned n = closed ? count : count - 1;
	auto length = [&](unsigned i) {
		Point a = points[i], b = points[(i + 1) % count];
		return std::hypot(b.x - a.x, b.y - a.y);
	};
	float total = 0;
	for (unsigned i = 0; i < n; ++i)
		total += length(i);
	part.clear();
	for (unsigned pass = 0; pass < (shape.end > 1 ? 2u : 1u); ++pass) {
		float at = pass * total;
		for (unsigned i = 0; i < n; ++i) {
			float len = length(i), l = std::max(at, shape.start * total), r = std::min(at + len, shape.end * total);
			if (r > l) {
				auto pos = [&](float d) {
					float f = (d - at) / len;
					Point a = points[i], b = points[(i + 1) % count];
					return Point{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f};
				};
				if (part.empty())
					part.push_back(pos(l));
				part.push_back(pos(r));
			}
			at += len;
		}
		if (!closed && part.size() > 1) {
			emit(part.data(), part.size(), false);
			part.clear();
		}
	}
	if (part.size() > 1)
		emit(part.data(), part.size(), false);
}

// A failed allocation may be retried on the next frame.
void reportOutOfMemory()
{
	static std::atomic_flag reported = ATOMIC_FLAG_INIT;
	if (reported.test_and_set(std::memory_order_relaxed)) return;
	std::printf("[lottie] SVG scene allocation failed; skipped a path.\n");
}

} // namespace

// A path shared by many glyphs only needs its local hull once. The control
// points bound every cubic even after an affine transformation.
struct PreparedFrame {
	const std::uint8_t *base = nullptr;
	float frame = -1;
	Box box{};
	GeometryVector<Shape> visible;
	GeometryVector<svg::Bounds> paths;
	CurveCache curves;
	TransformCache transforms;

	void indexPaths(const Program &program)
	{
		paths.resize(program.pathCount());
		for (unsigned i = 0; i < paths.size(); ++i) {
			if (!program.literalPath(i))
				continue;
			const Path path = program.path(i);
			for (unsigned j = 0; j < path.pointCount; ++j)
				paths[i].add({path.points[2 * j], path.points[2 * j + 1]});
		}
		base = program.record(24, 0);
	}
};

static Box roundedBox(const svg::Bounds &box)
{
	if (box.empty())
		return {};
	auto coord = [](float v) { return static_cast<std::int16_t>(std::clamp(v, -32768.f, 32767.f)); };
	return {coord(std::floor(box.x0)), coord(std::floor(box.y0)), coord(std::ceil(box.x1)), coord(std::ceil(box.y1))};
}

static Box sampleFrame(const Program &program, float index, PreparedFrame *cache, FrameDamage *damage = nullptr)
{
	if (cache)
		for (auto &entry : cache->transforms.slots)
			entry.id = Program::kSame;
	const Sample sample{program, index, cache ? &cache->curves : nullptr, cache ? &cache->transforms : nullptr};
	svg::Bounds box, changed;
	auto merge = [](svg::Bounds &dest, const svg::Bounds &src) {
		if (src.empty()) return;
		dest.add({src.x0, src.y0});
		dest.add({src.x1, src.y1});
	};
	std::size_t slot = 0;
	for (unsigned i = 0; i < program.shapeCount(); ++i) {
		if (i % Program::kGroup == 0) {
			i = program.nextGroup(i, index);
			if (i >= program.shapeCount())
				break;
		}
		Shape shape;
		if (!evaluate(sample, i, shape))
			continue;
		const float reach = reachOf(shape.paint, shape.paint.width * shape.m.scale());
		auto include = [&](Point point) {
			auto p = shape.m.apply(point);
			shape.bounds.add({p.x - reach, p.y - reach});
			shape.bounds.add({p.x + reach, p.y + reach});
		};
		if (cache && shape.path.points) {
			const auto &h = cache->paths[Program::u16(program.shape(i), 0)];
			include({h.x0, h.y0});
			include({h.x0, h.y1});
			include({h.x1, h.y0});
			include({h.x1, h.y1});
		} else {
			for (unsigned k = 0; k < shape.path.pointCount; ++k)
				include(shape.point(sample, k));
		}
		merge(box, shape.bounds);
		if (!cache) continue;
		// Replace in paint order in place. Insertions and removals may
		// invalidate more slots but never require a second pose buffer.
		if (slot < cache->visible.size()) {
			auto &old = cache->visible[slot];
			if (damage && !shape.unchanged(old)) {
				merge(changed, old.bounds);
				merge(changed, shape.bounds);
			}
			old = shape;
		} else {
			cache->visible.push_back(shape);
			if (damage) merge(changed, shape.bounds);
		}
		++slot;
	}
	if (cache) {
		if (damage) {
			for (auto i = slot; i < cache->visible.size(); ++i)
				merge(changed, cache->visible[i].bounds);
			*damage = {roundedBox(changed), cache->frame >= 0};
		}
		cache->visible.resize(slot);
	}
	return roundedBox(box);
}

Box Program::bounds(float index) const { return scene() ? sampleFrame(*this, index, nullptr) : frame(index).box; }

Box prepareFrame(FrameCache &cache, const Program &program, float frame, FrameDamage *damage)
{
	if (damage) *damage = {};
	if (!program.scene() || !program.shapeCount())
		return program.bounds(frame);
	try {
		if (!cache || cache->base != program.record(24, 0)) {
			cache = std::allocate_shared<PreparedFrame>(svg::ExternalAllocator<PreparedFrame>{});
			cache->indexPaths(program);
		}
		if (cache->frame != frame) {
			cache->box = sampleFrame(program, frame, cache.get(), damage);
			cache->frame = frame;
		}
		return cache->box;
	} catch (const std::bad_alloc &) {
		if (damage) *damage = {};
		cache.reset();
		return program.bounds(frame);
	}
}

void drawFrame(graphics::Canvas &canvas, const Program &program, float frame, float x, float y, float scale,
			   const PreparedFrame *prepared)
{
	if (!program.valid() || !(frame >= 0 && frame < program.frameCount()) || canvas.globalAlpha() == 0)
		return;

	svg::ScenePainter painter(canvas);
	static GeometryVector<Point> trimmed[2];
	const int bank = svg::scratchBank();
	const auto view = svg::Matrix::translate(x,y) * svg::Matrix::scaling(scale,scale);
	const Sample sample{program, frame};
	const Frame f = program.scene() ? Frame{} : program.frame(frame);
	const bool ready =
		prepared && prepared->frame == frame && program.scene() && program.shapeCount() && prepared->base == program.record(24, 0);
	// A partial repaint still needs every overlapping layer in paint order.
	// Reject disjoint paths before decoding or flattening any geometry.
	int left, top, right, bottom;
	canvas.currentClip(&left, &top, &right, &bottom);
	const unsigned count = ready ? prepared->visible.size() : program.scene() ? program.shapeCount() : f.opCount;
	for (unsigned i = 0; i < count; ++i) {
		if (!ready && program.scene() && i % Program::kGroup == 0) {
			i = program.nextGroup(i, frame);
			if (i >= count) break;
		}
		Shape shape;
		if (ready) {
			const auto &b = prepared->visible[i].bounds;
			if (scale > 0 && (x + b.x1 * scale < left - 1 || y + b.y1 * scale < top - 1 ||
			                  x + b.x0 * scale > right + 2 || y + b.y0 * scale > bottom + 2))
				continue;
			shape = prepared->visible[i];
		} else if (program.scene()) {
			if (!evaluate(sample, i, shape))
				continue;
		} else {
			const Op &op = f.ops[i];
			const Matrix m = program.matrix(op.matrix);
			shape.m = {m.a, m.b, m.c, m.d, m.e, m.f};
			shape.paint = program.paint(op.paint);
			shape.path = program.path(op.path);
			shape.alpha = static_cast<float>(shape.paint.a * op.alpha) / (255 * 255);
		}
		if (shape.alpha <= 0) continue;
		const auto &paint = shape.paint;
		const bool stroke = paint.kind == PaintKind::Stroke;
		const auto m = view * shape.m;
		const svg::StrokeStyle style{stroke ? paint.width * m.scale() : 0.f, static_cast<svg::LineCap>(paint.ruleOrCap),
		                             static_cast<svg::LineJoin>(paint.join), paint.miterLimit};
		try {
			painter.path(style, stroke, !stroke && paint.ruleOrCap == 1,
			             graphics::pixel::nativeColor(paint.r, paint.g, paint.b), shape.alpha, kTolerance,
			             [&](svg::PathBuilder &builder) {
				             decodePath(builder, shape.path, [&](unsigned k) { return m.apply(shape.point(sample,k)); });
			             },
			             [&](const Point *p, std::size_t n, bool closed, auto emit) {
				             trimStroke(p,n,closed,shape,trimmed[bank],emit);
			             });
		} catch (const std::bad_alloc &) {
			reportOutOfMemory();
		}
	}
}

} // namespace gea::framework::lottie
