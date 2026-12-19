// SPDX-License-Identifier: Apache-2.0
// Canvas 2D transforms and clipping, read back pixel by pixel:
//   - fillRect / clearRect under a rotation fill the rotated quad, not its box;
//   - drawImage (an image and a canvas source) under a rotation is resampled;
//   - clip() honours an arc and a rotated rectangle, nests (intersection), and
//     restore() pops it;
//   - the same clips on the direct canvas context (built a second time with
//     GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT=1), whose draws become display commands.
#include "native_test_harness.h"
#include "canvas.h"
#include "display.h"
#include "image.h"
#include "ui/canvas_element.h"
#include "ui/tree_internal.h"
#if !(defined(GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT) && GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT)
#include "ui/document.h"
#include "ui/style.h"
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace gea::framework::app::generated { void drainMicrotasks() {} }
namespace gea::framework::graphics::generated { void ensureLinked() {} }

using namespace gea::embedded::test;
using namespace gea::embedded::ui;
namespace pixel = gea::framework::graphics::pixel;

namespace {

constexpr double kPi = 3.14159265358979323846;
int gFailures = 0;

const pixel::native_t kBlack = pixel::nativeColor(0, 0, 0);
const pixel::native_t kRed = pixel::nativeColor(255, 0, 0);
const pixel::native_t kGreen = pixel::nativeColor(0, 255, 0);
const pixel::native_t kBlue = pixel::nativeColor(0, 0, 255);
const pixel::native_t kWhite = pixel::nativeColor(255, 255, 255);
const pixel::native_t kYellow = pixel::nativeColor(255, 255, 0);

using Reader = pixel::native_t (*)(int, int);
Reader gRead = nullptr;

void expectPixel(const char *what, int x, int y, pixel::native_t expected)
{
	const pixel::native_t actual = gRead(x, y);
	if (actual == expected) return;
	std::fprintf(stderr, "FAIL %s: (%d,%d) is 0x%08x, expected 0x%08x\n", what, x, y, static_cast<unsigned>(actual),
	             static_cast<unsigned>(expected));
	++gFailures;
}

// The image: left half red, right half blue.
int registerHalvesImage(std::vector<pixel::native_t> &pixels, int width, int height)
{
	pixels.assign(static_cast<std::size_t>(width) * static_cast<std::size_t>(height), kBlue);
	for (int y = 0; y < height; ++y)
		for (int x = 0; x < width / 2; ++x) pixels[static_cast<std::size_t>(y) * width + x] = kRed;
	return gea::framework::graphics::ImageStore::instance().registerBuffer(pixels.data(), width, height, -1, false);
}

void background(CanvasRenderingContext2D &ctx, pixel::native_t color, int size)
{
	ctx.setFillStyleRgb565(color);
	ctx.fillRect(0, 0, size, size);
}

// An arc clip keeps the disc; a box clip would also keep the box's corners.
void drawArcClip(CanvasRenderingContext2D &ctx, int size)
{
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(50.0, 50.0, 20.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.setFillStyleRgb565(kGreen);
	ctx.fillRect(0, 0, size, size);
	ctx.restore();
	ctx.setFillStyleRgb565(kBlue);
	ctx.fillRect(0, 0, 6, 6);
}

void verifyArcClip(const char *label)
{
	std::printf("  %s arc clip\n", label);
	expectPixel("arc clip centre", 50, 50, kGreen);
	expectPixel("arc clip near the edge", 50, 32, kGreen);
	expectPixel("arc clip inside the box, outside the disc", 35, 35, kBlack);
	expectPixel("arc clip inside the box, outside the disc", 66, 66, kBlack);
	expectPixel("arc clip outside the box", 10, 50, kBlack);
	expectPixel("restore() popped the arc clip", 2, 2, kBlue);
}

// rotate(45deg) about (50,50): rect(-20,-20,40,40) is a diamond of half
// diagonal 28.3. Its bounding box is [21.7, 78.3] square.
void drawRotatedRectClip(CanvasRenderingContext2D &ctx, int size)
{
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.beginPath();
	ctx.rect(-20.0, -20.0, 40.0, 40.0);
	ctx.clip();
	ctx.resetTransform();
	ctx.setFillStyleRgb565(kYellow);
	ctx.fillRect(0, 0, size, size);
	ctx.restore();
}

void verifyRotatedRectClip(const char *label)
{
	std::printf("  %s rotated-rect clip\n", label);
	expectPixel("rotated clip centre", 50, 50, kYellow);
	expectPixel("rotated clip top vertex", 50, 25, kYellow);
	expectPixel("rotated clip right vertex", 74, 50, kYellow);
	expectPixel("rotated clip box corner", 27, 27, kBlack);
	expectPixel("rotated clip box corner", 73, 73, kBlack);
}

// save/clip(arc)/save/clip(right half)/fill/restore/fill/restore.
void nestedClipChecks(CanvasRenderingContext2D &ctx, int size, const char *label)
{
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(50.0, 50.0, 30.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.save();
	ctx.beginPath();
	ctx.rect(50.0, 0.0, 50.0, 100.0);
	ctx.clip();
	ctx.setFillStyleRgb565(kRed);
	ctx.fillRect(0, 0, size, size);
	std::printf("  %s nested clips\n", label);
	expectPixel("disc and right half", 70, 50, kRed);
	expectPixel("disc, left half", 30, 50, kBlack);
	expectPixel("right half, outside the disc", 90, 90, kBlack);
	ctx.restore();
	ctx.setFillStyleRgb565(kBlue);
	ctx.fillRect(0, 0, size, size);
	expectPixel("inner restore keeps the disc: left half", 30, 50, kBlue);
	expectPixel("inner restore keeps the disc: right half", 70, 50, kBlue);
	expectPixel("inner restore keeps the disc: outside", 90, 90, kBlack);
	expectPixel("inner restore keeps the disc: box corner", 72, 72, kBlack);
	// A second mask inside the first: the lens of two discs.
	ctx.save();
	ctx.beginPath();
	ctx.arc(80.0, 50.0, 20.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.setFillStyleRgb565(kGreen);
	ctx.fillRect(0, 0, size, size);
	ctx.restore();
	expectPixel("lens of two discs", 70, 50, kGreen);
	expectPixel("first disc only", 40, 50, kBlue);
	expectPixel("second disc only", 95, 50, kBlack);
	ctx.restore();
	ctx.setFillStyleRgb565(kWhite);
	ctx.fillRect(0, 0, 8, 8);
	expectPixel("outer restore pops everything", 4, 4, kWhite);
	expectPixel("outer restore pops everything", 95, 50, kBlack);
}

} // namespace

#if defined(GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT) && GEA_EMBEDDED_DIRECT_CANVAS_CONTEXT

pixel::native_t readDisplay(int x, int y) { return displayPixelAt(x, y); }

int main()
{
	resetNativeHost();
	gRead = readDisplay;
	auto ctx = CanvasElement::create().getContext2D();
	constexpr int size = 100;
	// Unbatched: immediate display draws.
	drawArcClip(ctx, size);
	verifyArcClip("direct, immediate:");
	drawRotatedRectClip(ctx, size);
	verifyRotatedRectClip("direct, immediate:");
	nestedClipChecks(ctx, size, "direct, immediate:");
	// Batched: recorded display commands, presented at endBatch.
	ctx.beginBatch();
	drawArcClip(ctx, size);
	ctx.endBatch();
	verifyArcClip("direct, batched:");
	ctx.beginBatch();
	drawRotatedRectClip(ctx, size);
	ctx.endBatch();
	verifyRotatedRectClip("direct, batched:");
	// A circle and triangle under a mask clip, recorded.
	ctx.beginBatch();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(50.0, 50.0, 20.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.fillCircleRgb565(50, 50, 40, kGreen);
	ctx.fillTriangleRgb565(0, 0, 99, 0, 0, 99, kRed);
	ctx.restore();
	ctx.endBatch();
	std::printf("  direct, batched: circle and triangle under an arc clip\n");
	expectPixel("triangle in the disc", 40, 40, kRed);
	expectPixel("circle in the disc", 60, 60, kGreen);
	expectPixel("triangle, outside the disc", 10, 10, kBlack);
	expectPixel("circle, outside the disc", 75, 50, kBlack);

	// An image under an arc clip, recorded: only the disc of it lands.
	std::vector<pixel::native_t> pixels;
	const int image = registerHalvesImage(pixels, 60, 60);
	ctx.beginBatch();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(50.0, 50.0, 20.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.drawImage(image, 20, 20);
	ctx.restore();
	ctx.drawImage(image, 0, 0, 0, 0);
	ctx.endBatch();
	std::printf("  direct, batched: image under an arc clip\n");
	expectPixel("image, disc, left half", 40, 50, kRed);
	expectPixel("image, disc, right half", 60, 50, kBlue);
	expectPixel("image, box corner", 24, 24, kBlack);
	expectPixel("image, box corner", 76, 76, kBlack);
	// Scaled: 60x60 drawn at 40x40 from (30,30), clipped to the disc.
	ctx.beginBatch();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(50.0, 50.0, 15.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.drawImage(image, 30, 30, 40, 40);
	ctx.restore();
	ctx.endBatch();
	expectPixel("scaled image, disc, left half", 45, 50, kRed);
	expectPixel("scaled image, disc, right half", 55, 50, kBlue);
	expectPixel("scaled image, box corner", 37, 37, kBlack);
	gea::framework::graphics::ImageStore::instance().dispose(image);

	if (gFailures) {
		std::fprintf(stderr, "FAIL: %d direct canvas context transform/clip checks\n", gFailures);
		return 1;
	}
	std::printf("PASS: direct canvas context clips (arc, rotated rect, nested, images)\n");
	return 0;
}

#else

namespace {

int gCanvasId = -1;

pixel::native_t readCanvas(int x, int y)
{
	CanvasRenderingContext2D::materializeRetainedCanvas(gCanvasId);
	const auto *surface = Tree::instance().canvas(gCanvasId);
	if (!surface) return 0xdead;
	return surface->readPixelNative(x, y);
}

void rotatedFillChecks(CanvasRenderingContext2D &ctx, int size)
{
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.setFillStyleRgb565(kRed);
	ctx.fillRect(-20.0, -20.0, 40.0, 40.0);
	ctx.restore();
	std::printf("  rotated fillRect\n");
	expectPixel("rotated fillRect centre", 50, 50, kRed);
	expectPixel("rotated fillRect top vertex", 50, 25, kRed);
	expectPixel("rotated fillRect right vertex", 74, 50, kRed);
	expectPixel("rotated fillRect box corner", 27, 27, kBlack);
	expectPixel("rotated fillRect box corner", 73, 73, kBlack);

	background(ctx, kWhite, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.clearRect(-20.0, -20.0, 40.0, 40.0);
	ctx.restore();
	std::printf("  rotated clearRect\n");
	expectPixel("rotated clearRect centre", 50, 50, 0);
	expectPixel("rotated clearRect box corner", 27, 27, kWhite);

	// Translate + scale stays an axis-aligned rectangle.
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(10.0, 20.0);
	ctx.scale(2.0, 3.0);
	ctx.setFillStyleRgb565(kGreen);
	ctx.fillRect(0.0, 0.0, 10.0, 10.0);
	ctx.restore();
	std::printf("  translated + scaled fillRect\n");
	expectPixel("scaled fillRect inside", 10, 20, kGreen);
	expectPixel("scaled fillRect inside", 29, 49, kGreen);
	expectPixel("scaled fillRect outside", 30, 49, kBlack);
	expectPixel("scaled fillRect outside", 29, 50, kBlack);
}

// rotate(90deg) about (50,50): user (u, v) lands at device (50 - v, 50 + u).
// A 20x10 image (left half red) covers device x in [40, 50), y in [50, 70):
// red for y < 60, blue below. Its box drawn unrotated would show the halves
// side by side instead.
void rotatedImageChecks(CanvasRenderingContext2D &ctx, int size, NodeHandle sourceCanvas)
{
	std::vector<pixel::native_t> pixels;
	const int image = registerHalvesImage(pixels, 20, 10);
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 2.0);
	ctx.drawImage(image, 0.0, 0.0);
	ctx.restore();
	std::printf("  rotated drawImage (image)\n");
	expectPixel("rotated image, first half", 45, 55, kRed);
	expectPixel("rotated image, first half", 41, 51, kRed);
	expectPixel("rotated image, second half", 45, 65, kBlue);
	expectPixel("rotated image, second half", 48, 68, kBlue);
	expectPixel("rotated image, outside", 52, 55, kBlack);
	expectPixel("rotated image, outside", 45, 71, kBlack);

	// Scaled form: the same image into a 40x20 user box, rotated by 30deg.
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 6.0);
	ctx.drawImage(image, -20.0, -10.0, 40.0, 20.0);
	ctx.restore();
	std::printf("  rotated drawImage (image, scaled)\n");
	// User (-10, 0) and (10, 0) rotated by 30deg about the centre.
	const double c = std::cos(kPi / 6.0), s = std::sin(kPi / 6.0);
	expectPixel("rotated scaled image, red half", static_cast<int>(50 - 10 * c), static_cast<int>(50 - 10 * s), kRed);
	expectPixel("rotated scaled image, blue half", static_cast<int>(50 + 10 * c), static_cast<int>(50 + 10 * s), kBlue);
	// User (-19, -9.5): inside the box; the device corner of the box's bounds is not.
	expectPixel("rotated scaled image, bounds corner", 70, 31, kBlack);
	expectPixel("rotated scaled image, bounds corner", 30, 69, kBlack);

	// A canvas source, unscaled and scaled.
	auto sourceCtx = CanvasElement(sourceCanvas.id()).getContext2D();
	sourceCtx.setFillStyleRgb565(kRed);
	sourceCtx.fillRect(0, 0, 10, 10);
	sourceCtx.setFillStyleRgb565(kBlue);
	sourceCtx.fillRect(10, 0, 10, 10);
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 2.0);
	ctx.drawImage(sourceCanvas, 0.0, 0.0);
	ctx.restore();
	std::printf("  rotated drawImage (canvas source)\n");
	expectPixel("rotated canvas, first half", 45, 55, kRed);
	expectPixel("rotated canvas, second half", 45, 65, kBlue);
	expectPixel("rotated canvas, outside", 52, 55, kBlack);
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 2.0);
	ctx.drawImage(sourceCanvas, 0.0, 0.0, 40.0, 20.0);
	ctx.restore();
	std::printf("  rotated drawImage (canvas source, scaled)\n");
	expectPixel("rotated scaled canvas, first half", 40, 60, kRed);
	expectPixel("rotated scaled canvas, second half", 40, 80, kBlue);
	expectPixel("rotated scaled canvas, outside", 52, 60, kBlack);
	gea::framework::graphics::ImageStore::instance().dispose(image);
}

} // namespace

int main()
{
	constexpr int size = 100;
	resetNativeHost();
	setNativeDisplaySize(size + 40, size + 40);
	StyleSheet::instance().clear();
	auto &document = Document::instance();
	auto root = document.createView();
	root.style().width(size + 40);
	root.style().height(size + 40);
	auto canvas = document.createCanvas();
	canvas.style().width(size);
	canvas.style().height(size);
	root.appendChild(canvas);
	auto source = document.createCanvas();
	source.style().width(20);
	source.style().height(10);
	root.appendChild(source);
	document.mount(root, size + 40, size + 40);
	gCanvasId = canvas.id();
	gRead = readCanvas;
	auto ctx = canvas.getContext2D();
	background(ctx, kBlack, size);
	const auto *surface = Tree::instance().canvas(gCanvasId);
	if (!surface || surface->width() != size || surface->height() != size) {
		std::fprintf(stderr, "FAIL: canvas bitmap is %dx%d, expected %dx%d\n", surface ? surface->width() : -1,
		             surface ? surface->height() : -1, size, size);
		return 1;
	}
	rotatedFillChecks(ctx, size);
	rotatedImageChecks(ctx, size, NodeHandle(source.id()));
	drawArcClip(ctx, size);
	verifyArcClip("unbatched:");
	drawRotatedRectClip(ctx, size);
	verifyRotatedRectClip("unbatched:");
	nestedClipChecks(ctx, size, "unbatched:");
	// Inside a batch (recorded commands until the clip needs the bitmap).
	ctx.beginBatch();
	drawArcClip(ctx, size);
	ctx.endBatch();
	verifyArcClip("batched:");
	ctx.beginBatch();
	drawRotatedRectClip(ctx, size);
	ctx.endBatch();
	verifyRotatedRectClip("batched:");
	ctx.beginBatch();
	nestedClipChecks(ctx, size, "batched:");
	ctx.endBatch();
	ctx.beginBatch();
	rotatedFillChecks(ctx, size);
	ctx.endBatch();
	if (gFailures) {
		std::fprintf(stderr, "FAIL: %d canvas transform/clip checks\n", gFailures);
		return 1;
	}
	std::printf("PASS: rotated fillRect/clearRect/drawImage, arc + rotated-rect + nested clips, restore pops\n");
	return 0;
}

#endif
