// SPDX-License-Identifier: Apache-2.0
// CSS `letter-spacing` and dashed/dotted `border-style`.
//
// letter-spacing resolves (px, em, numbers) into ComputedStyle::letter_spacing
// in hundredths of a layout pixel, inherits as that computed length, follows
// inline set/remove, and reaches a host text measurer that draws it
// (gea_host_measure_text_with_spacing). Hosts without that hook — and the
// software text path, which draws no spacing — measure without it.
//
// dashed/dotted land in the per-side border-style codes from `border`,
// `border-<side>` and `border-style` longhands; they are not shaded relief, so
// the software painter keeps a plain colored edge.
#include "native_test_harness.h"
#include "display.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/node.h"
#include "ui/style.h"
#include "ui/tree_internal.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::embedded::test;
namespace pixel = gea::framework::graphics::pixel;

// A deterministic host typesetter: 8px per character plus the letter-spacing
// after every character (CoreText's NSKernAttributeName adds it the same way).
static bool g_hostMeasures = true;
static int g_lastSpacing = 0;
static int g_spacingCalls = 0;

static int codepoints(const char *text)
{
	int count = 0;
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(text); *p; ++p)
		if ((*p & 0xc0) != 0x80) ++count;
	return count;
}

extern "C" bool gea_host_measure_text_with_variations(const char *text, int, int, int, int, int, int, int *width, int *height)
{
	if (!g_hostMeasures) return false;
	*width = codepoints(text) * 8;
	*height = 16;
	return true;
}

extern "C" bool gea_host_measure_text_with_spacing(const char *text, int, int, int, int, int, int, int letterSpacing, int *width, int *height)
{
	if (!g_hostMeasures) return false;
	g_lastSpacing = letterSpacing;
	++g_spacingCalls;
	const int n = codepoints(text);
	*width = n * 8 + static_cast<int>(std::ceil(n * letterSpacing / 100.0));
	*height = 16;
	return true;
}

static bool g_ok = true;
static void expectInt(int actual, int expected, const char *label)
{
	if (actual == expected) return;
	std::fprintf(stderr, "[letter-spacing/border-style] %s: expected %d, got %d\n", label, expected, actual);
	g_ok = false;
}

static const ComputedStyle &styleOf(const NodeHandle &node) { return Tree::instance().node(node.id()).computedStyle(); }

int main()
{
	resetNativeHost();
	setNativeDisplaySize(400, 200);
	setViewportMetrics(400, 200, 1);
	auto &sheet = StyleSheet::instance();
	sheet.clear();
	sheet.registerRule("row", "display", "flex");
	sheet.registerRule("row", "align-items", "flex-start");
	sheet.registerRule("ls-px", "letter-spacing", "2px");
	sheet.registerRule("ls-em", "font-size", "20px");
	sheet.registerRule("ls-em", "letter-spacing", "0.1em");
	// The font cascade resolves first: 0.05em uses this element's 13px.
	sheet.registerRule("ls-late-font", "letter-spacing", "0.05em");
	sheet.registerRule("ls-late-font", "font-size", "13px");
	sheet.registerRule("ls-normal", "letter-spacing", "normal");
	sheet.registerRule("ls-neg", "letter-spacing", "-1px");
	sheet.registerRule("upper", "text-transform", "uppercase");
	sheet.registerRule("dashed", "border", "1px dashed #0a4a20");
	sheet.registerRule("dotted-bottom", "border-bottom", "2px dotted #ff0000");
	sheet.registerRule("mixed", "border", "3px solid #000000");
	sheet.registerRule("mixed", "border-style", "dashed solid");
	sheet.registerRule("groove", "border", "4px groove #000000");

	auto &doc = Document::instance();
	auto root = doc.createView(); root.setTagName("div");
	root.style().width(400); root.style().height(200); root.style().backgroundColor(0xffff);
	root.style().setProperty("font-size", "16px");

	auto makeRow = [&](const char *classes, const char *text, NodeHandle *textOut) {
		auto row = doc.createView(); row.setTagName("div"); row.classList().set(classes);
		row.classList().add("row");
		auto label = doc.createText(); label.setText(text);
		row.appendChild(label);
		root.appendChild(row);
		if (textOut) *textOut = label;
		return row;
	};
	NodeHandle plainText, pxText, emText, lateText, normalText, negText, upperText;
	auto plain = makeRow("", "ABCD", &plainText);
	auto px = makeRow("ls-px", "ABCD", &pxText);
	auto em = makeRow("ls-em", "ABCD", &emText);
	auto late = makeRow("ls-late-font", "ABCD", &lateText);
	auto normal = makeRow("ls-px", "ABCD", &normalText);
	normal.classList().add("ls-normal");
	auto neg = makeRow("ls-neg", "ABCD", &negText);
	auto upper = makeRow("upper ls-px", "mixed Case", &upperText);

	auto box = [&](const char *classes) {
		auto b = doc.createView(); b.setTagName("div"); b.classList().set(classes);
		b.style().setProperty("position", "absolute");
		b.style().width(40); b.style().height(40);
		root.appendChild(b);
		return b;
	};
	auto dashed = box("dashed"); dashed.style().left(200); dashed.style().top(10);
	auto dottedBottom = box("dotted-bottom"); dottedBottom.style().left(260); dottedBottom.style().top(10);
	auto mixed = box("mixed"); mixed.style().left(320); mixed.style().top(10);
	auto groove = box("groove"); groove.style().left(200); groove.style().top(100);

	doc.mount(root, 400, 200);

	// --- letter-spacing parsing, units and inheritance -----------------------
	expectInt(styleOf(plain).letter_spacing, 0, "initial letter-spacing");
	expectInt(styleOf(px).letter_spacing, 200, "2px");
	expectInt(styleOf(pxText).letter_spacing, 200, "text node inherits computed spacing");
	expectInt(styleOf(em).letter_spacing, 200, "0.1em at 20px");
	expectInt(styleOf(emText).letter_spacing, 200, "em inherits as absolute length");
	expectInt(styleOf(late).letter_spacing, 65, "0.05em uses the element's own 13px");
	expectInt(styleOf(normal).letter_spacing, 0, "normal resets");
	expectInt(styleOf(neg).letter_spacing, -100, "negative spacing");

	// --- inline style set / remove / numeric ----------------------------------
	plain.style().setProperty("letter-spacing", "3px");
	doc.refresh(root, 400, 200);
	expectInt(styleOf(plain).letter_spacing, 300, "inline 3px");
	expectInt(styleOf(plainText).letter_spacing, 300, "inline value inherits");
	px.style().setProperty("letter-spacing", "0.25em");
	doc.refresh(root, 400, 200);
	expectInt(styleOf(px).letter_spacing, 400, "inline 0.25em at 16px overrides class");
	px.style().removeProperty("letter-spacing");
	doc.refresh(root, 400, 200);
	expectInt(styleOf(px).letter_spacing, 200, "removing inline restores class value");
	plain.style().setNumberProperty("letter-spacing", 1.5);
	doc.refresh(root, 400, 200);
	expectInt(styleOf(plain).letter_spacing, 150, "numeric letter-spacing is px");
	// The compiled JSX inline-style entry points (geatsc-plugin-gea lowers
	// `letterSpacing` to StyleDeclaration::LetterSpacing).
	sheet.applyProperty(plain, StyleDeclaration::LetterSpacing, "0.5em");
	doc.refresh(root, 400, 200);
	expectInt(styleOf(plain).letter_spacing, 800, "declaration-keyed string value");
	sheet.applyPixelLengthProperty(plain, StyleDeclaration::LetterSpacing, 2.5);
	doc.refresh(root, 400, 200);
	expectInt(styleOf(plain).letter_spacing, 250, "declaration-keyed px value");
	plain.style().removeProperty("letter-spacing");
	doc.refresh(root, 400, 200);
	expectInt(styleOf(plain).letter_spacing, 0, "removing inline restores normal");
	expectInt(styleOf(plainText).letter_spacing, 0, "descendants follow the removal");

	// --- measurement: layout width carries the spacing the host draws --------
	expectInt(Tree::instance().node(plainText.id()).layout.width, 32, "no spacing: 4 x 8px");
	expectInt(Tree::instance().node(pxText.id()).layout.width, 40, "2px after each of 4 chars");
	expectInt(Tree::instance().node(lateText.id()).layout.width, 35, "0.65px x 4 rounds up to 3px");
	expectInt(Tree::instance().node(negText.id()).layout.width, 28, "negative spacing narrows");
	if (g_spacingCalls == 0) { std::fputs("[letter-spacing/border-style] host spacing hook never called\n", stderr); g_ok = false; }

	// text-transform: renderers draw TextRenderer::prepareText's output, which
	// is also exactly what was measured ("MIXED CASE": 10 chars + 2px each).
	expectInt(styleOf(upperText).text_transform, 1, "text-transform inherits to the text node");
	{
		std::string storage;
		const auto &n = Tree::instance().node(upperText.id());
		const char *shown = TextRenderer::prepareText(n.text.c_str(), n.computedStyle().text_transform, n.computedStyle().white_space, storage);
		if (std::strcmp(shown, "MIXED CASE") != 0) {
			std::fprintf(stderr, "[letter-spacing/border-style] uppercase text: got '%s'\n", shown);
			g_ok = false;
		}
		expectInt(n.layout.width, 100, "uppercase run with 2px spacing");
	}

	// A host that cannot draw spacing measures without it (as do the software
	// rasterized/bitmap paths, which draw none): widths match what is painted.
	g_hostMeasures = false;
	pxText.setText("WXYZ");
	plainText.setText("WXYZ");
	doc.refresh(root, 400, 200);
	expectInt(Tree::instance().node(pxText.id()).layout.width, Tree::instance().node(plainText.id()).layout.width,
	          "software path ignores spacing it does not draw");
	g_hostMeasures = true;

	// --- border-style: dashed / dotted ----------------------------------------
	for (int side = 0; side < 4; ++side) {
		expectInt(borderSideStyle(styleOf(dashed), side), kBorderStyleDashed, "border shorthand dashed");
		expectInt(computedBorderWidth(styleOf(dashed), side), 1, "dashed width");
	}
	expectInt(hasBorderRelief(styleOf(dashed)), 0, "dashed is not shaded relief");
	expectInt(hasBrokenBorderStyle(styleOf(dashed)), 1, "dashed is a broken style");
	expectInt(borderSideStyle(styleOf(dottedBottom), 2), kBorderStyleDotted, "border-bottom dotted");
	expectInt(computedBorderWidth(styleOf(dottedBottom), 2), 2, "border-bottom width");
	expectInt(borderSideStyle(styleOf(dottedBottom), 0), 0, "other sides stay solid");
	expectInt(computedBorderWidth(styleOf(dottedBottom), 0), 0, "other sides have no width");
	expectInt(borderSideStyle(styleOf(mixed), 0), kBorderStyleDashed, "border-style: dashed solid -> top");
	expectInt(borderSideStyle(styleOf(mixed), 1), 0, "border-style: dashed solid -> right");
	expectInt(borderSideStyle(styleOf(mixed), 2), kBorderStyleDashed, "border-style: dashed solid -> bottom");
	expectInt(borderSideStyle(styleOf(mixed), 3), 0, "border-style: dashed solid -> left");
	expectInt(hasBorderRelief(styleOf(groove)), 1, "groove stays shaded relief");

	dashed.style().setProperty("border-top-style", "dotted");
	doc.refresh(root, 400, 200);
	expectInt(borderSideStyle(styleOf(dashed), 0), kBorderStyleDotted, "inline border-top-style");
	expectInt(borderSideStyle(styleOf(dashed), 1), kBorderStyleDashed, "inline longhand leaves other sides");
	dashed.style().removeProperty("border-top-style");
	doc.refresh(root, 400, 200);
	expectInt(borderSideStyle(styleOf(dashed), 0), kBorderStyleDashed, "removing inline longhand restores class");
	dashed.style().setProperty("border", "1px solid #0a4a20");
	doc.refresh(root, 400, 200);
	expectInt(borderSideStyle(styleOf(dashed), 0), 0, "solid shorthand resets the style");
	dashed.style().removeProperty("border");
	doc.refresh(root, 400, 200);
	expectInt(borderSideStyle(styleOf(dashed), 3), kBorderStyleDashed, "removing inline shorthand restores dashed");

	// The software painter has no dash pattern: it keeps the edge in the
	// border color (no relief shading), so the box still reads as bordered.
	const auto green = pixel::nativeColor(0x0a, 0x4a, 0x20);
	expectInt(displayPixelAt(220, 10), green, "software dashed edge keeps its color");
	expectInt(displayPixelAt(220, 30), 0xffff, "interior untouched");

	if (g_ok) std::puts("[letter-spacing/border-style] ALL PASS");
	return g_ok ? 0 : 1;
}
