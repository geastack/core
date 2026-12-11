#pragma once

// Read-only view over a compiled Lottie program (docs/lottie-format.md).
// The bytes stay where they are (flash on devices); nothing is copied.

#include <cstdint>
#include <cstring>

namespace gea::framework::lottie {

enum class PathCommand : std::uint8_t { Move = 0, Line = 1, Cubic = 2, Close = 3 };
enum class PaintKind : std::uint8_t { Fill = 0, Stroke = 1 };

struct Path {
	const std::uint8_t *commands;
	std::uint16_t commandCount;
	const float *points;  // x, y pairs in path space
	std::uint16_t pointCount;
};

struct Paint {
	PaintKind kind;
	std::uint8_t ruleOrCap;  // fill: 0 nonzero, 1 evenodd; stroke: 0 butt, 1 round, 2 square
	std::uint8_t join;       // 0 miter, 1 round, 2 bevel
	std::uint8_t r, g, b, a;
	float width;
	float miterLimit;
};

struct Matrix {
	float a, b, c, d, e, f;  // x' = a*x + c*y + e, y' = b*x + d*y + f
};

struct Op {
	std::uint16_t path;
	std::uint16_t paint;
	std::uint16_t matrix;
	std::uint8_t alpha;
	std::uint8_t reserved;
};

struct Box {
	std::int16_t x0, y0, x1, y1;  // x1, y1 exclusive
	bool empty() const { return x1 <= x0 || y1 <= y0; }
};

struct Frame {
	const Op *ops;
	std::uint16_t opCount;
	Box box;
};

struct Marker {
	std::uint16_t from;
	std::uint16_t to;  // exclusive, like lottie-web segments
	const char *name;
};

class Program {
public:
	static constexpr std::uint32_t kMagic = 0x544F4C47;
	static constexpr std::uint16_t kVersion = 1;
	static constexpr std::uint16_t kSame = 0xFFFF;

	Program() = default;

	// Returns false when the bytes are not a version 1 program, not 4-byte
	// aligned (points and ops are read as floats and u16 in place), or describe
	// no frames, a zero size or a section past the end.
	bool load(const std::uint8_t *data, std::uint32_t size) {
		if (!data || reinterpret_cast<std::uintptr_t>(data) % 4 != 0 || size < 48 || u32(data, 0) != kMagic || u16(data, 4) != kVersion || u32(data, 44) != size) return false;
		// Playback divides by the size and clamps into [0, frameCount - 1].
		if (u16(data, 6) == 0 || u16(data, 12) == 0 || u16(data, 14) == 0 || !(f32(data, 8) > 0)) return false;
		for (std::uint32_t at = 24; at < 44; at += 4)
			if (u32(data, at) > size) return false;
		data_ = data;
		return true;
	}

	bool valid() const { return data_ != nullptr; }
	std::uint16_t frameCount() const { return u16(data_, 6); }
	float fps() const { return f32(data_, 8); }
	std::uint16_t width() const { return u16(data_, 12); }
	std::uint16_t height() const { return u16(data_, 14); }
	std::uint16_t markerCount() const { return u16(data_, 22); }

	Path path(std::uint16_t index) const {
		const std::uint8_t *record = data_ + u32(data_, u32(data_, 24) + index * 4u);
		const std::uint16_t commandCount = u16(record, 0);
		const std::uint32_t pointsAt = (4u + commandCount + 3u) & ~3u;
		return {record + 4, commandCount, reinterpret_cast<const float *>(record + pointsAt), u16(record, 2)};
	}

	Paint paint(std::uint16_t index) const {
		const std::uint8_t *p = data_ + u32(data_, 28) + index * 16u;
		return {static_cast<PaintKind>(p[0]), p[1], p[2], p[4], p[5], p[6], p[7], f32(p, 8), f32(p, 12)};
	}

	Matrix matrix(std::uint16_t index) const {
		Matrix m;
		std::memcpy(&m, data_ + u32(data_, 32) + index * 24u, sizeof m);
		return m;
	}

	// Frames stored as "same as previous" resolve to the frame they repeat.
	Frame frame(std::uint16_t index) const {
		const std::uint8_t *record = data_ + u32(data_, u32(data_, 36) + resolve(index) * 4u);
		Box box;
		std::memcpy(&box, record + 4, sizeof box);
		return {reinterpret_cast<const Op *>(record + 12), u16(record, 0), box};
	}

	// The stored frame that `index` draws; equal results mean nothing to redraw.
	std::uint16_t resolve(std::uint16_t index) const {
		const std::uint8_t *record = data_ + u32(data_, u32(data_, 36) + index * 4u);
		return u16(record, 0) == kSame ? u16(record, 2) : index;
	}

	Marker marker(std::uint16_t index) const {
		const std::uint8_t *m = data_ + u32(data_, 40) + index * 32u;
		return {u16(m, 0), u16(m, 2), reinterpret_cast<const char *>(m + 4)};
	}

private:
	static std::uint16_t u16(const std::uint8_t *p, std::uint32_t at) { return static_cast<std::uint16_t>(p[at] | (p[at + 1] << 8)); }
	static std::uint32_t u32(const std::uint8_t *p, std::uint32_t at) {
		return p[at] | (p[at + 1] << 8) | (p[at + 2] << 16) | (static_cast<std::uint32_t>(p[at + 3]) << 24);
	}
	static float f32(const std::uint8_t *p, std::uint32_t at) {
		float v;
		std::memcpy(&v, p + at, sizeof v);
		return v;
	}

	const std::uint8_t *data_ = nullptr;
};

}  // namespace gea::framework::lottie
