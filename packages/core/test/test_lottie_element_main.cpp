// The <lottie> element against the committed golden programs: playback
// (loop, segments, queue, seek), its events, and the damage a frame change
// repaints.
#include "display.h"
#include "native_test_harness.h"
#include "ui/document.h"
#include "ui/internal.h"
#include "ui/lottie_element.h"
#include "ui/tree_internal.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace gea::framework::app::generated
{
void drainMicrotasks() {}
} // namespace gea::framework::app::generated

namespace gea::framework::graphics::generated
{
void __attribute__((weak)) ensureLinked() {}
} // namespace gea::framework::graphics::generated

using namespace gea::embedded::test;
using namespace gea::embedded::ui;

static std::string g_fixtures;
static std::map<std::string, std::vector<unsigned char>> g_assets;

extern "C" bool gea_embedded_asset_lookup(const char *path, const unsigned char **data, unsigned long *length)
{
	auto found = g_assets.find(path);
	if (found == g_assets.end()) {
		std::ifstream in(g_fixtures + "/" + path, std::ios::binary);
		if (!in) return false;
		found = g_assets.emplace(path, std::vector<unsigned char>{std::istreambuf_iterator<char>(in), {}}).first;
	}
	*data = found->second.data();
	*length = found->second.size();
	return true;
}

// The compiler's tuple record for `[from, to]`.
struct Segment {
	double gea_slot_0, gea_slot_1;
};
struct Options {
	std::optional<bool> queue;
};

static std::map<std::string, int> g_events;
static double g_lastFrame = -1;
static std::vector<std::string> g_markers;
static int g_now = 0;

static LottieElement mountLottie(const char *src, std::vector<std::pair<const char *, const char *>> attributes,
                                 const char *padding = nullptr)
{
	resetNativeHost();
	setNativeDisplaySize(200, 200);
	setViewportMetrics(200, 200, 1);
	g_events.clear();
	g_lastFrame = -1;
	g_markers.clear();
	g_now = 0;
	auto &document = Document::instance();
	auto root = document.createView();
	root.style().width(200);
	root.style().height(200);
	root.style().setProperty("align-items", "flex-start");
	// A dirty rect repaints over the old pixels: like any changing content,
	// the animation needs an opaque backdrop to erase its previous frame.
	root.style().backgroundColor(gea::framework::graphics::pixel::nativeColor(20, 20, 40));
	LottieElement node(document.createElement("lottie"));
	if (padding) node.style().setProperty("padding", padding);
	for (const auto &[name, value] : attributes) node.setAttribute(name, value);
	node.setAttribute("src", src);
	for (const char *type : {"ready", "error", "complete", "loopcompleted", "frame", "play", "pause", "stop", "marker"}) {
		node.addEventListener(type, [type](gea::framework::events::PointerEvent &event) {
			g_events[type]++;
			if (std::string(type) == "frame") g_lastFrame = event.currentFrame;
			if (std::string(type) == "marker") g_markers.push_back(event.detail);
		});
	}
	root.appendChild(node);
	document.mount(root, 200, 200);
	pumpFrame(g_now);
	return node;
}

static void advance(int ms)
{
	for (int end = g_now + ms; g_now < end;) {
		g_now = std::min(end, g_now + 16);
		pumpFrame(g_now);
	}
}

static void testAutoplayCompletes()
{
	auto node = mountLottie("heart.bin", {{"autoplay", "true"}});
	const Node &n = Tree::instance().node(node.id());
	assert(n.layout.width == 160 && n.layout.height == 160);  // the program's own size
	assert(g_events["ready"] == 1 && g_events["play"] == 1);
	assert(node.state() == "playing");
	assert(node.playableFrames() == 48);
	advance(1000);
	assert(node.state() == "playing" && g_events["complete"] == 0);
	advance(1000);  // 48 frames at 30 fps take 1.6 s
	assert(node.state() == "completed");
	assert(g_events["complete"] == 1 && g_events["loopcompleted"] == 0);
	assert(g_lastFrame == 47);
	advance(500);
	assert(g_events["complete"] == 1);
	std::puts("autoplay completes: ok");
}

static void testLoopCount()
{
	auto node = mountLottie("loader.bin", {{"autoplay", "true"}, {"loop", "2"}});
	advance(5000);  // two repeats after the first play: 3 x 2 s
	assert(node.state() == "playing");
	advance(1200);
	assert(node.state() == "completed");
	assert(g_events["loopcompleted"] == 2 && g_events["complete"] == 1);

	node = mountLottie("loader.bin", {{"autoplay", "true"}, {"loop", "true"}});
	advance(7000);
	assert(node.state() == "playing" && g_events["loopcompleted"] == 3 && g_events["complete"] == 0);
	std::puts("loop count: ok");
}

static void testSegmentsAndQueue()
{
	auto node = mountLottie("heart.bin", {});
	assert(node.state() == "stopped" && g_events["play"] == 0);
	node.playSegments(Segment{12, 47});
	assert(node.state() == "playing" && node.playableFrames() == 35);  // the end is exclusive
	advance(1000);
	const Options queue{true};
	node.playSegments(Segment{0, 11}, &queue);
	advance(300);  // frames 12-46 end at 1.17 s, then 0-10 play
	assert(node.state() == "playing" && g_events["complete"] == 0);
	advance(400);
	assert(node.state() == "completed" && g_events["complete"] == 1);
	assert(g_lastFrame == 10);
	assert(g_markers.size() == 2 && g_markers[0] == "burst");  // entering 12, then the marker range at 0

	// Not playing: a queued segment starts at once.
	node.playSegments(std::vector<Segment>{{20, 30}}, &queue);
	assert(node.state() == "playing" && node.playableFrames() == 10);
	std::puts("segments and queue: ok");
}

static void testSeekAndControls()
{
	auto node = mountLottie("heart.bin", {{"autoplay", "true"}, {"loop", "true"}});
	advance(200);
	node.seek(30);
	assert(node.state() == "paused");
	advance(16);  // events reach listeners on the next frame
	assert(g_events["pause"] == 1);
	node.seek("burst");
	node.play();
	advance(100);
	assert(node.state() == "playing" && g_lastFrame >= 12 && g_lastFrame <= 16);
	node.pause();
	node.setDirection("reverse");
	node.stop();  // back to the start of the segment in play direction: frame 47
	advance(16);
	assert(node.state() == "stopped" && g_events["stop"] == 1);
	node.setSpeed(2);
	node.setLoop(false);
	node.play();
	advance(900);  // 48 frames at 60 fps, backwards
	assert(node.state() == "completed" && g_lastFrame == 0);
	std::puts("seek and controls: ok");
}

static void testLiveAttributes()
{
	auto node = mountLottie("heart.bin", {{"segment-from", "12"}, {"segment-to", "23"}});
	assert(node.playableFrames() == 11);
	node.setAttribute("autoplay", "true");
	assert(node.state() == "playing");
	node.setAttribute("speed", "0.5");
	advance(700);  // 11 frames at 15 fps take 0.73 s
	assert(node.state() == "playing");
	advance(300);
	assert(node.state() == "completed" && g_lastFrame == 22);
	node.removeAttribute("segment-to");
	assert(node.playableFrames() == 36);
	node.seek(3);  // counts from the segment start, frame 12
	advance(16);
	assert(node.state() == "paused" && g_lastFrame == 15);
	std::puts("live attributes: ok");
}

static void testErrorAndNoListeners()
{
	auto node = mountLottie("missing.bin", {{"autoplay", "true"}});
	assert(node.state() == "error" && g_events["error"] == 1 && g_events["ready"] == 0);
	node.play();  // nothing to play
	advance(100);

	// Events with no listener attached are dropped quietly.
	resetNativeHost();
	auto &document = Document::instance();
	auto root = document.createView();
	LottieElement quiet(document.createElement("lottie"));
	quiet.setAttribute("autoplay", "");
	quiet.setAttribute("src", "check.bin");
	root.appendChild(quiet);
	document.mount(root, 200, 200);
	for (int t = 0; t < 2000; t += 16) pumpFrame(t);
	assert(quiet.state() == "completed");
	std::puts("error and no listeners: ok");
}

static std::vector<gea::framework::graphics::pixel::native_t> snapshot()
{
	std::vector<gea::framework::graphics::pixel::native_t> pixels;
	for (int y = 0; y < 160; y++)
		for (int x = 0; x < 160; x++) pixels.push_back(displayPixelAt(x, y));
	return pixels;
}

static void testSubframes()
{
	auto node = mountLottie("heart.bin", {});
	node.seek(12);
	advance(16);
	const auto first = snapshot();
	node.play();
	advance(16);  // establish the clock
	const int events = g_events["frame"];
	advance(16);  // frame 12.48
	const auto between = snapshot();
	assert(first != between && g_events["frame"] == events);
	node.pause();
	advance(48);
	assert(snapshot() == between);
	node.setDirection("reverse");
	node.play();
	advance(16);
	assert(snapshot() == between);
	advance(16);
	assert(snapshot() == first);
	node.seek(13);
	advance(16);
	assert(snapshot() != between);
	std::puts("display-rate sampling: ok");
}

static void testAuthoredCadence()
{
	// Keep effective playback at 30 fps to isolate the asset's own rate.
	mountLottie("heart.bin", {});
	for (float fps : {5.f, 10.f, 15.f, 24.f, 29.97f, 30.f, 60.f}) {
		const auto name = std::to_string(fps) + ".bin";
		auto &asset = g_assets[name] = g_assets.at("heart.bin");
		std::memcpy(asset.data() + 8, &fps, sizeof(fps));
		auto node = mountLottie(name.c_str(), {});
		node.seek(12);
		node.setSpeed(30.0 / fps);
		node.play();
		advance(16);
		const auto first = snapshot();
		advance(16);
		assert((snapshot() != first) == (fps >= 30));
		advance(18);
		assert(snapshot() != first);
	}
	std::puts("authored cadence: ok");
}

static void testDamage()
{
	auto node = mountLottie("heart.bin", {});
	node.seek(13);
	advance(50);
	const auto fresh = snapshot();
	assert(displayNonzeroPixelCount() > 0);

	node = mountLottie("heart.bin", {});
	node.seek(12);
	advance(50);
	const int before = flushPixelCount();
	node.seek(13);
	advance(20);
	const int repainted = flushPixelCount() - before;
	std::printf("frame 12 -> 13 repainted %d px of %d\n", repainted, 160 * 160);
	assert(repainted > 0 && repainted < 160 * 160);
	assert(snapshot() == fresh);  // the partial repaint leaves nothing of frame 12

	// Frames stored as "same as previous" repaint nothing.
	node.seek(2);
	advance(20);
	const int idle = flushPixelCount();
	node.seek(5);
	advance(20);
	assert(flushPixelCount() == idle);
	std::puts("damage: ok");
}

// The animation draws inside padding, at the program's own size, as an <img> does.
static void testPadding()
{
	auto node = mountLottie("heart.bin", {}, "10px");
	node.seek(13);
	advance(50);
	const Node &n = Tree::instance().node(node.id());
	assert(n.layout.width == 180 && n.layout.height == 180);
	const auto backdrop = displayPixelAt(195, 195);
	int inkInPadding = 0, inkInside = 0;
	for (int y = 0; y < 180; y++)
		for (int x = 0; x < 180; x++) {
			const bool inside = x >= 10 && x < 170 && y >= 10 && y < 170;
			if (displayPixelAt(x, y) == backdrop) continue;
			(inside ? inkInside : inkInPadding)++;
		}
	assert(inkInside > 0 && inkInPadding == 0);

	// Matches the unpadded frame shifted by the padding.
	const auto padded = [&] {
		std::vector<gea::framework::graphics::pixel::native_t> pixels;
		for (int y = 10; y < 170; y++)
			for (int x = 10; x < 170; x++) pixels.push_back(displayPixelAt(x, y));
		return pixels;
	}();
	node = mountLottie("heart.bin", {});
	node.seek(13);
	advance(50);
	assert(snapshot() == padded);
	std::puts("padding: ok");
}

// A negative speed plays backward, as lottie-web's setSpeed(-1).
static void testNegativeSpeed()
{
	auto node = mountLottie("heart.bin", {{"autoplay", "true"}, {"speed", "-1"}});
	advance(100);
	assert(g_lastFrame > 40);
	advance(1700);
	assert(node.state() == "completed" && g_lastFrame == 0);

	// Turning around mid-play keeps the frame on screen.
	node = mountLottie("heart.bin", {{"autoplay", "true"}});
	advance(500);
	const double at = g_lastFrame;
	node.setSpeed(-1);
	advance(200);
	assert(g_lastFrame < at && g_lastFrame > at - 10);
	std::puts("negative speed: ok");
}

// A stopped animation shows its first frame without a `frame` event.
static void testNoFrameEventUntilPlayback()
{
	auto node = mountLottie("heart.bin", {});
	advance(200);
	assert(node.state() == "stopped" && g_events["frame"] == 0);
	node.seek(5);
	advance(16);
	assert(g_events["frame"] == 1 && g_lastFrame == 5);
	std::puts("no frame event until playback: ok");
}

int main(int argc, char **argv)
{
	g_fixtures = argc > 1 ? argv[1] : "fixtures/lottie";
	testAutoplayCompletes();
	testLoopCount();
	testSegmentsAndQueue();
	testSeekAndControls();
	testLiveAttributes();
	testErrorAndNoListeners();
	testSubframes();
	testAuthoredCadence();
	testDamage();
	testPadding();
	testNegativeSpeed();
	testNoFrameEventUntilPlayback();
	return 0;
}
