// A vertical drag over a long page moves only the commands a replay reaches
// (DisplayList::beginLazyScroll) and must present exactly what a full repaint
// at the same offset does: rows with rounded borders, inset shadows, text
// (alpha scopes) and overflow clips (clip scopes), dragged both ways by uneven
// steps, including steps that cross many rows. A page whose rows carry
// opacity is a stacking context painted out of order, which the drag must
// fall back from (moving every command each frame), and still match.
//
// Rows are solid colours: a gradient's dither follows the screen position,
// so blitted gradient pixels differ from a fresh repaint at any scroll path.
#include "display.h"
#include "native_test_harness.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/refresh_perf.h"
#include "ui/tree_state.h"
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <vector>
namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::embedded::test;

static constexpr int kW = 120;
static constexpr int kH = 120;
static constexpr int kRows = 40;

static int failures = 0;
static void check(bool ok, const char *what, int detail = 0)
{
	if (ok) return;
	std::fprintf(stderr, "[test_lazy_root_scroll] FAIL: %s (%d)\n", what, detail);
	++failures;
}

static std::vector<std::uint16_t> presented()
{
	std::vector<std::uint16_t> result;
	for (int y = 0; y < kH; ++y)
		for (int x = 0; x < kW; ++x) result.push_back(presentedPixelAt(x, y));
	return result;
}

struct Page
{
	int root = -1;
	int page = -1;
};

static Page build(bool opacity)
{
	resetNativeHost();
	setNativeDisplaySize(kW, kH);
	auto &document = Document::instance();
	auto root = document.createView();
	root.style().setProperty("display", "block");
	root.style().width(kW); root.style().height(kH);
	root.style().backgroundColor(0);
	auto page = document.createView();
	page.style().setProperty("display", "block");
	page.style().width(kW); page.style().height(kH);
	page.style().setProperty("overflow-y", "scroll");
	root.appendChild(page);
	for (int i = 0; i < kRows; ++i) {
		auto row = document.createView();
		row.style().setProperty("display", "flex");
		row.style().width(100); row.style().height(24);
		row.style().setProperty("margin-bottom", "4px");
		row.style().setProperty("border", "2px solid #668899");
		row.style().setProperty("border-radius", "8px");
		row.style().setProperty("background", i % 2 ? "#335577" : "#224466");
		if (i % 4 == 1) row.style().setProperty("box-shadow", "inset 1px 1px 2px #000000");
		if (opacity && i % 3 == 0) row.style().setProperty("opacity", "0.7");
		if (i % 5 == 2) row.style().setProperty("overflow", "hidden");
		auto mark = document.createView();
		mark.style().width(12 + (i * 7) % 30); mark.style().height(12);
		mark.style().setProperty("margin", "4px");
		mark.style().backgroundColor(static_cast<std::uint16_t>(0x1f + i * 0x0841));
		if (i % 5 == 2) mark.style().setProperty("margin-left", "-6px");
		row.appendChild(mark);
		auto label = document.createText(i % 2 ? "Row AV" : "Item 7");
		label.style().setProperty("color", "#ddeeff");
		label.style().setProperty("font-size", "16px");
		label.style().setProperty("line-height", "16px");
		label.style().height(16);
		row.appendChild(label);
		page.appendChild(row);
	}
	document.mount(root, kW, kH);
	document.refresh(root, kW, kH);
	return {root.id(), page.id()};
}

// Drags `count` frames by the given steps, then checks what is on screen
// against a full repaint at the same offset.
static void drag(const int *steps, int count, const char *label, bool opacity = false)
{
	const Page p = build(opacity);
	auto &document = Document::instance();
	auto &tree = Tree::instance();
	int y = 60;
	tree.pointerDown(60, y);
	int lazyFrames = 0;
	for (int i = 0; i < count; ++i) {
		y += steps[i];
		refreshPerfStatsReset();
		tree.pointerMove(60, y);
		document.refresh(NodeHandle(p.root), kW, kH);
		lazyFrames += refreshPerfStatsRead().rootScrollLazyFrames;
	}
	const int scrollY = tree.node(p.page).layout.scroll_y;
	const auto incremental = presented();
	// A screenshot mid-drag replays the list itself: the commands the drag
	// left behind must be where the panel shows them.
	std::vector<std::uint16_t> snapshot(kW * kH);
	check(renderRetainedSnapshotRgb565(snapshot.data(), kW, kH), "a snapshot replays the list");
	int snapshotDiffering = 0;
	// The panel holds its pixels byte-swapped; the snapshot is plain RGB565.
	for (std::size_t i = 0; i < snapshot.size(); ++i)
		snapshotDiffering += snapshot[i] != static_cast<std::uint16_t>((incremental[i] << 8) | (incremental[i] >> 8));
	check(snapshotDiffering == 0, "a mid-drag snapshot matches the panel", snapshotDiffering);
	tree.markDisplayListDirty();
	tree.node(p.root).render.dirty = true;
	document.refresh(NodeHandle(p.root), kW, kH);
	check(tree.node(p.page).layout.scroll_y == scrollY, "the full repaint keeps the offset", scrollY);
	check(scrollY > 0, label, scrollY);
	if (GEA_EMBEDDED_UI_REFRESH_PERF && !opacity) check(lazyFrames > 0, "the drag moved the page lazily", count);
	const auto full = presented();
	int differing = 0, x0 = kW, y0 = kH, x1 = -1, y1 = -1;
	for (int py = 0; py < kH; ++py)
		for (int px = 0; px < kW; ++px)
			if (full[py * kW + px] != incremental[py * kW + px]) {
				++differing;
				x0 = std::min(x0, px); y0 = std::min(y0, py);
				x1 = std::max(x1, px); y1 = std::max(y1, py);
			}
	if (differing)
		std::fprintf(stderr, "[test_lazy_root_scroll] %s: %d frames, scroll %d, differing box %d,%d..%d,%d\n", label, count,
		             scrollY, x0, y0, x1, y1);
	check(differing == 0, label, differing);
	tree.pointerUp();
}

int main()
{
	// Up the page by small steps, then back by uneven ones.
	const int smooth[] = {-6, -9, -14, -11, -7, -13, -18, -5, 9, 4, 12, -3, -21};
	// (The first frames pass the touch slop and record the page whole.)
	for (int n = 3; n <= static_cast<int>(sizeof(smooth) / sizeof(smooth[0])); n += 2)
		drag(smooth, n, "small steps match a full repaint");
	// Steps of more than a viewport's worth of rows and back.
	const int jumps[] = {-8, -70, -95, 40, -130, 85, -2};
	drag(jumps, sizeof(jumps) / sizeof(jumps[0]), "large steps match a full repaint");
	drag(smooth, sizeof(smooth) / sizeof(smooth[0]), "rows with opacity match a full repaint", true);
	if (failures) return EXIT_FAILURE;
	std::puts("PASS: a lazily moved page matches a full repaint");
	return EXIT_SUCCESS;
}
