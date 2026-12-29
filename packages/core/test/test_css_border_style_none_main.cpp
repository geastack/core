// SPDX-License-Identifier: Apache-2.0
// CSS border-style's initial value is none: a border-width with no drawing style
// has a used width of 0, takes no layout space and paints nothing.
#include "native_test_harness.h"
#include "display.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/style.h"
#include "ui/tree_internal.h"
#include <cstdio>

namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::embedded::test;

static bool ok = true;

static void expectEqual(int actual, int expected, const char *label)
{
	if (actual == expected) return;
	std::fprintf(stderr, "[border-style-none] FAIL %s: expected %d, got %d\n", label, expected, actual);
	ok = false;
}

int main()
{
	resetNativeHost(); setNativeDisplaySize(480, 120); setViewportMetrics(480, 120, 1);
	auto &sheet = StyleSheet::instance();
	sheet.clear();
	sheet.registerSelectorRule(".width-only", "border-width", "4px");
	sheet.registerSelectorRule(".width-color", "border", "4px #000000");
	sheet.registerSelectorRule(".solid", "border", "4px solid #000000");
	auto &tree = Tree::instance();
	auto root = Document::instance().createView(); root.setTagName("div");
	root.style().width(480); root.style().height(120); root.style().backgroundColor(0xffff);
	root.style().setProperty("color", "#000000");
	const char *classes[] = {"width-only", "width-color", "solid", "", "", "", "width-only"};
	constexpr int kBoxes = 7;
	int ids[kBoxes];
	for (int i = 0; i < kBoxes; ++i) {
		auto box = Document::instance().createView(); box.setTagName("div"); ids[i] = box.id();
		if (*classes[i]) box.classList().set(classes[i]);
		box.style().setProperty("position", "absolute");
		box.style().left(10 + 65 * i); box.style().top(10); box.style().width(40); box.style().height(40);
		root.appendChild(box);
	}
	auto style = [&](int i) { return NodeHandle(ids[i]).style(); };
	// Width then style, style then width.
	style(3).setProperty("border-width", "4px"); style(3).setProperty("border-style", "solid");
	style(4).setProperty("border-style", "solid"); style(4).setProperty("border-width", "4px");
	// A drawn border removed by border-style: none.
	style(5).setProperty("border", "4px solid #000000"); style(5).setProperty("border-style", "none");
	// A class width drawn by an inline per-side style.
	style(6).setProperty("border-left-style", "solid");
	Document::instance().mount(root, 480, 120);
	auto width = [&](int i) { return tree.node(ids[i]).layout.width; };
	auto height = [&](int i) { return tree.node(ids[i]).layout.height; };
	expectEqual(width(0), 40, "border-width alone takes no space");
	expectEqual(displayPixelAt(12, 30), 0xffff, "border-width alone paints nothing");
	expectEqual(width(1), 40, "border shorthand without a style takes no space");
	expectEqual(displayPixelAt(77, 30), 0xffff, "border shorthand without a style paints nothing");
	expectEqual(width(2), 48, "solid border takes its width");
	expectEqual(displayPixelAt(142, 30), 0, "solid border paints");
	expectEqual(width(3), 48, "width then style draws");
	expectEqual(width(4), 48, "style then width draws");
	expectEqual(width(5), 40, "border-style none removes the border");
	expectEqual(displayPixelAt(337, 30), 0xffff, "border-style none paints nothing");
	expectEqual(width(6), 44, "one styled side takes only its own width");
	expectEqual(height(6), 40, "unstyled sides take no space");
	expectEqual(displayPixelAt(402, 30), 0, "the styled side paints");
	// Restyle live: dropping the inline style returns the class width to unused.
	style(6).removeProperty("border-left-style");
	style(0).setProperty("border-style", "dashed");
	Document::instance().refresh(root, 480, 120);
	expectEqual(width(6), 40, "removing the side style frees the space");
	expectEqual(width(0), 48, "adding a style to a class width uses it");
	style(0).setProperty("border-style", "hidden");
	Document::instance().refresh(root, 480, 120);
	expectEqual(width(0), 40, "border-style hidden takes no space");
	if (ok) std::puts("[border-style-none] ALL PASS");
	return ok ? 0 : 1;
}
