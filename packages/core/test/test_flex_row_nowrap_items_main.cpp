// A note row's second line: speaker names that never wrap, then the open to-dos and tags, in a flex row that clips
// what runs past its end. A `white-space: nowrap` item's automatic minimum is its whole text, so a name keeps its
// full width and the row's overflow is clipped at its edge -- a name shrunk below its text drew cut mid-letter.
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

NodeHandle text(const NodeHandle &parent, const char *content, bool nowrap, bool wrapped)
{
	NodeHandle leaf = Document::instance().createText(content);
	NodeHandle node = leaf;
	if (wrapped) {
		node = view();
		node.appendChild(leaf);
	}
	css(node, "font-size", "10px");
	css(node, "letter-spacing", "1px");
	if (nowrap) css(node, "white-space", "nowrap");
	parent.appendChild(node);
	return node;
}

bool run(bool wrapped, bool afterMount)
{
	using namespace gea::embedded::test;

	resetNativeHost();
	StyleSheet::instance().clear();
	setNativeDisplaySize(kW, kH);
	Document::setPreferredMountSize(kW, kH);
	setViewportMetrics(kW, kH, 1.0);

	auto root = view();
	css(root, "width", "420px");
	css(root, "display", "flex");
	css(root, "flex-direction", "row");
	auto when = view();
	css(when, "width", "120px");
	root.appendChild(when);
	auto body = view();
	css(body, "flex", "1");
	css(body, "min-width", "0px");
	css(body, "display", "flex");
	css(body, "flex-direction", "column");
	css(body, "gap", "7px");
	root.appendChild(body);

	std::vector<NodeHandle> names;
	auto fill = [&]() {
		auto meta = view();
		css(meta, "display", "flex");
		css(meta, "flex-direction", "row");
		css(meta, "align-items", "center");
		css(meta, "gap", "10px");
		css(meta, "overflow", "hidden");
		names.push_back(text(meta, "Woodbury from", true, wrapped));
		names.push_back(text(meta, "Joao from Tone", true, wrapped));
		names.push_back(text(meta, "Armagan", true, wrapped));
		text(meta, "\xc2\xb7 7 OPEN \xc2\xb7 #audio-hardware #guitars", false, wrapped);
		body.appendChild(meta);
	};
	if (!afterMount) fill();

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
	if (afterMount) {
		fill();
		frame();
	}

	bool ok = true;
	for (const NodeHandle &name : names) {
		const Node &n = tree.node(name.id());
		const Node &leaf = n.type == NodeType::Text ? n : tree.node(n.first_child);
		const int full = TextRenderer::maxContentWidth(leaf);
		if (n.layout.width < full) {
			std::fprintf(stderr, "[nowrap-items] %s%s: \"%s\" is %d wide, its text %d\n", wrapped ? "wrapped" : "bare",
			             afterMount ? ", after mount" : "", leaf.text.c_str(), n.layout.width, full);
			ok = false;
		}
	}
	return ok;
}

}  // namespace

int main()
{
	bool ok = true;
	for (bool wrapped : {false, true})
		for (bool afterMount : {false, true}) ok = run(wrapped, afterMount) && ok;
	if (!ok) return 1;
	std::printf("[nowrap-items] ok\n");
	return 0;
}
