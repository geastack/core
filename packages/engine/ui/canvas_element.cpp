// SPDX-License-Identifier: Apache-2.0
#include "canvas_element.h"

#include "display.h"
#include "display_present.h"
#include "internal.h"
#include "memory.h"
#include "pixel.h"
#include "tree_internal.h"

#include <graphics/font.h>
#include <image.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <new>
#if defined(ESP_PLATFORM)
extern "C" bool gea_display_vertical_runs() __attribute__((weak));
// Async-present displays fill each draw buffer with the frame's backdrop off the
// app's thread (targets/esp32/display.cpp); absent elsewhere.
extern "C" bool gea_display_backdrop(int imageId, const std::uint16_t *pixels, int width, int height, int dx, int dy)
	__attribute__((weak));
extern "C" bool gea_display_backdrop_overlay(int index, int x, int y, int w, int h, std::uint16_t color, int alpha)
	__attribute__((weak));
extern "C" bool gea_display_backdrop_prefix_end(int matched) __attribute__((weak));
#endif

namespace {
// The frame's backdrop prefix: the opaque full-panel image, then any
// translucent full-colour rectangles drawn before anything else (a dusk tint,
// a glass band). The display can hand the frame a draw buffer that already
// holds the image with those rectangles blended in; the rectangles it holds
// are skipped here. The prefix ends at the first other draw: if the buffer
// held more rectangles than the frame asked for, the image is blitted again
// and the skipped rectangles drawn, which is exact because nothing else has
// been drawn yet.
struct BackdropPrefix {
	struct Rect { int x, y, w, h; gea::framework::graphics::pixel::native_t color; std::uint8_t alpha; };
	static constexpr int kMaxOverlays = 4;
	bool active = false;
	bool imageInBuffer = false;
	bool inOverlay = false;  // an overlay candidate is drawing: do not end the prefix
	int count = 0;           // overlays seen
	int skipped = 0;         // leading overlays found in the buffer
	Rect rects[kMaxOverlays];
	gea::framework::graphics::Canvas *surface = nullptr;
	const gea::framework::graphics::pixel::native_t *pixels = nullptr;
	int srcW = 0, srcH = 0, dx = 0, dy = 0;
};
BackdropPrefix gBackdropPrefix;

// The clips an app pushed (pushClip), innermost last, with the surface each
// went on. A file-local stack rather than a context field: the context state's
// layout is part of the app ABI.
constexpr int kMaxAppClips = 16;
gea::framework::graphics::Canvas *gAppClips[kMaxAppClips] = {};
int gAppClipDepth = 0;

// Per canvas: the outermost clips pushed since the tree last took them, and
// whether anything was drawn outside a clip (then they are not its damage).
struct ClipDamage {
	int nodeId = 0;
	int count = 0;
	bool unclipped = false;
	bool occupied = false; // Keep external BSS zero-initialized even when node 0 is valid.
	int boxes[gea::embedded::ui::CanvasRenderingContext2D::kClipDamageBoxes][4] = {};
};
constexpr int kClipDamageCanvases = 4;
GEA_EXT_BSS ClipDamage gClipDamage[kClipDamageCanvases];

ClipDamage *clipDamageFor(int nodeId, bool create)
{
	ClipDamage *free = nullptr;
	for (auto &entry : gClipDamage) {
		if (entry.occupied && entry.nodeId == nodeId) return &entry;
		if (!free && !entry.occupied) free = &entry;
	}
	if (!create || !free) return nullptr;
	*free = ClipDamage{};
	free->nodeId = nodeId;
	free->occupied = true;
	return free;
}

[[maybe_unused]] void noteClipDamage(int nodeId, int x, int y, int w, int h)
{
	ClipDamage *entry = clipDamageFor(nodeId, true);
	if (!entry || w <= 0 || h <= 0) return;
	const int x1 = x + w - 1;
	const int y1 = y + h - 1;
	constexpr int kMax = gea::embedded::ui::CanvasRenderingContext2D::kClipDamageBoxes;
	if (entry->count < kMax) {
		int *box = entry->boxes[entry->count++];
		box[0] = x; box[1] = y; box[2] = x1; box[3] = y1;
		return;
	}
	int *box = entry->boxes[kMax - 1];
	box[0] = std::min(box[0], x); box[1] = std::min(box[1], y);
	box[2] = std::max(box[2], x1); box[3] = std::max(box[3], y1);
}

// The background copy of storeBackground / restoreBackground: one canvas's
// pixels, full size. File-local (the context's state layout is app ABI).
struct BackgroundCopy {
	int nodeId = -1;
	int width = 0;
	int height = 0;
	gea::framework::graphics::pixel::native_t *pixels = nullptr;
};
BackgroundCopy gBackground;

[[maybe_unused]] void freeBackground()
{
	delete[] gBackground.pixels;
	gBackground = BackgroundCopy{};
}

[[maybe_unused]] gea::framework::graphics::pixel::native_t *backgroundFor(int nodeId, int width, int height)
{
	if (gBackground.pixels && gBackground.nodeId == nodeId && gBackground.width == width && gBackground.height == height)
		return gBackground.pixels;
	freeBackground();
	auto *pixels = new (std::nothrow) gea::framework::graphics::pixel::native_t[static_cast<std::size_t>(width) * static_cast<std::size_t>(height)];
	if (!pixels) return nullptr;
	gBackground = BackgroundCopy{nodeId, width, height, pixels};
	return pixels;
}

// Copies the rows of [x, x+w) x [y, y+h) inside the surface's clip between
// the surface and the background copy.
[[maybe_unused]] bool copyBackground(gea::framework::graphics::Canvas &surface, gea::framework::graphics::pixel::native_t *copy,
                                     int x, int y, int w, int h, bool restore, int *dx0, int *dy0, int *dx1, int *dy1)
{
	using Pixel = gea::framework::graphics::pixel::native_t;
	const int width = surface.width();
	const std::uint8_t alpha = surface.globalAlpha();
	surface.setGlobalAlpha(255);  // directRow hands out rows only at full alpha
	bool any = false;
	const int rowEnd = std::min(surface.height(), y + h);
	for (int row = std::max(0, y); row < rowEnd; ++row) {
		int cx0 = 0, cx1 = -1;
		Pixel *line = surface.directRow(row, &cx0, &cx1);
		if (!line) continue;
		const int a = std::max(cx0, x);
		const int b = std::min(cx1, x + w - 1);
		if (a > b) continue;
		Pixel *stored = copy + static_cast<std::size_t>(row) * static_cast<std::size_t>(width);
		const std::size_t bytes = static_cast<std::size_t>(b - a + 1) * sizeof(Pixel);
		if (restore) std::memcpy(line + a, stored + a, bytes);
		else std::memcpy(stored + a, line + a, bytes);
		if (!any) {
			*dx0 = a; *dx1 = b; *dy0 = row;
			any = true;
		}
		*dx0 = std::min(*dx0, a);
		*dx1 = std::max(*dx1, b);
		*dy1 = row;
	}
	surface.setGlobalAlpha(alpha);
	return any;
}

[[maybe_unused]] bool appClipActive(const gea::framework::graphics::Canvas *surface)
{
	for (int i = 0; i < gAppClipDepth; i++)
		if (gAppClips[i] == surface) return true;
	return false;
}

// Pops every app clip still pushed on `surface` (flush: the engine composites
// over the same canvas and must not inherit them).
[[maybe_unused]] void dropAppClips(gea::framework::graphics::Canvas *surface)
{
	int kept = 0;
	for (int i = 0; i < gAppClipDepth; i++) {
		if (gAppClips[i] == surface) surface->popClip();
		else gAppClips[kept++] = gAppClips[i];
	}
	gAppClipDepth = kept;
}

// From here on the draw buffer must hold exactly the rectangles skipped so far.
void settleBackdropBuffer()
{
	BackdropPrefix &prefix = gBackdropPrefix;
	if (!prefix.imageInBuffer) return;
	prefix.imageInBuffer = false;
#if defined(ESP_PLATFORM)
	if (!gea_display_backdrop_prefix_end || gea_display_backdrop_prefix_end(prefix.skipped)) return;
	// The buffer held rectangles this frame did not draw: start it over.
	auto &surface = *prefix.surface;
	const std::uint8_t alpha = surface.globalAlpha();
	surface.setGlobalAlpha(255);
	surface.drawImage(prefix.pixels, nullptr, prefix.srcW, prefix.srcH, prefix.dx, prefix.dy);
	for (int i = 0; i < prefix.skipped; i++) {
		const BackdropPrefix::Rect &r = prefix.rects[i];
		surface.setGlobalAlpha(r.alpha);
		surface.fillRect(r.x, r.y, r.w, r.h, r.color);
	}
	surface.setGlobalAlpha(alpha);
#endif
}

void endBackdropPrefix()
{
	BackdropPrefix &prefix = gBackdropPrefix;
	if (!prefix.active || prefix.inOverlay) return;
	settleBackdropBuffer();
	prefix.active = false;
}
}  // namespace

// 0: not part of the prefix (it ends here); 1: part of it, draw it; 2: part
// of it and already in the buffer, skip it.
static int backdropOverlay(int x, int y, int w, int h,
                           gea::framework::graphics::pixel::native_t color, std::uint8_t alpha)
{
	BackdropPrefix &prefix = gBackdropPrefix;
#if defined(ESP_PLATFORM) && !GEA_PIXEL_FORMAT_IS_8888 && !GEA_PIXEL_FORMAT_IS_GRAY
	if (!prefix.active || !gea_display_backdrop_overlay || alpha == 0 || alpha == 255 || w <= 0 || h <= 0 ||
	    prefix.count >= BackdropPrefix::kMaxOverlays)
		return 0;
	int cx0, cy0, cx1, cy1;
	prefix.surface->currentClip(&cx0, &cy0, &cx1, &cy1);
	if (cx0 > 0 || cy0 > 0 || cx1 < prefix.surface->width() - 1 || cy1 < prefix.surface->height() - 1) return 0;
	const int index = prefix.count++;
	prefix.rects[index] = BackdropPrefix::Rect{x, y, w, h, color, alpha};
	const bool held = gea_display_backdrop_overlay(index, x, y, w, h, color, alpha);
	if (held && prefix.imageInBuffer && prefix.skipped == index) {
		prefix.skipped++;
		return 2;
	}
	settleBackdropBuffer();
	return 1;
#else
	(void)prefix; (void)x; (void)y; (void)w; (void)h; (void)color; (void)alpha;
	return 0;
#endif
}
#include <cstdlib>
#include <unordered_map>
#include <utility>
#include <vector>

#include "gea_perf_config.h"  // GEA_EMBEDDED_CANVAS_PERF_DETAIL (+ GEA_EMBEDDED_PERF master)

namespace gea::embedded::ui {

namespace {

// One state per canvas node: every context for a node is a handle onto it.
// Contexts are made and used on the frame task only.
std::unordered_map<int, std::shared_ptr<CanvasContextState>> &contextStates()
{
	static std::unordered_map<int, std::shared_ptr<CanvasContextState>> states;
	return states;
}

} // namespace

std::shared_ptr<CanvasContextState> CanvasRenderingContext2D::stateFor(int nodeId)
{
	// -1 is the direct-canvas display context (and an unattached default one).
	auto &slot = contextStates()[nodeId < 0 ? -1 : nodeId];
	if (!slot)
	{
		static std::uint32_t nextIdentity = 0;
		slot = std::make_shared<CanvasContextState>();
		slot->identity_ = ++nextIdentity;
	}
	return slot;
}

void CanvasRenderingContext2D::releaseState(int nodeId) { contextStates().erase(nodeId); }

// An unmounting app's canvases are gone; their states are freed with the map's
// buckets, which would otherwise stay in internal RAM, in the middle of the
// block the next app allocates its large buffers from.
void CanvasRenderingContext2D::releaseAllStates() { std::unordered_map<int, std::shared_ptr<CanvasContextState>>().swap(contextStates()); }

namespace
{

bool retainedCanvasStyleEligible(const Node &node)
{
#if GEA_PIXEL_STORAGE_PACKED
	return false;
#else
	const auto *nodes = Tree::instance().nodes();
	const int count = Tree::instance().nodeCount();
	int id = static_cast<int>(&node - nodes);
	for (int depth = 0; id >= 0 && id < count && depth < kMaxNodes; ++depth)
	{
		const auto &ancestor = nodes[id];
		const auto &style = ancestor.computedStyle();
		const auto &rare = rstyle(style);
		if (style.opacity != 255 || style.mask_right_fade_width || rare.filter_present ||
			rare.filter_blur_radius || rare.transform_present || rare.rotate_present ||
			rare.translate_present || rare.scale_present || rare.perspective || rare.box_shadow_alpha)
			return false;
		for (int radius : style.border_radius)
			if (radius != 0)
				return false;
		id = ancestor.parent;
	}
	if (id >= 0)
		return false;
	const auto &style = node.computedStyle();
	for (int radius : style.border_radius)
		if (radius != 0)
			return false;
	return true;
#endif
}

} // namespace

bool CanvasRenderingContext2D::hasRetainedCanvas(int nodeId)
{
	const auto found = contextStates().find(nodeId);
	return found != contextStates().end() && found->second->retainedFrame_ != nullptr;
}

bool CanvasRenderingContext2D::retainedCanvasDamage(int nodeId, int &x0, int &y0, int &x1, int &y1)
{
	const auto found = contextStates().find(nodeId);
	if (found == contextStates().end() || !found->second->retainedFrame_)
		return false;
	const auto &state = *found->second;
	const auto &node = Tree::instance().node(nodeId);
	if (!retainedCanvasStyleEligible(node) || node.layout.width != state.retainedWidth_ ||
		node.layout.height != state.retainedHeight_ || state.retainedDamageX0_ > state.retainedDamageX1_ ||
		state.retainedDamageY0_ > state.retainedDamageY1_)
		return false;
	x0 = state.retainedDamageX0_;
	y0 = state.retainedDamageY0_;
	x1 = state.retainedDamageX1_;
	y1 = state.retainedDamageY1_;
	return true;
}

void CanvasRenderingContext2D::clearRetainedCanvasDamage()
{
	// Document refresh consumes display damage. Snapshot replay never calls this.
	for (auto &[id, state] : contextStates())
	{
		state->retainedDamageX1_ = state->retainedDamageY1_ = -1;
		state->retainedBatchChanged_ = false;
	}
}

void CanvasRenderingContext2D::materializeRetainedCanvas(int nodeId)
{
	const auto found = contextStates().find(nodeId);
	if (found == contextStates().end() || !found->second->retainedFrame_)
		return;
	auto &state = *found->second;
	auto frame = std::move(state.retainedFrame_);
	// Clear the retained marker before ensureCanvas: its allocation hook calls
	// this method too. Preserve the intrinsic size before any resize allocates.
	auto *surface = Tree::instance().ensureCanvas(nodeId, state.retainedWidth_, state.retainedHeight_);
	if (surface && surface->pixels())
	{
		gea::framework::display_present::rasterFrameRowsStrided(
			surface->pixels(), surface->strideBytes() / sizeof(gea::framework::graphics::pixel::native_t), 0,
			state.retainedWidth_, 0, state.retainedHeight_, state.retainedHeight_, *frame);
		surface->markDirty(0, 0, state.retainedWidth_ - 1, state.retainedHeight_ - 1);
		Tree::instance().markNodeDisplayCommandsDirty(nodeId);
		state.retainedDamageX1_ = state.retainedDamageY1_ = -1;
	}
	else
	{
		state.retainedFrame_ = std::move(frame);
	}
}

bool CanvasRenderingContext2D::replayRetainedCanvas(int nodeId, std::uint32_t identity, int x, int y,
													int width, int height)
{
	auto *destination = gea::platform::display::Display::canvas();
	if (!destination || !destination->pixels())
		return false;
	const auto found = contextStates().find(nodeId);
	if (found == contextStates().end() || found->second->identity_ != identity)
		return false;
	const auto &node = Tree::instance().node(nodeId);
	if (found->second->retainedFrame_ &&
		(!retainedCanvasStyleEligible(node) || node.layout.width != found->second->retainedWidth_ ||
		 node.layout.height != found->second->retainedHeight_))
		materializeRetainedCanvas(nodeId);
	if (destination->scrollRegionH() > 0)
		materializeRetainedCanvas(nodeId);
#if GEA_EMBEDDED_DISPLAY_ROTATE_LANDSCAPE
	if (destination->isLandscapeRotated())
		materializeRetainedCanvas(nodeId);
#endif
	const auto &state = *found->second;
	if (!state.retainedFrame_)
	{
		const auto *surface = Tree::instance().canvas(nodeId);
		if (!surface || !surface->pixels())
			return false;
		gea::platform::display::Display::blitImage(surface->pixels(), nullptr, surface->width(),
												   surface->height(), x, y);
		return true;
	}
	// Stage canvases retain logical screen coordinates even when their pixel
	// pointer is biased into a small DMA strip. Intersect before taking a view.
	int x0, y0, x1, y1;
	gea::platform::display::Display::clip(&x0, &y0, &x1, &y1);
	x0 = std::max({x0, x, 0});
	y0 = std::max({y0, y, 0});
	x1 = std::min({x1, x + width - 1, destination->width() - 1});
	y1 = std::min({y1, y + height - 1, destination->height() - 1});
	if (x0 > x1 || y0 > y1)
		return true;
	const int stride = destination->strideBytes() / sizeof(gea::framework::graphics::pixel::native_t);
	auto *pixels = destination->pixels() + static_cast<std::size_t>(y0) * stride + x0;
	gea::framework::display_present::rasterFrameRowsStrided(pixels, stride, x0 - x, x1 - x0 + 1, y0 - y,
															y1 - y0 + 1, state.retainedHeight_,
															*state.retainedFrame_);
	destination->markDirty(x0, y0, x1, y1);
	return true;
}

namespace
{

CanvasPerfStats gCanvasPerfStats;

// NEVER-RESET totals (the window stats above reset per perf interval).
int gTotalBeginBatch = 0;
int gTotalEndBatch = 0;
int gTotalFillRect = 0;
int gTotalDrawImage = 0;
int gTotalDrawImageNullPixels = 0;
int gTotalPresentBatchOk = 0;

// Canvas-2D imperative colours arrive already in this board's native pixel
// (geatsc folds literals via nativeFromRgba8888 at build time; runtime values go
// through geaCanvasValueNative / parseCanvasColor). So these are identity
// pass-throughs now, kept as named seams for the geatsc-emitted call sites.
gea::framework::graphics::pixel::native_t canvasRgb565(gea::framework::graphics::pixel::native_t color)
{
	return color;
}

std::int64_t nowUs()
{
#if GEA_EMBEDDED_CANVAS_PERF_DETAIL
	const auto now = std::chrono::steady_clock::now().time_since_epoch();
	return std::chrono::duration_cast<std::chrono::microseconds>(now).count();
#else
	return 0;
#endif
}

int clampColorChannel(int value)
{
	if (value < 0) return 0;
	if (value > 255) return 255;
	return value;
}

gea::framework::graphics::pixel::native_t parseCanvasColor(const std::string &value)
{
	const char *cursor = value.c_str();
	auto skipSpace = [&]() {
		while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') cursor++;
	};
	auto readCssNumber = [&](int &out) -> bool {
		skipSpace();
		char *end = nullptr;
		long parsed = std::strtol(cursor, &end, 10);
		if (end == cursor) return false;
		cursor = end;
		if (*cursor == '.') {
			cursor++;
			while (*cursor >= '0' && *cursor <= '9') cursor++;
		}
		skipSpace();
		out = static_cast<int>(parsed);
		return true;
	};
	auto consume = [&](char expected) -> bool {
		skipSpace();
		if (*cursor != expected) return false;
		cursor++;
		return true;
	};

	int r = 0, g = 0, b = 0;
	if (value.rfind("rgb(", 0) == 0) {
		cursor += 4;
		// Avoid three libc conversions for plain decimal RGB channels.
		auto channel = [&](int &out, char terminator) {
			if (*cursor < '0' || *cursor > '9') return false;
			out = *cursor++ - '0';
			for (int i = 0; i < 2 && *cursor >= '0' && *cursor <= '9'; ++i)
				out = out * 10 + (*cursor++ - '0');
			if (*cursor != terminator) return false;
			++cursor;
			return true;
		};
		if (channel(r, ',') && channel(g, ',') && channel(b, ')'))
			return gea::framework::graphics::pixel::nativeColor(
			    clampColorChannel(r), clampColorChannel(g), clampColorChannel(b));
		cursor = value.c_str() + 4;
		if (readCssNumber(r) && consume(',') && readCssNumber(g) && consume(',') &&
		    readCssNumber(b) && consume(')')) {
			return gea::framework::graphics::pixel::nativeColor(
			    clampColorChannel(r),
			    clampColorChannel(g),
			    clampColorChannel(b));
		}
	}
	if (std::sscanf(value.c_str(), "rgb(%d,%d,%d)", &r, &g, &b) == 3 ||
	    std::sscanf(value.c_str(), "rgb(%d, %d, %d)", &r, &g, &b) == 3) {
		return gea::framework::graphics::pixel::nativeColor(
		    clampColorChannel(r),
		    clampColorChannel(g),
		    clampColorChannel(b));
	}
	if (value.size() == 7 && value[0] == '#') {
		char *end = nullptr;
		const long rgb = std::strtol(value.c_str() + 1, &end, 16);
		if (end && *end == '\0') {
			return gea::framework::graphics::pixel::nativeColor(
			    static_cast<int>((rgb >> 16) & 0xff),
			    static_cast<int>((rgb >> 8) & 0xff),
			    static_cast<int>(rgb & 0xff));
		}
	}
	return gea::framework::graphics::pixel::nativeColor(255, 255, 255);
}

int rounded(double value)
{
	if (!std::isfinite(value)) return 0;
	return static_cast<int>(value + (value >= 0 ? 0.5 : -0.5));
}

std::uint8_t alphaFromUnit(double value)
{
	if (!std::isfinite(value)) return 255;
	if (value < 0.0) value = 0.0;
	if (value > 1.0) value = 1.0;
	return static_cast<std::uint8_t>(value * 255.0 + 0.5);
}

// Pixel size from a CSS font shorthand ("16px Inter") — 0 when absent.
// The common integer CSS size needs no floating point conversion.
int leadingFontPixels(const char *s)
{
	int size = 0;
	while (*s >= '0' && *s <= '9' && size < 10000)
		size = size * 10 + (*s++ - '0');
	return s[0] == 'p' && s[1] == 'x' ? size : 0;
}

int fontPxFromCss(const std::string &font)
{
	const char *cursor = font.c_str();
	while (*cursor) {
		char *end = nullptr;
		const double parsed = std::strtod(cursor, &end);
		if (end != cursor && parsed > 0.0) {
			while (*end == ' ' || *end == '\t') end++;
			if (end[0] == 'p' && end[1] == 'x') return static_cast<int>(parsed + 0.5);
			cursor = end;
			continue;
		}
		cursor++;
	}
	return 0;
}

// First family name after the size in a CSS font shorthand; empty when none.
std::string fontFamilyFromCss(const std::string &font)
{
	const std::size_t px = font.find("px");
	std::size_t start = px == std::string::npos ? 0 : px + 2;
	while (start < font.size() && (font[start] == ' ' || font[start] == '"' || font[start] == '\'')) start++;
	std::size_t end = start;
	while (end < font.size() && font[end] != ',' && font[end] != '"' && font[end] != '\'') end++;
	while (end > start && font[end - 1] == ' ') end--;
	return font.substr(start, end - start);
}

float fontScaleFromCss(const std::string &font)
{
	const char *cursor = font.c_str();
	while (*cursor) {
		char *end = nullptr;
		const double parsed = std::strtod(cursor, &end);
		if (end != cursor && parsed > 0.0) {
			while (*end == ' ' || *end == '\t') end++;
			if (end[0] == 'p' && end[1] == 'x') return static_cast<float>(parsed / 16.0);
			cursor = end;
			continue;
		}
		cursor++;
	}
	return 1.0f;
}

} // namespace

void canvasPerfStatsReset()
{
	gCanvasPerfStats = {};
}

CanvasPerfStats canvasPerfStatsRead()
{
#if GEA_EMBEDDED_CANVAS_PERF_DETAIL
	return gCanvasPerfStats;
#else
	// Perf off: nothing observes gCanvasPerfStats, so the per-op `…Calls++` writes
	// in the hot draw path (fillCircle ×1000/frame, etc.) become dead stores to a
	// never-read, internal-linkage static and are dead-store-eliminated — no
	// counter machinery survives. (The timing reads were already compiled out:
	// the file-local nowUs() returns 0 when GEA_EMBEDDED_CANVAS_PERF_DETAIL is 0.)
	return {};
#endif
}

void canvasTotalsRead(int *begin, int *end, int *fillRect, int *drawImage, int *nullPixels, int *presentOk)
{
	*begin = gTotalBeginBatch;
	*end = gTotalEndBatch;
	*fillRect = gTotalFillRect;
	*drawImage = gTotalDrawImage;
	*nullPixels = gTotalDrawImageNullPixels;
	*presentOk = gTotalPresentBatchOk;
}

CanvasPresentCommand &CanvasRenderingContext2D::appendPresentCommand(CanvasPresentCommandType type)
{
	if (state_->presentCommandCount_ < state_->presentCommands_.size()) {
		CanvasPresentCommand &command = state_->presentCommands_[state_->presentCommandCount_++];
		command.type = type;
		return command;
	}
	state_->presentCommands_.emplace_back();
	state_->presentCommandCount_ = state_->presentCommands_.size();
	CanvasPresentCommand &command = state_->presentCommands_.back();
	command.type = type;
	return command;
}

void CanvasRenderingContext2D::resetPresentCommands()
{
	for (std::size_t i = 0; i < state_->presentCommandCount_; ++i)
		state_->presentCommands_[i].imageReference = gea::framework::graphics::ImageReference{};
	state_->presentCommandCount_ = 0;
}

#if defined(GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT) && GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT

CanvasElement CanvasElement::create()
{
	return CanvasElement(-1);
}

CanvasRenderingContext2D CanvasElement::getContext2D() const
{
	return CanvasRenderingContext2D(-1);
}

gea::framework::graphics::Canvas *CanvasRenderingContext2D::canvas()
{
	return gea::platform::display::Display::canvas();
}

gea::framework::graphics::Canvas *CanvasRenderingContext2D::drawingCanvas()
{
	return canvas();
}

bool CanvasRenderingContext2D::recordingPresentBatch() const
{
	return state_->presentRecording_ && state_->batchDepth_ > 0;
}

void CanvasRenderingContext2D::appendPresentClear(gea::framework::graphics::pixel::native_t color)
{
	resetPresentCommands();
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::Clear);
	command.clearColor = color;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentFillRect(int x, int y, int w, int h, gea::framework::graphics::pixel::native_t color)
{
	if (w <= 0 || h <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillRectRgb565);
	command.x = x;
	command.y = y;
	command.w = w;
	command.h = h;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentStrokeRect(int x, int y, int w, int h, gea::framework::graphics::pixel::native_t color)
{
	if (w <= 0 || h <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::StrokeRectRgb565);
	command.x = x;
	command.y = y;
	command.w = w;
	command.h = h;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentFillTriangle(int x0,
                                                         int y0,
                                                         int x1,
                                                         int y1,
                                                         int x2,
                                                         int y2,
                                                         gea::framework::graphics::pixel::native_t color)
{
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillTriangleRgb565);
	command.x0 = x0;
	command.y0 = y0;
	command.x1 = x1;
	command.y1 = y1;
	command.x2 = x2;
	command.y2 = y2;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentFillCircle(int x, int y, int radius, gea::framework::graphics::pixel::native_t color)
{
	if (radius <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCircleRgb565);
	command.x = x;
	command.y = y;
	command.radius = radius;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentStrokeCircle(int x, int y, int radius, gea::framework::graphics::pixel::native_t color)
{
	if (radius <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::StrokeCircleRgb565);
	command.x = x;
	command.y = y;
	command.radius = radius;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

// Pointer + count forms: no temporary vector, and only the live `count`
// elements are copied into the recorded command (which reuses its capacity
// across frames, so this is a memcpy into an already-sized buffer).
void CanvasRenderingContext2D::appendPresentCircles(const std::uint16_t *xs,
                                                    const std::uint16_t *ys,
                                                    int radius,
                                                    const gea::framework::graphics::pixel::native_t *colors,
                                                    int count)
{
	if (radius <= 0 || count <= 0 || !xs || !ys || !colors) return;
	const std::size_t limit = static_cast<std::size_t>(count);
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.alpha = state_->globalAlpha_;
	command.xs.assign(xs, xs + limit);
	command.ys.assign(ys, ys + limit);
	command.colors.assign(colors, colors + limit);
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentCircles(const std::uint16_t *xs,
                                                    const std::uint16_t *ys,
                                                    int radius,
                                                    const gea::framework::graphics::pixel::NativeColor *colors,
                                                    int count)
{
	if (radius <= 0 || count <= 0 || !xs || !ys || !colors) return;
	const std::size_t limit = static_cast<std::size_t>(count);
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.alpha = state_->globalAlpha_;
	command.xs.assign(xs, xs + limit);
	command.ys.assign(ys, ys + limit);
	command.colors.resize(limit);
	for (std::size_t i = 0; i < limit; ++i) command.colors[i] = colors[i].value;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentCircles(const std::vector<std::uint16_t> &xs,
                                                    const std::vector<std::uint16_t> &ys,
                                                    int radius,
                                                    const std::vector<gea::framework::graphics::pixel::native_t> &colors,
                                                    int count)
{
	if (radius <= 0) return;
	std::size_t limit = xs.size() < ys.size() ? xs.size() : ys.size();
	if (colors.size() < limit) limit = colors.size();
	if (count >= 0 && static_cast<std::size_t>(count) < limit) limit = static_cast<std::size_t>(count);
	if (limit == 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.alpha = state_->globalAlpha_;
	command.xs.assign(xs.begin(), xs.begin() + static_cast<std::ptrdiff_t>(limit));
	command.ys.assign(ys.begin(), ys.begin() + static_cast<std::ptrdiff_t>(limit));
	command.colors.assign(colors.begin(), colors.begin() + static_cast<std::ptrdiff_t>(limit));
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentCircles(const std::vector<std::uint16_t> &xs,
                                                    const std::vector<std::uint16_t> &ys,
                                                    int radius,
                                                    const std::vector<gea::framework::graphics::pixel::NativeColor> &colors,
                                                    int count)
{
	if (radius <= 0) return;
	std::size_t limit = xs.size() < ys.size() ? xs.size() : ys.size();
	if (colors.size() < limit) limit = colors.size();
	if (count >= 0 && static_cast<std::size_t>(count) < limit) limit = static_cast<std::size_t>(count);
	if (limit == 0) return;

	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.xs.assign(xs.begin(), xs.begin() + static_cast<std::ptrdiff_t>(limit));
	command.ys.assign(ys.begin(), ys.begin() + static_cast<std::ptrdiff_t>(limit));
	command.colors.resize(limit);
	for (std::size_t i = 0; i < limit; ++i) command.colors[i] = colors[i].value;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentCirclesUniform(const std::vector<std::uint16_t> &xs,
                                                           const std::vector<std::uint16_t> &ys,
                                                           int radius,
                                                           gea::framework::graphics::pixel::native_t color)
{
	const int capped = static_cast<int>(std::min(xs.size(), ys.size()));
	if (capped <= 0 || radius <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.alpha = state_->globalAlpha_;
	command.xs.assign(xs.begin(), xs.begin() + capped);
	command.ys.assign(ys.begin(), ys.begin() + capped);
	command.colors.assign(static_cast<std::size_t>(capped), canvasRgb565(color));
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentTriangles(const CanvasNumericArrayView &x0s,
                                                      const CanvasNumericArrayView &y0s,
                                                      const CanvasNumericArrayView &x1s,
                                                      const CanvasNumericArrayView &y1s,
                                                      const CanvasNumericArrayView &x2s,
                                                      const CanvasNumericArrayView &y2s,
                                                      const CanvasNumericArrayView &colors,
                                                      const CanvasNumericArrayView &order,
                                                      int count)
{
	const std::size_t sourceSize = std::min({x0s.size(), y0s.size(), x1s.size(), y1s.size(), x2s.size(), y2s.size(), colors.size()});
	std::size_t limit = std::min(sourceSize, order.size());
	if (count >= 0) limit = std::min(limit, static_cast<std::size_t>(count));
	if (limit == 0) return;
	using gea::framework::graphics::TriangleEntry;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillTrianglesRgb565);
	command.alpha = state_->globalAlpha_;
	command.triangles.resize(limit);
	TriangleEntry *dst = command.triangles.data();
	for (std::size_t i = 0; i < limit; i++) {
		const std::int64_t rawIndex = order.truncated(i);
		const std::size_t o = rawIndex >= 0 && static_cast<std::size_t>(rawIndex) < sourceSize
			? static_cast<std::size_t>(rawIndex)
			: 0;
		TriangleEntry &t = dst[i];
		t.x0 = static_cast<std::int16_t>(x0s[o]);
		t.y0 = static_cast<std::int16_t>(y0s[o]);
		t.x1 = static_cast<std::int16_t>(x1s[o]);
		t.y1 = static_cast<std::int16_t>(y1s[o]);
		t.x2 = static_cast<std::int16_t>(x2s[o]);
		t.y2 = static_cast<std::int16_t>(y2s[o]);
		t.color = gea::framework::graphics::pixel::nativeFromRrggbbaa(colors.truncated(o));
		const std::int16_t lo01 = t.y0 < t.y1 ? t.y0 : t.y1;
		const std::int16_t hi01 = t.y0 > t.y1 ? t.y0 : t.y1;
		t.rowY0 = lo01 < t.y2 ? lo01 : t.y2;
		t.rowY1 = hi01 > t.y2 ? hi01 : t.y2;
	}
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentDrawImage(const gea::framework::graphics::pixel::native_t *pixels,
                                                      const std::uint8_t *alphaPixels,
                                                      int srcWidth,
                                                      int srcHeight,
                                                      int x,
                                                      int y, int imageId)
{
	if (!pixels || srcWidth <= 0 || srcHeight <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::DrawImage);
	command.imageReference = gea::framework::graphics::ImageReference(
		gea::framework::graphics::ImageStore::instance().idForPixels(pixels, imageId));
	command.pixels = pixels;
	command.alphaPixels = alphaPixels;
	command.srcWidth = srcWidth;
	command.srcHeight = srcHeight;
	command.x = x;
	command.y = y;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentDrawImageScaled(int imageId, const gea::framework::graphics::pixel::native_t *pixels,
                                                            const std::uint8_t *alphaPixels,
                                                            int srcWidth,
                                                            int srcHeight,
                                                            int x,
                                                            int y,
                                                            int w,
                                                            int h,
                                                            int radius)
{
	if (!pixels || srcWidth <= 0 || srcHeight <= 0 || w <= 0 || h <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::DrawImageScaled);
	command.imageReference = gea::framework::graphics::ImageReference(imageId);
	command.pixels = pixels;
	command.alphaPixels = alphaPixels;
	command.srcWidth = srcWidth;
	command.srcHeight = srcHeight;
	command.x = x;
	command.y = y;
	command.w = w;
	command.h = h;
	command.radius = radius;
	command.alpha = state_->globalAlpha_;
	command.tint = state_->imageTint_;
	command.pixelDouble = state_->pixelDouble_;
	command.bilinearBlocks = state_->bilinearBlocks_;
	command.color = (state_->imageTint_ || state_->bilinearBlocks_) ? state_->imageTintColor_ : 0;
	state_->batchDirty_ = true;
}
void CanvasRenderingContext2D::appendPresentDrawImageRotated90CW(const gea::framework::graphics::pixel::native_t *, const std::uint8_t *, int, int, int, int, int, int) {}
void CanvasRenderingContext2D::appendPresentDrawImageTiledX(const gea::framework::graphics::pixel::native_t *, const std::uint8_t *, int, int, int, int, int) {}
void CanvasRenderingContext2D::appendPresentFillText(const std::string &, int, int, gea::framework::graphics::pixel::native_t) {}
void CanvasRenderingContext2D::replayPresentBatchToCanvas(gea::framework::graphics::Canvas &) {}

bool CanvasRenderingContext2D::presentBatch()
{
	if (state_->presentCommandCount_ == 0) return false;
	gTotalPresentBatchOk++;
	std::vector<gea::platform::display::DisplayPresentCommand> commands;
	commands.reserve(state_->presentCommandCount_);
	for (std::size_t commandIndex = 0; commandIndex < state_->presentCommandCount_; ++commandIndex) {
		const CanvasPresentCommand &command = state_->presentCommands_[commandIndex];
		gea::platform::display::DisplayPresentCommand displayCommand{};
		switch (command.type) {
		case CanvasPresentCommandType::Clear:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::Clear;
			displayCommand.clear.color = command.clearColor;
			break;
		case CanvasPresentCommandType::FillRectRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillRectRgb565;
			displayCommand.fillRectRgb565 = {command.x, command.y, command.w, command.h, command.color, command.alpha};
			break;
		case CanvasPresentCommandType::StrokeRectRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::StrokeRectRgb565;
			displayCommand.strokeRectRgb565 = {command.x, command.y, command.w, command.h, command.color, command.alpha};
			break;
		case CanvasPresentCommandType::FillTriangleRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillTriangleRgb565;
			displayCommand.fillTriangleRgb565 = {command.x0, command.y0, command.x1, command.y1, command.x2, command.y2, command.color, command.alpha};
			break;
		case CanvasPresentCommandType::FillCircleRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillCircleRgb565;
			displayCommand.fillCircleRgb565 = {command.x, command.y, command.radius, command.color, command.alpha};
			break;
		case CanvasPresentCommandType::StrokeCircleRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::StrokeCircleRgb565;
			displayCommand.strokeCircleRgb565 = {command.x, command.y, command.radius, command.color, command.alpha};
			break;
		case CanvasPresentCommandType::FillCirclesRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillCirclesRgb565;
			displayCommand.fillCirclesRgb565.xs = command.xs.data();
			displayCommand.fillCirclesRgb565.ys = command.ys.data();
			displayCommand.fillCirclesRgb565.colors = command.colors.data();
			displayCommand.fillCirclesRgb565.count = static_cast<int>(command.xs.size());
			displayCommand.fillCirclesRgb565.radius = command.radius;
			displayCommand.fillCirclesRgb565.alpha = command.alpha;
			break;
		case CanvasPresentCommandType::FillTrianglesRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillTrianglesRgb565;
			displayCommand.fillTrianglesRgb565.entries = command.triangles.data();
			displayCommand.fillTrianglesRgb565.count = static_cast<int>(command.triangles.size());
			displayCommand.fillTrianglesRgb565.alpha = command.alpha;
			break;
		case CanvasPresentCommandType::DrawImage:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::DrawImage;
			displayCommand.drawImage = {command.pixels, command.alphaPixels, command.srcWidth, command.srcHeight,
			                            command.x,      command.y,          command.alpha, command.imageReference.id() + 1};
			break;
		case CanvasPresentCommandType::DrawImageScaled:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::DrawImageScaled;
			displayCommand.drawImageScaled = {command.pixels, command.alphaPixels, command.srcWidth, command.srcHeight,
			                                  command.x,      command.y,           command.w,        command.h,
			                                  command.alpha,  command.radius,      command.color,    command.tint,
				static_cast<std::uint8_t>(command.imageReference.id() < 255 ? command.imageReference.id() + 1 : 0), command.pixelDouble, command.bilinearBlocks};
			break;
		default:
			continue;
		}
		commands.push_back(displayCommand);
	}
	return gea::platform::display::Display::present(commands.data(), static_cast<int>(commands.size()));
}

void CanvasRenderingContext2D::applyDrawState(gea::framework::graphics::Canvas &surface) const
{
	surface.setGlobalAlpha(state_->globalAlpha_);
}

void CanvasRenderingContext2D::markDirty()
{
	if (state_->batchDepth_ > 0) state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::markDrawDirty()
{
	markDirty();
}

void CanvasRenderingContext2D::setFillStyle(const std::string &value)
{
	if (state_->fillStyleCached_ && value == state_->fillStyleSource_) return;
	state_->fillStyle_ = parseCanvasColor(value);
	state_->fillStyleSource_ = value;
	state_->fillStyleCached_ = true;
}

void CanvasRenderingContext2D::setFillStyleRgb565(gea::framework::graphics::pixel::native_t color)
{
	state_->fillStyle_ = canvasRgb565(color);
	state_->fillStyleCached_ = false;
}

void CanvasRenderingContext2D::setStrokeStyle(const std::string &value)
{
	if (state_->strokeStyleCached_ && value == state_->strokeStyleSource_) return;
	state_->strokeStyle_ = parseCanvasColor(value);
	state_->strokeStyleSource_ = value;
	state_->strokeStyleCached_ = true;
}

void CanvasRenderingContext2D::setStrokeStyleRgb565(gea::framework::graphics::pixel::native_t color)
{
	state_->strokeStyle_ = canvasRgb565(color);
	state_->strokeStyleCached_ = false;
}

void CanvasRenderingContext2D::setGlobalAlpha(double alpha) { state_->globalAlpha_ = alphaFromUnit(alpha); }
void CanvasRenderingContext2D::setLineWidth(double width) { if (std::isfinite(width) && width > 0.0) state_->lineWidth_ = width; }
void CanvasRenderingContext2D::setFont(const std::string &font) { state_->lastFontStr_ = font; state_->fontScale_ = fontScaleFromCss(font); state_->fontSizePx_ = fontPxFromCss(font); }

void CanvasRenderingContext2D::clear()
{
	clearRect(0, 0, gea::platform::display::kWidth, gea::platform::display::kHeight);
}

void CanvasRenderingContext2D::clearRect(int x, int y, int w, int h)
{
	const std::uint8_t previousAlpha = state_->globalAlpha_;
	state_->globalAlpha_ = 255;
	fillRect(x, y, w, h);
	state_->globalAlpha_ = previousAlpha;
}

void CanvasRenderingContext2D::clearRect(double x, double y, double w, double h) { clearRect(rounded(x), rounded(y), rounded(w), rounded(h)); }

void CanvasRenderingContext2D::fillRect(int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0) return;
	gTotalFillRect++;
	if (recordingPresentBatch()) {
		appendPresentFillRect(x, y, w, h, state_->fillStyle_);
		return;
	}
	gea::platform::display::Display::fillRect(x, y, w, h, state_->fillStyle_);
}

void CanvasRenderingContext2D::fillRect(double x, double y, double w, double h) { fillRect(rounded(x), rounded(y), rounded(w), rounded(h)); }

void CanvasRenderingContext2D::strokeRect(int x, int y, int w, int h)
{
	if (recordingPresentBatch()) {
		appendPresentStrokeRect(x, y, w, h, state_->strokeStyle_);
		return;
	}
	gea::platform::display::Display::strokeRect(x, y, w, h, state_->strokeStyle_);
}

void CanvasRenderingContext2D::strokeRect(double x, double y, double w, double h) { strokeRect(rounded(x), rounded(y), rounded(w), rounded(h)); }

void CanvasRenderingContext2D::fillCircle(int x, int y, int radius) { fillCircleRgb565(x, y, radius, state_->fillStyle_); }
void CanvasRenderingContext2D::fillCircle(double x, double y, double radius) { fillCircle(rounded(x), rounded(y), rounded(radius)); }

void CanvasRenderingContext2D::strokeCircle(int x, int y, int radius)
{
	if (recordingPresentBatch()) {
		appendPresentStrokeCircle(x, y, radius, state_->strokeStyle_);
		return;
	}
	gea::platform::display::Display::strokeCircle(x, y, radius, state_->strokeStyle_);
}

void CanvasRenderingContext2D::strokeCircle(double x, double y, double radius) { strokeCircle(rounded(x), rounded(y), rounded(radius)); }

void CanvasRenderingContext2D::fillCircleRgb565(int x, int y, int radius, gea::framework::graphics::pixel::native_t color)
{
	if (recordingPresentBatch()) {
		appendPresentFillCircle(x, y, radius, canvasRgb565(color));
		return;
	}
	gea::platform::display::Display::fillCircle(x, y, radius, canvasRgb565(color));
}

void CanvasRenderingContext2D::fillCircleRgb565(double x, double y, double radius, gea::framework::graphics::pixel::native_t color)
{
	fillCircleRgb565(rounded(x), rounded(y), rounded(radius), color);
}

void CanvasRenderingContext2D::fillTriangleRgb565(int x0, int y0, int x1, int y1, int x2, int y2, gea::framework::graphics::pixel::native_t color)
{
	if (recordingPresentBatch()) {
		appendPresentFillTriangle(x0, y0, x1, y1, x2, y2, canvasRgb565(color));
		return;
	}
	gea::platform::display::Display::fillTriangle(x0, y0, x1, y1, x2, y2, canvasRgb565(color));
}

void CanvasRenderingContext2D::fillTriangleRgb565(double x0, double y0, double x1, double y1, double x2, double y2, gea::framework::graphics::pixel::native_t color)
{
	fillTriangleRgb565(rounded(x0), rounded(y0), rounded(x1), rounded(y1), rounded(x2), rounded(y2), color);
}

void CanvasRenderingContext2D::fillTrianglesRgb565Sorted(const CanvasNumericArrayView &x0s,
                                                         const CanvasNumericArrayView &y0s,
                                                         const CanvasNumericArrayView &x1s,
                                                         const CanvasNumericArrayView &y1s,
                                                         const CanvasNumericArrayView &x2s,
                                                         const CanvasNumericArrayView &y2s,
                                                         const CanvasNumericArrayView &colors,
                                                         const CanvasNumericArrayView &order,
                                                         int count)
{
	if (recordingPresentBatch()) appendPresentTriangles(x0s, y0s, x1s, y1s, x2s, y2s, colors, order, count);
}

void CanvasRenderingContext2D::fillCirclesRgb565(const std::uint16_t *xs, const std::uint16_t *ys, int radius, const gea::framework::graphics::pixel::native_t *colors, int count) { if (recordingPresentBatch()) appendPresentCircles(xs, ys, radius, colors, count); }
void CanvasRenderingContext2D::fillCirclesRgb565(const std::uint16_t *xs, const std::uint16_t *ys, int radius, const gea::framework::graphics::pixel::NativeColor *colors, int count) { if (recordingPresentBatch()) appendPresentCircles(xs, ys, radius, colors, count); }
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::int32_t> &, const std::vector<std::int32_t> &, int, const std::vector<gea::framework::graphics::pixel::native_t> &) {}
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::uint16_t> &xs, const std::vector<std::uint16_t> &ys, int radius, const std::vector<gea::framework::graphics::pixel::native_t> &colors, int count) { if (recordingPresentBatch()) appendPresentCircles(xs, ys, radius, colors, count); }
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::uint16_t> &xs, const std::vector<std::uint16_t> &ys, int radius, const std::vector<gea::framework::graphics::pixel::NativeColor> &colors, int count) { if (recordingPresentBatch()) appendPresentCircles(xs, ys, radius, colors, count); }
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::int32_t> &, const std::vector<std::int32_t> &, int, gea::framework::graphics::pixel::native_t) {}
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::uint16_t> &xs, const std::vector<std::uint16_t> &ys, int radius, gea::framework::graphics::pixel::native_t color) { if (recordingPresentBatch()) appendPresentCirclesUniform(xs, ys, radius, color); }

void CanvasRenderingContext2D::beginPath() { state_->pathX_.clear(); state_->pathY_.clear(); state_->pathStarts_.clear(); state_->hasArc_ = false; state_->pathClosed_ = false; }
void CanvasRenderingContext2D::arc(double x, double y, double radius, double, double) { state_->arcX_ = x; state_->arcY_ = y; state_->arcRadius_ = radius; state_->hasArc_ = true; }
void CanvasRenderingContext2D::moveTo(double x, double y) { state_->pathStarts_.push_back(static_cast<int>(state_->pathX_.size())); state_->pathX_.push_back(x); state_->pathY_.push_back(y); }
void CanvasRenderingContext2D::lineTo(double x, double y) { state_->pathX_.push_back(x); state_->pathY_.push_back(y); }
void CanvasRenderingContext2D::closePath() { state_->pathClosed_ = true; }
void CanvasRenderingContext2D::fill() { if (state_->hasArc_) fillCircle(state_->arcX_, state_->arcY_, state_->arcRadius_); }
void CanvasRenderingContext2D::stroke() { if (state_->hasArc_) strokeCircle(state_->arcX_, state_->arcY_, state_->arcRadius_); }
void CanvasRenderingContext2D::fillText(const std::string &, int, int) {}
void CanvasRenderingContext2D::fillText(const std::string &text, double x, double y) { fillText(text, rounded(x), rounded(y)); }
// Images on the direct path record a present command like every other
// primitive here. These used to be stubs, so ctx.drawImage() silently drew
// NOTHING on a direct-canvas board -- the call was counted and then dropped,
// which reads as a black screen rather than as an error. The display layer has
// always had DrawImage/DrawImageScaled commands; only this side was missing.
void CanvasRenderingContext2D::drawImage(int imageId, int dx, int dy)
{
	gTotalDrawImage++;
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int srcW = images.width(imageId);
	const int srcH = images.height(imageId);
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(imageId);
	if (!pixels || srcW <= 0 || srcH <= 0) { gTotalDrawImageNullPixels++; return; }
	if (!recordingPresentBatch()) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.drawImageCalls++;
	appendPresentDrawImage(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, imageId);
	gCanvasPerfStats.drawImageUs += nowUs() - started;
}
void CanvasRenderingContext2D::drawImage(int imageId, double x, double y) { drawImage(imageId, rounded(x), rounded(y)); }
void CanvasRenderingContext2D::drawPixelRows(const gea::framework::graphics::pixel::native_t *pixels, int stride, int width, int height, int dx, int dy)
{
	if (!pixels || width <= 0 || height <= 0 || stride < width) return;
	if (!recordingPresentBatch()) return;
	const std::uint8_t previousAlpha = state_->globalAlpha_;
	state_->globalAlpha_ = 255;
	for (int row = 0; row < height; ++row)
		appendPresentDrawImage(pixels + static_cast<std::size_t>(row) * static_cast<std::size_t>(stride), nullptr, width, 1, dx, dy + row);
	state_->globalAlpha_ = previousAlpha;
}
void CanvasRenderingContext2D::putImage(int imageId, int dx, int dy)
{
	// putImageData replaces the destination pixels: globalAlpha does not apply.
	const std::uint8_t previousAlpha = state_->globalAlpha_;
	state_->globalAlpha_ = 255;
	drawImage(imageId, dx, dy);
	state_->globalAlpha_ = previousAlpha;
}
void CanvasRenderingContext2D::putImage(int imageId, int dx, int dy, int dw, int dh, bool bilinearBlocks)
{
	// drawImageData: putImage scaled. The image is opaque; a globalAlpha below 1
	// shows it at that alpha over a backdrop of the fillStyle colour, mixed in
	// before the scale (a fade: full draws and draws under a clip match).
	const std::uint8_t previousAlpha = state_->globalAlpha_;
	state_->imageTint_ = static_cast<std::uint8_t>(255 - previousAlpha);
	state_->imageTintColor_ = state_->fillStyle_;
	state_->pixelDouble_ = previousAlpha == 255;
	state_->bilinearBlocks_ = bilinearBlocks && previousAlpha == 255;
	state_->globalAlpha_ = 255;
	drawImage(imageId, dx, dy, dw, dh);
	state_->globalAlpha_ = previousAlpha;
	state_->imageTint_ = 0;
	state_->pixelDouble_ = false;
	state_->bilinearBlocks_ = false;
}
void CanvasRenderingContext2D::drawImage(int imageId, int dx, int dy, int dw, int dh)
{
	gTotalDrawImage++;
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int srcW = images.width(imageId);
	const int srcH = images.height(imageId);
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(imageId);
	if (!pixels || srcW <= 0 || srcH <= 0) { gTotalDrawImageNullPixels++; return; }
	if (!recordingPresentBatch()) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.drawImageCalls++;
	// A 1:1 destination takes the unscaled command, whose executor is a row
	// memcpy (or a per-pixel alpha blend) instead of the resampler.
	if (dw == srcW && dh == srcH) appendPresentDrawImage(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, imageId);
	else appendPresentDrawImageScaled(imageId, pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh);
	gCanvasPerfStats.drawImageUs += nowUs() - started;
}
void CanvasRenderingContext2D::drawImage(int imageId, double x, double y, double w, double h) { drawImage(imageId, rounded(x), rounded(y), rounded(w), rounded(h)); }
// Measuring reads font metrics only. Asking for a drawing surface here would
// replay the batch recorded so far and drop it off the display present path.
double CanvasRenderingContext2D::measureTextInkCenter(const std::string &text)
{
	return static_cast<double>(
		gea::framework::graphics::Canvas::measureTextInkCenterFontFamily(text.c_str(), state_->fontFamilyId_, state_->fontSizePx_));
}

double CanvasRenderingContext2D::measureText(const std::string &text)
{
	return static_cast<double>(
		gea::framework::graphics::Canvas::measureTextFontFamily(text.c_str(), state_->fontFamilyId_, state_->fontSizePx_));
}

void CanvasRenderingContext2D::drawImageCircle(int imageId, int dx, int dy, int dw, int dh)
{
	gTotalDrawImage++;
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int srcW = images.width(imageId);
	const int srcH = images.height(imageId);
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(imageId);
	if (!pixels || srcW <= 0 || srcH <= 0 || dw <= 0 || dh <= 0) { gTotalDrawImageNullPixels++; return; }
	if (!recordingPresentBatch()) return;
	gCanvasPerfStats.drawImageCalls++;
	const int radius = (dw < dh ? dw : dh) / 2;
	appendPresentDrawImageScaled(imageId, pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh, radius);
}
void CanvasRenderingContext2D::drawImageCircle(int imageId, double x, double y, double w, double h) { drawImageCircle(imageId, rounded(x), rounded(y), rounded(w), rounded(h)); }
void CanvasRenderingContext2D::drawImageRotated90CW(int, int, int, int, int) {}
void CanvasRenderingContext2D::drawImageRotated90CW(int imageId, double x, double y, double w, double h) { drawImageRotated90CW(imageId, rounded(x), rounded(y), rounded(w), rounded(h)); }
void CanvasRenderingContext2D::drawImageTiledX(int, int, int, int) {}
void CanvasRenderingContext2D::drawImageTiledX(int imageId, double x, double y, double w) { drawImageTiledX(imageId, rounded(x), rounded(y), rounded(w)); }
void CanvasRenderingContext2D::pushClip(int, int, int, int) {}
void CanvasRenderingContext2D::popClip() {}
bool CanvasRenderingContext2D::takeClipDamage(int, int[][4], int *count) { *count = 0; return false; }
void CanvasRenderingContext2D::storeBackground(int, int, int, int) {}
void CanvasRenderingContext2D::restoreBackground(int, int, int, int) {}
void CanvasRenderingContext2D::releaseBackground(int) {}
void CanvasRenderingContext2D::flush() { gea::platform::display::Display::flush(); }

void CanvasRenderingContext2D::beginBatch()
{
	gTotalBeginBatch++;
	gCanvasPerfStats.batchBeginCalls++;
	state_->batchDepth_++;
	if (state_->batchDepth_ != 1) return;
	state_->batchDirty_ = false;
	resetPresentCommands();
	state_->presentRecording_ = true;
}

void CanvasRenderingContext2D::endBatch()
{
	gTotalEndBatch++;
	gCanvasPerfStats.batchEndCalls++;
	if (state_->batchDepth_ <= 0) return;
	state_->batchDepth_--;
	if (state_->batchDepth_ > 0) return;
	if (state_->batchDirty_) {
		gCanvasPerfStats.batchFlushCalls++;
		(void)presentBatch();
	}
	resetPresentCommands();
	state_->presentRecording_ = false;
	state_->batchDirty_ = false;
}

void CanvasRenderer::record(const Node &) {}

#else

CanvasElement CanvasElement::create()
{
	const int id = Tree::instance().createCanvas();
	// A recycled node id must not inherit the previous canvas's styles or batch.
	CanvasRenderingContext2D::releaseState(id);
	return CanvasElement(id);
}

CanvasRenderingContext2D CanvasElement::getContext2D() const
{
	return CanvasRenderingContext2D(id_);
}

gea::framework::graphics::Canvas *CanvasRenderingContext2D::canvas()
{
	const std::int64_t started = nowUs();
	gCanvasPerfStats.canvasLookupCalls++;
	gea::framework::graphics::Canvas *result = nullptr;
	if (state_->batchCanvas_) {
		result = state_->batchCanvas_;
	} else if (nodeId_ >= 0) {
		result = Tree::instance().ensureCanvas(nodeId_);
	}
	gCanvasPerfStats.canvasLookupUs += nowUs() - started;
	return result;
}

gea::framework::graphics::Canvas *CanvasRenderingContext2D::drawingCanvas()
{
	if (gBackdropPrefix.active) endBackdropPrefix();
	if (state_->presentRecording_) {
			auto *surface = canvas();
			if (surface) {
				replayPresentBatchToCanvas(*surface);
				resetPresentCommands();
				state_->presentRecording_ = false;
				state_->batchCanvas_ = surface;
				state_->batchDirty_ = true;
		}
		return surface;
	}
	if (state_->batchCanvas_) return state_->batchCanvas_;
	return canvas();
}

bool CanvasRenderingContext2D::recordingPresentBatch() const
{
	return state_->presentRecording_ && state_->batchDepth_ > 0 && nodeId_ >= 0;
}

void CanvasRenderingContext2D::appendPresentClear(gea::framework::graphics::pixel::native_t color)
{
	resetPresentCommands();
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::Clear);
	command.clearColor = color;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentFillRect(int x, int y, int w, int h, gea::framework::graphics::pixel::native_t color)
{
	if (w <= 0 || h <= 0) return;
    if (w == 1 && state_->presentCommandCount_) {
        auto &last = state_->presentCommands_[state_->presentCommandCount_ - 1];
        if (last.type == CanvasPresentCommandType::FillRectRgb565 && last.w == 1 &&
            last.color == color && last.alpha == state_->globalAlpha_) {
            last.extraStrokes.push_back({x, y, h});
            return;
        }
    }
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillRectRgb565);
	command.extraStrokes.clear();
	command.x = x;
	command.y = y;
	command.w = w;
	command.h = h;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentStrokeRect(int x, int y, int w, int h, gea::framework::graphics::pixel::native_t color)
{
	if (w <= 0 || h <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::StrokeRectRgb565);
	command.x = x;
	command.y = y;
	command.w = w;
	command.h = h;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentFillTriangle(int x0,
                                                         int y0,
                                                         int x1,
                                                         int y1,
                                                         int x2,
                                                         int y2,
                                                         gea::framework::graphics::pixel::native_t color)
{
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillTriangleRgb565);
	command.x0 = x0;
	command.y0 = y0;
	command.x1 = x1;
	command.y1 = y1;
	command.x2 = x2;
	command.y2 = y2;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentFillCircle(int x, int y, int radius, gea::framework::graphics::pixel::native_t color)
{
	if (radius <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCircleRgb565);
	command.x = x;
	command.y = y;
	command.radius = radius;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentStrokeCircle(int x, int y, int radius, gea::framework::graphics::pixel::native_t color)
{
	if (radius <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::StrokeCircleRgb565);
	command.x = x;
	command.y = y;
	command.radius = radius;
	command.color = color;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

// Pointer + count forms (standard, non-direct-canvas variant). No temporary
// vector, and only the live `count` elements are copied into the recorded
// command, whose capacity is reused across frames.
void CanvasRenderingContext2D::appendPresentCircles(const std::uint16_t *xs,
                                                    const std::uint16_t *ys,
                                                    int radius,
                                                    const gea::framework::graphics::pixel::native_t *colors,
                                                    int count)
{
	if (radius <= 0 || count <= 0 || !xs || !ys || !colors) return;
	const std::size_t limit = static_cast<std::size_t>(count);
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.alpha = state_->globalAlpha_;
	command.xs.assign(xs, xs + limit);
	command.ys.assign(ys, ys + limit);
	command.colors.assign(colors, colors + limit);
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentCircles(const std::uint16_t *xs,
                                                    const std::uint16_t *ys,
                                                    int radius,
                                                    const gea::framework::graphics::pixel::NativeColor *colors,
                                                    int count)
{
	if (radius <= 0 || count <= 0 || !xs || !ys || !colors) return;
	const std::size_t limit = static_cast<std::size_t>(count);
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.alpha = state_->globalAlpha_;
	command.xs.assign(xs, xs + limit);
	command.ys.assign(ys, ys + limit);
	command.colors.resize(limit);
	for (std::size_t i = 0; i < limit; ++i) command.colors[i] = colors[i].value;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::fillCirclesRgb565(const std::uint16_t *xs,
                                                 const std::uint16_t *ys,
                                                 int radius,
                                                 const gea::framework::graphics::pixel::native_t *colors,
                                                 int count)
{
	if (recordingPresentBatch()) {
		gCanvasPerfStats.fillCircleCalls += count > 0 ? count : 0;
		appendPresentCircles(xs, ys, radius, colors, count);
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface || radius <= 0 || count <= 0) return;
	gCanvasPerfStats.fillCircleCalls += count;
	applyDrawState(*surface);
	surface->fillCirclesRgb565(xs, ys, count, radius, colors);
	markDrawDirty();
}

void CanvasRenderingContext2D::fillCirclesRgb565(const std::uint16_t *xs,
                                                 const std::uint16_t *ys,
                                                 int radius,
                                                 const gea::framework::graphics::pixel::NativeColor *colors,
                                                 int count)
{
	if (recordingPresentBatch()) {
		gCanvasPerfStats.fillCircleCalls += count > 0 ? count : 0;
		appendPresentCircles(xs, ys, radius, colors, count);
		return;
	}
	if (count <= 0 || !colors) return;
	std::vector<gea::framework::graphics::pixel::native_t> native(static_cast<std::size_t>(count));
	for (int i = 0; i < count; ++i) native[static_cast<std::size_t>(i)] = colors[i].value;
	fillCirclesRgb565(xs, ys, radius, native.data(), count);
}


void CanvasRenderingContext2D::appendPresentCircles(const std::vector<std::uint16_t> &xs,
                                                    const std::vector<std::uint16_t> &ys,
                                                    int radius,
                                                    const std::vector<gea::framework::graphics::pixel::native_t> &colors,
                                                    int count)
{
	if (radius <= 0) return;
	std::size_t limit = xs.size() < ys.size() ? xs.size() : ys.size();
	if (colors.size() < limit) limit = colors.size();
	if (count >= 0 && static_cast<std::size_t>(count) < limit) limit = static_cast<std::size_t>(count);
	const std::size_t count_ = limit;
	if (count_ == 0) return;

	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.xs.assign(xs.begin(), xs.begin() + static_cast<std::ptrdiff_t>(count_));
	command.ys.assign(ys.begin(), ys.begin() + static_cast<std::ptrdiff_t>(count_));
	command.colors.assign(colors.begin(), colors.begin() + static_cast<std::ptrdiff_t>(count_));
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentCircles(const std::vector<std::uint16_t> &xs,
                                                    const std::vector<std::uint16_t> &ys,
                                                    int radius,
                                                    const std::vector<gea::framework::graphics::pixel::NativeColor> &colors,
                                                    int count)
{
	if (radius <= 0) return;
	std::size_t limit = xs.size() < ys.size() ? xs.size() : ys.size();
	if (colors.size() < limit) limit = colors.size();
	if (count >= 0 && static_cast<std::size_t>(count) < limit) limit = static_cast<std::size_t>(count);
	if (limit == 0) return;

	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.xs.assign(xs.begin(), xs.begin() + static_cast<std::ptrdiff_t>(limit));
	command.ys.assign(ys.begin(), ys.begin() + static_cast<std::ptrdiff_t>(limit));
	command.colors.resize(limit);
	for (std::size_t i = 0; i < limit; ++i) command.colors[i] = colors[i].value;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentCirclesUniform(const std::vector<std::uint16_t> &xs,
                                                           const std::vector<std::uint16_t> &ys,
                                                           int radius,
                                                           gea::framework::graphics::pixel::native_t color)
{
	if (radius <= 0) return;
	const std::size_t count = xs.size() < ys.size() ? xs.size() : ys.size();
	if (count == 0) return;

	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillCirclesRgb565);
	command.radius = radius;
	command.xs.assign(xs.begin(), xs.begin() + static_cast<std::ptrdiff_t>(count));
	command.ys.assign(ys.begin(), ys.begin() + static_cast<std::ptrdiff_t>(count));
	command.colors.assign(count, color);
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentTriangles(const CanvasNumericArrayView &x0s,
                                                      const CanvasNumericArrayView &y0s,
                                                      const CanvasNumericArrayView &x1s,
                                                      const CanvasNumericArrayView &y1s,
                                                      const CanvasNumericArrayView &x2s,
                                                      const CanvasNumericArrayView &y2s,
                                                      const CanvasNumericArrayView &colors,
                                                      const CanvasNumericArrayView &order,
                                                      int count)
{
	const std::size_t sourceSize = std::min({x0s.size(), y0s.size(), x1s.size(), y1s.size(), x2s.size(), y2s.size(), colors.size()});
	std::size_t limit = std::min(sourceSize, order.size());
	if (count >= 0) limit = std::min(limit, static_cast<std::size_t>(count));
	if (limit == 0) return;
	using gea::framework::graphics::TriangleEntry;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillTrianglesRgb565);
	command.alpha = state_->globalAlpha_;
	command.triangles.resize(limit);
	TriangleEntry *dst = command.triangles.data();
	for (std::size_t i = 0; i < limit; i++) {
		const std::int64_t rawIndex = order.truncated(i);
		const std::size_t o = rawIndex >= 0 && static_cast<std::size_t>(rawIndex) < sourceSize
			? static_cast<std::size_t>(rawIndex)
			: 0;
		TriangleEntry &t = dst[i];
		t.x0 = static_cast<std::int16_t>(x0s[o]);
		t.y0 = static_cast<std::int16_t>(y0s[o]);
		t.x1 = static_cast<std::int16_t>(x1s[o]);
		t.y1 = static_cast<std::int16_t>(y1s[o]);
		t.x2 = static_cast<std::int16_t>(x2s[o]);
		t.y2 = static_cast<std::int16_t>(y2s[o]);
		t.color = gea::framework::graphics::pixel::nativeFromRrggbbaa(colors.truncated(o));
		const std::int16_t lo01 = t.y0 < t.y1 ? t.y0 : t.y1;
		const std::int16_t hi01 = t.y0 > t.y1 ? t.y0 : t.y1;
		t.rowY0 = lo01 < t.y2 ? lo01 : t.y2;
		t.rowY1 = hi01 > t.y2 ? hi01 : t.y2;
	}
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentDrawImage(const gea::framework::graphics::pixel::native_t *pixels,
                                                      const std::uint8_t *alphaPixels,
                                                      int srcWidth,
                                                      int srcHeight,
                                                      int x,
                                                      int y, int imageId)
{
	if (!pixels || srcWidth <= 0 || srcHeight <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::DrawImage);
	command.imageReference = gea::framework::graphics::ImageReference(
		gea::framework::graphics::ImageStore::instance().idForPixels(pixels, imageId));
	command.pixels = pixels;
	command.alphaPixels = alphaPixels;
	command.srcWidth = srcWidth;
	command.srcHeight = srcHeight;
	command.x = x;
	command.y = y;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentDrawImageScaled(int imageId, const gea::framework::graphics::pixel::native_t *pixels,
                                                            const std::uint8_t *alphaPixels,
                                                            int srcWidth,
                                                            int srcHeight,
                                                            int x,
                                                            int y,
                                                            int w,
                                                            int h,
                                                            int radius)
{
	if (!pixels || srcWidth <= 0 || srcHeight <= 0 || w <= 0 || h <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::DrawImageScaled);
	command.imageReference = gea::framework::graphics::ImageReference(imageId);
	command.pixels = pixels;
	command.alphaPixels = alphaPixels;
	command.srcWidth = srcWidth;
	command.srcHeight = srcHeight;
	command.x = x;
	command.y = y;
	command.w = w;
	command.h = h;
	command.radius = radius;
	command.alpha = state_->globalAlpha_;
	command.tint = state_->imageTint_;
	command.pixelDouble = state_->pixelDouble_;
	command.bilinearBlocks = state_->bilinearBlocks_;
	command.color = (state_->imageTint_ || state_->bilinearBlocks_) ? state_->imageTintColor_ : 0;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentDrawImageRotated90CW(const gea::framework::graphics::pixel::native_t *pixels,
                                                                 const std::uint8_t *alphaPixels,
                                                                 int srcWidth,
                                                                 int srcHeight,
                                                                 int x,
                                                                 int y,
                                                                 int w,
                                                                 int h)
{
	if (!pixels || srcWidth <= 0 || srcHeight <= 0 || w <= 0 || h <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::DrawImageRotated90CW);
	command.imageReference = gea::framework::graphics::ImageReference(
		gea::framework::graphics::ImageStore::instance().idForPixels(pixels));
	command.pixels = pixels;
	command.alphaPixels = alphaPixels;
	command.srcWidth = srcWidth;
	command.srcHeight = srcHeight;
	command.x = x;
	command.y = y;
	command.w = w;
	command.h = h;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentDrawImageTiledX(const gea::framework::graphics::pixel::native_t *pixels,
                                                            const std::uint8_t *alphaPixels,
                                                            int srcWidth,
                                                            int srcHeight,
                                                            int x,
                                                            int y,
                                                            int w)
{
	if (!pixels || srcWidth <= 0 || srcHeight <= 0 || w <= 0) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::DrawImageTiledX);
	command.imageReference = gea::framework::graphics::ImageReference(
		gea::framework::graphics::ImageStore::instance().idForPixels(pixels));
	command.pixels = pixels;
	command.alphaPixels = alphaPixels;
	command.srcWidth = srcWidth;
	command.srcHeight = srcHeight;
	command.x = x;
	command.y = y;
	command.w = w;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::appendPresentFillText(const std::string &text, int x, int y, gea::framework::graphics::pixel::native_t color)
{
	if (text.empty()) return;
	CanvasPresentCommand &command = appendPresentCommand(CanvasPresentCommandType::FillText);
	command.text = text;
	command.x = x;
	command.y = y;
	command.color = color;
	command.scale = state_->fontScale_;
	command.fontFamilyId = state_->fontFamilyId_;
	command.fontSizePx = state_->fontSizePx_;
	command.alpha = state_->globalAlpha_;
	state_->batchDirty_ = true;
}

void CanvasRenderingContext2D::replayPresentBatchToCanvas(gea::framework::graphics::Canvas &surface)
{
	for (std::size_t commandIndex = 0; commandIndex < state_->presentCommandCount_; ++commandIndex) {
		const CanvasPresentCommand &command = state_->presentCommands_[commandIndex];
		surface.setGlobalAlpha(command.alpha);
		switch (command.type) {
		case CanvasPresentCommandType::Clear:
			surface.clear(command.clearColor);
			break;
		case CanvasPresentCommandType::FillRectRgb565:
			surface.fillRect(command.x, command.y, command.w, command.h, command.color);
            for (const auto &r : command.extraStrokes)
                surface.fillRect(r.x, r.y, 1, r.height, command.color);
			break;
		case CanvasPresentCommandType::StrokeRectRgb565:
			surface.strokeRect(command.x, command.y, command.w, command.h, command.color);
			break;
		case CanvasPresentCommandType::FillTriangleRgb565:
			surface.fillTriangle(command.x0, command.y0, command.x1, command.y1, command.x2, command.y2, command.color);
			break;
		case CanvasPresentCommandType::FillCircleRgb565:
			surface.fillCircle(command.x, command.y, command.radius, command.color);
			break;
		case CanvasPresentCommandType::StrokeCircleRgb565:
			surface.strokeCircle(command.x, command.y, command.radius, command.color);
			break;
			case CanvasPresentCommandType::FillCirclesRgb565:
				surface.fillCirclesRgb565(command.xs.data(),
				                          command.ys.data(),
				                          static_cast<int>(command.xs.size()),
				                          command.radius,
				                          command.colors.data());
				break;
			case CanvasPresentCommandType::FillTrianglesRgb565:
				// Entries are depth-ordered; draw in order.
				for (const auto &t : command.triangles) {
				surface.fillTriangle(t.x0, t.y0, t.x1, t.y1, t.x2, t.y2, t.color);
			}
			break;
		case CanvasPresentCommandType::DrawImage:
			surface.drawImage(command.pixels, command.alphaPixels, command.srcWidth, command.srcHeight, command.x, command.y);
			break;
		case CanvasPresentCommandType::DrawImageScaled:
			// Honour the corner radius, exactly like the chunk-raster path
			// (display_present.h rasterCommandRows). Without this the replay
			// fallback drew every image as a FULL SQUARE, so a JPEG icon's
			// opaque black corners chipped into its neighbours. This path is
			// taken whenever presentBatch is rejected -- e.g. every frame a
			// popup appears/disappears -- which is exactly when the app showed
			// the square-corner artifact.
			if (command.radius > 0)
				surface.drawImageRounded(command.pixels, command.alphaPixels, command.srcWidth, command.srcHeight,
				                         command.x, command.y, command.w, command.h, command.radius, command.radius,
				                         command.radius, command.radius);
			else {
				surface.setImageTint(command.color, command.tint);
				surface.drawImage(command.pixels, command.alphaPixels, command.srcWidth, command.srcHeight,
				                  command.x, command.y, command.w, command.h, command.pixelDouble, command.bilinearBlocks);
				surface.setImageTint(0, 0);
			}
			break;
		case CanvasPresentCommandType::DrawImageRotated90CW:
			surface.drawImageRotated90CW(command.pixels, command.alphaPixels, command.srcWidth, command.srcHeight,
			                             command.x, command.y, command.w, command.h);
			break;
		case CanvasPresentCommandType::DrawImageTiledX:
			surface.drawImageTiledX(command.pixels, command.alphaPixels, command.srcWidth, command.srcHeight,
			                        command.x, command.y, command.w);
			break;
		case CanvasPresentCommandType::FillText:
			if (command.fontFamilyId >= 0)
				surface.drawTextFontFamily(command.text.c_str(), command.x, command.y, command.color, command.fontFamilyId, command.fontSizePx);
			else
				surface.drawText(command.text.c_str(), command.x, command.y, command.color, command.scale);
			break;
		}
	}
	surface.setGlobalAlpha(state_->globalAlpha_);
}

std::vector<gea::platform::display::DisplayPresentCommand>
CanvasRenderingContext2D::displayPresentCommands(bool compact) const
{

	std::vector<gea::platform::display::DisplayPresentCommand> commands;
	std::size_t capacity = state_->presentCommandCount_;
	// Only large runs justify a separate vector in the replay frame.
	// Keep short runs as individual commands even if their alpha happens
	// to match for one frame during an animation.
	auto grouped = [compact](const CanvasPresentCommand &c) {
		return compact && c.extraStrokes.size() >= 15;
	};
	for (std::size_t i = 0; i < state_->presentCommandCount_; ++i) {
		const auto &c = state_->presentCommands_[i];
		if (c.type == CanvasPresentCommandType::FillRectRgb565 && !grouped(c))
			capacity += c.extraStrokes.size();
	}
    commands.reserve(capacity);
	for (std::size_t commandIndex = 0; commandIndex < state_->presentCommandCount_; ++commandIndex)
	{
		const CanvasPresentCommand &command = state_->presentCommands_[commandIndex];
		gea::platform::display::DisplayPresentCommand displayCommand{};
		switch (command.type)
		{
		case CanvasPresentCommandType::Clear:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::Clear;
			displayCommand.clear.color = command.clearColor;
			break;
		case CanvasPresentCommandType::FillRectRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillRectRgb565;
			displayCommand.fillRectRgb565 = {command.x, command.y,	   command.w,
											 command.h, command.color, command.alpha};
			break;
		case CanvasPresentCommandType::StrokeRectRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::StrokeRectRgb565;
			displayCommand.strokeRectRgb565 = {command.x, command.y,	 command.w,
											   command.h, command.color, command.alpha};
			break;
		case CanvasPresentCommandType::FillTriangleRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillTriangleRgb565;
			displayCommand.fillTriangleRgb565 = {command.x0, command.y0, command.x1,	command.y1,
												 command.x2, command.y2, command.color, command.alpha};
			break;
		case CanvasPresentCommandType::FillCircleRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillCircleRgb565;
			displayCommand.fillCircleRgb565 = {command.x, command.y, command.radius, command.color,
											   command.alpha};
			break;
		case CanvasPresentCommandType::StrokeCircleRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::StrokeCircleRgb565;
			displayCommand.strokeCircleRgb565 = {command.x, command.y, command.radius, command.color,
												 command.alpha};
			break;
		case CanvasPresentCommandType::FillCirclesRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillCirclesRgb565;
			displayCommand.fillCirclesRgb565.xs = command.xs.data();
			displayCommand.fillCirclesRgb565.ys = command.ys.data();
			displayCommand.fillCirclesRgb565.colors = command.colors.data();
			displayCommand.fillCirclesRgb565.count = static_cast<int>(command.xs.size());
			displayCommand.fillCirclesRgb565.radius = command.radius;
			displayCommand.fillCirclesRgb565.alpha = command.alpha;
			break;
		case CanvasPresentCommandType::FillTrianglesRgb565:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillTrianglesRgb565;
			displayCommand.fillTrianglesRgb565.entries = command.triangles.data();
			displayCommand.fillTrianglesRgb565.count = static_cast<int>(command.triangles.size());
			displayCommand.fillTrianglesRgb565.alpha = command.alpha;
			break;
		case CanvasPresentCommandType::DrawImage:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::DrawImage;
			displayCommand.drawImage = {command.pixels,	   command.alphaPixels, command.srcWidth,
										command.srcHeight, command.x,			command.y,
										command.alpha, command.imageReference.id() + 1};
			break;
		case CanvasPresentCommandType::DrawImageScaled:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::DrawImageScaled;
			displayCommand.drawImageScaled = {
				command.pixels, command.alphaPixels, command.srcWidth, command.srcHeight, command.x,
				command.y,		command.w,			 command.h,		   command.alpha,	  command.radius,
				command.color,	command.tint,
				static_cast<std::uint8_t>(command.imageReference.id() < 255 ? command.imageReference.id() + 1 : 0), command.pixelDouble, command.bilinearBlocks};
			break;
		case CanvasPresentCommandType::DrawImageRotated90CW:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::DrawImageRotated90CW;
			displayCommand.drawImageRotated90CW = {command.pixels,	  command.alphaPixels, command.srcWidth,
												   command.srcHeight, command.x,		   command.y,
												   command.w,		  command.h,		   command.alpha};
			break;
		case CanvasPresentCommandType::DrawImageTiledX:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::DrawImageTiledX;
			displayCommand.drawImageTiledX = {command.pixels,	 command.alphaPixels, command.srcWidth,
											  command.srcHeight, command.x,			  command.y,
											  command.w,		 command.alpha};
			break;
		case CanvasPresentCommandType::FillText:
			displayCommand.type = gea::platform::display::DisplayPresentCommandType::FillText;
			displayCommand.fillText = {command.text.c_str(), command.x,		command.y,
									   command.color,		 command.scale, command.fontFamilyId,
									   command.fontSizePx,	 command.alpha};
			break;
		}
		if (command.type == CanvasPresentCommandType::FillRectRgb565 && grouped(command)) {
			displayCommand.fillRectRgb565.extraRuns = command.extraStrokes.data();
			displayCommand.fillRectRgb565.extraCount = static_cast<int>(command.extraStrokes.size());
		}
		commands.push_back(displayCommand);
        if (command.type == CanvasPresentCommandType::FillRectRgb565 && !grouped(command)) {
            for (const auto &r : command.extraStrokes) {
                displayCommand.fillRectRgb565.x = r.x;
                displayCommand.fillRectRgb565.y = r.y;
                displayCommand.fillRectRgb565.h = r.height;
                commands.push_back(displayCommand);
            }
        }
	}
	return commands;
}

bool CanvasRenderingContext2D::presentBatch()
{
	if (state_->presentCommandCount_ == 0)
		return false;
	gTotalPresentBatchOk++;
#if defined(ESP_PLATFORM)
	auto commands = displayPresentCommands(gea_display_vertical_runs && gea_display_vertical_runs());
#else
	auto commands = displayPresentCommands();
#endif
	return gea::platform::display::Display::present(commands.data(), static_cast<int>(commands.size()));
}

void CanvasRenderingContext2D::applyDrawState(gea::framework::graphics::Canvas &surface) const
{
	surface.setGlobalAlpha(state_->globalAlpha_);
}

void CanvasRenderingContext2D::markDirty()
{
	const std::int64_t started = nowUs();
	gCanvasPerfStats.markDirtyCalls++;
	if (state_->batchDepth_ > 0) {
		state_->batchDirty_ = true;
		gCanvasPerfStats.markDirtyUs += nowUs() - started;
		return;
	}
	if (nodeId_ >= 0) Tree::instance().markCanvasDirty(nodeId_);
	gCanvasPerfStats.markDirtyUs += nowUs() - started;
}

void CanvasRenderingContext2D::markDrawDirty()
{
	if (gAppClipDepth == 0 && nodeId_ >= 0)
		if (ClipDamage *entry = clipDamageFor(nodeId_, false)) entry->unclipped = true;
	if (state_->batchDepth_ > 0) {
		state_->batchDirty_ = true;
		return;
	}
	markDirty();
}

void CanvasRenderingContext2D::setFillStyle(const std::string &value)
{
	if (state_->fillStyleCached_ && value == state_->fillStyleSource_) return;
	state_->fillStyle_ = parseCanvasColor(value);
	state_->fillStyleSource_ = value;
	state_->fillStyleCached_ = true;
}

void CanvasRenderingContext2D::setFillStyleRgb565(gea::framework::graphics::pixel::native_t color)
{
	state_->fillStyle_ = canvasRgb565(color);
	state_->fillStyleCached_ = false;
}

void CanvasRenderingContext2D::setStrokeStyle(const std::string &value)
{
	if (state_->strokeStyleCached_ && value == state_->strokeStyleSource_) return;
	state_->strokeStyle_ = parseCanvasColor(value);
	state_->strokeStyleSource_ = value;
	state_->strokeStyleCached_ = true;
}

void CanvasRenderingContext2D::setStrokeStyleRgb565(gea::framework::graphics::pixel::native_t color)
{
	state_->strokeStyle_ = canvasRgb565(color);
	state_->strokeStyleCached_ = false;
}

void CanvasRenderingContext2D::setGlobalAlpha(double alpha)
{
	state_->globalAlpha_ = alphaFromUnit(alpha);
}

void CanvasRenderingContext2D::setLineWidth(double width)
{
	if (!std::isfinite(width) || width <= 0.0) return;
	state_->lineWidth_ = width;
}

void CanvasRenderingContext2D::setFont(const std::string &font)
{
	// Re-setting the same font (common: a per-frame FPS/HUD readout) is a no-op —
	// skip the CSS parse + FontRegistry family/atlas lookups entirely.
	if (font == state_->lastFontStr_) return;
	state_->lastFontStr_ = font;
	const int simple = leadingFontPixels(font.c_str());
	state_->fontScale_ = simple ? simple / 16.0f : fontScaleFromCss(font);
	const int px = simple ? simple : fontPxFromCss(font);
	if (px > 0) state_->fontSizePx_ = px;
	const std::string family = fontFamilyFromCss(font);
	state_->fontFamilyId_ = family.empty() ? -1 : gea::framework::graphics::FontRegistry::familyId(family.c_str());
	// Only commit to the baked path when an atlas actually exists near this
	// size; otherwise stay on the scaled bitmap font.
	if (state_->fontFamilyId_ >= 0 &&
	    !gea::framework::graphics::FontRegistry::rasterizedFamily(state_->fontFamilyId_, state_->fontSizePx_).valid()) {
		state_->fontFamilyId_ = -1;
	}
}

void CanvasRenderingContext2D::clear()
{
	if (recordingPresentBatch()) {
		appendPresentClear(gea::framework::graphics::pixel::nativeColor(0, 0, 0));
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	clearRect(0, 0, surface->width(), surface->height());
}

void CanvasRenderingContext2D::clearRect(int x, int y, int w, int h)
{
	if (recordingPresentBatch()) {
		const std::uint8_t previousAlpha = state_->globalAlpha_;
		state_->globalAlpha_ = 255;
		appendPresentFillRect(x, y, w, h, 0);
		state_->globalAlpha_ = previousAlpha;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.clearRectCalls++;
	surface->clearRect(x, y, w, h);
	gCanvasPerfStats.clearRectUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::clearRect(double x, double y, double w, double h)
{
	clearRect(rounded(x), rounded(y), rounded(w), rounded(h));
}

void CanvasRenderingContext2D::fillRect(int x, int y, int w, int h)
{
	gTotalFillRect++;
	if (recordingPresentBatch()) {
		const std::int64_t started = nowUs();
		gCanvasPerfStats.fillRectCalls++;
		appendPresentFillRect(x, y, w, h, state_->fillStyle_);
		gCanvasPerfStats.fillRectUs += nowUs() - started;
		return;
	}
	const int overlay = gBackdropPrefix.active ? backdropOverlay(x, y, w, h, state_->fillStyle_, state_->globalAlpha_) : 0;
	if (overlay == 2) {
		gBackdropPrefix.surface->markDirty(x, y, x + w - 1, y + h - 1);
		markDrawDirty();
		return;
	}
	gBackdropPrefix.inOverlay = overlay == 1;
	auto *surface = drawingCanvas();
	gBackdropPrefix.inOverlay = false;
	if (!surface) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.fillRectCalls++;
	applyDrawState(*surface);
	surface->fillRect(x, y, w, h, state_->fillStyle_);
	gCanvasPerfStats.fillRectUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillRect(double x, double y, double w, double h)
{
	fillRect(rounded(x), rounded(y), rounded(w), rounded(h));
}

void CanvasRenderingContext2D::strokeRect(int x, int y, int w, int h)
{
	if (recordingPresentBatch()) {
		appendPresentStrokeRect(x, y, w, h, state_->strokeStyle_);
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	applyDrawState(*surface);
	surface->strokeRect(x, y, w, h, state_->strokeStyle_);
	markDrawDirty();
}

void CanvasRenderingContext2D::strokeRect(double x, double y, double w, double h)
{
	strokeRect(rounded(x), rounded(y), rounded(w), rounded(h));
}

void CanvasRenderingContext2D::fillCircle(int x, int y, int radius)
{
	if (recordingPresentBatch()) {
		const std::int64_t started = nowUs();
		gCanvasPerfStats.fillCircleCalls++;
		appendPresentFillCircle(x, y, radius, state_->fillStyle_);
		gCanvasPerfStats.fillCircleUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.fillCircleCalls++;
	applyDrawState(*surface);
	surface->fillCircle(x, y, radius, state_->fillStyle_);
	gCanvasPerfStats.fillCircleUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillCircle(double x, double y, double radius)
{
	fillCircle(rounded(x), rounded(y), rounded(radius));
}

void CanvasRenderingContext2D::strokeCircle(int x, int y, int radius)
{
	if (recordingPresentBatch()) {
		appendPresentStrokeCircle(x, y, radius, state_->strokeStyle_);
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	applyDrawState(*surface);
	surface->strokeCircle(x, y, radius, state_->strokeStyle_);
	markDrawDirty();
}

void CanvasRenderingContext2D::strokeCircle(double x, double y, double radius)
{
	strokeCircle(rounded(x), rounded(y), rounded(radius));
}

void CanvasRenderingContext2D::fillCircleRgb565(int x, int y, int radius, gea::framework::graphics::pixel::native_t color)
{
	if (recordingPresentBatch()) {
		const std::int64_t started = nowUs();
		gCanvasPerfStats.fillCircleCalls++;
		appendPresentFillCircle(x, y, radius, canvasRgb565(color));
		gCanvasPerfStats.fillCircleUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.fillCircleCalls++;
	applyDrawState(*surface);
	surface->fillCircle(x, y, radius, canvasRgb565(color));
	gCanvasPerfStats.fillCircleUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillCircleRgb565(double x, double y, double radius, gea::framework::graphics::pixel::native_t color)
{
	fillCircleRgb565(rounded(x), rounded(y), rounded(radius), color);
}

void CanvasRenderingContext2D::fillTriangleRgb565(int x0,
                                                  int y0,
                                                  int x1,
                                                  int y1,
                                                  int x2,
                                                  int y2,
                                                  gea::framework::graphics::pixel::native_t color)
{
	if (recordingPresentBatch()) {
		const std::int64_t started = nowUs();
		gCanvasPerfStats.fillTriangleCalls++;
		appendPresentFillTriangle(x0, y0, x1, y1, x2, y2, canvasRgb565(color));
		gCanvasPerfStats.fillTriangleUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.fillTriangleCalls++;
	applyDrawState(*surface);
	surface->fillTriangle(x0, y0, x1, y1, x2, y2, canvasRgb565(color));
	gCanvasPerfStats.fillTriangleUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillTriangleRgb565(double x0,
                                                  double y0,
                                                  double x1,
                                                  double y1,
                                                  double x2,
                                                  double y2,
                                                  gea::framework::graphics::pixel::native_t color)
{
	fillTriangleRgb565(rounded(x0), rounded(y0), rounded(x1), rounded(y1), rounded(x2), rounded(y2), color);
}

void CanvasRenderingContext2D::fillTrianglesRgb565Sorted(const CanvasNumericArrayView &x0s,
                                                         const CanvasNumericArrayView &y0s,
                                                         const CanvasNumericArrayView &x1s,
                                                         const CanvasNumericArrayView &y1s,
                                                         const CanvasNumericArrayView &x2s,
                                                         const CanvasNumericArrayView &y2s,
                                                         const CanvasNumericArrayView &colors,
                                                         const CanvasNumericArrayView &order,
                                                         int count)
{
	const std::size_t sourceSize = std::min({x0s.size(), y0s.size(), x1s.size(), y1s.size(), x2s.size(), y2s.size(), colors.size()});
	std::size_t limit = std::min(sourceSize, order.size());
	if (count >= 0) limit = std::min(limit, static_cast<std::size_t>(count));
	if (limit == 0) return;
	if (recordingPresentBatch()) {
		const std::int64_t started = nowUs();
		gCanvasPerfStats.fillTriangleCalls += static_cast<int>(limit);
		appendPresentTriangles(x0s, y0s, x1s, y1s, x2s, y2s, colors, order, count);
		gCanvasPerfStats.fillTriangleUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.fillTriangleCalls += static_cast<int>(limit);
	applyDrawState(*surface);
	for (std::size_t i = 0; i < limit; i++) {
		const std::int64_t rawIndex = order.truncated(i);
		const std::size_t o = rawIndex >= 0 && static_cast<std::size_t>(rawIndex) < sourceSize
			? static_cast<std::size_t>(rawIndex)
			: 0;
		surface->fillTriangle(x0s[o], y0s[o], x1s[o], y1s[o], x2s[o], y2s[o],
		                      gea::framework::graphics::pixel::nativeFromRrggbbaa(colors.truncated(o)));
	}
	gCanvasPerfStats.fillTriangleUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::int32_t> &xs,
                                                 const std::vector<std::int32_t> &ys,
                                                 int radius,
                                                 const std::vector<gea::framework::graphics::pixel::native_t> &colors)
{
	auto *surface = drawingCanvas();
	if (!surface || radius <= 0) return;
	const std::int64_t started = nowUs();
	std::size_t count = xs.size() < ys.size() ? xs.size() : ys.size();
	if (colors.size() < count) count = colors.size();
	gCanvasPerfStats.fillCircleCalls += static_cast<int>(count);
	applyDrawState(*surface);
	for (std::size_t i = 0; i < count; i++) {
		surface->fillCircle(xs[i], ys[i], radius, canvasRgb565(colors[i]));
	}
	gCanvasPerfStats.fillCircleUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::uint16_t> &xs,
                                                 const std::vector<std::uint16_t> &ys,
                                                 int radius,
                                                 const std::vector<gea::framework::graphics::pixel::native_t> &colors,
                                                 int countArg)
{
	if (recordingPresentBatch()) {
		const std::int64_t started = nowUs();
		std::size_t count = xs.size() < ys.size() ? xs.size() : ys.size();
		if (colors.size() < count) count = colors.size();
		if (countArg >= 0 && static_cast<std::size_t>(countArg) < count) count = static_cast<std::size_t>(countArg);
		gCanvasPerfStats.fillCircleCalls += static_cast<int>(count);
		appendPresentCircles(xs, ys, radius, colors, static_cast<int>(count));
		gCanvasPerfStats.fillCircleUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface || radius <= 0) return;
	std::size_t count = xs.size() < ys.size() ? xs.size() : ys.size();
	if (colors.size() < count) count = colors.size();
	if (countArg >= 0 && static_cast<std::size_t>(countArg) < count) count = static_cast<std::size_t>(countArg);
	const std::int64_t started = nowUs();
	gCanvasPerfStats.fillCircleCalls += static_cast<int>(count);
	applyDrawState(*surface);
	surface->fillCirclesRgb565(xs.data(), ys.data(), static_cast<int>(count), radius, colors.data());
	gCanvasPerfStats.fillCircleUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::uint16_t> &xs,
                                                 const std::vector<std::uint16_t> &ys,
                                                 int radius,
                                                 const std::vector<gea::framework::graphics::pixel::NativeColor> &colors,
                                                 int countArg)
{
	if (recordingPresentBatch()) {
		const std::int64_t started = nowUs();
		std::size_t count = xs.size() < ys.size() ? xs.size() : ys.size();
		if (colors.size() < count) count = colors.size();
		if (countArg >= 0 && static_cast<std::size_t>(countArg) < count) count = static_cast<std::size_t>(countArg);
		gCanvasPerfStats.fillCircleCalls += static_cast<int>(count);
		appendPresentCircles(xs, ys, radius, colors, static_cast<int>(count));
		gCanvasPerfStats.fillCircleUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface || radius <= 0) return;
	std::size_t count = xs.size() < ys.size() ? xs.size() : ys.size();
	if (colors.size() < count) count = colors.size();
	if (countArg >= 0 && static_cast<std::size_t>(countArg) < count) count = static_cast<std::size_t>(countArg);
	const std::int64_t started = nowUs();
	gCanvasPerfStats.fillCircleCalls += static_cast<int>(count);
	std::vector<gea::framework::graphics::pixel::native_t> nativeColors;
	nativeColors.reserve(count);
	for (std::size_t i = 0; i < count; ++i) nativeColors.push_back(colors[i].value);
	applyDrawState(*surface);
	surface->fillCirclesRgb565(xs.data(), ys.data(), static_cast<int>(count), radius, nativeColors.data());
	gCanvasPerfStats.fillCircleUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::int32_t> &xs,
                                                 const std::vector<std::int32_t> &ys,
                                                 int radius,
                                                 gea::framework::graphics::pixel::native_t color)
{
	auto *surface = drawingCanvas();
	if (!surface || radius <= 0) return;
	const std::int64_t started = nowUs();
	const std::size_t count = xs.size() < ys.size() ? xs.size() : ys.size();
	gCanvasPerfStats.fillCircleCalls += static_cast<int>(count);
	applyDrawState(*surface);
	for (std::size_t i = 0; i < count; i++) {
		surface->fillCircle(xs[i], ys[i], radius, canvasRgb565(color));
	}
	gCanvasPerfStats.fillCircleUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::uint16_t> &xs,
                                                 const std::vector<std::uint16_t> &ys,
                                                 int radius,
                                                 gea::framework::graphics::pixel::native_t color)
{
	if (recordingPresentBatch()) {
		const std::int64_t started = nowUs();
		const std::size_t count = xs.size() < ys.size() ? xs.size() : ys.size();
		gCanvasPerfStats.fillCircleCalls += static_cast<int>(count);
		appendPresentCirclesUniform(xs, ys, radius, canvasRgb565(color));
		gCanvasPerfStats.fillCircleUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface || radius <= 0) return;
	const std::size_t count = xs.size() < ys.size() ? xs.size() : ys.size();
	const std::int64_t started = nowUs();
	gCanvasPerfStats.fillCircleCalls += static_cast<int>(count);
	applyDrawState(*surface);
	surface->fillCirclesRgb565Uniform(xs.data(), ys.data(), static_cast<int>(count), radius, canvasRgb565(color));
	gCanvasPerfStats.fillCircleUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::beginPath()
{
	state_->hasArc_ = false;
	state_->pathX_.clear();
	state_->pathY_.clear();
	state_->pathStarts_.clear();
	state_->pathClosed_ = false;
}

void CanvasRenderingContext2D::arc(double x, double y, double radius, double, double)
{
	state_->arcX_ = x;
	state_->arcY_ = y;
	state_->arcRadius_ = radius;
	state_->hasArc_ = true;
}

void CanvasRenderingContext2D::moveTo(double x, double y)
{
	// Standard canvas semantics: moveTo starts a NEW subpath (it does not clear
	// the path — beginPath does). This lets one path hold many rings.
	state_->pathStarts_.push_back(static_cast<int>(state_->pathX_.size()));
	state_->pathX_.push_back(x);
	state_->pathY_.push_back(y);
	state_->pathClosed_ = false;
}

void CanvasRenderingContext2D::lineTo(double x, double y)
{
	if (state_->pathX_.empty()) moveTo(x, y);
	else {
		state_->pathX_.push_back(x);
		state_->pathY_.push_back(y);
	}
}

void CanvasRenderingContext2D::closePath()
{
	state_->pathClosed_ = true;
}

void CanvasRenderingContext2D::fill()
{
	prepareBitmapOnlyDraw();
	// Batch-aware (mirrors fillRect): when recording a present batch the spans
	// are appended as present commands so they actually reach the display; only
	// outside a batch do we draw straight to the surface. (The app composites
	// the map inside beginBatch/endBatch, so direct draws would never present.)
	const bool rec = recordingPresentBatch();
	auto *surface = rec ? canvas() : drawingCanvas();
	if (!surface) return;
	if (!rec) applyDrawState(*surface);
	if (state_->hasArc_) {
		const int cx = rounded(state_->arcX_);
		const int cy = rounded(state_->arcY_);
		const int r = rounded(state_->arcRadius_);
		if (rec) appendPresentFillCircle(cx, cy, r, state_->fillStyle_);
		else {
			surface->fillCircle(cx, cy, r, state_->fillStyle_);
			markDrawDirty();
		}
		return;
	}
	const std::size_t n = state_->pathX_.size();
	if (n < 3 || state_->pathStarts_.empty()) return;

	// Even-odd scanline fill over all subpaths (each implicitly closed). Unlike
	// a triangle fan (convex only), this fills arbitrary concave shapes AND
	// holes — coastlines, lakes-with-islands, building courtyards. Inside spans
	// emit as 1px fillRects.
	double minYf = state_->pathY_[0];
	double maxYf = state_->pathY_[0];
	for (std::size_t i = 1; i < n; i++) {
		if (state_->pathY_[i] < minYf) minYf = state_->pathY_[i];
		if (state_->pathY_[i] > maxYf) maxYf = state_->pathY_[i];
	}
	const int yTop = std::max(0, static_cast<int>(std::floor(minYf)));
	const int yBot = std::min(surface->height() - 1, static_cast<int>(std::ceil(maxYf)));
	const std::size_t nStarts = state_->pathStarts_.size();
	static std::vector<double> nodes;
	for (int y = yTop; y <= yBot; y++) {
		const double yc = y + 0.5;
		nodes.clear();
		for (std::size_t s = 0; s < nStarts; s++) {
			const std::size_t a = static_cast<std::size_t>(state_->pathStarts_[s]);
			const std::size_t b = (s + 1 < nStarts) ? static_cast<std::size_t>(state_->pathStarts_[s + 1]) : n;
			if (b - a < 2) continue;
			for (std::size_t i = a; i < b; i++) {
				const std::size_t j = (i + 1 < b) ? i + 1 : a;  // close the ring
				const double yi = state_->pathY_[i];
				const double yj = state_->pathY_[j];
				if ((yi < yc && yj >= yc) || (yj < yc && yi >= yc)) {
					const double t = (yc - yi) / (yj - yi);
					nodes.push_back(state_->pathX_[i] + t * (state_->pathX_[j] - state_->pathX_[i]));
				}
			}
		}
		if (nodes.size() < 2) continue;
		std::sort(nodes.begin(), nodes.end());
		for (std::size_t k = 0; k + 1 < nodes.size(); k += 2) {
			const int xa = static_cast<int>(std::lround(nodes[k]));
			const int xb = static_cast<int>(std::lround(nodes[k + 1]));
			if (xb > xa) {
				if (rec) appendPresentFillRect(xa, y, xb - xa, 1, state_->fillStyle_);
				else surface->fillRect(xa, y, xb - xa, 1, state_->fillStyle_);
			}
		}
	}
	if (!rec) markDrawDirty();
}

void CanvasRenderingContext2D::stroke()
{
	prepareBitmapOnlyDraw();
	const bool rec = recordingPresentBatch();
	auto *surface = rec ? canvas() : drawingCanvas();
	if (!surface) return;
	if (!rec) applyDrawState(*surface);
	if (state_->hasArc_) {
		const int cx = rounded(state_->arcX_);
		const int cy = rounded(state_->arcY_);
		const int r = rounded(state_->arcRadius_);
		if (rec) appendPresentStrokeCircle(cx, cy, r, state_->strokeStyle_);
		else {
			surface->strokeCircle(cx, cy, r, state_->strokeStyle_);
			markDrawDirty();
		}
		return;
	}
	const std::size_t n = state_->pathX_.size();
	if (n < 2 || state_->pathStarts_.empty()) return;
	// Honor lineWidth: every segment is an oriented quad (two triangles), with a
	// round disc at each joint/cap for widths ≥ ~2px — roads, casings, rivers.
	// Always quad (not Bresenham) so it has a present-command representation.
	const double half = std::max(0.5, state_->lineWidth_ * 0.5);
	const std::size_t nStarts = state_->pathStarts_.size();
	for (std::size_t s = 0; s < nStarts; s++) {
		const std::size_t a = static_cast<std::size_t>(state_->pathStarts_[s]);
		const std::size_t b = (s + 1 < nStarts) ? static_cast<std::size_t>(state_->pathStarts_[s + 1]) : n;
		if (b - a < 2) continue;
		const std::size_t lastSeg = state_->pathClosed_ ? b : b - 1;
		for (std::size_t i = a; i < lastSeg; i++) {
			const std::size_t j = (i + 1 < b) ? i + 1 : a;  // wrap when closed
			const double dx = state_->pathX_[j] - state_->pathX_[i];
			const double dy = state_->pathY_[j] - state_->pathY_[i];
			const double len = std::sqrt(dx * dx + dy * dy);
			if (len < 1e-6) continue;
			const double px = -dy / len * half;  // perpendicular offset
			const double py = dx / len * half;
			const int ax0 = rounded(state_->pathX_[i] + px), ay0 = rounded(state_->pathY_[i] + py);
			const int ax1 = rounded(state_->pathX_[i] - px), ay1 = rounded(state_->pathY_[i] - py);
			const int bx0 = rounded(state_->pathX_[j] + px), by0 = rounded(state_->pathY_[j] + py);
			const int bx1 = rounded(state_->pathX_[j] - px), by1 = rounded(state_->pathY_[j] - py);
			if (rec) {
				appendPresentFillTriangle(ax0, ay0, ax1, ay1, bx1, by1, state_->strokeStyle_);
				appendPresentFillTriangle(ax0, ay0, bx1, by1, bx0, by0, state_->strokeStyle_);
			} else {
				surface->fillTriangle(ax0, ay0, ax1, ay1, bx1, by1, state_->strokeStyle_);
				surface->fillTriangle(ax0, ay0, bx1, by1, bx0, by0, state_->strokeStyle_);
			}
		}
		if (half >= 1.0) {
			const int r = rounded(half);
			for (std::size_t i = a; i < b; i++) {
				const int cx = rounded(state_->pathX_[i]);
				const int cy = rounded(state_->pathY_[i]);
				if (rec) appendPresentFillCircle(cx, cy, r, state_->strokeStyle_);
				else surface->fillCircle(cx, cy, r, state_->strokeStyle_);
			}
		}
	}
	if (!rec) markDrawDirty();
}

void CanvasRenderingContext2D::fillText(const std::string &text, int x, int y)
{
	prepareBitmapOnlyDraw();
	if (recordingPresentBatch()) {
		const std::int64_t started = nowUs();
		gCanvasPerfStats.fillTextCalls++;
		appendPresentFillText(text, x, y, state_->fillStyle_);
		gCanvasPerfStats.fillTextUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface || text.empty()) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.fillTextCalls++;
	applyDrawState(*surface);
	if (state_->fontFamilyId_ >= 0) surface->drawTextFontFamily(text.c_str(), x, y, state_->fillStyle_, state_->fontFamilyId_, state_->fontSizePx_);
	else surface->drawText(text.c_str(), x, y, state_->fillStyle_, state_->fontScale_);
	gCanvasPerfStats.fillTextUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillText(const std::string &text, double x, double y)
{
	prepareBitmapOnlyDraw();
	fillText(text, rounded(x), rounded(y));
}


// A frame that starts with one opaque image covering the whole display canvas
// (a scene illustration under the UI) may find it already in the draw buffer:
// true when the display put it there, so the blit can be skipped. Images whose
// pixels can change under the same pointer (app buffers, animations) never are.
static bool backdropAlreadyDrawn(gea::framework::graphics::Canvas &surface, int imageId,
                                 const gea::framework::graphics::pixel::native_t *pixels,
                                 const std::uint8_t *alpha, int srcW, int srcH, int dx, int dy,
                                 bool *candidate)
{
	*candidate = false;
	// Under an app clip the draw covers only the clip: it is not the frame's
	// backdrop, and the buffer must keep the pixels outside it.
	if (appClipActive(&surface)) return false;
#if defined(ESP_PLATFORM) && !GEA_PIXEL_FORMAT_IS_8888 && !GEA_PIXEL_FORMAT_IS_GRAY
	if (!gea_display_backdrop) return false;
	if (alpha || surface.globalAlpha() != 255) return false;
	if (&surface != gea::platform::display::Display::canvas()) return false;
	if (dx > 0 || dy > 0 || dx + srcW < surface.width() || dy + srcH < surface.height()) return false;
	int x0, y0, x1, y1;
	if (surface.dirty(&x0, &y0, &x1, &y1)) return false;  // not the frame's first draw
	auto &images = gea::framework::graphics::ImageStore::instance();
	if (images.isAnimated(imageId) || images.pixelsMayChange(pixels)) return false;
	*candidate = true;
	return gea_display_backdrop(imageId, pixels, srcW, srcH, dx, dy);
#else
	(void)surface; (void)imageId; (void)pixels; (void)alpha; (void)srcW; (void)srcH; (void)dx; (void)dy; (void)candidate;
	return false;
#endif
}

void CanvasRenderingContext2D::drawImage(int imageId, int dx, int dy)
{
	prepareBitmapOnlyDraw();
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int srcW = images.width(imageId);
	const int srcH = images.height(imageId);
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(imageId);
	if (!pixels || srcW <= 0 || srcH <= 0) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.drawImageCalls++;
	if (recordingPresentBatch()) {
		appendPresentDrawImage(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, imageId);
		gCanvasPerfStats.drawImageUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	applyDrawState(*surface);
	const std::uint8_t *alpha = images.currentAlpha(imageId);
	bool backdropCandidate = false;
	if (backdropAlreadyDrawn(*surface, imageId, pixels, alpha, srcW, srcH, dx, dy, &backdropCandidate)) {
		surface->markDirty(0, 0, surface->width() - 1, surface->height() - 1);
		gBackdropPrefix = BackdropPrefix{};
		gBackdropPrefix.active = true;
		gBackdropPrefix.imageInBuffer = true;
		gBackdropPrefix.surface = surface;
		gBackdropPrefix.pixels = pixels;
		gBackdropPrefix.srcW = srcW;
		gBackdropPrefix.srcH = srcH;
		gBackdropPrefix.dx = dx;
		gBackdropPrefix.dy = dy;
		gCanvasPerfStats.drawImageUs += nowUs() - started;
		markDrawDirty();
		return;
	}
	if (backdropCandidate) {
		// Drawn here, but its rectangles are still reported so the display can
		// build the composite for later frames.
		gBackdropPrefix = BackdropPrefix{};
		gBackdropPrefix.active = true;
		gBackdropPrefix.surface = surface;
	}
	surface->drawImage(pixels, alpha, srcW, srcH, dx, dy);
	gCanvasPerfStats.drawImageUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::drawImage(int imageId, double dx, double dy)
{
	prepareBitmapOnlyDraw();
	drawImage(imageId, rounded(dx), rounded(dy));
}

void CanvasRenderingContext2D::drawPixelRows(const gea::framework::graphics::pixel::native_t *pixels, int stride, int width, int height, int dx, int dy)
{
	prepareBitmapOnlyDraw();
	if (!pixels || width <= 0 || height <= 0 || stride < width) return;
	const std::uint8_t previousAlpha = state_->globalAlpha_;
	state_->globalAlpha_ = 255;
	if (recordingPresentBatch()) {
		for (int row = 0; row < height; ++row)
			appendPresentDrawImage(pixels + static_cast<std::size_t>(row) * static_cast<std::size_t>(stride), nullptr, width, 1, dx, dy + row);
	} else if (auto *surface = drawingCanvas()) {
		applyDrawState(*surface);
		for (int row = 0; row < height; ++row)
			surface->drawImage(pixels + static_cast<std::size_t>(row) * static_cast<std::size_t>(stride), nullptr, width, 1, dx, dy + row);
		markDrawDirty();
	}
	state_->globalAlpha_ = previousAlpha;
}

void CanvasRenderingContext2D::putImage(int imageId, int dx, int dy)
{
	prepareBitmapOnlyDraw();
	// putImageData replaces the destination pixels: globalAlpha does not apply.
	const std::uint8_t previousAlpha = state_->globalAlpha_;
	state_->globalAlpha_ = 255;
	drawImage(imageId, dx, dy);
	state_->globalAlpha_ = previousAlpha;
}

void CanvasRenderingContext2D::putImage(int imageId, int dx, int dy, int dw, int dh, bool bilinearBlocks)
{
	// drawImageData: putImage scaled. The image is opaque; a globalAlpha below 1
	// shows it at that alpha over a backdrop of the fillStyle colour, mixed in
	// before the scale (a fade: full draws and draws under a clip match).
	const std::uint8_t previousAlpha = state_->globalAlpha_;
	state_->imageTint_ = static_cast<std::uint8_t>(255 - previousAlpha);
	state_->imageTintColor_ = state_->fillStyle_;
	state_->pixelDouble_ = previousAlpha == 255;
	state_->bilinearBlocks_ = bilinearBlocks && previousAlpha == 255;
	state_->globalAlpha_ = 255;
	drawImage(imageId, dx, dy, dw, dh);
	state_->globalAlpha_ = previousAlpha;
	state_->imageTint_ = 0;
	state_->pixelDouble_ = false;
	state_->bilinearBlocks_ = false;
}
void CanvasRenderingContext2D::drawImage(int imageId, int dx, int dy, int dw, int dh)
{
	prepareBitmapOnlyDraw();
	gTotalDrawImage++;
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int srcW = images.width(imageId);
	const int srcH = images.height(imageId);
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(imageId);
	if (!pixels || srcW <= 0 || srcH <= 0) { gTotalDrawImageNullPixels++; return; }
	const std::int64_t started = nowUs();
	gCanvasPerfStats.drawImageCalls++;
	if (recordingPresentBatch()) {
		appendPresentDrawImageScaled(imageId, pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh);
		gCanvasPerfStats.drawImageUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	applyDrawState(*surface);
	surface->setImageTint(state_->imageTintColor_, state_->imageTint_);
	surface->drawImage(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh, state_->pixelDouble_, state_->bilinearBlocks_);
	surface->setImageTint(0, 0);
	gCanvasPerfStats.drawImageUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::drawImage(int imageId, double dx, double dy, double dw, double dh)
{
	prepareBitmapOnlyDraw();
	drawImage(imageId, rounded(dx), rounded(dy), rounded(dw), rounded(dh));
}

// Measuring reads font metrics only. Asking for a drawing surface here would
// replay the batch recorded so far and drop it off the display present path.
double CanvasRenderingContext2D::measureTextInkCenter(const std::string &text)
{
	return static_cast<double>(
		gea::framework::graphics::Canvas::measureTextInkCenterFontFamily(text.c_str(), state_->fontFamilyId_, state_->fontSizePx_));
}

double CanvasRenderingContext2D::measureText(const std::string &text)
{
	return static_cast<double>(
		gea::framework::graphics::Canvas::measureTextFontFamily(text.c_str(), state_->fontFamilyId_, state_->fontSizePx_));
}

void CanvasRenderingContext2D::drawImageCircle(int imageId, int dx, int dy, int dw, int dh)
{
	prepareBitmapOnlyDraw();
	gTotalDrawImage++;
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int srcW = images.width(imageId);
	const int srcH = images.height(imageId);
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(imageId);
	if (!pixels || srcW <= 0 || srcH <= 0 || dw <= 0 || dh <= 0) { gTotalDrawImageNullPixels++; return; }
	const std::int64_t started = nowUs();
	gCanvasPerfStats.drawImageCalls++;
	const int radius = (dw < dh ? dw : dh) / 2;
	if (recordingPresentBatch()) {
		appendPresentDrawImageScaled(imageId, pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh, radius);
		gCanvasPerfStats.drawImageUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	applyDrawState(*surface);
	surface->drawImageRounded(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh, radius, radius,
	                          radius, radius);
	gCanvasPerfStats.drawImageUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::drawImageCircle(int imageId, double dx, double dy, double dw, double dh)
{
	prepareBitmapOnlyDraw();
	drawImageCircle(imageId, rounded(dx), rounded(dy), rounded(dw), rounded(dh));
}

void CanvasRenderingContext2D::drawImageRotated90CW(int imageId, int dx, int dy, int dw, int dh)
{
	prepareBitmapOnlyDraw();
	gTotalDrawImage++;
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int srcW = images.width(imageId);
	const int srcH = images.height(imageId);
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(imageId);
	if (!pixels || srcW <= 0 || srcH <= 0 || dw <= 0 || dh <= 0) { gTotalDrawImageNullPixels++; return; }
	const std::int64_t started = nowUs();
	gCanvasPerfStats.drawImageCalls++;
	if (recordingPresentBatch()) {
		appendPresentDrawImageRotated90CW(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh);
		gCanvasPerfStats.drawImageUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	applyDrawState(*surface);
	surface->drawImageRotated90CW(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh);
	gCanvasPerfStats.drawImageUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::drawImageRotated90CW(int imageId, double dx, double dy, double dw, double dh)
{
	prepareBitmapOnlyDraw();
	drawImageRotated90CW(imageId, rounded(dx), rounded(dy), rounded(dw), rounded(dh));
}

void CanvasRenderingContext2D::drawImageTiledX(int imageId, int dx, int dy, int width)
{
	prepareBitmapOnlyDraw();
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int srcW = images.width(imageId);
	const int srcH = images.height(imageId);
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(imageId);
	if (!pixels || srcW <= 0 || srcH <= 0 || width <= 0) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.drawImageCalls++;
	if (recordingPresentBatch()) {
		appendPresentDrawImageTiledX(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, width);
		gCanvasPerfStats.drawImageUs += nowUs() - started;
		return;
	}
	auto *surface = drawingCanvas();
	if (!surface) return;
	applyDrawState(*surface);
	surface->drawImageTiledX(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, width);
	gCanvasPerfStats.drawImageUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::drawImageTiledX(int imageId, double dx, double dy, double width)
{
	prepareBitmapOnlyDraw();
	drawImageTiledX(imageId, rounded(dx), rounded(dy), rounded(width));
}

void CanvasRenderingContext2D::pushClip(int x, int y, int w, int h)
{
	if (gBackdropPrefix.active) endBackdropPrefix();
	auto *surface = drawingCanvas();
	if (!surface || gAppClipDepth >= kMaxAppClips) return;
	surface->pushClip(x, y, w, h);
	if (gAppClipDepth == 0 && nodeId_ >= 0) noteClipDamage(nodeId_, x, y, w, h);
	gAppClips[gAppClipDepth++] = surface;
}

void CanvasRenderingContext2D::storeBackground(int x, int y, int w, int h)
{
	if (gBackdropPrefix.active) endBackdropPrefix();
	auto *surface = drawingCanvas();
	if (!surface || nodeId_ < 0) return;
	auto *copy = backgroundFor(nodeId_, surface->width(), surface->height());
	if (!copy) return;
	int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
	copyBackground(*surface, copy, x, y, w, h, false, &x0, &y0, &x1, &y1);
}

void CanvasRenderingContext2D::restoreBackground(int x, int y, int w, int h)
{
	if (gBackdropPrefix.active) endBackdropPrefix();
	auto *surface = drawingCanvas();
	if (!surface || nodeId_ < 0) return;
	if (!gBackground.pixels || gBackground.nodeId != nodeId_ || gBackground.width != surface->width() ||
	    gBackground.height != surface->height())
		return;
	int x0 = 0, y0 = 0, x1 = -1, y1 = -1;
	if (!copyBackground(*surface, gBackground.pixels, x, y, w, h, true, &x0, &y0, &x1, &y1)) return;
	surface->markDirty(x0, y0, x1, y1);
	markDrawDirty();
}

void CanvasRenderingContext2D::releaseBackground(int nodeId)
{
	if (gBackground.nodeId == nodeId) freeBackground();
}

bool CanvasRenderingContext2D::takeClipDamage(int nodeId, int boxes[][4], int *count)
{
	*count = 0;
	ClipDamage *entry = clipDamageFor(nodeId, false);
	if (!entry) return false;
	const bool exact = !entry->unclipped && entry->count > 0;
	if (exact) {
		for (int i = 0; i < entry->count; i++)
			for (int k = 0; k < 4; k++) boxes[i][k] = entry->boxes[i][k];
		*count = entry->count;
	}
	entry->count = 0;
	entry->unclipped = false;
	return exact;
}

void CanvasRenderingContext2D::popClip()
{
	if (gAppClipDepth <= 0) return;
	gAppClips[--gAppClipDepth]->popClip();
}

void CanvasRenderingContext2D::flush()
{
	if (gBackdropPrefix.active) endBackdropPrefix();
	if (nodeId_ < 0) return;
	if (auto *surface = canvas()) dropAppClips(surface);
	if (!Tree::instance().isDisplayBackedCanvas(nodeId_)) {
		markDirty();
		return;
	}
	gea::platform::display::Display::flush();
}

void CanvasRenderingContext2D::prepareBitmapOnlyDraw()
{
	if (state_->presentRecording_ && nodeId_ >= 0 && !Tree::instance().isDisplayBackedCanvas(nodeId_))
		(void)drawingCanvas();
}

bool CanvasRenderingContext2D::retainNumericBatch()
{
	if (nodeId_ < 0 || state_->presentCommandCount_ == 0)
		return false;
	const auto &node = Tree::instance().node(nodeId_);
	if (!retainedCanvasStyleEligible(node) || node.layout.width <= 0 || node.layout.height <= 0)
		return false;
	const auto *destination = gea::platform::display::Display::canvas();
#if GEA_PIXEL_STORAGE_PACKED
	return false;
#else
	if (!destination || destination->scrollRegionH() > 0)
		return false;
#if GEA_EMBEDDED_DISPLAY_ROTATE_LANDSCAPE
	if (destination->isLandscapeRotated())
		return false;
#endif
#endif
	for (std::size_t index = 0; index < state_->presentCommandCount_; ++index)
	{
		switch (state_->presentCommands_[index].type)
		{
		case CanvasPresentCommandType::Clear:
		case CanvasPresentCommandType::FillRectRgb565:
		case CanvasPresentCommandType::StrokeRectRgb565:
		case CanvasPresentCommandType::FillTriangleRgb565:
		case CanvasPresentCommandType::FillCircleRgb565:
		case CanvasPresentCommandType::StrokeCircleRgb565:
		case CanvasPresentCommandType::FillCirclesRgb565:
		case CanvasPresentCommandType::FillTrianglesRgb565:
			break;
		default:
			return false;
		}
	}
	auto commands = displayPresentCommands();
	if (!state_->pendingRetainedFrame_)
		state_->pendingRetainedFrame_ = std::make_shared<gea::framework::display_present::Frame>();
	auto frame = state_->pendingRetainedFrame_;
	if (!gea::framework::display_present::extractFrame(commands.data(), commands.size(), *frame, true) ||
		!gea::framework::display_present::frameHasOpaqueBase(*frame, node.layout.width, node.layout.height))
		return false;
	using namespace gea::framework::display_present;
	Rect damage;
	const Frame *previous =
		state_->retainedWidth_ == node.layout.width && state_->retainedHeight_ == node.layout.height
			? state_->retainedFrame_.get()
			: nullptr;
	state_->retainedBatchChanged_ =
		dirtyRects(previous, *frame, &damage, 1, node.layout.width, node.layout.height) != 0;
	if (state_->retainedBatchChanged_)
	{
		// Keep one conservative pixel halo inside the canvas. Accumulate against
		// earlier batches that have not reached the display yet, even if a later
		// batch is identical to the most recently committed command frame.
		damage = clampAndAlign({damage.x0 - 1, damage.y0 - 1, damage.x1 + 1, damage.y1 + 1},
							   node.layout.width, node.layout.height);
		const Rect pending{state_->retainedDamageX0_, state_->retainedDamageY0_, state_->retainedDamageX1_,
						   state_->retainedDamageY1_};
		if (gea::framework::display_present::valid(pending))
			damage = unite(pending, damage);
		state_->retainedDamageX0_ = damage.x0;
		state_->retainedDamageY0_ = damage.y0;
		state_->retainedDamageX1_ = damage.x1;
		state_->retainedDamageY1_ = damage.y1;
	}
	state_->pendingRetainedFrame_ = std::move(state_->retainedFrame_);
	state_->retainedFrame_ = std::move(frame);
	state_->retainedWidth_ = node.layout.width;
	state_->retainedHeight_ = node.layout.height;
	return true;
}

void CanvasRenderingContext2D::beginBatch()
{
	gTotalBeginBatch++;
	gCanvasPerfStats.batchBeginCalls++;
	state_->batchDepth_++;
	if (state_->batchDepth_ != 1)
		return;
	state_->batchDirty_ = false;
	resetPresentCommands();
	// Re-evaluate display-backed eligibility every frame without binding the
	// display canvas: command-recorded batches do not need a framebuffer until
	// they fall back to replay. This avoids expensive target-side preservation
	// on double-buffered panels.
	if (nodeId_ >= 0 && Tree::instance().markDisplayBackedCanvas(nodeId_))
	{
		state_->presentRecording_ = true;
		state_->batchCanvas_ = nullptr;
		return;
	}
	// An old display-backed slot must leave that mode after eligibility changes.
	// Owned/retained slots need no pixels until an operation demands fallback.
	if (nodeId_ >= 0 && Tree::instance().isDisplayBackedCanvas(nodeId_))
		Tree::instance().ensureCanvas(nodeId_);
	state_->presentRecording_ = true;
	state_->batchCanvas_ = nullptr;
}

void CanvasRenderingContext2D::endBatch()
{
	gTotalEndBatch++;
	gCanvasPerfStats.batchEndCalls++;
	if (state_->batchDepth_ <= 0)
		return;
	state_->batchDepth_--;
	if (state_->batchDepth_ > 0)
		return;
	state_->batchCanvas_ = nullptr;
	if (state_->batchDirty_ && nodeId_ >= 0)
	{
		if (Tree::instance().isDisplayBackedCanvas(nodeId_))
		{
			const std::int64_t started = nowUs();
			gCanvasPerfStats.batchFlushCalls++;
			bool presented = false;
			if (state_->presentRecording_)
				presented = presentBatch();
			if (presented)
			{
				Tree::instance().clearNodeDisplayCommandDirty(nodeId_);
			}
			if (!presented)
			{
				// Replay+flush paints the OFF-SCREEN composed buffer over the
				// scanout — when this interleaves with a double-buffered present
				// path the screen alternates fresh/stale frames (flicker).
				// Loud while diagnosing that exact symptom.
				static int replayFalls = 0;
				replayFalls++;
				if ((replayFalls & 7) == 1)
					std::printf("[canvas] presentBatch REJECTED -> replay+flush (#%d)\n", replayFalls);
				state_->presentRecording_ = false;
				auto *surface = canvas();
				if (surface)
					replayPresentBatchToCanvas(*surface);
				gea::platform::display::Display::flush();
			}
			gCanvasPerfStats.batchFlushUs += nowUs() - started;
		}
		else
		{
			const bool retained = state_->presentRecording_ && retainNumericBatch();
			if (state_->presentRecording_ && !retained)
			{
				auto *surface = canvas();
				if (surface)
					replayPresentBatchToCanvas(*surface);
			}
			if (!retained || state_->retainedBatchChanged_ ||
				state_->retainedDamageX0_ <= state_->retainedDamageX1_)
			{
				// A batch is presented whole: outside any clip, it is not clip damage.
				if (gAppClipDepth == 0)
					if (ClipDamage *entry = clipDamageFor(nodeId_, false)) entry->unclipped = true;
				Tree::instance().markCanvasDirty(nodeId_);
			}
		}
	}
	resetPresentCommands();
	state_->presentRecording_ = false;
	state_->batchDirty_ = false;
}

void CanvasRenderer::record(const Node &node)
{
	const Node *nodes = Tree::instance().nodes();
	const int id = static_cast<int>(&node - nodes);
	if (Tree::instance().isDisplayBackedCanvas(id))
		return;

	if (CanvasRenderingContext2D::hasRetainedCanvas(id))
	{
		if (retainedCanvasStyleEligible(node) &&
			node.layout.width == CanvasRenderingContext2D::stateFor(id)->retainedWidth_ &&
			node.layout.height == CanvasRenderingContext2D::stateFor(id)->retainedHeight_)
		{
			DisplayCommand *cmd = DisplayList::instance().append();
			if (!cmd)
				return;
			cmd->type = DisplayCommandType::ReplayCanvasBatch;
			cmd->bx = node.layout.x;
			cmd->by = node.layout.y;
			cmd->bw = node.layout.width;
			cmd->bh = node.layout.height;
			cmd->canvasBatch = {static_cast<int16_t>(id),
								node.layout.x,
								node.layout.y,
								node.layout.width,
								node.layout.height,
								CanvasRenderingContext2D::stateFor(id)->identity_};
			return;
		}
		CanvasRenderingContext2D::materializeRetainedCanvas(id);
	}

	const auto *surface = Tree::instance().canvas(id);
	if (!surface || !surface->pixels() || surface->width() <= 0 || surface->height() <= 0)
		return;

	DisplayCommand *cmd = DisplayList::instance().append();
	if (!cmd)
		return;
	cmd->bx = node.layout.x;
	cmd->by = node.layout.y;
	cmd->bw = node.layout.width;
	cmd->bh = node.layout.height;
#if !GEA_PIXEL_STORAGE_PACKED
	// A bitmap smaller than its box (Tree::ensureCanvas: width/height attributes
	// a whole factor below the layout size) is shown scaled up to the box.
	if (surface->width() != node.layout.width || surface->height() != node.layout.height)
	{
		cmd->type = DisplayCommandType::BlitImageScaled;
		cmd->scaledBlit.pixels = surface->pixels();
		cmd->scaledBlit.alpha = nullptr;
		cmd->scaledBlit.sourceWidth = static_cast<int16_t>(surface->width());
		cmd->scaledBlit.sourceHeight = static_cast<int16_t>(surface->height());
		cmd->scaledBlit.dx = node.layout.x;
		cmd->scaledBlit.dy = node.layout.y;
		cmd->scaledBlit.dw = node.layout.width;
		cmd->scaledBlit.dh = node.layout.height;
		cmd->scaledBlit.tl = cmd->scaledBlit.tr = cmd->scaledBlit.br = cmd->scaledBlit.bl = 0;
		return;
	}
#endif
	cmd->type = DisplayCommandType::BlitImage;
	cmd->blit.pixels = surface->pixels();
	cmd->blit.alpha = nullptr;
	cmd->blit.sourceWidth = surface->width();
	cmd->blit.sourceHeight = surface->height();
	cmd->blit.dx = node.layout.x;
	cmd->blit.dy = node.layout.y;
	// The canvas surface is stored in the framebuffer's native packing; on the
	// grayscale targets that is sub-byte packed (2 px/byte on GRAY4, 4 px/byte on
	// GRAY2), so flag it for the blit to unpack.
	cmd->blit.sourcePacked = GEA_PIXEL_STORAGE_PACKED ? 1 : 0;
}

#endif

} // namespace gea::embedded::ui
