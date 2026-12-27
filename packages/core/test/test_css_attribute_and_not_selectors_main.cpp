// SPDX-License-Identifier: Apache-2.0
// Stylesheet selectors with attribute conditions and :not(): which nodes they
// match, how they rank against class and tag rules, and that the conditions
// are forgotten with the rules.
#include "native_test_harness.h"
#include "display.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/style.h"
#include "ui/tree_internal.h"
#include <cstdio>

namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::embedded::test;

static bool ok = true;

static void expectEqual(int actual, int expected, const char *label)
{
	if (actual == expected) return;
	std::fprintf(stderr, "[attribute-and-not-selectors] FAIL %s: expected %d, got %d\n", label, expected, actual);
	ok = false;
}

struct Box {
	const char *label;
	const char *className;
	const char *attribute;
	const char *value;
	int width;
};

static void run(const char *pass)
{
	auto &sheet = StyleSheet::instance();
	sheet.clear();
	Tree::instance().clear();
	// Every box starts 10 wide; each rule below gives the boxes it matches
	// another width, the later or more specific rule winning.
	sheet.registerSelectorRule(".box", "width", "10px");
	sheet.registerSelectorRule("[data-kind]", "width", "20px");
	sheet.registerSelectorRule("[data-kind=exact]", "width", "30px");
	sheet.registerSelectorRule("[data-kind^=pre]", "width", "40px");
	sheet.registerSelectorRule("[data-kind$=fix]", "width", "50px");
	sheet.registerSelectorRule("[data-kind*=mid]", "width", "60px");
	sheet.registerSelectorRule("[data-kind~=word]", "width", "70px");
	sheet.registerSelectorRule("[data-kind|=en]", "width", "80px");
	sheet.registerSelectorRule("div.box[data-state=\"on\"]", "width", "90px");
	sheet.registerSelectorRule(".box:not(.plain):not([data-kind]):not([data-state])", "width", "100px");
	sheet.registerSelectorRule(".box.wide:not([data-kind=exact])", "width", "110px");
	const Box boxes[] = {
		{"a box with no attribute keeps the class width", "box plain", nullptr, nullptr, 10},
		{"[name] matches any value", "box", "data-kind", "other", 20},
		{"[name=value] matches the whole value", "box", "data-kind", "exact", 30},
		{"[name^=value] matches a prefix", "box", "data-kind", "prelude", 40},
		{"[name$=value] matches a suffix", "box", "data-kind", "suffix", 50},
		{"[name*=value] matches inside", "box", "data-kind", "a-mid-b", 60},
		{"[name~=value] matches one word", "box", "data-kind", "one word two", 70},
		{"[name|=value] matches a language prefix", "box", "data-kind", "en-GB", 80},
		{"tag, class and attribute together", "box", "data-state", "on", 90},
		{"a quoted value is compared without its quotes", "box", "data-state", "off", 10},
		{":not() of a class and of attributes", "box", nullptr, nullptr, 100},
		{":not([name=value]) lets another value through", "box wide", "data-kind", "other", 110},
		{":not([name=value]) refuses that value", "box wide", "data-kind", "exact", 30},
	};
	constexpr int kBoxes = sizeof(boxes) / sizeof(boxes[0]);
	auto root = Document::instance().createView(); root.setTagName("div");
	root.style().width(480); root.style().height(400);
	int ids[kBoxes];
	for (int i = 0; i < kBoxes; ++i) {
		auto box = Document::instance().createView(); box.setTagName("div"); ids[i] = box.id();
		box.classList().set(boxes[i].className);
		if (boxes[i].attribute) box.setAttribute(boxes[i].attribute, boxes[i].value);
		box.style().setProperty("position", "absolute");
		box.style().left(0); box.style().top(20 * i); box.style().height(10);
		root.appendChild(box);
	}
	Document::instance().mount(root, 480, 400);
	for (int i = 0; i < kBoxes; ++i) {
		char label[160];
		std::snprintf(label, sizeof(label), "%s: %s", pass, boxes[i].label);
		expectEqual(Tree::instance().node(ids[i]).layout.width, boxes[i].width, label);
	}
}

int main()
{
	resetNativeHost(); setNativeDisplaySize(480, 400); setViewportMetrics(480, 400, 1);
	run("first sheet");
	// The same rules again after a clear: conditions registered before it must
	// not be the ones these selectors read.
	run("after clear");
	if (ok) std::puts("[attribute-and-not-selectors] PASS");
	return ok ? 0 : 1;
}
