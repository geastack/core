#include "native_test_harness.h"
#include "display.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/refresh_perf.h"
#include "ui/style.h"
#include "ui/tree_internal.h"

#include <array>
#include <cassert>
#include <climits>
#include <cmath>
#include <cstdio>
#include <string>

namespace gea::framework::app::generated {
void drainMicrotasks() {}
}

namespace gea::framework::graphics::generated {
void ensureLinked() {}
}

namespace {
using namespace gea::embedded::test;
using namespace gea::embedded::ui;
using gea::platform::display::Display;

constexpr int width = 120, height = 80;
struct Scene {
	int root, page, bar;
};

Scene draw(int pixels, int rgb, int opacity)
{
	resetNativeHost();
	setNativeDisplaySize(width, height);
	setViewportMetrics(width, height, 1.0);
	auto &tree = Tree::instance();
	const int root = tree.createView(), page = tree.createView(), bar = tree.createView();
	NodeHandle(root).appendChild(NodeHandle(page));
	NodeHandle(page).appendChild(NodeHandle(bar));
	NodeHandle(root).style().width(width);
	NodeHandle(root).style().height(height);
	NodeHandle(root).style().backgroundColor(0x0000);
	auto panel = NodeHandle(page).style();
	panel.width(width);
	panel.height(height);
	panel.position(1);
	panel.left(0);
	panel.top(0);
	panel.opacity(opacity);
	auto fill = NodeHandle(bar).style();
	fill.position(1);
	fill.left(10);
	fill.top(20);
	fill.width(pixels);
	fill.height(10);
	fill.setProperty("border-radius", "4px");
	fill.backgroundColor(rgb);
	tree.mount(root, width, height);
	return {root, page, bar};
}

auto capture()
{
	std::array<unsigned, width * height> pixels{};
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width; ++x) pixels[y * width + x] = displayPixelAt(x, y);
	return pixels;
}

void resize(const Scene &scene, int size, int color)
{
	auto style = NodeHandle(scene.bar).style();
	style.setProperty("width", std::to_string(size) + "px");
	style.backgroundColor(color);
	refreshPerfStatsReset();
	Display::flushStatsReset();
	Tree::instance().refresh(scene.root, width, height);
}

void compareResize(int before, int after, int color)
{
	const auto scene = draw(before, 0xffff, 255);
	resize(scene, after, color);
	const auto actual = capture();
	const auto perf = refreshPerfStatsRead();
	assert(Tree::instance().node(scene.bar).layout.width == after);
	if (Display::aa() < 2 && color == 0xffff && before >= 32 && after >= 32) {
		assert(perf.treeReplayRegionSampleCount > 0);
		for (int i = 0; i < perf.treeReplayRegionSampleCount; ++i)
			assert(perf.treeReplayRegionX0[i] > 10);
	}
	draw(after, color, 255);
	assert(actual == capture());
}
}  // namespace

int main()
{
	compareResize(48, 80, 0xffff);
	compareResize(80, 48, 0xffff);
	compareResize(80, 5, 0xffff);
	compareResize(5, 80, 0xffff);
	compareResize(80, 60, 0xf800);

	auto scene = draw(64, 0xffff, 0);
	const auto hidden = capture();
	resize(scene, 42, 0xf800);
	assert(capture() == hidden);
	int calls = 0;
	Display::flushStatsRead(nullptr, &calls, nullptr);
	assert(!calls);
	NodeHandle(scene.page).style().opacity(255);
	Tree::instance().refresh(scene.root, width, height);
	const auto shown = capture();
	assert(shown != hidden);
	draw(42, 0xf800, 255);
	assert(capture() == shown);

	setViewportMetrics(width, height, 2.0);
	for (int x : {INT_MIN, -91, -2, -1, 0, 1, 2, 91, INT_MAX}) {
		gea::framework::events::PointerEvent event{};
		event.clientX = event.touches[0].pageY = x;
		toCssPixels(event);
		assert(event.clientX == std::lround(x / 2.0));
		assert(event.touches[0].pageY == event.clientX);
	}
	std::puts("Retained pages, bar damage and pointer rounding passed");
}
