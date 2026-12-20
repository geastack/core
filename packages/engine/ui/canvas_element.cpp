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

// A clip whose path is not an axis-aligned rectangle (an arc, a rotated
// rectangle, any polygon): one bit per pixel of its box, set inside. One is
// allocated only while such a clip is pushed; rectangle clips never have one.
struct ClipMask {
	int x0 = 0, y0 = 0, w = 0, h = 0, stride = 0;
	std::uint8_t *bits = nullptr;
	// Element-tree canvases only: the box's pixels outside the mask as they were
	// when the clip was set, row r's from outside[rowStart[r]]. A draw under the
	// clip is limited to the box by the canvas's rectangle clip; these pixels
	// are then put back (see restoreClipOutside).
	gea::framework::graphics::pixel::native_t *outside = nullptr;
	int *rowStart = nullptr;

	bool test(int x, int y) const
	{
		const int cx = x - x0, cy = y - y0;
		if (cx < 0 || cy < 0 || cx >= w || cy >= h) return false;
		return (bits[cy * stride + (cx >> 3)] >> (cx & 7)) & 1u;
	}
	void clear(int x, int y)
	{
		const int cx = x - x0, cy = y - y0;
		bits[cy * stride + (cx >> 3)] &= static_cast<std::uint8_t>(~(1u << (cx & 7)));
	}
	// Sets row y's pixels [xa, xb] (inclusive), as far as they fall in the box.
	void setSpan(int y, int xa, int xb)
	{
		if (y < y0 || y >= y0 + h) return;
		xa = std::max(xa, x0);
		xb = std::min(xb, x0 + w - 1);
		std::uint8_t *row = bits + (y - y0) * stride;
		for (int x = xa; x <= xb; ++x) row[(x - x0) >> 3] |= static_cast<std::uint8_t>(1u << ((x - x0) & 7));
	}
};

// The masks of gAppClips' entries (nullptr for a rectangle clip), and how many
// are non-null: zero keeps every draw off the mask path.
ClipMask *gAppClipMasks[kMaxAppClips] = {};
int gAppClipMaskCount = 0;

[[maybe_unused]] void freeClipMask(ClipMask *mask)
{
	if (!mask) return;
	delete[] mask->bits;
	delete[] mask->outside;
	delete[] mask->rowStart;
	delete mask;
}

// An empty mask over the box, or nullptr when the box is empty or memory ran out.
[[maybe_unused]] ClipMask *newClipMask(int x0, int y0, int w, int h)
{
	if (w <= 0 || h <= 0) return nullptr;
	auto *mask = new (std::nothrow) ClipMask;
	if (!mask) return nullptr;
	mask->x0 = x0;
	mask->y0 = y0;
	mask->w = w;
	mask->h = h;
	mask->stride = (w + 7) / 8;
	mask->bits = new (std::nothrow) std::uint8_t[static_cast<std::size_t>(mask->stride) * static_cast<std::size_t>(h)]();
	if (!mask->bits) {
		delete mask;
		return nullptr;
	}
	return mask;
}

// Keeps only the pixels `outer` covers too: a clip inside a clip.
[[maybe_unused]] void intersectClipMask(ClipMask &mask, const ClipMask &outer)
{
	for (int y = mask.y0; y < mask.y0 + mask.h; ++y)
		for (int x = mask.x0; x < mask.x0 + mask.w; ++x)
			if (mask.test(x, y) && !outer.test(x, y)) mask.clear(x, y);
}

[[maybe_unused]] int isqrtFloor(int value)
{
	if (value <= 0) return 0;
	int root = static_cast<int>(std::sqrt(static_cast<double>(value)));
	while (root > 0 && root * root > value) --root;
	while ((root + 1) * (root + 1) <= value) ++root;
	return root;
}

// The rows of a filled circle as Canvas::fillCircle covers them: f(y, xa, xb),
// xb inclusive.
template <typename Rows>
void circleRows(int cx, int cy, int r, Rows &&rows)
{
	if (r <= 0) return;
	for (int dy = -r; dy <= r; ++dy) {
		const int dx = isqrtFloor(r * r - dy * dy);
		rows(cy + dy, cx - dx, cx + dx);
	}
}

// Even-odd scanline coverage of polygon rings (each implicitly closed),
// sampled at pixel-row centres: rows(y, xa, xb) with xb EXCLUSIVE. The span
// rule of CanvasRenderingContext2D::fill(), shared by filled paths, rotated
// rectangles and clip masks so they cover the same pixels.
template <typename Rows>
void polygonRows(const double *xs, const double *ys, const int *starts, std::size_t ringCount, std::size_t pointCount,
                 int yTop, int yBot, Rows &&rows)
{
	static std::vector<double> nodes;
	for (int y = yTop; y <= yBot; y++) {
		const double yc = y + 0.5;
		nodes.clear();
		for (std::size_t s = 0; s < ringCount; s++) {
			const std::size_t a = static_cast<std::size_t>(starts[s]);
			const std::size_t b = (s + 1 < ringCount) ? static_cast<std::size_t>(starts[s + 1]) : pointCount;
			if (b - a < 2) continue;
			for (std::size_t i = a; i < b; i++) {
				const std::size_t j = (i + 1 < b) ? i + 1 : a;  // close the ring
				const double yi = ys[i];
				const double yj = ys[j];
				if ((yi < yc && yj >= yc) || (yj < yc && yi >= yc)) {
					const double t = (yc - yi) / (yj - yi);
					nodes.push_back(xs[i] + t * (xs[j] - xs[i]));
				}
			}
		}
		if (nodes.size() < 2) continue;
		std::sort(nodes.begin(), nodes.end());
		for (std::size_t k = 0; k + 1 < nodes.size(); k += 2) {
			const int xa = static_cast<int>(std::lround(nodes[k]));
			const int xb = static_cast<int>(std::lround(nodes[k + 1]));
			if (xb > xa) rows(y, xa, xb);
		}
	}
}

// Element-tree canvases: records the pixels of the mask's box that lie outside
// it. False (nothing kept) when memory ran out.
[[maybe_unused]] bool captureClipOutside(ClipMask &mask, const gea::framework::graphics::Canvas &surface)
{
	mask.rowStart = new (std::nothrow) int[static_cast<std::size_t>(mask.h) + 1];
	if (!mask.rowStart) return false;
	int total = 0;
	for (int r = 0; r < mask.h; ++r) {
		mask.rowStart[r] = total;
		for (int x = mask.x0; x < mask.x0 + mask.w; ++x)
			if (!mask.test(x, mask.y0 + r)) ++total;
	}
	mask.rowStart[mask.h] = total;
	mask.outside = new (std::nothrow) gea::framework::graphics::pixel::native_t[total > 0 ? total : 1];
	if (!mask.outside) return false;
	int k = 0;
	for (int r = 0; r < mask.h; ++r)
		for (int x = mask.x0; x < mask.x0 + mask.w; ++x)
			if (!mask.test(x, mask.y0 + r)) mask.outside[k++] = surface.readPixelNative(x, mask.y0 + r);
	return true;
}

// After a draw under a mask clip: puts back every pixel of the box outside the
// mask that the draw changed. Only the surface's dirty box can have changed.
[[maybe_unused]] void restoreClipOutside(const ClipMask &mask, gea::framework::graphics::Canvas &surface)
{
	int dx0 = 0, dy0 = 0, dx1 = -1, dy1 = -1;
	if (!mask.outside || !surface.dirty(&dx0, &dy0, &dx1, &dy1)) return;
	const int yEnd = std::min(mask.y0 + mask.h - 1, dy1);
	for (int y = std::max(mask.y0, dy0); y <= yEnd; ++y) {
		int k = mask.rowStart[y - mask.y0];
		for (int x = mask.x0; x < mask.x0 + mask.w; ++x) {
			if (mask.test(x, y)) continue;
			const auto kept = mask.outside[k++];
			if (x < dx0 || x > dx1) continue;
			if (surface.readPixelNative(x, y) != kept) surface.writePixelNativeExact(x, y, kept);
		}
	}
}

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
		if (gAppClips[i] == surface) {
			surface->popClip();
			if (gAppClipMasks[i]) {
				freeClipMask(gAppClipMasks[i]);
				gAppClipMasks[i] = nullptr;
				gAppClipMaskCount--;
			}
		} else {
			gAppClipMasks[kept] = gAppClipMasks[i];
			gAppClips[kept++] = gAppClips[i];
		}
	}
	for (int i = kept; i < gAppClipDepth; i++) gAppClipMasks[i] = nullptr;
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

// Set while a retained snapshot replays into an offscreen canvas (tree_render's
// SnapshotRasterScope). Defined here, not beside that scope, because the
// display backend reads it in every build and a canvas-only app links this
// file but not the UI tree.
bool gSnapshotRasterActive = false;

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

struct ParsedCanvasColor {
	gea::framework::graphics::pixel::native_t color = gea::framework::graphics::pixel::nativeColor(255, 255, 255);
	std::uint8_t alpha = 255;
};

static std::uint8_t combineCanvasAlpha(std::uint8_t a, std::uint8_t b)
{
	if (a == 255) return b;
	if (b == 255) return a;
	return static_cast<std::uint8_t>((static_cast<int>(a) * static_cast<int>(b) + 127) / 255);
}

ParsedCanvasColor parseCanvasColorRgba(const std::string &value)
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
	auto readCssAlpha = [&](std::uint8_t &out) -> bool {
		skipSpace();
		char *end = nullptr;
		double parsed = std::strtod(cursor, &end);
		if (end == cursor || !std::isfinite(parsed)) return false;
		cursor = end;
		if (*cursor == '%') {
			parsed /= 100.0;
			cursor++;
		}
		skipSpace();
		if (parsed < 0.0) parsed = 0.0;
		if (parsed > 1.0) parsed = 1.0;
		out = static_cast<std::uint8_t>(parsed * 255.0 + 0.5);
		return true;
	};
	auto consume = [&](char expected) -> bool {
		skipSpace();
		if (*cursor != expected) return false;
		cursor++;
		return true;
	};

	if (value == "transparent") {
		return {gea::framework::graphics::pixel::nativeColor(0, 0, 0), 0};
	}

	int r = 0, g = 0, b = 0;
	std::uint8_t a = 255;
	if (value.rfind("rgba(", 0) == 0) {
		cursor += 5;
		if (readCssNumber(r) && consume(',') && readCssNumber(g) && consume(',') &&
		    readCssNumber(b) && consume(',') && readCssAlpha(a) && consume(')')) {
			return {gea::framework::graphics::pixel::nativeColor(
			            clampColorChannel(r), clampColorChannel(g), clampColorChannel(b)),
			        a};
		}
	}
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
			return {gea::framework::graphics::pixel::nativeColor(
			            clampColorChannel(r), clampColorChannel(g), clampColorChannel(b)),
			        255};
		cursor = value.c_str() + 4;
		if (readCssNumber(r) && consume(',') && readCssNumber(g) && consume(',') &&
		    readCssNumber(b) && consume(')')) {
			return {gea::framework::graphics::pixel::nativeColor(
			            clampColorChannel(r),
			            clampColorChannel(g),
			            clampColorChannel(b)),
			        255};
		}
	}
	if (std::sscanf(value.c_str(), "rgb(%d,%d,%d)", &r, &g, &b) == 3 ||
	    std::sscanf(value.c_str(), "rgb(%d, %d, %d)", &r, &g, &b) == 3) {
		return {gea::framework::graphics::pixel::nativeColor(
		            clampColorChannel(r),
		            clampColorChannel(g),
		            clampColorChannel(b)),
		        255};
	}
	if (!value.empty() && value[0] == '#') {
		auto hexVal = [](char c) -> int {
			if (c >= '0' && c <= '9') return c - '0';
			if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
			if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
			return -1;
		};
		if (value.size() == 7) {
			char *end = nullptr;
			const long rgb = std::strtol(value.c_str() + 1, &end, 16);
			if (end && *end == '\0') {
				return {gea::framework::graphics::pixel::nativeColor(
				            static_cast<int>((rgb >> 16) & 0xff),
				            static_cast<int>((rgb >> 8) & 0xff),
				            static_cast<int>(rgb & 0xff)),
				        255};
			}
		} else if (value.size() == 9) {
			char *end = nullptr;
			const unsigned long rgba = std::strtoul(value.c_str() + 1, &end, 16);
			if (end && *end == '\0') {
				return {gea::framework::graphics::pixel::nativeColor(
				            static_cast<int>((rgba >> 24) & 0xff),
				            static_cast<int>((rgba >> 16) & 0xff),
				            static_cast<int>((rgba >> 8) & 0xff)),
				        static_cast<std::uint8_t>(rgba & 0xff)};
			}
		} else if (value.size() == 4 || value.size() == 5) {
			const int hr = hexVal(value[1]);
			const int hg = hexVal(value[2]);
			const int hb = hexVal(value[3]);
			const int ha = value.size() == 5 ? hexVal(value[4]) : 15;
			if (hr >= 0 && hg >= 0 && hb >= 0 && ha >= 0) {
				return {gea::framework::graphics::pixel::nativeColor(hr * 17, hg * 17, hb * 17),
				        static_cast<std::uint8_t>(ha * 17)};
			}
		}
	}
	return {gea::framework::graphics::pixel::nativeColor(255, 255, 255), 255};
}

gea::framework::graphics::pixel::native_t parseCanvasColor(const std::string &value)
{
	return parseCanvasColorRgba(value).color;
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

// Bounds of the current path (or arc), in the space its points were stored in.
bool pathBounds(const CanvasContextState &s, double &minX, double &minY, double &maxX, double &maxY)
{
	if (s.hasArc_) {
		minX = s.arcX_ - s.arcRadius_;
		maxX = s.arcX_ + s.arcRadius_;
		minY = s.arcY_ - s.arcRadius_;
		maxY = s.arcY_ + s.arcRadius_;
		return s.arcRadius_ > 0.0;
	}
	if (s.pathX_.empty()) return false;
	minX = maxX = s.pathX_[0];
	minY = maxY = s.pathY_[0];
	for (std::size_t i = 1; i < s.pathX_.size(); ++i) {
		minX = std::min(minX, s.pathX_[i]);
		maxX = std::max(maxX, s.pathX_[i]);
		minY = std::min(minY, s.pathY_[i]);
		maxY = std::max(maxY, s.pathY_[i]);
	}
	return true;
}

// True when the path is one axis-aligned rectangle (rect() under no rotation,
// or the same four corners drawn by hand): its clip is the rectangle fast path.
bool pathIsAxisRect(const CanvasContextState &s)
{
	if (s.hasArc_ || s.pathStarts_.size() != 1 || s.pathStarts_[0] != 0) return false;
	std::size_t n = s.pathX_.size();
	if (n == 5 && s.pathX_[4] == s.pathX_[0] && s.pathY_[4] == s.pathY_[0]) n = 4;
	if (n != 4) return false;
	for (std::size_t i = 0; i < 4; ++i) {
		const std::size_t j = (i + 1) % 4;
		const bool vertical = s.pathX_[i] == s.pathX_[j];
		const bool horizontal = s.pathY_[i] == s.pathY_[j];
		if (vertical == horizontal) return false;  // diagonal, or a repeated point
	}
	return true;
}

// Sets the mask's bits the current path covers: the arc as fill() draws it
// (Canvas::fillCircle's rows), a polygon path with fill()'s even-odd rule.
void rasterizeClipPath(const CanvasContextState &s, ClipMask &mask)
{
	if (s.hasArc_) {
		circleRows(rounded(s.arcX_), rounded(s.arcY_), rounded(s.arcRadius_),
		           [&](int y, int xa, int xb) { mask.setSpan(y, xa, xb); });
		return;
	}
	if (s.pathX_.size() < 3 || s.pathStarts_.empty()) return;
	polygonRows(s.pathX_.data(), s.pathY_.data(), s.pathStarts_.data(), s.pathStarts_.size(), s.pathX_.size(),
	            mask.y0, mask.y0 + mask.h - 1, [&](int y, int xa, int xb) { mask.setSpan(y, xa, xb - 1); });
}

// A transform the axis-aligned fast paths cannot draw: a rotation or skew, or
// a mirroring scale (the fast paths take the bounding box, unflipped).
[[maybe_unused]] bool transformNeedsResample(const double *m)
{
	return m[1] != 0.0 || m[2] != 0.0 || m[0] < 0.0 || m[3] < 0.0;
}

// Draws a source of sw x sh pixels into the user-space box (dx, dy, dw, dh)
// under transform m, by inverse mapping: every device pixel whose centre lands
// in the box takes the source pixel under it, the nearest-neighbour centre
// sampling of Canvas::drawImage's scaled path. sample(sx, sy, color, alpha).
// Runs of one colour and alpha go to the surface as one span, through its
// clip and global alpha.
template <typename Sample>
[[maybe_unused]] void drawTransformedImage(gea::framework::graphics::Canvas &surface, const double *m, double dx, double dy,
                                           double dw, double dh, int sw, int sh, Sample &&sample)
{
	using Pixel = gea::framework::graphics::pixel::native_t;
	if (sw <= 0 || sh <= 0 || dw == 0.0 || dh == 0.0 || !std::isfinite(dw) || !std::isfinite(dh)) return;
	const double det = m[0] * m[3] - m[1] * m[2];
	if (!std::isfinite(det) || std::fabs(det) < 1e-12) return;
	const double ia = m[3] / det, ib = -m[1] / det, ic = -m[2] / det, id = m[0] / det;
	const double ie = -(ia * m[4] + ic * m[5]);
	const double iff = -(ib * m[4] + id * m[5]);
	double minX = 1e30, minY = 1e30, maxX = -1e30, maxY = -1e30;
	for (int corner = 0; corner < 4; ++corner) {
		const double u = dx + ((corner & 1) ? dw : 0.0);
		const double v = dy + ((corner & 2) ? dh : 0.0);
		const double X = m[0] * u + m[2] * v + m[4];
		const double Y = m[1] * u + m[3] * v + m[5];
		minX = std::min(minX, X); maxX = std::max(maxX, X);
		minY = std::min(minY, Y); maxY = std::max(maxY, Y);
	}
	int cx0 = 0, cy0 = 0, cx1 = -1, cy1 = -1;
	surface.currentClip(&cx0, &cy0, &cx1, &cy1);
	const int x0 = std::max({cx0, 0, static_cast<int>(std::floor(std::max(minX, -1e9)))});
	const int y0 = std::max({cy0, 0, static_cast<int>(std::floor(std::max(minY, -1e9)))});
	const int x1 = std::min({cx1, surface.width() - 1, static_cast<int>(std::ceil(std::min(maxX, 1e9)))});
	const int y1 = std::min({cy1, surface.height() - 1, static_cast<int>(std::ceil(std::min(maxY, 1e9)))});
	if (x0 > x1 || y0 > y1) return;
	const double su = static_cast<double>(sw) / dw;
	const double sv = static_cast<double>(sh) / dh;
	for (int py = y0; py <= y1; ++py) {
		const double Y = py + 0.5;
		double u = ia * (x0 + 0.5) + ic * Y + ie;
		double v = ib * (x0 + 0.5) + id * Y + iff;
		int runX = -1;
		Pixel runColor = 0;
		std::uint8_t runAlpha = 0;
		for (int px = x0; px <= x1; ++px, u += ia, v += ib) {
			const double lu = (u - dx) * su;
			const double lv = (v - dy) * sv;
			Pixel color = 0;
			std::uint8_t alpha = 0;
			if (lu >= 0.0 && lu < sw && lv >= 0.0 && lv < sh)
				sample(std::min(sw - 1, static_cast<int>(lu)), std::min(sh - 1, static_cast<int>(lv)), color, alpha);
			if (runX >= 0 && (alpha != runAlpha || color != runColor)) {
				surface.blendCoverageSpan(py, runX, px - runX, runAlpha, runColor);
				runX = -1;
			}
			if (alpha && runX < 0) {
				runX = px;
				runColor = color;
				runAlpha = alpha;
			}
		}
		if (runX >= 0) surface.blendCoverageSpan(py, runX, x1 + 1 - runX, runAlpha, runColor);
	}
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

namespace {

// The direct context has no bitmap of its own: its draws become display
// commands (or immediate display draws), and the display commands carry no
// clip. So a clip is applied as each draw is recorded: a draw under one is
// broken into the runs of pixels the clip keeps. Innermost last; each entry is
// already intersected with the ones before it (x1, y1 inclusive).
struct DirectClip {
	int x0, y0, x1, y1;
	ClipMask *mask;
};
DirectClip gDirectClips[kMaxAppClips];
int gDirectClipDepth = 0;

void pushDirectClip(int x0, int y0, int x1, int y1, ClipMask *mask)
{
	if (gDirectClipDepth >= kMaxAppClips) {
		freeClipMask(mask);
		return;
	}
	gDirectClips[gDirectClipDepth++] = DirectClip{x0, y0, x1, y1, mask};
}

// emit(x, count) for each run of row y's pixels [xa, xb] the current clip keeps.
template <typename Emit>
void directClipRow(int y, int xa, int xb, Emit &&emit)
{
	if (gDirectClipDepth == 0) {
		if (xa <= xb) emit(xa, xb - xa + 1);
		return;
	}
	const DirectClip &clip = gDirectClips[gDirectClipDepth - 1];
	if (y < clip.y0 || y > clip.y1) return;
	xa = std::max(xa, clip.x0);
	xb = std::min(xb, clip.x1);
	if (xa > xb) return;
	if (!clip.mask) {
		emit(xa, xb - xa + 1);
		return;
	}
	int run = -1;
	for (int x = xa; x <= xb; ++x) {
		if (clip.mask->test(x, y)) {
			if (run < 0) run = x;
		} else if (run >= 0) {
			emit(run, x - run);
			run = -1;
		}
	}
	if (run >= 0) emit(run, xb - run + 1);
}

// Shape rows (y, xa, xb inclusive) clipped: span(x, y, count) per kept run.
template <typename Span>
auto clippedRows(Span &span)
{
	return [&span](int y, int xa, int xb) { directClipRow(y, xa, xb, [&](int x, int count) { span(x, y, count); }); };
}

template <typename Rows>
void triangleRows(int x0, int y0, int x1, int y1, int x2, int y2, Rows &&rows)
{
	const double xs[3] = {static_cast<double>(x0), static_cast<double>(x1), static_cast<double>(x2)};
	const double ys[3] = {static_cast<double>(y0), static_cast<double>(y1), static_cast<double>(y2)};
	const int starts[1] = {0};
	polygonRows(xs, ys, starts, 1, 3, std::min({y0, y1, y2}), std::max({y0, y1, y2}),
	            [&](int y, int xa, int xb) { rows(y, xa, xb - 1); });
}

// A one-pixel circle outline: each row's part of the disc of radius r that the
// disc of radius r - 1 does not cover.
template <typename Rows>
void ringRows(int cx, int cy, int r, Rows &&rows)
{
	if (r <= 0) return;
	for (int dy = -r; dy <= r; ++dy) {
		const int outer = isqrtFloor(r * r - dy * dy);
		const int inner = (dy > -r && dy < r) ? isqrtFloor((r - 1) * (r - 1) - dy * dy) : -1;
		if (inner < 0 || dy * dy > (r - 1) * (r - 1)) {
			rows(cy + dy, cx - outer, cx + outer);
			continue;
		}
		rows(cy + dy, cx - outer, cx - inner - 1);
		rows(cy + dy, cx + inner + 1, cx + outer);
	}
}

bool insideRoundedBox(int x, int y, int dx, int dy, int dw, int dh, int radius)
{
	if (radius <= 0) return true;
	const double px = x + 0.5 - dx, py = y + 0.5 - dy;
	const double r = radius;
	const double cx = std::min(std::max(px, r), std::max(r, dw - r));
	const double cy = std::min(std::max(py, r), std::max(r, dh - r));
	return (px - cx) * (px - cx) + (py - cy) * (py - cy) <= r * r;
}

} // namespace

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
	const auto parsed = parseCanvasColorRgba(value);
	state_->fillStyle_ = parsed.color;
	state_->fillAlpha_ = parsed.alpha;
	state_->fillStyleSource_ = value;
	state_->fillStyleCached_ = true;
}

void CanvasRenderingContext2D::setFillStyleRgb565(gea::framework::graphics::pixel::native_t color)
{
	state_->fillStyle_ = canvasRgb565(color);
	state_->fillAlpha_ = 255;
	state_->fillStyleCached_ = false;
}

void CanvasRenderingContext2D::setStrokeStyle(const std::string &value)
{
	if (state_->strokeStyleCached_ && value == state_->strokeStyleSource_) return;
	const auto parsed = parseCanvasColorRgba(value);
	state_->strokeStyle_ = parsed.color;
	state_->strokeAlpha_ = parsed.alpha;
	state_->strokeStyleSource_ = value;
	state_->strokeStyleCached_ = true;
}

void CanvasRenderingContext2D::setStrokeStyleRgb565(gea::framework::graphics::pixel::native_t color)
{
	state_->strokeStyle_ = canvasRgb565(color);
	state_->strokeAlpha_ = 255;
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

void CanvasRenderingContext2D::fillDirectSpan(int x, int y, int count, gea::framework::graphics::pixel::native_t color)
{
	if (recordingPresentBatch()) appendPresentFillRect(x, y, count, 1, color);
	else gea::platform::display::Display::fillRect(x, y, count, 1, color);
}

void CanvasRenderingContext2D::fillRect(int x, int y, int w, int h)
{
	if (w <= 0 || h <= 0) return;
	gTotalFillRect++;
	if (gDirectClipDepth > 0) {
		const DirectClip &clip = gDirectClips[gDirectClipDepth - 1];
		const gea::framework::graphics::pixel::native_t color = state_->fillStyle_;
		if (!clip.mask) {
			const int x0 = std::max(x, clip.x0), y0 = std::max(y, clip.y0);
			const int x1 = std::min(x + w - 1, clip.x1), y1 = std::min(y + h - 1, clip.y1);
			if (x0 > x1 || y0 > y1) return;
			if (recordingPresentBatch()) appendPresentFillRect(x0, y0, x1 - x0 + 1, y1 - y0 + 1, color);
			else gea::platform::display::Display::fillRect(x0, y0, x1 - x0 + 1, y1 - y0 + 1, color);
			return;
		}
		auto span = [&](int sx, int sy, int count) { fillDirectSpan(sx, sy, count, color); };
		auto rows = clippedRows(span);
		for (int row = y; row < y + h; ++row) rows(row, x, x + w - 1);
		return;
	}
	if (recordingPresentBatch()) {
		appendPresentFillRect(x, y, w, h, state_->fillStyle_);
		return;
	}
	gea::platform::display::Display::fillRect(x, y, w, h, state_->fillStyle_);
}

void CanvasRenderingContext2D::fillRect(double x, double y, double w, double h) { fillRect(rounded(x), rounded(y), rounded(w), rounded(h)); }

void CanvasRenderingContext2D::strokeRect(int x, int y, int w, int h)
{
	if (gDirectClipDepth > 0) {
		if (w <= 0 || h <= 0) return;
		const gea::framework::graphics::pixel::native_t color = state_->strokeStyle_;
		auto span = [&](int sx, int sy, int count) { fillDirectSpan(sx, sy, count, color); };
		auto rows = clippedRows(span);
		for (int row = y; row < y + h; ++row) {
			if (row == y || row == y + h - 1) {
				rows(row, x, x + w - 1);
			} else {
				rows(row, x, x);
				if (w > 1) rows(row, x + w - 1, x + w - 1);
			}
		}
		return;
	}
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
	if (gDirectClipDepth > 0) {
		const gea::framework::graphics::pixel::native_t color = state_->strokeStyle_;
		auto span = [&](int sx, int sy, int count) { fillDirectSpan(sx, sy, count, color); };
		ringRows(x, y, radius, clippedRows(span));
		return;
	}
	if (recordingPresentBatch()) {
		appendPresentStrokeCircle(x, y, radius, state_->strokeStyle_);
		return;
	}
	gea::platform::display::Display::strokeCircle(x, y, radius, state_->strokeStyle_);
}

void CanvasRenderingContext2D::strokeCircle(double x, double y, double radius) { strokeCircle(rounded(x), rounded(y), rounded(radius)); }

void CanvasRenderingContext2D::fillCircleRgb565(int x, int y, int radius, gea::framework::graphics::pixel::native_t color)
{
	if (gDirectClipDepth > 0) {
		const gea::framework::graphics::pixel::native_t native = canvasRgb565(color);
		auto span = [&](int sx, int sy, int count) { fillDirectSpan(sx, sy, count, native); };
		circleRows(x, y, radius, clippedRows(span));
		return;
	}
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
	if (gDirectClipDepth > 0) {
		const gea::framework::graphics::pixel::native_t native = canvasRgb565(color);
		auto span = [&](int sx, int sy, int count) { fillDirectSpan(sx, sy, count, native); };
		triangleRows(x0, y0, x1, y1, x2, y2, clippedRows(span));
		return;
	}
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
	if (!recordingPresentBatch()) return;
	if (gDirectClipDepth > 0) {
		const std::size_t sourceSize = std::min({x0s.size(), y0s.size(), x1s.size(), y1s.size(), x2s.size(), y2s.size(), colors.size()});
		std::size_t limit = std::min(sourceSize, order.size());
		if (count >= 0) limit = std::min(limit, static_cast<std::size_t>(count));
		for (std::size_t i = 0; i < limit; i++) {
			const std::int64_t rawIndex = order.truncated(i);
			const std::size_t o = rawIndex >= 0 && static_cast<std::size_t>(rawIndex) < sourceSize
				? static_cast<std::size_t>(rawIndex)
				: 0;
			const auto color = gea::framework::graphics::pixel::nativeFromRrggbbaa(colors.truncated(o));
			auto span = [&](int sx, int sy, int n) { appendPresentFillRect(sx, sy, n, 1, color); };
			triangleRows(static_cast<int>(x0s[o]), static_cast<int>(y0s[o]), static_cast<int>(x1s[o]),
			             static_cast<int>(y1s[o]), static_cast<int>(x2s[o]), static_cast<int>(y2s[o]), clippedRows(span));
		}
		return;
	}
	appendPresentTriangles(x0s, y0s, x1s, y1s, x2s, y2s, colors, order, count);
}

// The circle batches under a clip: each circle's kept runs, in order.
template <typename Color>
static void directClippedCircles(const std::uint16_t *xs, const std::uint16_t *ys, int radius, std::size_t count,
                                 Color &&colorAt, CanvasRenderingContext2D &context,
                                 void (CanvasRenderingContext2D::*fill)(int, int, int, gea::framework::graphics::pixel::native_t))
{
	for (std::size_t i = 0; i < count; ++i) {
		const auto color = colorAt(i);
		auto span = [&](int sx, int sy, int n) { (context.*fill)(sx, sy, n, color); };
		circleRows(xs[i], ys[i], radius, clippedRows(span));
	}
}

void CanvasRenderingContext2D::fillCirclesRgb565(const std::uint16_t *xs, const std::uint16_t *ys, int radius, const gea::framework::graphics::pixel::native_t *colors, int count)
{
	if (!recordingPresentBatch()) return;
	if (gDirectClipDepth > 0) {
		if (xs && ys && colors && count > 0)
			directClippedCircles(xs, ys, radius, static_cast<std::size_t>(count), [&](std::size_t i) { return colors[i]; }, *this,
			                     &CanvasRenderingContext2D::fillDirectSpan);
		return;
	}
	appendPresentCircles(xs, ys, radius, colors, count);
}
void CanvasRenderingContext2D::fillCirclesRgb565(const std::uint16_t *xs, const std::uint16_t *ys, int radius, const gea::framework::graphics::pixel::NativeColor *colors, int count)
{
	if (!recordingPresentBatch()) return;
	if (gDirectClipDepth > 0) {
		if (xs && ys && colors && count > 0)
			directClippedCircles(xs, ys, radius, static_cast<std::size_t>(count), [&](std::size_t i) { return colors[i].value; }, *this,
			                     &CanvasRenderingContext2D::fillDirectSpan);
		return;
	}
	appendPresentCircles(xs, ys, radius, colors, count);
}
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::int32_t> &, const std::vector<std::int32_t> &, int, const std::vector<gea::framework::graphics::pixel::native_t> &) {}
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::uint16_t> &xs, const std::vector<std::uint16_t> &ys, int radius, const std::vector<gea::framework::graphics::pixel::native_t> &colors, int count)
{
	if (!recordingPresentBatch()) return;
	if (gDirectClipDepth > 0) {
		std::size_t limit = std::min({xs.size(), ys.size(), colors.size()});
		if (count >= 0) limit = std::min(limit, static_cast<std::size_t>(count));
		directClippedCircles(xs.data(), ys.data(), radius, limit, [&](std::size_t i) { return colors[i]; }, *this,
		                     &CanvasRenderingContext2D::fillDirectSpan);
		return;
	}
	appendPresentCircles(xs, ys, radius, colors, count);
}
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::uint16_t> &xs, const std::vector<std::uint16_t> &ys, int radius, const std::vector<gea::framework::graphics::pixel::NativeColor> &colors, int count)
{
	if (!recordingPresentBatch()) return;
	if (gDirectClipDepth > 0) {
		std::size_t limit = std::min({xs.size(), ys.size(), colors.size()});
		if (count >= 0) limit = std::min(limit, static_cast<std::size_t>(count));
		directClippedCircles(xs.data(), ys.data(), radius, limit, [&](std::size_t i) { return colors[i].value; }, *this,
		                     &CanvasRenderingContext2D::fillDirectSpan);
		return;
	}
	appendPresentCircles(xs, ys, radius, colors, count);
}
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::int32_t> &, const std::vector<std::int32_t> &, int, gea::framework::graphics::pixel::native_t) {}
void CanvasRenderingContext2D::fillCirclesRgb565(const std::vector<std::uint16_t> &xs, const std::vector<std::uint16_t> &ys, int radius, gea::framework::graphics::pixel::native_t color)
{
	if (!recordingPresentBatch()) return;
	if (gDirectClipDepth > 0) {
		const auto native = canvasRgb565(color);
		directClippedCircles(xs.data(), ys.data(), radius, std::min(xs.size(), ys.size()), [&](std::size_t) { return native; }, *this,
		                     &CanvasRenderingContext2D::fillDirectSpan);
		return;
	}
	appendPresentCirclesUniform(xs, ys, radius, color);
}

void CanvasRenderingContext2D::beginPath() { state_->pathX_.clear(); state_->pathY_.clear(); state_->pathStarts_.clear(); state_->hasArc_ = false; state_->pathClosed_ = false; }
// Path points are stored in device space, as on element-tree canvases, so a
// path built under a transform clips (and fills) where it was drawn.
void CanvasRenderingContext2D::arc(double x, double y, double radius, double, double)
{
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		state_->arcX_ = m[0] * x + m[2] * y + m[4];
		state_->arcY_ = m[1] * x + m[3] * y + m[5];
		state_->arcRadius_ = radius * std::hypot(m[0], m[1]);
	} else {
		state_->arcX_ = x;
		state_->arcY_ = y;
		state_->arcRadius_ = radius;
	}
	state_->hasArc_ = true;
}
void CanvasRenderingContext2D::moveTo(double x, double y)
{
	const double *m = state_->transform_;
	state_->pathStarts_.push_back(static_cast<int>(state_->pathX_.size()));
	state_->pathX_.push_back(state_->hasTransform_ ? m[0] * x + m[2] * y + m[4] : x);
	state_->pathY_.push_back(state_->hasTransform_ ? m[1] * x + m[3] * y + m[5] : y);
}
void CanvasRenderingContext2D::lineTo(double x, double y)
{
	const double *m = state_->transform_;
	state_->pathX_.push_back(state_->hasTransform_ ? m[0] * x + m[2] * y + m[4] : x);
	state_->pathY_.push_back(state_->hasTransform_ ? m[1] * x + m[3] * y + m[5] : y);
}
void CanvasRenderingContext2D::rect(double x, double y, double w, double h)
{
	moveTo(x, y);
	lineTo(x + w, y);
	lineTo(x + w, y + h);
	lineTo(x, y + h);
	lineTo(x, y);
	state_->pathClosed_ = true;
}
void CanvasRenderingContext2D::closePath() { state_->pathClosed_ = true; }
void CanvasRenderingContext2D::fill() { if (state_->hasArc_) fillCircle(state_->arcX_, state_->arcY_, state_->arcRadius_); }
void CanvasRenderingContext2D::stroke() { if (state_->hasArc_) strokeCircle(state_->arcX_, state_->arcY_, state_->arcRadius_); }
void CanvasRenderingContext2D::clip()
{
	double minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0;
	if (!pathBounds(*state_, minX, minY, maxX, maxY) || !(minX <= maxX && minY <= maxY)) {
		pushClip(0, 0, 0, 0);
		return;
	}
	if (pathIsAxisRect(*state_)) {
		const int x0 = rounded(minX), y0 = rounded(minY);
		pushClip(x0, y0, std::max(0, rounded(maxX) - x0), std::max(0, rounded(maxY) - y0));
		return;
	}
	int x0, y0, x1, y1;  // inclusive
	if (state_->hasArc_) {
		const int r = rounded(state_->arcRadius_);
		x0 = rounded(state_->arcX_) - r;
		y0 = rounded(state_->arcY_) - r;
		x1 = x0 + 2 * r;
		y1 = y0 + 2 * r;
	} else {
		x0 = static_cast<int>(std::floor(std::max(minX, -1e9)));
		y0 = static_cast<int>(std::floor(std::max(minY, -1e9)));
		x1 = static_cast<int>(std::ceil(std::min(maxX, 1e9))) - 1;
		y1 = static_cast<int>(std::ceil(std::min(maxY, 1e9))) - 1;
	}
	x0 = std::max(x0, 0);
	y0 = std::max(y0, 0);
	x1 = std::min(x1, gea::platform::display::kWidth - 1);
	y1 = std::min(y1, gea::platform::display::kHeight - 1);
	const ClipMask *outer = nullptr;
	if (gDirectClipDepth > 0) {
		const DirectClip &parent = gDirectClips[gDirectClipDepth - 1];
		x0 = std::max(x0, parent.x0);
		y0 = std::max(y0, parent.y0);
		x1 = std::min(x1, parent.x1);
		y1 = std::min(y1, parent.y1);
		outer = parent.mask;
	}
	ClipMask *mask = newClipMask(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
	if (mask) {
		rasterizeClipPath(*state_, *mask);
		if (outer) intersectClipMask(*mask, *outer);
	}
	// An empty box, or out of memory: the box alone (an empty box keeps nothing).
	pushDirectClip(x0, y0, x1, y1, mask);
}
void CanvasRenderingContext2D::save()
{
	CanvasSavedState saved;
	saved.fillStyle_ = state_->fillStyle_;
	saved.strokeStyle_ = state_->strokeStyle_;
	saved.fillStyleSource_ = state_->fillStyleSource_;
	saved.strokeStyleSource_ = state_->strokeStyleSource_;
	saved.fillStyleCached_ = state_->fillStyleCached_;
	saved.strokeStyleCached_ = state_->strokeStyleCached_;
	saved.lineWidth_ = state_->lineWidth_;
	saved.lineDash_ = state_->lineDash_;
	saved.lineDashOffset_ = state_->lineDashOffset_;
	saved.fontScale_ = state_->fontScale_;
	saved.fontFamilyId_ = state_->fontFamilyId_;
	saved.fontSizePx_ = state_->fontSizePx_;
	saved.lastFontStr_ = state_->lastFontStr_;
	saved.globalAlpha_ = state_->globalAlpha_;
	saved.fillAlpha_ = state_->fillAlpha_;
	saved.strokeAlpha_ = state_->strokeAlpha_;
	for (int i = 0; i < 6; ++i) saved.transform_[i] = state_->transform_[i];
	saved.hasTransform_ = state_->hasTransform_;
	saved.clipDepth_ = gDirectClipDepth;
	state_->stateStack_.push_back(std::move(saved));
}
void CanvasRenderingContext2D::restore()
{
	if (state_->stateStack_.empty()) return;
	CanvasSavedState saved = std::move(state_->stateStack_.back());
	state_->stateStack_.pop_back();
	state_->fillStyle_ = saved.fillStyle_;
	state_->strokeStyle_ = saved.strokeStyle_;
	state_->fillStyleSource_ = std::move(saved.fillStyleSource_);
	state_->strokeStyleSource_ = std::move(saved.strokeStyleSource_);
	state_->fillStyleCached_ = saved.fillStyleCached_;
	state_->strokeStyleCached_ = saved.strokeStyleCached_;
	state_->lineWidth_ = saved.lineWidth_;
	state_->lineDash_ = std::move(saved.lineDash_);
	state_->lineDashOffset_ = saved.lineDashOffset_;
	state_->fontScale_ = saved.fontScale_;
	state_->fontFamilyId_ = saved.fontFamilyId_;
	state_->fontSizePx_ = saved.fontSizePx_;
	state_->lastFontStr_ = std::move(saved.lastFontStr_);
	state_->globalAlpha_ = saved.globalAlpha_;
	state_->fillAlpha_ = saved.fillAlpha_;
	state_->strokeAlpha_ = saved.strokeAlpha_;
	for (int i = 0; i < 6; ++i) state_->transform_[i] = saved.transform_[i];
	state_->hasTransform_ = saved.hasTransform_;
	while (gDirectClipDepth > saved.clipDepth_) popClip();
}
void CanvasRenderingContext2D::setTransform(double a, double b, double c, double d, double e, double f)
{
	state_->transform_[0] = a; state_->transform_[1] = b; state_->transform_[2] = c;
	state_->transform_[3] = d; state_->transform_[4] = e; state_->transform_[5] = f;
	state_->hasTransform_ = !(a == 1.0 && b == 0.0 && c == 0.0 && d == 1.0 && e == 0.0 && f == 0.0);
}
void CanvasRenderingContext2D::resetTransform() { setTransform(1.0, 0.0, 0.0, 1.0, 0.0, 0.0); }
void CanvasRenderingContext2D::transform(double a, double b, double c, double d, double e, double f)
{
	const double *m = state_->transform_;
	setTransform(m[0] * a + m[2] * b, m[1] * a + m[3] * b,
	             m[0] * c + m[2] * d, m[1] * c + m[3] * d,
	             m[0] * e + m[2] * f + m[4], m[1] * e + m[3] * f + m[5]);
}
void CanvasRenderingContext2D::scale(double sx, double sy) { transform(sx, 0.0, 0.0, sy, 0.0, 0.0); }
void CanvasRenderingContext2D::translate(double tx, double ty) { transform(1.0, 0.0, 0.0, 1.0, tx, ty); }
void CanvasRenderingContext2D::rotate(double radians)
{
	const double c = std::cos(radians), s = std::sin(radians);
	transform(c, s, -s, c, 0.0, 0.0);
}
void CanvasRenderingContext2D::setLineDash(const std::vector<double> &segments)
{
	for (double v : segments)
		if (!std::isfinite(v) || v < 0.0) return;
	state_->lineDash_ = segments;
	if (state_->lineDash_.size() % 2 == 1) {
		const std::size_t n = state_->lineDash_.size();
		state_->lineDash_.reserve(n * 2);
		for (std::size_t i = 0; i < n; ++i) state_->lineDash_.push_back(state_->lineDash_[i]);
	}
	double total = 0.0;
	for (double v : state_->lineDash_) total += v;
	if (total <= 0.0) state_->lineDash_.clear();
}
void CanvasRenderingContext2D::setLineDashOffset(double offset)
{
	if (std::isfinite(offset)) state_->lineDashOffset_ = offset;
}
// Canvas-to-canvas draws: a direct-context app has no element tree, so there
// is no other canvas to draw from.
void CanvasRenderingContext2D::drawImage(NodeHandle, int, int) {}
void CanvasRenderingContext2D::drawImage(NodeHandle, double, double) {}
void CanvasRenderingContext2D::drawImage(NodeHandle, int, int, int, int) {}
void CanvasRenderingContext2D::drawImage(NodeHandle, double, double, double, double) {}
void CanvasRenderingContext2D::drawImage(NodeHandle, double, double, double, double, double, double, double, double) {}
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
	if (gDirectClipDepth > 0) {
		// Each kept run of a row is that row's pixels from the run's column on.
		const std::uint8_t *alpha = images.currentAlpha(imageId);
		for (int sy = 0; sy < srcH; ++sy) {
			const std::size_t row = static_cast<std::size_t>(sy) * static_cast<std::size_t>(srcW);
			directClipRow(dy + sy, dx, dx + srcW - 1, [&](int x, int count) {
				const std::size_t at = row + static_cast<std::size_t>(x - dx);
				appendPresentDrawImage(pixels + at, alpha ? alpha + at : nullptr, count, 1, x, dy + sy);
			});
		}
		gCanvasPerfStats.drawImageUs += nowUs() - started;
		return;
	}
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
	for (int row = 0; row < height; ++row) {
		const auto *line = pixels + static_cast<std::size_t>(row) * static_cast<std::size_t>(stride);
		directClipRow(dy + row, dx, dx + width - 1,
		              [&](int x, int count) { appendPresentDrawImage(line + (x - dx), nullptr, count, 1, x, dy + row); });
	}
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
	if (gDirectClipDepth > 0 && !(dw == srcW && dh == srcH)) {
		if (dw > 0 && dh > 0) drawImageClipped(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh, 0);
		return;
	}
	if (gDirectClipDepth > 0) {
		drawImage(imageId, dx, dy);
		return;
	}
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

CanvasTextMetrics CanvasRenderingContext2D::measureText(const std::string &text)
{
	CanvasTextMetrics m{};
	if (state_->fontFamilyId_ >= 0) {
		m.width = static_cast<double>(
			gea::framework::graphics::Canvas::measureTextFontFamily(text.c_str(), state_->fontFamilyId_, state_->fontSizePx_));
	} else {
		std::size_t glyphs = 0;
		for (unsigned char ch : text)
			if ((ch & 0xC0u) != 0x80u) ++glyphs;
		const int glyphW = std::max(1, static_cast<int>(8.0f * state_->fontScale_ + 0.5f));
		m.width = static_cast<double>(glyphs * static_cast<std::size_t>(glyphW));
	}
	return m;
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
	if (gDirectClipDepth > 0) {
		drawImageClipped(pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh, radius);
		return;
	}
	appendPresentDrawImageScaled(imageId, pixels, images.currentAlpha(imageId), srcW, srcH, dx, dy, dw, dh, radius);
}

// A scaled image under a clip: nearest-neighbour samples (Canvas::drawImage's
// centre mapping), each kept run of one colour and alpha as one fill. The tint
// of drawImageData is mixed in; `radius` rounds the corners (drawImageCircle).
void CanvasRenderingContext2D::drawImageClipped(const gea::framework::graphics::pixel::native_t *pixels, const std::uint8_t *alphaPixels,
                                                int srcWidth, int srcHeight, int dx, int dy, int dw, int dh, int radius)
{
	using Pixel = gea::framework::graphics::pixel::native_t;
	const std::uint8_t previousAlpha = state_->globalAlpha_;
	for (int y = dy; y < dy + dh; ++y) {
		int sy = (((y - dy) * 2 + 1) * srcHeight) / (dh * 2);
		if (sy > srcHeight - 1) sy = srcHeight - 1;
		const std::size_t row = static_cast<std::size_t>(sy) * static_cast<std::size_t>(srcWidth);
		directClipRow(y, dx, dx + dw - 1, [&](int x0, int count) {
			int runX = -1;
			Pixel runColor = 0;
			std::uint8_t runAlpha = 0;
			auto flushRun = [&](int end) {
				if (runX < 0) return;
				state_->globalAlpha_ = runAlpha;
				appendPresentFillRect(runX, y, end - runX, 1, runColor);
				runX = -1;
			};
			for (int x = x0; x < x0 + count; ++x) {
				Pixel color = 0;
				std::uint8_t a = 0;
				if (insideRoundedBox(x, y, dx, dy, dw, dh, radius)) {
					int sx = (((x - dx) * 2 + 1) * srcWidth) / (dw * 2);
					if (sx > srcWidth - 1) sx = srcWidth - 1;
					color = pixels[row + static_cast<std::size_t>(sx)];
					if (state_->imageTint_) color = gea::framework::graphics::pixel::blendNative(state_->imageTintColor_, color, state_->imageTint_);
					a = alphaPixels ? alphaPixels[row + static_cast<std::size_t>(sx)] : 255;
					a = static_cast<std::uint8_t>((a * previousAlpha + 127) / 255);
				}
				if (runX >= 0 && (a != runAlpha || color != runColor)) flushRun(x);
				if (a && runX < 0) {
					runX = x;
					runColor = color;
					runAlpha = a;
				}
			}
			flushRun(x0 + count);
		});
	}
	state_->globalAlpha_ = previousAlpha;
}
void CanvasRenderingContext2D::drawImageCircle(int imageId, double x, double y, double w, double h) { drawImageCircle(imageId, rounded(x), rounded(y), rounded(w), rounded(h)); }
void CanvasRenderingContext2D::drawImageRotated90CW(int, int, int, int, int) {}
void CanvasRenderingContext2D::drawImageRotated90CW(int imageId, double x, double y, double w, double h) { drawImageRotated90CW(imageId, rounded(x), rounded(y), rounded(w), rounded(h)); }
void CanvasRenderingContext2D::drawImageTiledX(int, int, int, int) {}
void CanvasRenderingContext2D::drawImageTiledX(int imageId, double x, double y, double w) { drawImageTiledX(imageId, rounded(x), rounded(y), rounded(w)); }
void CanvasRenderingContext2D::pushClip(int x, int y, int w, int h)
{
	int x0 = x, y0 = y, x1 = x + w - 1, y1 = y + h - 1;
	ClipMask *mask = nullptr;
	if (gDirectClipDepth > 0) {
		const DirectClip &parent = gDirectClips[gDirectClipDepth - 1];
		x0 = std::max(x0, parent.x0);
		y0 = std::max(y0, parent.y0);
		x1 = std::min(x1, parent.x1);
		y1 = std::min(y1, parent.y1);
		// Inside a mask clip, a rectangle keeps the mask's pixels in it.
		if (parent.mask && x0 <= x1 && y0 <= y1) {
			mask = newClipMask(x0, y0, x1 - x0 + 1, y1 - y0 + 1);
			if (mask)
				for (int row = y0; row <= y1; ++row)
					for (int col = x0; col <= x1; ++col)
						if (parent.mask->test(col, row)) mask->setSpan(row, col, col);
		}
	}
	pushDirectClip(x0, y0, x1, y1, mask);
}

void CanvasRenderingContext2D::popClip()
{
	if (gDirectClipDepth <= 0) return;
	freeClipMask(gDirectClips[--gDirectClipDepth].mask);
	gDirectClips[gDirectClipDepth].mask = nullptr;
}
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
	// Every draw on a surface ends here: under a mask clip, undo what it
	// changed outside the shape. The innermost mask is the intersection of all.
	if (gAppClipMaskCount > 0) {
		if (auto *surface = canvas()) {
			for (int i = gAppClipDepth - 1; i >= 0; --i) {
				if (gAppClips[i] == surface && gAppClipMasks[i]) {
					restoreClipOutside(*gAppClipMasks[i], *surface);
					break;
				}
			}
		}
	}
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
	const auto parsed = parseCanvasColorRgba(value);
	state_->fillStyle_ = parsed.color;
	state_->fillAlpha_ = parsed.alpha;
	state_->fillStyleSource_ = value;
	state_->fillStyleCached_ = true;
}

void CanvasRenderingContext2D::setFillStyleRgb565(gea::framework::graphics::pixel::native_t color)
{
	state_->fillStyle_ = canvasRgb565(color);
	state_->fillAlpha_ = 255;
	state_->fillStyleCached_ = false;
}

void CanvasRenderingContext2D::setStrokeStyle(const std::string &value)
{
	if (state_->strokeStyleCached_ && value == state_->strokeStyleSource_) return;
	const auto parsed = parseCanvasColorRgba(value);
	state_->strokeStyle_ = parsed.color;
	state_->strokeAlpha_ = parsed.alpha;
	state_->strokeStyleSource_ = value;
	state_->strokeStyleCached_ = true;
}

void CanvasRenderingContext2D::setStrokeStyleRgb565(gea::framework::graphics::pixel::native_t color)
{
	state_->strokeStyle_ = canvasRgb565(color);
	state_->strokeAlpha_ = 255;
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
	if (state_->hasTransform_ && (state_->transform_[1] != 0.0 || state_->transform_[2] != 0.0)) {
		const std::uint8_t previousAlpha = state_->globalAlpha_;
		state_->globalAlpha_ = 255;
		fillTransformedRect(x, y, w, h, 0);
		state_->globalAlpha_ = previousAlpha;
		return;
	}
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		const double x0 = m[0] * x + m[2] * y + m[4];
		const double y0 = m[1] * x + m[3] * y + m[5];
		const double x1 = m[0] * (x + w) + m[2] * (y + h) + m[4];
		const double y1 = m[1] * (x + w) + m[3] * (y + h) + m[5];
		clearRect(rounded(std::min(x0, x1)), rounded(std::min(y0, y1)),
		          rounded(std::fabs(x1 - x0)), rounded(std::fabs(y1 - y0)));
		return;
	}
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
	surface->setGlobalAlpha(combineCanvasAlpha(state_->globalAlpha_, state_->fillAlpha_));
	surface->fillRect(x, y, w, h, state_->fillStyle_);
	gCanvasPerfStats.fillRectUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillRect(double x, double y, double w, double h)
{
	if (state_->hasTransform_ && (state_->transform_[1] != 0.0 || state_->transform_[2] != 0.0)) {
		gTotalFillRect++;
		fillTransformedRect(x, y, w, h, state_->fillStyle_);
		return;
	}
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		const double x0 = m[0] * x + m[2] * y + m[4];
		const double y0 = m[1] * x + m[3] * y + m[5];
		const double x1 = m[0] * (x + w) + m[2] * (y + h) + m[4];
		const double y1 = m[1] * (x + w) + m[3] * (y + h) + m[5];
		fillRect(rounded(std::min(x0, x1)), rounded(std::min(y0, y1)),
		         rounded(std::fabs(x1 - x0)), rounded(std::fabs(y1 - y0)));
		return;
	}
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
	surface->setGlobalAlpha(combineCanvasAlpha(state_->globalAlpha_, state_->strokeAlpha_));
	surface->strokeRect(x, y, w, h, state_->strokeStyle_);
	markDrawDirty();
}

void CanvasRenderingContext2D::strokeRect(double x, double y, double w, double h)
{
	if (state_->hasTransform_ || !state_->lineDash_.empty() || state_->lineWidth_ > 1.5) {
		const auto savedX = state_->pathX_;
		const auto savedY = state_->pathY_;
		const auto savedStarts = state_->pathStarts_;
		const bool savedArc = state_->hasArc_;
		const bool savedClosed = state_->pathClosed_;
		beginPath();
		rect(x, y, w, h);
		stroke();
		state_->pathX_ = savedX;
		state_->pathY_ = savedY;
		state_->pathStarts_ = savedStarts;
		state_->hasArc_ = savedArc;
		state_->pathClosed_ = savedClosed;
		return;
	}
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
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		state_->arcX_ = m[0] * x + m[2] * y + m[4];
		state_->arcY_ = m[1] * x + m[3] * y + m[5];
		state_->arcRadius_ = radius * std::hypot(m[0], m[1]);
	} else {
		state_->arcX_ = x;
		state_->arcY_ = y;
		state_->arcRadius_ = radius;
	}
	state_->hasArc_ = true;
}

void CanvasRenderingContext2D::moveTo(double x, double y)
{
	// Standard canvas semantics: moveTo starts a NEW subpath (it does not clear
	// the path — beginPath does). This lets one path hold many rings.
	double px = x, py = y;
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		px = m[0] * x + m[2] * y + m[4];
		py = m[1] * x + m[3] * y + m[5];
	}
	state_->pathStarts_.push_back(static_cast<int>(state_->pathX_.size()));
	state_->pathX_.push_back(px);
	state_->pathY_.push_back(py);
	state_->pathClosed_ = false;
}

void CanvasRenderingContext2D::lineTo(double x, double y)
{
	if (state_->pathX_.empty()) moveTo(x, y);
	else {
		double px = x, py = y;
		if (state_->hasTransform_) {
			const double *m = state_->transform_;
			px = m[0] * x + m[2] * y + m[4];
			py = m[1] * x + m[3] * y + m[5];
		}
		state_->pathX_.push_back(px);
		state_->pathY_.push_back(py);
	}
}

void CanvasRenderingContext2D::rect(double x, double y, double w, double h)
{
	moveTo(x, y);
	lineTo(x + w, y);
	lineTo(x + w, y + h);
	lineTo(x, y + h);
	lineTo(x, y);
	state_->pathClosed_ = true;
}

void CanvasRenderingContext2D::closePath()
{
	state_->pathClosed_ = true;
}

void CanvasRenderingContext2D::clip()
{
	if (gBackdropPrefix.active) endBackdropPrefix();
	double minX = 0.0, minY = 0.0, maxX = 0.0, maxY = 0.0;
	if (!pathBounds(*state_, minX, minY, maxX, maxY) || !(minX <= maxX && minY <= maxY)) {
		pushClip(0, 0, 0, 0);
		return;
	}
	// An axis-aligned rectangle is the canvas's own rectangle clip.
	if (pathIsAxisRect(*state_)) {
		const int x0 = rounded(minX), y0 = rounded(minY);
		pushClip(x0, y0, std::max(0, rounded(maxX) - x0), std::max(0, rounded(maxY) - y0));
		return;
	}
	// Any other shape: the rectangle clip of its box, plus a mask that puts back
	// whatever a draw changes in the box outside the shape (markDrawDirty).
	int x0, y0, x1, y1;  // x1, y1 exclusive
	if (state_->hasArc_) {
		const int r = rounded(state_->arcRadius_);
		x0 = rounded(state_->arcX_) - r;
		y0 = rounded(state_->arcY_) - r;
		x1 = x0 + 2 * r + 1;
		y1 = y0 + 2 * r + 1;
	} else {
		x0 = static_cast<int>(std::floor(std::max(minX, -1e9)));
		y0 = static_cast<int>(std::floor(std::max(minY, -1e9)));
		x1 = static_cast<int>(std::ceil(std::min(maxX, 1e9)));
		y1 = static_cast<int>(std::ceil(std::min(maxY, 1e9)));
	}
	const int depth = gAppClipDepth;
	pushClip(x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0));
	if (gAppClipDepth == depth) return;
	gea::framework::graphics::Canvas *surface = gAppClips[depth];
	int cx0 = 0, cy0 = 0, cx1 = -1, cy1 = -1;
	surface->currentClip(&cx0, &cy0, &cx1, &cy1);
	cx0 = std::max(cx0, 0);
	cy0 = std::max(cy0, 0);
	cx1 = std::min(cx1, surface->width() - 1);
	cy1 = std::min(cy1, surface->height() - 1);
	if (cx0 > cx1 || cy0 > cy1) return;  // the rectangle clip already hides everything
	ClipMask *mask = newClipMask(cx0, cy0, cx1 - cx0 + 1, cy1 - cy0 + 1);
	if (!mask) return;  // out of memory: the box clip stays
	rasterizeClipPath(*state_, *mask);
	for (int i = depth - 1; i >= 0; --i) {
		if (gAppClips[i] == surface && gAppClipMasks[i]) {
			intersectClipMask(*mask, *gAppClipMasks[i]);
			break;
		}
	}
	if (!captureClipOutside(*mask, *surface)) {
		freeClipMask(mask);
		return;
	}
	gAppClipMasks[depth] = mask;
	gAppClipMaskCount++;
}

void CanvasRenderingContext2D::save()
{
	CanvasSavedState saved;
	saved.fillStyle_ = state_->fillStyle_;
	saved.strokeStyle_ = state_->strokeStyle_;
	saved.fillStyleSource_ = state_->fillStyleSource_;
	saved.strokeStyleSource_ = state_->strokeStyleSource_;
	saved.fillStyleCached_ = state_->fillStyleCached_;
	saved.strokeStyleCached_ = state_->strokeStyleCached_;
	saved.lineWidth_ = state_->lineWidth_;
	saved.lineDash_ = state_->lineDash_;
	saved.lineDashOffset_ = state_->lineDashOffset_;
	saved.fontScale_ = state_->fontScale_;
	saved.fontFamilyId_ = state_->fontFamilyId_;
	saved.fontSizePx_ = state_->fontSizePx_;
	saved.lastFontStr_ = state_->lastFontStr_;
	saved.globalAlpha_ = state_->globalAlpha_;
	saved.fillAlpha_ = state_->fillAlpha_;
	saved.strokeAlpha_ = state_->strokeAlpha_;
	for (int i = 0; i < 6; ++i) saved.transform_[i] = state_->transform_[i];
	saved.hasTransform_ = state_->hasTransform_;
	saved.clipDepth_ = gAppClipDepth;
	state_->stateStack_.push_back(std::move(saved));
}

void CanvasRenderingContext2D::restore()
{
	if (state_->stateStack_.empty()) return;
	CanvasSavedState saved = std::move(state_->stateStack_.back());
	state_->stateStack_.pop_back();
	state_->fillStyle_ = saved.fillStyle_;
	state_->strokeStyle_ = saved.strokeStyle_;
	state_->fillStyleSource_ = std::move(saved.fillStyleSource_);
	state_->strokeStyleSource_ = std::move(saved.strokeStyleSource_);
	state_->fillStyleCached_ = saved.fillStyleCached_;
	state_->strokeStyleCached_ = saved.strokeStyleCached_;
	state_->lineWidth_ = saved.lineWidth_;
	state_->lineDash_ = std::move(saved.lineDash_);
	state_->lineDashOffset_ = saved.lineDashOffset_;
	state_->fontScale_ = saved.fontScale_;
	state_->fontFamilyId_ = saved.fontFamilyId_;
	state_->fontSizePx_ = saved.fontSizePx_;
	state_->lastFontStr_ = std::move(saved.lastFontStr_);
	state_->globalAlpha_ = saved.globalAlpha_;
	state_->fillAlpha_ = saved.fillAlpha_;
	state_->strokeAlpha_ = saved.strokeAlpha_;
	for (int i = 0; i < 6; ++i) state_->transform_[i] = saved.transform_[i];
	state_->hasTransform_ = saved.hasTransform_;
	while (gAppClipDepth > saved.clipDepth_) popClip();
}

void CanvasRenderingContext2D::setTransform(double a, double b, double c, double d, double e, double f)
{
	if (!std::isfinite(a) || !std::isfinite(b) || !std::isfinite(c) ||
	    !std::isfinite(d) || !std::isfinite(e) || !std::isfinite(f))
		return;
	state_->transform_[0] = a;
	state_->transform_[1] = b;
	state_->transform_[2] = c;
	state_->transform_[3] = d;
	state_->transform_[4] = e;
	state_->transform_[5] = f;
	state_->hasTransform_ = !(a == 1.0 && b == 0.0 && c == 0.0 && d == 1.0 && e == 0.0 && f == 0.0);
}

void CanvasRenderingContext2D::resetTransform()
{
	setTransform(1.0, 0.0, 0.0, 1.0, 0.0, 0.0);
}

void CanvasRenderingContext2D::transform(double a, double b, double c, double d, double e, double f)
{
	const double *m = state_->transform_;
	setTransform(m[0] * a + m[2] * b, m[1] * a + m[3] * b,
	             m[0] * c + m[2] * d, m[1] * c + m[3] * d,
	             m[0] * e + m[2] * f + m[4], m[1] * e + m[3] * f + m[5]);
}

void CanvasRenderingContext2D::scale(double sx, double sy)
{
	transform(sx, 0.0, 0.0, sy, 0.0, 0.0);
}

void CanvasRenderingContext2D::translate(double tx, double ty)
{
	transform(1.0, 0.0, 0.0, 1.0, tx, ty);
}

void CanvasRenderingContext2D::rotate(double radians)
{
	const double c = std::cos(radians), s = std::sin(radians);
	transform(c, s, -s, c, 0.0, 0.0);
}

void CanvasRenderingContext2D::setLineDash(const std::vector<double> &segments)
{
	for (double v : segments)
		if (!std::isfinite(v) || v < 0.0) return;
	state_->lineDash_ = segments;
	if (state_->lineDash_.size() % 2 == 1) {
		const std::size_t n = state_->lineDash_.size();
		state_->lineDash_.reserve(n * 2);
		for (std::size_t i = 0; i < n; ++i) state_->lineDash_.push_back(state_->lineDash_[i]);
	}
	double total = 0.0;
	for (double v : state_->lineDash_) total += v;
	if (total <= 0.0) state_->lineDash_.clear();
}

void CanvasRenderingContext2D::setLineDashOffset(double offset)
{
	if (std::isfinite(offset)) state_->lineDashOffset_ = offset;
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
	if (!rec) {
		applyDrawState(*surface);
		surface->setGlobalAlpha(combineCanvasAlpha(state_->globalAlpha_, state_->fillAlpha_));
	}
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
	polygonRows(state_->pathX_.data(), state_->pathY_.data(), state_->pathStarts_.data(), state_->pathStarts_.size(), n,
	            yTop, yBot, [&](int y, int xa, int xb) {
		if (rec) appendPresentFillRect(xa, y, xb - xa, 1, state_->fillStyle_);
		else surface->fillRect(xa, y, xb - xa, 1, state_->fillStyle_);
	});
	if (!rec) markDrawDirty();
}

// fillRect/clearRect under a rotation or skew: the transformed rectangle is a
// quad, filled with the path fill's span rule.
void CanvasRenderingContext2D::fillTransformedRect(double x, double y, double w, double h,
                                                   gea::framework::graphics::pixel::native_t color)
{
	prepareBitmapOnlyDraw();
	const bool rec = recordingPresentBatch();
	auto *surface = rec ? canvas() : drawingCanvas();
	if (!surface) return;
	if (!rec) applyDrawState(*surface);
	const double *m = state_->transform_;
	const double ux[4] = {x, x + w, x + w, x};
	const double uy[4] = {y, y, y + h, y + h};
	double xs[4], ys[4];
	double minY = 1e30, maxY = -1e30;
	for (int i = 0; i < 4; ++i) {
		xs[i] = m[0] * ux[i] + m[2] * uy[i] + m[4];
		ys[i] = m[1] * ux[i] + m[3] * uy[i] + m[5];
		minY = std::min(minY, ys[i]);
		maxY = std::max(maxY, ys[i]);
	}
	if (!std::isfinite(minY) || !std::isfinite(maxY)) return;
	const int starts[1] = {0};
	const int yTop = std::max(0, static_cast<int>(std::floor(minY)));
	const int yBot = std::min(surface->height() - 1, static_cast<int>(std::ceil(maxY)));
	polygonRows(xs, ys, starts, 1, 4, yTop, yBot, [&](int row, int xa, int xb) {
		if (rec) appendPresentFillRect(xa, row, xb - xa, 1, color);
		else surface->fillRect(xa, row, xb - xa, 1, color);
	});
	if (!rec) markDrawDirty();
}

void CanvasRenderingContext2D::stroke()
{
	prepareBitmapOnlyDraw();
	const bool rec = recordingPresentBatch();
	auto *surface = rec ? canvas() : drawingCanvas();
	if (!surface) return;
	if (!rec) {
		applyDrawState(*surface);
		surface->setGlobalAlpha(combineCanvasAlpha(state_->globalAlpha_, state_->strokeAlpha_));
	}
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
	const double tScale = state_->hasTransform_ ? std::max(0.01, std::hypot(state_->transform_[0], state_->transform_[1])) : 1.0;
	const double half = std::max(0.5, state_->lineWidth_ * tScale * 0.5);
	const bool dashed = !state_->lineDash_.empty();
	double dashPeriod = 0.0;
	if (dashed) {
		for (double v : state_->lineDash_) dashPeriod += v * tScale;
	}
#if !defined(ESP_PLATFORM)
	// Hosted targets stroke anti-aliased, as a browser does: each pixel is
	// covered by its distance to the nearest segment (a capsule per segment,
	// which also rounds every join and cap), segments combine by maximum so a
	// joint is not blended twice, and each row is blended once. The quad path
	// below snaps every corner to a whole pixel, so a plotted curve came out
	// visibly stepped. Microcontrollers keep the quad path: no per-pixel
	// distance work in their frame budget.
	if (!rec && !dashed) {
		int cx0 = 0, cy0 = 0, cx1 = -1, cy1 = -1;
		surface->currentClip(&cx0, &cy0, &cx1, &cy1);
		cx0 = std::max(cx0, 0);
		cy0 = std::max(cy0, 0);
		cx1 = std::min(cx1, surface->width() - 1);
		cy1 = std::min(cy1, surface->height() - 1);
		const double reach = half + 1.0;
		double minX = state_->pathX_[0], maxX = minX, minY = state_->pathY_[0], maxY = minY;
		for (std::size_t i = 1; i < n; i++) {
			minX = std::min(minX, state_->pathX_[i]);
			maxX = std::max(maxX, state_->pathX_[i]);
			minY = std::min(minY, state_->pathY_[i]);
			maxY = std::max(maxY, state_->pathY_[i]);
		}
		const int bx0 = std::max(cx0, static_cast<int>(std::floor(minX - reach)));
		const int by0 = std::max(cy0, static_cast<int>(std::floor(minY - reach)));
		const int bx1 = std::min(cx1, static_cast<int>(std::ceil(maxX + reach)));
		const int by1 = std::min(cy1, static_cast<int>(std::ceil(maxY + reach)));
		if (bx0 > bx1 || by0 > by1) return;
		const int bw = bx1 - bx0 + 1;
		const int bh = by1 - by0 + 1;
		thread_local std::vector<std::uint8_t> coverage;
		thread_local std::vector<int> rowSpan;
		coverage.assign(static_cast<std::size_t>(bw) * static_cast<std::size_t>(bh), 0);
		rowSpan.assign(static_cast<std::size_t>(bh) * 2, 0);
		for (int r = 0; r < bh; r++) {
			rowSpan[static_cast<std::size_t>(r) * 2] = bw;
			rowSpan[static_cast<std::size_t>(r) * 2 + 1] = -1;
		}
		auto capsule = [&](double x0, double y0, double x1, double y1) {
			const double dx = x1 - x0;
			const double dy = y1 - y0;
			const double len2 = dx * dx + dy * dy;
			const int sx0 = std::max(bx0, static_cast<int>(std::floor(std::min(x0, x1) - reach)));
			const int sx1 = std::min(bx1, static_cast<int>(std::ceil(std::max(x0, x1) + reach)));
			const int sy0 = std::max(by0, static_cast<int>(std::floor(std::min(y0, y1) - reach)));
			const int sy1 = std::min(by1, static_cast<int>(std::ceil(std::max(y0, y1) + reach)));
			for (int py = sy0; py <= sy1; py++) {
				const double cy = py + 0.5;
				std::uint8_t *row = &coverage[static_cast<std::size_t>(py - by0) * static_cast<std::size_t>(bw)];
				int lo = bw, hi = -1;
				for (int px = sx0; px <= sx1; px++) {
					const double cx = px + 0.5;
					double t = len2 > 1e-12 ? ((cx - x0) * dx + (cy - y0) * dy) / len2 : 0.0;
					t = std::max(0.0, std::min(1.0, t));
					const double ex = cx - (x0 + t * dx);
					const double ey = cy - (y0 + t * dy);
					const double c = half + 0.5 - std::sqrt(ex * ex + ey * ey);
					if (c <= 0.0) continue;
					const auto v = static_cast<std::uint8_t>(c >= 1.0 ? 255 : static_cast<int>(c * 255.0 + 0.5));
					std::uint8_t &cell = row[px - bx0];
					if (v > cell) cell = v;
					lo = std::min(lo, px - bx0);
					hi = std::max(hi, px - bx0);
				}
				if (hi >= lo) {
					int &rlo = rowSpan[static_cast<std::size_t>(py - by0) * 2];
					int &rhi = rowSpan[static_cast<std::size_t>(py - by0) * 2 + 1];
					rlo = std::min(rlo, lo);
					rhi = std::max(rhi, hi);
				}
			}
		};
		const std::size_t nStartsAa = state_->pathStarts_.size();
		for (std::size_t s = 0; s < nStartsAa; s++) {
			const std::size_t a = static_cast<std::size_t>(state_->pathStarts_[s]);
			const std::size_t b = (s + 1 < nStartsAa) ? static_cast<std::size_t>(state_->pathStarts_[s + 1]) : n;
			if (b - a < 2) continue;
			const std::size_t lastSeg = state_->pathClosed_ ? b : b - 1;
			for (std::size_t i = a; i < lastSeg; i++) {
				const std::size_t j = (i + 1 < b) ? i + 1 : a;
				capsule(state_->pathX_[i], state_->pathY_[i], state_->pathX_[j], state_->pathY_[j]);
			}
		}
		for (int r = 0; r < bh; r++) {
			const int lo = rowSpan[static_cast<std::size_t>(r) * 2];
			const int hi = rowSpan[static_cast<std::size_t>(r) * 2 + 1];
			if (hi < lo) continue;
			surface->blendCoverageRow(by0 + r, bx0 + lo, hi - lo + 1,
			                          &coverage[static_cast<std::size_t>(r) * static_cast<std::size_t>(bw) + static_cast<std::size_t>(lo)],
			                          state_->strokeStyle_);
		}
		markDrawDirty();
		return;
	}
#endif
	auto emitQuad = [&](double x0, double y0, double x1, double y1) {
		const double dx = x1 - x0;
		const double dy = y1 - y0;
		const double len = std::sqrt(dx * dx + dy * dy);
		if (len < 1e-6) return;
		const double px = -dy / len * half;
		const double py = dx / len * half;
		const int ax0 = rounded(x0 + px), ay0 = rounded(y0 + py);
		const int ax1 = rounded(x0 - px), ay1 = rounded(y0 - py);
		const int bx0 = rounded(x1 + px), by0 = rounded(y1 + py);
		const int bx1 = rounded(x1 - px), by1 = rounded(y1 - py);
		if (rec) {
			appendPresentFillTriangle(ax0, ay0, ax1, ay1, bx1, by1, state_->strokeStyle_);
			appendPresentFillTriangle(ax0, ay0, bx1, by1, bx0, by0, state_->strokeStyle_);
		} else {
			surface->fillTriangle(ax0, ay0, ax1, ay1, bx1, by1, state_->strokeStyle_);
			surface->fillTriangle(ax0, ay0, bx1, by1, bx0, by0, state_->strokeStyle_);
		}
	};
	const std::size_t nStarts = state_->pathStarts_.size();
	for (std::size_t s = 0; s < nStarts; s++) {
		const std::size_t a = static_cast<std::size_t>(state_->pathStarts_[s]);
		const std::size_t b = (s + 1 < nStarts) ? static_cast<std::size_t>(state_->pathStarts_[s + 1]) : n;
		if (b - a < 2) continue;
		const std::size_t lastSeg = state_->pathClosed_ ? b : b - 1;
		if (!dashed || dashPeriod <= 0.0) {
			for (std::size_t i = a; i < lastSeg; i++) {
				const std::size_t j = (i + 1 < b) ? i + 1 : a;  // wrap when closed
				emitQuad(state_->pathX_[i], state_->pathY_[i], state_->pathX_[j], state_->pathY_[j]);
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
		} else {
			double offset = std::fmod(state_->lineDashOffset_ * tScale, dashPeriod);
			if (offset < 0.0) offset += dashPeriod;
			std::size_t dashIdx = 0;
			double dashRem = state_->lineDash_[0] * tScale;
			while (offset >= dashRem && dashRem >= 0.0) {
				offset -= dashRem;
				dashIdx = (dashIdx + 1) % state_->lineDash_.size();
				dashRem = state_->lineDash_[dashIdx] * tScale;
			}
			dashRem -= offset;
			for (std::size_t i = a; i < lastSeg; i++) {
				const std::size_t j = (i + 1 < b) ? i + 1 : a;
				const double sx = state_->pathX_[i], sy = state_->pathY_[i];
				const double dx = state_->pathX_[j] - sx, dy = state_->pathY_[j] - sy;
				const double segLen = std::sqrt(dx * dx + dy * dy);
				if (segLen < 1e-6) continue;
				double pos = 0.0;
				while (pos < segLen - 1e-6) {
					const double step = std::min(dashRem, segLen - pos);
					if ((dashIdx % 2) == 0 && step > 1e-6) {
						const double t0 = pos / segLen;
						const double t1 = (pos + step) / segLen;
						emitQuad(sx + dx * t0, sy + dy * t0, sx + dx * t1, sy + dy * t1);
					}
					pos += step;
					dashRem -= step;
					if (dashRem <= 1e-6) {
						dashIdx = (dashIdx + 1) % state_->lineDash_.size();
						dashRem = state_->lineDash_[dashIdx] * tScale;
					}
				}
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
	surface->setGlobalAlpha(combineCanvasAlpha(state_->globalAlpha_, state_->fillAlpha_));
	// HTML Canvas default textBaseline is "alphabetic", whereas surface->drawText
	// expects the top of the glyph box. Shift up by the font's ascender.
	if (state_->fontFamilyId_ >= 0) {
		const auto raster = gea::framework::graphics::FontRegistry::rasterizedFamily(state_->fontFamilyId_, state_->fontSizePx_);
		const int ascender = raster.valid() && raster.ascender() > 0 ? raster.ascender() : rounded(state_->fontSizePx_ * 0.8);
		surface->drawTextFontFamily(text.c_str(), x, y - ascender, state_->fillStyle_, state_->fontFamilyId_, state_->fontSizePx_);
	} else {
		const int ascender = rounded(12.0 * state_->fontScale_);
		surface->drawText(text.c_str(), x, y - ascender, state_->fillStyle_, state_->fontScale_);
	}
	gCanvasPerfStats.fillTextUs += nowUs() - started;
	markDrawDirty();
}

void CanvasRenderingContext2D::fillText(const std::string &text, double x, double y)
{
	prepareBitmapOnlyDraw();
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		const int tx = rounded(m[0] * x + m[2] * y + m[4]);
		const int ty = rounded(m[1] * x + m[3] * y + m[5]);
		const double tScale = std::max(0.25, std::hypot(m[0], m[1]));
		if (std::fabs(tScale - 1.0) > 1e-3) {
			const int prevPx = state_->fontSizePx_;
			const float prevScale = state_->fontScale_;
			state_->fontSizePx_ = std::max(6, rounded(static_cast<double>(prevPx) * tScale));
			state_->fontScale_ = static_cast<float>(prevScale * tScale);
			fillText(text, tx, ty);
			state_->fontSizePx_ = prevPx;
			state_->fontScale_ = prevScale;
			return;
		}
		fillText(text, tx, ty);
		return;
	}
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
	if (state_->hasTransform_) {
		auto &images = gea::framework::graphics::ImageStore::instance();
		const int srcW = images.width(imageId);
		const int srcH = images.height(imageId);
		if (srcW <= 0 || srcH <= 0) return;
		const double *m = state_->transform_;
		if (transformNeedsResample(m)) {
			drawImageTransformed(imageId, dx, dy, srcW, srcH);
			return;
		}
		// Translate/scale: the existing blits at the transformed box.
		const int x = rounded(m[0] * dx + m[4]);
		const int y = rounded(m[3] * dy + m[5]);
		const int w = rounded(m[0] * srcW);
		const int h = rounded(m[3] * srcH);
		if (w == srcW && h == srcH) drawImage(imageId, x, y);
		else drawImage(imageId, x, y, w, h);
		return;
	}
	drawImage(imageId, rounded(dx), rounded(dy));
}

// drawImage under a rotation, skew or mirroring: an inverse-mapped
// nearest-neighbour blit of the whole image into the user-space box.
void CanvasRenderingContext2D::drawImageTransformed(int imageId, double dx, double dy, double dw, double dh)
{
	prepareBitmapOnlyDraw();
	gTotalDrawImage++;
	auto &images = gea::framework::graphics::ImageStore::instance();
	const int srcW = images.width(imageId);
	const int srcH = images.height(imageId);
	const gea::framework::graphics::pixel::native_t *pixels = images.currentPixels(imageId);
	if (!pixels || srcW <= 0 || srcH <= 0) { gTotalDrawImageNullPixels++; return; }
	const std::uint8_t *alpha = images.currentAlpha(imageId);
	auto *surface = drawingCanvas();
	if (!surface) return;
	const std::int64_t started = nowUs();
	gCanvasPerfStats.drawImageCalls++;
	applyDrawState(*surface);
	drawTransformedImage(*surface, state_->transform_, dx, dy, dw, dh, srcW, srcH,
	                     [&](int sx, int sy, gea::framework::graphics::pixel::native_t &color, std::uint8_t &a) {
		const std::size_t index = static_cast<std::size_t>(sy) * static_cast<std::size_t>(srcW) + static_cast<std::size_t>(sx);
		color = pixels[index];
		a = alpha ? alpha[index] : 255;
	});
	gCanvasPerfStats.drawImageUs += nowUs() - started;
	markDrawDirty();
}

// Canvas-to-canvas drawImage under a rotation, skew or mirroring. The source
// rectangle (all of it when sw < 0) is copied first, so a canvas drawn onto
// itself reads its pixels from before the draw.
void CanvasRenderingContext2D::drawCanvasTransformed(NodeHandle sourceCanvas, double sx, double sy, double sw, double sh,
                                                     double dx, double dy, double dw, double dh)
{
	prepareBitmapOnlyDraw();
	if (!sourceCanvas.valid()) return;
	materializeRetainedCanvas(sourceCanvas.id());
	const auto *src = Tree::instance().canvas(sourceCanvas.id());
	if (!src || !src->pixels() || src->width() <= 0 || src->height() <= 0) return;
	if (sw < 0.0) {
		sx = 0.0;
		sy = 0.0;
		sw = src->width();
		sh = src->height();
	}
	if (dw < 0.0) {
		dw = sw;
		dh = sh;
	}
	const int isx = std::clamp(rounded(sx), 0, src->width());
	const int isy = std::clamp(rounded(sy), 0, src->height());
	const int isw = std::clamp(rounded(sw), 0, src->width() - isx);
	const int ish = std::clamp(rounded(sh), 0, src->height() - isy);
	if (isw <= 0 || ish <= 0) return;
	auto *surface = drawingCanvas();
	if (!surface) return;
	std::vector<gea::framework::graphics::pixel::native_t> sub(static_cast<std::size_t>(isw) * static_cast<std::size_t>(ish));
	for (int row = 0; row < ish; ++row)
		for (int col = 0; col < isw; ++col)
			sub[static_cast<std::size_t>(row) * static_cast<std::size_t>(isw) + static_cast<std::size_t>(col)] =
			    src->readPixelNative(isx + col, isy + row);
	applyDrawState(*surface);
	drawTransformedImage(*surface, state_->transform_, dx, dy, dw, dh, isw, ish,
	                     [&](int px, int py, gea::framework::graphics::pixel::native_t &color, std::uint8_t &a) {
		color = sub[static_cast<std::size_t>(py) * static_cast<std::size_t>(isw) + static_cast<std::size_t>(px)];
		a = 255;
	});
	markDrawDirty();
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
	if (state_->hasTransform_ && transformNeedsResample(state_->transform_)) {
		drawImageTransformed(imageId, dx, dy, dw, dh);
		return;
	}
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		const double x0 = m[0] * dx + m[2] * dy + m[4];
		const double y0 = m[1] * dx + m[3] * dy + m[5];
		const double x1 = m[0] * (dx + dw) + m[2] * (dy + dh) + m[4];
		const double y1 = m[1] * (dx + dw) + m[3] * (dy + dh) + m[5];
		drawImage(imageId, rounded(std::min(x0, x1)), rounded(std::min(y0, y1)),
		          rounded(std::fabs(x1 - x0)), rounded(std::fabs(y1 - y0)));
		return;
	}
	drawImage(imageId, rounded(dx), rounded(dy), rounded(dw), rounded(dh));
}

void CanvasRenderingContext2D::drawImage(NodeHandle sourceCanvas, int dx, int dy)
{
	prepareBitmapOnlyDraw();
	if (!sourceCanvas.valid()) return;
	materializeRetainedCanvas(sourceCanvas.id());
	const auto *src = Tree::instance().canvas(sourceCanvas.id());
	if (!src || !src->pixels() || src->width() <= 0 || src->height() <= 0) return;
	auto *surface = drawingCanvas();
	if (!surface) return;
	applyDrawState(*surface);
	surface->drawImage(src->pixels(), nullptr, src->width(), src->height(), dx, dy);
	markDrawDirty();
}

void CanvasRenderingContext2D::drawImage(NodeHandle sourceCanvas, double dx, double dy)
{
	prepareBitmapOnlyDraw();
	if (state_->hasTransform_ && transformNeedsResample(state_->transform_)) {
		drawCanvasTransformed(sourceCanvas, 0.0, 0.0, -1.0, -1.0, dx, dy, -1.0, -1.0);
		return;
	}
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		const double x0 = m[0] * dx + m[2] * dy + m[4];
		const double y0 = m[1] * dx + m[3] * dy + m[5];
		const double sx = std::hypot(m[0], m[1]);
		const double sy = std::hypot(m[2], m[3]);
		if (std::fabs(sx - 1.0) > 1e-3 || std::fabs(sy - 1.0) > 1e-3) {
			if (!sourceCanvas.valid()) return;
			materializeRetainedCanvas(sourceCanvas.id());
			const auto *src = Tree::instance().canvas(sourceCanvas.id());
			if (!src || src->width() <= 0 || src->height() <= 0) return;
			drawImage(sourceCanvas, rounded(x0), rounded(y0),
			          rounded(src->width() * sx), rounded(src->height() * sy));
			return;
		}
		drawImage(sourceCanvas, rounded(x0), rounded(y0));
		return;
	}
	drawImage(sourceCanvas, rounded(dx), rounded(dy));
}

void CanvasRenderingContext2D::drawImage(NodeHandle sourceCanvas, int dx, int dy, int dw, int dh)
{
	prepareBitmapOnlyDraw();
	if (!sourceCanvas.valid() || dw <= 0 || dh <= 0) return;
	materializeRetainedCanvas(sourceCanvas.id());
	const auto *src = Tree::instance().canvas(sourceCanvas.id());
	if (!src || !src->pixels() || src->width() <= 0 || src->height() <= 0) return;
	auto *surface = drawingCanvas();
	if (!surface) return;
	applyDrawState(*surface);
	surface->drawImage(src->pixels(), nullptr, src->width(), src->height(), dx, dy, dw, dh, false, false);
	markDrawDirty();
}

void CanvasRenderingContext2D::drawImage(NodeHandle sourceCanvas, double dx, double dy, double dw, double dh)
{
	prepareBitmapOnlyDraw();
	if (state_->hasTransform_ && transformNeedsResample(state_->transform_)) {
		if (dw > 0.0 && dh > 0.0) drawCanvasTransformed(sourceCanvas, 0.0, 0.0, -1.0, -1.0, dx, dy, dw, dh);
		return;
	}
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		const double x0 = m[0] * dx + m[2] * dy + m[4];
		const double y0 = m[1] * dx + m[3] * dy + m[5];
		const double x1 = m[0] * (dx + dw) + m[2] * (dy + dh) + m[4];
		const double y1 = m[1] * (dx + dw) + m[3] * (dy + dh) + m[5];
		drawImage(sourceCanvas, rounded(std::min(x0, x1)), rounded(std::min(y0, y1)),
		          rounded(std::fabs(x1 - x0)), rounded(std::fabs(y1 - y0)));
		return;
	}
	drawImage(sourceCanvas, rounded(dx), rounded(dy), rounded(dw), rounded(dh));
}

void CanvasRenderingContext2D::drawImage(NodeHandle sourceCanvas, double sx, double sy, double sw, double sh,
                                         double dx, double dy, double dw, double dh)
{
	prepareBitmapOnlyDraw();
	if (!sourceCanvas.valid() || sw <= 0.0 || sh <= 0.0 || dw <= 0.0 || dh <= 0.0) return;
	if (state_->hasTransform_ && transformNeedsResample(state_->transform_)) {
		drawCanvasTransformed(sourceCanvas, sx, sy, sw, sh, dx, dy, dw, dh);
		return;
	}
	materializeRetainedCanvas(sourceCanvas.id());
	const auto *src = Tree::instance().canvas(sourceCanvas.id());
	if (!src || !src->pixels() || src->width() <= 0 || src->height() <= 0) return;
	auto *surface = drawingCanvas();
	if (!surface || !surface->pixels()) return;
	int idx = rounded(dx), idy = rounded(dy), idw = rounded(dw), idh = rounded(dh);
	if (state_->hasTransform_) {
		const double *m = state_->transform_;
		const double x0 = m[0] * dx + m[2] * dy + m[4];
		const double y0 = m[1] * dx + m[3] * dy + m[5];
		const double x1 = m[0] * (dx + dw) + m[2] * (dy + dh) + m[4];
		const double y1 = m[1] * (dx + dw) + m[3] * (dy + dh) + m[5];
		idx = rounded(std::min(x0, x1));
		idy = rounded(std::min(y0, y1));
		idw = rounded(std::fabs(x1 - x0));
		idh = rounded(std::fabs(y1 - y0));
	}
	const int isx = std::clamp(rounded(sx), 0, src->width());
	const int isy = std::clamp(rounded(sy), 0, src->height());
	const int isw = std::clamp(rounded(sw), 0, src->width() - isx);
	const int ish = std::clamp(rounded(sh), 0, src->height() - isy);
	if (isw <= 0 || ish <= 0 || idw <= 0 || idh <= 0) return;
	// Copy source sub-rect into a contiguous temporary buffer so overlapping self-blits
	// (e.g. scrolling a waterfall spectrogram canvas onto itself) are always safe.
	std::vector<gea::framework::graphics::pixel::native_t> sub(static_cast<std::size_t>(isw) * static_cast<std::size_t>(ish));
	for (int row = 0; row < ish; ++row) {
		for (int col = 0; col < isw; ++col) {
			sub[static_cast<std::size_t>(row) * static_cast<std::size_t>(isw) + static_cast<std::size_t>(col)] =
			    src->readPixelNative(isx + col, isy + row);
		}
	}
	applyDrawState(*surface);
	if (isw == idw && ish == idh) {
		surface->drawImage(sub.data(), nullptr, isw, ish, idx, idy);
	} else {
		surface->drawImage(sub.data(), nullptr, isw, ish, idx, idy, idw, idh, false, false);
	}
	markDrawDirty();
}

// Measuring reads font metrics only. Asking for a drawing surface here would
// replay the batch recorded so far and drop it off the display present path.
double CanvasRenderingContext2D::measureTextInkCenter(const std::string &text)
{
	return static_cast<double>(
		gea::framework::graphics::Canvas::measureTextInkCenterFontFamily(text.c_str(), state_->fontFamilyId_, state_->fontSizePx_));
}

CanvasTextMetrics CanvasRenderingContext2D::measureText(const std::string &text)
{
	CanvasTextMetrics m{};
	if (state_->fontFamilyId_ >= 0) {
		m.width = static_cast<double>(
			gea::framework::graphics::Canvas::measureTextFontFamily(text.c_str(), state_->fontFamilyId_, state_->fontSizePx_));
	} else {
		std::size_t glyphs = 0;
		for (unsigned char ch : text)
			if ((ch & 0xC0u) != 0x80u) ++glyphs;
		const int glyphW = std::max(1, static_cast<int>(8.0f * state_->fontScale_ + 0.5f));
		m.width = static_cast<double>(glyphs * static_cast<std::size_t>(glyphW));
	}
	return m;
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
	if (ClipMask *mask = gAppClipMasks[gAppClipDepth]) {
		freeClipMask(mask);
		gAppClipMasks[gAppClipDepth] = nullptr;
		gAppClipMaskCount--;
	}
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
	}
	else
	{
		// An old display-backed slot must leave that mode after eligibility changes.
		// Owned/retained slots need no pixels until an operation demands fallback.
		if (nodeId_ >= 0 && Tree::instance().isDisplayBackedCanvas(nodeId_))
			Tree::instance().ensureCanvas(nodeId_);
		state_->presentRecording_ = true;
		state_->batchCanvas_ = nullptr;
	}
	// A mask clip still pushed from before applies to draws on the bitmap
	// (markDrawDirty); recorded commands would replay past it.
	if (gAppClipMaskCount > 0)
		(void)drawingCanvas();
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
