// Tiled radial-gradient dot fields:
//   background: radial-gradient(circle, <dot> 1px, transparent 1.4px) 0 0 / 14px 14px, #000;
//
// Two engine pieces make this render like a browser. The radial gradient keeps
// its stops in absolute px (a 1px solid disc fading out by 1.4px, whatever the
// tile size), and the `background` shorthand keeps each layer's
// `<position> / <size>` and repeat instead of resetting them. Both are checked
// on the computed style (what native renderers such as macOS read) and on the
// software rasteriser's pixels.

#include "native_test_harness.h"

#include "display.h"
#include "graphics/font.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/style.h"
#include "ui/style_values.h"
#include "ui/tree_internal.h"

#include <cstdio>

namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated {
void ensureLinked() {}
const RasterizedFontData *lookupFontForFamily(int, int) { return nullptr; }
}

using namespace gea::embedded::ui;
using namespace gea::embedded::test;
namespace pixel = gea::framework::graphics::pixel;

namespace {

int failures = 0;

void expectInt(int actual, int expected, const char *label)
{
	if (actual == expected) return;
	std::fprintf(stderr, "[css_radial_dot_background] %s: expected %d, got %d\n", label, expected, actual);
	++failures;
}

void expectPixel(int x, int y, pixel::native_t expected, const char *label)
{
	const auto actual = displayPixelAt(x, y);
	if (actual == expected) return;
	std::fprintf(stderr, "[css_radial_dot_background] %s at (%d,%d): expected %x, got %x\n", label, x, y,
	             static_cast<unsigned>(expected), static_cast<unsigned>(actual));
	++failures;
}

void render(NodeHandle root)
{
	Document::instance().refresh(root, 120, 120);
	DisplayList::instance().replay();
}

}  // namespace

int main()
{
	resetNativeHost();
	setNativeDisplaySize(120, 120);
	setViewportMetrics(120, 120, 1.0);
	auto &sheet = StyleSheet::instance();
	sheet.clear();
	sheet.registerSelectorRule(".field", "background",
	                           "radial-gradient(circle, #ffffff 1px, transparent 1.4px) 0 0 / 14px 14px, #000");

	const auto white = pixel::nativeColor(255, 255, 255);
	const auto black = pixel::nativeColor(0, 0, 0);

	auto root = Document::instance().createView();
	root.setTagName("div");
	root.style().width(120); root.style().height(120); root.style().backgroundColor(black);
	auto field = Document::instance().createView();
	field.setTagName("div");
	field.classList().set("field");
	field.style().setProperty("position", "absolute");
	field.style().left(0); field.style().top(0);
	field.style().width(56); field.style().height(42);
	root.appendChild(field);
	Document::instance().mount(root, 120, 120);
	render(root);

	{
		// Stylesheet path: the computed layer native renderers read.
		const Node &node = Tree::instance().node(field.id());
		const RareStyle &r = rstyle(node.computedStyle());
		expectInt(r.bg_radial_gradient, 1, "field radial");
		expectInt(r.bg_radial_gradient_units, kRadialGradientPxStops | kRadialGradientCircle, "field stop units");
		expectInt(r.bg_radial_gradient_from_stop, 100, "field from stop (centi-px)");
		expectInt(r.bg_radial_gradient_stop, 140, "field to stop (centi-px)");
		expectInt(node.computedStyle().has_bg, 1, "field base colour");
		const auto p = StyleValues::backgroundPlacement(node.computedStyle(), field.id(), r.bg_radial_gradient_layer,
		                                                0, 0, 56, 42);
		expectInt(p.width, 14, "field tile width");
		expectInt(p.height, 14, "field tile height");
		expectInt(p.x, 0, "field tile x");
		expectInt(p.y, 0, "field tile y");
		expectInt(p.repeatX, 0, "field repeat-x");
		// Pixels: a crisp 1px-radius dot at the centre of every 14px tile.
		expectPixel(7, 7, white, "dot centre");
		expectPixel(21, 7, white, "next dot across");
		expectPixel(7, 21, white, "next dot down");
		expectPixel(49, 35, white, "last dot");
		expectPixel(9, 7, black, "outside the dot");
		expectPixel(0, 0, black, "tile corner");
		expectPixel(14, 14, black, "between dots");
	}

	// Inline path, a different tile and a position offset (dots at 3+7, 2+7).
	field.classList().set("");
	field.style().setProperty("background",
	                          "radial-gradient(circle, #ffffff 1px, transparent 1.4px) 3px 2px / 14px 14px, #000");
	render(root);
	{
		const Node &node = Tree::instance().node(field.id());
		const auto p = StyleValues::backgroundPlacement(node.computedStyle(), field.id(),
		                                                rstyle(node.computedStyle()).bg_radial_gradient_layer, 0, 0, 56, 42);
		expectInt(p.x, 3, "offset tile x");
		expectInt(p.y, 2, "offset tile y");
		expectPixel(9, 8, white, "offset dot");
		expectPixel(23, 22, white, "offset dot diagonal");
		expectPixel(6, 6, black, "unshifted centre is empty");
		// Repeats left/up of the position too: the tile at x = 3 - 14.
		expectPixel(51, 8, white, "repeat beyond the offset");
	}

	// A chart grid: non-square tile, no base colour, larger dots.
	field.style().setProperty("background",
	                          "radial-gradient(circle, #ffffff 1.3px, transparent 1.8px) 0 0 / 11px 12px");
	render(root);
	{
		const Node &node = Tree::instance().node(field.id());
		const RareStyle &r = rstyle(node.computedStyle());
		expectInt(r.bg_radial_gradient_from_stop, 130, "chart from stop");
		expectInt(r.bg_radial_gradient_stop, 180, "chart to stop");
		const auto p = StyleValues::backgroundPlacement(node.computedStyle(), field.id(), r.bg_radial_gradient_layer,
		                                                0, 0, 56, 42);
		expectInt(p.width, 11, "chart tile width");
		expectInt(p.height, 12, "chart tile height");
		expectPixel(5, 5, white, "chart dot");
		expectPixel(16, 17, white, "chart dot diagonal");
		expectPixel(0, 0, black, "chart tile corner");
	}

	// Percent stops keep the radius-relative model, now with the start stop.
	field.style().setProperty("background", "radial-gradient(ellipse at center, #ff0000 20%, #0000ff)");
	render(root);
	{
		const RareStyle &r = rstyle(Tree::instance().node(field.id()).computedStyle());
		expectInt(r.bg_radial_gradient_units, 0, "percent stop units");
		expectInt(r.bg_radial_gradient_from_stop, 200, "percent from stop");
		expectInt(r.bg_radial_gradient_stop, 1000, "percent to stop");
		expectInt(r.bg_size_list, -1, "no size list without a size");
		// The box is 56px wide, so the radius is 56px and red holds to 11px.
		expectPixel(28, 21, pixel::nativeColor(255, 0, 0), "centre");
		expectPixel(37, 21, pixel::nativeColor(255, 0, 0), "solid inside the start stop");
	}

	if (failures) {
		std::fprintf(stderr, "[css_radial_dot_background] %d failure(s)\n", failures);
		return 1;
	}
	std::puts("PASS: radial-gradient dot fields keep px stops and shorthand placement");
	return 0;
}
