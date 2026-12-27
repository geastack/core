// `{...object}` in JSX on the native target.
//
// The fixture draws one screen twice: `Spread` gives every attribute through
// a spread (an object literal, a component's own props handed on, a store
// object, a row of a list, a plain element), `Named` writes the same
// attributes by name. A spread is right when its half reads exactly as the
// named half does, at mount and after the store was written to.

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
	std::fputs("[test_gea_spread_props_main] timed out\n", stderr);
	std::_Exit(124);
}

// The text of the screen, when its two halves read the same and every word
// that a spread carries is in it.
bool halvesAgree(const char *when)
{
	using namespace gea::embedded::test;
	const std::string text = rootTextContent();
	std::printf("[test_gea_spread_props_main] %s: %s\n", when, text.c_str());
	const std::size_t half = text.size() / 2;
	if (text.empty() || text.size() % 2 != 0 || text.compare(0, half, text, half, half) != 0) {
		std::fprintf(stderr, "[test_gea_spread_props_main] %s: the spread half and the named half differ:\n%s\n",
		             when, text.c_str());
		dumpTree("test_gea_spread_props_main");
		return false;
	}
	const char *expected[] = {
		"Renamed", "Grace", "Forwarded", "Before", "Literal", "Won", "Kept",
		"Lin", "Chief", "Framed", "Gamma", "first", "Beta", "second",
	};
	for (const char *word : expected) {
		if (text.find(word, 0) == std::string::npos || text.find(word, half) == std::string::npos) {
			std::fprintf(stderr, "[test_gea_spread_props_main] %s: expected '%s' in both halves, got:\n%s\n",
			             when, word, text.c_str());
			dumpTree("test_gea_spread_props_main");
			return false;
		}
	}
	// `rename()` writes the first task's label in place; a row drawn by a
	// component from the task's fields shows the new one.
	if (text.find("Alpha") != std::string::npos) {
		std::fprintf(stderr, "[test_gea_spread_props_main] %s: a row kept the label its task had before the write:\n%s\n",
		             when, text.c_str());
		return false;
	}
	if (text.find("Lost") != std::string::npos) {
		std::fprintf(stderr, "[test_gea_spread_props_main] %s: a name written after a spread did not win:\n%s\n",
		             when, text.c_str());
		return false;
	}
	return true;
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
	if (!halvesAgree("at mount")) return 1;

	for (int frame = 0; frame < 60; ++frame) pumpFrame(16 + frame * 16);
	refresh();
	if (!halvesAgree("after a second of frames")) return 1;

	alarm(0);
	return 0;
}
