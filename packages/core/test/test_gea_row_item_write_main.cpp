// A write to a field of a list item, on the native target.
//
// The fixture draws one array seven times: rows of plain elements, and rows
// drawn by a child component that is given fields of the item (a function
// component with one field, one with two fields, one that reads its props
// object, a class component) or the whole item, each list in a component of
// its own, and one more list in the root component. A list owned together
// with other bindings can be brought up to date by them, which hides a list
// that would not follow the write by itself.
//
// Every list must read as the array does: after the write the entry makes
// before the first frame, and after a second write made from a press once
// frames were drawn.

#include "native_test_harness.h"

#include "display.h"
#include "ui/document.h"
#include "ui/tree_internal.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>

extern void __gea_top_level();

namespace {

void fail_on_alarm(int /*signal*/)
{
	std::fputs("[test_gea_row_item_write_main] timed out\n", stderr);
	std::_Exit(124);
}

struct ListShape {
	const char *className;
	const char *afterEntry;
	const char *afterPress;
};

const ListShape shapes[] = {
	{"root", "GammafirstBetasecond", "DeltafirstBetathird"},
	{"plain", "GammafirstBetasecond", "DeltafirstBetathird"},
	{"label", "GammaBeta", "DeltaBeta"},
	{"two", "GammafirstBetasecond", "DeltafirstBetathird"},
	{"tag", "GammaBeta", "DeltaBeta"},
	{"badge", "GammafirstBetasecond", "DeltafirstBetathird"},
	{"whole", "GammafirstBetasecond", "DeltafirstBetathird"},
};

// Every list reads as the array does.
bool listsRead(const char *when, bool pressed)
{
	using namespace gea::embedded::test;
	bool ok = true;
	for (const ListShape &shape : shapes) {
		const char *expected = pressed ? shape.afterPress : shape.afterEntry;
		const std::vector<int> lists = nodesWithClass(shape.className);
		if (lists.size() != 1) {
			std::fprintf(stderr, "[test_gea_row_item_write_main] %s: expected one '%s' list, found %zu\n",
			             when, shape.className, lists.size());
			ok = false;
			continue;
		}
		const std::string text = textContent(lists[0]);
		std::printf("[test_gea_row_item_write_main] %s: %s: %s\n", when, shape.className, text.c_str());
		if (text != expected) {
			std::fprintf(stderr, "[test_gea_row_item_write_main] %s: the '%s' list reads '%s', expected '%s'\n",
			             when, shape.className, text.c_str(), expected);
			ok = false;
		}
	}
	if (!ok) dumpTree("test_gea_row_item_write_main");
	return ok;
}

}  // namespace

int main()
{
	using namespace gea::embedded::test;
	std::signal(SIGALRM, fail_on_alarm);
	alarm(20);

	resetNativeHost();
	__gea_top_level();
	refresh();
	if (!listsRead("after the entry's write", false)) return 1;

	for (int frame = 0; frame < 30; ++frame) pumpFrame(16 + frame * 16);
	refresh();
	if (!listsRead("after half a second of frames", false)) return 1;

	if (!clickFirstText("Again")) {
		std::fputs("[test_gea_row_item_write_main] the Again button took no press\n", stderr);
		dumpTree("test_gea_row_item_write_main");
		return 1;
	}
	for (int frame = 30; frame < 60; ++frame) pumpFrame(16 + frame * 16);
	refresh();
	if (!listsRead("after the press", true)) return 1;

	alarm(0);
	return 0;
}
