// A background on an inline <span> is paint, not geometry. The span's text keeps
// flowing through the paragraph's line boxes exactly as it does without one, and
// the colour is painted per line fragment: from where the span starts on its first
// line, and only as far as its text reaches on each line -- not over the span's
// box, which spans the full width of every line it touches.
#include "native_test_harness.h"

#include "display.h"
#include "graphics/font.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/style.h"
#include "ui/tree_internal.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>

namespace gea::framework::app::generated {
void drainMicrotasks() {}
}  // namespace gea::framework::app::generated

// A monospace test font: every glyph advances 8px and inks a solid 6x10 block,
// on a 20px line. Inline flow fragments only runs whose font reports real line
// metrics; the bitmap fallback font does not.
namespace gea::framework::graphics::generated {
void ensureLinked() {}
namespace {
const std::uint8_t kAtlas[6 * 10] = {
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255};
Glyph gGlyphs[27];
RasterizedFontData gFont;
}  // namespace
const RasterizedFontData *lookupFontForFamily(int familyId, int sizePx)
{
	if (familyId != 0) return nullptr;
	if (gFont.glyphCount == 0) {
		gGlyphs[0] = Glyph{' ', 0, 0, 0, 0, 8, 0, 0, -1};
		for (int i = 0; i < 26; i++) gGlyphs[i + 1] = Glyph{'a' + i, 0, 0, 6, 10, 8, 1, 13, -1};
		gFont.id = 0;
		gFont.lineHeight = 20;
		gFont.ascender = 15;
		gFont.descender = 5;
		gFont.glyphCount = 27;
		gFont.glyphs = gGlyphs;
		gFont.atlasWidth = 6;
		gFont.atlasHeight = 10;
		gFont.atlas = kAtlas;
	}
	gFont.sizePx = sizePx;
	return &gFont;
}
}  // namespace gea::framework::graphics::generated

using namespace gea::embedded::ui;
using gea::embedded::test::displayPixelAt;

namespace {

constexpr int kW = 420;
constexpr int kH = 520;
constexpr int kWhite = 0xffff;
constexpr int kRed = 0xf800;
constexpr int kGreen = 0x07e0;

struct Box {
	int x, y, w, h, indent;
	bool operator==(const Box &o) const { return x == o.x && y == o.y && w == o.w && h == o.h && indent == o.indent; }
};

Box boxOf(int id)
{
	const Node &n = Tree::instance().node(id);
	return {n.layout.x, n.layout.y, n.layout.width, n.layout.height, n.layout.inline_indent};
}

void dump(const char *label, int id)
{
	const Box b = boxOf(id);
	std::printf("  %-6s x=%-4d y=%-4d w=%-4d h=%-4d indent=%-4d fragmented=%d\n", label, b.x, b.y, b.w, b.h, b.indent,
	            Tree::instance().node(id).render.inline_fragmented);
}

int fail(const char *what)
{
	std::fprintf(stderr, "[FAIL] %s\n", what);
	return 1;
}

}  // namespace

int main()
{
	using namespace gea::embedded::test;

	resetNativeHost();
	setNativeDisplaySize(kW, kH);
	gea::embedded::ui::setViewportMetrics(kW, kH, 1.0);

	auto root = Document::instance().createView();
	root.style().display(kDisplayBlock);
	root.style().width(kW);
	root.style().height(kH);
	root.style().backgroundColor(kWhite);
	root.style().set(Property::FontSize, 16);
	root.style().set(Property::LineHeight, 20);
	root.style().set(Property::FontId, 0);

	auto lead = Document::instance().createText("ab ");
	auto span = Document::instance().createView();
	span.setTagName("span");
	auto run = Document::instance().createText(
	    "cc dd ee ff gg hh ii jj kk ll mm nn oo pp qq rr ss tt uu vv ww xx yy zz");
	root.appendChild(lead);
	root.appendChild(span);
	span.appendChild(run);

	Document::instance().mount(root, kW, kH);
	Document::instance().refresh(root, kW, kH);
	std::printf("[no background]\n");
	dump("root", root.id());
	dump("lead", lead.id());
	dump("span", span.id());
	dump("run", run.id());
	const Box spanPlain = boxOf(span.id());
	const Box runPlain = boxOf(run.id());
	if (!Tree::instance().node(run.id()).render.inline_fragmented)
		return fail("the span's run does not wrap across the paragraph's lines (test setup)");
	if (spanPlain.indent <= 0 || runPlain.indent != spanPlain.indent)
		return fail("the span's run lost the first-line indent the paragraph gave the span");

	span.style().backgroundColor(kRed);
	Document::instance().refresh(root, kW, kH);
	std::printf("[red background]\n");
	dump("span", span.id());
	dump("run", run.id());
	if (!(boxOf(span.id()) == spanPlain) || !(boxOf(run.id()) == runPlain))
		return fail("a background colour changed the span's layout");
	if (!Tree::instance().node(span.id()).render.inline_fragmented)
		return fail("the span with a background stopped flowing through the line boxes");

	const auto paper = Tree::instance().node(root.id()).style.bg_color;
	const auto red = Tree::instance().node(span.id()).style.bg_color;
	const int lineAdvance = 20;
	const int line1 = spanPlain.y + 1;               // top row of the span's first line
	const int line2 = spanPlain.y + lineAdvance + 1; // top row of its second line
	const int spanStart = spanPlain.x + spanPlain.indent;
	const int rootRight = std::min(kW, boxOf(root.id()).x + boxOf(root.id()).w);
	std::printf("  pixels: before-span(1,%d)=%04x span-start(%d,%d)=%04x line2-start(%d,%d)=%04x line2-end(%d,%d)=%04x\n",
	            line1, displayPixelAt(1, line1), spanStart + 1, line1, displayPixelAt(spanStart + 1, line1),
	            spanPlain.x + 1, line2, displayPixelAt(spanPlain.x + 1, line2), rootRight - 2, line2, displayPixelAt(rootRight - 2, line2));
	if (displayPixelAt(spanStart + 1, line1) != red) return fail("the first line fragment is not painted");
	if (displayPixelAt(spanPlain.x + 1, line2) != red) return fail("the second line fragment is not painted");
	if (displayPixelAt(1, line1) != paper) return fail("the background covers the text before the span on its first line");
	if (displayPixelAt(rootRight - 2, line2) != paper) return fail("the background reaches past the end of the span's last line");

	span.style().backgroundColor(kGreen);
	Document::instance().refresh(root, kW, kH);
	const auto green = Tree::instance().node(span.id()).style.bg_color;
	if (green == red) return fail("the colour change did not reach the span (test setup)");
	if (displayPixelAt(spanPlain.x + 1, line2) != green) return fail("a colour change did not repaint the line fragments");
	if (!(boxOf(span.id()) == spanPlain)) return fail("a colour change moved the span");

	span.style().set(Property::HasBackground, 0);
	Document::instance().refresh(root, kW, kH);
	if (!(boxOf(span.id()) == spanPlain) || !(boxOf(run.id()) == runPlain))
		return fail("removing the background changed the span's layout");
	if (displayPixelAt(spanPlain.x + 1, line2) != paper) return fail("removing the background left it painted");

	// The compiler lowers `<span class="hl">{text}</span>` to ONE text node that
	// carries the class, so the background usually sits on the run itself. It is
	// painted per line fragment too, never over the run's full-width box.
	auto para2 = Document::instance().createView();
	para2.setTagName("div");
	para2.style().display(kDisplayBlock);
	auto lead2 = Document::instance().createText("ab ");
	auto own = Document::instance().createText("cc dd ee ff gg hh ii jj kk ll mm nn oo pp qq rr ss tt uu vv ww xx yy zz");
	own.style().backgroundColor(kRed);
	root.appendChild(para2);
	para2.appendChild(lead2);
	para2.appendChild(own);
	Document::instance().refresh(root, kW, kH);
	dump("lead2", lead2.id());
	dump("own", own.id());
	const Box ownBox = boxOf(own.id());
	if (!Tree::instance().node(own.id()).render.inline_fragmented || ownBox.indent <= 0)
		return fail("the run with its own background does not wrap after the text before it (test setup)");
	const auto ownRed = Tree::instance().node(own.id()).style.bg_color;
	const int ownLine1 = ownBox.y + 1, ownLine2 = ownBox.y + lineAdvance + 1;
	std::printf("  pixels: before(1,%d)=%04x start(%d,%d)=%04x line2(%d,%d)=%04x end(%d,%d)=%04x\n", ownLine1,
	            displayPixelAt(1, ownLine1), ownBox.x + ownBox.indent + 1, ownLine1,
	            displayPixelAt(ownBox.x + ownBox.indent + 1, ownLine1), ownBox.x + 1, ownLine2,
	            displayPixelAt(ownBox.x + 1, ownLine2), rootRight - 2, ownLine2, displayPixelAt(rootRight - 2, ownLine2));
	if (displayPixelAt(ownBox.x + ownBox.indent + 1, ownLine1) != ownRed) return fail("the run's first line fragment is not painted");
	if (displayPixelAt(ownBox.x + 1, ownLine2) != ownRed) return fail("the run's second line fragment is not painted");
	if (displayPixelAt(1, ownLine1) != paper) return fail("the run's background covers the text before it on its first line");
	if (displayPixelAt(rootRight - 2, ownLine2) != paper) return fail("the run's background reaches past the end of its last line");

	std::printf("[PASS] an inline span's background is paint, painted per line fragment\n");
	return 0;
}
