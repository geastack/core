// A knob's value under its dial: a column flex that centres its items, and a `white-space: nowrap` value box with
// `min-width: 0`. A centred item is fit-content wide, and a nowrap text's min-content is its whole line, so the box
// is at least as wide as its text and overflows the column visibly. It was laid out narrower than its text -- down
// to 12px -- and the value drew cut ("+3.3") or not at all.
#include "native_test_harness.h"

#include "ui/document.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/style.h"
#include "ui/tree_internal.h"

#include <cstdio>
#include <string>
#include <vector>

namespace gea::framework::app::generated {
void drainMicrotasks() {}
}  // namespace gea::framework::app::generated

namespace gea::framework::graphics::generated {
void ensureLinked() {}
}  // namespace gea::framework::graphics::generated

namespace {

using namespace gea::embedded::ui;

constexpr int kW = 600;
constexpr int kH = 400;

void css(const NodeHandle &node, const char *property, const char *value) { node.style().setProperty(property, value); }

NodeHandle view() { return Document::instance().createView(); }

bool run(const char *value, const char *columnWidth, int outer, bool update)
{
	using namespace gea::embedded::test;

	resetNativeHost();
	StyleSheet::instance().clear();
	setNativeDisplaySize(kW, kH);
	Document::setPreferredMountSize(kW, kH);
	setViewportMetrics(kW, kH, 1.0);

	auto root = view();
	css(root, "width", "271px");
	if (outer == 0) {
		css(root, "display", "flex");
		css(root, "flex-direction", "row");
	} else if (outer == 1) {
		css(root, "display", "flex");
		css(root, "align-items", "center");
		css(root, "justify-content", "space-between");
		css(root, "gap", "10px");
	} else {
		css(root, "display", "grid");
		css(root, "grid-template-columns", "repeat(3, 1fr)");
		css(root, "gap", "6px");
	}
	auto cell = view();
	if (outer != 2) css(cell, "width", columnWidth);
	css(cell, "padding", "2px 0px");
	css(cell, "gap", "2px");
	css(cell, "min-width", "0px");
	css(cell, "display", "flex");
	css(cell, "flex-direction", "column");
	css(cell, "align-items", "center");
	root.appendChild(cell);
	auto stack = view();
	css(stack, "display", "flex");
	css(stack, "flex-direction", "column");
	css(stack, "align-items", "center");
	css(stack, "gap", "2px");
	cell.appendChild(stack);
	auto dial = view();
	css(dial, "width", "34px");
	css(dial, "height", "34px");
	stack.appendChild(dial);
	auto box = view();
	css(box, "min-width", "0px");
	css(box, "text-align", "center");
	css(box, "padding", "1px 0px");
	css(box, "font-size", "10px");
	css(box, "font-weight", "600");
	css(box, "line-height", "1.3");
	css(box, "letter-spacing", "-0.02em");
	css(box, "white-space", "nowrap");
	auto leaf = Document::instance().createText(update ? "0" : value);
	box.appendChild(leaf);
	stack.appendChild(box);

	Tree &tree = Tree::instance();
	auto main = Document::instance().createElement("main");
	auto win = Document::instance().createElement("window");
	win.appendChild(root);
	main.appendChild(win);
	Document::instance().mount(main, kW, kH);
	win.style().width(kW);
	win.style().height(kH);
	tree.computeLayout(win.id(), kW, kH);
	tree.refresh(main.id(), kW, kH);
	tree.computeLayout(main.id(), kW, kH);
	if (outer == 1) {
		auto matrix = view();
		css(matrix, "flex", "1");
		css(matrix, "height", "20px");
		root.appendChild(matrix);
	}
	if (update) leaf.setText(value);
	for (int i = 0; i < 2; ++i) {
		tree.refresh(main.id(), kW, kH);
		if (tree.takeDetachedRootChanges() & Tree::kDetachedLayout) {
			if (!tree.relayoutDetachedRoot(win.id())) tree.computeLayout(win.id(), kW, kH);
		}
		tree.computeLayout(main.id(), kW, kH);
		std::vector<int> changed, relaid;
		(void)tree.takeDetachedSyncNodes(changed, relaid);
	}

	const Node &b = tree.node(box.id());
	const Node &t = tree.node(leaf.id());
	const int full = TextRenderer::maxContentWidth(t);
	if (b.layout.width < full || t.layout.width != full || t.layout.x < b.layout.x) {
		std::fprintf(stderr, "[column-center-nowrap] \"%s\" outer %d %s column%s: box %d wide at %d, text %d at %d, its line %d\n",
		             value, outer, columnWidth, update ? " (updated)" : "", b.layout.width, b.layout.x, t.layout.width,
		             t.layout.x, full);
		return false;
	}
	return true;
}

}  // namespace

int main()
{
	bool ok = true;
	for (const char *value : {"+3.30 V", "0.00 V", "50%", "500 \xc2\xb5s/div"})
		for (const char *width : {"52px", "60px", "20px"})
			for (int outer : {0, 1, 2})
				for (bool update : {false, true}) ok = run(value, width, outer, update) && ok;
	if (!ok) return 1;
	std::printf("[column-center-nowrap] ok\n");
	return 0;
}
