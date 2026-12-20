#include "native_test_harness.h"
#include "ui/document.h"
#include "ui/tree_internal.h"
#include "ui/tree_events.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
namespace gea::framework::graphics::generated {void ensureLinked(){}}
extern void __gea_top_level();
using namespace gea::embedded::ui;
using namespace gea::framework::events;

static int byId(const char *id) {
	auto &t = Tree::instance();
	int found = -1;
	for (int i = 0; i < t.nodeCount(); ++i) {
		const char *value = t.getAttribute(i, "id");
		if (value && std::strcmp(value, id) == 0) {
			assert(found < 0 && "one live node per id: a rebuilt subtree leaves a second copy");
			found = i;
		}
	}
	return found;
}

static std::string textUnder(int node) {
	auto &t = Tree::instance();
	std::string out = t.node(node).text;
	for (int i = 0; i < t.nodeCount(); ++i)
		if (i != node && t.containsNode(node, i)) out += t.node(i).text;
	return out;
}

static std::string textOf(const char *id) {
	const int node = byId(id);
	assert(node >= 0);
	return textUnder(node);
}

static void click(const char *id) {
	const int node = byId(id);
	assert(node >= 0);
	PointerEvent event{};
	event.type = PointerEventType::Click;
	event.targetId = node;
	event.button = 0;
	Tree::instance().dispatchEvent(event);
	gea::embedded::test::refresh();
}

static void expect(const char *id, const std::string &want, const char *what) {
	const std::string got = textOf(id);
	fprintf(stderr, "%s: '%s' (want '%s')\n", id, got.c_str(), want.c_str());
	if (got != want) {
		fprintf(stderr, "FAIL %s\n", what);
		std::exit(1);
	}
}

int main() {
	auto &t = Tree::instance();
	auto &d = Document::instance();
	t.clear();
	auto body = d.createView();
	__gea_top_level();
	const int rootId = byId("fm-root");
	assert(rootId >= 0);
	body.appendChild(NodeHandle(rootId));
	d.mount(body, 320, 240);

	expect("fm-title", "panel", "a field nothing changes renders its initial value");
	expect("fm-open", "closed", "initial");
	expect("fm-rows", "0", "initial");
	expect("fm-config", "0", "initial");
	expect("fm-count", "0", "initial");
	expect("fm-copied", "off", "initial");
	expect("fm-iterated", "off", "initial");
	expect("fm-gauge", "level 0", "initial");
	expect("fm-channel", "0", "initial");

	click("fm-toggle");
	expect("fm-open", "open", "a plain field write updates the screen");
	click("fm-push");
	click("fm-push");
	expect("fm-rows", "2", "a push into a field's array updates the screen");
	click("fm-nest");
	expect("fm-config", "1", "a write into a field's object updates the screen");
	click("fm-alias");
	expect("fm-count", "1", "a write through an alias of this updates the screen");
	click("fm-copy");
	expect("fm-copied", "on", "a write into an element reached through slice() updates the screen");
	click("fm-iterate");
	expect("fm-iterated", "on", "a write into an element reached through values() updates the screen");

	const int gauge = byId("fm-gauge");
	click("fm-bump");
	expect("fm-channel", "1", "a write through a store getter's result updates the screen");
	expect("fm-gauge", "level 2", "a prop computed in a child's local follows the change");
	assert(byId("fm-gauge") == gauge && "the child kept its node: updated in place, not rebuilt");

	t.clear();
	puts("PASS every kind of field change after construction reaches the screen");
}
