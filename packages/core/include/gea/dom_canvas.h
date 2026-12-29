// SPDX-License-Identifier: Apache-2.0
#pragma once

#ifndef GEA_HOST_DECLARED
#define GEA_HOST_DECLARED 1
#include "gea/embedded.h"
#endif
#include "gea_runtime.h"
#include "ui/document.h"
#include "ui/canvas_element.h"
#include <graphics/font.h>
#include <image.h>
#include <algorithm>
#include <climits>
#include <cmath>
#include <memory>
#include <memory.h>
#include <string_view>

inline double gea_dom_canvas_new() { return gea::embedded::ui::Document::instance().createElement("canvas").id(); }
inline double gea_dom_canvas_find(const std::string &name)
{
	auto node = gea::embedded::ui::Document::instance().getElementById(name);
	if (!node.valid() || std::string_view(node.tagName()) != "canvas")
		return -1;
	if (gea::embedded::ui::CanvasRenderingContext2D::stateFor(node.id())->lastFontStr_.empty())
		gea::embedded::ui::CanvasRenderingContext2D(node.id()).setFont("10px sans-serif");
	return node.id();
}
inline double gea_dom_canvas_dimension(double id, bool width)
{
	auto node = gea::embedded::ui::NodeHandle(static_cast<int>(id));
	return width ? node.canvasWidth() : node.canvasHeight();
}
inline void gea_dom_canvas_resize(double id, double width, double height)
{
	auto node = gea::embedded::ui::NodeHandle(static_cast<int>(id));
	node.setAttribute("width", std::to_string(static_cast<int>(width)));
	node.setCanvasHeight(height);
	gea::embedded::ui::CanvasRenderingContext2D::releaseState(node.id());
	gea::embedded::ui::CanvasRenderingContext2D(node.id()).setFont("10px sans-serif");
}
inline void gea_dom_canvas_setFillStyle(double id, const std::string &value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setFillStyle(value);
}
inline void gea_dom_canvas_setStrokeStyle(double id, const std::string &value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setStrokeStyle(value);
}
inline std::string gea_dom_canvas_fillStyle(double id)
{
	const auto state = gea::embedded::ui::CanvasRenderingContext2D::stateFor(static_cast<int>(id));
	return state->fillStyleSource_.empty() ? "#000000" : state->fillStyleSource_;
}
inline std::string gea_dom_canvas_strokeStyle(double id)
{
	const auto state = gea::embedded::ui::CanvasRenderingContext2D::stateFor(static_cast<int>(id));
	return state->strokeStyleSource_.empty() ? "#000000" : state->strokeStyleSource_;
}
inline gea::embedded::ui::Path2D gea_dom_canvas_path(const std::string &svg)
{
	return gea::embedded::ui::Path2D::create(svg);
}
inline gea::embedded::ui::CanvasGradient gea_dom_canvas_gradient(double kind,
																 const gea::Ref<gea::TypedArray<double>> &parameters)
{
	using gea::embedded::ui::CanvasGradient;
	const auto *p = parameters->data();
	return kind == 1   ? CanvasGradient::linear(p[0], p[1], p[2], p[3])
		   : kind == 2 ? CanvasGradient::radial(p[0], p[1], p[2], p[3], p[4], p[5])
					   : CanvasGradient::conic(p[0], p[1], p[2]);
}
inline void gea_dom_canvas_colorStop(gea::embedded::ui::CanvasGradient gradient, double offset,
									 const std::string &color)
{
	gradient.addColorStop(offset, color);
}
inline void gea_dom_canvas_setGradient(double id, bool stroke, gea::embedded::ui::CanvasGradient gradient)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	if (stroke)
		ctx.setStrokeStyle(gradient);
	else
		ctx.setFillStyle(gradient);
}
inline void gea_dom_canvas_setShadowColor(double id, const std::string &value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setShadowColor(value);
}
inline std::string gea_dom_canvas_shadowColor(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.shadowColor();
}
inline void gea_dom_canvas_setShadowBlur(double id, double value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setShadowBlur(value);
}
inline double gea_dom_canvas_shadowBlur(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.shadowBlur();
}
inline void gea_dom_canvas_setShadowOffsetX(double id, double value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setShadowOffsetX(value);
}
inline double gea_dom_canvas_shadowOffsetX(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.shadowOffsetX();
}
inline void gea_dom_canvas_setShadowOffsetY(double id, double value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setShadowOffsetY(value);
}
inline double gea_dom_canvas_shadowOffsetY(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.shadowOffsetY();
}
inline void gea_dom_canvas_setFont(double id, const std::string &value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setFont(value);
}
inline std::string gea_dom_canvas_font(double id)
{
	const auto state = gea::embedded::ui::CanvasRenderingContext2D::stateFor(static_cast<int>(id));
	return state->lastFontStr_;
}
inline void gea_dom_canvas_setTextAlign(double id, const std::string &value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setTextAlign(value);
}
inline std::string gea_dom_canvas_textAlign(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.textAlign();
}
inline void gea_dom_canvas_setTextBaseline(double id, const std::string &value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setTextBaseline(value);
}
inline std::string gea_dom_canvas_textBaseline(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.textBaseline();
}
inline void gea_dom_canvas_setLineJoin(double id, const std::string &value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setLineJoin(value);
}
inline std::string gea_dom_canvas_lineJoin(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.lineJoin();
}
inline void gea_dom_canvas_setLineCap(double id, const std::string &value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setLineCap(value);
}
inline std::string gea_dom_canvas_lineCap(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.lineCap();
}
inline void gea_dom_canvas_setGlobalAlpha(double id, double value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setGlobalAlpha(value);
}
inline double gea_dom_canvas_globalAlpha(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.globalAlpha();
}
inline void gea_dom_canvas_setLineWidth(double id, double value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setLineWidth(value);
}
inline double gea_dom_canvas_lineWidth(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.lineWidth();
}
inline void gea_dom_canvas_setCompositeOperation(double id, const std::string &value)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setGlobalCompositeOperation(value);
}
inline std::string gea_dom_canvas_compositeOperation(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	return ctx.globalCompositeOperation();
}
inline void gea_dom_canvas_save(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.save();
}
inline void gea_dom_canvas_restore(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.restore();
}
inline void gea_dom_canvas_translate(double id, double x, double y)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.translate(x, y);
}
inline void gea_dom_canvas_scale(double id, double x, double y)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.scale(x, y);
}
inline void gea_dom_canvas_rotate(double id, double radians)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.rotate(radians);
}
inline void gea_dom_canvas_setTransform(double id, double a, double b, double c, double d, double e, double f)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.setTransform(a, b, c, d, e, f);
}
inline void gea_dom_canvas_transform(double id, double a, double b, double c, double d, double e, double f)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.transform(a, b, c, d, e, f);
}
inline double gea_dom_canvas_letterSpacing(double id)
{
	return gea::embedded::ui::CanvasRenderingContext2D(static_cast<int>(id)).letterSpacingPixels();
}
inline void gea_dom_canvas_setLetterSpacing(double id, double pixels)
{
	gea::embedded::ui::CanvasRenderingContext2D(static_cast<int>(id)).setLetterSpacing(std::to_string(pixels) + "px");
}
inline bool gea_dom_canvas_imageSmoothingEnabled(double id)
{
	return gea::embedded::ui::CanvasRenderingContext2D(static_cast<int>(id)).imageSmoothingEnabled();
}
inline void gea_dom_canvas_setImageSmoothingEnabled(double id, bool value)
{
	gea::embedded::ui::CanvasRenderingContext2D(static_cast<int>(id)).setImageSmoothingEnabled(value);
}
inline void gea_dom_canvas_resetTransform(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.resetTransform();
}
inline void gea_dom_canvas_clearRect(double id, double x, double y, double width, double height)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.clearRect(x, y, width, height);
}
inline void gea_dom_canvas_fillRect(double id, double x, double y, double width, double height)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.fillRect(x, y, width, height);
}
inline void gea_dom_canvas_strokeRect(double id, double x, double y, double width, double height)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.strokeRect(x, y, width, height);
}
inline void gea_dom_canvas_beginPath(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.beginPath();
}
inline void gea_dom_canvas_closePath(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.closePath();
}
inline void gea_dom_canvas_moveTo(double id, double x, double y)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.moveTo(x, y);
}
inline void gea_dom_canvas_lineTo(double id, double x, double y)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.lineTo(x, y);
}
inline void gea_dom_canvas_rect(double id, double x, double y, double width, double height)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.rect(x, y, width, height);
}
inline void gea_dom_canvas_roundRect(double id, double x, double y, double width, double height, double radius)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.roundRect(x, y, width, height, radius);
}
inline void gea_dom_canvas_arc(double id, double x, double y, double radius, double start, double end, bool ccw)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.arc(x, y, radius, start, end, ccw);
}
inline void gea_dom_canvas_arcTo(double id, double x1, double y1, double x2, double y2, double radius)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.arcTo(x1, y1, x2, y2, radius);
}
inline void gea_dom_canvas_ellipse(double id, double x, double y, double rx, double ry, double rotation, double start,
								   double end, bool ccw)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.ellipse(x, y, rx, ry, rotation, start, end, ccw);
}
inline void gea_dom_canvas_quadraticCurveTo(double id, double cx, double cy, double x, double y)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.quadraticCurveTo(cx, cy, x, y);
}
inline void gea_dom_canvas_bezierCurveTo(double id, double cx, double cy, double cx2, double cy2, double x, double y)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.bezierCurveTo(cx, cy, cx2, cy2, x, y);
}
inline void gea_dom_canvas_fill(double id, bool evenOdd)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.fill(evenOdd ? "evenodd" : "nonzero");
}
inline void gea_dom_canvas_stroke(double id)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.stroke();
}
inline void gea_dom_canvas_clip(double id, bool evenOdd)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.clip(evenOdd ? "evenodd" : "nonzero");
}
inline void gea_dom_canvas_fillPath(double id, gea::embedded::ui::Path2D path, bool evenOdd)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.fill(path, evenOdd ? "evenodd" : "nonzero");
}
inline void gea_dom_canvas_strokePath(double id, gea::embedded::ui::Path2D path)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.stroke(path);
}
inline void gea_dom_canvas_clipPath(double id, gea::embedded::ui::Path2D path, bool evenOdd)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	ctx.clip(path, evenOdd ? "evenodd" : "nonzero");
}
// DOM uses positive infinity for an omitted width. The engine requires a finite limit.
inline double gea_dom_canvas_textLimit(double width)
{
	return std::isinf(width) && width > 0 ? 1e30 : width;
}
inline void gea_dom_canvas_fillText(double id, const std::string &text, double x, double y, double maxWidth)
{
	gea::embedded::ui::CanvasRenderingContext2D(static_cast<int>(id)).fillText(text, x, y, gea_dom_canvas_textLimit(maxWidth));
}
inline void gea_dom_canvas_strokeText(double id, const std::string &text, double x, double y, double maxWidth)
{
	gea::embedded::ui::CanvasRenderingContext2D(static_cast<int>(id)).strokeText(text, x, y, gea_dom_canvas_textLimit(maxWidth));
}
inline void gea_dom_canvas_measure(double id, const std::string &text, const gea::Ref<gea::TypedArray<double>> &metrics)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	const auto state = gea::embedded::ui::CanvasRenderingContext2D::stateFor(static_cast<int>(id));
	using namespace gea::framework::graphics;
	double *out = metrics->data();
	out[0] = ctx.measureText(text).width;
	const auto align = ctx.textAlign();
	out[1] = align == "center" ? out[0] * .5 : align == "right" || align == "end" ? out[0] : 0.;
	out[2] = out[0] - out[1];
	double height = std::max(1., std::round(16. * state->fontScale_));
	double ascent = std::round(12. * state->fontScale_);
	if (state->fontFamilyId_ >= 0)
	{
		const auto face = FontRegistry::rasterizedFamily(state->fontFamilyId_, state->fontSizePx_);
		height = face.valid() ? face.lineHeight() : state->fontSizePx_;
		ascent = face.valid() && face.ascender() > 0 ? face.ascender() : std::round(state->fontSizePx_ * .8);
	}
	const auto baseline = ctx.textBaseline();
	const double anchor = baseline == "top"									  ? 0.
						  : baseline == "hanging"							  ? ascent * .2
						  : baseline == "middle"							  ? state->fontSizePx_ * .5
						  : baseline == "bottom" || baseline == "ideographic" ? state->fontSizePx_
																			  : ascent;
	out[3] = out[5] = anchor;
	out[4] = out[6] = height - anchor;
	int top = 0, bottom = 0;
	if (state->fontFamilyId_ >= 0 &&
		Canvas::measureTextInkY(text.c_str(), state->fontFamilyId_, state->fontSizePx_, top, bottom))
	{
		out[3] = anchor - top;
		out[4] = bottom + 1 - anchor;
	}
}
namespace gea::embedded::ui::dom_canvas
{
inline bool validSize(double width, double height, std::size_t length)
{
	if (!(width > 0 && height > 0 && width <= INT_MAX && height <= INT_MAX)) return false;
	const int w = static_cast<int>(width), h = static_cast<int>(height);
	return width == w && height == h && length / 4 / w >= std::size_t(h) && length == std::size_t(w) * h * 4;
}

using Pixels = std::unique_ptr<gea::framework::graphics::pixel::native_t, decltype(&gea::framework::memory::Allocator::free)>;

inline Pixels upload(const gea::Ref<gea::TypedArray<std::uint8_t>> &bytes)
{
	const std::size_t count = bytes->size() / 4;
	using namespace gea::framework::graphics;
	using gea::framework::memory::Allocator;
	Pixels pixels(
		static_cast<pixel::native_t *>(Allocator::allocatePreferSpiram(count * sizeof(pixel::native_t), 128)),
		Allocator::free);
	if (!pixels)
		return pixels;
	const auto *p = bytes->data();
	for (std::size_t i = 0; i < count; ++i)
	{
		pixels.get()[i] = pixel::nativeColor(p[0], p[1], p[2], p[3]);
		p += 4;
	}
	return pixels;
}
} // namespace gea::embedded::ui::dom_canvas

inline bool gea_dom_canvas_read(double id, double x, double y, double width, double height,
								const gea::Ref<gea::TypedArray<std::uint8_t>> &bytes)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	using namespace gea::embedded::ui::dom_canvas;
	if (!validSize(width, height, bytes->size())) return false;
	const int w = static_cast<int>(width), h = static_cast<int>(height);
	ctx.readImageData(x, y, w, h, bytes->data());
	return true;
}
inline bool gea_dom_canvas_write(double id, const gea::Ref<gea::TypedArray<std::uint8_t>> &bytes, double width,
								 double height, double x, double y)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	using namespace gea::embedded::ui::dom_canvas;
	if (!validSize(width, height, bytes->size())) return false;
	const int w = static_cast<int>(width), h = static_cast<int>(height);
	auto pixels = upload(bytes);
	if (!pixels) return false;
	ctx.putPixels(pixels.get(), w, h, x, y, 0, 0, w, h);
	return true;
}
inline bool gea_dom_canvas_draw(double id, const gea::Ref<gea::TypedArray<std::uint8_t>> &bytes, double width,
								double height, double sx, double sy, double sw, double sh,
                                double dx, double dy, double dw, double dh)
{
	gea::embedded::ui::CanvasRenderingContext2D ctx{static_cast<int>(id)};
	using namespace gea::embedded::ui::dom_canvas;
	if (!validSize(width, height, bytes->size())) return false;
	const int w = static_cast<int>(width), h = static_cast<int>(height);
	auto pixels = upload(bytes);
	if (!pixels) return false;
	using namespace gea::framework::graphics;
	// Retained commands pin the registered buffer until their final replay.
	auto &images = ImageStore::instance();
	const int slot = images.registerBuffer(pixels.get(), w, h, -1, true);
	if (slot < 0)
		return false;
	pixels.release();
	const ImageReference pin(slot);
	images.dispose(slot);
	ctx.drawImage(pin.id(), sx, sy, sw, sh, dx, dy, dw, dh);
	return true;
}
