// SPDX-License-Identifier: Apache-2.0
// Included by canvas_element.cpp inside gea::embedded::ui.
Path2D &CanvasRenderingContext2D::currentPath()
{
	const auto *m = state_->transform_;
	state_->path.matrix = {float(m[0]), float(m[1]), float(m[2]), float(m[3]), float(m[4]), float(m[5])};
	return state_->path;
}
svg::Path CanvasRenderingContext2D::transformed(const Path2D &p)
{
	Path2D copy;
	copy.addPath(p, currentPath().matrix);
	return std::move(*copy.data);
}
void CanvasRenderingContext2D::clip(const Path2D &p, const std::string &rule)
{
	auto path = transformed(p);
	std::swap(path, *state_->path.data);
	clip(rule);
	std::swap(path, *state_->path.data);
}
void CanvasRenderingContext2D::setLineCap(const std::string &s)
{
	if (s == "round")
		state_->paint.pen.cap = svg::LineCap::Round;
	if (s == "square")
		state_->paint.pen.cap = svg::LineCap::Square;
	if (s == "butt")
		state_->paint.pen.cap = svg::LineCap::Butt;
}
void CanvasRenderingContext2D::setLineJoin(const std::string &s)
{
	if (s == "round")
		state_->paint.pen.join = svg::LineJoin::Round;
	if (s == "miter")
		state_->paint.pen.join = svg::LineJoin::Miter;
	if (s == "bevel")
		state_->paint.pen.join = svg::LineJoin::Bevel;
}
void CanvasRenderingContext2D::setGlobalCompositeOperation(const std::string &s)
{
	for (std::size_t i = 0; i < std::size(canvas2d::names); ++i)
		if (s == canvas2d::names[i])
			state_->paint.op = static_cast<canvas2d::Op>(i);
}
void CanvasRenderingContext2D::setShadowColor(const std::string &s)
{
	svg::Color c;
	if (svg::parseColor(s.c_str(), c)) {
		state_->paint.shadow = canvas2d::Color::from(c);
		state_->paint.shadowName = s;
	}
}
void CanvasRenderingContext2D::readImageData(int x, int y, int w, int h, std::uint8_t *rgba)
{
	// Read the existing bitmap. A layout refresh can change the CSS box without resizing its backing store.
	const auto *surface = state_->presentRecording_ ? nullptr : sourceCanvasSurface(nodeId_);
	if (!surface)
		surface = drawingCanvas();
	if (!rgba)
		return;
	std::int64_t left = x, top = y, width = w, height = h;
	if (width < 0) {
		left += width;
		width = -width;
	}
	if (height < 0) {
		top += height;
		height = -height;
	}
	for (std::int64_t j = 0; j < height; j++)
		for (std::int64_t i = 0; i < width; i++) {
			auto px = left + i, py = top + j;
			int r = 0, g = 0, b = 0, a = 0;
			if (surface && px >= 0 && py >= 0 && px < surface->width() && py < surface->height())
				gea::framework::graphics::pixel::unpackNative8(surface->readPixelNative(int(px), int(py)), &r, &g, &b,
															   &a);
			*rgba++ = a ? r : 0;
			*rgba++ = a ? g : 0;
			*rgba++ = a ? b : 0;
			*rgba++ = a;
		}
}

namespace canvas2d
{
inline void apply(svg::Path &p, svg::Matrix m)
{
	for (auto &c : p.contours)
		for (auto &v : c)
			v = m.apply(v);
}
inline svg::Path dashed(const svg::Path &path, const std::vector<double> &pattern, double offset)
{
	svg::Path result;
	const double period = std::accumulate(pattern.begin(), pattern.end(), 0.);
	if (!(period > 0))
		return path;
	for (std::size_t s = 0; s < path.contours.size(); ++s) {
		const auto &c = path.contours[s];
		if (c.size() < 2)
			continue;
		std::size_t index = 0;
		double start = std::fmod(offset, period);
		if (start < 0)
			start += period;
		while (start >= pattern[index]) {
			start -= pattern[index];
			index = (index + 1) % pattern.size();
		}
		double remaining = pattern[index] - start;
		bool open = false;
		for (std::size_t j = 1; j < c.size() + path.closed[s]; ++j) {
			auto a = c[j - 1], b = c[j % c.size()];
			double len = std::hypot(b.x - a.x, b.y - a.y);
			auto at = [&](double d) {
				return svg::Point{float(a.x + (b.x - a.x) * d / len), float(a.y + (b.y - a.y) * d / len)};
			};
			for (double t = 0; t < len;) {
				double next = std::min(len, t + remaining);
				if (index % 2 == 0 && next > t) {
					if (!open) {
						result.contours.push_back({at(t)});
						result.closed.push_back(0);
						open = true;
					}
					result.contours.back().push_back(at(next));
				}
				remaining -= next - t;
				t = next;
				if (remaining <= 1e-8) {
					index = (index + 1) % pattern.size();
					remaining = pattern[index];
					open = false;
				}
			}
		}
	}
	return result;
}
inline void blurMask(std::vector<std::uint8_t> &mask, int w, int h, double sigma)
{
	if (!(sigma > 0))
		return;
	const int radius = int(std::min(std::ceil(sigma * 3), double(std::max(w, h))));
	std::vector<double> weights(radius + 1);
	double sum = 0;
	for (int i = 0; i <= radius; i++) {
		weights[i] = std::exp(-.5 * i * i / (sigma * sigma));
		sum += weights[i] * (i ? 2 : 1);
	}
	for (auto &v : weights)
		v /= sum;
	std::vector<std::uint8_t> temp(mask.size());
	for (int axis = 0; axis < 2; axis++) {
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				int pos = axis ? y : x, limit = axis ? h : w, stride = axis ? w : 1;
				double v = 0;
				for (int k = std::max(-pos, -radius); k <= std::min(limit - pos - 1, radius); k++)
					v += weights[std::abs(k)] * mask[y * w + x + k * stride];
				temp[y * w + x] = std::uint8_t(v + .5);
			}
		mask.swap(temp);
	}
}
} // namespace canvas2d

void CanvasRenderingContext2D::paintBitmap(const CanvasBitmap &image)
{
	if (!image.pixels || image.width <= 0 || image.height <= 0 || !image.w || !image.h)
		return;
	Path2D rect;
	rect.rect(image.x, image.y, image.w, image.h);
	paintPath(transformed(rect), false, false, &image);
}

void CanvasRenderingContext2D::paintPath(const svg::Path &path, bool outline, bool evenOdd, const CanvasBitmap *bitmap)
{
	using canvas2d::Color;
	using canvas2d::Op;
	auto *surface = drawingCanvas();
	if (!surface || path.empty())
		return;
	const auto &paint = state_->paint;
	const auto m = currentPath().matrix;
	const float det = m.a * m.d - m.b * m.c;
	if (!det || !std::isfinite(det))
		return;
	const svg::Matrix inverse{
		m.d / det, -m.b / det, -m.c / det, m.a / det, (m.c * m.f - m.d * m.e) / det, (m.b * m.e - m.a * m.f) / det};
	svg::Path pieces;
	if (outline) {
		// Stroke in user space, then transform the outline, also for nonuniform scales.
		auto local = path;
		canvas2d::apply(local, inverse);
		if (!state_->lineDash_.empty())
			local = canvas2d::dashed(local, state_->lineDash_, state_->lineDashOffset_);
		auto pen = paint.pen;
		pen.width = float(state_->lineWidth_);
		svg::strokePath(local, pen, pieces.contours);
		canvas2d::apply(pieces, m);
	}
	const auto &shape = outline ? pieces : path;
	double x0, y0, x1, y1;
	if (!pathBounds(shape, x0, y0, x1, y1))
		return;
	const int width = surface->width(), height = surface->height();
	if (width <= 0 || height <= 0)
		return;
	const auto &gradient = outline ? paint.stroke : paint.fill;
	auto solid = Color::native(outline ? state_->strokeStyle_ : state_->fillStyle_);
	solid.a = (outline ? state_->strokeAlpha_ : state_->fillAlpha_) / 255.;
	const auto source = [&](double x, double y) {
		if (!bitmap && !gradient)
			return solid;
		auto p = inverse.apply({float(x + .5), float(y + .5)});
		auto color = gradient ? gradient.sample(p.x, p.y) : solid;
		if (!bitmap)
			return color;
		const auto &im = *bitmap;
		const int col = int(std::clamp((p.x - im.x) / im.w * im.width, 0., double(im.width - 1)));
		const int row = int(std::clamp((p.y - im.y) / im.h * im.height, 0., double(im.height - 1)));
		const auto i = std::size_t(row) * im.width + col;
		auto texel = Color::native(im.pixels[i]);
		if (im.glyph) {
			color.a *= texel.rgb[0];
			return color;
		}
		if (im.alpha)
			texel.a = im.alpha[i] / 255.;
		return texel;
	};
	const double alpha = state_->globalAlpha_ / 255.;
	const bool shadow = paint.castsShadow() && paint.op != Op::copy;
	const bool unbounded = paint.op == Op::copy || paint.op == Op::in || paint.op == Op::out ||
						   paint.op == Op::destIn || paint.op == Op::destAtop;
	auto write = [&](int x, int y, Color color, double coverage) {
		color.a *= alpha * coverage;
		if (!color.a && !unbounded)
			return;
		const auto dest = Color::native(surface->readPixelNative(x, y));
		surface->writePixelNativeExact(x, y, canvas2d::composite(paint.op, color, dest).pixel());
	};
	svg::Rasterizer raster;
	svg::ScratchVector<std::uint8_t> row;
	// Ordinary draws stream rows. Only blurs and operators that replace uncovered
	// destination pixels need to retain coverage beyond the current scanline.
	if (!shadow && !unbounded) {
		int left = int(std::clamp(std::floor(x0), 0., double(width))),
			right = int(std::clamp(std::ceil(x1), 0., double(width)));
		int top = int(std::clamp(std::floor(y0), 0., double(height))),
			bottom = int(std::clamp(std::ceil(y1), 0., double(height)));
		svg::fillCoverage(raster, row, shape.contours, left, top, right, bottom, evenOdd, 1,
						  [&](int y, int x, const std::uint8_t *cov, int n) {
							  for (int i = 0; i < n; ++i)
								  write(x + i, y, source(x + i, y), cov[i] / 255.);
						  });
	} else {
		std::vector<std::uint8_t> mask(std::size_t(width) * height);
		svg::fillCoverage(
			raster, row, shape.contours, 0, 0, width, height, evenOdd, 1,
			[&](int y, int x, const std::uint8_t *cov, int n) { std::copy_n(cov, n, mask.data() + y * width + x); });
		if (shadow) {
			// Rasterize in shadow coordinates so an off-canvas shape can cast a visible shadow.
			const int pad = int(std::min(std::ceil(1.5 * paint.blur), double(std::max(width, height))));
			const int sw = width + 2 * pad, sh = height + 2 * pad;
			const double dx = paint.offsetX + pad, dy = paint.offsetY + pad;
			auto shifted = shape;
			canvas2d::apply(shifted, {1, 0, 0, 1, float(dx), float(dy)});
			std::vector<std::uint8_t> shade(std::size_t(sw) * sh);
			svg::fillCoverage(raster, row, shifted.contours, 0, 0, sw, sh, evenOdd, 1,
							  [&](int y, int x, const std::uint8_t *cov, int n) {
								  for (int i = 0; i < n; ++i)
									  shade[std::size_t(y) * sw + x + i] =
										  std::uint8_t(cov[i] * source(x + i - dx, y - dy).a + .5);
							  });
			canvas2d::blurMask(shade, sw, sh, paint.blur * .5);
			for (int y = 0; y < height; y++)
				for (int x = 0; x < width; x++)
					write(x, y, paint.shadow, shade[std::size_t(y + pad) * sw + x + pad] / 255.);
		}
		for (int y = 0; y < height; y++)
			for (int x = 0; x < width; x++)
				write(x, y, source(x, y), mask[y * width + x] / 255.);
	}
	markDrawDirty();
}
