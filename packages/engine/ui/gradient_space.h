// Gradient color interpolation spaces (CSS Images 4 / CSS Color 4).
//
// A gradient's `in <colorspace> [<hue-interpolation-method>]` is carried as one
// byte: the space in the low four bits, the hue method above them. sRGB (0) is
// the default and keeps the drawer's own integer interpolation.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>

namespace gea::embedded::ui::gradient_space {

enum Space : std::uint8_t {
	kSrgb = 0,
	kSrgbLinear,
	kHsl,
	kHwb,
	kOklab,
	kOklch,
	kLab,
	kLch,
	kXyzD65,
	kXyzD50,
};

enum HueMethod : std::uint8_t { kShorter = 0, kLonger, kIncreasing, kDecreasing };

constexpr std::uint8_t pack(int space, int hue) { return static_cast<std::uint8_t>((space & 15) | ((hue & 3) << 4)); }
constexpr int spaceOf(std::uint8_t packed) { return packed & 15; }
constexpr int hueOf(std::uint8_t packed) { return (packed >> 4) & 3; }

// The space a keyword names, -1 for none. Spaces outside the sRGB gamut
// (display-p3, a98-rgb, prophoto-rgb, rec2020) interpolate as sRGB here: the
// rig and the boards paint sRGB only.
inline int spaceFromKeyword(const std::string &word)
{
	if (word == "srgb" || word == "display-p3" || word == "a98-rgb" || word == "prophoto-rgb" || word == "rec2020") return kSrgb;
	if (word == "srgb-linear") return kSrgbLinear;
	if (word == "hsl") return kHsl;
	if (word == "hwb") return kHwb;
	if (word == "oklab") return kOklab;
	if (word == "oklch") return kOklch;
	if (word == "lab") return kLab;
	if (word == "lch") return kLch;
	if (word == "xyz" || word == "xyz-d65") return kXyzD65;
	if (word == "xyz-d50") return kXyzD50;
	return -1;
}

inline int hueFromKeyword(const std::string &word)
{
	if (word == "shorter") return kShorter;
	if (word == "longer") return kLonger;
	if (word == "increasing") return kIncreasing;
	if (word == "decreasing") return kDecreasing;
	return -1;
}

inline bool polar(int space) { return space == kHsl || space == kHwb || space == kOklch || space == kLch; }

// Index of the hue component in a polar space's coordinates.
inline int hueIndex(int space) { return space == kHsl || space == kHwb ? 0 : 2; }

inline double toLinear(double c) { return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4); }
inline double fromLinear(double c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1 / 2.4) - 0.055; }

inline void linearToXyzD65(const double rgb[3], double xyz[3])
{
	xyz[0] = 0.41239079926595934 * rgb[0] + 0.357584339383878 * rgb[1] + 0.1804807884018343 * rgb[2];
	xyz[1] = 0.21263900587151027 * rgb[0] + 0.715168678767756 * rgb[1] + 0.07219231536073371 * rgb[2];
	xyz[2] = 0.01933081871559182 * rgb[0] + 0.11919477979462598 * rgb[1] + 0.9505321522496607 * rgb[2];
}

inline void xyzD65ToLinear(const double xyz[3], double rgb[3])
{
	rgb[0] = 3.2409699419045226 * xyz[0] - 1.537383177570094 * xyz[1] - 0.4986107602930034 * xyz[2];
	rgb[1] = -0.9692436362808796 * xyz[0] + 1.8759675015077202 * xyz[1] + 0.04155505740717559 * xyz[2];
	rgb[2] = 0.05563007969699366 * xyz[0] - 0.20397695888897652 * xyz[1] + 1.0569715142428786 * xyz[2];
}

// Bradford chromatic adaptation between the D65 and D50 white points.
inline void d65ToD50(const double in[3], double out[3])
{
	out[0] = 1.0479298208405488 * in[0] + 0.022946793341019088 * in[1] - 0.05019222954313557 * in[2];
	out[1] = 0.029627815688159344 * in[0] + 0.990434484573249 * in[1] - 0.01707382502938514 * in[2];
	out[2] = -0.009243058152591178 * in[0] + 0.015055144896577895 * in[1] + 0.7518742899580008 * in[2];
}

inline void d50ToD65(const double in[3], double out[3])
{
	out[0] = 0.9554734527042182 * in[0] - 0.023098536874261423 * in[1] + 0.0632593086610217 * in[2];
	out[1] = -0.028369706963208136 * in[0] + 1.0099954580058226 * in[1] + 0.021041398966943008 * in[2];
	out[2] = 0.012314001688319899 * in[0] - 0.020507696433477912 * in[1] + 1.3303659366080753 * in[2];
}

inline void toPolar(double a, double b, double &chroma, double &hue)
{
	chroma = std::sqrt(a * a + b * b);
	hue = std::atan2(b, a) * 180.0 / 3.14159265358979323846;
	if (hue < 0) hue += 360.0;
}

inline void fromPolar(double chroma, double hue, double &a, double &b)
{
	const double radians = hue * 3.14159265358979323846 / 180.0;
	a = chroma * std::cos(radians);
	b = chroma * std::sin(radians);
}

// 8-bit sRGB to the space's coordinates. `powerless` is set when the hue
// carries no information (an achromatic color), so interpolation takes the
// other color's hue (CSS Color 4, 12.4).
inline void fromSrgb(int space, int r8, int g8, int b8, double out[3], bool &powerless)
{
	powerless = false;
	const double r = r8 / 255.0, g = g8 / 255.0, b = b8 / 255.0;
	if (space == kHsl || space == kHwb) {
		const double max = std::max({r, g, b}), min = std::min({r, g, b}), delta = max - min;
		double hue = 0;
		if (delta > 0) {
			if (max == r) hue = std::fmod((g - b) / delta + 6.0, 6.0);
			else if (max == g) hue = (b - r) / delta + 2.0;
			else hue = (r - g) / delta + 4.0;
			hue *= 60.0;
		} else {
			powerless = true;
		}
		if (space == kHsl) {
			const double light = (max + min) / 2;
			const double sat = delta == 0 ? 0 : delta / (1 - std::fabs(2 * light - 1));
			out[0] = hue; out[1] = sat; out[2] = light;
		} else {
			out[0] = hue; out[1] = min; out[2] = 1 - max;
		}
		return;
	}
	const double linear[3] = {toLinear(r), toLinear(g), toLinear(b)};
	if (space == kSrgbLinear) {
		std::memcpy(out, linear, sizeof linear);
		return;
	}
	if (space == kOklab || space == kOklch) {
		const double l = std::cbrt(0.4122214708 * linear[0] + 0.5363325363 * linear[1] + 0.0514459929 * linear[2]);
		const double m = std::cbrt(0.2119034982 * linear[0] + 0.6806995451 * linear[1] + 0.1073969566 * linear[2]);
		const double s = std::cbrt(0.0883024619 * linear[0] + 0.2817188376 * linear[1] + 0.6299787005 * linear[2]);
		out[0] = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
		out[1] = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
		out[2] = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
		if (space == kOklch) {
			double chroma, hue;
			toPolar(out[1], out[2], chroma, hue);
			out[1] = chroma; out[2] = hue;
			powerless = chroma < 1e-4;
		}
		return;
	}
	double xyz[3];
	linearToXyzD65(linear, xyz);
	if (space == kXyzD65) {
		std::memcpy(out, xyz, sizeof xyz);
		return;
	}
	double d50[3];
	d65ToD50(xyz, d50);
	if (space == kXyzD50) {
		std::memcpy(out, d50, sizeof d50);
		return;
	}
	// CIE Lab (D50).
	const double white[3] = {0.3457 / 0.3585, 1.0, (1.0 - 0.3457 - 0.3585) / 0.3585};
	auto f = [](double t) { return t > 216.0 / 24389.0 ? std::cbrt(t) : (24389.0 / 27.0 * t + 16) / 116; };
	const double fx = f(d50[0] / white[0]), fy = f(d50[1] / white[1]), fz = f(d50[2] / white[2]);
	out[0] = 116 * fy - 16;
	out[1] = 500 * (fx - fy);
	out[2] = 200 * (fy - fz);
	if (space == kLch) {
		double chroma, hue;
		toPolar(out[1], out[2], chroma, hue);
		out[1] = chroma; out[2] = hue;
		powerless = chroma < 0.0015;
	}
}

inline int channel8(double c)
{
	return static_cast<int>(std::lround(std::clamp(c, 0.0, 1.0) * 255.0));
}

// The space's coordinates back to 8-bit sRGB, clipped to its gamut.
inline void toSrgb(int space, const double in[3], int &r8, int &g8, int &b8)
{
	if (space == kHsl || space == kHwb) {
		double hue = std::fmod(in[0], 360.0);
		if (hue < 0) hue += 360.0;
		double rgb[3];
		if (space == kHsl) {
			const double sat = in[1], light = in[2];
			auto component = [&](double n) {
				const double k = std::fmod(n + hue / 30.0, 12.0);
				const double a = sat * std::min(light, 1 - light);
				return light - a * std::max(-1.0, std::min({k - 3, 9 - k, 1.0}));
			};
			rgb[0] = component(0); rgb[1] = component(8); rgb[2] = component(4);
		} else {
			double white = in[1], black = in[2];
			if (white + black >= 1) {
				const double gray = white / (white + black);
				rgb[0] = rgb[1] = rgb[2] = gray;
			} else {
				auto component = [&](double n) {
					const double k = std::fmod(n + hue / 30.0, 12.0);
					const double base = 0.5 - 0.5 * std::max(-1.0, std::min({k - 3, 9 - k, 1.0}));
					return base * (1 - white - black) + white;
				};
				rgb[0] = component(0); rgb[1] = component(8); rgb[2] = component(4);
			}
		}
		r8 = channel8(rgb[0]); g8 = channel8(rgb[1]); b8 = channel8(rgb[2]);
		return;
	}
	double linear[3];
	if (space == kSrgbLinear) {
		std::memcpy(linear, in, sizeof linear);
	} else if (space == kOklab || space == kOklch) {
		double L = in[0], a = in[1], b = in[2];
		if (space == kOklch) fromPolar(in[1], in[2], a, b);
		const double l = L + 0.3963377774 * a + 0.2158037573 * b;
		const double m = L - 0.1055613458 * a - 0.0638541728 * b;
		const double s = L - 0.0894841775 * a - 1.2914855480 * b;
		const double l3 = l * l * l, m3 = m * m * m, s3 = s * s * s;
		linear[0] = 4.0767416621 * l3 - 3.3077115913 * m3 + 0.2309699292 * s3;
		linear[1] = -1.2684380046 * l3 + 2.6097574011 * m3 - 0.3413193965 * s3;
		linear[2] = -0.0041960863 * l3 - 0.7034186147 * m3 + 1.7076147010 * s3;
	} else {
		double xyz[3];
		if (space == kXyzD65) {
			std::memcpy(xyz, in, sizeof xyz);
		} else {
			double d50[3];
			if (space == kXyzD50) {
				std::memcpy(d50, in, sizeof d50);
			} else {
				double L = in[0], a = in[1], b = in[2];
				if (space == kLch) fromPolar(in[1], in[2], a, b);
				const double white[3] = {0.3457 / 0.3585, 1.0, (1.0 - 0.3457 - 0.3585) / 0.3585};
				const double fy = (L + 16) / 116, fx = a / 500 + fy, fz = fy - b / 200;
				const double epsilon = 216.0 / 24389.0, kappa = 24389.0 / 27.0;
				const double x = fx * fx * fx > epsilon ? fx * fx * fx : (116 * fx - 16) / kappa;
				const double y = L > kappa * epsilon ? fy * fy * fy : L / kappa;
				const double z = fz * fz * fz > epsilon ? fz * fz * fz : (116 * fz - 16) / kappa;
				d50[0] = x * white[0]; d50[1] = y * white[1]; d50[2] = z * white[2];
			}
			d50ToD65(d50, xyz);
		}
		xyzD65ToLinear(xyz, linear);
	}
	r8 = channel8(fromLinear(linear[0]));
	g8 = channel8(fromLinear(linear[1]));
	b8 = channel8(fromLinear(linear[2]));
}

// Interpolates two 8-bit sRGB colors with alphas at `t` (0..1) in the packed
// space, premultiplied by alpha except for hue (CSS Color 4, 12.3), and
// returns the 8-bit sRGB result.
inline void interpolate(std::uint8_t packed, int r0, int g0, int b0, int a0, int r1, int g1, int b1, int a1,
                        double t, int &r, int &g, int &b)
{
	const int space = spaceOf(packed);
	double c0[3], c1[3];
	bool powerless0, powerless1;
	fromSrgb(space, r0, g0, b0, c0, powerless0);
	fromSrgb(space, r1, g1, b1, c1, powerless1);
	const int hue = polar(space) ? hueIndex(space) : -1;
	if (hue >= 0) {
		if (powerless0 && !powerless1) c0[hue] = c1[hue];
		if (powerless1 && !powerless0) c1[hue] = c0[hue];
		double h0 = c0[hue], h1 = c1[hue], delta = h1 - h0;
		switch (hueOf(packed)) {
		case kShorter:
			if (delta > 180) h0 += 360;
			else if (delta < -180) h1 += 360;
			break;
		case kLonger:
			if (delta > 0 && delta < 180) h0 += 360;
			else if (delta > -180 && delta <= 0) h1 += 360;
			break;
		case kIncreasing:
			if (delta < 0) h1 += 360;
			break;
		case kDecreasing:
			if (delta > 0) h0 += 360;
			break;
		}
		c0[hue] = h0;
		c1[hue] = h1;
	}
	const double alpha0 = a0 / 255.0, alpha1 = a1 / 255.0;
	const double alpha = alpha0 + (alpha1 - alpha0) * t;
	double out[3];
	for (int i = 0; i < 3; ++i) {
		if (i == hue || alpha <= 0) {
			out[i] = c0[i] + (c1[i] - c0[i]) * t;
		} else {
			out[i] = (c0[i] * alpha0 + (c1[i] * alpha1 - c0[i] * alpha0) * t) / alpha;
		}
	}
	toSrgb(space, out, r, g, b);
}

}  // namespace gea::embedded::ui::gradient_space
