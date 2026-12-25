#include "native_test_harness.h"

#include "app.h"
#include "ui/tree_internal.h"
#include "ui/tree_state.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

extern void __gea_top_level();

namespace {
constexpr int kViewportWidth = 720;
constexpr int kViewportHeight = 1440;
constexpr double kDevicePixelRatio = 2.0;
constexpr const char *kTest = "test_gea_elements_virtual_list_main";
// An 800px viewport intersects up to 21 alternating 30/50px rows.
constexpr int kSlotCount = 26;

int rowTop(int index)
{
	return index / 2 * 80 + index % 2 * 30;
}

// The row indexes the visible labels show. nodesWithClass skips hidden nodes,
// so slots past the end of the list are not counted.
std::vector<int> visibleRowIndexes()
{
	std::vector<int> out;
	for (const int id : gea::embedded::test::nodesWithClass("row-label")) {
		const std::string text = gea::embedded::test::textContent(id);
		if (text.rfind("Row ", 0) != 0) continue;
		out.push_back(std::atoi(text.c_str() + 4));
	}
	return out;
}

// Every slot shows exactly one row, with no gaps or repeats across the window.
bool expectRows(const char *phase, int first)
{
	const auto indexes = visibleRowIndexes();
	std::vector<bool> seen(kSlotCount, false);
	bool ok = indexes.size() == static_cast<std::size_t>(kSlotCount);
	for (const int index : indexes) {
		const int offset = index - first;
		if (offset < 0 || offset >= kSlotCount || seen[offset]) ok = false;
		else seen[offset] = true;
	}
	if (!ok) {
		std::fprintf(stderr, "[%s] %s: expected rows %d..%d once each, got %zu labels:", kTest, phase, first, first + kSlotCount - 1, indexes.size());
		for (const int index : indexes) std::fprintf(stderr, " %d", index);
		std::fprintf(stderr, "\n");
	}
	return ok;
}
}  // namespace

int main()
{
	using namespace gea::embedded::test;
	auto &tree = gea::embedded::ui::Tree::instance();

	resetNativeHost();
	setNativeDisplaySize(kViewportWidth, kViewportHeight);
	gea::framework::app::Application::init(kViewportWidth, kViewportHeight, kDevicePixelRatio);
	__gea_top_level();
	refresh();
	gea::framework::app::Application::frame(16);

	const auto lists = nodesWithType(gea::embedded::ui::NodeType::VirtualList);
	if (lists.size() != 1) {
		std::fprintf(stderr, "[%s] expected one virtual-list node, got %zu\n", kTest, lists.size());
		dumpTree(kTest);
		return 1;
	}
	const auto &list = tree.node(lists[0]);

	// The rows are absolutely positioned, so the list's height comes only from
	// the class the app passes.
	const int expectedHeight = static_cast<int>(400 * kDevicePixelRatio);
	bool ok = true;
	if (list.layout.height != expectedHeight) {
		std::fprintf(stderr, "[%s] list height %d, expected %d from .rows\n", kTest, list.layout.height, expectedHeight);
		ok = false;
	}

	// The pool shows the initial window.
	ok = ok && expectRows("initial", 0);

	// Check the full native scroll range, including rows outside the mounted window.
	// Keep the native scroller alive and update both the row labels and positions.
	const int mounted = lists.front();
	const int x = kViewportWidth / 2;
	const int y = list.layout.y + 700;
	std::vector<int> previous(100, -1);
	auto verifyScroll = [&](int expected) {
		const auto current = nodesWithType(gea::embedded::ui::NodeType::VirtualList);
		if (current.size() != 1 || current.front() != mounted || tree.node(mounted).layout.scroll_y != expected) {
			std::fprintf(stderr, "[%s] expected the original list at offset %d\n", kTest, expected);
			return false;
		}
		const auto &viewport = tree.node(mounted).layout;
		// Unseen rows use the 40px average. An unpaired 30px row changes the estimate by 10px.
		if (std::abs(viewport.scroll_content_height - rowTop(100)) > 10) {
			std::fprintf(stderr, "[%s] content height %d, expected %d\n", kTest, viewport.scroll_content_height, rowTop(100));
			return false;
		}
		int first = 0;
		while (first < 100 && rowTop(first + 1) <= expected) ++first;
		const int start = std::min(100 - kSlotCount, std::max(0, first - 1));
		if (!expectRows("scroll", start)) return false;
		for (const int label : nodesWithClass("row-label")) {
			const auto &slot = tree.node(tree.node(tree.node(label).parent).parent);
			const auto &row = slot.layout;
			const int index = std::atoi(textContent(label).c_str() + 4);
			if (previous[index] >= 0 && previous[index] != label) {
				std::fprintf(stderr, "[%s] unchanged row %d was rebuilt\n", kTest, index);
				return false;
			}
			previous[index] = label;
			if (row.height != rowTop(index + 1) - rowTop(index) ||
			    gea::embedded::ui::positionPxOffset<0>(slot) != rowTop(index) ||
			    row.y != viewport.y + rowTop(index) - expected) {
				std::fprintf(stderr, "[%s] row %d at y=%d height=%d top=%d after scroll to %d\n", kTest, index, row.y, row.height, gea::embedded::ui::positionPxOffset<0>(slot), expected);
				return false;
			}
		}
		for (int i = 0; i < 100; ++i) {
			if (i < start || i >= start + kSlotCount) previous[i] = -1;
		}
		return true;
	};
	if (!verifyScroll(0)) return 1;
	using Phase = gea::framework::events::TouchPhase;
	dispatchTouch(Phase::Down, true, x, y);
	pumpFrame(32);
	for (int step = 1; step <= 8 && ok; ++step) {
		dispatchTouch(Phase::Move, true, x, y - step * 80);
		pumpFrame(32 + step * 16);
		// A drag gives up the 4px the engine waits for before it takes the gesture, once.
		ok = verifyScroll(step * 80 - 4);
	}
	dispatchTouch(Phase::Up, false, x, y - 640);
	if (!ok) return 1;
	dispatchTouch(Phase::Down, true, x, y);
	int now = 200;
	for (const int offset : {1600, 1629, 1630, 1631, 3200, 320, 0}) {
		tree.setScrollTop(mounted, offset);
		for (int frame = 0; frame < 4; ++frame) pumpFrame(now += 16);
		if (!verifyScroll(offset)) return 1;
	}
	dispatchTouch(Phase::Up, false, x, y);

	return 0;
}
