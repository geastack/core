// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include "display.h"
#include "document.h"
#include "refresh_perf.h"
#include "tree_state.h"
#include "tree_inspection.h"

namespace gea::embedded::ui {

Tree &Tree::instance()
{
	static Tree tree;
	return tree;
}

void Tree::markDisplayListDirty()
{
	GEA_REFRESH_PERF(refreshPerfStatsMutable().treeMarkDisplayListDirtyCalls++);
	auto &state = treeState();
	state.displayListDirty = true;
	// Structural: the pending rebuild may change draw order / which commands
	// exist, so refresh must repaint the whole viewport (see displayListRebuildStructural).
	state.displayListRebuildStructural = true;
}

void Tree::markDisplayListContentDirty()
{
	GEA_REFRESH_PERF(refreshPerfStatsMutable().treeMarkDisplayListContentDirtyCalls++);
	// Appearance-only rebuild on existing nodes (no draw-order change): request
	// the rebuild but leave displayListRebuildStructural alone, so refresh can
	// replay only the dirty-node regions. A structural change elsewhere in the
	// same frame still sets the flag and forces the full-viewport repaint.
	treeState().displayListDirty = true;
}

void Tree::markNodeDisplayCommandsDirty(int node)
{
	if (node < 0 || node >= kMaxNodes) return;
	GEA_REFRESH_PERF(refreshPerfStatsMutable().treeMarkNodeCommandDirtyCalls++);
	auto &state = treeState();
	if (node < state.nodeCount) state.nodes[node].render.canvas_pixels_only_dirty = 0;
	state.nodeCommandDirty[node] = 1;
	const int root = state.mountedRoot;
	if (root >= 0 && root < state.nodeCount && node < state.nodeCount && isDocumentCanvasRoot(state.nodes[root]) &&
	    (node == root || (state.nodes[node].parent == root && std::string_view(tagFromId(state.nodes[node].tag_id)) == "body"))) {
		// The affected canvas pixels extend beyond the root/body layout boxes.
		// A body mutation can also move background ownership to or from html.
		markDisplayListDirty();
	}
}

void Tree::markScrollDirty(int node)
{
#if GEA_CSS_SCROLLING
	auto &state = treeState();
	if (node < 0 || node >= kMaxNodes) return;
	state.nodes[node].render.scroll_dirty = 1;
	state.scrollDirtyNodes[node / 64] |= (1ull << (node % 64));
	state.scrollDirtyAny = true;
#else
	(void)node;
#endif
}

Node *Tree::nodes()
{
	return treeState().nodes;
}

const Node *Tree::nodes() const
{
	return treeState().nodes;
}

Node &Tree::node(int id)
{
	return treeState().nodes[id];
}

const Node &Tree::node(int id) const
{
	return treeState().nodes[id];
}

int Tree::nodeCount() const { return treeState().nodeCount; }
int Tree::mountedRoot() const { return treeState().mountedRoot; }
int Tree::mountedWidth() const { return treeState().mountedWidth; }
int Tree::mountedHeight() const { return treeState().mountedHeight; }

int TreeInspection::nodeCount() { return Tree::instance().nodeCount(); }
int TreeInspection::mountedWidth() { return Tree::instance().mountedWidth(); }
bool TreeInspection::hasMountedText(const char *text)
{
    if (!text) return false;
    const auto &tree = Tree::instance();
    for (int i = 0; i < tree.nodeCount(); ++i) {
        if (tree.node(i).text != text) continue;
        int node = i;
        for (int depth = 0; node >= 0 && node < tree.nodeCount() && depth < tree.nodeCount(); ++depth) {
            if (isDisplayNone(tree.node(node).computedStyle())) break;
            if (node == tree.mountedRoot()) return true;
            node = tree.node(node).parent;
        }
    }
    return false;
}

bool Tree::displayListRebuildRequired() const { return treeState().displayListDirty; }
// The display's draw canvas without readying it for drawing; null when the
// display binding has no separate state view (tree_render.cpp defines it weak).
extern "C" gea::framework::graphics::Canvas *gea_display_state_canvas();

bool Tree::refreshRequired() const
{
	const auto &state = treeState();
	int reason = 0;
	if (state.displayListDirty) {
		reason = 1;
	} else if (state.scrollDirtyAny) {
		reason = 2;
	}
	if (!reason) {
		for (int i = 0; i < state.nodeCount; i++) {
			if (state.nodes[i].render.dirty) {
				reason = 4;
				break;
			}
			if (state.nodeCommandDirty[i]) {
				reason = 5;
				break;
			}
		}
	}
#if !defined(GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT) || !GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT
	if (!reason && !Document::directCanvasContextUsed()) {
		// A display-backed canvas owns every display pixel (it is only granted
		// when it covers the panel and nothing else draws), so the display's dirty
		// box says nothing a refresh could repaint. Reading it is not free either:
		// a double-buffered panel's canvas() waits for the scanout to release the
		// buffer just swapped in, which stalled every frame of a full-screen canvas
		// app under a wrapper element by up to two panel periods.
		bool displayBackedCanvas = false;
		for (int i = 0; i < state.nodeCount && !displayBackedCanvas; i++)
			displayBackedCanvas = state.nodes[i].type == NodeType::Canvas && isDisplayBackedCanvas(i);
		// Through the state-only view where the display has one: Display::canvas()
		// readies a swapped-in back buffer, copying every stale region from the
		// front before the replay can say which rects it repaints whole. Under a
		// full-screen gea3d underlay on the S31 4.3C (three scanout buffers) that
		// was a ~768 KB PSRAM copy, up to 12 ms, on every frame that moved.
		if (!displayBackedCanvas) {
			auto *canvas = gea_display_state_canvas();
			if (!canvas) canvas = gea::platform::display::Display::canvas();
			if (canvas && canvas->dirty(nullptr, nullptr, nullptr, nullptr)) reason = 3;
		}
	}
#endif
	if (!reason) return false;
	return true;
}

uint64_t Tree::refreshSerial() const { return treeState().refreshSerial; }

void Tree::setDisplayListRebuildRequired(bool required) { treeState().displayListDirty = required; }
bool Tree::nodeDisplayCommandsDirty(int node) const
{
	auto &state = treeState();
	return node >= 0 && node < kMaxNodes && state.nodeCommandDirty[node] != 0;
}

void Tree::clearNodeDisplayCommandDirty(int node)
{
	if (node >= 0 && node < kMaxNodes) treeState().nodeCommandDirty[node] = 0;
}

int Tree::lastFrameMs() const { return treeState().lastFrameMs; }
void Tree::setLastFrameMs(int timestampMs) { treeState().lastFrameMs = timestampMs; }

}  // namespace gea::embedded::ui
