// Text without a font size anywhere above it is drawn at 16 px. It must be laid
// out at that size as well: a box measured for the smallest font of the family
// wraps the text and lets the lines overlap.
#include "native_test_harness.h"

#include "display.h"
#include "graphics/font.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/style.h"

#include <cstdio>

namespace gea::framework::app::generated {
void drainMicrotasks() {}
}  // namespace gea::framework::app::generated

namespace gea::framework::graphics::generated {
void ensureLinked() {}

// Two sizes of one family, as the asset generator makes them.
const RasterizedFontData *lookupFontForFamily(int, int size)
{
	static const std::uint8_t atlas[16] = {};
	static const Glyph smallGlyphs[] = {{32, 0, 0, 0, 0, 4, 0, 0}, {88, 0, 0, 4, 4, 4, 0, 4}};
	static const Glyph largeGlyphs[] = {{32, 0, 0, 0, 0, 9, 0, 0}, {88, 0, 0, 4, 4, 9, 0, 4}};
	static const RasterizedFontData small{9301, 8, 10, 8, -2, 2, smallGlyphs, 4, 4, atlas};
	static const RasterizedFontData large{9301, 16, 20, 16, -4, 2, largeGlyphs, 4, 4, atlas};
	return size < 16 ? &small : &large;
}
}  // namespace gea::framework::graphics::generated

using namespace gea::embedded::ui;

int main()
{
	using namespace gea::embedded::test;

	resetNativeHost();
	setNativeDisplaySize(320, 200);
	setViewportMetrics(320, 200, 1.0);

	auto root = Document::instance().createView();
	root.style().width(320);
	root.style().height(200);
	root.style().display(kDisplayFlex);
	root.style().set(Property::FlexDirection, 1);  // column
	root.style().set(Property::AlignItems, 1);     // center
	auto unsized = Document::instance().createText("XXX XXX XXXX");
	auto sized = Document::instance().createText("XXX XXX XXXX");
	for (auto *text : {&unsized, &sized}) {
		text->style().set(Property::FontId, 9301);
		root.appendChild(*text);
	}
	sized.style().set(Property::FontSize, 16);
	Document::instance().mount(root, 320, 200);

	const auto &a = Tree::instance().node(unsized.id()).layout;
	const auto &b = Tree::instance().node(sized.id()).layout;
	const bool ok = a.width == 12 * 9 && a.height == 20 && a.width == b.width && a.height == b.height;
	std::printf("unsized text: %s (%dx%d, at 16 px %dx%d)\n", ok ? "PASS" : "FAIL", a.width, a.height, b.width, b.height);
	return ok ? 0 : 1;
}
