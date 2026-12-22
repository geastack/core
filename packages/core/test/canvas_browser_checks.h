// SPDX-License-Identifier: Apache-2.0
// Paired with check-canvas-browser.mjs. Include in both native variants.
void browserChecks(CanvasRenderingContext2D &ctx)
{
	ctx.save();
	ctx.resetTransform();
	ctx.save();
	ctx.setGlobalAlpha(.5);
	ctx.setGlobalAlpha(2);
	if (ctx.globalAlpha() != .5) ++gFailures;
	ctx.restore();
	if (ctx.globalAlpha() != 1) ++gFailures;
	background(ctx, kBlack, 96);
	ctx.setFillStyle("#ffffff");
	ctx.beginPath();
	ctx.arc(12, 12, 10, 0, kPi);
	ctx.fill();
	expectPixel("partial arc inside", 12, 16, kWhite);
	expectPixel("partial arc outside", 12, 8, kBlack);
	ctx.beginPath();
	ctx.ellipse(36, 12, 10, 4, kPi / 2, 0, 2 * kPi);
	ctx.fill();
	expectPixel("ellipse major axis", 36, 19, kWhite);
	expectPixel("ellipse minor axis", 43, 12, kBlack);
	ctx.beginPath();
	ctx.roundRect(50, 2, 20, 20, std::vector<double>{8, 2, 4, 0});
	ctx.fill();
	expectPixel("rounded corner", 50, 2, kBlack);
	expectPixel("square corner", 50, 21, kWhite);
	ctx.beginPath();
	ctx.rect(74, 2, 20, 20);
	ctx.rect(79, 7, 10, 10);
	ctx.fill();
	expectPixel("nonzero winding", 84, 12, kWhite);
	ctx.setFillStyle("#ff0000");
	ctx.fill("evenodd");
	expectPixel("evenodd winding", 84, 12, kWhite);
	expectPixel("evenodd outer", 76, 10, kRed);
	ctx.setStrokeStyle("#ffffff");
	ctx.setLineWidth(2);
	ctx.beginPath();
	ctx.moveTo(2, 42);
	ctx.quadraticCurveTo(12, 14, 22, 42);
	ctx.bezierCurveTo(22, 22, 46, 22, 46, 42);
	ctx.stroke();
	expectPixel("quadratic", 12, 28, kWhite);
	expectPixel("cubic", 34, 27, kWhite);
	ctx.beginPath();
	ctx.moveTo(51, 26);
	ctx.lineTo(68, 26);
	ctx.lineTo(68, 43);
	ctx.closePath();
	ctx.moveTo(75, 26);
	ctx.lineTo(92, 26);
	ctx.lineTo(92, 43);
	ctx.stroke();
	expectPixel("open subpath", 83, 34, kBlack);
	ctx.save();
	ctx.translate(12, 60);
	ctx.rotate(kPi / 2);
	ctx.scale(1.5, 1);
	Path2D path("M-6 -4 L6 -4 L6 4 L-6 4Z");
	Path2D copy;
	copy.addPath(path);
	ctx.fill(copy);
	ctx.restore();
	expectPixel("Path2D transform", 12, 67, kRed);
	ctx.save();
	ctx.setTransform(1, 0, 0, 1, 24, 48);
	Path2D window;
	window.roundRect(2, 2, 20, 20, 6);
	ctx.clip(window);
	auto g = ctx.createLinearGradient(0, 0, 24, 0);
	g.addColorStop(1, "#00ff00");
	ctx.setFillStyle(g);
	g.addColorStop(0, "#ff0000");
	ctx.fillRect(0., 0., 24., 24.);
	ctx.restore();
	auto radial = ctx.createRadialGradient(60, 60, 0, 60, 60, 12);
	radial.addColorStop(0, "#ffffff");
	radial.addColorStop(1, "#000000");
	ctx.setFillStyle(radial);
	ctx.fillRect(48, 48, 24, 24);
	auto conic = ctx.createConicGradient(0, 84, 60);
	conic.addColorStop(0, "#ff0000");
	conic.addColorStop(1, "#00ff00");
	ctx.setFillStyle(conic);
	ctx.fillRect(72, 48, 24, 24);
	ctx.save();
	ctx.setShadowColor("#ff0000");
	ctx.setShadowOffsetX(12);
	ctx.setShadowOffsetY(2);
	ctx.setShadowBlur(2);
	ctx.setFillStyle("#00ff00");
	ctx.fillRect(2, 77, 9, 10);
	ctx.restore();
	expectPixel("shadow source", 6, 80, kGreen);
	ctx.setStrokeStyle(g);
	ctx.beginPath();
	ctx.moveTo(28, 85);
	ctx.arcTo(28, 75, 43, 75, 5);
	ctx.lineTo(45, 75);
	ctx.stroke();
	ctx.setFillStyle("#ffffff");
	ctx.beginPath();
	ctx.arc(60, 84, 9, 0, kPi, true);
	ctx.fill();
	expectPixel("ccw arc", 60, 80, kWhite);
	expectPixel("ccw arc outside", 60, 89, kBlack);
	auto original = Path2D::create("M0 0h8v8h-8Z");
	auto independent = Path2D::create(original);
	original.rect(0, 0, 20, 20);
	ctx.save();
	ctx.translate(74, 76);
	ctx.fill(independent);
	ctx.restore();
	expectPixel("independent Path2D", 88, 88, kBlack);
	std::uint8_t outside[16]{};
	ctx.readImageData(1, 1, -2, -2, outside);
	if (outside[3] != 0 || outside[7] != 0 || outside[11] != 0 || outside[15] != 255)
		++gFailures;
	if (std::getenv("GEA_CANVAS_COMPARE")) {
		std::vector<std::uint8_t> bytes(96 * 96 * 4);
		ctx.readImageData(0, 0, 96, 96, bytes.data());
		std::printf("CANVAS_FRAME ");
		for (auto byte : bytes)
			std::printf("%02x", byte);
		std::printf("\n");
	}
	ctx.save();
	background(ctx, kBlack, 96);
	static std::vector<pixel::native_t> imagePixels;
	const int image = registerHalvesImage(imagePixels, 20, 10);
	ctx.setShadowColor("#ff0000");
	ctx.setShadowOffsetX(30);
	ctx.fillRect(-25., 70., 8., 8.);
	expectPixel("offscreen shadow", 8, 74, kRed);
	ctx.drawImage(image, 5., 5.);
	expectPixel("image source", 18, 8, kBlue);
	expectPixel("image shadow", 48, 8, kRed);
	auto white = ctx.createLinearGradient(0, 0, 20, 0);
	white.addColorStop(0, "#ffffff");
	white.addColorStop(1, "#ffffff");
	ctx.setFillStyle(white);
	ctx.fillText("H", 5., 45.);
	std::uint8_t glyphs[60 * 40 * 4]{};
	ctx.readImageData(0, 20, 60, 40, glyphs);
	bool ink = false, shadow = false;
	for (int i = 0; i < 60 * 40 * 4; i += 4) {
		ink |= glyphs[i + 1] > 200;
		shadow |= glyphs[i] > 200 && glyphs[i + 1] == 0;
	}
	if (!ink || !shadow) {
		std::printf("FAIL text ink=%d shadow=%d\n", ink, shadow);
		++gFailures;
	}
	ctx.restore();
#if GEA_PIXEL_FORMAT_IS_8888
	// Reference scanlines from the full-size mask, covering both blur
	// kernels. The source is off screen and the clip cuts through the halo.
	const std::uint8_t expected[][26] = {
		{0,0,0,22,63,128,193,233,251,255,255,255,255,255,252,236,199,137,69,25,6,0,0,0,0,0},
		{0,0,0,68,91,117,142,164,185,201,210,214,211,202,187,167,144,120,95,71,50,33,20,0,0,0},
	};
	for (int k = 0; k < 2; ++k) {
		ctx.save();
		background(ctx, kBlack, 96);
		ctx.beginPath();
		ctx.rect(21, 8, 20, 20);
		ctx.clip();
		ctx.setShadowColor("#ff0000");
		ctx.setShadowBlur(k ? 7 : 3);
		ctx.setShadowOffsetX(40.25);
		ctx.setShadowOffsetY(1.125);
		ctx.setFillStyle("#ffffff");
		ctx.fillRect(-16.75, 10.5, 12.125, 14.);
		ctx.restore();
		for (int x = 0; x < 26; ++x)
			expectPixel("clipped fractional shadow", 18 + x, 16, pixel::nativeColor(expected[k][x], 0, 0));
	}
	ctx.save();
	background(ctx, kWhite, 96);
	ctx.setGlobalCompositeOperation("destination-in");
	ctx.setShadowColor("#ff0000");
	ctx.setShadowBlur(3);
	ctx.setShadowOffsetX(3.25);
	ctx.fillRect(20., 20., 20., 20.);
	ctx.restore();
	std::uint8_t uncovered[4]{};
	ctx.readImageData(65, 65, 1, 1, uncovered);
	if (uncovered[3]) {
		std::printf("FAIL destination-in retained uncovered pixels\n");
		++gFailures;
	}
	// A fractional CSS size magnified by the transform must retain the
	// same ink as text rasterized at that size in device pixels. Use the
	// built-in 8x16 font so the check needs no installed system font.
	for (double spacing : {0., .6}) {
		std::vector<std::uint8_t> reference(96 * 96 * 4), scaled(reference.size());
		for (bool zoom : {false, true}) {
			ctx.save();
			background(ctx, kBlack, 96);
			ctx.setFillStyle("#ffdd99");
			ctx.setTextAlign("center");
			ctx.setTextBaseline("middle");
			ctx.setFont(zoom ? "3.55px TestBitmap" : "15.975px TestBitmap");
			ctx.setLetterSpacing(std::to_string(zoom ? spacing : spacing * 4.5) + "px");
			ctx.setShadowColor("#ff0000");
			ctx.setShadowOffsetY(1.1);
			ctx.setShadowBlur(3.);
			const double width = ctx.measureText("HUD").width;
			if (zoom) ctx.setTransform(4.5, 0, 0, 4.5, 1.5, 2.25);
			ctx.fillText("HUD", zoom ? 10. : 46.5, zoom ? 9.5 : 45.);
			ctx.fillText("HUD", zoom ? 10. : 46.5, zoom ? 15.5 : 72., zoom ? 4.5 : 20.25);
			if (ctx.measureText("HUD").width != width) ++gFailures;
			ctx.readImageData(0, 0, 96, 96, (zoom ? scaled : reference).data());
			ctx.restore();
		}
		if (reference != scaled || std::none_of(reference.begin(), reference.end(), [](auto v) { return v == 0xdd; })) {
			std::printf("FAIL scaled masked text or letter spacing %.2f\n", spacing);
			++gFailures;
		}
	}
#endif
	for (const auto *op : canvas2d::names) {
		ctx.save();
		ctx.beginPath();
		ctx.rect(0, 0, 4, 4);
		ctx.clip();
		ctx.setFillStyle("#804020");
		ctx.fillRect(0, 0, 4, 4);
		ctx.setGlobalCompositeOperation(op);
		ctx.setGlobalAlpha(.6);
		ctx.setFillStyle("#20c080");
		ctx.fillRect(0, 0, 4, 4);
		std::uint8_t rgba[4]{};
		ctx.readImageData(1, 1, 1, 1, rgba);
		std::printf("CANVAS_BLEND %s %d %d %d %d\n", op, rgba[0], rgba[1], rgba[2], rgba[3]);
		ctx.restore();
	}
	ctx.restore();
	ctx.beginPath();
}
