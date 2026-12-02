// A dropdown menu opened under a button paints over what follows the button,
// as on the web: the absolutely positioned menu (z-index 20) inside a raised
// button row (z-index 5) inside a raised head (z-index 5) covers the waveform
// after the row and the scrolling body after the head.
#include "native_test_harness.h"

#include "ui/document.h"
#include "ui/node.h"
#include "ui/style.h"
#include "ui/tree_internal.h"

#include <cstdio>

namespace gea::framework::app::generated {
void drainMicrotasks() {}
}  // namespace gea::framework::app::generated

namespace gea::framework::graphics::generated {
void ensureLinked() {}
}  // namespace gea::framework::graphics::generated

namespace {
using namespace gea::embedded::ui;

void rule(const char *cls, std::initializer_list<std::pair<const char *, const char *>> props)
{
	for (auto [k, v] : props) StyleSheet::instance().registerRule(cls, k, v);
}

bool expectWhite(int x, int y, const char *where)
{
	const auto px = gea::embedded::test::displayPixelAt(x, y);
	if (px == 0xffff) return true;
	std::fprintf(stderr, "[test_dropdown_over_siblings] %s: pixel (%d,%d) is 0x%04x, not the menu's white\n", where, x, y, (unsigned)px);
	return false;
}
}  // namespace

int main()
{
	using namespace gea::embedded::test;

	resetNativeHost();
	setNativeDisplaySize(120, 120);
	StyleSheet::instance().clear();
	rule("root", {{"width", "120px"}, {"height", "120px"}, {"display", "flex"}, {"flex-direction", "column"}});
	rule("head", {{"position", "relative"}, {"z-index", "5"}, {"display", "flex"}, {"flex-direction", "column"}});
	rule("buttons", {{"position", "relative"}, {"z-index", "5"}, {"display", "flex"}, {"flex-direction", "row"}, {"height", "20px"}});
	rule("export", {{"position", "relative"}, {"width", "40px"}, {"height", "20px"}});
	rule("menu", {{"position", "absolute"}, {"top", "20px"}, {"left", "0px"}, {"width", "60px"}, {"height", "70px"}, {"background-color", "#ffffff"}, {"z-index", "20"}});
	rule("wave", {{"height", "30px"}, {"background-color", "#ff0000"}});
	rule("scroll", {{"flex", "1"}, {"min-height", "0px"}, {"overflow-y", "scroll"}});
	rule("card", {{"position", "relative"}, {"height", "200px"}, {"background-color", "#0000ff"}});

	auto &doc = Document::instance();
	auto root = doc.createView(), head = doc.createView(), buttons = doc.createView(), exp = doc.createView(),
	     wave = doc.createView(), scroll = doc.createView(), card = doc.createView();
	root.classList().set("root");
	head.classList().set("head");
	buttons.classList().set("buttons");
	exp.classList().set("export");
	wave.classList().set("wave");
	scroll.classList().set("scroll");
	card.classList().set("card");
	root.appendChild(head);
	head.appendChild(buttons);
	buttons.appendChild(exp);
	head.appendChild(wave);
	root.appendChild(scroll);
	scroll.appendChild(card);
	doc.mount(root, 120, 120);
	refresh();

	// The menu opens after the page is up, as a click adds it.
	auto menu = doc.createView();
	menu.classList().set("menu");
	exp.appendChild(menu);
	refresh();

	bool ok = true;
	ok &= expectWhite(10, 30, "over the waveform");
	ok &= expectWhite(10, 70, "over the scrolling card");
	if (!ok) dumpTree("test_dropdown_over_siblings");
	return ok ? 0 : 1;
}
