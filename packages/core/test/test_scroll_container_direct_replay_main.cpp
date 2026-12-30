// A scrolling page with an animated child keeps direct dirty-region replay (and,
// built with GEA_EMBEDDED_DISPLAY_FUSE_REPLAY_FLUSH, the fused flush), and its
// output matches a full repaint. The scrollbar thumb lies outside every node's
// command range, so a change that touches the thumb must still repaint it.
#include "display.h"
#include "canvas.h"
#include "native_test_harness.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/refresh_perf.h"
#include "ui/tree_state.h"
#include <cstdio>
#include <cstdlib>
#include <vector>
namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }
using namespace gea::embedded::ui;
using namespace gea::embedded::test;

static constexpr int kW = 80;
static constexpr int kH = 80;

static std::vector<std::uint16_t> presented()
{
	std::vector<std::uint16_t> result;
	for (int y = 0; y < kH; ++y)
		for (int x = 0; x < kW; ++x) result.push_back(presentedPixelAt(x, y));
	return result;
}

static int failures = 0;
static void check(bool ok, const char *what)
{
	if (ok) return;
	std::fprintf(stderr, "[test_scroll_container_direct_replay] FAIL: %s\n", what);
	++failures;
}

// The scrollbar thumb: 4 px wide, 6 px in from the right edge (x 70..73), the
// LVGL default-theme geometry recordScrollbar draws.
static constexpr int kThumbX = kW - 6 - 4 + 1;

// Row 1 (relative) slides through `lefts`. With width `rowWidth` it stays clear of
// the thumb (x 70..73) or reaches over it.
static void run(int rowWidth, const int (&lefts)[4], bool expectDirect)
{
	resetNativeHost();
	setNativeDisplaySize(kW, kH);
	auto &document = Document::instance();
	auto root = document.createView();
	root.style().setProperty("display", "block");
	root.style().width(kW); root.style().height(kH);
	root.style().backgroundColor(0);
	auto page = document.createView();
	page.style().setProperty("display", "block");
	page.style().width(kW); page.style().height(kH);
	page.style().setProperty("overflow-y", "scroll");
	root.appendChild(page);
	std::vector<decltype(root)> rows;
	for (int i = 0; i < 4; ++i) {
		auto row = document.createView();
		row.style().setProperty("display", "block");
		row.style().width(i == 1 ? rowWidth : 60); row.style().height(30);
		row.style().setProperty("position", "relative");
		row.style().setProperty("margin-bottom", "10px");
		row.style().backgroundColor(i % 2 ? 0xf800 : 0x07e0);
		page.appendChild(row);
		rows.push_back(row);
	}
	document.mount(root, kW, kH);
	document.refresh(root, kW, kH);
	const std::uint16_t thumb = presentedPixelAt(kThumbX, 10);
	check(thumb != 0 && thumb != 0x07e0 && thumb != 0xf800, "scrollbar thumb is drawn");

	for (int frame = 0; frame < 4; ++frame) {
		refreshPerfStatsReset();
		rows[1].style().left(lefts[frame]);
		document.refresh(root, kW, kH);
		const auto perf = refreshPerfStatsRead();
		if (expectDirect)
			check(perf.treeDirectReplayCalls > 0, "a change clear of the thumb uses direct replay");
		const auto incremental = presented();
		check(presentedPixelAt(kThumbX, 10) == thumb, "thumb survives the incremental frame");
		Tree::instance().markDisplayListDirty();
		Tree::instance().node(root.id()).render.dirty = true;
		document.refresh(root, kW, kH);
		check(presented() == incremental, "incremental frame matches a full repaint");
	}
}

static void recordedEmptyRange()
{
	resetNativeHost();
	setNativeDisplaySize(kW, kH);
	auto &doc = Document::instance();
	auto root = doc.createView();
	root.style().width(kW); root.style().height(kH);
	auto wrapper = doc.createView();
	wrapper.style().width(30); wrapper.style().height(20);
	auto child = doc.createView();
	child.style().width(14); child.style().height(14);
	child.style().backgroundColor(0x07e0);
	wrapper.appendChild(child);
	root.appendChild(wrapper);
	doc.mount(root, kW, kH);
	doc.refresh(root, kW, kH);
	auto &list = DisplayList::instance();
	check(list.nodeCommandCount(wrapper.id()) == 0, "wrapper has no paint of its own");
	check(list.rerecordNodeCommands(wrapper.id()), "first empty recording retains the wrapper");
	check(list.rerecordNodeCommands(wrapper.id()), "second empty recording is still local");
	wrapper.style().backgroundColor(0xf800);
	check(!list.rerecordNodeCommands(wrapper.id()), "new paint still requires insertion in draw order");
}

static void translatedGroup(bool nested = false, bool childFirst = false)
{
	resetNativeHost();
	setNativeDisplaySize(kW, kH);
	auto &document = Document::instance();
	auto root = document.createView();
	root.style().width(kW); root.style().height(kH);
	root.style().backgroundColor(0);
	auto first = document.createView();
	auto second = document.createView();
	auto panel = childFirst ? second : first;
	auto tile = childFirst ? first : second;
	panel.style().width(32); panel.style().height(40);
	panel.style().backgroundColor(0xf800);
	panel.style().translateX(6);
	tile.style().width(11); tile.style().height(14);
	tile.style().backgroundColor(0x07e0);
	for (auto corner : {Property::BorderRadiusTopLeft, Property::BorderRadiusTopRight,
	                    Property::BorderRadiusBottomLeft, Property::BorderRadiusBottomRight})
		Tree::instance().setStyle(tile.id(), corner, 4);
	if (nested) tile.style().setProperty("transform", "translateY(3px) scale(0.75)");
	panel.appendChild(tile);
	root.appendChild(panel);
	document.mount(root, kW, kH);
	document.refresh(root, kW, kH);
	for (int x : {12, 21, 8, 84, 18}) {
		const auto before = DisplayList::instance().recordSerial();
		panel.style().translateX(x);
		if (nested && x == 21) tile.style().setProperty("transform", "translateY(8px) scale(0.9)");
		document.refresh(root, kW, kH);
		if (x == 12 || x == 21 || x == 8)
			check(DisplayList::instance().recordSerial() == before, "a flat group translation retains the list");
		const auto incremental = presented();
		Tree::instance().markDisplayListDirty();
		Tree::instance().node(root.id()).render.dirty = true;
		document.refresh(root, kW, kH);
		check(presented() == incremental, "translated descendants match full replay, including re-entry");
	}
}

// Two downscaled, partially overlapping images with separate alpha scopes.
// The second layer must replace the first wherever their footprints overlap.
#ifdef GEA_TEST_RETAINED_RASTER
namespace gea::embedded::ui {
void warmTranslatedLayer(int, int, bool (*)(TreeState &, int, int));
bool streamTranslatedLayer(int, int, const gea::platform::display::DisplayFlushRect &);
bool streamRetainedBands(const DisplayReplayRegion &, const gea::platform::display::DisplayFlushRect *);
bool tryStreamImageRegions(const DisplayReplayRegion *, int, const gea::platform::display::DisplayFlushRect *, int);
}
static std::vector<std::uint16_t> streamed;
static bool deferBand;
static void (*pendingBand)(void *, int, int);
static void *bandContext;
static int firstRow, lastRow;
extern "C" bool gea_render_parallel_submit(void (*paint)(void *, int, int), void *context, int first, int last)
{
	if (!deferBand) return false;
	check(!pendingBand, "only one band in flight");
	pendingBand = paint;
	bandContext = context;
	firstRow = first;
	lastRow = last;
	return true;
}
extern "C" void gea_render_parallel_wait()
{
	if (pendingBand) {
		auto paint = pendingBand;
		pendingBand = nullptr;
		paint(bandContext, firstRow, lastRow);
	}
}
extern "C" void gea_display_flush_retained(const gea::platform::display::DisplayFlushRect *window, int,
                                           gea::platform::display::DisplayStreamRasterFn draw, void *ctx)
{
	const int width = window->x1 + 1;
	streamed.assign(width * 128, 0);
	for (int y = 0; y < 128; y += 13)
		draw(streamed.data() + y * width, width, std::min(13, 128 - y), 0, y, ctx);
}
#endif

static void compositedImageRows()
{
	resetNativeHost();
	setNativeDisplaySize(192, 128);
	auto &list = DisplayList::instance();
	list.clear();
	auto *canvas = gea::platform::display::Display::canvas();
	canvas->resetClip();
	canvas->setGlobalAlpha(255);
	std::vector<std::uint16_t> image(160*160);
	for (int i=0; i<160*160; ++i) image[i] = static_cast<std::uint16_t>(i*3217);
	auto append = [&](DisplayCommandType type, int x, int y, int w, int h) {
		auto *c = list.append();
		*c = DisplayCommand{};
		c->type = type;
		c->bx = x; c->by = y; c->bw = w; c->bh = h;
		return c;
	};
	append(DisplayCommandType::FillRect,0,0,192,128)->fill = {0,0,192,128,0x86a8};
	for (int x : {-11, 80}) {
		auto *art = append(DisplayCommandType::BlitImageScaled,x,7,111,113);
		art->scaledBlit = {{image.data(),nullptr,nullptr},160,160,static_cast<int16_t>(x),7,111,113,0,0,0,0};
		append(DisplayCommandType::SetAlpha,0,0,192,128)->alpha.alpha = x<0 ? 89 : 137;
		append(DisplayCommandType::FillRect,x,7,111,113)->fill = {static_cast<int16_t>(x),7,111,113,0x0187};
		append(DisplayCommandType::SetAlpha,0,0,192,128)->alpha.alpha = 255;
	}
	list.replay();
	std::vector<std::uint16_t> expected(canvas->pixels(),canvas->pixels()+192*128);
	canvas->fillRectOpaque(5,3,179,117,0);
	const DisplayReplayRegion region{5,3,183,119,-1};
	list.replayDirectDirtyRegions(&region,1);
	check(std::equal(expected.begin(),expected.end(),canvas->pixels()), "scaled image spans match full replay at every pixel");
#ifdef GEA_TEST_RETAINED_RASTER
	canvas->fillRectOpaque(5,3,179,117,0);
	const gea::platform::display::DisplayFlushRect window{0,0,191,127};
	check(tryStreamImageRegions(&region,1,&window,1), "image spans use the staged raster");
	check(expected == streamed, "all DMA rows including padding match full replay");
	check(std::equal(expected.begin(),expected.end(),canvas->pixels()), "retained image matches DMA");
	const DisplayReplayRegion strips[] = {{0,0,81,127,-1},{104,12,191,119,-1}};
	const gea::platform::display::DisplayFlushRect windows[] = {{0,0,81,127},{104,12,191,119}};
	canvas->fillRectOpaque(0,0,82,128,0);
	canvas->fillRectOpaque(104,12,88,108,0);
	check(tryStreamImageRegions(strips,2,windows,2), "nearby scaled images stream together");
	check(expected == streamed, "joining image windows preserves the intervening pixels");
	check(std::equal(expected.begin(),expected.end(),canvas->pixels()), "joined image frames remain readable");

	// Adjacent and overlapping opaque fills share the image transfer path.
	// Include gaps, a clipped edge and a final span that reverses paint order.
	for (bool reverse : {false, true}) {
		list.clear();
		append(DisplayCommandType::FillRect,0,0,192,128)->fill = {0,0,192,128,0x86a8};
		append(DisplayCommandType::FillRect,-12,8,98,94)->fill = {-12,8,98,94,0x67dc};
		append(DisplayCommandType::FillRect,78,3,58,115)->fill = {78,3,58,115,0x1245};
		append(DisplayCommandType::FillRect,144,14,60,106)->fill = {144,14,60,106,0x2345};
		if (reverse) append(DisplayCommandType::FillRect,30,15,104,75)->fill = {30,15,104,75,0x13ba};
		list.replay();
		expected.assign(canvas->pixels(), canvas->pixels()+192*128);
		canvas->fillRectOpaque(5,3,179,117,0);
		check(tryStreamImageRegions(&region,1,&window,1), "opaque rectangles stream directly");
		check(expected == streamed, "staged rectangles preserve paint order and gaps");
		check(std::equal(expected.begin(),expected.end(),canvas->pixels()), "retained rectangles match transfer");
	}
	// Render a layered frame into odd-height transfer bands. The opaque
	// image hides part of the radial layer, but the translucent one does not.
	setNativeDisplaySize(320, 128);
	canvas = gea::platform::display::Display::canvas();
	canvas->resetClip();
	const DisplayReplayRegion full{0,0,319,127,-1};
	const gea::platform::display::DisplayFlushRect screen{0,0,319,127};
	for (int opacity : {255, 113}) {
		list.clear();
		append(DisplayCommandType::FillRect,0,0,320,128)->fill = {0,0,320,128,0x86a8};
		auto *glow = append(DisplayCommandType::FillRadialGradient,80,0,160,128);
		glow->radialGradient = {80,0,160,128,0,0,0,0,500,500,500,500,0xf5c1,0,1000,0,178,0};
		append(DisplayCommandType::SetAlpha,0,0,320,128)->alpha.alpha = opacity;
		append(DisplayCommandType::PushClip,109,23,70,83)->clip = {109,23,70,83,-1};
		auto *cover = append(DisplayCommandType::BlitImageScaled,91,16,97,96);
		cover->scaledBlit = {{image.data(),nullptr,nullptr},160,160,91,16,97,96,0,0,0,0};
		append(DisplayCommandType::PopClip,0,0,320,128);
		append(DisplayCommandType::SetAlpha,0,0,320,128)->alpha.alpha = 255;
		list.replay();
		expected.assign(canvas->pixels(), canvas->pixels()+320*128);
		canvas->fillRectOpaque(0,0,320,128,0);
		deferBand = true;
		check(streamRetainedBands(full, &screen), "stream a layered background");
		deferBand = false;
		check(expected == streamed, "gradient, opacity and dither match full replay");
		check(std::equal(expected.begin(),expected.end(),canvas->pixels()), "retained layers match transfer");
	}
#endif
	list.clear();
}

#ifdef GEA_TEST_RETAINED_RASTER
static void translatedLayerRows()
{
	resetNativeHost();
	setNativeDisplaySize(320, 128);
	auto &doc = Document::instance();
	auto root = doc.createView();
	root.style().width(320); root.style().height(128);
	root.style().backgroundColor(0x781f);
	root.style().setProperty("overflow", "hidden");
	auto panel = doc.createView();
	panel.style().width(240); panel.style().height(128);
	panel.style().setProperty("position", "absolute");
	panel.style().left(80);
	panel.style().backgroundColor(0x07e0);
	panel.style().setProperty("transform", "translateX(42px)");
	auto mark = doc.createView();
	mark.style().setProperty("position", "absolute");
	mark.style().left(170); mark.style().top(15);
	mark.style().width(52); mark.style().height(95);
	mark.style().backgroundColor(0xffff);
	panel.appendChild(mark);
	root.appendChild(panel);
	doc.mount(root, 320, 128);
	doc.refresh(root, 320, 128);
	auto *canvas = gea::platform::display::Display::canvas();
	std::vector<std::uint16_t> before(canvas->pixels(), canvas->pixels() + 320 * 128);
	panel.style().setProperty("transform", "translateX(11px)");
	Tree::instance().markDisplayListDirty();
	doc.refresh(root, 320, 128);
	std::vector<std::uint16_t> expected(canvas->pixels(), canvas->pixels() + 320 * 128);
	std::copy(before.begin(), before.end(), canvas->pixels());
	const gea::platform::display::DisplayFlushRect window{91, 0, 319, 127};
	check(streamTranslatedLayer(panel.id(), -31, window), "opaque translated layer reuses visible rows");
	check(streamed == expected, "translated rows, new ink and left padding match full replay");
	check(std::equal(expected.begin(), expected.end(), canvas->pixels()), "retained translated rows match full replay");
	// Prepare the same commands completely offscreen. Each pass is
	// shorter than a frame and must leave the visible surface untouched.
	auto &list = DisplayList::instance();
	list.translateSubtreeCommands(panel.id(), 229, 0, true);
	for (int k = 0; k < 6; ++k)
		warmTranslatedLayer(320, 128, +[](TreeState &, int, int) { return true; });
	list.translateSubtreeCommands(panel.id(), -229, 0, true);
	check(std::equal(expected.begin(), expected.end(), canvas->pixels()), "preparing hidden layer preserved visible pixels");
	std::copy(before.begin(), before.end(), canvas->pixels());
	check(streamTranslatedLayer(panel.id(), -31, window), "reveal a prepared layer");
	check(streamed == expected, "prepared pixels match full repaint");
	panel.style().set(Property::Opacity, 128);
	check(!streamTranslatedLayer(panel.id(), -31, window), "translucent layers cannot reuse the previous backdrop");
}

static void delayedLowerBand()
{
	resetNativeHost();
	setNativeDisplaySize(320, 128);
	auto &document = Document::instance();
	auto root = document.createView();
	root.style().width(320); root.style().height(128);
	root.style().backgroundColor(0x781f);
	auto panel = document.createView();
	panel.style().width(218); panel.style().height(97);
	panel.style().backgroundColor(0x07e0);
	root.appendChild(panel);
	document.mount(root, 320, 128);
	document.refresh(root, 320, 128);
	auto *canvas = gea::platform::display::Display::canvas();
	std::vector<std::uint16_t> expected(canvas->pixels(), canvas->pixels() + 320 * 128);
	const DisplayReplayRegion region{0, 0, 319, 127, -1};
	const gea::platform::display::DisplayFlushRect window{0, 0, 319, 127};
	canvas->fillRectOpaque(0, 0, 320, 128, 0);
	deferBand = true;
	check(streamRetainedBands(region, &window), "stream a retained frame in bands");
	deferBand = false;
	check(!pendingBand && expected == streamed, "join before reading a DMA strip crossing the band boundary");
}
#endif

int main()
{
#ifdef GEA_TEST_RETAINED_RASTER
	delayedLowerBand();
	translatedLayerRows();
#endif
	compositedImageRows();
	recordedEmptyRange();
	translatedGroup();
	translatedGroup(true);
	translatedGroup(true, true);
	run(50, {5, 10, 0, 8}, GEA_EMBEDDED_UI_REFRESH_PERF != 0);
	run(70, {10, 4, 10, 0}, false);
	if (failures) return EXIT_FAILURE;
	std::puts("PASS: scroll containers keep direct replay clear of the scrollbar, and match a full repaint");
	return EXIT_SUCCESS;
}
