// A centered fixed-width card inside a padded flex-column body, inside a block scroll container, inside a flex
// pane: the shape of a transcript page. Growing text and appended rows inside the card are refreshed through the
// tree's local (scoped) layout. Each refresh must leave the page exactly as a full layout would: the body as wide as
// the scroll container, the card centered in it, and the card tall enough for its rows.
#include "native_test_harness.h"

#include "ui/document.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/refresh_perf.h"
#include "ui/style.h"
#include "ui/tree_internal.h"

#include <cstdio>
#include <string>
#include <vector>

namespace gea::framework::app::generated {
void drainMicrotasks() {}
}  // namespace gea::framework::app::generated

namespace gea::framework::graphics::generated {
void ensureLinked() {}
}  // namespace gea::framework::graphics::generated

namespace {

using namespace gea::embedded::ui;

constexpr int kW = 600;
constexpr int kH = 400;

struct Box {
	int x, y, w, h;
};

Box boxOf(const NodeHandle &node)
{
	const Node &n = Tree::instance().node(node.id());
	return {n.layout.x, n.layout.y, n.layout.width, n.layout.height};
}

void css(const NodeHandle &node, const char *property, const char *value) { node.style().setProperty(property, value); }

struct Page {
	NodeHandle root, pane, head, scroll, body, card, panel, corners, headRow, label, aside, speaker, turns, hint;
};

NodeHandle view() { return Document::instance().createView(); }

NodeHandle textIn(const NodeHandle &parent, const std::string &text)
{
	auto span = view();
	auto leaf = Document::instance().createText(text.c_str());
	css(span, "font-size", "14px");
	css(span, "line-height", "22px");
	span.appendChild(leaf);
	parent.appendChild(span);
	return span;
}

NodeHandle turn(const NodeHandle &turns, const std::string &name, const std::string &text)
{
	auto row = view();
	css(row, "display", "flex");
	css(row, "flex-direction", "column");
	css(row, "gap", "4px");
	textIn(row, name);
	textIn(row, text);
	turns.appendChild(row);
	return row;
}

Page build()
{
	Page p;
	p.root = view();
	css(p.root, "width", "600px");
	css(p.root, "height", "400px");
	css(p.root, "display", "flex");
	css(p.root, "flex-direction", "row");

	p.pane = view();
	css(p.pane, "flex", "1");
	css(p.pane, "min-height", "0px");
	css(p.pane, "display", "flex");
	css(p.pane, "flex-direction", "column");
	css(p.pane, "min-width", "0px");
	css(p.pane, "width", "100%");

	p.head = view();
	css(p.head, "padding", "22px 0px 18px 0px");
	css(p.head, "margin", "0px 32px");
	textIn(p.head, "Recording on this Mac");

	p.scroll = view();
	css(p.scroll, "flex", "1");
	css(p.scroll, "min-width", "0px");
	css(p.scroll, "height", "100%");
	css(p.scroll, "overflow-y", "scroll");

	p.body = view();
	css(p.body, "padding", "22px 32px 80px 32px");
	css(p.body, "display", "flex");
	css(p.body, "flex-direction", "column");
	css(p.body, "gap", "18px");
	css(p.body, "min-width", "0px");

	p.card = view();
	css(p.card, "width", "320px");
	css(p.card, "align-self", "center");

	p.panel = view();
	css(p.panel, "position", "relative");
	css(p.panel, "padding", "18px 26px 28px 26px");
	css(p.panel, "display", "flex");
	css(p.panel, "flex-direction", "column");
	css(p.panel, "gap", "20px");
	css(p.panel, "border", "1px solid #0a4a20");

	// The card's corner marks: absolutely placed against the panel.
	p.corners = view();
	for (int i = 0; i < 2; ++i) {
		auto mark = view();
		css(mark, "position", "absolute");
		css(mark, i ? "right" : "left", "-1px");
		css(mark, i ? "bottom" : "top", "-1px");
		css(mark, "width", "12px");
		css(mark, "height", "2px");
		p.corners.appendChild(mark);
	}
	p.panel.appendChild(p.corners);

	// "01 / LIVE TRANSCRIPT" and the ticking clock, in a fixed-height row.
	p.headRow = view();
	css(p.headRow, "height", "20px");
	css(p.headRow, "display", "flex");
	css(p.headRow, "flex-direction", "row");
	css(p.headRow, "align-items", "center");
	css(p.headRow, "justify-content", "space-between");
	p.label = textIn(p.headRow, "01 / LIVE");
	p.aside = textIn(p.headRow, "REC 00:00");
	p.panel.appendChild(p.headRow);

	// "Listening.", until the first words.
	p.speaker = view();
	css(p.speaker, "display", "flex");
	css(p.speaker, "flex-direction", "row");
	css(p.speaker, "gap", "14px");
	textIn(p.speaker, "Listening.");
	p.panel.appendChild(p.speaker);

	p.turns = view();
	css(p.turns, "display", "flex");
	css(p.turns, "flex-direction", "column");
	css(p.turns, "gap", "14px");
	p.panel.appendChild(p.turns);

	p.hint = textIn(p.panel, "When it stops it uploads.");

	p.card.appendChild(p.panel);
	p.body.appendChild(p.card);
	p.scroll.appendChild(p.body);
	p.pane.appendChild(p.head);
	p.pane.appendChild(p.scroll);
	p.root.appendChild(p.pane);
	return p;
}

bool check(const Page &p, const char *step)
{
	const Box scroll = boxOf(p.scroll), body = boxOf(p.body), card = boxOf(p.card), panel = boxOf(p.panel);
	const Box turns = boxOf(p.turns), hint = boxOf(p.hint);
	bool ok = true;
    const Node &viewport = Tree::instance().node(p.scroll.id());
    int actual = ViewRenderer::scrollMaxY(viewport);
    int expected = std::max(0, body.h - scroll.h);
    if (actual < expected) {
        std::fprintf(stderr, "[scroll-body] %s: range %d expected %d, y=%d body=%d view=%d\n", step, actual, expected, viewport.layout.scroll_y,body.h,scroll.h);
        ok = false;
    }
	if (body.w != scroll.w) {
		std::fprintf(stderr, "[scroll-body] %s: body is %d wide, its scroll container %d\n", step, body.w, scroll.w);
		ok = false;
	}
	const int centered = body.x + (body.w - card.w) / 2;
	if (card.x != centered) {
		std::fprintf(stderr, "[scroll-body] %s: card at x=%d, centered would be %d (body w=%d card w=%d)\n", step, card.x,
		             centered, body.w, card.w);
		ok = false;
	}
	if (card.h != panel.h || hint.y < turns.y + turns.h) {
		std::fprintf(stderr, "[scroll-body] %s: card h=%d panel h=%d turns y=%d h=%d hint y=%d\n", step, card.h, panel.h,
		             turns.y, turns.h, hint.y);
		ok = false;
	}
	if (panel.y + panel.h < hint.y + hint.h) {
		std::fprintf(stderr, "[scroll-body] %s: panel y=%d h=%d does not hold its rows (hint ends %d)\n", step, panel.y, panel.h,
		             hint.y + hint.h);
		ok = false;
	}
	return ok;
}

}  // namespace

int main()
{
	using namespace gea::embedded::test;

	resetNativeHost();
	setNativeDisplaySize(kW, kH);
	Document::setPreferredMountSize(kW, kH);
	setViewportMetrics(kW, kH, 1.0);

	// The page lives in a `<window>`, laid out by the macOS host's per-frame sequence.
	Tree &tree = Tree::instance();
	auto main = Document::instance().createElement("main");
	auto win = Document::instance().createElement("window");
	Page p = build();
	win.appendChild(p.root);
	main.appendChild(win);
	Document::instance().mount(main, kW, kH);
	win.style().width(kW);
	win.style().height(kH);
	tree.computeLayout(win.id(), kW, kH);
	int fulls = 0, scoped = 0;
	auto frame = [&]() {
		tree.refresh(main.id(), kW, kH);
		const int changes = tree.takeDetachedRootChanges();
		if (changes & Tree::kDetachedLayout) {
			if (tree.relayoutDetachedRoot(win.id())) {
				++scoped;
			} else {
				++fulls;
				tree.computeLayout(win.id(), kW, kH);
			}
		}
		tree.computeLayout(main.id(), kW, kH);
		std::vector<int> changed, relaid;
		(void)tree.takeDetachedSyncNodes(changed, relaid);
	};
	bool ok = check(p, "mount");

	auto log = view();
	css(log, "display", "none");
	std::vector<NodeHandle> logRows;
	for (int i = 0; i < 10; ++i) {
		auto row = view();
		css(row, "height", "60px");
		css(row, "display", "none");
		log.appendChild(row);
		logRows.push_back(row);
	}
	p.panel.appendChild(log);
	frame();
	css(log, "display", "flex");
	css(log, "flex-direction", "column");
	for (auto row : logRows) {
		css(row, "display", "flex");
		frame();
		ok = check(p, "log") && ok;
		const int range = ViewRenderer::scrollMaxY(tree.node(p.scroll.id()));
		tree.computeLayout(win.id(), kW, kH);
		const int fullRange = ViewRenderer::scrollMaxY(tree.node(p.scroll.id()));
		if (range != fullRange) {
			std::fprintf(stderr, "log range %d full %d\n", range, fullRange);
			ok = false;
		}
	}
	log.remove();
	frame();
	int second = 0;
	auto tick = [&]() {
		++second;
		NodeHandle leaf(Tree::instance().node(p.aside.id()).first_child);
		leaf.setText((std::string(second % 2 ? "REC 00:0" : "RECORDING 00:") + std::to_string(second % 10)).c_str());
	};
	tick();
	frame();
	ok = check(p, "clock") && ok;

	// The first words: "Listening." goes and a turn appears.
	p.speaker.remove();
	NodeHandle first = turn(p.turns, "Speaker 1", "yani");
	frame();
	ok = check(p, "first turn") && ok;

	// The turn's text grows word by word until it wraps over several lines.
	std::string said = "yani";
	NodeHandle firstText(Tree::instance().node(first.id()).last_child);
	for (int i = 0; i < 40; ++i) {
		said += " cok uzun";
		NodeHandle leaf(Tree::instance().node(firstText.id()).first_child);
		leaf.setText(said.c_str());
		frame();
		if (i % 3 == 0) {
			tick();
			frame();
		}
		if (!check(p, ("growing text " + std::to_string(i)).c_str())) {
			ok = false;
			break;
		}
	}

	// More turns arrive, and the last one is taken away again.
	for (int i = 0; i < 6; ++i) {
		NodeHandle row = turn(p.turns, i % 2 ? "Speaker 1" : "Speaker 2", "bakalim ne diyor");
		frame();
		tick();
		frame();
		if (!check(p, ("turn added " + std::to_string(i)).c_str())) {
			ok = false;
			break;
		}
		if (i == 5) {
			row.remove();
			frame();
			ok = check(p, "turn removed") && ok;
		}
	}

	// The transcript outgrows the view and the reader scrolls down into it; words keep arriving below and above.
	std::vector<NodeHandle> rows;
	for (int i = 0; i < 12; ++i) rows.push_back(turn(p.turns, i % 2 ? "Speaker 1" : "Speaker 2", "bakalim ne diyor onlar bu konuda"));
	frame();
	const int restY = boxOf(p.body).y;
	tree.setScrollTop(p.scroll.id(), 200);
	frame();
	if (boxOf(p.body).y != restY - tree.scrollTop(p.scroll.id())) {
		std::fprintf(stderr, "[scroll-body] scroll: body y %d at rest, %d scrolled by %d\n", restY, boxOf(p.body).y,
			     tree.scrollTop(p.scroll.id()));
		ok = false;
	}
	const int scrolled = tree.scrollTop(p.scroll.id());
	const int bodyY = boxOf(p.body).y;
	std::string tail = "son";
	for (int i = 0; i < 30 && ok; ++i) {
		tail += " kelime";
		NodeHandle text(Tree::instance().node(rows.back().id()).last_child);
		NodeHandle leaf(Tree::instance().node(text.id()).first_child);
		leaf.setText(tail.c_str());
		frame();
		if (i % 4 == 0) {
			tick();
			frame();
		}
		if (i % 7 == 0) {
			rows.push_back(turn(p.turns, "Speaker 2", "evet"));
			frame();
		}
		ok = check(p, ("scrolled " + std::to_string(i)).c_str()) && ok;
		if (tree.scrollTop(p.scroll.id()) != scrolled || boxOf(p.body).y != bodyY) {
			std::fprintf(stderr, "[scroll-body] scrolled %d: scrollTop %d -> %d, body y %d -> %d\n", i, scrolled,
			             tree.scrollTop(p.scroll.id()), bodyY, boxOf(p.body).y);
			ok = false;
		}
	}

	std::printf("[scroll-body] scoped=%d full=%d scrollTop=%d\n", scoped, fulls, scrolled);
	if (!ok) return 1;
	std::printf("[scroll-body] ok\n");
	return 0;
}
