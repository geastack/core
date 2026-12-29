#include "native_test_harness.h"

#include <cstdio>

#include "ui/canvas_element.h"
#include "ui/node_model.h"

extern void __gea_top_level();

int main()
{
	using namespace gea::embedded::test;
	resetNativeHost();
	__gea_top_level();

	const auto canvases = nodesWithType(gea::embedded::ui::NodeType::Canvas);
	if (canvases.size() != 1) {
		std::fprintf(stderr, "[test_gea_canvas_main] expected one canvas node, got %zu\n", canvases.size());
		dumpTree("test_gea_canvas_main");
		return 1;
	}

	if (nodesWithClass("canvas-basic").size() != 1) {
		std::fprintf(stderr, "[test_gea_canvas_main] expected canvas-basic class\n");
		dumpTree("test_gea_canvas_main");
		return 1;
	}

	auto ctx = gea::embedded::ui::CanvasRenderingContext2D(canvases.front());
	auto check = [&](int x, int y, int r, int g, int b) {
		std::uint8_t data[4]{};
		ctx.readImageData(x, y, 1, 1, data);
		if (std::abs(data[0] - r) <= 9 && std::abs(data[1] - g) <= 9 && std::abs(data[2] - b) <= 9 && data[3] == 255)
			return true;
		std::fprintf(stderr, "Canvas pipeline at %d,%d returned %d,%d,%d,%d\n", x, y, data[0], data[1], data[2],
					 data[3]);
		return false;
	};
	if (!check(1, 2, 243, 12, 0) || !check(38, 6, 0, 255, 0) || !check(50, 6, 255, 0, 0) ||
		!check(59, 25, 255, 255, 255))
		return 1;
	refresh();
	if (!check(34, 24, 0, 0, 0) || !check(58, 18, 255, 0, 0) || !check(1, 2, 243, 12, 0) || !check(52, 18, 255, 0, 0) ||
		!check(38, 28, 255, 0, 0))
		return 1;
	return 0;
}
