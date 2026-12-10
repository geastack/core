// The lottie-jsx example compiled through the device pipeline: the loader
// autoplays and loops, the like row plays the heart's [12, 48] segment and the
// save row the check's [0, 45], each against the embedded compiled programs.
#include "native_test_harness.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "pixel.h"
#include "ui/lottie_element.h"
#include "ui/tree_internal.h"

extern void __gea_top_level();

using namespace gea::embedded::test;
using namespace gea::embedded::ui;

namespace {

constexpr int kWidth = 410;
constexpr int kHeight = 502;

struct Seen {
	std::map<std::string, int> events;
	std::vector<int> frames;
};

std::map<int, Seen> g_seen;
int g_now = 0;

void listen(int node)
{
	for (const char *type : {"ready", "error", "complete", "loopcompleted", "frame", "play", "pause", "stop", "marker"}) {
		NodeHandle(node).addEventListener(type, [node, type](gea::framework::events::PointerEvent &event) {
			Seen &seen = g_seen[node];
			seen.events[type]++;
			if (std::string(type) == "frame") seen.frames.push_back(static_cast<int>(event.currentFrame));
		});
	}
}

void advance(int ms)
{
	for (const int end = g_now + ms; g_now < end;) {
		g_now += 16;
		pumpFrame(g_now);
	}
}

void writePpm(const char *name)
{
	const char *dir = std::getenv("GEA_LOTTIE_EXAMPLE_PPM_DIR");
	if (!dir) return;
	const std::string path = std::string(dir) + "/" + name;
	FILE *file = std::fopen(path.c_str(), "wb");
	if (!file) return;
	std::fprintf(file, "P6\n%d %d\n255\n", kWidth, kHeight);
	for (int y = 0; y < kHeight; y++) {
		for (int x = 0; x < kWidth; x++) {
			int r, g, b;
			gea::framework::graphics::pixel::unpackRgb565(displayPixelAt(x, y), &r, &g, &b);
			const unsigned char rgb[3] = {static_cast<unsigned char>(r << 3), static_cast<unsigned char>(g << 2),
			                              static_cast<unsigned char>(b << 3)};
			std::fwrite(rgb, 1, 3, file);
		}
	}
	std::fclose(file);
	std::printf("wrote %s\n", path.c_str());
}

void report(const char *label, int node)
{
	const Seen &seen = g_seen[node];
	std::printf("%s: state=%s frame events=%zu", label, LottieElement(NodeHandle(node)).state().c_str(), seen.frames.size());
	if (!seen.frames.empty()) std::printf(" first=%d last=%d", seen.frames.front(), seen.frames.back());
	for (const auto &[type, count] : seen.events) std::printf(" %s=%d", type.c_str(), count);
	std::printf("\n");
}

}  // namespace

int main()
{
	resetNativeHost();
	setNativeDisplaySize(kWidth, kHeight);
	__gea_top_level();

	const std::vector<int> lotties = nodesWithType(NodeType::Lottie);
	assert(lotties.size() == 3);
	const int loader = lotties[0], heart = lotties[1], check = lotties[2];
	for (int node : lotties) listen(node);
	pumpFrame(g_now);

	// Every program loaded, at its compiled size scaled into the 100 px box.
	for (int node : lotties) {
		assert(LottieElement(NodeHandle(node)).state() != "error");
		assert(Tree::instance().node(node).layout.width == 100);
	}

	// The loader autoplays and loops: 60 frames at 30 fps, three passes.
	advance(6200);
	report("loader", loader);
	assert(LottieElement(NodeHandle(loader)).state() == "playing");
	assert(g_seen[loader].events["loopcompleted"] >= 2 && g_seen[loader].events["complete"] == 0);
	assert(LottieElement(NodeHandle(heart)).state() == "stopped" && g_seen[heart].events["play"] == 0);

	// Like: the row's click plays [12, 48), 36 frames.
	assert(dispatchClick(Tree::instance().node(heart).parent));
	advance(600);
	report("heart mid", heart);
	assert(LottieElement(NodeHandle(heart)).state() == "playing");
	assert(g_seen[heart].frames.back() > 12 && g_seen[heart].frames.back() < 47);
	assert(firstNodeWithText("Liked", true) >= 0);
	writePpm("like-mid.ppm");
	advance(800);
	report("heart end", heart);
	assert(LottieElement(NodeHandle(heart)).state() == "completed" && g_seen[heart].frames.back() == 47);
	assert(g_seen[heart].events["complete"] == 1);
	writePpm("like-end.ppm");

	// Save: [0, 45) on the check, whose complete subscription sets the status.
	assert(dispatchClick(Tree::instance().node(check).parent));
	advance(1700);
	report("check", check);
	assert(LottieElement(NodeHandle(check)).state() == "completed" && g_seen[check].frames.back() == 44);
	assert(firstNodeWithText("Saved", true) >= 0);
	writePpm("saved.ppm");

	std::puts("PASS lottie-jsx example: loader loops, like and save play their segments");
	return 0;
}
