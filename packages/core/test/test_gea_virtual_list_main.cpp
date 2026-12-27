#include "native_test_harness.h"

#include "app.h"
#include "canvas.h"
#include "events.h"
#include "ui/tree_internal.h"
#include "ui/tree_state.h"

#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <string>
#include <vector>

extern void __gea_top_level();

namespace {
constexpr int kViewportWidth = 720;
constexpr int kViewportHeight = 1440;
constexpr double kDevicePixelRatio = 2.0;

bool renderOnce()
{
	auto &tree = gea::embedded::ui::Tree::instance();
	const int root = tree.mountedRoot();
	if (root < 0) return false;
	tree.refresh(root, kViewportWidth, kViewportHeight);
	return true;
}

bool isDescendantOf(int nodeId, int rootId)
{
	auto &tree = gea::embedded::ui::Tree::instance();
	for (int current = nodeId; current >= 0 && current < tree.nodeCount(); current = tree.node(current).parent) {
		if (current == rootId) return true;
	}
	return false;
}

int descendantWithClass(int nodeId, const char *className)
{
	auto &tree = gea::embedded::ui::Tree::instance();
	if (nodeId < 0 || nodeId >= tree.nodeCount()) return -1;
	if (tree.hasClass(nodeId, className)) return nodeId;
	for (int child = tree.node(nodeId).first_child; child >= 0; child = tree.node(child).next_sibling) {
		const int found = descendantWithClass(child, className);
		if (found >= 0) return found;
	}
	return -1;
}

bool verifyVisibleRowBindings(int listNode, const char *phase)
{
	auto &tree = gea::embedded::ui::Tree::instance();
	const auto &list = tree.node(listNode);
	int checked = 0;
	for (int rowId = list.first_child; rowId >= 0; rowId = tree.node(rowId).next_sibling) {
		const auto &row = tree.node(rowId);
		if (row.style.display == 1) continue;
		if (row.layout.height <= 0) continue;
		const int labelNode = descendantWithClass(rowId, "probe-row-index");
		const int pixelsNode = descendantWithClass(rowId, "probe-row-pixels");
		if (labelNode < 0 || pixelsNode < 0) {
			std::fprintf(stderr, "[test_gea_virtual_list_main] %s row %d missing label/pixels\n", phase, rowId);
			return false;
		}
		const std::string label = tree.node(labelNode).text;
		const std::string pixels = tree.node(pixelsNode).text;
		if (label.size() < 2 || label[0] != '#') {
			std::fprintf(stderr, "[test_gea_virtual_list_main] %s row %d invalid label %s\n", phase, rowId, label.c_str());
			return false;
		}
		const int itemNumber = std::atoi(label.c_str() + 1);
		const int pixelTop = std::atoi(pixels.c_str());
		const int expectedTop = (itemNumber - 1) * row.layout.height;
		if (itemNumber <= 0 || pixelTop != expectedTop || gea::embedded::ui::positionPxOffset<0>(row) != expectedTop) {
			std::fprintf(stderr,
			             "[test_gea_virtual_list_main] %s row %d binding mismatch: label=%s pixels=%s top=%d rowH=%d expectedTop=%d\n",
			             phase,
			             rowId,
			             label.c_str(),
			             pixels.c_str(),
			             gea::embedded::ui::positionPxOffset<0>(row),
			             row.layout.height,
			             expectedTop);
			return false;
		}
		const int expectedY = list.layout.y - list.layout.scroll_y + expectedTop;
		if (row.layout.y != expectedY) {
			std::fprintf(stderr,
			             "[test_gea_virtual_list_main] %s row %d layout mismatch: y=%d expectedY=%d scroll=%d\n",
			             phase,
			             rowId,
			             row.layout.y,
			             expectedY,
			             list.layout.scroll_y);
			return false;
		}
		checked++;
	}
	// The tall host viewport grows the preferred six slots after measurement.
	const int rowHeight = tree.node(list.first_child).layout.height;
	const int capacity = std::max(6, (list.layout.height + rowHeight - 1) / std::max(1, rowHeight) + 2);
	if (checked < 6 || checked > capacity) {
		std::fprintf(stderr, "[test_gea_virtual_list_main] %s expected 6..%d slots, checked %d\n", phase, capacity, checked);
		return false;
	}
	return true;
}
}  // namespace

int main()
{
	using namespace gea::embedded::test;
	using gea::embedded::ui::NodeType;
	using gea::embedded::ui::Tree;

	resetNativeHost();
	setNativeDisplaySize(kViewportWidth, kViewportHeight);
	gea::framework::app::Application::init(kViewportWidth, kViewportHeight, kDevicePixelRatio);
	__gea_top_level();
	if (gea::framework::graphics::Canvas::textRasterCacheEnabled()) {
		std::fprintf(stderr, "Dynamic list labels must not populate the whole-text sprite cache\n");
		return 1;
	}
	refresh();

	if (!expectContains(rootTextContent(), "rows x", "initial text", "test_gea_virtual_list_main")) {
		dumpTree("test_gea_virtual_list_main");
		return 1;
	}

	auto &tree = Tree::instance();
	const auto lists = nodesWithType(NodeType::VirtualList);
	std::vector<int> mountedLists;
	for (const int nodeId : lists) {
		if (isDescendantOf(nodeId, tree.mountedRoot())) mountedLists.push_back(nodeId);
	}
	if (mountedLists.size() != 1) {
		std::fprintf(stderr,
		             "[test_gea_virtual_list_main] expected one mounted virtual-list node, got %zu/%zu\n",
		             mountedLists.size(),
		             lists.size());
		dumpTree("test_gea_virtual_list_main");
		return 1;
	}

	const auto &list = tree.node(mountedLists[0]);
	const int hud = descendantWithClass(tree.mountedRoot(), "probe-hud");
	const int scale = descendantWithClass(tree.mountedRoot(), "probe-scale");
	if (hud < 0 || scale < 0 || tree.node(hud).layout.height > tree.node(scale).layout.y ||
	    tree.node(scale).layout.y + tree.node(scale).layout.height > list.layout.y) {
		std::fprintf(stderr, "Expected separate header, scale and list bounds\n");
		return 1;
	}
	if (list.layout.x != 0 || list.layout.y != 118 * 2 ||
	    list.layout.width != kViewportWidth || list.layout.height != kViewportHeight - list.layout.y) {
		std::fprintf(stderr,
		             "[test_gea_virtual_list_main] expected list layout (0,236 %dx%d), got (%d,%d %dx%d)\n",
		             kViewportWidth,
		             kViewportHeight - 236,
		             list.layout.x,
		             list.layout.y,
		             list.layout.width,
		             list.layout.height);
		dumpTree("test_gea_virtual_list_main");
		return 1;
	}

	if (!renderOnce()) {
		std::fprintf(stderr, "[test_gea_virtual_list_main] expected mounted root before render\n");
		dumpTree("test_gea_virtual_list_main");
		return 1;
	}

	// Black rows contribute no nonzero pixels. Check the actual labels and
	// the uninterrupted black margin, including every row boundary.
	for (int y = list.layout.y; y < kViewportHeight; ++y) {
		if (presentedPixelAt(8, y) != 0) {
			std::fprintf(stderr, "Unexpected row background or separator at y=%d\n", y);
			return 1;
		}
	}
	for (const char *name : {"probe-row-index", "probe-row-pixels"}) {
		const int label = descendantWithClass(mountedLists[0], name);
		if (label < 0) return 1;
		const auto &box = tree.node(label).layout;
		int ink = 0;
		for (int y = std::max<int>(0, box.y); y < std::min(kViewportHeight, box.y + box.height); ++y)
			for (int x = std::max<int>(0, box.x); x < std::min(kViewportWidth, box.x + box.width); ++x)
				ink += presentedPixelAt(x, y) != 0;
		if (ink < 20) {
			std::fprintf(stderr, "Missing visible text for %s\n", name);
			return 1;
		}
	}

	gea::framework::app::Application::frame(16);
	if (!verifyVisibleRowBindings(mountedLists[0], "initial")) {
		dumpTree("test_gea_virtual_list_main");
		return 1;
	}

	const int dragX = kViewportWidth / 2;
	const int dragY = list.layout.y + 500;
	dispatchTouch(gea::framework::events::TouchPhase::Down, true, dragX, dragY);
	gea::framework::app::Application::frame(32);
	for (int i = 1; i <= 6; ++i) {
		const int before = flushPixelCount();
		dispatchTouch(gea::framework::events::TouchPhase::Move, true, dragX, dragY - i * 83);
		gea::framework::app::Application::frame(32 + i * 16);
		const int sent = flushPixelCount() - before;
		// Even at a slot boundary an unchanged header must stay on the panel.
		if (i >= 3 && (sent <= 0 || sent >= kViewportWidth * kViewportHeight / 3)) {
			std::fprintf(stderr, "Stats drag %d uploaded %d pixels\n", i, sent);
			return 1;
		}
		if (!verifyVisibleRowBindings(mountedLists[0], "drag")) {
			dumpTree("test_gea_virtual_list_main");
			return 1;
		}
		for (int y = 0; y < list.layout.y; ++y)
			for (int x = 0; x < kViewportWidth; ++x)
				if (displayPixelAt(x, y) != presentedPixelAt(x, y)) {
					std::fprintf(stderr, "Stats header mismatch at %d,%d during drag %d\n", x, y, i);
					return 1;
				}
	}
	dispatchTouch(gea::framework::events::TouchPhase::Up, false, dragX, dragY - 6 * 83);

	// Deep in the list the recycled rows sit far past 32767 px. Position offsets
	// used to be int16 there, so a row placed at index * rowHeight wrapped to a
	// negative top and vanished; jump well beyond that and beyond 65535 too.
	const int rowH = tree.node(tree.node(mountedLists[0]).first_child).layout.height;
	const int deepTargets[] = {32767 - 3, 40000, 70000, 700000};
	int frameMs = 200;
	for (const int target : deepTargets) {
		dispatchTouch(gea::framework::events::TouchPhase::Down, true, dragX, dragY);
		tree.setScrollTop(mountedLists[0], target);
		for (int i = 0; i < 4; ++i) {
			frameMs += 16;
			gea::framework::app::Application::frame(frameMs);
		}
		dispatchTouch(gea::framework::events::TouchPhase::Up, false, dragX, dragY);
		frameMs += 16;
		gea::framework::app::Application::frame(frameMs);
		const int scrollY = tree.node(mountedLists[0]).layout.scroll_y;
		if (scrollY < target - rowH || scrollY > target + rowH) {
			std::fprintf(stderr, "[test_gea_virtual_list_main] deep scroll to %d landed at %d\n", target, scrollY);
			dumpTree("test_gea_virtual_list_main");
			return 1;
		}
		char phase[32];
		std::snprintf(phase, sizeof phase, "deep-%d", target);
		if (!verifyVisibleRowBindings(mountedLists[0], phase)) {
			dumpTree("test_gea_virtual_list_main");
			return 1;
		}
	}

	auto switchMode = [&]() {
		const int button = descendantWithClass(tree.mountedRoot(), "mode-switch");
		if (button < 0) return false;
		const auto &bounds = tree.node(button).layout;
		const int x = bounds.x + bounds.width / 2, y = bounds.y + bounds.height / 2;
		dispatchTouch(gea::framework::events::TouchPhase::Down, true, x, y);
		gea::framework::app::Application::frame(frameMs += 16);
		dispatchTouch(gea::framework::events::TouchPhase::Up, false, x, y);
		for (int i = 0; i < 4; ++i) gea::framework::app::Application::frame(frameMs += 16);
		return true;
	};
	for (int pass = 0; pass < 3; ++pass) {
		if (!switchMode()) return 1;
		const int mixed = descendantWithClass(tree.mountedRoot(), "mixed-list");
		if (mixed < 0 || tree.node(mixed).layout.height != kViewportHeight || tree.node(mixed).layout.y != 0) {
			std::fprintf(stderr, "Expected a full-screen mixed list\n");
			return 1;
		}
		// Traverse two slot boundaries without allowing idle frames to
		// hide a full-screen upload. Compare against a fresh paint below.
		for (int offset = 8; offset <= 800; offset += 8) {
			const int before = flushPixelCount();
			tree.setScrollTop(mixed, offset);
			gea::framework::app::Application::frame(frameMs += 16);
			const int sent = flushPixelCount() - before;
			if (offset > 16 && (sent <= 0 || sent >= kViewportHeight * kViewportWidth)) {
				std::fprintf(stderr, "Expected partial band upload at %d, got %d pixels\n", offset, sent);
				return 1;
			}
		}
		std::vector<gea::framework::graphics::pixel::native_t> frame;
		frame.reserve(kViewportWidth * kViewportHeight);
		for (int y = 0; y < kViewportHeight; ++y)
			for (int x = 0; x < kViewportWidth; ++x) frame.push_back(presentedPixelAt(x, y));
		tree.markDisplayListDirty();
		tree.nodes()[tree.mountedRoot()].render.dirty = 1;
		gea::framework::app::Application::frame(frameMs += 16);
		for (int y = 0; y < kViewportHeight; ++y)
			for (int x = 0; x < kViewportWidth; ++x)
				if (frame[y * kViewportWidth + x] != presentedPixelAt(x, y)) {
					std::fprintf(stderr, "Mismatch against full paint at %d,%d\n", x, y);
					return 1;
				}
		for (int offset : {0, 7, 18, 33, 22, 9, 900, 6000, 6006, 5998, 480, 0}) {
			tree.setScrollTop(mixed, offset);
			for (int i = 0; i < 4; ++i) gea::framework::app::Application::frame(frameMs += 16);
			for (int y = 0; y < kViewportHeight; ++y)
				for (int x = 0; x < kViewportWidth; ++x)
					if (displayPixelAt(x, y) != presentedPixelAt(x, y)) {
						std::fprintf(stderr, "Mismatch at %d,%d after scroll to %d\n", x, y, offset);
						return 1;
					}
			int sizes = 0;
			std::vector<std::pair<int, int>> spans;
			for (int id = tree.node(mixed).first_child; id >= 0; id = tree.node(id).next_sibling) {
				const auto &box = tree.node(id).layout;
				if (box.height == 128) sizes |= 1;
				if (box.height == 320) sizes |= 2;
				if (box.height == 208) sizes |= 4;
				if (box.y < kViewportHeight && box.y + box.height > 0) {
					spans.emplace_back(std::max<int>(0, box.y), std::min(box.y + box.height, kViewportHeight));
				}
			}
			std::sort(spans.begin(), spans.end());
			int visible = 0;
			for (const auto &[top, bottom] : spans) {
				if (top != visible) {
					std::fprintf(stderr, "Mixed rows at %d: expected next row at %d, got %d\n", offset, visible, top);
					return 1;
				}
				visible = bottom;
			}
			if (sizes != 7 || visible != kViewportHeight) {
				std::fprintf(stderr, "Mixed rows at %d: sizes=%d coverage=%d\n", offset, sizes, visible);
				return 1;
			}
		}
		// Coast across recycled rows in both directions. No settling
		// frames are allowed between checking the new visible spans.
		for (int direction : {1, -1}) {
			const int from = direction > 0 ? 1100 : 300;
			setNativeNowMs(frameMs);
			dispatchTouch(gea::framework::events::TouchPhase::Down, true, dragX, from);
			gea::framework::app::Application::frame(frameMs += 16);
			for (int step = 1; step <= 8; ++step) {
				setNativeNowMs(frameMs);
				dispatchTouch(gea::framework::events::TouchPhase::Move, true, dragX, from - direction * step * 56);
				gea::framework::app::Application::frame(frameMs += 16);
			}
			setNativeNowMs(frameMs);
			dispatchTouch(gea::framework::events::TouchPhase::Up, false, dragX, from - direction * 448);
			const int release = tree.node(mixed).layout.scroll_y;
			bool preparedMixed = false;
			for (int tick = 0; tick < 48; ++tick) {
				gea::framework::app::Application::frame(frameMs += 16);
				std::vector<std::pair<int,int>> visibleRows;
				for (int id = tree.node(mixed).first_child; id >= 0; id = tree.node(id).next_sibling) {
					const auto &box = tree.node(id).layout;
					if (tree.node(id).render.dirty && !tree.node(mixed).render.non_scroll_dirty &&
					    box.y != gea::embedded::ui::positionPxOffset<0>(tree.node(id)) - tree.node(mixed).layout.scroll_y)
						preparedMixed = true;
					const int top = std::max<int>(0, box.y);
					const int bottom = std::min(kViewportHeight, box.y + box.height);
					if (top < bottom) visibleRows.emplace_back(top, bottom);
				}
				std::sort(visibleRows.begin(), visibleRows.end());
				int covered = 0;
				for (const auto &[top, bottom] : visibleRows) {
					if (top != covered) {
						std::fprintf(stderr, "Fling gap or overlap at tick %d: %d vs %d\n", tick, top, covered);
						return 1;
					}
					covered = bottom;
				}
				if (covered != kViewportHeight) {
					std::fprintf(stderr, "Fling coverage %d at tick %d\n", covered, tick);
					return 1;
				}
			}
			if (!preparedMixed) {
				std::fprintf(stderr, "Mixed rows did not prepare hidden slots in direction %d\n", direction);
				return 1;
			}
			if ((tree.node(mixed).layout.scroll_y - release) * direction < 320) {
				std::fprintf(stderr, "Fling did not cross a row after release at %d, now %d\n", release, tree.node(mixed).layout.scroll_y);
				return 1;
			}
		}
		if (!switchMode()) return 1;
		const int restored = descendantWithClass(tree.mountedRoot(), "probe-list");
		if (restored < 0 || !verifyVisibleRowBindings(restored, "restored")) return 1;
		setNativeNowMs(frameMs);
		dispatchTouch(gea::framework::events::TouchPhase::Down, true, dragX, dragY);
		for (int step = 1; step <= 6; ++step) {
			setNativeNowMs(frameMs += 16);
			dispatchTouch(gea::framework::events::TouchPhase::Move, true, dragX, dragY - step * 32);
			gea::framework::app::Application::frame(frameMs);
		}
		dispatchTouch(gea::framework::events::TouchPhase::Up, false, dragX, dragY - 192);
		const int releaseY = tree.node(restored).layout.scroll_y;
		bool preparedHiddenRow = false;
		for (int tick = 0; tick < 60; ++tick) {
			setNativeNowMs(frameMs += 16);
			gea::framework::app::Application::frame(frameMs);
			const auto &viewport = tree.node(restored);
			int coverage = 0;
			for (int id = viewport.first_child; id >= 0; id = tree.node(id).next_sibling) {
				const auto &row = tree.node(id).layout;
				const int top = std::max<int>(row.y, viewport.layout.y);
				const int bottom = std::min<int>(row.y + row.height, kViewportHeight);
				if (top >= bottom) {
					if (tree.node(id).render.dirty && !viewport.render.non_scroll_dirty &&
					    row.y != viewport.layout.y - viewport.layout.scroll_y +
					                 gea::embedded::ui::positionPxOffset<0>(tree.node(id)))
						preparedHiddenRow = true;
					continue;
				}
				const int label = descendantWithClass(id, "probe-row-index");
				const int expected = (row.y + viewport.layout.scroll_y - viewport.layout.y) / row.height + 1;
				if (label < 0 || std::string(tree.node(label).text) != "#" + std::to_string(expected)) {
					std::fprintf(stderr, "Stats recycled the wrong visible row on tick %d\n", tick);
					return 1;
				}
				coverage += bottom - top;
			}
			if (coverage != viewport.layout.height) {
				std::fprintf(stderr, "Stats coverage %d on tick %d\n", coverage, tick);
				return 1;
			}
		}
		if (tree.node(restored).layout.scroll_y - releaseY < 320) return 1;
		if (!preparedHiddenRow) {
			std::fprintf(stderr, "Stats did not prepare a hidden replacement during momentum\n");
			return 1;
		}
	}
	return 0;
}
