// SPDX-License-Identifier: Apache-2.0
// With no memory for the layout scratch or the display list (a part with no
// PSRAM), the frame comes out blank: layout places no child and every drawing
// command is dropped. Each failure must say so once on stdout
// (run-render-out-of-memory.sh counts the messages), and the same tree must
// draw normally once memory is back.
#include "display.h"
#include "native_test_harness.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/tree_state.h"

#include <cstdio>
#include <cstdlib>

namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::embedded::test;

static constexpr int kW = 64;
static constexpr int kH = 48;

int main()
{
	resetNativeHost();
	setNativeDisplaySize(kW, kH);
	auto &document = Document::instance();
	auto root = document.createView();
	root.style().setProperty("display", "block");
	root.style().width(kW); root.style().height(kH);
	// The root's own background is recorded even when layout places no child.
	root.style().backgroundColor(0x001f);
	auto box = document.createView();
	box.style().width(20); box.style().height(20);
	box.style().backgroundColor(0xf800);
	root.appendChild(box);
	const auto blank = presentedPixelAt(5, 5);

	// Below the 16 KB children scratch and the 2048-command display list; the
	// framebuffer already exists.
	setNativeAllocationLimit(8 * 1024);
	document.mount(root, kW, kH);
	document.refresh(root, kW, kH);
	if (presentedPixelAt(5, 5) != blank) {
		std::fprintf(stderr, "FAIL: the box drew although nothing could be recorded\n");
		return EXIT_FAILURE;
	}
	// A second frame must not repeat the messages.
	Tree::instance().markDisplayListDirty();
	Tree::instance().node(root.id()).render.dirty = true;
	document.refresh(root, kW, kH);

	setNativeAllocationLimit(0);
	box.style().width(21);  // any style change lays the tree out again
	Tree::instance().markDisplayListDirty();
	Tree::instance().node(root.id()).render.dirty = true;
	document.refresh(root, kW, kH);
	if (presentedPixelAt(5, 5) == blank) {
		std::fprintf(stderr, "FAIL: the box did not draw once memory was back\n");
		return EXIT_FAILURE;
	}
	std::fprintf(stderr, "render out of memory: ok\n");
	return EXIT_SUCCESS;
}
