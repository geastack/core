// A knob cell: a centred column holding the dial and its min/max labels, then the value under them. A value that
// changes width rejects the scoped relayout of its box, and then of the column (both are content-sized and centred,
// so their new width must reach their parent), and refresh falls back to a full pass. The rejected attempt left the
// column's subtree in parent-relative positions, which the full pass converted from absolute a second time: the
// min/max labels were drawn at the column's origin, over the dial, until the next full layout put them back.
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

NodeHandle column(const NodeHandle &parent)
{
	auto node = view();
	css(node, "display", "flex");
	css(node, "flex-direction", "column");
	css(node, "align-items", "center");
	parent.appendChild(node);
	return node;
}

}  // namespace

int main()
{
	using namespace gea::embedded::test;

	resetNativeHost();
	StyleSheet::instance().clear();
	setNativeDisplaySize(kW, kH);
	Document::setPreferredMountSize(kW, kH);
	setViewportMetrics(kW, kH, 1.0);

	auto root = view();
	css(root, "display", "flex");
	css(root, "flex-direction", "row");
	css(root, "align-items", "flex-start");
	css(root, "padding", "40px 0px 0px 40px");
	auto cell = column(root);
	css(cell, "gap", "2px");
	auto title = view();
	title.appendChild(Document::instance().createText("Time"));
	cell.appendChild(title);
	auto stack = column(cell);
	css(stack, "gap", "2px");
	auto dialCol = column(stack);
	auto dial = view();
	css(dial, "width", "52px");
	css(dial, "height", "52px");
	dialCol.appendChild(dial);
	auto minmax = view();
	css(minmax, "width", "48px");
	css(minmax, "display", "flex");
	css(minmax, "justify-content", "space-between");
	css(minmax, "margin-top", "-5px");
	std::vector<NodeHandle> labels;
	for (const char *label : {"100n", "1s"}) {
		auto text = Document::instance().createText(label);
		minmax.appendChild(text);
		labels.push_back(text);
	}
	dialCol.appendChild(minmax);
	auto value = view();
	css(value, "white-space", "nowrap");
	auto valueText = Document::instance().createText("1 s");
	value.appendChild(valueText);
	stack.appendChild(value);

	Tree &tree = Tree::instance();
	auto main = Document::instance().createElement("main");
	auto win = Document::instance().createElement("window");
	win.appendChild(root);
	main.appendChild(win);
	Document::instance().mount(main, kW, kH);
	win.style().width(kW);
	win.style().height(kH);
	tree.computeLayout(win.id(), kW, kH);
	auto frame = [&]() {
		tree.refresh(main.id(), kW, kH);
		if (tree.takeDetachedRootChanges() & Tree::kDetachedLayout) {
			if (!tree.relayoutDetachedRoot(win.id())) tree.computeLayout(win.id(), kW, kH);
		}
		tree.computeLayout(main.id(), kW, kH);
		std::vector<int> changed, relaid;
		(void)tree.takeDetachedSyncNodes(changed, relaid);
	};
	frame();

	// The column's labels, where the last full layout placed them (absolute).
	struct Box { int x, y; };
	std::vector<Box> before;
	for (const NodeHandle &label : labels) before.push_back({tree.node(label.id()).layout.x, tree.node(label.id()).layout.y});
	const Box rowBefore{tree.node(minmax.id()).layout.x, tree.node(minmax.id()).layout.y};

	// A much wider value: the column must grow, so a scoped relayout of the column is rejected.
	valueText.setText("100.00 ms/div per step");
	LayoutEngine &engine = LayoutEngine::instance();
	const bool laid = engine.layoutNodeScoped(stack.id(), main.id());

	bool ok = true;
	if (laid) {
		std::fprintf(stderr, "[scoped-reject-coords] the column's scoped relayout was accepted; it must be rejected\n");
		ok = false;
	}
	// Rejected, the subtree must still be in the tree's absolute space (its horizontal placement may be the one the
	// attempt computed for the wider column; the full pass redoes it): the fallback full pass begins by turning every
	// box from absolute into parent-relative, and a box left relative here was converted twice.
	const Node &row = tree.node(minmax.id());
	if (row.layout.y != rowBefore.y) {
		std::fprintf(stderr, "[scoped-reject-coords] label row at (%d,%d) after the rejected attempt, was (%d,%d)\n",
		             row.layout.x, row.layout.y, rowBefore.x, rowBefore.y);
		ok = false;
	}
	for (std::size_t k = 0; k < labels.size(); ++k) {
		const Node &l = tree.node(labels[k].id());
		if (l.layout.y != before[k].y) {
			std::fprintf(stderr, "[scoped-reject-coords] label \"%s\" at (%d,%d) after the rejected attempt, was (%d,%d)\n",
			             l.text.c_str(), l.layout.x, l.layout.y, before[k].x, before[k].y);
			ok = false;
		}
	}
	// And the frame that follows places them under the dial, inside their row.
	frame();
	const Node &d = tree.node(dial.id());
	const Node &row2 = tree.node(minmax.id());
	for (const NodeHandle &label : labels) {
		const Node &l = tree.node(label.id());
		if (l.layout.y != row2.layout.y || row2.layout.y < d.layout.y + d.layout.height - 10) {
			std::fprintf(stderr, "[scoped-reject-coords] after the frame: label \"%s\" at y %d, row at y %d, dial %d..%d\n",
			             l.text.c_str(), l.layout.y, row2.layout.y, d.layout.y, d.layout.y + d.layout.height);
			ok = false;
		}
	}
	if (!ok) return 1;
	std::printf("[scoped-reject-coords] ok\n");
	return 0;
}
