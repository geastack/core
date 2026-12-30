#pragma once

#include "canvas.h"
#include "display.h"
#include "image.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <optional>

#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#if __has_include("esp_heap_caps.h")
#include "esp_heap_caps.h"
#else
#define GEA_DISPLAY_PRESENT_HAS_ESP_HEAP_CAPS 0
#define MALLOC_CAP_INTERNAL 0
#define MALLOC_CAP_DMA 0
#define MALLOC_CAP_8BIT 0
inline void *heap_caps_malloc(std::size_t size, int)
{
	return std::malloc(size);
}
inline void heap_caps_free(void *ptr)
{
	std::free(ptr);
}
#endif

namespace gea::framework::display_present {

struct Rect {
	int x0 = 0;
	int y0 = 0;
	int x1 = -1;
	int y1 = -1;
};

inline bool valid(const Rect &rect)
{
	return rect.x0 <= rect.x1 && rect.y0 <= rect.y1;
}

inline int area(const Rect &rect)
{
	if (!valid(rect)) return 0;
	return (rect.x1 - rect.x0 + 1) * (rect.y1 - rect.y0 + 1);
}

inline Rect unite(const Rect &a, const Rect &b)
{
	if (!valid(a)) return b;
	if (!valid(b)) return a;
	Rect out = a;
	if (b.x0 < out.x0) out.x0 = b.x0;
	if (b.y0 < out.y0) out.y0 = b.y0;
	if (b.x1 > out.x1) out.x1 = b.x1;
	if (b.y1 > out.y1) out.y1 = b.y1;
	return out;
}

inline Rect fullScreen(int width, int height)
{
	return {0, 0, width - 1, height - 1};
}

inline Rect clampAndAlign(Rect rect, int width, int height)
{
	rect.x0 &= ~1;
	rect.y0 &= ~1;
	rect.x1 |= 1;
	rect.y1 |= 1;
	if (rect.x0 < 0) rect.x0 = 0;
	if (rect.y0 < 0) rect.y0 = 0;
	if (rect.x1 >= width) rect.x1 = width - 1;
	if (rect.y1 >= height) rect.y1 = height - 1;
	return rect;
}

// A hot per-frame table in internal RAM: main SRAM first (MALLOC_CAP_DMA keeps
// it out of the S31/P4 LP RAM, slower than PSRAM), then any internal RAM. Not
// PSRAM: a PSRAM allocation on this path blanks the CO5300 panel (below).
inline void *internalHotAlloc(std::size_t bytes)
{
	void *p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
	return p ? p : heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// unique_ptr deleter that frees buffers allocated via heap_caps_malloc.
// We must NOT use the global operator delete (or std::default_delete) here:
// the project's overridden operator new (targets/esp32/services/heap.cpp)
// routes through EspHeapAllocator and prefers PSRAM; freeing a
// heap_caps_malloc(INTERNAL) buffer through that path corrupts the heap.
struct HeapCapsFree {
	void operator()(void *p) const noexcept {
		heap_caps_free(p);
	}
};

static constexpr int kInlineCircleEntryCapacity = 32;

using VerticalRun = gea::platform::display::DisplayVerticalRun;

struct Command {
    // Consecutive one-pixel strokes of a single paint, in painter order.
    // x/y/w/h enclose the whole group for damage and chunk rejection.
    std::vector<VerticalRun> verticalRuns;
	// Value-initialising a vector element must not first zero a whole
	// circle batch for every image, text or rectangle. Fields below carry
	// their own defaults and only circle batches engage the inline array.
	Command() {}
	gea::framework::graphics::ImageReference imageReference;
	using CircleEntry = gea::framework::graphics::CircleEntry;

	gea::platform::display::DisplayPresentCommandType type =
		gea::platform::display::DisplayPresentCommandType::Clear;
	gea::framework::graphics::pixel::native_t color = 0;
	std::uint8_t alpha = 255;
	// DrawImageScaled: the image mixed with `color` at tint/255 (0: none).
	std::uint8_t tint = 0;
	bool pixelDouble = false;
	bool bilinearBlocks = false;
	// A snapshot, since the next frame can overwrite the same image in place.
	std::uint8_t occupied[8]{};
	const gea::framework::graphics::pixel::native_t *pixels = nullptr;
	const std::uint8_t *alphaPixels = nullptr;
	const gea::framework::graphics::ImageRow *imageRows = nullptr;
	gea::framework::graphics::ImageSource source() const { return {pixels, alphaPixels, imageRows}; }
	int srcWidth = 0;
	int srcHeight = 0;
	int x = 0;
	int y = 0;
	int w = 0;
	int h = 0;
	int x0 = 0;
	int y0 = 0;
	int x1 = 0;
	int y1 = 0;
	int x2 = 0;
	int y2 = 0;
	int radius = 0;
	float scale = 1.0f;
	int fontFamilyId = -1;
	int fontSizePx = 16;
	std::string text;
	// FillCirclesRgb565: small batches stay inline; larger batches own an
	// INTERNAL-RAM buffer of CircleEntry triples (sorted by y), allocated once
	// in extractFrame. No PSRAM deinterleave copy — the canvas rasterizer reads
	// directly from this storage.
	std::optional<std::array<CircleEntry, kInlineCircleEntryCapacity>> inlineCircles;
	std::unique_ptr<CircleEntry[], HeapCapsFree> circlesBuffer;
	int circlesCount = 0;
	// FillTrianglesRgb565: same ownership scheme as the circle batch. Entries
	// stay in the producer's painter's (depth) order; the batch's overall row
	// extent is cached in the Command's y0/y1 fields for whole-chunk skips.
	std::unique_ptr<gea::framework::graphics::TriangleEntry[], HeapCapsFree> trianglesBuffer;
	int trianglesCount = 0;
	// PaintRows: w and h are the area it covers, from the top-left corner.
	std::shared_ptr<const gea::platform::display::DisplayRowPaint> painter;

	const CircleEntry *circleEntries() const
	{
		return inlineCircles ? inlineCircles->data() : circlesBuffer.get();
	}

	bool hasCircleEntries() const
	{
		return circlesCount <= 0 || circleEntries() != nullptr;
	}
};

struct Frame {
	std::vector<Command> commands;
	// Embedded canvas batches preserve bitmap drawing semantics: circle painter
	// order and the established triangle edge rasterization remain observable.
	bool bitmapSemantics = false;

	void clear()
	{
		commands.clear();
	}
};

inline Rect rectFromBox(int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0) return {};
	return {x, y, x + w - 1, y + h - 1};
}

inline Rect circleBounds(int x, int y, int radius)
{
	return {x - radius, y - radius, x + radius, y + radius};
}

inline Rect triangleBounds(const Command &command)
{
	return {
		std::min({command.x0, command.x1, command.x2}),
		std::min({command.y0, command.y1, command.y2}),
		std::max({command.x0, command.x1, command.x2}),
		std::max({command.y0, command.y1, command.y2}),
	};
}

inline Rect textBounds(const Command &command)
{
	const int glyphWidth = std::max(1, static_cast<int>(8.0f * command.scale + 0.5f));
	const int glyphHeight = std::max(1, static_cast<int>(16.0f * command.scale + 0.5f));
	return rectFromBox(command.x, command.y, static_cast<int>(command.text.size()) * glyphWidth, glyphHeight);
}

inline Rect commandBounds(const Command &command, int width, int height)
{
	using Type = gea::platform::display::DisplayPresentCommandType;
	switch (command.type) {
	case Type::Clear:
		return fullScreen(width, height);
	case Type::FillRectRgb565:
	case Type::StrokeRectRgb565:
		return rectFromBox(command.x, command.y, command.w, command.h);
	case Type::FillTriangleRgb565:
		return triangleBounds(command);
	case Type::FillCircleRgb565:
	case Type::StrokeCircleRgb565:
		return circleBounds(command.x, command.y, command.radius);
	case Type::FillCirclesRgb565: {
		Rect bounds{};
		const auto *circles = command.circleEntries();
		const int limit = command.circlesCount;
		if (!circles) return bounds;
		for (int i = 0; i < limit; i++) {
			bounds = unite(bounds, circleBounds(circles[i].x, circles[i].y, command.radius));
		}
		return bounds;
	}
	case Type::FillTrianglesRgb565: {
		Rect bounds{};
		const gea::framework::graphics::TriangleEntry *tris = command.trianglesBuffer.get();
		const int limit = command.trianglesCount;
		if (!tris) return bounds;
		for (int i = 0; i < limit; i++) {
			const auto &t = tris[i];
			const Rect triRect{
				std::min({static_cast<int>(t.x0), static_cast<int>(t.x1), static_cast<int>(t.x2)}),
				static_cast<int>(t.rowY0),
				std::max({static_cast<int>(t.x0), static_cast<int>(t.x1), static_cast<int>(t.x2)}),
				static_cast<int>(t.rowY1),
			};
			bounds = unite(bounds, triRect);
		}
		return bounds;
	}
	case Type::DrawImage:
		return rectFromBox(command.x, command.y, command.srcWidth, command.srcHeight);
	case Type::DrawImageScaled:
	case Type::DrawImageRotated90CW:
		return rectFromBox(command.x, command.y, command.w, command.h);
	case Type::DrawImageTiledX:
		return rectFromBox(command.x, command.y, command.w, command.srcHeight);
	case Type::FillText:
		return textBounds(command);
	case Type::PaintRows:
		return rectFromBox(0, 0, command.w, command.h);
	}
	return {};
}

inline void addRect(Rect *rects, int *count, int capacity, Rect rect, int width, int height)
{
	if (!rects || !count || capacity <= 0) return;
	rect = clampAndAlign(rect, width, height);
	if (!valid(rect)) return;

	for (int i = 0; i < *count; i++) {
		if (rects[i].x0 <= rect.x1 + 1 && rects[i].x1 + 1 >= rect.x0 &&
		    rects[i].y0 <= rect.y1 + 1 && rects[i].y1 + 1 >= rect.y0) {
			rects[i] = unite(rects[i], rect);
			return;
		}
	}

	if (*count < capacity) {
		rects[(*count)++] = rect;
		return;
	}

	int best = 0;
	int bestCost = 0x7fffffff;
	for (int i = 0; i < *count; i++) {
		const Rect merged = unite(rects[i], rect);
		const int cost = area(merged) - area(rects[i]);
		if (cost < bestCost) {
			bestCost = cost;
			best = i;
		}
	}
	rects[best] = unite(rects[best], rect);
}

inline void addCommandBounds(const Command &command, Rect *rects, int *count, int capacity, int width, int height)
{
	using Type = gea::platform::display::DisplayPresentCommandType;
	if (command.type == Type::DrawImageScaled && command.bilinearBlocks) {
		const int tw = ((command.srcWidth + 7) / 8) * 8;
		const int th = ((command.srcHeight + 7) / 8) * 8;
		for (int y = 0; y < 8; ++y) {
			for (int x = 0; x < 8; ++x) {
				if (!(command.occupied[y] & (1u << x))) continue;
				addRect(rects, count, capacity, rectFromBox(command.x + x * tw, command.y + y * th,
				        std::min(tw, command.w - x * tw), std::min(th, command.h - y * th)), width, height);
			}
		}
		return;
	}
	if (command.type == Type::FillCirclesRgb565) {
		const auto *circles = command.circleEntries();
		const int limit = command.circlesCount;
		if (!circles) return;
		for (int i = 0; i < limit; i++) {
			addRect(rects, count, capacity, circleBounds(circles[i].x, circles[i].y, command.radius), width, height);
		}
		return;
	}
	addRect(rects, count, capacity, commandBounds(command, width, height), width, height);
}

// An app-registered buffer (native surface, ImageData565, video frame) is
// rewritten in place, so equal pointers say nothing about equal pixels.
inline bool imagePixelsStable(const Command &command)
{
	return !gea::framework::graphics::ImageStore::instance().pixelsMayChange(command.pixels, command.imageReference.id());
}

inline bool commandsEqual(const Command &a, const Command &b)
{
	if (a.type != b.type || a.alpha != b.alpha) return false;
    if (!a.verticalRuns.empty() || !b.verticalRuns.empty()) return false;
	using Type = gea::platform::display::DisplayPresentCommandType;
	switch (a.type) {
	case Type::Clear:
		return a.color == b.color;
	case Type::FillRectRgb565:
	case Type::StrokeRectRgb565:
		return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h && a.color == b.color;
	case Type::FillTriangleRgb565:
		return a.x0 == b.x0 && a.y0 == b.y0 && a.x1 == b.x1 && a.y1 == b.y1 &&
		       a.x2 == b.x2 && a.y2 == b.y2 && a.color == b.color;
	case Type::FillCircleRgb565:
	case Type::StrokeCircleRgb565:
		return a.x == b.x && a.y == b.y && a.radius == b.radius && a.color == b.color;
	case Type::FillCirclesRgb565:
	{
		if (a.radius != b.radius || a.circlesCount != b.circlesCount)
			return false;
		if (a.circlesCount == 0)
			return true;
		const auto *ap = a.circleEntries();
		const auto *bp = b.circleEntries();
		if (!ap || !bp)
			return ap == bp;
		for (int i = 0; i < a.circlesCount; ++i)
			if (ap[i].x != bp[i].x || ap[i].y != bp[i].y || ap[i].color != bp[i].color)
				return false;
		return true;
	}
	case Type::FillTrianglesRgb565:
	{
		if (a.trianglesCount != b.trianglesCount)
			return false;
		if (a.trianglesCount == 0)
			return true;
		const auto *ap = a.trianglesBuffer.get();
		const auto *bp = b.trianglesBuffer.get();
		if (!ap || !bp)
			return ap == bp;
		for (int i = 0; i < a.trianglesCount; ++i)
		{
			const auto &x = ap[i];
			const auto &y = bp[i];
			if (x.x0 != y.x0 || x.y0 != y.y0 || x.x1 != y.x1 || x.y1 != y.y1 || x.x2 != y.x2 ||
				x.y2 != y.y2 || x.color != y.color || x.rowY0 != y.rowY0 || x.rowY1 != y.rowY1)
				return false;
		}
		return true;
	}
	case Type::DrawImage:
		return a.imageRows == b.imageRows && a.pixels == b.pixels && a.alphaPixels == b.alphaPixels &&
			   a.srcWidth == b.srcWidth && a.srcHeight == b.srcHeight && a.x == b.x && a.y == b.y && imagePixelsStable(a);
	case Type::DrawImageScaled:
	case Type::DrawImageRotated90CW:
		return a.imageRows == b.imageRows && a.pixels == b.pixels && a.alphaPixels == b.alphaPixels &&
		       a.srcWidth == b.srcWidth && a.srcHeight == b.srcHeight &&
		       a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h && a.tint == b.tint && a.pixelDouble == b.pixelDouble && a.bilinearBlocks == b.bilinearBlocks &&
		       a.radius == b.radius && ((a.tint == 0 && !a.bilinearBlocks) || a.color == b.color) && imagePixelsStable(a);
	case Type::DrawImageTiledX:
		return a.imageRows == b.imageRows && a.pixels == b.pixels && a.alphaPixels == b.alphaPixels &&
		       a.srcWidth == b.srcWidth && a.srcHeight == b.srcHeight &&
		       a.x == b.x && a.y == b.y && a.w == b.w && imagePixelsStable(a);
	case Type::FillText:
		return a.x == b.x && a.y == b.y && a.color == b.color && a.scale == b.scale &&
		       a.fontFamilyId == b.fontFamilyId && a.fontSizePx == b.fontSizePx && a.text == b.text;
	case Type::PaintRows:
		// What it will paint is known only to the app.
		return false;
	}
	return false;
}

inline bool extractFrame(const gea::platform::display::DisplayPresentCommand *commands, int commandCount, Frame &frame, bool bitmapSemantics = false, bool groupStrokes = false)
{
	frame.bitmapSemantics = bitmapSemantics;
	frame.clear();
	if (!commands || commandCount <= 0) return false;
	frame.commands.reserve(static_cast<std::size_t>(groupStrokes ? std::min(commandCount, 64) : commandCount));
	for (int i = 0; i < commandCount; i++) {
		const auto &command = commands[i];
		// Construct in place: even a single image command contains inline batch storage.
		Command &out = frame.commands.emplace_back();
		auto reject = [&frame]() { frame.commands.pop_back(); return false; };
		int imageHint = -1;
		out.type = command.type;
		switch (command.type) {
		case gea::platform::display::DisplayPresentCommandType::Clear:
			out.color = command.clear.color;
			break;
		case gea::platform::display::DisplayPresentCommandType::FillRectRgb565:
			out.x = command.fillRectRgb565.x;
			out.y = command.fillRectRgb565.y;
			out.w = command.fillRectRgb565.w;
			out.h = command.fillRectRgb565.h;
			out.color = command.fillRectRgb565.color;
			out.alpha = command.fillRectRgb565.alpha;
			if (groupStrokes && command.fillRectRgb565.extraCount > 0) {
				const auto &rect = command.fillRectRgb565;
				if (out.w != 1 || !rect.extraRuns) return reject();
				out.verticalRuns.reserve(rect.extraCount + 1);
				out.verticalRuns.push_back({out.x, out.y, out.h});
				out.verticalRuns.insert(out.verticalRuns.end(), rect.extraRuns, rect.extraRuns + rect.extraCount);
				int right = out.x, bottom = out.y;
				for (const auto &r : out.verticalRuns) {
					if (r.x < -32768 || r.x > 32767 || r.y < -32768 || r.y > 32767 ||
					    r.height <= 0 || r.height > 65535) return reject();
					out.x = std::min(out.x, r.x);
					out.y = std::min(out.y, r.y);
					right = std::max(right, r.x + 1);
					bottom = std::max(bottom, r.y + r.height);
				}
				out.w = right - out.x;
				out.h = bottom - out.y;
			}
			break;
		case gea::platform::display::DisplayPresentCommandType::StrokeRectRgb565:
			out.x = command.strokeRectRgb565.x;
			out.y = command.strokeRectRgb565.y;
			out.w = command.strokeRectRgb565.w;
			out.h = command.strokeRectRgb565.h;
			out.color = command.strokeRectRgb565.color;
			out.alpha = command.strokeRectRgb565.alpha;
			break;
		case gea::platform::display::DisplayPresentCommandType::FillTriangleRgb565:
			out.x0 = command.fillTriangleRgb565.x0;
			out.y0 = command.fillTriangleRgb565.y0;
			out.x1 = command.fillTriangleRgb565.x1;
			out.y1 = command.fillTriangleRgb565.y1;
			out.x2 = command.fillTriangleRgb565.x2;
			out.y2 = command.fillTriangleRgb565.y2;
			out.color = command.fillTriangleRgb565.color;
			out.alpha = command.fillTriangleRgb565.alpha;
			break;
			case gea::platform::display::DisplayPresentCommandType::FillCircleRgb565:
				out.x = command.fillCircleRgb565.x;
				out.y = command.fillCircleRgb565.y;
				out.radius = command.fillCircleRgb565.radius;
				out.color = command.fillCircleRgb565.color;
				out.alpha = command.fillCircleRgb565.alpha;
				break;
			case gea::platform::display::DisplayPresentCommandType::StrokeCircleRgb565:
				out.x = command.strokeCircleRgb565.x;
				out.y = command.strokeCircleRgb565.y;
				out.radius = command.strokeCircleRgb565.radius;
				out.color = command.strokeCircleRgb565.color;
				out.alpha = command.strokeCircleRgb565.alpha;
				break;
			case gea::platform::display::DisplayPresentCommandType::FillCirclesRgb565: {
				const auto &src = command.fillCirclesRgb565;
				if (!src.xs || !src.ys || !src.colors || src.count < 0 || src.radius <= 0) return reject();
				out.radius = src.radius;
				out.alpha = src.alpha;
				// Opt 4: small inline storage, otherwise one owned INTERNAL-RAM
				// buffer, sorted in place.
				//
				// The previous design did TWO things this loop now collapses into
				// one: (a) build an interleaved scratch array in INTERNAL RAM and
				// sort it, then (b) scatter-copy the sorted triples into three
				// PSRAM std::vector<uint16_t>'s on the Command. Both the second
				// alloc and the PSRAM stores are gone — extractFrame allocates
				// either an inline Command array or ONE CircleEntry[] in INTERNAL
				// RAM, sorts it, and the canvas rasterizer reads directly from it.
				//
				// MALLOC_CAP_INTERNAL is required: the project's overridden
				// operator new (targets/esp32/services/heap.cpp) prefers PSRAM,
				// and empirically a new PSRAM allocation in this hot path blanks
				// the CO5300 panel — even a 4-byte alloc.
				const int count = src.count;
				using gea::framework::graphics::CircleEntry;
				if (count > 0) {
					CircleEntry *buffer = nullptr;
					if (count <= kInlineCircleEntryCapacity) {
						buffer = out.inlineCircles.emplace().data();
					} else {
						buffer = static_cast<CircleEntry *>(
							internalHotAlloc(sizeof(CircleEntry) * static_cast<std::size_t>(count)));
						if (!buffer) return reject();
					}
					bool sortedByBucket = false;
					constexpr int kCircleBucketSortMaxYRange = 2048;
					if (!bitmapSemantics && count <= 65535) {
						int minY = static_cast<int>(src.ys[0]);
						int maxY = minY;
						for (int i = 1; i < count; i++) {
							const int y = static_cast<int>(src.ys[i]);
							if (y < minY) minY = y;
							if (y > maxY) maxY = y;
						}
						const int yRange = maxY - minY + 1;
						if (yRange > 0 && yRange <= kCircleBucketSortMaxYRange) {
							std::uint16_t offsets[kCircleBucketSortMaxYRange] = {};
							for (int i = 0; i < count; i++) {
								offsets[static_cast<int>(src.ys[i]) - minY]++;
							}
							std::uint16_t running = 0;
							for (int y = 0; y < yRange; y++) {
								const std::uint16_t n = offsets[y];
								offsets[y] = running;
								running = static_cast<std::uint16_t>(running + n);
							}
							for (int i = 0; i < count; i++) {
								const int bucket = static_cast<int>(src.ys[i]) - minY;
								buffer[offsets[bucket]++] = CircleEntry{src.ys[i], src.xs[i], src.colors[i]};
							}
							sortedByBucket = true;
						}
					}
					if (!sortedByBucket) {
						for (int i = 0; i < count; i++) {
							buffer[i] = CircleEntry{src.ys[i], src.xs[i], src.colors[i]};
						}
						if (!bitmapSemantics)
							std::sort(buffer, buffer + count,
								[](const CircleEntry &a, const CircleEntry &b) { return a.y < b.y; });
					}
					if (!out.inlineCircles) out.circlesBuffer.reset(buffer);
				}
				out.circlesCount = count;
				break;
			}
		case gea::platform::display::DisplayPresentCommandType::FillTrianglesRgb565: {
			// Same INTERNAL-RAM ownership rationale as the circle batch above.
			// Entries arrive pre-packed and depth-ordered from the canvas layer;
			// the copy also caches the batch-wide row extent in the Command's
			// y0/y1 fields for whole-chunk skips in commandRowExtent.
			const auto &src = command.fillTrianglesRgb565;
			if (!src.entries || src.count < 0) return reject();
			out.alpha = src.alpha;
			using gea::framework::graphics::TriangleEntry;
			const int count = src.count;
			int batchY0 = 0;
			int batchY1 = -1;
			if (count > 0) {
				TriangleEntry *buffer = static_cast<TriangleEntry *>(
					internalHotAlloc(sizeof(TriangleEntry) * static_cast<std::size_t>(count)));
				if (!buffer) return reject();
				std::memcpy(buffer, src.entries, sizeof(TriangleEntry) * static_cast<std::size_t>(count));
				batchY0 = buffer[0].rowY0;
				batchY1 = buffer[0].rowY1;
				for (int i = 1; i < count; i++) {
					if (buffer[i].rowY0 < batchY0) batchY0 = buffer[i].rowY0;
					if (buffer[i].rowY1 > batchY1) batchY1 = buffer[i].rowY1;
				}
				out.trianglesBuffer.reset(buffer);
			}
			out.trianglesCount = count;
			out.y0 = batchY0;
			out.y1 = batchY1;
			break;
		}
		case gea::platform::display::DisplayPresentCommandType::DrawImage:
			if ((!command.drawImage.pixels && !command.imageRows) || command.drawImage.srcWidth <= 0 || command.drawImage.srcHeight <= 0) return reject();
			out.pixels = command.drawImage.pixels;
			out.imageRows = command.imageRows;
			if (command.drawImage.imageSlotPlusOne > 0) imageHint = command.drawImage.imageSlotPlusOne - 1;
			out.alphaPixels = command.drawImage.alphaPixels;
			out.srcWidth = command.drawImage.srcWidth;
			out.srcHeight = command.drawImage.srcHeight;
			out.x = command.drawImage.x;
			out.y = command.drawImage.y;
			out.alpha = command.drawImage.alpha;
			break;
		case gea::platform::display::DisplayPresentCommandType::DrawImageScaled:
			if ((!command.drawImageScaled.pixels && !command.imageRows) || command.drawImageScaled.srcWidth <= 0 ||
			    command.drawImageScaled.srcHeight <= 0 || command.drawImageScaled.w <= 0 ||
			    command.drawImageScaled.h <= 0)
				return reject();
			imageHint = command.drawImageScaled.imageSlotPlusOne - 1;
			out.pixels = command.drawImageScaled.pixels;
			out.imageRows = command.imageRows;
			out.alphaPixels = command.drawImageScaled.alphaPixels;
			out.srcWidth = command.drawImageScaled.srcWidth;
			out.srcHeight = command.drawImageScaled.srcHeight;
			out.x = command.drawImageScaled.x;
			out.y = command.drawImageScaled.y;
			out.w = command.drawImageScaled.w;
			out.h = command.drawImageScaled.h;
			out.alpha = command.drawImageScaled.alpha;
			out.radius = command.drawImageScaled.radius;
			out.tint = command.drawImageScaled.tint;
			out.pixelDouble = command.drawImageScaled.pixelDouble;
			out.bilinearBlocks = command.drawImageScaled.bilinearBlocks && !out.source().hasAlpha() && !out.radius &&
			                     !out.tint && out.alpha == 255 && out.w == 8LL * out.srcWidth && out.h == 8LL * out.srcHeight;
			out.color = (command.drawImageScaled.tint || command.drawImageScaled.bilinearBlocks) ? command.drawImageScaled.tintColor : 0;
			if (out.bilinearBlocks) {
				// Include one source cell on every side for the filter footprint.
				const int tw = (out.srcWidth + 7) / 8, th = (out.srcHeight + 7) / 8;
				for (int y = 0; y < out.srcHeight; y += th) {
					for (int x = 0; x < out.srcWidth; x += tw) {
						const int right = std::min(x + tw + 1, out.srcWidth);
						const int bottom = std::min(y + th + 1, out.srcHeight);
						bool active = false;
						for (int j = std::max(y - 1, 0); j < bottom && !active; ++j) {
							const auto *row = out.source().row(j, out.srcWidth).pixels;
							for (int k = std::max(x - 1, 0); k < right; ++k)
								if (row[k] != out.color) { active = true; break; }
						}
						if (active) out.occupied[y / th] |= 1u << (x / tw);
					}
				}
			}
			break;
		case gea::platform::display::DisplayPresentCommandType::DrawImageRotated90CW:
			if ((!command.drawImageRotated90CW.pixels && !command.imageRows) || command.drawImageRotated90CW.srcWidth <= 0 ||
			    command.drawImageRotated90CW.srcHeight <= 0 || command.drawImageRotated90CW.w <= 0 ||
			    command.drawImageRotated90CW.h <= 0)
				return reject();
			out.pixels = command.drawImageRotated90CW.pixels;
			out.imageRows = command.imageRows;
			out.alphaPixels = command.drawImageRotated90CW.alphaPixels;
			out.srcWidth = command.drawImageRotated90CW.srcWidth;
			out.srcHeight = command.drawImageRotated90CW.srcHeight;
			out.x = command.drawImageRotated90CW.x;
			out.y = command.drawImageRotated90CW.y;
			out.w = command.drawImageRotated90CW.w;
			out.h = command.drawImageRotated90CW.h;
			out.alpha = command.drawImageRotated90CW.alpha;
			break;
		case gea::platform::display::DisplayPresentCommandType::DrawImageTiledX:
			if ((!command.drawImageTiledX.pixels && !command.imageRows) || command.drawImageTiledX.srcWidth <= 0 ||
			    command.drawImageTiledX.srcHeight <= 0 || command.drawImageTiledX.w <= 0)
				return reject();
			out.pixels = command.drawImageTiledX.pixels;
			out.imageRows = command.imageRows;
			out.alphaPixels = command.drawImageTiledX.alphaPixels;
			out.srcWidth = command.drawImageTiledX.srcWidth;
			out.srcHeight = command.drawImageTiledX.srcHeight;
			out.x = command.drawImageTiledX.x;
			out.y = command.drawImageTiledX.y;
			out.w = command.drawImageTiledX.w;
			out.alpha = command.drawImageTiledX.alpha;
			break;
		case gea::platform::display::DisplayPresentCommandType::FillText:
			if (!command.fillText.text) return reject();
			out.text = command.fillText.text;
			out.x = command.fillText.x;
			out.y = command.fillText.y;
			out.color = command.fillText.color;
			out.scale = command.fillText.scale;
			out.fontFamilyId = command.fillText.fontFamilyId;
			out.fontSizePx = command.fillText.fontSizePx;
			out.alpha = command.fillText.alpha;
			break;
		case gea::platform::display::DisplayPresentCommandType::PaintRows:
			if (!command.paintRows.painter || !*command.paintRows.painter || command.paintRows.w <= 0 ||
			    command.paintRows.h <= 0)
				return reject();
			out.painter = *command.paintRows.painter;
			out.w = command.paintRows.w;
			out.h = command.paintRows.h;
			break;
		}
		if (out.source())
			out.imageReference = gea::framework::graphics::ImageReference(
				gea::framework::graphics::ImageStore::instance().idForPixels(out.source().identity(), imageHint));
	}
	return true;
}

inline bool frameHasOpaqueBase(const Frame &frame, int width, int height)
{
	if (frame.commands.empty()) return false;
	const Command &first = frame.commands.front();
	using Type = gea::platform::display::DisplayPresentCommandType;
	if (!first.verticalRuns.empty()) return false;
	if (first.type == Type::Clear) return true;
	if (first.alpha != 255) return false;
	Rect bounds;
	if (first.type == Type::FillRectRgb565) {
		bounds = rectFromBox(first.x, first.y, first.w, first.h);
	} else if (first.type == Type::DrawImage && !first.source().hasAlpha()) {
		// A full-panel opaque image (putImageData of a whole-screen buffer)
		// paints every pixel, the same as a full-panel fill.
		bounds = rectFromBox(first.x, first.y, first.srcWidth, first.srcHeight);
	} else if (first.type == Type::PaintRows) {
		bounds = rectFromBox(0, 0, first.w, first.h);
	} else {
		return false;
	}
	return bounds.x0 <= 0 && bounds.y0 <= 0 && bounds.x1 >= width - 1 && bounds.y1 >= height - 1;
}

// Whether the app named the rows that differ, so that nothing else of the
// background has to be sent again.
inline bool namesChangedRows(const Command &command)
{
	return command.type == gea::platform::display::DisplayPresentCommandType::PaintRows && command.painter &&
	       command.painter->changedCount >= 0;
}

inline int dirtyRects(const Frame *previous,
                      const Frame &current,
                      Rect *rects,
                      int capacity,
                      int width,
                      int height)
{
	if (!rects || capacity <= 0 || width <= 0 || height <= 0) return 0;
	if (!frameHasOpaqueBase(current, width, height)) {
		rects[0] = fullScreen(width, height);
		return 1;
	}
	if (!previous || !frameHasOpaqueBase(*previous, width, height)) {
		rects[0] = fullScreen(width, height);
		return 1;
	}

	int count = 0;
	std::size_t oldEnd = previous->commands.size();
	std::size_t newEnd = current.commands.size();
	// Inserting or removing a marker can shift an entire static HUD by
	// one command. Match that suffix from the end. Any overlap with a
	// changed command is still replayed inside the latter's dirty region.
	// Use commandsEqual even here so mutable image buffers stay dirty.
	if (oldEnd != newEnd) {
		while (oldEnd && newEnd && commandsEqual(previous->commands[oldEnd-1], current.commands[newEnd-1])) {
			--oldEnd;
			--newEnd;
		}
	}
	const std::size_t commandCount = std::max(oldEnd, newEnd);
	for (std::size_t i = 0; i < commandCount; i++) {
		const Command *oldCommand = i < oldEnd ? &previous->commands[i] : nullptr;
		const Command *newCommand = i < newEnd ? &current.commands[i] : nullptr;
		if (oldCommand && newCommand && commandsEqual(*oldCommand, *newCommand)) continue;
		if (oldCommand && newCommand && oldCommand->type == newCommand->type && namesChangedRows(*newCommand) &&
		    oldCommand->w == newCommand->w && oldCommand->h == newCommand->h) {
			const auto &rows = *newCommand->painter;
			for (int n = 0; n < rows.changedCount; n++) {
				const int from = std::max(0, rows.changed[n * 2]);
				const int to = std::min(newCommand->h, rows.changed[n * 2 + 1]);
				if (from < to) addRect(rects, &count, capacity, rectFromBox(0, from, newCommand->w, to - from), width, height);
			}
			continue;
		}
		if (oldCommand) addCommandBounds(*oldCommand, rects, &count, capacity, width, height);
		if (newCommand) addCommandBounds(*newCommand, rects, &count, capacity, width, height);
	}

	int totalArea = 0;
	for (int i = 0; i < count; i++) totalArea += area(rects[i]);
	if (totalArea >= width * height) {
		rects[0] = fullScreen(width, height);
		return 1;
	}
	return count;
}

// Cheap vertical extent of a command, for skipping whole flush chunks.
// Returns false for types without a cheap extent (Clear, FillText, the
// pre-banded circle batch) — those must be visited by every chunk, and
// outY0/outY1 are set to the full display range.
inline bool commandRowExtent(const Command &command, int displayHeight, int &outY0, int &outY1)
{
	using Type = gea::platform::display::DisplayPresentCommandType;
	switch (command.type) {
	case Type::FillRectRgb565:
	case Type::StrokeRectRgb565:
		outY0 = command.y;
		outY1 = command.y + command.h - 1;
		return true;
	case Type::FillTriangleRgb565: {
		const int lo01 = command.y0 < command.y1 ? command.y0 : command.y1;
		const int hi01 = command.y0 > command.y1 ? command.y0 : command.y1;
		outY0 = lo01 < command.y2 ? lo01 : command.y2;
		outY1 = hi01 > command.y2 ? hi01 : command.y2;
		return true;
	}
	case Type::FillTrianglesRgb565:
		// Batch-wide extent cached at extract time; per-entry rejects happen
		// inside the raster loop.
		outY0 = command.y0;
		outY1 = command.y1;
		return true;
	case Type::FillCircleRgb565:
	case Type::StrokeCircleRgb565:
		outY0 = command.y - command.radius;
		outY1 = command.y + command.radius;
		return true;
	case Type::DrawImage:
	case Type::DrawImageTiledX:
		outY0 = command.y;
		outY1 = command.y + command.srcHeight - 1;
		return true;
	case Type::DrawImageScaled:
	case Type::DrawImageRotated90CW:
		outY0 = command.y;
		outY1 = command.y + command.h - 1;
		return true;
	case Type::PaintRows:
		outY0 = 0;
		outY1 = command.h - 1;
		return true;
	case Type::FillText:
		if (command.fontFamilyId < 0) {
			const Rect bounds = textBounds(command);
			outY0 = bounds.y0;
			outY1 = bounds.y1;
			return true;
		}
		break;
	default:
		break;
	}
	outY0 = 0;
	outY1 = displayHeight - 1;
	return false;
}

// Runs a row painter over the part of its area inside one raster strip. Whole
// RGB565 rows are painted where they are sent from; a narrower region or another
// pixel format goes through a few rows of its own.
inline void paintCommandRows(gea::framework::graphics::pixel::native_t *buffer,
                             int stridePixels,
                             int regionX0,
                             int regionWidth,
                             int row,
                             int chunkRows,
                             const Command &command)
{
	namespace pixel = gea::framework::graphics::pixel;
	const int first = std::max(row, 0);
	const int last = std::min(row + chunkRows, command.h);
	const int left = std::max(regionX0, 0);
	const int right = std::min(regionX0 + regionWidth, command.w);
	if (!command.painter || first >= last || left >= right) return;
	auto *out = buffer + static_cast<std::ptrdiff_t>(first - row) * stridePixels + (left - regionX0);
	if constexpr (std::is_same_v<pixel::native_t, std::uint16_t>) {
		if (left == 0 && right == command.w && stridePixels == command.w) {
			auto *strip = reinterpret_cast<std::uint16_t *>(out);
			(*command.painter)(strip, command.w, first, last - first);
			pixel::rgb565ToPanelOrder(strip, command.w * (last - first));
			return;
		}
	}
	constexpr int blockRows = 16;
	std::vector<std::uint16_t> block(static_cast<std::size_t>(command.w) * std::min(blockRows, last - first));
	for (int y = first; y < last; y += blockRows) {
		const int rows = std::min(blockRows, last - y);
		(*command.painter)(block.data(), command.w, y, rows);
		for (int k = 0; k < rows; ++k, out += stridePixels) {
			const std::uint16_t *source = block.data() + static_cast<std::size_t>(k) * command.w + left;
			for (int x = 0; x < right - left; ++x) out[x] = pixel::standard565ToNative(source[x]);
		}
	}
}

inline void rasterCommandRows(gea::framework::graphics::Canvas &canvas,
                              gea::framework::graphics::pixel::native_t *buffer,
                              int regionX0,
                              int regionWidth,
                              int row,
                              int chunkRows,
                              int displayHeight,
                              const Command &command,
                              bool bitmapSemantics = false)
{
	if (!buffer) return;
	using Type = gea::platform::display::DisplayPresentCommandType;
	// Row-extent reject: the frame's command list is replayed once per flush
	// chunk, so a command whose vertical extent misses [row, row+chunkRows)
	// must cost O(1) here. Without this, every 16-row chunk dispatched EVERY
	// command into Canvas (bind + primitive-level clipping) — ~6.3k dispatches
	// per frame for a 360-triangle scene, ~30ms/frame on esp32-s3. With it, a
	// triangle spanning ~40 rows is visited by the ~3 chunks it touches.
	// (Callers that replay many chunks should hoist commandRowExtent() out of
	// their chunk loop and skip before calling — this in-function reject is
	// the safety net for one-shot callers.)
	{
		const int chunkY1 = row + chunkRows - 1;
		int cmdY0 = 0;
		int cmdY1 = displayHeight - 1;
		const bool bounded = commandRowExtent(command, displayHeight, cmdY0, cmdY1);
		if (bounded && (cmdY1 < row || cmdY0 > chunkY1)) return;
	}
	if (command.type == Type::Clear) {
		const int pixelCount = regionWidth * chunkRows;
		if (command.color == 0) std::memset(buffer, 0, static_cast<std::size_t>(pixelCount) * sizeof(std::uint16_t));
		else std::fill_n(buffer, pixelCount, command.color);
		return;
	}
	if (command.type == Type::PaintRows) {
		paintCommandRows(buffer, regionWidth, regionX0, regionWidth, row, chunkRows, command);
		return;
	}

	canvas.setGlobalAlpha(command.alpha);
	const int ox = regionX0;
	const int oy = row;
	switch (command.type) {
	case Type::Clear:
	case Type::PaintRows:
		break;
	case Type::FillRectRgb565:
		if (!command.verticalRuns.empty()) {
             for (const auto &r : command.verticalRuns) {
                 if (r.y >= row + chunkRows || r.y + r.height <= row) continue;
                 canvas.fillRect(r.x - ox, r.y - oy, 1, r.height, command.color);
             }
             break;
         }
        // Present replay fills a fresh flush chunk from scratch, so Canvas::fillRect's
		// persistent-surface optimizations (per-pixel dst-compare to skip unchanged pixels +
		// run-based markDirty) are pure overhead here — every pixel is new and the present
		// already owns the dirty region. Opaque rects (the full-screen background + floor
		// band that cover most of every chunk) take the flat span fill; only translucent
		// rects need the per-pixel blend.
		if (command.alpha == 255)
			canvas.fillRectOpaque(command.x - ox, command.y - oy, command.w, command.h, command.color);
		else
			canvas.fillRect(command.x - ox, command.y - oy, command.w, command.h, command.color);
		break;
	case Type::StrokeRectRgb565:
		canvas.strokeRect(command.x - ox, command.y - oy, command.w, command.h, command.color);
		break;
	case Type::FillTriangleRgb565:
		// Same rationale as the opaque-rect branch above: replay chunks are
		// fresh, so skip the per-pixel dst-compare + markDirty bookkeeping.
		if (command.alpha == 255)
			canvas.fillTriangleOpaque(command.x0 - ox, command.y0 - oy,
			                          command.x1 - ox, command.y1 - oy,
			                          command.x2 - ox, command.y2 - oy,
			                          command.color);
		else
			canvas.fillTriangle(command.x0 - ox, command.y0 - oy,
			                    command.x1 - ox, command.y1 - oy,
			                    command.x2 - ox, command.y2 - oy,
			                    command.color);
		break;
	case Type::FillCircleRgb565:
		canvas.fillCircle(command.x - ox, command.y - oy, command.radius, command.color);
		break;
	case Type::StrokeCircleRgb565:
		canvas.strokeCircle(command.x - ox, command.y - oy, command.radius, command.color);
		break;
	case Type::FillCirclesRgb565: {
		if (bitmapSemantics) {
			const auto *circles = command.circleEntries();
			for (int i = 0; circles && i < command.circlesCount; ++i)
				canvas.fillCircle(int(circles[i].x) - ox, int(circles[i].y) - oy,
				    command.radius, circles[i].color);
			break;
		}
		// Hand the whole sorted batch to Canvas's optimized batch entrypoint.
		// It inlines fillCircleNoDirty's hot path and uses [chunkY0, chunkY1]
		// as a world-Y band to skip leading + break trailing in one loop.
		const int chunkY0 = row;
		const int chunkY1 = row + chunkRows - 1;
		canvas.fillCirclesRgb565WorldYSorted(command.circleEntries(),
		                                     command.circlesCount,
		                                     command.radius,
		                                     chunkY0, chunkY1, ox, oy);
		break;
	}
	case Type::FillTrianglesRgb565: {
		// Full-display opaque 3D batches retain their front-to-back occlusion
		// optimization. Bitmap canvas batches and translucent geometry replay
		// in producer order, rejecting triangles outside this strip first.
		const gea::framework::graphics::TriangleEntry *tris = command.trianglesBuffer.get();
		const int count = command.trianglesCount;
		if (!tris) break;
		if (command.alpha == 255 && !bitmapSemantics) {
			canvas.fillTrianglesOpaqueOccluded(tris, count, ox, oy);
		} else {
			// Retained canvas batches preserve producer order. Sparse numeric
			// geometry needs no coverage bitset; opaque spans avoid per-pixel
			// comparisons while sharing the public triangle edge definition.
			const int chunkY1 = row + chunkRows - 1;
			for (int i = 0; i < count; i++) {
				const auto &t = tris[i];
				if (t.rowY1 < row || t.rowY0 > chunkY1) continue;
				if (command.alpha == 255)
					canvas.fillTriangleOpaque(t.x0 - ox, t.y0 - oy, t.x1 - ox, t.y1 - oy,
					                         t.x2 - ox, t.y2 - oy, t.color);
				else
					canvas.fillTriangle(t.x0 - ox, t.y0 - oy, t.x1 - ox, t.y1 - oy,
					                    t.x2 - ox, t.y2 - oy, t.color);
			}
		}
		break;
	}
	case Type::DrawImage:
		canvas.drawImage(command.source(), command.srcWidth, command.srcHeight,
		                 command.x - ox, command.y - oy);
		break;
	case Type::DrawImageScaled:
		// A corner radius masks the destination box. All four equal to
		// min(w,h)/2 is a circle -- how an OPAQUE sprite gets a round mask with
		// no alpha plane at all, which is both smaller in flash and cheaper to
		// blit than carrying a mask channel.
		if (command.radius > 0) {
			canvas.drawImageRounded(command.source(), command.srcWidth, command.srcHeight,
			                        command.x - ox, command.y - oy, command.w, command.h,
			                        command.radius, command.radius, command.radius, command.radius);
			break;
		}
		// 1:1 "scaled" draws (integer-zoom map tiles) take the unscaled blit:
		// row memcpys instead of per-pixel nearest sampling (~2.5x faster).
		canvas.setImageTint(command.color, command.tint);
		if (command.w == command.srcWidth && command.h == command.srcHeight && command.tint == 0)
			canvas.drawImage(command.source(), command.srcWidth, command.srcHeight,
			                 command.x - ox, command.y - oy);
		else
			canvas.drawImage(command.source(), command.srcWidth, command.srcHeight,
			                 command.x - ox, command.y - oy, command.w, command.h, command.pixelDouble, command.bilinearBlocks);
		canvas.setImageTint(0, 0);
		break;
	case Type::DrawImageRotated90CW:
		canvas.drawImageRotated90CW(command.source(), command.srcWidth, command.srcHeight,
		                            command.x - ox, command.y - oy, command.w, command.h);
		break;
	case Type::DrawImageTiledX:
		canvas.drawImageTiledX(command.source(), command.srcWidth, command.srcHeight,
		                       command.x - ox, command.y - oy, command.w);
		break;
	case Type::FillText:
		if (command.fontFamilyId >= 0)
			canvas.drawTextFontFamily(command.text.c_str(), command.x - ox, command.y - oy, command.color,
			                          command.fontFamilyId, command.fontSizePx);
		else
			canvas.drawText(command.text.c_str(), command.x - ox, command.y - oy, command.color, command.scale);
		break;
	}
	(void)displayHeight;
}

inline void rasterFrameRows(gea::framework::graphics::pixel::native_t *buffer,
                            int regionX0,
                            int regionWidth,
                            int row,
                            int chunkRows,
                            int displayHeight,
                            const Frame &frame)
{
	if (!buffer || regionWidth <= 0 || chunkRows <= 0) return;
	gea::framework::graphics::Canvas canvas;
	canvas.bindPixels(buffer, regionWidth, chunkRows);
	for (const Command &command : frame.commands) {
		rasterCommandRows(canvas, buffer, regionX0, regionWidth, row, chunkRows, displayHeight, command, frame.bitmapSemantics);
	}
}

inline void rasterFrameRowsStrided(gea::framework::graphics::pixel::native_t *buffer,
                                   int stridePixels,
                                   int regionX0,
                                   int regionWidth,
                                   int row,
                                   int chunkRows,
                                   int displayHeight,
                                   const Frame &frame)
{
	if (!buffer || stridePixels < regionWidth || regionWidth <= 0 || chunkRows <= 0) return;
	gea::framework::graphics::Canvas canvas;
	canvas.bindPixels(buffer, regionWidth, chunkRows, stridePixels);
	for (const Command &command : frame.commands) {
		if (command.type == gea::platform::display::DisplayPresentCommandType::Clear) {
			for (int y = 0; y < chunkRows; ++y) {
				gea::framework::graphics::pixel::native_t *dst = buffer + static_cast<std::size_t>(y) * stridePixels;
				if (command.color == 0) {
					std::memset(dst, 0, static_cast<std::size_t>(regionWidth) * sizeof(gea::framework::graphics::pixel::native_t));
				} else {
					std::fill_n(dst, regionWidth, command.color);
				}
			}
			continue;
		}
		if (command.type == gea::platform::display::DisplayPresentCommandType::PaintRows) {
			paintCommandRows(buffer, stridePixels, regionX0, regionWidth, row, chunkRows, command);
			continue;
		}
		rasterCommandRows(canvas, buffer, regionX0, regionWidth, row, chunkRows, displayHeight, command, frame.bitmapSemantics);
	}
}

#if GEA_EMBEDDED_PIXEL_FORMAT == GEA_PIXEL_RGB565
// A native, opaque, full-screen source can paint into successive panel
// transfer buffers. The caller owns its state until synchronous replay ends.
struct ColumnSource {
	using Paint = void (*)(std::uint16_t *, int x, int width);
	const std::uint16_t *image = nullptr;
	Paint paint = nullptr;

	bool matches(const Frame &frame, int width, int height) const
	{
		if (!paint || !image || frame.commands.empty()) return false;
		const auto &base = frame.commands.front();
		return base.type == gea::platform::display::DisplayPresentCommandType::DrawImage &&
		       base.pixels == image && !base.alphaPixels && base.alpha == 255 &&
		       !base.x && !base.y && base.srcWidth == width && base.srcHeight == height;
	}

	void raster(Frame &frame, std::uint16_t *dst, int x, int width, int height) const
	{
		paint(dst, x, width);
		gea::framework::graphics::Canvas canvas;
		canvas.bindPixels(dst, width, height);
		for (std::size_t i = 1; i < frame.commands.size(); ++i) {
			auto &cmd = frame.commands[i];
			if (cmd.type == gea::platform::display::DisplayPresentCommandType::FillText) {
				// Column replay starts at x=0. Text otherwise leaves x0/x1 unused.
				if (x == 0) {
					int left, right;
					if (canvas.measureTextInkX(cmd.text.c_str(), cmd.fontFamilyId, cmd.fontSizePx, left, right)) {
						cmd.x0 = cmd.x + left;
						cmd.x1 = cmd.x + right;
					} else {
						cmd.x0 = 0;
						cmd.x1 = INT32_MAX;
					}
				}
				if (cmd.x1 <= x || cmd.x0 >= x + width) continue;
			}
			rasterCommandRows(canvas, dst, x, width, 0, height, height, cmd, frame.bitmapSemantics);
		}
	}
};
#endif

}  // namespace gea::framework::display_present
