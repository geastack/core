// SPDX-License-Identifier: Apache-2.0
// Flexible (`fr`) grid rows, per CSS Grid "Find the Size of an fr":
// - in a grid whose height is auto, fr rows size from their contents: the flex
//   fraction is the largest content height per fr (a factor below one counts
//   as one), and each row takes the larger of its content and its share;
// - in a grid with a definite height, fr rows split the free space, and
//   factors summing to less than one take only that part of it;
// - min-height/max-height on an auto-height grid re-run the split against
//   that height.
#include "native_test_harness.h"
#include "graphics/font.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/tree_internal.h"
#include <cstdio>
#include <initializer_list>
namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated {
void ensureLinked() {}
const RasterizedFontData *lookupFontForFamily(int, int) { return nullptr; }
}
using namespace gea::embedded::ui;
using namespace gea::embedded::test;

namespace {

int gFailures = 0;

void expectEqual(int actual, int expected, const char *label)
{
	if (actual == expected) return;
	std::fprintf(stderr, "[grid_flexible_rows] FAIL %s: expected %d, got %d\n", label, expected, actual);
	++gFailures;
}

struct Grid {
	NodeHandle grid;
	NodeHandle items[4];
	int count = 0;
};

// A 200x400 root holding one single-column grid whose items have the given
// heights. `extra` styles the grid (property, value pairs).
Grid layoutGrid(const char *rows, std::initializer_list<int> heights,
                std::initializer_list<const char *> extra = {})
{
	resetNativeHost();
	setNativeDisplaySize(200, 400);
	setViewportMetrics(200, 400, 1.0);
	auto &doc = Document::instance();
	auto root = doc.createView();
	root.style().setProperty("width", "200px");
	root.style().setProperty("height", "400px");
	Grid out;
	out.grid = doc.createView();
	out.grid.style().setProperty("display", "grid");
	out.grid.style().setProperty("grid-template-rows", rows);
	for (auto it = extra.begin(); it != extra.end() && it + 1 != extra.end(); it += 2)
		out.grid.style().setProperty(*it, *(it + 1));
	root.appendChild(out.grid);
	for (int h : heights) {
		auto item = doc.createView();
		char value[16];
		std::snprintf(value, sizeof value, "%dpx", h);
		item.style().setProperty("height", value);
		out.grid.appendChild(item);
		out.items[out.count++] = item;
	}
	Tree::instance().mount(root.id(), 200, 400);
	return out;
}

int y(NodeHandle node) { return Tree::instance().node(node.id()).layout.y; }
int height(NodeHandle node) { return Tree::instance().node(node.id()).layout.height; }
int width(NodeHandle node) { return Tree::instance().node(node.id()).layout.width; }

void testAutoHeightEqualRowsTakeTallestContent()
{
	// 1fr 1fr with 30px and 60px contents: the fraction is 60, both rows 60.
	auto g = layoutGrid("1fr 1fr", {30, 60});
	expectEqual(y(g.items[1]), 60, "auto 1fr 1fr: second row starts at 60");
	expectEqual(height(g.grid), 120, "auto 1fr 1fr: grid height");
}

void testAutoHeightWeightedRows()
{
	// 2fr 1fr with 30px and 60px: fraction = max(30/2, 60) = 60, rows 120/60.
	auto g = layoutGrid("2fr 1fr", {30, 60});
	expectEqual(y(g.items[1]), 120, "auto 2fr 1fr: second row starts at 120");
	expectEqual(height(g.grid), 180, "auto 2fr 1fr: grid height");
}

void testAutoHeightFractionalRows()
{
	// 1.5fr 0.5fr with 30px and 40px: fraction = max(30/1.5, 40) = 40,
	// rows max(30, 60) = 60 and max(40, 20) = 40.
	auto g = layoutGrid("1.5fr 0.5fr", {30, 40});
	expectEqual(y(g.items[1]), 60, "auto 1.5fr 0.5fr: second row starts at 60");
	expectEqual(height(g.grid), 100, "auto 1.5fr 0.5fr: grid height");
}

void testAutoHeightRowsSummingBelowOne()
{
	// 0.5fr 0.5fr with 40px and 10px: factors below one count as one for the
	// fraction (40), so rows are 40 and max(10, 20) = 20; no row is cut below
	// its content.
	auto g = layoutGrid("0.5fr 0.5fr", {40, 10});
	expectEqual(y(g.items[1]), 40, "auto 0.5fr 0.5fr: second row starts at 40");
	expectEqual(height(g.grid), 60, "auto 0.5fr 0.5fr: grid height");
}

void testAutoHeightMixedTracks()
{
	// 20px auto 1fr with a gap: fixed and auto rows keep their sizes, the fr
	// row its content; nothing stretches to the 400px parent.
	auto g = layoutGrid("20px auto 1fr", {10, 25, 35}, {"row-gap", "5px"});
	expectEqual(y(g.items[1]), 25, "auto mixed: auto row after 20px + gap");
	expectEqual(y(g.items[2]), 55, "auto mixed: fr row after auto row + gap");
	expectEqual(height(g.grid), 90, "auto mixed: grid height");
}

void testFixedHeightRowsSplitHeight()
{
	// height 300px, 1fr 2fr: rows 100/200 whatever the contents.
	auto g = layoutGrid("1fr 2fr", {30, 60}, {"height", "300px"});
	expectEqual(height(g.grid), 300, "fixed 1fr 2fr: grid height");
	expectEqual(y(g.items[1]), 100, "fixed 1fr 2fr: second row starts at 100");
}

void testFixedHeightFractionalRowsSplitHeight()
{
	// height 300px, 0.5fr 1.5fr: rows 75/225.
	auto g = layoutGrid("0.5fr 1.5fr", {10, 10}, {"height", "300px"});
	expectEqual(y(g.items[1]), 75, "fixed 0.5fr 1.5fr: second row starts at 75");
}

void testFixedHeightRowsSummingBelowOne()
{
	// height 300px, 0.5fr 0.25fr: the factors take three quarters of the
	// space, rows 150/75, leaving 75px empty below them.
	auto g = layoutGrid("0.5fr 0.25fr", {10, 10}, {"height", "300px"});
	expectEqual(y(g.items[1]), 150, "fixed 0.5fr 0.25fr: second row starts at 150");
}

void testFractionalColumnsSummingBelowOne()
{
	// 200px wide, columns 0.5fr 0.25fr: 100 and 50, 50px left over.
	auto g = layoutGrid("auto", {10, 10}, {"grid-template-columns", "0.5fr 0.25fr"});
	expectEqual(width(g.items[0]), 100, "columns 0.5fr 0.25fr: first column");
	expectEqual(width(g.items[1]), 50, "columns 0.5fr 0.25fr: second column");
}

void testMinHeightRedistributesFlexibleRows()
{
	// Auto height, contents 30/60 (180 total under 2fr 1fr), min-height 300:
	// the rows are found again against 300 as definite space, 200/100.
	auto g = layoutGrid("2fr 1fr", {30, 60}, {"min-height", "300px"});
	expectEqual(height(g.grid), 300, "min-height 2fr 1fr: grid height");
	expectEqual(y(g.items[1]), 200, "min-height 2fr 1fr: second row starts at 200");
}

void testMaxHeightKeepsRowsAtContent()
{
	// Auto height, 1fr 1fr with 30/60 contents (120), max-height 80: against 80
	// the 1fr share (40) is below the 60px row's content, so that row keeps 60;
	// the 20px left is below the other row's 30px content, so it keeps 30 too.
	// Rows never shrink under their contents; they overflow the 80px grid.
	auto g = layoutGrid("1fr 1fr", {30, 60}, {"max-height", "80px"});
	expectEqual(height(g.grid), 80, "max-height 1fr 1fr: grid height");
	expectEqual(y(g.items[1]), 30, "max-height 1fr 1fr: second row starts at 30");
}


}  // namespace

int main()
{
	testAutoHeightEqualRowsTakeTallestContent();
	testAutoHeightWeightedRows();
	testAutoHeightFractionalRows();
	testAutoHeightRowsSummingBelowOne();
	testAutoHeightMixedTracks();
	testFixedHeightRowsSplitHeight();
	testFixedHeightFractionalRowsSplitHeight();
	testFixedHeightRowsSummingBelowOne();
	testFractionalColumnsSummingBelowOne();
	testMinHeightRedistributesFlexibleRows();
	testMaxHeightKeepsRowsAtContent();
	if (gFailures == 0) {
		std::fprintf(stderr, "[grid_flexible_rows] ALL PASS\n");
		return 0;
	}
	std::fprintf(stderr, "[grid_flexible_rows] %d FAILURE(S)\n", gFailures);
	return 1;
}
