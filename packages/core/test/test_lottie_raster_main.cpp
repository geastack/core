// Draws every Lottie fixture frame with lottie_player.cpp and compares it with
// lottie-web's own frame (rendered into the output dir by
// lottie-reference-frames.mjs), then checks placement, clip, alpha, dirty
// marking and allocation failure. Given a fixture name it instead draws that
// fixture full screen and prints its scratch memory and time per frame.
#include "canvas.h"
#include "lottie_player.h"
#include "ui/svg_geometry.h"

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <new>
#include <string>
#include <vector>

// Every heap allocation is counted. While g_allowedAllocations is not
// negative, that many more succeed and the rest fail.
std::size_t g_allocations = 0;
int g_allowedAllocations = -1;
bool g_allocationFailed = false;

void *operator new(std::size_t size)
{
	if (g_allowedAllocations == 0) {
		g_allocationFailed = true;
		throw std::bad_alloc();
	}
	if (g_allowedAllocations > 0) g_allowedAllocations--;
	g_allocations++;
	if (void *p = std::malloc(size ? size : 1)) return p;
	throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }

using gea::framework::graphics::Canvas;
using gea::framework::lottie::Program;
namespace pixel = gea::framework::graphics::pixel;
namespace lottie = gea::framework::lottie;

namespace {

std::string g_fixtures;
std::string g_out;

struct Rgb {
	int r, g, b;  // RGB565 channel values
};

struct Image {
	int width, height;
	std::vector<std::uint16_t> pixels;
	Canvas canvas;

	Image(int w, int h, std::uint16_t background = 0) : width(w), height(h), pixels(static_cast<std::size_t>(w) * h)
	{
		canvas.bindPixels(pixels.data(), w, h);
		canvas.clear(background);
		canvas.resetDirty();
	}
	Rgb at(int x, int y) const
	{
		Rgb c;
		pixel::unpackRgb565(pixels[static_cast<std::size_t>(y) * width + x], &c.r, &c.g, &c.b);
		return c;
	}
};

struct Box {
	int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;  // inclusive
	void add(int x, int y)
	{
		x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
	}
};

void fail(const char *what)
{
	std::fprintf(stderr, "[test_lottie_raster] %s\n", what);
	std::exit(1);
}

std::vector<std::uint8_t> readFile(const std::string &path)
{
	std::ifstream in(path, std::ios::binary);
	return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

bool differs(Rgb a, Rgb b)
{
	return std::abs(a.r - b.r) > 2 || std::abs(a.g - b.g) > 2 || std::abs(a.b - b.b) > 2;
}

// The reference PNG composited over black, in RGB565 channel values.
std::vector<Rgb> loadReference(const std::string &path, int width, int height)
{
	int w, h, n;
	unsigned char *rgba = stbi_load(path.c_str(), &w, &h, &n, 4);
	if (!rgba || w != width || h != height) fail(("bad reference " + path).c_str());
	std::vector<Rgb> out(static_cast<std::size_t>(w) * h);
	for (std::size_t i = 0; i < out.size(); i++) {
		const unsigned char *p = rgba + i * 4;
		const int a = p[3];
		out[i] = {(p[0] * a + 127) / 255 >> 3, (p[1] * a + 127) / 255 >> 2, (p[2] * a + 127) / 255 >> 3};
	}
	stbi_image_free(rgba);
	return out;
}

// Ours on the left, the reference on the right, for eyeballing.
void writeComparison(const std::string &path, const Image &ours, const std::vector<Rgb> &reference)
{
	FILE *file = std::fopen(path.c_str(), "wb");
	if (!file) return;
	std::fprintf(file, "P6\n%d %d\n255\n", ours.width * 2, ours.height);
	for (int y = 0; y < ours.height; y++) {
		for (int x = 0; x < ours.width * 2; x++) {
			const Rgb c = x < ours.width ? ours.at(x, y) : reference[static_cast<std::size_t>(y) * ours.width + x - ours.width];
			const unsigned char bytes[3] = {static_cast<unsigned char>(c.r << 3), static_cast<unsigned char>(c.g << 2),
			                                static_cast<unsigned char>(c.b << 3)};
			std::fwrite(bytes, 1, 3, file);
		}
	}
	std::fclose(file);
}

Box inkBox(const Image &image, std::uint16_t background = 0)
{
	Box box;
	for (int y = 0; y < image.height; y++)
		for (int x = 0; x < image.width; x++)
			if (image.pixels[static_cast<std::size_t>(y) * image.width + x] != background) box.add(x, y);
	return box;
}

long sumGreen(const Image &image)
{
	long sum = 0;
	for (int y = 0; y < image.height; y++)
		for (int x = 0; x < image.width; x++) sum += image.at(x, y).g;
	return sum;
}

struct Fixture {
	std::vector<std::uint8_t> bytes;
	Program program;

	explicit Fixture(const char *name) : bytes(readFile(g_fixtures + "/" + name + ".bin"))
	{
		if (!program.load(bytes.data(), static_cast<std::uint32_t>(bytes.size()))) fail("cannot load fixture");
	}
};

void compareGolden(const char *name, const char *referenceName = nullptr)
{
	Fixture fixture(name);
	const Program &program = fixture.program;
	const int w = program.width(), h = program.height();
	double total = 0.0, worst = 0.0;
	int worstFrame = 0;
	lottie::FrameCache cache;
	for (std::uint16_t f = 0; f < program.frameCount(); f++) {
		Image ours(w, h);
		lottie::drawFrame(ours.canvas, program, f, 0.0f, 0.0f, 1.0f);
		Image cached(w, h);
		auto box = lottie::prepareFrame(cache, program, f);
		const auto full = program.bounds(f);
		if (!full.empty() && (box.x0 > full.x0 || box.y0 > full.y0 || box.x1 < full.x1 || box.y1 < full.y1))
			fail("prepared damage misses the frame");
		lottie::drawFrame(cached.canvas, program, f, 0, 0, 1, cache.get());
		if (cached.pixels != ours.pixels) fail("prepared frame differs from direct drawing");
		char file[32];
		std::snprintf(file, sizeof file, "/%03d.png", f);
		const std::vector<Rgb> reference = loadReference(g_out + "/reference/" + (referenceName ? referenceName : name) + file, w, h);

		int different = 0;
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) different += differs(ours.at(x, y), reference[static_cast<std::size_t>(y) * w + x]);
		const double share = 100.0 * different / (w * h);
		total += share;
		if (share > worst) worst = share, worstFrame = f;
		if (f % 15 == 0) writeComparison(g_out + "/" + name + "-" + std::to_string(f) + ".ppm", ours, reference);
	}
	const double mean = total / program.frameCount();
	std::printf("%s: %d frames, mean %.3f%% differing pixels, worst %.3f%% (frame %d)\n", name, program.frameCount(), mean,
	            worst, worstFrame);
	if (mean > 1.0 || worst > 4.0) fail("golden frames differ from lottie-web");
}

// Scale 2 at an offset lands on twice the scale-1 ink box, shifted; offsets alone shift pixels exactly.
void checkPlacement(const Program &program, std::uint16_t frame)
{
	const int w = program.width(), h = program.height();
	Image plain(w, h);
	lottie::drawFrame(plain.canvas, program, frame, 0.0f, 0.0f, 1.0f);
	const Box base = inkBox(plain);

	Image scaled(w * 2 + 40, h * 2 + 40);
	lottie::drawFrame(scaled.canvas, program, frame, 30.0f, 10.0f, 2.0f);
	const Box big = inkBox(scaled);
	if (std::abs(big.x0 - (30 + base.x0 * 2)) > 2 || std::abs(big.y0 - (10 + base.y0 * 2)) > 2 ||
	    std::abs(big.x1 - (30 + base.x1 * 2 + 1)) > 2 || std::abs(big.y1 - (10 + base.y1 * 2 + 1)) > 2)
		fail("scale 2 at (30, 10) does not land on twice the scale-1 drawing");

	Image shifted(w + 20, h + 20);
	lottie::drawFrame(shifted.canvas, program, frame, 17.0f, 9.0f, 1.0f);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			if (differs(plain.at(x, y), shifted.at(x + 17, y + 9))) fail("an offset draw does not shift the pixels");
}

void checkClip(const Program &program, std::uint16_t frame)
{
	const std::uint16_t grey = pixel::fromRgb888(64, 64, 64);
	Image image(program.width(), program.height(), grey);
	const int cx = 30, cy = 40, cw = 50, ch = 45;
	image.canvas.pushClip(cx, cy, cw, ch);
	lottie::drawFrame(image.canvas, program, frame, 0.0f, 0.0f, 1.0f);
	bool insideChanged = false;
	for (int y = 0; y < image.height; y++) {
		for (int x = 0; x < image.width; x++) {
			const bool inside = x >= cx && x < cx + cw && y >= cy && y < cy + ch;
			const bool changed = image.pixels[static_cast<std::size_t>(y) * image.width + x] != grey;
			if (changed && !inside) fail("a pixel outside the clip changed");
			insideChanged |= changed;
		}
	}
	if (!insideChanged) fail("nothing was drawn inside the clip");
}

void checkGlobalAlpha(const Program &program, std::uint16_t frame)
{
	Image opaque(program.width(), program.height());
	lottie::drawFrame(opaque.canvas, program, frame, 0.0f, 0.0f, 1.0f);
	Image half(program.width(), program.height());
	half.canvas.setGlobalAlpha(128);
	lottie::drawFrame(half.canvas, program, frame, 0.0f, 0.0f, 1.0f);
	const double ratio = static_cast<double>(sumGreen(half)) / sumGreen(opaque);
	std::printf("global alpha 128: %.3f of the opaque frame's green\n", ratio);
	if (ratio < 0.46 || ratio > 0.54) fail("global alpha 128 does not halve the coverage");
}

void checkDirty(const Program &program, std::uint16_t frame)
{
	Image image(program.width(), program.height());
	lottie::drawFrame(image.canvas, program, frame, 0.0f, 0.0f, 1.0f);
	const Box ink = inkBox(image);
	int x0, y0, x1, y1;
	if (!image.canvas.dirty(&x0, &y0, &x1, &y1)) fail("drawing marked nothing dirty");
	if (x0 > ink.x0 || y0 > ink.y0 || x1 < ink.x1 || y1 < ink.y1) fail("the dirty box misses drawn pixels");
	if (x0 < ink.x0 - 1 || y0 < ink.y0 - 1 || x1 > ink.x1 + 1 || y1 > ink.y1 + 1) fail("the dirty box covers undrawn pixels");
}

// Each draw lets one more scratch buffer grow and fails the next allocation,
// walking through every allocation a draw makes. Failed ops are skipped, not
// fatal, and leave no state behind: the draws after them are whole. Runs
// first, while the scratch is still empty.
void checkAllocationFailure(const Program &program, std::uint16_t frame)
{
	int failures = 0;
	for (g_allocationFailed = true; g_allocationFailed; failures++) {
		if (failures > 200) fail("draws keep failing to allocate");
		Image failed(program.width(), program.height());
		g_allocationFailed = false;
		g_allowedAllocations = 1;
		lottie::drawFrame(failed.canvas, program, frame, 0.0f, 0.0f, 1.0f);
		g_allowedAllocations = -1;
	}
	Image after(program.width(), program.height());
	Image clean(program.width(), program.height());
	lottie::drawFrame(after.canvas, program, frame, 0.0f, 0.0f, 1.0f);
	lottie::drawFrame(clean.canvas, program, frame, 0.0f, 0.0f, 1.0f);
	std::printf("allocation failures survived: %d\n", failures - 1);
	if (inkBox(after).x1 < 0) fail("nothing was drawn after allocation failures");
	if (after.pixels != clean.pixels) fail("the draw after allocation failures differs");
}

// Two bands, as the renderer replays a large dirty region on two cores, add
// up to the whole frame: the clip reject drops no op either band needs.
void checkBands(const Program &program, std::uint16_t frame)
{
	const int w = program.width(), h = program.height();
	Image whole(w, h);
	lottie::drawFrame(whole.canvas, program, frame, 0.0f, 0.0f, 1.0f);
	// Reusing the prepared pose and SVG scratch must respect both display clips.
	lottie::FrameCache cache;
	lottie::prepareFrame(cache, program, frame);
	Image warm(w, h);
	for (int i = 0; i < 2; ++i)
		lottie::drawFrame(warm.canvas, program, frame, 0.0f, 0.0f, 1.0f, cache.get());
	Image bands(w, h);
	for (const int top : {0, h / 2}) {
		bands.canvas.pushClip(0, top, w, top ? h - top : h / 2);
		lottie::drawFrame(bands.canvas, program, frame, 0.0f, 0.0f, 1.0f, cache.get());
		bands.canvas.popClip();
	}
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			if (differs(whole.at(x, y), bands.at(x, y))) fail("two bands differ from the whole frame");
	Image moved(w, h), direct(w, h);
	lottie::drawFrame(moved.canvas, program, frame, 4, 7, .85f, cache.get());
	lottie::drawFrame(direct.canvas, program, frame, 4, 7, .85f);
	if (moved.pixels != direct.pixels) fail("stale SVG geometry after transform change");
}

// Clear just the reported damage and replay over the previous image. Compare
// every pixel including the untouched area, in both playback directions.
void checkPartialRepaint(const Program &program)
{
	const int w = program.width(), h = program.height();
	for (float scale : {1.f, .65f}) {
		Image partial(w, h), full(w, h);
		lottie::FrameCache cache;
		const int end = 2 * (program.frameCount() - 1);
		bool narrowed = false;
		for (int step = 0; step <= 2 * end; ++step) {
			const float frame = .5f * std::min(step, 2 * end - step);
			lottie::FrameDamage damage;
			auto bounds = lottie::prepareFrame(cache, program, frame, &damage);
			if (step && !damage.incremental) fail("missing incremental damage");
			const auto box = damage.incremental ? damage.box : bounds;
			if (!box.empty()) {
				const int x0 = std::clamp(int(std::floor(box.x0 * scale)), 0, w);
				const int y0 = std::clamp(int(std::floor(box.y0 * scale)), 0, h);
				const int x1 = std::clamp(int(std::ceil(box.x1 * scale)), 0, w);
				const int y1 = std::clamp(int(std::ceil(box.y1 * scale)), 0, h);
				if (x0 < x1 && y0 < y1) {
					for (int y = y0; y < y1; ++y)
						std::fill_n(partial.pixels.begin() + y * w + x0, x1 - x0, 0);
					partial.canvas.pushClip(x0, y0, x1 - x0, y1 - y0);
					auto band = [&](int first, int endRow) {
						auto view = partial.canvas;
						view.resetDirty();
						view.pushClip(0, first, w, endRow - first);
						lottie::drawFrame(view, program, frame, 0, 0, scale, cache.get());
					};
					// Move the split between frames. Each view shares pixels
					// with its parent and owns its clip and dirty state.
					const int mid = y0 + (y1 - y0) * (25 + step % 51) / 100;
					if (mid > y0) band(y0, mid);
					band(mid, y1);
					partial.canvas.popClip();
				}
			}
			narrowed |= damage.incremental && !bounds.empty() &&
			            (box.empty() || box.x0 > bounds.x0 || box.y0 > bounds.y0 || box.x1 < bounds.x1 || box.y1 < bounds.y1);
			full.canvas.clear(0);
			lottie::drawFrame(full.canvas, program, frame, 0, 0, scale);
			if (partial.pixels != full.pixels) fail("partial repaint differs from full redraw");
		}
		if (!narrowed) fail("no reduction in damage on a partially static scene");
	}
}

// Every frame at 410x502 (a watch screen), scaled to fit: the scratch it held
// at its peak, that warm frames allocate nothing, and the time per frame.
void measureFullScreen(const char *name)
{
	Fixture fixture(name);
	const Program &program = fixture.program;
	const int w = 410, h = 502;
	const float scale = std::min(static_cast<float>(w) / program.width(), static_cast<float>(h) / program.height());
	const float x = (w - program.width() * scale) * 0.5f, y = (h - program.height() * scale) * 0.5f;
	Image image(w, h);
	lottie::FrameCache cache;
	const auto draw = [&](std::uint16_t f) {
		lottie::prepareFrame(cache, program, f);
		lottie::drawFrame(image.canvas, program, f, x, y, scale, cache.get());
	};
	for (std::uint16_t f = 0; f < program.frameCount(); f++) draw(f);

	const std::size_t warm = g_allocations;
	const int passes = 20;
	const auto start = std::chrono::steady_clock::now();
	for (int pass = 0; pass < passes; pass++)
		for (std::uint16_t f = 0; f < program.frameCount(); f++) draw(f);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	if (g_allocations != warm) fail("a warm frame allocated");

	namespace svg = gea::embedded::ui::svg;
	std::printf("%s at 410x502 (scale %.2f): %.3f ms/frame, scratch peak %zu B internal, %zu B PSRAM\n", name, scale,
	            ms / (passes * program.frameCount()), svg::scratchStats[1].peak, svg::scratchStats[0].peak);
}

// Exercise the entire timeline at intrinsic resolution. A retained SVG
// scene has a fixed shape count, even when most of its shapes are hidden.
void timeTimeline(const char *name)
{
	Fixture fixture(name);
	const Program &program = fixture.program;
	Image image(program.width(), program.height());
	const auto start = std::chrono::steady_clock::now();
	for (int i = 0; i < 1000; i++) lottie::drawFrame(image.canvas, program, i % program.frameCount(), 0.0f, 0.0f, 1.0f);
	const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
	std::printf("%s timeline, 1000 draws: %.1f ms\n", name, ms);
}

}  // namespace

int main(int argc, char **argv)
{
	if (argc < 3) fail("usage: lottie-raster-test <fixtures dir> <output dir> [fixture]");
	g_fixtures = argv[1];
	g_out = argv[2];
	if (argc > 3) {
		measureFullScreen(argv[3]);
		return 0;
	}

	Fixture check("check");
	checkAllocationFailure(check.program, 30);

	for (const char *name : {"loader", "heart", "check"}) compareGolden(name);
	compareGolden("heart-v1", "heart");

	// Solid shapes only: heart's sub-pixel dots leave ink at scale 2 but not at scale 1.
	checkPlacement(check.program, 30);
	checkClip(check.program, 30);
	checkBands(check.program, 20);
	checkDirty(check.program, 30);
	// One op, so no overlapping translucent layers bend the ratio.
	Fixture heart("heart");
	checkGlobalAlpha(heart.program, 0);
	checkBands(heart.program, 20);
	checkPartialRepaint(heart.program);
	checkPartialRepaint(check.program);

	for (const char *name : {"loader", "heart", "check"}) timeTimeline(name);
	return 0;
}
