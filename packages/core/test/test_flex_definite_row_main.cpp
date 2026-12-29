// A flex row stretched across a definite width keeps that width while it
// measures, so `flex: 1` items start from a zero basis, take their final widths
// and their auto heights are laid out at those widths. The dashboard's note page
// put two `flex: 1` columns in such a row: the left one was sized from its
// content (824px instead of 549px), its height measured at the full row width,
// and the page's scroll range ended in the middle of its last panel.
#include "ui/document.h"
#include "ui/node_model.h"
#include "ui/style.h"
#include "ui/tree_internal.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <utility>
namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
static NodeHandle el(int parent, std::initializer_list<std::pair<const char *, const char *>> props)
{
	auto n = Document::instance().createElement("div");
	if (parent >= 0) Tree::instance().setParent(n.id(), parent);
	for (auto &p : props) n.style().setProperty(p.first, p.second);
	return n;
}
int main()
{
	auto &tree = Tree::instance();
	tree.clear();
	auto root = el(-1, {{"display", "flex"}, {"flex-direction", "column"}, {"width", "1180px"}, {"height", "800px"}});
	auto body = el(root.id(), {{"flex", "1"}, {"min-height", "0px"}, {"display", "flex"}, {"flex-direction", "row"}, {"padding", "0px 32px 28px 32px"}});
	auto pane = el(body.id(), {{"flex", "1"}, {"min-height", "0px"}, {"min-width", "0px"}, {"display", "flex"}, {"flex-direction", "column"}});
	el(pane.id(), {{"height", "247px"}, {"flex-shrink", "0"}});
	// A plain block that scrolls: its children fill its width.
	auto scroll = el(pane.id(), {{"flex", "1"}, {"min-height", "0px"}, {"min-width", "0px"}, {"overflow-y", "scroll"}});
	auto noteBody = el(scroll.id(), {{"padding", "22px 0px 80px 0px"}, {"display", "flex"}, {"flex-direction", "column"}, {"gap", "18px"}});
	auto cols = el(noteBody.id(), {{"display", "flex"}, {"flex-direction", "row"}, {"align-items", "flex-start"}, {"gap", "18px"}});
	auto left = el(cols.id(), {{"flex", "1"}, {"min-width", "0px"}, {"display", "flex"}, {"flex-direction", "column"}, {"gap", "18px"}});
	auto right = el(cols.id(), {{"flex", "1"}, {"min-width", "0px"}, {"display", "flex"}, {"flex-direction", "column"}});
	// Panels whose height depends on their width, as wrapped text does: 20
	// boxes of 100x50 in a wrapping row. Wider content in the left column too.
	int panels[3];
	for (int p = 0; p < 3; p++) {
		auto panel = el(left.id(), {{"padding", "18px 26px 28px 26px"}, {"display", "flex"}, {"flex-direction", "column"}});
		panels[p] = panel.id();
		auto wrap = el(panel.id(), {{"display", "flex"}, {"flex-direction", "row"}, {"flex-wrap", "wrap"}});
		for (int b = 0; b < 20; b++) el(wrap.id(), {{"width", "100px"}, {"height", "50px"}, {"flex-shrink", "0"}});
	}
	el(right.id(), {{"width", "300px"}, {"height", "100px"}});
	tree.mount(root.id(), 1180, 800);
	tree.computeLayout(root.id(), 1180, 800);

	const auto &l = tree.node(left.id()).layout, &r = tree.node(right.id()).layout, &c = tree.node(cols.id()).layout;
	std::printf("columns %d/%d, row %dx%d\n", l.width, r.width, c.width, c.height);
	// Zero bases share the 1098px between the gap equally.
	assert(c.width == 1116);
	assert(l.width == 549 && r.width == 549);
	// At 497px of content width each panel wraps four boxes a row: five rows.
	for (int p : panels) assert(tree.node(p).layout.height == 296);
	const auto &last = tree.node(panels[2]).layout;
	assert(l.height == last.y + last.height - l.y);
	// The row, the body and the scroll range all hold the column.
	assert(c.height == l.height);
	assert(tree.node(noteBody.id()).layout.height == 22 + l.height + 80);
	assert(tree.node(scroll.id()).layout.scroll_content_height == tree.node(noteBody.id()).layout.height);
	tree.clear();
	return 0;
}
