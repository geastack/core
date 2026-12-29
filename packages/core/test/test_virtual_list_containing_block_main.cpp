// A <virtual-list> is the containing block of its absolutely placed row slots,
// whatever its authored position: the recycler places each slot at
// `top: index * itemHeight` in the list's own content space. Resolved against
// the positioned card around the list instead, a transcript's rows were drawn
// from the card's corner by the passes that resolve containing blocks.
#include "ui/document.h"
#include "ui/internal.h"
#include "native_test_harness.h"
#include "ui/node_model.h"
#include "ui/style.h"
#include "ui/tree_internal.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
#include <utility>
#include <vector>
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
	using namespace gea::embedded::test;
	setNativeDisplaySize(400, 300);
	list.style().setProperty("position", "relative");
	list.style().setProperty("background", "#414141");
	list.setAttribute("content-height", "600");
	second.style().setProperty("background", "#ffffff");
	second.style().setProperty("top", "132px");
	auto label = Document::instance().createText("00000");
	label.style().setProperty("position", "absolute");
	label.style().setProperty("top", "6px");
	label.style().setProperty("left", "6px");
	label.style().setProperty("width", "100px");
	label.style().setProperty("height", "20px");
	label.style().setProperty("white-space", "nowrap");
	root.appendChild(label);
	tree.refresh(root.id(), 400, 300);
	const auto background = displayPixelAt(l.x + 5, l.y + 60);
	tree.setScrollTop(list.id(), 8);
	tree.refresh(root.id(), 400, 300);
	const auto serial = DisplayList::instance().recordSerial();
	auto labelPixels = [] {
		std::vector<gea::framework::graphics::pixel::native_t> result;
		for (int y = 0; y < 30; ++y)
			for (int x = 0; x < 110; ++x) result.push_back(displayPixelAt(x, y));
		return result;
	};
	const auto before = labelPixels();
	label.setText("00001");
	tree.setScrollTop(list.id(), 32);
	tree.refresh(root.id(), 400, 300);
	assert(DisplayList::instance().recordSerial() == serial);
	assert(displayPixelAt(l.x + 5, l.y + 110) != background);
	const auto pixels = labelPixels();
	assert(pixels != before);
	tree.setScrollTop(list.id(), 33);
	tree.refresh(root.id(), 400, 300);
	assert(DisplayList::instance().recordSerial() == serial);
	// Rebinding a slot must invalidate coverage before another translation.
	second.style().setProperty("top", "184px");
	tree.setScrollTop(list.id(), 48);
	tree.refresh(root.id(), 400, 300);
	assert(displayPixelAt(l.x + 5, l.y + 100) == background);
	assert(labelPixels() == pixels);
	tree.setScrollTop(list.id(), 80);
	tree.refresh(root.id(), 400, 300);
	assert(displayPixelAt(l.x + 5, l.y + 110) != background);
	tree.clear();
	// Blitting a transparent list must not drag its parent's curved corners
	// into the middle of the viewport.
	auto panel = el("div", -1, {{"width","400px"},{"height","300px"},{"background","#555555"},{"border-radius","60px"}});
	auto rows = el("virtual-list", panel.id(), {{"position","absolute"},{"top","100px"},{"left","0px"},
	                                           {"width","400px"},{"height","200px"},{"overflow-y","scroll"}});
	rows.setAttribute("content-height","900");
	tree.mount(panel.id(), 400, 300);
	tree.refresh(panel.id(), 400, 300);
	const auto center = displayPixelAt(200, 200);
	assert(center != displayPixelAt(1, 298));
	tree.setScrollTop(rows.id(), 80);
	tree.refresh(panel.id(), 400, 300);
	for (int x : {1, 398}) {
		assert(displayPixelAt(x, 218) == center);
		assert(displayPixelAt(x, 298) != center);
	}
	tree.clear();
	auto fixed = el("virtual-list", -1, {{"width","400px"},{"height","300px"},{"overflow","scroll"}});
	fixed.setAttribute("itemHeight", "40");
	fixed.setAttribute("item-count", "5000");
	int builds = 0, releases = 0;
	fixed.setVirtualRows([&](int) {
		++builds;
		return el("div", -1, {{"height","13px"}}).id();
	}, [&](int) { ++releases; });
	tree.mount(fixed.id(), 400, 300);
	tree.computeLayout(fixed.id(), 400, 300);
	assert(builds == 16);
	assert(tree.node(fixed.id()).layout.scroll_content_height == 200000);
	assert(tree.node(fixed.firstChildHandle().id()).layout.height == 40);
	tree.setScrollTop(fixed.id(), 5);
	assert(builds == 16);
	tree.setScrollTop(fixed.id(), 80);
	assert(builds == 17 && releases == 1);
	fixed.setAttribute("slotCount", "10");
	assert(fixed.elementChildren().size() == 10);
	fixed.setAttribute("itemHeight", "10");
	tree.computeLayout(fixed.id(), 400, 300);
	assert(fixed.elementChildren().size() >= 30);
	assert(tree.node(fixed.id()).layout.scroll_content_height == 50000);
	fixed.setAttribute("item-count", "0");
	assert(fixed.elementChildren().empty());
	tree.clear();

	auto small = el("virtual-list", -1, {{"width","400px"},{"height","300px"},{"overflow","scroll"}});
	small.setAttribute("slotCount", "4");
	small.setAttribute("item-count", "1000");
	small.setVirtualRows([](int) { return el("div", -1, {{"height","10px"}}).id(); }, [](int) {});
	tree.mount(small.id(), 400, 300);
	tree.computeLayout(small.id(), 400, 300);
	assert(small.elementChildren().size() >= 30 && small.elementChildren().size() < 40);
	assert(tree.node(small.id()).layout.scroll_content_height == 10000);
	tree.clear();
	return 0;
}
