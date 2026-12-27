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

#include "canvas_browser_checks.h"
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
	// (35,35) straddles the boundary. Chrome returns green 19 here.
	expectPixel("arc clip inside the box, outside the disc", 34, 35, kBlack);
	if (gRead(35,35) == kBlack || gRead(35,35) == kGreen) {
		std::fprintf(stderr,"FAIL expected partial coverage at the arc clip edge\n");
		++gFailures;
	}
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

namespace {

// Pixels of `color` in [x0, x1) x [y0, y1).
int countColor(int x0, int y0, int x1, int y1, pixel::native_t color)
{
	int count = 0;
	for (int y = y0; y < y1; ++y)
		for (int x = x0; x < x1; ++x)
			if (gRead(x, y) == color) ++count;
	return count;
}

void expectCount(const char *what, int count, bool some)
{
	if ((count > 0) == some) return;
	std::fprintf(stderr, "FAIL %s: %d pixels, expected %s\n", what, count, some ? "some" : "none");
	++gFailures;
}

// Text drawn with the bitmap font lands in [x0, x1) x [y0, y1) and nowhere
// else on the display.
void expectTextBox(const char *what, int x0, int y0, int x1, int y1, pixel::native_t color, int size)
{
	const int inside = countColor(x0, y0, x1, y1, color);
	const int all = countColor(0, 0, size, size, color);
	expectCount(what, inside, true);
	if (all != inside) {
		std::fprintf(stderr, "FAIL %s: %d pixels outside [%d,%d)x[%d,%d)\n", what, all - inside, x0, x1, y0, y1);
		++gFailures;
	}
}

// Every draw call of the direct context under translate+scale and under a
// rotation (alone, and inside an arc clip). `batched`: recorded display
// commands presented at endBatch; otherwise immediate display draws (which
// have no images: the direct context draws those only into a batch).
void directTransformChecks(CanvasRenderingContext2D &ctx, int size, bool batched, int image)
{
	const char *label = batched ? "direct, batched:" : "direct, immediate:";
	auto begin = [&] { if (batched) ctx.beginBatch(); };
	auto end = [&] { if (batched) ctx.endBatch(); };
	const double c45 = std::cos(kPi / 4.0);

	// fillRect, translate + scale: user (0,0,10,10) is device [10,30) x [20,50).
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(10.0, 20.0);
	ctx.scale(2.0, 3.0);
	ctx.setFillStyleRgb565(kGreen);
	ctx.fillRect(0.0, 0.0, 10.0, 10.0);
	ctx.restore();
	end();
	std::printf("  %s translated + scaled fillRect\n", label);
	expectPixel("scaled fillRect inside", 10, 20, kGreen);
	expectPixel("scaled fillRect inside", 29, 49, kGreen);
	expectPixel("scaled fillRect outside", 30, 49, kBlack);
	expectPixel("scaled fillRect outside", 29, 50, kBlack);
	expectPixel("scaled fillRect not at the untransformed box", 5, 5, kBlack);

	// fillRect, rotate(45deg) about (50,50): a diamond, not its bounding box.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.setFillStyleRgb565(kRed);
	ctx.fillRect(-20.0, -20.0, 40.0, 40.0);
	ctx.restore();
	end();
	std::printf("  %s rotated fillRect\n", label);
	expectPixel("rotated fillRect centre", 50, 50, kRed);
	expectPixel("rotated fillRect top vertex", 50, 25, kRed);
	expectPixel("rotated fillRect right vertex", 74, 50, kRed);
	expectPixel("rotated fillRect box corner", 27, 27, kBlack);
	expectPixel("rotated fillRect box corner", 73, 73, kBlack);

	// fillRect, rotated, inside an arc clip of radius 15.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(50.0, 50.0, 15.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.setFillStyleRgb565(kRed);
	ctx.fillRect(-30.0, -30.0, 60.0, 60.0);
	ctx.restore();
	end();
	std::printf("  %s rotated fillRect under an arc clip\n", label);
	expectPixel("rotated clipped fillRect centre", 50, 50, kRed);
	expectPixel("rotated clipped fillRect inside the disc", 50, 37, kRed);
	expectPixel("rotated clipped fillRect, quad outside the disc", 50, 31, kBlack);
	expectPixel("rotated clipped fillRect, quad outside the disc", 62, 62, kBlack);

	// clearRect clears to transparent black (0), as on element-tree canvases.
	begin();
	background(ctx, kWhite, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.setFillStyleRgb565(kBlue);
	ctx.setGlobalAlpha(0.5);
	ctx.clearRect(-20.0, -20.0, 40.0, 40.0);
	ctx.setGlobalAlpha(1.0);
	ctx.restore();
	end();
	std::printf("  %s rotated clearRect\n", label);
	expectPixel("rotated clearRect centre", 50, 50, 0);
	expectPixel("rotated clearRect top vertex", 50, 25, 0);
	expectPixel("rotated clearRect box corner", 27, 27, kWhite);
	begin();
	background(ctx, kWhite, size);
	ctx.save();
	ctx.translate(10.0, 20.0);
	ctx.scale(2.0, 3.0);
	ctx.setFillStyleRgb565(kBlue);
	ctx.clearRect(0.0, 0.0, 10.0, 10.0);
	ctx.restore();
	end();
	std::printf("  %s translated + scaled clearRect\n", label);
	expectPixel("scaled clearRect inside", 29, 49, 0);
	expectPixel("scaled clearRect outside", 30, 49, kWhite);
	// Rotated, inside an arc clip.
	begin();
	background(ctx, kWhite, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(50.0, 50.0, 15.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.setFillStyleRgb565(kBlue);
	ctx.clearRect(-30.0, -30.0, 60.0, 60.0);
	ctx.restore();
	end();
	expectPixel("rotated clipped clearRect centre", 50, 50, 0);
	expectPixel("rotated clipped clearRect, quad outside the disc", 50, 31, kWhite);

	// strokeRect, translate + scale: the one-pixel outline of device (20,20,40,40).
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(10.0, 10.0);
	ctx.scale(2.0, 2.0);
	ctx.setStrokeStyleRgb565(kYellow);
	ctx.strokeRect(5.0, 5.0, 20.0, 20.0);
	ctx.restore();
	end();
	std::printf("  %s translated + scaled strokeRect\n", label);
	expectPixel("scaled strokeRect left edge", 20, 30, kYellow);
	expectPixel("scaled strokeRect right edge", 59, 30, kYellow);
	expectPixel("scaled strokeRect top edge", 40, 20, kYellow);
	expectPixel("scaled strokeRect bottom edge", 40, 59, kYellow);
	expectPixel("scaled strokeRect interior", 40, 40, kBlack);
	expectPixel("scaled strokeRect not at the untransformed box", 5, 10, kBlack);

	// strokeRect, rotate(45deg), lineWidth 4: a diamond outline.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.setLineWidth(4.0);
	ctx.setStrokeStyleRgb565(kYellow);
	ctx.strokeRect(-20.0, -20.0, 40.0, 40.0);
	ctx.setLineWidth(1.0);
	ctx.restore();
	end();
	std::printf("  %s rotated strokeRect\n", label);
	// User (0, -20) is the top edge's midpoint; user (-20, -20) the top vertex.
	expectPixel("rotated strokeRect edge midpoint", static_cast<int>(50 + 20 * c45), static_cast<int>(50 - 20 * c45), kYellow);
	expectPixel("rotated strokeRect top vertex", 50, 23, kYellow);
	expectPixel("rotated strokeRect interior", 50, 50, kBlack);
	expectPixel("rotated strokeRect interior", 50, 30, kBlack);
	expectPixel("rotated strokeRect box corner", 27, 27, kBlack);
	// Rotated, inside an arc clip of radius 12: the edge midpoints (10 from the
	// centre) are kept, the vertices (14.1) are not.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(50.0, 50.0, 12.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.setLineWidth(2.0);
	ctx.setStrokeStyleRgb565(kYellow);
	ctx.strokeRect(-10.0, -10.0, 20.0, 20.0);
	ctx.setLineWidth(1.0);
	ctx.restore();
	end();
	std::printf("  %s rotated strokeRect under an arc clip\n", label);
	// Chromium covers (56,42) fully and (57,42) at 227/255. The latter is
	// an antialiased edge, not a second fully covered pixel.
	expectPixel("rotated clipped strokeRect midpoint", 56, 42, kYellow);
	int r, g, b, a;
	pixel::unpackNative8(gRead(57,42), &r,&g,&b,&a);
	if (std::abs(r-227)>8 || std::abs(g-227)>8 || b!=0) {
		std::fprintf(stderr, "FAIL rotated clipped strokeRect edge coverage: %d,%d,%d\n",r,g,b);
		++gFailures;
	}
	expectPixel("rotated clipped strokeRect vertex outside the disc", 50, 36, kBlack);
	expectPixel("rotated clipped strokeRect interior", 50, 50, kBlack);

	// fillText (bitmap font, 8x16 cells at scale 1; the anchor is the baseline,
	// 12 px below the cell top). translate(30,20) + scale(2): the anchor (0, 12)
	// lands at (30, 44) with 16x32 cells, the cell top at 20.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.setFont("16px monospace");
	ctx.translate(30.0, 20.0);
	ctx.scale(2.0, 2.0);
	ctx.setFillStyleRgb565(kWhite);
	ctx.fillText("H", 0.0, 12.0);
	ctx.restore();
	end();
	std::printf("  %s translated + scaled fillText\n", label);
	expectTextBox("scaled fillText", 30, 20, 46, 52, kWhite, size);
	// rotate(90deg) about (50,50): rotate the entire [0,8) x [-12,4) cell.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.setFont("16px monospace");
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 2.0);
	ctx.setFillStyleRgb565(kWhite);
	ctx.fillText("H", 0.0, 0.0);
	ctx.restore();
	end();
	std::printf("  %s rotated fillText\n", label);
	expectTextBox("rotated fillText", 46, 50, 62, 58, kWhite, size);
	// Rotated, inside an arc clip of radius 10 at (50,50): four cells extend down
	// from (40,50) to y=82. Keep only the portion inside the disc.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.setFont("16px monospace");
	ctx.beginPath();
	ctx.arc(50.0, 50.0, 10.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.translate(40.0, 50.0);
	ctx.rotate(kPi / 2.0);
	ctx.setFillStyleRgb565(kWhite);
	ctx.fillText("HHHH", 0.0, 0.0);
	ctx.restore();
	end();
	std::printf("  %s rotated fillText under an arc clip\n", label);
	{
		int inDisc = 0, outside = 0;
		for (int y = 0; y < size; ++y)
			for (int x = 0; x < size; ++x) {
				if (gRead(x, y) != kWhite) continue;
				if ((x + 0.5 - 50) * (x + 0.5 - 50) + (y + 0.5 - 50) * (y + 0.5 - 50) <= 11.0 * 11.0) ++inDisc;
				else ++outside;
			}
		expectCount("clipped fillText inside the disc", inDisc, true);
		expectCount("clipped fillText outside the disc", outside, false);
	}
	// The same text without the clip reaches beyond the disc (the clip did the work).
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.setFont("16px monospace");
	ctx.translate(40.0, 50.0);
	ctx.rotate(kPi / 2.0);
	ctx.setFillStyleRgb565(kWhite);
	ctx.fillText("HHHH", 0.0, 0.0);
	ctx.restore();
	end();
	expectCount("unclipped fillText beyond the disc", countColor(36, 66, 52, 74, kWhite), true);

	if (!batched) return;

	// drawImage (20x10, left half red), translate(10,10) + scale(2): device box
	// (10,10,40,20).
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(10.0, 10.0);
	ctx.scale(2.0, 2.0);
	ctx.drawImage(image, 0.0, 0.0);
	ctx.restore();
	end();
	std::printf("  %s translated + scaled drawImage\n", label);
	expectPixel("scaled image, red half", 15, 15, kRed);
	expectPixel("scaled image, blue half", 45, 25, kBlue);
	expectPixel("scaled image, outside", 51, 15, kBlack);
	expectPixel("scaled image, outside", 15, 31, kBlack);
	// Scaled form: user (0,0,40,20) under translate(5,60) + scale(0.5,1) is (5,60,20,20).
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(5.0, 60.0);
	ctx.scale(0.5, 1.0);
	ctx.drawImage(image, 0.0, 0.0, 40.0, 20.0);
	ctx.restore();
	end();
	expectPixel("scaled box image, red half", 8, 70, kRed);
	expectPixel("scaled box image, blue half", 22, 70, kBlue);
	expectPixel("scaled box image, outside", 26, 70, kBlack);

	// rotate(90deg) about (50,50): user (u, v) lands at (50 - v, 50 + u).
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 2.0);
	ctx.drawImage(image, 0.0, 0.0);
	ctx.restore();
	end();
	std::printf("  %s rotated drawImage\n", label);
	expectPixel("rotated image, first half", 45, 55, kRed);
	expectPixel("rotated image, first half", 41, 51, kRed);
	expectPixel("rotated image, second half", 45, 65, kBlue);
	expectPixel("rotated image, second half", 48, 68, kBlue);
	expectPixel("rotated image, outside", 52, 55, kBlack);
	expectPixel("rotated image, outside", 45, 71, kBlack);
	// Scaled form, rotated by 30deg.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 6.0);
	ctx.drawImage(image, -20.0, -10.0, 40.0, 20.0);
	ctx.restore();
	end();
	{
		const double c = std::cos(kPi / 6.0), s = std::sin(kPi / 6.0);
		expectPixel("rotated scaled image, red half", static_cast<int>(50 - 10 * c), static_cast<int>(50 - 10 * s), kRed);
		expectPixel("rotated scaled image, blue half", static_cast<int>(50 + 10 * c), static_cast<int>(50 + 10 * s), kBlue);
		expectPixel("rotated scaled image, bounds corner", 70, 31, kBlack);
		expectPixel("rotated scaled image, bounds corner", 30, 69, kBlack);
	}
	// Rotated, inside an arc clip of radius 8 at (45,60): only the disc of the
	// rotated image lands.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(45.0, 60.0, 8.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 2.0);
	ctx.drawImage(image, 0.0, 0.0);
	ctx.restore();
	end();
	std::printf("  %s rotated drawImage under an arc clip\n", label);
	expectPixel("rotated clipped image, red half", 45, 55, kRed);
	expectPixel("rotated clipped image, blue half", 45, 65, kBlue);
	expectPixel("rotated clipped image, outside the disc", 41, 51, kBlack);
	expectPixel("rotated clipped image, outside the disc", 48, 68, kBlack);

	// drawImageCircle, translate(10,10) + scale(2): the disc of device box
	// (10,10,40,40), centre (30,30), radius 20. Drawn inside a whole-display
	// clip: the test host's DrawImageScaled ignores the command's radius, the
	// clipped path rounds the corners itself.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.rect(0.0, 0.0, size, size);
	ctx.clip();
	ctx.translate(10.0, 10.0);
	ctx.scale(2.0, 2.0);
	ctx.drawImageCircle(image, 0.0, 0.0, 20.0, 20.0);
	ctx.restore();
	end();
	std::printf("  %s translated + scaled drawImageCircle\n", label);
	expectPixel("scaled image circle, red half", 15, 30, kRed);
	expectPixel("scaled image circle, blue half", 45, 30, kBlue);
	expectPixel("scaled image circle, box corner", 12, 12, kBlack);
	expectPixel("scaled image circle, outside", 51, 30, kBlack);
	// rotate(45deg) about (50,50): the disc stays put, the halves turn with it.
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.drawImageCircle(image, -20.0, -20.0, 40.0, 40.0);
	ctx.restore();
	end();
	std::printf("  %s rotated drawImageCircle\n", label);
	expectPixel("rotated image circle, red half", 43, 43, kRed);
	expectPixel("rotated image circle, blue half", 57, 57, kBlue);
	expectPixel("rotated image circle, box corner (inside the quad)", 50, 24, kBlack);
	expectPixel("rotated image circle, outside", 50, 28, kBlack);
	// Rotated, inside an arc clip of radius 10 at (57,57).
	begin();
	background(ctx, kBlack, size);
	ctx.save();
	ctx.beginPath();
	ctx.arc(57.0, 57.0, 10.0, 0.0, 2.0 * kPi);
	ctx.clip();
	ctx.translate(50.0, 50.0);
	ctx.rotate(kPi / 4.0);
	ctx.drawImageCircle(image, -20.0, -20.0, 40.0, 40.0);
	ctx.restore();
	end();
	expectPixel("rotated clipped image circle, in the clip", 57, 57, kBlue);
	expectPixel("rotated clipped image circle, outside the clip", 43, 43, kBlack);
}

} // namespace

int main()
{
	resetNativeHost();
	gRead = readDisplay;
	auto ctx = CanvasElement::create().getContext2D();
	constexpr int size = 100;
	browserChecks(ctx);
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

	// Every draw call under the current transform, immediate and recorded.
	std::vector<pixel::native_t> halves;
	const int halvesImage = registerHalvesImage(halves, 20, 10);
	directTransformChecks(ctx, size, false, halvesImage);
	directTransformChecks(ctx, size, true, halvesImage);
	gea::framework::graphics::ImageStore::instance().dispose(halvesImage);

	if (gFailures) {
		std::fprintf(stderr, "FAIL: %d direct canvas context transform/clip checks\n", gFailures);
		return 1;
	}
	std::printf("PASS: direct canvas context clips (arc, rotated rect, nested, images) and transforms "
	            "(fillRect, clearRect, strokeRect, fillText, drawImage, drawImageCircle)\n");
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
	browserChecks(ctx);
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
