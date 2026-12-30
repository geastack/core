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
	if (!w || !h)
		return canvasError("IndexSizeError");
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
	for (auto &directions : p.directions)
		for (auto &t : directions) t.transform(m);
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
					if (s < path.directions.size() && j <= path.directions[s].size()) {
						const auto &edge = path.directions[s][j - 1];
						auto tangent = [&](double d) {
							return svg::Point{float(edge.start.x + (edge.end.x - edge.start.x) * d / len),
							                  float(edge.start.y + (edge.end.y - edge.start.y) * d / len)};
						};
						result.setTangents(result.contours.back().size() - 2, {tangent(t), tangent(next)});
					}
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
// The integral of three unit box filters gives the cubic profile of
// an axis-aligned shadow. Evaluate once per row and column.
inline int shadowProfileRadius(float blur)
{
	return int(std::ceil(3 * blur)) / 2;
}
inline std::vector<int> shadowProfile(int count, int start, int length, float blur)
{
	std::vector<int> profile(count);
	auto tail = [](float x) {
		const float t = 1.5f - std::abs(x);
		const float v = t <= 0 ? 0 : t <= 1 ? t * t * t / 6.f : .5f - std::abs(x) * (.75f - x * x / 3.f);
		return x >= 0 ? v : 1 - v;
	};
	const int pad = shadowProfileRadius(blur);
	for (int i = 0; i < count; i++) {
		const int depth = std::min(i - start, start + length - 1 - i);
		if (depth < -pad)
			continue;
		profile[i] = depth >= pad - 1 ? 255 : 255 - int(255 * tail((depth + .5f) / blur));
	}
	return profile;
}
inline bool isAxisBox(const svg::Path &path)
{
	if (path.contours.size() != 1)
		return false;
	const auto &p = path.contours.front();
	if (p.size() != 4)
		return false;
	return (p[0].x == p[1].x && p[1].y == p[2].y && p[2].x == p[3].x && p[3].y == p[0].y) ||
		   (p[0].y == p[1].y && p[1].x == p[2].x && p[2].y == p[3].y && p[3].x == p[0].x);
}
inline std::vector<double> blurWeights(double sigma, int limit)
{
	if (!(sigma > 0))
		return {};
	// Below two pixels use the discrete heat kernel (modified Bessel
	// functions, normalized after truncation). For larger radii use three
	// boxes, widening the last one to keep the kernel centered.
	std::vector<double> weights;
	double sum = 0;
	if (sigma < 2) {
		const double z = sigma * sigma / 2;
		double initial = std::exp(-2 * z);
		for (int n = 0; n < 12; n++) {
			double term = initial, value = term;
			for (int k = 1; k <= 16; k++) {
				term *= z * z / (k * (k + n));
				value += term;
			}
			if (n && value < .01)
				break;
			weights.push_back(value);
			sum += n ? 2 * value : value;
			initial *= z / (n + 1);
		}
	} else {
		int box = int(std::min(std::round(1.879971206 * sigma), double(limit)));
		std::vector<double> line{1};
		for (int count : {box, box, box + (1 - box % 2)}) {
			std::vector<double> next(line.size() + count - 1);
			double running = 0;
			for (std::size_t k = 0; k < next.size(); ++k) {
				if (k < line.size())
					running += line[k];
				if (k >= std::size_t(count))
					running -= line[k - count];
				next[k] = running;
			}
			line.swap(next);
		}
		sum = std::accumulate(line.begin(), line.end(), 0.);
		weights.assign(line.begin() + line.size() / 2, line.end());
	}
	const double normalization = sigma < 2 ? 1. / sum : std::round(4294967296. / sum) / 4294967296.;
	for (auto &v : weights)
		v *= normalization;
	// Small masks use 16 fractional bits for weights and eight for each
	// contribution. Rounding between passes makes their order significant.
	if (sigma < 2)
		for (auto &v : weights)
			v = std::round(v * 65536.);
	return weights;
}
struct MaskBounds {
	int left, top, right, bottom;
	bool empty() const { return left >= right || top >= bottom; }
	void include(int x, int y, int count)
	{
		left = std::min(left, x);
		top = std::min(top, y);
		right = std::max(right, x + count);
		bottom = std::max(bottom, y + 1);
	}
	void expand(int dx, int dy, int w, int h)
	{
		if (empty())
			return;
		left = std::max(0, left - dx);
		top = std::max(0, top - dy);
		right = std::min(w, right + dx);
		bottom = std::min(h, bottom + dy);
	}
};
inline void blurMask(std::vector<std::uint8_t> &mask, int w, int h, MaskBounds &ink,
					 const std::vector<double> &weights, bool small)
{
	if (weights.empty() || ink.empty())
		return;
	const int radius = int(weights.size()) - 1;
	std::vector<std::uint8_t> temp(mask.size());
	for (int pass = 0; pass < 2; pass++) {
		const bool axis = small ? pass == 0 : pass == 1;
		// Glyph bitmaps include transparent padding. Only this axis can
		// increase the nonzero footprint during the current pass.
		const int start = axis ? ink.top : ink.left, end = axis ? ink.bottom : ink.right;
		ink.expand(axis ? 0 : radius, axis ? radius : 0, w, h);
		for (int y = ink.top; y < ink.bottom; y++)
			for (int x = ink.left; x < ink.right; x++) {
				int pos = axis ? y : x, stride = axis ? w : 1;
				double v = 0;
				for (int k = std::max(start - pos, -radius); k <= std::min(end - pos - 1, radius); k++) {
					double product = weights[std::abs(k)] * mask[y * w + x + k * stride];
					v += small ? (int(product) >> 8) / 256. : product;
				}
				temp[y * w + x] = std::uint8_t(v + .5);
			}
		mask.swap(temp);
	}
}
} // namespace canvas2d

template <class Read> static CanvasPattern snapshotPattern(int w, int h, const std::string &repeat, Read read, int imageId = -1)
{
	if (!repeat.empty() && repeat != "repeat" && repeat != "repeat-x" && repeat != "repeat-y" && repeat != "no-repeat")
	{
		canvasError("SyntaxError");
		return {};
	}
	if (w <= 0 || h <= 0)
	{
		canvasError("InvalidStateError");
		return {};
	}
	CanvasPattern p;
	p.tile = std::make_shared<CanvasPattern::Tile>();
	auto &t = *p.tile;
	t.width = w;
	t.height = h;
	t.repeatX = repeat != "repeat-y" && repeat != "no-repeat";
	t.repeatY = repeat != "repeat-x" && repeat != "no-repeat";
	// Paged stills are immutable. Pin them instead of expanding a whole
	// poster into double-precision colors. Mutable sources need a snapshot.
	if (imageId >= 0) {
		t.owner = gea::framework::graphics::ImageReference(imageId);
		if (t.owner.id() < 0) return {};
		t.source = gea::framework::graphics::ImageStore::instance().source(imageId);
		if (!t.source) return {};
		return p;
	}
	t.texels.reserve(std::size_t(w) * h);
	for (int y = 0; y < h; y++)
		for (int x = 0; x < w; x++)
			t.texels.push_back(read(x, y));
	return p;
}
CanvasPattern CanvasRenderingContext2D::createPattern(int id, const std::string &repeat)
{
	auto &store = gea::framework::graphics::ImageStore::instance();
	auto source = store.source(id);
	if (!source)
		return {};
	int w = store.width(id);
	return snapshotPattern(w, store.height(id), repeat,
						   [&](int x, int y)
						   {
							   const auto row = source.row(y, w);
							   auto value = canvas2d::Color::native(row.pixels[x]);
							   if (row.alpha)
								   value.a = row.alpha[x] / 255.;
							   return value;
						   }, source.rows ? id : -1);
}
CanvasPattern CanvasRenderingContext2D::createPattern(NodeHandle source, const std::string &repeat)
{
	if (!source.valid())
		return {};
	const auto *src = sourceCanvasSurface(source.id());
	if (!src)
		return {};
	return snapshotPattern(src->width(), src->height(), repeat,
						   [&](int x, int y) { return canvas2d::Color::native(src->readPixelNative(x, y)); });
}

void CanvasRenderingContext2D::setFilter(const std::string &value)
{
	std::vector<CanvasFilterStep> steps;
	double blur = 0, dx = 0, dy = 0, sigma = 0;
	canvas2d::Color drop;
	if (value != "none")
	{
		std::size_t pos = 0;
		while ((pos = value.find_first_not_of(" ", pos)) != std::string::npos)
		{
			auto open = value.find('(', pos), end = value.find(')', pos);
			if (open == std::string::npos || end == std::string::npos || open > end)
				return;
			auto name = value.substr(pos, open - pos), arg = value.substr(open + 1, end - open - 1);
			if (name == "drop-shadow")
			{
				const char *cursor = arg.c_str();
				auto length = [&](double &out)
				{
					char *last = nullptr;
					out = std::strtod(cursor, &last);
					if (last == cursor || !std::isfinite(out))
						return false;
					if (std::strncmp(last, "px", 2) == 0)
						last += 2;
					else if (out != 0)
						return false;
					cursor = last;
					while (*cursor == ' ')
						cursor++;
					return true;
				};
				if (!length(dx) || !length(dy))
					return;
				if ((*cursor >= '0' && *cursor <= '9') && (!length(sigma) || sigma < 0))
					return;
				svg::Color tint;
				if (!svg::parseColor(*cursor ? cursor : "black", tint))
					return;
				drop = canvas2d::Color::from(tint);
				steps.push_back({name, 0});
				pos = end + 1;
				continue;
			}
			char *rest = nullptr;
			double v = std::strtod(arg.c_str(), &rest);
			if (!std::isfinite(v) || (!arg.empty() && rest == arg.c_str()))
				return;
			std::string unit(rest);
			if (name == "blur")
			{
				if (v < 0 || (unit != "px" && v != 0))
					return;
				blur = std::hypot(blur, v);
			}
			else if (name == "hue-rotate")
			{
				if (unit == "deg")
					v *= 3.141592653589793 / 180;
				else if (unit == "turn")
					v *= 6.283185307179586;
				else if (unit != "rad" && v != 0)
					return;
			}
			else
			{
				if (name != "opacity" && name != "brightness" && name != "contrast" && name != "saturate" &&
					name != "invert" && name != "sepia" && name != "grayscale")
					return;
				if (v < 0)
					return;
				if (arg.empty())
					v = 1;
				if (unit == "%")
					v *= .01;
				else if (!unit.empty())
					return;
				if (name != "brightness" && name != "contrast" && name != "saturate")
					v = std::min(v, 1.);
			}
			steps.push_back({name, v});
			pos = end + 1;
		}
		if (steps.empty())
			return;
	}
	state_->paint.filters = std::move(steps);
	state_->paint.filterBlur = blur;
	state_->paint.dropColor = drop;
	state_->paint.dropX = dx;
	state_->paint.dropY = dy;
	state_->paint.dropBlur = sigma;
	state_->paint.filter = value;
}

static void filterColor(canvas2d::Color &color, const CanvasFilterStep &step)
{
	const auto &name = step.name;
	const double v = step.amount;
	auto &rgb = color.rgb;
	const auto [red, green, blue] = rgb;
	if (name == "opacity")
		color.a *= v;
	else if (name == "sepia")
	{
		const canvas2d::RGB tint{.393 * red + .769 * green + .189 * blue, .349 * red + .686 * green + .168 * blue,
								 .272 * red + .534 * green + .131 * blue};
		for (int i = 0; i < 3; i++)
			rgb[i] += v * (tint[i] - rgb[i]);
	}
	else if (name == "hue-rotate")
	{
		double y = .213 * red + .715 * green + .072 * blue, c = std::cos(v), s = std::sin(v);
		rgb = {y + c * (red - y) + s * (blue - y), y + c * (green - y) + s * (.143 * red + .14 * green - .283 * blue),
			   y + c * (blue - y) + s * (y - red)};
	}
	else
		for (double &ch : rgb)
		{
			if (name == "brightness")
				ch *= v;
			else if (name == "contrast")
				ch = (ch - .5) * v + .5;
			else if (name == "invert")
				ch += v * (1 - 2 * ch);
			else if (name == "grayscale")
				ch += v * (.2126 * red + .7152 * green + .0722 * blue - ch);
			else if (name == "saturate")
				ch += (1 - v) * (.213 * red + .715 * green + .072 * blue - ch);
		}
	for (auto &ch : rgb)
		ch = std::clamp(ch, 0., 1.);
}

void CanvasRenderingContext2D::paintBitmap(const CanvasBitmap &image, bool deviceBitmap)
{
	if (!image.source() || image.width <= 0 || image.height <= 0 || !image.w || !image.h)
		return;
	Path2D rect;
	rect.rect(image.x, image.y, image.w, image.h);
	if (deviceBitmap)
		paintPath(*rect.data, false, false, &image, true);
	else
		paintPath(transformed(rect), false, false, &image);
}

svg::Path CanvasRenderingContext2D::strokeOutline(const svg::Path &path)
{
	const auto m = currentPath().matrix;
	const auto det = m.a * m.d - m.b * m.c;
	if (!det || !std::isfinite(det))
		return {};
	const svg::Matrix inverse{
		m.d / det, -m.b / det, -m.c / det, m.a / det, (m.c * m.f - m.d * m.e) / det, (m.b * m.e - m.a * m.f) / det};
	svg::Path pieces;
	auto local = path;
	canvas2d::apply(local, inverse);
	if (!state_->lineDash_.empty())
		local = canvas2d::dashed(local, state_->lineDash_, state_->lineDashOffset_);
	auto pen = state_->paint.pen;
	pen.width = float(state_->lineWidth_);
	svg::strokePath(local, pen, pieces.contours);
	// A round cap covers the folded inner sector of a tight terminal arc.
	// Its winding can cancel the backwards offset through individual pixels.
	// Restore only sectors inside the cap. A butt cap leaves that region open.
	if (pen.cap == svg::LineCap::Round) {
		for (std::size_t k = 0; k < local.directions.size() && k < local.contours.size(); ++k) {
			const auto &points = local.contours[k];
			if (local.closed[k] || points.empty()) continue;
			const auto &tangents = local.directions[k];
			for (std::size_t i = 0; i < tangents.size() && i + 1 < points.size(); ++i) {
				const auto &t = tangents[i];
				const float a = std::hypot(t.start.x, t.start.y), b = std::hypot(t.end.x, t.end.y);
				if (!(a > 0 && b > 0)) continue;
				const svg::Point u{-t.start.y / a, t.start.x / a}, v{-t.end.y / b, t.end.x / b};
				const float cross = u.x * v.y - u.y * v.x;
				if (std::abs(cross) < 1e-6f) continue;
				const auto p = points[i], q = points[i + 1];
				const float dx = q.x - p.x, dy = q.y - p.y;
				const float ru = (dx * v.y - dy * v.x) / cross;
				const float rv = (dx * u.y - dy * u.x) / cross;
				const float half = std::copysign(pen.width * .5f, cross);
				if (!(ru * half > 0 && rv * half > 0 && std::abs(ru) < std::abs(half) && std::abs(rv) < std::abs(half))) continue;
				const svg::Point center{p.x + ru * u.x, p.y + ru * u.y};
				svg::Point start{p.x + half * u.x, p.y + half * u.y}, end{q.x + half * v.x, q.y + half * v.y};
				auto inside = [&](svg::Point point) {
					const auto last = points.back();
					const float x = point.x - last.x, y = point.y - last.y;
					return x * x + y * y <= half * half * 1.00001f;
				};
				if (!inside(start) || !inside(end) || !inside(center)) continue;
				if (cross < 0) std::swap(start, end);
				pieces.contours.push_back({center, start, end});
			}
		}
	}
	canvas2d::apply(pieces, m);
	return pieces;
}

// The query is in canvas coordinates. Close open subpaths implicitly for
// winding tests and count points on an edge as inside.
static bool canvasContains(const svg::Path &path, double x, double y, const std::string &rule)
{
	if (!std::isfinite(x) || !std::isfinite(y))
		return false;
	int winding = 0;
	for (const auto &c : path.contours)
	{
		if (c.size() < 2)
			continue;
		auto a = c.back();
		for (auto b : c)
		{
			const double cross = (double(b.x) - a.x) * (y - a.y) - (double(b.y) - a.y) * (x - a.x);
			if (!cross && x >= std::min(a.x, b.x) && x <= std::max(a.x, b.x) && y >= std::min(a.y, b.y) &&
				y <= std::max(a.y, b.y))
				return true;
			if (a.y <= y && b.y > y && cross > 0)
				++winding;
			if (b.y <= y && a.y > y && cross < 0)
				--winding;
			a = b;
		}
	}
	return rule == "evenodd" ? (winding & 1) : winding != 0;
}
bool CanvasRenderingContext2D::isPointInPath(double x, double y, const std::string &rule)
{
	return canvasContains(*currentPath().data, x, y, rule);
}
bool CanvasRenderingContext2D::isPointInPath(const Path2D &p, double x, double y, const std::string &rule)
{
	return canvasContains(transformed(p), x, y, rule);
}
bool CanvasRenderingContext2D::isPointInStroke(double x, double y)
{
	return canvasContains(strokeOutline(*currentPath().data), x, y, "nonzero");
}
bool CanvasRenderingContext2D::isPointInStroke(const Path2D &p, double x, double y)
{
	return canvasContains(strokeOutline(transformed(p)), x, y, "nonzero");
}
static bool canvasDescendant(int canvasId, NodeHandle node)
{
#if GEA_CANVAS_SCREEN_ONLY
	return false;
#else
	if (canvasId < 0 || !node.valid())
		return false;
	for (auto p = node.parentHandle(); p.valid(); p = p.parentHandle())
		if (p.id() == canvasId)
			return true;
	return false;
#endif
}
void CanvasRenderingContext2D::drawFocusIfNeeded(NodeHandle element)
{
	Path2D path;
	path.data = currentPath().data;
	save();
	resetTransform();
	drawFocusIfNeeded(path, element);
	restore();
}
void CanvasRenderingContext2D::drawFocusIfNeeded(const Path2D &path, NodeHandle element)
{
#if !GEA_CANVAS_SCREEN_ONLY
	if (!canvasDescendant(nodeId_, element))
		return;
	auto native = queryNativeFocus();
	if ((native.handled ? native.node.id() : Tree::instance().activeInputId()) != element.id())
		return;
	save();
	state_->paint = CanvasPaint{};
	setGlobalAlpha(1);
	setLineWidth(2);
	state_->lineDash_.clear();
	setStrokeStyle("#101010");
	stroke(path);
	restore();
#endif
}
static const gea::framework::graphics::Canvas *drawableSurface(int canvasId, NodeHandle element)
{
#if !GEA_CANVAS_SCREEN_ONLY
	if (canvasDescendant(canvasId, element))
	{
		auto &tree = Tree::instance();
		auto content = tree.getAttribute(canvasId, "content");
		if (content && std::strcmp(content, "drawable") == 0 && tree.hasAttribute(element.id(), "drawable"))
		{
			auto src = sourceCanvasSurface(element.id());
			if (src)
				return src;
			canvasError("NotSupportedError");
			return nullptr;
		}
	}
#endif
	canvasError("InvalidStateError");
	return nullptr;
}
void CanvasRenderingContext2D::drawElementImage(NodeHandle el, double dx, double dy)
{
	if (drawableSurface(nodeId_, el))
		drawImage(el, dx, dy);
}
void CanvasRenderingContext2D::drawElementImage(NodeHandle el, double dx, double dy, double dw, double dh)
{
	if (drawableSurface(nodeId_, el))
		drawImage(el, dx, dy, dw, dh);
}
void CanvasRenderingContext2D::drawElementImage(NodeHandle el, double sx, double sy, double sw, double sh, double dx,
												double dy)
{
	drawElementImage(el, sx, sy, sw, sh, dx, dy, sw, sh);
}
void CanvasRenderingContext2D::drawElementImage(NodeHandle el, double sx, double sy, double sw, double sh, double dx,
												double dy, double dw, double dh)
{
	if (drawableSurface(nodeId_, el))
		drawImage(el, sx, sy, sw, sh, dx, dy, dw, dh);
}

void CanvasRenderingContext2D::reset()
{
	prepareBitmapOnlyDraw();
	if (auto *surface = drawingCanvas())
		dropAppClips(surface);
	state_->stateStack_.clear();
	state_->stateStack_.emplace_back();
	state_->stateStack_.back().clipDepth_ = gAppClipDepth;
	restore();
	beginPath();
	clear();
}

void CanvasRenderingContext2D::paintPath(const svg::Path &path, bool outline, bool evenOdd, const CanvasBitmap *bitmap, bool deviceBitmap)
{
	using canvas2d::Color;
	using canvas2d::Op;
	auto *surface = drawingCanvas();
	if (!surface || path.empty())
		return;
	std::optional<CanvasPaint> filtered;
	if (state_->paint.dropColor.a > 0)
	{
		filtered = state_->paint;
		filtered->shadow = filtered->dropColor;
		filtered->blur = 2 * filtered->dropBlur;
		filtered->offsetX = filtered->dropX;
		filtered->offsetY = filtered->dropY;
	}
	const auto &paint = filtered ? *filtered : state_->paint;
	const auto m = currentPath().matrix;
	const float det = m.a * m.d - m.b * m.c;
	if (!det || !std::isfinite(det))
		return;
	const svg::Matrix inverse{
		m.d / det, -m.b / det, -m.c / det, m.a / det, (m.c * m.f - m.d * m.e) / det, (m.b * m.e - m.a * m.f) / det};
	svg::Path pieces;
	if (outline)
		pieces = strokeOutline(path);
	const auto &shape = outline ? pieces : path;
	double x0, y0, x1, y1;
	if (!pathBounds(shape, x0, y0, x1, y1))
		return;
	const int width = surface->width(), height = surface->height();
	if (width <= 0 || height <= 0)
		return;
	const bool box = canvas2d::isAxisBox(shape);
	const auto &gradient = outline ? paint.stroke : paint.fill;
	auto solid = Color::native(outline ? state_->strokeStyle_ : state_->fillStyle_);
	solid.a = (outline ? state_->strokeAlpha_ : state_->fillAlpha_) / 255.;
	const auto source = [&](double x, double y) {
		if (!bitmap && !gradient)
			return solid;
		auto p = inverse.apply({float(x + .5), float(y + .5)});
		auto color = gradient.pattern.tile ? gradient.pattern.sample(p.x, p.y, paint.imageSmoothingEnabled)
					 : gradient			   ? gradient.sample(p.x, p.y)
										   : solid;
		if (gradient && !gradient.pattern.tile)
		{
			// Centered 8x8 Bayer threshold in device coordinates.
			const unsigned col = unsigned(int(std::fmod(x, 8.)) & 7), row = unsigned(int(std::fmod(y, 8.)) & 7);
			unsigned rank = 0;
			for (int bit = 0; bit < 3; ++bit)
				rank = 4 * rank + (2 * ((col ^ row) >> bit & 1) + (col >> bit & 1));
			for (auto &v : color.rgb)
				if (color.a > 0)
					v = std::clamp(float(v * color.a) + (float(rank) - 31.5f) / (64 * 255), 0.f, float(color.a)) /
						color.a;
		}
		if (!bitmap)
			return color;
		const auto &im = *bitmap;
		// Keep gradient sampling in user space even for a device-resolution mask.
		if (deviceBitmap) p = {float(x + .5), float(y + .5)};
		const double u = im.sx + (p.x - im.x) / im.w * (im.sw ? im.sw : im.width);
		const double v = im.sy + (p.y - im.y) / im.h * (im.sh ? im.sh : im.height);
		auto fetch = [&](int col, int row) {
			const auto scan = im.source().row(row, im.width);
			auto texel = Color::native(scan.pixels[col]);
			if (scan.alpha)
				texel.a = scan.alpha[col] / 255.;
			return texel;
		};
		if (!im.glyph && paint.imageSmoothingEnabled && (im.sw || im.w != im.width || im.h != im.height))
		{
			if (paint.imageSmoothingQuality == "high")
			{
				// Mitchell-Netravali cubic reconstruction, B = C = 1/3.
				auto weight = [](double t)
				{
					t = std::abs(t);
					return t < 1   ? (21 * t * t * t - 36 * t * t + 16) / 18
						   : t < 2 ? (-7 * t * t * t + 36 * t * t - 60 * t + 32) / 18
								   : 0.;
				};
				// Clamp individual taps, not the filter center. The outer
				// lobes still move when the center falls past an edge.
				const double x = u - .5, y = v - .5;
				const int ix = int(std::floor(x)), iy = int(std::floor(y));
				Color result;
				for (int j = iy - 1; j <= iy + 2; j++)
					for (int i = ix - 1; i <= ix + 2; i++)
					{
						auto sample = fetch(std::clamp(i, 0, im.width - 1), std::clamp(j, 0, im.height - 1));
						double k = weight(x - i) * weight(y - j) * sample.a;
						result.a += k;
						for (int ch = 0; ch < 3; ch++)
							result.rgb[ch] += sample.rgb[ch] * k;
					}
				result.a = std::clamp(result.a, 0., 1.);
				if (result.a)
					for (auto &channel : result.rgb)
						channel = std::clamp(channel / result.a, 0., 1.);
				return result;
			}
			// Bilinear taps are relative to pixel centers. Clamp at the
			// source bitmap boundary and interpolate premultiplied samples.
			// Chrome's software low-quality sampler uses four fractional
			// bits per axis. Medium quality preserves the full coordinate.
			auto coordinate = [&](double value, int extent) {
				double t = std::clamp(value - .5, 0., double(extent - 1));
				return paint.imageSmoothingQuality == "low" ? std::floor(t * 16) / 16 : t;
			};
			const double fx = coordinate(u, im.width), fy = coordinate(v, im.height);
			const int x0 = int(fx), y0 = int(fy);
			Color result;
			for (int j = 0; j < 2; j++)
				for (int i = 0; i < 2; i++) {
					const auto pixel = fetch(std::min(x0 + i, im.width - 1), std::min(y0 + j, im.height - 1));
					const double weight = pixel.a * (i ? fx - x0 : 1 - (fx - x0)) * (j ? fy - y0 : 1 - (fy - y0));
					result.a += weight;
					for (int ch = 0; ch < 3; ch++)
						result.rgb[ch] += pixel.rgb[ch] * weight;
				}
			if (result.a)
				for (auto &channel : result.rgb)
					channel /= result.a;
			return result;
		}
		auto texel = fetch(int(std::clamp(u, 0., double(im.width - 1))), int(std::clamp(v, 0., double(im.height - 1))));
		if (im.glyph) {
			color.a *= texel.rgb[0];
			return color;
		}
		return texel;
	};
	const double alpha = state_->globalAlpha_ / 255.;
	const bool shadow = paint.castsShadow() && paint.op != Op::copy;
	const bool unbounded = paint.op == Op::copy || paint.op == Op::in || paint.op == Op::out ||
						   paint.op == Op::destIn || paint.op == Op::destAtop;
	auto write = [&](int x, int y, Color color, double coverage, bool isShadow = false)
	{
		if (!isShadow && !paint.filters.empty())
		{
			for (const auto &step : paint.filters)
				filterColor(color, step);
			// The filtered source goes through a premultiplied 8-bit layer.
			if (color.a > 0)
			{
				double alpha8 = std::floor(color.a * 255);
				for (auto &ch : color.rgb)
				{
					double sample = ch * color.a * 255;
					double quantized = std::ceil(sample - .5);
					ch = alpha8 ? std::min(quantized, alpha8) / alpha8 : 0.;
				}
				color.a = alpha8 / 255;
			}
		}
		[[maybe_unused]] const bool opaqueMask = color.a == 1 && alpha == 1 && !gradient && !bitmap;
		[[maybe_unused]] const double sourceAlpha = color.a * paint.globalAlpha * coverage;
		color.a *= alpha * coverage;
		if (!color.a && !unbounded)
			return;
		auto dest = Color::native(surface->readPixelNative(x, y));
#if GEA_PIXEL_FORMAT_IS_8888
		// A filtered shadow is a premultiplied mask before blending.
		if (isShadow && paint.op != Op::over && coverage > 0)
		{
			const int a = Color::byte(sourceAlpha);
			if (a)
				for (auto &v : color.rgb)
				{
					const int premul = int(std::round(v * paint.shadow.a * paint.globalAlpha * 255));
					v = ((premul * (Color::byte(coverage) + 1)) >> 8) / double(a);
				}
		}
		switch (paint.op)
		{
		case Op::in:
		case Op::out:
		case Op::destOver:
		case Op::destIn:
		case Op::destOut:
		case Op::destAtop:
		case Op::xorOp:
		case Op::atop:
		case Op::lighter:
		case Op::copy:
		case Op::multiply:
		case Op::screen:
		case Op::overlay:
		case Op::darken:
		case Op::lighten:
		case Op::hard:
		case Op::difference:
		case Op::exclusion:
			color.a = sourceAlpha;
			surface->writePixelNativeExact(x, y, canvas2d::compositeBytes(paint.op, color, dest).pixel());
			return;
		case Op::dodge:
		case Op::burn:
		case Op::soft:
		case Op::hue:
		case Op::saturation:
		case Op::color:
		case Op::luminosity:
			if (dest.a > 0 && dest.a < 1)
			{
				for (double &v : dest.rgb)
					v = std::round(v * dest.a * 255) / (dest.a * 255);
				dest.a = Color::byte(dest.a) * (1.f / 255.f);
			}
			color.a = sourceAlpha;
			break;
		default:
			break;
		}
		// The scalar mask blitter scales each premultiplied term separately.
		if (paint.op == Op::over && opaqueMask && dest.a == 1 && coverage < 1)
		{
			const int a = Color::byte(coverage);
			for (int i = 0; i < 3; i++)
			{
				const int front = Color::byte(color.rgb[i]) * (a + 1);
				const int back = Color::byte(dest.rgb[i]) * (256 - a);
				color.rgb[i] = ((front >> 8) + (back >> 8)) / 255.;
			}
			color.a = 1;
			surface->writePixelNativeExact(x, y, color.pixel());
			return;
		}
		if (paint.op == Op::over && !gradient && !bitmap && coverage == 1)
		{
			surface->writePixelNativeExact(x, y, canvas2d::compositeBytes(paint.op, color, dest).pixel());
			return;
		}
#endif
		surface->writePixelNativeExact(x, y, canvas2d::composite(paint.op, color, dest).pixel());
	};
	svg::Rasterizer raster;
	svg::ScratchVector<std::uint8_t> row;
	// Ordinary draws stream rows. Only blurs and operators that replace uncovered
	// destination pixels need to retain coverage beyond the current scanline.
	if (!shadow && !unbounded && !paint.filterBlur)
	{
		int left = int(std::clamp(std::floor(x0), 0., double(width))),
			right = int(std::clamp(std::ceil(x1), 0., double(width)));
		int top = int(std::clamp(std::floor(y0), 0., double(height))),
			bottom = int(std::clamp(std::ceil(y1), 0., double(height)));
		// A mitered rectangular stroke is the difference of two rectangles.
		// Accumulating its four joins independently overpaints the inner corners.
		if (outline && m.b == 0 && m.c == 0 && !path.closed.empty() && path.closed.front() &&
			canvas2d::isAxisBox(path) && paint.pen.join == svg::LineJoin::Miter &&
			paint.pen.miterLimit >= std::sqrt(2.) && state_->lineDash_.empty()) {
			double ix0 = x0 + std::abs(m.a) * state_->lineWidth_, ix1 = x1 - std::abs(m.a) * state_->lineWidth_;
			double iy0 = y0 + std::abs(m.d) * state_->lineWidth_, iy1 = y1 - std::abs(m.d) * state_->lineWidth_;
			auto area = [](double lo, double hi, int p) {
				return std::clamp(std::min(hi, p + 1.) - std::max(lo, double(p)), 0., 1.);
			};
			auto hole = [&](double lo, double hi, int p) {
				return int(std::floor(255 * area(lo, hi, p) + (lo > p ? 0. : .5)));
			};
			for (int y = top; y < bottom; y++)
				for (int x = left; x < right; x++) {
					int outer = std::min(255, int(std::round(256 * area(x0, x1, x) * area(y0, y1, y))));
					int inner = (hole(ix0, ix1, x) * hole(iy0, iy1, y) + 127) / 255;
					write(x, y, source(x, y), std::max(0, outer - inner) / 255.);
				}
		} else if (box) {
			auto overlap = [](double lo, double hi, int p) {
				return std::clamp(int(std::round(256 * (std::min(hi, p + 1.) - std::max(lo, double(p))))), 0, 256);
			};
			for (int y = top; y < bottom; y++)
				for (int x = left; x < right; x++) {
					const int coverage = (overlap(x0, x1, x) * overlap(y0, y1, y) + 128) >> 8;
					write(x, y, source(x, y), std::min(255, coverage) / 255.);
				}
		} else
			svg::fillCoverage(raster, row, shape.contours, left, top, right, bottom, evenOdd, 1,
							  [&](int y, int x, const std::uint8_t *cov, int n) {
								  for (int i = 0; i < n; ++i)
									  write(x + i, y, source(x + i, y), cov[i] / 255.);
							  });
	} else {
		// Keep the full raster's coordinates and strip boundaries. Translating
		// edges into a cropped mask can change antialiasing at fractional pixels.
		auto scan = [&](const svg::EdgeList &edges, int w, int h, auto emit) {
			if (edges.empty())
				return;
			const int top = int(std::clamp(std::floor(double(edges.front().a.y)), 0., double(h)));
			double end = 0;
			for (const auto &edge : edges)
				end = std::max(end, double(edge.b.y));
			const int bottom = int(std::min(std::ceil(end), double(h)));
			if (bottom <= top)
				return;
			svg::fillCoverageBytes(raster, row, edges, 0, 0, w, h, evenOdd, 1, emit, top, bottom);
		};
		if (shadow && !bitmap && !gradient && solid.a == 1 && paint.blur >= 1 &&
			paint.blur <= std::max(width, height) && box && x0 == std::floor(x0) && x1 == std::floor(x1) &&
			y0 == std::floor(y0) && y1 == std::floor(y1) && std::abs(x0 + paint.offsetX) < 1e8 &&
			std::abs(y0 + paint.offsetY) < 1e8 && x1 - x0 < 1e8 && y1 - y0 < 1e8 &&
			std::min(x1 - x0, y1 - y0) >= 2 * int(std::ceil(3 * paint.blur) / 2) + 3) {
			const int xStart = int(std::round(x0 + paint.offsetX)), yStart = int(std::round(y0 + paint.offsetY));
			const int w = int(x1 - x0), h = int(y1 - y0);
			auto horizontal = canvas2d::shadowProfile(width, xStart, w, paint.blur);
			auto vertical = canvas2d::shadowProfile(height, yStart, h, paint.blur);
			const int pad = canvas2d::shadowProfileRadius(paint.blur);
			const int right = unbounded ? width : std::min(width, xStart + w + pad);
			const int bottom = unbounded ? height : std::min(height, yStart + h + pad);
			for (int y = unbounded ? 0 : std::max(0, yStart - pad); y < bottom; y++)
				for (int x = unbounded ? 0 : std::max(0, xStart - pad); x < right; x++)
					write(x, y, paint.shadow, ((horizontal[x] * vertical[y] + 127) / 255) / 255., true);
		} else if (shadow) {
			// Rasterize in shadow coordinates so an off-canvas shape can cast a visible shadow.
			const int pad = int(std::min(std::ceil(1.5 * paint.blur), double(std::max(width, height))));
			const int sw = width + 2 * pad, sh = height + 2 * pad;
			const double dx = paint.offsetX + pad, dy = paint.offsetY + pad;
			auto shifted = shape;
			canvas2d::apply(shifted, {1, 0, 0, 1, float(dx), float(dy)});
			svg::EdgeList edges;
			svg::buildEdges(shifted.contours, edges);
			const double sigma = paint.blur * .5;
			const auto weights = canvas2d::blurWeights(sigma, std::max(sw, sh));
			const int radius = std::max(0, int(weights.size()) - 1);
			canvas2d::MaskBounds mask{0, 0, sw, sh};
			if (!unbounded) {
				// Measure actual runs so even a nearly horizontal edge rounded
				// onto a scanline is retained. The kernel support can exceed pad
				// for small blurs. Outside this rectangle both passes see zero.
				mask = {sw, sh, 0, 0};
				scan(edges, sw, sh, [&](int y, int x, const std::uint8_t *, int n) {
					mask.include(x, y, n);
				});
				mask.expand(radius, radius, sw, sh);
			}
			if (!mask.empty()) {
				const int w = mask.right - mask.left, h = mask.bottom - mask.top;
				canvas2d::MaskBounds ink{w, h, 0, 0};
				std::vector<std::uint8_t> shade(std::size_t(w) * h);
				scan(edges, sw, sh, [&](int y, int x, const std::uint8_t *cov, int n) {
					auto *dst = shade.data() + std::size_t(y - mask.top) * w + (x - mask.left);
					for (int i = 0; i < n; ++i) {
						dst[i] = std::uint8_t(cov[i] * source(x + i - dx, y - dy).a + .5);
						if (dst[i])
							ink.include(x + i - mask.left, y - mask.top, 1);
					}
				});
				canvas2d::blurMask(shade, w, h, ink, weights, sigma < 2);
				if (unbounded)
					ink = {0, 0, w, h};
				const int ox = mask.left - pad, oy = mask.top - pad;
				for (int y = std::max(-oy, ink.top); y < std::min(height - oy, ink.bottom); y++)
					for (int x = std::max(-ox, ink.left); x < std::min(width - ox, ink.right); x++)
						write(x + ox, y + oy, paint.shadow, shade[std::size_t(y) * w + x] / 255., true);
			}
		}
		// Transparent source pixels matter only for destination-replacing
		// operators. Otherwise draw the covered runs directly over the shadow.
		svg::EdgeList edges;
		svg::buildEdges(shape.contours, edges);
		if (unbounded || paint.filterBlur > 0) {
			std::vector<std::uint8_t> mask(std::size_t(width) * height);
			scan(edges, width, height, [&](int y, int x, const std::uint8_t *cov, int n) {
				std::copy_n(cov, n, mask.data() + std::size_t(y) * width + x);
			});
			if (paint.filterBlur > 0)
			{
				std::array<std::vector<std::uint8_t>, 4> planes;
				for (auto &plane : planes)
					plane.resize(mask.size());
				for (int y = 0; y < height; y++)
					for (int x = 0; x < width; x++)
					{
						auto i = y * width + x;
						auto pixel = source(x, y);
						double a = pixel.a * mask[i] / 255.;
						for (int ch = 0; ch < 3; ch++)
							planes[ch][i] = Color::byte(pixel.rgb[ch] * a);
						planes[3][i] = Color::byte(a);
					}
				for (auto &plane : planes)
					{
					canvas2d::MaskBounds ink{0, 0, width, height};
					canvas2d::blurMask(plane, width, height, ink, canvas2d::blurWeights(paint.filterBlur, std::max(width, height)), paint.filterBlur < 2);
				}
				for (int y = 0; y < height; y++)
					for (int x = 0; x < width; x++)
					{
						auto i = y * width + x;
						Color color;
						color.a = planes[3][i] / 255.;
						if (color.a)
							for (int ch = 0; ch < 3; ch++)
								color.rgb[ch] = double(planes[ch][i]) / planes[3][i];
						write(x, y, color, 1);
					}
			}
			else
				for (int y = 0; y < height; y++)
					for (int x = 0; x < width; x++)
						write(x, y, source(x, y), mask[y * width + x] / 255.);
		} else {
			scan(edges, width, height, [&](int y, int x, const std::uint8_t *cov, int n) {
				for (int i = 0; i < n; ++i)
					write(x + i, y, source(x + i, y), cov[i] / 255.);
			});
		}
	}
	markDrawDirty();
}
