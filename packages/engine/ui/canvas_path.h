// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "svg_geometry.h"
#include <array>
#include <numeric>
#include <optional>

namespace gea::embedded::ui
{

// Generated hosts install their JS error bridge. Standalone native callers
// can catch the same named error without depending on the compiler runtime.
struct CanvasError {
	const char *name;
};
inline void (*canvasErrorHandler)(const char *) = nullptr;
inline void canvasError(const char *name)
{
	if (canvasErrorHandler)
		canvasErrorHandler(name);
#if defined(__cpp_exceptions)
	throw CanvasError{name};
#endif
}

// Current paths receive the transform at command time. A standalone Path2D
// retains its own coordinates until it is drawn.
class Path2D
{
	using Point = svg::Point;
	static constexpr double tau = 6.283185307179586;
	static bool finite(std::initializer_list<double> values)
	{
		for (double v : values)
			if (!std::isfinite(v) || std::abs(v) > 1e30)
				return false;
		return true;
	}
	Point map(double x, double y) const { return matrix.apply({float(x), float(y)}); }
	void append(Point p)
	{
		if (data->empty()) {
			move(p);
			return;
		}
		if (data->closed.back())
			move(data->contours.back().front());
		auto &c = data->contours.back();
		if (p.x != c.back().x || p.y != c.back().y)
			c.push_back(p);
	}
	void move(Point p)
	{
		data->contours.push_back({p});
		data->closed.push_back(0);
	}
	Point last() const { return data->closed.back() ? data->contours.back().front() : data->contours.back().back(); }

  public:
	// Assignment aliases a JavaScript path. The copy constructor exposed by
	// new Path2D(other) explicitly snapshots the geometry instead.
	std::shared_ptr<svg::Path> data = std::make_shared<svg::Path>();
	svg::Matrix matrix;
	Path2D() = default;
	explicit Path2D(const std::string &d)
	{
		svg::PathBuilder b(*data, {}, 0.05f);
		svg::parsePathData(d.c_str(), b, true);
	}
	static Path2D create() { return {}; }
	static Path2D create(const Path2D &src)
	{
		Path2D result;
		*result.data = *src.data;
		return result;
	}
	static Path2D create(const std::string &d) { return Path2D(d); }
	// The generated DOMMatrix2DInit is a native record of optional numbers.
	template <class Ref> static svg::Matrix readTransform(const Ref &m)
	{
		if constexpr (requires { m.a; m.b; m.c; m.d; m.e; m.f; })
			return readTransform(&m);
		const auto read = [](const auto &v, float fallback) {
			if constexpr (requires { v.has_value(); })
				return v.has_value() ? float(*v) : fallback;
			else
				return float(v);
		};
		const auto conflict = [](const auto &a, const auto &b) {
			auto value = [](const auto &v) -> std::optional<double> {
				if constexpr (requires { v.has_value(); }) {
					if (!v.has_value())
						return {};
					return double(*v);
				} else
					return double(v);
			};
			auto x = value(a), y = value(b);
			if (x && y && *x != *y && !(std::isnan(*x) && std::isnan(*y)))
				canvasError("TypeError");
		};
		if constexpr (requires {
						  m->a;
						  m->m11;
					  })
			conflict(m->a, m->m11);
		if constexpr (requires {
						  m->b;
						  m->m12;
					  })
			conflict(m->b, m->m12);
		if constexpr (requires {
						  m->c;
						  m->m21;
					  })
			conflict(m->c, m->m21);
		if constexpr (requires {
						  m->d;
						  m->m22;
					  })
			conflict(m->d, m->m22);
		if constexpr (requires {
						  m->e;
						  m->m41;
					  })
			conflict(m->e, m->m41);
		if constexpr (requires {
						  m->f;
						  m->m42;
					  })
			conflict(m->f, m->m42);
		svg::Matrix out;
		if constexpr (requires { m->m11; })
			out.a = read(m->m11, out.a);
		if constexpr (requires { m->m12; })
			out.b = read(m->m12, out.b);
		if constexpr (requires { m->m21; })
			out.c = read(m->m21, out.c);
		if constexpr (requires { m->m22; })
			out.d = read(m->m22, out.d);
		if constexpr (requires { m->m41; })
			out.e = read(m->m41, out.e);
		if constexpr (requires { m->m42; })
			out.f = read(m->m42, out.f);

		if constexpr (requires { m->a; })
			out.a = read(m->a, out.a);
		if constexpr (requires { m->b; })
			out.b = read(m->b, out.b);
		if constexpr (requires { m->c; })
			out.c = read(m->c, out.c);
		if constexpr (requires { m->d; })
			out.d = read(m->d, out.d);
		if constexpr (requires { m->e; })
			out.e = read(m->e, out.e);
		if constexpr (requires { m->f; })
			out.f = read(m->f, out.f);
		return out;
	}
	template <class Ref> void addPath(const Path2D &p, const Ref &m) { addPath(p, readTransform(m)); }
	void addPath(const Path2D &p, svg::Matrix m = {})
	{
		auto copy = *p.data;
		for (std::size_t i = 0; i < copy.contours.size(); ++i) {
			auto &c = copy.contours[i];
			for (auto &v : c)
				v = m.apply(v);
			data->contours.push_back(std::move(c));
			data->closed.push_back(copy.closed[i]);
			if (i < copy.directions.size()) {
				for (auto &t : copy.directions[i]) t.transform(m);
				data->directions.resize(data->contours.size());
				data->directions.back() = std::move(copy.directions[i]);
			}
		}
	}
	void moveTo(double x, double y)
	{
		if (finite({x, y}))
			move(map(x, y));
	}
	void lineTo(double x, double y)
	{
		if (finite({x, y}))
			append(map(x, y));
	}
	void closePath()
	{
		if (!data->empty() && data->contours.back().size() > 1)
			data->closed.back() = 1;
	}
	void rect(double x, double y, double w, double h)
	{
		if (!finite({x, y, w, h}))
			return;
		moveTo(x, y);
		lineTo(x + w, y);
		lineTo(x + w, y + h);
		lineTo(x, y + h);
		closePath();
	}
	void bezierCurveTo(double x1, double y1, double x2, double y2, double x, double y)
	{
		if (!finite({x1, y1, x2, y2, x, y}))
			return;
		if (data->empty())
			moveTo(x1, y1);
		svg::Path segment;
		svg::PathBuilder b(segment, {}, 0.05f);
		b.moveTo(last());
		b.cubicTo(map(x1, y1), map(x2, y2), map(x, y));
		for (auto p : segment.contours.front())
			append(p);
	}
	void quadraticCurveTo(double x1, double y1, double x, double y)
	{
		if (!finite({x1, y1, x, y}))
			return;
		if (data->empty())
			moveTo(x1, y1);
		svg::Path segment;
		svg::PathBuilder b(segment, {}, 0.05f);
		b.moveTo(last());
		b.quadTo(map(x1, y1), map(x, y));
		for (auto p : segment.contours.front())
			append(p);
	}
	void ellipse(double x, double y, double rx, double ry, double rotation, double start, double end, bool ccw = false)
	{
		if (!finite({x, y, rx, ry, rotation, start, end}))
			return;
		if (rx < 0 || ry < 0)
			return canvasError("IndexSizeError");
		double sweep = end - start;
		if ((ccw ? -sweep : sweep) >= tau)
			sweep = ccw ? -tau : tau;
		else {
			sweep = std::fmod(sweep, tau);
			if (ccw && sweep > 0)
				sweep -= tau;
			if (!ccw && sweep < 0)
				sweep += tau;
		}
		const double c = std::cos(rotation), s = std::sin(rotation);
		auto point = [&](double angle) {
			double u = rx * std::cos(angle), v = ry * std::sin(angle);
			return map(x + c * u - s * v, y + s * u + c * v);
		};
		const Point first = point(start);
		append(first);
		if (sweep == 0)
			return;
		const double radius = std::max(rx, ry) * (std::hypot(matrix.a, matrix.b) + std::hypot(matrix.c, matrix.d));
		const int n = int(std::clamp(std::ceil(std::abs(sweep) * std::sqrt(radius / 0.4)), 1., 8192.));
		for (int i = 1; i <= n; ++i)
			append(i == n && std::abs(sweep) == tau ? first : point(start + sweep * i / n));
	}
	void arc(double x, double y, double r, double start, double end, bool ccw = false)
	{
		ellipse(x, y, r, r, 0, start, end, ccw);
	}
	void arcTo(double x1, double y1, double x2, double y2, double r)
	{
		if (!finite({x1, y1, x2, y2, r}))
			return;
		if (r < 0)
			return canvasError("IndexSizeError");
		if (data->empty()) {
			moveTo(x1, y1);
			return;
		}
		const auto m = matrix;
		double det = m.a * m.d - m.b * m.c;
		if (!det)
			return;
		auto p = last();
		double ax = ((p.x - m.e) * m.d - (p.y - m.f) * m.c) / det - x1,
			   ay = ((p.y - m.f) * m.a - (p.x - m.e) * m.b) / det - y1;
		double bx = x2 - x1, by = y2 - y1, la = std::hypot(ax, ay), lb = std::hypot(bx, by);
		if (!la || !lb || !r || ax * by == ay * bx) {
			lineTo(x1, y1);
			return;
		}
		ax /= la;
		ay /= la;
		bx /= lb;
		by /= lb;
		const double cross = ax * by - ay * bx, d = r * (1 + ax * bx + ay * by) / std::abs(cross);
		const double cx = x1 + d * ax - std::copysign(r, cross) * ay, cy = y1 + d * ay + std::copysign(r, cross) * ax;
		const double start = std::atan2(y1 + d * ay - cy, x1 + d * ax - cx);
		const double sweep = std::atan2(-cross, -ax * bx - ay * by);
		const double radius = r * (std::hypot(m.a, m.b) + std::hypot(m.c, m.d));
		const int steps = int(std::clamp(std::ceil(std::abs(sweep) * std::sqrt(radius / .1)), 4., 8192.));
		auto tangent = [&](double angle) {
			double sign = std::copysign(1., sweep);
			double x = -sign * std::sin(angle), y = sign * std::cos(angle);
			return Point{float(m.a * x + m.c * y), float(m.b * x + m.d * y)};
		};
		append(map(x1 + d * ax, y1 + d * ay));
		auto previous = tangent(start);
		for (int i = 1; i <= steps; ++i) {
			const double angle = start + sweep * i / steps;
			const auto edge = data->contours.back().size() - 1;
			append(i == steps ? map(x1 + d * bx, y1 + d * by)
			                  : map(cx + r * std::cos(angle), cy + r * std::sin(angle)));
			if (data->contours.back().size() == edge + 1) continue;
			auto next = tangent(angle);
			data->setTangents(edge, {previous, next});
			previous = next;
		}
	}
	struct Radius {
		double x = 0, y = 0;
	};
	template <class R> static Radius corner(const R &r)
	{
		if constexpr (std::is_arithmetic_v<R>)
			return {double(r), double(r)};
		else if constexpr (requires {
							   r.template is<0>();
							   r.template get<1>();
						   }) {
			// Mixed radius arrays carry a typed number | CanvasRadius union.
			if (r.template is<0>())
				return corner(r.template get<0>());
			if (r.template is<1>())
				return corner(r.template get<1>());
			return {};
		} else {
			Radius result;
			const auto read = [](const auto &v) -> double {
				if constexpr (requires { v.has_value(); })
					return v.has_value() ? double(*v) : 0.;
				else
					return double(v);
			};
			if constexpr (requires { r->x; })
				result.x = read(r->x);
			if constexpr (requires { r->y; })
				result.y = read(r->y);
			return result;
		}
	}
	template <class R = double> void roundRect(double x, double y, double w, double h, const R &r = 0.)
	{
		std::vector<Radius> radii;
		if constexpr (requires {
						  r->size();
						  (*r)[0];
					  }) {
			if (r->size() > 4)
				return canvasError("RangeError");
			for (std::size_t i = 0; i < r->size(); ++i)
				radii.push_back(corner((*r)[i]));
		} else if constexpr (requires {
								 r.size();
								 r[0];
							 }) {
			for (auto &v : r)
				radii.push_back(corner(v));
		} else
			radii.push_back(corner(r));
		if (!finite({x, y, w, h}))
			return;
		if (radii.empty() || radii.size() > 4)
			return canvasError("RangeError");
		for (auto v : radii)
			if (!finite({v.x, v.y}))
				return;
			else if (v.x < 0 || v.y < 0)
				return canvasError("RangeError");
		auto a = radii[0], b = radii.size() > 1 ? radii[1] : a, c = radii.size() > 2 ? radii[2] : a,
			 d = radii.size() > 3 ? radii[3] : b;
		double k = 1;
		for (double edge : {a.x + b.x, c.x + d.x})
			if (edge > 0)
				k = std::min(k, std::abs(w) / edge);
		for (double edge : {a.y + d.y, b.y + c.y})
			if (edge > 0)
				k = std::min(k, std::abs(h) / edge);
		for (auto *v : {&a, &b, &c, &d}) {
			v->x *= k;
			v->y *= k;
		}
		auto old = matrix;
		matrix =
			matrix * svg::Matrix::translate(float(x), float(y)) * svg::Matrix::scaling(w < 0 ? -1 : 1, h < 0 ? -1 : 1);
		w = std::abs(w);
		h = std::abs(h);
		moveTo(a.x, 0);
		ellipse(w - b.x, b.y, b.x, b.y, 0, -tau / 4, 0);
		ellipse(w - c.x, h - c.y, c.x, c.y, 0, 0, tau / 4);
		ellipse(d.x, h - d.y, d.x, d.y, 0, tau / 4, tau / 2);
		ellipse(a.x, a.y, a.x, a.y, 0, tau / 2, 3 * tau / 4);
		closePath();
		matrix = old;
		moveTo(x, y);
	}
};
} // namespace gea::embedded::ui
