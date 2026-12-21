// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#include "input_retirement.h"

#include "tree_state.h"
#include "node.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>

// A mapped child supplies a lazy factory. Explicit item-count/content-height
// lists without a factory retain their application-managed children.

namespace gea::embedded::ui {

namespace {

void dispatchScrollEvent(int node)
{
	Tree &tree = Tree::instance();
	if (!tree.hasListenersForType("scroll")) return;
	gea::framework::events::PointerEvent event{};
	event.type = gea::framework::events::PointerEventType::Scroll;
	event.targetId = node;
	event.bubbles = false;
	event.cancelable = false;
	tree.dispatchEvent(event);
}

int parseIntAttribute(const char *value, int fallback)
{
	if (!value || !value[0]) return fallback;
	char *end = nullptr;
	errno = 0;
	const long parsed = std::strtol(value, &end, 10);
	if (errno != 0 || end == value) return fallback;
	if (parsed < 0) return 0;
	if (parsed > 0x3fffffffL) return 0x3fffffff;
	return static_cast<int>(parsed);
}

bool sameName(const char *a, const char *b)
{
	if (!a || !b) return false;
	while (*a && *b) {
		char ca = *a == '-' ? '_' : *a;
		char cb = *b == '-' ? '_' : *b;
		if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
		if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
		if (ca != cb) return false;
		++a;
		++b;
	}
	return *a == '\0' && *b == '\0';
}

int clampScrollTop(const Node &n, int scrollTop)
{
	int maxY = n.layout.scroll_content_height - n.layout.height;
	if (maxY < 0) maxY = 0;
	if (scrollTop < 0) scrollTop = 0;
	if (scrollTop > maxY) scrollTop = maxY;
	return scrollTop;
}

bool canScrollY(int node, const Node &n)
{
	if (n.type == NodeType::VirtualList) return VirtualListRenderer::scrollMaxY(node) > 0;
	if (!isViewLikeNodeType(n.type) || !scrollsOverflowY(n.computedStyle())) return false;
	return ViewRenderer::scrollMaxY(n) > 0;
}

int nearestScrollableAncestorY(const TreeState &state, int node)
{
	for (int current = state.nodes[node].parent; current >= 0; current = state.nodes[current].parent) {
		if (canScrollY(current, state.nodes[current])) return current;
	}
	return -1;
}

bool targetContentBoundsY(const TreeState &state, int scroller, int target, int *top, int *bottom)
{
	if (!top || !bottom) return false;
	if (scroller < 0 || target < 0 || scroller >= state.nodeCount || target >= state.nodeCount) return false;

	int y = 0;
	for (int current = target; current >= 0 && current != scroller; current = state.nodes[current].parent) {
		const Node &node = state.nodes[current];
		if (!state.nodeActive[current] || node.computedStyle().display == kDisplayNone) return false;
		y += node.layout.y;

		const int parent = node.parent;
		if (parent < 0 || parent >= state.nodeCount) return false;
		if (parent != scroller && state.nodes[parent].computedStyle().overflow == 2 && scrollsOverflowY(state.nodes[parent].computedStyle())) {
			y -= state.nodes[parent].layout.scroll_y;
		}
	}

	if (target != scroller) {
		int current = target;
		while (current >= 0 && current != scroller) current = state.nodes[current].parent;
		if (current != scroller) return false;
	}

	*top = y;
	*bottom = y + state.nodes[target].layout.height;
	return true;
}

bool scrollResolvedNodeIntoView(TreeState &state, int node)
{
	const int scroller = nearestScrollableAncestorY(state, node);
	if (scroller < 0) return false;

	const Node &target = state.nodes[node];
	const Node &container = state.nodes[scroller];
	const int viewportTop = container.layout.scroll_y;
	const int viewportBottom = viewportTop + container.layout.height;
	const int targetTop = target.layout.y - container.layout.y + container.layout.scroll_y;
	const int targetBottom = targetTop + target.layout.height;

	int next = container.layout.scroll_y;
	if (targetTop < viewportTop) {
		next = targetTop;
	} else if (targetBottom > viewportBottom) {
		next = targetBottom - container.layout.height;
	} else {
		return true;
	}
	Tree::instance().setScrollTop(scroller, next);
	return true;
}

}  // namespace

void VirtualListRenderer::init(int node)
{
#if GEA_CSS_SCROLLING
	if (node < 0 || node >= kMaxNodes) return;
	auto &state = treeState();
	ensureRareData(node).ensureVirtualList().itemCount = 0;
	// Behave like any overflow:scroll container so the generic scroll, clip and
	// scrollbar paths drive the list. The app's CSS may also set this; forcing
	// it here keeps a bare <virtual-list> scrollable.
	state.nodes[node].mutableStyle().overflow = 2;
#if GEA_CSS_OVERFLOW_AXES
	state.nodes[node].mutableStyle().overflow_x = 0;
	state.nodes[node].mutableStyle().overflow_y = 2;
#endif
#else
	(void)node;
#endif
}

// Each correction is the cumulative difference from the estimate through
// that index. Uniform lists allocate no per-item metadata. A seek needs a
// binary search, never a scan through every previously visited row.
int VirtualRowPool::top(int index) const
{
	auto it = std::lower_bound(corrections.begin(), corrections.end(), index,
	    [](const Correction &entry, int key) { return entry.index < key; });
	const int64_t delta = it == corrections.begin() ? 0 : (it - 1)->delta;
	return static_cast<int>(std::min<int64_t>(0x3fffffff, static_cast<int64_t>(index) * estimate + delta));
}

void VirtualRowPool::measure(int index, int height)
{
	auto it = std::lower_bound(corrections.begin(), corrections.end(), index,
	    [](const Correction &entry, int key) { return entry.index < key; });
	const int64_t previous = it == corrections.begin() ? 0 : (it - 1)->delta;
	const bool known = it != corrections.end() && it->index == index;
	const int64_t change = previous + height - estimate - (known ? it->delta : previous);
	if (change == 0) return;
	if (!known) it = corrections.insert(it, {index, previous});
	else if (height == estimate) it = corrections.erase(it);
	for (; it != corrections.end(); ++it) it->delta += change;
}

void NodeHandle::setVirtualRows(std::function<int(int)> factory, std::function<void(int)> release) const
{
#if GEA_CSS_SCROLLING
	if (!valid()) return;
	auto &list = ensureRareData(id()).ensureVirtualList();
	list.pool = std::make_unique<VirtualRowPool>();
	list.pool->factory = std::move(factory);
	list.pool->release = std::move(release);
	list.pool->estimate = list.itemHeight;
	VirtualListRenderer::updateWindow(id());
#else
	(void)factory; (void)release;
#endif
}

void VirtualListRenderer::updateWindow(int node, bool overscanOnly)
{
#if GEA_CSS_SCROLLING
	auto &state = treeState();
	auto &list = ensureRareData(node).ensureVirtualList();
	if (!list.pool) return;
	auto &pool = *list.pool;
	const int count = list.itemCount;
	const auto &viewport = state.nodes[node].layout;
	// Changing the modulus reassigns every slot. Keep extra measured
	// rows while scrolling instead of shrinking and regrowing the ring
	// each time a short row enters or leaves the viewport.
	int capacity = pool.first < 0 ? list.slotCount : std::max(list.slotCount, static_cast<int>(pool.slots.size()));
	if (pool.estimate > 0 && viewport.height > 0) {
		capacity = std::max(capacity, viewport.height / pool.estimate + 2);
	}
	capacity = std::min(capacity, count);
	int low = 0, high = count;
	if (pool.estimate > 0) {
		while (low < high) {
			int mid = low + (high - low) / 2;
			if (pool.top(mid + 1) <= viewport.scroll_y) low = mid + 1;
			else high = mid;
		}
	}
	if (pool.estimate > 0 && viewport.height > 0) {
		const int first = std::max(0, low - 1);
		while (first + capacity < count && pool.top(first + capacity) < viewport.scroll_y + viewport.height) ++capacity;
	}
	const int start = std::max(0, std::min(low - 1, count - capacity));
	if (pool.first == start && static_cast<int>(pool.slots.size()) == capacity) return;
	// Resizing changes the slot modulus, and may replace visible children.
	// Only recycle one fully hidden slot between paint and the next tick.
	[[maybe_unused]] int hiddenSlot = -1;
	[[maybe_unused]] int incoming = -1;
	if (overscanOnly) {
		if (capacity != static_cast<int>(pool.slots.size()) || capacity == 0 ||
		    pool.first < 0 || std::abs(start - pool.first) != 1) return;
		const int outgoing = start > pool.first ? pool.first : pool.first + capacity - 1;
		incoming = start > pool.first ? start + capacity - 1 : start;
		hiddenSlot = pool.slots[outgoing % capacity].node;
		const auto &box = state.nodes[hiddenSlot].layout;
		if (box.y < viewport.y + viewport.height && box.y + box.height > viewport.y) return;
	}
	while (static_cast<int>(pool.slots.size()) > capacity) {
		const int id = pool.slots.back().node;
		pool.release(id);
		NodeHandle(id).remove();
		pool.slots.pop_back();
	}
	while (static_cast<int>(pool.slots.size()) < capacity) {
		NodeHandle slot(Tree::instance().createView());
		if (!slot.valid()) return;
		slot.style().setProperty("position", "absolute");
		slot.style().setProperty("width", "100%");
		slot.setStyleNumberProperty("left", 0);
		NodeHandle(node).appendChild(slot);
		pool.slots.push_back({slot.id(), -1});
	}
	for (int index = start; index < start + capacity; ++index) {
		auto &slot = pool.slots[index % capacity];
		if (slot.index == index) continue;
		NodeHandle box(slot.node);
		const auto previous = box.firstChildHandle();
		if (previous.valid()) {
			pool.release(previous.id());
			previous.remove();
		}
		box.setStyleNumberProperty("top", pool.top(index));
		if (list.itemHeight > 0) box.setStyleNumberProperty("height", list.itemHeight);
		box.appendChild(NodeHandle(pool.factory(index)));
		slot.index = index;
	}
	pool.first = start;
#if GEA_EMBEDDED_VIRTUAL_LIST_BAND_FLUSH
	// Only the new subtree needs measurement. Keep the slot dirty: the
	// next scroll places it and records the new child before strip replay.
	if (hiddenSlot >= 0 && pool.estimate > 0 &&
	    LayoutEngine::instance().layoutNodeScoped(hiddenSlot, state.mountedRoot, true)) {
		auto &box = state.nodes[node].layout;
		auto &row = state.nodes[hiddenSlot].layout;
		const int top = pool.top(incoming);
		const int span = pool.top(incoming + 1) - top;
		// A correction below the viewport cannot shift any live slot. Above
		// it, only reuse a known span; a changed prefix needs full reflow.
		const bool below = incoming == start + capacity - 1 && top >= box.scroll_y + box.height;
		const bool above = incoming == start && span == row.height && top + span <= box.scroll_y;
		if ((below || above) && row.height > 0 && (!list.itemHeight || list.itemHeight == row.height)) {
			if (!list.itemHeight) pool.measure(incoming, row.height);
			box.scroll_content_height = std::max<int>(box.height, pool.top(count));
			// Both placements are clipped. No visible old pixels need erasing
			// for the height change; keep the previous position for translation.
			row.previous_height = row.height;
			return;
		}
	}
#endif
	// Newly mounted subtrees need layout before the next strip blit.
	state.nodes[node].render.non_scroll_dirty = 1;
	state.nodes[node].render.layout_dirty = 1;
	state.nodes[node].render.dirty = 1;
#else
	(void)node;
#endif
}

void VirtualListRenderer::configureAttribute(int node, const char *name, const char *value)
{
#if GEA_CSS_SCROLLING
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || state.nodes[node].type != NodeType::VirtualList) return;
	auto &list = ensureRareData(node).ensureVirtualList();

	if (sameName(name, "slot-count") || sameName(name, "slotCount")) {
		list.slotCount = std::max(1, parseIntAttribute(value, 16));
		if (list.pool) list.pool->first = -1;
		updateWindow(node);
	} else if (sameName(name, "item-height") || sameName(name, "itemHeight")) {
		const int height = parseIntAttribute(value, 0);
		if (height == list.itemHeight) return;
		list.itemHeight = height;
		if (list.pool) {
			list.pool->estimate = height;
			list.pool->corrections.clear();
			list.pool->first = -1;
			for (auto &slot : list.pool->slots) {
				NodeHandle box(slot.node);
				if (height > 0) box.setStyleNumberProperty("height", height);
				else box.style().removeProperty("height");
				box.setStyleNumberProperty("top", list.pool->top(slot.index));
			}
		}
		updateWindow(node);
	} else if (sameName(name, "item-count") || sameName(name, "itemCount")) {
		const int next = parseIntAttribute(value, list.itemCount);
		if (next == list.itemCount) return;
		list.itemCount = next;
		if (list.pool) {
			list.pool->corrections.clear();
			list.pool->first = -1;
			for (auto &slot : list.pool->slots) slot.index = -1;
		}
		updateWindow(node);
		Node &n = state.nodes[node];
		n.render.dirty = 1;
		n.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
		n.render.non_scroll_dirty = 1;
#endif
		Tree::instance().markNodeDisplayCommandsDirty(node);
	} else if (sameName(name, "content-height") || sameName(name, "contentHeight")) {
		// Rows of different heights: the app sums them and the list scrolls
		// over that instead of item-count times the first slot's height.
		const int next = parseIntAttribute(value, list.contentHeight);
		if (next == list.contentHeight) return;
		list.contentHeight = next;
		Node &n = state.nodes[node];
		n.render.dirty = 1;
		n.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
		n.render.non_scroll_dirty = 1;
#endif
		Tree::instance().markNodeDisplayCommandsDirty(node);
	}
#else
	(void)node; (void)name; (void)value;
#endif
}

int VirtualListRenderer::itemCount(int node)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || state.nodes[node].type != NodeType::VirtualList) return 0;
	const NodeRareData *rd = rareDataFor(node);
	return rd && rd->virtualList ? rd->virtualList->itemCount : 0;
}

int VirtualListRenderer::virtualContentHeight(int node, int rowHeight)
{
#if GEA_CSS_SCROLLING
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || state.nodes[node].type != NodeType::VirtualList) return 0;
	auto &list = ensureRareData(node).ensureVirtualList();
	if (list.pool) {
		auto &pool = *list.pool;
		if (pool.slots.empty()) return 0;
		if (pool.estimate == 0) {
			int64_t sum = 0;
			for (const auto &slot : pool.slots) sum += state.nodes[slot.node].layout.height;
			pool.estimate = std::max(1, static_cast<int>(sum / pool.slots.size()));
		}
		list.rowHeight = pool.estimate;
		if (list.itemHeight == 0) {
			for (const auto &slot : pool.slots) {
				const int height = state.nodes[slot.node].layout.height;
				if (height > 0) pool.measure(slot.index, height);
			}
			for (const auto &slot : pool.slots) {
				const int y = pool.top(slot.index);
				auto &row = state.nodes[slot.node];
				if (positionPxOffset<0>(row) != y) NodeHandle(slot.node).setStyleNumberProperty("top", y);
				row.layout.y = y;
			}
		}
		return pool.top(list.itemCount);
	}
	// Cache the measured row height (the first slot child's rendered CSS layout
	// height) so the app can read it back via the element's `rowHeight` property
	// and position/window its recycled slots from the SAME value the native
	// scroll geometry uses — one source of truth, instead of the app
	// recomputing ITEM_HEIGHT and hand-syncing it to the CSS.
	if (rowHeight > 0) ensureRareData(node).ensureVirtualList().rowHeight = static_cast<int32_t>(rowHeight);
	const NodeRareData *rd = rareDataFor(node);
	if (rd && rd->virtualList && rd->virtualList->contentHeight > 0) return rd->virtualList->contentHeight;
	const int count = rd && rd->virtualList ? rd->virtualList->itemCount : 0;
	if (count <= 0 || rowHeight <= 0) return 0;
	const int64_t raw = static_cast<int64_t>(count) * static_cast<int64_t>(rowHeight);
	return raw > 0x3fffffffLL ? 0x3fffffff : static_cast<int>(raw);
#else
	(void)node; (void)rowHeight; return 0;
#endif
}

int VirtualListRenderer::rowHeight(int node)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || state.nodes[node].type != NodeType::VirtualList) return 0;
	const NodeRareData *rd = rareDataFor(node);
	return rd && rd->virtualList ? rd->virtualList->rowHeight : 0;
}

int VirtualListRenderer::scrollTop(int node)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || state.nodes[node].type != NodeType::VirtualList) return 0;
	return state.nodes[node].layout.scroll_y;
}

int VirtualListRenderer::previousScrollTop(int node)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || state.nodes[node].type != NodeType::VirtualList) return 0;
	return state.nodes[node].layout.previous_scroll_y;
}

int VirtualListRenderer::scrollMaxY(int node)
{
	const auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || state.nodes[node].type != NodeType::VirtualList) return 0;
	const Node &n = state.nodes[node];
	const int maxY = n.layout.scroll_content_height - n.layout.height;
	return maxY > 0 ? maxY : 0;
}

bool VirtualListRenderer::setScrollTop(int node, int scrollTop, bool momentum)
{
#if GEA_CSS_SCROLLING
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || state.nodes[node].type != NodeType::VirtualList) return false;
	Node &n = state.nodes[node];
	const int clamped = clampScrollTop(n, scrollTop);
	if (clamped == n.layout.scroll_y) return false;
	n.layout.scroll_y = static_cast<int32_t>(clamped);
	// A covered fling can present the current slots before constructing
	// the next offscreen child. A jump beyond either measured edge still
	// has to materialize the missing rows before this frame is painted.
	bool covered = false;
#if GEA_EMBEDDED_VIRTUAL_LIST_BAND_FLUSH
	if (momentum && !n.render.non_scroll_dirty && supportsBands(n, state.mountedWidth, state.mountedHeight)) {
		const auto *rd = rareDataFor(node);
		const auto *pool = rd && rd->virtualList ? rd->virtualList->pool.get() : nullptr;
		covered = pool && pool->first >= 0 && pool->estimate > 0 &&
		          pool->top(pool->first) <= clamped &&
		          pool->top(pool->first + static_cast<int>(pool->slots.size())) >= clamped + n.layout.height;
	}
#endif
	if (!covered) updateWindow(node);
	n.render.dirty = 1;
	n.render.layout_dirty = 1;
	Tree::instance().markScrollDirty(node);
	dispatchScrollEvent(node);
	return true;
#else
	(void)node; (void)scrollTop; return false;
#endif
}

void VirtualListRenderer::captureSnapshot(int node)
{
#if GEA_CSS_SCROLLING
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || state.nodes[node].type != NodeType::VirtualList) return;
	Node &n = state.nodes[node];
	n.layout.previous_scroll_y = n.layout.scroll_y;
#else
	(void)node;
#endif
}

int Tree::scrollTop(int node) const
{
	if (node < 0 || node >= nodeCount()) return 0;
	return treeState().nodes[node].layout.scroll_y;
}

int Tree::scrollLeft(int node) const
{
	if (node < 0 || node >= nodeCount()) return 0;
	return treeState().nodes[node].layout.scroll_x;
}

void Tree::setScrollLeft(int node, int scrollLeft)
{
#if GEA_CSS_SCROLLING
	if (node < 0 || node >= nodeCount()) return;
	Node &n = treeState().nodes[node];
	if (!isViewLikeNodeType(n.type) || !scrollsOverflowX(n.computedStyle()) || n.type == NodeType::VirtualList) return;
	if (animateSnapPageScroll(node, true, scrollLeft)) return;
	const int maxX = ViewRenderer::scrollMaxX(n);
	if (scrollLeft < 0) scrollLeft = 0;
	if (scrollLeft > maxX) scrollLeft = maxX;
	if (scrollLeft == n.layout.scroll_x) return;
	n.layout.scroll_x = static_cast<int32_t>(scrollLeft);
	n.render.dirty = 1;
	n.render.layout_dirty = 1;
#if GEA_CSS_SCROLLING
	n.render.non_scroll_dirty = 1;
#endif
	markScrollDirty(node);
#else
	(void)node; (void)scrollLeft;
#endif
}

void Tree::setScrollTop(int node, int scrollTop)
{
#if GEA_CSS_SCROLLING
	if (node < 0 || node >= nodeCount()) return;
	Node &n = treeState().nodes[node];
	if (n.type == NodeType::VirtualList) {
		VirtualListRenderer::setScrollTop(node, scrollTop);
		return;
	}
	if (!isViewLikeNodeType(n.type) || !scrollsOverflowY(n.computedStyle())) return;
	if (animateSnapPageScroll(node, false, scrollTop)) return;
	const int maxY = ViewRenderer::scrollMaxY(n);
	if (scrollTop < 0) scrollTop = 0;
	if (scrollTop > maxY) scrollTop = maxY;
	if (scrollTop == n.layout.scroll_y) return;
	n.layout.scroll_y = static_cast<int32_t>(scrollTop);
	n.render.dirty = 1;
	n.render.layout_dirty = 1;
	markScrollDirty(node);
#else
	(void)node; (void)scrollTop;
#endif
}

void Tree::scrollIntoView(int node)
{
#if GEA_CSS_SCROLLING
	auto &state = treeState();
	if (node < 0 || node >= state.nodeCount || !state.nodeActive[node]) return;
	state.pendingScrollIntoViewNode = node;
	scrollResolvedNodeIntoView(state, node);
	markDisplayListContentDirty();
#else
	(void)node;
#endif
}

void Tree::scrollIntoViewKeepingPadding(int node)
{
#if GEA_CSS_SCROLLING
	scrollIntoView(node);
	if (treeState().pendingScrollIntoViewNode == node) treeState().pendingScrollIntoViewKeepsPadding = true;
#else
	(void)node;
#endif
}

void Tree::applyPendingScrollIntoView()
{
#if GEA_CSS_SCROLLING
	auto &state = treeState();
	const int node = state.pendingScrollIntoViewNode;
	if (node < 0) return;
	const bool keepPadding = state.pendingScrollIntoViewKeepsPadding;
	auto finish = [&state] {
		state.pendingScrollIntoViewNode = -1;
		state.pendingScrollIntoViewKeepsPadding = false;
	};
	if (node >= state.nodeCount || !state.nodeActive[node]) {
		finish();
		return;
	}
	const int scroller = nearestScrollableAncestorY(state, node);
	if (scroller < 0) return;

	const Node &container = state.nodes[scroller];
	const int padTop = keepPadding ? container.computedStyle().padding[0] : 0;
	const int padBottom = keepPadding ? container.computedStyle().padding[2] : 0;
	const int viewportTop = container.layout.scroll_y;
	const int viewportBottom = viewportTop + container.layout.height;
	int targetTop = 0;
	int targetBottom = 0;
	if (!targetContentBoundsY(state, scroller, node, &targetTop, &targetBottom)) {
		finish();
		return;
	}

	int next = container.layout.scroll_y;
	if (targetTop - padTop < viewportTop) {
		next = targetTop - padTop;
	} else if (targetBottom + padBottom > viewportBottom) {
		next = targetBottom + padBottom - container.layout.height;
	} else {
		finish();
		return;
	}
	finish();
	setScrollTop(scroller, next);
#else

#endif
}

}  // namespace gea::embedded::ui
