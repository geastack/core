// A flex row holding a fixed-width mark and a `flex: 1` body of wrapping text -- a bullet beside its line -- inside
// a padded answer box in a scrolling chat column, in a `<window>`. The body takes what the mark leaves. Floored at
// its text's box as laid against the whole row, it came out as wide as the row, started after the mark, and its
// text ran past the box's right edge by the mark's width.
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

struct Box {
	int x, y, w, h;
};

Box boxOf(const NodeHandle &node)
{
	const Node &n = Tree::instance().node(node.id());
	return {n.layout.x, n.layout.y, n.layout.width, n.layout.height};
}

void css(const NodeHandle &node, const char *property, const char *value) { node.style().setProperty(property, value); }

NodeHandle view() { return Document::instance().createView(); }

NodeHandle textIn(const NodeHandle &parent, const std::string &text)
{
	auto span = view();
	css(span, "font-size", "14px");
	css(span, "line-height", "22px");
	if (!text.empty()) span.appendChild(Document::instance().createText(text.c_str()));
	parent.appendChild(span);
	return span;
}

struct Row {
	NodeHandle row, mark, body;
};

Row takeaway(const NodeHandle &parent, bool staticRule, bool bareText, const char *mark, const std::string &text)
{
	Row r;
	r.row = view();
	css(r.row, "display", "flex");
	css(r.row, "flex-direction", "row");
	if (bareText) {
		// The mark too: a text node carrying its own width.
		r.mark = Document::instance().createText(mark);
		css(r.mark, "font-size", "14px");
		css(r.mark, "line-height", "22px");
		r.row.appendChild(r.mark);
	} else {
		r.mark = textIn(r.row, mark);
	}
	css(r.mark, "width", "18px");
	r.body = view();
	// The stylesheet compiler emits `.fill { flex: 1 }` as a static flex rule: grow 1, no basis.
	if (staticRule) Tree::instance().setClassName(r.body.id(), "fill");
	else css(r.body, "flex", "1");
	css(r.body, "display", "flex");
	css(r.body, "flex-direction", "column");
	css(r.body, "gap", "2px");
	// A `<span>` holding only text is a styled text node, laid straight in the body.
	if (bareText) {
		auto leaf = Document::instance().createText(text.c_str());
		css(leaf, "font-size", "14px");
		css(leaf, "line-height", "22px");
		r.body.appendChild(leaf);
	} else {
		textIn(r.body, text);
	}
	r.row.appendChild(r.body);
	parent.appendChild(r.row);
	return r;
}

bool check(const Row &r, const std::string &what)
{
	const Box row = boxOf(r.row), mark = boxOf(r.mark), body = boxOf(r.body);
	if (mark.w != 18 || body.x != row.x + 18 || body.x + body.w != row.x + row.w) {
		std::fprintf(stderr, "[flex-fill] %s: row x=%d w=%d, mark w=%d, body x=%d w=%d (ends %d, row ends %d)\n",
		             what.c_str(), row.x, row.w, mark.w, body.x, body.w, body.x + body.w, row.x + row.w);
		return false;
	}
	return true;
}

bool run(bool staticRule, bool afterMount, bool bareText)
{
	using namespace gea::embedded::test;

	resetNativeHost();
	StyleSheet::instance().clear();
	setNativeDisplaySize(kW, kH);
	Document::setPreferredMountSize(kW, kH);
	setViewportMetrics(kW, kH, 1.0);
	StyleSheet::instance().registerStaticFlexRule(StaticStyleSelectorKind::Class, "fill", 1, {StaticStyleLengthUnit::Raw, 0}, false);

	auto root = view();
	css(root, "width", "421px");
	css(root, "height", "380px");
	css(root, "display", "flex");
	css(root, "flex-direction", "column");

	auto messages = view();
	css(messages, "flex", "1 1 0px");
	css(messages, "min-height", "0px");
	css(messages, "overflow-y", "scroll");
	css(messages, "display", "flex");
	css(messages, "flex-direction", "column");
	css(messages, "gap", "14px");
	root.appendChild(messages);

	const std::string longText = "You have talked with a couple of different investors, but the excerpts do not name them. "
	                             "Some were not interested, while others were discussing it with their partners.";
	std::vector<Row> rows;
	auto answer = view();
	auto fill = [&]() {
		css(answer, "max-width", "100%");
		css(answer, "box-sizing", "border-box");
		css(answer, "padding", "12px 14px");
		css(answer, "display", "flex");
		css(answer, "flex-direction", "column");
		css(answer, "gap", "8px");
		rows.push_back(takeaway(answer, staticRule, bareText, "", longText));
		rows.push_back(takeaway(answer, staticRule, bareText, "\xe2\x80\xba", longText));
		rows.push_back(takeaway(answer, staticRule, bareText, "\xe2\x80\xba", "short"));
		messages.appendChild(answer);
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
	// The macOS host's per-frame sequence for a `<window>`.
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

	const std::string how = std::string(staticRule ? "static rule" : "inline flex") + (afterMount ? ", after mount" : ", before mount") +
	                        (bareText ? ", bare text" : "");
	bool ok = check(rows[0], how + ": paragraph");
	ok = check(rows[1], how + ": bullet") && ok;
	ok = check(rows[2], how + ": short bullet") && ok;
	return ok;
}

}  // namespace

int main()
{
	bool ok = true;
	for (bool staticRule : {false, true})
		for (bool afterMount : {false, true})
			for (bool bareText : {false, true}) ok = run(staticRule, afterMount, bareText) && ok;
	if (!ok) return 1;
	std::printf("[flex-fill] ok\n");
	return 0;
}
