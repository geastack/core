#include "ui/document.h"
#include "ui/tree_internal.h"
#include "ui/tree_events.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
namespace gea::framework::graphics::generated {void ensureLinked(){}}
namespace gea::framework::app::generated { void drainMicrotasks(); }
extern void __gea_top_level();
using namespace gea::embedded::ui;
using namespace gea::framework::events;

static int byId(const char *id) {
	auto &t = Tree::instance();
	int found = -1;
	for (int i = 0; i < t.nodeCount(); ++i) {
		const char *value = t.getAttribute(i, "id");
		if (value && std::strcmp(value, id) == 0) {
			assert(found < 0);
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

// The rows on screen, in order. A hidden slot marker is not a row.
static std::vector<int> rowsOf(int list) {
	std::vector<int> rows;
	for (NodeHandle row = NodeHandle(list).firstChildHandle(); row; row = row.nextSiblingHandle()) {
		const char *klass = Tree::instance().getAttribute(row.id(), "class");
		if (klass && std::strcmp(klass, "list-row") == 0) rows.push_back(row.id());
	}
	return rows;
}

// A mark only the original node carries: a rebuilt row may reuse a recycled
// id, but it never keeps an attribute set on the node it replaced.
static void mark(const std::vector<int> &rows) {
	for (int row : rows) Tree::instance().setAttribute(row, "data-kept", "1");
}
static bool kept(int row) {
	const char *value = Tree::instance().getAttribute(row, "data-kept");
	return value && std::strcmp(value, "1") == 0;
}

static void click(int node) {
	PointerEvent event{};
	event.type = PointerEventType::Click;
	event.targetId = node;
	event.button = 0;
	Tree::instance().dispatchEvent(event);
	gea::framework::app::generated::drainMicrotasks();
}

static void settle(int root) { Tree::instance().refresh(root, 320, 240); }

int main() {
	auto &t = Tree::instance();
	auto &d = Document::instance();
	t.clear();
	auto body = d.createView();
	__gea_top_level();
	const int rootId = byId("list-root");
	assert(rootId >= 0);
	body.appendChild(NodeHandle(rootId));
	d.mount(body, 320, 240);
	const int list = byId("list-rows");
	assert(list >= 0);

	const std::vector<int> first = rowsOf(list);
	assert(first.size() == 2);
	assert(textUnder(first[0]) == "A" && textUnder(first[1]) == "B");
	mark(first);

	for (int word = 1; word <= 3; ++word) {
		click(byId("list-write"));
		settle(body.id());
		const std::vector<int> rows = rowsOf(list);
		fprintf(stderr, "write %d: rows=%zu row0=%d text='%s'\n", word, rows.size(), rows.empty() ? -1 : rows[0], rows.empty() ? "" : textUnder(rows[0]).c_str());
		assert(rows == first && kept(rows[0]) && kept(rows[1]) && "a word written into one turn keeps every row's node");
		assert(textUnder(rows[0]) == "A" + std::string(word, 'x') && "the row's text followed its turn");
	}

	click(byId("list-add"));
	settle(body.id());
	const std::vector<int> added = rowsOf(list);
	assert(added.size() == 3);
	assert(added[0] == first[0] && added[1] == first[1] && "an appended turn keeps the rows already listed");
	assert(kept(added[0]) && kept(added[1]) && !kept(added[2]));
	assert(textUnder(added[2]) == "C1");
	mark(added);

	click(byId("list-insert"));
	settle(body.id());
	const std::vector<int> inserted = rowsOf(list);
	assert(inserted.size() == 4);
	assert(inserted[0] == first[0] && inserted[2] == first[1] && inserted[3] == added[2] && "a spliced-in turn keeps every other row");
	assert(kept(inserted[0]) && !kept(inserted[1]) && kept(inserted[2]) && kept(inserted[3]));
	assert(textUnder(inserted[1]) == "M");
	mark(inserted);

	click(byId("list-drop"));
	settle(body.id());
	const std::vector<int> dropped = rowsOf(list);
	fprintf(stderr, "drop: rows=%zu\n", dropped.size());
	assert(dropped.size() == 3);
	assert(dropped[0] == inserted[1] && dropped[1] == first[1] && dropped[2] == added[2] && "a spliced-out turn keeps the rows after it");
	assert(kept(dropped[0]) && kept(dropped[1]) && kept(dropped[2]));
	assert(textUnder(dropped[0]) == "M" && textUnder(dropped[1]) == "B" && textUnder(dropped[2]) == "C1");

	click(byId("list-write"));
	settle(body.id());
	assert(rowsOf(list) == dropped && textUnder(dropped[0]) == "Mx" && "the row at the front follows the turn now at the front");

	click(byId("list-replace"));
	settle(body.id());
	const std::vector<int> replaced = rowsOf(list);
	assert(replaced.size() == 2);
	assert(textUnder(replaced[0]) == "B" && textUnder(replaced[1]) == "C1" && "a reassigned array renders its turns");
	assert(!kept(replaced[0]) && !kept(replaced[1]) && "a reassignment is a reset: its rows are rebuilt");
	mark(replaced);

	click(byId("list-add"));
	settle(body.id());
	const std::vector<int> after = rowsOf(list);
	assert(after.size() == 3 && kept(after[0]) && kept(after[1]) && !kept(after[2]) && after[0] == replaced[0] && after[1] == replaced[1] && textUnder(after[2]) == "C2" && "the rebuilt list follows the new array");

	t.clear();
	puts("PASS reactive list follows its array: field writes, push and splice keep every listed row; a reassignment rebuilds");
}
