// SPDX-License-Identifier: Apache-2.0
#pragma once

#include "canvas.h"
#include "events.h"
#include "node_model.h"
#include "style.h"

#include <algorithm>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <vector>

// Framebuffer-free retained rendering: each dirty band is rasterized into the
// display's internal-RAM DMA chunk and streamed to the panel while the next
// band renders (tree_render.cpp). A board capability, set by the target's
// CMake; off everywhere else, where it compiles out entirely.
#ifndef GEA_EMBEDDED_DISPLAY_BANDED_UI
#define GEA_EMBEDDED_DISPLAY_BANDED_UI 0
#endif

namespace gea::embedded::ui {

class Tree {
public:
	static Tree &instance();

	Node *nodes();
	const Node *nodes() const;
	Node &node(int id);
	const Node &node(int id) const;
	int nodeCount() const;
	int mountedRoot() const;
	int mountedWidth() const;
	int mountedHeight() const;

	int createNode(NodeType type);
	int createView();
	int createButton();
	int createText();
	int createComment();
	int createDocumentFragment();
	int createImage();
	int createCanvas();
	int createCamera();
	int createLottie();
	int createAudio();
	int createVirtualList();
	// Deep/shallow duplicate of a node subtree (DOM cloneNode semantics: copies
	// tag, text, attributes, classes, styles; NOT event listeners; the clone is
	// detached until the caller parents it).
	int cloneNode(int sourceId, bool deep);

	// DOM-style child traversal for compiled templates (firstChild/childNodes[i]).
	int firstChildOf(int node);
	int childAt(int node, int index);

	void setParent(int child, int parent);
	void insertBefore(int child, int parent, int reference);
	void detachNode(int child);
	void replaceChildren(int parent, const std::vector<int> &children);
	void setStyle(int node, Property prop, int value);
	void setDefaultStyle(int node, Property prop, int value);
	void setStyleFromClass(int node, Property prop, int value);
	void resetStyleForClassRecompute(int node);
	void setText(int node, const char *text);
	void setAttribute(int node, const char *name, const char *value);
	void removeAttribute(int node, const char *name);
	bool toggleAttribute(int node, const char *name, bool force);
	const char *getAttribute(int node, const char *name) const;
	bool hasAttribute(int node, const char *name) const;
	void setTagName(int node, const char *tagName);
	const char *tagName(int node) const;
	int generatedPseudoChild(int node, bool before) const;
	void setClassName(int node, const char *className);
	void setClassName(int node, const std::string &className);
	bool addClass(int node, const std::string &token);
	bool removeClass(int node, const std::string &token);
	bool toggleClass(int node, const std::string &token);
	bool toggleClass(int node, const std::string &token, bool force);
	void clearClasses(int node);
	bool hasClass(int node, const std::string &token) const;
	std::string className(int node) const;
	void setPressId(int node, int pressId);
	int pressId(int node) const;
	void setPressValue(int node, int pressValue);
	int pressValue(int node) const;
	gea::framework::events::EventListenerId setEventListener(int node, const char *type, gea::framework::events::EventListener listener);
	gea::framework::events::EventListenerId setOwnedEventListener(
	    int node, const char *type, gea::framework::events::EventListener listener, const void *identity, bool capture, bool once);
	bool removeEventListener(int node, const char *type, gea::framework::events::EventListenerId listenerId);
	bool removeOwnedEventListener(int node, const char *type, const void *identity, bool capture);
	bool hasEventListener(int node) const;
	// A delegated JSX handler of `type` was registered for `node` (see
	// gea_ui_note_delegated_listener).
	void noteDelegatedListener(int node, const char *type);
	// True when `node` reacts to pointer input itself: a listener of its own or
	// a delegated JSX pointer handler. Window chrome (a drag area) leaves such a
	// node alone so its press reaches the app.
	bool handlesPointerEvents(int node) const;
	// True if any node currently has a listener for `type` (a DOM event-type
	// string, e.g. "touchmove"). Dispatchers query this to skip building and
	// walking an event nobody listens to. Conservatively returns true for
	// event types not tracked by the listener tables.
	bool hasListenersForType(const char *type) const;
	bool dispatchEvent(gea::framework::events::PointerEvent &event);
	void setPointerCapture(int node, int pointerId);
	void releasePointerCapture(int node, int pointerId);
	bool dispatchEventAlongPath(gea::framework::events::PointerEvent &event,
	    const std::vector<gea::framework::events::EventTarget> &path);
	bool containsNode(int ancestor, int node) const;
	void removeNode(int node);
	gea::framework::graphics::Canvas *ensureCanvas(int node, int width = 0, int height = 0);
	void resizeCanvas(int node, int width, int height);
	const gea::framework::graphics::Canvas *canvas(int node) const;
	bool canUseDisplayBackedCanvas(int node, int width = 0, int height = 0);
	bool markDisplayBackedCanvas(int node, int width = 0, int height = 0);
	bool isDisplayBackedCanvas(int node) const;
	void displayBackedFailDebug(int *reason, int *extra, int *count) const;
	void canvasSlotDebug(int id, int *mode, int *rebinds) const;
	void markCanvasDirty(int node);
	// The <canvas> node whose owned bitmap is `pixels` (-1: none), and how many
	// times it has been redrawn (markCanvasDirty) since its surface was created.
	int canvasForPixels(const gea::framework::graphics::pixel::native_t *pixels, std::uint32_t *redraws) const;

	// A <camera> leaf reuses the same per-node RGB565 surface machinery as a
	// canvas, but the pixels are produced by the platform camera backend each
	// frame (framebuffer preview mode) rather than by app drawing calls.
	gea::framework::graphics::Canvas *ensureCameraSurface(int node, int width = 0, int height = 0);

	void mount(int root, int width, int height);
	void refresh(int root, int width, int height);
	void paintCapture(int root, bool transparent);
	// Native targets (macOS) that bypass the display-list pipeline and drive
	// platform widgets directly need just the flex-layout pass without any
	// rendering / dirty-region / present side effects. computeLayout is that
	// pass in isolation; other targets keep calling refresh() unchanged.
	void computeLayout(int root, int width, int height);
	// `<window>` subtrees (node_model.h `isDetachedRoot`). The node itself, or
	// the nearest `<window>` at or above `node` (-1 when it is in the main
	// tree). computeLayout(window, w, h) lays a window out as its own root, at
	// the origin, with the display its styles give it.
	bool isDetachedRoot(int node) const;
	int detachedRootOf(int node) const;
	// What changed in `<window>` subtrees since the last call, as a mask, and
	// clears the record: kDetachedRepaint for any dirty node in one,
	// kDetachedLayout when one of those needs layout. The window host lays its windows out again only on
	// kDetachedLayout or a resize, and re-syncs them only when anything changed.
	static constexpr int kDetachedRepaint = 1;
	static constexpr int kDetachedLayout = 2;
	int takeDetachedRootChanges();
	// Lays `<window>` `root` out again after a kDetachedLayout change by
	// re-laying only the stable boxes around the nodes that changed, as the
	// engine's own refresh does for the mounted tree. False when that cannot
	// be done (nothing recorded, a box that changed size up to the window):
	// the caller lays the window out in full.
	bool relayoutDetachedRoot(int root);
	// What changed in `<window>` subtrees since the last call, for a native
	// renderer that keeps views: `changed` are the nodes that changed (each
	// needs its subtree re-applied), `relaid` the boxes relayoutDetachedRoot
	// re-laid (their descendants may only have moved). Clears the record.
	// False when that is not known (a mount, a clear, too many changes): the
	// caller syncs its windows in full.
	bool takeDetachedSyncNodes(std::vector<int> &changed, std::vector<int> &relaid);
	// What changed outside `<window>` subtrees since the last call, for a native
	// renderer: in `changed` every node that changed beyond its canvas pixels
	// (restyle those views), in `canvases` every canvas whose pixels alone were
	// redrawn (redraw just those views). False when the record is incomplete (a
	// mount, a clear, an overflow): the caller syncs the main tree in full.
	// Clears the record.
	bool takeMainSyncChanges(std::vector<int> &changed, std::vector<int> &canvases);
	void flushLayoutFor(int node);
	void frame(int timestampMs);
	void clear();

	int hitTest(int x, int y);
	int hitTestNode(int x, int y);
	// Hover-capable pointing devices only; touch dragging remains pointerMove.
	// Negative coordinates clear hover when the pointer leaves the surface.
	int pointerHover(int x, int y);
	bool isHovered(int node) const;
	// Return the hit node for the dispatcher, before the pressed paint change.
	int pointerDown(int x, int y);
	int pointerMove(int x, int y);
	int pointerUp();
	// Programmatic vertical scroll of the first scrollable container by `dy`
	// layout px (positive = scroll toward the end of the content). Drives the
	// default Up/Down-button scroll on touchless hardware. Returns true if the
	// scroll offset changed.
	bool scrollByKeyStep(int dy);
	// The offset and range, in layout px, of the container scrollByKeyStep
	// drives, for a platform scroll indicator to show. False when nothing
	// scrolls vertically.
	bool keyStepScrollMetrics(int *scrollTop, int *scrollMax);
	void tickInput(int timestampMs);
	void resetInput();
	int scrollLeft(int node) const;
	void setScrollLeft(int node, int scrollLeft);
	int scrollTop(int node) const;
	void setScrollTop(int node, int scrollTop);
	void scrollIntoView(int node);
	// scrollIntoView, but the target ends up inside the scroller's padding
	// box rather than flush with its edge -- how LVGL scrolls a focused
	// widget into view.
	void scrollIntoViewKeepingPadding(int node);
	void applyPendingScrollIntoView();

	// Active focus for `<input>` elements. Pixel-only targets can paint the
	// caret + open the virtual keyboard based on this; native text targets
	// can use their platform responder/focus chain instead.
	// setActiveInput(-1) clears focus.
	int activeInputId() const;
	void setActiveInput(int nodeId);
	// Pixel user-edit boundary, separate from programmatic attribute writes.
	bool activeInputAdmitted() const;
	void markActiveInputEdited();
	void commitActiveInput();
	bool activeInputCaretVisible() const;
	void tickInputCaret(int timestampMs);
	// Caret byte index in the active input's value, clamped to it.
	int activeInputCaret() const;
	// Moves the caret and restarts its blink (shown), as lv_textarea does.
	void setActiveInputCaret(int pos);
	// Characters [from, to) were just typed into the active (password) input.
	void noteActiveInputTyped(int from, int to);
	// The span of a password input's value still shown in clear, if any.
	bool inputPasswordReveal(int id, int *from, int *to) const;

	void markDisplayListDirty();
	void markDisplayListContentDirty();
	void markNodeDisplayCommandsDirty(int node);
	void markScrollDirty(int node);
	bool displayListRebuildRequired() const;
	bool refreshRequired() const;
	// Bumped on every mount()/refresh(); native renderers diff against the last
	// value they synced to decide whether a re-sync is needed at all.
	uint64_t refreshSerial() const;
	// A host that presents the tree with its own native views (the iOS/tvOS
	// UIKit renderer) never shows the software framebuffer: while suppressed,
	// refresh() still lays out and records, but skips rasterizing and flushing.
	// The first refresh after suppression ends repaints the whole viewport.
	void setSoftwareRasterSuppressed(bool suppressed);
	void setDisplayListRebuildRequired(bool required);
	bool nodeDisplayCommandsDirty(int node) const;
	void clearNodeDisplayCommandDirty(int node);

	int lastFrameMs() const;
	void setLastFrameMs(int timestampMs);

private:
	Tree() = default;
};

// Legacy anonymous registration and native document-target producers. The
// off-tree registry owns callback identity/capture/once; mounted pointer/key
// delivery reaches it through explicit document phases, never a body proxy.
void setDocumentEventListener(const char *type, gea::framework::events::EventListener listener);
void dispatchDocumentRotary(int delta);
bool dispatchDocumentKeyDown(gea::framework::events::PointerEvent &event);
bool dispatchDocumentKeyUp(gea::framework::events::PointerEvent &event);
// Native keyboard root authority: real window capture, node/document phases, window bubble.
bool dispatchRootKeyEvent(gea::framework::events::PointerEvent &event, bool legacyDocumentFirst = false);
void resetDocumentEventListeners();
void resetRootEventListeners() noexcept;

// Deliver a pointer/touch event straight to document-level listeners with no
// tree walk. Immediate-mode apps (Display.ctx games) mount no UI tree, so there
// is no root node to bubble to or to bind document listeners onto; without this
// path, `document.addEventListener('pointerdown', …)` would never fire on-device
// (it does on web, where the DOM document sees every pointer event). Returns true
// if any listener ran. Caller invokes this only when no UI tree is mounted.
bool dispatchDocumentPointer(gea::framework::events::PointerEvent &event);

// Producers fill client/page/screen coordinates in layout px; listeners get
// them in CSS px, as on the web (layout px ÷ the device pixel ratio). Dispatch
// converts once per event, before any listener runs.
void toCssPixels(gea::framework::events::PointerEvent &event);

// Tag interning: the per-node tag is stored as a small int16 id (Node::tag_id)
// indexing a global table of unique tag strings, instead of a 16-byte inline
// buffer. internTag returns the id for a tag string (creating it on first use);
// tagFromId returns the stable interned string (id 0 = "").
int16_t internTag(const char *tag);
const char *tagFromId(int16_t id);

// A `<window>`'s computed display is held at `none`; these keep the display its
// styles give it, which applies only while computeLayout lays the window out as
// its own root (tree_style.cpp). `none` reads back as `block`: a rule hiding the
// element where windows do not exist must not empty the window where they do.
void setDetachedRootDisplay(int node, int display);
int8_t detachedRootDisplay(int node);
void noteDetachedRootTagChanged(int node, bool wasDetached);

inline bool isDocumentCanvasRoot(const Node &node)
{
	return node.parent < 0 && std::string_view(tagFromId(node.tag_id)) == "html";
}


// HTML importers mark DOM text separately from Gea's styleable TextElement.
// The former inherits text properties but is never an element selector target.
inline bool isAnonymousTextNode(const Node &node)
{
	if (node.type != NodeType::Text) return false;
	return std::string_view(tagFromId(node.tag_id)) == "#text";
}

// Blink-style rare-data pool accessors. A node's cold/optional state lives in a
// pooled NodeRareData block referenced by Node::rare_data (-1 = none).
struct NodeRareData;
NodeRareData &ensureRareData(int node);  // allocates a block on first use
NodeRareData *rareDataFor(int node);     // nullptr when the node has none
void releaseRareData(int node);          // frees the block back to the pool

// Re-replay the live retained display list full-screen into `dst` (rgb565) for a
// screenshot, working around the fused flush leaving the PSRAM framebuffer stale.
// Caller must hold AppState::lock(). Returns false for canvas/present apps.
bool renderRetainedSnapshotRgb565(std::uint16_t *dst, int width, int height);

// Snapshot replay temporarily binds only the primary canvas to an offscreen
// buffer. A worker canvas still addresses the display framebuffer.
extern bool gSnapshotRasterActive;

// Fused replay (FUSE_REPLAY_FLUSH) rasterizes frames into the DMA chunks and
// leaves the PSRAM framebuffer behind. A scroll that blits the framebuffer
// repaints it whole first, and says so once the framebuffer is current again.
bool fusedFramebufferStale();
void noteFusedFramebufferCurrent();

#if GEA_EMBEDDED_DISPLAY_BANDED_UI
bool retainedFramebufferStale();
bool renderRetainedBandRgb565(std::uint16_t *dst, int width, int height, int y, int rows);

// The caller serializes access to the display list for the entire transfer.
// Render the first band before sending a header so failures can be reported.
template<class Begin, class Write>
bool streamRetainedRgb565(int width, int height, Begin begin, Write write)
{
	if (width <= 0 || height < 2) return false;
	const int rows = std::min({height - 1, 16, std::max(1, 4096 / width)});
	std::unique_ptr<std::uint16_t[]> pixels(new (std::nothrow) std::uint16_t[width * rows]);
	if (!pixels) return false;
	for (int y = 0; y < height; y += rows) {
		const int h = std::min(rows, height - y);
		if (!renderRetainedBandRgb565(pixels.get(), width, height, y, h)) return false;
		if (!y && !begin()) return false;
		if (!write(pixels.get(), width * h)) return false;
	}
	return true;
}

template<class Begin, class Run>
bool streamRetainedRle(int width, int height, Begin begin, Run emit)
{
	std::uint16_t value = 0, count = 0;
	const bool ok = streamRetainedRgb565(width, height, begin, [&](const std::uint16_t *pixels, int n) {
		for (int i = 0; i < n; ++i) {
			if (count && (pixels[i] != value || count == 65535)) {
				emit(count, value);
				count = 0;
			}
			value = pixels[i];
			++count;
		}
		return true;
	});
	if (ok && count) emit(count, value);
	return ok;
}
// Set while a banded raster callback replays into a staging chunk. The 2-core
// replay split must not engage then: the worker core's canvas is bound to the
// framebuffer, not to the chunk.
extern bool gBandedRasterActive;
#endif

}  // namespace gea::embedded::ui
