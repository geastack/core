// A <virtual-list> is the containing block of its absolutely placed row slots,
// whatever its authored position: VirtualList (elements) places each slot at
// `top: index * itemHeight` in the list's own content space. Resolved against
// the positioned card around the list instead, a transcript's rows were drawn
// from the card's corner by the passes that resolve containing blocks.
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
static NodeHandle el(const char *tag, int parent, std::initializer_list<std::pair<const char *, const char *>> props)
{
	auto n = Document::instance().createElement(tag);
	if (parent >= 0) Tree::instance().setParent(n.id(), parent);
	for (auto &p : props) n.style().setProperty(p.first, p.second);
	return n;
}
int main()
{
	auto &tree = Tree::instance();
	tree.clear();
	auto root = el("div", -1, {{"width", "400px"}, {"height", "300px"}});
	auto card = el("div", root.id(), {{"position", "relative"}, {"display", "flex"}, {"flex-direction", "column"}, {"padding", "20px 26px"}, {"margin", "10px"}});
	el("div", card.id(), {{"height", "40px"}});
	auto list = el("virtual-list", card.id(), {{"height", "120px"}, {"overflow-y", "scroll"}});
	auto first = el("div", list.id(), {{"position", "absolute"}, {"left", "0px"}, {"right", "0px"}, {"top", "0px"}, {"height", "21px"}});
	auto second = el("div", list.id(), {{"position", "absolute"}, {"left", "0px"}, {"right", "0px"}, {"top", "21px"}, {"height", "21px"}});
	assert(tree.node(list.id()).type == NodeType::VirtualList);
	tree.mount(root.id(), 400, 300);
	tree.computeLayout(root.id(), 400, 300);
	const auto &l = tree.node(list.id()).layout, &a = tree.node(first.id()).layout, &b = tree.node(second.id()).layout;
	std::printf("list %d,%d %dx%d rows %d,%d %dx%d / %d,%d\n", l.x, l.y, l.width, l.height, a.x, a.y, a.width, a.height, b.x, b.y);
	assert(l.x == 36 && l.y == 70 && l.width == 328);
	assert(a.x == l.x && a.y == l.y && a.width == l.width);
	assert(b.x == l.x && b.y == l.y + 21);
	tree.clear();
	return 0;
}
