// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include "svg_element.h"
#include "node.h"
#include "input_retirement.h"
#include <stdexcept>
#include <algorithm>
#include <string>
#include <image.h>
#include "canvas_element.h"
#include "canvas_hw.h"
#include "display.h"
#include "host/display_orientation.h"
#include "mirror.h"
#include "node_lifecycle.h"
#include "tree_state.h"
#include "virtual_keyboard.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace gea::embedded::ui {

// Internal cross-TU cleanup; no public/native SDK surface.
void resetTreeEventStorage();

namespace {

bool nodeCanDrawWithoutCanvas(const Node &node)
{
	if (node.computedStyle().display == 1) return false;
	if (node.type == NodeType::Canvas) return false;
	// A <camera> leaf paints itself from the platform preview buffer (or a
	// native overlay), never via the box renderer — treat it like a canvas.
	if (node.type == NodeType::Camera) return false;
	if (node.type == NodeType::Lottie) return false;
	if (node.computedStyle().has_bg || hasAnyBorder(node.computedStyle())) return true;
	if (node.type == NodeType::Text && !node.text.empty()) return true;
	if (node.type == NodeType::Image && node.image_id >= 0) return true;
	if (node.type == NodeType::VirtualList) return true;
	if (isViewLikeNodeType(node.type) && node.computedStyle().overflow == 2) return true;
	return false;
}

// Diagnostics for GEADEV: why/how often the display-backed gate fails.
int gDisplayBackedFailReason = 0;
int gDisplayBackedFailExtra = 0;
int gDisplayBackedFailCount = 0;
int gCanvasRebindCount = 0;
int gCanvasLastMode = -1;

bool canUseDisplayFramebuffer(TreeState &state, int id, int width, int height)
{
#if GEA_EMBEDDED_DISPLAY_BANDED_UI
	return false;
#endif
#ifdef __EMSCRIPTEN__
	// Web/WASM: the display "panel" IS the framebuffer the document render paints
	// into (the browser scans it out after every frame; there is no separate GRAM).
	// A display-backed canvas presents during the rAF phase, but the per-frame
	// document render (Application::frame -> Document::frame, which runs AFTER the
	// rAF callbacks) repaints that same framebuffer from the retained display list,
	// clobbering the canvas's fresh draws with stale content — the canvas freezes
	// at its first frame and only a thin mis-located strip survives. On real panels
	// present() pushes the canvas commands to the panel over its own transport, so
	// it never collides with the framebuffer; on web the fast path's invariant
	// ("nothing else repaints my region") is violated. Use the owned-surface +
	// document-blit path on web, which composites the canvas's current pixels every
	// frame and animates correctly. (Tree-less GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT
	// builds don't come through here — with no document render there's no
	// collision, and web Display::present() rasterizes their batches directly
	// into the framebuffer.)
	(void)state;
	(void)id;
	(void)width;
	(void)height;
	return false;
#else
	if (state.mountedRoot < 0) return false;

	static int dbgFalse = 0;
	auto failWhy = [&](int reason, int extra) {
		dbgFalse++;
		gDisplayBackedFailReason = reason;
		gDisplayBackedFailExtra = extra;
		gDisplayBackedFailCount = dbgFalse;
		return false;
	};
	const int displayWidth = gea::framework::display::detail::DisplayOrientationState::width();
	const int displayHeight = gea::framework::display::detail::DisplayOrientationState::height();
	if (displayWidth <= 0 || displayHeight <= 0) return failWhy(1, 0);
	if (width != displayWidth || height != displayHeight) return failWhy(2, width);

	Node &canvasNode = state.nodes[id];
	if (canvasNode.layout.x != 0 || canvasNode.layout.y != 0) return failWhy(3, canvasNode.layout.x);
	if (canvasNode.layout.width != displayWidth ||
	    canvasNode.layout.height != displayHeight)
		return failWhy(4, canvasNode.layout.width);

	int visibleCanvasCount = 0;
	for (int i = 0; i < state.nodeCount; i++) {
		Node &node = state.nodes[i];
		if (node.computedStyle().display == 1) continue;
		if (node.type == NodeType::Canvas) visibleCanvasCount++;
		if (i != id && nodeCanDrawWithoutCanvas(node)) return failWhy(5, i);
	}

	if (visibleCanvasCount != 1) return failWhy(6, visibleCanvasCount);
	return true;
#endif
}

void resetNodeSlot(TreeState &state, int id)
{
	if (id < 0 || id >= kMaxNodes) return;
	gea::framework::identity::retire(id);
	forgetNodeCssAnimations(id);
#if GEA_UI_IMAGE_NODES
	gea::framework::graphics::ImageStore::instance().release(state.nodes[id].image_id);
#endif
	// The node's text buffer dies with the slot; retained display commands hold
	// a raw pointer into it (see DisplayList::scrubNodeText) — neutralize them
	// before NodeLifecycle::init frees the string, or a stale-list replay in the
	// gap before the next record reads freed memory.
	if (!state.nodes[id].text.empty()) DisplayList::instance().scrubNodeText(state.nodes[id].text.c_str());
	releaseRareData(id);  // releases detached listener captures after pool mutation
	// The intentional retirement above expected no live owner. A destructor
	// may clear/recreate this slot; never finish cleanup against its successor.
	if (gea::framework::identity::node(id)) return;
#if GEA_CSS_RARE_STYLE
	releaseRareStyle(state.nodes[id].mutableStyle().rare_style);  // frees the cold-style block
#endif
	state.classLists[id].clear();
	CanvasRenderingContext2D::releaseBackground(id);
	state.canvases.remove(id);
#if GEA_UI_SVG
	svg::releaseNode(id);
#endif
	LottieRenderer::releaseNode(id);
	state.nodeCommandDirty[id] = 0;
	state.nodeCommandDirtyBoundsValid[id] = 0;
	state.nodeCommandDirtyCanOverpaint[id] = 0;
	state.nodeBackdropCooldown[id] = 0;
	state.nodeInBackdrop[id] = 0;
	state.nodeActive[id] = 0;
	NodeLifecycle::init(&state.nodes[id], NodeType::View);
	LayoutEngine::instance().resetNodeLayoutState(id);
	state.nodes[id].mutableStyle().display = kDisplayNone;
}

void trimInactiveTail(TreeState &state)
{
	while (state.nodeCount > 0 && !state.nodeActive[state.nodeCount - 1]) {
		state.nodeCount--;
	}
}

bool localAbsoluteLeafTreeMutation(const TreeState &state, int child)
{
	if (child < 0 || child >= state.nodeCount) return false;
#if GEA_UI_SVG
	// SVG shapes paint through their svg's scene; validateScenes repaints it.
	if (svg::isShape(child)) return true;
#endif
	const Node &node = state.nodes[child];
	if (node.computedStyle().display == kDisplayNone) return false;
	if (node.computedStyle().position != 1) return false;
	if (node.computedStyle().width == kUnset || node.computedStyle().height == kUnset) return false;
	if (node.first_child >= 0) return false;
	if (node.type == NodeType::Text || node.type == NodeType::Canvas || node.type == NodeType::VirtualList) return false;
	if (!isViewLikeNodeType(node.type) && node.type != NodeType::Image) return false;
	if ((GEA_CSS_FILTERS ? rstyle(node.computedStyle()).filter_blur_radius : 0) > 0 || node.computedStyle().mask_right_fade_width > 0) return false;
	if ((GEA_CSS_BOX_SHADOW ? rstyle(node.computedStyle()).box_shadow_alpha : 0) > 0) return false;
	return true;
}

}  // namespace

void Tree::clear()
{
	gea::framework::identity::clear();
	LayoutEngine::instance().endLayoutPass();
	LayoutEngine::instance().releasePersistentLayoutStorage();
	auto &state = treeState();
	state.refreshSerial++;
	if (state.refreshSerial == 0) state.refreshSerial = 1;
	state.detachedRootChanges = Tree::kDetachedRepaint | Tree::kDetachedLayout;
	state.mainSyncFull = true;
	state.mainSyncNodes.clear();
	state.mainCanvasNodes.clear();
	state.detachedLayoutNodes.clear();
	state.detachedLayoutFull = true;
	state.detachedSyncNodes.clear();
	state.detachedSyncBoxes.clear();
	state.detachedSyncFull = true;
	for (int i = 0; i < state.nodeCount; i++) {
		forgetNodeCssAnimations(i);
		// Listener captures stay owned until ALL structural clear writes finish.
		state.classLists[i].clear();
	}
	resetRareStylePool();  // drop all cold-style entries; node handles reset by the Node{} loop below
	state.canvases.clear();
#if GEA_UI_SVG
	svg::clearAll();
#endif
	LottieRenderer::clearAll();
	std::memset(state.nodeActive, 0, sizeof(state.nodeActive));
	// Reset EVERY slot of state.nodes[], not just [0, nodeCount). If the
	// next app's tree has fewer nodes than the previous app's tree, the
	// leftover slots still carry stale data (transform_rotate from a
	// rotated clock hand, previous_x/y layout, blink_visible, etc.)
	// that refresh / display-list / hit-test paths assume is a clean
	// baseline. std::memset CAN'T be used here: Node contains a
	// `std::string text` member, and zeroing its internal pointer leaks
	// any heap-allocated buffer the previous app left behind AND leaves
	// the string in a state where the next operation null-derefs.
	// Per-slot assignment from a default-constructed Node invokes
	// std::string's operator= which deallocates the LHS's heap if any
	// and resets to an empty SSO state, while still zeroing all the
	// POD fields. Slightly slower than memset but runs once per app
	// switch and bounded at kMaxNodes (~512).
	for (int i = 0; i < kMaxNodes; i++) {
#if GEA_UI_IMAGE_NODES
		if (i < state.nodeCount) gea::framework::graphics::ImageStore::instance().release(state.nodes[i].image_id);
#endif
		state.nodes[i] = Node{};
	}
	state.nodeCount = 0;
	state.fixedPositionUsed = false;
	state.mountedRoot = -1;
	state.mountedWidth = 0;
	state.mountedHeight = 0;
	state.displayListDirty = true;
	std::memset(state.nodeCommandDirty, 0, sizeof(state.nodeCommandDirty));
	std::memset(state.nodeCommandDirtyBoundsValid, 0, sizeof(state.nodeCommandDirtyBoundsValid));
	std::memset(state.nodeCommandDirtyCanOverpaint, 0, sizeof(state.nodeCommandDirtyCanOverpaint));
#if GEA_CSS_SCROLLING
	std::memset(state.scrollDirtyNodes, 0, sizeof(state.scrollDirtyNodes));
	state.scrollDirtyAny = false;
	state.pendingScrollIntoViewNode = -1;
	state.pendingScrollIntoViewKeepsPadding = false;
#endif
	// Drop display-list commands and growable render scratch from the previous app.
	// Per-frame DisplayList::clear() keeps capacity for reuse; app/tree reset is the
	// point where a large app should stop poisoning a smaller app's memory shape.
	DisplayList::instance().resetStorage();
	Mirror::instance().clearScrollDirty();
	// Drop any active software-scroll-register state so the new app's
	// drawing doesn't get rotated through the previous app's offset. On
	// platforms without the register this is a no-op.
	gea::platform::display::Display::resetScrollRegion();
	// Drop touch / momentum / scroll-tracker state too. Without this the
	// next app's first animation-frame tick can drive a fling against a
	// stale node id from the previous tree — which scrolls (or marks
	// dirty) nodes in the new app that have no business being touched,
	// erasing whatever the synchronous init paint just drew.
	Tree::instance().resetInput();
	// Same for the on-screen keyboard — it holds node ids it mounted as
	// children of the previous app's root, and those slots are about to
	// be reused. Dropping our handles forces re-mount on the next focus
	// event in the new app.
	VirtualKeyboard::instance().reset();
	// No outgoing Tree bookkeeping may run after capture destruction: it can
	// synchronously clear and mount a successor tree.
	resetTreeEventStorage();
}

int Tree::createNode(NodeType type)
{
	auto &state = treeState();
	int id = -1;
	for (int i = 0; i < state.nodeCount; i++) {
		if (state.nodeActive[i]) continue;
		id = i;
		break;
	}
	if (id < 0) {
		if (state.nodeCount >= kMaxNodes) {
			// Callers drop the -1, so the element and everything that would
			// hang under it are never attached, laid out or drawn: without
			// this line a view just disappears. Reported once per process.
			static bool reported = false;
			if (!reported) {
				reported = true;
				std::printf("[tree] node pool full (%d nodes, GEA_EMBEDDED_MAX_NODES): new elements are not created "
				            "and the views they belong to are not drawn; raise GEA_EMBEDDED_MAX_NODES for this target\n",
				            kMaxNodes);
				std::fflush(stdout);
			}
			return -1;
		}
		id = state.nodeCount++;
	}
	gea::framework::identity::activate(id);
	const auto allocatedOwner = gea::framework::identity::node(id);
	state.nodeActive[id] = 1;
	releaseRareData(id);  // free any block from a prior occupant before reinit
#if GEA_UI_SVG
	svg::releaseNode(id);
#endif
	LottieRenderer::releaseNode(id);
	if (!gea::framework::identity::current(id, allocatedOwner)) return -1;
	NodeLifecycle::init(&state.nodes[id], type);
	LayoutEngine::instance().resetNodeLayoutState(id);
	state.classLists[id].clear();
	if (type == NodeType::VirtualList) VirtualListRenderer::init(id);
	// The typed native Button factory carries the same semantic tag as JSX/DOM creation.
	if (type == NodeType::Button) setTagName(id, "button");
	return id;
}

int Tree::cloneNode(int sourceId, bool deep)
{
	auto &state = treeState();
	if (sourceId < 0 || sourceId >= state.nodeCount || !state.nodeActive[sourceId]) return -1;
	const int id = createNode(state.nodes[sourceId].type);
	if (id < 0) return -1;
	// nodes[] is a fixed array, so taking the source reference after createNode
	// is safe; an ACTIVE source slot can never be the one createNode reused.
	const Node &source = state.nodes[sourceId];
	Node &clone = state.nodes[id];
	clone.mutableStyle() = source.computedStyle();
	// clone.computedStyle() copied source's rare_style HANDLE (shared pool entry). Give the
	// clone its own entry with the same contents, so mutating one never aliases.
#if GEA_CSS_RARE_STYLE
	clone.mutableStyle().rare_style = -1;
	if (source.computedStyle().rare_style >= 0) rstyleMut(clone.mutableStyle()) = rstyle(source.computedStyle());
#endif
	clone.text = source.text;
#if GEA_UI_IMAGE_NODES
	clone.image_id = source.image_id;
	gea::framework::graphics::ImageStore::instance().retain(clone.image_id);
#endif
	clone.tag_id = source.tag_id;  // interned tag id — just copy the handle
	// Copy attributes + custom properties (DOM cloneNode semantics) but NOT
	// listeners or virtual-list state. All live in the rare-data block; allocate
	// one for the clone only if the source has any. (rareDataFor returns an owned
	// record whose address is stable across the ensureRareData growth below, so
	// srcRd stays valid.)
	if (const NodeRareData *srcRd = rareDataFor(sourceId)) {
		NodeRareData &cloneRd = ensureRareData(id);
		cloneRd.hasExplicitNamespace = srcRd->hasExplicitNamespace;
		cloneRd.htmlIFrameIdentity = srcRd->htmlIFrameIdentity;
		cloneRd.namespaceUri = srcRd->namespaceUri;
		cloneRd.namespacePrefix = srcRd->namespacePrefix;
		cloneRd.attributes = srcRd->attributes;
		cloneRd.customProperties = srcRd->customProperties;
		cloneRd.defaultStyles = srcRd->defaultStyles;
		cloneRd.inlineStyles = srcRd->inlineStyles;
		cloneRd.inlineCustomProperties = srcRd->inlineCustomProperties;
#if GEA_CSS_GRID
		cloneRd.inlineGridTemplates[0] = srcRd->inlineGridTemplates[0];
		cloneRd.inlineGridTemplates[1] = srcRd->inlineGridTemplates[1];
		cloneRd.inlineGridShorthandMask = srcRd->inlineGridShorthandMask;
#endif
	}
	state.classLists[id] = state.classLists[sourceId];
	// Listeners deliberately NOT copied (DOM cloneNode semantics) — compiled
	// templates attach handlers to the clone after cloning.
	if (deep) {
		for (int child = source.first_child; child >= 0; child = state.nodes[child].next_sibling) {
			const int childClone = cloneNode(child, true);
			if (childClone >= 0) setParent(childClone, id);
		}
	}
	return id;
}

int Tree::firstChildOf(int node)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || !state.nodeActive[node]) return -1;
	return state.nodes[node].first_child;
}

int Tree::childAt(int node, int index)
{
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || !state.nodeActive[node] || index < 0) return -1;
	int child = state.nodes[node].first_child;
	while (child >= 0 && index > 0) {
		child = state.nodes[child].next_sibling;
		index--;
	}
	return child;
}

int Tree::createView() { return createNode(NodeType::View); }
int Tree::createButton() { return createNode(NodeType::Button); }
int Tree::createText() { return createNode(NodeType::Text); }
int Tree::createComment() { return createNode(NodeType::Comment); }
int Tree::createDocumentFragment() { return createNode(NodeType::DocumentFragment); }
int Tree::createImage() { return createNode(NodeType::Image); }
int Tree::createCanvas() { return createNode(NodeType::Canvas); }
int Tree::createCamera() { return createNode(NodeType::Camera); }
int Tree::createLottie() { return createNode(NodeType::Lottie); }
int Tree::createAudio()
{
	const int id = createNode(NodeType::Audio);
	if (id >= 0) treeState().nodes[id].mutableStyle().display = kDisplayNone;
	return id;
}
int Tree::createVirtualList() { return createNode(NodeType::VirtualList); }

// Bumped by every Tree::refresh. A canvas's binding (owned bitmap or the
// display framebuffer) is decided against the laid-out tree, so between two
// refreshes it stands; see the cache in ensureCanvas.
unsigned gTreeRefreshSerial = 0;

namespace {
// ensureCanvas is called for every draw (the context looks its surface up
// each time), and deciding the binding scans every node. One canvas drawn
// many times a frame (Nimbus: hundreds of small draws) paid ~60 us a draw
// for it. Within a refresh the answer is the same; the slot's live surface
// is still compared, so a rebind, a removed node or a resize misses.
struct EnsureCanvasCache {
	int id = -1;
	int width = 0;
	int height = 0;
	int nodeCount = 0;
	unsigned serial = 0;
	const gea::framework::graphics::Canvas *canvas = nullptr;
};
EnsureCanvasCache gEnsureCanvasCache;
}  // namespace

gea::framework::graphics::Canvas *Tree::ensureCanvas(int id, int width, int height)
{
	CanvasRenderingContext2D::materializeRetainedCanvas(id);
	auto &state = treeState();
	if (id < 0 || id >= state.nodeCount) return nullptr;
	Node &node = state.nodes[id];
	if (node.type != NodeType::Canvas) return nullptr;

	if (width <= 0 && height <= 0) {
		if (auto *existing = state.canvases.find(id); existing && existing->explicitWidth > 0 && existing->explicitHeight > 0) {
			width = existing->explicitWidth;
			height = existing->explicitHeight;
		} else {
			// <canvas width="240" height="240"> laid out at 480x480: the bitmap is
			// the attributes' size and the display scales it up, as a browser does
			// (CanvasRenderer::record emits a scaled blit, which a board may hand to
			// a scaling engine). Only for whole factors, so a canvas whose
			// attributes merely disagree with its box keeps drawing at box size --
			// except where scaling by any factor up to 2 is cheap: a board whose
			// PPA resamples the canvas (and only its changed part, see
			// canvas_hw::scaleRegion), and the browser.
			const int attributeWidth = std::atoi(getAttribute(id, "width"));
			const int attributeHeight = std::atoi(getAttribute(id, "height"));
			const bool whole = node.layout.width >= 2 * attributeWidth && node.layout.height >= 2 * attributeHeight &&
			                   attributeWidth > 0 && attributeHeight > 0 && node.layout.width % attributeWidth == 0 &&
			                   node.layout.height % attributeHeight == 0;
#if GEA_CANVAS_HW || defined(__EMSCRIPTEN__)
			const bool anyFactor = attributeWidth > 0 && attributeHeight > 0 && node.layout.width > attributeWidth &&
			                       node.layout.height > attributeHeight && node.layout.width <= 2 * attributeWidth &&
			                       node.layout.height <= 2 * attributeHeight;
#else
			const bool anyFactor = false;
#endif
			if (attributeWidth > 0 && attributeHeight > 0 && (whole || anyFactor || GEA_PIXEL_FORMAT_IS_8888 || node.computedStyle().image_fit)) {
				width = attributeWidth;
				height = attributeHeight;
			}
		}
	}
	if (width <= 0) width = node.layout.width;
	if (height <= 0) height = node.layout.height;
	if (width <= 0) width = std::atoi(getAttribute(id, "width"));
	if (height <= 0) height = std::atoi(getAttribute(id, "height"));
	if (width <= 0 || height <= 0) return nullptr;

	auto *slot = state.canvases.ensure(id);
	if (!slot) return nullptr;
	auto &cache = gEnsureCanvasCache;
	if (cache.canvas && cache.id == id && cache.width == width && cache.height == height &&
	    cache.nodeCount == state.nodeCount && cache.serial == gTreeRefreshSerial && slot->canvas() == cache.canvas)
		return slot->canvas();
	const auto previousMode = slot->mode;
	const auto *previousCanvas = slot->canvas();
	const int previousWidth = slot->width;
	const int previousHeight = slot->height;

	gea::framework::graphics::Canvas *canvas = nullptr;
	if (canUseDisplayFramebuffer(state, id, width, height)) {
		auto *displayCanvas = gea::platform::display::Display::canvas();
		canvas = displayCanvas ? state.canvases.bindDisplayFramebuffer(*slot, *displayCanvas) : nullptr;
	} else {
		canvas = state.canvases.bindOwned(*slot, width, height);
	}
	gCanvasLastMode = static_cast<int>(slot->mode);

	if (canvas &&
	    (previousMode != slot->mode ||
	     previousCanvas != slot->canvas() ||
	     previousWidth != slot->width ||
	     previousHeight != slot->height)) {
		gCanvasRebindCount++;
		markNodeDisplayCommandsDirty(id);
	}

	cache = EnsureCanvasCache{id, width, height, state.nodeCount, gTreeRefreshSerial, canvas};
	return canvas;
}

void Tree::resizeCanvas(int id, int width, int height)
{
	auto &state = treeState();
	if (id < 0 || id >= state.nodeCount) return;
	Node &node = state.nodes[id];
	if (node.type != NodeType::Canvas) return;
	CanvasRenderingContext2D::materializeRetainedCanvas(id);
	auto *slot = state.canvases.ensure(id);
	if (!slot) return;
	slot->explicitWidth = width > 0 ? width : 0;
	slot->explicitHeight = height > 0 ? height : 0;
	gEnsureCanvasCache = {};
	if (width > 0 && height > 0) {
		if (auto *canvas = state.canvases.bindOwned(*slot, width, height)) {
			canvas->clear(0);
		}
		markNodeDisplayCommandsDirty(id);
		markCanvasDirty(id);
	}
}

bool Tree::canUseDisplayBackedCanvas(int id, int width, int height)
{
	auto &state = treeState();
	if (id < 0 || id >= state.nodeCount) return false;
	Node &node = state.nodes[id];
	if (node.type != NodeType::Canvas) return false;
	if (width <= 0) width = node.layout.width;
	if (height <= 0) height = node.layout.height;
	if (width <= 0) width = std::atoi(getAttribute(id, "width"));
	if (height <= 0) height = std::atoi(getAttribute(id, "height"));
	if (width <= 0 || height <= 0) return false;
	return canUseDisplayFramebuffer(state, id, width, height);
}

bool Tree::markDisplayBackedCanvas(int id, int width, int height)
{
	auto &state = treeState();
	if (id < 0 || id >= state.nodeCount) return false;
	Node &node = state.nodes[id];
	if (node.type != NodeType::Canvas) return false;
	if (width <= 0) width = node.layout.width;
	if (height <= 0) height = node.layout.height;
	if (width <= 0) width = std::atoi(getAttribute(id, "width"));
	if (height <= 0) height = std::atoi(getAttribute(id, "height"));
	if (width <= 0 || height <= 0) return false;
	if (!canUseDisplayFramebuffer(state, id, width, height)) return false;

	auto *slot = state.canvases.ensure(id);
	if (!slot) return false;
	const auto previousMode = slot->mode;
	const auto *previousCanvas = slot->canvas();
	const int previousWidth = slot->width;
	const int previousHeight = slot->height;

	state.canvases.markDisplayFramebuffer(*slot, width, height);
	gCanvasLastMode = static_cast<int>(slot->mode);
	if (previousMode != slot->mode ||
	    previousCanvas != slot->canvas() ||
	    previousWidth != slot->width ||
	    previousHeight != slot->height) {
		gCanvasRebindCount++;
		markNodeDisplayCommandsDirty(id);
	}
	return true;
}

gea::framework::graphics::Canvas *Tree::ensureCameraSurface(int id, int width, int height)
{
	auto &state = treeState();
	if (id < 0 || id >= state.nodeCount) return nullptr;
	Node &node = state.nodes[id];
	if (node.type != NodeType::Camera) return nullptr;

	if (width <= 0) width = node.layout.width;
	if (height <= 0) height = node.layout.height;
	if (width <= 0) width = std::atoi(getAttribute(id, "width"));
	if (height <= 0) height = std::atoi(getAttribute(id, "height"));
	if (width <= 0 || height <= 0) return nullptr;

	auto *slot = state.canvases.ensure(id);
	if (!slot) return nullptr;
	const auto *previousCanvas = slot->canvas();
	const int previousWidth = slot->width;
	const int previousHeight = slot->height;

	// Camera frames are always streamed into an owned buffer (no full-screen
	// display-framebuffer fast path: the backend fills these pixels, not the
	// app, and the buffer is sized to the node's CSS rect).
	gea::framework::graphics::Canvas *canvas = state.canvases.bindOwned(*slot, width, height);

	if (canvas &&
	    (previousCanvas != slot->canvas() || previousWidth != slot->width || previousHeight != slot->height)) {
		markNodeDisplayCommandsDirty(id);
	}
	return canvas;
}

const gea::framework::graphics::Canvas *Tree::canvas(int id) const
{
	CanvasRenderingContext2D::materializeRetainedCanvas(id);
	const auto &state = treeState();
	if (id < 0 || id >= state.nodeCount) return nullptr;
	const auto *slot = state.canvases.find(id);
	return slot && slot->canvas() && slot->canvas()->pixels() ? slot->canvas() : nullptr;
}

void Tree::displayBackedFailDebug(int *reason, int *extra, int *count) const
{
	*reason = gDisplayBackedFailReason;
	*extra = gDisplayBackedFailExtra;
	*count = gDisplayBackedFailCount;
}

void Tree::canvasSlotDebug(int id, int *mode, int *rebinds) const
{
	const auto &state = treeState();
	const auto *slot = state.canvases.find(id);
	*mode = slot ? static_cast<int>(slot->mode) : -1;
	*rebinds = gCanvasRebindCount;
}

int Tree::canvasForPixels(const gea::framework::graphics::pixel::native_t *pixels, std::uint32_t *redraws) const
{
	const auto &state = treeState();
	int found = -1;
	state.canvases.forEach([&](const CanvasSurfaceState &surface) {
		if (found >= 0 || !surface.ownsPixels() || surface.pixels != pixels || surface.nodeId < 0 || surface.nodeId >= state.nodeCount ||
		    state.nodes[surface.nodeId].type != NodeType::Canvas)
			return;
		found = surface.nodeId;
		*redraws = surface.redraws;
	});
	return found;
}

bool Tree::isDisplayBackedCanvas(int id) const
{
	const auto &state = treeState();
	if (id < 0 || id >= state.nodeCount) return false;
	const auto *slot = state.canvases.find(id);
	return slot && slot->displayBacked();
}

void Tree::markCanvasDirty(int id)
{
	auto &state = treeState();
	if (id < 0 || id >= state.nodeCount) return;
	auto *surface = state.canvases.find(id);
	if (surface && surface->displayBacked()) return;
	if (surface) ++surface->redraws;
	// Pixels only: drawing never changes the element's box, so no layout_dirty.
	// It used to be set here, and a canvas redrawn every frame (Ember's heat
	// arc) then cost a full relayout of the whole screen per frame (~5.5 ms of
	// 163 layout calls on the S31) for a box that never moved.
	const bool pixelsOnly = !state.nodes[id].render.dirty || state.nodes[id].render.canvas_pixels_only_dirty;
	state.nodes[id].render.dirty = 1;
#if GEA_CSS_SCROLLING
	state.nodes[id].render.non_scroll_dirty = 1;
#endif
	// Content-only repaint: the canvas's BlitImage command is unchanged frame
	// to frame (same surface pointer, same rect) — only the pixels it points
	// at were redrawn. The in-place refresh path re-records and emits a flush
	// rect only for command-dirty nodes; with just render.dirty it sees an
	// identical command, produces no dirty rect, and the fresh draws never
	// reach the display (same trap as the per-frame <camera> preview repaint
	// in tree_render.cpp, which uses the content-dirty mark for this reason).
	markNodeDisplayCommandsDirty(id);
	state.nodes[id].render.canvas_pixels_only_dirty = pixelsOnly;
}

// A reparent that puts `parent` under `child` closes a cycle in the parent chain.
// Every consumer walks that chain unbounded -- style's pending-root coverage test,
// the display list's dynamic-subtree test, layout's scope search -- so a single
// cycle wedges the frame task until the watchdog reboots the board. Refuse the
// move and name both ends: the caller that asked for it is the actual defect.
bool reparentWouldCycle(const TreeState &state, int child, int parent)
{
	int steps = 0;
	for (int a = parent; a >= 0 && a < state.nodeCount; a = state.nodes[a].parent) {
		if (a == child) {
			std::printf("[tree] refused reparent child=%d under its own descendant parent=%d\n", child, parent);
			return true;
		}
		if (++steps > state.nodeCount) {
			std::printf("[tree] parent chain from %d already cyclic (count=%d)\n", parent, state.nodeCount);
			return true;
		}
	}
	return false;
}

namespace { void prepareDisconnectedMove(Tree &tree, int child, int parent, int reference = -1); }

void Tree::setParent(int child, int parent)
{
	auto &state = treeState();
	if (child < 0 || child >= state.nodeCount || parent < 0 || parent >= state.nodeCount) return;
	if (child == parent) return;
	if (reparentWouldCycle(state, child, parent)) return;
	if (state.nodes[parent].type == NodeType::Comment ||
	    (state.nodes[parent].type == NodeType::Text && !*tagName(parent))) return;
	if (state.nodes[child].type == NodeType::DocumentFragment) {
		// Insertion moves the children in order; the fragment remains detached
		// and reusable. Never insert a visual container in its place.
		while (state.nodes[child].first_child >= 0) setParent(state.nodes[child].first_child, parent);
		return;
	}
	prepareDisconnectedMove(*this,child,parent);
	Node *c = &state.nodes[child];
	const bool localMutation = localAbsoluteLeafTreeMutation(state, child);
	if (c->parent >= 0) {
		Node *old_parent = &state.nodes[c->parent];
		if (old_parent->first_child == child) old_parent->first_child = c->next_sibling;
		if (old_parent->last_child == child) old_parent->last_child = c->prev_sibling;
		if (!localMutation) {
			old_parent->render.dirty = 1;
			old_parent->render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
			old_parent->render.non_scroll_dirty = 1;
#endif
		}
	}
	if (c->prev_sibling >= 0) state.nodes[c->prev_sibling].next_sibling = c->next_sibling;
	if (c->next_sibling >= 0) state.nodes[c->next_sibling].prev_sibling = c->prev_sibling;

	c->parent = parent;
	c->next_sibling = -1;
	c->prev_sibling = state.nodes[parent].last_child;
	if (state.nodes[parent].last_child >= 0)
		state.nodes[state.nodes[parent].last_child].next_sibling = child;
	else
		state.nodes[parent].first_child = child;
	state.nodes[parent].last_child = child;
	if (!localMutation) {
		state.nodes[parent].render.dirty = 1;
		state.nodes[parent].render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
		state.nodes[parent].render.non_scroll_dirty = 1;
#endif
	}
	c->render.dirty = 1;
	c->render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	c->render.non_scroll_dirty = 1;
#endif
	if (localMutation)
		markDisplayListContentDirty();
	else
		markDisplayListDirty();
	StyleSheet::instance().recomputeSubtree(child);
}

void Tree::insertBefore(int child, int parent, int reference)
{
	auto &state = treeState();
	if (child < 0 || child >= state.nodeCount || parent < 0 || parent >= state.nodeCount) return;
	if (child == parent) return;
	if (reparentWouldCycle(state, child, parent)) return;
	if (state.nodes[parent].type == NodeType::Comment ||
	    (state.nodes[parent].type == NodeType::Text && !*tagName(parent))) return;
	if (reference >= 0 && (reference >= state.nodeCount || !state.nodeActive[reference] || state.nodes[reference].parent != parent))
		throw std::invalid_argument("insertBefore reference is not a child of parent");
	if (child == reference) return;
	if (state.nodes[child].type == NodeType::DocumentFragment) {
		while (state.nodes[child].first_child >= 0) insertBefore(state.nodes[child].first_child, parent, reference);
		return;
	}
	if (reference < 0) {
		setParent(child, parent);
		return;
	}

	prepareDisconnectedMove(*this,child,parent,reference);
	Node *c = &state.nodes[child];
	const bool localMutation = localAbsoluteLeafTreeMutation(state, child);
	// Detach `child` from its current position first; this may mutate the
	// reference node's prev_sibling if they were adjacent, so re-read it after.
	if (c->parent >= 0) {
		Node *old_parent = &state.nodes[c->parent];
		if (old_parent->first_child == child) old_parent->first_child = c->next_sibling;
		if (old_parent->last_child == child) old_parent->last_child = c->prev_sibling;
		if (!localMutation) {
			old_parent->render.dirty = 1;
			old_parent->render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
			old_parent->render.non_scroll_dirty = 1;
#endif
		}
	}
	if (c->prev_sibling >= 0) state.nodes[c->prev_sibling].next_sibling = c->next_sibling;
	if (c->next_sibling >= 0) state.nodes[c->next_sibling].prev_sibling = c->prev_sibling;

	const int ref_prev = state.nodes[reference].prev_sibling;
	c->parent = parent;
	c->next_sibling = reference;
	c->prev_sibling = ref_prev;
	if (ref_prev >= 0)
		state.nodes[ref_prev].next_sibling = child;
	else
		state.nodes[parent].first_child = child;
	state.nodes[reference].prev_sibling = child;

	if (!localMutation) {
		state.nodes[parent].render.dirty = 1;
		state.nodes[parent].render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
		state.nodes[parent].render.non_scroll_dirty = 1;
#endif
	}
	c->render.dirty = 1;
	c->render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	c->render.non_scroll_dirty = 1;
#endif
	if (localMutation)
		markDisplayListContentDirty();
	else
		markDisplayListDirty();
	StyleSheet::instance().recomputeSubtree(child);
}

namespace {
struct TopologySnapshot {
	NodeHandle owner;
	int parent, previous, next, first, last;
	NodeType type;
	std::string tag;
};
void captureTopology(Tree &tree, std::vector<TopologySnapshot> &snapshot, int id)
{
	if (id < 0) return;
	for (const auto &entry : snapshot) if (entry.owner.id() == id) return;
	NodeHandle owner(id);
	if (!owner.valid()) throw std::invalid_argument("mutation requires live nodes");
	const auto &n = tree.node(id);
	snapshot.push_back({owner,n.parent,n.prev_sibling,n.next_sibling,n.first_child,n.last_child,n.type,tree.tagName(id)});
}
void validateTopology(Tree &tree, const std::vector<TopologySnapshot> &snapshot)
{
	for (const auto &entry : snapshot) {
		if (!entry.owner.valid()) throw std::runtime_error("topology changed during focus retirement");
		const auto &n = tree.node(entry.owner.id());
		if (n.parent != entry.parent || n.prev_sibling != entry.previous || n.next_sibling != entry.next ||
		    n.first_child != entry.first || n.last_child != entry.last || n.type != entry.type || entry.tag != tree.tagName(entry.owner.id()))
			throw std::runtime_error("topology changed during focus retirement");
	}
}
void retireLeavingFocus(Tree &tree, const std::vector<int> &removed, const std::vector<int> &retained)
{
	std::vector<NodeHandle> removedOwners, retainedOwners;
	for (int id : removed) removedOwners.emplace_back(id);
	for (int id : retained) retainedOwners.emplace_back(id);
	auto contains = [&](int id, const std::vector<NodeHandle> &roots) {
		if (id < 0) return false;
		for (const auto &root : roots) if (root.valid() && tree.containsNode(root.id(),id)) return true;
		return false;
	};
	auto leaving = [&](int id) { return contains(id,removedOwners) && !contains(id,retainedOwners); };
	const auto native = queryNativeFocus();
	if (native.node.valid() && leaving(native.node.id())) native.node.blur();
	const NodeHandle logical(tree.activeInputId());
	if (logical.valid() && leaving(logical.id())) logical.blur();
	retirePointerInputForSubtrees(removedOwners,retainedOwners);
	retireTouchInputForSubtrees(removedOwners,retainedOwners);
	retirePlatformInputForSubtrees(removedOwners,retainedOwners);
	const auto currentNative = queryNativeFocus();
	if (leaving(tree.activeInputId()) || (currentNative.node.valid() && leaving(currentNative.node.id())))
		throw std::runtime_error("focus retirement refused or reentered removed subtree");
}
void prepareDisconnectedMove(Tree &tree, int child, int parent, int reference)
{
	if (!NodeHandle(child).isConnected() || NodeHandle(parent).isConnected()) return;
	std::vector<TopologySnapshot> snapshot;
	captureTopology(tree,snapshot,child);
	captureTopology(tree,snapshot,tree.node(child).prev_sibling);
	captureTopology(tree,snapshot,tree.node(child).next_sibling);
	for (int ancestor = tree.node(child).parent; ancestor >= 0; ancestor = tree.node(ancestor).parent)
		captureTopology(tree,snapshot,ancestor);
	if (reference >= 0) {
		captureTopology(tree,snapshot,reference);
		captureTopology(tree,snapshot,tree.node(reference).prev_sibling);
		captureTopology(tree,snapshot,tree.node(reference).next_sibling);
	}
	for (int ancestor = parent; ancestor >= 0; ancestor = tree.node(ancestor).parent)
		captureTopology(tree,snapshot,ancestor);
	retireLeavingFocus(tree,{child},{});
	validateTopology(tree,snapshot);
}
// No user callbacks here. The allocation, descendants and listeners remain live.
void unlinkRetainedNode(Tree &tree, int id)
{
	auto &n = tree.node(id);
	if (n.parent < 0) return;
	auto &parent = tree.node(n.parent);
	if (parent.first_child == id) parent.first_child = n.next_sibling;
	if (parent.last_child == id) parent.last_child = n.prev_sibling;
	if (n.prev_sibling >= 0) tree.node(n.prev_sibling).next_sibling = n.next_sibling;
	if (n.next_sibling >= 0) tree.node(n.next_sibling).prev_sibling = n.prev_sibling;
	parent.render.dirty = parent.render.layout_dirty = 1;
	n.parent = n.prev_sibling = n.next_sibling = -1;
	n.render.dirty = n.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	parent.render.non_scroll_dirty = n.render.non_scroll_dirty = 1;
#endif
	tree.markDisplayListDirty();
}
}

void Tree::detachNode(int child)
{
	NodeHandle owner(child);
	if (!owner.valid()) throw std::invalid_argument("detach requires a live node");
	if (node(child).parent < 0) return;
	std::vector<TopologySnapshot> snapshot;
	captureTopology(*this,snapshot,child);
	captureTopology(*this,snapshot,node(child).prev_sibling);
	captureTopology(*this,snapshot,node(child).next_sibling);
	for (int ancestor = node(child).parent; ancestor >= 0; ancestor = node(ancestor).parent)
		captureTopology(*this,snapshot,ancestor);
	retireLeavingFocus(*this,{child},{});
	validateTopology(*this,snapshot);
	unlinkRetainedNode(*this,child);
	StyleSheet::instance().recomputeSubtree(child);
}

void Tree::replaceChildren(int parent, const std::vector<int> &children)
{
	auto &state = treeState();
	NodeHandle parentOwner(parent);
	if (!parentOwner.valid()) throw std::invalid_argument("replaceChildren requires a live parent");
	if (state.nodes[parent].type == NodeType::Comment ||
	    (state.nodes[parent].type == NodeType::Text && !*tagName(parent)))
		throw std::invalid_argument("parent cannot contain children");
	std::vector<TopologySnapshot> snapshot;
	for (int ancestor = parent; ancestor >= 0; ancestor = node(ancestor).parent) captureTopology(*this,snapshot,ancestor);
	std::vector<int> old, incoming, moved;
	for (int child = node(parent).first_child; child >= 0; child = node(child).next_sibling) {
		old.push_back(child); captureTopology(*this,snapshot,child);
	}
	auto admit = [&](int child) {
		if (!NodeHandle(child).valid() || reparentWouldCycle(state,child,parent))
			throw std::invalid_argument("replaceChildren invalid child or cycle");
		captureTopology(*this,snapshot,child);
		captureTopology(*this,snapshot,node(child).prev_sibling);
		captureTopology(*this,snapshot,node(child).next_sibling);
		for (int ancestor = node(child).parent; ancestor >= 0; ancestor = node(ancestor).parent)
			captureTopology(*this,snapshot,ancestor);
		// DOM duplicate arguments move the same node to its final occurrence.
		incoming.erase(std::remove(incoming.begin(),incoming.end(),child),incoming.end());
		incoming.push_back(child);
		if (std::find(moved.begin(),moved.end(),child) == moved.end()) moved.push_back(child);
	};
	std::vector<int> drainedFragments;
	for (int child : children) {
		if (!NodeHandle(child).valid() || reparentWouldCycle(state,child,parent))
			throw std::invalid_argument("replaceChildren invalid child or cycle");
		captureTopology(*this,snapshot,child);
		if (node(child).type == NodeType::DocumentFragment) {
			if (std::find(drainedFragments.begin(),drainedFragments.end(),child) != drainedFragments.end()) continue;
			drainedFragments.push_back(child);
			for (int entry = node(child).first_child; entry >= 0; entry = node(entry).next_sibling)
				if (std::find(moved.begin(),moved.end(),entry) == moved.end()) admit(entry);
		} else admit(child);
	}
	retireLeavingFocus(*this,old,incoming);
	validateTopology(*this,snapshot);
	// Finish all topology writes before style recomputation; no user code runs.
	for (int child : old) unlinkRetainedNode(*this,child);
	for (int child : incoming) {
		unlinkRetainedNode(*this,child);
		auto &n = node(child);
		n.parent = parent; n.prev_sibling = node(parent).last_child; n.next_sibling = -1;
		if (n.prev_sibling >= 0) node(n.prev_sibling).next_sibling = child;
		else node(parent).first_child = child;
		node(parent).last_child = child;
		n.render.dirty = n.render.layout_dirty = 1;
	}
	node(parent).render.dirty = node(parent).render.layout_dirty = 1;
	markDisplayListDirty();
	for (int child : old) StyleSheet::instance().recomputeSubtree(child);
	for (int child : incoming) StyleSheet::instance().recomputeSubtree(child);
}

void Tree::removeNode(int id)
{
	auto &state = treeState();
	if (id < 0 || id >= state.nodeCount || !state.nodeActive[id]) return;
	const auto removingOwner = gea::framework::identity::node(id);
	if (containsNode(id, state.hoveredNodeId)) pointerHover(-1, -1);
	while (state.nodes[id].first_child >= 0) {
		removeNode(state.nodes[id].first_child);
		if (id >= state.nodeCount || !state.nodeActive[id] ||
		    !gea::framework::identity::current(id, removingOwner)) return;
	}
	Node *n = &state.nodes[id];
#if GEA_UI_SVG
	// A shape draws nothing of its own: its svg repaints (validateScenes sees
	// the subtree change), so the viewport needs no structural repaint.
	if (svg::isShape(id))
		markDisplayListContentDirty();
	else
#endif
		markDisplayListDirty();
	n->render.dirty = 1;
	n->render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	n->render.non_scroll_dirty = 1;
#endif
	if (n->parent >= 0) {
		Node *p = &state.nodes[n->parent];
		p->render.dirty = 1;
		p->render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
		p->render.non_scroll_dirty = 1;
#endif
		if (p->first_child == id) p->first_child = n->next_sibling;
		if (p->last_child == id) p->last_child = n->prev_sibling;
	}
	if (n->prev_sibling >= 0) state.nodes[n->prev_sibling].next_sibling = n->next_sibling;
	if (n->next_sibling >= 0) state.nodes[n->next_sibling].prev_sibling = n->prev_sibling;
	n->mutableStyle().display = 1;
	n->parent = -1;
	n->first_child = -1;
	n->last_child = -1;
	n->prev_sibling = -1;
	n->next_sibling = -1;
	// A recycled numeric slot must not inherit the removed root's mount authority.
	if (state.mountedRoot == id) {
		state.mountedRoot = -1;
		state.mountedWidth = 0;
		state.mountedHeight = 0;
	}
	resetNodeSlot(state, id);
	trimInactiveTail(state);
}

}  // namespace gea::embedded::ui
