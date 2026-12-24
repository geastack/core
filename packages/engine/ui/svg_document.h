// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "graphics/font.h"
#include "glyph_weight.h"
#include "svg_geometry.h"
#include <cstdio>
#include <map>
#include <string_view>
#include <utility>

// Compositing SVG features shared by image assets and the inline tree.
// Local fragments and data URLs only. No external documents or scripts.
namespace gea::embedded::ui::svg::document {
using String = std::string;
using Attr = std::map<String, String, std::less<>>;
inline String trim(std::string_view s) {
	auto a = s.find_first_not_of(" \t\r\n");
	return a == s.npos ? String{} : String(s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1));
}
inline String lower(String s) {
	for (char &c : s)
		if (c >= 'A' && c <= 'Z')
			c += 'a' - 'A';
	return s;
}
inline String get(const Attr &a, std::string_view k, String d = {}) {
	auto i = a.find(k);
	return i == a.end() ? d : i->second;
}
// The text of a number that `number` reads back exactly. C++26's std::to_string
// formats through std::to_chars, which links 125 KB of conversion tables.
inline String numberText(float value) {
	char text[24];
	std::snprintf(text, sizeof text, "%.9g", static_cast<double>(value));
	return text;
}
inline float number(const String &s, float d = 0, float unit = 1) {
	char *end = nullptr;
	float v = std::strtof(s.c_str(), &end);
	if (end == s.c_str() || !std::isfinite(v) || std::abs(v) > 1e7f)
		return d;
	return *end == '%' ? v * unit * .01f : v;
}
struct Element {
	String tag, text;
	Attr a;
	std::vector<Element> children;
	int node = -1;
	String value(const char *k, String d = {}) const { return get(a, k, d); }
	float n(const char *k, float d = 0, float u = 1) const { return number(value(k), d, u); }
};
inline bool special(const String &t) {
	return t == "use" || t == "symbol" || t == "marker" || t == "clippath" || t == "mask" || t == "filter" ||
		   t == "radialgradient" || t == "pattern" || t == "foreignobject" || t == "image";
}
inline bool advanced(const Element &e) {
	if (special(e.tag) || e.a.count("gradientTransform") || e.tag == "style" || e.tag == "text" ||
		(e.tag == "g" && e.a.count("opacity")) || e.a.count("filter") || e.a.count("clip-path") || e.a.count("mask") ||
		e.a.count("stroke-dasharray"))
		return true;
	for (auto &c : e.children)
		if (advanced(c))
			return true;
	return false;
}
inline String unescape(String s) {
	for (auto [entity, c] :
		 {std::pair{"&quot;", '"'}, {"&apos;", char(39)}, {"&lt;", '<'}, {"&gt;", '>'}, {"&amp;", '&'}}) {
		size_t i = 0;
		while ((i = s.find(entity, i)) != String::npos)
			s.replace(i++, std::strlen(entity), 1, c);
	}
	return s;
}
inline bool parse(std::string_view xml, Element &root) {
	if (xml.size() > 1048576)
		return false;
	std::vector<Element *> stack;
	bool started = false;
	size_t cursor = 0, count = 0;
	while (cursor < xml.size()) {
		auto p = xml.find('<', cursor);
		if (p == xml.npos)
			break;
		if (!stack.empty())
			stack.back()->text += unescape(String(xml.substr(cursor, p - cursor)));
		if (xml.substr(p, 4) == "<!--") {
			auto q = xml.find("-->", p + 4);
			if (q == xml.npos)
				return false;
			cursor = q + 3;
			continue;
		}
		auto q = p + 1;
		char quote = 0;
		for (; q < xml.size(); q++) {
			char c = xml[q];
			if (quote) {
				if (c == quote)
					quote = 0;
			} else if (c == 34 || c == 39)
				quote = c;
			else if (c == '>')
				break;
		}
		if (q >= xml.size())
			return false;
		cursor = q + 1;
		auto token = xml.substr(p + 1, q - p - 1);
		if (token.empty())
			return false;
		if (token.front() == '?' || token.front() == '!')
			continue;
		if (token.front() == '/') {
			if (stack.empty() || stack.back()->tag != lower(trim(token.substr(1))))
				return false;
			stack.pop_back();
			continue;
		}
		bool leaf = token.back() == '/';
		if (leaf)
			token.remove_suffix(1);
		if (++count > 16384 || stack.size() > 64 || (started && stack.empty()))
			return false;
		Element &e = stack.empty() ? root : stack.back()->children.emplace_back();
		started = true;
		size_t n = token.find_first_of(" \t\r\n");
		e.tag = lower(String(token.substr(0, n)));
		while (n < token.size()) {
			n = token.find_first_not_of(" \t\r\n", n);
			if (n == token.npos)
				break;
			auto eq = token.find('=', n);
			if (eq == token.npos)
				return false;
			auto a = token.find_first_not_of(" \t\r\n", eq + 1);
			if (a == token.npos || (token[a] != 34 && token[a] != 39))
				return false;
			auto b = token.find(token[a], a + 1);
			if (b == token.npos)
				return false;
			e.a[trim(token.substr(n, eq - n))] = unescape(String(token.substr(a + 1, b - a - 1)));
			n = b + 1;
		}
		if (!leaf)
			stack.push_back(&e);
	}
	return stack.empty() && root.tag == "svg";
}
inline void declarations(Attr &a, std::string_view s) {
	while (!s.empty()) {
		auto end = s.find(';');
		auto part = s.substr(0, end);
		auto k = part.find(':');
		if (k != part.npos)
			a[trim(part.substr(0, k))] = trim(part.substr(k + 1));
		if (end == s.npos)
			break;
		s.remove_prefix(end + 1);
	}
}
inline Matrix matrix(const String &s) {
	Matrix m;
	parseTransform(s.c_str(), m);
	return m;
}
inline Matrix inverse(Matrix m) {
	float d = m.a * m.d - m.b * m.c;
	if (!d)
		return {};
	return {m.d / d, -m.b / d, -m.c / d, m.a / d, (m.c * m.f - m.d * m.e) / d, (m.b * m.e - m.a * m.f) / d};
}
inline Matrix viewport(const Element &e, float w, float h) {
	float v[4];
	if (!parseNumberList(e.value("viewBox").c_str(), v, 4) || v[2] <= 0 || v[3] <= 0)
		return {};
	return viewBoxTransform(v, w, h, e.value("preserveAspectRatio", "xMidYMid meet").c_str());
}
struct Pixel {
	unsigned char r = 0, g = 0, b = 0, a = 0;
};
using Layer = std::vector<Pixel>;
using Decoder = bool (*)(const std::vector<unsigned char> &, int &, int &, Layer &);
inline unsigned char byte(float f) { return static_cast<unsigned char>(std::clamp(f + .5f, 0.f, 255.f)); }
inline Pixel color(String s, float opacity = 1) {
	Color c;
	if (!parseColor(s.c_str(), c))
		return {};
	return {c.r, c.g, c.b, byte(c.a * opacity)};
}
inline void over(Pixel &d, Pixel s, float opacity = 1) {
	float a = s.a * std::clamp(opacity, 0.f, 1.f);
	if (a <= 0)
		return;
	float b = d.a * (1 - a / 255), v = a + b;
	d = {byte((s.r * a + d.r * b) / v), byte((s.g * a + d.g * b) / v), byte((s.b * a + d.b * b) / v), byte(v)};
}
inline Pixel mix(Pixel a, Pixel b, float t, float bias) {
	return {byte(a.r + (b.r - a.r) * t + bias), byte(a.g + (b.g - a.g) * t + bias), byte(a.b + (b.b - a.b) * t + bias),
			byte(a.a + (b.a - a.a) * t)};
}
inline Path geometry(const Element &e, Matrix m, float w, float h) {
	Path p;
	PathBuilder b(p, m, .1f);
	auto x = [&](const char *k) { return e.n(k, 0, w); };
	auto y = [&](const char *k) { return e.n(k, 0, h); };
	auto &t = e.tag;
	if (t == "path")
		parsePathData(e.value("d").c_str(), b);
	else if (t == "polygon" || t == "polyline")
		addPoints(b, e.value("points").c_str(), t == "polygon");
	else if (t == "line") {
		b.moveTo({x("x1"), y("y1")});
		b.lineTo({x("x2"), y("y2")});
		b.finish();
	} else if (t == "circle" || t == "ellipse") {
		float r = e.n("r", 0, std::hypot(w, h) / 1.41421356f);
		addEllipse(b, x("cx"), y("cy"), t == "circle" ? r : x("rx"), t == "circle" ? r : y("ry"));
	} else if (t == "rect" || t == "image" || t == "foreignobject")
		addRect(b, x("x"), y("y"), x("width"), y("height"), e.n("rx", y("ry"), w), e.n("ry", x("rx"), h));
	return p;
}
inline std::vector<unsigned char> dataBytes(std::string_view s) {
	std::vector<unsigned char> out;
	unsigned bits = 0;
	int shift = 0;
	for (char c : s) {
		if (c == '=')
			break;
		auto i = std::string_view("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/").find(c);
		if (i == s.npos)
			continue;
		bits = (bits << 6) | unsigned(i);
		shift += 6;
		if (shift >= 8) {
			shift -= 8;
			out.push_back((bits >> shift) & 255);
		}
	}
	return out;
}

inline Path dashes(const Path &path, const String &list, float offset, float scale) {
	std::vector<float> runs;
	const char *ptr = list.c_str();
	float total = 0;
	while (*ptr) {
		if (*ptr == ',' || std::isspace(static_cast<unsigned char>(*ptr))) {
			++ptr;
			continue;
		}
		char *end = nullptr;
		float length = std::strtof(ptr, &end) * scale;
		if (end == ptr || length < 0 || !std::isfinite(length))
			return path;
		ptr = end;
		if (ptr[0] == 'p' && ptr[1] == 'x')
			ptr += 2;
		total += length;
		runs.push_back(length);
	}
	if (total <= 0 || !std::isfinite(total))
		return path;
	if (runs.size() % 2) {
		auto copy = runs;
		runs.insert(runs.end(), copy.begin(), copy.end());
		total *= 2;
	}
	Path out;
	int budget = 65536;
	for (size_t j = 0; j < path.contours.size(); ++j) {
		auto &pts = path.contours[j];
		float phase = std::fmod(offset * scale, total);
		if (phase < 0)
			phase += total;
		size_t index = 0;
		float left = runs[0] - phase;
		bool start = true;
		for (size_t i = 1; i < pts.size() + (j < path.closed.size() && path.closed[j]); ++i) {
			auto a = pts[i - 1], b = pts[i % pts.size()];
			float len = std::hypot(b.x - a.x, b.y - a.y);
			auto at = [&](float t) { return Point{a.x + (b.x - a.x) * t / len, a.y + (b.y - a.y) * t / len}; };
			for (float pos = 0; pos < len;) {
				if (--budget < 0)
					return out;
				if (left <= 0) {
					index = (index + 1) % runs.size();
					left += runs[index];
					start = true;
					continue;
				}
				float step = std::min(left, len - pos);
				if (index % 2 == 0) {
					if (start) {
						out.contours.push_back({at(pos)});
						out.closed.push_back(0);
						start = false;
					}
					out.contours.back().push_back(at(pos + step));
				}
				pos += step;
				left -= step;
			}
		}
	}
	return out;
}
inline Path lettering(const String &text, Matrix m, float x, float y, float size, const String &anchor, bool bold = false) {
	Path p;
	if (size <= 0)
		return p;
	const auto &font = gea::framework::graphics::BitmapFont8x16::instance();
	float s = size / 16.f;
	if (anchor == "middle")
		x -= 4 * s * text.size();
	if (anchor == "end")
		x -= 8 * s * text.size();
	PathBuilder b(p, m, .1f);
	for (unsigned char ch : text) {
		if ((ch & 192) == 128)
			continue;
		auto rows = font.glyphRows(ch);
		for (int j = 0; j < 16; ++j)
			for (int i = 0; i < 8; i++)
				if ((rows[j] | (bold ? rows[j] >> 1 : 0)) & (128 >> i))
					addRect(b, x + i * s, y + (j - 12) * s, s, s, 0, 0);
		x += 8 * s;
		if (p.contours.size() > 65536)
			break;
	}
	return p;
}
struct Renderer {
	int w, h;
	Decoder decode = nullptr;
	std::map<String, const Element *> ids;
	std::vector<std::pair<String, String>> rules;
	std::vector<const Element *> active;
	int remaining = 16384;
	// Bound simultaneous offscreen allocations for nested references.
	size_t allocated = 0;
	// Only inline scenes need hit ownership. Auxiliary mask and tile
	// surfaces never become interactive targets.
	std::map<const Layer *, std::vector<int> *> targets;
	int owner = -1;
	float vw = 0, vh = 0;
	Renderer(int width, int height, Decoder fn = nullptr) : w(width), h(height), decode(fn), vw(width), vh(height) {}
	void index(const Element &e) {
		if (e.a.count("id"))
			ids.emplace(e.value("id"), &e);
		if (e.tag == "style") {
			std::string_view s = e.text;
			while (!s.empty()) {
				auto start = s.find('{'), end = s.find('}');
				if (end == s.npos || start >= end)
					break;
				auto names = s.substr(0, start);
				while (!names.empty()) {
					auto comma = names.find(',');
					rules.emplace_back(trim(names.substr(0, comma)), String(s.substr(start + 1, end - start - 1)));
					if (comma == names.npos)
						break;
					names.remove_prefix(comma + 1);
				}
				s.remove_prefix(end + 1);
			}
		}
		for (auto &c : e.children)
			index(c);
	}
	const Element *ref(const String &s) const {
		auto p = s.find('#');
		if (p == String::npos)
			return nullptr;
		auto i = ids.find(s.substr(p + 1, s.find_first_of(" )'\"", p + 1) - p - 1));
		return i == ids.end() ? nullptr : i->second;
	}
	void style(Element &e, const Attr &parent) {
		// Presentation attributes have specificity zero. Stable passes
		// preserve source order among matching selectors of equal weight.
		for (int priority = 0; priority <= 3 && !rules.empty(); priority++) {
			for (auto &[sel, css] : rules) {
				bool matched = priority == 0   ? sel == "*"
							   : priority == 1 ? sel == e.tag
							   : priority == 2
								   ? sel.starts_with(".") &&
										 (" " + e.value("class") + " ").find(" " + sel.substr(1) + " ") != String::npos
								   : sel.starts_with("#") && sel.substr(1) == e.value("id");
				if (matched)
					declarations(e.a, css);
			}
		}
		declarations(e.a, e.value("style"));
		for (auto &[k, v] : parent)
			if (!e.a.count(k) &&
				(k == "font-family" || k == "font-size" || k == "font-weight" || k == "color" || k == "fill" || k == "stroke" || k.starts_with("stroke-") || k.starts_with("marker") ||
				 k == "fill-rule" || k == "fill-opacity" || k == "clip-rule" || k == "visibility"))
				e.a[k] = v;
	}
	template <class F> void coverage(Layer &dst, const std::vector<Contour> &paths, bool odd, float alpha, F sample) {
		auto entry = targets.find(&dst);
		auto hits = entry == targets.end() ? nullptr : entry->second;
		Rasterizer r;
		ScratchVector<uint8_t> row;
		fillCoverage(r, row, paths, 0, 0, w, h, odd, 1, [&](int y, int x, const uint8_t *c, int n) {
			for (int i = 0; i < n; ++i)
				if (c[i]) {
					auto ink = sample(Point{x + i + .5f, y + .5f});
					if (hits && owner >= 0 && ink.a && alpha > 0)
						(*hits)[y * w + x + i] = owner;
					over(dst[y * w + x + i], ink, alpha * c[i] / 255);
				}
		});
	}
	void paint(Layer &dst, const Element &e, const Path &p, Matrix m, bool stroke, bool clip) {
		auto name = stroke ? "stroke" : "fill";
		String s = e.value(name, stroke ? "none" : "black");
		if (clip)
			s = stroke ? "none" : "white";
		if (s == "none")
			return;
		if (lower(s) == "currentcolor")
			s = e.value("color", "black");
		float opacity = clip ? 1 : e.n(stroke ? "stroke-opacity" : "fill-opacity", 1);
		bool odd = !stroke && e.value(clip ? "clip-rule" : "fill-rule") == "evenodd";
		std::vector<Contour> lines;
		if (stroke) {
			StrokeStyle pen;
			pen.width = e.n("stroke-width", 1) * m.scale();
			if (pen.width <= 0)
				return;
			auto cap = e.value("stroke-linecap"), join = e.value("stroke-linejoin");
			pen.cap = cap == "round" ? LineCap::Round : cap == "square" ? LineCap::Square : LineCap::Butt;
			pen.join = join == "round" ? LineJoin::Round : join == "bevel" ? LineJoin::Bevel : LineJoin::Miter;
			pen.miterLimit = e.n("stroke-miterlimit", 4);
			if (e.a.count("stroke-dasharray"))
				strokePath(dashes(p, e.value("stroke-dasharray"), e.n("stroke-dashoffset"), m.scale()), pen, lines);
			else
				strokePath(p, pen, lines);
		}
		auto &paths = stroke ? lines : p.contours;
		auto server = s.starts_with("url(") ? ref(s) : nullptr;
		if (!server) {
			Pixel ink = color(s);
			coverage(dst, paths, odd, opacity, [&](Point) { return ink; });
			return;
		}
		Bounds b;
		auto inv = inverse(m);
		for (auto &c : p.contours)
			for (auto pt : c)
				b.add(inv.apply(pt));
		auto box = Matrix::translate(b.x0, b.y0) * Matrix::scaling(b.x1 - b.x0, b.y1 - b.y0);
		const auto &g = *server;
		if (g.tag == "pattern") {
			bool rel = g.value("patternUnits") != "userSpaceOnUse";
			float pw = g.n("width", 0, rel ? 1 : vw), ph = g.n("height", 0, rel ? 1 : vh);
			if (pw <= 0 || ph <= 0 || active.size() > 24 ||
				std::find(active.begin(), active.end(), server) != active.end())
				return;
			auto pm = m * matrix(g.value("patternTransform")) * (rel ? box : Matrix{}) *
					  Matrix::translate(g.n("x", 0, rel ? 1 : vw), g.n("y", 0, rel ? 1 : vh));
			int tw = int(std::clamp(std::round(pw * std::hypot(pm.a, pm.b)), 1.f, 2048.f)),
				th = int(std::clamp(std::round(ph * std::hypot(pm.c, pm.d)), 1.f, 2048.f));
			Matrix tile = Matrix::scaling(tw / pw, th / ph);
			if (g.a.count("viewBox"))
				tile = viewport(g, tw, th);
			else if (rel != (g.value("patternContentUnits") == "objectBoundingBox"))
				tile = tile * (rel ? inverse(box) : box);
			Layer pattern(tw * th);
			int ow = w, oh = h;
			w = tw;
			h = th;
			draw(g, pattern, tile, {}, true);
			w = ow;
			h = oh;
			auto back = inverse(pm);
			coverage(dst, paths, odd, opacity, [&](Point q) {
				q = back.apply(q);
				auto wrap = [](float v, int size) { return std::clamp(int((v - std::floor(v)) * size), 0, size - 1); };
				return pattern[wrap(q.y / ph, th) * tw + wrap(q.x / pw, tw)];
			});
			return;
		}
		bool rel = g.value("gradientUnits") != "userSpaceOnUse";
		auto back = inverse(m * (rel ? box : Matrix{}) * matrix(g.value("gradientTransform")));
		std::vector<std::pair<float, Pixel>> stops;
		auto src = &g;
		if (g.children.empty())
			src = ref(g.value("href", g.value("xlink:href")));
		if (!src)
			return;
		for (auto &child : src->children)
			if (child.tag == "stop") {
				Element stop{child.tag, {}, child.a, {}};
				style(stop, {});
				stops.emplace_back(std::clamp(stop.n("offset"), stops.empty() ? 0.f : stops.back().first, 1.f),
								   color(stop.value("stop-color", "black"), stop.n("stop-opacity", 1)));
			}
		if (stops.empty())
			return;
		float W = rel ? 1 : vw, H = rel ? 1 : vh;
		float x = g.n("x1", 0, W), y = g.n("y1", 0, H), dx = g.n("x2", W, W) - x, dy = g.n("y2", 0, H) - y;
		float cx = g.n("cx", W / 2, W), cy = g.n("cy", H / 2, H), radius = g.n("r", .5f * W, W);
		// Form one device-to-unit-circle transform. Avoid subtracting the
		// center after rounding a point into object bounding box units.
		float reciprocal = 1.f / std::max(radius, .00001f);
		auto radial = Matrix::scaling(reciprocal, reciprocal) * Matrix::translate(-cx, -cy) * back;
		auto spread = g.value("spreadMethod");
		coverage(dst, paths, odd, opacity, [&](Point q) {
			// Ordered 8x8 dithering before quantizing the gradient to 8 bits.
			int col = int(q.x), row = int(q.y), rank = 0;
			for (int bit = 0; bit < 3; ++bit)
				rank = 4 * rank + 2 * (((col ^ row) >> bit) & 1) + ((col >> bit) & 1);
			float bias = (rank - 31.5f) / 64;
			float t;
			if (g.tag == "radialgradient") {
				float u = std::fma(radial.a, q.x, std::fma(radial.c, q.y, radial.e));
				float v = std::fma(radial.d, q.y, std::fma(radial.b, q.x, radial.f));
				t = std::hypot(u, v);
			} else {
				q = back.apply(q);
				t = ((q.x - x) * dx + (q.y - y) * dy) / std::max(.00001f, dx * dx + dy * dy);
			}
			if (spread == "repeat")
				t -= std::floor(t);
			if (spread == "reflect")
				t = 1 - std::abs(1 - (t - 2 * std::floor(t / 2)));
			auto prev = stops.front();
			if (t <= prev.first)
				return prev.second;
			for (auto &stop : stops) {
				if (t < stop.first)
					return mix(prev.second, stop.second, (t - prev.first) / (stop.first - prev.first), bias);
				prev = stop;
			}
			return prev.second;
		});
	}
	void markers(const Element &e, const Path &p, Layer &dst, Matrix m) {
		for (size_t j = 0; j < p.contours.size(); ++j) {
			auto &c = p.contours[j];
			if (c.size() < 2)
				continue;
			bool closed = j < p.closed.size() && p.closed[j];
			size_t n = c.size() + closed;
			for (size_t i = 0; i < n && remaining > 0; i++) {
				auto g = ref(e.value(i == 0		  ? "marker-start"
									 : i + 1 == n ? "marker-end"
												  : "marker-mid",
									 e.value("marker")));
				if (!g || g->tag != "marker")
					continue;
				auto at = c[i % c.size()];
				auto angle = [](Point a, Point b) { return std::atan2(b.y - a.y, b.x - a.x); };
				float a = i ? angle(c[i - 1], at) : angle(at, c[1]);
				if (i && i + 1 < n)
					a += std::remainder(angle(at, c[(i + 1) % c.size()]) - a, 6.2831853f) * .5f;
				auto orient = g->value("orient");
				float deg = orient.starts_with("auto") ? a * 57.29578f : g->n("orient");
				if (!i && orient == "auto-start-reverse")
					deg += 180;
				auto v = viewport(*g, g->n("markerWidth", 3), g->n("markerHeight", 3));
				Point r = v.apply({g->n("refX"), g->n("refY")});
				float scale = m.scale() * (g->value("markerUnits") == "userSpaceOnUse" ? 1 : e.n("stroke-width", 1));
				draw(*g, dst,
					 Matrix::translate(at.x, at.y) * Matrix::rotate(deg) * Matrix::scaling(scale, scale) *
						 Matrix::translate(-r.x, -r.y) * v,
					 {}, true);
			}
		}
	}
	void blur(Layer &layer, float sigma) {
		if (!(sigma > 0))
			return;
		// SVG's three-box approximation. Even widths are centered by
		// using opposite half-pixel offsets and an odd final window.
		int width = int(std::min(128.f, std::floor(sigma * 1.8799712f + .5f)));
		if (!width)
			return;
		std::vector<float> k{1};
		for (int pass = 0; pass < 3; ++pass) {
			int n = width + (pass == 2 && !(width & 1));
			std::vector<float> next(k.size() + n - 1);
			for (size_t j = 0; j < k.size(); ++j)
				for (int i = 0; i < n; ++i)
					next[j + i] += k[j];
			k.swap(next);
		}
		float sum = 0;
		for (float t : k)
			sum += t;
		int radius = int(k.size() / 2);
		struct Sample {
			float r = 0, g = 0, b = 0, a = 0;
		};
		std::vector<Sample> horizontal(layer.size());
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x) {
				auto &s = horizontal[y * w + x];
				for (int i = std::max(-x, -radius); i <= std::min(w - x - 1, radius); ++i) {
					auto c = layer[y * w + x + i];
					float f = k[i + radius] * c.a;
					s.r += f * c.r;
					s.g += f * c.g;
					s.b += f * c.b;
					s.a += f;
				}
			}
		for (int y = 0; y < h; ++y)
			for (int x = 0; x < w; ++x) {
				Sample s;
				for (int j = std::max(-y, -radius); j <= std::min(h - y - 1, radius); ++j) {
					auto c = horizontal[(y + j) * w + x];
					float f = k[j + radius];
					s.r += f * c.r;
					s.g += f * c.g;
					s.b += f * c.b;
					s.a += f * c.a;
				}
				auto a = byte(s.a / (sum * sum));
				layer[y * w + x] = a ? Pixel{byte(s.r / s.a), byte(s.g / s.a), byte(s.b / s.a), a} : Pixel{};
			}
	}
	// SVG filters default to linearRGB. Quantize at the offscreen
	// surface boundary, then convert back before compositing.
	static Pixel transfer(Pixel p, bool linear) {
		auto channel = [&](float v) {
			v /= 255;
			if (linear)
				return byte(255 * (v <= .04045f ? v / 12.92f : std::pow((v + .055f) / 1.055f, 2.4f)));
			return byte(255 * (v <= .0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.f / 2.4f) - .055f));
		};
		return {channel(p.r), channel(p.g), channel(p.b), p.a};
	}
	void filter(Layer &layer, const Element &e, Matrix m) {
		auto f = e.value("filter");
		if (f.starts_with("blur("))
			blur(layer, number(f.substr(5)) * m.scale());
		auto def = ref(f);
		if (!def)
			return;
		std::map<String, Layer> results;
		bool graph = false;
		for (auto &op : def->children)
			if (op.a.count("in") || op.a.count("in2") || op.a.count("result") || op.tag == "femerge" ||
				op.tag == "fecomposite" || op.tag == "feblend")
				graph = true;
		if (graph)
			results["SourceGraphic"] = layer;
		auto input = [&](const String &name) -> const Layer & {
			if (name.empty())
				return layer;
			if (name == "SourceAlpha" && !results.count(name)) {
				auto &a = results[name];
				a = results["SourceGraphic"];
				for (auto &c : a)
					c.r = c.g = c.b = 0;
			}
			auto it = results.find(name);
			return it == results.end() ? layer : it->second;
		};
		for (auto &op : def->children) {
			if (op.a.count("in"))
				layer = input(op.value("in"));
			if (op.tag == "feflood") {
				Element flood{op.tag, {}, op.a, {}};
				style(flood, {});
				std::fill(layer.begin(), layer.end(),
						  color(flood.value("flood-color", "black"), flood.n("flood-opacity", 1)));
			} else if (op.tag == "femerge") {
				Layer combined(layer.size());
				for (auto &child : op.children)
					if (child.tag == "femergenode") {
						auto &part = input(child.value("in"));
						for (size_t i = 0; i < layer.size(); i++)
							over(combined[i], part[i]);
					}
				layer.swap(combined);
			} else if (op.tag == "fecomposite" || op.tag == "feblend") {
				auto &other = input(op.value("in2", "SourceGraphic"));
				auto mode = op.tag == "feblend" ? op.value("mode", "normal") : op.value("operator", "over");
				for (size_t i = 0; i < layer.size(); i++) {
					auto a = layer[i], b = other[i];
					float sa = a.a / 255.f, sb = b.a / 255.f;
					float fa = mode == "in" || mode == "atop" ? sb : mode == "out" || mode == "xor" ? 1 - sb : 1;
					float fb = mode == "in" || mode == "out" ? 0 : 1 - sa;
					float alpha = fa * sa + fb * sb;
					if (alpha <= 0) {
						layer[i] = {};
						continue;
					}
					auto channel = [&](float x, float y) {
						float blend = mode == "multiply"  ? x * y / 255
									  : mode == "screen"  ? x + y - x * y / 255
									  : mode == "darken"  ? std::min(x, y)
									  : mode == "lighten" ? std::max(x, y)
														  : x;
						return byte((x * sa * fa + y * sb * fb + (blend - x) * sa * sb) / alpha);
					};
					layer[i] = {channel(a.r, b.r), channel(a.g, b.g), channel(a.b, b.b), byte(alpha * 255)};
				}
			} else if (op.tag == "fegaussianblur")
				blur(layer, op.n("stdDeviation") * m.scale());
			else if (op.tag == "feoffset" || op.tag == "fedropshadow") {
				Layer out(layer.size());
				bool shadow = op.tag == "fedropshadow";
				bool linear = shadow && op.value("color-interpolation-filters",
												 def->value("color-interpolation-filters")) != "sRGB";
				int dx = int(std::clamp(std::round(op.n("dx", shadow ? 2 : 0) * m.scale()), -float(w), float(w))),
					dy = int(std::clamp(std::round(op.n("dy", shadow ? 2 : 0) * m.scale()), -float(h), float(h)));
				Pixel ink = color(op.value("flood-color", "black"), op.n("flood-opacity", 1));
				if (linear)
					ink = transfer(ink, true);
				for (int y = 0; y < h; y++)
					for (int x = 0; x < w; x++)
						if (x >= dx && x - dx < w && y >= dy && y - dy < h) {
							auto c = layer[(y - dy) * w + x - dx];
							if (shadow) {
								ink.a = byte(c.a * op.n("flood-opacity", 1));
								c = ink;
							}
							out[y * w + x] = c;
						}
				if (shadow) {
					blur(out, op.n("stdDeviation", 2) * m.scale());
					for (size_t i = 0; i < out.size(); ++i) {
						over(out[i], linear ? transfer(layer[i], true) : layer[i]);
						if (linear)
							out[i] = transfer(out[i], false);
					}
				}
				layer.swap(out);
			} else if (op.tag == "fecolormatrix") {
				float a[20];
				if (!parseNumberList(op.value("values").c_str(), a, 20))
					continue;
				for (auto &c : layer) {
					auto row = [&](int i) {
						return byte(c.r * a[i] + c.g * a[i + 1] + c.b * a[i + 2] + c.a * a[i + 3] + 255 * a[i + 4]);
					};
					c = {row(0), row(5), row(10), row(15)};
				}
			}
			if (op.a.count("result") && results.size() < 16 && results.size() * layer.size() < 16777216)
				results[op.value("result")] = layer;
		}
	}

	void crop(Layer &layer, const Element &region, const Element &shape, Matrix m, bool mask) {
		bool relative = region.value(mask ? "maskUnits" : "filterUnits") != "userSpaceOnUse";
		float width = vw, height = vh;
		if (relative) {
			Bounds b;
			b.add(geometry(shape, {}, vw, vh).contours);
			if (b.empty())
				return;
			m = m * Matrix::translate(b.x0, b.y0) * Matrix::scaling(b.x1 - b.x0, b.y1 - b.y0);
			width = height = 1;
		}
		float left = region.n("x", -.1f * width, width), top = region.n("y", -.1f * height, height);
		float right = left + region.n("width", 1.2f * width, width),
			  bottom = top + region.n("height", 1.2f * height, height);
		auto back = inverse(m);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				auto q = back.apply({x + .5f, y + .5f});
				if (q.x < left || q.y < top || q.x >= right || q.y >= bottom)
					layer[y * w + x] = {};
			}
	}
#if GEA_EMBEDDED_HAS_GENERATED_FONTS
	bool paintFont(Layer &out, const Element &e, const String &text, Matrix m, int family, bool clip) {
		using namespace gea::framework::graphics;
		const int size = int(std::round(e.n("font-size", 16) * m.d));
		if (size <= 0 || size > 4096) return false;
		auto font = FontRegistry::rasterizedFamily(family, size);
		if (!font.valid()) return false;
		auto pos = m.apply({e.n("x") + e.n("dx"), e.n("y") + e.n("dy")});
		auto fill = e.value("fill", "black");
		if (lower(fill) == "currentcolor") fill = e.value("color", "black");
		const auto ink = color(clip ? "white" : fill, clip ? 1 : e.n("fill-opacity", 1));
		const int spread = (e.value("font-weight") == "bold" || e.n("font-weight", 400) >= 600)
			? int(std::ceil(size / 48.f)) : 0;
		auto target = targets.find(&out);
		auto hits = target == targets.end() ? nullptr : target->second;
		std::vector<Glyph> glyphs;
		float advance = 0;
		for (unsigned char ch : text) {
			Glyph g;
			if (ch >= 128 || !font.glyph(ch, &g)) return false;
			glyphs.push_back(g);
			advance += g.advance;
		}
		if (e.value("text-anchor") == "middle") pos.x -= advance / 2;
		if (e.value("text-anchor") == "end") pos.x -= advance;
		for (auto &g : glyphs) {
			for (int y = -spread; y < g.height + spread; ++y) {
				int dy = int(std::round(pos.y)) - g.bearingY + y;
				if (dy < 0 || dy >= h) continue;
				for (int x = -spread; x < g.width + spread; ++x) {
					int dx = int(std::round(pos.x)) + g.bearingX + x;
					if (dx < 0 || dx >= w) continue;
					auto coverage = [&](int j, int row) -> float {
						return j < 0 || j >= g.width || row < 0 || row >= g.height ? 0.f : font.coverage(g, row, j);
					};
					const auto a = spread ? byte(emboldenGlyph(x, y, size, coverage)) : byte(coverage(x, y));
					if (hits && a && ink.a && owner >= 0) (*hits)[dy * w + dx] = owner;
					over(out[dy * w + dx], ink, a / 255.f);
				}
			}
			pos.x += g.advance;
		}
		return true;
	}
#endif
	void draw(const Element &src, Layer &dst, Matrix m, const Attr &parent, bool instance = false, bool clip = false) {
		const auto &t = src.tag;
		if (t == "defs" || t == "style" ||
			(!instance && (t == "symbol" || t == "marker" || t == "pattern" || t == "mask" || t == "clippath")))
			return;
		if (remaining-- <= 0 || active.size() >= 48 || std::find(active.begin(), active.end(), &src) != active.end())
			return;
		active.push_back(&src);
		struct Pop {
			std::vector<const Element *> &a;
			~Pop() { a.pop_back(); }
		} pop{active};
		Element e{t, {}, src.a, {}};
		style(e, parent);
		if (e.value("display") == "none")
			return;
		m = m * matrix(e.value("transform"));
		if (!(m.scale() > 0) || !std::isfinite(m.scale()) || m.scale() > 1e6f)
			return;
		auto cl = ref(e.value("clip-path")), mask = ref(e.value("mask"));
		float opacity = clip ? 1 : e.n("opacity", 1);
		const bool nested = t == "svg" && active.size() > 1 && !instance;
		const bool clipViewport = nested && e.value("overflow") != "visible";
		bool isolate = clipViewport || cl || mask || opacity != 1 || e.a.count("filter");
		size_t charge = isolate ? dst.size() : 0;
		if (allocated + charge > 16 * 1024 * 1024)
			return;
		allocated += charge;
		struct Release {
			size_t &count, size;
			~Release() { count -= size; }
		} release{allocated, charge};
		Layer layer;
		if (isolate)
			layer.resize(dst.size());
		Layer &out = isolate ? layer : dst;
		auto targetEntry = targets.find(&dst);
		auto hits = targetEntry == targets.end() ? nullptr : targetEntry->second;
		std::vector<int> layerHits;
		if (isolate && hits) {
			layerHits.assign(dst.size(), -1);
			targets[&layer] = &layerHits;
		}
		struct Restore {
			Renderer &renderer;
			int prior;
			Layer *key;
			~Restore() {
				renderer.owner = prior;
				if (key)
					renderer.targets.erase(key);
			}
		} restore{*this, owner, isolate && hits ? &layer : nullptr};
		if (owner == -1 && t != "g" && t != "svg" && e.value("pointer-events") != "none")
			owner = src.node;
		if (e.value("pointer-events") == "none")
			owner = -2;
		if (t == "use") {
			auto target = ref(e.value("href", e.value("xlink:href")));
			if (!target)
				return;
			auto tm = m * Matrix::translate(e.n("x", 0, vw), e.n("y", 0, vh));
			if (target->tag == "symbol" || target->tag == "svg")
				tm = tm * viewport(*target, e.n("width", vw, vw), e.n("height", vh, vh));
			draw(*target, out, tm, e.a, true, clip);
		} else if (t == "g" || t == "svg" || t == "symbol" || t == "marker" || t == "pattern" || t == "mask" ||
				   t == "clippath" || t == "a") {
			Matrix child = m;
			const float oldWidth = vw, oldHeight = vh;
			const float width = e.n("width", vw, vw), height = e.n("height", vh, vh);
			if (nested) {
				if (!(width > 0 && height > 0)) return;
				m = m * Matrix::translate(e.n("x", 0, vw), e.n("y", 0, vh));
				child = m * viewport(e, width, height);
				float vb[4];
				const bool view = parseNumberList(e.value("viewBox").c_str(), vb, 4);
				vw = view ? vb[2] : width;
				vh = view ? vb[3] : height;
			}
			for (auto &c : src.children)
				draw(c, out, child, e.a, false, clip);
			vw = oldWidth;
			vh = oldHeight;
			if (clipViewport) {
				const auto back = inverse(m);
				for (int y = 0; y < h; ++y)
					for (int x = 0; x < w; ++x) {
						auto q = back.apply({x + .5f, y + .5f});
						if (q.x < 0 || q.y < 0 || q.x >= width || q.y >= height)
							out[y * w + x] = {};
					}
			}
		} else if (e.value("visibility") != "hidden") {
			bool rendered = false;
#if GEA_EMBEDDED_HAS_GENERATED_FONTS
			if (t == "text" && !e.value("font-family").empty() && m.a > 0 && m.d > 0 && !m.b && !m.c &&
				e.value("stroke", "none") == "none" && !e.value("fill").starts_with("url(")) {
				const int family = gea::framework::graphics::FontRegistry::familyId(e.value("font-family").c_str());
				if (family >= 0) rendered = paintFont(out, e, src.text, m, family, clip);
			}
#endif
			Path p = rendered ? Path{} : t == "text" ? lettering(src.text, m, e.n("x") + e.n("dx"), e.n("y") + e.n("dy"),
											 e.n("font-size", 16), e.value("text-anchor"),
                                             e.value("font-weight") == "bold" || e.n("font-weight", 400) >= 600)
								 : geometry(e, m, vw, vh);
			if (t == "image" && !clip) {
				auto uri = e.value("href", e.value("xlink:href"));
				auto comma = uri.find(',');
				if (decode && uri.starts_with("data:image/") && comma != String::npos &&
					uri.substr(0, comma).ends_with(";base64")) {
					Layer data;
					int iw = 0, ih = 0;
					if (decode(dataBytes(uri.substr(comma + 1)), iw, ih, data) && iw > 0 && ih > 0) {
						float v[] = {0, 0, float(iw), float(ih)};
						auto back = inverse(m * Matrix::translate(e.n("x", 0, vw), e.n("y", 0, vh)) *
											viewBoxTransform(v, e.n("width", 0, vw), e.n("height", 0, vh),
															 e.value("preserveAspectRatio", "xMidYMid meet").c_str()));
						coverage(out, p.contours, false, 1, [&](Point q) {
							q = back.apply(q);
							if (q.x < 0 || q.y < 0 || q.x >= iw || q.y >= ih)
								return Pixel{};
							if (e.value("image-rendering") == "pixelated")
								return data[int(q.y) * iw + int(q.x)];
							float u = std::clamp(q.x - .5f, 0.f, float(iw - 1)),
								  v = std::clamp(q.y - .5f, 0.f, float(ih - 1));
							float r = 0, g = 0, b = 0, a = 0;
							for (int j = 0; j < 2; j++)
								for (int i = 0; i < 2; i++) {
									auto c = data[std::min(int(v) + j, ih - 1) * iw + std::min(int(u) + i, iw - 1)];
									float f =
										c.a * (i ? u - int(u) : 1 - (u - int(u))) * (j ? v - int(v) : 1 - (v - int(v)));
									a += f;
									r += c.r * f;
									g += c.g * f;
									b += c.b * f;
								}
							return a ? Pixel{byte(r / a), byte(g / a), byte(b / a), byte(a)} : Pixel{};
						});
					}
				}
			} else if (t == "foreignobject") {
				float y = e.n("y"), height = e.n("height"), width = e.n("width");
				for (auto &c : src.children) {
					Element div{"rect", {}, c.a, {}};
					style(div, {});
					auto bg = div.value("background-color", div.value("background", "none"));
					float dh = std::min(height, div.n("height", height, height));
					div.a["x"] = e.value("x", "0");
					div.a["y"] = numberText(y);
					div.a["width"] = numberText(std::min(width, div.n("width", width, width)));
					div.a["height"] = numberText(dh);
					div.a["fill"] = bg;
					paint(out, div, geometry(div, m, vw, vh), m, false, clip);
					if (!c.text.empty()) {
						div.a["fill"] = div.value("color", "black");
						float size = div.n("font-size", 16);
						paint(out, div, lettering(c.text, m, e.n("x"), y + size * .75f, size, "start"), m, false, clip);
					}
					y += dh;
					height -= dh;
				}
			} else if (!p.empty()) {
				paint(out, e, p, m, false, clip);
				paint(out, e, p, m, true, clip);
				if (!clip)
					markers(e, p, out, m);
			}
		}
		if (isolate) {
			filter(layer, e, m);
			if (auto region = ref(e.value("filter")))
				crop(layer, *region, e, m, false);
			if (mask)
				crop(layer, *mask, e, m, true);
			for (auto def : {cl, mask})
				if (def) {
					Matrix tm = m;
					if (def->value(def == cl ? "clipPathUnits" : "maskContentUnits") == "objectBoundingBox") {
						Bounds b;
						b.add(geometry(e, {}, vw, vh).contours);
						if (b.empty())
							return;
						tm = tm * Matrix::translate(b.x0, b.y0) * Matrix::scaling(b.x1 - b.x0, b.y1 - b.y0);
					}
					Layer coverage(dst.size());
					draw(*def, coverage, tm, {}, true, def == cl);
					bool lum = def == mask && def->value("mask-type") != "alpha";
					for (size_t i = 0; i < layer.size(); i++) {
						auto c = coverage[i];
						float f = c.a / 255.f;
						if (lum)
							f *= (.2126f * c.r + .7152f * c.g + .0722f * c.b) / 255;
						layer[i].a = byte(layer[i].a * f);
					}
				}
			// Group opacity is applied to an 8-bit premultiplied surface.
			int alpha = byte(opacity * 255);
			for (size_t i = 0; i < layer.size(); i++) {
				auto pixel = layer[i];
				if (hits && layerHits[i] >= 0 && pixel.a && alpha)
					(*hits)[i] = layerHits[i];
				if (alpha < 255 && pixel.a == 255 && alpha > 0) {
					auto unpremultiply = [alpha](int channel) {
						return byte(((channel * (alpha + 1)) >> 8) * 255.f / alpha);
					};
					pixel = {unpremultiply(pixel.r), unpremultiply(pixel.g), unpremultiply(pixel.b), uint8_t(alpha)};
					over(dst[i], pixel);
				} else
					over(dst[i], pixel, opacity);
			}
		}
	}
	Layer render(const Element &root, std::vector<int> *hits = nullptr, int width = 0, int height = 0, int dx = 0, int dy = 0) {
		if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || w * h > 4194304)
			return {};
		if (!width) width = w;
		if (!height) height = h;
		vw = width; vh = height;
		index(root);
		float v[4];
		if (parseNumberList(root.value("viewBox").c_str(), v, 4)) {
			vw = v[2];
			vh = v[3];
		}
		Layer dst(w * h);
		if (hits) {
			hits->assign(dst.size(), -1);
			targets[&dst] = hits;
		}
		draw(root, dst, Matrix::translate(dx, dy) * viewport(root, width, height), {});
		targets.clear();
		return dst;
	}
};
} // namespace gea::embedded::ui::svg::document
