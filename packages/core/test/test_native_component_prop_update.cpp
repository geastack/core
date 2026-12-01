#include "ui/document.h"
#include "ui/tree_internal.h"
#include "ui/tree_events.h"
#include <cassert>
#include <cstdio>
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

static void click(int node) {
	PointerEvent event{};
	event.type = PointerEventType::Click;
	event.targetId = node;
	event.button = 0;
	Tree::instance().dispatchEvent(event);
}

static void settle(int root) { Tree::instance().refresh(root, 320, 240); }

int main() {
	auto &t = Tree::instance();
	auto &d = Document::instance();
	t.clear();
	// JSX pointer handlers delegate to the document body, which is node 0 until
	// something is mounted, so the body exists before the program builds.
	auto body = d.createView();
	__gea_top_level();
	const int rootId = byId("prop-root");
	assert(rootId >= 0);
	body.appendChild(NodeHandle(rootId));
	d.mount(body, 320, 240);

	const int button = byId("prop-button");
	const int label = byId("prop-label");
	const int advance = byId("prop-advance");
	const int picks = byId("prop-picks");
	assert(button >= 0 && label >= 0 && advance >= 0 && picks >= 0);
	assert(t.handlesPointerEvents(button));
	fprintf(stderr, "initial label='%s'\n", textUnder(label).c_str());
	assert(textUnder(label) == "PAUSE 0");

	for (int step = 1; step <= 3; ++step) {
		click(advance);
		settle(body.id());
		const std::string expected = "PAUSE " + std::to_string(step);
		fprintf(stderr, "step %d label='%s' button=%d label=%d\n", step, textUnder(label).c_str(), byId("prop-button"), byId("prop-label"));
		assert(byId("prop-button") == button && "the button kept its node across a prop change");
		assert(byId("prop-label") == label && "the label kept its node across a prop change");
		assert(t.containsNode(rootId, button));
		assert(t.handlesPointerEvents(button) && "the button kept its click listener");
		assert(textUnder(label) == expected && "the label's text followed the prop");
	}

	click(button);
	settle(body.id());
	fprintf(stderr, "picks='%s'\n", textUnder(picks).c_str());
	assert(textUnder(picks) == "1" && "the click listener installed at mount still fires after prop changes");

	t.clear();
	puts("PASS component prop change updates the label in place; button node, listener and click survive");
}
