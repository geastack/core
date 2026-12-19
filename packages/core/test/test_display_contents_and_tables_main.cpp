// SPDX-License-Identifier: Apache-2.0
// `display: contents` and HTML tables. A contents box makes no box of its own
// and its children take part in its parent's flex or grid layout. A table is a
// grid: its rows and row groups are contents boxes and the grid layout places
// its cells by row, colspan and rowspan, with a caption above them.
#include "native_test_harness.h"
#include "display.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/style.h"
#include "ui/tree_internal.h"
#include <cstdio>
#include <initializer_list>
#include <vector>

namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::embedded::test;

namespace {

bool ok = true;

void check(bool condition, const char *label)
{
	if (condition) return;
	std::fprintf(stderr, "[display-contents-and-tables] FAIL %s\n", label);
	ok = false;
}

struct Rect { int x, y, width, height; };

Rect rectOf(const NodeHandle &node)
{
	const auto rect = node.getBoundingClientRect();
	return {static_cast<int>(rect.x()), static_cast<int>(rect.y()), static_cast<int>(rect.width()), static_cast<int>(rect.height())};
}

NodeHandle element(const char *tag, int width = 0, int height = 0)
{
	auto node = Document::instance().createElement(tag);
	if (width) node.style().width(width);
	if (height) node.style().height(height);
	return node;
}

NodeHandle fresh(int width, int height)
{
	StyleSheet::instance().clear();
	Tree::instance().clear();
	auto root = element("div", width, height);
	return root;
}

void mount(const NodeHandle &root, int width, int height)
{
	Document::instance().mount(root, width, height);
}

void refresh()
{
	Document::instance().refreshMountedIfDirty();
}

// A row of cells of the given widths, each 10 tall.
NodeHandle row(std::initializer_list<int> widths, std::vector<NodeHandle> &cells, const char *tag = "td")
{
	auto tr = element("tr");
	for (int width : widths) {
		auto cell = element(tag, width, 10);
		tr.appendChild(cell);
		cells.push_back(cell);
	}
	return tr;
}

void contentsInFlex()
{
	auto root = fresh(400, 200);
	auto flex = element("div", 400, 20);
	flex.style().setProperty("display", "flex");
	auto a = element("div", 30, 10);
	auto wrapper = element("div");
	wrapper.style().setProperty("display", "contents");
	auto b = element("div", 30, 10);
	auto c = element("div", 30, 10);
	wrapper.appendChild(b);
	wrapper.appendChild(c);
	flex.appendChild(a);
	flex.appendChild(wrapper);
	root.appendChild(flex);
	mount(root, 400, 200);
	const Rect ra = rectOf(a), rb = rectOf(b), rc = rectOf(c);
	check(rb.x == ra.x + 30 && rc.x == rb.x + 30, "children of a contents box are flex items of its parent");
	check(rb.y == ra.y && rc.y == ra.y, "a contents box's flex items share the parent's row");
}

void contentsInGrid()
{
	auto root = fresh(400, 200);
	auto grid = element("div", 100);
	grid.style().setProperty("display", "grid");
	grid.style().setProperty("grid-template-columns", "50px 50px");
	auto wrapper = element("div");
	wrapper.style().setProperty("display", "contents");
	auto a = element("div", 0, 10);
	auto b = element("div", 0, 10);
	auto c = element("div", 0, 10);
	wrapper.appendChild(a);
	wrapper.appendChild(b);
	grid.appendChild(wrapper);
	grid.appendChild(c);
	root.appendChild(grid);
	mount(root, 400, 200);
	const Rect ra = rectOf(a), rb = rectOf(b), rc = rectOf(c);
	check(rb.x == ra.x + 50 && rb.y == ra.y, "children of a contents box fill the grid's columns");
	check(rc.x == ra.x && rc.y == ra.y + 10, "the grid's next item wraps under the contents box's first child");
}

void columnsLineUp()
{
	auto root = fresh(480, 300);
	auto table = element("table");
	auto tbody = element("tbody");
	std::vector<NodeHandle> cells;
	tbody.appendChild(row({40, 10, 10}, cells));
	tbody.appendChild(row({10, 60, 10}, cells));
	table.appendChild(tbody);
	root.appendChild(table);
	mount(root, 480, 300);
	Rect r[6];
	for (int i = 0; i < 6; ++i) r[i] = rectOf(cells[i]);
	check(r[3].x == r[0].x && r[4].x == r[1].x && r[5].x == r[2].x, "cells in the same column line up across rows");
	check(r[1].x >= r[0].x + 40 && r[2].x >= r[4].x + 60, "each column is as wide as its widest cell");
	check(r[0].y == r[1].y && r[1].y == r[2].y && r[3].y >= r[0].y + 10, "each row sits under the one before");
}

void spans()
{
	auto root = fresh(480, 300);
	auto table = element("table");
	std::vector<NodeHandle> cells;
	auto first = row({0, 20}, cells);
	cells[0].setAttribute("colspan", "2");
	auto second = row({20, 20, 20}, cells);
	auto third = row({20}, cells);
	cells[5].setAttribute("rowspan", "2");
	auto fourth = row({20, 20}, cells);
	table.appendChild(first);
	table.appendChild(second);
	table.appendChild(third);
	table.appendChild(fourth);
	root.appendChild(table);
	mount(root, 480, 300);
	const Rect wide = rectOf(cells[0]), afterWide = rectOf(cells[1]);
	const Rect c0 = rectOf(cells[2]), c1 = rectOf(cells[3]), c2 = rectOf(cells[4]);
	check(wide.x == c0.x && wide.width >= c1.x + c1.width - c0.x, "colspan=2 covers two columns");
	check(afterWide.x == c2.x, "the cell after a colspan takes the next free column");
	const Rect tall = rectOf(cells[5]), below0 = rectOf(cells[6]), below1 = rectOf(cells[7]);
	check(tall.x == c0.x && tall.height >= below0.y + below0.height - tall.y, "rowspan=2 covers two rows");
	check(below0.x == c1.x && below1.x == c2.x, "a row under a rowspan skips the column it covers");
}

void captionAndGroups()
{
	auto root = fresh(480, 300);
	auto table = element("table");
	auto caption = element("caption", 0, 12);
	auto thead = element("thead");
	auto tbody = element("tbody");
	std::vector<NodeHandle> cells;
	thead.appendChild(row({30, 30}, cells, "th"));
	tbody.appendChild(row({50, 10}, cells));
	table.appendChild(caption);
	table.appendChild(thead);
	table.appendChild(tbody);
	root.appendChild(table);
	mount(root, 480, 300);
	const Rect rc = rectOf(caption), h0 = rectOf(cells[0]), h1 = rectOf(cells[1]), d0 = rectOf(cells[2]), d1 = rectOf(cells[3]);
	check(rc.y + rc.height <= h0.y, "the caption sits above the rows");
	check(rc.x == h0.x && rc.width >= h1.x + h1.width - h0.x, "the caption spans every column");
	check(h0.x == d0.x && h1.x == d1.x && h1.x >= d0.x + 50, "rows in thead and tbody share the table's columns");
}

void rowAddedLater()
{
	auto root = fresh(480, 300);
	auto table = element("table");
	std::vector<NodeHandle> cells;
	table.appendChild(row({20, 20}, cells));
	root.appendChild(table);
	mount(root, 480, 300);
	table.appendChild(row({70, 20}, cells));
	refresh();
	const Rect a = rectOf(cells[0]), b = rectOf(cells[1]), c = rectOf(cells[2]), d = rectOf(cells[3]);
	check(c.x == a.x && d.x == b.x && b.x >= a.x + 70, "a row added after mounting joins the table's columns");
	check(c.y >= a.y + 10, "the added row sits under the first");
	cells[0].setAttribute("colspan", "2");
	refresh();
	check(rectOf(cells[1]).x >= rectOf(cells[3]).x + 20, "a colspan set later moves the cells after it");
}

void wideTable()
{
	auto root = fresh(800, 200);
	auto table = element("table");
	std::vector<NodeHandle> cells;
	table.appendChild(row({20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20}, cells));
	table.appendChild(row({20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20}, cells));
	root.appendChild(table);
	mount(root, 800, 200);
	bool aligned = true, ordered = true;
	for (int i = 0; i < 12; ++i) {
		aligned = aligned && rectOf(cells[i]).x == rectOf(cells[12 + i]).x;
		if (i) ordered = ordered && rectOf(cells[i]).x >= rectOf(cells[i - 1]).x + 20;
	}
	check(ordered, "a table wider than eight columns keeps every cell in its own column");
	check(aligned, "columns past the eighth line up across rows");
}

void cssStillWins()
{
	auto root = fresh(480, 300);
	auto table = element("table");
	std::vector<NodeHandle> cells;
	table.appendChild(row({20, 20, 20}, cells));
	table.appendChild(row({20}, cells));
	cells[3].style().setProperty("grid-column-start", "3");
	auto blockRow = element("tr");
	blockRow.style().setProperty("display", "flex");
	auto x = element("td", 15, 10);
	auto y = element("td", 15, 10);
	blockRow.appendChild(x);
	blockRow.appendChild(y);
	table.appendChild(blockRow);
	root.appendChild(table);
	mount(root, 480, 300);
	check(rectOf(cells[3]).x == rectOf(cells[2]).x, "a cell's own grid-column-start wins over table placement");
	check(rectOf(y).x == rectOf(x).x + 15 && rectOf(y).y == rectOf(x).y, "a row the app styles as flex lays its cells out itself");
}

// Cells sized by their text, as an app writes them: each cell stretches to its
// column, and a colspan cell to both of its columns.
void autoWidthCells()
{
	auto root = fresh(402, 400);
	auto table = element("table");
	auto tbody = element("tbody");
	std::vector<NodeHandle> cells;
	const char *texts[3][4] = {{"name 000", "size 000", "kind 000", "date 000"},
	                           {"row 001 wide", nullptr, "kind 001", "date 001"},
	                           {"name 002", "size 002", "kind 002", "date 002"}};
	for (int r = 0; r < 3; ++r) {
		auto tr = element("tr");
		for (int c = 0; c < 4; ++c) {
			if (!texts[r][c]) continue;
			auto td = element("td");
			if (r == 1 && c == 0) td.setAttribute("colspan", "2");
			auto label = element("span");
			label.setText(texts[r][c]);
			td.appendChild(label);
			tr.appendChild(td);
			cells.push_back(td);
		}
		tbody.appendChild(tr);
	}
	table.appendChild(tbody);
	root.appendChild(table);
	mount(root, 402, 400);
	const Rect wide = rectOf(cells[4]), first = rectOf(cells[0]), second = rectOf(cells[1]);
	check(rectOf(cells[2]).width == rectOf(cells[9]).width && rectOf(cells[2]).width > 0, "an auto-width cell stretches to its column");
	check(wide.width >= second.x + second.width - first.x, "an auto-width colspan cell covers both columns");
}

}  // namespace

int main()
{
	resetNativeHost();
	setNativeDisplaySize(800, 400);
	setViewportMetrics(800, 400, 1);
	contentsInFlex();
	contentsInGrid();
	columnsLineUp();
	spans();
	captionAndGroups();
	rowAddedLater();
	wideTable();
	cssStillWins();
	autoWidthCells();
	if (ok) std::puts("[display-contents-and-tables] PASS");
	return ok ? 0 : 1;
}
