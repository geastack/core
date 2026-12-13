#pragma once

// Read-only view over a compiled Lottie program (docs/lottie-format.md).
// The bytes stay where they are (flash on devices); nothing is copied.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace gea::framework::lottie
{

enum class PathCommand : std::uint8_t { Move = 0, Line = 1, Cubic = 2, Close = 3 };
enum class PaintKind : std::uint8_t { Fill = 0, Stroke = 1 };

struct Path {
	const std::uint8_t *commands;
	std::uint16_t commandCount;
	const float *points; // x, y pairs in path space
	std::uint16_t pointCount;
};

struct Paint {
	PaintKind kind;
	std::uint8_t ruleOrCap; // fill: 0 nonzero, 1 evenodd; stroke: 0 butt, 1 round, 2 square
	std::uint8_t join;		// 0 miter, 1 round, 2 bevel
	std::uint8_t r, g, b, a;
	float width;
	float miterLimit;
};

struct Matrix {
	float a, b, c, d, e, f; // x' = a*x + c*y + e, y' = b*x + d*y + f
};

struct Op {
	std::uint16_t path;
	std::uint16_t paint;
	std::uint16_t matrix;
	std::uint8_t alpha;
	std::uint8_t reserved;
};

struct Box {
	std::int16_t x0, y0, x1, y1; // x1, y1 exclusive
	bool empty() const { return x1 <= x0 || y1 <= y0; }
};

struct Frame {
	const Op *ops;
	std::uint16_t opCount;
	Box box;
};

struct Marker {
	std::uint16_t from;
	std::uint16_t to; // exclusive, like lottie-web segments
	const char *name;
};

class Program
{
  public:
	static constexpr std::uint32_t kMagic = 0x544F4C47;
	static constexpr std::uint16_t kVersion = 2;
	static constexpr std::uint16_t kSame = 0xFFFF;

	Program() = default;

	// Returns false when the bytes are not a supported program, not 4-byte
	// aligned (points and ops are read as floats and u16 in place), or describe
	// no frames, a zero size or a section past the end.
	bool load(const std::uint8_t *data, std::uint32_t size)
	{
		data_ = nullptr;
		if (!data || reinterpret_cast<std::uintptr_t>(data) % 4 != 0 || size < 48 || u32(data, 0) != kMagic ||
			(u16(data, 4) != kVersion && u16(data, 4) != 1) || u32(data, 44) != size)
			return false;
		// Playback divides by the size and clamps into [0, frameCount - 1].
		if (u16(data, 6) == 0 || u16(data, 12) == 0 || u16(data, 14) == 0 || !(f32(data, 8) > 0))
			return false;
		for (std::uint32_t at = 24; at < 44; at += 4)
			if (u32(data, at) > size)
				return false;
		if (!std::isfinite(f32(data, 8)) || (u16(data, 4) == 2 && !validateScene(data, size)))
			return false;
		data_ = data;
		return true;
	}

	bool literalPath(unsigned i) const { return (u32(data_, u32(data_, 24) + 4 * i) & 1u) != 0; }
	unsigned pathCount() const { return u16(data_, 16); }
	bool scene() const { return data_ && u16(data_, 4) == 2; }
	const std::uint8_t *record(unsigned table, unsigned i) const { return data_ + (u32(data_, u32(data_, table) + 4 * i) & ~1u); }
	const std::uint8_t *shape(unsigned i) const { return data_ + u32(data_, 36) + 32 * i; }
	const std::uint8_t *transform(unsigned i) const { return data_ + u32(data_, 32) + 20 * i; }
	unsigned shapeCount() const { return u16(data_, 20); }
	static constexpr unsigned kGroup = 8;
	unsigned nextGroup(unsigned i, float frame) const
	{
		if (u32(data_, 24) == 48)
			return i;
		while (i < shapeCount()) {
			const auto *range = data_ + 48 + 4 * (i / kGroup);
			if (frame >= u16(range, 0) && frame < u16(range, 2))
				break;
			i += kGroup;
		}
		return i;
	}
	Box bounds(float frame) const;
	bool valid() const { return data_ != nullptr; }
	std::uint16_t frameCount() const { return u16(data_, 6); }
	float fps() const { return f32(data_, 8); }
	// Preserve deliberately stepped motion regardless of playback speed.
	bool interpolates() const { return scene() && fps() >= 30.0f; }
	std::uint16_t width() const { return u16(data_, 12); }
	std::uint16_t height() const { return u16(data_, 14); }
	std::uint16_t markerCount() const { return u16(data_, 22); }

	Path path(std::uint16_t index) const
	{
		const std::uint8_t *record = this->record(24, index);
		const std::uint16_t commandCount = u16(record, 0);
		const std::uint32_t pointsAt = (4u + commandCount + 3u) & ~3u;
		return {record + 4, commandCount, reinterpret_cast<const float *>(record + pointsAt), u16(record, 2)};
	}

	Paint paint(std::uint16_t index) const
	{
		const std::uint8_t *p = data_ + u32(data_, 28) + index * 16u;
		return {static_cast<PaintKind>(p[0]), p[1], p[2], p[4], p[5], p[6], p[7], f32(p, 8), f32(p, 12)};
	}

	Matrix matrix(std::uint16_t index) const
	{
		Matrix m;
		std::memcpy(&m, data_ + u32(data_, 32) + index * 24u, sizeof m);
		return m;
	}

	// Frames stored as "same as previous" resolve to the frame they repeat.
	Frame frame(std::uint16_t index) const
	{
		if (scene())
			return {};
		const std::uint8_t *record = data_ + u32(data_, u32(data_, 36) + resolve(index) * 4u);
		Box box;
		std::memcpy(&box, record + 4, sizeof box);
		return {reinterpret_cast<const Op *>(record + 12), u16(record, 0), box};
	}

	// The stored frame that `index` draws; equal results mean nothing to redraw.
	std::uint16_t resolve(std::uint16_t index) const
	{
		return static_cast<std::uint16_t>(std::ceil(resolveSample(index)));
	}

	float resolveSample(float index) const
	{
		if (scene()) {
			// Static spans share an identity. A seek inside one needs no repaint.
			float last = 0;
			for (unsigned i = 0; i < u16(data_, 18); ++i) {
				const auto *p = record(28, i);
				const auto n = u32(p, 0);
				if (!n || index <= f32(p, 4))
					continue;
				const float end = f32(p, 4 + 24 * (n - 1));
				if (index < end)
					return index;
				if (end > last)
					last = end;
			}
			for (unsigned i = 0; i < shapeCount(); ++i) {
				const auto *s = shape(i);
				if (index >= u16(s, 4))
					last = std::max<float>(last, u16(s, 4));
				if (index >= u16(s, 6))
					last = std::max<float>(last, u16(s, 6));
			}
			return last;
		}
		const std::uint8_t *record = data_ + u32(data_, u32(data_, 36) + static_cast<unsigned>(index) * 4u);
		return u16(record, 0) == kSame ? u16(record, 2) : index;
	}

	Marker marker(std::uint16_t index) const
	{
		const std::uint8_t *m = data_ + u32(data_, 40) + index * 32u;
		return {u16(m, 0), u16(m, 2), reinterpret_cast<const char *>(m + 4)};
	}

	static std::uint16_t u16(const std::uint8_t *p, std::uint32_t at) { return static_cast<std::uint16_t>(p[at] | (p[at + 1] << 8)); }
	static std::uint32_t u32(const std::uint8_t *p, std::uint32_t at)
	{
		return p[at] | (p[at + 1] << 8) | (p[at + 2] << 16) | (static_cast<std::uint32_t>(p[at + 3]) << 24);
	}
	static float f32(const std::uint8_t *p, std::uint32_t at)
	{
		float v;
		std::memcpy(&v, p + at, sizeof v);
		return v;
	}

  private:
	// Validate the full graph before a display-list worker follows any offset.
	static bool validateScene(const std::uint8_t *d, std::uint32_t size)
	{
		const unsigned paths = u16(d, 16), tracks = u16(d, 18), count = u16(d, 20);
		const unsigned a = u32(d, 24), b = u32(d, 28), c = u32(d, 32), e = u32(d, 36), m = u32(d, 40);
		if (u16(d, 12) > 32767 || u16(d, 14) > 32767 || (a != 48 && a != 48 + 4 * ((count + kGroup - 1) / kGroup)) ||
			a > b || b > c || c > e || e > m || (a | b | c | e | m) % 4 ||
			b - a < 4 * paths || c - b < 4 * tracks || (e - c) % 20 || m - e != 32 * count || size - m != 32u * u16(d, 22))
			return false;
		for (unsigned i = 0; i < paths; ++i) {
			const unsigned tagged = u32(d, a + 4 * i);
			const bool literal = tagged & 1u;
			const unsigned off = tagged & ~1u;
			if (off % 4 || off < a + 4 * paths || off > b - 4)
				return false;
			const auto *p = d + off;
			unsigned n = u16(p, 0), points = u16(p, 2), base = (n + 7) & ~3u;
			if (!n || base + (literal ? 8 : 4) * points > b - off || p[4] != 0)
				return false;
			unsigned needed = 0;
			for (unsigned j = 0; j < n; ++j) {
				unsigned cmd = p[4 + j];
				if (cmd > 3)
					return false;
				needed += cmd == 3 ? 0 : cmd == 2 ? 3 : 1;
			}
			if (needed != points)
				return false;
			for (unsigned j = 0; j < 2 * points; ++j)
				if (literal ? !std::isfinite(f32(p, base + 4 * j)) : u16(p, base + 2 * j) >= tracks)
					return false;
		}
		for (unsigned i = 0; i < tracks; ++i) {
			unsigned off = u32(d, b + 4 * i);
			if (off % 4 || off < b + 4 * tracks || off > c - 8)
				return false;
			const auto *p = d + off;
			unsigned n = u32(p, 0);
			if (n > 65535 || n > (c - off - 4) / 24)
				return false;
			for (unsigned j = 0; j < (n ? 6 * n : 1); ++j)
				if (!std::isfinite(f32(p, 4 + 4 * j)))
					return false;
			for (unsigned j = 1; j < n; ++j)
				if (f32(p, 4 + 24 * j) <= f32(p, 4 + 24 * (j - 1)))
					return false;
		}
		unsigned transforms = (e - c) / 20;
		for (unsigned i = 0; i < transforms; ++i) {
			const auto *p = d + c + 20 * i;
			if (u16(p, 0) != kSame && u16(p, 0) >= i)
				return false;
			for (unsigned j = 1; j <= 8; ++j)
				if (u16(p, 2 * j) >= tracks)
					return false;
		}
		for (unsigned i = 0; i < count; ++i) {
			const auto *p = d + e + 32 * i;
			if (u16(p, 4) >= u16(p, 6) || u16(p, 6) > u16(d, 6) || u16(p, 0) >= paths ||
				(u16(p, 2) != kSame && u16(p, 2) >= transforms) || u16(p, 8) > 1 || u16(p, 10) > 2 || u16(p, 12) > 2)
				return false;
			if (a != 48) {
				const auto *range = d + 48 + 4 * (i / kGroup);
				if (u16(range, 0) > u16(p, 4) || u16(range, 2) < u16(p, 6) || u16(range, 2) > u16(d, 6))
					return false;
			}
			for (unsigned j = 7; j < 16; ++j)
				if (u16(p, 2 * j) >= tracks)
					return false;
		}
		for (unsigned i = 0; i < u16(d, 22); ++i)
			if (d[m + 32 * i + 31] != 0)
				return false;
		return true;
	}
	const std::uint8_t *data_ = nullptr;
};

} // namespace gea::framework::lottie
