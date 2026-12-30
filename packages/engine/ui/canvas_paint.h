// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <image.h>
#include "canvas_path.h"
#include "pixel.h"
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif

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
	static int byte(double x) { return int(std::nearbyint(float(std::clamp(x, 0., 1.)) * 255.f)); }
	auto pixel() const
	{
		// Browser backing stores quantize premultiplied components before readback.
		const int alpha = byte(a);
		auto channel = [&](double value) {
#if GEA_PIXEL_FORMAT_IS_8888
			if (!alpha)
				return 0;
			if (alpha < 255) {
				constexpr float unit = 1.f / 255;
				const float component = std::nearbyint(float(std::clamp(value, 0., 1.) * a) * 255.f);
				const float reciprocal = 1.f / (alpha * unit);
				return int(std::nearbyint((component * unit) * reciprocal * 255.f));
			}
#endif
			return byte(value);
		};
		return gea::framework::graphics::pixel::packNative8(channel(rgb[0]), channel(rgb[1]), channel(rgb[2]), alpha);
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
// Keep source and destination premultiplied through byte-based blend operations.
// The advanced modes below use full-precision straight color instead.
inline Color compositeBytes(Op op, Color source, Color dest)
{
	const int a = int(std::round(float(source.a) * 255.f));
	const int b = Color::byte(dest.a);
	auto scale = [](int v) { return (v + 127) / 255; };
	auto channel = [&](int s, int d) {
		switch (op) {
		case Op::over:
			return s + ((d * (256 - a)) >> 8);
		case Op::in:
			return scale(s * b);
		case Op::out:
			return scale(s * (255 - b));
		case Op::destIn:
			return scale(d * a);
		case Op::destOut:
			return scale(d * (255 - a));
		case Op::destOver:
			return d + scale(s * (255 - b));
		case Op::destAtop:
			return scale(d * a + s * (255 - b));
		case Op::xorOp:
			return scale(s * (255 - b) + d * (255 - a));
		case Op::copy:
			return s;
		case Op::lighter:
			return std::min(255, s + d);
		case Op::atop:
			return scale(s * b + d * (255 - a));
		case Op::multiply:
			return scale(s * (255 - b) + d * (255 - a) + s * d);
		case Op::screen:
			return s + d - scale(s * d);
		case Op::darken:
			return s + d - scale(std::max(s * b, d * a));
		case Op::lighten:
			return s + d - scale(std::min(s * b, d * a));
		case Op::difference:
			return s + d - 2 * scale(std::min(s * b, d * a));
		case Op::exclusion:
			return s + d - 2 * scale(s * d);
		case Op::overlay:
		case Op::hard: {
			const bool low = op == Op::overlay ? 2 * d <= b : 2 * s <= a;
			const int overlap = low ? 2 * s * d : a * b - 2 * (a - s) * (b - d);
			return scale(s * (255 - b) + d * (255 - a) + overlap);
		}
		default:
			return 0;
		}
	};
	const int alpha = op <= Op::xorOp ? channel(a, b) : a + b - scale(a * b);
	Color result;
	if (!alpha)
		return result;
	result.a = alpha / 255.;
	for (int i = 0; i < 3; i++) {
		const float component = float(source.rgb[i]) * float(source.a);
		const bool isolated = op == Op::over || op == Op::in || op == Op::out || op == Op::destAtop;
		const int s = isolated ? scale(Color::byte(source.rgb[i]) * a) : int(std::round(component * 255.f));
		const int d = int(std::round(dest.rgb[i] * b));
		result.rgb[i] = std::clamp(channel(s, d), 0, alpha) / double(alpha);
	}
	return result;
}
inline Color composite(Op op, Color s, Color b)
{
	// Dodge is evaluated on premultiplied floats. The reciprocal is
	// sensitive to rounding close to the saturation boundary.
	if (op == Op::dodge && b.a == 1 && s.a > 0) {
		const float alpha = s.a;
		for (int i = 0; i < 3; i++) {
			const float d = Color::byte(b.rgb[i]) * (1.f / 255.f);
			const float src = float(s.rgb[i]) * alpha;
			float ratio = 0;
			if (d && src == alpha)
				ratio = 1;
			else if (d) {
				const float denom = alpha - src;
#if defined(__aarch64__) && defined(__ARM_NEON)
				const float seed = vrecpes_f32(denom);
				const float reciprocal = seed * vrecpss_f32(denom, seed);
#else
				const float reciprocal = 1.f / denom;
#endif
				ratio = std::min(1.f, (d * alpha) * reciprocal);
			}
			b.rgb[i] = std::fma(alpha, ratio, d * (1.f - alpha));
		}
		return b;
	}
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
	if (op >= Op::dodge && out.a < 1)
		out.a = std::min(1.f, float(s.a) + float(b.a));
	if (out.a)
		for (int i = 0; i < 3; i++)
			out.rgb[i] = std::min(1., (s.rgb[i] * s.a + b.rgb[i] * b.a) / out.a);
	return out;
}
} // namespace canvas2d

class CanvasPattern {
 public:
	using Color=canvas2d::Color;
	struct Tile {
		int width,height;
		bool repeatX,repeatY;
		std::vector<Color> texels;
		gea::framework::graphics::ImageReference owner;
		gea::framework::graphics::ImageSource source{};
		svg::Matrix matrix;
	};
	std::shared_ptr<Tile> tile;
	explicit operator bool() const { return bool(tile); }
	void setTransform(svg::Matrix m={}) const { if(tile)tile->matrix=m; }
	template<class M> void setTransform(const M &m) const {setTransform(Path2D::readTransform(m));}
	Color sample(double x,double y,bool smooth) const {
		auto &t=*tile;
		const auto m=t.matrix;
		double det=m.a*m.d-m.b*m.c;
		if(!det)return {};
		x-=m.e;y-=m.f;
		double u=(m.d*x-m.c*y)/det,v=(m.a*y-m.b*x)/det;
		if(!std::isfinite(u)||!std::isfinite(v))return {};
		auto index=[](double z,int n,bool repeat){
			if(!repeat&&(z<0||z>=n))return -1;
			int k=int(std::fmod(std::floor(z),double(n)));
			return k<0?k+n:k;
		};
		auto at=[&](double col,double row){
			int i=index(col,t.width,t.repeatX),j=index(row,t.height,t.repeatY);
			if (i < 0 || j < 0) return Color{};
			if (!t.source) return t.texels[j*t.width+i];
			const auto scan = t.source.row(j, t.width);
			auto value = Color::native(scan.pixels[i]);
			if (scan.alpha) value.a = scan.alpha[i] / 255.;
			return value;
		};
		if(!smooth)return at(u,v);
		u-=.5;v-=.5;
		double fx=u-std::floor(u),fy=v-std::floor(v);
		if(!fx&&!fy)return at(u,v);
		Color out;
		for(int j=0;j<2;j++)for(int i=0;i<2;i++){
			const auto c=at(u+i,v+j);
			double weight=c.a*(i?fx:1-fx)*(j?fy:1-fy);
			out.a+=weight;
			for(int k=0;k<3;k++)out.rgb[k]+=weight*c.rgb[k];
		}
		if(out.a)for(auto &channel:out.rgb)channel/=out.a;
		return out;
	}
};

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
	CanvasPattern pattern;
	CanvasGradient() = default;
	explicit CanvasGradient(const CanvasPattern &v):pattern(v){}
	explicit operator bool() const { return bool(data)||bool(pattern.tile); }
	static CanvasGradient linear(double x, double y, double u, double v)
	{
		return make({Data::linear, x, y, 0, u, v, 0, {}});
	}
	static CanvasGradient radial(double x, double y, double r, double u, double v, double s)
	{
		if (r < 0 || s < 0) {
			canvasError("IndexSizeError");
			return {};
		}
		return make({Data::radial, x, y, r, u, v, s, {}});
	}
	static CanvasGradient conic(double angle, double x, double y)
	{
		return make({Data::conic, x, y, angle, std::cos(float(angle)), std::sin(float(angle)), 0, {}});
	}
	void addColorStop(double offset, const std::string &value) const
	{
		svg::Color c;
		if (!data)
			return;
		if (offset < 0 || offset > 1)
			return canvasError("IndexSizeError");
		if (!std::isfinite(offset))
			return canvasError("TypeError");
		if (!svg::parseColor(value.c_str(), c))
			return canvasError("SyntaxError");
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
			// Sweep gradient in local coordinates. Use the same minimax approximation
			// to atan(z)/(2*pi) as Skia's CPU raster pipeline before dithering.
			const float u = x * g.u + y * g.v, v = y * g.u - x * g.v;
			const float ax = std::abs(u), ay = std::abs(v);
			if (ax || ay) {
				const float q = std::min(ax, ay) / std::max(ax, ay), z = q * q;
				float angle =
					q * std::fma(z, std::fma(z, std::fma(z, -.00705473823f, .0247610193f), -.0518539697f), .159121171f);
				if (ay > ax)
					angle = .25f - angle;
				if (u < 0)
					angle = .5f - angle;
				t = v < 0 ? 1.f - angle : angle;
			}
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
			result.rgb[j] = std::fma(float(f), float(i->color.rgb[j]) - float(result.rgb[j]), float(result.rgb[j]));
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
	double sx = 0, sy = 0, sw = 0, sh = 0;
	const gea::framework::graphics::ImageRow *rows = nullptr;
	gea::framework::graphics::ImageSource source() const { return {pixels, alpha, rows}; }
};

struct CanvasFilterStep {
	std::string name;
	double amount;
};
struct CanvasPaint {
	std::vector<CanvasFilterStep> filters;
	double filterBlur=0;
	canvas2d::Color dropColor;
	double dropX=0,dropY=0,dropBlur=0;
	std::string direction = "inherit";
	std::string lang = "inherit";
	bool boldText = false, italicText = false;
	std::string fontStretch = "normal";
	std::string fontKerning = "auto";
	std::string fontVariantCaps = "normal";
	std::string textRendering = "auto";
	std::string letterSpacing = "0px";
	std::string wordSpacing = "0px";
	bool imageSmoothingEnabled = true;
	std::string imageSmoothingQuality = "low";
	std::string filter = "none";

	double letterPx=0, wordPx=0;
	bool spaced() const { return letterPx!=0 || wordPx!=0; }
	std::string align = "start", baseline = "alphabetic";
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
		return (outline ? bool(stroke) : bool(fill)) || op != canvas2d::Op::over || castsShadow() || filter!="none";
	}
};
} // namespace gea::embedded::ui
