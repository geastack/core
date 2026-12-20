// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "canvas_path.h"
#include "pixel.h"

namespace gea::embedded::ui
{
namespace canvas2d
{
using RGB = std::array<double, 3>;
struct Color {
	RGB rgb{};
	double a = 0;
	static Color from(svg::Color c) { return {{c.r / 255., c.g / 255., c.b / 255.}, c.a / 255.}; }
	static Color native(gea::framework::graphics::pixel::native_t p)
	{
		int r, g, b, a;
		gea::framework::graphics::pixel::unpackNative8(p, &r, &g, &b, &a);
		return {{r / 255., g / 255., b / 255.}, a / 255.};
	}
	static int byte(double x) { return int(std::clamp(x, 0., 1.) * 255 + .5); }
	auto pixel() const
	{
		return gea::framework::graphics::pixel::packNative8(byte(rgb[0]), byte(rgb[1]), byte(rgb[2]), byte(a));
	}
};
enum class Op {
	over,
	in,
	out,
	atop,
	destOver,
	destIn,
	destOut,
	destAtop,
	lighter,
	copy,
	xorOp,
	multiply,
	screen,
	overlay,
	darken,
	lighten,
	dodge,
	burn,
	hard,
	soft,
	difference,
	exclusion,
	hue,
	saturation,
	color,
	luminosity
};
inline constexpr const char *names[] = {"source-over",
										"source-in",
										"source-out",
										"source-atop",
										"destination-over",
										"destination-in",
										"destination-out",
										"destination-atop",
										"lighter",
										"copy",
										"xor",
										"multiply",
										"screen",
										"overlay",
										"darken",
										"lighten",
										"color-dodge",
										"color-burn",
										"hard-light",
										"soft-light",
										"difference",
										"exclusion",
										"hue",
										"saturation",
										"color",
										"luminosity"};
inline double lum(RGB v) { return .3 * v[0] + .59 * v[1] + .11 * v[2]; }
inline double sat(RGB v) { return *std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end()); }
inline RGB setLum(RGB v, double l)
{
	double d = l - lum(v);
	for (double &c : v)
		c += d;
	const double lo = *std::min_element(v.begin(), v.end()), hi = *std::max_element(v.begin(), v.end());
	if (lo < 0)
		for (double &c : v)
			c = l + (c - l) * l / (l - lo);
	if (hi > 1)
		for (double &c : v)
			c = l + (c - l) * (1 - l) / (hi - l);
	return v;
}
inline RGB setSat(RGB v, double s)
{
	const double lo = *std::min_element(v.begin(), v.end()), span = sat(v);
	for (double &c : v)
		c = span ? (c - lo) * s / span : 0;
	return v;
}
inline RGB blend(Op op, RGB b, RGB s)
{
	switch (op) {
	case Op::hue:
		return setLum(setSat(s, sat(b)), lum(b));
	case Op::saturation:
		return setLum(setSat(b, sat(s)), lum(b));
	case Op::color:
		return setLum(s, lum(b));
	case Op::luminosity:
		return setLum(b, lum(s));
	default:
		break;
	}
	for (int i = 0; i < 3; i++) {
		const double x = b[i], y = s[i];
		switch (op) {
		case Op::multiply:
			s[i] = x * y;
			break;
		case Op::screen:
			s[i] = x + y - x * y;
			break;
		case Op::overlay:
		case Op::hard:
			s[i] = (op == Op::overlay ? x : y) <= .5 ? 2 * x * y : 1 - 2 * (1 - x) * (1 - y);
			break;
		case Op::darken:
			s[i] = std::min(x, y);
			break;
		case Op::lighten:
			s[i] = std::max(x, y);
			break;
		case Op::dodge:
			s[i] = x == 0 ? 0 : y == 1 ? 1 : std::min(1., x / (1 - y));
			break;
		case Op::burn:
			s[i] = x == 1 ? 1 : y == 0 ? 0 : 1 - std::min(1., (1 - x) / y);
			break;
		case Op::soft:
			s[i] = y <= .5 ? x - (1 - 2 * y) * x * (1 - x)
						   : x + (2 * y - 1) * ((x <= .25 ? ((16 * x - 12) * x + 4) * x : std::sqrt(x)) - x);
			break;
		case Op::difference:
			s[i] = std::abs(x - y);
			break;
		case Op::exclusion:
			s[i] = x + y - 2 * x * y;
			break;
		default:
			break;
		}
	}
	return s;
}
inline Color composite(Op op, Color s, Color b)
{
	double fa = 1, fb = 1 - s.a;
	switch (op) {
	case Op::over:
		break;
	case Op::in:
		fa = b.a;
		fb = 0;
		break;
	case Op::out:
		fa = 1 - b.a;
		fb = 0;
		break;
	case Op::atop:
		fa = b.a;
		break;
	case Op::destOver:
		fa = 1 - b.a;
		fb = 1;
		break;
	case Op::destIn:
		fa = 0;
		fb = s.a;
		break;
	case Op::destOut:
		fa = 0;
		break;
	case Op::destAtop:
		fa = 1 - b.a;
		fb = s.a;
		break;
	case Op::lighter:
		fb = 1;
		break;
	case Op::copy:
		fb = 0;
		break;
	case Op::xorOp:
		fa = 1 - b.a;
		break;
	default: {
		auto mixed = blend(op, b.rgb, s.rgb);
		for (int i = 0; i < 3; i++)
			s.rgb[i] += (mixed[i] - s.rgb[i]) * b.a;
	}
	}
	s.a *= fa;
	b.a *= fb;
	Color out;
	out.a = std::min(1., s.a + b.a);
	if (out.a)
		for (int i = 0; i < 3; i++)
			out.rgb[i] = std::min(1., (s.rgb[i] * s.a + b.rgb[i] * b.a) / out.a);
	return out;
}
} // namespace canvas2d

class CanvasGradient
{
	using Color = canvas2d::Color;
	struct Stop {
		double offset;
		Color color;
	};
	struct Data {
		enum Kind { linear, radial, conic } kind;
		double x, y, r, u, v, s;
		std::vector<Stop> stops;
	};
	std::shared_ptr<Data> data;

  public:
	CanvasGradient() = default;
	explicit operator bool() const { return bool(data); }
	static CanvasGradient linear(double x, double y, double u, double v)
	{
		return make({Data::linear, x, y, 0, u, v, 0, {}});
	}
	static CanvasGradient radial(double x, double y, double r, double u, double v, double s)
	{
		return make({Data::radial, x, y, r, u, v, s, {}});
	}
	static CanvasGradient conic(double angle, double x, double y)
	{
		return make({Data::conic, x, y, angle, 0, 0, 0, {}});
	}
	void addColorStop(double offset, const std::string &value) const
	{
		svg::Color c;
		if (!data || !(offset >= 0 && offset <= 1) || !svg::parseColor(value.c_str(), c))
			return;
		auto &stops = data->stops;
		stops.insert(
			std::upper_bound(stops.begin(), stops.end(), offset, [](double t, const Stop &p) { return t < p.offset; }),
			{offset, Color::from(c)});
	}
	Color sample(double x, double y) const
	{
		auto &g = *data;
		if (g.stops.empty())
			return {};
		x -= g.x;
		y -= g.y;
		double dx = g.u - g.x, dy = g.v - g.y, dr = g.s - g.r, t = 0;
		if (g.kind == Data::linear) {
			double len = dx * dx + dy * dy;
			if (!len)
				return {};
			t = (x * dx + y * dy) / len;
		} else if (g.kind == Data::conic) {
			t = (std::atan2(y, x) - g.r) / 6.283185307179586;
			t -= std::floor(t);
		} else {
			const double a = dx * dx + dy * dy - dr * dr, b = x * dx + y * dy + dr * g.r, c = x * x + y * y - g.r * g.r;
			const double disc = b * b - a * c;
			if (disc < 0 || (a == 0 && b == 0))
				return {};
			if (a == 0)
				t = c / (2 * b);
			else {
				double t0 = (b - std::sqrt(disc)) / a, t1 = (b + std::sqrt(disc)) / a;
				t = std::max(t0, t1);
				if (g.r + t * dr < 0)
					t = std::min(t0, t1);
			}
			if (g.r + t * dr < 0)
				return {};
		}
		auto i =
			std::upper_bound(g.stops.begin(), g.stops.end(), t, [](double z, const Stop &p) { return z < p.offset; });
		if (i == g.stops.begin())
			return i->color;
		if (i == g.stops.end())
			return g.stops.back().color;
		const auto &lo = *(i - 1);
		double f = (t - lo.offset) / (i->offset - lo.offset);
		Color result = lo.color;
		for (int j = 0; j < 3; j++)
			result.rgb[j] += f * (i->color.rgb[j] - result.rgb[j]);
		result.a += f * (i->color.a - result.a);
		return result;
	}

  private:
	static CanvasGradient make(Data d)
	{
		CanvasGradient g;
		g.data = std::make_shared<Data>(std::move(d));
		return g;
	}
};

struct CanvasBitmap {
	const gea::framework::graphics::pixel::native_t *pixels;
	const std::uint8_t *alpha;
	int width, height;
	double x, y, w, h;
	bool glyph = false;
};

struct CanvasPaint {
	CanvasGradient fill, stroke;
	double globalAlpha = 1; // Preserve the API value independently of the 8-bit draw commands.
	canvas2d::Op op = canvas2d::Op::over;
	canvas2d::Color shadow;
	std::string shadowName = "rgba(0, 0, 0, 0)";
	double blur = 0, offsetX = 0, offsetY = 0;
	svg::StrokeStyle pen{1, svg::LineCap::Butt, svg::LineJoin::Miter, 10};
	bool castsShadow() const { return shadow.a > 0 && (blur > 0 || offsetX != 0 || offsetY != 0); }
	bool effects(bool outline = false) const
	{
		return (outline ? bool(stroke) : bool(fill)) || op != canvas2d::Op::over || castsShadow();
	}
};
} // namespace gea::embedded::ui
